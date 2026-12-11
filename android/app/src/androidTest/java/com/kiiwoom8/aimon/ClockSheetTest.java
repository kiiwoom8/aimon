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
import java.util.List;

import static org.junit.Assert.*;

/* The bubble's 알람 sheet (ClockSheet, ClockAlarms): what the editor does to an alarm before the server answers, the next ring
   it works out, and every state of the alarm page drawn and laid out on a phone-sized screen (loading, empty, a list, one alarm
   open, a deletion waiting for 실행 취소, a refusal with the typed words kept). */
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

    @Test public void nextRingFollowsTheDays() {
        java.util.Calendar cal = java.util.Calendar.getInstance();
        cal.set(java.util.Calendar.HOUR_OF_DAY, 12);
        cal.set(java.util.Calendar.MINUTE, 0);
        cal.set(java.util.Calendar.SECOND, 0);
        cal.set(java.util.Calendar.MILLISECOND, 0);
        long now = cal.getTimeInMillis();
        long offset = 7000;   // the server's clock is ahead
        Alarms.Item daily = item("d", "13:00", 0, true);
        assertEquals("later today", now + 3600000L + offset, Alarms.nextRing(daily, offset, now));
        Alarms.Item earlier = item("e", "11:00", 127, true);
        cal.add(java.util.Calendar.DAY_OF_MONTH, 1);
        cal.set(java.util.Calendar.HOUR_OF_DAY, 11);
        assertEquals("tomorrow", cal.getTimeInMillis() + offset, Alarms.nextRing(earlier, offset, now));
        assertEquals("off never rings", 0, Alarms.nextRing(item("o", "13:00", 127, false), offset, now));
        Alarms.Item served = item("s", "13:00", 127, true);
        served.fires = new long[]{now + offset + 99, now + offset + 999};
        assertEquals("the server's fires win", now + offset + 99, Alarms.nextRing(served, offset, now));
        served.skip = now + offset + 99;
        assertEquals("a skipped ring is passed over", now + offset + 999, Alarms.nextRing(served, offset, now));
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
                @Override public void add(String text) { calls.add("add " + text); }
                @Override public void patch(Alarms.Item item, JSONObject patch) { calls.add("patch " + item.id + " " + patch); }
                @Override public void delete(Alarms.Item item) { calls.add("delete " + item.id); }
                @Override public void pickTime(int m) { calls.add("pick " + m); }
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
            assertEquals("only the composer's field takes text", 1, count(s, EditText.class));

            List<Alarms.Item> l = new ArrayList<>();
            Alarms.Item a = item("a1", "07:30", 31, true);
            a.label = "gym";
            l.add(a);
            l.add(item("a2", "22:00", 0, false));
            List<String> adding = new ArrayList<>();
            adding.add("내일 6시 기상");
            page.setItems(l, adding, 0);
            layout(s, w, h);
            assertTrue(shows(s, ClockAlarms.timeText(c, "07:30")));
            assertTrue(shows(s, "gym"));
            assertTrue("an alarm still being saved shows its words", shows(s, "내일 6시 기상") && shows(s, Tx.t("CK_SAVING")));
            assertEquals("no name field before a row is opened", 1, count(s, EditText.class));

            tap(s, ClockAlarms.timeText(c, "07:30"));
            layout(s, w, h);
            assertEquals("the open alarm's name field, no more", 2, count(s, EditText.class));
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

            // a refused add: its words come back into the empty line and the reason shows
            page.addFailed("내일 6시 기상", "alarms are full");
            layout(s, w, h);
            assertTrue(shows(s, "alarms are full"));
            assertEquals("내일 6시 기상", fieldWithHint(s, Tx.t("CK_ADD_HINT")).getText().toString());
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
}
