package com.kiiwoom8.aimon;

import android.content.Context;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

/* The 스톱워치 tab: the time in big digits, 시작 / 중지 and 랩 / 초기화, and the laps below. The stopwatch is the account's (ClockState: the
   same on the PC, the phone and the web page; start it here, stop it there): the page draws the state it is given (the saved answer with the
   presses on their way laid on it) and counts on by itself while it runs, from the server's clock (offset of the last answer), every frame
   while shown. A press shows at once; the server hears it in the background and the list goes back with the reason if it cannot. */
final class ClockStopwatch extends ClockUi.Stack implements ClockSheet.Page {
    private final ClockSheet sheet;
    private final ClockSheet.Listener listener;
    private final ClockUi ui;
    private final TextView time, problem;
    private final TextView left, right;
    private final LinearLayout laps;

    private ClockState.View view;     // null = not read yet
    private boolean loadFailed;
    private boolean frames;

    ClockStopwatch(Context c, ClockSheet sheet, ClockSheet.Listener l) {
        super(c);
        this.sheet = sheet;
        listener = l;
        ui = sheet.ui();
        PetBubble.Theme t = ui.t;
        time = ui.text("0:00.00", 52, t.ink, true);
        time.setFontFeatureSettings("tnum");
        time.setGravity(Gravity.CENTER);
        time.setPadding(0, ui.px(18), 0, ui.px(14));
        time.setSingleLine(true);
        addView(time, ui.fill());

        LinearLayout buttons = new LinearLayout(c);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setPadding(ui.px(20), 0, ui.px(20), ui.px(10));
        left = button();
        right = button();
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ui.px(52), 1);
        lp.rightMargin = ui.px(10);
        buttons.addView(left, lp);
        buttons.addView(right, new LinearLayout.LayoutParams(0, ui.px(52), 1));
        addView(buttons, ui.fill());

