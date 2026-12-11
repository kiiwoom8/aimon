package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.TimePickerDialog;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.speech.RecognizerIntent;
import android.view.View;
import android.view.WindowInsetsController;
import android.widget.Toast;

import java.util.ArrayList;

import org.json.JSONObject;

/* The bubble's 메모 (docs/SERVER.md "메모", docs/ANDROID.md "메모"): holds NoteSheet, the sheet with the account's notes and the
   composer. Its changes go to NoteOutbox, which saves them on the phone at once and sends them when it can, so the sheet never
   waits for the network. Every answer is the whole list: it goes to Notes.remember, which redraws the sheet (as does a change
   the long poll hears from the PC or the web page). When a note's time comes, the device that shows her shows a card (TailmonService
   notesCards). An activity, as a service cannot show a keyboard; it ends when the sheet closes or the user leaves it, keeping
   an unsent note as the next draft. */
public final class NoteActivity extends Activity implements NoteSheet.Listener {
    private static final String DRAFT = "noteDraft";
    // a change of a note left unsaved when the user left: "<id>\n<text>" (미나미's audit: home or another app lost it)
    private static final String EDIT = "noteEdit";
    private static final int VOICE = 7;
    private boolean listening;   // the speech recognizer is in front: leaving for it does not end the sheet
    private boolean browsing;    // the browser shows Google's consent page for the 달력 tab: the same
    private boolean sending;     // Google Keep's share sheet is in front: the same
    private String held = "";    // a change left unsent that a share found waiting: it is not restored now and goes back when this sheet ends
    static final String KEEP_PKG = "com.google.android.keep";

    private NoteSheet sheet;
    private final Runnable reload = () -> { if (sheet != null) { sheet.reload(); pullDraft(); } };
    // the draft text this phone last pushed or showed: the account's draft replaces the field only while it still holds that
    private static final String SYNCED = "noteDraftSynced";
    private boolean ended;

