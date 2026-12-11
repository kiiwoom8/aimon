package com.kiiwoom8.aimon;

/* The arithmetic of the phone's 캡처 (Snip, SnipActivity): rectangles, their corner handles and the freeform lasso, all in
   the picture's own pixels. No Android classes, so the JVM tests it (androidTest/SnipGeometryTest.java). */
final class SnipGeometry {
    private SnipGeometry() {}

    /** the editor's tools (snip_mode: rect, free, screen; the phone has no windows, so `window` opens as screen) */
    static final int RECT = 0, FREE = 1, SCREEN = 2;

    /** the corners of a rectangle {l, t, r, b} */
    static final int NONE = 0, TL = 1, TR = 2, BL = 3, BR = 4, INSIDE = 5;

    /** the smallest side a selection may have, in picture pixels */
    static final int MIN_SIDE = 24;

    static int toolOf(String mode) {
        if ("free".equals(mode)) return FREE;
        if ("screen".equals(mode) || "window".equals(mode)) return SCREEN;
        return RECT;
    }

    static String modeOf(int tool) {
        return tool == FREE ? "free" : tool == SCREEN ? "screen" : "rect";
    }

    /** two corners, in any order, as {l, t, r, b} inside 0..w x 0..h */
    static int[] rect(float x0, float y0, float x1, float y1, int w, int h) {
        int l = clamp(Math.round(Math.min(x0, x1)), 0, w), r = clamp(Math.round(Math.max(x0, x1)), 0, w);
        int t = clamp(Math.round(Math.min(y0, y1)), 0, h), b = clamp(Math.round(Math.max(y0, y1)), 0, h);
        return new int[]{l, t, r, b};
    }

    static boolean usable(int[] r) {
        return r != null && r[2] - r[0] >= MIN_SIDE && r[3] - r[1] >= MIN_SIDE;
    }

    /** which corner of r (within `slop`) the point is on, INSIDE when it is in the body, else NONE; the nearest corner wins */
    static int handleAt(int[] r, float x, float y, float slop) {
        float[] cx = {r[0], r[2], r[0], r[2]}, cy = {r[1], r[1], r[3], r[3]};
        int best = NONE;
        float bestD = slop * slop;
        for (int i = 0; i < 4; i++) {
            float d = (x - cx[i]) * (x - cx[i]) + (y - cy[i]) * (y - cy[i]);
            if (d <= bestD) { bestD = d; best = TL + i; }
        }
        if (best != NONE) return best;
        return x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3] ? INSIDE : NONE;
    }

    /** r with `handle` dragged to (x, y): the opposite corner stays, the sides never cross or get thinner than MIN_SIDE;
     *  INSIDE moves the whole rectangle by (dx, dy) and keeps it in the picture */
    static int[] drag(int[] r, int handle, float x, float y, float dx, float dy, int w, int h) {
        int[] o = r.clone();
        if (handle == INSIDE) {
            int mx = clamp(Math.round(dx), -r[0], w - r[2]), my = clamp(Math.round(dy), -r[1], h - r[3]);
            return new int[]{r[0] + mx, r[1] + my, r[2] + mx, r[3] + my};
        }
        int px = clamp(Math.round(x), 0, w), py = clamp(Math.round(y), 0, h);
        if (handle == TL || handle == BL) o[0] = Math.min(px, r[2] - MIN_SIDE);
        if (handle == TR || handle == BR) o[2] = Math.max(px, r[0] + MIN_SIDE);
        if (handle == TL || handle == TR) o[1] = Math.min(py, r[3] - MIN_SIDE);
        if (handle == BL || handle == BR) o[3] = Math.max(py, r[1] + MIN_SIDE);
        o[0] = Math.max(0, o[0]);
        o[1] = Math.max(0, o[1]);
        o[2] = Math.min(w, o[2]);
        o[3] = Math.min(h, o[3]);
        return o;
    }

    /** the lasso's bounding box {l, t, r, b} in 0..w x 0..h; null when it has fewer than three points or is thinner than MIN_SIDE */
    static int[] bounds(float[] xs, float[] ys, int n, int w, int h) {
        if (n < 3) return null;
        float l = xs[0], r = xs[0], t = ys[0], b = ys[0];
        for (int i = 1; i < n; i++) {
            l = Math.min(l, xs[i]);
            r = Math.max(r, xs[i]);
            t = Math.min(t, ys[i]);
            b = Math.max(b, ys[i]);
        }
        int[] box = rect(l, t, r, b, w, h);
        return usable(box) ? box : null;
    }

    /** the point is inside the closed polygon (the even-odd rule) */
    static boolean inside(float[] xs, float[] ys, int n, float x, float y) {
        boolean in = false;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            if ((ys[i] > y) != (ys[j] > y) && x < (xs[j] - xs[i]) * (y - ys[i]) / (ys[j] - ys[i]) + xs[i]) in = !in;
        }
        return in;
    }

    /** The lasso's cut of `src` (w x h, ARGB): the pixels inside the polygon inside `box` stay, the others become fully
     *  transparent (0). Row by row (the crossings of the row's middle with the polygon's edges), so a full screen is quick. */
    static int[] lassoPixels(int[] src, int w, int h, float[] xs, float[] ys, int n, int[] box) {
        int bw = box[2] - box[0], bh = box[3] - box[1];
        int[] out = new int[bw * bh];
        float[] cross = new float[n];
        for (int y = 0; y < bh; y++) {
            float yy = box[1] + y + 0.5f;
            int k = 0;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                if ((ys[i] > yy) != (ys[j] > yy)) cross[k++] = (xs[j] - xs[i]) * (yy - ys[i]) / (ys[j] - ys[i]) + xs[i];
            }
            java.util.Arrays.sort(cross, 0, k);
            for (int c = 0; c + 1 < k; c += 2) {
                int from = Math.max(box[0], (int) Math.ceil(cross[c] - 0.5f)), to = Math.min(box[2] - 1, (int) Math.ceil(cross[c + 1] - 0.5f) - 1);
                for (int x = from; x <= to; x++) {
                    if (x >= 0 && x < w && box[1] + y < h) out[y * bw + (x - box[0])] = src[(box[1] + y) * w + x];
                }
            }
        }
        return out;
    }

    /** A picture a protected window left black (a secure window is captured as black pixels): every sampled pixel on a
     *  grid is black. `px` is w x h ARGB. A picture that is black for another reason is told the same: there is nothing to keep. */
    static boolean blank(int[] px, int w, int h) {
        if (w <= 0 || h <= 0 || px.length < w * h) return true;
        int stepX = Math.max(1, w / 48), stepY = Math.max(1, h / 48);
        for (int y = 0; y < h; y += stepY) {
            for (int x = 0; x < w; x += stepX) {
                if ((px[y * w + x] & 0x00FFFFFF) != 0) return false;
            }
        }
        return true;
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }
}
