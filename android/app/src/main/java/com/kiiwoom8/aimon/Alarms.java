package com.kiiwoom8.aimon;

import android.app.AlarmManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.drawable.Icon;
import android.os.Build;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Locale;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/* 알람 module, the phone's half (docs/SERVER.md "알람", docs/ANDROID.md "알람"). The server computes every ring time (repeats,
   holidays, skip-next, snooze: server/Alarms.js); the phone only rings absolute times it was given. This class holds what has no
   screen: the account's `alarms` view as the last answer had it (kept on disk, so an alarm rings with no network), the plan (the
   next time to ring, the ones too late), the AlarmManager entries, and the answers to the server (alarmDone, kept and retried
   until the server has them). The ring itself is AlarmRing (a foreground service) with AlarmActivity over the lock screen;
   AlarmReceiver is where AlarmManager, the boot and the notification buttons arrive.

   Time: every fire is the server's clock (ms). The view's `now` against this phone's clock gives the offset kept with it; an
   alarm is set for fire - offset (a fire is the true instant: it is shown and dated as it is, never minus the offset).
   Rules (the design memo): a fire up to 10 min late rings, 10-60 min late shows one card
   "놓친 알람" and answers `missed`, older is the server's to drop. A fire this phone has rung, snoozed or missed is remembered
   (`handled`), so no fire rings twice here. Nothing here runs on the main thread except the arithmetic, the cache and the
   AlarmManager calls. */
final class Alarms {
    private Alarms() {}

    static final long RING_LATE_MS = 10 * 60000L;       // a fire up to this late still rings
    static final long MISSED_LATE_MS = 60 * 60000L;     // later than RING_LATE_MS and up to this: one 놓친 알람 card
    static final long HARD_START_MS = 24 * 3600000L;    // a hard ring is started for a fire up to this old (one that is rung goes on with no limit); an older one is a local 놓친 알람
    static final long WATCH_MS = 2 * 60000L;            // while a hard ring goes the view is read at least this often, so a killed ring is started again
    static final long REFRESH_MS = 60 * 60000L;         // the view is read again at least this often (an alarm set on a PC at night)
    static final long SAME_MS = 10000L;                 // two fires of one alarm this close are one ring (a snooze the phone and the server timed with the same press time); a 30 s timer restarted must ring
    static final int MAX_AUTO = 3;                      // an unanswered ring snoozes this many times, then it is missed (server/Alarms.js)
    // 잠결 끄기 방지 (`guard`, docs/ANDROID.md; server/Alarms.js has the same numbers)
    static final long GUARD_LOCK_MS = 8 * 3600000L;     // a guard alarm this close to its ring is changed or turned off only with the sums
    static final long CHECK_MS = 7 * 60000L;            // a stop of a guard ring is followed by an awake check: it rings again this long after
    static final long CHECK_ASK_MS = 2 * 60000L;        // 일어났어요? is asked this long before that ring
    private static final long CHECK_ACCEPT_MS = 125000L;   // 깼어요 is taken from this long before it
    static final int MAX_CHECK = 3;                     // after the stop of the third check's ring it is over
    private static final long BUSY_AHEAD_MS = 30 * 60000L;   // no update install this close before a ring

    static final String CHANNEL_MISSED = "alarm_missed", CHANNEL_UPCOMING = "alarm_upcoming2";
    private static final int MISSED_NOTE = 7410;
    private static final long UNSKIP_LATE_MS = 30000L;   // 되돌리기 only while the ring is further ahead than this
    private static final int NOTE_UPCOMING = 7450, NOTE_SKIPPED = 7451, NOTE_SNOOZE = 7452, NOTE_CHECK = 7453;   // clear of the missed cards (7410-7449)
    private static final int RC_FIRE = 7400, RC_REFRESH = 7401, RC_SHOW = 7402, RC_UPCOMING = 7403, RC_SKIP = 7425, RC_OPEN = 7426, RC_UNSKIP = 7428, RC_OFF = 7429, RC_ON = 7430, RC_SNZ_STOP = 7431, RC_CHECK = 7433, RC_AWAKE = 7435;
    static final long NOTICE_EARLY_MS = 60000L;         // a wake this much before the notice time still shows it
    static final long NOTICE_LATE_MS = 30000L;          // a notice is not shown later than this before its ring

    /* ------------------------------------------------------------ the view */

    /** one alarm or timer as the `alarms` answer has it; fires = the next real ring times (ms, the server's clock) */
    static final class Item {
        String id = "", kind = "alarm", label = "", dev = "auto", t = "";
        boolean on = true, rise = true;
        int snz = 5, autos, days;
        long[] fires = new long[0];
        int hol, hard, pre = 30;     // hard: 0 normal, 1 rings until stopped, 2 until a problem is solved; pre: minutes of the upcoming notice (0, 15, 30, 60, 120)
        long at, live, skip, snooze; // snooze: the 다시 알림 time (no upcoming notice for it); at: a one-time alarm's time; live: the hard ring still unanswered (0 = none); skip: the ring left out
        double mins;                 // a timer's length
        long off;                    // 오늘 끄기: the alarms of the account are silent until this server ms (0 = not off); a copy of the view's `off`, so nextRing knows it
        long pause;                  // 기간 정해 끄기: this repeating alarm is silent until this server ms (0 = not paused), then rings again by itself
        long[] skips = new long[0];  // every ring left out one by one (오늘만 끄기) and still ahead, ascending; `skip` is the first
        long[] base = new long[0];   // while it is paused or 오늘 끄기 is on: its next rings without them (다시 켜기 works offline)
        TonePart tone;               // null uses the system alarm sound
        int guard, chk;              // guard 1: 잠결 끄기 방지 (hard is 2 then); chk: the awake check waiting at `snooze` (1-3, 0 = none)
        String act = "", actby = ""; // the last answer, when it was pressed (actw) and the device that gave it
        long actw;

        Item copy() {
            Item o = new Item();
            o.id = id; o.kind = kind; o.label = label; o.dev = dev; o.t = t; o.on = on; o.rise = rise; o.snz = snz; o.autos = autos;
            o.days = days; o.fires = fires.clone(); o.hol = hol; o.hard = hard; o.pre = pre; o.at = at; o.live = live; o.skip = skip; o.snooze = snooze; o.mins = mins; o.tone = tone; o.off = off;
            o.pause = pause; o.base = base.clone(); o.skips = skips.clone();
            o.guard = guard; o.chk = chk; o.act = act; o.actw = actw; o.actby = actby;
            return o;
        }

        boolean timer() { return "timer".equals(kind); }

        boolean hard() { return hard > 0; }

        /** 오늘만 끄기 left this ring out */
        boolean skipped(long at) { return at > 0 && (at == skip || has(skips, at)); }

        /** a hard fire nobody answered for over a day: this phone no longer starts it, the list offers 끄기 */
        boolean forgotten(long serverNow) { return hard() && on && live > 0 && serverNow - live > HARD_START_MS; }

        /** this phone rings it: switched on, and not named for the PC alone */
        boolean phoneRings() { return on && !"pc".equals(dev); }
    }

    /** Validated content-addressed audio and the selected [start,end) in milliseconds. */
    static final class TonePart {
        final String key, name;
        final long start, end;
        private TonePart(String key, String name, long start, long end) {
            this.key = key; this.name = name; this.start = start; this.end = end;
        }
        static TonePart parse(JSONObject o) {
            if (o == null) return null;
            String key = o.optString("k"), name = o.optString("n");
            long start = o.optLong("s", -1), end = o.optLong("e", -1);
            if (!key.matches("[0-9a-f]{64}") || name.isEmpty() || start < 0 || end <= start || end - start > 180000L) return null;
            return new TonePart(key, name, start, end);
        }
    }

    static final class View {
        long now, seq;
        long off;                          // 오늘 끄기: all alarms silent until this server ms (the next local 0:00), 0 = not off
        long offset;                       // the server's clock minus this phone's (ms)
        List<Item> items = new ArrayList<>();

        Item find(String id) {
            for (Item it : items) if (it.id.equals(id)) return it;
            return null;
        }
    }

    /** The times this item rings: its fires; a hard one that is live also rings its live fire (`fires` keeps only the last hour, `live`
     *  has no limit), and the fires before the live one need no answer (a newer time went live while the older still rang). */
    static long[] times(Item it) {
        if (!it.hard() || it.live <= 0) return it.fires;
        long[] out = new long[it.fires.length + 1];
        int n = 0;
        boolean has = false;
        for (long f : it.fires) {
            if (f < it.live - SAME_MS) continue;
            if (Math.abs(f - it.live) <= SAME_MS) has = true;
            out[n++] = f;
        }
        if (!has) out[n++] = it.live;
        long[] r = java.util.Arrays.copyOf(out, n);
        java.util.Arrays.sort(r);
        return r;
    }

    /** one ring time of one item */
    static final class Fire {
        final Item item;
        final long at;                     // the server's ms
        Fire(Item item, long at) { this.item = item; this.at = at; }
    }

    static boolean moduleOn(Context c) {
        return (AlarmBoot.locked(c) || Account.signedIn(c)) && Account.modules(c).optInt("alarm", 1) != 0;   // locked: the copy of AlarmBoot has no key
    }

    /** the module setting `alarm_slide` (account `modules`, default on): the ringing screen is turned off by a slide, else by a tap */
    static boolean slideOn(Context c) {
        Object o = Account.modules(c).opt("alarm_slide");
        if (o == null || o == JSONObject.NULL) return true;
        if (o instanceof Boolean) return (Boolean) o;
        if (o instanceof Number) return ((Number) o).intValue() != 0;
        String s = String.valueOf(o).trim();
        return !(s.equals("0") || s.equalsIgnoreCase("false") || s.equalsIgnoreCase("off"));
    }

    static View parse(JSONObject v, long offset) {
        View out = new View();
        out.now = v.optLong("now");
        out.seq = v.optLong("seq");
        out.off = v.optLong("off") > out.now ? v.optLong("off") : 0;
        out.offset = offset;
        JSONArray a = v.optJSONArray("items");
        for (int i = 0; a != null && i < a.length(); i++) {
            JSONObject o = a.optJSONObject(i);
            if (o == null || o.optString("id").isEmpty()) continue;
            Item it = new Item();
            it.id = o.optString("id");
            it.kind = "timer".equals(o.optString("kind")) ? "timer" : "alarm";
            it.label = o.optString("label");
            it.tone = TonePart.parse(o.optJSONObject("tone"));
            it.dev = o.optString("dev", "auto");
            it.t = o.optString("t");
            it.on = o.optInt("on", 1) != 0;
            it.rise = o.optInt("rise", 1) != 0;
            it.snz = Math.max(1, Math.min(60, o.optInt("snz", 5)));
            it.autos = Math.max(0, o.optInt("autos"));
            it.days = Math.max(0, o.optInt("days"));
            it.hol = o.optInt("hol");
            it.hard = Math.max(0, Math.min(2, o.optInt("hard")));
            it.guard = "alarm".equals(it.kind) && o.optInt("guard") != 0 ? 1 : 0;
            it.chk = Math.max(0, o.optInt("chk"));
            it.act = o.optString("act");
            it.actw = o.optLong("actw");
            it.actby = o.optString("actby");
            it.pre = o.has("pre") ? o.optInt("pre") : 30;
            it.at = o.optLong("at");
            it.live = o.optLong("live");
            it.skip = o.optLong("skip");
            it.skips = o.has("skips") ? longs(o.optJSONArray("skips")) : it.skip > 0 ? new long[]{it.skip} : it.skips;
            it.snooze = o.optLong("snooze");
            it.mins = o.optDouble("mins", 0);
            it.fires = longs(o.optJSONArray("fires"));
            it.base = longs(o.optJSONArray("base"));
            it.pause = o.optLong("pause") > out.now ? o.optLong("pause") : 0;
            it.off = out.off;
            out.items.add(it);
        }
        return out;
    }

    private static long[] longs(JSONArray a) {
        long[] out = new long[a == null ? 0 : a.length()];
        int n = 0;
        for (int i = 0; i < out.length; i++) if (a.optLong(i) > 0) out[n++] = a.optLong(i);
        return java.util.Arrays.copyOf(out, n);
    }

    /** the last view this phone had (null before the first answer); the cache is the account's, so another sign-in never sees it */
    static synchronized View cached(Context c) {
        SharedPreferences p = Account.cache(c);
        String raw = p.getString("alarmsView", "");
        if (raw.isEmpty()) return null;
        try {
            return parse(new JSONObject(raw), p.getLong("alarmsOff", 0));
        } catch (Exception e) {
            return null;
        }
    }

    /** an answer of the server (the `alarms` view, or what a write returned) kept as the view; false when an older one */
    static boolean store(Context c, JSONObject v) {
        return store(c, Account.current(c), v);
    }

    /** the same, only when the phone is still signed in as `owner`, who asked: an answer for account A is never kept in B's cache */
    static synchronized boolean store(Context c, Account.Id owner, JSONObject v) {
        if (v == null || !v.has("items") || !Account.signedIn(c) || !Account.owns(c, owner)) return false;
        SharedPreferences p = Account.cache(c);
        if (v.optLong("seq") < p.getLong("alarmsSeq", 0)) return false;
        long now = v.optLong("now");
        p.edit().putString("alarmsView", v.toString()).putLong("alarmsSeq", v.optLong("seq"))
                .putLong("alarmsOff", now > 0 ? now - System.currentTimeMillis() : p.getLong("alarmsOff", 0)).apply();
        replayOutbox(c);   // the answers that wait still show (a snooze rings again, a stopped timer stays gone) on what the server just said
        AlarmToneCache.prefetch(c);
        Runnable w = watcher;
        if (w != null) MAIN.post(w);   // the open editor draws it
        return true;
    }

