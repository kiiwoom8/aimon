package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Instrumentation;
import android.app.NotificationManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ResolveInfo;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.provider.Settings;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.uiautomator.By;
import androidx.test.uiautomator.UiDevice;
import androidx.test.uiautomator.UiObject2;
import androidx.test.uiautomator.Until;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.function.BooleanSupplier;

import static org.junit.Assume.assumeTrue;
import static org.junit.Assert.*;

/* The alarm module's touches (docs/ALARM_QUIET.md 3, 5, 11, 16, 19-25, 28), on the emulator with no network (Alarms.offline): the question
   of a row's switch, a row's long press and the undo bar, the headline's 끄기, the snooze lengths and a volume key at the ring, the notice
   after 끄기, the quick settings tile, the launcher's shortcuts and the warnings that the phone cannot ring. Each is judged by what it leaves in the outbox and the kept view. */
@RunWith(AndroidJUnit4.class)
public class AlarmTouchTest {
    private static final String DEVICE = "alarmtouch";
    private final Instrumentation ins = InstrumentationRegistry.getInstrumentation();
    private Context ctx;
    private String email, key, device;

    private SharedPreferences identity() {
        return ctx.getSharedPreferences("identity", Context.MODE_PRIVATE);
    }

    @Before public void signIn() {
        ctx = ins.getTargetContext();
        Tx.init(ctx);
        SharedPreferences id = identity();
        email = id.getString("email", "");
        key = id.getString("key", "");
        device = id.getString("device", "");
        id.edit().putString("email", "alarm@test.invalid").putString("key", "test").putString("device", DEVICE).apply();
        ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
        Alarms.offline = true;
    }

    @After public void restore() {
        try {
            if (AlarmRing.ringing()) {   // a test that failed while it rang must not leave the ring for the next one
                final String id = AlarmRing.id();
                final long at = AlarmRing.at();
                ins.runOnMainSync(() -> AlarmRing.answer(ctx, "stop", id, at, true));
            }
            Account.cache(ctx).edit().putString("modules", "{\"alarm\":0}").apply();
            Alarms.schedule(ctx);   // the module off cancels what the test set
            ctx.getSystemService(NotificationManager.class).cancelAll();
        } finally {
            Alarms.offline = false;
            ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
            identity().edit().putString("email", email).putString("key", key).putString("device", device).apply();
        }
    }

    private static long dayAt(int plus, int h, int m) {
        Calendar c = Calendar.getInstance();
        c.add(Calendar.DAY_OF_MONTH, plus);
        c.set(Calendar.HOUR_OF_DAY, h); c.set(Calendar.MINUTE, m); c.set(Calendar.SECOND, 0); c.set(Calendar.MILLISECOND, 0);
        return c.getTimeInMillis();
    }

    private static JSONObject alarm(String id, String t, int days, int hard, long... fires) throws Exception {
        JSONArray f = new JSONArray();
        for (long x : fires) f.put(x);
        return new JSONObject().put("id", id).put("kind", "alarm").put("label", "").put("on", 1).put("t", t).put("days", days)
                .put("dev", "auto").put("rise", 0).put("snz", 5).put("autos", 0).put("hard", hard).put("fires", f);
    }

    private void store(JSONObject... items) throws Exception {
        JSONArray a = new JSONArray();
        for (JSONObject o : items) a.put(o);
        assertTrue(Alarms.store(ctx, new JSONObject().put("now", System.currentTimeMillis()).put("seq", 1).put("items", a)));
    }

    private static boolean has(long[] all, long one) {
        for (long x : all) if (x == one) return true;
        return false;
    }

    private static void until(String what, long ms, BooleanSupplier done) {
        long end = System.currentTimeMillis() + ms;
        while (!done.getAsBoolean() && System.currentTimeMillis() < end) android.os.SystemClock.sleep(100);
        assertTrue(what, done.getAsBoolean());
    }

