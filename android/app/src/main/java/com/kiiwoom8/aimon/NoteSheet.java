package com.kiiwoom8.aimon;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ValueAnimator;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.DecelerateInterpolator;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/* The bubble's 메모 on the phone (NoteActivity holds it; docs/ANDROID.md "메모"): a sheet that rises from the bottom of the screen
   in the bubble's look (PetBubble.themeOf: the accent, 말풍선 테마, light or dark; the account's text size). Top to bottom:
   a handle (drag it down to close), the title with how many are left and 닫기; the account's notes (open ones by time, no time
   last, then the done ones, as the server sorts them), each with a check circle that ticks it off or opens it again and its
   time in the accent colour (a passed one in the warning colour); at the bottom, as in a chat, the composer: the reminder chips
   (알림 없음, 30분 뒤, 1시간 뒤, 3시간 뒤, 내일 아침 9시, 시간 선택 with the system's time picker), the text (up to five lines,
   10000 characters, a count from 9900) and a round send button. A tap on a note puts it into the composer to change its text
   or time (its own time is the first chip), with 삭제 and 취소; a deleted note can come back for five seconds (실행 취소), and
   is sent only then. A new note keeps the sheet open, scrolls to itself and glows for a moment. 닫기, Back or the drag closes
   it (a tap beside it does not); what was typed and not sent is kept for the next time. This class draws and reports; NoteActivity
   makes the calls. */
final class NoteSheet extends FrameLayout {
    interface Listener {
        /** a new note (item null; kind 0 = 할 일, 1 = 메모장) or a change of item's text and / or time; due -1 = the time stays.
         *  choice names the chip. */
        void send(Notes.Item item, String text, long due, String choice, int kind);
        void toggle(Notes.Item item, boolean done);
        /** after the undo time, or at once when the sheet closes */
        void delete(Notes.Item item);
        /** a drag dropped item right after the note `after` of its list ("" = at the top) */
        void move(Notes.Item item, String after);
        /** item goes to the other list (kind 0 = 할 일, 1 = 메모장), last there */
        void moveTo(Notes.Item item, int kind);
        /** the system time picker; its answer comes back through picked() */
        void pickTime(int minuteOfDay);
        /** after the closing animation; draft = what was typed for a new note and not sent */
        void closed(String draft);
        /** 음성으로 적기: the phone's speech recognizer; what it heard comes back through heard() */
        void listen();
        /** a speech recognizer is on this phone (the mic button shows only then) */
        boolean canListen();
        /** 500 ms after the last keystroke: the draft and an edit in progress can be written down now */
        default void typing() {}
        /** a note with a pin and a colour (a server with feat >= 2); the five-argument send is the older form */
        default void send(Notes.Item item, String text, long due, String choice, int kind, int pin, int colour) {
            send(item, text, due, choice, kind);
        }
        /** a change with no composer: {text} (a checklist line ticked), {pin}, {c}, {arc: 1 / 0} */
        default void change(Notes.Item item, org.json.JSONObject patch) {}
        /** the archive (보관함) is to be read; the answer comes back through archiveLoaded() or archiveFailed() */
        default void loadArchive() {}
        /** a note's text goes to Google Keep (the share sheet of that app) */
        default void keep(String text) {}
        /** Google Keep is on this phone (the menu row shows only then) */
        default boolean canKeep() { return false; }
        /** 다시 시도 after a failed first read */
        default void retry() {}
    }

    private static final int OPEN_MS = 240, CLOSE_MS = 170, UNDO_MS = 5000, FLASH_MS = 1400,
            LIMIT_TODO = 10000, LIMIT_MEMO = 10000, COUNT_TODO = 9900, COUNT_MEMO = 9900;   // server NOTES_.TEXT (a to-do was 200
                                                                                            // until 2026-12-08)
    private static final String TAB_KEY = "noteTab";
    private static final int KEEP = -1;   // the chip of an edited note's own time

    private final Listener listener;
    private final PetBubble.Theme t;
    private final float d, ts;
    private final boolean still;
    private final ColorDrawable scrim;

    private final Sheet sheet;
    private final TextView count;
    private final MaxScroll scroll;
    private final LinearLayout rows;
    private final LinearLayout undoBar;
    private final ViewGroup editBar;
    private final LinearLayout chips;
    private final HorizontalScrollView chipScroll;
    private final TextView tabTodo, tabMemo, tabCal, toOther;
    private final boolean calOn;       // the account's `note_cal` module switch (the 달력 tab shows only while it is on)
    private final LinearLayout composer;
    private final View composerRule;
    private final TextView undoMsg;
    private MaxScroll calScroll;       // made the first time the 달력 tab is shown (its fields are not in the other tabs)
    private CalView calView;
    private Runnable calUndo;          // the undo bar belongs to a 달력 deletion
    private final TextView line;       // a problem, or the characters used near the limit
    private final EditText field;
    private final SendButton send;
    private final TextView mic;
    private final View titleRow;
    // 메모 extras: shown only from a server with feat >= 2 (Notes.feat())
    private final Wrap tools, palette;
    private final HorizontalScrollView strip;   // tools + colour dots as one row that scrolls sideways, when the window is too low for the wrapped rows
    private final LinearLayout stripRow;
    private boolean compact, tabsGone;   // tabsGone: the tab row is hidden while a note is edited in a window too low for it
    private View tabsRow;
    private int normalOthers = Integer.MAX_VALUE / 8;   // the sheet's height without the list, the last time the wrapped rows were measured
    private int sheetAvail, sheetFixed;   // the room the sheet had, and the part of it that is not the text field (applyFieldSize)
    private int stagePin, stageC;           // the composer's pin and colour: a new note's, or the edited note's until it is saved
    private boolean paletteOn;
    private String labelFilter = "";
    private final Set<String> unfolded = new HashSet<>();   // notes whose ticked lines are shown
    private boolean archiveView, arcFail;
    private List<Notes.Item> arcItems;      // the archive, null = being read
    private String arcSure = "";            // the archived note whose 삭제 waits for its second tap
    private Runnable arcUndo;
    private int enterAt = -1;               // a line break was typed here (a checklist goes on in the next line)
    private boolean editGuard;

    private List<Notes.Item> items;    // null = not read yet
    private boolean loadFailed;
    private Notes.Item editing;        // the note in the composer (a copy), null = a new note
    private String draft = "";         // the new note being typed while another one is edited
    private int chip = Notes.R_NONE, pick = -1;
    private Notes.Item deleting;       // gone from the list, sent when the undo time runs out
    private boolean busy, closing;
    private String problem = "";
    private Set<String> before;        // the ids before a new note went out, to find it in the answer
    private String flashId = "";
    private boolean leaving;             // the save under way is one made by leaving the edit: the old row does not flash
    private static final int REVEAL_MS = 900;   // long enough for the keyboard to come up
    private String revealId = "";        // the row to bring into view while the layout settles
    private long revealUntil;
    private boolean spoke;             // the text has dictated words: the mic stays beside send until the field is emptied
    private int tab;                   // 0 = 할 일, 1 = 메모장, 2 = 달력 (kept in the account's cache)
    // a drag in progress (long press on an open note): the row follows the finger, the others make room
    private List<View> openViews = new ArrayList<>();
    private List<Notes.Item> openItems = new ArrayList<>();
    private View dragView;
    private int dragFrom, dragTo, dragStartScroll;
    private float dragDownY, dragY, lastRawY;

