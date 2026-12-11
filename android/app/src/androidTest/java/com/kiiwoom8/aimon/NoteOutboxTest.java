package com.kiiwoom8.aimon;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;

/* The 메모 changes waiting for a connection (NoteOutbox): the merge the sheet draws. */
@RunWith(AndroidJUnit4.class)
public class NoteOutboxTest {
    private static Notes.Item item(String id, String text, long due, long done, long at) {
        Notes.Item it = new Notes.Item();
        it.id = id; it.text = text; it.due = due; it.done = done; it.at = at;
        return it;
    }

    private static NoteOutbox.Op op(String kind, String id, String text, long due, String patch) throws Exception {
        NoteOutbox.Op o = new NoteOutbox.Op();
        o.req = "ph" + kind + id; o.op = kind; o.id = id; o.text = text; o.due = due; o.at = 50;
        if (patch != null) o.patch = new JSONObject(patch);
        return o;
    }

    @Test public void mergeAppliesWaitingChanges() throws Exception {
        List<Notes.Item> base = new ArrayList<>();
        base.add(item("n00000001", "one", 0, 0, 1));
        base.add(item("n00000002", "two", 900, 0, 2));
        base.add(item("n00000003", "three", 0, 0, 3));
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("add", "naaaaaaaa", "new", 0, null));
        ops.add(op("set", "n00000001", "", 0, "{\"done\":1}"));
        ops.add(op("set", "n00000002", "", 0, "{\"text\":\"two!\",\"due\":0}"));
        ops.add(op("del", "n00000003", "", 0, null));
        List<Notes.Item> out = NoteOutbox.apply(base, ops, 1000);
        assertEquals(3, out.size());
        assertEquals("open notes first, the done one last", "n00000001", out.get(2).id);
        assertTrue(out.get(2).done != 0 && out.get(2).pending);
        Notes.Item two = null, added = null;
        for (Notes.Item it : out) { if (it.id.equals("n00000002")) two = it; if (it.id.equals("naaaaaaaa")) added = it; }
        assertEquals("two!", two.text);
        assertEquals(0, two.due);
        assertTrue(added != null && added.pending && added.text.equals("new"));
        assertFalse("the base is untouched", base.get(0).pending);
    }

    @Test public void addTheServerAlreadyHoldsIsNotDoubled() throws Exception {
        List<Notes.Item> base = new ArrayList<>();
        base.add(item("naaaaaaaa", "new", 0, 0, 1));
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("add", "naaaaaaaa", "new", 0, null));
        assertEquals(1, NoteOutbox.apply(base, ops, 1000).size());
        assertEquals(1, NoteOutbox.apply(null, ops, 1000).size());
    }

    private static Notes.Item entry(String id, int k, long ord) {
        Notes.Item it = item(id, id, 0, 0, ord);
        it.k = k; it.ord = ord;
        return it;
    }

    private static String order(List<Notes.Item> l) {
        StringBuilder sb = new StringBuilder();
        for (Notes.Item it : l) sb.append(it.id).append(' ');
        return sb.toString().trim();
    }

    private static List<Notes.Item> lists() {
        List<Notes.Item> base = new ArrayList<>();
        base.add(entry("a", 0, 1));
        base.add(entry("b", 0, 2));
        base.add(entry("c", 0, 3));
        base.add(entry("m", 1, 1));
        base.add(entry("n", 1, 2));
        return base;
    }

    @Test public void movesAfterAndToTheTop() throws Exception {
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("set", "a", "", 0, "{\"after\":\"b\"}"));
        assertEquals("b a c m n", order(NoteOutbox.apply(lists(), ops, 1000)));
        ops.clear();
        ops.add(op("set", "c", "", 0, "{\"after\":\"\"}"));
        assertEquals("c a b m n", order(NoteOutbox.apply(lists(), ops, 1000)));
        ops.clear();
        ops.add(op("set", "n", "", 0, "{\"after\":\"\"}"));
        assertEquals("the memos are their own list", "a b c n m", order(NoteOutbox.apply(lists(), ops, 1000)));
    }

    @Test public void unknownOrForeignAfterIsNoMove() throws Exception {
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("set", "a", "", 0, "{\"after\":\"zzz\"}"));
        assertEquals("a b c m n", order(NoteOutbox.apply(lists(), ops, 1000)));
        ops.clear();
        ops.add(op("set", "a", "", 0, "{\"after\":\"m\"}"));   // a note of the other list
        assertEquals("a b c m n", order(NoteOutbox.apply(lists(), ops, 1000)));
    }

    @Test public void kindMovesGoLastInTheOtherList() throws Exception {
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("set", "a", "", 0, "{\"k\":1}"));
        List<Notes.Item> out = NoteOutbox.apply(lists(), ops, 1000);
        assertEquals("b c m n a", order(out));
        assertEquals(1, out.get(4).k);
        ops.clear();
        ops.add(op("set", "m", "", 0, "{\"k\":0}"));
        assertEquals("a b c m n", order(NoteOutbox.apply(lists(), ops, 1000)));
    }

    @Test public void memoMoveClearsTimeAndDone() throws Exception {
        List<Notes.Item> base = lists();
        base.get(0).due = 5000;
        base.get(1).done = 700;
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("set", "a", "", 0, "{\"k\":1}"));
        ops.add(op("set", "b", "", 0, "{\"k\":1}"));
        List<Notes.Item> out = NoteOutbox.apply(base, ops, 1000);
        for (Notes.Item it : out) if (it.id.equals("a") || it.id.equals("b")) assertTrue(it.k == 1 && it.due == 0 && it.done == 0);
    }

    @Test public void addsGoLastOfTheirList() throws Exception {
        List<NoteOutbox.Op> ops = new ArrayList<>();
        NoteOutbox.Op todo = op("add", "nx", "x", 99, null);
        NoteOutbox.Op memo = op("add", "ny", "y", 99, null);
        memo.k = 1;
        ops.add(todo);
        ops.add(memo);
        List<Notes.Item> out = NoteOutbox.apply(lists(), ops, 1000);
        assertEquals("a b c nx m n ny", order(out));
        assertEquals("a memo has no time", 0, out.get(6).due);
    }

    @Test public void pinColourAndArchive() throws Exception {
        List<Notes.Item> base = new ArrayList<>();
        base.add(item("n00000001", "one", 0, 0, 1));
        base.add(item("n00000002", "two", 0, 0, 2));
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("set", "n00000002", "", 0, "{\"pin\":1,\"c\":4}"));
        List<Notes.Item> out = NoteOutbox.apply(base, ops, 1000);
        Notes.sort(out);
        assertEquals("a pinned note is first", "n00000002", out.get(0).id);
        assertEquals(1, out.get(0).pin);
        assertEquals(4, out.get(0).c);
        ops.add(op("set", "n00000001", "", 0, "{\"c\":99}"));
        assertEquals("a colour stays inside the table", NoteStyle.COLORS - 1, find(NoteOutbox.apply(base, ops, 1000), "n00000001").c);

        ops.add(op("set", "n00000002", "", 0, "{\"arc\":1}"));
        out = NoteOutbox.apply(base, ops, 1000);
        assertNull("an archived note leaves the list", find(out, "n00000002"));
        assertNotNull(find(out, "n00000001"));

        Notes.Item held = item("n00000002", "two", 0, 0, 2);
        held.arc = 7;
        Notes.arcHold(held);
        ops.add(op("set", "n00000002", "", 0, "{\"arc\":0}"));
        out = NoteOutbox.apply(base, ops, 1000);
        assertNotNull("실행 취소: the note is back", find(out, "n00000002"));
        assertEquals(0, find(out, "n00000002").arc);
    }

    @Test public void pinAndUnpinKeepAFairPlace() throws Exception {
        List<Notes.Item> base = new ArrayList<>();
        for (int i = 1; i <= 4; i++) base.add(item("n0000000" + i, "n" + i, 0, 0, i));
        List<NoteOutbox.Op> ops = new ArrayList<>();
        ops.add(op("set", "n00000003", "", 0, "{\"pin\":1}"));
        ops.add(op("set", "n00000001", "", 0, "{\"pin\":1}"));
        List<Notes.Item> out = NoteOutbox.apply(base, ops, 1000);
        assertEquals("pin = last among the pinned", "n00000003", out.get(0).id);
        assertEquals("n00000001", out.get(1).id);
        ops.add(op("set", "n00000003", "", 0, "{\"pin\":0}"));
        out = NoteOutbox.apply(base, ops, 1000);
        assertEquals("n00000001", out.get(0).id);
        assertEquals("unpin = first among the unpinned, not last", "n00000003", out.get(1).id);
        assertEquals("n00000002", out.get(2).id);
        assertEquals("n00000004", out.get(3).id);
    }

    @Test public void addCarriesPinAndColour() throws Exception {
        NoteOutbox.Op o = op("add", "nbbbbbbbb", "new", 0, null);
        o.pin = 1;
        o.c = 3;
        Notes.Item added = find(NoteOutbox.apply(null, java.util.Collections.singletonList(o), 1000), "nbbbbbbbb");
        assertEquals(1, added.pin);
        assertEquals(3, added.c);
        NoteOutbox.Op back = NoteOutbox.Op.of(o.json());
        assertEquals("the queue file keeps them", 1, back.pin);
        assertEquals(3, back.c);
    }

    private static Notes.Item find(List<Notes.Item> l, String id) {
        for (Notes.Item it : l) if (it.id.equals(id)) return it;
        return null;
    }
}
