package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/* The account's 바로가기 as the server keeps them (server/Links.js; docs/SERVER.md "Shortcuts"): no limit on how many, each a
   web address (`web`) or an app of a phone (`app`, a package name; only a phone adds one and only a phone shows one). A
   program of a PC (`pc`) stays on the account and out of sight here. The list is read in pages (`links`), kept in a file
   (files/links-<device>.json: the list can be far bigger than a SharedPreferences value) and followed by its change number:
   the presence long poll names `linkmeta` when it moved (TailmonService.poll), and a read after a change asks only for what
   changed since (a delta; the whole list again when the server says `full` or the answer is paged).

   The bubble (PetBubble) lists every shortcut in the one canonical order (canonical: pinned, folders, ord, id; Kim 2026-12-12:
   "shortcut sequence not applied"), apps among the web addresses, a row's number its place in that list; a row dragged to a
   new place is `move`. Only while the list is not there (no account, not read yet) it falls back to the 30 slots of the `slots`
   document. Every change is one call under a request id (a lost answer asked
   again is never done twice) and shows at once from the cache. */
final class Links {
    /** one shortcut the phone shows */
    static final class Item {
        final String id, label, kind, target, fold;
        final double ord;     // the server's order inside the folder (a double: a move lands between two neighbours)
        final int uses;
        final boolean pin;
        final long icon;      // the server's icon number (0: none); an app's own icon comes from the package manager
        final Uri url;        // web: the address; app: package:<name>
        Item(String id, String label, String kind, String target, String fold, double ord, boolean pin, int uses, long icon) {
            this.id = id; this.label = label; this.kind = kind; this.target = target; this.fold = fold;
            this.ord = ord; this.pin = pin; this.uses = uses; this.icon = icon;
            this.url = "app".equals(kind) ? Uri.parse("package:" + target) : ShortcutsActivity.target(target);
        }
        boolean app() { return "app".equals(kind); }
        Item with(boolean pin, int uses) { return new Item(id, label, kind, target, fold, ord, pin, uses, icon); }
    }

    static final class Folder {
        final String id, name, parent;
        Folder(String id, String name, String parent) { this.id = id; this.name = name; this.parent = parent; }
    }

    /** the list as of change number `seq`; never edited, replaced */
    static final class State {
        final long seq;
        final List<Item> items;
        final Set<String> slotted;   // the ids the slot map names (the numbered slots 1-30 of the bubble)
        final List<Folder> folders;
        State(long seq, List<Item> items, Set<String> slotted, List<Folder> folders) {
            this.seq = seq; this.items = items; this.slotted = slotted; this.folders = folders;
        }
    }

    interface Done { void done(String message); }   // on the UI thread; "" when it went well

    static final int ROW_MAX = 300;   // the bubble's rows (the PC's ZLINK_MAX)
    private static final int PAGE = 1500, ITEM_MAX = 20000;
    private static final ExecutorService POOL = Executors.newSingleThreadExecutor();
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static State state;
    private static String stateDevice = "";
    private static volatile List<String> rowIds = Collections.emptyList();   // the rows the bubble drew last: its slot SLOTS + 1 is [0]

    private Links() {}

    private static File file(Context c) {
        return new File(c.getFilesDir(), "links-" + Account.device(c).replace(':', '-') + ".json");
    }

    /** the cached list (read from the file the first time; empty before the first sync) */
    static synchronized State state(Context c) {
        String dev = Account.device(c);
        if (state != null && dev.equals(stateDevice)) return state;
        State s = new State(0, new ArrayList<Item>(), new HashSet<String>(), new ArrayList<Folder>());
        File f = file(c);
        if (!dev.isEmpty() && f.isFile() && f.length() < 40_000_000L) {
            try (FileInputStream in = new FileInputStream(f)) {
                byte[] b = new byte[(int) f.length()];
                int n = 0, r;
                while (n < b.length && (r = in.read(b, n, b.length - n)) > 0) n += r;
                s = parse(new JSONObject(new String(b, 0, n, "UTF-8")));
            } catch (Exception ignored) { /* a broken file: read again */ }
        }
        state = s;
        stateDevice = dev;
        return s;
    }

