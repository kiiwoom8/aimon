package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/** The empty state of docs/DESIGN.md: art 160 dp tall (4:3, centred), gap 16, the title (title-s, ink), gap 4, one line
 *  (sm, ink-2), centred, 320 dp wide at most, no card or border. The art is dropped (text stays) when art and text do not fit the area with 24 dp above and below.
 *  The art is `res/drawable-nodpi/<art>.webp` (assets/ui/<name>.png, made on ChatGPT or Gemini, only scaled and converted);
 *  until the file exists, or with `art == null`, it is the text alone. Dark mode uses the same art, no tint. */
final class EmptyState extends LinearLayout {
    private static final int ART_H = 160, MAX_W = 320;
    private final ImageView art;
    private final float d;

    /** `scale` the account's text size factor (PetBubble.textScaleOf); `line` may be null */
    static View build(Context c, PetBubble.Theme t, String art, String title, String line, float scale) {
        return new EmptyState(c, t, art, title, line, scale);
    }

    private EmptyState(Context c, PetBubble.Theme t, String name, String title, String line, float scale) {
        super(c);
        d = c.getResources().getDisplayMetrics().density;
        setOrientation(VERTICAL);
        setGravity(Gravity.CENTER_HORIZONTAL);
        setPadding(px(Ui.SP_5), px(Ui.SP_5), px(Ui.SP_5), px(Ui.SP_5));
        int id = name == null ? 0 : c.getResources().getIdentifier(name, "drawable", c.getPackageName());
        if (id != 0) {
            art = new ImageView(c);
            art.setImageResource(id);   // as drawn: no tint, no filter
            art.setAdjustViewBounds(true);
            art.setScaleType(ImageView.ScaleType.FIT_CENTER);
            LayoutParams ap = new LayoutParams(px(ART_H * 4 / 3f), px(ART_H));
            ap.bottomMargin = px(Ui.SP_4);
            addView(art, ap);
            if (c.getResources().getConfiguration().screenHeightDp < 520) art.setVisibility(GONE);   // first guess: a short window (landscape, split screen) has no room; the area's own height decides once it has one
        } else art = null;
        TextView a = label(c, title, Ui.T_TITLE_S * scale, t.ink, true);
        addView(a);
        if (line != null) {
            TextView b = label(c, line, Ui.T_SM * scale, t.ink2, false);
            b.setPadding(0, px(Ui.SP_1), 0, 0);
            addView(b);
        }
    }

    private static TextView label(Context c, String s, float sp, int color, boolean bold) {
        TextView v = new TextView(c);
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        v.setTextColor(color);
        v.setGravity(Gravity.CENTER);
        v.setIncludeFontPadding(false);
        v.setMaxWidth(Math.round(MAX_W * c.getResources().getDisplayMetrics().density) - 2 * Math.round(Ui.SP_5 * c.getResources().getDisplayMetrics().density));
        if (bold) v.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        return v;
    }

    private int px(float dp) { return Math.round(dp * d); }

    /* the room of its area: the nearest scroll's viewport (else its parent). The art stays when art + text fit it with 24 dp
       above and below (docs/DESIGN.md "Empty state"); until the area has a height (first pass) the art stays */
    private View area() {
        for (android.view.ViewParent p = getParent(); p instanceof View; p = p.getParent()) {
            if (p instanceof android.widget.ScrollView) return (View) p;
        }
        return getParent() instanceof View ? (View) getParent() : null;
    }

    @Override protected void onMeasure(int w, int h) {
        View area = art == null ? null : area();
        int room = area == null ? 0 : area.getHeight() - area.getPaddingTop() - area.getPaddingBottom();
        if (art == null || room <= 0) { super.onMeasure(w, h); return; }   // no area height yet: the first guess (constructor) stands
        art.setVisibility(VISIBLE);
        super.onMeasure(w, h);
        if (getMeasuredHeight() - getPaddingTop() - getPaddingBottom() + px(48) > room) {
            art.setVisibility(GONE);
            super.onMeasure(w, h);
        }
    }

    private final View.OnLayoutChangeListener areaChanged = (v, l, t, r, b, ol, ot, or, ob) -> {
        if (b - t != ob - ot) requestLayout();   // the keyboard or a rotation changed the room
    };

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        View area = area();
        if (art != null && area != null) area.addOnLayoutChangeListener(areaChanged);
    }

    @Override protected void onDetachedFromWindow() {
        View area = area();
        if (area != null) area.removeOnLayoutChangeListener(areaChanged);
        super.onDetachedFromWindow();
    }
}
