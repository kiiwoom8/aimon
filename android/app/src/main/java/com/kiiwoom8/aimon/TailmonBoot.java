package com.kiiwoom8.aimon;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.provider.Settings;

/** Sets the alarms again, then: Tailmon starts with the phone (if 설정 → 이 폰 → 폰을 켜면 자동 실행 is on, the default) and again after Aimon updated
 *  itself, if her toggle is on (docs/ANDROID.md). */
public class TailmonBoot extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent i) {
        String a = i.getAction();
        if (!Intent.ACTION_BOOT_COMPLETED.equals(a) && !Intent.ACTION_MY_PACKAGE_REPLACED.equals(a)) return;
        // 알람 first, whatever the pet does: a reboot or an update clears AlarmManager, so it is set again from the kept view
        // (Alarms.schedule needs no network) and the view is read again in the background (docs/ANDROID.md "알람")
        try {
            Alarms.schedule(c);
            Alarms.refreshAsync(c);
            CalRemind.schedule(c);   // 달력's reminders: AlarmManager forgot them too
            CalRemind.refreshAsync(c);
        } catch (RuntimeException ignored) {
            // the next time Aimon is opened sets it again
        }
        if (!TailmonService.enabled(c) || !Settings.canDrawOverlays(c) || !Account.signedIn(c)) return;   // on by default: only with the permission and a sign-in
        if (Intent.ACTION_BOOT_COMPLETED.equals(a) && !TailmonService.bootStart(c)) return;   // the user turned 자동 실행 off
        try {
            TailmonService.start(c, TailmonService.START);
        } catch (Exception ignored) {
            // a start Android refuses here is retried when Aimon is opened
        }
    }
}
