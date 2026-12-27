package com.kiiwoom8.aimon;

import android.app.AlertDialog;
import android.app.DatePickerDialog;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.Collections;
import java.util.List;
import java.util.function.IntConsumer;

/* The 알람 tab of the clock sheet (docs/ANDROID.md "알람"): the account's alarms, a button that adds one (알람 추가: the
   system's time picker, then the new row opens for its days and name), and a tap on a row opens it where it is: the time (the system's picker), the seven days, the
   name, how it rings (일반 / 끌 때까지 / 문제 풀기), the notice before it (미리 알림), 다시 알림, 삭제 (it can come back for five seconds).
   Every change shows at once and is sent in the background (ClockActivity): when the server refuses it, the list goes back and says
   why, and a name being typed stays. No field takes the keyboard by itself. Draws and reports only; the timers are the next tab's.
   Turning alarms off for a while (docs/ALARM_QUIET.md): the next alarm and 끄기 of its one ring on top, 오늘 끄기 / 모든 알람 끄기 for
   some days, 오늘만 끄기 on each repeating row, a switch off that asks how long, a long press for every choice, an undo bar that says
   what rings next, and a warning when the phone cannot ring. These go through Listener.quiet (Alarms.quiet: offline too). */
final class ClockAlarms extends ClockUi.Stack implements ClockSheet.Page {
    private static final int UNDO_MS = 5000, QUIET_UNDO_MS = 8000, TICK_MS = 15000;
    private static final int MAX_DAYS = 92;   // the server's limit of a pause or an all-off
    private static final int[] PRE = {0, 15, 30, 60, 120}, SNZ = {5, 10, 15, 20, 30}, PRESETS = {127, 31, 96};

    private final ClockSheet sheet;
    private final ClockSheet.Listener listener;
    private final ClockUi ui;
    private final ClockUi.MaxScroll scroll;
    private final LinearLayout rows;
    private final LinearLayout undoBar;
    private final TextView problem;
    private final TextView undoText, undoButton;
    private final LinearLayout warnBar;       // why the phone cannot ring, each with the button to its setting
    private final LinearLayout offBar;        // the next alarm with 끄기, 오늘 끄기 / 모든 알람 끄기; while all are off: the line and 다시 켜기
    private final LinearLayout shelf;         // 오늘 꺼 둔 알람: today's rings left out by hand, each with 다시 켜기
    private TextView headline, headRest;      // the next alarm and the time left, redrawn by the clock tick
    private Runnable quietUndo;               // what the undo bar's 되돌리기 puts back (null = the deletion that waits)
    private long offUntil;                    // the alarms are off until this server ms (0 = not off)
    int blockedForTest = -1;                  // tests and pictures only: the bits of blocked() to show

    private List<Alarms.Item> items;          // null = not read yet
    private final java.util.Set<String> offNew = new java.util.HashSet<>();   // the alarms switched on or saved while all alarms were off
    private List<String> adding = new ArrayList<>();   // the times sent and not answered: shown as rows that wait
    private long offset;
    private boolean loadFailed;
    private String openId = "";               // the alarm shown open
    private String revealId = "";             // the row just opened: scrolled into view when it is laid out
    private String seenId = "";               // the row just closed or switched: the sort may move it, so it is shown and flashed
    private String openWas = "";              // the open row and its place at the last draw: moved by the sort, it is shown again
    private int openAt;
    private TextView add;                     // the bottom button: Add alarm, or Save while an alarm is open
    private EditText labelField;              // the open alarm's name field, kept while its row is redrawn
    private String labelId = "", labelSent = "";
    private Alarms.Item deleting;             // gone from the list, sent when the undo time runs out
    private int deletingMission;              // 1 when its sums were solved to delete a sleep-proof alarm that is locked
    private String drawn = "";                // what the rows show now: a view that changes nothing is not drawn again (it would drop the keyboard)
    private boolean rendering, again;
    private boolean pickingNew;               // the time picker is open for a new alarm, not for the open row
    private String newTime = "";              // the new alarm's time until it is in the list: its row opens by itself

    ClockAlarms(Context c, ClockSheet sheet, ClockSheet.Listener l) {
        super(c);
        this.sheet = sheet;
        listener = l;
        ui = sheet.ui();
        PetBubble.Theme t = ui.t;

        warnBar = new LinearLayout(c);
        warnBar.setOrientation(LinearLayout.VERTICAL);
        warnBar.setVisibility(GONE);
        offBar = new LinearLayout(c);
        offBar.setOrientation(LinearLayout.VERTICAL);
        offBar.setPadding(ui.px(20), ui.px(2), ui.px(16), ui.px(4));
        offBar.setVisibility(GONE);
        shelf = new LinearLayout(c);
        shelf.setOrientation(LinearLayout.VERTICAL);
        shelf.setPadding(ui.px(20), ui.px(2), ui.px(16), ui.px(4));
        shelf.setVisibility(GONE);

        scroll = new ClockUi.MaxScroll(c);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        scroll.setVerticalScrollbarThumbDrawable(ui.round(ClockUi.fade(t.ink3, 0.6f), 1.5f));
        rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, ui.px(2), 0, ui.px(8));
        // the warnings and the top bar scroll away with the rows: fixed above them, a short screen showed one alarm or none
        LinearLayout list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        list.addView(warnBar, ui.fill());
        list.addView(offBar, ui.fill());
        list.addView(shelf, ui.fill());
        list.addView(rows, ui.fill());
        scroll.addView(list, new android.widget.ScrollView.LayoutParams(android.widget.ScrollView.LayoutParams.MATCH_PARENT,
                android.widget.ScrollView.LayoutParams.WRAP_CONTENT));
        addView(scroll, ui.fill());
        // the keyboard came up and the list got shorter: the name being typed stays above it
        scroll.addOnLayoutChangeListener((v, left, top, right, b, ol, ot, or, ob) -> {
            if (b - top < ob - ot && labelField != null && labelField.isFocused()) v.post(() -> {
                if (labelField != null && labelField.isFocused()) labelField.requestRectangleOnScreen(new android.graphics.Rect(0, 0, labelField.getWidth(), labelField.getHeight() + ui.px(8)), true);
            });
        });
        flex = scroll;
        minFlex = ui.px(64);

