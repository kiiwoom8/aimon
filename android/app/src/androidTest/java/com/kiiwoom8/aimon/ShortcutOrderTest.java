package com.kiiwoom8.aimon;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import org.junit.Test;
import org.junit.runner.RunWith;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import static org.junit.Assert.*;

/* The one order of the account's shortcuts (Kim 2026-12-12: "shortcut sequence not applied"): Links.canonical is the same
   comparator as the server's, the web page's and the PC's (pinned, folders in pre-order, ord, id); the bubble's rows number
   by place. Pure list logic, no account. */
@RunWith(AndroidJUnit4.class)
public class ShortcutOrderTest {
    private static Links.Item web(String id, String fold, double ord, boolean pin) {
        return new Links.Item(id, id, "web", "https://example.org/" + id, fold, ord, pin, 0, 0);
    }

    private static Links.Item app(String id, double ord) {
        return new Links.Item(id, id, "app", "org.mozilla.firefox", "", ord, false, 0, 0);
    }

    private static Links.State state(List<Links.Item> items, List<Links.Folder> folders) {
        return new Links.State(1, items, new java.util.HashSet<String>(), folders);
    }

    private static String ids(List<Links.Item> l) {
        StringBuilder b = new StringBuilder();
        for (Links.Item it : l) b.append(b.length() == 0 ? "" : ",").append(it.id);
        return b.toString();
    }

    @Test public void anAppFirstInTheListIsFirstInTheBubble() {   // the screenshot: Firefox first on the web page, last in the bubble
        List<Links.Item> items = new ArrayList<>(Arrays.asList(web("wiki", "", 2, false), web("ai", "", 3, false), app("firefox", 1)));
        assertEquals("firefox,wiki,ai", ids(Links.canonical(state(items, new ArrayList<Links.Folder>()))));
    }

    @Test public void pinnedFirstThenFoldersInPreOrderThenOrdThenId() {
        List<Links.Folder> folders = Arrays.asList(new Links.Folder("fb", "A", ""), new Links.Folder("fa", "B", ""),
                new Links.Folder("fc", "C", "fb"));   // fb (named A) first, its child fc, then fa: the array decides, not the names
        Map<String, Integer> rank = Links.folderRank(folders);
        assertEquals(0, (int) rank.get(""));
        assertTrue(rank.get("fb") < rank.get("fc") && rank.get("fc") < rank.get("fa"));
        List<Links.Item> items = new ArrayList<>(Arrays.asList(
                web("z", "fa", 1, false), web("y", "fc", 1, false), web("x", "fb", 5, false), web("w", "", 9, false),
                web("t2", "", 1.5, false), web("t1", "", 1.5, false), web("p", "fa", 7, true)));
        assertEquals("p,t1,t2,w,x,y,z", ids(Links.canonical(state(items, folders))));
    }

    @Test public void aLinkInAFolderTheListLacksSortsAtTheTopLevel() {   // ruling #45: not last
        List<Links.Folder> folders = Arrays.asList(new Links.Folder("f1", "X", ""));
        List<Links.Item> items = new ArrayList<>(Arrays.asList(web("in", "f1", 1, false), web("lost", "gone", 1, false), web("top", "", 2, false)));
        assertEquals("lost,top,in", ids(Links.canonical(state(items, folders))));
        assertEquals("", Links.effFold(items.get(1), Links.folderRank(folders)));
    }

    @Test public void aMissingFolderCountsAsTheTopLevel() {
        List<Links.Folder> folders = Arrays.asList(new Links.Folder("f1", "X", "gone"));
        assertEquals(1, (int) Links.folderRank(folders).get("f1"));
    }

    @Test public void aMoveRenumbers() {
        // places 1..n follow the canonical list: after a row takes a new ord the numbers follow, with no gap
        List<Links.Item> items = new ArrayList<>(Arrays.asList(web("a", "", 1, false), web("b", "", 2, false), web("c", "", 3, false)));
        items.set(2, web("c", "", 1.5, false));   // c lands between a and b
        List<Links.Item> rows = Links.canonical(state(items, new ArrayList<Links.Folder>()));
        assertEquals("a,c,b", ids(rows));
    }
}
