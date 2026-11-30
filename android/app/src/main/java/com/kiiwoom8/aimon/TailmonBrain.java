package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;

import java.io.IOException;
import java.io.InputStream;

/* Tailmon's look and behavior for the overlay: the portable core from Aimon (tailmon_core.c, built into
   libtailmon.so with cpp/tailmon_jni.c; contract in tailmon_core.h) with the motion pack asset
   motion-z.bin. The core decides where she is (the window follows x/y), what she does, the leave/arrive
   walks and the state blob handed between devices. Main thread only.
   Without the library or the asset (a missing native asset) she is one still frame that can be
   dragged, shown and hidden. */
final class TailmonBrain {
    private static final boolean LIB = load();

    private long core;
    private int w, h, x, y;
    private boolean visible;
    private Bitmap picture;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final int[] out = new int[3];
    private final Rect work = new Rect(), screen = new Rect();
    private int pressX, pressY, startX, startY;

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
        this.work.set(work);
        this.screen.set(screen);
        this.x = x;
        this.y = y;
        int[] size = LIB ? packSize(c.getAssets()) : null;
        if (size != null) {
            h = heightPx;
            w = Math.max(1, Math.round(h * size[0] / (float) size[1]));
            /* the core measures in 96-dpi pixels; this dpi keeps its distances in proportion to her size, as on a PC
               where the pack is drawn at its own size */
            int dpi = Math.max(24, Math.round(96f * h / size[1]));
            core = nCreate(c.getAssets(), w, h, dpi, 33333, android.view.ViewConfiguration.get(c).getScaledTouchSlop(), rects(), x, y, (int) System.nanoTime());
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

    /** The form's 1x canvas from its clip table ("form <id> canvas <w> <h> ..."; the pack itself is drawn at 2x):
     *  her window keeps its shape and the core's 96-dpi distances its proportion. Null without the pack. */
    private static int[] packSize(AssetManager am) {
        try (InputStream pack = am.open("nyamo-z.vtm");
             java.io.BufferedReader in = new java.io.BufferedReader(new java.io.InputStreamReader(am.open("nyamo.clips")))) {
            if (pack.read() != 'V') return null;
            for (String line; (line = in.readLine()) != null; ) {
                String[] t = line.trim().split(" +");
                if (t.length >= 5 && t[0].equals("form") && t[2].equals("canvas"))
                    return new int[]{Integer.parseInt(t[3]), Integer.parseInt(t[4])};
            }
            return null;
        } catch (IOException | NumberFormatException e) {
            return null;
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

    /** the usable screen (without system bars) and the whole screen, after a rotation */
    void area(Rect work, Rect screen) {
        this.work.set(work);
        this.screen.set(screen);
        if (core != 0) nWork(core, rects());
    }

    /** one refresh (30 fps): updates visible/x/y; true when the picture changed */
    boolean tick() {
        if (core == 0) return false;
        boolean changed = nTick(core, picture, out) != 0;
        visible = out[0] != 0;
        x = out[1];
        y = out[2];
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

    /** another device took her: she walks off the nearest side; visible turns false when she is gone */
    void leave() {
        if (core != 0) nLeave(core);
        else visible = false;
    }

    /** she comes to this device: continue from the shared state, walk in from the side she left by */
    void arrive(Object state) {
        if (core != 0) {
            if (state != null && state != org.json.JSONObject.NULL) {
                String s = state.toString();
                if (!s.isEmpty()) nLoad(core, s);
            }
            nArrive(core, -1);
            tick();
        } else visible = true;
    }

    /** the account's pet switches: roam false keeps her where she is (walks only to leave or arrive);
     *  play false stops exploring, scampers and pointer play (PC [secretary] roam / play) */
    void flags(boolean roam, boolean play) { if (core != 0) nFlags(core, roam, play); }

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
    }

    void close() {
        if (core != 0) { nDestroy(core); core = 0; }
    }

    private static native long nCreate(AssetManager assets, int w, int h, int dpi, int refreshUs, int slop, int[] rects, int x, int y, int seed);
    private static native void nDestroy(long core);
    private static native void nWork(long core, int[] rects);
    private static native int nTick(long core, Bitmap bitmap, int[] out);
    private static native boolean nTouch(long core, int what, int x, int y);
    private static native String nSave(long core);
    private static native boolean nLoad(long core, String json);
    private static native void nLeave(long core);
    private static native void nArrive(long core, int edge);
    private static native void nFlags(long core, boolean roam, boolean play);
    private static native void nPlace(long core, int x, int y);
}
