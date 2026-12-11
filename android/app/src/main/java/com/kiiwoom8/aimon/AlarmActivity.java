package com.kiiwoom8.aimon;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextClock;
import android.widget.TextView;

/* The ring's screen (docs/ANDROID.md "알람"): over the lock screen and with the screen turned on, the time, the label, a big
   끄기 and a 다시 알림 (the alarm's own minutes). It only shows and answers what AlarmRing rings (AlarmRing.answer); it ends
   itself when the ring ends (stopped here, on another device, or nobody answered). Back and the volume keys do not answer it by
   accident: the screen stays until a button is pressed (Home leaves it, the ring and its notification go on). Laid out in code
   like the pet's own screens: a column that fits a 360 dp wide phone and scrolls nothing. */
public final class AlarmActivity extends Activity {
    private TextView label, kind;
    private Button snooze;
    private final Runnable changed = this::refresh;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        setShowWhenLocked(true);
        setTurnScreenOn(true);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (!AlarmRing.ringing()) {   // opened from a notification that is gone
            finish();
            return;
        }
        final int bg = 0xff0b0c0f, ink = 0xfff1f3f6, ink2 = 0xffa2a9b5, accent = 0xff3fd3c0;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        root.setBackgroundColor(bg);
        int pad = dp(24);
        root.setPadding(pad, dp(48), pad, dp(32));

        kind = text(ink2, 16, false);
        kind.setAllCaps(false);
        root.addView(kind, new LinearLayout.LayoutParams(-1, -2));

        TextClock clock = new TextClock(this);
        clock.setFormat24Hour("H:mm");
        clock.setFormat12Hour("H:mm");
        clock.setTextColor(ink);
        clock.setTextSize(TypedValue.COMPLEX_UNIT_SP, 76);
        clock.setTypeface(Typeface.DEFAULT_BOLD);
        clock.setGravity(Gravity.CENTER);
        clock.setIncludeFontPadding(false);
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(-1, -2);
        cp.topMargin = dp(16);
        root.addView(clock, cp);

        label = text(ink, 26, true);
        label.setMaxLines(3);
        label.setEllipsize(android.text.TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(12);
        root.addView(label, lp);

        View gap = new View(this);
        root.addView(gap, new LinearLayout.LayoutParams(1, 0, 1));

        snooze = button(Tx.t("AL_SNOOZE", AlarmRing.snoozeMinutes()), 0xff1c1f26, ink, dp(64));
        snooze.setOnClickListener(v -> answer("snooze"));
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(-1, dp(64));
        sp.bottomMargin = dp(14);
        root.addView(snooze, sp);

        Button stop = button(Tx.t("AL_STOP"), accent, 0xff06201c, dp(84));
        stop.setOnClickListener(v -> answer("stop"));
        root.addView(stop, new LinearLayout.LayoutParams(-1, dp(84)));
        setContentView(root);
        refresh();
    }

    @Override protected void onStart() {
        super.onStart();
        AlarmRing.watch(changed);
        refresh();
    }

    @Override protected void onStop() {
        AlarmRing.watch(null);
        super.onStop();
    }

    @Override protected void onNewIntent(android.content.Intent i) {
        super.onNewIntent(i);
        refresh();
    }

    /** the screen of the ring that goes now; gone when none goes */
    private void refresh() {
        if (!AlarmRing.ringing()) {
            finish();
            return;
        }
        if (label == null) return;
        boolean timer = "timer".equals(AlarmRing.kind());
        kind.setText(timer ? Tx.t("AL_TIMER") : Tx.t("B_ALARM"));
        label.setText(AlarmRing.label());
        label.setVisibility(AlarmRing.label().isEmpty() ? View.GONE : View.VISIBLE);
        snooze.setText(Tx.t("AL_SNOOZE", AlarmRing.snoozeMinutes()));
        snooze.setVisibility(timer ? View.GONE : View.VISIBLE);   // a timer has nothing to snooze
    }

    private void answer(String act) {
        AlarmRing.answer(this, act, AlarmRing.id(), AlarmRing.at());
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
