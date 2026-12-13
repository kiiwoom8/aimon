package com.kiiwoom8.aimon;

import android.app.KeyguardManager;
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
import android.graphics.Canvas;
import android.graphics.Typeface;
import android.graphics.Paint;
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
    private static final String ARRIVAL_CHANNEL = "arrival";   // files and clipboard texts while she is away ("pet" until 2026-12-05)
    private static final int NOTE_ID = 7301;
    private static final long RENEW_MS = 30000, MARGIN_MS = 30000, CHECK_MS = 5 * 60000, PENDING_MS = 5000,
            MENU_BEAT_MS = 10 * 60000;
    private static final float CAT_DP = 170;   // her window; 96 until 2026-11-30 ("too small"), 150 for the old cat,
                                               // 170 for Nyamo (she fills 3/4 of her square cell)

    private static volatile TailmonService instance;

    private final Handler main = new Handler(Looper.getMainLooper());
    private HandlerThread netThread;
    private Handler net;
    private HandlerThread presenceThread;
    private Handler presenceNet;
    private volatile int wakeGen;
    private boolean wakeTaking, wakeClaimQueued, relayReady, wakeRelaySent, wakeConfirmed, wakeRelayProof;
    private long wakeStarted, parkedConfirmedAt;
    private int wakeAttempt;
    private final java.util.ArrayDeque<String> wakeNonces = new java.util.ArrayDeque<>();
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
    private boolean pressed;              // her own window is being touched
    private long lastTouch;               // uptime of the user's last touch outside her window (0 = none)
    private final Runnable endHold = () -> { if (brain != null && !destroyed) { brain.flags(roamNow(), playing()); startLoop(); } };
    private boolean typing;               // she is faded out: the keyboard is up (KeyboardWatch) or another app is in immersive full screen (Aware)
    private boolean kbUp, fullscreen;     // the two reasons
    private Aware awareness;              // full screen, music, the night, hunger (the PC's aimon_aware.c)
    private boolean answered;             // the server answered since this service started (the widget waits for it)
    /* Offline = no Aimon on this phone (Kim 2026-12-13: "when there is no network connection, aimon appears on phone though
       sync between device could be broken"): she exists on one device only, and only the server says which. Without a
       network this phone cannot know, so it draws her nowhere and shows the orb in its offline look instead. She comes
       back only through a server answer (netUp turns true on the network's return and on any answer). */
    private volatile boolean netUp = true;
    /** elapsedRealtime of the last network event (lost or back): an answer to a request sent before it proves nothing about
     *  the network now (a reply queued before the loss must not cancel the walk-off), so only a later one sets netUp */
    private volatile long netEventAt;
    private final Object netLock = new Object();   // netEventAt and netUp change together: the callback thread and main never interleave a compare and a write

    private void netEvent(boolean up) {
        synchronized (netLock) { netEventAt = android.os.SystemClock.elapsedRealtime(); netUp = up; }
    }

    private void netAnswered(long sent) {
        synchronized (netLock) { if (sent > netEventAt) netUp = true; }
    }
    private static final long OFFLINE_GRACE_MS = 3000;   // a network that is back within this does not send her off
    private long renewedSeq = -1;         // the ownership (seq) this phone already renewed to take her (a hand-over it never took)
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
    /** at most a day of lit time the server did not get is kept (docs/SERVER.md "Exp"): a renew, park or send that failed gives
     *  its time back, and a restart reads what was kept. The server credits only the time that really passed and 1 exp a minute. */
    private static final long SHOWN_KEEP_MS = 24L * 3600000;
    private long validUntil;              // elapsedRealtime until which a reply confirmed her lease here
    private long hiddenLeaseSeq = -1;     // a local deadline hid her during this ownership
    private boolean fromDark;             // the screen went off since she was last shown: the next showing teleports in
    private boolean wakeFromParked;       // a hidden dark-screen copy may need the away-time greeting
    // The fastest switch (Kim 2026-12-03: "i need the fastest switch between pc and mobile"; "remains there as if it
    // were there even when screen is off"): at screen off she is parked (the server counts her as gone, so the PC in
    // use takes her at once) but stays drawn on the dark screen; on wake the lease is confirmed before showing.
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
    private Handoff handoff;                      // the clipboard / 폰 찾기 / 폰 배터리 tools (own relay poll; set in onCreate)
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

    static void setBootStart(Context c, boolean on) { prefs(c).edit().putBoolean("boot", on).apply(); BootWait.mirror(c); }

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
        BootWait.mirror(c);
        start(c, ON);
    }

    /** 소환: the pet comes to this phone (she disappears from the PC first) */
    static void summon(Context c) {
        prefs(c).edit().putBoolean("on", true).apply();
        BootWait.mirror(c);
        start(c, SUMMON);
    }

    static void turnOff(Context c) {
        prefs(c).edit().putBoolean("on", false).apply();
        BootWait.mirror(c);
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
        BootWait.mirror(this);   // an install from before the copy fills it at its first run (BootWait)
        me = Account.device(this);
        loadShown();
        if (moduleOn("note")) NoteOutbox.kick(this);   // 메모 changes made with no connection are sent (a module switched off sends nothing, deletes nothing)
        Alarms.refreshAsync(this);   // 알람: the view is read again and AlarmManager set (also when the pet starts after a reboot)
        density = getResources().getDisplayMetrics().density;
        // Android needs a notification while the pet runs (notification() says why it stays and how the user hides it).
        // The channel is LOW: Android raises a foreground service's MIN channel to LOW anyway (it was created MIN on
        // 2026-12-03); a channel the user switched off stays off. "tailmon" was the channel before "pet". Files and
        // clipboard texts that arrive while she is away have their own channel, so switching "pet" off loses nothing.
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.deleteNotificationChannel("tailmon");
        NotificationChannel ch = new NotificationChannel(CHANNEL, Tx.t("N_CHANNEL"), NotificationManager.IMPORTANCE_LOW);
        ch.setDescription(Tx.t("N_CHANNEL_DESC"));
        ch.setShowBadge(false);
        ch.setSound(null, null);
        ch.enableVibration(false);
        nm.createNotificationChannel(ch);
        nm.createNotificationChannel(new NotificationChannel(ARRIVAL_CHANNEL, Tx.t("ARRIVAL_CHANNEL"), NotificationManager.IMPORTANCE_LOW));
        if (Build.VERSION.SDK_INT >= 34) startForeground(NOTE_ID, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(NOTE_ID, notification());

        netThread = new HandlerThread("tailmon-net");
        netThread.start();
        net = new Handler(netThread.getLooper());
        presenceThread = new HandlerThread("tailmon-presence");
        presenceThread.start();
        presenceNet = new Handler(presenceThread.getLooper());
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
        handoff = new Handoff(this, new Handoff.Host() {   // clipboard, 폰 찾기, 폰 배터리 (Handoff.java): cards go through the parcel cards' queue
            @Override public void card(Parcels.Arrival a) {
                main.post(() -> {
                    if (destroyed) return;
                    if (pcQueue.size() < 6) pcQueue.add(a); else parcelNotify(a);
                    parcelCards();
                });
            }

            @Override public void changed() { main.post(() -> publishMenu(true)); }
        });
        handoff.start();
        wm = getSystemService(WindowManager.class);
        Rect s = screenBounds(), w = petArea();
        sizeLimit = stepsThatFit(density, Math.min(s.width(), s.height()), null);
        petSize = Math.min(size(this), sizeLimit);
        brain = new TailmonBrain(this, catPx(petSize), w, s, homeX(), homeY());
        measureSizeMax();   // the form showing may be smaller than the partner canvas
        brain.flags(roamNow(), playing());
        if (!brain.live()) firstPack();   // the release APK has no pack: she is the still picture until the first download
        bubble = new PetBubble(this, wm, bubbleHost);
        widget = new SummonWidget(this, wm, prefs(this), new SummonWidget.Host() {
            @Override public void summon() { summonHere(); }
            @Override public void openWeb() { openApp(""); }
            @Override public void quit() { turnOff(TailmonService.this); }
        });
        keyboard = new KeyboardWatch(this, wm, on -> { kbUp = on; typingChanged(kbUp || fullscreen); });
        awareness = new Aware(this, wm, new Aware.Host() {
            @Override public boolean active() { return attached && screenOn && present; }
            @Override public void immersive(boolean on) { fullscreen = on; typingChanged(kbUp || fullscreen); }   // 전체 화면에서 숨기: faded out like for the keyboard
            @Override public boolean say(String when, String title) {   // 배고픔: the one line a day
                if (destroyed || !attached || !present || typing || !brain.visible() || bubble.isOpen() || bubble.noteShown()) return false;
                bubble.showNote(petRect(), workArea(), when, title, PetBubble.NOTE_MS);
                return true;
            }
        });
        awareness.brain(brain);
        // the 화면 녹화 module's 아이몬만 mode draws her where she stands, on green (ScreenRecorder)
        ScreenRecorder.setPetPainter(c -> {
            if (!attached || !present || brain == null || !brain.visible() || brain.typingGone()) return false;
            c.save();
            c.translate(lp.x, lp.y);
            brain.draw(c, brain.width(), brain.height());
            c.restore();
            return true;
        });
        // 캡처 (Snip): her overlay and her bubble are out of the picture for the moment it is taken
        Snip.setPetHider(on -> {
            if (view == null) return;
            if (on) { bubble.dismiss(false); bubble.hideNote(); }
            view.setVisibility(on ? View.INVISIBLE : View.VISIBLE);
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
        netUp = getSystemService(ConnectivityManager.class).getActiveNetwork() != null;
        getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network);
        main.post(this::refreshWidget);
        screenOn = getSystemService(PowerManager.class).isInteractive();
        main.post(count);
        main.postDelayed(updateCheck, 60000);
        main.postDelayed(agendaTick, 4000);
        Reports.install(this);   // opt-in crash and frame-pacing reports: sent only while the account's reports setting is on
        main.postDelayed(reportCheck, 90000);

        String last = Account.cache(this).getString("doc", null);   // offline: who had her (she shows only after a reply)
        if (last != null) try { apply(new JSONObject(last), 0); } catch (Exception ignored) {}
        main.postDelayed(formCheck, 2000);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? START : String.valueOf(intent.getAction());
        if (OFF.equals(action) || !enabled(this)) {
            prefs(this).edit().putBoolean("on", false).apply();
            BootWait.mirror(this);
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
        awareness.start();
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
        if (shownMs > 0) saveShown();   // not sent yet: the next start sends it
        main.removeCallbacksAndMessages(null);
        if (view != null) { view.animate().cancel(); view.setAlpha(1f); }
        try { unregisterReceiver(screen); } catch (Exception ignored) {}
        try { unregisterReceiver(power); } catch (Exception ignored) {}
        try { getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network); } catch (Exception ignored) {}
        stopLoop();
        ScreenRecorder.setPetPainter(null);
        Snip.setPetHider(null);
        keyboard.stop();
        awareness.stop();
        bubble.dismiss(false);
        bubble.hideNote();
        widget.dismiss();
        if (view != null) { view.animate().cancel(); view.setAlpha(1f); }
        if (attached) { try { wm.removeView(view); } catch (Exception ignored) {} attached = false; }
        if (poller != null) poller.interrupt();
        if (relayPoller != null) relayPoller.interrupt();
        if (handoff != null) handoff.stop();
        relayNet.quitSafely();
        netThread.quitSafely();
        presenceThread.quitSafely();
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
                else if (wakeTaking || (doc != null && me.equals(str(doc, "owner")) && !doc.optBoolean("parked")))
                    call("park", new JSONArray().put("").put(0));
                screenOn = false;
                stopWakeTake();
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
                online();
                if (unlocked()) wakeOnScreen();
                else get();
                if (attached) startLoop();
                refreshWidget();
            } else if (Intent.ACTION_USER_PRESENT.equals(a)) {
                screenOn = true;
                online();
                wakeOnScreen();
            }
        }
    };

    private final ConnectivityManager.NetworkCallback network = new ConnectivityManager.NetworkCallback() {
        @Override
        public void onAvailable(Network n) {
            netEvent(true);
            main.post(() -> {
                if (destroyed) return;
                main.removeCallbacks(offlineCheck);
                if (screenOn) { get(); online(); if (wakeTaking) attemptWake(wakeGen); }
                // she was walked off for the lost network and the doc still says she is this phone's: take her back at
                // once (the server renews a lapsed lease of the same seq; its answer shows her), not at the next poll
                if (screenOn && doc != null && me.equals(str(doc, "owner")) && !present && !parkedHere && !holdActive()
                        && unlocked() && Account.signedIn(TailmonService.this)) renewToTake();
                refreshWidget();
            });
        }

        @Override
        public void onLost(Network n) {
            netEvent(false);   // the default callback: no other network took over
            main.post(() -> {
                if (destroyed) return;
                main.removeCallbacks(offlineCheck);
                main.postDelayed(offlineCheck, OFFLINE_GRACE_MS);
                refreshWidget();
            });
        }
    };

    /** 3 s after the network went: still none, so this phone cannot know who has her and shows nobody (the orb shows) */
    private final Runnable offlineCheck = new Runnable() {
        @Override
        public void run() {
            if (destroyed || netUp) return;
            if (summonAt != 0) failSummon(Tx.t("W_NO_NET"));
            if (present && screenOn) {
                hiddenLeaseSeq = -1;   // the return teleports in
                leave();               // doc and validUntil stay: the renew on reconnect takes her back
            } else if (present) expireLease();   // parked and drawn on the dark screen
            refreshWidget();
        }
    };

    /** renew this phone's own ownership now so that its answer shows her (apply -> arrive); at most every 3 s */
    private void renewToTake() {
        long now = android.os.SystemClock.elapsedRealtime();
        if (doc == null || now - lastRenew < 3000) return;
        lastRenew = now;
        call("renew", new JSONArray().put(doc.optLong("seq")).put(brain.state()).put(takeShown()));
    }

    /* ------------------------------------------------------------ presence calls */

    private void accountChanged() {
        if (destroyed) return;
        dismissing = false;   // call() drops the old account's answers: the dismiss's too
        ++bubbleGen;          // and the bubble moves', which do not go through call()
        bubbleMoves.clear();
        ++pollGen;
        polling = false;
        if (poller != null) poller.interrupt();
        if (relayPoller != null) relayPoller.interrupt();
        me = Account.device(this);
        relayChan = Account.cache(this).getString("relay", "");   // the new account's channel (or "": read from whoami)
        stopWakeTake();
        prov = false;
        renewedSeq = -1;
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
        pcWear = pcFetchOk = false;
        form = brain.form();   // the brain keeps its pack across an account switch; refreshForm swaps if needed
        hide();
        if (screenOn && Account.signedIn(this)) { claim("input"); online(); refreshForm(); }
    }

    private void call(String fn, JSONArray args) {
        if (destroyed || (!screenOn && !"release".equals(fn) && !"park".equals(fn))) return;
        final String requestedBy = Account.device(this);
        boolean presenceCall = "claim".equals(fn) || "park".equals(fn) || "renew".equals(fn)
                || "release".equals(fn) || "dismiss".equals(fn) || "summon".equals(fn) || "send".equals(fn);
        (presenceCall ? presenceNet : net).post(() -> {
            try {
                Account.Id id = Account.ensure(this);
                if (!requestedBy.isEmpty() && !id.device.equals(requestedBy)) return;
                long sent = android.os.SystemClock.elapsedRealtime();
                JSONObject v = Account.request(this, id, fn, args, 30000);
                main.post(() -> {
                    if (destroyed || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    problem = "";
                    netAnswered(sent);   // an answer to a request sent after the last network event
                    if ("put".equals(fn)) return;
                    if ("dismiss".equals(fn)) dismissing = false;
                    apply(v, sent, !"presence".equals(fn));
                });
            } catch (Exception e) {
                main.post(() -> {
                    if (destroyed || !requestedBy.equals(Account.device(this))) return;
                    problem = Account.message(e);
                    if ("renew".equals(fn)) renewedSeq = -1;   // a lost renew that took a hand-over: the next answer tries again
                    if ("renew".equals(fn) || "park".equals(fn) || "send".equals(fn) || "dismiss".equals(fn))
                        keepShown(args.optLong(args.length() - 1));   // the last argument is the lit time
                    if ("summon".equals(fn)) { failSummon(summonReason(e)); relayCancel(); }
                    if ("dismiss".equals(fn)) { dismissing = false; dismissFailed(); }
                    refreshNotification();
                });
            }
        });
    }

    private boolean unlocked() {
        return !getSystemService(KeyguardManager.class).isKeyguardLocked();
    }

    private void wakeOnScreen() {
        if (destroyed || !screenOn || !unlocked() || !Account.signedIn(this) || wakeTaking) return;
        long now = SystemClock.elapsedRealtime();
        wakeFromParked = present && parkedHere;
        if (present && !wakeFromParked) return;
        // A parked pet never shows before its own claim's answer (Kim's single-device rule; 연우's review): she parked, the
        // server counts her as gone, and another device may have taken her since. Hidden now, she teleports in on the
        // answer of this wake's claim (mine, clear, ownAt > 0: apply -> arrive). A free pet is the same: no drawing ahead.
        if (wakeFromParked) expireLease();
        wakeTaking = true;
        wakeStarted = now;
        wakeConfirmed = false;
        wakeRelayProof = false;
        wakeAttempt = 0;
        wakeRelaySent = false;
        ++wakeGen;
        final int generation = wakeGen;
        if (prov && present) main.postDelayed(() -> {
            if (wakeTaking && wakeGen == generation && !wakeRelayProof && prov && present) {
                prov = false;
                pendingUntil = 0;
                leave();
            }
        }, 1500);
        main.postDelayed(() -> { if (wakeTaking && wakeGen == generation) stopWakeTake(); }, 15000);
        attemptWake(generation);
    }

    private void stopWakeTake() {
        if (!wakeTaking) return;
        wakeTaking = false;
        ++wakeGen;
        wakeClaimQueued = false;
        boolean confirmed = wakeConfirmed;
        while (!wakeNonces.isEmpty()) {
            String k = wakeNonces.remove();
            cancelled.add(k);
            if (cancelled.size() > 32) cancelled.poll();
            if (!screenOn || !confirmed) relaySend("cancel", me, false, k);
        }
        if (prov && present && !confirmed) {
            prov = false;
            pendingUntil = 0;
            leave();
        }
    }

    private void sendWakeRelay() {
        if (!wakeTaking || wakeRelaySent || !screenOn || !unlocked() || !relayReady || doc == null || doc.optBoolean("away")) return;
        String k = relaySend("summon", me, false, "");
        if (!k.isEmpty()) { wakeNonces.add(k); wakeRelaySent = true; }
    }

    private void attemptWake(int generation) {
        if (destroyed || generation != wakeGen || !wakeTaking || !screenOn || !unlocked()) return;
        if (SystemClock.elapsedRealtime() - wakeStarted >= 15000) { stopWakeTake(); return; }
        if (!answered || doc == null) {
            get();
            main.postDelayed(() -> attemptWake(generation), 500);
            return;
        }
        if (doc.optBoolean("away")) { stopWakeTake(); return; }
        if (wakeClaimQueued) return;
        sendWakeRelay();
        wakeClaimQueued = true;
        final String device = Account.device(this);
        presenceNet.post(() -> {
            try {
                if (generation != wakeGen) return;
                Account.Id id = Account.ensure(this);
                if (generation != wakeGen || !id.device.equals(device)) return;
                long sent = SystemClock.elapsedRealtime();
                JSONObject value = Account.request(this, id, "claim", new JSONArray().put("unlock").put(""), 3000, 8000);
                main.post(() -> {
                    if (destroyed || !id.device.equals(Account.device(this))) return;
                    apply(value, sent, true);
                    if (generation == wakeGen) {
                        wakeClaimQueued = false;
                        if (wakeTaking) scheduleWake(generation);
                    }
                });
            } catch (Exception e) {
                main.post(() -> {
                    if (destroyed || generation != wakeGen) return;
                    wakeClaimQueued = false;
                    scheduleWake(generation);
                });
            }
        });
    }

    private void scheduleWake(int generation) {
        wakeRelaySent = false;
        long[] delays = {500, 1000, 2000, 4000};
        long delay = delays[Math.min(wakeAttempt++, delays.length - 1)];
        main.postDelayed(() -> attemptWake(generation), delay);
    }

    private void claim(String reason) {
        call("claim", new JSONArray().put(reason).put(""));
    }

    private void summonHere() {
        if (summonAt != 0) return;   // on her way already: a second tap does nothing
        if (!netUp && !networkProbe()) {   // offline: no summon, no leaving (the other device may still hold her)
            Toast.makeText(this, Tx.t("E_NO_NET"), Toast.LENGTH_LONG).show();
            refreshWidget();
            return;
        }
        holdUntil = 0;               // asked for again after hiding for another's summon: this phone wants her now
        if (!present) beginSummon();
        // the relay and the server in parallel: the holder hears the relay in ~0.1 s and walks off at once; the
        // server's answer (and the holder's release through it) only confirms
        summonK = present ? "" : relaySend("summon", me, false, "");
        call("summon", new JSONArray().put(""));
    }

    /** the flag may have missed the network's return: ask the system once before a tap is refused */
    private boolean networkProbe() {
        synchronized (netLock) {   // under the lock: a loss reported before this read stays reported, and a later one follows it
            try {
                ConnectivityManager cm = getSystemService(ConnectivityManager.class);
                android.net.NetworkCapabilities c = cm.getNetworkCapabilities(cm.getActiveNetwork());
                if (c != null && c.hasCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET)) {
                    netEventAt = android.os.SystemClock.elapsedRealtime();
                    netUp = true;
                    return true;
                }
            } catch (RuntimeException ignored) { /* no permission or no network */ }
        }
        return false;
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
        if (text.startsWith("moved:")) return Tx.t("E_MOVED");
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

    /** 소환 해제 (Kim 2026-12-08: "add option for desummoning aimon. when desummon, summoning icon appears just like when
     *  aimon move to another device"): the bubble's button. She teleports out at once and the server is told she is
     *  nobody's and away (`dismiss`): no device takes her by itself, not this phone when its screen turns on, not a PC
     *  on its next key. Every device shows its summon icon; a 소환 on any of them brings her there. Until the answer
     *  she is hidden as for a relay summon (holdUntil), so a renew in flight does not pop her back in. */
    private boolean dismissing;   // a 소환 해제 is on its way: no arrival until its answer or failure
    private long dismissAt;       // when it was asked for (holdActive gives up after a minute)

    private void dismissHere() {
        if (!present || parkedHere || doc == null || !me.equals(str(doc, "owner"))) return;
        call("dismiss", new JSONArray().put(brain.state()).put(takeShown()));
        dismissing = true;
        dismissAt = android.os.SystemClock.elapsedRealtime();
        holdUntil = android.os.SystemClock.elapsedRealtime() + HOLD_MS;
        holdTo = "(dismiss)";   // no relay `cancel` is about this hold
        holdRe = "(dismiss)";
        pendingUntil = 0;
        prov = false;
        main.removeCallbacks(holdEnd);
        main.postDelayed(holdEnd, HOLD_MS + 300);
        leave();
        Toast.makeText(this, Tx.t("TOAST_DISMISS"), Toast.LENGTH_LONG).show();
    }

    /** the server did not take the 소환 해제 (offline, signed out): she is still this phone's, so a renew shows her again */
    private void dismissFailed() {
        holdUntil = 0;
        main.removeCallbacks(holdEnd);
        Toast.makeText(this, Tx.t("TOAST_DISMISS_FAIL"), Toast.LENGTH_LONG).show();
        if (doc != null && me.equals(str(doc, "owner")) && screenOn && !present) {
            lastRenew = android.os.SystemClock.elapsedRealtime();
            call("renew", new JSONArray().put(doc.optLong("seq")).put(brain.state()).put(takeShown()));
        }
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
            parcelSync();
            if (dt > 0 && dt <= 5000 && screenOn && present && attached && brain.visible() && shownMs + dt <= SHOWN_KEEP_MS) shownMs += dt;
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

    /** self-update (Updater.java): looks every 15 minutes; Updater checks that often on Wi-Fi, every hour on mobile data */
    private final Runnable updateCheck = new Runnable() {
        @Override
        public void run() {
            if (destroyed) return;
            net.post(() -> Updater.check(TailmonService.this, false));
            if (!brain.live()) firstPack();
            main.postDelayed(this, Updater.UNMETERED_MS);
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

    /** no pack on the phone yet (the release APK has none, 2026-12-04): fetches Nyamo's, or the shown form's, whoever is
     *  signed in or not, and starts the core with it (swapTo); tried at the start and every 15 minutes (updateCheck) */
    private void firstPack() {
        net.post(() -> {
            final String chosen = AimonPacks.ensure(TailmonService.this, "nyamo", "nyamo", 2);
            if (!chosen.isEmpty()) main.post(() -> swapTo(chosen));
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
                final boolean hungry = a != null && a.optInt("hungry", 0) == 1;   // 배고픔 is on and she has not eaten for a day
                main.post(() -> { if (!destroyed && awareness != null) awareness.hungry(hungry); });
                final String chosen = AimonPacks.ensure(TailmonService.this, form, line, stage);   // "" = no pack on the phone yet
                main.post(() -> { notePet(pet, stage); if (!chosen.isEmpty()) swapTo(chosen); });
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
        if (!brain.live()) {   // the still picture (no pack was on the phone at start): the first pack to arrive starts the core
            if (!brain.revive(this, to)) return;
            brain.flags(roamNow(), playing());
            formChanged();
            if (attached && screenOn) startLoop();
            return;
        }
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

    /** the lit time a failed call carried comes back, and is written down so a restart still has it */
    private void keepShown(long ms) {
        if (ms <= 0) return;
        shownMs = Math.min(SHOWN_KEEP_MS, shownMs + ms);
        saveShown();
    }

    private void saveShown() {
        try { Account.cache(this).edit().putLong("shownMs", shownMs).putLong("shownAt", System.currentTimeMillis()).apply(); } catch (RuntimeException ignored) {}
    }

    /** at the service start: what a failure or the last stop kept (less than a day old); read once */
    private void loadShown() {
        try {
            android.content.SharedPreferences p = Account.cache(this);
            long ms = p.getLong("shownMs", 0), at = p.getLong("shownAt", 0), now = System.currentTimeMillis();
            if (ms > 0 && at > 0 && now >= at && now - at < SHOWN_KEEP_MS) shownMs = Math.min(SHOWN_KEEP_MS, shownMs + ms);
            p.edit().remove("shownMs").remove("shownAt").apply();
        } catch (RuntimeException ignored) {}
    }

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
        if (!screenOn) return;
        if (poller != null && poller.isAlive() && polling) {
            if (relayPoller == null || !relayPoller.isAlive()) {
                relayReady = false;
                final int gen = pollGen;
                relayPoller = new Thread(() -> relayPoll(gen), "tailmon-relay-wait");
                relayPoller.start();
            }
            return;
        }
        polling = true;
        relayReady = false;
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
                long before = since;
                long sent = android.os.SystemClock.elapsedRealtime();
                JSONObject v = Account.request(this, id, "wait", new JSONArray().put(since).put(boot ? 0 : 25000), 45000);
                if (!polling || !pollAllowed() || gen != pollGen || !id.device.equals(Account.device(this))) break;
                pollOkAt = android.os.SystemClock.elapsedRealtime();
                since = Math.max(1, v.getLong("seq"));
                JSONObject presence = v.optJSONObject("presence");
                boolean unchanged = !boot && presence == null && v.getLong("seq") == before;
                long received = SystemClock.elapsedRealtime();
                JSONObject docs = v.optJSONObject("docs");
                JSONObject slots = docs == null ? null : docs.optJSONObject("slots");
                boolean linksChanged = docs != null && (docs.optJSONObject("linkmeta") != null || docs.optJSONObject("links:0") != null
                        || boot);   // the shortcut list (server/Links.js) moved on another device or the web page; also at the first answer
                JSONObject pet = docs == null ? null : docs.optJSONObject("pet");   // settings: the boot read applies too
                JSONObject modules = docs == null ? null : docs.optJSONObject("modules");   // 화면 녹화 and its settings
                JSONObject cmd = boot || docs == null ? null : docs.optJSONObject("c-" + id.device.replace(':', '-'));
                boolean aimonsChanged = !boot && docs != null && docs.optJSONObject("aimons") != null;
                JSONObject notes = docs == null ? null : docs.optJSONObject("notes");   // 메모: a change on another device or the web page
                boolean alarmsChanged = docs != null && docs.optJSONObject("alarms") != null;   // 알람: read again (Alarms.refresh)
                boolean calChanged = docs != null && docs.optJSONObject("cal") != null;   // 달력: the open tab reads again (Cal.moved)
                boolean parcelsChanged = docs != null && docs.optJSONObject("parcels") != null;   // also at the first answer: what came while this phone was off
                main.post(() -> {
                    if (destroyed || gen != pollGen || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    if (slots != null) Account.storeSlots(this, id, slots);
                    if (linksChanged) Links.syncAsync(this, () -> { if (!destroyed) refreshBubbleRows(); });   // the apps and long lists of the bubble
                    if (pet != null && Account.storePet(this, id, pet)) applyPet();
                    if (modules != null) {
                        boolean alarmWas = Alarms.moduleOn(this);
                        Account.storeModules(this, id, modules);
                        if (alarmWas != Alarms.moduleOn(this)) Alarms.refreshAsync(this);   // 알람 switched on (read, set) or off (cancelled)
                        CalRemind.refreshAsync(this);   // 메모 or 달력 switched: the reminders are set or cancelled
                    }
                    if (alarmsChanged) Alarms.refreshAsync(this);   // an alarm set, changed or answered on another device (or the first answer)
                    if (presence != null) { problem = ""; apply(presence, sent); }
                    else if (unchanged && !screenOn && sent >= darkSince + 2000 && doc != null
                            && me.equals(str(doc, "owner")) && doc.optBoolean("parked")) parkedConfirmedAt = received;
                    if (cmd != null && cmd.optJSONObject("value") != null) command(cmd.optJSONObject("value").optInt("item"));
                    if (aimonsChanged) refreshForm();   // a purchase, a switch, a hatch or an admin form
                    if (calChanged) { Cal.moved(); CalRemind.refreshAsync(this); }   // also the first answer: the reminders are set again with the service
                    if (parcelsChanged) parcelInbox();   // a file may be waiting for this phone
                    if (notes != null && notes.optJSONObject("value") != null) {
                        ntItems = Notes.items(notes.optJSONObject("value").optJSONArray("items"));
                        ntLoaded = true;
                        Notes.remember(this, ntItems, 0);   // an open 메모 sheet shows the change
                    }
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
        // the hold's time can run out while the dismiss still waits (미나미's review); a minute at most, so a dismiss whose
        // answer is dropped (call() drops it after an account change) cannot keep her hidden for good
        if (dismissing && android.os.SystemClock.elapsedRealtime() - dismissAt < 60000) return true;
        dismissing = false;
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
        return relaySend(t, to, parked, re, "");
    }

    private String relaySend(String t, String to, boolean parked, String re, String state) {
        final String chan = relayChan;
        if (chan.isEmpty() || destroyed || me.isEmpty()) return "";
        try {
            String k = java.util.UUID.randomUUID().toString().replace("-", "").substring(0, 16);
            JSONObject m = new JSONObject().put("t", t).put("by", me).put("k", k).put("seq", docSeq());
            if (!to.isEmpty()) m.put("to", to);
            if (!re.isEmpty()) m.put("re", re);
            if (parked) m.put("parked", true);
            if (!state.isEmpty()) {
                try {
                    m.put("state", new JSONObject(state));
                    if (m.toString().getBytes("UTF-8").length > 512) m.remove("state");
                } catch (Exception ignored) { m.remove("state"); }
            }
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
                main.post(() -> {
                    if (!destroyed && gen == pollGen) {
                        relayReady = true;
                        if (wakeTaking) sendWakeRelay();
                    }
                });
                backoff = 1000;
                long now = v.optLong("now");
                JSONArray msgs = v.optJSONArray("msgs");
                for (int i = 0; msgs != null && i < msgs.length(); i++) {
                    final JSONObject m = msgs.getJSONObject(i);
                    if (now > 0 && m.optLong("at") > 0 && now - m.optLong("at") > 30000) continue;   // older than 30 s: ignored
                    if ("update".equals(m.optString("t"))) {   // the release watcher (web/relay.py): a new build is out; no sender, no presence
                        if ("android".equals(m.optString("os"))) net.post(() -> Updater.hinted(TailmonService.this));
                        continue;
                    }
                    final String from = chan;
                    main.post(() -> {
                        if (destroyed || gen != pollGen || !from.equals(relayChan)) return;
                        relayMessage(m);
                    });
                }
            } catch (Exception e) {
                after = -1;
                main.post(() -> { if (gen == pollGen) relayReady = false; });
                try { Thread.sleep(backoff); } catch (InterruptedException done) { break; }
                backoff = Math.min(backoff * 2, 30000);
            }
        }
        Thread ended = Thread.currentThread();
        main.post(() -> {
            if (!destroyed && gen == pollGen && relayPoller == ended) {
                relayReady = false;
                relayPoller = null;
                if (screenOn) online();
            }
        });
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
            String state = brain.state();
            leave();
            relaySend("gone", to, false, k, state);
        } else if ("gone".equals(t)) {
            // only the device last known as her holder (or anyone when she was nobody's) may say she is gone, and not about
            // a presence older than this phone knows (one older when this phone is already named: the summon that named it
            // made the next seq)
            boolean fromKnown = !knownDev.isEmpty() && knownDev.equals(by), freeKnown = !mine && knownFree;
            boolean provisionalHolder = wakeTaking && mine && doc.optBoolean("parked")
                    && wakeNonces.contains(m.optString("re"));
            if (!screenOn || !unlocked() || seq < mySeq - (mine ? 1 : 0)
                    || !(fromKnown || freeKnown || provisionalHolder)) return;
            if (present) {
                if (wakeTaking && prov && !m.optBoolean("parked") && to.equals(me)
                        && wakeNonces.contains(m.optString("re"))) {
                    wakeRelayProof = true;
                    provFrom = by;
                }
                return;
            }
            if (m.optBoolean("parked")) {
                if (wakeTaking) return;
                // a holder went dark (sleep, lock, display off, screen off): this phone in use claims her at once; the
                // claim's answer shows her (a second device may be claiming too, and only the server picks one)
                if (mine) return;
                freeElsewhere = true;   // claim only: she shows on the claim's answer, never on the relay's word
                lastWake = android.os.SystemClock.elapsedRealtime();
                call("claim", new JSONArray().put("wake").put(""));
            }
            // a `gone` addressed to this phone (the holder walked off for its summon) draws nothing: she shows only on the
            // server's own document (owner = this phone, clear, not parked, ownAt > 0, lease valid; apply). The relay only
            // makes the holder leave early; the holder's release makes the document clear (연우's review: a client that
            // treated `gone` as clear desynced handTo_'s from / fromLease).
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

    /** when the holder itself last took or kept her (server `ownAt`; a build before it: `credAt`); 0 = handed to it, never taken */
    private static long ownAtOf(JSONObject d) { return d.has("ownAt") ? d.optLong("ownAt") : d.optLong("credAt"); }

    /* ------------------------------------------------------------ who holds her */

    /** a presence document from the server; sent: elapsedRealtime when its request went out (0: cached, never valid) */
    private void apply(JSONObject d, long sent) { apply(d, sent, false); }

    /** answer: the reply to a call this phone made (claim, summon, renew, ...), as against a long-poll or presence read */
    private void apply(JSONObject d, long sent, boolean answer) {
        // An answer the server wrote before the last applied one (a long poll and a call crossing) is old news. By
        // the server's clock: comparing leases dropped every park (its lease is now, earlier than the renew's), so a
        // PC that parked her stayed live here and the screen-on `wake` never came.
        netAnswered(sent);   // a server answer to a request sent after the last network event: there is a network
        long dnow = d.optLong("now", 0);
        // ... and one of the same millisecond with a lower seq (a renew answered in the dismiss's millisecond came back after it)
        if (dnow > 0 && (dnow < docNow || (dnow == docNow && doc != null && d.optLong("seq") < doc.optLong("seq")))) return;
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
        // 소환 해제 (`away`, dismissHere): she is nobody's and stays away until a 소환, so she is never free to take: not
        // shown ahead of a claim, not claimed when this phone is in use, not kept on a claim's word
        if (!screenOn && mine && d.optBoolean("parked") && sent >= darkSince + 2000)
            parkedConfirmedAt = sent;
        if (!screenOn && mine && !d.optBoolean("parked") && sent > 0)
            call("park", new JSONArray().put("").put(0));
        boolean away = d.optBoolean("away");
        boolean free = !away && (d.optString("owner").isEmpty() || d.optBoolean("parked") || d.optLong("lease") <= d.optLong("now"));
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
            if (d.optBoolean("clear") && !d.optBoolean("parked") && valid && !present && screenOn && unlocked() && Account.signedIn(this) && !holdActive()) {
                // Handed to this phone (web page, another device) and never taken: the server still counts the previous
                // holder as the one on a screen. Take her first (a renew); the answer carries ownAt, then she shows. Two
                // summons in a row cannot both be granted a clear show (the server waits for this phone on the next hand-over).
                long own = ownAtOf(d);
                if (own > 0) {
                    arrive(d.opt("state"), d.optLong("seq") == hiddenLeaseSeq);
                    hiddenLeaseSeq = -1;
                } else if (sent > 0 && renewedSeq != d.optLong("seq")) {
                    renewedSeq = d.optLong("seq");
                    lastRenew = 0;
                    renewToTake();
                }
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
            else if (away) { /* sent away: only the summon icon (or 소환 anywhere) brings her; the server refuses a claim */ }
            else if (wakeTaking) { /* wait for this wake to confirm ownership */ }
            else if (d.optString("owner").isEmpty() && sent > 0 && screenOn && unlocked()) { wake(); }
            // the holder parked her (a PC that slept, locked or turned its display off) or let its lease run out
            // while this phone's screen is on: take her now
            else if (sent > 0 && screenOn && unlocked() && Account.signedIn(this)
                    && (d.optBoolean("parked") || d.optLong("lease") <= d.optLong("now"))) wake();
        }
        if (wakeTaking && screenOn && unlocked() && sent >= wakeStarted) {
            if (mine && d.optBoolean("clear") && !d.optBoolean("parked")) { prov = false; wakeConfirmed = true; stopWakeTake(); }
            else if (away) stopWakeTake();
        }
        parcelSync();   // her bag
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
        if (!Settings.canDrawOverlays(this) || !netUp) return;   // offline: nobody is drawn (the server's word is missing)
        present = true;
        parkedHere = false;
        endSummon();   // she is here: the orb's summoning state ends (the orb fades out)
        if (brain.stepSwap()) formChanged();   // a switch made while she was away goes in before she shows
        pcWear = bagWanted();   // she comes with her bag, when there are files in it: the teleport in shows it
        pcWearAt = SystemClock.elapsedRealtime();
        pcPhase = 0;
        brain.parcel(pcWear ? 3 : 0);
        if (resume && !fromDark) brain.resumeHere(); else brain.arrive(state);
        if (wakeFromParked && darkSince > 0) brain.back(SystemClock.elapsedRealtime() - darkSince);
        wakeFromParked = false;
        fromDark = false;
        if (!pcArrival.isEmpty()) {   // she brought a file sent to this phone alone: she takes the bag off
            pcArrival = "";
            if (!pcWear) parcelPhase(2);
        }
        ensureView();
        lp.width = brain.width();
        lp.height = brain.height();
        lp.x = brain.x();
        lp.y = brain.y();
        applyWindow();   // arriving while the keyboard is up: hidden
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
        pcPhase = 0;
        pcWear = pcFetchOk = false;   // the core keeps the bag on her through the teleport out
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
        pcWear = pcFetchOk = false;
        parkedHere = false;
        pendingUntil = 0;
        brain.vanish();
        bubble.dismiss(false);
        bubble.hideNote();
        if (view != null) { view.animate().cancel(); view.setAlpha(1f); }
        if (attached) { try { wm.removeView(view); } catch (Exception ignored) {} attached = false; }
        stopLoop();
        releaseIfDue();
        refreshWidget();
    }

    /** the summon widget shows while she is not on this phone: another device has her, she is parked, or nobody does
     *  (only after a server answer, never offline: a widget that cannot summon would mislead) */
    private void refreshBubbleRows() { if (bubble != null) bubble.refreshRows(); }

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
        boolean ok = enabled(this) && Account.signedIn(this) && Settings.canDrawOverlays(this) && !typing;   // the orb fades out while the keyboard is up
        // Offline (netUp): the orb stays whatever `problem` says and without a server answer (a cold start with no network
        // has none), in its offline look: no Aimon is drawn here, and a tap explains instead of summoning.
        boolean offline = !netUp && ok && !present && !(attached && brain.visible());
        boolean want = offline || (elsewhere && ok && (problem.isEmpty() || summoning));
        if (want) {
            if (offline && !summoning) widget.setMode(3, null);
            else if (!offline && widget.mode() == 3) widget.setMode(0, null);
        } else if (widget.mode() == 3) widget.setMode(0, null);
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
        if (!netUp) return Tx.t("W_NO_NET");
        String where = homeWhere;
        return where.isEmpty() ? Tx.t("W_SUMMON") : Tx.t("W_TAP", where);
    }

    private void ensureView() {
        if (view != null) return;
        view = new CatView(this);
        lp = new WindowManager.LayoutParams(brain.width(), brain.height(), WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        | WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        lp.setTitle("Tailmon");
    }

    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        refreshArea();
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
            applyWindow();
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
    private boolean keyboardReason;

    private void typingChanged(boolean on) {
        if (destroyed || (on == typing && (!on || keyboardReason == kbUp))) return;
        keyboardReason = kbUp;
        if (on && bubble.searching()) return;   // the bubble's own search field has the keyboard: she stays
        if (on == typing) return;   // only the reason changed, keep the fade
        typing = on;
        if (on) {
            bubble.dismiss(false);
            bubble.hideNote();
        } else if (view != null) view.clearHint();
        brain.typing(on);
        applyWindow();
        if (attached) {
            view.invalidate();
            startLoop();
        }
        refreshWidget();
    }

    /** her window: NOT_TOUCHABLE only while she is hidden for the keyboard (alpha 0); otherwise touchable at full opacity
     *  (she no longer turns see-through or lets taps pass after the user's taps elsewhere: Kim 2026-12-13) */
    private void applyWindow() {
        if (lp == null) return;
        boolean gone = typing && (brain.typingGone() || !brain.live());
        float[] w = RoamPolicy.window(gone);
        int flags = w[0] != 0 ? lp.flags | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                : lp.flags & ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
        float a = w[1];
        if (flags == lp.flags && a == lp.alpha) return;
        lp.flags = flags;
        lp.alpha = a;
        if (attached) wm.updateViewLayout(view, lp);
    }

    private boolean touchBusy() { return RoamPolicy.touchBusy(android.os.SystemClock.uptimeMillis(), lastTouch); }

    /** the core is told "roaming" only while the user is not busy with the phone */
    private boolean roamNow() { return RoamPolicy.roamNow(roaming(), touchBusy()); }

    /** the user touched the screen outside her window (ACTION_OUTSIDE): she starts no new walk for a while */
    private void userTouched() {
        if (!RoamPolicy.countsAsUserTouch(present, typing, bubble.isOpen(), bubble.noteShown(), destroyed, pressed)) return;
        boolean wasBusy = touchBusy();   // O(1) per tap: the core is told only when the hold starts
        lastTouch = android.os.SystemClock.uptimeMillis();
        main.removeCallbacks(endHold);
        main.postDelayed(endHold, RoamPolicy.ROAM_HOLD_MS + 50);
        if (!wasBusy) brain.flags(roamNow(), playing());
    }

    private void startLoop() {
        if (destroyed || looping || !screenOn) return;
        looping = true;
        lastFrame = 0;
        Reports.frameReset();
        Choreographer.getInstance().postFrameCallback(frame);
    }

    private void stopLoop() {
        // A normal animation pause (including the end of a fade) keeps the explanation visible.
        if (view != null && (destroyed || !screenOn || !attached)) view.clearHint();
        looping = false;
        Reports.frameReset();
        Choreographer.getInstance().removeFrameCallback(frame);
    }

    private final class CatView extends View {
        private View hint;
        private final Runnable expireHint = this::clearHint;

        void clearHint() {
            main.removeCallbacks(expireHint);
            if (hint != null) wm.removeViewImmediate(hint);
            hint = null;
        }

        void touchHint(String text) {
            clearHint();
            hint = PetCard.hint(TailmonService.this, wm, lp, text);
            if (hint != null) main.postDelayed(expireHint, 1500);
        }

        private boolean singleTouch;
        CatView(Context c) { super(c); setContentDescription(Tx.t("CAT_DESC")); setClickable(true); }

        /* a tap opens the bubble beside her, a tap on her while it is open closes it (as on the PC) */
        @Override public boolean performClick() {
            super.performClick();
            if (handoff != null && handoff.stopFindByTap()) return true;   // 폰 찾기: a tap on her stops the alarm
            if (bubble.isOpen()) bubble.dismiss(true);
            else if (present && !bubble.justClosed())
                bubble.show(new Rect(lp.x, lp.y, lp.x + brain.width(), lp.y + brain.height()), workArea());
            return true;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            brain.draw(canvas, getWidth(), getHeight());
        }

        /* only her own window is touchable: press, drag and drop her (the core reacts); the rest goes to the app below */
        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (e.getActionMasked() == MotionEvent.ACTION_OUTSIDE) { userTouched(); return true; }
            if (!present) {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) touchHint(Tx.t("TOUCH_AWAY"));
                return true;
            }
            int what;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: singleTouch = true; what = 0; break;
                case MotionEvent.ACTION_MOVE: what = 1; break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: what = 2; break;
                case MotionEvent.ACTION_POINTER_DOWN: singleTouch = false; return true;
                default: return true;
            }
            pressed = what != 2;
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
        refreshArea();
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
        brain.flags(roamNow(), playing());
        if (awareness != null) awareness.settingsChanged();   // hidefs, aware, night, hungry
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

    /** A bubble button dragged to another place (PetBubble.dropButton; the PC's secretary.c bmove_*): the cached `pet` copy
     *  gets the new layout at once (so the bubble shows it and a putPet meanwhile sends it, not the old one); the server's
     *  bubbleMove moves the button in the layout as stored there (a change made meanwhile elsewhere stays) and its answer is
     *  kept. The bubble shows the layout the account last confirmed with the moves not answered yet applied in order (`net`
     *  sends them one at a time), so a failed move leaves exactly that move out (미나미 #30: a snapshot taken at the drag
     *  put an unsaved earlier move back, and the next putPet stored it) and says so. */
    private void bubbleMove(String moved, String id, String ref, boolean after) {
        if (bubbleMoves.isEmpty()) bubbleConfirmed = Account.pet(this).optString("bubble", "");
        bubbleMoves.add(new String[]{id, ref, after ? "after" : ""});
        cacheBubble(moved);
        final int gen = bubbleGen;
        net.post(() -> {
            String now = null;
            try {
                Account.Id aid = Account.ensure(TailmonService.this);
                now = Account.request(TailmonService.this, aid, "bubbleMove", new JSONArray().put(id).put(ref).put(after), 30000)
                        .optString("bubble", "");
            } catch (Exception e) {
                android.util.Log.w("Aimon", "bubble move not saved: " + e.getMessage());
            }
            final String answer = now;
            main.post(() -> bubbleAnswered(gen, answer));
        });
    }

    private String bubbleConfirmed = "";   // the layout the account last confirmed (the cached one when the first move went)
    private final java.util.List<String[]> bubbleMoves = new java.util.ArrayList<>();   // sent and not answered, in order: id, ref, "after"
    private int bubbleGen;   // another sign-in: the old account's answers change nothing

    /** the first unanswered move's answer: the layout the server stored, or null when it failed */
    private void bubbleAnswered(int gen, String now) {
        if (destroyed || gen != bubbleGen || bubbleMoves.isEmpty()) return;
        bubbleMoves.remove(0);
        if (now != null) bubbleConfirmed = now;
        String shown = bubbleConfirmed;
        for (String[] m : bubbleMoves) shown = PetBubble.moveLayout(shown, m[0], m[1], !m[2].isEmpty());
        if (cacheBubble(shown)) bubble.refreshButtons();
        if (now == null) Toast.makeText(this, Tx.t("B_MOVE_FAIL"), Toast.LENGTH_LONG).show();
    }

    /** the cached `pet` copy's `bubble` becomes `text`; true when it changed */
    private boolean cacheBubble(String text) {
        JSONObject pet = Account.pet(this);
        if (pet.optString("bubble", "").equals(text)) return false;
        try { pet.put("bubble", text); } catch (Exception e) { return false; }
        Account.cache(this).edit().putString("pet", pet.toString()).apply();
        return true;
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
            try { parcelCards(); } catch (RuntimeException ignored) { /* nor a received file */ }
            try { if (moduleOn("note")) notesCards(); } catch (RuntimeException ignored) { /* nor a note */ }
            try { if (moduleOn("note")) calCards(); } catch (RuntimeException ignored) { /* nor an event */ }
            try { alarmCards(); } catch (RuntimeException ignored) { /* nor an alarm */ }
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
            if (CalRemind.delivered(this, e.start, e.title)) { agShown[agShownN] = e.key(); agShownN = (agShownN + 1) % AG_SHOWN; continue; }   // 달력's reminder said it already
            CalRemind.agendaShown(this, e.start, e.title);   // ... and the other way round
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
       The bag (Kim 2026-12-10: "when i let aimon bag a file, then on pc i summon the aimon still wearing the bag, then the aimon
       put the bag down then file transfer succeeds"): `presence.bag` counts the files in it and parcelSync makes her wear it
       while there are any, on whichever device shows her, so a 소환 takes it along by itself.
       Sending: ParcelActivity hands the files over (PARCEL, `to` = bag); one after another each is described, announced
       (`parcelSend`), streamed to the VM (Parcels.upload) and made takeable (`parcelReady`). She puts the bag on and stays. A
       file of Handoff names its device instead and, the last one, carries her there as before (`moved` is applied like a send's).
       Receiving: a change of the `parcels` document (the long poll), the service start, her arrival with the bag (once she was
       seen wearing it) and a retry after a failure ask `parcelInbox`; each file is downloaded into Download/Aimon
       (Parcels.save), its id kept (a restart never saves it twice), `parcelGot` told and, taken, the VM's bytes dropped. The
       last one empties the bag: she takes it off, then a card beside her (kind 3), or a notification when she is not shown
       here, says what came. Transfers run on their own two threads, the calls and the cards on `main`. */

    private static final long PC_PHASE_MS = 6000, PC_FETCH_AFTER_MS = 2300, PC_CARD_MS = 15000;
    private static final long[] PC_RETRY = {5000, 15000, 30000, 60000, 3 * 60000};   // after the 1st, 2nd, ... failure in a row
    static volatile boolean unbagged;             // ParcelActivity emptied the bag: a send still running ends without a word
    private HandlerThread parcelUp, parcelDown;   // sending and receiving files, apart from the presence calls
    private Handler parcelSender, parcelReceiver;
    private int pcBatches;                         // sends queued or running (main)
    private int pcPhase;                           // the core's phase this service set: 0 none, 1 bag on, 2 bag off (main)
    private long pcPhaseAt;
    private String pcArrival = "";                 // the file sent to this phone alone that her arrival here brings (main)
    private boolean pcWear;                        // she wears the bag on this screen ... (main)
    private long pcWearAt;                         // ... since
    private long pcCardAt;                         // when files from the bag were saved: their card waits for it to come off (main)
    private int pcFails;                           // readings of the inbox that failed in a row (main)
    private volatile boolean pcFetchOk;            // her bag's files may be fetched: she is here, wearing it
    /** files going up or coming down now (the self-update waits) */
    static final java.util.concurrent.atomic.AtomicInteger MOVING = new java.util.concurrent.atomic.AtomicInteger();
    private static volatile boolean pcFresh;       // this process asked for its first inbox, or bagged a file (a service restart is no crash)
    private boolean pcLoaded;                      // the receiving thread's: `pcGot` is read
    private final java.util.HashSet<String> pcGone = new java.util.HashSet<>();   // the receiving thread's: the VM said it has not these, once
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
            parcelCards();   // the card of what was in it
        }
    }

    /** how many files her bag holds, by the last presence read */
    static int bagged(Context c) {
        try { return new JSONObject(Account.cache(c).getString("doc", "{}")).optInt("bag"); } catch (Exception e) { return 0; }
    }

    private boolean bagWanted() { return pcBatches > 0 || (doc != null && doc.optInt("bag") > 0); }

    /** The bag she shows is the bag she carries: put on and taken off here alone, and only as files go in and the last one is
     *  out (never on a failure). Every second, and after every presence answer and send (main). */
    private void parcelSync() {
        if (destroyed || brain == null) return;
        long now = SystemClock.elapsedRealtime();
        boolean want = bagWanted();
        if (!present || !attached) {
            pcWear = false;
        } else if (want && !pcWear) {   // filled while she is here
            pcWear = true;
            pcWearAt = now;
            parcelPhase(1);
        } else if (want) {
            if (brain.parcelState() == 0) brain.parcel(3);   // she was off screen just then
        } else if (pcWear && now - pcWearAt >= PC_FETCH_AFTER_MS) {
            pcWear = false;
            parcelPhase(2);
        }
        boolean fetch = pcWear && screenOn && now - pcWearAt >= PC_FETCH_AFTER_MS && doc != null && me.equals(doc.optString("owner"));
        boolean was = pcFetchOk;
        pcFetchOk = fetch;
        if (fetch && !was) parcelInbox();
    }

    /** files from ParcelActivity (ClipData with the read grant) into her bag (`to` = bag), or from Handoff for the device `to` */
    private void parcelSend(Intent intent) {
        final String to = intent.getStringExtra("to");
        ClipData clip = intent.getClipData();
        final java.util.ArrayList<Uri> uris = new java.util.ArrayList<>();
        for (int i = 0; clip != null && i < clip.getItemCount() && uris.size() < Parcels.MAX_FILES; i++) {
            Uri u = clip.getItemAt(i).getUri();
            if (Parcels.readable(u) || (intent.getBooleanExtra("own", false) && Handoff.ownFile(this, u))) uris.add(u);   // own: a long clipboard text of Handoff
        }
        if (to == null || to.isEmpty() || to.length() > 80 || uris.isEmpty()) return;
        unbagged = false;
        if (to.equals("bag")) pcFresh = true;
        pcBatches++;
        parcelSync();   // she puts the bag on
        parcelSender.post(() -> {
            MOVING.incrementAndGet();
            try { parcelSendBatch(to, uris); } finally { MOVING.decrementAndGet(); }
        });
    }

    /** the sending thread: every file in turn; ends by telling main how it went */
    private void parcelSendBatch(String to, java.util.List<Uri> uris) {
        String failure = null, delivery = "";
        final boolean bag = to.equals("bag");
        int sent = 0;
        try {
            Account.Id id = Account.ensure(this);
            java.util.List<Parcels.Item> items = Parcels.describe(this, uris);   // refuses a file over 50 MB before any call
            for (int i = 0; i < items.size() && !destroyed && !(bag && unbagged); i++) {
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
                // the file is on the VM: until the server knows, it would be dropped in an hour, so retry up to then (unless signed out or refused)
                final long readyUntil = SystemClock.elapsedRealtime() + 60 * 60_000L;
                for (long wait = 3000; ; wait = Math.min(wait * 2, 60000)) {
                    try {
                        delivery = parcelReady(id, pid, !bag && i == items.size() - 1);
                        break;
                    } catch (Exception e) {
                        String msg = String.valueOf(e.getMessage());
                        boolean noAuth = msg.startsWith("auth:") || msg.startsWith("login:") || !Account.signedIn(this);
                        if (!bag || destroyed || unbagged || Parcels.refused(e) || noAuth || SystemClock.elapsedRealtime() >= readyUntil) throw e;
                        for (long slept = 0; slept < wait && !destroyed && !unbagged; slept += 500) Thread.sleep(500);
                    }
                }
                sent++;
            }
        } catch (Exception e) {
            failure = bag && unbagged ? null : Parcels.reason(e);
        }
        final String fail = failure, how = delivery;
        final int n = sent;
        main.post(() -> {
            if (destroyed) return;
            pcBatches = Math.max(0, pcBatches - 1);
            if (fail != null) Toast.makeText(this, fail, Toast.LENGTH_LONG).show();
            else if (bag) { if (!unbagged && n > 0) Toast.makeText(this, Tx.t("P_BAGGED"), Toast.LENGTH_LONG).show(); }
            else if ("offline".equals(how)) Toast.makeText(this, Tx.t("P_WAITS"), Toast.LENGTH_LONG).show();
            else if (!"moved".equals(how)) Toast.makeText(this, n == 1 ? Tx.t("P_SENT") : Tx.t("P_SENT_N", n), Toast.LENGTH_SHORT).show();
            parcelSync();   // the bag stays on while the account says there are files in it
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
        parcelReceiver.post(() -> {
            MOVING.incrementAndGet();
            try { parcelReceive(); } finally { MOVING.decrementAndGet(); }
        });
    }

    /** the receiving thread: inbox, then for each file not done: link, download, drop on the VM, `parcelGot` */
    private void parcelReceive() {
        final java.util.ArrayList<Parcels.Saved> saved = new java.util.ArrayList<>();
        boolean failed = false, bag = false;
        String say = null;
        try {
            Account.Id id = Account.ensure(this);
            JSONArray ask = new JSONArray();
            if (!pcFresh) ask.put(new JSONObject().put("fresh", 1));   // uploads a crash left in the bag go
            JSONObject box = Account.request(this, id, "parcelInbox", ask, 30000);
            pcFresh = true;
            final int dropped = box.optInt("dropped");
            if (dropped > 0) main.post(() -> Toast.makeText(this, Tx.t("P_DROPPED", dropped), Toast.LENGTH_LONG).show());
            if (!pcLoaded) {   // what this phone saved before it last stopped: never again, only its `parcelGot` may be left
                for (String old : prefs(this).getString("pcGot", "").split(",")) {
                    if (!old.isEmpty()) { remember(pcDone, old); remember(pcNoGot, old); }
                }
                pcLoaded = true;
            }
            JSONArray list = box.optJSONArray("list");
            for (int i = 0; list != null && i < list.length() && i < 12 && !destroyed; i++) {
                JSONObject p = list.optJSONObject(i);
                String pid = p == null ? "" : p.optString("id");
                if (pid.isEmpty()) continue;
                boolean fromBag = p.optInt("bag") == 1;
                if (fromBag && !pcFetchOk) continue;   // she is not here wearing it yet: parcelSync asks again
                if (pcDone.contains(pid)) {   // saved already (or refused): only a `parcelGot` that did not get through is left
                    if (pcNoGot.contains(pid)) {
                        if (parcelAck(id, pid) >= 0) pcNoGot.remove(pid); else failed = true;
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
                    saved.add(s);
                    bag |= fromBag;
                    remember(pcDone, pid);
                    String got = pid + "," + prefs(this).getString("pcGot", "");
                    prefs(this).edit().putString("pcGot", got.substring(0, Math.min(got.length(), 32 * 17))).commit();   // before the server hears: a restart never saves it twice
                    int taken = parcelAck(id, pid);
                    if (taken > 0) Parcels.drop(this, url);   // only now: until the server agrees, another device may be sent for it
                    else if (taken < 0) { remember(pcNoGot, pid); failed = true; }
                } catch (Exception e) {
                    if (destroyed) break;
                    boolean gone = e instanceof Parcels.Failure && ((Parcels.Failure) e).gone;
                    if (gone && pcGone.add(pid)) { failed = true; continue; }   // said twice before it is believed
                    if (gone || (Parcels.refused(e) && !fromBag)) {   // asking again would give the same answer
                        remember(pcDone, pid);
                        if (gone && parcelAck(id, pid) < 0) { remember(pcNoGot, pid); failed = true; }   // clears it from the list (and the bag)
                    } else if (Parcels.refused(e)) {   // she was summoned on with her bag, or it was emptied
                        continue;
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
        final boolean retry = failed, bagged = bag;
        final String message = say;
        main.post(() -> {
            pcBusy = false;
            if (destroyed) return;
            if (message != null) Toast.makeText(this, message, Toast.LENGTH_LONG).show();
            pcFails = retry ? pcFails + 1 : 0;
            if (bagged) pcCardAt = SystemClock.elapsedRealtime();
            if (!saved.isEmpty()) parcelArrived(saved);
            if (pcAgain) { pcAgain = false; parcelInbox(); }
            else if (retry) main.postDelayed(pcRetry, PC_RETRY[Math.min(pcFails, PC_RETRY.length) - 1]);
        });
    }

    /** tells the server this phone has the file: 1 taken, 0 the server does not want it from here any more, -1 no answer */
    private int parcelAck(Account.Id id, String pid) {
        try {
            return Account.request(this, id, "parcelGot", new JSONArray().put(pid), 30000).optBoolean("got") ? 1 : 0;
        } catch (Exception e) {
            return Parcels.refused(e) ? 0 : -1;
        }
    }

    /** files were saved (main): the card beside her, or a notification when she is not shown here */
    private void parcelArrived(java.util.List<Parcels.Saved> files) {
        if (files.size() == 1 && handoff != null && handoff.parcelArrived(files.get(0).name, files.get(0).mime, files.get(0).uri)) return;   // a clipboard text or picture from the PC
        Parcels.Arrival a = Parcels.arrival(files);
        if (pcQueue.size() < 6) pcQueue.add(a); else parcelNotify(a);
        parcelCards();
    }

    /** a notification (the arrivals channel, silent) whose tap opens the file */
    private void parcelNotify(Parcels.Arrival a) {
        int slot = pcNoteN++ % 50;
        PendingIntent tap = PendingIntent.getActivity(this, 100 + slot, a.open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification n = new Notification.Builder(this, ARRIVAL_CHANNEL)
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

    /** every 3 s (and when files arrive): one card at a time beside her, after the schedule card;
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
        // the file came in her bag: the bag comes off first (not for ever: another file may be slow)
        if ((pcWear || pcPhase == 2) && SystemClock.elapsedRealtime() - pcCardAt < PC_CARD_MS) return;
        if (pcQueue.isEmpty() || !agCard.isEmpty() || typing || bubble.isOpen() || bubble.noteShown()) return;
        final Parcels.Arrival a = pcQueue.remove(0);
        pcCard = a;
        bubble.showFile(petRect(), workArea(), a.when, a.title, a.openable ? Tx.t("P_OPEN") : "",
                a.openable ? () -> parcelOpen(a) : null);
    }

    /* ------------------------------------------------------------ 메모 (docs/SERVER.md "메모")
       The account's notes (Notes.java; document `notes`, which the long poll hands over whenever it changes) and the card of a
       note whose time has come: only on the device that shows her (as the PC: aimon_notes.c), in the schedule card's place
       (`PetBubble.showFile`: the note's text, 완료, 닫기). The card tells the server it was shown (`seen`), so the PC and the web
       page do not show it again; 완료 ticks the note off. The server's clock (every read carries `now`) decides when a note is
       due. Everything here is the main thread except the calls, which run on `net`. */

    private static final long NT_POLL_MS = 5 * 60000, NT_RETRY_MS = 60000, NT_LATE_MS = 12L * 3600000;
    private static final int NT_SHOWN = 24;
    private java.util.List<Notes.Item> ntItems = new java.util.ArrayList<>();
    private boolean ntLoaded, ntBusy;
    private long ntDue;                  // elapsedRealtime of the next read
    private long ntOffset;               // the server's clock minus this phone's (ms), from the last read
    private String ntCard = "";          // the note whose card is up ("" none)
    private final String[] ntShown = new String[NT_SHOWN];
    private int ntShownN;

    private boolean ntWas(String id) {
        for (String k : ntShown) if (id.equals(k)) return true;
        return false;
    }

    /** a notes answer ({now, items}) from any thread: the items and the clock, on the main thread */
    private void applyNotes(JSONObject v) {
        Notes.remember(this, v);   // the 메모 sheet draws this list at once when it opens
        final java.util.List<Notes.Item> items = Notes.items(v.optJSONArray("items"));
        final long off = v.optLong("now") > 0 ? v.optLong("now") - System.currentTimeMillis() : 0;
        main.post(() -> {
            if (destroyed) return;
            ntItems = items;
            ntLoaded = true;
            if (off != 0) ntOffset = off;
        });
    }

    private void noteSet(final String id, final String what) {
        net.post(() -> {
            try { applyNotes(Notes.set(this, Notes.newRequest(), id, new JSONObject().put(what, 1))); }
            catch (Exception ignored) { /* the document's next change brings the list right */ }
        });
    }

    private void notesCards() {
        boolean holder = attached && present && screenOn && brain != null && brain.visible() && !typing && Account.signedIn(this);
        if (!ntCard.isEmpty()) {   // the card on screen: it is gone once closed, or when the schedule card took its place
            if (bubble.cardKind() != 3) ntCard = "";
            return;
        }
        if (!holder) return;
        long now = SystemClock.elapsedRealtime();
        if (now >= ntDue && !ntBusy) {   // read the notes (and the server's clock) now and every few minutes
            ntBusy = true;
            ntDue = now + NT_RETRY_MS;
            net.post(() -> {
                boolean ok = false;
                try { applyNotes(Notes.view(this)); ok = true; } catch (Exception ignored) { /* tried again in a minute */ }
                final boolean read = ok;
                main.post(() -> { ntBusy = false; if (read) ntDue = SystemClock.elapsedRealtime() + NT_POLL_MS; });
            });
        }
        if (!ntLoaded || !agCard.isEmpty() || pcCard != null || typing || bubble.isOpen() || bubble.noteShown()) return;
        long srvNow = System.currentTimeMillis() + ntOffset;
        for (Notes.Item it : ntItems) {
            if (it.k != 0 || it.due <= 0 || it.due > srvNow || srvNow - it.due > NT_LATE_MS || it.done != 0 || it.seen != 0 || ntWas(it.id)) continue;
            final String id = it.id;
            ntShown[ntShownN] = id;
            ntShownN = (ntShownN + 1) % NT_SHOWN;
            ntCard = id;
            bubble.showFile(petRect(), workArea(), Tx.t("N_TITLE"), it.text, Tx.t("N_DONE"), () -> noteSet(id, "done"));
            noteSet(id, "seen");
            break;
        }
    }

    /* 달력's reminders, her card (CalRemind: the notification is AlarmManager's and works without her; the card is for when she is up, in the
       same place as a to-do that is due: `PetBubble.showFile`, 열기 opens the 달력 tab on that day). One reminder per event: an event
       that 일정 알림 showed already (same start minute and title) gets no card. */
    private String calCard = "";
    private final java.util.Set<String> calCarded = new java.util.HashSet<>();

    private void calCards() {
        if (!calCard.isEmpty()) {   // the card on screen: gone once closed or taken by another card
            if (bubble.cardKind() != 3) calCard = "";
            return;
        }
        boolean holder = attached && present && screenOn && brain != null && brain.visible() && !typing && Account.signedIn(this);
        if (!holder || !agCard.isEmpty() || !ntCard.isEmpty() || pcCard != null || bubble.isOpen() || bubble.noteShown() || !CalRemind.moduleOn(this)) return;
        final CalRemind.Fire f = CalRemind.dueCard(this, System.currentTimeMillis(), calCarded);
        if (f == null) return;
        if (calCarded.size() > 64) calCarded.clear();   // a fire past its start is never due again
        calCarded.add(f.key());
        calCard = f.id;
        bubble.showFile(petRect(), workArea(), Tx.t("CAL_REM_TITLE"), CalRemind.name(f) + "\n" + CalRemind.when(f), Tx.t("AL_OPEN"), () -> NoteActivity.openCalendar(this, f.day));
    }

    /* The notice is posted independently of the pet; the matching card is shown while she is present. */
    private String alarmCard = "", alarmCardText = "";
    private final java.util.Set<String> alarmCarded = new java.util.HashSet<>();

    private void alarmCards() {
        java.util.List<Alarms.Fire> shown = Alarms.shownUpcoming(this);
        java.util.Set<String> keys = new java.util.HashSet<>();
        Alarms.Fire current = null;
        for (Alarms.Fire f : shown) {
            String key = f.item.id + "@" + f.at;
            keys.add(key);
            if (key.equals(alarmCard)) current = f;
        }
        alarmCarded.retainAll(keys);
        if (!alarmCard.isEmpty()) {
            if (bubble.cardKind() != 3) { alarmCard = ""; alarmCardText = ""; }
            else if (current == null) { bubble.hideNote(); alarmCard = ""; alarmCardText = ""; }
            else {
                String text = Alarms.describe(current.item, current.at);
                if (!text.equals(alarmCardText)) {
                    alarmCardText = text;
                    showAlarmCard(current, text);
                }
                return;
            }
        }
        boolean holder = attached && present && screenOn && brain != null && brain.visible() && !typing && Account.signedIn(this);
        if (!holder || !agCard.isEmpty() || !ntCard.isEmpty() || !calCard.isEmpty() || pcCard != null || bubble.isOpen() || bubble.noteShown()) return;
        for (Alarms.Fire f : shown) {
            String key = f.item.id + "@" + f.at;
            if (!alarmCarded.add(key)) continue;
            alarmCard = key;
            alarmCardText = Alarms.describe(f.item, f.at);
            showAlarmCard(f, alarmCardText);
            break;
        }
    }

    /** the upcoming-alarm card: 지금 끄기 (the notice's own skip, off the main thread; the card then says what happened) and a tap on the card opens the alarm page */
    private void showAlarmCard(Alarms.Fire f, String text) {
        final String id = f.item.id;
        final long at = f.at;
        final String device = Account.device(this);
        final Runnable openClock = () -> startActivity(new Intent(this, ClockActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        bubble.showFile(petRect(), workArea(), Tx.t("AL_UPCOMING"), text, f.item.skip == 0 ? Tx.t("AL_SKIP") : Tx.t("AL_OPEN"),
                f.item.skip == 0 ? () -> new Thread(() -> {
                    final Alarms.SkipResult r;
                    try { r = Alarms.skipNotice(this, id, at, device); } catch (RuntimeException e) { return; }
                    main.post(() -> {
                        if (destroyed) return;
                        alarmCard = ""; alarmCardText = "";   // the notice is gone: this card is the answer, nobody takes it down
                        boolean say = !r.text.isEmpty();
                        bubble.showFile(petRect(), workArea(), say ? r.title : Tx.t("AL_UPCOMING"), say ? r.text : r.title,
                                r.ok ? Tx.t("AL_UNDO") : "",
                                r.ok ? () -> new Thread(() -> Alarms.unskip(this, id, at, r.once, device), "aimon-alarm-unskip").start() : null,
                                openClock);
                    });
                }, "aimon-alarm-skip").start() : openClock,
                openClock);
    }

    private Rect petRect() { return new Rect(lp.x, lp.y, lp.x + brain.width(), lp.y + brain.height()); }

    private final PetBubble.Host bubbleHost = new PetBubble.Host() {
        @Override public String weatherLine() { return agWeatherLine; }

        /** 말풍선 구성: the account's `bubble` (the web page sets it, a drag of a button moves one; putPet sends back the copy it read) */
        @Override public String layout() { return Account.pet(TailmonService.this).optString("bubble", ""); }

        @Override public void moveButton(String moved, String id, String ref, boolean after) { bubbleMove(moved, id, ref, after); }

        @Override public boolean roaming() { return TailmonService.this.roaming(); }

        @Override public boolean playing() { return TailmonService.this.playing(); }

        @Override public int size() { return TailmonService.shownSize(TailmonService.this); }
        @Override public int sizeMax() { return TailmonService.sizeMax(TailmonService.this); }

        /** the account's `pet` sound (0, off by default), accent (0-5) and tsize (0-2): the same three on every PC and phone */
        @Override public int setting(String key) {
            JSONObject p = Account.pet(TailmonService.this);
            return "theme".equals(key) ? Aware.themeIndex(p.optString("theme", "default")) : p.optInt(key, 0);   // 말풍선 테마: its index (Aware.THEME_IDS)
        }

        @Override public void togglePlay() {   // 놀이 chip (the PC's quick setting)
            boolean on = !playing();
            putPet("play", on ? 1 : 0);
            brain.flags(roamNow(), on);
            startLoop();
            publishMenu(true);
        }

        @Override public void setSize(int step) { TailmonService.setSize(TailmonService.this, step); }

        @Override public void used(int slot, String link) {   // a use: the count of the slots document's meta goes up, on every device
            if (!link.isEmpty()) { Links.used(TailmonService.this, link); return; }   // a row of the account's list (by its id: the rows may have been redrawn)
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                String key = Integer.toString(slot);
                if (slots.optString(key, "").isEmpty()) return;
                JSONArray m = meta.optJSONArray(key);
                meta.put(key, new JSONArray().put(m == null ? 0 : m.optInt(0)).put(Math.min(9999, (m == null ? 0 : m.optInt(1)) + 1)));
            });
        }

        @Override public void pin(int slot, String link, boolean on) {
            if (!link.isEmpty()) { Links.pin(TailmonService.this, link, on); return; }
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                String key = Integer.toString(slot);
                if (slots.optString(key, "").isEmpty()) return;
                JSONArray m = meta.optJSONArray(key);
                int uses = m == null ? 0 : m.optInt(1);
                if (on || uses > 0) meta.put(key, new JSONArray().put(on ? 1 : 0).put(uses)); else meta.remove(key);
            });
        }

        @Override public void remove(int slot, String link) {
            if (!link.isEmpty()) { Links.trash(TailmonService.this, link, null); return; }   // to the trash, 30 days
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                slots.remove(Integer.toString(slot));
                meta.remove(Integer.toString(slot));
            });
        }

        @Override public void restore(int slot, String raw, boolean pin, int uses) {   // 실행 취소
            if (slot > ShortcutsActivity.SLOTS) { Links.restore(TailmonService.this, raw); return; }   // raw is the link id
            Account.editSlots(TailmonService.this, (slots, meta) -> {
                String key = Integer.toString(slot);
                if (!slots.optString(key, "").isEmpty()) return;   // the slot was taken meanwhile: not overwritten
                slots.put(key, raw);
                if (pin || uses > 0) meta.put(key, new JSONArray().put(pin ? 1 : 0).put(uses));
            });
        }

        @Override public void move(int slot, String raw, int target, String targetRaw, boolean after) {   // a row dragged in the bubble
            if (slot > ShortcutsActivity.SLOTS || target > ShortcutsActivity.SLOTS) {   // the account's list: one move on the server (Links.move)
                if (slot > ShortcutsActivity.SLOTS && target > ShortcutsActivity.SLOTS)   // raw and targetRaw are the link ids
                    Links.move(TailmonService.this, raw, targetRaw, after, null);
                return;
            }
            Account.editSlots(TailmonService.this, (slots, meta) -> ShortcutsActivity.move(slots, meta, slot, raw, target, targetRaw, after));
        }

        @Override public void edit(int slot) {   // the web editor opens that shortcut (`&e=<position>`)
            openApp("", "shortcuts", ShortcutsActivity.rank(TailmonService.this, slot));
        }

        @Override public boolean recordOn() { return Account.modules(TailmonService.this).optInt("record", 1) != 0; }

        @Override public boolean noteOn() { return moduleOn("note"); }

        @Override public boolean shortcutsOn() { return moduleOn("shortcuts"); }

        @Override public boolean alarmOn() { return Alarms.moduleOn(TailmonService.this); }

        @Override public boolean recording() { return ScreenRecorder.recording(); }

        @Override public void open(int slot, String link, Uri url) {
            Links.Item it = link.isEmpty() ? null : Links.find(TailmonService.this, link);
            if (it != null) Links.open(TailmonService.this, it); else ShortcutsActivity.open(TailmonService.this, slot, url);
        }

        @Override public void shown(boolean open) {
            brain.bubble(open);
            if (open) startLoop();
        }

        @Override public void action(int kind) {
            switch (kind) {
                case PetBubble.EDIT:
                    openApp("", "shortcuts");   // the editor is on the web page: 모듈 -> 바로가기
                    break;
                case PetBubble.ROAM: {
                    boolean on = !roaming();
                    prefs(TailmonService.this).edit().putBoolean("roam", on).apply();
                    putPet("roam", on ? 1 : 0);
                    brain.flags(on && !touchBusy(), playing());
                    startLoop();
                    publishMenu(true);
                    Toast.makeText(TailmonService.this, on ? Tx.t("TOAST_ROAM") : Tx.t("TOAST_STAY"), Toast.LENGTH_SHORT).show();
                    break;
                }
                case PetBubble.FEED:   // 밥 주기: one meal from the stock (server feed, docs/SPECIES.md 4.3); the answer says what happened
                    feed();
                    break;
                case PetBubble.PAGE:     // 이 페이지 추가: the copied address (a transparent activity reads the clipboard in front), AddPageActivity
                    AddPageActivity.start(TailmonService.this);
                    break;
                case PetBubble.PARCEL:   // 파일 보내기: the system picker (an activity, as a service gets no result), then ParcelActivity sends; its card may offer 클립보드 보내기 too
                    ParcelActivity.pick(TailmonService.this);
                    break;
                case PetBubble.NOTE:     // 메모: the small input (an activity: a service cannot show a keyboard)
                    NoteActivity.open(TailmonService.this);
                    break;
                case PetBubble.ALARM:    // 알람: the phone's own sheet (ClockActivity; its 웹 link opens the web page's alarm page)
                    ClockActivity.open(TailmonService.this);
                    break;
                case PetBubble.DISMISS:  // 소환 해제: she leaves every screen; the summon icon brings her back
                    dismissHere();
                    break;
                case PetBubble.WEB:
                    openApp("");
                    break;
                case PetBubble.RECORD:   // 화면 녹화 / 녹화 중지 (the PC's record hotkey and bubble item)
                    if (ScreenRecorder.recording()) ScreenRecorder.stop(TailmonService.this);
                    else ScreenRecorder.toggle(TailmonService.this, Account.modules(TailmonService.this), true);   // 캡처, 화면 녹화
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

    /* The foreground service's notification (Kim 2026-12-05: "get rid of aimon on this phone notification if possible
       and needed. we always have widget appearing on screen"). The app cannot hide it: Android raises a foreground
       service's channel at IMPORTANCE_MIN or NONE to LOW (NotificationManagerService, every version since 8.1), and
       without the foreground service Android posts its own "아이몬 is displaying over other apps" instead and may stop
       her while the screen is off (폰 찾기, 폰 배터리, the PC's 소환 wait on her). The user can: a channel switched off
       stays off, and she runs on. So the line says that and a tap opens the channel's switch; where she is and her EXP
       are the widgets' (until 2026-12-05 they were the line, posted again on every change). A problem (the overlay
       permission, the sign-in, an error) replaces the line, and its tap opens the app. No buttons since 2026-12-03. */
    private volatile String noteShown = "";   // the line last posted: refreshNotification posts only a changed one

    private String noteText() {
        String p = problem;   // volatile: read once
        return p.isEmpty() ? Tx.t("N_HIDE") : p;
    }

    private Notification notification() {
        String text = noteText();
        noteShown = text;
        Intent tap = text.equals(Tx.t("N_HIDE"))
                ? new Intent(Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, getPackageName())
                        .putExtra(Settings.EXTRA_CHANNEL_ID, CHANNEL).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                : new Intent(this, MainActivity.class);
        int imm = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
        // not ongoing: Android 13+ lets the user swipe it away; not posted again, it stays away until a problem or a restart
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle(Tx.t("AIMON"))
                .setContentText(text)
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .setContentIntent(PendingIntent.getActivity(this, 0, tap, imm));
        if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_DEFERRED);
        return b.build();
    }

    private void refreshNotification() {
        if (!noteText().equals(noteShown)) getSystemService(NotificationManager.class).notify(NOTE_ID, notification());
        publishMenu(false);
        refreshWidget();
    }

    /* ------------------------------------------------------------ the web page: this phone's menu and its commands */

    private static final int M_OFF = 1, M_ROAM = 2, M_SUMMON = 3, M_SEND = 4, M_UPDATE = 5;

    /** a module of the account (the modules document) is on; one not named there is on (notes, shortcuts, alarm default 1) */
    private boolean moduleOn(String key) { return Account.modules(this).optInt(key, 1) != 0; }

    private void publishMenu(boolean force) {
        // with the screen off only a new battery value goes out (폰 배터리: the PC wants it while the phone is dark too)
        if (destroyed || !Account.signedIn(this) || me.isEmpty() || (!screenOn && !(handoff != null && handoff.takePending()))) return;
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
            JSONObject menu = new JSONObject().put("kind", "android").put("items", items);
            JSONObject bat = handoff == null ? null : handoff.battery();   // 폰 배터리: {p, c}, only while the module is on
            if (bat != null) menu.put("bat", bat);
            if (Alarms.moduleOn(this)) menu.put("alarmSeq", Alarms.scheduledSeq(this));   // 알람: the view's seq AlarmManager is set for ("폰에 예약됨")
            json = menu.toString();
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

    /** where she roams: the work area without the bottom bars' strip (bottom nav, chat input, FAB), unless the
     *  screen is too short for that (then the whole work area) */
    private void refreshArea() { brain.area(petArea(), screenBounds()); }

    private Rect petArea() {
        return RoamPolicy.petArea(workArea(), Math.round(RoamPolicy.BOTTOM_KEEP_DP * density), Math.round(CAT_DP * density));
    }

    private int dimen(String name) {
        int id = getResources().getIdentifier(name, "dimen", "android");
        return id > 0 ? getResources().getDimensionPixelSize(id) : 0;
    }

}
