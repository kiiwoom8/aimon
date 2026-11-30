package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.*;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.Bundle;
import android.widget.*;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.*;

public final class ShortcutsActivity extends Activity {
    private LinearLayout list;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        setTitle("바로가기"); setFinishOnTouchOutside(true);
        ScrollView scroll = new ScrollView(this);
        list = new LinearLayout(this); list.setOrientation(LinearLayout.VERTICAL);
        int padding = Math.round(16 * getResources().getDisplayMetrics().density);
        list.setPadding(padding, padding, padding, padding);
        scroll.addView(list); setContentView(scroll);
        render("불러오는 중…");
        new Thread(() -> {
            String message = "등록한 바로가기가 없어요. PC에서 바로가기를 추가하세요.";
            try {
                Account.Id id = Account.ensure(this);
                Account.storeSlots(this, id, Account.request(this, id, "get", new JSONArray().put("slots"), 30000));
            } catch (Exception e) { message = Account.message(e); }
            final String empty = message;
            runOnUiThread(() -> { if (!isDestroyed() && !isFinishing()) render(empty); });
        }, "aimon-shortcuts").start();
    }

    static Uri target(String raw) {
        String s = raw.trim();
        if ("claude".equalsIgnoreCase(s)) s = "https://claude.ai/";
        Uri uri = Uri.parse(s);
        String scheme = uri.getScheme();
        return ("https".equalsIgnoreCase(scheme) || "http".equalsIgnoreCase(scheme))
                && uri.getHost() != null && !uri.getHost().isEmpty() ? uri.normalizeScheme() : null;
    }

    private void render(String empty) {
        list.removeAllViews();
        JSONObject slots = null;
        try { slots = new JSONObject(Account.cache(this).getString("slots", "{}")); } catch (Exception ignored) {}
        for (int i = 1; slots != null && i <= 9; i++) {
            String value = slots.optString(Integer.toString(i), "");
            int sep = value.indexOf('|');
            if (sep < 0) continue;
            String label = value.substring(0, sep).trim();
            Uri url = target(value.substring(sep + 1));
            if (url == null || label.isEmpty()) continue;
            Button b = new Button(this); b.setAllCaps(false); b.setText(label);
            b.setOnClickListener(v -> openBrowser(url)); list.addView(b);
        }
        if (list.getChildCount() == 0) {
            TextView info = new TextView(this); info.setText(empty); list.addView(info);
        }
    }

    // Resolve a neutral web URL first so verified app links also open in a browser.
    private void openBrowser(Uri url) {
        Intent probe = new Intent(Intent.ACTION_VIEW, Uri.parse("https://example.invalid/"))
                .addCategory(Intent.CATEGORY_BROWSABLE);
        PackageManager pm = getPackageManager();
        ResolveInfo preferred = pm.resolveActivity(probe, PackageManager.MATCH_DEFAULT_ONLY);
        LinkedHashMap<String, Intent> browsers = new LinkedHashMap<>();
        for (ResolveInfo option : pm.queryIntentActivities(probe,
                PackageManager.MATCH_DEFAULT_ONLY | PackageManager.GET_RESOLVED_FILTER)) {
            if (option.filter == null || option.filter.countDataAuthorities() != 0) continue;
            String pkg = option.activityInfo.packageName;
            browsers.put(pkg, new Intent(Intent.ACTION_VIEW, url).addCategory(Intent.CATEGORY_BROWSABLE).setPackage(pkg));
        }
        Intent launch = preferred == null ? null : browsers.get(preferred.activityInfo.packageName);
        if (launch == null && !browsers.isEmpty()) {
            ArrayList<Intent> choices = new ArrayList<>(browsers.values());
            launch = choices.remove(0);
            if (!choices.isEmpty()) launch = Intent.createChooser(launch, "브라우저 선택")
                    .putExtra(Intent.EXTRA_INITIAL_INTENTS, choices.toArray(new Intent[0]));
        }
        if (launch != null) try { startActivity(launch); finish(); return; }
        catch (ActivityNotFoundException ignored) {}
        Toast.makeText(this, "웹 주소를 열 브라우저가 없어요.", Toast.LENGTH_LONG).show();
    }
}
