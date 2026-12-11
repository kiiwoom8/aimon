package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;

/* The account's stopwatch and world clock (server `clock` document, docs/SERVER.md "알람": `clock {}` and `clockSet {req, cities?,
   sw?}` answer `{now, seq, cities, sw, swrev}`), the same on the PC, the phone and the web page. The phone keeps the last answer
   (`clockView` in the account's cache), and the presses of the stopwatch and the changes of the cities wait in a queue laid over it, so
   the sheet shows each at once and the server hears them in order, in the background.

   The stopwatch is a state, not a count: {on, start (the server's clock, ms), acc, laps}; the time shown is acc + (on ? now - start : 0)
   on the server's clock, which this phone knows as the offset of the answer's `now` from its own clock (as Alarms.offsetOf). A press is
   kept as an action with the time it was pressed (start, stop, lap, reset) and is worked out from the server's latest state when it is
   sent: `clockSet` with `sw` must carry `baseSwRev`, and when another device pressed first the answer is `stored:false` with its state,
   on which the same action is worked out once more. A lap is the elapsed time at the press; a lap never drops silently: the 100th is
   refused in words, and an action that cannot be sent says why and goes. */
final class ClockState {
    private ClockState() {}

    static final int MAX_LAPS = 99, MAX_CITIES = 20, TRIES = 4;

    static final class Sw {
        boolean on;
        long start, acc;
        long[] laps = new long[0];

        long elapsed(long serverNow) { return acc + (on ? Math.max(0, serverNow - start) : 0); }

        Sw copy() {
            Sw o = new Sw();
            o.on = on; o.start = start; o.acc = acc; o.laps = laps.clone();
            return o;
        }

        JSONObject json() throws org.json.JSONException {
            JSONArray l = new JSONArray();
            for (long x : laps) l.put(x);
            return new JSONObject().put("on", on ? 1 : 0).put("start", start).put("acc", acc).put("laps", l);
        }
    }

    static final class View {
        long now, seq, rev;
        long offset;                      // the server's clock minus this phone's (ms)
        List<String> cities = new ArrayList<>();
        Sw sw = new Sw();

        View copy() {
            View o = new View();
            o.now = now; o.seq = seq; o.rev = rev; o.offset = offset; o.cities = new ArrayList<>(cities); o.sw = sw.copy();
            return o;
        }

        /** the server's clock now, by this phone's clock */
        long serverNow() { return System.currentTimeMillis() + offset; }
    }

    /** one press or change, kept until the server has it */
    static final class Act {
        final String kind;                // start, stop, lap, reset, cities
        final long w;                     // when it was pressed, on the server's clock
        final List<String> cities;
        final String req = "ph" + UUID.randomUUID().toString().replace("-", "").substring(0, 24);
        final Account.Id owner;           // who pressed: it goes out as that account, or not at all (a sign-out and sign-in meanwhile)

        Act(String kind, long w, List<String> cities, Account.Id owner) { this.kind = kind; this.w = w; this.cities = cities; this.owner = owner; }
    }

    private static final Object LOCK = new Object();
    private static final ExecutorService NET = Executors.newSingleThreadExecutor();
    private static final List<Act> queue = new ArrayList<>();
    private static boolean pumping;
    private static volatile Runnable watcher;
    private static volatile Consumer<String> errors;
    private static final android.os.Handler MAIN = new android.os.Handler(android.os.Looper.getMainLooper());

    static void watch(Runnable draw, Consumer<String> failed) { watcher = draw; errors = failed; }

    static boolean watching(Runnable draw) { return watcher == draw; }

    private static void changed() {
        Runnable w = watcher;
        if (w != null) MAIN.post(w);
    }

    /* ------------------------------------------------------------ the saved answer */

    static View parse(JSONObject v, long offset) {
        View out = new View();
        out.now = v.optLong("now");
        out.seq = v.optLong("seq");
        out.rev = v.optLong("swrev");
        out.offset = offset;
        JSONArray c = v.optJSONArray("cities");
        for (int i = 0; c != null && i < c.length(); i++) {
            String id = c.optString(i);
            if (!id.isEmpty()) out.cities.add(id);
        }
        JSONObject s = v.optJSONObject("sw");
        if (s != null) {
            out.sw.on = s.optInt("on") != 0;
            out.sw.start = Math.max(0, s.optLong("start"));
            out.sw.acc = Math.max(0, s.optLong("acc"));
            JSONArray l = s.optJSONArray("laps");
            long[] laps = new long[l == null ? 0 : Math.min(MAX_LAPS, l.length())];
            for (int i = 0; i < laps.length; i++) laps[i] = Math.max(0, l.optLong(i));
            out.sw.laps = laps;
        }
        return out;
    }

    /** the last answer this phone had (null before the first); the cache is the account's */
    static synchronized View cached(Context c) {
        SharedPreferences p = Account.cache(c);
        String raw = p.getString("clockView", "");
        if (raw.isEmpty()) return null;
        try {
            return parse(new JSONObject(raw), p.getLong("clockOff", 0));
        } catch (Exception e) {
            return null;
        }
    }

    /** an answer of `clock` or `clockSet` kept as the view; false when an older one */
    static synchronized boolean store(Context c, Account.Id owner, JSONObject v) {
        if (v == null || !v.has("sw") || !Account.signedIn(c) || !Account.owns(c, owner)) return false;
        SharedPreferences p = Account.cache(c);
        View old = cached(c);
        if (old != null && v.optLong("seq") < old.seq) return false;
        long now = v.optLong("now");
        p.edit().putString("clockView", v.toString())
                .putLong("clockOff", now > 0 ? now - System.currentTimeMillis() : p.getLong("clockOff", 0)).apply();
        return true;
    }

