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

/* The bubble's 메모 (docs/SERVER.md "메모", docs/ANDROID.md "메모"): holds NoteSheet, the sheet with the account's notes and the
   composer. Its changes go to NoteOutbox, which saves them on the phone at once and sends them when it can, so the sheet never
   waits for the network. Every answer is the whole list: it goes to Notes.remember, which redraws the sheet (as does a change
   the long poll hears from the PC or the web page). When a note's time comes, the device that shows her shows a card (TailmonService
   notesCards). An activity, as a service cannot show a keyboard; it ends when the sheet closes or the user leaves it, keeping
   an unsent note as the next draft. */
public final class NoteActivity extends Activity implements NoteSheet.Listener {
    private static final String DRAFT = "noteDraft";

    private NoteSheet sheet;
    private final Runnable reload = () -> { if (sheet != null) sheet.reload(); };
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
        NoteOutbox.watch(refused);
        sheet.reload();   // the saved list with the waiting changes at once, or 불러오는 중
        sheet.open();
        final Context app = getApplicationContext();
        NoteOutbox.kick(app);
        new Thread(() -> {
            try { Notes.remember(app, Notes.view(app)); }
            catch (Exception e) { runOnUiThread(() -> { if (sheet != null) sheet.loadFailed(); }); }   // says so only when nothing is saved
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
        if (NoteOutbox.watching(refused)) NoteOutbox.watch(null);
        sheet = null;
        super.onDestroy();
    }

    private void keepDraft(String draft) {
        Account.cache(this).edit().putString(DRAFT, draft == null ? "" : draft.trim().isEmpty() ? "" : draft).apply();
    }

    /* ------------------------------------------------------------ NoteSheet.Listener */

    @Override public void send(Notes.Item item, String text, long due, String choice, int kind) {
        final Context app = getApplicationContext();
        if (item == null) NoteOutbox.add(app, Notes.newNoteId(), text, due, kind);
        else {
            try {
                JSONObject patch = new JSONObject();
                if (!text.equals(item.text)) patch.put("text", text);
                if (due >= 0) patch.put("due", due);
                NoteOutbox.set(app, item.id, patch);
            } catch (Exception ignored) { /* a patch of two plain values */ }
        }
        if (sheet != null) sheet.sent();   // saved on the phone: no waiting for the network
    }

    @Override public void toggle(Notes.Item item, boolean done) {
        try {
            NoteOutbox.set(getApplicationContext(), item.id, new JSONObject().put("done", done ? 1 : 0));
        } catch (Exception ignored) { /* a plain value */ }
    }

    @Override public void move(Notes.Item item, String after) {
        try {
            NoteOutbox.set(getApplicationContext(), item.id, new JSONObject().put("after", after));
        } catch (Exception ignored) { /* a plain value */ }
    }

    @Override public void moveTo(Notes.Item item, int kind) {
        try {
            NoteOutbox.set(getApplicationContext(), item.id, new JSONObject().put("k", kind == 1 ? 1 : 0));
        } catch (Exception ignored) { /* a plain value */ }
    }

    @Override public void delete(Notes.Item item) {
        NoteOutbox.del(getApplicationContext(), item.id);
    }

    /* the server refused a change (the sheet is drawn from the outbox, so it is back to what the server holds): say why; a
       refused new note goes back into the composer when that is empty, else into the draft */
    private final NoteOutbox.Sink refused = (op, why) -> {
        if (sheet == null || ended) return false;
        if (op.op.equals("add")) {
            if (sheet.draftNow().trim().isEmpty()) sheet.setDraft(op.text);
            else NoteOutbox.keepText(getApplicationContext(), op.text);
        }
        sheet.failed(why, false);
        return true;
    };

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
