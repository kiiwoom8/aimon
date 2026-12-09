package com.kiiwoom8.aimon;

import android.app.DownloadManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Environment;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;

import org.json.JSONObject;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.BooleanSupplier;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* Parcels (docs/SERVER.md "Parcels"; Kim 2026-12-04: "nyamo delivers that to the device with bag on her"): a file from this
   phone to another device of the account and back. The server code (parcelSend, parcelReady, parcelInbox, ...) is called by
   TailmonService; this class holds what has no state: reading the files to send, streaming the bytes to and from the VM
   (web/parcel.py; tickets signed by the server, the addresses come from its answers), saving into Download/Aimon, and the
   sentences of a failure. Nothing here runs on the main thread. A received file is only saved: nothing is installed or run. */
final class Parcels {
    private Parcels() {}

    static final long MAX_BYTES = 1024L * 1024 * 1024;   // the most any account may send (1 GB with 아이몬 플러스); the server refuses a file over the account's own limit (50 MB) before any byte goes
    static final int MAX_FILES = 10;                   // one send

    /** a failure with a sentence the user may read (a Tx text); gone: the file is not on the VM any more, asking again is useless */
    static final class Failure extends IOException {
        final boolean gone;
        Failure(String message) { this(message, false); }
        Failure(String message, boolean gone) { super(message); this.gone = gone; }
    }

    /** a file to send */
    static final class Item {
        Uri uri;
        String name = "", mime = "application/octet-stream";
        long size;
    }

    /** a file received and saved: the card beside her or the notification shows it */
    static final class Saved {
        Uri uri;
        String name = "", mime = "";
    }

    /** what the card beside her and the notification say about one or more received files */
    static final class Arrival {
        String when = "", title = "";
        Intent open;          // ACTION_VIEW of the file, or the Downloads list (several files, an installer)
        boolean openable;     // the card has the 열기 button
    }

    /** only content addresses are read: a file: address could be this app's own private files */
    static boolean readable(Uri u) { return u != null && "content".equals(u.getScheme()); }

    /** the display name of a content address (for the share confirmation dialog, without reading bytes or calling the server) */
    static String displayName(Context c, Uri u) {
        String name = null;
        try (Cursor q = c.getContentResolver().query(u, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (q != null && q.moveToFirst() && !q.isNull(0)) name = q.getString(0);
        } catch (RuntimeException ignored) { /* fall back to the address segment */ }
        if (name == null || name.trim().isEmpty()) name = u.getLastPathSegment();
        return safeName(name);
    }

    /* ------------------------------------------------------------ the files to send */

    /** name, size and type of every file; refuses an empty file and one over 50 MB, before anything is asked of the server */
    static List<Item> describe(Context c, List<Uri> uris) throws IOException {
        ContentResolver r = c.getContentResolver();
        ArrayList<Item> out = new ArrayList<>();
        for (Uri u : uris) {
            Item it = new Item();
            it.uri = u;
            long size = -1;
            String name = null;
            try (Cursor q = r.query(u, new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, null, null, null)) {
                if (q != null && q.moveToFirst()) {
                    if (!q.isNull(0)) name = q.getString(0);
                    if (!q.isNull(1)) size = q.getLong(1);
                }
            } catch (RuntimeException e) {
                throw new Failure(Tx.t("P_READ"));
            }
            if (size > MAX_BYTES) throw new Failure(Tx.t("P_TOO_BIG"));
            if (size <= 0) size = measure(r, u);   // unknown (or 0: make sure): by reading, never past the limit
            if (size == 0) throw new Failure(Tx.t("P_EMPTY"));
            if (size > MAX_BYTES) throw new Failure(Tx.t("P_TOO_BIG"));
            if (name == null || name.trim().isEmpty()) name = u.getLastPathSegment();
            it.name = safeName(name);
            it.size = size;
            String type = r.getType(u);
            it.mime = type == null || type.isEmpty() ? guessMime(it.name) : type;
            out.add(it);
        }
        return out;
    }

    /** the byte count by reading, stopping one byte past the limit */
    private static long measure(ContentResolver r, Uri u) throws IOException {
        try (InputStream in = r.openInputStream(u)) {
            if (in == null) throw new Failure(Tx.t("P_READ"));
            byte[] buf = new byte[65536];
            long n = 0;
            int k;
            while ((k = in.read(buf)) > 0) {
                n += k;
                if (n > MAX_BYTES) return n;
            }
            return n;
        } catch (SecurityException | java.io.FileNotFoundException e) {
            throw new Failure(Tx.t("P_READ"));
        }
    }

    /** no path, nothing the server would cut anyway; "file" for nothing left */
    static String safeName(String name) {
        String n = name == null ? "" : name;
        int cut = Math.max(n.lastIndexOf('/'), n.lastIndexOf('\\'));
        if (cut >= 0) n = n.substring(cut + 1);
        n = n.replaceAll("[\\p{Cntrl}<>:\"|?*]", "_").trim();
        return n.isEmpty() || n.equals(".") || n.equals("..") ? "file" : n;
    }

    private static String guessMime(String name) {
        int dot = name.lastIndexOf('.');
        String ext = dot < 0 ? "" : name.substring(dot + 1).toLowerCase(Locale.ROOT);
        String type = ext.isEmpty() ? null : MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext);
        return type == null ? "application/octet-stream" : type;
    }

