package com.kiiwoom8.aimon;

import android.app.AlertDialog;
import android.media.AudioAttributes;
import android.media.MediaPlayer;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import org.json.JSONObject;

import java.util.Locale;

/** Local preview and selected range; server calls run off the UI thread. */
final class AlarmToneEditor {
    private static String time(long ms) { return String.format(Locale.ROOT, "%d:%02d.%d", ms / 60000, (ms / 1000) % 60, (ms / 100) % 10); }
    private static long parse(String value) {
        try {
            String[] parts = value.trim().split(":", -1);
            if (parts.length != 2) return -1;
            long minutes = Long.parseLong(parts[0]);
            double seconds = Double.parseDouble(parts[1]);
            if (minutes < 0 || seconds < 0 || seconds >= 60 || !Double.isFinite(seconds) || minutes > 1000000) return -1;
            return minutes * 60000L + Math.round(seconds * 1000);
        } catch (RuntimeException e) { return -1; }
    }

    static void show(ClockActivity activity, Alarms.Item item, AlarmToneUpload.Selected selected, Account.Id owner) {
        Handler main = new Handler(Looper.getMainLooper());
        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (16 * activity.getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, 0);
        TextView name = new TextView(activity);
        name.setText(selected.name);
        root.addView(name);
        root.addView(new AlarmToneWave(activity, selected.file, selected.duration), new LinearLayout.LayoutParams(-1, pad * 3));
        EditText start = new EditText(activity), end = new EditText(activity);
        start.setSingleLine(true); end.setSingleLine(true);
        start.setInputType(InputType.TYPE_CLASS_TEXT); end.setInputType(InputType.TYPE_CLASS_TEXT);
        start.setHint(Tx.t("CK_TONE_START")); end.setHint(Tx.t("CK_TONE_END"));
        start.setText(time(0)); end.setText(time(Math.min(selected.duration, 180000L)));
        root.addView(start); root.addView(end);
        SeekBar first = new SeekBar(activity), last = new SeekBar(activity);
        first.setMax(1000); last.setMax(1000);
        last.setProgress((int) Math.min(1000, 1000L * Math.min(selected.duration, 180000L) / selected.duration));
        first.setContentDescription(Tx.t("CK_TONE_START")); last.setContentDescription(Tx.t("CK_TONE_END"));
        root.addView(first); root.addView(last);
        first.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar bar, int progress, boolean fromUser) {
                if (!fromUser) return;
                long a = selected.duration * progress / 1000L, b = parse(end.getText().toString());
                start.setText(time(a));
                if (b >= 0 && b - a > 180000L) {   // a part is at most three minutes: the other handle follows
                    end.setText(time(a + 180000L));
                    last.setProgress((int) Math.min(1000L, (a + 180000L) * 1000L / selected.duration));
                }
            }
            public void onStartTrackingTouch(SeekBar bar) { }
            public void onStopTrackingTouch(SeekBar bar) { }
        });
        last.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar bar, int progress, boolean fromUser) {
                if (!fromUser) return;
                long b = selected.duration * progress / 1000L, a = parse(start.getText().toString());
                end.setText(time(b));
                if (a >= 0 && b - a > 180000L) {
                    start.setText(time(b - 180000L));
                    first.setProgress((int) Math.max(0L, (b - 180000L) * 1000L / selected.duration));
                }
            }
            public void onStartTrackingTouch(SeekBar bar) { }
            public void onStopTrackingTouch(SeekBar bar) { }
        });
        final MediaPlayer[] playing = {null};
        final boolean[] uploading = {false}, dismissed = {false};
        Runnable stop = () -> {
            if (playing[0] != null) { playing[0].release(); playing[0] = null; }
        };
        AlertDialog dialog = new AlertDialog.Builder(activity).setTitle(Tx.t("CK_TONE"))
                .setView(root).setNegativeButton(android.R.string.cancel, null)
                .setNeutralButton(Tx.t("CK_TONE_PREVIEW"), null).setPositiveButton(android.R.string.ok, null).create();
        dialog.setOnDismissListener(d -> { dismissed[0] = true; stop.run(); if (!uploading[0]) selected.file.delete(); });
        dialog.setOnShowListener(d -> {
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> {
                long a = parse(start.getText().toString()), b = parse(end.getText().toString());
                if (a < 0 || b <= a || b > selected.duration || b - a > 180000 || AlarmRing.ringing()) {
                    android.widget.Toast.makeText(activity, Tx.t("CK_TONE_RANGE"), android.widget.Toast.LENGTH_LONG).show(); return;
                }
                stop.run();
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
                        final long deadline = android.os.SystemClock.elapsedRealtime() + b - a;
                        Runnable guard = new Runnable() { public void run() {
                            if (playing[0] != player) return;
                            if (AlarmRing.ringing() || android.os.SystemClock.elapsedRealtime() >= deadline || !player.isPlaying()) { stop.run(); return; }
                            main.postDelayed(this, 100);
                        }};
                        main.postDelayed(guard, 100);
                        });
                        player.seekTo((int) Math.min(Integer.MAX_VALUE, a));
                    });
                    p.setOnCompletionListener(player -> stop.run());
                    p.prepareAsync();
                } catch (Exception e) { stop.run(); android.widget.Toast.makeText(activity, Tx.t("CK_TONE_FAILED"), android.widget.Toast.LENGTH_LONG).show(); }
            });
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
                long a = parse(start.getText().toString()), b = parse(end.getText().toString());
                if (a < 0 || b <= a || b > selected.duration || b - a > 180000) {
                    android.widget.Toast.makeText(activity, Tx.t("CK_TONE_RANGE"), android.widget.Toast.LENGTH_LONG).show(); return;
                }
                stop.run(); uploading[0] = true;
                dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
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
                            if (dialog.isShowing()) { dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true); android.widget.Toast.makeText(activity, Tx.t("CK_TONE_FAILED"), android.widget.Toast.LENGTH_LONG).show(); }
                            else selected.file.delete();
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
