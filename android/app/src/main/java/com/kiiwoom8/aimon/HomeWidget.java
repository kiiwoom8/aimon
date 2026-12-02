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
   the summon orb's dark glass, and "이 폰으로 소환" while she is on another device, parked or with nobody, "여기 있어요"
   while she is on this phone. A tap summons her here (TailmonService.summon, as the floating orb and the app's 소환 do).
   TailmonService.refreshWidget keeps it current; the picture is kept in a file for updates while the service is off. */
public class HomeWidget extends AppWidgetProvider {
    static final String TAP = "com.kiiwoom8.aimon.HOME_WIDGET_SUMMON";
    private static final String PIC = "home_widget.png";
    private static final int PIC_MAX = 256;   // px: RemoteViews bitmaps travel through binder, keep them small

    private static Boolean lastHere;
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

    /** from TailmonService: here = she is on this phone; still = the active form's standing drawing (null: keep) */
    static void refresh(Context c, boolean here, Bitmap still, String form) {
        boolean newPic = still != null && form != null && !form.equals(lastForm);
        if (lastHere != null && lastHere == here && !newPic) return;
        lastHere = here;
        if (newPic) { lastForm = form; save(c, still); }
        c.getSharedPreferences("home_widget", Context.MODE_PRIVATE).edit().putBoolean("here", here).apply();
        AppWidgetManager m = AppWidgetManager.getInstance(c);
        int[] ids = m.getAppWidgetIds(new ComponentName(c, HomeWidget.class));
        if (ids != null && ids.length > 0) push(c, m, ids);
    }

    private static void push(Context c, AppWidgetManager m, int[] ids) {
        boolean here = c.getSharedPreferences("home_widget", Context.MODE_PRIVATE).getBoolean("here", false);
        RemoteViews v = new RemoteViews(c.getPackageName(), R.layout.aimon_home_widget);
        Bitmap pic = load(c);
        if (pic != null) v.setImageViewBitmap(R.id.home_widget_pic, pic);
        else v.setImageViewResource(R.id.home_widget_pic, R.drawable.tailmon_still);
        v.setTextViewText(R.id.home_widget_label, here ? "여기 있어요" : "이 폰으로 소환");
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
