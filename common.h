// common.h - shared contract between modules. User-facing behaviour: README.md.
//
//   main.c   entry point, single instance, DPI, main window, message routing,
//            config file watching, logging/error helpers
//   config.c settings file (vim.ini next to the exe, or in %APPDATA% when that
//            folder is read-only): defaults, parsing, key names, text shortcut
//            table
//   input.c  low-level keyboard hook (the single keyboard dispatcher), mouse
//            mode, movement/scroll thread, mouse actions, Alt scrolling, text
//            shortcut capture and typing, mode indicator, sleep/lock handling
//   hint.c   click-hint overlay (main/UI thread)
//   uia.c    UI Automation workers: clickable-element scan, Alt scroll
//            targets, text-field focus for bare keys
//   tray.c   tray icon + menu, help window, start-with-Windows
//   secretary.c desktop mascot, speech bubble and full-screen shortcuts
//   snippet.c text shortcut editor window (tray "Text shortcuts...")
//   update.c self-update from the latest GitHub release (tray "Update to
//            latest version")
//   shutdown.c scheduled shutdown (tray "Schedule shutdown", shutdown_at):
//            the schedule, its countdown window, turning the computer off
//   recorder.c the screen recording module (record_hotkey, Ctrl+Alt+R): the
//            screen, one window or only Tailmon to an H.264 MP4 with the
//            system sound, through Media Foundation

#ifndef VIM_COMMON_H
#define VIM_COMMON_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif

// APP_NAME names the registry key, the %APPDATA% folder and the Run value, kept from the "vim mouse" days
// so settings and autostart carry over; PRODUCT_NAME is what people see (2026-11-30: the program is Aimon,
// a cyber pet; the vim-style keyboard mouse is its Vim module).
#define APP_NAME        L"vim mouse"
#define PRODUCT_NAME    L"Aimon"
#define MAIN_WND_CLASS  L"VimMouseMainWindow"
#define INSTANCE_MUTEX  L"Local\\vim_mouse_single_instance"
// "<exe> --probe" ends at once with 0: the update starts a downloaded exe so before it installs it (update.c probe_new_exe).
#define PROBE_ARG       L"--probe"
#define APP_ICON_ID     1   // vim.rc: the LoadImageW resource, not the tray icon

// Settings paths can be longer than MAX_PATH (config.c keeps a 32768 buffer).
#define APP_PATH_MAX    32768

// ---------------------------------------------------------------------------
// Messages posted to the main window (g_main_wnd). All are handled on the
// main/UI thread by main.c, which forwards to the owning module.
#define WM_APP_HINT_OPEN        (WM_APP + 1)  // open hint overlay (no-op if open)
#define WM_APP_HINT_CLOSE       (WM_APP + 2)  // close hint overlay (no-op if closed)
#define WM_APP_HINT_KEY         (WM_APP + 3)  // wParam = vk, lParam = KMOD_* bits; -> hint_on_key
#define WM_APP_SHOW_HELP        (WM_APP + 4)  // toggle help window; -> help_toggle
#define WM_APP_STATE_CHANGED    (WM_APP + 5)  // mouse mode / paused / drag changed; -> tray_update
#define WM_APP_QUIT             (WM_APP + 6)  // quit the program
#define WM_APP_TRAY             (WM_APP + 7)  // tray icon callback; -> tray_on_message
#define WM_APP_ALREADY_RUNNING  (WM_APP + 8)  // a second instance was started
#define WM_APP_RELOAD_CONFIG    (WM_APP + 9)  // settings file changed on disk / reload requested
#define WM_APP_HINT_AGAIN       (WM_APP + 10) // hint hotkey pressed while hints are open; -> hint_hotkey_again
#define WM_APP_ELEMENTS         (WM_APP + 11) // lParam = ClickList* from uia.c; -> hint_on_elements (takes ownership)
#define WM_APP_TYPE_TEXT        (WM_APP + 12) // lParam = malloc'd WCHAR* from input.c; -> snippet_insert, then free
#define WM_APP_HINT_PREPARE     (WM_APP + 13) // wParam = HINT_PREPARE_*: the hint hotkey's modifiers went down
                                              // (start scanning early), the hotkey will not follow, or keys
                                              // reached the app (what was scanned ahead is old); -> hint_prepare
#define WM_APP_UPDATE_DONE      (WM_APP + 14) // wParam = result from the update worker; -> update_on_done
#define WM_APP_PAGE_ACTED       (WM_APP + 15) // wParam = PAGE_* kind: this program scrolled, clicked or went
                                              // back / forward (once per burst); -> hint_page_acted
#define WM_APP_FLUSH_DONE       (WM_APP + 16) // wParam = the hit test reached the page, lParam = seq of the
                                              // uia_flush request; -> hint_flush_done
#define WM_APP_TOUCHPAD_WAKE    (WM_APP + 17) // the session came back (wake, unlock, display on); -> touchpad_wake
#define WM_APP_TOUCHPAD_TOGGLE  (WM_APP + 18) // touchpad_hotkey pressed; -> touchpad_toggle
#define WM_APP_SECRETARY_MENU   (WM_APP + 19) // mascot right-click; -> tray_show_menu
#define WM_APP_SECRETARY_TAB    (WM_APP + 20) // wParam = browser request, lParam = window showing the tab, or NULL
#define WM_APP_SECRETARY_TOGGLE (WM_APP + 32) // [secretary] shift_tap; -> secretary_toggle_bubble
#define WM_APP_SECRETARY_PAGE   (WM_APP + 31) // wParam = browser request, lParam = malloc'd BrowserPage* or NULL;
                                              // -> secretary_page_result (frees it)
#define WM_APP_ZSYNC_DONE       (WM_APP + 33) // lParam = malloc'd zsync job; -> zsync_on_done (frees it)
#define WM_APP_TAILMON_DONE     (WM_APP + 34) // lParam = malloc'd tailmon_presence result; -> tailmon_presence_on_done
#define WM_APP_AIMON_DONE       (WM_APP + 36) // lParam = malloc'd aimon_net result (register, pair code, join); -> aimon_on_done
#define WM_APP_TAILMON_EVENT    (WM_APP + 35) // wParam = TP_EV_* from input.c (unlock, resume, not from the hook)
#define WM_APP_RECORD_HOTKEY    (WM_APP + 37) // record_hotkey pressed; lParam = the foreground window then;
                                              // -> recorder_hotkey
#define WM_APP_RECORD_DONE      (WM_APP + 38) // lParam = malloc'd recorder result; -> recorder_on_done
#define WM_APP_PACK_DONE        (WM_APP + 39) // lParam = malloc'd pack download result; -> aimon_packs_on_done
#define WM_APP_PARCEL_DONE      (WM_APP + 40) // wParam = PARCEL_OP_*, lParam = malloc'd result of aimon_parcel.c; -> parcel_on_done
#define SECRETARY_FAREWELL_TIMER  201 // on g_main_wnd, for user-requested quit
#define ZSYNC_TIMER               202 // on g_main_wnd: next shortcut sync with z (zsync.c)
#define TAILMON_TIMER             203 // on g_main_wnd: renew and periodic checks (tailmon_presence.c)
#define RECORD_TIMER              204 // on g_main_wnd: the recording indicator's clock (recorder.c)
#define PACK_TIMER                205 // on g_main_wnd: a retry after a failed pack download (aimon_packs.c)
#define UPDATE_TIMER              206 // on g_main_wnd: the silent update check (update.c update_auto_check)
#define PARCEL_TIMER              208 // on g_main_wnd, 0.4 s while a bag phase or a received-file card waits (aimon_parcel.c)
#define INPUT_WATCH_TIMER         209 // on g_main_wnd, every second: the input thread must answer a ping (input_watchdog_tick)

// ---------------------------------------------------------------------------
// Keys

#define KMOD_SHIFT 0x1
#define KMOD_CTRL  0x2
#define KMOD_ALT   0x4
#define KMOD_WIN   0x8

typedef struct {
    UINT vk;    // virtual-key code; 0 = unbound
    UINT mods;  // KMOD_* bits that must be held (exact match)
} Hotkey;

// ---------------------------------------------------------------------------
// Settings (config.c). g_cfg is written only by the main thread (load/reload);
// other threads only read it.

enum { INDICATOR_CURSOR = 0, INDICATOR_CORNER = 1, INDICATOR_OFF = 2 };
enum { HINT_MODE_ELEMENTS = 0, HINT_MODE_GRID = 1 };
enum { SCAN_MONITOR = 0, SCAN_WINDOW = 1 };

#define SECRETARY_SLOTS 30            // numbered 바로가기 slots (nine until 2026-12-03); keys 1-9 of the bubble open the first nine
#define SECRETARY_BUBBLE_ROWS 8      // rows of the bubble's list on screen at once; more scroll
#define SECRETARY_TARGET_MAX 2048
#define SECRETARY_BROWSER_WINDOWS 8 // browser windows a shortcut looks through for its tab
#define SHIFT_TAP_MS 400              // [secretary] shift_tap: a tap, and the gap to the second
// [secretary] size 1-5 -> her drawn size in percent of 보통 (Kim 2026-12-03: "add setting of aimon's size with 5
// stages"); the phone uses the same table (TailmonService.SIZE_PCT). Each device keeps its own (Kim 2026-12-03:
// "set aimon's size change into the device's setting, rather than whole"): not in the account's `pet` document.
#define SECRETARY_SIZE_MIN 1
#define SECRETARY_SIZE_MAX 5
#define SECRETARY_SIZE_DEFAULT 3
#define SECRETARY_SIZE_PCT(n) ((n) <= 1 ? 60 : (n) == 2 ? 80 : (n) == 4 ? 125 : (n) >= 5 ? 150 : 100)
enum { SECRETARY_MOVEMENT, SECRETARY_REST, SECRETARY_REACTIONS, SECRETARY_WALK_DETAIL,
       SECRETARY_ATTENTION, SECRETARY_SCROLL_DETAIL, SECRETARY_IDLE_DETAIL,
       SECRETARY_INTERACTION_DETAIL, SECRETARY_EXTRA_SHEETS };
typedef struct {
    WCHAR label[80];
    WCHAR target[SECRETARY_TARGET_MAX];
} SecretaryShortcut;

