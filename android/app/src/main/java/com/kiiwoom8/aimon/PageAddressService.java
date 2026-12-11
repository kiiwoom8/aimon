package com.kiiwoom8.aimon;

import android.accessibilityservice.AccessibilityService;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.hardware.HardwareBuffer;
import android.os.Build;
import android.view.Display;
import android.provider.Settings;
import android.text.TextUtils;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.regex.Pattern;

/* 이 페이지 추가: the address of the page open in the phone's browser (Kim's order: "add the current opened browser address to
   shortcut"). Android gives an app no other way to learn it, so this is an opt-in accessibility service with the narrowest reach
   the system allows (docs/ANDROID.md "이 페이지 추가"):
   - it is told no event at all (res/xml/aimon_page_service.xml has no accessibilityEventTypes; onAccessibilityEvent is empty);
   - the system shows it only the browsers named in that file's packageNames, and this class checks the package again;
   - it reads the address bar's one text, only inside read(), which runs once when the bubble's button is pressed
     (AddPageActivity.start); nothing is kept, logged or sent but the address that goes into the shortcuts;
   - the Google Play build leaves it out (src/play/AndroidManifest.xml, BuildConfig.PAGE_ACCESS false), and the first press
     explains it before opening Android's accessibility screen (PageAccessActivity); 나중에 uses the copied address.
   Not run on a device: how each browser names its address bar is from its source and from memory, so the lookup also takes
   the one editable text that looks like an address. */
public final class PageAddressService extends AccessibilityService {
    private static volatile PageAddressService live;

    /** the browsers the service may look at (the same list as packageNames in the service's xml) */
    private static final Set<String> BROWSERS = new HashSet<>(Arrays.asList(
        "com.android.chrome", "com.chrome.beta", "com.chrome.dev", "com.chrome.canary", "org.chromium.chrome",
        "com.sec.android.app.sbrowser", "com.sec.android.app.sbrowser.beta", "org.mozilla.firefox", "org.mozilla.firefox_beta",
        "org.mozilla.fenix", "org.mozilla.focus", "com.microsoft.emmx", "com.brave.browser", "com.opera.browser",
        "com.opera.mini.native", "com.duckduckgo.mobile.android", "com.kiwibrowser.browser", "com.vivaldi.browser",
        "com.naver.whale", "com.google.android.apps.chrome"));
    /** the resource ids browsers give their address bar (Chrome and its forks url_bar, Samsung location_bar_edit_text,
     *  Firefox mozac_browser_toolbar_url_view, Opera url_field, DuckDuckGo omnibarTextInput, Whale url_bar) */
    private static final Pattern URL_ID = Pattern.compile(".*:id/(url_bar|location_bar_edit_text|mozac_browser_toolbar_url_view|url_field|omnibarTextInput|url_edit_text|urlbar|toolbar_url_text)");
    private static final Pattern LOOKS_LIKE_ADDRESS = Pattern.compile("(?i)^(https?://\\S+|[a-z0-9][a-z0-9.-]*\\.[a-z]{2,}(:\\d+)?(/\\S*)?)$");
    private static final int MAX_NODES = 3000;

    /** true while Android has this service bound (the user switched it on in the accessibility settings) */
    static boolean on() { return live != null; }

    /** true when the user switched it on, even before it is bound */
    static boolean enabled(Context c) {
        String all = Settings.Secure.getString(c.getContentResolver(), Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES);
        if (all == null) return false;
        String me = new ComponentName(c, PageAddressService.class).flattenToString();
        for (String s : all.split(":")) if (s.equalsIgnoreCase(me)) return true;
        return false;
    }

    @Override protected void onServiceConnected() { live = this; super.onServiceConnected(); }
    @Override public boolean onUnbind(Intent intent) { if (live == this) live = null; return super.onUnbind(intent); }
    @Override public void onDestroy() { if (live == this) live = null; super.onDestroy(); }
    @Override public void onAccessibilityEvent(AccessibilityEvent event) { /* never subscribed to anything */ }
    @Override public void onInterrupt() { }

