package com.kiiwoom8.aimon;

import android.app.AlertDialog;
import android.media.AudioAttributes;
import android.media.MediaPlayer;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * The alarm sound's section editor: the waveform with two handles to drag, 0.1 s nudge buttons under it, a play / stop
 * preview of the part with a playhead, and 확인 that uploads and saves. The part's rules are AlarmToneRange; this class owns
 * the one (start, end) pair and tells the waveform. Server calls run off the UI thread.
 */
final class AlarmToneEditor {
    private static String time(long ms) { return String.format(Locale.ROOT, "%d:%02d.%d", ms / 60000, (ms / 1000) % 60, (ms / 100) % 10); }

    /** a nudge button: one step on a touch, repeating while it is held; a TalkBack click is one step (the touch listener never sees it) */
    private static Button nudge(android.content.Context c, String text, String description, Handler main, Runnable step) {
        Button b = new Button(c);
        b.setText(text);
        b.setAllCaps(false);
        b.setContentDescription(description);
        float density = c.getResources().getDisplayMetrics().density;   // 2.625 on many phones: round each size, never the density
        b.setMinWidth(Math.round(64 * density));
        b.setMinimumWidth(Math.round(64 * density));
        b.setMinHeight(Math.round(48 * density));
        b.setMinimumHeight(Math.round(48 * density));
        b.setOnClickListener(v -> step.run());
        final Runnable[] again = {null};
        again[0] = () -> {
            if (!b.isAttachedToWindow() || !b.isEnabled()) { b.setPressed(false); return; }   // a dialog dismissed or 확인 pressed with a finger down ends the loop (a disabled button gets no ACTION_UP)
            step.run();
            main.postDelayed(again[0], 110);
        };
        b.setOnTouchListener((v, ev) -> {
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    v.setPressed(true);
                    step.run();
                    main.removeCallbacks(again[0]);
                    main.postDelayed(again[0], 450);
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    v.setPressed(false);
                    main.removeCallbacks(again[0]);
                    return true;
                default:
                    return true;
            }
        });
        return b;
    }

    static void show(ClockActivity activity, Alarms.Item item, AlarmToneUpload.Selected selected, Account.Id owner) {
        if (selected.duration <= 0) {   // a sound with no length has no part to pick (and nothing to divide by)
            selected.file.delete();
            android.widget.Toast.makeText(activity, Tx.t("CK_TONE_FAILED"), android.widget.Toast.LENGTH_LONG).show();
            return;
        }
        final long duration = selected.duration;
        final Handler main = new Handler(Looper.getMainLooper());
        final PetBubble.Theme theme = PetBubble.themeOf(activity);
        final float density = activity.getResources().getDisplayMetrics().density;
        final boolean same = item != null && item.tone != null && item.tone.key.equals(selected.key);
        final long[] part = AlarmToneRange.initial(duration, same ? item.tone.start : -1, same ? item.tone.end : -1, same);

        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(Math.round(16 * density), Math.round(16 * density), Math.round(16 * density), 0);
        TextView name = new TextView(activity);
        name.setText(selected.name);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        root.addView(name);

        AlarmToneWave wave = new AlarmToneWave(activity, selected.file, duration, theme);
        LinearLayout.LayoutParams wl = new LinearLayout.LayoutParams(-1, Math.round(96 * density));
        wl.setMargins(0, Math.round(8 * density), 0, Math.round(8 * density));
        root.addView(wave, wl);

        TextView span = new TextView(activity);
        span.setGravity(Gravity.CENTER);
        span.setTextSize(15);
        root.addView(span);
        TextView startText = new TextView(activity), endText = new TextView(activity);
        final List<Button> nudges = new ArrayList<>();
        final boolean[] uploading = {false}, dismissed = {false};
        final MediaPlayer[] playing = {null};
        final AlertDialog[] box = {null};
        final TextView status = new TextView(activity);
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, Math.round(8 * density), 0, 0);
        status.setVisibility(View.GONE);

        Runnable stop = () -> {
            if (playing[0] != null) { playing[0].release(); playing[0] = null; }
            wave.setPlayhead(-1);
            if (box[0] != null && box[0].getButton(AlertDialog.BUTTON_NEUTRAL) != null)
                box[0].getButton(AlertDialog.BUTTON_NEUTRAL).setText(Tx.t("CK_TONE_PREVIEW"));
        };
        Runnable draw = () -> {
            wave.setPart(part[0], part[1]);
            startText.setText(time(part[0]));
            endText.setText(time(part[1]));
            span.setText(Tx.t("CK_TONE_SPAN", time(part[1] - part[0])));
        };
        /** every move of a handle (drag or nudge) comes here: the new part, the preview stopped */
        java.util.function.Consumer<long[]> apply = r -> {
            stop.run();
            part[0] = r[0];
            part[1] = r[1];
            draw.run();
        };
        draw.run();
        wave.setListener(new AlarmToneWave.Listener() {
            public void onGrab() { stop.run(); }
            public void onMove(boolean start, long ms) {
                if (uploading[0]) return;
                apply.accept(start ? AlarmToneRange.moveStart(duration, part[0], part[1], ms) : AlarmToneRange.moveEnd(duration, part[0], part[1], ms));
            }
        });

        String[][] rows = {{Tx.t("CK_TONE_FROM"), "start"}, {Tx.t("CK_TONE_TO"), "end"}};   // Tx.t with the literal id: tools/i18n_test.mjs finds a row's use that way
        for (String[] row : rows) {
            final boolean isStart = row[1].equals("start");
            TextView label = new TextView(activity);
            label.setText(row[0]);
            label.setMinWidth(Math.round(48 * density));
            TextView value = isStart ? startText : endText;
            value.setGravity(Gravity.CENTER);
            value.setTextSize(18);
            LinearLayout line = new LinearLayout(activity);
            line.setOrientation(LinearLayout.HORIZONTAL);
            line.setGravity(Gravity.CENTER_VERTICAL);
            Button less = nudge(activity, "\u22120.1", row[0] + " \u22120.1 s", main, () -> {
                if (!uploading[0]) apply.accept(isStart ? AlarmToneRange.nudgeStart(duration, part[0], part[1], -1) : AlarmToneRange.nudgeEnd(duration, part[0], part[1], -1));
            });
            Button more = nudge(activity, "+0.1", row[0] + " +0.1 s", main, () -> {
                if (!uploading[0]) apply.accept(isStart ? AlarmToneRange.nudgeStart(duration, part[0], part[1], 1) : AlarmToneRange.nudgeEnd(duration, part[0], part[1], 1));
            });
            nudges.add(less);
            nudges.add(more);
            line.addView(label);
            line.addView(less);
            line.addView(value, new LinearLayout.LayoutParams(0, -2, 1f));
            line.addView(more);
            root.addView(line);
        }
        root.addView(status, new LinearLayout.LayoutParams(-1, -2));

        AlertDialog dialog = new AlertDialog.Builder(activity).setTitle(Tx.t("CK_TONE"))
                .setView(root).setNegativeButton(android.R.string.cancel, null)
                .setNeutralButton(Tx.t("CK_TONE_PREVIEW"), null).setPositiveButton(android.R.string.ok, null).create();
        box[0] = dialog;
        dialog.setOnDismissListener(d -> { dismissed[0] = true; stop.run(); if (!uploading[0]) selected.file.delete(); });
        dialog.setOnShowListener(d -> {
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> {
                if (playing[0] != null) { stop.run(); return; }   // the button is 정지 while it plays
                final long a = part[0], b = part[1];
                if (!AlarmToneRange.valid(duration, a, b)) {
                    android.widget.Toast.makeText(activity, Tx.t("CK_TONE_RANGE"), android.widget.Toast.LENGTH_LONG).show(); return;
                }
                if (AlarmRing.ringing()) {   // a ringing alarm is never played over
                    android.widget.Toast.makeText(activity, Tx.t("CK_TONE_RANGE"), android.widget.Toast.LENGTH_LONG).show(); return;
                }
                stop.run();
                status.setVisibility(View.GONE);   // an old failure must not stay over a preview that plays
                try {
                    MediaPlayer p = new MediaPlayer();
                    playing[0] = p;
                    p.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build());
                    p.setDataSource(selected.file.getAbsolutePath());
                    p.setOnPreparedListener(player -> {
                        if (playing[0] != player || AlarmRing.ringing()) { stop.run(); return; }
                        player.setOnSeekCompleteListener(seeked -> {
                            if (playing[0] != seeked || AlarmRing.ringing()) { stop.run(); return; }
                            seeked.start();
                            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setText(Tx.t("CK_TONE_STOP"));
                            final long deadline = android.os.SystemClock.elapsedRealtime() + b - a;
                            Runnable tick = new Runnable() { public void run() {
                                if (playing[0] != player) return;
                                long at;
                                try { at = player.getCurrentPosition(); } catch (RuntimeException e) { stop.run(); return; }
                                if (AlarmRing.ringing() || android.os.SystemClock.elapsedRealtime() >= deadline || at >= b || !player.isPlaying()) { stop.run(); return; }
                                wave.setPlayhead(at);
                                main.postDelayed(this, 50);
                            }};
                            main.post(tick);
                        });
                        player.seekTo(a, MediaPlayer.SEEK_CLOSEST);   // the exact start (seekTo(int) lands on the sync frame before it); API 26, minSdk is 29
                    });
                    p.setOnCompletionListener(player -> stop.run());
                    p.setOnErrorListener((player, what, extra) -> {
                        if (playing[0] != player) return true;
                        stop.run();
                        status.setText(Tx.t("CK_TONE_FAILED"));
                        status.setTextColor(theme.bad);
                        status.setVisibility(View.VISIBLE);
                        return true;
                    });
                    p.prepareAsync();
                } catch (Exception e) {
                    stop.run();
                    status.setText(Tx.t("CK_TONE_FAILED"));
                    status.setTextColor(theme.bad);
                    status.setVisibility(View.VISIBLE);
                }
            });
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
                final long a = part[0], b = part[1];
                if (!AlarmToneRange.valid(duration, a, b)) {
                    android.widget.Toast.makeText(activity, Tx.t("CK_TONE_RANGE"), android.widget.Toast.LENGTH_LONG).show(); return;
                }
                stop.run(); uploading[0] = true;
                dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
                dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setEnabled(false);   // a preview would hide 올리는 중…
                for (Button n : nudges) n.setEnabled(false);
                status.setText(Tx.t("CK_TONE_UPLOADING"));
                status.setTextColor(startText.getTextColors());
                status.setVisibility(View.VISIBLE);
                new Thread(() -> {
                    boolean ok = false;
                    String stored = selected.name;
                    try {
                        stored = AlarmToneUpload.upload(activity.getApplicationContext(), owner, selected);
                        AlarmToneCache.adopt(activity.getApplicationContext(), owner, selected.file, selected.key);
                        ok = true;
                    } catch (Exception ignored) { }
                    final boolean uploaded = ok;
                    final String storedName = stored;
                    main.post(() -> {
                        uploading[0] = false;
                        if (!uploaded || dismissed[0] || activity.isFinishing() || activity.isDestroyed() || !Account.owns(activity, owner)) {
                            if (dialog.isShowing()) {   // the failure stays in the dialog, where the user is looking
                                dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true);
                                dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setEnabled(true);
                                for (Button n : nudges) n.setEnabled(true);
                                status.setText(Tx.t("CK_TONE_FAILED"));
                                status.setTextColor(theme.bad);
                                status.setVisibility(View.VISIBLE);
                            } else selected.file.delete();
                            return;
                        }
                        try {
                            JSONObject tone = new JSONObject().put("k", selected.key).put("n", storedName).put("s", a).put("e", b);
                            activity.patchTone(item, new JSONObject().put("tone", tone), owner);
                        } catch (Exception ignored) { }
                        dialog.dismiss();
                    });
                }, "aimon-tone-upload").start();
            });
        });
        dialog.show();
    }
}
