package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Random;

/* The mission of a hard 2 alarm (docs/ANDROID.md "알람"): three sums, one at a time, each answered by touching one of four
   numbers (no keyboard over the lock screen). A wrong number starts the three again with new sums, so a guess does not get
   through. Solving the third calls `done`; only then does AlarmRing send the stop, with `mission: 1`. The state is kept
   here (AlarmActivity holds one while the ring lasts), so turning the phone over does not hand out an easier sum. The same
   panel is drawn on the ringing screen and in the list's dialog for an alarm that was never turned off. */
final class AlarmMission {
    static final int SUMS = 3;

    /** one sum: its text and four different non-negative numbers, one of them the answer */
    static final class Sum {
        final String text;
        final int answer;
        final int[] options;
        Sum(String text, int answer, int[] options) { this.text = text; this.answer = answer; this.options = options; }
    }

    private final Random rnd;
    private Sum sum;
    private int solved;
    private boolean wrong, done;

    AlarmMission(Random r) {
        rnd = r;
        sum = make(rnd);
    }

    Sum sum() { return sum; }
    int solved() { return solved; }
    boolean wrong() { return wrong; }
    boolean done() { return done; }

    /** the number touched: true when it was the right one of the last sum (the mission is done) */
    boolean pick(int value) {
        if (done) return true;
        if (value != sum.answer) {
            solved = 0;
            wrong = true;
            sum = make(rnd);
            return false;
        }
        wrong = false;
        solved++;
        if (solved >= SUMS) {
            done = true;
            return true;
        }
        sum = make(rnd);
        return false;
    }

    static Sum make(Random r) {
        int a, b, answer;
        String text;
        switch (r.nextInt(3)) {
            case 0:
                a = 13 + r.nextInt(77);
                b = 12 + r.nextInt(68);
                answer = a + b;
                text = a + " + " + b;
                break;
            case 1:
                a = 40 + r.nextInt(60);
                b = 11 + r.nextInt(29);
                answer = a - b;
                text = a + " - " + b;
                break;
            default:
                a = 3 + r.nextInt(7);
                b = 6 + r.nextInt(9);
                answer = a * b;
                text = a + " x " + b;
                break;
        }
        List<Integer> near = new ArrayList<>();
        for (int d : new int[]{-10, -2, -1, 1, 2, 10, -5, 5, 3, -3}) if (answer + d >= 0) near.add(answer + d);
        Collections.shuffle(near, r);
        List<Integer> all = new ArrayList<>();
        all.add(answer);
        for (int i = 0; i < 3; i++) all.add(near.get(i));
        Collections.shuffle(all, r);
        int[] options = new int[4];
        for (int i = 0; i < 4; i++) options[i] = all.get(i);
        return new Sum(text, answer, options);
    }

    /* ------------------------------------------------------------ the panel */

    /** the panel: the title, the step, the sum and four numbers; `done` runs on the main thread after the third right one */
    View view(Context c, Runnable done) {
        return new Panel(c, done);
    }

    private final class Panel extends LinearLayout {
        private final Runnable onDone;
        private final TextView step, text, note;
        private final Button[] keys = new Button[4];

        Panel(Context c, Runnable onDone) {
            super(c);
            this.onDone = onDone;
            setOrientation(VERTICAL);
            setGravity(Gravity.CENTER_HORIZONTAL);
            TextView title = label(c, Tx.t("AL_MISSION", SUMS), 15, 0xffb7c9cb, false);
            addView(title, new LayoutParams(-1, -2));
            step = label(c, "", 13, 0xff75c8be, true);
            LayoutParams sp = new LayoutParams(-1, -2);
            sp.topMargin = px(c, 4);
            addView(step, sp);
            text = label(c, "", 40, 0xffe8f1f1, true);
            LayoutParams tp = new LayoutParams(-1, -2);
            tp.topMargin = px(c, 6);
            addView(text, tp);
            for (int row = 0; row < 2; row++) {
                LinearLayout r = new LinearLayout(c);
                r.setOrientation(HORIZONTAL);
                for (int col = 0; col < 2; col++) {
                    final int k = row * 2 + col;
                    Button b = new Button(c);
                    b.setAllCaps(false);
                    b.setTextColor(0xffe8f1f1);
                    b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 24);
                    b.setTypeface(Typeface.DEFAULT_BOLD);
                    b.setMinHeight(0);
                    b.setMinimumHeight(0);
                    GradientDrawable d = new GradientDrawable();
                    d.setColor(0xff1d2c2f);
                    d.setCornerRadius(px(c, 14));
                    b.setBackground(d);
                    b.setOnClickListener(v -> touched(k));
                    keys[k] = b;
                    LayoutParams bp = new LayoutParams(0, px(c, 60), 1);
                    bp.setMargins(col == 0 ? 0 : px(c, 5), 0, col == 0 ? px(c, 5) : 0, 0);
                    r.addView(b, bp);
                }
                LayoutParams rp = new LayoutParams(-1, -2);
                rp.topMargin = px(c, 10);
                addView(r, rp);
            }
            note = label(c, "", 13, 0xffee9696, false);
            LayoutParams np = new LayoutParams(-1, -2);
            np.topMargin = px(c, 8);
            addView(note, np);
            draw();
        }

        private void touched(int k) {
            if (done) return;
            boolean finished = pick(sum.options[k]);
            draw();
            if (finished && onDone != null) onDone.run();
        }

        private void draw() {
            step.setText(Tx.t("AL_MISSION_STEP", Math.min(SUMS, solved + 1), SUMS));
            text.setText(sum.text + " = ?");
            for (int i = 0; i < 4; i++) {
                keys[i].setText(String.valueOf(sum.options[i]));
                keys[i].setContentDescription(sum.text + " = " + sum.options[i]);
            }
            note.setText(wrong ? Tx.t("AL_MISSION_WRONG") : "");
            note.setVisibility(wrong ? View.VISIBLE : View.INVISIBLE);
        }
    }

    private static TextView label(Context c, String s, int sp, int colour, boolean bold) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(colour);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setGravity(Gravity.CENTER);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private static int px(Context c, int dp) {
        return Math.round(dp * c.getResources().getDisplayMetrics().density);
    }
}
