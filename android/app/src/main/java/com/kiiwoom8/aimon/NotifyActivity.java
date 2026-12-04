package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Typeface;
import android.os.Bundle;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/* 알림 보기 on the phone (docs/SERVER.md "Handoff"; the page's module card opens it through AimonApp.notifSetup). Step 1, before
   anything is read: the prominent disclosure Google Play asks for (what is read, what is sent, where it goes, what is never
   read) with 동의하고 계속 / 취소. Accepting opens Android's own "notification access" screen. Step 2: the apps whose
   notifications go to the PC, chosen here (none chosen = nothing is sent). The module's switch on the web page follows
   when the consent and the access are both there (MainActivity's state: notifReady). */
public final class NotifyActivity extends Activity {
    private final Set<String> chosen = new HashSet<>();
    private LinearLayout root;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        setTitle(Tx.t("NOTIF_TITLE"));
        chosen.addAll(NotifyMirror.apps(this));
        ScrollView scroll = new ScrollView(this);
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(20);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);
        setContentView(scroll);
    }

    @Override protected void onResume() {
        super.onResume();
        render();
    }

    @Override protected void onPause() {
        NotifyMirror.setApps(this, chosen);   // the list is kept as the user leaves
        super.onPause();
    }

    private int dp(int v) { return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics())); }

    private TextView text(String s, float sp, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(6), 0, dp(6));
        return t;
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(8);
        root.addView(b, p);
        return b;
    }

    private void render() {
        root.removeAllViews();
        if (!NotifyMirror.consent(this)) {   // step 1: the disclosure, before Android's screen
            root.addView(text(Tx.t("NOTIF_TITLE"), 20, true));
            root.addView(text(Tx.t("NOTIF_DISCLOSURE"), 15, false));
            button(Tx.t("NOTIF_AGREE"), v -> {
                NotifyMirror.setConsent(this, true);
                openAccess();
            });
            button(Tx.t("NOTIF_CANCEL"), v -> finish());
            return;
        }
        boolean access = NotifyMirror.access(this);
        root.addView(text(Tx.t("NOTIF_TITLE"), 20, true));
        root.addView(text(access ? Tx.t("NOTIF_ACCESS_ON") : Tx.t("NOTIF_ACCESS_OFF"), 15, true));
        if (!access) {
            root.addView(text(Tx.t("NOTIF_NEED_ACCESS"), 14, false));
            button(Tx.t("NOTIF_OPEN_SETTINGS"), v -> openAccess());
        }
        root.addView(text(Tx.t("NOTIF_APPS"), 15, true));
        root.addView(text(Tx.t("NOTIF_APPS_NOTE"), 13, false));
        PackageManager pm = getPackageManager();
        Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
        List<String[]> apps = new ArrayList<>();   // {label, package}
        Set<String> seen = new HashSet<>();
        for (ResolveInfo ri : pm.queryIntentActivities(main, 0)) {
            String pkg = ri.activityInfo.packageName;
            if (pkg.equals(getPackageName()) || !seen.add(pkg)) continue;
            apps.add(new String[]{String.valueOf(ri.loadLabel(pm)), pkg});
        }
        Collections.sort(apps, (a, b) -> a[0].compareToIgnoreCase(b[0]));
        for (final String[] a : apps) {
            CheckBox box = new CheckBox(this);
            box.setText(a[0]);
            box.setChecked(chosen.contains(a[1]));
            box.setGravity(Gravity.CENTER_VERTICAL);
            box.setOnCheckedChangeListener((v, on) -> {
                if (on) chosen.add(a[1]); else chosen.remove(a[1]);
                NotifyMirror.setApps(this, chosen);
            });
            root.addView(box);
        }
        button(Tx.t("NOTIF_DONE"), v -> finish());
    }

    /** Android's own screen for notification access; Aimon is in its list once the service is declared */
    private void openAccess() {
        if (NotifyMirror.access(this)) { render(); return; }
        try {
            startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));
        } catch (RuntimeException e) {   // a phone without that screen: the app's own details
            try { startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.parse("package:" + getPackageName()))); }
            catch (RuntimeException ignored) { /* nothing to open */ }
        }
    }
}
