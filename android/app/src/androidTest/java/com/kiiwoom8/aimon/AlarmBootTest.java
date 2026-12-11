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

import java.util.Map;

import static org.junit.Assert.*;

/* Alarms before the first unlock after a reboot (AlarmBoot). An emulator cannot be put in that state in the middle of a test, so the
   test says the storage is locked (AlarmBoot.forced): Account.cache then hands out the copy in device-protected storage, as
   Android's own refusal of the account's files would make it. What it shows: the copy holds times and labels and no key or address;
   a locked phone finds the module on, the view, `alarm_slide` and the language in it; AlarmManager is set from it (a fire already due
   one second ahead, as the Android 15 rule for boot broadcasts needs); the ring starts and its answer is kept in the copy and goes
   into the account's cache at the unlock. Whether Android runs the receiver at LOCKED_BOOT_COMPLETED is a device matter (HISTORY). */
@RunWith(AndroidJUnit4.class)
public class AlarmBootTest {
    private static final String DEVICE = "alarmboot";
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
        id.edit().putString("email", "boot@test.invalid").putString("key", "secretkey1234").putString("device", DEVICE).apply();
        ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
        AlarmBoot.prefs(ctx).edit().clear().commit();
        Alarms.offline = true;
    }

    @After public void restore() {
        try {
            AlarmBoot.forced = null;
            if (AlarmRing.ringing()) {
                final String id = AlarmRing.id();
                final long at = AlarmRing.at();
                InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.answer(ctx, "stop", id, at, true));
            }
            Account.cache(ctx).edit().putString("modules", "{\"alarm\":0}").apply();
            Alarms.schedule(ctx);
        } finally {
            Alarms.offline = false;
            ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
            AlarmBoot.prefs(ctx).edit().clear().commit();
            identity().edit().putString("email", email).putString("key", key).putString("device", device).apply();
        }
    }

    private void keep(long fireAt, int hard, String label) throws Exception {
        JSONObject item = new JSONObject().put("id", "aboot0001").put("kind", "alarm").put("label", label).put("on", 1).put("t", "07:00")
                .put("days", 0).put("dev", "auto").put("rise", 0).put("snz", 5).put("autos", 0).put("hard", hard)
                .put("fires", new JSONArray().put(fireAt));
        assertTrue(Alarms.store(ctx, new JSONObject().put("now", System.currentTimeMillis()).put("seq", 7).put("items", new JSONArray().put(item))));
        Account.cache(ctx).edit().putString("modules", "{\"alarm\":1,\"alarm_slide\":0,\"vim\":1}")
                .putString("pet", "{\"lang\":\"ja\",\"roam\":1}").apply();
    }

    @Test public void theCopyHoldsTimesAndLabelsAndNoKey() throws Exception {
        keep(System.currentTimeMillis() + 3600000L, 0, "기상");
        Alarms.schedule(ctx);
        SharedPreferences boot = AlarmBoot.prefs(ctx);
        assertTrue(boot.getString("alarmsView", "").contains("기상"));
        JSONObject modules = new JSONObject(boot.getString("modules", "{}"));
        assertEquals(1, modules.getInt("alarm"));
        assertEquals(0, modules.getInt("alarm_slide"));
        assertFalse("only the alarm module's switches", modules.has("vim"));
        JSONObject pet = new JSONObject(boot.getString("pet", "{}"));
        assertEquals("ja", pet.getString("lang"));
        assertFalse(pet.has("roam"));
        for (Map.Entry<String, ?> e : boot.getAll().entrySet()) {
            String v = String.valueOf(e.getValue());
            assertFalse(e.getKey() + " holds no key", v.contains("secretkey1234"));
            assertFalse(e.getKey() + " holds no address", v.contains("boot@test.invalid"));
        }
    }

    @Test public void aLockedPhoneRingsFromTheCopyAndSetsAlarmManager() throws Exception {
        long fire = System.currentTimeMillis() + 3600000L;
        keep(fire, 0, "기상");
        Alarms.schedule(ctx);
        AlarmBoot.forced = true;
        assertTrue("the module is on", Alarms.moduleOn(ctx));
        assertFalse("alarm_slide is read from the copy", Alarms.slideOn(ctx));
        assertFalse("no account while locked", Account.signedIn(ctx));
        assertNotNull(Alarms.cached(ctx).find("aboot0001"));
        Alarms.schedule(ctx);   // what AlarmReceiver does at LOCKED_BOOT_COMPLETED
        AlarmManager.AlarmClockInfo next = ctx.getSystemService(AlarmManager.class).getNextAlarmClock();
        assertNotNull(next);
        assertTrue("set for the fire (or an earlier alarm of another app)", next.getTriggerTime() <= fire + 2000);
    }

    @Test public void aFireAlreadyDueIsSetOneSecondAhead() throws Exception {
        keep(System.currentTimeMillis() - 4000L, 0, "기상");
        Alarms.schedule(ctx);
        AlarmBoot.forced = true;
        long before = System.currentTimeMillis();
        Alarms.schedule(ctx);
        AlarmManager.AlarmClockInfo next = ctx.getSystemService(AlarmManager.class).getNextAlarmClock();
        assertNotNull(next);
        assertTrue("near-immediate, not a service started from the boot broadcast", next.getTriggerTime() - before < 3000);
    }

    @Test public void theRingStartsWhileLockedAndItsAnswerWaitsInTheCopyUntilTheUnlock() throws Exception {
        long fire = System.currentTimeMillis() - 2000L;
        keep(fire, 0, "기상");
        Alarms.schedule(ctx);
        AlarmBoot.forced = true;
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.fire(ctx, "aboot0001", fire));
        long until = System.currentTimeMillis() + 20000;
        while (!AlarmRing.ringing() && System.currentTimeMillis() < until) Thread.sleep(250);
        assertTrue("it rings", AlarmRing.ringing());
        final String id = AlarmRing.id();
        final long at = AlarmRing.at();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> AlarmRing.answer(ctx, "stop", id, at, false));
        assertFalse(AlarmRing.ringing());
        assertEquals("kept in the copy", 1, new JSONArray(AlarmBoot.prefs(ctx).getString("alarmsOutbox", "[]")).length());
        assertTrue(Alarms.handled(ctx, id, at));
        AlarmBoot.forced = null;   // the unlock
        assertEquals("not in the account's cache yet", 0, Alarms.outbox(ctx).length());
        AlarmBoot.merge(ctx);
        assertEquals("the answer goes with the account's others", 1, Alarms.outbox(ctx).length());
        assertEquals("stop", Alarms.outbox(ctx).getJSONObject(0).getString("act"));
        assertTrue("what rang is not rung again", Alarms.handled(ctx, id, at));
        assertEquals("[]", AlarmBoot.prefs(ctx).getString("alarmsOutbox", "[]"));
        AlarmBoot.merge(ctx);
        assertEquals("a second merge adds nothing", 1, Alarms.outbox(ctx).length());
    }
}
