package com.kiiwoom8.aimon;

import android.content.Context;

import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;

/** Account-authorized download into private device-protected storage for ringing before first unlock. */
final class AlarmToneCache {
    private static final long MAX_FILE = 40L * 1024 * 1024;

    private static boolean busy, pending;

    /** Refreshes the cache after a view is saved. Requests coalesce; the next pass uses the current account. */
    static synchronized void prefetch(Context c) {
        pending = true;
        if (busy) return;
        busy = true;
        Context app = c.getApplicationContext();
        new Thread(() -> {
            while (true) {
                synchronized (AlarmToneCache.class) {
                    if (!pending) { busy = false; return; }
                    pending = false;
                }
                try {
                    Account.Id owner = Account.current(app);
                    Alarms.View view = Alarms.cached(app);
                    if (owner == null || view == null || AlarmBoot.locked(app)) continue;
                    final long now = System.currentTimeMillis();
                    java.util.List<Alarms.Fire> due = new java.util.ArrayList<>();
                    for (Alarms.Item item : view.items) {
                        if (item.tone == null || item.timer() || !item.phoneRings()) continue;
                        long at = Alarms.nextRing(item, view.offset, now);
                        if (at > 0) due.add(new Alarms.Fire(item, at));
                    }
                    java.util.Collections.sort(due, (a, b) -> Long.compare(a.at, b.at));
                    java.util.Set<String> tried = new java.util.HashSet<>();
                    for (Alarms.Fire fire : due) {
                        if (!Account.owns(app, owner)) break;
                        if (!tried.add(fire.item.tone.key)) continue;
                        try { fetch(app, owner, fire.item.tone.key); } catch (Exception ignored) { /* default sound remains available */ }
                    }
                } catch (RuntimeException ignored) { /* retry on the next saved view */ }
            }
        }, "aimon-alarm-tone-cache").start();
    }

    static File file(Context c, String key) throws IOException {
        if (key == null || !key.matches("[0-9a-f]{64}")) throw new IOException("Invalid tone key");
        Context storage = c.isDeviceProtectedStorage() ? c : c.createDeviceProtectedStorageContext();
        File dir = new File(storage.getFilesDir(), "alarm-tones");
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("Cannot create tone cache");
        return new File(dir, key);
    }

    /** Worker thread only. The URL is an expiring bearer secret: never log it. */
    static File fetch(Context c, Account.Id owner, String key) throws Exception {
        File dest = file(c, key);
        if (!Account.owns(c, owner)) throw new IOException("Account changed");
        if (dest.isFile() && verify(dest, key)) return dest;
        JSONObject reply = Alarms.call(c, owner, "alarmToneGet", new JSONObject().put("k", key), 15000);
        URL url = new URL(reply.getString("url"));
        long size = reply.getLong("size");
        if (!"https".equalsIgnoreCase(url.getProtocol()) || size <= 0 || size > MAX_FILE) throw new IOException("Invalid tone download");
        HttpURLConnection conn = (HttpURLConnection) url.openConnection();
        conn.setInstanceFollowRedirects(false);
        conn.setConnectTimeout(15000);
        conn.setReadTimeout(30000);
        File temp = File.createTempFile("tone-", ".tmp", dest.getParentFile());
        try {
            if (conn.getResponseCode() != 200) throw new IOException("Tone download failed");
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            long total = 0;
            try (InputStream in = conn.getInputStream(); FileOutputStream out = new FileOutputStream(temp)) {
                byte[] bytes = new byte[32768];
                int n;
                while ((n = in.read(bytes)) != -1) {
                    total += n;
                    if (total > size || total > MAX_FILE || !Account.owns(c, owner)) throw new IOException("Tone download changed or too large");
                    digest.update(bytes, 0, n);
                    out.write(bytes, 0, n);
                }
                out.getFD().sync();
            }
            if (total != size || !key.equals(hex(digest.digest())) || !Account.owns(c, owner)) throw new IOException("Tone verification failed");
            try { android.system.Os.rename(temp.getAbsolutePath(), dest.getAbsolutePath()); }
            catch (android.system.ErrnoException e) { throw new IOException("Cannot save tone", e); }
            return dest;
        } finally {
            conn.disconnect();
            if (temp.exists()) temp.delete();
        }
    }

    /** Keep a freshly uploaded, verified local copy so a near-term alarm does not wait for another download. */
    static void adopt(Context c, Account.Id owner, File source, String key) throws Exception {
        if (!Account.owns(c, owner) || !verify(source, key)) throw new IOException("Tone or account changed");
        File dest = file(c, key), temp = File.createTempFile("tone-", ".tmp", dest.getParentFile());
        try {
            try (InputStream in = new java.io.FileInputStream(source); FileOutputStream out = new FileOutputStream(temp)) {
                byte[] b = new byte[32768]; int n;
                while ((n = in.read(b)) != -1) out.write(b, 0, n);
                out.getFD().sync();
            }
            if (!Account.owns(c, owner) || !verify(temp, key)) throw new IOException("Tone or account changed");
            try { android.system.Os.rename(temp.getAbsolutePath(), dest.getAbsolutePath()); }
            catch (android.system.ErrnoException e) { throw new IOException("Cannot save tone", e); }
        } finally { if (temp.exists()) temp.delete(); }
    }

    private static boolean verify(File file, String key) throws Exception {
        if (file.length() <= 0 || file.length() > MAX_FILE) return false;
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        try (InputStream in = new java.io.FileInputStream(file)) {
            byte[] b = new byte[32768];
            int n;
            while ((n = in.read(b)) != -1) digest.update(b, 0, n);
        }
        return key.equals(hex(digest.digest()));
    }

    private static String hex(byte[] bytes) {
        StringBuilder out = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) out.append(String.format(java.util.Locale.ROOT, "%02x", b & 255));
        return out.toString();
    }
}
