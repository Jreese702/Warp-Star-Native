// Android front end (NativeActivity, libdmhost.so): the app's window, input, lifecycle and log, around the host's main() (main.c).
//   This library is one game's host, libdmhost_<title ID>.so, started by the loader (loader.c) for the game the launcher picked (java Launcher.java).
//   Game files: <external files>/games/<title ID>/ — code/ (the modules rewritten with DM_TARGET=android: <name>.patched.bin, .fixups.tsv, .gates.tsv ...),
//   RomFS/ or RomFS.img, optionally aoc/, and launcher.txt (the settings screen's choices); switches for every game in <external files>/env.txt (KEY=VALUE per line,
//   as the iPhone's Documents/env.txt). Save data stays in the app's internal storage, a folder per game (saves/<title ID>), and so does the driver's pipeline cache
//   (cache/<title ID>). Without its game (or with DM_FORCE_SELFTEST, the launcher's self test) the host runs the built-in self test (assets/selftest:
//   dm/android/tests/selftest_nso.py, rewritten).
//   Log: the host's stderr goes to logcat (tag DroidPlay; nxnative before 0.5.0) and to <external files>/log.txt.
//   Window: Vulkan, on the NVN replay's device (gfx_vk.c). The window texture the game presented last is drawn scaled to fit (vkb_frame_lock);
//   before the first one, and without a game, a status screen. The device's Vulkan capabilities are written to the log at start.
//   Input: touches are the touchscreen (hle_touch.c); a physical controller is player 1's (buttons by position, Nintendo's layout).
#include "dm.h"
#include "prev_file.h"   // the previous start's log and dumps (android_main)
#include "front.h"
#include "dm_input.h"
#include "nvn_obj.h"
#include <android/bitmap.h>
#include <android/log.h>
#include <android/window.h>   // AWINDOW_FLAG_KEEP_SCREEN_ON
#include <android_native_app_glue.h>
#include <jni.h>
#include <stdatomic.h>
#include <math.h>
#include <sys/stat.h>
#include <time.h>
#include <spawn.h>      // the root shell of DM_MEM_DROPCACHE_MB
#include <poll.h>
#include <dlfcn.h>      // ANativeWindow_setFrameRate (API 30+), looked up
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include "gfx_vk.h"
#include "game_profile.h"   // DM_GAME_PAD_LAYOUT
#include "hle_haptics.h"
#include "app_version.h"

int main(int argc, char **argv);   // main.c
void dm_focus_set(int st);
void dm_audio_suspend(int on);
void dm_gfx_suspend(int on);
extern int g_swkbd_min_chars;   // hle_swkbd.c: this input's minimum length from ShowKeyboardArg; the applet keeps OK disabled until then, and so does the box (front_mac.m)
void guest_clock_freeze_for(int reason, int on);   // hle_os.c

enum { ST_START, ST_SELFTEST, ST_PASS, ST_FAIL, ST_GAME, ST_ENDED, ST_CRASHED, ST_DEMO };
static int g_demo_frames;   // frames the NVN picture check presented (nvn_demo.c)
static _Atomic int g_state = ST_START;
static _Atomic uint64_t g_frames;
static char g_ext[512], g_int[512], g_game[600], g_last[160];   // g_game: <external files>/games/<title ID>
static pthread_mutex_t g_txt_mu = PTHREAD_MUTEX_INITIALIZER;
static struct android_app *g_app;

// ---------- Log: stderr → logcat and log.txt ----------
static void *log_reader(void *p) {
    int fd = (int)(intptr_t)p; char path[600]; snprintf(path, sizeof path, "%s/log.txt", g_ext);
    FILE *f = fopen(path, "w"); char buf[4096]; size_t n = 0;
    for (;;) {
        ssize_t k = read(fd, buf + n, sizeof buf - 1 - n);
        if (k <= 0) break;
        n += (size_t)k; buf[n] = 0;
        char *s = buf, *e;
        while ((e = memchr(s, '\n', buf + n - s))) {
            *e = 0;
            __android_log_write(strstr(s, "[RED]") || strstr(s, "FATAL") || strstr(s, "CRASH") ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "DroidPlay", s);   // the app's name as players see it (adb logcat -s DroidPlay); nxnative before 0.5.0
            if (f) { fputs(s, f); fputc('\n', f); fflush(f); }
            if (strstr(s, "selftest: PASS")) atomic_store(&g_state, ST_PASS);
            else if (strstr(s, "selftest: FAIL")) atomic_store(&g_state, ST_FAIL);
            if (strstr(s, "CRASH") || strstr(s, "FATAL")) atomic_store(&g_state, ST_CRASHED);
            pthread_mutex_lock(&g_txt_mu); snprintf(g_last, sizeof g_last, "%s", s); pthread_mutex_unlock(&g_txt_mu);
            s = e + 1;
        }
        n -= (size_t)(s - buf); memmove(buf, s, n);
        if (n == sizeof buf - 1) n = 0;   // a line longer than the buffer: dropped
    }
    if (f) fclose(f);
    return NULL;
}
static void log_start(void) {
    int pfd[2]; if (pipe(pfd)) return;
    dup2(pfd[1], 2); close(pfd[1]); setvbuf(stderr, NULL, _IOLBF, 0);
    pthread_t th; pthread_create(&th, NULL, log_reader, (void *)(intptr_t)pfd[0]); pthread_detach(th);
}

// ---------- Files ----------
static int exists(const char *p) { struct stat st; return !stat(p, &st); }
static void mkdirs(const char *p) { char b[600]; snprintf(b, sizeof b, "%s", p); for (char *s = b + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(b, 0755); *s = '/'; } mkdir(b, 0755); }
// <external files>/env.txt: KEY=VALUE per line; # comments. Then the game's launcher.txt, the settings screen's choices (java Launcher.java), and its defaults.txt, the
// language and the switches its profile asks for (build_android_from_nsp.py defaults_text), each without overriding what came before
static void env_file(const char *dir, const char *name, int over) {
    char path[700]; snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "r"); if (!f) return;
    // A line of any length (getline): read into 1,024 bytes, Kirby Air Riders' DM_SPV_LOOPCAP line (58,936 bytes, 3,463 shaders) set only its first 59 shaders and the rest of
    // the line, with no '=', was skipped, so the loop caps it lists never applied on Android (11-23). A long value is logged shortened, with its length
    char *line = NULL; size_t cap = 0;
    while (getline(&line, &cap, f) >= 0) {
        line[strcspn(line, "\r\n")] = 0; char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        *eq = 0; if (!over && getenv(line)) continue;
        setenv(line, eq + 1, 1);
        size_t vl = strlen(eq + 1);
        if (vl > 300) LOG("%s: %s=%.120s... (%zu characters)", name, line, eq + 1, vl); else LOG("%s: %s=%s", name, line, eq + 1);
    }
    free(line); fclose(f);
}
static int copy_assets(const char *dir, const char *to) {   // assets/<dir>/* → <to>/
    AAssetDir *d = AAssetManager_openDir(g_app->activity->assetManager, dir); if (!d) return 0;
    mkdirs(to); const char *name; int n = 0;
    while ((name = AAssetDir_getNextFileName(d))) {
        char a[300], o[700]; snprintf(a, sizeof a, "%s/%s", dir, name); snprintf(o, sizeof o, "%s/%s", to, name);
        AAsset *as = AAssetManager_open(g_app->activity->assetManager, a, AASSET_MODE_STREAMING); if (!as) continue;
        FILE *f = fopen(o, "wb"); char buf[65536]; int k;
        while (f && (k = AAsset_read(as, buf, sizeof buf)) > 0) fwrite(buf, 1, (size_t)k, f);
        if (f) fclose(f);
        AAsset_close(as); n++;
    }
    AAssetDir_close(d); return n;
}

// ---------- Sandbox checks (after the self test, with the host's handlers installed): what an app process may refuse that adb's shell allowed ----------
static volatile uint8_t *g_ck_page; static volatile int g_ck_hits, g_ck_write;
static int ck_fault(void *addr, int is_write, void *uc) {   // crash.c fault hook: a write to the read-only test page is let through
    (void)uc;
    if (!g_ck_page || (uint8_t *)addr < g_ck_page || (uint8_t *)addr >= g_ck_page + 4096) return 0;
    g_ck_hits++; g_ck_write = is_write; mprotect((void *)g_ck_page, 4096, PROT_READ | PROT_WRITE); return 1;
}
static int ck_file(const char *p, const char *want) { char b[64] = ""; FILE *f = fopen(p, "r"); if (!f) return 0; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0; return !strcmp(b, want); }
static int ck_write(const char *p, const char *s) { FILE *f = fopen(p, "w"); if (!f) return 0; fputs(s, f); return !fclose(f); }
static void sandbox_checks(void) {
    char why[256] = ""; int ok = 1; LOG("sandbox checks: start");
#define CK(c, msg) do { if (!(c)) { ok = 0; snprintf(why + strlen(why), sizeof why - strlen(why), " %s (errno %d);", msg, errno); } } while (0)
    // 1. a write fault on a read-only page reaches the host's handler (the dirty-page tracker of the NVN layer works this way), past ART's signal chain
    g_ck_page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CK(g_ck_page != MAP_FAILED, "mmap");
    if (g_ck_page != MAP_FAILED) {
        dm_fault_hook_register(ck_fault);
        mprotect((void *)g_ck_page, 4096, PROT_READ);
        g_ck_page[100] = 42;
        CK(g_ck_hits == 1 && g_ck_write && g_ck_page[100] == 42, "write fault hook");
    }
    LOG("sandbox checks: write fault hook done (%d)", ok);
    // 2. the save transaction of hle_fs.c in the app's internal storage: a tree copy with its extended attributes, an atomic swap of two directories
    char a[600], b[600], f[700];
    snprintf(a, sizeof a, "%s/sbx_a", g_int); snprintf(b, sizeof b, "%s/sbx_b", g_int);
    snprintf(f, sizeof f, "rm -rf '%s' '%s'", a, b); system(f);
    CK(!mkdir(a, 0755), "mkdir");
    snprintf(f, sizeof f, "%s/f.txt", a); CK(ck_write(f, "one"), "write");
    CK(!setxattr(f, "org.d2rmobile.guest-name", "Name", 4, 0, XATTR_NOFOLLOW), "setxattr");
    CK(!clonefile(a, b, 0), "tree copy");
    snprintf(f, sizeof f, "%s/f.txt", b); char v[16] = ""; ssize_t k = getxattr(f, "org.d2rmobile.guest-name", v, sizeof v - 1, 0, XATTR_NOFOLLOW);
    CK(ck_file(f, "one") && k == 4 && !memcmp(v, "Name", 4), "copy content and xattr");
    CK(ck_write(f, "two"), "write copy");
    CK(!renamex_np(b, a, RENAME_SWAP), "renameat2 RENAME_EXCHANGE");
    snprintf(f, sizeof f, "%s/f.txt", a); CK(ck_file(f, "two"), "swapped content");
    snprintf(f, sizeof f, "rm -rf '%s' '%s'", a, b); system(f);
    LOG("sandbox checks: save transaction done (%d)", ok);
    // 3. a read of unmapped memory fails instead of faulting (crash reports, probes)
    uint64_t w; vm_size_t got = 0; CK(vm_read_overwrite(mach_task_self(), 8, 8, (vm_address_t)&w, &got) != KERN_SUCCESS, "unmapped read");
#undef CK
    if (ok) LOG("sandbox checks: PASS (write fault hook, save tree copy + xattr + atomic swap, unmapped read)");
    else { LOG("[RED] sandbox checks: FAIL:%s", why); atomic_store(&g_state, ST_FAIL); }
}

