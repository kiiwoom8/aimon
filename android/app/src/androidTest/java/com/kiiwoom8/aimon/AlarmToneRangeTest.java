package com.kiiwoom8.aimon;

import org.junit.Test;

import static org.junit.Assert.*;

/* The rules of an alarm sound's part (AlarmToneRange): the boundary table; no Android is touched. */
public class AlarmToneRangeTest {
    private static final long MIN = AlarmToneRange.MIN, MAX = AlarmToneRange.MAX;

    private static void is(String why, long[] got, long s, long e) {
        assertArrayEquals(why + " -> " + got[0] + ".." + got[1], new long[]{s, e}, got);
    }

    private static void ok(long d, long[] r) {
        assertTrue("0 <= s < e <= " + d + ": " + r[0] + ".." + r[1], AlarmToneRange.valid(d, r[0], r[1]));
    }

    @Test public void initialPart() {
        is("a new file: its first three minutes", AlarmToneRange.initial(200000, 0, 0, false), 0, MAX);
        is("a short file: all of it", AlarmToneRange.initial(5000, 0, 0, false), 0, 5000);
        is("the saved part of this file", AlarmToneRange.initial(200000, 30000, 60000, true), 30000, 60000);
        is("another file ignores the saved part", AlarmToneRange.initial(200000, 30000, 60000, false), 0, MAX);
        is("a saved end past the length is clamped", AlarmToneRange.initial(50000, 30000, 90000, true), 30000, 50000);
        is("a saved start past the length leaves MIN", AlarmToneRange.initial(50000, 70000, 90000, true), 50000 - MIN, 50000);
        is("a saved part over three minutes is cut", AlarmToneRange.initial(400000, 0, 300000, true), 0, MAX);
        is("a saved part the server would refuse", AlarmToneRange.initial(50000, 9000, 9000, true), 0, 50000);
        is("a negative start", AlarmToneRange.initial(50000, -5, 900, true), 0, 50000);
        is("a file shorter than MIN is whole", AlarmToneRange.initial(60, 0, 0, false), 0, 60);
        is("no length", AlarmToneRange.initial(0, 0, 0, false), 0, 0);
    }

    @Test public void startHandle() {
        long d = 200000;
        is("plain", AlarmToneRange.moveStart(d, 0, 60000, 10000), 10000, 60000);
        is("below zero", AlarmToneRange.moveStart(d, 5000, 60000, -900), 0, 60000);
        is("past the end pushes the end", AlarmToneRange.moveStart(d, 0, 60000, 90000), 90000, 90000 + MIN);
        is("onto the end (s == e) keeps MIN", AlarmToneRange.moveStart(d, 0, 60000, 60000), 60000, 60000 + MIN);
        is("end - MIN", AlarmToneRange.moveStart(d, 0, 60000, 60000 - MIN), 60000 - MIN, 60000);
        is("at the file's end leaves MIN", AlarmToneRange.moveStart(d, 0, 60000, d), d - MIN, d);
        is("past the file's end", AlarmToneRange.moveStart(d, 0, 60000, d + 5000), d - MIN, d);
        is("duration - 1 (rounds to the end)", AlarmToneRange.moveStart(d, 0, 60000, d - 1), d - MIN, d);
        is("rounds to 100 ms", AlarmToneRange.moveStart(d, 0, 60000, 12349), 12300, 60000);
        is("a later start never lengthens the part", AlarmToneRange.moveStart(d, 0, MAX, 60000), 60000, MAX);
        is("an earlier start past three minutes drags the end along", AlarmToneRange.moveStart(500000, 300000, 480000, 100000), 100000, 100000 + MAX);
        is("exactly three minutes stays", AlarmToneRange.moveStart(500000, 300000, 480000, 300000 - 0), 300000, 480000);
    }

