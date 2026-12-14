package com.kiiwoom8.aimon;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.graphics.drawable.RippleDrawable;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewConfiguration;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.OvershootInterpolator;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/* The bubble beside her when she is tapped: the PC bubble (secretary.c draw_bubble, open_bubble) on the phone, with
   the PC's 96-dpi pixels as dp. Kim 2026-12-03: "modernize chat bubble and it's behavior". The web page's look
   (server/web.html :root): a neutral card with one accent (teal by default), light or dark as the phone is set, a soft
   shadow and a curved tail that is part of the card's outline; the 바로가기 title; one row per shortcut with its icon
   (the site's favicon, fetched in the background by FavIcons; the web editor's letter avatar until it is there) and the
   slot's number in a keycap; then the quick settings (자유 이동 and 놀이 as switch chips, her 크기 as five steps); the
   action buttons two to a row (an odd last one spans the row, labels centred; 아이몬 종료 in the warning colour;
   바로가기 편집 the accent button while the list is empty; a dot that breathes beside 녹화 중지). Touch: a ripple, the
   item sinks a little while pressed, a haptic tick on the tap. It pops out of the tail with a little overshoot (200 ms)
   and shrinks back into it (130 ms), the PC's curves. Items in the PC's order: 바로가기 편집, 화면 녹화 / 녹화 중지
   (while the 화면 녹화 module is on), 밥 주기, 아이몬 메뉴, 아이몬 종료 (집중 and 아이몬 계정 left 2026-12-04); 말풍선 구성 (the
   account's `bubble`, kinds / layoutOrder) reorders and hides them and the quick settings, all but the last two. The PC's 이 페이지 추가 is Share -> 아이몬 on
   the phone (ShareActivity); 다음 화면 needs a second monitor; the PC footer (Tab / Enter / Esc keycaps) is
   keyboard-only. PC로 보내기 left 2026-12-03 (Kim: "remove pc로 보내기 and 모바일로 보내기 from bubble chat").
   Kim 2026-12-04 ("implement all"), the PC's extras: rows listed pinned first (the `slots`
   document's meta, shared with every PC), then in the web editor's slot order; a search field above eight shortcuts; a long press on a row for 편집 / 고정 /
   삭제 with 실행 취소 for eight seconds; the quick settings row; soft open / close / tap sounds (setting `sound`, off
   by default); the accent colour (`accent`) and the text size 100 / 115 / 130 % (`tsize`), all three of the account's
   `pet` document; no animation while Android's animation scale is off. Dropping a link on her and the card menus are
   PC-only (a phone has no pointer; the notification and the widget's menus are Android's). Rule (owner, 2026-11-30):
   every PC pet option has its phone counterpart, same label and look, in the same change.
   Two more things in the bubble's style (Kim 2026-12-04, the 날씨 기분 module and the 배고픔 line; secretary.c draw_note,
   draw_bubble): the weather line at the right of the 바로가기 header (the module's 말풍선에 날씨 표시; the search field
   takes that room on a long list), and a small card beside her (a line in the accent colour, the
   title, 닫기), which a tap dismisses; both follow the accent, the text size and the animation scale. */
final class PetBubble {
    static final int EDIT = 1, ROAM = 2, WEB = 3, RECORD = 4, EXIT = 6, FEED = 7, PARCEL = 8, NOTE = 10, ALARM = 12;   // ROAM: the widget's menu; here it is a chip
    static final int PAGE = 13;      // 이 페이지 추가 (2026-12-11, AddPageActivity): the copied address goes into the shortcuts; the PC's secretary.c BUBBLE_ADD_PAGE
    static final int DISMISS = 11;   // 소환 해제 (2026-12-08; secretary.c BUBBLE_DISMISS): TailmonService.dismissHere

    interface Host {
        boolean roaming();
        boolean playing();              // the account's `pet` play
        int size();                     // her size on this phone, 1-5 (as shown: at most sizeMax)
        int sizeMax();                  // the largest step this phone's screen takes (TailmonService.sizeMax)
        boolean recordOn();             // the 화면 녹화 module is on for this account
        boolean noteOn();               // the 메모 module is on (off: no 메모 button; the notes stay as they are)
        boolean shortcutsOn();          // the 바로가기 module is on (off: no shortcut rows, no 바로가기 편집; the slots stay as they are)
        boolean alarmOn();              // the 알람 module is on (Alarms.java)
        boolean recording();            // a recording runs now (ScreenRecorder)
        int setting(String key);        // the account's `pet` document: sound (0 / 1), accent (0-5), tsize (0-2)
        void action(int kind);
        void togglePlay();              // 놀이 chip
        void setSize(int step);         // 크기: she grows or shrinks, the bubble closes
        void open(int slot, String link, Uri url);   // the row's shortcut (`link` its id, "" for a slot): the owning app, else its own tab
        void used(int slot, String link);   // a row opened: its use count goes up (the link, else the `slots` document's meta)
        void pin(int slot, String link, boolean on);
        void remove(int slot, String link);
        void restore(int slot, String raw, boolean pin, int uses);   // 실행 취소
        /** a row dragged to a new place: the shortcut in `slot` (text `raw`) goes just before the one in `target` (after it
         *  with `after`), on every device (ShortcutsActivity.move; the PC's secretary.c move_slot) */
        void move(int slot, String raw, int target, String targetRaw, boolean after);
        void edit(int slot);            // 편집: the web editor at that shortcut
        void shown(boolean open);       // the bubble opened / closed: she holds still while it is open
        String weatherLine();           // 날씨 기분: "서울 · 맑음 12°" for the header, "" = none
        String layout();                // 말풍선 구성: the account's `bubble` (the pet document), "" = the default (layoutOrder)
        /** a button dragged to another place: `moved` is the layout with button `id` just before `ref` (after it with `after`),
         *  shown at once; the server's bubbleMove makes it the account's (the PC's secretary.c bmove_drop, aimon_bubble_move) */
        void moveButton(String moved, String id, String ref, boolean after);
    }

    // secretary.c's geometry, in dp
    private static final int CARD_X = 14, CARD_Y = 10, CARD_R = Ui.R_LG, TAIL_LEN = 12, TAIL_HALF = 10;
    private int W = 260, CARD_W = 232, ITEM_W = 220;   // widen with the text size (setTextSize), so no fixed label truncates
    private static final int ITEM_X = 20, ROW_H = 44, ROW_GAP = 2, BTN_H = 44, BTN_GAP = 4, EMPTY_H = 60;
    /** How long a card stays (Kim 2026-12-04: "when achievement alert or other alert appears, it never closes until i click 닫기. set time
     *  limit so after that close automatically"): a card without a button NOTE_MS, a card with an action button (a
     *  received file with 열기) NOTE_ACTION_MS. A touch of the card starts the time again; when it
     *  runs out the card closes as a tap on it does (hideNote), so the owners in TailmonService see it gone. The PC's
     *  SECRETARY_NOTE_MS / SECRETARY_NOTE_ACTION_MS (common.h) are the same two numbers. */
    static final long NOTE_MS = 8000, NOTE_ACTION_MS = 20000;
    private static final long NOTE_BEAT_MS = 100;
    private static final int SHADOW_PAD = 18, CARD_BOTTOM_PAD = 14, OPEN_MS = 200, CLOSE_MS = 130;
    private static final int LIST_FULL = 7;   // more shortcuts than this: the search field (and no weather), whatever room the card has
    private int rowsShown = LIST_FULL;   // the list rows shown before it scrolls; show() lowers it when the card is taller than the screen
    private static final int QUICK_ROW_H = 36, QUICK_LABEL_W = 40, UNDO_MS = 8000;
    private static final int TONE_OPEN = 0, TONE_CLOSE = 1, TONE_TAP = 2;

    /* web.html's colours and its dark block (secretary.c bubble_light / bubble_dark, build_theme); NoteSheet uses them too */
    static final class Theme {
        /** the base look (docs/DESIGN.md "Values", assets/ui/tokens.json): every role given */
        Theme(int bg, int surface, int surface2, int surface3, int ink, int ink2, int ink3, int line, int lineStrong, int acc, int accInk,
              int accSoft, int ok, int warn, int bad, int gold, int ripple, int shadow) {
            this.bg = bg; this.surface = surface; this.surface2 = surface2; this.surface3 = surface3;
            this.ink = ink; this.ink2 = ink2; this.ink3 = ink3; this.line = line; this.lineStrong = lineStrong;
            this.acc = acc; this.accInk = accInk; this.accSoft = accSoft; this.ok = ok; this.warn = warn; this.bad = bad; this.gold = gold;
            this.ripple = ripple; this.shadow = shadow;
        }
        final int surface, surface2, ink, ink2, ink3, line, acc, accInk, accSoft, bad, ripple, shadow;
        /* UI 2 tokens (docs/DESIGN.md) */
        final int bg, surface3, lineStrong, ok, warn, gold;
    }

    /* the accent presets (web.html ACCENTS, secretary.c accent_light / accent_dark): teal, blue, violet, pink, orange, green */
    private static final int[] ACCENT_LIGHT = {0xff16766f, 0xff285fae, 0xff6945a5, 0xffa33f70, 0xffa34e19, 0xff38733f};
    private static final int[] ACCENT_DARK = {0xff75c8be, 0xff8db8f5, 0xffb8a2ed, 0xffeaa2c4, 0xfff1b17d, 0xff9acb95};

    /* 말풍선 테마 (Aware.THEME_IDS 1-4: night sky, cherry blossom, mint, mono; secretary.c bubble_themes, web.html THEME_ACC): a
       palette replaces the light / dark pair and the accent. Colours only. */
    private static final Theme[] THEMES = {
        new Theme(0xff0e141b, 0xff151f29, 0xff1c2935, 0xff253440, 0xffe7eff5, 0xffb5c6d2, 0xff8fa5b6, 0xff293744, 0xff435666, 0xff9db4ff, 0xff15203b, 0xff28344e, 0xff8bcb98, 0xffe8bb78, 0xffee9696, 0xffd9b86c, 0x409db4ff, 0x99000000),
        new Theme(0xfffaf6f3, 0xfffffcfa, 0xfff3ebe6, 0xffffffff, 0xff322923, 0xff66534a, 0xff806a60, 0xffe8ddd7, 0xffcbb8ad, 0xffd6457f, 0xff12060c, 0xfff9e5ed, 0xff367343, 0xff94601b, 0xffb54141, 0xff8c691f, 0x33d6457f, 0x38101216),
        new Theme(0xffeef7f3, 0xfff9fdfb, 0xffe3f1ea, 0xffffffff, 0xff182d26, 0xff405b50, 0xff607a6d, 0xffd4e5dc, 0xffabc8b9, 0xff0f9d8a, 0xff102520, 0xffd7f2e9, 0xff367343, 0xff94601b, 0xffb54141, 0xff8c691f, 0x330f9d8a, 0x38101216),
        new Theme(0xfff5f5f5, 0xffffffff, 0xffeeeeee, 0xffffffff, 0xff242424, 0xff505050, 0xff6d6d6d, 0xffe0e0e0, 0xffbfbfbf, 0xff3c3c3c, 0xffffffff, 0xffe8e8e8, 0xff367343, 0xff94601b, 0xffb54141, 0xff8c691f, 0x333c3c3c, 0x38101216)};

