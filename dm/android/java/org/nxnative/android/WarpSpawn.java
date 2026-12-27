// Prepare's program, started with the picked file open as its descriptor 3 (dm/android/prep/warp_spawn.c)
package org.nxnative.android;

final class WarpSpawn {
    static { System.loadLibrary("warp_spawn"); }
    static native int start(String[] argv, String[] env, int in, int out, int err);   // → process ID, or -errno
    static native int join(int pid);
    static native void stop(int pid);   // it and everything it started
}
