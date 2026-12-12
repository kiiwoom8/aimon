package com.kiiwoom8.aimon;

import org.junit.Test;

import static org.junit.Assert.*;

/* The sound path of a screen recording (RecMix, the twin of the PC's recmix.h and of tools/recorder_test.c): synthetic
   streams with a clock 0.1 % fast or slow, a silent hole, a discontinuity, mixed through the same functions
   ScreenRecorder calls. Plain JUnit, no device needed. Proves:
   - a sound placed on the timeline stays within DRIFT_MS + 1 ms of the clock over a device clock 0.1 % off;
   - a hole is exact zeros and the next packet lands on its stamp;
   - after finish() the stream is the clock's length to the frame;
   - a packet from before the start is cut; mono converts; the soft limiter leaves a quiet mix alone and never
     reaches full scale. */
public class RecMixTest {
    private static final int RATE = 44100;
    private static final int POLL = RATE / 100;            // a poll every 10 ms
    private static final short IMPULSE = 20000;

    /* One simulated device: its clock runs at (1 + drift) of the wall clock. Sample s of the device happens at wall
       time s / (1 + drift); a packet's stamp is that of its first sample. */
    private static final class Dev {
        final double drift;
        final int every;
        long dev, nextImp;
        int impN;

        Dev(double drift, int first, int every) {
            this.drift = drift;
            this.every = every;
            impN = first;
            nextImp = Math.round((double) first * RATE * (1.0 + drift));
        }

        /** the packet of the device samples up to wall time w (frames): fills buf, returns the count; stamp[0] = its stamp */
        int packet(long w, short[] buf, long[] stamp) {
            long upto = (long) Math.floor((double) w * (1.0 + drift));
            int n = 0;
            stamp[0] = Math.round((double) dev / (1.0 + drift));
            while (dev < upto && n < buf.length / 2) {
                short v = 0;
                if (dev == nextImp) {
                    v = IMPULSE;
                    impN += every;
                    nextImp = Math.round((double) impN * RATE * (1.0 + drift));
                }
                buf[n * 2] = buf[n * 2 + 1] = v;
                n++;
                dev++;
            }
            return n;
        }

        void skipTo(long w) {            // the device runs on, nothing is delivered
            dev = (long) Math.floor((double) w * (1.0 + drift));
            while (nextImp < dev) {
                impN += every;
                nextImp = Math.round((double) impN * RATE * (1.0 + drift));
            }
        }
    }

    /* What the mixer wrote: the frame index of every impulse, and the length. limit: it stays this far behind the clock
       (ScreenRecorder: 100 ms) so a stop can still cut the tail; -1 = no limit. */
    private static final class Sink {
        long out;
        long[] imp = new long[8192];
        int nimp;
        final short[] a = new short[POLL * 4 * 2], b = new short[POLL * 4 * 2], o = new short[POLL * 4 * 2];

        void take(RecMix.Fifo sys, RecMix.Fifo mic, float gain, long limit) {
            int n = Math.min(RecMix.ready(sys, mic), POLL * 4);
            if (limit >= 0 && n > limit - out) n = (int) Math.max(0, limit - out);
            if (n == 0) return;
            if (sys != null) sys.pop(a, n);
            if (mic != null) mic.pop(b, n);
            RecMix.mix(o, sys != null ? a : null, mic != null ? b : null, n, gain, sys != null && mic != null);
            for (int i = 0; i < n; i++)
                if (o[i * 2] > 10000 && nimp < imp.length) imp[nimp++] = out + i;
            out += n;
        }

        long worst() {                    // the worst distance of an impulse from its whole second
            long worst = 0;
            for (int k = 0; k < nimp; k++) {
                long near = (imp[k] + RATE / 2) / RATE * RATE;
                worst = Math.max(worst, Math.abs(imp[k] - near));
            }
            return worst;
        }
    }

    private static final long TOL = (long) RATE * (RecMix.DRIFT_MS + 1) / 1000;