    /** the waiting answers put onto the kept view again, once each (editLocal does nothing a view already shows) */
    private static synchronized void replayOutbox(Context c) {
        JSONArray a = outbox(c);
        for (int i = 0; i < a.length(); i++) {
            JSONObject e = a.optJSONObject(i);
            if (e == null) continue;
            if (e.has("fn")) quietLocal(c, e.optString("fn"), e.optJSONObject("arg"), e.optLong("w"));
            else editLocal(c, e.optString("id"), e.optLong("at"), e.optLong("w"), e.optString("act"), e.optInt("mins"));
        }
    }

    /** the emulator test (AlarmTest) runs with no network: every call fails as an offline phone's does */
    static volatile boolean offline;

    /** one call with one object argument (the alarm calls take `{req, ...}`) */
    static JSONObject call(Context c, String fn, JSONObject arg, int timeoutMs) throws Exception {
        return call(c, Account.ensure(c), fn, arg, timeoutMs);
    }

    /** the same as `owner`, who asked (taken when the user tapped, not when the worker runs); refused when the phone is another account's by now */
    static JSONObject call(Context c, Account.Id owner, String fn, JSONObject arg, int timeoutMs) throws Exception {
        if (offline) throw new java.io.IOException("offline");
        if (!Account.owns(c, owner)) throw new java.io.IOException("login: the account changed");
        return Account.request(c, owner, fn, arg == null ? new JSONArray() : new JSONArray().put(arg), timeoutMs);
    }

    /** reads the view from the server and keeps it (any thread but main) */
    static View fetch(Context c, int timeoutMs) throws Exception {
        Account.Id owner = Account.ensure(c);
        if (outboxSize(c) > 0) flush(c);   // what waits goes first: the answer then has it
        store(c, owner, call(c, owner, "alarms", null, timeoutMs));
        return Account.owns(c, owner) ? cached(c) : null;
    }

    /* ------------------------------------------------------------ the phone's own editor (ClockActivity) */

    private static final android.os.Handler MAIN = new android.os.Handler(android.os.Looper.getMainLooper());
    private static volatile Runnable watcher;   // the open editor: a view came in (posted to the main thread)

    static void watch(Runnable r) { watcher = r; }

    static boolean watching(Runnable r) { return watcher == r; }

    /** the answer of one change: error is null when the server took it, else the reason to show (main thread) */
    interface Done { void done(String error); }

    /** One change from the phone's own editor (alarmAdd, alarmSet, alarmDel; the argument carries its `req`): sent on the worker
     *  thread, its answer (the whole view) kept and set in AlarmManager, then `cb` on the main thread. The editor shows the change
     *  before, and takes it back when the error comes. */
    static void change(Context c, String fn, JSONObject arg, Done cb) {
        change(c, Account.current(c), fn, arg, cb);
    }

    static void change(Context c, Account.Id owner, String fn, JSONObject arg, Done cb) {
        final Context app = c.getApplicationContext();
        NET.execute(() -> {
            String error = null;
            try {
                if (owner == null) throw new java.io.IOException("login: sign in with Google first");
                if (outboxSize(app) > 0) flush(app);   // in the order it was pressed
                JSONObject v = call(app, owner, fn, arg, 20000);
                store(app, owner, v);   // a refusal (`stored: false`) carries the server's state: the view takes it, and the editor takes its change back
                schedule(app);
                error = notStored(v);
            } catch (Exception e) {
                error = reason(e);
            }
            final String result = error;
            MAIN.post(() -> cb.done(result));
        });
    }

    /** the answer says the server did not store the change (`stored: false`, with a reason such as `stale` or `mission`; a repeat has `repeat: true` and no `stored`): the words, else null */
    static String notStored(JSONObject v) {
        if (v == null || !v.has("stored") || v.optBoolean("stored", true)) return null;
        String reason = v.optString("reason");   // "guard": a 잠결 끄기 방지 alarm that is about to ring
        return "mission".equals(reason) || "guard".equals(reason) ? Tx.t("AL_NEEDS_SUMS") : Tx.t("AL_CHANGE_STALE");
    }

    /** why a call failed, in words: the server's own sentence for a refusal (the 31st alarm), else the connection's */
    static String reason(Exception e) {
        String m = String.valueOf(e.getMessage());
        int colon = m.indexOf(": ");
        if ((m.startsWith("invalid_argument:") || m.startsWith("busy:")) && colon > 0 && m.length() > colon + 2) return m.substring(colon + 2);
        return Account.message(e);
    }

    /** What a patch of the editor does to a copy of an item, as the server will do it (its answer then replaces the copy). A
     *  change of when it rings drops the fires, which are the server's: the editor works the next time out with `nextRing`. */
    static void applyLocal(Item it, JSONObject p, long offset) {
        if (p.has("label")) it.label = p.optString("label");
        if (p.has("tone")) it.tone = TonePart.parse(p.optJSONObject("tone"));
        if (p.has("dev")) it.dev = p.optString("dev", it.dev);
        if (p.has("hard")) {
            it.hard = Math.max(0, Math.min(2, p.optInt("hard")));
            if (it.hard < 2) it.guard = 0;   // 잠결 끄기 방지 is a sums alarm: an easier one is without it
        }
        if (p.has("guard")) {
            it.guard = p.optInt("guard") != 0 && !it.timer() ? 1 : 0;
            if (it.guard == 1) it.hard = 2;
        }
        if (p.has("pre")) it.pre = p.optInt("pre");
        if (p.has("rise")) it.rise = p.optInt("rise") != 0;
        if (p.has("snz")) it.snz = Math.max(1, Math.min(60, p.optInt("snz")));
        if (p.has("hol")) it.hol = p.optInt("hol");
        boolean moved = false;
        if (p.has("t")) { it.t = p.optString("t"); moved = true; }
        if (p.has("days")) { it.days = Math.max(0, p.optInt("days")); moved = true; }
        if (p.has("on")) { it.on = p.optInt("on") != 0; moved = true; }
        if (moved) { it.fires = new long[0]; it.base = new long[0]; it.skip = 0; it.skips = new long[0]; it.pause = 0; it.live = 0; it.snooze = 0; it.chk = 0; if (it.days != 0) it.at = 0; }
        if (p.has("skipNext") && !it.timer()) {
            long now = System.currentTimeMillis();
            if (it.days == 0) it.on = p.optInt("skipNext") == 0 ? it.on || it.at > now + offset : false;
            else if (p.optInt("skipNext") == 0) {
                it.fires = longs(merged(it.fires, it.skips, 0));
                it.skip = 0; it.skips = new long[0];
            } else {
                it.skips = longs(merged(it.skips, new long[]{nextRing(it, offset, now)}, now + offset));
                it.skip = it.skips.length > 0 ? it.skips[0] : 0;
            }
        }
    }

    /** The next time this item rings (the server's ms), 0 = never: from the server's fires while it has them, else worked out from
     *  its time and days in this phone's zone (the editor sends its zone with every alarm it adds or changes). */
    static long nextRing(Item it, long offset, long localNow) {
        if (!it.on) return 0;
        long serverNow = localNow + offset;
        for (long f : it.fires) if (f >= serverNow && !it.skipped(f) && !silenced(it, f)) return f;
        if (it.fires.length > 0) return 0;   // the server counted them: none is left
        if (it.timer() || it.t.length() != 5) return it.at > serverNow && !silenced(it, it.at) ? it.at : 0;
        int h, m;
        try { h = Integer.parseInt(it.t.substring(0, 2)); m = Integer.parseInt(it.t.substring(3)); } catch (NumberFormatException e) { return 0; }
        java.util.Calendar cal = java.util.Calendar.getInstance();
        for (int n = 0; n < 8; n++) {
            cal.setTimeInMillis(serverNow);
            cal.add(java.util.Calendar.DAY_OF_MONTH, n);
            cal.set(java.util.Calendar.HOUR_OF_DAY, h);
            cal.set(java.util.Calendar.MINUTE, m);
            cal.set(java.util.Calendar.SECOND, 0);
            cal.set(java.util.Calendar.MILLISECOND, 0);
            int dow = (cal.get(java.util.Calendar.DAY_OF_WEEK) + 5) % 7;   // Monday 0 .. Sunday 6, as the server's `days` bits
            long ms = cal.getTimeInMillis();
            if (ms > serverNow && !it.skipped(ms) && !silenced(it, ms) && (it.days == 0 || (it.days >> dow & 1) != 0)) return ms;
        }
        return 0;
    }

    /** 오늘 끄기 or the alarm's own pause holds this ring back: an alarm (never a timer) whose ring is before the end of the window */
    private static boolean silenced(Item it, long ms) {
        return !it.timer() && ms < Math.max(it.guard == 1 ? 0 : it.off, it.pause);   // 오늘 끄기 does not hold a 잠결 끄기 방지 ring (the server's fires say which are out)
    }

    /** the next local 0:00 as a server ms (the window of 오늘 끄기 ends there; the server works it out the same way from the zone we send) */
    static long nextMidnight(long localNow, long offset) {
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.setTimeInMillis(localNow + offset);
        cal.set(java.util.Calendar.HOUR_OF_DAY, 0);
        cal.set(java.util.Calendar.MINUTE, 0);
        cal.set(java.util.Calendar.SECOND, 0);
        cal.set(java.util.Calendar.MILLISECOND, 0);
        cal.add(java.util.Calendar.DAY_OF_MONTH, 1);
        return cal.getTimeInMillis();
    }

    /** until when the alarms are off today (the server's ms), 0 when they are not */
    static long offUntil(View v, long localNow) {
        return v != null && v.off > localNow + v.offset ? v.off : 0;
    }

    /** 오늘 끄기 is offered only for a ring that is today on this phone's clock, and while the alarms are not off already */
    static boolean offAllowed(View v, long at, long localNow) {
        if (v == null || offUntil(v, localNow) != 0) return false;
        java.util.Calendar a = java.util.Calendar.getInstance(), b = java.util.Calendar.getInstance();
        a.setTimeInMillis(at);
        b.setTimeInMillis(localNow + v.offset);
        return a.get(java.util.Calendar.YEAR) == b.get(java.util.Calendar.YEAR) && a.get(java.util.Calendar.DAY_OF_YEAR) == b.get(java.util.Calendar.DAY_OF_YEAR);
    }

    /** What the call `alarmOff` does to a copy of an item, as the server will do it (its answer then replaces the copy): the rings before
     *  `until` are gone (`until` 0 = back on; the rings left out come back with the server's answer). */
    static void applyOff(Item it, long until) {
        if (it.timer()) return;
        it.off = until;
        if (until > 0) {
            long[] keep = new long[it.fires.length];
            int n = 0;
            for (long f : it.fires) if (f >= until) keep[n++] = f;
            it.fires = java.util.Arrays.copyOf(keep, n);
        }
    }

    /** the argument of `alarmOff`: `on` 1 = off for today (it names no day, so it never shortens a longer window), 0 = back on */
    static JSONObject offArg(boolean on) throws org.json.JSONException {
        return new JSONObject().put("req", Notes.newRequest()).put("on", on ? 1 : 0).put("tz", java.util.TimeZone.getDefault().getID());
    }

    /* ------------------------------------------------------------ the quiet changes: 오늘만 끄기, 기간 정해 끄기, 오늘 끄기 and their 되돌리기.
       Each is one call argument (skipArg, unskipArg, pauseArg, offArg, onArg) given to `quiet`: the kept view changes and AlarmManager is set at
       once, with or without a network, and the call waits in the outbox until the server took it. */

    /** the day `plus` days from today on this phone's clock, as the server takes it ('YYYY-MM-DD'): the first day it rings again */
    static String dayKey(long localNow, int plus) {
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.setTimeInMillis(localNow);
        cal.add(java.util.Calendar.DAY_OF_MONTH, plus);
        return String.format(Locale.ROOT, "%04d-%02d-%02d", cal.get(java.util.Calendar.YEAR), cal.get(java.util.Calendar.MONTH) + 1, cal.get(java.util.Calendar.DAY_OF_MONTH));
    }

    /** 0:00 of that day in this phone's zone (a server ms: the true instant); 0 when it is no date */
    static long dayStart(String key) {
        if (key == null || !key.matches("\\d{4}-\\d\\d-\\d\\d")) return 0;
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.clear();
        cal.set(Integer.parseInt(key.substring(0, 4)), Integer.parseInt(key.substring(5, 7)) - 1, Integer.parseInt(key.substring(8)));
        return cal.getTimeInMillis();
    }

    /** all alarms off until 0:00 of the day `to` (dayKey), "" = back on */
    static JSONObject offArg(String to) throws org.json.JSONException {
        return to.isEmpty() ? offArg(false) : offArg(true).put("to", to);
    }

    /** 기간 정해 끄기 of one repeating alarm until 0:00 of the day `to` (dayKey), "" = 다시 켜기 */
    static JSONObject pauseArg(String id, String to) throws org.json.JSONException {
        return new JSONObject().put("req", Notes.newRequest()).put("id", id).put("tz", java.util.TimeZone.getDefault().getID())
                .put("patch", new JSONObject().put("pauseTo", to));
    }

