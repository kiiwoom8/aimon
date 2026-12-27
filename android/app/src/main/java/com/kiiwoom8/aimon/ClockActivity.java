package com.kiiwoom8.aimon;

import android.app.Activity;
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
        final String id, text;   // the alarm; the words of a new one (an alarm: its time)
        final JSONObject patch;
        final boolean timer;     // a timer (its page shows it), not an alarm
        Op(String kind, String id, String text, JSONObject patch, boolean timer) {
            this.kind = kind; this.id = id; this.text = text; this.patch = patch; this.timer = timer;
        }
    }

    private ClockSheet sheet;
    private ClockAlarms alarms;
    private ClockTimers timers;
    private ClockStopwatch stopwatch;
    private ClockWorld world;
    private boolean ended;
    private static final int PICK_TONE = 4862, SETTING = 4863;
    private static final int TONE_PART = 0, TONE_CHOOSE = 1, TONE_SAVED = 2, TONE_DEFAULT = 3;
    private android.widget.Toast prep;   // "preparing the sound" while a file is copied and hashed
    private boolean picking;   // the file picker for an alarm sound, or a settings screen, is open
    private String toneAlarmId = "";
    private Account.Id toneOwner;
    private final List<Op> ops = new ArrayList<>();
    private final Runnable reload = this::draw;
    private final Runnable clockReload = this::drawClock;
    private static final long CLOCK_POLL_MS = 5000L;   // the stopwatch and the cities are read again this often while the sheet is open (no wait document tells a press elsewhere)
    private final android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());
    private volatile boolean reading;
    private final Runnable clockPoll = new Runnable() {
        @Override public void run() {
            if (ended || sheet == null) return;
            main.postDelayed(this, CLOCK_POLL_MS);
            if (reading || ClockState.pending() > 0) return;   // a press on its way: its own answer is the newest state
            reading = true;
            final Context app = getApplicationContext();
            new Thread(() -> {
                try { ClockState.fetch(app, 8000); } catch (Exception ignored) { /* offline: what is shown stays */ }
                reading = false;
            }, "aimon-clock-poll").start();
        }
    };

    /** the bubble's 알람 item */
    static void open(Context c) {
        c.startActivity(new Intent(c, ClockActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (state != null) {   // the picker was in front and the system ended this sheet meanwhile: its result still belongs to this alarm (the owner is the account now; another one finds no such alarm)
            toneAlarmId = state.getString("toneAlarmId", "");
            toneOwner = Account.current(this);
        }
        if (Account.signedIn(this) && !Alarms.moduleOn(this)) {   // the Alarm module is off: it only hides, nothing is read, written or deleted
            Toast.makeText(getApplicationContext(), Tx.t("CK_MODULE_OFF"), Toast.LENGTH_LONG).show();
            ended = true;
            finish();
            return;
        }
        if (!Account.signedIn(this)) {   // the pet may be off: its alarms ring all the same, and the app icon's 알람 and a notice's 열기 end here
            Toast.makeText(getApplicationContext(), Tx.t("CK_NEED"), Toast.LENGTH_LONG).show();
            ended = true;
            finish();
            return;
        }
        sheet = new ClockSheet(this, this);
        alarms = new ClockAlarms(this, sheet, this);
        timers = new ClockTimers(this, sheet, this);
        stopwatch = new ClockStopwatch(this, sheet, this);
        world = new ClockWorld(this, sheet, this);
        sheet.addTab("alarm", Tx.t("CK_TAB_ALARM"), alarms);
        sheet.addTab("timer", Tx.t("CK_TAB_TIMER"), timers);
        sheet.addTab("stopwatch", Tx.t("CK_TAB_STOPWATCH"), stopwatch);
        sheet.addTab("world", Tx.t("CK_TAB_WORLD"), world);
        setContentView(sheet);
        barsLike(PetBubble.themeOf(this).surface);
        sheet.showSaved("alarm");
        Alarms.watch(reload);
        ClockState.watch(clockReload, why -> {
            if (stopwatch != null && !ended) stopwatch.failed(why);
            if (world != null && !ended) world.failed(why);
        });
        draw();   // the saved list at once, or 불러오는 중
        drawClock();
        sheet.open();
        main.postDelayed(clockPoll, CLOCK_POLL_MS);
        reload();
    }

    /** the account's alarms and clock, asked again (the sheet opened, or 다시 시도) */
    @Override public void reload() {
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                Alarms.fetch(app, 20000);
                Alarms.schedule(app);
            } catch (Exception e) {
                runOnUiThread(() -> { if (ended) return; if (alarms != null) alarms.loadFailed(); if (timers != null) timers.loadFailed(); });   // says so only when nothing is saved
            }
        }, "aimon-alarms").start();
        new Thread(() -> {
            try {
                ClockState.fetch(app, 20000);
            } catch (Exception e) {
                runOnUiThread(() -> { if (stopwatch != null && !ended) { stopwatch.loadFailed(); world.loadFailed(); } });   // says so only when nothing is saved
            }
        }, "aimon-clock").start();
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

    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putString("toneAlarmId", toneAlarmId);   // never the account's key
    }

    /** leaving it ends the sheet, except while the file picker for an alarm sound is in front (that sent the user home) */
    static boolean endsOnStop(boolean hasSheet, boolean changingConfig, boolean ended, boolean picking) {
        return hasSheet && !changingConfig && !ended && !picking;
    }

    /* leaving it (home, another app, the screen off) ends it: what waits for its undo or its keyboard key goes now */
    @Override protected void onStop() {
        super.onStop();
        if (sheet == null || isChangingConfigurations() || ended) return;
        sheet.flush();
        if (!endsOnStop(true, false, false, picking)) return;   // the picker is in front: the sheet stays for when it comes back
        ended = true;
        finish();
    }

    @Override protected void onResume() {
        super.onResume();
        main.removeCallbacks(clockPoll);
        if (sheet != null && !ended) main.postDelayed(clockPoll, 1000L);   // in front again (a dialog, the lock screen): read within a second, then every few seconds
    }

    @Override protected void onPause() {
        main.removeCallbacks(clockPoll);
        super.onPause();
    }

    @Override protected void onDestroy() {
        prepared();
        main.removeCallbacks(clockPoll);
        if (Alarms.watching(reload)) Alarms.watch(null);
        if (ClockState.watching(clockReload)) ClockState.watch(null, null);
        sheet = null;
        alarms = null;
        timers = null;
        stopwatch = null;
        world = null;
        super.onDestroy();
    }

    /* ------------------------------------------------------------ the list: the saved view with the waiting changes on it */

    private void draw() {
        if (alarms == null || ended) return;
        Alarms.View v = Alarms.cached(this);
        List<String> addingAlarms = new ArrayList<>(), addingTimers = new ArrayList<>();
        for (Op op : ops) if (op.kind.equals("add")) (op.timer ? addingTimers : addingAlarms).add(op.text);
        if (v == null) {
            alarms.setItems(null, addingAlarms, 0);
            timers.setItems(null, addingTimers, 0);
            return;
        }
        List<Alarms.Item> list = new ArrayList<>();
        final long now = System.currentTimeMillis();
        long until = Alarms.offUntil(v, now);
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
        alarms.setOff(until);
        alarms.setItems(list, addingAlarms, v.offset);
        timers.setItems(list, addingTimers, v.offset);
    }

    /* the stopwatch and the world clock: the account's clock with the presses on their way */
    private void drawClock() {
        if (stopwatch == null || ended) return;
        ClockState.View v = ClockState.shown(this);
        stopwatch.setView(v);
        world.setCities(v == null ? null : v.cities);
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

    @Override public void addAlarm(String hhmm) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("tz", zone())
                    .put("alarm", new JSONObject().put("kind", "alarm").put("t", hhmm));
            final java.util.Set<String> before = new java.util.HashSet<>();   // the new alarm is the one not here yet: others may ring at its time
            Alarms.View had = Alarms.cached(this);
            if (had != null) for (Alarms.Item it : had.items) before.add(it.id);
            send(new Op("add", "", ClockAlarms.timeText(this, hhmm), null, false), "alarmAdd", a, why -> {
                if (why != null && alarms != null && !ended) alarms.addFailed(why);
                if (why == null) sayRing(null, hhmm, before);
                if (why == null && alarms != null && !ended) alarms.noticeAllOff(newIdAt(hhmm, before));   // decision 6: a new alarm while all alarms are off
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    @Override public void add(String text) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("text", text).put("tz", zone());
            send(new Op("add", "", text, null, true), "alarmAdd", a, why -> {
                if (why != null && timers != null && !ended) timers.addFailed(text, why);
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    @Override public void addTimer(double minutes) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("tz", zone())
                    .put("alarm", new JSONObject().put("kind", "timer").put("mins", minutes));
            final String words = ClockTimers.length(minutes);
            send(new Op("add", "", words, null, true), "alarmAdd", a, why -> {
                if (why != null && timers != null && !ended) timers.failed(why);
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    @Override public void patch(Alarms.Item item, JSONObject patch) { patch(item, patch, 0); }

    @Override public void patch(Alarms.Item item, JSONObject patch, int mission) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("id", item.id).put("patch", patch).put("tz", zone());
            if (mission > 0) a.put("mission", mission);   // a locked sleep-proof alarm: its sums were solved
            send(new Op("set", item.id, "", patch, item.timer()), "alarmSet", a, why -> {
                failedItem(item, why);
                if (why == null && (patch.has("t") || patch.has("days") || patch.optInt("on") == 1)) sayRing(item.id, null, null);
                if (why == null && !item.on && patch.optInt("on") == 1 && alarms != null && !ended) alarms.noticeAllOff(item.id);
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    /** A tone picker may outlive the account that opened it; keep that identity on the write. */
    void patchTone(Alarms.Item item, JSONObject patch, Account.Id owner) {
        if (!Account.owns(this, owner)) return;
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("id", item.id).put("patch", patch).put("tz", zone());
            Op op = new Op("set", item.id, "", patch, item.timer());
            ops.add(op);
            draw();
            Alarms.change(getApplicationContext(), owner, "alarmSet", a, why -> {
                ops.remove(op);
                failedItem(item, why);
                draw();
            });
        } catch (Exception ignored) { }
    }

    /* the kept view takes it at once and the call waits for the network; the list is redrawn by Alarms.watch */
    @Override public boolean quiet(String fn, JSONObject arg) {
        return !ended && Alarms.quiet(this, fn, arg);
    }

    @Override public void copyAlarm(Alarms.Item item) {
        try {
            JSONObject al = new JSONObject().put("kind", "alarm").put("t", item.t).put("days", item.days).put("label", item.label)
                    .put("hard", item.hard).put("pre", item.pre).put("snz", item.snz).put("hol", item.hol).put("dev", item.dev)
                    .put("rise", item.rise ? 1 : 0);
            if (item.tone != null) al.put("tone", new JSONObject().put("k", item.tone.key).put("n", item.tone.name)
                    .put("s", item.tone.start).put("e", item.tone.end));
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("tz", zone()).put("alarm", al);
            final java.util.Set<String> before = new java.util.HashSet<>();
            Alarms.View had = Alarms.cached(this);
            if (had != null) for (Alarms.Item it : had.items) before.add(it.id);
            final String hhmm = item.t;
            send(new Op("add", "", ClockAlarms.timeText(this, hhmm), null, false), "alarmAdd", a, why -> {
                if (why != null && alarms != null && !ended) alarms.addFailed(why);
                if (why == null) sayRing(null, hhmm, before);
                if (why == null && alarms != null && !ended) alarms.noticeAllOff(newIdAt(hhmm, before));   // decision 6: a new alarm while all alarms are off
            });
        } catch (Exception ignored) { /* plain values */ }
    }

    /** the id of the alarm just added at `hhmm` (not in `before`), or "" when the kept list does not show it yet */
    private String newIdAt(String hhmm, java.util.Set<String> before) {
        Alarms.View v = ended ? null : Alarms.cached(this);
        if (v != null) for (Alarms.Item it : v.items) if (it.t.equals(hhmm) && !before.contains(it.id)) return it.id;
        return "";
    }

    @Override public void openSetting(Intent setting) {
        if (ended) return;
        picking = true;   // the settings screen covers the sheet: onStop must not end it
        try { startActivityForResult(setting, SETTING); }
        catch (android.content.ActivityNotFoundException e) {   // no such screen on this phone: the app's own settings page
            try { startActivityForResult(new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.parse("package:" + getPackageName())), SETTING); }
            catch (RuntimeException e2) { picking = false; }
        }
        catch (RuntimeException e) { picking = false; }
    }

    @Override public void delete(Alarms.Item item) { delete(item, 0); }

    @Override public void delete(Alarms.Item item, int mission) {
        try {
            JSONObject a = new JSONObject().put("req", Notes.newRequest()).put("id", item.id);
            if (mission > 0) a.put("mission", mission);
            send(new Op("del", item.id, "", null, item.timer()), "alarmDel", a, why -> failedItem(item, why));
        } catch (Exception ignored) { /* plain values */ }
    }

    /** after a new time or days, or a switch on: when the server says that alarm rings next (`id`, or a new one by its time) */
    private void sayRing(String id, String hhmm, java.util.Set<String> before) {
        Alarms.View v = ended ? null : Alarms.cached(this);
        if (v == null) return;
        long now = System.currentTimeMillis();
        for (Alarms.Item it : v.items) {
            if (id != null ? !it.id.equals(id) : !it.t.equals(hhmm) || before.contains(it.id)) continue;
            String words = ClockAlarms.ringsIn(it, v.offset, now);
            if (words == null) continue;
            Toast.makeText(getApplicationContext(), words, Toast.LENGTH_SHORT).show();
            return;
        }
    }

    private void failedItem(Alarms.Item item, String why) {
        if (why == null || ended) return;
        if (item.timer() && timers != null) timers.failed(why);
        else if (alarms != null) alarms.failed(why);
    }

    @Override public void stopwatch(String press) {
        if (stopwatch == null || ended) return;
        stopwatch.failed("");
        if (!ClockState.press(this, press)) stopwatch.failed(press.equals("lap") ? Tx.t("CK_LAPS_FULL", ClockState.MAX_LAPS) : Tx.t("CK_LOADING"));
    }

    @Override public void cities(List<String> cities) {
        if (world == null || ended) return;
        world.failed("");
        ClockState.setCities(this, cities);
    }

    @Override public void editTone(Alarms.Item item) {
        if (ended || item == null) return;
        toneAlarmId = item.id;
        toneOwner = Account.current(this);
        final Account.Id owner = toneOwner;
        final java.util.ArrayList<String> labels = new java.util.ArrayList<>();
        final java.util.ArrayList<Integer> acts = new java.util.ArrayList<>();
        if (item.tone != null) { labels.add(Tx.t("CK_TONE_PART")); acts.add(TONE_PART); }
        labels.add(Tx.t("CK_TONE_CHOOSE")); acts.add(TONE_CHOOSE);
        labels.add(Tx.t("CK_TONE_SAVED")); acts.add(TONE_SAVED);
        labels.add(Tx.t("CK_TONE_DEFAULT")); acts.add(TONE_DEFAULT);
        new android.app.AlertDialog.Builder(this).setTitle(Tx.t("CK_TONE"))
                .setItems(labels.toArray(new String[0]), (dialog, which) -> {
                    if (!Account.owns(this, owner)) return;
                    int act = acts.get(which);
                    if (act == TONE_DEFAULT) {
                        try { patchTone(item, new JSONObject().put("tone", JSONObject.NULL), owner); } catch (Exception ignored) { }
                    } else if (act == TONE_SAVED) {
                        savedTones(item.id, owner);
                    } else if (act == TONE_PART) {
                        if (item.tone != null) openSaved(item.id, owner, item.tone.key, item.tone.name);
                    } else {
                        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("audio/*");
                        picking = true;   // the file picker covers the sheet: onStop must not end it (that sent the user home)
                        try { startActivityForResult(pick, PICK_TONE); }
                        catch (RuntimeException e) { picking = false; if (alarms != null) alarms.failed(Tx.t("CK_TONE_FAILED")); }
                    }
                }).show();
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PICK_TONE || request == SETTING) picking = false;
        if (request != PICK_TONE || result != RESULT_OK || data == null || data.getData() == null || toneAlarmId.isEmpty()) return;
        final String id = toneAlarmId;
        final android.net.Uri uri = data.getData();
        final Context app = getApplicationContext();
        final Account.Id owner = toneOwner;
        if (!Account.owns(app, owner)) return;
        preparing();
        new Thread(() -> {
            AlarmToneUpload.Selected selected = null;
            try {
                selected = AlarmToneUpload.select(app, uri);
                final AlarmToneUpload.Selected ready = selected;
                main.post(() -> {
                    prepared();
                    Alarms.View view = Alarms.cached(app);
                    Alarms.Item item = view == null ? null : view.find(id);
                    if (ended || isFinishing() || !Account.owns(app, owner) || item == null) { ready.file.delete(); return; }
                    AlarmToneEditor.show(this, item, ready, owner);
                });
            } catch (Exception e) {
                if (selected != null) selected.file.delete();
                main.post(() -> { prepared(); if (!ended && alarms != null) alarms.failed(Tx.t("CK_TONE_FAILED")); });
            }
        }, "aimon-tone-select").start();
    }

    private void preparing() {
        prepared();
        prep = android.widget.Toast.makeText(this, Tx.t("CK_TONE_PREP"), android.widget.Toast.LENGTH_LONG);
        prep.show();
    }

    private void prepared() {
        if (prep != null) prep.cancel();
        prep = null;
    }

    /** a saved sound of the account (a name in the list, or the alarm's own) into the section editor */
    private void openSaved(String id, Account.Id owner, String key, String name) {
        final Context app = getApplicationContext();
        preparing();
        new Thread(() -> {
            try {
                AlarmToneUpload.Selected ready = AlarmToneUpload.existing(app, owner, key, name);
                main.post(() -> {
                    prepared();
                    Alarms.View view = Alarms.cached(app);
                    Alarms.Item item = view == null ? null : view.find(id);
                    if (ended || isFinishing() || !Account.owns(app, owner) || item == null) { ready.file.delete(); return; }
                    AlarmToneEditor.show(this, item, ready, owner);
                });
            } catch (Exception e) { main.post(() -> { prepared(); if (!ended && alarms != null) alarms.failed(Tx.t("CK_TONE_FAILED")); }); }
        }, "aimon-tone-saved").start();
    }

    private void savedTones(String id, Account.Id owner) {
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                org.json.JSONArray list = Account.requestArray(app, owner, "alarmToneList", new org.json.JSONArray().put(new JSONObject()), 15000);
                main.post(() -> {
                    if (ended || isFinishing() || !Account.owns(app, owner)) return;
                    java.util.ArrayList<String> names = new java.util.ArrayList<>(), keys = new java.util.ArrayList<>();
                    for (int i = 0; i < list.length(); i++) {
                        JSONObject entry = list.optJSONObject(i);
                        if (entry == null) continue;
                        String key = entry.optString("k"), name = entry.optString("n");
                        if (key.matches("[0-9a-f]{64}") && !name.isEmpty()) { keys.add(key); names.add(name); }
                    }
                    if (names.isEmpty()) { android.widget.Toast.makeText(this, Tx.t("CK_TONE_EMPTY"), android.widget.Toast.LENGTH_LONG).show(); return; }
                    new android.app.AlertDialog.Builder(this).setTitle(Tx.t("CK_TONE_SAVED"))
                            .setItems(names.toArray(new String[0]), (dialog, which) -> openSaved(id, owner, keys.get(which), names.get(which)))
                            .show();
                });
            } catch (Exception e) { main.post(() -> { if (!ended && alarms != null) alarms.failed(Tx.t("CK_TONE_FAILED")); }); }
        }, "aimon-tone-list").start();
    }

    @Override public void pickTime(int minuteOfDay) {
        if (ended) return;
        PetCard.time(this, minuteOfDay, minute -> { if (sheet != null) sheet.picked(minute); });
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
