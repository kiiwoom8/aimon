package com.kiiwoom8.aimon;

import android.content.Context;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

import static org.junit.Assert.*;

/* 밀어서 끄기 (AlarmSlide) driven with touch events, on the main thread (its spring-back is an animator): a short drag, a stray
   touch beside the knob and a tap leave it ringing; a full drag, or a quick fling past half, reports once; the track is a button
   for TalkBack (performClick reports); the module setting `alarm_slide` is read as the server stores it. The rule that a hard 2
   alarm is not stopped by the slide alone lives in AlarmRing.answer and AlarmActivity.slid (AlarmTest covers the answer). */
@RunWith(AndroidJUnit4.class)
public class AlarmSlideTest {
    private Context ctx;

    @Before public void context() {
        ctx = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Tx.init(ctx);
    }

    private interface Body { void run() throws Exception; }

    private void onMain(final Body b) throws Exception {
        final Throwable[] failure = new Throwable[1];
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            try { b.run(); } catch (Throwable t) { failure[0] = t; }
        });
        if (failure[0] != null) {
            if (failure[0] instanceof Exception) throw (Exception) failure[0];
            throw new AssertionError(failure[0]);
        }
    }

    private AlarmSlide track(int[] slid) {
        AlarmSlide s = new AlarmSlide(ctx, "slide", () -> slid[0]++);
        s.buzz = false;
        float d = ctx.getResources().getDisplayMetrics().density;
        int w = Math.round(320 * d), h = Math.round(64 * d);   // 360 dp wide screen less the 24 dp margins
        s.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
        s.layout(0, 0, w, h);
        return s;
    }

    private static void touch(View v, int action, long down, long at, float x, float y) {
        MotionEvent e = MotionEvent.obtain(down, at, action, x, y, 0);
        v.dispatchTouchEvent(e);
        e.recycle();
    }

    /** a drag from the knob to `share` of the way in `ms` milliseconds, and the lift */
    private static void drag(AlarmSlide s, float share, long ms, boolean lift) {
        long t0 = SystemClock.uptimeMillis();
        float y = s.getHeight() / 2f, x0 = s.knobCenterX();
        touch(s, MotionEvent.ACTION_DOWN, t0, t0, x0, y);
        int steps = 8;
        for (int i = 1; i <= steps; i++) touch(s, MotionEvent.ACTION_MOVE, t0, t0 + ms * i / steps, x0 + share * s.range() * i / steps, y);
        if (lift) touch(s, MotionEvent.ACTION_UP, t0, t0 + ms + 1, x0 + share * s.range(), y);
    }

    @Test public void aShortDragSpringsBackAndDoesNothing() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            drag(s, 0.4f, 600, true);
            assertEquals("a short drag stops nothing", 0, slid[0]);
            assertFalse(s.fired());
        });
        Thread.sleep(500);   // the spring-back runs on the main thread
        onMain(() -> { });
    }

    @Test public void aStrayTouchAndATapDoNothing() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            long t = SystemClock.uptimeMillis();
            float y = s.getHeight() / 2f, far = s.getWidth() * 0.7f;   // on the track, away from the knob
            touch(s, MotionEvent.ACTION_DOWN, t, t, far, y);
            touch(s, MotionEvent.ACTION_MOVE, t, t + 30, far + 40, y);
            touch(s, MotionEvent.ACTION_UP, t, t + 60, far + 40, y);
            drag(s, 0f, 100, true);   // a tap on the knob itself
            assertEquals(0, slid[0]);
            assertEquals(0f, s.progress(), 0.001f);
        });
    }

    @Test public void aFullDragStopsOnce() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            drag(s, 0.9f, 700, true);   // past 85 %
            assertEquals(1, slid[0]);
            drag(s, 1f, 300, true);     // a second go does nothing more
            s.performClick();
            assertEquals("once", 1, slid[0]);
            assertTrue(s.fired());
        });
    }

    /** a hard 2 slide only opens the sums; when they are gone (lost mission, another time) the track shows again and works again */
    @Test public void aTrackThatReportedWorksAgainAfterReset() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            drag(s, 0.9f, 700, true);
            assertEquals(1, slid[0]);
            assertTrue(s.fired());
            s.reset();
            assertTrue("back at the start", s.progress() == 0f && !s.fired());
            drag(s, 0.9f, 700, true);
            assertEquals("the second slide reports again", 2, slid[0]);
            s.reset();
            s.performClick();
            assertEquals("and TalkBack's activation too", 3, slid[0]);
            s.reset();   // a reset of a track that did not report changes nothing
            drag(s, 0.3f, 400, false);
            float p = s.progress();
            s.reset();
            assertTrue("a drag in progress is not interrupted", s.progress() == p);
        });
    }

    @Test public void theKnobAtTheEndStopsWithoutLifting() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            drag(s, 1f, 500, false);
            assertEquals(1, slid[0]);
        });
    }

    @Test public void aFastFlingPastHalfStops() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            drag(s, 0.6f, 60, true);   // 0.6 of the way in 60 ms: about 10 ranges a second
            assertEquals(1, slid[0]);
        });
        assertTrue(AlarmSlide.passes(0.86f, 0f));
        assertFalse(AlarmSlide.passes(0.84f, 0f));
        assertFalse("slow past half is not enough", AlarmSlide.passes(0.6f, 0.5f));
        assertFalse("fast but not half way", AlarmSlide.passes(0.3f, 9f));
    }

    @Test public void theTrackIsAButtonForTalkBack() throws Exception {
        final int[] slid = new int[1];
        onMain(() -> {
            AlarmSlide s = track(slid);
            android.view.accessibility.AccessibilityNodeInfo info = android.view.accessibility.AccessibilityNodeInfo.obtain();
            s.onInitializeAccessibilityNodeInfo(info);
            assertEquals(android.widget.Button.class.getName(), info.getClassName().toString());
            assertTrue(s.isClickable());
            assertEquals("slide", s.getContentDescription().toString());
            assertTrue(s.performAccessibilityAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK, null));
            assertEquals(1, slid[0]);
            assertTrue("at least 56 dp", s.getHeight() >= Math.round(56 * ctx.getResources().getDisplayMetrics().density));
        });
    }

    @Test public void theSettingIsReadAsTheServerKeepsIt() {
        String was = Account.cache(ctx).getString("modules", "{}");
        try {
            Account.cache(ctx).edit().putString("modules", "{}").apply();
            assertTrue("on when the account has no word of it", Alarms.slideOn(ctx));
            Account.cache(ctx).edit().putString("modules", "{\"alarm_slide\":0}").apply();
            assertFalse(Alarms.slideOn(ctx));
            Account.cache(ctx).edit().putString("modules", "{\"alarm_slide\":1}").apply();
            assertTrue(Alarms.slideOn(ctx));
            Account.cache(ctx).edit().putString("modules", "{\"alarm_slide\":false}").apply();
            assertFalse(Alarms.slideOn(ctx));
        } finally {
            Account.cache(ctx).edit().putString("modules", was).apply();
        }
    }
}
