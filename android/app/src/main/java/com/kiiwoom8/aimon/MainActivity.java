package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.view.View;
import android.widget.*;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;

/* Two tabs: 펫 (the overlay, 바로가기, updates) and 계정 (the account on the Aimon server: Google sign-in, EXP,
   linked devices, link codes). The status line under the tabs shows the last result. */
public final class MainActivity extends Activity {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final ExecutorService updates = Executors.newSingleThreadExecutor();
    private LinearLayout panel, petTab, accountTab;
    private ScrollView scroll;
    private TextView status, who, exp, devices, version;
    private Button overlay, showCode, join, login, petButton, accountButton;
    private boolean pendingOverlay, pendingUpdate, askedInstall, busy;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        pendingOverlay = state != null && state.getBoolean("overlay");
        scroll = new ScrollView(this);
        panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        int pad = (int)(24 * getResources().getDisplayMetrics().density);
        panel.setPadding(pad, pad, pad, pad);
        scroll.addView(panel); setContentView(scroll);
        text(panel, "Aimon", 32);
        LinearLayout tabs = new LinearLayout(this);
        tabs.setOrientation(LinearLayout.HORIZONTAL);
        panel.addView(tabs);
        petButton = tab(tabs, "펫", false);
        accountButton = tab(tabs, "계정", true);
        status = text(panel, "", 18);
        petTab = section();
        accountTab = section();

