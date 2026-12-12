#ifndef AIMON_THEME_H
#define AIMON_THEME_H

/* Aimon UI 2 on the PC: the one place for the look's numbers (colours, radii, space, type, motion, shadows) that the bubble,
   the notice cards and the panels (notes, clock, calendar, alarm ring, parcel) read. docs/DESIGN.md is the source of the
   values; web.html :root and PetBubble.Theme mirror the same token names.

   Step 2a (2026-12-13): the radius ladder (xs 6, sm 10, md 14, lg 20, xl 28), the type steps (12 13 15 17 20 24 30), the 36x22 switch,
   the 36 px button and the 120 / 200 ms motion are applied (docs/DESIGN.md); the base light / dark roles and the six accents are the "Quiet Teal" values (step 2b; the four bought themes still today's).

   Step 1 (2026-12-12): every value below is the value the code had before it moved here, so no pixel changed (before / after
   preview PNGs of bubble, notice, notes and clock are byte-identical). Step 2 changes the values in this file (and the
   few layouts that still count by hand), not the call sites.

   Lengths are 96-dpi pixels; a panel scales them with its own S() / k. Colours are ARGB. */

/* ---- colour: the tables the bubble builds its theme from (secretary.c build_theme -> secretary_palette -> every panel's `P`).
   Only secretary.c asks for the tables (AIMON_THEME_TABLES) so no other file carries unused copies. ---- */
#ifdef AIMON_THEME_TABLES
typedef struct {
    ARGB surface, surface2, press, ink, ink2, ink3, line, acc, acc_hover, acc_ink, acc_soft, bad, bad_soft;
    BYTE shadow;             // alpha of each of the shadow's ten rings
    BOOL hc;                 // Windows' High Contrast is on: the system colours, outlines instead of tints
} BubbleTheme;
// web.html's colours, and its prefers-color-scheme: dark block
// Aimon UI 2 "Quiet Teal" (docs/DESIGN.md Values, assets/ui/tokens.json). `press` has no role of its own: light takes `line`,
// dark `surface3`. `line` is the role's colour as an alpha of `ink`, so it also reads on a coloured note card.
static const BubbleTheme bubble_light = {
    0xffffffff, 0xffedf2f2, 0xffdee5e5, 0xff17282b, 0xff46595c, 0xff64777a, 0x2417282b,
    0xff16766f, 0xff13655f, 0xffffffff, 0x1f16766f, 0xffb54141, 0x1cb54141, 5, FALSE};
static const BubbleTheme bubble_dark = {
    0xff172326, 0xff1d2c2f, 0xff26383b, 0xffe8f1f1, 0xffb7c9cb, 0xff91a5a8, 0x17e8f1f1,
    0xff75c8be, 0xff88d0c7, 0xff102527, 0x2475c8be, 0xffee9696, 0x26ee9696, 13, FALSE};
// 말풍선 테마 (colours only; the web page's THEME_ACC and PetBubble.java THEMES hold the same palettes): night sky, cherry
// blossom, mint and mono replace the light / dark pair and the accent while one is chosen (g_cfg.secretary_theme 1-4)
static const BubbleTheme bubble_themes[BUBBLE_THEMES - 1] = {
    {0xff141a33, 0xff1c2444, 0xff262f57, 0xffe8ecff, 0xffaab3dd, 0xff7580ad, 0x1affffff,
     0xff9db4ff, 0xffb9c9ff, 0xff0d1230, 0x2b9db4ff, 0xffff9d7a, 0x26ff9d7a, 13, FALSE},
    {0xfffff5f8, 0xffffe8ef, 0xfffcd9e4, 0xff3d2230, 0xff7d5266, 0xffa98494, 0x1a7a3350,
     0xffd6457f, 0xffbf3a70, 0xffffffff, 0x1fd6457f, 0xffc2410c, 0x1cc2410c, 5, FALSE},
    {0xfff3fcf9, 0xffe1f6ef, 0xffcdeee3, 0xff0f2a26, 0xff436a62, 0xff7a9a93, 0x17103a33,
     0xff0f9d8a, 0xff0c8574, 0xffffffff, 0x1f0f9d8a, 0xffc2410c, 0x1cc2410c, 5, FALSE},
    {0xffffffff, 0xfff0f0f0, 0xffe0e0e0, 0xff111111, 0xff555555, 0xff8a8a8a, 0x1a000000,
     0xff3c3c3c, 0xff222222, 0xffffffff, 0x1f3c3c3c, 0xff4a4a4a, 0x1c4a4a4a, 5, FALSE}};