    private static State parse(JSONObject o) throws Exception {
        ArrayList<Item> items = new ArrayList<>();
        JSONArray a = o.optJSONArray("items");
        for (int i = 0; a != null && i < a.length(); i++) {
            JSONArray r = a.getJSONArray(i);   // [id, label, kind, target, fold, ord, pin, uses, icon]
            items.add(new Item(r.getString(0), r.getString(1), r.getString(2), r.getString(3), r.getString(4), r.getDouble(5),
                    r.getInt(6) != 0, r.getInt(7), r.getLong(8)));
        }
        HashSet<String> slotted = new HashSet<>();
        JSONArray sl = o.optJSONArray("slotted");
        for (int i = 0; sl != null && i < sl.length(); i++) slotted.add(sl.getString(i));
        ArrayList<Folder> folders = new ArrayList<>();
        JSONArray fo = o.optJSONArray("folders");
        for (int i = 0; fo != null && i < fo.length(); i++) {
            JSONObject f = fo.getJSONObject(i);
            folders.add(new Folder(f.getString("id"), f.getString("name"), f.optString("p", "")));
        }
        return new State(o.optLong("seq"), items, slotted, folders);
    }

    private static synchronized void keep(Context c, State s) {
        state = s;
        stateDevice = Account.device(c);
        try {
            JSONArray a = new JSONArray();
            for (Item it : s.items)
                a.put(new JSONArray().put(it.id).put(it.label).put(it.kind).put(it.target).put(it.fold).put(it.ord)
                        .put(it.pin ? 1 : 0).put(it.uses).put(it.icon));
            JSONArray fo = new JSONArray();
            for (Folder f : s.folders) fo.put(new JSONObject().put("id", f.id).put("name", f.name).put("p", f.parent));
            JSONObject o = new JSONObject().put("seq", s.seq).put("items", a).put("slotted", new JSONArray(s.slotted)).put("folders", fo);
            File f = file(c), tmp = new File(f.getPath() + ".tmp");
            try (FileOutputStream out = new FileOutputStream(tmp)) { out.write(o.toString().getBytes("UTF-8")); }
            if (!tmp.renameTo(f)) { //noinspection ResultOfMethodCallIgnored
                f.delete(); //noinspection ResultOfMethodCallIgnored
                tmp.renameTo(f); }
        } catch (Exception e) {
            android.util.Log.w("Aimon", "shortcuts not cached: " + e.getMessage());
        }
    }

    /* ------------------------------------------------------------ reading */

    private static boolean mine(String kind) { return "web".equals(kind) || "app".equals(kind); }

    private static Item item(JSONObject o, JSONObject uses) {
        JSONArray u = uses == null ? null : uses.optJSONArray(o.optString("id"));
        return new Item(o.optString("id"), o.optString("label"), o.optString("kind"), o.optString("target"), o.optString("fold"),
                o.optDouble("ord", 0), o.optInt("pin") != 0, u == null ? 0 : Math.max(0, u.optInt(0)), o.optLong("icon"));
    }

    private static List<Folder> folders(JSONArray fo) {
        ArrayList<Folder> out = new ArrayList<>();
        for (int i = 0; fo != null && i < fo.length(); i++) {
            JSONObject f = fo.optJSONObject(i);
            if (f != null) out.add(new Folder(f.optString("id"), f.optString("name"), f.optString("p", "")));
        }
        return out;
    }

    private static Set<String> slotted(JSONObject map) {
        HashSet<String> out = new HashSet<>();
        if (map != null) for (java.util.Iterator<String> k = map.keys(); k.hasNext(); ) out.add(map.optString(k.next()));
        return out;
    }

