// ---- DM_BOT_ITEMS: what lies about in the world, on the lower screen's map (12-23, the user on Kirby Air Riders' City Trial: 
//) ----
// The game's own small map holds no items, so their places are read from its memory: every item is a slot of one array (its objects all start with the same type pointer).
//   DM_BOT_ITEMS=vt,stride,pos,id,kind (hex)   the type pointer's offset from main, a slot's size, and the offsets of the item's place (3 floats), its id (top digit 6; f: the
//                          slot is empty) and its kind. The array is looked for by a thread of its own when the map comes up: one slot's worth read every 2 MB of the
//                          writable mappings (the array is larger than that), then its first slot and its count by the type pointer. Checked at each frame's read (process_vm_readv: a page
//                          freed meanwhile fails, it does not fault); nothing is written into the game
//                                              two more: a word that is 0 while the thing is not out in the city (it is not shown then), and the kind it is now (kind is what the place was made with)
//   DM_BOT_ITEMS_M=vt,stride,ptr,pos,id,kind,busy (hex)   the machines standing about: an array of its own (found the same way), each entry's pointer at ptr to an object with the
//                          place, id (top digit 1) and kind; the entry's word at busy is 0 while nobody rides it (only those are shown). Their kinds: DM_BOT_ITEMS_KINDS' m<k>, a 128x128 icon
//   DM_BOT_ITEMS_MAP=fs,w,h                    the draw of the island's picture (its second texture w x h), whose instance record says where the picture lies on the small map this frame
//   DM_BOT_ITEMS_UV=a,b,c,d,e,f                a place (x, z) in the world is at u = a x + b z + c, v = d x + e z + f of that quad (0..1)
//   DM_BOT_ITEMS_KINDS=k[-k]:hash[@WxH[,u,v,s]][*]|...   the kinds shown and the game's own picture for each: the texture (256x256 unless @WxH) whose storage has that hash (found among
//                          the registered textures as soon as the game has loaded it, drawn or not). With u,v,s: a square piece of it (0..1), as a box's side. *: a twinkle around it. m<k>: a
//                          machine. Kinds not listed are not shown. (12-23, the user: , )
//   DM_BOT_ITEMS_SIZE=px[,px]                  a mark's width in lower screen pixels (default 40), a machine's (default the same)
//   DM_BOT_ITEMS_DUMP=w,h (a test's)   the registered textures of that size, their storage as it is, written to <DM_BOT_ITEMS_DUMPTO> once
//   DM_BOT_ITEMS_R=vt,stride,pos,id (hex)      the riders' array (16: looked for at every 14 slots): the player's own (id 20000000) height, for:
//   DM_BOT_ITEMS_LEVEL=up,down                 what lies this much higher than the player is shaded with a green outline, this much lower with a red one (12-23, the user's rule)
//   DM_BOT_ITEMS_SHEET=w,h,page[,fmt[,serial]] (a test's)   the registered textures of that size (0,0: any), from that serial on, in rows of 10 by serial (logged), instead of the marks
//   DM_BOT_ITEMS_AS=k (a test's)   the first four empty machines get the kinds k..k+3, so the game's own label says what each kind is; i<k>: one patch becomes kind k, once
//   DM_BOT_ITEMS_BRING=k[*n],... (a test's)    n items of a kind (m<k>: a machine) held in a row before the player (@k: on the player), to see what they are (their slots are logged)
//   DM_BOT_ITEMS_LOG=1 (a test's)              the map quad's record with DM_BOT_ITEMS_ME=<hex address of 3 floats>, the kinds in the world once in a while, the hashes of the 256x256 textures drawn
#include <sys/uio.h>
uint64_t vkb_main_base(void);   // front_bot.inc
static const uint32_t g_item_fs[] = {
#include "shaders/bot_item_frag.inc"
};
#define MI_N 1024
#define MI_K 192
typedef struct { uint8_t h[0x48]; float p[3]; int32_t out, now; } mi_slot;
typedef struct { uint64_t vt, stride; _Atomic uint64_t base; _Atomic int n, busy; uint64_t looked_at; const char *nm; } mi_arr;
static struct { int gen, on, log; mi_arr a[3]; uint64_t rpos, rid; float up, down, me[3]; int have_me, live; uint64_t pos, id, kind, out, know, mptr, mpos, mid, mkind, mbusy; char fs[17]; uint32_t mw, mh; float uv[6], size, msize;
    struct { int k, k2, m, pt, sil, tw, cat, off, seen; float c[3], rgb[3]; uint32_t hash, w, h; vtex *im; VkImageView v; VkDescriptorSet ds; } k[MI_K]; int nk, icons; uint64_t treg_seen;
    float m[8]; int g; uint64_t m_f; VkFramebuffer fb[3]; vtex *fbim[3]; VkPipeline pipe; VkShaderModule fsm; VkDescriptorPool dp; } MI = {.gen = -1};
static uint64_t mi_bad[4096]; static int mi_nb;   // serials already hashed and not wanted
static int mi_rd(uint64_t a, void *out, size_t n) { struct iovec l = {out, n}, r = {(void *)(uintptr_t)a, n}; return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n; }
static int mv_cat(int k, int m); static void mv_init(void);
static void mi_init(void) {
    MI.gen = atomic_load(&vkb_bot_regen); MI.on = 0; const char *e = getenv("DM_BOT_ITEMS"); if (!e || !*e) return;
    unsigned long long a, b, c, d, f, o = 0, kn = 0; unsigned w = 0, h = 0; int nq = sscanf(e, "%llx,%llx,%llx,%llx,%llx,%llx,%llx", &a, &b, &c, &d, &f, &o, &kn); if (nq < 5 || b < 0x48 || d > 0x40 || f > 0x44) { LOG("[RED] [bot] DM_BOT_ITEMS=\"%s\" not understood", e); return; }
    MI.a[0].vt = a; MI.a[0].stride = b; MI.a[0].nm = "items"; MI.pos = c; MI.id = d; MI.kind = f; MI.out = o; MI.know = kn; MI.live = nq == 7;
    { unsigned long long q[7]; e = getenv("DM_BOT_ITEMS_M"); MI.a[1].vt = 0; if (e && *e) { if (sscanf(e, "%llx,%llx,%llx,%llx,%llx,%llx,%llx", q, q + 1, q + 2, q + 3, q + 4, q + 5, q + 6) == 7 && q[4] <= 0x40 && q[5] <= 0x44 && q[1] >= 0x48) {
        MI.a[1].vt = q[0]; MI.a[1].stride = q[1]; MI.a[1].nm = "machines"; MI.mptr = q[2]; MI.mpos = q[3]; MI.mid = q[4]; MI.mkind = q[5]; MI.mbusy = q[6]; } else LOG("[RED] [bot] DM_BOT_ITEMS_M=\"%s\" not understood", e); } }
    { unsigned long long q[4]; e = getenv("DM_BOT_ITEMS_R"); MI.a[2].vt = 0; if (e && *e) { if (sscanf(e, "%llx,%llx,%llx,%llx", q, q + 1, q + 2, q + 3) == 4 && q[1] >= 0x48 && q[3] <= 0x40) { MI.a[2].vt = q[0]; MI.a[2].stride = q[1]; MI.a[2].nm = "riders"; MI.rpos = q[2]; MI.rid = q[3]; } else LOG("[RED] [bot] DM_BOT_ITEMS_R=\"%s\" not understood", e); } }
    e = getenv("DM_BOT_ITEMS_LEVEL"); if (!e || sscanf(e, "%f,%f", &MI.up, &MI.down) != 2 || MI.up <= 0 || MI.down <= 0) MI.up = MI.down = 0;
    e = getenv("DM_BOT_ITEMS_MAP"); if (!e || sscanf(e, "%16[^,],%u,%u", MI.fs, &w, &h) != 3) return; MI.mw = w; MI.mh = h;
    e = getenv("DM_BOT_ITEMS_UV"); float *q = MI.uv; int uv = e && sscanf(e, "%f,%f,%f,%f,%f,%f", q, q + 1, q + 2, q + 3, q + 4, q + 5) == 6; if (!uv) memset(q, 0, sizeof MI.uv);
    e = getenv("DM_BOT_ITEMS_SIZE"); MI.size = e && atof(e) > 0 ? (float)atof(e) : 40.f; { const char *c2 = e ? strchr(e, ',') : NULL; MI.msize = c2 && atof(c2 + 1) > 0 ? (float)atof(c2 + 1) : MI.size; } e = getenv("DM_BOT_ITEMS_LOG"); MI.log = e && *e == '1';
    e = getenv("DM_BOT_ITEMS_KINDS"); static char buf[8192]; char *sv = NULL; snprintf(buf, sizeof buf, "%s", e ? e : ""); int n = 0;
    for (char *t = strtok_r(buf, "|", &sv); t && n < MI_K; t = strtok_r(NULL, "|", &sv)) { int k, mm = *t == 'm' ? 1 : *t == 'r' ? 2 : 0; unsigned hs = 0, tw_ = 256, th_ = 256; float c3[3] = {0, 0, 0}; int k2 = -1; if (sscanf(t + (mm > 0), "%d-%d:%x", &k, &k2, &hs) != 3 && (k2 = -1, sscanf(t + (mm > 0), "%d:%x", &k, &hs) != 2)) { LOG("[RED] [bot] items: \"%s\" not understood (k[-k]:hash[@WxH[,u,v,s]][*])", t); continue; }
        const char *at = strchr(t, '@'); if (at) sscanf(at + 1, "%ux%u,%f,%f,%f", &tw_, &th_, c3, c3 + 1, c3 + 2);
        if (n >= MI.nk || MI.k[n].hash != hs) { MI.k[n].hash = hs; MI.k[n].im = NULL; MI.treg_seen = 0; MI.icons = 0; mi_nb = 0; }   // (a live change's old icon is left: tests only)
        MI.k[n].k = k; MI.k[n].k2 = k2 < k ? k : k2; MI.k[n].m = mm; MI.k[n].w = tw_; MI.k[n].h = th_; MI.k[n].tw = strchr(t, '*') != NULL; MI.k[n].pt = strchr(t, '#') ? 1 : strchr(t, '~') ? 2 : strchr(t, '^') ? 3 : 0; { const char *z = strchr(t, '%'); unsigned rgb = 0; MI.k[n].sil = z && sscanf(z + 1, "%6x", &rgb) == 1; for (int j = 0; j < 3; j++) MI.k[n].rgb[j] = powf((float)(rgb >> (16 - 8 * j) & 255) / 255.f, 2.2f); } memcpy(MI.k[n].c, c3, sizeof c3); n++; }
    for (int i = 0; i < n; i++) MI.k[i].cat = mv_cat(MI.k[i].k, MI.k[i].m); MI.nk = n; mv_init();   // (the kinds first: what is hidden is set on them; the other way round the saved choices did nothing until a button was touched)
    MI.on = uv || MI.log; LOG("[bot] items: %d kinds on the map%s", n, uv ? "" : " (no DM_BOT_ITEMS_UV: only logged)");
}
static int mp_on_now(uint64_t now); static const float *mp_uv(void); static int mp_live(void); static void mp_way(float *w);   // DM_BOT_PLAN, below
static void *mi_look(void *x) {
    mi_arr *A = x; uint64_t mb = vkb_main_base(), want = mb + A->vt, lo = 0, hi = 0, hit = 0, st = A->stride; int nr = 0; uint8_t *buf = malloc(st + 8); FILE *f = buf && mb ? fopen("/proc/self/maps", "r") : NULL; char l[512]; int more = f != NULL;
    while (more && !hit) {
        unsigned long long a = 0, b = 0; char pm[8] = "", nm[256] = ""; more = fgets(l, sizeof l, f) != NULL; int use = more && sscanf(l, "%llx-%llx %7s %*s %*s %*s %255[^\n]", &a, &b, pm, nm) >= 3 && pm[0] == 'r' && pm[1] == 'w'
            && !strstr(nm, "/dev/") && !strstr(nm, "[stack") && !strstr(nm, "kgsl") && !strstr(nm, ".so") && !strstr(nm, "dalvik") && !strstr(nm, ".art") && !strstr(nm, ".oat") && b - a <= (8ull << 30);
        if (use && a == hi) { hi = b; continue; }   // mappings that touch are one
        for (uint64_t o = lo; !hit && o + st + 8 <= hi; o += A == &MI.a[2] ? 14 * st : 2 << 20) { nr++; if (!mi_rd(o, buf, st + 8)) continue; for (uint64_t i = 0; i < st; i += 8) if (*(uint64_t *)(buf + i) == want) { uint64_t v = 0; if (mi_rd(o + i + st, &v, 8) && v == want) { hit = o + i; break; } } }
        lo = use ? a : 0; hi = use ? b : 0; }
    if (f) fclose(f); free(buf);
    if (hit) { uint64_t v; int n = 1; for (int j = 0; j < MI_N && mi_rd(hit - st, &v, 8) && v == want; j++) hit -= st; while (n < MI_N && mi_rd(hit + (uint64_t)n * st, &v, 8) && v == want) n++; atomic_store(&A->n, n); atomic_store(&A->base, hit); }
    static int nl; if (nl++ < 12) LOG("[bot] items: the %s: %s (%d reads, %d slots)", A->nm, hit ? "array found" : "no array yet, looked for again", nr, hit ? atomic_load(&A->n) : 0);
    atomic_store(&A->busy, 0); return NULL;
}
// the array's first slot, or 0: then looked for by a thread of its own, every 90 frames
static uint64_t mi_base(mi_arr *A, uint64_t now) {
    uint64_t b = atomic_load(&A->base); if (b || !A->vt) return b;
    if (!atomic_load(&A->busy) && (!A->looked_at || now >= A->looked_at + 90)) { A->looked_at = now; atomic_store(&A->busy, 1); pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED); if (pthread_create(&t, &a, mi_look, A)) atomic_store(&A->busy, 0); pthread_attr_destroy(&a); }
    return 0;
}
static uint32_t mi_hash(const tex_t *t);
static void mi_dump(void) {   // DM_BOT_ITEMS_DUMP
    static int done; const char *e = getenv("DM_BOT_ITEMS_DUMP"), *to = getenv("DM_BOT_ITEMS_DUMPTO"); unsigned w, h; if (done || !e || !to || sscanf(e, "%u,%u", &w, &h) != 2) return; done = 1; FILE *f = fopen(to, "wb"); if (!f) return; int n = 0;
    pthread_mutex_lock(&g_reg_mu); for (int i = 0; i < g_ntreg; i++) { const tex_t *t = &g_treg[i].t; if (!g_treg[i].ok || t->d.width != w || t->d.height != h || t->d.target != NVN_TEXTURE_TARGET_2D || !t->mem || t->L.size > 1 << 20) continue; uint8_t *b = malloc((size_t)t->L.size); if (!b) continue;
        if (mi_rd((uint64_t)(uintptr_t)t->mem, b, (size_t)t->L.size)) { uint32_t q[8] = {(uint32_t)t->serial, (uint32_t)t->d.format, w, h, t->L.tileH, t->L.bpb, (uint32_t)t->L.size, mi_hash(t)}; fwrite(q, 4, 8, f); fwrite(b, 1, (size_t)t->L.size, f); n++; } free(b); }
    pthread_mutex_unlock(&g_reg_mu); fclose(f); LOG("[bot] items: %d textures of %ux%u written", n, w, h);
}
static uint32_t mi_hash(const tex_t *t) {   // of its storage (at most 87 KB: a 256x256 picture of 8 bits a texel with its smaller levels); 0: not readable
    size_t n = t->L.size > 87040 ? 87040 : (size_t)t->L.size; static uint8_t b[87040]; if (!t->mem || n < 256 || !mi_rd((uint64_t)(uintptr_t)t->mem, b, n)) return 0; uint32_t h = 2166136261u; for (size_t i = 0; i + 4 <= n; i += 4) { uint32_t w; memcpy(&w, b + i, 4); h = (h ^ w) * 16777619u; h ^= h >> 13; } return h ? h : 1;
}
// bot_pick, a draw taken: the island's picture: its record of this frame, and the group it goes below by
// ---- the map's view (12-23, the user: 
//) ----
// The map's draws are placed by their instance records (224 bytes, the first 32 the quad's matrix); drawn below, each gets a private copy with its place turned, scaled and moved
// (mv_bind): the island's own pieces whole, small ones (dots, the arrow: DM_BOT_ITEMS_ARROW=group,scale) only moved and turned, at their own size. Still: the island upright,
// kept over the whole screen where it is large enough, the arrow moving on it. The choice is kept in <game folder>/map_view.txt
//   DM_BOT_ITEMS_CATS=icon kind:kinds|...   the buttons along the bottom: which kinds each shows or hides (a-b,c; m: the machines), with that kind's icon on it
const char *vkb_game_dir(void);   // front_bot.inc
#define MU_N 10
static struct { _Atomic int still, s; int loaded, had, nw, drag, ag, ev, dc; float as, P[2], C[2], r[4], z; uint64_t f; } MV = {.still = 1, .s = 300, .ag = -1, .ev = -1};   // s: the slider, 0..1000; r: the turn alone
static struct { char t; int ic[3], open, size, hit; double at, press, hat; } g_mc[MU_N]; static int g_nmc;   // the buttons: open since at; size: its own slider (500: as they are); hit: the cell pressed last
static uint32_t g_mhid[160]; static int g_nmhid;   // what is hidden, by its icon's hash
static double mv_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
static int mv_hid(uint32_t h) { for (int i = 0; i < g_nmhid; i++) if (g_mhid[i] == h) return 1; return 0; }
static void mv_hide(uint32_t h, int on) { int i = 0; while (i < g_nmhid && g_mhid[i] != h) i++; if (on && i == g_nmhid && i < 160) g_mhid[g_nmhid++] = h; else if (!on && i < g_nmhid) g_mhid[i] = g_mhid[--g_nmhid]; for (int q = 0; q < MI.nk; q++) if (MI.k[q].hash == h) MI.k[q].off = on; }
static float mv_size(int c) { return c < 0 || c >= g_nmc ? 1 : powf(2.8f, (float)(g_mc[c].size - 500) / 500.f); }
static void mv_load(void) { if (MV.loaded) return; MV.loaded = 1; char p[700], l[64]; snprintf(p, sizeof p, "%s/map_view.txt", vkb_game_dir()); FILE *f = fopen(p, "r"); int a; unsigned h; if (!f) return; g_nmhid = 0; MV.had = 1;
    while (fgets(l, sizeof l, f)) { char c; if (sscanf(l, "still=%d", &a) == 1) MV.still = a != 0; else if (sscanf(l, "new=%d", &a) == 1) MV.nw = a; else if (sscanf(l, "zoom=%d", &a) == 1) MV.s = a < 0 ? 0 : a > 1000 ? 1000 : a; else if (sscanf(l, "size %c=%d", &c, &a) == 2) { for (int i = 0; i < g_nmc; i++) if (g_mc[i].t == c) g_mc[i].size = a < 0 ? 0 : a > 1000 ? 1000 : a; } else if (sscanf(l, "hide=%x", &h) == 1 && g_nmhid < 160) g_mhid[g_nmhid++] = h; } fclose(f); }