// The accent presets (web.html ACCENTS): teal (the default), blue, violet, pink, orange, green; light and dark.
static const ARGB accent_light[6] = {0xff16766f, 0xff285fae, 0xff6945a5, 0xffa33f70, 0xffa34e19, 0xff38733f};
static const ARGB accent_dark[6] = {0xff75c8be, 0xff8db8f5, 0xffb8a2ed, 0xffeaa2c4, 0xfff1b17d, 0xff9acb95};
// on an accent: the ink of a custom accent (build_theme), and how far the hover mixes toward white / black
#define AT_ACC_INK_DARK 0xff102527
#define AT_ACC_INK_LIGHT 0xffffffff
#define AT_ACC_HOVER_MIX 0.14
#define AT_ACC_SOFT_A_DARK 0x24
#define AT_ACC_SOFT_A_LIGHT 0x1f
#endif

/* ---- colour: status and fixed colours the panels use outside the palette ---- */
#define AT_OK_LIGHT 0xff367343u         // a calendar "done" dot (the `ok` role)
#define AT_OK_DARK 0xff8bcb98u
#define AT_WARN_LIGHT 0xff94601bu       // a calendar "pending" dot (the `warn` role)
#define AT_WARN_DARK 0xffe8bb78u
#define AT_WHITE 0xffffffffu
#define AT_BLACK 0xff000000u
#define AT_SHADOW_PANEL 0.05            // a panel card's drop shadow: black at this alpha, drawn in rings
#define AT_REC_DOT 0xffef4444           // the recording dot on the bubble

/* the notice card (notice.c): dark glass over any page, whatever the theme */
#define AT_NOTICE_ON 0xFF2BC4A9         // a switch that is on
#define AT_NOTICE_WARN 0xFFF5A524       // a warning dot
#define AT_NOTICE_OFF 0xFF8A8A96        // a switch that is off (the title colour of the state)
#define AT_NOTICE_OFF_LINE 0xFF9A9AA6   // the off switch's outline and knob
#define AT_NOTICE_CARD 0xF2202027
#define AT_NOTICE_RIM 0x2EFFFFFF
#define AT_NOTICE_INK 0xFFFFFFFF
#define AT_NOTICE_INK_SOFT 0xFFC9C9D3   // the hint's words
#define AT_NOTICE_CAP_FILL 0x26FFFFFF   // a keycap in the hint
#define AT_NOTICE_CAP_RIM 0x40FFFFFF
#define AT_NOTICE_CAP_FOOT 0x30000000

/* ---- radius: docs/DESIGN.md's ladder, and the role each place on the PC has (Aimon UI 2, step 2a) ---- */
#define AT_R_XS 6            // badges, a checkbox, a keycap
#define AT_R_SM 10           // fields, chips, buttons, hovers, toasts
#define AT_R_MD 14           // rows in a group, small cards
#define AT_R_LG 20           // cards, the bubble, the notice card, menus
#define AT_R_XL 28           // (the phone's sheet corners)
#define AT_R_BAR 2           // a thin accent bar, an icon's corner (not a role of the ladder)
#define AT_R_CHECK AT_R_XS
#define AT_R_CTRL_SM AT_R_SM // a small control's hover (menu item, colour swatch menu)
#define AT_R_CTRL AT_R_SM    // a control or row hover, a picker cell
#define AT_R_TOAST AT_R_SM   // the undo toast
#define AT_R_CARD AT_R_LG    // a panel's card, a menu's card, a note card
#define AT_R_BUBBLE AT_R_LG  // the bubble's card
#define AT_R_CHIP AT_R_SM    // a chip
#define AT_R_ICONBTN AT_R_SM // an icon button's hover, the picker's wide buttons
#define AT_R_FIELD AT_R_SM   // a field or a field-sized button (a calendar and notes search box, the clock's entry field, add and alarm buttons)
#define AT_R_NOTICE AT_R_LG  // the notice card
#define AT_R_NOTICE_CAP AT_R_XS // its keycap

