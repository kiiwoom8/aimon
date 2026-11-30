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

    static SharedPreferences cache(Context c) {
        return c.getSharedPreferences("cache-" + device(c), Context.MODE_PRIVATE);
    }

    private static String name(Context c) {
        String name = Settings.Global.getString(c.getContentResolver(), "device_name");
        return name == null || name.trim().isEmpty() ? Build.MODEL : name.trim();
    }

    static synchronized Id ensure(Context c) throws Exception {
        Id id = new Id(prefs(c).getString("key", ""), device(c));
        if (!id.key.isEmpty() && !id.device.isEmpty()) return id;
        return save(c, request(c, id, "register", new JSONArray().put("android").put(name(c)), 30000));
    }

    static synchronized void join(Context c, String code) throws Exception {
        Id id = new Id(prefs(c).getString("key", ""), device(c));
        JSONObject v = request(c, id, "pairJoin", new JSONArray().put(code).put("android").put(name(c)), 30000);
        if (!v.optBoolean("already")) save(c, v);
    }

    private static Id save(Context c, JSONObject v) throws Exception {
        Id id = new Id(v.getString("key"), v.getString("device"));
        if (!id.key.matches("ak1[.][0-9a-f]{64}") || !id.device.matches("android:[0-9a-f]{12}"))
            throw new IOException("invalid registration");
        if (!prefs(c).edit().putString("key", id.key).putString("device", id.device).commit())
            throw new IOException("identity storage failed");
        return id;
    }

    static JSONObject request(Context c, Id id, String fn, JSONArray args, int timeout) throws Exception {
        JSONObject r = AimonApi.call(c, id.key, fn, args, timeout);
        if (!r.optBoolean("ok")) throw new IOException(r.optString("error"));
        return r.getJSONObject("v");
    }

    static String message(Exception e) {
        String text = String.valueOf(e.getMessage());
        if (text.startsWith("not_found:")) return "코드가 틀렸거나 만료됐어요. 새 코드로 다시 시도하세요.";
        if (text.startsWith("busy:")) return "잠시 후 다시 시도하세요.";
        if (text.startsWith("auth:")) return "기기 연결에서 다른 기기의 코드로 다시 연결하세요.";
        return "Aimon 서버에 연결하지 못했어요. 인터넷 연결을 확인하세요.";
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
