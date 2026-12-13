package com.kiiwoom8.aimon;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;

import org.json.JSONArray;
import org.json.JSONObject;

import java.time.LocalDate;
import java.time.ZoneId;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.TimeZone;

/* 달력 (docs/SERVER.md "달력"; the 달력 tab of 메모): the account's events. The server holds every rule (repeats are expanded into
   one row per occurrence, the one-line parser), so this class only reads rows, makes the calls and keeps the last
   answer for the open tab. `CalView` draws; `NoteSheet` holds the tab; TailmonService calls moved() when the long poll says the
   `cal` document changed. A call that fails (offline) throws: the tab shows the refusal and keeps the typed text (no outbox in
   this first version). Nothing here runs on the main thread except the arithmetic and the watcher. */
final class Cal {
    private Cal() {}

    /** one occurrence as calList answers it (a repeat is one row per day); id = the event's id, base = the first day of its series */
    static final class Item {
        String id = "", title = "", day = "", t = "", endDay = "", rep = "", until = "", note = "", base = "";
        int mins, color, rem = -1;
        boolean ro, first = true;
        // never stored: an event added on this phone that the server has not confirmed yet
        String req = "";
        boolean pending, confirmed;
        int after;

        Item copy() {
            Item c = new Item();
            c.id = id; c.title = title; c.day = day; c.t = t; c.endDay = endDay; c.rep = rep; c.until = until; c.note = note; c.base = base;
            c.mins = mins; c.color = color; c.rem = rem; c.ro = ro; c.first = first;
            c.req = req; c.pending = pending; c.confirmed = confirmed; c.after = after;
            return c;
        }

        boolean allDay() { return t.isEmpty(); }
    }

    /** a calList answer */
    static final class Data {
        List<Item> items = new ArrayList<>();
        String from = "", to = "", tz = "";
        long now, seq;
        int max, n;
    }

    static Data parse(JSONObject v) {
        Data d = new Data();
        d.now = v.optLong("now");
        d.seq = v.optLong("seq");
        d.tz = v.optString("tz");
        d.from = v.optString("from");
        d.to = v.optString("to");
        d.max = v.optInt("max");
        d.n = v.optInt("n");
        JSONObject notes = v.optJSONObject("notes");   // each event's note once, by id (a row with nn:1 is left out)
        JSONArray a = v.optJSONArray("items");
        for (int i = 0; a != null && i < a.length(); i++) {
            JSONObject o = a.optJSONObject(i);
            if (o == null || o.optString("id").isEmpty() || o.optString("day").isEmpty()) continue;
            Item it = new Item();
            it.id = o.optString("id");
            it.title = o.optString("title");
            it.day = o.optString("day");
            it.t = o.optString("t");
            it.mins = o.optInt("mins");
            it.endDay = o.optString("endDay");
            it.rep = o.optString("rep");
            it.until = o.optString("until");
            it.note = notes == null ? "" : notes.optString(it.id);
            it.color = Math.max(0, Math.min(11, o.optInt("color")));
            it.rem = o.has("rem") ? o.optInt("rem", -1) : -1;
            it.ro = o.optInt("ro") != 0;
            it.base = o.optString("base", it.day);
            if (it.base.isEmpty()) it.base = it.day;
            it.first = !o.has("first") || o.optBoolean("first", true);
            d.items.add(it);
        }
        return d;
    }

    /* ------------------------------------------------------------ the last answer, and the open tab hearing of changes */

    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static Runnable watcher;   // the open tab (main thread)
    private static Data last;          // the last answer this process saw, so the tab draws at once the next time
    private static String lastFor = "";

    static synchronized void remember(Context c, Data d) {
        last = d;
        lastFor = Account.device(c);
    }

    /** the last answer of this account, null when none was seen */
    static synchronized Data remembered(Context c) {
        return last != null && lastFor.equals(Account.device(c)) ? last : null;
    }

    static void watch(Runnable r) { watcher = r; }

    static boolean watching(Runnable r) { return watcher == r; }