static void mv_save(void) { char p[700]; snprintf(p, sizeof p, "%s/map_view.txt", vkb_game_dir()); FILE *f = fopen(p, "w"); if (!f) return; fprintf(f, "still=%d\nzoom=%d\nnew=1\n", MV.still, MV.s); for (int i = 0; i < g_nmc; i++) fprintf(f, "size %c=%d\n", g_mc[i].t, g_mc[i].size); for (int i = 0; i < g_nmhid; i++) fprintf(f, "hide=%x\n", g_mhid[i]); fclose(f); }
static int mv_cat(int k, int m) {   // the button a kind belongs to (-1: none, always shown)
    const char *e = getenv("DM_BOT_ITEMS_CATS"); char b[400], *sv = NULL, *s2 = NULL; int n = 0; snprintf(b, sizeof b, "%s", e ? e : "");
    for (char *t = strtok_r(b, "|", &sv); t && n < MU_N; t = strtok_r(NULL, "|", &sv), n++) { char *c = strchr(t, ':'); if (!c) continue; for (char *q = strtok_r(c + 1, ",", &s2); q; q = strtok_r(NULL, ",", &s2)) { int a, z; if (*q == 'm' || *q == 'r') { if (m == (*q == 'm' ? 1 : 2)) return n; continue; } if (m) continue; int g = sscanf(q, "%d-%d", &a, &z); if (g == 1) z = a; if (g >= 1 && k >= a && k <= z) return n; } }
    return -1; }
static void mv_init(void) {
    const char *e = getenv("DM_BOT_ITEMS_CATS"); char b[400], *sv = NULL; snprintf(b, sizeof b, "%s", e ? e : ""); int n = 0, ev = -1;
    for (char *t = strtok_r(b, "|", &sv); t && n < MU_N; t = strtok_r(NULL, "|", &sv)) { if (g_mc[n].t != *t) { memset(&g_mc[n], 0, sizeof g_mc[n]); g_mc[n].t = *t; char *z = strchr(t, '/'); g_mc[n].ic[0] = -1; if (z) sscanf(z, "/%d/%d/%d", g_mc[n].ic, g_mc[n].ic + 1, g_mc[n].ic + 2); char *q = strchr(t, '='); g_mc[n].size = q ? atoi(q + 1) : 500; g_mc[n].hit = -1; } if (*t == 'e') ev = n; n++; }
    g_nmc = n; MV.ev = ev; mv_load();
    if (MV.had && !MV.nw && (e = getenv("DM_BOT_ITEMS_NEW")) && *e) { char l[200]; snprintf(l, sizeof l, "%s", e); sv = NULL; for (char *t = strtok_r(l, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) for (int q = 0, k = atoi(t); q < MI.nk; q++) { if (MI.k[q].m || MI.k[q].k != k || mv_hid(MI.k[q].hash)) continue;   // DM_BOT_ITEMS_NEW=k,...: kinds shown only since choices were first saved: hidden like the rest of their button where most of it is
        int c = mv_cat(k, 0), hd = 0, sh = 0; for (int z = 0; z < MI.nk; z++) if (!MI.k[z].m && mv_cat(MI.k[z].k, 0) == c) { if (mv_hid(MI.k[z].hash)) hd++; else sh++; } if (hd > sh) mv_hide(MI.k[q].hash, 1); } MV.nw = 1; }
    for (int q = 0; q < MI.nk; q++) MI.k[q].off = mv_hid(MI.k[q].hash);
    e = getenv("DM_BOT_ITEMS_ARROW"); MV.ag = -1; if (e && sscanf(e, "%d,%f", &MV.ag, &MV.as) != 2) MV.ag = -1; }
// the frame's view, from the island's record m (the game's, y up) and its rectangle on the game's picture
static float g_mvz = 1;   // DM_BOT_PLAN_ZOOM: this much closer on our own maps, over the whole slider (12-23, the user: )
static void mv_frame(const float *m, const float *a, uint64_t f) {
    float l[4] = {m[0], m[1], -m[4], -m[5]}, t[2] = {m[3], -m[7]}, U = hypotf(l[0], l[2]), V = hypotf(l[1], l[3]); if (!(U > 1 && V > 1)) return;
    float zn = fminf(1, fminf(a[2] / U, (a[3] - 24) / V)), z = zn * powf(3.2f / zn, (float)MV.s / 1000.f) * g_mvz, x[2]; MV.z = z; MV.P[0] = MV.C[0] = a[0] + a[2] / 2; MV.P[1] = MV.C[1] = a[1] + a[3] / 2;
    MV.r[0] = MV.r[3] = 1; MV.r[1] = MV.r[2] = 0;
    if (MV.still) { float c = l[0] / U, s = l[2] / U; MV.r[0] = MV.r[3] = c; MV.r[1] = s; MV.r[2] = -s; x[0] = MV.P[0] - t[0]; x[1] = MV.P[1] - t[1];
        for (int i = 0; i < 2; i++) { float q = z * (MV.r[2 * i] * x[0] + MV.r[2 * i + 1] * x[1]), w = z * (i ? V : U), e0 = i ? 4 : 14, e1 = i ? 22 : 8, lo = MV.C[i] - q;   // lo: the island's edge with the player in the middle; e0, e1: what the slider and the buttons cover
            if (w <= a[2 + i] - e0 - e1) lo = a[i] + e0 + (a[2 + i] - e0 - e1 - w) / 2; else { if (lo > a[i] + e0) lo = a[i] + e0; if (lo + w < a[i] + a[2 + i] - e1) lo = a[i] + a[2 + i] - e1 - w; } MV.C[i] = lo + q; } }
    MV.f = f; }
static void mv_rec(const float *m, float *o, float own) {   // a record as this view places it; own > 0: at its own size times own
    float l[4] = {m[0], m[1], -m[4], -m[5]}, t[2] = {m[3], -m[7]}, k = own > 0 ? own : MV.z, c[2] = {t[0] + (l[0] + l[1]) / 2 - MV.P[0], t[1] + (l[2] + l[3]) / 2 - MV.P[1]}, n[4], d[2];
    for (int i = 0; i < 2; i++) { d[i] = MV.C[i] + MV.z * (MV.r[2 * i] * c[0] + MV.r[2 * i + 1] * c[1]); for (int j = 0; j < 2; j++) n[2 * i + j] = k * (MV.r[2 * i] * l[j] + MV.r[2 * i + 1] * l[2 + j]); }
    o[0] = n[0]; o[1] = n[1]; o[3] = d[0] - (n[0] + n[1]) / 2; o[4] = -n[2]; o[5] = -n[3]; o[7] = -(d[1] - (n[2] + n[3]) / 2); }
static int mv_bind(int slot, uint64_t addr, size_t n, VkBuffer *b, VkDeviceSize *ao) {   // stage_set, a vertex shader's buffer of a draw made below; 1: bound here
    uint64_t f = atomic_load(&g_presents) + 1; (void)slot; if (addr != D.ssbo[0][1].addr || !MI.on || n < 224 || MV.f + 1 < f || !(B.g == MI.g || B.g == MV.ag)) return 0; if (n > 224 * 64) n = 224 * 64;
    uint8_t *d = ar_alloc((n + 15) & ~(size_t)15, b, ao); if (!d) return 0; memcpy(d, (const void *)(uintptr_t)addr, n);
    for (size_t i = 0; i + 224 <= n; i += 224) { float m[8], o[8]; memcpy(m, d + i, 32); memcpy(o, m, 32); float w = fmaxf(hypotf(m[0], m[4]), hypotf(m[1], m[5])), q = fminf(1.4f, fmaxf(.6f, sqrtf(MV.z))); /* (the island pieces are 230 and larger; 100: the mark of an event) */
        mv_rec(m, o, B.g == MV.ag ? MV.as : w < 40 ? q : w < 160 ? 50 * q * mv_size(MV.ev) / w : 0); if (B.g == MI.g && w >= 40 && w < 160 && mv_hid(1)) o[0] = o[1] = o[4] = o[5] = 0; memcpy(d + i, o, 32);
        if (MI.log) { static uint32_t sn[64]; static int ns; uint32_t h = (uint32_t)B.g * 1000003u + (uint32_t)(w * 2); int j = 0; while (j < ns && sn[j] != h) j++; if (j == ns && ns < 64) { sn[ns++] = h; LOG("[bot] map piece: group %d record %zu of %zu, %.0f x %.0f at %.0f,%.0f", B.g, i / 224, n / 224, hypotf(m[0], m[4]), hypotf(m[1], m[5]), m[3], -m[7]); } } }
    return 1; }
enum { MU_SX = 26, MU_SY = 300, MU_SW = 64, MU_SH = 540, MU_BY = 200, MU_CW = 104, MU_CG = 16, MU_CY = 962, MU_CELL = 104, MU_PAD = 18, MU_ROW = 76 };   // the slider, the still button over it, the buttons below (lower screen pixels)
static uint64_t g_mcs[MU_N];   // the frame something of a button's was last about
static int mu_there(int c) { return !mp_live() || atomic_load(&g_presents) < g_mcs[c] + 600; }   // on a map of our own, only the buttons with something to show
static float mu_chip_x(int i) { int n = 0, b = 0; for (int j = 0; j < g_nmc; j++) if (mu_there(j)) { n++; b += j < i; } return mu_there(i) ? (1240.f - (float)(n * (MU_CW + MU_CG) - MU_CG)) / 2 + (float)(b * (MU_CW + MU_CG)) : -4000; }
static int mu_cells(int c, int *o) {   // a bubble's cells: each picture once (a kind's index; -1: the events' mark); the first cell, all of them on or off, is not counted
    int n = 0; if (c == MV.ev) { o[0] = -1; return 1; }
    for (int q = 0; q < MI.nk && n < 90; q++) { if (MI.k[q].cat != c || !MI.k[q].im || (MI.k[q].m == 2 && !MI.k[q].seen)) continue; int d = 0; for (int j = 0; j < n && !d; j++) d = MI.k[o[j]].hash == MI.k[q].hash; if (!d) o[n++] = q; } return n; }
static float mi_clock(void) { return (float)fmod(mv_now(), 64.0); }   // the patches' streaks
static uint32_t mu_hash(int q) { return q < 0 ? 1u : MI.k[q].hash; }
typedef struct { float x, y, w, h, ax; int n, cols, o[90]; } mu_pan;
static void mu_panel(int c, mu_pan *p) {   // where a button's bubble opens
    p->n = mu_cells(c, p->o); int k = p->n + 1, cols = 4; while (cols < 10 && cols * (cols * 5 / 8) < k) cols++; if (k < cols) cols = k < 4 ? 4 : k; p->cols = cols; int rows = (k + cols - 1) / cols;
    p->w = (float)(cols * MU_CELL + 2 * MU_PAD); p->h = (float)(rows * MU_CELL + MU_ROW + 2 * MU_PAD); p->ax = mu_chip_x(c) + MU_CW / 2.f; p->x = p->ax - p->w / 2; if (p->x > 1224 - p->w) p->x = 1224 - p->w; if (p->x < 108) p->x = 108; p->y = MU_CY - 30 - p->h; }
static void mu_open(int c, int on) { if (g_mc[c].open == on) return; g_mc[c].open = on; g_mc[c].at = mv_now(); g_mc[c].hit = -1; }
int vkb_map_touch(int act, float fx, float fy) {   // a finger on the lower screen (0 down, 1 moved, 2 up; fractions from the top left); 1: the map's own controls took it
    if (!MI.on || MI.m_f + 10 < atomic_load(&g_presents)) { MV.drag = 0; return 0; } float x = fx * 1240, y = fy * 1080; mu_pan p;
    if (act == 0) { MV.drag = 0; int o = -1; for (int i = 0; i < g_nmc; i++) if (g_mc[i].open) o = i; if (o >= 0) mu_panel(o, &p);
        if (o >= 0 && x >= p.x && x < p.x + p.w && y >= p.y && y < p.y + p.h + 10) { MV.drag = 2; int cx = (int)((x - p.x - MU_PAD) / MU_CELL), cy = (int)((y - p.y - MU_PAD) / MU_CELL), k = cy * p.cols + cx;
            if (y > p.y + p.h - MU_PAD - MU_ROW) { MV.drag = 4; MV.dc = o; } else if (x >= p.x + MU_PAD && y >= p.y + MU_PAD && cx < p.cols && k <= p.n) { g_mc[o].hit = k; g_mc[o].hat = mv_now();
                if (k) mv_hide(mu_hash(p.o[k - 1]), !mv_hid(mu_hash(p.o[k - 1]))); else { int any = 0; for (int i = 0; i < p.n; i++) any |= !mv_hid(mu_hash(p.o[i])); for (int i = 0; i < p.n; i++) mv_hide(mu_hash(p.o[i]), any); if (o != MV.ev) for (int q = 0; q < MI.nk; q++) if (MI.k[q].cat == o) mv_hide(MI.k[q].hash, any);   /* (also those whose picture the game has not loaded yet) */ } } }
        else if (x < MU_SX + MU_SW + 14 && y > MU_SY - 14 && y < MU_SY + MU_SH + 24) MV.drag = 1; else if (x < MU_SX + MU_SW + 26 && y > MU_BY - 20 && y <= MU_SY - 14) { MV.drag = 2; MV.still = !MV.still; }
        else { int h = -1; if (y > MU_CY - 14) for (int i = 0; i < g_nmc; i++) if (x >= mu_chip_x(i) - MU_CG / 2 && x < mu_chip_x(i) + MU_CW + MU_CG / 2) h = i;
            if (h >= 0) { g_mc[h].press = mv_now(); int was = g_mc[h].open; for (int i = 0; i < g_nmc; i++) mu_open(i, i == h && !was); MV.drag = 2; } else if (o >= 0) { mu_open(o, 0); MV.drag = 2; } } }
    if (!MV.drag) return 0; if (MV.drag == 1) { float q = 1 - (y - MU_SY - 62) / (MU_SH - 124); MV.s = (int)(1000 * (q < 0 ? 0 : q > 1 ? 1 : q)); }
    if (MV.drag == 4) { mu_panel(MV.dc, &p); float q = (x - p.x - 70) / (p.w - 160); g_mc[MV.dc].size = (int)(1000 * (q < 0 ? 0 : q > 1 ? 1 : q)); }
    if (act == 2) { MV.drag = 0; mv_save(); LOG("[bot] map view: %s, zoom %d, %d hidden", MV.still ? "still" : "follows", MV.s, g_nmhid); } return 1; }
static float g_mux, g_muy, g_mus = 1;   // the bubble being drawn: everything of it scaled about its tail
static void mu_rect(VkCommandBuffer c, float x, float y, float w, float h, float a, float b, float d, float mode, VkDescriptorSet ds) {
    x = g_mux + (x - g_mux) * g_mus; y = g_muy + (y - g_muy) * g_mus; w *= g_mus; h *= g_mus;
    float kx = 2.f / 1240, ky = 2.f / 1080, y0 = y, y1 = y + h; if (g_origin_ll) { y0 = 1080 - y0; y1 = 1080 - y1; } struct { float box[4], tint[4]; } pc = {{x * kx - 1, y0 * ky - 1, (x + w) * kx - 1, y1 * ky - 1}, {a, b, d, mode}};
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &ds, 0, NULL); vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0); }
static void mu_icon(VkCommandBuffer c, int q, float cx, float cy, float s, int off, VkDescriptorSet any) { if (q < 0) mu_rect(c, cx - s / 2, cy - s / 2, s, s, (float)off, 0, 0, 7, any); else { float sx = MI.k[q].w >= MI.k[q].h ? s : s * (float)MI.k[q].w / (float)MI.k[q].h, sy = MI.k[q].w <= MI.k[q].h ? s : s * (float)MI.k[q].h / (float)MI.k[q].w; if (MI.k[q].pt == 1 || MI.k[q].pt == 2) { sx *= 1.08f; sy *= 1.08f; } if (MI.k[q].sil) { mu_rect(c, cx - sx / 2, cy - sy / 2, sx, sy, MI.k[q].rgb[0], MI.k[q].rgb[1], MI.k[q].rgb[2], off ? 11.75f : 11, MI.k[q].ds); return; } mu_rect(c, cx - sx / 2, cy - sy / 2, sx, sy, (float)off, mi_clock(), MI.k[q].pt == 2 ? 1 : (float)MI.k[q].pt, 1, MI.k[q].ds); } }
static float mu_back(float t) { if (t <= 0) return 0; if (t >= 1) return 1; float u = t - 1; return 1 + 2.7f * u * u * u + 1.7f * u * u; }   // grows past its size and settles
static float mu_bump(double at, double now) { float t = (float)(now - at) / .28f; return t < 0 || t >= 1 ? 1 : 1 + .16f * sinf(9.42478f * t) * (1 - t); }
static void mu_bubble(VkCommandBuffer c, int k, double now, VkDescriptorSet any) {
    float t = (float)(now - g_mc[k].at), g = g_mc[k].open ? mu_back(t / .30f) : t < .13f ? 1 - (t / .13f) * (t / .13f) : 0; if (g < .02f) return; mu_pan p; mu_panel(k, &p);
    g_mux = p.ax; g_muy = MU_CY - 6; g_mus = g; mu_rect(c, p.x, p.y, p.w, p.h, p.w / p.h, 34 / p.h / fminf(p.w / p.h, 1), 5, 5, any); mu_rect(c, p.ax - 20, p.y + p.h - 1, 40, 24, 0, 0, 0, 10, any);
    int shown = 0; for (int i = 0; i < p.n; i++) shown += !mv_hid(mu_hash(p.o[i]));
    for (int i = 0; i <= p.n; i++) { float cx = p.x + MU_PAD + ((float)(i % p.cols) + .5f) * MU_CELL, cy = p.y + MU_PAD + ((float)(i / p.cols) + .5f) * MU_CELL, z = (g_mc[k].open ? mu_back((t - .07f - .014f * (float)i) / .22f) : 1) * (g_mc[k].hit == i ? mu_bump(g_mc[k].hat, now) : 1); if (z < .02f) continue;
        int off = i ? mv_hid(mu_hash(p.o[i - 1])) : !shown; float d = 92 * z; mu_rect(c, cx - d / 2, cy - d / 2, d, d, 1, .5f, off ? 7 : 6, 5, any); if (i) mu_icon(c, p.o[i - 1], cx, cy, 62 * z, off, any); else mu_rect(c, cx - 31 * z, cy - 31 * z, 62 * z, 62 * z, (float)off, 0, 0, 8, any); }
    if (p.n) { float y = p.y + p.h - MU_PAD - MU_ROW / 2.f + 4, x0 = p.x + 70, w = p.w - 160, kx = x0 + w * (float)g_mc[k].size / 1000.f; int q = p.o[p.n / 2]; mu_icon(c, q, p.x + 38, y, 26, 0, any); mu_icon(c, q, p.x + p.w - 46, y, 54, 0, any);   // the size: small to large
        mu_rect(c, x0, y - 4, w, 8, w / 8, .5f, 3, 5, any); mu_rect(c, x0, y - 4, fmaxf(8, kx - x0), 8, fmaxf(8, kx - x0) / 8, .5f, 2, 5, any); mu_rect(c, kx - 21, y - 21, 42, 42, 1, .5f, MV.drag == 4 ? 4 : 2, 5, any); }
    g_mus = 1; }
