package com.kiiwoom8.aimon;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;

import static org.junit.Assert.*;

/* The bubble's 메모 sheet (NoteSheet): the reminder chips' times, the server's order, and every state of the sheet drawn and laid
   out on a phone-sized screen (loading, empty, a full list, editing, a picked time, a failure, a deletion waiting for 실행 취소). */
@RunWith(AndroidJUnit4.class)
public class NoteSheetTest {
    private static long at(int dayOffset, int h, int m, int s) {
        Calendar c = Calendar.getInstance();
        c.set(Calendar.HOUR_OF_DAY, h);
        c.set(Calendar.MINUTE, m);
        c.set(Calendar.SECOND, s);
        c.set(Calendar.MILLISECOND, 0);
        c.add(Calendar.DAY_OF_MONTH, dayOffset);
        return c.getTimeInMillis();
    }

    @Test public void chipsGiveTheirTimes() {
        long now = at(0, 10, 15, 30);
        assertEquals(0, Notes.chipDue(Notes.R_NONE, -1, now));
        assertEquals(at(0, 10, 45, 0), Notes.chipDue(Notes.R_30, -1, now));
        assertEquals(at(0, 11, 15, 0), Notes.chipDue(Notes.R_60, -1, now));
        assertEquals(at(0, 13, 15, 0), Notes.chipDue(Notes.R_180, -1, now));
        assertEquals(at(1, 9, 0, 0), Notes.chipDue(Notes.R_MORNING, -1, now));
        assertEquals("a picked time later today", at(0, 10, 16, 0), Notes.chipDue(Notes.R_PICK, 10 * 60 + 16, now));
        assertEquals("the same minute is tomorrow", at(1, 10, 15, 0), Notes.chipDue(Notes.R_PICK, 10 * 60 + 15, now));
        assertEquals("an earlier time is tomorrow", at(1, 9, 0, 0), Notes.chipDue(Notes.R_PICK, 9 * 60, now));
        assertEquals("no picked time, no time", 0, Notes.chipDue(Notes.R_PICK, -1, now));
    }

    @Test public void labelsNameTheDay() {
        Tx.init(InstrumentationRegistry.getInstrumentation().getTargetContext());
        long now = at(0, 12, 0, 0);
        assertEquals(Tx.t("NT_TODAY", "15:30"), Notes.when(at(0, 15, 30, 0), now));
        assertEquals(Tx.t("NT_TOMORROW", "9:05"), Notes.when(at(1, 9, 5, 0), now));
        assertEquals(Tx.t("NT_YESTERDAY", "22:10"), Notes.when(at(-1, 22, 10, 0), now));
        String far = Notes.when(at(9, 8, 0, 0), now);
        assertTrue(far, far.endsWith(" 8:00") && !far.equals(Tx.t("NT_TODAY", "8:00")));
    }

    private static Notes.Item item(String id, String text, long due, long done, long at) {
        Notes.Item it = new Notes.Item();
        it.id = id; it.text = text; it.due = due; it.done = done; it.at = at;
        return it;
    }

    @Test public void listInTheServersOrder() {
        List<Notes.Item> l = new ArrayList<>();
        l.add(item("n00000001", "no time, older", 0, 0, 1));
        l.add(item("n00000002", "done first", 500, 100, 2));
        l.add(item("n00000003", "late", 300, 0, 3));
        l.add(item("n00000004", "done later", 0, 200, 4));
        l.add(item("n00000005", "no time, newer", 0, 0, 5));
        l.add(item("n00000006", "soon", 400, 0, 6));
        Notes.sort(l);
        String[] want = {"n00000003", "n00000006", "n00000001", "n00000005", "n00000004", "n00000002"};
        for (int i = 0; i < want.length; i++) assertEquals("position " + i, want[i], l.get(i).id);
    }

