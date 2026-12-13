package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.provider.Settings;

import org.json.JSONArray;
import org.json.JSONObject;
import java.io.IOException;

final class Account {
    static final class Id {
        final String key, device;
        Id(String key, String device) { this.key = key; this.device = device; }
    }

    private static SharedPreferences prefs(Context c) {
        if (AlarmBoot.locked(c)) return AlarmBoot.whileLocked(c);   // before the first unlock after a reboot: no key, so signed out (AlarmBoot)
        return c.getSharedPreferences("identity", Context.MODE_PRIVATE);
    }

    static String device(Context c) { return prefs(c).getString("device", ""); }

    /** the Google address this phone signed in with, "" before sign-in */
    static String email(Context c) { return prefs(c).getString("email", ""); }

    static SharedPreferences cache(Context c) {
        if (AlarmBoot.locked(c)) return AlarmBoot.whileLocked(c);   // the alarm module's copy (AlarmBoot)
        return c.getSharedPreferences("cache-" + device(c), Context.MODE_PRIVATE);
    }

    static String name(Context c) {
        String name = Settings.Global.getString(c.getContentResolver(), "device_name");
        return name == null || name.trim().isEmpty() ? Build.MODEL : name.trim();
    }

    /** Aimon works only with a Google account (2026-11-30: no unsigned accounts, no link codes). */
    static boolean signedIn(Context c) {
        return !email(c).isEmpty() && !prefs(c).getString("key", "").isEmpty() && !device(c).isEmpty();
    }

    /** who this phone is signed in as right now (null when nobody): a change taken at a tap keeps it, so a sign-out and sign-in before the
     *  worker runs sends nothing as the next account and stores no answer in its cache */
    static Id current(Context c) {
        try { return ensure(c); } catch (Exception e) { return null; }
    }

    /** whether the phone is still signed in as `owner` (the same key on the same device) */
    static boolean owns(Context c, Id owner) {
        return owner != null && !owner.key.isEmpty() && owner.key.equals(prefs(c).getString("key", "")) && owner.device.equals(device(c));
    }

    /** this phone's key; "login:" when it has not signed in with Google */
    static synchronized Id ensure(Context c) throws Exception {
        Id id = new Id(prefs(c).getString("key", ""), device(c));
        if (!id.key.isEmpty() && !id.device.isEmpty() && !email(c).isEmpty()) return id;
        throw new IOException("login: sign in with Google first");
    }

    /** Google sign-in: the page opens in the browser (open), then this waits up to 15 minutes for it to finish.
     *  Returns the address. A phone with a key from before 2026-11-30 keeps its pet, exp and shortcuts. */
    static String login(Context c, java.util.function.Consumer<String> open) throws Exception {
        Id id = new Id(prefs(c).getString("key", ""), device(c));
        JSONObject start = request(c, id, "loginStart", new JSONArray().put("android").put(name(c)), 30000);
        String nonce = start.getString("nonce"), url = start.getString("url");
        // the VM's login.html once the server has a Google client id (2026-12-05), else the Apps Script page
        if (!url.startsWith(c.getString(R.string.web_url) + "login.html?") && !url.startsWith("https://script.google.com/"))
            throw new IOException("invalid sign-in page");
        open.accept(url);
        long end = System.currentTimeMillis() + 15 * 60000;
        while (System.currentTimeMillis() < end) {
            JSONObject v;
            try { v = request(c, id, "loginPoll", new JSONArray().put(nonce).put(20000), 40000); }
            catch (IOException e) {
                if (String.valueOf(e.getMessage()).matches("^[a-z_]+:.*")) throw e;   // the server said no
                Thread.sleep(3000); continue;                                        // offline for a moment
            }
            if (v.optBoolean("pending")) continue;
            synchronized (Account.class) {
                if (!v.optBoolean("already")) save(c, v);
                prefs(c).edit().putString("email", v.optString("email")).commit();
                BootWait.mirror(c);
            }
            return v.optString("email");
        }
        throw new IOException("not_found: the sign-in was not finished in 15 minutes");
    }

    private static Id save(Context c, JSONObject v) throws Exception {
        Id id = new Id(v.getString("key"), v.getString("device"));
        if (!id.key.matches("ak1[.][0-9a-f]{64}") || !id.device.matches("android:[0-9a-f]{12}"))
            throw new IOException("invalid registration");
        if (!prefs(c).edit().putString("key", id.key).putString("device", id.device)
                .putString("email", v.optString("email")).commit())
            throw new IOException("identity storage failed");
        return id;
    }

    static JSONObject request(Context c, Id id, String fn, JSONArray args, int timeout) throws Exception {
        return request(c, id, fn, args, 15000, timeout);
    }

