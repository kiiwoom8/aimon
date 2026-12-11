package com.kiiwoom8.aimon;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewParent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.animation.DecelerateInterpolator;
import android.widget.Button;

import java.util.Collections;

/* 밀어서 끄기 (the owner's order, 2026-12-11; module setting `alarm_slide`): a track along the bottom of the ringing screen and
   a knob that follows the finger. Let go past 85 % of the way, or fling it past half, and it reports once (`Done`), with a
   short vibration when `buzz`; let go earlier and the knob springs back and nothing happens. Only a touch that starts on the
   knob drags it, so a stray touch on the track does nothing. For TalkBack and switch access the track is a button: activating
   it reports (a real touch never goes through `performClick`). The track is kept out of the system's back gesture. */
final class AlarmSlide extends View {
    interface Done { void slid(); }

    static final float PASS = 0.85f;            // let go past this share of the way: it reports
    static final float FLING_FROM = 0.5f;       // a fling reports from this share on ...
    static final float FLING_SPEED = 2.2f;      // ... when it moves this many ranges per second
    static final float REACHED = 0.98f;         // the knob at the end reports without waiting for the finger to lift

    private final Done done;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final float d;
    private String label;
    boolean buzz = true;
    private float progress;       // 0..1 of the way
    private boolean dragging, fired;
    private float grabDx, range, knob, pad;
    private VelocityTracker velocity;
    private ValueAnimator back;

    AlarmSlide(Context c, String label, Done done) {
        super(c);
        this.done = done;
        d = c.getResources().getDisplayMetrics().density;
        this.label = label;
        setClickable(true);
        setFocusable(true);
        setContentDescription(label);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
    }

    void setLabel(String s) {
        label = s;
        setContentDescription(s);
        invalidate();
    }

    /* what the tests read */
    float progress() { return progress; }
    float range() { return range; }
    float knobCenterX() { return pad + knob / 2 + progress * range; }
    boolean fired() { return fired; }

    /** the track shows again after it reported without ending the ring (a hard 2 slide only opens the sums): it takes touch and TalkBack anew */
    void reset() {
        if (!fired) return;
        fired = false;
        dragging = false;
        progress = 0f;
        if (back != null) back.cancel();
        invalidate();
    }

    /** whether a let-go at this share of the way (and speed in ranges per second) reports */
    static boolean passes(float share, float rangesPerSecond) {
        return share >= PASS || (share >= FLING_FROM && rangesPerSecond >= FLING_SPEED);
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        pad = 6 * d;
        knob = h - 2 * pad;
        range = Math.max(1, w - 2 * pad - knob);
        setSystemGestureExclusionRects(Collections.singletonList(new android.graphics.Rect(0, 0, w, h)));   // the back gesture must not take the slide
    }

    @Override protected void onDraw(Canvas g) {
        int w = getWidth(), h = getHeight();
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(0xff1c1f26);
        rect.set(0, 0, w, h);
        g.drawRoundRect(rect, h / 2f, h / 2f, paint);
        float x = pad + progress * range;
        paint.setColor(0x333fd3c0);   // the part the knob has covered
        rect.set(0, 0, x + knob + pad, h);
        g.drawRoundRect(rect, h / 2f, h / 2f, paint);
        paint.setColor(0xfff1f3f6);
        paint.setAlpha(Math.round(255 * Math.max(0f, 1f - progress * 1.6f)));
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setTextSize(18 * d);
        paint.setTypeface(Typeface.DEFAULT_BOLD);
        g.drawText(label, pad + knob + (w - pad - knob - pad) / 2f, h / 2f + 6.5f * d, paint);
        paint.setAlpha(255);
        paint.setColor(0xff3fd3c0);
        g.drawCircle(x + knob / 2, h / 2f, knob / 2, paint);
        paint.setColor(0xff06201c);
        paint.setTextSize(30 * d);
        g.drawText("»", x + knob / 2, h / 2f + 10 * d, paint);   // » : text, not a drawing
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (fired) return true;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: {
                float kx = pad + progress * range;
                if (e.getX() < kx - 8 * d || e.getX() > kx + knob + 8 * d) return false;   // a touch off the knob is not ours
                if (back != null) back.cancel();
                dragging = true;
                grabDx = e.getX() - kx;
                velocity = VelocityTracker.obtain();
                velocity.addMovement(e);
                ViewParent p = getParent();
                if (p != null) p.requestDisallowInterceptTouchEvent(true);
                return true;
            }
            case MotionEvent.ACTION_MOVE:
                if (!dragging) return false;
                velocity.addMovement(e);
                progress = Math.max(0f, Math.min(1f, (e.getX() - grabDx - pad) / range));
                invalidate();
                if (progress >= REACHED) report();
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL: {
                if (!dragging) return false;
                dragging = false;
                velocity.addMovement(e);
                velocity.computeCurrentVelocity(1000);
                float speed = velocity.getXVelocity() / range;
                velocity.recycle();
                velocity = null;
                if (e.getActionMasked() == MotionEvent.ACTION_UP && passes(progress, speed)) report();
                else springBack();
                return true;
            }
            default:
                return true;
        }
    }

    private void report() {
        if (fired) return;
        fired = true;
        dragging = false;
        progress = 1f;
        invalidate();
        done.slid();
        if (buzz) {   // after the answer: it stopped the ring's own vibration
            try {
                Vibrator v = getContext().getSystemService(Vibrator.class);
                if (v != null && v.hasVibrator()) v.vibrate(VibrationEffect.createOneShot(35, VibrationEffect.DEFAULT_AMPLITUDE));
            } catch (RuntimeException ignored) { /* no vibrator */ }
        }
    }

    private void springBack() {
        final float from = progress;
        back = ValueAnimator.ofFloat(from, 0f);
        back.setDuration(180);
        back.setInterpolator(new DecelerateInterpolator());
        back.addUpdateListener(a -> {
            progress = (Float) a.getAnimatedValue();
            invalidate();
        });
        back.start();
    }

    /** TalkBack's double tap, a switch, the keyboard: the track is a button, and activating it reports */
    @Override public boolean performClick() {
        super.performClick();
        report();
        return true;
    }

    @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
        super.onInitializeAccessibilityNodeInfo(info);
        info.setClassName(Button.class.getName());
    }

    @Override protected void onDetachedFromWindow() {
        if (back != null) back.cancel();
        if (velocity != null) velocity.recycle();
        velocity = null;
        super.onDetachedFromWindow();
    }
}
