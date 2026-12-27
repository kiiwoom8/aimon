package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

/* 오늘 알람 끄기 from the launcher's long press (AlarmShortcuts, docs/ALARM_QUIET.md 24): it only turns the alarms off (Alarms.offTodayOnly),
   with no window. The answer is the notification Alarms.offToday posts, and a toast says the same words, so it shows even with
   notifications denied. This activity hands the switch over and ends. */
public class AlarmOffActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        final Context app = getApplicationContext();
        Tx.init(app);
        new Thread(() -> say(app, Alarms.offTodayOnly(app).title), "aimon-alarm-off-shortcut").start();
        finish();
    }

    /** a short toast with the words of the answer, on the UI thread (the tile and this activity use it) */
    static void say(Context app, String text) {
        new Handler(Looper.getMainLooper()).post(() -> Toast.makeText(app, text, Toast.LENGTH_LONG).show());
    }
}
