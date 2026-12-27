package com.kiiwoom8.aimon;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

import java.util.Calendar;
import java.util.TimeZone;

import static org.junit.Assert.*;

/* The phone's quiet changes (Alarms.quietView, the contract in docs/ALARM_QUIET.md) with no device and no network: a
   kept view is JSON, so the change is checked on a JVM. The rings are local clock times, so each test sets the zone the
   way the phone has it: Seoul for the usual cases, New York across both DST changes. CI runs it as one of the emulator
   tests; `bash tools/android_javac.sh --run-quiet` runs it on this PC (it needs org.json, fetched once). */
public class AlarmQuietTest {
    private static final long MIN = 60000L, DAY = 86400000L;
    private TimeZone was;

    @Before public void seoul() { was = TimeZone.getDefault(); TimeZone.setDefault(TimeZone.getTimeZone("Asia/Seoul")); }
    @After public void restoreZone() { TimeZone.setDefault(was); }

    /* a local clock time in the zone the test set */
    static long at(int y, int mo, int d, int h, int mi) {
        Calendar c = Calendar.getInstance(); c.clear(); c.set(y, mo - 1, d, h, mi); return c.getTimeInMillis();
    }
    static long utc(int y, int mo, int d, int h, int mi) {
        Calendar c = Calendar.getInstance(TimeZone.getTimeZone("UTC")); c.clear(); c.set(y, mo - 1, d, h, mi); return c.getTimeInMillis();
    }
    /** n daily rings at t from the day `from` (ms of its midnight) on, as the server lists them */
    static long[] rings(String t, long from, int n) {
        long[] out = new long[n];
        int h = Integer.parseInt(t.substring(0, 2)), m = Integer.parseInt(t.substring(3));
        for (int i = 0; i < n; i++) {
            Calendar c = Calendar.getInstance(); c.setTimeInMillis(from); c.add(Calendar.DAY_OF_MONTH, i);
            c.set(Calendar.HOUR_OF_DAY, h); c.set(Calendar.MINUTE, m); c.set(Calendar.SECOND, 0); c.set(Calendar.MILLISECOND, 0);
            out[i] = c.getTimeInMillis();
        }
        return out;
    }
    static JSONArray arr(long... v) { JSONArray a = new JSONArray(); for (long x : v) a.put(x); return a; }
    static JSONObject daily(String id, String t, long... fires) throws Exception {
        return new JSONObject().put("id", id).put("kind", "alarm").put("on", 1).put("t", t).put("days", 127).put("at", 0)
                .put("hard", 0).put("pre", 30).put("skip", 0).put("snooze", 0).put("pause", 0).put("fires", arr(fires));
    }
    static JSONObject view(JSONObject... items) throws Exception {
        JSONArray a = new JSONArray();
        for (JSONObject o : items) a.put(o);
        return new JSONObject().put("off", 0).put("items", a);
    }
    static JSONObject item(JSONObject v, String id) {
        JSONArray a = v.optJSONArray("items");
        for (int i = 0; i < a.length(); i++) if (a.optJSONObject(i).optString("id").equals(id)) return a.optJSONObject(i);
        throw new AssertionError("no alarm " + id);
    }
    static long first(JSONObject o) { return o.optJSONArray("fires").optLong(0); }
    static int count(JSONObject o) { return o.optJSONArray("fires").length(); }
    static boolean change(JSONObject v, String fn, JSONObject arg, long now) throws Exception { return Alarms.quietView(v, fn, arg, now, 0); }
    static JSONObject patch(String id, JSONObject p) throws Exception { return new JSONObject().put("req", "t").put("id", id).put("patch", p); }
    static JSONObject alarmOff(boolean on, String to) throws Exception {
        JSONObject a = new JSONObject().put("req", "t").put("on", on ? 1 : 0);
        if (to != null) a.put("to", to);
        return a;
    }

