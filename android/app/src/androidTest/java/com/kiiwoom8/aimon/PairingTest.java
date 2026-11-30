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
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

@RunWith(AndroidJUnit4.class)
public class PairingTest {
    @Test public void pairPhoneTapOverlayAndOpenPcLink() throws Exception {
        assumeTrue("true".equals(InstrumentationRegistry.getArguments().getString("livePairing")));
        Instrumentation test = InstrumentationRegistry.getInstrumentation();
        Context c = test.getTargetContext();
        UiDevice screen = UiDevice.getInstance(test);
        assertTrue("use a fresh emulator", Account.device(c).isEmpty());
        Account.Id pc = null;
        Activity activity = null;
        boolean monitoring = false;
        final String page = "https://example.org/aimon-test";
        CountDownLatch opened = new CountDownLatch(1);
        Instrumentation.ActivityMonitor browser = new Instrumentation.ActivityMonitor() {
            @Override public Instrumentation.ActivityResult onStartActivity(Intent intent) {
                if (Intent.ACTION_VIEW.equals(intent.getAction()) && page.equals(intent.getDataString())
                        && intent.getPackage() != null && !c.getPackageName().equals(intent.getPackage()))
                    opened.countDown();
                return null;
            }
        };
        try {
            JSONObject reg = Account.request(c, new Account.Id("", ""), "register",
                    new JSONArray().put("pc").put("Aimon CI PC"), 30000);
            pc = new Account.Id(reg.getString("key"), reg.getString("device"));
            Account.request(c, pc, "claim", new JSONArray().put("input"), 30000);
            String code = Account.request(c, pc, "pairCode", new JSONArray(), 30000).getString("code");
            JSONObject slots = new JSONObject().put("slots", new JSONObject().put("1", "Example | " + page));
            Account.request(c, pc, "put", new JSONArray().put("slots").put(slots), 30000);

            screen.executeShellCommand("appops set " + c.getPackageName() + " SYSTEM_ALERT_WINDOW allow");
            screen.executeShellCommand("pm grant " + c.getPackageName() + " android.permission.POST_NOTIFICATIONS");
            activity = test.startActivitySync(new Intent(c, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            tap(screen, "다른 앱 위에 펫 표시");
            tap(screen, "계정");
            tap(screen, "다른 기기의 코드 입력");
            UiObject2 input = screen.wait(Until.findObject(By.clazz("android.widget.EditText")), 15000);
            assertNotNull("pairing code field", input); input.setText(code);
            tap(screen, "연결");
            UiObject2 list = screen.findObject(By.scrollable(true));
            if (list != null) list.scroll(Direction.UP, 1f);   // the result line is under the tabs
            boolean joined = screen.wait(Until.hasObject(By.text("기기를 연결했어요.")), 45000);
            if (!joined) fail("after joining the screen shows: " + texts(screen));

            Account.Id phone = Account.ensure(c);
            assertEquals(2, Account.request(c, phone, "whoami", new JSONArray(), 30000).getJSONArray("devices").length());
            screen.pressHome();
            // Exercise a real tap on the overlay while another app is foreground.
            UiObject2 pet = screen.wait(Until.findObject(By.desc("Tailmon 바로가기")), 30000);
            assertNotNull("pet overlay after pairing", pet);
            pet.click();
            // The PC bubble's items, with this phone holding her and a PC on the account.
            for (String item : new String[]{"바로가기 편집", "이동 멈춤", "제자리로", "PC로 보내기", "Aimon 계정"})
                assertTrue("bubble item " + item, screen.wait(Until.hasObject(By.text(item)), 15000));
            test.addMonitor(browser);
            monitoring = true;
            tap(screen, "Example");
            assertTrue("PC shortcut sent directly to a web browser", opened.await(15, TimeUnit.SECONDS));
            assertEquals(phone.device, Account.request(c, phone, "presence", new JSONArray(), 30000).getString("owner"));
            assertEquals(pc.device, Account.request(c, phone, "send", new JSONArray().put("pc"), 30000).getString("owner"));
        } finally {
            if (monitoring) test.removeMonitor(browser);
            TailmonService.turnOff(c);
            if (activity != null) test.runOnMainSync(activity::finish);
            try {
                if (!Account.device(c).isEmpty()) Account.request(c, Account.ensure(c), "forget", new JSONArray(), 30000);
            } finally {
                if (pc != null) Account.request(c, pc, "forget", new JSONArray(), 30000);
                c.getSharedPreferences("identity", Context.MODE_PRIVATE).edit().clear().commit();
            }
        }
    }

    private static String texts(UiDevice screen) {
        StringBuilder b = new StringBuilder();
        for (UiObject2 o : screen.findObjects(By.clazz("android.widget.TextView"))) {
            try {
                String t = o.getText();
                if (t != null && !t.isEmpty()) b.append(t).append(" | ");
            } catch (RuntimeException gone) { /* the view changed while reading */ }
        }
        return b.toString();
    }

    private static void tap(UiDevice screen, String label) {
        UiObject2 button = screen.wait(Until.findObject(By.text(label).enabled(true)), 15000);
        UiObject2 page = button == null ? screen.findObject(By.scrollable(true)) : null;
        if (page != null) {   // below the fold on a small screen
            page.scrollUntil(Direction.DOWN, Until.findObject(By.text(label)));
            button = screen.wait(Until.findObject(By.text(label).enabled(true)), 30000);
        }
        assertNotNull(label, button);
        button.click();
    }
}
