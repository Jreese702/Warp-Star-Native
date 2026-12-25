// ---------- Memory finder (12-14, the user on Road Trip's lower screen: ) ----------
// A tool to find where a game keeps a value it shows (Kirby Air Riders: the rider's nine stats, so the lower screen can show them from the start of a run, not
// only after a victory screen). It is driven by a file: put <external files>/memfind.txt (one command line) and within ~2 s a thread of its own runs the command,
// logs what it found ([memfind] lines), keeps the hits in memfind_hits.txt and deletes the command file. Reads go through process_vm_readv (bot_rd): a page
// freed meanwhile fails instead of faulting. Nothing is written into the game.
//   find <v1,v2,...>        every rw mapping: the values in a row as u8, u16, s32, f32, and as s32 / f32 every 8 bytes; at most 200 hits
//   findset <v1,v2,...>     the same, in any order (the game may keep the stats in another order than it shows them)
//   refine <v1,v2,...>      the kept hits that now hold these values (after the values changed in the game): the rest are dropped
//   ptr <hex address> <hex range>   8-byte words in every rw mapping (main's data first) that point into [address - range, address]: the next link of a path
//   chain <hex address> <hex range> <depth>   pointers back from the address, level by level (a pass over memory each), until words in the game's main
//                           module: each such root is logged as a DM_BOT_SCENE-style path  (stacks and this finder's own
//                           list skipped; at most 512 targets a level)
// Each address is logged with its mapping (main+offset for the game's main module) so a fixed path from main can be written down.
#include <sys/stat.h>
typedef struct { uint64_t a; int kind; } mf_hit;   // kind: 0 u8, 1 u16, 2 s32, 3 f32, 4 s32 every 8, 5 f32 every 8
static mf_hit mf_hits[200]; static int mf_nh;
static const char *mf_kn[6] = {"u8", "u16", "s32", "f32", "s32/8", "f32/8"};
static void mf_where(uint64_t a, char *out, size_t n) {
    for (int i = 0; i < g_nmod; i++) { uint64_t b = (uint64_t)(uintptr_t)g_mod[i].base; if (a >= b && a < b + g_mod[i].size) { snprintf(out, n, "%s+%#llx", g_mod[i].name, (unsigned long long)(a - b)); return; } }
    snprintf(out, n, "-");
}
typedef struct { uint64_t lo, hi; char nm[64]; } mf_map;
static int mf_maps(mf_map *m, int max) {   // rw mappings, the game's main module's first
    FILE *f = fopen("/proc/self/maps", "r"); if (!f) return 0; char line[512]; int n = 0;
    while (n < max && fgets(line, sizeof line, f)) {
        unsigned long long lo, hi; char perm[8] = ""; char nm[256] = "";
        if (sscanf(line, "%llx-%llx %7s %*s %*s %*s %255[^\n]", &lo, &hi, perm, nm) < 3) continue;
        if (perm[0] != 'r' || perm[1] != 'w') continue;
        if (strstr(nm, "/dev/") || strstr(nm, "[stack") || strstr(nm, "kgsl") || strstr(nm, ".so") || strstr(nm, "dalvik") || strstr(nm, ".art") || strstr(nm, ".oat")) continue;
        if (hi - lo > (8ull << 30)) continue;
        m[n].lo = lo; m[n].hi = hi; snprintf(m[n].nm, sizeof m[n].nm, "%s", nm[0] ? nm : "anon"); n++;
    }
    fclose(f); return n;
}
static int mf_set;   // findset: v sorted, the row compared as a multiset
static double mf_el(const uint8_t *p, int kind, int i) {
    switch (kind) { case 0: return p[i]; case 1: { uint16_t x; memcpy(&x, p + 2 * i, 2); return x; }
    case 2: case 4: { int32_t x; memcpy(&x, p + (kind == 2 ? 4 : 8) * i, 4); return x; }
    default: { float x; memcpy(&x, p + (kind == 3 ? 4 : 8) * i, 4); return x != x ? -1e30 : x; } }
}
static int mf_dcmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static int mf_match(const uint8_t *p, int kind, const double *v, int nv) {
    if (mf_set) { double e[32]; double lo = v[0] - .01, hi = v[nv - 1] + .01;
        for (int i = 0; i < nv; i++) { e[i] = mf_el(p, kind, i); if (e[i] < lo || e[i] > hi || ((kind == 3 || kind == 5) && fabs(e[i] - floor(e[i] + .5)) > .01)) return 0; }
        qsort(e, nv, sizeof *e, mf_dcmp); for (int i = 0; i < nv; i++) if (fabs(e[i] - v[i]) > .01) return 0;
        return 1; }
    for (int i = 0; i < nv; i++) {
        switch (kind) {
        case 0: if (p[i] != (uint8_t)v[i]) return 0; break;
        case 1: { uint16_t x; memcpy(&x, p + 2 * i, 2); if (x != (uint16_t)v[i]) return 0; break; }
        case 2: case 4: { int32_t x; memcpy(&x, p + (kind == 2 ? 4 : 8) * i, 4); if (x != (int32_t)v[i]) return 0; break; }
        default: { float x; memcpy(&x, p + (kind == 3 ? 4 : 8) * i, 4); if (!(fabsf(x - (float)v[i]) < .01f)) return 0; break; }
        }
    }
    return 1;
}
static const int mf_step[6] = {1, 2, 4, 4, 8, 8};
static void mf_keep(void) {
    char path[600]; snprintf(path, sizeof path, "%s/memfind_hits.txt", g_ext); FILE *f = fopen(path, "w"); if (!f) return;
    for (int i = 0; i < mf_nh; i++) { char w[96]; mf_where(mf_hits[i].a, w, sizeof w); fprintf(f, "%llx %s %s\n", (unsigned long long)mf_hits[i].a, mf_kn[mf_hits[i].kind], w); }
    fclose(f);
}
static void mf_find(const double *v, int nv) {
    static mf_map m[32768]; int nm = mf_maps(m, 32768); size_t cs = 1 << 20; uint8_t *buf = malloc(cs + 256); uint64_t scanned = 0; mf_nh = 0;
    if (!buf) return;
    for (int r = 0; r < nm && mf_nh < 200; r++) {
        for (uint64_t a = m[r].lo; a < m[r].hi && mf_nh < 200; a += cs) {
            size_t n = (size_t)((m[r].hi - a) < cs + 256 ? m[r].hi - a : cs + 256);
            if (!bot_rd(a, buf, n)) continue;
            scanned += n < cs ? n : cs;
            for (int k = 0; k < 6; k++) { size_t span = (size_t)mf_step[k] * nv; if (span > n) continue;
                for (size_t o = 0; o + span <= n && o < cs && mf_nh < 200; o += (k == 0 ? 1 : k == 1 ? 2 : 4))
                    if (mf_match(buf + o, k, v, nv)) { mf_hits[mf_nh].a = a + o; mf_hits[mf_nh].kind = k; mf_nh++;
                        char w[96]; mf_where(a + o, w, sizeof w); LOG("[memfind] hit %s at %llx (%s, mapping %llx %s)", mf_kn[k], (unsigned long long)(a + o), w, (unsigned long long)m[r].lo, m[r].nm); } }
        }
    }
    free(buf); LOG("[memfind] find: %d hits in %d mappings, %llu MB read", mf_nh, nm, (unsigned long long)(scanned >> 20)); mf_keep();
}
static void mf_refine(const double *v, int nv) {
    int k = 0;
    for (int i = 0; i < mf_nh; i++) { uint8_t b[256]; size_t span = (size_t)mf_step[mf_hits[i].kind] * nv; if (span > sizeof b) continue;
        if (bot_rd(mf_hits[i].a, b, span) && mf_match(b, mf_hits[i].kind, v, nv)) { mf_hits[k++] = mf_hits[i]; char w[96]; mf_where(mf_hits[i].a, w, sizeof w);
            LOG("[memfind] still %s at %llx (%s)", mf_kn[mf_hits[i].kind], (unsigned long long)mf_hits[i].a, w); } }
    LOG("[memfind] refine: %d of %d hits hold the new values", k, mf_nh); mf_nh = k; mf_keep();
}
static void mf_ptr(uint64_t to, uint64_t range) {
    static mf_map m[32768]; int nm = mf_maps(m, 32768); size_t cs = 1 << 20; uint8_t *buf = malloc(cs); int nh = 0;
    if (!buf) return;
    for (int pass = 0; pass < 2; pass++)   // main's own data first: a path from there survives a restart
    for (int r = 0; r < nm && nh < 300; r++) {
        char w0[96]; mf_where(m[r].lo, w0, sizeof w0); int inmain = !strncmp(w0, "main+", 5); if (inmain != !pass) continue;
        for (uint64_t a = m[r].lo; a < m[r].hi && nh < 300; a += cs) {
            size_t n = (size_t)((m[r].hi - a) < cs ? m[r].hi - a : cs); if (!bot_rd(a, buf, n)) continue;
            for (size_t o = 0; o + 8 <= n && nh < 300; o += 8) { uint64_t q; memcpy(&q, buf + o, 8);
                if (q <= to && q + range >= to) { char w[96]; mf_where(a + o, w, sizeof w); nh++;
                    LOG("[memfind] ptr at %llx (%s, mapping %llx %s) -> %llx (+%#llx)", (unsigned long long)(a + o), w, (unsigned long long)m[r].lo, m[r].nm, (unsigned long long)q, (unsigned long long)(to - q)); } }
        }
    }
    free(buf); LOG("[memfind] ptr: %d words point into [%llx - %#llx, %llx]", nh, (unsigned long long)to, (unsigned long long)range, (unsigned long long)to);
}
typedef struct { uint64_t loc, q; int64_t d; int par; } mf_link;   // the word at loc holds q; q + d is the parent target (par: its index one level up; -1: the address)
static int mf_tcmp(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static void mf_chain(uint64_t to, uint64_t range, int depth) {
    static mf_map m[32768]; int nm = mf_maps(m, 32768); size_t cs = 1 << 20; uint8_t *buf = malloc(cs);
    static mf_link lv[8][512]; int nl[8] = {0}; static uint64_t ts[512][2]; int roots = 0;   // ts: the level's targets, sorted, with their index
    if (!buf) return; if (depth > 8) depth = 8;
    uint64_t own0 = (uint64_t)(uintptr_t)mf_hits, own1 = own0 + sizeof mf_hits;
    for (int L = 0; L < depth && roots < 40; L++) {
        int nt = 0;
        if (L == 0) { ts[0][0] = to; ts[0][1] = 0; nt = 1; }
        else for (int i = 0; i < nl[L - 1]; i++) { ts[nt][0] = lv[L - 1][i].loc; ts[nt][1] = (uint64_t)i; nt++; }
        if (!nt) break;
        qsort(ts, nt, sizeof ts[0], mf_tcmp);
        uint64_t lo = ts[0][0] - range, hi = ts[nt - 1][0];
        for (int r = 0; r < nm; r++) {
            if (strstr(m[r].nm, "stack")) continue;
            for (uint64_t a = m[r].lo; a < m[r].hi; a += cs) {
                size_t n = (size_t)((m[r].hi - a) < cs ? m[r].hi - a : cs); if (!bot_rd(a, buf, n)) continue;
                for (size_t o = 0; o + 8 <= n; o += 8) { uint64_t q; memcpy(&q, buf + o, 8); if (q < lo || q > hi) continue;
                    uint64_t loc = a + o; if (loc >= own0 && loc < own1) continue;
                    int b = 0, e = nt; while (b < e) { int md = (b + e) / 2; if (ts[md][0] < q) b = md + 1; else e = md; }   // the first target >= q
                    if (b >= nt || ts[b][0] - q > range) continue;
                    char w[96]; mf_where(loc, w, sizeof w); int inmain = !strncmp(w, "main+", 5);
                    mf_link k = { loc, q, (int64_t)(ts[b][0] - q), L == 0 ? -1 : (int)ts[b][1] };
                    if (inmain) {   // a root: the path down to the address
                        char path[256]; int pl = snprintf(path, sizeof path, "%s", w + 5); mf_link c = k; int l = L;
                        while (1) { pl += snprintf(path + pl, sizeof path - pl, ",%llx", (unsigned long long)c.d); if (c.par < 0) break; c = lv[--l][c.par]; }
                        LOG("[memfind] chain root %s (depth %d): path main+%s", w, L + 1, path); roots++;
                    } else if (nl[L] < 512) lv[L][nl[L]++] = k;
                }
            }
        }
        LOG("[memfind] chain level %d: %d links (%d kept), %d roots so far", L + 1, nl[L], nl[L], roots);
    }
    free(buf); LOG("[memfind] chain: %d roots", roots);
}
static int mf_vals(const char *s, double *v, int max) { int n = 0; while (*s && n < max) { char *e; double x = strtod(s, &e); if (e == s) break; v[n++] = x; s = *e == ',' ? e + 1 : e; } return n; }
static void *mf_thread(void *arg) {
    char *cmd = arg; double v[32]; int nv;
    LOG("[memfind] %s", cmd);
    mf_set = !strncmp(cmd, "findset ", 8);
    if (mf_set && (nv = mf_vals(cmd + 8, v, 32)) >= 3) { qsort(v, nv, sizeof *v, mf_dcmp); mf_find(v, nv); }
    else if (!strncmp(cmd, "find ", 5) && (nv = mf_vals(cmd + 5, v, 32)) >= 3) mf_find(v, nv);
    else if (!strncmp(cmd, "refine ", 7) && (nv = mf_vals(cmd + 7, v, 32)) >= 3) mf_refine(v, nv);   // in order (a findset hit: refine in the order it is kept)
    else if (!strncmp(cmd, "chain ", 6)) { unsigned long long a = 0, r = 0x400; int d = 4; sscanf(cmd + 6, "%llx %llx %d", &a, &r, &d); mf_chain(a, r, d); }
    else if (!strncmp(cmd, "ptr ", 4)) { unsigned long long a = 0, r = 0x400; sscanf(cmd + 4, "%llx %llx", &a, &r); mf_ptr(a, r); }
    else LOG("[memfind] not understood (find / refine <values>, ptr <address> <range>)");
    free(cmd); return NULL;
}
static void mf_poll(void) {   // bot_gate's tick: every ~2 s, a command file
    static unsigned t; static _Atomic int busy; if (t++ % 120 || !g_ext[0]) return;
    char path[600]; snprintf(path, sizeof path, "%s/memfind.txt", g_ext); struct stat st; if (stat(path, &st)) return;
    FILE *f = fopen(path, "r"); char line[512] = ""; if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); } unlink(path);
    line[strcspn(line, "\r\n")] = 0; if (!line[0]) return;
    if (atomic_exchange(&busy, 1)) { LOG("[memfind] busy: %s dropped", line); return; }
    pthread_t th; char *c = strdup(line);
    if (!c || pthread_create(&th, NULL, mf_thread, c)) { free(c); atomic_store(&busy, 0); return; }
    pthread_join(th, NULL);   // the frame waits: a scan is a one-off of the tool, and hits stay consistent with the frame
    atomic_store(&busy, 0);
}
