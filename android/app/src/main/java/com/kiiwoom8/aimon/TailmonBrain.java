package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.SystemClock;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;

/* Tailmon's look and behavior for the overlay: the portable core from Aimon (tailmon_core.c, built into
   libtailmon.so with cpp/tailmon_jni.c; contract in tailmon_core.h) with a form's motion pack (docs/SPECIES.md 8).
   Every form's pack, Nyamo's too (since 2026-12-04; only the debug build still has hers in its assets), is fetched on
   demand into filesDir/packs (AimonPacks.java); until the first one is there she is the still picture and revive() starts
   the core when it arrives. The
   core decides where she is (the window follows x/y), what she does, the leave/arrive teleports and the state blob
   handed between devices. Main thread only.
   Without the library or a pack (a missing native asset) she is one still frame that can be dragged, shown and
   hidden. */
final class TailmonBrain {
    private static final boolean LIB = load();

    private long core;
    private int w, h, x, y;
    private boolean visible;
    private Bitmap picture;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final int[] out = new int[10];
    private final AssetManager assets;
    /* the effect strips (docs/ANIMATION.md 6, 7), loaded on first use: [0] teleport.png, [1] evolve.png */
    private final Bitmap[] fxSheets = new Bitmap[2];
    private final boolean[] fxTried = new boolean[2];
    private static final String[] FX_FILES = {"teleport.png", "evolve.png"};
    private static final int[] FX_FRAMES = {12, 16};   // tailmon_core.h TM_TELEPORT_FX_FRAMES, TM_EVOLVE_FX_FRAMES
    private int fx = -1;                  // the effect drawing over her now, -1 none
    private int fxSheet;                  // which strip fx is from (TmFrame.fx_sheet)
    private int white;                    // 0..255: her body tinted toward a white silhouette (evolution)
    private int whiteShown;               // the tint the paint has now (white or the size change's pulse, with the night's step)
    private int night;                    // 밤에는 어둡게: the tint step 0..16 (Aware.nightNow), 0 = none
    private int alpha = 255;              // the core's opacity (teleports)
    private int scale = 1000, scaleOx = 500, scaleOy = 1000;   // her body's size in 1/1000 and its origin (ground)
    private final Paint fxPaint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final RectF bodyDst = new RectF();
    /* The size change (Kim 2026-12-03: "add effect on aimon size change"), as on the PC (secretary.c start_resize): her
       body grows or shrinks about her feet with a small overshoot (ease-out-back) under a short white pulse. Growing
       swaps the pack in at the new size first and starts the body at the size it showed; shrinking plays inside the
       old, larger window and swaps the smaller pack in when the body has reached it, so she never leaves her window. */
    private static final long RESIZE_MS = 460, RESIZE_WHITE_MS = 320;
    private static final int RESIZE_WHITE = 120;
    private static final float RESIZE_BACK = 2.2f;
    private boolean resizing;
    private long resizeAt;
    private float resizeFrom = 1f, resizeTo = 1f;   // the body's scale in her window, start and end
    private Pack resizePack;              // a shrink's pack, swapped in at resizeH when it ends
    private int resizeH;
    private boolean resized;              // her window changed size inside tick (the service takes it: takeResized)
    /* Typing (Kim 2026-12-03: "on mobile, disable aimon with effect on typing, reappear with termination of typing.
       make this smoothly"): while the keyboard is up she shrinks toward her feet and fades out (200 ms), and comes
       back with a small bounce (360 ms). From wherever she was when it turned. */
    private static final long TYPE_OUT_MS = 200, TYPE_IN_MS = 360;
    private static final float TYPE_SMALL = 0.55f, TYPE_BACK = 1.7f;
    private boolean typingHide;
    private long typingAt = -1_000_000L;
    private float typeAlphaFrom = 1f, typeScaleFrom = 1f;
    private boolean effectLast;           // the last tick drew an effect frame
    private final Rect work = new Rect(), screen = new Rect();
    private int pressX, pressY, startX, startY;
    private String form = "nyamo";
    /* her height for a partner's 160 px canvas; an egg (112) or a baby (128) is drawn smaller by the same ratio, as
       the PC scales its cell with the form's canvas (secretary.c form_canvas). The pet `size` setting changes it
       (resize). */
    private int baseH;
    private int[] pivot;                  // the shown form's ground point on its 1x canvas (clip table "pivot x y")
    private int[] canvasSize;             // the shown form's 1x canvas
    private Pack pending;                 // a form switch waiting for her teleport out (beginSwap / stepSwap)
    private String pendingForm;
    static final int PARTNER_CANVAS = 160;
    /** the core's largest frame side (tailmon_core.c MAX_FRAME_SIDE): a larger window is refused by nCreate / nSwap, so
     *  window() never asks for one (until 2026-12-04 it was 640 and 아주 크게 did nothing on most phones) */
    static final int MAX_SIDE = 1024;

