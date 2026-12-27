// Prepare: the player's own game file (a .nup) made ready on the device itself, by dm/android/prep/warp_prep.py in processes of its own. A foreground service, so that the
// screen may go off or another app come up; the start screen (WarpHome.java) shows how far it is. What is made lies in games/.prepare until it is whole, then moves into the
// game's folder at once. Stopped halfway (cancelled, the battery empty), that folder stays and the next start goes on from it.
// The game file itself is never copied: most of it is read where it lies while the game runs (Edition.prepare, DM_ROMFS_DUMP).
package org.nxnative.android;

import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Build;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.PowerManager;
import android.util.Log;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONObject;

public final class WarpPrepare extends Service {
    static final String DUMP = "dump_uri", HALF = "prepare_uri", TAG = "nxnative"; static final int NOTE = 41;
    static volatile boolean running, cancelled; static volatile String said = ""; static volatile int permille, pid; static volatile WarpHome home;   // home: the start screen that shows it
    static SharedPreferences prefs(Context c) { return c.getSharedPreferences("app", Context.MODE_PRIVATE); }
    static File half(Context c) { return new File(c.getExternalFilesDir(null), "games/.prepare"); }
    static Uri halfway(Context c) { String u = prefs(c).getString(HALF, null); return u != null && half(c).isDirectory() ? Uri.parse(u) : null; }   // the file of a preparation that is not finished

    static void start(Context c, Uri u) {
        if (running) return; running = true; cancelled = false; said = "Starting\u2026"; permille = 0; String was = prefs(c).getString(HALF, null);
        if (was != null && !was.equals(u.toString())) letGo(c, was); prefs(c).edit().putString(HALF, u.toString()).commit();
        try { c.startForegroundService(new Intent(c, WarpPrepare.class).setData(u)); } catch (RuntimeException e) { running = false; Log.w(TAG, "prepare: " + e); }
    }
    static void cancel() { cancelled = true; int p = pid; if (p > 0) WarpSpawn.stop(p); }
    static void letGo(Context c, String uri) {   // the read grant of a file no longer needed
        SharedPreferences p = prefs(c); if (uri == null || uri.equals(p.getString(DUMP, null)) || uri.equals(p.getString(WarpImport.URI, null))) return;
        try { c.getContentResolver().releasePersistableUriPermission(Uri.parse(uri), Intent.FLAG_GRANT_READ_URI_PERMISSION); } catch (SecurityException e) { }
    }