    /** an installer or a package: saved like any file, never offered to open (nothing is installed from here) */
    static boolean installer(String name, String mime) {
        String n = name == null ? "" : name.toLowerCase(Locale.ROOT);
        return "application/vnd.android.package-archive".equals(mime) || n.endsWith(".apk") || n.endsWith(".apks")
                || n.endsWith(".xapk") || n.endsWith(".apkm") || n.endsWith(".aab");
    }

    /* ------------------------------------------------------------ the bytes: to the VM and back */

    /** the VM address an answer of the server names: https, the web page's own host, the parcel path (a ticket in the query) */
    private static URL vm(Context c, String address, String path) throws IOException {
        URL u = new URL(address);
        URL web = new URL(c.getString(R.string.web_url));
        if (!"https".equals(u.getProtocol()) || !web.getHost().equals(u.getHost()) || u.getUserInfo() != null
                || (u.getPort() != -1 && u.getPort() != 443) || !u.getPath().startsWith(path))
            throw new IOException("Unexpected parcel address");
        return u;
    }

    private static HttpURLConnection open(URL u, String method, int readMs) throws IOException {
        HttpURLConnection h = (HttpURLConnection) u.openConnection();
        h.setRequestMethod(method);
        h.setInstanceFollowRedirects(false);
        h.setUseCaches(false);
        h.setConnectTimeout(15000);
        h.setReadTimeout(readMs);
        return h;
    }

    /** POSTs exactly `size` bytes of the content address to the VM; stop: the service is going away */
    static void upload(Context c, Uri src, String address, long size, BooleanSupplier stop) throws IOException {
        URL url = vm(c, address, "/parcel/up/");
        HttpURLConnection h = open(url, "POST", 60000);
        try {
            h.setDoOutput(true);
            h.setRequestProperty("Content-Type", "application/octet-stream");
            h.setFixedLengthStreamingMode(size);
            try (InputStream in = c.getContentResolver().openInputStream(src); OutputStream out = h.getOutputStream()) {
                if (in == null) throw new Failure(Tx.t("P_READ"));
                byte[] buf = new byte[65536];
                long left = size;
                while (left > 0) {
                    if (stop.getAsBoolean()) throw new IOException("stopped");
                    int n = in.read(buf, 0, (int) Math.min(buf.length, left));
                    if (n < 0) throw new Failure(Tx.t("P_CHANGED"));   // shorter than it was
                    out.write(buf, 0, n);
                    left -= n;
                }
                if (in.read() != -1) throw new Failure(Tx.t("P_CHANGED"));   // longer than it was
            } catch (SecurityException | java.io.FileNotFoundException e) {
                throw new Failure(Tx.t("P_READ"));
            }
            if (h.getResponseCode() != 200) throw new Failure(Tx.t("P_UP_FAIL"));
            try (InputStream in = h.getInputStream()) {
                if (!new JSONObject(new String(readSmall(in), "UTF-8")).optBoolean("ok")) throw new Failure(Tx.t("P_UP_FAIL"));
            } catch (org.json.JSONException e) {
                throw new Failure(Tx.t("P_UP_FAIL"));
            }
        } finally {
            h.disconnect();
        }
    }

    private static byte[] readSmall(InputStream in) throws IOException {
        java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[1024];
        int n;
        while ((n = in.read(buf)) > 0 && b.size() < 8192) b.write(buf, 0, n);
        return b.toByteArray();
    }

