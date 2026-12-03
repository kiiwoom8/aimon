package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Handler;
import android.os.Looper;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.HashMap;
import java.util.HashSet;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/* The icon of a web shortcut in the bubble's rows: the site's favicon the way the web editor gets it (web.html .sc-fav:
   Google's favicon service for the host), saved in the app's files (icons/<host>.png, the PC keeps its own in
   %APPDATA%\Aimon\icons) and fetched off the UI thread. Until it is there, or when there is none, the row keeps its
   letter avatar (PetBubble). Nothing is drawn in code: the icon is the site's own picture. */
final class FavIcons {
    interface Done { void got(Bitmap icon); }

    private static final ExecutorService POOL = Executors.newFixedThreadPool(2);
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final HashMap<String, Bitmap> MEMORY = new HashMap<>();
    private static final HashSet<String> FAILED = new HashSet<>();   // not asked again before the process restarts

    private FavIcons() {}

    /** the host of a web address as an icon key (letters, digits, dots and dashes only), or null */
    static String key(android.net.Uri url) {
        String host = url == null ? null : url.getHost();
        if (host == null || host.isEmpty() || host.length() > 120 || !host.matches("[A-Za-z0-9.-]+")) return null;
        return host.toLowerCase(java.util.Locale.ROOT);
    }

    /** the icon from memory, or null (then load() asks for it) */
    static synchronized Bitmap cached(String key) { return MEMORY.get(key); }

    /** done.got runs on the UI thread with the icon; never for a host that has none */
    static void load(Context c, String key, Done done) {
        final Context app = c.getApplicationContext();
        synchronized (FavIcons.class) {
            Bitmap have = MEMORY.get(key);
            if (have != null) { done.got(have); return; }
            if (FAILED.contains(key)) return;
        }
        POOL.execute(() -> {
            Bitmap icon = fromDisk(app, key);
            if (icon == null) icon = fetch(app, key);
            final Bitmap result = icon;
            synchronized (FavIcons.class) {
                if (result != null) MEMORY.put(key, result); else FAILED.add(key);
            }
            if (result != null) MAIN.post(() -> done.got(result));
        });
    }

    private static File file(Context c, String key) {
        File dir = new File(c.getFilesDir(), "icons");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        return new File(dir, key + ".png");
    }

    private static Bitmap fromDisk(Context c, String key) {
        File f = file(c, key);
        return f.isFile() ? BitmapFactory.decodeFile(f.getPath()) : null;
    }

    private static Bitmap fetch(Context c, String key) {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL("https://www.google.com/s2/favicons?domain=" + key + "&sz=64").openConnection();
            conn.setConnectTimeout(6000);
            conn.setReadTimeout(8000);
            if (conn.getResponseCode() != 200) return null;
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            try (InputStream in = conn.getInputStream()) {
                byte[] buf = new byte[4096];
                int n;
                while ((n = in.read(buf)) > 0) {
                    bytes.write(buf, 0, n);
                    if (bytes.size() > 200_000) return null;
                }
            }
            byte[] data = bytes.toByteArray();
            Bitmap icon = BitmapFactory.decodeByteArray(data, 0, data.length);
            if (icon == null) return null;
            try (FileOutputStream out = new FileOutputStream(file(c, key))) { out.write(data); } catch (Exception ignored) {}
            return icon;
        } catch (Exception e) {
            return null;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }
}
