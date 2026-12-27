// The start screen of an app named for one game (build_apk.py --autoplay; Launcher.java): "Warp Star Native". One look at what is ready and what is missing, and Play.
//   Import: Android's own file picker; a .nup is prepared on the device (WarpPrepare.java), the rest is what a computer made, any of the files at once; each is known by its first bytes (WarpImport.java). The game pack is unpacked into games/<title ID>/;
//   RomFS.img is read where it lies (no second 20 GB); Lossless.dll is copied beside env.txt for the frame generation (front_fg.inc).
//   Quick start: offered once the game's files are there. The next opening goes straight into the game (Launcher.autoplay). The way back here: the game's own ≡ menu, the
//   icon's long-press shortcut, or opening the app again within 20 s of a quick start that did not stay up.
// Everything drawn here is the app's own (the star, its trail, the wordmark); no art of the game's.
package org.nxnative.android;

import android.animation.ValueAnimator;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.Switch;
import android.widget.TextView;
import java.io.File;
import java.util.Locale;

final class WarpHome {
    // The icon's own colours
    static final int BERRY = 0xFF8F1D58, INK = 0xFF43102C, SOFT = 0xFF85486A, GOLD = 0xFFFFD93B, GOLD_EDGE = 0xFFC77A12, CARD = 0xFFFFF8FB, CREAM = 0xFFFFF3C9, WELL = 0xFFFCE3EE;
    final Launcher l; final WarpImport imp;
    Sky sky; LinearLayout card; TextView step; ProgressBar bar; View first;
    final Runnable tick = new Runnable() { public void run() { progress(); } };
    WarpHome(Launcher l) { this.l = l; imp = new WarpImport(this); WarpPrepare.home = this; }
    void prepared(final String bad) {   // WarpPrepare's end, from its thread: null done, "" cancelled
        l.ui.post(new Runnable() { public void run() {
            if (l.isFinishing() || l.isDestroyed()) return; if (l.game == null) show();
            if (bad == null) l.toast("Your game is ready"); else if (!bad.isEmpty()) dialog("Preparing the game", bad); } });
    }

    boolean showing() { return sky != null && sky.isAttachedToWindow() && l.game == null; }