typedef struct {
    // [general]
    Hotkey hint_hotkey;        // default Alt+F
    Hotkey quit_hotkey;        // default Ctrl+Alt+Q
    Hotkey pause_hotkey;       // default Alt+P; twice within pause_tap_ms pauses / resumes
                               // everything (every key passes through while paused, except
                               // this hotkey and quit_hotkey)
    int    pause_tap_ms;       // two presses of pause_hotkey within this many ms (0-1000,
                               // default 300) pause or resume; 0 = one press does
    Hotkey lock_hotkey;        // default Ctrl+Alt+L; locks / unlocks the keyboard
    Hotkey touchpad_hotkey;    // default Alt+T; the touchpad on while vim mouse runs, or off
                               // again (flips touchpad_off for the session)
    UINT   mouse_mode_key;     // default VK_CAPITAL; tap toggles, hold = momentary
    int    capslock_off;       // 1 = the CapsLock state is kept off while the program runs
    int    sticky_keys_off;    // 1 = Windows' Sticky Keys and its five-Shift shortcut are turned
                               // off (saved in the profile) at start and on reload
                               // (not while paused): turned off at start and whenever it
                               // comes on (Shift+CapsLock, an admin window, the lock
                               // screen); default 1. 0 = Shift+CapsLock is the real CapsLock.
    int    touchpad_off;       // 1 = the precision touchpad is switched off while vim mouse
                               // runs and is not paused, and back on when paused or quit
                               // (Ctrl+Win+F24, the Settings toggle); default 0 = on, and
                               // touchpad_hotkey turns it off while vim mouse runs.
    int    indicator;          // INDICATOR_*; default INDICATOR_CURSOR
    int    notices;            // 1 (default) = a short card says what a key switched and how to switch
                               // it back (notice.c); 0 = none (the keyboard lock's balloon instead)
    int    hide_pointer;       // outside mouse mode the pointer is hidden (every system
                               // cursor is swapped for a blank one, session-wide, and put
                               // back on exit, pause, lock and sleep); the real mouse shows
                               // it, and it hides again this many ms after the mouse last
                               // moved or clicked (0-60000). Default 2000; 0 = never hidden.
    int    touch_top;          // a touchscreen touch that begins within this many pixels
                               // of a screen's top (the fingers closing the lid) never
                               // moves the pointer or clicks as a mouse (0-1000).
                               // Default 80; 0 = off.
    int    log;                // 1 = also write log lines to vim.log; 2 = also what each
                               // hint open's scan made of every element of the active
                               // window (and no early scan), lines stamped to the ms;
                               // default 0
    int    shortcut_paste;     // text shortcuts: 1 = paste via the clipboard (default), 0 = type keys
    int    shutdown_at;        // turn the computer off every day at this local time, in
                               // minutes after midnight (vim.ini "23:30"); -1 = none (default).
                               // The tray menu can cancel one day's.
    int    shutdown_warning;   // seconds the countdown window shows before a scheduled
                               // shutdown (0-300, default 60; 0 = none)
    int    shutdown_force;     // 1 = a scheduled shutdown closes apps even with unsaved work;
                               // default 0 (only hung apps; others may hold it up)

    // [secretary] desktop secretary and numbered shortcuts. On in new INIs.
    int secretary_enabled;
    int secretary_animate;    // -1 = follow Windows animation effects, 0 = off, 1 = on
    int secretary_roam;       // walk between resting places when idle
    int secretary_react;      // play reactions when Vim runs a command
    int secretary_play;       // occasional exploring and playful scampers
    int secretary_smooth;     // sub-pixel walking; eases between drawings only for the old sheets (a species pack is drawn per refresh)
    int secretary_shift_tap;  // Shift twice (Alt + Shift twice in a text field) opens the bubble
    int secretary_size;       // her size, 1-5 (default 3 = 보통): SECRETARY_SIZE_PCT; this PC only
    int secretary_early_update; // 먼저 받기 (`early_update`, default 0; this PC only): installs a new release at once, not an hour after its publish (update.c)
    int secretary_sound;      // soft open / close / tap sounds in the bubble (synced, default 0)
    int secretary_accent;     // the bubble's accent colour, 0-5 (BUBBLE_ACCENTS; synced, default 0 = teal)
    int secretary_tsize;      // the bubble's text size, 0-2 = 100 / 115 / 130 % (synced, default 0)
    int secretary_lang;       // language of the texts: 0 auto (the Windows display language), 1 ko, 2 en, 3 ja (`lang`; synced, default auto)
    int secretary_hidefs;     // 전체 화면에서 숨기 (`hide_fullscreen`; synced `hidefs`, default 1): hidden while a full-screen window, a presentation or a screen share covers her (aimon_aware.c)
    int secretary_dodge;      // 커서 피하기 (`dodge_caret`; synced `dodge`, default 1): she teleports aside when the text caret comes within about 100 px
    int secretary_aware;      // 주변에 반응 (`aware`; synced, default 1): music, a busy CPU, a finished download
    int secretary_night;      // 밤에는 졸려요 (`night_tint`; synced `night`, default 1): more yawns and naps from midnight to 5 am (no tint)
    int secretary_hungry;     // 배고픔 (`hungry_mood`; synced `hungry`, default 0): she looks hungry after a day without a meal (mood only)
    int secretary_theme;      // 말풍선 테마 (`theme`; synced, default 0): 0 default, 1 night sky, 2 cherry blossom, 3 mint, 4 mono (BUBBLE_THEMES; the account checks that it is bought)
    WCHAR secretary_share[384]; // this PC only: more screen-share windows for 전체 화면에서 숨기, `class:Name|title:text|...` (aimon_aware.c adds them to its own list)
    WCHAR secretary_bubble[256]; // 말풍선 구성 (`bubble`): the bubble's items in order, '-' = hidden, empty = the default; the account's, set on the
                                 // web page, mirrored here by zsync.c and never pushed (format: server/Code.js BUBBLE_ITEMS_; secretary.c bubble_layout)
    WCHAR secretary_image[MAX_PATH];
    WCHAR secretary_sprite_sheet[MAX_PATH]; // custom 4x4 atlas, empty with image for bundled Tailmon
    WCHAR secretary_extra[SECRETARY_EXTRA_SHEETS][MAX_PATH];
    SecretaryShortcut secretary_shortcuts[SECRETARY_SLOTS];
    WCHAR secretary_sync_folder[MAX_PATH]; // shortcuts are mirrored to <folder>\vim mouse shortcuts.ini; empty = find Google Drive, off = never
    int   secretary_cross_device; // read and kept for old vim.ini files only: since 2026-11-30 Tailmon
                                    // always lives on one device at a time through the Google-signed
                                    // Aimon account, and never shows without it.

    // [mouse]  speeds in physical px per second; scroll in wheel-delta units per second
    double speed;              // default 600
    double max_speed;          // default 2400
    double accel_time;         // seconds to reach max_speed, default 0.45
    double accel_curve;        // easing exponent, default 1.8
    double slow_speed;         // while Shift is held (no acceleration), default 120
    int    magnet;             // ms a held move key pauses the pointer where the cursor
                               // turns into the pointing hand (a link, a button), so it
                               // is easy to stop on; 0-1000, default 200 (0 = off)
    int    magnet_skip;        // ms of holding the move keys after which the magnet
                               // no longer pauses (and a pause ends): a long hold is
                               // heading far; counted from the first key down,
                               // pauses included; 0-5000, default 500
                               // (0 = the magnet pauses however long the key is held)
    double scroll_speed;       // default 1200  (10 notches/s)
    double scroll_max_speed;   // default 4800  (40 notches/s)
    int    smooth_scroll;      // 1 = small steps once per display frame; default 1
    int    alt_scroll;         // 1 = Alt + move keys scroll anywhere, Alt + u/d fast; default 1
    int    alt_scroll_auto;    // 1 = Alt scrolling goes to the nearest scrollable area in
                               // line with the pointer (or the window's dominant area); default 1
    int    scroll_frame;       // 1 = flash a thin frame around the picked area when a scroll
                               // or top/bottom jump is redirected away from the pointer; default 1
    int    alt_nav;            // 1 = Alt + key_left / key_right go back / forward (Alt+Left /
                               // Alt+Right) and Alt + the side scroll keys scroll sideways;
                               // default 1
    int    bare_keys;          // 1 = outside text fields the Alt keys (hint hotkey, Alt
                               // scrolling, back / forward) work without Alt; default 1
    int    bare_hold_ms;       // such a key waits this long for the focus answer before it types,
                               // default 250 (50-500; 0 = never held, it types at once)
    int    auto_alt;           // 1 = where the app never says whether the focus is a text field, g g, Shift + g and
                               // j k d u find out and scroll without Alt (autoalt.h); default 1 (needs bare_keys)
    int    fast_scroll_lines;  // notches per Alt + u/d tap, default 5 (1-50)
    int    scroll_end_tap_ms;  // Alt + g g within this many ms goes to the top (Alt +
                               // Shift + g to the bottom), default 500 (0 = both off)
    int    center_tap_ms;      // key_center twice within this many ms puts the pointer in
                               // the middle of the active window's screen, default 300
                               // (0 = off)
    int    tab_move_tap_ms;    // > > / < < (Shift + . / , twice within this many ms)
                               // outside text fields in a web browser move the tab
                               // right / left (Ctrl+Shift+PageDown / PageUp), default
                               // 1000 (0 = off; needs bare_keys)
    WCHAR  tab_move_skip[256]; // window title parts (| between, any case) where > and <
                               // stay the page's own keys (YouTube's speed), default
                               // L"YouTube"; empty = move the tab everywhere
    int    esc_unfocus;        // Esc in a text field moves the focus to the page, so the
                               // keys without Alt work: 1 = in web browsers (and their
                               // address bar); 2 = also apps built on web content
                               // (Electron, WebView2); 3 = every program, default
                               // (elsewhere the window's focus is cleared; not
                               // terminals); 0 = off. Esc still
                               // reaches the app first (it closes a suggestion list)
    int    hold_unfocus;       // ms: a scroll key (j k u d) held this long in such a text
                               // field takes its letter back, leaves the field like Esc
                               // and scrolls; default 300 (0 = off; needs bare_keys)
    int    alt_unfocus;        // 1 = an Alt key of ours (Alt + j, the hint hotkey, ...)
                               // used in such a text field leaves it like Esc (the
                               // hint hotkey once the hints are done, unless they
                               // clicked into another field), default; 0 = off
    int    zoom_speed;         // percent a second the fingers of an Alt + = / Alt + -
                               // pinch spread or close (10-1000, default 150: x2.5 a
                               // second, which a browser shows as that much zoom)
    double fast_scroll_speed;  // Alt + u/d held, default 3600
    double fast_scroll_max_speed; // default 14400
    UINT key_left, key_down, key_up, key_right;          // h j k l
    UINT key_left_button;      // a  (hold = drag, tap = click, tap tap = double click)
    UINT key_right_click;      // s
    UINT key_middle_click;     // m
    UINT key_drag_toggle;      // v  (press = hold left button, press again = release)
    UINT key_scroll_up;        // u
    UINT key_scroll_down;      // d
    UINT key_scroll_left;      // ,
    UINT key_scroll_right;     // .
    UINT key_scroll_end;       // g  (g g = top, Shift + g = bottom)
    UINT key_center;           // 0  (tap twice = pointer to the middle of the screen;
                               // the key still reaches the app; in mouse mode, and outside
                               // it where the focus is not in a text field)
    UINT key_hints;            // f  (open click hints)
    UINT key_exit;             // i  (leave mouse mode; Esc always works too)
    UINT key_help;             // /  (also shown as ?)
    UINT key_zoom_in;          // =  (with Alt, or Alt + Shift, anywhere, alone in mouse
                               // mode; the defaults also take the number pad's + and -: two fingers
                               // spread around the pointer while held, a touchpad pinch
                               // zoom, not Ctrl + ='s page zoom)
    UINT key_zoom_out;         // -  (the same, the fingers pinching together)

    // [hints]
    WCHAR alphabet[64];        // label chars, default L"asdfhjklqwertuopzxcvbnm":
                               // home row, top row, bottom row; the first
                               // letters begin every two-letter label
    int   cell_size;           // target cell size in px at 100% scaling, default 64
    int   subgrid;             // 1 = refine inside the chosen cell, default 1
    WCHAR subgrid_keys[64];    // rows separated by '/', default L"qwer/asdf/zxcv"
    int   font_size;           // label font px at 100% scaling; 0 = auto (default)
    BYTE  opacity;             // 0-255 for labels and status bar, default 235
    COLORREF label_bg;         // default #FFD633
    COLORREF label_fg;         // default #141414
    COLORREF label_border;     // default #7A5C00
    COLORREF match_fg;         // already-typed chars, default #9C7A10
    int   hint_mode;           // HINT_MODE_*: what the hotkey opens first, default elements
    UINT  key_grid;            // ;  while the hints are open, switches between the element
                               // labels and the grid (0 = off); the hotkey again reloads
                               // what it opened
    int   scan_scope;          // SCAN_MONITOR: every visible window on the monitor (default)
                               // SCAN_WINDOW: only the foreground window and the taskbar
    int   scan_timeout;        // how long to wait for every window's elements before
                               // showing the ones found so far (100-5000 ms, default 400).
                               // The active window's are always waited for, up to 3 s;
                               // with nothing found by then, the hints close.
    int   browser_first;       // 1 = with a browser active (Chrome, Edge, Firefox, Electron),
                               // show its labels as soon as it answered; the other windows'
                               // labels follow as they answer (needs scan_refresh). Default 1;
                               // 0 = wait for every window up to scan_timeout as elsewhere.
    int   scan_refresh;        // while the hints are open, rescan this often so new or moved
                               // elements get labels (0-5000 ms, default 500; 0 = off).
                               // Existing labels never change meaning.
    int   keep_labels;         // 1 = a refresh never moves, retires or lengthens a label
                               // already on screen; new elements get labels in free space,
                               // as many as fit. The hotkey again relabels everything.
                               // Default 1; 0 = labels follow their elements and disappear
                               // with them.
    int   click_return;        // 1 = after a click through the hints the pointer goes back to
                               // where it was, unless mouse mode is on (Alt + label and a
                               // drag's drop still move it there); default 1. 0 = the pointer
                               // stays on the element it clicked.
    int   prescan;             // 1 = scan (hints, Alt scroll targets) once Alt is held, default 1
    int   scan_ahead;          // 1 = scan for the hints as soon as the screen changed (after our
                               // scroll, click or back / forward once the page caught up, after a
                               // scroll the browser reported, after another window came to the
                               // front), so the hotkey finds its labels ready; keys that reach the
                               // app drop that scan. Default 1; 0 = scan on the hotkey only.
    int   scan_split;          // 1 = search the parts of a classic window (its title bar,
                               // list, tree, panes) at the same time, and skip the title
                               // bar's system menu; default 1. 0 = one search per window as
                               // before, which also labels the window icon's system menu.
    int   scan_settle;         // after this program scrolled or clicked, a scan of a Chromium
                               // window (Chrome, Edge, Electron, WebView2) waits at most this
                               // long from then for the page to catch up: Chromium tells UI
                               // Automation about moved and new elements up to 500 ms late,
                               // so an earlier scan labels old positions (0-2000 ms, default
                               // 650; 0 = off). The wait starts with the action itself, not
                               // with the hotkey (hint_page_acted), so a hotkey pressed after
                               // it ended scans at once. See scan_flush.
    int   scan_flush;          // 1 = during that wait, ask the browser to send its changes now
                               // and end it as soon as they are in (about 330 ms after a
                               // scroll instead of 650; back / forward still wait it out), and
                               // wait like that after scrolls the browser reports itself
                               // (mouse wheel, touchpad, keys) too, up to 300 ms; with
                               // scan_watch, also hit test the watched page every
                               // PAGE_FLUSH_MS (30) while the hints are open, so a part a
                               // CSS transition moves in is reported when it ends (hint.c
                               // page_watch, uia_flush_page); default 1. 0 = wait out
                               // scan_settle after our own actions only, never while open.
    int   scan_early;          // after a scroll, start the scan on the first flush that finds
                               // the page in and let the next flush only confirm it, instead
                               // of scanning after that confirmation: 1 = when Windows'
                               // animation effects are off (Chrome then scrolls at once and
                               // the first flush has the page where it stopped), default;
                               // 2 = always; 0 = never.
    int   scan_loading;        // 1 = while the active browser's page is still loading (its
                               // document says busy and holds nothing yet), the hints stay
                               // open up to 10 s instead of 3, say so in the status bar, and
                               // rescan as soon as the browser reports the page's content;
                               // the labels are made afresh then if no label key was typed.
                               // Default 1. 0 = the page is scanned like any other.
    int   pinch_refresh;       // 1 = after an Alt + = / Alt + - pinch, the next scan of that
                               // Chromium window first has the page send its root again
                               // (ScrollIntoView on the page's Document, uia.c pinch_refresh):
                               // Chrome answers the old rects until then. Default 1. 0 = off.
    int   scan_watch;          // 1 = while the hints are open over a Chromium page, the
                               // browser's own report of new, shown or moved content (a
                               // menu, a nav bar, a panel that a script adds) starts a
                               // rescan at once, and its new labels merge in tens of ms
                               // after the page changed. Default 1. 0 = only every
                               // scan_refresh ms (up to half a second later).
    int   scan_focusable;     // 1 = in a browser window, elements that UI Automation calls
                               // keyboard-focusable but that have no clickable control type
                               // or pattern (a div with tabindex whose click handler sits on
                               // an ancestor, a range input) get labels too, unless they are
                               // text, scroll, cover over a quarter of the page or lie
                               // outside it; default 1. 0 = only control types and patterns.
    int   scan_hidden_checkbox; // 1 = in a browser window, a checkbox or radio button a page
                               // hides behind its own label (a 1 px input, the label drawn as
                               // the box) gets the label's box and is clicked there; default 1.
                               // 0 = such inputs are too small for a label.
    int   labels_apart;        // 1 = a label whose box would overlap another label's at all
                               // is drawn to the right of that one (below it at
                               // the screen's edge); the smaller element keeps its corner.
                               // Default 1; 0 = every label at its element's top-left corner.

    // [modules] Aimon's modules, each on or off (the web page's 모듈 card, the tray's
    // 모듈 submenu). Shared by every PC of the account (zsync.c, document `modules`),
    // except record_folder, a path on this PC.
    int   module_vim;          // 1 = the Vim module: every key, hint, scroll, pointer, CapsLock,
                               // touchpad and touch feature above; 0 = all of it off (every key
                               // passes, as if paused, and the pause hotkey does nothing).
                               // Default 1.
    int   module_lock;         // 1 = the keyboard lock module (lock_hotkey); default 1. Works while
                               // Vim is paused or off; 0 = the hotkey is an ordinary key and the
                               // keyboard cannot be locked (switching it off unlocks at once)
    int   module_record;       // 1 = the screen recording module (record_hotkey); default 1
    Hotkey record_hotkey;      // default Ctrl+Alt+R: start a recording (asks what, see
                               // record_mode) or stop the running one; works while Vim is
                               // paused or off
    int   record_mode;         // REC_MODE_*: what record_hotkey records; default ask (a menu:
                               // screen, the window that was in front, only Tailmon)
    int   record_audio;        // 1 = the sound the PC plays goes into the video; default 1
    int   record_mic;          // 1 = the microphone goes into the recording too (README "Screen recording"); default 1
    int   record_mic_gain;      // the microphone's gain, dB, -12..24; default 0
    int   record_audio_kbps;    // AAC bit rate: 96, 128, 192, 256 or 320; default 192 (the PC's encoder stops at 192)
    int   record_tracks;        // REC_TRACKS_*: mix = one sound track, split = the system sound and the microphone apart
    int   record_mic_ns;        // 1 = noise suppression on the microphone (the phone; the PC has none); default 0
    WCHAR record_mic_device[128]; // part of the microphone's name (this PC only); empty = Windows' default
    int   record_fps;          // frames a second, 10-60, default 30
    int   record_cursor;       // 1 = the pointer is drawn into the video; default 1
    WCHAR record_folder[MAX_PATH]; // where videos go; empty = Videos\Aimon (default)
    Hotkey snip_hotkey;        // default Ctrl+Alt+S: the screen snipping tool (snip.c), a part of the record module;
                               // works while Vim is paused or off
    int   snip_mode;           // SNIP_MODE_*: what the tool starts in (it switches with 1-4); default rect
    int   snip_save;           // 1 = the picture is also saved in Pictures\Aimon; default 1 (the clipboard always gets it)
    // 날씨 기분 (module, off by default; the web page's 모듈 tab switches it and sets the
    // city, every device of the account follows: document `modules`; web/agenda.py serves its data)
    int   module_weather;      // 1 = the weather of weather_city leans her mood (rain: rests and grooms more, clear
                               // day: plays more) and may show in the bubble's header
    WCHAR weather_city[48];    // the city typed on the web page (no automatic location); empty = none
    int   weather_line;        // 1 = the weather line in the bubble's header; default 1
    // PC <-> phone tools (aimon_handoff.c, aimon_snap.c; docs/SERVER.md "Handoff"), shared by the account.
    // 클립보드 보내기 is always on inside 파일 보내기 (clip_hotkey / clip_link still sync in `modules`).
    Hotkey clip_hotkey;        // default none: send the clipboard (works while Vim is paused or off)
    int   clip_link;           // 1 = 링크는 바로 열기: a received single http(s) address opens in the default browser; default 1
    int   module_notif;        // 1 = 알림 보기: the phone's notifications (the apps chosen on the phone) show as cards
    int   module_find;         // 1 = 폰 찾기: the bubble item rings the phone
    int   module_battery;      // 1 = 폰 배터리: the phone's battery in the device list and a card at 15 % unplugged
    int   module_snap;         // 1 = 화면 보내기: snap_hotkey snips the screen and sends the picture to the phone
    Hotkey snap_hotkey;        // default Alt+Shift+S
    int   module_tips;         // 1 = 바로가기 추천 (aimon_notes.c): a card, at most one a week, offers a shortcut for an app used
                               // on 5 of the last 7 days; default 1 ([modules] shortcut_tips; PC only, nothing is uploaded)
    // 메모, 바로가기, 알람: on by default. Off only hides; the account's `notes`, `slots` and `alarms` are never written for it
    int   module_note;         // 1 = 메모: the bubble's 메모, its panel and the card when a note's time comes
    int   module_shortcuts;    // 1 = 바로가기: the bubble's shortcut rows, their keys and 바로가기 추천
    int   module_alarm;        // 1 = 알람: the account's alarms ring on this PC (aimon_alarm.c)
    int   module_alarm_wake;   // 1 = an alarm wakes this PC from sleep ([modules] alarm_wake); default 0
    int   module_alarm_slide;  // 1 = a ringing alarm is turned off by a slide ([modules] alarm_slide); 0 = by a tap; default 1
    int   module_note_cal;     // 1 = the 달력 tab in 메모 (aimon_cal.c); 0 hides only the tab, the account's `cal` is kept ([modules] note_cal)
} Config;

