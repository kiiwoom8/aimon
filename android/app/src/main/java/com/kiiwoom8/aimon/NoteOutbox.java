package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.ConnectivityManager;
import android.net.Network;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Iterator;
import java.util.List;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;

/* The 메모 changes that have not reached the server (docs/ANDROID.md "메모"). A note added, ticked, edited or deleted is put here
   at once and saved in the account's cache, so it survives with no connection and a killed process; one worker sends the oldest
   change first, each with the request id it got when it was made (a repeat is the same change; an add also carries the note's
   own id, so the server knows it even after it forgot the request). A connection failure stops the worker and it tries again
   after 5, 15, 30 s, then every 60 s, and at once when a network appears; an answer of the server (done, refused, note gone)
   ends the change. The sheet draws the remembered list with these changes on top (apply). */
final class NoteOutbox {
    private NoteOutbox() {}

    private static final String KEY = "noteOutbox";
    private static final String DRAFT = "noteDraft";   // NoteActivity's
    private static final long[] BACKOFF_S = {5, 15, 30, 60};

    /** one change: op "add" (id = the new note's id, text, due), "set" (patch) or "del" */
    static final class Op {
        String req = "", op = "", id = "", text = "";
        long due, at;
        int k;   // an add: 0 = 할 일, 1 = 메모장
        int pin, c;   // an add: pinned, colour 0..11 (only a server with feat >= 2 is sent them)
        JSONObject patch = new JSONObject();

        JSONObject json() throws Exception {
            return new JSONObject().put("req", req).put("op", op).put("id", id).put("text", text).put("due", due)
                    .put("k", k).put("pin", pin).put("c", c).put("patch", patch).put("at", at);
        }

        static Op of(JSONObject o) {
            Op p = new Op();
            p.req = o.optString("req");
            p.op = o.optString("op");
            p.id = o.optString("id");
            p.text = o.optString("text");
            p.due = o.optLong("due");
            p.at = o.optLong("at");
            p.k = o.optInt("k") == 1 ? 1 : 0;
            p.pin = o.optInt("pin") == 1 ? 1 : 0;
            p.c = Math.max(0, Math.min(NoteStyle.COLORS - 1, o.optInt("c")));
            JSONObject pt = o.optJSONObject("patch");
            p.patch = pt == null ? new JSONObject() : pt;
            return p;
        }

        Op copy() {
            Op p = new Op();
            p.req = req; p.op = op; p.id = id; p.text = text; p.due = due; p.at = at; p.k = k; p.pin = pin; p.c = c;
            try { p.patch = new JSONObject(patch.toString()); } catch (Exception e) { p.patch = new JSONObject(); }
            return p;
        }
    }

    /** the open sheet (main thread): told of a change the server refused; true = it showed the problem and took the text back */
    interface Sink {
        boolean refused(Op op, String why);
    }

    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final ScheduledExecutorService WORKER = Executors.newSingleThreadScheduledExecutor(r -> {
        Thread t = new Thread(r, "aimon-notes-out");
        t.setDaemon(true);
        return t;
    });

    private static List<Op> ops = new ArrayList<>();   // guarded by the class lock
    private static String loadedFor;                   // the device the loaded ops belong to; null = not loaded
    private static String inflight = "";               // the request id being sent now
    private static boolean offline;                    // the last send failed for a connection reason
    private static int tries;
    private static ScheduledFuture<?> scheduled;
    private static boolean watching;                   // the network callback is registered
    private static Sink sink;                          // main thread

    static void watch(Sink s) { sink = s; }

    static boolean watching(Sink s) { return sink == s; }

    /* ------------------------------------------------------------ the queue */

    /* the ops of the current device (the class lock held); another sign-in's ops are dropped, never sent */
    private static void load(Context c) {
        String device = Account.device(c);
        if (device.equals(loadedFor)) return;
        ops = new ArrayList<>();
        loadedFor = device;
        if (device.isEmpty()) return;
        SharedPreferences p = Account.cache(c);
        try {
            JSONObject o = new JSONObject(p.getString(KEY, "{}"));
            if (!device.equals(o.optString("device"))) {
                if (o.has("device")) p.edit().remove(KEY).commit();
                return;
            }
            JSONArray a = o.optJSONArray("ops");
            for (int i = 0; a != null && i < a.length(); i++) {
                JSONObject j = a.optJSONObject(i);
                if (j != null && !j.optString("req").isEmpty() && !j.optString("id").isEmpty()) ops.add(Op.of(j));
            }
        } catch (Exception e) {
            ops = new ArrayList<>();
        }
    }

