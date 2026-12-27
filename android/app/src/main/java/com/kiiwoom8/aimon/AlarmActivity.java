package com.kiiwoom8.aimon;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextClock;
import android.widget.TextView;

/* The ring's screen (docs/ANDROID.md "알람"): over the lock screen and with the screen turned on, the time, the label, a big
   끄기 and a 다시 알림 (the alarm's own minutes). It only shows and answers what AlarmRing rings (AlarmRing.answer); it ends
   itself when the ring ends (stopped here, on another device, or nobody answered). Back and the volume keys do not answer it by
   accident: the screen stays until a button is pressed (Home leaves it, the ring and its notification go on). Laid out in code
   like the pet's own screens: a column that fits a 360 dp wide phone (a low landscape screen gets smaller type and scrolls, the
   one scroll of the screen). A hard 2 alarm has no plain 끄기: it opens the three sums (AlarmMission) and stops when they are
   solved, the stop then carrying `mission: 1`; a turned phone keeps the sums it was on. With the module setting `alarm_slide`
   (default on) the 끄기 button is a slide track (AlarmSlide: only a full slide stops, a tap or a short drag does nothing); 다시 알림
   stays a tap.
   A sleep-proof alarm (`AlarmRing.guard()`, field `guard`) has no 다시 알림 and its 끄기 opens GUARD_SUMS sums with a 3 s wait after a
   wrong number; 비상 해제 is a button held for 30 s (no sums, no network: a stop with `mission` 2). The awake check (`EXTRA_CHECK`,
   started at the snooze minus 2 min) shows 깼어요 for `Alarms.checkNow`'s fire; a tap sends `Alarms.awake`. */
public final class AlarmActivity extends Activity {
    /** the intent extra that opens the awake check ("일어났어요?") instead of a ring */
    public static final String EXTRA_CHECK = "check";
    private static final long HOLD_MS = 30000;   // 비상 해제: the button held this long releases a sleep-proof ring
    private static AlarmMission mission;   // the sums of the ring that goes (kept over a turn of the screen), null when not opened
    private static String missionId = "";

    private Alarms.Fire checkFire;   // the awake check's fire; null for a ring
    private final Runnable checkTick = new Runnable() {   // once a second: the check ends when answered elsewhere, when its ring is due, or when a ring takes over
        @Override public void run() {
            if (checkFire == null) return;
            Alarms.Fire open = Alarms.checkNow(AlarmActivity.this);
            if (AlarmRing.ringing() || open == null || !open.item.id.equals(checkFire.item.id) || open.at != checkFire.at) {
                endCheck();
                return;
            }
            handler.postDelayed(this, 1000);
        }
    };
    private TextView checkHint;   // the check's words: 'the ring is at H:mm', or why 깼어요 was refused
    private Button checkOk;   // 깼어요
    private String holdKey = "";   // the ring the 비상 해제 hold started on: another ring gets its own 30 s
    private Button hold;   // 비상 해제, only on a sleep-proof ring
    private final Handler handler = new Handler(Looper.getMainLooper());
    private long holdStart;
    private final Runnable holdTick = new Runnable() {
        @Override public void run() {
            long left = HOLD_MS - (SystemClock.elapsedRealtime() - holdStart);
            if (!ringKey().equals(holdKey)) {   // the ring changed under the hold: that is another alarm, its hold starts at 30 s
                endHold();
                return;
            }
            if (left <= 0) {
                emergency();
                return;
            }
            hold.setText(Tx.t("AL_HOLD_LEFT", (left + 999) / 1000));
            handler.postDelayed(this, 250);
        }
    };

