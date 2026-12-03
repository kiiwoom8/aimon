package com.kiiwoom8.aimon;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.content.pm.ServiceInfo;
import android.graphics.Canvas;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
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
   (m-android-<id>) for the web page and runs the commands the page sends (c-android-<id>). */
public class TailmonService extends Service {
    static final String ON = "com.kiiwoom8.aimon.TAILMON_ON", SEND = "com.kiiwoom8.aimon.TAILMON_SEND",
            CALL = "com.kiiwoom8.aimon.TAILMON_CALL", OFF = "com.kiiwoom8.aimon.TAILMON_OFF", START = "com.kiiwoom8.aimon.TAILMON_START",
            SUMMON = "com.kiiwoom8.aimon.TAILMON_SUMMON";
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
    private boolean destroyed;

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
    private long docNow;                  // server time of the last applied doc: an older answer arriving late is dropped
    private static final long DARK_POLL_MS = 10 * 60000L, FRESH_MS = 35000, AHEAD_MS = 10000;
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
        instance = this;
        me = Account.device(this);
        density = getResources().getDisplayMetrics().density;
        // Android needs a notification while the pet runs. Since 2026-12-03 (Kim: "remove notification (containing pc 로
        // 보내기 and 종료), as widget will replace that") it has no buttons and sits in a minimized, silent channel with no
        // status-bar icon; the widget and the bubble do 소환 and 종료. A channel's importance cannot be lowered once
        // made, so the old "tailmon" channel is deleted and "pet" replaces it; the user may switch "pet" off entirely.
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.deleteNotificationChannel("tailmon");
        NotificationChannel ch = new NotificationChannel(CHANNEL, "아이몬 실행 중", NotificationManager.IMPORTANCE_MIN);
        ch.setDescription("아이몬이 켜져 있는 동안 Android가 요구하는 알림이에요. 꺼도 아이몬은 그대로 움직여요.");
        ch.setShowBadge(false);
        ch.setSound(null, null);
        ch.enableVibration(false);
        nm.createNotificationChannel(ch);
        if (Build.VERSION.SDK_INT >= 34) startForeground(NOTE_ID, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(NOTE_ID, notification());

        netThread = new HandlerThread("tailmon-net");
        netThread.start();
        net = new Handler(netThread.getLooper());
        wm = getSystemService(WindowManager.class);
        Rect s = screenBounds(), w = workArea();
        petSize = size(this);
        brain = new TailmonBrain(this, catPx(petSize), w, s, homeX(), homeY());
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
        getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network);
        screenOn = getSystemService(PowerManager.class).isInteractive();
        main.post(count);
        main.postDelayed(updateCheck, 60000);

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
            problem = "아이몬 설정에서 '다른 앱 위에 표시'를 허용해 주세요";
            refreshNotification();
            return START_STICKY;
        }
        if (!Account.signedIn(this)) {   // Google only: no pet before the sign-in
            problem = "아이몬 앱에서 Google 계정으로 로그인하세요";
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
        else get();
        online();
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        instance = null;
        destroyed = true;
        polling = false;
        main.removeCallbacksAndMessages(null);
        try { unregisterReceiver(screen); } catch (Exception ignored) {}
        try { getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network); } catch (Exception ignored) {}
        stopLoop();
        ScreenRecorder.setPetPainter(null);
        keyboard.stop();
        bubble.dismiss(false);
        widget.dismiss();
        if (attached) { try { wm.removeView(view); } catch (Exception ignored) {} attached = false; }
        if (poller != null) poller.interrupt();
        netThread.quitSafely();
        brain.close();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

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
                if (present && parkedHere && signedIn) {
                    // she stayed on the dark screen: she carries on where she is at once, and the `wake` below takes
                    // the lease back (an answer that another device has her sends her out: apply)
                    pendingUntil = now + AHEAD_MS;
                    brain.resumeHere();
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
        me = Account.device(this);
        doc = null;
        docNow = 0;
        freeElsewhere = false;
        hiddenLeaseSeq = -1;
        validUntil = 0;
        present = false;
        releaseDue = false;
        menuSent = "";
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
                    apply(v, sent);
                });
            } catch (Exception e) {
                main.post(() -> {
                    if (destroyed || !requestedBy.equals(Account.device(this))) return;
                    problem = Account.message(e);
                    if ("summon".equals(fn)) failSummon(summonReason(e));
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
        if (!present) beginSummon();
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
            if (android.os.SystemClock.elapsedRealtime() - summonAt >= SUMMON_MS) { failSummon("소환하지 못했어요"); return; }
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
        if (text.startsWith("offline:")) return "기기가 꺼져 있어요";
        if (text.startsWith("login:") || text.startsWith("auth:") || text.startsWith("not_found:")) return "로그인이 필요해요";
        return "연결하지 못했어요";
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
            publishMenu(false);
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

    /** the active form (docs/SPECIES.md 8): whoami's `aimon`, then the pack on demand; an egg hatches and a baby
     *  evolves as exp grows, so it is re-read on a slow beat too */
    private final Runnable formCheck = new Runnable() {
        @Override
        public void run() {
            if (!destroyed && screenOn && Account.signedIn(TailmonService.this)) refreshForm();
            if (!destroyed) main.postDelayed(this, 5 * 60000L);
        }
    };

    /** reads whoami's `aimon` on the net thread, then fetches its pack and swaps the pet in place on the main thread */
    private void refreshForm() {
        final String requestedBy = Account.device(this);
        formChecked = android.os.SystemClock.elapsedRealtime();
        net.post(() -> {
            try {
                Account.Id id = Account.ensure(TailmonService.this);
                if (!requestedBy.isEmpty() && !id.device.equals(requestedBy)) return;
                JSONObject v = Account.request(TailmonService.this, id, "whoami", new JSONArray(), 30000);
                JSONObject a = v.optJSONObject("aimon");
                final String form = a == null ? "nyamo" : a.optString("form", "nyamo");
                final String line = a == null ? "" : a.optString("line", "");
                final int stage = a == null ? 2 : a.optInt("stage", 2);
                final String pet = a == null ? "" : a.optString("id", "");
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

    private void notePet(String pet, int stage) {
        if (!pet.equals(activePet)) evolveNext = false;   // another pet: a switch, not growth
        else if (!pet.isEmpty() && activeStage >= 0 && stage > activeStage) evolveNext = true;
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
                main.post(() -> {
                    if (destroyed || gen != pollGen || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    if (slots != null) Account.storeSlots(this, id, slots);
                    if (pet != null && Account.storePet(this, id, pet)) applyPet();
                    if (modules != null) Account.storeModules(this, id, modules);
                    if (presence != null) { problem = ""; apply(presence, sent); }
                    if (cmd != null && cmd.optJSONObject("value") != null) command(cmd.optJSONObject("value").optInt("item"));
                    if (aimonsChanged) refreshForm();   // a purchase, a switch, a hatch or an admin form
                });
                backoff = 2000;
            } catch (Exception e) {
                try { Thread.sleep(backoff); } catch (InterruptedException done) { break; }
                backoff = Math.min(backoff * 2, 60000);
            }
        }
    }

    /* ------------------------------------------------------------ who holds her */

    /** a presence document from the server; sent: elapsedRealtime when its request went out (0: cached, never valid) */
    private void apply(JSONObject d, long sent) {
        // An answer the server wrote before the last applied one (a long poll and a call crossing) is old news. By
        // the server's clock: comparing leases dropped every park (its lease is now, earlier than the renew's), so a
        // PC that parked her stayed live here and the screen-on `wake` never came.
        long dnow = d.optLong("now", 0);
        if (dnow > 0 && dnow < docNow) return;
        if (dnow > 0) docNow = dnow;
        else if (doc != null && d.optLong("seq") < doc.optLong("seq")) return;   // a cached doc (no `now`)
        if (sent > 0) answered = true;
        JSONObject stored = new JSONObject();
        try { stored = new JSONObject(d.toString()); stored.remove("now"); } catch (Exception ignored) {}
        doc = stored;
        Account.cache(this).edit().putString("doc", stored.toString()).apply();
        boolean mine = !me.isEmpty() && me.equals(d.optString("owner"));
        boolean free = d.optString("owner").isEmpty() || d.optBoolean("parked") || d.optLong("lease") <= d.optLong("now");
        freeElsewhere = !mine && free;
        releaseDue = !mine && me.equals(d.optString("from")) && !d.optBoolean("released");
        // An egg hatches after 30 lit minutes and a baby evolves at level 5 as exp grows (docs/SPECIES.md 3, 4.1):
        // re-read the form when the exp the server reports moves, not on every presence update.
        if (d.has("exp")) {
            if (lastExp >= 0 && d.optLong("exp") != lastExp && android.os.SystemClock.elapsedRealtime() - formChecked >= 60000)
                refreshForm();
            lastExp = d.optLong("exp");
        }
        if (mine) {
            long left = d.optLong("lease") - d.optLong("now") - MARGIN_MS;
            if (sent > 0 && left > 0) validUntil = sent + left;
            boolean valid = android.os.SystemClock.elapsedRealtime() < validUntil;
            if (valid && screenOn && !d.optBoolean("parked")) { parkedHere = false; pendingUntil = 0; }   // confirmed here
            if (d.optBoolean("clear") && valid && !present && screenOn && Account.signedIn(this)) {
                arrive(d.opt("state"), d.optLong("seq") == hiddenLeaseSeq);
                hiddenLeaseSeq = -1;
            }
        } else {
            // shown ahead of this phone's claim: a doc that still says she is free is older than the claim
            boolean pending = android.os.SystemClock.elapsedRealtime() < pendingUntil && free;
            validUntil = 0;
            hiddenLeaseSeq = -1;
            if (present && !pending) leave();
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
        bubble.dismiss(true);
        brain.leave();
        // hidden for the keyboard, she has nothing to show: gone at once, so the next device gets her now
        if (attached && screenOn && brain.live() && !brain.typingGone()) startLoop(); else hide();
        refreshWidget();
    }

    private void hide() {
        parkedHere = false;
        pendingUntil = 0;
        brain.vanish();
        bubble.dismiss(false);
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
        // the home-screen widget (HomeWidget): 여기 있어요 while she is here, else 이 폰으로 소환
        try {
            String f = brain.form();
            HomeWidget.refresh(this, present, HomeWidget.wants(f) ? brain.still() : null, f);
        } catch (Exception ignored) { /* no widget host: nothing to update */ }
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
    }

    /* ------------------------------------------------------------ drawing: up to 60 fps while shown and the screen is on */

    private final Choreographer.FrameCallback frame = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long nanos) {
            if (!looping) return;
            if (lastFrame == 0 || nanos - lastFrame >= 16_000_000L) {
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
        if (brain.takeResized()) formChanged();   // a shrink's end: her window takes the smaller size
        if (!brain.visible()) {   // teleport complete
            if (!present) hide();
            return;
        }
        if (lp.x != brain.x() || lp.y != brain.y()) {
            if (bubble.isOpen()) bubble.follow(brain.x() - lp.x, brain.y() - lp.y);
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
        typing = on;
        if (on) bubble.dismiss(false);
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
        Choreographer.getInstance().postFrameCallback(frame);
    }

    private void stopLoop() {
        looping = false;
        Choreographer.getInstance().removeFrameCallback(frame);
    }

    private final class CatView extends View {
        private boolean singleTouch;
        CatView(Context c) { super(c); setContentDescription("Tailmon 바로가기"); setClickable(true); }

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
     *  size change into the device's setting, rather than whole"): prefs "size", set on 아이몬 웹 → 설정 → 이 폰
     *  (MainActivity.Bridge.setSize). A phone that followed the account's size before keeps the one it had. */
    private static final int[] SIZE_PCT = {60, 80, 100, 125, 150};
    private int petSize = 3;

    static int size(Context c) {
        SharedPreferences p = prefs(c);
        if (!p.contains("size")) {
            int s = Math.max(1, Math.min(5, Account.pet(c).optInt("size", 3)));
            p.edit().putInt("size", s).apply();
            return s;
        }
        return Math.max(1, Math.min(5, p.getInt("size", 3)));
    }

    /** 설정 → 이 폰 → 아이몬 크기: this phone only; she grows or shrinks on screen with the effect */
    static void setSize(Context c, int s) {
        prefs(c).edit().putInt("size", Math.max(1, Math.min(5, s))).apply();
        TailmonService t = instance;
        if (t != null) t.main.post(t::applySize);
    }

    private void applySize() {
        if (destroyed) return;
        int s = size(this);
        if (s == petSize) return;
        petSize = s;
        // the same pack drawn larger or smaller, feet kept in place; on screen with the effect
        boolean shown = attached && screenOn && present && brain.visible() && !brain.typingGone();
        if (brain.resize(this, catPx(s), shown)) formChanged();
        startLoop();
    }

    /** her window height for a partner's canvas at size s */
    private int catPx(int s) { return Math.round(CAT_DP * density * SIZE_PCT[s - 1] / 100f); }

    /** the account's pet switches changed (another device, the web page, or the boot read): follow them */
    private void applyPet() {
        if (destroyed) return;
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

    private final PetBubble.Host bubbleHost = new PetBubble.Host() {
        @Override public boolean roaming() { return TailmonService.this.roaming(); }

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
                    Toast.makeText(TailmonService.this, on ? "자유롭게 돌아다녀요" : "이 자리에 있어요", Toast.LENGTH_SHORT).show();
                    break;
                }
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
                case PetBubble.ACCOUNT:
                    openApp("settings");
                    break;
            }
        }
    };

    /** the app (the web page) at a tab: "" 내 아이몬, "settings" 설정 (the bubble's 아이몬 계정), ... */
    private void openApp(String page) { openApp(page, ""); }

    private void openApp(String page, String section) {
        startActivity(new Intent(this, MainActivity.class).putExtra("page", page).putExtra("section", section)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
    }

    /* ------------------------------------------------------------ notification */

    private Notification notification() {
        boolean mine = doc != null && me.equals(doc.optString("owner"));   // the line says where she is
        String text;
        if (!problem.isEmpty()) text = problem;
        else if (doc == null || doc.isNull("owner") || doc.optString("owner").isEmpty()) text = "아직 어느 기기에도 없어요";
        else if (mine) text = "이 폰에 있어요";
        else if ("pc".equals(doc.optString("kind"))) text = "PC " + doc.optString("name") + "에 있어요";
        else text = doc.optString("name") + "에 있어요";
        if (problem.isEmpty() && doc != null && doc.has("exp")) text += " · EXP " + doc.optLong("exp");
        int imm = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), imm);
        // no buttons (PC로 보내기 / 폰으로 소환 / 끄기 until 2026-12-03): the widget and the bubble do that; a tap opens the app
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle("아이몬")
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
                    .put(new JSONObject().put("id", M_SUMMON).put("t", "이 폰으로 소환").put("d", mine && present))
                    .put(new JSONObject().put("id", M_SEND).put("t", "PC로 보내기").put("d", !canSend()))
                    .put(new JSONObject().put("id", M_ROAM).put("t", roaming() ? "이동 멈춤" : "자유 이동"))
                    .put(new JSONObject().put("s", 1))
                    .put(new JSONObject().put("id", M_UPDATE).put("t", "업데이트 확인"))
                    .put(new JSONObject().put("id", M_OFF).put("t", "펫 끄기 (앱에서 다시 켜요)").put("x", true));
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
