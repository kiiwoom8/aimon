package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.SharedPreferences;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;

/* "Text overlap" (2026-12-12): the notes sheet in 한 / 영 / 日, at 320, 360 and 412 dp wide and the account's text sizes 1.0 and 1.3
   (`tsize` 0 and 2), with a coloured, pinned, checklist and labelled note, an edit with the colour dots open, the 보관함 and the
   calendar tab: no text cut off, wider or taller than its box, no view out of its parent or over its neighbour (LayoutCheck). */
@RunWith(AndroidJUnit4.class)
public class NoteSheetFitTest {
    private static Notes.Item item(String id, int k, String text, long due, long done, int pin, int c, long at) {
        Notes.Item it = new Notes.Item();
        it.id = id; it.k = k; it.text = text; it.due = due; it.done = done; it.pin = pin; it.c = c; it.at = at;
        return it;
    }

    private static void layout(View v, int w, int h) {
        v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
        v.layout(0, 0, w, h);
    }

    /* a visible text that starts with `start`, tapped */
    private static boolean tap(View v, String start) {
        if (v.getVisibility() != View.VISIBLE) return false;
        if (v instanceof TextView && !(v instanceof android.widget.EditText) && ((TextView) v).getText().toString().contains(start)) return v.performClick();
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) if (tap(((ViewGroup) v).getChildAt(i), start)) return true;
        return false;
    }

    private static void check(List<String> found, String where, NoteSheet s, int w, int h) {
        layout(s, w, h);
        for (String p : LayoutCheck.problems(s)) found.add(where + ": " + p);
    }

    /* `hdp` is the sheet's room: 760 = a tall phone, 400 = a phone with the keyboard up */
    private static void run(Context c, int lang, int tsize, int dp, int hdp, List<String> found) throws Exception {
        float d = c.getResources().getDisplayMetrics().density;
        int w = Math.round(dp * d), h = Math.round(hdp * d);
        String where = new String[]{"ko", "en", "ja"}[lang] + " ts" + tsize + " " + dp + "x" + hdp + "dp";
        SharedPreferences cache = Account.cache(c);
        cache.edit().putString("pet", new JSONObject().put("lang", new String[]{"ko", "en", "ja"}[lang]).put("tsize", tsize).toString())
                .putInt("noteTab", 0).apply();
        Tx.init(c);
        Notes.remember(c, new JSONObject().put("now", System.currentTimeMillis()).put("seq", 1).put("feat", 2).put("arc", 3).put("items", new JSONArray()));
        NoteSheet s = new NoteSheet(c, new NoteSheet.Listener() {
            @Override public void send(Notes.Item item, String text, long due, String choice, int kind) {}
            @Override public void toggle(Notes.Item item, boolean done) {}
            @Override public void delete(Notes.Item item) {}
            @Override public void move(Notes.Item item, String after) {}
            @Override public void moveTo(Notes.Item item, int kind) {}
            @Override public void pickTime(int minuteOfDay) {}
            @Override public void closed(String draft) {}
            @Override public void listen() {}
            @Override public boolean canListen() { return true; }
            @Override public boolean canKeep() { return true; }
        });
        long now = System.currentTimeMillis();
        List<Notes.Item> l = new ArrayList<>();
        l.add(item("n00000001", 0, "치과 예약 #병원", now + 86400000L, 0, 1, 4, 1));
        l.add(item("n00000002", 0, "Call the bank about the card #errands", now - 3600000, 0, 0, 0, 2));
        l.add(item("n00000003", 0, "끝낸 일", 0, now - 60000, 0, 0, 3));
        l.add(item("n00000004", 1, "[ ] milk #shop\n[x] eggs\n[x] bread\n[x] 커피 #shop\n[ ] 영수증", 0, 0, 1, 8, 4));
        l.add(item("n00000005", 1, "회의 메모\nAction items #work #q4", 0, 0, 0, 11, 5));
        Notes.sort(l);
        s.setItems(l);
        for (int tab = 0; tab <= 1; tab++) {
            s.showTab(tab);
            check(found, where + " tab" + tab, s, w, h);
            s.startEditing(l.get(tab == 0 ? 0 : 3));
            check(found, where + " tab" + tab + " editing", s, w, h);
            tap(s, Tx.t("NT_COLOR"));   // the twelve dots
            check(found, where + " tab" + tab + " colours", s, w, h);
            s.back();
        }
        s.showTab(1);
        tap(s, Tx.t("NT_ARC_OPEN", 3));
        List<Notes.Item> arc = new ArrayList<>();
        arc.add(item("n00000006", 1, "old note #work", 0, 0, 0, 5, 6));
        s.archiveLoaded(arc);
        check(found, where + " archive", s, w, h);
        s.back();
        s.showTab(2);
        check(found, where + " calendar", s, w, h);
    }

    @Test public void nothingIsCutOrOverlapsAtAnyWidth() throws Exception {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final SharedPreferences cache = Account.cache(c);
        final String pet = cache.getString("pet", null);
        final int tab = cache.getInt("noteTab", 0);
        final List<String> found = new ArrayList<>();
        final Exception[] failed = new Exception[1];
        try {
            InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
                try {
                    for (int lang = 0; lang < 3; lang++) for (int ts : new int[]{0, 2}) for (int dp : new int[]{320, 360, 412}) for (int hdp : new int[]{760, 400}) run(c, lang, ts, dp, hdp, found);
                } catch (Exception e) { failed[0] = e; }
            });
        } finally {
            SharedPreferences.Editor e = cache.edit().putInt("noteTab", tab);
            if (pet == null) e.remove("pet"); else e.putString("pet", pet);
            e.apply();
            Tx.init(c);
            try { Notes.remember(c, new JSONObject()); } catch (RuntimeException ignored) { /* the next real answer sets it */ }
        }
        if (failed[0] != null) throw failed[0];
        for (String p : found) android.util.Log.e("NoteSheetFit", p);   // one line each: the JUnit text is cut at 2 KB
        assertTrue(found.size() + " problems:\n" + String.join("\n", found), found.isEmpty());
    }
}
