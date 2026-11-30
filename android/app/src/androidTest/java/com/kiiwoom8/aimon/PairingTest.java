package com.kiiwoom8.aimon;

import android.content.Context;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

@RunWith(AndroidJUnit4.class)
public class PairingTest {
    @Test public void pairedPhoneReadsPcShortcutAndReturnsPet() throws Exception {
        assumeTrue("true".equals(InstrumentationRegistry.getArguments().getString("livePairing")));
        Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        // Opt-in check on a clean emulator. Never use a pre-existing phone identity.
        assertTrue(Account.device(c).isEmpty());
        Account.Id pc = null;
        try {
            JSONObject reg = Account.request(c, new Account.Id("", ""), "register",
                    new JSONArray().put("pc").put("Aimon CI PC"), 30000);
            pc = new Account.Id(reg.getString("key"), reg.getString("device"));
            Account.ensure(c);
            String code = Account.request(c, pc, "pairCode", new JSONArray(), 30000).getString("code");
            Account.join(c, code);
            Account.Id phone = Account.ensure(c);
            assertEquals(2, Account.request(c, phone, "whoami", new JSONArray(), 30000).getJSONArray("devices").length());
            Account.request(c, pc, "claim", new JSONArray().put("input"), 30000);
            JSONObject slots = new JSONObject().put("slots", new JSONObject().put("1", "Example | https://example.org/"));
            Account.request(c, pc, "put", new JSONArray().put("slots").put(slots), 30000);
            JSONObject changes = Account.request(c, phone, "wait", new JSONArray().put(0).put(0), 30000);
            Account.storeSlots(c, phone, changes.getJSONObject("docs").getJSONObject("slots"));
            assertEquals("Example | https://example.org/", new JSONObject(Account.cache(c).getString("slots", "{}")).getString("1"));
            assertEquals(phone.device, Account.request(c, phone, "claim", new JSONArray().put("unlock"), 30000).getString("owner"));
            assertEquals(pc.device, Account.request(c, phone, "send", new JSONArray().put("pc"), 30000).getString("owner"));
        } finally {
            try {
                if (!Account.device(c).isEmpty()) Account.request(c, Account.ensure(c), "forget", new JSONArray(), 30000);
            } finally {
                if (pc != null) Account.request(c, pc, "forget", new JSONArray(), 30000);
                c.getSharedPreferences("identity", Context.MODE_PRIVATE).edit().clear().commit();
            }
        }
    }
}