    /** 되돌리기 of skipArg for the ring at `at` (0 = every ring left out). A one-time alarm too: it is on again only while its time is ahead */
    static JSONObject unskipArg(String id, long at) throws org.json.JSONException {
        JSONObject patch = new JSONObject().put("skipNext", 0);
        if (at > 0) patch.put("skipAt", at);
        return new JSONObject().put("req", Notes.newRequest()).put("id", id).put("tz", java.util.TimeZone.getDefault().getID()).put("patch", patch);
    }

    /** the switch of an alarm, as a quiet change (offline too) */
    static JSONObject onArg(String id, boolean on) throws org.json.JSONException {
        return new JSONObject().put("req", Notes.newRequest()).put("id", id).put("tz", java.util.TimeZone.getDefault().getID())
                .put("patch", new JSONObject().put("on", on ? 1 : 0));
    }

    /** One quiet change, done at once (any thread): the kept view takes it, AlarmManager is set again, the call goes out when it can. False
     *  when the kept view cannot take it (the alarm is gone, that ring is no longer the next): nothing is changed or sent. A refusal of the
     *  server that comes later puts its view back and says so (quietRefused). `w`, the time of the press, goes with the call: the change
     *  counts from then, however late it arrives. */
    static boolean quiet(Context c, String fn, JSONObject arg) {
        final Context app = c.getApplicationContext();
        synchronized (Alarms.class) {
            long w = System.currentTimeMillis() + offsetOf(app);
            if (!quietLocal(app, fn, arg, w)) return false;
            try {
                arg.put("w", w);
                outboxPut(app, outbox(app).put(new JSONObject().put("req", arg.getString("req")).put("fn", fn).put("arg", arg).put("w", w)));
            } catch (org.json.JSONException e) { return false; }
        }
        Runnable w2 = watcher;
        if (w2 != null) MAIN.post(w2);
        schedule(app);
        NET.execute(() -> flush(app));
        return true;
    }

    /** `quiet` on the kept view; also what replayOutbox puts onto a newer one. `w` = when it was pressed (the server's ms). A change the view
     *  has already is no change. */
    private static synchronized boolean quietLocal(Context c, String fn, JSONObject arg, long w) {
        SharedPreferences p = Account.cache(c);
        try {
            JSONObject v = new JSONObject(p.getString("alarmsView", ""));
            if (!quietView(v, fn, arg, w - offsetOf(c), offsetOf(c))) return false;
            p.edit().putString("alarmsView", v.toString()).apply();
            return true;
        } catch (Exception e) { return false; }   // no view yet
    }

    /** the change itself on the JSON of a view, as server/Alarms.js will do it (its answer then replaces this). `localNow` is when it was
     *  pressed: a ring between the press and now is left out too, or brought back. */
    static boolean quietView(JSONObject v, String fn, JSONObject arg, long localNow, long offset) throws org.json.JSONException {
        long now = localNow + offset, off = v.optLong("off") > now ? v.optLong("off") : 0;
        java.util.TimeZone zone = zoneOf(v);
        JSONArray items = v.optJSONArray("items");
        if (items == null) return false;
        if ("alarmOff".equals(fn)) {
            long until = arg.optInt("on") == 0 ? 0 : arg.has("to") ? dayStart(arg.optString("to")) : nextMidnight(localNow, offset);
            if (arg.optInt("on") != 0 && until <= now) return false;
            if (until > 0 && !arg.has("to") && off >= until) return true;   // 오늘 끄기 never shortens a longer window
            v.put("off", until);
            // `ps`, the presses {p, u} of 오늘 끄기: a 잠결 끄기 방지 ring goes only by them (p + 8 h < ring < u), so they are kept as the server keeps them
            JSONArray was = v.optJSONArray("ps"), presses = new JSONArray();
            for (int i = 0; was != null && i < was.length(); i++) {
                JSONObject w = was.optJSONObject(i);
                long u = w == null ? 0 : Math.min(w.optLong("u"), until);   // turned back on, or shortened
                if (u > now) presses.put(new JSONObject().put("p", w.optLong("p")).put("u", u));
            }
            if (until > now) presses.put(new JSONObject().put("p", now).put("u", until));
            v.put("ps", presses);
            for (int i = 0; i < items.length(); i++) {
                JSONObject o = items.optJSONObject(i);
                if (o != null && o.optInt("on", 1) != 0 && !"timer".equals(o.optString("kind"))) requiet(o, until, pauseOf(o, now), now, offset, zone, v.optJSONArray("ps"));
            }
            return true;
        }
        JSONObject patch = arg.optJSONObject("patch");
        for (int i = 0; patch != null && i < items.length(); i++) {
            JSONObject o = items.optJSONObject(i);
            if (o == null || !o.optString("id").equals(arg.optString("id")) || "timer".equals(o.optString("kind"))) continue;
            boolean once = o.optInt("days") == 0, on = o.optInt("on", 1) != 0;
            long pause = pauseOf(o, now), at = patch.optLong("skipAt");
            // a 잠결 끄기 방지 alarm that is about to ring is turned off only after the sums (judged at the time of the press)
            boolean less = patch.has("pauseTo") ? !patch.optString("pauseTo").isEmpty()
                    : patch.optInt("skipNext") == 1 || (patch.has("on") && patch.optInt("on") == 0);
            if (less && arg.optInt("mission") != 1 && lockedAt(o, now)) return false;
            if (patch.has("pauseTo")) {
                String to = patch.optString("pauseTo");
                long until = to.isEmpty() ? 0 : dayStart(to);
                if (once || !on || (!to.isEmpty() && until <= now)) return false;
                o.put("pause", until);
                requiet(o, off, until, now, offset, zone, v.optJSONArray("ps"));
                return true;
            }
            if (patch.optInt("skipNext") == 1) {
                long[] skips = skipsOf(o, now);
                if (once ? !on && o.optLong("at") == at : has(skips, at)) return true;   // the view has it already
                if (!on || at <= now || skips.length >= SKIPS_MAX || !has(longs(o.optJSONArray("fires")), at)) return false;
                if (once) { o.put("on", 0).put("fires", new JSONArray()).put("snooze", 0).put("live", 0); return true; }
                putSkips(o, merged(skips, new long[]{at}, now));
                requiet(o, off, pause, now, offset, zone, v.optJSONArray("ps"));
                return true;
            }
            if (patch.has("skipNext")) {   // 되돌리기: of that ring, or of all left out
                if (once) {
                    if (on) return true;
                    if (o.optLong("at") <= now) return false;   // its time went by: never another day
                    o.put("on", 1).put("fires", new JSONArray().put(o.optLong("at"))).remove("base");
                    requiet(o, off, 0, now, offset, zone, v.optJSONArray("ps"));   // silent while all alarms are off, and back with them
                    return true;
                }
                if (!on) return true;   // an alarm that is off has no ring left out
                long[] skips = skipsOf(o, now), back = new long[skips.length], keep = new long[skips.length];
                int m = 0, n = 0;
                for (long f : skips) if (at == 0 || f == at) back[m++] = f; else keep[n++] = f;
                o.put("fires", merged(longs(o.optJSONArray("fires")), java.util.Arrays.copyOf(back, m), 0));
                putSkips(o, merged(java.util.Arrays.copyOf(keep, n), new long[0], now));
                requiet(o, off, pause, now, offset, zone, v.optJSONArray("ps"));
                return true;
            }
            if (patch.has("on")) {   // the switch
                boolean want = patch.optInt("on") != 0;
                if (want == on) return true;
                o.put("on", want ? 1 : 0).put("pause", 0).put("snooze", 0).put("live", 0).put("chk", 0).put("fires", new JSONArray()).remove("base");
                putSkips(o, new JSONArray());
                if (!want) return true;
                if (once && o.optLong("at") <= now) {   // a time that went by: the next one like it, where the user is
                    long[] next = regular(o.optString("t"), 127, now + 1, 1, java.util.TimeZone.getDefault());
                    if (next.length == 0) return false;
                    o.put("at", next[0]);
                }
                if (once) o.put("fires", new JSONArray().put(o.optLong("at")));
                requiet(o, off, 0, now, offset, zone, v.optJSONArray("ps"));
                return true;
            }
            return false;
        }
        return false;
    }

    private static final int SKIPS_MAX = 16;   // server/Alarms.js ALARMS_.FIRES: as many as the server lists

    private static boolean lockedAt(JSONObject o, long now) throws org.json.JSONException {
        return guardLocked(parse(new JSONObject().put("now", now).put("items", new JSONArray().put(o)), 0).items.get(0), now);
    }

    private static long pauseOf(JSONObject o, long now) { return o.optLong("pause") > now ? o.optLong("pause") : 0; }

    private static boolean has(long[] list, long f) {
        for (long x : list) if (x == f) return true;
        return false;
    }

    /** the rings left out one by one (오늘만 끄기) that are still ahead of `now`; a view kept from before the list has `skip` alone */
    private static long[] skipsOf(JSONObject o, long now) throws org.json.JSONException {
        long[] list = o.has("skips") ? longs(o.optJSONArray("skips")) : new long[]{o.optLong("skip")};
        return longs(merged(list, new long[0], now));
    }

    private static void putSkips(JSONObject o, JSONArray list) throws org.json.JSONException {
        o.put("skips", list).put("skip", list.optLong(0));
    }

    /** the account's zone: its alarms ring by that clock, also on a trip */
    private static java.util.TimeZone zoneOf(JSONObject v) {
        String id = v.optString("tz");
        java.util.TimeZone z = java.util.TimeZone.getTimeZone(id);
        return id.isEmpty() || ("GMT".equals(z.getID()) && !"GMT".equals(id)) ? java.util.TimeZone.getDefault() : z;   // GMT: a name this phone does not know
    }

    /** the rings of one alarm after a quiet change: `base` = every coming ring we know of, `fires` = those no window holds and nobody left out.
     *  When none of them is left (a window longer than the list, or a phone offline for longer than it) the rings after it are worked out here
     *  from the time and the days, so a phone that stays offline rings when the window ends.
     *  A 잠결 끄기 방지 alarm loses to 오늘 끄기 only the rings a press in `ps` reaches: more than 8 h after it. */
    private static void requiet(JSONObject o, long off, long pause, long now, long offset, java.util.TimeZone zone, JSONArray ps) throws org.json.JSONException {
        boolean guard = o.optInt("guard") != 0;
        long until = Math.max(off, pause), snooze = o.optLong("snooze");
        long[] skips = skipsOf(o, now), fires = longs(o.optJSONArray("fires")), rang = new long[fires.length], ahead = new long[fires.length];
        int n = 0, m = 0;
        for (long f : fires) {
            if (f <= now) rang[n++] = f;                                                          // rang already: no window takes it back
            else if (snooze <= 0 || Math.abs(f - snooze) > SAME_MS) ahead[m++] = f;               // a 다시 알림 is no regular ring
        }
        // while a window is open `base` is the whole list, also once it has run out: `fires` then starts after the window
        JSONArray all = o.has("base") ? merged(longs(o.optJSONArray("base")), new long[0], now) : merged(java.util.Arrays.copyOf(ahead, m), skips, now);
        long hold = guard ? pause : until;   // what holds back a ring that goes or waits, whatever its time
        long[] every = longs(all), after = left(every, hold, skips);
        if (guard) after = unpressed(after, ps);
        if (after.length == 0 && o.optInt("days") != 0) {
            after = left(regular(o.optString("t"), o.optInt("days"), Math.max(hold, now + 1), 16, zone), hold, skips);
            if (guard) after = unpressed(after, ps);
        }
        JSONArray list = merged(java.util.Arrays.copyOf(rang, n), after, 0);
        o.put("fires", snooze > now && snooze >= hold ? merged(longs(list), new long[]{snooze}, 0) : list);
        if (o.optLong("live") > now && (o.optLong("live") < hold || has(skips, o.optLong("live")))) o.put("live", 0);
        if (until > 0) o.put("base", all); else o.remove("base");
    }

    /** the rings of a 잠결 끄기 방지 alarm that no press of 오늘 끄기 takes: a press at p until u takes those with p + 8 h < ring < u */
    private static long[] unpressed(long[] rings, JSONArray ps) {
        long[] out = new long[rings.length];
        int n = 0;
        for (long x : rings) {
            boolean taken = false;
            for (int i = 0; ps != null && i < ps.length(); i++) {
                JSONObject w = ps.optJSONObject(i);
                if (w != null && x > w.optLong("p") + GUARD_LOCK_MS && x < w.optLong("u")) taken = true;
            }
            if (!taken) out[n++] = x;
        }
        return java.util.Arrays.copyOf(out, n);
    }

    /** the rings from `until` on that nobody left out */
    private static long[] left(long[] all, long until, long[] skips) {
        long[] out = new long[all.length];
        int n = 0;
        for (long f : all) if (f >= until && !has(skips, f)) out[n++] = f;
        return java.util.Arrays.copyOf(out, n);
    }

    /** the times of both lists after `floor`, ascending, each once */
    private static JSONArray merged(long[] a, long[] b, long floor) {
        java.util.TreeSet<Long> set = new java.util.TreeSet<>();
        for (long x : a) if (x > floor) set.add(x);
        for (long x : b) if (x > floor) set.add(x);
        JSONArray out = new JSONArray();
        for (long x : set) out.put(x);
        return out;
    }

