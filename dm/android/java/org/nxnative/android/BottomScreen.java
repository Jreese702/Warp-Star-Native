// A device's second screen (the AYN Thor's lower one, display 4): the game's own HUD pieces, drawn there by the renderer (12-12, Warp Star Native / Kirby Air Riders).
// - Its own window (android.app.Presentation) on that display, NOT focusable: a controller's keys stay with the game's window. It holds one SurfaceView, whose
//   surface goes to the native side (Gamepad.nativeBottomSurface, front_android.c front_bot.inc): a Vulkan swapchain there shows, with each game frame, the image the
//   replay drew the chosen HUD draws into (gfx_vk_bottom.inc; which draws, and where they go, are env.txt rules: DM_BOT_RULES, DM_BOT_G<n>). Nothing here draws or
//   presses anything: what is on the lower screen is the game's own drawing. A tap there (touchable, still not focusable) swaps the map and the speedometer
//   (Gamepad.nativeBottomTap); nothing reaches the game. On a selection grid (12-13, DM_BOT_TAP) a tap moves the game's cursor there with D-pad presses instead,
//   and a tap on the cursor presses A (Gamepad.nativeBottomTapAt, front_bot.inc): the game's menus read no touch.
// - Shown while the game is in front (GameActivity onStart / onStop), gone with it (onDestroy). DM_BOTTOM_SCREEN=0 turns it off.
package org.nxnative.android;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.view.Display;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;

final class BottomScreen extends Presentation implements SurfaceHolder.Callback {
    static BottomScreen shown;
    static boolean wanted = true;   // the game is in front

    static void start(Activity a) {
        if ("0".equals(Gamepad.nativeEnv("DM_BOTTOM_SCREEN"))) { Gamepad.nativeLog("bottom screen: off (DM_BOTTOM_SCREEN=0)"); return; }
        watch(a);
        attach(a);
    }
    // 12-22: the second screen can be off for a moment as the game starts (the device just woken): it was looked for once and the lower screen stayed the launcher's
    // the whole session. Looked for again whenever a display is added or changes, and let go when its display goes
    private static DisplayManager.DisplayListener seen; private static DisplayManager from;
    private static void watch(final Activity a) {
        if (seen != null) return;
        from = (DisplayManager)a.getSystemService(Context.DISPLAY_SERVICE);
        seen = new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int id) { if (shown == null) attach(a); }
            @Override public void onDisplayChanged(int id) { if (shown == null) attach(a); }
            @Override public void onDisplayRemoved(int id) { BottomScreen s = shown; if (s != null && s.getDisplay().getDisplayId() == id) { shown = null; try { s.dismiss(); } catch (RuntimeException x) { } } }
        };
        from.registerDisplayListener(seen, new android.os.Handler(android.os.Looper.getMainLooper()));
    }
    private static boolean said;
    private static void attach(Activity a) {
        if (a.isFinishing() || a.isDestroyed()) return;
        Display d = pick(a);
        if (d == null) { if (!said) Gamepad.nativeLog("bottom screen: no second screen on now (looked for again when one comes on)"); said = true; return; }
        try {
            shown = new BottomScreen(a, d);
            if (wanted) shown.show();
            Gamepad.nativeLog("bottom screen: the HUD's surface on display " + d.getDisplayId() + " (" + d.getName() + ")");
        } catch (RuntimeException x) { shown = null; Gamepad.nativeLog("bottom screen: could not show it: " + x); }
    }
    // the display that is not the game's: a presentation display first, else any other that is on
    static Display pick(Activity a) {
        DisplayManager dm = (DisplayManager)a.getSystemService(Context.DISPLAY_SERVICE);
        int mine = a.getWindowManager().getDefaultDisplay().getDisplayId();
        for (Display d : dm.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) if (d.getDisplayId() != mine && d.getState() != Display.STATE_OFF) return d;
        for (Display d : dm.getDisplays()) if (d.getDisplayId() != mine && d.getState() != Display.STATE_OFF) return d;
        return null;
    }
    static void visible(boolean on) {
        wanted = on;
        if (shown == null) return;
        try { if (on && !shown.isShowing()) shown.show(); else if (!on && shown.isShowing()) shown.hide(); }
        catch (RuntimeException x) { Gamepad.nativeLog("bottom screen: " + (on ? "show" : "hide") + " failed: " + x); }
    }
    static void stop() { if (seen != null) { from.unregisterDisplayListener(seen); seen = null; } if (shown != null) { try { shown.dismiss(); } catch (RuntimeException x) { } shown = null; } }

    private float dx, dy;
    BottomScreen(Context outer, Display d) { super(outer, d); }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setCancelable(false);
        SurfaceView v = new SurfaceView(getContext());
        v.getHolder().addCallback(this);
        v.setOnTouchListener(new android.view.View.OnTouchListener() { @Override public boolean onTouch(android.view.View w, MotionEvent ev) {   // a tap (short, not a drag): the swap
            int am = ev.getActionMasked(), act = am == MotionEvent.ACTION_DOWN ? 0 : am == MotionEvent.ACTION_MOVE ? 1 : am == MotionEvent.ACTION_UP || am == MotionEvent.ACTION_CANCEL ? 2 : -1;
            if (act >= 0 && w.getWidth() > 0 && w.getHeight() > 0) try { if (Gamepad.nativeBottomTouch(act, ev.getX() / w.getWidth(), ev.getY() / w.getHeight())) return true; } catch (UnsatisfiedLinkError e) { }   // the map's slider and buttons
            if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) { dx = ev.getX(); dy = ev.getY(); }
            else if (ev.getActionMasked() == MotionEvent.ACTION_UP && ev.getEventTime() - ev.getDownTime() < 400 && Math.abs(ev.getX() - dx) < 60 && Math.abs(ev.getY() - dy) < 60) {
                float fx = w.getWidth() > 0 ? ev.getX() / w.getWidth() : .5f, fy = w.getHeight() > 0 ? ev.getY() / w.getHeight() : .5f;
                try { Gamepad.nativeBottomTapAt(fx, fy); }   // 12-13: its place (on a grid: tap to select, front_bot.inc; else the swap)
                catch (UnsatisfiedLinkError e) { try { Gamepad.nativeBottomTap(); } catch (UnsatisfiedLinkError e2) { } }
            }
            return true;
        } });
        setContentView(v);
    }

    // the surface to the native side while it exists (a native side older than the lower screen's swapchain: nothing shows)
    static void give(android.view.Surface s) {
        try { Gamepad.nativeBottomSurface(s); } catch (UnsatisfiedLinkError e) { Gamepad.nativeLog("bottom screen: the native side has no lower screen swapchain"); }
    }
    @Override public void surfaceCreated(SurfaceHolder h) { }
    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int ht) { give(h.getSurface()); }
    @Override public void surfaceDestroyed(SurfaceHolder h) { give(null); }
}
