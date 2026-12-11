package com.kiiwoom8.aimon;

import android.app.AlarmManager;
import android.content.Context;
import android.content.SharedPreferences;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.HashSet;
import java.util.Random;
import java.util.Set;

import static org.junit.Assert.*;

/* The alarm module on the emulator, with no network (Alarms.offline): a kept view with a fire 15 s ahead is scheduled with
   AlarmManager (the next alarm clock is ours: the manifest holds the exact-alarm permission, which a JVM test cannot see),
   the alarm rings through AlarmReceiver, AlarmRing and the foreground service, 끄기 ends it and the answer waits in the outbox
   for the network, the once-alarm is off in the kept view. Written after a review found setAlarmClock throwing for want of
   SCHEDULE_EXACT_ALARM, which only a device shows (HISTORY section 3 "Android: the alarm module"). */
@RunWith(AndroidJUnit4.class)
public class AlarmTest {
    private static final String DEVICE = "alarmtest";
    private Context ctx;
    private String email, key, device;

    private SharedPreferences identity() {
        return ctx.getSharedPreferences("identity", Context.MODE_PRIVATE);
    }

    @Before public void signIn() {
        ctx = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Tx.init(ctx);
        SharedPreferences id = identity();
        email = id.getString("email", "");
        key = id.getString("key", "");
        device = id.getString("device", "");
        id.edit().putString("email", "alarm@test.invalid").putString("key", "test").putString("device", DEVICE).apply();
        ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();   // the alarm module is on (a module not named is on)
        Alarms.offline = true;
    }