    /** the first `count` rings at `t` on the days `days`, from the server ms `from` on, on the clock of `zone` (holidays are the server's to know) */
    static long[] regular(String t, int days, long from, int count, java.util.TimeZone zone) {
        long[] out = new long[count];
        int n = 0, h, m;
        try { h = Integer.parseInt(t.substring(0, 2)); m = Integer.parseInt(t.substring(3)); } catch (RuntimeException e) { return new long[0]; }
        java.util.Calendar cal = java.util.Calendar.getInstance(zone);
        for (int d = 0; d < 400 && n < count; d++) {
            cal.setTimeInMillis(from);
            cal.add(java.util.Calendar.DAY_OF_MONTH, d);
            cal.set(java.util.Calendar.HOUR_OF_DAY, h);
            cal.set(java.util.Calendar.MINUTE, m);
            cal.set(java.util.Calendar.SECOND, 0);
            cal.set(java.util.Calendar.MILLISECOND, 0);
            int dow = (cal.get(java.util.Calendar.DAY_OF_WEEK) + 5) % 7;
            long ms = cal.getTimeInMillis();
            if (ms >= from && (days >> dow & 1) != 0) out[n++] = ms;
        }
        return java.util.Arrays.copyOf(out, n);
    }

    /** The alarm that rings next of all this account's alarms (no timer, no 다시 알림): the headline of the list. Null when none will. */
    static Fire nextAlarm(View v, long localNow) {
        Fire best = null;
        for (Item it : v == null ? new ArrayList<Item>() : v.items) {
            long at = it.timer() || !it.on ? 0 : nextRegular(it, v.offset, localNow);
            if (at > 0 && (best == null || at < best.at)) best = new Fire(it, at);
        }
        return best;
    }

    /** the offset of the server's clock from this phone's (ms) as the last view had it */
    static long offset(Context c) {
        return offsetOf(c);
    }

    /* ------------------------------------------------------------ what rang already */

    private static final int HANDLED_MAX = 60;

    private static boolean same(String id, long at, String key) {
        int sep = key.lastIndexOf('@');
        if (sep <= 0 || !key.substring(0, sep).equals(id)) return false;
        try { return Math.abs(Long.parseLong(key.substring(sep + 1)) - at) <= SAME_MS; } catch (NumberFormatException e) { return false; }
    }

    private static JSONArray handledList(Context c) {
        try { return new JSONArray(Account.cache(c).getString("alarmsHandled", "[]")); } catch (Exception e) { return new JSONArray(); }
    }

    static synchronized boolean handled(Context c, String id, long at) {
        JSONArray a = handledList(c);
        for (int i = 0; i < a.length(); i++) if (same(id, at, a.optString(i))) return true;
        return false;
    }

    /** this phone has rung, snoozed, stopped or missed that fire: it does not ring it again */
    static synchronized void markHandled(Context c, String id, long at) {
        if (handled(c, id, at)) return;
        JSONArray old = handledList(c), a = new JSONArray();
        for (int i = Math.max(0, old.length() - HANDLED_MAX + 1); i < old.length(); i++) a.put(old.optString(i));
        a.put(id + "@" + at);
        Account.cache(c).edit().putString("alarmsHandled", a.toString()).apply();
    }

    /** the server did not take the stop (a hard 2 without its mission): the fire is not answered, so it rings again */
    private static synchronized void unhandle(Context c, String id, long at) {
        JSONArray old = handledList(c), a = new JSONArray();
        for (int i = 0; i < old.length(); i++) if (!same(id, at, old.optString(i))) a.put(old.optString(i));
        Account.cache(c).edit().putString("alarmsHandled", a.toString()).apply();
    }

    /** the 놓친 알람 this phone showed for a hard fire over a day old, per (id, at): a restart does not show it again (nothing goes to the server) */
    private static synchronized boolean rememberLate(Context c, String id, long at) {
        JSONArray old;
        try { old = new JSONArray(Account.cache(c).getString("alarmsLate", "[]")); } catch (Exception e) { old = new JSONArray(); }
        for (int i = 0; i < old.length(); i++) if (same(id, at, old.optString(i))) return false;
        JSONArray a = new JSONArray();
        for (int i = Math.max(0, old.length() - HANDLED_MAX / 2 + 1); i < old.length(); i++) a.put(old.optString(i));
        a.put(id + "@" + at);
        Account.cache(c).edit().putString("alarmsLate", a.toString()).apply();
        return true;
    }

    /* ------------------------------------------------------------ the plan */

    /** the fires this phone has to ring or answer, earliest first: items it rings, fires not handled, none older than an hour */
    static List<Fire> pending(Context c, View v, long localNow) {
        List<Fire> out = new ArrayList<>();
        long server = localNow + v.offset;
        for (Item it : v.items) {
            if (!it.phoneRings()) continue;
            for (long at : times(it)) {
                if ((!it.hard() && server - at > MISSED_LATE_MS) || handled(c, it.id, at)) continue;
                out.add(new Fire(it, at));
            }
        }
        Collections.sort(out, (a, b) -> Long.compare(a.at, b.at));
        return out;
    }

    /** the fire that matches (id, at) within SAME_MS, null when the view no longer has it (stopped elsewhere, edited, deleted) */
    static Fire match(View v, String id, long at) {
        Item it = v == null ? null : v.find(id);
        if (it == null || !it.on) return null;
        Fire best = null;
        for (long f : times(it))
            if (Math.abs(f - at) <= SAME_MS && (best == null || Math.abs(f - at) < Math.abs(best.at - at))) best = new Fire(it, f);
        return best;
    }

    /* ------------------------------------------------------------ the upcoming notice */

    /** the next regular time of an alarm: not a 다시 알림 time, not the skipped one (0 = none) */
    static long nextRegular(Item it, long offset, long localNow) {
        long serverNow = localNow + offset;
        for (long f : it.fires)
            if (f > serverNow && !it.skipped(f) && !(it.snooze > 0 && Math.abs(f - it.snooze) <= SAME_MS)) return f;
        if (it.fires.length > 0) return 0;
        long n = nextRing(it, offset, localNow);
        return n > 0 && !(it.snooze > 0 && Math.abs(n - it.snooze) <= SAME_MS) ? n : 0;
    }

    private static JSONArray noticedList(Context c) {
        try { return new JSONArray(Account.cache(c).getString("alarmsNoticed", "[]")); } catch (Exception e) { return new JSONArray(); }
    }

    /** the notice of this (id, at) was shown (or is on its way): once per fire, so a refresh after it shows nothing again */
    private static synchronized boolean rememberNoticed(Context c, String id, long at) {
        JSONArray old = noticedList(c);
        for (int i = 0; i < old.length(); i++) if (same(id, at, old.optString(i))) return false;
        JSONArray a = new JSONArray();
        for (int i = Math.max(0, old.length() - HANDLED_MAX / 2 + 1); i < old.length(); i++) a.put(old.optString(i));
        a.put(id + "@" + at);
        Account.cache(c).edit().putString("alarmsNoticed", a.toString()).apply();
        return true;
    }

    private static boolean noticed(Context c, String id, long at) {
        JSONArray a = noticedList(c);
        for (int i = 0; i < a.length(); i++) if (same(id, at, a.optString(i))) return true;
        return false;
    }

    private static synchronized void forgetNoticed(Context c, String id, long at) {
        JSONArray old = noticedList(c), keep = new JSONArray();
        for (int i = 0; i < old.length(); i++)
            if (!same(id, at, old.optString(i))) keep.put(old.optString(i));
        Account.cache(c).edit().putString("alarmsNoticed", keep.toString()).apply();
    }

    /** The alarm whose notice comes first: an alarm (never a timer) this phone rings, with `pre` > 0, whose notice time (`pre` minutes
     *  before its next regular ring) is not shown yet and whose ring is still more than 30 s away. A notice time already past (the
     *  wake came late, the phone booted inside the window, the alarm was made inside it) stays pending until the ring, so any
     *  `schedule` between the time and the wake cannot lose it. Null when there is none. `at` is the fire, the notice time is at - pre minutes. */
    static Fire upcoming(Context c, View v, long localNow) {
        long server = localNow + v.offset, bestT = 0;
        Fire best = null;
        for (Item it : v.items) {
            if (it.timer() || !it.phoneRings() || it.pre <= 0) continue;
            long at = nextRegular(it, v.offset, localNow);
            if (at <= 0) continue;
            long t = at - it.pre * 60000L;
            if (at - NOTICE_LATE_MS <= server || noticed(c, it.id, at)) continue;   // the ring is here: no notice
            if (best == null || t < bestT) { best = new Fire(it, at); bestT = t; }
        }
        return best;
    }

