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
    static void prepare(Context c) {
        try {
            if (single(c)) { Os.setenv("DM_BOTTOM_SCREEN", "0", true); Os.setenv("DM_BOT_WATCH", "1", true); }   // everything on the one screen; the game's screens still told apart, for the X button's spin
            String u = c.getSharedPreferences("app", Context.MODE_PRIVATE).getString(WarpImport.URI, null); if (u == null) return;
            ParcelFileDescriptor f = c.getContentResolver().openFileDescriptor(Uri.parse(u), "r"); if (f == null) return;
            long n = f.getStatSize(); Os.setenv("DM_ROMFS", "fd:" + f.detachFd() + ":0:" + n, true);   // open as long as the process lives
        } catch (Exception e) { android.util.Log.w(Launcher.TAG, "start: " + e); }
    }
}
