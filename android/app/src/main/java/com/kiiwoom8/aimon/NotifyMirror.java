package com.kiiwoom8.aimon;

import android.app.KeyguardManager;
import android.app.Notification;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.os.SystemClock;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;

import androidx.core.app.NotificationManagerCompat;

import org.json.JSONObject;

import java.util.HashMap;
import java.util.HashSet;
import java.util.Set;

/* 알림 보기 (docs/SERVER.md "Handoff"): the phone's notifications on the PC, as cards beside her. Android lets an app read other
   apps' notifications only through a NotificationListenerService the user switches on in the system's "notification access"
   screen; NotifyActivity shows the disclosure first (Google Play's policy), then that screen, and keeps the allow list.

   What is read and sent: only a notification of an app in the allow list chosen on this phone (empty list: nothing), only while the
   module `notif` is on in the account's `modules` and the disclosure was accepted, its app label, title (<= 60 characters) and text
   (<= 160, cut to what the relay's 512 bytes leave) by the relay message `notif` to every device of the account (the PC shows it).
   Never: an ongoing or foreground-service notification (music, a download, navigation), a group summary, a progress bar, Aimon's
   own, one with VISIBILITY_SECRET, and, while the phone is locked, one that is not public (its public version's words when it has
   one, else nothing): what the lock screen hides stays hidden. Nothing is stored here or kept by the relay past 60 s. */
public final class NotifyMirror extends NotificationListenerService {
    static final String PREFS = "notify-mirror";
    private static final long SAME_MS = 30000, GAP_MS = 400;
    private static final HashMap<String, Long> RECENT = new HashMap<>();   // pkg|title|text -> when it was sent (the listener's main thread)
    private static long lastSent;

    /** the disclosure was accepted in NotifyActivity */
    static boolean consent(Context c) { return prefs(c).getBoolean("consent", false); }

    static void setConsent(Context c, boolean on) { prefs(c).edit().putBoolean("consent", on).apply(); }

    static SharedPreferences prefs(Context c) { return c.getApplicationContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE); }

    /** the apps whose notifications go to the PC; empty = none */
    static Set<String> apps(Context c) { return new HashSet<>(prefs(c).getStringSet("apps", new HashSet<>())); }

    static void setApps(Context c, Set<String> apps) { prefs(c).edit().putStringSet("apps", new HashSet<>(apps)).apply(); }

    /** Android's notification access is on for Aimon */
    static boolean access(Context c) {
        return NotificationManagerCompat.getEnabledListenerPackages(c).contains(c.getPackageName());
    }

    /** the module's switch may go on: the disclosure accepted and the access granted */
    static boolean ready(Context c) { return consent(c) && access(c); }

    @Override public void onNotificationPosted(StatusBarNotification sbn) {
        try {
            Context c = getApplicationContext();
            if (sbn == null || !Handoff.moduleOn(c, "notif") || !consent(c) || !Account.signedIn(c)) return;
            String pkg = sbn.getPackageName();
            if (pkg == null || pkg.equals(c.getPackageName()) || !apps(c).contains(pkg)) return;
            Notification n = sbn.getNotification();
            if (n == null || sbn.isOngoing() || (n.flags & (Notification.FLAG_ONGOING_EVENT | Notification.FLAG_FOREGROUND_SERVICE
                    | Notification.FLAG_GROUP_SUMMARY)) != 0 || n.visibility == Notification.VISIBILITY_SECRET) return;
            Bundle x = n.extras;
            if (x == null || x.getInt(Notification.EXTRA_PROGRESS_MAX, 0) > 0 || x.getBoolean(Notification.EXTRA_PROGRESS_INDETERMINATE, false)) return;
            KeyguardManager km = c.getSystemService(KeyguardManager.class);
            if (km != null && km.isKeyguardLocked() && n.visibility != Notification.VISIBILITY_PUBLIC) {
                // the lock screen shows only the public version: so does the PC
                if (n.publicVersion == null || n.publicVersion.extras == null) return;
                x = n.publicVersion.extras;
            }
            String title = text(x, Notification.EXTRA_TITLE), body = text(x, Notification.EXTRA_BIG_TEXT);
            if (body.isEmpty()) body = text(x, Notification.EXTRA_TEXT);
            if (title.isEmpty() && body.isEmpty()) return;
            String key = pkg + "|" + title + "|" + body;
            long now = SystemClock.elapsedRealtime();
            Long was = RECENT.get(key);
            if (was != null && now - was < SAME_MS) return;   // an app re-posting the same words
            if (now - lastSent < GAP_MS) return;
            RECENT.put(key, now);
            if (RECENT.size() > 64) RECENT.clear();
            lastSent = now;
            send(c, pkg, title, body);
        } catch (RuntimeException ignored) {
            // a malformed notification of another app never takes the listener down
        }
    }

    private static String text(Bundle x, String key) {
        CharSequence cs = x.getCharSequence(key);
        return cs == null ? "" : cs.toString().replaceAll("[\\p{Cntrl}]+", " ").trim();
    }

    private static void send(Context c, String pkg, String title, String body) {
        String app = pkg;
        try {
            PackageManager pm = c.getPackageManager();
            app = pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0)).toString();
        } catch (PackageManager.NameNotFoundException ignored) { /* the package name will do */ }
        try {
            JSONObject m = Handoff.message(c, "notif", null);   // to nobody in particular: every PC of the account shows it
            m.put("a", Handoff.fit(app, Handoff.APP_MAX, 90));
            m.put("h", Handoff.fit(title, Handoff.TITLE_MAX, 200));
            // the title and the text share what the relay's 512 bytes leave after the other fields
            int room = Handoff.MSG_MAX - Handoff.canon(m) - 12;
            String text = Handoff.fit(body, Handoff.TEXT_MAX, Math.max(0, room));
            if (text.length() < body.length() && text.length() > 0) text += "…";
            m.put("x", text);
            while (Handoff.canon(m) > Handoff.MSG_MAX && text.length() > 0) {   // escapes made it longer: shorter until it fits
                text = text.substring(0, Math.max(0, text.length() - 4));
                m.put("x", text);
            }
            if (Handoff.canon(m) <= Handoff.MSG_MAX) Handoff.relay(c, m);
        } catch (Exception ignored) {
            // nothing to send
        }
    }
}