static void mi_ui(VkCommandBuffer c, int i, vtex *t, uint64_t f) {   // over the finished lower screen: the slider, the still / follow button, the filter buttons and their bubbles
    if (!MI.on || MI.m_f != f || !MI.pipe || !g_nmc) return; VkDescriptorSet any = UN.ds[i]; double now = mv_now(); g_mus = 1;
    if (MI.log) { static char last[64]; const char *e = getenv("DM_BOT_ITEMS_TAP"); int id; float x, y, x2; if (e && strcmp(e, last)) { snprintf(last, sizeof last, "%s", e); int n = sscanf(e, "%d,%f,%f,%f", &id, &x, &y, &x2); if (n >= 3) { vkb_map_touch(0, x / 1240, y / 1080); if (n == 4) vkb_map_touch(1, x2 / 1240, y / 1080); vkb_map_touch(2, (n == 4 ? x2 : x) / 1240, y / 1080); } } }   // DM_BOT_ITEMS_TAP=number,x,y[,x to] (a test's): a finger
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = UN.fb[i], .renderArea = {{0, 0}, {t->w, t->h}}}; cb_barrier(); vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = {0, 0, (float)t->w, (float)t->h, 0, 1}; VkRect2D r = {{0, 0}, {t->w, t->h}}; vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, MI.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &r);
    float cx = MU_SX + MU_SW / 2.f, y0 = MU_SY + 62, h = MU_SH - 124, ky = y0 + h * (1 - (float)MV.s / 1000.f);
    mu_rect(c, MU_SX, MU_SY, MU_SW, MU_SH, (float)MU_SW / MU_SH, .5f, 0, 5, any); mu_rect(c, cx - 3, y0, 6, h, 6 / h, .5f, 3, 5, any);
    mu_rect(c, cx - 13, MU_SY + 28, 26, 6, 26.f / 6, .5f, 2, 5, any); mu_rect(c, cx - 3, MU_SY + 18, 6, 26, 6 / 26.f, .5f, 2, 5, any); mu_rect(c, cx - 13, MU_SY + MU_SH - 34, 26, 6, 26.f / 6, .5f, 2, 5, any);
    mu_rect(c, cx - 23, ky - 23, 46, 46, 1, .5f, MV.drag == 1 ? 4 : 2, 5, any);
    mu_rect(c, cx - 40, MU_BY, 80, 80, 1, .5f, 0, 5, any); mu_rect(c, cx - 34, MU_BY + 6, 68, 68, MV.still ? 0 : 1, 0, 0, 6, any);
    for (int j = 0; j < g_nmc; j++) { if (!mu_there(j)) continue; mu_pan p; p.n = mu_cells(j, p.o); int sh = 0; for (int q = 0; q < p.n; q++) sh += !mv_hid(mu_hash(p.o[q])); float z = mu_bump(g_mc[j].press, now), d = MU_CW * z, x = mu_chip_x(j) + MU_CW / 2.f, y = MU_CY + MU_CW / 2.f;
        mu_rect(c, x - d / 2, y - d / 2, d, d, p.n ? (float)sh / (float)p.n : 0, (float)g_mc[j].open, 0, 9, any);   // round it, how much of it is shown
        if (p.n < 3) { if (p.n) mu_icon(c, p.o[0], x, y, 62 * z, !sh, any); continue; } int o3[3] = {p.o[0], p.o[p.n / 3], p.o[2 * p.n / 3]}; if (g_mc[j].ic[0] >= 0) for (int q = 0; q < 3; q++) for (int k = 0; k < MI.nk; k++) if (MI.k[k].cat == j && MI.k[k].im && g_mc[j].ic[q] >= MI.k[k].k && g_mc[j].ic[q] <= MI.k[k].k2) { o3[q] = k; break; } static const float at[3][2] = {{0, -20}, {-21, 15}, {21, 15}};   // three of its kinds together
        for (int q = 0; q < 3; q++) mu_icon(c, o3[q], x + at[q][0] * z, y + at[q][1] * z, 42 * z, !sh, any); }
    for (int j = 0; j < g_nmc; j++) if (!g_mc[j].open) mu_bubble(c, j, now, any); for (int j = 0; j < g_nmc; j++) if (g_mc[j].open) mu_bubble(c, j, now, any);
    vkCmdEndRenderPass(c); cb_barrier();
}
// a test's (nothing is changed): the 256x256 pictures the game's HUD starts drawing and the items that go beside the player, so a kind can be told by the picture its pickup shows
static void mi_hud(const vtex *t0) {
    if (!MI.log || !t0 || t0->w != 256 || t0->h != 256) return; static struct { uint64_t s, f; uint32_t h; } c[64]; static int n; uint64_t f = atomic_load(&g_presents); int i = 0; while (i < n && c[i].s != t0->serial) i++;
    if (i == n) { if (n == 64) n = i = 0; tex_t t; int ok = 0; pthread_mutex_lock(&g_reg_mu); for (int j = 0; j < g_ntreg && !ok; j++) if (g_treg[j].ok && g_treg[j].t.serial == t0->serial) { t = g_treg[j].t; ok = 1; } pthread_mutex_unlock(&g_reg_mu); c[i].s = t0->serial; c[i].h = ok ? mi_hash(&t) : 0; c[i].f = 0; n++; }
    if (c[i].f + 15 < f) { int k = -1; for (int j = 0; j < MI.nk; j++) if (MI.k[j].hash == c[i].h) { k = MI.k[j].k; break; } if (k >= 0) LOG("[bot] items: HUD shows %08x (listed as kind %d) frame %llu", c[i].h, k, (unsigned long long)f); } c[i].f = f; }