    /** Downloads the parcel into Download/Aimon (MediaStore, pending until complete: no storage permission) and checks the
     *  byte count; a file that fails is not left behind. */
    static Uri save(Context c, String address, String name, String mime, long size, BooleanSupplier stop) throws IOException {
        URL url = vm(c, address, "/parcel/get/");
        ContentResolver r = c.getContentResolver();
        String type = mime == null || mime.isEmpty() || mime.equals("application/octet-stream") ? guessMime(name) : mime;
        ContentValues v = new ContentValues();
        v.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
        v.put(MediaStore.MediaColumns.MIME_TYPE, type);
        v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/Aimon");
        v.put(MediaStore.MediaColumns.IS_PENDING, 1);
        Uri item = r.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
        if (item == null) throw new Failure(Tx.t("P_SAVE"));
        boolean done = false;
        HttpURLConnection h = null;
        try {
            h = open(url, "GET", 60000);
            int code = h.getResponseCode();
            if (code == 404) {   // gone only by web/parcel.py's own word: a route or a restart says 404 too
                try (InputStream err = h.getErrorStream()) {
                    if (err != null && new String(readSmall(err), "UTF-8").contains("no such parcel")) throw new Failure(Tx.t("P_GONE"), true);
                }
            }
            if (code != 200) throw new Failure(Tx.t("P_GET_FAIL"));
            long total = 0;
            try (InputStream in = h.getInputStream(); OutputStream out = r.openOutputStream(item)) {
                if (out == null) throw new Failure(Tx.t("P_SAVE"));
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) {
                    if (stop.getAsBoolean()) throw new IOException("stopped");
                    total += n;
                    if (total > size) throw new Failure(Tx.t("P_SIZE"));
                    out.write(buf, 0, n);
                }
            }
            if (total != size) throw new Failure(Tx.t("P_SIZE"));
            ContentValues ready = new ContentValues();
            ready.put(MediaStore.MediaColumns.IS_PENDING, 0);
            r.update(item, ready, null, null);
            done = true;
            return item;
        } finally {
            if (h != null) h.disconnect();
            if (!done) {
                try { r.delete(item, null, null); } catch (RuntimeException ignored) { /* nothing more to do */ }
            }
        }
    }

    /** POST /parcel/del/<id> with the download ticket: the VM drops the bytes at once (a miss costs nothing: its sweep does it) */
    static void drop(Context c, String getAddress) {
        HttpURLConnection h = null;
        try {
            URL get = vm(c, getAddress, "/parcel/get/");
            URL del = new URL(get.getProtocol(), get.getHost(), get.getPort(), get.getFile().replaceFirst("^/parcel/get/", "/parcel/del/"));
            h = open(del, "POST", 15000);
            h.setDoOutput(true);
            h.setFixedLengthStreamingMode(0);
            h.getOutputStream().close();
            h.getResponseCode();
        } catch (IOException | RuntimeException ignored) {
            // the sweep of the VM deletes it within a day
        } finally {
            if (h != null) h.disconnect();
        }
    }

    /* ------------------------------------------------------------ what is shown */

    private static final Pattern SENTENCE = Pattern.compile("^(?:[a-z_]+: )+(.+)$", Pattern.DOTALL);

    /** the sentence for a failure: our own, the server's (`code: <sentence>`), else the usual connection text */
    static String reason(Exception e) {
        if (e instanceof Failure) return String.valueOf(e.getMessage());
        String m = String.valueOf(e.getMessage());
        if (m.startsWith("auth:") || m.startsWith("login:") || m.startsWith("busy:")) return Account.message(e);
        Matcher x = SENTENCE.matcher(m);
        return x.matches() ? x.group(1) : Account.message(e);
    }

    /** a server refusal of this one parcel (not the connection): asking again gives the same answer */
    static boolean refused(Exception e) {
        String m = String.valueOf(e.getMessage());
        return m.startsWith("not_found:") || m.startsWith("invalid_argument:");
    }

    /** the card and the notification for the files just saved */
    static Arrival arrival(List<Saved> files) {
        Arrival a = new Arrival();
        if (files.size() == 1) {
            Saved s = files.get(0);
            a.when = Tx.t("P_CAME");
            a.title = s.name;
            if (installer(s.name, s.mime)) {
                a.open = downloads();
            } else {
                a.open = new Intent(Intent.ACTION_VIEW).setDataAndType(s.uri, s.mime.isEmpty() ? "*/*" : s.mime)
                        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
                a.openable = true;
            }
        } else {
            a.when = Tx.t("P_CAME_N", files.size());
            StringBuilder names = new StringBuilder();
            for (Saved s : files) names.append(names.length() == 0 ? "" : ", ").append(s.name);
            a.title = names.toString();
            a.open = downloads();
            a.openable = true;
        }
        return a;
    }

    private static Intent downloads() {
        return new Intent(DownloadManager.ACTION_VIEW_DOWNLOADS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
    }
}
