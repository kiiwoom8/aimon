package com.kiiwoom8.aimon;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/* Where the alarm module is woken (docs/ANDROID.md "알람"): AlarmManager's setAlarmClock (FIRE: it is time), the hourly read of the
   view (REFRESH), the phone's own clock changing (the server's time offset is kept with the view), and the buttons of the
   ringing notification (STOP, SNOOZE), LOCKED_BOOT_COMPLETED (before the first unlock after a reboot, AlarmBoot; this receiver, AlarmRing and
   AlarmActivity are directBootAware), the wake for the upcoming notice (UPCOMING) and its 지금 끄기 (SKIP) and the 되돌리기 of that (UNSKIP), 오늘 끄기 (OFF: every alarm quiet until 0:00) and its 되돌리기 (ON). Registered in the manifest, so it works with the pet switched off and after a reboot
   (TailmonBoot also sets AlarmManager again at boot). Nothing slow runs here: a network read goes to a worker thread under
   goAsync, kept short because a receiver may run about ten seconds. */
public class AlarmReceiver extends BroadcastReceiver {
    static final String FIRE = "com.kiiwoom8.aimon.ALARM_FIRE", REFRESH = "com.kiiwoom8.aimon.ALARM_REFRESH";
    static final String UPCOMING = "com.kiiwoom8.aimon.ALARM_UPCOMING", SKIP = "com.kiiwoom8.aimon.ALARM_SKIP", UNSKIP = "com.kiiwoom8.aimon.ALARM_UNSKIP";
    static final String OFF = "com.kiiwoom8.aimon.ALARM_OFF", ON = "com.kiiwoom8.aimon.ALARM_ON";   // 오늘 끄기 and its 되돌리기
    static final String STOP = "com.kiiwoom8.aimon.ALARM_STOP", SNOOZE = "com.kiiwoom8.aimon.ALARM_SNOOZE";
    static final String SNZ_STOP = "com.kiiwoom8.aimon.ALARM_SNZ_STOP";   // 지금 끄기 on the notice of a waiting 다시 알림
    static final String WATCH = "com.kiiwoom8.aimon.ALARM_WATCH", TIMEOUT = "com.kiiwoom8.aimon.ALARM_TIMEOUT";
    static final String CHECK = "com.kiiwoom8.aimon.ALARM_CHECK", AWAKE = "com.kiiwoom8.aimon.ALARM_AWAKE";

    @Override
    public void onReceive(final Context c, Intent i) {
        String a = i == null ? null : i.getAction();
        if (a == null) return;
        final Context app = c.getApplicationContext();
        switch (a) {
            case FIRE:
                AlarmRing.fire(app, i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case UPCOMING:
                Tx.init(app);
                Alarms.showUpcoming(app, i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case SKIP: {
                final String id = i.getStringExtra("id");
                final long at = i.getLongExtra("at", 0);
                final String device = i.getStringExtra("device");
                final PendingResult pending = goAsync();
                new Thread(() -> {
                    try {
                        Tx.init(app);
                        Alarms.skipNotice(app, id, at, device);
                    } finally {
                        pending.finish();
                    }
                }, "aimon-alarm-skip").start();
                break;
            }
            case UNSKIP: {   // 되돌리기 on the answer of 지금 끄기
                final String id = i.getStringExtra("id");
                final long at = i.getLongExtra("at", 0);
                final boolean once = i.getBooleanExtra("once", false);
                final String device = i.getStringExtra("device");
                final PendingResult pending = goAsync();
                new Thread(() -> {
                    try {
                        Tx.init(app);
                        Alarms.unskip(app, id, at, once, device);
                    } finally {
                        pending.finish();
                    }
                }, "aimon-alarm-unskip").start();
                break;
            }
            case OFF:
            case ON: {   // 오늘 끄기 on the notice, and 되돌리기 on its answer
                final boolean on = OFF.equals(a);
                final String device = i.getStringExtra("device");
                final PendingResult pending = goAsync();
                new Thread(() -> {
                    try {
                        Tx.init(app);
                        Alarms.offToday(app, on, device);
                    } finally {
                        pending.finish();
                    }
                }, "aimon-alarm-off").start();
                break;
            }
            case WATCH:   // the watchdog of a ring (AlarmRing): still going, or killed
                AlarmRing.watchdog(app, i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case TIMEOUT:   // the time of a ring that only has its notification
                Tx.init(app);
                AlarmRing.timedOut(app, i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case CHECK:   // 잠결 끄기 방지: an awake check opens now (schedule asks 일어났어요?)
                Tx.init(app);
                Alarms.schedule(app);
                break;
            case AWAKE:   // 깼어요 on that notice
                Tx.init(app);
                Alarms.awake(app, i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case SNZ_STOP:
                Tx.init(app);
                Alarms.snoozeStop(app, i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case STOP:
            case SNOOZE:
                AlarmRing.answer(app, STOP.equals(a) ? "stop" : "snooze", i.getStringExtra("id"), i.getLongExtra("at", 0));
                break;
            case Intent.ACTION_LOCKED_BOOT_COMPLETED: {   // the first broadcast after a reboot, before the first unlock: AlarmManager is empty. Only the alarm is set
                // (from the copy of AlarmBoot): Android 15 refuses a mediaPlayback service from a boot broadcast, the ring starts from that alarm's FIRE
                AlarmTrace.boot(app);
                Alarms.schedule(app);
                BootWait.onLockedBoot(app);   // and the pet, at the first unlock (BootWait)
                break;
            }
            case REFRESH:
            case Intent.ACTION_TIME_CHANGED:
            case Intent.ACTION_TIMEZONE_CHANGED: {
                final PendingResult pending = goAsync();
                new Thread(() -> {
                    try {
                        Alarms.refresh(app, 8000);
                    } finally {
                        pending.finish();
                    }
                }, "aimon-alarm-read").start();
                break;
            }
            default:
                break;
        }
    }
}
