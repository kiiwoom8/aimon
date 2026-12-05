package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.TimePickerDialog;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.WindowInsetsController;
import android.widget.Toast;

import org.json.JSONObject;

import java.util.HashMap;
import java.util.Map;

/* The bubble's 메모 (docs/SERVER.md "메모", docs/ANDROID.md "메모"): holds NoteSheet, the sheet with the account's notes and the
   composer, and makes its calls. Every change names a request id kept until the server answers (by what the user asked:
   a retry of the same text and chip is the same request, with the same time), so a retry after a lost connection is never a
   second note. Every answer is the whole list: it goes to Notes.remember, which redraws the sheet (as does a change the long
   poll hears from the PC or the web page). When a note's time comes, the device that shows her shows a card (TailmonService
   notesCards). An activity, as a service cannot show a keyboard; it ends when the sheet closes or the user leaves it, keeping
   an unsent note as the next draft. */
public final class NoteActivity extends Activity implements NoteSheet.Listener {
    private static final String DRAFT = "noteDraft";

    private NoteSheet sheet;
    private final Runnable reload = () -> { if (sheet != null) sheet.reload(); };
    private final Map<String, String[]> pending = new HashMap<>();   // what the user asked -> {request id, time}
    private boolean ended;

    /** the bubble's 메모 item */
    static void open(Context c) {
        c.startActivity(new Intent(c, NoteActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (!TailmonService.enabled(this) || !Account.signedIn(this)) {
            Toast.makeText(getApplicationContext(), Tx.t("N_NEED"), Toast.LENGTH_LONG).show();
            ended = true;
            finish();
            return;
        }
        sheet = new NoteSheet(this, this);
        setContentView(sheet);
        barsLike(PetBubble.themeOf(this).surface);
        sheet.setDraft(Account.cache(this).getString(DRAFT, ""));
        Notes.watch(reload);
        sheet.reload();   // the last list at once, or 불러오는 중
        sheet.open();
        final Context app = getApplicationContext();
        new Thread(() -> {
            try { Notes.remember(app, Notes.view(app)); }
            catch (Exception e) { runOnUiThread(() -> { if (sheet != null) sheet.loadFailed(); }); }
        }, "aimon-notes").start();
    }

    /* the navigation bar in the sheet's colour, its buttons dark on a light sheet */
    private void barsLike(int surface) {
        getWindow().setNavigationBarColor(surface);
        int r = (surface >> 16) & 0xff, g = (surface >> 8) & 0xff, b = surface & 0xff;
        boolean light = 0.2126f * r + 0.7152f * g + 0.0722f * b > 140;
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) c.setSystemBarsAppearance(light ? WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS : 0,
                    WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
        } else {
            View decor = getWindow().getDecorView();
            int f = decor.getSystemUiVisibility();
            decor.setSystemUiVisibility(light ? f | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR : f & ~View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        }
    }

    @Override public void onBackPressed() {
        if (sheet != null) sheet.back();
        else super.onBackPressed();
    }

    /* leaving it (home, another app, the screen off) ends it: the deletion waiting for its undo goes, the text is kept */
    @Override protected void onStop() {
        super.onStop();
        if (sheet != null && !isChangingConfigurations() && !ended) {
            sheet.flushDelete();
            keepDraft(sheet.draftNow());
            ended = true;
            finish();
        }
    }

    @Override protected void onDestroy() {
        if (Notes.watching(reload)) Notes.watch(null);
        sheet = null;
        super.onDestroy();
    }

    private void keepDraft(String draft) {
        Account.cache(this).edit().putString(DRAFT, draft == null ? "" : draft.trim().isEmpty() ? "" : draft).apply();
    }

    /* ------------------------------------------------------------ NoteSheet.Listener */

    @Override public void send(Notes.Item item, String text, long due, String choice) {
        final String key = (item == null ? "add" : "set " + item.id) + "\n" + text + "\n" + choice;
        String[] p = pending.get(key);
        if (p == null) {
            p = new String[]{Notes.newRequest(), String.valueOf(due)};
            pending.put(key, p);
        }
        final String req = p[0];
        final long when = Long.parseLong(p[1]);   // a retry keeps the time of the first try ("30분 뒤" from then)
        final Context app = getApplicationContext();
        new Thread(() -> {
            Exception failure = null;
            try {
                JSONObject v;
                if (item == null) v = Notes.add(app, req, text, when);
                else {
                    JSONObject patch = new JSONObject();
                    if (!text.equals(item.text)) patch.put("text", text);
                    if (when >= 0) patch.put("due", when);
                    v = Notes.set(app, req, item.id, patch);
                }
                Notes.remember(app, v);
            } catch (Exception e) {
                failure = e;
            }
            final Exception error = failure;
            runOnUiThread(() -> {
                if (error == null || Notes.gone(error)) pending.remove(key);
                if (sheet == null) return;
                if (error == null) sheet.sent();
                else sheet.failed(Notes.problem(error), Notes.gone(error));
            });
        }, "aimon-note").start();
    }

    @Override public void toggle(Notes.Item item, boolean done) {
        change("done " + item.id + " " + done, item.id, () -> {
            JSONObject patch = new JSONObject();
            patch.put("done", done ? 1 : 0);
            return patch;
        });
    }

    @Override public void delete(Notes.Item item) {
        change("del " + item.id, item.id, null);
    }

    /* a tick or a deletion: drawn already; a failure draws the list as it was and says why (a note already gone says nothing) */
    private interface Patch { JSONObject make() throws Exception; }

    private void change(final String key, final String id, final Patch patch) {
        String[] p = pending.get(key);
        if (p == null) {
            p = new String[]{Notes.newRequest(), "0"};
            pending.put(key, p);
        }
        final String req = p[0];
        final Context app = getApplicationContext();
        new Thread(() -> {
            Exception failure = null;
            try {
                Notes.remember(app, patch == null ? Notes.del(app, req, id) : Notes.set(app, req, id, patch.make()));
            } catch (Exception e) {
                failure = e;
                if (Notes.gone(e)) try { Notes.remember(app, Notes.view(app)); } catch (Exception ignored) { /* the next read */ }
            }
            final Exception error = failure;
            runOnUiThread(() -> {
                if (error == null || Notes.gone(error)) pending.remove(key);
                if (sheet == null || error == null) return;
                sheet.reload();
                if (!Notes.gone(error)) sheet.failed(Notes.problem(error), false);
            });
        }, "aimon-note").start();
    }

    @Override public void pickTime(int minuteOfDay) {
        if (ended) return;
        new TimePickerDialog(this, (view, h, m) -> { if (sheet != null) sheet.picked(h * 60 + m); },
                minuteOfDay / 60, minuteOfDay % 60, android.text.format.DateFormat.is24HourFormat(this)).show();
    }

    @Override public void closed(String draft) {
        keepDraft(draft);
        ended = true;
        finish();
        overridePendingTransition(0, 0);
    }
}
