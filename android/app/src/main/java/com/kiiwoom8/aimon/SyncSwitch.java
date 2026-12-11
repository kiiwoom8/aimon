package com.kiiwoom8.aimon;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;

/* The calendar's sync switch (Kim 2026-12-12: "smart switch ... Aimon-only / Google"): one track with two ends, [Aimon] Aimon만 and
   [G] 구글 캘린더, and a thumb that slides to the end that is on. The same design as the web page's and the PC's. It never moves by
   itself on a tap: the owner of the view decides when the thumb goes (`setGoogle`), because Google is only on once its consent is
   there. The labels are laid out in the width the end has (up to two lines, then cut with …), the height follows the labels with
   44 dp as the least (the touch height), so a long word or a big font never leaves the track. Keys: left / right pick an end,
   Enter and Space switch. TalkBack reads one switch with its state. */
final class SyncSwitch extends View {
    interface Listener {
        /** the user asks for an end (true = Google); the thumb stays where it is until setGoogle */
        void pick(boolean google);
    }

    private static final int SLIDE_MS = 180;

    private final PetBubble.Theme th;
    private final float d, ts;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), pic = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final TextPaint on = new TextPaint(Paint.ANTI_ALIAS_FLAG), off = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final RectF track = new RectF(), thumb = new RectF();
    private final String[] words = new String[2];
    private final StaticLayout[] lay = new StaticLayout[2], lit = new StaticLayout[2];   // the words in the end's ink / under the thumb
    private final Drawable cat;
    private final Bitmap g;
    private final int icon;   // px
    private boolean google, enabledPick = true;
    private float pos;        // 0 = Aimon end, 1 = Google end (the thumb)
    private Listener listener;
    private ValueAnimator slide;

    SyncSwitch(Context c, PetBubble.Theme th) {
        super(c);
        this.th = th;
        d = c.getResources().getDisplayMetrics().density;
        ts = PetBubble.textScaleOf(c);
        icon = Math.round(18 * d);
        g = GoogleIcon.bitmap(c, GoogleIcon.G, 18);
        cat = c.getDrawable(R.drawable.ic_tailmon).mutate();
        words[0] = Tx.t("CAL_SW_AIMON");
        words[1] = Tx.t("CAL_SW_GOOGLE");
        on.setTextSize(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 13 * ts, c.getResources().getDisplayMetrics()));
        on.setFakeBoldText(true);
        on.setColor(th.accInk);
        off.setTextSize(on.getTextSize());
        off.setColor(th.ink2);
        setFocusable(true);
        setClickable(true);
        setContentDescription(words[0] + " / " + words[1]);
    }

    void setListener(Listener l) { listener = l; }

    /** the end that is on; `animate` slides the thumb (false = put it there, as at the first drawing) */
    void setGoogle(boolean toGoogle, boolean animate) {
        if (slide != null) { slide.cancel(); slide = null; }
        boolean moved = toGoogle != google;
        google = toGoogle;
        float to = toGoogle ? 1f : 0f;
        if (!animate || !moved || !isShown()) { pos = to; invalidate(); return; }
        slide = ValueAnimator.ofFloat(pos, to);
        slide.setDuration(SLIDE_MS);
        slide.addUpdateListener(a -> { pos = (Float) a.getAnimatedValue(); invalidate(); });
        slide.start();
        announceForAccessibility(words[toGoogle ? 1 : 0]);
    }

    boolean isGoogle() { return google; }

    /** false while a change is being made: a tap does nothing (the dimmed look says so) */
    void setPickable(boolean yes) { enabledPick = yes; setAlpha(yes ? 1f : 0.6f); }

    @Override protected void onDetachedFromWindow() {
        if (slide != null) { slide.cancel(); slide = null; pos = google ? 1f : 0f; }
        super.onDetachedFromWindow();
    }

    @Override protected void onMeasure(int wSpec, int hSpec) {
        int w = MeasureSpec.getSize(wSpec);
        int half = (w - Math.round(24 * d)) / 2;       // the track: 12 dp of the row's own air on each side
        int room = Math.max(1, half - Math.round(14 * d) - icon - Math.round(6 * d));   // an end's text: its padding, the icon, a gap
        int tall = 0;
        for (int i = 0; i < 2; i++) {
            lay[i] = layout(words[i], off, room);
            lit[i] = layout(words[i], on, room);
            tall = Math.max(tall, Math.max(lay[i].getHeight(), lit[i].getHeight()));
        }
        int h = Math.max(Math.round(36 * d), tall + Math.round(16 * d)) + Math.round(8 * d);   // the track, and 4 dp of air above and below it
        h = Math.max(h, Math.round(44 * d));   // the touch height
        setMeasuredDimension(w, h);
    }

    private static StaticLayout layout(String s, TextPaint p, int room) {
        return StaticLayout.Builder.obtain(s, 0, s.length(), p, room).setAlignment(Layout.Alignment.ALIGN_NORMAL).setMaxLines(2)
                .setEllipsize(TextUtils.TruncateAt.END).setIncludePad(false).build();
    }

    @Override protected void onDraw(Canvas cv) {
        int w = getWidth(), h = getHeight();
        float inset = 4 * d;
        track.set(12 * d, inset, w - 12 * d, h - inset);
        float r = track.height() / 2f;
        fill.setColor(th.surface2);
        cv.drawRoundRect(track, r, r, fill);
        float half = track.width() / 2f, pad = 3 * d;
        float left = track.left + pad + pos * (half - pad);
        thumb.set(left, track.top + pad, left + half - pad, track.bottom - pad);
        fill.setColor(th.acc);
        cv.drawRoundRect(thumb, thumb.height() / 2f, thumb.height() / 2f, fill);
        for (int i = 0; i < 2; i++) {
            float near = 1f - Math.abs(pos - i);           // 1 when the thumb is under this end
            StaticLayout l = lay[i];
            if (l == null) continue;   // not measured yet
            float textW = 0;
            for (int k = 0; k < l.getLineCount(); k++) textW = Math.max(textW, l.getLineWidth(k));
            float block = icon + 6 * d + textW;
            float x0 = track.left + i * half + (half - block) / 2f;
            float cy = track.centerY();
            // the icon: the Aimon cat in the ink of its end (a silhouette Android tints), Google's G as it is
            if (i == 0) {
                cat.setTint(near > 0.5f ? th.accInk : th.ink2);
                cat.setBounds(Math.round(x0), Math.round(cy - icon / 2f), Math.round(x0) + icon, Math.round(cy + icon / 2f));
                cat.draw(cv);
            } else if (g != null) {
                cv.drawBitmap(g, x0, cy - g.getHeight() / 2f, pic);
            }
            StaticLayout shown = near > 0.5f ? lit[i] : l;
            cv.save();
            cv.translate(x0 + icon + 6 * d, cy - shown.getHeight() / 2f);
            shown.draw(cv);
            cv.restore();
        }
        if (isFocused()) {
            fill.setStyle(Paint.Style.STROKE);
            fill.setStrokeWidth(2 * d);
            fill.setColor(th.acc);
            cv.drawRoundRect(track, r, r, fill);
            fill.setStyle(Paint.Style.FILL);
        }
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!isEnabled()) return false;
        if (e.getAction() == MotionEvent.ACTION_UP && enabledPick && e.getX() >= 0 && e.getX() <= getWidth()
                && e.getY() >= 0 && e.getY() <= getHeight()) {
            boolean toGoogle = e.getX() >= getWidth() / 2f;
            if (toGoogle != google && listener != null) listener.pick(toGoogle);
            return true;
        }
        return super.onTouchEvent(e);
    }

    @Override public boolean performClick() {   // TalkBack's double tap, a key's Enter: the other end
        if (enabledPick && listener != null) listener.pick(!google);
        return true;
    }

    @Override public boolean onKeyDown(int code, KeyEvent e) {
        if (!enabledPick || listener == null) return super.onKeyDown(code, e);
        if (code == KeyEvent.KEYCODE_DPAD_LEFT) { if (google) listener.pick(false); return true; }
        if (code == KeyEvent.KEYCODE_DPAD_RIGHT) { if (!google) listener.pick(true); return true; }
        if (code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_SPACE || code == KeyEvent.KEYCODE_DPAD_CENTER) {
            listener.pick(!google);
            return true;
        }
        return super.onKeyDown(code, e);
    }

    @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
        super.onInitializeAccessibilityNodeInfo(info);
        info.setClassName("android.widget.Switch");
        info.setCheckable(true);
        info.setChecked(google);
        info.setText(words[0] + " / " + words[1] + ": " + words[google ? 1 : 0]);
    }

    @Override protected void onFocusChanged(boolean gain, int dir, android.graphics.Rect prev) {
        super.onFocusChanged(gain, dir, prev);
        invalidate();
    }
}