    private static void save(Context c) {
        if (loadedFor == null || loadedFor.isEmpty()) return;
        try {
            SharedPreferences.Editor e = Account.cache(c).edit();
            if (ops.isEmpty()) e.remove(KEY);
            else {
                JSONArray a = new JSONArray();
                for (Op op : ops) a.put(op.json());
                e.putString(KEY, new JSONObject().put("device", loadedFor).put("ops", a).toString());
            }
            e.commit();   // not apply(): the change must survive a process kill right after
        } catch (Exception ignored) { /* kept in memory */ }
    }

    /** a copy of the waiting changes, the oldest first */
    static synchronized List<Op> pending(Context c) {
        load(c);
        List<Op> out = new ArrayList<>();
        for (Op o : ops) out.add(o.copy());
        return out;
    }

    static synchronized boolean isEmpty(Context c) {
        load(c);
        return ops.isEmpty();
    }

    /** true when the last send failed for a connection reason and changes are waiting */
    static synchronized boolean offline(Context c) {
        load(c);
        return offline && !ops.isEmpty();
    }

    /** a new note (kind 0 = 할 일, 1 = 메모장; a memo has no time), drawn at once, last in its list, and sent when it can be; the
     *  id is Notes.newNoteId() */
    static void add(Context c, String id, String text, long due, int kind) { add(c, id, text, due, kind, 0, 0); }

    /** the same with a pin (1) and a colour (0..11): the note is made that way (a server with feat >= 2) */
    static void add(Context c, String id, String text, long due, int kind, int pin, int colour) {
        Op o = make("add", id);
        o.text = text;
        o.pin = pin == 1 ? 1 : 0;
        o.c = Math.max(0, Math.min(NoteStyle.COLORS - 1, colour));
        o.k = kind == 1 ? 1 : 0;
        o.due = o.k == 1 ? 0 : Math.max(0, due);
        put(c, o);
    }

    /** a change of a note: {text}, {due}, {done: 1 / 0}, {after: id} (right after that note in its list, "" = the top), {k: 0 / 1};
     *  with a server of feat >= 2 also {pin: 1 / 0}, {c: 0..11} and {arc: 1 / 0} (to the archive / back out of it) */
    static void set(Context c, String id, JSONObject patch) {
        if (patch == null || patch.length() == 0) return;
        Op o = make("set", id);
        o.patch = patch;
        put(c, o);
    }

    /** a deletion; a note whose add still waits is simply never sent */
    static void del(Context c, String id) {
        Context app = c.getApplicationContext();
        synchronized (NoteOutbox.class) {
            load(app);
            List<Op> next = new ArrayList<>();
            boolean hadAdd = false, kept = false;
            for (Op o : ops) {
                if (!o.id.equals(id)) { next.add(o); continue; }
                if (o.op.equals("add")) hadAdd = true;
                if (o.req.equals(inflight)) { next.add(o); kept = true; }   // already on its way: the deletion follows it
            }
            if (!hadAdd || kept) next.add(make("del", id));
            ops = next;
            save(app);
        }
        Notes.changed();
        kick(app);
    }

    private static Op make(String op, String id) {
        Op o = new Op();
        o.req = Notes.newRequest();
        o.op = op;
        o.id = id;
        o.at = Notes.serverNow();
        return o;
    }

    private static void put(Context c, Op o) {
        Context app = c.getApplicationContext();
        synchronized (NoteOutbox.class) {
            load(app);
            ops.add(o);
            save(app);
        }
        Notes.changed();
        kick(app);
    }

    /* ------------------------------------------------------------ the merge */

    private static final long LAST = Long.MAX_VALUE / 4;   // an ord that sorts after every real one until renumber()