    @Test public void endHandle() {
        long d = 200000;
        is("plain", AlarmToneRange.moveEnd(d, 10000, 60000, 70000), 10000, 70000);
        is("past the file's end (the start follows: three minutes at most)", AlarmToneRange.moveEnd(d, 10000, 60000, d + 9000), d - MAX, d);
        is("duration - 1 clamps to the duration exactly", AlarmToneRange.moveEnd(d, 10000, 60000, d - 1), d - MAX, d);
        is("onto the start pushes the start", AlarmToneRange.moveEnd(d, 10000, 60000, 10000), 10000 - MIN, 10000);
        is("below MIN from zero", AlarmToneRange.moveEnd(d, 0, 60000, 0), 0, MIN);
        is("start + MIN", AlarmToneRange.moveEnd(d, 10000, 60000, 10000 + MIN), 10000, 10000 + MIN);
        is("pushing the start to zero", AlarmToneRange.moveEnd(d, 50, 60000, 60), 0, MIN);
        is("MAX exactly", AlarmToneRange.moveEnd(d, 0, 60000, MAX), 0, MAX);
        is("MAX + 1 drags the start along (rounds first)", AlarmToneRange.moveEnd(500000, 0, 60000, MAX + 100), 100, MAX + 100);
        is("three minutes in a long file", AlarmToneRange.moveEnd(500000, 0, 60000, 400000), 400000 - MAX, 400000);
    }

    @Test public void nudges() {
        long d = 10000;
        is("start later", AlarmToneRange.nudgeStart(d, 1000, 5000, 1), 1100, 5000);
        is("start earlier", AlarmToneRange.nudgeStart(d, 1000, 5000, -1), 900, 5000);
        is("start at zero stays", AlarmToneRange.nudgeStart(d, 0, 5000, -1), 0, 5000);
        is("start later at end - MIN pushes the end", AlarmToneRange.nudgeStart(d, 4900, 5000, 1), 5000, 5100);
        is("start at the last step", AlarmToneRange.nudgeStart(d, d - MIN, d, 1), d - MIN, d);
        is("end earlier", AlarmToneRange.nudgeEnd(d, 1000, 5000, -1), 1000, 4900);
        is("end at the duration stays", AlarmToneRange.nudgeEnd(d, 1000, d, 1), 1000, d);
        is("end earlier at start + MIN pushes the start", AlarmToneRange.nudgeEnd(d, 4900, 5000, -1), 4800, 4900);
        is("end earlier at MIN from zero stays", AlarmToneRange.nudgeEnd(d, 0, MIN, -1), 0, MIN);
        is("a saved end off the grid takes the last step to the duration", AlarmToneRange.nudgeEnd(1250, 0, 1234, 1), 0, 1250);
        is("end later at MAX drags the start", AlarmToneRange.nudgeEnd(500000, 0, MAX, 1), 100, MAX + 100);
        is("start earlier at MAX drags the end", AlarmToneRange.nudgeStart(500000, 100000, 100000 + MAX, -1), 99900, 99900 + MAX);
    }

    @Test public void shortFiles() {
        is("shorter than MIN: the whole file by the start", AlarmToneRange.moveStart(60, 0, 60, 30), 0, 60);
        is("shorter than MIN: the whole file by the end", AlarmToneRange.moveEnd(60, 0, 60, 30), 0, 60);
        assertTrue(AlarmToneRange.valid(60, 0, 60));
        assertFalse("no length: nothing is valid", AlarmToneRange.valid(0, 0, 0));
        is("no length gives nothing", AlarmToneRange.moveStart(0, 0, 0, 5), 0, 0);
    }

    @Test public void everyPathStaysValid() {
        long[] lengths = {60, 100, 101, 150, 199, 250, 1234, 9999, 179999, 180000, 180001, 200000, 612345};
        long[] points = {-5000, -1, 0, 1, 49, 50, 99, 100, 101, 1234, 90000, 179900, 180000, 180001, 200000, 612345, 9999999};
        for (long d : lengths) {
            long[] r = AlarmToneRange.initial(d, 0, 0, false);
            ok(d, r);
            for (long a : points) for (long b : points) {
                long[] start = AlarmToneRange.moveStart(d, r[0], r[1], a);
                ok(d, start);
                long[] end = AlarmToneRange.moveEnd(d, start[0], start[1], b);
                ok(d, end);
                ok(d, AlarmToneRange.moveStart(d, end[0], end[1], b));
                ok(d, AlarmToneRange.moveEnd(d, end[0], end[1], a));
                ok(d, AlarmToneRange.nudgeStart(d, end[0], end[1], 1));
                ok(d, AlarmToneRange.nudgeStart(d, end[0], end[1], -1));
                ok(d, AlarmToneRange.nudgeEnd(d, end[0], end[1], 1));
                ok(d, AlarmToneRange.nudgeEnd(d, end[0], end[1], -1));
                ok(d, AlarmToneRange.initial(d, a, b, true));
            }
        }
    }
}
