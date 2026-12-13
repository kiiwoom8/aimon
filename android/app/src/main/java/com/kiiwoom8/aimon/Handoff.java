package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.drawable.Icon;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.MediaPlayer;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.widget.Toast;

import androidx.core.content.ContextCompat;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.regex.Pattern;

/* Everyday tools between the account's PC and phone (docs/SERVER.md "Handoff"; the PC side is aimon_handoff.c and
   aimon_snap.c), each a module switched on the web page's 모듈 tab (document `modules`, off by default):

     clip     클립보드 보내기. The 파일 보내기 card's 클립보드 보내기 (ParcelActivity; no bubble item since 2026-12-12, the 메모 tool until 2026-12-13) starts ClipActivity (a transparent activity: Android 10+ lets only an app in
              front read the clipboard), the share sheet's 클립보드로 sends the shared text, both to the PC as the relay message
              `clip` (text <= 400 bytes; more, or an image, as a parcel named aimon-clip-*). A `clip` from the PC goes into this
              clipboard (writing is allowed in the background) with a card beside her; one http(s) address gets a card with 열기
              (Android blocks a background activity start, the tap opens it). Never sent on every copy.
     notif    알림 보기. NotifyMirror (a NotificationListenerService) sends the notifications of the apps chosen in NotifyActivity.
     find     폰 찾기. The PC's `find` rings this phone up to 30 s on the alarm stream, at full volume (restored after), with
              vibration and a heads-up notification whose 찾았어요 button, or a tap on her, stops it.
     battery  폰 배터리. The battery % and charging go into this phone's menu document (`m-<device>`, key `bat`) on a change of
              5 points or plugging, at most every 5 minutes (the service's publishMenu asks battery()).

   The relay (web/relay.py) is the fast lane: this class runs its own long poll beside the presence one (TailmonService's runs
   only while the screen is on), only while a module that listens (clip, find) is on. Messages are accepted once (by + k), never
   older than 30 s, only when `to` is this phone or empty. All of them pass through the relay's memory unencrypted for up to a
   minute (privacy page). */
final class Handoff {
    static final int CLIP_MAX = 400, MSG_MAX = 508, TITLE_MAX = 60, TEXT_MAX = 160, APP_MAX = 24;
    private static final long FIND_MS = 30000, BATTERY_GAP_MS = 5 * 60000;
    private static final String CHANNEL_FIND = "aimon_find";
    private static final int FIND_NOTE = 7010;
    private static final String STOP = "com.kiiwoom8.aimon.FIND_STOP";
    private static final Pattern URL = Pattern.compile(
            "^https?://[^\\s/?#:@<>\"\\u0000-\\u001f\\u007f][^\\s<>\"\\u0000-\\u001f\\u007f]*$", Pattern.CASE_INSENSITIVE);

    interface Host {
        void card(Parcels.Arrival a);   // any thread: a card beside her (a notification while she is not shown)
        void changed();                 // any thread: this phone's menu document should be published (the battery)
    }

    private static volatile Handoff current;
    private static final java.util.concurrent.ExecutorService SENDER = java.util.concurrent.Executors.newSingleThreadExecutor();

    private final Context ctx;
    private final Host host;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ArrayDeque<String> seen = new ArrayDeque<>();   // accepted messages: by/k
    private Thread poller;
    private volatile boolean stopped;
    // find
    private MediaPlayer player;
    private Vibrator vibrator;
    private int savedVolume = -1;
    private String finder = "";
    private boolean finding;
    // battery
    private int pubPct = -1;
    private boolean pubChg, pending;
    private long pubAt;

    Handoff(Context service, Host host) {
        this.ctx = service.getApplicationContext();
        this.host = host;
    }

    /* ------------------------------------------------------------ module switches and small rules (pure) */

    static JSONObject modules(Context c) { return Account.modules(c); }

    static boolean moduleOn(Context c, String key) { return Account.modules(c).optInt(key, 0) == 1; }

    /** one http or https address, nothing else (the PC's ho_is_url): trimmed, a host, no space or control character, <= 2000 bytes */
    static boolean isUrl(String s) {
        if (s == null) return false;
        String t = s.trim();
        return t.length() >= 8 && t.getBytes(StandardCharsets.UTF_8).length <= 2000 && URL.matcher(t).matches();
    }

