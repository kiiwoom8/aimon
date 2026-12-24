package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONObject;

import java.text.DateFormatSymbols;
import java.time.LocalDate;
import java.time.ZoneId;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.function.IntConsumer;

/* The 달력 tab of the notes sheet (docs/ANDROID.md "메모", docs/SERVER.md "달력"; the PC's aimon_notes.c and the web page's notes
   page draw the same design). Top to bottom: the month (‹ title › 오늘), the weekdays (Sunday first), the grid of 6 weeks (a day
   shows up to 3 dots: an event's colour, a to-do hollow; today ringed, the open day filled), the open day's title, the one-line add
   (the server's parser reads "내일 3시 치과"; what it understood shows under the field and the event appears at once), the day's
   rows (all-day first, then by time; an open to-do with a time is there too, with its tick) with an editor under the row being
   changed. The server expands repeats and keeps every rule; this class draws rows, optimistic changes and refusals. A call that
   fails (offline) shows the server's words or the connection message and keeps the typed text. NoteSheet holds it in its own scroll view and makes the Host calls. */
final class CalView extends LinearLayout {
    interface Host {
        /** the account's notes as the sheet knows them (the to-dos with a time show on their day); never null */
        List<Notes.Item> notes();
        /** a to-do's tick box (the sheet draws it at once and sends it through the outbox) */
        void tick(Notes.Item it);
        /** the bar with the message and the undo button (UNDO_MS); hideUndo takes it away */
        void undo(String text, Runnable undo);
        void hideUndo();
        /** a field of the tab got or lost the caret (the sheet makes room for the keyboard) */
        void typing();
    }

    private static final int UNDO_MS = 6000;

    private final Host host;
    private final PetBubble.Theme th;
    private final float d, ts;

    private final TextView dayTitle, line;
    private final FitTitle monthTitle;
    private final Cell[] cells = new Cell[42];
    private final LinearLayout listBox;
    private final EditText field;
    private final TextView sendBtn;
    private LocalDate month, sel;
    private Cal.Data data;
    private boolean failed, active;
    private int gen;
    private final List<Cal.Item> adds = new ArrayList<>();   // added here, not on the server yet (or not read back yet)
    private Pend pend;                                         // a deletion waiting for its undo time (or its read-back)
    private Edit edit;                                         // the editor under a row
    private final java.util.Map<String, Edit> lost = new java.util.HashMap<>();   // by row: typed values a save did not deliver
    private String understoodDay = "";
    private int tmpId;

