package com.kiiwoom8.aimon;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.SystemClock;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.List;

/* The bubble beside Tailmon when she is tapped: the PC bubble (secretary.c draw_bubble, open_bubble) on the
   phone. Same look, with the PC's 96-dpi pixels as dp: the 226-wide card with its shadow, border and tail,
   the 바로가기 title, one numbered row per shortcut, the action buttons two to a row (an odd last one spans the
   row, labels centred), the 165 ms fade and 8-pixel slide. Same items in the PC's order: 바로가기 편집, 이동
   멈춤 / 자유 이동, 화면 녹화 / 녹화 중지 (while the 화면 녹화 module is on), 아이몬 웹, 아이몬 계정, 아이몬 종료.
   The PC's 이 페이지 추가 is Share → 아이몬 on the phone (ShareActivity); 다음 화면 needs a second monitor. The PC
   footer (Tab / Enter / Esc) is keyboard-only. PC로 보내기 left 2026-12-03 (Kim: "remove pc로 보내기 and 모바일로
   보내기 from bubble chat"). Rule (owner, 2026-11-30): every PC pet option has its phone counterpart, same label
   and look, in the same change. */
final class PetBubble {
    static final int EDIT = 1, ROAM = 2, WEB = 3, RECORD = 4, ACCOUNT = 5, EXIT = 6;   // 제자리로 removed 2026-11-30

    interface Host {
        boolean roaming();
        boolean recordOn();             // the 화면 녹화 module is on for this account
        boolean recording();            // a recording runs now (ScreenRecorder)
        void action(int kind);
        void open(int slot, Uri url);   // ShortcutsActivity.open: the owning app, else this slot's own tab
        void shown(boolean open);       // the bubble opened / closed: she holds still while it is open
    }

    private static final int W = 252, MS = 165;
    private static final int FILL = 0xfffdfaff, BORDER = 0xffd8c9ea, SHADOW = 0x503a2354;

    private final Context context;
    private final WindowManager wm;
    private final Host host;
    private final float d;
    private Card card;
    private WindowManager.LayoutParams lp;
    private boolean open, attached, left;
    private int baseX;
    private long closedAt;
    private ValueAnimator anim;

    PetBubble(Context context, WindowManager wm, Host host) {
        this.context = context;
        this.wm = wm;
        this.host = host;
        d = context.getResources().getDisplayMetrics().density;
    }

    boolean isOpen() { return open; }

    /** the tap that closed it (a touch outside, on her) must not open it again */
    boolean justClosed() { return SystemClock.uptimeMillis() - closedAt < 400; }

    private int px(float dp) { return Math.round(dp * d); }