    /** the text cut to `chars` characters and `bytes` UTF-8 bytes, never in the middle of a character */
    static String fit(String s, int chars, int bytes) {
        if (s == null) return "";
        StringBuilder out = new StringBuilder();
        int n = 0, b = 0;
        for (int i = 0; i < s.length() && n < chars; ) {
            int cp = s.codePointAt(i), w = new String(Character.toChars(cp)).getBytes(StandardCharsets.UTF_8).length;
            if (b + w > bytes) break;
            out.appendCodePoint(cp);
            b += w;
            n++;
            i += Character.charCount(cp);
        }
        return out.toString();
    }

    /** the size the relay counts: UTF-8 bytes of the compact JSON, where org.json's `\/` is the one byte it parses to */
    static int canon(JSONObject m) { return m.toString().replace("\\/", "/").getBytes(StandardCharsets.UTF_8).length; }

    private static String nonce() { return java.util.UUID.randomUUID().toString().replace("-", "").substring(0, 16); }

    /** a message of this phone: {t, to?, by, k} */
    static JSONObject message(Context c, String t, String to) throws org.json.JSONException {
        JSONObject m = new JSONObject().put("t", t).put("by", Account.device(c)).put("k", nonce());
        if (to != null && !to.isEmpty()) m.put("to", to);
        return m;
    }

