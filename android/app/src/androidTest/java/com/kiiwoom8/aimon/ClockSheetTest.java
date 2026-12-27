package com.kiiwoom8.aimon;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;

import static org.junit.Assert.*;

/* The bubble's 알람 sheet (ClockSheet, ClockAlarms): what the editor does to an alarm before the server answers, the next ring
   it works out, and every state of the alarm page drawn and laid out on a phone-sized screen (loading, empty, a list, one alarm
   open, a deletion waiting for 실행 취소, a refusal). */
@RunWith(AndroidJUnit4.class)
public class ClockSheetTest {
    private static Alarms.Item item(String id, String t, int days, boolean on) {
        Alarms.Item it = new Alarms.Item();
        it.id = id; it.t = t; it.days = days; it.on = on;
        return it;
    }

    @Test public void editsShowAtOnce() throws Exception {
        Alarms.Item it = item("a1", "07:30", 31, true);
        it.fires = new long[]{5000};
        Alarms.applyLocal(it, new JSONObject().put("label", "run").put("hard", 2).put("pre", 15).put("snz", 10), 0);
        assertEquals("run", it.label);
        assertEquals(2, it.hard);
        assertEquals(15, it.pre);
        assertEquals(10, it.snz);
        assertEquals("a setting that does not move the ring keeps the server's fires", 1, it.fires.length);
        Alarms.applyLocal(it, new JSONObject().put("t", "08:00"), 0);
        assertEquals("08:00", it.t);
        assertEquals("a new time drops the server's fires", 0, it.fires.length);
        Alarms.applyLocal(it, new JSONObject().put("on", 0), 0);
        assertFalse(it.on);
        assertEquals("a one-time alarm skipped turns off", 0, Alarms.nextRing(it, 0, 0));
        Alarms.Item once = item("a2", "07:30", 0, true);
        Alarms.applyLocal(once, new JSONObject().put("skipNext", 1), 0);
        assertFalse(once.on);
    }

    @Test public void sheetEndsOnStopUnlessThePickerIsOpen() {
        assertTrue("leaving the sheet ends it", ClockActivity.endsOnStop(true, false, false, false));
        assertFalse("the file picker for an alarm sound is in front", ClockActivity.endsOnStop(true, false, false, true));
        assertFalse("a rotation", ClockActivity.endsOnStop(true, true, false, false));
        assertFalse("already ended", ClockActivity.endsOnStop(true, false, true, false));
        assertFalse("no sheet", ClockActivity.endsOnStop(false, false, false, false));
    }

    @Test public void nextRingFollowsTheDays() {
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.set(java.util.Calendar.HOUR_OF_DAY, 12);
        cal.set(java.util.Calendar.MINUTE, 0);
        cal.set(java.util.Calendar.SECOND, 0);
        cal.set(java.util.Calendar.MILLISECOND, 0);
        long now = cal.getTimeInMillis();
        long offset = 7000;   // the server's clock is ahead
        Alarms.Item daily = item("d", "13:00", 0, true);
        assertEquals("later today, 13:00 sharp whatever the phone's clock is off by", now + 3600000L, Alarms.nextRing(daily, offset, now));
        Alarms.Item earlier = item("e", "11:00", 127, true);
        cal.add(java.util.Calendar.DAY_OF_MONTH, 1);
        cal.set(java.util.Calendar.HOUR_OF_DAY, 11);
        assertEquals("tomorrow", cal.getTimeInMillis(), Alarms.nextRing(earlier, offset, now));
        assertEquals("off never rings", 0, Alarms.nextRing(item("o", "13:00", 127, false), offset, now));
        Alarms.Item served = item("s", "13:00", 127, true);
        served.fires = new long[]{now + offset + 99, now + offset + 999};
        assertEquals("the server's fires win", now + offset + 99, Alarms.nextRing(served, offset, now));
        served.skip = now + offset + 99;
        assertEquals("a skipped ring is passed over", now + offset + 999, Alarms.nextRing(served, offset, now));
    }

    private static ClockState.Act act(String kind, long w) {
        return new ClockState.Act(kind, w, null, null);
    }

