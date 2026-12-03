package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.uiautomator.UiDevice;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

/* KeyboardWatch (2026-12-03: the pet steps aside while the user types) on a real Android: an app's text field takes
   the focus and shows the keyboard, the watch's overlay column must say "typing", and "done" when the keyboard goes.
   The activity is the app's 바로가기 편집 (any app's field is the same to the watch: it never has the focus). When the
   emulator shows no on-screen keyboard at all (a hardware keyboard configured), the test is skipped, not failed. */
@RunWith(AndroidJUnit4.class)
public class KeyboardTest {
    @Test public void watchSeesTheKeyboardComeAndGo() throws Exception {
        assumeTrue("the window insets API (Android 11+)", android.os.Build.VERSION.SDK_INT >= 30);
        Instrumentation test = InstrumentationRegistry.getInstrumentation();
        Context c = test.getTargetContext();
        UiDevice.getInstance(test).executeShellCommand("appops set " + c.getPackageName() + " SYSTEM_ALERT_WINDOW allow");
        AtomicBoolean typing = new AtomicBoolean();
        AtomicReference<KeyboardWatch> watch = new AtomicReference<>();
        test.runOnMainSync(() -> {
            KeyboardWatch w = new KeyboardWatch(c, c.getSystemService(WindowManager.class), typing::set);
            w.start();
            watch.set(w);
        });
        Activity activity = null;
        try {
            activity = test.startActivitySync(new Intent(test.getContext(), FieldActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            Activity a = activity;
            test.waitForIdleSync();
            assertFalse("no keyboard yet", typing.get());
            AtomicReference<EditText> field = new AtomicReference<>();
            test.runOnMainSync(() -> field.set(firstField(a.getWindow().getDecorView())));
            assertNotNull("the editor has a text field", field.get());
            test.runOnMainSync(() -> {
                field.get().requestFocus();
                a.getWindow().getInsetsController().show(WindowInsets.Type.ime());
            });
            boolean shown = waitFor(() -> imeVisible(a), 6000);
            assumeTrue("this emulator shows no on-screen keyboard", shown);
            assertTrue("the watch saw the keyboard come", waitFor(typing::get, 4000));
            // the watch's column sits behind the keyboard: the app being typed into must keep the keyboard's input
            AtomicBoolean active = new AtomicBoolean();
            test.runOnMainSync(() -> active.set(a.getSystemService(InputMethodManager.class).isActive(field.get())));
            assertTrue("the text field still has the keyboard's input", active.get());
            assertTrue("the app still sees its keyboard", imeVisible(a));
            test.runOnMainSync(() -> a.getWindow().getInsetsController().hide(WindowInsets.Type.ime()));
            assertTrue("the keyboard went", waitFor(() -> !imeVisible(a), 6000));
            assertTrue("the watch saw the keyboard go", waitFor(() -> !typing.get(), 4000));
        } finally {
            if (activity != null) activity.finish();
            test.runOnMainSync(() -> { if (watch.get() != null) watch.get().stop(); });
        }
    }

    /** a screen with one text field to type into (declared in the androidTest manifest; it stood in as the old shortcut editor) */
    public static final class FieldActivity extends Activity {
        @Override public void onCreate(android.os.Bundle state) {
            super.onCreate(state);
            getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            setContentView(new EditText(this));
        }
    }

    private interface Check { boolean ok(); }

    private static boolean waitFor(Check check, long ms) throws InterruptedException {
        long end = SystemClock.uptimeMillis() + ms;
        while (SystemClock.uptimeMillis() < end) {
            if (check.ok()) return true;
            Thread.sleep(50);
        }
        return check.ok();
    }

    private static boolean imeVisible(Activity a) {
        AtomicBoolean v = new AtomicBoolean();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            WindowInsets in = a.getWindow().getDecorView().getRootWindowInsets();
            v.set(in != null && in.isVisible(WindowInsets.Type.ime()));
        });
        return v.get();
    }

    private static EditText firstField(View v) {
        if (v instanceof EditText) return (EditText) v;
        if (v instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) {
                EditText e = firstField(g.getChildAt(i));
                if (e != null) return e;
            }
        }
        return null;
    }
}
