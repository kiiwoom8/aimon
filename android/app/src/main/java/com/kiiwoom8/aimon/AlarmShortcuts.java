package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.drawable.Icon;

import java.util.Arrays;

/* The launcher's long press on the app icon (docs/ALARM_QUIET.md 24): 알람 opens the alarm section of MainActivity (as the notice's
   지금 끄기 sheet does), and 오늘 알람 끄기 runs AlarmOffActivity. Dynamic shortcuts: their words come from Tx, in the phone's language. */
final class AlarmShortcuts {
    private AlarmShortcuts() {}

    /** publishes the two shortcuts; called when the app starts (a failure only means no shortcuts) */
    static void publish(Context c) {
        ShortcutManager sm = c.getSystemService(ShortcutManager.class);
        if (sm == null) return;
        try {
            Intent alarm = new Intent(c, MainActivity.class).setAction(Intent.ACTION_VIEW).putExtra("page", "").putExtra("section", "alarm");
            Intent off = new Intent(c, AlarmOffActivity.class).setAction(Intent.ACTION_VIEW);
            Icon icon = Icon.createWithResource(c, R.drawable.ic_tailmon);
            sm.setDynamicShortcuts(Arrays.asList(
                    new ShortcutInfo.Builder(c, "alarm").setShortLabel(Tx.t("CK_TITLE")).setLongLabel(Tx.t("CK_TITLE")).setIcon(icon).setIntent(alarm).build(),
                    new ShortcutInfo.Builder(c, "alarm_off").setShortLabel(Tx.t("AQ_TILE")).setLongLabel(Tx.t("AQ_TILE")).setIcon(icon).setIntent(off).build()));
        } catch (RuntimeException ignored) { /* no shortcuts: the app still runs */ }
    }
}
