package com.kiiwoom8.aimon;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.provider.Settings;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.DecelerateInterpolator;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/* The bubble's 알람 on the phone (ClockActivity holds it; docs/ANDROID.md "알람"): the sheet of NoteSheet (a bottom sheet that
   rises in the bubble's colours and text size, a handle to drag it down, the title with 웹 and 닫기) with a strip of tabs, each tab a
   page of its own (ClockAlarms; the timer, stopwatch and world clock pages after it). The sheet only draws and reports through
   its Listener: ClockActivity makes the calls and hands the answers back. A tap beside the sheet keeps it (as NoteSheet). */
final class ClockSheet extends FrameLayout {
    interface Listener {
        /** a new alarm at this time ("07:30"), once; its row sets the rest */
        void addAlarm(String hhmm);
        /** one line of words for a new timer ("20분 라면"); the server reads it */
        void add(String text);
        /** a change of an alarm or timer: the server's patch (t, days, on, label, hard, pre, snz, ...) */
        void patch(Alarms.Item item, JSONObject patch);
        /** after the undo time, or at once when the sheet closes */
        void delete(Alarms.Item item);
        /** a change of a locked sleep-proof alarm: `mission` 1 once its sums are solved (the request carries it), 0 otherwise */
        default void patch(Alarms.Item item, JSONObject patch, int mission) { patch(item, patch); }
        /** the same for a delete of a locked sleep-proof alarm (mission 1 after its sums) */
        default void delete(Alarms.Item item, int mission) { delete(item); }
        /** a quiet change (오늘만 끄기, 기간 정해 끄기, 모든 알람 끄기 and their 되돌리기; Alarms.quiet): false when the list cannot take it */
        default boolean quiet(String fn, JSONObject arg) { return false; }
        /** a new alarm with the same settings */
        default void copyAlarm(Alarms.Item item) { }
        /** the system's setting screen for what keeps the phone from ringing */
        default void openSetting(android.content.Intent setting) { }
        /** the system time picker; its answer comes back through picked() */
        void pickTime(int minuteOfDay);
        /** Select or clear the alarm's custom tone. */
        default void editTone(Alarms.Item item) { }
        /** 다시 시도 after a load that failed */
        default void reload() { }
        /** a quick timer of this many minutes (the timer tab's chips and its number field) */
        void addTimer(double minutes);
        /** a press of the stopwatch: "start", "stop", "lap" or "reset" */
        void stopwatch(String press);
        /** the world clock's whole list of cities (IANA names) as it should be */
        void cities(List<String> cities);
        /** the web page's alarm page, for what the sheet has no control for */
        void openWeb();
        /** after the closing animation */
        void closed();
    }

    /** one tab's content */
    interface Page {
        /** after the page is shown, or the sheet opened */
        void shown();
        /** Back: true when the page used it (it closed an editor), false when the sheet may close */
        boolean back();
        /** the time picker's answer */
        void picked(int minuteOfDay);
        /** before the sheet closes or the app is left: what is typed or waiting for its undo goes now */
        void flush();
    }

    private static final int OPEN_MS = 240, CLOSE_MS = 170;
    private static final String TAB_KEY = "clockTab";

    private final Listener listener;
    private final ClockUi ui;
    private final boolean still;
    private final ColorDrawable scrim;
    private final ClockUi.Stack sheet;
    private final TextView count;
    private final java.util.Map<View, String> counts = new java.util.HashMap<>();
    private final LinearLayout tabBar;
    private final ClockUi.CapFrame holder;
    private final List<String> tabIds = new ArrayList<>();
    private final List<TextView> tabViews = new ArrayList<>();
    private final List<View> pages = new ArrayList<>();
    private int tab = -1;
    private boolean closing;

