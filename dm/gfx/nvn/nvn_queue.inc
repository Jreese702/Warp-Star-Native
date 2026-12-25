#include "nvn_capture.h"
#include "nvn_hmap.h"

void *objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void *);
// DroidPlay Core: Metal enqueues its presents and paces them elsewhere, so it has nothing to do here; Android's replays define their own (gfx_vk.c, gfx_null.c)
__attribute__((weak)) void mtl_present_pace(void) {}

// Ready continuations of NVN queues share the renderer's one ordered Metal queue.
// An unresolved wait parks its queue, never the submitting CPU or another queue.
typedef struct nq_receipt { unsigned refs, published; uint64_t fence, present, frame, made; struct nq_queue *q; } nq_receipt;   // frame, made: the game's frame and the time it was fenced (nq_wait_note); q: the queue whose replay publishes it (nq_enqueue; nq_toward)
typedef struct nq_node {
    struct nq_node *next;
    uint8_t *bytes; size_t length, capacity;
    unsigned kind, mode, closed, waiting; volatile uint32_t *event; uint32_t value;
    uint64_t wait_fence, event_predecessor; unsigned wait_kind; const sync_t *sync_source; nq_receipt *receipt;
    tex_t texture; double period; int crop[4];
} nq_node;
typedef struct nq_owned { struct nq_owned *next; unsigned kind; uint64_t data[]; } nq_owned;
typedef struct nq_job { struct nq_job *next; nq_node *first, *last; nq_receipt *receipt; nq_owned *owned; nvn_hmap objects; uint64_t frame; uint64_t seq; struct nq_job *live_prev, *live_next; } nq_job;
// DroidPlay Core: every job from its creation to its end, in creation order, so the first-touch list (hle_nvn.c ft_del) knows when no job made before a texture's Finalize can
// still name it. Queues are replayed round-robin and a parked one waits, so a job made later can end first: the oldest live job says it, not the one replaying. A job is
// listed before its commands are flattened, where it copies the texture objects they name. nq_live_mu is a leaf lock: nothing else is taken while it is held
static pthread_mutex_t nq_live_mu = PTHREAD_MUTEX_INITIALIZER; static nq_job *nq_live_first, *nq_live_last; static uint64_t nq_seq;
static nq_job *nq_job_new(void) {
    nq_job *j=calloc(1,sizeof *j); if(!j) return NULL;
    pthread_mutex_lock(&nq_live_mu); j->seq=++nq_seq; j->live_prev=nq_live_last; if(nq_live_last) nq_live_last->live_next=j; else nq_live_first=j; nq_live_last=j; pthread_mutex_unlock(&nq_live_mu);
    return j;
}
static uint64_t nvn_jobs_newest(void) { pthread_mutex_lock(&nq_live_mu); uint64_t s=nq_live_last?nq_seq:0; pthread_mutex_unlock(&nq_live_mu); return s; }   // 0: no job in flight
static uint64_t nvn_jobs_oldest(void) { pthread_mutex_lock(&nq_live_mu); uint64_t s=nq_live_first?nq_live_first->seq:UINT64_MAX; pthread_mutex_unlock(&nq_live_mu); return s; }
static void nq_job_free(nq_job *j) {
    pthread_mutex_lock(&nq_live_mu);
    if(j->live_prev) j->live_prev->live_next=j->live_next; else nq_live_first=j->live_next;
    if(j->live_next) j->live_next->live_prev=j->live_prev; else nq_live_last=j->live_prev;
    pthread_mutex_unlock(&nq_live_mu);
    for(nq_owned *o=j->owned,*next;o;o=next) { next=o->next; if(o->kind==CAP_K_PROG) mtl_prog_unpin((prog_t *)o->data); else if(o->kind==CAP_K_TEX) mtl_tex_unpin(((tex_t *)o->data)->serial); free(o); }
    free(j->objects.keys); free(j->objects.vals); free(j);
}
static int nq_snapshot_address(void *ctx,uint64_t *field,uint64_t len,int writable) { (void)ctx;(void)field;(void)len;(void)writable;return 1; }
static int nq_snapshot_object(void *ctx,int kind,uint64_t *field,uint8_t *payload,uint32_t size) {
    (void)payload;(void)size; nq_job *j=ctx; if(!*field || (kind!=CAP_K_PROG && kind!=CAP_K_TEX)) return 1;
    uint64_t key[2]={*field,(unsigned)kind}; nq_owned *o=nvn_hm_get(&j->objects,key);
    if(!o) {
        size_t bytes=kind==CAP_K_PROG?sizeof(prog_t):sizeof(tex_t); o=calloc(1,sizeof *o+bytes); if(!o) die("queue descriptor allocation failed");
        o->kind=kind; o->next=j->owned; j->owned=o;
        if(kind==CAP_K_PROG) mtl_prog_snapshot((prog_t *)o->data,(const prog_t *)(uintptr_t)*field);
        else { memcpy(o->data,(const void *)(uintptr_t)*field,bytes); mtl_tex_pin(((tex_t *)o->data)->serial); }
        nvn_hm_put(&j->objects,key,o);
    }
    *field=(uintptr_t)o->data;return 1;
}
static const cap_ops nq_snapshot_ops={nq_snapshot_address,nq_snapshot_object};
typedef struct nq_queue {
    struct nq_queue *next; uint64_t serial, physical, present; int origin;
    nq_job *first, *last; nq_receipt *tail;
    uint64_t ev_pred; int ev_queued;   // the E1 probe (nq_e1_note): the largest event_predecessor of the event waits it has taken, and whether that wait passed on a queued write
} nq_queue;
static pthread_mutex_t nq_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t nq_cv = PTHREAD_COND_INITIALIZER;
static pthread_once_t nq_once = PTHREAD_ONCE_INIT;
static nq_queue *nq_queues;
static nq_queue *nq_run_q;   // the queue whose continuation the replay is running now, out of nq_mu (NULL between them); nq_mu (nq_toward)
static struct nq_node *nq_run_n;   // that continuation (taken off its job, so nq_sig_ahead finds a SignalEvent it holds only here); nq_mu
static int nq_test_held;   // nvn_queue_test_hold: replay takes no queued work while set (unit tests only)
// The last GPU write of each event word not yet landed: its submission's fence, and for a WRITE signal the value it leaves (exact). A wait the queued value satisfies needs no
// completion: its continuation is encoded after the writer's on the one ordered Metal queue, as the next submission of one NVN queue is, and memory the writer's completion lands
// on the CPU (reports, render-target readbacks) is that same in-flight case. An ADD's result depends on the writes landing before it, so such a wait still waits for them
typedef struct nq_event_write { struct nq_event_write *next; volatile uint32_t *word; uint64_t fence; uint32_t value; int exact; } nq_event_write;
static nq_event_write *nq_event_writes;
static uint64_t nq_event_pending(volatile uint32_t *word) { for(nq_event_write *w=nq_event_writes;w;w=w->next) if(w->word==word) return w->fence; return 0; }
static nq_event_write *nq_event_write_of(volatile uint32_t *word) { nq_event_write *w=nq_event_writes; while(w && w->word!=word) w=w->next; return w; }
static void nq_event_issued(volatile uint32_t *word,uint64_t fence,unsigned mode,uint32_t value) {
    nq_event_write *w=nq_event_write_of(word);
    if(!w) { w=calloc(1,sizeof *w); if(!w) die("event ordering allocation failed"); w->word=word; w->next=nq_event_writes; nq_event_writes=w; }
    w->fence=fence; w->value=value; w->exact=mode==0;
}