static uint32_t mi_sh(uint64_t serial) { tex_t t; int ok = 0; pthread_mutex_lock(&g_reg_mu); for (int j = 0; j < g_ntreg && !ok; j++) if (g_treg[j].ok && g_treg[j].t.serial == serial) { t = g_treg[j].t; ok = 1; } pthread_mutex_unlock(&g_reg_mu); return ok ? mi_hash(&t) : 0; }
static struct { int n, sl[512], k[512]; float p[512][3]; uint8_t bit[1024]; uint64_t f; } WH;   // DM_BOT_ITEMS_WHERE (a test's): which textures the game draws AT an item's place, so which picture is whose
static struct { uint32_t id; int k, nt, last; float p[3]; struct { uint64_t s; int n; } t[4]; } WS[512]; static uint64_t g_wh_base, g_wh_st;   // by slot
static void mi_where_set(const mi_slot *s, int n, uint64_t now) {
    static float lm[3]; static int still; if (!getenv("DM_BOT_ITEMS_WHERE")) return; still = hypotf(MI.me[0] - lm[0], MI.me[2] - lm[2]) < 0.02f ? still + 1 : 0; memcpy(lm, MI.me, 12); WH.f = now; WH.n = 0; (void)still;   // (what lies still is drawn at the same place from everywhere; the votes sort out the rest)
    memset(WH.bit, 0, sizeof WH.bit); for (int j = 0; j < n && WH.n < 512; j++) { if (*(uint32_t *)(s[j].h + MI.id) >> 28 != 6 || (s[j].p[0] == 0 && s[j].p[2] == 0)) continue; WH.k[WH.n] = *(int *)(s[j].h + MI.kind); memcpy(WH.p[WH.n], s[j].p, 12); WH.sl[WH.n++] = j; if (j < 512 && (WS[j].id != *(uint32_t *)(s[j].h + MI.id) || WS[j].k != *(int *)(s[j].h + MI.kind) || fabsf(WS[j].p[0] - s[j].p[0]) > 0.3f)) { memset(&WS[j], 0, sizeof WS[j]); WS[j].id = *(uint32_t *)(s[j].h + MI.id); WS[j].k = *(int *)(s[j].h + MI.kind); memcpy(WS[j].p, s[j].p, 12); } int x = (int)floorf(s[j].p[0]); for (int d = -1; d < 2; d++) WH.bit[((unsigned)(x + d) & 8191) >> 3] |= (uint8_t)(1 << ((x + d) & 7)); }
}
static void mi_where(const char *key, const tc_stage *t, uint32_t bi) {
    if (!WH.n || !t || !t->n || (strncmp(key, "d82b2516", 8) && strncmp(key, "078cc1ba", 8))) return; static struct { int k; uint64_t s; int w, h, n; char f[9]; } v[4096]; static int nv, nl; static uint64_t at; int hit = -1; const p_bind_buf *u = &D.ssbo[0][0]; if (!u->addr) return;
    static const int sz[4] = {48, 64, 0, 0}; int how = 0; for (int g = 0; g < 3 && hit < 0; g++) { uint64_t o = (uint64_t)bi * (uint64_t)sz[g]; float m[12]; if (o + 48 > u->size || !mtl_addr(u->addr + o, 48, NULL, NULL)) continue; memcpy(m, (const void *)(uintptr_t)(u->addr + o), 48); for (int q = 0; q < WH.n; q++) if (fabsf(m[3] - WH.p[q][0]) < 0.3f && fabsf(m[11] - WH.p[q][2]) < 0.3f && fabsf(m[7] - WH.p[q][1]) < 8) { hit = q; how = g; break; } }
    if (nl < 40) { nl++; LOG("[bot] where: draw %.8s inst %u buffer %llu hit %d by %d", key, bi, (unsigned long long)u->size, hit, how); }
    if (hit >= 0 && t->n && t->e[0].v && t->e[0].v->w == 256 && (!strncmp(key, "d82b2516", 8) || !strncmp(key, "078cc1ba", 8))) for (int q = 0; q < WH.n; q++) if (WH.sl[q] < 512 && fabsf(WH.p[q][0] - WH.p[hit][0]) < 0.3f && fabsf(WH.p[q][2] - WH.p[hit][2]) < 0.3f) { int j = WH.sl[q], g = 0; uint64_t x = t->e[0].v->serial; while (g < WS[j].nt && WS[j].t[g].s != x) g++; if (g == 4) continue; if (g == WS[j].nt) { WS[j].nt++; WS[j].t[g].s = x; WS[j].t[g].n = 0; } WS[j].t[g].n++; WS[j].last = (int)WH.f; }
    if (hit >= 0) for (int e = 0; e < t->n && e < 8; e++) { const vtex *x = t->e[e].v; if (!x || x->w < 48 || x->h < 48) continue; int j = 0; while (j < nv && (v[j].s != x->serial || v[j].k != WH.k[hit])) j++; if (j == nv) { if (nv == 4096) continue; v[nv].k = WH.k[hit]; v[nv].s = x->serial; v[nv].w = (int)x->w; v[nv].h = (int)x->h; v[nv].n = 0; snprintf(v[nv].f, 9, "%s", key); nv++; if (nv < 6) LOG("[bot] where: first found by %d", how); } v[j].n++; }
    if (WH.f >= at + 240) { at = WH.f; for (int j = 0; j < 512; j++) if (WS[j].id) { char o[900]; int p = 0; o[0] = 0; for (int g = 0; g < WS[j].nt; g++) p += snprintf(o + p, sizeof o - (size_t)p, " %08xx%d", mi_sh(WS[j].t[g].s), WS[j].t[g].n); uint32_t w[0x160 / 4]; if (mi_rd(g_wh_base + (uint64_t)j * g_wh_st, w, sizeof w)) { p += snprintf(o + p, sizeof o - (size_t)p, " |"); for (int g = 4; g < (int)(sizeof w / 4) && p < 860; g++) p += snprintf(o + p, sizeof o - (size_t)p, " %x", w[g]); }
            LOG("[bot] whslot %d id %x kind %d at %.1f %.1f %.1f last %d now %d:%s", j, WS[j].id, WS[j].k, WS[j].p[0], WS[j].p[1], WS[j].p[2], WS[j].last, (int)WH.f, o); } for (int k = 0; k < 256; k++) { char o[700]; int p = 0; for (int j = 0; j < nv && p < 620; j++) if (v[j].k == k) p += snprintf(o + p, sizeof o - (size_t)p, " %08x@%dx%d#%llu(%s)x%d", mi_sh(v[j].s), v[j].w, v[j].h, (unsigned long long)v[j].s, v[j].f, v[j].n); if (p) LOG("[bot] where: kind %d:%s", k, o); } }
}
static void mi_live(const tc_stage *t) {   // a machine's symbol as the game draws it on its own markers: its colour is the draw's (its 224 bytes' 12th row), and the map takes it over
    const vtex *v; const p_bind_buf *u = &D.ssbo[0][1]; if (!MI.on || !t || t->n != 1 || !(v = t->e[0].v) || v->w != 128 || v->h != 128 || !u->addr || u->size != 224) return; static struct { uint64_t s; uint32_t h; } c[1024]; int q = (int)(v->serial % 1024);
    if (c[q].s != v->serial) { uint32_t h = mi_sh(v->serial); int hit = 0; for (int j = 0; j < MI.nk && !hit; j++) hit = MI.k[j].sil && MI.k[j].hash == h; c[q].s = v->serial; c[q].h = hit ? h : 0; }
    if (!c[q].h || !mtl_addr(u->addr, 224, NULL, NULL)) return; float m[4]; memcpy(m, (const char *)(uintptr_t)u->addr + 176, 16); if (!(m[3] > 0.99f && m[3] < 1.01f)) return; float hi = 0, lo = 9; for (int j = 0; j < 3; j++) { if (!(m[j] >= 0 && m[j] <= 1)) return; if (m[j] > hi) hi = m[j]; if (m[j] < lo) lo = m[j]; } if (lo > 0.99f || hi < 0.2f) return;
    for (int j = 0; j < MI.nk; j++) if (MI.k[j].sil && MI.k[j].hash == c[q].h && memcmp(MI.k[j].rgb, m, 12)) { if (MI.log) LOG("[bot] items: symbol %08x is %.3f %.3f %.3f in the game (was %.3f %.3f %.3f)", c[q].h, m[0], m[1], m[2], MI.k[j].rgb[0], MI.k[j].rgb[1], MI.k[j].rgb[2]); memcpy(MI.k[j].rgb, m, 12); } }
static void mi_draws(const char *key, const tc_stage *t, uint32_t pw, uint32_t ph, int cnt, int inst) {   // a test's: the numbers the game draws a machine's symbol with (its colour is among them), and a patch in its city
    if (!MI.log || !t) return; static struct { uint64_t s; uint32_t h; int hit; } c[4096]; static struct { uint64_t s; char k[12]; } done[512]; static int nd;
    for (int i = 0; i < t->n; i++) { const vtex *v = t->e[i].v; if (!v || v->w != v->h || (v->w != 256 && v->w != 128)) continue; int q = (int)(v->serial % 4096);
        if (c[q].s != v->serial) { c[q].s = v->serial; c[q].h = mi_sh(v->serial); c[q].hit = 0; for (int j = 0; j < MI.nk; j++) if (MI.k[j].hash == c[q].h && (MI.k[j].sil || MI.k[j].pt == 1)) c[q].hit = 1; } if (!c[q].hit) continue;
        int j = 0; while (j < nd && (done[j].s != v->serial || strncmp(done[j].k, key, 11))) j++; if (j < nd || nd == 512) continue; done[nd].s = v->serial; snprintf(done[nd++].k, 12, "%s", key);
        LOG("[bot] draw of %08x (%u) slot %d of %d fs %.16s on %ux%u count %d x %d", c[q].h, v->w, i, t->n, key, pw, ph, cnt, inst);
        for (int g = 0; g < 6; g++) for (int b = 0; b < 4; b++) { const p_bind_buf *u = &D.ssbo[g][b]; size_t z = u->size > 224 ? 224 : (size_t)u->size & ~(size_t)3; if (!u->addr || z < 16 || !mtl_addr(u->addr, z, NULL, NULL)) continue; float m[56]; memcpy(m, (const void *)(uintptr_t)u->addr, z); char o[760]; int p = 0; o[0] = 0;
            for (int k = 0; k < (int)(z / 4) && p < 720; k++) p += snprintf(o + p, sizeof o - (size_t)p, " %.3g", m[k]); LOG("[bot] draw of %08x buf %d.%d size %llu:%s", c[q].h, g, b, (unsigned long long)u->size, o); } } }
static void mi_took(const mi_slot *s, int n, uint64_t now) {
    static struct { uint32_t id; int k; float p[3]; } o[MI_N]; for (int j = 0; j < n; j++) { uint32_t id = *(uint32_t *)(s[j].h + MI.id); if (o[j].id >> 28 == 6 && id != o[j].id && MI.have_me) { float d = hypotf(o[j].p[0] - MI.me[0], o[j].p[2] - MI.me[2]); if (d < 40) LOG("[bot] items: took kind %d (%.0f away) frame %llu", o[j].k, d, (unsigned long long)now); }
        o[j].id = id; o[j].k = *(int *)(s[j].h + MI.kind); memcpy(o[j].p, s[j].p, 12); } }
