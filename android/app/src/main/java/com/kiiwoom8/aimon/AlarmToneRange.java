package com.kiiwoom8.aimon;

/**
 * The rules of an alarm sound's part (start, end in ms of the file), with no Android in it so a test table can pin them.
 * Every result satisfies 0 <= s < e <= duration and min(MIN, duration) <= e - s <= MAX: the server refuses s < 0, e <= s and
 * e - s > 180000 (Alarms.TonePart.parse), so no path here may produce those. Callers pass duration > 0 (a file with no length
 * is refused before the editor opens). Handles snap to STEP, and the last step clamps to the duration exactly.
 */
final class AlarmToneRange {
    static final long MIN = 100, MAX = 180000, STEP = 100;

    private AlarmToneRange() { }

    /** the part the editor opens with: the alarm's saved part when it is of this very file (clamped to its length), else the first MAX ms */
    static long[] initial(long duration, long savedS, long savedE, boolean sameFile) {
        if (duration <= 0) return new long[]{0, 0};
        long min = Math.min(MIN, duration);
        if (!sameFile || savedS < 0 || savedE <= savedS) return new long[]{0, Math.min(duration, MAX)};
        long s = Math.min(savedS, duration - min);
        long e = Math.max(s + min, Math.min(savedE, duration));
        if (e - s > MAX) e = s + MAX;
        return new long[]{s, e};
    }

    /** the start handle dragged to `to`: the end is pushed when the part would be shorter than MIN, and follows when it would pass MAX */
    static long[] moveStart(long duration, long s, long e, long to) {
        if (duration <= 0) return new long[]{0, 0};
        long min = Math.min(MIN, duration);
        long ns = Math.max(0, Math.min(snap(to, duration), duration - min));
        long ne = Math.max(e, ns + min);
        if (ne > duration) ne = duration;
        if (ne - ns > MAX) ne = ns + MAX;
        return new long[]{ns, ne};
    }

    /** the end handle dragged to `to`: the start is pushed when the part would be shorter than MIN, and follows when it would pass MAX */
    static long[] moveEnd(long duration, long s, long e, long to) {
        if (duration <= 0) return new long[]{0, 0};
        long min = Math.min(MIN, duration);
        long ne = Math.max(min, Math.min(snap(to, duration), duration));
        long ns = Math.min(s, ne - min);
        if (ns < 0) ns = 0;
        if (ne - ns > MAX) ns = ne - MAX;
        return new long[]{ns, ne};
    }

    /** one STEP earlier (dir < 0) or later (dir > 0) for the start */
    static long[] nudgeStart(long duration, long s, long e, int dir) {
        return moveStart(duration, s, e, s + (dir < 0 ? -STEP : STEP));
    }

    /** one STEP earlier (dir < 0) or later (dir > 0) for the end */
    static long[] nudgeEnd(long duration, long s, long e, int dir) {
        return moveEnd(duration, s, e, e + (dir < 0 ? -STEP : STEP));
    }

    static boolean valid(long duration, long s, long e) {
        return duration > 0 && s >= 0 && e > s && e <= duration && e - s <= MAX && e - s >= Math.min(MIN, duration);
    }

    private static long snap(long ms, long duration) {
        long v = Math.round(ms / (double) STEP) * STEP;
        return Math.max(0, Math.min(v, duration));
    }
}
