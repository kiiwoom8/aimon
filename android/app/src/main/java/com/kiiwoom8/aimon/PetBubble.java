package com.kiiwoom8.aimon;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.SystemClock;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.OvershootInterpolator;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.List;

/* The bubble beside her when she is tapped: the PC bubble (secretary.c draw_bubble, open_bubble) on the phone, with
   the PC's 96-dpi pixels as dp. Kim 2026-12-03: "modernize chat bubble and it's behavior". The web page's look
   (server/web.html :root): a neutral card with one teal accent, light or dark as the phone is set, a soft shadow and
   a curved tail that is part of the card's outline; the 바로가기 title; one row per shortcut with the web editor's
   letter avatar and the slot's number in a keycap; the action buttons two to a row (an odd last one spans the row,
   labels centred; 아이몬 종료 in the warning colour; 바로가기 편집 the accent button while the list is empty; a dot that
   breathes beside 녹화 중지). Touch: a ripple, the item sinks a little while pressed, a haptic tick on the tap. It pops
   out of the tail with a little overshoot (200 ms) and shrinks back into it (130 ms), the PC's curves. Same items in
   the PC's order: 바로가기 편집, 이동 멈춤 / 자유 이동, 화면 녹화 / 녹화 중지 (while the 화면 녹화 module is on), 밥 주기, 아이몬
   웹, 아이몬 계정, 아이몬 종료. The PC's 이 페이지 추가 is Share -> 아이몬 on the phone (ShareActivity); 다음 화면
   needs a second monitor; the PC footer (Tab / Enter / Esc keycaps) is keyboard-only. PC로 보내기 left 2026-12-03
   (Kim: "remove pc로 보내기 and 모바일로 보내기 from bubble chat"). Rule (owner, 2026-11-30): every PC pet option has
   its phone counterpart, same label and look, in the same change.
   Two more things in the bubble's style (Kim 2026-12-04, the 일정 알림 and 날씨 기분 modules; secretary.c draw_note,
   draw_bubble): the weather line at the right of the 바로가기 header (the module's 말풍선에 날씨 표시), and a small
   schedule card beside her ("10분 뒤" in the accent colour, the event's title, 닫기), which a tap dismisses. */
final class PetBubble {
    static final int EDIT = 1, ROAM = 2, WEB = 3, RECORD = 4, ACCOUNT = 5, EXIT = 6, FEED = 7;   // 제자리로 removed 2026-11-30

    interface Host {
        boolean roaming();
        boolean recordOn();             // the 화면 녹화 module is on for this account
        boolean recording();            // a recording runs now (ScreenRecorder)
        void action(int kind);
        void open(int slot, Uri url);   // ShortcutsActivity.open: the owning app, else this slot's own tab
        void shown(boolean open);       // the bubble opened / closed: she holds still while it is open
        String weatherLine();           // 날씨 기분: "서울 · 맑음 12°" for the header, "" = none
    }

    // secretary.c's geometry, in dp
    private static final int W = 260, CARD_X = 14, CARD_W = 232, CARD_Y = 10, CARD_R = 16, TAIL_LEN = 12, TAIL_HALF = 10;
    private static final int ITEM_X = 20, ITEM_W = 220, ROW_H = 38, ROW_GAP = 2, BTN_H = 34, BTN_GAP = 4, EMPTY_H = 60;
    private static final int SHADOW_PAD = 18, CARD_BOTTOM_PAD = 14, OPEN_MS = 200, CLOSE_MS = 130, ROWS_SHOWN = 8;

    /* web.html's colours and its dark block (secretary.c bubble_light / bubble_dark) */
    private static final class Theme {
        final int surface, surface2, ink, ink2, ink3, line, acc, accInk, accSoft, bad, ripple, shadow;
        Theme(int surface, int surface2, int ink, int ink2, int ink3, int line, int acc, int accInk, int accSoft, int bad,
              int ripple, int shadow) {
            this.surface = surface; this.surface2 = surface2; this.ink = ink; this.ink2 = ink2; this.ink3 = ink3;
            this.line = line; this.acc = acc; this.accInk = accInk; this.accSoft = accSoft; this.bad = bad;
            this.ripple = ripple; this.shadow = shadow;
        }
    }
    private static final Theme LIGHT = new Theme(0xffffffff, 0xffeef0f3, 0xff101216, 0xff5b6270, 0xff8a909b, 0x17101216,
            0xff0b8f80, 0xffffffff, 0x1f0b8f80, 0xffc2410c, 0x330b8f80, 0x38101216);
    private static final Theme DARK = new Theme(0xff15171c, 0xff1d2027, 0xfff1f3f6, 0xffa2a9b5, 0xff6f7682, 0x1affffff,
            0xff3fd3c0, 0xff04201c, 0x2b3fd3c0, 0xfffb923c, 0x403fd3c0, 0x99000000);

