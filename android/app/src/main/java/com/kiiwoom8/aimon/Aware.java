package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.PixelFormat;
import android.media.AudioManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;

import org.json.JSONObject;

import java.util.TimeZone;

/* What is around her on the phone (the PC's aimon_aware.c; the pet settings hidefs, aware, night, hungry and theme of the
   account's `pet` document, all read from Account.pet):
   - 전체 화면에서 숨기: another app is in immersive full screen (a video, a game): she fades out as for the keyboard
     (TailmonService.typingChanged) and comes back when the bars do. Detected with an invisible 1 px overlay window of
     our own: Android 11+ tells it whether the status bar is showing (WindowInsets), Android 10 passes the window's
     system UI visibility (SYSTEM_UI_FLAG_FULLSCREEN). Looked at twice a second, two looks in a row.
   - 주변에 반응: music playing (AudioManager.isMusicActive, every 2 s) makes her happy more often (the core's ambient
     mask, tailmon_core.h TM_AMB_*).
   - 밤에는 어둡게: 21:00-06:00 she is drawn a little darker and warmer (TailmonBrain.night; the same factors as the
     PC) and, after midnight, yawns and sleeps more (the core's own clock).
   - 배고픔 (off by default): whoami says she has not eaten for a day: a hungry mood (the ambient mask) and one line a
     day ("배고파요… 밥을 주세요") while she is on screen. Mood only.
   Main thread only. */
final class Aware {
    interface Host {
        boolean active();                      // she is on this screen: attached, the screen on
        void immersive(boolean on);            // another app is in immersive full screen (the setting is on)
        void repaint();                        // the night's tint changed
        boolean say(String when, String title);   // a card beside her (the hungry line); false when it does not fit now (asked again later)
    }

    private static final long BEAT_MS = 500;
    private static final int THEMES = 5;
    static final String[] THEME_IDS = {"default", "night", "sakura", "mint", "mono"};

    /** 말풍선 테마 id (server THEMES_) -> 0..4, 0 for any other */
    static int themeIndex(String id) {
        for (int i = 0; i < THEMES; i++) if (THEME_IDS[i].equals(id)) return i;
        return 0;
    }

    /** 21:00-06:00, 0..256: grows over the hour from 21:00, holds, goes over the hour to 06:00 (aimon_aware.c aware_night_level) */
    static int nightLevel(int minutes) {
        minutes = ((minutes % 1440) + 1440) % 1440;
        if (minutes >= 21 * 60) return minutes >= 22 * 60 ? 256 : (minutes - 21 * 60) * 256 / 60;
        if (minutes < 5 * 60) return 256;
        if (minutes < 6 * 60) return (6 * 60 - minutes) * 256 / 60;
        return 0;
    }

    /** the tint now in steps 0..16 for the local time */
    static int nightNow() {
        long t = System.currentTimeMillis();
        int minutes = (int) (((t + TimeZone.getDefault().getOffset(t)) / 60000L) % 1440L);
        return nightLevel(minutes) * 16 / 256;
    }

    /** red, green, blue factors (0..1) of a tint step 0..16: 95 %, 87 % and 76 % at full (aware_night_factors) */
    static float[] nightFactors(int step) {
        int level = Math.max(0, Math.min(16, step)) * 16;
        return new float[] {(256 - 13 * level / 256) / 256f, (256 - 33 * level / 256) / 256f, (256 - 62 * level / 256) / 256f};
    }

    private final Context context;
    private final WindowManager wm;
    private final Host host;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final AudioManager audio;
    private TailmonBrain brain;
    private boolean running, hungry, hidefs = true, aware = true, night = true, hungryOn;
    private boolean music, immersive, byInsets, bySystemUi, probeAdded;
    private int votes, beats, nightShown = -1, mask = -1;
    private View probe;

    Aware(Context c, WindowManager wm, Host host) {
        this.context = c;
        this.wm = wm;
        this.host = host;
        this.audio = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
    }

    void brain(TailmonBrain b) {
        brain = b;
        mask = -1;
        nightShown = -1;
    }

    /** the beat (twice a second); safe to call again */
    void start() {
        if (running) return;
        running = true;
        beats = 0;
        main.post(beat);
    }

    void stop() {
        running = false;
        main.removeCallbacks(beat);
        removeProbe();
        votes = 0;
        if (immersive) {
            immersive = false;
            host.immersive(false);
        }
    }