        problem = ui.note("", t.bad);
        problem.setPadding(ui.px(24), 0, ui.px(24), ui.px(6));
        problem.setVisibility(GONE);
        addView(problem, ui.fill());
        addView(ui.rule(), new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, ui.px(1))));

        ClockUi.MaxScroll scroll = new ClockUi.MaxScroll(c);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        laps = new LinearLayout(c);
        laps.setOrientation(LinearLayout.VERTICAL);
        laps.setPadding(0, ui.px(2), 0, ui.px(10));
        scroll.addView(laps, new android.widget.ScrollView.LayoutParams(android.widget.ScrollView.LayoutParams.MATCH_PARENT,
                android.widget.ScrollView.LayoutParams.WRAP_CONTENT));
        addView(scroll, ui.fill());
        flex = scroll;
        minFlex = ui.px(48);
        render();
    }

    private TextView button() {
        TextView b = ui.text("", 16, ui.t.ink, true);
        b.setGravity(Gravity.CENTER);
        b.setClickable(true);
        b.setFocusable(true);
        return b;
    }

    /** the state to draw (null = not read yet); the presses on their way are already on it */
    void setView(ClockState.View v) {
        view = v;
        loadFailed = false;
        render();
    }

    void loadFailed() {
        if (view != null) return;
        loadFailed = true;
        render();
    }

    void failed(String why) {
        problem.setText(why == null ? "" : why);
        problem.setVisibility(why == null || why.isEmpty() ? GONE : VISIBLE);
    }

    @Override public void shown() { render(); }

    @Override public boolean back() { return false; }

    @Override public void picked(int minuteOfDay) {}

    @Override public void flush() {}

    /* ------------------------------------------------------------ drawing */

    /** m:ss.cc, or h:mm:ss.cc from an hour */
    static String format(long ms) {
        long cs = Math.max(0, ms) / 10;
        long s = cs / 100;
        if (s >= 3600) return String.format(Locale.ROOT, "%d:%02d:%02d.%02d", s / 3600, s / 60 % 60, s % 60, cs % 100);
        return String.format(Locale.ROOT, "%d:%02d.%02d", s / 60, s % 60, cs % 100);
    }

    private void style(TextView b, String label, boolean primary, boolean enabled, View.OnClickListener l) {
        PetBubble.Theme t = ui.t;
        b.setText(label);
        b.setTextColor(!enabled ? t.ink3 : primary ? t.accInk : t.ink);
        b.setBackground(ui.ripple(!enabled ? ClockUi.fade(t.surface2, 0.6f) : primary ? t.acc : t.surface2, 26));
        b.setEnabled(enabled);
        b.setOnClickListener(enabled ? l : null);
        b.setContentDescription(label);
    }

    private void press(View v, String kind) {
        v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
        listener.stopwatch(kind);
    }

    private void render() {
        laps.removeAllViews();
        if (view == null) {
            time.setText(format(0));
            style(left, Tx.t("CK_SW_LAP"), false, false, null);
            style(right, Tx.t("CK_SW_START"), true, false, null);
            laps.addView(loadFailed ? ui.retry(Tx.t("CK_LOAD_FAIL"), () -> { loadFailed = false; render(); listener.reload(); })
                    : ui.message(Tx.t("CK_LOADING"), null));
            sheet.setCount(this, "");
            return;
        }
        ClockState.Sw sw = view.sw;
        boolean fresh = !sw.on && sw.acc == 0 && sw.laps.length == 0;
        style(right, sw.on ? Tx.t("CK_SW_STOP") : Tx.t("CK_SW_START"), true, true, v -> press(v, sw.on ? "stop" : "start"));
        if (sw.on) style(left, Tx.t("CK_SW_LAP"), false, sw.laps.length < ClockState.MAX_LAPS, v -> press(v, "lap"));
        else style(left, Tx.t("CK_SW_RESET"), false, !fresh, v -> press(v, "reset"));
        sheet.setCount(this, sw.laps.length == 0 ? "" : Tx.t("CK_LAPS_N", sw.laps.length));
        if (sw.laps.length >= ClockState.MAX_LAPS && sw.on) failed(Tx.t("CK_LAPS_FULL", ClockState.MAX_LAPS));
        long best = -1, worst = -1;
        long[] split = new long[sw.laps.length];
        for (int i = 0; i < sw.laps.length; i++) {
            split[i] = sw.laps[i] - (i == 0 ? 0 : sw.laps[i - 1]);
            if (sw.laps.length > 2) {
                if (best < 0 || split[i] < best) best = split[i];
                if (worst < 0 || split[i] > worst) worst = split[i];
            }
        }
        for (int i = sw.laps.length - 1; i >= 0; i--) {   // the newest on top
            LinearLayout r = new LinearLayout(getContext());
            r.setOrientation(LinearLayout.HORIZONTAL);
            r.setGravity(Gravity.CENTER_VERTICAL);
            r.setPadding(ui.px(24), ui.px(10), ui.px(24), ui.px(10));
            int tint = split[i] == best ? ui.t.acc : split[i] == worst ? ui.t.bad : ui.t.ink;
            r.addView(ui.text(Tx.t("CK_LAP_N", i + 1), 14, ui.t.ink3, false), ui.weight(1));
            TextView a = ui.text("+" + format(split[i]), 15, tint, false);
            a.setFontFeatureSettings("tnum");
            r.addView(a);
            TextView b = ui.text(format(sw.laps[i]), 15, ui.t.ink2, false);
            b.setFontFeatureSettings("tnum");
            b.setMinWidth(ui.px(96));
            b.setGravity(Gravity.END);
            r.addView(b);
            laps.addView(r);
        }
        paint();
        startFrames();
    }

    /* the digits: the view's elapsed time on the server's clock */
    private void paint() {
        if (view == null) return;
        time.setText(format(view.sw.elapsed(view.serverNow())));
    }

    private final Runnable frame = new Runnable() {
        @Override public void run() {
            frames = false;
            paint();
            startFrames();
        }
    };

    private void startFrames() {
        if (frames || view == null || !view.sw.on || !isAttachedToWindow()) return;
        frames = true;
        postOnAnimation(frame);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        paint();
        startFrames();
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(frame);
        frames = false;
        super.onDetachedFromWindow();
    }
}
