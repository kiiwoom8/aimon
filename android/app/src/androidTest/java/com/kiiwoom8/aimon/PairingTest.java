package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.test.uiautomator.By;
import androidx.test.uiautomator.UiDevice;
import androidx.test.uiautomator.Until;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

/* Aimon is Google-only since 2026-11-30 (no link codes, no unsigned accounts). On a fresh emulator: the app (the web
   page since 2026-12-03, MainActivity) reports itself signed out, the pet switch is refused, the overlay never shows a
   pet without a sign-in, and the page's "Google 계정으로 로그인" (the bridge's login()) gets a sign-in page from the
   live server (loginStart without a key) and hands it to the browser. The page itself is not driven: it is the live
   server's, inside Apps Script's cross-origin frames. */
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
                        && (url.startsWith("https://script.google.com/macros/s/") || url.contains("/login.html?n="))   // Apps Script or the VM's page
                        && url.contains("?n=") && url.contains("&k=android")) {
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
            MainActivity.Bridge app = ((MainActivity) activity).bridge();
            JSONObject state = new JSONObject(app.state());
            assertTrue("the page knows it runs in the app", state.optBoolean("app"));
            assertFalse("signed out on a fresh emulator", state.optBoolean("signedIn"));
            assertFalse("pet switch refused before the sign-in", app.setPet(true));
            assertFalse("no pet without a Google sign-in", screen.wait(Until.hasObject(By.descStartsWith("Tailmon")), 5000));
            test.addMonitor(browser);
            monitoring = true;
            app.login();   // the page's 로그인 button
            assertTrue("the sign-in page from the live server went to the browser", opened.await(45, TimeUnit.SECONDS));
        } finally {
            if (monitoring) test.removeMonitor(browser);
            TailmonService.turnOff(c);
            if (activity != null) test.runOnMainSync(activity::finish);
            c.getSharedPreferences("identity", Context.MODE_PRIVATE).edit().clear().commit();
        }
    }

}
