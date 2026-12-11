package com.kiiwoom8.aimon;

import android.app.AlarmManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Build;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/* The 달력's reminders on the phone (docs/ANDROID.md "달력", docs/SERVER.md "달력": `calList.fires`). An event with 알림 (10 minutes by
   default) is promised a reminder even when it exists only in Aimon, so the phone sets AlarmManager itself and does not depend on the
   pet being up or the app being open:
     - `fires` of the last `calList` answer ({id, day, t, at, start, rem, title}; the server computes the repeats and the next 3 days
       plus whatever a long reminder reaches) is kept in the account's cache with the server's clock offset;
     - the next fire not yet shown is an exact alarm (setExactAndAllowWhileIdle; an inexact one when Android refuses the exact one),
       and a read of the list is set about 90 seconds before it and at least hourly, so an edit made on another device (or while the
       long poll was not running) is heard before the reminder goes;
     - the alarm's receiver posts the notification (tap: the 달력 tab on that day); the pet, when she is up, also shows her card
       (TailmonService.calCards, the same card as a to-do that is due) with the same words;
     - it is read and set again when the `cal` document changes (the long poll), at the service start, at boot and an update, after a
       change of the clock or time zone, and when the app opens.
   One reminder per event: 일정 알림 (module `calendar`, the Google Calendar's own events) shows a card for the same Google event, so
   the two keep each other's list of what they delivered (`calKeys`, `agKeys`: the start minute and the title) and the second one does
   not repeat the first. Off when the module 메모 or 달력 is off. Nothing here runs on the main thread except the card. */
final class CalRemind {
    private CalRemind() {}

    static final String FIRE = "com.kiiwoom8.aimon.CAL_FIRE", REFRESH = "com.kiiwoom8.aimon.CAL_REFRESH";
    static final String CHANNEL = "cal_remind";
    private static final int RC_FIRE = 7460, RC_REFRESH = 7461, RC_OPEN = 7462, NOTE_ID = 7460;
    static final long REFRESH_MS = 60 * 60000L;   // the list is read again at least this often
    static final long BEFORE_MS = 90000L;          // ... and this long before the next reminder
    static final long LATE_MS = 30 * 60000L;   // a reminder more than this late is dropped quietly (an event made with its reminder time already past, a phone that was off)
    static final long BEGUN_MS = 10 * 60000L;   // still reminded of this long after the event began: 시작할 때 is due at the start itself
    private static final long EARLY_MS = 60000L;   // a wake this much before the time is too early (a reminder shows only when due)
    private static final int KEEP = 60;

    /** one reminder: server times (epoch ms) */
    static final class Fire {
        String id = "", day = "", t = "", title = "";
        long at, start;
        int rem;

        String key() { return id + "@" + at; }
    }

    static boolean moduleOn(Context c) {
        JSONObject m = Account.modules(c);
        return m.optInt("note", 1) != 0 && m.optInt("note_cal", 1) != 0;
    }

    /* ------------------------------------------------------------ what the last read kept */

    /** the server's clock minus this phone's (ms) at the last read */
    static long offset(Context c) {
        return Account.cache(c).getLong("calOff", 0);
    }

