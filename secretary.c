// A layered desktop secretary: touchable, click-through only for the wheel of Vim's scroll keys.
#include "common.h"
#include "aimon_text.h"
#include "secretary_motion.h"
#include "tailmon_core.h"
#include "aimon_aware.h"
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmsystem.h>
#include <wininet.h>
#include <windowsx.h>
#include <limits.h>
#include <time.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef SHGFP_TYPE_CURRENT
#define SHGFP_TYPE_CURRENT 0
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#ifndef WM_IME_STARTCOMPOSITION
#define WM_IME_STARTCOMPOSITION 0x010D
#define WM_IME_ENDCOMPOSITION 0x010E
#define WM_IME_COMPOSITION 0x010F
#endif
#ifndef SPI_GETCLIENTAREAANIMATION
#define SPI_GETCLIENTAREAANIMATION 0x1042
#endif

#define BUBBLE_CLASS L"VimMouseSecretaryBubble"
#define POSITION_KEY L"Software\\vim mouse\\Secretary"
#define FRAME_MS 8
#define FALLBACK_FRAME_MS 16
#define WM_SECRETARY_FRAME (WM_APP + 1)
#define WM_SECRETARY_BUTTON (WM_APP + 2)
#define WM_SECRETARY_ICON (WM_APP + 4)   // an icon thread saved a favicon
#define WM_SECRETARY_PASS (WM_APP + 3)   // the movement thread is about to inject a wheel over her

// Touch and pen reach her as pointer messages (Windows 8+); older MinGW headers lack them.
#ifndef WM_POINTERUPDATE
#define WM_POINTERUPDATE 0x0245
#define WM_POINTERDOWN 0x0246
#define WM_POINTERUP 0x0247
#endif
#ifndef WM_POINTERCAPTURECHANGED
#define WM_POINTERCAPTURECHANGED 0x024C
#endif
#define TOUCH_PT_TOUCH 2
#define TOUCH_PT_PEN 3
#define MAX_ATLAS_SIZE 512
#define PIXEL_UNIT 256
#define BUBBLE_OPEN_MS AT_MS_BUBBLE_OPEN    // the bubble pops out of its tail
#define BUBBLE_CLOSE_MS AT_MS_BUBBLE_CLOSE   // and shrinks back into it (a shortcut starts after it)
#define POSES_PER_ROW 4
#define POSES_PER_SHEET (POSES_PER_ROW * POSES_PER_ROW)
#define POSE_COUNT ((1 + SECRETARY_EXTRA_SHEETS) * POSES_PER_SHEET)
#define WALK_FIRST (POSES_PER_SHEET * (1 + SECRETARY_MOVEMENT))
#define REST_FIRST (POSES_PER_SHEET * (1 + SECRETARY_REST))
#define COMMAND_FIRST (POSES_PER_SHEET * (1 + SECRETARY_REACTIONS))
#define WALK_DETAIL_FIRST (POSES_PER_SHEET * (1 + SECRETARY_WALK_DETAIL))
#define ATTENTION_FIRST (POSES_PER_SHEET * (1 + SECRETARY_ATTENTION))
#define SCROLL_DETAIL_FIRST (POSES_PER_SHEET * (1 + SECRETARY_SCROLL_DETAIL))
#define IDLE_DETAIL_FIRST (POSES_PER_SHEET * (1 + SECRETARY_IDLE_DETAIL))
#define INTERACTION_FIRST (POSES_PER_SHEET * (1 + SECRETARY_INTERACTION_DETAIL))
// Built-in accents use the scroll slot only when there is no custom sheet there.
#define ACCENT_FIRST SCROLL_DETAIL_FIRST

typedef struct {
    HDC dc;
    HBITMAP dib;
    HGDIOBJ old;
    DWORD *pixels;
    GpBitmap *bitmap;
    GpGraphics *graphics;
    SIZE size;
} Canvas;

typedef struct {
    int pose, duration, next;
    DWORD phase;
    unsigned routine;
} PoseCue;

#define HOLD(pose, ms) ((PoseCue){(pose), (ms), -1, 0, 0})

enum { REACT_NONE, REACT_CLICK, REACT_MENU, REACT_LAND };
enum { PET_WAIT, PET_TURN, PET_WALK, PET_SETTLE, PET_NAP, PET_GROOM, PET_STRETCH, PET_YAWN,
       PET_REST, PET_WAKE, PET_LOOK, PET_RISE };
// 제자리로 (BUBBLE_HOME) was removed 2026-11-30 (Kim); 다음 화면 stays. 폰으로 보내기 left the bubble
// 2026-12-03 (Kim: "remove pc로 보내기 and 모바일로 보내기 from bubble chat"; 소환 on the other device does it);
// 종료 joined it the same day ("implement exit aimon on bubble chat"), and 화면 녹화 / 녹화 중지 while the module is
// on (the phone records from its bubble, so the PC has the same item; the hotkey stays). 아이몬 계정 left it 2026-12-04
// (Kim: "it's duplicate to 아이몬 웹"; the tray's account window stays) and 집중 the same day (Kim: "remove 집중 from aimon entirely").
// 소환 해제 joined it 2026-12-08 (Kim: "add option for desummoning aimon ... i think desummoning button would be best to be
// in bubble chat"): tailmon_presence_dismiss, the same item on the phone (PetBubble DISMISS).
enum { BUBBLE_ADD_PAGE, BUBBLE_EDIT, BUBBLE_ROAM, BUBBLE_SCREEN, BUBBLE_RECORD, BUBBLE_WEB, BUBBLE_QUIT,
       BUBBLE_FEED, BUBBLE_FILE, BUBBLE_FIND, BUBBLE_NOTE, BUBBLE_ALARM, BUBBLE_DISMISS, BUBBLE_KINDS };

typedef struct {
    HWND window;
    RECT bounds;
    BYTE *mask;
    size_t capacity;
} PetHitMap;

static HWND pet, bubble;
// The UI fills the inactive bitmap before publishing it. The mouse hook
// takes a nonblocking read lock only when a button goes down.
static SRWLOCK hit_map_lock = {0};
static PetHitMap hit_maps[2];
static PetHitMap *active_hit_map;
static PetHitMap *next_hit_map = &hit_maps[0];
static HWND routed_left, routed_right; // input thread only
static volatile LONG routed_left_down;
static BOOL route_mouse, routed_press; // UI thread only
// Click-through only while Vim's scroll keys inject a wheel over her (Chromium drops a wheel whose point is over
// another window, 2026-11-22); touchable the rest of the time, so a finger on her reaches her instead of the app
// beneath (2026-11-30).
static volatile LONG wheel_until;      // GetTickCount until which she stays click-through
static volatile LONG pet_passing;      // 1 while WS_EX_TRANSPARENT is on (the movement thread waits for it)
static volatile LONG pet_box[4];       // her window rectangle for the movement thread
static BOOL touch_press;               // UI thread: the press is a finger or pen (pointer messages)
static UINT32 touch_id;
static BOOL (WINAPI *get_pointer_type)(UINT32, DWORD *);
static HANDLE frame_timer, frame_wait;
static LARGE_INTEGER animation_frequency;
static volatile LONG frame_posted;
static ULONG_PTR gdiplus;
static Canvas sprite, speech;
static GpImage *image;
static GpImage *extra_images[SECRETARY_EXTRA_SHEETS];
// GDI+ can read from the stream until its image is disposed.
static IStream *image_stream;
static IStream *extra_streams[SECRETARY_EXTRA_SHEETS];
static const WCHAR *const tailmon_sheets[SECRETARY_EXTRA_SHEETS] = {
    [SECRETARY_MOVEMENT] = L"TAILMON_MOVEMENT",
    [SECRETARY_REST] = L"TAILMON_REST",
    [SECRETARY_REACTIONS] = L"TAILMON_REACTIONS",
    [SECRETARY_WALK_DETAIL] = L"TAILMON_WALK",
    [SECRETARY_ATTENTION] = L"TAILMON_ATTENTION",
    [SECRETARY_IDLE_DETAIL] = L"TAILMON_IDLE",
    [SECRETARY_INTERACTION_DETAIL] = L"TAILMON_INTERACTION"
};
static BOOL extra_ready[SECRETARY_EXTRA_SHEETS];
static BOOL bundled_accents;
static BOOL tailmon_art[1 + SECRETARY_EXTRA_SHEETS];
static WCHAR extra_settings[SECRETARY_EXTRA_SHEETS][MAX_PATH];
static DWORD *pose_pixels, *blend_from, *blend_to;
// The bundled pet is an Aimon species (Nyamo, docs/SPECIES.md 8): every picture is a frame of its pack, chosen by
// the core's species mode. The old cat's atlas path is used only for owner-made sheets ([secretary] sprite_sheet).
static BOOL species;
// The active Aimon's form (docs/SPECIES.md 8): the account's wanted form and the one the pack shows now. When they
// differ and its pack is cached, secretary_apply_pack swaps it in place; Nyamo's pack is bundled.
static char active_form[40] = "nyamo";
static char requested_form[40] = "nyamo";
// Evolution on screen (docs/ANIMATION.md 7): the active pet (whoami's id) and stage the last read saw. The same pet at
// a higher stage (an egg hatched, a baby grew up) plays the evolution instead of the teleport when its pack goes in.
static char active_pet[24];
static int active_stage = -1;
static BOOL evolve_next;
// The applied form's pack, kept so a rebuild (a monitor's DPI change or a settings reload) re-opens it, not Nyamo.
static void *active_pack;
static size_t active_pack_len;
static char *active_clips;
static size_t active_clips_len;
// A form switch on screen waits for her teleport out (tm_core_morph_out, Kim 2026-12-03: every Aimon teleports with
// the effect): the pack to swap in, copied (NULL = the bundled Nyamo); frame() swaps it and teleports the new form in.
static BOOL swap_pending;
static char swap_form[40];
static void *swap_pack;
static size_t swap_pack_len;
static char *swap_clips;
static size_t swap_clips_len;
static void swap_step(void);
// The shown form's canvas width (docs/ANIMATION.md 2: egg 112, baby 128, partner 160). The cell scales with it so an
// egg or a baby is drawn smaller than the partner, not stretched to the same 184 px cell.
static int form_canvas = 160;
static int drawn_size = SECRETARY_SIZE_DEFAULT;   // the [secretary] size the species cell was drawn at
static POINT pose_clicks[POSE_COUNT];
static RECT pose_bounds[POSE_COUNT], sprite_bounds;
static int painted_pose = -1; static int reaction;
static DWORD blend_started, blend_ms, last_yawn;
static SecretaryMotion prepared_motion;
static int blend_sample, sample_to = -1, sample_frame = -1;
static DWORD sample_phase;
static BOOL use_atlas, blend_linear;
static BYTE painted_opacity;
static WCHAR image_path[APP_PATH_MAX];
static POINT anchor, home, pet_at, press, press_at, click_pixel, bubble_at;
static RECT work;
static UINT dpi;
static DWORD born, pulse, reaction_started, bubble_tick, last_hint, last_activity, press_started;
static BOOL positioned, pressed, dragging, moved, opened, animate;
static BOOL bubble_left, activating_bubble;
static BOOL bubble_dirty;
static BYTE bubble_opacity;
static POINT bubble_painted_at;
// A row's id: below SECRETARY_SLOTS a numbered slot (the settings file and the account's `slots`); from there on the
// account's other shortcuts (zlinks.c: this PC's programs and the web shortcuts past slot 30), SECRETARY_SLOTS + i.
// One order for all of them, the same as the web page's and the phone's (Kim 2026-12-12: "shortcut sequence not applied"):
// pinned first, then the folder's place in the tree, then the link's `ord`, then its id. A numbered slot takes its place from
// the account's link with the same text (its slot number says nothing: the `slots` document and the list arrive apart);
// a slot with no link yet (signed out, the list not read) goes by its number, as the server numbers a new link. A row's
// NUMBER is its place in that list (row_num, no gaps, recomputed at every build_rows): the keycaps and the keys 1-9 follow it.
// A drag moves the link (zlinks_move); only with no links the slots swap their texts (slot_move_plan).
#define ROW_MAX (SECRETARY_SLOTS + ZLINK_KEEP)
typedef struct { int pin, frank; double ord; char id[12]; } RowKey;
static RowKey row_key[ROW_MAX];            // by row id
static BOOL link_slotted[ZLINK_KEEP];      // that link is a numbered slot's: no row of its own
static int row_num[ROW_MAX];               // a row's place in the whole list (1 = first), 0 = not listed
static int all_rows[ROW_MAX], all_count;   // the whole list in order (the keys 1-9 open all_rows[0..8])
static int rows[ROW_MAX], row_count, armed_key, focus_item, selected = -1;
// The shortcut list shows SECRETARY_BUBBLE_ROWS rows and scrolls (wheel, a drag of a finger or the mouse, the arrow
// keys). list_off is the scroll position in 96-dpi pixels as drawn, list_goal where it is heading (eased in render_bubble).
static int list_off, list_goal, wheel_rest;
static BOOL list_down, list_drag, list_touch;
static POINT list_from;
static int list_from_off;
static UINT32 list_touch_id;
// Reordering by drag (Kim 2026-12-08: "let me change 바로가기 menus sequence with drag on aimon bubble chat directly"): the row
// carried (-1 none), the row it would land on, its group's first and last row (pinned rows move among the pinned ones, the
// others among the others: the list is pinned first), the carried row's top and where in it the pointer holds it (96-dpi,
// list coordinates: 0 = the first row's top), the pointer's last y (client px, for the scroll at the list's edges), and
// every row's eased offset from its place (the others slide aside; a dropped row settles from where it was let go).
static int move_item = -1, move_to, move_lo, move_hi, move_top, move_grab, move_ypx;
static int move_pending = -1;   // the row a pointer move of 6 px carries: pressed with the mouse, or held 500 ms by a finger or a pen
static UINT32 move_ptr;         // the finger or pen of a carry (0 = the mouse)
static POINT move_from;         // where that press began (client px)
static SecretaryShortcut move_what;   // the carried shortcut: a drop moves it only if its slot still holds it
static char move_link[12];            // or its link's id (a row with a link moves by the link): the drop checks it is still that row
static double row_shift[ROW_MAX];
static void move_reset(void);
// Moving a button of the bubble by drag (Kim 2026-12-08: "let users can change button position using drag, just like
// shortcuts except quit aimon and aimon menu"): the button carried (an index of actions[], -1 none), the place it would land
// on, the button a press may carry (the mouse after 6 px, a finger or a pen after a 500 ms hold), that contact (0 the
// mouse), where the press began (client px), the carried button's top-left and where in it the pointer holds it (96-dpi
// card coordinates), and every button's eased offset from its place (the others slide aside; a dropped one settles).
// 아이몬 메뉴 and 아이몬 종료, always the last two, never move.
static int bmove_item = -1, bmove_to, bmove_pending = -1;
static UINT32 bmove_ptr;
static POINT bmove_from;
static double bmove_x, bmove_y, bmove_gx, bmove_gy;
static double bshift_x[BUBBLE_KINDS], bshift_y[BUBBLE_KINDS];
// The moves sent and not answered yet, in order: the first is in flight and the next goes after its answer, so the server
// applies them in the order they were made (미나미 #30: one thread each could reach it the other way round). The layout the
// account last confirmed (the config's when the first went), and what the bubble shows meanwhile in place of [secretary]
// bubble: that layout with the waiting moves applied, so a failed move leaves out exactly that move. The in-flight move's
// number: any other answer changes nothing.
#define BMOVE_QUEUE 8
static struct { int kind, ref; BOOL after, keyop; WCHAR letter; } bmove_queue[BMOVE_QUEUE];   // keyop: a letter set (bubble_key_*), not a move
static int bmove_queued;
static WCHAR bubble_confirmed[256], bubble_moved[256];
static int bmove_seq;
static DWORD bubble_moved_at;   // the last send or answer; none for a minute: the moves are let go and zsync's copy shows
#define BMOVE_TIMER 78
static void bmove_reset(void);
static BOOL bmove_send_first(void);
static void bmove_drop(BOOL keep);
static void bmove_by_key(int step);
static int actions[BUBBLE_KINDS], action_count;
static WCHAR action_key[BUBBLE_KINDS];   // the lowercase letter that presses each button (말풍선 구성 `id:k`), 0 = none; parallel to actions
static BOOL key_first;                   // the key now down was the first one typed (nothing before it in the filter or the IME)
static HWND bubble_front;   // the window in front when the bubble opened (화면 녹화's window recording)
static HWND page_browser; // the browser in front when the bubble opened
static UINT page_request;
// click_pixel and sprite_bounds describe the painted sprite. A blended frame
// leaves them stale; ensure_measured measures it only when they are used.
static BOOL measured;
// Shift tapped twice in the bubble closes it (bubble_shift_key). The bubble
// has the keyboard focus, so it sees the keys itself: the keyboard hook got
// none of them while the bubble was in front (measured 2026-11-26).
static BOOL bubble_shift_alone, bubble_shift_first;
static DWORD bubble_shift_down_at, bubble_shift_up_at;
static int pending_slot = -1;
static BOOL bubble_writes;   // the bubble is saving a setting itself (a quick switch, 삭제, 실행 취소): its reload keeps it open
static int command_pose;
static DWORD command_started, attention_started;
static POINT hint_hit;
static BOOL hint_animate, hint_sleeping;
static BOOL hint_waiting;
static BOOL saying_goodbye;
static struct {
    double speed, cruise, distance, traveled, stop, gait;
    POINT origin, goal;
    int curve;
    DWORD started, next, last_frame, duration, seed, clip_ms;
    int state;
    BOOL left, fast, face_right;
    BOOL curious;      // this walk stops for a nearby pointer
    BOOL then_look;    // after this walk, look around at the new spot (explore)
    // 0 roam, 1 explore, 2 scamper, 3 approach the pointer, 4 turn on the
    // spot; start_walk reads it, the arrival (arrive) clears it.
    int walk_kind;
    unsigned then_routine, then_after; // routine and optional follow-up on arrival
    BOOL from_rest;    // the nap began from the resting loaf
    DWORD twitch_at;   // next small movement in deep sleep
    BOOL paw_shift, loaf_groom;
    BOOL long_clip;
} pet_motion;
// Reactions start only when the cat is free; anything else is dropped, never
// replayed later. Interest falls with repeated stimulation and recovers.
// A behaviour asked for by the routine that led into it (lying down after
// kneading); pick_behaviour starts it instead of choosing.
static BOOL (WINAPI *process_path)(HANDLE, DWORD, LPWSTR, PDWORD);

/* State the paint/tween path reads that the core owns. These are a read-only
 * mirror, refreshed by core_sync_view() after every tm_core_tick(). */
static struct {
    DWORD started, seen;
    unsigned clip, tempo, breaths, last_accent;
    unsigned routine, last_routine, bridge;
    unsigned prev_routine, chain, follow, after;
} idle_motion;
static double walk_x, walk_y;
static POINT walk_at = {LONG_MIN, LONG_MIN};

typedef struct { BYTE source, target; BYTE source_trim, entry; } IdleBridge;
#include "assets/tailmon/handoffs/table.h"
#define IDLE_BRIDGE_CUE 0x10000u

/* --- platform-independent brain (tailmon_core.c) ---------------------------------
 * Everything that decides what Tailmon does and which motion.bin frame shows
 * lives in the core. This file supplies the Windows platform callbacks, mirrors
 * the core's view into the paint path's globals, and does the pixels. */
static DWORD animation_now(void);
static TmCore *pet_core;
static TmView pet_view;
/* A Vim command from the hook thread is parked here and handed to the core on
 * the UI thread (the core is single-threaded). */
static volatile LONG core_pending_command;
static volatile LONG core_pending_tick;

static uint32_t core_now(void *user) { (void)user; return animation_now(); }
static uint32_t core_tick_ms(void *user) { (void)user; return GetTickCount(); }
static int core_local_minutes(void *user)
{
    SYSTEMTIME t;
    (void)user;
    GetLocalTime(&t);
    return t.wHour * 60 + t.wMinute;
}
static void core_work_area(void *user, TmRect *r)
{
    (void)user;
    r->left = work.left; r->top = work.top;
    r->right = work.right; r->bottom = work.bottom;
}
static void core_screen_bounds(void *user, TmRect *r)
{
    (void)user;
    r->left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    r->top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    r->right = r->left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    r->bottom = r->top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
}
static int core_pointer(void *user, int32_t *x, int32_t *y)
{
    POINT p;
    (void)user;
    if (!GetCursorPos(&p)) return 0;
    *x = p.x; *y = p.y;
    return 1;
}
static int core_held_motion(void *user) { (void)user; return input_secretary_motion(); }
static int core_input_locked(void *user) { (void)user; return input_is_locked(); }
static int core_bubble_open(void *user) { (void)user; return opened; }
static int core_hint_open(void *user) { (void)user; return hint_is_open(); }

static TmPlatform core_platform(void)
{
    TmPlatform p;
    ZeroMemory(&p, sizeof(p));
    p.now_ms = core_now;
    p.tick_ms = core_tick_ms;
    p.local_minutes = core_local_minutes;
    p.work_area = core_work_area;
    p.screen_bounds = core_screen_bounds;
    p.pointer = core_pointer;
    p.held_motion = core_held_motion;
    p.input_locked = core_input_locked;
    p.bubble_open = core_bubble_open;
    p.hint_open = core_hint_open;
    return p;
}


/* Mirror the core's brain state into the globals the paint/tween path reads. */
static void core_sync_view(void)
{
    if (!pet_core) return;
    tm_core_view(pet_core, &pet_view);
    reaction = pet_view.reaction;
    command_pose = pet_view.command_pose;
    command_started = pet_view.command_started;
    reaction_started = pet_view.reaction_started;
    attention_started = pet_view.attention_started;
    hint_waiting = pet_view.hint_waiting;
    hint_sleeping = pet_view.hint_sleeping;
    hint_animate = pet_view.hint_animate;
    hint_hit.x = pet_view.hint_hit_x;
    hint_hit.y = pet_view.hint_hit_y;
    born = pet_view.born;
    pulse = pet_view.pulse;
    last_hint = pet_view.last_hint;
    last_yawn = pet_view.last_yawn;
    last_activity = pet_view.last_activity;
    saying_goodbye = pet_view.saying_goodbye;
    pressed = pet_view.pressed;
    dragging = pet_view.dragging;
    moved = pet_view.moved;
    pet_motion.state = pet_view.state;
    pet_motion.loaf_groom = pet_view.loaf_groom;
    pet_motion.paw_shift = pet_view.paw_shift;
    idle_motion.routine = pet_view.idle_routine;
    idle_motion.bridge = pet_view.idle_bridge;
    anchor.x = pet_view.anchor_x;
    anchor.y = pet_view.anchor_y;
    walk_at.x = pet_view.walk_at_x;
    walk_at.y = pet_view.walk_at_y;
    walk_x = pet_view.walk_x;
    walk_y = pet_view.walk_y;
}

/* The brain's reaction entry and a couple of read helpers, forwarded to the core. */
static void react(int action) { tm_core_react(pet_core, action); core_sync_view(); }
static BOOL sleepy_state(void)
{
    return pet_view.state == PET_NAP || pet_view.state == PET_REST || pet_view.state == PET_WAKE;
}

/* Asynchronous entry from the low-level keyboard hook and worker threads: park
 * the command with its time; frame() hands it to the core on the UI thread. */
void secretary_command(int command)
{
    if (g_cfg.secretary_enabled && g_cfg.secretary_react) {
        InterlockedExchange(&core_pending_tick, (LONG)GetTickCount());
        InterlockedExchange(&core_pending_command, command);
    }
}


/* The core's picture choice, in the pose-key/IdleBridge idiom this file uses. */
static int pose_key_for(int pose) { return tm_core_pose_key(pet_core, pose); }
static unsigned idle_routine_end(SecretaryMotion routine, unsigned bridge)
{
    return bridge ? routine.count + 4 - idle_bridges[bridge - 1].source_trim
                  : routine.count + 2;
}

// A web shortcut switches to the open browser's tab that shows its page
// (uia.c reads the tabs and selects one; nothing is typed), or opens the page
// in a new tab of that browser.
static struct {
    const WCHAR *exe;
    HWND target;
    DWORD began, sent;
    UINT request;
    BOOL looking, maximizing;
    WCHAR browser_path[MAX_PATH];
    WCHAR url[SECRETARY_TARGET_MAX];
} launch;
static UINT next_browser_request;
static BOOL app_window(HWND wnd, const WCHAR *exe);

static int px(int n) { return MulDiv(n, dpi, 96); }
// The dpi the brain measures her world with (tm_core_set_metrics). In species mode it grows with [secretary] size, so
// her pace, walks and margins grow with her drawing, as on Android (whose dpi follows her height): at 150 % her drawn
// stride is half as long again, and walked at the 100 % pace her feet slid.
static int core_dpi(void)
{
    return species ? MulDiv((int)dpi, SECRETARY_SIZE_PCT(drawn_size), 100) : (int)dpi;
}

static DWORD animation_now(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (DWORD)(now.QuadPart * 1000 / animation_frequency.QuadPart);
}

// One frame per display refresh, FRAME_LEAD_MS before the vertical blank at
// which the compositor shows it. DWM gives the refresh period and the time of
// a recent blank (read again every second); when it cannot, 60 Hz. A frame
// every 8 ms painted twice per 60 Hz refresh, and the compositor showed only
// the second. The timer callback arms the one-shot timer for the next blank.
#define DWM_TIMING_INFO_SIZE 292 // sizeof(DWM_TIMING_INFO), packed
#define FRAME_LEAD_MS 4
static HRESULT (WINAPI *dwm_timing)(HWND, void *);
static LONGLONG refresh_qpc, vblank_qpc, last_frame_qpc; // timer callback only
static DWORD timing_read;
static volatile LONG frame_interval_us = FALLBACK_FRAME_MS * 1000; // read by the UI thread

static void read_refresh(LONGLONG now)
{
    BYTE info[DWM_TIMING_INFO_SIZE];
    LONGLONG period = 0, vblank = 0, second = animation_frequency.QuadPart;
    UINT32 size = sizeof(info);
    ZeroMemory(info, sizeof(info));
    CopyMemory(info, &size, sizeof(size));
    if (dwm_timing && SUCCEEDED(dwm_timing(NULL, info))) {
        CopyMemory(&period, info + 12, sizeof(period));
        CopyMemory(&vblank, info + 28, sizeof(vblank));
    }
    if (period < second / 250 || period > second / 20) {
        period = second / 60;
        vblank = vblank_qpc ? vblank_qpc : now;
    }
    refresh_qpc = period;
    vblank_qpc = vblank;
    InterlockedExchange(&frame_interval_us, (LONG)(period * 1000000 / second));
}

static BOOL arm_frame_timer(void)
{
    LARGE_INTEGER now, due;
    LONGLONG second = animation_frequency.QuadPart, lead = second * FRAME_LEAD_MS / 1000;
    LONGLONG target, ahead;
    QueryPerformanceCounter(&now);
    if (!refresh_qpc || GetTickCount() - timing_read >= 1000) {
        read_refresh(now.QuadPart);
        timing_read = GetTickCount();
    }
    // The first blank at least a millisecond after the lead, never two
    // frames for one blank.
    ahead = now.QuadPart + lead + second / 1000 - vblank_qpc;
    target = vblank_qpc + (ahead > 0 ? ahead / refresh_qpc + 1 : 0) * refresh_qpc - lead;
    if (target - last_frame_qpc < refresh_qpc / 2) target += refresh_qpc;
    last_frame_qpc = target;
    due.QuadPart = -((target - now.QuadPart) * 10000000 / second);
    if (due.QuadPart > -10000) due.QuadPart = -10000;
    return SetWaitableTimer(frame_timer, &due, 0, NULL, NULL, FALSE);
}

static VOID CALLBACK request_frame(PVOID context, BOOLEAN timed_out)
{
    (void)timed_out;
    // Painting can fall behind the timer. Keep at most one frame queued.
    if (InterlockedExchange(&frame_posted, 1) == 0 &&
        !PostMessageW((HWND)context, WM_SECRETARY_FRAME, 0, 0))
        InterlockedExchange(&frame_posted, 0);
    arm_frame_timer();
}

static void stop_frame_timer(void)
{
    MSG msg;
    if (frame_wait) UnregisterWaitEx(frame_wait, INVALID_HANDLE_VALUE);
    if (frame_timer) CloseHandle(frame_timer);
    frame_wait = frame_timer = NULL;
    if (pet) {
        KillTimer(pet, 1);
        while (PeekMessageW(&msg, pet, WM_SECRETARY_FRAME, WM_SECRETARY_FRAME, PM_REMOVE)) {}
    }
    InterlockedExchange(&frame_posted, 0);
}

static void start_frame_timer(void)
{
    stop_frame_timer();
    if (animate) {
        frame_timer = create_high_res_timer();
        refresh_qpc = last_frame_qpc = 0;
        if (frame_timer && arm_frame_timer() &&
            RegisterWaitForSingleObject(&frame_wait, frame_timer, request_frame, pet,
                                        INFINITE, WT_EXECUTEDEFAULT))
            return;
        stop_frame_timer();
    }
    InterlockedExchange(&frame_interval_us, FALLBACK_FRAME_MS * 1000);
    SetTimer(pet, 1, FALLBACK_FRAME_MS, NULL);
}

static int layout_height(void) { return use_atlas ? sprite.size.cx : sprite.size.cy; }

static int clamp(int value, int low, int high)
{
    if (high < low || value < low) return low;
    return value > high ? high : value;
}

static void free_canvas(Canvas *c)
{
    if (c->graphics) GdipDeleteGraphics(c->graphics);
    if (c->bitmap) GdipDisposeImage((GpImage *)c->bitmap);
    if (c->old) SelectObject(c->dc, c->old);
    if (c->dib) DeleteObject(c->dib);
    if (c->dc) DeleteDC(c->dc);
    ZeroMemory(c, sizeof(*c));
}

static BOOL make_canvas(Canvas *c, int width, int height)
{
    BITMAPINFO info = {0};

    free_canvas(c);
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    c->dc = CreateCompatibleDC(NULL);
    if (!c->dc) return FALSE;
    c->dib = CreateDIBSection(c->dc, &info, DIB_RGB_COLORS,
                              (void **)&c->pixels, NULL, 0);
    if (!c->dib) goto fail;
    c->old = SelectObject(c->dc, c->dib);
    if (GdipCreateBitmapFromScan0(width, height, width * 4, PixelFormat32bppPARGB,
                                  (BYTE *)c->pixels, &c->bitmap) != Ok ||
        GdipGetImageGraphicsContext((GpImage *)c->bitmap, &c->graphics) != Ok)
        goto fail;
    c->size = (SIZE){width, height};
    GdipSetSmoothingMode(c->graphics, SmoothingModeAntiAlias);
    GdipSetTextRenderingHint(c->graphics, TextRenderingHintAntiAliasGridFit);
    GdipSetInterpolationMode(c->graphics, InterpolationModeHighQualityBicubic);
    return TRUE;
fail:
    free_canvas(c);
    return FALSE;
}

static BOOL present(HWND wnd, const Canvas *c, POINT at, BYTE opacity)
{
    POINT source = {0, 0};
    SIZE size = c->size;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    // The screen recorder's "only Aimon" takes her own picture, not the screen behind her.
    if (wnd == pet) recorder_pet_frame(wnd, c->pixels, size.cx, size.cy, at, opacity);
    return UpdateLayeredWindow(wnd, NULL, &at, &size, c->dc, &source, 0, &blend, ULW_ALPHA);
}

static void publish_hit_map(void)
{
    PetHitMap *next = next_hit_map;
    size_t i, count = (size_t)sprite.size.cx * sprite.size.cy;
    size_t bytes = (count + 7) / 8;
    if (bytes > next->capacity) {
        BYTE *mask = (BYTE *)realloc(next->mask, bytes);
        if (!mask) return;
        next->mask = mask;
        next->capacity = bytes;
    }
    for (i = 0; i + 8 <= count; i += 8) {
        const DWORD *q = sprite.pixels + i;
        next->mask[i / 8] = (BYTE)((q[0] >> 24 ? 1 : 0) | (q[1] >> 24 ? 2 : 0) |
                                   (q[2] >> 24 ? 4 : 0) | (q[3] >> 24 ? 8 : 0) |
                                   (q[4] >> 24 ? 16 : 0) | (q[5] >> 24 ? 32 : 0) |
                                   (q[6] >> 24 ? 64 : 0) | (q[7] >> 24 ? 128 : 0));
    }
    if (i < count) next->mask[i / 8] = 0;
    for (; i < count; ++i)
        if (sprite.pixels[i] >> 24)
            next->mask[i / 8] |= (BYTE)(1u << (i % 8));
    next->window = pet;
    SetRect(&next->bounds, pet_at.x, pet_at.y,
            pet_at.x + sprite.size.cx, pet_at.y + sprite.size.cy);
    AcquireSRWLockExclusive(&hit_map_lock);
    active_hit_map = next;
    next_hit_map = next == &hit_maps[0] ? &hit_maps[1] : &hit_maps[0];
    ReleaseSRWLockExclusive(&hit_map_lock);
}

static void clear_hit_map(void)
{
    AcquireSRWLockExclusive(&hit_map_lock);
    active_hit_map = NULL;
    ReleaseSRWLockExclusive(&hit_map_lock);
}

static HWND volatile dialogs[SECRETARY_DIALOGS];
static LONG volatile dialog_active[SECRETARY_DIALOGS];

void secretary_dialog_state(int which, HWND dialog, BOOL active)
{
    if (which < 0 || which >= SECRETARY_DIALOGS) return;
    dialogs[which] = dialog;
    InterlockedExchange(&dialog_active[which], dialog && active);
    // Above Tailmon while in use; back among normal windows once the user
    // switches away, so an inactive dialog never covers other apps.
    if (dialog)
        SetWindowPos(dialog, active ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    input_pointer_refresh();
}

BOOL secretary_dialog_foreground(void)
{
    HWND fg = GetForegroundWindow();
    int i;
    for (i = 0; i < SECRETARY_DIALOGS; ++i)
        if (fg && dialogs[i] == fg) return TRUE;
    return FALSE;
}

// Mouse hook: a press inside an active dialog belongs to the dialog, never
// to the pet drawn underneath it.
static BOOL over_active_dialog(POINT screen)
{
    int i;
    for (i = 0; i < SECRETARY_DIALOGS; ++i) {
        HWND dialog = dialogs[i];
        RECT r;
        if (dialog && InterlockedCompareExchange(&dialog_active[i], 0, 0) &&
            IsWindowVisible(dialog) && GetWindowRect(dialog, &r) && PtInRect(&r, screen))
            return TRUE;
    }
    return FALSE;
}

#ifndef BS_TYPEMASK
#define BS_TYPEMASK 0x0000000FL
#endif

typedef struct {
    const RECT *monitor;
    ClickTarget *out;
    int room, count;
} DialogTargets;

static BOOL CALLBACK add_dialog_control(HWND control, LPARAM lp)
{
    DialogTargets *targets = (DialogTargets *)lp;
    WCHAR cls[32] = L"";
    LONG style = GetWindowLongW(control, GWL_STYLE);
    RECT r;
    BOOL wanted;

    if (targets->count >= targets->room) return FALSE;
    if (!IsWindowVisible(control) || !IsWindowEnabled(control)) return TRUE;
    GetClassNameW(control, cls, 32);
    if (_wcsicmp(cls, L"Button") == 0)
        wanted = (style & BS_TYPEMASK) != BS_GROUPBOX;
    else
        wanted = (style & WS_TABSTOP) || _wcsicmp(cls, L"ComboBox") == 0 ||
                 _wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"ListBox") == 0;
    if (!wanted || !GetWindowRect(control, &r) || !IntersectRect(&r, &r, targets->monitor))
        return TRUE;
    targets->out[targets->count].rc = r;
    targets->out[targets->count].click.x = (r.left + r.right) / 2;
    targets->out[targets->count].click.y = (r.top + r.bottom) / 2;
    ++targets->count;
    return TRUE;
}

// Click hints skip Vim's own process (UI Automation must not query it), so the
// dialogs publish their controls here. Generic: every control of every open
// dialog, whether the pointer is hidden, keyboard-driven or the real mouse.
static int bubble_targets(const RECT *monitor, ClickTarget *out, int room);

int secretary_dialog_targets(const RECT *monitor, ClickTarget *out, int room)
{
    DialogTargets targets = {monitor, out, room, 0};
    int i;
    for (i = 0; i < SECRETARY_DIALOGS && targets.count < room; ++i) {
        HWND dialog = dialogs[i];
        if (dialog && IsWindowVisible(dialog) && !IsIconic(dialog))
            EnumChildWindows(dialog, add_dialog_control, (LPARAM)&targets);
    }
    if (targets.count < room)   // the 메모 panel draws its own rows, chips and buttons
        targets.count += notes_targets(monitor, out + targets.count, room - targets.count);
    if (targets.count < room)   // the open bubble's rows, quick settings and buttons are hint targets too
        targets.count += bubble_targets(monitor, out + targets.count, room - targets.count);
    return targets.count;
}

BOOL secretary_route_button(UINT message, POINT screen)
{
    HWND *routed, window;
    BOOL down;
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)
        routed = &routed_left;
    else if (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP)
        routed = &routed_right;
    else
        return FALSE;
    down = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN;
    if (down) {
        PetHitMap *map;
        if (over_active_dialog(screen)) return FALSE;
        if (!TryAcquireSRWLockShared(&hit_map_lock)) return FALSE;
        map = active_hit_map;
        window = NULL;
        if (map && PtInRect(&map->bounds, screen)) {
            size_t i = (size_t)(screen.y - map->bounds.top) *
                       (map->bounds.right - map->bounds.left) + screen.x - map->bounds.left;
            if (map->mask[i / 8] & (1u << (i % 8))) window = map->window;
        }
        ReleaseSRWLockShared(&hit_map_lock);
        if (!window || !PostMessageW(window, WM_SECRETARY_BUTTON, message,
                                    MAKELPARAM((WORD)screen.x, (WORD)screen.y)))
            return FALSE;
        *routed = window;
        if (message == WM_LBUTTONDOWN) InterlockedExchange(&routed_left_down, 1);
    } else {
        window = *routed;
        if (!window) return FALSE;
        *routed = NULL;
        if (message == WM_LBUTTONUP) InterlockedExchange(&routed_left_down, 0);
        PostMessageW(window, WM_SECRETARY_BUTTON, message,
                     MAKELPARAM((WORD)screen.x, (WORD)screen.y));
    }
    return TRUE;
}

void secretary_reset_buttons(void)
{
    routed_left = routed_right = NULL;
    InterlockedExchange(&routed_left_down, 0);
}

static BOOL white(DWORD pixel)
{
    return (pixel & 255) >= 240 && ((pixel >> 8) & 255) >= 240 &&
           ((pixel >> 16) & 255) >= 240;
}

// JPEGs can use a flat white backdrop. Flood from the perimeter, preserving
// white areas enclosed by outlines and respecting existing PNG transparency.
static void clear_backdrop(Canvas *c, RECT art)
{
    int w = c->size.cx, h = c->size.cy, head = 0, tail = 0;
    int x, y, i, *queue;
    for (y = art.top; y < art.bottom; ++y)
        for (x = art.left; x < art.right; ++x)
            if ((c->pixels[y * w + x] >> 24) < 250)
                return;
    queue = (int *)malloc((size_t)w * h * sizeof(*queue));
    if (!queue) return;
    for (y = art.top; y < art.bottom; ++y) {
        for (x = art.left; x < art.right; ++x) {
            i = y * w + x;
            if ((x == art.left || x == art.right - 1 || y == art.top ||
                 y == art.bottom - 1) && white(c->pixels[i])) {
                c->pixels[i] = 0;
                queue[tail++] = i;
            }
        }
    }
    while (head < tail) {
        int adjacent[4], j;
        i = queue[head++];
        adjacent[0] = i % w ? i - 1 : i;
        adjacent[1] = i % w < w - 1 ? i + 1 : i;
        adjacent[2] = i >= w ? i - w : i;
        adjacent[3] = i + w < w * h ? i + w : i;
        for (j = 0; j < 4; ++j) {
            int p = adjacent[j];
            if (white(c->pixels[p])) {
                c->pixels[p] = 0;
                queue[tail++] = p;
            }
        }
    }
    free(queue);
}

static int measure_sprite(POINT *click, RECT *bounds);

static void ensure_measured(void)
{
    if (!measured && sprite.pixels) measure_sprite(&click_pixel, &sprite_bounds);
    measured = TRUE;
}

// A blended frame is shown only with some ink in it. The body sits in the
// lower half, so look there first.
static BOOL sprite_has_ink(size_t count)
{
    size_t i;
    for (i = count / 2; i < count; ++i)
        if (sprite.pixels[i] >> 24 >= 128) return TRUE;
    for (i = 0; i < count / 2; ++i)
        if (sprite.pixels[i] >> 24 >= 128) return TRUE;
    return FALSE;
}

static int measure_sprite(POINT *click, RECT *bounds)
{
    int width = sprite.size.cx, height = sprite.size.cy, center_y = layout_height() / 2;
    int x, y, area = 0, nearest = INT_MAX;
    SetRect(bounds, width, height, 0, 0);
    for (y = 0; y < height; ++y) {
        for (x = 0; x < width; ++x) {
            int dx = x - width / 2, dy = y - center_y;
            int distance = dx * dx + dy * dy;
            if (sprite.pixels[y * width + x] >> 24 < 128) continue;
            ++area;
            if (x < bounds->left) bounds->left = x;
            if (x >= bounds->right) bounds->right = x + 1;
            if (y < bounds->top) bounds->top = y;
            if (y >= bounds->bottom) bounds->bottom = y + 1;
            if (distance < nearest) {
                *click = (POINT){x, y};
                nearest = distance;
            }
        }
    }
    return area;
}

// Some generated atlases leave low-opacity pixels across otherwise empty
// cells. Clear the haze in the rendered window and retain soft ink edges.
static void remove_alpha_haze(size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i) {
        DWORD p = sprite.pixels[i];
        int a = p >> 24;
        if (a <= 48) {
            sprite.pixels[i] = 0;
        } else {
            DWORD alpha = (DWORD)clamp((a - 48) * 255 / 200, 0, 255);
            DWORD r = ((p >> 16) & 255) * alpha / a;
            DWORD g = ((p >> 8) & 255) * alpha / a;
            DWORD b = (p & 255) * alpha / a;
            sprite.pixels[i] = (alpha << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

static void align_floor(RECT *bounds, POINT *click, int floor)
{
    int height = layout_height();
    int dy = clamp(floor - bounds->bottom, -bounds->top, height - bounds->bottom);
    size_t stride = (size_t)sprite.size.cx * sizeof(DWORD);
    BYTE *pixels = (BYTE *)sprite.pixels;
    if (dy > 0) {
        MoveMemory(pixels + dy * stride, pixels, (size_t)(height - dy) * stride);
        ZeroMemory(pixels, dy * stride);
    } else if (dy < 0) {
        MoveMemory(pixels, pixels + (size_t)(-dy) * stride, (size_t)(height + dy) * stride);
        ZeroMemory(pixels + (height + dy) * stride, -dy * stride);
    }
    OffsetRect(bounds, 0, dy);
    click->y += dy;
}

static int pose_group(int pose)
{
    int first = pose / POSES_PER_SHEET * POSES_PER_SHEET;
    int cel = pose - first;
    switch (first) {
    case ATTENTION_FIRST:
    case WALK_DETAIL_FIRST: return first;
    case WALK_FIRST: return cel < 12 ? first : first + 12;
    case REST_FIRST: return cel < 12 ? first : first + 12;
    case SCROLL_DETAIL_FIRST:
    case IDLE_DETAIL_FIRST:
    case INTERACTION_FIRST: return first + cel / 8 * 8;
    default: return first + cel / 4 * 4;
    }
}

static int render_cel(GpImage *sheet, UINT width, UINT height, int index, int x, int y, int size, int clip_height)
{
    int cel = index % POSES_PER_SHEET, col = cel % POSES_PER_ROW, row = cel / POSES_PER_ROW;
    size_t count = (size_t)sprite.size.cx * clip_height;
    int left = col * width / POSES_PER_ROW, top = row * height / POSES_PER_ROW;
    int right = (col + 1) * width / POSES_PER_ROW, bottom = (row + 1) * height / POSES_PER_ROW;
    GdipGraphicsClear(sprite.graphics, 0);
    if (GdipDrawImageRectRectI(sprite.graphics, sheet, x, y, size, size,
                              left, top, right - left, bottom - top,
                              UnitPixel, NULL, NULL, NULL) != Ok) return 0;
    GdipFlush(sprite.graphics, FlushIntentionSync);
    ZeroMemory(sprite.pixels + count, (size_t)sprite.size.cx * (sprite.size.cy - clip_height) * sizeof(DWORD));
    remove_alpha_haze(count);
    return measure_sprite(&pose_clicks[index], &pose_bounds[index]);
}

static int body_center(RECT bounds, BOOL carried)
{
    int x, y, span = bounds.bottom - bounds.top, w = sprite.size.cx;
    int first = bounds.top + span * (carried ? 1 : 2) / 4;
    int last = carried ? bounds.top + span * 3 / 5 : bounds.bottom;
    int sum = 0, area = 0;
    for (y = first; y < last; ++y) {
        for (x = bounds.left; x < bounds.right; ++x) {
            if (sprite.pixels[y * w + x] >> 24 < 128) continue;
            sum += x;
            ++area;
        }
    }
    return area ? sum / area : (bounds.left + bounds.right) / 2;
}

static BOOL draw_atlas(GpImage *sheet, UINT width, UINT height, int first, int *idle_area)
{
    int index, begin, end = first + POSES_PER_SHEET, size = sprite.size.cx;
    int areas[POSES_PER_SHEET], centers[POSES_PER_SHEET], height_limit = sprite.size.cy;
    int safe_margin = px(4), floor = MulDiv(size, 88, 100);
    size_t count = (size_t)size * height_limit;
    if (width < 4 * 16 || height < 4 * 16 || width > 8192 || height > 8192) return FALSE;
    for (index = first; index < end; ++index) {
        int group = pose_group(index);
        areas[index - first] = render_cel(sheet, width, height, index, 0, 0, size, size);
        if (!areas[index - first]) return FALSE;
        centers[index - first] = body_center(pose_bounds[index], group == 8 || group == INTERACTION_FIRST);
    }
    for (begin = first; begin < end;) {
        int stop = begin, span_x = 0, span_y = 0, scaled, center = 0;
        double area_total = 0;
        BOOL carried = begin == 8 || begin == INTERACTION_FIRST;
        int clip_height = carried ? height_limit : size;
        int bottom = carried ? clip_height - safe_margin : floor;
        // Match the body across clips and keep one scale through each motion.
        // A curled sleeper naturally hides part of the body behind its head.
        for (; stop < end && pose_group(stop) == begin; ++stop) {
            RECT b = pose_bounds[stop];
            double visible = stop >= REST_FIRST + 3 && stop <= REST_FIRST + 7 ? 0.89 : 1.0;
            area_total += areas[stop - first] / visible;
            center += centers[stop - first];
            span_x = max(span_x, b.right - b.left);
            span_y = max(span_y, b.bottom - b.top);
        }
        center /= stop - begin;
        scaled = begin == 0 ? MulDiv(size, MulDiv(size, 84, 100), max(span_x, span_y)) :
                 (int)lround(size * sqrt(*idle_area * (stop - begin) / area_total));
        scaled = clamp(scaled, MulDiv(size, 65, 100), MulDiv(size, 155, 100));
        scaled = min(scaled, (size - 2 * safe_margin) * size / span_x);
        scaled = min(scaled, (bottom - safe_margin) * size / span_y);
        for (index = begin; index < stop; ++index) {
            RECT b = pose_bounds[index];
            int baseline = floor;
            int x = size / 2 - MulDiv(center, scaled, size), y, area;
            if (index >= WALK_FIRST + 8 && index < WALK_FIRST + 12 && (index & 1))
                baseline -= px(6);
            x = clamp(x, safe_margin - MulDiv(b.left, scaled, size),
                      size - safe_margin - MulDiv(b.right, scaled, size));
            y = carried ? (size - scaled) / 2 : baseline - MulDiv(b.bottom, scaled, size);
            y = clamp(y, safe_margin - MulDiv(b.top, scaled, size),
                      clip_height - safe_margin - MulDiv(b.bottom, scaled, size));
            area = render_cel(sheet, width, height, index, x, y, scaled, clip_height);
            if (!area) return FALSE;
            if (index == 0) *idle_area = area;
            if (!carried) align_floor(&pose_bounds[index], &pose_clicks[index], baseline);
            CopyMemory(pose_pixels + index * count, sprite.pixels, count * sizeof(DWORD));
        }
        begin = stop;
    }
    return TRUE;
}

// Keep the hint's click on the body through every frame it can display.
static int pose_alpha(int key, int x, int y)
{
    int w = sprite.size.cx, h = sprite.size.cy;
    if (key >= POSE_COUNT) x = w - 1 - x;
    return pose_pixels[((size_t)(key % POSE_COUNT) * h + y) * w + x] >> 24;
}

static BOOL stable_clip_hit(int first, int frames, const int *leading, int leading_count, POINT *hit)
{
    int w = sprite.size.cx, h = sprite.size.cy;
    int center_y = layout_height() * 5 / 8;
    int x, y, best = INT_MAX;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            int dx = x - w / 2, dy = y - center_y;
            int distance = dx * dx + dy * dy, pose;
            if (distance >= best) continue;
            if (sprite.pixels[y * w + x] >> 24 < 160 ||
                (blend_ms && blend_from[y * w + x] >> 24 < 160)) continue;
            for (pose = first; pose < first + frames; ++pose)
                if (pose_alpha(pose, x, y) < 160) break;
            if (pose == first + frames) {
                int i;
                for (i = 0; i < leading_count; ++i)
                    if (pose_alpha(leading[i], x, y) < 160) break;
                if (i != leading_count) continue;
                *hit = (POINT){x, y};
                best = distance;
            }
        }
    }
    return best != INT_MAX;
}

static BOOL draw_sprite(void)
{
    UINT w, h;
    int width, height;
    int size = px(144);

    free(pose_pixels);
    pose_pixels = NULL;
    secretary_motion_close();
    bundled_accents = FALSE;
    tailmon_art[1 + SECRETARY_SCROLL_DETAIL] = FALSE;
    blend_ms = 0;
    painted_pose = -1;
    sample_to = -1;
    measured = FALSE;
    if (species) {
        // A square cell (the form's canvas) a little larger than the old cat's 164: Nyamo stands 3/4 of it; then
        // [secretary] size (60-150 %).
        drawn_size = g_cfg.secretary_size;
        size = clamp(MulDiv(MulDiv(px(184), SECRETARY_SIZE_PCT(drawn_size), 100), form_canvas, 160), 64, MAX_ATLAS_SIZE);
        if (!make_canvas(&sprite, size, size)) return FALSE;
        // After a rebuild re-open the form showing now (its pack was kept); Nyamo's is the bundled resource.
        if (strcmp(active_form, "nyamo") != 0 && active_pack && active_clips) {
            if (!secretary_motion_open_species_file(active_pack, active_pack_len, active_clips, active_clips_len,
                                                    sprite.size.cx, sprite.size.cy)) {
                snprintf(active_form, sizeof(active_form), "nyamo");
                if (!secretary_motion_open_species(g_hinst, sprite.size.cx, sprite.size.cy)) return FALSE;
            }
        } else if (!secretary_motion_open_species(g_hinst, sprite.size.cx, sprite.size.cy)) {
            return FALSE;
        }
        tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, core_dpi(), (uint32_t)frame_interval_us);
        return TRUE;
    }
    if (GdipGetImageWidth(image, &w) != Ok || GdipGetImageHeight(image, &h) != Ok ||
        !w || !h || w > INT_MAX || h > INT_MAX)
        return FALSE;
    if (use_atlas) {
        int sheet, poses = POSES_PER_SHEET, idle_area = 0;
        size_t count;
        size = clamp(px(164), 64, MAX_ATLAS_SIZE);
        // Leave room for dangling poses below the normal square layout.
        if (!make_canvas(&sprite, size, size + size / 5)) return FALSE;
        count = (size_t)size * sprite.size.cy;
        for (sheet = 0; sheet < SECRETARY_EXTRA_SHEETS; ++sheet)
            if (extra_images[sheet]) poses = (sheet + 2) * POSES_PER_SHEET;
        pose_pixels = (DWORD *)malloc((size_t)(poses + 2) * count * sizeof(DWORD));
        if (!pose_pixels) return FALSE;
        if (!draw_atlas(image, w, h, 0, &idle_area)) {
            free(pose_pixels);
            pose_pixels = NULL;
            return FALSE;
        }
        blend_from = pose_pixels + poses * count;
        blend_to = blend_from + count;
        for (sheet = 0; sheet < SECRETARY_EXTRA_SHEETS; ++sheet) {
            GpImage *extra = extra_images[sheet];
            extra_ready[sheet] = extra && GdipGetImageWidth(extra, &w) == Ok &&
                GdipGetImageHeight(extra, &h) == Ok && draw_atlas(extra, w, h, (sheet + 1) * POSES_PER_SHEET, &idle_area);
            if (extra && !extra_ready[sheet])
                app_log(L"secretary: an extra animation sheet could not be drawn");
        }
        if (tailmon_art[0]) {
            int index;
            secretary_motion_open(g_hinst, sprite.size.cx, sprite.size.cy);
            if (!extra_settings[SECRETARY_SCROLL_DETAIL][0] &&
                tailmon_art[1 + SECRETARY_REST] && extra_ready[SECRETARY_REST] &&
                tailmon_art[1 + SECRETARY_IDLE_DETAIL] && extra_ready[SECRETARY_IDLE_DETAIL] &&
                secretary_motion_find(REST_FIRST + 1, ACCENT_FIRST, POSE_COUNT).count) {
                bundled_accents = TRUE;
                tailmon_art[1 + SECRETARY_SCROLL_DETAIL] = TRUE;
            }
            // The endpoints and the intermediate frames share the same canvas.
            // A monitor scale change therefore resamples the whole sequence alike.
            for (index = 0; index < poses; ++index) {
                SecretaryMotion endpoint = {(unsigned)index, 1, FALSE, FALSE};
                if (tailmon_art[index / POSES_PER_SHEET] && secretary_motion_paint(endpoint, 0, sprite.pixels) &&
                    measure_sprite(&pose_clicks[index], &pose_bounds[index]))
                    CopyMemory(pose_pixels + index * count, sprite.pixels, count * sizeof(DWORD));
            }
        }
        /* Tell the core which sheets are ready and which are Tailmon art. */
        {
            uint32_t ready = 1u, tail = tailmon_art[0] ? 1u : 0u;
            int s;
            for (s = 0; s < SECRETARY_EXTRA_SHEETS; ++s) {
                if (extra_ready[s]) ready |= 1u << (s + 1);
                if (tailmon_art[s + 1]) tail |= 1u << (s + 1);
            }
            tm_core_set_art(pet_core, ready, tail, bundled_accents);
            tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, core_dpi(),
                                (uint32_t)frame_interval_us);
        }
        return TRUE;
    }
    width = w >= h ? size : clamp(MulDiv(size, (int)w, (int)h), 1, size);
    height = h >= w ? size : clamp(MulDiv(size, (int)h, (int)w), 1, size);
    if (!make_canvas(&sprite, width, height)) return FALSE;
    GdipGraphicsClear(sprite.graphics, 0);
    // TileFlipXY keeps resampling at a JPEG's outer edge fully opaque.
    {
        GpImageAttributes *attributes = NULL;
        if (GdipCreateImageAttributes(&attributes) == Ok)
            GdipSetImageAttributesWrapMode(attributes, WrapModeTileFlipXY, 0, FALSE);
        GdipDrawImageRectRectI(sprite.graphics, image, 0, 0, width, height,
                              0, 0, w, h, UnitPixel, attributes, NULL, NULL);
        if (attributes) GdipDisposeImageAttributes(attributes);
    }
    GdipFlush(sprite.graphics, FlushIntentionSync);
    clear_backdrop(&sprite, (RECT){0, 0, width, height});
    measured = TRUE;
    return measure_sprite(&click_pixel, &sprite_bounds) != 0;
}

static BOOL update_monitor(POINT point)
{
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info), {0}, {0}, 0};
    UINT new_dpi = dpi_for_monitor(monitor);

    if (GetMonitorInfoW(monitor, &info)) work = info.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (new_dpi == dpi && sprite.dib) return TRUE;
    dpi = new_dpi;
    return draw_sprite();
}

// Not hers to show here (tailmon_presence.c): another device holds her, this PC is not signed in, or no answer
// confirmed her yet. She walked off, is walking off, or never came, and stays off screen until
// secretary_presence_arrive. Hidden from the start: she shows only once the presence says so (fail closed).
static BOOL presence_hidden = TRUE;
static BOOL offscreen = TRUE;   // the last frame drew nothing of her
static BOOL aware_hidden;       // she is out because a full screen, a presentation or a share covers her (frame's hide_step); the presence module's arrival waits until it is gone
static BOOL dodge_pending;      // the teleport aside is playing; she is put down at dodge_to when it has hidden her

static void clamp_anchor(void)
{
    int margin = px(10);
    POINT was = anchor;
    anchor.x = clamp(anchor.x, work.left + margin, work.right - sprite.size.cx - margin);
    anchor.y = clamp(anchor.y, work.top + margin, work.bottom - layout_height() - margin);
    // The core owns her position; hand it a clamp that moved her.
    if (pet_core && !presence_hidden && (was.x != anchor.x || was.y != anchor.y))
        tm_core_set_position(pet_core, anchor.x, anchor.y);
}

static void store_position(void)
{
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, POSITION_KEY, 0, NULL, 0,
                        KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(key, L"Position", 0, REG_BINARY, (BYTE *)&anchor, sizeof(anchor));
        RegCloseKey(key);
    }
}

// ---- the bubble (Kim 2026-12-03: "modernize chat bubble and it's behavior"). The web page's look (web.html
// :root): a neutral card with one teal accent, light or dark as Windows apps are set, a soft shadow and a curved tail
// that is part of the card's outline (the border runs round it); rows with the web editor's letter avatar and a
// keycap for keys 1-9; hover, press and keyboard focus each have their own state (the focus ring only after a key,
// as :focus-visible; a press shows until the release and fires only on the item it started on); it pops out of the
// tail and shrinks back into it. Geometry in 96-dpi pixels of the window; PetBubble.java draws the same in dp.
#define CARD_X AT_BUBBLE_CARD_X            // the card's left edge: room for the shadow, and for the tail on her side
#define CARD_W (232 + MulDiv(232, 15 * clamp(g_cfg.secretary_tsize, 0, 2), 100))   // widens with the text size (115 %: 267, 130 %: 302)
#define CARD_Y AT_BUBBLE_CARD_Y
#define CARD_R AT_R_BUBBLE
#define TAIL_LEN AT_BUBBLE_TAIL_LEN          // how far the tail's tip stands out of the card
#define TAIL_HALF AT_BUBBLE_TAIL_HALF         // half the tail's base
#define BUBBLE_W (CARD_X + CARD_W + CARD_X)
#define ITEM_X (CARD_X + AT_BUBBLE_ITEM_INSET)  // rows and buttons span ITEM_X .. ITEM_X + ITEM_W
#define ITEM_W (CARD_W - 2 * AT_BUBBLE_ITEM_INSET)
#define LIST_Y AT_BUBBLE_LIST_Y
#define ROW_H AT_BUBBLE_ROW_H
#define ROW_PITCH AT_BUBBLE_ROW_PITCH         // a row and the 2 px between rows
#define BTN_H AT_BUBBLE_BTN_H
#define BTN_PITCH AT_BUBBLE_BTN_PITCH
#define EMPTY_H AT_BUBBLE_EMPTY_H           // the note shown instead of rows while there are none
#define SHADOW_PAD AT_BUBBLE_SHADOW_PAD        // below the card
#define HOVER_MS AT_MS_HOVER         // a highlight fades in over this

#define AIMON_THEME_TABLES   // aimon_theme.h: BubbleTheme and the light / dark / bought-theme / accent tables
#include "aimon_theme.h"
static BubbleTheme theme_now;   // the theme as made for this opening (make_theme: dark / light, accent, High Contrast)
static const BubbleTheme *bt = &bubble_light;
static ARGB card_edge = 0xff455a5e;   // the card's outline: `line`, or line-strong on a dark card (build_theme)
static BOOL bubble_motion = TRUE;   // the bubble's own animations: the pet's animate setting and Windows' client-area animations

static int hover_item = -1;    // the item under the mouse (rows, then row_count + button), -1 none
static int press_item = -1;    // the item a press started on; it fires only if released on it
static BOOL press_in;          // the press is still over press_item (drawn pressed)
static int lit_item = -1;      // the highlighted item (hover, else the keyboard focus while it shows)
static DWORD lit_since;        // when lit_item changed: its highlight fades in over HOVER_MS
static BOOL glow_full;         // the last drawing had the highlight fully in
static BOOL focus_visible;     // a key moved the focus since the mouse last did: draw the focus ring
static BOOL leave_tracked;     // WM_MOUSELEAVE is requested
static POINT bubble_mouse = {-1, -1};   // the mouse over the bubble (client px): the hover follows a scroll
static int tail_y = 45;        // the tail's height in the window (96-dpi), from draw_bubble
static double bubble_scale = 1.0;       // as last presented
static Canvas speech_frame;    // the bubble scaled about the tail's tip while it opens or closes
static int weather_mood;       // 날씨 기분: TM_WEATHER_* (secretary_set_weather)
static WCHAR weather_text[96]; // "서울 · 맑음 12°" for the bubble's header; empty = none
static DWORD pulse_drawn;      // the recording dot's last redraw
static GpFontFamily *bubble_family;
static GpFont *font_title, *font_row, *font_letter, *font_button, *font_strong, *font_small, *font_cap, *font_icon, *font_foot, *font_btn;
static GpFontFamily *icon_family;   // Segoe Fluent Icons / Segoe MDL2 Assets: the pin and search glyphs (system icon fonts)
static int bubble_font_ts = -1;     // the text size the fonts were made for
static GpStringFormat *format_left, *format_center, *format_wrap;   // format_wrap: up to the box's height, trimmed at the end
static UINT bubble_font_dpi;

static REAL pxf(double n) { return (REAL)(n * (double)dpi / 96.0); }

static void bubble_free_fonts(void)
{
    GpFont **fonts[] = {&font_title, &font_row, &font_letter, &font_button, &font_strong, &font_small, &font_cap, &font_icon, &font_foot, &font_btn};
    size_t i;
    for (i = 0; i < sizeof(fonts) / sizeof(fonts[0]); ++i)
        if (*fonts[i]) { GdipDeleteFont(*fonts[i]); *fonts[i] = NULL; }
    if (format_left) GdipDeleteStringFormat(format_left);
    if (format_center) GdipDeleteStringFormat(format_center);
    if (format_wrap) GdipDeleteStringFormat(format_wrap);
    if (bubble_family) GdipDeleteFontFamily(bubble_family);
    if (icon_family) GdipDeleteFontFamily(icon_family);
    format_left = format_center = format_wrap = NULL;
    bubble_family = icon_family = NULL;
    bubble_font_dpi = 0;
    bubble_font_ts = -1;
}

// The bubble's text size is 100, 115 or 130 % (g_cfg.secretary_tsize, synced); the geometry stays, long labels trim.
static BOOL bubble_font(double size, int style, GpFont **font)
{
    return GdipCreateFont(bubble_family, pxf(size * (1.0 + 0.15 * clamp(g_cfg.secretary_tsize, 0, 2))), style, UnitPixel,
                          font) == Ok;
}

// The fonts at this dpi, made once (the bubble redraws while a highlight fades in).
static BOOL bubble_fonts(void)
{
    if (bubble_font_dpi == dpi && bubble_font_ts == g_cfg.secretary_tsize && font_cap) return TRUE;
    bubble_free_fonts();
    if (GdipCreateFontFamilyFromName(L"Malgun Gothic", NULL, &bubble_family) != Ok &&
        GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &bubble_family) != Ok)
        return FALSE;
    if (!bubble_font(AT_FS_TITLE_S, FontStyleBold, &font_title) || !bubble_font(AT_FS_BODY, FontStyleRegular, &font_row) ||
        !bubble_font(AT_FS_SM, FontStyleBold, &font_letter) || !bubble_font(AT_FS_SM, FontStyleRegular, &font_button) ||
        !bubble_font(AT_FS_SM, FontStyleBold, &font_strong) || !bubble_font(AT_FS_CAP, FontStyleRegular, &font_small) ||
        !bubble_font(AT_FS_CAP, FontStyleBold, &font_cap) || !bubble_font(AT_FS_BTN, FontStyleRegular, &font_btn) ||
        GdipCreateFont(bubble_family, pxf(12), FontStyleRegular, UnitPixel, &font_foot) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &format_left) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &format_center) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsLineLimit, 0, &format_wrap) != Ok) {
        bubble_free_fonts();
        return FALSE;
    }
    GdipSetStringFormatTrimming(format_left, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatTrimming(format_center, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatTrimming(format_wrap, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatLineAlign(format_left, StringAlignmentCenter);
    GdipSetStringFormatLineAlign(format_center, StringAlignmentCenter);
    GdipSetStringFormatAlign(format_center, StringAlignmentCenter);
    if (GdipCreateFontFamilyFromName(L"Segoe Fluent Icons", NULL, &icon_family) != Ok &&
        GdipCreateFontFamilyFromName(L"Segoe MDL2 Assets", NULL, &icon_family) != Ok)
        icon_family = NULL;
    if (icon_family && GdipCreateFont(icon_family, pxf(13), FontStyleRegular, UnitPixel, &font_icon) != Ok)
        font_icon = NULL;
    bubble_font_dpi = dpi;
    bubble_font_ts = g_cfg.secretary_tsize;
    return TRUE;
}

static ARGB fade(ARGB colour, double k)
{
    return ((ARGB)((double)(colour >> 24) * k + 0.5) << 24) | (colour & 0xffffff);
}

static void round_path(GpPath *path, REAL l, REAL t, REAL r, REAL b, REAL radius)
{
    REAL d = radius * 2;
    GdipAddPathArc(path, l, t, d, d, 180, 90);
    GdipAddPathArc(path, r - d, t, d, d, 270, 90);
    GdipAddPathArc(path, r - d, b - d, d, d, 0, 90);
    GdipAddPathArc(path, l, b - d, d, d, 90, 90);
    GdipClosePathFigure(path);
}

// A rounded box in 96-dpi pixels.
static void fill96(GpGraphics *g, GpSolidFill *brush, double l, double t, double r, double b, double radius, ARGB colour)
{
    GpPath *path;
    if (!(colour >> 24) || GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    round_path(path, pxf(l), pxf(t), pxf(r), pxf(b), pxf(radius));
    GdipSetSolidFillColor(brush, colour);
    GdipFillPath(g, (GpBrush *)brush, path);
    GdipDeletePath(path);
}

// A rounded outline in 96-dpi pixels, the pen inside the box.
static void stroke96(GpGraphics *g, double l, double t, double r, double b, double radius, double width, ARGB colour)
{
    GpPath *path;
    GpPen *pen;
    REAL half = pxf(width) / 2;
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    round_path(path, pxf(l) + half, pxf(t) + half, pxf(r) - half, pxf(b) - half, pxf(radius) - half);
    if (GdipCreatePen1(colour, pxf(width), UnitPixel, &pen) == Ok) {
        GdipDrawPath(g, pen, path);
        GdipDeletePen(pen);
    }
    GdipDeletePath(path);
}

static void text96(GpGraphics *g, GpSolidFill *brush, GpFont *font, GpStringFormat *format, const WCHAR *text,
                   double x, double y, double width, double height, ARGB colour)
{
    RectF rect = {pxf(x), pxf(y), pxf(width), pxf(height)};
    GdipSetSolidFillColor(brush, colour);
    GdipDrawString(g, text, -1, font, &rect, format, (GpBrush *)brush);
}

// text96 for a label in a fixed box: a longer text (English, Japanese, a large text size) is drawn smaller, down to
// 66 %, before it is trimmed with an ellipsis.
static void text96_fit(GpGraphics *g, GpSolidFill *brush, GpFont *font, GpStringFormat *format, const WCHAR *text,
                       double x, double y, double width, double height, ARGB colour);

// A text's width in 96-dpi pixels.
static double text_width96(GpGraphics *g, GpFont *font, const WCHAR *text)
{
    RectF layout = {0, 0, 4000, 400}, box = {0, 0, 0, 0};
    GdipMeasureString(g, text, -1, font, &layout, format_left, &box, NULL, NULL);
    return box.Width * 96.0 / (double)dpi;
}

static void text96_fit(GpGraphics *g, GpSolidFill *brush, GpFont *font, GpStringFormat *format, const WCHAR *text,
                       double x, double y, double width, double height, ARGB colour)
{
    double tw = text_width96(g, font, text);
    if (width > 8 && tw > width - 2 && bubble_family) {
        double f = (width - 2) / tw;
        REAL size = 0;
        INT style = 0;
        GpFont *shrunk = NULL;
        if (f < 0.66) f = 0.66;
        if (GdipGetFontSize(font, &size) == Ok && GdipGetFontStyle(font, &style) == Ok &&
            GdipCreateFont(bubble_family, size * (REAL)f, style, UnitPixel, &shrunk) == Ok) {
            text96(g, brush, shrunk, format, text, x, y, width, height, colour);
            GdipDeleteFont(shrunk);
            return;
        }
    }
    text96(g, brush, font, format, text, x, y, width, height, colour);
}

// The web editor's avatar colour for a shortcut (web.html: hue from the label, hsl(hue 42% 44%)).
static ARGB avatar_colour(const WCHAR *label)
{
    unsigned hue = 0;
    double s = 0.42, l = 0.44, c = (1 - fabs(2 * l - 1)) * s, h, x, m, r = 0, g = 0, b = 0;
    for (; *label; ++label) hue = (hue * 31 + *label) % 360;
    h = hue / 60.0;
    x = c * (1 - fabs(fmod(h, 2) - 1));
    if (h < 1) { r = c; g = x; } else if (h < 2) { r = x; g = c; } else if (h < 3) { g = c; b = x; }
    else if (h < 4) { g = x; b = c; } else if (h < 5) { r = x; b = c; } else { r = c; b = x; }
    m = l - c / 2;
    return 0xff000000 | (ARGB)((r + m) * 255 + 0.5) << 16 | (ARGB)((g + m) * 255 + 0.5) << 8 | (ARGB)((b + m) * 255 + 0.5);
}

// list_slots: the rows the list has room for, fixed while the bubble is open (so typing a filter, deleting a row or
// pinning one never resizes the window); the filter shows fewer rows in the same room.
static int list_slots;
static BOOL list_shown = TRUE;   // the 바로가기 module is on ([modules] shortcuts): off, the bubble has no list and typing filters nothing
static int visible_rows(void) { return row_count < list_slots ? row_count : list_slots; }
static int list_height(void) { return visible_rows() ? ROW_PITCH * visible_rows() - (ROW_PITCH - ROW_H) : 0; }
static int list_area(void) { if (!list_shown) return -9;   // the divider takes the list's place
    return list_slots ? ROW_PITCH * list_slots - (ROW_PITCH - ROW_H) : EMPTY_H; }
static int list_max(void) { return (row_count - visible_rows()) * ROW_PITCH; }
static int list_clamp(int off) { int m = list_max(); return off < 0 ? 0 : off > m ? m : off; }
static int divider_y(void) { return LIST_Y + list_area() + 9; }
// The quick settings under the list: two switch chips (자유 이동, 놀이) and her size as a 5-step segmented control.
#define QUICK_ROW_H AT_BUBBLE_QUICK_ROW_H
#define QUICK_LABEL_W 40
#define QUICK_H (2 * QUICK_ROW_H + 4)
enum { Q_ROAM, Q_PLAY, Q_SIZE1, Q_SIZE2, Q_SIZE3, Q_SIZE4, Q_SIZE5, QUICK_N };
// 말풍선 구성 can hide the quick settings (bubble_layout, set when the bubble opens): then they take no room, no item
// number, no click, no hint and no stop of the keys.
static BOOL quick_shown = TRUE;
static int quick_n(void) { return quick_shown ? QUICK_N : 0; }
static int quick_y(void) { return divider_y() + 10; }
static int actions_y(void) { return quick_shown ? quick_y() + QUICK_H + 9 : quick_y(); }
static int footer_y(void) { return actions_y() + (action_count + 1) / 2 * BTN_PITCH - (BTN_PITCH - BTN_H) + 11; }
static int card_bottom(void) { return footer_y() + 18 + 11; }
static int bubble_height(void) { return card_bottom() + SHADOW_PAD; }

// Item numbers, in the order of the picture: the rows, the quick settings, the action buttons, then the three buttons
// of a row's inline menu (편집, 고정, 삭제), then 실행 취소.
static int quick_base(void) { return row_count; }
static int act_base(void) { return row_count + quick_n(); }
static int rm_base(void) { return act_base() + action_count; }
static int undo_item(void) { return rm_base() + 3; }
static int row_menu = -1;          // the row whose inline menu is open (right-click or a 500 ms hold), -1 none
static WCHAR key_note[120];         // what the last letter did, in the footer for a few seconds (key_commit): set, cleared or moved from another button
static DWORD key_note_until;
static int key_item = -1;          // the button (index in actions) waiting for the letter to give it (right-click or the menu key on it), -1 none
static int undo_slot = -1;         // the shortcut the last 삭제 removed, kept for 실행 취소
static SecretaryShortcut undo_entry;
static BOOL undo_pin;
static int undo_uses;
static DWORD undo_until;
static int base_count;             // the shortcuts there are (the filter hides some rows)

static RECT quick_rect(int q)
{
    int half = (ITEM_W - 6) / 2, y = quick_y();
    if (q < 2) {
        int x = ITEM_X + q * (ITEM_W - half);
        return (RECT){x, y, x + half, y + QUICK_ROW_H};
    } else {
        int cell = (ITEM_W - QUICK_LABEL_W) / 5, k = q - Q_SIZE1, x = ITEM_X + QUICK_LABEL_W + k * cell;
        return (RECT){x, y + QUICK_ROW_H + 4, k == 4 ? ITEM_X + ITEM_W : x + cell, y + 2 * QUICK_ROW_H + 4};
    }
}

static RECT undo_rect(void) { return (RECT){ITEM_X + ITEM_W - 78, footer_y() - 4, ITEM_X + ITEM_W, footer_y() + 22}; }

// The i-th row's box in the bubble, 96-dpi px (the list scrolls under its window).
static RECT row_rect(int i)
{
    int y = LIST_Y + ROW_PITCH * i - list_off;
    return (RECT){ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H};
}

// The k-th button of the open row's inline menu.
static RECT rm_rect(int i, int k)
{
    RECT row = row_rect(i);
    int w = (ITEM_W - 8 - 8) / 3, x = ITEM_X + 4 + k * (w + 4);
    return (RECT){x, row.top + 4, x + w, row.bottom - 4};
}

// ---- soft sounds (a synced setting, default off): three tiny generated tones played from memory, never a file
#define TONE_RATE 22050
enum { TONE_OPEN, TONE_CLOSE, TONE_TAP };
static BYTE *tones[3];

static void put32(BYTE *p, DWORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24); }
static void put16(BYTE *p, unsigned v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }

// A WAV of `ms` milliseconds: a sine gliding from f0 to f1 Hz under a smooth swell, `gain` of full scale.
static BYTE *make_tone(double f0, double f1, int ms, double gain)
{
    int n = TONE_RATE * ms / 1000, i;
    DWORD data = (DWORD)n * 2;
    BYTE *wav = (BYTE *)malloc(44 + data);
    double phase = 0;
    if (!wav) return NULL;
    memcpy(wav, "RIFF", 4);
    put32(wav + 4, 36 + data);
    memcpy(wav + 8, "WAVEfmt ", 8);
    put32(wav + 16, 16);
    put16(wav + 20, 1);
    put16(wav + 22, 1);
    put32(wav + 24, TONE_RATE);
    put32(wav + 28, TONE_RATE * 2);
    put16(wav + 32, 2);
    put16(wav + 34, 16);
    memcpy(wav + 36, "data", 4);
    put32(wav + 40, data);
    for (i = 0; i < n; ++i) {
        double t = (double)i / n, env = sin(3.14159265358979 * t);
        int v;
        phase += 2 * 3.14159265358979 * (f0 + (f1 - f0) * t) / TONE_RATE;
        v = (int)(sin(phase) * env * env * gain * 32767.0);
        put16(wav + 44 + 2 * i, (unsigned)(v & 0xffff));
    }
    return wav;
}

static void bubble_sound(int kind)
{
    if (!g_cfg.secretary_sound || kind < 0 || kind > TONE_TAP || alarm_ringing()) return;   // a tone would end the alarm's sound
    if (!tones[0]) {
        tones[TONE_OPEN] = make_tone(520, 780, 90, 0.17);
        tones[TONE_CLOSE] = make_tone(720, 470, 70, 0.14);
        tones[TONE_TAP] = make_tone(900, 900, 38, 0.12);
    }
    if (tones[kind]) PlaySoundW((LPCWSTR)tones[kind], NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// ---- icons in the rows: Claude's own icon from the shell, a web shortcut's favicon the way the web editor gets it
// (.sc-fav in web.html: Google's favicon service for the host), saved as %APPDATA%\Aimon\icons\<host>.png and fetched off
// the UI thread; until it is there (or when there is none) the row keeps its letter avatar.
#define ICON_MAX 400
typedef struct {
    WCHAR key[96];
    WCHAR path[MAX_PATH];   // a program's file (or shell:AppsFolder id): its icon comes from the shell, on a thread
    GpBitmap *bmp;
    volatile LONG state;   // 0 new, 1 being fetched, 2 ready, 3 none, 4 saved by the thread (the UI thread loads it)
} IconEntry;
static IconEntry icons[ICON_MAX];
static int icon_count;

static BOOL row_extra(int s) { return s >= SECRETARY_SLOTS; }

static const WCHAR *row_label(int s)
{
    const ZLink *z = row_extra(s) ? zlinks_at(s - SECRETARY_SLOTS) : NULL;
    return row_extra(s) ? (z ? z->label : L"") : g_cfg.secretary_shortcuts[s].label;
}

static const WCHAR *row_target(int s)
{
    const ZLink *z = row_extra(s) ? zlinks_at(s - SECRETARY_SLOTS) : NULL;
    return row_extra(s) ? (z && z->target ? z->target : L"") : g_cfg.secretary_shortcuts[s].target;
}

static int slot_link[SECRETARY_SLOTS];   // (declared with the rows' keys below) the account's link a slot stands for, -1 none

// A row's pin: a link's own (an extra row, and a numbered slot with a link: the list and the folder's group come from the
// same link, so the pin and the group never disagree), else the slot's meta.
static BOOL row_pinned(int s)
{
    const ZLink *z = row_extra(s) ? zlinks_at(s - SECRETARY_SLOTS) : slot_link[s] >= 0 ? zlinks_at(slot_link[s]) : NULL;
    return z ? z->pin != 0 : !row_extra(s) && slotmeta_pinned(s);
}

// A program of this PC: a drive path or an installed app's shell id (what the account's `pc` shortcuts hold).
static BOOL program_path(const WCHAR *t)
{
    return _wcsnicmp(t, L"shell:AppsFolder\\", 17) == 0 ||
           (((t[0] >= L'A' && t[0] <= L'Z') || (t[0] >= L'a' && t[0] <= L'z')) && t[1] == L':' && t[2] == L'\\');
}

static BOOL icon_key(const WCHAR *target, WCHAR *key, int cch, BOOL *program)
{
    const WCHAR *p, *end;
    int n, i;
    *program = FALSE;
    if (_wcsicmp(target, L"claude") == 0) {
        lstrcpynW(key, L"claude", cch);
        *program = TRUE;
        return TRUE;
    }
    if (program_path(target)) {   // one entry per program: FNV-1a of its lower-cased text
        DWORD h = 2166136261u;
        for (p = target; *p; ++p) h = (h ^ (DWORD)towlower(*p)) * 16777619u;
        _snwprintf(key, (size_t)cch, L"p-%08lx", (unsigned long)h);
        key[cch - 1] = 0;
        *program = TRUE;
        return TRUE;
    }
    p = wcsstr(target, L"://");
    if (!p) return FALSE;
    p += 3;
    end = p + wcscspn(p, L"/?#:@");
    n = (int)(end - p);
    if (n <= 0 || n >= cch) return FALSE;
    lstrcpynW(key, p, n + 1);
    CharLowerBuffW(key, (DWORD)n);
    for (i = 0; i < n; ++i)
        if (!((key[i] >= L'a' && key[i] <= L'z') || (key[i] >= L'0' && key[i] <= L'9') || key[i] == L'.' || key[i] == L'-'))
            return FALSE;
    return TRUE;
}

static BOOL icon_path(const WCHAR *key, WCHAR *path)
{
    WCHAR dir[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, dir))) return FALSE;
    _snwprintf(path, MAX_PATH, L"%ls\\Aimon", dir);
    path[MAX_PATH - 1] = 0;
    CreateDirectoryW(path, NULL);
    _snwprintf(path, MAX_PATH, L"%ls\\Aimon\\icons", dir);
    path[MAX_PATH - 1] = 0;
    CreateDirectoryW(path, NULL);
    _snwprintf(path, MAX_PATH, L"%ls\\Aimon\\icons\\%ls.png", dir, key);
    path[MAX_PATH - 1] = 0;
    return TRUE;
}

// A premultiplied copy that owns its pixels (the file is not kept open).
static GpBitmap *icon_copy(GpBitmap *src)
{
    GpBitmap *copy = NULL;
    UINT w = 0, h = 0;
    GdipGetImageWidth((GpImage *)src, &w);
    GdipGetImageHeight((GpImage *)src, &h);
    if (w < 2 || h < 2 || GdipCloneBitmapAreaI(0, 0, (INT)w, (INT)h, PixelFormat32bppPARGB, src, &copy) != Ok) copy = NULL;
    return copy;
}

static GpBitmap *icon_load(const WCHAR *path)
{
    GpBitmap *src = NULL, *copy;
    if (GdipCreateBitmapFromFile(path, &src) != Ok) return NULL;
    copy = icon_copy(src);
    GdipDisposeImage((GpImage *)src);
    return copy;
}

// Claude's icon: its start-menu entry's icon through the shell (SHGetFileInfo on the AppsFolder item).
static GpBitmap *program_icon(void)
{
    typedef HRESULT (WINAPI *ParseFn)(PCWSTR, void *, LPITEMIDLIST *, SFGAOF, SFGAOF *);
    ParseFn parse;
    FARPROC fn = GetProcAddress(GetModuleHandleW(L"shell32.dll"), "SHParseDisplayName");
    LPITEMIDLIST pidl = NULL;
    SHFILEINFOW info;
    GpBitmap *src = NULL, *copy = NULL;
    CopyMemory(&parse, &fn, sizeof(parse));
    if (!parse || FAILED(parse(L"shell:AppsFolder\\Claude_pzs8sxrjxfjjc!Claude", NULL, &pidl, 0, NULL)) || !pidl) return NULL;
    ZeroMemory(&info, sizeof(info));
    if (SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON) && info.hIcon) {
        if (GdipCreateBitmapFromHICON(info.hIcon, &src) == Ok) {
            copy = icon_copy(src);
            GdipDisposeImage((GpImage *)src);
        }
        DestroyIcon(info.hIcon);
    }
    CoTaskMemFree(pidl);
    return copy;
}

// A program's icon through the shell, off the UI thread (the file may be on a drive that is not there: the shell waits).
static DWORD WINAPI program_icon_thread(LPVOID param)
{
    IconEntry *e = (IconEntry *)param;
    SHFILEINFOW info;
    GpBitmap *src = NULL, *copy = NULL;
    LPITEMIDLIST pidl = NULL;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ZeroMemory(&info, sizeof(info));
    if (_wcsnicmp(e->path, L"shell:", 6) == 0) {
        typedef HRESULT (WINAPI *ParseFn)(PCWSTR, void *, LPITEMIDLIST *, SFGAOF, SFGAOF *);
        ParseFn parse;
        FARPROC fn = GetProcAddress(GetModuleHandleW(L"shell32.dll"), "SHParseDisplayName");
        CopyMemory(&parse, &fn, sizeof(parse));
        if (parse && SUCCEEDED(parse(e->path, NULL, &pidl, 0, NULL)) && pidl) {
            SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON);
            CoTaskMemFree(pidl);
        }
    } else {
        SHGetFileInfoW(e->path, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON);
    }
    if (info.hIcon) {
        if (GdipCreateBitmapFromHICON(info.hIcon, &src) == Ok) {
            copy = icon_copy(src);
            GdipDisposeImage((GpImage *)src);
        }
        DestroyIcon(info.hIcon);
    }
    e->bmp = copy;
    CoUninitialize();
    InterlockedExchange(&e->state, copy ? 2 : 3);
    if (bubble) PostMessageW(bubble, WM_SECRETARY_ICON, 0, 0);
    return 0;
}

static DWORD WINAPI icon_thread(LPVOID param)
{
    IconEntry *e = (IconEntry *)param;
    WCHAR url[160], path[MAX_PATH];
    HINTERNET net, file;
    BYTE *data = (BYTE *)malloc(131072);
    DWORD got = 0, n = 0, wait = 6000;
    LONG result = 3;
    if (data && icon_path(e->key, path)) {
        _snwprintf(url, 160, L"https://www.google.com/s2/favicons?domain=%ls&sz=64", e->key);
        url[159] = 0;
        net = InternetOpenW(L"Aimon", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
        if (net) {
            InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &wait, sizeof(wait));
            InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &wait, sizeof(wait));
            file = InternetOpenUrlW(net, url, NULL, 0,
                                    INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0);
            if (file) {
                while (got < 131072 && InternetReadFile(file, data + got, 131072 - got, &n) && n) got += n;
                InternetCloseHandle(file);
            }
            InternetCloseHandle(net);
        }
        if (got > 100 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
            HANDLE out = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (out != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                if (WriteFile(out, data, got, &written, NULL) && written == got) result = 4;
                CloseHandle(out);
            }
        }
    }
    free(data);
    InterlockedExchange(&e->state, result);
    if (bubble) PostMessageW(bubble, WM_SECRETARY_ICON, 0, 0);
    return 0;
}

// The picture for a shortcut's row, or NULL (the letter avatar stays): loaded from memory, from the disk cache, or
// the fetch is started and the bubble redraws when it lands.
static GpBitmap *icon_for(int slot)
{
    WCHAR key[96], path[MAX_PATH];
    BOOL program;
    IconEntry *e = NULL;
    int i;
    const WCHAR *target = row_target(slot);
    if (!icon_key(target, key, 96, &program)) return NULL;
    for (i = 0; i < icon_count; ++i)
        if (wcscmp(icons[i].key, key) == 0) { e = &icons[i]; break; }
    if (!e) {
        if (icon_count >= ICON_MAX) return NULL;
        e = &icons[icon_count++];
        lstrcpynW(e->key, key, 96);
        e->state = 0;
    }
    if (e->state == 2) return e->bmp;
    if (e->state == 4 && icon_path(key, path)) {
        e->bmp = icon_load(path);
        e->state = e->bmp ? 2 : 3;
        return e->bmp;
    }
    if (e->state == 0) {
        if (program && program_path(target)) {   // a program of this PC: the shell's icon, read on a thread
            HANDLE th;
            lstrcpynW(e->path, target, MAX_PATH);
            e->state = 1;
            th = CreateThread(NULL, 0, program_icon_thread, e, 0, NULL);
            if (th) CloseHandle(th);
            else e->state = 3;
            return NULL;
        }
        if (program) {
            e->bmp = program_icon();
            e->state = e->bmp ? 2 : 3;
            return e->bmp;
        }
        if (!icon_path(key, path)) { e->state = 3; return NULL; }
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
            e->bmp = icon_load(path);
            e->state = e->bmp ? 2 : 3;
            return e->bmp;
        }
        e->state = 1;
        {
            HANDLE th = CreateThread(NULL, 0, icon_thread, e, 0, NULL);
            if (th) CloseHandle(th);
            else e->state = 3;
        }
    }
    return NULL;
}

// The i-th listed button, two to a row; an odd last one spans the row, so both columns end together
// (Kim 2026-12-03: "equalize width of menus of bubble chat (currently left side is longer)").
static RECT action_rect(int i)
{
    int half = (ITEM_W - 6) / 2;
    int x = ITEM_X + (i % 2) * (ITEM_W - half);
    int y = actions_y() + (i / 2) * BTN_PITCH;
    if (i == action_count - 1 && i % 2 == 0) return (RECT){ITEM_X, y, ITEM_X + ITEM_W, y + BTN_H};
    return (RECT){x, y, x + half, y + BTN_H};
}

static const WCHAR *action_label(int kind)
{
    switch (kind) {
    case BUBBLE_ADD_PAGE: return TX(T_B_ADD_PAGE);
    case BUBBLE_EDIT: return TX(T_B_EDIT);
    case BUBBLE_ROAM: return g_cfg.secretary_roam ? TX(T_B_ROAM_OFF) : TX(T_B_ROAM_ON);
    case BUBBLE_RECORD: return recorder_running() ? TX(T_B_REC_STOP) : TX(T_B_REC);
    case BUBBLE_WEB: return TX(T_B_WEB);
    case BUBBLE_QUIT: return TX(T_B_QUIT);
    case BUBBLE_FEED: return TX(T_B_FEED);
    case BUBBLE_FILE: return TX(T_B_FILE);
    case BUBBLE_FIND: return handoff_find_active() ? TX(T_HO_FIND_STOP) : TX(T_MOD_FIND);
    case BUBBLE_NOTE: return TX(T_B_NOTE);
    case BUBBLE_ALARM: return TX(T_MOD_ALARM);
    case BUBBLE_DISMISS: return TX(T_B_DISMISS);
    default: return TX(T_B_NEXT);
    }
}

// The highlighted item: the one under the mouse, else the keyboard focus while its ring shows.
static int lit(void) { return hover_item >= 0 ? hover_item : focus_visible ? focus_item : -1; }

static void relight(void)
{
    int now_lit = lit();
    if (now_lit == lit_item) return;
    lit_item = now_lit;
    lit_since = animation_now();
    glow_full = FALSE;
}

// ---- the rows: pinned first, then in slot order (the web editor's order), narrowed by what is typed
// (Kim's ideas list 2026-12-04: "type to filter"). The filter is a case-blind part of the label; what an IME is still
// composing (Korean) counts and shows too.
static WCHAR filter[40], comp[16];
static int filter_len;
static void bubble_redraw(void);

// The shared order (the comment at ROW_MAX). Not by use count: a slot used more than the one above it jumped ahead of it
// here while the web page kept it second (Kim 2026-12-05).
static int row_order(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    const RowKey *kx = &row_key[x], *ky = &row_key[y];
    int c;
    if (kx->pin != ky->pin) return ky->pin - kx->pin;
    if (kx->frank != ky->frank) return kx->frank < ky->frank ? -1 : 1;
    if (kx->ord != ky->ord) return kx->ord < ky->ord ? -1 : 1;
    c = strcmp(kx->id, ky->id);
    return c ? c : x - y;
}

// Which link each numbered slot stands for: the one with the same address and label, else the same address; one link serves one
// slot. The rest of the links (programs, web shortcuts past the slots) are the extra rows.
static void match_slots(void)
{
    int s, i, pass, n = zlinks_count();
    if (n > ZLINK_KEEP) n = ZLINK_KEEP;
    for (i = 0; i < ZLINK_KEEP; ++i) link_slotted[i] = FALSE;
    for (s = 0; s < SECRETARY_SLOTS; ++s) slot_link[s] = -1;
    for (pass = 0; pass < 2; ++pass)
        for (s = 0; s < SECRETARY_SLOTS; ++s) {
            const SecretaryShortcut *e = &g_cfg.secretary_shortcuts[s];
            if (!e->target[0] || slot_link[s] >= 0) continue;
            for (i = 0; i < n; ++i) {
                const ZLink *z = zlinks_at(i);
                if (link_slotted[i] || !z || z->pc || !z->target || wcscmp(z->target, e->target) != 0) continue;
                if (pass == 0 && wcsncmp(z->label, e->label, 79) != 0) continue;
                slot_link[s] = i;
                link_slotted[i] = TRUE;
                break;
            }
        }
}

static BOOL row_listed(int s)
{
    return list_shown && row_target(s)[0] && !(row_extra(s) && s - SECRETARY_SLOTS < ZLINK_KEEP && link_slotted[s - SECRETARY_SLOTS]);
}

// The whole list in order (all_rows, row_num, row_key): every row that shows, before any filter.
static void order_all(void)
{
    int i;
    match_slots();
    ZeroMemory(row_num, sizeof(row_num));
    all_count = 0;
    for (i = 0; i < SECRETARY_SLOTS + zlinks_count() && i < ROW_MAX; ++i) {
        RowKey *k = &row_key[i];
        if (!row_listed(i)) continue;
        ZeroMemory(k, sizeof(*k));
        if (row_extra(i)) {
            const ZLink *z = zlinks_at(i - SECRETARY_SLOTS);
            k->pin = z->pin ? 1 : 0;
            k->frank = z->frank;
            k->ord = z->ord;
            snprintf(k->id, sizeof(k->id), "%s", z->id);
        } else {
            const ZLink *z = slot_link[i] >= 0 ? zlinks_at(slot_link[i]) : NULL;
            k->pin = row_pinned(i) ? 1 : 0;
            if (z) {
                k->frank = z->frank;
                k->ord = z->ord;
                snprintf(k->id, sizeof(k->id), "%s", z->id);
            } else {
                k->ord = i + 1;
            }
        }
        all_rows[all_count++] = i;
    }
    qsort(all_rows, (size_t)all_count, sizeof(all_rows[0]), row_order);
    for (i = 0; i < all_count; ++i) row_num[all_rows[i]] = i + 1;
}

// The number a slot's row has in the list (what a balloon names it by); the slot's own number when the list is off or it is not in it.
static int slot_number(int slot)
{
    BOOL was = list_shown;
    int n;
    list_shown = TRUE;
    order_all();
    n = slot >= 0 && slot < SECRETARY_SLOTS ? row_num[slot] : 0;
    list_shown = was;
    order_all();   // the keys 1-9 and the keycaps go on with the list as it shows
    return n ? n : slot + 1;
}

static BOOL label_matches(const WCHAR *label, const WCHAR *query)
{
    WCHAR a[96], b[64];
    if (!query[0]) return TRUE;
    lstrcpynW(a, label, 96);
    lstrcpynW(b, query, 64);
    CharLowerBuffW(a, (DWORD)wcslen(a));
    CharLowerBuffW(b, (DWORD)wcslen(b));
    return wcsstr(a, b) != NULL;
}

static void build_rows(void)
{
    WCHAR query[64];
    int i;
    _snwprintf(query, 64, L"%ls%ls", filter, comp);
    query[63] = 0;
    order_all();
    row_count = 0;
    for (i = 0; i < all_count; ++i)
        if (label_matches(row_label(all_rows[i]), query)) rows[row_count++] = all_rows[i];
}

static void filter_changed(void)
{
    build_rows();
    list_off = list_goal = 0;
    row_menu = -1;
    focus_item = 0;            // Enter opens the first match
    focus_visible = TRUE;
    hover_item = press_item = -1;
    press_in = FALSE;
    relight();
    bubble_redraw();
}

static void filter_add(const WCHAR *text)
{
    int n = (int)wcslen(text), room = (int)(sizeof(filter) / sizeof(filter[0])) - 1 - filter_len;
    if (!list_shown) return;
    if (n > room) n = room;
    if (n <= 0) return;
    CopyMemory(filter + filter_len, text, (size_t)n * sizeof(WCHAR));
    filter_len += n;
    filter[filter_len] = 0;
    filter_changed();
}

static void filter_back(void)
{
    if (!filter_len) return;
    --filter_len;
    if (filter_len > 0 && filter[filter_len] >= 0xdc00 && filter[filter_len] < 0xe000) --filter_len;
    filter[filter_len] = 0;
    filter_changed();
}

static void filter_clear(void)
{
    filter[0] = comp[0] = 0;
    filter_len = 0;
    filter_changed();
}

// The card's outline with the tail on her side in one figure, so the fill and the border include the tail; tail_y < 0 = no tail.
static GpPath *card_outline(int bottom)
{
    GpPath *path;
    REAL l = pxf(CARD_X) + 0.5f, t = pxf(CARD_Y) + 0.5f, r = pxf(CARD_X + CARD_W) - 0.5f, b = pxf(bottom) - 0.5f;
    REAL d = pxf(CARD_R * 2), y = pxf(tail_y), h = pxf(TAIL_HALF), n = pxf(TAIL_LEN);
    if (GdipCreatePath(FillModeWinding, &path) != Ok) return NULL;
    GdipAddPathArc(path, l, t, d, d, 180, 90);
    GdipAddPathArc(path, r - d, t, d, d, 270, 90);
    if (bubble_left && tail_y >= 0) {   // on the right edge, the tip at her: concave sides that meet in a soft point
        GdipAddPathBezier(path, r, y - h, r + n * 0.38f, y - h * 0.58f, r + n * 0.78f, y - h * 0.2f, r + n, y);
        GdipAddPathBezier(path, r + n, y, r + n * 0.78f, y + h * 0.2f, r + n * 0.38f, y + h * 0.58f, r, y + h);
    }
    GdipAddPathArc(path, r - d, b - d, d, d, 0, 90);
    GdipAddPathArc(path, l, b - d, d, d, 90, 90);
    if (!bubble_left && tail_y >= 0) {
        GdipAddPathBezier(path, l, y + h, l - n * 0.38f, y + h * 0.58f, l - n * 0.78f, y + h * 0.2f, l - n, y);
        GdipAddPathBezier(path, l - n, y, l - n * 0.78f, y - h * 0.2f, l - n * 0.38f, y - h * 0.58f, l, y - h);
    }
    GdipClosePathFigure(path);
    return path;
}

// A highlight on a button or a chip: its tint fading in, or in High Contrast an outline (the system colours have no tints).
static void lit_overlay(GpGraphics *g, GpSolidFill *brush, double l, double t, double r, double b, double radius, ARGB tint,
                        double glow)
{
    if (bt->hc) stroke96(g, l, t, r, b, radius, 2, bt->acc);
    else fill96(g, brush, l, t, r, b, radius, fade(tint, glow));
}

// One button of the grid: its fill (base, the highlight fading in, a press), focus ring and label.
static void draw_button(GpGraphics *g, GpSolidFill *brush, int i, double glow)
{
    RECT box = action_rect(i);
    int item = act_base() + i, kind = actions[i];
    BOOL primary = kind == BUBBLE_EDIT && !base_count;   // with no shortcuts yet, 바로가기 편집 is the way on
    BOOL danger = kind == BUBBLE_QUIT;
    BOOL down = item == press_item && press_in, carried = i == bmove_item;
    double sx = carried ? bmove_x - box.left : bshift_x[i], sy = carried ? bmove_y - box.top : bshift_y[i];   // bmove_*
    double in = down ? 1.5 : 0, l = box.left + sx + in, t = box.top + sy + in, r = box.right + sx - in, b = box.bottom + sy - in;
    ARGB ink = primary ? bt->acc_ink : danger ? bt->bad : bt->ink;
    const WCHAR *label = action_label(kind);
    double label_l = l + 6, label_r = r - 6;   // where the label is centred: left of the key's cap when it has one

    if (carried) {   // lifted out of the grid, as a carried row is out of the list
        int k;
        for (k = 3; k >= 1; --k)
            fill96(g, brush, l - k * 1.5, t + 2 - k * 1.5, r + k * 1.5, b + 3 + k * 1.5, AT_R_SM + k * 1.5, bt->hc ? 0 : 0x0d000000);
    }
    fill96(g, brush, l, t, r, b, AT_R_SM, primary ? bt->acc : bt->surface2);
    if (bt->hc && !primary) stroke96(g, l, t, r, b, AT_R_SM, 1, bt->line);
    else if (carried) stroke96(g, l, t, r, b, AT_R_SM, 1, bt->line);
    if (item == lit_item) lit_overlay(g, brush, l, t, r, b, 10, primary ? bt->acc_hover : danger ? bt->bad_soft : bt->press, glow);
    if (down) fill96(g, brush, l, t, r, b, AT_R_SM, primary ? fade(bt->ink, 0.16) : danger ? bt->bad_soft : bt->acc_soft);
    if (focus_visible && item == focus_item) stroke96(g, l, t, r, b, AT_R_SM, bt->hc ? 3 : 2, primary ? bt->acc_ink : bt->acc);
    if (i == key_item) stroke96(g, l, t, r, b, AT_R_SM, bt->hc ? 3 : 2, bt->acc);   // waiting for its letter (key_begin)
    if (action_key[i] || i == key_item) {   // the letter that presses it (말풍선 구성), a keycap like the footer's, at the right edge
        BOOL waiting = i == key_item;
        WCHAR cap[2] = {waiting ? L'?' : (WCHAR)(action_key[i] - 32), 0};
        double cl = r - 8 - 18, ct = (t + b) / 2 - 9;
        if (waiting) fill96(g, brush, cl, ct, cl + 18, ct + 18, AT_R_XS, bt->acc);
        else stroke96(g, cl, ct, cl + 18, ct + 18, AT_R_XS, 1, fade(primary ? bt->acc_ink : bt->ink3, 0.6));
        text96(g, brush, font_foot, format_center, cap, cl, ct + 1, 18, 16, waiting ? bt->acc_ink : primary ? bt->acc_ink : bt->ink2);
        label_r = cl - 4;
    }
    if (kind == BUBBLE_RECORD && recorder_running()) {   // a dot that breathes while the recording runs
        double w = text_width96(g, font_button, label), cx = (label_l + label_r) / 2 - w / 2 - 3, cy = (t + b) / 2;
        double k = bubble_motion ? 0.55 + 0.45 * sin((double)animation_now() / 260.0) : 1.0;
        fill96(g, brush, cx - 4, cy - 4, cx + 4, cy + 4, 4, fade(AT_REC_DOT, k));
        text96_fit(g, brush, font_button, format_center, label, label_l + 6, t, label_r - label_l, b - t, ink);
        pulse_drawn = animation_now();
        return;
    }
    text96_fit(g, brush, font_button, format_center, label, label_l, t, label_r - label_l, b - t, ink);
}

// The quick settings: 자유 이동 and 놀이 as switch chips, her size as five steps (a dot that grows with the size).
static void draw_quick(GpGraphics *g, GpSolidFill *brush, double glow)
{
    RECT first = quick_rect(Q_SIZE1), last = quick_rect(Q_SIZE5);
    int q;
    text96_fit(g, brush, font_button, format_left, TX(T_B_SIZE), ITEM_X + 4, first.top, QUICK_LABEL_W, QUICK_ROW_H, bt->ink2);
    fill96(g, brush, first.left, first.top, last.right, first.bottom, AT_R_SM, bt->surface2);
    if (bt->hc) stroke96(g, first.left, first.top, last.right, first.bottom, AT_R_SM, 1, bt->line);
    for (q = 0; q < QUICK_N; ++q) {
        RECT box = quick_rect(q);
        int item = quick_base() + q;
        BOOL down = item == press_item && press_in;
        double in = down ? 1.0 : 0, l = box.left + in, t = box.top + in, r = box.right - in, b = box.bottom - in;
        if (q < 2) {   // a switch chip
            BOOL on = q == Q_ROAM ? g_cfg.secretary_roam != 0 : g_cfg.secretary_play != 0;
            double tl = r - 9 - AT_SWITCH_W, tc = (t + b) / 2, kx = on ? tl + AT_SWITCH_W - 2 - AT_SWITCH_THUMB : tl + 2;
            fill96(g, brush, l, t, r, b, AT_R_SM, bt->surface2);
            if (bt->hc) stroke96(g, l, t, r, b, AT_R_SM, 1, bt->line);
            if (item == lit_item) lit_overlay(g, brush, l, t, r, b, 10, bt->press, glow);
            if (down) fill96(g, brush, l, t, r, b, AT_R_SM, bt->acc_soft);
            if (focus_visible && item == focus_item) stroke96(g, l, t, r, b, AT_R_SM, bt->hc ? 3 : 2, bt->acc);
            text96_fit(g, brush, font_button, format_left, q == Q_ROAM ? TX(T_B_ROAM_ON) : TX(T_B_PLAY), l + 10, t, r - l - 54, b - t, bt->ink);
            fill96(g, brush, tl, tc - AT_SWITCH_H / 2.0, tl + AT_SWITCH_W, tc + AT_SWITCH_H / 2.0, AT_SWITCH_H / 2.0, on ? bt->acc : fade(bt->ink3, 0.55));
            if (bt->hc && !on) stroke96(g, tl, tc - AT_SWITCH_H / 2.0, tl + AT_SWITCH_W, tc + AT_SWITCH_H / 2.0, AT_SWITCH_H / 2.0, 1.5, bt->ink);
            fill96(g, brush, kx, tc - AT_SWITCH_THUMB / 2.0, kx + AT_SWITCH_THUMB, tc + AT_SWITCH_THUMB / 2.0, AT_SWITCH_THUMB / 2.0, on ? bt->acc_ink : bt->surface);
        } else {       // a step of the size control
            BOOL selected = g_cfg.secretary_size == q - Q_SIZE1 + 1;
            double d = 6 + 2 * (q - Q_SIZE1), cx = (l + r) / 2, cy = (t + b) / 2;
            if (selected) fill96(g, brush, l + 2, t + 2, r - 2, b - 2, AT_R_SM, bt->acc);
            else if (item == lit_item) lit_overlay(g, brush, l + 2, t + 2, r - 2, b - 2, 8, bt->press, glow);
            if (down) fill96(g, brush, l + 2, t + 2, r - 2, b - 2, AT_R_SM, selected ? fade(bt->ink, 0.16) : bt->acc_soft);
            if (focus_visible && item == focus_item) stroke96(g, l + 1, t + 1, r - 1, b - 1, AT_R_SM, bt->hc ? 3 : 2, bt->acc);
            fill96(g, brush, cx - d / 2, cy - d / 2, cx + d / 2, cy + d / 2, d / 2, selected ? bt->acc_ink : bt->ink2);
        }
    }
}

// Keys as small keycaps, then what they do: the footer's "Tab 이동  Enter 선택  Esc 닫기"; right after a 삭제 it holds
// the note and 실행 취소 instead.
static void draw_footer(GpGraphics *g, GpSolidFill *brush, double glow)
{
    static const WCHAR *const keys_main[3] = {L"Tab", L"Enter", L"Esc"}, *const keys_set[3] = {L"A-Z", L"Back", L"Esc"};
    const WCHAR *const *keys = key_item >= 0 ? keys_set : keys_main;   // while a button waits for its letter: the hints of that
    const WCHAR *const does[3] = {key_item >= 0 ? TX(T_B_KEY_SET) : TX(T_B_KEY_MOVE), key_item >= 0 ? TX(T_B_KEY_CLEAR) : TX(T_B_KEY_PICK),
                                  key_item >= 0 ? TX(T_B_KEY_CANCEL) : TX(T_B_KEY_CLOSE)};
    double x = ITEM_X + 4, y = footer_y();
    int k;
    if (key_note[0] && key_item < 0 && !undo_until && animation_now() < key_note_until) {   // what the letter just set did (key_commit); never over 실행 취소
        text96_fit(g, brush, font_small, format_left, key_note, x, y, ITEM_W - 8, 18, bt->ink2);
        return;
    }
    if (undo_until) {
        RECT box = undo_rect();
        int item = undo_item();
        BOOL down = item == press_item && press_in;
        text96_fit(g, brush, font_small, format_left, TX(T_B_DELETED), x, y, 120, 18, bt->ink2);
        fill96(g, brush, box.left, box.top, box.right, box.bottom, AT_R_SM, bt->acc_soft);
        if (bt->hc) stroke96(g, box.left, box.top, box.right, box.bottom, AT_R_SM, 1, bt->line);
        if (item == lit_item) lit_overlay(g, brush, box.left, box.top, box.right, box.bottom, 9, bt->acc_soft, glow);
        if (down) fill96(g, brush, box.left, box.top, box.right, box.bottom, AT_R_SM, bt->acc_soft);
        if (focus_visible && item == focus_item) stroke96(g, box.left, box.top, box.right, box.bottom, AT_R_SM, 2, bt->acc);
        text96_fit(g, brush, font_button, format_center, TX(T_B_UNDO), box.left, box.top, box.right - box.left, box.bottom - box.top,
               bt->acc);
        return;
    }
    {   // the hints in a row; a longer language (English) draws them a little smaller to stay inside the card
        GpFont *foot = font_foot, *own = NULL;
        double need = 0, room = ITEM_W - 8;
        for (k = 0; k < 3; ++k) need += text_width96(g, font_foot, keys[k]) + 6 + 4 + text_width96(g, font_foot, does[k]) + (k < 2 ? 12 : 0);
        if (need > room && bubble_family) {
            double f = room / need;
            if (f < 0.7) f = 0.7;
            if (GdipCreateFont(bubble_family, pxf(12) * (REAL)f, FontStyleRegular, UnitPixel, &own) == Ok) foot = own;
        }
        for (k = 0; k < 3; ++k) {
            double w = text_width96(g, foot, keys[k]) + 6;
            stroke96(g, x, y + 1, x + w, y + 17, 4, 1, fade(bt->ink3, 0.5));
            text96(g, brush, foot, format_center, keys[k], x, y + 1, w, 16, bt->ink2);
            x += w + 4;
            w = text_width96(g, foot, does[k]);
            text96(g, brush, foot, format_left, does[k], x, y, w + 4, 18, bt->ink3);
            x += w + 12;
        }
        if (own) GdipDeleteFont(own);
    }
}

// The pin mark of a pinned row (a glyph of the system's icon font; a small dot where that font is missing).
static void draw_pin(GpGraphics *g, GpSolidFill *brush, double right, double y, ARGB colour)
{
    if (font_icon) text96(g, brush, font_icon, format_center, L"\xE718", right - 16, y + 9, 16, 20, colour);
    else fill96(g, brush, right - 11, y + 16, right - 5, y + 22, 3, colour);
}

// Where row i is drawn (96-dpi, the bubble's): its place, moved by its offset; the carried row where the pointer holds it.
static double row_draw_y(int i)
{
    if (i == move_item) return LIST_Y + move_top - list_off;
    return row_rect(i).top + row_shift[i];
}

// A row: icon (or letter avatar), label, pin, keycap; or, while its inline menu is open, 편집 / 고정 / 삭제. The carried row
// is a card lifted over the others (the notes panel's drag look): a soft shadow under the bubble's surface.
static void draw_row(GpGraphics *g, GpSolidFill *brush, int i, double glow)
{
    int slot = rows[i], k;
    double y = row_draw_y(i);
    const WCHAR *label = row_label(slot);
    BOOL down = i == press_item && press_in, pinned = row_pinned(slot);
    double in = down ? 1.5 : 0;
    WCHAR letter[3] = {label[0] ? label[0] : L'?', 0, 0}, key[4];
    GpBitmap *icon;

    if (i == row_menu) {
        fill96(g, brush, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, bt->surface2);
        if (bt->hc) stroke96(g, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, 2, bt->line);
        for (k = 0; k < 3; ++k) {
            RECT b = rm_rect(i, k);
            int item = rm_base() + k;
            BOOL pressed = item == press_item && press_in;
            ARGB ink = k == 2 ? bt->bad : bt->ink;
            double inset = pressed ? 1.0 : 0;
            fill96(g, brush, b.left + inset, b.top + inset, b.right - inset, b.bottom - inset, AT_R_SM, bt->surface);
            if (bt->hc) stroke96(g, b.left, b.top, b.right, b.bottom, AT_R_SM, 1, bt->line);
            if (item == lit_item) lit_overlay(g, brush, b.left, b.top, b.right, b.bottom, 8, k == 2 ? bt->bad_soft : bt->press, glow);
            if (pressed) fill96(g, brush, b.left, b.top, b.right, b.bottom, AT_R_SM, k == 2 ? bt->bad_soft : bt->acc_soft);
            if (focus_visible && item == focus_item) stroke96(g, b.left, b.top, b.right, b.bottom, AT_R_SM, bt->hc ? 3 : 2, bt->acc);
            text96_fit(g, brush, font_button, format_center, k == 0 ? TX(T_B_ROW_EDIT) : k == 1 ? (pinned ? TX(T_B_UNPIN) : TX(T_B_PIN)) : TX(T_B_ROW_DELETE),
                   b.left + 2, b.top, b.right - b.left - 4, b.bottom - b.top, ink);
        }
        return;
    }
    if (letter[0] >= 0xd800 && letter[0] < 0xdc00 && label[1] >= 0xdc00 && label[1] < 0xe000) letter[1] = label[1];
    CharUpperBuffW(letter, (DWORD)wcslen(letter));
    if (i == move_item) {
        for (k = 3; k >= 1; --k)
            fill96(g, brush, ITEM_X - k * 1.5, y + 2 - k * 1.5, ITEM_X + ITEM_W + k * 1.5, y + ROW_H + 3 + k * 1.5, AT_R_SM + k * 1.5,
                   bt->hc ? 0 : 0x0d000000);
        fill96(g, brush, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, bt->surface);
        stroke96(g, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, bt->hc ? 2 : 1, bt->hc ? bt->acc : bt->line);
    }
    if (slot == selected) fill96(g, brush, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, bt->acc_soft);
    else if (i == lit_item) lit_overlay(g, brush, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, 10, bt->surface2, glow);
    if (bt->hc && slot == selected) stroke96(g, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, 2, bt->acc);
    if (down) fill96(g, brush, ITEM_X + in, y + in, ITEM_X + ITEM_W - in, y + ROW_H - in, AT_R_SM, bt->acc_soft);
    if (focus_visible && i == focus_item) stroke96(g, ITEM_X, y, ITEM_X + ITEM_W, y + ROW_H, AT_R_SM, bt->hc ? 3 : 2, bt->acc);
    icon = icon_for(slot);
    if (icon) {   // the web editor's .sc-ico.has: a soft tile with the picture inside
        fill96(g, brush, ITEM_X + 7 + in, y + 6 + in, ITEM_X + 33 - in, y + 32 - in, AT_R_SM, bt->surface2);
        if (bt->hc) stroke96(g, ITEM_X + 7 + in, y + 6 + in, ITEM_X + 33 - in, y + 32 - in, AT_R_SM, 1, bt->line);
        GdipSetInterpolationMode(g, InterpolationModeHighQualityBicubic);
        GdipDrawImageRectI(g, (GpImage *)icon, px(ITEM_X + 11 + in), px(y + 10 + in), px(18 - 2 * in), px(18 - 2 * in));
    } else {
        fill96(g, brush, ITEM_X + 7 + in, y + 6 + in, ITEM_X + 33 - in, y + 32 - in, AT_R_SM, bt->hc ? bt->acc : avatar_colour(label));
        text96(g, brush, font_letter, format_center, letter, ITEM_X + 7, y + 6, 26, 26, bt->hc ? bt->acc_ink : 0xffffffff);
    }
    k = row_num[slot];   // its place in the list: the keys 1-9 open the first nine
    text96(g, brush, font_row, format_left, label, ITEM_X + 41, y, ITEM_W - 41 - (k >= 1 && k <= 9 ? 34 : 10) - (pinned ? 16 : 0), ROW_H,
           slot == selected ? bt->acc : bt->ink);
    if (pinned) draw_pin(g, brush, ITEM_X + ITEM_W - (k >= 1 && k <= 9 ? 30 : 6), y, bt->acc);
    if (k >= 1 && k <= 9) {
        _snwprintf(key, 4, L"%d", k);
        key[3] = 0;
        stroke96(g, ITEM_X + ITEM_W - 28, y + 10, ITEM_X + ITEM_W - 10, y + 28, AT_R_XS, 1, fade(bt->ink3, 0.5));
        text96(g, brush, font_cap, format_center, key, ITEM_X + ITEM_W - 28, y + 10, 18, 18, bt->ink3);
    }
}

static void draw_bubble(void)
{
    GpGraphics *g = speech.graphics;
    GpSolidFill *brush = NULL;
    GpPath *card = NULL;
    GpPen *pen = NULL;
    DWORD now = animation_now();
    double glow = lit_item < 0 ? 0 : !bubble_motion || now - lit_since >= HOVER_MS ? 1.0 : (double)(now - lit_since) / HOVER_MS;
    int bottom = card_bottom(), right = CARD_X + CARD_W, i;

    bubble_dirty = TRUE;
    glow_full = glow >= 1.0;
    GdipGraphicsClear(g, 0);
    if (!bubble_fonts() || GdipCreateSolidFill(bt->surface, &brush) != Ok) goto done;
    tail_y = clamp(MulDiv(pet_at.y + layout_height() / 2 - bubble_at.y, 96, (int)dpi),
                   CARD_Y + CARD_R + TAIL_HALF, bottom - CARD_R - TAIL_HALF);
    // the shadow: ten rings that fade outwards, a few pixels below the card (web.html --shadow)
    for (i = 10; i >= 1; --i)
        fill96(g, brush, CARD_X - i * 0.8, CARD_Y + 3 - i * 0.4, right + i * 0.8, bottom + 2 + i * 1.0,
               CARD_R + i * 0.8, (ARGB)bt->shadow << 24);
    card = card_outline(bottom);
    if (!card) goto done;
    GdipSetSolidFillColor(brush, bt->surface);
    GdipFillPath(g, (GpBrush *)brush, card);
    if (GdipCreatePen1(card_edge, pxf(bt->hc ? 2 : 1), UnitPixel, &pen) == Ok) GdipDrawPath(g, pen, card);

    {   // the title takes the header's room the right-hand text leaves (English and Japanese titles run longer)
        double title_w = 90, right_w = 0;
        if (!(filter_len || comp[0])) {
            if (g_cfg.module_weather && g_cfg.weather_line && weather_text[0]) right_w = (text_width96(g, font_small, weather_text) > 112 ? 112 : text_width96(g, font_small, weather_text)) + 10;
            else if (base_count > 3) right_w = 96;
            if (ITEM_W - 12 - right_w > title_w) title_w = ITEM_W - 12 - right_w;
        }
        text96_fit(g, brush, font_title, format_left, list_shown ? TX(T_B_SHORTCUTS) : L"Aimon", ITEM_X + 6, CARD_Y + 9, title_w, 30, bt->ink);
    }
    if (filter_len || comp[0]) {   // what is typed: a search chip in the header (letters filter, Backspace edits, Esc clears)
        WCHAR shown[64];
        double w, x0 = ITEM_X + 100, textx = x0 + 24, room = ITEM_X + ITEM_W - textx - 8;
        _snwprintf(shown, 64, L"%ls%ls", filter, comp);
        shown[63] = 0;
        fill96(g, brush, x0, CARD_Y + 11, ITEM_X + ITEM_W, CARD_Y + 37, AT_R_SM, bt->surface2);
        if (bt->hc) stroke96(g, x0, CARD_Y + 11, ITEM_X + ITEM_W, CARD_Y + 37, AT_R_SM, 1, bt->line);
        if (font_icon) text96(g, brush, font_icon, format_center, L"\xE721", x0 + 4, CARD_Y + 11, 20, 26, bt->ink3);
        text96(g, brush, font_row, format_left, shown, textx, CARD_Y + 11, room, 26, bt->ink);
        w = text_width96(g, font_row, shown);
        if (w < room - 2) fill96(g, brush, textx + w + 1, CARD_Y + 15, textx + w + 2.5, CARD_Y + 33, 0.7, bt->acc);
    } else if (g_cfg.module_weather && g_cfg.weather_line && weather_text[0]) {   // 날씨 기분: the weather at the header's right (the typed filter takes the room)
        double w = text_width96(g, font_small, weather_text);
        if (w > 112) w = 112;
        text96(g, brush, font_small, format_left, weather_text, ITEM_X + ITEM_W - 6 - w - 2, CARD_Y + 9, w + 4, 30, bt->ink3);
    } else if (base_count > 3 && !(g_cfg.module_weather && g_cfg.weather_line && weather_text[0])) {   // the hint that typing searches
        text96_fit(g, brush, font_small, format_left, TX(T_B_FILTER), ITEM_X + ITEM_W - 96, CARD_Y + 9, 96, 30, bt->ink3);
    }
    if (row_count) {
        int view = list_height();
        // only the rows inside the list's window are drawn, clipped to it (a half-shown row at its edge)
        GdipSetClipRectI(g, px(ITEM_X), px(LIST_Y), px(ITEM_W), px(view), CombineModeReplace);
        for (i = 0; i < row_count; ++i) {
            double top = row_draw_y(i);
            if (i == move_item || top + ROW_H <= LIST_Y || top >= LIST_Y + view) continue;
            draw_row(g, brush, i, glow);
        }
        if (move_item >= 0 && move_item < row_count) draw_row(g, brush, move_item, glow);   // over the others
        if (list_max() > 0) {   // fades where rows go on past the edge, and a slim bar while the list scrolls
            int total = ROW_PITCH * row_count - (ROW_PITCH - ROW_H), thumb = clamp(view * view / total, 28, view);
            int at = MulDiv(list_off, view - thumb, list_max());
            GpLineGradient *edge;
            GpPointF a, b;
            if (list_off > 0) {
                a = (GpPointF){0, pxf(LIST_Y)};
                b = (GpPointF){0, pxf(LIST_Y + 18)};
                if (GdipCreateLineBrush(&a, &b, bt->surface, bt->surface & 0xffffff, WrapModeTileFlipXY, &edge) == Ok) {
                    GdipFillRectangle(g, (GpBrush *)edge, pxf(ITEM_X), pxf(LIST_Y), pxf(ITEM_W), pxf(18));
                    GdipDeleteBrush((GpBrush *)edge);
                }
            }
            if (list_off < list_max()) {
                a = (GpPointF){0, pxf(LIST_Y + view - 18)};
                b = (GpPointF){0, pxf(LIST_Y + view)};
                if (GdipCreateLineBrush(&a, &b, bt->surface & 0xffffff, bt->surface, WrapModeTileFlipXY, &edge) == Ok) {
                    GdipFillRectangle(g, (GpBrush *)edge, pxf(ITEM_X), pxf(LIST_Y + view - 18), pxf(ITEM_W), pxf(18));
                    GdipDeleteBrush((GpBrush *)edge);
                }
            }
            GdipResetClip(g);
            fill96(g, brush, right - 7, LIST_Y + at + 2, right - 4, LIST_Y + at + thumb - 2, 1.5, fade(bt->ink3, 0.6));
        }
        GdipResetClip(g);
    } else if (base_count) {   // the filter matches nothing
        int h = list_area() < EMPTY_H ? list_area() : EMPTY_H;
        fill96(g, brush, ITEM_X, LIST_Y, ITEM_X + ITEM_W, LIST_Y + h, AT_R_MD, bt->surface2);
        if (bt->hc) stroke96(g, ITEM_X, LIST_Y, ITEM_X + ITEM_W, LIST_Y + h, AT_R_MD, 1, bt->line);
        if (h >= EMPTY_H) {
            text96_fit(g, brush, font_strong, format_center, TX(T_B_NO_MATCH), ITEM_X, LIST_Y + 9, ITEM_W, 22, bt->ink);
            text96_fit(g, brush, font_small, format_center, TX(T_B_NO_MATCH_HINT), ITEM_X, LIST_Y + 31, ITEM_W, 20, bt->ink2);
        } else {
            text96_fit(g, brush, font_small, format_center, TX(T_B_NO_MATCH), ITEM_X, LIST_Y, ITEM_W, h, bt->ink);
        }
    } else if (list_shown) {   // nothing to list yet
        fill96(g, brush, ITEM_X, LIST_Y, ITEM_X + ITEM_W, LIST_Y + EMPTY_H, AT_R_MD, bt->surface2);
        if (bt->hc) stroke96(g, ITEM_X, LIST_Y, ITEM_X + ITEM_W, LIST_Y + EMPTY_H, AT_R_MD, 1, bt->line);
        text96_fit(g, brush, font_strong, format_center, TX(T_B_EMPTY), ITEM_X, LIST_Y + 9, ITEM_W, 22, bt->ink);
        text96_fit(g, brush, font_small, format_center, TX(T_B_EMPTY_HINT), ITEM_X, LIST_Y + 31, ITEM_W, 20,
               bt->ink2);
    }
    GdipSetSolidFillColor(brush, bt->line);
    GdipFillRectangleI(g, (GpBrush *)brush, px(ITEM_X + 6), px(divider_y()), px(ITEM_W - 12), px(1) > 0 ? px(1) : 1);
    if (quick_shown) draw_quick(g, brush, glow);
    for (i = 0; i < action_count; ++i)
        if (i != bmove_item) draw_button(g, brush, i, glow);
    draw_footer(g, brush, glow);
    if (bmove_item >= 0 && bmove_item < action_count) draw_button(g, brush, bmove_item, glow);   // over the others
done:
    if (pen) GdipDeletePen(pen);
    if (card) GdipDeletePath(card);
    if (brush) GdipDeleteBrush((GpBrush *)brush);
    GdipFlush(g, FlushIntentionSync);
}

static double bubble_ease_out(double t) { double u = 1.0 - t; return 1.0 - u * u * u; }
static double bubble_ease_back(double t) { double u = t - 1.0; return 1.0 + 2.2 * u * u * u + 1.2 * u * u; }

// The bubble as shown: scaled about the tail's tip while it opens or closes (1 = as drawn).
static const Canvas *bubble_picture(double scale)
{
    GpGraphics *g;
    REAL x = pxf(bubble_left ? CARD_X + CARD_W + TAIL_LEN : CARD_X - TAIL_LEN), y = pxf(tail_y);
    if (scale > 0.999 && scale < 1.001) return &speech;
    if ((speech_frame.size.cx != speech.size.cx || speech_frame.size.cy != speech.size.cy || !speech_frame.graphics) &&
        !make_canvas(&speech_frame, speech.size.cx, speech.size.cy))
        return &speech;
    g = speech_frame.graphics;
    GdipGraphicsClear(g, 0);
    GdipSetInterpolationMode(g, InterpolationModeBilinear);
    GdipResetWorldTransform(g);
    GdipTranslateWorldTransform(g, -x, -y, MatrixOrderAppend);
    GdipScaleWorldTransform(g, (REAL)scale, (REAL)scale, MatrixOrderAppend);
    GdipTranslateWorldTransform(g, x, y, MatrixOrderAppend);
    GdipDrawImageRectI(g, (GpImage *)speech.bitmap, 0, 0, speech.size.cx, speech.size.cy);
    GdipResetWorldTransform(g);
    GdipFlush(g, FlushIntentionSync);
    return &speech_frame;
}

// The item under the mouse after the list moved under it.
static int bubble_item_at(int x, int y);
static void bubble_hover_at(POINT client)
{
    int item = client.x < 0 ? -1 : bubble_item_at(client.x, client.y);
    if (item == hover_item) return;
    hover_item = item;
    if (item >= 0) focus_item = item;   // the keys go on from where the mouse was
    if (press_item >= 0 && !list_touch) press_in = item == press_item;
    relight();
}

static BOOL move_tick(void);
static BOOL bmove_tick(void);
static void render_bubble(DWORD now)
{
    POINT at = bubble_at;
    unsigned elapsed = now - bubble_tick, span = opened ? BUBBLE_OPEN_MS : BUBBLE_CLOSE_MS;
    double scale = 1.0;
    BYTE opacity = 255;
    if (!IsWindowVisible(bubble)) return;
    if (!opened && (!bubble_motion || elapsed >= span)) {
        ShowWindow(bubble, SW_HIDE);
        return;
    }
    if (opened) {
        BOOL redraw = FALSE;
        if (list_off != list_goal) {   // the list glides to where the wheel, a key or a flick sent it
            int step = (list_goal - list_off) * 2 / 7;
            if (!bubble_motion) step = list_goal - list_off;
            else if (!step) step = list_goal > list_off ? 1 : -1;
            list_off += step;
            if (!list_touch) bubble_hover_at(bubble_mouse);
            redraw = TRUE;
        }
        if (move_tick()) redraw = TRUE;   // a carried row: the others slide aside, the list scrolls at its edges
        if (bmove_tick()) redraw = TRUE;  // a carried button: the others slide aside
        if (lit_item >= 0 && !glow_full) redraw = TRUE;   // a highlight fading in
        if (key_note_until && now >= key_note_until) {   // the note of a letter is gone
            key_note_until = 0;
            key_note[0] = 0;
            redraw = TRUE;
        }
        if (undo_until && now >= undo_until) {   // 실행 취소 is gone
            undo_until = 0;
            bubble_hover_at(bubble_mouse);
            redraw = TRUE;
        }
        if (recorder_running() && bubble_motion && now - pulse_drawn >= 40) {
            int i;
            for (i = 0; i < action_count; ++i)
                if (actions[i] == BUBBLE_RECORD) redraw = TRUE;
        }
        if (redraw) draw_bubble();
    }
    if (bubble_motion && elapsed < span) {
        double t = (double)elapsed / span;
        if (opened) {   // out of the tail with a little overshoot; fully opaque two thirds of the way
            scale = 0.86 + 0.14 * bubble_ease_back(t);
            opacity = (BYTE)(255 * bubble_ease_out(t < 0.66 ? t / 0.66 : 1.0));
        } else {        // back into it, faster
            scale = 1.0 - 0.07 * t * t;
            opacity = (BYTE)(255 * (1.0 - bubble_ease_out(t)));
        }
    }
    if (bubble_dirty || bubble_opacity != opacity || bubble_scale != scale ||
        bubble_painted_at.x != at.x || bubble_painted_at.y != at.y) {
        present(bubble, bubble_picture(scale), at, opacity);
        bubble_dirty = FALSE;
        bubble_opacity = opacity;
        bubble_scale = scale;
        bubble_painted_at = at;
    }
}

static void open_bubble(BOOL keyboard);
static void refresh_bubble(void);

BOOL secretary_bubble_open(void) { return opened; }

// Shift twice (input.c): the same as clicking her, with the keyboard focus showing on the first item.
void secretary_toggle_bubble(void)
{
    if (!pet || !IsWindowVisible(pet) || pressed || dragging) return;
    if (opened) {
        secretary_dismiss();
        return;
    }
    react(REACT_CLICK);
    open_bubble(TRUE);
}

void secretary_dismiss(void)
{
    if (!opened) return;
    opened = FALSE;
    armed_key = 0;
    press_item = hover_item = -1;
    press_in = FALSE;
    row_menu = -1;
    key_item = -1;
    key_note[0] = 0;
    key_note_until = 0;
    KillTimer(bubble, 77);   // HOLD_TIMER: a held row
    move_reset();
    bmove_reset();   // a button carried as she closes goes back: letting go during the close moves nothing (미나미 #30)
    bubble_sound(TONE_CLOSE);
    bubble_tick = animation_now();
    if (!bubble_motion) ShowWindow(bubble, SW_HIDE);
}

static int free_slot(void)
{
    int i;
    if (!g_cfg.module_shortcuts) return -1;   // 바로가기 off: nothing is added (a dropped link, 이 페이지 추가)
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (!g_cfg.secretary_shortcuts[i].target[0]) return i;
    return -1;
}

// A button the mouse hook handled never reached this thread as native input,
// so the switch may need to borrow the foreground thread's input queue.
static void take_foreground(HWND wnd)
{
    if (!SetForegroundWindow(wnd)) {
        DWORD current = GetCurrentThreadId();
        DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
        if (foreground && foreground != current && AttachThreadInput(current, foreground, TRUE)) {
            SetForegroundWindow(wnd);
            AttachThreadInput(current, foreground, FALSE);
        }
    }
}

static BOOL read_registry(HKEY root, const WCHAR *subkey, const WCHAR *value,
                          DWORD expected, void *data, DWORD *size);

// Windows' app mode (Settings > Personalisation > Colours): the bubble is dark when apps are.
static BOOL windows_dark(void)
{
    DWORD light = 1, bytes = sizeof(light);
    return read_registry(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"AppsUseLightTheme", REG_DWORD, &light, &bytes) && !light;
}

static void make_theme(void);

// The current theme for a window outside this file (aimon_notes.c's panel), without touching an open bubble's.
void secretary_palette(SecretaryPalette *out)
{
    BubbleTheme keep = theme_now, t;
    const BubbleTheme *keep_bt = bt;
    make_theme();
    t = theme_now;
    theme_now = keep;
    bt = keep_bt;
    out->surface = t.surface; out->surface2 = t.surface2; out->press = t.press; out->ink = t.ink; out->ink2 = t.ink2;
    out->ink3 = t.ink3; out->line = t.line; out->acc = t.acc; out->acc_hover = t.acc_hover; out->acc_ink = t.acc_ink;
    out->acc_soft = t.acc_soft; out->bad = t.bad; out->bad_soft = t.bad_soft;
    out->hc = t.hc;
    out->dark = ((t.surface >> 16 & 0xff) * 299 + (t.surface >> 8 & 0xff) * 587 + (t.surface & 0xff) * 114) / 1000 < 128;
}

// ---- the card beside her (notes and 달력 reminders, aimon_notes.c, aimon_calrem.c; received files, aimon_parcel.c): a small card in the
// bubble's style. A reminder card is "10분 뒤" in the accent colour and the title under it, 닫기 at the right.
// A received file (kind FILE) is taller: its name, who sent it and a button that shows the folder. It has its own window (never
// the shortcut bubble's: that one is a menu and the card must not take the keyboard), follows her while she walks, is
// hidden while she is off screen, fades in, and goes away on a click anywhere on it (the button excepted). The minutes
// count down in place. It closes by itself (SECRETARY_NOTE_MS / SECRETARY_NOTE_ACTION_MS, common.h): the countdown runs while
// she and the card are on screen, stops while the pointer is over the card, and a thin accent line along the bottom edge
// shrinks with it.
#define NOTE_H AT_NOTE_H            // the card's height, 96-dpi pixels (the window adds the shadow's room)
#define NOTE_H_FILE AT_NOTE_H_FILE
#define NOTE_FADE_MS AT_MS_CARD_FADE
static BOOL note_motion = TRUE;
static void make_theme(void);
static HWND note;
static Canvas note_canvas;
static WCHAR note_when[24], note_title[128], note_sub[64], note_button[24], note_button2[24], note_close[16];
static int note_kind;                       // 0 the schedule card, SECRETARY_CARD_FILE, _NOTE, _TIP
static int note_canvas_h;
static BOOL note_on, note_dirty, note_left, note_hover;
static DWORD note_tick;
static POINT note_at, note_painted_at;
static BYTE note_opacity;
static UINT note_dpi;
static int note_life, note_rest;            // ms: how long this card stays, and what is left of it
static DWORD note_last;                     // the last frame the countdown ran
static int note_prog = -1;                  // the line's length (of 64) as last drawn

BOOL secretary_note_shown(void) { return note_on; }

static int note_height(void) { return note_kind != 0 ? NOTE_H_FILE : NOTE_H; }   // a received file, a finished download, the handoff, note and tip cards
// The card's own words for its close label (a tip says 괜찮아요: that one means "never again"); 닫기 by default.
static int note_close_w(void) { return note_button2[0] ? 48 : note_close[0] ? 72 : 46; }

// The button of a file card, in 96-dpi card coordinates.
// The primary button: 76 px beside a second one (6 px gap, 8 px to 열기/닫기), 132 px for a long label ("Off just Wednesday"), 100 otherwise.
static int note_button_w(void) { return note_button2[0] ? 76 : lstrlenW(note_button) > 12 ? 132 : 100; }
static RECT note_button_rect(void) { return (RECT){ITEM_X + 6, CARD_Y + 68, ITEM_X + 6 + note_button_w(), CARD_Y + 68 + AT_BTN_H}; }   // the primary action: 36 px
static RECT note_button2_rect(void)   // a second action (the upcoming-alarm card's 오늘 끄기), tonal, 6 px after the primary
{
    RECT b = note_button_rect();
    return (RECT){b.right + 6, b.top, b.right + 6 + 76, b.bottom};
}
static RECT note_close_rect(void)   // the secondary action, tonal, 8 px from the primary
{
    int right = CARD_X + CARD_W - 6;
    return (RECT){right - note_close_w(), CARD_Y + 68, right, CARD_Y + 68 + AT_BTN_H};
}

// An alarm's card shows in the corner of the screen while she is not on it.
static BOOL note_alone(void)
{
    return note_kind == SECRETARY_CARD_ALARM && (offscreen || presence_hidden || !IsWindowVisible(pet));
}

// A ring's card, which only its own labels and the ring's end put away.
static BOOL note_rings(void) { return note_on && note_kind == SECRETARY_CARD_ALARM && note_button[0]; }

static void note_geometry(void)
{
    int h = note_height(), width = px(BUBBLE_W), height = px(CARD_Y + h + SHADOW_PAD), left, right, reach;
    RECT area;
    if (note_alone() && SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) {
        note_at.x = area.right - px(CARD_X + CARD_W + 16);
        note_at.y = area.bottom - px(CARD_Y + h + 16);
        return;
    }
    ensure_measured();
    left = pet_at.x + sprite_bounds.left;
    right = pet_at.x + sprite_bounds.right;
    reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
    note_left = left - reach >= work.left - px(CARD_X) || pet_at.x > (work.left + work.right) / 2;
    note_at.x = note_left ? left - reach : right - px(CARD_X - TAIL_LEN + 3);
    note_at.x = clamp(note_at.x, work.left - px(CARD_X - 2), work.right - width + px(CARD_X - 2));
    note_at.y = clamp(pet_at.y + layout_height() / 2 - px(CARD_Y + h / 2), work.top - px(CARD_Y - 4),
                      work.bottom - height + px(SHADOW_PAD - 4));
}

static void draw_note(void)
{
    GpGraphics *g = note_canvas.graphics;
    GpSolidFill *brush = NULL;
    GpPath *card = NULL;
    GpPen *pen = NULL;
    int bottom = CARD_Y + note_height(), right = CARD_X + CARD_W, i;
    BOOL was_left = bubble_left;   // card_outline reads these two; the bubble sets its own when it opens
    int was_tail = tail_y;

    GdipGraphicsClear(g, 0);
    if (!bubble_fonts() || GdipCreateSolidFill(bt->surface, &brush) != Ok) goto done;
    bubble_left = note_left;
    tail_y = clamp(MulDiv(pet_at.y + layout_height() / 2 - note_at.y, 96, (int)dpi),
                   CARD_Y + CARD_R + TAIL_HALF, bottom - CARD_R - TAIL_HALF);
    if (note_alone()) tail_y = -1;
    for (i = 10; i >= 1; --i)
        fill96(g, brush, CARD_X - i * 0.8, CARD_Y + 3 - i * 0.4, right + i * 0.8, bottom + 2 + i * 1.0,
               CARD_R + i * 0.8, (ARGB)bt->shadow << 24);
    card = card_outline(bottom);
    if (!card) goto done;
    GdipSetSolidFillColor(brush, bt->surface);
    GdipFillPath(g, (GpBrush *)brush, card);
    if (GdipCreatePen1(card_edge, pxf(bt->hc ? 2 : 1), UnitPixel, &pen) == Ok) GdipDrawPath(g, pen, card);
    if (note_kind != 0) {   // a received file, a finished download, a handoff card, a note or a shortcut tip: its text, a small line, a button (and a close label)
        int tx = ITEM_X + 6, tw = right - 10 - tx;
        RECT b = note_button_rect(), cb = note_close_rect(), b2 = note_button2_rect();
        text96(g, brush, font_strong, format_left, note_title, tx, CARD_Y + 8, tw, 20, bt->ink);
        text96(g, brush, font_strong, format_left, note_when, tx, CARD_Y + 28, tw, 20, bt->acc);
        text96(g, brush, font_small, format_left, note_sub, tx, CARD_Y + 48, tw, 18, bt->ink3);
        if (note_button[0]) {
            fill96(g, brush, b.left, b.top, b.right, b.bottom, AT_R_SM, note_hover ? bt->acc_hover : bt->acc);
            text96_fit(g, brush, font_btn, format_center, note_button, b.left, b.top, b.right - b.left, b.bottom - b.top, bt->acc_ink);
        }
        if (note_button2[0] && note_button[0]) {
            fill96(g, brush, b2.left, b2.top, b2.right, b2.bottom, AT_R_SM, bt->surface2);
            text96_fit(g, brush, font_btn, format_center, note_button2, b2.left, b2.top, b2.right - b2.left, b2.bottom - b2.top, bt->ink);
        }
        fill96(g, brush, cb.left, cb.top, cb.right, cb.bottom, AT_R_SM, bt->surface2);   // tonal: surface-2 under the label
        text96_fit(g, brush, font_btn, format_center, note_close[0] ? note_close : TX(T_CLOSE), cb.left, cb.top, cb.right - cb.left, cb.bottom - cb.top, bt->ink2);   // 닫기
    } else {
        if (note_hover) fill96(g, brush, right - 6 - 46, CARD_Y + 8, right - 6, CARD_Y + 30, AT_R_SM, bt->surface2);
        text96(g, brush, font_strong, format_left, note_when, ITEM_X + 6, CARD_Y + 8, 140, 22, bt->acc);
        text96_fit(g, brush, font_small, format_center, TX(T_CLOSE), right - 6 - 46, CARD_Y + 8, 46, 22, bt->ink3);   // 닫기
        text96(g, brush, font_row, format_left, note_title, ITEM_X + 6, CARD_Y + 32, ITEM_W - 12, 22, bt->ink);
    }
    if (note_life > 0 && note_rest > 0) {   // the time left: a thin accent line along the bottom edge, shrinking from the right
        double w = (ITEM_W - 12) * (double)note_rest / note_life;
        fill96(g, brush, ITEM_X + 6, bottom - 4, ITEM_X + 6 + w, bottom - 2, 1, bt->acc);
    }
done:
    bubble_left = was_left;
    tail_y = was_tail;
    if (pen) GdipDeletePen(pen);
    if (card) GdipDeletePath(card);
    if (brush) GdipDeleteBrush((GpBrush *)brush);
    GdipFlush(g, FlushIntentionSync);
    note_dirty = TRUE;
}

static void note_hide_window(void)
{
    if (note && IsWindowVisible(note)) ShowWindow(note, SW_HIDE);
}

void secretary_note_hide(void)
{
    note_on = FALSE;
    note_hover = FALSE;
    note_hide_window();
}

void secretary_pre_card_hide(void)
{
    if (note_on && note_kind == SECRETARY_CARD_ALARM_PRE) secretary_note_hide();
}

BOOL secretary_pre_card_shown(void) { return note_on && note_kind == SECRETARY_CARD_ALARM_PRE; }

void secretary_alarm_card_hide(void)
{
    if (note_rings()) secretary_note_hide();
}

// The card's window and canvas for the current kind, the animation settings, and the first drawing.
static void note_open(BOOL redraw)
{
    make_theme();   // the bubble's theme: accent, High Contrast
    note_motion = animate;
    {
        BOOL fx = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &fx, 0);
        if (!fx) note_motion = FALSE;   // reduced motion
    }
    if (!note_on) note_tick = animation_now();
    note_on = TRUE;
    if (!note_canvas.graphics || note_dpi != dpi || note_canvas_h != note_height()) {
        if (!make_canvas(&note_canvas, px(BUBBLE_W), px(CARD_Y + note_height() + SHADOW_PAD))) { note_on = FALSE; return; }
        note_dpi = dpi;
        note_canvas_h = note_height();
    }
    note_geometry();
    if (redraw) draw_note();
}

// A new card starts its time (note_life ms); the same card with new text (the minutes counting down) keeps what is left.
static void note_arm(int life_ms)
{
    note_life = note_rest = life_ms;
    note_last = animation_now();
    note_prog = -1;
}

// A card for an event ("10분 뒤", its title), living life_ms; with the same text it only stays. Another card replaces it.
void secretary_note_show(const WCHAR *when, const WCHAR *title, int life_ms)
{
    BOOL fresh;
    if (!note || !pet || note_rings()) return;
    if (note_on && note_kind == 0 && wcscmp(note_when, when) == 0 && wcscmp(note_title, title) == 0) return;
    fresh = !note_on || note_kind != 0 || wcscmp(note_title, title) != 0;
    if (fresh) note_arm(life_ms);
    note_kind = 0;
    note_close[0] = 0;
    note_button2[0] = 0;
    lstrcpynW(note_when, when, 24);
    lstrcpynW(note_title, title, 128);
    note_open(TRUE);
}

// A received file's card. The same card (texts) only stays; a changed text redraws in place.
void secretary_card_show(const SecretaryCard *card)
{
    BOOL same, fresh;
    if (!note || !pet || !card || (note_rings() && card->kind != SECRETARY_CARD_ALARM)) return;
    same = note_on && note_kind == card->kind && wcscmp(note_when, card->when) == 0 && wcscmp(note_title, card->title) == 0 &&
           wcscmp(note_sub, card->sub) == 0 && wcscmp(note_button, card->button) == 0 && wcscmp(note_button2, card->button2) == 0 && wcscmp(note_close, card->close) == 0;
    if (same) return;
    fresh = !note_on || note_kind != card->kind || wcscmp(note_title, card->title) != 0;
    if (card->kind == SECRETARY_CARD_ALARM && card->button[0]) note_arm(0);   // as long as it rings
    else if (fresh) note_arm(card->life_ms > 0 ? card->life_ms : SECRETARY_NOTE_ACTION_MS);
    note_kind = card->kind;
    lstrcpynW(note_when, card->when, 24);
    lstrcpynW(note_title, card->title, 128);
    lstrcpynW(note_sub, card->sub, 64);
    lstrcpynW(note_button, card->button, 24);
    lstrcpynW(note_button2, card->button2, 24);
    lstrcpynW(note_close, card->close, 16);
    note_open(TRUE);
}

// Every frame: follows her, fades in, hides while she is away.
static void render_note(DWORD now)
{
    POINT was = note_at;
    BYTE opacity = 255;
    if (!note) return;
    if (!note_on || opened || ((offscreen || presence_hidden || !IsWindowVisible(pet)) && !note_alone())) {
        note_hide_window();
        note_last = now;   // the time runs only while she and the card are on screen
        return;
    }
    if (note_life > 0) {   // the card's time: stops while the pointer is over it; at the end it closes as 닫기 does
        DWORD dt = now - note_last;
        int prog;
        note_last = now;
        if (!note_hover) note_rest -= (int)(dt > 250 ? 250 : dt);
        if (note_rest <= 0) { secretary_note_hide(); return; }
        prog = (int)((long long)note_rest * 64 / (note_life > 0 ? note_life : 1));
        if (prog != note_prog) { note_prog = prog; draw_note(); }
    }
    note_geometry();
    if (note_at.x != was.x || note_at.y != was.y || !IsWindowVisible(note)) draw_note();   // the tail follows her
    if (note_motion && now - note_tick < NOTE_FADE_MS) opacity = (BYTE)(255 * bubble_ease_out((double)(now - note_tick) / NOTE_FADE_MS));
    if (note_dirty || note_opacity != opacity || note_painted_at.x != note_at.x || note_painted_at.y != note_at.y ||
        !IsWindowVisible(note)) {
        present(note, &note_canvas, note_at, opacity);
        note_dirty = FALSE;
        note_opacity = opacity;
        note_painted_at = note_at;
        if (!IsWindowVisible(note)) ShowWindow(note, SW_SHOWNOACTIVATE);
    }
}

// 날씨 기분: the module's mood for her routines (tailmon_core.c tm_core_set_weather) and the line for the bubble's header.
void secretary_set_weather(const char *mood, const WCHAR *line)
{
    int m = mood && strcmp(mood, "rain") == 0 ? TM_WEATHER_RAIN : mood && strcmp(mood, "clear") == 0 ? TM_WEATHER_CLEAR : TM_WEATHER_NONE;
    BOOL header = wcscmp(weather_text, line ? line : L"") != 0;
    weather_mood = m;
    lstrcpynW(weather_text, line ? line : L"", 96);
    if (pet_core) tm_core_set_weather(pet_core, m);
    if (header && opened) draw_bubble();
}


static ARGB system_colour(int index)
{
    DWORD c = GetSysColor(index);
    return 0xff000000 | (ARGB)GetRValue(c) << 16 | (ARGB)GetGValue(c) << 8 | (ARGB)GetBValue(c);
}

static ARGB mix_to(ARGB from, ARGB to, double k)
{
    ARGB out = 0xff000000;
    int shift;
    for (shift = 0; shift <= 16; shift += 8)
        out |= (ARGB)((double)((from >> shift) & 0xff) * (1 - k) + (double)((to >> shift) & 0xff) * k + 0.5) << shift;
    return out;
}

#ifndef HCF_HIGHCONTRASTON
#define HCF_HIGHCONTRASTON 0x00000001
#endif

// The theme for this opening: light or dark as Windows' apps are, the synced accent, or while Windows' High Contrast is
// on the system's own colours with outlines instead of tints.
static void build_theme(BOOL dark, BOOL high_contrast)
{
    int accent = clamp(g_cfg.secretary_accent, 0, 5), theme = clamp(g_cfg.secretary_theme, 0, BUBBLE_THEMES - 1);
    theme_now = dark ? bubble_dark : bubble_light;
    if (high_contrast) {
        ARGB window = system_colour(COLOR_WINDOW), text = system_colour(COLOR_WINDOWTEXT);
        ARGB highlight = system_colour(COLOR_HIGHLIGHT), on_highlight = system_colour(COLOR_HIGHLIGHTTEXT);
        theme_now = (BubbleTheme){window, window, window, text, text, text, text, highlight, highlight, on_highlight,
                                  window, text, window, 0, TRUE};
    } else if (theme > 0) {   // a bought theme: its own palette, accent included
        theme_now = bubble_themes[theme - 1];
    } else if (accent) {
        ARGB ac = dark ? accent_dark[accent] : accent_light[accent];
        theme_now.acc = ac;
        theme_now.acc_ink = dark ? AT_ACC_INK_DARK : AT_ACC_INK_LIGHT;
        theme_now.acc_hover = mix_to(ac, dark ? 0xffffffff : 0xff000000, AT_ACC_HOVER_MIX);
        theme_now.acc_soft = (ARGB)(dark ? AT_ACC_SOFT_A_DARK : AT_ACC_SOFT_A_LIGHT) << 24 | (ac & 0xffffff);
    }
    card_edge = theme_now.line;
    if (!high_contrast) {
        if (theme > 0) {
            if (bubble_theme_edge[theme - 1]) card_edge = bubble_theme_edge[theme - 1];
        } else if (dark) card_edge = AT_EDGE_DARK;
    }
    bt = &theme_now;
}

static void make_theme(void)
{
    HIGHCONTRASTW contrast = {sizeof(contrast), 0, NULL};
    BOOL on = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
              (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    build_theme(windows_dark(), on);
}

// 말풍선 구성 (Kim 2026-12-05: "let user edit aimon's bubble chat except aimon menu and quit aimon"): [secretary] bubble, the
// account's `bubble`, set on the web page (설정 → 말풍선 구성; the format is server/Code.js BUBBLE_ITEMS_, the phone's parser
// PetBubble.layout, the page's bbParse). The buttons in the order it lists them, a hidden one ('-') left out, one it does not
// list after the listed ones in the default order; `quick` is the quick settings row. 아이몬 메뉴 and 아이몬 종료 are not
// in it: open_bubble always adds them last, so the bubble keeps a way to the editor and a way out. A button can carry a
// letter (Kim 2026-12-06: "let me set shortcuts (a,b,c...) to buttons"): `note:m`; typing it as the first key of the open
// bubble presses the button (key_action), and the button shows it as a keycap. 아이몬 메뉴 can have one too (Kim 2026-12-08:
// "allow me to set shortcut for aimon menu button either ... leave quit aimon as it is"): `web:k`, a word that carries only
// the letter (the button stays second to last and is never hidden); 아이몬 종료 never has one.
static const struct { const WCHAR *id; int kind; } bubble_items[] = {
    {L"page", BUBBLE_ADD_PAGE}, {L"edit", BUBBLE_EDIT}, {L"screen", BUBBLE_SCREEN}, {L"record", BUBBLE_RECORD},
    {L"feed", BUBBLE_FEED}, {L"file", BUBBLE_FILE}, {L"find", BUBBLE_FIND}, {L"note", BUBBLE_NOTE}, {L"alarm", BUBBLE_ALARM},
    {L"dismiss", BUBBLE_DISMISS}, {L"quick", -1}};
#define BUBBLE_ITEMS ((int)(sizeof(bubble_items) / sizeof(bubble_items[0])))

// kinds[] gets every button in the layout's order, off[] whether it is hidden and keys[] its letter (0 = none); returns how many
// (BUBBLE_ITEMS - 1). *quick: the quick settings row shows; *web_key: 아이몬 메뉴's letter (`web:k`, 0 = none). Unknown words
// and a second mention are skipped; a letter that is not a-z, is on quick, on a hidden `-web` or was given to an earlier
// button is dropped (the button stays).
static int bubble_layout(const WCHAR *text, int *kinds, BOOL *off, WCHAR *keys, BOOL *quick, WCHAR *web_key)
{
    BOOL listed[BUBBLE_ITEMS] = {0}, hidden[BUBBLE_ITEMS] = {0}, taken[26] = {0}, web_seen = FALSE;
    WCHAR key_of[BUBBLE_ITEMS] = {0};
    int seq[BUBBLE_ITEMS], n = 0, out = 0, i;
    const WCHAR *p = text;

    *web_key = 0;
    while (p && *p) {
        WCHAR word[16], key = 0, *colon;
        int len = 0;
        BOOL minus = FALSE;
        while (*p == L' ' || *p == L',') ++p;
        if (*p == L'-') { minus = TRUE; ++p; }
        while (*p && *p != L',') {
            if (len < 15) word[len++] = *p;
            ++p;
        }
        while (len && word[len - 1] == L' ') --len;
        word[len] = 0;
        colon = wcschr(word, L':');
        if (colon) {   // `id:k`
            WCHAR c = colon[1];
            if (c >= L'A' && c <= L'Z') c = (WCHAR)(c + 32);
            if (c >= L'a' && c <= L'z' && !colon[2]) key = c;
            *colon = 0;
        }
        if (_wcsicmp(word, L"web") == 0) {   // 아이몬 메뉴: only its letter
            if (!web_seen && key && !minus && !taken[key - L'a']) {
                *web_key = key;
                taken[key - L'a'] = TRUE;
            }
            web_seen = TRUE;
            continue;
        }
        for (i = 0; i < BUBBLE_ITEMS; ++i)
            if (!listed[i] && _wcsicmp(word, bubble_items[i].id) == 0) {
                listed[i] = TRUE;
                hidden[i] = minus;
                if (key && bubble_items[i].kind >= 0 && !taken[key - L'a']) {
                    key_of[i] = key;
                    taken[key - L'a'] = TRUE;
                }
                seq[n++] = i;
                break;
            }
    }
    for (i = 0; i < BUBBLE_ITEMS; ++i)
        if (!listed[i]) seq[n++] = i;
    *quick = TRUE;
    for (i = 0; i < n; ++i) {
        int k = seq[i];
        if (bubble_items[k].kind < 0) {
            *quick = !hidden[k];
            continue;
        }
        kinds[out] = bubble_items[k].kind;
        keys[out] = key_of[k];
        off[out++] = hidden[k];
    }
    return out;
}

// Whether a button of the layout shows now: where it can work, and not hidden; a hidden one still shows while what it
// stops runs (녹화 중지 while a recording runs, 폰 찾기 while the phone rings), so the bubble can always stop it.
static BOOL bubble_button_now(int kind, BOOL off, HWND front)
{
    BOOL running = (kind == BUBBLE_RECORD && recorder_running()) || (kind == BUBBLE_FIND && handoff_find_active());
    if (off && !running) return FALSE;
    switch (kind) {
    case BUBBLE_ADD_PAGE: return g_cfg.module_shortcuts && (app_window(front, L"chrome.exe") || app_window(front, L"msedge.exe"));
    case BUBBLE_EDIT: return g_cfg.module_shortcuts;
    case BUBBLE_SCREEN: return GetSystemMetrics(SM_CMONITORS) > 1;
    // The 화면 녹화 module: start (record_mode, or its choice menu) or stop, as its hotkey does.
    case BUBBLE_RECORD: return g_cfg.module_record || running;
    // 파일 보내기: a file to another device of the account, carried by her (aimon_parcel.c); only while she is shown here and signed in
    case BUBBLE_FILE: return parcel_can_send();
    // 폰 찾기 (aimon_handoff.c): the phone rings while a phone of the account is online (클립보드 보내기 moved into 파일 보내기, 2026-12-13)
    case BUBBLE_FIND: return handoff_find_ready() || running;
    // 메모: a short note or to-do (aimon_notes.c; the account's `notes`, a card beside her when its time comes); signed in only
    case BUBBLE_NOTE: return notes_can_open();
    // 알람: the web page's alarms (aimon_alarm.c rings them here); signed in only
    case BUBBLE_ALARM: return alarm_can_open();
    // 소환 해제: she leaves every screen and the summon icon shows (tailmon_presence_dismiss); signed in and shown here only
    case BUBBLE_DISMISS: return tailmon_presence_can_dismiss();
    // 밥 주기: one meal from the account's stock (aimon_feed; also brings back a degenerated Aimon, docs/SPECIES.md 4.3);
    // 바로가기 편집: the web editor (with no shortcuts yet, the accent button)
    default: return TRUE;
    }
}

static void ime_cancel(void);
static void hold_cancel(void);

// Opens the bubble, or with `refresh` draws the open one again from the settings as they are now (open_bubble, refresh_bubble):
// the same card in the same place with what was typed and the focus kept, no opening animation, sound or new focus.
static void build_bubble(BOOL keyboard, BOOL refresh)
{
    int i, width, height, left, right, reach, old_actions[BUBBLE_KINDS], old_action_count;
    WCHAR web_key;
    BOOL client_animation = TRUE;
    HWND front = refresh ? bubble_front : GetForegroundWindow();
    POINT cursor;
    if (input_is_locked() || hint_is_open() || pending_slot >= 0 || aware_hidden) {
        if (refresh) secretary_dismiss();
        return;
    }
    if (!refresh) secretary_note_hide();   // the card and the menu never show together (the card is a message, the menu what she was asked)
    ensure_measured();
    left = pet_at.x + sprite_bounds.left;
    right = pet_at.x + sprite_bounds.right;
    if (!refresh) {
        // reduced motion: the bubble's own animations follow the pet's animate setting and Windows' client-area animations
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &client_animation, 0);
        bubble_motion = animate && client_animation;
        filter[0] = comp[0] = 0;
        filter_len = 0;
        undo_until = 0;
        key_note[0] = 0;
        key_note_until = 0;
    }
    row_menu = -1;
    key_item = -1;
    list_shown = g_cfg.module_shortcuts != 0;
    if (!list_shown) {   // switched off while the bubble is open: what belongs to the list goes too
        filter[0] = comp[0] = 0;
        filter_len = 0;
        undo_until = 0;
    }
    base_count = 0;
    match_slots();
    for (i = 0; i < SECRETARY_SLOTS + zlinks_count(); ++i)
        if (row_listed(i)) ++base_count;
    list_slots = base_count < SECRETARY_BUBBLE_ROWS ? base_count : SECRETARY_BUBBLE_ROWS;
    {   // a carried row (and the rows' easing) goes on through a refresh that left the rows as they were (the settings
        // watcher's reload after the bubble's own save); new rows put it back
        int old_rows[ROW_MAX], old_count = row_count;
        CopyMemory(old_rows, rows, sizeof(old_rows));
        build_rows();
        if (!refresh || row_count != old_count || memcmp(old_rows, rows, sizeof(rows[0]) * (size_t)row_count) != 0) move_reset();
    }
    CopyMemory(old_actions, actions, sizeof(actions));
    old_action_count = action_count;
    if (bubble_moved[0] && GetTickCount() - bubble_moved_at > 60000) {
        bubble_moved[0] = 0;
        bmove_queued = 0;
        ++bmove_seq;   // the lost answer, should it come, changes nothing
    }
    action_count = 0;
    page_browser = NULL;
    bubble_front = front;
    {   // the buttons of 말풍선 구성 (자유 이동 is a chip of the quick settings, which it can hide too); a button just moved
        // shows in its new place while the server saves it (bubble_moved)
        int kinds[BUBBLE_ITEMS], n, k;
        BOOL off[BUBBLE_ITEMS];
        WCHAR keys[BUBBLE_ITEMS];
        n = bubble_layout(bubble_moved[0] ? bubble_moved : g_cfg.secretary_bubble, kinds, off, keys, &quick_shown, &web_key);
        for (k = 0; k < n; ++k) {
            if (!bubble_button_now(kinds[k], off[k], front)) continue;
            if (kinds[k] == BUBBLE_ADD_PAGE) page_browser = front;
            action_key[action_count] = keys[k];
            actions[action_count++] = kinds[k];
        }
    }
    // The web page: her level, stats, PvP, where she is, every device's menu (aimon_web_open). Never hidden or moved; its
    // letter (`web:k`) is the one a button of the layout can have.
    action_key[action_count] = web_key;
    actions[action_count++] = BUBBLE_WEB;
    // Quit Aimon, as the tray's 종료 (her farewell first).
    action_key[action_count] = 0;
    actions[action_count++] = BUBBLE_QUIT;
    if (!refresh || action_count != old_action_count || memcmp(old_actions, actions, sizeof(actions[0]) * (size_t)action_count) != 0)
        bmove_reset();   // other buttons now: a carried one goes back (bmove_drop places a dropped one after)
    width = px(BUBBLE_W);
    height = px(bubble_height());
    if (!make_canvas(&speech, width, height)) {
        if (refresh) {   // the old card is gone with the canvas: close it at once
            bubble_motion = FALSE;
            secretary_dismiss();
        }
        return;
    }
    make_theme();
    // the tail's tip 3 px inside her drawing's edge; the window's shadow margins may leave the work area
    reach = px(CARD_X + CARD_W + TAIL_LEN - 3);
    bubble_left = left - reach >= work.left - px(CARD_X) || pet_at.x > (work.left + work.right) / 2;
    bubble_at.x = bubble_left ? left - reach : right - px(CARD_X - TAIL_LEN + 3);
    bubble_at.x = clamp(bubble_at.x, work.left - px(CARD_X - 2), work.right - width + px(CARD_X - 2));
    bubble_at.y = clamp(pet_at.y + layout_height() / 2 - px(CARD_Y + 38), work.top - px(CARD_Y - 4),
                        work.bottom - height + px(SHADOW_PAD - 4));
    if (refresh) {
        int items = row_count + quick_n() + action_count;
        if (focus_item >= items) focus_item = 0;
        hold_cancel();
        list_off = list_clamp(list_off);
        list_goal = list_clamp(list_goal);
    } else {
        selected = -1;
        focus_item = 0;
        focus_visible = keyboard;   // Shift twice: the ring on the first item; a click: none until a key
        list_off = list_goal = wheel_rest = 0;
    }
    hover_item = press_item = lit_item = -1;
    press_in = leave_tracked = FALSE;
    bubble_mouse = (POINT){-1, -1};
    if (GetCursorPos(&cursor)) bubble_mouse = (POINT){cursor.x - bubble_at.x, cursor.y - bubble_at.y};
    list_down = list_drag = list_touch = FALSE;
    bubble_shift_alone = bubble_shift_first = FALSE;
    if (refresh) bubble_hover_at(bubble_mouse);   // the highlight under a pointer that has not moved
    relight();
    draw_bubble();   // a refreshed card is shown again by the next frame (bubble_dirty), at the scale it had
    if (refresh) return;
    opened = TRUE;
    bubble_tick = animation_now();
    bubble_scale = bubble_motion ? 0.86 : 1.0;
    bubble_opacity = bubble_motion ? 0 : 255;
    bubble_painted_at = bubble_at;
    present(bubble, bubble_picture(bubble_scale), bubble_at, bubble_opacity);
    bubble_dirty = FALSE;
    activating_bubble = TRUE;
    ShowWindow(bubble, SW_SHOW);
    take_foreground(bubble);
    activating_bubble = FALSE;
    input_own_window_front();
    bubble_sound(TONE_OPEN);
}

static void open_bubble(BOOL keyboard) { build_bubble(keyboard, FALSE); }

// The settings changed under the open bubble (the account's sync, zsync.c): 말풍선 구성, the shortcuts, the look. It stays
// open and shows the new ones (Kim 2026-12-06: a bubble opened right after a layout edit closed itself when the change arrived).
static void refresh_bubble(void)
{
    if (opened) build_bubble(focus_visible, TRUE);
}


typedef struct { HMONITOR handle; RECT area; } PetMonitor;
typedef struct { PetMonitor items[16]; int count; } PetMonitors;

static BOOL CALLBACK collect_monitors(HMONITOR monitor, HDC dc, LPRECT bounds, LPARAM param)
{
    PetMonitors *list = (PetMonitors *)param;
    MONITORINFO info = {sizeof(info), {0}, {0}, 0};
    (void)dc;
    (void)bounds;
    if (GetMonitorInfoW(monitor, &info))
        list->items[list->count++] = (PetMonitor){monitor, info.rcWork};
    return list->count < (int)(sizeof(list->items) / sizeof(list->items[0]));
}

static int monitor_order(const void *a, const void *b)
{
    const PetMonitor *ma = (const PetMonitor *)a, *mb = (const PetMonitor *)b;
    if (ma->area.left != mb->area.left) return ma->area.left < mb->area.left ? -1 : 1;
    return (ma->area.top > mb->area.top) - (ma->area.top < mb->area.top);
}

// Across monitors (roaming): the screen beside the one she is on, in a direction (-1 left, 1 right): the one whose
// work area lies beyond that edge, the closest with the most vertical overlap. FALSE when there is none.
static BOOL neighbor_screen(int dir, RECT *out)
{
    PetMonitors list = {0};
    HMONITOR current = pet ? MonitorFromWindow(pet, MONITOR_DEFAULTTONEAREST) : NULL;
    RECT here = {0};
    BOOL found = FALSE;
    long best = 0;
    int i;
    EnumDisplayMonitors(NULL, NULL, collect_monitors, (LPARAM)&list);
    if (list.count < 2) return FALSE;
    for (i = 0; i < list.count; ++i)
        if (list.items[i].handle == current) here = list.items[i].area;
    if (here.right <= here.left) return FALSE;
    for (i = 0; i < list.count; ++i) {
        const RECT *a = &list.items[i].area;
        long gap = dir > 0 ? a->left - here.right : here.left - a->right;
        long overlap = min(a->bottom, here.bottom) - max(a->top, here.top);
        long score;
        if (list.items[i].handle == current || gap < -px(8) || overlap <= 0) continue;
        score = overlap * 4 - (gap > 0 ? gap : 0);
        if (!found || score > best) { found = TRUE; best = score; *out = *a; }
    }
    return found;
}

// Host half of the brain's walk to a screen's edge (tm_core_set_neighbors / tm_core_take_cross): the teleport plays
// where she stands, then she comes in at the next screen's edge, on the same fraction of its height.
static int cross_pending;       // -1 / 1 while she is teleporting over
static DWORD cross_started;
static RECT cross_from;         // the work area she leaves

static void move_to_neighbor(int dir)
{
    RECT area;
    long fraction;
    POINT center;
    if (!neighbor_screen(dir, &area)) { tm_core_arrive(pet_core, -1); return; }
    fraction = (cross_from.bottom - cross_from.top) > 0 ?
               (anchor.y - cross_from.top) * 1000 / (cross_from.bottom - cross_from.top) : 500;
    center = (POINT){(area.left + area.right) / 2, (area.top + area.bottom) / 2};
    if (!update_monitor(center)) { tm_core_arrive(pet_core, -1); return; }
    anchor.y = work.top + (work.bottom - work.top) * fraction / 1000;
    anchor.x = dir > 0 ? work.left : work.right - sprite.size.cx;
    clamp_anchor();
    home = anchor;
    tm_core_set_position(pet_core, anchor.x, anchor.y);
    tm_core_arrive(pet_core, dir > 0 ? 0 : 1);
    moved = TRUE;
    store_position();
    app_log(L"tailmon: walked over to the %ls screen", dir > 0 ? L"next" : L"previous");
}

static void monitor_step(DWORD now, BOOL visible)
{
    static DWORD checked;
    if (cross_pending) {
        if (!visible && now - cross_started >= TM_TELEPORT_FX_MS) {   // gone: set her down on the other screen
            int dir = cross_pending;
            cross_pending = 0;
            move_to_neighbor(dir);
        }
        return;
    }
    if (now - checked >= 1000) {
        RECT area;
        checked = now;
        tm_core_set_neighbors(pet_core, (neighbor_screen(-1, &area) ? 1 : 0) | (neighbor_screen(1, &area) ? 2 : 0));
    }
    if (visible && !presence_hidden && !pressed && !opened && !dodge_pending && !aware_hidden) {
        int dir = tm_core_take_cross(pet_core);
        if (dir) {
            cross_pending = dir;
            cross_started = now;
            cross_from = work;
            tm_core_leave(pet_core);
        }
    }
}

static BOOL next_screen(void)
{
    PetMonitors list = {0};
    HMONITOR current = MonitorFromWindow(pet, MONITOR_DEFAULTTONEAREST);
    RECT area;
    POINT center;
    int i;
    EnumDisplayMonitors(NULL, NULL, collect_monitors, (LPARAM)&list);
    if (list.count < 2) return FALSE;
    qsort(list.items, (size_t)list.count, sizeof(list.items[0]), monitor_order);
    for (i = 0; i < list.count; ++i)
        if (list.items[i].handle == current) break;
    area = list.items[(i + 1) % list.count].area;
    center = (POINT){(area.left + area.right) / 2, (area.top + area.bottom) / 2};
    if (!update_monitor(center)) return FALSE;
    anchor.x = area.right - sprite.size.cx - px(24);
    anchor.y = area.bottom - layout_height() - px(24);
    clamp_anchor();
    home = anchor;
    if (pet_core) tm_core_set_position(pet_core, anchor.x, anchor.y);
    moved = TRUE;
    store_position();
    return TRUE;
}

static void add_current_page(void)
{
    if (!page_browser || !IsWindow(page_browser)) return;
    page_request = ++next_browser_request;
    if (!uia_read_browser_page(page_browser, page_request))
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_READ_FAIL));
}

static void run_bubble_action(int action)
{
    secretary_dismiss();
    react(REACT_CLICK);
    switch (action) {
    case BUBBLE_ADD_PAGE:
        add_current_page();
        break;
    case BUBBLE_EDIT:   // one editor for PC and phone: 아이몬 메뉴 → 모듈 → 바로가기 (web.html reads #c=<code>&s=shortcuts: 모듈 → 바로가기)
        aimon_web_open_at("settings&s=shortcuts");
        break;
    case BUBBLE_SCREEN:
        next_screen();
        break;
    case BUBBLE_ROAM:
        if (secretary_save_setting(-1, NULL, !g_cfg.secretary_roam)) app_config_written();
        else tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_ROAM_SAVE_FAIL));
        break;
    case BUBBLE_FEED:
        aimon_feed();
        break;
    case BUBBLE_FILE:
        parcel_pick();   // the file dialog opens from the main window's message loop, after this click has unwound
        break;
    case BUBBLE_FIND:
        handoff_find_toggle();
        break;
    case BUBBLE_NOTE:
        notes_open();
        break;
    case BUBBLE_ALARM:
        clock_open();
        break;
    case BUBBLE_DISMISS:
        if (tailmon_presence_can_dismiss()) {
            tailmon_presence_dismiss();
            notice_show(NOTICE_DISMISSED);   // where she went and how she comes back
        }
        break;
    case BUBBLE_WEB:
        aimon_web_open();
        break;
    case BUBBLE_RECORD:   // the window in front before the bubble opened is the one a window recording takes
        recorder_hotkey(bubble_front && IsWindow(bubble_front) ? bubble_front : GetForegroundWindow());
        break;
    case BUBBLE_QUIT:
        PostMessageW(g_main_wnd, WM_APP_QUIT, 0, 0);   // main.c: farewell, then quit
        break;
    }
}

// The keys 1-9: the row numbered so (its place in the list, not a slot's number)
static void select_slot(int slot);
static void select_number(int n)
{
    if (n >= 1 && n <= all_count) select_slot(all_rows[n - 1]);
}

static void select_slot(int slot)
{
    if (!opened || !list_shown || slot < 0 || slot >= SECRETARY_SLOTS + zlinks_count() ||
        !row_target(slot)[0] || pending_slot >= 0) return;
    selected = slot;
    if (row_extra(slot)) zlinks_used(slot - SECRETARY_SLOTS);   // counted on the account (the list's `linkuse`)
    else slotmeta_used(slot);   // counted and synced (the slots document's meta); the order is pinned, then slot
    draw_bubble();
    pending_slot = slot;
    react(REACT_CLICK);
    secretary_dismiss();
}

static BOOL app_window(HWND wnd, const WCHAR *exe)
{
    WCHAR cls[64], path[MAX_PATH];
    DWORD pid, len = MAX_PATH;
    HANDLE process;
    BOOL match = FALSE;

    if (!process_path || !wnd || !IsWindowVisible(wnd) || GetWindow(wnd, GW_OWNER) ||
        !GetWindowTextLengthW(wnd) || !GetClassNameW(wnd, cls, 64) ||
        wcscmp(cls, L"Chrome_WidgetWin_1") != 0) return FALSE;
    GetWindowThreadProcessId(wnd, &pid);
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        if (process_path(process, 0, path, &len)) {
            const WCHAR *name = wcsrchr(path, L'\\');
            match = name && _wcsicmp(name + 1, exe) == 0;
        }
        CloseHandle(process);
    }
    return match;
}

typedef struct {
    const WCHAR *exe;
    HWND front, items[SECRETARY_BROWSER_WINDOWS];
    int count;
} BrowserWindows;

static BOOL CALLBACK collect_browser_window(HWND wnd, LPARAM lp)
{
    BrowserWindows *list = (BrowserWindows *)lp;
    if (wnd != list->front && app_window(wnd, list->exe))
        list->items[list->count++] = wnd;
    return list->count < SECRETARY_BROWSER_WINDOWS;
}

// The browser's windows, the one in front first, then in z-order.
static void list_browser_windows(BrowserWindows *list, const WCHAR *exe, HWND front)
{
    ZeroMemory(list, sizeof(*list));
    list->exe = exe;
    if (app_window(front, exe)) {
        list->front = front;
        list->items[list->count++] = front;
    }
    EnumWindows(collect_browser_window, (LPARAM)list);
}

static BOOL in_fullscreen(HWND wnd)
{
    MONITORINFO info = {sizeof(info), {0}, {0}, 0};
    RECT r;
    if (!GetWindowRect(wnd, &r) ||
        !GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST), &info)) return FALSE;
    // A maximized Chromium window extends a few pixels past the work area.
    return EqualRect(&r, &info.rcMonitor);
}

static void launch_error(const WCHAR *message)
{
    uia_cancel_browser_tab();
    launch.exe = NULL;
    launch.looking = FALSE;
    app_log(L"secretary: %ls", message);
    tray_balloon(TX(T_SEC_TITLE), message);
}

static BOOL read_registry(HKEY root, const WCHAR *subkey, const WCHAR *value,
                          DWORD expected, void *data, DWORD *size)
{
    HKEY key;
    DWORD type;
    LONG result;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return FALSE;
    result = RegQueryValueExW(key, value, NULL, &type, data, size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == expected;
}

static BOOL browser_path(const WCHAR *exe, WCHAR *path)
{
    WCHAR key[128];
    _snwprintf(key, 128, L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\%ls", exe);
    path[MAX_PATH - 1] = 0;
    return read_registry(HKEY_CURRENT_USER, key, NULL, REG_SZ, path,
                         &(DWORD){(MAX_PATH - 1) * sizeof(WCHAR)}) ||
           read_registry(HKEY_LOCAL_MACHINE, key, NULL, REG_SZ, path,
                         &(DWORD){(MAX_PATH - 1) * sizeof(WCHAR)});
}

static BOOL send_fullscreen_key(void)
{
    INPUT keys[2] = {{0}, {0}};
    keys[0].type = keys[1].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = keys[1].ki.wVk = VK_F11;
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    return SendInput(2, keys, sizeof(INPUT)) == 2;
}

BOOL secretary_modifiers_down(void)
{
    return ((GetAsyncKeyState(VK_SHIFT) | GetAsyncKeyState(VK_CONTROL) |
             GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_LWIN) |
             GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
}

static void open_browser_url(DWORD now)
{
    WCHAR command[SECRETARY_TARGET_MAX + 32];
    HINSTANCE result;
    uia_cancel_browser_tab();
    launch.looking = FALSE;
    launch.target = NULL;
    launch.began = now;
    launch.sent = 0;
    launch.maximizing = FALSE;
    app_log(L"secretary: opening a browser tab");
    _snwprintf(command, sizeof(command) / sizeof(*command), L"\"%ls\"", launch.url);
    result = ShellExecuteW(NULL, L"open", launch.browser_path, command, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)result <= 32) launch_error(TX(T_SEC_OPEN_FAIL));
}

static void start_target(const WCHAR *target, DWORD now)
{
    HWND foreground = GetForegroundWindow();
    HINSTANCE result;
    BrowserWindows open;

    uia_cancel_browser_tab();
    ZeroMemory(&launch, sizeof(launch));
    launch.began = now;
    if (_wcsicmp(target, L"claude") == 0) {
        launch.exe = L"claude.exe";
        if (app_window(foreground, launch.exe)) return;
        result = ShellExecuteW(NULL, L"open", L"shell:AppsFolder\\Claude_pzs8sxrjxfjjc!Claude",
                               NULL, NULL, SW_SHOWNORMAL);
        if ((INT_PTR)result <= 32) launch_error(TX(T_SEC_CLAUDE_FAIL));
        return;
    }
    launch.exe = app_window(foreground, L"msedge.exe") ? L"msedge.exe" : L"chrome.exe";
    if (!browser_path(launch.exe, launch.browser_path)) {
        launch.exe = L"msedge.exe";
        if (!browser_path(launch.exe, launch.browser_path)) {
            launch_error(TX(T_SEC_NEED_BROWSER));
            return;
        }
    }
    lstrcpynW(launch.url, target, SECRETARY_TARGET_MAX);
    list_browser_windows(&open, launch.exe, foreground);
    if (!open.count && _wcsicmp(launch.exe, L"chrome.exe") == 0) {
        // No Chrome window: an open Edge takes the shortcut instead.
        BrowserWindows edge;
        WCHAR path[MAX_PATH];
        list_browser_windows(&edge, L"msedge.exe", foreground);
        if (edge.count && browser_path(L"msedge.exe", path)) {
            open = edge;
            launch.exe = L"msedge.exe";
            lstrcpynW(launch.browser_path, path, MAX_PATH);
        }
    }
    launch.request = ++next_browser_request;
    if (!open.count || !uia_find_browser_tab(open.items, open.count, launch.url, launch.request)) {
        open_browser_url(now);
        return;
    }
    launch.looking = TRUE;
}

static void start_shortcut(int slot, DWORD now)
{
    if (row_extra(slot) && zlinks_run(slot - SECRETARY_SLOTS)) return;   // a program of this PC starts on a worker thread
    start_target(row_target(slot), now);
}

void secretary_browser_result(UINT request, HWND browser)
{
    DWORD now = animation_now();
    if (!launch.exe || !launch.looking || request != launch.request) return;
    launch.looking = FALSE;
    if (!browser || !app_window(browser, launch.exe)) {
        open_browser_url(now);
        return;
    }
    app_log(L"secretary: switched to the open tab");
    if (IsIconic(browser)) ShowWindow(browser, SW_RESTORE);
    take_foreground(browser);
    launch.target = browser;
    launch.began = now;
    launch.sent = 0;
    launch.maximizing = FALSE;
}

// A short name for a page: its title before " - " or " | ", where sites
// usually put their own name; else the host.
static void page_label(const BrowserPage *page, WCHAR *label, int cch)
{
    const WCHAR *title = page->title, *cut;
    WCHAR *p;
    size_t len = wcslen(title);
    cut = wcsstr(title, L" - ");
    if (cut && (size_t)(cut - title) >= 2) len = (size_t)(cut - title);
    cut = wcsstr(title, L" | ");
    if (cut && (size_t)(cut - title) >= 2 && (size_t)(cut - title) < len) len = (size_t)(cut - title);
    if (!len) {
        title = wcsstr(page->url, L"://");
        title = title ? title + 3 : page->url;
        if (!_wcsnicmp(title, L"www.", 4)) title += 4;
        len = wcscspn(title, L"/?#");
    }
    if (len >= (size_t)cch) len = (size_t)cch - 1;
    lstrcpynW(label, title, (int)len + 1);
    for (p = label; *p; ++p)
        if (*p == L'|' || *p == L'\r' || *p == L'\n') *p = L' ';
}

void secretary_page_result(UINT request, BrowserPage *page)
{
    SecretaryShortcut entry;
    WCHAR message[200];
    int i, slot;
    if (!request || request != page_request) {
        free(page);
        return;
    }
    page_request = 0;
    if (!page) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_NOT_SHORTCUT));
        return;
    }
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        if (_wcsicmp(g_cfg.secretary_shortcuts[i].target, page->url) == 0) {
            _snwprintf(message, 200, TX(T_SEC_PAGE_DUP), slot_number(i));
            message[199] = 0;
            tray_balloon(TX(T_SEC_TITLE), message);
            free(page);
            return;
        }
    }
    ZeroMemory(&entry, sizeof(entry));
    page_label(page, entry.label, (int)(sizeof(entry.label) / sizeof(entry.label[0])));
    lstrcpynW(entry.target, page->url, SECRETARY_TARGET_MAX);
    slot = free_slot();
    if (slot < 0 && g_cfg.module_shortcuts) {   // the 30 numbered slots are full: the account's list has no limit
        zlinks_add_web(entry.label, entry.target);
    } else if (slot < 0 || !secretary_save_setting(slot, &entry, 0)) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_ADD_FAIL));
    } else {
        app_config_written();
        _snwprintf(message, 200, TX(T_SEC_ADDED), entry.label, slot_number(slot));
        message[199] = 0;
        tray_balloon(TX(T_SEC_TITLE), message);
    }
    free(page);
}

// ---- drop a link on her: an OLE drop target on the pet window. A link (the browser's address bar or a link, text that is a
// web address, or an internet shortcut .url file) becomes a shortcut in the first free slot, labelled with the site's name.
// Shortcuts are web addresses or Claude (config.c secretary_shortcut_valid, the account's slots document), so any other
// file gets a note instead.
typedef struct { IDropTargetVtbl *lpVtbl; } PetDrop;
static PetDrop pet_drop;
static BOOL drop_registered, drop_ole;
static BOOL drop_ok;     // what is being dragged over her holds a web address
static BOOL drop_files;  // ... or files (a parcel: aimon_parcel.c)

static BOOL drop_link(IDataObject *data, WCHAR *url, int cch, BOOL *file_only)
{
    static UINT url_format;
    FORMATETC fmt = {0, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM med;
    BOOL found = FALSE;
    WCHAR *p;
    url[0] = 0;
    if (file_only) *file_only = FALSE;
    if (!url_format) url_format = RegisterClipboardFormatW(L"UniformResourceLocatorW");
    fmt.cfFormat = (CLIPFORMAT)url_format;
    if (url_format && SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med))) {
        const WCHAR *w = (const WCHAR *)GlobalLock(med.hGlobal);
        if (w) { lstrcpynW(url, w, cch); GlobalUnlock(med.hGlobal); }
        ReleaseStgMedium(&med);
    }
    if (!url[0]) {
        fmt.cfFormat = CF_UNICODETEXT;
        if (SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med))) {
            const WCHAR *w = (const WCHAR *)GlobalLock(med.hGlobal);
            if (w) { lstrcpynW(url, w, cch); GlobalUnlock(med.hGlobal); }
            ReleaseStgMedium(&med);
        }
    }
    if (!url[0]) {
        fmt.cfFormat = CF_HDROP;
        if (SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med))) {
            WCHAR file[MAX_PATH];
            if (DragQueryFileW((HDROP)med.hGlobal, 0, file, MAX_PATH)) {
                size_t n = wcslen(file);
                if (n > 4 && _wcsicmp(file + n - 4, L".url") == 0)
                    GetPrivateProfileStringW(L"InternetShortcut", L"URL", L"", url, cch, file);
                else if (file_only) *file_only = TRUE;
            }
            ReleaseStgMedium(&med);
        }
    }
    for (p = url; *p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n'; ++p) {}
    if (p != url) MoveMemory(url, p, (wcslen(p) + 1) * sizeof(WCHAR));
    url[wcscspn(url, L" \t\r\n\"")] = 0;
    found = (_wcsnicmp(url, L"https://", 8) == 0 && url[8]) || (_wcsnicmp(url, L"http://", 7) == 0 && url[7]);
    return found;
}

static HRESULT STDMETHODCALLTYPE drop_query(IDropTarget *self, REFIID riid, void **out)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget)) { *out = self; return S_OK; }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE drop_addref(IDropTarget *self) { (void)self; return 2; }
static ULONG STDMETHODCALLTYPE drop_release(IDropTarget *self) { (void)self; return 1; }

static HRESULT STDMETHODCALLTYPE drop_enter(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect)
{
    WCHAR url[SECRETARY_TARGET_MAX];
    (void)self; (void)keys; (void)at;
    BOOL file_only = FALSE;
    drop_ok = drop_link(data, url, SECRETARY_TARGET_MAX, &file_only);
    drop_files = !drop_ok && file_only;
    *effect = drop_files ? DROPEFFECT_COPY   // dropped while she is away, the drop says why it is refused (parcel_drop)
                         : drop_ok && free_slot() >= 0 ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_over(IDropTarget *self, DWORD keys, POINTL at, DWORD *effect)
{
    (void)self; (void)keys; (void)at;
    *effect = drop_files ? DROPEFFECT_COPY   // dropped while she is away, the drop says why it is refused (parcel_drop)
                         : drop_ok && free_slot() >= 0 ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_leave(IDropTarget *self) { (void)self; drop_ok = drop_files = FALSE; return S_OK; }

static HRESULT STDMETHODCALLTYPE drop_drop(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect)
{
    WCHAR url[SECRETARY_TARGET_MAX], message[200];
    BrowserPage page;
    SecretaryShortcut entry;
    BOOL file_only = FALSE;
    int i, slot;
    (void)self; (void)keys; (void)at;
    *effect = DROPEFFECT_NONE;
    drop_ok = drop_files = FALSE;
    if (!drop_link(data, url, SECRETARY_TARGET_MAX, &file_only)) {
        if (file_only) {   // files: a parcel for another device of the account (the paths are copied before this returns)
            FORMATETC fmt = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            STGMEDIUM med;
            if (SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med))) {
                if (parcel_drop((HDROP)med.hGlobal)) *effect = DROPEFFECT_COPY;
                ReleaseStgMedium(&med);
                return S_OK;
            }
        }
        tray_balloon(TX(T_SEC_TITLE), file_only ? TX(T_SEC_FILE_ONLY)
                                                      : TX(T_SEC_DROP_LINK));
        return S_OK;
    }
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (_wcsicmp(g_cfg.secretary_shortcuts[i].target, url) == 0) {
            _snwprintf(message, 200, TX(T_SEC_LINK_DUP), i + 1);
            message[199] = 0;
            tray_balloon(TX(T_SEC_TITLE), message);
            return S_OK;
        }
    ZeroMemory(&page, sizeof(page));
    lstrcpynW(page.url, url, SECRETARY_TARGET_MAX);
    ZeroMemory(&entry, sizeof(entry));
    page_label(&page, entry.label, (int)(sizeof(entry.label) / sizeof(entry.label[0])));
    lstrcpynW(entry.target, url, SECRETARY_TARGET_MAX);
    slot = free_slot();
    if (slot < 0 && g_cfg.module_shortcuts && secretary_shortcut_valid(&entry)) {   // the numbered slots are full: the account's list has no limit
        zlinks_add_web(entry.label, entry.target);
        bubble_sound(TONE_TAP);
        *effect = DROPEFFECT_LINK;
        return S_OK;
    }
    if (slot < 0) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_FULL));
        return S_OK;
    }
    if (!secretary_shortcut_valid(&entry) || !secretary_save_setting(slot, &entry, 0)) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_ADD_FAIL));
        return S_OK;
    }
    app_config_written();
    bubble_sound(TONE_TAP);
    _snwprintf(message, 200, TX(T_SEC_ADDED), entry.label, slot_number(slot));
    message[199] = 0;
    tray_balloon(TX(T_SEC_TITLE), message);
    *effect = DROPEFFECT_LINK;
    return S_OK;
}

static IDropTargetVtbl drop_vtbl = {drop_query, drop_addref, drop_release, drop_enter, drop_over, drop_leave, drop_drop};

static void drop_register(void)
{
    if (!pet || drop_registered) return;
    if (!drop_ole) {
        HRESULT hr = OleInitialize(NULL);
        drop_ole = SUCCEEDED(hr);   // RPC_E_CHANGED_MODE: the thread is already something else, no drop then
    }
    pet_drop.lpVtbl = &drop_vtbl;
    drop_registered = drop_ole && SUCCEEDED(RegisterDragDrop(pet, (IDropTarget *)&pet_drop));
    {   // a UIAccess build is above the programs files come from: let the drop's messages through (user32 may lack it: old Windows)
        typedef BOOL (WINAPI *FilterEx)(HWND, UINT, DWORD, void *);
        HMODULE user = GetModuleHandleW(L"user32.dll");
        FilterEx filter = user ? (FilterEx)(void *)GetProcAddress(user, "ChangeWindowMessageFilterEx") : NULL;
        if (filter) {
            filter(pet, WM_DROPFILES, 1 /* MSGFLT_ALLOW */, NULL);
            filter(pet, WM_COPYDATA, 1, NULL);
            filter(pet, 0x0049 /* WM_COPYGLOBALDATA */, 1, NULL);
        }
    }
    if (!drop_registered) DragAcceptFiles(pet, TRUE);   // no OLE on this thread: the plain WM_DROPFILES path
}

static void drop_revoke(void)
{
    if (drop_registered && pet) RevokeDragDrop(pet);
    drop_registered = FALSE;
}

static void finish_launch(DWORD now)
{
    HWND foreground;
    BOOL web = launch.url[0] != 0;
    if (!launch.exe) return;
    if (launch.looking) {
        if (now - launch.began >= 4000) open_browser_url(now);
        return;
    }
    foreground = GetForegroundWindow();
    if (now - launch.began >= 10000 || (launch.sent && now - launch.sent >= 2500)) {
        launch_error(web ? TX(T_SEC_NO_MAX)
                         : TX(T_SEC_NO_FULL));
        return;
    }
    if (!launch.target) {
        if (!app_window(foreground, launch.exe)) return;
        launch.target = foreground;
    }
    if (web) {
        if (foreground != launch.target || now - launch.began < 250) return;
        if (in_fullscreen(launch.target)) {
            // F11 here only leaves a full-screen mode the browser was already in.
            if (!launch.sent && !secretary_modifiers_down() && send_fullscreen_key()) launch.sent = now;
        } else if (IsZoomed(launch.target)) {
            launch.exe = NULL;
            // Remember the title the tab settles on, to find it next time.
            uia_learn_browser_tab(launch.target, launch.url, ++next_browser_request);
        } else if (!launch.maximizing) {
            launch.maximizing = ShowWindowAsync(launch.target, SW_MAXIMIZE);
        }
        return;
    }
    if (in_fullscreen(launch.target)) {
        launch.exe = NULL;
        return;
    }
    if (launch.sent || now - launch.began < 250 || foreground != launch.target ||
        secretary_modifiers_down()) return;
    if (send_fullscreen_key()) launch.sent = now;
}

static int touch_slop(void) { return px(10); }

static void move_from_press(POINT pointer)
{
    int slop = touch_press ? touch_slop() : px(5);
    if (!dragging && (abs(pointer.x - press.x) >= slop || abs(pointer.y - press.y) >= slop)) {
        dragging = TRUE;
        secretary_dismiss();
    }
    tm_core_drag(pet_core, pointer.x, pointer.y);
    core_sync_view();
}

static void press_pet(POINT point, BOOL routed)
{
    if (!pet_core || pressed || presence_hidden) return;
    press = point;
    press_at = pet_at;   // where she is painted while held still (frame); unset, she jumped to 0,0
    routed_press = routed;
    press_started = animation_now();
    // A finger: the drag starts after a finger's slop and she hangs from it by the scruff (the core places her).
    tm_core_set_touch(pet_core, touch_press ? touch_slop() : 0);
    tm_core_set_pet_at(pet_core, pet_at.x, pet_at.y);   // the drag moves her from where she is painted
    tm_core_press(pet_core, point.x, point.y, routed);
    core_sync_view();
    if (!routed && !touch_press) SetCapture(pet);
}

static void release_pet(POINT pointer)
{
    BOOL was_dragging;
    if (!pressed) { touch_press = FALSE; return; }
    move_from_press(pointer);
    routed_press = FALSE;
    if (GetCapture() == pet) ReleaseCapture();
    // The core decides: a drag, or a finger's lift without one (a carry), lands her; else it was a click.
    was_dragging = !tm_core_release(pet_core, pointer.x, pointer.y);
    touch_press = FALSE;
    core_sync_view();
    if (was_dragging) {
        update_monitor(pointer);
        tm_core_set_position(pet_core, anchor.x, anchor.y);
        home = anchor;
        store_position();
    } else {
        if (opened) secretary_dismiss();
        else open_bubble(FALSE);
    }
}


static DWORD mix_pixels(DWORD a, DWORD b, DWORD weight)
{
    const DWORD mask = 0x00ff00ff;
    DWORD remaining = PIXEL_UNIT - weight;
    DWORD rb = ((a & mask) * remaining + (b & mask) * weight) >> 8;
    DWORD ag = (((a >> 8) & mask) * remaining + ((b >> 8) & mask) * weight);
    return (rb & mask) | (ag & ~mask);
}

static void dissolve(const DWORD *target, DWORD weight, size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i) sprite.pixels[i] = mix_pixels(blend_from[i], target[i], weight);
}

static BOOL paint_motion_sample(PoseCue cue, int key, const DWORD *source, BOOL pinned)
{
    int next_key = pose_key_for(cue.next);
    int w = sprite.size.cx, h = sprite.size.cy, x, y;
    const DWORD *target = pose_pixels + (size_t)w * h * cue.next;
    BOOL flip = next_key >= POSE_COUNT;
    SecretaryMotion motion = {0};
    int step = (int)cue.phase;
    BOOL bundled = tailmon_art[cue.pose / POSES_PER_SHEET] &&
                   tailmon_art[cue.next / POSES_PER_SHEET];
    if (bundled)
        motion = secretary_motion_find(key, next_key, POSE_COUNT);
    if (motion.count)
        step = (int)((cue.phase * (motion.count + 1) + PIXEL_UNIT / 2) / PIXEL_UNIT);
    else if (bundled)
        step = cue.phase >= PIXEL_UNIT / 2 ? PIXEL_UNIT : 0;
    if (sample_to == next_key && step == sample_frame &&
        (!pinned || sprite.pixels[hint_hit.y * w + hint_hit.x] >> 24 >= 128)) return FALSE;
    sample_to = next_key;
    sample_frame = step;
    sample_phase = bundled && !motion.count ? (DWORD)step : cue.phase;
    if (!step) {
        CopyMemory(sprite.pixels, source, (size_t)w * h * sizeof(DWORD));
    } else if (!motion.count || !secretary_motion_paint(motion, (unsigned)step - 1, sprite.pixels)) {
        DWORD weight = motion.count && step > (int)motion.count ? PIXEL_UNIT : cue.phase;
        // A dissolve between different faces can show both expressions.
        if (bundled) {
            weight = weight >= PIXEL_UNIT / 2 ? PIXEL_UNIT : 0;
            sample_phase = weight;
        }
        for (y = 0; y < h; ++y) {
            for (x = 0; x < w; ++x) {
                int at = y * w + x;
                sprite.pixels[at] = mix_pixels(source[at], target[y * w + (flip ? w - 1 - x : x)], weight);
            }
        }
    }
    if (pinned) {
        size_t at = hint_hit.y * w + hint_hit.x;
        if (sprite.pixels[at] >> 24 < 128) sprite.pixels[at] = source[at];
    }
    measured = FALSE;
    return TRUE;
}

static BOOL paint_atlas_pose(PoseCue cue, int key, DWORD now, BOOL pinned)
{
    int x, y, w = sprite.size.cx, h = sprite.size.cy;
    size_t count = (size_t)w * h;
    int pose = cue.pose;
    BOOL flip = key >= POSE_COUNT;
    const DWORD *target = pose_pixels + count * pose;
    RECT bounds = pose_bounds[pose];
    if (flip) {
        bounds.left = w - pose_bounds[pose].right;
        bounds.right = w - pose_bounds[pose].left;
    }
    if (painted_pose != key) {
        BOOL can_blend = painted_pose >= 0 && animate && sample_to != key;
        BOOL interrupted = blend_ms && now - blend_started + (DWORD)frame_interval_us / 1000 < blend_ms;
        BOOL mid_path = sample_to >= 0 && sample_phase > 32 && sample_phase < 224;
        int previous_key = sample_to >= 0 && sample_phase >= 224 ? sample_to : painted_pose;
        blend_ms = 0;
        blend_sample = 0;
        sample_to = -1;
        prepared_motion = (SecretaryMotion){0};
        BOOL bundled = painted_pose >= 0 && tailmon_art[pose / POSES_PER_SHEET] &&
                       tailmon_art[(previous_key % POSE_COUNT) / POSES_PER_SHEET];
        if (can_blend && bundled && !mid_path && !interrupted)
            prepared_motion = secretary_motion_find(previous_key, key, POSE_COUNT);
        if (!flip) {
            CopyMemory(blend_to, target, count * sizeof(DWORD));
        } else {
            for (y = 0; y < h; ++y)
                for (x = 0; x < w; ++x)
                    blend_to[y * w + x] = target[y * w + w - 1 - x];
        }
        if (can_blend && (!bundled || prepared_motion.count)) {
            int group = pose_group(pose), previous = pose_group(painted_pose % POSE_COUNT);
            BOOL same_clip = group == previous && flip == (painted_pose >= POSE_COUNT);
            int limit = same_clip ? (group == REST_FIRST && pose >= REST_FIRST + 4 && pose <= REST_FIRST + 7 ? 410 : 260) : 215;
            blend_linear = same_clip && pet_motion.state == PET_WALK;
            // The fallback dissolve is for external artwork. Bundled poses
            // switch directly when a prepared transition cannot play.
            blend_ms = prepared_motion.count ? (DWORD)clamp(cue.duration - 16, 24, limit) :
                       blend_linear ? (DWORD)clamp(cue.duration - 16, 40, limit) :
                       pet_motion.state == PET_SETTLE && mid_path ? 105 : 40;
            blend_started = now;
            CopyMemory(blend_from, sprite.pixels, count * sizeof(DWORD));
        }
    }
    if (blend_ms && animate && now - blend_started < blend_ms) {
        DWORD elapsed = now - blend_started;
        if (!elapsed) return FALSE;
        if (prepared_motion.count) {
            DWORD weight = elapsed * PIXEL_UNIT / blend_ms;
            int step;
            if (!blend_linear) {
                DWORD eased = weight * weight * (3 * PIXEL_UNIT - 2 * weight) / (PIXEL_UNIT * PIXEL_UNIT);
                weight = (weight + eased) / 2;
            }
            step = (int)((weight * (prepared_motion.count + 1) + PIXEL_UNIT / 2) / PIXEL_UNIT);
            if (step == blend_sample) return FALSE;
            if (step > (int)prepared_motion.count) goto finished;
            blend_sample = step;
            if (!step) CopyMemory(sprite.pixels, blend_from, count * sizeof(DWORD));
            else if (!secretary_motion_paint(prepared_motion, (unsigned)step - 1, sprite.pixels))
                goto finished;
        } else {
            dissolve(blend_to, elapsed * PIXEL_UNIT / blend_ms, count);
        }
        if (pinned) {
            size_t pixel = hint_hit.y * w + hint_hit.x;
            if (sprite.pixels[pixel] >> 24 < 128) sprite.pixels[pixel] = blend_to[pixel];
        }
        if (sprite_has_ink(count)) {
            measured = FALSE;
            return TRUE;
        }
    }
finished:
    blend_ms = 0;
    if (cue.routine) {
        unsigned link = cue.routine >= IDLE_BRIDGE_CUE ? cue.routine - IDLE_BRIDGE_CUE : 0;
        SecretaryMotion motion = link ? secretary_motion_bridge(link) : secretary_motion_routine(cue.routine);
        int frame = (int)(motion.first + cue.phase);
        if (sample_to == key && sample_frame == frame) {
            // Prepare the drawing that actually follows this one.
            if (link) {
                const IdleBridge *join = &idle_bridges[link - 1];
                secretary_motion_prepare(secretary_motion_routine(join->target), join->entry - 1);
            } else if (idle_motion.bridge && cue.routine == idle_motion.routine &&
                       cue.phase + 3 == idle_routine_end(motion, idle_motion.bridge)) {
                secretary_motion_prepare(secretary_motion_bridge(idle_motion.bridge), 0);
            } else {
                secretary_motion_prepare(motion, cue.phase + 1);
            }
            return FALSE;
        }
        motion.flip = flip;
        if (secretary_motion_paint(motion, cue.phase, sprite.pixels)) {
            sample_to = key;
            sample_frame = frame;
            sample_phase = PIXEL_UNIT / 2;
            measured = FALSE;
            return TRUE;
        }
    }
    if (cue.next >= 0) return paint_motion_sample(cue, key, blend_to, pinned);
    sample_to = -1;
    CopyMemory(sprite.pixels, blend_to, count * sizeof(DWORD));
    click_pixel = pose_clicks[pose];
    if (flip) click_pixel.x = w - 1 - click_pixel.x;
    sprite_bounds = bounds;
    measured = TRUE;
    return TRUE;
}

// Another program's topmost window shown after Tailmon covers her: Chrome's
// main window can turn topmost, Chrome's status bubble ("Loading...", link
// URLs) is a topmost popup shown on every navigation, and Windows stacks the
// newest topmost window first. A maximized browser window has no use for
// being topmost (it would cover every other window too), and Chrome raises
// its own again and again, each time hiding her until the next check: such a
// window becomes an ordinary window once, so it stays below her. Otherwise lift her
// just above the highest such window over her: a main window (unowned, not a
// tool window) or a click-through overlay (WS_EX_TRANSPARENT, which nobody
// clicks anyway). Clickable popups (menus, dropdowns), tool windows (the
// taskbar), cloaked windows (other virtual desktops) and Vim's own windows
// (hints, dialogs) stay where they are.
static HWINEVENTHOOK raise_hooks[4];
// winuser.h has these only for Windows 8 and later; MinGW.org lacks them.
#define EVENT_OBJECT_CLOAKED_ID 0x8017
#define EVENT_OBJECT_UNCLOAKED_ID 0x8018

// Another program that also forces itself back on top would answer every
// change with its own: at most 20 a second.
static BOOL may_restack(void)
{
    static DWORD second_start, changes;
    DWORD now = GetTickCount();
    if (now - second_start >= 1000) second_start = now, changes = 0;
    return ++changes <= 20;
}

// A window of another process that can cover her: topmost, shown, on this
// virtual desktop and overlapping her; a main window or a click-through
// overlay.
static BOOL foreign_topmost(HWND w, const RECT *mine, LONG ex)
{
    RECT theirs, overlap;
    DWORD pid;
    if (!(ex & WS_EX_TOPMOST) || !IsWindowVisible(w) || IsIconic(w) ||
        (!(ex & WS_EX_TRANSPARENT) && ((ex & WS_EX_TOOLWINDOW) || GetWindow(w, GW_OWNER))))
        return FALSE;
    GetWindowThreadProcessId(w, &pid);
    return pid != GetCurrentProcessId() && GetWindowRect(w, &theirs) &&
           IntersectRect(&overlap, mine, &theirs) && !input_window_cloaked(w);
}

// A maximized Chromium window (Chrome, Edge) that is always on top becomes an
// ordinary window. Asynchronous: a hung browser never blocks this thread.
static BOOL demote_maximized(HWND w, LONG ex)
{
    static HWND last_demoted;
    WCHAR cls[32];
    DWORD pid;
    if ((ex & WS_EX_TRANSPARENT) || !IsZoomed(w) || !GetClassNameW(w, cls, 32) ||
        wcscmp(cls, L"Chrome_WidgetWin_1") != 0)
        return FALSE;
    if (may_restack() &&
        SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                     SWP_ASYNCWINDOWPOS) && w != last_demoted) {
        last_demoted = w;
        GetWindowThreadProcessId(w, &pid);
        app_log(L"secretary: a maximized browser window of process %lu was always on top; "
                L"made it an ordinary window", pid);
    }
    return TRUE;
}

// The window to put her right below: the nearest topmost window above the
// cover in her own z-order band. The window just above the cover can belong
// to a higher band (TabTip's IME windows, band 2; Explorer's ForegroundStaging
// and IME windows, band 16, there from sign-in and after Start or Task View):
// inserting her after one of those makes her an ordinary window, even though
// the call fails (measured 2026-12-01, Windows 11 26300).
static HWND insert_after(HWND cover)
{
    DWORD band = uia_window_band(pet);
    HWND w;
    for (w = GetWindow(cover, GW_HWNDPREV); w; w = GetWindow(w, GW_HWNDPREV))
        if ((GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
            (!band || uia_window_band(w) == band))
            return w;
    return HWND_TOPMOST;
}

// She lost WS_EX_TOPMOST (another program's restack, or a call above that
// crossed a band), or kept it while Windows put her under ordinary windows
// anyway (uia_window_sunk; Kim 2026-12-08: "not appears on desktop 1"):
// either way every ordinary window covered her for good. Put her and the
// bubble back at the top of the topmost band, the bubble last (above her).
static void restore_topmost(void)
{
    static DWORD logged;
    DWORD tick = GetTickCount();
    BOOL lost = !(GetWindowLongW(pet, GWL_EXSTYLE) & WS_EX_TOPMOST);
    BOOL sunk = !lost && IsWindowVisible(pet) && uia_window_sunk(pet);
    BOOL bubble_shown = bubble && IsWindowVisible(bubble);
    BOOL bubble_top = bubble && (GetWindowLongW(bubble, GWL_EXSTYLE) & WS_EX_TOPMOST);
    BOOL bubble_up = bubble && (((lost || sunk) && (bubble_shown || !bubble_top)) ||
                                (bubble_shown && (!bubble_top || uia_window_sunk(bubble))));
    if ((!lost && !sunk && !bubble_up) || !may_restack()) return;
    if (lost || sunk)
        SetWindowPos(pet, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (bubble_up)
        SetWindowPos(bubble, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!logged || tick - logged >= 10000) {
        logged = tick ? tick : 1;
        if (lost)
            app_log(L"secretary: was no longer always on top; made topmost again");
        else
            app_log(L"secretary: always on top but under ordinary windows (%ls); lifted to the top again",
                    sunk ? L"her" : L"the bubble");
    }
}

static void keep_above_foreign_topmost(void)
{
    static HWND last_cover;
    static DWORD below_checked;
    RECT mine;
    HWND w, cover = NULL, after;
    DWORD pid, tick = GetTickCount();
    LONG ex;

    if (!pet || !GetWindowRect(pet, &mine)) return;
    restore_topmost();
    // Below her, to the end of the topmost band (four times a second): such
    // a browser is demoted before it ever covers her.
    if (tick - below_checked >= 250) {
        below_checked = tick;
        for (w = GetWindow(pet, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
            ex = GetWindowLongW(w, GWL_EXSTYLE);
            if (!(ex & WS_EX_TOPMOST)) break;
            if (foreign_topmost(w, &mine, ex)) demote_maximized(w, ex);
        }
    }
    for (w = GetWindow(pet, GW_HWNDPREV); w; w = GetWindow(w, GW_HWNDPREV)) {
        ex = GetWindowLongW(w, GWL_EXSTYLE);
        if (foreign_topmost(w, &mine, ex) && !demote_maximized(w, ex)) cover = w;
    }
    if (!cover || !may_restack()) return;
    after = insert_after(cover);
    if (cover != last_cover) {
        last_cover = cover;
        GetWindowThreadProcessId(cover, &pid);
        app_log(L"secretary: raised above a topmost window of process %lu", pid);
    }
    SetWindowPos(pet, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (IsWindowVisible(bubble))
        SetWindowPos(bubble, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// The frame check alone left her hidden for up to 500 ms each time Chrome's
// status bubble appeared. React to the show, move, reorder or activation of
// another process's topmost window at once; the frame check stays as the
// fallback for z-order changes that raise no event.
static void CALLBACK topmost_event(HWINEVENTHOOK hook, DWORD event, HWND wnd, LONG object,
                                   LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)event; (void)thread; (void)time;
    if (!wnd || object != OBJID_WINDOW || child != CHILDID_SELF || !pet || dragging ||
        hint_is_open() || !(GetWindowLongW(wnd, GWL_EXSTYLE) & WS_EX_TOPMOST) ||
        GetAncestor(wnd, GA_ROOT) != wnd)
        return;
    keep_above_foreign_topmost();
}

static void watch_topmost(BOOL on)
{
    int i;
    for (i = 0; i < 4; ++i)
        if (raise_hooks[i]) UnhookWinEvent(raise_hooks[i]);
    ZeroMemory(raise_hooks, sizeof(raise_hooks));
    if (!on) return;
    // SHOW, HIDE, REORDER; FOREGROUND (an activated topmost window comes to
    // the front). A bare SetWindowPos z-order change raises none of these: the
    // frame check catches it on the next frame. Not LOCATIONCHANGE: it comes
    // for every pointer and caret move in the system (a stream of messages
    // to this thread while Vim moves the pointer), and a move alone never
    // changes the z-order.
    raise_hooks[2] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL,
                                     topmost_event, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    raise_hooks[0] = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER, NULL, topmost_event,
                                     0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    // A virtual desktop switch uncloaks that desktop's windows (a topmost
    // Chrome among them) without SHOW; FOREGROUND comes while still cloaked.
    raise_hooks[3] = SetWinEventHook(EVENT_OBJECT_CLOAKED_ID, EVENT_OBJECT_UNCLOAKED_ID, NULL,
                                     topmost_event, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!raise_hooks[0] || !raise_hooks[2] || !raise_hooks[3])
        app_log(L"secretary: topmost event hook failed (%lu)", GetLastError());
}

// One image per display refresh ([secretary] smooth = 1). The drawings change
// every 2 to 5 refreshes (12 to 30 a second; the walk 20), so a 60 Hz screen
// showed each one 2 to 5 times. Now the window eases from what it showed when
// a drawing arrived into that drawing, over as long as the drawing before it
// lasted, one step per refresh: every refresh shows its own image. A drawing
// that ends a longer hold than TWEEN_MAX_MS (a pose kept on purpose, not the
// pace of a motion) eases over TWEEN_SHORT_MS, so a blink stays quick. A
// drawing that keeps less than TWEEN_EASE_SIMILAR percent of the cat
// (drawing_similarity: a turned head, a new pose) eases over two refreshes at
// most, and below TWEEN_CUT_SIMILAR it is shown at once: two different poses
// are never seen on top of each other for longer than one refresh.
// sprite keeps the drawing itself (hit map, measuring, hint pixel); shown is
// what the window presents, a drawing behind it at most.
#define TWEEN_MAX_MS 110
#define TWEEN_SHORT_MS 34
#define TWEEN_EASE_SIMILAR 80
#define TWEEN_CUT_SIMILAR 50
#define TWEEN_COLOUR_STEP 48
static Canvas shown, placed;
static DWORD placed_x, placed_y; // the sub-pixel offset on screen, PIXEL_UNIT = one pixel
static DWORD *tween_from;
static DWORD tween_at, tween_held; // when the drawing came, how long the one before lasted
static unsigned tween_steps; // refreshes the current ease takes, 0 none running
static BOOL tween_valid;     // shown holds a presented image of this sprite size

static void tween_free(void)
{
    free_canvas(&shown);
    free_canvas(&placed);
    placed_x = placed_y = 0;
    free(tween_from);
    tween_from = NULL;
    tween_steps = 0;
    tween_valid = FALSE;
}

static BOOL tween_ready(void)
{
    if (tween_from && shown.size.cx == sprite.size.cx && shown.size.cy == sprite.size.cy) return TRUE;
    tween_free();
    if (!sprite.pixels || !make_canvas(&shown, sprite.size.cx, sprite.size.cy) ||
        !make_canvas(&placed, sprite.size.cx, sprite.size.cy)) {
        tween_free();
        return FALSE;
    }
    tween_from = (DWORD *)malloc((size_t)sprite.size.cx * sprite.size.cy * sizeof(DWORD));
    if (tween_from) return TRUE;
    tween_free();
    return FALSE;
}

// Percent of the cat (pixels opaque in either image) that stays opaque and
// keeps its colour within TWEEN_COLOUR_STEP. Low for a new pose, a turned
// head or a moved paw even when the outline hardly changes.
static unsigned drawing_similarity(const DWORD *a, const DWORD *b, size_t count)
{
    size_t i, kept = 0, either = 0;
    for (i = 0; i < count; ++i) {
        DWORD p = a[i], q = b[i];
        BOOL x = p >> 24 >= 128, y = q >> 24 >= 128;
        if (!x && !y) continue;
        ++either;
        if (x && y) {
            int c, off = 0;
            for (c = 0; c < 24 && !off; c += 8) {
                int d = (int)((p >> c) & 255) - (int)((q >> c) & 255);
                off = d > TWEEN_COLOUR_STEP || d < -TWEEN_COLOUR_STEP;
            }
            kept += !off;
        }
    }
    return either ? (unsigned)(kept * 100 / either) : 100;
}

static unsigned refreshes_in(DWORD ms)
{
    DWORD refresh_us = max(1000, (DWORD)frame_interval_us);
    return (unsigned)(((ULONGLONG)ms * 1000 + refresh_us / 2) / refresh_us);
}

// Advances shown by one refresh; TRUE when it has a new image to present.
static BOOL tween_step(BOOL drawing, DWORD now)
{
    size_t i, count = (size_t)sprite.size.cx * sprite.size.cy, bytes = count * sizeof(DWORD);
    unsigned step;
    DWORD weight;
    if (drawing || !tween_valid) {
        // The pace is the longer of the last two intervals: a motion whose
        // drawings come after one refresh, then two, still eases every refresh.
        DWORD held = now - tween_at;
        DWORD pace = held > TWEEN_MAX_MS ? TWEEN_SHORT_MS :
                     tween_held <= TWEEN_MAX_MS ? max(held, tween_held) : held;
        tween_at = now;
        tween_held = held;
        tween_steps = 0;
        if (tween_valid) {
            // A species pack is already one drawing per refresh on the 60 Hz grid (tools/aimon_dense_motion.py), its
            // holds and jumps timed on purpose: easing it only laid two drawings over each other. In Nyamo's walk the
            // drawing after each hold came up as a 50 % double of two cats and of two paws, 6 refreshes per stride
            // (Kim 2026-12-03: "look at that blurred foot"). The pack is shown as drawn, as on the phone.
            unsigned steps = species ? 1 : refreshes_in(pace);
            if (steps > 1) {
                unsigned similar = drawing_similarity(shown.pixels, sprite.pixels, count);
                if (similar < TWEEN_CUT_SIMILAR) steps = 1;
                else if (similar < TWEEN_EASE_SIMILAR) steps = min(steps, 2u);
            }
            if (steps > 1) {
                CopyMemory(tween_from, shown.pixels, bytes);
                tween_steps = steps;
            }
        }
        tween_valid = TRUE;
        if (!tween_steps) {
            CopyMemory(shown.pixels, sprite.pixels, bytes);
            return TRUE;
        }
    } else if (!tween_steps) {
        return FALSE;
    }
    // The refresh a drawing arrives on is the first step; a late tick skips.
    step = refreshes_in(now - tween_at) + 1;
    if (step >= tween_steps) {
        tween_steps = 0;
        CopyMemory(shown.pixels, sprite.pixels, bytes);
        return TRUE;
    }
    weight = step * PIXEL_UNIT / tween_steps;
    for (i = 0; i < count; ++i) shown.pixels[i] = mix_pixels(tween_from[i], sprite.pixels[i], weight);
    return TRUE;
}

// A walk moves her 0.5 to 1.5 px a refresh, so whole-pixel window positions
// stepped 0, 1, 1, 2 px unevenly. While she walks, the window goes to the
// pixel at or left of / above her real position and the picture is drawn
// fx, fy (PIXEL_UNIT = one pixel) further right and down. Returns the canvas
// to present.
static const Canvas *place_subpixel(const Canvas *src, DWORD fx, DWORD fy)
{
    int x, y, w = src->size.cx, h = src->size.cy;
    const DWORD *in = src->pixels;
    DWORD *out = placed.pixels;
    if ((!fx && !fy) || !out) return src;
    for (y = 0; y < h; ++y) {
        const DWORD *row = in + (size_t)y * w, *above = y ? row - w : NULL;
        for (x = 0; x < w; ++x) {
            DWORD a = row[x], b = x ? row[x - 1] : 0;
            DWORD top = fx ? mix_pixels(a, b, fx) : a;
            if (fy) {
                DWORD c = above ? above[x] : 0, d = above && x ? above[x - 1] : 0;
                top = mix_pixels(top, fx ? mix_pixels(c, d, fx) : c, fy);
            }
            out[(size_t)y * w + x] = top;
        }
    }
    return &placed;
}

// While she walks and the window would go to the anchor: the pixel at or
// left of / above her real position, and the rest in PIXEL_UNIT steps.
static void walk_offset(POINT *at, DWORD *fx, DWORD *fy)
{
    double dx = walk_x - anchor.x, dy = walk_y - anchor.y;
    *fx = *fy = 0;
    if (pet_motion.state != PET_WALK || at->x != anchor.x || at->y != anchor.y ||
        walk_at.x != anchor.x || walk_at.y != anchor.y || fabs(dx) > 0.5 || fabs(dy) > 0.5)
        return;
    if (dx < 0) { --at->x; dx += 1.0; }
    if (dy < 0) { --at->y; dy += 1.0; }
    *fx = (DWORD)(dx * PIXEL_UNIT + 0.5);
    *fy = (DWORD)(dy * PIXEL_UNIT + 0.5);
    if (*fx >= PIXEL_UNIT) { *fx = 0; ++at->x; }
    if (*fy >= PIXEL_UNIT) { *fy = 0; ++at->y; }
}

// Hints freeze her: end a running ease on the drawing itself.
static void tween_settle(void)
{
    if (!tween_steps || !tween_valid) return;
    tween_steps = 0;
    CopyMemory(shown.pixels, sprite.pixels, (size_t)sprite.size.cx * sprite.size.cy * sizeof(DWORD));
    present(pet, place_subpixel(&shown, placed_x, placed_y), pet_at, painted_opacity);
}

// The size change (Kim 2026-12-03: "add effect on aimon size change"): her body grows or shrinks to the new size
// about her ground point with a small overshoot (ease-out-back) under a short white pulse. Growing redraws the cell
// at the new size first and starts the body at the size it showed inside it; shrinking plays inside the old, larger
// cell and redraws the cell at the new size once the body has reached it, so the body never leaves its window and
// the last frame of the effect is the first of the new cell. Animation off or off screen: the size changes at once.
#define RESIZE_FX_MS 460
#define RESIZE_WHITE_MS 320
#define RESIZE_WHITE 120          // the pulse's start (TmFrame.white, 0-255)
#define RESIZE_BACK 2.2           // ease-out-back constant: the body passes the target by about 15 % of the change
#define RESIZE_SCALE_MAX 1300     // a growing body's overshoot (at most 1090 for 60 -> 150 %), drawn about her feet
static void resize_pet(void);
static BOOL resize_fx_on;         // the effect is playing
static DWORD resize_fx_at;        // animation_now() when it started
static int resize_fx_from = 1000, resize_fx_to = 1000;   // the body's scale in 1/1000 of the cell, start and end
static int resize_fx_size;        // the [secretary] size it plays towards
static BOOL resize_fx_shrink;     // the cell is redrawn smaller when it ends

static double ease_out_back(double t)
{
    double u = t - 1.0;
    return 1.0 + (RESIZE_BACK + 1.0) * u * u * u + RESIZE_BACK * u * u;
}

// The body's scale now, in 1/1000 of the cell drawn now.
static int resize_fx_scale(DWORD now)
{
    DWORD t = now - resize_fx_at;
    if (!resize_fx_on || t >= RESIZE_FX_MS) return resize_fx_on ? resize_fx_to : 1000;
    return resize_fx_from + (int)((resize_fx_to - resize_fx_from) * ease_out_back(t / (double)RESIZE_FX_MS));
}

static void resize_fx_stop(void)
{
    resize_fx_on = resize_fx_shrink = FALSE;
    resize_fx_from = resize_fx_to = 1000;
}

// [secretary] size changed (secretary_config_changed): the cell, the window and the effect.
static void start_resize(void)
{
    DWORD now = animation_now();
    int want = g_cfg.secretary_size, cell = SECRETARY_SIZE_PCT(drawn_size), target = SECRETARY_SIZE_PCT(want);
    int shown = MulDiv(cell, resize_fx_scale(now), 1000);   // her size on screen now, in percent
    if (resize_fx_on && resize_fx_size == want) return;      // already on its way there
    if (!animate || offscreen || !pet || !IsWindowVisible(pet)) {
        resize_fx_stop();
        if (drawn_size != want) resize_pet();
        return;
    }
    if (target > cell) {   // larger than the cell drawn now: the cell grows first, the body from what showed
        resize_pet();
        if (drawn_size != want) { resize_fx_stop(); return; }   // could not draw it: no effect
        resize_fx_from = clamp(MulDiv(shown, 1000, target), 100, 1000);
        resize_fx_to = 1000;
        resize_fx_shrink = FALSE;
    } else {               // inside the cell drawn now; a smaller cell follows when the body is there
        resize_fx_from = clamp(MulDiv(shown, 1000, cell), 100, RESIZE_SCALE_MAX);
        resize_fx_to = MulDiv(target, 1000, cell);
        resize_fx_shrink = target < cell;
    }
    resize_fx_size = want;
    resize_fx_at = now;
    resize_fx_on = TRUE;
    app_log(L"secretary: size %d -> %d with the effect", drawn_size, want);
}

// frame(), before the core's step: the effect's time is up; a shrink redraws the cell at the new size now.
// The user is away after this long without input (locked or display off count at once); back on the first input.
#define AWAY_IDLE_MS (5 * 60 * 1000)

static void user_away_step(DWORD now)
{
    static DWORD checked;
    static BOOL away;
    LASTINPUTINFO lii;
    BOOL now_away;
    if (now - checked < 500) return;
    checked = now;
    ZeroMemory(&lii, sizeof(lii));
    lii.cbSize = sizeof(lii);
    now_away = input_session_away() || !input_screen_on() ||
               (GetLastInputInfo(&lii) && GetTickCount() - lii.dwTime >= AWAY_IDLE_MS);
    if (now_away == away) return;
    away = now_away;
    tm_core_user_away(pet_core, away);
    app_log(away ? L"tailmon: user away, she settles to sleep" : L"tailmon: user back, she wakes and greets");
}

static void resize_fx_finish(DWORD now)
{
    BOOL shrink = resize_fx_shrink;
    if (!resize_fx_on || now - resize_fx_at < RESIZE_FX_MS) return;
    resize_fx_stop();
    if (shrink && drawn_size != g_cfg.secretary_size) resize_pet();
}

// frame(): the effect's scale and white pulse over the core's frame (an evolving form keeps its own origin).
static void resize_fx_apply(TmFrame *tf, DWORD now)
{
    DWORD t = now - resize_fx_at;
    int k, cw = 0, ch = 0, gx = 0, gy = 0;
    if (!resize_fx_on) return;
    if (resize_fx_shrink && drawn_size == resize_fx_size) {   // a form swap drew the new cell already
        resize_fx_stop();
        return;
    }
    k = resize_fx_scale(now);
    if (tf->scale <= 0 || tf->scale == 1000) {
        tf->scale = 1000;
        if (tm_core_species_info(pet_core, &cw, &ch, &gx, &gy, NULL, NULL) && cw > 0 && ch > 0) {
            tf->scale_ox = clamp(gx * 1000 / cw, 0, 1000);
            tf->scale_oy = clamp(gy * 1000 / ch, 0, 1000);
        }
    }
    tf->scale = clamp(MulDiv(tf->scale, k, 1000), 1, RESIZE_SCALE_MAX);
    if (t < RESIZE_WHITE_MS) {
        int white = MulDiv(RESIZE_WHITE, (int)(RESIZE_WHITE_MS - t), RESIZE_WHITE_MS);
        if (white > tf->white) tf->white = white;
    }
}

// The device effects (docs/ANIMATION.md 6 and 7): the teleport and evolution light sheets (assets/effects/teleport,
// assets/effects/evolve), one strip each, drawn over her picture. The body is first faded, tinted toward a white
// silhouette (TmFrame.white, evolution and the size change) and scaled about her ground point (TmFrame.scale, the new
// form growing, the size change) into fx_canvas, so the window is presented at full opacity and the light stays
// bright while she fades under it.
static BOOL load_tailmon_sheet(const WCHAR *name, GpImage **sheet, IStream **backing);
typedef struct {
    const WCHAR *name;
    int frames;
    GpImage *sheet;
    IStream *backing;
    BOOL tried;
} FxSheet;
static FxSheet fx_sheets[2] = {{L"TELEPORT_FX", TM_TELEPORT_FX_FRAMES, NULL, NULL, FALSE},
                               {L"EVOLVE_FX", TM_EVOLVE_FX_FRAMES, NULL, NULL, FALSE}};
static Canvas fx_canvas, fx_body;
static int painted_fx = -1, painted_fx_sheet, painted_white, painted_scale = 1000;

static BOOL fx_needed(const TmFrame *tf)
{
    return tf->fx >= 0 || tf->white > 0 || (tf->scale > 0 && tf->scale != 1000);
}

static const Canvas *compose_effect(const Canvas *body, BYTE opacity, const TmFrame *tf)
{
    UINT sw = 0, sh = 0;
    int fw = 0, w = body->size.cx, h = body->size.cy;
    int white = tf->white < 0 ? 0 : tf->white > 255 ? 255 : tf->white;
    int scale = tf->scale > 0 && tf->scale <= RESIZE_SCALE_MAX ? tf->scale : 1000;
    size_t i, n = (size_t)w * h;
    FxSheet *fs = tf->fx >= 0 && tf->fx_sheet >= 0 && tf->fx_sheet < 2 ? &fx_sheets[tf->fx_sheet] : NULL;
    GpImage *sheet = NULL;
    Canvas *dst = &fx_canvas;
    if (fs && !fs->tried) {
        fs->tried = TRUE;
        if (!load_tailmon_sheet(fs->name, &fs->sheet, &fs->backing)) {
            fs->sheet = NULL;
            app_log(L"secretary: no %s effect sheet; the body effect only", fs->name);
        }
    }
    if (fs && fs->sheet && GdipGetImageWidth(fs->sheet, &sw) == Ok && GdipGetImageHeight(fs->sheet, &sh) == Ok &&
        tf->fx < fs->frames && (fw = (int)sw / fs->frames) > 0)
        sheet = fs->sheet;
    if (!sheet && !white && scale == 1000) return NULL;
    if ((fx_canvas.size.cx != w || fx_canvas.size.cy != h) && !make_canvas(&fx_canvas, w, h)) return NULL;
    if (scale != 1000) {
        if ((fx_body.size.cx != w || fx_body.size.cy != h) && !make_canvas(&fx_body, w, h)) return NULL;
        dst = &fx_body;
    }
    for (i = 0; i < n; ++i) {   // premultiplied: white = rgb toward alpha, then every channel scales with the fade
        DWORD p = body->pixels[i], a, r, g, b;
        if (!p || (opacity == 255 && !white)) { dst->pixels[i] = p; continue; }
        a = p >> 24; r = (p >> 16) & 255; g = (p >> 8) & 255; b = p & 255;
        if (white) {
            r += (a > r ? a - r : 0) * (DWORD)white / 255;
            g += (a > g ? a - g : 0) * (DWORD)white / 255;
            b += (a > b ? a - b : 0) * (DWORD)white / 255;
        }
        dst->pixels[i] = ((a * opacity / 255) << 24) | ((r * opacity / 255) << 16) | ((g * opacity / 255) << 8) |
                         (b * opacity / 255);
    }
    if (scale != 1000) {   // the new form grows, or her size changes, about her ground point (scale_ox, scale_oy)
        int ox = MulDiv(w, tf->scale_ox, 1000), oy = MulDiv(h, tf->scale_oy, 1000);
        int dw = MulDiv(w, scale, 1000), dh = MulDiv(h, scale, 1000);
        ZeroMemory(fx_canvas.pixels, n * sizeof(DWORD));
        if (GdipDrawImageRectRectI(fx_canvas.graphics, (GpImage *)fx_body.bitmap, ox - MulDiv(ox, scale, 1000),
                                   oy - MulDiv(oy, scale, 1000), dw, dh, 0, 0, w, h, UnitPixel, NULL, NULL,
                                   NULL) != Ok) return NULL;
    }
    // the cell's width, standing on its bottom edge (the ring of light on her ground)
    if (sheet && GdipDrawImageRectRectI(fx_canvas.graphics, sheet, 0, h - w, w, w, tf->fx * fw, 0, fw, (int)sh,
                                        UnitPixel, NULL, NULL, NULL) != Ok) return NULL;
    GdipFlush(fx_canvas.graphics, FlushIntentionSync);
    return &fx_canvas;
}

// ---- what is around her (aimon_aware.c reads the desktop on its own thread; this is the pet's side, in every frame):
// 전체 화면에서 숨기 (she teleports out while a full-screen window, a presentation or a screen share covers her, and
// back in when it is gone), 커서 피하기 (she teleports aside when the text caret comes within 100 px), 주변에 반응
// (music, a busy CPU, a finished download: the core's ambient mask and one happy hop) and 배고픔 (the account's word that
// she has not eaten for a day, mood only).
static TmCore *ambient_core;        // the core the ambient mask was last given to
static unsigned ambient_mask;
static BOOL hungry_flag;            // whoami says: a day without a meal (secretary_set_hungry)
static DWORD dodge_started, dodge_checked, dodge_last;
static POINT dodge_to;
static int dodge_seen;

static void dodge_cancel(void) { dodge_pending = FALSE; dodge_seen = 0; }

static void hide_step(void)
{
    POINT mid = {pet_at.x + sprite.size.cx / 2, pet_at.y + sprite.size.cy / 2};
    BOOL want = g_cfg.secretary_hidefs && aware_hide_wanted(&mid);
    if (want == aware_hidden) return;
    if (want) {
        if (pressed || dragging) return;   // put down first
        aware_hidden = TRUE;
        dodge_cancel();
        if (!presence_hidden) {
            secretary_dismiss();
            secretary_note_hide();
            tm_core_leave(pet_core);
            core_sync_view();
            app_log(L"aware: a full screen, a presentation or a screen share covers her: out");
        }
    } else {
        aware_hidden = FALSE;
        if (!presence_hidden) {
            tm_core_arrive(pet_core, -1);   // her teleport effect brings her back where she was
            core_sync_view();
            app_log(L"aware: uncovered: back");
        }
    }
}

static void ambient_step(BOOL visible)
{
    unsigned mask = 0;
    WCHAR name[128], path[MAX_PATH];
    if (g_cfg.secretary_aware) {
        if (aware_music()) mask |= TM_AMB_MUSIC;
        if (aware_tired()) mask |= TM_AMB_TIRED;
    }
    if (g_cfg.secretary_night) mask |= TM_AMB_NIGHT;   // 밤에는 졸려요: yawns only; never a colour tint (HISTORY section 6)
    if (g_cfg.secretary_hungry && hungry_flag) mask |= TM_AMB_HUNGRY;
    if (mask != ambient_mask || ambient_core != pet_core) {
        ambient_mask = mask;
        ambient_core = pet_core;
        tm_core_set_ambient(pet_core, mask);
    }
    // a finished download: one hop and a card with 열기 (only while she is there to show it)
    if (aware_take_download(name, 128, path, MAX_PATH) && g_cfg.secretary_aware && visible && !presence_hidden && !aware_hidden && !opened) {
        SecretaryCard card;
        ZeroMemory(&card, sizeof(card));
        card.kind = SECRETARY_CARD_DOWNLOAD;
        lstrcpynW(card.when, TX(T_AW_DL_DONE), 24);
        lstrcpynW(card.title, name, 128);
        if (wcslen(name) > 44) { card.title[43] = 0x2026; card.title[44] = 0; }
        lstrcpynW(card.button, TX(T_AW_DL_OPEN), 16);
        tm_core_cheer(pet_core);
        secretary_card_show(&card);
    }
}

// 커서 피하기: at most 4 looks a second; the caret has to be near her on two looks in a row, and she moves at most once
// in 6 s. The teleport is the brain's own (tm_core_leave / tm_core_arrive, as for a walk to the next screen).
static void dodge_step(DWORD now, BOOL visible)
{
    RECT caret, box;
    POINT shift;
    if (dodge_pending) {
        if (!visible && now - dodge_started >= TM_TELEPORT_FX_MS) {
            dodge_pending = FALSE;
            dodge_last = now;
            anchor.x = dodge_to.x;
            anchor.y = dodge_to.y;
            clamp_anchor();
            home = anchor;
            tm_core_set_position(pet_core, anchor.x, anchor.y);
            if (!aware_hidden && !presence_hidden) tm_core_arrive(pet_core, -1);
            moved = TRUE;
            store_position();
        }
        return;
    }
    if (!g_cfg.secretary_dodge || !visible || presence_hidden || aware_hidden || pressed || dragging || opened || cross_pending ||
        swap_pending || hint_is_open() || touch_press || tm_core_morphing(pet_core) || note_on)
        return;
    if (now - dodge_checked < 250 || now - dodge_last < 6000) return;
    dodge_checked = now;
    if (!aware_caret(&caret)) { dodge_seen = 0; return; }
    ensure_measured();
    box = (RECT){pet_at.x + sprite_bounds.left, pet_at.y + sprite_bounds.top, pet_at.x + sprite_bounds.right, pet_at.y + sprite_bounds.bottom};
    if (!aware_dodge_target(&box, &caret, px(100), &work, px(10), &shift)) { dodge_seen = 0; return; }
    if (++dodge_seen < 2) return;
    dodge_seen = 0;
    dodge_to = (POINT){anchor.x + shift.x, anchor.y + shift.y};
    dodge_pending = TRUE;
    dodge_started = now;
    tm_core_leave(pet_core);
    core_sync_view();
}

// 배고픔 (aimon_net.c, from whoami): the mood while she has not eaten for a day, and one line a day ("배고파요… 밥을 주세요")
// while she is on screen
void secretary_set_hungry(BOOL hungry)
{
    DWORD last = 0, bytes = sizeof(last), today = (DWORD)(time(NULL) / 86400);
    HKEY key;
    hungry_flag = hungry != 0;
    if (!hungry || !g_cfg.secretary_hungry || !pet_core || presence_hidden || aware_hidden || offscreen || opened) return;
    if (read_registry(HKEY_CURRENT_USER, POSITION_KEY, L"HungrySaid", REG_DWORD, &last, &bytes) && last == today) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, POSITION_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(key, L"HungrySaid", 0, REG_DWORD, (BYTE *)&today, sizeof(today));
        RegCloseKey(key);
    }
    secretary_note_show(TX(T_AW_HUNGRY), TX(T_AW_HUNGRY2), SECRETARY_NOTE_MS);
}

static void frame(void)
{
    DWORD now = animation_now();
    POINT pointer = {INT_MIN / 2, INT_MIN / 2}, at;
    BYTE opacity = 255;
    BOOL hints = hint_is_open();
    BOOL pinned;
    PoseCue cue;
    TmFrame tf;
    ZeroMemory(&cue, sizeof(cue));
    int pose_key = 0;
    BOOL can_route = !presence_hidden && input_mouse_hook_active(), changed = painted_pose != 0;
    const Canvas *out = &sprite;

    if (touch_press) {
        // a finger: WM_POINTERUPDATE / WM_POINTERUP move and release her
    } else if (GetCursorPos(&pointer) && pressed) {
        if (routed_press && can_route) {
            if (InterlockedCompareExchange(&routed_left_down, 0, 0))
                move_from_press(pointer);
        } else if (!routed_press && (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
            move_from_press(pointer);
        else
            release_pet(pointer);
    }
    if (can_route != route_mouse) {
        route_mouse = can_route;
        if (route_mouse) {
            if (!offscreen && painted_pose >= 0) publish_hit_map();
        } else {
            clear_hit_map();
        }
    }
    {
        BOOL pass = can_route && !pressed &&
                    (LONG)(InterlockedCompareExchange(&wheel_until, 0, 0) - (LONG)GetTickCount()) > 0;
        LONG style = GetWindowLongW(pet, GWL_EXSTYLE);
        if (pass != ((style & WS_EX_TRANSPARENT) != 0))
            SetWindowLongW(pet, GWL_EXSTYLE, pass ? style | WS_EX_TRANSPARENT : style & ~WS_EX_TRANSPARENT);
        InterlockedExchange(&pet_passing, pass);
    }
    if (pending_slot >= 0 && (!bubble_motion || now - bubble_tick >= BUBBLE_CLOSE_MS)) {
        int slot = pending_slot;
        pending_slot = -1;
        ShowWindow(bubble, SW_HIDE);
        start_shortcut(slot, now);
    }
    finish_launch(now);
    render_bubble(now);
    render_note(now);
    if (!hints) keep_above_foreign_topmost();

    /* One per-refresh brain step; it reads the pointer, work area and clock
     * from the platform callbacks and returns the window position and picture. */
    {
        LONG pending = InterlockedExchange(&core_pending_command, 0);
        LONG posted = InterlockedCompareExchange(&core_pending_tick, 0, 0);
        if (pending) tm_core_command(pet_core, (int)pending, (uint32_t)posted);
    }
    resize_fx_finish(now);
    swap_step();
    user_away_step(now);
    hide_step();
    ZeroMemory(&tf, sizeof(tf));
    tf.frame2 = -1;
    tm_core_tick(pet_core, &tf);
    ambient_step(tf.visible);
    dodge_step(now, tf.visible);
    monitor_step(now, tf.visible);
    core_sync_view();
    // Off screen while another device holds her: the window stays hidden.
    if (!tf.visible) {
        if (IsWindowVisible(pet)) {
            ShowWindow(pet, SW_HIDE);
            app_log(L"tailmon: off screen");
        }
        if (!offscreen) {
            offscreen = TRUE;
            if (presence_hidden) tailmon_presence_offscreen();   // the next holder may show her now
        }
        return;
    }
    if (offscreen) painted_opacity = tf.opacity ? 0 : 255;   // present and publish the hit map again on the first visible frame
    offscreen = FALSE;
    if (!IsWindowVisible(pet)) ShowWindow(pet, SW_SHOWNOACTIVATE);

    pinned = tf.pinned;
    if (pinned && (!hint_animate || !animate)) {
        // Frozen under the hints: resume from the same drawing afterwards.
        tween_settle();
        return;
    }
    at = pinned ? pet_at : (pressed && !dragging && !touch_press ? press_at : anchor);
    if (use_atlas && species) {
        pose_key = (int)tf.frame | (tf.mirrored ? 0x40000000 : 0);
    } else if (use_atlas) {
        TmCue *c = &tf.cue;
        if (!pose_pixels) return;
        cue.pose = c->pose; cue.duration = c->duration; cue.next = c->next;
        cue.phase = c->phase; cue.routine = c->routine;
        pose_key = tf.key;
    } else if (animate && !pressed && !opened) {
        if (!moved) at.x += (int)(px(6) * sin((now - born) / 1450.0));
        at.y -= (int)(px(4) * (1.0 + sin((now - born) / 540.0)));
        if (now - born < 320) opacity = (BYTE)(80 + (now - born) * 175 / 320);
        if (now - pulse < 290) at.y -= (int)(px(10) * sin((now - pulse) * 3.14159 / 290.0));
    }
    if (dragging && !use_atlas) opacity = 218;
    if (use_atlas && species) {
        SecretaryMotion one = {tf.frame, 1, FALSE, tf.mirrored != 0};
        changed = painted_pose != pose_key && secretary_motion_paint(one, 0, sprite.pixels);
        if (changed) measured = FALSE;
    } else if (use_atlas && (painted_pose != pose_key || blend_ms || cue.next >= 0 || cue.routine || sample_to >= 0))
        changed = paint_atlas_pose(cue, pose_key, now, pinned);
    else if (use_atlas)
        changed = FALSE;
    painted_pose = pose_key;
    if (use_atlas && animate && g_cfg.secretary_smooth && tween_ready()) {
        DWORD fx = 0, fy = 0;
        changed = tween_step(changed, now);
        out = &shown;
        if (!pinned && !pressed) walk_offset(&at, &fx, &fy);
        if (changed || fx != placed_x || fy != placed_y) {
            out = place_subpixel(&shown, fx, fy);
            placed_x = fx;
            placed_y = fy;
            changed = TRUE;
        } else if (fx || fy) {
            out = &placed;
        }
    } else if (tween_valid) {
        tween_free();
        changed = TRUE;
    }
    opacity = (BYTE)((opacity * tf.opacity + 127) / 255);
    resize_fx_apply(&tf, now);
    if (!changed && painted_opacity == opacity && painted_fx == tf.fx && painted_fx_sheet == tf.fx_sheet &&
        painted_white == tf.white && painted_scale == tf.scale && pet_at.x == at.x && pet_at.y == at.y) return;
    painted_opacity = opacity;
    painted_fx = tf.fx;
    painted_fx_sheet = tf.fx_sheet;
    painted_white = tf.white;
    painted_scale = tf.scale;
    // An open bubble stays beside her while a walk brakes to its stride seam (she starts nothing new while it is
    // open: tailmon_core.c bubble_open; Kim 2026-12-02: "bubble appearing on different position seems weird").
    if (opened && (at.x != pet_at.x || at.y != pet_at.y)) {
        bubble_at.x += at.x - pet_at.x;
        bubble_at.y += at.y - pet_at.y;
    }
    pet_at = at;
    // The core starts a drag from here (press_at) and tests hover here; never fed, it kept the
    // spot of her last drop, so grabbing her where she had walked to (and slept) jumped her back.
    tm_core_set_pet_at(pet_core, at.x, at.y);
    InterlockedExchange(&pet_box[0], at.x);
    InterlockedExchange(&pet_box[1], at.y);
    InterlockedExchange(&pet_box[2], at.x + out->size.cx);
    InterlockedExchange(&pet_box[3], at.y + out->size.cy);
    {
        const Canvas *lit = fx_needed(&tf) ? compose_effect(out, opacity, &tf) : NULL;
        if ((lit ? present(pet, lit, pet_at, 255) : present(pet, out, pet_at, opacity)) && route_mouse)
            publish_hit_map();
    }
}

void secretary_hint_reaction(void)
{
    int leading[POSES_PER_SHEET * 2], count, i;
    if (!pet || hint_is_open() || !pet_core) return;
    ensure_measured();
    count = tm_core_hint_begin(pet_core, (int32_t *)leading, (int)(sizeof(leading) / sizeof(leading[0])));
    core_sync_view();
    /* The hint sheet must be the click target through every frame it shows. */
    if (hint_animate) {
        int hit_x = click_pixel.x, hit_y = click_pixel.y;
        (void)i;
        if (!species && stable_clip_hit(pose_key_for(hint_sleeping ? REST_FIRST : ATTENTION_FIRST),
                            hint_sleeping ? 8 : 16, leading, count, &(POINT){hit_x, hit_y}))
            tm_core_hint_hit(pet_core, hit_x, hit_y, 1);
        else
            tm_core_hint_hit(pet_core, click_pixel.x, click_pixel.y, 1);
    }
    core_sync_view();
}
BOOL secretary_farewell(void)
{
    if (!pet || !animate || !use_atlas || !g_cfg.secretary_react || input_is_locked() || sleepy_state())
        return FALSE;
    if (saying_goodbye) return TRUE;
    if (!tm_core_farewell(pet_core)) return FALSE;
    if (!SetTimer(g_main_wnd, SECRETARY_FAREWELL_TIMER, 590, NULL)) return FALSE;
    core_sync_view();
    hint_close();
    secretary_dismiss();
    pressed = dragging = FALSE;
    if (GetCapture() == pet) ReleaseCapture();
    pending_slot = -1;
    launch.exe = NULL;
    uia_cancel_browser_tab();
    last_hint = animation_now() - 400;
    frame();
    return TRUE;
}
static void update_animation(void)
{
    BOOL previous = animate;
    animate = g_cfg.secretary_animate != 0;
    if (g_cfg.secretary_animate < 0)
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    if (pet && animate != previous) start_frame_timer();
}

// ---- the bubble's list: focus, scrolling, clicks (client pixels in, 96-dpi pixels inside)

// Scroll the list so row `item` is wholly in view.
static void reveal_row(int item)
{
    int top = ROW_PITCH * item, view = list_height();
    if (item < 0 || item >= row_count) return;
    if (top < list_goal) list_goal = top;
    else if (top + 33 > list_goal + view) list_goal = top + 33 - view;
    list_goal = list_clamp(list_goal);
}

static void bubble_redraw(void)
{
    draw_bubble();
    render_bubble(animation_now());
}

// The items the keys walk: all of them, or, while a row's inline menu is open, its three buttons.
static int nav_first(void) { return row_menu >= 0 ? rm_base() : 0; }
static int nav_count(void) { return row_menu >= 0 ? 3 : row_count + quick_n() + action_count; }

// A key moved the focus: the ring shows and the mouse's highlight gives way until the mouse moves again.
static void focus_to(int item)
{
    focus_item = item;
    focus_visible = TRUE;
    hover_item = -1;
    armed_key = 0;
    reveal_row(item);
    relight();
    bubble_redraw();
}

// Over the rows' column, inside the list's window (px of the bubble's client).
static BOOL list_at(int x, int y)
{
    POINT p = {MulDiv(x, 96, (int)dpi), MulDiv(y, 96, (int)dpi)};
    return row_count && p.x >= ITEM_X && p.x < ITEM_X + ITEM_W && p.y >= LIST_Y && p.y < LIST_Y + list_height();
}

// The item at a point of the bubble's client (px): a row, row_count + a button, or -1 (a gap, the header).
static int bubble_item_at(int x, int y)
{
    POINT p = {MulDiv(x, 96, (int)dpi), MulDiv(y, 96, (int)dpi)};
    int i;
    for (i = 0; i < action_count; ++i) {
        RECT box = action_rect(i);
        if (PtInRect(&box, p)) return act_base() + i;
    }
    for (i = 0; i < quick_n(); ++i) {
        RECT box = quick_rect(i);
        if (PtInRect(&box, p)) return quick_base() + i;
    }
    if (undo_until) {
        RECT box = undo_rect();
        if (PtInRect(&box, p)) return undo_item();
    }
    if (list_at(x, y)) {
        int at = p.y - LIST_Y + list_off, index = at / ROW_PITCH;
        if (index >= 0 && index < row_count && at % ROW_PITCH < ROW_H) {
            if (index == row_menu) {   // the inline menu's three buttons; its gaps are nothing
                for (i = 0; i < 3; ++i) {
                    RECT box = rm_rect(index, i);
                    if (PtInRect(&box, p)) return rm_base() + i;
                }
                return -1;
            }
            return index;
        }
    }
    return -1;
}

// Click hints (Alt+F) on the open bubble: UI Automation skips this process, so the bubble hands over what it shows, in
// the order it is drawn (rows, the open row's menu, the quick settings, the buttons, 실행 취소), every box clipped to the
// list's window and the monitor. The same boxes are what a click hits (bubble_item_at).
static int bubble_targets(const RECT *monitor, ClickTarget *out, int room)
{
    int n = 0, i, k, list_top = LIST_Y, list_bottom = LIST_Y + list_slots * ROW_PITCH;
    RECT box[80];
    int boxes = 0;
    if (!opened || !bubble || !IsWindowVisible(bubble)) return 0;
    for (i = 0; i < row_count && boxes < 70; ++i) {
        RECT r = row_rect(i);
        if (r.top < list_top || r.bottom > list_bottom) continue;   // scrolled out of the list's window
        if (i == row_menu) {
            for (k = 0; k < 3; ++k) box[boxes++] = rm_rect(i, k);
        } else {
            box[boxes++] = r;
        }
    }
    for (i = 0; i < quick_n() && boxes < 78; ++i) box[boxes++] = quick_rect(i);
    for (i = 0; i < action_count && boxes < 79; ++i) box[boxes++] = action_rect(i);
    if (undo_until && boxes < 80) box[boxes++] = undo_rect();
    for (i = 0; i < boxes && n < room; ++i) {
        RECT r = {bubble_at.x + px(box[i].left), bubble_at.y + px(box[i].top),
                  bubble_at.x + px(box[i].right), bubble_at.y + px(box[i].bottom)};
        if (!IntersectRect(&out[n].rc, &r, monitor)) continue;
        out[n].click.x = (out[n].rc.left + out[n].rc.right) / 2;
        out[n].click.y = (out[n].rc.top + out[n].rc.bottom) / 2;
        ++n;
    }
    return n;
}

// The list's speed while a finger or the mouse drags it, for the glide after a flick (96-dpi px per 16 ms).
static int list_speed;
static DWORD list_moved_at;

static void hold_cancel(void);

static void list_press(int x, int y, BOOL finger, UINT32 id)
{
    list_down = TRUE;
    list_drag = FALSE;
    list_touch = finger;
    list_touch_id = id;
    list_from = (POINT){x, y};
    list_from_off = list_off;
    list_speed = 0;
    list_moved_at = animation_now();
}

// The list follows a finger or the mouse once it has moved a few pixels; what it moved is not a click.
static void list_move(int y)
{
    int was = list_off;
    DWORD now = animation_now(), dt = now - list_moved_at;
    if (!list_down || list_max() <= 0) return;
    if (!list_drag) {
        if (abs(y - list_from.y) < px(6)) return;
        list_drag = TRUE;
        hold_cancel();
        list_from.y = y;
        list_from_off = list_off;
        press_in = FALSE;   // a drag is not a tap: the row it started on lets go
    }
    list_goal = list_off = list_clamp(list_from_off + MulDiv(list_from.y - y, 96, (int)dpi));
    if (dt > 0) list_speed = (list_speed + (list_off - was) * 16 / (int)(dt < 64 ? dt : 64)) / 2;
    list_moved_at = now;
    bubble_redraw();
}

// TRUE when the press was a drag of the list (so it is not a click). A flick glides on.
static BOOL list_release(void)
{
    BOOL drag = list_drag;
    if (drag && bubble_motion && animation_now() - list_moved_at < 90 && abs(list_speed) >= 3)
        list_goal = list_clamp(list_off + list_speed * 9);
    list_down = list_drag = list_touch = FALSE;
    return drag;
}

// ---- a row's inline menu (right-click, 500 ms hold, the menu key): 편집, 고정, 삭제 and then 실행 취소
#define HOLD_TIMER 77
#define HOLD_MS 500
static int hold_item = -1;
static BOOL hold_fired;   // the hold opened the menu: the release that follows is not a click

static void hold_cancel(void)
{
    if (hold_item >= 0) KillTimer(bubble, HOLD_TIMER);
    hold_item = -1;
}

static void hold_begin(int item)
{
    hold_cancel();
    if (item < 0 || item >= row_count || row_menu >= 0) return;
    hold_item = item;
    SetTimer(bubble, HOLD_TIMER, HOLD_MS, NULL);
}

static void open_row_menu(int item, BOOL keyboard)
{
    if (!opened || item < 0 || item >= row_count) return;
    hold_cancel();
    row_menu = item;
    press_item = -1;
    press_in = FALSE;
    list_down = list_drag = FALSE;
    reveal_row(item);
    focus_item = rm_base();   // the keys start at 편집
    focus_visible = keyboard;
    hover_item = -1;
    bubble_sound(TONE_TAP);
    relight();
    bubble_redraw();
}

// The editor's number for a slot: its place among the shortcuts (the web page lists them without gaps).
static int editor_position(int slot)
{
    int i, n = 0;
    for (i = 0; i <= slot && i < SECRETARY_SLOTS; ++i)
        if (g_cfg.secretary_shortcuts[i].target[0]) ++n;
    return n;
}

static void write_done(void)
{
    bubble_writes = TRUE;
    app_config_written();
    bubble_writes = FALSE;
}

static char undo_link[12];   // the account's shortcut a 삭제 moved to the trash (zlinks.c), for 실행 취소; "" for a numbered slot

static void delete_slot(int slot)
{
    SecretaryShortcut empty;
    ZeroMemory(&empty, sizeof(empty));
    undo_link[0] = 0;
    if (row_extra(slot)) {   // the account's other shortcuts: the trash of the list (30 days), every device hears of it
        if (!zlinks_delete(slot - SECRETARY_SLOTS, undo_link, sizeof(undo_link))) {
            tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_DEL_FAIL));
            return;
        }
        undo_slot = slot;
        --base_count;
        undo_until = animation_now() + 8000;
        row_menu = -1;
        build_rows();
        list_goal = list_clamp(list_goal);
        list_off = list_clamp(list_off);
        focus_item = 0;
        hover_item = -1;
        relight();
        bubble_redraw();
        return;
    }
    undo_entry = g_cfg.secretary_shortcuts[slot];
    undo_slot = slot;
    undo_pin = slotmeta_pinned(slot);
    undo_uses = slotmeta_uses(slot);
    if (!secretary_save_setting(slot, &empty, 0)) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_DEL_FAIL));
        return;
    }
    slotmeta_set(slot, FALSE, 0);
    write_done();
    --base_count;
    undo_until = animation_now() + 8000;
    row_menu = -1;
    build_rows();
    list_goal = list_clamp(list_goal);
    list_off = list_clamp(list_off);
    focus_item = 0;
    hover_item = -1;
    relight();
    bubble_redraw();
}

static void undo_delete(void)
{
    if (undo_slot < 0 || !undo_until) return;
    if (undo_link[0]) {   // it comes back with the next read of the list
        zlinks_restore(undo_link);
        undo_link[0] = 0;
        undo_until = 0;
        undo_slot = -1;
        return;
    }
    if (!g_cfg.secretary_shortcuts[undo_slot].target[0] && secretary_save_setting(undo_slot, &undo_entry, 0)) {
        slotmeta_set(undo_slot, undo_pin, undo_uses);
        write_done();
        ++base_count;
    }
    undo_until = 0;
    undo_slot = -1;
    build_rows();
    hover_item = -1;
    relight();
    bubble_redraw();
}

// ---- reordering by drag (Kim 2026-12-08: "let me change 바로가기 menus sequence with drag on aimon bubble chat directly"):
// a row pressed with the mouse and moved (a finger or a pen: held half a second, then moved; the hold's menu gives way)
// is carried; the others slide aside, the list scrolls at its edges, and where it is let go it stays, on every device.
// Pinned rows move among the pinned ones and the others among the others (the list is pinned first); with a filter typed
// rows do not move (the mouse scrolls the list as before). Esc or a lost capture puts it back; Alt+Up / Alt+Down move the
// row with the keyboard focus. The web editor (모듈 → 바로가기) and the phone's bubble reorder the same slots.

// The plan of a move: from[] gets, for every slot, the slot whose shortcut goes there when `slot` moves to just before
// `target` (after it with `after`). The filled slots stay the filled ones (the keys 1-9 go on naming places), the shortcuts
// between the two shift by one place and every other one stays. FALSE when nothing would move. The phone's
// ShortcutsActivity.move is the same.
static BOOL slot_move_plan(const BOOL *filled, int slot, int target, BOOL after, int *from)
{
    int occ[SECRETARY_SLOTS], seq[SECRETARY_SLOTS], n = 0, k = 0, i;
    BOOL moved = FALSE;
    for (i = 0; i < SECRETARY_SLOTS; ++i) from[i] = i;
    if (slot < 0 || slot >= SECRETARY_SLOTS || target < 0 || target >= SECRETARY_SLOTS || slot == target ||
        !filled[slot] || !filled[target])
        return FALSE;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (filled[i]) occ[n++] = i;
    for (i = 0; i < n; ++i) {
        if (occ[i] == slot) continue;
        if (occ[i] == target && !after) seq[k++] = slot;
        seq[k++] = occ[i];
        if (occ[i] == target && after) seq[k++] = slot;
    }
    for (i = 0; i < n; ++i) {
        from[occ[i]] = seq[i];
        if (seq[i] != occ[i]) moved = TRUE;
    }
    return moved;
}

// Moves a shortcut there (slot_move_plan): every slot saved in one write, its pin and use count with it; the account gets it
// through the next sync (zsync.c, slot by slot like any edit), so every PC and phone shows the new order.
static BOOL move_slot(int slot, int target, BOOL after)
{
    BOOL filled[SECRETARY_SLOTS];
    int from[SECRETARY_SLOTS], i, was = selected;
    SecretaryShortcut *next;
    for (i = 0; i < SECRETARY_SLOTS; ++i) filled[i] = g_cfg.secretary_shortcuts[i].target[0] != 0;
    if (!slot_move_plan(filled, slot, target, after, from)) return FALSE;
    next = (SecretaryShortcut *)malloc(SECRETARY_SLOTS * sizeof(*next));   // 130 KB: never on the stack
    if (!next) return FALSE;
    for (i = 0; i < SECRETARY_SLOTS; ++i) next[i] = g_cfg.secretary_shortcuts[from[i]];
    if (!secretary_save_slots(next)) {
        free(next);
        tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_SAVE_FAIL));
        return FALSE;
    }
    slotmeta_reorder(from);
    CopyMemory(g_cfg.secretary_shortcuts, next, SECRETARY_SLOTS * sizeof(*next));   // the rows now; the reload says the same
    free(next);
    for (i = 0; i < SECRETARY_SLOTS && was >= 0; ++i)
        if (from[i] == was) selected = i;
    write_done();   // reloads (the bubble stays open: bubble_writes) and the sync goes out
    return TRUE;
}

// The link a row stands for (an extra row's own, a numbered slot's matched one); -1 when it has none (signed out, the list not read).
static int row_link(int s) { return row_extra(s) ? s - SECRETARY_SLOTS : slot_link[s]; }

static BOOL same_group(int a, int b)
{
    return row_key[a].pin == row_key[b].pin && row_key[a].frank == row_key[b].frank;
}

// The rows a row can land among: the run of rows with the same pin and the same folder. They move by their links when every
// one has one; else, when they are all numbered slots (no account's list: signed out), by the slots' texts; else not at all.
static void move_group(int item, int *lo, int *hi)
{
    int i;
    BOOL linked = TRUE, slots = TRUE;
    *lo = *hi = item;
    while (*lo > 0 && same_group(rows[*lo - 1], rows[item])) --*lo;
    while (*hi < row_count - 1 && same_group(rows[*hi + 1], rows[item])) ++*hi;
    for (i = *lo; i <= *hi; ++i) {
        if (row_link(rows[i]) < 0) linked = FALSE;
        if (row_extra(rows[i])) slots = FALSE;
    }
    if (!linked && !slots) *lo = *hi = item;
}

// The id of the link a row stands for ("" when none).
static void row_link_id(int s, char *out)
{
    const ZLink *z = row_link(s) >= 0 ? zlinks_at(row_link(s)) : NULL;
    snprintf(out, 12, "%s", z ? z->id : "");
}

// The row `item` of rows[] takes the place of rows[to] (the rows between slide by one), among the rows of its group: the
// account's link is dragged (zlinks_move: just after the row now before it, and its `ord` at once between the two it lands
// among, so the list is right before the server answers; every device reads the same), or, with no links, the slots swap
// their texts (move_slot). FALSE when nothing moved.
static BOOL move_row(int item, int to)
{
    int lo, hi, seq[ROW_MAX], m = 0, p, i, li;
    const ZLink *prev = NULL, *next = NULL;
    double ord;
    move_group(item, &lo, &hi);
    if (item < lo || item > hi || to < lo || to > hi || to == item) return FALSE;
    li = row_link(rows[item]);
    for (i = lo; i <= hi; ++i)
        if (row_link(rows[i]) < 0) li = -1;
    if (li < 0) return move_slot(rows[item], rows[to], to > item);
    for (i = lo; i <= hi; ++i)
        if (i != item) seq[m++] = rows[i];
    p = to - lo;   // the carried row goes in front of seq[p]
    if (p > 0) prev = zlinks_at(row_link(seq[p - 1]));
    if (p < m) next = zlinks_at(row_link(seq[p]));
    ord = prev && next ? (prev->ord + next->ord) / 2 : prev ? prev->ord + 1 : next ? next->ord - 1 : 0;
    return zlinks_move(li, prev ? prev->id : "", ord);
}

// A row can move: the whole list shows (nothing typed or being composed) and another row is pinned as it is.
static BOOL move_can(int item)
{
    int lo, hi;
    if (!opened || item < 0 || item >= row_count || filter_len || comp[0] || row_count != base_count) return FALSE;
    move_group(item, &lo, &hi);
    return hi > lo;
}

static void move_reset(void)
{
    int i;
    move_item = move_pending = -1;
    for (i = 0; i < ROW_MAX; ++i) row_shift[i] = 0;
}

// The pointer at y (client px): the carried row follows it inside its group and would land on the row under its middle.
static void move_track(int y)
{
    int at = MulDiv(y, 96, (int)dpi) - LIST_Y + list_off - move_grab, lo = ROW_PITCH * move_lo, hi = ROW_PITCH * move_hi;
    move_ypx = y;
    move_top = at < lo ? lo : at > hi ? hi : at;
    move_to = clamp((move_top + ROW_PITCH / 2) / ROW_PITCH, move_lo, move_hi);
}

// The pending row is carried from here on (the pointer is at y, client px).
static void move_begin(int y)
{
    int item = move_pending;
    if (!move_can(item)) {
        move_pending = -1;
        return;
    }
    hold_cancel();
    row_menu = -1;   // the hold's menu gives way to the carry
    move_pending = -1;
    move_item = move_to = item;
    if (!row_extra(rows[item])) move_what = g_cfg.secretary_shortcuts[rows[item]];
    row_link_id(rows[item], move_link);
    move_group(item, &move_lo, &move_hi);
    move_grab = clamp(MulDiv(move_from.y, 96, (int)dpi) - LIST_Y + list_off - ROW_PITCH * item, 0, ROW_H);
    press_item = hover_item = -1;
    press_in = FALSE;
    list_down = list_drag = list_touch = FALSE;   // the list no longer follows the pointer
    focus_item = item;
    if (!move_ptr) SetCursor(LoadCursorW(NULL, IDC_SIZENS));   // the mouse is captured: it keeps this cursor
    move_track(y);
    relight();
    bubble_redraw();
}

// A pointer moved (client px): a pending row is carried once it went 6 px; a carried one follows.
static BOOL move_pointer(int x, int y)
{
    if (move_item >= 0) {
        move_track(y);
        bubble_redraw();
        return TRUE;
    }
    if (move_pending < 0) return FALSE;
    if (abs(x - move_from.x) < px(6) && abs(y - move_from.y) < px(6)) return FALSE;
    move_begin(y);
    return move_item >= 0;
}

// Let go: with `keep` it takes the place it is over (saved for every device), else it goes back; it settles from where it
// was let go.
static void move_drop(BOOL keep)
{
    int item = move_item, to = move_to, top = move_top, i;
    move_pending = -1;
    if (item < 0) return;
    move_item = -1;
    if (keep && item < row_count && to < row_count) {   // another device moved it meanwhile: back
        char now[12];
        row_link_id(rows[item], now);
        keep = move_link[0] ? strcmp(now, move_link) == 0
                            : !row_extra(rows[item]) && wcscmp(g_cfg.secretary_shortcuts[rows[item]].target, move_what.target) == 0 &&
                              wcscmp(g_cfg.secretary_shortcuts[rows[item]].label, move_what.label) == 0;
    } else {
        keep = FALSE;
    }
    if (keep && to != item && move_row(item, to)) {
        build_rows();
        for (i = 0; i < ROW_MAX; ++i) row_shift[i] = 0;   // the others are already where they slid to
        row_shift[to] = top - ROW_PITCH * to;
        focus_item = to;
    } else {
        row_shift[item] = top - ROW_PITCH * item;   // back to its place; the others slide back
        focus_item = item;
    }
    if (!bubble_motion)
        for (i = 0; i < ROW_MAX; ++i) row_shift[i] = 0;
    hover_item = -1;
    bubble_hover_at(bubble_mouse);
    relight();
    bubble_redraw();
}

// Every frame while something moves: near the list's edges a carried row scrolls it; the rows ease to where they belong.
static BOOL move_tick(void)
{
    BOOL moving = FALSE;
    int i;
    if (move_item >= 0 && list_max() > 0) {
        int y = MulDiv(move_ypx, 96, (int)dpi) - LIST_Y, view = list_height(), edge = 24, v = 0;
        if (y < edge) v = y - edge;
        else if (y > view - edge) v = y - (view - edge);
        if (v) {
            int step = clamp(v * 8 / edge, -8, 8), was = list_off;
            if (!step) step = v > 0 ? 1 : -1;
            list_off = list_goal = list_clamp(list_off + step);
            if (list_off != was) {
                move_track(move_ypx);
                moving = TRUE;
            }
        }
    }
    for (i = 0; i < row_count && i < ROW_MAX; ++i) {
        double want = 0, d;
        if (i == move_item) continue;
        if (move_item >= 0 && i > move_item && i <= move_to) want = -ROW_PITCH;
        else if (move_item >= 0 && i < move_item && i >= move_to) want = ROW_PITCH;
        d = want - row_shift[i];
        if (d == 0) continue;
        row_shift[i] = bubble_motion && (d > 0.5 || d < -0.5) ? row_shift[i] + d * 0.28 : want;
        moving = TRUE;
    }
    return moving;
}

// Alt+Up / Alt+Down: the row with the keyboard focus one place up or down among the rows pinned as it is.
static void move_by_key(int step)
{
    int item = focus_item, to = item + step, lo, hi;
    if (move_item >= 0 || row_menu >= 0 || !move_can(item)) return;
    move_group(item, &lo, &hi);
    if (to < lo || to > hi || !move_row(item, to)) return;
    build_rows();
    row_shift[to] = ROW_PITCH * (item - to);   // the two trade places, eased
    row_shift[item] = ROW_PITCH * (to - item);
    if (!bubble_motion) row_shift[to] = row_shift[item] = 0;
    focus_to(to);
}

// ---------------------------------------------------------------------------
// Moving a button by drag (bmove_*, the state at the top): the buttons of 말풍선 구성 before 아이몬 메뉴 and 아이몬 종료.

static int bmove_count(void) { return action_count - 2; }   // the buttons that move (the last two never do)

static BOOL bmove_can(int i)
{
    return opened && i >= 0 && i < bmove_count() && bmove_count() >= 2 && move_item < 0 && row_menu < 0;
}

static const WCHAR *bubble_item_id(int kind)
{
    int i;
    for (i = 0; i < BUBBLE_ITEMS; ++i)
        if (bubble_items[i].kind == kind) return bubble_items[i].id;
    return NULL;
}

// The layout written out in full: every button in order (hidden ones with '-', letters as `id:k`), then `-quick` and `web:k`.
static BOOL bubble_layout_write(const int *kinds, const BOOL *off, const WCHAR *keys, int n, BOOL quick, WCHAR web_key,
                                WCHAR *out, int cch)
{
    int i, len = 0;
    out[0] = 0;
    for (i = 0; i <= n; ++i) {
        WCHAR word[24];
        if (i < n) {
            const WCHAR *id = bubble_item_id(kinds[i]);
            if (!id) return FALSE;
            if (keys[i]) _snwprintf(word, 24, L"%ls%ls%ls:%lc", i ? L"," : L"", off[i] ? L"-" : L"", id, keys[i]);
            else _snwprintf(word, 24, L"%ls%ls%ls", i ? L"," : L"", off[i] ? L"-" : L"", id);
        } else {
            _snwprintf(word, 24, L"%ls%ls", quick ? L"" : L",-quick", L"");
            if (web_key) _snwprintf(word + wcslen(word), 24 - wcslen(word), L",web:%lc", web_key);
        }
        word[23] = 0;
        if (len + (int)wcslen(word) >= cch) return FALSE;
        wcscpy(out + len, word);
        len += (int)wcslen(word);
    }
    return TRUE;
}

// The layout `text` with button `kind` moved just before button `ref` (just after it with `after`), written out in full
// (every button, hidden ones with '-', letters, `-quick`, `web:k`; server/Code.js bubbleMove does the same on the stored one).
static BOOL bubble_layout_move(const WCHAR *text, int kind, int ref, BOOL after, WCHAR *out, int cch)
{
    int kinds[BUBBLE_ITEMS], n, i, from = -1, at = -1;
    BOOL off[BUBBLE_ITEMS], quick, moved_off;
    WCHAR keys[BUBBLE_ITEMS], web_key, moved_key;
    n = bubble_layout(text, kinds, off, keys, &quick, &web_key);
    for (i = 0; i < n; ++i)
        if (kinds[i] == kind) from = i;
    if (from < 0 || kind == ref) return FALSE;
    moved_off = off[from];
    moved_key = keys[from];
    for (i = from; i + 1 < n; ++i) {
        kinds[i] = kinds[i + 1];
        off[i] = off[i + 1];
        keys[i] = keys[i + 1];
    }
    --n;
    for (i = 0; i < n; ++i)
        if (kinds[i] == ref) at = i + (after ? 1 : 0);
    if (at < 0) return FALSE;
    for (i = n; i > at; --i) {
        kinds[i] = kinds[i - 1];
        off[i] = off[i - 1];
        keys[i] = keys[i - 1];
    }
    kinds[at] = kind;
    off[at] = moved_off;
    keys[at] = moved_key;
    ++n;
    return bubble_layout_write(kinds, off, keys, n, quick, web_key, out, cch);
}

// The button (BUBBLE_WEB = 아이몬 메뉴) other than `except` that has `letter` in the layout `text`, or -1.
static int bubble_key_owner(const WCHAR *text, WCHAR letter, int except)
{
    int kinds[BUBBLE_ITEMS], n, i;
    BOOL off[BUBBLE_ITEMS], quick;
    WCHAR keys[BUBBLE_ITEMS], web_key;
    if (!letter) return -1;
    n = bubble_layout(text, kinds, off, keys, &quick, &web_key);
    if (web_key == letter && except != BUBBLE_WEB) return BUBBLE_WEB;
    for (i = 0; i < n; ++i)
        if (keys[i] == letter && kinds[i] != except) return kinds[i];
    return -1;
}

// The layout `text` with button `kind` (BUBBLE_WEB = 아이몬 메뉴) given the letter `letter` (0 takes its letter away): a letter
// belongs to one button, so another that had it loses it; order, hidden buttons and the quick row stay (server/Code.js bubbleKey).
static BOOL bubble_layout_setkey(const WCHAR *text, int kind, WCHAR letter, WCHAR *out, int cch)
{
    int kinds[BUBBLE_ITEMS], n, i, at = -1;
    BOOL off[BUBBLE_ITEMS], quick;
    WCHAR keys[BUBBLE_ITEMS], web_key;
    n = bubble_layout(text, kinds, off, keys, &quick, &web_key);
    if (kind != BUBBLE_WEB) {
        for (i = 0; i < n; ++i)
            if (kinds[i] == kind) at = i;
        if (at < 0) return FALSE;
    }
    if (letter) {
        for (i = 0; i < n; ++i)
            if (keys[i] == letter) keys[i] = 0;
        if (web_key == letter) web_key = 0;
    }
    if (kind == BUBBLE_WEB) web_key = letter;
    else keys[at] = letter;
    return bubble_layout_write(kinds, off, keys, n, quick, web_key, out, cch);
}

// One waiting change of the layout (a move or a letter) applied to `text`.
static BOOL bubble_op_apply(const WCHAR *text, int kind, int ref, BOOL after, BOOL keyop, WCHAR letter, WCHAR *out, int cch)
{
    return keyop ? bubble_layout_setkey(text, kind, letter, out, cch) : bubble_layout_move(text, kind, ref, after, out, cch);
}

// For aimon_net.c's worker, on its own thread (these read tables only): the account's layout text `cur` (UTF-8) with button `id`
// ("web" = 아이몬 메뉴) given `letter` (0 takes it away), as bubbleKey writes it. FALSE: no such button.
BOOL secretary_bubble_key_text(const char *cur, const char *id, char letter, char *out, int cch)
{
    WCHAR wcur[256], wid[16], wout[256];
    int kind = -1, i;
    if (MultiByteToWideChar(CP_UTF8, 0, cur ? cur : "", -1, wcur, 256) <= 0 ||
        MultiByteToWideChar(CP_UTF8, 0, id ? id : "", -1, wid, 16) <= 0) return FALSE;
    if (!wcscmp(wid, L"web")) kind = BUBBLE_WEB;
    else
        for (i = 0; i < BUBBLE_ITEMS; ++i)
            if (!wcscmp(bubble_items[i].id, wid)) kind = bubble_items[i].kind;
    if (kind < 0 || kind == BUBBLE_QUIT || !bubble_layout_setkey(wcur, kind, letter ? (WCHAR)letter : 0, wout, 256)) return FALSE;
    return WideCharToMultiByte(CP_UTF8, 0, wout, -1, out, cch, NULL, NULL) > 0;
}

// The end of the JSON value at p (a string, an object or array, or a bare word), or NULL.
static const char *json_skip_value(const char *p)
{
    int depth = 0;
    if (!p) return NULL;
    for (;;) {
        if (*p == '"') {
            for (++p; *p && *p != '"'; ++p)
                if (*p == '\\' && p[1]) ++p;
            if (!*p) return NULL;
            if (!depth) return p + 1;
            ++p;
        } else if (!*p) return NULL;
        else if (*p == '{' || *p == '[') { ++depth; ++p; }
        else if (*p == '}' || *p == ']') {
            if (!depth) return p;
            ++p;
            if (!--depth) return p;
        } else if (!depth && (*p == ',' || *p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) return p;
        else ++p;
    }
}

// The pet document's JSON object `obj` with its top-level member `bubble` set to `text` (a layout: a-z : , - only): the other
// members stay as they are. Used where a PC saves a letter through `put` of the `pet` document because the server has no
// `bubbleKey` yet; whatever follows the object's closing brace is left out. FALSE: obj is not an object, text has another character or `out` is too small.
BOOL secretary_pet_with_bubble(const char *obj, const char *text, char *out, int cch)
{
    const char *p, *end, *v0 = NULL, *v1 = NULL, *first;
    int n;
    if (!obj || !text) return FALSE;
    for (n = 0; text[n]; ++n)
        if (!((text[n] >= 'a' && text[n] <= 'z') || text[n] == ':' || text[n] == ',' || text[n] == '-')) return FALSE;
    while (*obj == ' ' || *obj == '\n' || *obj == '\r' || *obj == '\t') ++obj;
    if (*obj != '{') return FALSE;
    p = first = obj + 1;
    for (;;) {
        const char *k0, *k1;
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r' || *p == '\t') ++p;
        if (*p == '}') break;
        if (*p != '"') return FALSE;
        k0 = p + 1;
        k1 = json_skip_value(p);
        if (!k1) return FALSE;
        p = k1;
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') ++p;
        if (*p != ':') return FALSE;
        for (++p; *p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'; ++p) {}
        if (!(k1 = json_skip_value(p))) return FALSE;
        if (!v0 && !strncmp(k0, "bubble\"", 7)) { v0 = p; v1 = k1; }
        p = k1;
    }
    end = p;
    if (v0) n = snprintf(out, (size_t)cch, "%.*s\"%s\"%.*s", (int)(v0 - obj), obj, text, (int)(end + 1 - v1), v1);
    else {
        BOOL empty = TRUE;
        for (p = first; p < end; ++p)
            if (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') empty = FALSE;
        n = snprintf(out, (size_t)cch, "{\"bubble\":\"%s\"%s%.*s", text, empty ? "" : ",", (int)(end + 1 - first), first);
    }
    return n > 0 && n < cch;
}

// Button `kind` goes before button `ref` (after it with `after`): the bubble shows it at once; signed in, the account's
// layout changes (aimon_bubble_move, the server's bubbleMove, on the layout as stored there) and every device follows;
// without an account [secretary] bubble is this PC's own and is saved here.
static BOOL bubble_change_send(int kind, int ref, BOOL after, BOOL keyop, WCHAR letter)
{
    WCHAR text[256];
    const WCHAR *now = bubble_moved[0] ? bubble_moved : g_cfg.secretary_bubble;
    if (!bubble_op_apply(now, kind, ref, after, keyop, letter, text, 256)) return FALSE;
    if (!aimon_signed_in()) {
        if (!config_save_value(L"secretary", L"bubble", text)) {
            tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_SAVE_FAIL));
            return FALSE;
        }
        write_done();   // reloads; the bubble stays (bubble_writes) and bmove_settle shows the new order
        return TRUE;
    }
    if (bmove_queued >= BMOVE_QUEUE) return FALSE;   // eight changes wait for the server already: this one is not made
    if (!bmove_queued) wcscpy(bubble_confirmed, now);
    bmove_queue[bmove_queued].kind = kind;
    bmove_queue[bmove_queued].ref = ref;
    bmove_queue[bmove_queued].after = after;
    bmove_queue[bmove_queued].keyop = keyop;
    bmove_queue[bmove_queued].letter = letter;
    wcscpy(bubble_moved, text);
    bubble_moved_at = GetTickCount();
    if (++bmove_queued == 1 && !bmove_send_first()) {
        bmove_queued = 0;
        bubble_moved[0] = 0;
        tray_balloon(TX(T_SEC_TITLE), keyop ? TX(T_B_KEY_FAIL) : TX(T_B_MOVE_FAIL));
        return FALSE;
    }
    if (keyop) app_log(L"secretary: bubble button %ls key %lc", kind == BUBBLE_WEB ? L"web" : bubble_item_id(kind), letter ? letter : L'-');
    else app_log(L"secretary: bubble button %ls moved %hs %ls", bubble_item_id(kind), after ? "after" : "before", bubble_item_id(ref));
    return TRUE;
}

static BOOL bubble_move_send(int kind, int ref, BOOL after) { return bubble_change_send(kind, ref, after, FALSE, 0); }

// The first waiting move goes to the server (aimon_bubble_move; its answer comes to secretary_bubble_moved).
static BOOL bmove_send_first(void)
{
    char id[16], to[16];
    if (bmove_queue[0].keyop) {   // a letter: the button's id and the letter (none = taken away)
        const WCHAR *name = bmove_queue[0].kind == BUBBLE_WEB ? L"web" : bubble_item_id(bmove_queue[0].kind);
        if (!name || WideCharToMultiByte(CP_UTF8, 0, name, -1, id, sizeof(id), NULL, NULL) <= 0) return FALSE;
        return aimon_bubble_key(id, bmove_queue[0].letter >= L'a' && bmove_queue[0].letter <= L'z' ? (char)bmove_queue[0].letter : 0,
                                ++bmove_seq);
    }
    if (WideCharToMultiByte(CP_UTF8, 0, bubble_item_id(bmove_queue[0].kind), -1, id, sizeof(id), NULL, NULL) <= 0 ||
        WideCharToMultiByte(CP_UTF8, 0, bubble_item_id(bmove_queue[0].ref), -1, to, sizeof(to), NULL, NULL) <= 0)
        return FALSE;
    return aimon_bubble_move(id, to, bmove_queue[0].after, ++bmove_seq);
}

// After the buttons changed order: each one eases from where it was drawn (was_x / was_y by kind, `was` FALSE where it was not
// drawn) to its new place; the keyboard focus stays on button `kind`.
static void bmove_settle(const double *was_x, const double *was_y, const BOOL *was, int kind)
{
    int j;
    for (j = 0; j < action_count; ++j) {
        RECT box = action_rect(j);
        BOOL on = bubble_motion && actions[j] >= 0 && actions[j] < BUBBLE_KINDS && was[actions[j]];
        bshift_x[j] = on ? was_x[actions[j]] - box.left : 0;
        bshift_y[j] = on ? was_y[actions[j]] - box.top : 0;
        if (actions[j] == kind) focus_item = act_base() + j;
    }
}

// Where every button is drawn now (96-dpi top-left, by kind), the carried one at the pointer.
static void bmove_drawn(double *was_x, double *was_y, BOOL *was)
{
    int j;
    ZeroMemory(was, sizeof(BOOL) * BUBBLE_KINDS);
    for (j = 0; j < action_count; ++j) {
        RECT box = action_rect(j);
        if (actions[j] < 0 || actions[j] >= BUBBLE_KINDS) continue;
        was[actions[j]] = TRUE;
        was_x[actions[j]] = j == bmove_item ? bmove_x : box.left + bshift_x[j];
        was_y[actions[j]] = j == bmove_item ? bmove_y : box.top + bshift_y[j];
    }
}

// The pointer at x, y (client px): the carried button follows it over the movable buttons and would land on the place
// whose middle is nearest its own.
static void bmove_track(int x, int y)
{
    RECT first = action_rect(0), last = action_rect(bmove_count() - 1);
    double w = first.right - first.left, best = 1e18, cx, cy;
    int j;
    bmove_x = MulDiv(x, 96, (int)dpi) - bmove_gx;
    bmove_y = MulDiv(y, 96, (int)dpi) - bmove_gy;
    if (bmove_x < ITEM_X) bmove_x = ITEM_X;
    if (bmove_x > ITEM_X + ITEM_W - w) bmove_x = ITEM_X + ITEM_W - w;
    if (bmove_y < first.top) bmove_y = first.top;
    if (bmove_y > last.top) bmove_y = last.top;
    cx = bmove_x + w / 2;
    cy = bmove_y + BTN_H / 2.0;
    for (j = 0; j < bmove_count(); ++j) {
        RECT box = action_rect(j);
        double dx = (box.left + box.right) / 2.0 - cx, dy = (box.top + box.bottom) / 2.0 - cy, d = dx * dx + dy * dy;
        if (d < best) {
            best = d;
            bmove_to = j;
        }
    }
}

// The pending button is carried from here on (the pointer is at x, y, client px).
static void bmove_begin(int x, int y)
{
    int item = bmove_pending;
    RECT box;
    bmove_pending = -1;
    if (!bmove_can(item)) {
        bmove_ptr = 0;
        return;
    }
    box = action_rect(item);
    bmove_item = bmove_to = item;
    bmove_gx = MulDiv(bmove_from.x, 96, (int)dpi) - box.left;
    bmove_gy = MulDiv(bmove_from.y, 96, (int)dpi) - box.top;
    hold_cancel();
    press_item = hover_item = -1;
    press_in = FALSE;
    if (!bmove_ptr) list_down = list_drag = list_touch = FALSE;   // a finger's contact is still followed (WM_POINTER*)
    focus_item = act_base() + item;
    if (!bmove_ptr) SetCursor(LoadCursorW(NULL, IDC_SIZEALL));   // the mouse is captured: it keeps this cursor
    bmove_track(x, y);
    relight();
    bubble_redraw();
}

// A pointer moved (client px): a pending button is carried once it went 6 px (the mouse; a finger's hold lifts it first);
// a carried one follows.
static BOOL bmove_pointer(int x, int y)
{
    if (bmove_item >= 0) {
        bmove_track(x, y);
        bubble_redraw();
        return TRUE;
    }
    if (bmove_pending < 0 || bmove_ptr) return FALSE;
    if (abs(x - bmove_from.x) < px(6) && abs(y - bmove_from.y) < px(6)) return FALSE;
    bmove_begin(x, y);
    return bmove_item >= 0;
}

// Let go: with `keep` it takes the place it is over (for every device), else it goes back; it settles from where it was let go.
// No button carried or about to be, every button at its place.
static void bmove_reset(void)
{
    bmove_item = bmove_pending = -1;
    bmove_ptr = 0;
    KillTimer(bubble, BMOVE_TIMER);
    ZeroMemory(bshift_x, sizeof(bshift_x));
    ZeroMemory(bshift_y, sizeof(bshift_y));
}

static void bmove_drop(BOOL keep)
{
    int item = bmove_item, to = bmove_to, kind, ref;
    double was_x[BUBBLE_KINDS], was_y[BUBBLE_KINDS];
    BOOL was[BUBBLE_KINDS];
    bmove_pending = -1;
    bmove_ptr = 0;
    KillTimer(bubble, BMOVE_TIMER);
    if (item < 0 || item >= action_count) {
        bmove_item = -1;
        return;
    }
    kind = actions[item];
    ref = to >= 0 && to < action_count ? actions[to] : kind;
    bmove_drawn(was_x, was_y, was);
    bmove_item = -1;
    if (keep && to != item) bubble_move_send(kind, ref, to > item);
    refresh_bubble();   // the new order, or one an answer brought while this button was carried (미나미 #30)
    bmove_settle(was_x, was_y, was, kind);
    hover_item = -1;
    bubble_hover_at(bubble_mouse);
    relight();
    bubble_redraw();
}

// Every frame: the buttons ease to where they belong (aside of a carried one's place, or home).
static BOOL bmove_tick(void)
{
    BOOL moving = FALSE;
    int i;
    for (i = 0; i < action_count && i < BUBBLE_KINDS; ++i) {
        RECT home, at;
        double wx = 0, wy = 0, dx, dy;
        int slot = i;
        if (i == bmove_item) continue;
        if (bmove_item >= 0 && i > bmove_item && i <= bmove_to) slot = i - 1;
        else if (bmove_item >= 0 && i < bmove_item && i >= bmove_to) slot = i + 1;
        if (slot != i) {
            home = action_rect(i);
            at = action_rect(slot);
            wx = at.left - home.left;
            wy = at.top - home.top;
        }
        dx = wx - bshift_x[i];
        dy = wy - bshift_y[i];
        if (dx == 0 && dy == 0) continue;
        if (bubble_motion && (dx > 0.5 || dx < -0.5 || dy > 0.5 || dy < -0.5)) {
            bshift_x[i] += dx * 0.28;
            bshift_y[i] += dy * 0.28;
        } else {
            bshift_x[i] = wx;
            bshift_y[i] = wy;
        }
        moving = TRUE;
    }
    return moving;
}

// Alt+Left / Alt+Right: the focused button one place earlier or later; Alt+Up / Alt+Down (step 2) one row.
static void bmove_by_key(int step)
{
    int item = focus_item - act_base(), to = item + step, kind;
    double was_x[BUBBLE_KINDS], was_y[BUBBLE_KINDS];
    BOOL was[BUBBLE_KINDS];
    if (bmove_item >= 0 || move_item >= 0 || !bmove_can(item)) return;
    to = clamp(to, 0, bmove_count() - 1);
    if (to == item) return;
    kind = actions[item];
    bmove_drawn(was_x, was_y, was);
    if (!bubble_move_send(kind, actions[to], to > item)) return;
    refresh_bubble();
    bmove_settle(was_x, was_y, was, kind);
    focus_visible = TRUE;
    relight();
    bubble_redraw();
}

// ---- a button's letter set in the bubble itself (Kim 2026-12-12: "set shortcut of a button in bubble chat directly, along with
// editing through aimon menu"): right-click a button (or the menu key on the highlighted one) and press the letter; Backspace takes
// its letter away, Esc or a click leaves. It is the same store 말풍선 구성 edits (`[secretary] bubble`, the account's `bubble`:
// server bubbleKey), and a letter another button had goes to this one. 아이몬 종료 has none.

static BOOL key_can(int i)
{
    return opened && i >= 0 && i < action_count && actions[i] != BUBBLE_QUIT && move_item < 0 && bmove_item < 0 && row_menu < 0;
}

static void key_begin(int i)
{
    if (!key_can(i)) return;
    hold_cancel();
    key_item = i;
    focus_item = act_base() + i;
    focus_visible = TRUE;
    press_item = hover_item = -1;
    press_in = FALSE;
    bubble_sound(TONE_TAP);
    relight();
    bubble_redraw();
}

static void key_end(void)
{
    if (key_item < 0) return;
    key_item = -1;
    relight();
    bubble_redraw();
}

// `letter` (a-z, 0 = none) is the button's now.
// The footer's line for what a letter did, as the web editor's toast says it: "{name}: {key} 키로 눌러요", "{name}: 키를 지웠어요", or
// "{key} 키가 {from}에서 {name}(으)로 옮겨졌어요" when another button had the letter (`owner`, -1 none).
static void key_note_make(int kind, WCHAR letter, int owner)
{
    const WCHAR *name = action_label(kind);
    WCHAR cap = letter ? (WCHAR)(letter - 32) : 0;
    if (!letter) _snwprintf(key_note, 120, TX(T_B_KEY_CLEARED), name);
    else if (owner >= 0) _snwprintf(key_note, 120, TX(T_B_KEY_MOVED), cap, action_label(owner), name);
    else _snwprintf(key_note, 120, TX(T_B_KEY_IS), name, cap);
    key_note[119] = 0;
    key_note_until = animation_now() + 5000;
    if (undo_until) {   // the footer holds 실행 취소 now: the line goes to a balloon, and the footer never shows it after 실행 취소 ends
        tray_balloon(TX(T_SEC_TITLE), key_note);
        key_note[0] = 0;
    }
}

static void key_commit(WCHAR letter)
{
    int i = key_item;
    if (comp[0]) {   // the Korean IME holds the key's jamo: not text for the filter
        ime_cancel();
        comp[0] = 0;
    }
    if (i < 0 || i >= action_count) {
        key_end();
        return;
    }
    key_item = -1;
    if (action_key[i] == letter) {
        key_note[0] = 0;
        key_note_until = 0;
    } else {
        int owner = bubble_key_owner(bubble_moved[0] ? bubble_moved : g_cfg.secretary_bubble, letter, actions[i]);
        if (bubble_change_send(actions[i], 0, FALSE, TRUE, letter)) key_note_make(actions[i], letter, owner);
        else key_note[0] = 0;
    }
    if (action_key[i] != letter && key_note[0]) {
        refresh_bubble();
        focus_item = act_base() + i;
        focus_visible = TRUE;
    }
    relight();
    bubble_redraw();
}

// A key came up while a button waits for its letter (the scan code tells the key under the Korean IME too).
static void key_capture_up(WPARAM wp, LPARAM lp)
{
    unsigned vk = (unsigned)wp;
    if (vk == VK_PROCESSKEY) vk = MapVirtualKeyW((UINT)((lp >> 16) & 0xFF), 1 /* MAPVK_VSC_TO_VK */);
    if (vk == VK_ESCAPE) key_end();
    else if (vk == VK_BACK || vk == VK_DELETE) key_commit(0);
    else if (vk >= 'A' && vk <= 'Z' && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0) key_commit((WCHAR)(vk + 32));
}

// The server's answer to a move (aimon_net.c): the account's layout now, or the failure; the newest move's answer decides.
void secretary_bubble_moved(int seq, BOOL ok, const WCHAR *layout)
{
    WCHAR next[256];
    int i;
    BOOL was_key;
    if (seq != bmove_seq || bmove_queued <= 0) return;
    was_key = bmove_queue[0].keyop;
    memmove(bmove_queue, bmove_queue + 1, sizeof(bmove_queue[0]) * (size_t)--bmove_queued);
    if (ok && layout) lstrcpynW(bubble_confirmed, layout, 256);
    else {
        app_log(L"secretary: a bubble button %ls was not saved; the account's layout without it", was_key ? L"key" : L"move");
        tray_balloon(TX(T_SEC_TITLE), was_key ? TX(T_B_KEY_FAIL) : TX(T_B_MOVE_FAIL));
    }
    if (bmove_queued > 0 && !bmove_send_first()) bmove_queued = 0;   // the next one goes; none can: they are let go
    if (bmove_queued > 0) {
        lstrcpynW(bubble_moved, bubble_confirmed, 256);
        for (i = 0; i < bmove_queued; ++i)
            if (bubble_op_apply(bubble_moved, bmove_queue[i].kind, bmove_queue[i].ref, bmove_queue[i].after, bmove_queue[i].keyop,
                                bmove_queue[i].letter, next, 256))
                lstrcpynW(bubble_moved, next, 256);
        bubble_moved_at = GetTickCount();
    } else {
        bubble_moved[0] = 0;
        if (wcscmp(bubble_confirmed, g_cfg.secretary_bubble) != 0 && config_save_value(L"secretary", L"bubble", bubble_confirmed))
            write_done();
    }
    if (opened && bmove_item < 0 && move_item < 0) refresh_bubble();   // a carried one redraws at its drop (bmove_drop)
}

// 편집 (k 0) opens the web editor at the shortcut, 고정 (1) pins or unpins it, 삭제 (2) removes it for 실행 취소.
static void row_menu_action(int k)
{
    int item = row_menu, slot;
    static char page[48];
    if (item < 0 || item >= row_count) return;
    slot = rows[item];
    if (k == 0) {
        if (row_extra(slot)) _snprintf(page, sizeof(page), "settings&s=shortcuts");   // the web editor has them all, with search
        else _snprintf(page, sizeof(page), "settings&s=shortcuts&e=%d", editor_position(slot));
        page[sizeof(page) - 1] = 0;
        secretary_dismiss();
        react(REACT_CLICK);
        aimon_web_open_at(page);
    } else if (k == 1) {
        if (row_extra(slot)) zlinks_pin(slot - SECRETARY_SLOTS, !row_pinned(slot));
        else {
            BOOL pin = !row_pinned(slot);
            if (slot_link[slot] >= 0) zlinks_pin(slot_link[slot], pin);   // its link too: the row moves now, every device reads the pin there
            slotmeta_set(slot, pin, slotmeta_uses(slot));
            zsync_config_changed();
        }
        row_menu = -1;
        build_rows();
        hover_item = -1;
        relight();
        bubble_redraw();
    } else {
        delete_slot(slot);
    }
}

// A quick setting: the switches and the size change at once and the bubble stays (a size change closes it: she resizes).
static void quick_action(int q)
{
    BOOL ok = TRUE;
    if (q == Q_ROAM) {
        bubble_writes = TRUE;
        ok = secretary_save_setting(-1, NULL, !g_cfg.secretary_roam);
        if (ok) app_config_written();
        bubble_writes = FALSE;
    } else if (q == Q_PLAY) {
        bubble_writes = TRUE;
        ok = secretary_save_flag(L"play", !g_cfg.secretary_play);
        if (ok) app_config_written();
        bubble_writes = FALSE;
    } else {
        secretary_dismiss();
        tray_set_size(q - Q_SIZE1 + 1);
        return;
    }
    if (!ok) tray_balloon(TX(T_SEC_TITLE), TX(T_SEC_SAVE_FAIL));
    if (opened) bubble_redraw();
}

// A row or a button chosen (a click, a tap, Enter or Space).
static void activate_item(int item)
{
    if (!opened || item < 0) return;
    if (item != undo_item() || undo_until) bubble_sound(TONE_TAP);
    if (item < row_count) select_slot(rows[item]);
    else if (item < act_base()) quick_action(item - quick_base());
    else if (item < rm_base()) run_bubble_action(actions[item - act_base()]);
    else if (item < undo_item()) row_menu_action(item - rm_base());
    else if (item == undo_item()) undo_delete();
}

// A press starts on an item and shows pressed while it stays there; it fires on a release over the same item.
static void bubble_press(int x, int y)
{
    hold_fired = FALSE;
    press_item = opened ? bubble_item_at(x, y) : -1;
    if (row_menu >= 0 && (press_item < rm_base() || press_item >= rm_base() + 3)) {   // a press elsewhere only closes the menu
        row_menu = -1;
        press_item = -1;
        hover_item = -1;
        relight();
    }
    press_in = press_item >= 0;
    if (press_item >= 0 && press_item < row_count) hold_begin(press_item);
    bubble_redraw();
}

static void bubble_release(int x, int y, BOOL drag)
{
    int item = press_item, over = bubble_item_at(x, y);
    BOOL fired = hold_fired;
    hold_cancel();
    hold_fired = FALSE;
    press_item = -1;
    press_in = FALSE;
    if (fired) {   // the hold opened a row's menu: this release is not a click
        if (opened) bubble_redraw();
        return;
    }
    if (!drag && item >= 0 && over == item) activate_item(item);
    else if (opened) bubble_redraw();
}

// What an IME composes (Korean) goes to the filter and shows in the header: imm32 is loaded when first needed.
#ifndef GCS_COMPSTR
#define GCS_COMPSTR 0x0008
#endif
#ifndef GCS_RESULTSTR
#define GCS_RESULTSTR 0x0800
#endif
static void ime_compose(LPARAM flags)
{
    typedef HANDLE (WINAPI *GetContextFn)(HWND);
    typedef LONG (WINAPI *GetStringFn)(HANDLE, DWORD, LPVOID, DWORD);
    typedef BOOL (WINAPI *ReleaseFn)(HWND, HANDLE);
    static GetContextFn get_context;
    static GetStringFn get_string;
    static ReleaseFn release;
    static BOOL tried;
    HANDLE imc;
    WCHAR text[32];
    LONG bytes;
    if (!tried) {
        HMODULE imm = LoadLibraryExW(L"imm32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC a = imm ? GetProcAddress(imm, "ImmGetContext") : NULL;
        FARPROC b = imm ? GetProcAddress(imm, "ImmGetCompositionStringW") : NULL;
        FARPROC c = imm ? GetProcAddress(imm, "ImmReleaseContext") : NULL;
        tried = TRUE;
        CopyMemory(&get_context, &a, sizeof(a));
        CopyMemory(&get_string, &b, sizeof(b));
        CopyMemory(&release, &c, sizeof(c));
    }
    if (!opened || !get_context || !get_string || !release) return;
    imc = get_context(bubble);
    if (!imc) return;
    if (flags & GCS_RESULTSTR) {
        bytes = get_string(imc, GCS_RESULTSTR, text, sizeof(text) - sizeof(WCHAR));
        if (bytes > 0) {
            text[bytes / (LONG)sizeof(WCHAR)] = 0;
            comp[0] = 0;
            filter_add(text);
        }
    }
    if (flags & GCS_COMPSTR) {
        bytes = get_string(imc, GCS_COMPSTR, text, sizeof(text) - sizeof(WCHAR));
        if (bytes > 0) {
            text[bytes / (LONG)sizeof(WCHAR)] = 0;
            lstrcpynW(comp, text, (int)(sizeof(comp) / sizeof(comp[0])));
        } else {
            comp[0] = 0;
        }
        filter_changed();
    }
    release(bubble, imc);
}

// A button's letter typed under an IME (Korean) already started a composition: it goes away unspent.
static void ime_cancel(void)
{
    typedef HANDLE (WINAPI *GetContextFn)(HWND);
    typedef BOOL (WINAPI *ReleaseFn)(HWND, HANDLE);
    typedef BOOL (WINAPI *NotifyFn)(HANDLE, DWORD, DWORD, DWORD);
    static GetContextFn get_context;
    static ReleaseFn release;
    static NotifyFn notify;
    static BOOL tried;
    HANDLE imc;
    if (!tried) {
        HMODULE imm = LoadLibraryExW(L"imm32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC a = imm ? GetProcAddress(imm, "ImmGetContext") : NULL;
        FARPROC b = imm ? GetProcAddress(imm, "ImmReleaseContext") : NULL;
        FARPROC c = imm ? GetProcAddress(imm, "ImmNotifyIME") : NULL;
        tried = TRUE;
        CopyMemory(&get_context, &a, sizeof(a));
        CopyMemory(&release, &b, sizeof(b));
        CopyMemory(&notify, &c, sizeof(c));
    }
    if (!get_context || !release || !notify) return;
    imc = get_context(bubble);
    if (!imc) return;
    notify(imc, 0x15 /* NI_COMPOSITIONSTR */, 0x4 /* CPS_CANCEL */, 0);
    release(bubble, imc);
}

// The button a letter presses (말풍선 구성 `id:k`), or -1. Callers use it only for the first key typed: once something is in
// the filter (or being composed) letters go on narrowing the list, so a word that holds a button's letter can still be typed.
static int key_action(unsigned letter)
{
    int i;
    if (letter >= 'A' && letter <= 'Z') letter += 32;
    if (!opened || letter < 'a' || letter > 'z') return -1;
    for (i = 0; i < action_count; ++i)
        if (action_key[i] == (WCHAR)letter) return i;
    return -1;
}

// A key came up: if it is a button's letter that was the first typed, the button is pressed. With an IME on (Korean) the
// message carries VK_PROCESSKEY or the real key; the scan code tells which key it was either way.
static BOOL key_up_press(WPARAM wp, LPARAM lp)
{
    unsigned vk = (unsigned)wp;
    int at;
    if (vk == VK_PROCESSKEY) vk = MapVirtualKeyW((UINT)((lp >> 16) & 0xFF), 1 /* MAPVK_VSC_TO_VK */);
    if (!key_first || filter_len || vk < 'A' || vk > 'Z' || secretary_modifiers_down()) return FALSE;
    at = key_action(vk);
    if (at < 0) return FALSE;
    key_first = FALSE;
    armed_key = 0;
    if (comp[0]) {   // the IME holds the key's own jamo only (key_first: it began with this key)
        ime_cancel();
        comp[0] = 0;
        filter_changed();
    }
    activate_item(act_base() + at);
    return TRUE;
}

static LRESULT CALLBACK secretary_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    POINT point;
    DWORD message_pos;
    if (wnd == note && note) {   // a click anywhere on the card dismisses it; it never takes focus
        switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_LBUTTONUP:
            if (note_kind != 0 && note_button[0]) {   // the button: a file card shows the folder, a download card its file, a link card opens the address, 완료 of a note, 넣기 of a tip
                RECT b = note_button_rect();
                int mx = MulDiv((int)(short)LOWORD(lp), 96, (int)dpi), my = MulDiv((int)(short)HIWORD(lp), 96, (int)dpi);
                if (mx >= b.left && mx < b.right && my >= b.top && my < b.bottom) {
                    int kind = note_kind;
                    secretary_note_hide();   // Explorer shows the file in its folder, nothing opens it
                    if (kind == SECRETARY_CARD_FILE) parcel_open_folder();
                    else if (kind == SECRETARY_CARD_DOWNLOAD) aware_open_download();
                    else if (kind == SECRETARY_CARD_NOTE || kind == SECRETARY_CARD_TIP) notes_card_click(kind, 0);
                    else if (kind == SECRETARY_CARD_ALARM) alarm_card_click(0);
                    else if (kind == SECRETARY_CARD_EVENT) calrem_card_click(0);
                    else if (kind == SECRETARY_CARD_SNIP) snip_card_click(0);
                    else if (kind == SECRETARY_CARD_ALARM_PRE) alarm_pre_click(0);
                    else handoff_card_button(kind);
                    return 0;
                }
                if (note_button2[0]) {   // the second button: the upcoming-alarm card's 오늘 끄기
                    RECT b2 = note_button2_rect();
                    if (mx >= b2.left && mx < b2.right && my >= b2.top && my < b2.bottom) {
                        int kind = note_kind;
                        secretary_note_hide();
                        if (kind == SECRETARY_CARD_ALARM_PRE) alarm_pre_click(2);
                        return 0;
                    }
                }
                // the close label of a tip says 괜찮아요: that is "never again"; a click elsewhere on any card only closes it
                if (note_close[0] && mx >= CARD_X + CARD_W - 6 - note_close_w() && my >= CARD_Y + 66) {
                    int kind = note_kind;
                    secretary_note_hide();
                    if (kind == SECRETARY_CARD_ALARM) alarm_card_click(1);
                    else if (kind == SECRETARY_CARD_EVENT) calrem_card_click(1);
                    else if (kind == SECRETARY_CARD_SNIP) snip_card_click(1);
                    else if (kind == SECRETARY_CARD_ALARM_PRE) alarm_pre_click(1);
                    else notes_card_click(kind, 1);
                    return 0;
                }
            }
            if (!note_rings()) secretary_note_hide();
            return 0;
        case WM_MOUSEMOVE:
            if (!note_hover) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, note, 0};
                note_hover = TRUE;
                TrackMouseEvent(&track);
                draw_note();
            }
            return 0;
        case WM_MOUSELEAVE:
            note_hover = FALSE;
            if (note_on) draw_note();
            return 0;
        default:
            break;
        }
        return DefWindowProcW(wnd, msg, wp, lp);
    }
    if (wnd == bubble) {
        switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !activating_bubble) secretary_dismiss();
            break;
        case WM_SYSKEYDOWN:   // Alt+Up / Alt+Down: the focused row one place up or down (as in the notes panel); on a button,
                              // Alt+Left / Alt+Right one place and Alt+Up / Alt+Down one row (bmove_by_key)
            if ((wp == VK_UP || wp == VK_DOWN || wp == VK_LEFT || wp == VK_RIGHT) && opened) {
                if (focus_item >= act_base()) bmove_by_key(wp == VK_LEFT ? -1 : wp == VK_RIGHT ? 1 : wp == VK_UP ? -2 : 2);
                else if (wp == VK_UP || wp == VK_DOWN) move_by_key(wp == VK_UP ? -1 : 1);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (bmove_item >= 0) {   // a carried button: Esc puts it back; nothing else
                if (wp == VK_ESCAPE) {
                    bmove_drop(FALSE);
                    if (GetCapture() == bubble) ReleaseCapture();
                }
                return 0;
            }
            if (move_item >= 0) {   // a carry: Esc puts the row back; nothing else
                if (wp == VK_ESCAPE) {
                    move_drop(FALSE);
                    if (GetCapture() == bubble) ReleaseCapture();
                }
                return 0;
            }
            if (key_item >= 0) return 0;   // a button waits for its letter: WM_KEYUP takes it (key_capture_up)
            if (wp == VK_SHIFT) {
                if (!(lp & (1L << 30))) {
                    bubble_shift_alone = TRUE;
                    bubble_shift_down_at = GetMessageTime();
                }
                return 0;
            }
            bubble_shift_alone = bubble_shift_first = FALSE;
            if (!(lp & (1L << 30))) key_first = !filter_len && !comp[0];
            if (wp == VK_BACK && !secretary_modifiers_down()) {   // edits what is typed
                if (!comp[0]) filter_back();
                return 0;
            }
            if (wp == VK_APPS || (wp == VK_F10 && GetKeyState(VK_SHIFT) < 0)) {   // the menu key: this row's menu
                int target = lit() >= 0 ? lit() : focus_item;
                if (target >= 0 && target < row_count) open_row_menu(target, TRUE);
                else if (target >= act_base() && target < act_base() + action_count) key_begin(target - act_base());   // a button: its letter
                return 0;
            }
            if ((wp == VK_RETURN || (wp == VK_SPACE && !filter_len && !comp[0])) && !(lp & (1L << 30)) &&
                !secretary_modifiers_down()) {
                // the highlighted item shows pressed until the key comes up; with nothing highlighted, the first
                // press only shows where the keyboard focus is
                int target = lit();
                armed_key = 0;
                if (target < 0) {
                    focus_to(focus_item);
                } else {
                    press_item = target;
                    press_in = TRUE;
                    armed_key = (int)wp;
                    bubble_redraw();
                }
                return 0;
            }
            if (wp == VK_TAB && !(lp & (1L << 30))) {
                int count = nav_count(), first = nav_first(), at = focus_item - first;
                int offset = GetKeyState(VK_SHIFT) < 0 ? -1 : 1;
                if (count <= 0) return 0;
                if (at < 0 || at >= count) at = offset > 0 ? count - 1 : 0;
                focus_to(first + (at + count + offset) % count);
                return 0;
            }
            if ((wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END || wp == VK_PRIOR || wp == VK_NEXT ||
                 wp == VK_LEFT || wp == VK_RIGHT) && !secretary_modifiers_down()) {   // held keys repeat; the focus stops at the ends
                int count = nav_count(), first = nav_first(), at = focus_item - first, to = at;
                int page = visible_rows() ? visible_rows() : 1, in_rows = row_menu < 0 && focus_item < row_count;
                if (count <= 0) return 0;
                if (at < 0 || at >= count) at = to = 0;
                if ((wp == VK_LEFT || wp == VK_RIGHT) && row_menu < 0 && in_rows) return 0;   // a row has nothing to its sides
                if (wp == VK_DOWN || wp == VK_RIGHT) to = at + 1;
                else if (wp == VK_UP || wp == VK_LEFT) to = at - 1;
                else if (wp == VK_HOME) to = 0;
                else if (wp == VK_END) to = row_menu < 0 && row_count ? row_count - 1 : count - 1;
                else if (wp == VK_NEXT) to = in_rows ? at + page : at;
                else to = in_rows ? at - page : at;
                if (wp == VK_NEXT && in_rows && to >= row_count) to = row_count - 1;
                focus_to(first + (to < 0 ? 0 : to >= count ? count - 1 : to));
                return 0;
            }
            if (!(lp & (1L << 30)) && !secretary_modifiers_down()) armed_key = (int)wp;
            return 0;
        case WM_KEYUP:
            if (wp == VK_SHIFT) {
                DWORD at = GetMessageTime();
                if (!g_cfg.secretary_shift_tap || !bubble_shift_alone ||
                    at - bubble_shift_down_at > SHIFT_TAP_MS) {
                    bubble_shift_first = FALSE;
                } else if (bubble_shift_first && at - bubble_shift_up_at <= SHIFT_TAP_MS) {
                    bubble_shift_first = FALSE;
                    secretary_dismiss();
                } else {
                    bubble_shift_first = TRUE;
                    bubble_shift_up_at = at;
                }
                bubble_shift_alone = FALSE;
                return 0;
            }
            if (key_item >= 0) {
                key_capture_up(wp, lp);
                return 0;
            }
            if (key_up_press(wp, lp)) return 0;   // a button's letter
            if ((int)wp != armed_key) return 0;
            armed_key = 0;
            if (wp == VK_ESCAPE) {   // the menu, then what is typed, then the bubble itself
                if (row_menu >= 0) {
                    row_menu = -1;
                    focus_item = 0;
                    relight();
                    bubble_redraw();
                } else if (filter_len || comp[0]) {
                    filter_clear();
                } else {
                    secretary_dismiss();
                }
            }
            else if (wp == VK_RETURN || wp == VK_SPACE) {
                int item = press_item;
                press_item = -1;
                press_in = FALSE;
                activate_item(item);
            }
            else if (wp >= '1' && wp <= '9') select_number((int)wp - '0');
            else if (wp >= VK_NUMPAD1 && wp <= VK_NUMPAD9) select_number((int)wp - VK_NUMPAD1 + 1);
            return 0;
        case WM_CHAR:   // typing narrows the list; the digits 1-9 open slots and a button's first letter presses it (WM_KEYUP) and a first space is no letter
            if (opened && key_item < 0 && wp >= 0x20 && wp != 0x7f && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 &&
                !(wp >= L'1' && wp <= L'9') && !(wp == L' ' && !filter_len) &&
                !(!filter_len && !comp[0] && GetKeyState(VK_SHIFT) >= 0 && key_action((unsigned)wp) >= 0)) {
                WCHAR c[2] = {(WCHAR)wp, 0};
                filter_add(c);
            }
            return 0;
        case WM_IME_STARTCOMPOSITION:   // the bubble shows the composition itself, in its header
            return 0;
        case WM_IME_COMPOSITION:
            if (list_shown && key_item < 0) ime_compose(lp);
            return 0;
        case WM_IME_ENDCOMPOSITION:
            if (comp[0]) {
                comp[0] = 0;
                if (opened) filter_changed();
            }
            return 0;
        case WM_SECRETARY_ICON:   // an icon thread saved a favicon
            if (opened) bubble_redraw();
            return 0;
        case WM_TIMER:
            if (wp == BMOVE_TIMER) {   // a button held 500 ms by a finger or a pen: it lifts, and moving carries it
                KillTimer(bubble, BMOVE_TIMER);
                if (opened && bmove_pending >= 0 && bmove_ptr && press_item == act_base() + bmove_pending && press_in && !list_drag)
                    bmove_begin(bmove_from.x, bmove_from.y);
                else
                    bmove_pending = -1;
                return 0;
            }
            if (wp == HOLD_TIMER) {   // a row held for HOLD_MS: its menu; a finger or a pen that then moves carries the row
                int item = hold_item;
                BOOL finger = list_down && list_touch;
                UINT32 id = list_touch_id;
                POINT at = list_from;
                hold_cancel();
                if (opened && item >= 0 && item == press_item && press_in && !list_drag) {
                    hold_fired = TRUE;
                    open_row_menu(item, FALSE);
                    if (finger && move_can(item)) {
                        move_pending = item;
                        move_ptr = id;
                        move_from = at;
                        list_down = TRUE;   // the contact is still followed (the move or the release)
                    }
                }
            }
            return 0;
        case WM_RBUTTONUP: {   // right-click on a row: its menu
            int item = opened ? bubble_item_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) : -1;
            if (item >= 0 && item < row_count) open_row_menu(item, FALSE);
            else if (item >= act_base() && item < act_base() + action_count) key_begin(item - act_base());   // a button: give it a letter
            else key_end();
            return 0;
        }
        case WM_LBUTTONDOWN:   // a press on a row may become its carry (move_*); with a filter typed, a drag of the scrolling list
            if (key_item >= 0) {   // a click leaves the waiting for a letter and does nothing else
                key_end();
                return 0;
            }
            hold_fired = FALSE;
            move_reset();
            SetCapture(bubble);
            bubble_press(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            bmove_pending = -1;
            bmove_ptr = 0;
            if (move_can(press_item)) {
                move_pending = press_item;
                move_ptr = 0;
                move_from = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            } else if (bmove_can(press_item - act_base())) {   // a button: moving the mouse 6 px carries it
                bmove_pending = press_item - act_base();
                bmove_from = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            } else if (opened && list_max() > 0 && list_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
                list_press(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), FALSE, 0);
            }
            return 0;
        case WM_MOUSEMOVE: {
            POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int was_lit = lit_item;
            BOOL was_in = press_in, ring = focus_visible;
            if (!bmove_ptr && (bmove_item >= 0 || bmove_pending >= 0) && GetCapture() == bubble && bmove_pointer(at.x, at.y)) {
                bubble_mouse = at;
                return 0;
            }
            if (!move_ptr && (move_item >= 0 || move_pending >= 0) && GetCapture() == bubble && move_pointer(at.x, at.y)) {
                bubble_mouse = at;
                return 0;
            }
            if (list_down && !list_touch) list_move(at.y);
            if (at.x == bubble_mouse.x && at.y == bubble_mouse.y) return 0;   // shown under a still pointer
            bubble_mouse = at;
            if (!leave_tracked) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, bubble, 0};
                leave_tracked = TrackMouseEvent(&track);
            }
            focus_visible = FALSE;   // the mouse took over: no focus ring until a key
            bubble_hover_at(at);
            relight();
            if (opened && (ring || lit_item != was_lit || press_in != was_in)) bubble_redraw();
            return 0;
        }
        case WM_MOUSELEAVE:
            leave_tracked = FALSE;
            if (GetCapture() == bubble) return 0;   // still pressed: the release decides
            bubble_mouse = (POINT){-1, -1};
            bubble_hover_at(bubble_mouse);
            if (opened) bubble_redraw();
            return 0;
        case WM_CAPTURECHANGED:
            if (!move_ptr && move_item >= 0) move_drop(FALSE);   // taken away mid-carry: the row goes back
            if (!bmove_ptr && bmove_item >= 0) bmove_drop(FALSE);   // the same for a button
            if (!bmove_ptr) bmove_pending = -1;
            if (!move_ptr) move_pending = -1;
            if (!list_touch) list_down = list_drag = FALSE;
            if (!list_touch && press_item >= 0 && (HWND)lp != bubble) {   // taken away mid-press: nothing fires
                press_item = -1;
                press_in = FALSE;
                if (opened) bubble_redraw();
            }
            return 0;
        case WM_MOUSEWHEEL:   // one notch is one row; a smooth wheel sends smaller steps
            if (opened && list_max() > 0) {
                wheel_rest += GET_WHEEL_DELTA_WPARAM(wp) * ROW_PITCH;
                list_goal = list_clamp(list_goal - wheel_rest / WHEEL_DELTA);
                wheel_rest %= WHEEL_DELTA;
            }
            return 0;
        case WM_LBUTTONUP: {
            BOOL drag = FALSE;
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), item = press_item;
            if (!bmove_ptr && bmove_item >= 0) {   // a carried button is let go where it is
                bmove_drop(TRUE);
                press_item = -1;
                if (GetCapture() == bubble) ReleaseCapture();
                return 0;
            }
            if (!bmove_ptr) bmove_pending = -1;
            if (!move_ptr && move_item >= 0) {   // a carried row is let go where it is
                move_drop(TRUE);
                hold_fired = FALSE;
                press_item = -1;
                if (GetCapture() == bubble) ReleaseCapture();
                return 0;
            }
            if (!move_ptr) move_pending = -1;
            if (list_down && !list_touch) drag = list_release();
            press_item = -1;   // ReleaseCapture below must not cancel this press
            if (GetCapture() == bubble) ReleaseCapture();
            press_item = item;
            bubble_release(x, y, drag);
            return 0;
        }
        case WM_POINTERDOWN:   // a finger or a pen: taps and drags are handled here (Windows then makes no mouse messages)
        case WM_POINTERUPDATE:
        case WM_POINTERUP:
        case WM_POINTERCAPTURECHANGED: {
            DWORD type = 0;
            UINT32 id = LOWORD(wp);
            BOOL finger = get_pointer_type && get_pointer_type(id, &type) &&
                          (type == TOUCH_PT_TOUCH || type == TOUCH_PT_PEN);
            if (!finger && !(msg == WM_POINTERCAPTURECHANGED &&
                             ((list_touch && id == list_touch_id) || (move_ptr && id == move_ptr) || (bmove_ptr && id == bmove_ptr)))) break;
            point = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(bubble, &point);
            if (msg != WM_POINTERDOWN && bmove_ptr && id == bmove_ptr) {
                if (bmove_item >= 0) {   // a lifted button: moving carries it; let go, it lands (a tap is not fired)
                    if (msg == WM_POINTERUPDATE) {
                        bmove_pointer(point.x, point.y);
                    } else {
                        bmove_drop(msg == WM_POINTERUP);
                        list_down = list_drag = list_touch = FALSE;
                        press_item = -1;
                        press_in = FALSE;
                    }
                    return 0;
                }
                if (msg != WM_POINTERUPDATE) {   // let go before the hold lifted it: a tap, below
                    KillTimer(bubble, BMOVE_TIMER);
                    bmove_pending = -1;
                    bmove_ptr = 0;
                }
            }
            if (msg != WM_POINTERDOWN && move_ptr && id == move_ptr && (move_item >= 0 || move_pending >= 0)) {
                // a held row: moving carries it; let go, it lands (a hold that did not move leaves its menu open)
                if (msg == WM_POINTERUPDATE) {
                    move_pointer(point.x, point.y);
                } else {
                    BOOL carried = move_item >= 0;
                    move_drop(msg == WM_POINTERUP);
                    list_down = list_drag = list_touch = FALSE;
                    move_ptr = 0;
                    if (!carried) bubble_release(-1, -1, TRUE);   // the hold's release: its menu stays
                }
                return 0;
            }
            if (msg == WM_POINTERDOWN) {
                if (opened && !list_down) {
                    move_reset();
                    move_ptr = 0;
                    bmove_pending = -1;
                    bmove_ptr = 0;
                    list_press(point.x, point.y, TRUE, id);
                    bubble_press(point.x, point.y);
                    if (bmove_can(press_item - act_base())) {   // a button held 500 ms lifts (BMOVE_TIMER)
                        bmove_pending = press_item - act_base();
                        bmove_ptr = id;
                        bmove_from = point;
                        SetTimer(bubble, BMOVE_TIMER, HOLD_MS, NULL);
                    }
                }
            } else if (!list_down || !list_touch || id != list_touch_id) {
                return 0;
            } else if (msg == WM_POINTERUPDATE) {
                list_move(point.y);
            } else if (msg == WM_POINTERUP) {
                bubble_release(point.x, point.y, list_release());
            } else {   // the system took the contact (a gesture): nothing was tapped
                list_release();
                bubble_release(-1, -1, TRUE);
            }
            return 0;
        }
        }
    } else if (wnd == pet) {
        switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_DROPFILES:   // only without the OLE drop target (drop_register)
            parcel_drop((HDROP)wp);
            DragFinish((HDROP)wp);
            return 0;
        case WM_SECRETARY_PASS:
            frame();   // applies the click-through the wheel asked for
            return 0;
        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP:
        case WM_POINTERCAPTURECHANGED: {
            DWORD type = 0;
            UINT32 id = LOWORD(wp);
            BOOL finger = get_pointer_type && get_pointer_type(id, &type) &&
                          (type == TOUCH_PT_TOUCH || type == TOUCH_PT_PEN);
            if (!finger && !(msg == WM_POINTERCAPTURECHANGED && touch_press && id == touch_id)) break;
            point = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (msg == WM_POINTERDOWN) {
                if (pressed || !pet_core || presence_hidden) return 0;
                touch_press = TRUE;
                touch_id = id;
                press_pet(point, FALSE);
            } else if (!touch_press || id != touch_id) {
                return 0;
            } else if (msg == WM_POINTERUPDATE) {
                move_from_press(point);
            } else if (msg == WM_POINTERUP) {
                release_pet(point);
            } else {   // the system took the contact (a gesture): put her down where the finger last was
                release_pet(press);
            }
            return 0;   // handled: Windows makes no mouse messages from it
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            point = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            input_forward_wheel(point, msg, wp);
            return 0;
        case WM_SECRETARY_BUTTON:
            point = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (wp == WM_LBUTTONDOWN) press_pet(point, TRUE);
            else if (wp == WM_LBUTTONUP) release_pet(point);
            else if (wp == WM_RBUTTONUP && !pressed) {
                secretary_dismiss();
                react(REACT_MENU);
                PostMessageW(g_main_wnd, WM_APP_SECRETARY_MENU, point.x, point.y);
            }
            return 0;
        case WM_LBUTTONDOWN:
            message_pos = GetMessagePos();
            press_pet((POINT){GET_X_LPARAM(message_pos), GET_Y_LPARAM(message_pos)}, FALSE);
            return 0;
        case WM_LBUTTONUP:
            message_pos = GetMessagePos();
            point = (POINT){GET_X_LPARAM(message_pos), GET_Y_LPARAM(message_pos)};
            release_pet(point);
            return 0;
        case WM_RBUTTONUP:
            secretary_dismiss();
            react(REACT_MENU);
            message_pos = GetMessagePos();
            PostMessageW(g_main_wnd, WM_APP_SECRETARY_MENU,
                         GET_X_LPARAM(message_pos), GET_Y_LPARAM(message_pos));
            return 0;
        case WM_SECRETARY_FRAME:
            InterlockedExchange(&frame_posted, 0);
            report_frame();
            frame();
            return 0;
        case WM_TIMER:
            report_frame();
            frame();
            return 0;
        case WM_DISPLAYCHANGE:
            if (update_monitor(anchor)) clamp_anchor();
            return 0;
        case WM_SETTINGCHANGE:
            update_animation();
            if (update_monitor(anchor)) clamp_anchor();
            return 0;
        }
    }
    if (msg == WM_CLOSE) { secretary_dismiss(); return 0; }
    return DefWindowProcW(wnd, msg, wp, lp);
}

BOOL secretary_has_focus(void)
{
    HWND wnd = bubble;
    return wnd && GetForegroundWindow() == wnd;
}

void secretary_shutdown(void)
{
    int extra;
    aware_stop();
    aware_hidden = dodge_pending = FALSE;
    opened = pressed = dragging = routed_press = route_mouse = FALSE;
    clear_hit_map();
    free(hit_maps[0].mask);
    free(hit_maps[1].mask);
    ZeroMemory(hit_maps, sizeof(hit_maps));
    pending_slot = -1;
    launch.exe = NULL;
    uia_cancel_browser_tab();
    stop_frame_timer();
    resize_fx_stop();
    watch_topmost(FALSE);
    drop_revoke();
    if (pet) DestroyWindow(pet);
    if (bubble) DestroyWindow(bubble);
    if (note) DestroyWindow(note);
    pet = bubble = note = NULL;
    note_on = FALSE;
    free_canvas(&note_canvas);
    free_canvas(&speech);
    free_canvas(&speech_frame);
    bubble_free_fonts();
    tween_free();
    free_canvas(&sprite);
    secretary_motion_close();
    if (pet_core) { tm_core_destroy(pet_core); free(pet_core); pet_core = NULL; }
    free(pose_pixels);
    pose_pixels = NULL;
    if (image) GdipDisposeImage(image);
    image = NULL;
    if (image_stream) image_stream->lpVtbl->Release(image_stream);
    image_stream = NULL;
    for (extra = 0; extra < SECRETARY_EXTRA_SHEETS; ++extra) {
        if (extra_images[extra]) GdipDisposeImage(extra_images[extra]);
        extra_images[extra] = NULL;
        if (extra_streams[extra]) extra_streams[extra]->lpVtbl->Release(extra_streams[extra]);
        extra_streams[extra] = NULL;
        extra_ready[extra] = FALSE;
    }
    if (gdiplus) GdiplusShutdown(gdiplus);
    gdiplus = 0;
}

static void resolve_art_path(WCHAR *path, const WCHAR *art)
{
    const WCHAR *ini = config_path(), *slash = wcsrchr(ini, L'\\');
    if ((art[0] && art[1] == L':') || art[0] == L'\\' || !slash)
        lstrcpynW(path, art, APP_PATH_MAX);
    else
        _snwprintf(path, APP_PATH_MAX, L"%.*ls%ls", (int)(slash - ini + 1), ini, art);
    path[APP_PATH_MAX - 1] = 0;
}

static BOOL load_tailmon_sheet(const WCHAR *name, GpImage **sheet, IStream **backing)
{
    HRSRC resource = FindResourceW(g_hinst, name, RT_RCDATA);
    const void *bytes = resource ? LockResource(LoadResource(g_hinst, resource)) : NULL;
    IStream *stream;
    LARGE_INTEGER start = {0};
    DWORD size;
    ULONG written;

    if (!bytes) return FALSE;
    size = SizeofResource(g_hinst, resource);
    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &stream))) return FALSE;
    if (FAILED(stream->lpVtbl->Write(stream, bytes, size, &written)) || written != size ||
        FAILED(stream->lpVtbl->Seek(stream, start, STREAM_SEEK_SET, NULL)) ||
        GdipLoadImageFromStream(stream, sheet) != Ok) {
        stream->lpVtbl->Release(stream);
        return FALSE;
    }
    *backing = stream;
    return TRUE;
}

static BOOL same_tailmon_pixels(GpImage *custom, const WCHAR *name)
{
    GpImage *bundled;
    IStream *backing;
    UINT w, h, bw, bh;
    BOOL match = FALSE;
    if (!load_tailmon_sheet(name, &bundled, &backing)) return FALSE;
    if (GdipGetImageWidth(custom, &w) == Ok && GdipGetImageHeight(custom, &h) == Ok &&
        GdipGetImageWidth(bundled, &bw) == Ok && GdipGetImageHeight(bundled, &bh) == Ok &&
        w == bw && h == bh && w <= 8192 && h <= 8192) {
        GpRect bounds = {0, 0, (INT)w, (INT)h};
        BitmapData a, b;
        if (GdipBitmapLockBits((GpBitmap *)custom, &bounds, ImageLockModeRead, PixelFormat32bppPARGB, &a) == Ok) {
            if (GdipBitmapLockBits((GpBitmap *)bundled, &bounds, ImageLockModeRead, PixelFormat32bppPARGB, &b) == Ok) {
                UINT y;
                match = TRUE;
                for (y = 0; match && y < h; ++y)
                    match = memcmp((BYTE *)a.Scan0 + (ptrdiff_t)y * a.Stride,
                                   (BYTE *)b.Scan0 + (ptrdiff_t)y * b.Stride, (size_t)w * sizeof(DWORD)) == 0;
                GdipBitmapUnlockBits((GpBitmap *)bundled, &b);
            }
            GdipBitmapUnlockBits((GpBitmap *)custom, &a);
        }
    }
    GdipDisposeImage(bundled);
    backing->lpVtbl->Release(backing);
    return match;
}

// Keep the same anchors for installations that still point to the original
// external Tailmon sheets. Embedded sheets can have different PNG encoding.
static BOOL is_tailmon_sheet(const WCHAR *path, const WCHAR *name, GpImage *sheet)
{
    HRSRC resource = name ? FindResourceW(g_hinst, name, RT_RCDATA) : NULL;
    const BYTE *bytes = resource ? LockResource(LoadResource(g_hinst, resource)) : NULL;
    BYTE buffer[8192];
    LARGE_INTEGER length;
    DWORD size, offset;
    BOOL match;
    HANDLE file;
    if (!bytes) return FALSE;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    size = SizeofResource(g_hinst, resource);
    match = GetFileSizeEx(file, &length) && length.QuadPart == size;
    for (offset = 0; match && offset < size;) {
        DWORD got, wanted = min((DWORD)sizeof(buffer), size - offset);
        match = ReadFile(file, buffer, wanted, &got, NULL) && got == wanted &&
                memcmp(buffer, bytes + offset, wanted) == 0;
        offset += wanted;
    }
    CloseHandle(file);
    return match || same_tailmon_pixels(sheet, name);
}

// [secretary] size changed (this PC, the web page or another device through zsync.c): the cell is drawn again at the
// new size, the brain keeps going, and the window moves so her ground point stays on the same screen spot.
static void resize_pet(void)
{
    SIZE old_size = sprite.size;
    int cw = 0, ch = 0, gx = 0, gy = 0;
    if (!species || !pet_core || !pet) return;
    tm_core_species_info(pet_core, &cw, &ch, &gx, &gy, NULL, NULL);
    if (!draw_sprite()) {
        app_log(L"secretary: could not draw her at size %d", g_cfg.secretary_size);
        return;
    }
    if (cw > 0 && ch > 0) {
        anchor.x += MulDiv(gx, old_size.cx, cw) - MulDiv(gx, sprite.size.cx, cw);
        anchor.y += MulDiv(gy, old_size.cy, ch) - MulDiv(gy, sprite.size.cy, ch);
        clamp_anchor();
        tm_core_set_position(pet_core, anchor.x, anchor.y);
    }
    painted_pose = -1;
    blend_ms = 0;
    sample_to = -1;
    measured = FALSE;
    tween_free();
    core_sync_view();
    app_log(L"secretary: size %d (%d %%)", g_cfg.secretary_size, SECRETARY_SIZE_PCT(g_cfg.secretary_size));
}

void secretary_config_changed(void)
{
    const WCHAR *art = g_cfg.secretary_sprite_sheet[0] ? g_cfg.secretary_sprite_sheet : g_cfg.secretary_image;
    BOOL tailmon = !*art;   // no owner art set: the bundled pet, now the species pack (Nyamo)
    BOOL atlas = tailmon || g_cfg.secretary_sprite_sheet[0] != 0;
    WCHAR path[APP_PATH_MAX] = L"";
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    DWORD styles = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    int extra;
    BOOL same_pet, resizes;

    if (!g_cfg.secretary_enabled) {
        secretary_shutdown();
        return;
    }
    aware_start();
    if (!tailmon) resolve_art_path(path, art);
    same_pet = pet && use_atlas == atlas && _wcsicmp(image_path, path) == 0 &&
               memcmp(extra_settings, g_cfg.secretary_extra, sizeof(extra_settings)) == 0;
    resizes = same_pet && species && (drawn_size != g_cfg.secretary_size ||
                                      (resize_fx_on && resize_fx_size != g_cfg.secretary_size));
    if (!bubble_writes) {
        // The account's sync (zsync.c) and the settings watcher's reload after it arrive some seconds after a change on the
        // web page, while the bubble may be in use: it stays open and draws the new settings (Kim 2026-12-06: "when i edit
        // aimon bubble layout, applying is slow so when i immediately open bubble it's closed"). A change to her art or size
        // moves her and so closes it, as before; the bubble's own quick settings (bubble_writes) keep it open too.
        pending_slot = -1;
        if (opened && same_pet && !resizes) refresh_bubble();
        else secretary_dismiss();
    }
    update_animation();
    if (same_pet) {
        if (resizes) start_resize();
        return;
    }
    secretary_shutdown();
    use_atlas = atlas;
    species = tailmon;
    {
        TmPlatform platform = core_platform();
        pet_core = tm_core_create(&platform);
        if (!pet_core) goto fail;
        secretary_motion_bind(pet_core);
    }
    if (GdiplusStartup(&gdiplus, &input, NULL) != Ok) goto fail;
    if (species) {
        // the pack carries every drawing; no sheet to load
    } else if (GdipLoadImageFromFile(path, &image) != Ok) {
        goto fail;
    }
    ZeroMemory(tailmon_art, sizeof(tailmon_art));
    tailmon_art[0] = !species && atlas && is_tailmon_sheet(path, L"TAILMON_POSES", image);
    lstrcpynW(image_path, path, APP_PATH_MAX);
    CopyMemory(extra_settings, g_cfg.secretary_extra, sizeof(extra_settings));
    for (extra = 0; atlas && !species && extra < SECRETARY_EXTRA_SHEETS; ++extra) {
        if (extra_settings[extra][0]) {
            resolve_art_path(path, extra_settings[extra]);
            if (GdipLoadImageFromFile(path, &extra_images[extra]) != Ok)
                app_log(L"secretary: could not read animation sheet %ls", path);
            else
                tailmon_art[extra + 1] = is_tailmon_sheet(path, tailmon_sheets[extra], extra_images[extra]);
        } else if (tailmon && tailmon_sheets[extra]) {
            if (!load_tailmon_sheet(tailmon_sheets[extra], &extra_images[extra], &extra_streams[extra]))
                app_log(L"secretary: could not read bundled animation sheet %ls", tailmon_sheets[extra]);
            else
                tailmon_art[extra + 1] = TRUE;
        }
    }
    if (!positioned) {
        DWORD bytes = sizeof(anchor);
        moved = read_registry(HKEY_CURRENT_USER, POSITION_KEY, L"Position", REG_BINARY,
                              &anchor, &bytes) && bytes == sizeof(anchor);
        if (!moved) GetCursorPos(&anchor);
    }
    if (!update_monitor(anchor)) goto fail;
    if (!positioned && !moved) {
        anchor.x = work.right - sprite.size.cx - px(27);
        anchor.y = work.bottom - layout_height() - px(25);
    }
    clamp_anchor();
    if (!positioned) home = anchor;
    positioned = TRUE;
    pet = CreateWindowExW(styles | WS_EX_NOACTIVATE, SECRETARY_PET_CLASS, L"Desktop secretary", WS_POPUP,
                          0, 0, 0, 0, NULL, NULL, g_hinst, NULL);
    bubble = CreateWindowExW(styles, BUBBLE_CLASS, L"Secretary shortcuts", WS_POPUP,
                             0, 0, 0, 0, NULL, NULL, g_hinst, NULL);
    note = CreateWindowExW(styles | WS_EX_NOACTIVATE, BUBBLE_CLASS, L"Secretary schedule card", WS_POPUP,
                           0, 0, 0, 0, NULL, NULL, g_hinst, NULL);
    if (!pet || !bubble || !note) goto fail;
    born = animation_now();
    reaction = REACT_NONE;
    command_pose = 0;
    last_yawn = born - 90000;
    last_activity = born;
    pulse = born - 300;
    last_hint = born - 400;
    /* Start the brain at this moment and anchor, with the same seed source the
     * old engine used. Flags follow the settings the paint path already uses. */
    tm_core_set_flags(pet_core, animate ? 1 : 0, use_atlas ? 1 : 0,
                      g_cfg.secretary_roam, g_cfg.secretary_play,
                      g_cfg.secretary_react, g_cfg.secretary_enabled);
    tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, core_dpi(),
                        (uint32_t)frame_interval_us);
    tm_core_start(pet_core, born, anchor.x, anchor.y);
    tm_core_set_seed(pet_core, (born ^ GetCurrentProcessId() ^ GetCurrentThreadId()) | 1);
    tm_core_set_weather(pet_core, weather_mood);
    core_sync_view();
    if (presence_hidden) { tm_core_vanish(pet_core); core_sync_view(); }   // rebuilt while away, or not hers yet
    offscreen = presence_hidden;
    frame();
    drop_register();
    if (!presence_hidden) ShowWindow(pet, SW_SHOWNOACTIVATE);
    start_frame_timer();
    watch_topmost(TRUE);
    return;
fail:
    secretary_shutdown();
    launch_error(TX(T_SEC_NO_SHOW));
}

void secretary_init(void)
{
    WNDCLASSW cls = {0};
    FARPROC fn = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    CopyMemory(&process_path, &fn, sizeof(process_path));
    fn = dwm ? GetProcAddress(dwm, "DwmGetCompositionTimingInfo") : NULL;
    CopyMemory(&dwm_timing, &fn, sizeof(dwm_timing));
    fn = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerType");   // Windows 8+: touch on her
    CopyMemory(&get_pointer_type, &fn, sizeof(get_pointer_type));
    cls.hInstance = g_hinst;
    cls.lpfnWndProc = secretary_proc;
    QueryPerformanceFrequency(&animation_frequency);
    // The system hand cursor is Vim's signal to pause on links.
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.lpszClassName = SECRETARY_PET_CLASS;
    if (!RegisterClassW(&cls)) return;
    cls.hCursor = LoadCursorW(NULL, IDC_HAND);
    cls.lpszClassName = BUBBLE_CLASS;
    if (!RegisterClassW(&cls)) return;
    secretary_config_changed();
}

// ---------------------------------------------------------------------------
// One device at a time (tailmon_presence.c, UI thread)

// The account's active form (docs/SPECIES.md 8): record what it wants and let aimon_packs.c fetch its pack. Always
// asked, even when it is the form on screen: only the latest request may land (aimon_packs.c drops older downloads).
void secretary_set_active_form(const char *form, const char *line, int stage, const char *pet)
{
    if (!form || !*form) return;
    if (!pet) pet = "";
    if (strcmp(pet, active_pet) != 0) evolve_next = FALSE;                     // another pet: a switch, not growth
    else if (*pet && active_stage >= 0 && stage > active_stage) evolve_next = TRUE;
    else if (*pet && active_stage >= 0 && stage < active_stage) evolve_next = TRUE;   // degenerated after a battle (docs/SPECIES.md 4.3): the same effect for the drop
    snprintf(active_pet, sizeof(active_pet), "%s", pet);
    active_stage = stage;
    snprintf(requested_form, sizeof(requested_form), "%s", form);
    aimon_packs_want(form, line, stage);
}

static void swap_clear(void)
{
    free(swap_pack);
    free(swap_clips);
    swap_pack = NULL;
    swap_clips = NULL;
    swap_pack_len = swap_clips_len = 0;
    swap_form[0] = 0;
    swap_pending = FALSE;
}

// Swap the species in place now, keeping the brain (position, facing, presence); the cell follows the form's canvas
// and the window moves by the pivot. The new clips start from the stand hub. Nyamo's bundled pack when `pack` is NULL.
static void swap_species_now(const char *form, const void *pack, size_t pack_len, const char *clips, size_t clips_len)
{
    BOOL ok = FALSE;
    char old_form[40];
    int old_cw = 0, old_ch = 0, old_px = 0, old_py = 0, odx, ody;
    int new_cw = 0, new_ch = 0, new_px = 0, new_py = 0;
    SIZE old_size;
    if (!form || !*form || !species || !pet_core || !pet) return;
    if (strcmp(active_form, form) == 0) return;                     // already showing it
    snprintf(old_form, sizeof(old_form), "%s", active_form);
    // The pivot is the ground contact; canvas sizes differ per stage (112/128/160, docs/ANIMATION.md 2), so the
    // window moves to keep that point of her on the same screen spot after the swap.
    tm_core_species_info(pet_core, &old_cw, &old_ch, &old_px, &old_py, NULL, NULL);
    if (strcmp(form, "nyamo") == 0)
        ok = secretary_motion_open_species(g_hinst, sprite.size.cx, sprite.size.cy);
    else if (pack && pack_len && clips && clips_len)
        ok = secretary_motion_open_species_file(pack, pack_len, clips, clips_len, sprite.size.cx, sprite.size.cy);
    if (!ok) {
        app_log(L"secretary: could not load form %hs; keeping %hs", form, old_form);
        // The failed open left the core's pack pointing at freed bytes: re-open the form that was showing.
        if (strcmp(old_form, "nyamo") == 0)
            secretary_motion_open_species(g_hinst, sprite.size.cx, sprite.size.cy);
        else if (active_pack && active_clips)
            secretary_motion_open_species_file(active_pack, active_pack_len, active_clips, active_clips_len,
                                               sprite.size.cx, sprite.size.cy);
        tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, core_dpi(), (uint32_t)frame_interval_us);
        return;
    }
    // Keep the applied pack so a later rebuild re-opens this form, not Nyamo.
    free(active_pack);
    free(active_clips);
    active_pack = NULL;
    active_clips = NULL;
    active_pack_len = active_clips_len = 0;
    if (strcmp(form, "nyamo") != 0 && pack && pack_len && clips && clips_len) {
        active_pack = malloc(pack_len);
        active_clips = (char *)malloc(clips_len);
        if (active_pack && active_clips) {
            memcpy(active_pack, pack, pack_len);
            memcpy(active_clips, clips, clips_len);
            active_pack_len = pack_len;
            active_clips_len = clips_len;
        } else {
            free(active_pack);
            free(active_clips);
            active_pack = NULL;
            active_clips = NULL;
        }
    }
    snprintf(active_form, sizeof(active_form), "%s", form);
    old_size = sprite.size;
    tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, core_dpi(), (uint32_t)frame_interval_us);
    tm_core_species_info(pet_core, &new_cw, &new_ch, &new_px, &new_py, NULL, NULL);
    if (new_cw > 0 && new_cw != form_canvas) {   // another stage: a cell of its own size, rebuilt around the pack
        form_canvas = new_cw;
        if (!draw_sprite()) app_log(L"secretary: could not rebuild the cell for form %hs", form);
    }
    if (old_cw > 0 && old_ch > 0 && new_cw > 0 && new_ch > 0) {
        odx = MulDiv(old_px, old_size.cx, old_cw);
        ody = MulDiv(old_py, old_size.cy, old_ch);
        odx = odx - MulDiv(new_px, sprite.size.cx, new_cw);
        ody = ody - MulDiv(new_py, sprite.size.cy, new_ch);
        anchor.x += odx;
        anchor.y += ody;
        clamp_anchor();
        tm_core_set_position(pet_core, anchor.x, anchor.y);
    }
    painted_pose = -1;
    blend_ms = 0;
    sample_to = -1;
    measured = FALSE;
    tween_free();
    app_log(L"secretary: now showing form %hs", active_form);
}

// The active form's pack is ready (aimon_packs.c, UI thread; the caller frees `pack` and `clips` after this). On
// screen she teleports out first and frame() swaps the pack when the effect has hidden her, then the new form
// teleports in at the same spot; hidden or away, the pack is swapped at once.
void secretary_apply_pack(const char *form, const void *pack, size_t pack_len, const char *clips, size_t clips_len)
{
    BOOL evolve;
    if (!form || !*form || !species || !pet_core || !pet) return;   // nothing built yet; the next refresh retries
    if (swap_pending && strcmp(swap_form, form) == 0) return;      // already on its way
    if (strcmp(active_form, form) == 0) {
        if (swap_pending) {   // switched back while she was teleporting out: the same form comes back in
            swap_clear();
            if (tm_core_morphing(pet_core)) tm_core_morph_in(pet_core);
            core_sync_view();
        }
        return;
    }
    swap_clear();
    evolve = evolve_next;   // one evolution per growth, shown or not
    evolve_next = FALSE;
    if (presence_hidden || offscreen || IsIconic(pet) || !IsWindowVisible(pet)) {
        swap_species_now(form, pack, pack_len, clips, clips_len);
        return;
    }
    if (strcmp(form, "nyamo") != 0 && pack && pack_len && clips && clips_len) {
        swap_pack = malloc(pack_len);
        swap_clips = (char *)malloc(clips_len);
        if (!swap_pack || !swap_clips) {   // no copy: swap without the effect
            swap_clear();
            swap_species_now(form, pack, pack_len, clips, clips_len);
            return;
        }
        memcpy(swap_pack, pack, pack_len);
        memcpy(swap_clips, clips, clips_len);
        swap_pack_len = pack_len;
        swap_clips_len = clips_len;
    }
    snprintf(swap_form, sizeof(swap_form), "%s", form);
    swap_pending = TRUE;
    secretary_dismiss();
    if (evolve) {   // the same pet grew up: the evolution (docs/ANIMATION.md 7), else the teleport
        tm_core_evolve_out(pet_core);
        app_log(L"secretary: %hs evolves into %hs", active_form, form);
    } else {
        tm_core_morph_out(pet_core);
        app_log(L"secretary: %hs teleports out for form %hs", active_form, form);
    }
    core_sync_view();
}

// frame(): the form switch's pack goes in once her teleport out has hidden her (or at once when it was cancelled).
static void swap_step(void)
{
    BOOL ready;
    if (!swap_pending || !pet_core) return;
    ready = tm_core_morph_ready(pet_core);
    if (!ready && tm_core_morphing(pet_core)) return;
    {
        char form[40];
        void *pack = swap_pack;
        char *clips = swap_clips;
        size_t pack_len = swap_pack_len, clips_len = swap_clips_len;
        snprintf(form, sizeof(form), "%s", swap_form);
        swap_pack = NULL;
        swap_clips = NULL;
        swap_clear();
        swap_species_now(form, pack, pack_len, clips, clips_len);
        free(pack);
        free(clips);
    }
    if (ready) tm_core_morph_in(pet_core);
    core_sync_view();
}

const char *secretary_active_form(void) { return active_form; }

// The summon widget's picture (aimon_widget.c, UI thread): the shown form's standing drawing, premultiplied BGRA at the
// pack's size, malloc'd (the caller frees). NULL before the pet is built or for an owner-made sheet.
DWORD *secretary_still_picture(int *width, int *height)
{
    int frame, w = 0, h = 0;
    DWORD *pixels;
    if (!pet_core || !species) return NULL;
    frame = tm_core_still_frame(pet_core);
    tm_motion_size(pet_core, &w, &h);
    if (frame < 0 || w <= 0 || h <= 0) return NULL;
    pixels = (DWORD *)calloc((size_t)w * h, sizeof(DWORD));
    if (!pixels) return NULL;
    if (!tm_motion_paint(pet_core, (uint32_t)frame, 0, (uint32_t *)pixels, w, h)) { free(pixels); return NULL; }
    *width = w;
    *height = h;
    return pixels;
}
const char *secretary_requested_form(void) { return requested_form; }

void secretary_presence_leave(BOOL teleport)
{
    if (presence_hidden && (teleport || offscreen)) return;
    presence_hidden = TRUE;
    clear_hit_map();
    if (!pet_core) { offscreen = TRUE; tailmon_presence_offscreen(); return; }
    touch_press = routed_press = FALSE;
    if (GetCapture() == pet) ReleaseCapture();
    secretary_dismiss();
    if (teleport) {
        tm_core_leave(pet_core);
    } else {
        tm_core_vanish(pet_core);
        if (pet && IsWindowVisible(pet)) ShowWindow(pet, SW_HIDE);
    }
    core_sync_view();
}

// Summoned to this PC while she is already its and shown: bring her back when nothing of her is on a monitor
// (dragged onto a monitor that went away, a walk that ended outside the desktop, a hidden window).
void secretary_presence_recall(void)
{
    RECT r;
    POINT mid, cursor;
    BOOL on_screen;
    if (!pet_core || presence_hidden || !pet) return;
    on_screen = !offscreen && IsWindowVisible(pet) && GetWindowRect(pet, &r);
    if (on_screen) {
        mid.x = r.left + (r.right - r.left) / 2;
        mid.y = r.top + (r.bottom - r.top) / 2;
        on_screen = MonitorFromPoint(mid, MONITOR_DEFAULTTONULL) != NULL;
    }
    if (on_screen) return;
    app_log(L"tailmon: off every monitor, walking her back in");
    if (!GetCursorPos(&cursor)) cursor = anchor;
    update_monitor(cursor);   // the monitor in use now, not the one she was last on
    secretary_dismiss();
    tm_core_arrive(pet_core, -1);
    core_sync_view();
}

BOOL secretary_presence_offscreen(void)
{
    return presence_hidden && (offscreen || !pet_core);
}

// Movement thread, before a wheel goes out (secretary_wheel_passthrough in common.h).
void secretary_wheel_passthrough(POINT at)
{
    DWORD start;
    if (!pet || !route_mouse) return;
    if (at.x < InterlockedCompareExchange(&pet_box[0], 0, 0) || at.y < InterlockedCompareExchange(&pet_box[1], 0, 0) ||
        at.x >= InterlockedCompareExchange(&pet_box[2], 0, 0) || at.y >= InterlockedCompareExchange(&pet_box[3], 0, 0))
        return;
    InterlockedExchange(&wheel_until, (LONG)(GetTickCount() + 1500));
    if (InterlockedCompareExchange(&pet_passing, 0, 0)) return;
    PostMessageW(pet, WM_SECRETARY_PASS, 0, 0);
    // A short wait: the wheel must not reach Chromium while she still covers its page.
    for (start = GetTickCount(); !InterlockedCompareExchange(&pet_passing, 0, 0) && GetTickCount() - start < 40;)
        Sleep(1);
}

void secretary_presence_arrive(const char *state_json, BOOL teleport)
{
    if (!presence_hidden) return;
    presence_hidden = FALSE;
    if (!pet_core) return;
    if (teleport) {
        if (state_json && *state_json) tm_core_load_state(pet_core, state_json);
        if (!aware_hidden) tm_core_arrive(pet_core, -1);   // covered by a full screen: hide_step brings her in when it is gone
    } else if (!aware_hidden) {
        tm_core_resume_here(pet_core);
    }
    parcel_arrived();   // with her bag, when there are files in it
    core_sync_view();
}

int secretary_presence_state(char *buf, int cap)
{
    if (!pet_core || !buf || cap <= 0) return 0;
    return (int)tm_core_save_state(pet_core, buf, (size_t)cap);
}

BOOL secretary_presence_hidden(void)
{
    return presence_hidden;
}

// Parcels: the core's bag (tailmon_core.h tm_core_parcel). Nothing while she is not shown.
void secretary_parcel(int phase)
{
    if (!pet_core || (presence_hidden && phase != 0)) return;
    tm_core_parcel(pet_core, phase);
    core_sync_view();
}

int secretary_parcel_state(void)
{
    return pet_core && !presence_hidden ? tm_core_parcel_state(pet_core) : 0;
}

// A point just beside her, where a menu for her opens (the file's device choice).
BOOL secretary_pet_anchor(POINT *at)
{
    if (!pet_core || presence_hidden || offscreen || !pet || !IsWindowVisible(pet)) return FALSE;
    ensure_measured();
    at->x = pet_at.x + sprite_bounds.right;
    at->y = pet_at.y + layout_height() / 2;
    return TRUE;
}

// Where her sprite is on screen (the 메모 panel opens to her side and, with no room there, to the other one).
BOOL secretary_pet_bounds(RECT *r)
{
    POINT at;
    if (!secretary_pet_anchor(&at)) return FALSE;
    r->left = pet_at.x + sprite_bounds.left;
    r->top = pet_at.y + sprite_bounds.top;
    r->right = pet_at.x + sprite_bounds.right;
    r->bottom = pet_at.y + sprite_bounds.bottom;
    return TRUE;
}

// ---------------------------------------------------------------------------
// Card menus: the tray menu and the recorder's choice menu drawn like the bubble (a rounded card with a soft shadow, the
// bubble's theme: dark or light, accent, High Contrast), instead of TrackPopupMenu. It walks an HMENU (text, "\taccel",
// checked, grayed, separators, submenus), so any menu built for TrackPopupMenu can be shown. Modal: it runs its own
// message loop (the pet and the hooks go on) and returns the chosen command id, or 0.
#define CM_MAX 24
#define CM_ITEM_H AT_MENU_ITEM_H
#define CM_SEP_H AT_MENU_SEP_H
#define CM_PAD AT_MENU_PAD
#define CM_SIDE AT_MENU_SIDE           // the window's room for the shadow
#define CM_TOP AT_MENU_TOP
#define CM_BOTTOM AT_MENU_BOTTOM
#define CM_R AT_R_CARD

typedef struct {
    UINT id;
    WCHAR text[96], accel[24];
    WCHAR key;               // the "&x" mnemonic, upper case, 0 none
    BOOL sep, off, checked;
    HMENU sub;
    int top, h;              // 96-dpi, inside the card
} CardItem;

typedef struct {
    CardItem it[CM_MAX];
    int n, w, h;             // card width and the list's height (96-dpi)
    HWND wnd;
    Canvas canvas;
    UINT dpi;
    int hover, focus, down;
    BOOL focus_vis, done, quit, motion;
    UINT result;
    DWORD born;
    POINT at;                // the window's origin (screen px)
    HWND front;              // the foreground window when it opened
} CardMenu;

static void (*card_shot_hook)(CardMenu *);   // bubble_preview: draw and leave without showing
static BOOL card_everything_closed;   // an outside click or Esc at the top: every open level goes
#define CARD_CLASS L"AimonCardMenu"

static void card_load(CardMenu *m, HMENU menu)
{
    int i, count = GetMenuItemCount(menu);
    m->n = 0;
    for (i = 0; i < count && m->n < CM_MAX; ++i) {
        MENUITEMINFOW mii;
        WCHAR raw[160], *tab, *from, *to;
        CardItem *c = &m->it[m->n];
        ZeroMemory(&mii, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
        mii.dwTypeData = raw;
        mii.cch = 159;
        raw[0] = 0;
        if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &mii)) continue;
        ZeroMemory(c, sizeof(*c));
        if (mii.fType & MFT_SEPARATOR) {
            if (m->n == 0) continue;
            c->sep = TRUE;
            ++m->n;
            continue;
        }
        raw[159] = 0;
        tab = wcschr(raw, L'\t');
        if (tab) { *tab++ = 0; lstrcpynW(c->accel, tab, 24); }
        for (from = to = raw; *from; ++from) {   // "&x" marks the mnemonic, "&&" is an ampersand
            if (*from == L'&' && from[1]) {
                ++from;
                if (*from != L'&' && !c->key) c->key = (WCHAR)towupper(*from);
            }
            *to++ = *from;
        }
        *to = 0;
        lstrcpynW(c->text, raw, 96);
        c->id = mii.wID;
        c->sub = mii.hSubMenu;
        c->off = (mii.fState & (MFS_GRAYED | MFS_DISABLED)) != 0;
        c->checked = (mii.fState & MFS_CHECKED) != 0;
        ++m->n;
    }
    while (m->n && m->it[m->n - 1].sep) --m->n;
}

static BOOL card_pickable(const CardMenu *m, int i)
{
    return i >= 0 && i < m->n && !m->it[i].sep && !m->it[i].off;
}

static void card_paint(CardMenu *m, BYTE opacity)
{
    GpGraphics *g = m->canvas.graphics;
    GpSolidFill *brush;
    UINT saved = dpi;
    int i, right = CM_SIDE + m->w, bottom = CM_TOP + m->h + 2 * CM_PAD;
    POINT at = m->at;
    dpi = m->dpi;
    GdipGraphicsClear(g, 0);
    if (!bubble_fonts() || GdipCreateSolidFill(bt->surface, &brush) != Ok) goto done;
    for (i = 10; i >= 1; --i)
        fill96(g, brush, CM_SIDE - i * 0.8, CM_TOP + 3 - i * 0.4, right + i * 0.8, bottom + 2 + i * 1.0, CM_R + i * 0.8,
               (ARGB)bt->shadow << 24);
    fill96(g, brush, CM_SIDE, CM_TOP, right, bottom, CM_R, bt->surface);
    stroke96(g, CM_SIDE, CM_TOP, right, bottom, CM_R, bt->hc ? 2 : 1, bt->line);
    for (i = 0; i < m->n; ++i) {
        const CardItem *c = &m->it[i];
        double t = CM_TOP + CM_PAD + c->top, l = CM_SIDE + CM_PAD, r = right - CM_PAD, b = t + c->h;
        BOOL lit = !c->sep && !c->off && (i == m->hover || (m->focus_vis && i == m->focus));
        BOOL pressed = lit && i == m->down;
        ARGB ink = c->off ? bt->ink3 : bt->ink;
        if (c->sep) {
            fill96(g, brush, l + 8, t + c->h / 2.0, r - 8, t + c->h / 2.0 + 1, 0.5, bt->line);
            continue;
        }
        if (lit) {
            fill96(g, brush, l, t + 1, r, b - 1, AT_R_SM, bt->hc ? bt->acc : pressed ? bt->acc_soft : bt->press);
            if (bt->hc) ink = bt->acc_ink;
            if (m->focus_vis && i == m->focus) stroke96(g, l, t + 1, r, b - 1, AT_R_SM, bt->hc ? 3 : 2, bt->hc ? bt->acc_ink : bt->acc);
        }
        if (c->checked) {
            if (font_icon) text96(g, brush, font_icon, format_center, L"\xE73E", l + 4, t, 24, c->h, lit && bt->hc ? bt->acc_ink : bt->acc);
            else text96(g, brush, font_strong, format_center, L"v", l + 4, t, 24, c->h, bt->acc);
        }
        text96(g, brush, font_row, format_left, c->text, l + 30, t, r - l - 30 - (c->accel[0] ? 70 : 0) - (c->sub ? 22 : 8), c->h, ink);
        if (c->accel[0] && !c->sub)
            text96(g, brush, font_small, format_left, c->accel, r - 8 - 62, t, 62, c->h, lit && bt->hc ? ink : bt->ink3);
        if (c->sub) {
            if (font_icon) text96(g, brush, font_icon, format_center, L"\xE76C", r - 26, t, 20, c->h, ink);
            else text96(g, brush, font_strong, format_center, L">", r - 26, t, 20, c->h, ink);
        }
    }
    GdipDeleteBrush((GpBrush *)brush);
done:
    dpi = saved;
    present(m->wnd, &m->canvas, at, opacity);
}

static int card_item_at(const CardMenu *m, int x, int y)   // client px
{
    int i;
    double sx = (double)x * 96.0 / m->dpi - CM_SIDE, sy = (double)y * 96.0 / m->dpi - CM_TOP - CM_PAD;
    if (sx < CM_PAD || sx > m->w - CM_PAD) return -1;
    for (i = 0; i < m->n; ++i)
        if (sy >= m->it[i].top && sy < m->it[i].top + m->it[i].h) return card_pickable(m, i) ? i : -1;
    return -1;
}

static UINT card_run(HMENU menu, POINT at, HWND owner, BOOL submenu, int level);

// Choose item i: a command ends the menu; a submenu opens beside the card and returns what was chosen there.
static void card_choose(CardMenu *m, int i, int level)
{
    CardItem *c = &m->it[i];
    if (!card_pickable(m, i)) return;
    if (c->sub) {
        POINT sub_at = {m->at.x + MulDiv(CM_SIDE + m->w - 6, (int)m->dpi, 96),
                        m->at.y + MulDiv(CM_TOP + CM_PAD + c->top - CM_PAD, (int)m->dpi, 96)};
        UINT cmd;
        m->focus_vis = TRUE;
        card_paint(m, 255);
        cmd = card_run(c->sub, sub_at, NULL, TRUE, level + 1);
        SetCapture(m->wnd);
        if (cmd || card_everything_closed) { m->result = cmd; m->done = TRUE; }
        else card_paint(m, 255);
        return;
    }
    bubble_sound(TONE_TAP);
    m->result = c->id;
    m->done = TRUE;
}

static void card_move(CardMenu *m, int step)
{
    int i = m->focus, tries;
    for (tries = 0; tries < m->n; ++tries) {
        i += step;
        if (i < 0) i = m->n - 1;
        if (i >= m->n) i = 0;
        if (card_pickable(m, i)) { m->focus = i; break; }
    }
    m->focus_vis = TRUE;
    m->hover = -1;
    card_paint(m, 255);
}

static LRESULT CALLBACK card_proc(HWND wnd, UINT message, WPARAM wp, LPARAM lp)
{
    CardMenu *m = (CardMenu *)GetWindowLongPtrW(wnd, GWLP_USERDATA);
    if (!m) return DefWindowProcW(wnd, message, wp, lp);
    switch (message) {
    case WM_NCHITTEST: return HTCLIENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        int over = card_item_at(m, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (over != m->hover) {
            m->hover = over;
            if (over >= 0) { m->focus = over; m->focus_vis = FALSE; }
            card_paint(m, 255);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), over = card_item_at(m, x, y);
        RECT cr;
        GetClientRect(wnd, &cr);
        if (x < 0 || y < 0 || x >= cr.right || y >= cr.bottom) {   // outside: close everything
            card_everything_closed = TRUE;
            m->done = TRUE;
            return 0;
        }
        m->down = over;
        card_paint(m, 255);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        int over = card_item_at(m, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)), was = m->down;
        m->down = -1;
        if (over >= 0 && over == was) card_choose(m, over, 0);
        else card_paint(m, 255);
        return 0;
    }
    case WM_MOUSEWHEEL: return 0;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED: return 0;
    case WM_TIMER:
        if (wp == 1) {   // the opening fade
            DWORD age = GetTickCount() - m->born;
            BYTE opacity = age >= 90 ? 255 : (BYTE)(60 + 195 * age / 90);
            card_paint(m, opacity);
            if (age >= 90) KillTimer(wnd, 1);
        } else if (wp == 2) {   // a click or Alt+Tab elsewhere, or Esc while another window has the keys
            HWND fg = GetForegroundWindow();
            if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) && GetTickCount() - m->born > 200) {
                card_everything_closed = TRUE;
                m->done = TRUE;
            } else if (fg && fg != m->front && fg != wnd && GetWindowThreadProcessId(fg, NULL) != GetCurrentThreadId() &&
                       GetTickCount() - m->born > 300) {
                card_everything_closed = TRUE;
                m->done = TRUE;
            }
        }
        return 0;
    }
    return DefWindowProcW(wnd, message, wp, lp);
}

static BOOL card_key(CardMenu *m, WPARAM vk, int level)
{
    int i;
    switch (vk) {
    case VK_ESCAPE:
        if (level == 0) card_everything_closed = TRUE;
        m->done = TRUE;
        return TRUE;
    case VK_LEFT:
        if (level > 0) { m->done = TRUE; return TRUE; }
        return TRUE;
    case VK_UP: card_move(m, -1); return TRUE;
    case VK_DOWN:
    case VK_TAB: card_move(m, 1); return TRUE;
    case VK_HOME: m->focus = m->n; card_move(m, 1); return TRUE;
    case VK_END: m->focus = -1; card_move(m, -1); return TRUE;
    case VK_RIGHT:
        if (card_pickable(m, m->focus) && m->it[m->focus].sub) card_choose(m, m->focus, level);
        return TRUE;
    case VK_RETURN:
    case VK_SPACE:
        if (card_pickable(m, m->focus)) card_choose(m, m->focus, level);
        return TRUE;
    }
    for (i = 0; i < m->n; ++i)
        if (m->it[i].key && m->it[i].key == (WCHAR)vk && card_pickable(m, i)) {
            card_choose(m, i, level);
            return TRUE;
        }
    return FALSE;
}

static UINT card_run(HMENU menu, POINT at, HWND owner, BOOL submenu, int level)
{
    static BOOL registered;
    CardMenu *m = (CardMenu *)calloc(1, sizeof(CardMenu));
    HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info), {0}, {0}, 0};
    GpGraphics *measure = NULL;
    Canvas scratch = {0};
    UINT result = 0;
    UINT saved = dpi;
    int i, y = 0, width, height, win_w, win_h;
    (void)owner;
    if (!m) return 0;
    if (!registered) {
        WNDCLASSW cls = {0};
        cls.hInstance = g_hinst;
        cls.lpfnWndProc = card_proc;
        cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
        cls.lpszClassName = CARD_CLASS;
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { free(m); return 0; }
        registered = TRUE;
    }
    m->dpi = dpi_for_monitor(mon);
    if (GetMonitorInfoW(mon, &info) == 0) SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0);
    card_load(m, menu);
    if (!m->n) { free(m); return 0; }
    if (!submenu && !card_shot_hook) make_theme();
    // measure the labels with the menu's own dpi
    dpi = m->dpi;
    if (!make_canvas(&scratch, 8, 8) || !bubble_fonts()) { dpi = saved; free_canvas(&scratch); free(m); return 0; }
    measure = scratch.graphics;
    width = 200;
    for (i = 0; i < m->n; ++i) {
        CardItem *c = &m->it[i];
        c->top = y;
        c->h = c->sep ? CM_SEP_H : CM_ITEM_H;
        y += c->h;
        if (!c->sep) {
            int need = 30 + (int)text_width96(measure, font_row, c->text) + (c->accel[0] ? 70 : 0) + (c->sub ? 30 : 22);
            if (need > width) width = need;
        }
    }
    free_canvas(&scratch);
    dpi = saved;
    if (width > 420) width = 420;
    height = y;
    m->w = width + 2 * CM_PAD;
    m->h = height;
    win_w = MulDiv(m->w + 2 * CM_SIDE, (int)m->dpi, 96);
    win_h = MulDiv(CM_TOP + height + 2 * CM_PAD + CM_BOTTOM, (int)m->dpi, 96);
    // the card's corner at the point (the window has the shadow's room); flip when it would leave the work area
    m->at.x = at.x - MulDiv(CM_SIDE, (int)m->dpi, 96);
    m->at.y = at.y - MulDiv(CM_TOP, (int)m->dpi, 96);
    if (m->at.x + win_w > info.rcWork.right + MulDiv(CM_SIDE, (int)m->dpi, 96))
        m->at.x = submenu ? at.x - MulDiv(6 + m->w, (int)m->dpi, 96) - MulDiv(CM_SIDE, (int)m->dpi, 96)
                          : info.rcWork.right - win_w + MulDiv(CM_SIDE, (int)m->dpi, 96);
    if (m->at.y + win_h > info.rcWork.bottom + MulDiv(CM_BOTTOM, (int)m->dpi, 96))
        m->at.y = submenu ? info.rcWork.bottom - win_h + MulDiv(CM_BOTTOM, (int)m->dpi, 96)
                          : at.y - win_h + MulDiv(CM_BOTTOM + CM_TOP, (int)m->dpi, 96);
    if (m->at.x < info.rcWork.left - MulDiv(CM_SIDE, (int)m->dpi, 96)) m->at.x = info.rcWork.left - MulDiv(CM_SIDE, (int)m->dpi, 96);
    if (m->at.y < info.rcWork.top - MulDiv(CM_TOP, (int)m->dpi, 96)) m->at.y = info.rcWork.top - MulDiv(CM_TOP, (int)m->dpi, 96);
    if (!make_canvas(&m->canvas, win_w, win_h)) { free(m); return 0; }
    m->wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, CARD_CLASS, L"Aimon menu",
                             WS_POPUP, m->at.x, m->at.y, win_w, win_h, NULL, NULL, g_hinst, NULL);
    if (!m->wnd) { free_canvas(&m->canvas); free(m); return 0; }
    SetWindowLongPtrW(m->wnd, GWLP_USERDATA, (LONG_PTR)m);
    m->hover = m->down = -1;
    m->focus = -1;
    m->front = GetForegroundWindow();
    m->born = GetTickCount();
    {   // reduced motion: no opening fade while Windows' animation effects are off
        BOOL fx = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &fx, 0);
        m->motion = fx;
    }
    if (!submenu) card_everything_closed = FALSE;
    m->focus_vis = FALSE;
    {   // the first item is the keyboard's start (shown once a key moves it)
        int first;
        for (first = 0; first < m->n && !card_pickable(m, first); ++first) {}
        m->focus = first < m->n ? first : -1;
    }
    card_paint(m, m->motion ? 60 : 255);
    if (card_shot_hook) {
        card_shot_hook(m);
        m->done = TRUE;
    } else {
        ShowWindow(m->wnd, SW_SHOWNOACTIVATE);
        SetCapture(m->wnd);
    }
    if (m->motion && !card_shot_hook) SetTimer(m->wnd, 1, 15, NULL);
    if (!card_shot_hook) SetTimer(m->wnd, 2, 50, NULL);
    if (!submenu && !card_shot_hook) bubble_sound(TONE_OPEN);
    while (!m->done) {
        MSG msg;
        if (!GetMessageW(&msg, NULL, 0, 0)) {   // WM_QUIT: leave and pass it on
            PostQuitMessage((int)msg.wParam);
            card_everything_closed = TRUE;
            break;
        }
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            if (card_key(m, msg.wParam, level)) continue;
        } else if (msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP || msg.message == WM_CHAR || msg.message == WM_SYSCHAR) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    result = m->result;
    KillTimer(m->wnd, 1);
    KillTimer(m->wnd, 2);
    if (GetCapture() == m->wnd) ReleaseCapture();
    DestroyWindow(m->wnd);
    free_canvas(&m->canvas);
    free(m);
    return result;
}

// Show a menu as a card at a screen point and return the chosen command, or 0 (like TrackPopupMenu with TPM_RETURNCMD).
// The caller destroys the HMENU. Without GDI+ running (the pet is off) it is started for the moment.
UINT secretary_card_menu(HMENU menu, POINT at, HWND owner)
{
    ULONG_PTR own = 0;
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    UINT cmd;
    if (!gdiplus) {
        input.SuppressBackgroundThread = FALSE;
        if (GdiplusStartup(&own, &input, NULL) != Ok) {
            if (owner) SetForegroundWindow(owner);
            return (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, owner, NULL);
        }
    }
    cmd = card_run(menu, at, owner, FALSE, 0);
    if (own) {
        bubble_free_fonts();
        GdiplusShutdown(own);
    }
    return cmd;
}
