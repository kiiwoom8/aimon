package com.kiiwoom8.aimon;

import android.app.AlarmManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.Ringtone;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.provider.Settings;

import org.json.JSONObject;

/* The ring of the 알람 module (docs/ANDROID.md "알람"): a foreground service (mediaPlayback) that plays the alarm sound on the
   alarm stream, vibrates, shows the notification with 끄기 / 다시 알림 and opens AlarmActivity over the lock screen. One ring at
   a time (a second fire waits for the first one's end: Alarms.schedule picks it up). It rings 3 minutes (a timer 1 minute),
   the sound rising from 20 % to 100 % in the first minute when the alarm has `rise`; nobody answering is `auto` (the server
   snoozes it, up to three times, then it is missed). A hard alarm (`hard` 1 or 2) rings with no time limit and is never
   answered `auto`: it ends by a stop or 다시 알림 here or on another device, by turning it off or deleting it (the view then no
   longer has it), and the system killing it only starts it again (START_REDELIVER_INTENT, and Alarms.schedule reads the view
   every two minutes while one goes: a hard fire stays unanswered, so it is still pending). Hard 2 is stopped only after the
   sums of AlarmMission, the stop then carrying `mission: 1`; the notification's 끄기 of a hard alarm opens the ringing screen. While it rings the phone reads the view every 3 seconds, so a stop or a
   snooze on the PC or the web page ends it here (the view no longer has that fire). 끄기 and 다시 알림 are answers kept by
   Alarms.complete (sent when there is a network). When Android refuses a foreground service from the background, the
   notification alone rings (a looping alarm sound of its own channel), and its buttons answer without this service.
   Everything here runs on the main thread except the network read. */
public class AlarmRing extends Service {
    static final String CHANNEL = "alarm", CHANNEL_LOUD = "alarm_loud";
    static final int NOTE_RING = 7420;
    private static final int NOTE_AFTER = 7451;   // the id of 오늘 끄기's answer (Alarms NOTE_SKIPPED): its answer takes this notice's place
    private static final int RC_REST = 7427, RC_WATCH = 7432, RC_TIMEOUT = 7434;
    private static final long WATCHDOG_MS = 60000L;   // while a ring goes, AlarmManager looks again this often: a killed ring starts again
    private static final int MAX_RESTART = 3;         // a normal ring the system killed starts again this many times
    static final long ALARM_MS = 3 * 60000L, TIMER_MS = 60000L, RISE_MS = 60000L, POLL_MS = 3000L, WAKE_HARD_MS = 60000L;

    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static Context appRef;   // the application context: a ring that only has its notification ends from a timer
    private static AlarmRing instance;
    private static boolean ringing;
    private static String lastId = "";   // the answer given last (a second tap on the other button, or on the same, is not sent again)
    private static long lastAt;
    private static String curId = "", curLabel = "", curKind = "alarm", toneProblem = "";
    private static long curAt;
    private static int curSnz = 5, curHard;
    private static boolean curGuard;
    private static String startId = "";   // the fire that was just handed to startForegroundService: it counts as ringing for a few seconds
    private static long startAt, startUntil;
    private static Runnable watcher;   // AlarmActivity, main thread

    private final Handler main = new Handler(Looper.getMainLooper());
    private Ringtone tone;
    private AlarmToneLoop customTone;
    private Vibrator vibrator;
    private PowerManager.WakeLock lock;
    private boolean polling, rise;
    private long startedAt;

    /* ------------------------------------------------------------ what the activity reads */

    static boolean ringing() { return ringing; }
    static String label() { return curLabel; }
    static String toneProblem() { return toneProblem; }
    static String kind() { return curKind; }
    static int snoozeMinutes() { return curSnz; }
    static String id() { return curId; }
    static long at() { return curAt; }
    static int hard() { return curHard; }
    /** the ring is a 잠결 끄기 방지 alarm's: no 다시 알림, 비상 해제 is offered */
    static boolean guard() { return curGuard; }

    /** this fire rings now, or was started a moment ago (Alarms.schedule leaves it alone) */
    static boolean rings(String id, long at) {
        if (ringing && id.equals(curId) && Math.abs(curAt - at) <= Alarms.SAME_MS) return true;
        return id.equals(startId) && Math.abs(startAt - at) <= Alarms.SAME_MS && SystemClock.elapsedRealtime() < startUntil;
    }

    /** the open AlarmActivity hears of a start and an end (main thread); null when it closes */
    static void watch(Runnable r) { watcher = r; }

    private static void changed() {
        if (watcher != null) watcher.run();
    }

    /* ------------------------------------------------------------ start and answer (main thread) */

