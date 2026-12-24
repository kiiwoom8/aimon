package com.kiiwoom8.aimon;

import android.content.Context;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/* The 타이머 tab of the clock sheet: the quick times (1 3 5 10 15 30 minutes) start one with a tap, the line at the foot takes
   a number of minutes or words ("20분 라면"), and the running ones count down, each with 취소. A timer is the server's item
   (kind "timer", ring time `at`); the countdown is worked out here from the server's clock (the offset of the last view), once a
   second, and rings through AlarmManager as before: this page only draws. */
final class ClockTimers extends ClockUi.Stack implements ClockSheet.Page {
    static final int[] QUICK = {1, 3, 5, 10, 15, 30};
    private static final long AGAIN_MS = 700;    // a second tap on the same quick time this soon is the same tap

    private final ClockSheet sheet;
    private final ClockSheet.Listener listener;
    private final ClockUi ui;
    private final LinearLayout rows;
    private ClockComposer composer;
    private final long[] lastTap = new long[QUICK.length];

    private List<Alarms.Item> timers;           // null = not read yet
    private List<String> adding = new ArrayList<>();
    private long offset;
    private boolean loadFailed;
    private final List<TextView> clocks = new ArrayList<>();
    private final List<Long> ends = new ArrayList<>();
    private boolean ticking;

    ClockTimers(Context c, ClockSheet sheet, ClockSheet.Listener l) {
        super(c);
        this.sheet = sheet;
        listener = l;
        ui = sheet.ui();
        LinearLayout quick = new LinearLayout(c);
        quick.setOrientation(LinearLayout.HORIZONTAL);
        quick.setPadding(ui.px(16), ui.px(6), ui.px(16), ui.px(10));
        for (int i = 0; i < QUICK.length; i++) {
            final int k = i;
            TextView chip = ui.chip(Tx.t("CK_MIN", QUICK[i]), false, v -> {
                long now = android.os.SystemClock.uptimeMillis();
                if (now - lastTap[k] < AGAIN_MS) return;
                lastTap[k] = now;
                v.performHapticFeedback(android.view.HapticFeedbackConstants.KEYBOARD_TAP);
                composer.clearProblem();
                listener.addTimer(QUICK[k]);
            });
            chip.setPadding(0, 0, 0, 0);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ui.px(44), 1);
            lp.rightMargin = i < QUICK.length - 1 ? ui.px(5) : 0;
            quick.addView(chip, lp);
        }
        addView(quick, ui.fill());

