package com.kiiwoom8.aimon;

import android.graphics.Rect;

/** the phone's roaming rules in pure form (TailmonService calls them): where she walks, and when she holds still for the user */
final class RoamPolicy {
    static final int BOTTOM_KEEP_DP = 88;       // her walks stay above the bottom bars
    static final long ROAM_HOLD_MS = 30000;     // no new walk this long after the user's last tap outside

    private RoamPolicy() {}

    /** the work area without the bottom strip, unless what is left is under 2.5x her height */
    static Rect petArea(Rect work, int keepPx, int petPx) {
        if (work.height() - keepPx < Math.round(petPx * 2.5f)) return new Rect(work);
        return new Rect(work.left, work.top, work.right, work.bottom - keepPx);
    }

    static boolean touchBusy(long now, long last) { return last != 0 && now - last < ROAM_HOLD_MS; }

    static boolean roamNow(boolean roaming, boolean busy) { return roaming && !busy; }

    /** a touch outside her window counts unless she is absent, hidden for the keyboard, in use by a bubble or note, or pressed */
    static boolean countsAsUserTouch(boolean present, boolean typing, boolean bubbleOpen, boolean noteShown,
                                     boolean destroyed, boolean pressed) {
        return present && !typing && !bubbleOpen && !noteShown && !destroyed && !pressed;
    }

    /** {NOT_TOUCHABLE 0/1, alpha}: hidden for the keyboard {1, 0}; else {0, 1}: she is never see-through or untouchable
     *  after the user's taps (Kim 2026-12-13: the fade delayed using her on the phone) */
    static float[] window(boolean gone) {
        return gone ? new float[] {1f, 0f} : new float[] {0f, 1f};
    }
}
