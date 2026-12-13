package com.kiiwoom8.aimon;

import android.app.Activity;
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
   An exported share target must not act without a tap (any installed app can start it with a file: 2026-12-04 lesson),
   so ACTION_SEND / ACTION_SEND_MULTIPLE first shows the file name(s) with [가방에 넣기] [취소] before any server call
   (whoami) or send; the bubble's 파일 보내기 stays tap-free because the picker itself is the user's tap. Once confirmed
   (or picked), it asks `whoami` whether the account has another device (none: a toast), then hands the files to
   TailmonService, which uploads them into the pet's bag: the device she is summoned to next gets them (Kim 2026-12-10).
   With files in the bag already, 파일 보내기 asks first: 파일 더 담기 / 가방 비우기; with the clip module ready it asks too and also offers 클립보드 보내기. The files go to the service in a
   ClipData with the read grant, so the service may read them after this activity has finished. Only content addresses
   are taken (a file: address could be this app's own files). */
public final class ParcelActivity extends Activity {
    private static final String PICK = "com.kiiwoom8.aimon.PARCEL_PICK";
    private static final int PICKED = 41;

    private final ArrayList<Uri> uris = new ArrayList<>();
    private boolean tooMany;
    private boolean picking;     // the system picker is up: a recreated activity waits for its result, no card again
    private android.app.Dialog dialog;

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
            picking = state != null && state.getBoolean("picking");
            if (picking) return;                                                   // recreated while the picker was up: its result still comes
            if (TailmonService.bagged(this) > 0 || canClip()) bagMenu();   // also when recreated: the dialog went with the old one
            else pickFiles();
            return;
        }
        if (Intent.ACTION_SEND.equals(action) || Intent.ACTION_SEND_MULTIPLE.equals(action)) {
            fromShare(in);
            confirmShare();
            return;
        }
        finish();
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("picking", picking);
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        picking = false;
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

    /** an exported share target never sends or calls the server without a tap: show the file name(s) first */
    private void confirmShare() {
        if (uris.isEmpty()) {
            Toast.makeText(getApplicationContext(), Tx.t("P_NONE"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        StringBuilder names = new StringBuilder();
        for (Uri u : uris) {
            if (names.length() > 0) names.append('\n');
            names.append(Parcels.displayName(this, u));
        }
        dialog = PetCard.show(this,
                Tx.t("B_PARCEL"), names.toString(), new String[]{Tx.t("P_BAG"), Tx.t("P_CANCEL")},
                (d, which) -> { if (which == 0) go(); else finish(); });
    }

    /** the files are known: into the bag, when the account has another device to carry them to */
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
            boolean found = false;
            String failed = null;
            try {
                Account.Id id = Account.ensure(app);
                JSONObject who = Account.request(app, id, "whoami", new JSONArray(), 30000);
                JSONArray devices = who.optJSONArray("devices");
                for (int i = 0; devices != null && i < devices.length(); i++) {
                    JSONObject d = devices.optJSONObject(i);
                    if (d == null || d.optBoolean("me") || d.optString("device").isEmpty() || d.optString("device").equals(id.device))
                        continue;
                    found = true;
                }
            } catch (Exception e) {
                failed = Parcels.reason(e);
            }
            final String error = failed != null ? failed : found ? null : Tx.t("P_NO_DEVICE");
            main.post(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (error != null) { Toast.makeText(app, error, Toast.LENGTH_LONG).show(); finish(); }
                else send();
            });
        }, "aimon-parcel-who").start();
    }

    private void pickFiles() {
        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        try {
            startActivityForResult(pick, PICKED);
            picking = true;
        } catch (ActivityNotFoundException e) {
            Toast.makeText(getApplicationContext(), Tx.t("P_NONE"), Toast.LENGTH_LONG).show();
            finish();
        }
    }

    /** 클립보드 보내기 is offered here (2026-12-13; it was the 메모 sheet's tool): the module is on and the account signed in */
    private boolean canClip() { return Account.signedIn(this) && Handoff.moduleOn(this, "clip"); }

    /** the bubble's 파일 보내기 card: with files in her bag, more of them or out with them; with the clip module ready,
     *  also 클립보드 보내기 (ClipActivity comes to the front on its own, so this one finishes) */
    private void bagMenu() {
        final boolean bag = TailmonService.bagged(this) > 0, clip = canClip();
        ArrayList<String> labels = new ArrayList<>();
        labels.add(bag ? Tx.t("P_MORE") : Tx.t("P_PICK"));
        if (clip) labels.add(Tx.t("NT_CLIP"));
        if (bag) labels.add(Tx.t("P_UNBAG"));
        dialog = PetCard.show(this,
                Tx.t("B_PARCEL"), null, labels.toArray(new String[0]), (d, which) -> {
                    if (which == 0) pickFiles();
                    else if (clip && which == 1) { ClipActivity.start(this); finish(); }
                    else unbag();
                });
    }

    private void unbag() {
        final Context app = getApplicationContext();
        TailmonService.unbagged = true;   // a send still running ends without a word
        new Thread(() -> {
            String say;
            try {
                Account.request(app, Account.ensure(app), "parcelUnbag", new JSONArray(), 30000);
                say = Tx.t("P_UNBAGGED");
            } catch (Exception e) {
                say = Parcels.reason(e);
            }
            final String shown = say;
            new Handler(Looper.getMainLooper()).post(() -> Toast.makeText(app, shown, Toast.LENGTH_SHORT).show());
        }, "aimon-parcel-unbag").start();
        finish();
    }

    /** hands the files to the service (it reads them with this grant until it stops) and goes */
    private void send() {
        ClipData clip = ClipData.newRawUri("", uris.get(0));
        for (int i = 1; i < uris.size(); i++) clip.addItem(new ClipData.Item(uris.get(i)));
        Intent go = new Intent(this, TailmonService.class).setAction(TailmonService.PARCEL)
                .putExtra("to", "bag").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        go.setClipData(clip);   // returns void: not in the chain
        ContextCompat.startForegroundService(this, go);
        finish();
    }
}