    void show() {
        l.game = null;
        FrameLayout root = new FrameLayout(l);
        sky = new Sky(l, true); root.addView(sky, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout body = new LinearLayout(l); body.setPadding(l.px(44), l.px(32), l.px(36), l.px(32)); body.setClipToPadding(false); body.setClipChildren(false);
        final android.net.Uri half = imp.busy() ? null : WarpPrepare.halfway(l); final boolean ready = !imp.busy() && imp.ready();
        LinearLayout left = new LinearLayout(l); left.setOrientation(LinearLayout.VERTICAL); left.setGravity(Gravity.BOTTOM); left.setClipChildren(false); left.setClipToPadding(false);
        left.addView(new Word(l), new LinearLayout.LayoutParams(-1, l.px(112)));
        TextView go = button(imp.busy() ? (WarpPrepare.running ? "Preparing…" : "Importing…") : ready ? "Play" : half != null ? "Continue" : "Import your game", GOLD, INK, 20); go.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
        go.setEnabled(!imp.busy()); go.setAlpha(imp.busy() ? .6f : 1);
        go.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { if (imp.ready()) play(); else if (WarpPrepare.halfway(l) != null) goOn(); else imp.pick(); } });
        LinearLayout.LayoutParams gp = new LinearLayout.LayoutParams(l.px(230), l.px(60)); gp.topMargin = l.px(20); left.addView(go, gp); first = go;
        if (ready) {
            CheckBox q = new CheckBox(l); q.setText("Quick start: skip this screen next time"); q.setTextColor(INK); q.setTextSize(14); q.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            q.setButtonTintList(android.content.res.ColorStateList.valueOf(BERRY)); q.setPadding(l.px(6), 0, l.px(12), 0); q.setBackground(null); q.setForeground(ring(12)); q.setChecked(l.app.getBoolean("quick_start", false));
            q.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() { public void onCheckedChanged(CompoundButton b, boolean on) {
                l.app.edit().putBoolean("quick_start", on).apply();
                if (on) l.toast("Next time the game starts right away. To come back here: the \u2261 menu in the game, or hold the app's icon."); } });
            LinearLayout.LayoutParams qp = new LinearLayout.LayoutParams(-2, l.px(44)); qp.topMargin = l.px(10); left.addView(q, qp);
        } else {
            TextView t = l.text("Your own game file. This device prepares it once.", 14, INK, 500); t.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(-2, l.px(44)); tp.topMargin = l.px(10); left.addView(t, tp);
        }
        body.addView(left, new LinearLayout.LayoutParams(0, -1, 1));
        card = new LinearLayout(l); card.setOrientation(LinearLayout.VERTICAL); card.setClipChildren(false); card.setClipToPadding(false); card.setPadding(l.px(24), l.px(20), l.px(24), l.px(14)); card.setBackground(l.round(CARD, 26, 0));
        if (imp.busy()) progressCard(); else fillCard(ready);
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(l.px(372), -2); cp.gravity = Gravity.CENTER_VERTICAL; cp.leftMargin = l.px(24); body.addView(card, cp);
        root.addView(body, new FrameLayout.LayoutParams(-1, -1));
        l.setContentView(root);
        go.setFocusedByDefault(true); go.requestFocus();
    }

    void goOn() { WarpPrepare.home = this; WarpPrepare.start(l, WarpPrepare.halfway(l)); show(); }   // a preparation that was stopped

    // ---------------- The card: what is there, what is missing ----------------
    void fillCard(boolean ready) {
        card.addView(l.text("Game files", 17, INK, 700));
        line(card, imp.status(), 4);
        final boolean half = WarpPrepare.halfway(l) != null; TextView im = button(half ? "Continue" : "Replace files", WELL, BERRY, 14);
        im.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { if (half) goOn(); else imp.pick(); } });
        TextView how = quiet("What do I need?"); how.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { helpFiles(); } });
        if (ready) pair(card, im, how);   // before that the big button on the left is Import files
        else { how.setPadding(0, 0, l.px(14), 0); LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-2, l.px(42)); p.topMargin = l.px(4); card.addView(how, p); }
        rule(card);
        // Lossless Scaling's frame generation: a made frame between each two of the game's
        final boolean dll = imp.dll().isFile();
        LinearLayout h = new LinearLayout(l); h.setGravity(Gravity.CENTER_VERTICAL);
        h.addView(l.text("Frame generation", 17, INK, 700), new LinearLayout.LayoutParams(0, -2, 1));
        if (dll) {
            Switch sw = new Switch(l); sw.setChecked(imp.framegen()); int[][] st = {{android.R.attr.state_checked}, {}};
            sw.setThumbTintList(new android.content.res.ColorStateList(st, new int[] {0xFFFFFFFF, 0xFFFFFFFF})); sw.setTrackTintList(new android.content.res.ColorStateList(st, new int[] {BERRY, 0xFFD9AFC4}));
            sw.setTrackTintMode(android.graphics.PorterDuff.Mode.SRC); sw.setBackground(null); sw.setForeground(ring(14)); sw.setPadding(l.px(6), l.px(4), l.px(6), l.px(4)); sw.setContentDescription("Frame generation");
            sw.setEnabled(!l.envFile.containsKey("DM_FRAMEGEN"));
            sw.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() { public void onCheckedChanged(CompoundButton b, boolean on) { imp.framegen(on); } });
            h.addView(sw);
        }
        card.addView(h);
        line(card, dll ? "Lossless.dll is in. An extra frame is shown between every two of the game's." : "Shows an extra frame between every two of the game's. Needs Lossless.dll from your copy of Lossless Scaling.", 4);
        TextView add = button(dll ? "Replace Lossless.dll" : "Add Lossless.dll", WELL, BERRY, 14); add.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { imp.pick(); } });
        TextView h2 = quiet("Where is it?"); h2.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { helpLossless(); } });
        pair(card, add, h2);
        rule(card);
        LinearLayout foot = new LinearLayout(l); foot.setGravity(Gravity.CENTER_VERTICAL);
        if (imp.packReady()) {
            TextView s = quiet("Settings"); s.setPadding(0, 0, l.px(14), 0); s.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { for (Launcher.Game g : l.scan()) if (g.id.equalsIgnoreCase(l.autoplayId)) { l.showSettings(g); return; } } });
            foot.addView(s, new LinearLayout.LayoutParams(-2, l.px(40)));
            TextView b = quiet("Back up saves"); b.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { String w = l.backup(); l.toast(w != null ? "Saves backed up to " + w : "No saves yet"); } });
            foot.addView(b, new LinearLayout.LayoutParams(-2, l.px(40)));
        }
        TextView v = l.text(version(), 12, SOFT, 400); v.setGravity(Gravity.END | Gravity.CENTER_VERTICAL); foot.addView(v, new LinearLayout.LayoutParams(0, l.px(40), 1));
        card.addView(foot);
    }
    String version() {
        String n = ""; try { n = l.getPackageManager().getPackageInfo(l.getPackageName(), 0).versionName; } catch (Exception e) { }
        return n + (Edition.single(l) ? " \u00b7 single screen" : " \u00b7 dual screen");
    }

    void progressCard() {
        final boolean prep = WarpPrepare.running; card.addView(l.text(prep ? "Preparing your game" : "Importing", 17, INK, 700));
        step = l.text(prep ? WarpPrepare.said : imp.said, 13, SOFT, 400); step.setLineSpacing(0, 1.25f); step.setMinLines(2); step.setPadding(0, l.px(6), 0, l.px(12)); card.addView(step);
        bar = new ProgressBar(l, null, android.R.attr.progressBarStyleHorizontal); bar.setMax(1000); bar.setProgress(prep ? WarpPrepare.permille : imp.permille);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(BERRY)); bar.setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(0xFFE9B8CF)); card.addView(bar, new LinearLayout.LayoutParams(-1, l.px(18)));
        line(card, prep ? "Only needed once. Plug in the charger; you can turn the screen off or use other apps meanwhile." : "Keep this screen open until it is done.", 10);
        TextView c = button(prep ? "Pause" : "Cancel", WELL, BERRY, 14); c.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { if (WarpPrepare.running) WarpPrepare.cancel(); else imp.cancel = true; } });
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-2, l.px(42)); p.topMargin = l.px(14); p.bottomMargin = l.px(8); card.addView(c, p); c.requestFocus();
    }
    void progress() { if (step != null && imp.busy()) { boolean prep = WarpPrepare.running; step.setText(prep ? WarpPrepare.said : imp.said); bar.setProgress(prep ? WarpPrepare.permille : imp.permille); } }

    void helpFiles() {
        dialog("What you need", "One file: your own copy of Kirby Air Riders for Switch 2 as a .nup, with update 1.3.3 in it. Copy it to this device or its SD card, press Import, and pick it.\n\n"
            + "This device then prepares the game, once. It needs about 11 GB of free room and takes up to half an hour, so plug in the charger. The game is read from your .nup afterwards, so leave that file where it is.\n\n"
            + "Or prepare it on a computer, which makes two files to pick here:\n1.  WarpStar-GamePack.zip: the game's code and shaders, prepared for this app\n2.  RomFS.img: the game's data (about 20 GB)\n\n"
            + "The guide on the project's GitHub page shows how to make them.\n\n"
            + "RomFS.img is read where it is, so leave it there afterwards. The pack can be deleted once it is imported.");
    }
    void helpLossless() {
        dialog("Lossless Scaling", "Frame generation uses a file from Lossless Scaling, an app sold on Steam for Windows. This app doesn't include it.\n\n"
            + "1.  In Steam on your computer: right-click Lossless Scaling, Manage, Browse local files\n2.  Copy Lossless.dll from that folder to this device\n3.  Press Add Lossless.dll here and pick it\n\n"
            + "Without it the game runs just the same, without the extra frames.");
    }
    void dialog(String title, String msg) { new AlertDialog.Builder(l, android.R.style.Theme_DeviceDefault_Light_Dialog_Alert).setTitle(title).setMessage(msg).setPositiveButton("OK", null).show(); }

    // ---------------- Into the game ----------------
    boolean leaving;
    void play() {
        if (leaving || imp.busy()) return;
        for (final Launcher.Game g : l.scan()) if (g.id.equalsIgnoreCase(l.autoplayId) && g.hosted) {
            leaving = true;
            Runnable go = new Runnable() { public void run() { l.showSettingsQuietly(g); l.play(true); l.finish(); l.overridePendingTransition(0, android.R.anim.fade_out); } };
            if (sky != null && ValueAnimator.areAnimatorsEnabled()) { sky.fly(); l.ui.postDelayed(go, 380); } else go.run();
            return;
        }
        l.toast("This app can't run the imported game: update the app");
    }

    // ---------------- Pieces ----------------
    void line(LinearLayout to, String s, int top) { TextView t = l.text(s, 13, SOFT, 400); t.setLineSpacing(0, 1.25f); t.setPadding(0, l.px(top), 0, 0); to.addView(t); }
    void rule(LinearLayout to) { View v = new View(l); v.setBackgroundColor(0xFFF3D3E1); LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, Math.max(1, l.px(1))); p.topMargin = l.px(14); p.bottomMargin = l.px(14); to.addView(v, p); }
    void pair(LinearLayout to, View a, View b) {
        LinearLayout r = new LinearLayout(l); r.setGravity(Gravity.CENTER_VERTICAL); r.setClipChildren(false); r.setClipToPadding(false); r.addView(a, new LinearLayout.LayoutParams(-2, l.px(42))); r.addView(b, new LinearLayout.LayoutParams(-2, l.px(42)));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2); p.topMargin = l.px(12); to.addView(r, p);
    }
    TextView button(String s, int bg, int fg, float sp) {
        TextView t = l.text(s, sp, fg, 700); t.setGravity(Gravity.CENTER); t.setPadding(l.px(20), 0, l.px(20), 0); t.setBackground(l.round(bg, 999, 0)); t.setForeground(ring(999)); t.setFocusable(true); l.press(t); grow(t); return t;
    }
    TextView quiet(String s) { TextView t = l.text(s, 14, BERRY, 500); t.setGravity(Gravity.CENTER); t.setPadding(l.px(14), 0, l.px(14), 0); t.setForeground(ring(14)); t.setFocusable(true); return t; }
    void grow(View v) { v.setOnFocusChangeListener(new View.OnFocusChangeListener() { public void onFocusChange(View x, boolean on) { x.animate().scaleX(on ? 1.04f : 1).scaleY(on ? 1.04f : 1).setDuration(120).start(); } }); }
    Drawable ring(float r) {   // where a controller's D-pad is
        StateListDrawable d = new StateListDrawable(); GradientDrawable g = new GradientDrawable(); g.setCornerRadius(l.px(r)); g.setStroke(l.px(3), INK); d.addState(new int[] {android.R.attr.state_focused}, g); return d;
    }

    // The wordmark: white on berry, leaning the way the star flies
    static final class Word extends View {
        final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        Word(android.content.Context c) { super(c); p.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL)); p.setTextSkewX(-0.12f); p.setStrokeJoin(Paint.Join.ROUND); p.setLetterSpacing(-0.01f); setContentDescription("Warp Star Native"); }
        @Override protected void onDraw(Canvas c) {
            float h = getHeight(), s = h * .47f; p.setTextSize(s); float w = p.measureText("WARP STAR"), fit = getWidth() * .97f; if (w > fit) p.setTextSize(s *= fit / w);
            float x = s * .14f;
            for (int pass = 0; pass < 2; pass++) {
                if (pass == 0) { p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(s * .25f); p.setColor(BERRY); } else { p.setStyle(Paint.Style.FILL); p.setColor(0xFFFFFFFF); }
                c.drawText("WARP STAR", x, h - s * 1.18f, p); c.drawText("NATIVE", x, h - s * .18f, p);
            }
        }
    }

    // The sky: the icon's pinks, a warp star crossing it and the trail it leaves. Drawn again only while it moves; still when the device's animations are off
    static final class Sky extends View {
        final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG), g = new Paint(Paint.ANTI_ALIAS_FLAG); final Path star = new Path(), band = new Path(); final boolean lively; float t, away; ValueAnimator loop;
        Sky(android.content.Context c, boolean lively) { super(c); this.lively = lively; }
        @Override protected void onAttachedToWindow() {
            super.onAttachedToWindow(); if (!lively || !ValueAnimator.areAnimatorsEnabled()) return;
            loop = ValueAnimator.ofFloat(0, 1); loop.setDuration(6000); loop.setRepeatCount(ValueAnimator.INFINITE); loop.setInterpolator(null);
            loop.addUpdateListener(new ValueAnimator.AnimatorUpdateListener() { public void onAnimationUpdate(ValueAnimator a) { t = (Float) a.getAnimatedValue(); invalidate(); } }); loop.start();
        }
        @Override protected void onDetachedFromWindow() { if (loop != null) loop.cancel(); super.onDetachedFromWindow(); }
        void fly() { ValueAnimator a = ValueAnimator.ofFloat(0, 1); a.setDuration(420); a.setInterpolator(new android.view.animation.AccelerateInterpolator(1.6f));
            a.addUpdateListener(new ValueAnimator.AnimatorUpdateListener() { public void onAnimationUpdate(ValueAnimator x) { away = (Float) x.getAnimatedValue(); invalidate(); } }); a.start(); }
        @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
            g.setShader(new LinearGradient(0, 0, 0, h, new int[] {0xFFFFA9CB, 0xFFFF86B4, 0xFFF2699F}, null, Shader.TileMode.CLAMP));
            star.reset(); for (int i = 0; i < 10; i++) { double a = Math.PI * i / 5 - Math.PI / 2; float r = i % 2 == 0 ? 1 : .5f; float x = (float) Math.cos(a) * r, y = (float) Math.sin(a) * r; if (i == 0) star.moveTo(x, y); else star.lineTo(x, y); } star.close();
        }
        // a tapered ribbon from beyond the left edge up to the star
        void ribbon(Canvas c, float x0, float y0, float x1, float y1, float bend, float w0, float w1, int col) {
            band.reset(); float mx = (x0 + x1) / 2, my = (y0 + y1) / 2 + bend; band.moveTo(x0, y0 - w0 / 2); band.quadTo(mx, my - (w0 + w1) / 4, x1, y1 - w1 / 2); band.lineTo(x1, y1 + w1 / 2); band.quadTo(mx, my + (w0 + w1) / 4, x0, y0 + w0 / 2); band.close();
            p.setStyle(Paint.Style.FILL); p.setColor(col); c.drawPath(band, p);
        }
        @Override protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight(); c.drawRect(0, 0, w, h, g);
            p.setStyle(Paint.Style.FILL); p.setColor(0x24FFFFFF); c.drawCircle(w * .30f, h * .42f, h * .74f, p); c.drawCircle(w * .30f, h * .42f, h * .50f, p);
            if (!lively) return;
            float bob = (float) Math.sin(t * 2 * Math.PI) * h * .010f, R = h * .165f, sx = w * .345f + away * w * .9f, sy = h * .235f + bob - away * h * .35f;
            ribbon(c, -w * .05f, h * .60f, sx, sy + R * .15f, h * .10f, h * .16f, R * .95f, 0x66FFF3C9);
            ribbon(c, -w * .05f, h * .575f, sx, sy + R * .15f, h * .10f, h * .075f, R * .62f, 0xCCFFF3C9);
            ribbon(c, -w * .05f, h * .570f, sx, sy + R * .15f, h * .10f, h * .022f, R * .26f, 0xFFFFFFFF);
            for (int i = 0; i < 7; i++) {   // sparks left behind, drifting back along the trail
                float k = ((i / 7f) + t) % 1f, x = sx - R - k * w * .42f, y = sy + R * .2f + (float) Math.pow(k, 1.4) * h * .36f + (i % 2 == 0 ? -1 : 1) * h * (.045f + .03f * k), r = h * .014f * (1 - k);
                p.setColor(0xFFFFFFFF); c.save(); c.translate(x, y); c.scale(r * 1.7f, r * 1.7f); c.rotate(i * 40 + t * 360); c.drawPath(star, p); c.restore(); }
            c.save(); c.translate(sx, sy); c.rotate(12 + (float) Math.sin(t * 2 * Math.PI) * 3); c.scale(R, R);
            p.setStyle(Paint.Style.FILL_AND_STROKE); p.setStrokeJoin(Paint.Join.ROUND); p.setStrokeWidth(.34f); p.setColor(GOLD_EDGE); c.drawPath(star, p);
            p.setStrokeWidth(.20f); p.setColor(GOLD); c.drawPath(star, p); p.setStyle(Paint.Style.FILL); p.setStrokeWidth(0);
            c.save(); c.scale(.62f, .62f); p.setColor(0xFFFFEC8F); c.drawPath(star, p); c.restore();
            c.restore();
        }
    }
}
