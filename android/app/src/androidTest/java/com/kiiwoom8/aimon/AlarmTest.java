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