    /** AlarmManager's setAlarmClock fired (AlarmReceiver): ring `id` at `at` unless it was stopped elsewhere, edited away or rung here */
    static void fire(Context app, String id, long at) {
        if (id == null || id.isEmpty() || !Alarms.moduleOn(app)) {
            AlarmTrace.log(app, "skip", id, at, "why=off");
            Alarms.schedule(app);
            return;
        }
        AlarmTrace.awake(app, id, at, ringing);
        if (ringing) return;   // one ring at a time: this fire waits, Alarms.schedule takes it up when the ring ends
        Alarms.Fire f = Alarms.match(Alarms.cached(app), id, at);
        if (f == null || !f.item.phoneRings() || Alarms.handled(app, id, f.at)) {
            AlarmTrace.log(app, "skip", id, at, f == null ? "why=gone" : !f.item.phoneRings() ? "why=pc" : "why=handled");
            Alarms.schedule(app);
            return;
        }
        Alarms.noticeDone(app, id);
        keep(app, f.item.id, f.at, -1);   // written before anything can fail: a ring the system kills is found again
        // a hard fire is answered by a stop or a snooze, not by ringing: handled then (Alarms.complete). A normal one rings once here
        if (!f.item.hard()) Alarms.markHandled(app, id, f.at);
        start(app, f);
        Alarms.schedule(app);   // the next one
    }

    /** the service, or where Android refuses it the notification that rings by itself */
    private static void start(Context app, Alarms.Fire f) {
        String id = f.item.id;
        lastId = "";   // a ring that comes (back, after a stop the server refused) takes its answer anew, not as a second tap
        startId = id;
        startAt = f.at;
        startUntil = SystemClock.elapsedRealtime() + 15000L;
        watchRing(app, id, f.at);   // also when the start fails without a word
        Intent start = new Intent(app, AlarmRing.class).putExtra("id", id).putExtra("at", f.at);
        try {
            app.startForegroundService(start);
        } catch (RuntimeException e) {   // Android refused a foreground service from the background: the notification rings
            appRef = app;
            boolean again = ringing && id.equals(curId) && Math.abs(curAt - f.at) <= Alarms.SAME_MS;   // the watchdog's retry
            ringing = true;   // ended by an answer, or by the timer below (a ring with no service has no poll)
            curId = f.item.id;
            curAt = f.at;
            curLabel = Alarms.title(f.item);
            toneProblem = f.item.tone == null ? "" : Tx.t("CK_TONE_FALLBACK");
            curKind = f.item.kind;
            curSnz = f.item.snz;
            curHard = f.item.hard;
            curGuard = f.item.guard == 1;
            liftVolume(app, curHard, curGuard);
            boolean shown = loudNotification(app, f.item, f.at);
            if (!again) {   // the watchdog tries every minute: told once
                AlarmTrace.log(app, "sound", curId, curAt, "ok=" + (shown ? 1 : 0) + " kind=note hard=" + curHard);
                traceVolume(app, curId, curAt);
            }
            // AlarmManager, not a Handler: the phone may sleep before the time is over, and a ring left `ringing` holds the next one back
            if (!f.item.hard() && !again) wake(app, System.currentTimeMillis() + (f.item.timer() ? TIMER_MS : ALARM_MS), dogIntent(app, AlarmReceiver.TIMEOUT, RC_TIMEOUT, curId, curAt));
            changed();
        }
    }

    /** the time of a ring that only had its notification is over */
    static void timedOut(Context app, String id, long at) {
        if (instance != null || (ringing && !(id.equals(curId) && Math.abs(at - curAt) <= Alarms.SAME_MS))) return;
        if (Alarms.match(Alarms.cached(app), id, at) != null) answer(app, "auto", id, at);
        else check(app);
    }

    /* ------------------------------------------------------------ a ring that was killed */

    /** the ring that goes, where a new process and a reboot find it: {id, at, n = how many times it was started again}; null when none */
    private static JSONObject kept(Context c) {
        try {
            String s = AlarmBoot.prefs(c).getString("ringNow", "");
            return s.isEmpty() ? null : new JSONObject(s);
        } catch (Exception e) {
            return null;
        }
    }

    private static boolean same(JSONObject r, String id, long at) {
        return r != null && r.optString("id").equals(id) && Math.abs(r.optLong("at") - at) <= Alarms.SAME_MS;
    }

    private static void keep(Context c, String id, long at, int n) {
        try {
            AlarmBoot.prefs(c).edit().putString("ringNow", new JSONObject().put("id", id).put("at", at).put("n", n).toString()).commit();
        } catch (Exception ignored) { /* plain values */ }
    }

    /** the ring is over (answered, ended elsewhere, given up): nothing starts it again, and the volume goes back */
    static void over(Context c) {
        AlarmBoot.prefs(c).edit().remove("ringNow").commit();
        AlarmManager am = c.getSystemService(AlarmManager.class);
        if (am != null) {
            am.cancel(dogIntent(c, AlarmReceiver.WATCH, RC_WATCH, "", 0));
            am.cancel(dogIntent(c, AlarmReceiver.TIMEOUT, RC_TIMEOUT, "", 0));
        }
        restoreVolume(c);
    }

