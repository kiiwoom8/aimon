package com.kiiwoom8.aimon;

import android.content.Context;
import android.util.Log;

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
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Iterator;

/* A form's animation pack, fetched on demand from the rolling `latest` release (docs/SPECIES.md 8).
   Nyamo's pack stays bundled in the APK; any other form's is downloaded once:
     https://github.com/kiiwoom8/aimon-releases/releases/latest/download/<file>
   (BASES: that host first, then kiiwoom8/aimon, which can then go private; 2026-12-03)
   where <file> is <form>-z.vtm and <form>.clips (the phone's zlib pack) plus packs.json =
   {form: {line, stage, vtm, z, clips, bytes}} written by tools/aimon_packs_manifest.py. The pack is cached in
   filesDir/packs, verified against packs.json's sha256, written to a temp file and renamed. A form with no pack
   falls back to the nearest form of its line at or below stage 2 that has one, else Nyamo.
   Network on the caller's worker thread only; TailmonService swaps the pet on the main thread. */
final class AimonPacks {
    private AimonPacks() {}

    static final String[] BASES = {
            "https://github.com/kiiwoom8/aimon-releases/releases/latest/download/",
            "https://github.com/kiiwoom8/aimon/releases/latest/download/"};
    private static final String TAG = "AimonPacks";
    private static final long MAX_BYTES = 96L * 1024 * 1024;

    static File dir(Context c) {
        File d = new File(c.getFilesDir(), "packs");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    /** Fetch `form`'s pack (worker thread). Returns the form to show: `form`, a fallback of its line, or "nyamo". */
    static synchronized String ensure(Context c, String form, String line, int stage) {
        if (form == null || form.isEmpty() || "nyamo".equals(form)) return "nyamo";
        JSONObject man = manifest(c);
        if (man == null) return "nyamo";
        JSONObject entry = man.optJSONObject(form);
        if (entry == null && line != null && !line.isEmpty()) {
            // The nearest form of its line at or below stage 2 that has a pack (the higher stage wins).
            JSONObject best = null;
            int bestStage = -1;
            String bestForm = "";
            for (Iterator<String> it = man.keys(); it.hasNext(); ) {
                String k = it.next();
                JSONObject e = man.optJSONObject(k);
                if (e == null || !line.equals(e.optString("line"))) continue;
                int st = e.optInt("stage", 2);
                if (st >= 0 && st <= 2 && st > bestStage) { best = e; bestStage = st; bestForm = k; }
            }
            if (best != null && !bestForm.isEmpty()) {
                Log.i(TAG, form + " has no pack yet; showing " + bestForm + " of its line (stage " + bestStage + ")");
                entry = best;
                form = bestForm;
            }
        }
        if (entry == null) {
            Log.i(TAG, "no " + form + " pack and no " + line + " form at or below stage 2; showing Nyamo");
            return "nyamo";
        }
        if ("nyamo".equals(form)) return "nyamo";
        try {
            download(c, form + "-z.vtm", entry.optString("z"));
            download(c, form + ".clips", entry.optString("clips"));
            if (cached(c, form, null)) return form;
        } catch (Exception e) {
            Log.w(TAG, "pack for " + form + " not ready: " + e.getMessage());
        }
        return "nyamo";
    }

    /** packs.json: fetch it fresh (it changes when a line is released), else the cached copy. */
    private static JSONObject manifest(Context c) {
        File file = new File(dir(c), "packs.json");
        try {
            byte[] fresh = release("packs.json", 2 * 1024 * 1024);
            writeAtomic(file, fresh);
            return new JSONObject(new String(fresh, StandardCharsets.UTF_8));
        } catch (Exception e) {
            try {
                if (!file.exists()) return null;
                return new JSONObject(new String(readAll(file), StandardCharsets.UTF_8));
            } catch (Exception ignored) {
                return null;
            }
        }
    }

    /** True when form's <form>-z.vtm and <form>.clips are cached and match "z"/"clips" in the manifest (if known). */
    private static boolean cached(Context c, String form, JSONObject entry) {
        File z = new File(dir(c), form + "-z.vtm"), cl = new File(dir(c), form + ".clips");
        if (!z.exists() || !cl.exists()) return false;
        if (entry != null) {
            try {
                if (!entry.optString("z").isEmpty() && !entry.optString("z").equalsIgnoreCase(sha256(z))) return false;
                if (!entry.optString("clips").isEmpty() && !entry.optString("clips").equalsIgnoreCase(sha256(cl))) return false;
            } catch (Exception e) {
                return false;
            }
        }
        return true;
    }

    private static void download(Context c, String name, String sha) throws Exception {
        File out = new File(dir(c), name);
        if (out.exists() && (sha.isEmpty() || sha.equalsIgnoreCase(sha256(out)))) return;   // cached and good
        if (sha.isEmpty()) throw new IOException("no hash for " + name);
        byte[] data = release(name, MAX_BYTES);
        String got = shaHex(data);
        if (!sha.equalsIgnoreCase(got)) throw new IOException(name + " sha256 mismatch");
        writeAtomic(out, data);
    }

    /** A release file from the first host in BASES that has it (packs are checked against packs.json's sha256). */
    private static byte[] release(String name, long max) throws IOException {
        IOException last = null;
        for (String b : BASES) {
            try { return get(b + name, max); } catch (IOException e) { last = e; }
        }
        throw last;
    }

    private static byte[] get(String url, long max) throws IOException {
        HttpURLConnection h = (HttpURLConnection) new URL(url).openConnection();
        h.setInstanceFollowRedirects(true);
        h.setConnectTimeout(15000);
        h.setReadTimeout(60000);
        h.setUseCaches(false);
        try {
            if (h.getResponseCode() != 200 || !"https".equals(h.getURL().getProtocol()))
                throw new IOException("HTTP " + h.getResponseCode() + " for " + url);
            try (InputStream in = h.getInputStream()) {
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                byte[] buf = new byte[65536];
                for (int n; (n = in.read(buf)) > 0; ) {
                    if (out.size() + n > max) throw new IOException("too large");
                    out.write(buf, 0, n);
                }
                return out.toByteArray();
            }
        } finally {
            h.disconnect();
        }
    }

    private static void writeAtomic(File to, byte[] data) throws IOException {
        File part = new File(to.getPath() + ".part");
        try (OutputStream out = new FileOutputStream(part)) {
            out.write(data);
            out.flush();
        }
        if (!part.renameTo(to)) { part.delete(); throw new IOException("cannot store " + to.getName()); }
    }

    private static byte[] readAll(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toByteArray();
        }
    }

    static String sha256(File f) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        try (InputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) md.update(buf, 0, n);
        }
        return hex(md.digest());
    }

    private static String shaHex(byte[] data) throws Exception {
        return hex(MessageDigest.getInstance("SHA-256").digest(data));
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) s.append(String.format("%02x", x));
        return s.toString();
    }
}
