package com.kiiwoom8.aimon;

import android.app.Notification;
import android.os.Build;
import android.app.NotificationManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.service.notification.StatusBarNotification;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.uiautomator.UiDevice;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.function.BooleanSupplier;
import java.util.function.Predicate;

import static org.junit.Assert.*;

/* The four phone notices of the alarm module that AlarmTest does not cover, read from NotificationManager on the emulator with no network
   (Alarms.offline), the way AlarmTest.theUpcomingNoticeIsPlannedForTheNextAlarmAndShownOnce reads its notice:
   (14) the notice before a ring names the day in its button and says what rings next; its button leaves exactly that ring out and the
        next day's ring stays;
   (15) a 120-minute 미리 알림 is planned for the ring 2 h before it (not before, and due at once after that time);
   (17) a waiting 다시 알림 shows its notice with 지금 끄기, that button ends the snooze, and a hard alarm's notice has no button;
   (18) the 놓친 알람 card names the next ring. Notifications switched off on the device skip the test (Assume), not pass it. */
@RunWith(AndroidJUnit4.class)
public class AlarmNoticeTest {
    private static final String DEVICE = "alarmnotice";
    private static final int NOTE_UPCOMING = 7450, NOTE_SNOOZE = 7452;   // Alarms.java NOTE_UPCOMING, NOTE_SNOOZE (private there)
    private static final int MISSED_FIRST = 7410, MISSED_LAST = 7449;   // Alarms.MISSED_NOTE + 0..39 (private there)
    private static final long MIN = 60000L;
    private static final String[] IDS = {"anote0014", "apre00125", "apre00115", "asnz00001", "asnz00002"};
    private Context ctx;
    private NotificationManager nm;
    private String email, key, device;

    private SharedPreferences identity() {
        return ctx.getSharedPreferences("identity", Context.MODE_PRIVATE);
    }

    @Before public void signIn() {
        ctx = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Tx.init(ctx);
        nm = ctx.getSystemService(NotificationManager.class);
        if (Build.VERSION.SDK_INT >= 33) {   // API 33+ starts the app's notifications denied: grant them, or every notice test would stop short
            try {
                UiDevice.getInstance(InstrumentationRegistry.getInstrumentation()).executeShellCommand("pm grant " + ctx.getPackageName() + " android.permission.POST_NOTIFICATIONS");
            } catch (java.io.IOException e) {
                throw new AssertionError("could not grant POST_NOTIFICATIONS", e);
            }
        }
        SharedPreferences id = identity();
        email = id.getString("email", "");
        key = id.getString("key", "");
        device = id.getString("device", "");
        id.edit().putString("email", "alarm@test.invalid").putString("key", "test").putString("device", DEVICE).apply();
        ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
        Account.cache(ctx).edit().putString("modules", "{\"alarm\":1}").apply();   // the alarm module on (AlarmTest's restore leaves it off)
        Alarms.offline = true;
        clearNotices();
    }

    @After public void restore() {
        try {
            clearNotices();
            Account.cache(ctx).edit().putString("modules", "{\"alarm\":0}").apply();
            Alarms.schedule(ctx);   // the module off cancels what the test set
        } finally {
            Alarms.offline = false;
            ctx.getSharedPreferences("cache-" + DEVICE, Context.MODE_PRIVATE).edit().clear().apply();
            identity().edit().putString("email", email).putString("key", key).putString("device", device).apply();
        }
    }

    private void clearNotices() {
        if (nm == null) return;
        for (String id : IDS) {
            nm.cancel(id, NOTE_UPCOMING);
            nm.cancel(id, NOTE_SNOOZE);
        }
        for (StatusBarNotification n : nm.getActiveNotifications())
            if (n.getId() >= MISSED_FIRST && n.getId() <= MISSED_LAST) nm.cancel(n.getTag(), n.getId());
    }

    /** a repeating alarm (every day) with its fires; `pre` minutes of notice */
    private JSONObject alarm(String id, int pre, long... fires) throws Exception {
        JSONArray f = new JSONArray();
        for (long x : fires) f.put(x);
        return new JSONObject().put("id", id).put("kind", "alarm").put("label", "notice " + id).put("on", 1).put("t", "07:00").put("days", 127)
                .put("dev", "auto").put("rise", 0).put("snz", 5).put("autos", 0).put("pre", pre).put("fires", f);
    }

    private void storeView(int seq, JSONObject... items) throws Exception {
        JSONArray a = new JSONArray();
        for (JSONObject o : items) a.put(o);
        assertTrue(Alarms.store(ctx, new JSONObject().put("now", System.currentTimeMillis()).put("seq", seq).put("items", a)));
    }