    private static void runStream(double drift, int seconds, int gapFrom, int gapTo, int[] expectMoves) {
        RecMix.Fifo f = new RecMix.Fifo(1 << 18);
        RecMix.Clock c = new RecMix.Clock(RATE);
        Dev d = new Dev(drift, 1, 1);
        Sink sink = new Sink();
        short[] buf = new short[POLL * 4 * 2];
        long[] at = new long[1];
        for (long w = POLL; w <= (long) seconds * RATE; w += POLL) {
            boolean inGap = w > (long) gapFrom * RATE && w <= (long) gapTo * RATE;
            if (!inGap) {
                int n = d.packet(w, buf, at);
                if (n > 0) c.place(f, at[0], buf, 0, n, false);
            } else {
                d.skipTo(w);
            }
            c.idle(f, w - POLL);
            sink.take(f, null, 1.0f, w - RATE / 10);
        }
        c.finish(f, (long) seconds * RATE);
        while (f.count > 0) sink.take(f, null, 1.0f, -1);
        assertTrue("drift " + drift + ": worst " + sink.worst() + " frames", sink.worst() <= TOL);
        assertEquals("length", (long) seconds * RATE, sink.out);
        assertTrue("impulses " + sink.nimp, sink.nimp >= seconds - 10);
        if (drift > 0) assertTrue("fast clock drops", c.drops > 0 && c.dups == 0);
        if (drift < 0) assertTrue("slow clock dups", c.dups > 0 && c.drops == 0);
        if (drift == 0) assertTrue("exact clock moved samples", c.dups == 0 && c.drops == 0);
        expectMoves[0] = (int) (c.dups + c.drops);
    }

    @Test public void deviceClockDriftStaysWithinTheTolerance() {
        // 20 minutes at each of +0.1 %, -0.1 % and an exact clock, a 2 s hole in the middle (the PC's test runs 60 minutes of the
        // same code; the emulator would take too long, and the error does not grow with the length)
        int[] moves = new int[1];
        runStream(0.0, 1200, 600, 602, moves);
        assertEquals(0, moves[0]);
        runStream(0.001, 1200, 600, 602, moves);
        assertTrue(moves[0] > 1000);
        runStream(-0.001, 1200, 600, 602, moves);
        assertTrue(moves[0] > 1000);
    }

    @Test public void aHoleIsExactZerosAndTheNextPacketLandsOnItsStamp() {
        RecMix.Fifo f = new RecMix.Fifo(1 << 19);
        RecMix.Clock c = new RecMix.Clock(RATE);
        short[] buf = new short[POLL * 2];
        java.util.Arrays.fill(buf, (short) 0x1111);
        c.place(f, RATE, buf, 0, POLL, false);
        assertEquals(RATE + POLL, f.count);
        c.place(f, 4L * RATE, buf, 0, POLL, false);
        assertEquals(4 * RATE + POLL, f.count);
        short[] a = new short[2];
        for (int i = 0; i < RATE; i++) {
            f.pop(a, 1);
            assertTrue("sample " + i + " before the first packet is not silent", a[0] == 0 && a[1] == 0);
        }
        assertEquals(4L * RATE - POLL, c.padTotal);
        // a discontinuity with a small difference: exact, not the one-sample correction
        c = new RecMix.Clock(RATE);
        f.head = f.count = 0;
        c.place(f, 0, buf, 0, POLL, false);
        c.place(f, POLL + 100, buf, 0, POLL, true);
        assertEquals(POLL * 2 + 100, f.count);
        // the same difference without the flag: 100 frames = 2.3 ms < DRIFT_MS, left to the clock
        c = new RecMix.Clock(RATE);
        f.head = f.count = 0;
        c.place(f, 0, buf, 0, POLL, false);
        c.place(f, POLL + 100, buf, 0, POLL, false);
        assertEquals(POLL * 2, f.count);
    }

    @Test public void aPacketFromBeforeTheStartIsCut() {
        RecMix.Fifo f = new RecMix.Fifo(1 << 17);
        RecMix.Clock c = new RecMix.Clock(RATE);
        short[] buf = new short[RATE * 2];
        for (int i = 0; i < RATE; i++) buf[i * 2] = buf[i * 2 + 1] = (short) (i + 1);
        c.place(f, -1440, buf, 0, RATE, false);
        assertEquals(RATE - 1440, f.count);
        short[] a = new short[2];
        f.pop(a, 1);
        assertEquals(1441, a[0]);
        assertEquals(1440, c.cut);
    }