enum { NQ_COMMANDS, NQ_EVENT, NQ_SYNC, NQ_FENCE, NQ_PRESENT };
static nq_receipt *nq_new(void) { nq_receipt *r=calloc(1,sizeof *r); if(!r) die("queue receipt allocation failed"); r->refs=1; r->frame=dm_nvn_frame_count(); r->made=now_ns(); return r; }
static void nq_put(nq_receipt *r) { if(r && !--r->refs) free(r); }
static void nq_set_sync(sync_t *s,nq_receipt *r) { if(s->fenced==3) nq_put((nq_receipt *)(uintptr_t)s->fence); r->refs++; s->fence=(uintptr_t)r; s->fenced=3; }
void nvn_sync_release(sync_t *s) { pthread_mutex_lock(&nq_mu); if(s->fenced==3) nq_put((nq_receipt *)(uintptr_t)s->fence); s->fenced=0; s->fence=0; pthread_mutex_unlock(&nq_mu); }
static nq_queue *nq_get(queue_t *q) {
    nq_queue *p=nq_queues; while(p && p->serial!=q->serial) p=p->next;
    if(!p) { p=calloc(1,sizeof *p); if(!p) die("queue state allocation failed"); p->serial=q->serial; p->origin=q->origin_ll; p->next=nq_queues; nq_queues=p; }
    return p;
}
static void nq_publish(nq_receipt *r,uint64_t fence) { r->fence=fence; r->published=1; pthread_cond_broadcast(&nq_cv); }
static int nq_predicate(uint32_t current,unsigned mode,uint32_t target) { return mode==0 ? current==target : (uint32_t)(current-target)<0x80000000u; }
static int nq_sync_encoded(const sync_t *s,uint64_t *fence) {
    if(s->fenced==3) { nq_receipt *r=(nq_receipt *)(uintptr_t)s->fence; if(!r->published) return 0; *fence=r->fence; return 1; }
    if(!s->fenced) return 0; *fence=s->fence; return 1;
}
void nvn_queue_gpu_progress(void) {
    pthread_mutex_lock(&nq_mu); uint64_t done=mtl_completed_fence(); nq_event_write **p=&nq_event_writes;
    while(*p) { nq_event_write *w=*p; if(w->fence<=done) { *p=w->next; free(w); } else p=&w->next; }
    pthread_cond_broadcast(&nq_cv); pthread_mutex_unlock(&nq_mu);
}
static void nq_event_publish(volatile uint32_t *word,unsigned mode,uint32_t value,uint64_t gpu_fence) {
    pthread_mutex_lock(&nq_mu);
    if(mode==1) atomic_fetch_add_explicit((_Atomic uint32_t *)word,value,memory_order_release);
    else atomic_store_explicit((_Atomic uint32_t *)word,value,memory_order_release);
    atomic_thread_fence(memory_order_seq_cst);
    // Latch waits already reached: a subsequent signal must not erase a release.
    for(nq_queue *q=nq_queues;q;q=q->next) if(q->first && q->first->first) {
        nq_node *n=q->first->first;
        if(n->kind==NQ_EVENT && n->waiting && n->event==word && (gpu_fence ? gpu_fence>=n->event_predecessor : nq_event_pending(word)<=mtl_completed_fence()) && nq_predicate(atomic_load_explicit((_Atomic uint32_t *)word,memory_order_acquire),n->mode,n->value)) { n->event=NULL; n->wait_fence=gpu_fence; }
    }
    pthread_cond_broadcast(&nq_cv); pthread_mutex_unlock(&nq_mu);
}
void nvn_event_publish(volatile uint32_t *word,unsigned mode,uint32_t value) { nq_event_publish(word,mode,value,0); }
void nvn_event_publish_gpu(volatile uint32_t *word,unsigned mode,uint32_t value,uint64_t fence) { nq_event_publish(word,mode,value,fence); }
static void nq_snapshot_sync(nq_node *n,const sync_t *s) {
    n->wait_kind=s->fenced; n->wait_fence=s->fence;
    if(s->fenced==3) { n->receipt=(nq_receipt *)(uintptr_t)s->fence; n->receipt->refs++; }
}
typedef struct { uint64_t wall, cpu, instr, cycles, sys; } nq_cost;
static nq_cost nq_cost_begin(void) {
    nq_cost c={.wall=now_ns(),.cpu=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID),.sys=thr_sys_ns()};
    thr_counts(&c.instr,&c.cycles); return c;
}
static void nq_cost_end(nq_cost c) {
    uint64_t dw=now_ns()-c.wall, dc=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)-c.cpu, ins, cyc; thr_counts(&ins,&cyc);
    atomic_fetch_add(&g_nvn_ns,dw); atomic_fetch_add(&g_sub_wall_ns,dw); atomic_fetch_add(&g_cum_sub_wall_ns,dw);
    atomic_fetch_add(&g_sub_cpu_ns,dc); atomic_fetch_add(&g_cum_sub_cpu_ns,dc);
    atomic_fetch_add(&g_sub_instr,ins-c.instr); atomic_fetch_add(&g_cum_sub_instr,ins-c.instr);
    atomic_fetch_add(&g_cum_sub_cyc,cyc-c.cycles); atomic_fetch_add(&g_cum_sub_sys_ns,thr_sys_ns()-c.sys);
}
// E1 probe, hypothesis 1b (Kirby Air Riders' City Trial GPU hangs on an AYN Thor, 2026-11-23): an event wait the queued GPU write satisfies (nq_worker's 'queued && queued->exact'
// branch) is taken without its wait_fence, so q->physical stays at the queue's own last fence, below the writer's (event_predecessor). A FenceSync right after the wait (an NQ_FENCE
// node, or the job's receipt when the job ends there) then publishes q->physical: the game's SyncWait on it can return before the writer has run, the kind of early SyncWait that
// tore the lists with DM_NVN_SYNC_ENCODED=1. Two queues are active in Kirby. Counted, nothing changed: each queue keeps the largest event_predecessor of the event waits it took
// (ev_pred); where a node raises q->physical (NQ_SYNC, NQ_EVENT) and where a receipt is published with it (NQ_FENCE, a job's end) the probe counts the times it is still below
// ev_pred, and of those the times the writer had not completed yet (the hazard: a RED line the first time), with a count line every 30 s at most. Always on (it changes nothing).
// The note is made after the receipt is published (it reads only the queue's fields, which nq_publish leaves alone), and its lines are printed once nq_mu is released
// (nq_e1_print): a stderr write under nq_mu would hold back the receipt's waiters (nvn_sync_wait, nvn_queue_present_wait) for it
static uint64_t g_nq_e1[5], g_nq_e1_t;   // taken / published below ev_pred, published with the writer still running, of those after a wait on a queued write, receipts published
typedef struct { int red, count; uint64_t v[5], serial, physical, ev_pred, done; int queued; } nq_e1_line;   // the lines nq_e1_note found due, with their numbers, for nq_e1_print
static void nq_e1_note(const nq_queue *q,int publish,nq_e1_line *ln) {   // nq_mu held: counts, and copies a line that is due into ln
    if(q->ev_pred>q->physical) {
        if(!publish) g_nq_e1[0]++;
        else { uint64_t done=mtl_completed_fence(); int pend=q->ev_pred>done;
            g_nq_e1[1]++; if(pend) { g_nq_e1[2]++; if(q->ev_queued) g_nq_e1[3]++; }
            if(pend && g_nq_e1[2]==1) { ln->red=1; ln->serial=q->serial; ln->physical=q->physical; ln->ev_pred=q->ev_pred; ln->queued=q->ev_queued; ln->done=done; } } }
    if(publish) { g_nq_e1[4]++; uint64_t t=now_ns(); if(!g_nq_e1_t) g_nq_e1_t=t;
        if(t-g_nq_e1_t>30000000000ull) { g_nq_e1_t=t; ln->count=1; memcpy(ln->v,g_nq_e1,sizeof ln->v); } }
}
static void nq_e1_print(nq_e1_line *ln) {   // nq_mu released: the lines nq_e1_note found due, then none
    if(!ln->red && !ln->count) return;
    if(ln->red) LOG("[RED] [nvn] E1 probe 1b: queue %llu published a receipt at fence %llu, below the GPU write fence %llu its last event wait passed on (%s; GPU completed up to %llu): a SyncWait on it can return before that write has run",
                    (unsigned long long)ln->serial,(unsigned long long)ln->physical,(unsigned long long)ln->ev_pred,ln->queued?"the wait passed on the queued write":"the wait passed otherwise",(unsigned long long)ln->done);
    if(ln->count) LOG("[nvn] E1 probe 1b: of %llu receipts published, %llu below the GPU write their queue's last event wait passed on, %llu with that write still running (%llu of them after a wait on a queued write); event and sync waits taken leaving the queue's fence below it: %llu",
                      (unsigned long long)ln->v[4],(unsigned long long)ln->v[1],(unsigned long long)ln->v[2],(unsigned long long)ln->v[3],(unsigned long long)ln->v[0]);
    ln->red=ln->count=0;
}
int mtl_commit_held(void) __attribute__((weak)); void mtl_flush_held(void) __attribute__((weak));   // gfx_vk.c (DM_VK_COMMIT_DEFER); absent on other backends
int mtl_guard_arm(uint64_t fence) __attribute__((weak)); void mtl_guard_thread_free(void) __attribute__((weak));   // gfx_vk_guard.inc (DM_NVN_SYNC_GUARD); absent on other backends
static __thread int t_nq_finish;   // nvn_queue_finish's wait: never ended early (DM_NVN_SYNC_GUARD)
static _Atomic uint64_t g_nq_rhold;   // the replay's time holding g_sub_mu (nq_sublock_note)
static void *nq_worker(void *unused) {
    (void)unused; pthread_setname_np("NVN queue replay"); if(mtl_guard_thread_free) mtl_guard_thread_free();   // its writes pass a DM_NVN_SYNC_GUARD window
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
    uint64_t frame=UINT64_MAX; nq_e1_line e1={0};   // e1: the E1 probe's lines due, printed after nq_mu is released (nq_e1_print)
    for(;;) {
        pthread_mutex_lock(&nq_mu); nq_queue *q=NULL; nq_node *n=NULL; nq_job *j=NULL; int evq=0; uint64_t evp=0;   // evq: the event wait taken passed on a queued write, evp: that write's fence (the E1 probe)
        for(;;) {
        scan_again:;
            if(nq_test_held) { pthread_cond_wait(&nq_cv,&nq_mu); continue; }
            int mapped_event_wait=0;
            for(q=nq_queues;q;q=q->next) {
                j=q->first; if(!j) continue; n=j->first;
                if(!n) { nq_publish(j->receipt,q->physical); nq_e1_note(q,1,&e1); q->first=j->next; if(!q->first) q->last=NULL; nq_put(j->receipt);
                    pthread_mutex_unlock(&nq_mu); nq_e1_print(&e1); pthread_mutex_lock(&g_sub_mu); void *pool=objc_autoreleasePoolPush(); nq_job_free(j); objc_autoreleasePoolPop(pool); pthread_mutex_unlock(&g_sub_mu); pthread_mutex_lock(&nq_mu); goto scan_again; }
                if(n->kind==NQ_EVENT && n->event) {
                    uint64_t predecessor=nq_event_pending(n->event);
                    if(!n->waiting) n->event_predecessor=predecessor;
                    // The queued GPU write satisfies the wait: the GPU runs this continuation after it (nq_event_write). Ocarina of Time waits on about 25 events a frame; each wait
                    // for the writer's completion left the GPU idle while the host encoded the next submission, 2 ms of its 14.5 ms frame, which its dynamic resolution read as work
                    nq_event_write *queued=predecessor>mtl_completed_fence() ? nq_event_write_of(n->event) : NULL;
                    if(queued && queued->exact && nq_predicate(queued->value,n->mode,n->value)) { evq=1; evp=predecessor; break; }
                    if(predecessor>mtl_completed_fence() || !nq_predicate(atomic_load_explicit((_Atomic uint32_t *)n->event,memory_order_acquire),n->mode,n->value)) { n->waiting=1; mapped_event_wait=1; continue; }
                }
                if(n->kind==NQ_SYNC) {
                    if(n->receipt && !n->receipt->published) continue;
                    // Targets are immutable snapshots. One Metal queue orders an encoded producer before this continuation. A sync not yet fenced when the wait was submitted
                    // (wait_kind 0) is a snapshot of nothing to wait for, and the wait passes. Sparking! ZERO, on one NVN queue, waits on a sync before that queue's own first
                    // fence of it at its first load, which runs on the console; parked here, the fence behind the wait never published and its SyncWait stalled the game (#1808)
                }
                break;
            }
            if(q) break;
            // DroidPlay Core: why the replay has nothing to run, timed (a line every 5 s): a queue at an event wait whose writer the GPU has not completed, one at an
            // event wait for a value no one has written yet, one at a sync wait whose fence is not encoded, or no work at all
            // DroidPlay Core: nothing to run, so a chunk holding a deferred submission's fence goes to the GPU first (gfx_vk.c DM_VK_COMMIT_DEFER): its fence and events wait on it
            if(mtl_commit_held && mtl_commit_held()) { pthread_mutex_unlock(&nq_mu); dm_host_mutex_lock(&g_sub_mu); gfx_enter(); mtl_flush_held(); gfx_leave(); pthread_mutex_unlock(&g_sub_mu); pthread_mutex_lock(&nq_mu); goto scan_again; }
            int why=3; uint64_t done_f=mtl_completed_fence();
            for(nq_queue *w=nq_queues;w;w=w->next) { if(!w->first || !w->first->first) continue; nq_node *x=w->first->first;
                if(x->kind==NQ_EVENT && x->waiting) { int g=x->event_predecessor>done_f; if(g) { why=0; break; } if(why>1) why=1; }
                else if(x->kind==NQ_SYNC && why>2) why=2; }
            uint64_t tw0=now_ns();
            // NVN events can also be changed by plain stores through mapped pool memory.
            // A bounded notification poll only while such a word is awaited complements API/callback wakes.
            if(mapped_event_wait) { struct timespec tick={0,1000000}; pthread_cond_timedwait_relative_np(&nq_cv,&nq_mu,&tick); }
            else pthread_cond_wait(&nq_cv,&nq_mu);
            { static uint64_t tw[4], last; static const char *nm[4]={"an event whose GPU writer is not done","an event value not written yet","a sync not encoded","no work"};
              uint64_t t=now_ns(); tw[why]+=t-tw0; if(!last) last=t;
              if(t-last>5000000000ull) { LOG("[nvn] replay idle over the last %.1f s: waiting for %s %.0f ms, %s %.0f ms, %s %.0f ms, %s %.0f ms",(t-last)/1e9,nm[0],tw[0]/1e6,nm[1],tw[1]/1e6,nm[2],tw[2]/1e6,nm[3],tw[3]/1e6);
                memset(tw,0,sizeof tw); last=t; } }
        }
        j->first=n->next; if(!j->first) j->last=NULL;
        // Round-robin ready queues: a continually fed independent producer cannot starve another queue.
        if(q->next) { nq_queue **link=&nq_queues; while(*link!=q) link=&(*link)->next; *link=q->next; nq_queue *tail=nq_queues; while(tail->next) tail=tail->next; tail->next=q; q->next=NULL; }
        if(n->kind==NQ_EVENT) { uint64_t p=evp>n->event_predecessor?evp:n->event_predecessor; if(p>=q->ev_pred) { q->ev_pred=p; q->ev_queued=evq; } }   // E1 probe 1b (nq_e1_note)
        if(n->kind==NQ_SYNC || n->kind==NQ_EVENT) { uint64_t f=n->receipt?n->receipt->fence:n->wait_fence; if(f>q->physical) q->physical=f; nq_e1_note(q,0,&e1); }
        if(n->kind==NQ_FENCE) { nq_publish(n->receipt,q->physical); nq_e1_note(q,1,&e1); }
        nq_run_q=q; nq_run_n=n;   // (nq_toward: this queue's replay is working, a stall in it included)
        pthread_mutex_unlock(&nq_mu); nq_e1_print(&e1);
        uint64_t fence=0, present=0;
        if(n->kind==NQ_COMMANDS || n->kind==NQ_PRESENT) {
            dm_host_mutex_lock(&g_sub_mu); uint64_t rh0=now_ns(); void *pool=objc_autoreleasePoolPush();
            dm_host_work++; mtl_prepare(); dm_host_work--;
            gfx_enter(); nq_cost cost=nq_cost_begin();
            if(frame!=j->frame) { frame=j->frame; mtl_set_frame(frame); }
            mtl_queue_activate(q->serial); mtl_set_queue_origin_lower_left(q->origin);
            if(n->kind==NQ_COMMANDS) {
                uint64_t handle=(uintptr_t)n->bytes;
                nvn_cap_submit(1,&handle);
                mtl_sub_begin(); ft_del_drain(); nvn_ft_poll(); mtl_sub_index(&handle,1);
                mtl_exec_rest(NULL,0); mtl_exec(n->bytes); fence=mtl_sub_commit();
            } else {
                nvn_cap_present(&n->texture,n->crop);
                present=mtl_present(&n->texture,n->period,n->crop); mtl_tex_unpin(n->texture.serial);
            }
            nq_cost_end(cost); gfx_leave(); objc_autoreleasePoolPop(pool); pthread_mutex_unlock(&g_sub_mu); atomic_fetch_add(&g_nq_rhold,now_ns()-rh0);
        }
        if(n->kind==NQ_PRESENT) mtl_present_pace();   // DroidPlay Core: a pacing sleep, out of g_sub_mu (nvn_obj.h)
        pthread_mutex_lock(&nq_mu); nq_run_q=NULL; nq_run_n=NULL; if(n->kind==NQ_PRESENT) { q->present=present; j->receipt->present=present; } if(fence) { q->physical=fence; if(n->event) nq_event_issued(n->event,fence,n->mode,n->value); } if(n->receipt) nq_put(n->receipt); free(n->bytes); free(n); pthread_cond_broadcast(&nq_cv); pthread_mutex_unlock(&nq_mu);
    }
    return NULL;
}
// DroidPlay Core: how long the game's submits wait for g_sub_mu, which the replay holds for each continuation it runs, and how long they hold it themselves (a line every 2000
// submits). Kirby Air Riders on an AYN Thor: a race frame took about 48 ms with the replay's CPU at about 26 ms and the GPU at about 32 ms, the game's thread in submit+present 35 ms
static void nq_sublock_note(uint64_t wait,uint64_t hold) {
    static uint64_t n,w,h,wmax,r0; n++; w+=wait; h+=hold; if(wait>wmax) wmax=wait;
    if(n%2000==0) { uint64_t r=atomic_load(&g_nq_rhold); LOG("[nvn] submit lock: %llu submits, the game's waits %.2f ms on average (max %.1f), its holds %.2f ms; the replay held it %.1f ms in all meanwhile",
        (unsigned long long)n,w/2000/1e6,wmax/1e6,h/2000/1e6,(r-r0)/1e6); w=h=wmax=0; r0=r; }
}
static void nq_start(void) { pthread_t t; if(pthread_create(&t,NULL,nq_worker,NULL)) die("NVN queue worker failed"); pthread_detach(t); }
static nq_node *nq_append(nq_job *j,unsigned kind) { nq_node *n=calloc(1,sizeof *n); if(!n) die("queue continuation allocation failed"); n->kind=kind; if(j->last) j->last->next=n; else j->first=n; j->last=n; return n; }
// DroidPlay Core: a continuation's commands grow by doubling. Grown to the next page, a submission was copied again at every page it grew by, and on Android each copy
// went to a new mapping (scudo's realloc of a large block maps, copies and unmaps): 46% of Pokémon Brilliant Diamond's render thread on a Retroid Pocket 5
static void nq_bytes(nq_node *n,const void *bytes,size_t length) { if(n->length+length>n->capacity) { size_t c=n->capacity?n->capacity:4096; while(c<n->length+length) c*=2; n->capacity=c; n->bytes=realloc(n->bytes,n->capacity); if(!n->bytes) die("queue commands allocation failed"); } memcpy(n->bytes+n->length,bytes,length); n->length+=length; }
static void nq_end(nq_job *j) { if(j->last && j->last->kind==NQ_COMMANDS && !j->last->closed) { op_hdr end={OP_END,8}; nq_bytes(j->last,&end,8); j->last->closed=1; } }
static void nq_flatten(nq_job *j,const uint8_t *p,unsigned depth) {
    if(depth>64) die("NVN command call nesting exceeds64");
    for(;;) {
        op_hdr h; memcpy(&h,p,8); if(h.size<8 || h.size&7) die("invalid NVN command size"); const uint8_t *a=p+8;
        if(h.op==OP_END) return;
        if(h.op==OP_JUMP) { memcpy(&p,a,8); continue; }
        if(h.op==OP_CALL) { const uint8_t *called; memcpy(&called,a,8); nq_flatten(j,called,depth+1); p+=h.size; continue; }
        if(h.op==OP_WAIT_EVENT || h.op==OP_WAIT_SYNC || h.op==OP_FENCE_SYNC) {
            nq_end(j); nq_node *n=nq_append(j,h.op==OP_WAIT_EVENT?NQ_EVENT:h.op==OP_WAIT_SYNC?NQ_SYNC:NQ_FENCE);
            if(h.op==OP_WAIT_EVENT) { memcpy(&n->event,a,8); memcpy(&n->mode,a+8,4); memcpy(&n->value,a+12,4); }
            else { memcpy(&n->sync_source,a,8); if(h.op==OP_FENCE_SYNC) n->receipt=nq_new(); }
        } else {
            nq_node *n=j->last; if(!n || n->kind!=NQ_COMMANDS || n->closed) n=nq_append(j,NQ_COMMANDS);
            size_t offset=n->length; nq_bytes(n,p,h.size);
            if(!cap_rec_fields(h.op,n->bytes+offset+8,h.size,&nq_snapshot_ops,j)) die("queue snapshot: unknown command %u",h.op);
            if(h.op==OP_SIGNAL_EVENT) { memcpy(&n->event,a,8); memcpy(&n->mode,a+8,4); memcpy(&n->value,a+12,4); nq_end(j); nq_append(j,NQ_FENCE)->receipt=nq_new(); }
        }
        p+=h.size;
    }
}
static void nq_enqueue(nq_queue *q,nq_job *j) {
    j->receipt->q=q; for(nq_node *n=j->first;n;n=n->next) if(n->kind==NQ_FENCE && n->receipt) n->receipt->q=q;   // the receipts this job publishes (an NQ_SYNC node's is another queue's)
    if(q->last) q->last->next=j; else q->first=j; q->last=j; nq_put(q->tail); q->tail=j->receipt; q->tail->refs++; pthread_cond_broadcast(&nq_cv); }
