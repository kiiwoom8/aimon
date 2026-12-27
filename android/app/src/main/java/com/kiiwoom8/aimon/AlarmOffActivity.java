package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.os.Bundle;

/* 오늘 알람 끄기 from the launcher's long press (AlarmShortcuts, docs/ALARM_QUIET.md 24): the same switch as the quick settings tile,
   with no window. The answer is the notification Alarms.offToday posts; this activity only hands the switch over and ends. */
public class AlarmOffActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        final Context app = getApplicationContext();
        Tx.init(app);
        new Thread(() -> Alarms.toggleToday(app), "aimon-alarm-off-shortcut").start();
        finish();
    }
}