// ---------- The guest ----------
static int g_argc; static char *g_argv[8];
// Memory watchdog on a host thread of its own, every 2 s of real time: the process's resident size (/proc/self/statm) against DM_MEM_CAP_GB, and the system's
// available memory (/proc/meminfo MemAvailable) against DM_MEM_FLOOR_MB (default 800; 0 = off). A phone's GPU memory is not in the resident size: Kirby Air Riders
// on an AYN Thor (15.6 GB) left 381 MB available with 8 GB resident and 5.1 GB of Vulkan memory, and an earlier run froze the whole phone. The checks ran on the
// game's present thread first (hle_nvn.c), where stdio from a guest thread corrupted the guest (SIGSEGV at main+0xc624d8 as a movie started, every run); here
// they run on a thread the guest never enters. Exits 86 (cap) or 87 (floor) after a log line
// Memory stall trace (DM_MEM_TRACE=0: off), on the watchdog's thread every 2 s: what the system's memory did, for the AYN Thor's start-up kill storms. There lmkd
// (Qualcomm nstrat) killed 68-420 background processes (the launchers, CocoonShell) in some of Kirby Air Riders' starts and none in others, with the same settings
// and as much file cache; filling the cache did not bring a storm back. The suspect is stalls: direct reclaim and compaction (the GPU wants contiguous blocks after
// hours of use fragment memory), which lmkd reads as the device not responding. Logs a line every 10 s for the first DM_MEM_TRACE_SECS (default 180), and after
// that any 2 s with a stall: a memory pressure "full" stall of 100 ms or more, a compaction stall, or direct reclaim. Each line: free and cached memory, the Normal
// zone's free blocks by order (/proc/buddyinfo: order 0 = 4 KB ... 10 = 4 MB), and the 2 s counts. A file the app may not read is named once and left out.
static int mt_read(const char *path, char *buf, size_t n) { FILE *f = fopen(path, "r"); if (!f) return 0; size_t k = fread(buf, 1, n - 1, f); fclose(f); buf[k] = 0; return 1; }
static unsigned long long mt_field(const char *buf, const char *name) {   // "name value" lines (vmstat); sums every line starting with name (allocstall_dma, _normal, ...)
    unsigned long long s = 0; size_t nl = strlen(name);
    for (const char *p = buf; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (!strncmp(p, name, nl)) { const char *v = strchr(p, ' '); if (v) s += strtoull(v + 1, NULL, 10); }
    return s;
}
static void mem_trace(long secs) {
    static int on = -1, warned, lines; static long trace_secs = 180; static int have; static unsigned long long p_cst, p_cfail, p_ast, p_scan, p_full,
        p_swin, p_swout, p_rf, p_maj, p_iofull, p_own;
    if (on < 0) { const char *e = getenv("DM_MEM_TRACE"); on = e ? atoi(e) != 0 : 1; e = getenv("DM_MEM_TRACE_SECS"); if (e) trace_secs = atol(e);
        if (on) LOG("[mem] stall trace: a line every 10 s for the first %ld s, then each 2 s with a stall (DM_MEM_TRACE=0: off)", trace_secs); }
    if (!on) return;
    static char vm[16384], mi[4096], bi[1024], ps[512]; int hv = mt_read("/proc/vmstat", vm, sizeof vm), hm = mt_read("/proc/meminfo", mi, sizeof mi),
        hb = mt_read("/proc/buddyinfo", bi, sizeof bi), hp = mt_read("/proc/pressure/memory", ps, sizeof ps);
    if (!warned++ && !(hv && hb && hp)) LOG("[mem] stall trace: not readable here:%s%s%s", hv ? "" : " /proc/vmstat", hb ? "" : " /proc/buddyinfo", hp ? "" : " /proc/pressure/memory");
    unsigned long long cst = hv ? mt_field(vm, "compact_stall") : 0, cfail = hv ? mt_field(vm, "compact_fail") : 0, ast = hv ? mt_field(vm, "allocstall") : 0,
        scan = hv ? mt_field(vm, "pgscan_direct") : 0, full = 0;
    if (hp) { const char *f = strstr(ps, "full"); const char *t = f ? strstr(f, "total=") : NULL; if (t) full = strtoull(t + 6, NULL, 10); }   // microseconds
    // swap traffic (zram on the Thor), refaults of evicted pages, major faults (system-wide and this process's own), the I/O "full" stall: a memory stall with no
    // direct reclaim and no compaction (the soak's 124 ms at t=76 s) is a swap-in or a refault waiting on a read
    unsigned long long swin = hv ? mt_field(vm, "pswpin") : 0, swout = hv ? mt_field(vm, "pswpout") : 0, rf = hv ? mt_field(vm, "workingset_refault") : 0,
        maj = hv ? mt_field(vm, "pgmajfault") : 0, iofull = 0, own = 0;
    { static char io[512]; if (mt_read("/proc/pressure/io", io, sizeof io)) { const char *f = strstr(io, "full"); const char *t = f ? strstr(f, "total=") : NULL; if (t) iofull = strtoull(t + 6, NULL, 10); } }
    { static char st[1024]; if (mt_read("/proc/self/stat", st, sizeof st)) { const char *c = strrchr(st, ')'); int fld = 2;   // field 12: majflt
        for (; c && *c && fld < 12; c++) if (*c == ' ') fld++;
        if (c && fld == 12) own = strtoull(c, NULL, 10); } }
    unsigned long long dcst = cst - p_cst, dcfail = cfail - p_cfail, dast = ast - p_ast, dscan = scan - p_scan, dfull = full - p_full,
        dswin = swin - p_swin, dswout = swout - p_swout, drf = rf - p_rf, dmaj = maj - p_maj, dio = iofull - p_iofull, down = own - p_own;
    p_cst = cst; p_cfail = cfail; p_ast = ast; p_scan = scan; p_full = full; p_swin = swin; p_swout = swout; p_rf = rf; p_maj = maj; p_iofull = iofull; p_own = own;
    if (!have) { have = 1; return; }   // the first sample only sets the counts
    int periodic = secs <= trace_secs && secs % 10 < 2, stall = dfull >= 100000 || dcst || dast;
    if (!periodic && !(stall && lines < 400)) return;
    lines++;
    unsigned long long freek = 0, cachedk = 0, availk = 0; const char *q;
    if (hm) { if ((q = strstr(mi, "MemFree:"))) freek = strtoull(q + 8, NULL, 10); if ((q = strstr(mi, "\nCached:"))) cachedk = strtoull(q + 8, NULL, 10);
              if ((q = strstr(mi, "MemAvailable:"))) availk = strtoull(q + 13, NULL, 10); }
    char orders[160] = "?"; if (hb && (q = strstr(bi, "Normal"))) { q += 6; while (*q == ' ') q++; size_t k = strcspn(q, "\n"); if (k >= sizeof orders) k = sizeof orders - 1; memcpy(orders, q, k); orders[k] = 0; }
    unsigned long long vmswap = 0; { static char ss[4096]; if (mt_read("/proc/self/status", ss, sizeof ss) && (q = strstr(ss, "VmSwap:"))) vmswap = strtoull(q + 7, NULL, 10); }
    LOG("[mem] t=%lds%s free %llu MB, cached %llu MB, available %llu MB; Normal free blocks by order: %s; in 2 s: full stall %llu ms, compaction stalls %llu (failed %llu), direct reclaim stalls %llu, pages scanned directly %llu"
        "; swapped in %llu MB, out %llu MB, refaults %llu, major faults %llu (ours %llu), I/O full stall %llu ms; ours in swap %llu MB",
        secs, stall ? " STALL" : "", freek >> 10, cachedk >> 10, availk >> 10, orders, dfull / 1000, dcst, dcfail, dast, dscan,
        dswin * 4 >> 10, dswout * 4 >> 10, drf, dmaj, down, dio / 1000, vmswap >> 10);
}
// Root cache clearing, DM_MEM_DROPCACHE_MB=<MB> (env.txt; 0, the default: off): when the system's free memory (MemFree) is under that many MB and over 512 MB is
// file cache, the clean file cache is dropped (echo 1 > /proc/sys/vm/drop_caches) through a root shell kept open for the run: at most once a second.
// Why: the AYN Thor's lmkd (Qualcomm nstrat) kills when a memory stall of 70 ms or more meets free memory under about 805 MB (4 x the Normal zone's high
// watermark and protection), cache not counted; the cache refills free memory to 200-400 MB in a load, so a stall at random in a start or a race's load killed
// 10-420 background processes (the soak of 12-09). Dropping the cache whenever free memory is under 1.5 GB held it at 2.2-2.9 GB, with no kills.
// Needs root for this app (Magisk asks once); refused or no su: one log line, and the switch stays off for the run. A socket, not a pipe: a dead shell gives
// EPIPE on send (MSG_NOSIGNAL), not a SIGPIPE that would end the app
static int g_dc_fd = -1, g_dc_state;   // state 0 untried, 1 open, -1 refused
static pid_t g_dc_pid;
static int dc_open(void) {
    int sv[2]; if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) return 0;
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, sv[1], 0); posix_spawn_file_actions_adddup2(&fa, sv[1], 1);
    char *argv[] = {"su", "-c", "echo ok; while read l; do case $l in k) am kill-all >/dev/null 2>&1;; *) echo 1 > /proc/sys/vm/drop_caches;; esac; echo d; done", NULL};
    extern char **environ;
    int r = posix_spawnp(&g_dc_pid, "su", &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa); close(sv[1]);
    if (r) { close(sv[0]); LOG("[mem] root cache clearing: su did not start (error %d), off for this run", r); return 0; }
    struct pollfd pf = {sv[0], POLLIN, 0}; char b[16] = "";
    if (poll(&pf, 1, 30000) == 1 && recv(sv[0], b, sizeof b - 1, 0) >= 2 && !strncmp(b, "ok", 2)) { g_dc_fd = sv[0]; LOG("[mem] root cache clearing: root shell open"); return 1; }
    close(sv[0]); kill(g_dc_pid, SIGKILL); waitpid(g_dc_pid, NULL, WNOHANG);
    LOG("[mem] root cache clearing: no root for this app (refused, or no answer in 30 s), off for this run");
    return 0;
}
// Near the floor (available memory under floor + 600 MB) the cache is left alone: dropping it there kept free memory over lmkd's line, so lmkd killed nothing while
// background apps filled memory, and the floor ended the game (soak4 of 12-10: every start with clearing exited at 1500 frames, 443-760 MB available). Instead,
// under floor + 300 MB, the root shell asks Android to stop cached background apps (am kill-all: only processes it may kill anyway), at most every 10 s, and
// free memory falls to lmkd's line as it would with the switch off
static void dc_killall(unsigned long long availk) {
    static struct timespec last; static long n; struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    if (g_dc_state != 1 || (last.tv_sec && now.tv_sec - last.tv_sec < 10)) return;
    last = now;
    char b[16]; struct pollfd pf = {g_dc_fd, POLLIN, 0};
    if (send(g_dc_fd, "k\n", 2, MSG_NOSIGNAL) != 2 || poll(&pf, 1, 15000) != 1 || recv(g_dc_fd, b, sizeof b, 0) <= 0) {
        LOG("[mem] root cache clearing: the root shell stopped answering, off for this run"); close(g_dc_fd); g_dc_fd = -1; g_dc_state = -1; return; }
    static char mi[4096]; const char *q; unsigned long long after = 0;
    if (mt_read("/proc/meminfo", mi, sizeof mi) && (q = strstr(mi, "MemAvailable:"))) after = strtoull(q + 13, NULL, 10);
    if (++n <= 20 || n % 20 == 0) LOG("[mem] near the floor: stopped cached background apps #%ld: available %llu -> %llu MB", n, availk >> 10, after >> 10);
}
static void mem_dropcache(long dc_mb, long floor_mb) {
    static char mi[4096]; static long n; const char *q;
    if (g_dc_state < 0 || !mt_read("/proc/meminfo", mi, sizeof mi)) return;
    unsigned long long freek = 0, cachedk = 0, availk = 0;
    if ((q = strstr(mi, "MemFree:"))) freek = strtoull(q + 8, NULL, 10);
    if ((q = strstr(mi, "\nCached:"))) cachedk = strtoull(q + 8, NULL, 10);
    if ((q = strstr(mi, "MemAvailable:"))) availk = strtoull(q + 13, NULL, 10);
    if (floor_mb > 0 && availk && availk >> 10 < (unsigned long long)floor_mb + 600) { if (availk >> 10 < (unsigned long long)floor_mb + 300) dc_killall(availk); return; }
    if (freek >> 10 >= (unsigned long long)dc_mb || cachedk >> 10 < 512) return;
    if (!g_dc_state) g_dc_state = dc_open() ? 1 : -1;
    if (g_dc_state < 0) return;
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    char b[16]; struct pollfd pf = {g_dc_fd, POLLIN, 0};
    if (send(g_dc_fd, "1\n", 2, MSG_NOSIGNAL) != 2 || poll(&pf, 1, 5000) != 1 || recv(g_dc_fd, b, sizeof b, 0) <= 0) {
        LOG("[mem] root cache clearing: the root shell stopped answering, off for this run"); close(g_dc_fd); g_dc_fd = -1; g_dc_state = -1; return; }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    unsigned long long after = 0; if (mt_read("/proc/meminfo", mi, sizeof mi) && (q = strstr(mi, "MemFree:"))) after = strtoull(q + 8, NULL, 10);
    if (++n <= 20 || n % 20 == 0) LOG("[mem] root cache clearing #%ld: free %llu -> %llu MB (cache was %llu MB), %ld ms", n, freek >> 10, after >> 10, cachedk >> 10,
                                      (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000));
}
void dm_alias_held_tick(void);   // hle_svc.c
static void *mem_watchdog(void *p) {
    (void)p;
    const char *dce = getenv("DM_MEM_DROPCACHE_MB"); long dc_mb = dce ? atol(dce) : 0;
    const char *e = getenv("DM_MEM_FLOOR_MB"); long floor_mb = e ? atol(e) : 800;
    if (dc_mb > 0) LOG("[mem] root cache clearing: on, when free memory is under %ld MB (DM_MEM_DROPCACHE_MB); off near the floor", dc_mb);
    e = getenv("DM_MEM_CAP_GB"); long cap_gb = e ? atol(e) : 0;
    if (floor_mb > 0 || cap_gb > 0) LOG("[mem] watchdog: system floor %ld MB, resident cap %ld GB (0 = off), checked every 2 s on its own thread", floor_mb, cap_gb);
    long pg = sysconf(_SC_PAGESIZE); long secs = 0;
    for (;;) {
        sleep(1); dm_alias_held_tick(); if (dc_mb > 0) mem_dropcache(dc_mb, floor_mb);   // held alias pages and cache clearing every second, the rest every 2 s
        sleep(1); dm_alias_held_tick(); if (dc_mb > 0) mem_dropcache(dc_mb, floor_mb);
        secs += 2;
        mem_trace(secs);
        if (floor_mb <= 0 && cap_gb <= 0) continue;
        unsigned long long avail_kb = 0, rss_mb = 0; char ln[160];
        FILE *f = fopen("/proc/meminfo", "r");
        if (f) { while (fgets(ln, sizeof ln, f)) if (sscanf(ln, "MemAvailable: %llu kB", &avail_kb) == 1) break; fclose(f); }
        f = fopen("/proc/self/statm", "r");
        if (f) { unsigned long long vs = 0, rs = 0; if (fscanf(f, "%llu %llu", &vs, &rs) == 2) rss_mb = rs * (unsigned long long)pg >> 20; fclose(f); }
        if (cap_gb > 0 && rss_mb > (unsigned long long)cap_gb * 1024) { LOG("[RED] memory watchdog: resident %llu MB over the limit of %ld GB, exiting", rss_mb, cap_gb); _exit(86); }
        if (floor_mb > 0 && avail_kb && avail_kb / 1024 < (unsigned long long)floor_mb) { LOG("[RED] memory watchdog: the system has %llu MB available, under the floor of %ld MB (resident %llu MB), exiting", avail_kb / 1024, floor_mb, rss_mb); _exit(87); }
    }
    return NULL;
}

