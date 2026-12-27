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

    @Test public void pauseLongerThanTheBaseListThenBackStillRings() throws Exception {
        // offline through a pause longer than the 16 kept rings, then 다시 켜기 after all of them have passed: rings must still come
        long now = at(2026, 12, 14, 23, 50), back = at(2027, 1, 5, 10, 0);
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "2027-01-20")), now);
        assertTrue(change(v, "alarmSet", patch("a", new JSONObject().put("pauseTo", "")), back));
        assertTrue("after a long pause the phone still has rings (not an empty list)", count(item(v, "a")) > 0);
        assertEquals(at(2027, 1, 6, 7, 0), first(item(v, "a")));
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

    /* 17-24: as server/Alarms.js: several rings left out, a skip through a pause, a change put on a newer view at the time it was pressed */
    static JSONObject skip(String id, long ring) throws Exception { return patch(id, new JSONObject().put("skipNext", 1).put("skipAt", ring)); }
    static JSONObject unskip(String id, long ring) throws Exception { return Alarms.unskipArg(id, ring); }
    static JSONObject pause(String id, String to) throws Exception { return patch(id, new JSONObject().put("pauseTo", to)); }
    static long d(int day) { return at(2026, 12, day, 7, 0); }
    static JSONObject daily7() throws Exception { return view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16))); }

    @Test public void twoRingsLeftOutAndEachBroughtBack() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = daily7();
        assertTrue(change(v, "alarmSet", skip("a", d(15)), now));
        assertTrue(change(v, "alarmSet", skip("a", d(16)), now));
        assertEquals(d(17), first(item(v, "a")));
        assertEquals(arr(d(15), d(16)).toString(), item(v, "a").optJSONArray("skips").toString());
        assertTrue(change(v, "alarmSet", unskip("a", d(16)), now));
        assertEquals(d(16), first(item(v, "a")));
        assertEquals(d(15), item(v, "a").optLong("skip"));
        assertTrue(change(v, "alarmSet", unskip("a", 0), now));
        assertEquals(d(15), first(item(v, "a")));
        assertEquals(16, count(item(v, "a")));
    }

    @Test public void aRingLeftOutStaysOutThroughAPause() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = daily7();
        change(v, "alarmSet", skip("a", d(15)), now);
        change(v, "alarmSet", pause("a", "2026-12-18"), now);
        assertEquals(d(18), first(item(v, "a")));
        change(v, "alarmSet", pause("a", ""), now);
        assertEquals(d(16), first(item(v, "a")));
        assertEquals(d(15), item(v, "a").optLong("skip"));
        change(v, "alarmOff", alarmOff(true, "2026-12-20"), now);
        change(v, "alarmOff", alarmOff(false, null), now);
        assertEquals("nor does 다시 켜기 of all alarms bring it back", d(16), first(item(v, "a")));
    }

    /* the view was read at 7:03, the button was pressed at 6:50: the 7:00 ring is out, a hard one is not live */
    @Test public void aChangeCountsFromItsPress() throws Exception {
        long press = at(2026, 12, 15, 6, 50);
        JSONObject[] args = {skip("a", d(15)), pause("a", "2026-12-16"), alarmOff(true, null)};
        for (JSONObject arg : args) {
            JSONObject v = daily7();
            item(v, "a").put("hard", 1).put("live", d(15));
            assertTrue(change(v, arg.has("patch") ? "alarmSet" : "alarmOff", arg, press));
            assertEquals(arg.toString(), d(16), first(item(v, "a")));
            assertEquals(arg.toString(), 0, item(v, "a").optLong("live"));
        }
    }

    @Test public void offWithNoDateNeverShortensALongerOne() throws Exception {
        long now = at(2026, 12, 15, 6, 0);
        JSONObject v = daily7();
        change(v, "alarmOff", alarmOff(true, "2026-12-20"), now);
        assertTrue(change(v, "alarmOff", Alarms.offArg(true), now));
        assertEquals(at(2026, 12, 20, 0, 0), v.optLong("off"));
        assertTrue(change(v, "alarmOff", Alarms.offArg("2026-12-17"), now));
        assertEquals("a named day does", at(2026, 12, 17, 0, 0), v.optLong("off"));
    }

    /* a long pause shortened offline to a day after the kept rings end: the days between are not silent (시영 #80) */
    @Test public void aLongPauseMadeShorterHasNoSilentDays() throws Exception {
        JSONObject v = daily7();
        change(v, "alarmSet", pause("a", "2027-02-10"), at(2026, 12, 14, 23, 50));
        assertEquals(at(2027, 2, 10, 7, 0), first(item(v, "a")));
        assertTrue(change(v, "alarmSet", pause("a", "2027-01-05"), at(2026, 12, 20, 12, 0)));
        assertEquals(at(2027, 1, 5, 7, 0), first(item(v, "a")));
        assertEquals(at(2027, 1, 6, 7, 0), item(v, "a").optJSONArray("fires").optLong(1));
    }

    /* the alarms keep the account's clock on a trip */
    @Test public void ringsAfterAWindowKeepTheAccountsZone() throws Exception {
        JSONObject v = daily7().put("tz", "Asia/Seoul");
        long want = at(2027, 1, 21, 7, 0);
        TimeZone.setDefault(TimeZone.getTimeZone("America/New_York"));
        change(v, "alarmSet", pause("a", "2027-01-20"), at(2026, 12, 14, 9, 0));   // New York's 0:00 = Seoul's 14:00
        assertEquals(want, first(item(v, "a")));
    }

    /* a waiting 다시 알림 is silent with the alarms and comes back with them */
    @Test public void theWaitingSnoozeComesBackWithTheAlarms() throws Exception {
        long now = at(2026, 12, 15, 7, 1), again = at(2026, 12, 15, 7, 6);
        JSONObject v = view(daily("a", "07:00", again, d(16), d(17)));
        item(v, "a").put("snooze", again);
        change(v, "alarmOff", alarmOff(true, null), now);
        assertEquals(d(16), first(item(v, "a")));
        change(v, "alarmOff", alarmOff(false, null), now);
        assertEquals(arr(again, d(16), d(17)).toString(), item(v, "a").optJSONArray("fires").toString());
    }

    /* 시영 #105: turned off, all off, brought back, all back on: it rings (a one-time alarm has no days to work a ring out from) */
    @Test public void aOneTimeAlarmBroughtBackWhileAllAreOff() throws Exception {
        long now = at(2026, 12, 14, 20, 0), ring = at(2026, 12, 14, 21, 0);
        JSONObject v = view(new JSONObject().put("id", "o").put("kind", "alarm").put("on", 1).put("t", "21:00").put("days", 0).put("at", ring).put("fires", arr(ring)));
        assertTrue(change(v, "alarmSet", skip("o", ring), now));
        assertTrue(change(v, "alarmOff", alarmOff(true, null), now));
        assertTrue(change(v, "alarmSet", unskip("o", ring), now));
        assertEquals("silent while all are off", 0, count(item(v, "o")));
        assertTrue(change(v, "alarmOff", alarmOff(false, null), now));
        assertEquals(arr(ring).toString(), item(v, "o").optJSONArray("fires").toString());
    }

    /* the switch works offline too; a one-time alarm comes back only for the time it had */
    @Test public void theSwitchAndAOneTimeAlarm() throws Exception {
        long now = at(2026, 12, 14, 20, 0), ring = at(2026, 12, 14, 21, 0);
        JSONObject o = new JSONObject().put("id", "o").put("kind", "alarm").put("on", 1).put("t", "21:00").put("days", 0).put("at", ring).put("fires", arr(ring));
        JSONObject v = view(o, daily("a", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        change(v, "alarmSet", skip("o", ring), now);
        assertTrue(change(v, "alarmSet", unskip("o", ring), now));
        assertEquals(ring, first(item(v, "o")));
        change(v, "alarmSet", skip("o", ring), now);
        assertFalse("its time went by", change(v, "alarmSet", unskip("o", ring), ring + MIN));
        assertTrue(change(v, "alarmSet", Alarms.onArg("o", true), ring + MIN));
        assertEquals("the switch sets the next one", ring + DAY, first(item(v, "o")));
        assertTrue(change(v, "alarmSet", Alarms.onArg("a", false), now));
        assertEquals(0, count(item(v, "a")));
        assertTrue(change(v, "alarmSet", Alarms.onArg("a", true), now));
        assertEquals(d(15), first(item(v, "a")));
        assertEquals(16, count(item(v, "a")));
    }

    /* 25-27 (Minami #165, 시영 #152): the button shows the ring it names; a press after that ring is stale and tomorrow's ring stays */
    @Test public void skipPressedAfterItsRingIsStaleAndTomorrowStays() throws Exception {
        long drawn = at(2026, 12, 15, 6, 59), press = at(2026, 12, 15, 7, 0) + 5 * 1000L, ring = at(2026, 12, 15, 7, 0);
        JSONObject v = view(daily("a", "07:00", rings("07:00", ring, 16)));
        assertFalse("a press 5 s after the ring leaves the ring out: stale", change(v, "alarmSet", skip("a", ring), press));
        assertEquals("the view is untouched", ring, first(item(v, "a")));
        assertEquals(16, count(item(v, "a")));
        assertEquals("tomorrow's ring is still on the list", d(16), item(v, "a").optJSONArray("fires").optLong(1));
        assertEquals(0, item(v, "a").optLong("skip"));
        assertTrue("drawn before the ring, pressed before it: it leaves out only that ring", change(v, "alarmSet", skip("a", ring), drawn));
        assertEquals(d(16), first(item(v, "a")));
        assertEquals(ring, item(v, "a").optLong("skip"));
    }

    /* the same stale press on a row whose ring is already past for another alarm: the other alarm's rings do not move */
    @Test public void stalePressLeavesTheOtherAlarmAlone() throws Exception {
        long press = at(2026, 12, 15, 7, 0) + 5 * 1000L;
        JSONObject v = view(daily("a", "07:00", rings("07:00", at(2026, 12, 15, 7, 0), 16)),
                daily("b", "08:00", rings("08:00", at(2026, 12, 15, 8, 0), 16)));
        assertFalse(change(v, "alarmSet", skip("a", at(2026, 12, 15, 7, 0)), press));
        assertEquals(at(2026, 12, 15, 8, 0), first(item(v, "b")));
        assertEquals(16, count(item(v, "b")));
        assertEquals(0, item(v, "b").optLong("skip"));
    }

    /* 28: a new alarm saved while all alarms are off is left out with the rest (the server does this on save; here the
       same all-off call is applied again over the list that has the new alarm) */
    @Test public void newAlarmWhileAllOffRingsAfterTheOff() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = daily7();
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-20"), now));
        v.optJSONArray("items").put(daily("n", "08:00", rings("08:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-20"), now));
        assertEquals("the new alarm waits for the off to end", at(2026, 12, 20, 8, 0), first(item(v, "n")));
        assertEquals(at(2026, 12, 20, 7, 0), first(item(v, "a")));
    }

    /* 28 (cont.): all alarms back on (다시 켜기) lets the new alarm ring from its next ring */
    @Test public void newAlarmAfterAllOffComesBackWithTheRest() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        JSONObject v = daily7();
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-20"), now));
        v.optJSONArray("items").put(daily("n", "08:00", rings("08:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(false, null), now));
        assertEquals(at(2026, 12, 15, 8, 0), first(item(v, "n")));
        assertEquals(d(15), first(item(v, "a")));
    }

    /* 잠결 끄기 방지 (`guard`): 오늘 끄기 never silences a protected ring that is 8 hours away or less at the press */
    static JSONObject guarded(String id, String t, long... fires) throws Exception { return daily(id, t, fires).put("hard", 2).put("guard", 1); }

    @Test public void allOffLeavesAGuardRingWithinEightHours() throws Exception {
        long now = at(2026, 12, 14, 23, 0), d15 = at(2026, 12, 15, 0, 0);   // 07:00 is exactly 8 h ahead: still protected
        JSONObject v = view(guarded("g", "07:00", rings("07:00", d15, 16)), daily("p", "07:00", rings("07:00", d15, 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-17"), now));
        assertEquals("the protected ring stays", at(2026, 12, 15, 7, 0), first(item(v, "g")));
        assertEquals("the next one is far enough to be left out", at(2026, 12, 17, 7, 0), item(v, "g").optJSONArray("fires").optLong(1));
        assertEquals("an unprotected alarm is silenced", at(2026, 12, 17, 7, 0), first(item(v, "p")));
    }

    @Test public void allOffSilencesAGuardRingMoreThanEightHoursAway() throws Exception {
        JSONObject v = view(guarded("g", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-17"), at(2026, 12, 14, 20, 0)));
        assertEquals(at(2026, 12, 17, 7, 0), first(item(v, "g")));
    }

    /* an off made longer from bed does not reach a ring 8 h away or less at that second press */
    @Test public void extendingAllOffDoesNotReachANearGuardRing() throws Exception {
        JSONObject v = view(guarded("g", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-16"), at(2026, 12, 14, 12, 0)));
        assertEquals(at(2026, 12, 16, 7, 0), first(item(v, "g")));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-17"), at(2026, 12, 15, 23, 30)));   // the first window still runs
        assertEquals("7.5 h away at the second press", at(2026, 12, 16, 7, 0), first(item(v, "g")));
    }

    /* a new press after the first window ended judges by its own time */
    @Test public void aNewAllOffDoesNotReachANearGuardRing() throws Exception {
        JSONObject v = view(guarded("g", "07:00", rings("07:00", at(2026, 12, 15, 0, 0), 16)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-15"), at(2026, 12, 14, 12, 0)));
        assertTrue(change(v, "alarmOff", alarmOff(true, "2026-12-17"), at(2026, 12, 15, 5, 0)));
        assertEquals("two hours away at the second press", at(2026, 12, 15, 7, 0), first(item(v, "g")));
        assertEquals(at(2026, 12, 17, 7, 0), item(v, "g").optJSONArray("fires").optLong(1));
    }

    /* the lock: inside 8 h a protected alarm is switched off only after the sums (`mission` 1 in the request) */
    @Test public void aLockedGuardAlarmNeedsTheSumsToSwitchOff() throws Exception {
        long now = at(2026, 12, 15, 5, 0), ring = at(2026, 12, 15, 7, 0);
        JSONObject v = view(guarded("g", "07:00", rings("07:00", ring, 16)));
        assertFalse(change(v, "alarmSet", Alarms.onArg("g", false), now));
        assertEquals(ring, first(item(v, "g")));
        assertTrue(change(v, "alarmSet", Alarms.onArg("g", false).put("mission", 1), now));
        assertEquals(0, count(item(v, "g")));
    }

    @Test public void aLockedGuardAlarmNeedsTheSumsToSkipOrPause() throws Exception {
        long now = at(2026, 12, 15, 5, 0), ring = at(2026, 12, 15, 7, 0);
        JSONObject v = view(guarded("g", "07:00", rings("07:00", ring, 16)));
        assertFalse(change(v, "alarmSet", skip("g", ring), now));
        assertFalse(change(v, "alarmSet", pause("g", "2026-12-17"), now));
        assertEquals(ring, first(item(v, "g")));
        assertTrue(change(v, "alarmSet", skip("g", ring).put("mission", 1), now));
        assertEquals(at(2026, 12, 16, 7, 0), first(item(v, "g")));
        assertTrue("turning the ring back on is free", change(v, "alarmSet", unskip("g", ring), now));
        assertEquals(ring, first(item(v, "g")));
        assertTrue(change(v, "alarmSet", pause("g", "2026-12-17").put("mission", 1), now));
        assertEquals(at(2026, 12, 17, 7, 0), first(item(v, "g")));
    }

    /* the phone list's words (rows 2, 10, 26), the same helpers the list draws with: the test reads the row in the language in use */
    static String row(String id, Object... a) { return Tx.in(Tx.lang(), id).isEmpty() ? id : (a.length == 0 ? Tx.in(Tx.lang(), id) : String.format(java.util.Locale.ROOT, Tx.in(Tx.lang(), id), a)); }
    static String[] weekdays() { return row("AQ_WEEKDAYS").split(","); }
    static String[] dayNames() { return row("CK_DAYS").split(","); }
    static int dowIndex(long ms) { Calendar c = Calendar.getInstance(); c.setTimeInMillis(ms); return (c.get(Calendar.DAY_OF_WEEK) + 5) % 7; }

    /* row 2: the button names the day of the ring it turns off (오늘만 / 내일만 / 수요일만 끄기; a week or more: the date) */
    @Test public void dayButtonNamesTheRing() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        assertEquals(row("AQ_JUST_TOMORROW"), ClockAlarms.justLabel(at(2026, 12, 15, 7, 0), 0, now));
        assertEquals(row("AQ_JUST_TODAY"), ClockAlarms.justLabel(at(2026, 12, 14, 23, 59), 0, now));
        long wed = at(2026, 12, 17, 7, 0);
        assertEquals("a day within the week names the weekday", row("AQ_JUST_DAY", weekdays()[dowIndex(wed)]), ClockAlarms.justLabel(wed, 0, now));
        long far = at(2026, 12, 22, 7, 0);
        assertEquals("a week or more names the date", row("AQ_JUST_DAY", ClockAlarms.dayText(far, 0, now)), ClockAlarms.justLabel(far, 0, now));
    }

    /* row 26: the day presets read as their names, others as the picked days in order */
    @Test public void presetsNameTheDays() throws Exception {
        assertEquals(row("CK_EVERY_DAY"), ClockAlarms.daysText(127));
        assertEquals(row("CK_WEEKDAYS"), ClockAlarms.daysText(31));
        assertEquals(row("CK_WEEKENDS"), ClockAlarms.daysText(96));
        assertEquals(dayNames()[0] + " " + dayNames()[2], ClockAlarms.daysText(1 | 4));
        assertEquals("", ClockAlarms.daysText(0));
    }

    /* row 10: the time left in the headline counts past the rings left out, and is absent when it will not ring */
    @Test public void headlineTimeLeftSkipsTheRingLeftOut() throws Exception {
        long now = at(2026, 12, 14, 23, 50);
        Alarms.Item it = new Alarms.Item();
        it.id = "a"; it.on = true; it.days = 127; it.t = "07:00";
        it.fires = rings("07:00", at(2026, 12, 15, 0, 0), 3);
        it.skips = new long[] {at(2026, 12, 15, 7, 0)};
        it.skip = at(2026, 12, 15, 7, 0);
        // with a day in it the minutes are left out: "1 d 7 h"
        String left = row("CK_DAY_N", 1) + " " + row("CK_HOUR", 7);
        assertEquals(row("CK_RINGS_IN", left), ClockAlarms.ringsIn(it, 0, now));
        it.on = false;
        assertNull("off: no time left", ClockAlarms.ringsIn(it, 0, now));
    }

    /* A server time is the true instant: a phone whose clock is behind or ahead of the server's dates it the same. Read
       through the clock difference, 0:00 was the day before (and 되돌리기 of a pause rang a day early), 7:00 was 6:59. */
    @Test public void aServerTimeIsDatedAsItIsWhateverThePhonesClockSays() throws Exception {
        long day = at(2026, 12, 14, 0, 0), noon = at(2026, 12, 13, 12, 0);   // the server's: 0:00, and noon the day before
        assertEquals(day, Alarms.dayStart("2026-12-14"));
        for (long offset : new long[] {0, 80, 2000, -2000}) {
            long local = noon - offset;
            String say = "offset " + offset;
            assertEquals(say, day, Alarms.nextMidnight(local, offset));
            assertEquals(say, Tx.t("AQ_JUST_TOMORROW"), Alarms.skipLabel(day, offset, local));
            assertEquals(say, Tx.t("CK_TOMORROW"), ClockAlarms.dayText(day, offset, local));
            assertEquals(say, Tx.t("AQ_JUST_TOMORROW"), ClockAlarms.justLabel(day, offset, local));
            Alarms.View v = Alarms.parse(view(daily("a", "07:00")), offset);
            assertFalse(say + ": 0:00 tonight is not today", Alarms.offAllowed(v, day, local));
            assertEquals(say + ": counted on the phone, 7:00 sharp", at(2026, 12, 14, 7, 0), Alarms.nextRing(v.items.get(0), offset, local));
            assertEquals(say, at(2026, 12, 14, 7, 0), Alarms.regular("07:00", 127, day, 1, TimeZone.getDefault())[0]);
        }
    }
}