    /* 1-4: one ring, and taking it back */
    @Test public void skipOneRing() throws Exception {
        long now = at(2026, 12, 14, 23, 50), d15 = at(2026, 12, 15, 0, 0);
        JSONObject v = view(daily("a", "07:00", rings("07:00", d15, 16)));
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("skipNext", 1).put("skipAt", at(2026, 12, 15, 7, 0))), now));
        assertEquals(at(2026, 12, 16, 7, 0), first(item(v, "a")));
        assertEquals(at(2026, 12, 15, 7, 0), item(v, "a").optLong("skip"));
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("skipNext", 0)), now));
        assertEquals(at(2026, 12, 15, 7, 0), first(item(v, "a")));
        assertEquals(0, item(v, "a").optLong("skip"));
    }

    @Test public void skipOfARingNotListedChangesNothing() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertFalse(change(v, "alarmSet", patch("a", new JSONObject().put("skipNext", 1).put("skipAt", at(2026, 12, 15, 8, 0))), now));
        assertEquals(0, item(v, "a").optLong("skip"));
    }

    @Test public void oneTimeAlarmSkipTurnsItOff() throws Exception {
        long now = at(2026, 12, 14, 20, 0), ring = at(2026, 12, 14, 21, 0);
        JSONObject o = new JSONObject().put("id", "o").put("kind", "alarm").put("on", 1).put("days", 0).put("at", ring)
                .put("skip", 0).put("snooze", 0).put("pause", 0).put("fires", arr(ring));
        JSONObject v = view(o);
        assertTrue(change(v, "alarmSet", patch("o", new JSONObject().put("skipNext", 1).put("skipAt", ring)), now));
        assertEquals(0, item(v, "o").optInt("on"));
        assertEquals(0, count(item(v, "o")));
    }

    /* 5-8: a pause of one alarm */
    @Test public void pauseHoldsRingsUntilTheDay() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "2026-12-17")), now));
        assertEquals(at(2026, 12, 17, 0, 0), item(v, "a").optLong("pause"));
        assertEquals(at(2026, 12, 17, 7, 0), first(item(v, "a")));
        assertEquals("two rings held back, 14 listed", 14, count(item(v, "a")));
        assertEquals("base keeps all 16", 16, item(v, "a").optJSONArray("base").length());
    }

    @Test public void pauseLongerThanTheListStillRings() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "2027-01-20")), now));
        assertEquals(at(2027, 1, 20, 7, 0), first(item(v, "a")));
        assertEquals(16, count(item(v, "a")));
    }

    @Test public void pauseTakenBackRingsAgain() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "2027-01-20")), now);
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "")), now));
        assertEquals(0, item(v, "a").optLong("pause"));
        assertEquals(at(2026, 12, 15, 7, 0), first(item(v, "a")));
        assertEquals("the list holds 16 rings again, not the 32 of both lists", 16, count(item(v, "a")));
    }

    @Test public void pauseOfOneTimeAlarmIsRefused() throws Exception {
        long now = at(2026, 12, 14, 20, 0), ring = at(2026, 12, 14, 21, 0);
        JSONObject o = new JSONObject().put("id", "o").put("kind", "alarm").put("on", 1).put("days", 0).put("at", ring)
                .put("skip", 0).put("snooze", 0).put("pause", 0).put("fires", arr(ring));
        assertFalse(change(view(o), "alarmSet", patch("o", new JSONObject().put("pauseTo", "2026-12-20")), now));
    }

    /* 9-12: all alarms off for a while */
    @Test public void offWithNoDateEndsAtMidnight() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject late = daily("late", "23:55", rings("23:55", at(2026, 12, 14, 0, 0), 16));
        JSONObject early = daily("early", "00:10", rings("00:10", at(2026, 12, 15, 0, 0), 16));
        JSONObject v = view(late, early);
        assertTrue(change(v, "alarmOff", alarmOff(true, null), now));
        assertEquals(at(2026, 12, 15, 0, 0), v.optLong("off"));
        assertEquals("tonight's 23:55 is left out", at(2026, 12, 15, 23, 55), first(item(v, "late")));
        assertEquals("the 00:10 after midnight is outside the window", at(2026, 12, 15, 0, 10), first(item(v, "early")));
    }

    @Test public void zeroHourRingRingsWhenTheWindowEnds() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("z", "00:00", rings("00:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, null), now));
        assertEquals(at(2026, 12, 15, 0, 0), first(item(v, "z")));
    }

    @Test public void allOffThenBackOn() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-17"), now));
        assertEquals(at(2026, 12, 17, 0, 0), v.optLong("off"));
        assertEquals(at(2026, 12, 17, 7, 0), first(item(v, "a")));
        assertTrue(change(v, "alarmOff", alarmOff(false, null), now));
        assertEquals(0, v.optLong("off"));
        assertEquals(at(2026, 12, 15, 7, 0), first(item(v, "a")));
    }

    @Test public void allOffKeepsOnePause() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "2026-12-20")), now);
        change(v, "alarmOff", alarmOff(true, "2026-12-18"), now);
        assertTrue(change(v, "alarmOff", alarmOff(false, null), now));
        assertEquals("turning all back on leaves the pause of one alarm", at(2026, 12, 20, 0, 0), item(v, "a").optLong("pause"));
        assertEquals(at(2026, 12, 20, 7, 0), first(item(v, "a")));
    }

    @Test public void timersAreNotLeftOut() throws Exception {
        long now = at(2026, 12, 14, 23, 50), timer = at(2026, 12, 15, 0, 20);
        JSONObject t = new JSONObject().put("id", "t").put("kind", "timer").put("on", 1).put("at", timer).put("fires", arr(timer));
        JSONObject v = view(t);
        change(v, "alarmOff", alarmOff(true, null), now);
        assertEquals(timer, first(item(v, "t")));
    }

    /* 13-14: the zone's midnight across both DST changes (New York) */
    @Test public void newYorkMidnightAfterFallBack() throws Exception {
        TimeZone.setDefault(TimeZone.getTimeZone("America/New_York"));   // 2026-11-01 08:00 EDT, DST ends that night
        long now = at(2026, 11, 1, 8, 0);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 11, 2, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-11-02"), now));
        assertEquals("0:00 of the 2nd is EST (05:00Z)", utc(2026, 11, 2, 5, 0), v.optLong("off"));
    }

    @Test public void newYorkMidnightAfterSpringForwardAndRingsStayOnTheClock() throws Exception {
        TimeZone.setDefault(TimeZone.getTimeZone("America/New_York"));   // 2027-03-13 07:00 EST
        long now = at(2027, 3, 13, 6, 0);   // 06:00 EST, so the 7:00 of the 13th is still ahead
        JSONObject v = view(daily("a", "07:00", at(2027, 3, 13, 7, 0), at(2027, 3, 14, 7, 0)));
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "2027-03-15")), now));
        assertEquals("0:00 of the 15th is EDT (04:00Z)", utc(2027, 3, 15, 4, 0), item(v, "a").optLong("pause"));
        assertEquals("the 7:00 after the pause is EDT (11:00Z), from the phone's own list", utc(2027, 3, 15, 11, 0), first(item(v, "a")));
    }

    /* 15: a ring that was already past, and the ring the user saw */
    @Test public void skipOfAnAlreadyRungRingChangesNothing() throws Exception {
        long now = at(2026, 12, 15, 7, 30);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertFalse(change(v, "alarmSet", patch("a", new JSONObject().put("skipNext", 1).put("skipAt", at(2026, 12, 15, 7, 0))), now));
    }

    /* 16: the phone can be offline; the change is kept and the list is still right after it */
    @Test public void offlineQuietChangeKeepsTheRingAfter() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-16"), now));
        assertEquals(at(2026, 12, 16, 7, 0), first(item(v, "a")));
    }
}