    @Test public void stopwatchPressesWorkOnTheServersState() {
        ClockState.Sw s = new ClockState.Sw();
        assertNull("nothing to stop", ClockState.step(s, act("stop", 1000)));
        assertNull("nothing to lap", ClockState.step(s, act("lap", 1000)));
        assertNull("nothing to reset", ClockState.step(s, act("reset", 1000)));
        ClockState.Sw run = ClockState.step(s, act("start", 10000));
        assertTrue(run.on);
        assertEquals(10000, run.start);
        assertNull("a running one starts no more", ClockState.step(run, act("start", 11000)));
        assertEquals(2500, run.elapsed(12500));
        ClockState.Sw lap = ClockState.step(run, act("lap", 12500));
        assertArrayEquals("a lap is the time elapsed at the press", new long[]{2500}, lap.laps);
        lap = ClockState.step(lap, act("lap", 15000));
        assertArrayEquals(new long[]{2500, 5000}, lap.laps);
        ClockState.Sw stopped = ClockState.step(lap, act("stop", 16000));
        assertFalse(stopped.on);
        assertEquals("the time kept", 6000, stopped.acc);
        assertEquals("a stopped one stands still", 6000, stopped.elapsed(99999));
        assertArrayEquals("the laps stay", new long[]{2500, 5000}, stopped.laps);
        ClockState.Sw again = ClockState.step(stopped, act("start", 20000));
        assertEquals("it goes on from the kept time", 7000, again.elapsed(21000));
        ClockState.Sw clean = ClockState.step(stopped, act("reset", 30000));
        assertEquals(0, clean.acc);
        assertEquals(0, clean.laps.length);
        ClockState.Sw full = ClockState.step(new ClockState.Sw(), act("start", 0));
        full.laps = new long[ClockState.MAX_LAPS];
        assertNull("the 100th lap is not taken in silence: the caller says so", ClockState.step(full, act("lap", 5)));
    }

    @Test public void clockViewIsRead() throws Exception {
        ClockState.View v = ClockState.parse(new JSONObject("{\"now\":5000,\"seq\":3,\"swrev\":4,\"cities\":[\"Asia/Tokyo\",\"UTC\"],"
                + "\"sw\":{\"on\":1,\"start\":4000,\"acc\":100,\"laps\":[50,90]}}"), 700);
        assertEquals(4, v.rev);
        assertEquals(2, v.cities.size());
        assertTrue(v.sw.on);
        assertEquals(2, v.sw.laps.length);
        assertEquals("acc plus the time since start on the server's clock", 1100, v.sw.elapsed(5000));
        assertEquals("an old server's answer has no stopwatch", 0, ClockState.parse(new JSONObject("{\"now\":1}"), 0).sw.laps.length);
    }

    @Test public void timerWordsAndNumbers() {
        Tx.init(InstrumentationRegistry.getInstrumentation().getTargetContext());
        assertEquals(Tx.t("CK_MIN", 5), ClockTimers.length(5));
        assertEquals(Tx.t("CK_HOUR", 1), ClockTimers.length(60));
        assertEquals(Tx.t("CK_SEC", 30), ClockTimers.length(0.5));
        assertEquals("5:00", ClockTimers.clock(300));
        assertEquals("1:01:01", ClockTimers.clock(3661));
        assertEquals(Double.valueOf(20), ClockTimers.number("20"));
        assertEquals(Double.valueOf(7.5), ClockTimers.number("7,5"));
        assertNull("words go to the server", ClockTimers.number("20분 라면"));
        assertNull(ClockTimers.number("0"));
        assertEquals("1:05.07", ClockStopwatch.format(65070));
        assertEquals("1:00:00.00", ClockStopwatch.format(3600000));
    }

    @Test public void citySearchFindsByNameAndSkipsWhatIsThere() {
        List<String> have = new ArrayList<>();
        List<String> found = ClockWorld.search("tokyo", have, 8);
        assertTrue(found.toString(), found.contains("Asia/Tokyo"));
        have.add("Asia/Tokyo");
        assertFalse("a city already in the list is not offered", ClockWorld.search("tokyo", have, 8).contains("Asia/Tokyo"));
        assertEquals("a city that begins with it comes first", "America/New_York", ClockWorld.search("new york", have, 8).get(0));
        assertTrue(ClockWorld.search("", have, 8).isEmpty());
        assertTrue(ClockWorld.search("utc", have, 8).contains("UTC"));
        assertEquals("Ho Chi Minh", ClockWorld.city("Asia/Ho_Chi_Minh"));
        assertTrue(ClockWorld.search("pa", have, 3).size() <= 3);
    }