static void mi_map(const pipe_key *k, const vtex *t0, const vtex *t1, int g) {
    if (MI.gen != atomic_load(&vkb_bot_regen)) mi_init(); if (!MI.on || !t1 || t1->w != MI.mw || t1->h != MI.mh || !bot_fs_is(k, MI.fs)) return; (void)t0;
    const p_bind_buf *u = &D.ssbo[0][1]; if (!u->addr || u->size < 224 || !mtl_addr(u->addr, 32, NULL, NULL)) return; memcpy(MI.m, (const void *)(uintptr_t)u->addr, 32); MI.g = g; { uint64_t f_ = atomic_load(&g_presents) + 1; if (MV.f != f_) mv_frame(MI.m, B.src[g], f_); MI.m_f = f_; }
    if (MI.log) { const char *e = getenv("DM_BOT_ITEMS_ME"); static uint64_t at; float p[3]; if (e && *e && MI.m_f >= at + 20 && mi_rd(strtoull(e, NULL, 16), p, 12)) { at = MI.m_f; const float *m = MI.m;
        LOG("[bot] items me %.3f %.3f %.3f quad %.4f %.4f %.4f %.4f %.4f %.4f", p[0], p[1], p[2], m[0], m[1], m[3], m[4], m[5], m[7]); } }
}
// a test's: the hash of a 256x256 texture drawn (every one once)
static void mi_seen(const vtex *t0, const float *bx) {
    if (!MI.log || !t0 || t0->w != t0->h || (t0->w != 256 && t0->w != 128)) return; static uint64_t s[256]; static int n; for (int i = 0; i < n; i++) if (s[i] == t0->serial) return; if (n == 256) return; s[n++] = t0->serial;
    pthread_mutex_lock(&g_reg_mu); tex_t t; int ok = 0; for (int i = 0; i < g_ntreg && !ok; i++) if (g_treg[i].ok && g_treg[i].t.serial == t0->serial) { t = g_treg[i].t; ok = 1; } pthread_mutex_unlock(&g_reg_mu);
    if (ok) LOG("[bot] items: texture #%llu %ux%u format %#x hash %08x at %.0f,%.0f-%.0f,%.0f", (unsigned long long)t0->serial, t0->w, t0->h, t.d.format, mi_hash(&t), bx[0], bx[1], bx[2], bx[3]);
}
static int mi_pipe(void) {
    if (MI.pipe) return 1; VkDevice d = g_vk.dev; VkShaderModuleCreateInfo fm = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof g_item_fs, .pCode = g_item_fs};
    if (!MI.fsm && vkCreateShaderModule(d, &fm, NULL, &MI.fsm) != VK_SUCCESS) { MI.fsm = VK_NULL_HANDLE; MI.on = 0; return 0; }
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MI_K}; VkDescriptorPoolCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = MI_K, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (!MI.dp && vkCreateDescriptorPool(d, &dc, NULL, &MI.dp) != VK_SUCCESS) { MI.dp = VK_NULL_HANDLE; MI.on = 0; return 0; }
    VkPipelineShaderStageCreateInfo st[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = K.vs, .pName = "main"}, {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = MI.fsm, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo dz = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .maxDepthBounds = 1};
    VkPipelineColorBlendAttachmentState cba = {VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xf};   // (the image's alpha is what shows through)
    VkPipelineColorBlendStateCreateInfo cb_ = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}; VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pDepthStencilState = &dz, .pColorBlendState = &cb_, .pDynamicState = &dy, .layout = K.pl, .renderPass = K.rp};
    if (vkCreateGraphicsPipelines(d, pcache(), 1, &gc, NULL, &MI.pipe) != VK_SUCCESS) { MI.pipe = VK_NULL_HANDLE; MI.on = 0; LOG("[RED] [bot] items: no pipeline"); return 0; }
    return 1;
}
// the kinds' icons: the registered 256x256 textures looked through when textures were registered since (at most once in 30 frames), a found one copied into an image of our own
static void mi_icons(VkCommandBuffer c, uint64_t f) {
    static uint64_t at; int want = 0; for (int i = 0; i < MI.nk; i++) want += MI.k[i].hash && !MI.k[i].im; if (!want || (at && f < at + 30) || MI.treg_seen == g_treg_gen) return; at = f; static tex_t c2[2048]; int n = 0;
    pthread_mutex_lock(&g_reg_mu); MI.treg_seen = g_treg_gen; for (int i = 0; i < g_ntreg && n < 2048; i++) if (g_treg[i].ok && g_treg[i].t.d.target == NVN_TEXTURE_TARGET_2D) { int w = 0; for (int j = 0; j < MI.nk && !w; j++) w = !MI.k[j].im && (int)MI.k[j].w == g_treg[i].t.d.width && (int)MI.k[j].h == g_treg[i].t.d.height; if (w) c2[n++] = g_treg[i].t; } pthread_mutex_unlock(&g_reg_mu);
    int looked = 0; for (int i = 0; i < n && want; i++) { int sk = 0; for (int j = 0; j < mi_nb && !sk; j++) sk = mi_bad[j] == c2[i].serial; if (sk) continue; if (looked == 64) { MI.treg_seen = 0; at = f - 29; break; }   // (a few ms a frame at most)
        looked++; uint32_t h = mi_hash(&c2[i]); int q = -1; for (int j = 0; j < MI.nk; j++) if (MI.k[j].hash && MI.k[j].hash == h && !MI.k[j].im && (int)MI.k[j].w == c2[i].d.width) { q = j; break; }
        if (q < 0) { if (mi_nb < 4096) mi_bad[mi_nb++] = c2[i].serial; continue; }
        vtex *s = vt_get(&c2[i]); if (!s || !(s->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) continue; c = cb(); if (!c) return;
        tex_t x; memset(&x, 0, sizeof x); x.magic = MAGIC('T', 'E', 'X', 0); x.serial = ~0ull - 400 - (uint64_t)q; x.d.target = NVN_TEXTURE_TARGET_2D; x.d.format = s->desc.format; x.d.width = s->w; x.d.height = s->h; x.d.depth = 1; x.d.levels = 1;
        vtex *im = vt_create(&x); if (!im || im->fmt != s->fmt || !(im->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) { if (im) vt_destroy(im); RED_ONCE(244, "[bot] items: no image for an icon (vk%d)", s->fmt); if (mi_nb < 4096) mi_bad[mi_nb++] = c2[i].serial; continue; }
        VkImageCopy r; memset(&r, 0, sizeof r); r.srcSubresource = r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = (VkExtent3D){s->w, s->h, 1};
        cb_barrier(); vkCmdCopyImage(c, s->img, VK_IMAGE_LAYOUT_GENERAL, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); cb_barrier();
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = im->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = MI.dp, .descriptorSetCount = 1, .pSetLayouts = &K.dsl};
        if (vkCreateImageView(g_vk.dev, &vc, NULL, &MI.k[q].v) != VK_SUCCESS || (!MI.k[q].ds && vkAllocateDescriptorSets(g_vk.dev, &ai, &MI.k[q].ds) != VK_SUCCESS)) { MI.on = 0; return; }
        VkDescriptorImageInfo ii = {K.smp, MI.k[q].v, VK_IMAGE_LAYOUT_GENERAL}; VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = MI.k[q].ds, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
        vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL); MI.k[q].im = im; want--; MI.icons++; for (int j = 0; j < MI.nk; j++) if (j != q && MI.k[j].hash == h && MI.k[j].w == MI.k[q].w && !MI.k[j].im) { MI.k[j].im = im; MI.k[j].v = MI.k[q].v; MI.k[j].ds = MI.k[q].ds; want--; }   /* kinds with the same picture share it */ LOG("[bot] items: kind %d's icon (vk%d), %d still to come", MI.k[q].k, im->fmt, want); }
}
static void mi_bring(uint64_t base, uint64_t mbase, uint64_t st, mi_slot *s, int n, uint64_t now) {   // DM_BOT_ITEMS_BRING
    const char *e = getenv("DM_BOT_ITEMS_BRING"); static uint64_t at; if (!e || !*e || !MI.have_me) return; int tot = 0, i = 0, lg = now >= at + 300; if (lg) at = now; char b[256], *sv = NULL;
    float a = MI.m[0] * MI.uv[0] + MI.m[1] * MI.uv[3], c = MI.m[0] * MI.uv[1] + MI.m[1] * MI.uv[4], d = MI.m[4] * MI.uv[0] + MI.m[5] * MI.uv[3], f = MI.m[4] * MI.uv[1] + MI.m[5] * MI.uv[4], q = 1 / sqrtf(a * a + c * c), g = 1 / sqrtf(d * d + f * f);   // the map's right and up in the world
    snprintf(b, sizeof b, "%s", e); for (char *t = strtok_r(b, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) { char *x = strchr(t, '*'); tot += x ? atoi(x + 1) : 1; } snprintf(b, sizeof b, "%s", e);
    for (char *t = strtok_r(b, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) { char *x = strchr(t, '*'); int on = *t == '@'; t += on; int mm = *t == 'm', k = atoi(t + mm), m = x ? atoi(x + 1) : 1; for (int j = 0; j < (mm ? atomic_load(&MI.a[1].n) : n) && m > 0; j++) { uint64_t to; uint32_t id = 0; float *w = NULL;
        if (mm) { uint64_t en = mbase + (uint64_t)j * MI.a[1].stride, pt = 0; uint32_t bz = 1; int kd = -1; if (!mbase || !mi_rd(en + MI.mptr, &pt, 8) || !pt || !mi_rd(en + MI.mbusy, &bz, 4) || bz || !mi_rd(pt + MI.mid, &id, 4) || id >> 28 != 1 || !mi_rd(pt + MI.mkind, &kd, 4) || kd != k) continue; to = pt + MI.mpos; }
        else { w = s[j].p; id = *(uint32_t *)(s[j].h + MI.id); if (id >> 28 != 6 || *(int32_t *)(s[j].h + MI.kind) != k || (w[0] == 0 && w[2] == 0)) continue; to = base + (uint64_t)j * st + MI.pos; }
        float o = ((float)i - (float)(tot - 1) / 2) * 9, p[3] = {MI.me[0] + 28 * d * g + o * a * q, MI.me[1] + 3, MI.me[2] + 28 * f * g + o * c * q}; if (on) { p[0] = MI.me[0]; p[1] = MI.me[1] + 1; p[2] = MI.me[2]; } static uint8_t ob[0x6000]; uint64_t o0 = to - (mm ? MI.mpos : MI.pos); size_t ol = mm ? sizeof ob : st < sizeof ob ? (size_t)st : sizeof ob; float w0[3]; int cp = 0; if (!mi_rd(to, w0, 12)) continue;
        if (!mi_rd(o0, ob, ol)) ol = 0; for (size_t z = 0; z + 12 <= ol; z += 4) { float v[3]; memcpy(v, ob + z, 12); if (fabsf(v[0] - w0[0]) < 3 && fabsf(v[1] - w0[1]) < 3 && fabsf(v[2] - w0[2]) < 3) { struct iovec l = {p, 12}, r = {(void *)(uintptr_t)(o0 + z), 12}; process_vm_writev(getpid(), &l, 1, &r, 1, 0); cp++; } }   // (every copy of its place in the object)
        if (lg) LOG("[bot] items: bring %d of %d: kind %s%d slot %d id %08x: %d copies, was %.0f %.0f %.0f, to %.0f %.0f %.0f", i, tot, mm ? "m" : "", k, j, id, cp, w0[0], w0[1], w0[2], p[0], p[1], p[2]); i++; m--; } i += m > 0 ? m : 0; }
}
// DM_BOT_ITEMS_SHEET: returns 1 when it drew
static int mi_sheet(vtex *u, int draw) {
    const char *e = getenv("DM_BOT_ITEMS_SHEET"); unsigned w, h, pg; unsigned fm = 0, sm = 0; if (!e || sscanf(e, "%u,%u,%u,%x,%u", &w, &h, &pg, &fm, &sm) < 3) return 0; enum { N = 80 }; static int gen = -1, n; static tex_t t[N]; static VkImageView vw[N]; static VkDescriptorSet ds[N]; static VkDescriptorPool dp;
    if (draw) { VkCommandBuffer c = cb(); for (int i = 0; i < n; i++) if (vw[i]) { float x = 2 + (float)(i % 10) * 124, y = 2 + (float)(i / 10) * 124, y1 = y + 120; if (g_origin_ll) { y = (float)u->h - y; y1 = (float)u->h - y1; }
        struct { float box[4], tint[4]; } pc = {{x * 2 / (float)u->w - 1, y * 2 / (float)u->h - 1, (x + 120) * 2 / (float)u->w - 1, y1 * 2 / (float)u->h - 1}, {0, 0, 0, 3}};
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &ds[i], 0, NULL); vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0); } return 1; }
    if (!dp) { VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, N}; VkDescriptorPoolCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = N, .poolSizeCount = 1, .pPoolSizes = &ps}; if (vkCreateDescriptorPool(g_vk.dev, &dc, NULL, &dp) != VK_SUCCESS) return 0;
        for (int i = 0; i < N; i++) { VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &K.dsl}; if (vkAllocateDescriptorSets(g_vk.dev, &ai, &ds[i]) != VK_SUCCESS) return 0; } }
    if (gen != MI.gen) { gen = MI.gen; n = 0; memset(vw, 0, sizeof vw); vkDeviceWaitIdle(g_vk.dev); static tex_t all[8192]; int m = 0; pthread_mutex_lock(&g_reg_mu); for (int i = 0; i < g_ntreg && m < 8192; i++) if (g_treg[i].ok && (!w || (g_treg[i].t.d.width == (int)w && g_treg[i].t.d.height == (int)h)) && (!fm || (unsigned)g_treg[i].t.d.format == fm) && g_treg[i].t.serial >= sm && (g_treg[i].t.d.width <= 1024 || !sm) && g_treg[i].t.d.target == NVN_TEXTURE_TARGET_2D) all[m++] = g_treg[i].t; pthread_mutex_unlock(&g_reg_mu);
        for (int i = 1; i < m; i++) { tex_t x = all[i]; int j = i; for (; j > 0 && all[j - 1].serial > x.serial; j--) all[j] = all[j - 1]; all[j] = x; } for (int i = (int)pg * N; i < m && n < N; i++) t[n++] = all[i];
        if (!w && !pg) { static struct { int w, h, f, n; } hs[256]; int nh = 0; for (int i = 0; i < m; i++) { int j = 0; while (j < nh && (hs[j].w != all[i].d.width || hs[j].h != all[i].d.height || hs[j].f != (int)all[i].d.format)) j++; if (j == nh) { if (nh == 256) continue; nh++; hs[j].w = all[i].d.width; hs[j].h = all[i].d.height; hs[j].f = (int)all[i].d.format; hs[j].n = 0; } hs[j].n++; }
            char o[900]; int q = 0; for (int j = 0; j < nh; j++) { q += snprintf(o + q, sizeof o - (size_t)q, " %dx%d/%x:%d", hs[j].w, hs[j].h, hs[j].f, hs[j].n); if (q > 860 || j == nh - 1) { LOG("[bot] items: sizes%s", o); q = 0; } } }
        LOG("[bot] items: sheet %ux%u page %u: %d of %d textures", w, h, pg, n, m); for (int i = 0; i < n; i++) LOG("[bot] items: sheet %d,%d serial %llu %dx%d format %#x hash %08x", i / 10, i % 10, (unsigned long long)t[i].serial, t[i].d.width, t[i].d.height, t[i].d.format, mi_hash(&t[i])); }
    for (int i = 0; i < n; i++) { vtex *q = vt_get(&t[i]); if (!q || !q->img || vw[i]) continue; VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = q->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = q->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(g_vk.dev, &vc, NULL, &vw[i]) != VK_SUCCESS) { vw[i] = VK_NULL_HANDLE; continue; } VkDescriptorImageInfo ii = {K.smp, vw[i], VK_IMAGE_LAYOUT_GENERAL}; VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii}; vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL); }
    return 1;
}
// ---- DM_BOT_ITEMS_F: the foes on a map of our own (12-23, the user: ) ----
//   DM_BOT_ITEMS_F=vt,flagoff,flag,pos,body (hex)   each foe's part with its place: found by the type pointer all over the heap (they are in pools, not in one array), by a thread of its
//                          own once a match; it is a living foe while the lower half of the word at flagoff is flag (the upper is chance) and the pointer at body is set. They are the kind 200 in DM_BOT_ITEMS_KINDS and _CATS
enum { MF_N = 6144, MF_L = 160 };
static struct { int gen, on; uint64_t vt, fo, fl, po, bo, a[MF_N], nw[MF_N], t0; float p[MF_N][3]; uint8_t live[MF_N]; int n, at, nn, scans, ready; _Atomic int busy, got; } MF = {.gen = -1};
static void mf_rider(uint64_t at, uint64_t want) {   // a rider met on the way: alone in a Road Trip fight the player's array is too short for mi_look's steps
    mi_arr *A = &MI.a[2]; uint32_t id = 0; uint64_t v; int n = 1; if (atomic_load(&A->base) || !mi_rd(at + MI.rid, &id, 4) || id != 0x20000000u) return;
    for (int j = 0; j < 16 && mi_rd(at - A->stride, &v, 8) && v == want; j++, n++) at -= A->stride; while (n < 32 && mi_rd(at + (uint64_t)n * A->stride, &v, 8) && v == want) n++;
    atomic_store(&A->n, n); atomic_store(&A->base, at); LOG("[bot] items: the riders: found by the player, %d slots", n); }
static void *mf_look(void *x) {
    (void)x; uint64_t mb = vkb_main_base(), want = mb + MF.vt, me = MI.a[2].vt && !atomic_load(&MI.a[2].base) ? mb + MI.a[2].vt : 0; enum { Z = 1 << 20 }; uint8_t *buf = malloc(Z); FILE *f = buf && mb ? fopen("/proc/self/maps", "r") : NULL; char l[512]; int n = 0;
    while (f && fgets(l, sizeof l, f)) { unsigned long long a, b; char pm[8] = "", nm[256] = ""; if (sscanf(l, "%llx-%llx %7s %*s %*s %*s %255[^\n]", &a, &b, pm, nm) < 3 || pm[0] != 'r' || pm[1] != 'w' || strstr(nm, "/dev/") || strstr(nm, "[stack") || strstr(nm, "kgsl") || strstr(nm, ".so") || strstr(nm, "dalvik") || strstr(nm, ".art") || strstr(nm, ".oat") || b - a > (8ull << 30)) continue;
        for (uint64_t o = a; o < b; o += Z) { size_t z = b - o < Z ? (size_t)(b - o) : Z; if (!mi_rd(o, buf, z)) for (size_t q = 0; q < z; q += 4096) if (!mi_rd(o + q, buf + q, z - q < 4096 ? z - q : 4096)) memset(buf + q, 0, z - q < 4096 ? z - q : 4096); for (size_t i = 0; i + 8 <= z; i += 8) { uint64_t v = *(uint64_t *)(buf + i); if (v == want && n < MF_N) MF.nw[n++] = o + i; else if (me && v == me) mf_rider(o + i, me); } } }
    if (f) fclose(f); free(buf); MF.nn = n; LOG("[bot] items: the foes' pools: %d places", n); atomic_store(&MF.got, 1); atomic_store(&MF.busy, 0); return NULL; }
static void mf_init(void) { MF.gen = atomic_load(&vkb_bot_regen); const char *e = getenv("DM_BOT_ITEMS_F"); unsigned long long q[5]; int on = e && sscanf(e, "%llx,%llx,%llx,%llx,%llx", q, q + 1, q + 2, q + 3, q + 4) == 5; if (e && *e && !on) LOG("[RED] [bot] DM_BOT_ITEMS_F=\"%s\" not understood", e);
    if (on && !atomic_load(&MF.busy)) { MF.vt = q[0]; MF.fo = q[1]; MF.fl = q[2]; MF.po = q[3]; MF.bo = q[4]; } MF.on = on; }
static void mf_scan(void) { if (!MF.on || atomic_load(&MF.busy)) return; MF.scans++; atomic_store(&MF.got, 0); atomic_store(&MF.busy, 1); pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED); if (pthread_create(&t, &a, mf_look, NULL)) { MF.nn = 0; atomic_store(&MF.busy, 0); atomic_store(&MF.got, 1); } pthread_attr_destroy(&a); }
static void mf_start(uint64_t now) { if (MF.gen != atomic_load(&vkb_bot_regen)) mf_init(); MF.t0 = now; MF.scans = MF.ready = MF.n = 0; atomic_store(&MF.got, 0); }   // a match's map begins
static int mf_ready(void) { return !MF.on || MF.ready; }
static void mf_one(int i) { uint8_t h[0x100]; uint32_t fl; uint64_t bo; MF.live[i] = 0; if (MF.po + 12 > sizeof h || MF.bo + 8 > sizeof h || MF.fo + 4 > sizeof h || !mi_rd(MF.a[i], h, sizeof h) || *(uint64_t *)h != vkb_main_base() + MF.vt) return; memcpy(&fl, h + MF.fo, 4); memcpy(&bo, h + MF.bo, 8); memcpy(MF.p[i], h + MF.po, 12); MF.live[i] = (fl & 0xffff) == (uint32_t)MF.fl && bo && (MF.p[i][0] != 0 || MF.p[i][2] != 0) && fabsf(MF.p[i][0]) < 1e4f && fabsf(MF.p[i][2]) < 1e4f; }
// once a frame: an eighth of all places looked at, the living ones all
static void mf_step(uint64_t now) { static uint64_t f; static const uint16_t when[4] = {120, 600, 1500, 3000}; if (f == now || !MF.on) return; f = now; if (MF.scans < 4 && now >= MF.t0 + when[MF.scans]) mf_scan();   // (the pools are filled as the match begins, and more come later)
    if (atomic_load(&MF.got)) { atomic_store(&MF.got, 0); MF.n = MF.nn; memcpy(MF.a, MF.nw, (size_t)MF.n * 8); memset(MF.live, 0, sizeof MF.live); for (int i = 0; i < MF.n; i++) mf_one(i); MF.at = 0; MF.ready = 1; int l = 0; for (int i = 0; i < MF.n; i++) l += MF.live[i]; LOG("[bot] items: %d foes living", l); } int c = MF.n / 8 + 1; for (int i = 0; i < MF.n; i++) if (MF.live[i] || (i >= MF.at && i < MF.at + c)) mf_one(i); MF.at += c; if (MF.at >= MF.n) MF.at = 0; }