static void *guest_thread(void *p) {
    (void)p;
    int rc = main(g_argc, g_argv);
    LOG("host main returned %d", rc);
    // the self test's verdict is read off the log by log_reader, on its own thread: wait for it to have seen the line (up to 2 s)
    for (int i = 0; i < 200 && atomic_load(&g_state) == ST_SELFTEST; i++) usleep(10000);
    if (atomic_load(&g_state) == ST_PASS) sandbox_checks();
    if (atomic_load(&g_state) == ST_PASS) {   // the picture path: NVN calls → the Vulkan replay → this window (about 10 s)
        int nvn_demo_run(int frames);
        char d[600]; snprintf(d, sizeof d, "%s/demo", g_int);   // the synthetic shaders and their translation (tests/synth_shaders.py, tools/spv_android.py)
        if (copy_assets("demo", d)) setenv("DM_SPV_DIR", d, 0);
        atomic_store(&g_state, ST_DEMO); g_demo_frames = nvn_demo_run(600);
        atomic_store(&g_state, g_demo_frames == 600 ? ST_PASS : ST_FAIL);
        vkb_pipeline_cache_save();   // the demo's pipelines: the next start loads them
        const char *rt = getenv("DM_RUMBLE_TEST");   // env.txt: a game's vibration, as hle_hid.c sends it: both motors at 0.8 for half a second, then off
        if (rt && atoi(rt)) {
            dm_vibration_update u[2] = {{0, 0, {0.8f, 160, 0.8f, 320}}, {0, 1, {0.8f, 160, 0.8f, 320}}}; dm_haptics_send(u, 2); LOG("rumble check: on");
            usleep(500000); u[0].value = u[1].value = (dm_vibration){0, 160, 0, 320}; dm_haptics_send(u, 2); LOG("rumble check: off");
        }
        const char *tt = getenv("DM_TEXT_TEST");   // env.txt: the software keyboard's box, as a game's swkbd call shows it (hle_swkbd.c), once after the demo
        if (tt && atoi(tt)) {   // with a minimum of 2 characters, as a game's ShowKeyboardArg sets one; 2 types "Zelda" and a character outside the BMP, 9 bytes of UTF-8
            char out[64] = ""; g_swkbd_min_chars = 2; int r = front_text_input("Name", "Check of the text box", "Type a name", "Link", 10, out, sizeof out); g_swkbd_min_chars = -1;
            LOG("text box check: result %d, text \"%s\" (%d bytes)", r, out, (int)strlen(out));
        }
    }
    int st = atomic_load(&g_state); if (st == ST_GAME || st == ST_SELFTEST) atomic_store(&g_state, ST_ENDED);
    return NULL;
}
// The guest's main thread is the thread main() runs on: it returns into bionic afterwards, so x18 goes back to bionic's value (dm.h dm_slots_x18_restore)
void front_run(void (*guest)(void)) { guest(); dm_slots_x18_restore(); }
static void start_host(void) {
    char code[700], buf[700];
    snprintf(code, sizeof code, "%s/code", g_game);
    // a folder per game: saves/<id> (hle_fs.c makes <DM_SAVE>_device beside it for a device save), the driver's pipeline cache in cache/<id>. Saves of the one-game
    // installs (internal files/save) are copied into saves/<id> by the launcher before the game first starts there (Launcher.java migrate); the old folder stays
    snprintf(buf, sizeof buf, "%s/saves", g_int); mkdirs(buf);
    snprintf(buf, sizeof buf, "%s/saves/%s", g_int, DM_GAME_ID); setenv("DM_SAVE", buf, 0);
    snprintf(buf, sizeof buf, "%s/temp", g_int); mkdirs(buf); setenv("DM_TEMP", buf, 0);
    snprintf(buf, sizeof buf, "%s/cache/%s", g_int, DM_GAME_ID); mkdirs(buf);
    snprintf(buf, sizeof buf, "%s/cache/%s/pipeline.cache", g_int, DM_GAME_ID); setenv("DM_PIPELINE_CACHE", buf, 0);   // gfx_vk_draw.inc
    setenv("DM_AUDIO", "1", 0);
    setenv("DM_OPMODE", "0", 0);   // a phone is a handheld: games draw at the panel's 720p, not the TV's 1080p (the Adreno 619 cannot keep docked passes at 60 fps); env.txt DM_OPMODE=1 overrides
    // gfx_vk_draw.inc dump_write; made at every start: the request files beside it (shot_now, dump_now, threads_now, vk_mid) are looked up as <DM_DUMP_DIR>/../<name>,
    // which does not resolve while the folder is missing, so on a fresh install none of them was ever seen
    snprintf(buf, sizeof buf, "%s/dump", g_ext); setenv("DM_DUMP_DIR", buf, 0); mkdirs(buf);
    snprintf(buf, sizeof buf, "%s/main.fixups.tsv", code);
    if (exists(buf) && !getenv("DM_FORCE_SELFTEST")) {
        setenv("DM_ROOT", g_game, 0);
        // An image somewhere else, which env.txt, launcher.txt or defaults.txt names (build_android_from_nsp.py --romfs-dir: an SD card's folder), wins over the game folder's.
        // Said here in the player's words: the host's mount only finds no game files
        const char *rf = getenv("DM_ROMFS");
        if (rf && *rf && strncmp(rf, "fd:", 3) && access(rf, R_OK))
            LOG("[RED] the game's RomFS %s (DM_ROMFS) %s: copy the game's RomFS.img there, or install the game again without --romfs-dir", rf, errno == EACCES
                ? "can't be read by the app: Android 11 and later let it read only its own folders, Android/data/<its package> on the phone or its SD card"
                : "is missing (the SD card taken out, or the image not copied yet)");
        snprintf(buf, sizeof buf, "%s/RomFS", g_game);   // a RomFS folder, or the packing script's RomFS image (hle_fs.c reads one as it is)
        if (!exists(buf)) snprintf(buf, sizeof buf, "%s/RomFS.img", g_game);
        if (exists(buf)) setenv("DM_ROMFS", buf, 0);
        snprintf(buf, sizeof buf, "%s/aoc", g_game); if (exists(buf)) setenv("DM_AOC_DIR", buf, 0);
        snprintf(buf, sizeof buf, "%s/spv", g_game); setenv("DM_SPV_DIR", buf, 0);   // the game's shaders translated for Vulkan (gfx_vk_draw.inc)
        // Shaders the game compiles at run time with its own GLSLC are saved there (hle_glslc.c: only new ones, and only a game that calls glslcCompile writes any); the packing
        // script pulls the new ones on its next build or install and translates them (build_android_from_nsp.py pull_captures). env.txt can point it elsewhere
        snprintf(buf, sizeof buf, "%s/glslc_capture", g_game); setenv("DM_GLSLC_CAPTURE", buf, 0);
        // Shared fonts (hle_sdk16.c): the packing script's nintendo_ext.ttf (the button icons) and standard.ttf (a hinted TrueType font). The system's Roboto only stands
        // in for a game packed without a standard.ttf: it has no TrueType hinting, and Super Smash Bros. Ultimate crashes at boot on an unhinted font
        snprintf(buf, sizeof buf, "%s/font", g_game); if (exists(buf)) setenv("DM_FONT_DIR", buf, 0);
        snprintf(buf, sizeof buf, "%s/font/standard.ttf", g_game);
        if (!exists(buf) && exists("/system/fonts/Roboto-Regular.ttf")) setenv("DM_SHARED_FONT", "/system/fonts/Roboto-Regular.ttf", 0);
        g_argv[0] = "dmhost"; g_argv[1] = strdup(code); g_argc = 2;
        atomic_store(&g_state, ST_GAME); LOG("game in %s", code);
    } else {
        { struct stat st; snprintf(buf, sizeof buf, "%s/main.fixups.tsv", code);   // a game copied there that the app may not read (folders adb made without access for it: Android 15)
          if (stat(buf, &st) && errno == EACCES) LOG("[RED] the game in %s cannot be read by the app (permission denied): run the packing script again, or chmod its folders 0777 from adb shell", code); }
        snprintf(buf, sizeof buf, "%s/selftest", g_int);
        if (!copy_assets("selftest", buf)) { LOG("[RED] no game in %s and no self test in the app's assets", code); atomic_store(&g_state, ST_FAIL); return; }
        setenv("DM_DBG", "1", 1);
        g_argv[0] = "dmhost"; g_argv[1] = strdup(buf); g_argv[2] = "main"; g_argc = 3;
        atomic_store(&g_state, ST_SELFTEST); LOG("no game in %s: running the self test", code);
    }
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 8 << 20);
    pthread_t th; if (pthread_create(&th, &a, guest_thread, NULL)) { LOG("[RED] cannot start the guest thread"); atomic_store(&g_state, ST_FAIL); return; }
    pthread_detach(th);
    { pthread_t wd; if (!pthread_create(&wd, NULL, mem_watchdog, NULL)) pthread_detach(wd); }
}

// ---------- Front end interface (front.h) ----------
void *front_metal_layer(void) { return NULL; }
int front_has_window(void) { return 1; }
int front_screen_max_fps(void) { return 0; }
int front_ctrl_support(int min, int max) { (void)min; (void)max; return -1; }   // no controller prompt yet: the applet closes as the player would (hle_hid.c ctrl_support)
void front_screen_match(int fps) { (void)fps; }
void front_progress(const char *title, long done, long total) { if (title) LOG("progress: %s %ld / %ld", title, done, total); }
static jclass g_gp;   // org.nxnative.android.Gamepad (java/), from the activity's class loader
// The software keyboard (hle_swkbd.c): Gamepad.ask shows an input box on the UI thread and the guest thread that asked waits for it.
// The Java call runs on a host thread of its own, never on the guest's thread: attaching a thread to the VM makes ART protect the page above bionic's guard page at the
// bottom of its stack (its implicit stack-overflow check), and it stays protected after the detach. The guest's main thread runs on its host thread's stack, which
// QueryMemory reported to the SDK at start as that thread's stack (dm_android_stack_info), so Unity's conservative GC, which scans the whole range, faulted on the page
// at its next collection (Brilliant Diamond 17 s after name entry: main+0x2944c0 under GC mark, the first page of the main thread's stack). No guest thread may attach.
// Text crosses as UTF-8 in byte arrays, both ways: JNI's own strings (NewStringUTF, GetStringUTFChars) are modified UTF-8, where a character outside the BMP (an emoji) is
// two 3-byte surrogates. The guest's 4-byte sequence is not valid input to NewStringUTF, and the surrogate bytes coming back are not UTF-8 to hle_swkbd.c.
typedef struct { const char *title, *sub, *guide, *initial; int max_chars, min_chars, out_cap, ok; char *out; } text_req;
static jbyteArray text_bytes(JNIEnv *e, const char *s) {
    jsize n = s ? (jsize)strlen(s) : 0; jbyteArray a = (*e)->NewByteArray(e, n);
    if (a && n) (*e)->SetByteArrayRegion(e, a, 0, n, (const jbyte *)s);
    return a;
}
static void *text_input_thread(void *p) {
    text_req *q = p; JavaVM *vm = g_app->activity->vm; JNIEnv *e;
    if ((*vm)->AttachCurrentThread(vm, &e, NULL)) return NULL;
    jmethodID m = (*e)->GetStaticMethodID(e, g_gp, "ask", "(Landroid/app/Activity;[B[B[B[BII)[B");
    jbyteArray jt = text_bytes(e, q->title), js = text_bytes(e, q->sub), jg = text_bytes(e, q->guide), ji = text_bytes(e, q->initial);
    jbyteArray r = m ? (*e)->CallStaticObjectMethod(e, g_gp, m, g_app->activity->clazz, jt, js, jg, ji, (jint)q->max_chars, (jint)q->min_chars) : NULL;
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); r = NULL; }
    q->ok = r != NULL;
    if (q->ok) {   // a text longer than the caller's buffer ends at a whole character
        jsize n = (*e)->GetArrayLength(e, r); jbyte *b = (*e)->GetByteArrayElements(e, r, NULL);
        if (!b) n = 0;
        if (n > q->out_cap - 1) { n = q->out_cap - 1; while (n > 0 && (b[n] & 0xC0) == 0x80) n--; }
        if (n) memcpy(q->out, b, (size_t)n);
        q->out[n] = 0;
        if (b) (*e)->ReleaseByteArrayElements(e, r, b, JNI_ABORT);
    }
    (*vm)->DetachCurrentThread(vm);
    return NULL;
}
int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap) {
    if (!g_gp || out_cap <= 0) return -1;
    text_req q = {title, sub, guide, initial, max_chars, g_swkbd_min_chars > 0 ? g_swkbd_min_chars : 0, out_cap, -1, out}; pthread_t th;
    // The game's thread waits here, so no vibration update comes while the box is up, and haptics_android.c would keep renewing the last level
    // (droidplay-core#449: Cult of the Lamb's naming rumble lasted as long as the box). On the Switch the keyboard applet takes the controllers, and their vibration stops
    dm_haptics_suspend(DM_HAPTICS_DIALOG, 1);
    if (pthread_create(&th, NULL, text_input_thread, &q)) { dm_haptics_suspend(DM_HAPTICS_DIALOG, 0); return -1; }
    pthread_join(th, NULL);
    dm_haptics_suspend(DM_HAPTICS_DIALOG, 0);
    if (q.ok < 0) return -1;
    LOG("software keyboard: %s", q.ok ? "confirmed" : "cancelled");
    return q.ok;
}
void front_android_present(const tex_t *t, const int crop[4]) { (void)t; (void)crop; atomic_fetch_add(&g_frames, 1); }

// ---------- Vulkan ----------
static VkInstance g_inst; static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf;
static VkSurfaceKHR g_surf; static VkSwapchainKHR g_sc; static VkImage g_img[8]; static uint32_t g_nimg; static VkFormat g_fmt; static VkExtent2D g_ext2;
static int g_sc_srgb, g_sc_has_srgb;   // the swapchain made in R8G8B8A8_SRGB; the surface lists it (sc_encoding)
static VkCommandPool g_cpool; static VkCommandBuffer g_cb; static VkBuffer g_stg; static VkDeviceMemory g_stgm; static void *g_stgp; static VkDeviceSize g_stg_sz;
static VkFence g_fence; static VkSemaphore g_acq, g_done;
static char g_vk_why[160];   // the call that failed last, for the fallback's line (vk_window_first)
// ---------- DM_PRESENT_CPU=1 (env.txt): the picture reaches the window through the CPU, not a Vulkan swapchain ----------
// Kirby Air Riders on a Retroid Pocket Duo (Adreno 722) with TurnipZ 0.5.0: the swapchain's buffers came up as noise, dark vertical stripes, and with TU_DEBUG=noubwc as
// 64-pixel tiled colour streaks; the system's Qualcomm driver drew the same frames right. The driver lays out the window's gralloc buffers otherwise than the display
// reads them (its log: "Failed to get u_gralloc_buffer_basic_info"). Here no Vulkan surface is made on the window at all: the frame is blitted, as before, into one of
// three images of the replay's own (g_img, the "swapchain"), copied into a host-cached buffer (g_rb), and written row by row into a buffer the window gives the CPU
// (ANativeWindow_lock, RGBX_8888: a layout the CPU and the display agree on), then posted (ANativeWindow_unlockAndPost, which also paces it). It costs a copy of the
// frame on the GPU and one on the CPU (1920x1080: 8 MB each) and a wait for the GPU each frame. Frame generation and VK_GOOGLE_display_timing are off with it.
static int g_cpu = -1; static ANativeWindow *g_cwin; static VkDeviceMemory g_cimgm[3]; static uint32_t g_cnext;
static VkBuffer g_rb; static VkDeviceMemory g_rbm; static void *g_rbp; static int g_rb_coh; static VkCommandBuffer g_cb2; static VkFence g_f2; static int g_cpu_pending;
static int cpu_on(void) { if (g_cpu < 0) { const char *e = getenv("DM_PRESENT_CPU"); g_cpu = e && *e == '1'; if (g_cpu) LOG("[front] DM_PRESENT_CPU=1: the picture goes to the window through the CPU (ANativeWindow_lock), no Vulkan swapchain"); } return g_cpu; }
static int vk_bad(const char *call, VkResult r) {
    LOG("[RED] Vulkan: %s = %d", call, r);
    snprintf(g_vk_why, sizeof g_vk_why, "%.*s: %s", (int)strcspn(call, "("), call, vk_result_str(r));
    return 0;
}
#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) return vk_bad(#x, r_); } while (0)