    /** Reads what changed since the cached list (the whole list when the server says so); blocking, off the UI thread.
     *  True when the list changed. */
    static boolean sync(Context c) throws Exception {
        final Context app = c.getApplicationContext();
        Account.Id id = Account.ensure(app);
        State have = state(app);
        if (have.seq > 0) {
            JSONObject r = Account.request(app, id, "links", new JSONArray().put(have.seq).put(0).put("").put(PAGE), 30000);
            JSONArray items = r.optJSONArray("items");
            if (!r.optBoolean("full") && r.optString("next", "").isEmpty() && !r.optBoolean("more")) {
                long seq = r.optLong("seq");
                if (seq == have.seq && (items == null || items.length() == 0)) return false;
                JSONObject uses = r.optJSONObject("uses");
                LinkedHashMapById map = new LinkedHashMapById(have.items);
                for (int i = 0; items != null && i < items.length(); i++) {
                    JSONObject o = items.getJSONObject(i);
                    if (o.optLong("del") > 0 || !mine(o.optString("kind"))) map.remove(o.optString("id"));
                    else map.put(item(o, uses));
                }
                keep(app, new State(seq, map.list(), slotted(r.optJSONObject("slots")), folders(r.optJSONArray("folders"))));
                return true;
            }
        }
        return readAll(app, id);
    }

    private static boolean readAll(Context app, Account.Id id) throws Exception {
        for (int attempt = 0; attempt < 3; attempt++) {
            ArrayList<Item> out = new ArrayList<>();
            long seq = -1;
            String after = "";
            JSONObject first = null;
            boolean again = false;
            do {
                JSONObject r = Account.request(app, id, "links", new JSONArray().put(0).put(0).put(after).put(PAGE), 30000);
                if (seq < 0) { seq = r.optLong("seq"); first = r; }
                else if (r.optLong("seq") != seq) { again = true; break; }   // it changed between two pages: start again
                JSONArray items = r.optJSONArray("items");
                JSONObject uses = r.optJSONObject("uses");
                for (int i = 0; items != null && i < items.length() && out.size() < ITEM_MAX; i++) {
                    JSONObject o = items.getJSONObject(i);
                    if (o.optLong("del") == 0 && mine(o.optString("kind"))) out.add(item(o, uses));
                }
                after = r.optString("next", "");
            } while (!after.isEmpty());
            if (again) continue;
            keep(app, new State(seq, out, slotted(first.optJSONObject("slots")), folders(first.optJSONArray("folders"))));
            return true;
        }
        throw new IOException("busy: the list kept changing");
    }

    /** the same, then `then` on the UI thread (with whether the list changed); for the long poll and the screens */
    static void syncAsync(Context c, Runnable then) {
        final Context app = c.getApplicationContext();
        POOL.execute(() -> {
            boolean changed = false;
            try { changed = sync(app); } catch (Exception e) { android.util.Log.w("Aimon", "shortcuts not read: " + e.getMessage()); }
            if (changed && then != null) MAIN.post(then);
        });
    }

    /** keeps the items in the order they came, by id */
    private static final class LinkedHashMapById {
        private final java.util.LinkedHashMap<String, Item> map = new java.util.LinkedHashMap<>();
        LinkedHashMapById(List<Item> from) { for (Item it : from) map.put(it.id, it); }
        void remove(String id) { map.remove(id); }
        void put(Item it) { map.put(it.id, it); }
        List<Item> list() { return new ArrayList<>(map.values()); }
    }

    /* ------------------------------------------------------------ what the bubble and the list show */

    /** the canonical order of the account's shortcuts (the same on the server, the web page, the PC and here; docs/SERVER.md
     *  "바로가기"): pinned first, then the folders in the tree's pre-order (siblings as the `folders` array lists them, never by
     *  name), then `ord`, then the id. The bubble shows every one of them this phone can open (web and app, interleaved) and a
     *  row's number is its place in this list. */
    static List<Item> canonical(State s) {
        final Map<String, Integer> rank = folderRank(s.folders);
        ArrayList<Item> out = new ArrayList<>();
        for (Item it : s.items) if (it.url != null) out.add(it);
        Collections.sort(out, (a, b) -> {
            if (a.pin != b.pin) return a.pin ? -1 : 1;
            int ra = rank.containsKey(a.fold) ? rank.get(a.fold) : Integer.MAX_VALUE, rb = rank.containsKey(b.fold) ? rank.get(b.fold) : Integer.MAX_VALUE;
            if (ra != rb) return Integer.compare(ra, rb);
            int o = Double.compare(a.ord, b.ord);
            return o != 0 ? o : a.id.compareTo(b.id);
        });
        return out;
    }

