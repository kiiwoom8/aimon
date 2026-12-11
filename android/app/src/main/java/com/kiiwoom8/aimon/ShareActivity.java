package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* Share → "Aimon 바로가기에 추가": the phone's version of the PC bubble's 이 페이지 추가. The shared page goes into
   the account's 바로가기 (its title as the name) with no limit on how many (2026-12-11: it was the first empty of 30 slots), so
   it shows on every device. AddPageActivity is the bubble's way to the same. */
public final class ShareActivity extends Activity {
    private static final Pattern WEB = Pattern.compile("https?://\\S+", Pattern.CASE_INSENSITIVE);

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        Intent in = getIntent();
        if (Account.modules(this).optInt("shortcuts", 1) == 0) {   // the Shortcuts module is off: nothing is written to the slots
            Toast.makeText(getApplicationContext(), Tx.t("S_MODULE_OFF"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        String text = in == null ? null : in.getStringExtra(Intent.EXTRA_TEXT);
        Matcher m = WEB.matcher(text == null ? "" : text);
        Uri url = m.find() ? ShortcutsActivity.target(m.group()) : null;
        final Context app = getApplicationContext();
        if (url == null) {
            Toast.makeText(app, Tx.t("S_NO_URL"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        String title = in.getStringExtra(Intent.EXTRA_SUBJECT);
        if (title == null || title.trim().isEmpty()) title = in.getStringExtra(Intent.EXTRA_TITLE);
        final String label = label(title, url);
        final String target = url.toString();
        finish();
        new Thread(() -> addWeb(app, label, target), "aimon-share").start();
    }

    static String label(String title, Uri url) {
        String l = title == null ? "" : title.replace('|', ' ').replaceAll("\\s+", " ").trim();
        if (l.isEmpty()) l = url.getHost() == null ? url.toString() : url.getHost().replaceFirst("^www\\.", "");
        return l.length() > ShortcutsActivity.LABEL_MAX ? l.substring(0, ShortcutsActivity.LABEL_MAX).trim() : l;
    }

    /** puts a web address into the account's list (no limit on how many; Links.add) and says so in a toast; off the UI thread.
     *  An address the list already has is not added twice. */
    static void addWeb(Context c, String label, String target) {
        String said = null;
        try {
            Account.ensure(c);
            try { Links.sync(c); } catch (Exception ignored) { /* the cached list is enough for the check */ }
            for (Links.Item it : Links.state(c).items)
                if (!it.app() && target.equals(it.target)) { said = Tx.t("S_DUP2", it.label); break; }
        } catch (Exception e) { said = Account.message(e); }
        final String shown = said;
        final Context app = c.getApplicationContext();
        Handler main = new Handler(Looper.getMainLooper());
        if (shown != null) { main.post(() -> Toast.makeText(app, shown, Toast.LENGTH_LONG).show()); return; }
        Links.add(app, label, "web", target, "", message -> Toast.makeText(app, message.isEmpty() ? Tx.t("S_ADDED2", label) : message, Toast.LENGTH_LONG).show());
    }
}