static int has_ext(const VkExtensionProperties *e, uint32_t n, const char *name) { for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) return 1; return 0; }
// What the NVN replay will need from this GPU (BC textures, bindless descriptor pools, geometry and transform feedback, border colors)
static void vk_probe(void) {
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(g_pd, &pr);
    VkPhysicalDeviceDescriptorIndexingFeatures di = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &di};
    vkGetPhysicalDeviceFeatures2(g_pd, &f2);
    VkPhysicalDeviceFeatures *f = &f2.features;
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(g_pd, NULL, &ne, NULL);
    VkExtensionProperties *e = calloc(ne ? ne : 1, sizeof *e); vkEnumerateDeviceExtensionProperties(g_pd, NULL, &ne, e);
    LOG("vulkan: %s, API %u.%u.%u, driver %#x, vendor %#x device %#x", pr.deviceName, VK_API_VERSION_MAJOR(pr.apiVersion), VK_API_VERSION_MINOR(pr.apiVersion),
        VK_API_VERSION_PATCH(pr.apiVersion), pr.driverVersion, pr.vendorID, pr.deviceID);
    LOG("vulkan textures: BC %d, ETC2 %d, ASTC LDR %d; geometry shader %d, tessellation %d, storage image write without format %d, fragment stores %d, independent blend %d, depth clamp %d, logic op %d, multi viewport %d, wide lines %d",
        f->textureCompressionBC, f->textureCompressionETC2, f->textureCompressionASTC_LDR, f->geometryShader, f->tessellationShader, f->shaderStorageImageWriteWithoutFormat,
        f->fragmentStoresAndAtomics, f->independentBlend, f->depthClamp, f->logicOp, f->multiViewport, f->wideLines);
    LOG("vulkan descriptor indexing: runtime arrays %d, partially bound %d, update after bind sampled images %d, nonuniform sampled image indexing %d, variable count %d",
        di.runtimeDescriptorArray, di.descriptorBindingPartiallyBound, di.descriptorBindingSampledImageUpdateAfterBind, di.shaderSampledImageArrayNonUniformIndexing, di.descriptorBindingVariableDescriptorCount);
    LOG("vulkan limits: per stage samplers %u, sampled images %u, storage buffers %u, uniform buffers %u; max image 2D %u, push constants %u, compute shared memory %u",
        pr.limits.maxPerStageDescriptorSamplers, pr.limits.maxPerStageDescriptorSampledImages, pr.limits.maxPerStageDescriptorStorageBuffers, pr.limits.maxPerStageDescriptorUniformBuffers,
        pr.limits.maxImageDimension2D, pr.limits.maxPushConstantsSize, pr.limits.maxComputeSharedMemorySize);
    static const char *want[] = {"VK_EXT_custom_border_color", "VK_EXT_transform_feedback", "VK_EXT_descriptor_indexing", "VK_KHR_dynamic_rendering", "VK_EXT_extended_dynamic_state",
                                 "VK_EXT_extended_dynamic_state2", "VK_EXT_extended_dynamic_state3", "VK_KHR_push_descriptor", "VK_EXT_index_type_uint8", "VK_EXT_depth_clip_enable",
                                 "VK_EXT_provoking_vertex", "VK_EXT_vertex_attribute_divisor", "VK_KHR_draw_indirect_count", "VK_EXT_conditional_rendering", "VK_KHR_shader_float16_int8",
                                 "VK_EXT_external_memory_host", "VK_KHR_buffer_device_address", "VK_EXT_descriptor_buffer"};
    char line[1024]; int k = snprintf(line, sizeof line, "vulkan extensions (%u):", ne);
    for (unsigned i = 0; i < sizeof want / sizeof *want && k < (int)sizeof line - 64; i++) k += snprintf(line + k, sizeof line - k, " %s %s", want[i] + 3, has_ext(e, ne, want[i]) ? "yes" : "no");
    LOG("%s", line); free(e);
}
static int vk_init(void) {   // the NVN replay's device (gfx_vk.c vkb): the window's swapchain and the game's textures are on one queue
    if (g_inst) return 1;
    vkb_ctx *c = vkb();
    if (!c || !c->has_surface || !c->has_swapchain) { LOG("[RED] Vulkan: no device with a window surface"); snprintf(g_vk_why, sizeof g_vk_why, "no device with a window surface"); return 0; }
    g_inst = c->inst; g_pd = c->pd; g_dev = c->dev; g_q = c->q; g_qf = c->qf;
    vk_probe();
    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = g_qf};
    VKC(vkCreateCommandPool(g_dev, &pc, NULL, &g_cpool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VKC(vkAllocateCommandBuffers(g_dev, &ca, &g_cb));
    VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT}; VKC(vkCreateFence(g_dev, &fc, NULL, &g_fence));
    VkSemaphoreCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VKC(vkCreateSemaphore(g_dev, &sc, NULL, &g_acq)); VKC(vkCreateSemaphore(g_dev, &sc, NULL, &g_done));
    return 1;
}
static void vk_window_down(void) {
    if (!g_dev) return;
    pthread_mutex_lock(&vkb()->qmu); vkDeviceWaitIdle(g_dev); pthread_mutex_unlock(&vkb()->qmu);
    if (g_stg) { vkDestroyBuffer(g_dev, g_stg, NULL); vkFreeMemory(g_dev, g_stgm, NULL); g_stg = VK_NULL_HANDLE; g_stgp = NULL; }
    if (g_cpu == 1) {
        for (uint32_t i = 0; i < 3; i++) { if (g_img[i]) vkDestroyImage(g_dev, g_img[i], NULL); if (g_cimgm[i]) vkFreeMemory(g_dev, g_cimgm[i], NULL); g_img[i] = VK_NULL_HANDLE; g_cimgm[i] = VK_NULL_HANDLE; }
        if (g_rb) { vkDestroyBuffer(g_dev, g_rb, NULL); vkFreeMemory(g_dev, g_rbm, NULL); g_rb = VK_NULL_HANDLE; g_rbp = NULL; }
        g_sc = VK_NULL_HANDLE; g_cwin = NULL;
    }
    if (g_sc) { vkDestroySwapchainKHR(g_dev, g_sc, NULL); g_sc = VK_NULL_HANDLE; }
    if (g_surf) { vkDestroySurfaceKHR(g_inst, g_surf, NULL); g_surf = VK_NULL_HANDLE; }
}
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags also) {   // a type with want (and also, if one has it); ~0u: none
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp); uint32_t best = ~0u;
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++) if ((bits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want) {
        if ((mp.memoryTypes[t].propertyFlags & also) == also) return t;
        if (best == ~0u) best = t; }
    return best;
}
static int cpu_window_up(ANativeWindow *w) {   // DM_PRESENT_CPU: three images of the window's size, a readback buffer, the window's CPU format
    g_ext2 = (VkExtent2D){(uint32_t)ANativeWindow_getWidth(w), (uint32_t)ANativeWindow_getHeight(w)};
    if (g_ext2.width < 1 || g_ext2.height < 1) g_ext2 = (VkExtent2D){1, 1};
    if (ANativeWindow_setBuffersGeometry(w, (int32_t)g_ext2.width, (int32_t)g_ext2.height, WINDOW_FORMAT_RGBX_8888)) { LOG("[RED] [front] DM_PRESENT_CPU: ANativeWindow_setBuffersGeometry failed"); return 0; }
    g_sc_has_srgb = 1; g_fmt = g_sc_srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    g_nimg = 3;
    for (uint32_t i = 0; i < 3; i++) {
        VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = g_fmt, .extent = {g_ext2.width, g_ext2.height, 1}, .mipLevels = 1,
            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VKC(vkCreateImage(g_dev, &ic, NULL, &g_img[i]));
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, g_img[i], &mr);
        uint32_t mt = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0); if (mt == ~0u) mt = mem_type(mr.memoryTypeBits, 0, 0);
        VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
        VKC(vkAllocateMemory(g_dev, &ma, NULL, &g_cimgm[i])); VKC(vkBindImageMemory(g_dev, g_img[i], g_cimgm[i], 0));
    }
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)g_ext2.width * g_ext2.height * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VKC(vkCreateBuffer(g_dev, &bc, NULL, &g_rb));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, g_rb, &mr);
    uint32_t mt = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT);   // cached: the CPU reads all of it every frame
    if (mt == ~0u) { LOG("[RED] [front] DM_PRESENT_CPU: no host-visible memory for the readback"); return 0; }
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp); g_rb_coh = !!(mp.memoryTypes[mt].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    VKC(vkAllocateMemory(g_dev, &ma, NULL, &g_rbm)); VKC(vkBindBufferMemory(g_dev, g_rb, g_rbm, 0)); VKC(vkMapMemory(g_dev, g_rbm, 0, VK_WHOLE_SIZE, 0, &g_rbp));
    if (!g_cb2) { VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
                  VKC(vkAllocateCommandBuffers(g_dev, &ca, &g_cb2)); }
    if (!g_f2) { VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT}; VKC(vkCreateFence(g_dev, &fc, NULL, &g_f2)); }
    g_cwin = w; g_cnext = 0; g_cpu_pending = 0;
    g_sc = (VkSwapchainKHR)(uintptr_t)1;   // a mark, never given to the driver: the front end's "a picture can be shown" (sc_acquire, sc_present)
    if (vkb()) vkb()->has_display_timing = 0;
    LOG("window %ux%u, through the CPU (DM_PRESENT_CPU): 3 images, format %d, readback memory type %u%s", g_ext2.width, g_ext2.height, g_fmt, mt, g_rb_coh ? " (coherent)" : "");
    return 1;
}
static int vk_window_up(ANativeWindow *w) {
    if (!vk_init()) return 0;
    if (cpu_on()) {   // the status picture's staging buffer as below, then the CPU's window
        if (!cpu_window_up(w)) return 0;
        g_stg_sz = (VkDeviceSize)g_ext2.width * g_ext2.height * 4;
        VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = g_stg_sz, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
        VKC(vkCreateBuffer(g_dev, &bc, NULL, &g_stg));
        VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, g_stg, &mr);
        uint32_t mt = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
        VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
        VKC(vkAllocateMemory(g_dev, &ma, NULL, &g_stgm)); VKC(vkBindBufferMemory(g_dev, g_stg, g_stgm, 0)); VKC(vkMapMemory(g_dev, g_stgm, 0, g_stg_sz, 0, &g_stgp));
        return 1;
    }
    VkAndroidSurfaceCreateInfoKHR si = {.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, .window = w};
    VKC(vkCreateAndroidSurfaceKHR(g_inst, &si, NULL, &g_surf));
    VkBool32 ok = 0; vkGetPhysicalDeviceSurfaceSupportKHR(g_pd, g_qf, g_surf, &ok);
    if (!ok) { LOG("[RED] Vulkan: the queue cannot present"); snprintf(g_vk_why, sizeof g_vk_why, "the queue cannot present"); return 0; }
    VkSurfaceCapabilitiesKHR cap; VKC(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_pd, g_surf, &cap));
    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, g_surf, &nf, NULL);
    VkSurfaceFormatKHR fm[32]; if (nf > 32) nf = 32; vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, g_surf, &nf, fm);
    g_fmt = fm[0].format; VkColorSpaceKHR cs = fm[0].colorSpace; g_sc_has_srgb = 0;
    for (uint32_t i = 0; i < nf; i++) if (fm[i].format == VK_FORMAT_R8G8B8A8_SRGB) g_sc_has_srgb = 1;
    VkFormat want = g_sc_srgb && g_sc_has_srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;   // the frame's encoding (sc_encoding)
    for (uint32_t i = 0; i < nf; i++) if (fm[i].format == want) { g_fmt = fm[i].format; cs = fm[i].colorSpace; }
    g_ext2 = cap.currentExtent.width != 0xFFFFFFFFu ? cap.currentExtent : (VkExtent2D){(uint32_t)ANativeWindow_getWidth(w), (uint32_t)ANativeWindow_getHeight(w)};
    // The picture is drawn upright in the window's orientation (the extent above) with the identity transform, and the compositor rotates it for the
    // display; the current transform (90° in landscape) would ask for a picture drawn pre-rotated
    VkSurfaceTransformFlagBitsKHR xf = cap.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : cap.currentTransform;
    // DM_FRAMEGEN=3/4: up to 4 presents a frame of the game's, all queued at once with their times; with the usual 4 images the 4th waited for a vsync in frame_draw,
    // on the game's present, and City Trial fell from 32 to 25 fps (12-14): 7 images then (g_img holds 8)
    uint32_t nmin = cap.minImageCount < 3 && cap.maxImageCount >= 3 ? 3 : cap.minImageCount;
    { const char *e = getenv("DM_FRAMEGEN"); if (e && atoi(e) >= 3 && nmin < 7 && (!cap.maxImageCount || cap.maxImageCount >= 7)) nmin = 7; }
    // DM_SC_IMAGES=<3..8>: the swapchain's images, for a test (12-19: whether frame generation's presents wait for an image at 2x, each now a vsync of its own)
    { const char *e = getenv("DM_SC_IMAGES"); int v = e ? atoi(e) : 0; if (v >= 3 && v <= 8 && (!cap.maxImageCount || cap.maxImageCount >= (uint32_t)v)) { nmin = (uint32_t)v; LOG("[front] DM_SC_IMAGES: %u swapchain images asked for", nmin); } }
    VkSwapchainCreateInfoKHR sc = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g_surf, .minImageCount = nmin,
        .imageFormat = g_fmt, .imageColorSpace = cs, .imageExtent = g_ext2, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = xf, .compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = 1};
    if (!(cap.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)) sc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (vk_driver_fail("swapchain")) { snprintf(g_vk_why, sizeof g_vk_why, "DM_VK_DRIVER_FAIL=swapchain"); return 0; }   // a test, with the surface made: its teardown is tried too
    VKC(vkCreateSwapchainKHR(g_dev, &sc, NULL, &g_sc));
    // The display's rate asked for with frame generation on (12-19). Left to itself Android picked 60 Hz for the window in 2 of 4 attract-demo runs (SurfaceFlinger
    // --latency: 16.67 ms a refresh), and at 60 Hz no frame is made while the game runs over 40 fps (fg_draw), so the screen showed the game's 60 and nothing
    // more; and with no made frames the window's content stayed 60 fps, which kept the display at 60. ANativeWindow_setFrameRate (API 30; looked up, as the
    // build is for 29) with the fixed-source vote and, where there is one (API 31), the change made even where it is not seamless. DM_FRAMEGEN_HZ=<Hz> (default
    // 120; 0: no request)
    { const char *e = getenv("DM_FRAMEGEN"), *h = getenv("DM_FRAMEGEN_HZ"); float hz = h && *h ? (float)atof(h) : 120.f;
      if (e && atoi(e) >= 2 && hz > 0) {
        typedef int32_t (*sfr2_t)(ANativeWindow *, float, int8_t, int8_t); typedef int32_t (*sfr_t)(ANativeWindow *, float, int8_t);
        void *lib = dlopen("libandroid.so", RTLD_NOW); sfr2_t f2 = lib ? (sfr2_t)dlsym(lib, "ANativeWindow_setFrameRateWithChangeStrategy") : NULL;
        sfr_t f1 = lib ? (sfr_t)dlsym(lib, "ANativeWindow_setFrameRate") : NULL;
        int32_t r = f2 ? f2(w, hz, 1 /* FIXED_SOURCE */, 1 /* CHANGE_FRAME_RATE_ALWAYS */) : f1 ? f1(w, hz, 1) : -1;
        LOG("[front] frame generation: the window asks the display for %.0f Hz (%s): %d", hz, f2 ? "setFrameRateWithChangeStrategy, always" : f1 ? "setFrameRate" : "no function", (int)r); } }
    g_nimg = 8; VKC(vkGetSwapchainImagesKHR(g_dev, g_sc, &g_nimg, g_img));
    // Staging buffer the status picture is drawn into (host visible), copied to the swapchain image each refresh
    g_stg_sz = (VkDeviceSize)g_ext2.width * g_ext2.height * 4;
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = g_stg_sz, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VKC(vkCreateBuffer(g_dev, &bc, NULL, &g_stg));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, g_stg, &mr);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    uint32_t mt = 0; for (; mt < mp.memoryTypeCount; mt++) if ((mr.memoryTypeBits >> mt & 1) && (mp.memoryTypes[mt].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) break;
    VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    VKC(vkAllocateMemory(g_dev, &ma, NULL, &g_stgm)); VKC(vkBindBufferMemory(g_dev, g_stg, g_stgm, 0)); VKC(vkMapMemory(g_dev, g_stgm, 0, g_stg_sz, 0, &g_stgp));
    LOG("window %ux%u, swapchain %u images, format %d", g_ext2.width, g_ext2.height, g_nimg, g_fmt);
    return 1;
}
static void vk_front_down(void) {   // everything vk_init and vk_window_up made, so the device can be made again (vk_window_first)
    vk_window_down();
    if (g_dev) {
        if (g_acq) vkDestroySemaphore(g_dev, g_acq, NULL);
        if (g_done) vkDestroySemaphore(g_dev, g_done, NULL);
        if (g_fence) vkDestroyFence(g_dev, g_fence, NULL);
        if (g_f2) vkDestroyFence(g_dev, g_f2, NULL);
        if (g_cpool) vkDestroyCommandPool(g_dev, g_cpool, NULL);   // and g_cb with it
    }
    g_acq = g_done = VK_NULL_HANDLE; g_fence = VK_NULL_HANDLE; g_cpool = VK_NULL_HANDLE; g_cb = VK_NULL_HANDLE; g_cb2 = VK_NULL_HANDLE; g_f2 = VK_NULL_HANDLE;
    g_inst = VK_NULL_HANDLE; g_pd = VK_NULL_HANDLE; g_dev = VK_NULL_HANDLE; g_q = VK_NULL_HANDLE;
}
// The first window comes before the host starts (on_cmd), so the front end's are the only Vulkan objects yet. When a DM_VK_DRIVER driver makes the device but can't put a
// picture on the window (a surface or swapchain it fails), they, the device and the instance are destroyed and made again on the system's driver (gfx_vk.c vkb_fallback):
// before this, the game ran with no picture. A later window can't do this, as the game's textures, buffers and pipelines live on the device by then
static void vk_window_first(ANativeWindow *w) {
    g_vk_why[0] = 0;
    if (vk_window_up(w) || !vk_driver_name()) return;
    char why[200]; snprintf(why, sizeof why, "the first window failed (%s)", g_vk_why[0] ? g_vk_why : "the line above says where");
    vk_front_down();
    if (vkb_fallback(why)) vk_window_up(w);
}

