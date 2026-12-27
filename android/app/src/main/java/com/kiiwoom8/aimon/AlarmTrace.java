package com.kiiwoom8.aimon;

import android.content.Context;

import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/* The morning-after trail of the alarms on this phone (docs/SERVER.md "알람"): which step a ring got to. The PC's half is
   aimon_alarm_trace.c, and a line is the same seven fields, so tools/alarm_trace.py reads both together:
     <ms UTC> \t <local time> \t phone \t <step> \t <alarm id or -> \t <fire, server clock ms, or 0> \t <k=v ... or ->
   Steps: armed (exact=0: Android refused the exact alarm) / disarmed, boot, awake (AlarmManager fired), skip (why it did not
   ring then), sound, volume, end, refused (the server did not take the answer: it rings again). No alarm's name is written.
   A trail must never cost a ring: every method here only takes the time and queues the rest for one thread of this class, whatever
   fails is dropped, and nothing is thrown at the caller. The file is in device-protected storage, so a ring before the first
   unlock after a reboot is in it too. `send` gives its end to the server, which keeps it for the account's PC. */
final class AlarmTrace {
    private AlarmTrace() {}

    static final int FILE_MAX = 32 * 1024, FILE_KEEP = 16 * 1024;   // over the first, only the end of it stays
    static final int SEND_MAX = 7000;                               // characters (server/Alarms.js TRAIL_MAX is a little more)
    static final long SEND_MS = 7 * 86400000L;                      // no older line leaves the phone

    interface Clock { long now(); }
    /** the fires that are still to ring (Alarms.schedule's plan) */
    interface Plan { boolean has(String id, long at); }
    interface Detail { String text() throws Exception; }

    /** the tests' clock and file; the phone's own otherwise */
    static volatile Clock clock = System::currentTimeMillis;
    static volatile File testFile;

    // one thread, a bounded queue, and a line too many is dropped
    private static final ThreadPoolExecutor WRITER = new ThreadPoolExecutor(1, 1, 0, TimeUnit.SECONDS, new ArrayBlockingQueue<>(64),
            r -> { Thread t = new Thread(r, "aimon-alarm-trace"); t.setDaemon(true); return t; }, new ThreadPoolExecutor.DiscardPolicy());
    private static final AtomicBoolean SENDING = new AtomicBoolean();
    static final long AGAIN_MS = 3600000L;
    private static volatile String sent = "";      // what the server has (this process), and since when
    private static volatile long sentAt;
    // what AlarmManager was last set for, as the file says it; the writer's thread only
    private static String armId;
    private static long armAt;
    private static boolean armExact;
    private static final java.util.LinkedHashSet<String> TOLD = new java.util.LinkedHashSet<>();   // every "id\tfire" told as armed and still ahead

    /* ------------------------------------------------------------ the steps */

    static void log(Context c, String step, String id, long fire, String detail) {
        log(c, step, id, fire, () -> detail);
    }

    /** `detail` is asked on the writer's thread */
    static void log(Context c, String step, String id, long fire, Detail detail) {
        try {
            final long ms = clock.now();
            WRITER.execute(() -> {
                try { add(file(c), line(ms, step, id, fire, detail.text())); } catch (Throwable ignored) { /* dropped */ }
            });
        } catch (Throwable ignored) { /* the ring goes on */ }
    }

    /** AlarmManager fired for this time; `busy`: another alarm rings, so this one waits */
    static void awake(Context c, String id, long at, boolean busy) {
        try {
            final long ms = clock.now();
            log(c, "awake", id, at, () -> "late=" + Math.max(0, ms + (testFile != null ? 0 : Alarms.offset(c)) - at) + (busy ? " busy=1" : ""));
        } catch (Throwable ignored) { /* the ring goes on */ }
    }

    /** AlarmManager holds this fire now ("" = none). It is told only when it changed: Alarms.schedule runs often. A fire that went
     *  before its time and is in no plan any more is `disarmed`; one that only waits behind a nearer one is not. */
    static void armed(Context c, String id, long at, boolean exact, Plan plan) {
        try {
            final long ms = clock.now();
            WRITER.execute(() -> {
                try {
                    File f = file(c);
                    if (armId == null) armLoad(f);
                    long server = ms + (testFile != null ? 0 : Alarms.offset(c));
                    for (java.util.Iterator<String> i = TOLD.iterator(); i.hasNext(); ) {   // not only the last one: a farther one may go too
                        String[] p = i.next().split("\t");
                        long fire = Long.parseLong(p[1]);
                        if (fire > server + Alarms.SAME_MS && plan.has(p[0], fire)) continue;
                        i.remove();
                        if (fire > server + Alarms.SAME_MS) add(f, line(ms, "disarmed", p[0], fire, "why=list"));
                    }
                    if (armId.equals(id) && armAt == at && armExact == exact) return;
                    if (!id.isEmpty()) add(f, line(ms, "armed", id, at, "exact=" + (exact ? 1 : 0)));
                    if (!id.isEmpty()) TOLD.add(id + "\t" + at);
                    armId = id;
                    armAt = at;
                    armExact = exact;
                } catch (Throwable ignored) { /* dropped */ }
            });
        } catch (Throwable ignored) { /* the alarm is set all the same */ }
    }

