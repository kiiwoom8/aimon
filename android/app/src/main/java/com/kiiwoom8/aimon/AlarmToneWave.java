package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;

import java.io.File;

/**
 * The sound's waveform with the chosen part on it: 64 amplitude bins decoded off the UI thread, two handles to drag, and a
 * playhead. It owns no part: the editor does (AlarmToneRange) and tells it through setPart; a drag is reported through the
 * Listener and the editor answers with setPart.
 */
final class AlarmToneWave extends View {
    interface Listener {
        /** the handle (start or end) was dragged to this ms of the sound */
        void onMove(boolean start, long ms);
        /** a drag began (the preview stops) */
        void onGrab();
    }

    static final int BINS = 64;
    private final float[] peaks = new float[BINS];
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF box = new RectF();
    private final long duration;
    private final PetBubble.Theme theme;
    private final float dp;
    private volatile boolean stopped;
    private long start, end, playhead = -1;
    private int grabbed;   // 0 none, 1 start, 2 end
    private Listener listener;

    AlarmToneWave(Context context, File file, long duration, PetBubble.Theme theme) {
        super(context);
        this.duration = Math.max(1, duration);
        this.theme = theme;
        this.dp = getResources().getDisplayMetrics().density;
        setContentDescription(Tx.t("CK_TONE_WAVE"));
        new Thread(() -> {
            long deadline = SystemClock.elapsedRealtime() + 10000L;
            for (int i = 0; i < BINS && !stopped && SystemClock.elapsedRealtime() < deadline; i++) {
                long from = this.duration * i / BINS;
                long to = Math.min(this.duration, from + 100);
                if (to <= from) continue;
                try {
                    byte[] data = AlarmToneDecode.decode(file, from, to).data;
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

    void setListener(Listener l) { listener = l; }

    /** the chosen part, ms of the sound */
    void setPart(long s, long e) {
        if (s == start && e == end) return;
        start = s;
        end = e;
        invalidate();
    }

    /** the playing position in ms, or -1 for none */
    void setPlayhead(long ms) {
        if (ms == playhead) return;
        playhead = ms;
        invalidate();
    }

    /* ms <-> x over [inset, width - inset]: a part that starts at 0 or ends at the duration keeps its handle whole and grabbable */
    private float inset() { return 12 * dp; }

    private float span() { return Math.max(1f, getWidth() - 2 * inset()); }

    private float x(long ms) { return inset() + span() * Math.max(0, Math.min(duration, ms)) / (float) duration; }

    private long ms(float x) { return Math.round(duration * Math.max(0f, Math.min(1f, (x - inset()) / span()))); }

    @Override protected void onDetachedFromWindow() { stopped = true; super.onDetachedFromWindow(); }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        if (listener == null || getWidth() <= 0) return false;
        switch (ev.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: {
                if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(true);   // a scroll or the dialog must not take the drag
                float tx = ev.getX();
                grabbed = Math.abs(tx - x(start)) <= Math.abs(tx - x(end)) ? 1 : 2;
                if (x(start) == x(end)) grabbed = tx < x(start) ? 1 : 2;   // both at one place: the side touched picks
                listener.onGrab();
                listener.onMove(grabbed == 1, ms(tx));
                return true;
            }
            case MotionEvent.ACTION_MOVE:
                if (grabbed != 0) listener.onMove(grabbed == 1, ms(ev.getX()));
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                grabbed = 0;
                if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(false);
                return true;
            default:
                return true;
        }
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        int w = getWidth(), h = getHeight();
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(theme.surface2);
        box.set(0, 0, w, h);
        canvas.drawRoundRect(box, 10 * dp, 10 * dp, paint);
        float xs = x(start), xe = x(end), middle = h / 2f;
        paint.setColor(theme.accSoft);   // the chosen part
        canvas.drawRect(xs, 0, xe, h, paint);
        paint.setStrokeWidth(Math.max(1f, span() / BINS * 0.55f));
        paint.setStrokeCap(Paint.Cap.ROUND);
        for (int i = 0; i < BINS; i++) {
            float bx = inset() + (i + 0.5f) * span() / BINS;
            float y = Math.max(1.5f * dp, peaks[i] * (middle - 12 * dp));
            paint.setColor(bx >= xs && bx <= xe ? theme.acc : (theme.ink3 & 0x00ffffff) | 0x99000000);
            canvas.drawLine(bx, middle - y, bx, middle + y, paint);
        }
        paint.setStrokeCap(Paint.Cap.BUTT);
        if (playhead >= 0) {
            paint.setColor(theme.ink);
            paint.setStrokeWidth(2 * dp);
            float px = x(playhead);
            canvas.drawLine(px, 0, px, h, paint);
        }
        paint.setColor(theme.acc);
        paint.setStrokeWidth(3 * dp);
        canvas.drawLine(xs, 0, xs, h, paint);
        canvas.drawLine(xe, 0, xe, h, paint);
        paint.setStyle(Paint.Style.FILL);
        float knob = 9 * dp;   // a knob on each handle: the start's at the top, the end's at the bottom, so two close ones stay apart
        canvas.drawCircle(xs, knob, knob, paint);
        canvas.drawCircle(xe, h - knob, knob, paint);
    }
}