    /** sends a message by the relay in the background (never retried: it is only good for a minute); false when it cannot be sent */
    static boolean relay(Context c, JSONObject m) {
        final Context app = c.getApplicationContext();
        final String chan = Account.cache(app).getString("relay", "");
        if (!chan.matches("[0-9a-f]{64}") || canon(m) > 512) return false;
        try {
            final JSONObject body = new JSONObject().put("ch", chan).put("m", m);
            SENDER.execute(() -> {
                try { Relay.post(app, "send", body, 6000); } catch (Exception ignored) { /* no fast lane now */ }
            });
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    /* ------------------------------------------------------------ start and stop (TailmonService) */

    void start() {
        current = this;
        stopped = false;
        ctx.registerReceiver(batteryReceiver, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        poller = new Thread(this::poll, "aimon-handoff");
        poller.start();
    }

    void stop() {
        stopped = true;
        if (current == this) current = null;
        try { ctx.unregisterReceiver(batteryReceiver); } catch (Exception ignored) { /* not registered */ }
        if (poller != null) poller.interrupt();
        stopFind(false);
    }

    /** the relay's long poll for the modules that listen; `after` -1 only asks for the channel's latest id */
    private void poll() {
        long after = -1, backoff = 1000;
        while (!stopped) {
            try {
                String chan = Account.cache(ctx).getString("relay", "");
                if (!Account.signedIn(ctx) || chan.isEmpty() || !(moduleOn(ctx, "clip") || moduleOn(ctx, "find"))) {
                    after = -1;
                    Thread.sleep(5000);
                    continue;
                }
                JSONObject v = Relay.post(ctx, "wait", new JSONObject().put("ch", chan).put("after", after)
                        .put("ms", after < 0 ? 0 : 25000), 35000);
                after = v.getLong("last");
                backoff = 1000;
                long now = v.optLong("now");
                JSONArray msgs = v.optJSONArray("msgs");
                for (int i = 0; msgs != null && i < msgs.length(); i++) {
                    final JSONObject m = msgs.getJSONObject(i);
                    if (now > 0 && m.optLong("at") > 0 && now - m.optLong("at") > 30000) continue;   // older than 30 s
                    main.post(() -> { if (!stopped) onMessage(m); });
                }
            } catch (InterruptedException e) {
                return;
            } catch (Exception e) {
                after = -1;
                try { Thread.sleep(backoff); } catch (InterruptedException done) { return; }
                backoff = Math.min(backoff * 2, 30000);
            }
        }
    }

    /* ------------------------------------------------------------ a message for this phone (main thread) */

    private void onMessage(JSONObject m) {
        String t = m.optString("t"), by = m.optString("by"), k = m.optString("k"), to = m.optString("to"), me = Account.device(ctx);
        if (by.isEmpty() || k.isEmpty() || by.equals(me) || me.isEmpty() || !Account.signedIn(ctx)) return;
        if (!to.isEmpty() && !to.equals(me)) return;
        if (!"clip".equals(t) && !"find".equals(t)) return;
        String key = by + "/" + k;
        if (seen.contains(key)) return;
        seen.add(key);
        if (seen.size() > 32) seen.poll();
        if ("clip".equals(t) && moduleOn(ctx, "clip")) clipArrived(m.optString("x"));
        else if ("find".equals(t) && moduleOn(ctx, "find")) {
            if (m.optInt("on", 1) == 0) stopFind(false);
            else startFind(by);
        }
    }

    private Parcels.Arrival card(String when, String title, Intent open) {
        Parcels.Arrival a = new Parcels.Arrival();
        a.when = when;
        a.title = title;
        a.openable = open != null;
        a.open = open != null ? open : new Intent(ctx, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);   // a notification's tap
        return a;
    }

    /** a text from the PC: into the clipboard, then a card; one address gets 열기 */
    void clipArrived(String text) {
        if (text.isEmpty()) return;
        try {
            ClipboardManager cm = ctx.getSystemService(ClipboardManager.class);
            cm.setPrimaryClip(ClipData.newPlainText("Aimon", text));
        } catch (RuntimeException e) {
            return;   // the clipboard refused (a vendor's rule): nothing was put, nothing is claimed
        }
        String shown = fit(text.replaceAll("[\\p{Cntrl}]+", " ").trim(), 40, 200);
        if (shown.length() < text.trim().length()) shown += "…";
        Intent open = null;
        if (isUrl(text)) open = new Intent(Intent.ACTION_VIEW, Uri.parse(text.trim())).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        host.card(card(Tx.t("CLIP_IN"), shown, open));
    }

    /** a file named aimon-clip-* that arrived by parcel (TailmonService.parcelArrived): a text or an image into the clipboard.
     *  True = handled (no file card). A text file is deleted afterwards; an image stays where it was saved. */
    boolean parcelArrived(String name, String mime, Uri uri) {
        if (name == null || !name.startsWith("aimon-clip-") || !moduleOn(ctx, "clip")) return false;
        try {
            if (name.endsWith(".txt")) {
                try (java.io.InputStream in = ctx.getContentResolver().openInputStream(uri)) {
                    if (in == null) return false;
                    java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        out.write(buf, 0, n);
                        if (out.size() > 1024 * 1024) return false;   // too long for a clipboard: a file as any other
                    }
                    String text = new String(out.toByteArray(), StandardCharsets.UTF_8);
                    clipArrived(text);
                }
                try { ctx.getContentResolver().delete(uri, null, null); } catch (RuntimeException ignored) { /* stays in Downloads */ }
                return true;
            }
            if (mime != null && mime.startsWith("image/")) {
                ctx.getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newUri(ctx.getContentResolver(), "Aimon", uri));
                host.card(card(Tx.t("CLIP_IN"), Tx.t("CLIP_IMAGE"), null));
                return true;
            }
        } catch (Exception e) {
            return false;
        }
        return false;
    }

    /* ------------------------------------------------------------ sending the clipboard (ClipActivity) */

    /** The PC to send to: the online PC seen last (whoami), or null. Worker thread. */
    private static String pickPc(Context app) throws Exception {
        Account.Id id = Account.ensure(app);
        JSONObject who = Account.request(app, id, "whoami", new JSONArray(), 30000);
        JSONArray devices = who.optJSONArray("devices");
        String best = null;
        long bestSeen = -1;
        for (int i = 0; devices != null && i < devices.length(); i++) {
            JSONObject d = devices.optJSONObject(i);
            if (d == null || d.optBoolean("me") || !"pc".equals(d.optString("kind")) || !d.optBoolean("online", true)) continue;
            if (d.optLong("seen") > bestSeen) { bestSeen = d.optLong("seen"); best = d.optString("device"); }
        }
        return best;
    }

    /** Sends the clipboard text (or, with no text, the image `image`) of the activity in front to the PC, then finishes it.
     *  Short text by the relay, anything else as a parcel (the service carries it). Toasts how it went. */
    static void sendClip(final Activity a, final String text, final Uri image) {
        final Context app = a.getApplicationContext();
        new Thread(() -> {
            String say;
            Intent parcel = null;
            try {
                if (!moduleOn(app, "clip")) {
                    say = Tx.t("CLIP_OFF");
                } else {
                    String pc = pickPc(app);
                    if (pc == null) {
                        say = Tx.t("CLIP_NO_PC");
                    } else if (image != null && (text == null || text.trim().isEmpty())) {
                        parcel = parcelIntent(app, pc, image);
                        say = Tx.t("CLIP_FILE");
                    } else if (text == null || text.trim().isEmpty()) {
                        say = Tx.t("CLIP_EMPTY");
                    } else {
                        JSONObject m = message(app, "clip", pc).put("x", text);
                        if (text.getBytes(StandardCharsets.UTF_8).length <= CLIP_MAX && canon(m) <= MSG_MAX && relay(app, m)) {
                            say = Tx.t("CLIP_SENT");
                        } else {   // too long for the relay: a text file as a parcel
                            File dir = new File(app.getCacheDir(), "handoff");
                            dir.mkdirs();
                            File f = new File(dir, "aimon-clip-" + System.currentTimeMillis() + ".txt");
                            try (FileOutputStream out = new FileOutputStream(f)) { out.write(text.getBytes(StandardCharsets.UTF_8)); }
                            parcel = parcelIntent(app, pc, Uri.fromFile(f));
                            parcel.putExtra("own", true);
                            say = Tx.t("CLIP_FILE");
                        }
                    }
                }
            } catch (Exception e) {
                say = Account.message(e);
            }
            final String shown = say;
            final Intent go = parcel;
            a.runOnUiThread(() -> {
                Toast.makeText(app, shown, Toast.LENGTH_SHORT).show();
                if (go != null) {
                    try { ContextCompat.startForegroundService(a, go); } catch (RuntimeException ignored) { /* the service is not allowed to start now */ }
                }
                a.finish();
            });
        }, "aimon-clip-send").start();
    }

    private static Intent parcelIntent(Context app, String to, Uri uri) {
        ClipData clip = ClipData.newRawUri("", uri);
        Intent go = new Intent(app, TailmonService.class).setAction(TailmonService.PARCEL).putExtra("to", to)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        go.setClipData(clip);   // returns void: not in the chain
        return go;
    }

    /** TailmonService.parcelSend: a file of this app's own handoff folder (a long clipboard text) may be read though it is no content address */
    static boolean ownFile(Context c, Uri u) {
        try {
            if (u == null || !"file".equals(u.getScheme()) || u.getPath() == null) return false;
            File dir = new File(c.getCacheDir(), "handoff").getCanonicalFile();
            return new File(u.getPath()).getCanonicalPath().startsWith(dir.getPath() + File.separator);
        } catch (Exception e) {
            return false;
        }
    }

    /* ------------------------------------------------------------ 폰 찾기 */

    boolean finding() { return finding; }

    /** a tap on her while it rings: it stops (main thread); true = it was ringing */
    boolean stopFindByTap() {
        if (!finding) return false;
        stopFind(true);
        return true;
    }

    private void startFind(String by) {
        finder = by;
        main.removeCallbacks(findEnd);
        if (!finding) {
            finding = true;
            AudioAttributes aa = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build();
            try {   // the alarm stream at full volume, put back afterwards: it rings on silent and with the volume down
                AudioManager am = ctx.getSystemService(AudioManager.class);
                savedVolume = am.getStreamVolume(AudioManager.STREAM_ALARM);
                am.setStreamVolume(AudioManager.STREAM_ALARM, am.getStreamMaxVolume(AudioManager.STREAM_ALARM), 0);
            } catch (RuntimeException e) {
                savedVolume = -1;   // Do Not Disturb may refuse: it rings at the volume it has
            }
            try {
                Uri tone = RingtoneManager.getActualDefaultRingtoneUri(ctx, RingtoneManager.TYPE_ALARM);
                if (tone == null) tone = RingtoneManager.getActualDefaultRingtoneUri(ctx, RingtoneManager.TYPE_RINGTONE);
                if (tone == null) tone = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_NOTIFICATION);
                player = new MediaPlayer();
                player.setAudioAttributes(aa);
                player.setDataSource(ctx, tone);
                player.setLooping(true);
                player.prepare();
                player.start();
            } catch (Exception e) {
                if (player != null) { try { player.release(); } catch (RuntimeException ignored) { /* gone */ } player = null; }
            }
            try {
                vibrator = ctx.getSystemService(Vibrator.class);
                if (vibrator != null) vibrator.vibrate(VibrationEffect.createWaveform(new long[]{0, 700, 500}, 0), aa);
            } catch (RuntimeException ignored) { /* no vibrator */ }
            notifyFind();
        }
        main.postDelayed(findEnd, FIND_MS);
        try {
            JSONObject ack = message(ctx, "finding", by).put("on", 1);
            relay(ctx, ack);
        } catch (Exception ignored) { /* never happens: plain strings */ }
    }

