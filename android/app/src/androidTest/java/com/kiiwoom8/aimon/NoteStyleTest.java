package com.kiiwoom8.aimon;

import org.junit.Test;

import java.util.List;

import static org.junit.Assert.*;

/* 메모's colours, checklist lines and labels (NoteStyle, pure Java): the contract of docs/SERVER.md "메모". */
public class NoteStyleTest {
    @Test public void everyColourReadsInBothSheets() {
        for (int c = 1; c < NoteStyle.COLORS; c++) {
            for (boolean dark : new boolean[]{false, true}) {
                int fill = NoteStyle.fill(c, dark);
                int ink = NoteStyle.inkOn(fill);
                assertTrue("colour " + c + (dark ? " dark" : " light"), NoteStyle.contrast(ink, fill) >= 4.5);
                int dim = NoteStyle.mute(ink, fill);
                assertTrue("its caption " + c, NoteStyle.contrast(dim, fill) >= 4.5);
            }
        }
        assertEquals("0 is no colour", 0, NoteStyle.fill(0, false));
        assertEquals("out of range is no colour", 0, NoteStyle.fill(12, false));
    }

    @Test public void checklistLines() {
        assertTrue(NoteStyle.isCheck("[ ] milk"));
        assertTrue(NoteStyle.isCheck("  [x] milk"));
        assertTrue(NoteStyle.isCheck("[X] milk"));
        assertFalse(NoteStyle.isCheck("[] milk"));
        assertFalse(NoteStyle.isCheck("[ ]milk"));
        assertTrue(NoteStyle.checked("[x] a"));
        assertFalse(NoteStyle.checked("[ ] a"));
        assertEquals("milk", NoteStyle.checkText("[x] milk"));
        assertEquals("[ ] a\n[x] b\nplain", NoteStyle.toggleLine("[ ] a\n[ ] b\nplain", 1));
        assertEquals("[ ] a\n[ ] b", NoteStyle.toggleLine("[ ] a\n[x] b", 1));
        assertEquals("a line that is no checklist line stays", "x\n[ ] b", NoteStyle.toggleLine("x\n[ ] b", 0));
        assertArrayEquals(new int[]{1, 3}, NoteStyle.progress("[x] a\n[ ] b\n[ ] c\nnote"));
        assertArrayEquals(new int[]{0, 0}, NoteStyle.progress("no list"));
    }

    @Test public void checklistButtonAndEnter() {
        NoteStyle.Edit e = NoteStyle.toggleChecklist("milk", 2, 2);
        assertEquals("[ ] milk", e.text);
        assertEquals("the caret keeps its place in the word", 6, e.start);
        assertEquals("pressed again it takes the box off", "milk", NoteStyle.toggleChecklist("[ ] milk", 5, 5).text);
        assertEquals("every selected line", "[ ] a\n[ ] b", NoteStyle.toggleChecklist("a\nb", 0, 3).text);
        NoteStyle.Edit n = NoteStyle.afterEnter("[ ] a\n", 6);
        assertEquals("[ ] a\n[ ] ", n.text);
        assertEquals(n.text.length(), n.start);
        NoteStyle.Edit end = NoteStyle.afterEnter("[ ] a\n[ ] \n", 11);
        assertEquals("an empty line ends the list", "[ ] a\n", end.text);
        assertNull("a plain line is left to the keyboard", NoteStyle.afterEnter("plain\n", 6));
    }

    @Test public void labels() {
        String t = "buy milk #shop and #Home_1\n#shop";
        List<String> l = NoteStyle.labels(t);
        assertEquals(2, l.size());
        assertEquals("shop", l.get(0));
        assertTrue(NoteStyle.hasLabel(t, "SHOP"));
        assertFalse(NoteStyle.hasLabel("issue #12 done", "12"));
        assertFalse("a # inside a word is no label", NoteStyle.hasLabel("a#b", "b"));
        List<int[]> sp = NoteStyle.labelSpans("x #ab");
        assertEquals(1, sp.size());
        assertEquals(2, sp.get(0)[0]);
        assertEquals(5, sp.get(0)[1]);
    }
}
