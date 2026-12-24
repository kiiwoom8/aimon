package com.kiiwoom8.aimon;

import android.content.Context;
import android.text.InputFilter;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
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

/* The 알람 tab of the clock sheet (docs/ANDROID.md "알람"): the account's alarms, a button that adds one (알람 추가: the
   system's time picker, then the new row opens for its days and name), and a tap on a row opens it where it is: the time (the system's picker), the seven days, the
   name, how it rings (일반 / 끌 때까지 / 문제 풀기), the notice before it (미리 알림), 다시 알림, 삭제 (it can come back for five seconds).
   Every change shows at once and is sent in the background (ClockActivity): when the server refuses it, the list goes back and says
   why, and a name being typed stays. No field takes the keyboard by itself. Draws and reports only; the timers are the next tab's. */
final class ClockAlarms extends ClockUi.Stack implements ClockSheet.Page {
    private static final int UNDO_MS = 5000;
    private static final int[] PRE = {0, 15, 30, 60}, SNZ = {5, 10, 15, 20, 30};

    private final ClockSheet sheet;
    private final ClockSheet.Listener listener;
    private final ClockUi ui;
    private final ClockUi.MaxScroll scroll;
    private final LinearLayout rows;
    private final LinearLayout undoBar;
    private final TextView problem;
    private final LinearLayout offBar;        // 오늘 끄기 / when the alarms are off: the line and 다시 켜기
    private long offUntil;                    // the alarms are off until this server ms (0 = not off)

    private List<Alarms.Item> items;          // null = not read yet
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

        offBar = new LinearLayout(c);
        offBar.setOrientation(LinearLayout.HORIZONTAL);
        offBar.setGravity(Gravity.CENTER_VERTICAL);
        offBar.setPadding(ui.px(20), ui.px(4), ui.px(12), ui.px(4));
        offBar.setVisibility(GONE);
        addView(offBar, ui.fill());

