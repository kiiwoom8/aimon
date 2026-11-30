package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.view.ViewGroup;
import android.webkit.CookieManager;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.TextView;
import org.json.JSONArray;
import java.util.concurrent.Executors;

/* The Aimon web page (server/web.html) inside the app: the pet's level, stats, PvP, where she is, 소환, and every
   device's menu (the PC tray menu and this phone's switches) to use from here. It opens signed in with a one-time
   code from the server (webCode); links that leave Google's Apps Script hosts open in the browser. Extra "page":
   "shop" opens it at the shop (the 계정 tab's 상점; the PC's Aimon 계정 -> 상점 does the same). */
public final class WebActivity extends Activity {
    private WebView web;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (!Account.signedIn(this)) {
            startActivity(new Intent(this, MainActivity.class).putExtra("account", true));
            finish();
            return;
        }
        TextView wait = new TextView(this);
        wait.setText("Aimon 웹을 여는 중…");
        wait.setPadding(48, 48, 48, 48);
        setContentView(wait);
        web = new WebView(this);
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
                if ("https".equals(u.getScheme()) && (host.equals("script.google.com") || host.endsWith(".googleusercontent.com")))
                    return false;
                try { startActivity(new Intent(Intent.ACTION_VIEW, u)); } catch (Exception ignored) {}
                return true;
            }
        });
        final boolean shop = "shop".equals(getIntent().getStringExtra("page"));
        Executors.newSingleThreadExecutor().execute(() -> {
            String url = null, error = null;
            try {
                url = Account.request(this, Account.ensure(this), "webCode", new JSONArray(), 30000).getString("url");
                if (!url.startsWith("https://script.google.com/")) { url = null; error = "Aimon 서버 주소가 이상해요."; }
                else if (shop) url += "&p=shop";
            } catch (Exception e) { error = Account.message(e); }
            final String go = url, problem = error;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (go == null) { wait.setText(problem); return; }
                setContentView(web, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
                web.loadUrl(go);
            });
        });
    }

    @Override public void onBackPressed() {
        if (web != null && web.canGoBack()) web.goBack();
        else super.onBackPressed();
    }

    @Override protected void onDestroy() {
        if (web != null) web.destroy();
        super.onDestroy();
    }
}
