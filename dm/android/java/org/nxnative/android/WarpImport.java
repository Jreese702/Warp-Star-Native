// The start screen's Import files (WarpHome.java): the files picked in Android's own file picker, each known by its first bytes, whatever it is called.
//   the game pack (a ZIP, scripts/make_warp_pack.py): unpacked beside the game's folder first, then moved in whole, so an import cut short leaves the old one as it was.
//     What the player made stays: launcher.txt, map_view.txt, the save (internal storage).
//   the game itself (a .nup): prepared on the device (WarpPrepare.java) and read where it lies from then on. The two files above it are the way over a computer.
//   RomFS.img ("DMROMFS1"): not copied. The picker's lasting read grant is kept, and GameActivity gives the host the open file (DM_ROMFS=fd:...).
//   Lossless.dll (a Windows DLL): copied to <external files>/Lossless.dll, where front_fg.inc reads its shaders.
package org.nxnative.android;

import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.system.Os;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONObject;

final class WarpImport {
    static final int PICK = 7201; static final String URI = "romfs_uri";
    static final String[] PARTS = {"code", "spv", "font", "aoc", "icon.jpg", "control.nacp", "game.json", "cs_keys.txt"};   // all a pack may hold
    final WarpHome h; final Launcher l; volatile boolean cancel; volatile String said = ""; volatile int permille; volatile Thread work;
    WarpImport(WarpHome h) { this.h = h; l = h.l; }
    boolean busy() { return work != null || WarpPrepare.running; }
    File dir() { return new File(l.games, l.autoplayId); }
    File dll() { return new File(l.ext, "Lossless.dll"); }

    // ---------------- What is there ----------------
    boolean packReady() { return new File(dir(), "code/main.fixups.tsv").isFile() && new File(dir(), "spv").isDirectory(); }
    boolean ready() { return packReady() && romfsWhy() == null; }
    static final String NONE = "none";
    // null: the game's data is there and readable. NONE: never given. Else what is wrong with it
    String romfsWhy() {
        String d = l.app.getString(WarpPrepare.DUMP, null);
        if (d != null) return new File(dir(), "RomFS.img").isFile() ? checkDump(l, Uri.parse(d), dir()) : NONE;
        String u = l.app.getString(URI, null);
        if (u != null) return check(l, Uri.parse(u), want());
        String p = l.envFile.get("DM_ROMFS"); if (p == null) p = Launcher.readKeys(new File(dir(), "defaults.txt")).get("DM_ROMFS");
        return p != null && new File(p).canRead() || new File(dir(), "RomFS.img").canRead() || new File(dir(), "RomFS").isDirectory() ? null : NONE;
    }
    static String checkDump(Context c, Uri u, File dir) {   // the game file a prepared game reads from: still there, still the same
        long want = 0; try { want = new JSONObject(new String(Launcher.readAll(new File(dir, "game.json")), StandardCharsets.UTF_8)).optLong("dump_bytes"); } catch (Exception e) { }
        try (ParcelFileDescriptor f = c.getContentResolver().openFileDescriptor(u, "r")) {
            byte[] b = new byte[3]; if (f == null || Os.pread(f.getFileDescriptor(), b, 0, 3, 0) != 3) return "Your game file can't be opened. Pick it again.";
            return b[0] == 'N' && b[1] == 'U' && b[2] == 'P' && f.getStatSize() == want ? null : "Your game file changed since it was prepared. Pick it again.";
        } catch (Exception e) { return "Your game file was moved or deleted. Put it back, or pick it again."; }
    }
    long want() { return Launcher.romfsBytes(dir()); }   // the pack's own RomFS size; 0: no pack yet
    static String check(Context c, Uri u, long want) {
        try (ParcelFileDescriptor f = c.getContentResolver().openFileDescriptor(u, "r")) {
            if (f == null) return "RomFS.img can't be opened. Pick it again.";
            byte[] b = new byte[8]; if (Os.pread(f.getFileDescriptor(), b, 0, 8, 0) != 8 || !new String(b, StandardCharsets.US_ASCII).equals("DMROMFS1")) return "That RomFS.img isn't one made for this app.";
            if (want > 0 && f.getStatSize() != want) return "RomFS.img doesn't match the game pack: another version, or not copied completely.";
            return null;
        } catch (Exception e) { return "RomFS.img was moved or deleted. Pick it again."; }
    }
    String status() {
        boolean p = packReady(); String r = romfsWhy(); if (WarpPrepare.halfway(l) != null) return "Your game file is partly prepared. Press Continue to finish it.";
        if (!p && r == NONE) return "Nothing added yet. Pick your own game file (.nup), and this device prepares it.";
        if (l.app.getString(WarpPrepare.DUMP, null) != null) { if (r != null) return r == NONE ? "Pick your game file (.nup) again." : r; for (Launcher.Game g : l.scan()) if (g.id.equalsIgnoreCase(l.autoplayId)) return g.name + ". Ready to play. The game is read from your .nup file, so leave that where it is."; }
        if (!p) return r == null ? "RomFS.img is in. The game pack is still missing." : r + " The game pack is missing too.";
        if (r != null) return r == NONE ? "The game pack is in. RomFS.img is still missing." : r;
        for (Launcher.Game g : l.scan()) if (g.id.equalsIgnoreCase(l.autoplayId)) return g.name + (g.version != null ? " " + g.version : "") + String.format(Locale.ROOT, ", %.1f GB. Ready to play.", g.bytes / 1073741824.0);
        return "Ready to play.";
    }