    /** every schedule (a reboot, an update, a new process): a ring kept but not going was killed, and the watchdog starts it in a second */
    static void recover(Context c) {
        JSONObject r = kept(c);
        if (r == null) { if (!ringing) restoreVolume(c); return; }
        if (ringing || rings(r.optString("id"), r.optLong("at"))) return;
        wake(c, System.currentTimeMillis() + 1000, dogIntent(c, AlarmReceiver.WATCH, RC_WATCH, r.optString("id"), r.optLong("at")));
    }

    /** the watchdog's wake: looks again while the ring goes, starts it again when it was killed or has only its notification */
    static void watchdog(Context app, String id, long at) {
        JSONObject r = kept(app);
        if (id == null || !same(r, id, at)) return;   // answered meanwhile
        if (instance != null) { watchRing(app, id, at); return; }
        Tx.init(app);
        Alarms.View v = Alarms.cached(app);
        Alarms.Fire f = Alarms.match(v, id, at);
        long late = f == null ? 0 : System.currentTimeMillis() + v.offset - f.at;
        if (f == null || !f.item.phoneRings() || !Alarms.moduleOn(app) || late > (f.item.hard() ? Alarms.HARD_START_MS : Alarms.RING_LATE_MS)) {
            if (ringing) check(app);
            else {   // it was killed while it rang, and nothing starts it again
                AlarmTrace.log(app, "end", id, at, f != null && f.item.phoneRings() && Alarms.moduleOn(app) ? "act=missed why=killed" : "act=elsewhere");
                over(app);
            }
            Alarms.schedule(app);
            return;
        }
        start(app, f);
    }

