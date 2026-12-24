package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.function.IntConsumer;

/* The small parts ClockSheet and its pages (ClockAlarms, and the tabs after it) draw with, in the bubble's colours and text size
   as NoteSheet does (PetBubble.themeOf, the account's text size): text, rounded fills with the accent ripple, chips, and the three
   views a page needs that a library would draw: the on/off switch, the round send button, and the stack that gives the list the
   room the head and the composer leave. Shapes and text only; nothing here is artwork. */
final class ClockUi {
    final Context c;
    final PetBubble.Theme t;
    final float d, ts;

    ClockUi(Context c) {
        this.c = c;
        t = PetBubble.themeOf(c);
        ts = PetBubble.textScaleOf(c);
        d = c.getResources().getDisplayMetrics().density;
    }

    int px(float dp) { return Math.round(dp * d); }

    static int fade(int colour, float k) {
        return Math.round((colour >>> 24) * k) << 24 | (colour & 0xffffff);
    }

    TextView text(String s, float sp, int color, boolean bold) {
        TextView v = new TextView(c);
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp * ts);
        v.setTextColor(color);
        v.setSingleLine(true);
        v.setEllipsize(TextUtils.TruncateAt.END);
        v.setIncludeFontPadding(false);
        if (bold) v.setTypeface(Typeface.DEFAULT_BOLD);
        return v;
    }

    GradientDrawable round(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(px(Ui.role(radius)));
        return g;
    }

    /** a rounded fill (none for 0) with the accent ripple inside its corners */
    Drawable ripple(int fill, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(t.ripple), fill == 0 ? null : round(fill, radius), round(0xffffffff, radius));
    }

    View rule() {
        View r = new View(c);
        r.setBackgroundColor(t.line);
        return r;
    }

    LinearLayout.LayoutParams wrap() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
    }

    LinearLayout.LayoutParams fill() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
    }

    LinearLayout.LayoutParams weight(float w) {
        return new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, w);
    }

    /** a pill of text: filled with the accent when on */
    TextView chip(String label, boolean on, View.OnClickListener l) {
        TextView v = text(label, 13, on ? t.accInk : t.ink2, on);
        v.setGravity(Gravity.CENTER);
        v.setPadding(px(6), 0, px(6), 0);
        v.setBackground(ripple(on ? t.acc : t.surface2, 16));
        v.setOnClickListener(l);
        return v;
    }

    /** a one-line label that shrinks (down to 8 sp) rather than being cut, for a chip of a fixed share of the width */
    TextView fit(TextView v, float sp) {
        v.setAutoSizeTextTypeUniformWithConfiguration(8, Math.max(9, Math.round(sp * ts)), 1, TypedValue.COMPLEX_UNIT_SP);
        return v;
    }

    /** equal chips side by side (one of them chosen); a tap on another reports its index */
    LinearLayout chipRow(String[] labels, int chosen, IntConsumer pick) {
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < labels.length; i++) {
            final int k = i;
            TextView v = fit(chip(labels[i], i == chosen, x -> pick.accept(k)), 13);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, px(44), 1);
            lp.rightMargin = i < labels.length - 1 ? px(5) : 0;
            row.addView(v, lp);
        }
        return row;
    }

    /** a heading of a group of settings */
    TextView caption(String s) {
        TextView v = text(s, 12.5f, t.ink3, true);
        v.setPadding(px(2), px(12), 0, px(5));
        return v;
    }

    /** a line that wraps: a hint or a problem */
    TextView note(String s, int color) {
        TextView v = text(s, 12.5f, color, false);
        v.setSingleLine(false);
        v.setMaxLines(4);
        v.setLineSpacing(px(1), 1f);
        return v;
    }

    /** a centred message for an empty or loading list */
    /** nothing here yet: the art, a title and one line (EmptyState; docs/DESIGN.md) */
    View empty(String art, String head, String hint) {
        View v = EmptyState.build(c, t, art, head, hint, ts);
        v.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        return v;
    }

    /** a load that failed: why, and the button that asks again */
    View retry(String head, Runnable again) {
        LinearLayout box = (LinearLayout) message(head, null);
        TextView b = chip(Tx.t("CK_RETRY"), false, v -> again.run());
        b.setMinHeight(px(44));
        b.setMinWidth(px(96));
        b.setPadding(px(16), px(6), px(16), px(6));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = px(10);
        box.addView(b, lp);
        return box;
    }

    View message(String head, String hint) {
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        box.setPadding(px(28), px(26), px(28), px(26));
        TextView a = text(head, 15, t.ink2, true);
        a.setSingleLine(false);
        a.setGravity(Gravity.CENTER);
        box.addView(a);
        if (hint != null) {
            TextView b = text(hint, 13, t.ink3, false);
            b.setSingleLine(false);
            b.setGravity(Gravity.CENTER);
            b.setPadding(0, px(6), 0, 0);
            box.addView(b);
        }
        return box;
    }

    /* ------------------------------------------------------------ the room a list may take */

    /** a view that is told how tall it may be (Stack decides) */
    interface Capped { void cap(int px); }

    /** the head and the composer take what they need, the one `flex` child takes the rest, so the composer always shows */
    static class Stack extends LinearLayout implements Capped {
        View flex;
        int max = Integer.MAX_VALUE / 4, minFlex;

        Stack(Context c) {
            super(c);
            setOrientation(VERTICAL);
        }

        @Override public void cap(int px) { max = px; }

        @Override protected void onMeasure(int ws, int hs) {
            int mode = MeasureSpec.getMode(hs), size = MeasureSpec.getSize(hs);
            int avail = mode == MeasureSpec.UNSPECIFIED ? max : Math.min(max, size);
            if (flex instanceof Capped) {
                int others = getPaddingTop() + getPaddingBottom();
                for (int i = 0; i < getChildCount(); i++) {
                    View ch = getChildAt(i);
                    if (ch == flex || ch.getVisibility() == GONE) continue;
                    measureChildWithMargins(ch, ws, 0, MeasureSpec.makeMeasureSpec(avail, MeasureSpec.AT_MOST), 0);
                    MarginLayoutParams lp = (MarginLayoutParams) ch.getLayoutParams();
                    others += ch.getMeasuredHeight() + lp.topMargin + lp.bottomMargin;
                }
                ((Capped) flex).cap(Math.max(minFlex, avail - others));
            }
            boolean exact = mode == MeasureSpec.EXACTLY;
            if (flex instanceof Capped && flex.getLayoutParams() instanceof LayoutParams) {
                // a fixed height: the flex child takes what the others leave (weight 1); otherwise it wraps as before
                LayoutParams flp = (LayoutParams) flex.getLayoutParams();
                int h = exact ? 0 : LayoutParams.WRAP_CONTENT;
                float w = exact ? 1f : 0f;
                if (flp.height != h || flp.weight != w) { flp.height = h; flp.weight = w; }
            }
            super.onMeasure(ws, exact ? MeasureSpec.makeMeasureSpec(avail, MeasureSpec.EXACTLY)
                    : mode == MeasureSpec.UNSPECIFIED ? MeasureSpec.makeMeasureSpec(avail, MeasureSpec.AT_MOST) : hs);
        }
    }

    static final class MaxScroll extends ScrollView implements Capped {
        int max = Integer.MAX_VALUE / 4;

        MaxScroll(Context c) { super(c); }

        @Override public void cap(int px) { max = px; }

        @Override protected void onMeasure(int ws, int hs) {
            int mode = MeasureSpec.getMode(hs), size = MeasureSpec.getSize(hs);
            int cap = mode == MeasureSpec.UNSPECIFIED ? max : Math.min(max, size);
            super.onMeasure(ws, MeasureSpec.makeMeasureSpec(cap, mode == MeasureSpec.EXACTLY ? MeasureSpec.EXACTLY : MeasureSpec.AT_MOST));
        }
    }

    /** holds the page that is shown; it takes no more than the room it is given */
    static final class CapFrame extends FrameLayout implements Capped {
        int max = Integer.MAX_VALUE / 4;

        CapFrame(Context c) { super(c); }

        @Override public void cap(int px) { max = px; }

        @Override protected void onMeasure(int ws, int hs) {
            int mode = MeasureSpec.getMode(hs), size = MeasureSpec.getSize(hs);
            int cap = mode == MeasureSpec.UNSPECIFIED ? max : Math.min(max, size);
            super.onMeasure(ws, MeasureSpec.makeMeasureSpec(cap, mode == MeasureSpec.EXACTLY ? MeasureSpec.EXACTLY : MeasureSpec.AT_MOST));
        }
    }

    /* ------------------------------------------------------------ small drawn parts (standard shapes) */

    /** the on / off switch: a rounded track and a round knob */
    final class Toggle extends View {
        boolean on;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF track = new RectF();

        Toggle(Context c, boolean on) {
            super(c);
            this.on = on;
            setClickable(true);
            setFocusable(true);
        }

        @Override protected void onDraw(Canvas canvas) {
            float w = getWidth(), h = Math.min(getHeight(), px(30)), r = h / 2f, y = (getHeight() - h) / 2f;
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(on ? t.acc : fade(t.ink3, 0.45f));
            track.set(0, y, w, y + h);
            canvas.drawRoundRect(track, r, r, paint);
            paint.setColor(on ? t.accInk : t.surface);
            float kr = r - px(3);
            canvas.drawCircle(on ? w - r : r, y + h / 2f, kr, paint);
        }
    }

    /** the round send button: an arrow, grey until there is text (as NoteSheet's) */
    final class SendButton extends View {
        boolean ready, busy;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path glyph = new Path();

        SendButton(Context c) {
            super(c);
            setClickable(true);
            setBackground(new RippleDrawable(ColorStateList.valueOf(t.ripple), null, round(0xffffffff, 23)));
        }

        @Override protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f, cy = getHeight() / 2f, r = Math.min(cx, cy);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(ready ? t.acc : t.surface2);
            paint.setAlpha(busy ? 140 : 255);
            canvas.drawCircle(cx, cy, r, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(px(2.4f));
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setColor(ready ? t.accInk : t.ink3);
            paint.setAlpha(busy ? 140 : 255);
            glyph.reset();
            glyph.moveTo(cx, cy + px(7));
            glyph.lineTo(cx, cy - px(7));
            glyph.moveTo(cx - px(6), cy - px(1));
            glyph.lineTo(cx, cy - px(7));
            glyph.lineTo(cx + px(6), cy - px(1));
            canvas.drawPath(glyph, paint);
        }
    }

    static int match() { return ViewGroup.LayoutParams.MATCH_PARENT; }
}