    private static boolean load() {
        try {
            System.loadLibrary("tailmon");
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    /** heightPx: her window height; (x, y): where she lives when no state says otherwise */
    TailmonBrain(Context c, int heightPx, Rect work, Rect screen, int x, int y) {
        assets = c.getAssets();
        this.work.set(work);
        this.screen.set(screen);
        this.x = x;
        this.y = y;
        baseH = heightPx;
        Pack pack = Pack.open(c, "nyamo");
        int[] size = pack == null ? null : pack.size;
        if (LIB && pack != null && size != null) {
            int[] win = window(baseH, size);
            w = win[0];
            h = win[1];
            pivot = pack.pivot;
            canvasSize = size;
            /* the core measures in 96-dpi pixels; this dpi keeps its distances in proportion to her size, as on a PC
               where the pack is drawn at its own size */
            int dpi = Math.max(24, Math.round(96f * h / size[1]));
            core = nCreate(pack.pack, pack.clips, w, h, dpi, 16667, android.view.ViewConfiguration.get(c).getScaledTouchSlop(), rects(), x, y, (int) System.nanoTime());
            if (core != 0) picture = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        }
        if (core == 0) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inScaled = false;
            picture = BitmapFactory.decodeResource(c.getResources(), R.drawable.tailmon_still, o);
            h = heightPx;
            w = Math.max(1, Math.round(h * picture.getWidth() / (float) picture.getHeight()));
        }
    }

    /** A form's pack bytes and 1x canvas, from the downloaded cache (Nyamo's, in the debug build only, also from the APK). */
    private static final class Pack {
        byte[] pack, clips;
        int[] size, pivot;
        static Pack open(Context c, String form) {
            try {
                byte[] p, cl;
                File dir = AimonPacks.dir(c);
                if ("nyamo".equals(form) && !new File(dir, "nyamo-z.vtm").exists()) {   // not downloaded: the debug build's asset
                    AssetManager am = c.getAssets();
                    p = readAll(am.open("nyamo-z.vtm"));
                    cl = readAll(am.open("nyamo.clips"));
                } else {
                    p = readAll(new FileInputStream(new File(dir, form + "-z.vtm")));
                    cl = readAll(new FileInputStream(new File(dir, form + ".clips")));
                }
                Pack k = new Pack();
                k.pack = p;
                k.clips = cl;
                k.size = canvas(cl);
                k.pivot = pivot(cl);
                return k.size == null ? null : k;
            } catch (IOException | NumberFormatException e) {
                return null;
            }
        }
    }

    /** A pet that started as the still picture (no pack yet) gets its core when a pack has arrived: `to`'s, at her window and
     *  where she stands. Main thread. True when the core runs (also when it already did). */
    boolean revive(Context c, String to) {
        if (core != 0) return true;
        if (!LIB) return false;
        Pack pack = Pack.open(c, to);
        if (pack == null || pack.size == null) return false;
        int[] win = window(baseH, pack.size);
        int dpi = Math.max(24, Math.round(96f * win[1] / pack.size[1]));
        long k = nCreate(pack.pack, pack.clips, win[0], win[1], dpi, 16667, android.view.ViewConfiguration.get(c).getScaledTouchSlop(), rects(), x, y, (int) System.nanoTime());
        if (k == 0) return false;
        core = k;
        w = win[0];
        h = win[1];
        pivot = pack.pivot;
        canvasSize = pack.size;
        form = to;
        picture = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        if (visible) { nArrive(core, true); tick(); }   // she was showing: the core takes over where she stood
        return true;
    }

    /** her window {w, h} for a partner-canvas height and a form's 1x canvas, inside the core's frame limit (MAX_SIDE): a
     *  size too large for the core is drawn at the largest it takes instead of being refused */
    private static int[] window(int heightPx, int[] canvas) {
        int nh = Math.max(1, Math.round(heightPx * canvas[1] / (float) PARTNER_CANVAS));
        int nw = Math.max(1, Math.round(nh * canvas[0] / (float) canvas[1]));
        int side = Math.max(nw, nh);
        if (side > MAX_SIDE) {
            nh = Math.max(1, nh * MAX_SIDE / side);
            nw = Math.max(1, nw * MAX_SIDE / side);
        }
        return new int[] {nw, nh};
    }

    /** the larger side of her window at a partner-canvas height for the form showing, before the frame limit
     *  (TailmonService.sizeMax offers only the steps that fit) */
    int sideAt(int heightPx) {
        if (core != 0 && canvasSize != null)
            return Math.round(heightPx * Math.max(canvasSize[0], canvasSize[1]) / (float) PARTNER_CANVAS);
        if (picture == null || picture.getHeight() <= 0) return heightPx;
        return Math.round(heightPx * Math.max(1f, picture.getWidth() / (float) picture.getHeight()));
    }

    /** The form's 1x canvas from its clip table ("form <id> canvas <w> <h> ..."; the pack is drawn at 2x). */
    private static int[] canvas(byte[] clips) {
        String text = new String(clips, java.nio.charset.StandardCharsets.US_ASCII);
        for (String line : text.split("\n")) {
            String t = line.trim();
            if (t.startsWith("form ")) {
                String[] f = t.split(" +");
                if (f.length >= 5 && f[2].equals("canvas"))
                    return new int[]{Integer.parseInt(f[3]), Integer.parseInt(f[4])};
            }
        }
        return null;
    }

    /** The form's ground point on its 1x canvas ("form <id> canvas <w> <h> pivot <x> <y> ..."), or null. */
    private static int[] pivot(byte[] clips) {
        String text = new String(clips, java.nio.charset.StandardCharsets.US_ASCII);
        for (String line : text.split("\n")) {
            String[] f = line.trim().split(" +");
            if (f.length >= 8 && f[0].equals("form") && f[5].equals("pivot"))
                return new int[]{Integer.parseInt(f[6]), Integer.parseInt(f[7])};
        }
        return null;
    }

    private static byte[] readAll(InputStream in) throws IOException {
        try (InputStream s = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            for (int n; (n = s.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toByteArray();
        }
    }

    private int[] rects() {
        return new int[]{work.left, work.top, work.right, work.bottom, screen.left, screen.top, screen.right, screen.bottom};
    }

    boolean live() { return core != 0; }

    int width() { return w; }

    int height() { return h; }

    int x() { return x; }

    int y() { return y; }

    boolean visible() { return visible; }

    /** the form showing now ("nyamo" before any swap) */
    String form() { return form; }

    /** Start switching to form `to` (docs/SPECIES.md 8): on screen she teleports out first and stepSwap puts the new
     *  pack in once she has faded, then the new form teleports in where she stood (Kim 2026-12-03: every Aimon
     *  teleports with the effect); off screen the pack goes in at once. False when the pack cannot be read (the
     *  current pet stays; the next form check retries). */
    boolean beginSwap(Context c, String to, boolean onScreen, boolean evolve) {
        if (core == 0) return false;
        if (to.equals(form)) {   // back to the form she shows: a switch still waiting is called off, she comes back in
            if (pending != null) {
                pending = null;
                pendingForm = null;
                if (nMorphing(core)) nMorphIn(core);
            }
            return true;
        }
        if (to.equals(pendingForm)) return true;
        Pack pack = Pack.open(c, to);
        if (pack == null || pack.size == null) return false;
        pending = pack;
        pendingForm = to;
        if (onScreen && visible) {
            if (evolve) nEvolveOut(core);   // the same pet grew a stage (docs/ANIMATION.md 7)
            else nMorphOut(core);
            return true;
        }
        return stepSwap();
    }

    boolean swapPending() { return pending != null; }

    /** This phone's size setting changed: her partner-canvas height is now heightPx. The form showing is re-read and
     *  swapped in at the new size (the brain stays, her feet stay put); a switch still waiting takes the new size when
     *  it lands. animate: on screen, with the size change's effect (a shrink swaps when it ends: takeResized). True
     *  when her window changed size now. */
    boolean resize(Context c, int heightPx, boolean animate) {
        if (heightPx <= 0) return false;
        long now = SystemClock.uptimeMillis();
        int going = resizing && resizeH > 0 ? resizeH : baseH;   // where she is, or is on her way to
        if (heightPx == going) return false;
        if (core == 0) {   // the still picture
            stopResize();
            baseH = heightPx;
            h = heightPx;
            w = Math.max(1, Math.round(h * picture.getWidth() / (float) picture.getHeight()));
            return true;
        }
        float shown = baseH * resizeScale(now);   // her height on screen now (partner canvas)
        Pack pack = Pack.open(c, form);
        if (pack == null || pack.size == null) return false;
        if (!animate) {
            stopResize();
            if (heightPx == baseH) return false;
            baseH = heightPx;
            return swapNow(pack, form);
        }
        if (heightPx > baseH) {   // larger than her window: the window grows first, the body from what showed
            int old = baseH;
            stopResize();
            baseH = heightPx;
            if (!swapNow(pack, form)) { baseH = old; return false; }
            startResize(now, shown / heightPx, 1f, null, 0);
            return true;
        }
        // inside her window now; a smaller one follows when the body is there
        startResize(now, shown / baseH, heightPx / (float) baseH, heightPx < baseH ? pack : null, heightPx < baseH ? heightPx : 0);
        return false;
    }

    private void startResize(long now, float from, float to, Pack pack, int height) {
        resizing = true;
        resizeAt = now;
        resizeFrom = Math.max(0.1f, from);
        resizeTo = to;
        resizePack = pack;
        resizeH = height;
    }

    private void stopResize() {
        resizing = false;
        resizeFrom = resizeTo = 1f;
        resizePack = null;
        resizeH = 0;
    }

    /** the body's scale in her window now (the size change), 1 = none */
    private float resizeScale(long now) {
        if (!resizing) return 1f;
        long t = now - resizeAt;
        if (t >= RESIZE_MS) return resizeTo;
        return resizeFrom + (resizeTo - resizeFrom) * backOut(Math.max(0f, t / (float) RESIZE_MS), RESIZE_BACK);
    }

    /** ease-out-back: passes 1 by a little and settles */
    private static float backOut(float p, float k) {
        float u = p - 1f;
        return 1f + (k + 1f) * u * u * u + k * u * u;
    }

    /** her window took another size during tick (a shrink's end): the service lays it out again */
    boolean takeResized() {
        boolean r = resized;
        resized = false;
        return r;
    }

    /** the size change is playing */
    boolean resizing() { return resizing; }

    /** The keyboard came up (true) or went (false): she shrinks away and fades, or comes back with a small bounce. */
    void typing(boolean on) {
        if (on == typingHide) return;
        long now = SystemClock.uptimeMillis();
        typeAlphaFrom = typingAlpha(now);
        typeScaleFrom = typingScale(now);
        typingHide = on;
        typingAt = now;
    }

    /** hidden for the keyboard and faded all the way */
    boolean typingGone() { return typingHide && typingP(SystemClock.uptimeMillis()) >= 1f; }

    private float typingP(long now) {
        long d = typingHide ? TYPE_OUT_MS : TYPE_IN_MS, t = now - typingAt;
        return t >= d ? 1f : Math.max(0f, t / (float) d);
    }

    private float typingAlpha(long now) {
        float p = typingP(now);
        if (typingHide) return typeAlphaFrom * (1f - p);
        float q = 1f - p;
        return typeAlphaFrom + (1f - typeAlphaFrom) * (1f - q * q * q);
    }

    private float typingScale(long now) {
        float p = typingP(now);
        if (typingHide) return typeScaleFrom + (TYPE_SMALL - typeScaleFrom) * p * p;
        return typeScaleFrom + (1f - typeScaleFrom) * backOut(p, TYPE_BACK);
    }

    /** the shown form's standing drawing at her size, for the summon widget; null without the core */
    Bitmap still() {
        if (core == 0 || w <= 0 || h <= 0) return null;
        Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        return nStill(core, b) ? b : null;
    }

    /** each frame (and before she arrives): the waiting pack goes in once her teleport out has hidden her, or at
     *  once when the switch was cancelled (she left or vanished); true when the form changed */
    boolean stepSwap() {
        if (core == 0 || pending == null) return false;
        boolean ready = nMorphReady(core);
        if (!ready && nMorphing(core)) return false;
        Pack pack = pending;
        String to = pendingForm;
        pending = null;
        pendingForm = null;
        boolean ok = swapNow(pack, to);
        if (ready) nMorphIn(core);
        return ok;
    }

    /** the pack in place: the brain stays; the window takes the form's size and moves so her feet stay put */
    private boolean swapNow(Pack pack, String to) {
        if (resizeH > 0 && pack != resizePack) {   // a form switch during a shrink: the new form takes the new size
            baseH = resizeH;
            stopResize();
        }
        int[] win = window(baseH, pack.size);
        int nw = win[0], nh = win[1];
        int dpi = Math.max(24, Math.round(96f * nh / pack.size[1]));
        int ox = x, oy = y, ow = w, oh = h;
        if (nSwap(core, pack.pack, pack.clips, nw, nh, dpi, 16667) == 0) return false;
        if (picture.getWidth() != nw || picture.getHeight() != nh) picture = Bitmap.createBitmap(nw, nh, Bitmap.Config.ARGB_8888);
        if (pivot != null && canvasSize != null && pack.pivot != null) {
            int dx = Math.round(pivot[0] * ow / (float) canvasSize[0]) - Math.round(pack.pivot[0] * nw / (float) pack.size[0]);
            int dy = Math.round(pivot[1] * oh / (float) canvasSize[1]) - Math.round(pack.pivot[1] * nh / (float) pack.size[1]);
            x = ox + dx;
            y = oy + dy;
            nMove(core, x, y);
        }
        w = nw;
        h = nh;
        pivot = pack.pivot;
        canvasSize = pack.size;
        this.form = to;
        return true;
    }

    /** the usable screen (without system bars) and the whole screen, after a rotation */
    void area(Rect work, Rect screen) {
        this.work.set(work);
        this.screen.set(screen);
        if (core != 0) nWork(core, rects());
    }

    /** one refresh: updates visible/x/y; true when the picture changed */
    boolean tick() {
        if (core == 0) return false;
        long now = SystemClock.uptimeMillis();
        boolean effect = resizing || typingP(now) < 1f;   // a frame of an effect: drawn again (and once after its end)
        boolean drawAgain = effect || effectLast;
        effectLast = effect;
        if (resizing && now - resizeAt >= RESIZE_MS) {     // the size change ends; a shrink takes the smaller pack now
            Pack p = resizePack;
            int nh = resizeH;
            stopResize();
            if (p != null && nh > 0) {
                baseH = nh;
                if (swapNow(p, form)) resized = true;
            }
        }
        boolean changed = nTick(core, picture, out) != 0 || drawAgain;
        visible = out[0] != 0;
        x = out[1];
        y = out[2];
        if (alpha != out[3]) {
            alpha = out[3];
            changed = true;
        }
        if (fx != out[4] || fxSheet != out[5] || white != out[6] || scale != out[7]) {
            fx = out[4];
            fxSheet = out[5];
            changed = true;
        }
        white = out[6];
        scale = out[7] > 0 ? out[7] : 1000;
        scaleOx = out[8];
        scaleOy = out[9];
        return changed;
    }

    /** rgb toward 255, alpha kept: the drawing turns into a white silhouette (evolution, the size change's pulse) */
    private void tint(int level) {
        int key = level | (night << 9);   // the white level is 0..255
        if (key == whiteShown) return;
        whiteShown = key;
        if (level <= 0 && night <= 0) { paint.setColorFilter(null); return; }
        float k = level / 255f, keep = 1f - k, add = 255f * k;
        float[] f = Aware.nightFactors(night);   // a little darker and warmer after dark, under the white pulse
        paint.setColorFilter(new ColorMatrixColorFilter(new ColorMatrix(new float[]{
                keep * f[0], 0, 0, 0, add, 0, keep * f[1], 0, 0, add, 0, 0, keep * f[2], 0, add, 0, 0, 0, 1, 0})));
    }

    /** 밤에는 어둡게: the tint step 0..16 she is drawn with (Aware); the drawing follows on the next frame */
    void night(int step) { night = Math.max(0, Math.min(16, step)); }

    /** the surroundings she reacts to: a mask of the core's TM_AMB_* (1 music, 4 the night mode's yawns, 8 hungry) */
    void ambient(int mask) { if (core != 0) nAmbient(core, mask); }

    /** finger in screen coordinates: 0 down, 1 move, 2 up or cancel */
    boolean touch(int what, int fx, int fy) {
        if (core != 0) return nTouch(core, what, fx, fy);
        if (what == 0) { pressX = fx; pressY = fy; startX = x; startY = y; return false; }
        x = Math.max(screen.left, Math.min(startX + fx - pressX, screen.right - w));
        y = Math.max(screen.top, Math.min(startY + fy - pressY, screen.bottom - h));
        return what == 2 && Math.abs(fx - pressX) < 4 && Math.abs(fy - pressY) < 4;
    }

    /** another device took her: she fades out in place; visible turns false when she is gone */
    void leave() {
        if (core != 0) nLeave(core, true);
        else visible = false;
    }

    void vanish() {
        if (core != 0) nLeave(core, false);
        visible = false;
    }

    void resumeHere() {
        if (core != 0) { nArrive(core, false); tick(); }
        else visible = true;
    }

    /** she comes to this device: continue from the shared state, fade in at the restored position */
    void arrive(Object state) {
        if (core != 0) {
            if (state != null && state != org.json.JSONObject.NULL) {
                String s = state.toString();
                if (!s.isEmpty()) nLoad(core, s);
            }
            nArrive(core, true);
            tick();
        } else visible = true;
    }

    /** the account's pet switches: roam false keeps her where she is;
     *  play false stops exploring, scampers and pointer play (PC [secretary] roam / play) */
    void flags(boolean roam, boolean play) { if (core != 0) nFlags(core, roam, play); }

    /** 날씨 기분: the module's mood from the agenda service ("rain", "clear", else none); she washes and settles more in
     *  the rain and plays more on a clear day (tailmon_core.c tm_core_set_weather), with the clips she already has */
    void weather(String mood) {
        if (core != 0) nWeather(core, "rain".equals(mood) ? 2 : "clear".equals(mood) ? 1 : 0);
    }

    /** the bubble is open beside her: she stops where she is and starts nothing new until it closes */
    void bubble(boolean open) { if (core != 0) nBubble(core, open); }

    /** the screen came on after ms of dark: she slept through a long one, wakes and greets once */
    void back(long ms) { if (core != 0) nBack(core, ms); }

    /** she lies asleep or resting now (the home-screen widget's state) */
    boolean sleeping() { return core != 0 && nSleeping(core); }

    /** a file delivery (docs/SERVER.md "Parcels"): 1 she puts the bag on and holds still, 2 she takes it off, 0 ends it */
    void parcel(int phase) { if (core != 0) nParcel(core, phase); }

    /** 0 no phase, 1 its clip plays, 2 it has played (without a core there is no clip: 2 at once) */
    int parcelState() { return core != 0 ? nParcelState(core) : 2; }

    /** 제자리로: put her at (px, py), clamped to the usable screen, and make it her home */
    void place(int px, int py) {
        if (core != 0) nPlace(core, px, py);
        else {
            x = Math.max(work.left, Math.min(px, work.right - w));
            y = Math.max(work.top, Math.min(py, work.bottom - h));
        }
    }

    /** the shared state blob for tailmon/presence; "" keeps what the server has */
    String state() { return core != 0 ? nSave(core) : ""; }

    void draw(Canvas canvas, int cw, int ch) {
        if (picture != null) {
            long now = SystemClock.uptimeMillis();
            // the core's scale (an evolving form grows), the size change and typing, all about her ground point
            float k = (scale < 1000 ? scale / 1000f : 1f) * resizeScale(now) * typingScale(now);
            float fx0 = scaleOx / 1000f, fy0 = scaleOy / 1000f;
            if (scale >= 1000 && pivot != null && canvasSize != null) {
                fx0 = pivot[0] / (float) canvasSize[0];
                fy0 = pivot[1] / (float) canvasSize[1];
            }
            if (Math.abs(k - 1f) < 0.0005f) bodyDst.set(0, 0, cw, ch);
            else {
                float ox = cw * fx0, oy = ch * fy0;
                bodyDst.set(ox - ox * k, oy - oy * k, ox + (cw - ox) * k, oy + (ch - oy) * k);
            }
            int pulse = 0;
            if (resizing && now - resizeAt < RESIZE_WHITE_MS)
                pulse = Math.round(RESIZE_WHITE * (1f - (now - resizeAt) / (float) RESIZE_WHITE_MS));
            tint(Math.max(white, pulse));
            paint.setAlpha(Math.round(alpha * typingAlpha(now)));
            canvas.drawBitmap(picture, null, bodyDst, paint);
        }
        Bitmap sheet = fx >= 0 ? effectSheet(fxSheet) : null;
        if (sheet != null && fx < FX_FRAMES[fxSheet]) {
            int fw = sheet.getWidth() / FX_FRAMES[fxSheet];
            // the cell's width, standing on its bottom edge, over her (its alpha is its brightness)
            canvas.drawBitmap(sheet, new Rect(fx * fw, 0, (fx + 1) * fw, sheet.getHeight()),
                    new Rect(0, ch - cw, cw, ch), fxPaint);
        }
    }

    private Bitmap effectSheet(int which) {
        if (which < 0 || which >= FX_FILES.length) return null;
        if (!fxTried[which]) {
            fxTried[which] = true;
            try (InputStream in = assets.open(FX_FILES[which])) {
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inScaled = false;
                fxSheets[which] = BitmapFactory.decodeStream(in, null, o);
            } catch (IOException e) {
                fxSheets[which] = null;   // no sheet: the body effect only
            }
        }
        return fxSheets[which];
    }

    void close() {
        if (core != 0) { nDestroy(core); core = 0; }
    }

    private static native long nCreate(byte[] pack, byte[] clips, int w, int h, int dpi, int refreshUs, int slop, int[] rects, int x, int y, int seed);
    private static native int nSwap(long core, byte[] pack, byte[] clips, int w, int h, int dpi, int refreshUs);
    private static native void nDestroy(long core);
    private static native void nWork(long core, int[] rects);
    private static native int nTick(long core, Bitmap bitmap, int[] out);
    private static native boolean nTouch(long core, int what, int x, int y);
    private static native String nSave(long core);
    private static native boolean nLoad(long core, String json);
    private static native void nLeave(long core, boolean teleport);
    private static native void nArrive(long core, boolean teleport);
    private static native void nFlags(long core, boolean roam, boolean play);
    private static native void nWeather(long core, int kind);
    private static native void nAmbient(long core, int mask);
    private static native void nBubble(long core, boolean open);
    private static native void nBack(long core, long ms);
    private static native boolean nSleeping(long core);
    private static native void nParcel(long core, int phase);
    private static native int nParcelState(long core);
    private static native void nPlace(long core, int x, int y);
    private static native void nMove(long core, int x, int y);
    private static native boolean nStill(long core, Bitmap bitmap);
    private static native void nMorphOut(long core);
    private static native void nEvolveOut(long core);
    private static native boolean nMorphReady(long core);
    private static native boolean nMorphing(long core);
    private static native void nMorphIn(long core);
}
