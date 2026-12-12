package com.kiiwoom8.aimon;

import android.app.Instrumentation;
import android.content.Context;
import android.os.SystemClock;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.uiautomator.UiDevice;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

/* The roaming pet yields to the user (2026-12-12), read from the real window list: her window is titled "Tailmon". A tap
   elsewhere makes it NOT_TOUCHABLE at alpha 0.8, taps every 0.5 s keep it so (the outside touch still arrives), and it
   is touchable again at alpha 1 within 2.5 s of the last tap; her frame stays above the bottom 88 dp strip.
   Skipped (assume) when no pet is on screen: a bare CI emulator has no sign-in. */
@RunWith(AndroidJUnit4.class)
public class PetYieldTest {
    private static String windows(UiDevice d) throws Exception { return d.executeShellCommand("dumpsys window windows"); }

    /** the "Window{... Tailmon}" block of the dump, or null */
    private static String pet(UiDevice d) throws Exception {
        String all = windows(d);
        int i = all.indexOf("Tailmon}");
        if (i < 0) return null;
        int start = all.lastIndexOf("Window #", i);
        int end = all.indexOf("Window #", i);
        return all.substring(Math.max(start, 0), end < 0 ? all.length() : end);
    }

    private static boolean notTouchable(String w) { Matcher m = Pattern.compile("fl=([^\\n]*)").matcher(w); return m.find() && m.group(1).contains("NOT_TOUCHABLE"); }

    private static float alpha(String w) { Matcher m = Pattern.compile("alpha=([0-9.]+)").matcher(w); return m.find() ? Float.parseFloat(m.group(1)) : -1; }

    @Test public void tapsElsewhereMakeHerPassThroughThenEnd() throws Exception {
        Instrumentation test = InstrumentationRegistry.getInstrumentation();
        Context c = test.getTargetContext();
        UiDevice d = UiDevice.getInstance(test);
        d.executeShellCommand("appops set " + c.getPackageName() + " SYSTEM_ALERT_WINDOW allow");
        String w = pet(d);
        assumeTrue("no pet on screen (no sign-in on this device)", w != null);
        assertTrue("watches outside touches", w.contains("WATCH_OUTSIDE_TOUCH"));
        assertFalse("touchable at rest", notTouchable(w));
        int x = 5, y = d.getDisplayHeight() / 2;   // far from her bottom strip; the left edge
        d.click(x, y);
        SystemClock.sleep(300);
        w = pet(d);
        assertNotNull(w);
        assertTrue("tap-through within 300 ms", notTouchable(w));
        assertTrue("alpha at most 0.8", alpha(w) <= 0.8f && alpha(w) > 0);
        long end = SystemClock.uptimeMillis() + 5000;
        while (SystemClock.uptimeMillis() < end) {
            d.click(x, y);
            SystemClock.sleep(500);
            assertTrue("stays pass-through while tapping", notTouchable(pet(d)));
        }
        SystemClock.sleep(2500);
        w = pet(d);
        assertFalse("touchable again within 2.5 s", notTouchable(w));
        assertEquals("fully shown again", 1f, alpha(w), 0.01f);
    }

    @Test public void herFrameStaysAboveTheBottomStrip() throws Exception {
        Instrumentation test = InstrumentationRegistry.getInstrumentation();
        UiDevice d = UiDevice.getInstance(test);
        String w = pet(d);
        assumeTrue("no pet on screen", w != null);
        Matcher m = Pattern.compile("mFrame=\\[(\\d+),(\\d+)\\]\\[(\\d+),(\\d+)\\]").matcher(w);
        assumeTrue("frame not in the dump", m.find());
        int bottom = Integer.parseInt(m.group(4));
        int keep = Math.round(88 * test.getTargetContext().getResources().getDisplayMetrics().density);
        assertTrue("above the bottom 88 dp (+ nav bar)", bottom <= d.getDisplayHeight() - keep + 1);
    }
}