    private final Context context;
    private final WindowManager wm;
    private final Host host;
    private final float d;
    private Theme t = LIGHT;
    private Card card;
    private WindowManager.LayoutParams lp;
    private Card note;                    // the 일정 알림 card (its own window; the bubble's is `card`)
    private WindowManager.LayoutParams noteLp;
    private TextView noteWhen, noteTitle;
    private boolean noteAttached, noteLeft;
    private boolean open, attached, left;
    private long closedAt;
    private ValueAnimator anim;
    private ObjectAnimator pulse;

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
        hideNote();   // the card and the menu never show together
        remove();
        boolean night = (context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                == Configuration.UI_MODE_NIGHT_YES;
        t = night ? DARK : LIGHT;
        card = new Card(context);
        build(ShortcutsActivity.slots(context));
        int width = px(W);
        // the tail's tip 3 dp inside her edge, on the side with room (the PC's rule)
        int reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
        left = pet.left - reach >= work.left - px(CARD_X) || pet.centerX() > work.centerX();
        card.setSide(left);
        card.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        int height = card.getMeasuredHeight();
        int x = left ? pet.left - reach : pet.right - px(CARD_X - TAIL_LEN + 3);
        x = Math.max(work.left - px(CARD_X - 2), Math.min(x, work.right - width + px(CARD_X - 2)));
        int y = Math.max(work.top - px(CARD_Y - 4),
                Math.min(pet.centerY() - px(CARD_Y + 38), work.bottom - height + px(SHADOW_PAD - 4)));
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
        lp.x = x;
        lp.y = y;
        card.setAlpha(0f);   // the opening's first frame, so it never flashes fully drawn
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
        if (pulse != null) { pulse.cancel(); pulse = null; }
        if (attached) { try { wm.removeView(card); } catch (RuntimeException ignored) {} }
        attached = false;
        if (open) host.shown(false);
        open = false;
        card = null;
    }

    private void stopAnimation() {
        ValueAnimator a = anim;
        anim = null;
        if (a == null) return;
        a.removeAllListeners();
        a.removeAllUpdateListeners();
        a.cancel();
    }

    private static float easeOut(float p) { float u = 1f - p; return 1f - u * u * u; }
    private static float easeBack(float p) { float u = p - 1f; return 1f + 2.2f * u * u * u + 1.2f * u * u; }

    /* secretary.c render_bubble: opening scales 0.86 -> 1 about the tail's tip with a little overshoot and is fully
       opaque two thirds of the way; closing fades out and shrinks to 0.93, faster */
    private void animate(boolean opening) {
        stopAnimation();
        final Card target = card;
        target.setPivotX(px(left ? CARD_X + CARD_W + TAIL_LEN : CARD_X - TAIL_LEN));
        target.setPivotY(target.tailY * d);
        anim = ValueAnimator.ofFloat(0f, 1f);
        anim.setDuration(opening ? OPEN_MS : CLOSE_MS);
        anim.setInterpolator(null);   // linear time; the curves below are the PC's
        anim.addUpdateListener(a -> {
            if (!attached || card != target) return;
            float p = (float) a.getAnimatedValue();
            float scale = opening ? 0.86f + 0.14f * easeBack(p) : 1f - 0.07f * p * p;
            float alpha = opening ? easeOut(Math.min(1f, p / 0.66f)) : 1f - easeOut(p);
            target.setScaleX(scale);
            target.setScaleY(scale);
            target.setAlpha(alpha);
        });
        if (!opening) anim.addListener(new AnimatorListenerAdapter() {
            @Override public void onAnimationEnd(Animator a) {
                if (card == target && !open) { anim = null; remove(); }
            }
        });
        anim.start();
    }


    /* ------------------------------------------------------------ the 일정 알림 card (secretary.c draw_note) */

    boolean noteShown() { return noteAttached; }