    static List<Fire> cached(Context c) {
        List<Fire> out = new ArrayList<>();
        try {
            JSONArray a = new JSONArray(Account.cache(c).getString("calFires", "[]"));
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.optJSONObject(i);
                if (o == null || o.optString("id").isEmpty() || o.optLong("start") <= 0) continue;
                Fire f = new Fire();
                f.id = o.optString("id");
                f.day = o.optString("day");
                f.t = o.optString("t");
                f.title = o.optString("title");
                f.at = o.optLong("at");
                f.start = o.optLong("start");
                f.rem = o.optInt("rem");
                out.add(f);
            }
        } catch (Exception ignored) { /* nothing kept */ }
        return out;
    }

    /** the `fires` of a calList answer, and the server's clock, kept */
    static void store(Context c, JSONObject v) {
        JSONArray a = v.optJSONArray("fires");
        long now = v.optLong("now");
        SharedPreferences.Editor e = Account.cache(c).edit().putString("calFires", a == null ? "[]" : a.toString());
        if (now > 0) e.putLong("calOff", now - System.currentTimeMillis());
        e.apply();
    }

    static Fire match(Context c, String id, long at) {
        if (id == null) return null;
        for (Fire f : cached(c)) if (f.id.equals(id) && f.at == at) return f;
        return null;
    }

    /* ------------------------------------------------------------ what was delivered, and the one-reminder rule with 일정 알림 */

    private static List<String> list(Context c, String key) {
        List<String> out = new ArrayList<>();
        try {
            JSONArray a = new JSONArray(Account.cache(c).getString(key, "[]"));
            for (int i = 0; i < a.length(); i++) out.add(a.optString(i));
        } catch (Exception ignored) { /* none */ }
        return out;
    }

    private static synchronized boolean add(Context c, String key, String v) {
        List<String> l = list(c, key);
        if (l.contains(v)) return false;
        l.add(v);
        while (l.size() > KEEP) l.remove(0);
        Account.cache(c).edit().putString(key, new JSONArray(l).toString()).apply();
        return true;
    }

    private static boolean seen(Context c, Fire f) {
        return list(c, "calSeen").contains(f.key());
    }

    /** the start minute and the title: what makes two reminders one (Google's event and Aimon's copy of it) */
    static String same(long start, String title) {
        return (start / 60000L) + "|" + (title == null ? "" : title.trim().toLowerCase(Locale.ROOT));
    }

    /** 일정 알림 already showed this event: no second reminder */
    private static boolean agendaDone(Context c, Fire f) {
        return list(c, "agKeys").contains(same(f.start, f.title));
    }

    /** 일정 알림 (the pet's card for a Google Calendar event) asks first, and tells it showed this one */
    static boolean delivered(Context c, long start, String title) {
        return list(c, "calKeys").contains(same(start, title));
    }

    static void agendaShown(Context c, long start, String title) {
        add(c, "agKeys", same(start, title));
    }

    /* ------------------------------------------------------------ the words */

    /** "15:00 · in 10 min" (the day when the event has no time) */
    static String when(Fire f) {
        String s = f.t.isEmpty() ? f.day : f.t;
        return f.rem > 0 && !f.t.isEmpty() ? s + " · " + (f.rem % 1440 == 0 ? Tx.t("CAL_RN_DAYS", f.rem / 1440)
                : f.rem % 60 == 0 && f.rem >= 120 ? Tx.t("CAL_RN_HOURS", f.rem / 60) : Tx.t("CAL_RN_MIN", f.rem)) : s;
    }

    static String name(Fire f) {
        return f.title.isEmpty() ? Tx.t("CAL_UNTITLED") : f.title;
    }

    /* ------------------------------------------------------------ the pet's card (TailmonService) */

    /** the next reminder that is due and not yet carded; the event began at most BEGUN_MS ago (a card for one long begun is no reminder) */
    static Fire dueCard(Context c, long localNow, Set<String> carded) {
        long server = localNow + offset(c);
        for (Fire f : cached(c)) {
            if (f.at > server || server - f.at > LATE_MS || f.start + BEGUN_MS <= server || carded.contains(f.key()) || agendaDone(c, f)) continue;
            return f;
        }
        return null;
    }

    /* ------------------------------------------------------------ AlarmManager */

    private static PendingIntent fireIntent(Context c, String id, long at) {
        Intent i = new Intent(c, Receiver.class).setAction(FIRE).putExtra("id", id).putExtra("at", at);
        return PendingIntent.getBroadcast(c, RC_FIRE, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private static PendingIntent refreshIntent(Context c) {
        return PendingIntent.getBroadcast(c, RC_REFRESH, new Intent(c, Receiver.class).setAction(REFRESH),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /** the next reminder AlarmManager must wake for: not shown, the event still ahead */
    private static Fire next(Context c, long localNow) {
        long server = localNow + offset(c);
        Fire best = null;
        for (Fire f : cached(c)) {
            if (f.start + BEGUN_MS <= server || server - f.at > LATE_MS || seen(c, f)) continue;
            if (best == null || f.at < best.at) best = f;
        }
        return best;
    }

    /** Sets AlarmManager from the kept list: an exact wake for the next reminder, a read of the list before it (and hourly). Cancels
     *  both while the module is off or nobody is signed in. Safe to call from any thread, as often as needed. */
    static synchronized void schedule(Context c) {
        final Context app = c.getApplicationContext();
        AlarmManager am = app.getSystemService(AlarmManager.class);
        if (am == null || AlarmBoot.locked(app)) return;   // before the first unlock the account's storage is closed: BOOT_COMPLETED sets it
        if (!moduleOn(app) || !Account.signedIn(app)) {
            am.cancel(fireIntent(app, "", 0));
            am.cancel(refreshIntent(app));
            return;
        }
        long localNow = System.currentTimeMillis();
        Fire n = next(app, localNow);
        long read = localNow + REFRESH_MS;
        if (n == null) {
            am.cancel(fireIntent(app, "", 0));
        } else {
            long when = Math.max(localNow + 1000, n.at - offset(app));
            read = Math.min(read, Math.max(localNow + 60000L, when - BEFORE_MS));
            try {
                PendingIntent pi = fireIntent(app, n.id, n.at);
                if (Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms()) {
                    try {
                        am.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
                    } catch (SecurityException e) {   // the permission went away meanwhile
                        am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
                    }
                } else {
                    am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
                }
            } catch (RuntimeException e) {
                android.util.Log.w("Aimon", "calendar reminder not set: " + e.getMessage());
            }
        }
        try {
            am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, read, refreshIntent(app));
        } catch (RuntimeException e) {
            android.util.Log.w("Aimon", "calendar read not set: " + e.getMessage());
        }
    }

    /* ------------------------------------------------------------ reading */

    private static final ExecutorService NET = Executors.newSingleThreadExecutor();

    /** reads the list (today to today: the fires do not depend on the range), keeps its fires, sets AlarmManager (a worker thread) */
    static void refresh(Context c) {
        final Context app = c.getApplicationContext();
        if (AlarmBoot.locked(app)) return;
        if (Account.signedIn(app) && moduleOn(app)) {
            try {
                String d = Cal.today(null).toString();
                store(app, Cal.list(app, d, d));
            } catch (Exception ignored) { /* offline: what is kept stays set */ }
        }
        schedule(app);
    }

    static void refreshAsync(Context c) {
        final Context app = c.getApplicationContext();
        NET.execute(() -> refresh(app));
    }

    /* ------------------------------------------------------------ the reminder */

    /** AlarmManager woke us for (id, at): the notification, once, unless 일정 알림 showed this event or the list has changed meanwhile */
    static void show(Context c, String id, long at) {
        final Context app = c.getApplicationContext();
        try {
            if (id == null || AlarmBoot.locked(app) || !moduleOn(app) || !Account.signedIn(app)) return;
            Tx.init(app);
            Fire f = match(app, id, at);
            if (f == null || seen(app, f)) return;
            long server = System.currentTimeMillis() + offset(app);
            if (server < f.at - EARLY_MS) return;   // not due yet (the list moved: schedule() sets the right time)
            if (f.start + BEGUN_MS <= server || server - f.at > LATE_MS) { add(app, "calSeen", f.key()); return; }   // it began a while ago or the time is long past: no reminder any more
            add(app, "calSeen", f.key());
            if (agendaDone(app, f)) return;   // the Google event's own card was shown
            add(app, "calKeys", same(f.start, f.title));
            post(app, f);
        } finally {
            schedule(app);   // the next one
        }
    }

    static Intent openIntent(Context c, String day) {
        return new Intent(c, NoteActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("calDay", day);
    }

    private static void post(Context app, Fire f) {
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            NotificationChannel ch = new NotificationChannel(CHANNEL, Tx.t("CAL_REM_CH"), NotificationManager.IMPORTANCE_HIGH);
            ch.setShowBadge(false);
            nm.createNotificationChannel(ch);
            Notification.Builder b = new Notification.Builder(app, CHANNEL)
                    .setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(name(f))
                    .setContentText(when(f))
                    .setCategory(Notification.CATEGORY_EVENT)
                    .setVisibility(Notification.VISIBILITY_PUBLIC)
                    .setWhen(f.start - offset(app))
                    .setShowWhen(true)
                    .setAutoCancel(true)
                    .setContentIntent(PendingIntent.getActivity(app, RC_OPEN, openIntent(app, f.day).setData(android.net.Uri.parse("aimon://cal/" + f.key())),
                            PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
            nm.notify(f.key(), NOTE_ID, b.build());   // the tag is the occurrence: two events at one time each keep their notice
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /* ------------------------------------------------------------ the receiver (manifest: works with Aimon closed) */

    public static class Receiver extends BroadcastReceiver {
        @Override
        public void onReceive(final Context c, Intent i) {
            String a = i == null ? null : i.getAction();
            if (a == null) return;
            final Context app = c.getApplicationContext();
            if (FIRE.equals(a)) {
                final String id = i.getStringExtra("id");
                final long at = i.getLongExtra("at", 0);
                final PendingResult pending = goAsync();   // the cached list is read from the account's storage: off the main thread
                new Thread(() -> {
                    try { show(app, id, at); } finally { pending.finish(); }
                }, "aimon-cal-fire").start();
                return;
            }
            if (REFRESH.equals(a) || Intent.ACTION_TIME_CHANGED.equals(a) || Intent.ACTION_TIMEZONE_CHANGED.equals(a)) {
                final PendingResult pending = goAsync();
                new Thread(() -> {
                    try { refresh(app); } finally { pending.finish(); }
                }, "aimon-cal-read").start();
            }
        }
    }
}
