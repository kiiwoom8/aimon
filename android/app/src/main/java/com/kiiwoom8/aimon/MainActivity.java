package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.drawable.ColorDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.WindowInsetsController;
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Toast;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/* The app is the 아이몬 web page (server/web.html) and nothing else (Kim 2026-12-03: "combine aimon app and web",
   "make the web is the only display when i open the app"). Signed in, the page opens with a one-time code (webCode);
   signed out, it shows its own sign-in card, whose button runs the app's Google sign-in in the browser. What a page
   cannot do itself goes through the `AimonApp` bridge (Bridge below): the pet overlay and its permission, 이 폰으로
   소환, updates and switching the Google account; the page shows them as 설정 → 이 폰. The bridge
   answers through state(), which the page reads every second (written when Apps Script served the page in a
   cross-origin iframe; since 2026-12-03 the page has its own host, R.string.web_url on the Oracle VM, and the app opens
   the `web` address webCode gives). Links that leave the page's host and Google's Apps Script hosts open in the
   browser. Extras: "page" (home, shop, pvp, community, settings), "account" (= settings), "update" (the update
   notification), "section" ("shortcuts", "note" or "alarm": the page opens that module's page in the 모듈 tab, the same
   words as its ?s=; the bubble's 바로가기 편집 adds "edit", the bubble's 알람 item and the clock icon of Android's
   alarm line send "alarm"; a module switched off opens the module list). Back first asks the page to close an open module
   page (window.modClose(), true = it did), then leaves as before.
   The pet over other apps is on by default: the first time the app runs signed in without the overlay
   permission it opens Android's permission screen once (Kim 2026-12-03: "default to 다른 앱 위에 표시").
   Since 2026-12-08 the page shows no menu while she cannot appear on this phone (web.html renderGate; Kim: "when this
   option is disabled, block the aimon menu access ... first let them enable this option"): its one button asks for the
   permission (askOverlay), and this activity watches the permission while Android's screen is open and comes back
   in front with the pet on the moment it is granted (watchOverlay), so the menu opens without a way back to find.
   state().canAsk is false on a phone that can never grant it (Android Go), which the page does not gate. */