// The swapchain's acquire and present, or DM_PRESENT_CPU's: an image of its own, the semaphore signalled by an empty submit; at present, a copy into the readback
// buffer after the frame's work (its semaphore), written into the window by sc_post once the queue's lock is let go
static VkResult sc_acquire(VkSemaphore sem, uint32_t *idx) {
    if (g_cpu != 1) return vkAcquireNextImageKHR(g_dev, g_sc, 100000000ull, sem, VK_NULL_HANDLE, idx);
    *idx = g_cnext; g_cnext = (g_cnext + 1) % g_nimg;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .signalSemaphoreCount = 1, .pSignalSemaphores = &sem};
    pthread_mutex_lock(&vkb()->qmu); VkResult r = vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE); pthread_mutex_unlock(&vkb()->qmu);
    return r;
}
static VkResult sc_present(const VkPresentInfoKHR *pi) {   // the queue's lock held
    if (g_cpu != 1) return vkQueuePresentKHR(g_q, pi);
    uint32_t idx = pi->pImageIndices[0];
    vkWaitForFences(g_dev, 1, &g_f2, 1, UINT64_MAX); vkResetFences(g_dev, 1, &g_f2); vkResetCommandBuffer(g_cb2, 0);
    VkCommandBufferBeginInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(g_cb2, &cbi);
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = g_img[idx], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g_cb2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy cp = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {g_ext2.width, g_ext2.height, 1}};
    vkCmdCopyImageToBuffer(g_cb2, g_img[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rb, 1, &cp);
    VkBufferMemoryBarrier hb = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = g_rb, .offset = 0, .size = VK_WHOLE_SIZE};
    vkCmdPipelineBarrier(g_cb2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &hb, 0, NULL);
    vkEndCommandBuffer(g_cb2);
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = pi->waitSemaphoreCount, .pWaitSemaphores = pi->pWaitSemaphores, .pWaitDstStageMask = &ws,
                       .commandBufferCount = 1, .pCommandBuffers = &g_cb2};
    VkResult r = vkQueueSubmit(g_q, 1, &si, g_f2); g_cpu_pending = r == VK_SUCCESS;
    return r;
}
static void sc_post(void) {   // DM_PRESENT_CPU, the queue's lock let go: the readback written into a CPU buffer of the window and posted
    if (g_cpu != 1 || !g_cpu_pending || !g_cwin) return;
    g_cpu_pending = 0;
    vkWaitForFences(g_dev, 1, &g_f2, 1, UINT64_MAX);
    if (!g_rb_coh) { VkMappedMemoryRange mr = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = g_rbm, .offset = 0, .size = VK_WHOLE_SIZE}; vkInvalidateMappedMemoryRanges(g_dev, 1, &mr); }
    ANativeWindow_Buffer wb; if (ANativeWindow_lock(g_cwin, &wb, NULL)) { static int said; if (!said++) LOG("[RED] [front] DM_PRESENT_CPU: ANativeWindow_lock failed"); return; }
    uint32_t w = (uint32_t)wb.width < g_ext2.width ? (uint32_t)wb.width : g_ext2.width, h = (uint32_t)wb.height < g_ext2.height ? (uint32_t)wb.height : g_ext2.height;
    const uint8_t *src = g_rbp; uint8_t *dst = wb.bits;
    for (uint32_t y = 0; y < h; y++) memcpy(dst + (size_t)y * wb.stride * 4, src + (size_t)y * g_ext2.width * 4, (size_t)w * 4);
    ANativeWindow_unlockAndPost(g_cwin);
    static int said2; if (!said2++) LOG("[front] DM_PRESENT_CPU: first picture written to the window (%dx%d, stride %d, format %d)", wb.width, wb.height, wb.stride, wb.format);
}

// ---------- Status picture: text drawn with android.graphics (JNI) into a bitmap, copied into the staging buffer ----------
static JNIEnv *g_env; static jobject g_bmp, g_canvas, g_paint; static jmethodID g_drawText, g_drawColor, g_setColor, g_setTextSize;
static int status_canvas(uint32_t w, uint32_t h) {
    JNIEnv *e = g_env;
    if (g_bmp) { (*e)->DeleteGlobalRef(e, g_bmp); (*e)->DeleteGlobalRef(e, g_canvas); (*e)->DeleteGlobalRef(e, g_paint); g_bmp = NULL; }
    jclass cfg = (*e)->FindClass(e, "android/graphics/Bitmap$Config"), bmp = (*e)->FindClass(e, "android/graphics/Bitmap");
    jclass cv = (*e)->FindClass(e, "android/graphics/Canvas"), pt = (*e)->FindClass(e, "android/graphics/Paint");
    if (!cfg || !bmp || !cv || !pt) { (*e)->ExceptionClear(e); return 0; }
    jobject argb = (*e)->GetStaticObjectField(e, cfg, (*e)->GetStaticFieldID(e, cfg, "ARGB_8888", "Landroid/graphics/Bitmap$Config;"));
    jobject b = (*e)->CallStaticObjectMethod(e, bmp, (*e)->GetStaticMethodID(e, bmp, "createBitmap", "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;"), (jint)w, (jint)h, argb);
    jobject c = (*e)->NewObject(e, cv, (*e)->GetMethodID(e, cv, "<init>", "(Landroid/graphics/Bitmap;)V"), b);
    jobject p = (*e)->NewObject(e, pt, (*e)->GetMethodID(e, pt, "<init>", "(I)V"), (jint)1);   // ANTI_ALIAS_FLAG
    if ((*e)->ExceptionCheck(e) || !b || !c || !p) { (*e)->ExceptionClear(e); return 0; }
    g_bmp = (*e)->NewGlobalRef(e, b); g_canvas = (*e)->NewGlobalRef(e, c); g_paint = (*e)->NewGlobalRef(e, p);
    g_drawText = (*e)->GetMethodID(e, cv, "drawText", "(Ljava/lang/String;FFLandroid/graphics/Paint;)V");
    g_drawColor = (*e)->GetMethodID(e, cv, "drawColor", "(I)V");
    g_setColor = (*e)->GetMethodID(e, pt, "setColor", "(I)V");
    g_setTextSize = (*e)->GetMethodID(e, pt, "setTextSize", "(F)V");
    return 1;
}
static void text(const char *s, float x, float y, float size, uint32_t argb) {
    JNIEnv *e = g_env; jstring js = (*e)->NewStringUTF(e, s);
    (*e)->CallVoidMethod(e, g_paint, g_setColor, (jint)argb); (*e)->CallVoidMethod(e, g_paint, g_setTextSize, (jfloat)size);
    (*e)->CallVoidMethod(e, g_canvas, g_drawText, js, (jfloat)x, (jfloat)y, g_paint); (*e)->DeleteLocalRef(e, js);
}
// An app named for one game (build_apk.py --autoplay: assets/appname holds its name) shows nothing of the host's while the game starts: black, as the game's own first
// frames are (12-25, the user: ). A failure still says what happened, under the app's own name
static const char *app_name(void) {   // "" in DroidPlay's own app
    static char nm[64]; static int got; if (got) return nm;
    got = 1; AAsset *a = AAssetManager_open(g_app->activity->assetManager, "appname", AASSET_MODE_BUFFER); if (a) { int n = AAsset_read(a, nm, sizeof nm - 1); nm[n > 0 ? n : 0] = 0; AAsset_close(a); }
    return nm;
}
static void status_draw(void) {
    if (!g_sc || !g_stgp) return;
    static uint32_t cw, ch; if ((cw != g_ext2.width || ch != g_ext2.height) && status_canvas(g_ext2.width, g_ext2.height)) { cw = g_ext2.width; ch = g_ext2.height; }
    if (!g_bmp) return;
    JNIEnv *e = g_env; int st = atomic_load(&g_state);
    static const uint32_t bg[] = {0xFF101820, 0xFF101820, 0xFF0E3B1E, 0xFF4A1010, 0xFF101820, 0xFF202020, 0xFF4A1010, 0xFF101820};
    (*e)->CallVoidMethod(e, g_canvas, g_drawColor, (jint)bg[st]);
    float u = (float)(g_ext2.width < g_ext2.height ? g_ext2.width : g_ext2.height) / 20.f, y = 2.2f * u;
    int quiet = *app_name() && (st == ST_START || st == ST_GAME); if (quiet) { (*e)->CallVoidMethod(e, g_canvas, g_drawColor, (jint)0xFF000000); goto copy; }
    text(*app_name() ? app_name() : "DroidPlay", u, y, 1.4f * u, 0xFFFFFFFF); y += 1.6f * u;   // the app's name on the screen a game starts behind, as the launcher and the game apps say it
    static const char *what[] = {"starting", "self test running", "self test PASSED", "self test FAILED", "game running", "host finished", "host crashed: see log.txt", "NVN picture check"};
    char line[256]; snprintf(line, sizeof line, "state: %s", what[st]); text(line, u, y, 0.9f * u, 0xFFE0E0E0); y += 1.2f * u;
    if (st == ST_PASS) { text("Switch code ran natively: x18 slots, TLS, gates, imports, threads", u, y, 0.6f * u, 0xFFB0FFB0); y += 0.9f * u; }
    if (g_demo_frames) { snprintf(line, sizeof line, "NVN \u2192 Vulkan picture path: %d frames presented", g_demo_frames); text(line, u, y, 0.6f * u, 0xFFB0FFB0); y += 0.9f * u; }
    if (st == ST_GAME) {
        snprintf(line, sizeof line, "frames presented: %llu", (unsigned long long)atomic_load(&g_frames)); text(line, u, y, 0.9f * u, 0xFFE0E0E0); y += 1.2f * u;
        text("Loading the game...", u, y, 0.55f * u, 0xFFFFD080); y += 0.8f * u;
    }
    if (st == ST_SELFTEST || st == ST_PASS) { text(getenv("DM_FORCE_SELFTEST") ? "Self test (from the launcher)" : "No game in Android/data/org.nxnative.android/files/games/" DM_GAME_ID "/", u, y, 0.55f * u, 0xFFA0A0A0); y += 0.8f * u; }
    { int warn; const char *vn = vk_driver_note(&warn); if (vn) { text(vn, u, y, 0.55f * u, warn ? 0xFFFFD080 : 0xFFA0A0A0); y += 0.8f * u; } }   // the DM_VK_DRIVER driver, or why not
    pthread_mutex_lock(&g_txt_mu); snprintf(line, sizeof line, "%.120s", g_last); pthread_mutex_unlock(&g_txt_mu);
    text(line, u, (float)g_ext2.height - u, 0.45f * u, 0xFF909090);
copy:;   // bitmap → staging buffer (RGBA bytes; swapped to BGRA for a BGRA swapchain)
    void *px = NULL; AndroidBitmapInfo bi;
    if (AndroidBitmap_getInfo(e, g_bmp, &bi) || AndroidBitmap_lockPixels(e, g_bmp, &px) || !px) return;
    uint8_t *dst = g_stgp; const uint8_t *src = px; int swap = g_fmt == VK_FORMAT_B8G8R8A8_UNORM || g_fmt == VK_FORMAT_B8G8R8A8_SRGB;
    for (uint32_t r = 0; r < g_ext2.height && r < bi.height; r++) {
        const uint8_t *s = src + (size_t)r * bi.stride; uint8_t *d = dst + (size_t)r * g_ext2.width * 4;
        if (!swap) memcpy(d, s, (size_t)g_ext2.width * 4);
        else for (uint32_t x = 0; x < g_ext2.width; x++) { d[4 * x] = s[4 * x + 2]; d[4 * x + 1] = s[4 * x + 1]; d[4 * x + 2] = s[4 * x]; d[4 * x + 3] = s[4 * x + 3]; }
    }
    AndroidBitmap_unlockPixels(e, g_bmp);
    // present
    vkWaitForFences(g_dev, 1, &g_fence, 1, UINT64_MAX);
    uint32_t idx; VkResult r = sc_acquire(g_acq, &idx);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return;
    vkResetFences(g_dev, 1, &g_fence);
    vkResetCommandBuffer(g_cb, 0);
    VkCommandBufferBeginInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(g_cb, &cbi);
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = g_img[idx],
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy cp = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {g_ext2.width, g_ext2.height, 1}};
    vkCmdCopyBufferToImage(g_cb, g_stg, g_img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vkEndCommandBuffer(g_cb);
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_acq, .pWaitDstStageMask = &ws, .commandBufferCount = 1, .pCommandBuffers = &g_cb,
                       .signalSemaphoreCount = 1, .pSignalSemaphores = &g_done};
    pthread_mutex_lock(&vkb()->qmu); vkQueueSubmit(g_q, 1, &si, g_fence);
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_done, .swapchainCount = 1, .pSwapchains = &g_sc, .pImageIndices = &idx};
    sc_present(&pi); pthread_mutex_unlock(&vkb()->qmu); sc_post();
}

// ---------- The game's picture: its last presented window texture, scaled to fit the window (16:9 letterboxed), on black ----------
static uint64_t g_shown;
// The swapchain follows the window: made again when the window's size differs from it, or when presenting reports it out of date. Launched while the screen was
// locked, the app got a 1x1 window first and kept a 1x1 swapchain, which the compositor stretched over the screen (one texel of the picture: whole-screen colour flicker)
static int g_sc_stale;
// The swapchain in the presented frame's encoding. A blit from an sRGB image decodes it to linear, and one into a UNORM image stores linear values unencoded, so
// Link's Awakening's RGBA8_SRGB window shown in a UNORM swapchain was a gamma too dark (its bytes are right: the dump's present.png showed them). With the
// swapchain in sRGB as well, the blit decodes and encodes again and carries the frame's bytes. Made again when the frame's encoding changes, where the surface
// lists R8G8B8A8_SRGB (Android's surfaces do); DM_VK_SC_SRGB=0 keeps UNORM, as before
static int sc_encoding(VkFormat f) {   // 1: the swapchain is to be made again (the frame not shown)
    static int on = -1; if (on < 0) { const char *e = getenv("DM_VK_SC_SRGB"); on = !(e && *e == '0'); }
    int srgb = on && (f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32);
    if (srgb == g_sc_srgb || (srgb && !g_sc_has_srgb)) return 0;
    LOG("[front] the frame is %s (format %d): swapchain made again in %s", srgb ? "sRGB" : "not sRGB", (int)f, srgb ? "R8G8B8A8_SRGB" : "R8G8B8A8_UNORM");
    g_sc_srgb = srgb; g_sc_stale = 1; return 1;
}
static void sc_follow_window(void) {
    if (!g_app || !g_app->window || !g_sc) return;
    int ww = ANativeWindow_getWidth(g_app->window), wh = ANativeWindow_getHeight(g_app->window);
    if (!g_sc_stale && (ww <= 1 || wh <= 1 || ((uint32_t)ww == g_ext2.width && (uint32_t)wh == g_ext2.height))) return;
    LOG("window now %dx%d (swapchain %ux%u%s): swapchain made again", ww, wh, g_ext2.width, g_ext2.height, g_sc_stale ? ", out of date" : "");
    g_sc_stale = 0; vk_window_down(); vk_window_up(g_app->window); g_shown = 0;
}
// ---------- The display's vsyncs, for frames shown on them (VK_GOOGLE_display_timing) ----------
// gfx_vk.c locks the host's pacing grid to the display's vsyncs and gives each frame the time it is to be shown (vkb_frame.show_at; gfx_vk_vsync.inc says why). This side
// reads the vsyncs from the swapchain: its refresh period (vkGetRefreshCycleDurationGOOGLE) and the vsync the newest shown frame came up at (vkGetPastPresentationTimingGOOGLE),
// on the main thread before each present, for the replay thread to read (front_vsync); and it presents each frame with its time
static _Atomic uint64_t g_vs_at, g_vs_r;   // a vsync the swapchain reported, and the refresh period (CLOCK_MONOTONIC ns; 0 = not known)
static PFN_vkGetRefreshCycleDurationGOOGLE g_vs_refresh; static PFN_vkGetPastPresentationTimingGOOGLE g_vs_past;
static VkSwapchainKHR g_vs_sc; static uint32_t g_vs_id;
static uint64_t g_vs_n[2];   // frames presented with a time, of them presented after it
uint64_t front_vsync(uint64_t *refresh) { *refresh = atomic_load_explicit(&g_vs_r, memory_order_relaxed); return atomic_load_explicit(&g_vs_at, memory_order_relaxed); }
static uint64_t mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }   // the swapchain's clock
static void vs_read(void) {   // the main thread, before a present
    vkb_ctx *c = vkb(); if (!c || !c->has_display_timing || g_cpu == 1) return;
    if (!g_vs_past) {
        g_vs_refresh = (PFN_vkGetRefreshCycleDurationGOOGLE)vkGetDeviceProcAddr(g_dev, "vkGetRefreshCycleDurationGOOGLE");
        g_vs_past = (PFN_vkGetPastPresentationTimingGOOGLE)vkGetDeviceProcAddr(g_dev, "vkGetPastPresentationTimingGOOGLE");
        if (!g_vs_refresh || !g_vs_past) { c->has_display_timing = 0; LOG("[front] VK_GOOGLE_display_timing has no functions: frames are paced on the host's own clock"); return; }
    }
    if (g_vs_sc != g_sc) {   // a new swapchain (window): its refresh; no vsync known until a frame of it is shown
        VkRefreshCycleDurationGOOGLE rc = {0}; g_vs_sc = g_sc; atomic_store(&g_vs_at, 0);
        atomic_store(&g_vs_r, g_vs_refresh(g_dev, g_sc, &rc) == VK_SUCCESS ? rc.refreshDuration : 0);
        LOG("[front] the swapchain reports its vsyncs (VK_GOOGLE_display_timing; DM_VK_PRESENT_TIMING=0 turns their use off): the display refreshes every %.3f ms", atomic_load(&g_vs_r) / 1e6);
    }
    { static uint32_t k; if (!(++k % 120)) {   // the refresh again now and then: the display can change rate after the swapchain is made (12-19: 60 -> 120 Hz)
        VkRefreshCycleDurationGOOGLE rc = {0};
        if (g_vs_refresh(g_dev, g_sc, &rc) == VK_SUCCESS && rc.refreshDuration && llabs((long long)rc.refreshDuration - (long long)atomic_load(&g_vs_r)) * 50 > (long long)rc.refreshDuration) {   // a real change (over 2%), not the few-us wobble it reports
            LOG("[front] the display now refreshes every %.3f ms (was %.3f)", rc.refreshDuration / 1e6, atomic_load(&g_vs_r) / 1e6); atomic_store(&g_vs_r, rc.refreshDuration); } } }
    VkPastPresentationTimingGOOGLE past[8]; uint32_t n = 8;   // VK_INCOMPLETE: the older ones are dropped next time
    VkResult r = g_vs_past(g_dev, g_sc, &n, past);
    if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && n && past[n - 1].actualPresentTime) atomic_store_explicit(&g_vs_at, past[n - 1].actualPresentTime, memory_order_relaxed);
}
static uint64_t vs_show_at(uint64_t at) {   // the main thread: the present time a frame is given (its show_at; 0 = as soon as it can), counted
    if (!at || !vkb()->has_display_timing) return 0;
    g_vs_n[0]++; g_vs_n[1] += mono_ns() > at;
    if (!(g_vs_n[0] % 1800)) LOG("[front] frames given a time to be shown %llu, presented after it %llu (cumulative)", (unsigned long long)g_vs_n[0], (unsigned long long)g_vs_n[1]);
    return at;
}

