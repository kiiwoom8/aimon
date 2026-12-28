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
            tapText(s, Tx.t("M_RETRY"));
            layout(s, w, h);
            assertTrue("reading again", shows(s, Tx.t("NT_LOADING")));
            s.loadFailed();
            layout(s, w, h);
            float dp = c.getResources().getDisplayMetrics().density;
            for (String name : new String[]{"M_RETRY", "B_CLOSE", "NT_TAB_TODO", "NT_TAB_MEMO"})
                assertTrue(name + " is a 44 dp target: " + find(s, Tx.t(name)).getHeight(), find(s, Tx.t(name)).getHeight() >= Math.round(44 * dp) - 1);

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
            tapText(s, Tx.t("NT_CANCEL"));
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

    /* a sheet whose saves are answered at once, as NoteActivity answers them (the outbox takes them on the phone) */
    private static NoteSheet answering(Context c, final List<String> calls) {
        final NoteSheet[] sheet = new NoteSheet[1];
        sheet[0] = new NoteSheet(c, new NoteSheet.Listener() {
            @Override public void send(Notes.Item item, String text, long due, String choice, int kind) {
                calls.add("send " + (item == null ? "-" : item.id) + " " + text);
                sheet[0].sent();
            }
            @Override public void toggle(Notes.Item item, boolean done) {}
            @Override public void delete(Notes.Item item) {}
            @Override public void move(Notes.Item item, String after) {}
            @Override public void moveTo(Notes.Item item, int kind) { calls.add("moveTo " + item.id + " " + kind); }
            @Override public void pickTime(int minuteOfDay) {}
            @Override public void closed(String draft) { calls.add("closed " + draft); }
            @Override public void listen() {}
            @Override public boolean canListen() { return false; }
        });
        return sheet[0];
    }

    @Test public void copyLeavesTheNoteAlone() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final List<String> calls = new ArrayList<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            NoteSheet s = answering(c, calls);
            s.showTab(0);
            List<Notes.Item> l = new ArrayList<>();
            l.add(item("n00000001", "[ ] milk\n[x] eggs", 0, 0, 1));
            s.setItems(l);
            layout(s, 1080, 2200);
            described(s, Tx.t("NT_COPY")).performClick();
            layout(s, 1080, 2200);
            assertFalse("a copy does not open the note", shows(s, Tx.t("NT_EDITING")));
            s.startEditing(l.get(0));
            field(s).setText("typed, not saved");
            layout(s, 1080, 2200);
            described(s, Tx.t("NT_COPY")).performClick();
            layout(s, 1080, 2200);
            assertTrue("the edit stays open", shows(s, Tx.t("NT_EDITING")));
            assertEquals("typed, not saved", field(s).getText().toString());
            assertTrue("nothing is saved: " + calls, calls.isEmpty());
        });
    }

    private static View described(View v, String words) {
        if (v.getVisibility() != View.VISIBLE) return null;
        if (words.contentEquals(String.valueOf(v.getContentDescription()))) return v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            View d = described(((ViewGroup) v).getChildAt(i), words);
            if (d != null) return d;
        }
        return null;
    }

    private static TextView find(View v, String text) {
        if (v.getVisibility() != View.VISIBLE) return null;
        if (v instanceof TextView && !(v instanceof EditText) && text.equals(((TextView) v).getText().toString())) return (TextView) v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            TextView t = find(((ViewGroup) v).getChildAt(i), text);
            if (t != null) return t;
        }
        return null;
    }

    private static void tapText(View v, String text) {
        View t = find(v, text);
        assertNotNull(text, t);
        while (!t.hasOnClickListeners()) t = (View) t.getParent();
        t.performClick();
    }

    private static EditText holding(View v, String text) {
        if (v.getVisibility() != View.VISIBLE) return null;
        if (v instanceof EditText) return text.equals(((EditText) v).getText().toString()) ? (EditText) v : null;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            EditText e = holding(((ViewGroup) v).getChildAt(i), text);
            if (e != null) return e;
        }
        return null;
    }

    private static android.widget.ScrollView scrollOf(View v) {
        while (!(v instanceof android.widget.ScrollView)) v = (View) v.getParent();
        return (android.widget.ScrollView) v;
    }

    /* where v is drawn inside the scrolled content */
    private static int topIn(View v, android.widget.ScrollView scroll) {
        int top = 0;
        for (; v != scroll; v = (View) v.getParent()) top += v.getTop() + Math.round(v.getTranslationY());
        return top;
    }

    private static List<String> took(List<String> calls) {
        List<String> out = new ArrayList<>(calls);
        calls.clear();
        return out;
    }

    /* leaving an edit saves what was changed, 취소 drops it, and the edited row stays in view */
    @Test public void leavingAnEditSaves() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final List<String> calls = new ArrayList<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            List<Notes.Item> l = new ArrayList<>();
            for (int i = 1; i <= 30; i++) l.add(item(String.format("n2%07d", i), "할 일 " + i, 0, 0, i));
            Notes.sort(l);
            Notes.remember(c, l, System.currentTimeMillis());
            NoteSheet s = answering(c, calls);
            float dp = c.getResources().getDisplayMetrics().density;
            int w = Math.round(400 * dp), h = Math.round(640 * dp);   // a phone, whatever the emulator's density
            s.showTab(0);
            s.setItems(l);
            layout(s, w, h);

            s.startEditing(l.get(0));
            field(s).setText("하나");
            s.startEditing(l.get(1));
            assertEquals("another note: the first is saved", "[send n20000001 하나]", took(calls).toString());
            assertEquals("할 일 2", field(s).getText().toString());
            field(s).setText("둘");
            s.startEditing(l.get(1));
            assertEquals("its row again: saved", "[send n20000002 둘]", took(calls).toString());
            assertFalse(shows(s, Tx.t("NT_EDITING")));

            s.startEditing(l.get(2));
            s.back();
            assertEquals("nothing changed, nothing sent", "[]", took(calls).toString());
            s.startEditing(l.get(2));
            field(s).setText("셋");
            s.back();
            assertEquals("Back saves", "[send n20000003 셋]", took(calls).toString());
            assertFalse(shows(s, Tx.t("NT_EDITING")));
            s.startEditing(l.get(3));
            field(s).setText("넷");
            tapText(s, Tx.t("NT_CANCEL"));
            assertEquals("취소 drops the change", "[]", took(calls).toString());
            s.startEditing(l.get(3));
            field(s).setText("  ");
            s.back();
            assertEquals("an emptied note is not saved", "[]", took(calls).toString());
            assertFalse(shows(s, Tx.t("NT_EDITING")));

            field(s).setText("새 글");
            s.startEditing(l.get(4));
            field(s).setText("다섯");
            s.showTab(1);
            assertEquals("another tab: saved", "[send n20000005 다섯]", took(calls).toString());
            assertEquals("the unsent new note is still there", "새 글", field(s).getText().toString());
            s.showTab(0);
            field(s).setText("");
            s.startEditing(l.get(5));
            field(s).setText("여섯");
            tapText(s, Tx.t("NT_TO_MEMO"));
            assertEquals("to the other list: saved first", "[send n20000006 여섯, moveTo n20000006 1]", took(calls).toString());

            // the row being edited comes into view; one already in view does not move
            layout(s, w, h);
            View rowOf = s.findViewWithTag("n:n20000025");
            android.widget.ScrollView scroll = (android.widget.ScrollView) rowOf.getParent().getParent();
            s.startEditing(l.get(24));
            layout(s, w, h);
            rowOf = s.findViewWithTag("n:n20000025");
            assertTrue("edited row in view: " + rowOf.getTop() + " " + scroll.getScrollY() + " " + scroll.getHeight(),
                    rowOf.getTop() >= scroll.getScrollY() && rowOf.getBottom() <= scroll.getScrollY() + scroll.getHeight());
            int at = scroll.getScrollY();
            field(s).setText("스물다섯");
            tapText(s, Tx.t("NT_CANCEL"));
            layout(s, w, h);
            assertEquals("no jump on 취소", at, scroll.getScrollY());
            assertEquals("in view already: no move", 100, NoteSheet.revealY(100, 500, 200, 260, 8));
            assertEquals("above: its top", 42, NoteSheet.revealY(100, 500, 50, 110, 8));
            assertEquals("below: the least", 168, NoteSheet.revealY(100, 500, 600, 660, 8));

            s.startEditing(l.get(6));
            field(s).setText("일곱");
            s.close();
            assertEquals("closing the sheet saves", "[send n20000007 일곱, closed ]", took(calls).toString());
        });
    }

    @Test public void calendarEditorSavesWhenLeft() {
        final Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final List<String> calls = new ArrayList<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Tx.init(c);
            Cal.Data d;
            try {
                org.json.JSONArray events = new org.json.JSONArray();
                String today = java.time.LocalDate.now().toString();
                for (String[] e : new String[][]{{"e1111111", "치과", "09:00"}, {"e2222222", "회의", "16:00"}})
                    events.put(new org.json.JSONObject().put("id", e[0]).put("title", e[1]).put("day", today).put("t", e[2]).put("mins", 60)
                            .put("rem", 10).put("color", 0));
                d = Cal.parse(new org.json.JSONObject().put("now", System.currentTimeMillis()).put("seq", 1).put("tz", Cal.tzId())
                        .put("from", "2000-01-01").put("to", "2100-01-01").put("max", 2000).put("n", 2).put("items", events));
            } catch (org.json.JSONException e) { throw new AssertionError(e); }
            Cal.remember(c, d);
            NoteSheet s = answering(c, calls);
            float dp = c.getResources().getDisplayMetrics().density;
            int w = Math.round(400 * dp), h = Math.round(640 * dp);   // a phone, whatever the emulator's density
            s.showTab(2);
            layout(s, w, h);
            tapText(s, "치과");
            layout(s, w, h);
            TextView save = find(s, Tx.t("CAL_SAVE"));
            assertNotNull(save);
            android.widget.ScrollView scroll = scrollOf(save);
            scroll.scrollTo(0, topIn(holding(s, "치과"), scroll) - 40);   // as the tap does: the editor's top comes into view
            int top = topIn(save, scroll) - scroll.getScrollY();
            assertTrue("저장 shows without scrolling on: " + top + " of " + scroll.getHeight(), top >= 0 && top + save.getHeight() <= scroll.getHeight());

            holding(s, "치과").setText("치과 검진");
            tapText(s, "회의");
            assertEquals("another event: saved", "치과 검진", d.items.get(0).title);
            EditText title = holding(s, "회의");
            title.setText("");
            tapText(s, "치과 검진");
            assertEquals("no title: not saved", "회의", d.items.get(1).title);
            assertNotNull("no title: the editor stays", find(s, Tx.t("CAL_SAVE")));
            title.setText("회의 둘");
            s.back();
            assertEquals("Back saves", "회의 둘", d.items.get(1).title);
            assertNull(find(s, Tx.t("CAL_SAVE")));

            tapText(s, "회의 둘");
            holding(s, "회의 둘").setText("버림");
            tapText(s, Tx.t("NT_CANCEL"));
            assertEquals("취소 drops the change", "회의 둘", d.items.get(1).title);
            tapText(s, "회의 둘");
            holding(s, "회의 둘").setText("회의 셋");
            s.showTab(0);
            assertEquals("another tab: saved", "회의 셋", d.items.get(1).title);
            for (String call : calls) assertFalse(calls.toString(), call.startsWith("closed"));
        });
    }
}