enum { REC_MODE_ASK = 0, REC_MODE_SCREEN = 1, REC_MODE_WINDOW = 2, REC_MODE_AIMON = 3, REC_MODE_AUDIO = 4 };   // AUDIO: sound only, an .m4a
enum { REC_TRACKS_MIX = 0, REC_TRACKS_SPLIT = 1 };
enum { SNIP_MODE_RECT = 0, SNIP_MODE_FREE = 1, SNIP_MODE_WINDOW = 2, SNIP_MODE_SCREEN = 3, SNIP_MODES = 4 };

extern Config g_cfg;

void         config_set_defaults(Config *c);
// Loads the settings file into *c (defaults first, then file values).
// If the file does not exist it is created with commented defaults and
// *created is set to TRUE. Returns FALSE only if the file exists but could not
// be read. Problems (unknown keys, bad values) are collected in
// config_warnings(); bad values keep their defaults. A successful load also
// replaces the text shortcut table below.
BOOL         config_load(Config *c, BOOL *created);
const WCHAR *config_path(void);       // full path of the settings file in use (see config.c)
const WCHAR *config_warnings(void);   // L"" if none; one problem per line, from last load
BOOL         parse_key(const WCHAR *s, UINT *vk);        // "h", ",", "CapsLock", "F13", "Comma"...
BOOL         parse_hotkey(const WCHAR *s, Hotkey *out);  // "Alt+F", "Ctrl+Alt+Q", "none"
void         format_key(UINT vk, WCHAR *buf, int cch);   // vk -> display name ("h", "CapsLock", ",")
void         format_hotkey(const Hotkey *hk, WCHAR *buf, int cch);  // "Alt+F"; "none" if unbound
BOOL         parse_clock(const WCHAR *s, int *minute);   // "23:30", "7:05" -> minutes after midnight

// Text shortcuts: the [shortcuts] section of vim.ini, "abbreviation = text".
// Holding Alt and typing the abbreviation types the text when Alt is released.
// Abbreviations are 1-SHORTCUT_ABBR_MAX letters/digits, stored lower case.
// The table is guarded by a lock: every function is safe from any thread.
#define SHORTCUT_ABBR_MAX 31
#define SHORTCUT_TEXT_MAX 4096
#define SHORTCUT_MAX      200
#define SC_PREFIX 0x1   // shortcut_lookup: some abbreviation starts with it
#define SC_EXACT  0x2   // shortcut_lookup: an abbreviation is exactly it
UINT         shortcut_lookup(const WCHAR *abbr, int len);   // SC_* bits, 0 = none
WCHAR       *shortcut_text_dup(const WCHAR *abbr, int len); // malloc'd copy or NULL
int          shortcut_count(void);
// Copies entry i; *text is malloc'd (caller frees). FALSE if out of range.
BOOL         shortcut_get(int i, WCHAR *abbr, int abbr_cch, WCHAR **text);
BOOL         shortcut_abbr_valid(const WCHAR *s);
// Rewrites only the [shortcuts] section of vim.ini with these entries (text
// with real newlines/tabs; it is escaped on write). FALSE if writing failed.
BOOL         shortcuts_save(const WCHAR *const *abbrs, const WCHAR *const *texts,
                            int count);
// Export writes the current shortcuts to a file in the [shortcuts] format.
// Import reads "abbreviation = text" lines (a plain list, or the [shortcuts]
// section of a vim.ini). It returns a malloc'd array (free it with
// shortcut_entries_free) or NULL if the file could not be read; *skipped
// counts lines that are not valid shortcuts.
typedef struct {
    WCHAR  abbr[SHORTCUT_ABBR_MAX + 1];
    WCHAR *text;
} ShortcutEntry;
BOOL           shortcuts_export(const WCHAR *path);
ShortcutEntry *shortcuts_read_file(const WCHAR *path, int *count, int *skipped);
void           shortcut_entries_free(ShortcutEntry *entries, int count);

// ---------------------------------------------------------------------------
// Input (input.c). Runs its own thread (hook + message loop) and a movement
// thread. All functions are safe to call from any thread.

BOOL input_start(void);                 // FALSE if the keyboard hook could not be installed
void input_stop(void);
HANDLE create_high_res_timer(void);     // NULL on versions of Windows without it
void input_set_paused(BOOL paused);     // paused: every key passes through except quit/pause hotkeys
BOOL input_is_paused(void);             // paused, or the Vim module is off ([modules] vim = 0)
DWORD input_last_key_tick(void);         // GetTickCount of the last real key press (any thread)
UINT input_bare_note_key(void);          // the scroll key NOTICE_BARE_UNKNOWN is about, 0 = none yet
BOOL input_vim_on(void);                // the Vim module is on (any thread)
// Keyboard lock: every key is swallowed except the lock hotkey, which unlocks.
void input_set_locked(BOOL locked);
BOOL input_is_locked(void);
// The lock is never silent: notice.c keeps a card on every monitor while input_lock_gen() is not 0 and answers with
// input_lock_shown; without a card for 2 s input.c unlocks, and input_lock_gave_up says so once.
LONG input_lock_gen(void);                    // this lock's number, 0 = not locked (any thread)
void input_lock_shown(LONG gen, BOOL shown);  // that lock's card is up, or is not (any thread)
BOOL input_lock_gave_up(void);                // reads and clears
// A modifier is physically down by the hook's own key state, which also
// sees the modifiers the lock (or a hotkey) swallowed from GetAsyncKeyState.
BOOL input_modifier_held(void);
void input_set_mouse_mode(BOOL on);
BOOL input_mouse_mode_active(void);
BOOL input_mouse_hook_active(void);       // atomic snapshot for the secretary window
BOOL input_window_cloaked(HWND hwnd);     // DWM-cloaked, e.g. on another virtual desktop
BOOL input_left_button_held(void);      // a drag is in progress (via hold-a or v)
int input_secretary_motion(void);       // current held move/scroll, or 0; atomic snapshot
void input_forward_wheel(POINT point, UINT message, WPARAM keys_and_delta);
// Key capture for the hint overlay: while on, every non-modifier key is
// swallowed and posted to the main window as WM_APP_HINT_KEY. The hook turns
// capture on by itself at the moment it posts WM_APP_HINT_OPEN (so fast typing
// after the hotkey is not lost); hint.c turns it on when opened another way
// and off when it closes.
void input_set_key_capture(BOOL on);
void input_config_changed(void);
void input_own_window_front(void);    // UI thread: one of our windows took the foreground
void input_pointer_refresh(void);      // any thread: decide again whether the pointer hides        // g_cfg was reloaded
// An administrator window has the foreground and this build has no UIAccess, so none of its keys reach the hook
// and Windows drops our injected input (the touchpad switch too): mouse mode is off and the pointer shown meanwhile.
BOOL input_admin_front(void);
// UI thread, INPUT_WATCH_TIMER (1 s): pings the input thread; TRUE once it has not answered for INPUT_STALL_MS of
// waking time (silent_ms = how long). The hook, the MOUSE pill and the CapsLock check all live on that thread.
BOOL input_watchdog_tick(DWORD *silent_ms);
void input_stall_where(WCHAR *out, int cch);   // the stuck input thread's place, for the stall line
// Types text into the focused window (KEYEVENTF_UNICODE; \n = Enter, \t = Tab).
// Text shortcuts use it only with shortcut_method = type (see snippet_insert).
void input_type_text(const WCHAR *text);
// Milliseconds since this program last scrolled, clicked or went back or
// forward (INFINITE if it never did); kind gets PAGE_SCROLL, PAGE_CLICK or
// PAGE_NAV (back / forward) and pt where it happened, physical screen px
// (the cursor for PAGE_NAV; either may be NULL). The hints wait for browsers
// to catch up; each action also posts WM_APP_PAGE_ACTED (once per burst) so
// that wait starts right away.
enum { PAGE_SCROLL = 1, PAGE_CLICK = 2, PAGE_NAV = 3 };
DWORD input_since_page_action(int *kind, POINT *pt);

enum { BTN_LEFT = 0, BTN_RIGHT = 1, BTN_MIDDLE = 2 };
void mouse_move_to(POINT pt);                          // absolute, physical px
void mouse_click_at(POINT pt, int button, int count);  // count 1 = click, 2 = double click

// ---------------------------------------------------------------------------
// Hint overlay (hint.c). All functions run on the main/UI thread.

struct ClickList;

void hint_init(HINSTANCE inst);
void hint_shutdown(void);
void hint_open(void);                   // on the monitor under the cursor
// WM_APP_HINT_PREPARE: ALT = the hotkey's modifiers went down, scan before
// it completes; CANCEL = it will not follow; FORGET = keys reached the app.
enum { HINT_PREPARE_CANCEL = 0, HINT_PREPARE_ALT = 1, HINT_PREPARE_FORGET = 2 };
void hint_prepare(int what);
void hint_close(void);
BOOL hint_is_open(void);
void hint_on_key(UINT vk, UINT mods);
void hint_on_elements(struct ClickList *list);  // WM_APP_ELEMENTS; always frees list
void hint_hotkey_again(void);           // reload: rescan the elements, or reset the grid
void hint_page_acted(void);             // WM_APP_PAGE_ACTED: start waiting for the page now
void hint_flush_done(BOOL reached, UINT seq);  // WM_APP_FLUSH_DONE: a flush came back

