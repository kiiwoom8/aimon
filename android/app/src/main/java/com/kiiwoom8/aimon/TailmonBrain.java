package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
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
    private final int[] out = new int[5];
    private final AssetManager assets;
    private Bitmap fxSheet;               // the teleport effect strip (assets teleport.png), loaded on first use
    private boolean fxTried;
    private int fx = -1;                  // the effect drawing over her now, -1 none
    private final Paint fxPaint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private static final int FX_FRAMES = 12;   // tailmon_core.h TM_TELEPORT_FX_FRAMES
    private final Rect work = new Rect(), screen = new Rect();
    private int pressX, pressY, startX, startY;
    private String form = "nyamo";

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
        Pack pack = Pack.open(c, "nyamo");
        int[] size = pack == null ? null : pack.size;
        if (LIB && pack != null && size != null) {
            h = heightPx;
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
        int[] size;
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

    /** Swap the form's pack in place (docs/SPECIES.md 8): the brain stays, only the pictures change. Returns false
     *  when the pack cannot be read (the current pet stays). */
    boolean swap(Context c, String to) {
        if (core == 0 || to.equals(form)) return false;
        Pack pack = Pack.open(c, to);
        if (pack == null || pack.size == null) return false;
        int nh = h;
        int nw = Math.max(1, Math.round(nh * pack.size[0] / (float) pack.size[1]));
        int dpi = Math.max(24, Math.round(96f * nh / pack.size[1]));
        if (nSwap(core, pack.pack, pack.clips, nw, nh, dpi, 16667) == 0) return false;
        if (picture.getWidth() != nw || picture.getHeight() != nh) picture = Bitmap.createBitmap(nw, nh, Bitmap.Config.ARGB_8888);
        w = nw;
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
        if (fx != out[4]) {
            fx = out[4];
            changed = true;
        }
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

    /** the bubble is open beside her: she brakes to a stop and starts nothing new until it closes */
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
        if (picture != null) canvas.drawBitmap(picture, null, new Rect(0, 0, cw, ch), paint);
        if (fx >= 0 && teleportSheet() != null) {
            int fw = fxSheet.getWidth() / FX_FRAMES;
            // the cell's width, standing on its bottom edge, over her (its alpha is its brightness)
            canvas.drawBitmap(fxSheet, new Rect(fx * fw, 0, (fx + 1) * fw, fxSheet.getHeight()),
                    new Rect(0, ch - cw, cw, ch), fxPaint);
        }
    }

    private Bitmap teleportSheet() {
        if (!fxTried) {
            fxTried = true;
            try (InputStream in = assets.open("teleport.png")) {
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inScaled = false;
                fxSheet = BitmapFactory.decodeStream(in, null, o);
            } catch (IOException e) {
                fxSheet = null;   // no sheet: the teleport is a fade only
            }
        }
        return fxSheet;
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
}
