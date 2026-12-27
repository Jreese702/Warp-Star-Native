// Starting Prepare's program with the picked file already open (WarpSpawn.java): Java's ProcessBuilder closes every descriptor, and the file has no path the app may open.
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

// argv and env as they are; the child gets out as its output, err as its error output, and in as descriptor 3. → its process ID (also its group's), or -errno
JNIEXPORT jint JNICALL Java_org_nxnative_android_WarpSpawn_start(JNIEnv *e, jclass k, jobjectArray ja, jobjectArray jv, jint in, jint outfd, jint errfd) {
    (void)k; jsize na = (*e)->GetArrayLength(e, ja), nv = (*e)->GetArrayLength(e, jv); char **a = calloc(na + 1, sizeof *a), **v = calloc(nv + 1, sizeof *v);
    for (jsize i = 0; i < na + nv; i++) {
        jstring s = (*e)->GetObjectArrayElement(e, i < na ? ja : jv, i < na ? i : i - na); const char *c = (*e)->GetStringUTFChars(e, s, NULL);
        *(i < na ? &a[i] : &v[i - na]) = strdup(c); (*e)->ReleaseStringUTFChars(e, s, c); (*e)->DeleteLocalRef(e, s);
    }
    pid_t p = fork();
    if (!p) {   // only async-signal-safe calls from here: the app has other threads
        setpgid(0, 0); int i3 = fcntl(in, F_DUPFD, 1000), o3 = fcntl(outfd, F_DUPFD, 1000), e3 = fcntl(errfd, F_DUPFD, 1000);
        dup2(i3, 3); dup2(o3, 1); dup2(e3, 2);
        for (int f = 4; f < 1024; f++) close(f);
        sigset_t none; sigemptyset(&none); sigprocmask(SIG_SETMASK, &none, NULL); signal(SIGPIPE, SIG_DFL);
        execve(a[0], a, v); _exit(127);
    }
    int err = errno; if (p > 0) setpgid(p, p);
    for (jsize i = 0; i < na; i++) free(a[i]);
    for (jsize i = 0; i < nv; i++) free(v[i]);
    free(a); free(v); return p > 0 ? p : -err;
}
// → its exit code, 128 + the signal that ended it
JNIEXPORT jint JNICALL Java_org_nxnative_android_WarpSpawn_join(JNIEnv *e, jclass k, jint pid) {
    (void)e; (void)k; int st; while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) return 255;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
JNIEXPORT void JNICALL Java_org_nxnative_android_WarpSpawn_stop(JNIEnv *e, jclass k, jint pid) { (void)e; (void)k; if (pid > 1) kill(-pid, SIGKILL); }