    @Test public void finishMakesTheStreamExactlyAsLongAsTheClock() {
        RecMix.Fifo f = new RecMix.Fifo(1 << 16);
        RecMix.Clock c = new RecMix.Clock(RATE);
        c.place(f, 0, new short[POLL * 2], 0, POLL, false);
        c.finish(f, RATE);                          // shorter: zeros to the end
        assertTrue(f.count == RATE && c.pos == RATE);
        c.finish(f, RATE - 100);                    // longer: cut
        assertTrue(f.count == RATE - 100 && c.pos == RATE - 100);
    }

    @Test public void theMixIsSoftLimitedAndASoundAloneIsUnchanged() {
        short[] a = {8000, 8000}, b = {4000, 4000}, o = new short[2];
        RecMix.mix(o, a, b, 1, 1.0f, true);
        assertTrue("quiet mix is the sum", o[0] == 12000 && o[1] == 12000);
        a = new short[]{32767, -32767};
        RecMix.mix(o, a, null, 1, 1.0f, false);
        assertTrue("system alone is unchanged", o[0] == 32767 && o[1] == -32767);
        a = new short[]{32767, -32767};
        b = new short[]{32767, -32767};
        RecMix.mix(o, a, b, 1, 1.0f, true);
        assertTrue("full + full is limited below full scale and symmetric", o[0] > 30000 && o[0] < 32767 && o[1] == -o[0]);
        short prev = -32767;
        for (int i = -24000; i <= 24000; i += 50) {
            short y = RecMix.s16(RecMix.soft(i / 8000.0f));
            assertTrue("the limiter is monotonic", y >= prev);
            prev = y;
        }
        float g = RecMix.gainOf(6);
        assertTrue("+6 dB doubles", g > 1.99f && g < 2.01f);
        g = RecMix.gainOf(-12);
        assertTrue("-12 dB", g > 0.25f && g < 0.26f);
        assertEquals(RecMix.gainOf(24), RecMix.gainOf(99), 0f);
        assertEquals(RecMix.gainOf(-12), RecMix.gainOf(-99), 0f);
        assertEquals(1.0f, RecMix.gainOf(0), 0f);
    }

    @Test public void monoAndStereoBytesBecomeStereoFrames() {
        short[] out = new short[8];
        byte[] mono = {(byte) 0xE8, 0x03, 0x30, (byte) 0xF8};            // 1000, -2000
        assertEquals(2, RecMix.convert(out, mono, 4, 1));
        assertTrue(out[0] == 1000 && out[1] == 1000 && out[2] == -2000 && out[3] == -2000);
        byte[] st = {10, 0, 20, 0, 30, 0, 40, 0};
        assertEquals(2, RecMix.convert(out, st, 8, 2));
        assertTrue(out[0] == 10 && out[1] == 20 && out[2] == 30 && out[3] == 40);
    }

    @Test public void twoStreamsMixedStayInStepAndInOrder() {
        // the system 0.1 % fast, the mic 0.1 % slow, impulses of both (system on odd seconds, mic on even)
        RecMix.Fifo fs = new RecMix.Fifo(1 << 18), fm = new RecMix.Fifo(1 << 18);
        RecMix.Clock cs = new RecMix.Clock(RATE), cm = new RecMix.Clock(RATE);
        Dev ds = new Dev(0.001, 1, 2), dm = new Dev(-0.001, 2, 2);
        Sink sink = new Sink();
        short[] buf = new short[POLL * 4 * 2];
        long[] at = new long[1];
        int seconds = 300;
        for (long w = POLL; w <= (long) seconds * RATE; w += POLL) {
            int n = ds.packet(w, buf, at);
            if (n > 0) cs.place(fs, at[0], buf, 0, n, false);
            n = dm.packet(w, buf, at);
            if (n > 0) cm.place(fm, at[0], buf, 0, n, false);
            cs.idle(fs, w - POLL);
            cm.idle(fm, w - POLL);
            sink.take(fs, fm, RecMix.gainOf(0), w - RATE / 10);
        }
        cs.finish(fs, (long) seconds * RATE);
        cm.finish(fm, (long) seconds * RATE);
        assertTrue("tracks of the same length", fs.count + sink.out >= (long) seconds * RATE && fm.count + sink.out >= (long) seconds * RATE);
        while (RecMix.ready(fs, fm) > 0) sink.take(fs, fm, RecMix.gainOf(0), -1);
        assertTrue("worst " + sink.worst(), sink.worst() <= TOL);
        assertEquals((long) seconds * RATE, sink.out);
        assertTrue("impulses " + sink.nimp, sink.nimp >= seconds - 3);
    }
}
