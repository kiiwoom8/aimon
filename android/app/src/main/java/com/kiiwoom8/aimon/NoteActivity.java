package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputFilter;
import android.text.InputType;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/* The bubble's 메모 (docs/SERVER.md "메모"): a small dialog for a note and, optionally, its time ("15:30", "30분 뒤"). The note goes to
   the account's `notes` document through the server's noteAdd with a request id, kept until the server answers, so a retry after
   a lost connection is never a second note. When the time comes, the device that shows her shows a card (TailmonService
   notesCards). This activity is only the input: a service cannot show a dialog with a keyboard. */
public final class NoteActivity extends Activity {
    private EditText text, time;
    private TextView problem;
    private AlertDialog dialog;
    private String request = "", requestFor = "";   // the request id belongs to one (text, time) pair
    private boolean sending;

    /** the bubble's 메모 item */
    static void open(Context c) {
        c.startActivity(new Intent(c, NoteActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (!TailmonService.enabled(this) || !Account.signedIn(this)) {
            Toast.makeText(getApplicationContext(), Tx.t("N_NEED"), Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        final float d = getResources().getDisplayMetrics().density;
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * d);
        box.setPadding(pad, Math.round(8 * d), pad, 0);
        text = new EditText(this);
        text.setHint(Tx.t("N_TEXT_HINT"));
        text.setSingleLine(true);
        text.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        text.setFilters(new InputFilter[]{new InputFilter.LengthFilter(200)});
        box.addView(text, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        time = new EditText(this);
        time.setHint(Tx.t("N_TIME_HINT"));
        time.setSingleLine(true);
        time.setInputType(InputType.TYPE_CLASS_TEXT);
        time.setFilters(new InputFilter[]{new InputFilter.LengthFilter(24)});
        box.addView(time, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        problem = new TextView(this);
        problem.setTextColor(0xffc2410c);
        problem.setPadding(0, Math.round(6 * d), 0, Math.round(4 * d));
        box.addView(problem, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        dialog = new AlertDialog.Builder(this)
                .setTitle(Tx.t("N_TITLE"))
                .setView(box)
                .setPositiveButton(Tx.t("N_ADD"), null)   // set below: a failed send keeps the dialog
                .setNegativeButton(Tx.t("B_CLOSE"), (DialogInterface di, int which) -> finish())
                .setOnCancelListener(di -> finish())
                .create();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        dialog.show();
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> submit());
        text.requestFocus();
    }

    @Override protected void onDestroy() {
        if (dialog != null && dialog.isShowing()) dialog.dismiss();
        super.onDestroy();
    }

    private void submit() {
        if (sending) return;
        final String body = text.getText().toString().trim();
        if (body.isEmpty()) { text.requestFocus(); return; }
        final String typed = time.getText().toString();
        final int[] parsed = Notes.parseTime(typed);
        if (parsed == null) {
            problem.setText(Tx.t("N_BAD_TIME"));
            time.requestFocus();
            return;
        }
        problem.setText("");
        final long due = Notes.due(parsed, System.currentTimeMillis());
        final String key = body + "\n" + due;
        if (request.isEmpty() || !key.equals(requestFor)) { request = Notes.newRequest(); requestFor = key; }
        final String req = request;
        sending = true;
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
        final Context app = getApplicationContext();
        new Thread(() -> {
            String failed = null;
            try {
                Notes.add(app, req, body, due);
            } catch (Exception e) {
                failed = Account.message(e);
            }
            final String error = failed;
            new Handler(Looper.getMainLooper()).post(() -> {
                sending = false;
                if (error == null) {
                    Toast.makeText(app, Tx.t("N_ADDED"), Toast.LENGTH_SHORT).show();
                    finish();
                } else if (dialog != null && dialog.isShowing()) {
                    problem.setText(Tx.t("N_FAIL"));   // the same request id goes again on the next tap
                    dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true);
                }
            });
        }, "aimon-note").start();
    }
}