/* switch (DESIGN.md: 36x22 pill, thumb 18, thumb inset 2) and button heights (36 on the PC) */
#define AT_SWITCH_W 36
#define AT_SWITCH_H 22
#define AT_SWITCH_THUMB 18
#define AT_BTN_H 36

/* ---- the bubble's geometry (secretary.c) ---- */
#define AT_BUBBLE_CARD_X 14        // the card's left edge: room for the shadow, and for the tail on her side
#define AT_BUBBLE_CARD_Y 10
#define AT_BUBBLE_TAIL_LEN 12      // how far the tail's tip stands out of the card
#define AT_BUBBLE_TAIL_HALF 10     // half the tail's base
#define AT_BUBBLE_ITEM_INSET 6     // rows and buttons stand this far in from the card's edge
#define AT_BUBBLE_LIST_Y 50
#define AT_BUBBLE_ROW_H 36
#define AT_BUBBLE_ROW_PITCH 38     // a row and the 2 px between rows
#define AT_BUBBLE_BTN_H AT_BTN_H
#define AT_BUBBLE_BTN_PITCH 40
#define AT_BUBBLE_EMPTY_H 60       // the note shown instead of rows while there are none
#define AT_BUBBLE_SHADOW_PAD 18    // below the card
#define AT_BUBBLE_QUICK_ROW_H 30
#define AT_NOTE_H 62               // the 일정 알림 card
#define AT_NOTE_H_FILE 100         // the received-file card
/* the private command menu (secretary.c CM_*) */
#define AT_MENU_ITEM_H 34
#define AT_MENU_SEP_H 9
#define AT_MENU_PAD 6
#define AT_MENU_SIDE 14
#define AT_MENU_TOP 8
#define AT_MENU_BOTTOM 18
/* the notice card (notice.c), the alarm ring window (aimon_alarm_ring.c) */
#define AT_NOTICE_SHADOW_PAD 14    // room around the card for its shadow
#define AT_RING_PAD 16

/* ---- space: the 4-pt scale step 2 lays the panels on (today's layouts count by hand, so these are not used yet) ---- */
#define AT_SP_1 4
#define AT_SP_2 8
#define AT_SP_3 12
#define AT_SP_4 16
#define AT_SP_5 20
#define AT_SP_6 24
#define AT_SP_7 32
#define AT_SP_8 40

/* ---- type: DESIGN.md's steps (px at 96 dpi; a panel multiplies by its text size and dpi) ---- */
#define AT_FS_CAP 12
#define AT_FS_SM 13
#define AT_FS_BODY 15
#define AT_FS_TITLE_S 17
#define AT_FS_TITLE 20
#define AT_FS_DISP_S 24
#define AT_FS_DISP 30
/* numerals: times read at a glance (bold); not part of the UI-text steps, so they keep today's sizes */
#define AT_FS_NUM_L 46 // the clock's stopwatch and timer digits
#define AT_FS_NUM 40   // the alarm ring's time
#define AT_FS_NUM_S 26 // a time in the clock's list rows

/* ---- motion (ms) ---- */
#define AT_MS_HOVER 120            // a highlight fades in over this (motion: fast 120, base 200, slow 320)
#define AT_MS_BUBBLE_OPEN 200      // the bubble pops out of its tail
#define AT_MS_BUBBLE_CLOSE 120     // and shrinks back into it
#define AT_MS_CARD_FADE 180        // the 일정 알림 card fades in
#define AT_MS_NOTICE_FADE_OUT 120  // the notice card's fade out
#define AT_MS_NOTICE_FRAME 15      // its frame step

#endif