    static JSONObject request(Context c, Id id, String fn, JSONArray args, int connectTimeout, int timeout) throws Exception {
        JSONObject r = AimonApi.call(c, id.key, fn, args, connectTimeout, timeout);
        if (!r.optBoolean("ok")) {
            String error = r.optString("error");
            if (error.startsWith("auth:") && !id.key.isEmpty()) forgetKey(c, id);   // the server dropped this key
            throw new IOException(error);
        }
        return r.getJSONObject("v");
    }

    /** An API whose value is a list, with the same authentication handling as request(). */
    static JSONArray requestArray(Context c, Id id, String fn, JSONArray args, int timeout) throws Exception {
        if (!owns(c, id)) throw new IOException("login: the account changed");
        JSONObject r = AimonApi.call(c, id.key, fn, args, 15000, timeout);
        if (!r.optBoolean("ok")) {
            String error = r.optString("error");
            if (error.startsWith("auth:") && !id.key.isEmpty()) forgetKey(c, id);
            throw new IOException(error);
        }
        if (!owns(c, id)) throw new IOException("login: the account changed");
        return r.getJSONArray("v");
    }

    private static synchronized void forgetKey(Context c, Id id) {
        if (id.key.equals(prefs(c).getString("key", ""))) { prefs(c).edit().remove("key").remove("email").commit(); BootWait.mirror(c); }
    }

    static String message(Exception e) {
        String text = String.valueOf(e.getMessage());
        if (text.startsWith("login:")) return Tx.t("A_LOGIN");
        if (text.startsWith("not_found:")) return Tx.t("A_EXPIRED");
        if (text.startsWith("busy:")) return Tx.t("A_BUSY");
        if (text.startsWith("moved:")) return Tx.t("A_MOVED");   // a build that still knows only the frozen Apps Script address: no sign-out, it retries and self-updates
        if (text.startsWith("auth:")) return Tx.t("A_AUTH");
        return Tx.t("A_NET");
    }

    /** The account's pet switches (document `pet`: roam, play, smooth, react, animate, shift_tap; docs/SERVER.md),
     *  as the last answer had them. Every device keeps the keys it does not use, so a write never drops them. */
    static JSONObject pet(Context c) {
        try { return new JSONObject(cache(c).getString("pet", "{}")); } catch (Exception e) { return new JSONObject(); }
    }

    /** a `pet` document from `get`, `put` or `wait` ({seq, value}); false when it is older than the cached one */
    static synchronized boolean storePet(Context c, Id id, JSONObject doc) {
        if (!id.device.equals(device(c))) return false;
        SharedPreferences cache = cache(c);
        if (doc.optLong("seq") < cache.getLong("petSeq", 0)) return false;
        JSONObject value = doc.optJSONObject("value");
        cache.edit().putString("pet", value == null ? "{}" : value.toString()).putLong("petSeq", doc.optLong("seq")).apply();
        Tx.init(c);   // the account's `lang` may have changed
        AlarmBoot.save(c);   // the ring before the first unlock speaks it
        return true;
    }

    /** The account's modules (document `modules`: vim, record, record_mode, record_fps, record_audio, ...;
     *  docs/SERVER.md "Modules"), as the last long poll had them; {} before the first */
    static JSONObject modules(Context c) {
        try { return new JSONObject(cache(c).getString("modules", "{}")); } catch (Exception e) { return new JSONObject(); }
    }

    static synchronized void storeModules(Context c, Id id, JSONObject doc) {
        if (!id.device.equals(device(c))) return;
        SharedPreferences cache = cache(c);
        if (doc.optLong("seq") < cache.getLong("modulesSeq", 0)) return;
        JSONObject value = doc.optJSONObject("value");
        cache.edit().putString("modules", value == null ? "{}" : value.toString()).putLong("modulesSeq", doc.optLong("seq")).apply();
        AlarmBoot.save(c);   // the alarm switch and alarm_slide are in the copy for the ring before the first unlock
    }

    static synchronized void storeSlots(Context c, Id id, JSONObject doc) {
        if (!id.device.equals(device(c))) return;
        SharedPreferences cache = cache(c);
        if (doc.optLong("seq") < cache.getLong("slotsSeq", 0)) return;
        JSONObject value = doc.optJSONObject("value");
        JSONObject slots = value == null ? null : value.optJSONObject("slots");
        JSONObject meta = value == null ? null : value.optJSONObject("meta");
        cache.edit().putString("slots", slots == null ? "{}" : slots.toString())
                .putString("slotsMeta", meta == null ? "{}" : meta.toString())
                .putLong("slotsSeq", doc.optLong("seq")).apply();
    }

    /** The pins and use counts of the slots document (`meta`, {"3": [pin, uses]}; docs/SERVER.md), as the last answer
     *  had them: the bubbles list pinned shortcuts first, then in slot order (the counts do not reorder). */
    static JSONObject slotsMeta(Context c) {
        try { return new JSONObject(cache(c).getString("slotsMeta", "{}")); } catch (Exception e) { return new JSONObject(); }
    }

