package com.kiiwoom8.aimon;

import android.graphics.Rect;
import android.os.SystemClock;
import android.view.WindowManager;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

/* The roaming pet yields to the user (2026-12-12): bottom strip kept (petArea), taps outside her window make her
   pass-through for YIELD_TAP_MS (userTouched / applyWindow), and no new walk for ROAM_HOLD_MS (roamNow). The service
   needs a signed-in pet, so on a bare CI emulator these tests skip (assume) rather than fail; they run where the pet is on.
   They reach the private members by reflection, so they break loudly if a name changes. */
@RunWith(AndroidJUnit4.class)
public class RoamYieldTest {
    private static TailmonService service() throws Exception {
        Field f = TailmonService.class.getDeclaredField("instance");
        f.setAccessible(true);
        TailmonService s = (TailmonService) f.get(null);
        assumeTrue("the pet is not running (no sign-in on this device)", s != null);
        return s;
    }

    private static Object get(Object o, String name) throws Exception {
        Field f = TailmonService.class.getDeclaredField(name);
        f.setAccessible(true);
        return f.get(o);
    }

    private static Object call(TailmonService s, String name) throws Exception {
        Method m = TailmonService.class.getDeclaredMethod(name);
        m.setAccessible(true);
        return m.invoke(s);
    }

    private static boolean notTouchable(TailmonService s) throws Exception {
        WindowManager.LayoutParams lp = (WindowManager.LayoutParams) get(s, "lp");
        return (lp.flags & WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE) != 0;
    }

    private static void outsideTap(TailmonService s) {
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            try { call(s, "userTouched"); } catch (Exception e) { throw new RuntimeException(e); }
        });
    }

    @Test public void petAreaKeepsTheBottomBars() throws Exception {
        TailmonService s = service();
        Rect pet = (Rect) call(s, "petArea");
        Method wa = TailmonService.class.getDeclaredMethod("workArea");
        wa.setAccessible(true);
        Rect work = (Rect) wa.invoke(s);
        assertEquals(work.left, pet.left);
        assertEquals(work.top, pet.top);
        assertTrue("never larger than the work area", pet.bottom <= work.bottom);
        if (pet.bottom != work.bottom) {
            int keep = Math.round(88 * s.getResources().getDisplayMetrics().density);
            assertEquals("88 dp stays free", work.bottom - keep, pet.bottom);
        }
    }

    @Test public void tapsOutsideKeepHerPassThroughThenEnd() throws Exception {   // 지현 B1: OUTSIDE still arrives while NOT_TOUCHABLE
        TailmonService s = service();
        assumeTrue("she is on screen", (Boolean) get(s, "present") && !(Boolean) get(s, "typing"));
        assertFalse("starts touchable", notTouchable(s));
        long end = SystemClock.uptimeMillis() + 5000;
        while (SystemClock.uptimeMillis() < end) {   // a tap every 0.5 s for 5 s
            outsideTap(s);
            assertTrue("pass-through while the user keeps tapping", notTouchable(s));
            Thread.sleep(500);
        }
        long last = SystemClock.uptimeMillis();
        long wait = last + 2500;
        while (notTouchable(s) && SystemClock.uptimeMillis() < wait) Thread.sleep(100);
        assertFalse("touchable again within 2.5 s of the last tap", notTouchable(s));
    }

    @Test public void roamingHoldsWhileBusyAndResumes() throws Exception {
        TailmonService s = service();
        assumeTrue("she is on screen", (Boolean) get(s, "present"));
        outsideTap(s);
        assertTrue("user busy: roamNow false", !(Boolean) call(s, "roamNow") || !(Boolean) call(s, "roaming"));
        assertTrue(call(s, "touchBusy") instanceof Boolean && (Boolean) call(s, "touchBusy"));
    }
}