    /** pet: her window on the screen; work: the screen without system bars */
    void show(Rect pet, Rect work) {
        remove();
        card = new Card(context);
        build(ShortcutsActivity.slots(context));
        int width = px(W);
        card.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        int height = card.getMeasuredHeight();
        left = pet.left - width + px(10) >= work.left || pet.centerX() > work.centerX();
        card.setSide(left);
        int x = left ? pet.left - width + px(12) : pet.right - px(12);
        baseX = Math.max(work.left, Math.min(x, work.right - width));
        int y = Math.max(work.top, Math.min(pet.centerY() - px(45), work.bottom - height));
        card.tailY = (pet.centerY() - y) / d;
        lp = new WindowManager.LayoutParams(width, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                // focusable so the Back button reaches it (Kim 2026-12-02: "enable closing bubble using back button
                // on mobile"); NOT_TOUCH_MODAL keeps touches outside going to the app below (and closing it)
                WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL | WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        lp.setTitle("Tailmon 바로가기");
        card.setAlpha(75 / 255f);   // the first frame of the opening fade, so it never flashes fully drawn
        lp.x = baseX + Math.round((left ? 1 : -1) * px(8) * (180 / 255f));
        lp.y = y;
        card.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() != MotionEvent.ACTION_OUTSIDE) return false;
            dismiss(true);
            return true;
        });
        try {
            wm.addView(card, lp);
        } catch (RuntimeException e) {
            card = null;
            return;
        }
        attached = true;
        open = true;
        card.setFocusableInTouchMode(true);
        card.requestFocus();
        host.shown(true);
        animate(true);
    }

    /** she moved while it is open (the core stops her on the spot, so only a screen change does): the bubble keeps beside her */
    void follow(int dx, int dy) {
        if (!attached || lp == null || (dx == 0 && dy == 0)) return;
        baseX += dx;
        lp.x += dx;
        lp.y += dy;
        try { wm.updateViewLayout(card, lp); } catch (RuntimeException ignored) {}
    }

    void dismiss(boolean animated) {
        if (!open) {
            if (!animated) remove();
            return;
        }
        open = false;
        closedAt = SystemClock.uptimeMillis();
        host.shown(false);
        if (animated && attached) animate(false);
        else remove();
    }

    private void remove() {
        stopAnimation();
        if (attached) { try { wm.removeView(card); } catch (RuntimeException ignored) {} }
        attached = false;
        if (open) host.shown(false);
        open = false;
        card = null;
    }

    /* the PC's present(): opening fades 75 -> 255 and slides 8 px in from her side; closing fades out */
    private void stopAnimation() {
        ValueAnimator a = anim;
        anim = null;
        if (a == null) return;
        a.removeAllListeners();
        a.removeAllUpdateListeners();
        a.cancel();
    }

    private void animate(boolean opening) {
        stopAnimation();
        final Card target = card;
        anim = ValueAnimator.ofFloat(0f, 1f);
        anim.setDuration(MS);
        anim.addUpdateListener(a -> {
            if (!attached || card != target) return;
            float p = (float) a.getAnimatedValue();
            float alpha = opening ? (75 + p * 180) / 255f : 1f - p;
            target.setAlpha(alpha);
            lp.x = baseX + Math.round((left ? 1 : -1) * px(8) * (1f - alpha));
            try { wm.updateViewLayout(target, lp); } catch (RuntimeException ignored) {}
        });
        if (!opening) anim.addListener(new android.animation.AnimatorListenerAdapter() {
            @Override public void onAnimationEnd(android.animation.Animator a) {
                if (card == target && !open) { anim = null; remove(); }
            }
        });
        anim.start();
    }

    /* ------------------------------------------------------------ contents (PC geometry, 1 PC pixel = 1 dp) */

    private static final int ROWS_SHOWN = 8;

    private void build(List<ShortcutsActivity.Slot> slots) {
        TextView title = text("바로가기", 15, 0xff302040, true);
        title.setPadding(px(3), 0, 0, 0);
        title.setGravity(Gravity.CENTER_VERTICAL);
        card.addView(title, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(29)));
        // the rows: up to ROWS_SHOWN at once, a longer list scrolls (the PC bubble's rule); rows are 33 dp + 4 dp gap
        LinearLayout rows = new LinearLayout(context);
        rows.setOrientation(LinearLayout.VERTICAL);
        for (ShortcutsActivity.Slot s : slots) {
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(states(0xfff1eaf9, 0xffded0f7));
            row.setClickable(true);
            row.setContentDescription(s.label);
            TextView key = text(Integer.toString(s.slot), s.slot > 9 ? 13 : 15, 0xffffffff, true);
            key.setGravity(Gravity.CENTER);
            key.setBackground(round(0xff7149a4, 6));
            LinearLayout.LayoutParams kp = new LinearLayout.LayoutParams(px(23), px(23));
            kp.leftMargin = px(6);
            row.addView(key, kp);
            TextView label = text(s.label, 14, 0xff362447, false);
            LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1);
            tp.leftMargin = px(9);
            tp.rightMargin = px(6);
            row.addView(label, tp);
            final Uri url = s.url;
            final int slot = s.slot;
            row.setOnClickListener(v -> { dismiss(true); host.open(slot, url); });
            LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(33));
            rp.bottomMargin = px(4);
            rows.addView(row, rp);
        }
        if (slots.size() > ROWS_SHOWN) {
            ScrollView scroll = new ScrollView(context);
            scroll.setVerticalScrollBarEnabled(true);
            scroll.setScrollbarFadingEnabled(true);
            scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
            scroll.setSmoothScrollingEnabled(true);
            scroll.addView(rows, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
            card.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(ROWS_SHOWN * 37 - 4)));
        } else {
            card.addView(rows, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        int gap = 7;
        if (slots.isEmpty()) {
            TextView empty = text("바로가기 편집에서 바로가기를 추가하세요", 14, 0xff554765, false);
            empty.setPadding(px(3), 0, 0, 0);
            LinearLayout.LayoutParams ep = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(24));
            ep.topMargin = px(8);
            card.addView(empty, ep);
            gap = 12;
        }
        int[] kinds = (host.recordOn() || host.recording())
                ? new int[]{EDIT, ROAM, RECORD, WEB, ACCOUNT, EXIT} : new int[]{EDIT, ROAM, WEB, ACCOUNT, EXIT};
        LinearLayout line = null;
        for (int i = 0; i < kinds.length; i++) {
            if (i % 2 == 0) {
                line = new LinearLayout(context);
                line.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams lpp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(29));
                lpp.topMargin = px(i == 0 ? gap : 5);
                card.addView(line, lpp);
            }
            final int kind = kinds[i];
            TextView b = text(label(kind), 12, 0xff47305c, false);
            b.setGravity(Gravity.CENTER);
            b.setPadding(px(4), 0, px(4), 0);
            b.setBackground(states(0xffece1f6, 0xffded0f7));
            b.setClickable(true);
            b.setOnClickListener(v -> { dismiss(true); host.action(kind); });
            // two to a row; an odd last one spans the row, so both columns end together (Kim 2026-12-03: "equalize
            // width of menus of bubble chat (currently left side is longer)")
            boolean alone = i == kinds.length - 1 && i % 2 == 0;
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(px(alone ? 206 : 100), px(29));
            if (i % 2 == 1) bp.leftMargin = px(6);
            line.addView(b, bp);
        }
    }

    private String label(int kind) {
        switch (kind) {
            case EDIT: return "바로가기 편집";
            case ROAM: return host.roaming() ? "이동 멈춤" : "자유 이동";
            case RECORD: return host.recording() ? "녹화 중지" : "화면 녹화";
            case WEB: return "아이몬 웹";
            case EXIT: return "아이몬 종료";
            default: return "아이몬 계정";
        }
    }

    private TextView text(String s, float size, int color, boolean bold) {
        TextView t = new TextView(context);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_DIP, size);
        t.setTextColor(color);
        t.setSingleLine(true);
        t.setEllipsize(TextUtils.TruncateAt.END);
        t.setIncludeFontPadding(false);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private GradientDrawable round(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(px(radius));
        return g;
    }

    private StateListDrawable states(int normal, int pressed) {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[]{android.R.attr.state_pressed}, round(pressed, 8));
        s.addState(new int[0], round(normal, 8));
        return s;
    }

    /* the card: the PC's shadow (4 px down), 1 px border, 18 px corners and the tail pointing at her */
    private final class Card extends LinearLayout {
        float tailY = 45;
        private boolean bubbleLeft;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path tail = new Path();

        Card(Context c) {
            super(c);
            setOrientation(VERTICAL);
            setWillNotDraw(false);
            setSide(true);
        }

        /* Back closes the bubble (the app's targetSdk 34 has no predictive back opt-in, so the key arrives here) */
        @Override public boolean dispatchKeyEvent(KeyEvent e) {
            if (e.getKeyCode() == KeyEvent.KEYCODE_BACK || e.getKeyCode() == KeyEvent.KEYCODE_ESCAPE) {
                if (e.getAction() == KeyEvent.ACTION_UP && !e.isCanceled()) dismiss(true);
                return true;
            }
            return super.dispatchKeyEvent(e);
        }

        /* the card is 226 wide inside the 252-wide window; the 14 px spare goes on her side for the tail */
        void setSide(boolean leftOfHer) {
            bubbleLeft = leftOfHer;
            int x = 6 + (leftOfHer ? 0 : 14);
            setPadding(px(x + 10), px(13), px(W - (x + 216)), px(20));
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            float x = 6 + (bubbleLeft ? 0 : 14), right = x + 226, bottom = getHeight() / d - 8;
            float tip = bubbleLeft ? right + 11 : x - 11, edge = bubbleLeft ? right - 2 : x + 2;
            float ty = Math.max(24, Math.min(tailY, bottom - 18));
            fill(canvas, SHADOW, x, 7, right, bottom + 5, 18);
            fill(canvas, BORDER, x, 3, right, bottom, 18);
            fill(canvas, FILL, x + 1, 4, right - 1, bottom - 1, 17);
            tail.reset();
            tail.moveTo(edge * d, (ty - 8) * d);
            tail.lineTo(tip * d, ty * d);
            tail.lineTo(edge * d, (ty + 8) * d);
            tail.close();
            paint.setColor(FILL);
            canvas.drawPath(tail, paint);
        }

        private void fill(Canvas canvas, int color, float l, float t, float r, float b, float radius) {
            paint.setColor(color);
            canvas.drawRoundRect(new RectF(l * d, t * d, r * d, b * d), radius * d, radius * d, paint);
        }
    }
}
