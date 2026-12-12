package com.kiiwoom8.aimon;

import android.content.Context;
import android.database.Cursor;
import android.media.MediaMetadataRetriever;
import android.net.Uri;
import android.provider.OpenableColumns;

import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.util.Locale;

/** The selected document is copied privately before hashing, preview, and upload. Worker thread only. */
final class AlarmToneUpload {
    private static final long MAX = 40L * 1024 * 1024;

    static final class Selected {
        final File file;
        final String name, key;
        final long size, duration;
        Selected(File file, String name, String key, long size, long duration) {
            this.file = file; this.name = name; this.key = key; this.size = size; this.duration = duration;
        }
    }

    static Selected select(Context c, Uri uri) throws Exception {
        String name = "";
        try (Cursor cursor = c.getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) name = cursor.getString(0);
        }
        if (name == null) name = "";
        name = name.replaceAll("[\\\\/\\p{Cntrl}]", "_");
        String lower = name.toLowerCase(Locale.ROOT);
        if (!(lower.endsWith(".mp3") || lower.endsWith(".m4a") || lower.endsWith(".aac") || lower.endsWith(".wav") || lower.endsWith(".flac")))
            throw new IOException("Choose an MP3, M4A, AAC, WAV or FLAC file");
        File temp = File.createTempFile("alarm-tone-", ".tmp", c.getCacheDir());
        boolean keep = false;
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            long size = 0;
            try (InputStream in = c.getContentResolver().openInputStream(uri); FileOutputStream out = new FileOutputStream(temp)) {
                if (in == null) throw new IOException("Cannot read selected file");
                byte[] buf = new byte[32768];
                int n;
                while ((n = in.read(buf)) != -1) {
                    size += n;
                    if (size > MAX) throw new IOException("The file is larger than 40 MiB");
                    out.write(buf, 0, n);
                    digest.update(buf, 0, n);
                }
            }
            if (size == 0) throw new IOException("The selected file is empty");
            StringBuilder hash = new StringBuilder();
            for (byte b : digest.digest()) hash.append(String.format(Locale.ROOT, "%02x", b & 255));
            MediaMetadataRetriever meta = new MediaMetadataRetriever();
            long duration;
            try {
                meta.setDataSource(temp.getAbsolutePath());
                duration = Long.parseLong(meta.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION));
            } finally { meta.release(); }
            if (duration <= 0) throw new IOException("Cannot read audio duration");
            keep = true;
            return new Selected(temp, name, hash.toString(), size, duration);
        } finally { if (!keep) temp.delete(); }
    }

    /** Copies an account-owned saved tone to an editor-owned temporary file. */
    static Selected existing(Context c, Account.Id owner, String key, String name) throws Exception {
        File cached = AlarmToneCache.fetch(c, owner, key);
        File temp = File.createTempFile("alarm-tone-", ".tmp", c.getCacheDir());
        boolean keep = false;
        try {
            try (InputStream in = new FileInputStream(cached); FileOutputStream out = new FileOutputStream(temp)) {
                byte[] b = new byte[32768]; int n;
                while ((n = in.read(b)) != -1) out.write(b, 0, n);
            }
            if (!Account.owns(c, owner)) throw new IOException("Account changed");
            MediaMetadataRetriever meta = new MediaMetadataRetriever();
            long duration;
            try { meta.setDataSource(temp.getAbsolutePath()); duration = Long.parseLong(meta.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION)); }
            finally { meta.release(); }
            if (duration <= 0) throw new IOException("Cannot read audio duration");
            keep = true;
            return new Selected(temp, name, key, temp.length(), duration);
        } finally { if (!keep) temp.delete(); }
    }

    /** Stores the file; returns the name the server keeps for it (it normalises names: that one goes into the alarm's tone). */
    static String upload(Context c, Account.Id owner, Selected file) throws Exception {
        JSONObject begin = Alarms.call(c, owner, "alarmToneBegin", new JSONObject().put("k", file.key).put("n", file.name).put("size", file.size), 30000);
        if (begin.optBoolean("have", false)) {
            org.json.JSONArray list = Account.requestArray(c, owner, "alarmToneList", new org.json.JSONArray().put(new JSONObject()), 30000);
            for (int i = 0; i < list.length(); i++) {
                JSONObject e = list.optJSONObject(i);
                if (e != null && file.key.equals(e.optString("k")) && !e.optString("n").isEmpty()) return e.getString("n");
            }
            return file.name;
        }
        java.net.URL url = new java.net.URL(begin.getString("url"));
        if (!"https".equalsIgnoreCase(url.getProtocol())) throw new IOException("Invalid tone upload");
        java.net.HttpURLConnection conn = (java.net.HttpURLConnection) url.openConnection();
        conn.setInstanceFollowRedirects(false);
        conn.setConnectTimeout(15000);
        conn.setReadTimeout(60000);
        conn.setRequestMethod("POST");
        conn.setDoOutput(true);
        conn.setFixedLengthStreamingMode(file.size);
        String receipt;
        try {
            long sent = 0;
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            try (InputStream in = new FileInputStream(file.file); java.io.OutputStream out = conn.getOutputStream()) {
                byte[] buf = new byte[32768];
                int n;
                while ((n = in.read(buf)) != -1) {
                    sent += n;
                    if (sent > file.size || !Account.owns(c, owner)) throw new IOException("Selected file or account changed");
                    digest.update(buf, 0, n);
                    out.write(buf, 0, n);
                }
            }
            StringBuilder hash = new StringBuilder();
            for (byte b : digest.digest()) hash.append(String.format(Locale.ROOT, "%02x", b & 255));
            if (sent != file.size || !file.key.equals(hash.toString()) || !Account.owns(c, owner)) throw new IOException("Selected file or account changed");
            if (conn.getResponseCode() != 200) throw new IOException("Tone upload failed");
            java.io.ByteArrayOutputStream response = new java.io.ByteArrayOutputStream();
            try (InputStream in = conn.getInputStream()) {
                byte[] buf = new byte[4096];
                int n;
                while ((n = in.read(buf)) != -1) {
                    if (response.size() + n > 65536) throw new IOException("Invalid tone receipt");
                    response.write(buf, 0, n);
                }
            }
            receipt = new JSONObject(new String(response.toByteArray(), java.nio.charset.StandardCharsets.UTF_8)).optString("r", "");
            if (receipt.isEmpty() || receipt.length() > 1024 || !Account.owns(c, owner)) throw new IOException("Invalid tone receipt");
        } finally { conn.disconnect(); }
        String stored = Alarms.call(c, owner, "alarmToneFinish", new JSONObject().put("k", file.key).put("r", receipt), 30000).optString("n", "");
        return stored.isEmpty() ? file.name : stored;
    }
}
