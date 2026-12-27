package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.UserManager;

import org.json.JSONArray;
import org.json.JSONObject;

/* Alarms before the first unlock after a reboot (docs/ANDROID.md "알람", Direct Boot). The phone's own storage (the account's key, the
   cache) is locked until the user unlocks the screen for the first time, and AlarmManager forgets every alarm at a reboot. So the
   alarm module keeps a small copy in device-protected storage ("alarm-boot": times, labels, the ring's own settings; never the
   account key or an address) and, while the storage is locked, `Account.cache` and `Account.prefs` hand out that file instead. The
   code that rings (Alarms, AlarmRing, AlarmActivity) is not changed by this: it reads the same keys, finds the module on, the view,
   what rang already, the language and `alarm_slide`, and writes its answers (a stop, a snooze) to the same keys. Nothing here
   reaches the network: Account.signedIn is false while locked, so every call fails as an offline phone's does. At the first
   Alarms.schedule after the unlock (TailmonBoot's BOOT_COMPLETED) `merge` puts what was kept while locked (what rang, the answers)
   into the account's cache, and the answers go to the server as any waiting answer does.
   AlarmReceiver, AlarmRing and AlarmActivity are directBootAware; Android 15 refuses a mediaPlayback foreground service from a
   boot broadcast, so LOCKED_BOOT_COMPLETED only sets AlarmManager (setAlarmClock, at the next fire; a fire already due is set one
   second ahead) and the ring starts from that alarm's receiver, which Android allows. */
final class AlarmBoot {
    private AlarmBoot() {}

    /** the emulator test says the storage is locked (null: ask Android) */
    static volatile Boolean forced;

    private static volatile boolean unlocked;   // once unlocked it stays so until the next reboot (the hot paths ask often)

    static boolean locked(Context c) {
        Boolean f = forced;
        if (f != null) return f;
        if (unlocked) return false;
        UserManager um = c.getSystemService(UserManager.class);
        if (um == null || um.isUserUnlocked()) { unlocked = true; return false; }
        return true;
    }

    /** the file that holds the copy; its keys are the ones of the account's cache */
    static SharedPreferences prefs(Context c) {
        Context app = c.getApplicationContext() == null ? c : c.getApplicationContext();
        Context d = app.isDeviceProtectedStorage() ? app : app.createDeviceProtectedStorageContext();
        return d.getSharedPreferences("alarm-boot", Context.MODE_PRIVATE);
    }

    /** what Account.cache and Account.prefs give while the storage is locked: the copy, marked as written to */
    static SharedPreferences whileLocked(Context c) {
        SharedPreferences p = prefs(c);
        if (!p.getBoolean("dirty", false)) p.edit().putBoolean("dirty", true).commit();
        return p;
    }

    /** the keys the copy holds, copied from the account's cache (unlocked): the kept view, what rang, the module switches and the language */
    static synchronized void save(Context c) {
        if (locked(c)) return;
        try {
            SharedPreferences from = Account.cache(c), to = prefs(c);
            JSONObject modules = new JSONObject();
            JSONObject all = Account.modules(c);
            modules.put("alarm", all.optInt("alarm", 1));
            if (all.has("alarm_slide")) modules.put("alarm_slide", all.opt("alarm_slide"));
            JSONObject pet = new JSONObject().put("lang", Account.pet(c).optString("lang", ""));
            String view = from.getString("alarmsView", ""), handled = from.getString("alarmsHandled", "[]");
            SharedPreferences.Editor e = null;
            if (!view.equals(to.getString("alarmsView", ""))) (e = edit(to, e)).putString("alarmsView", view);
            if (from.getLong("alarmsOff", 0) != to.getLong("alarmsOff", 0)) (e = edit(to, e)).putLong("alarmsOff", from.getLong("alarmsOff", 0));
            if (from.getLong("alarmsSeq", 0) != to.getLong("alarmsSeq", 0)) (e = edit(to, e)).putLong("alarmsSeq", from.getLong("alarmsSeq", 0));
            if (!modules.toString().equals(to.getString("modules", ""))) (e = edit(to, e)).putString("modules", modules.toString());
            if (!pet.toString().equals(to.getString("pet", ""))) (e = edit(to, e)).putString("pet", pet.toString());
            if (!handled.equals(to.getString("alarmsHandled", "[]"))) (e = edit(to, e)).putString("alarmsHandled", handled);
            if (e != null) e.apply();
        } catch (Exception ignored) {
            // the copy stays as it was: the next schedule writes it again
        }
    }

    private static SharedPreferences.Editor edit(SharedPreferences p, SharedPreferences.Editor e) { return e != null ? e : p.edit(); }

    /** after the unlock: what was kept while locked (what rang, the answers, the quiet changes) goes into the account's cache; the answers are
     *  sent from there. True when a waiting entry came in: the caller puts the outbox's changes onto the view it has (Alarms.replayOutbox). */
    static synchronized boolean merge(Context c) {
        if (locked(c)) return false;
        SharedPreferences boot = prefs(c);
        if (!boot.getBoolean("dirty", false)) return false;
        boolean answers = false;
        try {
            SharedPreferences cache = Account.cache(c);
            JSONArray handled = new JSONArray(cache.getString("alarmsHandled", "[]")), kept = new JSONArray(boot.getString("alarmsHandled", "[]"));
            for (int i = 0; i < kept.length(); i++) {
                String k = kept.optString(i);
                boolean there = false;
                for (int j = 0; j < handled.length(); j++) if (k.equals(handled.optString(j))) there = true;
                if (!there) handled.put(k);
            }
            JSONArray outbox = new JSONArray(cache.getString("alarmsOutbox", "[]")), waiting = new JSONArray(boot.getString("alarmsOutbox", "[]"));
            for (int i = 0; i < waiting.length(); i++) {
                JSONObject w = waiting.optJSONObject(i);
                if (w == null) continue;
                boolean there = false;
                for (int j = 0; j < outbox.length(); j++) {
                    JSONObject o = outbox.optJSONObject(j);
                    if (o != null && o.optString("req").equals(w.optString("req"))) there = true;
                }
                if (!there) { outbox.put(w); answers = true; }
            }
            // the same bound as markHandled keeps
            JSONArray trimmed = new JSONArray();
            for (int i = Math.max(0, handled.length() - 60); i < handled.length(); i++) trimmed.put(handled.optString(i));
            cache.edit().putString("alarmsHandled", trimmed.toString()).putString("alarmsOutbox", outbox.toString()).commit();
            boot.edit().putString("alarmsOutbox", "[]").putBoolean("dirty", false).commit();
        } catch (Exception e) {
            return false;   // kept as it is: the next schedule merges again
        }
        if (answers) Alarms.refreshAsync(c);   // the answers go to the server
        return answers;
    }
}
