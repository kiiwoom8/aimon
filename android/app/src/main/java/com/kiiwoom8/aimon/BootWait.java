package com.kiiwoom8.aimon;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.UserManager;
import android.provider.Settings;

import androidx.core.content.ContextCompat;

/* Aimon at the first unlock, not at BOOT_COMPLETED (docs/ANDROID.md "Start with the phone"). BOOT_COMPLETED comes only after the first
   unlock and on a busy phone seconds or minutes later. LOCKED_BOOT_COMPLETED comes first, while the credential storage is still locked,
   so AlarmReceiver (directBootAware) asks `onLockedBoot`: the three things that decide a boot start (the pet switched on, 폰을 켜면
   자동 실행, the sign-in) are read from a copy in device-protected storage ("boot-start", kept by `mirror` wherever one changes and at
   every TailmonService start). If a start is wanted and the overlay permission holds, this foreground service (directBootAware,
   specialUse: not on Android 15's list of types a boot broadcast may not start) waits for ACTION_USER_UNLOCKED, checks the real
   conditions as TailmonBoot does, starts TailmonService and stops. After 30 minutes it gives up; TailmonBoot's BOOT_COMPLETED stays the
   fallback, and a second start of TailmonService is harmless (onStartCommand only reads the state again). */
public class BootWait extends Service {
    private static final String CHANNEL = "bootwait";
    private static final int NOTE_ID = 7302;
    private static final long GIVE_UP_MS = 30 * 60000L;

    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean registered, done;
    private final BroadcastReceiver unlock = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) { finish(); }
    };

    /** the copy of the boot flags that is readable before the first unlock */
    private static SharedPreferences copy(Context c) {
        Context app = c.getApplicationContext() == null ? c : c.getApplicationContext();
        Context d = app.isDeviceProtectedStorage() ? app : app.createDeviceProtectedStorageContext();
        return d.getSharedPreferences("boot-start", Context.MODE_PRIVATE);
    }

    /** Write the copy from the real settings. Called wherever the pet switch, 자동 실행 or the sign-in changes; while the storage is locked
     *  the real settings cannot be read, so it does nothing then. */
    static void mirror(Context c) {
        try {
            if (AlarmBoot.locked(c)) return;
            copy(c).edit().putBoolean("on", TailmonService.enabled(c)).putBoolean("boot", TailmonService.bootStart(c))
                    .putBoolean("in", Account.signedIn(c)).apply();
        } catch (RuntimeException ignored) {
            // the next change or start writes it again
        }
    }

    private static boolean wanted(Context c) {
        SharedPreferences p = copy(c);
        return p.getBoolean("on", false) && p.getBoolean("boot", true) && p.getBoolean("in", false) && Settings.canDrawOverlays(c);
    }

    /** LOCKED_BOOT_COMPLETED (AlarmReceiver): start the pet now if the user is unlocked already, else wait for the unlock */
    static void onLockedBoot(Context c) {
        try {
            if (!wanted(c)) return;
            UserManager um = c.getSystemService(UserManager.class);
            if (um != null && um.isUserUnlocked()) {
                if (TailmonService.enabled(c) && Account.signedIn(c) && TailmonService.bootStart(c)) TailmonService.start(c, TailmonService.START);
                return;
            }
            ContextCompat.startForegroundService(c, new Intent(c, BootWait.class));
        } catch (Exception ignored) {
            // BOOT_COMPLETED is the fallback (TailmonBoot)
        }
    }

    @Override
    public int onStartCommand(Intent in, int flags, int startId) {
        if (registered) return START_NOT_STICKY;
        try {
            Tx.init(this);
            NotificationManager nm = getSystemService(NotificationManager.class);
            nm.createNotificationChannel(new NotificationChannel(CHANNEL, Tx.t("BW_CHANNEL"), NotificationManager.IMPORTANCE_LOW));
            Notification n = new Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.ic_tailmon)
                    .setContentTitle(Tx.t("AIMON")).setContentText(Tx.t("BW_TEXT")).setShowWhen(false).build();
            if (Build.VERSION.SDK_INT >= 34) startForeground(NOTE_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            else startForeground(NOTE_ID, n);
        } catch (Exception e) {
            stopSelf();
            return START_NOT_STICKY;
        }
        registered = true;
        registerReceiver(unlock, new IntentFilter(Intent.ACTION_USER_UNLOCKED));
        UserManager um = getSystemService(UserManager.class);
        if (um != null && um.isUserUnlocked()) { finish(); return START_NOT_STICKY; }   // unlocked between the check and the register
        main.postDelayed(this::stopSelf, GIVE_UP_MS);
        return START_NOT_STICKY;
    }

    private void finish() {
        if (done) return;
        done = true;
        try {
            // the same conditions as TailmonBoot, now with the credential storage
            if (TailmonService.enabled(this) && Settings.canDrawOverlays(this) && Account.signedIn(this) && TailmonService.bootStart(this))
                TailmonService.start(this, TailmonService.START);
        } catch (Exception ignored) {
            // BOOT_COMPLETED retries
        }
        stopSelf();
    }

    @Override
    public void onDestroy() {
        main.removeCallbacksAndMessages(null);
        if (registered) try { unregisterReceiver(unlock); } catch (Exception ignored) {}
        super.onDestroy();
    }

    @Override public IBinder onBind(Intent i) { return null; }
}