    /** The card beside her: `when` ("10분 뒤"), `title`; with the same text it only stays, with new text it is redrawn in
     *  place. pet: her window on the screen; work: the screen without system bars. A tap on it dismisses it. */
    void showNote(Rect pet, Rect work, String when, String title) {
        if (open) return;   // the bubble is on screen
        boolean night = (context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                == Configuration.UI_MODE_NIGHT_YES;
        if (noteAttached && noteWhen.getText().toString().equals(when) && noteTitle.getText().toString().equals(title)) return;
        if (noteAttached) {   // the minutes count down in place
            noteWhen.setText(when);
            noteTitle.setText(title);
            return;
        }
        t = night ? DARK : LIGHT;
        note = new Card(context);
        noteLeft = pet.left - px(CARD_X + CARD_W + TAIL_LEN - 3) >= work.left - px(CARD_X) || pet.centerX() > work.centerX();
        note.setSide(noteLeft);
        note.setPadding(px(ITEM_X), px(CARD_Y + 8), px(W - ITEM_X - ITEM_W), px(8 + SHADOW_PAD));   // a short card
        LinearLayout head = new LinearLayout(context);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        noteWhen = text(when, 13, t.acc, true);
        noteWhen.setPadding(px(6), 0, 0, 0);
        head.addView(noteWhen, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1));
        TextView close = text("닫기", 12, t.ink3, false);
        close.setGravity(Gravity.CENTER);
        close.setBackground(round(t.surface2, 8));
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(px(46), LinearLayout.LayoutParams.MATCH_PARENT);
        cp.rightMargin = px(6);
        head.addView(close, cp);
        note.addView(head, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(22)));
        noteTitle = text(title, 14, t.ink, false);
        noteTitle.setPadding(px(6), 0, px(6), 0);
        noteTitle.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(22));
        tp.topMargin = px(2);
        note.addView(noteTitle, tp);
        int width = px(W);
        note.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        int height = note.getMeasuredHeight();
        int reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
        int x = noteLeft ? pet.left - reach : pet.right - px(CARD_X - TAIL_LEN + 3);
        x = Math.max(work.left - px(CARD_X - 2), Math.min(x, work.right - width + px(CARD_X - 2)));
        int y = Math.max(work.top - px(CARD_Y - 4),
                Math.min(pet.centerY() - px(CARD_Y + 31), work.bottom - height + px(SHADOW_PAD - 4)));
        note.tailY = (pet.centerY() - y) / d;
        noteLp = new WindowManager.LayoutParams(width, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                // never focusable: a message must not take the keyboard from the app below; only a tap on it does anything
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        noteLp.gravity = Gravity.TOP | Gravity.START;
        noteLp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        noteLp.setTitle("Tailmon 일정 알림");
        noteLp.x = x;
        noteLp.y = y;
        note.setAlpha(0f);
        note.setClickable(true);
        note.setContentDescription(when + " " + title + ", 눌러서 닫기");
        note.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            hideNote();
        });
        try {
            wm.addView(note, noteLp);
        } catch (RuntimeException e) {
            note = null;
            return;
        }
        noteAttached = true;
        final Card target = note;
        target.setPivotX(px(noteLeft ? CARD_X + CARD_W + TAIL_LEN : CARD_X - TAIL_LEN));
        target.setPivotY(target.tailY * d);
        target.setScaleX(0.9f);
        target.setScaleY(0.9f);
        target.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(OPEN_MS).setInterpolator(new OvershootInterpolator(1.2f)).start();
    }

    /** she moved: the card keeps beside her */
    void followNote(int dx, int dy) {
        if (!noteAttached || noteLp == null || (dx == 0 && dy == 0)) return;
        noteLp.x += dx;
        noteLp.y += dy;
        try { wm.updateViewLayout(note, noteLp); } catch (RuntimeException ignored) {}
    }

    void hideNote() {
        if (!noteAttached) return;
        noteAttached = false;
        final Card gone = note;
        note = null;
        gone.animate().cancel();
        try { wm.removeView(gone); } catch (RuntimeException ignored) {}
    }

    /* ------------------------------------------------------------ contents (secretary.c geometry, 1 PC pixel = 1 dp) */

    private void build(List<ShortcutsActivity.Slot> slots) {
        TextView title = text("바로가기", 15, t.ink, true);
        title.setPadding(px(6), 0, 0, 0);
        title.setGravity(Gravity.CENTER_VERTICAL);
        String weather = host.weatherLine();
        if (weather == null || weather.isEmpty()) {
            card.addView(title, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(31)));
        } else {   // 날씨 기분: the weather at the header's right (secretary.c draw_bubble)
            LinearLayout head = new LinearLayout(context);
            head.setOrientation(LinearLayout.HORIZONTAL);
            head.setGravity(Gravity.CENTER_VERTICAL);
            head.addView(title, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1));
            TextView w = text(weather, 12, t.ink3, false);
            w.setMaxWidth(px(112));
            w.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams wp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.MATCH_PARENT);
            wp.rightMargin = px(6);
            head.addView(w, wp);
            card.addView(head, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(31)));
        }
        LinearLayout rows = new LinearLayout(context);
        rows.setOrientation(LinearLayout.VERTICAL);
        for (int i = 0; i < slots.size(); i++) {
            ShortcutsActivity.Slot s = slots.get(i);
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(ripple(0, 10));
            row.setContentDescription(s.label);
            TextView avatar = text(letter(s.label), 13, 0xffffffff, true);
            avatar.setGravity(Gravity.CENTER);
            avatar.setBackground(round(avatarColour(s.label), 8));
            LinearLayout.LayoutParams ap = new LinearLayout.LayoutParams(px(26), px(26));
            ap.leftMargin = px(7);
            row.addView(avatar, ap);
            TextView label = text(s.label, 14, t.ink, false);
            LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1);
            tp.leftMargin = px(8);
            tp.rightMargin = px(s.slot <= 9 ? 6 : 10);
            row.addView(label, tp);
            if (s.slot <= 9) {   // the PC's keys 1-9; the same number here
                TextView key = text(Integer.toString(s.slot), 10.5f, t.ink3, true);
                key.setGravity(Gravity.CENTER);
                key.setBackground(outline(fade(t.ink3, 0.5f), 5));
                LinearLayout.LayoutParams kp = new LinearLayout.LayoutParams(px(18), px(18));
                kp.rightMargin = px(10);
                row.addView(key, kp);
            }
            final Uri url = s.url;
            final int slot = s.slot;
            tappable(row, () -> host.open(slot, url));
            LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(ROW_H));
            if (i < slots.size() - 1) rp.bottomMargin = px(ROW_GAP);
            rows.addView(row, rp);
        }
        if (slots.size() > ROWS_SHOWN) {   // a longer list scrolls (the PC's rule), its edges fade where rows go on
            ScrollView scroll = new ScrollView(context);
            scroll.setVerticalScrollBarEnabled(true);
            scroll.setScrollbarFadingEnabled(true);
            scroll.setScrollBarSize(px(3));
            scroll.setVerticalScrollbarThumbDrawable(round(fade(t.ink3, 0.6f), 1.5f));
            scroll.setVerticalFadingEdgeEnabled(true);
            scroll.setFadingEdgeLength(px(18));
            scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
            scroll.setSmoothScrollingEnabled(true);
            scroll.addView(rows, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
            card.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    px(ROWS_SHOWN * (ROW_H + ROW_GAP) - ROW_GAP)));
        } else if (!slots.isEmpty()) {
            card.addView(rows, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        } else {   // nothing to list yet
            LinearLayout empty = new LinearLayout(context);
            empty.setOrientation(LinearLayout.VERTICAL);
            empty.setGravity(Gravity.CENTER);
            empty.setBackground(round(t.surface2, 12));
            empty.addView(text("아직 바로가기가 없어요", 13, t.ink, true));
            TextView hint = text("바로가기 편집에서 추가해 보세요", 12, t.ink2, false);
            LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            hp.topMargin = px(5);
            empty.addView(hint, hp);
            card.addView(empty, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(EMPTY_H)));
        }
        View divider = new View(context);
        divider.setBackgroundColor(t.line);
        LinearLayout.LayoutParams dp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, px(1)));
        dp.topMargin = px(9);
        dp.leftMargin = dp.rightMargin = px(6);
        card.addView(divider, dp);

        boolean recordShown = host.recordOn() || host.recording();
        int[] kinds = recordShown ? new int[]{EDIT, ROAM, RECORD, FEED, WEB, ACCOUNT, EXIT} : new int[]{EDIT, ROAM, FEED, WEB, ACCOUNT, EXIT};
        LinearLayout line = null;
        int half = (ITEM_W - 6) / 2;
        for (int i = 0; i < kinds.length; i++) {
            if (i % 2 == 0) {
                line = new LinearLayout(context);
                line.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams lpp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(BTN_H));
                lpp.topMargin = px(i == 0 ? 9 : BTN_GAP);
                card.addView(line, lpp);
            }
            final int kind = kinds[i];
            boolean primary = kind == EDIT && slots.isEmpty();   // with no shortcuts yet, 바로가기 편집 is the way on
            boolean danger = kind == EXIT;
            LinearLayout b = new LinearLayout(context);
            b.setOrientation(LinearLayout.HORIZONTAL);
            b.setGravity(Gravity.CENTER);
            b.setPadding(px(6), 0, px(6), 0);
            b.setBackground(ripple(primary ? t.acc : t.surface2, 10));
            b.setContentDescription(label(kind));
            if (kind == RECORD && host.recording()) {   // a dot that breathes while the recording runs
                View dot = new View(context);
                GradientDrawable g = new GradientDrawable();
                g.setShape(GradientDrawable.OVAL);
                g.setColor(0xffef4444);
                dot.setBackground(g);
                LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(px(8), px(8));
                op.rightMargin = px(6);
                b.addView(dot, op);
                pulse = ObjectAnimator.ofFloat(dot, View.ALPHA, 1f, 0.15f);
                pulse.setDuration(820);
                pulse.setRepeatCount(ValueAnimator.INFINITE);
                pulse.setRepeatMode(ValueAnimator.REVERSE);
                pulse.setInterpolator(new DecelerateInterpolator());
                pulse.start();
            }
            b.addView(text(label(kind), 12.5f, primary ? t.accInk : danger ? t.bad : t.ink, false));
            tappable(b, () -> host.action(kind));
            // two to a row; an odd last one spans the row, so both columns end together (Kim 2026-12-03: "equalize
            // width of menus of bubble chat (currently left side is longer)")
            boolean alone = i == kinds.length - 1 && i % 2 == 0;
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(px(alone ? ITEM_W : half), px(BTN_H));
            if (i % 2 == 1) bp.leftMargin = px(ITEM_W - 2 * half);
            line.addView(b, bp);
        }
    }

    /* a tap: the ripple, the item sinks a little while pressed, a haptic tick, then the bubble closes and it runs */
    private void tappable(View v, Runnable run) {
        v.setClickable(true);
        v.setHapticFeedbackEnabled(true);
        v.setOnTouchListener((view, e) -> {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    view.animate().scaleX(0.97f).scaleY(0.97f).setDuration(90).setInterpolator(new DecelerateInterpolator()).start();
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    view.animate().scaleX(1f).scaleY(1f).setDuration(160).setInterpolator(new OvershootInterpolator(2f)).start();
                    break;
                default:
                    break;
            }
            return false;   // the click and the ripple go on as usual
        });
        v.setOnClickListener(view -> {
            view.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            dismiss(true);
            run.run();
        });
    }

    private String label(int kind) {
        switch (kind) {
            case EDIT: return "바로가기 편집";
            case ROAM: return host.roaming() ? "이동 멈춤" : "자유 이동";
            case RECORD: return host.recording() ? "녹화 중지" : "화면 녹화";
            case FEED: return "밥 주기";
            case WEB: return "아이몬 웹";
            case EXIT: return "아이몬 종료";
            default: return "아이몬 계정";
        }
    }

    /* the web editor's avatar (web.html: the label's first character, hue from the label, hsl(hue 42% 44%)) */
    private static String letter(String label) {
        if (label == null || label.isEmpty()) return "?";
        return new String(Character.toChars(label.codePointAt(0))).toUpperCase();
    }

    static int avatarColour(String label) {
        int hue = 0;
        if (label != null) for (int k = 0; k < label.length(); k++) hue = (hue * 31 + label.charAt(k)) % 360;
        double s = 0.42, l = 0.44, c = (1 - Math.abs(2 * l - 1)) * s, h = hue / 60.0;
        double x = c * (1 - Math.abs(h % 2 - 1)), m = l - c / 2, r = 0, g = 0, b = 0;
        if (h < 1) { r = c; g = x; } else if (h < 2) { r = x; g = c; } else if (h < 3) { g = c; b = x; }
        else if (h < 4) { g = x; b = c; } else if (h < 5) { r = x; b = c; } else { r = c; b = x; }
        return 0xff000000 | (int) Math.round((r + m) * 255) << 16 | (int) Math.round((g + m) * 255) << 8 | (int) Math.round((b + m) * 255);
    }

    private static int fade(int colour, float k) {
        return Math.round((colour >>> 24) * k) << 24 | (colour & 0xffffff);
    }

    private TextView text(String s, float size, int color, boolean bold) {
        TextView v = new TextView(context);
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_DIP, size);
        v.setTextColor(color);
        v.setSingleLine(true);
        v.setEllipsize(TextUtils.TruncateAt.END);
        v.setIncludeFontPadding(false);
        if (bold) v.setTypeface(Typeface.DEFAULT_BOLD);
        return v;
    }

    private GradientDrawable round(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(px(radius));
        return g;
    }

    private GradientDrawable outline(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(0);
        g.setStroke(Math.max(1, px(1)), color);
        g.setCornerRadius(px(radius));
        return g;
    }

    /* a rounded fill (none for 0) with the accent ripple inside its corners */
    private Drawable ripple(int fill, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(t.ripple), fill == 0 ? null : round(fill, radius), round(0xffffffff, radius));
    }

    /* the card: a soft shadow, the 1 dp border and 16 dp corners, the tail pointing at her, one outline */
    private final class Card extends LinearLayout {
        float tailY = 45;
        private boolean bubbleLeft;
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint border = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path outline = new Path();
        private final RectF arc = new RectF();

        Card(Context c) {
            super(c);
            setOrientation(VERTICAL);
            setWillNotDraw(false);
            setClipChildren(false);
            fill.setStyle(Paint.Style.FILL);
            border.setStyle(Paint.Style.STROKE);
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

        void setSide(boolean leftOfHer) {
            bubbleLeft = leftOfHer;
            setPadding(px(ITEM_X), px(CARD_Y + 9), px(W - ITEM_X - ITEM_W), px(CARD_BOTTOM_PAD + SHADOW_PAD));
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            float l = px(CARD_X), top = px(CARD_Y), r = px(CARD_X + CARD_W), b = getHeight() - px(SHADOW_PAD);
            float rad = px(CARD_R), h = px(TAIL_HALF), n = px(TAIL_LEN);
            float y = Math.max(top + rad + h, Math.min(tailY * d, b - rad - h));
            outline.reset();
            outline.moveTo(l + rad, top);
            outline.lineTo(r - rad, top);
            arc.set(r - 2 * rad, top, r, top + 2 * rad);
            outline.arcTo(arc, 270, 90);
            if (bubbleLeft) {   // the tail on the right edge, its tip at her (secretary.c card_outline)
                outline.lineTo(r, y - h);
                outline.cubicTo(r + n * 0.38f, y - h * 0.58f, r + n * 0.78f, y - h * 0.2f, r + n, y);
                outline.cubicTo(r + n * 0.78f, y + h * 0.2f, r + n * 0.38f, y + h * 0.58f, r, y + h);
            }
            outline.lineTo(r, b - rad);
            arc.set(r - 2 * rad, b - 2 * rad, r, b);
            outline.arcTo(arc, 0, 90);
            outline.lineTo(l + rad, b);
            arc.set(l, b - 2 * rad, l + 2 * rad, b);
            outline.arcTo(arc, 90, 90);
            if (!bubbleLeft) {
                outline.lineTo(l, y + h);
                outline.cubicTo(l - n * 0.38f, y + h * 0.58f, l - n * 0.78f, y + h * 0.2f, l - n, y);
                outline.cubicTo(l - n * 0.78f, y - h * 0.2f, l - n * 0.38f, y - h * 0.58f, l, y - h);
            }
            outline.lineTo(l, top + rad);
            arc.set(l, top, l + 2 * rad, top + 2 * rad);
            outline.arcTo(arc, 180, 90);
            outline.close();
            fill.setColor(t.surface);
            fill.setShadowLayer(px(10), 0, px(4), t.shadow);
            canvas.drawPath(outline, fill);
            fill.clearShadowLayer();
            border.setColor(t.line);
            border.setStrokeWidth(Math.max(1, px(1)));
            canvas.drawPath(outline, border);
        }
    }
}
