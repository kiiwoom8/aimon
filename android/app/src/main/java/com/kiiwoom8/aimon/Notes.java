package com.kiiwoom8.aimon;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;
import java.util.UUID;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* 메모 (docs/SERVER.md "메모"): short notes and to-dos of the account (document `notes`, written only through the server's
   noteAdd / noteSet / noteDel with a request id). This class holds what has no state: reading the document's items, the time
   typed into the note window ("15:30", "30분 뒤", "30m", "2h", "30分後"; the same as the PC's aimon_notes_core.h
   nc_parse_time) and the calls. TailmonService keeps the items and shows the card of a note whose time has come (the
   schedule card's place, `PetBubble.showFile` with 완료); NoteActivity is the small input. Nothing here runs on the main thread
   except the parsing. */
final class Notes {
    private Notes() {}

    /** one note as the server holds it; due, done (the time it was ticked) and seen (when a device showed its card) are ms, 0 = no */
    static final class Item {
        String id = "", text = "";
        long due, done, seen;
    }

    /** the items of the document's value (`items`) or of a `notes` answer */
    static List<Item> items(JSONArray a) {
        List<Item> out = new ArrayList<>();
        for (int i = 0; a != null && i < a.length(); i++) {
            JSONObject o = a.optJSONObject(i);
            if (o == null || o.optString("id").isEmpty()) continue;
            Item it = new Item();
            it.id = o.optString("id");
            it.text = o.optString("text");
            it.due = o.optLong("due");
            it.done = o.optLong("done");
            it.seen = o.optLong("seen");
            out.add(it);
        }
        return out;
    }

    static final int NONE = 0, CLOCK = 1, AFTER = 2;

    private static final Pattern CLOCK_RE = Pattern.compile("^(\\d{1,2})[:\uFF1A](\\d{2})$");
    private static final Pattern AFTER_RE = Pattern.compile("^(\\d{1,5})\\s*(min|m|h|hours?|\uBD84|\uC2DC\uAC04|\uBD84|\u5206|\u6642\u9593)\\s*(\uB4A4|\uD6C4|\u5F8C)?$",
            Pattern.CASE_INSENSITIVE);

    /** the typed time: null = not a time; {NONE, 0} = empty; {CLOCK, minutes after midnight} (the next time the clock shows it);
     *  {AFTER, minutes} (at most 10 days) */
    static int[] parseTime(String s) {
        s = s == null ? "" : s.trim();
        if (s.isEmpty()) return new int[]{NONE, 0};
        Matcher c = CLOCK_RE.matcher(s);
        if (c.matches()) {
            int h = Integer.parseInt(c.group(1)), m = Integer.parseInt(c.group(2));
            return h > 23 || m > 59 ? null : new int[]{CLOCK, h * 60 + m};
        }
        Matcher a = AFTER_RE.matcher(s);
        if (a.matches()) {
            long n = Long.parseLong(a.group(1));
            String unit = a.group(2).toLowerCase(java.util.Locale.ROOT);
            boolean hours = unit.startsWith("h") || unit.equals("\uC2DC\uAC04") || unit.equals("\u6642\u9593");
            long minutes = n * (hours ? 60 : 1);
            return n < 1 || minutes > 14400 ? null : new int[]{AFTER, (int) minutes};
        }
        return null;
    }

    /** the moment (ms) the parsed time means; 0 for none. CLOCK counts the same minute right now as tomorrow. */
    static long due(int[] time, long nowMs) {
        if (time == null || time[0] == NONE) return 0;
        if (time[0] == AFTER) return nowMs + time[1] * 60000L;
        Calendar cal = Calendar.getInstance();
        cal.setTimeInMillis(nowMs);
        int local = cal.get(Calendar.HOUR_OF_DAY) * 60 + cal.get(Calendar.MINUTE);
        int delta = time[1] - local;
        if (delta <= 0) delta += 1440;
        return nowMs - (nowMs % 60000L) + delta * 60000L;
    }

    /** a request id (8-64 of A-Z a-z 0-9 _ -): one per change the user starts, kept until the server answers */
    static String newRequest() {
        return "ph" + UUID.randomUUID().toString().replace("-", "").substring(0, 24);
    }

    /** the account's notes ({now, seq, max, items}) */
    static JSONObject view(Context c) throws Exception {
        return Account.request(c, Account.ensure(c), "notes", new JSONArray(), 30000);
    }

    static JSONObject add(Context c, String req, String text, long due) throws Exception {
        return Account.request(c, Account.ensure(c), "noteAdd", new JSONArray().put(req).put(text).put(due), 30000);
    }

    /** patch: {done: 1}, {seen: 1}, {due: ms}, {text: ...} */
    static JSONObject set(Context c, String req, String id, JSONObject patch) throws Exception {
        return Account.request(c, Account.ensure(c), "noteSet", new JSONArray().put(req).put(id).put(patch), 30000);
    }
}