    ClockSheet(Context c, Listener l) {
        super(c);
        listener = l;
        ui = new ClockUi(c);
        PetBubble.Theme t = ui.t;
        still = Settings.Global.getFloat(c.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f;
        boolean dark = (0.2126f * ((t.surface >> 16) & 0xff) + 0.7152f * ((t.surface >> 8) & 0xff) + 0.0722f * (t.surface & 0xff)) / 255f < 0.5f;
        scrim = new ColorDrawable(dark ? 0x99000000 : 0x66000000);
        scrim.setAlpha(still ? 255 : 0);
        setBackground(scrim);
        setOnClickListener(v -> hideKeyboard());
        // no text field takes the keyboard by itself: this view holds the focus until a field is touched
        setFocusable(true);
        setFocusableInTouchMode(true);
        setDescendantFocusability(ViewGroup.FOCUS_BEFORE_DESCENDANTS);

        sheet = new ClockUi.Stack(c);
        sheet.setClickable(true);   // a touch on the sheet never reaches the scrim
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(t.surface);
        float r = ui.px(22);
        bg.setCornerRadii(new float[]{r, r, r, r, 0, 0, 0, 0});
        sheet.setBackground(bg);
        sheet.setElevation(ui.px(16));
        LayoutParams slp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        slp.topMargin = ui.px(40);
        addView(sheet, slp);

        // the handle and the title row; dragging here moves the sheet
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(LinearLayout.VERTICAL);
        View handle = new View(c);
        handle.setBackground(ui.round(ClockUi.fade(t.ink3, 0.5f), 2));
        LinearLayout.LayoutParams hl = new LinearLayout.LayoutParams(ui.px(36), ui.px(4));
        hl.gravity = Gravity.CENTER_HORIZONTAL;
        hl.topMargin = ui.px(8);
        head.addView(handle, hl);
        LinearLayout titleRow = new LinearLayout(c);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        titleRow.setPadding(ui.px(20), ui.px(4), ui.px(8), ui.px(4));
        titleRow.addView(ui.text(Tx.t("CK_TITLE"), 18, t.ink, true));
        count = ui.text("", 13, t.ink3, false);
        count.setPadding(ui.px(8), ui.px(2), 0, 0);
        titleRow.addView(count, ui.weight(1));
        TextView web = ui.text(Tx.t("CK_WEB"), 14, t.ink2, false);
        web.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        web.setBackground(ui.ripple(0, 18));
        web.setOnClickListener(v -> { flush(); listener.openWeb(); });
        titleRow.addView(web);
        TextView close = ui.text(Tx.t("B_CLOSE"), 14, t.ink2, false);
        close.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        close.setBackground(ui.ripple(0, 18));
        close.setOnClickListener(v -> close());
        titleRow.addView(close);
        head.addView(titleRow);
        tabBar = new LinearLayout(c);
        tabBar.setOrientation(LinearLayout.HORIZONTAL);
        tabBar.setBackground(ui.round(t.surface2, 18));
        tabBar.setPadding(ui.px(3), ui.px(3), ui.px(3), ui.px(3));
        tabBar.setVisibility(GONE);   // with one tab there is nothing to choose
        LinearLayout.LayoutParams tbl = ui.fill();
        tbl.setMargins(ui.px(20), ui.px(4), ui.px(20), ui.px(6));
        head.addView(tabBar, tbl);
        head.setOnTouchListener(this::drag);
        sheet.addView(head, ui.fill());

        holder = new ClockUi.CapFrame(c);
        sheet.addView(holder, ui.fill());
        sheet.flex = holder;
    }

    ClockUi ui() { return ui; }

    /** a tab: its words, and its page (a Page, which is a view too) */
    <V extends View & ClockSheet.Page> void addTab(String id, String label, V page) {
        tabIds.add(id);
        pages.add(page);
        TextView tv = ui.text(label, 14, ui.t.ink2, false);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(ui.px(2), ui.px(8), ui.px(2), ui.px(8));
        // four tabs on 360 dp: a long word shrinks rather than being cut
        tv.setAutoSizeTextTypeUniformWithConfiguration(Math.round(10 * ui.ts), Math.round(14 * ui.ts), 1, android.util.TypedValue.COMPLEX_UNIT_SP);
        final int k = tabIds.size() - 1;
        tv.setOnClickListener(v -> showTab(k));
        tabViews.add(tv);
        tabBar.addView(tv, ui.weight(1));
        tabBar.setVisibility(tabIds.size() > 1 ? VISIBLE : GONE);
    }

    /** the tab last used (kept in the account's cache), or `fallback` */
    void showSaved(String fallback) {
        String id = Account.cache(getContext()).getString(TAB_KEY, fallback);
        int k = tabIds.indexOf(id);
        showTab(k < 0 ? Math.max(0, tabIds.indexOf(fallback)) : k);
    }

    void showTab(int k) {
        if (k < 0 || k >= pages.size() || k == tab) return;
        if (tab >= 0) ((Page) pages.get(tab)).flush();
        tab = k;
        holder.removeAllViews();
        holder.addView(pages.get(k), new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        for (int i = 0; i < tabViews.size(); i++) {
            boolean on = i == k;
            TextView tv = tabViews.get(i);
            tv.setSelected(on);
            tv.setTextColor(on ? ui.t.acc : ui.t.ink2);   // surface-3 thumb, raised in light (docs/DESIGN.md "Segmented")
            tv.setTypeface(Typeface.create("sans-serif-medium", on ? Typeface.BOLD : Typeface.NORMAL));
            tv.setBackground(on ? ui.round(ui.t.surface3, 15) : null);
            tv.setElevation(on && (ui.t.surface >> 16 & 0xff) + (ui.t.surface >> 8 & 0xff) + (ui.t.surface & 0xff) > 384 ? ui.px(1.5f) : 0);   // light only
        }
        String line = counts.get(pages.get(k));
        count.setText(line == null ? "" : line);
        Account.cache(getContext()).edit().putString(TAB_KEY, tabIds.get(k)).apply();
        hideKeyboard();
        ((Page) pages.get(k)).shown();
    }

    /** the id of the tab shown ("" before the first) */
    String tabId() { return tab < 0 ? "" : tabIds.get(tab); }

    /** the line beside the title for a page: how many alarms are on, or the like (shown while that page is) */
    void setCount(View page, String s) {
        counts.put(page, s);
        if (tab >= 0 && pages.get(tab) == page) count.setText(s);
    }

    private Page page() { return tab < 0 ? null : (Page) pages.get(tab); }

    void picked(int minuteOfDay) {
        Page p = page();
        if (p != null) p.picked(minuteOfDay);
    }

    /** what is typed or waiting for its undo goes now (every page, the activity stops or the sheet closes) */
    void flush() {
        for (View p : pages) ((Page) p).flush();
    }

    /** Back: leaves what the page has open first, then closes */
    void back() {
        Page p = page();
        if (p != null && p.back()) return;
        close();
    }

    /** rises from the bottom (none while Android's animations are off) */
    void open() {
        if (still) return;
        getViewTreeObserver().addOnPreDrawListener(new ViewTreeObserver.OnPreDrawListener() {
            @Override public boolean onPreDraw() {
                getViewTreeObserver().removeOnPreDrawListener(this);
                sheet.setTranslationY(sheet.getHeight());
                sheet.animate().translationY(0).setDuration(OPEN_MS).setInterpolator(new DecelerateInterpolator(2.2f)).start();
                fadeScrim(255, OPEN_MS);
                return true;
            }
        });
    }

    void close() {
        if (closing) return;
        closing = true;
        flush();
        hideKeyboard();
        if (still || sheet.getHeight() == 0 || !isAttachedToWindow()) { listener.closed(); return; }
        fadeScrim(0, CLOSE_MS);
        sheet.animate().translationY(sheet.getHeight()).setDuration(CLOSE_MS).setInterpolator(new AccelerateInterpolator(1.6f))
                .setListener(new AnimatorListenerAdapter() {
                    @Override public void onAnimationEnd(Animator a) { listener.closed(); }
                }).start();
    }

    boolean closing() { return closing; }

    private void fadeScrim(int to, int ms) {
        ValueAnimator a = ValueAnimator.ofInt(scrim.getAlpha(), to);
        a.setDuration(ms);
        a.addUpdateListener(v -> scrim.setAlpha((int) v.getAnimatedValue()));
        a.start();
    }

    private void hideKeyboard() {
        InputMethodManager imm = getContext().getSystemService(InputMethodManager.class);
        if (imm != null) imm.hideSoftInputFromWindow(getWindowToken(), 0);
        requestFocus();   // the field lets go, and no other one takes it
    }

    /* a sheet no wider than 560 dp on a tablet or in landscape */
    @Override protected void onMeasure(int ws, int hs) {
        int want = MeasureSpec.getSize(ws) > ui.px(600) ? ui.px(560) : LayoutParams.MATCH_PARENT;
        ViewGroup.LayoutParams lp = sheet.getLayoutParams();
        if (lp.width != want) lp.width = want;
        // one height for all four tabs: three quarters of the screen (at least 420 dp), or the room above the keyboard
        int wantH = LayoutParams.WRAP_CONTENT;
        if (MeasureSpec.getMode(hs) != MeasureSpec.UNSPECIFIED) {
            LayoutParams slp = (LayoutParams) sheet.getLayoutParams();
            int room = Math.max(0, MeasureSpec.getSize(hs) - getPaddingTop() - getPaddingBottom() - slp.topMargin - slp.bottomMargin);
            wantH = Math.min(room, Math.max(Math.round(0.75f * getResources().getDisplayMetrics().heightPixels), ui.px(420)));
        }
        if (lp.height != wantH) lp.height = wantH;
        super.onMeasure(ws, hs);
    }

    /* drag the head down to close; a short drag springs back */
    private float closeFrom;
    private boolean dragging;
    private VelocityTracker velocity;

    private boolean drag(View v, MotionEvent e) {
        MotionEvent raw = MotionEvent.obtain(e);
        raw.setLocation(e.getRawX(), e.getRawY());   // the head moves with the sheet: track the screen's coordinates
        try {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    closeFrom = e.getRawY();
                    dragging = false;
                    if (velocity != null) velocity.recycle();
                    velocity = VelocityTracker.obtain();
                    velocity.addMovement(raw);
                    return true;
                case MotionEvent.ACTION_MOVE: {
                    if (velocity != null) velocity.addMovement(raw);
                    float dy = e.getRawY() - closeFrom;
                    if (!dragging && dy > ViewConfiguration.get(getContext()).getScaledTouchSlop()) dragging = true;
                    if (dragging && !closing) {
                        float y = Math.max(0, dy);
                        sheet.setTranslationY(y);
                        int h = Math.max(1, sheet.getHeight());
                        scrim.setAlpha(Math.round(255 * (1 - Math.min(1f, y / h))));
                    }
                    return true;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: {
                    float vy = 0;
                    if (velocity != null) {
                        velocity.addMovement(raw);
                        velocity.computeCurrentVelocity(1000);
                        vy = velocity.getYVelocity();
                        velocity.recycle();
                        velocity = null;
                    }
                    if (dragging && !closing) {
                        if (sheet.getTranslationY() > sheet.getHeight() * 0.3f || vy > ui.px(900)) close();
                        else {
                            sheet.animate().translationY(0).setDuration(160).setInterpolator(new DecelerateInterpolator()).start();
                            fadeScrim(255, 160);
                        }
                    }
                    dragging = false;
                    return true;
                }
                default:
                    return false;
            }
        } finally {
            raw.recycle();
        }
    }
}