    NoteSheet(Context c, Listener l) {
        super(c);
        listener = l;
        t = PetBubble.themeOf(c);
        ts = PetBubble.textScaleOf(c);
        d = getResources().getDisplayMetrics().density;
        still = Settings.Global.getFloat(c.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f;
        boolean dark = luminance(t.surface) < 0.5f;
        scrim = new ColorDrawable(dark ? 0x99000000 : 0x66000000);
        scrim.setAlpha(still ? 255 : 0);
        setBackground(scrim);
        // a tap beside the sheet keeps it, as on the PC (Kim 2026-12-08: the note UI stays when you click outside it); it only
        // takes the keyboard away, so the list under it shows whole
        setOnClickListener(v -> hideKeyboard());

        sheet = new Sheet(c);
        sheet.setOrientation(LinearLayout.VERTICAL);
        sheet.setClickable(true);           // a touch on the sheet never reaches the scrim
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(t.surface);
        float r = px(22);
        bg.setCornerRadii(new float[]{r, r, r, r, 0, 0, 0, 0});
        sheet.setBackground(bg);
        sheet.setElevation(px(16));
        LayoutParams slp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        slp.topMargin = px(40);
        addView(sheet, slp);

        // the handle and the title row; dragging here moves the sheet
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(LinearLayout.VERTICAL);
        View handle = new View(c);
        handle.setBackground(round(fade(t.ink3, 0.5f), 2));
        LinearLayout.LayoutParams hl = new LinearLayout.LayoutParams(px(36), px(4));
        hl.gravity = Gravity.CENTER_HORIZONTAL;
        hl.topMargin = px(8);
        head.addView(handle, hl);
        LinearLayout titleRow = new LinearLayout(c);
        this.titleRow = titleRow;
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        titleRow.setPadding(px(20), px(4), px(8), px(4));
        titleRow.addView(text(Tx.t("N_TITLE"), 18, t.ink, true));
        count = text("", 13, t.ink3, false);
        count.setSingleLine(false);
        count.setMaxLines(2);
        count.setPadding(px(8), px(2), px(4), 0);
        titleRow.addView(count, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        TextView close = text(Tx.t("B_CLOSE"), 14, t.ink2, false);
        close.setPadding(px(14), px(10), px(14), px(10));
        close.setBackground(ripple(0, 18));
        close.setMinHeight(px(44));
        close.setGravity(Gravity.CENTER);
        close.setOnClickListener(v -> close());
        titleRow.addView(close);
        head.addView(titleRow);
        calOn = Account.modules(c).optInt("note_cal", 1) != 0;
        int savedTab = Account.cache(c).getInt(TAB_KEY, 0);
        tab = savedTab == 1 ? 1 : savedTab == 2 && calOn ? 2 : 0;
        LinearLayout tabs = new LinearLayout(c);
        tabs.setOrientation(LinearLayout.HORIZONTAL);
        tabs.setBackground(round(t.surface2, 18));
        tabs.setPadding(px(3), px(3), px(3), px(3));
        tabTodo = text(Tx.t("NT_TAB_TODO"), 14, t.ink2, false);
        tabMemo = text(Tx.t("NT_TAB_MEMO"), 14, t.ink2, false);
        tabCal = text(Tx.t("NT_TAB_CAL"), 14, t.ink2, false);
        for (TextView tv : new TextView[]{tabTodo, tabMemo, tabCal}) {
            tv.setGravity(Gravity.CENTER);
            tv.setSingleLine(false);   // a tab's name wraps to a second line rather than being cut at a narrow width or a big text size
            tv.setMaxLines(2);
            tv.setPadding(px(6), px(8), px(6), px(8));
            tv.setMinHeight(px(44));
            tabs.addView(tv, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        }
        tabCal.setVisibility(calOn ? VISIBLE : GONE);
        tabTodo.setOnClickListener(v -> showTab(0));
        tabMemo.setOnClickListener(v -> showTab(1));
        tabCal.setOnClickListener(v -> showTab(2));
        LinearLayout.LayoutParams tbl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        tbl.setMargins(px(20), px(4), px(20), px(6));
        head.addView(tabs, tbl);
        tabsRow = tabs;
        head.setOnTouchListener(this::drag);
        sheet.addView(head, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        // the notes
        scroll = new MaxScroll(c);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        scroll.setVerticalScrollbarThumbDrawable(round(fade(t.ink3, 0.6f), 1.5f));
        rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, px(2), 0, px(8));
        scroll.addView(rows, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
        sheet.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        // 메모를 지웠어요 · 실행 취소
        undoBar = new LinearLayout(c);
        undoBar.setOrientation(LinearLayout.HORIZONTAL);
        undoBar.setGravity(Gravity.CENTER_VERTICAL);
        undoBar.setPadding(px(16), px(4), px(4), px(4));
        undoBar.setBackground(round(t.ink, 12));
        undoMsg = text(Tx.t("NT_DELETED"), 14, t.surface, false);
        undoMsg.setSingleLine(false);
        undoMsg.setMaxLines(3);
        undoBar.addView(undoMsg, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        TextView undo = text(Tx.t("NT_UNDO"), 14, t.surface, true);
        undo.setPadding(px(14), px(10), px(14), px(10));
        undo.setBackground(ripple(0, 10));
        undo.setOnClickListener(v -> undo());
        undoBar.addView(undo);
        undoBar.setVisibility(GONE);
        LinearLayout.LayoutParams ul = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        ul.setMargins(px(12), 0, px(12), px(8));
        sheet.addView(undoBar, ul);

        composerRule = new View(c);
        composerRule.setBackgroundColor(t.line);
        sheet.addView(composerRule, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, px(1))));

        // the composer
        composer = new LinearLayout(c);
        composer.setOrientation(LinearLayout.VERTICAL);
        composer.setPadding(px(12), px(8), px(12), px(12));
        // a row that wraps: with the 3 buttons in 일본어 or at the biggest text size they no longer fit in one line at 320 dp
        editBar = new Wrap(c, px(2));
        editBar.setPadding(px(8), 0, 0, px(2));
        TextView editLabel = text(Tx.t("NT_EDITING"), 13, t.acc, true);
        editLabel.setMinHeight(px(36));
        editLabel.setGravity(Gravity.CENTER_VERTICAL);
        editLabel.setPadding(0, 0, px(8), 0);
        editBar.addView(editLabel);
        TextView del = text(Tx.t("NT_DELETE"), 13, t.bad, true);
        del.setPadding(px(12), px(8), px(12), px(8));
        del.setBackground(ripple(0, 14));
        del.setOnClickListener(v -> deleteEditing());
        editBar.addView(del);
        toOther = text("", 13, t.acc, false);
        toOther.setPadding(px(12), px(8), px(12), px(8));
        toOther.setBackground(ripple(0, 14));
        toOther.setOnClickListener(v -> moveEditing());
        editBar.addView(toOther);
        TextView cancel = text(Tx.t("NT_CANCEL"), 13, t.ink2, false);
        cancel.setPadding(px(12), px(8), px(12), px(8));
        cancel.setBackground(ripple(0, 14));
        cancel.setOnClickListener(v -> stopEditing());
        editBar.addView(cancel);
        for (TextView b : new TextView[]{del, toOther, cancel}) {
            b.setMinHeight(px(44));
            b.setGravity(Gravity.CENTER);
        }
        editBar.setVisibility(GONE);
        composer.addView(editBar);

        chipScroll = new HorizontalScrollView(c);
        chipScroll.setHorizontalScrollBarEnabled(false);
        chipScroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        chips = new LinearLayout(c);
        chips.setOrientation(LinearLayout.HORIZONTAL);
        chipScroll.addView(chips);
        LinearLayout.LayoutParams cl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        cl.bottomMargin = px(8);
        composer.addView(chipScroll, cl);

        line = text("", 12.5f, t.ink3, false);
        line.setSingleLine(false);
        line.setMaxLines(3);
        line.setPadding(px(8), 0, px(8), px(6));
        line.setVisibility(GONE);
        composer.addView(line);

        tools = new Wrap(c, px(6));
        tools.setPadding(0, 0, 0, px(8));
        palette = new Wrap(c, px(8));
        palette.setPadding(px(4), 0, 0, px(10));
        composer.addView(tools, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        composer.addView(palette, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        stripRow = new LinearLayout(c);
        stripRow.setOrientation(LinearLayout.HORIZONTAL);
        stripRow.setGravity(Gravity.CENTER_VERTICAL);
        strip = new HorizontalScrollView(c);
        strip.setHorizontalScrollBarEnabled(false);
        strip.setOverScrollMode(View.OVER_SCROLL_NEVER);
        strip.setPadding(0, 0, 0, px(8));
        strip.addView(stripRow);
        strip.setVisibility(GONE);
        composer.addView(strip, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        LinearLayout input = new LinearLayout(c);
        input.setOrientation(LinearLayout.HORIZONTAL);
        input.setGravity(Gravity.BOTTOM);
        field = new EditText(c);
        field.setBackground(round(t.surface2, 22));
        field.setPadding(px(16), px(11), px(16), px(11));
        field.setTextSize(TypedValue.COMPLEX_UNIT_SP, Ui.T_BODY * ts);
        field.setTextColor(t.ink);
        field.setHintTextColor(t.ink3);
        field.setHighlightColor(t.accSoft);
        field.setHint(Tx.t("N_TEXT_HINT"));
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        field.setImeOptions(EditorInfo.IME_FLAG_NO_FULLSCREEN);
        field.setMinLines(1);
        field.setMaxLines(5);
        field.setVerticalScrollBarEnabled(true);   // a long text shows where it is: a view made in code has no scrollbar until
        field.setScrollbarFadingEnabled(false);    // this makes its cache, and no thumb until it is given one (API 29)
        field.setScrollBarStyle(View.SCROLLBARS_INSIDE_OVERLAY);
        field.setVerticalScrollbarThumbDrawable(round(fade(t.ink3, 0.6f), 1.5f));
        field.setOnFocusChangeListener((v, has) -> applyFieldSize());
        // the keyboard rising or falling changes the room the spread field may take
        addOnLayoutChangeListener((lv, l0, t0, r0, b0, ol0, ot0, or0, ob0) -> {
            if (b0 - t0 != ob0 - ot0) post(this::applyFieldSize);
        });
        field.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        GradientDrawable caret = new GradientDrawable();
        caret.setColor(t.acc);
        caret.setSize(Math.max(2, px(2)), px(20));
        field.setTextCursorDrawable(caret);
        field.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int n) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int n) {
                enterAt = !editGuard && tab == 1 && b == 0 && n == 1 && s.charAt(a) == '\n' && on() ? a + 1 : -1;
            }
            @Override public void afterTextChanged(Editable s) {
                if (enterAt >= 0) {   // Enter on a checklist line: the next line is one too (an empty one ends the list)
                    NoteStyle.Edit e = NoteStyle.afterEnter(s.toString(), enterAt);
                    enterAt = -1;
                    if (e != null) {
                        editGuard = true;
                        field.setText(e.text);
                        field.setSelection(e.start, e.end);
                        editGuard = false;
                    }
                }
                if (!problem.isEmpty() && !busy) problem = "";
                if (s.length() == 0) spoke = false;
                refreshSend();
                refreshLine();
                removeCallbacks(typingTick);
                postDelayed(typingTick, TYPING_MS);
            }
        });
        input.addView(field, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        field.setOnEditorActionListener((v, action, ev) -> {   // 할 일's Send key (applyInputMode)
            if (action == EditorInfo.IME_ACTION_SEND) { submit(); return true; }
            // a hardware keyboard's Enter comes as IME_NULL with its key events: in 할 일 it adds, as on the PC
            // (Shift+Enter and 메모장 leave it to the field)
            if (action != EditorInfo.IME_NULL || !sendKey || ev == null || ev.getKeyCode() != KeyEvent.KEYCODE_ENTER
                    || ev.isShiftPressed()) return false;
            if (ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0) submit();
            return true;   // the key-up too, so it adds no line
        });
        // 음성으로 적기 (Kim 2026-12-08: "it would be better to take note with voice either"): the system's recognizer writes
        // what is said at the caret; the system's own microphone emoji, as the bubble's pin
        mic = text("\uD83C\uDFA4", 18, t.ink2, false);
        mic.setGravity(Gravity.CENTER);
        mic.setBackground(round(t.surface2, 23));
        mic.setContentDescription(Tx.t("NT_VOICE"));
        mic.setClickable(true);
        mic.setOnClickListener(v -> {
            if (busy || closing) return;
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            listener.listen();
        });
        LinearLayout.LayoutParams ml = new LinearLayout.LayoutParams(px(46), px(46));
        ml.leftMargin = px(8);
        input.addView(mic, ml);
        send = new SendButton(c);
        send.setOnClickListener(v -> submit());
        LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(px(46), px(46));
        bl.leftMargin = px(8);
        input.addView(send, bl);
        composer.addView(input);
        sheet.addView(composer, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        applyTab();
        buildChips();
        buildTools();
        refreshSend();
        render();
        field.requestFocus();
    }

    /* ------------------------------------------------------------ the two lists */

    private int limit() { return tab == 1 ? LIMIT_MEMO : LIMIT_TODO; }

    /* The text field, as on the PC: one line while it is empty, one more for each line of text (it grows as the note gets longer,
       Kim 2026-12-10: "increasing box size when text gets longer rather than initial big box"), up to 5 lines (메모장 8) while it
       waits; while it has the caret up to about 45 % of the room above the keyboard, so a long note can be read while it is
       written (Kim 2026-12-09: "if sight is too shallow too inconvenient"); past that it scrolls, with its scrollbar. */
    private void applyFieldSize() {
        applyTitle();
        int base = tab == 1 ? 8 : 5, min = 1, max = base;
        if (field.hasFocus()) {
            int room = getHeight() > 0 ? getHeight() : getResources().getDisplayMetrics().heightPixels;
            int lh = Math.max(1, field.getLineHeight());
            max = Math.max(base, room * 45 / 100 / lh);
        }
        if (sheetAvail > 0 && sheetAvail < Integer.MAX_VALUE / 16) {   // never more lines than the room left by the head, tools and palette
            int lh = Math.max(1, field.getLineHeight());
            int free = sheetAvail - sheetFixed - field.getCompoundPaddingTop() - field.getCompoundPaddingBottom();
            max = Math.max(min, Math.min(max, free / lh));
        }
        if (field.getMinLines() != min) field.setMinLines(min);
        if (field.getMaxLines() != max) field.setMaxLines(max);
    }

    /* The title row (N_TITLE, the count, 닫기) goes while the keyboard is up, so the lists and the field have the room; the handle
       (drag to close) and the tabs stay. The keyboard is up when the sheet's window is much shorter than the screen. */
    private void applyTitle() {
        int room = getHeight(), screen = getResources().getDisplayMetrics().heightPixels;
        boolean typing = field.hasFocus() || (tab == 2 && calView != null && calView.hasCaret());
        titleRow.setVisibility(typing && room > 0 && room < screen * 0.8f ? GONE : VISIBLE);
    }

    /* The button slot beside the field (46 dp): the mic while there is nothing to send (only on a phone with a recognizer),
       the send button once there is text or a note is being edited (the mic stays beside it after dictation, `spoke`); the time chips show with it, or once a time was chosen. */
    private void applySlot() {
        boolean text = editing != null || !field.getText().toString().trim().isEmpty();
        boolean can = listener.canListen();
        mic.setVisibility(can && (!text || spoke) ? VISIBLE : GONE);   // a second burst of dictation needs the mic beside send
        send.setVisibility(text || !can ? VISIBLE : GONE);
        chipScroll.setVisibility(tab == 1 || !(text || chip != Notes.R_NONE) ? GONE : VISIBLE);
    }

    /* the tab's look and what depends on it: a memo has no reminder chips, a longer and taller text field, a counter from 900 */
    private void applyTab() {
        for (int i = 0; i < 3; i++) {
            TextView tv = i == 0 ? tabTodo : i == 1 ? tabMemo : tabCal;
            boolean on = i == tab;
            tv.setTextColor(on ? t.acc : t.ink2);   // the thumb is surface 3 (raised in light), never a filled accent
            tv.setTypeface(Typeface.create("sans-serif-medium", on ? Typeface.BOLD : Typeface.NORMAL));
            tv.setBackground(on ? round(t.surface3, 15) : null);
            tv.setElevation(on && !dark() ? px(1.5f) : 0);
        }
        toOther.setText(tab == 0 ? Tx.t("NT_TO_MEMO") : Tx.t("NT_TO_TODO"));
        applyPane();
        applySlot();
        field.setFilters(new InputFilter[]{new InputFilter.LengthFilter(limit())});
        applyFieldSize();
        applyInputMode();
        refreshLine();
        buildTools();
    }

    /* the 달력 tab has its own scroll view and no composer (its one-line add is part of it); it is made when first shown */
    private void applyPane() {
        boolean cal = tab == 2;
        if (cal) ensureCal();
        scroll.setVisibility(cal ? GONE : VISIBLE);
        composer.setVisibility(cal || archiveView ? GONE : VISIBLE);
        composerRule.setVisibility(cal || archiveView ? GONE : VISIBLE);
        if (calScroll != null) calScroll.setVisibility(cal ? VISIBLE : GONE);
        if (calView != null) { if (cal) calView.show(); else calView.hide(); }
    }

    private void ensureCal() {
        if (calScroll != null) return;
        Context c = getContext();
        calScroll = new MaxScroll(c);
        calScroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        calScroll.setVerticalScrollbarThumbDrawable(round(fade(t.ink3, 0.6f), 1.5f));
        calView = new CalView(c, new CalView.Host() {
            @Override public List<Notes.Item> notes() {
                List<Notes.Item> out = new ArrayList<>();
                if (items != null) for (Notes.Item it : items) if (deleting == null || !deleting.id.equals(it.id)) out.add(it);
                return out;
            }
            @Override public void tick(Notes.Item it) { toggle(it); }
            @Override public void undo(String text, Runnable run) {
                flushDelete();
                calUndo = run;
                undoMsg.setText(text);
                undoBar.setVisibility(VISIBLE);
            }
            @Override public void hideUndo() { if (calUndo != null) { calUndo = null; undoBar.setVisibility(GONE); undoMsg.setText(Tx.t("NT_DELETED")); } }
            @Override public void typing() { applyTitle(); listener.typing(); }
        });
        calScroll.addView(calView, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
        sheet.addView(calScroll, sheet.indexOfChild(scroll) + 1,
                new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
    }

    /* 할 일: the keyboard's action key is Send and adds it, as Enter does on the PC (미나미's audit: the multi-line keyboard had
       no way to save but the button); a to-do written with line breaks elsewhere is edited with Enter as a line break.
       메모장: Enter breaks the line, the send button saves. The field stays several lines tall either way (setRawInputType
       only changes what the keyboard is told). */
    private boolean sendKey;   // Enter adds (할 일), rather than breaking the line

    private void applyInputMode() {
        boolean lines = tab == 1 || (editing != null && editing.text.indexOf('\n') >= 0);
        sendKey = !lines;
        int type = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | (lines ? InputType.TYPE_TEXT_FLAG_MULTI_LINE : 0);
        int ime = EditorInfo.IME_FLAG_NO_FULLSCREEN | (lines ? EditorInfo.IME_ACTION_NONE : EditorInfo.IME_ACTION_SEND);
        if (field.getInputType() == type && field.getImeOptions() == ime) return;
        field.setRawInputType(type);
        field.setImeOptions(ime);
        InputMethodManager imm = getContext().getSystemService(InputMethodManager.class);
        if (imm != null && field.hasFocus()) imm.restartInput(field);
    }

    /** what the recognizer heard (NoteActivity.listen): at the caret, a space before it when it follows a word */
    void heard(String words) {
        if (words == null || words.trim().isEmpty() || closing) return;
        Editable e = field.getText();
        int at = Math.max(0, Math.min(field.getSelectionEnd(), e.length()));
        String w = words.trim();
        if (at > 0 && !Character.isWhitespace(e.charAt(at - 1))) w = " " + w;
        spoke = true;
        e.insert(at, w);   // the length filter keeps it within the list's limit
        field.setSelection(Math.min(field.length(), at + w.length()));
        showKeyboard();
    }

    /** the note being changed with its text changed (null: none, or only opened): the activity keeps it when the user
     *  leaves, with editingText() */
    String editingId() { return editing == null || editingText().equals(editing.text) ? null : editing.id; }
    String editingText() { return editing == null ? null : field.getText().toString(); }

    private String resumeId, resumeText;   // a change to bring back once the list is known (resumeEditing before setItems)

    /** back to a change left unsaved when the user left (home, another app): that note in the composer with the text it had.
     *  A note gone meanwhile leaves its text as a new note, as when it goes during an edit (failed). */
    void resumeEditing(String id, String text) {
        if (id == null || text == null || closing) return;
        if (items == null) { resumeId = id; resumeText = text; return; }
        resumeId = resumeText = null;
        for (Notes.Item it : items) {
            if (!it.id.equals(id)) continue;
            if (it.k != tab) showTab(it.k);
            startEditing(it);
            if (editing != null) {
                field.setText(text);
                field.setSelection(field.length());
            }
            return;
        }
        if (editing == null && field.length() == 0) {
            field.setText(text);
            field.setSelection(field.length());
        }
    }

    /** the tab of 할 일 (0), 메모장 (1) or 달력 (2, while the module is on); the last one is kept */
    void showTab(int k) {
        k = k == 1 ? 1 : k == 2 && calOn ? 2 : 0;
        if (k == tab || closing) return;
        commitEditing();
        if (editing != null || tab == 2 && calView != null && !calView.commit()) return;
        archiveView = false;
        hideKeyboard();
        tab = k;
        Account.cache(getContext()).edit().putInt(TAB_KEY, tab).apply();
        applyTab();
        buildChips();
        render();
    }

    /** a reminder opens the 달력 tab on that day (nothing happens while the module is off: the tab is not there) */
    void openCalendar(String day) {
        showTab(2);
        if (tab == 2 && calView != null) calView.openDay(day);
    }

    /* the edited note goes to the other list, with what was changed in the composer */
    private void moveEditing() {
        if (editing == null || busy) return;
        Notes.Item it = editing;
        commitEditing();
        if (editing != null) return;
        listener.moveTo(it.copy(), 1 - it.k);
        reload();
    }

    /* ------------------------------------------------------------ what the activity tells it */

    /** the last list this account saw (Notes.remember, kept on the phone) with the changes waiting in the NoteOutbox on top; the
     *  activity calls it at the start and whenever a new list or a waiting change comes */
    void reload() {
        List<Notes.Item> list = NoteOutbox.shown(getContext());
        if (list != null) setItems(list);
    }

    void setItems(List<Notes.Item> list) {
        if (before != null) {   // the note that just went out: scroll to it and let it glow
            for (Notes.Item it : list) if (!before.contains(it.id)) { flashId = it.id; break; }
            if (!flashId.isEmpty()) before = null;
        }
        items = list;
        loadFailed = false;
        render();
        if (resumeId != null) resumeEditing(resumeId, resumeText);
    }

    /** the first read failed and nothing was known before: say so (a new note can still be written) */
    void loadFailed() {
        if (items != null) return;
        loadFailed = true;
        render();
    }

    /** what was typed for a new note and not sent (the activity keeps it when the user leaves) */
    String draftNow() {
        return editing != null ? draft : field.getText().toString();
    }

    /** the account's draft replaces what is in the field (the activity decides that nothing typed is lost) */
    void replaceDraft(String s) {
        if (editing != null) { draft = s; return; }
        field.setText(s);
        field.setSelection(field.length());
    }

    /** the list the composer writes for: 0 = 할 일, 1 = 메모장 */
    int kindNow() {
        return Math.min(tab, 1);
    }

    /** a text shared to 아이몬 메모: in the field after what was typed before (a blank line between), the caret at its end; not saved */
    void putShared(String shared) {
        if (shared == null || shared.isEmpty() || editing != null) return;
        String old = field.getText().toString();
        field.setText(old.trim().isEmpty() ? shared : old.replaceAll("\\s+$", "") + "\n\n" + shared);
        field.setSelection(field.length());
    }

    void setDraft(String s) {
        if (s == null || s.isEmpty() || editing != null) return;
        field.setText(s);
        field.setSelection(field.length());
    }

    /** the change is saved (on the phone; it is sent when it can); the list drawn includes it */
    void sent() {
        busy = false;
        if (editing != null) {
            if (!leaving) flashId = editing.id;
            editing = null;
            editBar.setVisibility(GONE);
            field.setText(draft);
            draft = "";
        } else field.setText("");
        field.setSelection(field.length());
        chip = Notes.R_NONE;
        pick = -1;
        problem = "";
        stagePin = stageC = 0;
        paletteOn = false;
        buildChips();
        buildTools();
        refreshSend();
        refreshLine();
        send.performHapticFeedback(Build.VERSION.SDK_INT >= 30 ? HapticFeedbackConstants.CONFIRM : HapticFeedbackConstants.KEYBOARD_TAP);
        List<Notes.Item> list = NoteOutbox.shown(getContext());
        if (list != null) setItems(list);   // drawn once: a second draw would replace the row being shown
        else render();
    }

    /** a call failed: why, kept until the text changes. gone = the edited note was deleted elsewhere: the text stays as a new note. */
    void failed(String why, boolean gone) {
        busy = false;
        before = null;
        if (gone && editing != null) {
            editing = null;
            editBar.setVisibility(GONE);
            applyInputMode();   // a to-do with line breaks left Enter as a line break
            draft = "";
            chip = Notes.R_NONE;
            stagePin = stageC = 0;
            paletteOn = false;
            buildChips();
            buildTools();
        }
        problem = why == null ? "" : why;
        refreshSend();
        refreshLine();
        render();
    }

    /** the time picker's answer */
    void picked(int minuteOfDay) {
        pick = Math.max(0, Math.min(1439, minuteOfDay));
        chip = Notes.R_PICK;
        buildChips();
        refreshSend();
        showKeyboard();
    }

    /** Back: leaves the edit first, then closes */
    void back() {
        if (tab == 2 && calView != null && calView.back()) return;
        if (archiveView) { closeArchive(); return; }
        if (editing != null) commitEditing();
        else close();
    }

    /** rises from the bottom (none while Android's animations are off) */
    void open() {
        if (still) return;
        getViewTreeObserver().addOnPreDrawListener(new ViewTreeObserver.OnPreDrawListener() {
            @Override public boolean onPreDraw() {
                getViewTreeObserver().removeOnPreDrawListener(this);
                sheet.setTranslationY(sheet.getHeight());
                sheet.animate().translationY(0).setDuration(OPEN_MS).setInterpolator(new DecelerateInterpolator(2.2f)).start();
                fadeScrim(255, OPEN_MS);
                return true;
            }
        });
    }

    void close() {
        if (closing) return;
        commitEditing();
        if (tab == 2 && calView != null && !calView.commit()) return;   // an event with no title: it stays open
        closing = true;
        flushDelete();
        hideKeyboard();
        final String keep = editing != null ? draft : field.getText().toString();
        if (still || sheet.getHeight() == 0 || !isAttachedToWindow()) { listener.closed(keep); return; }
        fadeScrim(0, CLOSE_MS);
        sheet.animate().translationY(sheet.getHeight()).setDuration(CLOSE_MS).setInterpolator(new AccelerateInterpolator(1.6f))
                .setListener(new AnimatorListenerAdapter() {
                    @Override public void onAnimationEnd(Animator a) { listener.closed(keep); }
                }).start();
    }

    /** the deletion waiting for its undo time goes now (the sheet closes, the activity stops, another note is deleted) */
    void flushDelete() {
        if (calView != null) calView.flush();
        removeCallbacks(undoEnd);
        if (deleting == null) return;
        Notes.Item it = deleting;
        deleting = null;
        undoBar.setVisibility(GONE);
        listener.delete(it);
    }

    /* ------------------------------------------------------------ the user's actions */

    private void submit() {
        if (busy || tab == 2) return;
        String text = field.getText().toString().trim();
        if (text.isEmpty()) { showKeyboard(); return; }
        long due;
        String choice;
        if (tab == 1) {   // a memo has no time
            due = editing != null ? -1 : 0;
            choice = "keep";
        } else if (editing != null && (chip == KEEP || (chip == Notes.R_NONE && editing.due == 0))) {
            due = -1;
            choice = "keep";
        } else {
            due = Notes.chipDue(chip, pick, System.currentTimeMillis());
            choice = chip == Notes.R_PICK ? "p" + pick : "c" + chip;
        }
        int pin = on() ? stagePin : editing != null ? editing.pin : 0, col = on() ? stageC : editing != null ? editing.c : 0;
        if (editing != null && due == -1 && text.equals(editing.text) && pin == editing.pin && col == editing.c) { stopEditing(); return; }   // nothing changed
        busy = true;
        problem = "";
        refreshSend();
        refreshLine();
        if (editing == null) before = ids();
        listener.send(editing == null ? null : editing.copy(), text, due, choice, tab, pin, col);
    }

    private void toggle(Notes.Item it) {
        if (closing) return;
        boolean done = it.done == 0;
        it.done = done ? Notes.serverNow() : 0;   // drawn at once; the answer brings the server's order
        send.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
        render();
        listener.toggle(it.copy(), done);
    }

    /* leaving an edit (another note, its own row again, a tab, 보관함, Back, closing the sheet, 메모장으로, 보관) saves what was
       changed; an emptied text saves nothing. 취소 is the only way to drop a change. */
    private void commitEditing() {
        if (editing == null || busy) return;
        if (field.getText().toString().trim().isEmpty()) { stopEditing(); return; }
        leaving = true;
        submit();
        leaving = false;
    }

    /** a tap on a note: into the composer (a second tap on it saves and leaves; 취소 leaves without saving) */
    void startEditing(Notes.Item it) {
        if (busy || closing) return;
        if (editing != null) {
            boolean same = editing.id.equals(it.id);
            commitEditing();
            if (same || editing != null) return;
        }
        draft = field.getText().toString();
        editing = it.copy();
        chip = it.due > 0 ? KEEP : Notes.R_NONE;
        pick = -1;
        problem = "";
        stagePin = it.pin;
        stageC = it.c;
        paletteOn = false;
        field.setText(it.text);
        field.setSelection(field.length());
        editBar.setVisibility(VISIBLE);
        applyInputMode();
        buildChips();
        buildTools();
        refreshSend();
        refreshLine();
        reveal(editing.id);
        render();
        showKeyboard();
    }

    private void stopEditing() {
        if (editing == null) return;
        editing = null;
        editBar.setVisibility(GONE);
        applyInputMode();
        field.setText(draft);
        field.setSelection(field.length());
        draft = "";
        chip = Notes.R_NONE;
        pick = -1;
        problem = "";
        stagePin = stageC = 0;
        paletteOn = false;
        buildChips();
        buildTools();
        refreshSend();
        refreshLine();
        render();
    }

    private void deleteEditing() {
        if (editing == null || busy) return;
        Notes.Item it = editing;
        stopEditing();
        flushDelete();
        deleting = it;
        undoBar.setVisibility(VISIBLE);
        postDelayed(undoEnd, UNDO_MS);
        render();
    }

    private final Runnable undoEnd = this::flushDelete;
    private static final int TYPING_MS = 500;
    private final Runnable typingTick = new Runnable() { @Override public void run() { listener.typing(); } };

    private void undo() {
        if (calUndo != null) { Runnable r = calUndo; calUndo = null; undoBar.setVisibility(GONE); undoMsg.setText(Tx.t("NT_DELETED")); r.run(); return; }
        removeCallbacks(undoEnd);
        if (deleting == null) return;
        flashId = deleting.id;
        deleting = null;
        undoBar.setVisibility(GONE);
        render();
    }

    /* ------------------------------------------------------------ drawing */

    private void render() {
        cancelDrag();
        if (tab == 2) {   // the 달력 tab draws itself; the to-dos with a time show on their days
            count.setText("");
            if (calView != null) calView.notesChanged();
            return;
        }
        if (archiveView) { renderArchive(); return; }
        rows.removeAllViews();
        openViews = new ArrayList<>();
        openItems = new ArrayList<>();
        Context c = getContext();
        if (items == null) {
            View m = message(loadFailed ? Tx.t("NT_LOAD_FAIL") : Tx.t("NT_LOADING"), null);
            if (loadFailed) {
                TextView again = text(Tx.t("M_RETRY"), 14, t.acc, true);
                again.setGravity(Gravity.CENTER);
                again.setMinHeight(px(44));
                again.setMinWidth(px(88));
                again.setBackground(ripple(0, 18));
                again.setOnClickListener(v -> { loadFailed = false; render(); listener.retry(); });
                ((LinearLayout) m).addView(again, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT));
            }
            rows.addView(m);
            count.setText("");
            return;
        }
        long now = Notes.serverNow();
        int open = 0, shown = 0;
        boolean doneHead = false, any = false, prevColour = false;
        View flash = null;
        if (on()) {   // the labels of this list, as chips that filter it
            List<String> labels = labelsOfTab();
            boolean known = false;
            for (String l : labels) if (l.equalsIgnoreCase(labelFilter)) known = true;
            if (!known) labelFilter = "";
            if (!labels.isEmpty()) rows.addView(labelBar(labels));
        } else labelFilter = "";
        for (Notes.Item it : items) {
            if (it.k != tab) continue;
            if (deleting != null && deleting.id.equals(it.id)) continue;
            if (!labelFilter.isEmpty() && !NoteStyle.hasLabel(it.text, labelFilter)) continue;
            if (it.done == 0) open++;
            else if (!doneHead) {
                doneHead = true;
                if (shown > 0) {
                    TextView h = text(Tx.t("N_DONE"), 12.5f, t.ink3, true);
                    h.setPadding(px(20), px(14), px(20), px(4));
                    rows.addView(h);
                    shown = 0;   // no rule under the heading
                }
            }
            boolean colour = fillOf(it) != 0;
            if (shown > 0 && !colour && !prevColour) {
                View rule = new View(c);
                rule.setBackgroundColor(t.line);
                LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, px(1)));
                rl.leftMargin = px(56);
                rl.rightMargin = px(16);
                rows.addView(rule, rl);
            }
            View r = row(it, now);
            LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            if (colour) rp.setMargins(px(10), px(3), px(10), px(3));
            r.setTag("n:" + it.id);
            rows.addView(r, rp);
            prevColour = colour;
            any = true;
            if (it.done == 0) { openViews.add(r); openItems.add(it); }
            shown++;
            if (it.id.equals(flashId)) flash = r;
        }
        if (!any) {
            rows.addView(tab == 1 ? empty(Tx.t("NT_MEMO_EMPTY"), Tx.t("NT_MEMO_EMPTY_HINT")) : empty(Tx.t("NT_EMPTY"), Tx.t("NT_EMPTY_HINT")));
            count.setText("");
        } else if (tab == 1) count.setText(Tx.t("NT_MEMO_COUNT", open));
        else count.setText(open > 0 ? Tx.t("NT_LEFT", open) : Tx.t("NT_ALL_DONE"));
        if (on() && Notes.arcCount() > 0) {   // 보관함
            TextView a = text(Tx.t("NT_ARC_OPEN", Notes.arcCount()), 14, t.ink2, true);
            a.setPadding(px(20), px(14), px(20), px(14));
            a.setBackground(ripple(0, 0));
            a.setOnClickListener(v -> openArchive());
            rows.addView(a);
        }
        if (flash != null) {
            reveal(flashId);
            flashId = "";
            final View f = flash;
            GradientDrawable glow = round(t.accSoft, 0);
            f.setBackground(glow);
            ValueAnimator a = ValueAnimator.ofInt(255, 0);
            a.setDuration(still ? 0 : FLASH_MS);
            a.addUpdateListener(v -> glow.setAlpha((int) v.getAnimatedValue()));
            a.start();
        }
    }

    private void reveal(String id) {
        revealId = id;
        revealUntil = SystemClock.uptimeMillis() + REVEAL_MS;
    }

    /* after each layout for a moment: the row being edited, or just saved, is whole in view (no move when it already is) */
    private void revealNow() {
        if (revealId.isEmpty()) return;
        if (SystemClock.uptimeMillis() > revealUntil) { revealId = ""; return; }
        View r = rows.findViewWithTag("n:" + revealId);
        if (r == null || r.getHeight() == 0 || scroll.getHeight() == 0) return;
        int y = revealY(scroll.getScrollY(), scroll.getHeight(), r.getTop(), r.getBottom(), px(8));
        if (y != scroll.getScrollY()) scroll.scrollTo(0, y);
    }

    /* the least scroll that shows top..bottom in a view of height h at y; a row taller than the view shows its top */
    static int revealY(int y, int h, int top, int bottom, int gap) {
        if (top < y) return Math.max(0, top - gap);
        if (bottom > y + h) return Math.max(0, Math.min(top - gap, bottom + gap - h));
        return y;
    }

    private View row(Notes.Item it, long now) {
        Context c = getContext();
        boolean memo = it.k == 1;
        boolean done = it.done != 0, late = !done && it.due > 0 && it.due <= now;
        boolean edited = editing != null && editing.id.equals(it.id);
        int fill = fillOf(it);   // a colour (feat >= 2): the note is a card of that colour, its text in the ink that reads on it
        int ink = fill != 0 ? NoteStyle.inkOn(fill) : t.ink;
        int dim = fill != 0 ? NoteStyle.mute(ink, fill) : t.ink3;
        int accent = fill != 0 ? NoteStyle.accentOn(t.acc, fill, ink) : t.acc;
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setPadding(px(memo ? 20 : 6), 0, px(6), 0);
        r.setMinimumHeight(px(52));
        r.setBackground(ripple(edited ? t.accSoft : fill, fill != 0 ? 14 : 0));
        if (!memo) {
            Check check = new Check(c, done, dim);
            check.setContentDescription(done ? Tx.t("NT_REOPEN") : Tx.t("N_DONE"));
            check.setOnClickListener(v -> toggle(it));
            r.addView(check, new LinearLayout.LayoutParams(px(46), px(46)));
        }
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(px(memo ? 0 : 4), px(13), 0, px(12));
        if (on() && it.pin == 1 && !done) {
            TextView pn = text("", 11.5f, dim, false);
            pn.setText(withPin(Tx.t("NT_PINNED"), dim, 11.5f));
            pn.setPadding(0, 0, 0, px(3));
            body.addView(pn);
        }
        if (on() && hasCheckLine(it.text)) addChecklist(body, it, done ? dim : ink, dim, accent, memo);
        else {
            TextView tx = text(it.text, 15, done ? dim : ink, false);
            tx.setSingleLine(false);
            tx.setMaxLines(memo ? 12 : 8);
            tx.setLineSpacing(px(2), 1f);
            tx.setText(styled(it.text, accent));
            if (done) tx.setPaintFlags(tx.getPaintFlags() | Paint.STRIKE_THRU_TEXT_FLAG);
            body.addView(tx);
        }
        if (it.due > 0 && !memo) {
            String when = Notes.when(it.due, System.currentTimeMillis());
            TextView w = text(late ? Tx.t("NT_LATE", when) : when, 12.5f, done ? dim : late ? (fill != 0 ? ink : t.bad) : accent, !done);
            w.setPadding(0, px(5), 0, 0);
            body.addView(w);
        }
        if (it.pending) {   // not on the server yet: saved on this phone, sent when it can
            TextView w = text(Tx.t("NT_PENDING"), 11.5f, dim, false);
            w.setPadding(0, px(it.due > 0 ? 2 : 5), 0, 0);
            body.addView(w);
        }
        r.addView(body, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        r.addView(copyButton(it, dim), new LinearLayout.LayoutParams(px(44), px(44)));
        r.setOnClickListener(v -> startEditing(it));
        if (!done) {   // a long press lifts an open note: drag it to its new place
            r.setOnLongClickListener(v -> startDrag(v));
            r.setOnTouchListener((v, e) -> {
                lastRawY = e.getRawY();
                return dragView == v && dragTouch(e);
            });
        }
        return r;
    }

    /* ------------------------------------------------------------ 메모 extras (a server with feat >= 2) */

    private boolean on() { return Notes.feat() >= 2; }

    private boolean dark() { return luminance(t.surface) < 0.5f; }

    private int fillOf(Notes.Item it) { return on() ? NoteStyle.tint(it.c, dark(), t.surface) : 0; }

    private static boolean hasCheckLine(String text) {
        for (String l : text.split("\n", -1)) if (NoteStyle.isCheck(l)) return true;
        return false;
    }

    /* `s` with its #labels in the accent and bold */
    private CharSequence styled(String s, int accent) {
        if (!on()) return s;
        List<int[]> spans = NoteStyle.labelSpans(s);
        if (spans.isEmpty()) return s;
        SpannableString ss = new SpannableString(s);
        for (int[] a : spans) {
            ss.setSpan(new ForegroundColorSpan(accent), a[0], a[1], Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            ss.setSpan(new StyleSpan(Typeface.BOLD), a[0], a[1], Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        return ss;
    }

    private List<String> labelsOfTab() {
        List<String> out = new ArrayList<>();
        if (items == null) return out;
        for (Notes.Item it : items) {
            if (it.k != tab) continue;
            for (String l : NoteStyle.labels(it.text)) {
                boolean have = false;
                for (String o : out) if (o.equalsIgnoreCase(l)) have = true;
                if (!have) out.add(l);
            }
        }
        return out;
    }

    private View labelBar(List<String> labels) {
        Wrap w = new Wrap(getContext(), px(6));
        w.setPadding(px(16), 0, px(16), 0);
        for (String l : labels) {
            boolean sel = l.equalsIgnoreCase(labelFilter);
            TextView v = text("#" + l, 13, sel ? t.accInk : t.ink2, sel);
            v.setGravity(Gravity.CENTER);
            tall(v, ripple(sel ? t.acc : t.surface2, 16), 12, 5);
            v.setOnClickListener(x -> { labelFilter = sel ? "" : l; render(); });
            w.addView(v);
        }
        return w;
    }

    /* a checklist note: one line per row, a tap on its box ticks it (sent as the whole text); from three ticked lines they fold
       under "완료 n개 보기" */
    private void addChecklist(LinearLayout body, Notes.Item it, int ink, int dim, int accent, boolean memo) {
        Context c = getContext();
        String[] lines = it.text.split("\n", -1);
        int[] pr = NoteStyle.progress(it.text);
        boolean fold = pr[0] >= 3 && !unfolded.contains(it.id);
        int cap = memo ? 12 : 8, n = 0, hidden = 0;
        for (int i = 0; i < lines.length; i++) {
            String ln = lines[i];
            boolean chk = NoteStyle.isCheck(ln), ck = chk && NoteStyle.checked(ln);
            if (ck && fold) { hidden++; continue; }
            if (!chk && ln.trim().isEmpty()) {
                if (n > 0) body.addView(new View(c), new LinearLayout.LayoutParams(1, px(5)));
                continue;
            }
            if (n >= cap) {
                body.addView(text("\u2026", 15, dim, false));
                break;
            }
            n++;
            if (!chk) {
                TextView tv = text(ln, 15, ink, false);
                tv.setSingleLine(false);
                tv.setLineSpacing(px(2), 1f);
                tv.setText(styled(ln, accent));
                body.addView(tv);
                continue;
            }
            final int idx = i;
            LinearLayout lr = new LinearLayout(c);
            lr.setOrientation(LinearLayout.HORIZONTAL);
            Box box = new Box(c, ck, ck ? dim : ink, accent);
            box.setContentDescription(Tx.t("NT_LIST_ITEM", NoteStyle.checkText(ln)));
            box.setOnClickListener(v -> tickLine(it, idx));
            lr.addView(box, new LinearLayout.LayoutParams(px(30), px(30)));
            TextView tv = text(NoteStyle.checkText(ln), 15, ck ? dim : ink, false);
            tv.setSingleLine(false);
            tv.setLineSpacing(px(2), 1f);
            tv.setText(styled(NoteStyle.checkText(ln), accent));
            tv.setPadding(0, px(3), 0, 0);
            if (ck) tv.setPaintFlags(tv.getPaintFlags() | Paint.STRIKE_THRU_TEXT_FLAG);
            lr.addView(tv, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
            body.addView(lr);
        }
        if (pr[1] > 0) {
            boolean fold2 = hidden > 0, unfold = pr[0] >= 3 && unfolded.contains(it.id);
            String cp = pr[0] + "/" + pr[1];
            TextView pg = text(cp, 12.5f, dim, true);
            pg.setPadding(0, px(4), 0, 0);
            body.addView(pg);
            if (fold2 || unfold) {
                TextView tg = text(fold2 ? Tx.t("NT_CK_SHOW", hidden) : Tx.t("NT_CK_HIDE"), 12.5f, accent, true);
                tg.setMinHeight(px(44));
                tg.setGravity(Gravity.CENTER_VERTICAL);
                tg.setOnClickListener(v -> { if (fold2) unfolded.add(it.id); else unfolded.remove(it.id); render(); });
                body.addView(tg);
            }
        }
    }

    private void tickLine(Notes.Item it, int index) {
        if (closing || busy || (editing != null && editing.id.equals(it.id))) return;
        String nt = NoteStyle.toggleLine(it.text, index);
        if (nt.equals(it.text)) return;
        it.text = nt;   // drawn at once
        send.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
        render();
        try { listener.change(it.copy(), new org.json.JSONObject().put("text", nt)); } catch (Exception ignored) { /* a plain value */ }
    }

    /* the composer's row of tools: checklist (메모장), pin, colour; for an edited note also 보관 and Keep으로 보내기 */
    private void buildTools() {
        tools.removeAllViews();
        palette.removeAllViews();
        stripRow.removeAllViews();
        boolean show = on() && tab < 2;
        tools.setVisibility(show && !compact ? VISIBLE : GONE);
        palette.setVisibility(show && !compact && paletteOn ? VISIBLE : GONE);
        strip.setVisibility(show && compact ? VISIBLE : GONE);
        applyFieldTint();
        if (!show) return;
        if (tab == 1) addTool("\u2611 " + Tx.t("NT_CHECKLIST"), false, v -> checklistButton());
        addTool(withPin(stagePin == 1 ? Tx.t("NT_UNPIN") : Tx.t("NT_PIN"), stagePin == 1 ? t.accInk : t.ink2, 13), stagePin == 1, v -> { stagePin = 1 - stagePin; buildTools(); refreshSend(); });
        addTool(Tx.t("NT_COLOR") + (stageC > 0 ? " \u00b7 " + colorName(stageC) : ""), stageC > 0 || paletteOn, v -> { paletteOn = !paletteOn; buildTools(); });
        if (editing != null) {
            addTool(Tx.t(editing.id.equals(copiedId) ? "NT_COPIED" : "NT_COPY"), false, v -> copyNote(editing));
            addTool(Tx.t("NT_ARCHIVE"), false, v -> archiveEditing());
            if (listener.canKeep()) addTool(Tx.t("NT_KEEP_SEND"), false, v -> keepEditing());
        }
        if (paletteOn) for (int i = 0; i < NoteStyle.COLORS; i++) {
            Dot dot = new Dot(getContext(), i);
            if (!compact) { palette.addView(dot); continue; }
            LinearLayout.LayoutParams dl = new LinearLayout.LayoutParams(px(44), px(44));
            dl.rightMargin = px(4);
            if (i == 0) dl.leftMargin = px(8);
            stripRow.addView(dot, dl);
        }
    }

    /* a colour's name (each id written out: i18n_test looks for them) */
    private static String colorName(int i) {
        String[] n = {
            Tx.t("NT_C0"), Tx.t("NT_C1"), Tx.t("NT_C2"), Tx.t("NT_C3"),
            Tx.t("NT_C4"), Tx.t("NT_C5"), Tx.t("NT_C6"), Tx.t("NT_C7"),
            Tx.t("NT_C8"), Tx.t("NT_C9"), Tx.t("NT_C10"), Tx.t("NT_C11")};
        return i >= 0 && i < n.length ? n[i] : n[0];
    }

    /** the Material Symbols pin (res/drawable/ic_push_pin) in `color`, then the words: an emoji is not an icon */
    private CharSequence withPin(String words, int color, float sp) {
        Drawable pin = getContext().getDrawable(R.drawable.ic_push_pin).mutate();
        pin.setTint(color);
        int size = Math.round(px(sp) * ts * 1.1f);
        pin.setBounds(0, 0, size, size);
        SpannableString s = new SpannableString("\uFFFC " + words);
        s.setSpan(new android.text.style.ImageSpan(pin, android.text.style.ImageSpan.ALIGN_BOTTOM), 0, 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return s;
    }

    /* 복사: the note's text as it is stored, or what the field holds while the note is edited (neither saved nor closed; a
       running 실행 취소 stays); a check on its button for a moment */
    private String copiedId = "";
    private final Runnable copiedEnd = () -> showCopied("");

    private ImageView copyButton(Notes.Item it, int color) {
        ImageView v = new ImageView(getContext());
        v.setImageResource(it.id.equals(copiedId) ? R.drawable.ic_check : R.drawable.ic_content_copy);
        v.setColorFilter(color);
        v.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        v.setPadding(px(12), px(12), px(12), px(12));
        v.setBackground(ripple(0, 22));
        v.setContentDescription(Tx.t("NT_COPY"));
        v.setOnClickListener(x -> copyNote(it));
        return v;
    }

    private void copyNote(Notes.Item it) {
        if (it == null) return;
        String words = editing != null && editing.id.equals(it.id) ? field.getText().toString() : it.text;
        try {
            ClipboardManager clip = (ClipboardManager) getContext().getSystemService(Context.CLIPBOARD_SERVICE);
            clip.setPrimaryClip(ClipData.newPlainText("Aimon", words));
        } catch (Exception e) {
            Toast.makeText(getContext(), Tx.t("NT_COPY_FAIL"), Toast.LENGTH_LONG).show();
            return;
        }
        if (Build.VERSION.SDK_INT < 33) Toast.makeText(getContext(), Tx.t("NT_COPIED"), Toast.LENGTH_SHORT).show();   // 13+ shows its own sign
        removeCallbacks(copiedEnd);
        showCopied(it.id);
        postDelayed(copiedEnd, 1500);
    }

    private void showCopied(String id) {
        copiedId = id;
        if (dragView == null) render();   // a row lifted by a finger is not drawn anew
        buildTools();
    }

    private void addTool(CharSequence label, boolean sel, View.OnClickListener l) {
        TextView v = text("", 13, sel ? t.accInk : t.ink2, sel);
        v.setText(label);
        v.setSingleLine(false);
        v.setGravity(Gravity.CENTER);
        tall(v, ripple(sel ? t.acc : t.surface2, 16), 12, 5);
        v.setOnClickListener(l);
        if (!compact) { tools.addView(v); return; }
        LinearLayout.LayoutParams tl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        tl.rightMargin = px(6);
        stripRow.addView(v, tl);
    }

    /* the text field in the colour of the note being written */
    private void applyFieldTint() {
        int fill = on() ? NoteStyle.tint(stageC, dark(), t.surface) : 0;
        int ink = fill != 0 ? NoteStyle.inkOn(fill) : t.ink;
        field.setBackground(round(fill != 0 ? fill : t.surface2, 22));
        field.setTextColor(ink);
        field.setHintTextColor(fill != 0 ? NoteStyle.mute(ink, fill) : t.ink3);
    }

    private void checklistButton() {
        if (busy || closing) return;
        int a = field.getSelectionStart(), b = field.getSelectionEnd();
        if (a < 0) a = b = field.length();
        NoteStyle.Edit e = NoteStyle.toggleChecklist(field.getText().toString(), a, b);
        editGuard = true;
        field.setText(e.text);
        field.setSelection(e.start, e.end);
        editGuard = false;
        showKeyboard();
    }

    private void keepEditing() {
        if (editing == null) return;
        listener.keep(field.getText().toString());
    }

    /* the edited note goes to the archive; 실행 취소 brings it back (the archive is not asked: the note is held for the restore) */
    private void archiveEditing() {
        if (editing == null || busy) return;
        final Notes.Item it = editing;
        commitEditing();   // what was typed is saved first: the server takes no text with the archiving
        if (editing != null) return;
        flushDelete();
        try { listener.change(it.copy(), new org.json.JSONObject().put("arc", 1)); } catch (Exception ignored) { /* a plain value */ }
        reload();
        final Runnable restore = () -> restoreFromArchive(it);
        arcUndo = restore;
        calUndo = restore;
        undoMsg.setText(Tx.t("NT_ARCHIVED"));
        undoBar.setVisibility(VISIBLE);
        removeCallbacks(arcUndoEnd);
        postDelayed(arcUndoEnd, UNDO_MS);
    }

    private final Runnable arcUndoEnd = new Runnable() {
        @Override public void run() {
            if (arcUndo != null && calUndo == arcUndo) {
                calUndo = null;
                undoBar.setVisibility(GONE);
                undoMsg.setText(Tx.t("NT_DELETED"));
            }
            arcUndo = null;
        }
    };

    private void restoreFromArchive(Notes.Item it) {
        try { listener.change(it.copy(), new org.json.JSONObject().put("arc", 0)); } catch (Exception ignored) { /* a plain value */ }
        flashId = it.id;
        reload();
    }

    /* ------------------------------------------------------------ 보관함 */

    private void openArchive() {
        if (closing || tab == 2) return;
        commitEditing();
        if (editing != null) return;
        hideKeyboard();
        archiveView = true;
        arcItems = null;
        arcFail = false;
        arcSure = "";
        applyPane();
        render();
        listener.loadArchive();
    }

    private void closeArchive() {
        archiveView = false;
        applyPane();
        render();
    }

    /** the archive as the server holds it (the latest first) */
    void archiveLoaded(List<Notes.Item> list) {
        arcItems = list;
        arcFail = false;
        if (archiveView) render();
    }

    void archiveFailed() {
        arcFail = true;
        if (archiveView) render();
    }

    private void renderArchive() {
        rows.removeAllViews();
        openViews = new ArrayList<>();
        openItems = new ArrayList<>();
        count.setText(Tx.t("NT_ARC_TITLE"));
        TextView back = text("\u2190 " + Tx.t("NT_ARC_BACK"), 14, t.acc, true);
        back.setMinHeight(px(48));
        back.setGravity(Gravity.CENTER_VERTICAL);
        back.setPadding(px(20), 0, px(20), 0);
        back.setBackground(ripple(0, 0));
        back.setOnClickListener(v -> closeArchive());
        rows.addView(back);
        if (arcItems == null) { rows.addView(message(arcFail ? Tx.t("NT_LOAD_FAIL") : Tx.t("NT_ARC_LOAD"), null)); return; }
        if (arcItems.isEmpty()) { rows.addView(empty(Tx.t("NT_ARC_EMPTY"), null)); return; }
        for (Notes.Item it : new ArrayList<>(arcItems)) rows.addView(arcRow(it));
    }

    private View arcRow(Notes.Item it) {
        Context c = getContext();
        int fill = fillOf(it);
        int ink = fill != 0 ? NoteStyle.inkOn(fill) : t.ink;
        int accent = fill != 0 ? NoteStyle.accentOn(t.acc, fill, ink) : t.acc;
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.VERTICAL);
        r.setPadding(px(20), px(12), px(16), px(8));
        if (fill != 0) r.setBackground(round(fill, 14));
        TextView tx = text(it.text, 15, ink, false);
        tx.setSingleLine(false);
        tx.setMaxLines(6);
        tx.setLineSpacing(px(2), 1f);
        tx.setText(styled(it.text, accent));
        r.addView(tx);
        Wrap bar = new Wrap(c, px(6));
        bar.setPadding(0, px(6), 0, 0);
        boolean sure = it.id.equals(arcSure);
        bar.addView(copyButton(it, fill != 0 ? NoteStyle.mute(ink, fill) : t.ink3));
        bar.addView(arcButton(Tx.t("NT_RESTORE"), accent, fill, v -> {
            arcItems.remove(it);
            restoreFromArchive(it);
            render();
        }));
        bar.addView(arcButton(sure ? Tx.t("NT_ARC_SURE") : Tx.t("NT_DELETE"), fill != 0 ? ink : t.bad, fill, v -> {
            if (!sure) { arcSure = it.id; render(); return; }
            arcSure = "";
            arcItems.remove(it);
            listener.delete(it.copy());
            render();
        }));
        r.addView(bar);
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        if (fill != 0) lp.setMargins(px(10), px(3), px(10), px(3));
        box.addView(r, lp);
        if (fill == 0) {
            View rule = new View(c);
            rule.setBackgroundColor(t.line);
            LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, px(1)));
            rl.leftMargin = px(20);
            rl.rightMargin = px(16);
            box.addView(rule, rl);
        }
        return box;
    }

    private TextView arcButton(String label, int color, int fill, View.OnClickListener l) {
        TextView v = text(label, 13, color, true);
        v.setSingleLine(false);
        v.setGravity(Gravity.CENTER);
        tall(v, ripple(fill != 0 ? 0 : t.surface2, 16), 12, 6);
        v.setOnClickListener(l);
        return v;
    }

    /* a row of views that wraps to the next line when the next one does not fit (the notes' tools, labels and colours) */
    private static final class Wrap extends ViewGroup {
        private final int gap;

        Wrap(Context c, int gap) {
            super(c);
            this.gap = gap;
        }

        @Override protected void onMeasure(int ws, int hs) {
            int w = MeasureSpec.getMode(ws) == MeasureSpec.UNSPECIFIED ? Integer.MAX_VALUE / 4 : MeasureSpec.getSize(ws);
            int avail = Math.max(0, w - getPaddingLeft() - getPaddingRight());
            int x = 0, y = 0, rowH = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                v.measure(MeasureSpec.makeMeasureSpec(avail, MeasureSpec.AT_MOST), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
                int cw = v.getMeasuredWidth();
                if (x > 0 && x + cw > avail) { x = 0; y += rowH + gap; rowH = 0; }
                x += cw + gap;
                rowH = Math.max(rowH, v.getMeasuredHeight());
            }
            setMeasuredDimension(MeasureSpec.getMode(ws) == MeasureSpec.UNSPECIFIED ? 0 : w,
                    y + rowH + getPaddingTop() + getPaddingBottom());
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            int avail = Math.max(0, r - l - getPaddingLeft() - getPaddingRight());
            int x = 0, y = 0, rowH = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                int cw = v.getMeasuredWidth(), ch = v.getMeasuredHeight();
                if (x > 0 && x + cw > avail) { x = 0; y += rowH + gap; rowH = 0; }
                int left = getPaddingLeft() + x, top = getPaddingTop() + y;
                v.layout(left, top, left + cw, top + ch);
                x += cw + gap;
                rowH = Math.max(rowH, ch);
            }
        }
    }

    /* a colour of the picker: a dot in that fill (the first, "none", is an empty ring); the chosen one has the accent ring */
    private final class Dot extends View {
        private final int idx;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        Dot(Context c, int idx) {
            super(c);
            this.idx = idx;
            setClickable(true);
            setContentDescription(colorName(idx));
            setOnClickListener(v -> { stageC = idx; buildTools(); });
        }

        @Override protected void onMeasure(int ws, int hs) { setMeasuredDimension(px(44), px(44)); }

        @Override protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f, cy = getHeight() / 2f, r = px(12);
            int fill = NoteStyle.fill(idx, dark());
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(fill != 0 ? fill : t.surface);
            canvas.drawCircle(cx, cy, r, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(px(1.5f));
            paint.setColor(t.ink3);
            canvas.drawCircle(cx, cy, r, paint);
            if (fill == 0) canvas.drawLine(cx - r * 0.6f, cy + r * 0.6f, cx + r * 0.6f, cy - r * 0.6f, paint);
            if (idx == stageC) {
                paint.setStrokeWidth(px(2.5f));
                paint.setColor(t.acc);
                canvas.drawCircle(cx, cy, r + px(3), paint);
            }
        }
    }

    /* a checklist line's box: an empty square, or the accent filled with a tick */
    private final class Box extends View {
        private final boolean on;
        private final int ink, accent;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path tick = new Path();

        Box(Context c, boolean on, int ink, int accent) {
            super(c);
            this.on = on;
            this.ink = ink;
            this.accent = accent;
            setClickable(true);
            setBackground(new RippleDrawable(ColorStateList.valueOf(t.ripple), null, null));
        }

        @Override protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f, cy = getHeight() / 2f, h = px(8);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            if (on) {
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(accent);
                canvas.drawRoundRect(cx - h, cy - h, cx + h, cy + h, px(3), px(3), paint);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(px(2));
                paint.setColor(NoteStyle.inkOn(accent));
                tick.reset();
                tick.moveTo(cx - px(3.6f), cy + px(0.2f));
                tick.lineTo(cx - px(1), cy + px(2.8f));
                tick.lineTo(cx + px(3.8f), cy - px(2.8f));
                canvas.drawPath(tick, paint);
            } else {
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(px(2));
                paint.setColor(ink);
                canvas.drawRoundRect(cx - h, cy - h, cx + h, cy + h, px(3), px(3), paint);
            }
        }
    }

    /* ------------------------------------------------------------ drag to reorder */

    private boolean startDrag(View v) {
        int i = openViews.indexOf(v);
        if (i < 0 || closing || dragView != null || openViews.size() < 2) return false;
        dragView = v;
        dragFrom = dragTo = i;
        dragDownY = dragY = lastRawY;
        dragStartScroll = scroll.getScrollY();
        if (v.getParent() != null) v.getParent().requestDisallowInterceptTouchEvent(true);
        scroll.requestDisallowInterceptTouchEvent(true);
        v.setBackground(round(t.surface2, 10));
        v.setElevation(px(10));
        v.setScaleX(1.03f);
        v.setScaleY(1.03f);
        v.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
        postOnAnimation(dragTick);
        return true;
    }

    private boolean dragTouch(MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_MOVE:
                dragY = e.getRawY();
                dragMove();
                break;
            case MotionEvent.ACTION_UP:
                dragY = e.getRawY();
                dragMove();
                dropDrag(true);
                break;
            case MotionEvent.ACTION_CANCEL:
                dropDrag(false);
                break;
            default:
                break;
        }
        return true;
    }

    /* the lifted row follows the finger (and the list's scrolling); the notes whose middle it has passed slide out of its way */
    private void dragMove() {
        View v = dragView;
        if (v == null) return;
        float dy = (dragY - dragDownY) + (scroll.getScrollY() - dragStartScroll);
        v.setTranslationY(dy);
        float centre = v.getTop() + v.getHeight() / 2f + dy;
        int g = 0;
        for (int i = 0; i < openViews.size(); i++) {
            if (i == dragFrom) continue;
            View o = openViews.get(i);
            if (o.getTop() + o.getHeight() / 2f < centre) g++;
        }
        if (g == dragTo) return;
        dragTo = g;
        float span = v.getHeight() + Math.max(1, px(1));
        for (int i = 0; i < openViews.size(); i++) {
            if (i == dragFrom) continue;
            float shift = 0;
            if (g > dragFrom && i > dragFrom && i <= g) shift = -span;
            else if (g < dragFrom && i >= g && i < dragFrom) shift = span;
            openViews.get(i).animate().translationY(shift).setDuration(still ? 0 : 120).start();
        }
    }

    /* near the top or bottom edge of the list the list scrolls under the finger */
    private final Runnable dragTick = new Runnable() {
        @Override public void run() {
            if (dragView == null) return;
            int[] loc = new int[2];
            scroll.getLocationOnScreen(loc);
            int top = loc[1], bottom = loc[1] + scroll.getHeight(), edge = px(56), step = px(9);
            int before = scroll.getScrollY();
            if (dragY < top + edge) scroll.scrollBy(0, -step);
            else if (dragY > bottom - edge) scroll.scrollBy(0, step);
            if (scroll.getScrollY() != before) dragMove();
            postOnAnimation(this);
        }
    };

    private void cancelDrag() {
        if (dragView == null) return;
        dragView = null;
        removeCallbacks(dragTick);
    }

    /* the finger lifts: the note takes its place and the move is sent (saved first, so it works with no connection) */
    private void dropDrag(boolean apply) {
        if (dragView == null) return;
        int from = dragFrom, to = dragTo;
        cancelDrag();
        List<Notes.Item> order = new ArrayList<>(openItems);
        if (apply && from >= 0 && from < order.size() && to != from) {
            Notes.Item it = order.remove(from);
            order.add(to, it);
            send.performHapticFeedback(Build.VERSION.SDK_INT >= 30 ? HapticFeedbackConstants.CONFIRM : HapticFeedbackConstants.KEYBOARD_TAP);
            listener.move(it.copy(), to == 0 ? "" : order.get(to - 1).id);
            reload();
        }
        render();
    }

    /** nothing here yet: the art, a title and one line (EmptyState; docs/DESIGN.md) */
    private View empty(String head, String hint) {
        View v = EmptyState.build(getContext(), t, "empty_notes", head, hint, ts);
        v.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        return v;
    }

    private View message(String head, String hint) {
        LinearLayout box = new LinearLayout(getContext());
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        box.setPadding(px(28), px(26), px(28), px(26));
        TextView a = text(head, 15, t.ink2, true);
        a.setSingleLine(false);
        a.setGravity(Gravity.CENTER);
        box.addView(a);
        if (hint != null) {
            TextView b = text(hint, 13, t.ink3, false);
            b.setSingleLine(false);
            b.setGravity(Gravity.CENTER);
            b.setPadding(0, px(6), 0, 0);
            box.addView(b);
        }
        return box;
    }

    private void buildChips() {
        chips.removeAllViews();
        long now = System.currentTimeMillis();
        if (editing != null && editing.due > 0) addChip(KEEP, Notes.when(editing.due, now));
        addChip(Notes.R_NONE, Tx.t("NT_NO_TIME"));
        addChip(Notes.R_30, Tx.t("NT_30"));
        addChip(Notes.R_60, Tx.t("NT_60"));
        addChip(Notes.R_180, Tx.t("NT_180"));
        addChip(Notes.R_MORNING, Tx.t("NT_MORNING"));
        addChip(Notes.R_PICK, pick >= 0 ? Notes.when(Notes.clockDue(pick, now), now) : Tx.t("NT_PICK"));
    }

    /** a pill that looks as tall as before and is 44 dp to a finger: its background is inset by 6 dp above and below */
    private void tall(TextView v, android.graphics.drawable.Drawable bg, int padX, int padY) {
        v.setMinHeight(px(44));
        v.setBackground(new android.graphics.drawable.InsetDrawable(bg, 0, px(6), 0, px(6)));
        v.setPadding(px(padX), px(padY + 6), px(padX), px(padY + 6));   // after the background, which sets its own
    }

    private void addChip(final int kind, String label) {
        boolean on = kind == chip;
        TextView v = text(label, 13, on ? t.accInk : t.ink2, on);
        v.setGravity(Gravity.CENTER);
        tall(v, ripple(on ? t.acc : t.surface2, 16), 13, 0);
        v.setOnClickListener(x -> {
            if (busy) return;
            if (kind == Notes.R_PICK) {
                java.util.Calendar cal = java.util.Calendar.getInstance();
                int next = (cal.get(java.util.Calendar.HOUR_OF_DAY) + 1) % 24 * 60;   // the next full hour
                listener.pickTime(pick >= 0 ? pick : next);
                return;
            }
            chip = kind;
            buildChips();
            refreshSend();
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, px(44));
        lp.rightMargin = px(6);
        chips.addView(v, lp);
    }

    private void refreshSend() {
        send.ready = !busy && !field.getText().toString().trim().isEmpty();
        send.edit = editing != null;
        send.busy = busy;
        send.setContentDescription(editing != null ? Tx.t("NT_SAVE") : Tx.t("N_ADD"));
        send.invalidate();
        applySlot();
    }

    private void refreshLine() {
        int n = field.length();
        if (!problem.isEmpty()) {
            line.setText(problem);
            line.setTextColor(t.bad);
            line.setVisibility(VISIBLE);
        } else if (n >= (tab == 1 ? COUNT_MEMO : COUNT_TODO)) {
            line.setText(n + " / " + limit());
            line.setTextColor(n >= limit() ? t.bad : t.ink3);
            line.setVisibility(VISIBLE);
        } else line.setVisibility(GONE);
    }

    private Set<String> ids() {
        Set<String> s = new HashSet<>();
        if (items != null) for (Notes.Item it : items) s.add(it.id);
        return s;
    }

    private void fadeScrim(int to, int ms) {
        ValueAnimator a = ValueAnimator.ofInt(scrim.getAlpha(), to);
        a.setDuration(ms);
        a.addUpdateListener(v -> scrim.setAlpha((int) v.getAnimatedValue()));
        a.start();
    }

    private void showKeyboard() {
        field.requestFocus();
        InputMethodManager imm = getContext().getSystemService(InputMethodManager.class);
        if (imm != null) imm.showSoftInput(field, 0);
    }

    private void hideKeyboard() {
        InputMethodManager imm = getContext().getSystemService(InputMethodManager.class);
        if (imm != null) imm.hideSoftInputFromWindow(field.getWindowToken(), 0);
    }

    /* a sheet no wider than 560 dp on a tablet or in landscape */
    @Override protected void onMeasure(int ws, int hs) {
        int want = MeasureSpec.getSize(ws) > px(600) ? px(560) : LayoutParams.MATCH_PARENT;
        ViewGroup.LayoutParams lp = sheet.getLayoutParams();
        if (lp.width != want) lp.width = want;
        super.onMeasure(ws, hs);
    }

    /* drag the head down to close; a short drag springs back */
    private float closeFrom;
    private boolean dragging;
    private VelocityTracker velocity;
    private boolean drag(View v, MotionEvent e) {
        MotionEvent raw = MotionEvent.obtain(e);
        raw.setLocation(e.getRawX(), e.getRawY());   // the head moves with the sheet: track the screen's coordinates
        try {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    closeFrom = e.getRawY();
                    dragging = false;
                    if (velocity != null) velocity.recycle();
                    velocity = VelocityTracker.obtain();
                    velocity.addMovement(raw);
                    return true;
                case MotionEvent.ACTION_MOVE: {
                    if (velocity != null) velocity.addMovement(raw);
                    float dy = e.getRawY() - closeFrom;
                    if (!dragging && dy > ViewConfiguration.get(getContext()).getScaledTouchSlop()) dragging = true;
                    if (dragging && !closing) {
                        float y = Math.max(0, dy);
                        sheet.setTranslationY(y);
                        int h = Math.max(1, sheet.getHeight());
                        scrim.setAlpha(Math.round(255 * (1 - Math.min(1f, y / h))));
                    }
                    return true;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: {
                    float vy = 0;
                    if (velocity != null) {
                        velocity.addMovement(raw);
                        velocity.computeCurrentVelocity(1000);
                        vy = velocity.getYVelocity();
                        velocity.recycle();
                        velocity = null;
                    }
                    if (dragging && !closing) {
                        if (sheet.getTranslationY() > sheet.getHeight() * 0.3f || vy > px(900)) close();
                        if (!closing) {   // not far enough, or an edit that cannot be saved holds it open
                            sheet.animate().translationY(0).setDuration(160).setInterpolator(new DecelerateInterpolator()).start();
                            fadeScrim(255, 160);
                        }
                    }
                    dragging = false;
                    return true;
                }
                default:
                    return false;
            }
        } finally {
            raw.recycle();
        }
    }

    /* ------------------------------------------------------------ small parts */

    private int px(float dp) { return Math.round(dp * d); }

    private static int fade(int colour, float k) {
        return Math.round((colour >>> 24) * k) << 24 | (colour & 0xffffff);
    }

    private static float luminance(int c) {
        return (0.2126f * ((c >> 16) & 0xff) + 0.7152f * ((c >> 8) & 0xff) + 0.0722f * (c & 0xff)) / 255f;
    }

    private TextView text(String s, float sp, int color, boolean bold) {
        TextView v = new TextView(getContext());
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp * ts);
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

    /* a rounded fill (none for 0) with the accent ripple inside its corners */
    private Drawable ripple(int fill, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(t.ripple), fill == 0 ? null : round(fill, radius), round(0xffffffff, radius));
    }

    /* the sheet: the notes take what the head, the undo bar and the composer leave, so the composer always shows */
    private final class Sheet extends LinearLayout {
        Sheet(Context c) { super(c); }

        /* The rule: the handle, tabs and the input row are never squeezed. The list takes what is left (down to nothing); when even
           that is not enough the tools and the colour dots become one row that scrolls sideways (`compact`), and the text field
           is told how many lines the room allows (applyFieldSize). Every child but the list is measured at its own height. */
        @Override protected void onMeasure(int ws, int hs) {
            int mode = MeasureSpec.getMode(hs);
            int avail = mode == MeasureSpec.UNSPECIFIED ? Integer.MAX_VALUE / 4 : MeasureSpec.getSize(hs);
            View list = calScroll != null && calScroll.getVisibility() != GONE ? calScroll : scroll;
            int others = 0, tries = 0;
            for (int pass = 0; pass < 5; pass++) {
                others = getPaddingTop() + getPaddingBottom();
                for (int i = 0; i < getChildCount(); i++) {
                    View ch = getChildAt(i);
                    if (ch == scroll || ch == calScroll || ch.getVisibility() == GONE) continue;
                    measureChildWithMargins(ch, ws, 0, MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED), 0);
                    MarginLayoutParams lp = (MarginLayoutParams) ch.getLayoutParams();
                    others += ch.getMeasuredHeight() + lp.topMargin + lp.bottomMargin;
                }
                boolean tools = on() && tab < 2 && composer.getVisibility() == VISIBLE, editingNow = editing != null || paletteOn;
                if (tabsGone && !(tools && editingNow)) { setTabsGone(false); continue; }   // editing ended: the tabs come back
                if (!tools) break;
                if (!compact) {
                    normalOthers = others;
                    if (others <= avail) break;
                    compact = true;
                    buildTools();
                    continue;
                }
                if (others > avail) {   // the list is nothing and the composer is one row, still too much: the tabs give way
                    if (editingNow && !tabsGone) { setTabsGone(true); continue; }
                    break;
                }
                if (normalOthers <= avail && tries++ == 0) {   // it may fit as it was
                    setTabsGone(false);
                    compact = false;
                    buildTools();
                    continue;
                }
                break;
            }
            int room = Math.max(0, avail - others), listH = 0;
            scroll.max = room;
            if (calScroll != null) calScroll.max = room;
            if (list.getVisibility() != GONE) {
                measureChildWithMargins(list, ws, 0, MeasureSpec.makeMeasureSpec(room, MeasureSpec.AT_MOST), 0);
                MarginLayoutParams lp = (MarginLayoutParams) list.getLayoutParams();
                listH = list.getMeasuredHeight() + lp.topMargin + lp.bottomMargin;
            }
            int width = MeasureSpec.getMode(ws) == MeasureSpec.UNSPECIFIED ? 0 : MeasureSpec.getSize(ws);
            setMeasuredDimension(width, mode == MeasureSpec.EXACTLY ? avail : Math.min(avail, others + listH));
            int fixed = others - field.getMeasuredHeight();
            if (avail != sheetAvail || fixed != sheetFixed) {
                sheetAvail = avail;
                sheetFixed = fixed;
                post(NoteSheet.this::applyFieldSize);
            }
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            super.onLayout(changed, l, t, r, b);
            revealNow();
        }
    }

    private void setTabsGone(boolean gone) {
        tabsGone = gone;
        tabsRow.setVisibility(gone ? GONE : VISIBLE);
    }

    private static final class MaxScroll extends ScrollView {
        int max = Integer.MAX_VALUE / 4;

        MaxScroll(Context c) { super(c); }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            super.onLayout(changed, l, t, r, b);
            pin();
        }

        @Override protected void onScrollChanged(int l, int t, int oldl, int oldt) {
            super.onScrollChanged(l, t, oldl, oldt);
            pin();
        }

        /* the 달력 editor's 저장 and 취소 stay at the bottom of what shows */
        private void pin() {
            if (getChildCount() > 0 && getChildAt(0) instanceof CalView) ((CalView) getChildAt(0)).pin(getScrollY() + getHeight());
        }

        @Override protected void onMeasure(int ws, int hs) {
            int mode = MeasureSpec.getMode(hs), size = MeasureSpec.getSize(hs);
            int cap = mode == MeasureSpec.UNSPECIFIED ? max : Math.min(max, size);
            super.onMeasure(ws, MeasureSpec.makeMeasureSpec(cap, MeasureSpec.AT_MOST));
        }
    }

    /* the check circle: an empty ring, or the accent with a tick */
    private final class Check extends View {
        private final boolean on;
        private final int ring;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path tick = new Path();

        Check(Context c, boolean on, int ring) {
            super(c);
            this.on = on;
            this.ring = ring;
            setClickable(true);
            setBackground(new RippleDrawable(ColorStateList.valueOf(t.ripple), null, null));
        }

        @Override protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f, cy = getHeight() / 2f, r = px(11);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            if (on) {
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(t.acc);
                canvas.drawCircle(cx, cy, r, paint);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(px(2.2f));
                paint.setColor(t.accInk);
                tick.reset();
                tick.moveTo(cx - px(5), cy + px(0.2f));
                tick.lineTo(cx - px(1.5f), cy + px(3.6f));
                tick.lineTo(cx + px(5.2f), cy - px(3.6f));
                canvas.drawPath(tick, paint);
            } else {
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(px(2));
                paint.setColor(ring);
                canvas.drawCircle(cx, cy, r - px(1), paint);
            }
        }
    }