    /** the bubble's 메모 item */
    static void open(Context c) {
        c.startActivity(new Intent(c, NoteActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    /** a calendar reminder's tap or card: the 달력 tab on that day (the pet may be off: the sheet needs only the account) */
    static void openCalendar(Context c, String day) {
        c.startActivity(CalRemind.openIntent(c, day));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Tx.init(this);
        if (Account.modules(this).optInt("note", 1) == 0) {   // the Note module is off: it only hides, nothing is read, written or deleted
            Toast.makeText(getApplicationContext(), Tx.t("N_MODULE_OFF"), Toast.LENGTH_LONG).show();
            ended = true;
            finish();
            return;
        }
        // The alias .NoteShare is open to every app, so what comes through it is only a shared text (EXTRA_TEXT and EXTRA_SUBJECT):
        // none of this activity's own extras (the 달력 tab's day) is read from it.
        boolean viaAlias = getComponentName() != null && getComponentName().getClassName().endsWith(".NoteShare");
        final String shared = viaAlias ? sharedText(getIntent()) : null;
        final String calDay = viaAlias ? null : getIntent().getStringExtra("calDay");
        // a calendar card and a shared text (the 아이몬 메모 share target) need only the account, not the pet
        if ((!TailmonService.enabled(this) && calDay == null && shared == null) || !Account.signedIn(this)) {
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
        if (calDay != null) sheet.openCalendar(calDay);   // a reminder: the 달력 tab on its day
        if (shared != null) {   // Share -> 아이몬 메모: the text is in the 메모 tab's field, not saved until the add button
            held = Account.cache(this).getString(EDIT, "");   // an unsent change stays saved: it is not brought back now, but not thrown away
            sheet.showTab(1);
            sheet.putShared(shared);
        }
        String edit = Account.cache(this).getString(EDIT, "");
        if (!edit.isEmpty() && shared == null) {   // the change left unsaved last time, in the composer again
            Account.cache(this).edit().remove(EDIT).apply();
            int nl = edit.indexOf('\n');
            if (nl > 0) sheet.resumeEditing(edit.substring(0, nl), edit.substring(nl + 1));
        }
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

    @Override protected void onResume() {
        super.onResume();
        if (browsing) { browsing = false; Cal.returned(); }   // back from the consent page: 달력 checks the grant once
        sending = false;
    }

    /** 달력 tab: Google's consent page in the browser (no in-app browser on the phone; Cal.watchConnect hears the grant) */
    @Override public void browse(String url) {
        if (ended || url == null || url.isEmpty()) return;
        try {
            browsing = true;
            Cal.browsed();
            startActivity(new Intent(Intent.ACTION_VIEW, android.net.Uri.parse(url)));
        } catch (Exception e) {
            browsing = false;
            Toast.makeText(this, Tx.t("CAL_NO_BROWSER"), Toast.LENGTH_LONG).show();
        }
    }

    /* leaving it (home, another app, the screen off) ends it: the deletion waiting for its undo goes, the text is kept */
    @Override protected void onStop() {
        super.onStop();
        if (sheet == null || isChangingConfigurations() || ended) return;
        // kept on every stop, the recognizer's too: Android may end the process while it is in front (미나미 #27)
        keepNow();
        pushDraft();
        if (listening || browsing || sending) return;   // the recognizer, the browser or Keep covers it; the answer comes back here
        sheet.flushDelete();
        ended = true;
        finish();
    }

    @Override protected void onDestroy() {
        if (Notes.watching(reload)) Notes.watch(null);
        if (NoteOutbox.watching(refused)) NoteOutbox.watch(null);
        sheet = null;
        super.onDestroy();
    }

    /* the draft and a change in progress (it comes back next time) */
    private void keepNow() {
        keepDraft(sheet.draftNow());
        String id = sheet.editingId();
        Account.cache(this).edit().putString(EDIT, id == null ? held : id + "\n" + sheet.editingText()).apply();
    }

    /* the sheet holds the change again, or it ends: the saved change is what a share found waiting (none: nothing to bring back) */
    private void dropEdit() {
        android.content.SharedPreferences.Editor e = Account.cache(this).edit();
        if (held.isEmpty() || (sheet != null && sheet.editingText() != null)) e.remove(EDIT);
        else e.putString(EDIT, held);
        e.apply();
    }

    private static final int SHARE_MAX = 10000;   // the 메모장's limit (NoteSheet.LIMIT_MEMO)

    /* what another app shared: its subject (Keep puts a note's title there) above its text unless the text starts with it, cut to the
       limit; null when nothing readable came */
    private static String sharedText(Intent in) {
        if (in == null || !Intent.ACTION_SEND.equals(in.getAction())) return null;
        String text = "", subject = "";
        try {
            CharSequence t = in.getCharSequenceExtra(Intent.EXTRA_TEXT), s = in.getCharSequenceExtra(Intent.EXTRA_SUBJECT);
            if (t != null) text = t.toString().trim();
            if (s != null) subject = s.toString().trim();
        } catch (RuntimeException e) {
            return null;   // an extra of a kind this app cannot read
        }
        if (!subject.isEmpty() && !text.startsWith(subject)) text = text.isEmpty() ? subject : subject + "\n" + text;
        if (text.length() > SHARE_MAX) {
            int cut = Character.isHighSurrogate(text.charAt(SHARE_MAX - 1)) ? SHARE_MAX - 1 : SHARE_MAX;
            text = text.substring(0, cut);
        }
        return text.isEmpty() ? null : text;
    }

    /* 500 ms after the last keystroke, not only when the screen goes away: a crash or a killed process loses nothing typed
       (Kim 2026-12-10: "auto save typing contents") */
    @Override public void typing() {
        if (sheet != null && !ended) { keepNow(); pushDraft(); }
    }

    private String synced() {
        return Account.cache(this).getString(SYNCED, "");
    }

    private void setSynced(String t) {
        Account.cache(this).edit().putString(SYNCED, t).apply();
    }

    /* the account's draft (typed on another device) goes into an empty field, or one still holding what was last synced; text
       typed here since stays and goes up with the next pause */
    private void pullDraft() {
        String remote = Notes.remoteDraft();
        if (remote == null || sheet == null || ended) return;
        String sy = synced();
        if (remote.equals(sy)) return;
        String cur = sheet.draftNow();
        if (!cur.isEmpty() && !cur.equals(sy)) return;
        setSynced(remote);
        sheet.replaceDraft(remote);
        keepDraft(remote);
    }

    private void pushDraft() {
        if (sheet == null) return;
        final String text = sheet.draftNow().trim().isEmpty() ? "" : sheet.draftNow();
        if (text.equals(synced())) return;
        final int k = sheet.kindNow();
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                Notes.draft(app, k, text);
                setSyncedApp(app, text);
            } catch (Exception ignored) { /* offline or an older server: the next pause tries again */ }
        }, "aimon-draft").start();
    }

    private static void setSyncedApp(Context app, String t) {
        Account.cache(app).edit().putString(SYNCED, t).apply();
    }

    private void keepDraft(String draft) {
        Account.cache(this).edit().putString(DRAFT, draft == null ? "" : draft.trim().isEmpty() ? "" : draft).apply();
    }

    /* ------------------------------------------------------------ NoteSheet.Listener */

    @Override public void send(Notes.Item item, String text, long due, String choice, int kind) {
        send(item, text, due, choice, kind, item == null ? 0 : item.pin, item == null ? 0 : item.c);
    }

    @Override public void send(Notes.Item item, String text, long due, String choice, int kind, int pin, int colour) {
        final Context app = getApplicationContext();
        if (item == null) {
            NoteOutbox.add(app, Notes.newNoteId(), text, due, kind, pin, colour);
            setSynced(sheet != null ? sheet.draftNow() : text);   // the server clears the draft with the add; until then a draft read before it is not put back
        }
        else {
            try {
                JSONObject patch = new JSONObject();
                if (!text.equals(item.text)) patch.put("text", text);
                if (due >= 0) patch.put("due", due);
                if (Notes.feat() >= 2) {   // a server without them would refuse the keys
                    if (pin != item.pin) patch.put("pin", pin);
                    if (colour != item.c) patch.put("c", colour);
                }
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

    /* a change with no composer: a ticked checklist line (text), pin, colour, to / from the archive */
    @Override public void change(Notes.Item item, JSONObject patch) {
        if (patch.has("arc") && patch.optInt("arc") == 1) Notes.arcHold(item);   // the note is kept for a restore before the archive is read
        NoteOutbox.set(getApplicationContext(), item.id, patch);
    }

    /* 보관함: asked of the server (an older one has no archive, and no button for it) */
    @Override public void loadArchive() {
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                java.util.List<Notes.Item> list = Notes.items(Notes.arcView(app).optJSONArray("items"));
                Notes.rememberArc(list);
                runOnUiThread(() -> { if (sheet != null && !ended) sheet.archiveLoaded(list); });
            } catch (Exception e) {
                runOnUiThread(() -> { if (sheet != null && !ended) sheet.archiveFailed(); });
            }
        }, "aimon-notes-arc").start();
    }

    /* Keep으로 보내기: Keep's own share target takes the text (it needs no account of ours) */
    @Override public boolean canKeep() {
        try { return getPackageManager().resolveActivity(keepIntent("x"), 0) != null; }
        catch (Exception e) { return false; }
    }

    /* 클립보드 보내기 (Handoff, ClipActivity; the bubble's item moved here 2026-12-12): ClipActivity comes to the front for a moment, reads
       the clipboard once it has the focus (Android 10+ lets only the app in front read it) and sends it; the sheet stays */
    @Override public boolean canClip() { return Account.signedIn(this) && Handoff.moduleOn(this, "clip"); }

    @Override public void sendClip() {
        if (ended) return;
        sending = true;
        ClipActivity.start(this);
    }

    private static Intent keepIntent(String text) {
        return new Intent(Intent.ACTION_SEND).setType("text/plain").setPackage(KEEP_PKG).putExtra(Intent.EXTRA_TEXT, text);
    }

    @Override public void keep(String text) {
        if (ended || text == null || text.trim().isEmpty()) return;
        try {
            sending = true;
            startActivity(keepIntent(text));
        } catch (Exception e) {
            sending = false;
            Toast.makeText(this, Tx.t("NT_KEEP_NONE"), Toast.LENGTH_LONG).show();
        }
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

    /** 음성으로 적기: the system's recognizer (Google's on most phones; no microphone permission of our own), in the app's
     *  language; the sheet stays while it is in front */
    @Override public void listen() {
        if (ended || listening) return;
        int l = Tx.lang();
        Intent i = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH)
                .putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)
                .putExtra(RecognizerIntent.EXTRA_LANGUAGE, l == 1 ? "en-US" : l == 2 ? "ja-JP" : "ko-KR")
                .putExtra(RecognizerIntent.EXTRA_PROMPT, Tx.t("NT_VOICE_PROMPT"));
        try {
            listening = true;
            startActivityForResult(i, VOICE);
        } catch (Exception e) {
            listening = false;
            Toast.makeText(this, Tx.t("NT_VOICE_NONE"), Toast.LENGTH_LONG).show();
        }
    }

    @Override public boolean canListen() {
        try { return getPackageManager().resolveActivity(new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH), 0) != null; }
        catch (Exception e) { return false; }
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != VOICE) return;
        listening = false;
        dropEdit();   // the open sheet holds the edit again: none to bring back later
        if (result != RESULT_OK || data == null || sheet == null) return;
        ArrayList<String> heard = data.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS);
        if (heard != null && !heard.isEmpty()) sheet.heard(heard.get(0));
    }

    @Override public void closed(String draft) {
        dropEdit();   // closed on purpose: a change not saved is let go (one a share found waiting stays)
        keepDraft(draft);
        ended = true;
        finish();
        overridePendingTransition(0, 0);
    }
}
