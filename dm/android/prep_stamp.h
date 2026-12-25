// The shader preparation's stamp and its decisions (gfx_vk_prepare.inc, DM_VK_PREPARE), in plain C without the replay, so dm/tools/tests/test_prep_stamp.py builds this
// header for the PC and drives it through ctypes.
// The stamp, <DM_PIPELINE_CACHE>.prep1.<driver> in the app's internal cache (beside the driver's pipeline cache file), says what the last preparation was made for: its first
// line "prep1 <chain> <graphics> <compute> <complete>", where chain is a hash of everything that changes the modules and the driver's binaries (the driver, the host's build,
// the SPIR-V set and the translation switches; gfx_vk_prepare.inc prep_chain), graphics and compute the start-up lists' entries then, and complete 1 once a preparation ran to
// its end (0: one began and was skipped or stopped). Lines after the first are for a person reading the file and are not read back.
// Its run file, <stamp>.run ("<abnormal ends in a row> <chain>"), is written when a preparation holds the game and removed when it lets the game go: one still there at the
// next start means that start ended inside it (a crash, a kill, the low-memory killer), and after two such ends in a row under the same chain the preparation is not run again
// until the chain changes (a crash in it at every start would otherwise end every start).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PREP_FNV0 0xcbf29ce484222325ull
static inline uint64_t prep_fnv(uint64_t h, const void *p, size_t n) { const uint8_t *b = (const uint8_t *)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; } return h; }
static inline uint64_t prep_fnv_s(uint64_t h, const char *s) { return s ? prep_fnv(h, s, strlen(s) + 1) : prep_fnv(h, "", 1); }   // (the NUL too: "ab","c" is not "a","bc")

// The environment switches that change a module or its layout (the translator's rewrites, the pools, raw memory, the compute form of mesh shaders), hashed whatever order the
// environment lists them in: each one's own hash, XORed. A switch named outside these prefixes changes no module, or changes one only through a file the chain hashes already
static inline int prep_env_counts(const char *kv) {
    static const char *const pre[] = {"DM_SPV_", "DM_VK_HARR_POOL", "DM_VK_POOL", "DM_VK_RAW_GMEM", "DM_VK_GMEM", "DM_VK_MESH_EMU", "DM_VK_LOOP"};
    // DM_SPV_RELAX_FS=<list> (gfx_vk_draw.inc spv_fit_relax) changes a few shaders' modules only: their pipelines compile in the background as any met for the first
    // time, so a list (and a change to it) holds no preparation; =all changes every fragment shader and counts. DM_SPV_RELAX_FS_LOOSE and DM_SPV_RELAX_FS_REGS (how
    // those are relaxed) never do
    if (!strncmp(kv, "DM_SPV_RELAX_FS=", 16) && strcmp(kv + 16, "all")) return 0;
    if (!strncmp(kv, "DM_SPV_RELAX_FS_LOOSE=", 22)) return 0;
    if (!strncmp(kv, "DM_SPV_RELAX_FS_REGS=", 21)) return 0;
    for (size_t i = 0; i < sizeof pre / sizeof *pre; i++) if (!strncmp(kv, pre[i], strlen(pre[i]))) return 1;
    return 0;
}
static inline uint64_t prep_env_hash(char *const *env, int *n) {
    uint64_t x = 0; int k = 0;
    for (; env && *env; env++) if (prep_env_counts(*env)) { x ^= prep_fnv_s(PREP_FNV0, *env); k++; }
    if (n) *n = k;
    return x;
}

// The stamp's first line, and reading it back: 1 when it is one
static inline int prep_stamp_fmt(char *o, size_t n, uint64_t chain, long gn, long cn, int complete) {
    return snprintf(o, n, "prep1 %016llx %ld %ld %d\n", (unsigned long long)chain, gn, cn, complete ? 1 : 0);
}
static inline int prep_stamp_parse(const char *t, uint64_t *chain, long *gn, long *cn, int *complete) {
    unsigned long long c; long g, k; int d;
    if (!t || sscanf(t, "prep1 %16llx %ld %ld %d", &c, &g, &k, &d) != 4 || g < 0 || k < 0 || (d != 0 && d != 1)) return 0;
    *chain = c; *gn = g; *cn = k; *complete = d; return 1;
}
static inline int prep_run_fmt(char *o, size_t n, int ends, uint64_t chain) { return snprintf(o, n, "%d %016llx\n", ends, (unsigned long long)chain); }
// The run file read back (have 0: there was none): how many starts in a row ended inside a preparation under this chain. Another chain's ends do not count
static inline int prep_runs(int have, const char *t, uint64_t chain) {
    unsigned long long c; int e;
    if (!have || !t || sscanf(t, "%d %16llx", &e, &c) != 2 || e < 0) return 0;
    return c == chain ? e : 0;
}

// What this start does (mode: DM_VK_PREPARE, 1 when needed and 2 at every start; have: a stamp was read):
//  PREP_ALL      the chain changed (or no stamp, or mode 2): everything, and the compute fill's done list (<cache>.cfill1) started again, as the driver's disk cache it
//                stands for no longer matches the modules;
//  PREP_RESUME   the same chain, but the last preparation did not finish (skipped, stopped for memory): everything again, but the fill's done list kept, so the shaders
//                it holds are not compiled again;
//  PREP_RESTAMP  the same chain, finished, and only the lists' sizes changed: no hold. Play appends to the lists only pipelines it built, so their entries are in the
//                driver's caches already; the stamp is written again with the new sizes;
//  PREP_NONE     the stamp matches: no hold.
enum { PREP_NONE, PREP_RESTAMP, PREP_RESUME, PREP_ALL };
static inline int prep_need(int mode, int have, uint64_t ochain, long ogn, long ocn, int ocomplete, uint64_t chain, long gn, long cn) {
    if (mode <= 0) return PREP_NONE;
    if (mode >= 2 || !have || ochain != chain) return PREP_ALL;
    if (!ocomplete) return PREP_RESUME;
    return ogn != gn || ocn != cn ? PREP_RESTAMP : PREP_NONE;
}
static inline const char *prep_need_name(int need) {
    return need == PREP_ALL ? "everything" : need == PREP_RESUME ? "the rest of an unfinished one" : need == PREP_RESTAMP ? "nothing (the lists grew in play)" : "nothing";
}

// The time left from the rate so far, in ms; -1 while too little is done to tell (under 2 % or 3 s in)
static inline long long prep_eta_ms(long done, long total, long long elapsed_ms) {
    if (total <= 0 || done <= 0 || elapsed_ms < 3000 || done * 50 < total) return done >= total && total > 0 ? 0 : -1;
    if (done >= total) return 0;
    return (long long)((double)elapsed_ms * (double)(total - done) / (double)done);
}