static int mf_near(float x, float z) { if (!MF.on) return 0; for (int i = 0; i < MF.n; i++) if (MF.live[i] && fabsf(MF.p[i][0] - x) < 3 && fabsf(MF.p[i][2] - z) < 3) return 1; return 0; }
static int mf_put(mi_slot *s, int max) { int n = 0; if (!MF.on) return 0; for (int i = 0; i < MF.n && n < max; i++) if (MF.live[i]) { memset(&s[n], 0, sizeof s[n]); *(uint32_t *)(s[n].h + MI.id) = 0x60000000u; *(int32_t *)(s[n].h + MI.kind) = 200; memcpy(s[n++].p, MF.p[i], 12); } return n; }

// bot_under_end: the marks drawn into the map's own image (u, its view uv) before it goes under the other pieces
static void mi_draw(VkCommandBuffer c, int i, vtex *u, VkImageView uv, uint64_t now) {
    if (!MI.on || MI.m_f != now) return; uint64_t mbase = mi_base(&MI.a[1], now), base = mi_base(&MI.a[0], now), st = MI.a[0].stride; int n = atomic_load(&MI.a[0].n); if (MI.log) mi_dump();
    if (!base) { if (!mp_on_now(now)) return; n = 0; }   // (a fight without things lying about: its riders and foes all the same)
    static mi_slot s[MI_N + 256]; static struct iovec l[1024], r[1024]; const int part = 256, w3 = MI.live ? 4 : 2; uint64_t want = vkb_main_base() + MI.a[0].vt; const char *sheet_as;
    for (int o = 0; o < n; o += part) { int m = n - o < part ? n - o : part; for (int j = 0; j < m; j++) { uint64_t a = base + (uint64_t)(o + j) * st; l[w3 * j] = (struct iovec){s[o + j].h, 0x48}; r[w3 * j] = (struct iovec){(void *)(uintptr_t)a, 0x48}; l[w3 * j + 1] = (struct iovec){s[o + j].p, 12}; r[w3 * j + 1] = (struct iovec){(void *)(uintptr_t)(a + MI.pos), 12}; if (MI.live) { l[4 * j + 2] = (struct iovec){&s[o + j].out, 4}; r[4 * j + 2] = (struct iovec){(void *)(uintptr_t)(a + MI.out), 4}; l[4 * j + 3] = (struct iovec){&s[o + j].now, 4}; r[4 * j + 3] = (struct iovec){(void *)(uintptr_t)(a + MI.know), 4}; } }
        if (process_vm_readv(getpid(), l, (unsigned long)(m * w3), r, (unsigned long)(m * w3), 0) != (ssize_t)m * (0x48 + 12 + (MI.live ? 8 : 0))) { atomic_store(&MI.a[0].base, 0); return; } }
    if (MI.live) for (int j = 0; j < n; j++) { memcpy(s[j].h + MI.kind, &s[j].now, 4); if (!s[j].out) s[j].p[0] = s[j].p[1] = s[j].p[2] = 0; }   // (made, but not out in the city: a box waiting in the sky for its rain, a thing just taken. A place is used again for the next thing, whose kind the first word keeps not: 12-25, the user: )
    if (n && (*(uint64_t *)s[0].h != want || *(uint64_t *)s[n - 1].h != want)) { atomic_store(&MI.a[0].base, 0); LOG("[bot] items: the array went"); return; }
    if (mp_on_now(now) && n <= 800) n += mf_put(s + n, MF_L);   // the living foes, as things lying about
    int nm = 0; if (mbase) { int c2 = atomic_load(&MI.a[1].n); uint64_t mw = vkb_main_base() + MI.a[1].vt; for (int j = 0; j < c2 && nm < 256; j++) {   // the machines nobody rides, after the items
        uint64_t a = mbase + (uint64_t)j * MI.a[1].stride, v = 0, pt = 0; uint32_t bz = 1; if (!mi_rd(a, &v, 8) || v != mw) { atomic_store(&MI.a[1].base, 0); break; } if (!mi_rd(a + MI.mptr, &pt, 8) || !pt || !mi_rd(a + MI.mbusy, &bz, 4) || bz) continue;
        uint8_t h[0x48]; mi_slot *q = &s[n + nm]; if (!mi_rd(pt, h, sizeof h) || !mi_rd(pt + MI.mpos, q->p, 12) || *(uint32_t *)(h + MI.mid) >> 28 != 1) continue; memset(q->h, 0, sizeof q->h); *(uint32_t *)(q->h + MI.id) = 0x10000000u; memcpy(q->h + MI.kind, h + MI.mkind, 4); nm++; } }
    if (MI.log) { static uint64_t at; if (now >= at + (getenv("DM_BOT_ITEMS_SHEET") || getenv("DM_BOT_ITEMS_BRING") ? 90 : 600)) { at = now; int ks[256] = {0}; char o[1200]; int p = 0; for (int j = 0; j < n; j++) { uint32_t id = *(uint32_t *)(s[j].h + MI.id), kd = *(uint32_t *)(s[j].h + MI.kind); if (id >> 28 == 6 && kd < 256 && (s[j].p[0] != 0 || s[j].p[2] != 0)) ks[kd]++; }
        for (int j = 0; j < 256 && p < 1150; j++) if (ks[j]) p += snprintf(o + p, sizeof o - (size_t)p, " %d:%d", j, ks[j]); LOG("[bot] items: kinds in the world:%s", p ? o : " none");
        p = 0; for (int j = n; j < n + nm && p < 1150; j++) p += snprintf(o + p, sizeof o - (size_t)p, " %d", *(int *)(s[j].h + MI.kind)); LOG("[bot] items: %d empty machines:%s", nm, nm ? o : ""); } }
    int nr = 0; MI.have_me = 0; { uint64_t rb = mi_base(&MI.a[2], now), rw = vkb_main_base() + MI.a[2].vt; int rn = atomic_load(&MI.a[2].n); if (rb) for (int j = 0; j < rn; j++) { uint64_t a = rb + (uint64_t)j * MI.a[2].stride, v = 0; uint32_t id = 0;
        if (!mi_rd(a, &v, 8) || v != rw) { atomic_store(&MI.a[2].base, 0); break; } if (!mi_rd(a + MI.rid, &id, 4) || id >> 28 != 2) continue; if (id == 0x20000000u) { MI.have_me = mi_rd(a + MI.rpos, MI.me, 12); if (!mp_on_now(now)) continue; }
        mi_slot *q = &s[n + nm + nr]; if (n + nm + nr >= MI_N + 256 || !mi_rd(a, q->h, sizeof q->h) || !mi_rd(a + MI.rpos, q->p, 12)) continue; nr++; } }   // the others in the match
    { static int pl = -1; if (pl < 0) pl = getenv("DM_BOT_PILOT") != NULL; float w[2]; mp_way(w); float l = hypotf(w[0], w[1]); if (pl && now % 5 == 0 && mp_on_now(now) && MI.have_me && l > .01f) { char o[300]; int p = 0; o[0] = 0;   // DM_BOT_PILOT (a test's): the other riders' kinds, degrees to the right of the camera's way, and how far, for a script that steers
        for (int j = n + nm; j < n + nm + nr && p < 250; j++) { if (*(uint32_t *)(s[j].h + MI.id) == 0x20000000u) continue; float dx = s[j].p[0] - MI.me[0], dz = s[j].p[2] - MI.me[2]; p += snprintf(o + p, sizeof o - (size_t)p, " %d,%d,%d", *(int32_t *)(s[j].h + MI.kind), (int)(atan2f(w[0] * dz - w[1] * dx, w[0] * dx + w[1] * dz) * 57.29578f), (int)hypotf(dx, dz)); } if (p) LOG("[bot] pilot:%s", o); } }
    if (MI.log) { static uint64_t at; if (now >= at + 600) { at = now; for (int j = n + nm; j < n + nm + nr; j++) { char o[400]; int p = 0; for (int k = 8; k < 0x48; k += 4) p += snprintf(o + p, sizeof o - (size_t)p, " %x", *(uint32_t *)(s[j].h + k)); LOG("[bot] items: rider at %.0f %.0f %.0f:%s", s[j].p[0], s[j].p[1], s[j].p[2], o); } } }
    if (MI.log && MI.have_me) { static uint64_t at; if (now >= at + 30) { at = now; char o[300]; int p = 0; o[0] = 0; for (int j = 0; j < n && p < 260; j++) { float dx = s[j].p[0] - MI.me[0], dz = s[j].p[2] - MI.me[2], dy = s[j].p[1] - MI.me[1]; if (*(uint32_t *)(s[j].h + MI.id) >> 28 == 6 && dx * dx + dz * dz < 60 * 60 && fabsf(dy) < 20) p += snprintf(o + p, sizeof o - (size_t)p, " %d(%.0f,%.0f)", *(int *)(s[j].h + MI.kind), dx, dz); } if (p) LOG("[bot] items: near%s frame %llu", o, (unsigned long long)now); } }
    if (MI.log && (sheet_as = getenv("DM_BOT_ITEMS_AS")) && *sheet_as == 'i') { static char last[32]; if (strcmp(last, sheet_as)) for (int j = 0; j < n; j++) { uint32_t kd = *(uint32_t *)(s[j].h + MI.kind); if (*(uint32_t *)(s[j].h + MI.id) >> 28 != 6 || kd < 7 || kd > 23 || (s[j].p[0] == 0 && s[j].p[2] == 0)) continue;
        int k = atoi(sheet_as + 1); struct iovec l1 = {&k, 4}, r1 = {(void *)(uintptr_t)(base + (uint64_t)j * st + MI.kind), 4}; process_vm_writev(getpid(), &l1, 1, &r1, 1, 0); snprintf(last, sizeof last, "%s", sheet_as); LOG("[bot] items: slot %d, kind %u, becomes %d", j, kd, k); break; } }
    else if (MI.log && mbase && sheet_as && (sheet_as = getenv("DM_BOT_ITEMS_AS")) && *sheet_as) { int k0 = atoi(sheet_as), i = 0; for (int j = 0; j < atomic_load(&MI.a[1].n) && i < 4; j++) { uint64_t en = mbase + (uint64_t)j * MI.a[1].stride, pt = 0; uint32_t bz = 1, id = 0; if (!mi_rd(en + MI.mptr, &pt, 8) || !pt || !mi_rd(en + MI.mbusy, &bz, 4) || bz || !mi_rd(pt + MI.mid, &id, 4) || id >> 28 != 1) continue;
        int k = k0 + i++; struct iovec l1 = {&k, 4}, r1 = {(void *)(uintptr_t)(pt + MI.mkind), 4}; process_vm_writev(getpid(), &l1, 1, &r1, 1, 0); } }
    if (MI.log && MI.have_me && now % 6 == 0) { const char *e = getenv("DM_BOT_ITEMS_SEEK"); int sk = -1, sf = -1; unsigned long long so = 0; if (e && sscanf(e, "%d,%d,%llx", &sk, &sf, &so) == 3) {   // DM_BOT_ITEMS_SEEK=kind,f,off (a test's; kind -1: any, -2: those without a picture): the way to the nearest of a kind whose word at off is not 0 (f 1) or is (f 0; -1: either), for a script that steers
        float bd = 1e9f, an = 0, by = 0; int bj = -1; for (int j = 0; j < n; j++) { if (*(uint32_t *)(s[j].h + MI.id) >> 28 != 6 || (sk >= 0 && *(int32_t *)(s[j].h + MI.kind) != sk) || (s[j].p[0] == 0 && s[j].p[2] == 0)) continue; uint32_t w0 = 0; if (sf >= 0 && (!mi_rd(base + (uint64_t)j * st + so, &w0, 4) || (w0 != 0) != sf)) continue; if (sk == -2) { int q = 0, kd = *(int32_t *)(s[j].h + MI.kind); while (q < MI.nk && (MI.k[q].m || kd < MI.k[q].k || kd > MI.k[q].k2)) q++; if (q < MI.nk) continue; } float x = s[j].p[0] - MI.me[0], z = s[j].p[2] - MI.me[2], d = hypotf(x, z), dy = s[j].p[1] - MI.me[1]; if (d < 6 || fabsf(dy) > 14 || d >= bd) continue;
            float u = MI.uv[0] * x + MI.uv[1] * z, v = MI.uv[3] * x + MI.uv[4] * z; bd = d; bj = j; by = dy; an = atan2f(MI.m[0] * u + MI.m[1] * v, MI.m[4] * u + MI.m[5] * v) * 57.29578f; } if (bj >= 0) LOG("[bot] seek: slot %d deg %d dist %d up %d kind %d", bj, (int)an, (int)bd, (int)by, *(int32_t *)(s[bj].h + MI.kind)); } }
    if (MI.log) { g_wh_base = base; g_wh_st = st; mi_where_set(s, n, now); mi_took(s, n, now); mi_bring(base, mbase, st, s, n, now); }
    if (mp_on_now(now) && now % 30 == 0) for (int j = 0; j < n + nm + nr; j++) { int m2 = j < n ? 0 : j < n + nm ? 1 : 2, kd = *(int32_t *)(s[j].h + MI.kind); if (*(uint32_t *)(s[j].h + MI.id) >> 28 != (m2 == 2 ? 2 : m2 ? 1 : 6) || (s[j].p[0] == 0 && s[j].p[2] == 0)) continue; for (int q = 0; q < MI.nk; q++) if (MI.k[q].m == m2 && kd >= MI.k[q].k && kd <= MI.k[q].k2 && MI.k[q].cat >= 0) { g_mcs[MI.k[q].cat] = now; break; } }
    if (!mi_pipe()) return; mi_icons(c, now); int sheet = MI.log && mi_sheet(u, 0); c = cb(); if (!c) return;
    if (MI.uv[0] == 0 && MI.uv[1] == 0) return;
    if (MI.fbim[i] != u) { VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = K.rp, .attachmentCount = 1, .pAttachments = &uv, .width = u->w, .height = u->h, .layers = 1}; if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &MI.fb[i]) != VK_SUCCESS) return; MI.fbim[i] = u; }
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = MI.fb[i], .renderArea = {{0, 0}, {u->w, u->h}}}; cb_barrier(); vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = {0, 0, (float)u->w, (float)u->h, 0, 1}; VkRect2D rc = {{0, 0}, {u->w, u->h}}; vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, MI.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &rc);
    const float pl_[4] = {0, 0, 1240, 1080}; int pn = mp_on_now(now); const float *a = pn ? pl_ : B.src[MI.g], *b = pn ? pl_ : B.dst[MI.g], *w = pn ? mp_uv() : MI.uv; float vm[8] = {0}; mv_rec(MI.m, vm, 0); const float *m = vm, zs = fminf(1.5f, fmaxf(.75f, sqrtf(MV.z))); float sx = b[2] / a[2], sy = b[3] / a[3], hx; VkDescriptorSet cur = VK_NULL_HANDLE;
    if (MI.log) { static uint64_t at; if (now >= at + 60) { at = now; LOG("[bot] items: view me %.1f %.1f %.1f m %.6g %.6g %.6g %.6g %.6g %.6g src %.1f %.1f %.1f %.1f dst %.1f %.1f %.1f %.1f image %ux%u", MI.me[0], MI.me[1], MI.me[2], m[0], m[1], m[3], m[4], m[5], m[7], a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], u->w, u->h); } }
    if (sheet) { mi_sheet(u, 1); vkCmdEndRenderPass(c); cb_barrier(); return; }
    for (int q = MI.nk - 1; q >= 0; q--) for (int j = MI.k[q].m == 2 ? n + nm : MI.k[q].m ? n : 0, j1 = MI.k[q].m == 2 ? n + nm + nr : MI.k[q].m ? n + nm : n; j < j1; j++) {   // the first kind listed is drawn last, over the others
        if (MI.k[q].off && MI.k[q].m != 2) break; hx = (MI.k[q].m ? MI.msize : MI.size) / 2 * zs * mv_size(MI.k[q].cat) * (MI.k[q].pt ? .74f : 1);   // (the patches' pictures fill their squares)
        uint32_t id = *(uint32_t *)(s[j].h + MI.id); if (id >> 28 != (MI.k[q].m == 2 ? 2 : MI.k[q].m ? 1 : 6) || *(int32_t *)(s[j].h + MI.kind) < MI.k[q].k || *(int32_t *)(s[j].h + MI.kind) > MI.k[q].k2) continue; const float *p = s[j].p; if ((p[0] == 0 && p[2] == 0) || !(fabsf(p[0]) < 1e5f && fabsf(p[2]) < 1e5f)) continue; if (MI.k[q].m == 2) { if (id == 0x20000000u) hx *= 1.4f; MI.k[q].seen = 1; if (MI.k[q].off) continue; }
        float qu = w[0] * p[0] + w[1] * p[2] + w[2], qv = w[3] * p[0] + w[4] * p[2] + w[5], x = b[0] + (m[0] * qu + m[1] * qv + m[3] - a[0]) * sx, y = b[1] + (-(m[4] * qu + m[5] * qv + m[7]) - a[1]) * sy;
        if (!(x > -hx && y > -hx && x < (float)u->w + hx && y < (float)u->h + hx)) continue;
        float iw = (float)MI.k[q].w, ih = (float)MI.k[q].h, ax = iw >= ih ? hx : hx * iw / ih, ay = iw <= ih ? hx : hx * ih / iw, y0 = y - ay, y1 = y + ay; if (g_origin_ll) { y0 = (float)u->h - y0; y1 = (float)u->h - y1; }
        int lv = !MI.have_me || MI.up <= 0 ? 0 : p[1] > MI.me[1] + MI.up ? 1 : p[1] < MI.me[1] - MI.down ? 2 : 0; if (!MI.k[q].im) continue;
        struct { float box[4], tint[4]; } pc = {{(x - ax) * 2 / (float)u->w - 1, y0 * 2 / (float)u->h - 1, (x + ax) * 2 / (float)u->w - 1, y1 * 2 / (float)u->h - 1}, {MI.k[q].pt ? 0 : MI.k[q].c[0], MI.k[q].pt ? mi_clock() : MI.k[q].c[1], MI.k[q].pt ? (float)MI.k[q].pt : MI.k[q].c[2], (!MI.k[q].pt && MI.k[q].c[2] > 0 ? 2.f : 1.f) + .25f * (float)lv}};
        if (MI.k[q].sil) { memcpy(pc.tint, MI.k[q].rgb, 12); pc.tint[3] = 11 + .25f * (float)lv; }
        VkDescriptorSet ds = MI.k[q].ds; if (ds != cur) { vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &ds, 0, NULL); cur = ds; }
        vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0);
        if (MI.k[q].tw) for (int z = 0; z < 4; z++) { float tt = (float)(now % 6000) / 40.f + (float)z * .25f + (float)j * .37f, ph = tt - floorf(tt), an = 2.4f * floorf(tt) + 1.5708f * (float)z, ts = hx * .62f * sinf(3.14159f * ph), tx = x + cosf(an) * hx * .95f, ty = y + sinf(an) * hx * .95f, a0 = ty - ts, a1 = ty + ts; if (ts < .5f) continue;   // four sparks, each at a new place every time it comes
            if (g_origin_ll) { a0 = (float)u->h - a0; a1 = (float)u->h - a1; } float bx[4] = {(tx - ts) * 2 / (float)u->w - 1, a0 * 2 / (float)u->h - 1, (tx + ts) * 2 / (float)u->w - 1, a1 * 2 / (float)u->h - 1}; memcpy(pc.box, bx, sizeof bx); pc.tint[0] = 1; pc.tint[1] = .82f; pc.tint[2] = .25f; pc.tint[3] = 4;
            vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0); } }
    vkCmdEndRenderPass(c); cb_barrier();
}

