package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.os.SystemClock;
import android.view.View;

import java.io.File;

/** Sparse decoded amplitude samples from the selected file; it never reads the file on the UI thread. */
final class AlarmToneWave extends View {
    private final float[] peaks = new float[32];
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private volatile boolean stopped;

    AlarmToneWave(Context context, File file, long duration) {
        super(context);
        setContentDescription(Tx.t("CK_TONE_WAVE"));
        paint.setColor(0xff5d75b5);
        paint.setStrokeWidth(Math.max(1, getResources().getDisplayMetrics().density * 2));
        new Thread(() -> {
            long deadline = SystemClock.elapsedRealtime() + 10000L;
            for (int i = 0; i < peaks.length && !stopped && SystemClock.elapsedRealtime() < deadline; i++) {
                long start = duration * i / peaks.length;
                long end = Math.min(duration, start + 100);
                if (end <= start) continue;
                try {
                    byte[] data = AlarmToneDecode.decode(file, start, end).data;
                    int peak = 0;
                    for (int j = 0; j + 1 < data.length; j += 2) {
                        int value = (short) ((data[j] & 255) | (data[j + 1] << 8));
                        peak = Math.max(peak, Math.abs(value));
                    }
                    final int bin = i;
                    final float value = Math.min(1f, peak / 32768f);
                    post(() -> { peaks[bin] = value; invalidate(); });
                } catch (Exception ignored) { /* no sample for this position */ }
            }
        }, "aimon-tone-wave").start();
    }

    @Override protected void onDetachedFromWindow() { stopped = true; super.onDetachedFromWindow(); }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float middle = getHeight() / 2f;
        for (int i = 0; i < peaks.length; i++) {
            float x = (i + 0.5f) * getWidth() / peaks.length;
            float y = Math.max(1, peaks[i] * middle);
            canvas.drawLine(x, middle - y, x, middle + y, paint);
        }
    }
}
