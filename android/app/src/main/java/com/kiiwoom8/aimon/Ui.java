package com.kiiwoom8.aimon;

import android.animation.TimeInterpolator;
import android.view.animation.PathInterpolator;

/** The phone's design scales (docs/DESIGN.md "Aimon UI 2": space, radius, type, motion). Views read these instead of literals.
 *  Sizes are dp / sp; multiply by the density (`px`). The colour tokens are `PetBubble.Theme`. */
final class Ui {
    private Ui() {}

    static final int SP_1 = 4, SP_2 = 8, SP_3 = 12, SP_4 = 16, SP_5 = 20, SP_6 = 24, SP_7 = 32, SP_8 = 40;
    static final int R_XS = 6, R_SM = 10, R_MD = 14, R_LG = 20, R_XL = 28, R_PILL = 999;
    static final int T_CAP = 12, T_SM = 13, T_BODY = 15, T_TITLE_S = 17, T_TITLE = 20, T_DISP_S = 24, T_DISP = 30;
    static final long FAST = 120, BASE = 200, SLOW = 320;   // ms
    /** ease out (.2,.8,.2,1) and ease in (.4,0,1,1) */
    static TimeInterpolator easeOut() { return new PathInterpolator(.2f, .8f, .2f, 1f); }
    static TimeInterpolator easeIn() { return new PathInterpolator(.4f, 0f, 1f, 1f); }

    /** the radius role of a literal corner (UI 2): hairlines and dots stay, 6-10 -> sm, 11-13 -> md, 14-20 -> lg, above -> xl */
    static float role(float r) { return r < 6 ? r : r <= 10 ? R_SM : r <= 13 ? R_MD : r <= 20 ? R_LG : R_XL; }

    static int px(float density, float v) { return Math.round(v * density); }
}
