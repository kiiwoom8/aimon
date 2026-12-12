package com.kiiwoom8.aimon;

/* The sound path of a screen recording, without a single Android call: the Java twin of the PC's recmix.h (same
   algorithm, same numbers; RecMixTest proves it on synthetic streams, as tools/recorder_test.c does for the PC).

   One clock. The recording's clock is System.nanoTime at its start (t0). Every sound stream (the device's own sound,
   the microphone) is a run of packets stamped with the time of their first sample; Clock puts each packet at
   (stamp - t0) * rate on one timeline of 44.1 kHz frames, so the sample count IS the time:
     - a gap (nothing played, a stall, a late start) is filled with exact zeros;
     - a small difference between the stamp and the count (the device's clock runs a little fast or slow against
       the monotonic clock) is corrected one sample at a time once it passes DRIFT_MS: a sample is dropped or
       repeated, so nothing clicks;
     - a packet from before the start is cut.
   The mixer takes equal runs from the system and microphone FIFOs, adds the microphone with its gain and soft-limits
   the sum (no hard clipping): 16-bit stereo in, 16-bit stereo out. */
final class RecMix {
    private RecMix() { }

    static final int DRIFT_MS = 5;       // a stream may be this far from the clock before one sample is moved
    static final int GAP_MS = 20;        // further than this the packet's place is exact: zeros fill, or the head is cut
    static final int MAX_PAD_S = 60;     // the longest silence put in at once
    static final int GAIN_MIN = -12, GAIN_MAX = 24;

    /* ------------------------------------------------------------ FIFO of stereo frames (interleaved 16-bit) */

    static final class Fifo {
        final short[] buf;
        final int cap;
        int head, count;                 // frames; head = the next to read

        Fifo(int capFrames) {
            cap = capFrames;
            buf = new short[capFrames * 2];
        }

        /** appends n frames from src at srcOff (a frame index * 2; src null = zeros); returns how many fit */
        int push(short[] src, int srcOff, int n) {
            int room = cap - count;
            if (n > room) n = room;
            for (int i = 0; i < n; i++) {
                int at = (head + count + i) % cap;
                buf[at * 2] = src != null ? src[srcOff + i * 2] : 0;
                buf[at * 2 + 1] = src != null ? src[srcOff + i * 2 + 1] : 0;
            }
            count += n;
            return n;
        }

        /** removes n frames from the front into dst (null = just drop them); returns how many there were */
        int pop(short[] dst, int n) {
            if (n > count) n = count;
            for (int i = 0; i < n; i++) {
                int at = (head + i) % cap;
                if (dst != null) {
                    dst[i * 2] = buf[at * 2];
                    dst[i * 2 + 1] = buf[at * 2 + 1];
                }
            }
            head = (head + n) % cap;
            count -= n;
            return n;
        }

        /** cuts n frames off the end (the stop: the sound ends where the video does) */
        void cutTail(int n) { count -= Math.min(n, count); }

        void last(short[] out2) {
            if (count > 0) {
                int at = (head + count - 1) % cap;
                out2[0] = buf[at * 2];
                out2[1] = buf[at * 2 + 1];
            } else {
                out2[0] = out2[1] = 0;
            }
        }
    }

    /* ------------------------------------------------------------ samples */

    /** little-endian 16-bit PCM bytes -> stereo frames in dst; mono goes to both sides. Returns the frames. */
    static int convert(short[] dst, byte[] pcm, int bytes, int channels) {
        int block = channels * 2, frames = bytes / block;
        for (int i = 0; i < frames; i++) {
            for (int c = 0; c < 2; c++) {
                int ch = c < channels ? c : 0;
                int o = i * block + ch * 2;
                dst[i * 2 + c] = (short) ((pcm[o] & 0xFF) | (pcm[o + 1] << 8));
            }
        }
        return frames;
    }

    static float gainOf(int db) {
        if (db < GAIN_MIN) db = GAIN_MIN;
        if (db > GAIN_MAX) db = GAIN_MAX;
        return (float) Math.pow(10.0, db / 20.0);
    }