void nvn_queue_submit(queue_t *q,int count,const uint64_t *handles) {
    pthread_once(&nq_once,nq_start); nq_job *j=nq_job_new(); if(!j) die("queue job allocation failed"); j->receipt=nq_new();
    j->objects.klen=16; j->frame=dm_nvn_frame_count();
    // No scheduler lock while copying descriptors or resolving shader libraries.
    uint64_t sw0=now_ns();
    dm_host_mutex_lock(&g_sub_mu); uint64_t sw1=now_ns(); void *pool=objc_autoreleasePoolPush(); dm_host_work++; mtl_prepare(); dm_host_work--; nq_cost cost=nq_cost_begin();
    for(int i=0;i<count;i++) nq_flatten(j,(const uint8_t *)(uintptr_t)handles[i],0); nq_end(j);
    nq_cost_end(cost); objc_autoreleasePoolPop(pool); pthread_mutex_unlock(&g_sub_mu);
    nq_sublock_note(sw1-sw0,now_ns()-sw1);
    int waits=0; for(nq_node *node=j->first;node;node=node->next) waits|=node->kind==NQ_EVENT || node->kind==NQ_SYNC;
    nvn_cap_queue(q->serial,waits);
    pthread_mutex_lock(&nq_mu);
    for(nq_node *node=j->first;node;node=node->next) if(node->sync_source) {
        if(node->kind==NQ_FENCE) nq_set_sync((sync_t *)node->sync_source,node->receipt); else nq_snapshot_sync(node,node->sync_source);
        node->sync_source=NULL;
    }
    nq_enqueue(nq_get(q),j); pthread_mutex_unlock(&nq_mu);
}
// The window retains this logical receipt until it reacquires or finalizes that image.
// Only replay turns it into a physical display ticket; present never waits on the guest thread.
uint64_t nvn_queue_present(queue_t *q,const tex_t *t,double period,const int crop[4]) {
    nvn_cap_queue(q->serial,0);
    pthread_once(&nq_once,nq_start); nq_job *j=nq_job_new(); if(!j) die("queue present allocation failed");
    j->receipt=nq_new(); j->frame=dm_nvn_frame_count(); nq_node *n=nq_append(j,NQ_PRESENT);
    n->texture=*t; mtl_tex_pin(t->serial); n->period=period; if(crop) memcpy(n->crop,crop,sizeof n->crop);
    pthread_mutex_lock(&nq_mu); j->receipt->refs++; uint64_t ticket=(uintptr_t)j->receipt;
    nq_enqueue(nq_get(q),j); pthread_mutex_unlock(&nq_mu); return ticket;
}
void nvn_queue_test_hold(int on) { pthread_mutex_lock(&nq_mu); nq_test_held=on; pthread_cond_broadcast(&nq_cv); pthread_mutex_unlock(&nq_mu); }
void nvn_queue_present_release(uint64_t ticket) {
    if(!ticket) return; pthread_mutex_lock(&nq_mu); nq_put((nq_receipt *)(uintptr_t)ticket); pthread_mutex_unlock(&nq_mu);
}
static int nq_receipt_fence(const sync_t *s,uint64_t *fence) { pthread_mutex_lock(&nq_mu); int ok=nq_sync_encoded(s,fence); pthread_mutex_unlock(&nq_mu); return ok; }   // the E1 probe (hle_nvn.c swto_note)
void nvn_queue_present_wait(uint64_t ticket) {
    if(!ticket) return; nq_receipt *r=(nq_receipt *)(uintptr_t)ticket;
    pthread_mutex_lock(&nq_mu); while(!r->published) pthread_cond_wait(&nq_cv,&nq_mu); uint64_t physical=r->present; pthread_mutex_unlock(&nq_mu);
    if(physical) mtl_present_wait(physical);
}
void nvn_queue_fence(queue_t *q,sync_t *s) {
    pthread_mutex_lock(&nq_mu); nq_queue *p=nq_get(q);
    if(p->tail) nq_set_sync(s,p->tail); else { if(s->fenced==3) nq_put((nq_receipt *)(uintptr_t)s->fence); s->fenced=1; s->fence=p->physical; }
    pthread_mutex_unlock(&nq_mu);
}
// DroidPlay Core: where the game's blocking SyncWaits go, a line every 500 that blocked: waiting for the replay to encode up to the sync (its receipt published), then for
// the GPU to complete that fence, and how many submissions the fence trails the newest one by when the GPU part began (0: the game waits for everything it sent)
static _Atomic uint64_t g_nqw_fr, g_nqw_age;   // the waited receipts' age at the wait: game frames since it was fenced, and ms
static void nq_wait_note(uint64_t enc,uint64_t gpu,uint64_t behind) {
    static _Atomic uint64_t n,te,tg,tb,ne; uint64_t k=atomic_fetch_add(&n,1)+1; atomic_fetch_add(&te,enc); atomic_fetch_add(&tg,gpu); atomic_fetch_add(&tb,behind); if(enc>100000) atomic_fetch_add(&ne,1);
    if(!(k%500)) { LOG("[nvn] SyncWait (queue receipts): %llu blocked; mean %.2f ms waiting for the replay to encode (%llu over 0.1 ms), %.2f ms for the GPU; fence %.2f submissions behind the newest; the sync fenced %.2f game frames and %.2f ms before the wait",
        (unsigned long long)k,atomic_load(&te)/1e6/k,(unsigned long long)atomic_load(&ne),atomic_load(&tg)/1e6/k,(double)atomic_load(&tb)/k,(double)atomic_load(&g_nqw_fr)/k,atomic_load(&g_nqw_age)/1e6/k); }
}
// DM_NVN_SYNC_STALL (on by default; =0 off): a timed SyncWait does not time out while this replay is still working toward what it waits for. On the console the GPU runs the work
// the game has submitted within its frame, and a game's multi-second timeout is a watchdog; here the replay can be seconds behind (a shader compile stalls it), and a SyncWait
// that returned TIMEOUT_EXPIRED then let the game go on as if that work had run. Kirby Air Riders' City Trial on an AYN Thor (2026-11-23, run ctq_8): a 2.0 s compile stall,
// the game's 3 s SyncWait on a queue receipt not encoded yet timed out (E1 probe 1c), and the GPU hung 10 s later; its starts' own 3 s timeouts (a receipt whose queue waits on
// the game) time out as before. Past the game's timeout the wait goes on in slices while the receipt's queue can still get there without the game (nq_toward: its replay is
// running, its next continuation is ready, or what holds it is a GPU write in flight), and the GPU part while the GPU still completes work (a slice of 2.5 s, past the
// driver's 2 s hang recovery, with no progress ends it). DM_NVN_SYNC_STALL_MAX_MS (30000): the longest any such wait lasts. Only a watchdog-sized timeout goes on (1 s and over,
// DM_NVN_SYNC_STALL_MIN_MS): a shorter timed wait is a game's own check (pacing, a loading loop) and times out at its time, as before
static int sync_stall_on(void) { static int v=-1; if(v<0) { const char *e=getenv("DM_NVN_SYNC_STALL"); v=!(e && *e=='0'); if(!v) LOG("[nvn] DM_NVN_SYNC_STALL=0: a timed SyncWait times out while the replay is still working toward it, as before"); } return v; }
static uint64_t sync_stall_cap(void) { static uint64_t v; if(!v) { const char *e=getenv("DM_NVN_SYNC_STALL_MAX_MS"); long ms=e && *e ? atol(e) : 30000; v=(uint64_t)(ms>0?ms:30000)*1000000ull; } return v; }
static int sync_stall_for(uint64_t t) {   // the game's timeout t is a watchdog this goes past
    static uint64_t min; if(!min) { const char *e=getenv("DM_NVN_SYNC_STALL_MIN_MS"); long ms=e && *e ? atol(e) : 1000; min=(uint64_t)(ms>0?ms:1000)*1000000ull; }
    return t>=min && t!=UINT64_MAX && sync_stall_on();
}
enum { NQ_STALL_SLICE=250000000, NQ_GPU_SLICE=2500000000u };   // ns: how often a wait past its timeout looks again at the replay; how long the GPU may complete nothing
static _Atomic uint64_t g_sw_ext[2], g_sw_ext_ns;   // waits that went past the game's timeout and ended satisfied / still timed out, and their time past it
static void sw_ext_note(uint64_t start,uint64_t timeout,int ok,const char *part) {
    uint64_t past=now_ns()-start; past=past>timeout?past-timeout:0; atomic_fetch_add(&g_sw_ext_ns,past); uint64_t k=atomic_fetch_add(&g_sw_ext[ok?0:1],1)+atomic_load(&g_sw_ext[ok?1:0]);
    if(k<16 || !(k&(k+1))) LOG("[nvn] SyncWait went %.1f ms past the game's timeout (%.0f ms) while the %s was still working toward it: %s (DM_NVN_SYNC_STALL; %llu such waits, %llu satisfied, %.0f ms past timeouts in all)",
                               past/1e6,timeout/1e6,part,ok?"satisfied":"timed out all the same",(unsigned long long)(k+1),(unsigned long long)atomic_load(&g_sw_ext[0]),atomic_load(&g_sw_ext_ns)/1e6);
}
// Whether the replay can still publish r without anything from the game (nq_mu held): its queue's replay running now, or its first continuation ready to run, or held by an event
// a GPU write the replay issues will satisfy (one in flight, or a SignalEvent in the continuation it runs now or in another queue's continuations it reaches before any wait
// not yet resolved); not an event value only the game writes, a WRITE of a value the wait refuses (nq_worker's own rule), nor (depth 4 at most) a receipt of another queue that
// is itself stuck on the game
static int nq_sig_ok(const nq_node *x,const nq_node *e) { return x->kind==NQ_COMMANDS && x->event==e->event && (x->mode==1 || nq_predicate(x->value,e->mode,e->value)); }   // (an ADD may)
static int nq_toward(const nq_receipt *r,int depth);
// Whether the replay passes event wait e without the game, as nq_worker would: s, a SignalEvent of its word ahead of it in its own queue (NULL: none), decides; else a GPU write in
// flight (an ADD, or a WRITE of a value it takes), else the word's value now
static int nq_ev_pass(const nq_node *e,const nq_node *s) {
    if(s) return s->mode==1 || nq_predicate(s->value,e->mode,e->value);
    if(nq_event_pending(e->event)>mtl_completed_fence()) { const nq_event_write *w=nq_event_write_of(e->event); return !w || !w->exact || nq_predicate(w->value,e->mode,e->value); }
    return nq_predicate(atomic_load_explicit((_Atomic uint32_t *)e->event,memory_order_acquire),e->mode,e->value);
}
// A SignalEvent satisfying e that the replay reaches without the game: in the continuation it runs now, or in another queue before a wait there it cannot pass (each wait on the way
// judged as nq_worker would, with that queue's own SignalEvents met so far; a sync wait through nq_toward, depth 4 at most)
static int nq_sig_ahead(const nq_queue *q,const nq_node *e,int depth) {
    if(nq_run_n && nq_sig_ok(nq_run_n,e)) return 1;
    for(nq_queue *p=nq_queues;p;p=p->next) { if(p==q) continue;   // (the waiting queue's own later signals come after its wait)
        const nq_node *sig[8]; int ns=0;   // this queue's SignalEvents met so far (and the one it runs now)
        if(p==nq_run_q && nq_run_n && nq_run_n->kind==NQ_COMMANDS && nq_run_n->event) sig[ns++]=nq_run_n;
        for(nq_job *j=p->first;j;j=j->next) for(nq_node *x=j->first;x;x=x->next) {
            if(x->kind==NQ_EVENT && x->event) { const nq_node *s=NULL; for(int i=ns;i--;) if(sig[i]->event==x->event) { s=sig[i]; break; }
                if(!nq_ev_pass(x,s)) goto next; }
            if(x->kind==NQ_SYNC && x->receipt && !x->receipt->published && !nq_toward(x->receipt,depth+1)) goto next;
            if(nq_sig_ok(x,e)) return 1;
            if(x->kind==NQ_COMMANDS && x->event) { if(ns<8) sig[ns++]=x; else goto next; } }   // (out of room: stopped there)
        next:; }
    return 0;
}
static int nq_toward(const nq_receipt *r,int depth) {
    if(!r || r->published) return 1;
    if(nq_test_held) return 0;   // (unit tests: the replay takes no work while held)
    nq_queue *q=r->q; if(!q || depth>4) return 0;
    if(nq_run_q==q) return 1;
    if(!q->first) return 0;
    nq_node *n=q->first->first; if(!n) return 1;   // its job's end: the next scan publishes the receipt
    if(n->kind==NQ_EVENT && n->event) return nq_ev_pass(n,NULL) || nq_sig_ahead(q,n,depth);
    if(n->kind==NQ_SYNC && n->receipt && !n->receipt->published) return nq_toward(n->receipt,depth+1);
    return 1;
}
// GPU work completed, for nq_gpu_wait's progress rule: a backend that splits a submission returns something finer (gfx_vk.c: chunks completed, which a cut in the middle of a
// submission moves before its NVN fence does; Kirby Air Riders cuts about 29 a frame, DM_VK_MID_DRAWS)
__attribute__((weak)) uint64_t mtl_gpu_progress(void) { return mtl_completed_fence(); }
// DM_NVN_SYNC_PROBE=1 (env.txt; a diagnostic, off by default): a blocking SyncWait's GPU wait measured against the chunks in flight (gfx_vk.c mtl_sync_probe_begin): how much of it
// came after the last chunk the game could depend on beyond its GPU work had completed, logged every 300 waits. The wait itself is unchanged. A backend without chunks: none
__attribute__((weak)) int mtl_sync_probe_begin(uint64_t fence, uint64_t p[5]) { (void)fence; (void)p; return 0; }
__attribute__((weak)) void mtl_sync_probe_end(const uint64_t p[5], int ok) { (void)p; (void)ok; }
// mtl_wait, and past its time, while the GPU still completes work toward the fence and the wait is under sync_stall_cap from start (DM_NVN_SYNC_STALL); *past: it went on. Work the
// replay holds on its open chunk (DM_VK_COMMIT_DEFER, mtl_commit_held) counts as on its way
static int nq_gpu_wait(int (*w)(uint64_t,uint64_t),uint64_t fence,uint64_t left,uint64_t start,int stall,int *past) {
    if(w(fence,left)) return 1;
    if(!stall || left==UINT64_MAX) return 0;
    for(;;) { if(mtl_completed_fence()>=fence) return 1;
        if(now_ns()-start>=sync_stall_cap()) return 0;
        uint64_t p0=mtl_gpu_progress(); int held=mtl_commit_held && mtl_commit_held();
        *past=1; if(w(fence,NQ_GPU_SLICE)) return 1;
        if(mtl_gpu_progress()==p0 && !held && !(mtl_commit_held && mtl_commit_held())) return 0; }
}
int nvn_sync_wait(const sync_t *s,uint64_t timeout) {
    uint64_t start=now_ns(),fence=0; pthread_mutex_lock(&nq_mu);
    uint64_t afr=0, aage=0; if(s->fenced==3 && timeout) { const nq_receipt *r=(const nq_receipt *)(uintptr_t)s->fence; afr=dm_nvn_frame_count()-r->frame; aage=start-r->made; }
    uint64_t limit=timeout, gto=timeout; int ext=0, gp=0;   // limit: when the wait for the encoding ends, moved on in slices past the game's timeout (gto) while the replay works toward the receipt
    while(!nq_sync_encoded(s,&fence)) {
        uint64_t elapsed=now_ns()-start;
        if(timeout!=UINT64_MAX && elapsed>=limit) {
            if(s->fenced==3 && sync_stall_for(gto) && elapsed<sync_stall_cap() && nq_toward((const nq_receipt *)(uintptr_t)s->fence,0)) { limit=elapsed+NQ_STALL_SLICE; ext=1; }
            else { pthread_mutex_unlock(&nq_mu); if(ext) sw_ext_note(start,gto,0,"replay"); return 0; }
        }
        if(timeout==UINT64_MAX) pthread_cond_wait(&nq_cv,&nq_mu);
        else { uint64_t left=limit-elapsed; struct timespec ts={(time_t)(left/1000000000ull),(long)(left%1000000000ull)}; pthread_cond_timedwait_relative_np(&nq_cv,&nq_mu,&ts); }
    }
    pthread_mutex_unlock(&nq_mu); uint64_t enc_end=now_ns(),elapsed=enc_end-start;
    if(ext) timeout=elapsed<UINT64_MAX-NQ_STALL_SLICE?elapsed+NQ_STALL_SLICE:UINT64_MAX;   // past the game's timeout already: the GPU part gets a slice, then nq_gpu_wait's progress rule
    // DM_NVN_SYNC_ENCODED=1 (off by default): a blocking wait on a queue receipt ends once the replay has encoded up to it, before the GPU has run it. Kirby Air Riders on an
    // AYN Thor waits on the frame it has just fenced (0.6 ms before), 18 ms for the encoding and 6 ms for the GPU's tail, and the GPU then idles while it makes the next frame
    { static int early=-1; if(early<0) { const char *e=getenv("DM_NVN_SYNC_ENCODED"); early=e && *e=='1'; if(early) LOG("[nvn] DM_NVN_SYNC_ENCODED=1: SyncWait on a queue receipt ends when it is encoded, not when the GPU has run it"); }
      if(early && timeout && s->fenced==3) { atomic_fetch_add(&g_nqw_fr,afr); atomic_fetch_add(&g_nqw_age,aage); nq_wait_note(elapsed,0,0); if(ext) sw_ext_note(start,gto,1,"replay"); return 1; } }
    // DM_NVN_SYNC_GUARD=1 (gfx_vk_guard.inc): the same early end, the placed pools write-guarded until the GPU has run the fence (a game write meanwhile waits for it)
    if(timeout && s->fenced==3 && !t_nq_finish && mtl_guard_arm && !mtl_wait(fence,0) && mtl_guard_arm(fence)) { atomic_fetch_add(&g_nqw_fr,afr); atomic_fetch_add(&g_nqw_age,aage); nq_wait_note(elapsed,0,0); if(ext) sw_ext_note(start,gto,1,"replay"); return 1; }
    if(timeout && !mtl_wait(fence,0)) {   // a wait that blocks (a poll with timeout 0 is not counted)
        uint64_t pr[5]; int probe=mtl_sync_probe_begin(fence,pr);   // DM_NVN_SYNC_PROBE (above): measures, changes nothing
        uint64_t behind=mtl_last_fence()-fence; int ok=nq_gpu_wait(mtl_wait,fence,timeout==UINT64_MAX?timeout:elapsed>=timeout?0:timeout-elapsed,start,sync_stall_for(gto),&gp);
        if(probe) mtl_sync_probe_end(pr,ok);
        if(ext || gp) sw_ext_note(start,gto,ok,gp?"GPU":"replay");
        atomic_fetch_add(&g_nqw_fr,afr); atomic_fetch_add(&g_nqw_age,aage); nq_wait_note(elapsed,now_ns()-enc_end,behind); return ok;
    }
    if(timeout && elapsed>100000) { atomic_fetch_add(&g_nqw_fr,afr); atomic_fetch_add(&g_nqw_age,aage); nq_wait_note(elapsed,0,0); }
    int ok=mtl_wait(fence,0) || mtl_wait(fence,timeout==UINT64_MAX?timeout:elapsed>=timeout?0:timeout-elapsed);
    if(ext) sw_ext_note(start,gto,ok,"replay");
    return ok;
}
void nvn_queue_wait_sync(queue_t *q,const sync_t *s) {
    nvn_cap_queue(q->serial,1);
    pthread_once(&nq_once,nq_start); nq_job *j=nq_job_new(); if(!j) die("queue wait allocation failed"); j->receipt=nq_new();
    pthread_mutex_lock(&nq_mu); nq_snapshot_sync(nq_append(j,NQ_SYNC),s); nq_enqueue(nq_get(q),j); pthread_mutex_unlock(&nq_mu);
}
void nvn_queue_finish(queue_t *q) { sync_t s={0}; nvn_queue_fence(q,&s); t_nq_finish=1; nvn_sync_wait(&s,UINT64_MAX); t_nq_finish=0; nvn_sync_release(&s);
    pthread_mutex_lock(&nq_mu); uint64_t present=nq_get(q)->present; pthread_mutex_unlock(&nq_mu);
    if(present) mtl_present_wait(present);
}
void nvn_queue_forget(queue_t *q) { nvn_queue_finish(q); pthread_mutex_lock(&nq_mu); nq_queue **p=&nq_queues; while(*p && (*p)->serial!=q->serial) p=&(*p)->next; if(*p) { nq_queue *old=*p; *p=old->next; nq_put(old->tail); free(old); } pthread_mutex_unlock(&nq_mu); }