// Is the swapchain image cleared to black before the frame is blitted into it (dx, dy, dw, dh: where the blit puts it)? Only where the blit leaves some of it
// uncovered: the bars beside or above a frame whose aspect is not the window's. Kirby Air Riders' 1280x720 frame scaled 1.5x into the Thor's 1920x1080 window
// covers every pixel, and the clear was a whole 1920x1080 write (8 MB) and a transfer barrier a present for nothing: the barrier before it already takes the
// image from UNDEFINED (its old contents dropped) to TRANSFER_DST, and the blit then writes all of it. Both presents ask: frame_draw, and with frame generation
// fg_present for the made frame and the game's (two a game frame). DM_PRESENT_CLEAR=1 clears it before every frame, as before
static int sc_clear(int dx, int dy, int dw, int dh) {
    static int always = -1, said[2];
    if (always < 0) {
        const char *e = getenv("DM_PRESENT_CLEAR"); always = e && atoi(e) > 0;
        if (always) LOG("[front] DM_PRESENT_CLEAR=1: the swapchain image is cleared to black before every frame, even where the frame covers all of it");
    }
    int clear = always || dx != 0 || dy != 0 || dw != (int)g_ext2.width || dh != (int)g_ext2.height;
    if (!said[clear]) {   // the first frame of each kind
        said[clear] = 1;
        LOG("[front] the frame blitted to %dx%d at %d,%d of the %ux%u swapchain image: %s", dw, dh, dx, dy, g_ext2.width, g_ext2.height,
            clear ? (always ? "cleared to black first (DM_PRESENT_CLEAR=1)" : "cleared to black first (the bars)") : "it covers all of it, not cleared first");
    }
    return clear;
}

#include "front_fg.inc"   // DM_FRAMEGEN: a frame made between each two of the game's (fg_draw)
static void tap_btn_set(uint64_t b);   // the lower screen's tap to select: the pad presses it makes (front_bot.inc, defined with publish below)
#include "front_bot.inc"   // the lower screen: its swapchain, showing the HUD image drawn with each frame (bot_show)

static int frame_draw(void) {
    int st = atomic_load(&g_state);
    sc_follow_window();
    if (!g_sc || (st != ST_GAME && st != ST_DEMO)) return 0;
    if (g_fg < 0 && st == ST_GAME) { if (g_cpu == 1) { g_fg = 0; LOG("[framegen] off: DM_PRESENT_CPU has no swapchain for it"); } else fg_init(); }   // DM_FRAMEGEN, once: its DLL, shaders and passes, before a frame is held
    if (g_fg == 1) vkWaitForFences(g_dev, FG_CBS, g_fg_fence, 1, UINT64_MAX);   // its last frame's work, before a frame is held
    vkb_frame fr; if (!vkb_frame_lock(&fr)) return 0;
    if (fr.n == g_shown) { vkb_frame_unlock(); return 1; }
    if (fr.skip) { g_shown = fr.n; vkb_frame_unlock(); return 1; }   // DM_BOT_ARRIVE: left out on both screens
    if (sc_encoding(fr.fmt)) { vkb_frame_unlock(); return 1; }   // shown once the swapchain is made again (sc_follow_window)
    bot_show(&fr);   // the lower screen, once per game frame (front_bot.inc)
    if (fg_draw(&fr)) return 1;   // with frame generation; it let the frame go
    {   // without frame generation, the game's rate once a second, worded as the [framegen] line's "the game at N fps" so the same stats scripts read it
        static uint64_t t0, n; uint64_t now = mono_ns(); n++;
        if (!t0) { t0 = now; n = 0; }
        else if (now - t0 >= 1000000000ull) { double s = (now - t0) / 1e9; LOG("[present] %.1f s: %llu game frames shown, the game at %.1f fps (no frame generation)", s, (unsigned long long)n, n / s); t0 = now; n = 0; }
    }
    vkWaitForFences(g_dev, 1, &g_fence, 1, UINT64_MAX);
    uint32_t idx; VkResult r = sc_acquire(g_acq, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) g_sc_stale = 1;   // made again before the next frame (sc_follow_window); not on SUBOPTIMAL, which the identity transform in landscape gives every frame
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { vkb_frame_unlock(); return 1; }
    vkResetFences(g_dev, 1, &g_fence); vkResetCommandBuffer(g_cb, 0);
    VkCommandBufferBeginInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(g_cb, &cbi);
    // the crop rectangle into the window, scaled to fit with its aspect kept
    int cw = fr.crop[2] > 0 ? fr.crop[2] : (int)fr.w, ch = fr.crop[3] > 0 ? fr.crop[3] : (int)fr.h;
    double sx = (double)g_ext2.width / cw, sy = (double)g_ext2.height / ch, sc = sx < sy ? sx : sy;
    int dw = (int)(cw * sc), dh = (int)(ch * sc), dx = ((int)g_ext2.width - dw) / 2, dy = ((int)g_ext2.height - dh) / 2;
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = g_img[idx], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    // and the game's frame, for the blit's read (fg_draw's barrier has it too): the barrier after the clear was the only other one before the blit, and it is
    // left out with the clear where the frame covers the image
    VkMemoryBarrier mw = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mw, 0, NULL, 1, &b);
    if (sc_clear(dx, dy, dw, dh)) {   // the bars black; not where the blit covers the whole image
        VkClearColorValue black = {{0, 0, 0, 1}}; VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(g_cb, g_img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{fr.crop[0], fr.crop[1], 0}, {fr.crop[0] + cw, fr.crop[1] + ch, 1}},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{dx, dy, 0}, {dx + dw, dy + dh, 1}}};
    if (fr.flip) { bl.srcOffsets[0].y = fr.crop[1] + ch; bl.srcOffsets[1].y = fr.crop[1]; }   // the window image is stored bottom-up (NVN's lower-left origin)
    vkCmdBlitImage(g_cb, fr.img, VK_IMAGE_LAYOUT_GENERAL, g_img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(g_cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vkEndCommandBuffer(g_cb);
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_acq, .pWaitDstStageMask = &ws, .commandBufferCount = 1, .pCommandBuffers = &g_cb,
                       .signalSemaphoreCount = 1, .pSignalSemaphores = &g_done};
    vs_read(); VkPresentTimeGOOGLE pt = {g_vs_id++, vs_show_at(fr.show_at)};
    VkPresentTimesInfoGOOGLE pti = {.sType = VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE, .swapchainCount = 1, .pTimes = &pt};
    pthread_mutex_lock(&vkb()->qmu); vkQueueSubmit(g_q, 1, &si, g_fence);
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .pNext = vkb()->has_display_timing ? &pti : NULL, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_done, .swapchainCount = 1,
                           .pSwapchains = &g_sc, .pImageIndices = &idx};
    sc_present(&pi); pthread_mutex_unlock(&vkb()->qmu); sc_post();
    vkWaitForFences(g_dev, 1, &g_fence, 1, UINT64_MAX);   // the texture is held until the GPU has read it
    g_shown = fr.n; vkb_frame_unlock();
    return 1;
}