    private static Theme theme(boolean night, int accent, int bought) {
        if (bought > 0 && bought <= THEMES.length) return THEMES[bought - 1];
        return theme(night, accent);
    }

    /** the bubble's colours as the account has them now (the accent, 말풍선 테마, light or dark), for NoteSheet */
    static Theme themeOf(Context c) {
        org.json.JSONObject p = Account.pet(c);
        boolean night = (c.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                == Configuration.UI_MODE_NIGHT_YES;
        return theme(night, p.optInt("accent", 0), Aware.themeIndex(p.optString("theme", "default")));
    }

    /** the account's text size (`tsize` 0-2) as a factor: 1, 1.15, 1.3 */
    static float textScaleOf(Context c) {
        return 1f + 0.15f * Math.max(0, Math.min(2, Account.pet(c).optInt("tsize", 0)));
    }

    /** the base look, light or dark, with the account's accent (Quiet Teal values of docs/DESIGN.md; acc-soft = the accent 12 % light / 14 % dark in surface) */
    private static Theme theme(boolean night, int accent) {
        accent = Math.max(0, Math.min(5, accent));
        int ac = night ? ACCENT_DARK[accent] : ACCENT_LIGHT[accent], rgb = ac & 0xffffff;
        if (night) return new Theme(0xff10191b, 0xff172326, 0xff1d2c2f, 0xff26383b, 0xffe8f1f1, 0xffb7c9cb, 0xff91a5a8, 0xff2b3b3e, 0xff455a5e,
                ac, 0xff102527, accent == 0 ? 0xff203d3b : mix(ac, 0xff172326, 14), 0xff8bcb98, 0xffe8bb78, 0xffee9696, 0xffd9b86c, 0x40000000 | rgb, 0x99000000);
        return new Theme(0xfff5f7f7, 0xffffffff, 0xffedf2f2, 0xffffffff, 0xff17282b, 0xff46595c, 0xff64777a, 0xffdee5e5, 0xffbccaca,
                ac, 0xffffffff, accent == 0 ? 0xffe0f1ef : mix(ac, 0xffffffff, 12), 0xff367343, 0xff94601b, 0xffb54141, 0xff8c691f, 0x33000000 | rgb, 0x38101216);
    }

    /** `pct` percent of `fg` over `bg`, opaque */
    private static int mix(int fg, int bg, int pct) {
        int r = ((fg >> 16 & 0xff) * pct + (bg >> 16 & 0xff) * (100 - pct)) / 100;
        int g = ((fg >> 8 & 0xff) * pct + (bg >> 8 & 0xff) * (100 - pct)) / 100;
        int b = ((fg & 0xff) * pct + (bg & 0xff) * (100 - pct)) / 100;
        return 0xff000000 | r << 16 | g << 8 | b;
    }

    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static short[][] tones;

    private final Context context;
    private final WindowManager wm;
    private final Host host;
    private final float d;
    private Theme t = theme(false, 0);
    private float ts = 1f;               // the text size: 1, 1.15 or 1.3
    private boolean still;               // Android's animation scale is off: nothing animates
    private Card card;
    private WindowManager.LayoutParams lp;
    private Card note;                    // the small card beside her (its own window; the bubble's is `card`)
    private WindowManager.LayoutParams noteLp;
    private TextView noteWhen, noteTitle, noteBtn;
    private int noteKind;   // 0 the schedule card, 3 a received file (Parcels)
    private boolean noteAttached, noteLeft;
    private long noteLife, noteRest, noteLast;   // ms: how long this card stays, what is left, the last beat (uptime)
    private boolean open, attached, left;
    private long closedAt;
    private ValueAnimator anim;
    private ObjectAnimator pulse;

    // the list: what is typed, the row whose menu is open, the last deletion (for 실행 취소)
    private LinearLayout rows;
    private EditText search;
    private String filter = "";
    private int total;                   // shortcuts there are (the filter hides some rows)
    private int menuSlot;                // the slot whose inline menu is open, 0 none
    // Reordering by drag (Kim 2026-12-08: "let me change 바로가기 menus sequence with drag on aimon bubble chat directly"): a
    // long press lifts the row; moving on carries it (the others slide aside, a long list scrolls at its edges) and where it
    // is let go it stays, on every device; let go without moving, the row's 편집 / 고정 / 삭제 open as before. Pinned rows move
    // among the pinned ones, the others among the others; not while the search narrows the list or 실행 취소 shows.
    private final List<View> rowViews = new ArrayList<>();
    private final List<ShortcutsActivity.Slot> rowSlots = new ArrayList<>();
    private ScrollView listScroll;       // a long list's scroller, null for a short one
    private int carry = -1, carryTo, carryLo, carryHi;   // the lifted row (-1 none), where it would land, its group
    private boolean carrying;            // it moved past the touch slop: it follows the finger
    private float carryDownY, carryLastY;   // the finger's raw y at the press and now
    private int carryScroll0;            // the list's scroll when it was lifted
    // Moving a button by drag (Kim 2026-12-08: "let users can change button position using drag, just like shortcuts except
    // quit aimon and aimon menu"; the PC's secretary.c bmove_*): a long press lifts a button of 말풍선 구성, moving on carries
    // it over the others (they slide aside) and where it is let go it stays, on every device. 아이몬 메뉴 and 아이몬 종료,
    // always the last two, never move.
    private LinearLayout tail;            // landscape fallback: the quick settings and buttons inside a scroll (scrollTail)
    private ScrollView tailScroll;
    private boolean scrollTail;
    private ViewGroup body() { return tail != null ? tail : card; }
    private LinearLayout btnBox;         // the buttons, two to a row (renderButtons)
    private final List<View> btnViews = new ArrayList<>();
    private int[] btnKinds = new int[0];
    private int bCarry = -1, bCarryTo;   // the lifted button (-1 none) and the place it would land on
    private boolean bCarrying;           // it moved past the touch slop: it follows the finger
    private float bDownX, bDownY;        // the finger's raw position at the press
    private final Runnable carryEdge = new Runnable() {   // near the list's edges a carried row scrolls it
        @Override public void run() {
            if (carry < 0 || !carrying || listScroll == null) return;
            int[] at = new int[2];
            listScroll.getLocationOnScreen(at);
            float y = carryLastY - at[1], edge = px(32), h = listScroll.getHeight();
            int step = y < edge ? -Math.round(Math.min(1f, (edge - y) / edge) * px(8)) - 1
                    : y > h - edge ? Math.round(Math.min(1f, (y - (h - edge)) / edge) * px(8)) + 1 : 0;
            if (step != 0) {
                int before = listScroll.getScrollY();
                listScroll.scrollBy(0, step);
                if (listScroll.getScrollY() != before) carryTrack();
            }
            listScroll.postOnAnimation(this);
        }
    };
    private ShortcutsActivity.Slot undone;
    private int undonePos;
    private Runnable undoExpiry;

    PetBubble(Context context, WindowManager wm, Host host) {
        this.context = context;
        this.wm = wm;
        this.host = host;
        d = context.getResources().getDisplayMetrics().density;
    }

    boolean isOpen() { return open; }

    /** the search field has the keyboard: TailmonService must not take that for typing in another app (she would hide) */
    boolean searching() { return open && search != null && search.hasFocus(); }

    /** the tap that closed it (a touch outside, on her) must not open it again */
    boolean justClosed() { return SystemClock.uptimeMillis() - closedAt < 400; }

    private int px(float dp) { return Math.round(dp * d); }

    /** pet: her window on the screen; work: the screen without system bars */
    void show(Rect pet, Rect work) {
        hideNote();   // the card and the menu never show together
        remove();
        boolean night = (context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                == Configuration.UI_MODE_NIGHT_YES;
        t = theme(night, host.setting("accent"), host.setting("theme"));
        ts = 1f + 0.15f * Math.max(0, Math.min(2, host.setting("tsize")));
        CARD_W = Math.round(232 * ts);
        ITEM_W = CARD_W - 12;
        W = CARD_X + CARD_W + CARD_X;
        still = Settings.Global.getFloat(context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f;
        filter = "";
        menuSlot = 0;
        undone = null;
        int width = px(W);
        // the tail's tip 3 dp inside her edge, on the side with room (the PC's rule)
        int reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
        left = pet.left - reach >= work.left - px(CARD_X) || pet.centerX() > work.centerX();
        int height;
        rowsShown = LIST_FULL;
        scrollTail = false;
        while (true) {   // a card taller than the work area (landscape, split screen, big text) shows fewer list rows; the list scrolls
            card = new Card(context);
            build();
            card.setSide(left);
            card.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                    View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
            height = card.getMeasuredHeight();
            if (height <= work.height() + px(SHADOW_PAD) || rowsShown <= 2) break;
            rowsShown--;
        }
        if (height > work.height() + px(SHADOW_PAD) && !scrollTail) {   // still too tall (landscape): the quick settings and buttons scroll, the list keeps its two rows
            scrollTail = true;
            card = new Card(context);
            build();
            card.setSide(left);
            int open = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
            card.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY), open);
            int excess = card.getMeasuredHeight() - (work.height() + px(SHADOW_PAD));
            if (excess > 0 && tail != null) {
                tailScroll.getLayoutParams().height = Math.max(px(120), tail.getMeasuredHeight() - excess);
                card.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY), open);
            }
            height = card.getMeasuredHeight();
        }
        int x = left ? pet.left - reach : pet.right - px(CARD_X - TAIL_LEN + 3);
        x = Math.max(work.left - px(CARD_X - 2), Math.min(x, work.right - width + px(CARD_X - 2)));
        int y = Math.max(work.top - px(CARD_Y - 4),
                Math.min(pet.centerY() - px(CARD_Y + 38), work.bottom - height + px(SHADOW_PAD - 4)));
        card.tailY = (pet.centerY() - y) / d;
        lp = new WindowManager.LayoutParams(width, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                // focusable so the Back button reaches it (Kim 2026-12-02: "enable closing bubble using back button
                // on mobile") and the search field can take the keyboard; NOT_TOUCH_MODAL keeps touches outside going
                // to the app below (and closing it)
                WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL | WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        lp.softInputMode = WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN;
        lp.setTitle(Tx.t("CAT_DESC"));
        lp.x = x;
        lp.y = y;
        card.setAlpha(still ? 1f : 0f);   // the opening's first frame, so it never flashes fully drawn
        card.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() != MotionEvent.ACTION_OUTSIDE) return false;
            dismiss(true);
            return true;
        });
        try {
            wm.addView(card, lp);
        } catch (RuntimeException e) {
            card = null;
            return;
        }
        attached = true;
        open = true;
        card.setFocusableInTouchMode(true);
        card.requestFocus();
        host.shown(true);
        sound(TONE_OPEN);
        if (!still) animate(true);
    }

    /** she moved while it is open (the core stops her on the spot, so only a screen change does): the bubble keeps beside her */
    void follow(int dx, int dy) {
        if (!attached || lp == null || (dx == 0 && dy == 0)) return;
        lp.x += dx;
        lp.y += dy;
        try { wm.updateViewLayout(card, lp); } catch (RuntimeException ignored) {}
    }

    void dismiss(boolean animated) {
        if (!open) {
            if (!animated) remove();
            return;
        }
        open = false;
        closedAt = SystemClock.uptimeMillis();
        host.shown(false);
        sound(TONE_CLOSE);
        if (animated && attached && !still) animate(false);
        else remove();
    }

    private void remove() {
        stopAnimation();
        if (pulse != null) { pulse.cancel(); pulse = null; }
        if (undoExpiry != null && card != null) card.removeCallbacks(undoExpiry);
        undoExpiry = null;
        if (attached) { try { wm.removeView(card); } catch (RuntimeException ignored) {} }
        attached = false;
        if (open) host.shown(false);
        open = false;
        card = null;
        rows = null;
        search = null;
    }

    private void stopAnimation() {
        ValueAnimator a = anim;
        anim = null;
        if (a == null) return;
        a.removeAllListeners();
        a.removeAllUpdateListeners();
        a.cancel();
    }

    private static float easeOut(float p) { float u = 1f - p; return 1f - u * u * u; }
    private static float easeBack(float p) { float u = p - 1f; return 1f + 2.2f * u * u * u + 1.2f * u * u; }

    /* secretary.c render_bubble: opening scales 0.86 -> 1 about the tail's tip with a little overshoot and is fully
       opaque two thirds of the way; closing fades out and shrinks to 0.93, faster */
    private void animate(boolean opening) {
        stopAnimation();
        final Card target = card;
        target.setPivotX(px(left ? CARD_X + CARD_W + TAIL_LEN : CARD_X - TAIL_LEN));
        target.setPivotY(target.tailY * d);
        anim = ValueAnimator.ofFloat(0f, 1f);
        anim.setDuration(opening ? OPEN_MS : CLOSE_MS);
        anim.setInterpolator(null);   // linear time; the curves below are the PC's
        anim.addUpdateListener(a -> {
            if (!attached || card != target) return;
            float p = (float) a.getAnimatedValue();
            float scale = opening ? 0.86f + 0.14f * easeBack(p) : 1f - 0.07f * p * p;
            float alpha = opening ? easeOut(Math.min(1f, p / 0.66f)) : 1f - easeOut(p);
            target.setScaleX(scale);
            target.setScaleY(scale);
            target.setAlpha(alpha);
        });
        if (!opening) anim.addListener(new AnimatorListenerAdapter() {
            @Override public void onAnimationEnd(Animator a) {
                if (card == target && !open) { anim = null; remove(); }
            }
        });
        anim.start();
    }

    /* ------------------------------------------------------------ sounds (secretary.c bubble_sound: three soft generated tones) */

    private static short[] tone(int f0, int f1, int ms, double gain) {
        final int rate = 22050;
        int n = rate * ms / 1000;
        short[] out = new short[n];
        double phase = 0;
        for (int i = 0; i < n; i++) {
            double p = i / (double) n, f = f0 + (f1 - f0) * p;
            phase += 2 * Math.PI * f / rate;
            double env = Math.min(1.0, i / (rate * 0.008)) * Math.pow(1 - p, 1.5);
            out[i] = (short) Math.round(Math.sin(phase) * env * gain * 32767);
        }
        return out;
    }

    private void sound(int kind) {
        if (host.setting("sound") == 0) return;
        try {
            if (tones == null) tones = new short[][]{tone(520, 780, 90, 0.17), tone(720, 470, 70, 0.14), tone(900, 900, 38, 0.12)};
            short[] pcm = tones[kind];
            final AudioTrack track = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
                            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                    .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .setSampleRate(22050).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
                    .setBufferSizeInBytes(pcm.length * 2).setTransferMode(AudioTrack.MODE_STATIC).build();
            track.write(pcm, 0, pcm.length);
            track.play();
            MAIN.postDelayed(track::release, 400);
        } catch (RuntimeException ignored) {}   // no sound is better than a crash
    }

    /* ------------------------------------------------------------ the card beside her (secretary.c draw_note) */

    boolean noteShown() { return noteAttached; }

    /* the card's time: a thin accent line along its bottom edge shrinks with it; a touch of the card starts it again */
    private void noteArm(long life) {
        noteLife = noteRest = life;
        noteLast = SystemClock.uptimeMillis();
        MAIN.removeCallbacks(noteBeat);
        if (note != null) note.setLife(1f);
        MAIN.postDelayed(noteBeat, NOTE_BEAT_MS);
    }

    private void noteTouched() {
        if (!noteAttached || noteLife <= 0) return;
        noteRest = noteLife;
        noteLast = SystemClock.uptimeMillis();
        if (note != null) note.setLife(1f);
    }

    private final Runnable noteBeat = new Runnable() {
        @Override public void run() {
            if (!noteAttached || note == null) return;
            long now = SystemClock.uptimeMillis();
            noteRest -= Math.min(now - noteLast, 500);   // a stalled main thread does not eat the whole time
            noteLast = now;
            if (noteRest <= 0) { hideNote(); return; }
            note.setLife((float) noteRest / noteLife);
            MAIN.postDelayed(this, NOTE_BEAT_MS);
        }
    };

    /** The card beside her: `when` ("10분 뒤"), `title`, staying lifeMs; with the same text it only stays, with new text it is
     *  redrawn in place. pet: her window on the screen; work: the screen without system bars. A tap on it dismisses it, and so
     *  does its time. */
    void showNote(Rect pet, Rect work, String when, String title, long lifeMs) {
        if (open) return;   // the bubble is on screen
        if (noteAttached && noteKind != 0) hideNote();   // this card replaces a file card
        if (noteAttached && noteWhen.getText().toString().equals(when) && noteTitle.getText().toString().equals(title)) return;
        if (noteAttached) {   // the minutes count down in place
            boolean other = !noteTitle.getText().toString().equals(title);   // another card: its own time
            noteWhen.setText(when);
            noteTitle.setText(title);
            if (other) noteArm(lifeMs);
            return;
        }
        boolean night = (context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                == Configuration.UI_MODE_NIGHT_YES;
        t = theme(night, host.setting("accent"), host.setting("theme"));   // the bubble's accent, text size and reduced motion
        ts = 1f + 0.15f * Math.max(0, Math.min(2, host.setting("tsize")));
        CARD_W = Math.round(232 * ts);
        ITEM_W = CARD_W - 12;
        W = CARD_X + CARD_W + CARD_X;
        still = Settings.Global.getFloat(context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f;
        note = new Card(context);
        noteKind = 0;
        noteBtn = null;
        noteLeft = pet.left - px(CARD_X + CARD_W + TAIL_LEN - 3) >= work.left - px(CARD_X) || pet.centerX() > work.centerX();
        note.setSide(noteLeft);
        note.setPadding(px(ITEM_X), px(CARD_Y + 8), px(W - ITEM_X - ITEM_W), px(8 + SHADOW_PAD));   // a short card
        LinearLayout head = new LinearLayout(context);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        noteWhen = text(when, 13, t.acc, true);
        noteWhen.setPadding(px(6), 0, 0, 0);
        head.addView(noteWhen, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1));
        TextView close = text(Tx.t("B_CLOSE"), 12, t.ink3, false);
        close.setGravity(Gravity.CENTER);
        close.setBackground(round(t.surface2, 8));
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(px(46), LinearLayout.LayoutParams.MATCH_PARENT);
        cp.rightMargin = px(6);
        head.addView(close, cp);
        note.addView(head, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(22)));
        noteTitle = text(title, 14, t.ink, false);
        noteTitle.setPadding(px(6), 0, px(6), 0);
        noteTitle.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(22));
        tp.topMargin = px(2);
        note.addView(noteTitle, tp);
        int width = px(W);
        note.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        int height = note.getMeasuredHeight();
        int reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
        int x = noteLeft ? pet.left - reach : pet.right - px(CARD_X - TAIL_LEN + 3);
        x = Math.max(work.left - px(CARD_X - 2), Math.min(x, work.right - width + px(CARD_X - 2)));
        int y = Math.max(work.top - px(CARD_Y - 4),
                Math.min(pet.centerY() - px(CARD_Y + 31), work.bottom - height + px(SHADOW_PAD - 4)));
        note.tailY = (pet.centerY() - y) / d;
        noteLp = new WindowManager.LayoutParams(width, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                // never focusable: a message must not take the keyboard from the app below; only a tap on it does anything
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        noteLp.gravity = Gravity.TOP | Gravity.START;
        noteLp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        noteLp.setTitle(Tx.t("NOTE_CARD"));
        noteLp.x = x;
        noteLp.y = y;
        note.setAlpha(still ? 1f : 0f);
        note.setClickable(true);
        note.setContentDescription(when + " " + title + Tx.t("CARD_TAP_CLOSE"));
        note.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            hideNote();
        });
        try {
            wm.addView(note, noteLp);
        } catch (RuntimeException e) {
            note = null;
            return;
        }
        noteAttached = true;
        note.touched = this::noteTouched;
        noteArm(lifeMs);
        final Card target = note;
        target.setPivotX(px(noteLeft ? CARD_X + CARD_W + TAIL_LEN : CARD_X - TAIL_LEN));
        target.setPivotY(target.tailY * d);
        if (still) return;
        target.setScaleX(0.9f);
        target.setScaleY(0.9f);
        target.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(OPEN_MS).setInterpolator(new OvershootInterpolator(1.2f)).start();
    }

    /* ------------------------------------------------------------ the received-file card (secretary.c draw_note, SECRETARY_CARD_FILE) */

    /** A received file (docs/SERVER.md "Parcels": `when` "파일이 왔어요", the file name as the title, a button that opens it
     *  and closes the card; `open` runs on that tap; no button for an empty `button`). The same content only stays; a changed
     *  title is a new card. A tap anywhere else dismisses it. */
    void showFile(Rect pet, Rect work, String when, String title, String button, Runnable open) {
        showFile(pet, work, when, title, button, open, null);
    }

    /** The same with `body`: a tap on the card itself (not the button) runs it and closes the card, instead of only closing it
     *  (the alarm notice: the button is 지금 끄기, the card opens the alarm page). */
    void showFile(Rect pet, Rect work, String when, String title, String button, Runnable open, Runnable body) {
        showFile(pet, work, when, title, button, open, null, null, body);
    }

    /** The same with a second, quieter button under the first (`button2` runs `open2` and closes the card; none for an empty one):
     *  the alarm notice's 지금 끄기 and 오늘 끄기. */
    void showFile(Rect pet, Rect work, String when, String title, String button, Runnable open, String button2, Runnable open2, Runnable body) {
        if (this.open) return;   // the bubble is on screen
        if (noteAttached && noteKind == 3 && noteTitle.getText().toString().equals(title)) {   // the same card: only the text changes, in place
            if (!noteWhen.getText().toString().equals(when)) noteWhen.setText(when);
            return;
        }
        if (noteAttached) hideNote();
        boolean night = (context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                == Configuration.UI_MODE_NIGHT_YES;
        t = theme(night, host.setting("accent"), host.setting("theme"));
        ts = 1f + 0.15f * Math.max(0, Math.min(2, host.setting("tsize")));
        CARD_W = Math.round(232 * ts);
        ITEM_W = CARD_W - 12;
        W = CARD_X + CARD_W + CARD_X;
        still = Settings.Global.getFloat(context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f;
        note = new Card(context);
        noteKind = 3;
        noteLeft = pet.left - px(CARD_X + CARD_W + TAIL_LEN - 3) >= work.left - px(CARD_X) || pet.centerX() > work.centerX();
        note.setSide(noteLeft);
        note.setPadding(px(ITEM_X), px(CARD_Y + 8), px(W - ITEM_X - ITEM_W), px(8 + SHADOW_PAD));
        noteBtn = null;
        LinearLayout head = new LinearLayout(context);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        noteWhen = text(when, 13, t.acc, true);
        noteWhen.setPadding(px(6), 0, 0, 0);
        head.addView(noteWhen, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1));
        TextView close = text(Tx.t("B_CLOSE"), 12, t.ink3, false);
        close.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(px(46), LinearLayout.LayoutParams.MATCH_PARENT);
        cp.rightMargin = px(6);
        head.addView(close, cp);
        note.addView(head, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(22)));
        noteTitle = text(title, 14, t.ink, false);
        noteTitle.setSingleLine(false);
        noteTitle.setMaxLines(2);
        noteTitle.setPadding(px(6), 0, px(6), 0);
        LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(40));
        tp.topMargin = px(2);
        note.addView(noteTitle, tp);
        if (button != null && !button.isEmpty()) {   // 열기 opens the file and the card goes
            noteBtn = text(button, 12, t.accInk, false);
            noteBtn.setGravity(Gravity.CENTER);
            noteBtn.setBackground(round(t.acc, 8));
            noteBtn.setOnClickListener(v -> {
                if (noteBtn == null) return;
                v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
                hideNote();
                if (open != null) open.run();
            });
            LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(px(100), px(24));
            op.topMargin = px(4);
            op.leftMargin = px(6);
            note.addView(noteBtn, op);
            if (button2 != null && !button2.isEmpty()) {
                TextView second = text(button2, 12, t.acc, false);
                second.setGravity(Gravity.CENTER);
                second.setBackground(round(t.accSoft, 8));
                second.setOnClickListener(v -> {
                    if (noteBtn == null) return;
                    v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
                    hideNote();
                    if (open2 != null) open2.run();
                });
                LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(px(100), px(24));
                sp.topMargin = px(4);
                sp.leftMargin = px(6);
                note.addView(second, sp);
            }
        }
        int width = px(W);
        note.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        int height = note.getMeasuredHeight();
        int reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
        int x = noteLeft ? pet.left - reach : pet.right - px(CARD_X - TAIL_LEN + 3);
        x = Math.max(work.left - px(CARD_X - 2), Math.min(x, work.right - width + px(CARD_X - 2)));
        int y = Math.max(work.top - px(CARD_Y - 4),
                Math.min(pet.centerY() - height / 2, work.bottom - height + px(SHADOW_PAD - 4)));
        note.tailY = (pet.centerY() - y) / d;
        noteLp = new WindowManager.LayoutParams(width, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        noteLp.gravity = Gravity.TOP | Gravity.START;
        noteLp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        noteLp.setTitle(Tx.t("NOTE_FILE"));
        noteLp.x = x;
        noteLp.y = y;
        note.setAlpha(still ? 1f : 0f);
        note.setClickable(true);
        note.setContentDescription(title + " " + when + Tx.t("CARD_TAP_CLOSE"));
        note.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            hideNote();
            if (body != null) body.run();
        });
        try {
            wm.addView(note, noteLp);
        } catch (RuntimeException e) {
            note = null;
            noteBtn = null;
            return;
        }
        noteAttached = true;
        note.touched = this::noteTouched;
        noteArm(noteBtn != null ? NOTE_ACTION_MS : NOTE_MS);
        final Card target = note;
        target.setPivotX(px(noteLeft ? CARD_X + CARD_W + TAIL_LEN : CARD_X - TAIL_LEN));
        target.setPivotY(target.tailY * d);
        if (still) return;
        target.setScaleX(0.9f);
        target.setScaleY(0.9f);
        target.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(OPEN_MS).setInterpolator(new OvershootInterpolator(1.2f)).start();
    }

    /** kind of the card on screen: 0 the schedule card, 3 a received file (-1 none) */
    int cardKind() { return noteAttached ? noteKind : -1; }

    /** she moved: the card keeps beside her */
    void followNote(int dx, int dy) {
        if (!noteAttached || noteLp == null || (dx == 0 && dy == 0)) return;
        noteLp.x += dx;
        noteLp.y += dy;
        try { wm.updateViewLayout(note, noteLp); } catch (RuntimeException ignored) {}
    }

    void hideNote() {
        if (!noteAttached) return;
        noteAttached = false;
        MAIN.removeCallbacks(noteBeat);
        final Card gone = note;
        note = null;
        noteBtn = null;
        gone.animate().cancel();
        try { wm.removeView(gone); } catch (RuntimeException ignored) {}
    }

    /* ------------------------------------------------------------ contents (secretary.c geometry, 1 PC pixel = 1 dp) */

    private void build() {
        final boolean shortcuts = host.shortcutsOn();   // 바로가기 module off: only the header, the quick settings and the buttons
        total = shortcuts ? ShortcutsActivity.rows(context).size() : 0;
        LinearLayout head = new LinearLayout(context);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = fit(text(shortcuts ? Tx.t("B_TITLE") : Tx.t("AIMON"), 15, t.ink, true), 15);
        title.setPadding(px(6), 0, 0, 0);
        title.setGravity(Gravity.CENTER_VERTICAL);
        head.addView(title, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.MATCH_PARENT));
        String weather = host.weatherLine();
        if (total <= LIST_FULL && weather != null && !weather.isEmpty()) {   // 날씨 기분: the weather at the header's right
            View gap = new View(context);
            head.addView(gap, new LinearLayout.LayoutParams(0, 1, 1));
            TextView w = text(weather, 12, t.ink3, false);
            w.setMaxWidth(px(112));
            w.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams wp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.MATCH_PARENT);
            wp.rightMargin = px(6);
            head.addView(w, wp);
        }
        if (total > LIST_FULL) {   // a longer list has a search field (it takes the weather's room) (on the PC the typed letters narrow the rows)
            search = new EditText(context);
            search.setHint(Tx.t("B_SEARCH"));
            search.setHintTextColor(t.ink3);
            search.setTextColor(t.ink);
            search.setTextSize(TypedValue.COMPLEX_UNIT_DIP, Ui.T_SM * ts);
            search.setSingleLine(true);
            search.setInputType(InputType.TYPE_CLASS_TEXT);
            search.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
            search.setIncludeFontPadding(false);
            search.setPadding(px(10), 0, px(10), 0);
            search.setBackground(round(t.surface2, 10));
            search.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void afterTextChanged(Editable s) {
                    filter = s.toString().trim().toLowerCase(Locale.getDefault());
                    menuSlot = 0;
                    renderRows();
                }
            });
            LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(0, px(28), 1);
            sp.leftMargin = px(8);
            sp.rightMargin = px(2);
            head.addView(search, sp);
        }
        card.addView(head, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(31)));
        if (shortcuts) {
            rows = new LinearLayout(context);
            rows.setOrientation(LinearLayout.VERTICAL);
            if (total > rowsShown) {   // a longer list scrolls (the PC's rule), its edges fade where rows go on
                ScrollView scroll = new ScrollView(context);
                listScroll = scroll;
                scroll.setVerticalScrollBarEnabled(true);
                scroll.setScrollbarFadingEnabled(true);
                scroll.setScrollBarSize(px(3));
                scroll.setVerticalScrollbarThumbDrawable(round(fade(t.ink3, 0.6f), 1.5f));
                scroll.setVerticalFadingEdgeEnabled(true);
                scroll.setFadingEdgeLength(px(18));
                scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
                scroll.setSmoothScrollingEnabled(true);
                scroll.addView(rows, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
                card.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                        px(rowsShown * (ROW_H + ROW_GAP) - ROW_GAP)));   // the room stays whatever the filter leaves
            } else {
                listScroll = null;
                card.addView(rows, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
            }
        } else {
            rows = null;
            listScroll = null;
        }
        if (shortcuts) renderRows();
        View divider = new View(context);
        divider.setBackgroundColor(t.line);
        LinearLayout.LayoutParams dp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, px(1)));
        dp.topMargin = px(9);
        dp.leftMargin = dp.rightMargin = px(6);
        tail = null;
        if (scrollTail) {
            tail = new LinearLayout(context);
            tail.setOrientation(LinearLayout.VERTICAL);
            tailScroll = new ScrollView(context);
            tailScroll.setVerticalScrollBarEnabled(false);
            tailScroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
            tailScroll.addView(tail, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            card.addView(tailScroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        body().addView(divider, dp);
        boolean[] quick = {true};
        kinds(host.layout(), host.recordOn(), host.recording(), host.noteOn(), host.shortcutsOn(), host.alarmOn(), quick);
        if (quick[0]) buildQuick();   // 말풍선 구성 can hide the quick settings
        btnBox = new LinearLayout(context);
        btnBox.setOrientation(LinearLayout.VERTICAL);
        btnBox.setClipChildren(false);   // a carried button is drawn over the other rows
        body().addView(btnBox, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        renderButtons();
    }

    /* the buttons again, in the layout's order now (a move shows at once: Host.layout has it) */
    private void renderButtons() {
        if (btnBox == null || card == null) return;
        if (pulse != null) { pulse.cancel(); pulse = null; }
        btnBox.removeAllViews();
        btnViews.clear();
        bCarry = -1;
        bCarrying = false;
        int[] kinds = kinds(host.layout(), host.recordOn(), host.recording(), host.noteOn(), host.shortcutsOn(), host.alarmOn(), new boolean[] {true});
        btnKinds = kinds;
        LinearLayout line = null;
        int half = (ITEM_W - 6) / 2;
        for (int i = 0; i < kinds.length; i++) {
            if (i % 2 == 0) {
                line = new LinearLayout(context);
                line.setOrientation(LinearLayout.HORIZONTAL);
                line.setClipChildren(false);
                LinearLayout.LayoutParams lpp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(BTN_H));
                lpp.topMargin = px(i == 0 ? 9 : BTN_GAP);
                btnBox.addView(line, lpp);
            }
            final int kind = kinds[i];
            boolean primary = kind == EDIT && total == 0;   // with no shortcuts yet, 바로가기 편집 is the way on
            boolean danger = kind == EXIT;
            LinearLayout b = new LinearLayout(context);
            b.setOrientation(LinearLayout.HORIZONTAL);
            b.setGravity(Gravity.CENTER);
            b.setPadding(px(6), 0, px(6), 0);
            b.setBackground(ripple(primary ? t.acc : 0, 10));   // one main action is filled; the rest are ghost (docs/DESIGN.md "Button")
            b.setContentDescription(label(kind));
            if (kind == RECORD && host.recording()) {   // a dot that breathes while the recording runs
                View dot = new View(context);
                GradientDrawable g = new GradientDrawable();
                g.setShape(GradientDrawable.OVAL);
                g.setColor(0xffef4444);
                dot.setBackground(g);
                LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(px(8), px(8));
                op.rightMargin = px(6);
                b.addView(dot, op);
                if (!still) {
                    pulse = ObjectAnimator.ofFloat(dot, View.ALPHA, 1f, 0.15f);
                    pulse.setDuration(820);
                    pulse.setRepeatCount(ValueAnimator.INFINITE);
                    pulse.setRepeatMode(ValueAnimator.REVERSE);
                    pulse.setInterpolator(new DecelerateInterpolator());
                    pulse.start();
                }
            }
            b.addView(fit(text(label(kind), Ui.T_SM, primary ? t.accInk : danger ? t.bad : t.ink2, false), Ui.T_SM));
            tappable(b, () -> host.action(kind));
            final int at = i;
            btnViews.add(b);
            if (i < kinds.length - 2) {   // a button of 말풍선 구성: a long press lifts it, then a move carries it
                b.setOnTouchListener((view, e) -> buttonTouch(view, e) || sink(view, e));
                b.setOnLongClickListener(v -> {
                    if (!canMoveButton(at)) return false;
                    v.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
                    liftButton(at);
                    return true;
                });
            }
            // two to a row; an odd last one spans the row, so both columns end together (Kim 2026-12-03: "equalize
            // width of menus of bubble chat (currently left side is longer)")
            boolean alone = i == kinds.length - 1 && i % 2 == 0;
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(px(alone ? ITEM_W : half), px(BTN_H));
            if (i % 2 == 1) bp.leftMargin = px(ITEM_W - 2 * half);
            line.addView(b, bp);
        }
    }

    /* the rows again: in the canonical order (ShortcutsActivity.rows), narrowed by the search, one row's menu
       or the undo note in place */
    private void renderRows() {
        if (rows == null || card == null) return;
        List<ShortcutsActivity.Slot> all = ShortcutsActivity.rows(context), shown = new ArrayList<>();
        for (ShortcutsActivity.Slot s : all)
            if (filter.isEmpty() || s.label.toLowerCase(Locale.getDefault()).contains(filter)) shown.add(s);
        rows.removeAllViews();
        rowViews.clear();
        rowSlots.clear();
        if (listScroll != null) listScroll.removeCallbacks(carryEdge);
        carry = -1;
        carrying = false;
        int pos = 0;
        if (undone != null && shown.size() < undonePos) undonePos = shown.size();
        for (int i = 0; i <= shown.size(); i++) {
            if (undone != null && i == undonePos) addUndo(pos++);
            if (i < shown.size()) addRow(shown.get(i), i, pos++);
        }
        if (all.isEmpty() && undone == null) {   // nothing to list yet
            LinearLayout empty = new LinearLayout(context);
            empty.setOrientation(LinearLayout.VERTICAL);
            empty.setGravity(Gravity.CENTER);
            empty.setBackground(round(t.surface2, 12));
            empty.addView(fit(text(Tx.t("B_EMPTY"), 13, t.ink, true), 13));
            TextView hint = fit(text(Tx.t("B_EMPTY_HINT"), 12, t.ink2, false), 12);
            LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            hp.topMargin = px(5);
            empty.addView(hint, hp);
            rows.addView(empty, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(EMPTY_H)));
        } else if (shown.isEmpty() && undone == null) {   // the search matches nothing
            TextView none = fit(text(Tx.t("B_NONE"), 13, t.ink2, false), 13);
            none.setGravity(Gravity.CENTER);
            rows.addView(none, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(EMPTY_H)));
        }
    }

    private LinearLayout.LayoutParams rowParams() {
        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(ROW_H));
        rp.bottomMargin = px(ROW_GAP);
        return rp;
    }

    private void addRow(final ShortcutsActivity.Slot s, final int index, int pos) {
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        if (menuSlot == s.slot) {   // the long press: 편집 / 고정 / 삭제 in the row
            row.setBackground(round(t.surface2, 10));
            row.setPadding(px(4), px(4), px(4), px(4));
            addMenuButton(row, Tx.t("B_ROW_EDIT"), t.ink, () -> { dismiss(true); host.edit(s.slot); });
            addMenuButton(row, s.pin ? Tx.t("B_UNPIN") : Tx.t("B_PIN"), t.ink, () -> {
                host.pin(s.slot, s.link == null ? "" : s.link, !s.pin);
                menuSlot = 0;
                renderRows();
            });
            addMenuButton(row, Tx.t("B_ROW_DELETE"), t.bad, () -> {
                undone = s;
                undonePos = index;
                menuSlot = 0;
                host.remove(s.slot, s.link == null ? "" : s.link);
                renderRows();
                if (undoExpiry != null) card.removeCallbacks(undoExpiry);
                undoExpiry = () -> { undone = null; renderRows(); };
                card.postDelayed(undoExpiry, UNDO_MS);
            });
            rows.addView(row, rowParams());
            return;
        }
        row.setBackground(ripple(0, 10));
        row.setContentDescription(s.label);
        final FrameLayout avatar = new FrameLayout(context);
        TextView letter = text(letter(s.label), 13, 0xffffffff, true);
        letter.setGravity(Gravity.CENTER);
        letter.setBackground(round(avatarColour(s.label), 8));
        avatar.addView(letter, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        final String key = FavIcons.key(s.url);
        if (key != null) {   // the site's own icon replaces the letter once it is there
            final ImageView image = new ImageView(context);
            image.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
            image.setPadding(px(4), px(4), px(4), px(4));
            image.setBackground(round(0xffffffff, 8));
            Bitmap have = FavIcons.cached(key);
            if (have != null) {
                image.setImageBitmap(have);
                avatar.addView(image, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
            } else {
                FavIcons.load(context, key, icon -> {
                    if (card == null) return;
                    image.setImageBitmap(icon);
                    if (image.getParent() == null)
                        avatar.addView(image, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
                });
            }
        }
        final String pkg = s.pkg();
        if (pkg != null) {   // an app of this phone: its own icon from the package manager (a letter when this phone does not have it)
            android.graphics.drawable.Drawable app = Links.appIcon(context, pkg);
            if (app != null) {
                ImageView image = new ImageView(context);
                image.setScaleType(ImageView.ScaleType.FIT_CENTER);
                image.setImageDrawable(app);
                avatar.addView(image, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
            }
        }
        LinearLayout.LayoutParams ap = new LinearLayout.LayoutParams(px(26), px(26));
        ap.leftMargin = px(7);
        row.addView(avatar, ap);
        TextView label = text(s.label, 14, t.ink, false);
        LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1);
        tp.leftMargin = px(8);
        tp.rightMargin = px(s.number <= 9 ? 6 : 10);
        row.addView(label, tp);
        if (s.pin) {   // a pin mark: Material Symbols push_pin
            android.widget.ImageView pin = new android.widget.ImageView(context);
            pin.setImageResource(R.drawable.ic_push_pin);   // Material Symbols push_pin
            pin.setColorFilter(t.ink3);
            pin.setContentDescription(Tx.t("B_PINNED"));
            LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(px(Math.round(14 * ts)), px(Math.round(14 * ts)));
            pp.rightMargin = px(s.number <= 9 ? 6 : 8);
            row.addView(pin, pp);
        }
        if (s.number <= 9) {   // the PC's keys 1-9 open the row of that number: its place in the list, so a move renumbers
            TextView number = text(Integer.toString(s.number), 10.5f, t.ink3, true);
            number.setGravity(Gravity.CENTER);
            number.setBackground(outline(fade(t.ink3, 0.5f), 5));
            LinearLayout.LayoutParams kp = new LinearLayout.LayoutParams(px(18), px(18));
            kp.rightMargin = px(10);
            row.addView(number, kp);
        }
        final Uri url = s.url;
        final int at = rowViews.size();
        rowViews.add(row);
        rowSlots.add(s);
        tappable(row, () -> { String lk = s.link == null ? "" : s.link; host.used(s.slot, lk); host.open(s.slot, lk, url); });
        row.setOnTouchListener((view, e) -> carryTouch(view, e) || sink(view, e));
        row.setOnLongClickListener(v -> {   // the PC's right-click or half-second hold: lifted, then a move carries it
            v.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            if (canCarry(at)) {
                lift(at);
                return true;
            }
            menuSlot = s.slot;
            renderRows();
            return true;
        });
        rows.addView(row, rowParams());
    }

    /* a row can be carried: the whole list shows (no search, no 실행 취소 in it), no row's menu is open, and another row is
       pinned as it is */
    private boolean canCarry(int at) {
        if (!filter.isEmpty() || undone != null || menuSlot != 0 || at < 0 || at >= rowSlots.size()) return false;
        ShortcutsActivity.Slot me = rowSlots.get(at);
        return (at > 0 && sameGroup(rowSlots.get(at - 1), me)) || (at < rowSlots.size() - 1 && sameGroup(rowSlots.get(at + 1), me));
    }

    /* two rows move among each other: both pinned or both not, both in the same folder (the canonical order keeps a group together) */
    private static boolean sameGroup(ShortcutsActivity.Slot a, ShortcutsActivity.Slot b) {
        return a.pin == b.pin && a.fold.equals(b.fold) && (a.link == null) == (b.link == null);
    }

    /* the long press: the row lifts over the others (the PC's carried card) and waits for the finger to move or let go */
    private void lift(int at) {
        ShortcutsActivity.Slot me = rowSlots.get(at);
        carry = carryTo = carryLo = carryHi = at;
        carrying = false;
        carryLastY = carryDownY;
        carryScroll0 = listScroll == null ? 0 : listScroll.getScrollY();
        while (carryLo > 0 && sameGroup(rowSlots.get(carryLo - 1), me)) carryLo--;
        while (carryHi < rowSlots.size() - 1 && sameGroup(rowSlots.get(carryHi + 1), me)) carryHi++;
        View v = rowViews.get(at);
        v.getParent().requestDisallowInterceptTouchEvent(true);   // the scroller leaves this finger to the row
        GradientDrawable lifted = round(t.surface, 10);
        lifted.setStroke(Math.max(1, px(1)), t.line);
        v.setBackground(lifted);
        v.setElevation(px(6));
        v.animate().cancel();
        v.animate().scaleX(1.02f).scaleY(1.02f).setDuration(still ? 0 : Ui.FAST).setInterpolator(new DecelerateInterpolator()).start();
    }

    /* the touches of a row: the press's y is kept; while it is lifted, moves carry it and the release drops it */
    private boolean carryTouch(View view, MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            carryDownY = e.getRawY();
            return false;
        }
        if (carry < 0 || carry >= rowViews.size() || rowViews.get(carry) != view) return false;
        switch (action) {
            case MotionEvent.ACTION_MOVE:
                carryLastY = e.getRawY();
                if (!carrying) {
                    if (Math.abs(carryLastY - carryDownY) < ViewConfiguration.get(context).getScaledTouchSlop()) return true;
                    carrying = true;
                    if (listScroll != null) listScroll.postOnAnimation(carryEdge);
                }
                carryTrack();
                return true;
            case MotionEvent.ACTION_UP:
                if (carrying) drop(true);
                else {   // held and let go where it was: the row's menu, as before
                    menuSlot = rowSlots.get(carry).slot;
                    carry = -1;
                    if (rows != null) rows.post(this::renderRows);
                }
                return false;   // the view clears its press (the long press already took the click)
            case MotionEvent.ACTION_CANCEL:
                drop(false);
                return false;
            default:
                return true;
        }
    }

    /* the lifted row follows the finger inside its group; the rows it passes slide aside */
    private void carryTrack() {
        if (carry < 0) return;
        float pitch = px(ROW_H + ROW_GAP);
        float dy = carryLastY - carryDownY + (listScroll == null ? 0 : listScroll.getScrollY() - carryScroll0);
        dy = Math.max((carryLo - carry) * pitch, Math.min((carryHi - carry) * pitch, dy));
        rowViews.get(carry).setTranslationY(dy);
        int to = Math.max(carryLo, Math.min(carryHi, carry + Math.round(dy / pitch)));
        if (to != carryTo) rowViews.get(carry).performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
        carryTo = to;
        for (int i = carryLo; i <= carryHi; i++) {
            if (i == carry) continue;
            float want = i > carry && i <= to ? -pitch : i < carry && i >= to ? pitch : 0;
            View o = rowViews.get(i);
            Object was = o.getTag();
            if (was instanceof Float && (Float) was == want) continue;
            o.setTag(want);
            o.animate().translationY(want).setDuration(still ? 0 : 150).setInterpolator(new DecelerateInterpolator()).start();
        }
    }

    /* let go: with `keep` it takes the place it is over (Host.move, saved for every device), else it goes back */
    private void drop(boolean keep) {
        if (carry < 0) return;
        int from = carry, to = carryTo;
        boolean moved = carrying;
        carry = -1;
        carrying = false;
        if (listScroll != null) listScroll.removeCallbacks(carryEdge);
        if (keep && moved && to != from) {
            ShortcutsActivity.Slot s = rowSlots.get(from), target = rowSlots.get(to);
            host.move(s.slot, s.raw, target.slot, target.raw, to > from);
            sound(TONE_TAP);
        }
        if (rows != null) rows.post(this::renderRows);   // the rows again, from the shortcuts as they are now
    }

    /** the id of a button kind in 말풍선 구성 (ITEMS), null for 아이몬 메뉴, 아이몬 종료 and the widget's own */
    static String itemId(int kind) {
        switch (kind) {
            case EDIT: return "edit";
            case RECORD: return "record";
            case FEED: return "feed";
            case PARCEL: return "file";
            case PAGE: return "page";
            case NOTE: return "note";
            case ALARM: return "alarm";
            case DISMISS: return "dismiss";
            default: return null;
        }
    }

    /** the layout `text` with button `id` moved just before button `ref` (just after it with `after`), written as the server
     *  writes it (server/Code.js bubbleParse_ / bubbleText_, web.html bbParse / bbText: hidden ones, the PC's letters, `-quick`
     *  and `web:k` kept, "" for the default); null when it cannot move */
    static String moveLayout(String text, String id, String ref, boolean after) {
        List<String> ids = new ArrayList<>();
        for (String x : ITEMS) if (!"quick".equals(x)) ids.add(x);
        if (id == null || ref == null || !ids.contains(id) || !ids.contains(ref) || id.equals(ref)) return null;
        List<String> order = new ArrayList<>();
        java.util.Map<String, String> keys = new java.util.HashMap<>();
        java.util.Set<String> off = new java.util.HashSet<>(), used = new java.util.HashSet<>();
        boolean quick = true, quickSeen = false;
        if (text != null) {
            for (String w : text.split(",")) {
                String tok = w.trim(), key = "";
                boolean minus = tok.startsWith("-");
                String word = (minus ? tok.substring(1) : tok).trim().toLowerCase(Locale.ROOT);
                int colon = word.indexOf(':');
                if (colon >= 0) { key = word.substring(colon + 1); word = word.substring(0, colon); }
                if ("quick".equals(word)) { if (!quickSeen) quick = !minus; quickSeen = true; continue; }
                if ("web".equals(word)) {
                    if (!minus && !keys.containsKey("web") && key.matches("[a-z]") && !used.contains(key)) { keys.put("web", key); used.add(key); }
                    continue;
                }
                if (!ids.contains(word) || order.contains(word)) continue;
                order.add(word);
                if (minus) off.add(word);
                if (key.matches("[a-z]") && !used.contains(key)) { keys.put(word, key); used.add(key); }
            }
        }
        for (String x : ids) if (!order.contains(x)) order.add(x);
        order.remove(id);
        order.add(order.indexOf(ref) + (after ? 1 : 0), id);
        if (quick && off.isEmpty() && keys.isEmpty() && order.equals(ids)) return "";
        StringBuilder out = new StringBuilder();
        for (String x : order) {
            if (out.length() > 0) out.append(',');
            if (off.contains(x)) out.append('-');
            out.append(x);
            if (keys.containsKey(x)) out.append(':').append(keys.get(x));
        }
        if (!quick) out.append(",-quick");
        if (keys.containsKey("web")) out.append(",web:").append(keys.get("web"));
        return out.toString();
    }

    /* a button can move: one of 말풍선 구성 (not the last two), with another to trade places with, no row lifted or its menu open */
    private boolean canMoveButton(int at) {
        int n = btnKinds.length - 2;
        return open && at >= 0 && at < n && n >= 2 && at < btnViews.size() && carry < 0 && menuSlot == 0 && itemId(btnKinds[at]) != null;
    }

    /* where button i sits in btnBox (its row's top, its own left) */
    private float buttonX(int i) { return btnViews.get(i).getLeft(); }
    private float buttonY(int i) { return ((View) btnViews.get(i).getParent()).getTop(); }

    /* the long press: the button lifts over the others and waits for the finger to move or let go */
    private void liftButton(int at) {
        bCarry = bCarryTo = at;
        bCarrying = false;
        View v = btnViews.get(at);
        View line = (View) v.getParent();
        line.getParent().requestDisallowInterceptTouchEvent(true);
        line.setTranslationZ(px(6));   // its row over the others, so the button is drawn over them
        GradientDrawable lifted = round(t.surface2, 10);
        lifted.setStroke(Math.max(1, px(1)), t.line);
        v.setBackground(lifted);
        v.setElevation(px(6));
        v.animate().cancel();
        v.animate().scaleX(1.04f).scaleY(1.04f).setDuration(still ? 0 : Ui.FAST).setInterpolator(new DecelerateInterpolator()).start();
    }

    /* the touches of a button: the press is kept; while it is lifted, moves carry it and the release drops it */
    private boolean buttonTouch(View view, MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            bDownX = e.getRawX();
            bDownY = e.getRawY();
            return false;
        }
        if (bCarry < 0 || bCarry >= btnViews.size() || btnViews.get(bCarry) != view) return false;
        switch (action) {
            case MotionEvent.ACTION_MOVE: {
                float dx = e.getRawX() - bDownX, dy = e.getRawY() - bDownY;
                if (!bCarrying) {
                    if (Math.hypot(dx, dy) < ViewConfiguration.get(context).getScaledTouchSlop()) return true;
                    bCarrying = true;
                }
                trackButton(dx, dy);
                return true;
            }
            case MotionEvent.ACTION_UP:
                dropButton(true);
                return false;   // the view clears its press (the long press already took the click)
            case MotionEvent.ACTION_CANCEL:
                dropButton(false);
                return false;
            default:
                return true;
        }
    }

    /* the lifted button follows the finger over the buttons that move and would land on the nearest place; the ones it passes
       slide aside */
    private void trackButton(float dx, float dy) {
        int n = btnKinds.length - 2, from = bCarry;
        float minX = Float.MAX_VALUE, maxX = -Float.MAX_VALUE, minY = Float.MAX_VALUE, maxY = -Float.MAX_VALUE;
        for (int i = 0; i < n; i++) {
            minX = Math.min(minX, buttonX(i)); maxX = Math.max(maxX, buttonX(i));
            minY = Math.min(minY, buttonY(i)); maxY = Math.max(maxY, buttonY(i));
        }
        float x = Math.max(minX, Math.min(maxX, buttonX(from) + dx)), y = Math.max(minY, Math.min(maxY, buttonY(from) + dy));
        View v = btnViews.get(from);
        v.setTranslationX(x - buttonX(from));
        v.setTranslationY(y - buttonY(from));
        int to = from;
        double best = Double.MAX_VALUE;
        for (int i = 0; i < n; i++) {
            double ex = buttonX(i) - x, ey = buttonY(i) - y, d = ex * ex + ey * ey;
            if (d < best) { best = d; to = i; }
        }
        if (to != bCarryTo) v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
        bCarryTo = to;
        for (int i = 0; i < n; i++) {
            if (i == from) continue;
            int slot = i > from && i <= to ? i - 1 : i < from && i >= to ? i + 1 : i;
            slideButton(btnViews.get(i), buttonX(slot) - buttonX(i), buttonY(slot) - buttonY(i));
        }
    }

    private void slideButton(View o, float wx, float wy) {
        Object was = o.getTag();
        if (was instanceof float[] && ((float[]) was)[0] == wx && ((float[]) was)[1] == wy) return;
        o.setTag(new float[] {wx, wy});
        o.animate().translationX(wx).translationY(wy).setDuration(still ? 0 : 150).setInterpolator(new DecelerateInterpolator()).start();
    }

    /* let go: with `keep` it takes the place it is over (Host.moveButton, for every device), else it goes back; a dropped
       button settles from where it was let go */
    private void dropButton(boolean keep) {
        if (bCarry < 0) return;
        int from = bCarry, to = bCarryTo;
        boolean moved = bCarrying;
        bCarry = -1;
        bCarrying = false;
        View v = btnViews.get(from);
        ((View) v.getParent()).setTranslationZ(0);
        String id = itemId(btnKinds[from]), ref = to >= 0 && to < btnKinds.length ? itemId(btnKinds[to]) : null;
        String next = keep && moved && to != from ? moveLayout(host.layout(), id, ref, to > from) : null;
        if (next == null) {   // back to its place; the others slide back
            for (int i = 0; i < btnViews.size(); i++) slideButton(btnViews.get(i), 0, 0);
            v.setElevation(0);
            v.setBackground(ripple(btnKinds[from] == EDIT && total == 0 ? t.acc : t.surface2, 10));
            v.animate().scaleX(1f).scaleY(1f).setDuration(still ? 0 : 160).start();
            return;
        }
        final float atX = buttonX(from) + v.getTranslationX(), atY = buttonY(from) + v.getTranslationY();
        final int kind = btnKinds[from];
        host.moveButton(next, id, ref, to > from);
        sound(TONE_TAP);
        final LinearLayout box = btnBox;
        if (box == null) return;
        box.post(() -> {   // after this touch: the new order (Host.layout has it now)
            if (btnBox != box) return;
            renderButtons();
            if (!still) box.post(() -> {   // laid out: the dropped one eases from where it was let go
                if (btnBox != box || bCarry >= 0) return;
                for (int i = 0; i < btnViews.size() && i < btnKinds.length; i++) {
                    if (btnKinds[i] != kind) continue;
                    View n = btnViews.get(i);
                    n.setTranslationX(atX - buttonX(i));
                    n.setTranslationY(atY - buttonY(i));
                    n.animate().translationX(0).translationY(0).setDuration(160).setInterpolator(new DecelerateInterpolator()).start();
                }
            });
        });
    }

    /** the shortcut list changed under the open bubble (the apps and long lists of Links; another device wrote): the rows again,
     *  not while one is carried or its menu is open */
    void refreshRows() {
        if (open && rows != null && carry < 0 && menuSlot == 0) renderRows();
    }

    /** the account's layout changed under the open bubble (a move's answer, or its failure): the buttons again */
    void refreshButtons() {
        if (open && bCarry < 0) renderButtons();
    }

    private void addMenuButton(LinearLayout row, String label, int ink, final Runnable run) {
        TextView b = fit(text(label, Ui.T_SM, ink, true), Ui.T_SM);
        b.setGravity(Gravity.CENTER);
        b.setBackground(ripple(t.surface, 8));
        b.setClickable(true);
        b.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            sound(TONE_TAP);
            run.run();
        });
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1);
        bp.leftMargin = px(2);
        bp.rightMargin = px(2);
        row.addView(b, bp);
    }

    /* the note that takes the deleted row's place for eight seconds: 삭제했어요 and 실행 취소 */
    private void addUndo(int pos) {
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(px(10), 0, px(6), 0);
        row.addView(text(Tx.t("B_DELETED"), 13, t.ink2, false), new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        TextView b = fit(text(Tx.t("B_UNDO"), Ui.T_SM, t.acc, true), Ui.T_SM);
        b.setGravity(Gravity.CENTER);
        b.setBackground(ripple(t.accSoft, 9));
        b.setClickable(true);
        final ShortcutsActivity.Slot s = undone;
        b.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            sound(TONE_TAP);
            if (undoExpiry != null && card != null) card.removeCallbacks(undoExpiry);
            undoExpiry = null;
            undone = null;
            host.restore(s.slot, s.raw, s.pin, s.uses);
            renderRows();
        });
        row.addView(b, new LinearLayout.LayoutParams(px(78), px(26)));
        rows.addView(row, rowParams());
    }

    /* the quick settings: 자유 이동 and 놀이 as switch chips, her 크기 as five steps (secretary.c draw_quick) */
    private void buildQuick() {
        int half = (ITEM_W - 6) / 2;
        LinearLayout chips = new LinearLayout(context);
        chips.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(QUICK_ROW_H));
        cp.topMargin = px(10);
        body().addView(chips, cp);
        for (int q = 0; q < 2; q++) {
            final boolean roam = q == 0;
            final LinearLayout chip = new LinearLayout(context);
            chip.setOrientation(LinearLayout.HORIZONTAL);
            chip.setGravity(Gravity.CENTER_VERTICAL);
            chip.setPadding(px(10), 0, px(9), 0);
            chip.setBackground(ripple(t.surface2, 10));
            chip.addView(fit(text(roam ? Tx.t("B_ROAM_CHIP") : Tx.t("B_PLAY"), Ui.T_SM, t.ink, false), Ui.T_SM), new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
            final FrameLayout track = new FrameLayout(context);
            final View knob = new View(context);
            track.addView(knob, new FrameLayout.LayoutParams(px(12), px(12), Gravity.CENTER_VERTICAL));
            chip.addView(track, new LinearLayout.LayoutParams(px(26), px(16)));
            switchLook(track, knob, roam ? host.roaming() : host.playing());
            chip.setContentDescription(roam ? Tx.t("B_ROAM_CHIP") : Tx.t("B_PLAY"));
            chip.setClickable(true);
            chip.setOnClickListener(v -> {
                v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
                sound(TONE_TAP);
                if (roam) host.action(ROAM); else host.togglePlay();
                switchLook(track, knob, roam ? host.roaming() : host.playing());   // stays open: the switch is the answer
            });
            LinearLayout.LayoutParams chipParams = new LinearLayout.LayoutParams(px(half), px(QUICK_ROW_H));
            if (!roam) chipParams.leftMargin = px(ITEM_W - 2 * half);
            chips.addView(chip, chipParams);
        }
        LinearLayout sizeRow = new LinearLayout(context);
        sizeRow.setOrientation(LinearLayout.HORIZONTAL);
        sizeRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(QUICK_ROW_H));
        sp.topMargin = px(4);
        body().addView(sizeRow, sp);
        TextView sizeLabel = fit(text(Tx.t("B_SIZE"), Ui.T_SM, t.ink2, false), Ui.T_SM);
        sizeLabel.setPadding(px(4), 0, 0, 0);
        sizeRow.addView(sizeLabel, new LinearLayout.LayoutParams(px(QUICK_LABEL_W), LinearLayout.LayoutParams.WRAP_CONTENT));
        LinearLayout steps = new LinearLayout(context);
        steps.setOrientation(LinearLayout.HORIZONTAL);
        steps.setBackground(round(t.surface2, 10));
        sizeRow.addView(steps, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1));
        final int now = host.size();
        final int most = Math.max(1, Math.min(5, host.sizeMax()));   // steps too large for this screen are not offered
        for (int k = 1; k <= most; k++) {
            final int step = k;
            boolean selected = k == now;
            FrameLayout cell = new FrameLayout(context);
            if (selected) cell.setBackground(new InsetDrawable(round(t.acc, 8), px(2)));
            else cell.setBackground(ripple(0, 8));
            View dot = new View(context);
            GradientDrawable g = new GradientDrawable();
            g.setShape(GradientDrawable.OVAL);
            g.setColor(selected ? t.accInk : t.ink2);
            dot.setBackground(g);
            int size = 6 + 2 * (k - 1);
            cell.addView(dot, new FrameLayout.LayoutParams(px(size), px(size), Gravity.CENTER));
            cell.setClickable(true);
            cell.setContentDescription(Tx.t("B_SIZE_N", k));
            cell.setOnClickListener(v -> {
                v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
                dismiss(true);   // she changes size: the bubble would no longer be beside her
                host.setSize(step);
            });
            steps.addView(cell, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1));
        }
    }

    private void switchLook(FrameLayout track, View knob, boolean on) {
        track.setBackground(round(on ? t.acc : fade(t.ink3, 0.55f), Ui.R_PILL));
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(on ? t.accInk : t.surface);
        knob.setBackground(g);
        FrameLayout.LayoutParams kp = (FrameLayout.LayoutParams) knob.getLayoutParams();
        kp.leftMargin = px(on ? 12 : 2);
        knob.setLayoutParams(kp);
    }

    /* the press look: the item sinks a little while pressed */
    private boolean sink(View view, MotionEvent e) {
        if (still) return false;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                view.animate().scaleX(0.97f).scaleY(0.97f).setDuration(90).setInterpolator(new DecelerateInterpolator()).start();
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                view.animate().scaleX(1f).scaleY(1f).setDuration(160).setInterpolator(new OvershootInterpolator(2f)).start();
                break;
            default:
                break;
        }
        return false;   // the click and the ripple go on as usual
    }

    /* a tap: the ripple, the item sinks a little while pressed, a haptic tick, then the bubble closes and it runs */
    private void tappable(View v, final Runnable run) {
        v.setClickable(true);
        v.setHapticFeedbackEnabled(true);
        v.setOnTouchListener(this::sink);
        v.setOnClickListener(view -> {
            if (menuSlot != 0) {   // a tap elsewhere only closes a row's menu
                menuSlot = 0;
                renderRows();
                return;
            }
            view.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            sound(TONE_TAP);
            dismiss(true);
            run.run();
        });
    }

    /** the items in the PC's order (secretary.c open_bubble): 화면 녹화 only while its module is on (클립보드 보내기 is a button of 파일 보내기's card, ParcelActivity).
     *  The PC's 폰 찾기 item is PC-only: it rings this phone, so the phone has nothing to press (Handoff.startFind). */
    /* 말풍선 구성 (Kim 2026-12-05: "let user edit aimon's bubble chat except aimon menu and quit aimon"): the account's `bubble`,
       set on the web page (설정 → 말풍선 구성; server/Code.js BUBBLE_ITEMS_ has the format; secretary.c bubble_layout is the PC's
       parser, web.html bbParse the page's). The buttons in its order, a hidden one ('-') left out, one it does not list after
       the listed ones in the default order; `quick` is the quick settings row. page (이 페이지 추가), screen (다음 화면) and
       find (폰 찾기) are the PC's. 아이몬 메뉴 and 아이몬 종료 are not in it: always the last two, so the bubble keeps a way to
       the editor and a way out. A hidden 화면 녹화 still shows while a recording runs (녹화 중지), as on the PC. A word can end in
       `:k` (a letter that presses the button on a PC, 2026-12-06): the phone's bubble has no keyboard, so it reads past it, and
       skips `web:k` (아이몬 메뉴's PC letter, 2026-12-08) as an unknown word. */
    static final String[] ITEMS = {"page", "edit", "screen", "record", "feed", "file", "find", "note", "alarm", "dismiss", "quick"};

    /** every item of ITEMS in the layout's order; hidden gets the ones written with '-'. Unknown words and repeats are skipped. */
    static List<String> layoutOrder(String text, java.util.Set<String> hidden) {
        java.util.LinkedHashSet<String> order = new java.util.LinkedHashSet<>();
        List<String> known = java.util.Arrays.asList(ITEMS);
        if (text != null) {
            for (String word : text.split(",")) {
                String tok = word.trim();
                boolean minus = tok.startsWith("-");
                String id = (minus ? tok.substring(1) : tok).trim().toLowerCase(Locale.ROOT);
                int colon = id.indexOf(':');
                if (colon >= 0) id = id.substring(0, colon).trim();   // `id:k`: the PC's key for the button
                if (!known.contains(id) || order.contains(id)) continue;
                order.add(id);
                if (minus) hidden.add(id);
            }
        }
        order.addAll(known);   // the ones it does not list, in the default order (a set keeps the first place)
        return new ArrayList<>(order);
    }

    /** the buttons of this bubble in order, 아이몬 메뉴 and 아이몬 종료 last; quick[0]: the quick settings row shows */
    private static int[] kinds(String layout, boolean record, boolean recording, boolean note, boolean shortcuts, boolean alarm, boolean[] quick) {
        java.util.Set<String> hidden = new java.util.HashSet<>();
        ArrayList<Integer> k = new ArrayList<>();
        for (String id : layoutOrder(layout, hidden)) {
            boolean on = !hidden.contains(id);
            switch (id) {
                case "edit": if (on && shortcuts) k.add(EDIT); break;
                case "record": if ((on && record) || recording) k.add(RECORD); break;
                case "feed": if (on) k.add(FEED); break;
                case "file": if (on) k.add(PARCEL); break;
                case "page": if (on && shortcuts) k.add(PAGE); break;
                case "note": if (on && note) k.add(NOTE); break;
                case "alarm": if (on && alarm) k.add(ALARM); break;
                case "dismiss": if (on) k.add(DISMISS); break;
                case "quick": quick[0] = on; break;
                default: break;   // screen, find: the PC's
            }
        }
        k.add(WEB);
        k.add(EXIT);
        int[] out = new int[k.size()];
        for (int i = 0; i < out.length; i++) out[i] = k.get(i);
        return out;
    }

    private String label(int kind) {
        switch (kind) {
            case EDIT: return Tx.t("B_EDIT");
            case ROAM: return host.roaming() ? Tx.t("MENU_ROAM_OFF") : Tx.t("MENU_ROAM_ON");
            case RECORD: return host.recording() ? Tx.t("B_REC_STOP") : Tx.t("B_REC");
            case FEED: return Tx.t("B_FEED");
            case PARCEL: return Tx.t("B_PARCEL");
            case PAGE: return Tx.t("B_PAGE");
            case NOTE: return Tx.t("B_NOTE");
            case ALARM: return Tx.t("B_ALARM");
            case DISMISS: return Tx.t("B_DISMISS");
            case WEB: return Tx.t("B_WEB");
            case EXIT: return Tx.t("B_EXIT");
            default: return "";
        }
    }

    /* the web editor's avatar (web.html: the label's first character, hue from the label, hsl(hue 42% 44%)) */
    private static String letter(String label) {
        if (label == null || label.isEmpty()) return "?";
        return new String(Character.toChars(label.codePointAt(0))).toUpperCase();
    }

    static int avatarColour(String label) {
        int hue = 0;
        if (label != null) for (int k = 0; k < label.length(); k++) hue = (hue * 31 + label.charAt(k)) % 360;
        double s = 0.42, l = 0.44, c = (1 - Math.abs(2 * l - 1)) * s, h = hue / 60.0;
        double x = c * (1 - Math.abs(h % 2 - 1)), m = l - c / 2, r = 0, g = 0, b = 0;
        if (h < 1) { r = c; g = x; } else if (h < 2) { r = x; g = c; } else if (h < 3) { g = c; b = x; }
        else if (h < 4) { g = x; b = c; } else if (h < 5) { r = x; b = c; } else { r = c; b = x; }
        return 0xff000000 | (int) Math.round((r + m) * 255) << 16 | (int) Math.round((g + m) * 255) << 8 | (int) Math.round((b + m) * 255);
    }

    private static int fade(int colour, float k) {
        return Math.round((colour >>> 24) * k) << 24 | (colour & 0xffffff);
    }

    /** A label in a fixed box: a text wider than its box (English, Japanese, a large text size) shrinks, down to 66 %, before
     *  it is trimmed with an ellipsis; checked after each layout, so it needs no width up front. */
    private TextView fit(TextView v, float sp) {
        final float base = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, sp * ts, context.getResources().getDisplayMetrics());
        v.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            TextView tv = (TextView) view;
            int avail = right - left - tv.getPaddingLeft() - tv.getPaddingRight();
            if (avail <= 0) return;
            float cur = tv.getTextSize(), need = tv.getPaint().measureText(tv.getText().toString());
            if (need > avail + 1 && cur > base * 0.66f + 0.5f)
                tv.setTextSize(TypedValue.COMPLEX_UNIT_PX, Math.max(base * 0.66f, cur * (avail / need) * 0.98f));
        });
        return v;
    }

    private TextView text(String s, float size, int color, boolean bold) {
        TextView v = new TextView(context);
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_DIP, size * ts);   // the synced text size; the geometry stays, long labels trim
        v.setTextColor(color);
        v.setSingleLine(true);
        v.setEllipsize(TextUtils.TruncateAt.END);
        v.setIncludeFontPadding(false);
        if (bold) v.setTypeface(Typeface.DEFAULT_BOLD);
        return v;
    }

    private GradientDrawable round(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(px(Ui.role(radius)));
        return g;
    }

    private GradientDrawable outline(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(0);
        g.setStroke(Math.max(1, px(1)), color);
        g.setCornerRadius(px(Ui.role(radius)));
        return g;
    }

    /* a rounded fill (none for 0) with the accent ripple inside its corners */
    private Drawable ripple(int fill, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(t.ripple), fill == 0 ? null : round(fill, radius), round(0xffffffff, radius));
    }

    /* the card: a soft shadow, the 1 dp border and 20 dp corners (Ui.R_LG), the tail pointing at her, one outline */
    private final class Card extends LinearLayout {
        float tailY = 45;
        Runnable touched;                    // a note card: a touch starts its time again
        private float life = -1;             // a note card: the part of its time left (0-1); -1 = no line
        private final Paint bar = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean bubbleLeft;
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint border = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path outline = new Path();
        private final RectF arc = new RectF();

        Card(Context c) {
            super(c);
            setOrientation(VERTICAL);
            setWillNotDraw(false);
            setClipChildren(false);
            fill.setStyle(Paint.Style.FILL);
            border.setStyle(Paint.Style.STROKE);
            setSide(true);
        }

        /* Back closes the bubble (the app's targetSdk 34 has no predictive back opt-in, so the key arrives here);
           first what was typed, then a row's menu, as Esc on the PC */
        @Override public boolean dispatchKeyEvent(KeyEvent e) {
            if (e.getKeyCode() == KeyEvent.KEYCODE_BACK || e.getKeyCode() == KeyEvent.KEYCODE_ESCAPE) {
                if (e.getAction() == KeyEvent.ACTION_UP && !e.isCanceled()) {
                    if (search != null && search.getText().length() > 0) search.setText("");
                    else if (menuSlot != 0) { menuSlot = 0; renderRows(); }
                    else dismiss(true);
                }
                return true;
            }
            return super.dispatchKeyEvent(e);
        }

        @Override public boolean dispatchTouchEvent(MotionEvent e) {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN && touched != null) touched.run();
            return super.dispatchTouchEvent(e);
        }

        void setLife(float left) {
            life = left;
            invalidate();
        }

        void setSide(boolean leftOfHer) {
            bubbleLeft = leftOfHer;
            setPadding(px(ITEM_X), px(CARD_Y + 9), px(W - ITEM_X - ITEM_W), px(CARD_BOTTOM_PAD + SHADOW_PAD));
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            float l = px(CARD_X), top = px(CARD_Y), r = px(CARD_X + CARD_W), b = getHeight() - px(SHADOW_PAD);
            float rad = px(CARD_R), h = px(TAIL_HALF), n = px(TAIL_LEN);
            float y = Math.max(top + rad + h, Math.min(tailY * d, b - rad - h));
            outline.reset();
            outline.moveTo(l + rad, top);
            outline.lineTo(r - rad, top);
            arc.set(r - 2 * rad, top, r, top + 2 * rad);
            outline.arcTo(arc, 270, 90);
            if (bubbleLeft) {   // the tail on the right edge, its tip at her (secretary.c card_outline)
                outline.lineTo(r, y - h);
                outline.cubicTo(r + n * 0.38f, y - h * 0.58f, r + n * 0.78f, y - h * 0.2f, r + n, y);
                outline.cubicTo(r + n * 0.78f, y + h * 0.2f, r + n * 0.38f, y + h * 0.58f, r, y + h);
            }
            outline.lineTo(r, b - rad);
            arc.set(r - 2 * rad, b - 2 * rad, r, b);
            outline.arcTo(arc, 0, 90);
            outline.lineTo(l + rad, b);
            arc.set(l, b - 2 * rad, l + 2 * rad, b);
            outline.arcTo(arc, 90, 90);
            if (!bubbleLeft) {
                outline.lineTo(l, y + h);
                outline.cubicTo(l - n * 0.38f, y + h * 0.58f, l - n * 0.78f, y + h * 0.2f, l - n, y);
                outline.cubicTo(l - n * 0.78f, y - h * 0.2f, l - n * 0.38f, y - h * 0.58f, l, y - h);
            }
            outline.lineTo(l, top + rad);
            arc.set(l, top, l + 2 * rad, top + 2 * rad);
            outline.arcTo(arc, 180, 90);
            outline.close();
            fill.setColor(t.surface);
            fill.setShadowLayer(px(10), 0, px(4), t.shadow);
            canvas.drawPath(outline, fill);
            fill.clearShadowLayer();
            border.setColor(t.line);
            border.setStrokeWidth(Math.max(1, px(1)));
            canvas.drawPath(outline, border);
            if (life >= 0) {   // the time left of a note card: a thin accent line along the bottom edge (secretary.c draw_note)
                bar.setColor(t.acc);
                float x0 = px(ITEM_X + 6), y1 = b - px(4);
                canvas.drawRoundRect(x0, y1 - px(2), x0 + px(ITEM_W - 12) * life, y1, px(1), px(1), bar);
            }
        }
    }
}
