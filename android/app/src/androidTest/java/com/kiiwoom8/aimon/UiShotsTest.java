package com.kiiwoom8.aimon;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.app.Dialog;
import android.view.WindowManager;
import java.lang.reflect.Proxy;
import android.view.View;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.io.File;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;

/* Pictures of the phone's own views for a look at the design (docs/DESIGN.md): the notes sheet, the pet's bubble and the pet card,
   light and dark, at the account's text sizes 1.0 and 1.3 (the bubble also in landscape, the 2c scroll fallback), drawn off-screen to PNG files in the app's external files dir `ui-shots` (CI pulls them with adb and
   uploads the artifact `ui-shots`). It checks only that each picture is not blank. */
@RunWith(AndroidJUnit4.class)
public class UiShotsTest {
    private String savedPet;
    private int savedTab;
    private String savedClockTab;

    /* the pictures set the account's text size and some notes: put the caches back for the test classes that run after */
    @Before public void save() {
        Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        savedPet = Account.cache(c).getString("pet", null);
        savedTab = Account.cache(c).getInt("noteTab", 0);
        savedClockTab = Account.cache(c).getString("clockTab", null);
    }

    @After public void restore() {
        Context c = InstrumentationRegistry.getInstrumentation().getTargetContext();
        android.content.SharedPreferences.Editor e = Account.cache(c).edit();
        if (savedPet == null) e.remove("pet"); else e.putString("pet", savedPet);
        e.putInt("noteTab", savedTab);
        if (savedClockTab == null) e.remove("clockTab"); else e.putString("clockTab", savedClockTab);
        e.apply();
        Tx.init(c);
        try { Notes.remember(c, new JSONObject()); } catch (RuntimeException ignored) { /* the next real answer sets it */ }
    }

    private static Notes.Item item(String id, int k, String text, long due, long done, int pin, int c, long at) {
        Notes.Item it = new Notes.Item();
        it.id = id; it.k = k; it.text = text; it.due = due; it.done = done; it.pin = pin; it.c = c; it.at = at;
        return it;
    }

    private static void shot(View v, int w, int h, File out) throws Exception {
        v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
        save(v, w, h, out);
    }

    private static void save(View v, int w, int h, File out) throws Exception {
        v.layout(0, 0, w, h);
        Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        v.draw(new Canvas(b));
        int first = b.getPixel(0, 0);
        boolean varied = false;
        for (int y = 0; y < h && !varied; y += 7) for (int x = 0; x < w; x += 7) if (b.getPixel(x, y) != first) { varied = true; break; }
        assertTrue(out.getName() + " is blank", varied);
        try (FileOutputStream f = new FileOutputStream(out)) { b.compress(Bitmap.CompressFormat.PNG, 100, f); }
    }

    @Test public void notesSheetLightAndDark() throws Exception {
        Context base = InstrumentationRegistry.getInstrumentation().getTargetContext();
        File dir = new File(base.getExternalFilesDir(null), "ui-shots");
        assertTrue(dir.isDirectory() || dir.mkdirs());
        for (boolean night : new boolean[]{false, true}) for (int tsize : new int[]{0, 2}) {
            Configuration cfg = new Configuration(base.getResources().getConfiguration());
            cfg.uiMode = (cfg.uiMode & ~Configuration.UI_MODE_NIGHT_MASK) | (night ? Configuration.UI_MODE_NIGHT_YES : Configuration.UI_MODE_NIGHT_NO);
            Context c = base.createConfigurationContext(cfg);
            Account.cache(c).edit().putString("pet", new JSONObject().put("lang", "en").put("tsize", tsize).toString()).putInt("noteTab", 0).apply();
            Tx.init(c);
            Notes.remember(c, new JSONObject().put("now", System.currentTimeMillis()).put("seq", 1).put("feat", 2).put("arc", 3).put("items", new JSONArray()));
            NoteSheet s = new NoteSheet(c, new NoteSheet.Listener() {
                @Override public void send(Notes.Item item, String text, long due, String choice, int kind) {}
                @Override public void toggle(Notes.Item item, boolean done) {}
                @Override public void delete(Notes.Item item) {}
                @Override public void move(Notes.Item item, String after) {}
                @Override public void moveTo(Notes.Item item, int kind) {}
                @Override public void pickTime(int minuteOfDay) {}
                @Override public void closed(String draft) {}
                @Override public void listen() {}
                @Override public boolean canListen() { return true; }
                @Override public boolean canKeep() { return true; }
            });
            long now = System.currentTimeMillis();
            List<Notes.Item> l = new ArrayList<>();
            l.add(item("n00000001", 0, "Dentist #health", now + 86400000L, 0, 1, 4, 1));
            l.add(item("n00000002", 0, "Call the bank about the card #errands", now - 3600000, 0, 0, 0, 2));
            l.add(item("n00000003", 0, "Done already", 0, now - 60000, 0, 0, 3));
            l.add(item("n00000004", 1, "[ ] milk #shop\n[x] eggs\n[x] bread\n[ ] receipt", 0, 0, 1, 8, 4));
            Notes.sort(l);
            s.setItems(l);
            float d = c.getResources().getDisplayMetrics().density;
            shot(s, Math.round(360 * d), Math.round(720 * d), new File(dir, "notes-" + (night ? "dark" : "light") + "-ts" + tsize + ".png"));
            if (tsize == 0) {   // the empty state, with its art
                s.setItems(new ArrayList<Notes.Item>());
                shot(s, Math.round(360 * d), Math.round(720 * d), new File(dir, "notes-empty-" + (night ? "dark" : "light") + ".png"));
            }
        }
    }

