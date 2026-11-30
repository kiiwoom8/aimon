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


/* Runs the shared pet core on the main thread. Network workers use the account selected in Aimon. */
public class TailmonService extends Service {
    static final String ON = "com.kiiwoom8.aimon.TAILMON_ON", SEND = "com.kiiwoom8.aimon.TAILMON_SEND",
            CALL = "com.kiiwoom8.aimon.TAILMON_CALL", OFF = "com.kiiwoom8.aimon.TAILMON_OFF", START = "com.kiiwoom8.aimon.TAILMON_START";
    private static final String CHANNEL = "tailmon";
    private static final int NOTE_ID = 7301;
    private static final long RENEW_MS = 60000, CHECK_MS = 5 * 60000, FRAME_MS = 33;
    private static final float CAT_DP = 150;   // 96 until 2026-11-30 ("too small")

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
    private WindowManager.LayoutParams lp;
    private boolean attached, present;    // present: she should be here (this phone owns her)
    private boolean looping;
    private long lastFrame;
    private long shownMs, shownAt;        // exp: ms she was on the lit screen since the last report
    private float density;

    /* ------------------------------------------------------------ settings and entry points */

    static SharedPreferences prefs(Context c) { return c.getSharedPreferences("tailmon", Context.MODE_PRIVATE); }

    static boolean enabled(Context c) { return prefs(c).getBoolean("on", false); }

    static void start(Context c, String action) {
        ContextCompat.startForegroundService(c, new Intent(c, TailmonService.class).setAction(action));
    }

