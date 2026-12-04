package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicLongArray;

/** Opt-in crash and performance reports to Aimon's own server (docs/SERVER.md "Operations"; the PC's aimon_report.c).
 *  Sent only while the account's `reports` document says on (the web page's 설정 -> 진단 보고서, default off, asked once
 *  there); the server refuses a report otherwise, and this reads the document first. What goes: an uncaught exception's
 *  class and the top of its stack (never its message), and a frame-pacing summary (counts of how long frames took),
 *  with the build. No names, accounts, screens or text. The server keeps them per device, a few KB, for 30 days. */
final class Reports {
    private Reports() {}

    private static final long[] EDGE_US = {8000, 12000, 17000, 20000, 25000, 34000, 50000, 100000, 250000};
    private static final int GAP_US = 250000, MIN_FRAMES = 3000, QUEUE_MAX = 2048;
    private static final long EVERY_MS = 6L * 3600 * 1000;
    private static final AtomicLongArray BUCKET = new AtomicLongArray(EDGE_US.length);
    private static final AtomicLong GAPS = new AtomicLong(), MAX_US = new AtomicLong();
    private static boolean installed;
    private static volatile boolean startSent;   // this process counted its session (`start`, the admin view's crash-free table)
    private static boolean checkedOnce;          // sendLater's hourly pause does not apply to a process's first call
    private static long lastFrameNanos;

    private static SharedPreferences prefs(Context c) {
        return c.getApplicationContext().getSharedPreferences("reports", Context.MODE_PRIVATE);
    }

    /** the crash handler, once per process: queues the exception for the account's yes, then lets Android carry on */
    static synchronized void install(Context c) {
        if (installed) return;
        installed = true;
        final Context app = c.getApplicationContext();
        final Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, e) -> {
            try {
                StringBuilder sb = new StringBuilder("crash\t").append(e.getClass().getName()).append(" in ").append(thread.getName());
                StackTraceElement[] st = e.getStackTrace();
                for (int i = 0; i < st.length && i < 6; i++) sb.append(" < ").append(st[i].getClassName().replace("com.kiiwoom8.aimon.", ""))
                    .append('.').append(st[i].getMethodName()).append(':').append(st[i].getLineNumber());
                String line = sb.toString().replaceAll("[\\x00-\\x08\\x0a-\\x1f]", " ");
                SharedPreferences p = prefs(app);
                String queue = p.getString("queue", "");
                if (queue.length() < QUEUE_MAX) p.edit().putString("queue", queue + line + "\n").commit();
            } catch (Throwable ignored) {
                // a failure here must not hide the crash
            }
            if (previous != null) previous.uncaughtException(thread, e);
        });
    }

    /** the main thread, from the Choreographer callback while she animates: counts how long frames took */
    static void frame(long nanos) {
        long last = lastFrameNanos;
        lastFrameNanos = nanos;
        if (last == 0) return;
        long us = (nanos - last) / 1000;
        if (us >= GAP_US) { GAPS.incrementAndGet(); return; }
        if (us <= 0) return;
        int i = 0;
        while (i < EDGE_US.length - 1 && us > EDGE_US[i]) i++;
        BUCKET.incrementAndGet(i);
        long m = MAX_US.get();
        if (us > m) MAX_US.compareAndSet(m, us);
    }

    /** the loop stopped: the next frame has no earlier one to measure against */
    static void frameReset() { lastFrameNanos = 0; }

    /** a worker thread: asks the account, then sends the queued crash lines and (every 6 hours) the frame summary.
     *  Off or unknown: nothing is sent; off also drops what was queued. Never throws. */
    static void send(Context c) {
        try {
            if (!Account.signedIn(c)) return;
            Account.Id id = Account.ensure(c);
            JSONObject doc = Account.request(c, id, "get", new JSONArray().put("reports"), 30000);
            JSONObject value = doc.optJSONObject("value");
            boolean on = value != null && value.optInt("on") == 1;
            SharedPreferences p = prefs(c);
            if (!on) { p.edit().remove("queue").apply(); drain(); return; }
            if (!startSent) {   // one session of this build (the server counts sessions and crashes per build)
                post(c, id, "start", "");
                startSent = true;
            }
            String queue = p.getString("queue", "");
            boolean all = true;
            for (String line : queue.split("\n")) {
                if (!line.startsWith("crash\t")) continue;
                try { post(c, id, "crash", line.substring(6)); } catch (Exception e) { all = false; }
            }
            if (all && !queue.isEmpty()) p.edit().remove("queue").apply();
            long now = System.currentTimeMillis();
            if (now - p.getLong("perf_at", 0) < EVERY_MS - 600000L) return;
            long[] counts = new long[EDGE_US.length];
            long total = 0, over25 = 0, over50 = 0;
            for (int i = 0; i < counts.length; i++) {
                counts[i] = BUCKET.get(i);
                total += counts[i];
                if (EDGE_US[i] > 25000) over25 += counts[i];
                if (EDGE_US[i] > 50000) over50 += counts[i];
            }
            if (total < MIN_FRAMES) return;
            String text = "frames=" + total + " p50<=" + pct(counts, total, 50) + "ms p95<=" + pct(counts, total, 95) + "ms p99<=" + pct(counts, total, 99)
                + "ms over25ms=" + over25 + " over50ms=" + over50 + " max=" + MAX_US.get() / 1000 + "ms gaps=" + GAPS.get();
            post(c, id, "perf", text);
            drain();
            p.edit().putLong("perf_at", now).apply();
        } catch (Exception ignored) {
            // offline or refused: tried again at the next check
        }
    }

    private static void drain() {
        for (int i = 0; i < EDGE_US.length; i++) BUCKET.set(i, 0);
        GAPS.set(0);
        MAX_US.set(0);
    }

    private static long pct(long[] counts, long total, int pct) {
        long need = (total * pct + 99) / 100, seen = 0;
        for (int i = 0; i < counts.length; i++) {
            seen += counts[i];
            if (seen >= need) return EDGE_US[i] / 1000;
        }
        return EDGE_US[EDGE_US.length - 1] / 1000;
    }

    private static void post(Context c, Account.Id id, String kind, String text) throws Exception {
        String build = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName;
        Account.request(c, id, "report", new JSONArray().put(kind).put(build == null ? "" : build).put(text), 30000);
    }

    /** a daemon thread that sends after a pause, at most once an hour (the app opening, the pet starting) */
    static void sendLater(final Context c, final long delayMs) {
        final Context app = c.getApplicationContext();
        SharedPreferences p = prefs(app);
        long now = System.currentTimeMillis();
        synchronized (Reports.class) {
            if (checkedOnce && now - p.getLong("checked_at", 0) < 3600000L) return;
            checkedOnce = true;
        }
        p.edit().putLong("checked_at", now).apply();
        Thread t = new Thread(() -> {
            try { Thread.sleep(delayMs); } catch (InterruptedException e) { return; }
            send(app);
        }, "aimon-reports");
        t.setDaemon(true);
        t.start();
    }
}