// ---- DM_BOT_PLAN: a map of our own where the game has none (12-23, the user: 
//) ----
//   DM_BOT_PLAN_LOG=fs[|fs...] (a test's)   once for each of these fragment shaders (8 digits): the vertex shader's key, its attributes and the buffers bound to it, as numbers
static void mp_log(const pipe_key *k, int cnt, int inst, int bi, int bv) {
    static char e[400]; static int gen = -1, nd; static char done[64][20]; if (gen != atomic_load(&vkb_bot_regen)) { gen = atomic_load(&vkb_bot_regen); const char *v = getenv("DM_BOT_PLAN_LOG"); snprintf(e, sizeof e, "%s", v ? v : ""); nd = 0; }
    if (!*e || !k->sh[0] || !k->sh[1] || nd == 64 || P.w != 960) return; char f[9]; snprintf(f, 9, "%.8s", k->sh[1]->key); if (!strstr(e, f)) return; char id[20]; snprintf(id, sizeof id, "%.8s%.8s", f, k->sh[0]->key); for (int i = 0; i < nd; i++) if (!strcmp(done[i], id)) return; strcpy(done[nd++], id);
    LOG("[bot] plan: fs %s vs %s count %d x %d base inst %d base vert %d", f, k->sh[0]->key, cnt, inst, bi, bv);
    for (int u_ = 0; u_ < 2; u_++) for (int b = 0; b < 16; b++) { const p_bind_buf *u = u_ ? &D.ssbo[0][b] : &D.ubo[0][b]; if (!u->addr || u->size < 16) continue; size_t z = u->size > 1024 ? 1024 : (size_t)u->size & ~(size_t)15; if (!mtl_addr(u->addr, z, NULL, NULL)) continue; float m[256]; memcpy(m, (const void *)(uintptr_t)u->addr, z);
        LOG("[bot] plan %s: %s %d at %#llx size %llu", f, u_ ? "storage" : "uniform", b, (unsigned long long)u->addr, (unsigned long long)u->size);
        for (size_t r = 0; r < z / 16 && r < 64; r += 4) { char o[400]; int p = 0; for (size_t q = r * 4; q < (r + 4) * 4 && q < z / 4; q++) p += snprintf(o + p, sizeof o - (size_t)p, " %.5g", m[q]); LOG("[bot] plan %s:   row %zu:%s", f, r, o); } } }

//   DM_BOT_PLAN=screen[|screen...]:cx,cz,hh,top,low   on these screens the game's own arena is drawn once more from straight above, piece by piece, into a picture kept while the match
//                          lasts, and shown as the map: its middle in the world, half its height there, and between which heights. Each still, solid piece is drawn once, by its own draw
//                          with a second camera (the view's uniform buffer of 768 bytes, copied and changed); the riders and things lying about then go on it as on City Trial's map
//   DM_BOT_PLAN_AREA=x,z:cx,cz,hh[,r][|...]   (r: within r instead, for a player alone or riders who start away from the middle: a Road Trip challenge all over the city, else redrawn wider halfway with a blink)   an arena known by the middle of the riders at its start (logged; within 100): its own middle and half height; hh 0: no map there. Else the map is
//                          drawn again twice as wide when the player leaves it, and is off for the match when they leave that too
//   DM_BOT_PLAN_SKIP=fs[|fs...]  pieces with these fragment shaders (8 digits) are left out
//   DM_BOT_PLAN_MOVE=g:x,y,w,h[|...]   while the map shows, a group goes into this rectangle of the lower screen instead of its own (out of the map's middle)
//   DM_BOT_PLAN_LOOK=dark,ps    how light it is shown (each step halves its light's square: 2 steps, half); ps 1: the pieces' colours too are made for the camera above (their fog and shine)
enum { MP_W = 1240, MP_H = 1080, MP_PX = 2480, MP_PY = 2160, MP_N = 4096 };
static struct { int gen, on, ps, clear, done, seen, nm, mg[4], moved; float mr[4][4], mo[4][4]; char skip[200]; uint64_t scr, last, live, fr, first; int left, shown, quiet; int placed, wait, off, nar; float ar[12][6], h0, zoom, dx, dz, fx, fz, cx, cz, hh, top, low, light, uv[6]; vtex *col, *dep; VkImageView v; VkDescriptorSet ds; VkFramebuffer fb[3]; vtex *fbim[3];
    struct { uint64_t h, f; int n, done; } t[MP_N]; } MP = {.gen = -1};
static int g_mp_want;
static void mp_area(void) { float hw = MP.hh * MP_W / MP_H; MP.uv[0] = .5f / hw; MP.uv[1] = 0; MP.uv[2] = .5f - MP.cx * .5f / hw; MP.uv[3] = 0; MP.uv[4] = .5f / MP.hh; MP.uv[5] = .5f - MP.cz * .5f / MP.hh; }
// where the map's middle is: DM_BOT_PLAN's, unless the riders start somewhere else (a corner of the island): then the middle of them all. 1: known
static int mp_place(uint64_t now) {
    if (MP.placed) return 1; if (!MI.a[2].vt) return MP.placed = 1; uint64_t b = mi_base(&MI.a[2], now), w = vkb_main_base() + MI.a[2].vt; float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f}; int c = 0, n = atomic_load(&MI.a[2].n); if (!b) { if (++MP.wait > 600) MP.placed = 1; return MP.placed; }
    for (int j = 0; j < n; j++) { uint64_t a = b + (uint64_t)j * MI.a[2].stride, v = 0; uint32_t id = 0; float p[3]; if (!mi_rd(a, &v, 8) || v != w || !mi_rd(a + MI.rid, &id, 4) || id >> 28 != 2 || !mi_rd(a + MI.rpos, p, 12) || (p[0] == 0 && p[2] == 0) || !(fabsf(p[0]) < 1e4f && fabsf(p[2]) < 1e4f)) continue; c++; for (int k = 0; k < 2; k++) { if (p[k * 2] < lo[k]) lo[k] = p[k * 2]; if (p[k * 2] > hi[k]) hi[k] = p[k * 2]; } }
    if (!c) { if (++MP.wait % 45 == 0) atomic_store(&MI.a[2].base, 0); if (MP.wait > 600) MP.placed = 1; return MP.placed; }   // (the last stadium's array: looked for again)
    float x = (lo[0] + hi[0]) / 2, z = (lo[1] + hi[1]) / 2; int own = fabsf(x - MP.dx) > MP.hh * .4f || fabsf(z - MP.dz) > MP.hh * .4f; MP.cx = own ? x : MP.dx; MP.cz = own ? z : MP.dz; MP.hh = MP.h0; for (int i = 0; i < MP.nar; i++) if (MP.ar[i][5] > 0 ? (c == 1 || own) && fabsf(x - MP.ar[i][0]) < MP.ar[i][5] && fabsf(z - MP.ar[i][1]) < MP.ar[i][5] : fabsf(x - MP.ar[i][0]) < 100 && fabsf(z - MP.ar[i][1]) < 100) { MP.cx = MP.ar[i][2]; MP.cz = MP.ar[i][3]; MP.hh = MP.ar[i][4]; if (!(MP.hh > 0)) { MP.hh = MP.h0; MP.off = 1; } break; } mp_area(); MP.placed = 1; LOG("[bot] plan: %d riders from %.0f %.0f to %.0f %.0f: middle %.0f %.0f (theirs %.0f %.0f) half height %.0f%s", c, lo[0], lo[1], hi[0], hi[1], MP.cx, MP.cz, x, z, MP.hh, MP.off ? ", none here" : ""); return !MP.off; }
