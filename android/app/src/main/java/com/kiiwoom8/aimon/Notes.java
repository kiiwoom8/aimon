package com.kiiwoom8.aimon;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.security.SecureRandom;
import java.util.UUID;

/* 메모 (docs/SERVER.md "메모"): short notes and to-dos of the account (document `notes`, written only through the server's
   noteAdd / noteSet / noteDel with a request id). This class holds what has no screen: reading the document's items, the last
   list this process saw (so the 메모 sheet draws at once), the reminder chips' times, the labels and the calls.
   TailmonService keeps the items and shows the card of a note whose time has come (the schedule card's place,
   `PetBubble.showFile` with 완료); NoteSheet in NoteActivity is the bubble's 메모. Nothing here runs on the main thread except
   the arithmetic and the cache. */
final class Notes {
    private Notes() {}

    /** one note as the server holds it; due, done (the time it was ticked), seen (when a device showed its card) and at (when it
     *  was written) are ms, 0 = no */
    static final class Item {
        String id = "", text = "";
        long due, done, seen, at;
        int k;       // 0 = 할 일 (a to-do), 1 = 메모장 (a long-term memo: no time, never ticked)
        int pin;     // 1 = pinned (first in its list); only a server with feat >= 2 sets it
        int c;       // Keep's colour 0..11 (0 = none; NoteStyle)
        long arc;    // an archived note: when it was archived (ms); 0 for a note in the list
        long ord;    // 1.. among the open notes of its list = the user's order; 0 = written before it existed
        boolean pending;   // a change of it waits in the NoteOutbox (not on the server yet); never stored

