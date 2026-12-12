package com.kiiwoom8.aimon;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

/** One call to the Aimon API: POST {t, fn, args} to R.string.api_url (the VM's /api, docs/SERVER.md "The API on the VM", answers 200
 *  at once; a build that still knows Apps Script's address is followed through its redirect
 *  to script.googleusercontent.com with a credential-free GET, as before). Answers {ok, v | error}. */
final class AimonApi {
    private AimonApi() {}

    static JSONObject call(Context context, String key, String fn, JSONArray args, int readTimeoutMs) throws IOException, JSONException {
        return call(context, key, fn, args, 15000, readTimeoutMs);
    }

    static JSONObject call(Context context, String key, String fn, JSONArray args, int connectTimeoutMs, int readTimeoutMs) throws IOException, JSONException {
        JSONObject body = new JSONObject().put("t", key).put("fn", fn).put("args", args == null ? new JSONArray() : args)
                .put("l", Tx.code());   // the language hint: the server answers in the account's language, else this one
        HttpURLConnection post = connect(new URL(context.getString(R.string.api_url)), connectTimeoutMs, readTimeoutMs);
        try {
            post.setRequestMethod("POST");
            post.setDoOutput(true);
            post.setRequestProperty("Content-Type", "text/plain;charset=utf-8");
            try (OutputStream out = post.getOutputStream()) {
                out.write(body.toString().getBytes(StandardCharsets.UTF_8));
            }
            int code = post.getResponseCode();
            if (code == 200) return read(post);
            if (code != 302 && code != 303) throw new IOException("Unexpected API response " + code);
            String location = post.getHeaderField("Location");
            if (location == null) throw new IOException("Missing API result");
            URL target = new URL(location);
            if (!"https".equals(target.getProtocol()) || !"script.googleusercontent.com".equals(target.getHost())
                    || target.getUserInfo() != null || (target.getPort() != -1 && target.getPort() != 443))
                throw new IOException("Unexpected API result host");
            HttpURLConnection get = connect(target, connectTimeoutMs, connectTimeoutMs == 15000 ? 30000 : readTimeoutMs);
            try {
                if (get.getResponseCode() != 200) throw new IOException("API result unavailable");
                return read(get);
            } finally {
                get.disconnect();
            }
        } finally {
            post.disconnect();
        }
    }

    private static HttpURLConnection connect(URL url, int connectTimeoutMs, int readTimeoutMs) throws IOException {
        HttpURLConnection c = (HttpURLConnection) url.openConnection();
        c.setInstanceFollowRedirects(false);
        c.setUseCaches(false);
        c.setConnectTimeout(connectTimeoutMs);
        c.setReadTimeout(readTimeoutMs);
        return c;
    }

    private static JSONObject read(HttpURLConnection c) throws IOException, JSONException {
        try (InputStream in = c.getInputStream()) {
            ByteArrayOutputStream body = new ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) != -1) {
                if (body.size() + n > 4 * 1024 * 1024) throw new IOException("Oversized API result");
                body.write(buffer, 0, n);
            }
            return new JSONObject(body.toString("UTF-8"));
        }
    }
}
