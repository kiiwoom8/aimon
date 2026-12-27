package com.kiiwoom8.aimon;

import org.junit.After;
import org.junit.Before;
import org.junit.Test;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;

/* The alarms' trail on the phone (AlarmTrace), with a made clock and a file of its own: no alarm, no sound, no device, no network.
   `bash tools/android_javac.sh --run-quiet` runs it on a PC; CI also as one of the emulator tests. */
public class AlarmTraceTest {
    private static final long FIRE = 1_800_000_000_000L, MIN = 60000L;
    private File dir, file;
    private long now;

    @Before public void setUp() throws Exception {
        dir = Files.createTempDirectory("aimontrace").toFile();
        file = new File(dir, "alarm-trace.log");
        now = FIRE - 60 * MIN;
        AlarmTrace.forget();
        AlarmTrace.testFile = file;
        AlarmTrace.clock = () -> now;
    }

    @After public void tearDown() {
        AlarmTrace.forget();
        AlarmTrace.testFile = null;
        AlarmTrace.clock = System::currentTimeMillis;
        File[] all = dir.listFiles();
        if (all != null) for (File f : all) f.delete();
        dir.delete();
    }

    private static final AlarmTrace.Plan NONE = (id, at) -> false, ALL = (id, at) -> true;

    private String text() throws Exception {
        assertTrue(AlarmTrace.settle(5000));
        return file.isFile() ? new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8) : "";
    }

    /** "step detail" of every line, each one checked as the server does (server/Alarms.js TRAIL_LINE_) */
    private List<String> steps() throws Exception {
        List<String> out = new ArrayList<>();
        for (String row : text().split("\n")) {
            if (row.isEmpty()) continue;
            assertTrue(row, row.matches("\\d{13}\t[0-9: -]{19}\tphone\t[a-z_]{1,12}\t[A-Za-z0-9_-]{1,24}\t\\d{1,13}\t[A-Za-z0-9_=.: -]{1,96}"));
            String[] p = row.split("\t");
            out.add(p[3] + " " + p[6]);
        }
        return out;
    }

    @Test public void aRingIsOneLineAStepWithItsTime() throws Exception {
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        now = FIRE + 200;
        AlarmTrace.awake(null, "a1", FIRE, false);
        now = FIRE + 900;
        AlarmTrace.log(null, "sound", "a1", FIRE, "ok=1 kind=default hard=0");
        now = FIRE + 30000;
        AlarmTrace.log(null, "end", "a1", FIRE, "act=stop");
        assertEquals(List.of("armed exact=1", "awake late=200", "sound ok=1 kind=default hard=0", "end act=stop"), steps());
        assertTrue(text().startsWith((FIRE - 60 * MIN) + "\t"));
        assertTrue(text().contains("\n" + (FIRE + 30000) + "\t"));
    }

    @Test public void armedIsToldOnceAndDisarmedOnlyWhenItLeftThePlan() throws Exception {
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        AlarmTrace.armed(null, "a2", FIRE - 10 * MIN, true, ALL);   // a nearer one; a1 still waits
        AlarmTrace.armed(null, "a1", FIRE, true, (id, at) -> id.equals("a1"));   // a2 deleted before its time
        now = FIRE + MIN;
        AlarmTrace.armed(null, "", 0, false, NONE);                  // a1's time came: not taken off
        assertEquals(List.of("armed exact=1", "armed exact=1", "disarmed why=list", "armed exact=1"), steps());
    }

    @Test public void aFartherAlarmDeletedBehindANearerOneIsDisarmed() throws Exception {
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        AlarmTrace.armed(null, "a2", FIRE - 10 * MIN, true, ALL);
        AlarmTrace.boot(null);
        AlarmTrace.forget();   // and it is known after a restart
        AlarmTrace.armed(null, "a2", FIRE - 10 * MIN, true, (id, at) -> id.equals("a2"));
        AlarmTrace.armed(null, "a2", FIRE - 10 * MIN, true, (id, at) -> id.equals("a2"));
        assertEquals(List.of("armed exact=1", "armed exact=1", "boot -", "disarmed why=list", "armed exact=1"), steps());
        assertTrue(text(), text().contains("\tdisarmed\ta1\t" + FIRE + "\t"));
    }

    @Test public void aNewProcessKnowsWhatWasArmedAndARestartOfThePhoneArmsAgain() throws Exception {
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        AlarmTrace.forget();
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        assertEquals(1, steps().size());
        AlarmTrace.boot(null);
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        assertEquals(List.of("armed exact=1", "boot -", "armed exact=1"), steps());
    }

    @Test public void aWriteThatFailsReachesNobody() throws Exception {
        assertTrue(file.mkdir());   // the file cannot be opened
        AlarmTrace.armed(null, "a1", FIRE, true, ALL);
        AlarmTrace.awake(null, "a1", FIRE, false);
        AlarmTrace.log(null, "sound", "a1", FIRE, "ok=1");
        assertEquals("", text());
        AlarmTrace.testFile = null;   // no context to find the file with either
        AlarmTrace.log(null, "sound", "a1", FIRE, "ok=1");
        AlarmTrace.log(null, "volume", "a1", FIRE, () -> { throw new IllegalStateException("no audio service"); });
        assertTrue(AlarmTrace.settle(5000));
        AlarmTrace.testFile = file;
        assertTrue(file.delete());
        AlarmTrace.log(null, "end", "a1", FIRE, "act=stop");   // the writer lives on
        assertEquals(List.of("end act=stop"), steps());
    }

    @Test public void theCallerNeverWaitsForTheFile() throws Exception {
        java.util.concurrent.CountDownLatch slow = new java.util.concurrent.CountDownLatch(1);
        AlarmTrace.log(null, "volume", "a1", FIRE, () -> { slow.await(); return "pct=60"; });
        for (int i = 0; i < 500; i++) AlarmTrace.log(null, "sound", "a1", FIRE, "ok=1");   // would never return if it waited
        assertFalse(AlarmTrace.settle(50));
        slow.countDown();
        for (int i = 0; i < 100 && !AlarmTrace.settle(100); i++) Thread.sleep(10);
        assertTrue("what the queue cannot hold is dropped", steps().size() <= 70);
    }

    @Test public void theFileStaysSmallAndWhatIsSentSmaller() throws Exception {
        for (int i = 0; i < 900; i++) {
            now += 1000;
            AlarmTrace.log(null, "sound", "a1", FIRE, "ok=1 n=" + i);
            if (i % 40 == 0) assertTrue(AlarmTrace.settle(5000));
        }
        List<String> kept = steps();
        assertTrue(file.length() <= AlarmTrace.FILE_MAX + 200);
        assertEquals("sound ok=1 n=899", kept.get(kept.size() - 1));
        String send = AlarmTrace.recent(text(), now);
        assertTrue(send.length() <= AlarmTrace.SEND_MAX && send.endsWith("n=899\n") && send.matches("(?s)\\d{13}\t.*"));
        assertEquals("nothing older than a week", "", AlarmTrace.recent(text(), now + AlarmTrace.SEND_MS + 1000000));
    }

    @Test public void aFieldNeverHoldsASeparatorOrAName() throws Exception {
        AlarmTrace.log(null, "skip", "a\t1\n", FIRE, "why=기상\tx\n");
        assertEquals(List.of("skip why=___x_"), steps());
    }
}
