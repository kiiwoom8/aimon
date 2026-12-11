package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.Toast;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* 이 페이지 추가 on the phone (the PC bubble's item of the same name). A phone browser does not tell other apps which page is
   open, and Aimon does not read the screen to find out; so the page's address comes the two ways Android allows without
   that: Share -> 아이몬 바로가기에 추가 (ShareActivity, the page itself), and this item of the bubble, which adds the address
   you copied (the browser's address bar, a long press, 복사). Android 10+ lets only the app in front read the clipboard, so
   this transparent activity comes to the front for a moment and reads it once it has the focus (the same as ClipActivity); it
   reads it only on this tap, never on a copy. A copied text with no web address says how to copy one. The page goes into the
   account's list through Links.add: no limit on how many. */
public final class AddPageActivity extends Activity {
    private static final Pattern WEB = Pattern.compile("https?://\\S+", Pattern.CASE_INSENSITIVE);
    private boolean done;

    /** the bubble's item (TailmonService.bubbleHost) */
    static void start(Context c) {
        c.startActivity(new Intent(c, AddPageActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (!Account.signedIn(this) || Account.modules(this).optInt("shortcuts", 1) == 0) {
            Toast.makeText(getApplicationContext(), Account.signedIn(this) ? Tx.t("S_MODULE_OFF") : Tx.t("A_LOGIN"), Toast.LENGTH_LONG).show();
            done = true;
            finish();
        }
    }

    /** the clipboard may be read only now: this window is the one in front */
    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (!focus || done) return;
        done = true;
        String text = "";
        try {
            ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
            if (clip != null && clip.getItemCount() > 0) {
                CharSequence t = clip.getItemAt(0).getText();
                if (t != null) text = t.toString();
            }
        } catch (RuntimeException ignored) {
            // the clipboard refused: nothing to add
        }
        final Context app = getApplicationContext();
        Matcher m = WEB.matcher(text);
        Uri url = m.find() ? ShortcutsActivity.target(m.group()) : null;
        finish();
        if (url == null) {
            Toast.makeText(app, Tx.t("AP_NO_URL"), Toast.LENGTH_LONG).show();
            return;
        }
        final String label = ShareActivity.label(null, url), target = url.toString();
        new Thread(() -> ShareActivity.addWeb(app, label, target), "aimon-addpage").start();
    }
}
