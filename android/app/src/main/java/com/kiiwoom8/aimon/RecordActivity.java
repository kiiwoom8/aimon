package com.kiiwoom8.aimon;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.media.projection.MediaProjectionManager;
import android.os.Bundle;
import java.util.ArrayList;
import android.widget.Toast;


/* The invisible front of a screen recording: mode choice (when the setting is "ask"; 음성만, sound only, is always among
   the choices), the microphone permission that AudioPlaybackCapture and the microphone need, and the system's screen-capture
   consent (only for the whole screen or the device's own sound), then it starts the ScreenRecorder service with the result. It has to be an Activity because both the permission and the consent come back through it. */
public class RecordActivity extends Activity {
    private static final int REQ_AUDIO = 1, REQ_CAPTURE = 2;
    private String mode = "ask";
    private int fps = 30;
    private boolean audio, mic;      // the device's own sound, the microphone
    private int micDb, kbps = 192;
    private String tracks = "mix";
    private boolean ns;
    private boolean started;      // the choice was made or the dialog is up: do not repeat after a recreate
    private static final int REQ_SNIP = 3;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        Tx.init(this);
        Intent in = getIntent();
        mode = in.getStringExtra(ScreenRecorder.EX_MODE);
        if (mode == null) mode = "ask";
        if (mode.equals("window")) mode = "screen";      // the phone has no windows: the whole screen
        fps = in.getIntExtra(ScreenRecorder.EX_FPS, 30);
        audio = in.getBooleanExtra(ScreenRecorder.EX_AUDIO, false);
        mic = in.getBooleanExtra(ScreenRecorder.EX_MIC, false);
        micDb = in.getIntExtra(ScreenRecorder.EX_MIC_GAIN, 0);
        kbps = in.getIntExtra(ScreenRecorder.EX_KBPS, 192);
        tracks = in.getStringExtra(ScreenRecorder.EX_TRACKS);
        ns = in.getBooleanExtra(ScreenRecorder.EX_NS, false);
        if (b != null) { finish(); return; }              // recreated by the system: the earlier flow is gone
        if (ScreenRecorder.recording()) { finish(); return; }
        if (in.getBooleanExtra(Snip.EX_SNIP, false)) {     // 캡처 when takeScreenshot is not there: the consent, then one frame
            snipConsent();
        } else if (in.getBooleanExtra(Snip.EX_MENU, false)) {
            menu();
        } else if (mode.equals("ask")) {
            ask();
        } else {
            proceed();
        }
    }

    /* The bubble's 화면 녹화: the configured recording choices, then 캡처 as on PC. */
    private void menu() {
        final ArrayList<String> labels = new ArrayList<>(), acts = new ArrayList<>();
        if (!mode.equals("aimon")) { labels.add(Tx.t("R_SCREEN")); acts.add("screen"); }
        if (mode.equals("ask") || mode.equals("aimon")) { labels.add(Tx.t("R_AIMON")); acts.add("aimon"); }
        labels.add(Tx.t("R_CAPTURE"));
        acts.add("snip");
        labels.add(Tx.t("R_AUDIO"));
        acts.add("audio");
        PetCard.show(this,
                Tx.t("R_TITLE"), null,
                labels.toArray(new String[0]), (d, which) -> {
                    String a = acts.get(which);
                    if (a.equals("snip")) {
                        if (Snip.quiet()) {          // takeScreenshot: this dialog is gone first, then she hides and the picture is taken
                            Snip.shoot(getApplicationContext());
                            finish();
                        } else {
                            snipConsent();
                        }
                    } else {
                        mode = a;
                        proceed();
                    }
                });
    }

    private void snipConsent() {
        if (started) return;
        started = true;
        if (!Snip.on(this)) { Toast.makeText(this, Tx.t("SR_OFF"), Toast.LENGTH_LONG).show(); finish(); return; }
        startActivityForResult(getSystemService(MediaProjectionManager.class).createScreenCaptureIntent(), REQ_SNIP);
    }

    private void ask() {
        final String[] items = {Tx.t("R_SCREEN"), Tx.t("R_AIMON"), Tx.t("R_AUDIO")};
        PetCard.show(this,
                Tx.t("R_TITLE"), null,
                items, (d, which) -> {
                    mode = which == 0 ? "screen" : which == 1 ? "aimon" : "audio";
                    proceed();
                });
    }

    private void proceed() {
        if (started) return;
        started = true;
        if (mode.equals("audio") && !audio && !mic) {               // 음성만 honours both switches (board #139): nothing to record
            Toast.makeText(this, Tx.t("R_VOICE_OFF"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        if ((audio || mic) && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_AUDIO);
            return;
        }
        consent();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        super.onRequestPermissionsResult(code, perms, results);
        if (code != REQ_AUDIO) return;
        if (results.length == 0 || results[0] != PackageManager.PERMISSION_GRANTED) {
            audio = false;
            mic = false;
            if (mode.equals("audio")) {                 // nothing left to record
                Toast.makeText(this, Tx.t("R_NO_VOICE"), Toast.LENGTH_LONG).show();
                finish();
                return;
            }
            Toast.makeText(this, Tx.t("R_NO_MIC"), Toast.LENGTH_SHORT).show();
        }
        consent();
    }

    private void consent() {
        if (!mode.equals("screen") && !audio) {          // nothing to capture from the system: no projection needed
            launch(0, null);
            return;
        }
        MediaProjectionManager mpm = getSystemService(MediaProjectionManager.class);
        startActivityForResult(mpm.createScreenCaptureIntent(), REQ_CAPTURE);
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        if (req == REQ_SNIP) {
            if (result == RESULT_OK && data != null) {
                startForegroundService(new Intent(this, SnipGrabService.class)
                        .putExtra(ScreenRecorder.EX_CODE, result).putExtra(ScreenRecorder.EX_DATA, data));
            } else {
                Toast.makeText(this, Tx.t("SN_CANCELED"), Toast.LENGTH_SHORT).show();
            }
            finish();
            return;
        }
        if (req != REQ_CAPTURE) return;
        if (result == RESULT_OK && data != null) {
            launch(result, data);
        } else {
            Toast.makeText(this, Tx.t("R_CANCELED"), Toast.LENGTH_SHORT).show();
            finish();
        }
    }

    private void launch(int code, Intent data) {
        Intent svc = new Intent(this, ScreenRecorder.class)
                .putExtra(ScreenRecorder.EX_MODE, mode)
                .putExtra(ScreenRecorder.EX_FPS, fps)
                .putExtra(ScreenRecorder.EX_AUDIO, audio && data != null)
                .putExtra(ScreenRecorder.EX_MIC, mic)
                .putExtra(ScreenRecorder.EX_MIC_GAIN, micDb)
                .putExtra(ScreenRecorder.EX_KBPS, kbps)
                .putExtra(ScreenRecorder.EX_TRACKS, tracks == null ? "mix" : tracks)
                .putExtra(ScreenRecorder.EX_NS, ns);
        if (data != null) svc.putExtra(ScreenRecorder.EX_CODE, code).putExtra(ScreenRecorder.EX_DATA, data);
        startForegroundService(svc);
        finish();
    }
}