    private static PendingIntent dogIntent(Context c, String action, int code, String id, long at) {
        return PendingIntent.getBroadcast(c, code, new Intent(c, AlarmReceiver.class).setAction(action).putExtra("id", id).putExtra("at", at),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private static void watchRing(Context c, String id, long at) {
        wake(c, System.currentTimeMillis() + WATCHDOG_MS, dogIntent(c, AlarmReceiver.WATCH, RC_WATCH, id, at));
    }

    /** an exact wake that also works in Doze and may start the service (setAlarmClock); inexact where Android refuses it */
    static void wake(Context c, long when, PendingIntent pi) {
        AlarmManager am = c.getSystemService(AlarmManager.class);
        if (am == null) return;
        try {
            if (Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms()) am.setAlarmClock(new AlarmManager.AlarmClockInfo(when, null), pi);
            else am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, when, pi);
        } catch (RuntimeException e) {
            android.util.Log.w("Aimon", "alarm watchdog not set: " + e.getMessage());
        }
    }

    /* ------------------------------------------------------------ the volume */

    /** an alarm stream turned down would ring in silence: a normal ring lifts it from 0, a hard one to 60 %, a 잠결 끄기 방지 one to 80 %.
     *  The level before is kept (also past a killed process) and put back when the ring is over. */
    private static void liftVolume(Context c, int hard, boolean guard) {
        try {
            AudioManager am = c.getSystemService(AudioManager.class);
            int now = am.getStreamVolume(AudioManager.STREAM_ALARM), max = am.getStreamMaxVolume(AudioManager.STREAM_ALARM);
            int floor = guard ? (max * 4 + 4) / 5 : hard > 0 ? (max * 3 + 4) / 5 : now == 0 ? Math.max(1, max * 3 / 5) : 0;
            if (now >= floor) return;
            SharedPreferences p = AlarmBoot.prefs(c);
            if (!p.contains("volWas")) p.edit().putInt("volWas", now).commit();
            am.setStreamVolume(AudioManager.STREAM_ALARM, floor, 0);
        } catch (RuntimeException ignored) { /* Do Not Disturb may refuse: it rings at the volume it has */ }
    }

    private static void restoreVolume(Context c) {
        SharedPreferences p = AlarmBoot.prefs(c);
        if (!p.contains("volWas")) return;
        try { c.getSystemService(AudioManager.class).setStreamVolume(AudioManager.STREAM_ALARM, p.getInt("volWas", 0), 0); }
        catch (RuntimeException ignored) { /* Do Not Disturb */ }
        p.edit().remove("volWas").apply();
    }

    /** 끄기 / 다시 알림 (the notification's buttons and the activity's): stop or snooze the ring that goes (id, at) */
    static void answer(Context c, String act, String id, long at) {
        answer(c, act, id, at, false);
    }

    /** `mission`: the sums were solved (a hard 2 ring takes no stop without them: a stop that comes by any other way opens the screen) */
    static void answer(Context c, String act, String id, long at, boolean mission) {
        answer(c, act, id, at, mission, 0);
    }

    /** `mins`: the 다시 알림 length picked on the screen (5, 10, 15 or 30; 0 = the alarm's own) */
    static void answer(Context c, String act, String id, long at, boolean mission, int mins) {
        answer(c, act, id, at, mission ? 1 : 0, mins);
    }

    /** `mission`: 1 = the sums, 2 = 비상 해제 (the 30 s hold); 0 = neither */
    static void answer(Context c, String act, String id, long at, int mission, int mins) {
        if (ringing && "snooze".equals(act) && curGuard) return;   // no 다시 알림: it rings on
        if (ringing && "stop".equals(act) && curHard == 2 && mission == 0) {
            try {
                c.startActivity(new Intent(c, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (RuntimeException ignored) { /* the full-screen notification shows it */ }
            return;
        }
        AlarmRing r = instance;
        if (r != null && ringing) {
            r.end(act, mission, mins);
            return;
        }
        final Context app = c.getApplicationContext();
        boolean mine = same(kept(app), id, at);   // a button left over from another ring does not end the watch of this one
        if (ringing) {   // a ring that only had its notification
            if (!curId.isEmpty()) { id = curId; at = curAt; }
            ringing = false;
            mine = true;
            changed();
        }
        if (mine) over(app);
        app.getSystemService(NotificationManager.class).cancel(NOTE_RING);
        if (id == null || id.isEmpty() || (id.equals(lastId) && Math.abs(at - lastAt) <= Alarms.SAME_MS)) return;
        lastId = id;
        lastAt = at;
        if (mine) AlarmTrace.log(app, "end", id, at, "act=" + act);
        boolean timer = isTimer(app, id);   // before complete() changes the view
        Alarms.complete(app, id, at, act, mission, mins);
        stopped(app, act, id, at, timer);
    }

    /** the ring's item is a timer (a timer's stop gets no notice about the next alarm) */
    private static boolean isTimer(Context app, String id) {
        Alarms.View v = Alarms.cached(app);
        Alarms.Item it = v == null ? null : v.find(id);
        return it != null && it.timer();
    }

    /** after 끄기 (the user's stop, not a timeout or a snooze): one notice says what rings next, and when some other alarm rings
     *  still today, 오늘 남은 알람 N개도 끄기 turns them all off (AlarmReceiver OFF: the same call as 오늘 끄기 in the list) */
    private static void stopped(Context app, String act, String id, long at, boolean timer) {
        if (!"stop".equals(act) || timer) return;
        try {
            Alarms.View v = Alarms.cached(app);
            if (v == null) return;
            long now = System.currentTimeMillis();
            Alarms.Fire next = Alarms.nextAlarm(v, now);
            int rest = 0;
            if (Alarms.offUntil(v, now) == 0) {   // already off today: nothing more to turn off
                long mid = Alarms.nextMidnight(now, v.offset);
                for (Alarms.Item it : v.items) {
                    if (it.id.equals(id) || !it.on || it.timer() || it.guard == 1) continue;   // a guard alarm rings through 오늘 끄기
                    long n = Alarms.nextRegular(it, v.offset, now);
                    if (n > 0 && n < mid) rest++;
                }
            }
            String when = next == null ? Tx.t("AQ_HEAD_NONE")
                    : Tx.t("AQ_NEXT_IS", ClockAlarms.dayText(next.at, v.offset, now),
                    android.text.format.DateFormat.getTimeFormat(app).format(new java.util.Date(next.at)));
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            Alarms.upcomingChannel(nm);   // the same channel: no second row in the phone's settings
            Notification.Builder b = new Notification.Builder(app, Alarms.CHANNEL_UPCOMING).setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(when).setAutoCancel(true).setOnlyAlertOnce(true).setTimeoutAfter(60000L);
            if (rest > 0) {
                Intent off = new Intent(app, AlarmReceiver.class).setAction(AlarmReceiver.OFF).putExtra("device", Account.device(app));
                b.addAction(Alarms.action(app, Tx.t("AQ_REST_OFF", rest), PendingIntent.getBroadcast(app, RC_REST, off,
                        PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
            }
            // the same id as a skip's or 오늘 끄기's answer: its pref says a notice of that kind is up, which this one replaces
            Account.cache(app).edit().putString("alarmsAnswer", "").apply();
            nm.notify(NOTE_AFTER, b.build());
        } catch (RuntimeException ignored) { /* notifications are off */ }
    }

    /** the view says the fire is gone while only the notification rings (no service, so no poll): it ends here (called after a read) */
    static void check(Context app) {
        if (!ringing || instance != null || curId.isEmpty()) return;
        Alarms.View v = Alarms.cached(app);
        Alarms.Fire f = Alarms.match(v, curId, curAt);
        if (f != null && f.item.phoneRings()) return;
        ringing = false;
        AlarmTrace.log(app, "end", curId, curAt, "act=elsewhere");
        over(app);
        app.getSystemService(NotificationManager.class).cancel(NOTE_RING);
        changed();
        Alarms.schedule(app);
    }

    /* ------------------------------------------------------------ the service */

    @Override public IBinder onBind(Intent i) { return null; }

    @Override
    public int onStartCommand(Intent in, int flags, int startId) {
        final String id = in == null ? null : in.getStringExtra("id");
        final long at = in == null ? 0 : in.getLongExtra("at", 0);
        Tx.init(this);
        channels(this);
        if (ringing && instance != null) {   // fire() does not start a second one; keeps the first ring's notification
            startForegroundNow(note(this, curLabel, curKind, curId, curAt, curSnz, curHard, curGuard));
            return START_NOT_STICKY;
        }
        Alarms.Fire f = Alarms.match(Alarms.cached(this), id, at);
        if (f != null && f.item.hard() && id != null && Alarms.handled(this, id, f.at)) f = null;   // answered meanwhile (a redelivered start)
        String label = f == null ? "" : Alarms.title(f.item);
        startForegroundNow(note(this, label, f == null ? "alarm" : f.item.kind, id == null ? "" : id, at, f == null ? 5 : f.item.snz,
                f == null ? 0 : f.item.hard, f != null && f.item.guard == 1));
        int restarts = 0;
        if (f != null) {
            JSONObject r = kept(this);
            restarts = same(r, f.item.id, f.at) ? r.optInt("n") + 1 : 0;
            if (restarts > MAX_RESTART && !f.item.hard()) {   // killed again and again: it is told as missed
                Alarms.missedCard(this, f.item, f.at);
                AlarmTrace.log(this, "end", f.item.id, f.at, "act=missed why=killed");
                f = null;
            }
        } else {
            AlarmTrace.log(this, "skip", id, at, "why=gone");
        }
        if (f == null) {   // gone between the fire and here
            JSONObject r = kept(this);
            if (!ringing && r != null && r.optString("id").equals(id)) over(this);
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
            Alarms.schedule(this);
            return START_NOT_STICKY;
        }
        instance = this;
        ringing = true;
        curId = f.item.id;
        curAt = f.at;
        curLabel = label;
        toneProblem = "";
        curKind = f.item.kind;
        curSnz = f.item.snz;
        curHard = f.item.hard;
        curGuard = f.item.guard == 1;
        rise = f.item.rise && !(curGuard && (f.item.chk > 0 || restarts > 0));   // a guard ring that comes back is loud at once
        AlarmRing.startId = "";   // (the parameter has the name too)
        keep(this, curId, curAt, restarts);
        watchRing(this, curId, curAt);
        startedAt = SystemClock.elapsedRealtime();
        PowerManager pm = getSystemService(PowerManager.class);
        if (pm != null) {
            lock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aimon:alarm");
            lock.setReferenceCounted(false);
            lock.acquire(f.item.hard() ? WAKE_HARD_MS : ALARM_MS + 30000L);   // a hard ring renews it at every poll
        }
        startSound();
        traceSound(tone, "default", restarts);
        traceVolume(this, curId, curAt);
        if (f.item.tone != null) startCustomTone(f.item.tone, curId, curAt);
        startVibration();
        if (!f.item.hard()) main.postDelayed(timeout, f.item.timer() ? TIMER_MS : ALARM_MS);
        main.postDelayed(poll, POLL_MS);
        if (Settings.canDrawOverlays(this)) {   // the pet's permission also lets the ring come in front at once
            try {
                startActivity(new Intent(this, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (RuntimeException ignored) { /* the notification's full-screen intent shows it */ }
        }
        changed();
        return START_REDELIVER_INTENT;   // killed while ringing: Android starts it again with this fire (it rings from the start, or ends if the view no longer has it)
    }

    private void startForegroundNow(Notification n) {
        try {
            startForeground(NOTE_RING, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        } catch (RuntimeException e) {
            android.util.Log.w("Aimon", "alarm foreground: " + e.getMessage());
        }
    }

    @Override
    public void onDestroy() {
        if (ringing && instance == this) AlarmTrace.log(this, "end", curId, curAt, "act=quit");   // Android stopped the service, nobody answered
        release();
        super.onDestroy();
    }

    /** the answer: stop / snooze / auto (nobody answered), or null when the view says it was ended elsewhere */
    private void end(String act) {
        end(act, 0, 0);
    }

    private void end(String act, int mission, int mins) {
        if (!ringing) return;
        final String id = curId;
        final long at = curAt;
        final boolean last = "auto".equals(act) && lastChance(id);
        lastId = id;
        lastAt = at;
        AlarmTrace.log(this, "end", id, at, "act=" + (act == null ? "elsewhere" : act));
        release();
        over(this);
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
        changed();
        final Context app = getApplicationContext();
        if (act != null) {
            boolean timer = isTimer(app, id);
            Alarms.complete(app, id, at, act, mission, mins);
            stopped(app, act, id, at, timer);
            if (last) {   // the third time nobody answered: the phone says it was missed
                Alarms.View v = Alarms.cached(app);
                Alarms.Item it = v == null ? null : v.find(id);
                if (it != null) Alarms.missedCard(app, it, at);
            }
        } else {
            Alarms.schedule(app);
        }
    }

    /** the unanswered ring that used up the last automatic snooze */
    private boolean lastChance(String id) {
        Alarms.View v = Alarms.cached(this);
        Alarms.Item it = v == null ? null : v.find(id);
        return it != null && it.autos >= Alarms.MAX_AUTO;
    }

    private void release() {
        ringing = false;
        instance = null;
        main.removeCallbacks(timeout);
        main.removeCallbacks(poll);
        main.removeCallbacks(louder);
        restoreVolume(this);
        if (tone != null) {
            try { tone.stop(); } catch (RuntimeException ignored) { /* never started */ }
            tone = null;
        }
        if (customTone != null) {
            customTone.stop();   // the writer thread releases the track
            customTone = null;
        }
        if (vibrator != null) {
            try { vibrator.cancel(); } catch (RuntimeException ignored) { /* gone */ }
            vibrator = null;
        }
        if (lock != null) {
            try { if (lock.isHeld()) lock.release(); } catch (RuntimeException ignored) { /* released */ }
            lock = null;
        }
    }

    private final Runnable timeout = () -> end("auto");

    /** every 3 s: has the ring been ended on another device? (the view no longer has this fire, or the alarm changed) */
    private final Runnable poll = new Runnable() {
        @Override public void run() {
            if (!ringing) return;
            main.postDelayed(this, POLL_MS);
            if (lock != null && curHard > 0) lock.acquire(WAKE_HARD_MS);   // a hard ring has no end of its own: the wake lock is renewed while it goes
            if (curGuard) liftVolume(AlarmRing.this, curHard, true);   // the volume keys pressed half asleep do not keep it down
            if (tone != null && customTone == null) {   // a sound that stopped by itself would leave the vibration only
                try { if (!tone.isPlaying()) tone.play(); } catch (RuntimeException ignored) { /* tried again in 3 s */ }
            }
            if (polling || AlarmBoot.locked(AlarmRing.this)) return;   // before the first unlock there is no account to read: it rings on its own plan
            polling = true;
            final Context app = getApplicationContext();
            final String id = curId;
            final long at = curAt;
            new Thread(() -> {
                Alarms.View v = null;
                try {
                    Alarms.flush(app);   // answers that wait go first (a snooze must reach the server before the read)
                    v = Alarms.fetch(app, 5000);
                } catch (Exception ignored) { /* offline: it rings on */ }
                final Alarms.View seen = v;
                main.post(() -> {
                    polling = false;
                    if (!ringing || seen == null || !id.equals(curId)) return;
                    Alarms.Fire f = Alarms.match(seen, id, at);
                    Alarms.Item now = seen.find(id);
                    if (f == null && now != null && now.hard() && now.phoneRings() && now.live > at) {   // a newer time of the same alarm went live: the ring goes on, it needs the newer answer
                        f = new Alarms.Fire(now, now.live);
                    }
                    if (f == null || !f.item.phoneRings()) end(null);
                    else {
                        final boolean moved = curAt != f.at || curHard != f.item.hard || curGuard != (f.item.guard == 1);
                        if (Math.abs(curAt - f.at) > Alarms.SAME_MS) {   // the newer time of the same alarm: this ring goes on as its own
                            AlarmTrace.log(app, "end", id, curAt, "act=moved");
                            AlarmTrace.awake(app, id, f.at, false);
                            AlarmTrace.log(app, "sound", id, f.at, "ok=1 kind=same hard=" + f.item.hard);
                            traceVolume(app, id, f.at);
                        }
                        curAt = f.at;   // the server's own time for this fire: the answer names it
                        if (moved) { JSONObject r = kept(app); keep(app, id, curAt, r == null ? 0 : Math.max(0, r.optInt("n"))); watchRing(app, id, curAt); }
                        if (curHard > 0 && !f.item.hard()) main.postDelayed(timeout, f.item.timer() ? TIMER_MS : ALARM_MS);   // made a normal alarm while it rings
                        if (curHard == 0 && f.item.hard()) main.removeCallbacks(timeout);                                       // made a hard one
                        curHard = f.item.hard;
                        curGuard = f.item.guard == 1;
                        if (moved) changed();   // the screen shows the sums or the slide by these
                    }
                });
            }, "aimon-alarm-watch").start();
        }
    };

    /* ------------------------------------------------------------ sound and vibration */

    private final Runnable louder = new Runnable() {
        @Override public void run() {
            if (!ringing || (tone == null && customTone == null)) return;
            float k = Math.min(1f, (SystemClock.elapsedRealtime() - startedAt) / (float) RISE_MS);
            try {
                if (customTone != null) customTone.setVolume(0.2f + 0.8f * k);
                else if (tone != null) tone.setVolume(0.2f + 0.8f * k);
            } catch (RuntimeException ignored) { return; }
            if (k < 1f) main.postDelayed(this, 1000);
        }
    };

    private void startSound() {
        AudioAttributes aa = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build();
        liftVolume(this, curHard, curGuard);
        startRingtone(aa);
    }

    /** The system alarm sound, looping (the ring's default voice, and where a dead custom voice falls back to). */
    private void startRingtone(AudioAttributes aa) {
        try {
            Uri uri = alarmTone(this);
            tone = uri == null ? null : RingtoneManager.getRingtone(this, uri);
            if (tone != null) {
                tone.setAudioAttributes(aa);
                tone.setLooping(true);
                tone.setVolume(rise ? 0.2f : 1f);
                tone.play();
                if (rise) main.postDelayed(louder, 1000);
            }
            if (tone == null || !tone.isPlaying()) {   // the chosen sound is gone, broken or on storage that is still locked: the system's own
                if (tone != null) { try { tone.stop(); } catch (RuntimeException ignored) { /* never started */ } }
                tone = RingtoneManager.getRingtone(this, Settings.System.DEFAULT_ALARM_ALERT_URI);
                if (tone == null) tone = RingtoneManager.getRingtone(this, Settings.System.DEFAULT_NOTIFICATION_URI);
                if (tone != null) {
                    tone.setAudioAttributes(aa);
                    tone.setLooping(true);
                    tone.setVolume(rise ? 0.2f : 1f);
                    tone.play();
                    if (rise) main.postDelayed(louder, 1000);
                }
            }
        } catch (RuntimeException e) {
            tone = null;
        }
    }

    /** Decode without holding up the alarm: the system tone rings until a ready custom segment replaces it. The segment loops through
     *  a small streamed track (AlarmToneLoop); if its voice dies later, the default sound comes back and the card says why. */
    private void startCustomTone(Alarms.TonePart part, String id, long at) {
        final Context app = getApplicationContext();
        final long ringStarted = startedAt;
        new Thread(() -> {
            AlarmToneLoop loop = null;
            try {
                java.io.File file = AlarmToneCache.file(app, part.key);
                if (!file.isFile()) throw new java.io.IOException("Tone is not cached");
                AlarmToneDecode.Pcm pcm = AlarmToneDecode.decode(file, part.start, part.end);
                final AlarmToneLoop[] self = {null};
                loop = AlarmToneLoop.create(pcm, () -> toneDied(self[0], ringStarted));
                self[0] = loop;
                final AlarmToneLoop ready = loop;
                loop = null;
                main.post(() -> {
                    if (!ringing || !id.equals(curId) || Math.abs(at - curAt) > Alarms.SAME_MS || startedAt != ringStarted || instance != this) { ready.stop(); return; }
                    try {
                        float k = rise ? Math.min(1f, (SystemClock.elapsedRealtime() - startedAt) / (float) RISE_MS) : 1f;
                        ready.start(rise ? 0.2f + 0.8f * k : 1f);
                        if (tone != null) { try { tone.stop(); } catch (RuntimeException ignored) { } tone = null; }
                        customTone = ready;
                        AlarmTrace.log(app, "sound", id, at, "ok=1 kind=tone hard=" + curHard);
                        main.removeCallbacks(louder);
                        if (rise && k < 1f) main.postDelayed(louder, 1000);
                    } catch (RuntimeException e) {
                        ready.stop();
                        toneProblem = Tx.t("CK_TONE_FALLBACK");
                        changed();
                    }
                });
            } catch (Exception | OutOfMemoryError ignored) {
                main.post(() -> {
                    if (ringing && id.equals(curId) && startedAt == ringStarted && instance == this) {
                        toneProblem = Tx.t("CK_TONE_FALLBACK");
                        changed();
                    }
                });
            } finally {
                if (loop != null) loop.stop();
            }
        }, "aimon-alarm-tone").start();
    }

    /** The custom voice failed while it rang (main thread): back to the default sound, and the card says why. */
    private void toneDied(AlarmToneLoop dead, long ringStarted) {
        if (dead == null || !ringing || instance != this || startedAt != ringStarted || customTone != dead) return;
        customTone = null;
        toneProblem = Tx.t("CK_TONE_FALLBACK");
        startRingtone(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
        traceSound(tone, "fallback", 0);
        changed();
    }

    /** the trail's `sound`: what the player says of itself right after play() */
    private void traceSound(Ringtone r, String kind, int restarts) {
        final int hard = curHard;
        AlarmTrace.log(this, "sound", curId, curAt, () -> "ok=" + (r != null && r.isPlaying() ? 1 : 0) + " kind=" + kind + " hard=" + hard
                + (restarts > 0 ? " again=" + restarts : ""));
    }

    /** the trail's `volume`, after liftVolume: a ring at 0 or under Do Not Disturb's total silence (dnd=3) is not heard */
    private static void traceVolume(Context app, String id, long at) {
        AlarmTrace.log(app, "volume", id, at, () -> {
            AudioManager am = app.getSystemService(AudioManager.class);
            int max = Math.max(1, am.getStreamMaxVolume(AudioManager.STREAM_ALARM));
            return "pct=" + am.getStreamVolume(AudioManager.STREAM_ALARM) * 100 / max + " mute=" + (am.isStreamMute(AudioManager.STREAM_ALARM) ? 1 : 0)
                    + " dnd=" + app.getSystemService(NotificationManager.class).getCurrentInterruptionFilter();
        });
    }

    @SuppressWarnings("deprecation")   // vibrate(effect, AudioAttributes) is the form every level from 26 has
    private void startVibration() {
        try {
            vibrator = getSystemService(Vibrator.class);
            if (vibrator != null && vibrator.hasVibrator()) {
                AudioAttributes aa = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM).build();
                vibrator.vibrate(VibrationEffect.createWaveform(new long[]{0, 700, 500}, 0), aa);
            }
        } catch (RuntimeException ignored) { /* no vibrator */ }
    }

    static Uri alarmTone(Context c) {
        Uri tone = RingtoneManager.getActualDefaultRingtoneUri(c, RingtoneManager.TYPE_ALARM);
        if (tone == null) tone = RingtoneManager.getActualDefaultRingtoneUri(c, RingtoneManager.TYPE_RINGTONE);
        if (tone == null) tone = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_NOTIFICATION);
        return tone;
    }

    /* ------------------------------------------------------------ notification */

    /** the quiet channel (this service makes the sound) and the loud one (the notification itself loops the sound when no service can) */
    static void channels(Context c) {
        NotificationManager nm = c.getSystemService(NotificationManager.class);
        NotificationChannel quiet = new NotificationChannel(CHANNEL, Tx.t("AL_CHANNEL"), NotificationManager.IMPORTANCE_HIGH);
        quiet.setSound(null, null);
        quiet.enableVibration(false);
        quiet.setShowBadge(false);
        quiet.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
        nm.createNotificationChannel(quiet);
        NotificationChannel loud = new NotificationChannel(CHANNEL_LOUD, Tx.t("AL_CHANNEL_LOUD"), NotificationManager.IMPORTANCE_HIGH);
        loud.setSound(alarmTone(c), new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
        loud.enableVibration(true);
        loud.setVibrationPattern(new long[]{0, 700, 500});
        loud.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
        nm.createNotificationChannel(loud);
    }

    private static PendingIntent broadcast(Context c, int code, String action, String id, long at) {
        Intent i = new Intent(c, AlarmReceiver.class).setAction(action).putExtra("id", id).putExtra("at", at);
        return PendingIntent.getBroadcast(c, code, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private static Notification.Builder builder(Context c, String channel, String label, String kind, String id, long at, int snz, int hard, boolean guard) {
        PendingIntent open = PendingIntent.getActivity(c, 7423, new Intent(c, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        boolean timer = "timer".equals(kind);
        Notification.Builder b = new Notification.Builder(c, channel)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle(!label.isEmpty() ? label : timer ? Tx.t("AL_TIMER") : Tx.t("B_ALARM"))
                .setContentText(timer ? Tx.t("AL_TIMER_DONE") : Tx.t("AL_RINGING"))
                .setCategory(Notification.CATEGORY_ALARM)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setOngoing(true)
                .setAutoCancel(false)
                .setContentIntent(open)
                .setFullScreenIntent(open, true);
        if (!timer && !guard) b.addAction(Alarms.action(c, Tx.t("AL_SNOOZE", snz), broadcast(c, 7421, AlarmReceiver.SNOOZE, id, at)));
        if (hard > 0) {   // a hard alarm is stopped on its own screen (the sums of a hard 2, the slide when it is on)
            b.addAction(Alarms.action(c, Tx.t("AL_STOP_OPEN"), PendingIntent.getActivity(c, 7424,
                    new Intent(c, AlarmActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)));
        } else {
            b.addAction(Alarms.action(c, Tx.t("AL_STOP"), broadcast(c, 7422, AlarmReceiver.STOP, id, at)));
        }
        return b;
    }

    private static Notification note(Context c, String label, String kind, String id, long at, int snz, int hard, boolean guard) {
        return builder(c, CHANNEL, label, kind, id, at, snz, hard, guard).build();
    }

    /** no foreground service could start: the notification rings by itself (its channel's alarm sound, repeating until answered) */
    private static boolean loudNotification(Context app, Alarms.Item it, long at) {
        try {
            channels(app);
            Notification.Builder b = builder(app, CHANNEL_LOUD, Alarms.title(it), it.kind, it.id, at, it.snz, it.hard, it.guard == 1);
            if (!it.hard()) b.setTimeoutAfter(it.timer() ? TIMER_MS : ALARM_MS);   // a hard alarm has no end of its own
            Notification n = b.build();
            n.flags |= Notification.FLAG_INSISTENT;
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            nm.notify(NOTE_RING, n);
            return nm.areNotificationsEnabled();   // switched off: posted, but neither seen nor heard
        } catch (RuntimeException e) {
            android.util.Log.w("Aimon", "alarm not shown: " + e.getMessage());
            return false;
        }
    }
}