        ClockUi.MaxScroll scroll = new ClockUi.MaxScroll(c);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, ui.px(2), 0, ui.px(8));
        scroll.addView(rows, new android.widget.ScrollView.LayoutParams(android.widget.ScrollView.LayoutParams.MATCH_PARENT,
                android.widget.ScrollView.LayoutParams.WRAP_CONTENT));
        addView(scroll, ui.fill());
        flex = scroll;
        minFlex = ui.px(64);
        addView(ui.rule(), new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, ui.px(1))));
        composer = new ClockComposer(c, ui, Tx.t("CK_TIMER_HINT"), InputType.TYPE_CLASS_TEXT, 200, text -> {
            Double n = number(text);
            if (n != null) listener.addTimer(n);
            else listener.add(text);
        });
        addView(composer, ui.fill());
        render();
    }

    /** "20" and "7.5" are minutes; anything else is words for the server to read ("20분 라면") */
    static Double number(String text) {
        try {
            if (!text.matches("\\d+([.,]\\d+)?")) return null;
            double d = Double.parseDouble(text.replace(',', '.'));
            return d > 0 ? d : null;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    /** the account's alarms and timers (null = not read yet), the timers' words still on their way, the server clock's offset */
    void setItems(List<Alarms.Item> all, List<String> waiting, long serverOffset) {
        loadFailed = false;
        offset = serverOffset;
        adding = waiting == null ? new ArrayList<>() : waiting;
        if (all == null) timers = null;
        else {
            timers = new ArrayList<>();
            for (Alarms.Item it : all) if (it.timer()) timers.add(it);
        }
        render();
    }

    void loadFailed() {
        if (timers != null) return;
        loadFailed = true;
        render();
    }

    void failed(String why) { composer.problem(why); }

    void addFailed(String text, String why) {
        composer.restore(text);
        composer.problem(why);
    }

    @Override public void shown() { render(); }

    @Override public boolean back() { return false; }

    @Override public void picked(int minuteOfDay) {}

    @Override public void flush() {}

    /* ------------------------------------------------------------ drawing */

    private long serverNow() { return System.currentTimeMillis() + offset; }

    private void render() {
        rows.removeAllViews();
        clocks.clear();
        ends.clear();
        if (timers == null) {
            rows.addView(loadFailed ? ui.retry(Tx.t("CK_LOAD_FAIL"), () -> { loadFailed = false; render(); listener.reload(); })
                    : ui.message(Tx.t("CK_LOADING"), null));
            sheet.setCount(this, "");
            return;
        }
        List<Alarms.Item> list = new ArrayList<>(timers);
        java.util.Collections.sort(list, (a, b) -> Long.compare(a.at, b.at));
        for (String text : adding) {
            LinearLayout r = new LinearLayout(getContext());
            r.setOrientation(LinearLayout.VERTICAL);
            r.setPadding(ui.px(20), ui.px(13), ui.px(16), ui.px(12));
            r.addView(ui.text(text, 15, ui.t.ink, false));
            TextView b = ui.text(Tx.t("CK_SAVING"), 12, ui.t.ink3, false);
            b.setPadding(0, ui.px(4), 0, 0);
            r.addView(b);
            rows.addView(r);
        }
        for (Alarms.Item it : list) rows.addView(row(it));
        if (list.isEmpty() && adding.isEmpty()) rows.addView(ui.message(Tx.t("CK_TIMER_EMPTY"), Tx.t("CK_TIMER_EMPTY_HINT")));
        int running = 0;
        for (Alarms.Item it : list) if (it.on && it.at > serverNow()) running++;
        sheet.setCount(this, running == 0 ? "" : Tx.t("CK_TIMERS_RUN", running));
        startTick();
    }

    private View row(Alarms.Item it) {
        Context c = getContext();
        PetBubble.Theme t = ui.t;
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(ui.px(20), ui.px(8), ui.px(8), ui.px(8));
        r.setMinimumHeight(ui.px(64));
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        TextView left = ui.text(left(it), 28, it.on ? t.ink : t.ink3, true);
        left.setFontFeatureSettings("tnum");
        body.addView(left);
        clocks.add(left);
        ends.add(it.on && it.at > serverNow() ? it.at : 0L);
        String sub = (it.label.isEmpty() ? "" : it.label + " · ") + length(it.mins);
        TextView s = ui.text(sub, 12.5f, t.ink3, false);
        s.setPadding(0, ui.px(3), 0, 0);
        body.addView(s);
        r.addView(body, ui.weight(1));
        TextView cancel = ui.text(Tx.t("CK_CANCEL"), 14, t.bad, true);
        cancel.setGravity(Gravity.CENTER);
        cancel.setPadding(ui.px(14), ui.px(12), ui.px(14), ui.px(12));
        cancel.setBackground(ui.ripple(0, 18));
        cancel.setContentDescription(Tx.t("CK_CANCEL") + " " + length(it.mins));
        cancel.setOnClickListener(v -> listener.delete(it.copy()));
        r.addView(cancel);
        return r;
    }

    private String left(Alarms.Item it) {
        if (!it.on) return length(it.mins);
        long ms = it.at - serverNow();
        if (ms <= 0) return Tx.t("CK_TIMER_DONE");
        return clock((ms + 999) / 1000);
    }

    /** m:ss, or h:mm:ss from an hour */
    static String clock(long secs) {
        if (secs >= 3600) return String.format(Locale.ROOT, "%d:%02d:%02d", secs / 3600, secs / 60 % 60, secs % 60);
        return String.format(Locale.ROOT, "%d:%02d", secs / 60, secs % 60);
    }

    /** a timer's length in words: 5분, 1시간, 1분 30초, 30초 */
    static String length(double mins) {
        long secs = Math.round(mins * 60);
        if (secs <= 0) return "";
        if (secs % 3600 == 0) return Tx.t("CK_HOUR", secs / 3600);
        if (secs < 60) return Tx.t("CK_SEC", secs);
        if (secs % 60 == 0) return Tx.t("CK_MIN", secs / 60);
        return Tx.t("CK_MIN", secs / 60) + " " + Tx.t("CK_SEC", secs % 60);
    }

    /* the countdowns tick once a second while this page is on the screen */
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            ticking = false;
            long now = serverNow();
            boolean ended = false;
            for (int i = 0; i < clocks.size(); i++) {
                long at = ends.get(i);
                if (at == 0) continue;
                long ms = at - now;
                if (ms <= 0) { ended = true; continue; }
                clocks.get(i).setText(clock((ms + 999) / 1000));
            }
            if (ended) { render(); return; }
            startTick();
        }
    };

    private void startTick() {
        if (ticking || !isAttachedToWindow()) return;
        for (Long e : ends) if (e != 0) { ticking = true; postDelayed(tick, 1000 - System.currentTimeMillis() % 1000); return; }
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        startTick();
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(tick);
        ticking = false;
        super.onDetachedFromWindow();
    }
}
