// Which app this is: assets/edition (build_apk.py --edition single|dual). Without the file: dual, the lower screen used where a device has one.
// Also the game's start-up environment that only Java can give: called by GameActivity before its native code starts, in the game's own process.
package org.nxnative.android;

import android.content.Context;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.system.Os;
import java.io.IOException;
import java.io.InputStream;

final class Edition {
    static boolean single(Context c) {
        try (InputStream in = c.getAssets().open("edition")) { return in.read() == 's'; } catch (IOException none) { return false; }
    }
    static boolean oneGame(Context c) { try (InputStream in = c.getAssets().open("appname")) { return true; } catch (IOException none) { return false; } }   // an app of its own name (build_apk.py --autoplay)
    // The graphics driver that comes with the app (build_apk.py --driver: an open Turnip, assets/driver/<name>.so), copied beside env.txt, where the host looks for one. Qualcomm's own
    // crashes in this game's compute shaders (libllvm-qgl.so). Only an Adreno takes it, and a driver of the player's own (the one defaults.txt names) goes first
    static String driver(Context c) {
        try {
            String[] all = c.getAssets().list("driver"); if (all == null || all.length == 0 || !new java.io.File("/dev/kgsl-3d0").exists()) return null;
            java.io.File f = new java.io.File(c.getExternalFilesDir(null), all[0]); long v = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).lastUpdateTime; android.content.SharedPreferences p = c.getSharedPreferences("app", Context.MODE_PRIVATE);
            if (f.isFile() && p.getLong("driver_of", 0) == v) return all[0];
            java.io.File t = new java.io.File(f.getPath() + ".part"); try (InputStream in = c.getAssets().open("driver/" + all[0]); java.io.FileOutputStream o = new java.io.FileOutputStream(t)) { byte[] b = new byte[1 << 16]; for (int k; (k = in.read(b)) > 0; ) o.write(b, 0, k); }
            if (!t.renameTo(f)) throw new IOException("rename"); p.edit().putLong("driver_of", v).commit(); return all[0];
        } catch (Exception e) { android.util.Log.w(Launcher.TAG, "driver: " + e); return null; }
    }
    // The pipelines the game was seen to use (build_apk.py --lists: the host's own lists, pipeline.cache.keys4 and .ckeys1: shader keys and draw states, nothing of the game's), for a
    // device that has not learned them by play: they are then built behind the "Compiling shaders" screen of the first start, not in the middle of the first races
    static void lists(Context c) {
        try {
            String[] all = c.getAssets().list("lists"); if (all == null || all.length == 0) return; String id; try (InputStream in = c.getAssets().open("autoplay")) { byte[] b = new byte[16]; int k = in.read(b); id = new String(b, 0, k, "US-ASCII"); }
            java.io.File d = new java.io.File(c.getFilesDir(), "cache/" + id); d.mkdirs(); byte[] b = new byte[1 << 16];
            for (String n : all) {
                java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream(); try (InputStream in = c.getAssets().open("lists/" + n)) { for (int k; (k = in.read(b)) > 0; ) o.write(b, 0, k); }
                java.io.File f = new java.io.File(d, n), t = new java.io.File(d, n + ".part"); if (f.length() >= o.size() * 3L / 4) continue;   // this device's own is as good by now
                try (java.io.FileOutputStream w = new java.io.FileOutputStream(t)) { o.writeTo(w); } t.renameTo(f);
            }
        } catch (Exception e) { android.util.Log.w(Launcher.TAG, "lists: " + e); }
    }
    static void prepare(Context c) {
        lists(c);
        try {
            String own = Launcher.readKeys(new java.io.File(c.getExternalFilesDir(null), "env.txt")).get("DM_VK_DRIVER");   // the player's choice there wins
            if (own == null && !new java.io.File(c.getExternalFilesDir(null), "turnipz05.so").isFile()) { String d = driver(c); if (d != null) Os.setenv("DM_VK_DRIVER", d, true); }
        } catch (Exception e) { android.util.Log.w(Launcher.TAG, "driver: " + e); }
        try {
            if (single(c)) { Os.setenv("DM_BOTTOM_SCREEN", "0", true); Os.setenv("DM_BOT_WATCH", "1", true); }   // everything on the one screen; the game's screens still told apart, for the X button's spin
            android.content.SharedPreferences p = c.getSharedPreferences("app", Context.MODE_PRIVATE); String d = p.getString(WarpPrepare.DUMP, null), u = p.getString(WarpImport.URI, null);
            if (d != null) {   // prepared on the device: the index in the game's folder, most files in the player's own .nup (dm/host/romfs_image.h IMG_ENT_DUMP)
                String id; try (InputStream in = c.getAssets().open("autoplay")) { byte[] b = new byte[16]; int k = in.read(b); id = new String(b, 0, k, "US-ASCII"); }
                ParcelFileDescriptor f = c.getContentResolver().openFileDescriptor(Uri.parse(d), "r"); if (f == null) return; long n = f.getStatSize();
                Os.setenv("DM_ROMFS_DUMP", "fd:" + f.detachFd() + ":0:" + n, true); Os.setenv("DM_ROMFS", new java.io.File(c.getExternalFilesDir(null), "games/" + id + "/RomFS.img").getPath(), true); return;
            }
            if (u == null) return;
            ParcelFileDescriptor f = c.getContentResolver().openFileDescriptor(Uri.parse(u), "r"); if (f == null) return;
            long n = f.getStatSize(); Os.setenv("DM_ROMFS", "fd:" + f.detachFd() + ":0:" + n, true);   // open as long as the process lives
        } catch (Exception e) { android.util.Log.w(Launcher.TAG, "start: " + e); }
    }
}
