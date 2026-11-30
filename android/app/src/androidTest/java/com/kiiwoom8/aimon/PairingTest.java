package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.uiautomator.By;
import androidx.test.uiautomator.Direction;
import androidx.test.uiautomator.UiDevice;
import androidx.test.uiautomator.UiObject2;
import androidx.test.uiautomator.Until;
import org.junit.Test;
import org.junit.runner.RunWith;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

/* Aimon is Google-only since 2026-11-30 (no link codes, no unsigned accounts). On a fresh emulator: the app opens
   on 계정, the pet switch is locked, the overlay never shows a pet without a sign-in, and "Google 계정으로 로그인"
   gets a sign-in page from the live server (loginStart without a key) and hands it to the browser. */
@RunWith(AndroidJUnit4.class)
public class PairingTest {
    @Test public void googleOnlyGateAndSignInPage() throws Exception {
        assumeTrue("true".equals(InstrumentationRegistry.getArguments().getString("livePairing")));
        Instrumentation test = InstrumentationRegistry.getInstrumentation();
        Context c = test.getTargetContext();
        UiDevice screen = UiDevice.getInstance(test);
        assertFalse("use a fresh emulator", Account.signedIn(c));
        Activity activity = null;
        boolean monitoring = false;
        CountDownLatch opened = new CountDownLatch(1);
        Instrumentation.ActivityMonitor browser = new Instrumentation.ActivityMonitor() {
            @Override public Instrumentation.ActivityResult onStartActivity(Intent intent) {
                String url = intent.getDataString();
                if (Intent.ACTION_VIEW.equals(intent.getAction()) && url != null
                        && url.startsWith("https://script.google.com/macros/s/") && url.contains("?n=") && url.contains("&k=android")) {
                    opened.countDown();
                    return new Instrumentation.ActivityResult(Activity.RESULT_CANCELED, null);   // no real browser needed
                }
                return null;
            }
        };
        try {
            screen.executeShellCommand("appops set " + c.getPackageName() + " SYSTEM_ALERT_WINDOW allow");
            screen.executeShellCommand("pm grant " + c.getPackageName() + " android.permission.POST_NOTIFICATIONS");
            // The overlay may be switched on, but no pet comes before the sign-in.
            TailmonService.turnOn(c);
            activity = test.startActivitySync(new Intent(c, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            assertTrue("opens on 계정 before the sign-in", screen.wait(Until.hasObject(By.text("로그인 전")), 20000));
            UiObject2 petSwitch = screen.findObject(By.textStartsWith("다른 앱 위"));
            assertTrue("pet switch locked before the sign-in", petSwitch == null || !petSwitch.isEnabled());
            assertFalse("no pet without a Google sign-in", screen.wait(Until.hasObject(By.desc("Tailmon 바로가기")), 5000));
            assertFalse("no link codes any more", screen.hasObject(By.textContains("코드")));
            test.addMonitor(browser);
            monitoring = true;
            tap(screen, "계정으로 로그인");   // Material buttons show "GOOGLE 계정으로 로그인" (all caps)
            assertTrue("the sign-in page from the live server went to the browser", opened.await(45, TimeUnit.SECONDS));
        } finally {
            if (monitoring) test.removeMonitor(browser);
            TailmonService.turnOff(c);
            if (activity != null) test.runOnMainSync(activity::finish);
            c.getSharedPreferences("identity", Context.MODE_PRIVATE).edit().clear().commit();
        }
    }

    private static void tap(UiDevice screen, String label) {
        UiObject2 button = screen.wait(Until.findObject(By.textContains(label).enabled(true)), 15000);
        UiObject2 page = button == null ? screen.findObject(By.scrollable(true)) : null;
        if (page != null) {   // below the fold on a small screen
            page.scrollUntil(Direction.DOWN, Until.findObject(By.textContains(label)));
            button = screen.wait(Until.findObject(By.textContains(label).enabled(true)), 30000);
        }
        assertNotNull(label, button);
        button.click();
    }
}
