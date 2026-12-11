package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.provider.Settings;

/* 이 페이지 추가, the first press: what the accessibility service reads and what it does not, then Android's accessibility
   screen (the service is in the GitHub build only; the Play build never shows this). 나중에 uses the
   copied address now and asks again after a week; a tap outside only closes it. */
public final class PageAccessActivity extends Activity {
    private static final String PREF = "pageaccess", LATER = "later";
    private static final long WEEK = 7L * 24 * 3600 * 1000;

    /** true while a 나중에 less than a week old stands */
    static boolean postponed(Context c) {
        long t = c.getSharedPreferences(PREF, Context.MODE_PRIVATE).getLong(LATER, 0);
        return t != 0 && System.currentTimeMillis() - t < WEEK;
    }

    static void start(Context c) {
        c.startActivity(new Intent(c, PageAccessActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        new AlertDialog.Builder(this, android.R.style.Theme_Material_Light_Dialog_Alert)
            .setTitle(Tx.t("PA_TITLE")).setMessage(Tx.t("PA_BODY"))
            .setPositiveButton(Tx.t("PA_OPEN"), (d, w) -> {
                try {
                    startActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS));
                } catch (RuntimeException e) {
                    startActivity(new Intent(Settings.ACTION_SETTINGS));
                }
                finish();
            })
            .setNegativeButton(Tx.t("PA_LATER"), (d, w) -> {
                getSharedPreferences(PREF, Context.MODE_PRIVATE).edit().putLong(LATER, System.currentTimeMillis()).apply();
                finish();
                AddPageActivity.startClipboard(getApplicationContext());
            })
            .setOnCancelListener(d -> finish())
            .show();
    }
}