    /** folder id -> its place in the pre-order walk of the tree (the root "" is 0); a folder whose parent is missing counts as a root one */
    static Map<String, Integer> folderRank(List<Folder> folders) {
        HashMap<String, Integer> rank = new HashMap<>();
        HashSet<String> ids = new HashSet<>();
        for (Folder f : folders) ids.add(f.id);
        rank.put("", 0);
        walk("", folders, ids, rank);
        return rank;
    }

    private static void walk(String parent, List<Folder> folders, Set<String> ids, Map<String, Integer> rank) {
        for (Folder f : folders) {
            boolean here = parent.isEmpty() ? f.parent.isEmpty() || !ids.contains(f.parent) : f.parent.equals(parent);
            if (!here || rank.containsKey(f.id)) continue;   // the containsKey check also ends a cycle
            rank.put(f.id, rank.size());
            walk(f.id, folders, ids, rank);
        }
    }

    /** the rows of the bubble: the canonical list, at most ROW_MAX of them; the bubble's slot SLOTS + 1 + i is rowIds[i] */
    static List<Item> rows(Context c) {
        List<Item> out = canonical(state(c));
        if (out.size() > ROW_MAX) out = new ArrayList<>(out.subList(0, ROW_MAX));
        ArrayList<String> ids = new ArrayList<>();
        for (Item it : out) ids.add(it.id);
        rowIds = ids;
        return out;
    }

    /** the list is there: the bubble draws these rows, else the 30 slots of the `slots` document (no account, or not read yet) */
    static boolean loaded(Context c) {
        State s = state(c);
        return s.seq > 0 || !s.items.isEmpty();
    }

    /** the link id of a row of the bubble (slot SLOTS + 1 + i), "" when it is gone */
    static String rowId(int slot) {
        List<String> ids = rowIds;
        int i = slot - ShortcutsActivity.SLOTS - 1;
        return i >= 0 && i < ids.size() ? ids.get(i) : "";
    }

    static Item find(Context c, String id) {
        for (Item it : state(c).items) if (it.id.equals(id)) return it;
        return null;
    }

    /* ------------------------------------------------------------ opening and icons */

    private static int tab(Item it) { return 100 + (it.id.hashCode() & 0xffff); }   // the browser's own tab of this shortcut

    /** opens a shortcut: an app is brought forward (the store's page when this phone does not have it), a web address as
     *  the slots do (the owning app, else the tab it opened last) */
    static boolean open(Context c, Item it) {
        if (it.url == null) return false;
        if (!it.app()) return ShortcutsActivity.open(c, tab(it), it.url);
        return openApp(c, it.target);
    }

