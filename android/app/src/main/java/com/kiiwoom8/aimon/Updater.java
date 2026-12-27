package com.kiiwoom8.aimon;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.os.Build;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;

/* Self-update (docs/ANDROID.md, Updates). CI publishes Aimon.apk and version.json {versionCode, sha256, size} on the
   public android-latest release (BASES). check() reads version.json; a higher versionCode is downloaded to the cache,
   checked (SHA-256, package name, version) and handed to Android's PackageInstaller. The first update asks once
   for "install unknown apps" for Aimon; on Android 12+ every update after that installs without a dialog, because
   Aimon updates itself and declares UPDATE_PACKAGES_WITHOUT_USER_ACTION (without that permission Android asks
   every time). Android raises the targetSdk this needs (API 34 target: silent through Android 16; Android 17
   needs 35+, see setRequireUserAction). Anything that needs the user becomes a
   notification, since a background service may not open screens. Network on the caller's worker thread only.
   Staged rollout (2026-12-04): CI writes `published` (ms) into version.json; an unforced check installs a newer build
   only once it is an hour old (HOLD_MS), so a broken build can be pulled before it reaches every phone, unless this
   phone has 먼저 받기 on (early) or the user pressed 업데이트 확인. The relay's {"t":"update","os":"android"} (web/relay.py
   watches the release once a minute for every device; TailmonService.relayPoll) runs hinted(): a check now, outside the
   cadence below; an early phone then installs about a minute after the publish. */
final class Updater {
    private Updater() {}

    /* the public kiiwoom8/aimon-releases first, then kiiwoom8/aimon, which can then go private (an old app knows
       only the second; 2026-12-03). version.json and Aimon.apk come from the same host. */
    static final String[] BASES = {
            "https://github.com/kiiwoom8/aimon-releases/releases/download/android-latest/",
            "https://github.com/kiiwoom8/aimon/releases/download/android-latest/"};
    private static final String CHANNEL = "update";
    private static final int NOTE_ID = 7302;
    /* the least time between two unforced checks: 15 min on an unmetered network (Wi-Fi: a push reaches the phone within a
       quarter of an hour, 2026-12-04), 1 h on mobile data (6 h until Nyamo's pack left the APK on 2026-12-04: an update
       is a download of about 5 MB now, not 21) */
    static final long EVERY_MS = 3600_000L, UNMETERED_MS = 15 * 60_000L;
    /* a build younger than this waits for a phone that is not early (staged rollout) */
    static final long HOLD_MS = 60 * 60_000L;

    /** 먼저 받기: this phone installs a new build at once, not an hour after its publish (the phone's own switch,
     *  설정 → 이 폰; AimonApp.setEarly) */
    static boolean early(Context c) { return prefs(c).getBoolean("early", false); }

    static void setEarly(Context c, boolean on) { prefs(c).edit().putBoolean("early", on).apply(); }

    private static File file(Context c) { return new File(c.getCacheDir(), "update.apk"); }
    private static SharedPreferences prefs(Context c) { return c.getSharedPreferences("update", Context.MODE_PRIVATE); }

    /** mobile data or no network known: the slow cadence */
    private static boolean metered(Context c) {
        android.net.ConnectivityManager cm = c.getSystemService(android.net.ConnectivityManager.class);
        return cm == null || cm.isActiveNetworkMetered();
    }

    static long installed(Context c) {
        try { return c.getPackageManager().getPackageInfo(c.getPackageName(), 0).getLongVersionCode(); }
        catch (PackageManager.NameNotFoundException e) { return 0; }
    }

    /** At most once per UNMETERED_MS (EVERY_MS on a metered network) unless forced. Returns a line for the UI (worker thread). */
    static String check(Context c, boolean force) { return run(c, force, false); }

    /** the relay said a new build is out: a check now (an unforced one: a young build still waits unless 먼저 받기 is on) */
    static String hinted(Context c) { return run(c, false, true); }

    private static synchronized String run(Context c, boolean force, boolean hint) {
        if (!BuildConfig.SELF_UPDATE) return Tx.t("U_STORE");   // the Play build never installs anything itself
        long now = System.currentTimeMillis();
        if (!force && !hint && now - prefs(c).getLong("checked", 0) < (metered(c) ? EVERY_MS : UNMETERED_MS) - 30_000L) return "";
        prefs(c).edit().putLong("checked", now).apply();
        try {
            String base = null;
            byte[] json = null;
            for (String b : BASES) {
                try { json = get(b + "version.json", 64 * 1024); base = b; break; }
                catch (IOException e) { if (b.equals(BASES[BASES.length - 1])) throw e; }
            }
            JSONObject v = new JSONObject(new String(json, "UTF-8"));
            long latest = v.getLong("versionCode"), mine = installed(c);
            if (latest <= mine) return Tx.t("U_LATEST", mine);
            long published = v.optLong("published", 0);   // ms; builds from before the staged rollout have none: no hold
            if (!force && published > 0 && !early(c) && now >= published - 5 * 60_000L && now < published + HOLD_MS)
                return Tx.t("U_HELD");   // the next check after the hour installs it
            String sha = v.getString("sha256").toLowerCase();
            File f = file(c);
            if (!(f.exists() && sha.equals(sha256(f)))) download(base + "Aimon.apk", f, v.optLong("size", 0));
            if (!sha.equals(sha256(f))) { f.delete(); return Tx.t("U_CORRUPT"); }
            if (!force && TailmonService.MOVING.get() > 0) {   // a file going up or down would be cut: the next check installs
                return "";
            }
            if (Alarms.busy(c)) return force ? Tx.t("AL_AFTER_ALARM") : "";   // the install ends our process: never over a ring, or just before one
            return install(c, latest);
        } catch (Exception e) {
            return Tx.t("U_NOCHECK");
        }
    }

