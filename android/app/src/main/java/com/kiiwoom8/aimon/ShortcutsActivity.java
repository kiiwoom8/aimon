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

    /** one row of the bubble: a filled slot (1-30) whose target the phone can open, or (the account's list is there) any
     *  shortcut of Links in the canonical order, its `slot` then SLOTS + 1 + its place (a key only: the callbacks name the row by `link`), `raw` and `link` its id */
    static final class Slot {
        final int slot;
        final String label;
        final Uri url;
        final String raw;      // "label | target" as stored
        final boolean pin;     // pinned: listed first (the slots document's meta)
        final int uses;        // how often it was opened, on any device
        final String link;     // a row of the account's list (slot above SLOTS, Links.rows): its link id, else null
        final int number;      // what the row shows and the PC's key opens: its place in the list, 1 up, no gaps
        final String fold;     // its folder's id ("" the top level); rows move only inside their pin and folder
        Slot(int slot, String label, Uri url, String raw, boolean pin, int uses) { this(slot, label, url, raw, pin, uses, null, slot, ""); }
        Slot(int slot, String label, Uri url, String raw, boolean pin, int uses, String link, int number, String fold) {
            this.slot = slot; this.label = label; this.url = url; this.raw = raw; this.pin = pin; this.uses = uses; this.link = link;
            this.number = number; this.fold = fold;
        }
        Slot numbered(int n) { return new Slot(slot, label, url, raw, pin, uses, link, n, fold); }
        /** the app's package for an app row, else null */
        String pkg() { return link != null && url != null && "package".equals(url.getScheme()) ? url.getSchemeSpecificPart() : null; }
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
                try { Links.sync(this); } catch (Exception ignored) { /* the cached list shows */ }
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

    /** the cached slots ("label | target", as the PC writes them) the phone can open: pinned first, then in slot order,
     *  the web editor's order (the PC bubble's order, secretary.c row_order; not by use count, Kim 2026-12-05) */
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
        Collections.sort(out, (a, b) -> a.pin != b.pin ? (a.pin ? -1 : 1) : a.slot - b.slot);
        for (int k = 0; k < out.size(); k++) out.set(k, out.get(k).numbered(k + 1));   // the numbers follow the places, no gaps
        return out;
    }

    /** the rows of the bubble and the list: the account's shortcuts in the canonical order, web addresses and this phone's apps
     *  together (Links.rows; Kim 2026-12-12: "shortcut sequence not applied"), numbered by place; while the list is not
     *  there (no account, not read yet) the numbered slots as the `slots` document has them. */
    static List<Slot> rows(Context c) {
        if (!Links.loaded(c)) return slots(c);
        ArrayList<Slot> out = new ArrayList<>();
        int k = 0;
        java.util.Map<String, Integer> rank = Links.folderRank(Links.state(c).folders);
        for (Links.Item it : Links.rows(c)) {
            k++;
            out.add(new Slot(SLOTS + k, it.label, it.url, it.id, it.pin, it.uses, it.id, k, Links.effFold(it, rank)));
        }
        return out;
    }

    /** A row of the bubble dragged to a new place (PetBubble, Kim 2026-12-08): the shortcut `raw` (in `slot` when it still is)
     *  goes just before the one `targetRaw` (after it with `after`). The filled slots stay the filled ones, the shortcuts
     *  between the two shift by one place with their meta (pin, use count), every other one stays: the PC's
     *  secretary.c slot_move_plan. Found by their text, so a retry after another device's change moves the same two. */
    static void move(JSONObject slots, JSONObject meta, int slot, String raw, int target, String targetRaw, boolean after)
            throws org.json.JSONException {
        ArrayList<Integer> filled = new ArrayList<>();
        for (int i = 1; i <= SLOTS; i++) if (!slots.optString(Integer.toString(i), "").isEmpty()) filled.add(i);
        int from = find(slots, filled, slot, raw), to = find(slots, filled, target, targetRaw);
        if (from < 0 || to < 0 || from == to) return;
        ArrayList<Integer> order = new ArrayList<>(filled);   // the slot numbers in their new order
        Integer moving = order.remove(from);
        order.add(order.indexOf(filled.get(to)) + (after ? 1 : 0), moving);
        String[] text = new String[order.size()];
        Object[] m = new Object[order.size()];
        for (int k = 0; k < order.size(); k++) {
            String key = Integer.toString(order.get(k));
            text[k] = slots.optString(key, "");
            m[k] = meta.opt(key);
        }
        for (int k = 0; k < filled.size(); k++) {
            String key = Integer.toString(filled.get(k));
            slots.put(key, text[k]);
            if (m[k] != null) meta.put(key, m[k]); else meta.remove(key);
        }
    }

    /* the index in `filled` of the shortcut `raw`: in `slot` when it is still there, else the first slot holding it */
    private static int find(JSONObject slots, List<Integer> filled, int slot, String raw) {
        int at = filled.indexOf(slot);
        if (at >= 0 && slots.optString(Integer.toString(slot), "").equals(raw)) return at;
        for (int k = 0; k < filled.size(); k++)
            if (slots.optString(Integer.toString(filled.get(k)), "").equals(raw)) return k;
        return -1;
    }

    /** the position of a slot among the filled ones, 1-based: what the web editor's `&e=` (and the state's `edit`) counts */
    static int rank(Context c, int slot) {
        if (slot > SLOTS) return 0;   // an extra row: the web editor opens at its list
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
        for (Slot s : rows(this)) {
            Button b = new Button(this); b.setAllCaps(false); b.setText(s.label);
            b.setOnClickListener(v -> { if (open(this, s)) finish(); }); list.addView(b);
        }
        if (list.getChildCount() == 0) {
            TextView info = new TextView(this); info.setText(empty); list.addView(info);
        }
        Button apps = new Button(this); apps.setAllCaps(false); apps.setText(Tx.t("AP_TITLE"));
        apps.setOnClickListener(v -> { AppPickActivity.start(this); finish(); });
        list.addView(apps);
        Button edit = new Button(this); edit.setAllCaps(false); edit.setText(Tx.t("SH_EDIT"));
        edit.setOnClickListener(v -> { startActivity(new Intent(this, MainActivity.class).putExtra("page", "settings")
                .putExtra("section", "shortcuts")); finish(); });
        list.addView(edit);
    }

    /** a row of `rows`: a list shortcut opens as Links opens it (an app brought forward, a web address in its own tab), a slot as `open` */
    static boolean open(Context c, Slot s) {
        Links.Item it = s.link == null ? null : Links.find(c, s.link);
        return it != null ? Links.open(c, it) : open(c, s.slot, s.url);
    }

    /** Opens shortcut `slot` the way the PC does (switch to what already shows it, never pile up copies):
     *  1. an installed app that owns the link (YouTube, Claude, a store app...) opens it, bringing its
     *     running task forward;
     *  2. else the browser loads it in the tab this slot opened last time (Browser.EXTRA_APPLICATION_ID, one id
     *     per slot: Chrome, Samsung Internet and other Chromium browsers reuse that tab instead of adding one).
     *  Owner, 2026-11-30: "in mobile, unlike pc, shortcut always opens new tab instead of existing app". */
    static boolean open(Context c, int slot, Uri url) {
        if (url != null && "package".equals(url.getScheme())) return Links.openApp(c, url.getSchemeSpecificPart());   // an app (Links, kind app)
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