    private StatusBarNotification notice(int id, String tag) {
        for (StatusBarNotification n : nm.getActiveNotifications())
            if (n.getId() == id && (tag == null ? n.getTag() == null : tag.equals(n.getTag()))) return n;
        return null;
    }

    /** the notice of the alarm `tag` posted by the system on its own thread: waits for it */
    private StatusBarNotification waitNotice(int id, String tag) throws Exception {
        until("the notice of " + tag + " is on the screen", () -> notice(id, tag) != null);
        return notice(id, tag);
    }

    private boolean outboxHas(Predicate<JSONObject> p) {
        JSONArray a = Alarms.outbox(ctx);
        for (int i = 0; i < a.length(); i++) if (p.test(a.optJSONObject(i))) return true;
        return false;
    }

    private boolean noticedHas(String id) {
        JSONArray noticed = new JSONArray();
        try { noticed = new JSONArray(Account.cache(ctx).getString("alarmsNoticed", "[]")); } catch (Exception ignored) { /* none */ }
        for (int i = 0; i < noticed.length(); i++) if (noticed.optString(i).startsWith(id)) return true;
        return false;
    }

    private void until(String what, BooleanSupplier ok) throws Exception {
        long end = System.currentTimeMillis() + 10000L;
        while (!ok.getAsBoolean() && System.currentTimeMillis() < end) Thread.sleep(200);
        assertTrue(what, ok.getAsBoolean());
    }

    /* (14) the notice 20 minutes before a ring that repeats daily: the button names the day ("오늘만 끄기"), the line under it names the
       ring after (tomorrow at the same time), and the button (the notice's PendingIntent, fired as the screen would) leaves that ring out */
    @Test public void theUpcomingNoticeNamesTheDayAndWhatRingsNext() throws Exception {
        assertTrue("notifications are on for the app (POST_NOTIFICATIONS granted)", nm.areNotificationsEnabled());
        long now = System.currentTimeMillis();
        String id = "anote0014";
        long at = now + 20 * MIN, next = at + 24 * 60 * MIN;
        storeView(30, alarm(id, 30, at, next));
        Alarms.Fire planned = Alarms.upcoming(ctx, Alarms.cached(ctx), now);
        assertNotNull(planned);
        assertEquals(id, planned.item.id);
        Alarms.showUpcoming(ctx, id, at);   // its notice time (10 minutes ago) has come

        StatusBarNotification s = waitNotice(NOTE_UPCOMING, id);
        Notification note = s.getNotification();
        assertNotNull("the notice has buttons", note.actions);
        assertTrue("the first button is the skip", note.actions.length >= 1);
        String dayButton = Alarms.dayKey(at, 0).equals(Alarms.dayKey(now, 0)) ? Tx.t("AQ_JUST_TODAY") : Tx.t("AQ_JUST_TOMORROW");
        assertEquals("the button names the day", dayButton, note.actions[0].title.toString());
        CharSequence big = note.extras.getCharSequence(Notification.EXTRA_BIG_TEXT);
        assertNotNull("a line with what rings next", big);
        assertTrue("it names the next ring: " + big, big.toString().contains(Tx.t("AQ_UPC_NEXT", ClockAlarms.dayText(next, 0, now), Alarms.clock(next))));

        note.actions[0].actionIntent.send();   // the button, as the system fires it
        until("the ring is left out and the skip is queued for the server", () -> {
            Alarms.View x = Alarms.cached(ctx);
            Alarms.Item it = x == null ? null : x.find(id);
            return it != null && it.skipped(at) && outboxHas(e -> e != null && "alarmSet".equals(e.optString("fn"))
                    && e.optJSONObject("arg") != null && e.optJSONObject("arg").optJSONObject("patch") != null
                    && e.optJSONObject("arg").optJSONObject("patch").optLong("skipAt") == at);
        });
        Alarms.Item it = Alarms.cached(ctx).find(id);
        assertEquals("exactly that ring is left out", 1, it.skips.length);
        assertEquals(at, it.skip);
        assertFalse("the next day's ring stays", it.skipped(next));
        assertEquals("and it is the next ring", next, Alarms.nextRegular(it, 0, now));
    }