// ---------- Input ----------
// The touch controls (Gamepad.java) and a physical controller (the native input queue) are merged as dm/ios's DmGamepad.m does: buttons ORed, a tilted physical stick wins
static int g_ctl_used;
static uint64_t g_pad_btn, g_hat; static int32_t g_axis[4];   // g_hat: the buttons a controller sends as axes, not as keys: the directions a hat holds and
// analog triggers past half. A key event's pad state includes them (droidplay-core#527): it used to send the keys alone, so on a controller whose D-pad is a hat
// (the AYN Thor's) the repeats Android sends for a held A or B told the game the D-pad was let go, and a held hat sends nothing to say otherwise
static pthread_mutex_t g_in_mu = PTHREAD_MUTEX_INITIALIZER; static uint64_t g_touch_btn, g_shake_btn, g_pad_now, g_tap_btn; static int32_t g_touch_ax[4];
static int tilted(int32_t x, int32_t y) { return (int64_t)x * x + (int64_t)y * y > (int64_t)4000 * 4000; }
// The pause menu (Gamepad.java draws it and owns its rows; the ≡ button or a controller's Mode / Menu key opens it). While it is open the game is held as a suspended
// application is: its audio suspended (the silent sink keeps the pacing), the guest clock frozen with clock reads waiting (reason 1, hle_os.c), vibration stopped, and
// no input reaches it. g_swallow: the buttons held when the menu closed (the B or A that closed it) stay from the game until they are let go
static _Atomic int g_menu, g_bg; static uint64_t g_swallow;
// g_prep: the shader preparation's hold (gfx_vk_prepare.inc, the "Compiling shaders" screen Gamepad.java draws): the game held as under the menu, from present 30 of a start
// that needs it until it is done or the player skips it (front_prep_hold)
static _Atomic int g_prep;
// DM_PAD_SPIN=<button>:<screen>|<screen>...:<ms>:<sides>: one press of the button (a, b, x, y, l, r, zl, zr) flicks the left stick from side to side, <sides> times of <ms> each
// (Kirby Air Riders' Quick Spin, which the game only knows as that flick). Only on the lower screen's named screens (DM_BOT_SCREEN; "-": none of them is up), where the game does
// not see the button itself; anywhere else the button stays what it is. Unset: nothing. Read at each press (g_in_mu held)
__attribute__((weak)) const char *vkb_bot_screen(void); extern int vkb_bot_live;
static uint64_t g_spin_was, g_spin_eat; static int g_spin_on, g_spin_x, g_spin_ms, g_spin_n;   // under g_in_mu
static void publish(void);
static void *spin_main(void *arg) {
    int s = (int)(intptr_t)arg, n = g_spin_n, ms = g_spin_ms;
    for (int i = 0; i < n; i++, s = -s) { pthread_mutex_lock(&g_in_mu); g_spin_x = s; pthread_mutex_unlock(&g_in_mu); publish(); usleep((useconds_t)ms * 1000); }
    pthread_mutex_lock(&g_in_mu); g_spin_x = 0; g_spin_on = 0; pthread_mutex_unlock(&g_in_mu); publish(); return NULL;
}
static uint64_t spin_press(uint64_t b, int32_t *lx) {   // -> the buttons the game sees
    const char *e = getenv("DM_PAD_SPIN"); if (!e || !*e) return b;
    static const struct { const char *n; uint64_t b; } kn[] = {{"a", DM_BTN_A}, {"b", DM_BTN_B}, {"x", DM_BTN_X}, {"y", DM_BTN_Y}, {"l", DM_BTN_L}, {"r", DM_BTN_R}, {"zl", DM_BTN_ZL}, {"zr", DM_BTN_ZR}};
    char nm[8], sc[256]; int ms = 0, n = 0; if (sscanf(e, "%7[^:]:%255[^:]:%d:%d", nm, sc, &ms, &n) != 4 || ms < 10 || ms > 200 || n < 2 || n > 12) return b;
    uint64_t k = 0; for (size_t i = 0; i < sizeof kn / sizeof *kn; i++) if (!strcmp(kn[i].n, nm)) k = kn[i].b;
    int down = (b & k) && !(g_spin_was & k); g_spin_was = b; if (!(b & k)) g_spin_eat = 0;
    if (down && !atomic_load(&g_menu) && !atomic_load(&g_prep) && atomic_load(&g_state) == ST_GAME && vkb_bot_screen && (vkb_bot_live || getenv("DM_BOT_WATCH"))) {   // (DM_BOT_WATCH: the single-screen app)
        const char *now = vkb_bot_screen(); if (!*now) now = "-"; char *sv = NULL; int ok = 0;
        for (char *t = strtok_r(sc, "|", &sv); t; t = strtok_r(NULL, "|", &sv)) if (!strcmp(t, now)) ok = 1;
        if (ok) { g_spin_eat = k; pthread_t th; if (!g_spin_on) { g_spin_on = 1; g_spin_ms = ms; g_spin_n = n;
            if (pthread_create(&th, NULL, spin_main, (void *)(intptr_t)(*lx > 4000 ? -1 : 1))) g_spin_on = 0; else { pthread_detach(th); static int said; if (said++ < 6) LOG("spin: %s on %s: the left stick flicked %d times of %d ms", nm, now, n, ms); } } }
    }
    if (g_spin_x) *lx = g_spin_x * DM_STICK_MAX;
    return b & ~g_spin_eat;
}
static void publish(void) {
    pthread_mutex_lock(&g_in_mu);
    int32_t lx = g_touch_ax[0], ly = g_touch_ax[1], rx = g_touch_ax[2], ry = g_touch_ax[3];
    if (tilted(g_axis[0], g_axis[1])) { lx = g_axis[0]; ly = g_axis[1]; }
    if (tilted(g_axis[2], g_axis[3])) { rx = g_axis[2]; ry = g_axis[3]; }
    uint64_t b = g_touch_btn | g_pad_now | g_shake_btn | g_tap_btn; g_swallow &= b;
    b = spin_press(b, &lx);
    if (atomic_load(&g_menu) || atomic_load(&g_prep)) dm_input_set(0, 0, 0, 0, 0); else dm_input_set(b & ~g_swallow, lx, ly, rx, ry);
    pthread_mutex_unlock(&g_in_mu);
}
// What holds the game, from the two things that can: the app in the background (on_cmd) suspends the audio, the menu suspends it too and stops the clock and the vibration.
// One place, so coming back to the app with the menu still open does not start the audio under it.
// The menu owns the clock's freeze reason 1 here (dm.h: "background"; nothing else on this front freezes for it, only hle_oe.c's scripted background, a test's): the reasons are
// flags, not counts, so a background freeze added to this front later needs a reason of its own, or leaving the app with the menu open would thaw the clock under it.
// The shader preparation's hold (g_prep) is the menu's, under the same reason: held while either is, so the menu opened and closed during it does not let the game go
static void hold_sync(void) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static int held;
    pthread_mutex_lock(&mu);
    int menu = atomic_load(&g_menu) || atomic_load(&g_prep);
    if (menu && !held) { dm_audio_suspend(1); guest_clock_freeze_for(1, 1); dm_haptics_suspend(DM_HAPTICS_INACTIVE, 1); }
    else if (!menu && held) { dm_haptics_suspend(DM_HAPTICS_INACTIVE, 0); guest_clock_freeze_for(1, 0); }
    held = menu;
    dm_audio_suspend(menu || atomic_load(&g_bg));
    pthread_mutex_unlock(&mu);
}
// The bottom screen's view of the game (BottomScreen.java, 12-11): a value the game keeps, found by a path from its main module, read without touching the game.
// offs: main's base + offs[0] is read as a pointer, then + offs[1] ..., the last offset added and n bytes read there. Each read is process_vm_readv on this process,
// which fails (EFAULT) instead of faulting on an address that is not mapped any more (a scene freed between two reads). NULL: no main module, or the path broke.
// The build id goes with the offsets: a path is only good for the build it was found in (nativeMainBuild)
#include <sys/uio.h>
static int self_read(uint64_t a, void *out, size_t n) {
    struct iovec l = { out, n }, r = { (void *)(uintptr_t)a, n };
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
static jbyteArray JNICALL n_peek_path(JNIEnv *e, jclass c, jlongArray offs, jint n) {
    uint64_t a = 0; for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].name, "main") && !g_mod[i].nro) { a = (uint64_t)(uintptr_t)g_mod[i].base; break; }
    jsize k = (*e)->GetArrayLength(e, offs); if (!a || k < 1 || n < 1 || n > 4096) return NULL;
    jlong o[16]; if (k > 16) return NULL; (*e)->GetLongArrayRegion(e, offs, 0, k, o);
    for (jsize i = 0; i < k - 1; i++) { uint64_t q; if (!self_read(a + (uint64_t)o[i], &q, 8) || !q) return NULL; a = q; }
    a += (uint64_t)o[k - 1];
    uint8_t buf[4096]; if (!self_read(a, buf, (size_t)n)) return NULL;
    jbyteArray r = (*e)->NewByteArray(e, n); if (r) (*e)->SetByteArrayRegion(e, r, 0, n, (const jbyte *)buf);
    return r;
}
static jstring JNICALL n_main_build(JNIEnv *e, jclass c) { return (*e)->NewStringUTF(e, dm_main_build()); }
static jboolean JNICALL n_pause(JNIEnv *e, jclass c, jboolean on) {   // → 0: no game is running, there is nothing to hold (the menu does not open)
    (void)e; (void)c;
    if (on && atomic_load(&g_state) != ST_GAME) return 0;
    if (!on) { pthread_mutex_lock(&g_in_mu); g_swallow = g_touch_btn | g_pad_now; pthread_mutex_unlock(&g_in_mu); }
    atomic_store(&g_menu, on ? 1 : 0); publish(); hold_sync();
    LOG("pause menu %s", on ? "open: the game is held (audio, clock, vibration, input)" : "closed: the game goes on");
    return 1;
}
// The shader preparation (gfx_vk_prepare.inc prep_main) holds the game while it builds (1) and lets it go (0); the buttons held then stay from the game until let go, as
// when the menu closes. 0: no game is running, nothing is held (and nothing prepared)
int front_prep_hold(int on) {
    if (on && atomic_load(&g_state) != ST_GAME) return 0;
    if (!on) { pthread_mutex_lock(&g_in_mu); g_swallow = g_touch_btn | g_pad_now; pthread_mutex_unlock(&g_in_mu); }
    if (atomic_exchange(&g_prep, on ? 1 : 0) == (on ? 1 : 0)) return 1;
    publish(); hold_sync();
    LOG("shader preparation %s", on ? "holds the game (audio, clock, vibration, input) while it builds: the \"Compiling shaders\" screen" : "over: the game goes on");
    return 1;
}
// The gfx_null.c build has no preparation: never one, and nothing to skip (gfx_vk_prepare.inc has these)
__attribute__((weak)) int vkb_prep_status(long long o[5]) { o[0] = 3; o[1] = o[2] = o[3] = o[4] = 0; return 3; }
__attribute__((weak)) void vkb_prep_skip(void) {}
static jlongArray JNICALL n_prep_status(JNIEnv *e, jclass c) {   // Gamepad.java's screen: state, built, to build, ms held, ms left (vkb_prep_status)
    (void)c; long long s[5]; vkb_prep_status(s); jlong v[5]; for (int i = 0; i < 5; i++) v[i] = (jlong)s[i];
    jlongArray a = (*e)->NewLongArray(e, 5); if (a) (*e)->SetLongArrayRegion(e, a, 0, 5, v);
    return a;
}
static void JNICALL n_prep_skip(JNIEnv *e, jclass c) { (void)e; (void)c; vkb_prep_skip(); }   // its Skip, touched
static void tap_btn_set(uint64_t b) { pthread_mutex_lock(&g_in_mu); g_tap_btn = b; pthread_mutex_unlock(&g_in_mu); publish(); }
static void pad_now(uint64_t b) { pthread_mutex_lock(&g_in_mu); g_pad_now = b; pthread_mutex_unlock(&g_in_mu); publish(); }
static void JNICALL n_touchpad(JNIEnv *e, jclass c, jlong b, jint lx, jint ly, jint rx, jint ry) {
    (void)e; (void)c; pthread_mutex_lock(&g_in_mu); g_touch_btn = (uint64_t)b; g_touch_ax[0] = lx; g_touch_ax[1] = ly; g_touch_ax[2] = rx; g_touch_ax[3] = ry; pthread_mutex_unlock(&g_in_mu); publish();
    if (atomic_load(&g_state) != ST_GAME) LOG("input (no game): buttons %#llx, left stick %d %d, right stick %d %d", (unsigned long long)b, lx, ly, rx, ry);   // the controls' check without a game
}
static void JNICALL n_gametouch(JNIEnv *e, jclass c, jintArray ids, jfloatArray xs, jfloatArray ys, jint n) {
    (void)c; dm_touch t[16]; if (n > 16) n = 16; if (n < 0) n = 0;
    jint id[16]; jfloat x[16], y[16];
    if (n) { (*e)->GetIntArrayRegion(e, ids, 0, n, id); (*e)->GetFloatArrayRegion(e, xs, 0, n, x); (*e)->GetFloatArrayRegion(e, ys, 0, n, y); }
    for (int i = 0; i < n; i++) t[i] = (dm_touch){(uint32_t)id[i], x[i], y[i]};
    { static int was; if (n == 1 && !was) tap_top(x[0], y[0]); was = n; }   // a finger put on the upper screen: tap to select where a menu is above (front_bot.inc, DM_BOT_TAP ...t)
    if (atomic_load(&g_state) != ST_GAME) LOG("touch screen (no game): %d finger(s)%s", n, n ? "" : " up");
    dm_touch_set(t, n);
}
static void JNICALL n_shake(JNIEnv *e, jclass c, jboolean on) { (void)e; (void)c; pthread_mutex_lock(&g_in_mu); g_shake_btn = on ? DM_BTN_SHAKE : 0; pthread_mutex_unlock(&g_in_mu); publish(); }
int dm_opmode(void);   // hle_oe.c
static jint JNICALL n_opmode(JNIEnv *e, jclass c) { (void)e; (void)c; return dm_opmode(); }
static jint JNICALL n_layout(JNIEnv *e, jclass c) { (void)e; (void)c; return DM_GAME_PAD_LAYOUT; }
static jstring JNICALL n_env(JNIEnv *e, jclass c, jstring n) { (void)c; const char *u = (*e)->GetStringUTFChars(e, n, NULL); const char *v = u ? getenv(u) : NULL; (*e)->ReleaseStringUTFChars(e, n, u); return v ? (*e)->NewStringUTF(e, v) : NULL; }
static jlong JNICALL n_frames(JNIEnv *e, jclass c) { (void)e; (void)c; return (jlong)atomic_load(&g_frames); }   // the frame-rate counter (DM_SHOW_FPS, Gamepad.java)
static void JNICALL n_log(JNIEnv *e, jclass c, jstring s) { (void)c; const char *u = (*e)->GetStringUTFChars(e, s, NULL); LOG("%s", u ? u : ""); (*e)->ReleaseStringUTFChars(e, s, u); }
// The Java side from the APK's classes.dex (java/, tools/build_apk.py), through the activity's class loader (a native thread's FindClass sees only the system's)
static void gamepad_start(void) {
    JNIEnv *e = g_env; jobject act = g_app->activity->clazz;
    jobject cl = (*e)->CallObjectMethod(e, act, (*e)->GetMethodID(e, (*e)->GetObjectClass(e, act), "getClassLoader", "()Ljava/lang/ClassLoader;"));
    jstring name = (*e)->NewStringUTF(e, "org.nxnative.android.Gamepad");
    jclass c = cl ? (*e)->CallObjectMethod(e, cl, (*e)->GetMethodID(e, (*e)->FindClass(e, "java/lang/ClassLoader"), "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;"), name) : NULL;
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); c = NULL; }
    if (!c) { LOG("[RED] no Java side in the app (classes.dex): no touch controls, no text input"); return; }
    static const JNINativeMethod nm[] = {{"nativeTouchPad", "(JIIII)V", (void *)n_touchpad}, {"nativeGameTouch", "([I[F[FI)V", (void *)n_gametouch},
        {"nativeShake", "(Z)V", (void *)n_shake}, {"nativeOpMode", "()I", (void *)n_opmode}, {"nativeDefaultLayout", "()I", (void *)n_layout}, {"nativeLog", "(Ljava/lang/String;)V", (void *)n_log}, {"nativeEnv", "(Ljava/lang/String;)Ljava/lang/String;", (void *)n_env}, {"nativeFrames", "()J", (void *)n_frames},
        {"nativePause", "(Z)Z", (void *)n_pause}};
    if ((*e)->RegisterNatives(e, c, nm, sizeof nm / sizeof *nm)) { (*e)->ExceptionClear(e); LOG("[RED] Gamepad natives not registered"); return; }
    // the "Compiling shaders" screen's, apart: a Java side older than them has no such methods, and one missing fails the whole call (the screen then never shows)
    static const JNINativeMethod pm[] = {{"nativePrepStatus", "()[J", (void *)n_prep_status}, {"nativePrepSkip", "()V", (void *)n_prep_skip}};
    if ((*e)->RegisterNatives(e, c, pm, sizeof pm / sizeof *pm)) { (*e)->ExceptionClear(e); LOG("the app's Java side has no \"Compiling shaders\" screen: a shader preparation holds the game behind its last picture"); }
    static const JNINativeMethod bm[] = {{"nativePeekPath", "([JI)[B", (void *)n_peek_path}, {"nativeMainBuild", "()Ljava/lang/String;", (void *)n_main_build}};   // the bottom screen's
    if ((*e)->RegisterNatives(e, c, bm, sizeof bm / sizeof *bm)) { (*e)->ExceptionClear(e); LOG("the app's Java side has no bottom-screen reads (nativePeekPath)"); }
    static const JNINativeMethod bs[] = {{"nativeBottomSurface", "(Landroid/view/Surface;)V", (void *)n_bottom_surface}, {"nativeBottomTap", "()V", (void *)n_bottom_tap}};   // the lower screen's surface (front_bot.inc)
    static const JNINativeMethod bt[] = {{"nativeBottomTapAt", "(FF)V", (void *)n_bottom_tap_at}};   // a tap's place (12-13: tap to select); an older Java side has only nativeBottomTap
    static const JNINativeMethod bh[] = {{"nativeBottomTouch", "(IFF)Z", (void *)n_bottom_touch}};   // a finger down, moved, up (12-23: the map's zoom slider and buttons)
    if ((*e)->RegisterNatives(e, c, bh, 1)) (*e)->ExceptionClear(e);
    if ((*e)->RegisterNatives(e, c, bs, sizeof bs / sizeof *bs)) { (*e)->ExceptionClear(e); LOG("the app's Java side has no lower screen surface (nativeBottomSurface)"); }
    if ((*e)->RegisterNatives(e, c, bt, sizeof bt / sizeof *bt)) { (*e)->ExceptionClear(e); LOG("the app's Java side has no lower screen tap place (nativeBottomTapAt)"); }
    g_gp = (*e)->NewGlobalRef(e, c);
    void dm_haptics_android_init(JavaVM *vm, jclass cls, JNIEnv *e); dm_haptics_android_init(g_app->activity->vm, g_gp, e);
    (*e)->CallStaticVoidMethod(e, g_gp, (*e)->GetStaticMethodID(e, g_gp, "start", "(Landroid/app/Activity;)V"), act);
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); }
}
// The app's version and this game's host's on one line (app_version.h): whether the game runs the runtime the app came with, or a host an older update packed
static void log_app_version(void) {
    JNIEnv *e = g_env; jobject act = g_app->activity->clazz; char app[64] = "";
#define JOK(x) ((x) && !(*e)->ExceptionCheck(e))   // each step only after the one before it gave something and left no exception pending
    jclass ac = (*e)->GetObjectClass(e, act);
    jmethodID m = (*e)->GetMethodID(e, ac, "getPackageManager", "()Landroid/content/pm/PackageManager;");
    jobject pm = JOK(m) ? (*e)->CallObjectMethod(e, act, m) : NULL;
    m = JOK(pm) ? (*e)->GetMethodID(e, ac, "getPackageName", "()Ljava/lang/String;") : NULL;
    jobject pn = JOK(m) ? (*e)->CallObjectMethod(e, act, m) : NULL;
    m = JOK(pn) ? (*e)->GetMethodID(e, (*e)->GetObjectClass(e, pm), "getPackageInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;") : NULL;
    jobject pi = JOK(m) ? (*e)->CallObjectMethod(e, pm, m, pn, 0) : NULL;
    jfieldID f = JOK(pi) ? (*e)->GetFieldID(e, (*e)->GetObjectClass(e, pi), "versionName", "Ljava/lang/String;") : NULL;
    jstring vn = JOK(f) ? (jstring)(*e)->GetObjectField(e, pi, f) : NULL;
#undef JOK
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionClear(e); vn = NULL; }
    if (vn) { const char *u = (*e)->GetStringUTFChars(e, vn, NULL); if (u) { snprintf(app, sizeof app, "%s", u); (*e)->ReleaseStringUTFChars(e, vn, u); } }
    const char *dm_build_commit(void); const char *host = dm_build_commit(); int same = host_matches_app(host, app);
    LOG("versions: the app %s, this game's host %s%s", *app ? app : "not recorded", host, same > 0 ? ": one build" : same < 0 ? "" :
        ": a host built by another DroidPlay than the app, so the app's runtime fixes reach this game once its host is built again (Update games in DroidPlay for Windows and Linux)");
}
static void gamepad_reset(void) {   // the app went away: nothing stays held
    if (g_gp) { JNIEnv *e = g_env; (*e)->CallStaticVoidMethod(e, g_gp, (*e)->GetStaticMethodID(e, g_gp, "reset_", "()V")); if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e); }
    g_pad_btn = 0; memset(g_axis, 0, sizeof g_axis); pad_now(0);
}
// DM_PAD_ABXY: how a controller's A, B, X and Y keys become the Switch's. position (the default): by where the button sits, as Android names them after an Xbox pad
// (A bottom, B right, X left, Y top), so the Switch's A is the right-hand button. label: A to A and so on, for a controller whose firmware already gives those keys
// Nintendo's labels: a Retroid Pocket G2 in its "Retro" layout sends BUTTON_A from its right button, which position turned into the Switch's B (droidplay-core#247)
static int abxy_label(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_PAD_ABXY"); v = e && !strcmp(e, "label"); } return v; }
static uint64_t face_button(int32_t code) {
    int i = code == AKEYCODE_BUTTON_A ? 0 : code == AKEYCODE_BUTTON_B ? 1 : code == AKEYCODE_BUTTON_X ? 2 : code == AKEYCODE_BUTTON_Y ? 3 : -1;
    if (i < 0) return 0;
    static const uint64_t pos[] = {DM_BTN_B, DM_BTN_A, DM_BTN_Y, DM_BTN_X}, lab[] = {DM_BTN_A, DM_BTN_B, DM_BTN_X, DM_BTN_Y};
    static const char *const name[] = {"BUTTON_A", "BUTTON_B", "BUTTON_X", "BUTTON_Y"}, *const spos[] = {"B", "A", "Y", "X"}, *const slab[] = {"A", "B", "X", "Y"};
    int label = abxy_label(); static int said;   // each key's mapping said once, so a player's log shows which button became which
    if (!(said >> i & 1)) { said |= 1 << i; LOG("controller: Android's %s is the Switch's %s (by %s; DM_PAD_ABXY=%s maps by %s)", name[i], label ? slab[i] : spos[i],
                                                  label ? "label" : "position", label ? "position" : "label", label ? "position" : "label"); }
    return label ? lab[i] : pos[i];
}
static uint64_t key_button(int32_t code) {
    uint64_t f = face_button(code); if (f) return f;   // A, B, X and Y: by position or by label (DM_PAD_ABXY)
    switch (code) {
        case AKEYCODE_BUTTON_L1: return DM_BTN_L; case AKEYCODE_BUTTON_R1: return DM_BTN_R; case AKEYCODE_BUTTON_L2: return DM_BTN_ZL; case AKEYCODE_BUTTON_R2: return DM_BTN_ZR;
        case AKEYCODE_BUTTON_THUMBL: return DM_BTN_LS; case AKEYCODE_BUTTON_THUMBR: return DM_BTN_RS; case AKEYCODE_BUTTON_START: return DM_BTN_PLUS; case AKEYCODE_BUTTON_SELECT: return DM_BTN_MINUS;
        case AKEYCODE_DPAD_LEFT: return DM_BTN_LEFT; case AKEYCODE_DPAD_UP: return DM_BTN_UP; case AKEYCODE_DPAD_RIGHT: return DM_BTN_RIGHT; case AKEYCODE_DPAD_DOWN: return DM_BTN_DOWN;
        default: return 0;
    }
}
static int32_t ax(float v) { if (v > -0.12f && v < 0.12f) v = 0; return (int32_t)(v * DM_STICK_MAX); }
// A controller in the pause menu: the popup that draws it takes no keys (not focusable), so they come here and go to Gamepad.menuKey. MK_*: its codes.
// Each press counts once, a direction from the D-pad, the hat or the left stick; A (the Switch's, after DM_PAD_ABXY) chooses and B closes
enum { MK_TOGGLE, MK_UP, MK_DOWN, MK_LEFT, MK_RIGHT, MK_OK, MK_BACK };
static void menu_key(int k) {
    static jmethodID m; JNIEnv *e = g_env; if (!g_gp) return;
    if (!m) m = (*e)->GetStaticMethodID(e, g_gp, "menuKey", "(I)V");
    if (m) (*e)->CallStaticVoidMethod(e, g_gp, m, (jint)k);
    if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
}
static void menu_nav(uint64_t b) {
    static uint64_t was;
    if (g_axis[1] > DM_STICK_MAX / 2) b |= DM_BTN_UP; else if (g_axis[1] < -DM_STICK_MAX / 2) b |= DM_BTN_DOWN;
    if (g_axis[0] > DM_STICK_MAX / 2) b |= DM_BTN_RIGHT; else if (g_axis[0] < -DM_STICK_MAX / 2) b |= DM_BTN_LEFT;
    uint64_t down = b & ~was; was = b;   // followed while the menu is closed too: what is held as it opens is not a press in it
    if (atomic_load(&g_prep) && !atomic_load(&g_menu) && (down & DM_BTN_B)) vkb_prep_skip();   // B skips the shader preparation (its screen says so)
    if (!atomic_load(&g_menu)) return;
    if (down & DM_BTN_UP) menu_key(MK_UP); if (down & DM_BTN_DOWN) menu_key(MK_DOWN); if (down & DM_BTN_LEFT) menu_key(MK_LEFT); if (down & DM_BTN_RIGHT) menu_key(MK_RIGHT);
    if (down & DM_BTN_A) menu_key(MK_OK); if (down & DM_BTN_B) menu_key(MK_BACK);
}
static int32_t on_input(struct android_app *app, AInputEvent *ev) {
    (void)app;
    if (atomic_load(&g_state) != ST_GAME) return 0;
    int src = AInputEvent_getSource(ev);
    if (AInputEvent_getType(ev) == AINPUT_EVENT_TYPE_KEY) {
        int32_t code = AKeyEvent_getKeyCode(ev); uint64_t b = key_button(code);
        // a controller's Mode key (its logo or home button, where Android passes it on) and a Menu key open and close the pause menu
        if (code == AKEYCODE_BUTTON_MODE || code == AKEYCODE_MENU) {
            if (AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_DOWN && !AKeyEvent_getRepeatCount(ev)) menu_key(MK_TOGGLE);
            return 1;
        }
        // a controller's Back key (some send it for B or for their back / select button) is B: left to Android, Back closes the activity and the game with it, unsaved.
        // The phone's own Back (gesture or key, a keyboard source) keeps doing that, except with the pause menu open: there it resumes, as B does
        if (!b && code == AKEYCODE_BACK && (src & AINPUT_SOURCE_GAMEPAD) != AINPUT_SOURCE_GAMEPAD) {
            static int back_menu;   // the key-up of a Back that closed the menu is the menu's too
            if (AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_DOWN) { back_menu = atomic_load(&g_menu); if (back_menu && !AKeyEvent_getRepeatCount(ev)) menu_key(MK_BACK); }
            if (back_menu) { if (AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_UP) back_menu = 0; return 1; }
        }
        if (!b && code == AKEYCODE_BACK && (src & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD) b = DM_BTN_B;
        if (!b) return 0;
        if (AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_DOWN) g_pad_btn |= b; else if (AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_UP) g_pad_btn &= ~b;
        g_ctl_used = 1; pad_now(g_pad_btn | g_hat); menu_nav(g_pad_btn | g_hat); return 1;
    }
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION) return 0;
    if (src & AINPUT_SOURCE_JOYSTICK) {
        g_axis[0] = ax(AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_X, 0)); g_axis[1] = -ax(AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_Y, 0));
        // the right stick on Z / RZ (Android's key layouts for known controllers), else on RX / RY (a controller Android has no layout for)
        float zx = AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_Z, 0), zy = AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_RZ, 0);
        if (!ax(zx) && !ax(zy)) { zx = AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_RX, 0); zy = AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_RY, 0); }
        g_axis[2] = ax(zx); g_axis[3] = -ax(zy);
        float hx = AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_HAT_X, 0), hy = AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_HAT_Y, 0);
        uint64_t b = g_pad_btn;   // a D-pad that sends keys stays held while a stick moves (its directions are in g_pad_btn); a hat's are added below
        if (hx < -0.5f) b |= DM_BTN_LEFT; if (hx > 0.5f) b |= DM_BTN_RIGHT; if (hy < -0.5f) b |= DM_BTN_UP; if (hy > 0.5f) b |= DM_BTN_DOWN;
        // analog triggers on LTRIGGER / RTRIGGER, or BRAKE / GAS (Xbox controllers over Bluetooth, among others)
        float lt = fmaxf(AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_LTRIGGER, 0), AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_BRAKE, 0));
        float rt = fmaxf(AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_RTRIGGER, 0), AMotionEvent_getAxisValue(ev, AMOTION_EVENT_AXIS_GAS, 0));
        if (lt > 0.5f) b |= DM_BTN_ZL; else if (!(g_pad_btn & DM_BTN_ZL)) b &= ~(uint64_t)DM_BTN_ZL;
        if (rt > 0.5f) b |= DM_BTN_ZR; else if (!(g_pad_btn & DM_BTN_ZR)) b &= ~(uint64_t)DM_BTN_ZR;
        g_hat = b & ~g_pad_btn;   // the hat's directions and the analog triggers, which the next key event's state keeps
        g_ctl_used = 1; pad_now(b); menu_nav(b); return 1;
    }
    if (src & AINPUT_SOURCE_TOUCHSCREEN) {   // the touch points as fractions of the window (the 16:9 picture once it is drawn)
        if (atomic_load(&g_menu)) return 1;
        int act = AMotionEvent_getAction(ev) & AMOTION_EVENT_ACTION_MASK, up = AMotionEvent_getAction(ev) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
        size_t n = AMotionEvent_getPointerCount(ev); dm_touch t[16]; int k = 0;
        float w = (float)ANativeWindow_getWidth(g_app->window), h = (float)ANativeWindow_getHeight(g_app->window);
        if (act != AMOTION_EVENT_ACTION_UP && act != AMOTION_EVENT_ACTION_CANCEL)
            for (size_t i = 0; i < n && k < 16; i++) {
                if (act == AMOTION_EVENT_ACTION_POINTER_UP && (int)i == up) continue;
                float x = AMotionEvent_getX(ev, i) / w, y = AMotionEvent_getY(ev, i) / h;
                t[k++] = (dm_touch){(uint32_t)AMotionEvent_getPointerId(ev, i) & 15, x < 0 ? 0 : x > 0.999f ? 0.999f : x, y < 0 ? 0 : y > 0.999f ? 0.999f : y};
            }
        dm_touch_set(t, k); return 1;
    }
    return 0;
}