    private TextView label, kind;
    private Button snooze, stop;
    private LinearLayout pick;   // 다시 알림 for 5, 10, 15 or 30 minutes, picked at the ring
    private TextView volumeHint;   // the volume keys snooze (not on a hard alarm): said on the screen
    private AlarmSlide track;   // 밀어서 끄기 in place of the 끄기 button while the module setting `alarm_slide` is on
    private LinearLayout missionBox;
    private final Runnable changed = this::refresh;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        setShowWhenLocked(true);
        setTurnScreenOn(true);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (wantsCheck(getIntent())) {
            checkFire = Alarms.checkNow(this);
            if (checkFire == null) {   // answered on another device, or the check is over
                finish();
                return;
            }
            buildCheck();
            return;
        }
        if (!AlarmRing.ringing()) {   // opened from a notification that is gone
            finish();
            return;
        }
        build();
    }

    /** the awake check opens only when nothing rings: a ring that comes first keeps its own screen */
    private static boolean wantsCheck(android.content.Intent i) {
        return i != null && i.getBooleanExtra(EXTRA_CHECK, false) && !AlarmRing.ringing();
    }

    /** a turn of the screen draws it again (the manifest takes the change itself, so the ring is not interrupted) */
    @Override public void onConfigurationChanged(android.content.res.Configuration c) {
        super.onConfigurationChanged(c);
        if (AlarmRing.ringing()) build();
    }

    private void build() {
        final boolean low = getResources().getConfiguration().screenHeightDp < 520;   // landscape, or a split screen
        final int bg = 0xff10191b, ink = 0xffe8f1f1, ink2 = 0xffb7c9cb, accent = 0xff75c8be;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        root.setBackgroundColor(bg);
        int pad = dp(24);
        root.setPadding(pad, dp(low ? 16 : 48), pad, dp(low ? 16 : 32));

        kind = text(ink2, 16, false);
        kind.setAllCaps(false);
        root.addView(kind, new LinearLayout.LayoutParams(-1, -2));

        TextClock clock = new TextClock(this);
        clock.setFormat24Hour("H:mm");
        clock.setFormat12Hour("H:mm");
        clock.setTextColor(ink);
        clock.setTextSize(TypedValue.COMPLEX_UNIT_SP, low ? 52 : 76);
        clock.setTypeface(Typeface.DEFAULT_BOLD);
        clock.setGravity(Gravity.CENTER);
        clock.setIncludeFontPadding(false);
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(-1, -2);
        cp.topMargin = dp(low ? 4 : 16);
        root.addView(clock, cp);

        label = text(ink, 26, true);
        label.setMaxLines(3);
        label.setEllipsize(android.text.TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(low ? 4 : 12);
        root.addView(label, lp);

        View gap = new View(this);
        root.addView(gap, new LinearLayout.LayoutParams(1, dp(low ? 8 : 0), 1));

        hold = button(Tx.t("AL_HOLD"), 0xff1d2c2f, 0xffee9696, dp(low ? 52 : 60));
        hold.setOnTouchListener(this::holdTouch);
        LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(-1, dp(low ? 52 : 60));
        hp.bottomMargin = dp(10);
        root.addView(hold, hp);

        missionBox = new LinearLayout(this);
        missionBox.setOrientation(LinearLayout.VERTICAL);
        missionBox.setVisibility(View.GONE);
        LinearLayout.LayoutParams mp = new LinearLayout.LayoutParams(-1, -2);
        mp.bottomMargin = dp(14);
        root.addView(missionBox, mp);

        int snoozeH = dp(low ? 52 : 64), stopH = dp(low ? 64 : 84);
        snooze = button(Tx.t("AL_SNOOZE", AlarmRing.snoozeMinutes()), 0xff1d2c2f, ink, snoozeH);   // a sleep-proof ring has none
        snooze.setOnClickListener(v -> answer("snooze"));
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(-1, snoozeH);
        sp.bottomMargin = dp(10);
        root.addView(snooze, sp);

        pick = new LinearLayout(this);   // the four lengths: a touch picks one (48 dp or more each)
        pick.setOrientation(LinearLayout.VERTICAL);
        TextView ask = text(ink2, 15, false);
        ask.setText(Tx.t("AQ_SNZ_PICK"));
        pick.addView(ask, new LinearLayout.LayoutParams(-1, -2));
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (int m : new int[]{5, 10, 15, 30}) {
            Button b = button(Tx.t("AQ_SNZ_N", m), 0xff1d2c2f, ink, dp(low ? 48 : 52));
            b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
            b.setOnClickListener(v -> answerSnooze(m));
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(0, dp(low ? 48 : 52), 1);
            bp.setMargins(dp(3), dp(6), dp(3), 0);
            row.addView(b, bp);
        }
        pick.addView(row, new LinearLayout.LayoutParams(-1, -2));
        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(-1, -2);
        pp.bottomMargin = dp(14);
        root.addView(pick, pp);

        volumeHint = text(ink2, 14, false);
        volumeHint.setText(Tx.t("AQ_VOL_HINT"));
        LinearLayout.LayoutParams vp = new LinearLayout.LayoutParams(-1, -2);
        vp.bottomMargin = dp(10);
        root.addView(volumeHint, vp);

        stop = button(Tx.t("AL_STOP"), accent, 0xff102527, stopH);
        stop.setOnClickListener(v -> stopPressed());
        root.addView(stop, new LinearLayout.LayoutParams(-1, stopH));
        track = new AlarmSlide(this, Tx.t("AL_SLIDE"), this::slid);
        root.addView(track, new LinearLayout.LayoutParams(-1, dp(low ? 56 : 64)));
        ScrollView scroll = new ScrollView(this);   // the one scroll: only a low screen or a big font needs it
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setBackgroundColor(bg);
        scroll.addView(root, new ScrollView.LayoutParams(-1, -2));
        setContentView(scroll);
        refresh();
    }

    @Override protected void onStart() {
        super.onStart();
        if (checkFire != null) { scheduleCheckEnd(); return; }
        AlarmRing.watch(changed);
        refresh();
    }

    @Override protected void onStop() {
        handler.removeCallbacks(holdTick);   // leaving the screen (Home) ends the hold; it starts again from 30 s
        handler.removeCallbacks(checkTick);
        if (checkFire == null) AlarmRing.watch(null);
        super.onStop();
    }

    @Override protected void onNewIntent(android.content.Intent i) {
        super.onNewIntent(i);
        setIntent(i);
        // the check screen shows, or the intent is a check that may open now: the screen is built again from the new intent
        if (checkFire != null || wantsCheck(i)) recreate();
        else refresh();
    }

    /** the check screen follows the check (checkTick): it ends when the check is over; a ring that is due takes the screen */
    private void scheduleCheckEnd() {
        handler.removeCallbacks(checkTick);
        handler.post(checkTick);
    }

    private void endCheck() {
        handler.removeCallbacks(checkTick);
        checkFire = null;
        if (AlarmRing.ringing()) recreate();
        else finish();
    }

    /** the screen of the ring that goes now; gone when none goes */
    private void refresh() {
        if (checkFire != null) return;
        if (!AlarmRing.ringing()) {
            mission = null;
            finish();
            return;
        }
        if (label == null) return;
        boolean timer = "timer".equals(AlarmRing.kind());
        String kindText = timer ? Tx.t("AL_TIMER") : Tx.t("B_ALARM");
        if (!AlarmRing.toneProblem().isEmpty()) kindText += "\n" + AlarmRing.toneProblem();
        kind.setText(kindText);
        label.setText(AlarmRing.label());
        label.setVisibility(AlarmRing.label().isEmpty() ? View.GONE : View.VISIBLE);
        snooze.setText(Tx.t("AL_SNOOZE", AlarmRing.snoozeMinutes()));
        final boolean guard = AlarmRing.guard();
        snooze.setVisibility(timer || guard ? View.GONE : View.VISIBLE);   // a timer has nothing to snooze; a sleep-proof ring has no 다시 알림
        pick.setVisibility(timer || guard ? View.GONE : View.VISIBLE);
        hold.setVisibility(guard && !timer ? View.VISIBLE : View.GONE);
        volumeHint.setVisibility(timer || AlarmRing.hard() != 0 ? View.GONE : View.VISIBLE);
        final boolean sums = AlarmRing.hard() == 2;
        stop.setText(sums ? Tx.t("AL_STOP_SUMS") : Tx.t("AL_STOP"));
        if (!sums || !ringKey().equals(missionId)) mission = null;
        if (mission != null && mission.sums() != sumsFor(guard)) mission = null;   // the ring changed its kind: the sums start again
        boolean open = sums && mission != null;
        final boolean slide = Alarms.slideOn(this);
        stop.setVisibility(open || slide ? View.GONE : View.VISIBLE);
        track.setVisibility(open || !slide ? View.GONE : View.VISIBLE);
        if (!open && slide) track.reset();   // it reported once for the sums and the sums are gone (lost mission, another time, a screen turned back on): it works again
        track.setLabel(sums ? Tx.t("AL_SLIDE_SUMS") : Tx.t("AL_SLIDE"));
        track.buzz = !sums;   // a hard 2 ring goes on after the slide: its own vibration must not be cut
        if (open && missionBox.getChildCount() == 0) missionBox.addView(mission.view(this, this::solved));
        if (!open) missionBox.removeAllViews();
        missionBox.setVisibility(open ? View.VISIBLE : View.GONE);
    }

    private void answer(String act) {
        AlarmRing.answer(this, act, AlarmRing.id(), AlarmRing.at());
        finish();
    }

    /** 다시 알림 for `mins` minutes (the picked length; the alarm's own is the big button) */
    private void answerSnooze(int mins) {
        AlarmRing.answer(this, "snooze", AlarmRing.id(), AlarmRing.at(), 0, mins);
        finish();
    }

    /** the number of sums a ring of this kind asks: a sleep-proof alarm asks more */
    private static int sumsFor(boolean guard) {
        return guard ? AlarmMission.GUARD_SUMS : AlarmMission.SUMS;
    }

    /** 비상 해제: 30 s held on the ring; the stop carries `mission` 2 (no sums, no network needed) */
    private void emergency() {
        endHold();
        mission = null;
        AlarmRing.answer(this, "stop", AlarmRing.id(), AlarmRing.at(), 2, 0);
        finish();
    }

    /** the hold button: 30 s pressed without letting go releases; a finger that drifts off the button keeps the hold */
    private boolean holdTouch(View v, MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                if (v.getParent() != null) v.getParent().requestDisallowInterceptTouchEvent(true);   // the ScrollView must not take a drifting finger
                holdStart = SystemClock.elapsedRealtime();
                holdKey = ringKey();
                v.setPressed(true);
                handler.removeCallbacks(holdTick);
                handler.post(holdTick);
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                endHold();
                return true;
            default:
                return true;
        }
    }

    private void endHold() {
        handler.removeCallbacks(holdTick);
        hold.setPressed(false);
        hold.setText(Tx.t("AL_HOLD"));
    }

    /** the awake check: 깼어요 sends `awake` for this check's fire; nothing else answers it */
    private void buildCheck() {
        final int bg = 0xff10191b, ink = 0xffe8f1f1, ink2 = 0xffb7c9cb;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        root.setBackgroundColor(bg);
        int pad = dp(24);
        root.setPadding(pad, dp(48), pad, dp(32));

        TextView ask = text(ink, 30, true);
        ask.setText(Tx.t("AL_CHECK_TITLE"));
        root.addView(ask, new LinearLayout.LayoutParams(-1, -2));

        TextView name = text(ink2, 18, false);
        name.setText(checkFire.item.label.isEmpty() ? Tx.t("B_ALARM") : checkFire.item.label);
        LinearLayout.LayoutParams np = new LinearLayout.LayoutParams(-1, -2);
        np.topMargin = dp(12);
        root.addView(name, np);

        View gap = new View(this);
        root.addView(gap, new LinearLayout.LayoutParams(1, 0, 1));

        checkHint = text(ink2, 15, false);   // the next ring's time: the check's own words
        checkHint.setText(Tx.t("AQ_SNZ_PENDING", android.text.format.DateFormat.format("H:mm", checkFire.at).toString()));
        LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(-1, -2);
        hp.bottomMargin = dp(14);
        root.addView(checkHint, hp);

        checkOk = button(Tx.t("AL_AWAKE"), 0xff75c8be, 0xff102527, dp(84));
        checkOk.setOnClickListener(v -> {
            if (Alarms.awake(this, checkFire.item.id, checkFire.at)) {
                finish();
                return;
            }
            // refused (too late, or the check is no longer open): the screen stays and says why; the ring comes on its own
            handler.removeCallbacks(checkTick);
            checkHint.setText(Tx.t("AL_AWAKE_LATE"));
            checkOk.setEnabled(false);
        });
        root.addView(checkOk, new LinearLayout.LayoutParams(-1, dp(84)));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setBackgroundColor(bg);
        scroll.addView(root, new ScrollView.LayoutParams(-1, -2));
        setContentView(scroll);
    }

    /** the volume keys snooze a ringing alarm that is not hard (a hard alarm's keys do nothing; a timer keeps them for its sound) */
    @Override public boolean onKeyDown(int code, KeyEvent e) {
        if (code != KeyEvent.KEYCODE_VOLUME_UP && code != KeyEvent.KEYCODE_VOLUME_DOWN) return super.onKeyDown(code, e);
        if (!AlarmRing.ringing() || "timer".equals(AlarmRing.kind())) return super.onKeyDown(code, e);
        if (AlarmRing.hard() == 0 && e.getRepeatCount() == 0) answer("snooze");
        return true;
    }

    @Override public boolean onKeyUp(int code, KeyEvent e) {
        if (code != KeyEvent.KEYCODE_VOLUME_UP && code != KeyEvent.KEYCODE_VOLUME_DOWN) return super.onKeyUp(code, e);
        return AlarmRing.ringing() && !"timer".equals(AlarmRing.kind()) || super.onKeyUp(code, e);
    }

    /** the slide went all the way: the same as the 끄기 button (a hard 2 alarm only opens its sums) */
    private void slid() {
        stopPressed();
    }

    /** 끄기: a hard 2 alarm asks its three sums first, any other stops */
    private void stopPressed() {
        if (AlarmRing.hard() != 2) {
            answer("stop");
            return;
        }
        if (mission == null) {
            boolean guard = AlarmRing.guard();
            mission = new AlarmMission(new java.util.Random(), sumsFor(guard), guard);
            missionId = ringKey();
        }
        refresh();
    }

    /** the ring this mission belongs to: a ring of another time (tomorrow's) starts its sums anew */
    private static String ringKey() {
        return AlarmRing.id() + "@" + AlarmRing.at();
    }

    /** the third sum is right: the stop that carries the mission */
    private void solved() {
        mission = null;
        AlarmRing.answer(this, "stop", AlarmRing.id(), AlarmRing.at(), 1, 0);
        finish();
    }

    /** Back does not answer a ringing alarm (a pocket or a sleepy swipe); Home leaves it and the notification stays */
    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        // nothing: 끄기 or 다시 알림
    }

    private TextView text(int colour, int sp, boolean bold) {
        TextView t = new TextView(this);
        t.setTextColor(colour);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setGravity(Gravity.CENTER);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private Button button(String s, int fill, int colour, int heightPx) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setTextColor(colour);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(heightPx / 2f);
        b.setBackground(d);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
