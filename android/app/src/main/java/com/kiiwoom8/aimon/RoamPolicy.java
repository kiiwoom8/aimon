package com.kiiwoom8.aimon;

import android.graphics.Rect;

/** the phone's roaming rules in pure form (TailmonService calls them): where she walks, and when she yields to the user */
final class RoamPolicy {
    static final int BOTTOM_KEEP_DP = 88;       // her walks stay above the bottom bars
    static final long YIELD_TAP_MS = 1500;      // taps pass through her this long after the user's last tap outside
    static final float YIELD_LOOK = 0.45f;      // her whole-body opacity while taps pass through (no number, no per-second repaint)
    static final float YIELD_WINDOW = 0.8f;     // window alpha while yielding (Android 12 drops touches under an overlay above 0.8)
    static final long YIELD_IN_MS = 120, YIELD_OUT_MS = 240;   // ease into / out of that look
    static final long ROAM_HOLD_MS = 30000;     // no new walk this long after the user's last tap outside

    private RoamPolicy() {}

    /** the work area without the bottom strip, unless what is left is under 2.5x her height */
    static Rect petArea(Rect work, int keepPx, int petPx) {
        if (work.height() - keepPx < Math.round(petPx * 2.5f)) return new Rect(work);
        return new Rect(work.left, work.top, work.right, work.bottom - keepPx);
    }

    static boolean yielding(long now, long last) { return last != 0 && now - last < YIELD_TAP_MS; }

    static boolean touchBusy(long now, long last) { return last != 0 && now - last < ROAM_HOLD_MS; }

    static boolean roamNow(boolean roaming, boolean busy) { return roaming && !busy; }

    /** a touch outside her window counts unless she is absent, hidden for the keyboard, in use by a bubble or note, or pressed */
    static boolean countsAsUserTouch(boolean present, boolean typing, boolean bubbleOpen, boolean noteShown,
                                     boolean destroyed, boolean pressed) {
        return present && !typing && !bubbleOpen && !noteShown && !destroyed && !pressed;
    }

    /** the view's own alpha on top of the window's 0.8 while yielding, so the whole body reads YIELD_LOOK */
    static float yieldViewAlpha() { return YIELD_LOOK / YIELD_WINDOW; }

    /** {NOT_TOUCHABLE 0/1, alpha}: hidden for the keyboard {1, 0}; yielding {1, 0.8} (Android 12+ drops touches under
     *  an overlay above 0.8); else {0, 1} */
    static float[] window(boolean gone, boolean yielding) {
        if (gone) return new float[] {1f, 0f};
        if (yielding) return new float[] {1f, YIELD_WINDOW};
        return new float[] {0f, 1f};
    }
}
