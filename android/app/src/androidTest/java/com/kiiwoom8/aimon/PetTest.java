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

    @Test public void phoneTargetsAreWebAddresses() {
        assertEquals("https://claude.ai/", ShortcutsActivity.target(" Claude ").toString());
        assertEquals("https://example.org/a?b=2", ShortcutsActivity.target("https://example.org/a?b=2").toString());
        assertNull(ShortcutsActivity.target("intent://app")); assertNull(ShortcutsActivity.target("https:///missing-host"));
    }
}