        // what was just done (a deletion, or an alarm turned off and what rings next) · 되돌리기
        undoBar = new LinearLayout(c);
        undoBar.setOrientation(LinearLayout.HORIZONTAL);
        undoBar.setGravity(Gravity.CENTER_VERTICAL);
        undoBar.setPadding(ui.px(16), ui.px(4), ui.px(4), ui.px(4));
        undoBar.setBackground(ui.round(t.ink, 12));
        undoText = ui.text("", 14, t.surface, false);
        undoText.setSingleLine(false);
        undoText.setMaxLines(3);
        undoText.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        undoBar.addView(undoText, ui.weight(1));
        undoButton = ui.text("", 14, t.surface, true);
        undoButton.setGravity(Gravity.CENTER);
        undoButton.setMinHeight(ui.px(48));
        undoButton.setMinWidth(ui.px(48));
        undoButton.setPadding(ui.px(14), ui.px(10), ui.px(14), ui.px(10));
        undoButton.setBackground(ui.ripple(0, 10));
        undoButton.setOnClickListener(v -> undo());
        undoBar.addView(undoButton);
        undoBar.setVisibility(GONE);
        LinearLayout.LayoutParams ul = ui.fill();
        ul.setMargins(ui.px(12), 0, ui.px(12), ui.px(8));
        addView(undoBar, ul);
        addView(ui.rule(), new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, ui.px(1))));

        problem = ui.note("", t.bad);
        problem.setPadding(ui.px(20), ui.px(8), ui.px(20), 0);
        problem.setVisibility(GONE);
        addView(problem, ui.fill());
        // with an alarm open the button saves it (every change is already sent; this sends the name and closes the row)
        add = ui.chip(Tx.t("CK_ADD"), true, v -> {
            commitLabel();
            failed("");
            if (!openId.isEmpty()) { hideKeyboard(); seenId = openId; closeEditor(); render(); return; }
            pickingNew = true;
            listener.pickTime((Calendar.getInstance().get(Calendar.HOUR_OF_DAY) + 1) % 24 * 60);
        });
        add.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16 * ui.ts);
        LinearLayout.LayoutParams al = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, ui.px(50));
        al.setMargins(ui.px(16), ui.px(10), ui.px(16), ui.px(12));
        addView(add, al);
        render();
    }

    /* ------------------------------------------------------------ what the sheet is told */

    /** the account's alarms and timers (null = not read yet) with the new times still on their way, and the server clock's offset */
    void setItems(List<Alarms.Item> all, List<String> waiting, long serverOffset) {
        loadFailed = false;
        offset = serverOffset;
        adding = waiting == null ? new ArrayList<>() : waiting;
        if (all == null) items = null;
        else {
            List<Alarms.Item> was = items;
            items = new ArrayList<>();
            for (Alarms.Item it : all) if (!it.timer()) items.add(it);
            if (was != null && !newTime.isEmpty()) for (Alarms.Item it : items) {
                if (!it.t.equals(newTime) || has(was, it.id)) continue;
                newTime = "";
                if (openId.isEmpty()) openId = revealId = it.id;
                break;
            }
            if (!openId.isEmpty() && find(openId) == null) closeEditor();   // gone elsewhere
        }
        if (!signature().equals(drawn)) render();
    }

    /** all the alarms are off until this server ms (0 = not): the top bar shows it */
    void setOff(long until) {
        offUntil = until;
    }

    /** the top: the next alarm with 끄기 of that one ring, 오늘 끄기 and 모든 알람 끄기; while all are off, the line that says until when and 다시 켜기 */
    private void drawOffBar(List<Alarms.Item> list, long now) {
        offBar.removeAllViews();
        headline = headRest = null;
        boolean any = false;
        for (Alarms.Item it : list) if (it.on) any = true;
        if (offUntil == 0 && !any) { offBar.setVisibility(GONE); return; }
        offBar.setVisibility(VISIBLE);
        PetBubble.Theme t = ui.t;
        Alarms.View view = viewOf(list);
        Alarms.Fire next = Alarms.nextAlarm(view, now);
        if (offUntil != 0) {
            Alarms.Fire still = guardStill(list, now);   // a sleep-proof ring the window does not hold: the bar says it rings (S5)
            TextView line = ui.note(still != null ? Tx.t("AQ_OFF_GUARD", dayText(still.at, offset, now), clockOf(still.at)) : offText(next, now), t.ink);
            LinearLayout r = hrow();
            r.addView(line, ui.weight(1));
            r.addView(action(Tx.t("AL_OFF_BACK"), true, v -> allOff("")), side());
            offBar.addView(r);
            return;
        }
        // large text: the button goes under the headline, so the time is never cut
        boolean large = ui.ts * getResources().getConfiguration().fontScale > 1.15f;
        LinearLayout r = hrow();
        if (large) r.setOrientation(LinearLayout.VERTICAL);
        LinearLayout words = new LinearLayout(getContext());
        words.setOrientation(LinearLayout.VERTICAL);
        headline = ui.text("", 15, next == null ? t.ink2 : t.ink, true);
        headline.setSingleLine(false);
        headline.setMaxLines(3);
        headRest = ui.text("", 12.5f, t.acc, false);
        headRest.setPadding(0, ui.px(3), 0, 0);
        words.addView(headline);
        words.addView(headRest);
        r.addView(words, large ? ui.fill() : ui.weight(1));
        if (next != null) {
            final Alarms.Item it = next.item;
            final long ringAt = next.at;   // the ring the label names: a tap leaves out this one, not whatever is next by then
            TextView off = action(it.days == 0 ? Tx.t("CK_UNSTOPPED_STOP") : justLabel(next.at, offset, now), true, v -> skipNext(it, ringAt));
            off.setContentDescription(off.getText() + " " + timeText(getContext(), it.t) + " " + it.label);
            LinearLayout.LayoutParams op = side();
            if (large) { op.gravity = Gravity.END; op.topMargin = ui.px(4); }
            r.addView(off, op);
        }
        offBar.addView(r);
        fillHeadline(next, now);
        LinearLayout chips = hrow();
        chips.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        boolean today = false;
        for (Alarms.Item it : list) if (it.on) {
            long at = Alarms.nextRegular(it, offset, now);
            if (at > 0 && Alarms.offAllowed(view, at, now)) today = true;
        }
        if (today) chips.addView(action(Tx.t("AL_OFF_TODAY"), false, v -> allOff(Alarms.dayKey(System.currentTimeMillis() + offset, 1))), side());
        chips.addView(action(Tx.t("AQ_OFF_ALL"), false, v -> pickDays(Tx.t("AQ_OFF_ALL"), true, this::allOff)), side());
        LinearLayout.LayoutParams cl = ui.fill();
        cl.topMargin = ui.px(4);
        offBar.addView(chips, cl);
    }

    /** today's rings left out by hand and still ahead (a one-time alarm: switched off before today's time). Nothing is stored for it, so it
        empties as those times pass. Empty while all alarms are off: nothing rings then, and the bar above has 다시 켜기. */
    private List<Alarms.Fire> mutedToday(List<Alarms.Item> list, long now) {
        List<Alarms.Fire> out = new ArrayList<>();
        if (offUntil > now + offset) return out;
        for (Alarms.Item it : list) {
            long[] gone = it.days == 0 ? (it.on ? new long[0] : new long[] {it.at}) : (it.on && !paused(it, now) ? it.skips : new long[0]);
            for (long at : gone) if (at > now + offset && dayText(at, offset, now).equals(Tx.t("CK_TODAY"))) out.add(new Alarms.Fire(it, at));
        }
        Collections.sort(out, (a, b) -> Long.compare(a.at, b.at));
        return out;
    }

    private void drawShelf(List<Alarms.Item> list, long now) {
        shelf.removeAllViews();
        List<Alarms.Fire> muted = mutedToday(list, now);
        shelf.setVisibility(muted.isEmpty() ? GONE : VISIBLE);
        if (muted.isEmpty()) return;
        TextView title = ui.note(Tx.t("AQ_SHELF"), ui.t.ink2);
        if (Build.VERSION.SDK_INT >= 28) title.setAccessibilityHeading(true);
        shelf.addView(title);
        for (Alarms.Fire f : muted) {
            final String id = f.item.id;
            final long at = f.at;
            String words = f.item.label.isEmpty() ? clockOf(at) : clockOf(at) + " · " + f.item.label;
            LinearLayout r = hrow();
            r.addView(ui.note(words, ui.t.ink), ui.weight(1));
            TextView back = action(Tx.t("AL_OFF_BACK"), false, v -> {
                if (quietUndo != null) hideBar();   // its 되돌리기 is done by this; a deletion's bar stays
                unskip(id, at);
            });
            back.setContentDescription(Tx.t("AL_OFF_BACK") + " " + words);
            r.addView(back, side());
            shelf.addView(r);
        }
    }

    private void fillHeadline(Alarms.Fire next, long now) {
        if (headline == null) return;
        if (next == null) {
            headline.setText(Tx.t("AQ_HEAD_NONE"));
            headRest.setVisibility(GONE);
            return;
        }
        String head = Tx.t("AQ_HEAD", dayText(next.at, offset, now), clockOf(next.at));
        headline.setText(next.item.label.isEmpty() ? head : head + " · " + next.item.label);
        headRest.setText(timeLeft(next.at - (now + offset)));
        headRest.setVisibility(VISIBLE);
    }

    /** the first sleep-proof ring still ahead inside the off window (S5 keeps it): null when none */
    private Alarms.Fire guardStill(List<Alarms.Item> list, long now) {
        Alarms.Fire best = null;
        for (Alarms.Item it : list) {
            if (it.guard == 0 || !it.on || it.timer()) continue;
            long at = it.chk > 0 && it.snooze > now + offset ? it.snooze : Alarms.nextRegular(it, offset, now);   // a pending check's ring is left out by nextRegular
            if (at > now + offset && at < offUntil && (best == null || at < best.at)) best = new Alarms.Fire(it, at);
        }
        return best;
    }

    /** "모든 알람이 꺼져 있어요 · 1/4 (월) 07:30부터 울려요"; without a known ring, the day they come back on */
    private String offText(Alarms.Fire next, long now) {
        return next != null ? Tx.t("AQ_OFF_BAR", dayText(next.at, offset, now), clockOf(next.at))
                : Tx.t("AQ_OFF_BAR_DAY", dayText(offUntil, offset, now));
    }

    private Alarms.View viewOf(List<Alarms.Item> list) {
        Alarms.View v = new Alarms.View();
        v.items = list;
        v.offset = offset;
        v.off = offUntil;
        return v;
    }

    /* ------------------------------------------------------------ why the phone may not ring */

    /** bits: 1 notifications off, 2 no exact alarms, 4 no full screen (lock screen); 0 when no alarm rings on this phone */
    private int blocked() {
        if (blockedForTest >= 0) return blockedForTest;
        if (items == null) return 0;
        boolean rings = false;
        for (Alarms.Item it : items) if (it.phoneRings()) rings = true;
        if (!rings) return 0;
        Context c = getContext();
        int bits = 0;
        android.app.NotificationManager nm = c.getSystemService(android.app.NotificationManager.class);
        if (nm != null && !nm.areNotificationsEnabled()) bits |= 1;
        android.app.AlarmManager am = c.getSystemService(android.app.AlarmManager.class);
        if (Build.VERSION.SDK_INT >= 31 && am != null && !am.canScheduleExactAlarms()) bits |= 2;
        if (Build.VERSION.SDK_INT >= 34 && nm != null && !nm.canUseFullScreenIntent()) bits |= 4;
        if (nm != null) {
            for (String id : new String[] {AlarmRing.CHANNEL, AlarmRing.CHANNEL_LOUD}) {   // the full-screen ring needs HIGH; the fallback sound is the loud one
                android.app.NotificationChannel ch = nm.getNotificationChannel(id);
                android.app.NotificationChannelGroup g = ch == null || ch.getGroup() == null ? null : nm.getNotificationChannelGroup(ch.getGroup());
                if (ch != null && (ch.getImportance() < android.app.NotificationManager.IMPORTANCE_HIGH || (g != null && g.isBlocked())))
                    bits |= id.equals(AlarmRing.CHANNEL) ? 8 : 16;
            }
        }
        return bits;
    }

    private void drawWarnings() {
        warnBar.removeAllViews();
        int bits = blocked();
        warnBar.setVisibility(bits == 0 ? GONE : VISIBLE);
        if (bits == 0) return;
        String pkg = getContext().getPackageName();
        android.net.Uri uri = android.net.Uri.parse("package:" + pkg);
        if ((bits & 1) != 0) warning(Tx.t("AQ_WARN_NOTIF"), new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, pkg));
        if ((bits & 2) != 0) warning(Tx.t("AQ_WARN_EXACT"), new Intent(Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, uri));
        if ((bits & 4) != 0) warning(Tx.t("AQ_WARN_FULL"), new Intent(Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT, uri));
        if ((bits & 1) == 0 && (bits & 8) != 0) warning(Tx.t("AQ_WARN_NOTIF"), new Intent(Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, pkg).putExtra(Settings.EXTRA_CHANNEL_ID, AlarmRing.CHANNEL));
        else if ((bits & 1) == 0 && (bits & 16) != 0) warning(Tx.t("AQ_WARN_NOTIF"), new Intent(Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, pkg).putExtra(Settings.EXTRA_CHANNEL_ID, AlarmRing.CHANNEL_LOUD));
    }

    private void warning(String words, Intent setting) {
        LinearLayout r = hrow();
        r.setPadding(ui.px(20), ui.px(4), ui.px(16), ui.px(4));
        r.addView(ui.note(words, ui.t.bad), ui.weight(1));
        r.addView(action(Tx.t("AQ_WARN_FIX"), false, v -> listener.openSetting(setting)), side());
        warnBar.addView(r);
    }

    /* ------------------------------------------------------------ small parts of the top and the rows */

    private LinearLayout hrow() {
        LinearLayout r = new LinearLayout(getContext());
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        return r;
    }

    /** a chip 48 dp to touch, with a tick under the finger */
    private TextView action(String words, boolean filled, View.OnClickListener l) {
        TextView chip = ui.chip(words, filled, v -> {
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            l.onClick(v);
        });
        chip.setMinHeight(ui.px(48));
        chip.setMinWidth(ui.px(48));
        chip.setSingleLine(false);
        chip.setPadding(ui.px(14), ui.px(6), ui.px(14), ui.px(6));
        return chip;
    }

    private LinearLayout.LayoutParams side() {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.leftMargin = ui.px(8);
        return p;
    }

    /** everything the rows show of the list */
    private String signature() {
        StringBuilder s = new StringBuilder();
        long now = System.currentTimeMillis();
        s.append(offUntil).append('|').append(loadFailed).append('|').append(openId).append('|').append(deleting == null ? "" : deleting.id).append('|').append(adding)
                .append('|').append(blocked()).append('|').append(Alarms.dayKey(now, 0));
        for (String o : new java.util.TreeSet<>(offNew)) s.append('|').append(o);
        if (items == null) return s.append("|null").toString();
        for (Alarms.Fire f : mutedToday(items, now)) s.append("|m").append(f.item.id).append('@').append(f.at);   // its time passes: it leaves the shelf
        for (Alarms.Item it : items) {
            s.append('|').append(it.id).append(',').append(it.t).append(',').append(it.days).append(',').append(it.on).append(',').append(it.label)
                    .append(',').append(it.hard).append(',').append(it.live).append(',').append(it.pre).append(',').append(it.snz)
                    .append(',').append(it.hol).append(',').append(it.pause).append(',').append(paused(it, now))
                    .append(',').append(it.guard).append(',').append(it.chk)
                    .append(',').append(Alarms.nextRing(it, offset, now))
                    .append(',').append(it.tone == null ? "" : it.tone.key + "@" + it.tone.start + "@" + it.tone.end + "@" + it.tone.name);
            for (long f : it.fires) s.append(',').append(f);
            for (long k : it.skips) s.append(',').append('s').append(k);
        }
        return s.toString();
    }

    /* the time left counts down, and a ring that passes brings its row back (not while a name is being typed) */
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            postDelayed(this, TICK_MS);
            refresh();
        }
    };

    private void refresh() {
        if (items == null || (labelField != null && labelField.isFocused())) return;
        if (!signature().equals(drawn)) { render(); return; }
        if (offUntil == 0 && headline != null) {
            long now = System.currentTimeMillis();
            fillHeadline(Alarms.nextAlarm(viewOf(shownItems()), now), now);
        }
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        postDelayed(tick, TICK_MS);
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(tick);
        super.onDetachedFromWindow();
    }

    /* back from a settings screen: the warning goes once the setting is right */
    @Override public void onWindowFocusChanged(boolean has) {
        super.onWindowFocusChanged(has);
        if (has) refresh();
    }

    void loadFailed() {
        if (items != null) return;
        loadFailed = true;
        render();
    }

    /** a change was refused: why. The list is back to what the server holds (setItems follows). */
    void failed(String why) {
        problem.setText(why == null ? "" : why);
        problem.setVisibility(why == null || why.isEmpty() ? GONE : VISIBLE);
    }

    /** a new alarm was refused: no row is waited for any more, and the reason shows */
    void addFailed(String why) {
        newTime = "";
        failed(why);
    }

    @Override public void shown() {
        render();
    }

    @Override public boolean back() {
        if (openId.isEmpty()) return false;
        commitLabel();
        seenId = openId;
        closeEditor();
        render();
        return true;
    }

    @Override public void picked(int minuteOfDay) {
        int m = Math.max(0, Math.min(1439, minuteOfDay));
        String hhmm = String.format(java.util.Locale.ROOT, "%02d:%02d", m / 60, m % 60);
        if (pickingNew) {
            pickingNew = false;
            closeEditor();
            newTime = hhmm;
            listener.addAlarm(hhmm);
            return;
        }
        Alarms.Item it = find(openId);
        if (it != null) patch(it, kv("t", hhmm));
    }

    @Override public void flush() {
        commitLabel();
        flushDelete();
    }

    /* ------------------------------------------------------------ the user's actions */

    private Alarms.Item find(String id) {
        if (items != null) for (Alarms.Item it : items) if (it.id.equals(id)) return it;
        return null;
    }

    private static boolean has(List<Alarms.Item> list, String id) {
        for (Alarms.Item it : list) if (it.id.equals(id)) return true;
        return false;
    }

    private static JSONObject kv(String k, Object v) {
        try { return new JSONObject().put(k, v); } catch (org.json.JSONException e) { return new JSONObject(); }
    }

    private void patch(Alarms.Item it, JSONObject p) {
        try {
            // a new time or new days for an alarm that is off are meant to ring (the web page does the same)
            if (!it.on && (p.has("t") || p.has("days")) && !p.has("on")) p.put("on", 1);
        } catch (org.json.JSONException ignored) { /* plain values */ }
        gated(it, p, mission -> listener.patch(it.copy(), p, mission));
    }

    /** S4: a change that holds a sleep-proof alarm while it is locked (on off, skipped or paused ring, time, days, device, hard, hol, guard off) */
    static boolean holds(JSONObject p) {
        if (p.optInt("on", 1) == 0 || p.optInt("skipNext", 0) == 1) return true;
        if (!p.optString("pauseTo", "").isEmpty()) return true;
        if (p.has("t") || p.has("days") || p.has("at") || p.has("dev") || p.has("hard") || p.has("hol")) return true;
        return p.has("guard") && p.optInt("guard", 1) == 0;
    }

    /** a change of a sleep-proof alarm that is locked asks its sums first; `send` gets mission 1 then, 0 otherwise */
    private void gated(Alarms.Item it, JSONObject p, IntConsumer send) {
        if (it == null || it.guard == 0 || !holds(p) || !Alarms.guardLocked(it, System.currentTimeMillis() + offset)) {
            send.accept(0);
            return;
        }
        sumsThen(true, () -> send.accept(1));
    }

    /** the sums of a ring or a change: a sleep-proof one asks GUARD_SUMS and waits 3 s after a wrong number; `done` runs when they are solved */
    private void sumsThen(boolean guard, Runnable done) {
        final Context c = getContext();
        final android.app.Dialog d = new android.app.Dialog(c, android.R.style.Theme_Material_Dialog_NoActionBar_MinWidth);
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(ui.px(20), ui.px(20), ui.px(20), ui.px(20));
        box.setBackground(ui.round(0xff0b0c0f, 20));
        box.addView(new AlarmMission(new java.util.Random(), guard ? AlarmMission.GUARD_SUMS : AlarmMission.SUMS, guard).view(c, () -> {
            d.dismiss();
            done.run();
        }));
        d.setContentView(box);
        d.show();
    }

    private void toggleOpen(Alarms.Item it) {
        commitLabel();
        if (openId.equals(it.id)) { seenId = it.id; closeEditor(); }
        else { closeEditor(); openId = revealId = it.id; }
        render();
    }

    private void closeEditor() {
        revealId = "";
        openId = "";
        labelField = null;
        labelId = "";
        labelSent = "";
    }

    /** the name typed in the open alarm goes out when it is done (the keyboard's key, another touch, closing the row) */
    private void commitLabel() {
        if (labelField == null || labelId.isEmpty()) return;
        String text = labelField.getText().toString().trim();
        Alarms.Item it = find(labelId);
        if (it == null || text.equals(labelSent)) return;
        labelSent = text;
        patch(it, kv("label", text));
    }

    private void delete(Alarms.Item it) {
        commitLabel();
        closeEditor();
        if (it.guard != 0 && Alarms.guardLocked(it, System.currentTimeMillis() + offset)) {   // a locked sleep-proof alarm: its sums first
            sumsThen(true, () -> deleteNow(it, 1));
            return;
        }
        deleteNow(it, 0);
    }

    private void deleteNow(Alarms.Item it, int mission) {
        flushDelete();
        hideBar();
        deleting = it.copy();
        deletingMission = mission;
        showBar(Tx.t("CK_DELETED"), Tx.t("NT_UNDO"), UNDO_MS);
        render();
    }

    private final Runnable undoEnd = () -> { flushDelete(); hideBar(); };

    private void showBar(String words, String button, int ms) {
        removeCallbacks(undoEnd);
        undoText.setText(words);
        undoButton.setText(button);
        undoBar.setVisibility(VISIBLE);
        postDelayed(undoEnd, ms);
    }

    private void hideBar() {
        removeCallbacks(undoEnd);
        quietUndo = null;
        undoBar.setVisibility(GONE);
    }

    /** the deletion that waits for its undo goes now */
    private void flushDelete() {
        if (deleting == null) return;
        Alarms.Item it = deleting;
        deleting = null;
        hideBar();
        listener.delete(it, deletingMission);
    }

    private void undo() {
        Runnable back = quietUndo;
        deleting = null;
        hideBar();
        if (back != null) back.run();
        render();
    }

    /* ------------------------------------------------------------ turning off for a while (docs/ALARM_QUIET.md) */

    /** one quiet change: false (with the reason shown) when the list as it is cannot take it */
    private boolean quiet(String fn, JSONObject arg, String stale) {
        failed("");
        if (arg != null && pendingMission > 0) {   // the sums of a locked sleep-proof alarm were solved for this change
            try { arg.put("mission", pendingMission); } catch (org.json.JSONException ignored) { /* plain values */ }
        }
        if (arg != null && listener.quiet(fn, arg)) return true;
        failed(Tx.t(stale));
        return false;
    }

    /** the bar after a quiet change: what was done, and 되돌리기 */
    private void offered(String words, Runnable back) { offered(words, Tx.t("AL_UNDO"), back); }

    private void offered(String words, String label, Runnable back) {
        flushDelete();
        hideBar();
        quietUndo = back;
        showBar(words, label, QUIET_UNDO_MS);
    }

    /** the alarm as the phone holds it after a quiet change (the row may be drawn a moment later) */
    private Alarms.Item kept(String id) {
        Alarms.View v = Alarms.cached(getContext());
        return v == null ? null : v.find(id);
    }

    /** the mission of the quiet change being sent now (1 after the sums of a locked sleep-proof alarm), 0 otherwise */
    private int pendingMission;

    /** a locked sleep-proof alarm: a change that holds it (S4) asks its sums first, then runs with mission 1 */
    private boolean sumsFirst(Alarms.Item it, Runnable act) {
        if (pendingMission > 0 || it.guard == 0 || !Alarms.guardLocked(it, System.currentTimeMillis() + offset)) return false;
        sumsThen(true, () -> {
            pendingMission = 1;
            try { act.run(); } finally { pendingMission = 0; }
        });
        return true;
    }

    /** 오늘만 끄기: the next ring of a repeating alarm is left out; a one-time alarm is switched off */
    private void skipNext(Alarms.Item it, long at) {
        if (at > 0 && sumsFirst(it, () -> skipNow(it, at))) return;
        skipNow(it, at);
    }

    private void skipNow(Alarms.Item it, long at) {
        long now = System.currentTimeMillis();
        if (at == 0) { quiet("alarmSet", null, "AL_SKIP_STALE"); return; }
        final String id = it.id;
        final boolean once = it.days == 0;
        try {
            if (!quiet("alarmSet", Alarms.skipArg(id, at), "AL_SKIP_STALE")) return;
        } catch (org.json.JSONException e) { return; }
        Alarms.Item after = kept(id);   // the kept view holds the ring left out now
        long next = once || after == null ? 0 : Alarms.nextRegular(after, offset, now);
        String words = once ? Tx.t("AL_SKIPPED_ONCE")
                : next == 0 ? Tx.t("AL_SKIPPED", timeText(getContext(), it.t))
                : Tx.t("AQ_SKIP_BAR", timeText(getContext(), it.t), dayText(next, offset, now), clockOf(next));
        offered(words, () -> unskip(id, at));
    }

    /** 되돌리기 of the ring at `at` that was left out */
    private void unskip(String id, long at) {
        try { quiet("alarmSet", Alarms.unskipArg(id, at), "AL_CHANGE_STALE"); } catch (org.json.JSONException ignored) { /* plain values */ }
    }

    /** 기간 정해 끄기 (`to` = the first day it rings again) or 다시 켜기 ("") of one repeating alarm */
    private void pause(Alarms.Item it, String to) {
        if (!to.isEmpty() && sumsFirst(it, () -> pause(it, to))) return;
        pauseNow(it, to);
    }

    private void pauseNow(Alarms.Item it, String to) {
        final String id = it.id;
        final long now = System.currentTimeMillis();
        final String was = it.pause > now + offset ? Alarms.dayKey(it.pause, 0) : "";
        try {
            if (!quiet("alarmSet", Alarms.pauseArg(id, to), "AL_CHANGE_STALE")) return;
        } catch (org.json.JSONException e) { return; }
        Alarms.Item after = kept(id);
        long next = after == null ? 0 : Alarms.nextRing(after, offset, now);
        Runnable back = () -> {
            try { quiet("alarmSet", Alarms.pauseArg(id, was), "AL_CHANGE_STALE"); } catch (org.json.JSONException ignored) { /* plain values */ }
        };
        if (to.isEmpty()) {
            if (!was.isEmpty() && next > 0) offered(Tx.t("AQ_NEXT_IS", dayText(next, offset, now), clockOf(next)), back);
            return;
        }
        String words = next > 0 ? Tx.t("AQ_PAUSE_BAR", dayText(next, offset, now), clockOf(next))
                : Tx.t("AQ_PAUSED", dayText(Alarms.dayStart(to), offset, now));
        offered(words, back);
    }

    /** 모든 알람 끄기 until the day `to` (the first day they ring again), "" = back on */
    private void allOff(String to) {
        final long now = System.currentTimeMillis();
        final String was = offUntil > now + offset ? Alarms.dayKey(offUntil, 0) : "";
        try {
            if (!quiet("alarmOff", Alarms.offArg(to), "AL_CHANGE_STALE")) return;
        } catch (org.json.JSONException e) { return; }
        if (to.isEmpty()) { offNew.clear(); if (quietUndo != null) hideBar(); return; }   // a deletion's bar stays
        Alarms.View v = Alarms.cached(getContext());
        Alarms.Fire next = v == null ? null : Alarms.nextAlarm(v, now);
        String words = next != null ? Tx.t("AQ_OFF_BAR", dayText(next.at, offset, now), clockOf(next.at))
                : Tx.t("AQ_OFF_BAR_DAY", dayText(Alarms.dayStart(to), offset, now));
        offered(words, () -> {
            try { quiet("alarmOff", Alarms.offArg(was), "AL_CHANGE_STALE"); } catch (org.json.JSONException ignored) { /* plain values */ }
        });
    }

    /** how long: (오늘,) 내일까지, 3일, 1주 or a picked date; `then` gets the first day it rings again */
    private void pickDays(String title, boolean withToday, java.util.function.Consumer<String> then) {
        List<String> words = new ArrayList<>();
        List<Integer> plus = new ArrayList<>();
        if (withToday) { words.add(Tx.t("AL_OFF_TODAY")); plus.add(1); }
        words.add(Tx.t("AQ_D_TOMORROW")); plus.add(2);
        words.add(Tx.t("AQ_D_3")); plus.add(3);
        words.add(Tx.t("AQ_D_7")); plus.add(7);
        words.add(Tx.t("AQ_D_PICK")); plus.add(0);
        new AlertDialog.Builder(getContext()).setTitle(title).setItems(words.toArray(new String[0]), (d, k) -> {
            if (plus.get(k) > 0) then.accept(Alarms.dayKey(System.currentTimeMillis() + offset, plus.get(k)));
            else pickDate(then);
        }).show();
    }

    private void pickDate(java.util.function.Consumer<String> then) {
        Calendar first = Calendar.getInstance();
        first.add(Calendar.DAY_OF_MONTH, 1);
        DatePickerDialog d = new DatePickerDialog(getContext(), (p, y, m, day) ->
                then.accept(String.format(java.util.Locale.ROOT, "%04d-%02d-%02d", y, m + 1, day)),
                first.get(Calendar.YEAR), first.get(Calendar.MONTH), first.get(Calendar.DAY_OF_MONTH));
        Calendar last = Calendar.getInstance();
        last.add(Calendar.DAY_OF_MONTH, MAX_DAYS);
        d.getDatePicker().setMinDate(first.getTimeInMillis());
        d.getDatePicker().setMaxDate(last.getTimeInMillis());
        d.setTitle(Tx.t("AQ_D_PICK_HINT"));
        d.show();
    }

    /** the nearest ring left out that is still ahead (0 = none) */
    private long leftOutAt(Alarms.Item it, long now) {
        for (long k : it.skips) if (k > now + offset) return k;
        return 0;
    }

    /** the switch of one alarm as a quiet change (works offline); switched on while all alarms are off, it says so */
    private void setOn(Alarms.Item it, boolean on) {
        if (!on && sumsFirst(it, () -> setOnNow(it, false))) return;   // a locked sleep-proof alarm: switching it off asks its sums (S4)
        setOnNow(it, on);
    }

    private void setOnNow(Alarms.Item it, boolean on) {
        boolean done = false;
        try { done = quiet("alarmSet", Alarms.onArg(it.id, on), "AL_CHANGE_STALE"); } catch (org.json.JSONException ignored) { /* plain values */ }
        if (done && on) noticeAllOff(it.id);
    }

    /** decision 6: an alarm switched on or saved while all alarms are off says so: the bar with 다시 켜기, and a line on its row */
    void noticeAllOff(String id) {
        long now = System.currentTimeMillis();
        if (offUntil <= now + offset) return;
        if (!id.isEmpty()) offNew.add(id);
        Alarms.View v = Alarms.cached(getContext());
        offered(offText(v == null ? null : Alarms.nextAlarm(v, now), now), Tx.t("AL_OFF_BACK"), () -> allOff(""));
    }

    /** the switch of a row: a repeating alarm that is on asks how long, a paused one comes back, the rest just switch */
    private void switched(Alarms.Item it) {
        seenId = it.id;
        if (paused(it, System.currentTimeMillis())) { pause(it, ""); return; }
        if (!it.on || it.days == 0) { setOn(it, !it.on); return; }
        List<String> words = new ArrayList<>();
        List<Runnable> acts = new ArrayList<>();
        long now = System.currentTimeMillis(), at = Alarms.nextRegular(it, offset, now);
        if (at > 0 && offUntil == 0) { words.add(justLabel(at, offset, now)); acts.add(() -> skipNext(it, at)); }
        words.add(Tx.t("AQ_ASK_DAYS")); acts.add(() -> pickDays(Tx.t("AQ_ASK_DAYS"), false, to -> pause(it, to)));
        words.add(Tx.t("AQ_ASK_ALWAYS")); acts.add(() -> setOn(it, false));
        new AlertDialog.Builder(getContext()).setTitle(Tx.t("AQ_ASK"))
                .setItems(words.toArray(new String[0]), (d, k) -> acts.get(k).run()).show();
    }

    /** a long press (or the menu key) on a row: every choice it has, 복사 and 삭제 */
    private void menu(Alarms.Item it) {
        commitLabel();
        List<String> words = new ArrayList<>();
        List<Runnable> acts = new ArrayList<>();
        long now = System.currentTimeMillis(), at = Alarms.nextRegular(it, offset, now);
        boolean repeats = it.days != 0, paused = paused(it, now);
        long nearest = leftOutAt(it, now);
        if (it.on && repeats && !paused && offUntil == 0 && at > 0) { words.add(justLabel(at, offset, now)); acts.add(() -> skipNext(it, at)); }
        if (nearest > 0) { words.add(Tx.t("AL_UNDO") + " (" + dayText(nearest, offset, now) + " " + clockOf(nearest) + ")"); acts.add(() -> unskip(it.id, nearest)); }
        if (it.on && repeats) { words.add(Tx.t("AQ_ASK_DAYS")); acts.add(() -> pickDays(Tx.t("AQ_ASK_DAYS"), false, to -> pause(it, to))); }
        if (paused) { words.add(Tx.t("AL_OFF_BACK")); acts.add(() -> pause(it, "")); }
        if (it.on && repeats) { words.add(Tx.t("AQ_ASK_ALWAYS")); acts.add(() -> setOn(it, false)); }
        else if (it.on && at > 0) { words.add(Tx.t("CK_UNSTOPPED_STOP")); acts.add(() -> skipNext(it, at)); }   // one-time: 끄기 leaves its ring out, 되돌리기 takes it back
        else if (it.on) { words.add(Tx.t("CK_UNSTOPPED_STOP")); acts.add(() -> setOn(it, false)); }
        else { words.add(Tx.t("AL_OFF_BACK")); acts.add(() -> setOn(it, true)); }
        words.add(Tx.t("AQ_COPY")); acts.add(() -> listener.copyAlarm(it.copy()));
        words.add(Tx.t("NT_DELETE")); acts.add(() -> delete(it));
        String title = timeText(getContext(), it.t) + (it.label.isEmpty() ? "" : " " + it.label);
        new AlertDialog.Builder(getContext()).setTitle(title).setItems(words.toArray(new String[0]), (d, k) -> acts.get(k).run()).show();
    }

    /** 기간 정해 끄기 holds this alarm back now */
    private boolean paused(Alarms.Item it, long now) {
        return it.on && it.days != 0 && it.pause > now + offset;
    }

    private void hideKeyboard() {
        InputMethodManager imm = getContext().getSystemService(InputMethodManager.class);
        if (imm != null) imm.hideSoftInputFromWindow(getWindowToken(), 0);
    }

    /* ------------------------------------------------------------ drawing */

    private void render() {
        if (rendering) { again = true; return; }   // a name committed as its field goes (the draw below drops the focus) draws again after
        rendering = true;
        try { draw(); } finally { rendering = false; }
        if (again) { again = false; render(); }
        drawn = signature();
    }

    private void draw() {
        if (add != null) add.setText(Tx.t(openId.isEmpty() ? "CK_ADD" : "NT_SAVE"));
        drawWarnings();
        drawOffBar(shownItems(), System.currentTimeMillis());
        drawShelf(shownItems(), System.currentTimeMillis());
        rows.removeAllViews();
        if (items == null) {
            rows.addView(loadFailed ? ui.retry(Tx.t("CK_LOAD_FAIL"), () -> { loadFailed = false; render(); listener.reload(); })
                    : ui.message(Tx.t("CK_LOADING"), null));
            sheet.setCount(this, "");
            return;
        }
        List<Alarms.Item> list = shownItems();
        final long off = offset, now = System.currentTimeMillis();
        // the ones that ring soonest first, the ones that are off last by their time
        Collections.sort(list, (a, b) -> {
            long x = Alarms.nextRing(a, off, now), y = Alarms.nextRing(b, off, now);
            if (x == 0 && y == 0) return a.t.compareTo(b.t);
            if (x == 0) return 1;
            if (y == 0) return -1;
            return Long.compare(x, y);
        });
        int on = 0, shown = 0;
        for (String text : adding) {
            rows.addView(waitingRow(text));
            shown++;
        }
        for (Alarms.Item it : list) {
            if (it.on) on++;
            if (shown > 0) {
                View rule = ui.rule();
                LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, ui.px(1)));
                rl.leftMargin = ui.px(20);
                rl.rightMargin = ui.px(16);
                rows.addView(rule, rl);
            }
            View box = row(it, off, now);
            rows.addView(box);
            if (it.id.equals(openId)) {
                if (openWas.equals(openId) && openAt != shown) revealId = openId;
                openWas = openId;
                openAt = shown;
            }
            if (it.id.equals(seenId)) { seenId = ""; reveal(box); flash(box); }
            else if (it.id.equals(revealId)) reveal(box);
            shown++;
        }
        if (shown == 0) rows.addView(ui.empty("empty_alarms", Tx.t("CK_EMPTY"), Tx.t("CK_EMPTY_HINT")));
        sheet.setCount(this, on == 0 ? (shown == 0 ? "" : Tx.t("CK_ALL_OFF")) : Tx.t("CK_ON_COUNT", on));
    }

    /** the list without the one whose deletion waits */
    private List<Alarms.Item> shownItems() {
        List<Alarms.Item> list = new ArrayList<>();
        if (items != null) for (Alarms.Item it : items) if (deleting == null || !deleting.id.equals(it.id)) list.add(it);
        return list;
    }

    /** once the opened row is laid out: the least scroll that shows it whole, or its top when it is taller than the list */
    private void reveal(View box) {
        box.addOnLayoutChangeListener(new OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                v.removeOnLayoutChangeListener(this);
                revealId = "";   // only now: a row drawn again before its layout is revealed too
                int y = scroll.getScrollY(), above = rows.getTop();   // the warnings and the top bar, in the same scroll
                if (above + b - y > scroll.getHeight()) y = above + b - scroll.getHeight();
                if (above + t < y) y = above + t;
                scroll.scrollTo(0, y);   // during this layout pass: the ScrollView keeps it
            }
        });
    }

    /** one flash of the accent: where the row went */
    private void flash(View box) {
        android.graphics.drawable.ColorDrawable d = new android.graphics.drawable.ColorDrawable(ui.t.accSoft);
        box.setBackground(d);
        android.animation.ObjectAnimator a = android.animation.ObjectAnimator.ofInt(d, "alpha", 255, 0);
        a.setStartDelay(300);
        a.setDuration(1100);
        a.start();
    }

    private View waitingRow(String text) {
        LinearLayout r = new LinearLayout(getContext());
        r.setOrientation(LinearLayout.VERTICAL);
        r.setPadding(ui.px(20), ui.px(13), ui.px(16), ui.px(12));
        TextView a = ui.text(text, 15, ui.t.ink, false);
        r.addView(a);
        TextView b = ui.text(Tx.t("CK_SAVING"), 12, ui.t.ink3, false);
        b.setPadding(0, ui.px(4), 0, 0);
        r.addView(b);
        return r;
    }

    private View row(Alarms.Item it, long off, long now) {
        Context c = getContext();
        PetBubble.Theme t = ui.t;
        boolean open = it.id.equals(openId);
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(ui.px(20), ui.px(10), ui.px(16), ui.px(10));
        r.setMinimumHeight(ui.px(64));
        r.setBackground(ui.ripple(open ? t.accSoft : 0, 0));
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        LinearLayout top = new LinearLayout(c);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.BOTTOM);
        TextView time = ui.text(timeText(c, it.t), 26, it.on ? t.ink : t.ink3, true);
        top.addView(time);
        if (!it.label.isEmpty()) {
            TextView lb = ui.text(it.label, 15, it.on ? t.ink2 : t.ink3, false);
            lb.setPadding(ui.px(10), 0, 0, ui.px(3));
            top.addView(lb, ui.weight(1));
        }
        body.addView(top);
        boolean paused = paused(it, now);
        TextView sub = ui.text(sub(it, off, now), 12.5f, it.on && !paused ? t.acc : t.ink3, false);
        sub.setSingleLine(false);
        sub.setMaxLines(2);
        sub.setPadding(0, ui.px(3), 0, 0);
        body.addView(sub);
        // under the row, at its whole width: beside the row's buttons a struck time and 되돌리기 do not fit one line
        LinearLayout out = new LinearLayout(c);
        out.setOrientation(LinearLayout.VERTICAL);
        out.setPadding(ui.px(20), 0, ui.px(16), ui.px(6));
        if (open) out.setBackgroundColor(t.accSoft);
        if (it.on && it.days != 0) {   // every ring left out and still ahead, struck through, nearest first; 되돌리기 until its time passes
            for (long gone : it.skips) {
                if (gone <= now + off) continue;
                String goneText = dayText(gone, off, now) + " " + clockOf(gone);
                android.text.SpannableString words = new android.text.SpannableString(goneText);
                words.setSpan(new android.text.style.StrikethroughSpan(), 0, goneText.length(), android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                TextView info = ui.note("", t.ink2);
                info.setText(words);
                info.setContentDescription(Tx.t("AL_NEXT_OFF") + ". " + goneText);
                LinearLayout line = hrow();   // 되돌리기 right after the time; a long time wraps, the button keeps its size
                line.addView(info, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
                line.addView(action(Tx.t("AL_UNDO"), false, v -> unskip(it.id, gone)), side());
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
                if (out.getChildCount() > 0) lp.topMargin = ui.px(4);
                out.addView(line, lp);
            }
        }
        if (offNew.contains(it.id) && offUntil > now + off) {   // decision 6: switched on or saved while all alarms are off
            long mine = Alarms.nextRegular(it, off, now);   // this alarm's own next ring, not the account's first
            // no 다시 켜기 here: on a row it reads as "only this one", but it turns every alarm on (the bar above has it)
            TextView quietLine = ui.note(offText(mine > 0 ? new Alarms.Fire(it, mine) : null, now), t.ink2);
            quietLine.setPadding(0, ui.px(4), 0, ui.px(4));
            body.addView(quietLine);
        }
        if (paused) {
            long next = Alarms.nextRing(it, off, now);
            String from = next > 0 ? dayText(next, off, now) + " " + clockOf(next) : dayText(it.pause, off, now);
            body.addView(stated(ui.note(Tx.t("AQ_PAUSED", from), t.ink2), Tx.t("AL_OFF_BACK"), v -> pause(it, "")));
        }
        if (it.forgotten(now + off)) {   // a hard alarm that rang over a day ago and was never turned off: this phone no longer rings it
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            bp.topMargin = ui.px(8);
            TextView stop = ui.chip(Tx.t("CK_UNSTOPPED_STOP"), true, v -> stopForgotten(it));
            stop.setMinHeight(ui.px(44));   // grows with the text (a longer word or a bigger size) instead of being cut in a 96 dp box
            stop.setMinWidth(ui.px(96));
            stop.setSingleLine(false);
            stop.setPadding(ui.px(14), ui.px(6), ui.px(14), ui.px(6));
            body.addView(stop, bp);
        }
        r.addView(body, ui.weight(1));
        long at = it.on && it.days != 0 && !paused && offUntil == 0 ? Alarms.nextRegular(it, off, now) : 0;
        if (at > 0) {   // one touch: just the next ring
            TextView just = action(justLabel(at, off, now), false, v -> { seenId = it.id; skipNext(it, at); });
            just.setContentDescription(just.getText() + " " + timeText(c, it.t) + " " + it.label);
            just.setMaxWidth(ui.px(112));
            LinearLayout.LayoutParams jp = side();
            jp.rightMargin = ui.px(8);
            r.addView(just, jp);
        }
        ClockUi.Toggle sw = toggle(it.on && !paused, Tx.t("B_ALARM") + " " + timeText(c, it.t));
        sw.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            switched(it);
        });
        r.addView(sw, new LinearLayout.LayoutParams(ui.px(50), ui.px(48)));   // drawn 30 high, touched 48
        r.setOnClickListener(v -> toggleOpen(it));
        r.setOnLongClickListener(v -> { menu(it); return true; });
        r.setOnKeyListener((v, key, ev) -> {
            if (key != android.view.KeyEvent.KEYCODE_MENU || ev.getAction() != android.view.KeyEvent.ACTION_UP) return false;
            menu(it);
            return true;
        });
        r.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.addAction(new AccessibilityNodeInfo.AccessibilityAction(AccessibilityNodeInfo.ACTION_LONG_CLICK, Tx.t("AQ_MENU")));
            }
        });
        box.addView(r);
        if (out.getChildCount() > 0) {
            r.setPadding(ui.px(20), ui.px(10), ui.px(16), ui.px(2));
            box.addView(out);
        }
        if (open) box.addView(editor(it));
        return box;
    }

    /** a line about a quiet alarm with its button under it */
    private View stated(TextView line, String button, View.OnClickListener l) {
        LinearLayout box = new LinearLayout(getContext());
        box.setOrientation(LinearLayout.VERTICAL);
        line.setPadding(0, ui.px(4), 0, ui.px(4));
        box.addView(line);
        box.addView(action(button, false, l), new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        return box;
    }

    /** the switch, read out as a switch with its state */
    private ClockUi.Toggle toggle(boolean on, String words) {
        ClockUi.Toggle sw = ui.new Toggle(getContext(), on);
        sw.setContentDescription(words);
        sw.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setClassName("android.widget.Switch");
                info.setCheckable(true);
                info.setChecked(on);
            }
        });
        return sw;
    }

    /** 끄기 of an alarm left ringing for over a day: the stop of that fire (a hard 2 alarm asks its three sums first, as its ring does) */
    private void stopForgotten(Alarms.Item it) {
        final Context c = getContext();
        final String id = it.id;
        final long live = it.live;
        if (it.hard != 2) {
            Alarms.complete(c, id, live, "stop");
            return;
        }
        sumsThen(it.guard != 0, () -> Alarms.complete(c, id, live, "stop", 1, 0));   // a sleep-proof alarm asks its GUARD_SUMS, a hard 2 its three
    }

    /* the open alarm: its settings in place */
    private View editor(Alarms.Item it) {
        Context c = getContext();
        PetBubble.Theme t = ui.t;
        LinearLayout e = new LinearLayout(c);
        e.setOrientation(LinearLayout.VERTICAL);
        e.setPadding(ui.px(20), ui.px(2), ui.px(16), ui.px(12));
        e.setBackground(ui.round(t.accSoft, 0));

        // the time: the system's picker
        TextView pick = ui.chip(Tx.t("CK_SET_TIME", timeText(c, it.t)), true, v -> {
            commitLabel();
            int h = 7, m = 0;
            try { h = Integer.parseInt(it.t.substring(0, 2)); m = Integer.parseInt(it.t.substring(3, 5)); } catch (RuntimeException ignored) { /* the default */ }
            pickingNew = false;
            listener.pickTime(h * 60 + m);
        });
        pick.setPadding(ui.px(16), ui.px(6), ui.px(16), ui.px(6));
        pick.setMinHeight(ui.px(48));
        pick.setSingleLine(false);
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        pl.topMargin = ui.px(4);
        e.addView(pick, pl);

        // the days: 매일 / 평일 / 주말 in one touch, or one by one (none chosen: once)
        e.addView(ui.caption(Tx.t("CK_REPEAT")));
        int preset = indexOf(PRESETS, it.days);
        LinearLayout presets = ui.chipRow(new String[]{Tx.t("CK_EVERY_DAY"), Tx.t("CK_WEEKDAYS"), Tx.t("CK_WEEKENDS")}, preset,
                k -> patch(it, kv("days", it.days == PRESETS[k] ? 0 : PRESETS[k])));
        for (int i = 0; i < presets.getChildCount(); i++) presets.getChildAt(i).setSelected(i == preset);
        LinearLayout.LayoutParams prl = ui.fill();
        prl.bottomMargin = ui.px(5);
        e.addView(presets, prl);
        String[] names = Tx.t("CK_DAYS").split(",");
        String[] longNames = Tx.t("AQ_WEEKDAYS").split(",");
        LinearLayout days = new LinearLayout(c);
        days.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < 7; i++) {
            final int bit = i;
            boolean on = (it.days >> i & 1) != 0;
            TextView ch = ui.fit(ui.chip(i < names.length ? names[i] : "", on, v -> patch(it, kv("days", it.days ^ (1 << bit)))), 13);
            ch.setContentDescription(i < longNames.length ? longNames[i] : "");
            ch.setSelected(on);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ui.px(48), 1);
            lp.rightMargin = i < 6 ? ui.px(4) : 0;
            days.addView(ch, lp);
        }
        e.addView(days);
        if (it.days != 0) {   // holidays matter only for a repeat
            LinearLayout hol = hrow();
            hol.setMinimumHeight(ui.px(48));
            TextView words = ui.text(Tx.t("AQ_HOL"), 14, t.ink, false);
            words.setSingleLine(false);
            hol.addView(words, ui.weight(1));
            ClockUi.Toggle sw = toggle(it.hol != 0, Tx.t("AQ_HOL"));
            View.OnClickListener flip = v -> patch(it, kv("hol", it.hol != 0 ? 0 : 1));
            sw.setOnClickListener(flip);
            hol.setOnClickListener(flip);
            hol.setFocusable(false);
            hol.addView(sw, new LinearLayout.LayoutParams(ui.px(50), ui.px(48)));
            LinearLayout.LayoutParams hp = ui.fill();
            hp.topMargin = ui.px(6);
            e.addView(hol, hp);
        }

        // the name
        e.addView(ui.caption(Tx.t("CK_NAME")));
        if (labelField == null || !labelId.equals(it.id)) {
            labelField = nameField(it);
            labelId = it.id;
            labelSent = it.label;
        }
        if (labelField.getParent() instanceof android.view.ViewGroup) ((android.view.ViewGroup) labelField.getParent()).removeView(labelField);
        e.addView(labelField, ui.fill());

        // sleep-proof: the switch, and the lock said where it holds
        LinearLayout gd = hrow();
        gd.setMinimumHeight(ui.px(48));
        TextView gw = ui.text(Tx.t("AL_GUARD"), 14, t.ink, false);
        gw.setSingleLine(false);
        gd.addView(gw, ui.weight(1));
        ClockUi.Toggle gsw = toggle(it.guard != 0, Tx.t("AL_GUARD"));
        View.OnClickListener gflip = v -> patch(it, kv("guard", it.guard != 0 ? 0 : 1));
        gsw.setOnClickListener(gflip);
        gd.setOnClickListener(gflip);
        gd.setFocusable(false);
        gd.addView(gsw, new LinearLayout.LayoutParams(ui.px(50), ui.px(48)));
        e.addView(gd, ui.fill());
        boolean locked = it.guard != 0 && Alarms.guardLocked(it, System.currentTimeMillis() + offset);
        TextView gh = ui.note(locked ? Tx.t("AL_GUARD_LOCKED") : Tx.t("AL_GUARD_HINT"), t.ink2);   // shown with the switch off too: that is when it is read
        gh.setPadding(ui.px(2), ui.px(6), 0, 0);
        e.addView(gh);

        // how it rings
        e.addView(ui.caption(Tx.t("CK_HARD")));
        e.addView(ui.chipRow(new String[]{Tx.t("CK_HARD0"), Tx.t("CK_HARD1"), Tx.t("CK_HARD2")}, it.hard,
                k -> patch(it, kv("hard", k))), ui.fill());
        if (it.hard > 0) {
            TextView hint = ui.note(it.hard == 1 ? Tx.t("CK_HARD1_HINT") : Tx.t("CK_HARD2_HINT"), t.ink2);
            hint.setPadding(ui.px(2), ui.px(6), 0, 0);
            e.addView(hint);
        }

        // custom alarm sound
        e.addView(ui.caption(Tx.t("CK_TONE")));
        TextView sound = ui.chip(it.tone == null ? Tx.t("CK_TONE_DEFAULT") : it.tone.name, true, v -> listener.editTone(it));
        e.addView(sound, ui.fill());

        // the notice before it
        e.addView(ui.caption(Tx.t("CK_PRE")));
        String[] pre = new String[PRE.length];
        int preAt = 0;
        for (int i = 0; i < PRE.length; i++) {
            pre[i] = PRE[i] == 0 ? Tx.t("CK_OFF") : PRE[i] == 60 ? Tx.t("CK_HOUR", 1) : PRE[i] == 120 ? Tx.t("AQ_PRE_2H") : Tx.t("CK_MIN", PRE[i]);
            if (PRE[i] == it.pre) preAt = i;
        }
        e.addView(ui.chipRow(pre, indexOf(PRE, it.pre) < 0 ? -1 : preAt, k -> patch(it, kv("pre", PRE[k]))), ui.fill());

        // 다시 알림 (none for a sleep-proof alarm: S2)
        if (it.guard == 0) {
            e.addView(ui.caption(Tx.t("CK_SNOOZE")));
            String[] snz = new String[SNZ.length];
            for (int i = 0; i < SNZ.length; i++) snz[i] = Tx.t("CK_MIN", SNZ[i]);
            e.addView(ui.chipRow(snz, indexOf(SNZ, it.snz), k -> patch(it, kv("snz", SNZ[k]))), ui.fill());
        }

        LinearLayout foot = new LinearLayout(c);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        foot.setGravity(Gravity.CENTER_VERTICAL);
        TextView del = ui.text(Tx.t("NT_DELETE"), 14, t.bad, true);
        del.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        del.setBackground(ui.ripple(0, 14));
        del.setMinHeight(ui.px(48));
        del.setGravity(Gravity.CENTER);
        del.setOnClickListener(v -> delete(it));
        foot.addView(del);
        TextView copy = ui.text(Tx.t("AQ_COPY"), 14, t.ink2, false);
        copy.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        copy.setBackground(ui.ripple(0, 14));
        copy.setMinHeight(ui.px(48));
        copy.setGravity(Gravity.CENTER);
        copy.setOnClickListener(v -> { commitLabel(); listener.copyAlarm(it.copy()); });
        foot.addView(copy);
        foot.addView(new View(c), ui.weight(1));
        TextView fold = ui.text(Tx.t("CK_FOLD"), 14, t.ink2, false);
        fold.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        fold.setBackground(ui.ripple(0, 14));
        fold.setMinHeight(ui.px(48));
        fold.setGravity(Gravity.CENTER);
        fold.setOnClickListener(v -> toggleOpen(it));
        foot.addView(fold);
        LinearLayout.LayoutParams fl = ui.fill();
        fl.topMargin = ui.px(10);
        e.addView(foot, fl);
        return e;
    }

    private EditText nameField(Alarms.Item it) {
        EditText f = new EditText(getContext());
        f.setBackground(ui.round(ui.t.surface, 12));
        f.setPadding(ui.px(14), ui.px(9), ui.px(14), ui.px(9));
        f.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15 * ui.ts);
        f.setTextColor(ui.t.ink);
        f.setHintTextColor(ui.t.ink3);
        f.setHint(Tx.t("CK_NAME_HINT"));
        f.setSingleLine(true);
        f.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        f.setImeOptions(EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_ACTION_DONE);
        f.setFilters(new InputFilter[]{new InputFilter.LengthFilter(60)});   // the server's label limit
        f.setText(it.label);
        f.setOnEditorActionListener((v, action, ev) -> {
            if (action == EditorInfo.IME_ACTION_DONE) { commitLabel(); hideKeyboard(); sheet.requestFocus(); return true; }
            return false;
        });
        f.setOnFocusChangeListener((v, has) -> { if (!has) commitLabel(); });
        return f;
    }

    private static int indexOf(int[] a, int v) {
        for (int i = 0; i < a.length; i++) if (a[i] == v) return i;
        return -1;
    }

    /* ------------------------------------------------------------ words */

    /** "07:30", or "오전 7:30" on a phone that shows a 12-hour clock */
    static String timeText(Context c, String hhmm) {
        int h, m;
        try { h = Integer.parseInt(hhmm.substring(0, 2)); m = Integer.parseInt(hhmm.substring(3, 5)); } catch (RuntimeException e) { return hhmm; }
        if (android.text.format.DateFormat.is24HourFormat(c)) return String.format(java.util.Locale.ROOT, "%02d:%02d", h, m);
        return (h < 12 ? Tx.t("CK_AM") : Tx.t("CK_PM")) + " " + String.format(java.util.Locale.ROOT, "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    }

    /** a server time (the true instant) as a clock shows it here; minus the clock difference 7:00 would read 6:59 */
    private String clockOf(long serverMs) {
        Calendar a = Calendar.getInstance();
        a.setTimeInMillis(serverMs);
        return timeText(getContext(), String.format(java.util.Locale.ROOT, "%02d:%02d", a.get(Calendar.HOUR_OF_DAY), a.get(Calendar.MINUTE)))
                .replace(' ', '\u00a0');   // "AM 7:30" never breaks across lines
    }

    /** the button that names the day of the ring it turns off: 오늘만 / 내일만 / 수요일만 끄기 (a week or more ahead: the date) */
    static String justLabel(long serverMs, long offset, long localNow) {
        Calendar a = Calendar.getInstance(), b = Calendar.getInstance();
        a.setTimeInMillis(localNow + offset);
        b.setTimeInMillis(serverMs);
        int dn = (int) Math.round((startOfDay(b) - startOfDay(a)) / 86400000.0);
        if (dn == 0) return Tx.t("AQ_JUST_TODAY");
        if (dn == 1) return Tx.t("AQ_JUST_TOMORROW");
        String[] names = Tx.t("AQ_WEEKDAYS").split(",");
        int dow = (b.get(Calendar.DAY_OF_WEEK) + 5) % 7;
        return Tx.t("AQ_JUST_DAY", dn < 7 && dow < names.length ? names[dow] : dayText(serverMs, offset, localNow));
    }

    /** the repeat days in words: 매일, 평일, 주말, or the names ("" = once) */
    static String daysText(int days) {
        if (days == 127) return Tx.t("CK_EVERY_DAY");
        if (days == 31) return Tx.t("CK_WEEKDAYS");
        if (days == 96) return Tx.t("CK_WEEKENDS");
        String[] names = Tx.t("CK_DAYS").split(",");
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < 7 && i < names.length; i++) if ((days >> i & 1) != 0) s.append(s.length() > 0 ? " " : "").append(names[i]);
        return s.toString();
    }

    /** the day of a time in words: 오늘, 내일, or "12/15 (화)" */
    static String dayText(long serverMs, long offset, long localNow) {
        Calendar a = Calendar.getInstance(), b = Calendar.getInstance();
        a.setTimeInMillis(localNow + offset);
        b.setTimeInMillis(serverMs);
        int dn = (int) Math.round((startOfDay(b) - startOfDay(a)) / 86400000.0);
        if (dn == 0) return Tx.t("CK_TODAY");
        if (dn == 1) return Tx.t("CK_TOMORROW");
        String[] names = Tx.t("CK_DAYS").split(",");
        int dow = (b.get(Calendar.DAY_OF_WEEK) + 5) % 7;
        return (b.get(Calendar.MONTH) + 1) + "/" + b.get(Calendar.DAY_OF_MONTH) + (dow < names.length ? " (" + names[dow] + ")" : "");
    }

    private static long startOfDay(Calendar c) {
        Calendar d = (Calendar) c.clone();
        d.set(Calendar.HOUR_OF_DAY, 0);
        d.set(Calendar.MINUTE, 0);
        d.set(Calendar.SECOND, 0);
        d.set(Calendar.MILLISECOND, 0);
        return d.getTimeInMillis();
    }

    /** "7시간 12분 뒤에 울려요" from the server's next ring; null when it will not ring (off, a timer, 오늘 끄기 unless sleep-proof) */
    static String ringsIn(Alarms.Item it, long offset, long localNow) {
        long now = localNow + offset, next = 0;
        if (it.on && !it.timer())   // not nextAfter: its SAME_MS would pass over a ring a few seconds away
            for (long f : it.fires) if (f > now && !it.skipped(f) && (next == 0 || f < next)) next = f;
        if (next == 0 || (next < it.off && it.guard == 0)) return null;   // a sleep-proof ring still rings in 오늘 끄기
        return timeLeft(next - now);
    }

    /** "7시간 20분 후에 울려요" */
    private static String timeLeft(long ms) {
        long m = Math.max(1, (ms + 59999) / 60000), d = m / 1440, h = m / 60 % 24;
        m %= 60;
        StringBuilder s = new StringBuilder();
        if (d > 0) s.append(Tx.t("CK_DAY_N", (int) d));
        if (h > 0) s.append(s.length() > 0 ? " " : "").append(Tx.t("CK_HOUR", (int) h));
        if (m > 0 && d == 0) s.append(s.length() > 0 ? " " : "").append(Tx.t("CK_MIN", (int) m));
        return Tx.t("CK_RINGS_IN", s.toString());
    }

    /** the line under the time: the repeat days, when it rings next, how it rings */
    static String sub(Alarms.Item it, long off, long now) {
        List<String> parts = new ArrayList<>();
        String days = daysText(it.days);
        long next = Alarms.nextRing(it, off, now);
        if (it.forgotten(now + off)) parts.add(Tx.t("CK_UNSTOPPED"));
        if (!it.on) parts.add(Tx.t("CK_OFF_ROW"));
        if (!days.isEmpty()) parts.add(days);
        if (it.on && next > 0 && !(it.days != 0 && it.pause > now + off)) parts.add(dayText(next, off, now));
        if (it.guard != 0) parts.add(Tx.t("AL_GUARD_ROW"));
        else if (it.hard == 1) parts.add(Tx.t("CK_HARD1"));
        else if (it.hard == 2) parts.add(Tx.t("CK_HARD2"));
        StringBuilder s = new StringBuilder();
        for (String p : parts) s.append(s.length() > 0 ? " · " : "").append(p);
        return s.toString();
    }
}