    /** reads the account's clock and keeps it (any thread but main) */
    static void fetch(Context c, int timeoutMs) throws Exception {
        Account.Id owner = Account.ensure(c);
        store(c, owner, Alarms.call(c, owner, "clock", null, timeoutMs));
        changed();
    }

    /* ------------------------------------------------------------ what the sheet shows: the answer with the waiting presses on it */

    /** What one action does to a stopwatch, as the server will have it; null when it changes nothing (start of a running one). */
    static Sw step(Sw s, Act a) {
        switch (a.kind) {
            case "start":
                if (s.on) return null;
                Sw r = s.copy();
                r.on = true;
                r.start = a.w;
                return r;
            case "stop":
                if (!s.on) return null;
                r = s.copy();
                r.acc = s.acc + Math.max(0, a.w - s.start);
                r.on = false;
                r.start = 0;
                return r;
            case "lap":
                if (!s.on || s.laps.length >= MAX_LAPS) return null;
                r = s.copy();
                r.laps = java.util.Arrays.copyOf(s.laps, s.laps.length + 1);
                r.laps[s.laps.length] = s.elapsed(a.w);
                return r;
            case "reset":
                if (!s.on && s.acc == 0 && s.laps.length == 0) return null;
                r = new Sw();
                return r;
            default:
                return null;
        }
    }

    /** the view as the sheet draws it (null before the first answer) */
    static View shown(Context c) {
        View v = cached(c);
        if (v == null) return null;
        synchronized (LOCK) {
            for (Act a : queue) {
                if (!Account.owns(c, a.owner)) continue;   // another account's press
                if (a.kind.equals("cities")) v.cities = new ArrayList<>(a.cities);
                else {
                    Sw n = step(v.sw, a);
                    if (n != null) v.sw = n;
                }
            }
        }
        return v;
    }

    /* ------------------------------------------------------------ the presses */

    /** A press of the stopwatch ("start", "stop", "lap", "reset"). Returns false with nothing queued when there is nothing to
     *  press on yet (no answer read) or the lap list is full (the caller says so). */
    static boolean press(Context c, String kind) {
        View v = shown(c);
        Account.Id owner = Account.current(c);
        if (v == null || owner == null) return false;
        if (kind.equals("lap") && v.sw.laps.length >= MAX_LAPS) return false;
        enqueue(c, new Act(kind, v.serverNow(), null, owner));
        return true;
    }

    /** the whole list of cities as it should be */
    static void setCities(Context c, List<String> cities) {
        View v = shown(c);
        Account.Id owner = Account.current(c);
        if (owner == null) {
            Consumer<String> f = errors;
            if (f != null) f.accept(Tx.t("CK_NOT_SIGNED"));
            return;
        }
        enqueue(c, new Act("cities", v == null ? System.currentTimeMillis() : v.serverNow(), new ArrayList<>(cities), owner));
    }

    private static void enqueue(Context c, Act a) {
        final Context app = c.getApplicationContext();
        synchronized (LOCK) {
            queue.add(a);
            if (pumping) { changed(); return; }
            pumping = true;
        }
        changed();
        NET.execute(() -> pump(app));
    }

    /* what to send for an action on the server's latest state: null = nothing to send */
    private static JSONObject build(Act a, View base) throws org.json.JSONException {
        JSONObject arg = new JSONObject().put("req", a.req);
        if (a.kind.equals("cities")) return arg.put("cities", new JSONArray(a.cities));
        Sw n = step(base.sw, a);
        if (n == null) return null;
        return arg.put("sw", n.json()).put("baseSwRev", base.rev);
    }

    private static void pump(Context app) {
        while (true) {
            Act a;
            synchronized (LOCK) {
                if (queue.isEmpty()) { pumping = false; return; }
                a = queue.get(0);
            }
            String error = null;
            for (int tries = 0; tries < TRIES && Account.owns(app, a.owner); tries++) {   // a press of an account that went is dropped, never sent as the next one
                try {
                    View base = cached(app);
                    if (base == null) { store(app, a.owner, Alarms.call(app, a.owner, "clock", null, 20000)); base = cached(app); }
                    JSONObject arg = base == null ? null : build(a, base);
                    if (arg == null) break;   // nothing to change on the server's state (it is started already)
                    JSONObject out = Alarms.call(app, a.owner, "clockSet", arg, 20000);
                    store(app, a.owner, out);
                    if (!(out.has("stored") && !out.optBoolean("stored", true))) break;   // stored, or a repeat (`repeat: true`, no `stored`)
                    if (tries == TRIES - 1) error = a.kind.equals("cities") ? Tx.t("AL_CHANGE_STALE") : Tx.t("CK_SW_BUSY");   // other devices keep pressing: tell, never drop it silently
                } catch (Exception e) {
                    error = Alarms.reason(e);
                    break;
                }
            }
            synchronized (LOCK) { queue.remove(a); }
            final String why = error;
            MAIN.post(() -> {
                Consumer<String> f = errors;
                if (why != null && f != null) f.accept(why);
                Runnable w = watcher;
                if (w != null) w.run();
            });
        }
    }

    /** the number of presses still on their way (the emulator test waits on it) */
    static int pending() {
        synchronized (LOCK) { return queue.size(); }
    }
}