// ---------------------------------------------------------------------------
// Clickable elements (uia.c). UI Automation runs on its own MTA worker thread;
// never on the UI thread (querying our own windows from there can deadlock).

typedef struct {
    RECT  rc;       // element bounds, physical screen px, clipped to the monitor
    POINT click;    // visible point inside rc to click (physical screen px)
} ClickTarget;

// The secretary is a native click target. Only the focus check is used by the
// keyboard hook; it never sends a message or waits.
void secretary_init(void);
void secretary_shutdown(void);
void secretary_config_changed(void);
// The active Aimon (docs/SPECIES.md 8): whoami/status give the form, the presence cares about exp. The UI thread
// asks aimon_packs.c to fetch a form's pack on demand and, once it is cached, swaps the pet in place.
void secretary_set_active_form(const char *form, const char *line, int stage, const char *pet);
void secretary_bubble_moved(int seq, BOOL ok, const WCHAR *layout);   // the server's answer to a bubble button's move (aimon_bubble_move)
BOOL secretary_bubble_key_text(const char *cur, const char *id, char letter, char *out, int cch);   // worker thread: the layout `cur` with a button's letter (aimon_net.c's `put` fallback)
BOOL secretary_pet_with_bubble(const char *obj, const char *text, char *out, int cch);   // worker thread: the pet document's JSON with its `bubble` set
void secretary_apply_pack(const char *form, const void *pack, size_t pack_len, const char *clips, size_t clips_len);
const char *secretary_active_form(void);       // the form the pet shows now ("nyamo" before any answer)
const char *secretary_requested_form(void);    // the form wanted from the account (the swap target once ready)
// aimon_packs.c: fetch a form's pack from the rolling `latest` release on demand, verify it against packs.json,
// cache it in %APPDATA%\Aimon\packs and hand it to secretary_apply_pack (WM_APP_PACK_DONE). The worker does the
// download; the UI thread asks (aimon_packs_want) and retries on PACK_TIMER after a failure. A form with no pack
// falls back to the nearest form of its line at or below stage 2, else Nyamo (the bundled pack).
void aimon_packs_start(void);
void aimon_packs_stop(void);
void aimon_packs_want(const char *form, const char *line, int stage);
void aimon_packs_on_done(LPARAM lp);
void aimon_packs_on_timer(void);               // PACK_TIMER: a retry after a failed download
void secretary_dismiss(void);
BOOL secretary_has_focus(void);
UINT secretary_card_menu(HMENU menu, POINT at, HWND owner);   // a menu as a bubble-style card; returns the command or 0
#define SECRETARY_PET_CLASS L"VimMouseSecretary"
BOOL secretary_modifiers_down(void);   // actual Windows key state, outside hooks
BOOL secretary_route_button(UINT message, POINT screen); // mouse hook, no blocking
// Movement thread, right before it injects a wheel: when the pointer is over her, she turns click-through for
// the wheel (Chromium drops a wheel whose point is over another window) and stays touchable otherwise.
void secretary_wheel_passthrough(POINT at);
void secretary_reset_buttons(void);    // input thread after the mouse hook is removed
enum { SECRETARY_MOVE = 1, SECRETARY_SCROLL, SECRETARY_HINT, SECRETARY_CLICK,
       SECRETARY_ACTION, SECRETARY_MODE, SECRETARY_SCROLL_UP, SECRETARY_SCROLL_DOWN };
void secretary_command(int command);    // asynchronous, safe on the low-level hook
void secretary_hint_reaction(void);     // UI thread, immediately before opening hints
BOOL secretary_farewell(void);          // play a wave before a normal user quit
BOOL secretary_shortcut_valid(const SecretaryShortcut *slot);
BOOL secretary_save_setting(int slot, const SecretaryShortcut *entry, int roam);
BOOL secretary_save_slots(const SecretaryShortcut *slots);   // every slot at once (SECRETARY_SLOTS entries; the bubble's reorder)
// Pins and use counts of the shortcut slots (the bubble lists pinned first, then the most used; synced in the `slots`
// document's `meta`, zsync.c). Kept in the registry, not the settings file: they change on every click.
int  slotmeta_uses(int slot);
BOOL slotmeta_pinned(int slot);
void slotmeta_used(int slot);                     // a shortcut was opened
void slotmeta_toggle_pin(int slot);
void slotmeta_set(int slot, BOOL pin, int uses);  // from the account (zsync.c); no sync is scheduled
void slotmeta_reorder(const int *from);           // the shortcuts moved: slot i takes slot from[i]'s pin and count
BOOL secretary_save_flag(const WCHAR *key, int value); // [secretary] key = 0/1 (-1 = system)
// Writes `key = value` once into [section] of the settings file: in place of the key's first line there (under its
// comment), else right after the section's header (the section is added at the end when missing); older copies of
// the key there are dropped. UI thread.
BOOL config_save_value(const WCHAR *section, const WCHAR *key, const WCHAR *value);
void config_migrate_touchpad(Config *c);   // main.c, once after the first load: an old file's touchpad_off = 1 -> 0
const WCHAR *record_mode_name(int mode);   // REC_MODE_* -> "ask", "screen", "window", "aimon", "audio"
int  record_mode_parse(const WCHAR *s);    // the same back; -1 if unknown
const WCHAR *record_tracks_name(int t);    // REC_TRACKS_* -> "mix", "split"
int  record_tracks_parse(const WCHAR *s);  // the same back; -1 if unknown
const WCHAR *snip_mode_name(int mode);     // SNIP_MODE_* -> "rect", "free", "window", "screen"
int  snip_mode_parse(const WCHAR *s);      // the same back; -1 if unknown
// The pet window's picture for the screen recorder (secretary.c present(), UI thread):
// premultiplied BGRA, top-down, w x h at screen point `at`, drawn at `opacity`.
// Cheap when no recording wants it.
void recorder_pet_frame(HWND wnd, const void *pixels, int w, int h, POINT at, BYTE opacity);

// aimon_net.c: this PC on the Aimon server (docs/SERVER.md). Identity in %APPDATA%\Aimon\device.
// The API is on the VM since the move off Apps Script (web/api/aimon-api.mjs, docs/SERVER.md "The API on the VM"); the Google
// sign-in page (server-login) stays on script.google.com, and an answer "moved:" from a frozen Apps Script is only a failed call.
#define AIMON_HOST L"aimon-132-145-120-208.sslip.io"
#define AIMON_PATH L"/api"
// the web page's own host (the Oracle VM, web/Caddyfile); webCode's `web` link must start with it
#define AIMON_WEB_PAGE "https://aimon-132-145-120-208.sslip.io/"
// the relay (web/relay.py, docs/SERVER.md "Relay") is on the same host, under /relay/ (tailmon_presence.c)
#define AIMON_WEB_HOST L"aimon-132-145-120-208.sslip.io"
typedef struct { char key[96]; char device[48]; char account[48]; char email[128]; } AimonId;  // email: "" before Google sign-in
typedef struct { char *p; size_t len, cap; BOOL failed; } AimonBuf;
enum { AIMON_RES_LOGIN = 1, AIMON_RES_WHO, AIMON_RES_WEB, AIMON_RES_FORM, AIMON_RES_FEED, AIMON_RES_BUBBLE, AIMON_RES_WEB_WAIT };
BOOL  aimon_identity(AimonId *out);               // any thread; FALSE when this PC never signed in
BOOL  aimon_signed_in(void);                      // any thread: an identity with a Google address (Aimon needs it)
void  aimon_net_start(void);                      // UI thread, at start: not signed in -> the account window asks
char *aimon_post(const char *body, char *why, int cch);   // workers only: malloc'd answer or NULL
BOOL  aimon_ok(const char *resp, char *why, int cch);     // {"ok":true}; an auth error drops the identity
void  aimon_buf_str(AimonBuf *b, const char *s);
void  aimon_buf_json(AimonBuf *b, const char *s);
int   aimon_device_count(void);                   // devices in the account (0 = not known yet)
void  aimon_set_device_count(int n);              // any thread
void  aimon_on_done(LPARAM lp);                   // WM_APP_AIMON_DONE
void  aimon_login_start(void);                    // UI thread: Google sign-in in the browser; -> balloon
BOOL  aimon_login_running(void);
void  aimon_who_refresh(void);                    // reads the account (whoami); -> aimon_pair_show_account
void  aimon_feed(void);                           // UI thread: one meal for the active Aimon (server `feed`); -> balloon, form refresh
BOOL  aimon_bubble_move(const char *id, const char *ref, BOOL after, int seq);   // UI thread: server `bubbleMove`; -> secretary_bubble_moved
BOOL  aimon_bubble_key(const char *id, char key, int seq);   // UI thread: server `bubbleKey` (a letter for a button); -> secretary_bubble_moved
void  aimon_form_refresh(void);                   // reads the active Aimon's form (whoami `aimon`); -> aimon_packs_want
void  aimon_web_open(void);                       // UI thread: the Aimon web page, signed in, in its own window (aimon_web.c)
void  aimon_web_open_at(const char *page);        // the same at a part of it ("shop"; a string that stays valid)
void  aimon_web_sign_in_again(void);              // UI thread: the web window's page lost its session: a fresh one-time code
// aimon_web.c: 아이몬 메뉴 in Aimon's own window (WebView2), a second process `Aimon.exe --web`
int   aimon_web_main(void);                       // main(): `--web`, the window's process
BOOL  web_client_usable(void);                    // the WebView2 runtime is there (and this is the 32-bit build)
HWND  web_client_window(void);
BOOL  web_client_show(void);                      // UI thread: raises the window there; FALSE: none
BOOL  web_client_start(void);                     // UI thread: starts its process on a thread (it shows at once); TRUE: starting or there
BOOL  web_client_wait_start(DWORD wait_ms);       // not the UI thread: waits for that start (CreateProcess); FALSE: still in it
BOOL  web_client_deliver(const char *url, DWORD wait_ms);   // not the UI thread: the window shows this address of the page
#define WEB_START_WAIT_MS (5 * 60 * 1000)        // the start waited for at most: Windows' check of a new build took 58-177 s
void  web_client_stale(BOOL quit);                // a new Aimon: an old window quits once hidden (quit: at once)
void  aimon_identity_changed(BOOL new_account);   // UI thread: restart sync and presence with the identity
// aimon_pair.c: the "Aimon 계정" window (UI thread): account, EXP, devices, Google sign-in, the web page.
void  aimon_pair_open(void);
void  aimon_pair_show_account(BOOL ok, const char *email, long long exp, long long coins, int devices,
                              const char *lines, const char *why);
void  aimon_pair_logged_in(BOOL ok, const WCHAR *text);
BOOL  aimon_pair_message(MSG *m);

// zsync.c: the 바로가기 slots 1-9 shared by every device of this PC's Aimon account (the server's `slots`
// document); all on the UI thread.
void zsync_start(void);           // after secretary_init: first sync in 3 s
void zsync_config_changed(void);  // after every settings reload: sync soon if the slots changed
void zsync_on_timer(void);        // ZSYNC_TIMER
void zsync_on_done(LPARAM lp);    // WM_APP_ZSYNC_DONE
void zsync_kick(void);            // the slots changed on the server: sync soon
void zsync_reset_base(void);      // this PC joined another account: the next sync seeds again
// zlinks.c: the account's shortcuts beyond the 30 numbered slots (docs/SERVER.md "Shortcuts"): this PC's programs (`pc`) and the
// web shortcuts past slot 30, up to ZLINK_MAX, as extra rows of the bubble (secretary.c numbers them SECRETARY_SLOTS + i).
#define ZLINK_MAX 300
#define ZLINK_KEEP (ZLINK_MAX + SECRETARY_SLOTS)   // the list kept: the numbered slots' own links come with the extras
#define ZLINK_LABEL_MAX 80
#define ZLINKS_DONE_WPARAM 1   // WM_APP_ZSYNC_DONE with this wParam is zlinks_on_done's
typedef struct {
    char id[12];                 // the link's id on the server
    WCHAR label[ZLINK_LABEL_MAX];
    WCHAR *target;               // a program's path (or shell:AppsFolder id), or a web address
    BOOL pin, pc, foreign;       // foreign: a program another PC added (asks once before it runs here)
    int pending;                 // zlinks_add_web's row: 1 = the server has not answered, 2 = it said yes but no list has shown the row yet; either way not pinned, moved, counted or deleted
    int uses;
    char fold[12];               // the folder it is in ('' = none)
    int frank;                   // the folder's place in the tree's pre-order (0 = none): the second key of the shared order
    double ord;                  // its place among the folder's shortcuts (the third key; the id is the fourth)
} ZLink;
void zlinks_start(void);                         // after aimon_net_start
void zlinks_reset(void);                         // the account switched: the list and its change number are the other account's
void zlinks_sync(void);                          // soon: reads the list again when the account's change number moved
void zlinks_on_done(LPARAM lp);                  // WM_APP_ZSYNC_DONE, wParam ZLINKS_DONE_WPARAM
int  zlinks_count(void);                         // UI thread
const ZLink *zlinks_at(int i);
void zlinks_set_for_test(const ZLink *list, int n);   // tools/bubble_preview.c
void zlinks_used(int i);                         // a click: counted on the account
void zlinks_pin(int i, BOOL pin);
BOOL zlinks_move(int i, const char *after_id, double ord);   // dragged: just after link `after_id` ('' = first of its folder); the row takes `ord` now
BOOL zlinks_delete(int i, char *id, int cch);    // moved to the trash; id for zlinks_restore (the bubble's 실행 취소)
void zlinks_restore(const char *id);
BOOL zlinks_run(int i);                          // a program: on a worker thread, asks once for another PC's; FALSE: not a program
void zlinks_add_program(void);                   // a file picker on a worker thread, then the account's list
void zlinks_add_web(const WCHAR *label, const WCHAR *url);