    private static Context themed(Context base, boolean night, int tsize) throws Exception {
        Configuration cfg = new Configuration(base.getResources().getConfiguration());
        cfg.uiMode = (cfg.uiMode & ~Configuration.UI_MODE_NIGHT_MASK) | (night ? Configuration.UI_MODE_NIGHT_YES : Configuration.UI_MODE_NIGHT_NO);
        Context c = base.createConfigurationContext(cfg);
        Account.cache(c).edit().putString("pet", new JSONObject().put("lang", "en").put("tsize", tsize).toString()).apply();
        Tx.init(c);
        return c;
    }

    private static File folder(Context base) {
        File dir = new File(base.getExternalFilesDir(null), "ui-shots");
        assertTrue(dir.isDirectory() || dir.mkdirs());
        return dir;
    }

    /* the bubble is built by show() and handed to a stand-in WindowManager that keeps the view instead of adding a window */
    @Test public void bubbleLightDarkAndLandscape() throws Exception {
        final Context base = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final File dir = folder(base);
        final Throwable[] failed = new Throwable[1];
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            try {
                for (boolean night : new boolean[]{false, true}) for (int tsize : new int[]{0, 2}) for (boolean land : new boolean[]{false, true}) {
                    if (land && (night || tsize == 0)) continue;   // one landscape picture: light, text size 1.3
                    Context c = themed(base, night, tsize);
                    float d = c.getResources().getDisplayMetrics().density;
                    final View[] added = new View[1];
                    WindowManager wm = (WindowManager) Proxy.newProxyInstance(WindowManager.class.getClassLoader(), new Class<?>[]{WindowManager.class},
                            (p, m, a) -> { if (m.getName().equals("addView")) added[0] = (View) a[0]; return null; });
                    final int sz = tsize;
                    PetBubble.Host host = (PetBubble.Host) Proxy.newProxyInstance(PetBubble.Host.class.getClassLoader(), new Class<?>[]{PetBubble.Host.class},
                            (p, m, a) -> {
                                String n = m.getName();
                                if (n.equals("setting")) return n.equals("setting") && "tsize".equals(a[0]) ? sz : 0;
                                if (n.equals("size") || n.equals("sizeMax")) return 3;
                                if (n.equals("noteOn") || n.equals("shortcutsOn") || n.equals("alarmOn")) return true;
                                Class<?> r = m.getReturnType();
                                return r == boolean.class ? (Object) false : r == int.class ? (Object) 0 : r == long.class ? (Object) 0L : r == float.class ? (Object) 0f : null;
                            });
                    PetBubble b = new PetBubble(c, wm, host);
                    Rect work = land ? new Rect(0, 0, Math.round(800 * d), Math.round(360 * d)) : new Rect(0, 0, Math.round(360 * d), Math.round(720 * d));
                    Rect pet = new Rect(work.right - Math.round(110 * d), work.centerY(), work.right - Math.round(30 * d), work.centerY() + Math.round(80 * d));
                    b.show(pet, work);
                    if (added[0] == null) throw new AssertionError("the bubble did not build");
                    View v = added[0];
                    v.measure(View.MeasureSpec.makeMeasureSpec(v.getMeasuredWidth(), View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(v.getMeasuredHeight(), View.MeasureSpec.EXACTLY));
                    save(v, v.getMeasuredWidth(), v.getMeasuredHeight(), new File(dir, "bubble-" + (night ? "dark" : "light") + "-ts" + tsize + (land ? "-landscape" : "") + ".png"));
                    if (land) assertTrue("landscape bubble " + v.getMeasuredHeight() + " px taller than " + work.height(), v.getMeasuredHeight() <= work.height() + Math.round(24 * d));
                    b.dismiss(false);
                }
            } catch (Throwable t) { failed[0] = t; }
        });
        if (failed[0] != null) throw new AssertionError(failed[0]);
    }

    @Test public void petCardLightAndDark() throws Exception {
        final Context base = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final File dir = folder(base);
        final Throwable[] failed = new Throwable[1];
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            try {
                for (boolean night : new boolean[]{false, true}) for (int tsize : new int[]{0, 2}) {
                    Context c = themed(base, night, tsize);
                    float d = c.getResources().getDisplayMetrics().density;
                    Dialog dialog = PetCard.build(c, "Delete this note?", "It moves to the archive and stays there for 30 days.", null,
                            new String[]{"Delete", "Cancel"}, null);
                    View v = dialog.getWindow().getDecorView();
                    int w = Math.round(320 * d), h = Math.round(360 * d);
                    v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.AT_MOST));
                    save(v, w, v.getMeasuredHeight(), new File(dir, "petcard-" + (night ? "dark" : "light") + "-ts" + tsize + ".png"));
                }
            } catch (Throwable t) { failed[0] = t; }
        });
        if (failed[0] != null) throw new AssertionError(failed[0]);
    }

    /* the four tabs of the 알람 sheet, one height each (docs/ANDROID.md "알람") */
    @Test public void clockTabsLightAndDark() throws Exception {
        final Context base = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final File dir = folder(base);
        final Throwable[] failed = new Throwable[1];
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            try {
                for (boolean night : new boolean[]{false, true}) for (int tsize : new int[]{0, 2}) {
                    Context c = themed(base, night, tsize);
                    ClockSheet.Listener listener = new ClockSheet.Listener() {
                        @Override public void addAlarm(String hhmm) { }
                        @Override public void add(String text) { }
                        @Override public void patch(Alarms.Item item, JSONObject patch) { }
                        @Override public void delete(Alarms.Item item) { }
                        @Override public void pickTime(int m) { }
                        @Override public void addTimer(double minutes) { }
                        @Override public void stopwatch(String press) { }
                        @Override public void cities(List<String> cities) { }
                        @Override public void openWeb() { }
                        @Override public void closed() { }
                    };
                    ClockSheet s = new ClockSheet(c, listener);
                    ClockAlarms alarms = new ClockAlarms(c, s, listener);
                    s.addTab("alarm", Tx.t("CK_TAB_ALARM"), alarms);
                    s.addTab("timer", Tx.t("CK_TAB_TIMER"), new ClockTimers(c, s, listener));
                    s.addTab("stopwatch", Tx.t("CK_TAB_STOPWATCH"), new ClockStopwatch(c, s, listener));
                    s.addTab("world", Tx.t("CK_TAB_WORLD"), new ClockWorld(c, s, listener));
                    List<Alarms.Item> l = new ArrayList<>();
                    for (int i = 0; i < 3; i++) {
                        Alarms.Item it = new Alarms.Item();
                        it.id = "a" + i; it.t = String.format(java.util.Locale.US, "%02d:30", 7 + i); it.days = 31; it.on = i != 1;
                        l.add(it);
                    }
                    alarms.setItems(l, new ArrayList<String>(), 0);
                    float d = c.getResources().getDisplayMetrics().density;
                    String[] ids = {"alarm", "timer", "stopwatch", "world"};
                    for (int k = 0; k < 4; k++) {
                        s.showTab(k);
                        shot(s, Math.round(360 * d), Math.round(720 * d), new File(dir, "clock-" + ids[k] + "-" + (night ? "dark" : "light") + "-ts" + tsize + ".png"));
                    }
                }
            } catch (Throwable t) { failed[0] = t; }
        });
        if (failed[0] != null) throw new AssertionError(failed[0]);
    }
}
