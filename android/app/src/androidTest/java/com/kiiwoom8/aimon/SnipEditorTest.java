package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.Test;
import org.junit.runner.RunWith;

import static org.junit.Assert.*;

/* 캡처's editor on a real screen: every button is whole, big enough and away from the camera hole; 취소 closes it; a drag
   enables 완료 and the controls come back when the finger lifts. */
@RunWith(AndroidJUnit4.class)
public class SnipEditorTest {
    private final Instrumentation ins = InstrumentationRegistry.getInstrumentation();

    private Activity open() {
        ins.runOnMainSync(() -> {
            Snip.pending = Bitmap.createBitmap(400, 800, Bitmap.Config.ARGB_8888);
        });
        Activity a = ins.startActivitySync(new Intent(ins.getTargetContext(), SnipActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        ins.waitForIdleSync();
        return a;
    }

    private void close(Activity a) {
        ins.runOnMainSync(a::finish);
        ins.waitForIdleSync();
    }

    private static TextView find(View v, String text) {
        if (v instanceof TextView && text.contentEquals(((TextView) v).getText())) return (TextView) v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            TextView t = find(((ViewGroup) v).getChildAt(i), text);
            if (t != null) return t;
        }
        return null;
    }

    private static TextView find(Activity a, String key) {
        TextView t = find(a.getWindow().getDecorView(), Tx.t(key));
        assertNotNull(key, t);
        return t;
    }

    @Test public void everyButtonIsWholeAndAtTheBottom() {
        Activity a = open();
        ins.runOnMainSync(() -> {
            View root = a.getWindow().getDecorView();
            float d = a.getResources().getDisplayMetrics().density;
            for (String key : new String[]{"SN_RECT", "SN_FREE", "SN_SCREEN", "SN_CANCEL", "SN_DONE_BTN"}) {
                TextView t = find(a, key);
                Rect r = new Rect();
                assertTrue(key, t.getGlobalVisibleRect(r));
                assertEquals(key + " width", t.getWidth(), r.width());
                assertEquals(key + " height", t.getHeight(), r.height());
                assertTrue(key + " is big enough", r.width() >= 44 * d && r.height() >= 44 * d);
                assertTrue(key + " is away from the camera", r.top > root.getHeight() / 2);
            }
        });
        close(a);
    }

    @Test public void cancelCloses() {
        Activity a = open();
        ins.runOnMainSync(() -> {
            assertTrue(find(a, "SN_CANCEL").performClick());
            assertTrue(a.isFinishing());
        });
    }

    @Test public void aDragEnablesDone() {
        Activity a = open();
        ins.runOnMainSync(() -> {
            assertTrue(find(a, "SN_RECT").performClick());
            assertFalse(find(a, "SN_DONE_BTN").isEnabled());
            View root = a.getWindow().getDecorView();
            float w = root.getWidth(), h = root.getHeight();
            long t = SystemClock.uptimeMillis();
            touch(root, t, MotionEvent.ACTION_DOWN, w * .2f, h * .2f);
            touch(root, t, MotionEvent.ACTION_MOVE, w * .8f, h * .9f);
            assertFalse("hidden while dragging", find(a, "SN_CANCEL").isShown());
            touch(root, t, MotionEvent.ACTION_UP, w * .8f, h * .9f);
            assertTrue("back after it", find(a, "SN_CANCEL").isShown());
            assertTrue(find(a, "SN_DONE_BTN").isEnabled());
        });
        close(a);
    }

    private static void touch(View root, long down, int action, float x, float y) {
        MotionEvent e = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, x, y, 0);
        root.dispatchTouchEvent(e);
        e.recycle();
    }
}
