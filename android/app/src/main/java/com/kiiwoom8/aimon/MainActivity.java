package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.view.View;
import android.widget.*;
import org.json.JSONArray;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;

public final class MainActivity extends Activity {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private LinearLayout panel;
    private ScrollView scroll;
    private TextView status;
    private Button overlay, showCode, join, login;
    private boolean pendingOverlay, busy;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        pendingOverlay = state != null && state.getBoolean("overlay");
        scroll = new ScrollView(this);
        panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        int pad = (int)(24 * getResources().getDisplayMetrics().density);
        panel.setPadding(pad, pad, pad, pad);
        scroll.addView(panel); setContentView(scroll);
        text("Aimon", 32);
        status = text("", 18);
        overlay = button("", v -> {
            if (TailmonService.enabled(this)) { TailmonService.turnOff(this); refresh(); return; }
            if (Settings.canDrawOverlays(this)) enable();
            else {
                pendingOverlay = true;
                startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName())));
            }
        });
        button("바로가기", v -> startActivity(new Intent(this, ShortcutsActivity.class)));
        text("Google 계정", 22);
        text("PC와 폰에서 같은 Google 계정으로 로그인하면 펫, 경험치, 바로가기를 함께 써요. 펫은 한 번에 한 기기에만 나타나요.", 16);
        login = button("", v -> run(() -> {
            String email = Account.login(this, url -> runOnUiThread(() -> {
                status.setText("브라우저에서 Google 로그인을 마치고 '연결'을 누르세요…");
                startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            }));
            TailmonService.keyChanged(this);
            return email + " 계정으로 로그인됐어요.";
        }));
        text("기기 연결", 22);
        text("로그인 대신 코드로도 연결할 수 있어요: PC 트레이에서 기기 연결을 열고, 이 폰에 PC 코드를 입력하세요.", 16);
        join = button("다른 기기의 코드 입력", v -> askCode());
        showCode = button("이 폰의 연결 코드 보기", v -> run(() -> {
            Account.Id id = Account.ensure(this);
            String code = Account.request(this, id, "pairCode", new JSONArray(), 30000).getString("code");
            return "연결 코드  " + code + "\n10분 동안 한 번 사용할 수 있어요.";
        }));
        run(() -> {
            Account.Id id = Account.ensure(this);
            org.json.JSONObject who = Account.request(this, id, "whoami", new JSONArray(), 30000);
            int devices = who.getJSONArray("devices").length();
            String email = who.optString("email");
            return (email.isEmpty() ? "Google 로그인 전" : email) + " · 기기 " + devices + "대 · EXP " + who.optLong("exp");
        });
    }

    private TextView text(String text, int size) {
        TextView view = new TextView(this); view.setText(text); view.setTextSize(size);
        view.setPadding(0, 12, 0, 12); panel.addView(view); return view;
    }

    private Button button(String title, View.OnClickListener click) {
        Button b = new Button(this); b.setText(title); b.setOnClickListener(click); panel.addView(b); return b;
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
                scroll.smoothScrollTo(0, 0);   // the result line is at the top
            });
        });
    }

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
        refresh();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state); state.putBoolean("overlay", pendingOverlay);
    }
    @Override protected void onDestroy() { worker.shutdown(); super.onDestroy(); }
}
