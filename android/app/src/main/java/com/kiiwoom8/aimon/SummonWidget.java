package com.kiiwoom8.aimon;

import android.animation.ValueAnimator;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;

/* The summon widget on the phone (the PC's aimon_widget.c, same look in dp for the PC's 96-dpi px): while Aimon is on
   another device, parked or with nobody, a small dark glass orb with a violet-to-teal ring and her standing drawing
   stays on the screen's edge. A tap summons her to this phone (a ring goes outwards); a drag moves it and it settles
   on the nearer side edge (its place is kept per phone). When it appears, the label "이 폰으로 소환" slides out for a
   moment. Kim 2026-12-03: "leave small modern designed widget on the screen when not on the screen, then pressing
   them to summon aimon both on pc and mobile". A long press opens the PC tray's menu (이 폰으로 소환, 아이몬 메뉴 열기,
   아이몬 종료) as a small card beside the orb (Kim 2026-12-03: "long press of circle widget (aimon is on another device)
   equals to right clicking tray"). Main thread only; TailmonService decides when it shows. */
final class SummonWidget {
    interface Host {
        void summon();
        void openWeb();
        void quit();
    }

    private static final int ORB = 50, PAD = 8, PILL_W = 128, PILL_H = 30, GAP = 8, EDGE = 10;
    private static final long FADE_MS = 180, LABEL_MS = 2600, PULSE_MS = 520, SPIN_MS = 1100;

    private final Context context;
    private final WindowManager wm;
    private final Host host;
    private final SharedPreferences prefs;
    private final float d;
    private Orb view;
    private WindowManager.LayoutParams lp;
    private boolean attached, wanted, left;
    private int cx, cy;                    // the orb's centre on the screen
    private Bitmap still;
    private String stillForm = "";
    private float alpha, label;
    private long pulseAt, shownAt;
    private ValueAnimator fade;
    private Rect work = new Rect();
    /* feedback after a tap (TailmonService drives it): 0 normal, 1 summoning (a rotating arc on the ring, the label
       "소환 중…"), 2 failed (red ring, the reason in the label), 3 offline (no network: dimmed orb and ring, the label
       "네트워크 연결 필요" stays; a tap summons nothing). Drawn with the clock, invalidating only while it runs. */
    private int mode, modeKind;
    private String note = "";
    private float modeT;                    // 0..1 fade of the arc and the label
    private ValueAnimator modeFade;

    int mode() { return mode; }

    /** the summoning state; text = the reason for mode 2 */
    void setMode(int m, String text) {
        if (text != null) note = text;
        if (m == mode) { if (view != null) view.invalidate(); return; }
        mode = m;
        if (m != 0) modeKind = m;
        if (modeFade != null) modeFade.cancel();
        modeFade = ValueAnimator.ofFloat(modeT, m != 0 ? 1f : 0f).setDuration(160);
        modeFade.addUpdateListener(v -> { modeT = (float) v.getAnimatedValue(); if (view != null) view.invalidate(); });
        modeFade.start();
        if (m == 0 && attached) view.postDelayed(this::foldLabel, 700);   // the normal label folds away again
        if (view != null) view.invalidate();
    }

    SummonWidget(Context c, WindowManager wm, SharedPreferences prefs, Host host) {
        this.context = c;
        this.wm = wm;
        this.prefs = prefs;
        this.host = host;
        d = c.getResources().getDisplayMetrics().density;
    }

    private int dp(float v) { return Math.round(v * d); }

    boolean showing() { return wanted; }

    boolean needsPicture(String form) { return still == null || !form.equals(stillForm); }

    /** her standing drawing for the orb (TailmonBrain.still), refreshed when the active form changes */
    void picture(Bitmap b, String form) {
        if (b == null || form.equals(stillForm)) return;
        still = b;
        stillForm = form;
        if (view != null) view.invalidate();
    }

    /** show (true) or hide (false), with the fade; `area` is the usable screen */
    void show(boolean on, Rect area) {
        if (area != null) work.set(area);
        if (on == wanted && (on == attached)) return;
        wanted = on;
        if (on && !attached) {
            ensureView();
            place();
            alpha = 0f;
            label = 1f;
            shownAt = SystemClock.uptimeMillis();
            try { wm.addView(view, lp); attached = true; } catch (RuntimeException e) { wanted = false; return; }
            view.postDelayed(this::foldLabel, LABEL_MS);
        }
        animateTo(on ? 1f : 0f);
    }