    private static int count(View v, Class<?> kind) {
        int n = kind.isInstance(v) && v.getVisibility() == View.VISIBLE ? 1 : 0;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) n += count(((ViewGroup) v).getChildAt(i), kind);
        return n;
    }

    private static EditText field(View v) {
        if (v instanceof EditText) return (EditText) v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            EditText e = field(((ViewGroup) v).getChildAt(i));
            if (e != null) return e;
        }
        return null;
    }

    private static int action(EditText e) { return e.getImeOptions() & EditorInfo.IME_MASK_ACTION; }

    private static boolean shows(View v, String text) {
        if (v.getVisibility() != View.VISIBLE) return false;
        if (v instanceof TextView && !(v instanceof EditText) && text.equals(((TextView) v).getText().toString())) return true;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) if (shows(((ViewGroup) v).getChildAt(i), text)) return true;
        return false;
    }

    private static void layout(View v, int w, int h) {
        v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
        v.layout(0, 0, w, h);
    }

    @Test public void sheetDrawsEveryState() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final List<String> calls = new ArrayList<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            NoteSheet s = new NoteSheet(c, new NoteSheet.Listener() {
                @Override public void send(Notes.Item item, String text, long due, String choice, int kind) { calls.add("send " + (item == null ? "-" : item.id) + " " + text + " " + due + " " + choice); }
                @Override public void toggle(Notes.Item item, boolean done) { calls.add("toggle " + item.id + " " + done); }
                @Override public void delete(Notes.Item item) { calls.add("delete " + item.id); }
                @Override public void move(Notes.Item item, String after) { calls.add("move " + item.id + " " + after); }
                @Override public void moveTo(Notes.Item item, int kind) { calls.add("moveTo " + item.id + " " + kind); }
                @Override public void pickTime(int minuteOfDay) { calls.add("pick"); }
                @Override public void closed(String draft) { calls.add("closed " + draft); }
                @Override public void listen() { calls.add("listen"); }
                @Override public boolean canListen() { return true; }
            });
            s.showTab(0);
            int w = 1080, h = 2200;
            layout(s, w, h);
            assertTrue("loading first", shows(s, Tx.t("NT_LOADING")));
            s.loadFailed();
            layout(s, w, h);
            assertTrue(shows(s, Tx.t("NT_LOAD_FAIL")));

            s.resumeEditing("n00000001", "지난 일 고침");   // before the list is known: kept for setItems
            s.setItems(new ArrayList<>());
            layout(s, w, h);
            assertEquals("a note not in the list leaves its text as a new note", "지난 일 고침", field(s).getText().toString());
            field(s).setText("");
            assertTrue("empty", shows(s, Tx.t("NT_EMPTY")));

            List<Notes.Item> l = new ArrayList<>();
            long now = System.currentTimeMillis();
            StringBuilder longText = new StringBuilder();
            for (int i = 0; i < 40; i++) longText.append("긴 메모 ");
            l.add(item("n00000001", "지난 일", now - 3600000, 0, 1));
            l.add(item("n00000002", "곧 할 일", now + 1800000, 0, 2));
            l.add(item("n00000003", longText.toString().trim(), 0, 0, 3));
            for (int i = 0; i < 40; i++) l.add(item(String.format("n1%07d", i), "할 일 " + i, 0, 0, 10 + i));
            l.add(item("n00000004", "끝낸 일", now + 7200000, now - 60000, 4));
            Notes.sort(l);
            s.setItems(l);
            layout(s, w, h);
            assertTrue(shows(s, Tx.t("NT_LEFT", 43)));
            assertTrue("the done notes have their heading", shows(s, Tx.t("N_DONE")));
            assertEquals("one field", 1, count(s, EditText.class));
            assertTrue("the mic shows when a recognizer answers", shows(s, "\uD83C\uDFA4"));
            assertEquals("the field starts as one line", 1, field(s).getMinLines());
            assertFalse("an empty field has no time chips", shows(s, Tx.t("NT_NO_TIME")));
            field(s).setText("a note");
            layout(s, w, h);
            assertFalse("text takes the mic's place with the send button", shows(s, "\uD83C\uDFA4"));
            assertTrue("text brings the time chips", shows(s, Tx.t("NT_NO_TIME")));
            assertEquals("text does not raise the field", 1, field(s).getMinLines());
            field(s).setText("");
            layout(s, w, h);
            assertTrue("emptied, the mic is back", shows(s, "\uD83C\uDFA4"));
            s.heard("hello");
            layout(s, w, h);
            assertTrue("after dictation the mic stays for the next burst", shows(s, "\uD83C\uDFA4"));
            field(s).setText("");
            assertEquals("할 일: the keyboard's action key is Send", EditorInfo.IME_ACTION_SEND, action(field(s)));
            View sheet = s.getChildAt(0);
            assertTrue("a long list scrolls inside the screen", sheet.getHeight() <= h && sheet.getHeight() > h / 2);

            // a short screen (the keyboard up): the composer still shows
            layout(s, w, 700);
            assertTrue(sheet.getHeight() <= 700);

            s.startEditing(l.get(1));
            layout(s, w, h);
            assertTrue("editing", shows(s, Tx.t("NT_EDITING")));
            assertNull("an edit only opened is not kept", s.editingId());
            s.heard(" 내일까지 ");
            assertEquals("a changed edit is kept", "n00000002", s.editingId());
            assertEquals("what was heard follows the text at the caret", "곧 할 일 내일까지", field(s).getText().toString());
            s.picked(23 * 60 + 59);
            layout(s, w, h);
            s.failed(Tx.t("NT_GONE"), true);
            layout(s, w, h);
            assertFalse("a note gone elsewhere ends the edit", shows(s, Tx.t("NT_EDITING")));
            assertTrue(shows(s, Tx.t("NT_GONE")));

            s.startEditing(l.get(0));
            s.back();   // leaves the edit, not the sheet
            assertFalse(shows(s, Tx.t("NT_EDITING")));

            // an edit left by leaving the app comes back with its text (NoteActivity's noteEdit)
            s.resumeEditing("n00000001", "지난 일 고침");
            assertTrue("the edit is back", shows(s, Tx.t("NT_EDITING")));
            assertEquals("지난 일 고침", field(s).getText().toString());
            assertEquals("n00000001", s.editingId());
            s.back();
            s.resumeEditing("nope", "x");
            assertFalse("a note no longer there resumes no edit", shows(s, Tx.t("NT_EDITING")));

            s.showTab(1);
            assertNotEquals("메모장: Enter is a line break", EditorInfo.IME_ACTION_SEND, action(field(s)));
            s.showTab(0);
            for (String call : calls) assertFalse(calls.toString(), call.startsWith("closed"));

            s.close();
            assertTrue(calls.toString(), calls.get(calls.size() - 1).startsWith("closed"));
        });
    }
}
