package com.kiiwoom8.aimon;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.provider.Settings;

/** Tailmon starts again after a reboot and after Aimon updated itself, if her toggle is on (docs/ANDROID.md). */
public class TailmonBoot extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent i) {
        String a = i.getAction();
        if (!Intent.ACTION_BOOT_COMPLETED.equals(a) && !Intent.ACTION_MY_PACKAGE_REPLACED.equals(a)) return;
        if (!TailmonService.enabled(c) || !Settings.canDrawOverlays(c) || !Account.signedIn(c)) return;   // on by default: only with the permission and a sign-in
        try {
            TailmonService.start(c, TailmonService.START);
        } catch (Exception ignored) {
            // a start Android refuses here is retried when Aimon is opened
        }
    }
}