    @After public void restore() {
        try {
            if (AlarmRing.ringing()) {   // a test that failed while it rang must not leave the ring for the next one
                final String id = AlarmRing.id();
                final long at = AlarmRing.at();
                InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.answer(ctx, "stop", id, at, true));
            }
            Account.cache(ctx).edit().putString("modules", "{\"alarm\":0}").apply();
            Alarms.schedule(ctx);   // the module off cancels what the test set
        } finally {
            Alarms.offline = false;
            ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
            identity().edit().putString("email", email).putString("key", key).putString("device", device).apply();
        }
    }

    @Test public void theManifestAllowsAnExactAlarm() {
        AlarmManager am = ctx.getSystemService(AlarmManager.class);
        assertTrue("SCHEDULE_EXACT_ALARM / USE_EXACT_ALARM", android.os.Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms());
    }

    /** a hard alarm (`hard`) whose fire `live` has no answer, as the server's view shows it (its `fires` keep only the last hour) */
    private void storeHard(String id, int hard, long live) throws Exception {
        JSONObject item = new JSONObject().put("id", id).put("kind", "alarm").put("label", "hard").put("on", 1).put("t", "07:00")
                .put("days", 0).put("dev", "auto").put("rise", 0).put("snz", 5).put("autos", 0).put("hard", hard).put("live", live)
                .put("fires", new JSONArray());
        assertTrue(Alarms.store(ctx, new JSONObject().put("now", System.currentTimeMillis()).put("seq", 9).put("items", new JSONArray().put(item))));
    }

    private void waitRinging(long ms) throws Exception {
        long until = System.currentTimeMillis() + ms;
        while (!AlarmRing.ringing() && System.currentTimeMillis() < until) Thread.sleep(250);
        assertTrue("it rings", AlarmRing.ringing());
    }

    private void answer(final String act, final boolean mission) {
        final String id = AlarmRing.id();
        final long at = AlarmRing.at();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.answer(ctx, act, id, at, mission));
    }

    /* a hard 1 ring that is 90 minutes old (the old one-hour window would have dropped it) still starts, goes on with no end of its
       own, stays unanswered for the plan (so a ring the system killed starts again) and is ended by a stop that carries no mission */
    @Test public void aHardAlarmRingsHoursLateAndEndsOnlyByAnAnswer() throws Exception {
        storeHard("ahard0001", 1, System.currentTimeMillis() - 90 * 60000L);
        Alarms.schedule(ctx);
        waitRinging(30000);
        assertEquals("ahard0001", AlarmRing.id());
        assertEquals(1, AlarmRing.hard());
        Thread.sleep(4000);   // the watch reads the view offline: it fails and the ring goes on
        assertTrue("it rings on", AlarmRing.ringing());
        assertEquals("not answered, so still pending", 1, Alarms.pending(ctx, Alarms.cached(ctx), System.currentTimeMillis()).size());
        answer("stop", false);
        assertFalse(AlarmRing.ringing());
        JSONArray outbox = Alarms.outbox(ctx);
        assertEquals(1, outbox.length());
        assertEquals("stop", outbox.getJSONObject(0).getString("act"));
        assertFalse("no mission on a hard 1 stop", outbox.getJSONObject(0).has("mission"));
        assertEquals("answered: nothing pending", 0, Alarms.pending(ctx, Alarms.cached(ctx), System.currentTimeMillis()).size());
    }

    /* hard 2: a stop that comes by the notification or a stale button does not end it; the stop after the sums does, with mission 1 */
    @Test public void aHardTwoAlarmStopsOnlyAfterTheSums() throws Exception {
        storeHard("ahard0002", 2, System.currentTimeMillis() - 5000L);
        Alarms.schedule(ctx);
        waitRinging(30000);
        assertEquals(2, AlarmRing.hard());
        answer("stop", false);
        assertTrue("a stop without the sums leaves it ringing", AlarmRing.ringing());
        assertEquals(0, Alarms.outbox(ctx).length());
        answer("stop", true);
        assertFalse(AlarmRing.ringing());
        JSONArray outbox = Alarms.outbox(ctx);
        assertEquals(1, outbox.length());
        assertEquals(1, outbox.getJSONObject(0).getInt("mission"));
    }

    /* a hard fire over 24 hours old is not started: one local 놓친 알람 per (id, at), nothing for the server, and the list can offer 끄기 */
    @Test public void aHardFireOverADayOldIsOnlyMissedLocally() throws Exception {
        long live = System.currentTimeMillis() - 25 * 3600000L;
        storeHard("ahard0003", 1, live);
        Alarms.schedule(ctx);
        Alarms.schedule(ctx);   // a restart shows it no more
        Thread.sleep(2500);
        assertFalse("not started", AlarmRing.ringing());
        assertEquals("nothing sent", 0, Alarms.outbox(ctx).length());
        assertEquals("remembered once", 1, new JSONArray(Account.cache(ctx).getString("alarmsLate", "[]")).length());
        assertTrue(Alarms.cached(ctx).find("ahard0003").forgotten(System.currentTimeMillis()));
        Alarms.complete(ctx, "ahard0003", live, "stop");   // 끄기 in the list
        assertFalse("answered: no longer unanswered", Alarms.cached(ctx).find("ahard0003").forgotten(System.currentTimeMillis()));
    }

    /* the mission: four different numbers with the answer among them; a wrong one starts the three sums again */
    @Test public void theMissionSumsAreFairAndStartAgainOnAWrongNumber() {
        Set<Integer> shapes = new HashSet<>();
        for (int seed = 0; seed < 300; seed++) {
            AlarmMission.Sum s = AlarmMission.make(new Random(seed));
            Set<Integer> distinct = new HashSet<>();
            boolean has = false;
            for (int o : s.options) {
                assertTrue("never negative", o >= 0);
                distinct.add(o);
                if (o == s.answer) has = true;
            }
            assertEquals("four different numbers", 4, distinct.size());
            assertTrue("one of them is the answer", has);
            shapes.add(s.text.contains(" + ") ? 1 : s.text.contains(" - ") ? 2 : 3);
        }
        assertEquals("sums, differences and products all come", 3, shapes.size());
        AlarmMission m = new AlarmMission(new Random(5));
        assertFalse(m.pick(m.sum().answer));
        assertFalse(m.pick(m.sum().answer));
        assertEquals(2, m.solved());
        int wrong = m.sum().answer + 1;
        assertFalse(m.pick(wrong));
        assertEquals("a wrong number starts the three again", 0, m.solved());
        assertTrue(m.wrong());
        assertFalse(m.pick(m.sum().answer));
        assertFalse(m.pick(m.sum().answer));
        assertTrue("the third right one finishes", m.pick(m.sum().answer));
        assertTrue(m.done());
    }

    @Test public void anAlarmRingsAndStopIsKept() throws Exception {
        long fire = System.currentTimeMillis() + 15000;
        JSONObject item = new JSONObject().put("id", "atest0001").put("kind", "alarm").put("label", "test").put("on", 1).put("t", "00:00")
                .put("days", 0).put("dev", "auto").put("rise", 0).put("snz", 5).put("autos", 0).put("fires", new JSONArray().put(fire));
        JSONObject view = new JSONObject().put("now", System.currentTimeMillis()).put("seq", 7).put("items", new JSONArray().put(item));
        assertTrue(Alarms.store(ctx, view));
        Alarms.schedule(ctx);

        AlarmManager am = ctx.getSystemService(AlarmManager.class);
        AlarmManager.AlarmClockInfo next = am.getNextAlarmClock();
        assertNotNull("the next alarm clock is ours", next);
        assertTrue("at the fire time", Math.abs(fire - next.getTriggerTime()) <= 2000);   // (assertEquals with a delta would compare floats)
        assertEquals(ctx.getPackageName(), next.getShowIntent().getCreatorPackage());
        assertEquals("alarmSeq is the view that AlarmManager holds", 7, Alarms.scheduledSeq(ctx));

        long until = System.currentTimeMillis() + 45000;
        while (!AlarmRing.ringing() && System.currentTimeMillis() < until) Thread.sleep(250);
        assertTrue("it rings at the time", AlarmRing.ringing());
        assertEquals("atest0001", AlarmRing.id());

        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.answer(ctx, "stop", AlarmRing.id(), AlarmRing.at()));
        assertFalse("끄기 ends the ring", AlarmRing.ringing());
        JSONArray outbox = Alarms.outbox(ctx);
        assertEquals("the stop waits for the network", 1, outbox.length());
        assertEquals("stop", outbox.getJSONObject(0).getString("act"));
        assertEquals("atest0001", outbox.getJSONObject(0).getString("id"));
        Alarms.View kept = Alarms.cached(ctx);
        assertFalse("a stopped once-alarm is off in the kept view", kept.find("atest0001").on);
    }
}
