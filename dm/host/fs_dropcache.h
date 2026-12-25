// Drops the page cache of bytes just read from a file (posix_fadvise DONTNEED), so the game's data and the translated shaders do not pile up as file cache.
// Why: the AYN Thor's low memory killer (Qualcomm's lmkd, "nstrat") kills apps when the FREE memory outside the Movable zone falls under about 805 MB
// (boost 4 x (high + protection) pages), and it does not count file cache it could reclaim. Kirby Air Riders' start reads gigabytes (5.9 GB of cache with
// 180 MB free), and lmkd killed 300-400 processes in its first two minutes (the launchers, CocoonShell, Tailscale: restarting and killed again).
// DM_FS_DROPCACHE=0 keeps the cache (the old behaviour). Reads under DM_FS_DROPCACHE_MIN bytes (default 64 KB) keep theirs: small headers the game reads
// again and again stay cached. Only Linux/Android has posix_fadvise; elsewhere this does nothing.
#pragma once
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdatomic.h>

static inline void fs_dropcache(int fd, int64_t off, int64_t len) {
#if defined(__ANDROID__) || defined(__linux__)
    static int on = -1; static int64_t min = 65536;
    if (on < 0) { const char *e = getenv("DM_FS_DROPCACHE"); const char *m = getenv("DM_FS_DROPCACHE_MIN"); if (m) min = atoll(m); on = e ? atoi(e) != 0 : 1; }
    if (!on || fd < 0 || len < min) return;
    posix_fadvise(fd, (off_t)off, (off_t)len, POSIX_FADV_DONTNEED);
#else
    (void)fd; (void)off; (void)len;
#endif
}
