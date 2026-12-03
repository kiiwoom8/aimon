package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.widget.Toast;

import androidx.core.content.ContextCompat;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;

/* Sending a file from this phone (docs/SERVER.md "Parcels"): Android's share sheet (Share -> 아이몬으로 보내기: one or
   several files) and the bubble's 파일 보내기 (the system picker; a service cannot get a result, so this activity asks).
   It collects up to ten files, asks `whoami` for the other devices of the account (none: a toast; one from the bubble's picker:
   it goes to that one; otherwise a list, so a share started by another app never sends without a tap), then hands the files to TailmonService, which sends them one after another with the pet carrying the
   last one. The files go to the service in a ClipData with the read grant, so the service may read them after this
   activity has finished. Only content addresses are taken (a file: address could be this app's own files). */
public final class ParcelActivity extends Activity {
    private static final String PICK = "com.kiiwoom8.aimon.PARCEL_PICK";
    private static final int PICKED = 41;

    private final ArrayList<Uri> uris = new ArrayList<>();
    private boolean tooMany;
    private boolean picked;   // the bubble's picker (this app's own way in): one other device takes the files without asking
    private AlertDialog dialog;

    /** the bubble's 파일 보내기: the system picker, then the same way on as a share */
    static void pick(Context c) {
        c.startActivity(new Intent(c, ParcelActivity.class).setAction(PICK).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (!TailmonService.enabled(this) || !Account.signedIn(this) || !Settings.canDrawOverlays(this)) {
            Toast.makeText(getApplicationContext(), Tx.t("P_NEED"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        Intent in = getIntent();
        String action = in == null ? null : in.getAction();
        if (PICK.equals(action)) {
            picked = true;
            if (state != null) return;   // recreated while the picker was up: its result still comes
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                    .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
            try {
                startActivityForResult(pick, PICKED);
            } catch (ActivityNotFoundException e) {
                Toast.makeText(getApplicationContext(), Tx.t("P_NONE"), Toast.LENGTH_LONG).show();
                finish();
            }
            return;
        }
        if (Intent.ACTION_SEND.equals(action) || Intent.ACTION_SEND_MULTIPLE.equals(action)) {
            fromShare(in);
            go();
            return;
        }
        finish();
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICKED || result != RESULT_OK || data == null) { finish(); return; }
        add(data.getData());
        ClipData clip = data.getClipData();
        for (int i = 0; clip != null && i < clip.getItemCount(); i++) add(clip.getItemAt(i).getUri());
        go();
    }

    @Override protected void onDestroy() {
        if (dialog != null) { dialog.dismiss(); dialog = null; }
        super.onDestroy();
    }

    private void add(Uri u) {
        if (!Parcels.readable(u) || uris.contains(u)) return;
        if (uris.size() >= Parcels.MAX_FILES) { tooMany = true; return; }
        uris.add(u);
    }

    @SuppressWarnings("deprecation")
    private void fromShare(Intent in) {
        try {
            if (Intent.ACTION_SEND.equals(in.getAction())) {
                Uri one = Build.VERSION.SDK_INT >= 33 ? in.getParcelableExtra(Intent.EXTRA_STREAM, Uri.class)
                        : (Uri) in.getParcelableExtra(Intent.EXTRA_STREAM);
                add(one);
            } else {
                ArrayList<Uri> many = Build.VERSION.SDK_INT >= 33 ? in.<Uri>getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri.class)
                        : in.<Uri>getParcelableArrayListExtra(Intent.EXTRA_STREAM);
                if (many != null) for (Uri u : many) add(u);
            }
        } catch (RuntimeException ignored) {
            // an extra that is not a Uri: the clip below may still have the files
        }
        ClipData clip = in.getClipData();
        for (int i = 0; uris.isEmpty() && clip != null && i < clip.getItemCount(); i++) add(clip.getItemAt(i).getUri());
    }

    /** the files are known: pick the receiving device, then start the sending */
    private void go() {
        if (uris.isEmpty()) {
            Toast.makeText(getApplicationContext(), Tx.t("P_NONE"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        if (tooMany) Toast.makeText(getApplicationContext(), Tx.t("P_MAX", Parcels.MAX_FILES), Toast.LENGTH_LONG).show();
        final Context app = getApplicationContext();
        final Handler main = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            final ArrayList<String[]> others = new ArrayList<>();   // {device, label}
            String failed = null;
            try {
                Account.Id id = Account.ensure(app);
                JSONObject who = Account.request(app, id, "whoami", new JSONArray(), 30000);
                JSONArray devices = who.optJSONArray("devices");
                for (int i = 0; devices != null && i < devices.length(); i++) {
                    JSONObject d = devices.optJSONObject(i);
                    if (d == null || d.optBoolean("me") || d.optString("device").isEmpty() || d.optString("device").equals(id.device))
                        continue;
                    String name = d.optString("name");
                    others.add(new String[]{d.optString("device"),
                            "pc".equals(d.optString("kind")) ? Tx.t("P_DEV_PC", name) : Tx.t("P_DEV_PHONE", name)});
                }
            } catch (Exception e) {
                failed = Parcels.reason(e);
            }
            final String error = failed;
            main.post(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (error != null) { Toast.makeText(app, error, Toast.LENGTH_LONG).show(); finish(); }
                else if (others.isEmpty()) { Toast.makeText(app, Tx.t("P_NO_DEVICE"), Toast.LENGTH_LONG).show(); finish(); }
                else if (others.size() == 1 && picked) send(others.get(0)[0]);
                else choose(others);   // a share always asks, even with one device: another app may start this activity
            });
        }, "aimon-parcel-who").start();
    }

    private void choose(ArrayList<String[]> others) {
        final String[] labels = new String[others.size()];
        for (int i = 0; i < labels.length; i++) labels[i] = others.get(i)[1];
        dialog = new AlertDialog.Builder(this, android.R.style.Theme_Material_Light_Dialog_Alert)
                .setTitle(Tx.t("P_PICK"))
                .setItems(labels, (d, which) -> send(others.get(which)[0]))
                .setOnCancelListener(d -> finish())
                .create();
        dialog.show();
    }

    /** hands the files to the service (it reads them with this grant until it stops) and goes */
    private void send(String device) {
        ClipData clip = ClipData.newRawUri("", uris.get(0));
        for (int i = 1; i < uris.size(); i++) clip.addItem(new ClipData.Item(uris.get(i)));
        Intent go = new Intent(this, TailmonService.class).setAction(TailmonService.PARCEL)
                .putExtra("to", device).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        go.setClipData(clip);   // returns void: not in the chain
        ContextCompat.startForegroundService(this, go);
        finish();
    }
}