        Item copy() {
            Item c = new Item();
            c.id = id; c.text = text; c.due = due; c.done = done; c.seen = seen; c.at = at; c.k = k; c.ord = ord; c.pending = pending;
            c.pin = pin; c.c = this.c; c.arc = arc;
            return c;
        }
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
            it.at = o.optLong("at");
            it.k = o.optInt("k") == 1 ? 1 : 0;
            it.ord = Math.max(0, o.optLong("ord"));
            it.pin = o.optInt("pin") == 1 ? 1 : 0;
            it.c = Math.max(0, Math.min(NoteStyle.COLORS - 1, o.optInt("c")));
            it.arc = Math.max(0, o.optLong("arc"));
            out.add(it);
        }
        return out;
    }

    /** the server's order (Notes.js notesView_): the open to-dos in the user's order, then the open memos in theirs, then the done
     *  to-dos, the latest first. An open note goes by `ord` (a note written before ord existed, ord 0, after the others, by time
     *  and then age). */
    static void sort(List<Item> items) {
        Collections.sort(items, (a, b) -> {
            int ga = group(a), gb = group(b);
            if (ga != gb) return Integer.compare(ga, gb);
            if (ga == 2) return Long.compare(b.done, a.done);
            long oa = a.ord > 0 ? a.ord : Long.MAX_VALUE, ob = b.ord > 0 ? b.ord : Long.MAX_VALUE;
            if (a.pin != b.pin) return Integer.compare(b.pin, a.pin);   // pinned first inside the list (Notes.js noteOpen_)
            if (oa != ob) return Long.compare(oa, ob);
            long x = a.due > 0 ? a.due : Long.MAX_VALUE, y = b.due > 0 ? b.due : Long.MAX_VALUE;
            return x != y ? Long.compare(x, y) : Long.compare(a.at, b.at);
        });
    }

    private static int group(Item it) {
        return it.done != 0 ? 2 : it.k == 1 ? 1 : 0;
    }

    /* ------------------------------------------------------------ the last list this process saw */

    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static List<Item> last;          // null = nothing yet
    private static String lastFor = "";      // the device id it belongs to: another sign-in never sees it
    private static long lastOffset;          // the server's clock minus this phone's (ms)
    private static Runnable watcher;         // the open 메모 sheet (main thread)

    /** a list from any answer or the long poll (any thread); serverNow 0 = the answer had no clock. The open sheet hears of it. */
    static void remember(Context c, List<Item> items, long serverNow) {
        List<Item> mine = new ArrayList<>();
        for (Item it : items) mine.add(it.copy());
        sort(mine);
        String device = Account.device(c);
        synchronized (Notes.class) {
            last = mine;
            lastFor = device;
            if (serverNow > 0) lastOffset = serverNow - System.currentTimeMillis();
            save(c, device);
        }
        changed();
    }

    /** the open sheet hears that what it draws may have changed (the list, or the notes waiting in the outbox); any thread */
    static void changed() {
        MAIN.post(() -> { if (watcher != null) watcher.run(); });
    }

    /* the list and the clock offset are kept in the account's cache, so the sheet shows the notes with no connection and after
       a restart (called with the class lock held) */
    private static void save(Context c, String device) {
        if (device.isEmpty()) return;
        try {
            JSONArray a = new JSONArray();
            for (Item it : last) {
                a.put(new JSONObject().put("id", it.id).put("text", it.text).put("due", it.due).put("done", it.done)
                        .put("seen", it.seen).put("at", it.at).put("k", it.k).put("ord", it.ord).put("pin", it.pin).put("c", it.c));
            }
            Account.cache(c).edit().putString("notesList", a.toString()).putString("notesFor", device)
                    .putLong("notesOff", lastOffset).apply();
        } catch (Exception ignored) { /* the list in memory stays */ }
    }

    private static void loadSaved(Context c, String device) {
        if (device.isEmpty()) return;
        android.content.SharedPreferences p = Account.cache(c);
        if (!device.equals(p.getString("notesFor", ""))) return;
        try {
            last = items(new JSONArray(p.getString("notesList", "[]")));
            sort(last);
            lastFor = device;
            lastOffset = p.getLong("notesOff", 0);
            feat = p.getInt("notesFeat", 0);
            arcN = p.getInt("notesArc", 0);
        } catch (Exception e) {
            last = null;
        }
    }

    private static boolean draftKnown;       // an answer carried the account's draft (a server without drafts never does)
    private static String draftText = "";

    private static int feat, arcN;   // the last answer's `feat` (2 = pin, colour, archive; 0 from a server without them) and `arc`

    /** the server's feature level as the last answer said (kept on the phone): the new note features show only from 2, because the
     *  server may go live days after the app */
    static synchronized int feat() { return feat; }

    /** the number of archived notes as the last answer said */
    static synchronized int arcCount() { return arcN; }

    /** a `notes` answer ({now, seq, max, items, draft, feat, arc}) */
    static void remember(Context c, JSONObject view) {
        if (view == null) return;
        synchronized (Notes.class) {
            feat = view.optInt("feat");
            arcN = Math.max(0, view.optInt("arc"));
            if (!Account.device(c).isEmpty()) Account.cache(c).edit().putInt("notesFeat", feat).putInt("notesArc", arcN).apply();
        }
        if (view.has("draft")) {
            JSONObject d = view.optJSONObject("draft");
            synchronized (Notes.class) {
                draftKnown = true;
                draftText = d == null ? "" : d.optString("text", "");
            }
        }
        remember(c, items(view.optJSONArray("items")), view.optLong("now"));
    }

    /** the account's draft as the last answer said (the text typed last on any device, "" = none); null when no answer had one */
    static synchronized String remoteDraft() {
        return draftKnown ? draftText : null;
    }

    /** the draft goes up (k: the list it was typed for; "" clears it) */
    static JSONObject draft(Context c, int k, String text) throws Exception {
        return Account.request(c, Account.ensure(c), "noteDraft", new JSONArray().put(k).put(text), 30000);
    }

    /** a copy of the last list of this account, null when none was seen yet */
    static List<Item> remembered(Context c) {
        String device = Account.device(c);
        synchronized (Notes.class) {
            if (last == null || !lastFor.equals(device)) {
                last = null;
                loadSaved(c, device);
            }
            if (last == null) return null;
            List<Item> out = new ArrayList<>();
            for (Item it : last) out.add(it.copy());
            return out;
        }
    }

    /** the server's clock now (ms), as far as the last answer told */
    static synchronized long serverNow() {
        return System.currentTimeMillis() + lastOffset;
    }

    /** the sheet that wants to hear of a new list (main thread); null when it closes */
    static void watch(Runnable r) {
        watcher = r;
    }

    static boolean watching(Runnable r) {
        return watcher == r;
    }

    /* ------------------------------------------------------------ the reminder chips */

    static final int R_NONE = 0, R_30 = 1, R_60 = 2, R_180 = 3, R_MORNING = 4, R_PICK = 5;

    /** the moment (ms) a reminder chip means, 0 for none; pick = minutes after midnight of the picked time (R_PICK) */
    static long chipDue(int chip, int pick, long nowMs) {
        long minute = nowMs - nowMs % 60000L;
        switch (chip) {
            case R_30: return minute + 30 * 60000L;
            case R_60: return minute + 60 * 60000L;
            case R_180: return minute + 180 * 60000L;
            case R_MORNING: {   // 내일 9:00
                Calendar cal = Calendar.getInstance();
                cal.setTimeInMillis(nowMs);
                cal.add(Calendar.DAY_OF_MONTH, 1);
                cal.set(Calendar.HOUR_OF_DAY, 9);
                cal.set(Calendar.MINUTE, 0);
                cal.set(Calendar.SECOND, 0);
                cal.set(Calendar.MILLISECOND, 0);
                return cal.getTimeInMillis();
            }
            case R_PICK: return pick < 0 ? 0 : clockDue(pick, nowMs);
            default: return 0;
        }
    }

    /** the next time the clock shows minuteOfDay (ms); the same minute right now counts as tomorrow (the PC's nc_parse_time) */
    static long clockDue(int minuteOfDay, long nowMs) {
        Calendar cal = Calendar.getInstance();
        cal.setTimeInMillis(nowMs);
        cal.set(Calendar.SECOND, 0);
        cal.set(Calendar.MILLISECOND, 0);
        int local = cal.get(Calendar.HOUR_OF_DAY) * 60 + cal.get(Calendar.MINUTE);
        cal.set(Calendar.HOUR_OF_DAY, minuteOfDay / 60);
        cal.set(Calendar.MINUTE, minuteOfDay % 60);
        if (minuteOfDay <= local) cal.add(Calendar.DAY_OF_MONTH, 1);
        return cal.getTimeInMillis();
    }

    /** a time for the list and the chips: "오늘 15:30", "내일 9:00", "어제 22:10", else the date in the language's own order */
    static String when(long ms, long nowMs) {
        Calendar a = Calendar.getInstance(), b = Calendar.getInstance();
        a.setTimeInMillis(ms);
        b.setTimeInMillis(nowMs);
        String hm = String.format(Locale.ROOT, "%d:%02d", a.get(Calendar.HOUR_OF_DAY), a.get(Calendar.MINUTE));
        Calendar d = (Calendar) b.clone();
        d.add(Calendar.DAY_OF_MONTH, 1);
        if (sameDay(a, b)) return Tx.t("NT_TODAY", hm);
        if (sameDay(a, d)) return Tx.t("NT_TOMORROW", hm);
        d.add(Calendar.DAY_OF_MONTH, -2);
        if (sameDay(a, d)) return Tx.t("NT_YESTERDAY", hm);
        Locale loc = new Locale(Tx.code());
        String pattern = android.text.format.DateFormat.getBestDateTimePattern(loc,
                a.get(Calendar.YEAR) == b.get(Calendar.YEAR) ? "MMMd" : "yMMMd");
        return new java.text.SimpleDateFormat(pattern, loc).format(new java.util.Date(ms)) + " " + hm;
    }

    private static boolean sameDay(Calendar a, Calendar b) {
        return a.get(Calendar.YEAR) == b.get(Calendar.YEAR) && a.get(Calendar.DAY_OF_YEAR) == b.get(Calendar.DAY_OF_YEAR);
    }

    /* ------------------------------------------------------------ the calls */

    /** a note's id, chosen on the phone ("n" + 8 lowercase hex): the server stores the note under it, so an add that is sent twice
     *  is one note */
    static String newNoteId() {
        byte[] b = new byte[4];
        new SecureRandom().nextBytes(b);
        StringBuilder sb = new StringBuilder("n");
        for (byte x : b) sb.append(String.format(Locale.ROOT, "%02x", x & 0xff));
        return sb.toString();
    }

    /** a request id (8-64 of A-Z a-z 0-9 _ -): one per change the user starts, kept until the server answers */
    static String newRequest() {
        return "ph" + UUID.randomUUID().toString().replace("-", "").substring(0, 24);
    }

    /** the account's notes ({now, seq, max, items}) */
    static JSONObject view(Context c) throws Exception {
        return Account.request(c, Account.ensure(c), "notes", new JSONArray(), 30000);
    }

    /** k: 0 = 할 일, 1 = 메모장 */
    static JSONObject add(Context c, String req, String text, long due, String id, int k) throws Exception {
        return add(c, req, text, due, id, k, 0, 0);
    }

    /** pin / colour: sent only when set, so an older server sees today's call */
    static JSONObject add(Context c, String req, String text, long due, String id, int k, int pin, int colour) throws Exception {
        JSONArray a = new JSONArray().put(req).put(text).put(due).put(id).put(k);
        if (pin == 1 || colour != 0) a.put(pin == 1 ? 1 : 0).put(colour);
        return Account.request(c, Account.ensure(c), "noteAdd", a, 30000);
    }

    /** patch: {done: 1 / 0}, {seen: 1}, {due: ms}, {text: ...}, {after: id} (move right after that note; "" = to the top), {k: 0 / 1} */
    static JSONObject set(Context c, String req, String id, JSONObject patch) throws Exception {
        return Account.request(c, Account.ensure(c), "noteSet", new JSONArray().put(req).put(id).put(patch), 30000);
    }

    /** the archive ({now, max, items}, the latest first); only a server with feat >= 2 has it */
    static JSONObject arcView(Context c) throws Exception {
        return Account.request(c, Account.ensure(c), "noteArc", new JSONArray(), 30000);
    }

    private static List<Item> arcLast = new ArrayList<>();   // the archive as the last read said (the restore shows its note at once)

    static synchronized void rememberArc(List<Item> items) {
        arcLast = new ArrayList<>();
        for (Item it : items) arcLast.add(it.copy());
    }

    /** a note that was just archived here: kept so that 실행 취소 can bring it back before the archive has been read */
    static synchronized void arcHold(Item it) {
        for (int i = arcLast.size() - 1; i >= 0; i--) if (arcLast.get(i).id.equals(it.id)) arcLast.remove(i);
        arcLast.add(0, it.copy());
    }

    static synchronized Item arcFind(String id) {
        for (Item it : arcLast) if (it.id.equals(id)) return it.copy();
        return null;
    }

    static JSONObject del(Context c, String req, String id) throws Exception {
        return Account.request(c, Account.ensure(c), "noteDel", new JSONArray().put(req).put(id), 30000);
    }

    /** the server said the note is not there (deleted on another device or the web page) */
    static boolean gone(Exception e) {
        return String.valueOf(e.getMessage()).startsWith("not_found:");
    }

    /** what to tell the user about a failed call: the server's own words for a note it refused (full, too long, too many changes),
     *  in the language the call asked for; else the connection or sign-in message */
    static String problem(Exception e) {
        String m = String.valueOf(e.getMessage());
        int colon = m.indexOf(": ");
        if (colon > 0 && colon + 2 < m.length() && (m.startsWith("invalid_argument:") || m.startsWith("busy:")))
            return m.substring(colon + 2);
        if (gone(e)) return Tx.t("NT_GONE");
        return Account.message(e);
    }
}
