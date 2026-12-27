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

    /* ------------------------------------------------------------ 잠결 끄기 방지 (`guard`) */

    private JSONObject guardItem(String id, long live) throws Exception {
        return new JSONObject().put("id", id).put("kind", "alarm").put("label", "work").put("on", 1).put("t", "07:00").put("days", 0).put("dev", "auto")
                .put("rise", 0).put("snz", 5).put("autos", 0).put("hard", 2).put("guard", 1).put("live", live).put("fires", new JSONArray());
    }

    /* a protected ring takes no 다시 알림 and no bare stop; the stop after the sums leaves an awake check about 7 minutes on */
    @Test public void aGuardRingTakesNoSnoozeAndItsStopLeavesAnAwakeCheck() throws Exception {
        storeView(20, guardItem("aguard001", System.currentTimeMillis() - 5000L));
        Alarms.schedule(ctx);
        waitRinging(30000);
        assertTrue(AlarmRing.guard());
        answer("snooze", false);
        answer("stop", false);
        assertTrue("neither ends it", AlarmRing.ringing());
        assertEquals(0, Alarms.outbox(ctx).length());
        long before = System.currentTimeMillis();
        answer("stop", true);
        assertFalse(AlarmRing.ringing());
        Alarms.Item it = Alarms.cached(ctx).find("aguard001");
        assertEquals("one check waits", 1, it.chk);
        assertTrue("still on", it.on);
        assertTrue("about 7 minutes on", Math.abs(it.snooze - before - Alarms.CHECK_MS) < 30000L);
        assertNull("asked only in the last 2 minutes", Alarms.checkNow(ctx));
        assertFalse("too early to answer", Alarms.awake(ctx, "aguard001", it.snooze));
    }

    /* 비상 해제 ends the ring without the sums and says so (mission 2) */
    @Test public void theEmergencyReleaseStopsAGuardRing() throws Exception {
        storeView(21, guardItem("aguard002", System.currentTimeMillis() - 5000L));
        Alarms.schedule(ctx);
        waitRinging(30000);
        final String id = AlarmRing.id();
        final long at = AlarmRing.at();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.answer(ctx, "stop", id, at, 2, 0));
        assertFalse(AlarmRing.ringing());
        assertEquals(2, Alarms.outbox(ctx).getJSONObject(0).getInt("mission"));
        assertEquals("the check still follows", 1, Alarms.cached(ctx).find("aguard002").chk);
    }

    /* 깼어요 inside its two minutes ends a one-time alarm */
    @Test public void awakeAnswersTheOpenCheck() throws Exception {
        long ring = System.currentTimeMillis() + 90000L;
        storeView(22, guardItem("aguard003", 0).put("chk", 1).put("snooze", ring).put("fires", new JSONArray().put(ring)));
        Alarms.Fire check = Alarms.checkNow(ctx);
        assertNotNull(check);
        assertEquals(ring, check.at);
        assertTrue(Alarms.awake(ctx, "aguard003", ring));
        assertEquals("awake", Alarms.outbox(ctx).getJSONObject(0).getString("act"));
        Alarms.Item it = Alarms.cached(ctx).find("aguard003");
        assertEquals(0, it.chk);
        assertFalse(it.on);
        assertNull(Alarms.checkNow(ctx));
    }

    /* the third check's ring is the last: its stop leaves nothing, also when that stop is replayed from the outbox */
    @Test public void theStopOfTheThirdCheckEndsItAlsoWhenReplayed() throws Exception {
        long ring = System.currentTimeMillis() - 5000L;
        storeView(24, guardItem("aguard004", ring).put("chk", 3).put("snooze", ring).put("fires", new JSONArray().put(ring)));
        for (int press = 0; press < 2; press++) {
            Alarms.complete(ctx, "aguard004", ring, "stop", 1, 0);
            Alarms.Item it = Alarms.cached(ctx).find("aguard004");
            assertEquals("no check waits", 0, it.chk);
            assertEquals(0, it.snooze);
            assertFalse(it.on);
        }
    }

    /* an answer the server did not take leaves the fire unanswered, so it rings again; a refused `missed` is not told twice */
    @Test public void aRefusedStopRingsAgain() throws Exception {
        long ring = System.currentTimeMillis() - 5000L;
        storeView(25, guardItem("aguard005", ring));
        Alarms.complete(ctx, "aguard005", ring, "stop", 1, 0);
        Account.cache(ctx).edit().remove("alarmsOutbox").commit();   // as flush(): the entry is out before the server's view is stored
        storeView(26, guardItem("aguard005", ring));   // the server's view: the ring is still live
        assertEquals("answered here: nothing pending", 0, Alarms.pending(ctx, Alarms.cached(ctx), System.currentTimeMillis()).size());
        JSONObject entry = new JSONObject().put("id", "aguard005").put("at", ring);
        JSONObject no = new JSONObject().put("stored", false).put("reason", "mission");
        Alarms.refused(ctx, entry.put("act", "missed"), new JSONObject().put("stored", false).put("reason", "stale"));
        assertEquals(0, Alarms.pending(ctx, Alarms.cached(ctx), System.currentTimeMillis()).size());
        Alarms.refused(ctx, entry.put("act", "stop"), no);
        assertEquals("rings again", 1, Alarms.pending(ctx, Alarms.cached(ctx), System.currentTimeMillis()).size());
        assertEquals("the ring itself", ring, Alarms.pending(ctx, Alarms.cached(ctx), System.currentTimeMillis()).get(0).at);
    }

    /* what the updater asks before it installs: never just before a ring or while an awake check waits */
    @Test public void anUpdateWaitsForANearRingAndAnOpenCheck() throws Exception {
        long now = System.currentTimeMillis(), min = 60000L;
        storeView(27, guardItem("abusy0001", 0).put("fires", new JSONArray().put(now + 600 * min)));
        assertFalse("10 h away", Alarms.busy(ctx));
        storeView(28, guardItem("abusy0001", 0).put("fires", new JSONArray().put(now + 20 * min)));
        assertTrue("20 minutes away", Alarms.busy(ctx));
        storeView(29, guardItem("abusy0001", 0).put("chk", 1).put("snooze", now + 6 * min).put("fires", new JSONArray().put(now + 6 * min)));
        assertTrue("an awake check waits", Alarms.busy(ctx));
    }

    /* stop, 깼어요, then the first ring's stop replayed: no check comes back */
    @Test public void aReplayedFirstStopAfterAwakeStartsNoCheck() throws Exception {
        long ring = System.currentTimeMillis() - 5000L, soon = System.currentTimeMillis() + 90000L;
        storeView(30, guardItem("aguard006", ring));
        Alarms.complete(ctx, "aguard006", ring, "stop", 1, 0);
        // the check is asked 5 minutes from now: move it here, keeping what the stop wrote
        JSONObject v = new JSONObject(Account.cache(ctx).getString("alarmsView", ""));
        v.getJSONArray("items").getJSONObject(0).put("snooze", soon).put("fires", new JSONArray().put(soon));
        Account.cache(ctx).edit().putString("alarmsView", v.toString()).apply();
        assertTrue(Alarms.awake(ctx, "aguard006", soon));
        Alarms.complete(ctx, "aguard006", ring, "stop", 1, 0);
        Alarms.Item it = Alarms.cached(ctx).find("aguard006");
        assertEquals("no check waits", 0, it.chk);
        assertEquals(0, it.snooze);
        assertFalse(it.on);
    }

    /* the lock starts 8 hours before the ring; an alarm without the option is never locked */
    @Test public void aGuardAlarmIsLockedWithinEightHours() throws Exception {
        long now = System.currentTimeMillis(), hour = 3600000L;
        storeView(23, guardItem("anear0001", 0).put("fires", new JSONArray().put(now + 7 * hour)),
                guardItem("afar00001", 0).put("fires", new JSONArray().put(now + 9 * hour)),
                guardItem("aplain001", 0).put("guard", 0).put("fires", new JSONArray().put(now + hour)));
        Alarms.View v = Alarms.cached(ctx);
        assertTrue(Alarms.guardLocked(v.find("anear0001"), now));
        assertFalse(Alarms.guardLocked(v.find("afar00001"), now));
        assertFalse(Alarms.guardLocked(v.find("aplain001"), now));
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

    private JSONObject plain(String id, int pre, long... fires) throws Exception {
        JSONArray f = new JSONArray();
        for (long x : fires) f.put(x);
        return new JSONObject().put("id", id).put("kind", "alarm").put("label", "up").put("on", 1).put("t", "07:00").put("days", 0).put("dev", "auto")
                .put("rise", 0).put("snz", 5).put("autos", 0).put("pre", pre).put("fires", f);
    }

    private void storeView(int seq, JSONObject... items) throws Exception {
        JSONArray a = new JSONArray();
        for (JSONObject o : items) a.put(o);
        assertTrue(Alarms.store(ctx, new JSONObject().put("now", System.currentTimeMillis()).put("seq", seq).put("items", a)));
    }

    /* the upcoming notice: planned for the alarm whose notice time (pre minutes before the ring) comes first, also when that time is past
       (it stays pending until the ring is 30 s away); never for a timer, a PC-only alarm, an alarm with pre 0, or a 다시 알림 time; shown once
       per fire, also when the wake comes late; one notification per alarm */
    @Test public void theUpcomingNoticeIsPlannedForTheNextAlarmAndShownOnce() throws Exception {
        long now = System.currentTimeMillis(), min = 60000L;
        JSONObject timer = plain("atimer001", 30, now + 40 * min).put("kind", "timer");
        JSONObject pc = plain("apc000001", 30, now + 35 * min).put("dev", "pc");
        JSONObject off = plain("aoff00001", 0, now + 36 * min);
        JSONObject begun = plain("abegun001", 30, now + 10 * min);   // its notice time is already past: it is still pending (planned first, a second ahead)
        JSONObject gone = plain("agone0001", 30, now + 20 * 1000L);   // its ring is under 30 s away: too late for a notice
        JSONObject snoozed = plain("asnooze01", 30, now + 38 * min, now + 90 * min).put("snooze", now + 38 * min);
        JSONObject far = plain("afar00001", 15, now + 120 * min);
        storeView(10, timer, pc, off, begun, gone, far);
        Alarms.View v = Alarms.cached(ctx);
        Alarms.Fire next = Alarms.upcoming(ctx, v, now);
        assertNotNull(next);
        assertEquals("a notice time already past stays pending until the ring", "abegun001", next.item.id);
        storeView(10, timer, pc, off, snoozed, far);
        next = Alarms.upcoming(ctx, Alarms.cached(ctx), now);
        assertNotNull(next);
        assertEquals("the snooze time is passed over: the next regular ring is the notice's", "asnooze01", next.item.id);
        assertEquals(now + 90 * min, next.at);
        Alarms.schedule(ctx);   // sets the wake for it (exact when Android allows it)

        storeView(11, plain("aone00001", 30, now + 20 * min));   // its notice time was 10 minutes ago: a schedule between that time and the wake must not lose it
        Alarms.Fire late = Alarms.upcoming(ctx, Alarms.cached(ctx), now);
        assertNotNull("still planned: the time is behind", late);
        assertEquals("aone00001", late.item.id);
        Alarms.showUpcoming(ctx, "aone00001", now + 20 * min);
        JSONArray noticed = new JSONArray(Account.cache(ctx).getString("alarmsNoticed", "[]"));
        assertEquals("shown once", 1, noticed.length());
        Alarms.showUpcoming(ctx, "aone00001", now + 20 * min);
        assertEquals("not again", 1, new JSONArray(Account.cache(ctx).getString("alarmsNoticed", "[]")).length());
        android.app.NotificationManager nm = ctx.getSystemService(android.app.NotificationManager.class);
        if (nm.areNotificationsEnabled()) {
            boolean there = false;
            for (android.service.notification.StatusBarNotification n : nm.getActiveNotifications()) if (n.getId() == 7450 && "aone00001".equals(n.getTag())) there = true;
            assertTrue("the notice is on the screen", there);
        }

        storeView(12, plain("anotyet01", 30, now + 90 * min));   // before its time a wake shows nothing
        Alarms.showUpcoming(ctx, "anotyet01", now + 90 * min);
        // anotyet01 is not noticed before its time (aone00001's record goes with the view that dropped it: dropStaleNotice)
        JSONArray after = new JSONArray(Account.cache(ctx).getString("alarmsNoticed", "[]"));
        for (int i = 0; i < after.length(); i++) assertFalse(after.optString(i), after.optString(i).startsWith("anotyet01"));
    }

    /* the system posts and takes down notices after the call returns: wait up to 5 s for the count to arrive */
    private static int alarmNotices(android.app.NotificationManager nm, int want) throws InterruptedException {
        for (int tries = 0; ; tries++) {
            int n = 0;
            for (android.service.notification.StatusBarNotification s : nm.getActiveNotifications()) if (s.getId() == 7450) n++;
            if (n == want || tries == 100) return n;
            Thread.sleep(50);
        }
    }

    /* alarms ten minutes apart each keep a notice (the alarm's id is the tag); the first one's ring takes down only its own */
    @Test public void eachAlarmKeepsItsOwnNotice() throws Exception {
        long now = System.currentTimeMillis(), min = 60000L;
        storeView(20, plain("aseven000", 30, now + 20 * min), plain("aseven005", 30, now + 25 * min), plain("aseven010", 30, now + 30 * min));
        Alarms.showUpcoming(ctx, "aseven000", now + 20 * min);
        Alarms.showUpcoming(ctx, "aseven005", now + 25 * min);
        Alarms.showUpcoming(ctx, "aseven010", now + 30 * min);
        android.app.NotificationManager nm = ctx.getSystemService(android.app.NotificationManager.class);
        if (nm.areNotificationsEnabled()) {
            assertEquals("three notices, one per alarm", 3, alarmNotices(nm, 3));
            Alarms.noticeDone(ctx, "aseven000");
            assertEquals("the first ring took down only its own", 2, alarmNotices(nm, 2));
        }
        Alarms.noticeDone(ctx);
    }

    @Test public void upcomingNoticeFollowsEditsAndDisabling() throws Exception {
        long now = System.currentTimeMillis(), at = now + 20 * 60000L;
        String id = "aedit0001";
        storeView(30, plain(id, 30, at));
        Alarms.showUpcoming(ctx, id, at);
        assertEquals(1, Alarms.shownUpcoming(ctx).size());
        storeView(31, plain(id, 30, at).put("label", "changed"));
        Alarms.schedule(ctx);
        assertEquals("changed", Alarms.shownUpcoming(ctx).get(0).item.label);
        storeView(32, plain(id, 15, at));
        Alarms.schedule(ctx);
        assertTrue("moving the notice window later removes the card", Alarms.shownUpcoming(ctx).isEmpty());
        assertNotNull("the new notice time remains scheduled", Alarms.upcoming(ctx, Alarms.cached(ctx), now));
        storeView(33, plain(id, 30, at));
        Alarms.showUpcoming(ctx, id, at);
        assertEquals(1, Alarms.shownUpcoming(ctx).size());
        storeView(34, plain(id, 0, at));
        Alarms.schedule(ctx);
        assertTrue("pre=0 removes the card", Alarms.shownUpcoming(ctx).isEmpty());
        storeView(35, plain(id, 30, at));
        assertNotNull("turning reminders back on allows a new notice", Alarms.upcoming(ctx, Alarms.cached(ctx), now));
        Alarms.showUpcoming(ctx, id, at);
        Account.cache(ctx).edit().putString("modules", "{\"alarm\":0}").apply();
        Alarms.schedule(ctx);
        assertTrue("module off clears the card", Alarms.shownUpcoming(ctx).isEmpty());
        Account.cache(ctx).edit().putString("modules", "{\"alarm\":1}").apply();
        assertNotNull("module on reschedules a future notice", Alarms.upcoming(ctx, Alarms.cached(ctx), now));
        Alarms.showUpcoming(ctx, id, at);
        Alarms.noticeDone(ctx, id);
        assertTrue("the ring removes its card", Alarms.shownUpcoming(ctx).isEmpty());
    }

    @Test public void selectedToneMetadataSurvivesViewsAndCopies() throws Exception {
        String hash = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        JSONObject tone = new JSONObject().put("k", hash).put("n", "wake.wav").put("s", 200).put("e", 800);
        long now = System.currentTimeMillis();
        storeView(40, plain("atone0001", 30, now + 20 * 60000L).put("tone", tone));
        Alarms.Item item = Alarms.cached(ctx).find("atone0001");
        assertNotNull(item.tone);
        assertEquals(hash, item.copy().tone.key);
        assertEquals(200, item.tone.start);
        assertEquals(800, item.tone.end);
        Alarms.applyLocal(item, new JSONObject().put("tone", JSONObject.NULL), 0);
        assertNull(item.tone);
        assertNull("segments over three minutes are rejected", Alarms.TonePart.parse(tone.put("e", 180201)));
    }

    @Test public void toneTrimClampsBeforeTimeMultiplication() {
        assertEquals(0, AlarmToneDecode.frameAt(1000, 2000, 480, 96000));
        assertEquals(480, AlarmToneDecode.frameAt(Long.MAX_VALUE, 0, 480, 96000));
        assertEquals(480, AlarmToneDecode.frameAt(Long.MAX_VALUE, Long.MIN_VALUE, 480, 96000));
        assertEquals(240, AlarmToneDecode.frameAt(2500, 0, 480, 96000));
    }

    @Test public void toneLoopWrapsOnWholeFramesAndStaysSeamless() {
        byte[] data = new byte[12];   // three stereo frames
        for (int i = 0; i < data.length; i++) data[i] = (byte) i;
        byte[] out = new byte[28];    // seven frames: wraps twice
        int next = AlarmToneLoop.fill(data, 4, out, out.length);
        for (int i = 0; i < out.length; i++) assertEquals("byte " + i, data[(4 + i) % 12], out[i]);
        assertEquals((4 + 28) % 12, next);
        assertEquals(0, AlarmToneLoop.fill(data, 8, new byte[4], 4));   // ends exactly on the seam: the next write starts at 0
    }

    @Test public void toneLoopBufferIsSmallAndWholeFrames() {
        assertEquals(35280, AlarmToneLoop.bufferBytes(8000, 35280, 4));
        assertEquals(40000, AlarmToneLoop.bufferBytes(40000, 35280, 4));
        assertEquals(1 << 20, AlarmToneLoop.bufferBytes(Integer.MAX_VALUE, 35280, 4));
        assertEquals(35280, AlarmToneLoop.bufferBytes(-1, 35283, 4));
        assertEquals(2, AlarmToneLoop.bufferBytes(0, 0, 2));
    }

    @Test public void selectedWavSegmentDecodes() throws Exception {
        int rate = 8000, frames = rate;
        java.io.File wav = java.io.File.createTempFile("tone-test-", ".wav", ctx.getCacheDir());
        try {
            java.nio.ByteBuffer bytes = java.nio.ByteBuffer.allocate(44 + frames * 2).order(java.nio.ByteOrder.LITTLE_ENDIAN);
            bytes.put(new byte[]{'R','I','F','F'}).putInt(36 + frames * 2).put(new byte[]{'W','A','V','E','f','m','t',' '});
            bytes.putInt(16).putShort((short) 1).putShort((short) 1).putInt(rate).putInt(rate * 2).putShort((short) 2).putShort((short) 16);
            bytes.put(new byte[]{'d','a','t','a'}).putInt(frames * 2);
            for (int i = 0; i < frames; i++) bytes.putShort((short) (i % 100));
            try (java.io.FileOutputStream out = new java.io.FileOutputStream(wav)) { out.write(bytes.array()); }
            AlarmToneDecode.Pcm pcm = AlarmToneDecode.decode(wav, 200, 600);
            assertEquals(rate, pcm.rate);
            assertEquals(1, pcm.channels);
            assertEquals("400 ms of mono PCM", 3200 * 2, pcm.data.length);
        } finally { wav.delete(); }
    }

    /* a change belongs to the account that made it: after a sign-out and sign-in its answer is never stored in the next account's cache,
       and a `stored: false` answer (stale, mission) is a refusal in words, a repeat (`repeat: true`, no `stored`) is not */
    @Test public void anAnswerBelongsToTheAccountThatAsked() throws Exception {
        Account.Id first = Account.current(ctx);
        assertNotNull(first);
        assertTrue(Account.owns(ctx, first));
        identity().edit().putString("key", "other").putString("device", "dev-other-account").apply();
        try {
            assertFalse("the first account no longer owns the phone", Account.owns(ctx, first));
            JSONObject v = new JSONObject().put("now", System.currentTimeMillis()).put("seq", 50).put("items", new JSONArray());
            assertFalse("A's answer is not kept as B's view", Alarms.store(ctx, first, v));
            assertNull(Alarms.cached(ctx));
            try {
                Alarms.call(ctx, first, "alarms", null, 1000);
                fail("a call asked for by A is not sent as B");
            } catch (java.io.IOException expected) { /* the account changed */ }
            assertTrue(Alarms.store(ctx, Account.current(ctx), v));
        } finally {
            ctx.deleteSharedPreferences("cache-dev-other-account");
        }
        assertNotNull(Alarms.notStored(new JSONObject().put("stored", false).put("reason", "stale")));
        assertNotNull(Alarms.notStored(new JSONObject().put("stored", false).put("reason", "mission")));
        assertNull("stored", Alarms.notStored(new JSONObject().put("stored", true)));
        assertNull("a repeat has no `stored`", Alarms.notStored(new JSONObject().put("repeat", true)));
    }

    /* 이번만 건너뛰기 names the time the user saw: the server skips only that one */
    @Test public void theSkipNamesTheTimeItWasShown() throws Exception {
        JSONObject arg = Alarms.skipArg("a1234abcd", 1234567890123L);
        assertEquals("a1234abcd", arg.getString("id"));
        assertEquals(1, arg.getJSONObject("patch").getInt("skipNext"));
        assertEquals(1234567890123L, arg.getJSONObject("patch").getLong("skipAt"));
        assertFalse(arg.getString("req").isEmpty());
        assertFalse(arg.getString("tz").isEmpty());
    }

    /* the answer after 지금 끄기 names the first ring after the skipped one */
    @Test public void theNextRingFollowsTheSkippedOne() {
        long day = 86400000L, at = 1800000000000L;
        assertEquals(at + day, Alarms.nextAfter(new long[]{at + day, at + 2 * day}, at, 0));
        assertEquals("the skipped ring itself is never the next", at + day, Alarms.nextAfter(new long[]{at, at + day}, at, at));
        assertEquals("a ring marked skipped is passed over", at + 2 * day, Alarms.nextAfter(new long[]{at + day, at + 2 * day}, at, at + day));
        assertEquals("no later ring listed", 0, Alarms.nextAfter(new long[]{at}, at, 0));
    }

    /* 오늘 끄기: the call, the window in the view, the alarms silent until it ends, a timer untouched */
    @Test public void offForTodayIsOneCallAndSilencesAlarmsOnly() throws Exception {
        JSONObject arg = Alarms.offArg(true);
        assertEquals(1, arg.getInt("on"));
        assertFalse(arg.getString("req").isEmpty());
        assertFalse(arg.getString("tz").isEmpty());
        assertEquals(0, Alarms.offArg(false).getInt("on"));

        long now = System.currentTimeMillis(), until = Alarms.nextMidnight(now, 0);
        assertTrue("the next 0:00 is ahead, within a day", until > now && until - now <= 25 * 3600000L);
        java.util.Calendar c = java.util.Calendar.getInstance();
        c.setTimeInMillis(until);
        assertEquals(0, c.get(java.util.Calendar.HOUR_OF_DAY));
        assertEquals(0, c.get(java.util.Calendar.MINUTE));

        JSONObject alarm = new JSONObject().put("id", "a1").put("kind", "alarm").put("t", "07:00").put("days", 127)
                .put("fires", new JSONArray().put(until + 3600000L));
        JSONObject timer = new JSONObject().put("id", "t1").put("kind", "timer").put("mins", 5).put("at", now + 60000L);
        JSONObject view = new JSONObject().put("now", now).put("seq", 1).put("off", until)
                .put("items", new JSONArray().put(alarm).put(timer));
        Alarms.View v = Alarms.parse(view, 0);
        assertEquals(until, v.off);
        assertEquals(until, Alarms.offUntil(v, now));
        assertFalse("not offered while the alarms are off", Alarms.offAllowed(v, now + 60000L, now));
        assertEquals("the ring after 0:00 stays", until + 3600000L, Alarms.nextRing(v.find("a1"), 0, now));
        assertEquals("a timer is not an alarm: it still rings", now + 60000L, Alarms.nextRing(v.find("t1"), 0, now));

        Alarms.Item it = v.find("a1").copy();
        it.fires = new long[]{now + 1000L, until + 1000L};
        Alarms.applyOff(it, until);
        assertEquals(1, it.fires.length);
        assertEquals(until + 1000L, it.fires[0]);
        Alarms.applyOff(it, 0);
        assertEquals("back on keeps what is left", 0, it.off);

        assertEquals("an old window is not off", 0, Alarms.offUntil(Alarms.parse(new JSONObject().put("now", now).put("off", now - 1)
                .put("items", new JSONArray()), 0), now));
        assertTrue("a ring today is offered", Alarms.offAllowed(Alarms.parse(new JSONObject().put("now", now).put("items", new JSONArray()), 0), now + 1000L, now)
                || Alarms.nextMidnight(now, 0) - now < 1000L);
        assertFalse("a ring after 0:00 is not", Alarms.offAllowed(Alarms.parse(new JSONObject().put("now", now).put("items", new JSONArray()), 0), until + 1000L, now));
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

        // the same ring's trail (AlarmTrace): every step of it, in order
        assertTrue(AlarmTrace.settle(5000));
        StringBuilder steps = new StringBuilder();
        for (String row : new String(java.nio.file.Files.readAllBytes(new java.io.File(ctx.createDeviceProtectedStorageContext().getFilesDir(),
                "alarm-trace.log").toPath()), java.nio.charset.StandardCharsets.UTF_8).split("\n")) {
            String[] p = row.split("\t");
            if (p.length == 7 && p[4].equals("atest0001") && p[5].equals(String.valueOf(fire))) steps.append(p[3]).append(' ');
        }
        assertEquals("armed awake sound volume end ", steps.toString());
    }
}
