package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.TimePickerDialog;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.WindowInsetsController;
import android.widget.Toast;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.TimeZone;

/* The bubble's 알람 (docs/ANDROID.md "알람"): holds ClockSheet, the sheet with the alarm page (and the clocks after it). The
   page draws the account's alarms (Alarms.cached, kept by the same code that rings them) with the changes still on their way
   laid over them, so a change shows at once; each change goes to the server in the background (Alarms.change) and, when the
   server refuses it, is taken off again and the sheet says why. Every answer is the whole view: Alarms.store keeps it and
   redraws the sheet. The alarms ring as before with this closed and with the pet off (AlarmManager, AlarmRing). An activity, as a
   service cannot show a keyboard or the time picker; it ends when the sheet closes or the user leaves it. */
public final class ClockActivity extends Activity implements ClockSheet.Listener {
    /** a change sent and not answered */
    private static final class Op {
        final String kind;       // "add", "set", "del"
        final String id, text;   // the alarm; the words of a new one
        final JSONObject patch;
        Op(String kind, String id, String text, JSONObject patch) { this.kind = kind; this.id = id; this.text = text; this.patch = patch; }
    }

    private ClockSheet sheet;
    private ClockAlarms alarms;
    private boolean ended;
    private final List<Op> ops = new ArrayList<>();
    private final Runnable reload = this::draw;

    /** the bubble's 알람 item */
    static void open(Context c) {
        c.startActivity(new Intent(c, ClockActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (Account.signedIn(this) && !Alarms.moduleOn(this)) {   // the Alarm module is off: it only hides, nothing is read, written or deleted
            Toast.makeText(getApplicationContext(), Tx.t("CK_MODULE_OFF"), Toast.LENGTH_LONG).show();
            ended = true;
            finish();
            return;
        }
        if (!TailmonService.enabled(this) || !Account.signedIn(this)) {
            Toast.makeText(getApplicationContext(), Tx.t("CK_NEED"), Toast.LENGTH_LONG).show();
            ended = true;
            finish();
            return;
        }
        sheet = new ClockSheet(this, this);
        alarms = new ClockAlarms(this, sheet, this);
        sheet.addTab("alarm", Tx.t("CK_TAB_ALARM"), alarms);
        setContentView(sheet);
        barsLike(PetBubble.themeOf(this).surface);
        sheet.showSaved("alarm");
        Alarms.watch(reload);
        draw();   // the saved list at once, or 불러오는 중
        sheet.open();
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                Alarms.fetch(app, 20000);
                Alarms.schedule(app);
            } catch (Exception e) {
                runOnUiThread(() -> { if (alarms != null && !ended) alarms.loadFailed(); });   // says so only when nothing is saved
            }
        }, "aimon-alarms").start();
    }

    /* the navigation bar in the sheet's colour, its buttons dark on a light sheet */
    private void barsLike(int surface) {
        getWindow().setNavigationBarColor(surface);
        int r = (surface >> 16) & 0xff, g = (surface >> 8) & 0xff, b = surface & 0xff;
        boolean light = 0.2126f * r + 0.7152f * g + 0.0722f * b > 140;
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) c.setSystemBarsAppearance(light ? WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS : 0,
                    WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
        } else {
            View decor = getWindow().getDecorView();
            int f = decor.getSystemUiVisibility();
            decor.setSystemUiVisibility(light ? f | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR : f & ~View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        }
    }

    @Override public void onBackPressed() {
        if (sheet != null) sheet.back();
        else super.onBackPressed();
    }

    /* leaving it (home, another app, the screen off) ends it: what waits for its undo or its keyboard key goes now */
    @Override protected void onStop() {
        super.onStop();
        if (sheet == null || isChangingConfigurations() || ended) return;
        sheet.flush();
        ended = true;
        finish();
    }

    @Override protected void onDestroy() {
        if (Alarms.watching(reload)) Alarms.watch(null);
        sheet = null;
        alarms = null;
        super.onDestroy();
    }

    /* ------------------------------------------------------------ the list: the saved view with the waiting changes on it */

    private void draw() {
        if (alarms == null || ended) return;
        Alarms.View v = Alarms.cached(this);
        List<String> adding = new ArrayList<>();
        for (Op op : ops) if (op.kind.equals("add")) adding.add(op.text);
        if (v == null) {
            alarms.setItems(null, adding, 0);
            return;
        }
        List<Alarms.Item> list = new ArrayList<>();
        for (Alarms.Item saved : v.items) {
            Alarms.Item it = saved.copy();
            boolean gone = false;
            for (Op op : ops) {
                if (!it.id.equals(op.id)) continue;
                if (op.kind.equals("del")) gone = true;
                else if (op.kind.equals("set")) Alarms.applyLocal(it, op.patch, v.offset);
            }
            if (!gone) list.add(it);
        }
        alarms.setItems(list, adding, v.offset);
    }

    private static String zone() {
        return TimeZone.getDefault().getID();
    }

    /** sends one change; `after` runs on the main thread with the server's reason, or null when it took it */
    private void send(Op op, String fn, JSONObject arg, Alarms.Done after) {
        ops.add(op);
        draw();
        Alarms.change(getApplicationContext(), fn, arg, why -> {
            ops.remove(op);
            if (after != null) after.done(why);
            draw();
        });
    }

    /* ------------------------------------------------------------ ClockSheet.Listener */

    @Override public void add(String text) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("text", text).put("tz", zone());
            send(new Op("add", "", text, null), "alarmAdd", a, why -> {
                if (why != null && alarms != null && !ended) alarms.addFailed(text, why);
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    @Override public void patch(Alarms.Item item, JSONObject patch) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("id", item.id).put("patch", patch).put("tz", zone());
            send(new Op("set", item.id, "", patch), "alarmSet", a, why -> {
                if (why != null && alarms != null && !ended) alarms.failed(why);
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    @Override public void delete(Alarms.Item item) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("id", item.id);
            send(new Op("del", item.id, "", null), "alarmDel", a, why -> {
                if (why != null && alarms != null && !ended) alarms.failed(why);
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    @Override public void pickTime(int minuteOfDay) {
        if (ended) return;
        new TimePickerDialog(this, (view, h, m) -> { if (sheet != null) sheet.picked(h * 60 + m); },
                minuteOfDay / 60, minuteOfDay % 60, android.text.format.DateFormat.is24HourFormat(this)).show();
    }

    @Override public void openWeb() {
        ended = true;
        startActivity(new Intent(this, MainActivity.class).putExtra("page", "").putExtra("section", "alarm")
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
        finish();
        overridePendingTransition(0, 0);
    }

    @Override public void closed() {
        ended = true;
        finish();
        overridePendingTransition(0, 0);
    }
}
