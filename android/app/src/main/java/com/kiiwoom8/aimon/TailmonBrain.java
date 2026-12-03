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

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;

/* Tailmon's look and behavior for the overlay: the portable core from Aimon (tailmon_core.c, built into
   libtailmon.so with cpp/tailmon_jni.c; contract in tailmon_core.h) with a form's motion pack (docs/SPECIES.md 8).
   Nyamo's pack is the APK asset; any other form's is fetched on demand into filesDir/packs (AimonPacks.java). The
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
    private int scale = 1000, scaleOx = 500, scaleOy = 1000;   // her body's size in 1/1000 and its origin (ground)
    private final Paint fxPaint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final Rect bodyDst = new Rect();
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
            h = Math.max(1, Math.round(baseH * size[1] / (float) PARTNER_CANVAS));
            pivot = pack.pivot;
            canvasSize = size;
            w = Math.max(1, Math.round(h * size[0] / (float) size[1]));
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

    /** A form's pack bytes and 1x canvas, from the APK (Nyamo) or the downloaded cache. */
    private static final class Pack {
        byte[] pack, clips;
        int[] size, pivot;
        static Pack open(Context c, String form) {
            try {
                byte[] p, cl;
                if ("nyamo".equals(form)) {
                    AssetManager am = c.getAssets();
                    p = readAll(am.open("nyamo-z.vtm"));
                    cl = readAll(am.open("nyamo.clips"));
                } else {
                    File dir = AimonPacks.dir(c);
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

    /** The pet `size` setting changed: her partner-canvas height is now heightPx. The form showing is re-read and
     *  swapped in at the new size (the brain stays, her feet stay put); a switch still waiting takes the new size when
     *  it lands. True when her size on screen changed now. */
    boolean resize(Context c, int heightPx) {
        if (heightPx <= 0 || heightPx == baseH) return false;
        baseH = heightPx;
        if (core == 0) {   // the still picture
            h = heightPx;
            w = Math.max(1, Math.round(h * picture.getWidth() / (float) picture.getHeight()));
            return true;
        }
        Pack pack = Pack.open(c, form);
        return pack != null && pack.size != null && swapNow(pack, form);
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
        int nh = Math.max(1, Math.round(baseH * pack.size[1] / (float) PARTNER_CANVAS));
        int nw = Math.max(1, Math.round(nh * pack.size[0] / (float) pack.size[1]));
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
        boolean changed = nTick(core, picture, out) != 0;
        visible = out[0] != 0;
        x = out[1];
        y = out[2];
        if (paint.getAlpha() != out[3]) {
            paint.setAlpha(out[3]);
            changed = true;
        }
        if (fx != out[4] || fxSheet != out[5] || white != out[6] || scale != out[7]) {
            fx = out[4];
            fxSheet = out[5];
            changed = true;
        }
        if (white != out[6]) {
            white = out[6];
            if (white <= 0) paint.setColorFilter(null);
            else {   // rgb toward 255, alpha kept: the drawing turns into a white silhouette
                float k = white / 255f, keep = 1f - k, add = 255f * k;
                paint.setColorFilter(new ColorMatrixColorFilter(new ColorMatrix(new float[]{
                        keep, 0, 0, 0, add, 0, keep, 0, 0, add, 0, 0, keep, 0, add, 0, 0, 0, 1, 0})));
            }
        }
        scale = out[7] > 0 ? out[7] : 1000;
        scaleOx = out[8];
        scaleOy = out[9];
        return changed;
    }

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

    /** the bubble is open beside her: she stops where she is and starts nothing new until it closes */
    void bubble(boolean open) { if (core != 0) nBubble(core, open); }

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
            if (scale >= 1000) bodyDst.set(0, 0, cw, ch);
            else {   // an evolving form grows from her ground point (TmFrame.scale_ox / scale_oy)
                float k = scale / 1000f, ox = cw * scaleOx / 1000f, oy = ch * scaleOy / 1000f;
                bodyDst.set(Math.round(ox - ox * k), Math.round(oy - oy * k),
                        Math.round(ox + (cw - ox) * k), Math.round(oy + (ch - oy) * k));
            }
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
    private static native void nBubble(long core, boolean open);
    private static native void nPlace(long core, int x, int y);
    private static native void nMove(long core, int x, int y);
    private static native boolean nStill(long core, Bitmap bitmap);
    private static native void nMorphOut(long core);
    private static native void nEvolveOut(long core);
    private static native boolean nMorphReady(long core);
    private static native boolean nMorphing(long core);
    private static native void nMorphIn(long core);
}