static void mp_init(void) {
    MP.gen = atomic_load(&vkb_bot_regen); MP.on = 0; MP.scr = 0; const char *e = getenv("DM_BOT_PLAN"), *c = e ? strchr(e, ':') : NULL; if (!c || sscanf(c + 1, "%f,%f,%f,%f,%f", &MP.cx, &MP.cz, &MP.hh, &MP.top, &MP.low) != 5 || MP.hh <= 0 || MP.top <= MP.low) return;
    char b[200], *sv = NULL; snprintf(b, sizeof b, "%.*s", (int)(c - e), e); for (char *t = strtok_r(b, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) for (int i = 0; i < B.ns; i++) if (!strcmp(B.s[i].name, t)) MP.scr |= 1ull << i;
    MP.light = 12; MP.ps = 0; MP.nm = MP.moved = 0; e = getenv("DM_BOT_PLAN_MOVE"); char mb[200], *s3 = NULL; snprintf(mb, sizeof mb, "%s", e ? e : ""); for (char *t = strtok_r(mb, "|", &s3); t && MP.nm < 4; t = strtok_r(NULL, "|", &s3)) { float *m = MP.mr[MP.nm]; int g; if (sscanf(t, "%d:%f,%f,%f,%f", &g, m, m + 1, m + 2, m + 3) == 5 && g >= 0 && g < BOT_NG && B.hasg[g]) { MP.mg[MP.nm] = g; memcpy(MP.mo[MP.nm++], B.dst[g], 16); } else LOG("[RED] [bot] DM_BOT_PLAN_MOVE \"%s\" not understood", t); }
    e = getenv("DM_BOT_PLAN_SKIP"); snprintf(MP.skip, sizeof MP.skip, "%s", e ? e : ""); e = getenv("DM_BOT_PLAN_LOOK"); if (e) sscanf(e, "%f,%d", &MP.light, &MP.ps); e = getenv("DM_BOT_PLAN_ZOOM"); MP.zoom = e && atof(e) > 0 ? (float)atof(e) : 1; if (MI.gen != MP.gen) mi_init(); MP.on = MP.scr != 0; MP.last = 0;
    MP.dx = MP.cx; MP.dz = MP.cz; MP.h0 = MP.hh; MP.placed = MP.nar = 0; mp_area();
    e = getenv("DM_BOT_PLAN_AREA"); char ab[400], *s4 = NULL; snprintf(ab, sizeof ab, "%s", e ? e : ""); for (char *t = strtok_r(ab, "|", &s4); t && MP.nar < 12; t = strtok_r(NULL, "|", &s4)) { float *m = MP.ar[MP.nar]; m[5] = 0; if (sscanf(t, "%f,%f:%f,%f,%f,%f", m, m + 1, m + 2, m + 3, m + 4, m + 5) >= 5) MP.nar++; else LOG("[RED] [bot] DM_BOT_PLAN_AREA \"%s\" not understood", t); }
    LOG("[bot] plan: %s, middle %.0f %.0f half height %.0f from %.0f to %.0f", MP.on ? "on" : "no such screen", MP.cx, MP.cz, MP.hh, MP.top, MP.low); }
static int mi_me(uint64_t now) {   // the player's place by the riders' array alone
    uint64_t rb = mi_base(&MI.a[2], now), rw = vkb_main_base() + MI.a[2].vt; int rn = atomic_load(&MI.a[2].n); MI.have_me = 0;
    for (int j = 0; rb && j < rn && !MI.have_me; j++) { uint64_t a = rb + (uint64_t)j * MI.a[2].stride, v = 0; uint32_t id = 0; if (!mi_rd(a, &v, 8) || v != rw) { atomic_store(&MI.a[2].base, 0); break; } if (mi_rd(a + MI.rid, &id, 4) && id == 0x20000000u) MI.have_me = mi_rd(a + MI.rpos, MI.me, 12); }
    return MI.have_me; }
static int mp_live(void) { return MP.on && MP.live && atomic_load(&g_presents) + 1 <= MP.live + 2 && B.scr >= 0 && (MP.scr >> B.scr & 1); }
static uint64_t mp_h(uint64_t h, const void *p, size_t n) { const uint8_t *d = p; for (size_t i = 0; i + 4 <= n; i += 4) { uint32_t w; memcpy(&w, d + i, 4); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; } return h; }
// a draw of the game's, its pass prepared (while off for this match only the passing frames are noted): is it a piece of the arena that is to be drawn into the map now?
static void mp_see(const pipe_key *k, const p_draw_idx *di) {
    if (MP.gen != atomic_load(&vkb_bot_regen)) mp_init(); if (!MP.on || !di || B.scr < 0 || !(MP.scr >> B.scr & 1) || !k->sh[0] || !k->sh[1] || k->sh[2] || k->sh[3] || P.key.color[0] != VK_FORMAT_B10G11R11_UFLOAT_PACK32 || !P.key.depth || !D.ds.dt || (D.color.blend_en & 1) || di->count < 60) return;
    const p_bind_buf *u = &D.ubo[0][0], *w = &D.ssbo[0][0]; if (!u->addr || u->size != 768 || !w->addr || w->size < 48 || !mtl_addr(u->addr, 768, NULL, NULL) || !mtl_addr(w->addr, 48, NULL, NULL)) return; float pr[4]; memcpy(pr, (const char *)(uintptr_t)u->addr + 144, 16); if (pr[2] != -1 || pr[3] != 0) return;   // the main camera: a perspective
    uint64_t now = atomic_load(&g_presents) + 1; if (now > MP.last + 90) { memset(MP.t, 0, sizeof MP.t); MP.done = MP.seen = MP.shown = MP.quiet = 0; MP.first = 0; MP.clear = 1; MP.placed = MP.wait = MP.off = MI.have_me = 0; mf_start(now); } MP.last = now; if (MP.off) return; if (MP.fr != now) { mf_step(now); float bk[9]; memcpy(bk, (const char *)(uintptr_t)u->addr + 56, 36); MP.fx = -bk[0]; MP.fz = -bk[8]; MP.fr = now; MP.left = 6; }
    uint64_t q[8] = {di->ibuf, (uint64_t)(uint32_t)di->count << 32 | (uint32_t)di->base_vertex, (uint64_t)D.vbuf[0].address, (uint64_t)(uintptr_t)k->sh[0], (uint64_t)(uintptr_t)k->sh[1]}, h = mp_h(1469598103934665603ull, q, 40); h = mp_h(h, (const void *)(uintptr_t)w->addr, 48); if (!h) h = 1;
    if (*MP.skip) { char f[9]; snprintf(f, 9, "%.8s", k->sh[1]->key); if (strstr(MP.skip, f)) return; }
    unsigned i = (unsigned)h % MP_N, z = 0; int fr = -1; while (MP.t[i].h && MP.t[i].h != h && z++ < 64) { if (fr < 0 && !MP.t[i].done && MP.t[i].f + 2 < now) fr = (int)i; i = (i + 1) % MP_N; } if (MP.t[i].h != h) { if (fr >= 0) i = (unsigned)fr; else if (z >= 64) return; MP.t[i].h = h; MP.t[i].f = 0; MP.t[i].n = MP.t[i].done = 0; MP.seen++; } if (MP.t[i].done || MP.t[i].f == now) return;   // (what moves is new every frame: its place in the table is free again when it is gone)
    MP.t[i].n = MP.t[i].f + 1 == now ? MP.t[i].n + 1 : 1; MP.t[i].f = now; if (MP.t[i].n < 12 || MP.left <= 0 || !mf_ready() || !mp_place(now)) return;   // (what moves, or is rewritten each frame as a rider's body, never gets there)
    { float m[12]; memcpy(m, (const void *)(uintptr_t)w->addr, 48); if ((m[3] != 0 || m[11] != 0) && (MP.t[i].n < 40 || mf_near(m[3], m[11]))) { if (MP.t[i].n >= 40) MP.t[i].n = 20; return; } }   // a foe standing still is a mark, not a part of the map
    MP.t[i].done = 1; MP.left--; MP.done++; g_mp_want = 1;
    if (getenv("DM_BOT_PLAN_LOG")) { float m[12]; memcpy(m, (const void *)(uintptr_t)w->addr, 48); LOG("[bot] plan piece: fs %.8s count %d x %d at %.2f %.2f %.2f", k->sh[1]->key, di->count, di->instances, m[3], m[7], m[11]); } }
static int mp_prepare(void) {
    if (P.active) return 1; if (!MP.col) { tex_t t; memset(&t, 0, sizeof t); t.magic = MAGIC('T', 'E', 'X', 0); t.serial = ~0ull - 90; t.d.target = NVN_TEXTURE_TARGET_2D; t.d.format = NVN_FORMAT_R11G11B10F; t.d.width = MP_PX; t.d.height = MP_PY; t.d.depth = 1; t.d.levels = 1; MP.col = vt_create(&t); t.serial = ~0ull - 91; t.d.format = NVN_FORMAT_DEPTH32F; MP.dep = vt_create(&t); MP.clear = 1;
        LOG("[bot] plan: images %s vk%d, %s vk%d", MP.col ? "yes" : "no", MP.col ? MP.col->fmt : 0, MP.dep ? "yes" : "no", MP.dep ? MP.dep->fmt : 0); } if (!MP.col || !MP.dep) { MP.on = 0; return 0; }
    lsnap_drop_all(); memset(P.cv, 0, sizeof P.cv); P.dv = NULL; memset(g_bcrt_pend, 0, sizeof g_bcrt_pend); g_dup_mask = 0;
    if (MP.clear) { VkCommandBuffer c = cb(); if (!c) return 0; MP.clear = 0; VkClearColorValue cc = {{0, 0, 0, 0}}; VkClearDepthStencilValue dc = {0, 0}; VkImageSubresourceRange a = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, z = {MP.dep->aspect, 0, 1, 0, 1}; cb_barrier(); vkCmdClearColorImage(c, MP.col->img, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &a); vkCmdClearDepthStencilImage(c, MP.dep->img, VK_IMAGE_LAYOUT_GENERAL, &dc, 1, &z); cb_barrier(); }
    rp_key k; memset(&k, 0, sizeof k); k.color[0] = MP.col->fmt; k.ncolor = 1; k.samples = 1; k.depth = MP.dep->fmt; VkImageView v[2] = {view_get(MP.col, VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1, VK_IMAGE_ASPECT_COLOR_BIT, NULL), view_get(MP.dep, VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1, MP.dep->aspect, NULL)}; VkRenderPass rp = rp_get(&k); if (!v[0] || !v[1] || !rp) return 0;
    struct { VkImageView v[9]; uint32_t w, h, l; } fk; memset(&fk, 0, sizeof fk); fk.v[0] = v[0]; fk.v[1] = v[1]; fk.w = MP_PX; fk.h = MP_PY; fk.l = 1; VkFramebuffer fb = nvn_hm_get(&g_fbs, &fk);
    if (!fb) { VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = v, .width = MP_PX, .height = MP_PY, .layers = 1}; if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &fb) != VK_SUCCESS) return 0; nvn_hm_put(&g_fbs, &fk, fb); }
    P.cv[0] = MP.col; P.clv[0] = P.cly[0] = 0; P.rp = rp; P.key = k; P.w = MP_PX; P.h = MP_PY; P.layers = 1; P.fb = fb; P.layered = 0; P.bot = 2; return 1; }
static void mp_key(pipe_key *k) { k->ds.dt = 1; k->ds.dw = 1; k->ds.df = NVN_DEPTH_FUNC_GREATER; k->ds.st = 0; k->poly.cull = 0; k->poly.offset_en = 0; k->chmask.mask = 0xf; k->color.blend_en = 0; }
// the view's uniform buffer for the camera above. Its rows: 0-2 the view, 3-5 the camera's place and axes, 6-9 the projection, 14-17 and 22-25 both together for places less the camera's
static int mp_ubo(int vs, const void *src, size_t n, VkBuffer *b, VkDeviceSize *off) {
    if (B.on != 2 || !src || n < 288 || (!vs && !MP.ps)) return 0; const p_bind_buf *u = &D.ubo[0][0]; if (vs && (uint64_t)(uintptr_t)src != u->addr) return 0; if (!vs && memcmp(src, (const void *)(uintptr_t)u->addr, 64)) return 0;
    uint8_t *d = ar_alloc((n + 15) & ~(size_t)15, b, off); if (!d) return 0; memcpy(d, src, n); float hw = MP.hh * MP_W / MP_H, r = MP.top - MP.low, m[26][4]; size_t z = n < sizeof m ? n : sizeof m; memcpy(m, d, z);
    const float v[6][4] = {{1, 0, 0, -MP.cx}, {0, 0, -1, MP.cz}, {0, 1, 0, -MP.top}, {1, 0, 0, MP.cx}, {0, 0, 1, MP.top}, {0, -1, 0, MP.cz}}, p[4][4] = {{1 / hw, 0, 0, 0}, {0, -1 / MP.hh, 0, 0}, {0, 0, 1 / r, 1}, {0, 0, 0, 1}}, w[4][4] = {{1 / hw, 0, 0, 0}, {0, 0, 1 / MP.hh, 0}, {0, 1 / r, 0, 1}, {0, 0, 0, 1}};
    memcpy(m[0], v, sizeof v); memcpy(m[6], p, sizeof p); memcpy(m[14], w, sizeof w); memcpy(m[22], w, sizeof w); memcpy(d, m, z); return 1; }
// at the present: the map as this frame's under image (bot_under_end lays it below all else), and the frame's view of it for the marks
static void mp_moves(int on) { if (on == MP.moved) return; MP.moved = on; for (int i = 0; i < MP.nm; i++) { int fit = 0; for (int j = 0; j < g_nft; j++) fit |= g_ft[j].g == MP.mg[i]; if (!fit) memcpy(B.dst[MP.mg[i]], on ? MP.mr[i] : MP.mo[i], 16); } }
static void mp_frame(uint64_t now) {
    if (MP.on && !MP.off && MP.live + 1 == now && MI.have_me) { float x = MP.uv[0] * MI.me[0] + MP.uv[2], y = MP.uv[4] * MI.me[2] + MP.uv[5]; if (x < 0 || y < 0 || x > 1 || y > 1) { if (MP.hh < MP.h0 * 1.9f) { MP.hh = MP.h0 * 2; mp_area(); memset(MP.t, 0, sizeof MP.t); MP.done = 0; MP.clear = 1; } else MP.off = 1; LOG("[bot] plan: the player left it (%.0f %.0f): %s", MI.me[0], MI.me[2], MP.off ? "off for this match" : "drawn again, twice as wide"); } }   // (a long straight course, not an arena)
    // shown once its pieces are in (45 frames with none left waiting, 120 at the most): they go in six a frame, and it came up as flowers and specks with no ground under them
    if (MP.on && !MP.shown && MP.done && now <= MP.fr + 2) { if (!MP.first) MP.first = now; MP.quiet = MP.left > 0 ? MP.quiet + 1 : 0; if (MP.quiet >= 45 || now >= MP.first + 120) { MP.shown = 1; LOG("[bot] plan: shown after %d frames, %d pieces", (int)(now - MP.first), MP.done); } }
    if (MP.on) mp_moves(!MP.off && MP.shown && MP.col && MP.done && B.scr >= 0 && (MP.scr >> B.scr & 1) && now <= MP.last + 2);
    { static int none; if (MP.on && !MP.off && B.scr >= 0 && (MP.scr >> B.scr & 1) && now <= MP.last + 2 && !mi_me(now)) { if (++none == 240) { none = 0; atomic_store(&MI.a[2].base, 0); LOG("[bot] plan: no player found, the riders are looked for again"); } } else none = 0; }   // (another stadium: its own array, the old one's memory still there)
    if (!MP.on || MP.off || !MP.shown || !MP.col || !MP.done || B.scr < 0 || !(MP.scr >> B.scr & 1) || now > MP.last + 2 || !MI.have_me) return; MP.live = now; MI.g = 186; const float a[4] = {0, 0, MP_W, MP_H}; float l = hypotf(MP.fx, MP.fz), c_ = l > .01f ? -MP.fz / l : 1, s_ = l > .01f ? -MP.fx / l : 0, q[2] = {.5f, .5f};
    if (MI.have_me) { q[0] = MP.uv[0] * MI.me[0] + MP.uv[2]; q[1] = MP.uv[4] * MI.me[2] + MP.uv[5]; } float zs = MP.hh / MP.h0, m[8] = {c_ * MP_W * zs, -s_ * MP_H * zs, 0, 0, -s_ * MP_W * zs, -c_ * MP_H * zs, 0, 0};   // the player in the middle, the camera's way up: what the game's own small map does
    m[3] = MP_W / 2.f - m[0] * q[0] - m[1] * q[1]; m[7] = -MP_H / 2.f - m[4] * q[0] - m[5] * q[1]; memcpy(MI.m, m, sizeof m); g_mvz = MP.zoom; mv_frame(MI.m, a, now); g_mvz = 1; MV.f = now; MI.m_f = now; UN.used = 1; UN.cleared_at = now;
    static uint64_t at; if (now >= at + 300) { at = now; LOG("[bot] plan: %d pieces drawn of %d seen", MP.done, MP.seen); } }
static void mp_quad(VkCommandBuffer c, int i, vtex *u, VkImageView uv, uint64_t now) {
    if (MP.live != now || !mi_pipe()) return;
    if (!MP.ds) { VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = MP.col->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = MP.col->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}}; VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = MI.dp, .descriptorSetCount = 1, .pSetLayouts = &K.dsl};
        if (vkCreateImageView(g_vk.dev, &vc, NULL, &MP.v) != VK_SUCCESS || vkAllocateDescriptorSets(g_vk.dev, &ai, &MP.ds) != VK_SUCCESS) { MP.on = 0; return; } VkDescriptorImageInfo ii = {K.smp, MP.v, VK_IMAGE_LAYOUT_GENERAL}; VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = MP.ds, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii}; vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL); }
    if (MP.fbim[i] != u) { VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = K.rp, .attachmentCount = 1, .pAttachments = &uv, .width = u->w, .height = u->h, .layers = 1}; if (vkCreateFramebuffer(g_vk.dev, &fc, NULL, &MP.fb[i]) != VK_SUCCESS) return; MP.fbim[i] = u; }
    float vm[8] = {0}; mv_rec(MI.m, vm, 0); float k = hypotf(vm[0], vm[4]) / MP_W, an = atan2f(-vm[4], vm[0]) / 6.2831853f; if (an < 0) an += 1; if (an > .9999f) an = 0; if (!(k > 0)) return;
    struct { float box[4], tint[4]; } pc = {{-1, g_origin_ll ? 1 : -1, 1, g_origin_ll ? -1 : 1}, {k, vm[3] / MP_W, -vm[7] / MP_H, 20 + an}}; pc.tint[3] = 20 + (float)(int)fminf(39, fmaxf(0, MP.light)) + an;
    VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = K.rp, .framebuffer = MP.fb[i], .renderArea = {{0, 0}, {u->w, u->h}}}; cb_barrier(); vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE); VkViewport v = {0, 0, (float)u->w, (float)u->h, 0, 1}; VkRect2D rc = {{0, 0}, {u->w, u->h}};
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, MI.pipe); vkCmdSetViewport(c, 0, 1, &v); vkCmdSetScissor(c, 0, 1, &rc); vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, K.pl, 0, 1, &MP.ds, 0, NULL); vkCmdPushConstants(c, K.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc); vkCmdDraw(c, 6, 1, 0, 0); vkCmdEndRenderPass(c); cb_barrier(); }
static int mp_on_now(uint64_t now) { return MP.live == now; }
static const float *mp_uv(void) { return MP.uv; }
static void mp_way(float *w) { w[0] = MP.fx; w[1] = MP.fz; }   // the camera's way
static const float *mp_rect(int g, const float *own) { if (mp_live()) for (int i = 0; i < MP.nm; i++) if (MP.mg[i] == g) return MP.mr[i]; return own; }
