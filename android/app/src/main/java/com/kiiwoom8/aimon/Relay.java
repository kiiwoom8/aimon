package com.kiiwoom8.aimon;

import android.content.Context;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

/** One call to the Aimon relay (web/relay.py, docs/SERVER.md "Relay"), the fast lane between an account's devices, on
 *  the web page's host: POST a JSON object as text/plain to /relay/<path>, answer {ok, ...}. The connection is not
 *  disconnected after a call, so the next one reuses it (HTTP keep-alive) instead of a new TLS handshake. */
final class Relay {
    private Relay() {}

    static JSONObject post(Context context, String path, JSONObject body, int readTimeoutMs) throws IOException, JSONException {
        return call(context, "relay/" + path, body, readTimeoutMs);
    }

    /** The agenda service on the same host (web/agenda.py, docs/SERVER.md "Modules": 일정 알림 and 날씨 기분): the same
     *  kind of call to /agenda/<path>, with the account's relay channel as `ch` in the body. */
    static JSONObject agenda(Context context, String path, JSONObject body, int readTimeoutMs) throws IOException, JSONException {
        if (!body.has("l")) try { body.put("l", Tx.code()); } catch (JSONException ignored) { }   // the VM answers errors and the weather words in this language
        return call(context, "agenda/" + path, body, readTimeoutMs);
    }

    private static JSONObject call(Context context, String path, JSONObject body, int readTimeoutMs) throws IOException, JSONException {
        URL url = new URL(context.getString(R.string.web_url) + path);
        if (!"https".equals(url.getProtocol())) throw new IOException("Unexpected relay address");
        HttpURLConnection c = (HttpURLConnection) url.openConnection();
        c.setInstanceFollowRedirects(false);
        c.setUseCaches(false);
        c.setConnectTimeout(8000);
        c.setReadTimeout(readTimeoutMs);
        c.setRequestMethod("POST");
        c.setDoOutput(true);
        c.setRequestProperty("Content-Type", "text/plain;charset=utf-8");
        byte[] data = body.toString().getBytes(StandardCharsets.UTF_8);
        c.setFixedLengthStreamingMode(data.length);
        try (OutputStream out = c.getOutputStream()) {
            out.write(data);
        }
        int code = c.getResponseCode();
        InputStream stream = code == 200 ? c.getInputStream() : c.getErrorStream();
        ByteArrayOutputStream answer = new ByteArrayOutputStream();
        if (stream != null) {
            try (InputStream in = stream) {
                byte[] buffer = new byte[4096];
                int n;
                while ((n = in.read(buffer)) != -1) {
                    if (answer.size() + n > 64 * 1024) throw new IOException("Oversized relay answer");
                    answer.write(buffer, 0, n);
                }
            }
        }
        if (code != 200) throw new IOException("HTTP " + code);
        return new JSONObject(answer.toString("UTF-8"));
    }
}
