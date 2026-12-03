package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.*;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Browser;
import android.widget.*;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.*;

/* The account's 바로가기 as a list (Aimon → 펫 → 바로가기), and the helpers the pet's bubble (PetBubble) shares:
   the cached slots and opening one in a browser. */
public final class ShortcutsActivity extends Activity {
    private LinearLayout list;
    /** the account's slots 1..SLOTS (the web page's 설정 -> 바로가기 edits them); label and target limits as on the PC */
    static final int SLOTS = 30, LABEL_MAX = 79, TARGET_MAX = 2047;

    /** one filled slot (1-30) whose target the phone can open */
    static final class Slot {
        final int slot;
        final String label;
        final Uri url;
        final String raw;      // "label | target" as stored
        final boolean pin;     // pinned: listed first (the slots document's meta)
        final int uses;        // how often it was opened, on any device
        Slot(int slot, String label, Uri url, String raw, boolean pin, int uses) {
            this.slot = slot; this.label = label; this.url = url; this.raw = raw; this.pin = pin; this.uses = uses;
        }
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        setTitle(Tx.t("SH_TITLE")); setFinishOnTouchOutside(true);
        ScrollView scroll = new ScrollView(this);
        list = new LinearLayout(this); list.setOrientation(LinearLayout.VERTICAL);
        int padding = Math.round(16 * getResources().getDisplayMetrics().density);
        list.setPadding(padding, padding, padding, padding);
        scroll.addView(list); setContentView(scroll);
        render(Tx.t("SH_LOADING"));
        new Thread(() -> {
            String message = Tx.t("SH_EMPTY");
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

    /** the cached slots ("label | target", as the PC writes them) the phone can open: pinned first, then the most used,
     *  then in slot order (the PC bubble's order, secretary.c build_rows) */
    static List<Slot> slots(Context c) {
        ArrayList<Slot> out = new ArrayList<>();
        JSONObject slots;
        try { slots = new JSONObject(Account.cache(c).getString("slots", "{}")); } catch (Exception e) { return out; }
        JSONObject meta = Account.slotsMeta(c);
        for (int i = 1; i <= SLOTS; i++) {
            String value = slots.optString(Integer.toString(i), "");
            int sep = value.indexOf('|');
            if (sep < 0) continue;
            String label = value.substring(0, sep).trim();
            Uri url = target(value.substring(sep + 1));
            if (url == null || label.isEmpty()) continue;
            JSONArray m = meta.optJSONArray(Integer.toString(i));
            out.add(new Slot(i, label, url, value, m != null && m.optInt(0) != 0, m == null ? 0 : Math.max(0, m.optInt(1))));
        }
        Collections.sort(out, (a, b) -> a.pin != b.pin ? (a.pin ? -1 : 1) : a.uses != b.uses ? b.uses - a.uses : a.slot - b.slot);
        return out;
    }

    /** the position of a slot among the filled ones, 1-based: what the web editor's `&e=` (and the state's `edit`) counts */
    static int rank(Context c, int slot) {
        JSONObject slots;
        try { slots = new JSONObject(Account.cache(c).getString("slots", "{}")); } catch (Exception e) { return 0; }
        int n = 0;
        for (int i = 1; i <= slot; i++) {
            String value = slots.optString(Integer.toString(i), "");
            int sep = value.indexOf('|');
            if (sep >= 0 && !value.substring(0, sep).trim().isEmpty() && !value.substring(sep + 1).trim().isEmpty()) n++;
        }
        return n;
    }

    private void render(String empty) {
        list.removeAllViews();
        for (Slot s : slots(this)) {
            Button b = new Button(this); b.setAllCaps(false); b.setText(s.label);
            b.setOnClickListener(v -> { if (open(this, s.slot, s.url)) finish(); }); list.addView(b);
        }
        if (list.getChildCount() == 0) {
            TextView info = new TextView(this); info.setText(empty); list.addView(info);
        }
        Button edit = new Button(this); edit.setAllCaps(false); edit.setText(Tx.t("SH_EDIT"));
        edit.setOnClickListener(v -> { startActivity(new Intent(this, MainActivity.class).putExtra("page", "settings")
                .putExtra("section", "shortcuts")); finish(); });
        list.addView(edit);
    }

    /** Opens shortcut `slot` the way the PC does (switch to what already shows it, never pile up copies):
     *  1. an installed app that owns the link (YouTube, Claude, a store app...) opens it, bringing its
     *     running task forward;
     *  2. else the browser loads it in the tab this slot opened last time (Browser.EXTRA_APPLICATION_ID, one id
     *     per slot: Chrome, Samsung Internet and other Chromium browsers reuse that tab instead of adding one).
     *  Owner, 2026-11-30: "in mobile, unlike pc, shortcut always opens new tab instead of existing app". */
    static boolean open(Context c, int slot, Uri url) {
        int task = c instanceof Activity ? 0 : Intent.FLAG_ACTIVITY_NEW_TASK;
        Intent app = new Intent(Intent.ACTION_VIEW, url).addCategory(Intent.CATEGORY_BROWSABLE).addFlags(task);
        if (Build.VERSION.SDK_INT >= 30) {
            // throws when only browsers (or several apps without a default) would take it
            try { c.startActivity(new Intent(app).addFlags(Intent.FLAG_ACTIVITY_REQUIRE_NON_BROWSER)); return true; }
            catch (ActivityNotFoundException ignored) {}
        } else {
            String owner = linkOwner(c, url);
            if (owner != null) try { c.startActivity(new Intent(app).setPackage(owner)); return true; }
            catch (ActivityNotFoundException ignored) {}
        }
        return openBrowser(c, url, c.getPackageName() + ".slot" + slot);
    }

    /** Android 10: the one app whose link filter names this host (browsers name none), or null */
    private static String linkOwner(Context c, Uri url) {
        String found = null;
        for (ResolveInfo r : c.getPackageManager().queryIntentActivities(
                new Intent(Intent.ACTION_VIEW, url).addCategory(Intent.CATEGORY_BROWSABLE),
                PackageManager.MATCH_DEFAULT_ONLY | PackageManager.GET_RESOLVED_FILTER)) {
            if (r.filter == null || r.filter.countDataAuthorities() == 0) continue;
            String pkg = r.activityInfo.packageName;
            if (pkg.equals(c.getPackageName())) continue;
            if (found != null && !found.equals(pkg)) return null;   // several: let the browser decide
            found = pkg;
        }
        return found;
    }

    /** Opens a web address in a browser, not in an app that claims the link (a neutral web URL is resolved
     *  first, so verified app links also open in a browser). Works from a service too. False when none is there. */
    static boolean openBrowser(Context c, Uri url) { return openBrowser(c, url, null); }

    /** appId: the browser reuses the tab it opened for this id before (null: a new tab, as for the sign-in page) */
    static boolean openBrowser(Context c, Uri url, String appId) {
        int task = c instanceof Activity ? 0 : Intent.FLAG_ACTIVITY_NEW_TASK;
        Intent probe = new Intent(Intent.ACTION_VIEW, Uri.parse("https://example.invalid/"))
                .addCategory(Intent.CATEGORY_BROWSABLE);
        PackageManager pm = c.getPackageManager();
        ResolveInfo preferred = pm.resolveActivity(probe, PackageManager.MATCH_DEFAULT_ONLY);
        LinkedHashMap<String, Intent> browsers = new LinkedHashMap<>();
        for (ResolveInfo option : pm.queryIntentActivities(probe,
                PackageManager.MATCH_DEFAULT_ONLY | PackageManager.GET_RESOLVED_FILTER)) {
            if (option.filter == null || option.filter.countDataAuthorities() != 0) continue;
            String pkg = option.activityInfo.packageName;
            Intent view = new Intent(Intent.ACTION_VIEW, url).addCategory(Intent.CATEGORY_BROWSABLE)
                    .setPackage(pkg).addFlags(task);
            if (appId != null) view.putExtra(Browser.EXTRA_APPLICATION_ID, appId).putExtra(Browser.EXTRA_CREATE_NEW_TAB, false);
            browsers.put(pkg, view);
        }
        Intent launch = preferred == null ? null : browsers.get(preferred.activityInfo.packageName);
        if (launch == null && !browsers.isEmpty()) {
            ArrayList<Intent> choices = new ArrayList<>(browsers.values());
            launch = choices.remove(0);
            if (!choices.isEmpty()) launch = Intent.createChooser(launch, Tx.t("SH_CHOOSE"))
                    .putExtra(Intent.EXTRA_INITIAL_INTENTS, choices.toArray(new Intent[0])).addFlags(task);
        }
        if (launch != null) try { c.startActivity(launch); return true; }
        catch (ActivityNotFoundException ignored) {}
        Toast.makeText(c, Tx.t("SH_NO_BROWSER"), Toast.LENGTH_LONG).show();
        return false;
    }
}