        scroll = new ClockUi.MaxScroll(c);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        scroll.setVerticalScrollbarThumbDrawable(ui.round(ClockUi.fade(t.ink3, 0.6f), 1.5f));
        rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, ui.px(2), 0, ui.px(8));
        scroll.addView(rows, new android.widget.ScrollView.LayoutParams(android.widget.ScrollView.LayoutParams.MATCH_PARENT,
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

        // 알람을 지웠어요 · 실행 취소
        undoBar = new LinearLayout(c);
        undoBar.setOrientation(LinearLayout.HORIZONTAL);
        undoBar.setGravity(Gravity.CENTER_VERTICAL);
        undoBar.setPadding(ui.px(16), ui.px(4), ui.px(4), ui.px(4));
        undoBar.setBackground(ui.round(t.ink, 12));
        undoBar.addView(ui.text(Tx.t("CK_DELETED"), 14, t.surface, false), ui.weight(1));
        TextView undo = ui.text(Tx.t("NT_UNDO"), 14, t.surface, true);
        undo.setPadding(ui.px(14), ui.px(10), ui.px(14), ui.px(10));
        undo.setBackground(ui.ripple(0, 10));
        undo.setOnClickListener(v -> undo());
        undoBar.addView(undo);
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

    /** 오늘 끄기 is on until this server ms (0 = not): the top bar shows it */
    void setOff(long until) {
        offUntil = until;
    }

    /** the top bar: 오늘 끄기 while some alarm is on; while the alarms are off, the line that says so and 다시 켜기 */
    private void drawOffBar() {
        offBar.removeAllViews();
        boolean any = false;
        if (items != null) for (Alarms.Item it : items) if (it.on) any = true;
        if (offUntil == 0 && !any) { offBar.setVisibility(GONE); return; }
        offBar.setVisibility(VISIBLE);
        PetBubble.Theme t = ui.t;
        boolean off = offUntil != 0;
        TextView line = ui.text(off ? Tx.t("AL_OFF_BAR") : "", 12.5f, t.ink2, false);
        line.setSingleLine(false);
        offBar.addView(line, ui.weight(1));
        TextView chip = ui.chip(off ? Tx.t("AL_OFF_BACK") : Tx.t("AL_OFF_TODAY"), false, v -> {
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            listener.offToday(!off);
        });
        chip.setMinHeight(ui.px(44));
        chip.setPadding(ui.px(14), ui.px(6), ui.px(14), ui.px(6));
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        cp.leftMargin = ui.px(10);
        offBar.addView(chip, cp);
    }

    /** everything the rows show of the list */
    private String signature() {
        StringBuilder s = new StringBuilder();
        s.append(offUntil).append('|').append(loadFailed).append('|').append(openId).append('|').append(deleting == null ? "" : deleting.id).append('|').append(adding);
        if (items == null) return s.append("|null").toString();
        for (Alarms.Item it : items) {
            s.append('|').append(it.id).append(',').append(it.t).append(',').append(it.days).append(',').append(it.on).append(',').append(it.label)
                    .append(',').append(it.hard).append(',').append(it.live).append(',').append(it.pre).append(',').append(it.snz).append(',').append(it.skip)
                    .append(',').append(it.tone == null ? "" : it.tone.key + "@" + it.tone.start + "@" + it.tone.end + "@" + it.tone.name);
            for (long f : it.fires) s.append(',').append(f);
        }
        return s.toString();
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
        listener.patch(it.copy(), p);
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
        flushDelete();
        deleting = it.copy();
        undoBar.setVisibility(VISIBLE);
        postDelayed(undoEnd, UNDO_MS);
        render();
    }

    private final Runnable undoEnd = this::flushDelete;

    private void flushDelete() {
        removeCallbacks(undoEnd);
        if (deleting == null) return;
        Alarms.Item it = deleting;
        deleting = null;
        undoBar.setVisibility(GONE);
        listener.delete(it);
    }

    private void undo() {
        removeCallbacks(undoEnd);
        deleting = null;
        undoBar.setVisibility(GONE);
        render();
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
        drawOffBar();
        rows.removeAllViews();
        if (items == null) {
            rows.addView(loadFailed ? ui.retry(Tx.t("CK_LOAD_FAIL"), () -> { loadFailed = false; render(); listener.reload(); })
                    : ui.message(Tx.t("CK_LOADING"), null));
            sheet.setCount(this, "");
            return;
        }
        List<Alarms.Item> list = new ArrayList<>();
        for (Alarms.Item it : items) if (deleting == null || !deleting.id.equals(it.id)) list.add(it);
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

    /** once the opened row is laid out: the least scroll that shows it whole, or its top when it is taller than the list */
    private void reveal(View box) {
        box.addOnLayoutChangeListener(new OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                v.removeOnLayoutChangeListener(this);
                revealId = "";   // only now: a row drawn again before its layout is revealed too
                int y = scroll.getScrollY();
                if (b - y > scroll.getHeight()) y = b - scroll.getHeight();
                if (t < y) y = t;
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
        TextView sub = ui.text(sub(it, off, now), 12.5f, it.on ? t.acc : t.ink3, false);
        sub.setPadding(0, ui.px(3), 0, 0);
        body.addView(sub);
        if (it.on && it.days != 0 && it.skip > now + off) {   // the next ring is left out (the PC, the web page or 지금 끄기): the repeat stays, 되돌리기 puts it back
            LinearLayout line = new LinearLayout(c);
            line.setOrientation(LinearLayout.HORIZONTAL);
            line.setGravity(Gravity.CENTER_VERTICAL);
            line.addView(ui.text(Tx.t("AL_NEXT_OFF"), 12.5f, t.ink2, false));
            TextView undo = ui.chip(Tx.t("AL_UNDO"), false, v -> patch(it, kv("skipNext", 0)));
            undo.setMinHeight(ui.px(44));
            undo.setPadding(ui.px(14), ui.px(6), ui.px(14), ui.px(6));
            LinearLayout.LayoutParams up = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            up.leftMargin = ui.px(10);
            line.addView(undo, up);
            body.addView(line);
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
        ClockUi.Toggle sw = ui.new Toggle(c, it.on);
        sw.setContentDescription(Tx.t("B_ALARM") + " " + timeText(c, it.t));
        sw.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            seenId = it.id;
            patch(it, kv("on", it.on ? 0 : 1));
        });
        r.addView(sw, new LinearLayout.LayoutParams(ui.px(50), ui.px(44)));   // drawn 30 high, touched 44
        r.setOnClickListener(v -> toggleOpen(it));
        box.addView(r);
        if (open) box.addView(editor(it));
        return box;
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
        final android.app.Dialog d = new android.app.Dialog(c, android.R.style.Theme_Material_Dialog_NoActionBar_MinWidth);
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(ui.px(20), ui.px(20), ui.px(20), ui.px(20));
        box.setBackground(ui.round(0xff0b0c0f, 20));
        box.addView(new AlarmMission(new java.util.Random()).view(c, () -> {
            d.dismiss();
            Alarms.complete(c, id, live, "stop", true);
        }));
        d.setContentView(box);
        d.show();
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
        pick.setMinHeight(ui.px(44));
        pick.setSingleLine(false);
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        pl.topMargin = ui.px(4);
        e.addView(pick, pl);

        // the seven days (none chosen: once)
        e.addView(ui.caption(Tx.t("CK_REPEAT")));
        String[] names = Tx.t("CK_DAYS").split(",");
        LinearLayout days = new LinearLayout(c);
        days.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < 7; i++) {
            final int bit = i;
            boolean on = (it.days >> i & 1) != 0;
            TextView ch = ui.fit(ui.chip(i < names.length ? names[i] : "", on, v -> patch(it, kv("days", it.days ^ (1 << bit)))), 13);
            ch.setContentDescription(i < names.length ? names[i] : "");
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ui.px(44), 1);
            lp.rightMargin = i < 6 ? ui.px(4) : 0;
            days.addView(ch, lp);
        }
        e.addView(days);

        // the name
        e.addView(ui.caption(Tx.t("CK_NAME")));
        if (labelField == null || !labelId.equals(it.id)) {
            labelField = nameField(it);
            labelId = it.id;
            labelSent = it.label;
        }
        if (labelField.getParent() instanceof android.view.ViewGroup) ((android.view.ViewGroup) labelField.getParent()).removeView(labelField);
        e.addView(labelField, ui.fill());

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
            pre[i] = PRE[i] == 0 ? Tx.t("CK_OFF") : PRE[i] == 60 ? Tx.t("CK_HOUR", 1) : Tx.t("CK_MIN", PRE[i]);
            if (PRE[i] == it.pre) preAt = i;
        }
        e.addView(ui.chipRow(pre, indexOf(PRE, it.pre) < 0 ? -1 : preAt, k -> patch(it, kv("pre", PRE[k]))), ui.fill());

        // 다시 알림
        e.addView(ui.caption(Tx.t("CK_SNOOZE")));
        String[] snz = new String[SNZ.length];
        for (int i = 0; i < SNZ.length; i++) snz[i] = Tx.t("CK_MIN", SNZ[i]);
        e.addView(ui.chipRow(snz, indexOf(SNZ, it.snz), k -> patch(it, kv("snz", SNZ[k]))), ui.fill());

        LinearLayout foot = new LinearLayout(c);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        foot.setGravity(Gravity.CENTER_VERTICAL);
        TextView del = ui.text(Tx.t("NT_DELETE"), 14, t.bad, true);
        del.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        del.setBackground(ui.ripple(0, 14));
        del.setMinHeight(ui.px(44));
        del.setGravity(Gravity.CENTER);
        del.setOnClickListener(v -> delete(it));
        foot.addView(del);
        foot.addView(new View(c), ui.weight(1));
        TextView fold = ui.text(Tx.t("CK_FOLD"), 14, t.ink2, false);
        fold.setPadding(ui.px(12), ui.px(10), ui.px(12), ui.px(10));
        fold.setBackground(ui.ripple(0, 14));
        fold.setMinHeight(ui.px(44));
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
        a.setTimeInMillis(localNow);
        b.setTimeInMillis(serverMs - offset);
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

    /** "7시간 12분 뒤에 울려요" from the server's next ring; null when it will not ring (off, a timer, 오늘 끄기) */
    static String ringsIn(Alarms.Item it, long offset, long localNow) {
        long now = localNow + offset, next = 0;
        if (it.on && !it.timer())   // not nextAfter: its SAME_MS would pass over a ring a few seconds away
            for (long f : it.fires) if (f > now && f != it.skip && (next == 0 || f < next)) next = f;
        if (next == 0 || next < it.off) return null;
        long m = Math.max(1, (next - now + 59999) / 60000), d = m / 1440, h = m / 60 % 24;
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
        if (it.on && next > 0) parts.add(dayText(next, off, now));
        if (it.hard == 1) parts.add(Tx.t("CK_HARD1"));
        if (it.hard == 2) parts.add(Tx.t("CK_HARD2"));
        StringBuilder s = new StringBuilder();
        for (String p : parts) s.append(s.length() > 0 ? " · " : "").append(p);
        return s.toString();
    }
}