public final class MainActivity extends Activity {
    private static final String[] PAGES = {"home", "shop", "pvp", "community", "settings"};
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final ExecutorService updates = Executors.newSingleThreadExecutor();
    private WebView web;
    private Bridge bridge;
    private boolean pendingOverlay, pendingUpdate, askedInstall, resumed;
    private boolean overlayMissed;   // back from Android's screen without the permission (the gate then shows the restricted-settings way)
    private android.app.AppOpsManager.OnOpChangedListener overlayWatch;   // set while Android's permission screen may be open
    private volatile boolean loggingIn;
    private int loadGen;
    private volatile String wantView = "", wantSection = "", message = "", updateLine = "";
    private volatile int wantEdit;   // with the section: the shortcut (its position among the filled ones) the web editor opens

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        AlarmShortcuts.publish(this);     // 알람 and 오늘 알람 끄기 on the launcher's long press (docs/ALARM_QUIET.md 24)
        Reports.install(this);            // opt-in crash reports (Reports.java): queued here, sent only while the account says on
        Reports.sendLater(this, 20000);
        pendingOverlay = state != null && state.getBoolean("overlay");
        pendingUpdate = getIntent().getBooleanExtra("update", false);
        String first = pageOf(getIntent());
        if (!sectionOf(getIntent()).isEmpty()) first = "settings&s=" + sectionOf(getIntent())   // the URL's #p=settings&s=shortcuts[&e=3]
                + (editOf(getIntent()) > 0 ? "&e=" + editOf(getIntent()) : "");
        boolean night = (getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES;
        int bg = night ? 0xff0b0c0f : 0xfff4f5f7;   // the page's --bg, so nothing flashes before it draws
        getWindow().setBackgroundDrawable(new ColorDrawable(bg));
        getWindow().setStatusBarColor(bg);
        getWindow().setNavigationBarColor(bg);
        web = new WebView(this);
        web.setBackgroundColor(bg);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        CookieManager.getInstance().setAcceptCookie(true);
        CookieManager.getInstance().setAcceptThirdPartyCookies(web, true);
        // the page asks before a purchase and before Quit / shutdown (confirm()); without a WebChromeClient the
        // WebView shows no dialog and confirm() answers no
        web.setWebChromeClient(new WebChromeClient());
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                Uri u = request.getUrl();
                String host = u.getHost() == null ? "" : u.getHost();
                if ("https".equals(u.getScheme()) && (host.equals(webHost()) || host.equals("script.google.com")
                        || host.endsWith(".googleusercontent.com")))
                    return false;
                try { startActivity(new Intent(Intent.ACTION_VIEW, u)); } catch (Exception ignored) {}
                return true;
            }
        });
        bridge = new Bridge();
        web.addJavascriptInterface(bridge, "AimonApp");
        setContentView(web);
        // dark icons on the light bars; only once the window has its view (before setContentView the decor view is
        // null and getInsetsController() throws: the first build of this crashed at launch, caught by PairingTest)
        if (!night) {
            if (Build.VERSION.SDK_INT >= 30) {
                WindowInsetsController c = getWindow().getDecorView().getWindowInsetsController();
                if (c != null) c.setSystemBarsAppearance(WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                        | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS, WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                        | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
            } else {
                getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
            }
        }
        local("");
        load(first);
        checkUpdate(false);
    }

    /** the web page's host (R.string.web_url) */
    private String webHost() {
        String h = Uri.parse(getString(R.string.web_url)).getHost();
        return h == null ? "" : h;
    }

    /** the test's handle on the bridge (androidTest PairingTest) */
    Bridge bridge() { return bridge; }

    private static int editOf(Intent i) {
        return i == null || !"shortcuts".equals(i.getStringExtra("section")) ? 0 : Math.max(0, Math.min(30, i.getIntExtra("edit", 0)));
    }

    /** the module page the web page opens (the same words as its ?s=): 바로가기, 메모, 알람 */
    private static String sectionOf(Intent i) {
        String s = i == null ? null : i.getStringExtra("section");
        return "shortcuts".equals(s) || "note".equals(s) || "alarm".equals(s) ? s : "";
    }

    private static String pageOf(Intent i) {
        if (i == null) return "";
        if (i.getBooleanExtra("account", false)) return "settings";
        String p = i.getStringExtra("page");
        if (p != null) for (String ok : PAGES) if (ok.equals(p)) return p;
        return "";
    }

    /* ------------------------------------------------------------ the page */

    /** a page of the app's own while the web page loads, or the reason it could not (with 다시 시도) */
    private void local(String problem) {
        String body = problem.isEmpty() ? "" : "<p>" + android.text.Html.escapeHtml(problem)
                + "</p><p><button onclick='AimonApp.retry()'>" + Tx.t("M_RETRY") + "</button></p>";
        String html = "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><style>"
                + "body{margin:0;height:100vh;display:grid;place-items:center;background:#f4f5f7;color:#101216;font:15px system-ui,sans-serif}"
                + "@media(prefers-color-scheme:dark){body{background:#0b0c0f;color:#f1f3f6}p{color:#a2a9b5}}"
                + ".b{font-size:22px;font-weight:800;display:flex;gap:8px;align-items:center;justify-content:center;letter-spacing:-.03em}"
                + ".d{width:12px;height:12px;border-radius:50%;background:#0b8f80;animation:p .9s ease-in-out infinite alternate}"
                + "@keyframes p{from{opacity:.25;transform:scale(.75)}to{opacity:1;transform:none}}"
                + "p{color:#5b6270;text-align:center;margin:14px 28px}"
                + "button{font:inherit;font-weight:700;border:0;border-radius:10px;padding:10px 18px;background:#0b8f80;color:#fff}"
                + "</style><div><div class=b><span class=d></span>" + Tx.t("AIMON") + "</div>" + body + "</div>";
        web.loadDataWithBaseURL(null, html, "text/html", "utf-8", null);
    }

    /** the web page: signed in with a fresh one-time code, else its sign-in card; `page` = the tab to open, "" home */
    private void load(String page) {
        if (worker.isShutdown()) return;   // the activity is gone (onDestroy); a page call that was already queued
        final int gen = ++loadGen;
        final String tab = page == null ? "" : page;
        if (!Account.signedIn(this)) {
            web.loadUrl(getString(R.string.web_url) + (tab.isEmpty() ? "" : "#p=" + tab));
            return;
        }
        worker.execute(() -> {
            String url = null, error = null;
            try {
                JSONObject code = Account.request(this, Account.ensure(this), "webCode", new JSONArray(), 30000);
                // `web` = the page on its own host (a server since 2026-12-03), else the old Apps Script page
                String link = code.optString("web", "");
                url = link.startsWith(getString(R.string.web_url)) ? link : code.getString("url");
                if (!url.startsWith(getString(R.string.web_url)) && !url.startsWith("https://script.google.com/")) {
                    url = null; error = Tx.t("M_BAD_URL");
                }
                else if (!tab.isEmpty()) url += (url.contains("#") ? "&" : "#") + "p=" + tab;
            } catch (Exception e) { error = Account.message(e); }
            final String go = url, problem = error;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed() || gen != loadGen) return;
                if (go == null) local(problem); else web.loadUrl(go);
            });
        });
    }

    /* ------------------------------------------------------------ the bridge (window.AimonApp in the page) */

    /** Called by the page on WebView's bridge thread; everything that touches the app goes to the UI thread. Public:
     *  WebView finds and calls the methods by reflection. */
    public final class Bridge {
        /** {app, version, signedIn, email, pet, canDraw, update, busy, size, boot, view, section, message}: size is her
         *  size on this phone (1-5), boot whether she starts with the phone; view, section and message are handed over
         *  once (the page selects that tab / scrolls to that card / shows that line) */
        /** the alarm page saved something: the phone reads the alarms and sets AlarmManager at once */
        @JavascriptInterface public void alarmsChanged() { Alarms.refreshAsync(MainActivity.this); }

        @JavascriptInterface public String state() {
            try {
                JSONObject o = new JSONObject()
                        .put("app", true)
                        .put("version", "1." + Updater.installed(MainActivity.this))
                        .put("signedIn", Account.signedIn(MainActivity.this))
                        .put("email", Account.email(MainActivity.this))
                        .put("pet", TailmonService.enabled(MainActivity.this))
                        .put("canDraw", Settings.canDrawOverlays(MainActivity.this))
                        .put("canAsk", canAskOverlay())   // false: this phone never grants it (the page then shows the menu)
                        // back without the permission on Android 13+: a sideloaded app's switch may be greyed as a
                        // restricted setting (the page explains, openAppInfo opens the screen that allows it)
                        .put("missed", overlayMissed && Build.VERSION.SDK_INT >= 33)
                        .put("update", updateLine)
                        .put("busy", loggingIn)
                        .put("size", TailmonService.shownSize(MainActivity.this))
                        .put("sizeMax", TailmonService.sizeMax(MainActivity.this))
                        .put("boot", TailmonService.bootStart(MainActivity.this))
                        .put("early", Updater.early(MainActivity.this))
                        .put("saver", TailmonService.batterySaver(MainActivity.this))
                        .put("notifAccess", NotifyMirror.access(MainActivity.this))   // 알림 보기: Android's notification access is on
                        .put("notifApps", NotifyMirror.apps(MainActivity.this).size())
                        .put("notifReady", NotifyMirror.ready(MainActivity.this))      // the disclosure accepted and the access granted
                        .put("view", wantView)
                        .put("section", wantSection)
                        .put("edit", wantEdit)
                        .put("message", message);
                wantView = "";
                wantSection = "";
                wantEdit = 0;
                message = "";
                return o.toString();
            } catch (Exception e) {
                return "{}";
            }
        }

        /** Google sign-in (or another account): the browser opens the sign-in page; done, the page reloads signed in */
        @JavascriptInterface public void login() { runOnUiThread(MainActivity.this::startLogin); }

        /** the pet over other apps on (asks for the overlay permission first) or off; false before the sign-in */
        @JavascriptInterface public boolean setPet(boolean on) {
            if (!Account.signedIn(MainActivity.this)) return false;
            runOnUiThread(() -> {
                if (!on) { TailmonService.turnOff(MainActivity.this); return; }
                if (Settings.canDrawOverlays(MainActivity.this)) enable();
                else askOverlay();
            });
            return true;
        }

        /** 이 폰으로 소환: she teleports off the other device first (never on two screens) */
        @JavascriptInterface public void summon() {
            runOnUiThread(() -> {
                if (!Account.signedIn(MainActivity.this)) return;
                if (!Settings.canDrawOverlays(MainActivity.this)) { askOverlay(); return; }
                TailmonService.summon(MainActivity.this);
            });
        }

        /** 설정 → 이 폰 → 아이몬 크기 (1-5): her size on this phone only (Kim 2026-12-03: "set aimon's size change into
         *  the device's setting, rather than whole"); a pet on screen grows or shrinks with the effect. False for a step
         *  this screen cannot take (the app shows a toast; state().sizeMax keeps the page from offering it) */
        @JavascriptInterface public boolean setSize(int size) {
            if (size < 1 || size > 5) return false;
            runOnUiThread(() -> TailmonService.setSize(MainActivity.this, size));
            return size <= TailmonService.sizeMax(MainActivity.this);
        }

        /** 설정 → 이 폰 → 배터리 절약 모드: on battery saver or under 20 % unplugged she draws at about 30 fps */
        @JavascriptInterface public boolean setBatterySaver(boolean on) {
            TailmonService.setBatterySaver(MainActivity.this, on);
            return true;
        }

        /** 폰을 켜면 자동 실행 on or off (TailmonBoot reads it) */
        @JavascriptInterface public boolean setBoot(boolean on) {
            TailmonService.setBootStart(MainActivity.this, on);
            return true;
        }

        /** 설정 → 이 폰 → 먼저 받기: a new build installs at once, not an hour after its publish (Updater.early) */
        @JavascriptInterface public boolean setEarly(boolean on) {
            Updater.setEarly(MainActivity.this, on);
            return true;
        }

        /** 알림 보기: the disclosure, then Android's notification access screen, then the apps to send (NotifyActivity) */
        /** the shortcut editor's 앱 추가: this phone's apps as a list; a pick is added to the account's shortcuts (AppPickActivity) */
        @JavascriptInterface public void pickApp() { runOnUiThread(() -> AppPickActivity.start(MainActivity.this)); }

        @JavascriptInterface public void notifSetup() {
            runOnUiThread(() -> startActivity(new Intent(MainActivity.this, NotifyActivity.class)));
        }

        @JavascriptInterface public void checkUpdate() { runOnUiThread(() -> MainActivity.this.checkUpdate(true)); }

        /** the web session expired, or the page could not load: a fresh one-time code */
        @JavascriptInterface public void retry() { runOnUiThread(() -> load("")); }

        /** the gate's 앱 정보 열기: Android's screen for 아이몬, where ⋮ → 제한된 설정 허용 frees a greyed overlay switch
         *  (Android 13+ for an app installed from a browser); watched as askOverlay is, so turning it on brings the menu */
        @JavascriptInterface public void openAppInfo() {
            runOnUiThread(() -> {
                pendingOverlay = true;
                watchOverlay();
                try {
                    startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName())));
                } catch (Exception e) {
                    pendingOverlay = false;
                    unwatchOverlay();
                }
            });
        }
    }

    private void askOverlay() {
        pendingOverlay = true;
        watchOverlay();
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {   // no such screen on this phone: the app's own settings page has the switch on most
            try {
                startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName())));
            } catch (Exception again) {
                pendingOverlay = false;
                unwatchOverlay();
                Toast.makeText(this, Tx.t("M_NEED_OVERLAY2"), Toast.LENGTH_LONG).show();
            }
        }
    }

    /** Android grants 다른 앱 위에 표시 on this phone: never on Android Go (a low-RAM device, Android 10 and later) */
    private boolean canAskOverlay() {
        if (Settings.canDrawOverlays(this)) return true;
        android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
        return am == null || !am.isLowRamDevice();
    }

    /** While Android's permission screen is open: the moment the permission turns on for Aimon the pet goes on and this
     *  page comes back in front by itself (an app that holds the permission may start an activity from the background),
     *  where the menu then opens. Without it the user had to find the way back (Back, or the app again). */
    private void watchOverlay() {
        if (overlayWatch != null) return;
        android.app.AppOpsManager ops = (android.app.AppOpsManager) getSystemService(APP_OPS_SERVICE);
        if (ops == null) return;
        overlayWatch = (op, pkg) -> {
            if (getPackageName().equals(pkg)) runOnUiThread(() -> overlayChanged(0));
        };
        try {
            ops.startWatchingMode(android.app.AppOpsManager.OPSTR_SYSTEM_ALERT_WINDOW, getPackageName(), overlayWatch);
        } catch (Exception e) {
            overlayWatch = null;   // the return through onResume still works
        }
    }

    private void unwatchOverlay() {
        if (overlayWatch == null) return;
        android.app.AppOpsManager ops = (android.app.AppOpsManager) getSystemService(APP_OPS_SERVICE);
        try { if (ops != null) ops.stopWatchingMode(overlayWatch); } catch (Exception ignored) {}
        overlayWatch = null;
    }

    /** the permission's switch moved: Settings.canDrawOverlays can trail the change for a moment, so look a few times */
    private void overlayChanged(int tries) {
        if (isFinishing() || isDestroyed() || overlayWatch == null) return;
        if (!Settings.canDrawOverlays(this)) {
            if (tries < 6) web.postDelayed(() -> overlayChanged(tries + 1), 250);
            return;
        }
        unwatchOverlay();
        overlayMissed = false;
        if (resumed) {
            pendingOverlay = false;
            enable();
            return;
        }
        // she goes on at once; the notification question (enable) waits for this page in front (onResume): asked from
        // behind, the restart below closed Android's dialog as soon as it opened (미나미's review)
        TailmonService.turnOn(this);
        pendingOverlay = true;
        try {
            startActivity(new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));   // singleTask: back on top
        } catch (Exception ignored) { /* the user comes back by hand; onResume finds it on */ }
    }

    /** The pet over other apps is on unless the user turned it off (TailmonService.enabled): signed in without the
     *  permission, Android's permission screen opens once per install; after that the switch in 설정 → 이 폰 asks. */
    private void askOverlayOnce() {
        if (!Account.signedIn(this) || !TailmonService.enabled(this) || Settings.canDrawOverlays(this)) return;
        android.content.SharedPreferences p = TailmonService.prefs(this);
        if (p.getBoolean("askedOverlay", false)) return;
        p.edit().putBoolean("askedOverlay", true).apply();
        Toast.makeText(this, Tx.t("M_NEED_OVERLAY"), Toast.LENGTH_LONG).show();
        askOverlay();
    }

    private void startLogin() {
        // a 로그인 tap queued just before the activity went away (a relaunch, onDestroy) found the worker shut down and
        // crashed the app (RejectedExecutionException; the Android CI's PairingTest, 2026-12-05)
        if (loggingIn || worker.isShutdown()) return;
        loggingIn = true;
        worker.execute(() -> {
            String done;
            boolean ok = false;
            try {
                String email = Account.login(this, url -> runOnUiThread(() ->
                        startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))));
                TailmonService.keyChanged(this);
                done = Tx.t("M_SIGNED_IN", email);
                ok = true;
            } catch (Exception e) {
                done = Account.message(e);
            }
            final String line = done;
            final boolean signed = ok;
            runOnUiThread(() -> {
                loggingIn = false;
                if (isFinishing() || isDestroyed()) return;
                message = line;
                if (signed) { load(""); askOverlayOnce(); }
            });
        });
    }

    /* ------------------------------------------------------------ updates (Updater.java) */

    private void checkUpdate(boolean force) {
        if (updates.isShutdown()) return;   // the activity is gone (onDestroy)
        if (force) updateLine = Tx.t("M_CHECKING");
        updates.execute(() -> {
            String line = Updater.check(this, force || pendingUpdate);
            updateLine = line.isEmpty() ? (force ? Tx.t("M_LATEST") : "") : line;
        });
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (web == null) { super.onBackPressed(); return; }
        web.evaluateJavascript("!!(window.modClose && window.modClose())", closed -> {
            if (!"true".equals(closed)) super.onBackPressed();
        });
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (intent.getBooleanExtra("update", false)) { pendingUpdate = true; askedInstall = false; }
        String page = pageOf(intent);
        if (!page.isEmpty()) wantView = page;   // the page picks it up from state() (상점, 설정, ...)
        wantSection = sectionOf(intent);        // 바로가기 편집: settings -> 바로가기
        wantEdit = editOf(intent);
    }

    /* the update notification asked for Android's "install unknown apps" switch for 아이몬 (once) */
    private void askInstallPermission() {
        if (!getPackageManager().canRequestPackageInstalls())
            startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
    }

    /* ------------------------------------------------------------ overlay */

    private void enable() {
        TailmonService.turnOn(this);
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, 1);
    }

    @Override protected void onResume() {
        super.onResume();
        resumed = true;
        web.onResume();
        Alarms.refreshAsync(this);   // 알람: what was set on a PC or the web page meanwhile (the pet may be off: nothing else reads it)
        CalRemind.refreshAsync(this);   // 달력: the same for the events' reminders
        if (pendingOverlay) {
            pendingOverlay = false;
            overlayMissed = !Settings.canDrawOverlays(this);
            if (!overlayMissed) enable();
            else Toast.makeText(this, Tx.t("M_NEED_OVERLAY2"), Toast.LENGTH_LONG).show();
        } else if (TailmonService.enabled(this) && Settings.canDrawOverlays(this) && Account.signedIn(this)) {
            TailmonService.start(this, TailmonService.START);
        } else {
            askOverlayOnce();
        }
        // the page reads the app every second; now at once, so a gate whose permission was just granted opens the menu
        web.evaluateJavascript("typeof appTick==='function'&&appTick()", null);
        if (BuildConfig.SELF_UPDATE && pendingUpdate) {   // asks for the switch once; back with it on, the update installs
            if (getPackageManager().canRequestPackageInstalls()) { checkUpdate(true); pendingUpdate = false; }
            else if (!askedInstall) { askedInstall = true; askInstallPermission(); }
            else pendingUpdate = false;
        }
    }

    @Override protected void onStop() {
        Alarms.refreshAsync(this);   // 알람: what was set on this phone's own alarm page reaches AlarmManager now
        super.onStop();
    }

    @Override protected void onPause() {
        resumed = false;
        web.onPause();
        super.onPause();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state); state.putBoolean("overlay", pendingOverlay);
    }

    @Override protected void onDestroy() {
        unwatchOverlay();
        worker.shutdown();
        updates.shutdown();
        if (web != null) { web.removeJavascriptInterface("AimonApp"); web.destroy(); }
        super.onDestroy();
    }
}
