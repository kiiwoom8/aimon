package com.kiiwoom8.aimon;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.ClipData;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.content.pm.ServiceInfo;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.os.PowerManager;
import android.provider.Settings;
import android.util.DisplayMetrics;
import android.view.Choreographer;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Toast;

import androidx.core.content.ContextCompat;

import org.json.JSONArray;
import org.json.JSONObject;


/* Runs the shared pet core on the main thread. Network workers use the account selected in Aimon.
   Never on two screens (docs/SERVER.md "Presence"), fail closed: she shows only while this phone is signed in with
   Google, owns her, the presence says `clear` (the last holder disappeared and released her, or its lease ran out) and
   a reply confirmed the lease less than lease - 30 s ago, counted from when that request was sent. A handoff fades
   her out; once she is off screen the phone releases her to the next holder. The phone also publishes its menu
   (m-android-<id>) for the web page and runs the commands the page sends (c-android-<id>).
   The relay (web/relay.py, docs/SERVER.md "Relay"; the rules are in tailmon_presence.c): the devices also tell each
   other what they do through a fast lane on the web page's host, so a hand-over need not wait for the server's
   answers (1.2-1.7 s each from Korea). `summon` (someone asked for her at device `to`): the holder walks off at once
   and says `gone`; `gone`: the device she was shown on has just hidden her, and the target shows her at once, ahead of
   the server, which only confirms; `cancel`: the server refused the summon. The server stays the authority: a relay
   message never shows her without a `gone` from the device last known as her holder (or a presence that said nobody
   has her), and a device that hid for a summon shows her again only after HOLD_MS and through its own renew. */
public class TailmonService extends Service {
    static final String ON = "com.kiiwoom8.aimon.TAILMON_ON", SEND = "com.kiiwoom8.aimon.TAILMON_SEND",
            CALL = "com.kiiwoom8.aimon.TAILMON_CALL", OFF = "com.kiiwoom8.aimon.TAILMON_OFF", START = "com.kiiwoom8.aimon.TAILMON_START",
            SUMMON = "com.kiiwoom8.aimon.TAILMON_SUMMON", PARCEL = "com.kiiwoom8.aimon.TAILMON_PARCEL";
    private static final String CHANNEL = "pet";   // "tailmon" until 2026-12-03 (deleted in onCreate)
    private static final int NOTE_ID = 7301;
    private static final long RENEW_MS = 30000, MARGIN_MS = 30000, CHECK_MS = 5 * 60000, PENDING_MS = 5000,
            MENU_BEAT_MS = 10 * 60000;
    private static final float CAT_DP = 170;   // her window; 96 until 2026-11-30 ("too small"), 150 for the old cat,
                                               // 170 for Nyamo (she fills 3/4 of her square cell)

    private static volatile TailmonService instance;

    private final Handler main = new Handler(Looper.getMainLooper());
    private HandlerThread netThread;
    private Handler net;
    private Thread poller;
    private volatile boolean polling, screenOn = true;
    private volatile int pollGen;         // a long-poll thread stops when a newer one starts
    private volatile boolean destroyed;

    private String me;
    private JSONObject doc;               // the newest tailmon/presence seen (main thread)
    private volatile String problem = "";          // a line for the notification when something is missing
    private TailmonBrain brain;
    private WindowManager wm;
    private CatView view;
    private PetBubble bubble;             // the PC bubble on the phone (tap her)
    private SummonWidget widget;          // the orb on screen while she is elsewhere (tap: 이 폰으로 소환)
    private KeyboardWatch keyboard;       // the on-screen keyboard: she (and the orb) step aside while it is up
    private boolean typing;               // the keyboard is up (KeyboardWatch)
    private boolean answered;             // the server answered since this service started (the widget waits for it)
    /* the orb's feedback after a tap (as aimon_widget.c): 소환 중… until she shows here (15 s at most), else the reason */
    private static final long SUMMON_MS = 15000, SUMMON_FAIL_MS = 2600, SUMMON_POLL_MS = 1000;
    private long summonAt;                // elapsedRealtime of the summon in progress, 0 = none
    private boolean summonFailing;        // the failure label is showing
    private WindowManager.LayoutParams lp;
    private boolean attached, present;    // present: she should be here (this phone owns her)
    private boolean looping;
    private long lastFrame;
    private boolean savingPower;          // battery mode is on now (updatePower): about 30 fps
    private static final long FRAME_NS = 16_000_000L, FRAME_SAVER_NS = 30_000_000L;
    // the home-screen widget's name, level and EXP bar: whoami's active pet (refreshForm) moved on by the account exp the
    // long poll brings (apply), so the bar grows as she earns
    private String petName = "";
    private long petExp = -1;             // the pet's own exp when last read (+ what the long poll added since), -1 = unknown
    private long petExpPres;              // the account's exp at that read (the presence document's)
    private int petLevelRead;             // whoami's level, for a server that does not send the exp
    private long shownMs, shownAt;        // exp: ms she was on the lit screen since the last report
    private long validUntil;              // elapsedRealtime until which a reply confirmed her lease here
    private long hiddenLeaseSeq = -1;     // a local deadline hid her during this ownership
    private boolean fromDark;             // the screen went off since she was last shown: the next showing teleports in
    // The fastest switch (Kim 2026-12-03: "i need the fastest switch between pc and mobile"; "remains there as if it
    // were there even when screen is off"): at screen off she is parked (the server counts her as gone, so the PC in
    // use takes her at once) but stays drawn on the dark screen; at screen on she simply carries on.
    private volatile boolean parkedHere;  // parked at screen off and still drawn here
    private long pendingUntil;            // shown ahead of a claim's answer (or back from a dark park) until this time
    private volatile long darkSince;      // elapsedRealtime of the last screen off
    private volatile long pollOkAt;       // elapsedRealtime of the last long-poll answer
    private boolean freeElsewhere;        // the last doc: another device parked her, its lease lapsed, or nobody has her
    private String homeWhere = "";          // the last doc: where she is when not here ("PC 집에 있어요"), "" = nowhere known
    private long docNow;                  // server time of the last applied doc: an older answer arriving late is dropped
    private static final long DARK_POLL_MS = 10 * 60000L, FRESH_MS = 35000, AHEAD_MS = 10000;
    // the relay (see the class comment); main thread unless noted
    private static final long HOLD_MS = 15000;   // hidden for a relay summon: no arrival from a renew before this is over
    private HandlerThread relayNet;               // relay sends, apart from the server calls
    private Handler relaySender;
    private Thread relayPoller;                   // the relay's long poll, with the server's (pollGen, pollAllowed)
    private volatile String relayChan = "";       // the account's relay channel (64 hex), "" = not known yet
    private String knownDev = "";                 // the last doc: the device that may still show her (its owner, or `from` while this phone is named and not clear)
    private boolean knownFree;                    // ... and the last doc said nobody shows her
    private boolean prov;                         // shown on a relay `gone` ahead of the server, until a doc confirms her or pendingUntil
    private long provBase;                        // the presence seq she was shown on: a long-poll doc that is not newer is stale
    private String provFrom = "";                 // the device whose `gone` showed her
    private long holdUntil;                       // elapsedRealtime until which she stays hidden for a relay summon, 0 = none
    private String holdTo = "", holdRe = "";    // ... for this device, answering the summon with this nonce
    private String summonK = "";                  // the nonce of this phone's last relay summon (`gone` and `cancel` answer it)
    private final java.util.ArrayDeque<String> cancelled = new java.util.ArrayDeque<>();   // its summons that failed: a late `gone` for one is ignored
    private final java.util.ArrayDeque<String> relaySeen = new java.util.ArrayDeque<>();   // accepted messages: sender/nonce
    private long lastRenew;               // elapsedRealtime of the last renew sent
    private static final long RENEW_SOON_MS = 20000, RENEW_RETRY_MS = 5000;   // as tailmon_presence.c
    private boolean releaseDue;           // the presence names this phone as `from`, not released yet
    private String menuSent = "";         // the menu JSON last stored for the web page
    private long menuAt;
    private float density;
    private String form = "nyamo";         // the active Aimon's form the bundle/pack shows (docs/SPECIES.md 8)
    private long formChecked;              // elapsedRealtime of the last whoami form read
    private long lastExp = -1;             // the exp the last presence document showed (a hatch or evolve moves it)

    /* ------------------------------------------------------------ settings and entry points */

    static SharedPreferences prefs(Context c) { return c.getSharedPreferences("tailmon", Context.MODE_PRIVATE); }

    /** On unless the user turned it off (turnOff / OFF write false): the overlay defaults to on (Kim 2026-12-03). Every
     *  starter also needs the overlay permission and the sign-in (TailmonBoot, MainActivity.onResume, onStartCommand). */
    static boolean enabled(Context c) { return prefs(c).getBoolean("on", true); }

    /** Start with the phone (TailmonBoot): on unless the user turned it off in 설정 → 이 폰 (Kim 2026-12-03: "on both pc
     *  and phone, implement as start app"). Each phone's own, like her size. */
    static boolean bootStart(Context c) { return prefs(c).getBoolean("boot", true); }

    static void setBootStart(Context c, boolean on) { prefs(c).edit().putBoolean("boot", on).apply(); }

    /** Battery mode (Kim 2026-12-04, pet ideas): on battery saver, or under 20 % and not charging, she draws at about
     *  30 frames a second instead of every refresh; plugged in, she is back to normal. On unless the user turned it
     *  off in 설정 → 이 폰, each phone's own (a battery is a device's, like her size). */
    static boolean batterySaver(Context c) { return prefs(c).getBoolean("saver", true); }

    static void setBatterySaver(Context c, boolean on) {
        prefs(c).edit().putBoolean("saver", on).apply();
        TailmonService s = instance;
        if (s != null) s.main.post(s::updatePower);
    }

    static void start(Context c, String action) {
        ContextCompat.startForegroundService(c, new Intent(c, TailmonService.class).setAction(action));
    }

    static void turnOn(Context c) {
        prefs(c).edit().putBoolean("on", true).apply();
        start(c, ON);
    }

    /** 소환: the pet comes to this phone (she disappears from the PC first) */
    static void summon(Context c) {
        prefs(c).edit().putBoolean("on", true).apply();
        start(c, SUMMON);
    }

    static void turnOff(Context c) {
        prefs(c).edit().putBoolean("on", false).apply();
        c.stopService(new Intent(c, TailmonService.class));
    }

    /** A successful pairing switches the running overlay to the linked pet. */
    static void keyChanged(Context c) {
        TailmonService s = instance;
        if (s != null) s.main.post(s::accountChanged);
    }

    /* ------------------------------------------------------------ lifecycle */

    @Override
    public void onCreate() {
        super.onCreate();
        Tx.init(this);
        shownLang = Tx.lang();
        instance = this;
        me = Account.device(this);
        density = getResources().getDisplayMetrics().density;
        // Android needs a notification while the pet runs. Since 2026-12-03 (Kim: "remove notification (containing pc 로
        // 보내기 and 종료), as widget will replace that") it has no buttons and sits in a minimized, silent channel with no
        // status-bar icon; the widget and the bubble do 소환 and 종료. A channel's importance cannot be lowered once
        // made, so the old "tailmon" channel is deleted and "pet" replaces it; the user may switch "pet" off entirely.
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.deleteNotificationChannel("tailmon");
        NotificationChannel ch = new NotificationChannel(CHANNEL, Tx.t("N_CHANNEL"), NotificationManager.IMPORTANCE_MIN);
        ch.setDescription(Tx.t("N_CHANNEL_DESC"));
        ch.setShowBadge(false);
        ch.setSound(null, null);
        ch.enableVibration(false);
        nm.createNotificationChannel(ch);
        if (Build.VERSION.SDK_INT >= 34) startForeground(NOTE_ID, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(NOTE_ID, notification());

        netThread = new HandlerThread("tailmon-net");
        netThread.start();
        net = new Handler(netThread.getLooper());
        relayNet = new HandlerThread("tailmon-relay");
        relayNet.start();
        relaySender = new Handler(relayNet.getLooper());
        parcelUp = new HandlerThread("tailmon-parcel-up");
        parcelUp.start();
        parcelSender = new Handler(parcelUp.getLooper());
        parcelDown = new HandlerThread("tailmon-parcel-down");
        parcelDown.start();
        parcelReceiver = new Handler(parcelDown.getLooper());
        relayChan = Account.cache(this).getString("relay", "");
        wm = getSystemService(WindowManager.class);
        Rect s = screenBounds(), w = workArea();
        sizeLimit = stepsThatFit(density, Math.min(s.width(), s.height()), null);
        petSize = Math.min(size(this), sizeLimit);
        brain = new TailmonBrain(this, catPx(petSize), w, s, homeX(), homeY());
        measureSizeMax();   // the form showing may be smaller than the partner canvas
        brain.flags(roaming(), playing());
        bubble = new PetBubble(this, wm, bubbleHost);
        widget = new SummonWidget(this, wm, prefs(this), new SummonWidget.Host() {
            @Override public void summon() { summonHere(); }
            @Override public void openWeb() { openApp(""); }
            @Override public void quit() { turnOff(TailmonService.this); }
        });
        keyboard = new KeyboardWatch(this, wm, this::typingChanged);
        // the 화면 녹화 module's 아이몬만 mode draws her where she stands, on green (ScreenRecorder)
        ScreenRecorder.setPetPainter(c -> {
            if (!attached || !present || brain == null || !brain.visible() || brain.typingGone()) return false;
            c.save();
            c.translate(lp.x, lp.y);
            brain.draw(c, brain.width(), brain.height());
            c.restore();
            return true;
        });

        IntentFilter f = new IntentFilter();
        f.addAction(Intent.ACTION_SCREEN_OFF);
        f.addAction(Intent.ACTION_SCREEN_ON);
        f.addAction(Intent.ACTION_USER_PRESENT);
        ContextCompat.registerReceiver(this, screen, f, ContextCompat.RECEIVER_NOT_EXPORTED);
        IntentFilter pf = new IntentFilter();
        pf.addAction(Intent.ACTION_BATTERY_CHANGED);
        pf.addAction(Intent.ACTION_POWER_CONNECTED);
        pf.addAction(Intent.ACTION_POWER_DISCONNECTED);
        pf.addAction(PowerManager.ACTION_POWER_SAVE_MODE_CHANGED);
        ContextCompat.registerReceiver(this, power, pf, ContextCompat.RECEIVER_NOT_EXPORTED);
        updatePower();
        getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network);
        screenOn = getSystemService(PowerManager.class).isInteractive();
        main.post(count);
        main.postDelayed(updateCheck, 60000);
        main.postDelayed(agendaTick, 4000);
        Reports.install(this);   // opt-in crash and frame-pacing reports: sent only while the account's reports setting is on
        main.postDelayed(reportCheck, 90000);
        main.postDelayed(engageTick, 5000);

        String last = Account.cache(this).getString("doc", null);   // offline: who had her (she shows only after a reply)
        if (last != null) try { apply(new JSONObject(last), 0); } catch (Exception ignored) {}
        main.postDelayed(formCheck, 2000);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? START : String.valueOf(intent.getAction());
        if (OFF.equals(action) || !enabled(this)) {
            prefs(this).edit().putBoolean("on", false).apply();
            stopSelf();
            return START_NOT_STICKY;
        }
        if (!Settings.canDrawOverlays(this)) {
            problem = Tx.t("P_OVERLAY");
            refreshNotification();
            return START_STICKY;
        }
        if (!Account.signedIn(this)) {   // Google only: no pet before the sign-in
            problem = Tx.t("P_LOGIN");
            present = false;
            hide();
            refreshNotification();
            return START_STICKY;
        }
        problem = "";
        keyboard.start();   // once; it needs the overlay permission checked above
        if (SUMMON.equals(action) || CALL.equals(action)) summonHere();
        else if (ON.equals(action)) claim("input");
        else if (SEND.equals(action)) send();
        else if (PARCEL.equals(action)) parcelSend(intent);
        else get();
        online();
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        instance = null;
        sizeLimit = 0;
        destroyed = true;
        polling = false;
        main.removeCallbacksAndMessages(null);
        try { unregisterReceiver(screen); } catch (Exception ignored) {}
        try { unregisterReceiver(power); } catch (Exception ignored) {}
        try { getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network); } catch (Exception ignored) {}
        stopLoop();
        ScreenRecorder.setPetPainter(null);
        keyboard.stop();
        bubble.dismiss(false);
        bubble.hideNote();
        widget.dismiss();
        if (attached) { try { wm.removeView(view); } catch (Exception ignored) {} attached = false; }
        if (poller != null) poller.interrupt();
        if (relayPoller != null) relayPoller.interrupt();
        relayNet.quitSafely();
        netThread.quitSafely();
        parcelUp.quitSafely();     // a transfer in flight stops at its next block (`destroyed`)
        parcelDown.quitSafely();
        pcQueue.clear();
        brain.close();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    private final BroadcastReceiver power = new BroadcastReceiver() {
        @Override
        public void onReceive(Context c, Intent i) { if (!destroyed) updatePower(); }
    };