    /** whoami's word: a day without a meal (only mood, and only while the account's `hungry` is on) */
    void hungry(boolean on) {
        hungry = on;
        mask = -1;
        if (on && hungryOn && host.active()) sayOnceADay();
    }

    /** the account's pet settings changed: read them now */
    void settingsChanged() {
        readSettings();
        mask = -1;
        beat.run();
    }

    private final Runnable beat = new Runnable() {
        @Override public void run() {
            if (!running) return;
            main.removeCallbacks(this);
            if (beats % 4 == 0) readSettings();   // every 2 s: the account's switches, music, the night
            boolean active = host.active();
            if (hidefs && active) watchFullScreen(); else dropWatch();
            if (beats % 4 == 0) ambient(active);
            beats++;
            if (running) main.postDelayed(this, BEAT_MS);
        }
    };

    private void readSettings() {
        JSONObject p = Account.pet(context);
        hidefs = p.optInt("hidefs", 1) != 0;
        aware = p.optInt("aware", 1) != 0;
        night = p.optInt("night", 1) != 0;
        hungryOn = p.optInt("hungry", 0) != 0;
    }

    // ---- the ambient mask and the night's tint
    private void ambient(boolean active) {
        if (brain == null) return;
        music = aware && active && audio != null && audio.isMusicActive();
        int m = (music ? 1 : 0) | (night ? 4 : 0) | (hungryOn && hungry ? 8 : 0);   // TM_AMB_MUSIC, TM_AMB_NIGHT, TM_AMB_HUNGRY
        if (m != mask) {
            mask = m;
            brain.ambient(m);
        }
        int step = night ? nightNow() : 0;
        if (step != nightShown) {
            nightShown = step;
            brain.night(step);
            host.repaint();
        }
    }

    // ---- 배고픔: one line a day
    private void sayOnceADay() {
        android.content.SharedPreferences prefs = context.getSharedPreferences("aware", Context.MODE_PRIVATE);
        long today = System.currentTimeMillis() / 86400000L;
        if (prefs.getLong("hungrySaid", 0) == today) return;
        if (host.say(Tx.t("AW_HUNGRY"), Tx.t("AW_HUNGRY2"))) prefs.edit().putLong("hungrySaid", today).apply();
    }

    // ---- 전체 화면에서 숨기
    private void watchFullScreen() {
        addProbe();
        if (!probeAdded) return;
        boolean now = Build.VERSION.SDK_INT >= 30 ? byInsets : bySystemUi;
        votes = now ? Math.min(2, votes + 1) : Math.max(-2, votes - 1);
        boolean want = votes >= 2 ? true : votes <= -2 ? false : immersive;
        if (want != immersive) {
            immersive = want;
            host.immersive(want);
        }
    }

    private void dropWatch() {
        removeProbe();
        votes = 0;
        if (immersive) {
            immersive = false;
            host.immersive(false);
        }
    }

    private void addProbe() {
        if (probeAdded || !Settings.canDrawOverlays(context)) return;
        probe = new View(context) {
            @Override @SuppressWarnings("deprecation")
            protected void onWindowSystemUiVisibilityChanged(int visible) {
                super.onWindowSystemUiVisibilityChanged(visible);
                bySystemUi = (visible & View.SYSTEM_UI_FLAG_FULLSCREEN) != 0;
            }
        };
        // 1 px, never touched, never focused, see-through to the system (alpha 0: Android 12+ drops touches through an
        // overlay drawn above 0.8 opacity); it lives only to be told what the system bars do
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(1, 1, WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                PixelFormat.TRANSPARENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.alpha = 0f;
        lp.setTitle("AimonFullscreen");
        if (Build.VERSION.SDK_INT >= 30) {
            probe.setOnApplyWindowInsetsListener((v, insets) -> {
                byInsets = !insets.isVisible(WindowInsets.Type.statusBars());
                return insets;
            });
        }
        try {
            wm.addView(probe, lp);
            probeAdded = true;
        } catch (RuntimeException e) {   // the permission went away in between: she just stays
            android.util.Log.w("Aimon", "full-screen watch: " + e.getMessage());
            probe = null;
        }
    }

    private void removeProbe() {
        if (probeAdded && probe != null) {
            try { wm.removeView(probe); } catch (RuntimeException ignored) {}
        }
        probeAdded = false;
        probe = null;
        byInsets = bySystemUi = false;
    }
}