    /** A soft knee: below 0.8 of full scale the sound is untouched, above it bends towards 1.0 and never reaches it. */
    static float soft(float x) {
        final float knee = 0.8f;
        float a = x < 0 ? -x : x;
        if (a <= knee) return x;
        a = (a - knee) / (1.0f - knee);
        float y = knee + (1.0f - knee) * (a / (1.0f + a));
        return x < 0 ? -y : y;
    }

    /** x in full-scale units (1.0 = 32767) */
    static short s16(float x) {
        if (x > 1.0f) x = 1.0f;
        if (x < -1.0f) x = -1.0f;
        return (short) Math.rint(x * 32767.0f);
    }

    /** n frames of system + mic*gain -> out; soft: through soft() (a mix), otherwise only a clamp, so a sound alone is unchanged */
    static void mix(short[] out, short[] sys, short[] mic, int n, float micGain, boolean soft) {
        for (int i = 0; i < n * 2; i++) {
            float x = (sys != null ? sys[i] : 0) / 32767.0f + (mic != null ? mic[i] * micGain / 32767.0f : 0.0f);
            out[i] = s16(soft ? soft(x) : x);
        }
    }

    /** frames of both FIFOs the mixer may take now (the shorter one; a stream that is off, null, is skipped) */
    static int ready(Fifo sys, Fifo mic) {
        if (sys != null && mic != null) return Math.min(sys.count, mic.count);
        if (sys != null) return sys.count;
        return mic != null ? mic.count : 0;
    }

    /* ------------------------------------------------------------ the clock of one stream */

    static final class Clock {
        final int rate;
        long pos;                        // frames this stream has put on the timeline
        boolean started;                 // a packet has come
        long padTotal, dups, drops, cut; // what the clock did (the test and the log read them)

        Clock(int rate) { this.rate = rate; }

        /* A packet of `count` frames the device stamped to begin at `at` (frames since t0) goes onto fifo: zeros first
           when it begins later than the count, its head cut when it begins earlier, one sample repeated or dropped
           for a small difference. `discont`: the device marks a gap, so the place is exact whatever its size.
           Returns the frames pushed from src (fewer than count when cut). */
        int place(Fifo f, long at, short[] src, int srcOff, int count, boolean discont) {
            long d = at - pos;
            long gap = (long) rate * GAP_MS / 1000, tol = (long) rate * DRIFT_MS / 1000;
            long cap = (long) rate * MAX_PAD_S;
            int skip = 0;
            boolean drop = false, dup = false;
            if (!started || discont || d > gap || d < -gap) {
                if (d > 0) {
                    long pad = Math.min(d, cap);
                    pos += f.push(null, 0, (int) pad);
                    padTotal += pad;
                } else if (d < 0) {
                    skip = (int) Math.min(-d, count);
                    cut += skip;
                }
            } else if (d > tol) {
                dup = true;
            } else if (d < -tol) {
                drop = true;
            }
            started = true;
            if (dup) {
                short[] last = new short[2];
                f.last(last);
                pos += f.push(last, 0, 1);
                dups++;
            }
            if (drop && count > 0) {
                skip = 1;
                drops++;
            }
            int pushed = f.push(src, srcOff + skip * 2, count - skip);
            pos += pushed;
            return pushed;
        }

        /** Nothing came: keep the stream as long as the clock (minus a margin the packets are never later than). now = frames since t0. */
        void idle(Fifo f, long now) {
            long margin = rate / 10, behind = now - pos, cap = (long) rate * MAX_PAD_S;
            if (behind > rate / 5 && behind < cap) {
                long pad = behind - margin;
                pos += f.push(null, 0, (int) pad);
                padTotal += pad;
            }
        }

        /** The end: the stream is exactly `end` frames long (zeros added, or the surplus cut off the tail). */
        void finish(Fifo f, long end) {
            if (pos < end) {
                pos += f.push(null, 0, (int) (end - pos));
            } else if (pos > end) {
                int cutFrames = (int) Math.min(pos - end, f.count);
                f.cutTail(cutFrames);
                pos -= cutFrames;
            }
        }
    }
}