    /** the screen rotated or its bars changed: keep the orb on its edge */
    void area(Rect area) {
        work.set(area);
        if (!attached) return;
        place();
        wm.updateViewLayout(view, lp);
    }

    void dismiss() {
        wanted = false;
        closeMenu();
        if (fade != null) fade.cancel();
        if (attached) { try { wm.removeView(view); } catch (RuntimeException ignored) {} attached = false; }
    }

    /* ------------------------------------------------------------ the long-press menu (the PC tray's right-click) */

    private android.widget.LinearLayout menu;

    private void closeMenu() {
        if (menu == null) return;
        try { wm.removeView(menu); } catch (RuntimeException ignored) {}
        menu = null;
    }

    private void openMenu() {
        closeMenu();
        final android.widget.LinearLayout card = new android.widget.LinearLayout(context) {
            @Override public boolean dispatchKeyEvent(android.view.KeyEvent e) {   // Back closes it
                if (e.getKeyCode() == android.view.KeyEvent.KEYCODE_BACK) {
                    if (e.getAction() == android.view.KeyEvent.ACTION_UP) closeMenu();
                    return true;
                }
                return super.dispatchKeyEvent(e);
            }
        };
        card.setOrientation(android.widget.LinearLayout.VERTICAL);
        card.setPadding(dp(6), dp(6), dp(6), dp(6));
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setColor(0xf0181626);
        bg.setCornerRadius(dp(Ui.R_LG));
        bg.setStroke(Math.max(1, dp(1)), 0x33ffffff);
        card.setBackground(bg);
        card.setElevation(dp(8));
        addMenuItem(card, Tx.t("W_SUMMON"), 0xffffffff, () -> host.summon());
        addMenuItem(card, Tx.t("W_WEB"), 0xffffffff, () -> host.openWeb());
        View line = new View(context);
        line.setBackgroundColor(0x26ffffff);
        android.widget.LinearLayout.LayoutParams lineLp = new android.widget.LinearLayout.LayoutParams(
                android.widget.LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, dp(1)));
        lineLp.setMargins(dp(10), dp(4), dp(10), dp(4));
        card.addView(line, lineLp);
        addMenuItem(card, Tx.t("W_QUIT"), 0xffffb4c0, () -> host.quit());
        int width = dp(176);
        card.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        int height = card.getMeasuredHeight(), r = dp(ORB) / 2;
        WindowManager.LayoutParams mlp = new WindowManager.LayoutParams(width, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL | WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        mlp.gravity = Gravity.TOP | Gravity.START;
        mlp.setTitle(Tx.t("W_MENU"));
        // beside the orb, toward the middle of the screen, inside the usable screen
        mlp.x = left ? cx + r + dp(GAP) : cx - r - dp(GAP) - width;
        mlp.y = Math.max(work.top + dp(EDGE), Math.min(cy - height / 2, work.bottom - dp(EDGE) - height));
        card.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() != MotionEvent.ACTION_OUTSIDE) return false;
            closeMenu();
            return true;
        });
        card.setAlpha(0f);
        card.setScaleX(0.94f);
        card.setScaleY(0.94f);
        card.setPivotX(left ? 0 : width);
        card.setPivotY(height / 2f);
        try { wm.addView(card, mlp); } catch (RuntimeException e) { return; }
        menu = card;
        card.setFocusableInTouchMode(true);
        card.requestFocus();
        card.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(140).setInterpolator(new DecelerateInterpolator()).start();
    }

    private void addMenuItem(android.widget.LinearLayout card, String label, int color, Runnable run) {
        android.widget.TextView t = new android.widget.TextView(context);
        t.setText(label);
        t.setTextColor(color);
        t.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 14);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setGravity(Gravity.CENTER_VERTICAL);
        t.setPadding(dp(14), 0, dp(14), 0);
        android.graphics.drawable.GradientDrawable pressedBg = new android.graphics.drawable.GradientDrawable();
        pressedBg.setColor(0x2effffff);
        pressedBg.setCornerRadius(dp(Ui.R_SM));
        android.graphics.drawable.StateListDrawable states = new android.graphics.drawable.StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, pressedBg);
        states.addState(new int[0], new android.graphics.drawable.ColorDrawable(0));
        t.setBackground(states);
        t.setClickable(true);
        t.setOnClickListener(v -> { closeMenu(); run.run(); });
        card.addView(t, new android.widget.LinearLayout.LayoutParams(
                android.widget.LinearLayout.LayoutParams.MATCH_PARENT, dp(42)));
    }

    private void foldLabel() {
        if (!attached || mode != 0 || SystemClock.uptimeMillis() - shownAt < LABEL_MS - 50) return;
        ValueAnimator a = ValueAnimator.ofFloat(label, 0f).setDuration(220);
        a.addUpdateListener(v -> { label = (float) v.getAnimatedValue(); view.invalidate(); });
        a.start();
    }

    private void animateTo(float target) {
        if (fade != null) fade.cancel();
        fade = ValueAnimator.ofFloat(alpha, target).setDuration(FADE_MS);
        fade.setInterpolator(new DecelerateInterpolator());
        fade.addUpdateListener(v -> { alpha = (float) v.getAnimatedValue(); if (view != null) view.invalidate(); });
        fade.addListener(new android.animation.AnimatorListenerAdapter() {
            @Override public void onAnimationEnd(android.animation.Animator a) {
                if (!wanted && attached && alpha <= 0.01f) {
                    try { wm.removeView(view); } catch (RuntimeException ignored) {}
                    attached = false;
                }
            }
        });
        fade.start();
    }

    private void ensureView() {
        if (view != null) return;
        view = new Orb(context);
        int r = dp(ORB) / 2 + dp(PAD);
        lp = new WindowManager.LayoutParams(2 * r + dp(GAP + PILL_W), 2 * r,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.setTitle(Tx.t("W_TITLE"));
        cx = prefs.getInt("wx", Integer.MIN_VALUE);
        cy = prefs.getInt("wy", Integer.MIN_VALUE);
    }

    /** the orb on the nearer side edge of the usable screen; the label opens toward the middle */
    private void place() {
        int r = dp(ORB) / 2;
        if (cx == Integer.MIN_VALUE || cy == Integer.MIN_VALUE) {   // first time: right edge, a little below the middle
            cx = work.right;
            cy = work.top + work.height() * 62 / 100;
        }
        left = cx < work.centerX();
        cx = left ? work.left + dp(EDGE) + r : work.right - dp(EDGE) - r;
        cy = Math.max(work.top + dp(EDGE) + r, Math.min(cy, work.bottom - dp(EDGE) - r));
        int half = r + dp(PAD);
        lp.x = left ? cx - half : cx + half - lp.width;
        lp.y = cy - half;
    }

    private final class Orb extends View {
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), ring = new Paint(Paint.ANTI_ALIAS_FLAG),
                pic = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path clip = new Path();
        private final RectF box = new RectF();
        private final int slop;
        private float downX, downY;
        private int startCx, startCy;
        private boolean pressed, dragging;
        /* held without dragging for the long-press time: the menu, and the release that follows does nothing */
        private final Runnable longPress = () -> {
            if (!pressed || dragging) return;
            pressed = false;
            performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
            invalidate();
            openMenu();
        };

        Orb(Context c) {
            super(c);
            setContentDescription(Tx.t("W_DESC"));
            setClickable(true);
            slop = ViewConfiguration.get(c).getScaledTouchSlop();
            text.setColor(0xffffffff);
            text.setTextSize(dp(13));
            text.setTypeface(Typeface.DEFAULT_BOLD);
            text.setTextAlign(Paint.Align.CENTER);
        }

        /* the orb's centre in this view */
        private float ocx() { return left ? dp(ORB) / 2f + dp(PAD) : getWidth() - dp(ORB) / 2f - dp(PAD); }
        private float ocy() { return getHeight() / 2f; }

        @Override
        protected void onDraw(Canvas c) {
            float a = Math.max(0f, Math.min(1f, alpha));
            if (a <= 0f) return;
            long now = SystemClock.uptimeMillis();
            float pulse = pulseAt == 0 ? 2f : (now - pulseAt) / (float) PULSE_MS;
            float scale = (0.86f + 0.14f * a) * (pressed ? 0.93f : 1f);
            float r = dp(ORB) / 2f * scale, x = ocx(), y = ocy();
            if (pulse < 1f) {   // the tap's ring going outwards
                float k = 1f - (1f - pulse) * (1f - pulse) * (1f - pulse);
                ring.setShader(null);
                ring.setStyle(Paint.Style.STROKE);
                ring.setStrokeWidth(dp(2));
                ring.setColor(argb(200 * (1f - k) * a, 139, 124, 255));
                c.drawCircle(x, y, r + dp(PAD) * k, ring);
                postInvalidateOnAnimation();
            }
            fill.setShader(null);
            fill.setStyle(Paint.Style.FILL);
            fill.setColor(argb(28 * a, 0, 0, 0));
            c.drawCircle(x, y + dp(2), r + dp(3), fill);
            fill.setColor(argb(40 * a, 0, 0, 0));
            c.drawCircle(x, y + dp(1), r + dp(1), fill);
            fill.setShader(new LinearGradient(x - r, y - r, x + r, y + r, argb(240 * a, 46, 40, 78), argb(240 * a, 20, 22, 38),
                    Shader.TileMode.CLAMP));
            c.drawCircle(x, y, r, fill);
            if (still != null) {   // her standing drawing, clipped to the orb, feet near the bottom
                float inner = r * 0.92f, dh = r * 2.05f, dw = dh * still.getWidth() / still.getHeight();
                clip.reset();
                clip.addCircle(x, y, inner, Path.Direction.CW);
                c.save();
                c.clipPath(clip);
                pic.setAlpha(Math.round(255 * a));
                box.set(x - dw / 2, y + inner - dh * 0.96f, x + dw / 2, y + inner - dh * 0.96f + dh);
                c.drawBitmap(still, null, box, pic);
                c.restore();
            }
            ring.setStyle(Paint.Style.STROKE);
            ring.setStrokeWidth(dp(2));
            ring.setShader(new LinearGradient(x - r, y - r, x + r, y + r, argb(200 * a, 139, 124, 255), argb(200 * a, 94, 234, 212),
                    Shader.TileMode.CLAMP));
            c.drawCircle(x, y, r - dp(1), ring);
            ring.setShader(null);
            ring.setStrokeWidth(dp(1));
            ring.setColor(argb(46 * a, 255, 255, 255));
            float hr = r - dp(4);
            box.set(x - hr, y - hr, x + hr, y + hr);
            c.drawArc(box, 200, 140, false, ring);
            if (modeT > 0.01f) {   // the summoning arc, or the failure ring
                float k = 1f - (1f - modeT) * (1f - modeT) * (1f - modeT), rr = r - dp(1);
                box.set(x - rr, y - rr, x + rr, y + rr);
                ring.setShader(null);
                ring.setStyle(Paint.Style.STROKE);
                if (modeKind == 1) {
                    float start = (now % SPIN_MS) * 360f / SPIN_MS - 90f;
                    fill.setShader(null);
                    fill.setStyle(Paint.Style.FILL);
                    fill.setColor(argb((34 + 26 * (float) Math.sin(now * 6.2832 / 900.0)) * k * a, 124, 108, 255));
                    c.drawCircle(x, y, r + dp(4), fill);
                    ring.setStrokeWidth(dp(3));
                    ring.setStrokeCap(Paint.Cap.ROUND);
                    ring.setColor(argb(150 * k * a, 139, 124, 255));
                    c.drawArc(box, start - 80, 80, false, ring);
                    ring.setColor(argb(255 * k * a, 94, 234, 212));
                    c.drawArc(box, start, 100, false, ring);
                    ring.setStrokeCap(Paint.Cap.BUTT);
                    if (mode == 1) postInvalidateOnAnimation();   // animating only while summoning
                } else if (modeKind == 3) {   // offline: a grey veil over the orb and a thin grey ring
                    fill.setShader(null);
                    fill.setStyle(Paint.Style.FILL);
                    fill.setColor(argb(120 * k * a, 40, 40, 48));
                    c.drawCircle(x, y, rr, fill);
                    ring.setStrokeWidth(dp(2));
                    ring.setColor(argb(190 * k * a, 150, 150, 160));
                    c.drawCircle(x, y, rr, ring);
                } else {
                    ring.setStrokeWidth(dp(2));
                    ring.setColor(argb(230 * k * a, 255, 120, 140));
                    c.drawCircle(x, y, rr, ring);
                }
            }
            float lab = Math.max(label, modeT);
            if (lab > 0.01f && !dragging)
                drawLabel(c, x, y, r, a * lab, modeT <= 0.01f ? Tx.t("W_SUMMON") : modeKind == 1 ? Tx.t("W_SUMMONING") : modeKind == 3 ? Tx.t("W_NO_NET") : note);
        }

        private void drawLabel(Canvas c, float x, float y, float r, float t, String s) {
            float w = dp(PILL_W), h = dp(PILL_H), slide = dp(10) * (1f - t);
            float px = left ? x + r + dp(GAP) - slide : x - r - dp(GAP) - w + slide;
            box.set(px, y - h / 2, px + w, y + h / 2);
            fill.setShader(null);
            fill.setStyle(Paint.Style.FILL);
            fill.setColor(argb(235 * t, 24, 22, 38));
            c.drawRoundRect(box, h / 2, h / 2, fill);
            ring.setShader(null);
            ring.setStyle(Paint.Style.STROKE);
            ring.setStrokeWidth(dp(1));
            ring.setColor(argb(70 * t, 255, 255, 255));
            c.drawRoundRect(box, h / 2, h / 2, ring);
            text.setTextSize(dp(13));
            float fit = w - dp(16), tw = text.measureText(s);
            if (tw > fit) text.setTextSize(dp(13) * fit / tw);   // a long reason shrinks to the pill
            text.setAlpha(Math.round(255 * t));
            c.drawText(s, box.centerX(),box.centerY() - (text.descent() + text.ascent()) / 2, text);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: {
                    float dx = e.getX() - ocx(), dy = e.getY() - ocy(), r = dp(ORB) / 2f + dp(2);
                    if (dx * dx + dy * dy > r * r) return false;   // the label and the empty corners are not the orb
                    pressed = true;
                    dragging = false;
                    downX = e.getRawX();
                    downY = e.getRawY();
                    startCx = cx;
                    startCy = cy;
                    closeMenu();
                    removeCallbacks(longPress);
                    postDelayed(longPress, ViewConfiguration.getLongPressTimeout());
                    invalidate();
                    return true;
                }
                case MotionEvent.ACTION_MOVE:
                    if (!pressed) return false;
                    if (!dragging && (Math.abs(e.getRawX() - downX) > slop || Math.abs(e.getRawY() - downY) > slop)) {
                        dragging = true;
                        removeCallbacks(longPress);   // a drag is not a long press
                    }
                    if (dragging) {
                        cx = startCx + Math.round(e.getRawX() - downX);
                        cy = startCy + Math.round(e.getRawY() - downY);
                        int half = dp(ORB) / 2 + dp(PAD);
                        lp.x = left ? cx - half : cx + half - lp.width;
                        lp.y = cy - half;
                        wm.updateViewLayout(this, lp);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    removeCallbacks(longPress);
                    if (!pressed) return true;   // the long press took it (or it began off the orb)
                    pressed = false;
                    if (dragging) {
                        dragging = false;
                        place();
                        wm.updateViewLayout(this, lp);
                        prefs.edit().putInt("wx", cx).putInt("wy", cy).apply();
                    } else if (e.getActionMasked() == MotionEvent.ACTION_UP) {
                        performClick();
                    }
                    invalidate();
                    return true;
            }
            return false;
        }

        @Override
        public boolean performClick() {
            super.performClick();
            if (mode == 1) return true;   // she is on her way already: a second tap does nothing
            pulseAt = SystemClock.uptimeMillis();
            invalidate();
            host.summon();
            return true;
        }
    }

    private static int argb(float a, int r, int g, int b) {
        int ai = Math.max(0, Math.min(255, Math.round(a)));
        return (ai << 24) | (r << 16) | (g << 8) | b;
    }
}