    // ---------------- Frame generation: the settings screen's own choice (Launcher.define), so both show the same ----------------
    SharedPreferences prefs() { return l.getSharedPreferences("launcher_" + l.autoplayId, Context.MODE_PRIVATE); }
    boolean framegen() { String v = l.envFile.get("DM_FRAMEGEN"); return !"0".equals(v != null ? v : prefs().getString("DM_FRAMEGEN", "2")); }
    void framegen(boolean on) { prefs().edit().putString("DM_FRAMEGEN", on ? "2" : "0").apply(); }

    // ---------------- Picking ----------------
    void pick() {
        if (busy()) return;
        if (l.gameProcess() != null) { l.toast("The game is running. Close it first, then import."); return; }
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
            .putExtra(android.provider.DocumentsContract.EXTRA_INITIAL_URI, android.provider.DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", "primary:Download"));   // Downloads first: where a copied file usually is
        try { l.startActivityForResult(i, PICK); } catch (android.content.ActivityNotFoundException e) { l.toast("This device has no file picker"); }
    }
    boolean result(int req, int res, Intent data) {
        if (req != PICK) return false;
        if (res != Launcher.RESULT_OK || data == null || busy()) return true;
        final List<Uri> us = new ArrayList<>(); ClipData c = data.getClipData();
        if (c != null) for (int i = 0; i < c.getItemCount(); i++) us.add(c.getItemAt(i).getUri()); else if (data.getData() != null) us.add(data.getData());
        if (us.isEmpty()) return true;
        cancel = false; permille = 0; said = "Looking at the files…";
        work = new Thread(new Runnable() { public void run() {
            final StringBuilder out = new StringBuilder(); boolean bad = false;
            for (Uri u : us) { String r; try { r = one(u); } catch (Stopped e) { r = "Import cancelled. Nothing was changed."; bad = true; } catch (Exception e) { Log.w(Launcher.TAG, "import: " + e, e); r = name(u) + ": " + (e.getMessage() != null ? e.getMessage() : e.toString()); bad = true; }
                if (r.isEmpty()) continue; if (out.length() > 0) out.append("\n\n"); out.append(r); if (r.startsWith("!")) bad = true; }
            Launcher.deleteTree(staging()); final boolean wrong = bad; work = null;
            l.ui.post(new Runnable() { public void run() { if (l.isFinishing() || l.isDestroyed()) return; h.show(); String m = out.toString().replace("!", ""); if (m.isEmpty()) return; if (wrong) h.dialog("Import", m); else l.toast(m); } });
        } }, "import"); work.start(); h.show();
        return true;
    }
    static final class Stopped extends IOException { }
    File staging() { return new File(l.games, ".import"); }
    void say(final String s, int k) { said = s; permille = k; l.ui.post(new Runnable() { public void run() { h.progress(); } }); }
    String name(Uri u) {
        try (Cursor c = l.getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) { if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0); } catch (Exception e) { }
        return "The file";
    }

