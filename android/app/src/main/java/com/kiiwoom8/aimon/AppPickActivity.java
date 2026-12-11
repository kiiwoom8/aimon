package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.drawable.Drawable;
import android.os.Bundle;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import android.widget.Toast;

import java.text.Collator;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;

/* 앱 추가: the apps of this phone (the ones with a launcher icon) as a list with a search; a tap puts one into the account's
   바로가기 as an `app` shortcut with its own icon (Links.add: the package name, the icon cut from the package manager and kept
   on the account). A phone's apps are invisible on a PC (server/Links.js: only an Android device adds or shows kind `app`).
   Opened from the web editor's 앱 추가 (MainActivity's AimonApp.pickApp) and the shortcut list. The list is read on a thread
   (hundreds of apps) and the picked app is added in the background; the activity closes at once with a toast. */
public final class AppPickActivity extends Activity {
    private static final class App {
        final String pkg, label;
        final Drawable icon;
        boolean added;
        App(String pkg, String label, Drawable icon) { this.pkg = pkg; this.label = label; this.icon = icon; }
    }

    private final ArrayList<App> all = new ArrayList<>(), shown = new ArrayList<>();
    private BaseAdapter adapter;
    private TextView info;
    private String query = "";

    /** the web editor's button: the list comes to the front */
    static void start(Context c) {
        c.startActivity(new Intent(c, AppPickActivity.class).addFlags(c instanceof Activity ? 0 : Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        setTitle(Tx.t("AP_TITLE")); setFinishOnTouchOutside(true);
        if (!Account.signedIn(this)) {
            Toast.makeText(getApplicationContext(), Tx.t("A_LOGIN"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        if (Account.modules(this).optInt("shortcuts", 1) == 0) {
            Toast.makeText(getApplicationContext(), Tx.t("S_MODULE_OFF"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        float d = getResources().getDisplayMetrics().density;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(Math.round(16 * d), Math.round(8 * d), Math.round(16 * d), Math.round(8 * d));
        EditText search = new EditText(this);
        search.setHint(Tx.t("AP_SEARCH")); search.setSingleLine(true);
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) { query = s.toString().trim(); narrow(); }
        });
        root.addView(search);
        info = new TextView(this);
        info.setText(Tx.t("SH_LOADING"));
        info.setPadding(0, Math.round(6 * d), 0, Math.round(6 * d));
        root.addView(info);
        ListView list = new ListView(this);
        adapter = new BaseAdapter() {
            @Override public int getCount() { return shown.size(); }
            @Override public Object getItem(int i) { return shown.get(i); }
            @Override public long getItemId(int i) { return i; }
            @Override public View getView(int i, View v, ViewGroup parent) {
                App a = shown.get(i);
                LinearLayout row = new LinearLayout(AppPickActivity.this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                int p = Math.round(8 * d);
                row.setPadding(0, p, 0, p);
                ImageView image = new ImageView(AppPickActivity.this);
                image.setImageDrawable(a.icon);
                row.addView(image, new LinearLayout.LayoutParams(Math.round(40 * d), Math.round(40 * d)));
                TextView name = new TextView(AppPickActivity.this);
                name.setText(a.added ? a.label + "  ✓" : a.label);
                name.setTextSize(16);
                LinearLayout.LayoutParams np = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
                np.leftMargin = Math.round(12 * d);
                row.addView(name, np);
                return row;
            }
        };
        list.setAdapter(adapter);
        list.setOnItemClickListener((parent, view, i, id) -> pick(shown.get(i)));
        root.addView(list, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);
        final Context app = getApplicationContext();
        new Thread(() -> {
            ArrayList<App> found = new ArrayList<>();
            PackageManager pm = getPackageManager();
            HashSet<String> have = new HashSet<>();
            for (Links.Item it : Links.state(app).items) if (it.app()) have.add(it.target);
            Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
            HashSet<String> seen = new HashSet<>();
            for (ResolveInfo r : pm.queryIntentActivities(main, 0)) {
                String pkg = r.activityInfo.packageName;
                if (pkg.equals(getPackageName()) || !seen.add(pkg)) continue;
                App a = new App(pkg, String.valueOf(r.loadLabel(pm)), r.loadIcon(pm));
                a.added = have.contains(pkg);
                found.add(a);
            }
            final Collator collator = Collator.getInstance(Locale.getDefault());
            Collections.sort(found, (x, y) -> collator.compare(x.label, y.label));
            runOnUiThread(() -> {
                if (isDestroyed() || isFinishing()) return;
                all.clear(); all.addAll(found);
                narrow();
            });
        }, "aimon-apps").start();
    }

    private void narrow() {
        shown.clear();
        for (App a : all)
            if (query.isEmpty() || a.label.toLowerCase(Locale.getDefault()).contains(query.toLowerCase(Locale.getDefault()))
                    || Links.initials(a.label).contains(Links.initials(query)) || a.pkg.contains(query.toLowerCase(Locale.ROOT)))
                shown.add(a);
        info.setText(shown.isEmpty() ? Tx.t("SH_NONE") : Tx.t("AP_COUNT", shown.size()));
        adapter.notifyDataSetChanged();
    }

    private void pick(App a) {
        if (a.added) { Toast.makeText(getApplicationContext(), Tx.t("AP_DUP", a.label), Toast.LENGTH_SHORT).show(); return; }
        final Context app = getApplicationContext();
        final String label = a.label;
        final String png = Links.iconPng(a.icon);
        Links.add(app, label, "app", a.pkg, png, message -> Toast.makeText(app, message.isEmpty() ? Tx.t("AP_ADDED", label) : message, Toast.LENGTH_LONG).show());
        finish();
    }
}