// The secretary's presence across devices. tailmon_presence.c (PC side) calls
// these; the lead implements them in secretary.c. All on the UI thread.
void secretary_presence_leave(BOOL teleport);       // teleport out (or vanish at once) and hide
void secretary_presence_arrive(const char *state_json, BOOL teleport); // teleport in or resume here
int  secretary_presence_state(char *buf, int cap);      // length of a JSON object <= cap, 0 if none
BOOL secretary_presence_hidden(void);           // she is hidden by a leave (or was never shown)
// How long a card stays (Kim 2026-12-04: "when achievement alert or other alert appears, it never closes until i click 닫기. set time
// limit so after that close automatically"): a plain note (a parcel's "file arrived" line) closes after SECRETARY_NOTE_MS, a card with
// an action button (a received file, a note or 달력 reminder card) after SECRETARY_NOTE_ACTION_MS. The countdown
// pauses while the pointer is over the card; closing by time is closing by 닫기 (the owners see the card gone). The phone's
// PetBubble.NOTE_MS / NOTE_ACTION_MS are the same two numbers.
#define SECRETARY_NOTE_MS         8000
#define SECRETARY_NOTE_ACTION_MS  20000
void secretary_note_show(const WCHAR *when, const WCHAR *title, int life_ms); // the card beside her ("10분 뒤", the title); same card = stays, its countdown goes on
void secretary_note_hide(void);                 // the card goes (dismissed, or the module is off)
BOOL secretary_save_lang(int lang);                 // writes [secretary] lang (0 auto, 1 ko, 2 en, 3 ja)
#define BUBBLE_THEMES 5   // 말풍선 테마: the number of themes, 0 = the default (secretary.c bubble_themes; the names are THEMES_ in server/Code.js)

BOOL secretary_note_shown(void);                // the card is up (a click or its time dismisses it)
// A received file's card (aimon_parcel.c): title = the name, when = "a file arrived", sub = who sent it, a button that shows the folder.
// The same card is a note's (aimon_notes.c: the note's text, 완료) and a shortcut tip's (넣기, and 괜찮아요 = never again).
enum { SECRETARY_CARD_FILE = 1, SECRETARY_CARD_DOWNLOAD = 2, SECRETARY_CARD_LINK = 3, SECRETARY_CARD_TEXT = 4, SECRETARY_CARD_NOTE = 5, SECRETARY_CARD_TIP = 6, SECRETARY_CARD_ALARM = 7, SECRETARY_CARD_EVENT = 8, SECRETARY_CARD_ALARM_PRE = 9, SECRETARY_CARD_SNIP = 10 };   // DOWNLOAD (aimon_aware.c): its button shows the finished download; LINK / TEXT: aimon_handoff.c (the button of LINK opens the address); NOTE / TIP: aimon_notes.c; ALARM_PRE: an alarm coming up (aimon_alarm.c), its button skips that ring once; ALARM: aimon_alarm.c (a ring's has a button, no time limit and stays through clicks elsewhere on it; a missed alarm's has none)
typedef struct {
    int kind;                          // SECRETARY_CARD_*
    int life_ms;                       // how long it stays; 0 = SECRETARY_NOTE_ACTION_MS
    WCHAR close[16];                   // the small label at the right ("" = 닫기); a click on it is notes_card_click(kind, 1)
    WCHAR when[24];                    // the accent line
    WCHAR title[128];                  // the main text
    WCHAR sub[64];                     // the small line
    WCHAR button[24];                  // the button label ("" = none)
    WCHAR button2[24];                 // a second button beside it ("" = none; ALARM_PRE: 오늘 끄기, alarm_pre_click(2))
} SecretaryCard;
void secretary_card_show(const SecretaryCard *card);   // nothing while an alarm's card rings, but for that card itself
BOOL secretary_pre_card_shown(void);     // the upcoming-alarm card (SECRETARY_CARD_ALARM_PRE) is the one on show
void secretary_pre_card_hide(void);             // the upcoming-alarm card (SECRETARY_CARD_ALARM_PRE) goes when it is the one on show
void secretary_alarm_card_hide(void);           // a ring ended: its card goes, another's stays
// aimon_alarm.c: 알람 (docs/SERVER.md "알람"). The UI thread rings, a worker talks to the server.
void alarm_start(void);                         // end of tailmon_presence_start
void alarm_stop_begin(void);                    // tailmon_presence_stop: the worker is told to stop (no wait)
int  alarm_stop(DWORD until);                   // tailmon_presence_stop: the worker ends; returns 1 if it did not by `until`
// aimon_calrem.c: the 달력 tab's reminders as her card (calList's `fires`); the notes worker polls, notes_on_timer shows.
void calrem_init(void);                         // notes_start
void calrem_done(void);                         // notes_stop, after the worker ended
void calrem_poll(void);                         // the notes worker, every pass while she is here (it asks about once a minute)
void calrem_on_timer(BOOL can_show);            // UI thread, every 3 s: can_show = she is here, no other card, no bubble, no panel
void calrem_card_click(int which);              // secretary.c: the card's 열기
void calrem_config_changed(void);               // [modules] note / note_cal switched off: the card goes
void alarm_step(void);                          // UI thread: rings what is due, ends what was ended, sets its own timer again
void alarm_wake(void);                          // any thread: the account's `alarms` document changed, or the PC slept
BOOL alarm_ringing(void);                       // UI thread
BOOL alarm_can_open(void);                      // signed in with Google and the module is on: the bubble offers 알람
BOOL alarm_proof_locked(void);                  // UI thread: a 잠결 끄기 방지 alarm rings, waits or comes within 8 h: the 알람 module stays on
void alarm_pre_click(int which);               // the upcoming-alarm card's 지금 끄기 (0), 열기 (1) or 오늘 끄기 (2)
void alarm_off_today(BOOL on);                  // UI thread: 오늘 끄기 (every alarm of the account silent until the next 0:00) or, FALSE, 다시 켜기; queued, survives a restart
long long alarm_off_until(void);                // server-clock ms the alarms stay off until, 0 = on
void alarm_off_to(long long until);             // UI thread: every alarm silent up to `until` (0:00 of the day they ring again, server clock); queued as alarm_off_today
void clock_iana_zone(char *out, size_t cch);    // this PC's time zone as an IANA name ("" = unknown)
void alarm_card_click(int which);               // the card's 끄기 (0; a click on the balloon too) or 다시 알림 (1), or 끄기 after the sums (2: sent with mission 1)
void alarm_card_snooze(int mins);               // the ring window's 다시 알림 for 5, 10, 15 or 30 minutes
void alarm_guard_mode(void);                    // --alarms process: it rings in the ring window and owns the alarms while no Aimon runs
void alarm_session_ending(void);                // Windows is signing out or shutting down: quitting starts no guard
BOOL alarm_guard_idle(void);                    // guard: nothing left to ring or to send (it may end)
BOOL alarm_guard_asked(void);                   // guard: the program started later asked for the alarms and is there
void alarm_guard_set_balloon(void (*fn)(const WCHAR *title, const WCHAR *text));   // guard: how a missed alarm is told (its own tray icon)
BOOL alarm_next_text(WCHAR *out, int cch);      // guard: the next time an alarm rings on this PC ("12:30", with the day when not today)
BOOL alarm_guard_started(void);                 // guard: the alarms are its own (the ownership came); FALSE: leave
BOOL alarm_exe_path(WCHAR *out, int cch);       // aimon_alarm_sched.c: this program's own file name (not .old / .new)
BOOL startup_task_apply(BOOL on);                   // aimon_alarm_sched.c, worker only: registers or deletes the per-user sign-in task "Aimon" (Start with Windows)
BOOL startup_task_target(WCHAR *out, int cch);      // the program that task starts (a file read, UI thread safe); FALSE when there is no task
BOOL startup_task_apply_named(const WCHAR *task, const WCHAR *exe, BOOL on);   // tests: another name and program
BOOL startup_task_target_named(const WCHAR *task, WCHAR *out, int cch);
// aimon_tone.c: an alarm's own music (F4): the file's cache, the part decoded to a WAV, the preview
#define TONE_MAX_MS 180000                      // a part is at most 3 minutes
typedef struct { char k[65]; char n[96]; long long s, e; } AlarmTone;   // the server's `tone`: file hash (SHA-256 hex), name, part start / end in ms
BOOL tone_hex_ok(const char *k);
const char *tone_ext(const char *name);         // "mp3" "m4a" "aac" "wav" "flac" from a file name, NULL for anything else
BOOL tone_valid(const AlarmTone *t);
BOOL tone_dir(WCHAR *out, int cch);             // <settings dir>\tones
BOOL tone_path(const AlarmTone *t, WCHAR *out, int cch);   // <settings dir>\tones\<k>.<ext>
BYTE *tone_decode(const WCHAR *file, long long s_ms, long long e_ms, DWORD *len, char *why, int cch);   // the part as a malloc'd WAV, NULL + why
void tone_wav_scaled(const BYTE *src, DWORD len, BYTE *dst, double gain);   // dst = src with every sample times gain
BOOL tone_file_hash(const WCHAR *path, char out[65]);
BOOL tone_cached(const AlarmTone *t);           // the file is in the cache with the right hash
BOOL tone_fetch(const AlarmTone *t, int slot, char *why, int cch);   // worker: alarmToneGet, download, hash check
void tone_preview(const WCHAR *file, long long s, long long e);      // decode on its own thread, play once
void tone_preview_stop(void);
void tone_init(void);                           // once, UI thread, before any preview or ring worker: the lock and Media Foundation
typedef struct TonePlayer TonePlayer;           // a decoded part on its own waveOut handle
TonePlayer *tone_player_start(const BYTE *wav, DWORD len, BOOL loop, BOOL rise, DWORD elapsed_ms);   // copies the WAV
void tone_player_stop(TonePlayer *p);
BOOL tone_player_alive(TonePlayer *p);          // FALSE: its thread ended (the device failed, or a preview played out)
double tone_rise_gain(DWORD ms, BOOL rise);
DWORD tone_pcm_fill(const BYTE *wav, DWORD len, DWORD *pos, short *out, DWORD frames, BOOL loop, double g0, double g1);
void tone_ring_state(BOOL on);
BOOL tone_parse(const char *obj, AlarmTone *t);   // the `tone` of the alarm object at obj; FALSE: none or not valid
void tone_peaks_add(BYTE *bars, int nbars, long long total, long long frame0, const short *pcm, int frames, int ch);
void tone_peaks_norm(BYTE *bars, int nbars);
BOOL tone_peaks(const WCHAR *file, BYTE *bars, int nbars, long long *dur_ms);   // worker: peak bars of the whole file
long long tone_duration_ms(const WCHAR *file);   // the length of the sound in a file, 0 = unknown
BOOL tone_adopt(const WCHAR *file, AlarmTone *t, const char **why);   // a chosen file -> its whole tone, the file copied into the cache; why: "kind" "size" "read"
int  tone_upload(const WCHAR *file, const AlarmTone *t, int slot, char *why, int cch);   // worker: 1 stored, 0 later (why), -1 refused
BOOL alarm_sched_apply(const long long *utc_ms, int n, BOOL wake);   // worker only: the Task Scheduler backstop; n < 0 removes it
// aimon_alarm_trace.c: the morning-after trail (alarm-trace.log, read by tools/alarm_trace.py); a failed write is dropped
void alarm_trace(long long now_ms, const char *step, const char *id, long long fire, const char *fmt, ...);   // queued: any thread, no file work in the call
BOOL alarm_trace_flush(DWORD ms);                    // waits at most this long until the lines so far are written
void alarm_trace_volume(long long now_ms, const char *id, long long fire);   // the default output's volume, from a thread of its own
void alarm_trace_power(BOOL resume);                 // the PC goes to sleep / woke
BOOL alarm_trace_phone(const char *text);             // worker: the phones' trails, whole, into alarm-trace.log.phone
void alarm_trace_guard(void);                        // this process is the guard
// aimon_alarm_ring.c: the ringing alarm's own window (the guard's, and the slide / sums of the program)
typedef struct { WCHAR title[128], when[24], sub[64]; BOOL snooze, slide, mission; int sums; } AlarmRingView;   // sums: how many end a mission ring (0 = 3)
void alarm_ring_show(const AlarmRingView *v);   // UI thread: show or refresh
void alarm_ring_hide(void);
BOOL alarm_ring_visible(void);
BOOL alarm_ring_message(MSG *msg);              // the message pump: the sums' edit box takes Enter here (TRUE = handled)
int  alarm_guard_main(void);                    // aimon_alarm_guard.c: `Aimon.exe --alarms`; the exit code
// aimon_clock.c: the bubble's 알람 window (alarms and timers edited in place)
void clock_open(void);                          // UI thread: opens the window (a second call closes it)
BOOL clock_shown(void);                         // UI thread: the window is up
BOOL clock_can_open(void);                      // as alarm_can_open
void clock_identity_changed(void);              // aimon_identity_changed: the window and its queue start over
void clock_wake(void);                          // any thread: the account's `alarms` changed, read them again while the window is open
void clock_stop_begin(void);                    // tailmon_presence_stop: its worker is told to stop (no wait)
int  clock_stop(DWORD until);                   // tailmon_presence_stop: the window closes, the worker ends; returns 1 if it did not by `until`
// aimon_notes.c: 메모 and 바로가기 추천 (docs/SERVER.md "메모"; the tip is PC only and stays on this PC)
void notes_start(void);                         // end of tailmon_presence_start: the worker
void notes_stop_begin(void);                    // tailmon_presence_stop: the worker is told to stop (no wait)
int  notes_stop(DWORD until);                   // tailmon_presence_stop: the worker ends, nothing is written after; returns 1 if it did not by `until`
void notes_on_timer(void);                      // tailmon_presence_on_timer, every 3 s: the due note's card, the tip, the foreground app's day
void notes_config_changed(void);                // UI thread: [modules] note / shortcuts switched off closes the panel and its cards
void notes_wake(void);                          // any thread: the account's `notes` document changed
// aimon_cal.c: the notes panel's 달력 tab (docs/SERVER.md "달력"); its own worker thread, tailmon_call slot 6
void cal_wake(void);                            // any thread: the account's `cal` document changed (the long poll's `docs.cal`)
void cal_stop_begin(void);                      // tailmon_presence_stop: the worker is told to stop (no wait)
int  cal_stop(DWORD until);                     // tailmon_presence_stop: the worker ends; returns 1 if it did not by `until`
BOOL notes_can_open(void);                      // signed in with Google: the bubble offers 메모
void notes_open(void);                          // the bubble's 메모: the notes panel (a second call closes it)
int  notes_targets(const RECT *monitor, ClickTarget *out, int room);   // UI thread: the open panel's circles, rows, chips and buttons (click hints skip our own process)
void notes_open_day(const char *day);            // aimon_calrem.c's 열기: the 메모 panel on the 달력 tab at that day (YYYY-MM-DD)
void notes_card_click(int kind, int which);     // secretary.c: a note card's 완료 / a tip card's 넣기 (which 0) or 괜찮아요 (1)
void secretary_set_weather(const char *mood, const WCHAR *line); // 날씨 기분: mood "rain" / "clear" / "" for her routines, line for the bubble's header
BOOL secretary_presence_offscreen(void);        // hidden and the walk off is over: nothing of her is on screen
// Parcels (docs/SERVER.md "Parcels"; aimon_parcel.c). The core's bag: phase 1 puts it on, 3 she wears it already, 2 takes it off, 0 ends a phase.
// No-ops while she is not shown here.
void secretary_parcel(int phase);               // tm_core_parcel on the shown core
int  secretary_parcel_state(void);              // tm_core_parcel_state: 0 none, 1 the clip plays, 2 it has played; 0 when not shown
BOOL secretary_pet_bounds(RECT *r);              // her sprite on screen (physical px); FALSE when she is not on screen
BOOL secretary_pet_anchor(POINT *at);           // a screen point beside her (where a menu for her opens); FALSE when she is not on screen
void secretary_presence_recall(void);          // hers and shown, but nothing of her on a monitor: walk her back in
DWORD *secretary_still_picture(int *width, int *height); // the shown form's standing drawing (malloc'd BGRA), or NULL