        overlay = button(petTab, "", v -> {
            if (TailmonService.enabled(this)) { TailmonService.turnOff(this); refresh(); return; }
            if (Settings.canDrawOverlays(this)) enable();
            else {
                pendingOverlay = true;
                startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName())));
            }
        });
        button(petTab, "바로가기", v -> startActivity(new Intent(this, ShortcutsActivity.class)));
        button(petTab, "바로가기 편집", v -> startActivity(new Intent(this, ShortcutsEditActivity.class)));
        version = text(petTab, "버전 1." + Updater.installed(this), 14);
        button(petTab, "업데이트 확인", v -> checkUpdate(true));

        text(accountTab, "Google 계정", 22);
        who = text(accountTab, "서버에서 읽는 중…", 18);
        who.setTypeface(Typeface.DEFAULT_BOLD);
        exp = text(accountTab, "", 16);
        devices = text(accountTab, "", 15);
        login = button(accountTab, "", v -> run(() -> {
            String email = Account.login(this, url -> runOnUiThread(() -> {
                status.setText("브라우저에서 Google 로그인을 마치고 '연결'을 누르세요…");
                startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            }));
            TailmonService.keyChanged(this);
            account();
            return email + " 계정으로 로그인됐어요.";
        }));
        button(accountTab, "새로고침", v -> run(() -> { account(); return ""; }));
        text(accountTab, "PC와 폰에서 같은 Google 계정으로 로그인하면 펫, 경험치, 바로가기를 함께 써요. 펫은 한 번에 한 기기에만 나타나요.", 15);
        text(accountTab, "기기 연결", 22);
        text(accountTab, "로그인 없이 코드로도 연결할 수 있어요: PC 트레이의 Aimon 계정에서 코드를 보고 여기에 입력하세요.", 15);
        join = button(accountTab, "다른 기기의 코드 입력", v -> askCode());
        showCode = button(accountTab, "이 폰의 연결 코드 보기", v -> run(() -> {
            Account.Id id = Account.ensure(this);
            String code = Account.request(this, id, "pairCode", new JSONArray(), 30000).getString("code");
            return "연결 코드  " + code + "\n10분 동안 한 번 사용할 수 있어요.";
        }));
        show(getIntent().getBooleanExtra("account", false));   // the pet bubble's Aimon 계정 opens 계정
        pendingUpdate = getIntent().getBooleanExtra("update", false);
        run(() -> { account(); return ""; });
        checkUpdate(false);
    }

    /* ------------------------------------------------------------ layout */

    private LinearLayout section() {
        LinearLayout s = new LinearLayout(this); s.setOrientation(LinearLayout.VERTICAL); panel.addView(s); return s;
    }

    private Button tab(LinearLayout row, String title, boolean account) {
        Button b = new Button(this); b.setText(title);
        b.setOnClickListener(v -> show(account));
        row.addView(b, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        return b;
    }

    private void show(boolean account) {
        accountTab.setVisibility(account ? View.VISIBLE : View.GONE);
        petTab.setVisibility(account ? View.GONE : View.VISIBLE);
        accountButton.setTypeface(account ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        petButton.setTypeface(account ? Typeface.DEFAULT : Typeface.DEFAULT_BOLD);
        accountButton.setEnabled(!account); petButton.setEnabled(account);
    }

    private TextView text(LinearLayout to, String text, int size) {
        TextView view = new TextView(this); view.setText(text); view.setTextSize(size);
        view.setPadding(0, 12, 0, 12); to.addView(view); return view;
    }

    private Button button(LinearLayout to, String title, View.OnClickListener click) {
        Button b = new Button(this); b.setText(title); b.setOnClickListener(click); to.addView(b); return b;
    }

    /* ------------------------------------------------------------ account (worker thread) */

    private void account() throws Exception {
        Account.Id id = Account.ensure(this);
        JSONObject v = Account.request(this, id, "whoami", new JSONArray(), 30000);
        JSONArray list = v.getJSONArray("devices");
        long now = v.optLong("now", System.currentTimeMillis());
        StringBuilder lines = new StringBuilder();
        for (int i = 0; i < list.length(); i++) {
            JSONObject d = list.getJSONObject(i);
            lines.append("pc".equals(d.optString("kind")) ? "PC   " : "폰   ").append(d.optString("name")).append("   ")
                 .append(d.optBoolean("me") ? "(이 기기)" : ago(now - d.optLong("seen"))).append('\n');
        }
        String email = v.optString("email");
        String expLine = "Tailmon EXP " + v.optLong("exp") + "  ·  연결된 기기 " + list.length() + "대";
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            who.setText(email.isEmpty() ? "Google 로그인 전 (이 폰만의 계정)" : email);
            exp.setText(expLine);
            devices.setText(lines.toString().trim());
        });
    }

    private static String ago(long ms) {
        long m = ms / 60000;
        if (m < 1) return "방금";
        if (m < 60) return m + "분 전";
        if (m < 48 * 60) return (m / 60) + "시간 전";
        return (m / 1440) + "일 전";
    }

    private void askCode() {
        EditText code = new EditText(this); code.setSingleLine();
        code.setInputType(InputType.TYPE_CLASS_NUMBER);
        code.setFilters(new InputFilter[]{new InputFilter.LengthFilter(6)});
        AlertDialog dialog = new AlertDialog.Builder(this).setTitle("6자리 연결 코드")
                .setMessage("연결하면 이 폰은 코드를 표시한 기기의 펫과 바로가기를 사용해요.")
                .setView(code).setNegativeButton("취소", null).setPositiveButton("연결", null).create();
        dialog.setOnShowListener(d -> dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String value = code.getText().toString();
            if (!value.matches("[0-9]{6}")) { code.setError("숫자 6자리를 입력하세요."); return; }
            dialog.dismiss();
            run(() -> {
                Account.join(this, value);
                TailmonService.keyChanged(this);
                account();
                return "기기를 연결했어요.";
            });
        }));
        dialog.show();
    }

    private interface Job { String execute() throws Exception; }
    private void run(Job job) {
        busy = true; status.setText("연결 중…"); refresh();
        worker.execute(() -> {
            String result;
            try { result = job.execute(); } catch (Exception e) { result = Account.message(e); }
            final String message = result;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                busy = false; status.setText(message); refresh();
                if (!message.isEmpty()) scroll.smoothScrollTo(0, 0);   // a result to read: the line is at the top
            });
        });
    }

    /* ------------------------------------------------------------ updates (Updater.java) */

    private void checkUpdate(boolean force) {
        if (force) version.setText("업데이트 확인 중…");
        updates.execute(() -> {
            String line = Updater.check(this, force || pendingUpdate);
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (!line.isEmpty() || force) version.setText("버전 1." + Updater.installed(this) + (line.isEmpty() ? "" : "  ·  " + line));
            });
        });
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent.getBooleanExtra("update", false)) { pendingUpdate = true; askedInstall = false; }
        if (intent.getBooleanExtra("account", false)) { show(true); run(() -> { account(); return ""; }); }
    }

    /* the update notification asked for Android's "install unknown apps" switch for Aimon (once) */
    private void askInstallPermission() {
        if (!getPackageManager().canRequestPackageInstalls())
            startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
    }

    /* ------------------------------------------------------------ overlay */

    private void enable() {
        TailmonService.turnOn(this);
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, 1);
        refresh();
    }

    private void refresh() {
        overlay.setText(TailmonService.enabled(this) ? "다른 앱 위의 펫 끄기" : "다른 앱 위에 펫 표시");
        showCode.setEnabled(!busy); join.setEnabled(!busy); login.setEnabled(!busy);
        String email = Account.email(this);
        login.setText(email.isEmpty() ? "Google 계정으로 로그인" : email + " (다른 계정으로 바꾸기)");
    }

    @Override protected void onResume() {
        super.onResume();
        if (pendingOverlay) {
            pendingOverlay = false;
            if (Settings.canDrawOverlays(this)) enable();
            else Toast.makeText(this, "펫을 표시하려면 다른 앱 위에 표시를 허용하세요.", Toast.LENGTH_LONG).show();
        } else if (TailmonService.enabled(this) && Settings.canDrawOverlays(this)) {
            TailmonService.start(this, TailmonService.START);
        }
        if (pendingUpdate) {   // asks for the switch once; back with it on, the update installs
            if (getPackageManager().canRequestPackageInstalls()) { checkUpdate(true); pendingUpdate = false; }
            else if (!askedInstall) { askedInstall = true; askInstallPermission(); }
            else pendingUpdate = false;
        }
        refresh();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state); state.putBoolean("overlay", pendingOverlay);
    }
    @Override protected void onDestroy() { worker.shutdown(); updates.shutdown(); super.onDestroy(); }
}