    static void turnOn(Context c) {
        prefs(c).edit().putBoolean("on", true).apply();
        start(c, ON);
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
        NotificationManager nm = getSystemService(NotificationManager.class);
        NotificationChannel ch = new NotificationChannel(CHANNEL, "Tailmon", NotificationManager.IMPORTANCE_LOW);
        ch.setDescription("Tailmon이 이 폰에 있는 동안 켜져 있어요");
        ch.setShowBadge(false);
        nm.createNotificationChannel(ch);
        if (Build.VERSION.SDK_INT >= 34) startForeground(NOTE_ID, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(NOTE_ID, notification());

        netThread = new HandlerThread("tailmon-net");
        netThread.start();
        net = new Handler(netThread.getLooper());
        wm = getSystemService(WindowManager.class);
        Rect s = screenBounds(), w = workArea();
        int h = Math.round(CAT_DP * density);
        brain = new TailmonBrain(this, h, w, s, homeX(), homeY());
        brain.roam(roaming());
        bubble = new PetBubble(this, wm, bubbleHost);

        IntentFilter f = new IntentFilter();
        f.addAction(Intent.ACTION_SCREEN_OFF);
        f.addAction(Intent.ACTION_SCREEN_ON);
        f.addAction(Intent.ACTION_USER_PRESENT);
        ContextCompat.registerReceiver(this, screen, f, ContextCompat.RECEIVER_NOT_EXPORTED);
        getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network);
        screenOn = getSystemService(PowerManager.class).isInteractive();
        main.post(count);
        main.postDelayed(updateCheck, 60000);

        String last = Account.cache(this).getString("doc", null);   // offline: she stays only if the last doc said she is ours
        if (last != null) try { apply(new JSONObject(last)); } catch (Exception ignored) {}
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
            problem = "Aimon 설정에서 '다른 앱 위에 표시'를 허용해 주세요";
            refreshNotification();
            return START_STICKY;
        }
        problem = "";
        if (ON.equals(action) || CALL.equals(action)) claim("input");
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
        bubble.dismiss(false);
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
                screenOn = false;
                polling = false;
                ++pollGen;
                if (poller != null) poller.interrupt();
                bubble.dismiss(false);
                stopLoop();
            } else if (Intent.ACTION_SCREEN_ON.equals(a)) {
                screenOn = true;
                get();
                online();
                if (attached) startLoop();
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
        present = false;
        hide();
        if (screenOn) { claim("input"); online(); }
    }

    private void call(String fn, JSONArray args) {
        if (!screenOn || destroyed) return;
        final String requestedBy = Account.device(this);
        net.post(() -> {
            try {
                Account.Id id = Account.ensure(this);
                if (!requestedBy.isEmpty() && !id.device.equals(requestedBy)) return;
                JSONObject v = Account.request(this, id, fn, args, 30000);
                main.post(() -> {
                    if (destroyed || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    problem = "";
                    apply(v);
                });
            } catch (Exception e) {
                main.post(() -> {
                    if (destroyed || !requestedBy.equals(Account.device(this))) return;
                    problem = Account.message(e);
                    refreshNotification();
                });
            }
        });
    }

    private void claim(String reason) {
        call("claim", new JSONArray().put(reason).put(""));
    }

    private void send() { call("send", new JSONArray().put("pc").put(brain.state()).put(takeShown())); }

    /** counts every second she is on this phone's lit screen; the server makes 1 exp of each 60 s */
    private final Runnable count = new Runnable() {
        @Override
        public void run() {
            long now = android.os.SystemClock.elapsedRealtime(), dt = shownAt == 0 ? 0 : now - shownAt;
            shownAt = now;
            if (dt > 0 && dt <= 5000 && screenOn && present && attached && brain.visible()) shownMs += dt;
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

    private long takeShown() { long ms = shownMs; shownMs = 0; return ms; }

    private void get() { call("presence", new JSONArray()); }

    private final Runnable renew = new Runnable() {
        @Override
        public void run() {
            if (doc != null && me.equals(doc.optString("owner")) && screenOn)
                call("renew", new JSONArray().put(doc.optLong("seq")).put(brain.state()).put(takeShown()));
            main.postDelayed(this, RENEW_MS);
        }
    };

    private final Runnable check = new Runnable() {
        @Override
        public void run() {
            if (screenOn) get();
            main.postDelayed(this, CHECK_MS);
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
        while (polling && screenOn && gen == pollGen) {
            try {
                Account.Id id = Account.ensure(this);
                JSONObject v = Account.request(this, id, "wait", new JSONArray().put(since).put(25000), 45000);
                if (!polling || !screenOn || gen != pollGen || !id.device.equals(Account.device(this))) break;
                since = v.getLong("seq");
                JSONObject presence = v.optJSONObject("presence");
                JSONObject docs = v.optJSONObject("docs");
                JSONObject slots = docs == null ? null : docs.optJSONObject("slots");
                main.post(() -> {
                    if (destroyed || gen != pollGen || !id.device.equals(Account.device(this))) return;
                    me = id.device;
                    if (slots != null) Account.storeSlots(this, id, slots);
                    if (presence != null) { problem = ""; apply(presence); }
                });
                backoff = 2000;
            } catch (Exception e) {
                try { Thread.sleep(backoff); } catch (InterruptedException done) { break; }
                backoff = Math.min(backoff * 2, 60000);
            }
        }
    }

    /* ------------------------------------------------------------ who holds her */

    private void apply(JSONObject d) {
        if (doc != null && d.optLong("seq") < doc.optLong("seq")) return;   // an older answer arriving late
        if (doc != null && d.optLong("seq") == doc.optLong("seq") && d.optLong("lease") < doc.optLong("lease")) return;
        JSONObject stored = new JSONObject();
        try { stored = new JSONObject(d.toString()); stored.remove("now"); } catch (Exception ignored) {}
        doc = stored;
        Account.cache(this).edit().putString("doc", stored.toString()).apply();
        boolean mine = me.equals(d.optString("owner"));
        if (mine && !present) arrive(d.opt("state"));
        else if (!mine && present) leave();
        refreshNotification();
    }

    /* she walks in from the side she left by and continues from the shared state (the core does the walk) */
    private void arrive(Object state) {
        if (!Settings.canDrawOverlays(this)) return;
        present = true;
        brain.arrive(state);
        ensureView();
        lp.x = brain.x();
        lp.y = brain.y();
        if (!attached) {
            wm.addView(view, lp);
            attached = true;
        } else wm.updateViewLayout(view, lp);
        view.invalidate();
        startLoop();
    }

    /* she walks off the nearest side edge; the window goes away when the core says she is gone */
    private void leave() {
        present = false;
        bubble.dismiss(true);
        brain.leave();
        if (attached) startLoop();
        if (!brain.live()) hide();
    }

    private void hide() {
        bubble.dismiss(false);
        if (attached) { try { wm.removeView(view); } catch (Exception ignored) {} attached = false; }
        stopLoop();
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
    }

    /* ------------------------------------------------------------ drawing: 30 fps while shown and the screen is on */

    private final Choreographer.FrameCallback frame = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long nanos) {
            if (!looping) return;
            long now = nanos / 1000000;
            long dt = lastFrame == 0 ? FRAME_MS : now - lastFrame;
            if (dt >= FRAME_MS - 2) {
                lastFrame = now;
                tick(Math.min(dt, 200));
            }
            if (looping) Choreographer.getInstance().postFrameCallback(this);
        }
    };

    private void tick(long dt) {
        if (!attached) { stopLoop(); return; }
        boolean changed = brain.tick();
        if (!brain.visible()) {   // walked off: gone until she comes back
            if (!present) hide();
            return;
        }
        if (lp.x != brain.x() || lp.y != brain.y()) {
            lp.x = brain.x();
            lp.y = brain.y();
            wm.updateViewLayout(view, lp);
        }
        if (changed) view.invalidate();
        if (!brain.live()) stopLoop();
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

    /** 이동 멈춤 / 자유 이동, kept per device like the PC's [secretary] roam (on by default) */
    private boolean roaming() { return prefs(this).getBoolean("roam", true); }

    /** her home: where she was last put down (제자리로 brings her back) */
    private int homeX() {
        Rect w = workArea();
        return prefs(this).getInt("x", w.right - Math.round(CAT_DP * density) - Math.round(16 * density));
    }

    private int homeY() {
        Rect w = workArea();
        return prefs(this).getInt("y", w.top + (w.height() * 2 / 3));
    }

    private final PetBubble.Host bubbleHost = new PetBubble.Host() {
        @Override public boolean roaming() { return TailmonService.this.roaming(); }

        /* the PC offers 폰으로 보내기 only while it holds her and the account has a phone; here the same for a PC */
        @Override public boolean canSend() {
            if (doc == null || !me.equals(doc.optString("owner"))) return false;
            String pc = doc.optString("lastPc", "");
            return !pc.isEmpty() && !pc.equals(me);
        }

        @Override public void open(Uri url) { ShortcutsActivity.openBrowser(TailmonService.this, url); }

        @Override public void action(int kind) {
            switch (kind) {
                case PetBubble.EDIT:
                    startActivity(new Intent(TailmonService.this, ShortcutsEditActivity.class)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP));
                    break;
                case PetBubble.ROAM: {
                    boolean on = !roaming();
                    prefs(TailmonService.this).edit().putBoolean("roam", on).apply();
                    brain.roam(on);
                    startLoop();
                    Toast.makeText(TailmonService.this, on ? "자유롭게 돌아다녀요" : "이 자리에 있어요", Toast.LENGTH_SHORT).show();
                    break;
                }
                case PetBubble.HOME:
                    brain.place(homeX(), homeY());
                    if (!brain.live() && attached) {
                        lp.x = brain.x();
                        lp.y = brain.y();
                        wm.updateViewLayout(view, lp);
                    }
                    startLoop();
                    break;
                case PetBubble.SEND:
                    send();
                    break;
                case PetBubble.ACCOUNT:
                    startActivity(new Intent(TailmonService.this, MainActivity.class).putExtra("account", true)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
                    break;
            }
        }
    };

    /* ------------------------------------------------------------ notification */

    private Notification notification() {
        boolean mine = doc != null && me.equals(doc.optString("owner"));
        String text;
        if (!problem.isEmpty()) text = problem;
        else if (doc == null || doc.isNull("owner") || doc.optString("owner").isEmpty()) text = "아직 어느 기기에도 없어요";
        else if (mine) text = "이 폰에 있어요";
        else if ("pc".equals(doc.optString("kind"))) text = "PC " + doc.optString("name") + "에 있어요";
        else text = doc.optString("name") + "에 있어요";
        if (problem.isEmpty() && doc != null && doc.has("exp")) text += " · EXP " + doc.optLong("exp");
        int imm = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), imm);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_tailmon)
                .setContentTitle("Tailmon")
                .setContentText(text)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .setContentIntent(open);
        if (mine) b.addAction(new Notification.Action.Builder(null, "PC로 보내기",
                PendingIntent.getService(this, 1, new Intent(this, TailmonService.class).setAction(SEND), imm)).build());
        else if (doc != null && !doc.optString("owner").isEmpty()) b.addAction(new Notification.Action.Builder(null, "폰으로 부르기",
                PendingIntent.getService(this, 3, new Intent(this, TailmonService.class).setAction(CALL), imm)).build());
        b.addAction(new Notification.Action.Builder(null, "끄기",
                PendingIntent.getService(this, 2, new Intent(this, TailmonService.class).setAction(OFF), imm)).build());
        if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        return b.build();
    }

    private void refreshNotification() {
        getSystemService(NotificationManager.class).notify(NOTE_ID, notification());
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
