package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.Toast;

/* 클립보드 보내기 on the phone (docs/SERVER.md "Handoff"; the PC's side is aimon_handoff.c). Two ways in, both to the PC:
   the 파일 보내기 card's 클립보드 보내기 (ParcelActivity, 2026-12-13; before that the 메모 sheet's tool, and the bubble's item before that; a transparent activity: Android 10+ lets only the app in front read the clipboard, so this
   one comes to the front for a moment and reads it once it has the focus), and the share sheet's 클립보드로 (the shared text
   itself, no clipboard read). Nothing is ever sent on every copy: only here, on a tap. Handoff.sendClip does the sending (the
   relay for a short text, a parcel for a long one or a picture) and finishes the activity. */
public final class ClipActivity extends Activity {
    private static final String READ = "com.kiiwoom8.aimon.CLIP_READ";
    private boolean done;

    /** the 파일 보내기 card's button (ParcelActivity.bagMenu): reads the clipboard in front */
    static void start(Context c) {
        c.startActivity(new Intent(c, ClipActivity.class).setAction(READ).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (!Account.signedIn(this) || !Handoff.moduleOn(this, "clip")) {
            Toast.makeText(getApplicationContext(), Account.signedIn(this) ? Tx.t("CLIP_OFF") : Tx.t("A_LOGIN"), Toast.LENGTH_LONG).show();
            done = true;
            finish();
            return;
        }
        Intent in = getIntent();
        if (in != null && Intent.ACTION_SEND.equals(in.getAction())) {   // Share -> 클립보드로: the shared text, no clipboard read
            done = true;
            CharSequence shared = in.getCharSequenceExtra(Intent.EXTRA_TEXT);
            Handoff.sendClip(this, shared == null ? "" : shared.toString(), null);
        }
    }

    /** the clipboard may be read only now: this window is the one in front */
    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (!focus || done) return;
        done = true;
        String text = "";
        Uri image = null;
        try {
            ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
            if (clip != null && clip.getItemCount() > 0) {
                ClipData.Item item = clip.getItemAt(0);
                CharSequence t = item.getText();
                if (t != null) text = t.toString();
                Uri u = item.getUri();
                if (text.trim().isEmpty() && u != null && "content".equals(u.getScheme())) {
                    String type = getContentResolver().getType(u);
                    if (type != null && type.startsWith("image/")) image = u;
                }
            }
        } catch (RuntimeException ignored) {
            // the clipboard refused: nothing to send
        }
        Handoff.sendClip(this, text, image);
    }
}