    /** what the sheet draws: base (the server's list; may be null) with the waiting changes on top, in the server's order (open
     *  to-dos, open memos, done to-dos). An add goes last in its list; an add whose id the base already holds is the server's note;
     *  a move (patch.after) puts the note right after that open note of its list ("" = first), and does nothing when that note is not
     *  there; patch.k moves a note to the other list, last (to the memos: no time, not done). Every note a change waits for is
     *  marked pending. */
    static List<Notes.Item> apply(List<Notes.Item> base, List<Op> waiting, long serverNow) {
        List<Notes.Item> out = new ArrayList<>();
        if (base != null) for (Notes.Item it : base) { Notes.Item c = it.copy(); c.pending = false; out.add(c); }
        renumber(out);
        for (Op o : waiting) {
            Notes.Item at = find(out, o.id);
            switch (o.op) {
                case "add":
                    if (at == null) {
                        Notes.Item n = new Notes.Item();
                        n.id = o.id; n.text = o.text; n.at = o.at; n.pending = true;
                        n.k = o.k == 1 ? 1 : 0;
                        n.due = n.k == 1 ? 0 : o.due;
                        n.pin = o.pin; n.c = o.c;
                        n.ord = LAST;
                        out.add(n);
                    } else at.pending = true;
                    break;
                case "set":
                    if (at == null) {   // an archived note coming back: it shows in its list at once (the archive was read for it)
                        Notes.Item back = o.patch.has("arc") && o.patch.optInt("arc") == 0 ? Notes.arcFind(o.id) : null;
                        if (back != null) {
                            back.arc = 0; back.pending = true; back.ord = LAST;
                            out.add(back);
                        }
                        break;
                    }
                    at.pending = true;
                    if (o.patch.has("arc") && o.patch.optInt("arc") == 1) { out.remove(at); break; }   // in the archive now: out of the list
                    if (o.patch.has("text")) at.text = o.patch.optString("text");
                    if (o.patch.has("due") && at.k == 0) at.due = o.patch.optLong("due");
                    if (o.patch.has("done") && at.k == 0) {
                        if (o.patch.optLong("done") != 0) at.done = at.done != 0 ? at.done : Math.max(1, serverNow);
                        else if (at.done != 0) { at.done = 0; at.ord = LAST; }
                    }
                    if (o.patch.has("pin") && at.done == 0) {
                        int pin = o.patch.optInt("pin") == 1 ? 1 : 0;
                        if (pin != at.pin) {   // the server's rule (Notes.js): pin = last among the pinned, unpin = first among the unpinned
                            at.pin = pin;
                            if (pin == 1) at.ord = LAST;
                            else {
                                for (Notes.Item x : out) if (x != at && x.done == 0 && x.k == at.k && x.pin == 0 && x.ord > 0 && x.ord < LAST) x.ord++;
                                at.ord = 1;
                            }
                        }
                    }
                    if (o.patch.has("c")) at.c = Math.max(0, Math.min(NoteStyle.COLORS - 1, o.patch.optInt("c")));
                    if (o.patch.has("seen")) at.seen = o.patch.optLong("seen") != 0 ? Math.max(1, serverNow) : 0;
                    if (o.patch.has("k")) {
                        int k = o.patch.optInt("k") == 1 ? 1 : 0;
                        if (k != at.k) {
                            at.k = k;
                            at.ord = LAST;
                            if (k == 1) { at.due = 0; at.done = 0; }
                        }
                    }
                    if (o.patch.has("after") && at.done == 0) moveAfter(out, at, o.patch.optString("after"));
                    break;
                case "del":
                    if (at != null) out.remove(at);
                    break;
                default:
                    break;
            }
            renumber(out);
        }
        return out;
    }

    /* the open note `at` goes right after the open note `after` of its list ("" = first); an unknown or foreign id = no move */
    private static void moveAfter(List<Notes.Item> out, Notes.Item at, String after) {
        List<Notes.Item> list = new ArrayList<>();
        for (Notes.Item it : out) if (it.done == 0 && it.k == at.k) list.add(it);
        list.remove(at);
        int pos = 0;
        if (!after.isEmpty()) {
            Notes.Item ref = null;
            for (Notes.Item it : list) if (it.id.equals(after)) ref = it;
            if (ref == null) return;
            pos = list.indexOf(ref) + 1;
        }
        list.add(pos, at);
        for (int i = 0; i < list.size(); i++) list.get(i).ord = i + 1;
    }

    /* sorted by the server's rule, then every open note gets its place 1..n in its list */
    private static void renumber(List<Notes.Item> out) {
        Notes.sort(out);
        long[] n = new long[2];
        for (Notes.Item it : out) if (it.done == 0) it.ord = ++n[it.k == 1 ? 1 : 0];
        Notes.sort(out);
    }

    private static Notes.Item find(List<Notes.Item> list, String id) {
        for (Notes.Item it : list) if (it.id.equals(id)) return it;
        return null;
    }

    /** the list for the sheet: the remembered one with the waiting changes; null when there is neither */
    static List<Notes.Item> shown(Context c) {
        List<Notes.Item> base = Notes.remembered(c);
        List<Op> waiting = pending(c);
        if (base == null && waiting.isEmpty()) return null;
        return apply(base, waiting, Notes.serverNow());
    }

    /* ------------------------------------------------------------ the worker */