    static boolean openApp(Context c, String pkg) {
        int task = c instanceof Activity ? 0 : Intent.FLAG_ACTIVITY_NEW_TASK;
        Intent launch = c.getPackageManager().getLaunchIntentForPackage(pkg);
        try {
            if (launch != null) { c.startActivity(launch.addFlags(task)); return true; }
            c.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("market://details?id=" + Uri.encode(pkg))).addFlags(task));
            return true;
        } catch (ActivityNotFoundException | SecurityException e) {
            Toast.makeText(c, Tx.t("L_NO_APP"), Toast.LENGTH_LONG).show();
            return false;
        }
    }

    /** an app's own icon from the package manager (null when this phone does not have it) */
    static Drawable appIcon(Context c, String pkg) {
        try { return c.getPackageManager().getApplicationIcon(pkg); } catch (PackageManager.NameNotFoundException | RuntimeException e) { return null; }
    }

    /** the PNG the account keeps for an app (64 px, at most 12,288 base64 characters), "" when it cannot be made */
    static String iconPng(Drawable d) {
        if (d == null) return "";
        for (int size : new int[] {64, 48, 32}) {
            try {
                Bitmap b = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
                Canvas cv = new Canvas(b);
                d.setBounds(0, 0, size, size);
                d.draw(cv);
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                b.compress(Bitmap.CompressFormat.PNG, 100, out);
                String s = Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP);
                if (s.length() <= 12000) return s;
            } catch (RuntimeException e) { return ""; }
        }
        return "";
    }

    /* ------------------------------------------------------------ changes */

    private static String req() {
        return Long.toHexString(System.nanoTime()) + Long.toHexString(new java.util.Random().nextLong() & 0xffffffffffL) + "aa";
    }

    private static String newId() {
        return String.format(Locale.ROOT, "l%08x", new java.util.Random().nextInt());
    }

    private static void say(Done done, String message) {
        if (done != null) MAIN.post(() -> done.done(message));
    }

    /** a shortcut in the list at once, until the server's answer is read */
    private static void local(Context c, java.util.function.Function<List<Item>, List<Item>> edit) {
        State s = state(c);
        keep(c, new State(s.seq, edit.apply(new ArrayList<>(s.items)), s.slotted, s.folders));
    }

    interface Call { void run(Account.Id id) throws Exception; }

    private static void change(Context c, String why, Call call, Done done) {
        final Context app = c.getApplicationContext();
        POOL.execute(() -> {
            String message = "";
            try {
                Account.Id id = Account.ensure(app);
                call.run(id);
                sync(app);   // the answer's change number and what the other devices wrote meanwhile
            } catch (Exception e) {
                android.util.Log.w("Aimon", why + ": " + e.getMessage());
                message = Account.message(e);
                try { sync(app); } catch (Exception ignored) { /* the list as the server has it comes at the next read */ }
            }
            say(done, message);
        });
    }

    /** a web address or an app (`target`: the address or the package name) into the list; `icon` is an app's PNG (base64) or "" */
    static void add(Context c, String label, String kind, String target, String icon, Done done) {
        final String lab = label == null ? "" : label.replaceAll("\\s+", " ").trim();
        final String id = newId(), rq = req();
        final Context app = c.getApplicationContext();
        local(app, l -> { l.add(new Item(id, lab, kind, target, "", 1 << 30, false, 0, 0)); return l; });
        change(app, "shortcut not added", acct -> {
            JSONObject it = new JSONObject().put("id", id).put("label", lab).put("kind", kind).put("target", target).put("fold", "").put("pin", 0);
            Account.request(app, acct, "linkAdd", new JSONArray().put(rq).put(new JSONArray().put(it)), 30000);
            if (icon != null && !icon.isEmpty())
                try { Account.request(app, acct, "linkIcon", new JSONArray().put(req()).put(id).put(icon), 30000); }
                catch (Exception e) { android.util.Log.w("Aimon", "icon not kept: " + e.getMessage()); }   // the shortcut stays without it
        }, done);
    }

    static void pin(Context c, String id, boolean on) {
        if (id == null || id.isEmpty()) return;
        final Context app = c.getApplicationContext();
        local(app, l -> { for (int i = 0; i < l.size(); i++) if (l.get(i).id.equals(id)) l.set(i, l.get(i).with(on, l.get(i).uses)); return l; });
        change(app, "pin not saved", acct -> Account.request(app, acct, "linkSet",
                new JSONArray().put(req()).put(id).put(new JSONObject().put("pin", on ? 1 : 0)), 30000), null);
    }

    /** to the trash (30 days; restore brings it back) */
    static void trash(Context c, String id, Done done) {
        if (id == null || id.isEmpty()) return;
        final Context app = c.getApplicationContext();
        local(app, l -> { for (int i = 0; i < l.size(); i++) if (l.get(i).id.equals(id)) { l.remove(i); break; } return l; });
        change(app, "shortcut not deleted", acct -> Account.request(app, acct, "linkDel",
                new JSONArray().put(req()).put(new JSONArray().put(id)).put(0), 30000), done);
    }

    static void restore(Context c, String id) {
        if (id == null || id.isEmpty()) return;
        final Context app = c.getApplicationContext();
        change(app, "shortcut not restored", acct -> Account.request(app, acct, "linkSet",
                new JSONArray().put(req()).put(id).put(new JSONObject().put("del", 0)), 30000), null);
    }

    /** A row dragged to a new place (the bubble): `id` goes just before the shortcut `target` (just after it with `after`),
     *  inside its group (the same pin and the same folder; the canonical order keeps a group together). Shown at once (an
     *  `ord` between the two neighbours, as the server's linkMove_ takes it), then the call under one request id; the answer
     *  and what the other devices wrote come back through sync. `done` gets "" when it went well. */
    static void move(Context c, String id, String target, boolean after, Done done) {
        final Context app = c.getApplicationContext();
        Item me = find(app, id), to = find(app, target);
        if (me == null || to == null || id.equals(target) || me.pin != to.pin || !me.fold.equals(to.fold)) { say(done, ""); return; }
        List<Item> group = new ArrayList<>();   // its group in order, without the moving row
        for (Item it : canonical(state(app))) if (it.pin == me.pin && it.fold.equals(me.fold) && !it.id.equals(id)) group.add(it);
        int at = -1;
        for (int i = 0; i < group.size(); i++) if (group.get(i).id.equals(target)) at = i;
        if (at < 0) { say(done, ""); return; }
        if (after) at++;
        double lo = at > 0 ? group.get(at - 1).ord : Double.NaN, hi = at < group.size() ? group.get(at).ord : Double.NaN;
        final double ord = Double.isNaN(lo) ? (Double.isNaN(hi) ? 1 : hi - 1) : Double.isNaN(hi) ? lo + 1 : (lo + hi) / 2;
        final String fold = me.fold, rq = req();
        local(app, l -> {
            for (int i = 0; i < l.size(); i++) {
                Item it = l.get(i);
                if (it.id.equals(id)) l.set(i, new Item(it.id, it.label, it.kind, it.target, it.fold, ord, it.pin, it.uses, it.icon));
            }
            return l;
        });
        change(app, "shortcut not moved", acct -> Account.request(app, acct, "linkMove", new JSONArray().put(rq)
                .put(new JSONArray().put(id)).put(fold).put(after ? target : JSONObject.NULL).put(after ? "" : target), 30000), done);
    }

    /** a click, counted on the account (the server does not wake the other devices for it) */
    static void used(Context c, String id) {
        if (id == null || id.isEmpty()) return;
        final Context app = c.getApplicationContext();
        local(app, l -> { for (int i = 0; i < l.size(); i++) if (l.get(i).id.equals(id)) l.set(i, l.get(i).with(l.get(i).pin, Math.min(9999, l.get(i).uses + 1))); return l; });
        POOL.execute(() -> {
            try { Account.request(app, Account.ensure(app), "linkUsed", new JSONArray().put(id), 30000); }
            catch (Exception e) { android.util.Log.w("Aimon", "use not counted: " + e.getMessage()); }
        });
    }

    /* ------------------------------------------------------------ searching */

    private static final char[] CHO = "ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ".toCharArray();

    /** the first consonant of each Korean syllable (and other characters as they are), lower case: "네이버" -> "ㄴㅇㅂ" */
    static String initials(String s) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char ch = s.charAt(i);
            if (ch >= 0xAC00 && ch <= 0xD7A3) b.append(CHO[(ch - 0xAC00) / 588]);
            else b.append(Character.toLowerCase(ch));
        }
        return b.toString();
    }

    /** a search word matches the name, the address or package, the folder's name, or the name's initials */
    static boolean matches(Item it, String folderName, String q) {
        if (q.isEmpty()) return true;
        String w = q.toLowerCase(Locale.getDefault());
        return it.label.toLowerCase(Locale.getDefault()).contains(w) || it.target.toLowerCase(Locale.ROOT).contains(w)
                || folderName.toLowerCase(Locale.getDefault()).contains(w) || initials(it.label).contains(initials(w));
    }

    static Map<String, String> folderPaths(State s) {
        HashMap<String, Folder> by = new HashMap<>();
        for (Folder f : s.folders) by.put(f.id, f);
        HashMap<String, String> out = new HashMap<>();
        for (Folder f : s.folders) {
            StringBuilder b = new StringBuilder(f.name);
            Folder p = by.get(f.parent);
            for (int n = 0; p != null && n < 12; n++) { b.insert(0, p.name + "/"); p = by.get(p.parent); }
            out.put(f.id, b.toString());
        }
        return out;
    }
}