    private final Runnable findEnd = () -> stopFind(false);

    /** the alarm ends (30 s, the PC's stop, her tap or the notification's button); byUser tells the PC it was found */
    void stopFind(boolean byUser) {
        main.removeCallbacks(findEnd);
        if (!finding) return;
        finding = false;
        if (player != null) {
            try { player.stop(); } catch (RuntimeException ignored) { /* never started */ }
            try { player.release(); } catch (RuntimeException ignored) { /* gone */ }
            player = null;
        }
        if (vibrator != null) { try { vibrator.cancel(); } catch (RuntimeException ignored) { /* gone */ } vibrator = null; }
        if (savedVolume >= 0) {
            try { ctx.getSystemService(AudioManager.class).setStreamVolume(AudioManager.STREAM_ALARM, savedVolume, 0); }
            catch (RuntimeException ignored) { /* Do Not Disturb */ }
            savedVolume = -1;
        }
        ctx.getSystemService(NotificationManager.class).cancel(FIND_NOTE);
        try {
            if (!finder.isEmpty()) relay(ctx, message(ctx, byUser ? "found" : "finding", finder).put("on", 0));
        } catch (Exception ignored) { /* never happens */ }
    }

    /** the heads-up notification: 찾았어요 stops the alarm (Android may not start an activity from here, so no full-screen intent) */
    private void notifyFind() {
        NotificationManager nm = ctx.getSystemService(NotificationManager.class);
        NotificationChannel ch = new NotificationChannel(CHANNEL_FIND, Tx.t("FIND_CHANNEL"), NotificationManager.IMPORTANCE_HIGH);
        ch.setSound(null, null);
        ch.enableVibration(false);
        nm.createNotificationChannel(ch);
        PendingIntent stop = PendingIntent.getBroadcast(ctx, 7011, new Intent(ctx, Stop.class).setAction(STOP),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification n = new Notification.Builder(ctx, CHANNEL_FIND)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle(Tx.t("FIND_TITLE"))
                .setContentText(Tx.t("FIND_TEXT"))
                .setCategory(Notification.CATEGORY_ALARM)
                .setOngoing(true)
                .setTimeoutAfter(FIND_MS + 2000)
                .setContentIntent(stop)
                .addAction(new Notification.Action.Builder(Icon.createWithResource(ctx, R.drawable.ic_tailmon), Tx.t("FIND_STOP"), stop).build())
                .build();
        nm.notify(FIND_NOTE, n);
    }

    /** the notification's 찾았어요 */
    public static final class Stop extends BroadcastReceiver {
        @Override public void onReceive(Context c, Intent i) {
            final Handoff h = current;
            if (h != null) h.main.post(() -> h.stopFind(true));
        }
    }

    /* ------------------------------------------------------------ 폰 배터리 */

    private final BroadcastReceiver batteryReceiver = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent intent) {
            if (moduleOn(ctx, "battery") && update(intent)) host.changed();
        }
    };

    /** applies the reading to the published value when the rules allow (>= 5 points or plugging, at most every 5 minutes) */
    private synchronized boolean update(Intent b) {
        if (b == null) return false;
        int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1), scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
        if (level < 0 || scale <= 0) return false;
        int pct = Math.round(level * 100f / scale);
        boolean chg = b.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0;
        long now = SystemClock.elapsedRealtime();
        boolean first = pubPct < 0;
        if (!first && Math.abs(pct - pubPct) < 5 && chg == pubChg) return false;
        if (!first && now - pubAt < BATTERY_GAP_MS) return false;
        pubPct = pct;
        pubChg = chg;
        pubAt = now;
        pending = true;
        return true;
    }

    /** {p, c} for the menu document's `bat`, or null while the module is off; asks the sticky reading first */
    synchronized JSONObject battery() {
        if (!moduleOn(ctx, "battery")) { pubPct = -1; return null; }
        update(ctx.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED)));
        try {
            return pubPct < 0 ? null : new JSONObject().put("p", pubPct).put("c", pubChg ? 1 : 0);
        } catch (org.json.JSONException e) {
            return null;
        }
    }

    /** a new battery value waits to be published (even with the screen off); read once */
    synchronized boolean takePending() {
        boolean p = pending;
        pending = false;
        return p;
    }
}