    CalView(Context c, Host h) {
        super(c);
        host = h;
        th = PetBubble.themeOf(c);
        ts = PetBubble.textScaleOf(c);
        d = getResources().getDisplayMetrics().density;
        setOrientation(VERTICAL);
        setFocusableInTouchMode(true);   // the caret goes here first: no field takes it by itself
        LocalDate today = Cal.today(null);
        month = today.withDayOfMonth(1);
        sel = today;

        // the month
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(px(8), px(2), px(12), 0);
        head.addView(nav("‹", Tx.t("CAL_PREV"), () -> shiftMonth(-1)));
        monthTitle = new FitTitle(getContext());
        monthTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, Ui.T_TITLE_S * ts);
        monthTitle.setTextColor(th.ink);
        monthTitle.setSingleLine(true);
        monthTitle.setEllipsize(TextUtils.TruncateAt.END);
        monthTitle.setIncludeFontPadding(false);
        monthTitle.setTypeface(Typeface.DEFAULT_BOLD);
        monthTitle.setGravity(Gravity.CENTER);
        head.addView(monthTitle, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        head.addView(nav("›", Tx.t("CAL_NEXT"), () -> shiftMonth(1)));
        TextView todayBtn = text(Tx.t("CAL_TODAY"), 13, th.accInk, true);
        todayBtn.setGravity(Gravity.CENTER);
        todayBtn.setPadding(px(12), px(5), px(12), px(5));
        todayBtn.setMinHeight(px(32));   // a minimum, not a fixed box: the label never outgrows it
        todayBtn.setSingleLine(false);
        todayBtn.setBackground(ripple(th.acc, 16));
        todayBtn.setOnClickListener(v -> goTo(Cal.today(data == null ? null : data.tz)));
        LayoutParams tl = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        tl.leftMargin = px(6);
        head.addView(todayBtn, tl);
        addView(head);

        // the weekdays, Sunday first
        LinearLayout wd = new LinearLayout(c);
        wd.setOrientation(HORIZONTAL);
        wd.setPadding(px(8), px(4), px(8), 0);
        String[] names = DateFormatSymbols.getInstance(new Locale(Tx.code())).getShortWeekdays();   // 1 = Sunday
        for (int i = 0; i < 7; i++) {
            TextView w = text(i + 1 < names.length ? names[i + 1] : "", 12, i == 0 ? th.bad : th.ink3, false);
            w.setGravity(Gravity.CENTER);
            w.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
            wd.addView(w, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        }
        addView(wd);

        // the grid
        LinearLayout grid = new LinearLayout(c);
        grid.setOrientation(VERTICAL);
        grid.setPadding(px(8), 0, px(8), px(4));
        for (int r = 0; r < 6; r++) {
            LinearLayout wk = new LinearLayout(c);
            wk.setOrientation(HORIZONTAL);
            for (int k = 0; k < 7; k++) {
                final Cell cell = new Cell(c);
                cells[r * 7 + k] = cell;
                cell.setOnClickListener(v -> { if (cell.day != null) select(cell.day); });
                wk.addView(cell, new LayoutParams(0, px(46), 1));
            }
            grid.addView(wk);
        }
        addView(grid);
        addView(rule(0));

        // the open day
        dayTitle = text("", 15, th.ink, true);
        dayTitle.setPadding(px(20), px(12), px(20), px(6));
        addView(dayTitle);

        // the one-line add
        LinearLayout add = new LinearLayout(c);
        add.setOrientation(HORIZONTAL);
        add.setGravity(Gravity.CENTER_VERTICAL);
        add.setPadding(px(16), 0, px(12), 0);
        field = new EditText(c);
        field.setBackground(round(th.surface2, 20));
        field.setPadding(px(16), px(10), px(16), px(10));
        field.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15 * ts);
        field.setTextColor(th.ink);
        field.setHintTextColor(th.ink3);
        field.setHighlightColor(th.accSoft);
        field.setHint(Tx.t("CAL_HINT"));
        field.setSingleLine(true);
        field.setFilters(new InputFilter[]{new InputFilter.LengthFilter(300)});   // the parser's limit
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        field.setImeOptions(EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_ACTION_SEND);
        field.setOnEditorActionListener((v, action, ev) -> {
            if (action == EditorInfo.IME_ACTION_SEND) { submit(); return true; }
            if (action != EditorInfo.IME_NULL || ev == null || ev.getKeyCode() != KeyEvent.KEYCODE_ENTER) return false;
            if (ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0) submit();
            return true;
        });
        field.setOnFocusChangeListener((v, has) -> host.typing());
        add.addView(field, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        sendBtn = text("＋", 20, th.accInk, true);   // the full-width plus
        sendBtn.setGravity(Gravity.CENTER);
        sendBtn.setBackground(ripple(th.acc, 20));
        sendBtn.setContentDescription(Tx.t("CAL_ADD"));
        sendBtn.setClickable(true);
        sendBtn.setOnClickListener(v -> submit());
        LayoutParams sl = new LayoutParams(px(42), px(42));
        sl.leftMargin = px(8);
        add.addView(sendBtn, sl);
        addView(add);
        line = text("", 12.5f, th.ink3, false);
        line.setSingleLine(false);
        line.setMaxLines(3);
        line.setPadding(px(24), px(6), px(24), 0);
        line.setVisibility(GONE);
        line.setOnClickListener(v -> { LocalDate to = understoodDay.isEmpty() ? null : Cal.day(understoodDay); if (to != null) goTo(to); });
        addView(line);

        // the day's rows
        listBox = new LinearLayout(c);
        listBox.setOrientation(VERTICAL);
        listBox.setPadding(0, px(4), 0, px(4));
        addView(listBox);
        renderAll();
    }

    /* ------------------------------------------------------------ what the sheet tells it */

    /** the tab is in front: read the month (the last answer shows meanwhile) */
    void show() {
        active = true;
        if (data == null) data = Cal.remembered(getContext());
        Cal.watch(reloadTick);
        renderAll();
        load();
    }

    /** another tab is in front or the sheet closes */
    void hide() {
        active = false;
        if (Cal.watching(reloadTick)) Cal.watch(null);
        flush();
    }

    /** the notes changed (a tick, a change on another device): the to-dos on their days */
    void notesChanged() {
        renderGrid();
        renderList();
    }

    /** Back: leaves the editor first (saving what was changed); false when there was none */
    boolean back() {
        if (edit == null) return false;
        if (commit()) renderList();
        return true;
    }

    /** leaving the editor (another event or day, another tab, Back, closing the sheet) saves what was changed; 취소 drops it.
     *  false: it cannot be saved (no title), and stays open */
    boolean commit() {
        return edit == null || edit.commit();
    }

    /** the editor's buttons stay at the bottom of the scrolling view (viewBottom, in this view's coordinates) while the editor
     *  reaches below it, but never higher than under its first field */
    void pin(int viewBottom) {
        Edit e = edit;
        if (e == null || e.buttons.getHeight() == 0) return;
        int top = e.buttons.getTop();
        for (View v = e.root; v != null && v != this; v = v.getParent() instanceof View ? (View) v.getParent() : null) top += v.getTop();
        int over = top + e.buttons.getHeight() - viewBottom;
        int max = e.buttons.getTop() - ((View) e.title.getParent()).getTop() - e.title.getBottom();
        e.buttons.setTranslationY(-Math.max(0, Math.min(over, max)));
    }

    /** a deletion waiting for its undo time is sent now (the sheet closes, the activity stops, another tab opens) */
    void flush() {
        removeCallbacks(commitTick);
        if (pend != null && !pend.committed) commitDelete();
    }

    boolean hasCaret() {
        return findFocus() instanceof EditText;
    }

    private final Runnable loadTick = this::load;
    private final Runnable reloadTick = () -> { if (active) { removeCallbacks(loadTick); postDelayed(loadTick, 150); } };
    private final Runnable commitTick = this::commitDelete;

    @Override protected void onDetachedFromWindow() {
        if (Cal.watching(reloadTick)) Cal.watch(null);
        flush();
        super.onDetachedFromWindow();
    }

    /* ------------------------------------------------------------ reading */

    private void load() {
        if (!active || !Account.signedIn(getContext())) return;
        final int g = ++gen;
        final LocalDate start = Cal.gridStart(month), end = start.plusDays(41);
        final Context app = getContext().getApplicationContext();
        new Thread(() -> {
            Cal.Data dd = null;
            Exception err = null;
            try { dd = Cal.parse(Cal.list(app, start.toString(), end.toString())); } catch (Exception e) { err = e; }
            final Cal.Data fd = dd;
            final Exception fe = err;
            post(() -> loaded(g, fd, fe));
        }, "aimon-cal").start();
    }

    private void loaded(int g, Cal.Data dd, Exception e) {
        if (g != gen || !active) return;   // an older read, answered after a newer one began
        if (dd == null) {
            if (data == null) failed = true;
            else say(Cal.problem(e), true);
            renderList();
            return;
        }
        data = dd;
        failed = false;
        Cal.remember(getContext(), dd);
        final int at = g;
        adds.removeIf(a -> a.confirmed && a.after <= at);   // the server's own row replaces the optimistic one
        if (pend != null && pend.committed) pend = null;
        if (line.getVisibility() == VISIBLE && lineBad) say("", false);
        if (edit != null && hasCaret()) { renderGrid(); return; }   // the editor is being typed in: its rows stay until it is left
        renderAll();
    }

    /* ------------------------------------------------------------ what is shown */

    private List<Cal.Item> events() {
        List<Cal.Item> out = new ArrayList<>();
        if (data != null) for (Cal.Item it : data.items) {
            if (pend != null && it.id.equals(pend.id) && (pend.day == null || pend.day.equals(it.day))) continue;
            out.add(it);
        }
        for (Cal.Item it : adds) out.add(it);
        return out;
    }

    private List<Notes.Item> todos() {
        List<Notes.Item> out = new ArrayList<>();
        for (Notes.Item it : host.notes()) if (it.k == 0 && it.due > 0 && it.done == 0) out.add(it);
        return out;
    }

    private static LocalDate dueDay(long due) {
        return java.time.Instant.ofEpochMilli(due).atZone(ZoneId.systemDefault()).toLocalDate();
    }

    private static String dueClock(long due) {
        java.time.LocalTime lt = java.time.Instant.ofEpochMilli(due).atZone(ZoneId.systemDefault()).toLocalTime();
        return String.format(Locale.ROOT, "%02d:%02d", lt.getHour(), lt.getMinute());
    }

    private static final class Row {
        Cal.Item ev;
        Notes.Item todo;
        int minute = -1;   // -1 = all day
    }

    private List<Row> rowsFor(LocalDate day) {
        String key = day.toString();
        List<Row> out = new ArrayList<>();
        for (Cal.Item it : events()) {
            String last = it.endDay.isEmpty() ? it.day : it.endDay;
            if (it.day.compareTo(key) > 0 || last.compareTo(key) < 0) continue;
            Row r = new Row();
            r.ev = it;
            if (!it.t.isEmpty() && it.t.length() == 5) {
                try { r.minute = Integer.parseInt(it.t.substring(0, 2)) * 60 + Integer.parseInt(it.t.substring(3, 5)); }
                catch (NumberFormatException ignored) { r.minute = 0; }
            }
            out.add(r);
        }
        for (Notes.Item n : todos()) {
            if (!dueDay(n.due).equals(day)) continue;
            Row r = new Row();
            r.todo = n;
            java.time.LocalTime lt = java.time.Instant.ofEpochMilli(n.due).atZone(ZoneId.systemDefault()).toLocalTime();
            r.minute = lt.getHour() * 60 + lt.getMinute();
            out.add(r);
        }
        Collections.sort(out, (a, b) -> {   // all-day first, then by time; an event before a to-do at the same minute
            if (a.minute != b.minute) return Integer.compare(a.minute, b.minute);
            if ((a.ev != null) != (b.ev != null)) return a.ev != null ? -1 : 1;
            return a.ev != null ? a.ev.title.compareTo(b.ev.title) : 0;
        });
        return out;
    }

    /** up to 3 dots for each day of the grid: {colour, 1 = hollow (a to-do)} */
    private Map<LocalDate, List<int[]>> dots(LocalDate start) {
        Map<LocalDate, List<int[]>> m = new HashMap<>();
        LocalDate end = start.plusDays(41);
        for (Cal.Item it : events()) {
            LocalDate a = Cal.day(it.day), b = it.endDay.isEmpty() ? a : Cal.day(it.endDay);
            if (a == null || b == null) continue;
            if (a.isBefore(start)) a = start;
            if (b.isAfter(end)) b = end;
            for (LocalDate x = a; !x.isAfter(b); x = x.plusDays(1)) dot(m, x, new int[]{Cal.color(it.color, th.acc), 0});
        }
        for (Notes.Item n : todos()) {
            LocalDate x = dueDay(n.due);
            if (!x.isBefore(start) && !x.isAfter(end)) dot(m, x, new int[]{th.ink2, 1});
        }
        return m;
    }

    private static void dot(Map<LocalDate, List<int[]>> m, LocalDate x, int[] v) {
        List<int[]> l = m.get(x);
        if (l == null) { l = new ArrayList<>(); m.put(x, l); }
        if (l.size() < 3) l.add(v);
    }

    private boolean covers(LocalDate day) {
        return data != null && !data.from.isEmpty() && day.toString().compareTo(data.from) >= 0 && day.toString().compareTo(data.to) <= 0;
    }

    private void renderAll() {
        renderGrid();
        renderList();
    }

    private void renderGrid() {
        LocalDate today = Cal.today(data == null ? null : data.tz);
        LocalDate start = Cal.gridStart(month);
        Map<LocalDate, List<int[]>> dots = dots(start);
        monthTitle.set(fmt("yMMMM", month), fmt("yMMM", month));
        for (int i = 0; i < 42; i++) {
            LocalDate day = start.plusDays(i);
            List<int[]> dl = dots.get(day);
            int n = dl == null ? 0 : dl.size();
            boolean isToday = day.equals(today), isSel = day.equals(sel);
            cells[i].set(day, day.getMonthValue() == month.getMonthValue(), isToday, isSel, dl,
                    describe(day, n, isToday, isSel));
        }
    }

    private String describe(LocalDate day, int n, boolean today, boolean selected) {
        String label = fmt("MMMMdEEEE", day);
        StringBuilder sb = new StringBuilder(n > 0 ? Tx.t("CAL_D_N", label, n) : Tx.t("CAL_D_NONE", label));
        if (today) sb.append(", ").append(Tx.t("CAL_D_TODAY"));
        if (selected) sb.append(", ").append(Tx.t("CAL_D_SEL"));
        return sb.toString();
    }

    private void renderList() {
        listBox.removeAllViews();
        LocalDate today = Cal.today(data == null ? null : data.tz);
        dayTitle.setText(fmt("MMMMdEEEE", sel) + (sel.equals(today) ? " · " + Tx.t("CAL_TODAY") : ""));
        if (data == null || !covers(sel)) {
            if (failed && data == null) {
                listBox.addView(message(Tx.t("CAL_LOAD_FAIL"), true));
            } else if (data == null) {
                listBox.addView(message(Tx.t("CAL_LOADING"), false));
            } else {
                // the open day lies outside what was read: the read for its month is on its way
                listBox.addView(message(Tx.t("CAL_LOADING"), false));
            }
            return;
        }
        List<Row> rows = rowsFor(sel);
        boolean editShown = false;
        for (int i = 0; i < rows.size(); i++) {
            Row r = rows.get(i);
            if (i > 0) {
                View rule = rule(px(16));
                listBox.addView(rule);
            }
            if (r.ev != null) {
                String key = r.ev.id + "@" + r.ev.day;
                if (edit == null && lost.containsKey(key)) edit = lost.remove(key);
                boolean mine = edit != null && edit.key.equals(key);
                listBox.addView(eventRow(r, mine));
                if (mine) { listBox.addView(edit.view(r.ev)); editShown = true; }
            } else listBox.addView(todoRow(r));
        }
        if (rows.isEmpty()) {
            View e = EmptyState.build(getContext(), th, "empty_calendar", Tx.t("CAL_EMPTY"), null, ts);
            e.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
            listBox.addView(e);
        }
        if (edit != null && !editShown) edit = null;   // the event is gone (deleted elsewhere): the editor goes with it
    }

    /* ------------------------------------------------------------ moving about */

    private void shiftMonth(int by) {
        LocalDate m = month.plusMonths(by);
        if (!commit()) return;
        month = m;
        sel = m.withDayOfMonth(Math.min(sel.getDayOfMonth(), m.lengthOfMonth()));
        renderAll();
        load();
    }

    /** a day by its key (a reminder's tap) */
    void openDay(String key) {
        goTo(Cal.day(key));
    }

    private void goTo(LocalDate day) {
        if (day == null || !commit()) return;
        sel = day;
        month = day.withDayOfMonth(1);
        renderAll();
        load();
    }

    private void select(LocalDate day) {
        boolean other = day.getMonthValue() != month.getMonthValue() || day.getYear() != month.getYear();
        if (other) { goTo(day); return; }
        if (day.equals(sel) || !commit()) return;
        sel = day;
        renderGrid();
        renderList();
    }

    /* ------------------------------------------------------------ the one-line add */

    private void submit() {
        final String text = field.getText().toString().trim();
        if (text.isEmpty() || data == null && !Account.signedIn(getContext())) return;
        final String base = sel.toString();
        final Context app = getContext().getApplicationContext();
        field.setText("");
        understoodDay = "";
        say(Tx.t("CAL_READING"), false);
        new Thread(() -> {
            String title, day, tm = "", rep = "";
            int mins = 0;
            try {
                JSONObject p = Cal.parse(app, text, Cal.tzId(), base);
                title = p.optString("title");
                day = p.optString("day");
                tm = p.optString("t");
                mins = p.optInt("mins");
                rep = p.optString("rep");
            } catch (Exception e) {
                if (!String.valueOf(e.getMessage()).startsWith("invalid_argument:")) {   // offline, rate, sign-in: the text goes back
                    final String why = Cal.problem(e);
                    post(() -> refused(text, why));
                    return;
                }
                title = text;   // the parser could not read it: an all-day event on the open day, the line as its title
                day = base;
            }
            final Cal.Item it = new Cal.Item();
            it.title = title;
            it.day = day;
            it.base = day;
            it.t = tm;
            it.mins = mins;
            it.rep = rep;
            it.rem = tm.isEmpty() ? -1 : 10;   // the server's default for a timed event
            it.req = Cal.newRequest();
            it.pending = true;
            post(() -> showAdded(it));
            try {
                Cal.add(app, it.req, event(it));
                post(() -> added(it));
            } catch (Exception e) {
                final String why = Cal.problem(e);
                post(() -> { adds.remove(it); renderGrid(); renderList(); refused(text, why); });
            }
        }, "aimon-cal-add").start();
    }

    private static JSONObject event(Cal.Item it) throws Exception {
        JSONObject ev = new JSONObject().put("title", it.title).put("day", it.day).put("t", it.t).put("rep", it.rep).put("color", it.color)
                .put("tz", Cal.tzId());
        if (!it.t.isEmpty()) ev.put("mins", it.mins);
        return ev;
    }

    /* the row is there at once (before the server has answered), with what the parser understood under the field */
    private void showAdded(Cal.Item it) {
        it.id = "tmp" + (++tmpId);
        adds.add(it);
        understoodDay = it.day;
        LocalDate day = Cal.day(it.day);
        String when = day == null ? it.day : fmt("MMMdEEE", day);
        say(when + (it.t.isEmpty() ? "" : " " + it.t) + " · " + it.title, false);
        line.setClickable(true);
        renderGrid();
        renderList();
    }

    private void added(Cal.Item it) {
        it.confirmed = true;
        load();
        it.after = gen;
    }

    private void refused(String text, String why) {
        if (field.getText().length() == 0) field.setText(text);
        field.setSelection(field.length());
        understoodDay = "";
        say(why, true);
    }

    private boolean lineBad;

    private void say(String s, boolean bad) {
        lineBad = bad && !s.isEmpty();
        line.setText(s);
        line.setTextColor(bad ? th.bad : th.ink2);
        line.setVisibility(s.isEmpty() ? GONE : VISIBLE);
        if (s.isEmpty() || bad) understoodDay = "";
    }

    /* ------------------------------------------------------------ the day's rows */

    private View eventRow(Row r, boolean editing) {
        final Cal.Item it = r.ev;
        Context c = getContext();
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(px(14), px(4), px(6), px(4));
        row.setMinimumHeight(px(52));
        row.setBackground(ripple(editing ? th.accSoft : 0, 0));
        if (it.pending) row.setAlpha(0.65f);
        View bar = new View(c);
        bar.setBackground(round(Cal.color(it.color, th.acc), 2));
        row.addView(bar, new LayoutParams(px(4), px(34)));
        LinearLayout when = new LinearLayout(c);
        when.setOrientation(VERTICAL);
        when.setPadding(px(10), 0, px(8), 0);
        when.addView(text(it.t.isEmpty() ? Tx.t("CAL_ALLDAY") : it.t, 14, th.ink, true));
        String end = Cal.endTime(it.t, it.mins);
        if (!end.isEmpty()) {
            TextView e = text(end, 11.5f, th.ink3, false);
            e.setPadding(0, px(2), 0, 0);
            when.addView(e);
        }
        row.addView(when, new LayoutParams(px(66), LayoutParams.WRAP_CONTENT));
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(VERTICAL);
        TextView title = text(it.title, 15, th.ink, false);
        title.setSingleLine(false);
        title.setMaxLines(3);
        body.addView(title);
        String marks = marks(it);
        if (!marks.isEmpty()) {
            TextView m = text(marks, 11.5f, th.ink3, false);
            m.setPadding(0, px(3), 0, 0);
            body.addView(m);
        }
        row.addView(body, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        TextView act = text(Tx.t("CAL_EDIT"), 13, th.acc, true);
        act.setPadding(px(10), px(12), px(10), px(12));
        act.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        row.addView(act);
        row.setOnClickListener(v -> toggleEdit(it));
        row.setContentDescription((it.t.isEmpty() ? Tx.t("CAL_ALLDAY") : it.t) + ", " + (marks.isEmpty() ? "" : marks + ", ")
                + Tx.t("CAL_EDIT_ROW", it.title));
        return row;
    }

    private String marks(Cal.Item it) {
        List<String> m = new ArrayList<>();
        if (!it.rep.isEmpty()) m.add(Tx.t("CAL_REPEAT") + " " + repWord(it.rep));
        if (!it.endDay.isEmpty() && !it.endDay.equals(it.day)) {
            LocalDate e = Cal.day(it.endDay);
            if (e != null) m.add("~ " + fmt("MMMd", e));
        }
        return TextUtils.join(" · ", m);
    }

    private String repWord(String rep) {
        if ("day".equals(rep)) return Tx.t("CAL_REP_DAY");
        if ("week".equals(rep)) return Tx.t("CAL_REP_WEEK");
        if ("month".equals(rep)) return Tx.t("CAL_REP_MONTH");
        if ("year".equals(rep)) return Tx.t("CAL_REP_YEAR");
        return "";
    }

    private View todoRow(Row r) {
        final Notes.Item n = r.todo;
        Context c = getContext();
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(px(2), px(4), px(12), px(4));
        row.setMinimumHeight(px(52));
        Tick tick = new Tick(c);
        tick.setContentDescription(Tx.t("CAL_TICK_ROW", n.text));
        tick.setOnClickListener(v -> host.tick(n));
        row.addView(tick, new LayoutParams(px(44), px(44)));
        TextView when = text(dueClock(n.due), 14, th.ink, true);
        when.setPadding(px(2), 0, px(8), 0);
        row.addView(when, new LayoutParams(px(58), LayoutParams.WRAP_CONTENT));
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(VERTICAL);
        TextView title = text(n.text, 15, th.ink, false);
        title.setSingleLine(false);
        title.setMaxLines(3);
        body.addView(title);
        TextView tag = text(Tx.t("CAL_TODO_TAG"), 11.5f, th.ink3, false);
        tag.setPadding(0, px(3), 0, 0);
        body.addView(tag);
        row.addView(body, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        row.setContentDescription(dueClock(n.due) + ", " + n.text + ", " + Tx.t("CAL_TODO_TAG"));
        return row;
    }

    private View message(String s, final boolean retry) {
        LinearLayout box = new LinearLayout(getContext());
        box.setOrientation(VERTICAL);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        box.setPadding(px(24), px(18), px(24), px(18));
        TextView a = text(s, 14, th.ink3, false);
        a.setSingleLine(false);
        a.setGravity(Gravity.CENTER);
        box.addView(a);
        if (retry) {
            TextView b = text(Tx.t("M_RETRY"), 14, th.acc, true);
            b.setPadding(px(16), px(12), px(16), px(8));
            b.setOnClickListener(v -> { failed = false; renderList(); load(); });
            box.addView(b);
        }
        return box;
    }

    /* ------------------------------------------------------------ the editor under a row */

    private void toggleEdit(Cal.Item it) {
        String key = it.id + "@" + it.day;
        if (it.pending) return;   // not on the server yet
        if (edit != null) {
            boolean same = edit.key.equals(key);
            if (!commit()) return;
            if (same) { renderList(); return; }
        }
        flush();
        Edit again = lost.remove(key);
        edit = again != null ? again : new Edit(it, key);
        renderList();
        final View v = edit.root;
        post(() -> { if (v != null && v.getHeight() > 0) v.requestRectangleOnScreen(new Rect(0, 0, v.getWidth(), v.getHeight()), false); });
    }

    private void closeEdit() {
        edit = null;
    }

    /** the editor of one event: fields as the server holds them, the changed ones go out as one calSet */
    private final class Edit {
        final Cal.Item src;
        final String key;
        String day, until, tm, rep;
        boolean allDay, ownLen, askDel;
        int len, rem, color;
        LinearLayout root;
        EditText title, note, ownMins;
        TextView dayBtn, timeBtn, untilBtn, startLabel;
        Chips lenChips, repChips, remChips;
        LinearLayout startRow, untilRow, buttons, ownRow, swatches;

        Edit(Cal.Item it, String key) {
            src = it.copy();   // as it was: the row is changed at once on a save, and a failed one compares against this
            this.key = key;
            day = it.base.isEmpty() ? it.day : it.base;
            until = it.until;
            rep = it.rep;
            allDay = it.t.isEmpty();
            tm = allDay ? "09:00" : it.t;
            len = it.mins > 0 ? it.mins : 60;
            ownLen = !allDay && !isPreset(len);
            rem = it.rem;
            color = it.color;
            build();
        }

        View view(Cal.Item at) { return root; }

        private boolean isPreset(int m) {
            for (int p : Cal.LENGTHS) if (p == m) return true;
            return false;
        }

        private void build() {
            Context c = getContext();
            root = new LinearLayout(c);
            root.setOrientation(VERTICAL);
            root.setPadding(px(16), px(6), px(16), px(10));
            root.setBackground(round(th.surface2, 14));
            LayoutParams rp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
            rp.setMargins(px(10), px(2), px(10), px(8));
            root.setLayoutParams(rp);
            LinearLayout fields = new LinearLayout(c);
            fields.setOrientation(VERTICAL);

            title = input(src.title, 200, false);
            title.setHint(Tx.t("CAL_F_TITLE"));
            fields.addView(label(Tx.t("CAL_F_TITLE")));
            fields.addView(title);

            // the day, and the start time while it has one
            LinearLayout when = new LinearLayout(c);
            when.setOrientation(HORIZONTAL);
            dayBtn = button("");
            dayBtn.setOnClickListener(v -> pickDay(false));
            timeBtn = button("");
            timeBtn.setOnClickListener(v -> pickTime());
            LinearLayout dayCol = new LinearLayout(c);
            dayCol.setOrientation(VERTICAL);
            dayCol.addView(label(src.rep.isEmpty() ? Tx.t("CAL_F_DAY") : Tx.t("CAL_F_FIRST")));
            dayCol.addView(dayBtn);
            when.addView(dayCol, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
            startRow = new LinearLayout(c);
            startRow.setOrientation(VERTICAL);
            startRow.addView(label(Tx.t("CAL_F_START")));
            startRow.addView(timeBtn);
            LayoutParams sp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
            sp.leftMargin = px(10);
            when.addView(startRow, sp);
            fields.addView(when);

            fields.addView(label(Tx.t("CAL_F_LEN")));
            lenChips = new Chips(c);
            fields.addView(lenChips);
            ownRow = new LinearLayout(c);
            ownRow.setOrientation(HORIZONTAL);
            ownMins = input(String.valueOf(len), 5, false);
            ownMins.setInputType(InputType.TYPE_CLASS_NUMBER);
            ownMins.setHint(Tx.t("CAL_MINS_HINT"));
            ownRow.addView(ownMins, new LayoutParams(px(130), LayoutParams.WRAP_CONTENT));
            LayoutParams op = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
            op.topMargin = px(6);
            fields.addView(ownRow, op);

            fields.addView(label(Tx.t("CAL_F_REPEAT")));
            repChips = new Chips(c);
            fields.addView(repChips);
            untilRow = new LinearLayout(c);
            untilRow.setOrientation(VERTICAL);
            untilRow.addView(label(Tx.t("CAL_F_UNTIL")));
            untilBtn = button("");
            untilBtn.setOnClickListener(v -> pickDay(true));
            untilRow.addView(untilBtn, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
            fields.addView(untilRow);

            fields.addView(label(Tx.t("CAL_F_REM")));
            remChips = new Chips(c);
            fields.addView(remChips);

            fields.addView(label(Tx.t("CAL_F_NOTE")));
            note = input(src.note, 2000, true);
            note.setHint(Tx.t("CAL_NOTE_HINT"));
            fields.addView(note);

            fields.addView(label(Tx.t("CAL_F_COLOR")));
            swatches = new LinearLayout(c);
            swatches.setOrientation(HORIZONTAL);
            fields.addView(swatches);
            root.addView(fields);

            buttons = new LinearLayout(c);
            buttons.setOrientation(HORIZONTAL);
            buttons.setGravity(Gravity.CENTER_VERTICAL);
            LayoutParams bp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
            bp.topMargin = px(6);
            buttons.setPadding(0, px(4), 0, px(4));
            buttons.setBackgroundColor(th.surface2);   // pinned over the fields while the editor reaches below the view
            root.addView(buttons, bp);

            refresh();
        }

        /* every part that depends on the values */
        void refresh() {
            LocalDate dd = Cal.day(day);
            dayBtn.setText(dd == null ? day : fmt("yMMMdEEE", dd));
            timeBtn.setText(tm);
            startRow.setVisibility(allDay ? GONE : VISIBLE);
            ownRow.setVisibility(!allDay && ownLen ? VISIBLE : GONE);
            // the length: 종일, the presets, 직접
            String[] ll = new String[Cal.LENGTHS.length + 2];
            ll[0] = Tx.t("CAL_ALLDAY");
            for (int i = 0; i < Cal.LENGTHS.length; i++) ll[i + 1] = Tx.t("CAL_MIN", Cal.LENGTHS[i]);
            ll[ll.length - 1] = Tx.t("CAL_LEN_OWN");
            int on = allDay ? 0 : ownLen ? ll.length - 1 : 1 + indexOf(Cal.LENGTHS, len);
            lenChips.set(ll, on, i -> {
                if (i == 0) allDay = true;
                else {
                    allDay = false;
                    if (i == ll.length - 1) { ownLen = true; ownMins.setText(String.valueOf(len)); }
                    else { ownLen = false; len = Cal.LENGTHS[i - 1]; }
                }
                refresh();
            });
            // the repeat
            String[] rl = {Tx.t("CAL_NONE"), Tx.t("CAL_REP_DAY"), Tx.t("CAL_REP_WEEK"), Tx.t("CAL_REP_MONTH"), Tx.t("CAL_REP_YEAR")};
            final String[] rv = {"", "day", "week", "month", "year"};
            int ri = 0;
            for (int i = 0; i < rv.length; i++) if (rv[i].equals(rep)) ri = i;
            repChips.set(rl, ri, i -> { rep = rv[i]; if (rep.isEmpty()) until = ""; refresh(); });
            untilRow.setVisibility(rep.isEmpty() ? GONE : VISIBLE);
            LocalDate ud = until.isEmpty() ? null : Cal.day(until);
            untilBtn.setText(ud == null ? Tx.t("CAL_NO_END") : fmt("yMMMdEEE", ud));
            // the reminder: the six choices, and the event's own when it is another
            List<Integer> rvals = new ArrayList<>();
            for (int v : Cal.REMS) rvals.add(v);
            if (!rvals.contains(rem)) rvals.add(rem);
            String[] rem2 = new String[rvals.size()];
            int rOn = 0;
            for (int i = 0; i < rem2.length; i++) {
                rem2[i] = remWord(rvals.get(i));
                if (rvals.get(i) == rem) rOn = i;
            }
            remChips.set(rem2, rOn, i -> { rem = rvals.get(i); refresh(); });
            // the colour
            swatches.removeAllViews();
            List<Integer> cs = new ArrayList<>();
            for (int s : Cal.SWATCHES) cs.add(s);
            if (!cs.contains(color)) cs.add(color);
            for (final int cv : cs) swatches.addView(swatch(cv));
            // the buttons
            buttons.removeAllViews();
            if (askDel) {
                TextView ask = text(Tx.t("CAL_DEL_ASK"), 13, th.ink2, false);
                ask.setSingleLine(false);
                buttons.addView(ask, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
                buttons.addView(action(Tx.t("CAL_DEL_ONE"), th.bad, () -> startDelete(src, src.day)));
                buttons.addView(action(Tx.t("CAL_DEL_ALL"), th.bad, () -> startDelete(src, null)));
                buttons.addView(action(Tx.t("NT_CANCEL"), th.ink2, () -> { askDel = false; refresh(); }));
            } else {
                TextView save = text(Tx.t("CAL_SAVE"), 14, th.accInk, true);
                save.setGravity(Gravity.CENTER);
                save.setPadding(px(18), px(6), px(18), px(6));
                save.setMinHeight(px(44));
                save.setSingleLine(false);
                save.setBackground(ripple(th.acc, 18));
                save.setOnClickListener(v -> commit());
                buttons.addView(save, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
                buttons.addView(action(Tx.t("NT_CANCEL"), th.ink2, () -> { closeEdit(); renderList(); }));
                View gap = new View(getContext());
                buttons.addView(gap, new LayoutParams(0, 1, 1));
                buttons.addView(action(Tx.t("NT_DELETE"), th.bad, () -> {
                    if (src.rep.isEmpty()) startDelete(src, null);
                    else { askDel = true; refresh(); }
                }));
            }
        }

        private View swatch(final int cv) {
            View v = new View(getContext());
            GradientDrawable g = new GradientDrawable();
            g.setShape(GradientDrawable.OVAL);
            g.setColor(Cal.color(cv, th.acc));
            if (cv == color) g.setStroke(px(3), th.ink);
            v.setBackground(g);
            v.setContentDescription(Tx.t("CAL_COLOR_N", cv));
            v.setClickable(true);
            v.setOnClickListener(x -> { color = cv; refresh(); });
            LayoutParams lp = new LayoutParams(px(32), px(32));
            lp.rightMargin = px(10);
            lp.topMargin = px(4);
            return wrapTouch(v, lp);
        }

        private View wrapTouch(View v, LayoutParams lp) {
            v.setLayoutParams(lp);
            return v;
        }

        private TextView action(String label, int color, Runnable r) {
            TextView v = text(label, 13, color, true);
            v.setPadding(px(12), px(8), px(12), px(8));
            v.setMinHeight(px(44));
            v.setGravity(Gravity.CENTER_VERTICAL);
            v.setBackground(ripple(0, 14));
            v.setOnClickListener(x -> r.run());
            return v;
        }

        private TextView label(String s) {
            TextView v = text(s, 12, th.ink3, true);
            v.setPadding(px(2), px(10), 0, px(4));
            return v;
        }

        private TextView button(String s) {
            TextView v = text(s, 14, th.ink, false);
            v.setPadding(px(14), px(9), px(14), px(9));
            v.setBackground(ripple(th.surface, 12));
            return v;
        }

        private EditText input(String value, int max, boolean multi) {
            EditText e = new EditText(getContext());
            e.setBackground(round(th.surface, 12));
            e.setPadding(px(12), px(9), px(12), px(9));
            e.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15 * ts);
            e.setTextColor(th.ink);
            e.setHintTextColor(th.ink3);
            e.setHighlightColor(th.accSoft);
            e.setFilters(new InputFilter[]{new InputFilter.LengthFilter(max)});
            if (multi) {
                e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
                e.setMinLines(2);
                e.setMaxLines(6);
                e.setGravity(Gravity.TOP | Gravity.START);
            } else {
                e.setSingleLine(true);
                e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
            }
            e.setText(value);
            e.setOnFocusChangeListener((v, has) -> host.typing());
            return e;
        }

        private void pickDay(final boolean forUntil) {
            LocalDate base = Cal.day(forUntil ? (until.isEmpty() ? day : until) : day);
            if (base == null) base = LocalDate.now();
            PetCard.date(getContext(), base, forUntil, k -> {
                if (forUntil) until = k; else day = k;
                refresh();
            });
        }

        private void pickTime() {
            int h = 9, m = 0;
            try { h = Integer.parseInt(tm.substring(0, 2)); m = Integer.parseInt(tm.substring(3, 5)); } catch (Exception ignored) { /* 9:00 */ }
            PetCard.time(getContext(), h * 60 + m, minute -> {
                tm = String.format(Locale.ROOT, "%02d:%02d", minute / 60, minute % 60);
                refresh();
            });
        }

        /* what changed becomes one calSet; false: there is no title, and the editor stays */
        boolean commit() {
            String ti = title.getText().toString().trim();
            if (ti.isEmpty()) { say(Tx.t("CAL_NEED_TITLE"), true); title.requestFocus(); return false; }
            int mins = len;
            if (!allDay && ownLen) {
                try { mins = Math.max(1, Math.min(10080, Integer.parseInt(ownMins.getText().toString().trim()))); } catch (NumberFormatException ignored) { /* the last length */ }
            }
            try {
                JSONObject patch = new JSONObject();
                String base = src.base.isEmpty() ? src.day : src.base;
                if (!ti.equals(src.title)) patch.put("title", ti);
                if (!day.equals(base)) patch.put("day", day);
                if (allDay) {
                    if (!src.allDay()) patch.put("t", "");
                    LocalDate a = Cal.day(src.day), b = src.endDay.isEmpty() ? null : Cal.day(src.endDay), nd = Cal.day(day);
                    if (src.allDay() && b != null && a != null && nd != null && !day.equals(base))   // a several-day event keeps its span
                        patch.put("endDay", nd.plusDays(java.time.temporal.ChronoUnit.DAYS.between(a, b)).toString());
                } else if (src.allDay() || !tm.equals(src.t) || mins != src.mins) {
                    patch.put("t", tm);
                    patch.put("mins", mins);
                }
                if (!rep.equals(src.rep)) patch.put("rep", rep);
                if (!until.equals(src.until)) patch.put("until", until);
                String nt = note.getText().toString().trim();
                if (!nt.equals(src.note)) patch.put("note", nt);
                if (color != src.color) patch.put("color", color);
                if (rem != src.rem) patch.put("rem", rem);
                if (patch.length() == 0) { closeEdit(); renderList(); return true; }
                applyLocal(src, patch, mins, ti, nt);
                send(src.id, patch, this);
            } catch (Exception ignored) { /* plain values */ }
            return true;
        }
    }

    /* the changed event is drawn at once (the answer, then a read, brings the server's rows: a moved day or repeat comes with it) */
    private void applyLocal(Cal.Item src, JSONObject patch, int mins, String title, String note) {
        closeEdit();
        if (data != null) for (Cal.Item it : data.items) {
            if (!it.id.equals(src.id)) continue;
            if (patch.has("title")) it.title = title;
            if (patch.has("note")) it.note = note;
            if (patch.has("color")) it.color = patch.optInt("color");
            if (patch.has("rem")) it.rem = patch.optInt("rem");
            if (patch.has("t")) { it.t = patch.optString("t"); it.mins = it.t.isEmpty() ? 0 : mins; }
            if (patch.has("day") && src.rep.isEmpty() && !patch.has("rep")) { it.day = patch.optString("day"); it.base = it.day; it.endDay = patch.optString("endDay", ""); }
        }
        renderGrid();
        renderList();
    }

    private void send(final String id, final JSONObject patch, final Edit from) {
        final Context app = getContext().getApplicationContext();
        final String req = Cal.newRequest();
        try { if (!patch.has("tz")) patch.put("tz", Cal.tzId()); } catch (Exception ignored) { /* plain value */ }
        new Thread(() -> {
            String why = null;
            try { Cal.set(app, req, id, patch); } catch (Exception e) { why = Cal.problem(e); }
            final String fw = why;
            post(() -> {
                if (fw != null) failed(from, fw);
                load();
            });
        }, "aimon-cal-set").start();
    }

    /* a save that did not go through: why, and the typed values are back (now, or at the next 고치기) */
    private void failed(Edit from, String why) {
        say(why, true);
        lost.put(from.key, from);   // renderList opens it again with its row, unless another editor is open
        renderList();
    }

    /* ------------------------------------------------------------ delete, with 실행 취소 */

    private final class Pend {
        String id, day, req;
        boolean committed;
    }

    /* the row goes at once; the call goes out when the undo time ends, or when the tab closes. day = only that day of a repeat. */
    private void startDelete(Cal.Item it, String dayOnly) {
        flush();
        closeEdit();
        Pend p = new Pend();
        p.id = it.id;
        p.day = it.rep.isEmpty() ? null : dayOnly;
        p.req = Cal.newRequest();
        pend = p;
        renderGrid();
        renderList();
        host.undo(Tx.t("CAL_DELETED"), this::undoDelete);
        postDelayed(commitTick, UNDO_MS);
    }

    private void undoDelete() {
        removeCallbacks(commitTick);
        if (pend == null || pend.committed) return;
        pend = null;
        host.hideUndo();
        renderGrid();
        renderList();
    }

    private void commitDelete() {
        removeCallbacks(commitTick);
        final Pend p = pend;
        if (p == null || p.committed) return;
        p.committed = true;
        host.hideUndo();
        final Context app = getContext().getApplicationContext();
        new Thread(() -> {
            String why = null;
            try { Cal.del(app, p.req, p.id, p.day); } catch (Exception e) { why = Cal.problem(e); }
            final String fw = why;
            post(() -> {
                if (fw != null) { if (pend == p) pend = null; say(fw, true); renderGrid(); renderList(); }
                load();
            });
        }, "aimon-cal-del").start();
    }

    /* ------------------------------------------------------------ small parts */

    private int px(float dp) { return Math.round(dp * d); }

    private TextView text(String s, float sp, int color, boolean bold) {
        TextView v = new TextView(getContext());
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp * ts);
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
        g.setCornerRadius(px(Ui.role(radius)));
        return g;
    }

    private Drawable ripple(int fill, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(th.ripple), fill == 0 ? null : round(fill, radius), round(0xffffffff, radius));
    }

    private View rule(int left) {
        View v = new View(getContext());
        v.setBackgroundColor(th.line);
        LayoutParams lp = new LayoutParams(LayoutParams.MATCH_PARENT, Math.max(1, px(1)));
        lp.leftMargin = left;
        lp.rightMargin = left == 0 ? 0 : px(16);
        v.setLayoutParams(lp);
        return v;
    }

    private TextView nav(String glyph, String desc, final Runnable r) {
        TextView v = text(glyph, 24, th.ink2, false);
        v.setGravity(Gravity.CENTER);
        v.setContentDescription(desc);
        v.setBackground(ripple(0, 22));
        v.setOnClickListener(x -> r.run());
        v.setLayoutParams(new LayoutParams(px(44), px(44)));
        return v;
    }

    private static int indexOf(int[] a, int v) {
        for (int i = 0; i < a.length; i++) if (a[i] == v) return i;
        return 0;
    }

    private String remWord(int rem) {
        if (rem < 0) return Tx.t("CAL_NONE");
        if (rem == 0) return Tx.t("CAL_REM_ON");
        if (rem == 60) return Tx.t("CAL_REM_HOUR");
        if (rem == 1440) return Tx.t("CAL_REM_DAY");
        return Tx.t("CAL_REM_MIN", rem);
    }

    /* a date in the language's own order: the skeleton as Android's pattern for it (MMMMdEEEE: 12월 11일 금요일) */
    private String fmt(String skeleton, LocalDate day) {
        Locale loc = new Locale(Tx.code());
        String p = android.text.format.DateFormat.getBestDateTimePattern(loc, skeleton);
        return new java.text.SimpleDateFormat(p, loc).format(Date.from(day.atStartOfDay(ZoneId.systemDefault()).toInstant()));
    }

    /* a row of choices (as the composer's chips) */
    /* the month's title: the full month (December 2026) while it fits its slot between the arrows and 오늘, the short one (Dec 2026)
       when it does not, so it is never cut with an ellipsis */
    private static final class FitTitle extends TextView {
        private String full = "", brief = "";

        FitTitle(Context c) { super(c); }

        void set(String full, String brief) {
            this.full = full;
            this.brief = brief;
            setText(full);
            requestLayout();
        }

        @Override protected void onMeasure(int ws, int hs) {
            int w = MeasureSpec.getMode(ws) == MeasureSpec.UNSPECIFIED ? Integer.MAX_VALUE : MeasureSpec.getSize(ws) - getPaddingLeft() - getPaddingRight();
            CharSequence want = getPaint().measureText(full) <= w ? full : brief;
            if (!want.toString().contentEquals(getText())) setText(want);
            super.onMeasure(ws, hs);
        }
    }

    private final class Chips extends HorizontalScrollView {
        private final LinearLayout box;

        Chips(Context c) {
            super(c);
            setHorizontalScrollBarEnabled(false);
            setOverScrollMode(OVER_SCROLL_NEVER);
            box = new LinearLayout(c);
            box.setOrientation(HORIZONTAL);
            addView(box);
        }

        void set(String[] labels, int on, final IntConsumer pick) {
            box.removeAllViews();
            for (int i = 0; i < labels.length; i++) {
                final int idx = i;
                boolean sel = i == on;
                TextView v = text(labels[i], 13, sel ? th.accInk : th.ink2, sel);
                v.setGravity(Gravity.CENTER);
                v.setPadding(px(13), 0, px(13), 0);
                v.setBackground(ripple(sel ? th.acc : th.surface, 16));
                v.setOnClickListener(x -> pick.accept(idx));
                LayoutParams lp = new LayoutParams(LayoutParams.WRAP_CONTENT, px(32));
                lp.rightMargin = px(6);
                box.addView(v, lp);
            }
        }
    }

    /* one day of the grid: the number, today ringed, the open day filled, up to 3 dots under it */
    private final class Cell extends View {
        LocalDate day;
        boolean in, today, selected;
        List<int[]> dots;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        Cell(Context c) {
            super(c);
            setClickable(true);
            setBackground(new RippleDrawable(ColorStateList.valueOf(th.ripple), null, round(0xffffffff, 10)));
        }

        void set(LocalDate day, boolean in, boolean today, boolean selected, List<int[]> dots, String description) {
            this.day = day;
            this.in = in;
            this.today = today;
            this.selected = selected;
            this.dots = dots;
            setContentDescription(description);
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            if (day == null) return;
            float cx = getWidth() / 2f, cy = px(18), r = px(15);
            paint.setStyle(Paint.Style.FILL);
            paint.setTypeface(today || selected ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            if (selected) {
                paint.setColor(th.acc);
                canvas.drawCircle(cx, cy, r, paint);
            } else if (today) {
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(px(1.8f));
                paint.setColor(th.acc);
                canvas.drawCircle(cx, cy, r - px(1), paint);
                paint.setStyle(Paint.Style.FILL);
            }
            paint.setColor(selected ? th.accInk : today ? th.acc : in ? th.ink : th.ink3);
            paint.setTextAlign(Paint.Align.CENTER);
            paint.setTextSize(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 14 * Math.min(ts, 1.2f), getResources().getDisplayMetrics()));
            Paint.FontMetrics fm = paint.getFontMetrics();
            canvas.drawText(String.valueOf(day.getDayOfMonth()), cx, cy - (fm.ascent + fm.descent) / 2f, paint);
            if (dots == null) return;
            int n = dots.size();
            float gap = px(8), x0 = cx - (n - 1) * gap / 2f, y = px(39), dr = px(2.5f);
            for (int i = 0; i < n; i++) {
                int[] dd = dots.get(i);
                paint.setColor(dd[0]);
                if (dd[1] != 0) {
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(px(1.3f));
                    canvas.drawCircle(x0 + i * gap, y, dr - px(0.6f), paint);
                } else {
                    paint.setStyle(Paint.Style.FILL);
                    canvas.drawCircle(x0 + i * gap, y, dr, paint);
                }
            }
        }
    }

    /* a to-do's tick box (the check circle of the 할 일 tab, empty) */
    private final class Tick extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path unused = new Path();

        Tick(Context c) {
            super(c);
            setClickable(true);
            setBackground(new RippleDrawable(ColorStateList.valueOf(th.ripple), null, null));
        }

        @Override protected void onDraw(Canvas canvas) {
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(px(2));
            paint.setColor(th.ink3);
            canvas.drawCircle(getWidth() / 2f, getHeight() / 2f, px(10), paint);
        }
    }
}
