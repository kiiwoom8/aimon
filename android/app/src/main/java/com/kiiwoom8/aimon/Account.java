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
        return c.getSharedPreferences("identity", Context.MODE_PRIVATE);
    }

    static String device(Context c) { return prefs(c).getString("device", ""); }

    /** the Google address this phone signed in with, "" before sign-in */
    static String email(Context c) { return prefs(c).getString("email", ""); }

    static SharedPreferences cache(Context c) {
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
        if (!url.startsWith("https://script.google.com/")) throw new IOException("invalid sign-in page");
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
        JSONObject r = AimonApi.call(c, id.key, fn, args, timeout);
        if (!r.optBoolean("ok")) {
            String error = r.optString("error");
            if (error.startsWith("auth:") && !id.key.isEmpty()) forgetKey(c, id);   // the server dropped this key
            throw new IOException(error);
        }
        return r.getJSONObject("v");
    }

    private static synchronized void forgetKey(Context c, Id id) {
        if (id.key.equals(prefs(c).getString("key", ""))) prefs(c).edit().remove("key").remove("email").commit();
    }

    static String message(Exception e) {
        String text = String.valueOf(e.getMessage());
        if (text.startsWith("login:")) return "Google 계정으로 로그인하세요. 아이몬은 로그인해야 써요.";
        if (text.startsWith("not_found:")) return "로그인이 만료됐어요. 다시 로그인하세요.";
        if (text.startsWith("busy:")) return "잠시 후 다시 시도하세요.";
        if (text.startsWith("auth:")) return "이 폰의 로그인이 풀렸어요. Google 계정으로 다시 로그인하세요.";
        return "아이몬 서버에 연결하지 못했어요. 인터넷 연결을 확인하세요.";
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
    }

    static synchronized void storeSlots(Context c, Id id, JSONObject doc) {
        if (!id.device.equals(device(c))) return;
        SharedPreferences cache = cache(c);
        if (doc.optLong("seq") < cache.getLong("slotsSeq", 0)) return;
        JSONObject value = doc.optJSONObject("value");
        JSONObject slots = value == null ? null : value.optJSONObject("slots");
        cache.edit().putString("slots", slots == null ? "{}" : slots.toString())
                .putLong("slotsSeq", doc.optLong("seq")).apply();
    }
}