    /** the long poll said the account's `cal` moved (any thread): the open tab reads again */
    static void moved() {
        MAIN.post(() -> { if (watcher != null) watcher.run(); });
    }

    /* ------------------------------------------------------------ days and time words */

    /** the device's time zone, the one the parser and the first write name */
    static String tzId() {
        return TimeZone.getDefault().getID();
    }

    /** today in the account's zone (the answer's `tz`), else the device's */
    static LocalDate today(String tz) {
        try { if (tz != null && !tz.isEmpty()) return LocalDate.now(ZoneId.of(tz)); } catch (Exception ignored) { /* an unknown zone: the device's */ }
        return LocalDate.now();
    }

    static LocalDate day(String key) {
        try { return LocalDate.parse(key); } catch (Exception e) { return null; }
    }

    /** the Sunday on or before the first of the month: the grid's first cell */
    static LocalDate gridStart(LocalDate month) {
        LocalDate first = month.withDayOfMonth(1);
        return first.minusDays(first.getDayOfWeek().getValue() % 7);   // Monday 1 .. Sunday 7 -> Sunday 0
    }

    /** "HH:MM" plus mins as "HH:MM" on the same day, "" when it passes midnight or has no length */
    static String endTime(String t, int mins) {
        if (t.length() != 5 || mins <= 0) return "";
        try {
            int m = Integer.parseInt(t.substring(0, 2)) * 60 + Integer.parseInt(t.substring(3, 5)) + mins;
            if (m >= 1440) return "";
            return String.format(Locale.ROOT, "%02d:%02d", m / 60, m % 60);
        } catch (NumberFormatException e) {
            return "";
        }
    }

    /** Google's 11 event colours (colorId 1-11), 0 = the accent: what the other clients draw for the same number */
    private static final int[] COLORS = {0, 0xff7986cb, 0xff33b679, 0xff8e24aa, 0xffe67c73, 0xfff6bf26, 0xfff4511e, 0xff039be5, 0xff616161,
            0xff3f51b5, 0xff0b8043, 0xffd50000};

    static int color(int id, int accent) {
        return id <= 0 || id >= COLORS.length ? accent : COLORS[id];
    }

    /** the six swatches of the editor (the default first) */
    static final int[] SWATCHES = {0, 11, 6, 10, 9, 3};

    /** the lead choices of the editor: minutes before, -1 = none */
    static final int[] REMS = {-1, 0, 5, 10, 30, 60, 1440};

    static final int[] LENGTHS = {15, 30, 60, 90, 120};

    /* ------------------------------------------------------------ the calls (never on the main thread) */

    private static JSONObject call(Context c, String fn, JSONArray args) throws Exception {
        return Account.request(c, Account.ensure(c), fn, args, 30000);
    }

    static JSONObject list(Context c, String from, String to) throws Exception {
        return call(c, "calList", new JSONArray().put(from).put(to));
    }

    /** ev: {title, day, t, mins, endDay, rep, until, note, color, rem, tz}; one req per user action, the same one on a retry */
    static JSONObject add(Context c, String req, JSONObject ev) throws Exception {
        return call(c, "calAdd", new JSONArray().put(req).put(ev));
    }

    static JSONObject set(Context c, String req, String id, JSONObject patch) throws Exception {
        return call(c, "calSet", new JSONArray().put(req).put(id).put(patch));
    }

    /** day = only that day of a repeat (null: the whole event) */
    static JSONObject del(Context c, String req, String id, String day) throws Exception {
        JSONArray a = new JSONArray().put(req).put(id);
        if (day != null && !day.isEmpty()) a.put(day);
        return call(c, "calDel", a);
    }

    /** the one-line add: {title, day, t, mins, rep, now}; base = the day open in the tab; nothing is saved */
    static JSONObject parse(Context c, String text, String tz, String base) throws Exception {
        return call(c, "calParse", new JSONArray().put(text).put(tz).put(base));
    }

    static String newRequest() {
        return Notes.newRequest();
    }

    /** a refused call in the user's words (the server's own text in the language this phone asked for) */
    static String problem(Exception e) {
        return Notes.problem(e);
    }
}
