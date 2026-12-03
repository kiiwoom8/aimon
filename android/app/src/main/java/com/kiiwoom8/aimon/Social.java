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

/* Friends (docs/SERVER.md "Friends, visits, gifts and ideas"): what the cards beside her say, and the still picture of a
   visiting friend's pet. TailmonService polls `socialInbox` and shows the cards (PetBubble.showCard), as the PC does
   (tailmon_presence.c social_ui, secretary.c). Every sentence a user sees on this side is in this one table (a later
   translation). Nothing is drawn in code: the picture is the pet's own, from the public mirror (the web page's petUrls),
   saved in the app's files (petpics/<line>-<form>.png) and fetched off the UI thread; until it is there the box stays empty. */
final class Social {
    private Social() {}

    static String visitWhen() { return Tx.t("SO_VISIT"); }
    static String noteWhen() { return Tx.t("SO_NOTE"); }
    static String wave() { return Tx.t("SO_WAVE"); }
    static String waved() { return Tx.t("SO_WAVED"); }
    static String close() { return Tx.t("SO_CLOSE"); }
    static String tapToClose() { return Tx.t("SO_TAP_CLOSE"); }

    /** "Lv. 5 · 8분 더 있어요" */
    static String visitSub(int level, long minutes) { return Tx.t("SO_SUB", level, minutes); }

    /** "<닉네임>의 <이름>" */
    static String visitTitle(String nick, String pet) { return Tx.t("SO_OWNER_PET", nick, pet); }

    /** a friend's pet visiting this account (the server's inbox `visits`) */
    static final class Visit {
        String id = "", nick = "", pet = "", line = "", form = "";
        int level;
        long until;
        boolean wave;
    }

    /** a note from a friend (a gift, a wave, a new friend): the server wrote its sentence */
    static final class Note {
        String id = "", text = "";
    }

    interface Done { void got(Bitmap pic); }

    private static final String[] HOSTS = {
            "https://raw.githubusercontent.com/kiiwoom8/aimon-releases/main/species/",
            "https://raw.githubusercontent.com/kiiwoom8/aimon/master/assets/species/"};
    private static final String[] FILES = {"hubs/sit%404x.png", "reference%404x.png"};
    private static final int MAX_BYTES = 1 << 20, SIDE = 256;
    private static final ExecutorService POOL = Executors.newSingleThreadExecutor();
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final HashMap<String, Bitmap> MEMORY = new HashMap<>();
    private static final HashSet<String> FAILED = new HashSet<>();   // not asked again before the process restarts

    /** letters, digits, _ and - only: the line and form come from the server and go into a path and a web address */
    static boolean nameOk(String s) { return s != null && s.matches("[a-z0-9_-]{1,40}"); }

    static synchronized Bitmap cached(String line, String form) { return MEMORY.get(line + "-" + form); }

    /** done.got runs on the UI thread with the picture; never when there is none */
    static void load(Context c, String line, String form, Done done) {
        if (!nameOk(line) || !nameOk(form)) return;
        final Context app = c.getApplicationContext();
        final String key = line + "-" + form;
        synchronized (Social.class) {
            Bitmap have = MEMORY.get(key);
            if (have != null) { done.got(have); return; }
            if (FAILED.contains(key)) return;
        }
        POOL.execute(() -> {
            Bitmap pic = fromDisk(app, key);
            if (pic == null) pic = fetch(app, line, form, key);
            final Bitmap result = pic;
            synchronized (Social.class) {
                if (result != null) MEMORY.put(key, result); else FAILED.add(key);
            }
            if (result != null) MAIN.post(() -> done.got(result));
        });
    }

    private static File file(Context c, String key) {
        File dir = new File(c.getFilesDir(), "petpics");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        return new File(dir, key + ".png");
    }

    private static Bitmap fromDisk(Context c, String key) {
        File f = file(c, key);
        return f.isFile() ? decode(f.getPath(), null) : null;
    }

    /* the picture, at most 256 px a side (the mirror's 4x sheets are far larger) */
    private static Bitmap decode(String path, byte[] data) {
        BitmapFactory.Options bounds = new BitmapFactory.Options();
        bounds.inJustDecodeBounds = true;
        if (data != null) BitmapFactory.decodeByteArray(data, 0, data.length, bounds); else BitmapFactory.decodeFile(path, bounds);
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0 || bounds.outWidth > 4096 || bounds.outHeight > 4096) return null;
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inSampleSize = Math.max(1, Integer.highestOneBit(Math.max(bounds.outWidth, bounds.outHeight) / SIDE));
        return data != null ? BitmapFactory.decodeByteArray(data, 0, data.length, o) : BitmapFactory.decodeFile(path, o);
    }

    private static Bitmap fetch(Context c, String line, String form, String key) {
        for (String host : HOSTS) {
            for (String name : FILES) {
                HttpURLConnection conn = null;
                try {
                    conn = (HttpURLConnection) new URL(host + line + "/art/" + form + "/" + name).openConnection();
                    conn.setConnectTimeout(6000);
                    conn.setReadTimeout(8000);
                    if (conn.getResponseCode() != 200) continue;
                    ByteArrayOutputStream bytes = new ByteArrayOutputStream();
                    try (InputStream in = conn.getInputStream()) {
                        byte[] buf = new byte[8192];
                        int n;
                        while ((n = in.read(buf)) > 0) {
                            bytes.write(buf, 0, n);
                            if (bytes.size() > MAX_BYTES) break;
                        }
                    }
                    byte[] data = bytes.toByteArray();
                    if (data.length < 100 || data.length > MAX_BYTES || data[0] != (byte) 0x89 || data[1] != 'P') continue;
                    Bitmap pic = decode(null, data);
                    if (pic == null) continue;
                    try (FileOutputStream out = new FileOutputStream(file(c, key))) { out.write(data); } catch (Exception ignored) {}
                    return pic;
                } catch (Exception ignored) {
                    // the next address
                } finally {
                    if (conn != null) conn.disconnect();
                }
            }
        }
        return null;
    }
}