    /** 캡처 (Snip): one picture of the screen through the service's takeScreenshot (Android 11+; res/xml/aimon_page_service.xml
     *  canTakeScreenshot), no question asked. `done` gets it on the main thread as a bitmap you own, or null when Android
     *  refuses (the capability is not granted, the last one was under a second ago, a protected display). */
    static void screenshot(final java.util.function.Consumer<Bitmap> done) {
        final PageAddressService s = live;
        if (s == null || Build.VERSION.SDK_INT < 30) { done.accept(null); return; }
        try {
            s.takeScreenshot(Display.DEFAULT_DISPLAY, s.getMainExecutor(), new TakeScreenshotCallback() {
                @Override public void onSuccess(ScreenshotResult r) {
                    Bitmap copy = null;
                    HardwareBuffer hb = r.getHardwareBuffer();
                    try {
                        Bitmap hw = Bitmap.wrapHardwareBuffer(hb, r.getColorSpace());
                        if (hw != null) { copy = hw.copy(Bitmap.Config.ARGB_8888, false); hw.recycle(); }
                    } catch (Exception | OutOfMemoryError ignored) {
                    } finally {
                        hb.close();
                    }
                    done.accept(copy);
                }

                @Override public void onFailure(int errorCode) { done.accept(null); }
            });
        } catch (Exception e) {
            done.accept(null);
        }
    }

    /** the address in the address bar of the browser in front, as an http(s) address, or null (no browser, no address bar,
     *  a typed search instead of an address). Off the UI thread; reads once, keeps nothing. */
    static String read() {
        PageAddressService s = live;
        return s == null ? null : s.find();
    }

    private String find() {
        try {
            AccessibilityNodeInfo root = getRootInActiveWindow();
            String hit = root != null && BROWSERS.contains(String.valueOf(root.getPackageName())) ? addressIn(root) : null;
            if (hit != null) return hit;
            // Aimon's bubble may be the window in front: look at the application windows for a browser
            List<AccessibilityWindowInfo> windows = getWindows();
            if (windows != null) {
                for (AccessibilityWindowInfo w : windows) {
                    if (w.getType() != AccessibilityWindowInfo.TYPE_APPLICATION) continue;
                    AccessibilityNodeInfo r = w.getRoot();
                    if (r == null || !BROWSERS.contains(String.valueOf(r.getPackageName()))) continue;
                    hit = addressIn(r);
                    if (hit != null) return hit;
                }
            }
        } catch (RuntimeException ignored) {
            // the window went away while it was read: no address
        }
        return null;
    }

    private static String addressIn(AccessibilityNodeInfo root) {
        int[] budget = {MAX_NODES};
        String byId = walk(root, true, budget, 0);
        if (byId != null) return byId;
        budget[0] = MAX_NODES;
        return walk(root, false, budget, 0);
    }

    /** depth first: the node with an address bar's id (byId) or else any editable text that looks like an address */
    private static String walk(AccessibilityNodeInfo n, boolean byId, int[] budget, int depth) {
        if (n == null || budget[0]-- <= 0 || depth > 40) return null;
        CharSequence t = n.getText();
        if (t != null && t.length() > 0) {
            String id = n.getViewIdResourceName();
            boolean idMatch = id != null && URL_ID.matcher(id).matches();
            if (byId ? idMatch : n.isEditable()) {
                String a = normal(t.toString());
                if (a != null) return a;
            }
        }
        for (int i = 0, k = n.getChildCount(); i < k; i++) {
            String a = walk(n.getChild(i), byId, budget, depth + 1);
            if (a != null) return a;
        }
        return null;
    }

    /** an address bar shows "example.com/page" without the scheme: https is added; a typed search words stay out */
    static String normal(String text) {
        String s = text.trim();
        if (s.isEmpty() || TextUtils.indexOf(s, ' ') >= 0 || !LOOKS_LIKE_ADDRESS.matcher(s).matches()) return null;
        return s.regionMatches(true, 0, "http", 0, 4) ? s : "https://" + s;
    }
}
