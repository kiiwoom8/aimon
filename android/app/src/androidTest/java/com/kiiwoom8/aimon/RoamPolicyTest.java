package com.kiiwoom8.aimon;

import android.graphics.Rect;

import androidx.test.ext.junit.runners.AndroidJUnit4;

import org.junit.Test;
import org.junit.runner.RunWith;

import static org.junit.Assert.*;

/* RoamPolicy (2026-12-12): the pure rules behind the phone pet's bottom strip, tap-through yield and roam hold. */
@RunWith(AndroidJUnit4.class)
public class RoamPolicyTest {
    private static final int KEEP = Math.round(RoamPolicy.BOTTOM_KEEP_DP * 3f);

    @Test public void bottomBarsStripIsKept() {
        Rect work = new Rect(0, 100, 1080, 2200);
        Rect a = RoamPolicy.petArea(work, KEEP, 150);
        assertEquals(new Rect(0, 100, 1080, 2200 - KEEP), a);
        assertEquals("input untouched", new Rect(0, 100, 1080, 2200), work);
    }

    @Test public void shortScreenKeepsTheWholeArea() {
        Rect work = new Rect(0, 0, 2200, 500);
        assertEquals(work, RoamPolicy.petArea(work, KEEP, 200));
        assertNotSame(work, RoamPolicy.petArea(work, KEEP, 200));
        assertEquals("exactly 2.5 pets left: cut", 375, RoamPolicy.petArea(new Rect(0, 0, 1000, KEEP + 375), KEEP, 150).height());
        Rect under = new Rect(0, 0, 1000, KEEP + 374);
        assertEquals("one pixel less: whole area", under, RoamPolicy.petArea(under, KEEP, 150));
    }

    @Test public void touchYieldsThenEnds() {
        long t = 10_000;
        assertTrue(RoamPolicy.yielding(t, t));
        assertTrue(RoamPolicy.yielding(t + RoamPolicy.YIELD_TAP_MS - 1, t));
        assertFalse(RoamPolicy.yielding(t + RoamPolicy.YIELD_TAP_MS, t));
        assertFalse("never touched", RoamPolicy.yielding(t, 0));
    }

    @Test public void yieldCountdownShowsTwoThenOne() {   // the number on her body while taps pass through (no card)
        long t = 10_000;
        assertEquals(2, RoamPolicy.yieldSecondsLeft(t, t));
        assertEquals(2, RoamPolicy.yieldSecondsLeft(t + 499, t));
        assertEquals(1, RoamPolicy.yieldSecondsLeft(t + 500, t));
        assertEquals(1, RoamPolicy.yieldSecondsLeft(t + RoamPolicy.YIELD_TAP_MS - 1, t));
        assertEquals("gone at the end", 0, RoamPolicy.yieldSecondsLeft(t + RoamPolicy.YIELD_TAP_MS, t));
        assertEquals("never touched", 0, RoamPolicy.yieldSecondsLeft(t, 0));
        assertEquals("2 holds 500 ms", 500, RoamPolicy.yieldNextChangeMs(t, t) );
        assertEquals("1 holds the rest", 1, RoamPolicy.yieldNextChangeMs(t + RoamPolicy.YIELD_TAP_MS - 1, t));
        assertEquals(0, RoamPolicy.yieldNextChangeMs(t + RoamPolicy.YIELD_TAP_MS, t));
    }

    @Test public void roamHoldIsThirtySecondsFromTheLastTap() {   // an app switch is a run of taps: the newest one restarts it
        long t = 10_000;
        assertEquals(30_000, RoamPolicy.ROAM_HOLD_MS);
        assertTrue(RoamPolicy.touchBusy(t + 29_999, t));
        assertFalse(RoamPolicy.touchBusy(t + 30_000, t));
        assertFalse(RoamPolicy.touchBusy(t, 0));
        assertTrue(RoamPolicy.touchBusy(t + 40_000, t + 20_000));
    }

    @Test public void roamNowNeedsTheSettingAndAFreeUser() {
        assertTrue(RoamPolicy.roamNow(true, false));
        assertFalse(RoamPolicy.roamNow(true, true));
        assertFalse(RoamPolicy.roamNow(false, false));
        assertFalse(RoamPolicy.roamNow(false, true));
    }

    @Test public void outsideTouchCountsOnlyWhenNothingElseOwnsIt() {
        assertTrue(RoamPolicy.countsAsUserTouch(true, false, false, false, false, false));
        assertFalse("absent", RoamPolicy.countsAsUserTouch(false, false, false, false, false, false));
        assertFalse("keyboard / full screen", RoamPolicy.countsAsUserTouch(true, true, false, false, false, false));
        assertFalse("bubble open", RoamPolicy.countsAsUserTouch(true, false, true, false, false, false));
        assertFalse("note shown", RoamPolicy.countsAsUserTouch(true, false, false, true, false, false));
        assertFalse("destroyed", RoamPolicy.countsAsUserTouch(true, false, false, false, true, false));
        assertFalse("pressed", RoamPolicy.countsAsUserTouch(true, false, false, false, false, true));
    }

    @Test public void windowFlagsAndAlpha() {
        assertArrayEquals(new float[]{0, 1}, RoamPolicy.window(false, false), 0f);
        assertArrayEquals(new float[]{1, 0}, RoamPolicy.window(true, false), 0f);
        assertArrayEquals(new float[]{1, 0.8f}, RoamPolicy.window(false, true), 0f);
        assertArrayEquals("hidden wins over yielding", new float[]{1, 0}, RoamPolicy.window(true, true), 0f);
        assertTrue("Android 12+ drops touches through an overlay above 0.8", RoamPolicy.window(false, true)[1] <= 0.8f);
    }
}