    private static PendingIntent upcomingIntent(Context c, String id, long at) {
        Intent i = new Intent(c, AlarmReceiver.class).setAction(AlarmReceiver.UPCOMING).putExtra("id", id).putExtra("at", at);
        return PendingIntent.getBroadcast(c, RC_UPCOMING, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /** AlarmManager woke us for the notice of (id, at) (a wake may come late: it still shows while the ring is ahead) */
    static void showUpcoming(Context c, String id, long at) {
        final Context app = c.getApplicationContext();
        try {
            if (!moduleOn(app) || id == null) return;
            View v = cached(app);
            Fire f = v == null ? null : match(v, id, at);
            if (f == null || f.item.timer() || !f.item.phoneRings() || f.item.pre <= 0 || f.item.skipped(f.at)) return;
            long server = System.currentTimeMillis() + v.offset;
            long t = f.at - f.item.pre * 60000L;
            if (server < t - NOTICE_EARLY_MS || server >= f.at - NOTICE_LATE_MS) return;   // not yet, or the ring is here
            if (!rememberNoticed(app, f.item.id, f.at)) return;
            postUpcoming(app, f, server);
        } finally {
            schedule(app);   // the next notice, and this one's wake is spent
        }
    }

    /** the notice: the time and label, how long to go, 이번만 건너뛰기 (when no ring is skipped already) and 열기; it goes by itself when the ring is due */
    static NotificationChannel upcomingChannel(NotificationManager nm) {
        NotificationChannel old = nm.getNotificationChannel("alarm_upcoming");
        int importance = old != null && old.getImportance() == NotificationManager.IMPORTANCE_NONE
                ? NotificationManager.IMPORTANCE_NONE : NotificationManager.IMPORTANCE_DEFAULT;
        NotificationChannel ch = new NotificationChannel(CHANNEL_UPCOMING, Tx.t("AL_CH_UPCOMING"), importance);
        ch.setSound(null, null);
        ch.enableVibration(false);
        ch.setShowBadge(false);
        nm.createNotificationChannel(ch);
        return ch;
    }
    private static void postUpcoming(Context app, Fire f, long server) {
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            upcomingChannel(nm);
            Notification.Builder b = new Notification.Builder(app, CHANNEL_UPCOMING)
                    .setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(Tx.t("AL_UPCOMING"))
                    .setContentText(describe(f.item, f.at))   // the clock time and the name only: "in 30 min" would never count down
                    .setCategory(Notification.CATEGORY_REMINDER)
                    .setVisibility(Notification.VISIBILITY_PUBLIC)
                    .setWhen(f.at - offsetOf(app))
                    .setShowWhen(true)
                    .setAutoCancel(true)
                    .setOnlyAlertOnce(true)
                    .setTimeoutAfter(Math.max(1000L, f.at - server))
                    .setContentIntent(PendingIntent.getActivity(app, RC_OPEN, noticeOpen(app, f), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
            if (!f.item.skipped(f.at) && !guardLocked(f.item, server)) {   // 잠결 끄기 방지: no one-tap skip
                Intent skip = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.SKIP).putExtra("id", f.item.id).putExtra("at", f.at)
                        .putExtra("device", Account.device(app))   // the account the notice was shown for
                        .setData(noticeData(f.item.id, f.at));   // one intent per alarm: a second notice must not take the first one's button
                b.addAction(action(app, skipLabel(f.at, offsetOf(app), System.currentTimeMillis()), PendingIntent.getBroadcast(app, RC_SKIP, skip, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
                long next = nextAfter(f.item.fires, f.at, 0);   // what rings next if this one is left out
                if (next > 0) b.setStyle(new Notification.BigTextStyle().bigText(describe(f.item, f.at) + "\n"
                        + Tx.t("AQ_UPC_NEXT", ClockAlarms.dayText(next, offsetOf(app), System.currentTimeMillis()), clock(next))));
            }
            if (offAllowed(cached(app), f.at, System.currentTimeMillis())) {   // 오늘 끄기: every alarm of the account stays quiet until 0:00
                Intent off = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.OFF).putExtra("device", Account.device(app))
                        .setData(android.net.Uri.parse("aimon://alarm-off/" + android.net.Uri.encode(f.item.id) + "/" + f.at));
                b.addAction(action(app, Tx.t("AL_OFF_TODAY"), PendingIntent.getBroadcast(app, RC_OFF, off, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
            }
            b.addAction(action(app, Tx.t("AL_OPEN"), PendingIntent.getActivity(app, RC_OPEN + 1, noticeOpen(app, f), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
            nm.notify(f.item.id, NOTE_UPCOMING, b.build());   // the alarm's id is the tag: alarms at 7:00, 7:05 and 7:10 each keep their own notice
            shownAdd(app, f.item.id, f.at);
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /** the notice's button names the day it leaves out: 오늘만 끄기, 내일만 끄기, "수요일만 끄기" (the ring's day in this phone's zone) */
    static String skipLabel(long at, long offset, long localNow) {
        String ringDay = dayKey(at, 0);
        if (ringDay.equals(dayKey(localNow + offset, 0))) return Tx.t("AQ_JUST_TODAY");
        if (ringDay.equals(dayKey(localNow + offset, 1))) return Tx.t("AQ_JUST_TOMORROW");
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.setTimeInMillis(at);
        String[] names = Tx.t("CK_DAYS").split(",");
        int dow = (cal.get(java.util.Calendar.DAY_OF_WEEK) + 5) % 7;   // Monday = 0, as CK_DAYS lists them
        return Tx.t("AQ_JUST_DAY", dow < names.length ? names[dow] : ringDay);
    }

    /** a waiting 다시 알림 (snooze) gets its own notice: "7:10에 다시 울려요" with 지금 끄기; it goes when the time has come, when it is
     *  stopped, or when the phone will not ring it (오늘 끄기, a pause, a skip, the module off, a deleted alarm). A hard alarm (1 or 2) gets no
     *  button: stopping it takes the slide or the sums (docs/ALARM_QUIET.md). */
    private static void snoozeNotices(Context app, View v, long server) {
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            upcomingChannel(nm);
            java.util.Set<String> waiting = new java.util.HashSet<>();
            if (v != null) for (Item it : v.items) {   // (off today: snoozeWaits is false for a silenced one; one after the window still gets its notice)
                if (it.timer() || !it.phoneRings() || it.snooze <= server || !snoozeWaits(it)) continue;
                if (it.chk > 0 && it.snooze - server <= CHECK_ASK_MS) continue;   // 일어났어요? says it instead
                waiting.add(it.id);
                Notification.Builder nb = new Notification.Builder(app, CHANNEL_UPCOMING).setSmallIcon(R.drawable.ic_tailmon)
                        .setContentTitle(Tx.t("AQ_SNZ_PENDING", clock(it.snooze)))
                        .setContentText(title(it))
                        .setCategory(Notification.CATEGORY_REMINDER)
                        .setVisibility(Notification.VISIBILITY_PUBLIC)
                        .setWhen(it.snooze - offsetOf(app))
                        .setShowWhen(true)
                        .setAutoCancel(true)
                        .setOnlyAlertOnce(true)
                        .setTimeoutAfter(Math.max(1000L, it.snooze - server))
                        .setContentIntent(showIntent(app));
                if (it.hard == 0) {
                    Intent stop = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.SNZ_STOP).putExtra("id", it.id).putExtra("at", it.snooze)
                            .putExtra("device", Account.device(app)).setData(noticeData(it.id, it.snooze));
                    nb.addAction(action(app, Tx.t("AL_SKIP"), PendingIntent.getBroadcast(app, RC_SNZ_STOP, stop, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
                }
                nm.notify(it.id, NOTE_SNOOZE, nb.build());   // the alarm's id is the tag, as for its upcoming notice
            }
            for (android.service.notification.StatusBarNotification sbn : nm.getActiveNotifications()) {
                String tag = sbn.getTag();
                if (sbn.getId() == NOTE_SNOOZE && tag != null && !waiting.contains(tag)) nm.cancel(tag, NOTE_SNOOZE);
            }
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /** the phone rings this snooze: it is in fires[] (the server holds it back while off, paused or skipped) */
    private static boolean snoozeWaits(Item it) {
        for (long f : it.fires) if (Math.abs(f - it.snooze) <= SAME_MS) return true;
        return false;
    }

    /** the answer notification of 오늘 끄기 or of a skip shares NOTE_SKIPPED; the phone remembers which one is up (`alarmsAnswer`:
     *  "off", or "skip:id@at") and cancels it once that state is gone: the alarms are on again, or the ring is no longer left out */
    private static void answerGone(Context app, View v, long localNow) {
        if (v == null) return;
        SharedPreferences p = Account.cache(app);
        String kind = p.getString("alarmsAnswer", "");
        if (kind.isEmpty()) return;
        boolean gone = true;
        if (kind.equals("off")) gone = offUntil(v, localNow) == 0;
        else {
            try {
                int sep = kind.lastIndexOf('@');
                String id = kind.substring(5, sep);   // "skip:" is 5 characters
                long at = Long.parseLong(kind.substring(sep + 1));
                for (Item x : v.items) if (x.id.equals(id) && (x.skipped(at) || (x.days == 0 && !x.on))) gone = false;   // a one-time alarm is left out by on=0
            } catch (RuntimeException ignored) { gone = true; }
        }
        if (!gone) return;
        try { app.getSystemService(NotificationManager.class).cancel(NOTE_SKIPPED); } catch (RuntimeException ignored) { /* notifications are off */ }
        p.edit().remove("alarmsAnswer").apply();
    }

    /** 지금 끄기 on the waiting 다시 알림 notice (a receiver's thread): the snooze is stopped at its time, and its notice goes */
    static void snoozeStop(Context c, String id, long at) {
        final Context app = c.getApplicationContext();
        complete(app, id, at, "stop");
        try { app.getSystemService(NotificationManager.class).cancel(id, NOTE_SNOOZE); } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    private static android.net.Uri noticeData(String id, long at) {
        return android.net.Uri.parse("aimon://alarm-notice/" + android.net.Uri.encode(id) + "/" + at);
    }

    private static Intent noticeOpen(Context app, Fire f) {
        return new Intent(app, ClockActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).setData(noticeData(f.item.id, f.at));
    }

    /* the notices on the screen: "id@at" strings in one JSON array (`alarmsNoticeShown`), one notification per alarm (tag = its id) */
    private static JSONArray shownList(Context c) {
        try { return new JSONArray(Account.cache(c).getString("alarmsNoticeShown", "[]")); } catch (Exception e) { return new JSONArray(); }
    }

    private static synchronized void shownAdd(Context c, String id, long at) {
        JSONArray a = new JSONArray();
        JSONArray old = shownList(c);
        for (int i = 0; i < old.length(); i++) if (!old.optString(i).startsWith(id + "@")) a.put(old.optString(i));
        a.put(id + "@" + at);
        Account.cache(c).edit().putString("alarmsNoticeShown", a.toString()).apply();
    }

    /** takes the notice of this alarm down (an empty id: every one) */
    private static synchronized void shownDrop(Context app, String id) {
        NotificationManager nm = app.getSystemService(NotificationManager.class);
        JSONArray old = shownList(app), keep = new JSONArray();
        for (int i = 0; i < old.length(); i++) {
            String key = old.optString(i);
            int sep = key.lastIndexOf('@');
            String kid = sep > 0 ? key.substring(0, sep) : key;
            if (id.isEmpty() || id.equals(kid)) nm.cancel(kid, NOTE_UPCOMING);
            else keep.put(key);
        }
        Account.cache(app).edit().putString("alarmsNoticeShown", keep.toString()).apply();
    }

    /** the argument of the call that skips the next ring: `skipAt` names the time the user saw, the server refuses it when the alarm moved on */
    static JSONObject skipArg(String id, long at) throws org.json.JSONException {
        return new JSONObject().put("req", Notes.newRequest()).put("id", id).put("tz", java.util.TimeZone.getDefault().getID())
                .put("patch", new JSONObject().put("skipNext", 1).put("skipAt", at));
    }

    /** what 지금 끄기 came to: `ok` (the ring is off and 되돌리기 takes it back), the words for the notification and the pet card
     *  (`title`, and under it `text`, empty on a failure), whether the alarm was one-time. */
    static final class SkipResult {
        boolean ok, once;
        String title = "", text = "";
    }

    /** the first ring after `at` in the view the server answered (the skipped ring is left out of `fires` already); 0 when it lists none */
    static long nextAfter(long[] fires, long at, long skip) {
        long best = 0;
        for (long f : fires)
            if (f > at + SAME_MS && f != skip && (best == 0 || f < best)) best = f;
        return best;
    }

    /** "7:30 기상": the time and the label only (no "알람" word for an alarm with no label, the sentence has it) */
    private static String clockName(Item it, long at) {
        return it.label.isEmpty() ? clock(at) : clock(at) + " " + it.label;
    }

    /** 지금 끄기 on the notice or the pet card (a worker thread): one `alarmSet`, which leaves this ring out and keeps a repeat, or turns a
     *  one-time alarm off. The notification answers in words, with 되돌리기 on success; the result is for the card. */
    static SkipResult skipNotice(Context c, String id, long at, String device) {
        final Context app = c.getApplicationContext();
        SkipResult r = new SkipResult();
        try {
            if (id == null || id.isEmpty()) return r;
            if (!AlarmBoot.locked(app)) {   // before the first unlock no sign-in can be read: the change is kept for the outbox (AlarmBoot.merge)
                Account.Id owner = Account.ensure(app);
                if (device != null && !device.isEmpty() && !device.equals(owner.device)) {   // another account is signed in since the notice came: its alarms are not ours to skip
                    shownDrop(app, id);
                    throw new IllegalStateException("stale");
                }
            }
            View before = cached(app);
            Item was = before == null ? null : before.find(id);
            if (!quiet(app, "alarmSet", skipArg(id, at))) throw new IllegalStateException("stale");   // the kept view has no such ring ahead: nothing is sent
            View now = cached(app);
            Item it = now == null ? null : now.find(id);
            shownDrop(app, id);
            r.ok = true;
            Item named = it != null ? it : was;
            r.once = named != null && named.days == 0;
            r.title = Tx.t("AL_SKIPPED", named == null ? clock(at) : clockName(named, at));
            if (r.once) r.text = Tx.t("AL_SKIPPED_ONCE");
            else if (it != null) {
                long next = nextAfter(it.fires, at, it.skip);
                if (next == 0) next = nextRegular(it, now.offset, System.currentTimeMillis());
                if (next > 0) r.text = Tx.t("AL_NEXT_RING", ClockAlarms.dayText(next, now.offset, System.currentTimeMillis()), clock(next));
            }
        } catch (IllegalStateException e) {
            r.title = Tx.t("AL_SKIP_STALE");
        } catch (Exception e) {
            r.title = Tx.t("AL_SKIP_FAILED");   // the notice stays, its button can be tried again
        }
        long server = System.currentTimeMillis() + offsetOf(app);
        postSkipped(app, r.title, r.text, r.ok ? id : null, at, r.once, r.ok ? Math.max(8000L, at - server) : 8000L);
        schedule(app);
        return r;
    }

    /** the answer notification of 지금 끄기 (one at a time); with an id it carries 되돌리기 */
    private static void postSkipped(Context app, String title, String text, String undoId, long at, boolean once, long lifeMs) {
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            upcomingChannel(nm);
            Notification.Builder b = new Notification.Builder(app, CHANNEL_UPCOMING).setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(title).setAutoCancel(true).setOnlyAlertOnce(true).setTimeoutAfter(lifeMs);
            if (text != null && !text.isEmpty()) b.setContentText(text);
            if (undoId != null) {
                Intent un = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.UNSKIP).putExtra("id", undoId).putExtra("at", at)
                        .putExtra("once", once).putExtra("device", Account.device(app)).setData(noticeData(undoId, at));
                b.addAction(action(app, Tx.t("AL_UNDO"), PendingIntent.getBroadcast(app, RC_UNSKIP, un, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
            }
            nm.notify(NOTE_SKIPPED, b.build());
            Account.cache(app).edit().putString("alarmsAnswer", undoId != null ? "skip:" + undoId + "@" + at : "").apply();
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /** 되돌리기 of 지금 끄기 (a receiver's worker thread): `skipNext` 0 for that ring; only while the ring is more
     *  than 30 s ahead. The ring and its notice come back with the next schedule. */
    static void unskip(Context c, String id, long at, boolean once, String device) {
        final Context app = c.getApplicationContext();
        String title;
        boolean retry = false;
        try {
            if (id == null || id.isEmpty()) return;
            if (!AlarmBoot.locked(app)) {
                Account.Id owner = Account.ensure(app);
                if (device != null && !device.isEmpty() && !device.equals(owner.device)) throw new IllegalStateException("stale");
            }
            if (at - (System.currentTimeMillis() + offsetOf(app)) <= UNSKIP_LATE_MS) throw new IllegalStateException("late");
            if (!quiet(app, "alarmSet", unskipArg(id, at))) throw new IllegalStateException("stale");   // no such change on the kept view: nothing is sent
            View now = cached(app);
            Item it = now == null ? null : now.find(id);
            if (it == null || (once ? !it.on : it.skipped(at))) throw new IllegalStateException("stale");
            forgetNoticed(app, id, at);   // its notice comes back when the time is here
            title = Tx.t("AL_UNSKIPPED", clock(at));
        } catch (IllegalStateException e) {
            title = "late".equals(e.getMessage()) ? Tx.t("AL_UNSKIP_LATE") : Tx.t("AL_CHANGE_STALE");
        } catch (Exception e) {
            title = Tx.t("AL_UNSKIP_FAILED");
            retry = true;
        }
        long server = System.currentTimeMillis() + offsetOf(app);
        postSkipped(app, title, "", retry ? id : null, at, once, retry ? Math.max(8000L, at - server) : 8000L);
        schedule(app);
    }

    /** what 오늘 끄기 (or its 되돌리기) came to: `ok`, the words for the answer notification and the pet card */
    static final class OffResult {
        boolean ok;
        long until;   // the server ms the window ends (0 = none)
        String title = "", text = "";
    }

    /** 오늘 끄기 (`on` true) or 다시 켜기 / 되돌리기 (false) on the notice, the pet card or the clock sheet (a worker thread): one `alarmOff`,
     *  its answer (the whole view, with `off`) kept and set in AlarmManager at once, so the ring, every notice and card go quiet together.
     *  The answer notification says what is on now and carries the button back (되돌리기 after 오늘 끄기, none after the undo). */
    static OffResult offToday(Context c, boolean on, String device) {
        final Context app = c.getApplicationContext();
        OffResult r = new OffResult();
        try {
            if (!AlarmBoot.locked(app)) {   // (locked: see skipNotice)
                Account.Id owner = Account.ensure(app);
                if (device != null && !device.isEmpty() && !device.equals(owner.device)) throw new IllegalStateException("stale");   // another account since the notice came
            }
            if (!quiet(app, "alarmOff", offArg(on))) throw new IllegalStateException("old");   // no view yet, or the window is over: nothing is sent
            long localNow = System.currentTimeMillis();
            View now = cached(app);
            long until = offUntil(now, localNow);
            if (on && until == 0) throw new IllegalStateException("old");
            if (on) shownDrop(app, "");   // every notice of today goes down: the server dropped its rings
            r.ok = true;
            r.until = on ? until : 0;
            r.title = on ? Tx.t("AL_OFF_DONE") : Tx.t("AL_OFF_UNDONE");
            Fire nx = on && now != null ? nextAlarm(now, localNow) : null;   // the first ring after it, named in the answer
            if (nx != null) r.text = Tx.t("AL_NEXT_RING", ClockAlarms.dayText(nx.at, now.offset, localNow), clock(nx.at));
        } catch (Exception e) {
            r.title = Tx.t("AL_OFF_FAILED");   // the notice stays, its button can be tried again
        }
        long server = System.currentTimeMillis() + offsetOf(app);
        // its 되돌리기 stays for as long as the alarms are off (at least 10 minutes)
        long life = r.ok && on && r.until > server ? Math.max(10 * 60000L, r.until - server) : 10 * 60000L;
        postOff(app, r.title, r.text, r.ok && on, life);
        schedule(app);
        return r;
    }

    /** the launcher's 오늘 알람 끄기 (AlarmShortcuts): it only turns the alarms off. Already off, nothing changes: the answer says so and
     *  carries 되돌리기 (its life as long as the alarms stay off) */
    static OffResult offTodayOnly(Context c) {
        final Context app = c.getApplicationContext();
        long localNow = System.currentTimeMillis();
        long until = offUntil(cached(app), localNow);
        if (until == 0) return offToday(app, true, null);
        OffResult r = new OffResult();
        r.ok = true;
        r.until = until;
        View v = cached(app);
        Fire nx = nextAlarm(v, localNow);
        r.title = nx != null ? Tx.t("AQ_OFF_BAR", ClockAlarms.dayText(nx.at, v.offset, localNow), clock(nx.at))
                : Tx.t("AQ_OFF_BAR_DAY", ClockAlarms.dayText(until, offsetOf(app), localNow));
        postOff(app, r.title, null, true, Math.max(10 * 60000L, until - (localNow + offsetOf(app))));
        return r;
    }

    /** 오늘 끄기 when the alarms are on, 되돌리기 when they are off today: the quick settings tile and the launcher's 오늘 알람 끄기 */
    static OffResult toggleToday(Context c) {
        boolean off = offUntil(cached(c), System.currentTimeMillis()) > 0;
        return offToday(c, !off, null);
    }

    /** the answer notification of 오늘 끄기 (it takes the place of the one of 지금 끄기); `undo` adds 되돌리기 (the call with `on` 0) */
    private static void postOff(Context app, String title, String text, boolean undo, long lifeMs) {
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            upcomingChannel(nm);
            Notification.Builder b = new Notification.Builder(app, CHANNEL_UPCOMING).setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(title).setAutoCancel(true).setOnlyAlertOnce(true).setTimeoutAfter(lifeMs);
            if (text != null && !text.isEmpty()) b.setContentText(text);
            if (undo) {
                Intent un = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.ON).putExtra("device", Account.device(app))
                        .setData(android.net.Uri.parse("aimon://alarm-on/today"));
                b.addAction(action(app, Tx.t("AL_UNDO"), PendingIntent.getBroadcast(app, RC_ON, un, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
            }
            nm.notify(NOTE_SKIPPED, b.build());
            Account.cache(app).edit().putString("alarmsAnswer", undo ? "off" : "").apply();
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /** Valid shown notices, used by the pet card as well as the notification. */
    static List<Fire> shownUpcoming(Context app) {
        List<Fire> result = new ArrayList<>();
        if (!moduleOn(app)) return result;
        View v = cached(app);
        if (v == null) return result;
        long server = System.currentTimeMillis() + v.offset;
        JSONArray shown = shownList(app);
        for (int i = 0; i < shown.length(); i++) {
            String key = shown.optString(i);
            int sep = key.lastIndexOf('@');
            if (sep <= 0) continue;
            try {
                long at = Long.parseLong(key.substring(sep + 1));
                Fire f = match(v, key.substring(0, sep), at);
                if (validNotice(f, server)) result.add(f);
            } catch (NumberFormatException ignored) { }
        }
        return result;
    }

    private static boolean validNotice(Fire f, long server) {
        return f != null && !f.item.timer() && f.item.phoneRings() && f.item.pre > 0 && !f.item.skipped(f.at)
                && !(f.item.snooze > 0 && Math.abs(f.at - f.item.snooze) <= SAME_MS)
                && server < f.at && server >= f.at - f.item.pre * 60000L - NOTICE_EARLY_MS;
    }

    /** Remove moved or invalid notices; refresh an active notification if its label changed. */
    private static void dropStaleNotice(Context app, View v) {
        JSONArray shown = shownList(app);
        long server = System.currentTimeMillis() + v.offset;
        NotificationManager nm = app.getSystemService(NotificationManager.class);
        for (int i = 0; i < shown.length(); i++) {
            String key = shown.optString(i);
            int sep = key.lastIndexOf('@');
            if (sep <= 0) continue;
            long at;
            try { at = Long.parseLong(key.substring(sep + 1)); } catch (NumberFormatException e) { continue; }
            String id = key.substring(0, sep);
            Fire f = match(v, id, at);
            if (!validNotice(f, server)) {
                shownDrop(app, id);
                if (server < at) forgetNoticed(app, id, at);
                continue;
            }
            try {
                for (android.service.notification.StatusBarNotification n : nm.getActiveNotifications()) {
                    if (n.getId() != NOTE_UPCOMING || !id.equals(n.getTag())) continue;
                    CharSequence old = n.getNotification().extras.getCharSequence(Notification.EXTRA_TEXT);
                    if (!CHANNEL_UPCOMING.equals(n.getNotification().getChannelId())
                            || !describe(f.item, f.at).contentEquals(old == null ? "" : old)) postUpcoming(app, f, server);
                    break;
                }
            } catch (RuntimeException ignored) { /* notification access unavailable */ }
        }
        try {
            if (nm.getNotificationChannel("alarm_upcoming") != null) {
                upcomingChannel(nm);
                nm.deleteNotificationChannel("alarm_upcoming");
            }
        } catch (RuntimeException ignored) { /* migrate on a later schedule */ }
    }

    /** a ring starts: its notice is done (only this alarm's: the notices of the alarms after it stay) */
    static void noticeDone(Context app, String id) {
        shownDrop(app, id == null ? "" : id);
    }

    /** every notice goes (the module is off) */
    static void noticeDone(Context app) {
        JSONArray shown = shownList(app);
        View v = cached(app);
        long server = System.currentTimeMillis() + (v == null ? 0 : v.offset);
        for (int i = 0; i < shown.length(); i++) {
            String key = shown.optString(i);
            int sep = key.lastIndexOf('@');
            if (sep <= 0) continue;
            try {
                long at = Long.parseLong(key.substring(sep + 1));
                if (at > server) forgetNoticed(app, key.substring(0, sep), at);
            } catch (NumberFormatException ignored) { }
        }
        shownDrop(app, "");
    }

    /* ------------------------------------------------------------ AlarmManager */

    private static PendingIntent fireIntent(Context c, String id, long at) {
        Intent i = new Intent(c, AlarmReceiver.class).setAction(AlarmReceiver.FIRE).putExtra("id", id).putExtra("at", at);
        return PendingIntent.getBroadcast(c, RC_FIRE, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private static PendingIntent refreshIntent(Context c) {
        return PendingIntent.getBroadcast(c, RC_REFRESH, new Intent(c, AlarmReceiver.class).setAction(AlarmReceiver.REFRESH),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /** the clock icon's tap and the "next alarm" line of Android's own status: the app at the alarm page */
    private static PendingIntent showIntent(Context c) {
        Intent i = new Intent(c, MainActivity.class).putExtra("page", "").putExtra("section", "alarm")
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        return PendingIntent.getActivity(c, RC_SHOW, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /** Sets AlarmManager from the cached view: setAlarmClock for the next fire (it rings in Doze and with the pet off; the
     *  system shows it as the phone's next alarm), setAndAllowWhileIdle for the next read of the view. Cancels both when the
     *  module is off. The fires too late to ring are answered `missed` here. Safe to call from any thread, as often as needed. */
    static synchronized void schedule(Context c) {
        final Context app = c.getApplicationContext();
        AlarmManager am = app.getSystemService(AlarmManager.class);
        if (am == null) return;
        final boolean locked = AlarmBoot.locked(app);   // before the first unlock after a reboot: the copy of AlarmBoot, no network
        if (!locked && AlarmBoot.merge(app)) replayOutbox(app);   // the answers and quiet changes kept while locked go onto the view just read
        if (!moduleOn(app)) {
            am.cancel(fireIntent(app, "", 0));
            am.cancel(refreshIntent(app));
            am.cancel(upcomingIntent(app, "", 0));
            noticeDone(app);
            snoozeNotices(app, null, 0);   // every waiting 다시 알림 notice goes too
            checks(app, null, 0);
            if (!AlarmRing.ringing()) AlarmRing.over(app);
            AlarmTrace.armed(app, "", 0, false, (id, at) -> false);
            return;
        }
        long localNow = System.currentTimeMillis();
        View v = cached(app);
        long next = 0, ringAt = 0;
        String nextId = "";
        List<Fire> plan = new ArrayList<>();
        boolean watch = false;   // a hard ring goes: the view is read often, so a ring the system killed starts again
        if (v != null) {
            long server = localNow + v.offset;
            plan = pending(app, v, localNow);
            for (Fire f : plan) {
                if (AlarmRing.rings(f.item.id, f.at)) { watch = true; continue; }   // it rings now (a hard one stays unanswered, so it is still pending)
                if (f.item.hard()) {
                    if (server - f.at > HARD_START_MS) { forgotten(app, f); continue; }
                } else if (server - f.at > RING_LATE_MS) { missed(app, f); continue; }
                if (next == 0) { next = Math.max(localNow + 1000, f.at - v.offset); ringAt = f.at; nextId = f.item.id; }
            }
        }
        boolean armed = true;   // false: Android refused the exact alarm, so the web page must not say 폰에 예약됨
        if (next == 0) {
            am.cancel(fireIntent(app, "", 0));
        } else {
            armed = false;
            try {
                // setAlarmClock needs SCHEDULE_EXACT_ALARM (API 31-32) or USE_EXACT_ALARM (33+), both in the manifest; 31-32 can still switch it off
                if (Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms()) {
                    am.setAlarmClock(new AlarmManager.AlarmClockInfo(next, showIntent(app)), fireIntent(app, nextId, ringAt));
                    armed = true;
                }
            } catch (RuntimeException e) {   // SecurityException: no permission
                android.util.Log.w("Aimon", "alarm not set: " + e.getMessage());
            }
            if (!armed) {   // an inexact ring is better than none (the same PendingIntent: it replaces an alarm clock)
                try {
                    am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, next, fireIntent(app, nextId, ringAt));
                } catch (RuntimeException e) {
                    android.util.Log.w("Aimon", "alarm fallback not set: " + e.getMessage());
                }
            }
        }
        final List<Fire> planned = plan;
        AlarmTrace.armed(app, nextId, ringAt, next != 0 && armed, (id, at) -> {
            for (Fire f : planned) if (f.item.id.equals(id) && Math.abs(f.at - at) <= SAME_MS) return true;
            return false;
        });
        AlarmRing.recover(app);   // a ring that was killed (a reboot, an update, the system) starts again
        checks(app, v, localNow);
        if (v != null && !locked) dropStaleNotice(app, v);
        // the notice of the next alarm, `pre` minutes before it: an exact wake when Android lets us (a notice past its time is woken one second ahead)
        Fire notice = v == null || locked ? null : upcoming(app, v, localNow);   // none while locked: its skip needs the account
        if (notice == null) {
            am.cancel(upcomingIntent(app, "", 0));
        } else {
            try {
                long when = Math.max(localNow + 1000, notice.at - notice.item.pre * 60000L - v.offset);
                PendingIntent pi = upcomingIntent(app, notice.item.id, notice.at);
                if (Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms()) {
                    try {
                        am.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
                    } catch (SecurityException e) {   // the permission went away meanwhile
                        am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
                    }
                } else {
                    am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
                }
            } catch (RuntimeException e) {
                android.util.Log.w("Aimon", "alarm notice not set: " + e.getMessage());
            }
        }
        // the next read of the view: an hour on, nearer when a ring is close (just before it) or an answer waits to be sent
        long read = localNow + REFRESH_MS;
        if (next != 0) read = Math.min(read, Math.max(localNow + 60000L, next - 90000L));
        if (outboxSize(app) > 0) read = Math.min(read, localNow + 120000L);
        if (watch) read = Math.min(read, localNow + WATCH_MS);
        try {
            am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, read, refreshIntent(app));
        } catch (RuntimeException e) {
            android.util.Log.w("Aimon", "alarm refresh not set: " + e.getMessage());
        }
        if (!locked) {
            snoozeNotices(app, v, localNow + (v == null ? 0 : v.offset));
            answerGone(app, v, localNow);
        }
        if (locked) return;   // the copy has nothing to publish: the first schedule after the unlock does it
        AlarmBoot.save(app);
        long seq = v == null || !armed ? 0 : v.seq;   // the web page's 폰에 예약됨: AlarmManager is set for what the server holds (0: it is not)
        SharedPreferences p = Account.cache(app);
        if ((v != null || p.getLong("alarmsSched", -1) > 0) && seq != p.getLong("alarmsSched", -1)) {
            p.edit().putLong("alarmsSched", seq).apply();
            NET.execute(() -> publishSeq(app));
        }
    }

    /** the view that was scheduled last (the menu document's `alarmSeq`), 0 before the first */
    static long scheduledSeq(Context c) {
        return Math.max(0, Account.cache(c).getLong("alarmsSched", 0));
    }

    /** reads the view, sends what waits, sets AlarmManager (a worker thread, or a receiver's goAsync thread) */
    static void refresh(Context c, int timeoutMs) {
        final Context app = c.getApplicationContext();
        if (AlarmBoot.locked(app)) { schedule(app); return; }   // before the first unlock: the alarms are set from the copy, nothing is read
        if (!Account.signedIn(app)) return;
        if (moduleOn(app)) {
            flush(app);
            try { fetch(app, timeoutMs); } catch (Exception ignored) { /* offline: the cached view stays */ }
            MAIN.post(() -> AlarmRing.check(app));   // a ring that only has its notification ends when the view no longer has it
        }
        schedule(app);
        AlarmTrace.send(app);
    }

    private static final ExecutorService NET = Executors.newSingleThreadExecutor();

    /** refresh on a worker thread (the long poll heard the alarms document change, the app opened, the module was switched on) */
    static void refreshAsync(Context c) {
        final Context app = c.getApplicationContext();
        NET.execute(() -> refresh(app, 20000));
    }

    /* ------------------------------------------------------------ the web page's "폰에 예약됨" */

    /** the menu document of this phone (`m-android-<id>`) carries `alarmSeq`: the view's seq this phone has scheduled. Read, set
     *  and put back so the menu items the pet service wrote stay (and are not invented while the pet is off). */
    private static void publishSeq(Context app) {
        try {
            if (!moduleOn(app) || offline) return;
            Account.Id id = Account.ensure(app);
            long seq = scheduledSeq(app);
            String name = "m-" + id.device.replace(':', '-');
            JSONObject doc = Account.request(app, id, "get", new JSONArray().put(name), 20000);
            JSONObject value = doc.optJSONObject("value");
            JSONObject menu = value == null ? new JSONObject().put("kind", "android").put("items", new JSONArray()) : new JSONObject(value.toString());
            if (menu.optLong("alarmSeq", -1) == seq) return;
            menu.put("alarmSeq", seq);
            Account.request(app, id, "put", new JSONArray().put(name).put(menu), 20000);
        } catch (Exception ignored) {
            Account.cache(app).edit().putLong("alarmsSched", -1).apply();   // not published: the next schedule tries again
        }
    }

    /* ------------------------------------------------------------ the answers to the server */

    static JSONArray outbox(Context c) {
        try { return new JSONArray(Account.cache(c).getString("alarmsOutbox", "[]")); } catch (Exception e) { return new JSONArray(); }
    }

    private static synchronized int outboxSize(Context c) {
        return outbox(c).length();
    }

    private static synchronized void outboxPut(Context c, JSONArray a) {
        Account.cache(c).edit().putString("alarmsOutbox", a.toString()).apply();
    }

    /** this phone answers a ring: act = stop, snooze, auto (nobody answered) or missed. Kept at once (a stop that is sent while
     *  the phone is offline is sent when it is back), the phone is told at once (a snooze rings again, a stop ends it), the
     *  server is told on a worker thread. A stop supersedes an unsent snooze of the same alarm. */
    static void complete(Context c, String id, long at, String act) {
        complete(c, id, at, act, false);
    }

    /** `mission`: the sums of a hard 2 ring were solved; the stop then carries `mission: 1` (the server takes no other stop of it). A
     *  hard ring is never answered `auto` or `missed` (the server ignores both: nobody walking away may end it). */
    static void complete(Context c, String id, long at, String act, boolean mission) {
        complete(c, id, at, act, mission, 0);
    }

    /** `mins`: the length of 다시 알림 picked at the ring (1-60; 0 = the alarm's own) */
    static void complete(Context c, String id, long at, String act, boolean mission, int mins) {
        complete(c, id, at, act, mission ? 1 : 0, mins);
    }

    /** `mission`: 1 = the sums were solved, 2 = 비상 해제 (the long hold). A guard alarm takes no `snooze`; its stop leaves an awake check. */
    static void complete(Context c, String id, long at, String act, int mission, int mins) {
        final Context app = c.getApplicationContext();
        View seen = cached(app);
        Item known = seen == null ? null : seen.find(id);
        if (known != null && known.hard() && ("auto".equals(act) || "missed".equals(act))) return;
        if (known != null && known.guard == 1 && "snooze".equals(act)) return;
        markHandled(app, id, at);
        final long w = System.currentTimeMillis() + offsetOf(app);   // when the button was pressed, on the server clock
        editLocal(app, id, at, w, act, mins);
        send(app, id, at, act, w, mission, mins);
    }

    /** an answer put into the outbox, the screens and AlarmManager told, and sent */
    private static void send(Context app, String id, long at, String act, long w, int mission, int mins) {
        try {
            synchronized (Alarms.class) {
                JSONArray old = outbox(app), a = new JSONArray();
                for (int i = 0; i < old.length(); i++) {
                    JSONObject e = old.optJSONObject(i);
                    boolean soft = e != null && ("snooze".equals(e.optString("act")) || "auto".equals(e.optString("act")));
                    if (e != null && "stop".equals(act) && soft && id.equals(e.optString("id")) && e.optLong("at") <= at) continue;
                    if (e != null) a.put(e);
                }
                JSONObject entry = new JSONObject().put("req", Notes.newRequest()).put("id", id).put("at", at).put("act", act).put("w", w);
                if (mission > 0 && "stop".equals(act)) entry.put("mission", mission);
                if (mins > 0 && "snooze".equals(act)) entry.put("mins", mins);
                a.put(entry);
                outboxPut(app, a);
            }
        } catch (Exception ignored) { /* plain values: never happens */ }
        Runnable w2 = watcher;
        if (w2 != null) MAIN.post(w2);   // the open list shows it turned off
        schedule(app);
        NET.execute(() -> { flush(app); AlarmTrace.send(app); });
    }

    private static final java.util.concurrent.atomic.AtomicBoolean FLUSHING = new java.util.concurrent.atomic.AtomicBoolean();
    private static final long OUTBOX_KEEP_MS = 24 * 3600000L;   // an answer older than a day is dropped (its alarm is long past)

    /** the entry `req` is out of the outbox (by its id: a stop that came in meanwhile, or a snooze a stop replaced, stays as it is) */
    private static synchronized void outboxRemove(Context app, String req) {
        JSONArray old = outbox(app), a = new JSONArray();
        for (int i = 0; i < old.length(); i++) {
            JSONObject e = old.optJSONObject(i);
            if (e != null && !req.equals(e.optString("req"))) a.put(e);
        }
        outboxPut(app, a);
    }

    private static synchronized JSONObject outboxFirst(Context app) {
        JSONArray a = outbox(app);
        for (int i = 0; i < a.length(); i++) {
            JSONObject e = a.optJSONObject(i);
            if (e != null) return e;
        }
        return null;
    }

    /** sends what waits, in order, one flush at a time (a worker thread or a receiver's thread); stops at the first one the
     *  network refuses (kept), drops one the server refuses. The answer of the last one is the view; an earlier one's is not
     *  kept (it lacks the effect of those still waiting). */
    static void flush(Context app) {
        if (AlarmBoot.locked(app)) return;   // the answers wait in the copy until the unlock (AlarmBoot.merge)
        if (!FLUSHING.compareAndSet(false, true)) return;   // the running flush takes what was added meanwhile
        boolean drained = false;
        try {
            boolean refused = false;
            final Account.Id owner = Account.current(app);   // the outbox is this account's: nothing goes out, or comes back, as another one
            while (owner != null) {
                if (!Account.owns(app, owner)) break;
                JSONObject e = outboxFirst(app);
                if (e == null) { drained = true; break; }
                String req = e.optString("req");
                boolean quiet = e.has("fn");   // 오늘만 끄기 and the like: kept until sent (the server refuses one whose day is over)
                if (!quiet && e.optLong("w") > 0 && System.currentTimeMillis() + offsetOf(app) - e.optLong("w") > OUTBOX_KEEP_MS) { outboxRemove(app, req); continue; }
                JSONObject v = null;
                try {
                    JSONObject arg = quiet ? e.optJSONObject("arg") : new JSONObject().put("req", req).put("id", e.optString("id"))
                            .put("at", e.optLong("at")).put("act", e.optString("act")).put("w", e.optLong("w"));
                    if (e.optInt("mission") > 0) arg.put("mission", e.optInt("mission"));
                    if (e.optInt("mins") > 0) arg.put("mins", e.optInt("mins"));
                    v = call(app, owner, quiet ? e.optString("fn") : "alarmDone", arg, 20000);
                } catch (Exception ex) {
                    String m = String.valueOf(ex.getMessage());
                    if (!m.startsWith("invalid_argument:") && !m.startsWith("not_found:")) break;   // offline, busy, signed out: kept
                    refused = true;   // the alarm is gone (deleted elsewhere): not sent again
                }
                if (!Account.owns(app, owner)) break;   // the answer is for the account that went
                outboxRemove(app, req);
                refused(app, e, v);
                if (v != null) store(app, owner, v);   // the entries still waiting are put onto it again (store)
            }
            if (refused && drained) { try { fetch(app, 20000); } catch (Exception ignored) { /* the cached view stays */ } }
        } finally {
            FLUSHING.set(false);
        }
        schedule(app);
        if (drained && outboxSize(app) > 0) NET.execute(() -> flush(app));   // one was added as this one ended
    }

    /** what the server's answer `v` (null: the alarm is gone) to the sent entry `e` leaves to do here when it did not store it */
    static void refused(Context app, JSONObject e, JSONObject v) {
        boolean quiet = e.has("fn");
        String why = v == null ? "" : v.optString("reason");
        if (v != null && v.has("stored") && !v.optBoolean("stored", true)) {
            String act = e.optString("act");
            // not taken: the fire (a hard 2 ring kept live, a refused 깼어요) is not answered, so it rings. A `missed` or `auto`
            // refused stays handled, else it would be told again and again
            if ("mission".equals(why) || (!quiet && !"missed".equals(act) && !"auto".equals(act))) {
                unhandle(app, e.optString("id"), e.optLong("at"));
                AlarmTrace.log(app, "refused", e.optString("id"), e.optLong("at"), "act=" + act + " why=" + why);
            }
        }
        if (quiet && (v == null || "stale".equals(why) || "guard".equals(why))) quietRefused(app, e);
    }

    /** the server did not take a quiet change it was sent (the alarm was edited or deleted elsewhere, or its day is over): the view goes back to
     *  the server's, and the user hears it unless the time it was for has passed */
    private static void quietRefused(Context app, JSONObject e) {
        JSONObject arg = e.optJSONObject("arg"), patch = arg == null ? null : arg.optJSONObject("patch");
        boolean off = patch == null ? arg != null && arg.optInt("on") != 0 : patch.has("skipNext") ? patch.optInt("skipNext") != 0
                : patch.has("pauseTo") ? !patch.optString("pauseTo").isEmpty() : patch.optInt("on") == 0;   // it was to turn something off
        long until = patch != null && patch.has("skipAt") ? patch.optLong("skipAt") : System.currentTimeMillis() + offsetOf(app) + 1;
        if (until > System.currentTimeMillis() + offsetOf(app)) postSkipped(app, Tx.t(off ? "AL_SKIP_STALE" : "AL_CHANGE_STALE"), "", null, 0, false, 8000L);
    }

    /** what the phone shows before the server has answered: a snooze (or an unanswered ring, up to MAX_AUTO times) rings again
     *  in `snz` minutes; a stopped timer is gone and a stopped once-alarm is off */
    private static synchronized void editLocal(Context c, String id, long at, long w, String act, int mins) {
        SharedPreferences p = Account.cache(c);
        try {
            JSONObject v = new JSONObject(p.getString("alarmsView", ""));
            JSONArray items = v.optJSONArray("items");
            for (int i = 0; items != null && i < items.length(); i++) {
                JSONObject o = items.optJSONObject(i);
                if (o == null || !id.equals(o.optString("id"))) continue;
                boolean auto = "auto".equals(act);
                if ("snooze".equals(act) || (auto && o.optInt("autos") < MAX_AUTO)) {
                    long press = w > 0 ? w : System.currentTimeMillis() + p.getLong("alarmsOff", 0);
                    long ring = Math.max(press, at) + ("snooze".equals(act) && mins > 0 ? mins : Math.max(1, o.optInt("snz", 5))) * 60000L;   // the server: max(press, at) + mins or snz
                    JSONArray f = o.optJSONArray("fires");
                    if (f == null) { f = new JSONArray(); o.put("fires", f); }
                    boolean there = false;   // the server's view may hold this snooze already: then nothing is added or counted
                    for (int j = 0; j < f.length(); j++) if (Math.abs(f.optLong(j) - ring) <= SAME_MS) there = true;
                    if (!there) {
                        f.put(ring);
                        o.put("snooze", ring);   // no notice comes for it, and the list can say when it rings again
                        if (auto) o.put("autos", o.optInt("autos") + 1);
                    }
                } else if ("stop".equals(act)) {
                    long sn = o.optLong("snooze");
                    if (o.optInt("chk") > 0 && sn > at + SAME_MS) break;   // an older fire: its awake check waits already (server/Alarms.js keeps it)
                    if (sn > 0 && at >= sn - SAME_MS) {   // the waiting 다시 알림 is turned off
                        JSONArray keep = new JSONArray();
                        for (long x : longs(o.optJSONArray("fires"))) if (Math.abs(x - sn) > SAME_MS) keep.put(x);
                        o.put("fires", keep).put("snooze", 0);
                    }
                    if ("timer".equals(o.optString("kind"))) items.remove(i);
                    else if (o.optInt("guard") != 0) checkLocal(o, at, sn, w > 0 ? w : System.currentTimeMillis() + p.getLong("alarmsOff", 0));
                    else if (o.optInt("days") == 0) o.put("on", 0);
                } else if ("awake".equals(act)) {
                    long sn = o.optLong("snooze");
                    if (o.optInt("chk") > 0 && Math.abs(sn - at) <= SAME_MS && w >= sn - CHECK_ACCEPT_MS && w < sn) {
                        JSONArray keep = new JSONArray();
                        for (long x : longs(o.optJSONArray("fires"))) if (Math.abs(x - sn) > SAME_MS) keep.put(x);
                        o.put("fires", keep).put("snooze", 0).put("chk", 0);
                        if (o.optInt("days") == 0) o.put("on", 0);
                    }
                }
                if (at >= o.optLong("live")) o.put("live", 0);   // answered: nothing is live (a 다시 알림 is a later fire)
                break;
            }
            p.edit().putString("alarmsView", v.toString()).apply();
        } catch (Exception ignored) { /* no view yet: nothing to edit */ }
    }

    /** the stop of a guard ring `at` (pressed at `w`) does not end it: an awake check `CHECK_MS` on, until the third one's ring is stopped */
    private static void checkLocal(JSONObject o, long at, long pending, long w) throws org.json.JSONException {
        if (o.optInt("chk") == 0 && o.optLong("ack") >= at) return;   // a replay onto a view that has this stop already, the last one of its round
        int chk = pending > 0 && Math.abs(pending - at) <= SAME_MS ? o.optInt("chk") : 0;   // another fire than the check's: a new round
        o.put("ack", Math.max(o.optLong("ack"), at));   // every stop, as the server: a second stop of this ring after 깼어요 starts no new check
        if (chk >= MAX_CHECK) {
            o.put("chk", 0);
            if (o.optInt("days") == 0) o.put("on", 0);
            return;
        }
        long ring = Math.max(w, at) + CHECK_MS;
        JSONArray f = o.optJSONArray("fires");
        if (f == null) f = new JSONArray();
        f.put(ring);
        o.put("fires", f).put("snooze", ring).put("chk", chk + 1).put("on", 1);
    }

    /* ------------------------------------------------------------ 잠결 끄기 방지 */

    /** a guard alarm that is on and rings, waits (다시, the awake check) or rings within 8 h: turning it off or moving it takes the sums */
    static boolean guardLocked(Item it, long serverNow) {
        if (it.guard == 0 || !it.on || it.timer()) return false;
        if (it.live > 0 || it.snooze > 0 || it.chk > 0) return true;
        for (long f : it.fires) if (f > serverNow - SAME_MS && f - serverNow <= GUARD_LOCK_MS) return true;
        return false;
    }

    /** the awake check that is open now (일어났어요?, the earliest): its item, and `at` = the ring it stands before; null when none */
    static Fire checkNow(Context c) {
        if (!moduleOn(c)) return null;
        View v = cached(c);
        if (v == null) return null;
        long server = System.currentTimeMillis() + v.offset;
        Fire best = null;
        for (Item it : v.items) {
            if (it.chk <= 0 || !it.on || server < it.snooze - CHECK_ASK_MS || server >= it.snooze) continue;
            if (best == null || it.snooze < best.at) best = new Fire(it, it.snooze);
        }
        return best;
    }

    /** 일어났어요?: a notice for every check that is open (this phone's alarms or not), an exact wake for the next one to open */
    private static void checks(Context app, View v, long localNow) {
        Intent wakeUp = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.CHECK);
        PendingIntent pi = PendingIntent.getBroadcast(app, RC_CHECK, wakeUp, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        java.util.Set<String> open = new java.util.HashSet<>();
        long next = 0;
        if (v != null) for (Item it : v.items) {
            long server = localNow + v.offset;
            if (it.chk <= 0 || !it.on || it.snooze <= server) continue;
            if (server >= it.snooze - CHECK_ASK_MS) {
                open.add(it.id);
                askCheck(app, it, server);
            } else {
                long when = it.snooze - CHECK_ASK_MS - v.offset;
                if (next == 0 || when < next) next = when;
            }
        }
        if (next == 0) {
            AlarmManager am = app.getSystemService(AlarmManager.class);
            if (am != null) am.cancel(pi);
        } else {
            AlarmRing.wake(app, next, pi);
        }
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            for (android.service.notification.StatusBarNotification sbn : nm.getActiveNotifications()) {
                String tag = sbn.getTag();
                if (sbn.getId() == NOTE_CHECK && tag != null && !open.contains(tag)) nm.cancel(tag, NOTE_CHECK);
            }
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /** once per check: a heads-up notice with 깼어요 and a full-screen AlarmActivity (opened at once where the overlay permission allows) */
    private static void askCheck(Context app, Item it, long server) {
        SharedPreferences p = Account.cache(app);
        if (p.getLong("alarmsAsked:" + it.id, 0) == it.snooze) return;
        p.edit().putLong("alarmsAsked:" + it.id, it.snooze).apply();
        Intent open = new Intent(app, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra("check", true).setData(noticeData(it.id, it.snooze));
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            nm.createNotificationChannel(new NotificationChannel("alarm_check", Tx.t("AL_CHECK_TITLE"), NotificationManager.IMPORTANCE_HIGH));
            PendingIntent full = PendingIntent.getActivity(app, RC_CHECK, open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            Intent yes = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.AWAKE).putExtra("id", it.id).putExtra("at", it.snooze)
                    .setData(noticeData(it.id, it.snooze));
            nm.notify(it.id, NOTE_CHECK, new Notification.Builder(app, "alarm_check")
                    .setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(Tx.t("AL_CHECK_TITLE"))
                    .setContentText(Tx.t("AQ_SNZ_PENDING", clock(it.snooze)))
                    .setCategory(Notification.CATEGORY_ALARM)
                    .setVisibility(Notification.VISIBILITY_PUBLIC)
                    .setTimeoutAfter(Math.max(1000L, it.snooze - server))
                    .setContentIntent(full)
                    .setFullScreenIntent(full, true)
                    .addAction(action(app, Tx.t("AL_AWAKE"), PendingIntent.getBroadcast(app, RC_AWAKE, yes, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)))
                    .build());
        } catch (RuntimeException ignored) { /* notifications are off: the ring at the end of the check still comes */ }
        try { if (android.provider.Settings.canDrawOverlays(app)) app.startActivity(open); }
        catch (RuntimeException ignored) { /* the notice is there */ }
    }

    /** a ring goes, a check waits or a ring is close: not a moment to install an update (it ends our process) */
    static boolean busy(Context c) {
        if (AlarmRing.ringing()) return true;
        if (!moduleOn(c)) return false;
        View v = cached(c);
        if (v == null) return false;
        long server = System.currentTimeMillis() + v.offset;
        for (Item it : v.items) {
            if (!it.phoneRings()) continue;
            if (it.chk > 0 && it.snooze > server - RING_LATE_MS) return true;
            for (long t : times(it)) if (t - server < BUSY_AHEAD_MS && server - t < RING_LATE_MS && !handled(c, it.id, t)) return true;
        }
        return false;
    }

    /** 깼어요: the awake check of (id, at) is answered and the alarm is done; false when that check is not open (any more) */
    static boolean awake(Context c, String id, long at) {
        final Context app = c.getApplicationContext();
        View v = cached(app);
        Item it = v == null ? null : v.find(id);
        long w = System.currentTimeMillis() + offsetOf(app);
        if (it == null || it.chk <= 0 || Math.abs(it.snooze - at) > SAME_MS || w < it.snooze - CHECK_ACCEPT_MS || w >= it.snooze) return false;
        markHandled(app, id, it.snooze);
        editLocal(app, id, it.snooze, w, "awake", 0);
        send(app, id, it.snooze, "awake", w, 0, 0);
        return true;
    }

    /* ------------------------------------------------------------ 놓친 알람 */

    private static void missed(Context app, Fire f) {
        AlarmTrace.log(app, "end", f.item.id, f.at, "act=missed");
        markHandled(app, f.item.id, f.at);
        missedCard(app, f.item, f.at);
        final String id = f.item.id;
        final long at = f.at;
        NET.execute(() -> {
            try {
                synchronized (Alarms.class) {
                    JSONArray a = outbox(app);
                    a.put(new JSONObject().put("req", Notes.newRequest()).put("id", id).put("at", at).put("act", "missed")
                            .put("w", System.currentTimeMillis() + offsetOf(app)));
                    outboxPut(app, a);
                }
                flush(app);
                AlarmTrace.send(app);
            } catch (Exception ignored) { /* plain values */ }
        });
    }

    /** a hard fire over a day old that nobody answered: no ring (a phone switched on after a holiday does not ring for last week),
     *  one 놓친 알람 card per (id, at) kept here, nothing sent. The alarm stays on the server's list as not turned off. */
    private static void forgotten(Context app, Fire f) {
        markHandled(app, f.item.id, f.at);
        if (rememberLate(app, f.item.id, f.at)) {
            AlarmTrace.log(app, "end", f.item.id, f.at, "act=missed");
            missedCard(app, f.item, f.at);
        }
    }

    /** the one card of a ring nobody answered: "놓친 알람" with the time and the label */
    static void missedCard(Context app, Item it, long at) {
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            NotificationChannel ch = new NotificationChannel(CHANNEL_MISSED, Tx.t("AL_CH_MISSED"), NotificationManager.IMPORTANCE_DEFAULT);
            nm.createNotificationChannel(ch);
            Notification.Builder nb = new Notification.Builder(app, CHANNEL_MISSED)
                    .setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(Tx.t("AL_MISSED"))
                    .setContentText(describe(it, at))
                    .setWhen(at - offsetOf(app))
                    .setShowWhen(true)
                    .setAutoCancel(true)
                    .setContentIntent(showIntent(app));
            long next = nextAfter(it.fires, at, 0);   // the ring after the missed one is named too
            if (next > 0) nb.setStyle(new Notification.BigTextStyle().bigText(describe(it, at) + "\n"
                    + Tx.t("AL_NEXT_RING", ClockAlarms.dayText(next, offsetOf(app), System.currentTimeMillis()), clock(next))));
            Notification n = nb.build();
            nm.notify(MISSED_NOTE + (int) (Math.abs(at / 60000L) % 40), n);
        } catch (RuntimeException ignored) { /* notifications are off: the server still hears it was missed */ }
    }

    private static long offsetOf(Context c) {
        return Account.cache(c).getLong("alarmsOff", 0);
    }

    /* ------------------------------------------------------------ texts */

    /** "7:30 기상" (the label after the time; a timer or an alarm with no label gets its kind) */
    static String describe(Item it, long serverAt) {
        return clock(serverAt) + " " + title(it);
    }

    /** the label, else the kind ("알람" / "타이머") */
    static String title(Item it) {
        if (!it.label.isEmpty()) return it.label;
        return it.timer() ? Tx.t("AL_TIMER") : Tx.t("B_ALARM");
    }

    /** the time of day of a server ms on this phone's clock */
    static String clock(long serverMs) {
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.setTimeInMillis(serverMs);
        return String.format(Locale.ROOT, "%d:%02d", cal.get(java.util.Calendar.HOUR_OF_DAY), cal.get(java.util.Calendar.MINUTE));
    }

    /** a notification button */
    static Notification.Action action(Context c, String title, PendingIntent pi) {
        return new Notification.Action.Builder(Icon.createWithResource(c, R.drawable.ic_tailmon), title, pi).build();
    }
}
