package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.InputType;
import android.widget.*;
import org.json.JSONArray;
import org.json.JSONObject;

/* 바로가기 편집 on the phone (the PC bubble's 바로가기 편집, secretary_editor.c): the account's nine slots, a name
   and a target each. Saving writes the account document `slots` ({slots: {"1": "label | target"}, updated, by})
   only if nobody changed it since it was read (put with baseSeq); the PC merges it per slot (zsync.c). Targets the
   phone cannot open (a PC program or folder) are kept as they are. */
public final class ShortcutsEditActivity extends Activity {
    static final int LABEL_MAX = 79, TARGET_MAX = 2047;   // the PC's limits (common.h, zsync.c parse_slot)

    private final EditText[] labels = new EditText[9], targets = new EditText[9];
    private TextView status;
    private Button save;
    private long seq = -1;     // the document version the fields show; -1 until it is read
    private volatile boolean busy;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        setTitle("바로가기 편집");
        float d = getResources().getDisplayMetrics().density;
        int pad = Math.round(16 * d);
        ScrollView scroll = new ScrollView(this);
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(pad, pad, pad, pad);
        scroll.addView(panel);
        setContentView(scroll);
        TextView heading = new TextView(this);
        heading.setText("바로가기 편집");
        heading.setTextSize(24);
        heading.setTypeface(Typeface.DEFAULT_BOLD);
        panel.addView(heading);
        TextView help = new TextView(this);
        help.setText("이름과 주소(https://…)를 적으면 PC와 폰의 펫 바로가기에 함께 나타나요. 폰은 웹 주소만 열어요.");
        panel.addView(help);
        for (int i = 0; i < 9; i++) {
            TextView n = new TextView(this);
            n.setText((i + 1) + "번");
            n.setTypeface(Typeface.DEFAULT_BOLD);
            n.setPadding(0, Math.round(12 * d), 0, 0);
            panel.addView(n);
            labels[i] = field("이름", InputType.TYPE_CLASS_TEXT, LABEL_MAX);
            targets[i] = field("주소", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI, TARGET_MAX);
            panel.addView(labels[i]);
            panel.addView(targets[i]);
        }
        status = new TextView(this);
        status.setPadding(0, pad, 0, 0);
        panel.addView(status);
        save = new Button(this);
        save.setAllCaps(false);
        save.setText("저장");
        save.setOnClickListener(v -> save());
        panel.addView(save);
        fill(Account.cache(this).getString("slots", "{}"), -1);
        load();
    }

    private EditText field(String hint, int type, int max) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setSingleLine(true);
        e.setInputType(type);
        e.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(max)});
        return e;
    }

    private void fill(String slotsJson, long version) {
        JSONObject slots;
        try { slots = new JSONObject(slotsJson); } catch (Exception e) { slots = new JSONObject(); }
        for (int i = 0; i < 9; i++) {
            String value = slots.optString(Integer.toString(i + 1), "");
            int sep = value.indexOf('|');
            labels[i].setText(sep < 0 ? "" : value.substring(0, sep).trim());
            targets[i].setText(sep < 0 ? "" : value.substring(sep + 1).trim());
        }
        seq = version;
        save.setEnabled(version >= 0 && !busy);
    }

    private void load() {
        status.setText("불러오는 중…");
        save.setEnabled(false);
        new Thread(() -> {
            try {
                Account.Id id = Account.ensure(this);
                JSONObject doc = Account.request(this, id, "get", new JSONArray().put("slots"), 30000);
                Account.storeSlots(this, id, doc);
                runOnUiThread(() -> { if (!isFinishing()) { shown(doc); status.setText(""); } });
            } catch (Exception e) {
                runOnUiThread(() -> status.setText(Account.message(e)));
            }
        }, "aimon-edit-load").start();
    }

    private void shown(JSONObject doc) {
        JSONObject value = doc.optJSONObject("value");
        JSONObject slots = value == null ? null : value.optJSONObject("slots");
        fill(slots == null ? "{}" : slots.toString(), doc.optLong("seq"));
    }

    /** "label | target" for one slot, "" for an empty one, null when only one of the two is filled */
    static String slotValue(String label, String target) {
        String l = label.replace('|', ' ').trim(), t = target.trim();
        if (l.isEmpty() && t.isEmpty()) return "";
        if (l.isEmpty() || t.isEmpty()) return null;
        return l + " | " + t;
    }

    private void save() {
        JSONObject slots = new JSONObject();
        try {
            for (int i = 0; i < 9; i++) {
                String v = slotValue(labels[i].getText().toString(), targets[i].getText().toString());
                if (v == null) { status.setText((i + 1) + "번: 이름과 주소를 모두 적거나 둘 다 비우세요."); return; }
                if (!v.isEmpty()) slots.put(Integer.toString(i + 1), v);
            }
        } catch (Exception e) { return; }
        final long base = seq;
        busy = true;
        save.setEnabled(false);
        status.setText("저장하는 중…");
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                Account.Id id = Account.ensure(app);
                JSONObject value = new JSONObject().put("slots", slots).put("updated", System.currentTimeMillis())
                        .put("by", Account.name(app));
                JSONObject r = Account.request(app, id, "put", new JSONArray().put("slots").put(value).put(base), 30000);
                Account.storeSlots(app, id, r);
                runOnUiThread(() -> {
                    busy = false;
                    if (r.optBoolean("stored")) {
                        Toast.makeText(app, "바로가기를 저장했어요.", Toast.LENGTH_SHORT).show();
                        finish();
                    } else {   // another device wrote them since they were read
                        shown(r);
                        status.setText("다른 기기에서 바로가기가 바뀌어 새로 불러왔어요. 확인하고 다시 저장하세요.");
                    }
                });
            } catch (Exception e) {
                runOnUiThread(() -> { busy = false; save.setEnabled(seq >= 0); status.setText(Account.message(e)); });
            }
        }, "aimon-edit-save").start();
    }
}