    private static String install(Context c, long latest) throws Exception {
        PackageManager pm = c.getPackageManager();
        File f = file(c);
        PackageInfo info = pm.getPackageArchiveInfo(f.getPath(), 0);
        if (info == null || !c.getPackageName().equals(info.packageName) || info.getLongVersionCode() != latest) {
            f.delete();
            return Tx.t("U_NOTAIMON");
        }
        if (!pm.canRequestPackageInstalls()) {   // once: Android's "install unknown apps" switch for Aimon
            note(c, Tx.t("U_NOTE_TITLE", latest), Tx.t("U_NOTE_ALLOW"),
                    PendingIntent.getActivity(c, 11, new Intent(c, MainActivity.class).putExtra("update", true)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
            return Tx.t("U_GOT", latest);
        }
        PackageInstaller installer = pm.getPackageInstaller();
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(c.getPackageName());
        p.setSize(f.length());
        if (Build.VERSION.SDK_INT >= 31) p.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
        int id = installer.createSession(p);
        try (PackageInstaller.Session s = installer.openSession(id)) {
            try (InputStream in = new FileInputStream(f); OutputStream out = s.openWrite("Aimon.apk", 0, f.length())) {
                byte[] buf = new byte[65536];
                for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
                s.fsync(out);
            }
            Intent done = new Intent(c, Done.class).putExtra("version", latest);
            int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
            s.commit(PendingIntent.getBroadcast(c, id, done, flags).getIntentSender());
        }
        return Tx.t("U_INSTALLING", latest);
    }

    /* PackageInstaller's answer: Android's confirmation becomes a notification; failures one too */
    public static final class Done extends BroadcastReceiver {
        @Override
        public void onReceive(Context c, Intent i) {
            int status = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
            long v = i.getLongExtra("version", 0);
            if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                Intent confirm = i.getParcelableExtra(Intent.EXTRA_INTENT);
                if (confirm != null) note(c, Tx.t("U_NOTE_TITLE", v), Tx.t("U_TAP_INSTALL"),
                        PendingIntent.getActivity(c, 12, confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
            } else if (status == PackageInstaller.STATUS_SUCCESS) {
                file(c).delete();
                c.getSystemService(NotificationManager.class).cancel(NOTE_ID);
            } else if (status != PackageInstaller.STATUS_FAILURE_ABORTED) {
                String msg = i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
                note(c, Tx.t("U_FAIL_TITLE"), msg == null ? Tx.t("U_RETRY") : msg, null);
            }
        }
    }

    private static void note(Context c, String title, String text, PendingIntent tap) {
        NotificationManager nm = c.getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, Tx.t("U_CHANNEL"), NotificationManager.IMPORTANCE_DEFAULT));
        Notification.Builder b = new Notification.Builder(c, CHANNEL).setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle(title).setContentText(text).setAutoCancel(true);
        if (tap != null) b.setContentIntent(tap);
        nm.notify(NOTE_ID, b.build());
    }

    /* ------------------------------------------------------------ HTTPS (github.com redirects to its asset host) */

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection h = (HttpURLConnection) new URL(url).openConnection();
        h.setInstanceFollowRedirects(true);
        h.setConnectTimeout(15000);
        h.setReadTimeout(60000);
        h.setUseCaches(false);
        if (h.getResponseCode() != 200 || !"https".equals(h.getURL().getProtocol())) {
            h.disconnect();
            throw new IOException("HTTP " + h.getResponseCode());
        }
        return h;
    }

    private static byte[] get(String url, int max) throws IOException {
        HttpURLConnection h = open(url);
        try (InputStream in = h.getInputStream()) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) {
                if (out.size() + n > max) throw new IOException("too large");
                out.write(buf, 0, n);
            }
            return out.toByteArray();
        } finally { h.disconnect(); }
    }

    private static void download(String url, File f, long size) throws IOException {
        HttpURLConnection h = open(url);
        File part = new File(f.getPath() + ".part");
        try (InputStream in = h.getInputStream(); OutputStream out = new FileOutputStream(part)) {
            byte[] buf = new byte[65536];
            long total = 0;
            for (int n; (n = in.read(buf)) > 0; ) {
                total += n;
                if (total > 256L * 1024 * 1024 || (size > 0 && total > size)) throw new IOException("too large");
                out.write(buf, 0, n);
            }
        } finally { h.disconnect(); }
        if (!part.renameTo(f)) { part.delete(); throw new IOException("cannot store the update"); }
    }

    static String sha256(File f) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        try (InputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) md.update(buf, 0, n);
        }
        StringBuilder s = new StringBuilder();
        for (byte b : md.digest()) s.append(String.format("%02x", b));
        return s.toString();
    }
}