// ---------- Lifecycle ----------
static int g_started, g_job;
// A start on a DM_VK_DRIVER driver counts as good (vk_driver.c vk_driver_ok) after 120 presented frames or 30 s of the game, or once the self test's picture check has drawn
// on it, so a crash or hang before then makes the next start skip the driver once. A driver's first start compiles the game's pipelines with the status screen up, for over a
// minute in Brilliant Diamond: that is not a failure, and so a hang in the driver after 30 s counts as good too (the records can't tell the two apart)
static void driver_proven(void) {
    static int done; static uint64_t t0; int st = atomic_load(&g_state);
    if (done) return;
    if (st == ST_PASS && g_demo_frames) { done = 1; vk_driver_ok(); return; }   // (ST_PASS comes once before the picture check too, when the self test passes)
    if (st != ST_GAME) return;
    if (!t0) t0 = mono_ns();
    if (atomic_load(&g_frames) >= 120 || mono_ns() - t0 >= 30000000000ull) { done = 1; vk_driver_ok(); }
}
static void on_cmd(struct android_app *app, int32_t cmd) {
    int game = atomic_load(&g_state) == ST_GAME;
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (g_job) break;   // an Oodle job shows nothing and started without a window (android_main)
            // a window that comes back (Home and back to the game) has a new swapchain with nothing in it: the newest frame is shown again, which a game held by the
            // pause menu would not do itself (the picture behind the menu stayed black until Resume)
            if (app->window) { if (g_started) { vk_window_up(app->window); g_shown = 0; } else vk_window_first(app->window); }
            if (!g_started) { g_started = 1; start_host(); gamepad_start(); }
            break;
        case APP_CMD_TERM_WINDOW: vk_window_down(); break;
        case APP_CMD_GAINED_FOCUS: if (game) dm_focus_set(1); break;
        case APP_CMD_LOST_FOCUS: gamepad_reset(); if (game) dm_focus_set(2); break;
        case APP_CMD_PAUSE: vkb_pipeline_cache_save(); atomic_store(&g_bg, 1); if (game) { dm_focus_set(3); hold_sync(); } break;
        case APP_CMD_RESUME: atomic_store(&g_bg, 0); if (game) { hold_sync(); dm_focus_set(1); } break;   // the audio stays suspended under an open pause menu
        default: break;
    }
}

void android_main(struct android_app *app) {
    g_app = app;
    snprintf(g_ext, sizeof g_ext, "%s", app->activity->externalDataPath ? app->activity->externalDataPath : app->activity->internalDataPath);
    snprintf(g_int, sizeof g_int, "%s", app->activity->internalDataPath);
    snprintf(g_game, sizeof g_game, "%s/games/%s", g_ext, DM_GAME_ID);
    mkdirs(g_ext); mkdirs(g_int);
    char lp[620]; snprintf(lp, sizeof lp, "%s/log.txt", g_ext); int kept = keep_prev(lp);   // the previous start's log (prev_file.h), before log_reader truncates it
    log_start();
    LOG("DroidPlay on Android: %s (%s), files %s, internal %s", DM_GAME_NAME, DM_GAME_ID, g_game, g_int);   // a log's first line
    env_file(g_ext, "env.txt", 1); env_file(g_game, "launcher.txt", 0); env_file(g_game, "defaults.txt", 0);
    {   // and its dumps, before the host opens them: the frame table, and each audio output's PCM (<file>, <file>.<N>)
        kept += keep_prev(getenv("DM_NVN_TSV")); const char *ad = getenv("DM_AUDIO_DUMP");
        if (ad && *ad) { kept += keep_prev(ad); for (int i = 1; i < 8; i++) { char p[1024]; snprintf(p, sizeof p, "%s.%d", ad, i); kept += keep_prev(p); } }
        if (kept) LOG("the previous start's log and dumps: %d file%s kept beside the new ones, with .prev before the extension (log.prev.txt)", kept, kept == 1 ? "" : "s");
    }
    vk_driver_dirs(g_ext, g_int);   // DM_VK_DRIVER: a driver beside env.txt, run from a copy in the internal files
    vk_driver_game(g_game, DM_GAME_ID);   // and its start records: games/<title ID>/vk_driver_result.txt
    vk_start_game(g_game);   // and vk_start.txt, whatever driver runs
    // An Oodle job (DM_OODLE_JOB: hle_oodle.c decodes before nnMain and exits; scripts/android_oodle.py) draws nothing, so it starts now, not at the first window. A build
    // starts it on a phone nobody is watching, and with the screen off or locked the activity gets no window until someone wakes and unlocks it: Pokémon Legends: Z-A's
    // jobs, sent after a long build on Windows, waited the build's 600 s each with nothing in log.txt past the settings (issues #403, #415)
    const char *job = getenv("DM_OODLE_JOB");
    if (job && *job) { g_job = g_started = 1; LOG("Oodle job: started without waiting for a window"); start_host(); }
    (*app->activity->vm)->AttachCurrentThread(app->activity->vm, &g_env, NULL);
    log_app_version();
    app->onAppCmd = on_cmd; app->onInputEvent = on_input;
    // The screen stays on while the game's window is up, as the launcher's does: Android counts only its own input events as activity, so a cutscene, a game
    // played with a controller the system does not see, or a run driven by DM_KEYS (input the host feeds the game itself) let it turn off at the screen timeout
    ANativeActivity_setWindowFlags(app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
    for (;;) {
        int events; struct android_poll_source *src;
        int game = atomic_load(&g_state) == ST_GAME || atomic_load(&g_state) == ST_DEMO;
        while (ALooper_pollOnce(g_sc ? (game ? 4 : 100) : -1, NULL, &events, (void **)&src) >= 0) {
            if (src) src->process(app, src);
            if (app->destroyRequested) { vk_window_down(); (*app->activity->vm)->DetachCurrentThread(app->activity->vm); _exit(0); }
            if (g_sc) break;
        }
        if (!frame_draw()) status_draw();
        driver_proven(); vk_start_tick();
    }
}
