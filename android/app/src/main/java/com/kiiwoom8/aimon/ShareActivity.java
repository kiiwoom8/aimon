package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* Share → "Aimon 바로가기에 추가": the phone's version of the PC bubble's 이 페이지 추가. The shared page goes into
   the first empty slot of the account's 바로가기 (its title as the name), so it shows on every device. */
public final class ShareActivity extends Activity {
    private static final Pattern WEB = Pattern.compile("https?://\\S+", Pattern.CASE_INSENSITIVE);

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        Intent in = getIntent();
        if (Account.modules(this).optInt("shortcuts", 1) == 0) {   // the Shortcuts module is off: nothing is written to the slots
            Toast.makeText(getApplicationContext(), Tx.t("S_MODULE_OFF"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        String text = in == null ? null : in.getStringExtra(Intent.EXTRA_TEXT);
        Matcher m = WEB.matcher(text == null ? "" : text);
        Uri url = m.find() ? ShortcutsActivity.target(m.group()) : null;
        final Context app = getApplicationContext();
        if (url == null) {
            Toast.makeText(app, Tx.t("S_NO_URL"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        String title = in.getStringExtra(Intent.EXTRA_SUBJECT);
        if (title == null || title.trim().isEmpty()) title = in.getStringExtra(Intent.EXTRA_TITLE);
        final String label = label(title, url);
        final String target = url.toString();
        finish();
        new Thread(() -> {
            String message;
            try { message = add(app, label, target); }
            catch (Exception e) { message = Account.message(e); }
            final String shown = message;
            new Handler(Looper.getMainLooper()).post(() -> Toast.makeText(app, shown, Toast.LENGTH_LONG).show());
        }, "aimon-share").start();
    }

    static String label(String title, Uri url) {
        String l = title == null ? "" : title.replace('|', ' ').replaceAll("\\s+", " ").trim();
        if (l.isEmpty()) l = url.getHost() == null ? url.toString() : url.getHost().replaceFirst("^www\\.", "");
        return l.length() > ShortcutsActivity.LABEL_MAX ? l.substring(0, ShortcutsActivity.LABEL_MAX).trim() : l;
    }

    /** puts the page into the first empty slot; retried when another device writes the slots at the same time */
    private static String add(Context c, String label, String target) throws Exception {
        Account.Id id = Account.ensure(c);
        JSONObject doc = Account.request(c, id, "get", new JSONArray().put("slots"), 30000);
        for (int attempt = 0; attempt < 3; attempt++) {
            JSONObject value = doc.optJSONObject("value");
            JSONObject slots = value == null ? null : value.optJSONObject("slots");
            slots = slots == null ? new JSONObject() : new JSONObject(slots.toString());
            int free = 0;
            for (int i = 1; i <= ShortcutsActivity.SLOTS; i++) {
                String s = slots.optString(Integer.toString(i), "");
                int sep = s.indexOf('|');
                if (sep >= 0 && target.equals(s.substring(sep + 1).trim())) return Tx.t("S_DUP", i);
                if (free == 0 && sep < 0) free = i;
            }
            if (free == 0) return Tx.t("S_FULL", ShortcutsActivity.SLOTS);
            slots.put(Integer.toString(free), label + " | " + target);
            JSONObject next = new JSONObject().put("slots", slots).put("updated", System.currentTimeMillis())
                    .put("by", Account.name(c)).put("v", 2);   // v 2: knows the slots 10-30 (the server keeps them for older writers)
            if (next.toString().length() > 8000) return Tx.t("S_LONG");
            JSONObject r = Account.request(c, id, "put", new JSONArray().put("slots").put(next).put(doc.optLong("seq")), 30000);
            Account.storeSlots(c, id, r);
            if (r.optBoolean("stored")) return Tx.t("S_ADDED", free, label);
            doc = r;
        }
        return Tx.t("S_BUSY");
    }
}