    @Override public IBinder onBind(Intent i) { return null; }
    @Override public int onStartCommand(final Intent i, int flags, int id) {
        NotificationManager nm = getSystemService(NotificationManager.class); nm.createNotificationChannel(new NotificationChannel("prepare", "Preparing the game", NotificationManager.IMPORTANCE_LOW));
        if (Build.VERSION.SDK_INT >= 29) startForeground(NOTE, note(), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC); else startForeground(NOTE, note());
        if (i == null || i.getData() == null || pid != 0) { if (pid == 0) { running = false; stopSelf(); } return START_NOT_STICKY; }
        pid = -1;
        new Thread(new Runnable() { public void run() {
            PowerManager.WakeLock w = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "warpstar:prepare"); w.acquire(6 * 3600 * 1000L); String bad;
            try { bad = work(i.getData()); } catch (Throwable e) { Log.w(TAG, "prepare: " + e, e); bad = cancelled ? "" : "Preparing stopped: " + (e.getMessage() != null ? e.getMessage() : e.toString()); }
            w.release(); pid = 0; running = false; final String b = bad; stopForeground(STOP_FOREGROUND_REMOVE); stopSelf(); WarpHome h = home; if (h != null) h.prepared(b);
        } }, "prepare").start();
        return START_NOT_STICKY;
    }
    long shown; int at = -1;
    void say(String s, int k) {
        said = s; permille = k; WarpHome h = home; if (h != null) h.l.ui.post(h.tick);
        long t = android.os.SystemClock.elapsedRealtime(); if (k / 10 != at && t - shown > 2000) { shown = t; at = k / 10; getSystemService(NotificationManager.class).notify(NOTE, note()); }
    }
    Notification note() {
        return new Notification.Builder(this, "prepare").setSmallIcon(android.R.drawable.stat_sys_download).setContentTitle("Preparing the game").setContentText(said.split("\n")[0]).setProgress(1000, permille, permille == 0).setOngoing(true).setOnlyAlertOnce(true)
            .setContentIntent(PendingIntent.getActivity(this, 0, new Intent(this, Launcher.class).setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)).build();
    }

    // null: done. "": cancelled. Else what went wrong, for the player
    String work(Uri u) throws Exception {
        File tools = tools(), dst = half(this); String lib = getApplicationInfo().nativeLibraryDir; dst.mkdirs(); String bad = null; boolean done = false;
        ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo(); getSystemService(ActivityManager.class).getMemoryInfo(m); long gb = m.totalMem >> 30;
        int procs = Math.max(1, Math.min(Runtime.getRuntime().availableProcessors() - 1, gb >= 13 ? 7 : gb >= 9 ? 5 : gb >= 6 ? 3 : 2));   // each takes up to half a GB
        ParcelFileDescriptor[] o = ParcelFileDescriptor.createPipe(); int code;
        try (ParcelFileDescriptor f = getContentResolver().openFileDescriptor(u, "r"); ParcelFileDescriptor err = ParcelFileDescriptor.open(new File(dst, "log.txt"), ParcelFileDescriptor.MODE_CREATE | ParcelFileDescriptor.MODE_WRITE_ONLY | ParcelFileDescriptor.MODE_TRUNCATE)) {
            if (f == null) return "The game file can't be opened. Pick it again.";
            String[] argv = {lib + "/libwarp_py.so", tools + "/warp_prep.py", "prepare", "3", dst.getPath(), lib + "/libdmsh_xlate.so", "" + procs};
            String[] env = {"PYTHONHOME=" + tools, "PYTHONDONTWRITEBYTECODE=1", "PYTHONUTF8=1", "LD_LIBRARY_PATH=" + lib, "HOME=" + getFilesDir(), "TMPDIR=" + getCacheDir(), "PATH=/system/bin"};
            int p = WarpSpawn.start(argv, env, f.getFd(), o[1].getFd(), err.getFd()); o[1].close(); if (p < 0) throw new IOException("start " + p);
            pid = p; if (cancelled) WarpSpawn.stop(p);
        } catch (SecurityException | java.io.FileNotFoundException e) { o[0].close(); return "The game file was moved or deleted. Pick it again."; }
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new ParcelFileDescriptor.AutoCloseInputStream(o[0]), StandardCharsets.UTF_8))) {
            for (String s; (s = r.readLine()) != null; ) try { JSONObject j = new JSONObject(s); if (j.has("error")) bad = j.getString("error"); else { done |= j.optBoolean("done"); say(j.optString("say"), j.optInt("k")); } } catch (org.json.JSONException e) { Log.i(TAG, "prepare: " + s); }
        }
        code = WarpSpawn.join(pid); Log.i(TAG, "prepare: ended " + code + (bad != null ? ": " + bad : ""));
        if (cancelled) return ""; if (bad != null) return bad; if (!done) return "Preparing stopped early (" + code + "). Press Continue: it goes on where it stopped.";
        String id; try (InputStream in = getAssets().open("autoplay")) { byte[] b = new byte[16]; int n = in.read(b); id = new String(b, 0, n, StandardCharsets.US_ASCII); }
        File game = new File(getExternalFilesDir(null), "games/" + id), old = new File(getExternalFilesDir(null), "games/.import"); Launcher.deleteTree(old); old.mkdirs(); game.mkdirs(); new File(dst, "log.txt").delete();
        WarpImport.moveIn(dst, game, old); SharedPreferences p = prefs(this); String was = p.getString(DUMP, null), img = p.getString(WarpImport.URI, null);
        p.edit().putString(DUMP, u.toString()).remove(WarpImport.URI).remove(HALF).commit(); letGo(this, was); letGo(this, img); WarpImport.settings(this, game); Launcher.deleteTree(old); Launcher.deleteTree(dst); return null;
    }

    File tools() throws IOException {   // assets/prep.zip, unpacked once per version of the app (Python reads its files from a folder)
        long v = 0; try { v = getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime; } catch (Exception e) { }
        File all = new File(getFilesDir(), "prep"), d = new File(all, "" + v), t = new File(all, "part"); if (new File(d, "warp_prep.py").isFile()) return d;
        said = "Getting ready\u2026"; Launcher.deleteTree(all); byte[] b = new byte[1 << 16]; String root = t.getCanonicalPath() + File.separator;
        try (ZipInputStream z = new ZipInputStream(new java.io.BufferedInputStream(getAssets().open("prep.zip")))) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                File f = new File(t, e.getName()); if (e.isDirectory() || !f.getCanonicalPath().startsWith(root)) continue; f.getParentFile().mkdirs();
                try (FileOutputStream w = new FileOutputStream(f)) { for (int k; (k = z.read(b)) > 0; ) w.write(b, 0, k); }
            }
        }
        if (!t.renameTo(d)) throw new IOException("can't write " + d); return d;
    }
}