// aimon_report.c: opt-in crash and performance reports to Aimon's own server (docs/SERVER.md "Operations"), sent only
// while the account's `reports` setting is on.
void report_start(void);                       // after zsync_start: the worker looks at the setting in 90 s, then every 6 hours
void report_frame(void);                       // UI thread, once per painted frame (counts frame times)
void report_queue_crash(const char *text);     // UI thread, at start: the last run crashed (kept until the account says yes)

// aimon_widget.c: the summon widget, a small orb on screen while she is on another device; a press summons her here
// (Kim 2026-12-03: "leave small modern designed widget on the screen when not on the screen"). UI thread.
void aimon_widget_init(void);       // after secretary_init and tailmon_presence_start
void aimon_widget_shutdown(void);   // before secretary_shutdown

// tailmon_presence.c: the pet on one device at a time across this account's PCs
// and phone (the Aimon server's presence document). Fail closed: she shows only while
// this PC is signed in with Google, owns her, the last holder let her go (`clear`) and
// a renew confirmed it within the last minute. Also publishes the tray menu for the web
// page and runs its commands. HTTP runs on worker threads; the UI thread applies answers.
// TP_EV_AWAY: sleep, lock or display off; the holder parks her (gives up its lease) so the phone takes her at once
// TP_EV_TOUCH: input while she is free (parked or nobody's): the PC takes her at once (`wake`)
// TP_EV_SUSPEND: the PC goes to sleep; parks her like TP_EV_AWAY and hides her (a sleeping PC cannot hear another
//   device take her, so she would show on two screens at the wake)
enum { TP_EV_UNLOCK = 1, TP_EV_RESUME, TP_EV_ON, TP_EV_OFF, TP_EV_INPUT, TP_EV_AWAY, TP_EV_TOUCH, TP_EV_SUSPEND };
void tailmon_presence_start(void);          // after secretary_init and zsync_start
void tailmon_presence_stop(void);           // before secretary_shutdown; bounded waits
void tailmon_presence_config_changed(void); // after every settings reload
void tailmon_presence_event(int ev);        // TP_EV_*: session unlock, resume, secretary on/off
void tailmon_presence_on_timer(void);       // TAILMON_TIMER: renew and periodic checks
void tailmon_presence_send(void);           // tray "send to phone": send her to the phone
void tailmon_presence_summon(void);         // tray / bubble "Aimon 소환": bring her to this PC
void tailmon_presence_dismiss(void);        // bubble "소환 해제": she leaves every screen until a 소환 (the summon icon shows)
BOOL tailmon_presence_can_dismiss(void);    // she is shown on this PC (tailmon_presence_holds)
BOOL tailmon_presence_can_summon(void);     // signed in (on this PC already: she walks back in if off screen)
BOOL tailmon_presence_elsewhere(void);      // she is not on this PC (another device, parked, nobody): the widget shows
int  tailmon_presence_summon_state(WCHAR *msg, int cch); // widget feedback: 0 none, 1 summoning (until she shows, 15 s), 2 failed (msg, 2.6 s)
void tailmon_presence_summon_poll(void);    // while summoning: read the presence again about once a second (the widget's timer)
void tailmon_presence_offscreen(void);      // secretary.c: the walk off ended (release her to the next holder)
void tailmon_presence_menu_changed(void);   // the tray menu's state changed: publish it soon
BOOL tailmon_presence_can_send(void);       // active and this PC owns her
BOOL tailmon_presence_holds(void);          // active, this PC owns her, not parked and she is shown (not hidden by a leave)
BOOL tailmon_shared_active(void);           // any thread: signed in, presence running (the key the workers use is there)
// Calls for aimon_parcel.c's workers (any thread; `slot` 0-2 is the caller's own connection, never shared by two threads at once).
// A device-API call: args_json is the text between the brackets of "args". Returns the answer's `v` as a malloc'd JSON text, or NULL
// with `why` set ("aimon: <code>: <sentence>" for a server error). The calls abort at quit (tailmon_presence_stop closes their handles).
BOOL tailmon_alarm_transport_start(void);  // guard process only, before its alarm worker
void tailmon_alarm_transport_stop_begin(void); // abort guard calls before joining
void tailmon_alarm_transport_stop(void);   // after the alarm worker has joined
char *tailmon_call(const char *fn, const char *args_json, int slot, char *why, int cch);
const char *tailmon_jfind(const char *obj, const char *key);   // the value of a key of the object at obj, or NULL
const char *tailmon_jskip(const char *value);                  // the end of the value
const char *tailmon_jstr(const char *value, AimonBuf *out);    // decodes a string value into out (UTF-8); NULL when it is none
long long   tailmon_jnum(const char *value);
void tailmon_presence_refresh(void);                          // UI thread: read the presence now (her bag changed)
BOOL tailmon_parcel_ready(const char *id, BOOL last);          // UI thread: parcelReady for an uploaded file (only the last carries her)
void tray_balloon_folder(const WCHAR *title, const WCHAR *text); // like tray_balloon; a click on it shows the last received file (parcel_open_folder)
int  tailmon_presence_exp(void);            // the pet's exp from the last presence answer, -1 = not known
BOOL input_screen_on(void);                 // input.c: display lit and session in front (any thread)
BOOL input_session_away(void);              // input.c: the session is locked or disconnected (any thread)
void tailmon_presence_on_done(LPARAM lp);   // WM_APP_TAILMON_DONE
void tailmon_presence_identity_changed(void); // registered or joined another account: start over
// aimon_parcel.c: sending a file to another device of the account with the pet carrying it, and receiving one (docs/SERVER.md
// "Parcels"). UI thread unless noted; the workers post WM_APP_PARCEL_DONE.
enum { PARCEL_OP_FILES = 1, PARCEL_OP_PICK, PARCEL_OP_DEVICES, PARCEL_OP_READY, PARCEL_OP_FAIL, PARCEL_OP_RECEIVED,
       PARCEL_OP_BAGGED, PARCEL_OP_UNBAGGED, PARCEL_OP_NOTE };
void parcel_start(void);                       // end of tailmon_presence_start: the receiving worker
void parcel_stop_begin(void);                  // tailmon_presence_stop: the workers are told to stop, their calls aborted (no wait)
int  parcel_stop(DWORD until);                 // tailmon_presence_stop, before the presence handles go: workers end, nothing is written after; returns how many did not by `until`
void parcel_on_done(WPARAM op, LPARAM lp);     // WM_APP_PARCEL_DONE
void parcel_on_timer(void);                    // PARCEL_TIMER
BOOL parcel_can_send(void);                    // she is shown here and this PC is signed in: the bubble offers 파일 보내기
void parcel_pick(void);                        // the bubble's item: the file dialog, then the same as a drop
BOOL parcel_drop(void *hdrop);                  // files dropped on her (an HDROP: the pet window's drop target or WM_DROPFILES); FALSE = not accepted
void parcel_inbox_wake(void);                  // any thread: the account's `parcels` document changed
void parcel_bag(int n);                        // a presence answer: the files in her bag (the account's `presence.bag`); she wears it while it is above 0
void parcel_arrived(void);                     // secretary_presence_arrive: she comes onto this screen, with the bag when there is one
void parcel_sync(void);                        // tailmon_presence.c's 3 s turn: the bag she shows is the bag she carries
void parcel_arrival(const char *id);           // she arrived here with a file sent to this PC alone: the bag off, read the inbox
void parcel_delivery(const char *how, BOOL failed, const char *why); // the answer of parcelReady for the last file: "moved", "offline", "kept"
BOOL parcel_transferring(void);                // any thread: a file is going up or coming down (the silent update waits)
void parcel_open_folder(void);                 // show the last received file in Explorer (never opens the file)
BOOL parcel_send_path(const WCHAR *path, BOOL phone_only);   // UI thread: a file of ours (a long clipboard text, a screenshot) as a parcel to a phone (the menu asks when several); FALSE = not started

// PC <-> phone tools (docs/SERVER.md "Handoff"): aimon_handoff.c (clipboard, links, phone notifications, find my phone, phone
// battery) and aimon_snap.c (screen send). Messages of the relay with an app type go to handoff_relay_msg (UI thread).
#define WM_APP_HANDOFF          (WM_APP + 70) // wParam = HO_OP_*, lParam = malloc'd result (workers) or 0; -> handoff_on_msg
#define WM_APP_ADMIN_FRONT      (WM_APP + 71) // input.c: an administrator window took the keys from mouse mode; a balloon, once a run
#define WM_APP_WEB_CODE         (WM_APP + 73) // aimon_web.c's window: its page lost its session -> aimon_web_sign_in_again; wParam 1 (tools/vim_post web): aimon_web_open
#define WM_APP_NOTES_OPEN       (WM_APP + 72) // tools/vim_post notes: what the bubble's 메모 does (opens or closes the panel)
#define WM_APP_SNIP_HOTKEY      (WM_APP + 96) // snip_hotkey pressed (input.c only posts) -> snip_hotkey; wParam 1 = Esc -> snip_close
#define WM_APP_SNIP_DONE        (WM_APP + 97) // lParam = malloc'd result of snip.c's worker -> snip_on_done
#define WM_APP_ALARM            (WM_APP + 75) // aimon_alarm.c's worker: the list of alarms changed -> alarm_step
#define WM_APP_NOTICE           (WM_APP + 74) // wParam = NOTICE_*: a state notice (notice.c); any thread posts it
#define WM_APP_SCROLL_MARK      (WM_APP + 76) // lParam = malloc'd RECT* (scrollmark.c): redirected scroll target -> scrollmark_on_msg
enum { HO_OP_PHONES = 1, HO_OP_CLIP_KEY, HO_OP_SNAP_KEY, HO_OP_SNAP_DONE };
void handoff_start(void);                       // tailmon_presence_start: the phone-state worker
void handoff_stop_begin(void);                  // tailmon_presence_stop: the worker is told to stop (no wait)
int  handoff_stop(DWORD until);                 // tailmon_presence_stop: joins it; returns 1 if it did not end by `until`
void handoff_on_timer(void);                    // the presence timer (3 s): the card queue, the battery card
void handoff_on_msg(WPARAM op, LPARAM lp);      // WM_APP_HANDOFF
void handoff_config_changed(void);              // settings reloaded: module switches
BOOL handoff_is_type(const char *t);            // a relay message type of these modules: clip, notif, find, found, finding
void handoff_relay_msg(const char *json);       // UI thread: one such message (the object text, checked by the caller for `by`)
void handoff_phones_changed(void);              // any thread: a phone's menu document changed (the long poll saw it)
void handoff_clip_send(void);                   // 파일 보내기's menu item / clip_hotkey: the clipboard to the phone
void handoff_find_toggle(void);                 // the bubble item: ring the phone (or stop it)
BOOL handoff_clip_ready(void);                  // signed in (always on)
BOOL handoff_find_ready(void);                  // module on and a phone of the account is online (or was seen within a day)
BOOL handoff_find_active(void);                 // a ring was asked and not stopped
int  handoff_phone_battery(int *charging);      // percent of the newest known phone battery, -1 = none
BOOL tailmon_relay_app(const char *to, const char *fields);   // tailmon_presence.c, UI thread: queue a relay message {fields, to?, by, k}; fields = `"t":"clip","x":"..."` (JSON members, no braces), <= 508 bytes in all; FALSE = no channel, not signed in, a full queue or too long
void handoff_card_button(int kind);             // the button of a SECRETARY_CARD_LINK card (opens the address)
BOOL handoff_parcel_received(const WCHAR *path, const WCHAR *name);   // aimon_parcel.c: a file named aimon-clip-* went into the clipboard; the file is deleted; TRUE = handled, no file card
BOOL snap_clipboard_png(const WCHAR *path);     // any thread: the clipboard's bitmap saved as a PNG; FALSE = none / failed
BOOL snap_argb_png(const BYTE *bgra, int w, int h, const WCHAR *path);   // any thread: w x h straight-alpha BGRA (top-down) saved as a PNG (snip.c)
BOOL snap_png_to_clipboard(const WCHAR *path);  // UI thread: a PNG file into the clipboard as a bitmap
void snap_hotkey(void);                         // snap_hotkey pressed (posted by the hook as HO_OP_SNAP_KEY): start the snipping
void snap_on_msg(WPARAM op, LPARAM lp);         // HO_OP_SNAP_DONE
void snap_stop(void);                           // quit / module off: the wait for a snip ends
// Vim's own dialogs (none open now: the slot editor went 2026-12-03, 바로가기 are edited on the web page). Keep
// them reachable by mouse, mouse mode and click hints. While a dialog is active, it stays above the pet, the
// pet does not take clicks inside it, and the pointer stays visible.
enum { SECRETARY_DIALOG_EDITOR = 0, SECRETARY_DIALOG_NOTES = 1, SECRETARY_DIALOG_CLOCK = 2, SECRETARY_DIALOGS = 3 };
void secretary_dialog_state(int which, HWND dialog, BOOL active); // UI thread
BOOL secretary_dialog_foreground(void);   // any thread, no messages
int secretary_dialog_targets(const RECT *monitor, ClickTarget *out, int room); // UI thread
// The bubble's colours as they are now (Windows' light / dark, the accent, 말풍선 테마, High Contrast), 0xAARRGGBB, for windows that
// look like it (the 메모 panel). Builds its own copy: an open bubble's theme is not touched.
typedef struct {
    unsigned int surface, surface2, press, ink, ink2, ink3, line, acc, acc_hover, acc_ink, acc_soft, bad, bad_soft;
    BOOL dark, hc;           // the surface is dark; Windows' High Contrast is on (system colours, outlines instead of tints)
} SecretaryPalette;
void secretary_palette(SecretaryPalette *out);     // UI thread
// Browser tabs for shortcuts (uia.c workers; nothing is typed into the
// browser). The find job selects the tab showing url in one of the windows and
// posts WM_APP_SECRETARY_TAB; the read job posts the active tab's address and
// title as WM_APP_SECRETARY_PAGE; the learn job remembers the title a tab
// shows for url once it has loaded. A new job cancels the running one.
typedef struct {
    WCHAR url[SECRETARY_TARGET_MAX];
    WCHAR title[256];
} BrowserPage;
void secretary_browser_result(UINT request, HWND browser);
void secretary_page_result(UINT request, BrowserPage *page);
void secretary_toggle_bubble(void);   // UI thread: open the bubble, or close it
BOOL secretary_bubble_open(void);     // any thread, a plain read (keyboard hook)
BOOL uia_find_browser_tab(const HWND *windows, int count, const WCHAR *url, UINT request);
BOOL uia_read_browser_page(HWND window, UINT request);
BOOL uia_learn_browser_tab(HWND window, const WCHAR *url, UINT request);
void uia_cancel_browser_tab(void);