    /* (15) a 120-minute 미리 알림 is planned for the ring 2 h before it: a ring 125 minutes away has its notice 5 minutes away (it is planned,
       not shown), and a ring 115 minutes away has its notice time 5 minutes past (it is due and shown) */
    @Test public void aTwoHourNoticeIsPlannedTwoHoursBeforeTheRing() throws Exception {
        assertTrue("notifications are on for the app (POST_NOTIFICATIONS granted)", nm.areNotificationsEnabled());
        long now = System.currentTimeMillis();
        String later = "apre00125", sooner = "apre00115";
        long late = now + 125 * MIN, soon = now + 115 * MIN;

        storeView(40, alarm(later, 120, late));
        Alarms.Fire f = Alarms.upcoming(ctx, Alarms.cached(ctx), now);
        assertNotNull("planned", f);
        assertEquals(later, f.item.id);
        assertEquals("for the ring", late, f.at);
        Alarms.showUpcoming(ctx, later, late);
        assertNull("not shown before its time (2 h before the ring)", notice(NOTE_UPCOMING, later));
        assertFalse("and not counted as shown", noticedHas(later));

        storeView(41, alarm(sooner, 120, soon));
        Alarms.Fire g = Alarms.upcoming(ctx, Alarms.cached(ctx), now);
        assertNotNull("planned", g);
        assertEquals(sooner, g.item.id);
        assertEquals(soon, g.at);
        Alarms.showUpcoming(ctx, sooner, soon);
        assertNotNull("due: shown at 2 h before the ring", waitNotice(NOTE_UPCOMING, sooner));
        assertTrue("counted as shown", noticedHas(sooner));
    }

    /* (17) a waiting 다시 알림 has its notice with 지금 끄기; that button ends the snooze (the stop goes to the outbox and the notice goes);
       a hard alarm's waiting 다시 알림 has its notice with no button */
    @Test public void aWaitingSnoozeHasItsNoticeAndHardOneNoButton() throws Exception {
        assertTrue("notifications are on for the app (POST_NOTIFICATIONS granted)", nm.areNotificationsEnabled());
        long now = System.currentTimeMillis();
        long snz = now + 10 * MIN;
        String soft = "asnz00001", hard = "asnz00002";
        storeView(50,
                alarm(soft, 0, snz).put("snooze", snz),
                alarm(hard, 0, snz).put("snooze", snz).put("hard", 1));
        Alarms.schedule(ctx);   // the snooze notices go with the schedule

        StatusBarNotification s = waitNotice(NOTE_SNOOZE, soft);
        assertNotNull("the waiting snooze has its notice", s);
        Notification note = s.getNotification();
        assertNotNull("the notice has a button", note.actions);
        assertEquals("지금 끄기", Tx.t("AL_SKIP"), note.actions[0].title.toString());

        StatusBarNotification h = waitNotice(NOTE_SNOOZE, hard);
        assertNotNull("the hard alarm's waiting snooze has its notice", h);
        assertTrue("a hard alarm's notice has no button", h.getNotification().actions == null || h.getNotification().actions.length == 0);

        note.actions[0].actionIntent.send();   // 지금 끄기 on the notice
        until("the stop is kept for the server", () -> outboxHas(e -> e != null && "stop".equals(e.optString("act"))
                && soft.equals(e.optString("id")) && e.optLong("at") == snz));
        until("its notice goes", () -> notice(NOTE_SNOOZE, soft) == null);
    }

    /* (18) the 놓친 알람 card of a ring nobody answered names the next ring: "다음 알람: <day> <time>" under the missed ring's time and label */
    private StatusBarNotification missedCard(String text) {
        for (StatusBarNotification n : nm.getActiveNotifications()) {
            if (n.getId() < MISSED_FIRST || n.getId() > MISSED_LAST) continue;
            CharSequence big = n.getNotification().extras.getCharSequence(Notification.EXTRA_BIG_TEXT);
            if (big != null && text.equals(big.toString())) return n;
        }
        return null;
    }

    @Test public void theMissedCardNamesTheNextRing() throws Exception {
        assertTrue("notifications are on for the app (POST_NOTIFICATIONS granted)", nm.areNotificationsEnabled());
        long now = System.currentTimeMillis();
        String id = "amiss0018";
        long at = now - 3 * 60 * MIN, next = now + 2 * 60 * MIN;
        storeView(60, alarm(id, 0, at, next).put("label", "zzmissed18"));
        Alarms.Item it = Alarms.cached(ctx).find(id);
        assertNotNull(it);
        Alarms.missedCard(ctx, it, at);

        String want = Alarms.describe(it, at) + "\n" + Tx.t("AL_NEXT_RING", ClockAlarms.dayText(next, 0, now), Alarms.clock(next));
        until("the card is on the screen", () -> missedCard(want) != null);
        StatusBarNotification card = missedCard(want);
        assertNotNull("the 놓친 알람 card names the next ring", card);
        assertEquals(Tx.t("AL_MISSED"), card.getNotification().extras.getCharSequence(Notification.EXTRA_TITLE).toString());
    }
}