    /** send what waits: now (a change was made, the service or the sheet started, a network appeared) */
    static void kick(Context c) {
        final Context app = c.getApplicationContext();
        watchNetwork(app);
        synchronized (NoteOutbox.class) {
            if (scheduled != null) scheduled.cancel(false);
            scheduled = WORKER.schedule(() -> run(app), 0, TimeUnit.MILLISECONDS);
        }
    }

    private static void watchNetwork(Context app) {
        synchronized (NoteOutbox.class) {
            if (watching) return;
            watching = true;
        }
        try {
            ConnectivityManager cm = app.getSystemService(ConnectivityManager.class);
            if (cm == null) return;
            cm.registerDefaultNetworkCallback(new ConnectivityManager.NetworkCallback() {
                @Override public void onAvailable(Network network) {
                    boolean waiting;
                    synchronized (NoteOutbox.class) { waiting = loadedFor == null || !ops.isEmpty(); }
                    if (waiting) kick(app);
                }
            });
        } catch (RuntimeException ignored) { /* the timer still retries */ }
    }

    private static void later(Context app) {
        long s = BACKOFF_S[Math.min(tries, BACKOFF_S.length - 1)];
        tries++;
        synchronized (NoteOutbox.class) {
            scheduled = WORKER.schedule(() -> run(app), s, TimeUnit.SECONDS);
        }
    }

    private static void run(Context app) {
        while (true) {
            Op op;
            String device;
            synchronized (NoteOutbox.class) {
                load(app);
                inflight = "";
                if (ops.isEmpty() || !Account.signedIn(app)) { offline = false; tries = 0; return; }
                op = ops.get(0).copy();
                inflight = op.req;
                device = loadedFor;
            }
            Exception failure = null;
            JSONObject view = null;
            try {
                if (op.op.equals("add")) view = Notes.add(app, op.req, op.text, op.due, op.id, op.k, op.pin, op.c);
                else if (op.op.equals("set")) view = Notes.set(app, op.req, op.id, op.patch);
                else view = Notes.del(app, op.req, op.id);
            } catch (Exception e) {
                failure = e;
            }
            boolean same = device.equals(Account.device(app));
            if (failure == null) {
                if (same) Notes.remember(app, view);   // before the change leaves the queue: the sheet never shows a gap
                finish(app, device, op, false);
                synchronized (NoteOutbox.class) { offline = false; tries = 0; }
                Notes.changed();
                continue;
            }
            String m = String.valueOf(failure.getMessage());
            boolean refused = m.startsWith("invalid_argument:") || m.startsWith("busy:");
            if (Notes.gone(failure) || refused) {
                finish(app, device, op, true);
                synchronized (NoteOutbox.class) { offline = false; tries = 0; }
                if (!same) continue;
                if (refused) report(app, op, Notes.problem(failure));
                else try { Notes.remember(app, Notes.view(app)); } catch (Exception ignored) { /* the next read */ }
                Notes.changed();
                continue;
            }
            synchronized (NoteOutbox.class) { inflight = ""; offline = true; }
            Notes.changed();
            later(app);
            return;
        }
    }

    /* the change is over: it leaves the queue; one that was refused or whose note is gone takes the later changes of that note
       with it */
    private static void finish(Context app, String device, Op op, boolean dropRest) {
        synchronized (NoteOutbox.class) {
            inflight = "";
            if (!device.equals(loadedFor)) return;
            for (Iterator<Op> it = ops.iterator(); it.hasNext(); ) {
                Op o = it.next();
                if (o.req.equals(op.req) || (dropRest && o.id.equals(op.id))) it.remove();
            }
            save(app);
        }
    }

    /* a refused change: the open sheet shows why; an add that nobody shows goes back into the draft, so nothing typed is lost */
    private static void report(Context app, Op op, String why) {
        MAIN.post(() -> {
            boolean shown = false;
            if (sink != null) {
                try { shown = sink.refused(op, why); } catch (RuntimeException ignored) { /* below */ }
            }
            if (shown) return;
            if (op.op.equals("add")) keepText(app, op.text);
            try { Toast.makeText(app, why, Toast.LENGTH_LONG).show(); } catch (RuntimeException ignored) { /* no toast */ }
        });
    }

    /** put a text in front of the saved draft (NoteActivity's) */
    static void keepText(Context app, String text) {
        SharedPreferences p = Account.cache(app);
        String old = p.getString(DRAFT, "");
        p.edit().putString(DRAFT, old.trim().isEmpty() ? text : text + "\n" + old).apply();
    }
}