typedef struct ClickList {
    UINT scan_id;   // the id passed to uia_scan
    BOOL done;      // FALSE = partial result, more windows still being scanned
    BOOL fg_done;   // the foreground window is in (or is not scanned); TRUE when done
    int  pending;   // windows still being scanned (0 when done)
    // The foreground window is a Chromium page still loading: its document
    // says busy (MSAA STATE_SYSTEM_BUSY), which it does from the navigation
    // until its first content is in the tree. Valid once fg_done.
    BOOL page_busy;
    int  count;
    ClickTarget items[];   // cumulative: every post contains everything found so far
} ClickList;

BOOL uia_start(void);       // FALSE if UI Automation is unavailable (hints do not open)
void uia_stop(void);
BOOL uia_available(void);
// The window's z-order band (1 = the desktop band of ordinary and topmost
// windows; Start, Search, banners and IME/TabTip windows sit higher), 0 if
// unknown. Undocumented GetWindowBand, any thread, no UI Automation.
DWORD uia_window_band(HWND hwnd);
// TRUE when hwnd has WS_EX_TOPMOST but a shown ordinary window of its band is above it anyway (Windows put it
// there); SetWindowPos(HWND_TOPMOST) lifts it back.
BOOL uia_window_sunk(HWND hwnd);
// Asynchronous scan of the monitor (g_cfg.scan_scope decides which windows).
// Posts WM_APP_ELEMENTS with a malloc'd ClickList to g_main_wnd after each
// window that added targets and after the foreground window (done = FALSE),
// and once at the end (done = TRUE).
// A newer uia_scan or uia_cancel makes the old scan stop posting.
// detail (log = 2): once the scan is posted, writes the windows on the monitor
// and every element of the active window with what became of it to vim.log.
void uia_scan(HMONITOR mon, UINT scan_id, BOOL detail);
void uia_cancel(void);
// Forgets the windows skipped for answering slowly, so the next scan asks
// them again (another hint hotkey press).
void uia_forget_slow(void);
// Alt scrolling: where the wheel of a press at pt should go, from the cache
// of scrollable areas of the window under pt (UI Automation, on its own
// thread). Never waits, so the stream starts under the pointer at once and
// asks again every tick: SCROLL_AIM_ASKING means a search is running;
// SCROLL_AIM_TARGET sets *target, a point of the area nearest to pt that
// scrolls that way (pt is not over one); SCROLL_AIM_POINTER leaves the wheel
// at the pointer. since_ms is how long ago the press was: a slightly old list
// that would redirect gets SCROLL_STALE_WAIT_MS for its refresh, then
// answers with what it has. One caller thread at a time (the movement
// thread). uia_stop stops it too.
enum { SCROLL_AIM_POINTER = 0, SCROLL_AIM_TARGET = 1, SCROLL_AIM_ASKING = -1 };
HWND uia_scroll_window(POINT pt, BOOL *over_pet);
HWND uia_scroll_root(POINT pt);        // resolve the window once at the press
// force (autoalt.h T3): the scroller under pt does not move, so another one is the target, whatever its size.
int  uia_scroll_aim(HWND root, POINT pt, BOOL vertical, BOOL force, DWORD since_ms, POINT *target, RECT *picked);
void uia_scroll_prefetch(POINT pt);     // start caching that window, never waits
// root's cached area list has one that scrolls vertically; a missing or old list is asked for. Never waits.
BOOL uia_scroll_has_vertical(HWND root);
// auto_alt: after a bare vertical scroll at pt, sees whether anything moved and posts the answer (autoalt.h AA_PR_*)
// to thread tid as msg: wParam = gen, lParam = MAKELPARAM(result, up). Posts nothing where it cannot tell. Never waits.
void uia_scroll_probe(HWND root, POINT pt, BOOL up, unsigned gen, DWORD tid, UINT msg);
void uia_scroll_stop(void);
// g g (top) and Shift + g (bottom) through UI Automation: scrolls the area at
// pt to that end through its ScrollPattern on its own thread, exactly and at
// once, so neither a held Shift nor the app's own wheel handling matters.
// When allow_redirect is TRUE and nothing vertical is found in the pointer
// chain, runs the A1 scrollpick rule on the window and sets *redirected / *picked.
// Waits up to timeout_ms. TRUE when it scrolled, or when every vertically
// scrollable area there was already at that end; FALSE when UI Automation
// could not scroll there, and the caller falls back to the wheel (for the
// bottom once Shift is released). One caller thread at a time (the movement
// thread). uia_scroll_stop (and so uia_stop) stops it too.
BOOL uia_scroll_end(POINT pt, BOOL top, DWORD timeout_ms, BOOL allow_redirect,
                    RECT *picked, BOOL *redirected);
// Bare keys: whether the keyboard focus is in a text field (UI Automation, on
// its own thread). uia_focus_changed forgets the answer and asks again, not
// before delay_ms from now (a click the app has not handled yet); the first
// call starts the worker. uia_focus_state returns the cached answer for the
// current focus, or FOCUS_UNKNOWN while it is being asked. Neither waits, so
// both are safe from the keyboard hook. uia_focus_wait is the same as
// uia_focus_state but blocks up to max_ms while the answer is being asked (and
// the ask is recent), for the hook to keep a key in order. uia_stop stops it
// too.
enum { FOCUS_UNKNOWN = 0, FOCUS_TEXT = 1, FOCUS_OTHER = 2 };
void uia_focus_changed(DWORD delay_ms);
// The same, but a longer delay still pending from an earlier call does not hold this ask back: another window or tab
// is in front.
void uia_focus_changed_force(DWORD delay_ms);
// The answer for the current focus is in and is FOCUS_UNKNOWN: nothing is being asked and there is no caret. Never
// waits.
BOOL uia_focus_settled_unknown(void);
BOOL uia_chromium_panel(HWND hwnd);      // hwnd is one of Chrome's owned panels, not a menu
// hwnd's top-level window shows Chromium content (Chrome, Edge, Electron,
// WebView2, CEF), which reports moved and new elements late. Window functions
// only (no UI Automation), so the UI thread may call it.
BOOL uia_chromium_window(HWND hwnd);
// A pinch (zoom.c) started or ended over root's top-level window: Chrome keeps answering the page's old rects until the page's
// root is sent again, so the next scan of that window nudges it first (pinch_refresh in uia.c). Any thread; NULL is ignored.
void uia_note_pinch(HWND root);
// hwnd's top-level window is a web browser or shows web content: Chromium as
// above, or Firefox. Window functions only.
BOOL uia_browser_window(HWND hwnd);
// Picks a point of root (a Chromium top-level window) where a UI Automation
// hit test reaches its web page: prefer, if it is on top and over a page
// area (Chrome_RenderWidgetHostHWND), then the centre of its page area.
// Window functions only. FALSE when no such point of root is on top.
BOOL uia_page_point(HWND root, const POINT *prefer, POINT *out);
// Makes the Chromium window under pt send what it holds back from UI
// Automation now: a UI Automation hit test there has its page send every
// pending tree, position and scroll change at once (Blink serializes
// immediately for an action), instead of up to 500 ms later. Asynchronous, on
// a thread of its own; returns at once and posts WM_APP_FLUSH_DONE (wParam =
// the hit test reached the page, lParam = seq) when the hit test is back. The
// page's scroll updates arrive as EVENT_SYSTEM_SCROLLINGEND from Chromium
// (hint.c listens), ahead of that message.
void uia_flush(POINT pt, UINT seq);
// The same push for a page the hints are showing: the flush thread hit tests
// Chromium page window page (Chrome_RenderWidgetHostHWND) through MSAA every
// every_ms, the first at once, until called again (NULL or 0 stops it). It
// posts nothing; what comes in is reported by the browser itself (a move as
// EVENT_OBJECT_LOCATIONCHANGE). Window functions only; returns at once.
void uia_flush_page(HWND page, UINT every_ms);
int  uia_focus_state(void);
int  uia_focus_wait(DWORD max_ms);
// An answer for the current focus is still to come and can be asked for within within_ms (a key may be held for it,
// keyhold.h). FALSE where the focus stayed unknown before, on our own windows and with a caret. Never waits.
BOOL uia_focus_pending(DWORD within_ms);
// How many final answers have arrived (keyhold.h KhGate).
LONG uia_focus_settles(void);
// Posts msg (wParam, lParam 0) to thread tid whenever an answer arrives, so a
// key that typed while the focus was being asked for can still act on the
// answer without the hook waiting for it; tid 0 turns it off. Never waits.
void uia_focus_notify(DWORD tid, UINT msg);
void uia_focus_stop(void);
// esc_unfocus: Esc in a text field of a browser page (or in its address bar)
// moves the keyboard focus to the page, on the focus worker.
// uia_focus_leave_down at the Esc press (the worker finds the field and
// the page at once), uia_focus_leave_up at its release (the move follows
// shortly after, if Esc left the focus in that field), uia_focus_leave_cancel when
// another key came first. None waits; safe from the hook.
void uia_focus_leave_down(void);
void uia_focus_leave_up(void);
void uia_focus_leave_cancel(void);
// hold_unfocus: a scroll key held in such a field. uia_focus_leave_hold at
// its press (it typed its letter); the worker looks at the field at once and,
// once the key has been held hold_ms with no cancel (another key, the
// release), erases that letter and moves the focus to the page. Returns the
// press's number for uia_focus_leave_result (0 = the worker is not running):
// LEAVE_PENDING while it waits, LEAVE_NO when it left nothing (not a field
// it may leave, cancelled, replaced by a later press), LEAVE_DONE once the
// focus went to the page; the uia_focus_notify message follows a
// LEAVE_DONE. Never waits for the worker; safe from the hook.
enum { LEAVE_PENDING = 0, LEAVE_NO = 1, LEAVE_DONE = 2 };
LONG uia_focus_leave_hold(DWORD hold_ms);
int  uia_focus_leave_result(LONG seq);
// alt_unfocus: an Alt key of ours used in such a field leaves it like Esc.
// uia_focus_leave_alt at the press of an Alt scroll / zoom / center key (the
// move follows at once). uia_focus_leave_hint at the hint hotkey's press
// (the worker notes the field), uia_focus_leave_hint_done once the hints
// are done (closed, or after_ms after their click): the focus leaves if it
// is still in that same field. None waits; safe from the hook and the UI
// thread.
void uia_focus_leave_alt(void);
void uia_focus_leave_hint(void);
void uia_focus_leave_hint_done(DWORD after_ms);

// ---------------------------------------------------------------------------
// Pinch zoom (zoom.c). Alt + = / Alt + -: two injected touch contacts either
// side of the pointer move apart or together while the key is held, which
// browsers, Photos, Maps and PDF viewers take as a pinch (zoom around that
// point), like two fingers on a touchpad. A thread of its own; started and
// stopped with the input thread. The others never wait: safe from the hook.

void zoom_start(void);
void zoom_stop(void);                   // lifts the fingers, ends the thread
void zoom_press(BOOL in);               // a zoom key went down: pinch while held,
                                        // one step for a tap
void zoom_release(BOOL in);             // it came up
void zoom_cancel(void);                 // suspend, pause, lock: the fingers lift now

// ---------------------------------------------------------------------------
// Tray + help (tray.c). Main/UI thread.

void tray_init(HWND main_wnd);
void tray_shutdown(void);
void tray_remove_icon(void);       // any thread: the tray icon only (main.c's quit deadline)
void tray_update(void);                 // refresh icon, tooltip (mouse mode / paused)
void tray_on_message(WPARAM wp, LPARAM lp);    // WM_APP_TRAY
void tray_show_menu(POINT at);
void tray_set_size(int n);             // her size 1-5 on this PC (the bubble's size control)
BOOL tray_on_command(WORD id);          // WM_COMMAND from the tray menu; TRUE if handled
void tray_menu_json(AimonBuf *out);     // UI thread: the tray menu as JSON for the web page (m-<device>)
BOOL tray_remote_command(int id);       // UI thread: a web page command; only an enabled item of the menu
void tray_on_taskbar_created(void);     // Explorer restarted: re-add icon
void tray_balloon(const WCHAR *title, const WCHAR *text);
void tray_balloon_record(const WCHAR *title, const WCHAR *text); // a click opens the recordings folder
void tray_balloon_alarm(const WCHAR *title, const WCHAR *text);  // a click stops the alarm
void help_toggle(void);