    private static int count(View v, Class<?> kind) {
        int n = kind.isInstance(v) && v.getVisibility() == View.VISIBLE ? 1 : 0;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) n += count(((ViewGroup) v).getChildAt(i), kind);
        return n;
    }

    private static TextView find(View v, String text) {
        if (v.getVisibility() != View.VISIBLE) return null;
        if (v instanceof TextView && !(v instanceof EditText) && text.equals(((TextView) v).getText().toString())) return (TextView) v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            TextView t = find(((ViewGroup) v).getChildAt(i), text);
            if (t != null) return t;
        }
        return null;
    }

    private static boolean shows(View v, String text) {
        return find(v, text) != null;
    }

    /** a tap on the text: its own click, else the nearest parent that takes one (a chip or a row) */
    private static void tap(View root, String text) {
        View v = find(root, text);
        assertNotNull("not shown: " + text, v);
        while (v != null && !v.hasOnClickListeners()) v = v.getParent() instanceof View ? (View) v.getParent() : null;
        assertNotNull("nothing to tap at: " + text, v);
        v.performClick();
    }

    private static void layout(View v, int w, int h) {
        v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
        v.layout(0, 0, w, h);
    }

    @Test public void pageDrawsEveryState() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final List<String> calls = new ArrayList<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet.Listener listener = new ClockSheet.Listener() {
                @Override public void addAlarm(String hhmm) { calls.add("alarm " + hhmm); }
                @Override public void add(String text) { calls.add("add " + text); }
                @Override public void patch(Alarms.Item item, JSONObject patch) { calls.add("patch " + item.id + " " + patch); }
                @Override public void delete(Alarms.Item item) { calls.add("delete " + item.id); }
                @Override public void pickTime(int m) { calls.add("pick " + m); }
                @Override public void addTimer(double minutes) { calls.add("timer " + minutes); }
                @Override public void stopwatch(String press) { calls.add("sw " + press); }
                @Override public void cities(List<String> cities) { calls.add("cities " + cities); }
                @Override public void openWeb() { calls.add("web"); }
                @Override public void closed() { calls.add("closed"); }
            };
            ClockSheet s = new ClockSheet(c, listener);
            ClockAlarms page = new ClockAlarms(c, s, listener);
            s.addTab("alarm", Tx.t("CK_TAB_ALARM"), page);
            s.showSaved("alarm");
            int w = 1080, h = 2200;

            page.setItems(null, new ArrayList<>(), 0);
            layout(s, w, h);
            assertTrue("loading", shows(s, Tx.t("CK_LOADING")));
            page.loadFailed();
            layout(s, w, h);
            assertTrue("no list and no answer", shows(s, Tx.t("CK_LOAD_FAIL")));

            page.setItems(new ArrayList<>(), new ArrayList<>(), 0);
            layout(s, w, h);
            assertTrue("empty", shows(s, Tx.t("CK_EMPTY")));
            assertEquals("no field: an alarm is not added by typing", 0, count(s, EditText.class));

            List<Alarms.Item> l = new ArrayList<>();
            Alarms.Item a = item("a1", "07:30", 31, true);
            a.label = "gym";
            l.add(a);
            l.add(item("a2", "22:00", 0, false));
            List<String> adding = new ArrayList<>();
            adding.add("06:00");
            page.setItems(l, adding, 0);
            layout(s, w, h);
            assertTrue(shows(s, ClockAlarms.timeText(c, "07:30")));
            assertTrue(shows(s, "gym"));
            assertTrue("an alarm still being saved shows its time", shows(s, "06:00") && shows(s, Tx.t("CK_SAVING")));
            assertEquals("no name field before a row is opened", 0, count(s, EditText.class));
            assertTrue("no row open: the button adds", shows(s, Tx.t("CK_ADD")) && !shows(s, Tx.t("NT_SAVE")));

            tap(s, ClockAlarms.timeText(c, "07:30"));
            layout(s, w, h);
            assertEquals("the open alarm's name field, no more", 1, count(s, EditText.class));
            assertTrue("a row open: the button saves", shows(s, Tx.t("NT_SAVE")) && !shows(s, Tx.t("CK_ADD")));
            assertFalse("no field has the keyboard by itself", s.findFocus() instanceof EditText);
            assertTrue(shows(s, Tx.t("CK_HARD2")));
            tap(s, Tx.t("CK_HARD2"));
            assertTrue("a chip tap sends the patch", calls.contains("patch a1 {\"hard\":2}"));
            tap(s, Tx.t("CK_DAYS").split(",")[2]);
            assertTrue("a day chip flips its bit", calls.contains("patch a1 {\"days\":" + (31 ^ 4) + "}"));
            tap(s, Tx.t("CK_SET_TIME", ClockAlarms.timeText(c, "07:30")));
            assertTrue(calls.contains("pick " + (7 * 60 + 30)));
            page.picked(8 * 60);
            assertTrue(calls.contains("patch a1 {\"t\":\"08:00\"}"));

            tap(s, Tx.t("NT_DELETE"));
            layout(s, w, h);
            assertTrue("the undo bar", shows(s, Tx.t("CK_DELETED")));
            assertFalse("the row is gone while the undo waits", shows(s, "gym"));
            assertFalse("nothing is sent before the undo time", calls.contains("delete a1"));
            tap(s, Tx.t("NT_UNDO"));
            layout(s, w, h);
            assertTrue("the undo brings it back", shows(s, "gym"));
            tap(s, ClockAlarms.timeText(c, "07:30"));
            tap(s, Tx.t("NT_DELETE"));
            page.flush();
            assertTrue("closing sends the deletion", calls.contains("delete a1"));

            // the off alarm's new time turns it on (as the web page does)
            page.setItems(l, new ArrayList<>(), 0);
            tap(s, ClockAlarms.timeText(c, "22:00"));
            page.picked(23 * 60);
            assertTrue(calls.contains("patch a2 {\"t\":\"23:00\",\"on\":1}"));

            // the other tabs
            ClockTimers timers = new ClockTimers(c, s, listener);
            ClockStopwatch sw = new ClockStopwatch(c, s, listener);
            ClockWorld world = new ClockWorld(c, s, listener);
            s.addTab("timer", Tx.t("CK_TAB_TIMER"), timers);
            s.addTab("stopwatch", Tx.t("CK_TAB_STOPWATCH"), sw);
            s.addTab("world", Tx.t("CK_TAB_WORLD"), world);
            layout(s, w, h);
            assertTrue("a tab bar once there are several tabs", shows(s, Tx.t("CK_TAB_WORLD")));
            s.showTab(1);
            Alarms.Item t5 = item("t1", "00:00", 0, true);
            t5.kind = "timer";
            t5.mins = 5;
            t5.at = System.currentTimeMillis() + 300000;
            List<Alarms.Item> both = new ArrayList<>(l);
            both.add(t5);
            timers.setItems(both, new ArrayList<>(), 0);
            layout(s, w, h);
            assertTrue("a running timer counts down", shows(s, "5:00") || shows(s, "4:59"));
            assertFalse("alarms stay on their own tab", shows(s, "gym"));
            tap(s, Tx.t("CK_MIN", 10));
            assertTrue(calls.contains("timer 10.0"));
            tap(s, Tx.t("CK_CANCEL"));
            assertTrue("a timer is cancelled with one tap", calls.contains("delete t1"));
            s.showTab(2);
            ClockState.View view = new ClockState.View();
            view.sw.on = true;
            view.sw.start = System.currentTimeMillis();
            view.sw.laps = new long[]{1000, 2500};
            sw.setView(view);
            layout(s, w, h);
            assertTrue(shows(s, Tx.t("CK_SW_STOP")) && shows(s, Tx.t("CK_SW_LAP")));
            assertTrue("the laps, newest first", shows(s, Tx.t("CK_LAP_N", 2)) && shows(s, Tx.t("CK_LAP_N", 1)));
            tap(s, Tx.t("CK_SW_LAP"));
            assertTrue(calls.contains("sw lap"));
            tap(s, Tx.t("CK_SW_STOP"));
            assertTrue(calls.contains("sw stop"));
            s.showTab(3);
            List<String> cs = new ArrayList<>();
            cs.add("Asia/Tokyo");
            world.setCities(cs);
            layout(s, w, h);
            assertTrue(shows(s, "Tokyo") && shows(s, Tx.t("CK_THIS_PHONE")));
            tap(s, Tx.t("NT_DELETE"));
            assertTrue("a city is taken off with the whole list as it should be", calls.contains("cities []"));
            fieldWithHint(s, Tx.t("CK_CITY_HINT")).setText("seoul");
            layout(s, w, h);
            tap(s, "Seoul");
            assertTrue(calls.contains("cities [Asia/Tokyo, Asia/Seoul]"));
            s.showTab(0);

            // 알람 추가: the time picker, one new alarm at the time picked (the open row keeps its own), then its row opens
            page.setItems(l, new ArrayList<>(), 0);
            layout(s, w, h);
            calls.clear();
            assertTrue("the 22:00 row is still open: the button saves", shows(s, Tx.t("NT_SAVE")) && !shows(s, Tx.t("CK_ADD")));
            tap(s, Tx.t("NT_SAVE"));
            layout(s, w, h);
            assertEquals("save closes the row", 0, count(s, EditText.class));
            for (String call : calls) assertFalse("save asks for no time: " + call, call.startsWith("pick"));
            assertTrue("closed: the button adds again", shows(s, Tx.t("CK_ADD")) && !shows(s, Tx.t("NT_SAVE")));
            calls.clear();
            tap(s, Tx.t("CK_ADD"));
            assertTrue("the button asks for the time: " + calls, calls.size() == 1 && calls.get(0).matches("pick \\d+"));
            page.picked(6 * 60 + 5);
            assertEquals("a new alarm, no change of another", "alarm 06:05", calls.get(calls.size() - 1));
            assertEquals(2, calls.size());
            List<Alarms.Item> more = new ArrayList<>(l);
            more.add(item("a3", "06:05", 0, true));
            page.setItems(more, new ArrayList<>(), 0);
            layout(s, w, h);
            assertEquals("the new alarm's row is open", 1, count(s, EditText.class));
            page.picked(6 * 60 + 10);
            assertEquals("the next pick is the open row's", "patch a3 {\"t\":\"06:10\"}", calls.get(calls.size() - 1));
            page.addFailed("alarms are full");
            layout(s, w, h);
            assertTrue("a refused add says why", shows(s, "alarms are full"));
        });
    }

    private static EditText fieldWithHint(View v, String hint) {
        if (v instanceof EditText && hint.equals(String.valueOf(((EditText) v).getHint()))) return (EditText) v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            EditText e = fieldWithHint(((ViewGroup) v).getChildAt(i), hint);
            if (e != null) return e;
        }
        return null;
    }

    /* a row opened low in a long list is scrolled into view: its editor is not left below the fold */
    @Test public void openedRowIsScrolledIntoView() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet.Listener listener = new ClockSheet.Listener() {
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
            ClockSheet s = new ClockSheet(c, listener);
            ClockAlarms page = new ClockAlarms(c, s, listener);
            s.addTab("alarm", "alarm", page);
            s.showSaved("alarm");
            List<Alarms.Item> l = new ArrayList<>();
            for (int i = 0; i < 15; i++) l.add(item("a" + i, String.format(java.util.Locale.US, "%02d:00", 6 + i), 31, true));
            page.setItems(l, new ArrayList<>(), 0);
            layout(s, 1080, 1600);
            android.widget.ScrollView scroll = null;
            for (int i = 0; i < page.getChildCount(); i++) if (page.getChildAt(i) instanceof android.widget.ScrollView) scroll = (android.widget.ScrollView) page.getChildAt(i);
            assertNotNull(scroll);
            assertEquals(0, scroll.getScrollY());
            String last = ClockAlarms.timeText(c, "20:00");
            tap(s, last);
            layout(s, 1080, 1600);
            View box = find(s, last);
            View rows = ((ViewGroup) scroll.getChildAt(0)).getChildAt(3);   // under the warnings, the top bar and the today-off list, in the same scroll
            assertTrue("the top bar scrolls with the rows", rows.getTop() > 0);
            while (box.getParent() != rows) box = (View) box.getParent();
            int top = rows.getTop() + box.getTop(), bottom = rows.getTop() + box.getBottom();
            assertTrue("scrolled to the opened row", scroll.getScrollY() > 0);
            assertTrue("the row's top is in view", top >= scroll.getScrollY());
            assertTrue("the whole row, or its top when it is taller than the list", top == scroll.getScrollY()
                    || bottom <= scroll.getScrollY() + scroll.getHeight());
            int min = Math.round(44 * c.getResources().getDisplayMetrics().density) - 1;
            for (String word : new String[]{Tx.t("CK_DAYS").split(",")[0], Tx.t("CK_HARD1"), Tx.t("CK_FOLD"), Tx.t("NT_DELETE")})
                assertTrue("44 dp to touch: " + word, find(s, word).getHeight() >= min);
            // closed: the row is still shown
            tap(s, Tx.t("CK_FOLD"));
            layout(s, 1080, 1600);
            View row = find(s, last);
            rows = ((ViewGroup) scroll.getChildAt(0)).getChildAt(3);
            while (row.getParent() != rows) row = (View) row.getParent();
            assertTrue("the closed row is in view", rows.getTop() + row.getTop() >= scroll.getScrollY()
                    && rows.getTop() + row.getBottom() <= scroll.getScrollY() + scroll.getHeight());
        });
    }

    @Test public void savingSaysWhenItRings() {
        Tx.init(InstrumentationRegistry.getInstrumentation().getTargetContext());
        Alarms.Item it = item("a1", "07:30", 0, true);
        long now = 1_000_000_000L;
        it.fires = new long[]{now + (7 * 60 + 12) * 60000L};
        assertEquals(Tx.t("CK_RINGS_IN", Tx.t("CK_HOUR", 7) + " " + Tx.t("CK_MIN", 12)), ClockAlarms.ringsIn(it, 0, now));
        it.on = false;
        assertEquals(null, ClockAlarms.ringsIn(it, 0, now));
    }

    @Test public void aFailedLoadCanBeAskedAgain() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final List<String> calls = new ArrayList<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet.Listener listener = new ClockSheet.Listener() {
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
                @Override public void reload() { calls.add("reload"); }
            };
            ClockSheet s = new ClockSheet(c, listener);
            ClockAlarms page = new ClockAlarms(c, s, listener);
            s.addTab("alarm", "alarm", page);
            s.showSaved("alarm");
            page.setItems(null, new ArrayList<>(), 0);
            page.loadFailed();
            layout(s, 1080, 1600);
            tap(s, Tx.t("CK_RETRY"));
            assertEquals("reload", calls.get(0));
            assertTrue(shows(s, Tx.t("CK_LOADING")));
        });
    }

    /* every tab of the sheet has the one height, and its bottom control sits on the page's bottom edge */
    @Test public void tabsShareOneHeight() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet.Listener listener = new ClockSheet.Listener() {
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
            ClockSheet s = new ClockSheet(c, listener);
            ClockAlarms alarms = new ClockAlarms(c, s, listener);
            ClockTimers timers = new ClockTimers(c, s, listener);
            ClockStopwatch stopwatch = new ClockStopwatch(c, s, listener);
            ClockWorld world = new ClockWorld(c, s, listener);
            s.addTab("alarm", "alarm", alarms);
            s.addTab("timer", "timer", timers);
            s.addTab("stopwatch", "stopwatch", stopwatch);
            s.addTab("world", "world", world);
            List<Alarms.Item> l = new ArrayList<>();
            for (int i = 0; i < 15; i++) l.add(item("a" + i, String.format(java.util.Locale.US, "%02d:00", 6 + i), 31, i % 2 == 0));
            alarms.setItems(l, new ArrayList<>(), 0);
            View[] pages = {alarms, timers, stopwatch, world};
            int[][] sizes = {{1080, 2200}, {2200, 1080}, {1080, 1100}};
            for (int[] wh : sizes) {
                int sheetH = -1;
                for (int k = 0; k < 4; k++) {
                    s.showTab(k);
                    layout(s, wh[0], wh[1]);
                    int h = s.getChildAt(0).getHeight();
                    if (sheetH < 0) sheetH = h;
                    assertEquals("one height on tab " + k + " at " + wh[0] + "x" + wh[1], sheetH, h);
                    assertTrue("the sheet fits the screen", h <= wh[1]);
                    ViewGroup page = (ViewGroup) pages[k];
                    View last = null;
                    for (int i = 0; i < page.getChildCount(); i++) if (page.getChildAt(i).getVisibility() != View.GONE) last = page.getChildAt(i);
                    assertNotNull(last);
                    // pinned = its bottom margin from the page's bottom (알람 추가 keeps 12 dp under it; CI 2026-12-15: 376 expected, 364 was)
                    int under = last.getLayoutParams() instanceof ViewGroup.MarginLayoutParams
                            ? ((ViewGroup.MarginLayoutParams) last.getLayoutParams()).bottomMargin : 0;
                    assertEquals("bottom control pinned on tab " + k + " at " + wh[0] + "x" + wh[1],
                            page.getHeight() - page.getPaddingBottom() - under, last.getBottom(), 1);
                }
                if (wh[1] == 2200) {
                    View scroll = ((ViewGroup) alarms).getChildAt(0);
                    for (int i = 0; i < ((ViewGroup) alarms).getChildCount(); i++) if (((ViewGroup) alarms).getChildAt(i) instanceof ClockUi.MaxScroll) scroll = ((ViewGroup) alarms).getChildAt(i);
                    s.showTab(0);
                    layout(s, wh[0], wh[1]);
                    assertTrue("a long alarm list scrolls inside the sheet", scroll.canScrollVertically(1));
                }
            }
        });
    }

    /* ---- the alarm page's quiet states: turned off for one ring, for some days, or all of them ---- */

    private static long dayAt(int plus, int h, int m) {
        Calendar c = Calendar.getInstance();
        c.add(Calendar.DAY_OF_MONTH, plus);
        c.set(Calendar.HOUR_OF_DAY, h); c.set(Calendar.MINUTE, m); c.set(Calendar.SECOND, 0); c.set(Calendar.MILLISECOND, 0);
        return c.getTimeInMillis();
    }

    private static String weekdayOf(long ms) {
        Calendar c = Calendar.getInstance();
        c.setTimeInMillis(ms);
        return Tx.t("AQ_WEEKDAYS").split(",")[(c.get(Calendar.DAY_OF_WEEK) + 5) % 7];
    }

    /** a time as the page writes it in a sentence: "AM 7:00" never breaks across lines */
    private static String clock(Context c, String hhmm) {
        return ClockAlarms.timeText(c, hhmm).replace(' ', '\u00a0');
    }

    private static void all(View v, List<View> out, java.util.function.Predicate<View> wanted) {
        if (v.getVisibility() != View.VISIBLE) return;
        if (wanted.test(v)) out.add(v);
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) all(((ViewGroup) v).getChildAt(i), out, wanted);
    }

    private static List<View> all(View root, java.util.function.Predicate<View> wanted) {
        List<View> out = new ArrayList<>();
        all(root, out, wanted);
        return out;
    }

    private static List<View> texts(View root, String text) {
        return all(root, v -> v instanceof TextView && !(v instanceof EditText) && text.equals(((TextView) v).getText().toString()));
    }

    /** a line with `part` struck through */
    private static boolean struck(View root, String part) {
        return !all(root, v -> {
            if (!(v instanceof TextView) || !(((TextView) v).getText() instanceof android.text.Spanned)) return false;
            android.text.Spanned s = (android.text.Spanned) ((TextView) v).getText();
            return s.toString().startsWith(part) && s.getSpans(0, s.length(), android.text.style.StrikethroughSpan.class).length > 0;
        }).isEmpty();
    }

    private static int rightOf(View v, View root) {
        int x = v.getWidth();
        for (View p = v; p != root; p = (View) p.getParent()) x += p.getLeft();
        return x;
    }

    /** the alarm tab of a sheet whose listener does nothing (no call leaves the test), with nothing blocked */
    private static ClockAlarms quietPage(Context c, ClockSheet[] sheet) {
        ClockSheet.Listener listener = new ClockSheet.Listener() {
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
        sheet[0] = new ClockSheet(c, listener);
        ClockAlarms page = new ClockAlarms(c, sheet[0], listener);
        page.blockedForTest = 0;
        sheet[0].addTab("alarm", Tx.t("CK_TAB_ALARM"), page);
        sheet[0].showSaved("alarm");
        return page;
    }

    private static List<Alarms.Item> one(Alarms.Item it) {
        List<Alarms.Item> l = new ArrayList<>();
        l.add(it);
        return l;
    }

    /* the one-touch button names the day of the ring it leaves out: on the headline and on the row */
    @Test public void theOneTouchButtonNamesTheDayOfTheRing() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            long soon = System.currentTimeMillis() + 30000;   // today, or tomorrow in the last half minute of a day
            boolean today = ClockAlarms.dayText(soon, 0, System.currentTimeMillis()).equals(Tx.t("CK_TODAY"));
            long[] at = {soon, dayAt(1, 7, 0), dayAt(3, 7, 0)};
            String[] label = {Tx.t(today ? "AQ_JUST_TODAY" : "AQ_JUST_TOMORROW"), Tx.t("AQ_JUST_TOMORROW"), Tx.t("AQ_JUST_DAY", weekdayOf(at[2]))};
            for (int k = 0; k < 3; k++) {
                ClockSheet[] s = new ClockSheet[1];
                ClockAlarms page = quietPage(c, s);
                Alarms.Item it = item("d" + k, "07:00", 127, true);
                it.fires = new long[] {at[k], dayAt(8, 7, 0)};
                page.setItems(one(it), new ArrayList<>(), 0);
                layout(s[0], 1080, 2200);
                assertEquals("headline and row: " + label[k], 2, texts(s[0], label[k]).size());
            }
        });
    }

    /* two rings left out: each a struck time alone, with its own 되돌리기 on the same line */
    @Test public void leftOutRingsAreStruckThroughEachWithUndo() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = quietPage(c, s);
            long now = System.currentTimeMillis();
            Alarms.Item it = item("r", "07:00", 127, true);
            it.fires = new long[] {dayAt(3, 7, 0), dayAt(5, 7, 0), dayAt(7, 7, 0)};
            it.skips = new long[] {dayAt(4, 7, 0), dayAt(6, 7, 0)};
            page.setItems(one(it), new ArrayList<>(), 0);
            layout(s[0], 1080, 2200);
            assertTrue("the first left-out ring", struck(s[0], ClockAlarms.dayText(dayAt(4, 7, 0), 0, now)));
            assertTrue("the second", struck(s[0], ClockAlarms.dayText(dayAt(6, 7, 0), 0, now)));
            assertEquals("each has 되돌리기", 2, texts(s[0], Tx.t("AL_UNDO")).size());
            for (long gone : it.skips) {
                String words = ClockAlarms.dayText(gone, 0, now) + " " + clock(c, "07:00");
                List<View> found = texts(s[0], words);
                assertEquals("the struck line is the time alone: " + words, 1, found.size());
                View time = found.get(0), undo = ((ViewGroup) time.getParent()).getChildAt(1);
                assertEquals(Tx.t("AL_UNDO"), ((TextView) undo).getText().toString());
                assertTrue("on the same line, after it", undo.getLeft() >= time.getRight()
                        && undo.getTop() <= time.getTop() && undo.getBottom() >= time.getBottom());
            }
        });
    }

    /* paused for some days: the row says from when it rings again, with 다시 켜기, and offers no one-touch button */
    @Test public void aPausedRowSaysWhenItRingsAgain() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = quietPage(c, s);
            long now = System.currentTimeMillis();
            Alarms.Item it = item("p", "09:00", 127, true);
            it.pause = dayAt(10, 0, 0);
            it.fires = new long[] {dayAt(10, 9, 0), dayAt(11, 9, 0)};
            page.setItems(one(it), new ArrayList<>(), 0);
            layout(s[0], 1080, 2200);
            assertTrue("from which day and time", shows(s[0], Tx.t("AQ_PAUSED", ClockAlarms.dayText(dayAt(10, 9, 0), 0, now) + " " + clock(c, "09:00"))));
            assertTrue("with 다시 켜기", shows(s[0], Tx.t("AL_OFF_BACK")));
            assertEquals("only the headline has the one-touch button", 1, texts(s[0], Tx.t("AQ_JUST_DAY", ClockAlarms.dayText(dayAt(10, 9, 0), 0, now))).size());
        });
    }

    /* while all alarms are off the top says from when they ring, with 다시 켜기, and no one-touch button shows */
    @Test public void theAllOffBarNamesTheFirstRingAfterIt() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = quietPage(c, s);
            long now = System.currentTimeMillis();
            Alarms.Item it = item("a", "07:00", 127, true);
            it.fires = new long[] {dayAt(6, 7, 0), dayAt(7, 7, 0)};
            Alarms.Item later = item("b", "08:00", 127, true);
            later.fires = new long[] {dayAt(8, 8, 0)};
            List<Alarms.Item> both = one(it);
            both.add(later);
            page.setOff(dayAt(5, 0, 0));
            page.setItems(both, new ArrayList<>(), 0);
            layout(s[0], 1080, 2200);
            assertTrue("until when", shows(s[0], Tx.t("AQ_OFF_BAR", ClockAlarms.dayText(dayAt(6, 7, 0), 0, now), clock(c, "07:00"))));
            assertEquals("one 다시 켜기, above the list", 1, texts(s[0], Tx.t("AL_OFF_BACK")).size());
            assertFalse("nothing more to turn off", shows(s[0], Tx.t("AQ_OFF_ALL")) || shows(s[0], Tx.t("AQ_JUST_DAY", ClockAlarms.dayText(dayAt(6, 7, 0), 0, now))));
            // switched on while all are off: its row says so too, with its own next ring and no button
            page.noticeAllOff("b");
            page.setItems(both, new ArrayList<>(), 0);
            layout(s[0], 1080, 2200);
            List<View> back = texts(s[0], Tx.t("AL_OFF_BACK"));
            assertEquals("the notice has its own 다시 켜기, besides the one above the list", 2, back.size());
            for (View v : back) assertTrue("it can be touched: " + v.getWidth() + "x" + v.getHeight(),
                    v.getWidth() > 0 && v.getHeight() >= (int) (48 * c.getResources().getDisplayMetrics().density));
            List<View> lines = texts(s[0], Tx.t("AQ_OFF_BAR", ClockAlarms.dayText(dayAt(8, 8, 0), 0, now), clock(c, "08:00")));
            assertEquals("the row names this alarm's ring", 1, lines.size());
            View row = (View) lines.get(0).getParent().getParent();   // the line, the row's words, the row
            assertFalse("the row has its switch", all(row, v -> v instanceof ClockUi.Toggle).isEmpty());
            assertTrue("and no 다시 켜기", texts(row, Tx.t("AL_OFF_BACK")).isEmpty());
        });
    }

    /* the headline, the editor's day presets and 공휴일, and every new control: 48 dp to touch, ending where the switches end */
    @Test public void headlinePresetsHolidaysAndTouchSizes() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            ClockSheet[] s = new ClockSheet[1];
            ClockAlarms page = quietPage(c, s);
            long now = System.currentTimeMillis();
            Alarms.Item it = item("h", "07:00", 127, true);
            it.fires = new long[] {dayAt(3, 7, 0), dayAt(5, 7, 0)};
            it.skips = new long[] {dayAt(4, 7, 0)};
            page.setItems(one(it), new ArrayList<>(), 0);
            layout(s[0], 1080, 2200);
            String head = Tx.t("AQ_HEAD", ClockAlarms.dayText(dayAt(3, 7, 0), 0, now), clock(c, "07:00"));
            assertTrue("the headline names the next alarm: " + head, shows(s[0], head));
            tap(s[0], ClockAlarms.timeText(c, "07:00"));
            layout(s[0], 1080, 2200);
            for (String words : new String[] {Tx.t("CK_EVERY_DAY"), Tx.t("CK_WEEKDAYS"), Tx.t("CK_WEEKENDS"), Tx.t("AQ_HOL")})
                assertTrue("in the editor: " + words, shows(s[0], words));
            int min = (int) (48 * c.getResources().getDisplayMetrics().density);
            String just = Tx.t("AQ_JUST_DAY", weekdayOf(dayAt(3, 7, 0)));
            for (String words : new String[] {just, Tx.t("AQ_OFF_ALL"), Tx.t("AL_UNDO"), Tx.t("CK_EVERY_DAY"), Tx.t("CK_WEEKDAYS"),
                    Tx.t("CK_WEEKENDS"), Tx.t("AQ_COPY"), Tx.t("NT_DELETE"), Tx.t("CK_FOLD")}) {
                List<View> found = texts(s[0], words);
                assertFalse("not shown: " + words, found.isEmpty());
                for (View v : found) assertTrue(words + " is " + v.getHeight() + " px", v.getHeight() >= min);
            }
            List<View> switches = all(s[0], v -> v instanceof ClockUi.Toggle);
            assertEquals("the row's switch, 공휴일's and 잠결 끄기 방지's", 3, switches.size());
            for (View v : switches) assertTrue("a switch is " + v.getHeight() + " px", v.getHeight() >= min);
            int edge = rightOf(switches.get(0), s[0]);
            assertEquals("the headline's button ends where the row's switch does", edge, rightOf(texts(s[0], just).get(0), s[0]), 1);
            assertEquals("and so does 모든 알람 끄기", edge, rightOf(texts(s[0], Tx.t("AQ_OFF_ALL")).get(0), s[0]), 1);
        });
    }
}