    /** a change to the shortcut list: slots is {"1": "label | target", ...}, meta {"3": [pin, uses]}; both edited in place */
    interface SlotsEdit { void apply(JSONObject slots, JSONObject meta) throws Exception; }

    private static final java.util.concurrent.ExecutorService SLOT_WRITER = java.util.concurrent.Executors.newSingleThreadExecutor();

    /** {slots before, slots after, meta before, meta after} of one applied edit */
    private static synchronized JSONObject[] applyEdit(Context c, SlotsEdit edit) throws Exception {
        SharedPreferences cache = cache(c);
        JSONObject slots = new JSONObject(cache.getString("slots", "{}")), meta = slotsMeta(c);
        JSONObject bs = new JSONObject(slots.toString()), bm = new JSONObject(meta.toString());
        edit.apply(slots, meta);
        cache.edit().putString("slots", slots.toString()).putString("slotsMeta", meta.toString()).apply();
        return new JSONObject[] {bs, new JSONObject(slots.toString()), bm, new JSONObject(meta.toString())};
    }

    /** One edit taken back from the cache when the account could not be reached at all: each key it changed goes back to what it
     *  was, but only where the cache still holds what the edit left there (a newer edit made meanwhile stays). */
    static synchronized void revertEdit(Context c, JSONObject[] e) {
        SharedPreferences cache = cache(c);
        try {
            JSONObject slots = new JSONObject(cache.getString("slots", "{}")), meta = slotsMeta(c);
            revertKeys(slots, e[0], e[1]);
            revertKeys(meta, e[2], e[3]);
            cache.edit().putString("slots", slots.toString()).putString("slotsMeta", meta.toString()).apply();
        } catch (Exception ignored) { /* the cache is read again at the next sync */ }
    }

    static void revertKeys(JSONObject now, JSONObject before, JSONObject after) throws Exception {
        java.util.Set<String> keys = new java.util.HashSet<>();
        for (java.util.Iterator<String> i = before.keys(); i.hasNext(); ) keys.add(i.next());
        for (java.util.Iterator<String> i = after.keys(); i.hasNext(); ) keys.add(i.next());
        for (String k : keys) {
            Object was = before.opt(k), left = after.opt(k), cur = now.opt(k);
            if (String.valueOf(was).equals(String.valueOf(left))) continue;   // this edit did not touch it
            if (!String.valueOf(cur).equals(String.valueOf(left))) continue;   // a newer edit did: it stays
            if (was == null) now.remove(k); else now.put(k, was);
        }
    }

    /** Changes the list the way the PC's bubble does (a use, a pin, a deletion and its undo): the cached list at once
     *  (the bubble shows it), then the account's `slots` document in the background, written with the seq the phone
     *  last had; when another device wrote first, its list is taken and the change applied on top (twice at most). */
    static void editSlots(Context c, SlotsEdit edit) { editSlots(c, edit, null); }

    /** As above; when the account does not take the change (no answer, or another device wrote first three times) this edit
     *  is taken back from the cache (revertEdit; a newer edit stays) and `failed` runs on the main thread, so the bubble draws it. */
    static void editSlots(Context c, SlotsEdit edit, Runnable failed) {
        final Context app = c.getApplicationContext();
        final JSONObject[] done;
        try { done = applyEdit(app, edit); } catch (Exception e) { return; }
        SLOT_WRITER.execute(() -> {
            try {
                Id id = ensure(app);
                for (int attempt = 0; attempt < 3; attempt++) {
                    SharedPreferences cache = cache(app);
                    JSONObject slots = new JSONObject(cache.getString("slots", "{}")), meta = slotsMeta(app);
                    long seq = cache.getLong("slotsSeq", 0);
                    JSONObject value = new JSONObject().put("slots", slots).put("updated", System.currentTimeMillis())
                            .put("by", name(app)).put("v", 3);
                    if (meta.length() > 0) value.put("meta", meta);
                    JSONObject r = request(app, id, "put", new JSONArray().put("slots").put(value).put(seq), 30000);
                    storeSlots(app, id, r);   // ours when stored, the other device's when not
                    if (r.optBoolean("stored")) return;
                    applyEdit(app, edit);
                }
            } catch (Exception e) {
                android.util.Log.w("Aimon", "shortcuts not saved: " + e.getMessage());
            }
            // not saved: this edit alone is taken back from the cache (a read of the account's list would replace the cache whole, and
            // a second edit still waiting in this queue would then be written without being applied)
            revertEdit(app, done);
            if (failed != null) new android.os.Handler(android.os.Looper.getMainLooper()).post(failed);
        });
    }
}