    private static void texts(View v, String text, List<TextView> out) {
        if (v.getVisibility() != View.VISIBLE) return;
        if (v instanceof TextView && text.equals(((TextView) v).getText().toString())) out.add((TextView) v);
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) texts(((ViewGroup) v).getChildAt(i), text, out);
    }

    private static List<TextView> texts(View root, String text) {
        List<TextView> out = new ArrayList<>();
        texts(root, text, out);
        return out;
    }

    /** the alarm page as ClockActivity wires it: a quiet change goes to Alarms.quiet, a setting screen is only noted */
    private ClockAlarms page(ClockSheet[] sheet, List<Intent> opened) {
        ClockSheet.Listener listener = new ClockSheet.Listener() {
            @Override public boolean quiet(String fn, JSONObject arg) { return Alarms.quiet(ctx, fn, arg); }
            @Override public void openSetting(Intent setting) { opened.add(setting); }
            @Override public void addAlarm(String hhmm) { }
            @Override public void add(String text) { }
            @Override public void patch(Alarms.Item item, JSONObject patch) { }
            @Override public void delete(Alarms.Item item) { }
            @Override public void pickTime(int m) { }
            @Override public void addTimer(double minutes) { }
            @Override public void stopwatch(String press) { }
            @Override public void cities(List<String> cities) { }
            @Override public void openWeb() { }
            @Override public void closed() { }
        };
        sheet[0] = new ClockSheet(ctx, listener);
        ClockAlarms page = new ClockAlarms(ctx, sheet[0], listener);
        page.blockedForTest = 0;
        sheet[0].addTab("alarm", Tx.t("CK_TAB_ALARM"), page);
        sheet[0].showSaved("alarm");
        return page;
    }

    /* 오늘 꺼 둔 알람: a ring turned off for today is listed with 다시 켜기, comes back with one touch, and the list is empty the next day */
    @Test public void todaysMutedAlarmIsListedComesBackAndIsGoneTheNextDay() throws Exception {
        long ring = (System.currentTimeMillis() / 60000 + 10) * 60000;
        assumeTrue("not in the last minutes of a day", ring < dayAt(1, 0, 0));
        Calendar c = Calendar.getInstance();
        c.setTimeInMillis(ring);
        store(alarm("a", String.format(java.util.Locale.ROOT, "%02d:%02d", c.get(Calendar.HOUR_OF_DAY), c.get(Calendar.MINUTE)), 127, 0, ring, ring + 86400000L));
        ins.runOnMainSync(() -> {
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = page(s, new ArrayList<>());
            Alarms.View v = Alarms.cached(ctx);
            page.setItems(v.items, new ArrayList<>(), v.offset);
            assertTrue("nothing muted: no list", texts(s[0], Tx.t("AQ_SHELF")).isEmpty());
            texts(s[0], ClockAlarms.justLabel(ring, v.offset, System.currentTimeMillis())).get(0).performClick();
            Alarms.View off = Alarms.cached(ctx);
            page.setItems(off.items, new ArrayList<>(), off.offset);
            assertEquals("listed", 1, texts(s[0], Tx.t("AQ_SHELF")).size());
            texts(s[0], Tx.t("AL_OFF_BACK")).get(0).performClick();
            Alarms.View back = Alarms.cached(ctx);
            assertTrue("it rings today again", has(back.find("a").fires, ring));
            page.setItems(back.items, new ArrayList<>(), back.offset);
            assertTrue("off the list", texts(s[0], Tx.t("AQ_SHELF")).isEmpty());
            texts(s[0], ClockAlarms.justLabel(ring, back.offset, System.currentTimeMillis())).get(0).performClick();
            Alarms.View again = Alarms.cached(ctx);
            page.setItems(again.items, new ArrayList<>(), again.offset);
            assertEquals(1, texts(s[0], Tx.t("AQ_SHELF")).size());
            page.setItems(again.items, new ArrayList<>(), again.offset + 86400000L);   // the server clock a day on
            assertTrue("the next day: empty", texts(s[0], Tx.t("AQ_SHELF")).isEmpty());
        });
        // a one-time alarm as the server sends it off: no skips, no rings, only its time
        store(alarm("b", "00:00", 0, 0).put("on", 0).put("at", ring));
        ins.runOnMainSync(() -> {
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = page(s, new ArrayList<>());
            Alarms.View v = Alarms.cached(ctx);
            page.setItems(v.items, new ArrayList<>(), v.offset);
            texts(s[0], Tx.t("AL_OFF_BACK")).get(0).performClick();
            assertTrue("the one-time alarm rings today again", has(Alarms.cached(ctx).find("b").fires, ring));
        });
    }

    /* 11: 끄기 on the headline leaves out that one ring: the alarm's later rings and the other alarm stay */
    @Test public void theHeadlineButtonSkipsOnlyTheNextRing() throws Exception {
        long first = dayAt(1, 7, 0), second = dayAt(2, 7, 0);
        store(alarm("a", "07:00", 127, 0, first, second), alarm("b", "08:00", 127, 0, dayAt(1, 8, 0), dayAt(2, 8, 0)));
        ins.runOnMainSync(() -> {
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = page(s, new ArrayList<>());
            Alarms.View v = Alarms.cached(ctx);
            page.setItems(v.items, new ArrayList<>(), v.offset);
            List<TextView> just = texts(s[0], ClockAlarms.justLabel(first, v.offset, System.currentTimeMillis()));
            assertEquals("the headline's button and one on each row", 3, just.size());
            just.get(0).performClick();   // the top bar comes before the rows
        });
        JSONArray outbox = Alarms.outbox(ctx);
        assertEquals(1, outbox.length());
        assertEquals("alarmSet", outbox.getJSONObject(0).getString("fn"));
        JSONObject arg = outbox.getJSONObject(0).getJSONObject("arg");
        assertEquals("a", arg.getString("id"));
        assertEquals(1, arg.getJSONObject("patch").getInt("skipNext"));
        assertEquals(first, arg.getJSONObject("patch").getLong("skipAt"));
        Alarms.View after = Alarms.cached(ctx);
        assertFalse("that ring is gone", has(after.find("a").fires, first));
        assertTrue("the next day's stays", has(after.find("a").fires, second));
        assertTrue("the other alarm is untouched", has(after.find("b").fires, dayAt(1, 8, 0)));
    }

    /** touches the switch of the 07:00 alarm on the open page and reads the choices of its question */
    private List<UiObject2> ask(UiDevice screen) {
        UiObject2 sw = screen.wait(Until.findObject(By.desc(Tx.t("B_ALARM") + " " + ClockAlarms.timeText(ctx, "07:00"))), 15000);
        assertNotNull("the switch of the row", sw);
        sw.click();
        assertNotNull("it asks how long", screen.wait(Until.findObject(By.text(Tx.t("AQ_ASK"))), 10000));
        return screen.findObjects(By.res("android:id/text1"));
    }

    /* 5: the switch of a repeating alarm asks just this day / some days / keep it off, and sends only what is chosen */
    @Test public void theSwitchAsksHowLong() throws Exception {
        long first = dayAt(1, 7, 0), second = dayAt(2, 7, 0);
        UiDevice screen = UiDevice.getInstance(ins);
        store(alarm("ask000001", "07:00", 127, 0, first, second));
        Instrumentation.ActivityMonitor shown = ins.addMonitor(ClockActivity.class.getName(), null, false);
        Activity a = null;
        SharedPreferences pet = TailmonService.prefs(ctx);
        boolean petOn = TailmonService.enabled(ctx);
        try {
            pet.edit().putBoolean("on", false).apply();   // with the pet off too: the alarms ring all the same, so their page opens (24: the icon's 알람)
            ClockActivity.open(ctx);
            a = ins.waitForMonitorWithTimeout(shown, 15000);
            assertNotNull("the alarm page", a);
            List<UiObject2> choices = ask(screen);
            List<String> words = new ArrayList<>();
            for (UiObject2 c : choices) words.add(c.getText());
            assertEquals(java.util.Arrays.asList(ClockAlarms.justLabel(first, 0, System.currentTimeMillis()), Tx.t("AQ_ASK_DAYS"), Tx.t("AQ_ASK_ALWAYS")), words);
            screen.pressBack();
            assertTrue("the question closes", screen.wait(Until.gone(By.text(Tx.t("AQ_ASK"))), 10000));
            assertEquals("closed without a choice: nothing is sent", 0, Alarms.outbox(ctx).length());
            assertEquals("and it stays on", 1, Alarms.cached(ctx).items.size());
            assertTrue(Alarms.cached(ctx).find("ask000001").on);

            ask(screen).get(0).click();   // just this day
            until("one ring is left out", 10000, () -> Alarms.outbox(ctx).length() == 1);
            JSONObject patch = Alarms.outbox(ctx).getJSONObject(0).getJSONObject("arg").getJSONObject("patch");
            assertEquals(first, patch.getLong("skipAt"));
            assertFalse("never switched off", patch.has("on"));
            assertTrue("the day after rings", has(Alarms.cached(ctx).find("ask000001").fires, second));

            ask(screen).get(2).click();   // keep it off
            until("switched off", 10000, () -> Alarms.outbox(ctx).length() == 2);
            assertEquals(0, Alarms.outbox(ctx).getJSONObject(1).getJSONObject("arg").getJSONObject("patch").getInt("on"));
            assertFalse(Alarms.cached(ctx).find("ask000001").on);
        } finally {
            pet.edit().putBoolean("on", petOn).apply();
            ins.removeMonitor(shown);
            if (a != null) ins.runOnMainSync(a::finish);
        }
    }

    /** the real screen, beside the drawn pictures of UiShotsTest (the ui-shots artifact of the CI run) */
    private void picture(UiDevice screen, String name) {
        java.io.File dir = new java.io.File(ctx.getExternalFilesDir(null), "ui-shots");
        if (dir.isDirectory() || dir.mkdirs()) screen.takeScreenshot(new java.io.File(dir, name + ".png"));
    }

    /* 28, 3: a long press on a row offers every choice; just this day leaves one ring out, and the bar says what rings next and undoes it */
    @Test public void aLongPressOffersEveryChoiceAndTheBarUndoes() throws Exception {
        long first = dayAt(1, 7, 0), second = dayAt(2, 7, 0);
        UiDevice screen = UiDevice.getInstance(ins);
        store(alarm("menu00001", "07:00", 127, 0, first, second));
        Instrumentation.ActivityMonitor shown = ins.addMonitor(ClockActivity.class.getName(), null, false);
        Activity a = null;
        try {
            ClockActivity.open(ctx);
            a = ins.waitForMonitorWithTimeout(shown, 15000);
            assertNotNull("the alarm page", a);
            String time = ClockAlarms.timeText(ctx, "07:00");
            UiObject2 sw = screen.wait(Until.findObject(By.desc(Tx.t("B_ALARM") + " " + time)), 15000);
            assertNotNull("the switch of the row", sw);
            android.graphics.Rect row = sw.getParent().getVisibleBounds();
            int x = row.left + row.width() / 6, y = row.centerY();   // on the time, left of the row's button and switch
            picture(screen, "alarm-real-list");
            screen.swipe(x, y, x, y, 240);   // held 1.2 s
            assertNotNull("the row's menu", screen.wait(Until.findObject(By.res("android:id/text1")), 10000));
            List<UiObject2> choices = screen.findObjects(By.res("android:id/text1"));
            List<String> words = new ArrayList<>();
            for (UiObject2 c : choices) words.add(c.getText());
            long now = System.currentTimeMillis();
            assertEquals(java.util.Arrays.asList(ClockAlarms.justLabel(first, 0, now), Tx.t("AQ_ASK_DAYS"), Tx.t("AQ_ASK_ALWAYS"), Tx.t("AQ_COPY"), Tx.t("NT_DELETE")), words);
            assertEquals("nothing is sent yet", 0, Alarms.outbox(ctx).length());

            choices.get(0).click();
            String bar = Tx.t("AQ_SKIP_BAR", time, ClockAlarms.dayText(second, 0, now), time.replace(' ', '\u00a0'));   // clockOf keeps the time in one piece
            assertNotNull("the bar: " + bar, screen.wait(Until.findObject(By.text(bar)), 10000));
            picture(screen, "alarm-real-bar");
            assertEquals(1, Alarms.outbox(ctx).length());
            assertFalse(has(Alarms.cached(ctx).find("menu00001").fires, first));
            assertTrue("the day after rings", has(Alarms.cached(ctx).find("menu00001").fires, second));
            screen.findObject(By.text(bar)).getParent().findObject(By.text(Tx.t("AL_UNDO"))).click();
            until("the ring is back", 10000, () -> has(Alarms.cached(ctx).find("menu00001").fires, first));
            assertTrue("the bar goes", screen.wait(Until.gone(By.text(bar)), 10000));
            screen.waitForIdle();   // the list is drawn again: a touch that starts on the old row is lost with it
            row = screen.wait(Until.findObject(By.desc(Tx.t("B_ALARM") + " " + time)), 10000).getParent().getVisibleBounds();
            screen.click(row.left + row.width() / 6, row.centerY());   // the row opens: its editor
            assertNotNull("the day presets", screen.wait(Until.findObject(By.text(Tx.t("CK_WEEKDAYS"))), 10000));
            picture(screen, "alarm-real-editor");
        } finally {
            ins.removeMonitor(shown);
            if (a != null) ins.runOnMainSync(a::finish);
        }
    }

    private android.app.Notification answerNotice() {
        for (android.service.notification.StatusBarNotification n : ctx.getSystemService(NotificationManager.class).getActiveNotifications())
            if (n.getId() == 7451) return n.getNotification();   // Alarms NOTE_SKIPPED = AlarmRing NOTE_AFTER: one place for every answer
        return null;
    }

    private static String line(android.app.Notification n, String key) {
        return String.valueOf(n.extras.getCharSequence(key));
    }

    /* 19: 15분 touched at the ring snoozes 15 minutes, whatever the alarm's own length is */
    @Test public void aSnoozeLengthIsPickedAtTheRing() throws Exception {
        Instrumentation.ActivityMonitor shown = ins.addMonitor(AlarmActivity.class.getName(), null, false);
        try {
            store(alarm("snz000001", "00:00", 0, 0, System.currentTimeMillis() + 10000));
            Alarms.schedule(ctx);
            Activity a = ringScreen(shown);
            ins.runOnMainSync(() -> {
                View root = a.getWindow().getDecorView();
                for (int m : new int[]{5, 10, 15, 30}) assertEquals(m + " minutes", 1, texts(root, Tx.t("AQ_SNZ_N", m)).size());
                texts(root, Tx.t("AQ_SNZ_N", 15)).get(0).performClick();
            });
            until("the ring ends", 5000, () -> !AlarmRing.ringing());
            JSONArray outbox = Alarms.outbox(ctx);
            assertEquals(1, outbox.length());
            assertEquals("snooze", outbox.getJSONObject(0).getString("act"));
            assertEquals(15, outbox.getJSONObject(0).getInt("mins"));
        } finally {
            ins.removeMonitor(shown);
        }
    }

    /* 20, 21, 16: after 끄기 a notice names the next alarm and turns off today's other one; its answer names the first ring after today */
    @Test public void afterAStopTheNoticeNamesTheNextAndTurnsOffTheRest() throws Exception {
        if (android.os.Build.VERSION.SDK_INT >= 33)
            UiDevice.getInstance(ins).executeShellCommand("pm grant " + ctx.getPackageName() + " android.permission.POST_NOTIFICATIONS");
        long now = System.currentTimeMillis(), later = Alarms.nextMidnight(now, 0) - 1000, tomorrow = dayAt(1, 9, 0);
        java.text.DateFormat hm = android.text.format.DateFormat.getTimeFormat(ctx);
        store(alarm("stop00001", "00:00", 0, 0, now + 10000), alarm("stop00002", "23:59", 127, 0, later, tomorrow));
        Alarms.schedule(ctx);
        until("it rings", 45000, AlarmRing::ringing);
        assertEquals("stop00001", AlarmRing.id());
        ins.runOnMainSync(() -> AlarmRing.answer(ctx, "stop", AlarmRing.id(), AlarmRing.at(), false));
        until("the notice after the stop", 10000, () -> answerNotice() != null);
        android.app.Notification after = answerNotice();
        assertEquals(Tx.t("AQ_NEXT_IS", ClockAlarms.dayText(later, 0, now), hm.format(new java.util.Date(later))), line(after, android.app.Notification.EXTRA_TITLE));
        assertEquals("one button: today's other alarm", 1, after.actions.length);
        assertEquals(Tx.t("AQ_REST_OFF", 1), String.valueOf(after.actions[0].title));

        after.actions[0].actionIntent.send();
        until("off today, and the answer is up", 10000, () -> off() && answerNotice() != null
                && Tx.t("AL_OFF_DONE").equals(line(answerNotice(), android.app.Notification.EXTRA_TITLE)));
        assertFalse("today's other ring is left out", has(Alarms.cached(ctx).find("stop00002").fires, later));
        assertTrue("tomorrow's stays", has(Alarms.cached(ctx).find("stop00002").fires, tomorrow));
        assertEquals(Tx.t("AL_NEXT_RING", ClockAlarms.dayText(tomorrow, 0, now), Alarms.clock(tomorrow)), line(answerNotice(), android.app.Notification.EXTRA_TEXT));
        assertEquals(Tx.t("AL_UNDO"), String.valueOf(answerNotice().actions[0].title));
    }

    /** the ring screen of the ring that goes now (the ring itself may have opened it already) */
    private Activity ringScreen(Instrumentation.ActivityMonitor shown) {
        until("it rings", 45000, AlarmRing::ringing);
        ctx.startActivity(new Intent(ctx, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        Activity a = ins.waitForMonitorWithTimeout(shown, 15000);
        assertNotNull("the ring screen", a);
        ins.waitForIdleSync();
        return a;
    }

    private boolean press(Activity a, int code) {
        boolean[] taken = new boolean[1];
        ins.runOnMainSync(() -> taken[0] = a.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, code)));
        return taken[0];
    }

    /* 22: a volume key at the ring is 다시 알림 */
    @Test public void aVolumeKeySnoozes() throws Exception {
        Instrumentation.ActivityMonitor shown = ins.addMonitor(AlarmActivity.class.getName(), null, false);
        try {
            store(alarm("vol000001", "00:00", 0, 0, System.currentTimeMillis() + 10000));
            Alarms.schedule(ctx);
            Activity a = ringScreen(shown);
            assertTrue("the key is taken", press(a, KeyEvent.KEYCODE_VOLUME_DOWN));
            until("the ring ends", 5000, () -> !AlarmRing.ringing());
            JSONArray outbox = Alarms.outbox(ctx);
            assertEquals(1, outbox.length());
            assertEquals("snooze", outbox.getJSONObject(0).getString("act"));
            assertEquals("vol000001", outbox.getJSONObject(0).getString("id"));
        } finally {
            ins.removeMonitor(shown);
        }
    }

    /* 22: but not of a hard alarm: its keys do nothing */
    @Test public void aVolumeKeyLeavesAHardAlarmRinging() throws Exception {
        Instrumentation.ActivityMonitor shown = ins.addMonitor(AlarmActivity.class.getName(), null, false);
        Activity a = null;
        try {
            store(alarm("vol000002", "07:00", 0, 1).put("live", System.currentTimeMillis() - 5000));
            Alarms.schedule(ctx);
            a = ringScreen(shown);
            assertTrue("taken, so the volume does not change either", press(a, KeyEvent.KEYCODE_VOLUME_DOWN));
            assertTrue(press(a, KeyEvent.KEYCODE_VOLUME_UP));
            android.os.SystemClock.sleep(1500);
            assertTrue("it rings on", AlarmRing.ringing());
            assertEquals("nothing answered", 0, Alarms.outbox(ctx).length());
        } finally {
            ins.removeMonitor(shown);
            if (a != null) ins.runOnMainSync(a::finish);
        }
    }

    private boolean off() {
        return Alarms.offUntil(Alarms.cached(ctx), System.currentTimeMillis()) > 0;
    }

    private void clickTile() {
        ins.runOnMainSync(() -> {
            AlarmTile tile = new AlarmTile() {{ attachBaseContext(ctx); }};   // not bound by the system: no Tile to draw, the click alone
            tile.onClick();
        });
    }

    /* 23: the quick settings tile turns today's alarms off, and on again */
    @Test public void theTileTurnsTodayOffAndOn() throws Exception {
        List<ResolveInfo> tiles = ctx.getPackageManager().queryIntentServices(
                new Intent("android.service.quicksettings.action.QS_TILE").setPackage(ctx.getPackageName()), 0);
        assertEquals("the tile is offered to the system", 1, tiles.size());
        assertEquals(AlarmTile.class.getName(), tiles.get(0).serviceInfo.name);
        assertEquals("android.permission.BIND_QUICK_SETTINGS_TILE", tiles.get(0).serviceInfo.permission);
        store(alarm("t", "07:00", 127, 0, dayAt(1, 7, 0)));
        assertFalse(off());
        clickTile();
        until("off today", 10000, () -> off() && "off".equals(Account.cache(ctx).getString("alarmsAnswer", "")));
        JSONArray outbox = Alarms.outbox(ctx);
        assertEquals(1, outbox.length());
        assertEquals("alarmOff", outbox.getJSONObject(0).getString("fn"));
        assertEquals(1, outbox.getJSONObject(0).getJSONObject("arg").getInt("on"));
        clickTile();
        until("on again", 10000, () -> !off() && Alarms.outbox(ctx).length() == 2);
        assertEquals(0, Alarms.outbox(ctx).getJSONObject(1).getJSONObject("arg").getInt("on"));
    }

    /* 24: the launcher's two shortcuts; 오늘 알람 끄기 sends one alarmOff, and a second press sends nothing more */
    @Test public void theShortcutTurnsTodayOffOnce() throws Exception {
        UiDevice.getInstance(ins).executeShellCommand("cmd shortcut reset-throttling");
        AlarmShortcuts.publish(ctx);
        Map<String, ShortcutInfo> made = new HashMap<>();
        for (ShortcutInfo i : ctx.getSystemService(ShortcutManager.class).getDynamicShortcuts()) made.put(i.getId(), i);
        assertTrue("알람", made.containsKey("alarm"));
        assertTrue("오늘 알람 끄기", made.containsKey("alarm_off"));
        assertEquals(Tx.t("AQ_TILE"), String.valueOf(made.get("alarm_off").getShortLabel()));
        assertEquals(ClockActivity.class.getName(), made.get("alarm").getIntent().getComponent().getClassName());
        Intent press = new Intent(made.get("alarm_off").getIntent()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        assertEquals(AlarmOffActivity.class.getName(), press.getComponent().getClassName());

        store(alarm("s", "07:00", 127, 0, dayAt(1, 7, 0)));
        ctx.startActivity(press);
        until("off today", 10000, () -> off() && "off".equals(Account.cache(ctx).getString("alarmsAnswer", "")));
        JSONArray outbox = Alarms.outbox(ctx);
        assertEquals(1, outbox.length());
        assertEquals("alarmOff", outbox.getJSONObject(0).getString("fn"));
        assertEquals(1, outbox.getJSONObject(0).getJSONObject("arg").getInt("on"));
        assertFalse("today only", outbox.getJSONObject(0).getJSONObject("arg").has("to"));
        Account.cache(ctx).edit().remove("alarmsAnswer").apply();
        ctx.startActivity(press);
        until("answered again", 10000, () -> "off".equals(Account.cache(ctx).getString("alarmsAnswer", "")));
        assertTrue("still off", off());
        assertEquals("nothing more sent", 1, Alarms.outbox(ctx).length());
    }

    /** the warning rows for these blocked bits: each row's words, and the screen its button opens */
    private List<Intent> warnings(int bits, String... words) throws Exception {
        List<Intent> opened = new ArrayList<>();
        store(alarm("w", "07:00", 127, 0, dayAt(1, 7, 0)));
        ins.runOnMainSync(() -> {
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = page(s, opened);
            page.blockedForTest = bits;
            Alarms.View v = Alarms.cached(ctx);
            page.setItems(v.items, new ArrayList<>(), v.offset);
            assertEquals("one button for each reason, bits " + bits, words.length, texts(s[0], Tx.t("AQ_WARN_FIX")).size());
            for (int i = 0; i < words.length; i++) assertFalse(words[i], texts(s[0], words[i]).isEmpty());
            for (TextView fix : texts(s[0], Tx.t("AQ_WARN_FIX"))) fix.performClick();
        });
        assertEquals(words.length, opened.size());
        return opened;
    }

    /* 25: why the phone may not ring, each reason with the button to its own setting */
    @Test public void eachBlockedReasonOpensItsSetting() throws Exception {
        String pkg = ctx.getPackageName();
        List<Intent> all = warnings(7, Tx.t("AQ_WARN_NOTIF"), Tx.t("AQ_WARN_EXACT"), Tx.t("AQ_WARN_FULL"));
        assertEquals(Settings.ACTION_APP_NOTIFICATION_SETTINGS, all.get(0).getAction());
        assertEquals(pkg, all.get(0).getStringExtra(Settings.EXTRA_APP_PACKAGE));
        assertEquals(Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, all.get(1).getAction());
        assertEquals("package:" + pkg, all.get(1).getDataString());
        assertEquals(Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT, all.get(2).getAction());
        assertEquals("package:" + pkg, all.get(2).getDataString());
        String[] channels = {AlarmRing.CHANNEL, AlarmRing.CHANNEL_LOUD};
        for (int i = 0; i < 2; i++) {   // one of the two alarm channels turned down
            Intent one = warnings(8 << i, Tx.t("AQ_WARN_NOTIF")).get(0);
            assertEquals(Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS, one.getAction());
            assertEquals(pkg, one.getStringExtra(Settings.EXTRA_APP_PACKAGE));
            assertEquals(channels[i], one.getStringExtra(Settings.EXTRA_CHANNEL_ID));
        }
        assertEquals("all notifications off says it once", Settings.ACTION_APP_NOTIFICATION_SETTINGS, warnings(9, Tx.t("AQ_WARN_NOTIF")).get(0).getAction());
    }
}