    /** battery mode: on (and the setting allows it) while on battery saver or under 20 % and not plugged in */
    private void updatePower() {
        boolean low = false, plugged = false;
        Intent b = registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b != null) {
            int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1), scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
            plugged = b.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0;
            low = level >= 0 && scale > 0 && level * 100 < 20 * scale;
        }
        boolean saver = getSystemService(PowerManager.class).isPowerSaveMode();
        savingPower = batterySaver(this) && !plugged && (saver || low);
    }

    private final BroadcastReceiver screen = new BroadcastReceiver() {
        @Override
        public void onReceive(Context c, Intent i) {
            String a = i.getAction();
            if (Intent.ACTION_SCREEN_OFF.equals(a)) {
                // Park her: give up the lease now, so the PC (or this phone again) takes her at once instead of
                // waiting for the lease to run out (Kim 2026-12-02: "switching between pc and mobile should be
                // fast"), but keep her drawn on the dark screen (park). The screen is dark: no animation, no exp.
                if (present) park();
                screenOn = false;
                fromDark = true;
                darkSince = android.os.SystemClock.elapsedRealtime();
                if (!present && attached) hide();
                // the long poll goes on in the dark while she is parked here and for DARK_POLL_MS (pollAllowed): a
                // device that takes her meanwhile removes her here before this screen lights again, and the screen
                // turning on knows at once who has her
                bubble.dismiss(false);
                stopLoop();
                refreshWidget();
            } else if (Intent.ACTION_SCREEN_ON.equals(a)) {
                screenOn = true;
                long now = android.os.SystemClock.elapsedRealtime();
                boolean signedIn = Account.signedIn(TailmonService.this);
                // parked here but the long poll went quiet in the dark (Doze, no network): another device may have her,
                // so she is not shown on the word of an old answer (Kim 2026-12-04: "strictly take only 1 aimon on one
                // device"); the `wake` below brings her back with the teleport when nobody took her
                if (present && parkedHere && now - pollOkAt >= FRESH_MS) expireLease();
                if (present && parkedHere && signedIn) {
                    // she stayed on the dark screen: she carries on where she is at once, and the `wake` below takes
                    // the lease back (an answer that another device has her sends her out: apply)
                    pendingUntil = now + AHEAD_MS;
                    brain.resumeHere();
                    // a long dark spell is time away: she slept and wakes with one greeting (the loop did not run)
                    if (darkSince > 0) brain.back(now - darkSince);
                } else {
                    // no confirmed lease while the screen was off: gone at once, back when a reply confirms her
                    if (present && now >= validUntil && now >= pendingUntil) expireLease();
                    if (signedIn) showAhead(false);   // free by a fresh long poll: she shows now, the claim confirms
                }
                // the screen came on: take her if nobody holds her (a PC that slept or locked parked her); the
                // server refuses `wake` while another device holds a live lease, so a PC in use keeps her
                if (signedIn) { lastWake = 0; wake(); } else get();
                online();
                if (attached) startLoop();
                refreshWidget();
            } else if (Intent.ACTION_USER_PRESENT.equals(a)) {
                screenOn = true;
                claim("unlock");
                online();
            }
        }
    };

    private final ConnectivityManager.NetworkCallback network = new ConnectivityManager.NetworkCallback() {
        @Override
        public void onAvailable(Network n) { main.post(() -> { if (!destroyed && screenOn) { get(); online(); } }); }
    };

    /* ------------------------------------------------------------ presence calls */

    private void accountChanged() {
        if (destroyed) return;
        ++pollGen;
        polling = false;
        if (poller != null) poller.interrupt();
        if (relayPoller != null) relayPoller.interrupt();
        me = Account.device(this);
        relayChan = Account.cache(this).getString("relay", "");   // the new account's channel (or "": read from whoami)
        prov = false;
        holdUntil = 0;
        knownDev = "";
        knownFree = false;
        doc = null;
        docNow = 0;
        freeElsewhere = false;
        hiddenLeaseSeq = -1;
        validUntil = 0;
        present = false;
        releaseDue = false;
        menuSent = "";
        pcArrival = "";
        form = brain.form();   // the brain keeps its pack across an account switch; refreshForm swaps if needed
        hide();
        if (screenOn && Account.signedIn(this)) { claim("input"); online(); refreshForm(); }
    }

    private void call(String fn, JSONArray args) {
        if (destroyed || (!screenOn && !"release".equals(fn) && !"park".equals(fn))) return;
        final String requestedBy = Account.device(this);
        net.post(() -> {
            try {
                Account.Id id = Account.ensure(this);
                if (!requestedBy.isEmpty() && !id.device.equals(requestedBy)) return;
                long sent = android.os.SystemClock.elapsedRealtime();
                JSONObject v = Account.request(this, id, fn, args, 30000);
                main.post(() -> {
                    if (destroyed || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    problem = "";
                    if ("put".equals(fn)) return;
                    apply(v, sent, !"presence".equals(fn));
                });
            } catch (Exception e) {
                main.post(() -> {
                    if (destroyed || !requestedBy.equals(Account.device(this))) return;
                    problem = Account.message(e);
                    if ("summon".equals(fn)) { failSummon(summonReason(e)); relayCancel(); }
                    refreshNotification();
                });
            }
        });
    }

    private void claim(String reason) {
        call("claim", new JSONArray().put(reason).put(""));
    }

    private void summonHere() {
        if (summonAt != 0) return;   // on her way already: a second tap does nothing
        holdUntil = 0;               // asked for again after hiding for another's summon: this phone wants her now
        if (!present) beginSummon();
        // the relay and the server in parallel: the holder hears the relay in ~0.1 s and walks off at once; the
        // server's answer (and the holder's release through it) only confirms
        summonK = present ? "" : relaySend("summon", me, false, "");
        call("summon", new JSONArray().put(""));
    }

    private void beginSummon() {
        summonAt = android.os.SystemClock.elapsedRealtime();
        summonFailing = false;
        main.removeCallbacks(failEnd);
        main.removeCallbacks(summonTick);
        main.postDelayed(summonTick, SUMMON_POLL_MS);
        widget.setMode(1, null);
        refreshWidget();
    }

    /** every second while summoning: read the presence again (the long poll usually answers first), give up after 15 s */
    private final Runnable summonTick = new Runnable() {
        @Override
        public void run() {
            if (summonAt == 0 || destroyed) return;
            if (present) { endSummon(); return; }
            if (android.os.SystemClock.elapsedRealtime() - summonAt >= SUMMON_MS) { failSummon(Tx.t("E_SUMMON")); return; }
            get();
            main.postDelayed(this, SUMMON_POLL_MS);
        }
    };

    private final Runnable failEnd = new Runnable() {
        @Override
        public void run() {
            summonFailing = false;
            widget.setMode(0, null);
            refreshWidget();
        }
    };

    /** she showed here (arrive) or the summon was dropped */
    private void endSummon() {
        if (summonAt == 0) return;
        summonAt = 0;
        main.removeCallbacks(summonTick);
        widget.setMode(0, null);
    }

    private void failSummon(String why) {
        if (summonAt == 0 || destroyed) return;
        summonAt = 0;
        summonFailing = true;
        main.removeCallbacks(summonTick);
        main.removeCallbacks(failEnd);
        widget.setMode(2, why);
        refreshWidget();
        main.postDelayed(failEnd, SUMMON_FAIL_MS);
    }

    /** the short reason the orb shows when a summon call fails */
    private static String summonReason(Exception e) {
        String text = String.valueOf(e.getMessage());
        if (text.startsWith("offline:")) return Tx.t("E_OFFLINE");
        if (text.startsWith("login:") || text.startsWith("auth:") || text.startsWith("not_found:")) return Tx.t("E_LOGIN");
        return Tx.t("E_CONNECT");
    }

    private long lastWake;

    /** claim her only if nobody holds her (`wake`, docs/SERVER.md "Presence"), at most every 3 s; true when sent */
    private boolean wake() {
        long now = android.os.SystemClock.elapsedRealtime();
        if (now - lastWake < 3000) return false;
        lastWake = now;
        call("claim", new JSONArray().put("wake").put(""));
        return true;
    }

    /** the screen goes off while she is here: give up the lease (`park`), keep her drawn on the dark screen */
    private void park() {
        call("park", new JSONArray().put(brain.state()).put(takeShown()));
        relaySend("gone", "", true, "");   // best effort: a device in use takes her before the server's answer
        hiddenLeaseSeq = -1;
        parkedHere = true;
        validUntil = 0;
    }

    /** She is free (another device parked her, its lease lapsed, or nobody has her) and this phone is in use: she
     *  shows now, ahead of the claim's answer, which only confirms her or sends her out (apply). Nobody else shows
     *  her then. fresh: the doc came just now; else the long poll must have answered lately. */
    private void showAhead(boolean fresh) {
        long now = android.os.SystemClock.elapsedRealtime();
        if (present || doc == null || !freeElsewhere || !screenOn || !answered) return;
        if (!fresh && now - pollOkAt >= FRESH_MS) return;
        pendingUntil = now + AHEAD_MS;
        arrive(doc.opt("state"), false);
    }

    /** the long poll runs while the screen is on, while she is parked here on the dark screen, and for a while after
     *  the screen went off (any thread) */
    private boolean pollAllowed() {
        return screenOn || parkedHere || android.os.SystemClock.elapsedRealtime() - darkSince < DARK_POLL_MS;
    }

    /** leaving this screen and the presence still waits for this phone: let the next holder show her. Sent when her
     *  teleport out starts: it is over (360 ms) before the release's round trip and the next holder's long poll. */
    private void releaseIfDue() {
        if (releaseDue && !present) {
            releaseDue = false;
            call("release", new JSONArray());
        }
    }

    private void send() { call("send", new JSONArray().put("pc").put(brain.state()).put(takeShown())); }

    /** counts every second she is on this phone's lit screen; the server makes 1 exp of each 60 s */
    private final Runnable count = new Runnable() {
        @Override
        public void run() {
            long now = android.os.SystemClock.elapsedRealtime(), dt = shownAt == 0 ? 0 : now - shownAt;
            shownAt = now;
            parcelPhaseTick();   // the loop does not run on a dark screen
            if (dt > 0 && dt <= 5000 && screenOn && present && attached && brain.visible()) shownMs += dt;
            // renew early when the confirmed time runs short (a slow or lost renew), as the PC does: one lost renew
            // used to walk her off and back (Kim 2026-12-01)
            if (present && !parkedHere && doc != null && me.equals(doc.optString("owner")) && screenOn
                    && validUntil - now < RENEW_SOON_MS && now - lastRenew >= RENEW_RETRY_MS) {
                lastRenew = now;
                call("renew", new JSONArray().put(doc.optLong("seq")).put(brain.state()).put(takeShown()));
            }
            // fail closed: no confirmed lease (offline), no pet; an offline holder leaves before anyone else may show her.
            // Spared: parked here on the dark screen, and shown ahead of a claim's answer (AHEAD_MS).
            if (present && now >= validUntil && now >= pendingUntil && !(parkedHere && !screenOn)) expireLease();
            // parked on the dark screen and no word from the account for FRESH_MS: gone in the dark, not shown at the
            // next screen on until an answer says nobody took her (the PC does the same: parked_unheard)
            else if (present && parkedHere && !screenOn && now - pollOkAt >= FRESH_MS) expireLease();
            publishMenu(false);
            if (present && !destroyed) refreshHomeWidget();   // asleep / awake changes the home-screen widget's line
            if (!destroyed) main.postDelayed(this, 1000);
        }
    };

    /** self-update (Updater.java): looks once an hour, downloads at most every 6 h */
    private final Runnable updateCheck = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            net.post(() -> Updater.check(TailmonService.this, false));
            main.postDelayed(this, 3600_000L);
        }
    };

    /** the opt-in reports (Reports.java): looks at the account's setting 90 s after start, then every 6 hours */
    private final Runnable reportCheck = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            net.post(() -> Reports.send(TailmonService.this));
            main.postDelayed(this, 6 * 3600_000L);
        }
    };

    /** the active form (docs/SPECIES.md 8): whoami's `aimon`, then the pack on demand; an egg hatches and a baby
     *  evolves as exp grows, so it is re-read on a slow beat too */
    private final Runnable formCheck = new Runnable() {
        @Override
        public void run() {
            if (!destroyed && screenOn && Account.signedIn(TailmonService.this)) refreshForm();
            if (!destroyed) main.postDelayed(this, 5 * 60000L);
        }
    };

    /** 밥 주기 (the PC's bubble item): the server's `feed` for the active Aimon on the net thread; its `text` (or the refusal)
     *  comes back as a toast, and a meal that brings a degenerated Aimon back shows her form at once */
    private void feed() {
        net.post(() -> {
            String text;
            try {
                Account.Id id = Account.ensure(TailmonService.this);
                JSONObject v = Account.request(TailmonService.this, id, "feed", new JSONArray().put(""), 30000);
                text = v.optString("text", Tx.t("E_YUM"));
            } catch (Exception e) {
                String m = String.valueOf(e.getMessage());
                int at = m.indexOf(": ");
                text = at >= 0 ? m.substring(at + 2) : Tx.t("E_FEED");   // "invalid_argument: 밥이 없어요 ..."
            }
            final String shown = text;
            main.post(() -> {
                if (destroyed) return;
                Toast.makeText(TailmonService.this, shown, Toast.LENGTH_LONG).show();
                refreshForm();
            });
        });
    }

    /** reads whoami's `aimon` on the net thread, then fetches its pack and swaps the pet in place on the main thread */
    private void refreshForm() {
        final String requestedBy = Account.device(this);
        formChecked = android.os.SystemClock.elapsedRealtime();
        net.post(() -> {
            try {
                Account.Id id = Account.ensure(TailmonService.this);
                if (!requestedBy.isEmpty() && !id.device.equals(requestedBy)) return;
                JSONObject v = Account.request(TailmonService.this, id, "whoami", new JSONArray(), 30000);
                noteRelay(id, v.optString("relay"));
                JSONObject a = v.optJSONObject("aimon");
                final String form = a == null ? "nyamo" : a.optString("form", "nyamo");
                final String line = a == null ? "" : a.optString("line", "");
                final int stage = a == null ? 2 : a.optInt("stage", 2);
                final String pet = a == null ? "" : a.optString("id", "");
                final String pname = a == null ? "" : a.optString("name", "");
                final long pexp = a == null ? -1 : a.optLong("exp", -1), ppres = v.optLong("exp", 0);
                final int plevel = a == null ? 0 : a.optInt("level", 0);
                main.post(() -> notePetStats(pname, pexp, ppres, plevel));
                if (form.equals("nyamo")) { main.post(() -> { notePet(pet, stage); swapTo("nyamo"); }); return; }
                final String chosen = AimonPacks.ensure(TailmonService.this, form, line, stage);
                main.post(() -> { notePet(pet, stage); swapTo(chosen); });
            } catch (Exception e) {
                // offline or signed out: keep the pet showing now, retry on the next beat
            }
        });
    }

    /** Evolution on screen (docs/ANIMATION.md 7, the PC's secretary_set_active_form): the same pet (whoami's id) at a
     *  higher stage than the last read saw (an egg hatched, a baby grew up) evolves instead of teleporting. */
    private String activePet = "";
    private int activeStage = -1;
    private boolean evolveNext;

    /** whoami's active pet for the home-screen widget: her name, own exp (-1: this server does not send it), the account's
     *  exp at that moment and her level */
    private void notePetStats(String name, long exp, long presExp, int level) {
        if (destroyed) return;
        petName = name;
        petExp = exp;
        petExpPres = presExp;
        petLevelRead = level;
        refreshWidget();
    }

    private void notePet(String pet, int stage) {
        if (!pet.equals(activePet)) evolveNext = false;   // another pet: a switch, not growth
        else if (!pet.isEmpty() && activeStage >= 0 && stage != activeStage) evolveNext = true;   // up: grew; down: degenerated after a battle (docs/SPECIES.md 4.3)
        activePet = pet;
        activeStage = stage;
    }

    /** switches the species on the main thread (the brain, position and presence stay): on screen she teleports out
     *  and the new form teleports in where she stood, or evolves into it (tick -> brain.stepSwap) */
    private void swapTo(String to) {
        if (destroyed || to == null) return;
        if (to.equals(form) && !brain.swapPending()) return;
        boolean onScreen = attached && present && screenOn && brain.visible();
        if (onScreen) bubble.dismiss(true);
        if (!brain.beginSwap(this, to, onScreen, evolveNext)) return;   // the pack is not readable yet: the next formCheck retries
        if (!to.equals(form)) evolveNext = false;
        if (!brain.swapPending()) formChanged();
        startLoop();
    }

    /** the brain shows another form now: her window takes its size and place */
    private void formChanged() {
        form = brain.form();
        measureSizeMax();   // another form, another canvas
        if (attached) {
            lp.width = brain.width();
            lp.height = brain.height();
            lp.x = brain.x();
            lp.y = brain.y();
            wm.updateViewLayout(view, lp);
            view.invalidate();
        } else if (lp != null) {
            lp.width = brain.width();
            lp.height = brain.height();
        }
        refreshWidget();
    }

    private long takeShown() { long ms = shownMs; shownMs = 0; return ms; }

    private void get() { call("presence", new JSONArray()); }

    private final Runnable renew = new Runnable() {
        @Override
        public void run() {
            if (doc != null && me.equals(doc.optString("owner")) && screenOn && !parkedHere) {
                lastRenew = android.os.SystemClock.elapsedRealtime();
                call("renew", new JSONArray().put(doc.optLong("seq")).put(brain.state()).put(takeShown()));
            }
            main.postDelayed(this, RENEW_MS);
        }
    };

    private final Runnable check = new Runnable() {
        @Override
        public void run() {
            boolean waiting = doc != null && me.equals(doc.optString("owner")) && !present;   // hers, not clear yet
            if (screenOn) get();
            main.postDelayed(this, waiting ? PENDING_MS : CHECK_MS);
        }
    };

    /** start the renew/check timers and the account long-poll (once; again after the screen was off) */
    private void online() {
        main.removeCallbacks(renew);
        main.removeCallbacks(check);
        main.postDelayed(renew, RENEW_MS);
        main.postDelayed(check, CHECK_MS);
        if (!screenOn || (poller != null && poller.isAlive() && polling)) return;
        polling = true;
        final int gen = ++pollGen;
        poller = new Thread(() -> poll(gen), "tailmon-wait");
        poller.start();
        relayPoller = new Thread(() -> relayPoll(gen), "tailmon-relay-wait");
        relayPoller.start();
    }

    private void poll(int gen) {
        long since = 0, backoff = 2000;
        while (polling && gen == pollGen && pollAllowed()) {
            try {
                Account.Id id = Account.ensure(this);
                boolean boot = since == 0;   // the first answer has every document: an old web command must not run again
                long sent = android.os.SystemClock.elapsedRealtime();
                JSONObject v = Account.request(this, id, "wait", new JSONArray().put(since).put(boot ? 0 : 25000), 45000);
                if (!polling || !pollAllowed() || gen != pollGen || !id.device.equals(Account.device(this))) break;
                pollOkAt = android.os.SystemClock.elapsedRealtime();
                since = Math.max(1, v.getLong("seq"));
                JSONObject presence = v.optJSONObject("presence");
                JSONObject docs = v.optJSONObject("docs");
                JSONObject slots = docs == null ? null : docs.optJSONObject("slots");
                JSONObject pet = docs == null ? null : docs.optJSONObject("pet");   // settings: the boot read applies too
                JSONObject modules = docs == null ? null : docs.optJSONObject("modules");   // 화면 녹화 and its settings
                JSONObject cmd = boot || docs == null ? null : docs.optJSONObject("c-" + id.device.replace(':', '-'));
                boolean aimonsChanged = !boot && docs != null && docs.optJSONObject("aimons") != null;
                boolean parcelsChanged = docs != null && docs.optJSONObject("parcels") != null;   // also at the first answer: what came while this phone was off
                main.post(() -> {
                    if (destroyed || gen != pollGen || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    if (slots != null) Account.storeSlots(this, id, slots);
                    if (pet != null && Account.storePet(this, id, pet)) applyPet();
                    if (modules != null) Account.storeModules(this, id, modules);
                    if (presence != null) { problem = ""; apply(presence, sent); }
                    if (cmd != null && cmd.optJSONObject("value") != null) command(cmd.optJSONObject("value").optInt("item"));
                    if (aimonsChanged) refreshForm();   // a purchase, a switch, a hatch or an admin form
                    if (parcelsChanged) parcelInbox();   // a file may be waiting for this phone
                });
                backoff = 2000;
            } catch (Exception e) {
                try { Thread.sleep(backoff); } catch (InterruptedException done) { break; }
                backoff = Math.min(backoff * 2, 60000);
            }
        }
    }

    /* ------------------------------------------------------------ the relay */

    private static String str(JSONObject o, String key) { return o.isNull(key) ? "" : o.optString(key); }

    private long docSeq() { return doc == null ? 0 : doc.optLong("seq"); }

    private boolean holdActive() {
        if (holdUntil == 0) return false;
        if (android.os.SystemClock.elapsedRealtime() >= holdUntil) { holdUntil = 0; return false; }
        return true;
    }

    /** the channel from whoami (any thread); kept in the account's cache so a restart has it offline */
    private void noteRelay(Account.Id id, String chan) {
        if (!chan.matches("[0-9a-f]{64}") || chan.equals(relayChan) || !id.device.equals(Account.device(this))) return;
        relayChan = chan;
        Account.cache(this).edit().putString("relay", chan).apply();
    }

    /** queues one message for the relay: {t, to?, by = this phone, k = a nonce, seq = the presence seq it knows, re? = the
     *  nonce of the summon a `gone` / `cancel` answers, parked?}; returns its nonce, "" when nothing was queued.
     *  Dropped quietly without a channel; a failed send is not retried (the server's own answers carry the summon). */
    private String relaySend(String t, String to, boolean parked, String re) {
        final String chan = relayChan;
        if (chan.isEmpty() || destroyed || me.isEmpty()) return "";
        try {
            String k = java.util.UUID.randomUUID().toString().replace("-", "").substring(0, 16);
            JSONObject m = new JSONObject().put("t", t).put("by", me).put("k", k).put("seq", docSeq());
            if (!to.isEmpty()) m.put("to", to);
            if (!re.isEmpty()) m.put("re", re);
            if (parked) m.put("parked", true);
            final JSONObject body = new JSONObject().put("ch", chan).put("m", m);
            relaySender.post(() -> {
                try { Relay.post(this, "send", body, 6000); } catch (Exception ignored) { /* no fast lane now */ }
            });
            return k;
        } catch (Exception ignored) { /* never happens: plain strings and numbers */ }
        return "";
    }

    /** the summon failed at the server: tell the others, and take back what was shown ahead of it */
    private void relayCancel() {
        if (!summonK.isEmpty()) { cancelled.add(summonK); if (cancelled.size() > 4) cancelled.poll(); }
        relaySend("cancel", me, false, summonK);
        if (prov && present && doc != null && !me.equals(str(doc, "owner"))) {
            prov = false;
            pendingUntil = 0;
            leave();
        }
    }

    /** the relay's long poll, beside the server's: a message in ~0.1 s instead of the server's 1.2-1.7 s. `after` -1 only
     *  asks for the channel's latest id. Reconnects with a growing pause (1, 2, 4 ... 30 s) while it fails. */
    private void relayPoll(int gen) {
        long after = -1, backoff = 1000;
        while (polling && gen == pollGen && pollAllowed()) {
            try {
                Account.Id id = Account.ensure(this);
                String chan = relayChan;
                if (chan.isEmpty()) {
                    JSONObject who = Account.request(this, id, "whoami", new JSONArray(), 30000);
                    noteRelay(id, who.optString("relay"));
                    chan = relayChan;
                    if (chan.isEmpty()) {   // an old server without it: try again later
                        Thread.sleep(backoff);
                        backoff = Math.min(backoff * 2, 30000);
                        continue;
                    }
                }
                JSONObject v = Relay.post(this, "wait", new JSONObject().put("ch", chan).put("after", after)
                        .put("ms", after < 0 ? 0 : 25000), 35000);
                if (!polling || !pollAllowed() || gen != pollGen || !id.device.equals(Account.device(this))) break;
                if (!chan.equals(relayChan)) { after = -1; continue; }   // another account meanwhile
                after = v.getLong("last");
                backoff = 1000;
                long now = v.optLong("now");
                JSONArray msgs = v.optJSONArray("msgs");
                for (int i = 0; msgs != null && i < msgs.length(); i++) {
                    final JSONObject m = msgs.getJSONObject(i);
                    if (now > 0 && m.optLong("at") > 0 && now - m.optLong("at") > 30000) continue;   // older than 30 s: ignored
                    final String from = chan;
                    main.post(() -> {
                        if (destroyed || gen != pollGen || !from.equals(relayChan)) return;
                        relayMessage(m);
                    });
                }
            } catch (Exception e) {
                after = -1;
                try { Thread.sleep(backoff); } catch (InterruptedException done) { break; }
                backoff = Math.min(backoff * 2, 30000);
            }
        }
    }

    /** a message from the relay (main thread); each is accepted once and only about the presence this phone knows */
    private void relayMessage(JSONObject m) {
        String t = m.optString("t"), by = m.optString("by"), to = m.optString("to"), k = m.optString("k");
        long seq = m.optLong("seq");
        if (doc == null || !answered || me.isEmpty() || by.isEmpty() || k.isEmpty() || by.equals(me)
                || !Account.signedIn(this)) return;
        String key = by + "/" + k;
        if (relaySeen.contains(key)) return;
        relaySeen.add(key);
        if (relaySeen.size() > 32) relaySeen.poll();
        boolean mine = me.equals(str(doc, "owner"));
        long mySeq = docSeq();
        if ("summon".equals(t)) {
            // she is shown here and someone asked for her at another device of the account: walk off now, tell the
            // target, and stay hidden until the server moves her (its answer reaches the long poll) or HOLD_MS is over
            if (!mine || !present || to.isEmpty() || to.equals(me) || seq < mySeq) return;
            holdUntil = android.os.SystemClock.elapsedRealtime() + HOLD_MS;
            holdTo = to;
            holdRe = k;
            pendingUntil = 0;
            prov = false;
            main.removeCallbacks(holdEnd);
            main.postDelayed(holdEnd, HOLD_MS + 300);
            leave();
            relaySend("gone", to, false, k);
        } else if ("gone".equals(t)) {
            // only the device last known as her holder (or anyone when she was nobody's) may say she is gone, and not about
            // a presence older than this phone knows (one older when this phone is already named: the summon that named it
            // made the next seq)
            boolean fromKnown = !knownDev.isEmpty() && knownDev.equals(by), freeKnown = !mine && knownFree;
            if (present || !screenOn || seq < mySeq - (mine ? 1 : 0) || !(fromKnown || freeKnown)) return;
            if (m.optBoolean("parked")) {
                // a holder went dark (sleep, lock, display off, screen off): this phone in use takes her at once, and the
                // `wake` claim confirms or sends her back
                if (mine) return;
                freeElsewhere = true;
                relayShow(by);
                lastWake = android.os.SystemClock.elapsedRealtime();
                call("claim", new JSONArray().put("wake").put(""));
            } else if (to.equals(me) && !cancelled.contains(m.optString("re"))) {
                relayShow(by);
            }
        } else if ("cancel".equals(t)) {
            // the summon failed at the server: shown again through the normal path, a renew that confirms her
            if (holdUntil != 0 && (m.optString("re").isEmpty() ? to.equals(holdTo) : m.optString("re").equals(holdRe))) {
                holdUntil = 0;
                if (mine && screenOn && !parkedHere) {
                    lastRenew = android.os.SystemClock.elapsedRealtime();
                    call("renew", new JSONArray().put(doc.optLong("seq")).put(brain.state()).put(takeShown()));
                }
            }
        }
    }

    /** the hold is over (HOLD_MS): read the presence, so a renew-confirmed own seq shows her again */
    private final Runnable holdEnd = new Runnable() {
        @Override
        public void run() {
            if (destroyed || holdUntil == 0 || holdActive()) return;
            get();
        }
    };

    /** she shows here at once on the holder's word (`gone`), continuing from the last known state, ahead of the server's
     *  answer. It becomes normal when a presence names this phone and says clear; a stale answer (provBase) is ignored
     *  meanwhile, and without a confirmation the fail-closed check hides her after AHEAD_MS. */
    private void relayShow(String from) {
        if (present || !screenOn || doc == null || !Settings.canDrawOverlays(this)) return;
        prov = true;
        provBase = docSeq();
        provFrom = from;
        pendingUntil = android.os.SystemClock.elapsedRealtime() + AHEAD_MS;
        holdUntil = 0;
        arrive(doc.opt("state"), false);
    }

    /* ------------------------------------------------------------ who holds her */

    /** a presence document from the server; sent: elapsedRealtime when its request went out (0: cached, never valid) */
    private void apply(JSONObject d, long sent) { apply(d, sent, false); }

    /** answer: the reply to a call this phone made (claim, summon, renew, ...), as against a long-poll or presence read */
    private void apply(JSONObject d, long sent, boolean answer) {
        // An answer the server wrote before the last applied one (a long poll and a call crossing) is old news. By
        // the server's clock: comparing leases dropped every park (its lease is now, earlier than the renew's), so a
        // PC that parked her stayed live here and the screen-on `wake` never came.
        long dnow = d.optLong("now", 0);
        if (dnow > 0 && dnow < docNow) return;
        // shown on a relay word ahead of the server: a long-poll or presence answer that is not newer than the presence
        // she was shown on and still names the holder is older than the summon, not a refusal
        if (prov && android.os.SystemClock.elapsedRealtime() >= pendingUntil) prov = false;
        if (prov && !answer && !me.equals(str(d, "owner")) && (d.optLong("seq") < provBase || (d.optLong("seq") == provBase
                && !(str(d, "owner").isEmpty() || d.optBoolean("parked") || d.optLong("lease") <= d.optLong("now"))))) return;
        if (dnow > 0) docNow = dnow;
        else if (doc != null && d.optLong("seq") < doc.optLong("seq")) return;   // a cached doc (no `now`)
        if (sent > 0) answered = true;
        JSONObject stored = new JSONObject();
        try { stored = new JSONObject(d.toString()); stored.remove("now"); } catch (Exception ignored) {}
        doc = stored;
        Account.cache(this).edit().putString("doc", stored.toString()).apply();
        boolean mine = !me.isEmpty() && me.equals(d.optString("owner"));
        {   // she was handed over with a parcel (`parcel`, the id; the next hand-over removes it): the bag comes off when she shows here
            String pid = mine && sent > 0 ? str(d, "parcel") : "";
            if (!pid.isEmpty() && !pid.equals(prefs(this).getString("pcSeen", ""))) {
                prefs(this).edit().putString("pcSeen", pid).apply();
                if (!present) pcArrival = pid;
            }
        }
        boolean free = d.optString("owner").isEmpty() || d.optBoolean("parked") || d.optLong("lease") <= d.optLong("now");
        freeElsewhere = !mine && free;
        {   // for the home-screen widget: who has her (a parked PC's pet sleeps there), nothing when no live holder
            String kind = d.optString("kind"), nm = d.optString("name"), owner = d.optString("owner");
            String at = "pc".equals(kind) ? "PC " + nm : nm;
            homeWhere = owner.isEmpty() || mine || nm.isEmpty() || (!d.optBoolean("parked") && d.optLong("lease") <= d.optLong("now"))
                    ? "" : d.optBoolean("parked") ? Tx.t("W_AT_SLEEP", at) : Tx.t("W_AT", at);
        }
        knownDev = mine ? (d.optBoolean("clear") ? "" : str(d, "from")) : str(d, "owner");
        knownFree = !mine && free;
        releaseDue = !mine && me.equals(d.optString("from")) && !d.optBoolean("released");
        // An egg hatches after 30 lit minutes and a baby evolves at level 5 as exp grows (docs/SPECIES.md 3, 4.1):
        // re-read the form when the exp the server reports moves, not on every presence update.
        if (d.has("exp")) {
            if (petExp >= 0) {   // the bar grows with the account's exp from the read on
                petExp += Math.max(0, d.optLong("exp") - petExpPres);
                petExpPres = d.optLong("exp");
            }
            if (lastExp >= 0 && d.optLong("exp") != lastExp && android.os.SystemClock.elapsedRealtime() - formChecked >= 60000)
                refreshForm();
            lastExp = d.optLong("exp");
        }
        if (mine) {
            long left = d.optLong("lease") - d.optLong("now") - MARGIN_MS;
            if (sent > 0 && left > 0) validUntil = sent + left;
            boolean valid = android.os.SystemClock.elapsedRealtime() < validUntil;
            if (valid && screenOn && !d.optBoolean("parked")) { parkedHere = false; pendingUntil = 0; }   // confirmed here
            if (prov && d.optLong("seq") > provBase) {
                if (d.optBoolean("clear")) {
                    prov = false;   // confirmed: the holder released her
                } else if (present && !str(d, "from").isEmpty() && !str(d, "from").equals(provFrom)) {
                    // shown on the word of one device while the server waits for another to let her go
                    prov = false;
                    pendingUntil = 0;
                    leave();
                    refreshNotification();
                    refreshWidget();
                    return;
                }
            }
            if (d.optBoolean("clear") && valid && !present && screenOn && Account.signedIn(this) && !holdActive()) {
                arrive(d.opt("state"), d.optLong("seq") == hiddenLeaseSeq);
                hiddenLeaseSeq = -1;
            }
        } else {
            // shown ahead of this phone's claim: a doc that still says she is free is older than the claim
            boolean pending = android.os.SystemClock.elapsedRealtime() < pendingUntil && free;
            validUntil = 0;
            hiddenLeaseSeq = -1;
            holdUntil = 0;   // the server moved her: the hold is served
            if (present && !pending) { prov = false; leave(); }
            releaseIfDue();
            // nobody holds her and the phone is in use: take her (she shows at once)
            if (pending) { /* the claim is on its way */ }
            else if (d.optString("owner").isEmpty() && sent > 0 && screenOn) { showAhead(true); claim("first"); }
            // the holder parked her (a PC that slept, locked or turned its display off) or let its lease run out
            // while this phone's screen is on: take her now
            else if (sent > 0 && screenOn && Account.signedIn(this)
                    && (d.optBoolean("parked") || d.optLong("lease") <= d.optLong("now")) && wake()) showAhead(true);
        }
        refreshNotification();
        refreshWidget();
    }

    private void expireLease() {
        hiddenLeaseSeq = doc == null ? -1 : doc.optLong("seq");
        present = false;
        hide();
    }

    /* Animate ownership changes and every showing after the screen was off (Kim 2026-12-03: "when i turn on my
       mobile screen, show teleport effect when aimon appears instead of just appearing"): the park at screen off
       kept her lease, so the wake claim came back as a resume and she popped in. Only a lease renewed while the
       screen stayed lit restores the same spot without the effect. */
    private void arrive(Object state, boolean resume) {
        if (!Settings.canDrawOverlays(this)) return;
        present = true;
        parkedHere = false;
        endSummon();   // she is here: the orb's summoning state ends (the orb fades out)
        if (brain.stepSwap()) formChanged();   // a switch made while she was away goes in before she shows
        if (resume && !fromDark) brain.resumeHere(); else brain.arrive(state);
        fromDark = false;
        if (!pcArrival.isEmpty()) {   // she brought a parcel: she takes the bag off
            pcArrival = "";
            if (pcBatches == 0) parcelPhase(2);
        }
        ensureView();
        lp.width = brain.width();
        lp.height = brain.height();
        lp.x = brain.x();
        lp.y = brain.y();
        passThrough(typing && (brain.typingGone() || !brain.live()));   // arriving while the keyboard is up: hidden
        refreshWidget();
        if (!attached) {
            wm.addView(view, lp);
            attached = true;
        } else wm.updateViewLayout(view, lp);
        view.invalidate();
        startLoop();
    }

    /* Release after the last visible frame. A dark screen needs no animation. */
    private void leave() {
        present = false;
        pcPhase = 0;   // the core ends a delivery phase when she leaves
        bubble.dismiss(true);
        bubble.hideNote();
        brain.leave();
        // hidden for the keyboard, she has nothing to show: gone at once, so the next device gets her now
        if (attached && screenOn && brain.live() && !brain.typingGone()) startLoop(); else hide();
        refreshWidget();
    }

    private void hide() {
        prov = false;
        pcPhase = 0;
        parkedHere = false;
        pendingUntil = 0;
        brain.vanish();
        bubble.dismiss(false);
        bubble.hideNote();
        if (attached) { try { wm.removeView(view); } catch (Exception ignored) {} attached = false; }
        stopLoop();
        releaseIfDue();
        refreshWidget();
    }

    /** the summon widget shows while she is not on this phone: another device has her, she is parked, or nobody does
     *  (only after a server answer, never offline: a widget that cannot summon would mislead) */
    private void refreshWidget() {
        if (widget == null || destroyed) return;
        // It stays up while the screen is off (Kim 2026-12-03: "even when my mobile and pc screen is off, the summoning
        // icon should be there (appearing timing is too late after turning on the screen)"): it waited for
        // ACTION_SCREEN_ON and faded in after it. A dark screen with her not here means this phone parked her (or never
        // had her), so it shows before the park's answer comes back.
        // While she is on her way this phone owns her (the summon's answer), so the orb stays for the summoning feedback.
        boolean summoning = summonAt != 0 || summonFailing;
        boolean elsewhere = answered && doc != null && !present && !(attached && brain.visible())
                && (!me.equals(doc.optString("owner")) || doc.optBoolean("parked") || !screenOn || summoning);
        boolean want = elsewhere && enabled(this) && Account.signedIn(this) && Settings.canDrawOverlays(this)
                && (problem.isEmpty() || summoning) && !typing;   // the orb fades out while the keyboard is up
        if (want && widget.needsPicture(brain.form())) widget.picture(brain.still(), brain.form());
        widget.show(want, workArea());
        refreshHomeWidget();
    }

    /** the home-screen widget (HomeWidget): her name, level and EXP bar and where she is and what she does */
    private void refreshHomeWidget() {
        if (destroyed) return;
        try {
            String f = brain.form();
            long exp = Math.max(0, petExp);
            int level = 1;
            while (15L * (level + 1) * level <= exp && level < 999) level++;
            long base = 15L * level * (level - 1), need = 15L * (level + 1) * level - base;
            boolean bar = petExp >= 0;
            if (!bar && petLevelRead > 0) level = petLevelRead;
            HomeWidget.refresh(this, homeState(), petName, bar || petLevelRead > 0 ? level : 0, bar ? (int) (exp - base) : -1,
                    (int) need, HomeWidget.wants(f) ? brain.still() : null, f);
        } catch (Exception ignored) { /* no widget host: nothing to update */ }
    }

    /** the home-screen widget's line: where she is and what she does (여기 있어요 / 자고 있어요 / PC ... 에 있어요); a
     *  second line says a tap summons her when she is elsewhere */
    private String homeState() {
        if (present) return brain.sleeping() ? Tx.t("W_SLEEP") : Tx.t("W_HERE");
        String where = homeWhere;
        return where.isEmpty() ? Tx.t("W_SUMMON") : Tx.t("W_TAP", where);
    }

    private void ensureView() {
        if (view != null) return;
        view = new CatView(this);
        lp = new WindowManager.LayoutParams(brain.width(), brain.height(), WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        lp.setTitle("Tailmon");
    }

    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        brain.area(workArea(), screenBounds());
        widget.area(workArea());
        applySize();   // another screen (a foldable's cover or inner screen) may take fewer or more steps
    }

    /* ------------------------------------------------------------ drawing: up to 60 fps while shown and the screen is on */

    private final Choreographer.FrameCallback frame = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long nanos) {
            if (!looping) return;
            if (!screenOn) { stopLoop(); return; }   // nothing is drawn on a dark screen
            Reports.frame(nanos);   // frame pacing for the opt-in report (counts only; docs/SERVER.md "Operations")
            if (lastFrame == 0 || nanos - lastFrame >= (savingPower ? FRAME_SAVER_NS : FRAME_NS)) {
                lastFrame = nanos;
                tick();
            }
            if (looping) Choreographer.getInstance().postFrameCallback(this);
        }
    };

    private void tick() {
        if (!attached) { stopLoop(); return; }
        if (brain.stepSwap()) formChanged();
        boolean changed = brain.tick();
        parcelPhaseTick();
        if (brain.takeResized()) formChanged();   // a shrink's end: her window takes the smaller size
        if (!brain.visible()) {   // teleport complete
            if (!present) hide();
            return;
        }
        if (lp.x != brain.x() || lp.y != brain.y()) {
            if (bubble.isOpen()) bubble.follow(brain.x() - lp.x, brain.y() - lp.y);
            bubble.followNote(brain.x() - lp.x, brain.y() - lp.y);
            lp.x = brain.x();
            lp.y = brain.y();
            wm.updateViewLayout(view, lp);
        }
        if (changed) view.invalidate();
        if (typing && brain.typingGone()) {   // faded out for the keyboard: touches go through, nothing to draw
            passThrough(true);
            if (present) stopLoop();
            return;
        }
        if (!brain.live()) stopLoop();
    }

    /* ------------------------------------------------------------ typing (Kim 2026-12-03: "on mobile, disable aimon
       with effect on typing, reappear with termination of typing. make this smoothly") */

    /** KeyboardWatch: the keyboard came up or went. She shrinks toward her feet and fades out (TailmonBrain.typing),
     *  then lets every touch through until the keyboard goes; then she comes back with a small bounce. The bubble
     *  closes; the orb fades out and back the same way (refreshWidget). */
    private void typingChanged(boolean on) {
        if (destroyed || on == typing) return;
        if (on && bubble.searching()) return;   // the bubble's own search field has the keyboard: she stays
        typing = on;
        if (on) { bubble.dismiss(false); bubble.hideNote(); }
        brain.typing(on);
        if (!on) passThrough(false);
        else if (!brain.live()) passThrough(true);   // the still picture has no frames to fade with
        if (attached) {
            view.invalidate();
            startLoop();
        }
        refreshWidget();
    }

    /** her window lets touches through and is fully transparent to Android (Android 12+ drops a touch that passes
     *  through another app's overlay drawn above 0.8 opacity), or takes them and shows again */
    private void passThrough(boolean on) {
        if (lp == null) return;
        int flags = on ? lp.flags | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                : lp.flags & ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
        float a = on ? 0f : 1f;
        if (flags == lp.flags && a == lp.alpha) return;
        lp.flags = flags;
        lp.alpha = a;
        if (attached) wm.updateViewLayout(view, lp);
    }

    private void startLoop() {
        if (destroyed || looping || !screenOn) return;
        looping = true;
        lastFrame = 0;
        Reports.frameReset();
        Choreographer.getInstance().postFrameCallback(frame);
    }

    private void stopLoop() {
        looping = false;
        Reports.frameReset();
        Choreographer.getInstance().removeFrameCallback(frame);
    }

    private final class CatView extends View {
        private boolean singleTouch;
        CatView(Context c) { super(c); setContentDescription(Tx.t("CAT_DESC")); setClickable(true); }

        /* a tap opens the bubble beside her, a tap on her while it is open closes it (as on the PC) */
        @Override public boolean performClick() {
            super.performClick();
            if (bubble.isOpen()) bubble.dismiss(true);
            else if (present && !bubble.justClosed())
                bubble.show(new Rect(lp.x, lp.y, lp.x + brain.width(), lp.y + brain.height()), workArea());
            return true;
        }

        @Override
        protected void onDraw(Canvas canvas) { brain.draw(canvas, getWidth(), getHeight()); }

        /* only her own window is touchable: press, drag and drop her (the core reacts); the rest goes to the app below */
        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (!present) return true;
            int what;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: singleTouch = true; what = 0; break;
                case MotionEvent.ACTION_MOVE: what = 1; break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: what = 2; break;
                case MotionEvent.ACTION_POINTER_DOWN: singleTouch = false; return true;
                default: return true;
            }
            boolean clicked = brain.touch(what, Math.round(e.getRawX()), Math.round(e.getRawY()));
            if (!brain.live()) {   // the still picture follows the finger itself
                lp.x = brain.x();
                lp.y = brain.y();
                wm.updateViewLayout(view, lp);
            } else startLoop();
            if (clicked && singleTouch && e.getActionMasked() == MotionEvent.ACTION_UP) performClick();
            if (what == 2) prefs(TailmonService.this).edit().putInt("x", brain.x()).putInt("y", brain.y()).apply();
            return true;
        }
    }

    /* ------------------------------------------------------------ the bubble's items (PetBubble; PC: secretary.c run_bubble_action) */

    /** 이동 멈춤 / 자유 이동: the account's `pet` roam, shared with every PC and phone (on by default) */
    private boolean roaming() { return Account.pet(this).optInt("roam", prefs(this).getBoolean("roam", true) ? 1 : 0) != 0; }

    /** the account's `pet` play (PC [secretary] play): exploring, scampers and pointer play */
    private boolean playing() { return Account.pet(this).optInt("play", 1) != 0; }

    /** her size on this phone, 1-5 (3 = 보통): the PC's [secretary] size table, common.h SECRETARY_SIZE_PCT (Kim
     *  2026-12-03: "add setting of aimon's size with 5 stages"). Each device keeps its own (Kim 2026-12-03: "set aimon's
     *  size change into the device's setting, rather than whole"): prefs "size", set on 아이몬 메뉴 → 설정 → 이 폰
     *  (MainActivity.Bridge.setSize). A phone that followed the account's size before keeps the one it had. */
    private static final int[] SIZE_PCT = {60, 80, 100, 125, 150};
    private int petSize = 3;

    /* Steps too large for this phone (Kim 2026-12-04: "on mobile, when i choose the biggest size of aimon, nothing
       happens ... if exceeds the limit, need feedback and at least the option should not be there"): her window may be
       at most the core's frame side (TailmonBrain.MAX_SIDE) and SIZE_SCREEN_SHARE of the screen's short side (a larger
       pet has no room to walk or to show the bubble beside her). sizeMax is the largest step that fits for the form
       showing; the bubble and 설정 → 이 폰 offer only those, a stored step above it shows at sizeMax (the stored one is
       kept, so a larger screen or form brings it back), and asking for more shows a toast with the largest. */
    private static final float SIZE_SCREEN_SHARE = 0.8f;
    private static volatile int sizeLimit;   // sizeMax of the running service, measured on the main thread; 0 = none runs

    /** the largest size step (1-5) that fits this phone */
    static int sizeMax(Context c) {
        int k = sizeLimit;
        if (k > 0) return k;
        DisplayMetrics m = c.getResources().getDisplayMetrics();
        return stepsThatFit(m.density, Math.min(m.widthPixels, m.heightPixels), null);
    }

    /** the largest step whose window fits: b.sideAt for the form showing, or the partner canvas when b is null */
    private static int stepsThatFit(float density, int shortSide, TailmonBrain b) {
        int limit = Math.min(TailmonBrain.MAX_SIDE, Math.round(shortSide * SIZE_SCREEN_SHARE));
        for (int s = SIZE_PCT.length; s > 1; s--) {
            int h = Math.round(CAT_DP * density * SIZE_PCT[s - 1] / 100f);
            if ((b == null ? h : b.sideAt(h)) <= limit) return s;
        }
        return 1;
    }

    private void measureSizeMax() {
        Rect s = screenBounds();
        sizeLimit = stepsThatFit(density, Math.min(s.width(), s.height()), brain);
    }

    /** the step she shows at on this phone: the stored one, at most sizeMax */
    static int shownSize(Context c) { return Math.min(size(c), sizeMax(c)); }

    static int size(Context c) {
        SharedPreferences p = prefs(c);
        if (!p.contains("size")) {
            int s = Math.max(1, Math.min(5, Account.pet(c).optInt("size", 3)));
            p.edit().putInt("size", s).apply();
            return s;
        }
        return Math.max(1, Math.min(5, p.getInt("size", 3)));
    }

    /** 설정 → 이 폰 → 아이몬 크기 and the bubble's 크기 (main thread): this phone only; she grows or shrinks on screen with
     *  the effect. A step larger than this phone takes is not stored: a toast names the largest that fits; false */
    static boolean setSize(Context c, int s) {
        int max = sizeMax(c);
        if (s > max) {
            Toast.makeText(c.getApplicationContext(), Tx.t("TOAST_SIZE_MAX", max), Toast.LENGTH_LONG).show();
            return false;
        }
        prefs(c).edit().putInt("size", Math.max(1, Math.min(5, s))).apply();
        TailmonService t = instance;
        if (t != null) t.main.post(t::applySize);
        return true;
    }

    private void applySize() {
        if (destroyed) return;
        measureSizeMax();
        int s = Math.min(size(this), sizeLimit);
        if (s == petSize) return;
        petSize = s;
        // the same pack drawn larger or smaller, feet kept in place; on screen with the effect
        boolean shown = attached && screenOn && present && brain.visible() && !brain.typingGone();
        if (brain.resize(this, catPx(s), shown)) formChanged();
        startLoop();
    }

    /** her window height for a partner's canvas at size s */
    private int catPx(int s) { return Math.round(CAT_DP * density * SIZE_PCT[s - 1] / 100f); }

    private int shownLang = -1;   // the language the notification and the widget were last built in

    /** the account's pet switches changed (another device, the web page, or the boot read): follow them */
    private void applyPet() {
        if (destroyed) return;
        Tx.init(this);
        if (Tx.lang() != shownLang) {   // the account's `lang` changed: the notification and the widget follow
            shownLang = Tx.lang();
            refreshNotification();
            refreshHomeWidget();
        }
        brain.flags(roaming(), playing());
        startLoop();
        publishMenu(true);
    }

    /** this phone changed a pet switch: write the account's `pet` document, keeping the keys the phone
     *  does not use (smooth, react, animate, shift_tap belong to the PC), as zsync.c does on the PC */
    private void putPet(String key, int value) {
        final JSONObject next = Account.pet(this);
        try { next.put(key, value).put("by", Account.name(this)); } catch (Exception e) { return; }
        Account.cache(this).edit().putString("pet", next.toString()).apply();   // shown at once, even offline
        net.post(() -> {
            try {
                Account.Id id = Account.ensure(TailmonService.this);
                JSONObject v = Account.request(TailmonService.this, id, "put", new JSONArray().put("pet").put(next), 30000);
                Account.storePet(TailmonService.this, id, v);
            } catch (Exception e) {
                android.util.Log.w("Aimon", "pet settings not saved: " + e.getMessage());
            }
        });
    }

    /** where she was last put down: she starts there */
    private int homeX() {
        Rect w = workArea();
        return prefs(this).getInt("x", w.right - Math.round(CAT_DP * density) - Math.round(16 * density));
    }

    private int homeY() {
        Rect w = workArea();
        return prefs(this).getInt("y", w.top + (w.height() * 2 / 3));
    }

    /** PC로 보내기 (the notification and the web page's 앱 메뉴; no longer in the bubble): only while this phone holds
     *  her and the account has a PC */
    private boolean canSend() {
        if (doc == null || !me.equals(doc.optString("owner"))) return false;
        String pc = doc.optString("lastPc", "");
        return !pc.isEmpty() && !pc.equals(me);
    }

    /* ------------------------------------------------------------ 일정 알림 and 날씨 기분 (docs/SERVER.md "Modules")
       The agenda service (web/agenda.py, Relay.agenda) answers with the account's next events and the weather of the
       city typed on the web page. Only the device that shows her asks (as the PC: tailmon_presence.c agenda_ui). The
       card shows once per event: an ack goes to the service (so the PC does not show it again) and a local ring remembers
       it. Everything here is the main thread except the fetches, which run on `net`. */

    private static final long AG_EVENTS_MS = 180000, AG_WEATHER_MS = 3600000, AG_RETRY_MS = 60000, AG_LATE_MS = 60000;
    private static final int AG_SHOWN = 24;

    private static final class AgEvent {
        String id, title;
        long start;
        boolean seen;
        String key() { return id + "@" + start; }
    }

    private java.util.List<AgEvent> agEvents = new java.util.ArrayList<>();
    private long agSrvOffset;                       // server now minus elapsedRealtime at the last read; 0: nothing read
    private long agEventsDue, agWeatherDue;         // elapsedRealtime
    private boolean agEventsBusy, agWeatherBusy;
    private String agAck = "";                      // an event key to tell the service on the next read
    private String agCard = "";                     // the event whose card is up ("" none)
    private long agCardStart;
    private final String[] agShown = new String[AG_SHOWN];
    private int agShownN;
    private String agWeatherLine = "", agCity = "";
    private boolean agWeatherOn, agCalWas, agWeatherWas;

    private final Runnable agendaTick = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            try { agenda(); } catch (RuntimeException ignored) { /* a module never takes the pet down */ }
            try { social(); } catch (RuntimeException ignored) { /* nor do the friends */ }
            try { parcelCards(); } catch (RuntimeException ignored) { /* nor a received file */ }
            main.postDelayed(this, 3000);
        }
    };

    private boolean agendaShown(String key) {
        for (String k : agShown) if (key.equals(k)) return true;
        return false;
    }

    private static String agendaWhen(long leftMs, int lead) {
        if (leftMs <= 0) return Tx.t("AG_NOW");
        long m = Math.min(lead, (leftMs + 59999) / 60000);
        return Tx.t("AG_IN_MIN", m);
    }

    private void agenda() {
        JSONObject mod = Account.modules(this);
        boolean wantCal = mod.optInt("calendar", 0) != 0 && Account.signedIn(this);
        String city = mod.optString("weather_city", "").trim();
        boolean wantWeather = mod.optInt("weather", 0) != 0 && !city.isEmpty() && Account.signedIn(this);
        boolean holder = attached && present && screenOn && brain != null && brain.visible() && !typing;
        long now = SystemClock.elapsedRealtime();
        String chan = relayChan;

        // the weather: her mood, and the bubble header's line (modules.weather_line, default on)
        if (!wantWeather) {
            if (agWeatherOn) { agWeatherOn = false; agWeatherLine = ""; brain.weather(""); }
        } else if (!city.equals(agCity) && agWeatherOn) {   // a new city: the old weather goes until the new one is read
            agWeatherLine = "";
            brain.weather("");
            agWeatherDue = 0;
        }
        agCity = city;
        if (wantWeather && holder && !chan.isEmpty() && !agWeatherBusy && (now >= agWeatherDue || !agWeatherWas)) {
            agWeatherWas = true;
            agWeatherBusy = true;
            final String ch = chan, c = city;
            final boolean line = mod.optInt("weather_line", 1) != 0;
            net.post(() -> {
                String mood = null, text = null;
                try {
                    JSONObject v = Relay.agenda(this, "weather", new JSONObject().put("ch", ch).put("city", c), 15000);
                    if (v.optBoolean("ok")) {
                        mood = v.optString("mood", "");
                        String name = v.optString("name", "");
                        text = (name.isEmpty() ? "" : name + " \u00b7 ") + v.optString("text", "");
                    }
                } catch (Exception ignored) { /* the next try is in a minute */ }
                final String m = mood, t = text;
                main.post(() -> {
                    agWeatherBusy = false;
                    if (destroyed) return;
                    if (m == null || !c.equals(agCity)) { agWeatherDue = SystemClock.elapsedRealtime() + AG_RETRY_MS; return; }
                    agWeatherDue = SystemClock.elapsedRealtime() + AG_WEATHER_MS;
                    agWeatherOn = true;
                    agWeatherLine = line ? t : "";
                    brain.weather(m);
                });
            });
        }
        if (!wantWeather || !holder) { if (!wantWeather) agWeatherWas = false; }

        if (!wantCal) {
            if (!agCard.isEmpty()) { bubble.hideNote(); agCard = ""; }
            agCalWas = false;
            return;
        }
        if (!holder) { agCalWas = false; return; }
        if (!agCalWas) { agCalWas = true; agEventsDue = 0; }
        if (!chan.isEmpty() && !agEventsBusy && (!agAck.isEmpty() || now >= agEventsDue)) {
            agEventsBusy = true;
            final String ch = chan, ack = agAck;
            net.post(() -> {
                java.util.List<AgEvent> list = null;
                long srv = 0;
                try {
                    JSONObject body = new JSONObject().put("ch", ch);
                    if (!ack.isEmpty()) body.put("ack", ack);
                    JSONObject v = Relay.agenda(this, "events", body, 15000);
                    org.json.JSONArray a = v.optJSONArray("events");
                    if (v.optBoolean("ok") && a != null) {
                        list = new java.util.ArrayList<>();
                        srv = v.optLong("now");
                        for (int i = 0; i < a.length() && i < 5; i++) {
                            JSONObject o = a.getJSONObject(i);
                            AgEvent e = new AgEvent();
                            e.id = o.optString("id");
                            e.title = o.optString("title");
                            e.start = o.optLong("start");
                            e.seen = o.optBoolean("seen");
                            if (e.start > 0) list.add(e);
                        }
                    }
                } catch (Exception ignored) { /* the next try is in a minute */ }
                final java.util.List<AgEvent> got = list;
                final long srvNow = srv;
                main.post(() -> {
                    agEventsBusy = false;
                    if (destroyed) return;
                    long t = SystemClock.elapsedRealtime();
                    if (got == null || srvNow == 0) { agEventsDue = t + AG_RETRY_MS; return; }
                    agEventsDue = t + AG_EVENTS_MS;
                    agEvents = got;
                    agSrvOffset = srvNow - t;
                    if (ack.equals(agAck)) agAck = "";
                });
            });
        }
        if (agSrvOffset == 0) return;   // nothing read yet
        long srvNow = SystemClock.elapsedRealtime() + agSrvOffset;
        int lead = mod.optInt("calendar_lead", 10);
        if (lead != 5 && lead != 10 && lead != 15 && lead != 30) lead = 10;
        if (!agCard.isEmpty()) {   // the card on screen: its minutes count down; it goes when dismissed or long past
            long left = agCardStart - srvNow;
            if (!bubble.noteShown() && !bubble.isOpen()) { agCard = ""; return; }   // dismissed
            if (left < -5 * 60000L) { bubble.hideNote(); agCard = ""; return; }
            for (AgEvent e : agEvents) {
                if (e.key().equals(agCard)) {
                    bubble.showNote(petRect(), workArea(), agendaWhen(left, lead), e.title, PetBubble.NOTE_ACTION_MS);   // same text: no redraw
                    break;
                }
            }
            return;
        }
        if (typing || bubble.isOpen()) return;
        for (AgEvent e : agEvents) {
            long left = e.start - srvNow;
            if (e.seen || agendaShown(e.key()) || left > lead * 60000L || left < -AG_LATE_MS) continue;
            agShown[agShownN] = e.key();
            agShownN = (agShownN + 1) % AG_SHOWN;
            agCard = e.key();
            agCardStart = e.start;
            agAck = e.key();
            agEventsDue = 0;   // tell the service now
            bubble.showNote(petRect(), workArea(), agendaWhen(left, lead), e.title, PetBubble.NOTE_ACTION_MS);
            break;
        }
    }

    /* ------------------------------------------------------------ parcels (docs/SERVER.md "Parcels"; Kim 2026-12-04:
       "nyamo delivers that to the device with bag on her")
       Sending: ParcelActivity hands the files and the receiving device over (PARCEL); one after another each is described,
       announced (`parcelSend`), streamed to the VM (Parcels.upload) and made takeable (`parcelReady`); only the last carries her:
       she puts the bag on when the sending starts (the core's parcel phase 1), and the answer `moved` is applied like a send's,
       so she teleports out with it; a failure, `offline` and `kept` take the bag off (phase 2). Receiving: a change of the
       `parcels` document (the long poll), the service start and a retry every few minutes after a failure ask `parcelInbox`;
       each file is downloaded into Download/Aimon (Parcels.save), the VM's bytes dropped, `parcelGot` told, and a card beside
       her (kind 3) or, when she is not shown here, a notification says it came. A presence document naming a new parcel makes
       her take the bag off when she arrives. Transfers run on their own two threads, the calls and the cards on `main`. */

    private static final long PC_RETRY_MS = 3 * 60000, PC_PHASE_MS = 6000;
    private HandlerThread parcelUp, parcelDown;   // sending and receiving files, apart from the presence calls
    private Handler parcelSender, parcelReceiver;
    private int pcBatches;                         // sends queued or running (main)
    private int pcPhase;                           // the core's phase this service set: 0 none, 1 bag on, 2 bag off (main)
    private long pcPhaseAt;
    private String pcArrival = "";                 // the parcel her arrival here brings (main)
    private boolean pcBusy, pcAgain;               // the inbox is being read / asked for again meanwhile (main)
    private int pcNoteN;
    private Parcels.Arrival pcCard;                // the received files whose card is up (main)
    private final java.util.ArrayList<Parcels.Arrival> pcQueue = new java.util.ArrayList<>();
    private final java.util.LinkedHashSet<String> pcDone = new java.util.LinkedHashSet<>();     // the receiving thread's: saved or refused
    private final java.util.LinkedHashSet<String> pcNoGot = new java.util.LinkedHashSet<>();    // saved, `parcelGot` not told yet
    private final java.util.LinkedHashSet<String> pcToasted = new java.util.LinkedHashSet<>();  // a failure already said

    private final Runnable pcRetry = new Runnable() {
        @Override public void run() { parcelInbox(); }
    };

    private static void remember(java.util.LinkedHashSet<String> set, String id) {
        set.add(id);
        if (set.size() > 64) {
            java.util.Iterator<String> it = set.iterator();
            it.next();
            it.remove();
        }
    }

    /** the core's delivery phase (1 bag on and held, 2 bag off) */
    private void parcelPhase(int phase) {
        brain.parcel(phase);
        pcPhase = phase;
        pcPhaseAt = SystemClock.elapsedRealtime();
        startLoop();
    }

    /** the bag-off clip has played (or there is none to play): the phase ends */
    private void parcelPhaseTick() {
        if (pcPhase != 2) return;
        if (brain.parcelState() != 1 || SystemClock.elapsedRealtime() - pcPhaseAt >= PC_PHASE_MS) {
            brain.parcel(0);
            pcPhase = 0;
        }
    }

    /** files from ParcelActivity (ClipData with the read grant) for the device `to` */
    private void parcelSend(Intent intent) {
        final String to = intent.getStringExtra("to");
        ClipData clip = intent.getClipData();
        final java.util.ArrayList<Uri> uris = new java.util.ArrayList<>();
        for (int i = 0; clip != null && i < clip.getItemCount() && uris.size() < Parcels.MAX_FILES; i++) {
            Uri u = clip.getItemAt(i).getUri();
            if (Parcels.readable(u)) uris.add(u);
        }
        if (to == null || to.isEmpty() || to.length() > 80 || uris.isEmpty()) return;
        if (pcBatches == 0 && present && attached && screenOn && brain.visible() && !typing) parcelPhase(1);   // she puts the bag on
        pcBatches++;
        parcelSender.post(() -> parcelSendBatch(to, uris));
    }

    /** the sending thread: every file in turn; ends by telling main how it went */
    private void parcelSendBatch(String to, java.util.List<Uri> uris) {
        String failure = null, delivery = "";
        int sent = 0;
        try {
            Account.Id id = Account.ensure(this);
            java.util.List<Parcels.Item> items = Parcels.describe(this, uris);   // refuses a file over 50 MB before any call
            for (int i = 0; i < items.size() && !destroyed; i++) {
                Parcels.Item it = items.get(i);
                JSONObject a = Account.request(this, id, "parcelSend",
                        new JSONArray().put(to).put(it.name).put(it.size).put(it.mime), 30000);
                String pid = a.getString("id");
                try {
                    Parcels.upload(this, it.uri, a.getString("up"), it.size, () -> destroyed);
                } catch (Exception e) {
                    try { Account.request(this, id, "parcelCancel", new JSONArray().put(pid), 15000); } catch (Exception ignored) { /* it expires */ }
                    throw e;
                }
                delivery = parcelReady(id, pid, i == items.size() - 1);
                sent++;
            }
        } catch (Exception e) {
            failure = Parcels.reason(e);
        }
        final String fail = failure, how = delivery;
        final int n = sent;
        main.post(() -> {
            if (destroyed) return;
            pcBatches = Math.max(0, pcBatches - 1);
            if (fail != null) Toast.makeText(this, fail, Toast.LENGTH_LONG).show();
            else if ("offline".equals(how)) Toast.makeText(this, Tx.t("P_WAITS"), Toast.LENGTH_LONG).show();
            else if (!"moved".equals(how)) Toast.makeText(this, n == 1 ? Tx.t("P_SENT") : Tx.t("P_SENT_N", n), Toast.LENGTH_SHORT).show();
            if (pcBatches == 0 && pcPhase == 1) parcelPhase(2);   // she was not taken away (a `moved` answer made her leave): the bag comes off
        });
    }

    /** `parcelReady` of one uploaded file; the last one asks to carry her when she is still shown here. Returns the delivery. */
    private String parcelReady(Account.Id id, String pid, boolean last) throws Exception {
        final boolean[] carry = new boolean[1];
        final String[] state = {""};
        final long[] shown = new long[1];
        if (last) {
            final java.util.concurrent.CountDownLatch got = new java.util.concurrent.CountDownLatch(1);
            main.post(() -> {
                if (!destroyed && present && attached && brain.visible() && !typing) {
                    carry[0] = true;
                    state[0] = brain.state();   // what a send hands on, with the lit time
                    shown[0] = takeShown();
                }
                got.countDown();
            });
            if (!got.await(5, java.util.concurrent.TimeUnit.SECONDS)) carry[0] = false;
        }
        final long sentAt = SystemClock.elapsedRealtime();
        final JSONObject v = Account.request(this, id, "parcelReady",
                new JSONArray().put(pid).put(carry[0]).put(state[0]).put(shown[0]), 30000);
        final String delivery = v.optString("delivery", "");
        main.post(() -> {
            if (destroyed || !id.device.equals(Account.device(this))) return;
            if (!"moved".equals(delivery) && shown[0] > 0) shownMs += shown[0];   // not credited by the server: counted again
            if (v.has("seq")) {
                me = id.device;
                apply(v, sentAt, true);   // `moved`: she is the receiver's now and teleports out with the bag
            }
        });
        return delivery;
    }

    /** ask the server for the files waiting for this phone (main); one reading at a time */
    private void parcelInbox() {
        if (destroyed || !Account.signedIn(this)) return;
        main.removeCallbacks(pcRetry);
        if (pcBusy) { pcAgain = true; return; }
        pcBusy = true;
        parcelReceiver.post(this::parcelReceive);
    }

    /** the receiving thread: inbox, then for each file not done: link, download, drop on the VM, `parcelGot` */
    private void parcelReceive() {
        final java.util.ArrayList<Parcels.Saved> saved = new java.util.ArrayList<>();
        boolean failed = false;
        String say = null;
        try {
            Account.Id id = Account.ensure(this);
            JSONObject box = Account.request(this, id, "parcelInbox", new JSONArray(), 30000);
            JSONArray list = box.optJSONArray("list");
            for (int i = 0; list != null && i < list.length() && i < 12 && !destroyed; i++) {
                JSONObject p = list.optJSONObject(i);
                String pid = p == null ? "" : p.optString("id");
                if (pid.isEmpty()) continue;
                if (pcDone.contains(pid)) {   // saved already (or refused): only a `parcelGot` that did not get through is left
                    if (pcNoGot.contains(pid)) {
                        if (parcelAck(id, pid)) pcNoGot.remove(pid); else failed = true;
                    }
                    continue;
                }
                try {
                    JSONObject g = Account.request(this, id, "parcelGet", new JSONArray().put(pid), 30000);
                    String url = g.getString("url");
                    Parcels.Saved s = new Parcels.Saved();
                    s.name = Parcels.safeName(g.optString("name"));
                    s.mime = g.optString("mime");
                    s.uri = Parcels.save(this, url, s.name, s.mime, g.getLong("size"), () -> destroyed);
                    String type = getContentResolver().getType(s.uri);
                    if (type != null && !type.isEmpty()) s.mime = type;
                    Parcels.drop(this, url);
                    saved.add(s);
                    remember(pcDone, pid);
                    if (!parcelAck(id, pid)) { remember(pcNoGot, pid); failed = true; }
                } catch (Exception e) {
                    if (destroyed) break;
                    boolean gone = e instanceof Parcels.Failure && ((Parcels.Failure) e).gone;
                    if (gone || Parcels.refused(e)) {   // asking again would give the same answer
                        remember(pcDone, pid);
                        if (gone) parcelAck(id, pid);   // clears it from the list
                    } else {
                        failed = true;
                    }
                    if (say == null && !pcToasted.contains(pid)) {
                        remember(pcToasted, pid);
                        say = Parcels.reason(e);
                    }
                }
            }
        } catch (Exception e) {
            failed = true;   // offline: the next change or the retry asks again
        }
        final boolean retry = failed;
        final String message = say;
        main.post(() -> {
            pcBusy = false;
            if (destroyed) return;
            if (message != null) Toast.makeText(this, message, Toast.LENGTH_LONG).show();
            if (!saved.isEmpty()) parcelArrived(saved);
            if (pcAgain) { pcAgain = false; parcelInbox(); }
            else if (retry) main.postDelayed(pcRetry, PC_RETRY_MS);
        });
    }

    private boolean parcelAck(Account.Id id, String pid) {
        try {
            Account.request(this, id, "parcelGot", new JSONArray().put(pid), 30000);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    /** files were saved (main): the card beside her, or a notification when she is not shown here */
    private void parcelArrived(java.util.List<Parcels.Saved> files) {
        Parcels.Arrival a = Parcels.arrival(files);
        if (pcQueue.size() < 6) pcQueue.add(a); else parcelNotify(a);
        parcelCards();
    }

    /** a notification (the pet's own channel, silent) whose tap opens the file */
    private void parcelNotify(Parcels.Arrival a) {
        int slot = pcNoteN++ % 50;
        PendingIntent tap = PendingIntent.getActivity(this, 100 + slot, a.open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle(a.when)
                .setContentText(a.title)
                .setContentIntent(tap)
                .setAutoCancel(true)
                .build();
        getSystemService(NotificationManager.class).notify(NOTE_ID + 1 + slot, n);
    }

    private void parcelOpen(Parcels.Arrival a) {
        try {
            startActivity(a.open);
        } catch (RuntimeException e) {   // no app for this kind of file
            Toast.makeText(this, Tx.t("P_NOAPP"), Toast.LENGTH_SHORT).show();
        }
    }

    /** every 3 s (and when files arrive): one card at a time beside her, after the schedule and the friends' cards;
     *  while she is not shown here the waiting ones become notifications */
    private void parcelCards() {
        boolean holder = attached && present && screenOn && brain != null && brain.visible() && !typing && Account.signedIn(this);
        if (!holder) {
            if (pcCard != null) { pcQueue.add(0, pcCard); pcCard = null; }   // she left: it was not read
            for (Parcels.Arrival a : pcQueue) parcelNotify(a);
            pcQueue.clear();
            return;
        }
        if (pcCard != null) {
            int kind = bubble.cardKind();
            if (kind == 0) { pcQueue.add(0, pcCard); pcCard = null; }   // the schedule card took its place: it comes back
            else if (kind < 0 && !bubble.isOpen()) pcCard = null;        // read, closed, or its time ran out
            else return;
        }
        if (pcQueue.isEmpty() || !agCard.isEmpty() || !soCard.isEmpty() || typing || bubble.isOpen() || bubble.noteShown()) return;
        final Parcels.Arrival a = pcQueue.remove(0);
        pcCard = a;
        bubble.showCard(petRect(), workArea(), 3, a.when, a.title, "", a.openable ? Tx.t("P_OPEN") : "", false,
                a.openable ? () -> parcelOpen(a) : null);
    }

    /* ------------------------------------------------------------ friends (docs/SERVER.md "Friends, visits, gifts and ideas")
       A friend's visiting pet and notes from friends: `socialInbox` about every 30 s while this phone shows her (as the PC:
       tailmon_presence.c social_ui), `socialWave` when the visit card's button is pressed, `socialAck` when a note card was
       closed. One card at a time beside her; the schedule card has priority and a friend's card waits for it. Everything here
       is the main thread except the calls, which run on `net`. */

    private static final long SO_POLL_MS = 30000, SO_RETRY_MS = 300000;
    private static final int SO_SEEN = 24;

    private java.util.List<Social.Visit> soVisits = new java.util.ArrayList<>();
    private java.util.List<Social.Note> soNotes = new java.util.ArrayList<>();
    private long soSrvOffset;                // server now minus elapsedRealtime at the last read; 0: nothing read
    private long soDue;                      // elapsedRealtime
    private boolean soBusy, soWas;
    private String soWave = "", soAck = "";  // a visit id to wave at, a note id to acknowledge (cleared once sent)
    private String soCard = "";              // the id of the card on screen ("" none)
    private boolean soCardNote, soWaved;
    private final String[] soSeen = new String[SO_SEEN];   // visit and note ids already closed here
    private int soSeenN;

    private boolean soIsSeen(String id) {
        for (String k : soSeen) if (id.equals(k)) return true;
        return false;
    }

    private void soMark(String id) {
        soSeen[soSeenN] = id;
        soSeenN = (soSeenN + 1) % SO_SEEN;
    }

    /** a friend's visit is waiting for the card (a visit goes before the other notes; the schedule card before both) */
    private boolean soVisitWaiting() {
        if (soSrvOffset == 0) return false;
        long srvNow = SystemClock.elapsedRealtime() + soSrvOffset;
        for (Social.Visit x : soVisits) if (x.until > srvNow && !soIsSeen(x.id)) return true;
        return false;
    }

    private void social() {
        boolean holder = attached && present && screenOn && brain != null && brain.visible() && !typing && Account.signedIn(this);
        long now = SystemClock.elapsedRealtime();

        if (!holder) {   // she left this screen (the card went with her: it was not read, it comes back)
            soWas = false;
            if (!soCard.isEmpty()) { bubble.hideNote(); soCard = ""; }
            return;
        }
        if (!soCard.isEmpty()) {
            int kind = bubble.cardKind();
            if (kind == 0) {   // the schedule card took her place: this one comes back later
                soCard = "";
            } else if (kind < 0 && !bubble.isOpen()) {   // the owner closed it
                soMark(soCard);
                if (soCardNote) { soAck = soCard; soDue = 0; }
                soCard = "";
            }
        }
        if (!soWas) { soWas = true; soDue = 0; }   // she just arrived here
        if (!soBusy && (!soWave.isEmpty() || !soAck.isEmpty() || now >= soDue)) {
            soBusy = true;
            final String wave = soWave, ack = soAck;
            net.post(() -> {
                java.util.List<Social.Visit> visits = null;
                java.util.List<Social.Note> notes = null;
                long srv = 0;
                try {
                    Account.Id id = Account.ensure(this);
                    if (!wave.isEmpty()) {
                        try { Account.request(this, id, "socialWave", new JSONArray().put(wave), 30000); }
                        catch (java.io.IOException ignored) { /* the visit ended, or it was answered already */ }
                    }
                    if (!ack.isEmpty()) {
                        try { Account.request(this, id, "socialAck", new JSONArray().put(ack), 30000); }
                        catch (java.io.IOException ignored) { /* the note is gone */ }
                    }
                    JSONObject v = Account.request(this, id, "socialInbox", new JSONArray(), 30000);
                    srv = v.optLong("now");
                    visits = new java.util.ArrayList<>();
                    notes = new java.util.ArrayList<>();
                    org.json.JSONArray a = v.optJSONArray("visits");
                    for (int i = 0; a != null && i < a.length() && i < 3; i++) {
                        JSONObject o = a.getJSONObject(i);
                        Social.Visit x = new Social.Visit();
                        x.id = o.optString("id");
                        x.nick = o.optString("nick");
                        x.pet = o.optString("pet");
                        x.line = o.optString("line");
                        x.form = o.optString("form");
                        x.level = o.optInt("level");
                        x.until = o.optLong("until");
                        x.wave = o.optInt("wave", 0) != 0;
                        if (!x.id.isEmpty() && x.until > 0) visits.add(x);
                    }
                    a = v.optJSONArray("notes");
                    for (int i = 0; a != null && i < a.length() && i < 3; i++) {
                        JSONObject o = a.getJSONObject(i);
                        Social.Note x = new Social.Note();
                        x.id = o.optString("id");
                        x.text = o.optString("text");
                        if (!x.id.isEmpty() && !x.text.isEmpty()) notes.add(x);
                    }
                } catch (Exception ignored) { /* the next try is later: an old server has no friends */ }
                final java.util.List<Social.Visit> gotVisits = visits;
                final java.util.List<Social.Note> gotNotes = notes;
                final long srvNow = srv;
                main.post(() -> {
                    soBusy = false;
                    if (destroyed) return;
                    long t = SystemClock.elapsedRealtime();
                    if (gotVisits == null || srvNow == 0) { soDue = t + SO_RETRY_MS; return; }
                    soDue = t + SO_POLL_MS;
                    soVisits = gotVisits;
                    soNotes = gotNotes;
                    soSrvOffset = srvNow - t;
                    if (wave.equals(soWave)) soWave = "";
                    if (ack.equals(soAck)) soAck = "";
                });
            });
        }
        if (soSrvOffset == 0) return;   // nothing read yet
        long srvNow = SystemClock.elapsedRealtime() + soSrvOffset;

        if (!soCard.isEmpty() && !soCardNote) {   // a visit card: its minutes count down in place; it goes when the visit is over
            Social.Visit cur = null;
            for (Social.Visit x : soVisits) if (x.id.equals(soCard)) cur = x;
            if (cur == null || cur.until <= srvNow) {
                bubble.hideNote();
                soMark(soCard);
                soCard = "";
            } else {
                long mins = (cur.until - srvNow + 59999) / 60000;
                bubble.showCard(petRect(), workArea(), 1, Social.visitWhen(), Social.visitTitle(cur.nick, cur.pet),
                        Social.visitSub(cur.level, mins), soWaved || cur.wave ? Social.waved() : Social.wave(), soWaved || cur.wave, null);
            }
        }
        if (!soCard.isEmpty() || !agCard.isEmpty() || typing || bubble.isOpen() || bubble.noteShown()) return;   // another card is on screen
        for (Social.Visit x : soVisits) {
            if (x.until <= srvNow || soIsSeen(x.id)) continue;
            long mins = (x.until - srvNow + 59999) / 60000;
            soCard = x.id;
            soCardNote = false;
            soWaved = x.wave;
            final String vid = x.id;
            bubble.showCard(petRect(), workArea(), 1, Social.visitWhen(), Social.visitTitle(x.nick, x.pet),
                    Social.visitSub(x.level, mins), x.wave ? Social.waved() : Social.wave(), x.wave, () -> {
                        soWaved = true;
                        soWave = vid;   // the server tells her owner; the card's button is already quiet
                        soDue = 0;
                    });
            Bitmap have = Social.cached(x.line, x.form);
            if (have != null) bubble.setCardPicture(have);
            else Social.load(this, x.line, x.form, pic -> { if (vid.equals(soCard)) bubble.setCardPicture(pic); });
            return;
        }
        for (Social.Note x : soNotes) {
            if (soIsSeen(x.id)) continue;
            soCard = x.id;
            soCardNote = true;
            bubble.showCard(petRect(), workArea(), 2, Social.noteWhen(), x.text, "", "", false, null);
            return;
        }
    }

    private Rect petRect() { return new Rect(lp.x, lp.y, lp.x + brain.width(), lp.y + brain.height()); }

    private final PetBubble.Host bubbleHost = new PetBubble.Host() {
        @Override public String weatherLine() { return agWeatherLine; }

        @Override public boolean roaming() { return TailmonService.this.roaming(); }

        @Override public boolean playing() { return TailmonService.this.playing(); }

        @Override public int size() { return TailmonService.shownSize(TailmonService.this); }
        @Override public int sizeMax() { return TailmonService.sizeMax(TailmonService.this); }

        /** the account's `pet` sound (0, off by default), accent (0-5) and tsize (0-2): the same three on every PC and phone */
        @Override public int setting(String key) { return Account.pet(TailmonService.this).optInt(key, 0); }

        @Override public void togglePlay() {   // 놀이 chip (the PC's quick setting)
            boolean on = !playing();
            putPet("play", on ? 1 : 0);
            brain.flags(roaming(), on);
            startLoop();
            publishMenu(true);
        }

        @Override public void setSize(int step) { TailmonService.setSize(TailmonService.this, step); }

        @Override public void used(int slot) {   // a use: the count of the slots document's meta goes up, on every device
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                String key = Integer.toString(slot);
                if (slots.optString(key, "").isEmpty()) return;
                JSONArray m = meta.optJSONArray(key);
                meta.put(key, new JSONArray().put(m == null ? 0 : m.optInt(0)).put(Math.min(9999, (m == null ? 0 : m.optInt(1)) + 1)));
            });
        }

        @Override public void pin(int slot, boolean on) {
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                String key = Integer.toString(slot);
                if (slots.optString(key, "").isEmpty()) return;
                JSONArray m = meta.optJSONArray(key);
                int uses = m == null ? 0 : m.optInt(1);
                if (on || uses > 0) meta.put(key, new JSONArray().put(on ? 1 : 0).put(uses)); else meta.remove(key);
            });
        }

        @Override public void remove(int slot) {
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                slots.remove(Integer.toString(slot));
                meta.remove(Integer.toString(slot));
            });
        }

        @Override public void restore(int slot, String raw, boolean pin, int uses) {   // 실행 취소
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                String key = Integer.toString(slot);
                if (!slots.optString(key, "").isEmpty()) return;   // the slot was taken meanwhile: not overwritten
                slots.put(key, raw);
                if (pin || uses > 0) meta.put(key, new JSONArray().put(pin ? 1 : 0).put(uses));
            });
        }

        @Override public void edit(int slot) {   // the web editor opens that shortcut (`&e=<position>`)
            openApp("settings", "shortcuts", ShortcutsActivity.rank(TailmonService.this, slot));
        }

        @Override public boolean recordOn() { return Account.modules(TailmonService.this).optInt("record", 1) != 0; }

        @Override public boolean recording() { return ScreenRecorder.recording(); }

        @Override public void open(int slot, Uri url) { ShortcutsActivity.open(TailmonService.this, slot, url); }

        @Override public void shown(boolean open) {
            brain.bubble(open);
            if (open) startLoop();
        }

        @Override public void action(int kind) {
            switch (kind) {
                case PetBubble.EDIT:
                    openApp("settings", "shortcuts");   // the editor is on the web page: 설정 -> 바로가기
                    break;
                case PetBubble.ROAM: {
                    boolean on = !roaming();
                    prefs(TailmonService.this).edit().putBoolean("roam", on).apply();
                    putPet("roam", on ? 1 : 0);
                    brain.flags(on, playing());
                    startLoop();
                    publishMenu(true);
                    Toast.makeText(TailmonService.this, on ? Tx.t("TOAST_ROAM") : Tx.t("TOAST_STAY"), Toast.LENGTH_SHORT).show();
                    break;
                }
                case PetBubble.FEED:   // 밥 주기: one meal from the stock (server feed, docs/SPECIES.md 4.3); the answer says what happened
                    feed();
                    break;
                case PetBubble.PARCEL:   // 파일 보내기: the system picker (an activity, as a service gets no result), then ParcelActivity sends
                    ParcelActivity.pick(TailmonService.this);
                    break;
                case PetBubble.WEB:
                    openApp("");
                    break;
                case PetBubble.RECORD:   // 화면 녹화 / 녹화 중지 (the PC's record hotkey and bubble item)
                    if (ScreenRecorder.recording()) ScreenRecorder.stop(TailmonService.this);
                    else ScreenRecorder.toggle(TailmonService.this, Account.modules(TailmonService.this));
                    break;
                case PetBubble.EXIT:     // 아이몬 종료: the pet off on this phone (the app turns her on again)
                    turnOff(TailmonService.this);
                    break;
            }
        }
    };

    /** the app (the web page) at a tab: "" 내 아이몬, "settings" 설정, ... */
    private void openApp(String page) { openApp(page, ""); }

    private void openApp(String page, String section) { openApp(page, section, 0); }

    private void openApp(String page, String section, int edit) {
        startActivity(new Intent(this, MainActivity.class).putExtra("page", page).putExtra("section", section).putExtra("edit", edit)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
    }

    /* ------------------------------------------------------------ notification */

    /* ------------------------------------------------------------ the first-summon hint and the achievement cards
       (docs/SERVER.md "Achievements and the first-run tour"; the PC does the same in aimon_engage.c)
       The server decides what was earned and whether the hint was shown: achvPending lists new achievements. This only asks
       and shows the cards beside her (the 일정 알림 card: PetBubble.showNote). */

    private static final long ENGAGE_BEAT_MS = 1000, ACHV_POLL_MS = 45000, HINT_DELAY_MS = 6000;
    private long engSeen, engAchvNext;
    private boolean engTourAsked, engTourBusy, engAchvBusy;
    private String engDevice = "";
    private final java.util.ArrayList<String[]> engNotes = new java.util.ArrayList<>();

    private void queueNote(String when, String text) {
        if (engNotes.size() < 6) engNotes.add(new String[]{when, text});
    }

    /** once a second: the hint, the achievements and one card at a time */
    private final Runnable engageTick = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            try { engage(); } catch (RuntimeException ignored) { /* never takes the pet down */ }
            main.postDelayed(this, ENGAGE_BEAT_MS);
        }
    };

    private void engage() {
        long now = SystemClock.elapsedRealtime();
        String dev = Account.device(this);
        if (!dev.equals(engDevice)) {   // another sign-in: the hint is asked again for that account
            engDevice = dev;
            engTourAsked = engTourBusy = engAchvBusy = false;
            engSeen = 0;
            engNotes.clear();
            engAchvNext = now;
        }
        boolean onScreen = attached && present && screenOn && brain != null && brain.visible();
        if (!Account.signedIn(this) || !onScreen) { engSeen = 0; return; }
        if (engSeen == 0) engSeen = now;
        if (!engTourAsked && !engTourBusy && now - engSeen >= HINT_DELAY_MS) {   // asked once she has been on screen a few seconds
            engTourBusy = true;
            net.post(() -> {
                JSONObject v = null;
                try { v = Account.request(this, Account.ensure(this), "get", new JSONArray().put("tour"), 30000); } catch (Exception ignored) {}
                final JSONObject got = v;
                main.post(() -> {
                    engTourBusy = false;
                    if (destroyed || got == null) return;   // asked again at the next beat
                    engTourAsked = true;
                    JSONObject val = got.optJSONObject("value");
                    if ((val == null ? got : val).optLong("hint", 0) > 0) return;   // already shown on some device of this account
                    queueNote(Tx.t("F_HINT_WHEN"), Tx.t("F_HINT_TEXT"));
                    net.post(() -> { try { Account.request(this, Account.ensure(this), "tourDone", new JSONArray().put("hint"), 30000); } catch (Exception ignored) {} });
                });
            });
        }
        if (!engAchvBusy && engTourAsked && now >= engAchvNext) {   // the device that holds her shows what was earned
            engAchvBusy = true;
            engAchvNext = now + ACHV_POLL_MS;
            net.post(() -> {
                JSONObject v = null;
                try { v = Account.request(this, Account.ensure(this), "achvPending", new JSONArray(), 30000); } catch (Exception ignored) {}
                final JSONObject got = v;
                main.post(() -> {
                    engAchvBusy = false;
                    if (destroyed || got == null) return;
                    JSONArray items = got.optJSONArray("items");
                    if (items == null || items.length() == 0) return;
                    JSONArray ids = new JSONArray();
                    for (int i = 0; i < items.length() && i < 3; i++) {
                        JSONObject it = items.optJSONObject(i);
                        if (it == null) continue;
                        String name = it.optString("name", "");
                        if (!name.isEmpty()) queueNote(Tx.t("F_ACHV_WHEN", it.optInt("coins", 0)), name);
                        ids.put(it.optString("id", ""));
                    }
                    net.post(() -> { try { Account.request(this, Account.ensure(this), "achvSeen", new JSONArray().put(ids), 30000); } catch (Exception ignored) {} });
                });
            });
        }
        // one card at a time, beside her, when no other card is up and the bubble is closed (it is a menu)
        // (the card closes itself: PetBubble.NOTE_MS, by touch or time)
        if (!engNotes.isEmpty() && agCard.isEmpty() && !soVisitWaiting() && !typing && !bubble.isOpen() && !bubble.noteShown()) {
            String[] n = engNotes.remove(0);
            bubble.showNote(petRect(), workArea(), n[0], n[1], PetBubble.NOTE_MS);
        }
    }

    private Notification notification() {
        boolean mine = doc != null && me.equals(doc.optString("owner"));   // the line says where she is
        String text;
        if (!problem.isEmpty()) text = problem;
        else if (doc == null || doc.isNull("owner") || doc.optString("owner").isEmpty()) text = Tx.t("N_NONE");
        else if (mine) text = Tx.t("N_PHONE");
        else if ("pc".equals(doc.optString("kind"))) text = Tx.t("N_DEV", "PC " + doc.optString("name"));
        else text = Tx.t("N_DEV", doc.optString("name"));
        if (problem.isEmpty() && doc != null && doc.has("exp")) text += " · EXP " + doc.optLong("exp");
        int imm = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), imm);
        // no buttons (PC로 보내기 / 폰으로 소환 / 끄기 until 2026-12-03): the widget and the bubble do that; a tap opens the app
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle(Tx.t("AIMON"))
                .setContentText(text)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .setContentIntent(open);
        if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_DEFERRED);
        return b.build();
    }

    private void refreshNotification() {
        getSystemService(NotificationManager.class).notify(NOTE_ID, notification());
        publishMenu(false);
        refreshWidget();
    }

    /* ------------------------------------------------------------ the web page: this phone's menu and its commands */

    private static final int M_OFF = 1, M_ROAM = 2, M_SUMMON = 3, M_SEND = 4, M_UPDATE = 5;

    private void publishMenu(boolean force) {
        if (destroyed || !screenOn || !Account.signedIn(this) || me.isEmpty()) return;
        boolean mine = doc != null && me.equals(doc.optString("owner"));
        String json;
        try {
            JSONArray items = new JSONArray()
                    .put(new JSONObject().put("id", M_SUMMON).put("t", Tx.t("W_SUMMON")).put("d", mine && present))
                    .put(new JSONObject().put("id", M_SEND).put("t", Tx.t("MENU_SEND")).put("d", !canSend()))
                    .put(new JSONObject().put("id", M_ROAM).put("t", roaming() ? Tx.t("MENU_ROAM_OFF") : Tx.t("MENU_ROAM_ON")))
                    .put(new JSONObject().put("s", 1))
                    .put(new JSONObject().put("id", M_UPDATE).put("t", Tx.t("MENU_UPDATE")))
                    .put(new JSONObject().put("id", M_OFF).put("t", Tx.t("MENU_OFF")).put("x", true));
            json = new JSONObject().put("kind", "android").put("items", items).toString();
        } catch (Exception e) { return; }
        long now = android.os.SystemClock.elapsedRealtime();
        if (!force && json.equals(menuSent) && now - menuAt < MENU_BEAT_MS) return;
        menuSent = json;
        menuAt = now;
        try { call("put", new JSONArray().put("m-" + me.replace(':', '-')).put(new JSONObject(json))); } catch (Exception ignored) {}
    }

    private void command(int item) {
        switch (item) {
            case M_OFF: turnOff(this); return;
            case M_ROAM: bubbleHost.action(PetBubble.ROAM); break;
            case M_SUMMON: summonHere(); break;
            case M_SEND: if (canSend()) send(); break;
            case M_UPDATE: net.post(() -> Updater.check(TailmonService.this, true)); break;
            default: return;
        }
        publishMenu(true);
    }

    /* ------------------------------------------------------------ helpers */

    private Rect screenBounds() {
        if (Build.VERSION.SDK_INT >= 30) {
            Rect b = wm.getMaximumWindowMetrics().getBounds();
            return new Rect(0, 0, b.width(), b.height());
        }
        DisplayMetrics m = new DisplayMetrics();
        wm.getDefaultDisplay().getRealMetrics(m);
        return new Rect(0, 0, m.widthPixels, m.heightPixels);
    }

    /** the screen without the status and navigation bars: where she walks */
    private Rect workArea() {
        Rect s = screenBounds();
        if (Build.VERSION.SDK_INT >= 30) {
            android.graphics.Insets i = wm.getMaximumWindowMetrics().getWindowInsets()
                    .getInsetsIgnoringVisibility(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            return new Rect(s.left + i.left, s.top + i.top, s.right - i.right, s.bottom - i.bottom);
        }
        return new Rect(s.left, s.top + dimen("status_bar_height"), s.right, s.bottom - dimen("navigation_bar_height"));
    }

    private int dimen(String name) {
        int id = getResources().getIdentifier(name, "dimen", "android");
        return id > 0 ? getResources().getDimensionPixelSize(id) : 0;
    }

}