    String one(Uri u) throws Exception {   // → what it was, for the player; "!" first: not taken
        String n = name(u); byte[] b = new byte[8]; int got = 0; long size;
        try (ParcelFileDescriptor f = l.getContentResolver().openFileDescriptor(u, "r")) {
            if (f == null) throw new IOException("can't be opened"); size = f.getStatSize();
            try (InputStream in = new FileInputStream(f.getFileDescriptor())) { for (int k; got < 8 && (k = in.read(b, got, 8 - got)) > 0; ) got += k; }
        }
        String m = new String(b, 0, got, StandardCharsets.US_ASCII);
        if (m.equals("DMROMFS1")) return romfs(u);
        if (m.startsWith("PK\u0003\u0004")) return pack(u, size, n);
        if (m.startsWith("MZ")) return lossless(u, size);
        if (m.startsWith("NUP")) return dump(u);
        String low = n.toLowerCase(Locale.ROOT);
        if (m.startsWith("PFS0") || low.matches(".*\\.(nsp|nsz|xci|xcz|nup|nca)")) return "!" + n + " is a kind of game file this app can't prepare yet. It takes a .nup, or the two files made on a computer: the game pack and RomFS.img.";
        return "!" + n + " isn't a .nup game file, a game pack, a RomFS.img or Lossless.dll.";
    }
    String dump(final Uri u) {   // "": the start screen shows its progress
        try { l.getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION); }
        catch (SecurityException e) { return "!That app doesn't let the game file be read later. Pick it from this device's storage or SD card."; }
        WarpPrepare.home = h; WarpPrepare.start(l, u); return WarpPrepare.running ? "" : "!Preparing could not start. Try again.";
    }

    String romfs(Uri u) throws Exception {
        String why = check(l, u, want()); if (why != null) return "!" + why;
        try { l.getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION); }
        catch (SecurityException e) { return "!That app doesn't let RomFS.img be read later. Pick it from this device's storage or SD card."; }
        String old = l.app.getString(URI, null); l.app.edit().putString(URI, u.toString()).commit();   // commit: the game's process reads the file
        if (old != null && !old.equals(u.toString())) try { l.getContentResolver().releasePersistableUriPermission(Uri.parse(old), Intent.FLAG_GRANT_READ_URI_PERMISSION); } catch (SecurityException e) { }
        return "RomFS.img is in. It is read where it is, so leave it there.";
    }

    String lossless(Uri u, long size) throws Exception {
        if (size > 200L << 20) return "!That isn't Lossless.dll.";
        File part = new File(l.ext, "Lossless.dll.part"); say("Copying Lossless.dll…", 0);
        try {
            try (InputStream in = l.getContentResolver().openInputStream(u); FileOutputStream o = new FileOutputStream(part)) { copy(in, o, new byte[1 << 20]); o.getFD().sync(); }
            byte[] b = Launcher.readAll(part); if (b == null || !isLossless(b)) return "!That DLL isn't Lossless Scaling's Lossless.dll, or a version without the frame generation shaders.";
            if (!part.renameTo(dll())) throw new IOException("can't write Lossless.dll");
        } finally { part.delete(); }
        framegen(true); return "Lossless.dll is in. Frame generation is on.";
    }
    // A 64-bit or 32-bit Windows DLL that carries SPIR-V shaders (front_fg.inc reads those; lsfg_dll.c has the last word at the game's start)
    static boolean isLossless(byte[] b) {
        if (b.length < 1 << 20 || b[0] != 'M' || b[1] != 'Z') return false; int pe = i32(b, 0x3C); if (pe < 0 || pe > b.length - 4 || b[pe] != 'P' || b[pe + 1] != 'E') return false;
        for (int i = 0, n = 0; i + 8 < b.length; i += 4) if (b[i] == 3 && b[i + 1] == 2 && b[i + 2] == 0x23 && b[i + 3] == 7 && b[i + 6] == 1 && b[i + 7] == 0 && ++n >= 4) return true;
        return false;
    }
    static int i32(byte[] b, int o) { return (b[o] & 255) | (b[o + 1] & 255) << 8 | (b[o + 2] & 255) << 16 | (b[o + 3] & 255) << 24; }

    void copy(InputStream in, OutputStream o, byte[] buf) throws IOException { if (in == null) throw new IOException("can't be opened"); for (int k; (k = in.read(buf)) > 0; ) { if (cancel) throw new Stopped(); o.write(buf, 0, k); } }

    String pack(Uri u, final long size, String n) throws Exception {
        File st = staging(), dst = dir(); Launcher.deleteTree(st); if (!st.mkdirs()) throw new IOException("can't make " + st);
        String root = st.getCanonicalPath() + File.separator; byte[] buf = new byte[1 << 18]; final long[] at = {0}; boolean known = false; int files = 0; long shown = 0;
        InputStream raw = l.getContentResolver().openInputStream(u); if (raw == null) throw new IOException("can't be opened");
        InputStream count = new java.io.FilterInputStream(new java.io.BufferedInputStream(raw, 1 << 20)) {
            @Override public int read() throws IOException { int k = super.read(); if (k >= 0) at[0]++; return k; }
            @Override public int read(byte[] b, int o, int c) throws IOException { int k = super.read(b, o, c); if (k > 0) at[0] += k; return k; } };
        try (ZipInputStream z = new ZipInputStream(count)) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                String name = e.getName(); if (e.isDirectory()) continue;
                if (!known) {   // game.json is a pack's first file: which game, and how much room it takes
                    if (!name.equals("game.json")) return "!" + n + " isn't a game pack.";
                    java.io.ByteArrayOutputStream j = new java.io.ByteArrayOutputStream(); copy(z, j, buf); JSONObject o = new JSONObject(j.toString("UTF-8"));
                    if (!l.autoplayId.equalsIgnoreCase(o.optString("title_id"))) return "!" + n + " is a pack of another game.";
                    long need = o.optLong("unpacked_bytes") + (256L << 20), free = l.games.getUsableSpace();
                    if (need > free) return String.format(Locale.ROOT, "!Not enough room: the game pack needs %.1f GB, and %.1f GB is free.", need / 1073741824.0, free / 1073741824.0);
                    try (FileOutputStream f = new FileOutputStream(new File(st, name))) { j.writeTo(f); } known = true; continue;
                }
                int s = name.indexOf('/'); String top = s < 0 ? name : name.substring(0, s); boolean ok = false; for (String p : PARTS) ok |= p.equals(top);
                File out = new File(st, name); if (!ok || !out.getCanonicalPath().startsWith(root)) throw new IOException("holds a file it shouldn't: " + name);
                out.getParentFile().mkdirs(); try (FileOutputStream o = new FileOutputStream(out)) { copy(z, o, buf); }
                files++; if (System.nanoTime() - shown > 200000000L) { shown = System.nanoTime(); int k = size > 0 ? (int) Math.min(990, at[0] * 1000 / size) : 0; say(String.format(Locale.ROOT, "Unpacking the game: %d%%, %,d files", k / 10, files), k); }
            }
        }
        if (!new File(st, "code/main.fixups.tsv").isFile() || !new File(st, "spv").isDirectory()) return "!" + n + " isn't complete. Copy it to this device again.";
        say("Finishing…", 995); if (!dst.isDirectory() && !dst.mkdirs()) throw new IOException("can't make " + dst);
        String was = l.app.getString(WarpPrepare.DUMP, null); if (was != null) { l.app.edit().remove(WarpPrepare.DUMP).commit(); new File(dst, "RomFS.img").delete(); WarpPrepare.letGo(l, was); }   // back to the computer's two files
        moveIn(st, dst, st);
        settings(l, dst); return "The game pack is in. You can delete " + n + " now.";
    }

    static void moveIn(File st, File dst, File gone) throws IOException {   // each part: the new one in, the old one out of the way
        for (String p : (String.join("/", PARTS) + "/RomFS.img").split("/")) {
            File from = new File(st, p), to = new File(dst, p), old = new File(gone, "old." + p); if (!from.exists()) continue;
            if (to.exists() && !to.renameTo(old)) throw new IOException("can't replace " + to); if (!from.renameTo(to)) { old.renameTo(to); throw new IOException("can't move " + p + " into place"); }
        }
    }

    // The game's tested settings come with the app (assets/defaults.txt), so an update of the app brings its own: written for a folder that has none, or whose own came from
    // the app before. A defaults.txt pushed from a computer (no mark in its first line) stays as it is
    static final String MARK = "# from the app: ";
    static void settings(Context l, File dir) {
        try {
            File f = new File(dir, "defaults.txt"); byte[] was = Launcher.readAll(f); String old = was != null ? new String(was, StandardCharsets.UTF_8) : null; if (old != null && !old.startsWith(MARK)) return;
            android.content.pm.PackageInfo p = l.getPackageManager().getPackageInfo(l.getPackageName(), 0); String first = MARK + p.versionName + " " + p.lastUpdateTime + "\n"; if (old != null && old.startsWith(first)) return;
            java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream(); o.write(first.getBytes(StandardCharsets.UTF_8)); byte[] b = new byte[65536];
            try (InputStream in = l.getAssets().open("defaults.txt")) { for (int k; (k = in.read(b)) > 0; ) o.write(b, 0, k); }
            File t = new File(dir, "defaults.txt.part"); try (FileOutputStream w = new FileOutputStream(t)) { o.writeTo(w); } if (!t.renameTo(f)) throw new IOException("rename"); Log.i(Launcher.TAG, "settings: the app's own (" + p.versionName + ")");
        } catch (Exception e) { Log.w(Launcher.TAG, "settings: " + e); }
    }
}
