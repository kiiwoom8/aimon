package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import java.util.HashMap;

/* Google's own icons (res/drawable-nodpi google_g / google_keep / google_calendar: the official files, assets/icons/google/ in the
   repository). Never redrawn, never recoloured; the picture is only scaled down, once per size and kept. Local files only. */
final class GoogleIcon {
    private GoogleIcon() {}

    static final int G = R.drawable.google_g, KEEP = R.drawable.google_keep, CALENDAR = R.drawable.google_calendar;

    private static final HashMap<Long, Bitmap> SCALED = new HashMap<>();

    /** the icon `res` at `dp` dp square (a bitmap of the screen's pixels, scaled with filtering) */
    static synchronized Bitmap bitmap(Context c, int res, float dp) {
        int px = Math.max(1, Math.round(dp * c.getResources().getDisplayMetrics().density));
        long key = ((long) res << 16) | px;
        Bitmap b = SCALED.get(key);
        if (b != null) return b;
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inScaled = false;   // the file's own pixels, scaled below
        Bitmap src = BitmapFactory.decodeResource(c.getResources(), res, o);
        if (src == null) return null;
        b = src;
        while (b.getWidth() >= px * 2) {   // halve while it is at least twice the target: a single big step looks jagged
            Bitmap half = Bitmap.createScaledBitmap(b, b.getWidth() / 2, b.getHeight() / 2, true);
            if (b != src) b.recycle();
            b = half;
        }
        if (b.getWidth() != px) {
            Bitmap fit = Bitmap.createScaledBitmap(b, px, px, true);
            if (b != src) b.recycle();
            b = fit;
        }
        if (b != src) src.recycle();
        SCALED.put(key, b);
        return b;
    }

    static Drawable drawable(Context c, int res, float dp) {
        Bitmap b = bitmap(c, res, dp);
        return b == null ? null : new BitmapDrawable(c.getResources(), b);
    }
}