    /** the phone started: AlarmManager is empty, so the next `armed` is told again */
    static void boot(Context c) {
        log(c, "boot", "", 0, () -> { armId = ""; armAt = 0; return "-"; });
    }

    /* ------------------------------------------------------------ the file */

    static String line(long ms, String step, String id, long fire, String detail) {
        return ms + "\t" + new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date(ms)) + "\tphone\t" + step + "\t"
                + (id == null || id.isEmpty() ? "-" : id.replaceAll("[^A-Za-z0-9_-]", "_")) + "\t" + Math.max(0, fire) + "\t"
                + (detail == null || detail.isEmpty() ? "-" : detail.replaceAll("[^A-Za-z0-9_=.: -]", "_")) + "\n";
    }

    private static File file(Context c) {
        File f = testFile;
        return f != null ? f : new File(c.createDeviceProtectedStorageContext().getFilesDir(), "alarm-trace.log");
    }

    private static String text(File f) throws IOException {
        return f.isFile() ? new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8) : "";
    }

    private static void add(File f, String line) throws IOException {
        if (f.length() > FILE_MAX) {
            String end = end(text(f), FILE_KEEP);
            File tmp = new File(f.getPath() + ".tmp");
            try (FileOutputStream out = new FileOutputStream(tmp)) { out.write(end.getBytes(StandardCharsets.UTF_8)); }
            Files.move(tmp.toPath(), f.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        }
        try (FileOutputStream out = new FileOutputStream(f, true)) { out.write(line.getBytes(StandardCharsets.UTF_8)); }
    }

    /** the last whole lines, at most `max` characters */
    static String end(String s, int max) {
        if (s.length() <= max) return s;
        int cut = s.indexOf('\n', s.length() - max - 1);
        return cut < 0 ? "" : s.substring(cut + 1);
    }

    private static void armLoad(File f) throws IOException {
        armId = "";
        armAt = 0;
        TOLD.clear();
        for (String row : text(f).split("\n")) {
            String[] p = row.split("\t");
            if (p.length != 7) continue;
            if ("armed".equals(p[3])) { armId = p[4]; armAt = Long.parseLong(p[5]); armExact = p[6].contains("exact=1"); TOLD.add(p[4] + "\t" + p[5]); }
            else if ("boot".equals(p[3])) { armId = ""; armAt = 0; }
            else if ("disarmed".equals(p[3])) {
                TOLD.remove(p[4] + "\t" + p[5]);
                if (armId.equals(p[4])) { armId = ""; armAt = 0; }
            }
        }
    }

    /** waits at most this long for the lines so far */
    static boolean settle(long ms) {
        try {
            java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
            WRITER.execute(done::countDown);
            return done.await(ms, TimeUnit.MILLISECONDS);
        } catch (Throwable e) {
            return false;
        }
    }

    /** the tests: a new process */
    static void forget() { settle(5000); armId = null; }

    /** what may be sent: whole lines, none older than a week */
    static String recent(String all, long now) {
        StringBuilder b = new StringBuilder();
        for (String row : all.split("\n")) {
            int tab = row.indexOf('\t');
            try { if (tab > 0 && Long.parseLong(row.substring(0, tab)) >= now - SEND_MS) b.append(row).append('\n'); }
            catch (NumberFormatException ignored) { /* a torn line */ }
        }
        return end(b.toString(), SEND_MAX);
    }

    /* ------------------------------------------------------------ to the server */

    /** After the answers went out and after a read of the list, on a thread of its own: an answer or a receiver's few seconds never
     *  wait for it. Not while a ring goes (it asks the server every 3 s). */
    static void send(Context c) {
        if (Alarms.offline || !SENDING.compareAndSet(false, true)) return;
        try {
            Thread t = new Thread(() -> sendNow(c), "aimon-alarm-trace-send");
            t.setDaemon(true);
            t.start();
        } catch (Throwable e) {
            SENDING.set(false);
        }
    }

    private static void sendNow(Context c) {
        try {
            if (AlarmBoot.locked(c) || AlarmRing.ringing() || !Account.signedIn(c)) return;
            Account.Id owner = Account.current(c);
            if (owner == null) return;
            settle(2000);
            String was = AlarmBoot.prefs(c).getString("trailOf", "");
            if (!was.equals(owner.device)) {   // another account signed in: the trail so far is not its own
                if (!was.isEmpty()) { final File f = file(c); WRITER.execute(() -> { f.delete(); armId = ""; armAt = 0; TOLD.clear(); }); }
                AlarmBoot.prefs(c).edit().putString("trailOf", owner.device).apply();
                if (!was.isEmpty()) return;
            }
            String text = recent(text(file(c)), clock.now());
            if (!text.contains("\tphone\ta")) return;   // no `armed` or `awake`: nobody uses alarms here
            // the same text again each hour: "it was in touch after that time and has no line of it" is an answer too
            if (text.equals(sent) && Math.abs(clock.now() - sentAt) < AGAIN_MS) return;
            Alarms.call(c, owner, "alarmTrailPut", new JSONObject().put("text", text), 4000);
            sent = text;
            sentAt = clock.now();
        } catch (Throwable ignored) {   // offline: the next read of the list sends it
        } finally {
            SENDING.set(false);
        }
    }
}