// ---------------------------------------------------------------------------
// Screen recording (recorder.c). Main/UI thread unless noted. One recording at a
// time; capture, encoding and sound run on threads of their own.

void recorder_hotkey(HWND front);       // WM_APP_RECORD_HOTKEY: stop the running one, or start
                                        // (record_mode; ask = the choice menu at the pointer)
void recorder_start(int mode, HWND window); // REC_MODE_SCREEN / WINDOW (window) / AIMON / AUDIO
void recorder_stop(void);               // ends and saves the running recording (no-op if none)
BOOL recorder_running(void);            // any thread
DWORD recorder_elapsed_ms(void);        // of the running recording, 0 if none
void recorder_on_done(LPARAM lp);       // WM_APP_RECORD_DONE
void recorder_on_timer(void);           // RECORD_TIMER: the indicator's clock
void recorder_config_changed(void);     // module_record turned off: the running one stops
void recorder_open_folder(void);        // Explorer at record_folder
void recorder_shutdown(void);           // at quit: stops and saves (waits for the file)
BOOL window_frame(HWND w, RECT *out);    // recorder.c: a window's visible frame (without the invisible resize borders), shared with snip.c
void monitor_rect(HMONITOR mon, RECT *out); // recorder.c: a monitor's rectangle in virtual-screen pixels, shared with snip.c
void recorder_remember_front(HWND front); // the tray menu opens: the window a window recording takes
HWND recorder_front(void);              // that window, NULL if none (or it closed)

// ---------------------------------------------------------------------------
// The screen snipping tool (snip.c; the record module's second tool). UI thread unless noted. One overlay at a time; the PNG,
// the DIB and the file are made on a worker.
void snip_hotkey(void);                 // WM_APP_SNIP_HOTKEY: opens the overlay (closes it when it is open)
void snip_open(int mode);               // the overlay in a mode (SNIP_MODE_*, -1 = snip_mode); the 캡처 rows of the menus
BOOL snip_active(void);                 // the overlay is up
void snip_close(void);                  // closes the overlay with no picture (quit, module off, a display change)
void snip_on_done(LPARAM lp);           // WM_APP_SNIP_DONE: the clipboard, the card
void snip_card_click(int which);        // SECRETARY_CARD_SNIP: 0 = the button, 1 = the small label
void snip_config_changed(void);         // module_record turned off: the overlay closes
void snip_shutdown(void);               // at quit
// geometry shared with tools/snip_test.c (pure)
int  snip_lasso_mask(const POINT *pts, int n, const RECT *box, BYTE *mask);   // box (w x h) filled with 255 inside the winding area of pts, 0 outside; returns the pixels inside
BOOL snip_pick_window_at(POINT pt, RECT *frame, HWND *win);                   // the top-level window under pt (z-order walk, not cloaked, not ours)

// ---------------------------------------------------------------------------
// State notices (notice.c): a short card at the bottom of the screen in front that says what a key just switched and
// how to switch it back (Kim 2026-12-08). notice_post from any thread (the keyboard hook only posts); the rest on the
// UI thread. A new notice replaces the one showing. Off with `notices = 0`.

enum {
    NOTICE_NONE = 0,
    NOTICE_MOUSE_ON,        // CapsLock tap: mouse mode on
    NOTICE_MOUSE_OFF,       // CapsLock tap, i or Esc: off
    NOTICE_MOUSE_TYPED,     // a typing key mouse mode has no use for ended it and typed
    NOTICE_MOUSE_MENU,      // a key went to the open menu and ended it
    NOTICE_MOUSE_ADMIN,     // a window running as administrator came in front
    NOTICE_DRAG_ON,         // v: the left button held
    NOTICE_DRAG_OFF,        // that hold released
    NOTICE_PAUSED,          // Vim paused (hotkey, tray, menu)
    NOTICE_RESUMED,
    NOTICE_PAUSED_KEY,      // a Vim key pressed while paused (it went to the app)
    NOTICE_LOCKED,          // the keyboard lock on
    NOTICE_UNLOCKED,
    NOTICE_LOCKED_KEY,      // a key pressed while locked
    NOTICE_TOUCHPAD_ON,     // touchpad_hotkey
    NOTICE_TOUCHPAD_OFF,
    NOTICE_TOUCHPAD_NONE,   // no precision touchpad state to switch (none, or Windows before 11 24H2)
    NOTICE_TOUCHPAD_FAIL,   // the switch did not take
    NOTICE_TOUCHPAD_TOUCHED,// the touchpad is off by us and was touched
    NOTICE_CAPS_SHIFT,      // Shift+CapsLock with capslock_off: no caps lock
    NOTICE_VIM_ON,          // the Vim module switched (web page, menu)
    NOTICE_VIM_OFF,
    NOTICE_DISMISSED,       // 소환 해제 (the bubble): she left every screen; the summon icon brings her back
    NOTICE_SLIDE_ON,        // the alarm module's slide to stop switched (tray, web page) while the module is on
    NOTICE_SLIDE_OFF,
    NOTICE_MIC_ON,          // the recording's microphone switched (tray, web page) while the record module is on
    NOTICE_MIC_OFF,
    NOTICE_VOICE_NONE,      // 음성만 started with the microphone and the PC's sound both off: it does not start, and says why
    NOTICE_STARTUP_ON,      // Start with Windows switched on (tray, web page): the sign-in task
    NOTICE_STARTUP_OFF,
    NOTICE_STARTUP_RUN,     // on, but the Task Scheduler refused: the Run value (later at sign-in) is used
    NOTICE_STARTUP_FAIL,    // on failed
    NOTICE_BARE_UNKNOWN,    // a scroll key without Alt keeps typing where the app never says where the focus is
    NOTICE__COUNT
};
void notice_post(int id);               // any thread: posts WM_APP_NOTICE (nothing with notices = 0)
void notice_show(int id);               // UI thread: WM_APP_NOTICE
void notice_state_changed(void);        // UI thread, WM_APP_STATE_CHANGED: pause, lock and the Vim module
void notice_warm(void);                 // UI thread, at start: loads the fonts a little later, shows nothing
void notice_shutdown(void);             // at quit

// Redirected scroll target highlight (scrollmark.c): one layered click-through
// no-activate topmost frame on the UI thread, posted from the movement thread.
void scrollmark_post(const RECT *rc);   // any thread: posts WM_APP_SCROLL_MARK
void scrollmark_on_msg(LPARAM lp);      // UI thread: WM_APP_SCROLL_MARK (frees lp)
void scrollmark_shutdown(void);         // UI thread: at quit

// ---------------------------------------------------------------------------
// Touchpad (touchpad.c). Main/UI thread.

void touchpad_update(void);             // after start, pause / resume and reload: off while active
void touchpad_stop(void);               // at quit: back on if we turned it off (may wait 2 s)
void touchpad_wake(void);               // WM_APP_TOUCHPAD_WAKE: after a wake, on and off again (2 s later)
BOOL touchpad_force_on(void);           // the guard process (main.c): on now, waiting for the modifiers; TRUE = reads on
void touchpad_toggle(void);             // WM_APP_TOUCHPAD_TOGGLE: touchpad_hotkey flips touchpad_off
BOOL touchpad_shows_pointer(void);      // any thread: the hotkey has the touchpad on, so hide_pointer waits

// ---------------------------------------------------------------------------
// Text shortcut editor (snippet.c). Main/UI thread.

void snippet_editor_open(void);         // opens or brings the editor to front
BOOL snippet_editor_dialog_message(MSG *msg);  // IsDialogMessage for its window
void snippet_editor_close(void);
void snippet_shutdown(void);            // quitting: a clipboard still held by a pasted shortcut is restored now
// Rebuilds the list after the shortcut table changed on disk, keeping the
// selection and the text in the edit fields; no-op if the editor is closed.
void snippet_editor_refresh(void);
// Inserts a text shortcut's text into the focused window: pastes it through
// the clipboard (restored afterwards), or types it (shortcut_method = type).
void snippet_insert(const WCHAR *text);

// ---------------------------------------------------------------------------
// Release downloads (2026-12-03): the public kiiwoom8/aimon-releases first, then kiiwoom8/aimon, which can then go
// private (an old build knows only the second). CI publishes every release to both (.github/workflows).
#define AIMON_RELEASE_BASES { L"https://github.com/kiiwoom8/aimon-releases/releases/latest/download/", \
                              L"https://github.com/kiiwoom8/aimon/releases/latest/download/" }
#define AIMON_RELEASE_HOSTS 2

// Self-update (update.c). Main/UI thread; the download runs on a worker.

// Downloads the latest release's vim.exe (no-op with a balloon while one is
// running). The worker posts WM_APP_UPDATE_DONE; update_on_done then says it
// is up to date, reports the error, or swaps the exe in and restarts: the
// running exe is renamed to "<exe>.old", the download takes its name, and the
// new process starts with --updated, then this one quits.
long update_build_time(void);      // the build's commit time (0 = unknown)
void update_relay_hint(void);   // a relay `update` for the PC (tailmon_presence.c): the silent check now, not at the hour
void update_start(void);        // 업데이트 확인: the release stamp now; newer = download, verify, install at once
void update_auto_start(void);   // the silent update: first check 2 min after start, then every hour (UPDATE_TIMER)
BOOL update_busy(void);         // 업데이트 확인 is checking or downloading (its menu item is greyed)
BOOL update_ready(void);        // a silent update is downloaded and waits for an idle minute
// Appends ,"app":{"ver","build","chk","cmd","st","upd"} to the menu document (tray_menu_json): this build, the last
// check's time, the 업데이트 확인 item's id, the state and its line for the web page's 설정 → 이 PC card.
void update_menu_json(AimonBuf *out, int command);
void update_on_timer(void);     // UPDATE_TIMER
void aimon_sha256_hex(const void *data, size_t n, char out[65]); // aimon_packs.c: lowercase hex
void update_on_done(WPARAM result);     // WM_APP_UPDATE_DONE
BOOL update_running(void);              // a download is in progress
BOOL update_restarted(void);            // this process was started with --updated
// Startup, when the instance mutex already exists: with --updated, waits up to
// 30 s for the old instance to exit and returns TRUE once this process owns
// the mutex. FALSE (at once without --updated): it is a second instance.
BOOL update_wait_for_old(HANDLE mutex);
// Startup: deletes "<exe>.old" (retrying briefly after an update) and any
// partial "<exe>.new" left by quitting during a download.
void update_cleanup(void);
BOOL update_take_new_name(void);   // started as vim.exe: move to Aimon.exe, start it; TRUE = exit now
void update_drop_old_name(void);   // running as Aimon.exe: remove vim.exe and its leftovers

// ---------------------------------------------------------------------------
// Scheduled shutdown (shutdown.c). Main/UI thread.
//
// The next shutdown is the earlier of a one-off from the tray menu (kept in
// memory only) and the next shutdown_at day. shutdown_warning seconds before
// it a countdown window opens (Cancel, 10 more minutes, Shut down now); then
// ExitWindowsEx powers off. One the computer slept through by more than
// 5 minutes is skipped with a balloon.

void shutdown_init(void);               // after the settings and the tray: arms shutdown_at
void shutdown_stop(void);               // quit: closes its windows, stops its timer
void shutdown_config_changed(void);     // g_cfg was reloaded (shutdown_at may have changed)
void shutdown_time_changed(void);       // WM_TIMECHANGE: shutdown_at follows the local clock
void shutdown_in(int minutes);          // one-off this many minutes from now (replaces one)
void shutdown_dialog_open(void);        // tray "At a time or after...": type 23:30 or 90
// Cancels the next shutdown: the one-off, or that day's shutdown_at (the next
// day's still happens). A balloon names the next one, if any.
void shutdown_cancel(void);
// TRUE when a shutdown is scheduled: at = "23:30" / "1:00 tomorrow", left =
// "in 1 h 5 min" (either may be NULL).
BOOL shutdown_next(WCHAR *at, int at_cch, WCHAR *left, int left_cch);
BOOL shutdown_dialog_message(MSG *msg); // IsDialogMessage for its windows

// ---------------------------------------------------------------------------
// App helpers (main.c)

extern HWND      g_main_wnd;
extern HINSTANCE g_hinst;

HICON app_load_icon(int cx, int cy);          // embedded icon at the given size
UINT dpi_for_monitor(HMONITOR mon);           // effective DPI (96 = 100%), works on Win7+
// Quitting: waits for the worker threads together until `until` (a GetTickCount value), closes their handles and
// sets them NULL. A thread still running gets a vim.log line whatever log says. Returns how many were still
// running: the caller then keeps the locks and events they may still use (the process ends right after).
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who);
// Quitting: names the part of a quit step now running, for main.c's deadline line ("in presence: notes").
void app_quit_step(const WCHAR *step);
void app_log(const WCHAR *fmt, ...);          // vim.log if g_cfg.log, OutputDebugString under a
                                              // debugger; otherwise returns at once (free with log = 0)
#define RELOAD_PROBLEMS_ONLY 2   // app_reload_config: no "Settings reloaded" note, a problem in the file still told
void app_reload_config(BOOL notify);          // reload g_cfg, notify modules, balloon on warnings
void app_config_written(void);                // we rewrote vim.ini: reload quietly
void app_quit(void);
// A quit was asked for (the quit hotkey, the tray, before her farewell): from here a quit still running after 12 s is
// ended (main.c quit_deadline_thread). Once per run; WM_DESTROY calls it too.
void app_quit_begin(void);
// stuck.c: where a hung thread of another Aimon process is, "at module!function+0x.. < caller < ...", for the guard.
// proc needs PROCESS_QUERY_INFORMATION | PROCESS_VM_READ. Not reentrant.
void stuck_where(HANDLE proc, DWORD tid, char *out, int cch);
void app_run_note_touchpad(BOOL off);        // touchpad.c: the touchpad is off by us (the run record tells the guard)
BOOL app_has_uiaccess(void);                  // the signed UIAccess install (README): the overlay
                                              // may be drawn above the Start menu and banners

#endif