    /* the round send button: an arrow for a new note, a tick for a change; grey until there is text */
    private final class SendButton extends View {
        boolean ready, edit, busy;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path glyph = new Path();

        SendButton(Context c) {
            super(c);
            setClickable(true);
            setBackground(new RippleDrawable(ColorStateList.valueOf(t.ripple), null, round(0xffffffff, 23)));
        }

        @Override protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f, cy = getHeight() / 2f, r = Math.min(cx, cy);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(ready ? t.acc : t.surface2);
            paint.setAlpha(busy ? 140 : 255);
            canvas.drawCircle(cx, cy, r, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(px(2.4f));
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setColor(ready ? t.accInk : t.ink3);
            paint.setAlpha(busy ? 140 : 255);
            glyph.reset();
            if (edit) {
                glyph.moveTo(cx - px(6.5f), cy + px(0.3f));
                glyph.lineTo(cx - px(2), cy + px(4.8f));
                glyph.lineTo(cx + px(6.8f), cy - px(4.6f));
            } else {
                glyph.moveTo(cx, cy + px(7));
                glyph.lineTo(cx, cy - px(7));
                glyph.moveTo(cx - px(6), cy - px(1));
                glyph.lineTo(cx, cy - px(7));
                glyph.lineTo(cx + px(6), cy - px(1));
            }
            canvas.drawPath(glyph, paint);
        }
    }
}
