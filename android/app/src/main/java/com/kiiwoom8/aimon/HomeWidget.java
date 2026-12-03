package com.kiiwoom8.aimon;

import android.app.PendingIntent;
import android.appwidget.AppWidgetManager;
import android.appwidget.AppWidgetProvider;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.widget.RemoteViews;

import java.io.File;
import java.io.FileOutputStream;

/* The Aimon home-screen widget (Kim 2026-12-03: "widget doesn't show just like other widget apps on android"): added
   from the launcher's widget list like any other widget app's, it stays on the home screen whatever the pet does. It
   shows the active Aimon's standing drawing (TailmonBrain.still, her own picture; the bundled one before the first) on
   the summon orb's dark glass, her name and level with the EXP bar (Kim 2026-12-04, pet ideas) and a line for where she
   is and what she does: "여기 있어요" or "자고 있어요" on this phone, "PC 이름에 있어요" / "PC 이름에서 자고 있어요" on another
   device, "이 폰으로 소환" with nobody. A tap summons her here (TailmonService.summon, as the floating orb and the app's
   소환 do). TailmonService.refreshHomeWidget keeps it current (the long poll's exp moves the bar); the picture and the
   text are kept for updates while the service is off. */
public class HomeWidget extends AppWidgetProvider {
    static final String TAP = "com.kiiwoom8.aimon.HOME_WIDGET_SUMMON";
    private static final String PIC = "home_widget.png";
    private static final int PIC_MAX = 256;   // px: RemoteViews bitmaps travel through binder, keep them small

    private static String lastKey;
    private static String lastForm = "";

    @Override
    public void onUpdate(Context c, AppWidgetManager m, int[] ids) {
        push(c, m, ids);
    }

    @Override
    public void onReceive(Context c, Intent i) {
        if (TAP.equals(i.getAction())) {
            // a widget tap may start the foreground service (an exemption for user interaction with a widget)
            try { TailmonService.summon(c); } catch (Exception ignored) { /* Android refused: opening Aimon starts it */ }
            return;
        }
        super.onReceive(c, i);
    }

    /** a new standing drawing is wanted for this form (TailmonService draws one only then) */
    static boolean wants(String form) { return form != null && !form.equals(lastForm); }

    /** from TailmonService: state = the line under the bar; name and level (0 = unknown: hidden); into / need = the EXP
     *  bar (into < 0 = unknown: hidden); still = the active form's standing drawing (null: keep) */
    static void refresh(Context c, String state, String name, int level, int into, int need, Bitmap still, String form) {
        boolean newPic = still != null && form != null && !form.equals(lastForm);
        String key = state + "|" + name + "|" + level + "|" + into + "|" + need;
        if (key.equals(lastKey) && !newPic) return;
        lastKey = key;
        if (newPic) { lastForm = form; save(c, still); }
        c.getSharedPreferences("home_widget", Context.MODE_PRIVATE).edit().putString("state", state).putString("name", name)
                .putInt("level", level).putInt("into", into).putInt("need", need).apply();
        AppWidgetManager m = AppWidgetManager.getInstance(c);
        int[] ids = m.getAppWidgetIds(new ComponentName(c, HomeWidget.class));
        if (ids != null && ids.length > 0) push(c, m, ids);
    }

    private static void push(Context c, AppWidgetManager m, int[] ids) {
        android.content.SharedPreferences p = c.getSharedPreferences("home_widget", Context.MODE_PRIVATE);
        Tx.init(c);
        String state = p.getString("state", Tx.t("W_SUMMON")), name = p.getString("name", "");
        int level = p.getInt("level", 0), into = p.getInt("into", -1), need = Math.max(1, p.getInt("need", 1));
        RemoteViews v = new RemoteViews(c.getPackageName(), R.layout.aimon_home_widget);
        Bitmap pic = load(c);
        if (pic != null) v.setImageViewBitmap(R.id.home_widget_pic, pic);
        else v.setImageViewResource(R.id.home_widget_pic, R.drawable.tailmon_still);
        v.setTextViewText(R.id.home_widget_label, state);
        v.setTextViewText(R.id.home_widget_name, (name.isEmpty() ? Tx.t("AIMON") : name) + (level > 0 ? " Lv." + level : ""));
        v.setViewVisibility(R.id.home_widget_exp, into >= 0 ? android.view.View.VISIBLE : android.view.View.GONE);
        if (into >= 0) v.setProgressBar(R.id.home_widget_exp, need, Math.min(into, need), false);
        Intent tap = new Intent(c, HomeWidget.class).setAction(TAP);
        v.setOnClickPendingIntent(R.id.home_widget_root,
                PendingIntent.getBroadcast(c, 0, tap, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
        m.updateAppWidget(ids, v);
    }

    private static void save(Context c, Bitmap b) {
        try {
            float k = Math.min(1f, PIC_MAX / (float) Math.max(b.getWidth(), b.getHeight()));
            Bitmap s = k < 1f ? Bitmap.createScaledBitmap(b, Math.max(1, Math.round(b.getWidth() * k)),
                    Math.max(1, Math.round(b.getHeight() * k)), true) : b;
            File tmp = new File(c.getFilesDir(), PIC + ".tmp");
            try (FileOutputStream out = new FileOutputStream(tmp)) { s.compress(Bitmap.CompressFormat.PNG, 100, out); }
            if (!tmp.renameTo(new File(c.getFilesDir(), PIC))) tmp.delete();
        } catch (Exception ignored) {
            // the bundled drawing stays
        }
    }

    private static Bitmap load(Context c) {
        File f = new File(c.getFilesDir(), PIC);
        return f.exists() ? BitmapFactory.decodeFile(f.getPath()) : null;
    }
}
