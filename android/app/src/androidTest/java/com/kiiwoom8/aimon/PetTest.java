package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.Rect;
import android.view.ViewConfiguration;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.Test;
import org.junit.runner.RunWith;
import static org.junit.Assert.*;

@RunWith(AndroidJUnit4.class)
public class PetTest {
    @Test public void nativePetDistinguishesTapAndCarry() {
        Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Rect r = new Rect(0, 0, 900, 1600);
        int slop = ViewConfiguration.get(c).getScaledTouchSlop();
        TailmonBrain brain = new TailmonBrain(c, 96, r, r, 300, 400);
        try {
            assertTrue("APK has the live native core and mapped motion pack", brain.live());
            brain.arrive(null);
            brain.touch(0, 320, 420); brain.touch(1, 321, 420);
            assertTrue(brain.touch(2, 321, 420));
            brain.touch(0, 320, 420); brain.touch(1, 320 + slop, 420); brain.tick();
            assertFalse(brain.touch(2, 320 + slop, 420));
            assertFalse(brain.touch(2, 320, 420));
        } finally { brain.close(); }
    }

    @Test public void slotsAreWrittenAsThePcReadsThem() {
        assertEquals("Mail | https://mail.google.com/", ShortcutsEditActivity.slotValue(" Mail ", " https://mail.google.com/ "));
        assertEquals("a b | x", ShortcutsEditActivity.slotValue("a|b", "x"));
        assertEquals("", ShortcutsEditActivity.slotValue(" ", ""));
        assertNull(ShortcutsEditActivity.slotValue("Mail", ""));
        assertEquals("example.org", ShareActivity.label(null, android.net.Uri.parse("https://www.example.org/a")));
        assertEquals("A B", ShareActivity.label(" A |  B ", android.net.Uri.parse("https://example.org/")));
    }

    @Test public void nativePetTakesRoamAndHome() {
        Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Rect r = new Rect(0, 0, 900, 1600);
        TailmonBrain brain = new TailmonBrain(c, 96, r, r, 300, 400);
        try {
            brain.arrive(null);
            brain.flags(false, true);
            brain.place(120, 700);
            for (int i = 0; i < 5; i++) brain.tick();
            brain.flags(true, true);
            brain.tick();
            assertTrue("core still runs after 이동 멈춤 and 제자리로", brain.live());
        } finally { brain.close(); }
    }

    /* the size change (2026-12-03): growing swaps the larger pack in at once and plays the effect inside it; shrinking
       plays inside the old window and swaps the smaller pack in when the effect ends; without the effect, at once.
       Typing: she fades out in 200 ms and is back at once when it ends. */
    @Test public void sizeChangeAndTypingPlayTheirEffects() throws Exception {
        Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Rect r = new Rect(0, 0, 900, 1600);
        TailmonBrain brain = new TailmonBrain(c, 160, r, r, 300, 400);
        try {
            brain.arrive(null);
            brain.tick();
            int w0 = brain.width();
            assertTrue("growing swaps the larger pack in at once", brain.resize(c, 200, true));
            int w1 = brain.width();
            assertTrue("larger window", w1 > w0);
            assertTrue("the effect plays", brain.resizing());
            assertFalse("same size again is no change", brain.resize(c, 200, true));
            Thread.sleep(520);
            brain.tick();
            assertFalse("the effect ended", brain.resizing());
            assertFalse("growing never resizes in tick", brain.takeResized());
            assertFalse("shrinking waits for the effect", brain.resize(c, 120, true));
            assertEquals("the window stays while she shrinks inside it", w1, brain.width());
            Thread.sleep(520);
            brain.tick();
            assertTrue("the smaller pack goes in when the effect ends", brain.takeResized());
            assertTrue("smaller window", brain.width() < w0);
            assertTrue("without the effect: at once", brain.resize(c, 160, false));
            assertEquals(w0, brain.width());
            assertFalse(brain.resizing());
            brain.typing(true);
            assertFalse("fading, not gone yet", brain.typingGone());
            Thread.sleep(260);
            assertTrue("gone after the fade", brain.typingGone());
            brain.typing(false);
            assertFalse("back when the keyboard goes", brain.typingGone());
        } finally { brain.close(); }
    }

    @Test public void phoneTargetsAreWebAddresses() {
        assertEquals("https://claude.ai/", ShortcutsActivity.target(" Claude ").toString());
        assertEquals("https://example.org/a?b=2", ShortcutsActivity.target("https://example.org/a?b=2").toString());
        assertNull(ShortcutsActivity.target("intent://app")); assertNull(ShortcutsActivity.target("https:///missing-host"));
    }
}
