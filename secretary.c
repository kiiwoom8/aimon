// A layered desktop secretary: touchable, click-through only for the wheel of Vim's scroll keys.
#include "common.h"
#include "secretary_motion.h"
#include "tailmon_core.h"
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include <ole2.h>
#include <shellapi.h>
#include <windowsx.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef SPI_GETCLIENTAREAANIMATION
#define SPI_GETCLIENTAREAANIMATION 0x1042
#endif

#define BUBBLE_CLASS L"VimMouseSecretaryBubble"
#define POSITION_KEY L"Software\\vim mouse\\Secretary"
#define FRAME_MS 8
#define FALLBACK_FRAME_MS 16
#define WM_SECRETARY_FRAME (WM_APP + 1)
#define WM_SECRETARY_BUTTON (WM_APP + 2)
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
#define BUBBLE_MS 165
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
// on (the phone records from its bubble, so the PC has the same item; the hotkey stays).
enum { BUBBLE_ADD_PAGE, BUBBLE_EDIT, BUBBLE_ROAM, BUBBLE_SCREEN, BUBBLE_RECORD, BUBBLE_WEB, BUBBLE_PAIR, BUBBLE_QUIT,
       BUBBLE_KINDS };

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
static int rows[SECRETARY_SLOTS], row_count, armed_key, focus_item, selected = -1;
// The shortcut list shows SECRETARY_BUBBLE_ROWS rows and scrolls (wheel, a drag of a finger or the mouse, the arrow
// keys). list_off is the scroll position in 96-dpi pixels as drawn, list_goal where it is heading (eased in render_bubble).
static int list_off, list_goal, wheel_rest;
static BOOL list_down, list_drag, list_touch;
static POINT list_from;
static int list_from_off;
static UINT32 list_touch_id;
static int actions[BUBBLE_KINDS], action_count;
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
int secretary_dialog_targets(const RECT *monitor, ClickTarget *out, int room)
{
    DialogTargets targets = {monitor, out, room, 0};
    int i;
    for (i = 0; i < SECRETARY_DIALOGS && targets.count < room; ++i) {
        HWND dialog = dialogs[i];
        if (dialog && IsWindowVisible(dialog) && !IsIconic(dialog))
            EnumChildWindows(dialog, add_dialog_control, (LPARAM)&targets);
    }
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
        tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, (int)dpi, (uint32_t)frame_interval_us);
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
            tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, (int)dpi,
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

static void rounded(GpGraphics *g, GpSolidFill *brush, RECT r, int radius, ARGB colour)
{
    GpPath *path;
    int d = radius * 2;
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    GdipAddPathArcI(path, r.left, r.top, d, d, 180, 90);
    GdipAddPathArcI(path, r.right - d, r.top, d, d, 270, 90);
    GdipAddPathArcI(path, r.right - d, r.bottom - d, d, d, 0, 90);
    GdipAddPathArcI(path, r.left, r.bottom - d, d, d, 90, 90);
    GdipClosePathFigure(path);
    GdipSetSolidFillColor(brush, colour);
    GdipFillPath(g, (GpBrush *)brush, path);
    GdipDeletePath(path);
}

static void write_text(GpSolidFill *brush, GpFont *font, GpStringFormat *format,
                       const WCHAR *text, int x, int y, int width, int height, ARGB colour)
{
    RectF rect = {(REAL)px(x), (REAL)px(y), (REAL)px(width), (REAL)px(height)};
    GdipSetSolidFillColor(brush, colour);
    GdipDrawString(speech.graphics, text, -1, font, &rect, format, (GpBrush *)brush);
}

#define ROW_PITCH 37   // a row is 33 high with 4 between, in 96-dpi pixels
static int visible_rows(void) { return row_count < SECRETARY_BUBBLE_ROWS ? row_count : SECRETARY_BUBBLE_ROWS; }
static int list_height(void) { return visible_rows() ? ROW_PITCH * visible_rows() - 4 : 0; }
static int list_max(void) { return (row_count - visible_rows()) * ROW_PITCH; }
static int list_clamp(int off) { int m = list_max(); return off < 0 ? 0 : off > m ? m : off; }
static int actions_y(void) { return 49 + ROW_PITCH * (visible_rows() ? visible_rows() : 1); }
static int footer_y(void) { return actions_y() + (action_count + 1) / 2 * 34 + 7; }
static int bubble_height(void) { return footer_y() + 33; }

// The i-th listed button, two to a row; an odd last one spans the row, so both columns end together
// (Kim 2026-12-03: "equalize width of menus of bubble chat (currently left side is longer)").
static RECT action_rect(int i)
{
    int left = bubble_left ? 16 : 30;
    int x = left + (i % 2) * 106;
    int y = actions_y() + (i / 2) * 34;
    if (i == action_count - 1 && i % 2 == 0) return (RECT){left, y, left + 206, y + 29};
    return (RECT){x, y, x + 100, y + 29};
}

static const WCHAR *action_label(int kind)
{
    switch (kind) {
    case BUBBLE_ADD_PAGE: return L"이 페이지 추가";
    case BUBBLE_EDIT: return L"바로가기 편집";
    case BUBBLE_ROAM: return g_cfg.secretary_roam ? L"이동 멈춤" : L"자유 이동";
    case BUBBLE_RECORD: return recorder_running() ? L"녹화 중지" : L"화면 녹화";
    case BUBBLE_WEB: return L"아이몬 웹";
    case BUBBLE_PAIR: return L"아이몬 계정";
    case BUBBLE_QUIT: return L"아이몬 종료";
    default: return L"다음 화면";
    }
}

static void bubble_focus_box(GpGraphics *g, GpSolidFill *brush, RECT r, BOOL focused, ARGB fill)
{
    RECT box = {px(r.left), px(r.top), px(r.right), px(r.bottom)};
    rounded(g, brush, box, px(8), focused ? 0xff7149a4 : fill);
    if (focused) {
        InflateRect(&box, -px(2), -px(2));
        rounded(g, brush, box, px(6), fill);
    }
}

static void draw_bubble(void)
{
    GpGraphics *g = speech.graphics;
    GpSolidFill *brush = NULL;
    GpFontFamily *family = NULL;
    GpFont *regular = NULL, *bold = NULL, *footer_font = NULL;
    GpStringFormat *format = NULL, *center = NULL;
    int shift = bubble_left ? 0 : 14;
    int x = 6 + shift, right = x + 226, bottom = bubble_height() - 8;
    int tip_x = bubble_left ? right + 11 : x - 11;
    int tail_y = clamp(MulDiv(pet_at.y + layout_height() / 2 - bubble_at.y,
                             96, dpi), 24, bottom - 18);
    int edge = bubble_left ? right - 2 : x + 2;
    GpPoint tail[3] = {{px(edge), px(tail_y - 8)}, {px(tip_x), px(tail_y)},
                      {px(edge), px(tail_y + 8)}};
    int i;

    bubble_dirty = TRUE;
    GdipGraphicsClear(g, 0);
    if (GdipCreateSolidFill(0xfffdfaff, &brush) != Ok) return;
    rounded(g, brush, (RECT){px(x), px(7), px(right), px(bottom + 5)}, px(18), 0x503a2354);
    rounded(g, brush, (RECT){px(x), px(3), px(right), px(bottom)}, px(18), 0xffd8c9ea);
    rounded(g, brush, (RECT){px(x + 1), px(4), px(right - 1), px(bottom - 1)}, px(17), 0xfffdfaff);
    GdipSetSolidFillColor(brush, 0xfffdfaff);
    GdipFillPolygonI(g, (GpBrush *)brush, tail, 3, FillModeAlternate);
    if (GdipCreateFontFamilyFromName(L"Malgun Gothic", NULL, &family) != Ok &&
        GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &family) != Ok)
        goto done;
    if (GdipCreateFont(family, (REAL)px(14), FontStyleRegular, UnitPixel, &regular) != Ok ||
        GdipCreateFont(family, (REAL)px(15), FontStyleBold, UnitPixel, &bold) != Ok ||
        GdipCreateFont(family, (REAL)px(12), FontStyleRegular, UnitPixel, &footer_font) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &format) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &center) != Ok)
        goto done;
    GdipSetStringFormatTrimming(format, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatTrimming(center, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatAlign(center, StringAlignmentCenter);   // the buttons' labels, centred like the phone's
    write_text(brush, bold, format, L"\xbc14\xb85c\xac00\xae30", x + 13, 16, 190, 25, 0xff302040);
    if (row_count) {
        int view = list_height();
        // only the rows inside the list's window are drawn, clipped to it (a half-shown row at its edge)
        GdipSetClipRectI(g, px(x + 10), px(42), px(206), px(view), CombineModeReplace);
        for (i = 0; i < row_count; ++i) {
            int slot = rows[i], y = 42 + ROW_PITCH * i - list_off;
            WCHAR key[8];
            if (y + 33 <= 42 || y >= 42 + view) continue;
            _snwprintf(key, 8, L"%d", slot + 1);
            key[7] = 0;
            bubble_focus_box(g, brush, (RECT){x + 10, y, right - 10, y + 33},
                             i == focus_item, slot == selected ? 0xffded0f7 : 0xfff1eaf9);
            rounded(g, brush, (RECT){px(x + 16), px(y + 5), px(x + 39), px(y + 28)},
                    px(6), slot == selected ? 0xff57368b : 0xff7149a4);
            write_text(brush, bold, center, key, x + 16, y + 7, 23, 22, 0xffffffff);
            write_text(brush, regular, format, g_cfg.secretary_shortcuts[slot].label,
                       x + 48, y + 7, 160, 22, 0xff362447);
        }
        GdipResetClip(g);
        if (list_max() > 0) {   // a slim scroll bar in the card's margin, only while the list scrolls
            int total = ROW_PITCH * row_count - 4, thumb = clamp(view * view / total, 28, view);
            int at = MulDiv(list_off, view - thumb, list_max());
            rounded(g, brush, (RECT){px(right - 8), px(42), px(right - 5), px(42 + view)}, px(1), 0x30a98bd3);
            rounded(g, brush, (RECT){px(right - 8), px(42 + at), px(right - 5), px(42 + at + thumb)}, px(1), 0xb07149a4);
        }
    }
    if (!row_count)
        write_text(brush, regular, format, L"\xc124\xc815\xc5d0\xc11c \xbc14\xb85c\xac00\xae30\xb97c \xcd94\xac00\xd558\xc138\xc694",
                   x + 13, 50, 200, 24, 0xff554765);
    for (i = 0; i < action_count; ++i) {
        RECT box = action_rect(i);
        bubble_focus_box(g, brush, box, row_count + i == focus_item, 0xffece1f6);
        write_text(brush, footer_font, center, action_label(actions[i]), box.left + 4, box.top + 6,
                   box.right - box.left - 8, 20, 0xff47305c);
    }
    write_text(brush, footer_font, format, L"Tab 이동   Enter 선택   Esc 닫기",
               x + 13, footer_y(), 205, 18, 0xff685678);
done:
    if (center) GdipDeleteStringFormat(center);
    if (format) GdipDeleteStringFormat(format);
    if (footer_font) GdipDeleteFont(footer_font);
    if (bold) GdipDeleteFont(bold);
    if (regular) GdipDeleteFont(regular);
    if (family) GdipDeleteFontFamily(family);
    GdipDeleteBrush((GpBrush *)brush);
    GdipFlush(g, FlushIntentionSync);
}

static void render_bubble(DWORD now)
{
    POINT at = bubble_at;
    unsigned elapsed = now - bubble_tick;
    BYTE opacity = 255;
    if (!IsWindowVisible(bubble)) return;
    if (!opened && (!animate || elapsed >= BUBBLE_MS)) {
        ShowWindow(bubble, SW_HIDE);
        return;
    }
    if (opened && list_off != list_goal) {   // the list glides to where the wheel or a key sent it
        int step = (list_goal - list_off) * 2 / 5;
        if (!animate) step = list_goal - list_off;
        else if (!step) step = list_goal > list_off ? 1 : -1;
        list_off += step;
        draw_bubble();
    }
    if (animate && elapsed < BUBBLE_MS) {
        int progress = (int)(elapsed * 255 / BUBBLE_MS);
        opacity = opened ? (BYTE)(75 + progress * 180 / 255) : (BYTE)(255 - progress);
        at.x += (bubble_left ? 1 : -1) * px(8) * (255 - opacity) / 255;
    }
    if (bubble_dirty || bubble_opacity != opacity ||
        bubble_painted_at.x != at.x || bubble_painted_at.y != at.y) {
        present(bubble, &speech, at, opacity);
        bubble_dirty = FALSE;
        bubble_opacity = opacity;
        bubble_painted_at = at;
    }
}

static void open_bubble(void);

BOOL secretary_bubble_open(void) { return opened; }

// Shift twice (input.c): the same as clicking her.
void secretary_toggle_bubble(void)
{
    if (!pet || !IsWindowVisible(pet) || pressed || dragging) return;
    if (opened) {
        secretary_dismiss();
        return;
    }
    react(REACT_CLICK);
    open_bubble();
}

void secretary_dismiss(void)
{
    if (!opened) return;
    opened = FALSE;
    armed_key = 0;
    bubble_tick = animation_now();
    if (!animate) ShowWindow(bubble, SW_HIDE);
}

static int free_slot(void)
{
    int i;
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

static void open_bubble(void)
{
    int i, width, height, left, right;
    HWND front = GetForegroundWindow();
    if (input_is_locked() || hint_is_open() || pending_slot >= 0) return;
    ensure_measured();
    left = pet_at.x + sprite_bounds.left;
    right = pet_at.x + sprite_bounds.right;
    row_count = 0;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (g_cfg.secretary_shortcuts[i].target[0]) rows[row_count++] = i;
    action_count = 0;
    page_browser = NULL;
    if (free_slot() >= 0 && (app_window(front, L"chrome.exe") || app_window(front, L"msedge.exe"))) {
        page_browser = front;
        actions[action_count++] = BUBBLE_ADD_PAGE;
    }
    actions[action_count++] = BUBBLE_EDIT;
    actions[action_count++] = BUBBLE_ROAM;
    if (GetSystemMetrics(SM_CMONITORS) > 1) actions[action_count++] = BUBBLE_SCREEN;
    // The 화면 녹화 module: start (record_mode, or its choice menu) or stop, as its hotkey does.
    if (g_cfg.module_record || recorder_running()) actions[action_count++] = BUBBLE_RECORD;
    bubble_front = front;
    // The web page: her level, stats, PvP, where she is, every device's menu (aimon_web_open).
    actions[action_count++] = BUBBLE_WEB;
    // The account on the Aimon server: Google sign-in, EXP, devices, link codes (aimon_pair.c).
    actions[action_count++] = BUBBLE_PAIR;
    // Quit Aimon, as the tray's 종료 (her farewell first).
    actions[action_count++] = BUBBLE_QUIT;
    width = px(252);
    height = px(bubble_height());
    if (!make_canvas(&speech, width, height)) return;
    bubble_left = left - width + px(10) >= work.left ||
                  pet_at.x > (work.left + work.right) / 2;
    bubble_at.x = bubble_left ? left - width + px(12) : right - px(12);
    bubble_at.x = clamp(bubble_at.x, work.left, work.right - width);
    bubble_at.y = clamp(pet_at.y + layout_height() / 2 - px(45), work.top, work.bottom - height);
    selected = -1;
    focus_item = 0;
    list_off = list_goal = wheel_rest = 0;
    list_down = list_drag = list_touch = FALSE;
    bubble_shift_alone = bubble_shift_first = FALSE;
    draw_bubble();
    opened = TRUE;
    bubble_tick = animation_now();
    present(bubble, &speech, bubble_at, animate ? 75 : 255);
    activating_bubble = TRUE;
    ShowWindow(bubble, SW_SHOW);
    take_foreground(bubble);
    activating_bubble = FALSE;
    input_own_window_front();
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
        tray_balloon(L"Desktop secretary", L"Could not read the page.");
}

static void run_bubble_action(int action)
{
    secretary_dismiss();
    react(REACT_CLICK);
    switch (action) {
    case BUBBLE_ADD_PAGE:
        add_current_page();
        break;
    case BUBBLE_EDIT:   // one editor for PC and phone: 아이몬 웹 → 설정 → 바로가기 (web.html reads #c=<code>&p=settings&s=shortcuts)
        aimon_web_open_at("settings&s=shortcuts");
        break;
    case BUBBLE_SCREEN:
        next_screen();
        break;
    case BUBBLE_ROAM:
        if (secretary_save_setting(-1, NULL, !g_cfg.secretary_roam)) app_config_written();
        else tray_balloon(L"Desktop secretary", L"Could not save the roaming setting.");
        break;
    case BUBBLE_WEB:
        aimon_web_open();
        break;
    case BUBBLE_PAIR:
        aimon_pair_open();
        break;
    case BUBBLE_RECORD:   // the window in front before the bubble opened is the one a window recording takes
        recorder_hotkey(bubble_front && IsWindow(bubble_front) ? bubble_front : GetForegroundWindow());
        break;
    case BUBBLE_QUIT:
        PostMessageW(g_main_wnd, WM_APP_QUIT, 0, 0);   // main.c: farewell, then quit
        break;
    }
}

static void select_slot(int slot)
{
    if (!opened || slot < 0 || slot >= SECRETARY_SLOTS ||
        !g_cfg.secretary_shortcuts[slot].target[0] || pending_slot >= 0) return;
    selected = slot;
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
    tray_balloon(L"Desktop secretary", message);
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
    if ((INT_PTR)result <= 32) launch_error(L"Windows could not open this shortcut.");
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
        if ((INT_PTR)result <= 32) launch_error(L"Windows could not open Claude.");
        return;
    }
    launch.exe = app_window(foreground, L"msedge.exe") ? L"msedge.exe" : L"chrome.exe";
    if (!browser_path(launch.exe, launch.browser_path)) {
        launch.exe = L"msedge.exe";
        if (!browser_path(launch.exe, launch.browser_path)) {
            launch_error(L"Install Chrome or Edge for web shortcuts.");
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
    start_target(g_cfg.secretary_shortcuts[slot].target, now);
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
        tray_balloon(L"Desktop secretary", L"This page cannot be a shortcut.");
        return;
    }
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        if (_wcsicmp(g_cfg.secretary_shortcuts[i].target, page->url) == 0) {
            _snwprintf(message, 200, L"This page is already shortcut %d.", i + 1);
            message[199] = 0;
            tray_balloon(L"Desktop secretary", message);
            free(page);
            return;
        }
    }
    ZeroMemory(&entry, sizeof(entry));
    page_label(page, entry.label, (int)(sizeof(entry.label) / sizeof(entry.label[0])));
    lstrcpynW(entry.target, page->url, SECRETARY_TARGET_MAX);
    slot = free_slot();
    if (slot < 0 || !secretary_save_setting(slot, &entry, 0)) {
        tray_balloon(L"Desktop secretary", L"Could not add the shortcut.");
    } else {
        app_config_written();
        _snwprintf(message, 200, L"Added \"%ls\" as shortcut %d.", entry.label, slot + 1);
        message[199] = 0;
        tray_balloon(L"Desktop secretary", message);
    }
    free(page);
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
        launch_error(web ? L"The browser window did not maximize."
                         : L"The shortcut did not enter full screen. Try F11 in the opened window.");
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
        else open_bubble();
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
// crossed a band): every ordinary window covered her for good. Put her and
// the bubble back in the topmost band.
static void restore_topmost(void)
{
    static DWORD logged;
    DWORD tick = GetTickCount();
    if ((GetWindowLongW(pet, GWL_EXSTYLE) & WS_EX_TOPMOST) || !may_restack()) return;
    SetWindowPos(pet, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (bubble && !(GetWindowLongW(bubble, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(bubble, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!logged || tick - logged >= 10000) {
        logged = tick ? tick : 1;
        app_log(L"secretary: was no longer always on top; made topmost again");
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
    if (pending_slot >= 0 && (!animate || now - bubble_tick >= BUBBLE_MS)) {
        int slot = pending_slot;
        pending_slot = -1;
        ShowWindow(bubble, SW_HIDE);
        start_shortcut(slot, now);
    }
    finish_launch(now);
    render_bubble(now);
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
    ZeroMemory(&tf, sizeof(tf));
    tf.frame2 = -1;
    tm_core_tick(pet_core, &tf);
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

static void focus_to(int item)
{
    focus_item = item;
    armed_key = 0;
    reveal_row(item);
    draw_bubble();
    render_bubble(animation_now());
}

// Over the rows' column, inside the list's window (px of the bubble's client).
static BOOL list_at(int x, int y)
{
    int left = px(bubble_left ? 16 : 30);
    return row_count && x >= left && x < left + px(206) && y >= px(42) && y < px(42 + list_height());
}

static void list_press(int x, int y, BOOL finger, UINT32 id)
{
    list_down = TRUE;
    list_drag = FALSE;
    list_touch = finger;
    list_touch_id = id;
    list_from = (POINT){x, y};
    list_from_off = list_off;
}

// The list follows a finger or the mouse once it has moved a few pixels; what it moved is not a click.
static void list_move(int y)
{
    if (!list_down || list_max() <= 0) return;
    if (!list_drag) {
        if (abs(y - list_from.y) < px(6)) return;
        list_drag = TRUE;
        list_from.y = y;
        list_from_off = list_off;
    }
    list_goal = list_off = list_clamp(list_from_off + MulDiv(list_from.y - y, 96, (int)dpi));
    draw_bubble();
    render_bubble(animation_now());
}

// TRUE when the press was a drag of the list (so it is not a click).
static BOOL list_release(void)
{
    BOOL drag = list_drag;
    list_down = list_drag = list_touch = FALSE;
    return drag;
}

static void bubble_click(int x, int y)
{
    POINT logical = {MulDiv(x, 96, (int)dpi), MulDiv(y, 96, (int)dpi)};
    int action;
    if (!opened) return;
    for (action = 0; action < action_count; ++action) {
        RECT box = action_rect(action);
        if (PtInRect(&box, logical)) {
            run_bubble_action(actions[action]);
            return;
        }
    }
    if (list_at(x, y)) {
        int index = (logical.y - 42 + list_off) / ROW_PITCH;
        if (index >= 0 && index < row_count) select_slot(rows[index]);
    }
}

static LRESULT CALLBACK secretary_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    POINT point;
    DWORD message_pos;
    if (wnd == bubble) {
        switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !activating_bubble) secretary_dismiss();
            break;
        case WM_KEYDOWN:
            if (wp == VK_SHIFT) {
                if (!(lp & (1L << 30))) {
                    bubble_shift_alone = TRUE;
                    bubble_shift_down_at = GetMessageTime();
                }
                return 0;
            }
            bubble_shift_alone = bubble_shift_first = FALSE;
            if (wp == VK_TAB && !(lp & (1L << 30))) {
                int count = row_count + action_count;
                int offset = GetKeyState(VK_SHIFT) < 0 ? -1 : 1;
                focus_to((focus_item + count + offset) % count);
                return 0;
            }
            if ((wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END || wp == VK_PRIOR || wp == VK_NEXT) &&
                !secretary_modifiers_down()) {   // held keys repeat; the focus stops at the ends
                int count = row_count + action_count, to = focus_item, page = visible_rows() ? visible_rows() : 1;
                if (wp == VK_DOWN) to = focus_item + 1;
                else if (wp == VK_UP) to = focus_item - 1;
                else if (wp == VK_HOME) to = 0;
                else if (wp == VK_END) to = row_count ? row_count - 1 : count - 1;
                else if (wp == VK_NEXT) to = focus_item < row_count ? focus_item + page : focus_item;
                else to = focus_item < row_count ? focus_item - page : focus_item;
                if (wp == VK_NEXT && focus_item < row_count && to >= row_count) to = row_count - 1;
                if (count > 0) focus_to(to < 0 ? 0 : to >= count ? count - 1 : to);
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
            if ((int)wp != armed_key) return 0;
            armed_key = 0;
            if (wp == VK_ESCAPE) secretary_dismiss();
            else if (wp == VK_RETURN || wp == VK_SPACE) {
                if (focus_item < row_count) select_slot(rows[focus_item]);
                else if (focus_item - row_count < action_count) run_bubble_action(actions[focus_item - row_count]);
            }
            else if (wp >= '1' && wp <= '9') select_slot((int)wp - '1');
            else if (wp >= VK_NUMPAD1 && wp <= VK_NUMPAD9) select_slot((int)wp - VK_NUMPAD1);
            return 0;
        case WM_LBUTTONDOWN:   // a press on a scrolling list may become a drag of it
            if (opened && list_max() > 0 && list_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
                list_press(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), FALSE, 0);
                SetCapture(bubble);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (list_down && !list_touch) list_move(GET_Y_LPARAM(lp));
            return 0;
        case WM_CAPTURECHANGED:
            if (!list_touch) list_down = list_drag = FALSE;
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
            if (list_down && !list_touch) drag = list_release();
            if (GetCapture() == bubble) ReleaseCapture();
            if (!drag) bubble_click(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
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
            if (!finger && !(msg == WM_POINTERCAPTURECHANGED && list_touch && id == list_touch_id)) break;
            point = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(bubble, &point);
            if (msg == WM_POINTERDOWN) {
                if (opened && !list_down) list_press(point.x, point.y, TRUE, id);
            } else if (!list_down || !list_touch || id != list_touch_id) {
                return 0;
            } else if (msg == WM_POINTERUPDATE) {
                list_move(point.y);
            } else if (msg == WM_POINTERUP) {
                if (!list_release()) bubble_click(point.x, point.y);
            } else {   // the system took the contact (a gesture): nothing was tapped
                list_release();
            }
            return 0;
        }
        }
    } else if (wnd == pet) {
        switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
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
            frame();
            return 0;
        case WM_TIMER:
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

BOOL secretary_hint_target(const RECT *monitor, ClickTarget *target)
{
    POINT hit, point;
    ensure_measured();
    hit = hint_is_open() ? hint_hit : click_pixel;
    point = (POINT){pet_at.x + hit.x, pet_at.y + hit.y};
    if (!pet || !IsWindowVisible(pet) || !PtInRect(monitor, point) || dragging)
        return FALSE;
    target->click = point;
    SetRect(&target->rc, point.x - px(14), point.y - px(14),
            point.x + px(14), point.y + px(14));
    IntersectRect(&target->rc, &target->rc, monitor);
    return TRUE;
}

void secretary_shutdown(void)
{
    int extra;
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
    if (pet) DestroyWindow(pet);
    if (bubble) DestroyWindow(bubble);
    pet = bubble = NULL;
    free_canvas(&speech);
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

    if (!g_cfg.secretary_enabled) {
        secretary_shutdown();
        return;
    }
    if (!tailmon) resolve_art_path(path, art);
    pending_slot = -1;
    secretary_dismiss();
    update_animation();
    if (pet && use_atlas == atlas && _wcsicmp(image_path, path) == 0 &&
        memcmp(extra_settings, g_cfg.secretary_extra, sizeof(extra_settings)) == 0) {
        if (species && (drawn_size != g_cfg.secretary_size ||
                        (resize_fx_on && resize_fx_size != g_cfg.secretary_size)))
            start_resize();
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
    if (!pet || !bubble) goto fail;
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
    tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, (int)dpi,
                        (uint32_t)frame_interval_us);
    tm_core_start(pet_core, born, anchor.x, anchor.y);
    tm_core_set_seed(pet_core, (born ^ GetCurrentProcessId() ^ GetCurrentThreadId()) | 1);
    core_sync_view();
    if (presence_hidden) { tm_core_vanish(pet_core); core_sync_view(); }   // rebuilt while away, or not hers yet
    offscreen = presence_hidden;
    frame();
    if (!presence_hidden) ShowWindow(pet, SW_SHOWNOACTIVATE);
    start_frame_timer();
    watch_topmost(TRUE);
    return;
fail:
    secretary_shutdown();
    launch_error(L"Could not show the desktop secretary. Check the image or sprite sheet in [secretary].");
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
    else if (stage < active_stage) evolve_next = FALSE;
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
        tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, (int)dpi, (uint32_t)frame_interval_us);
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
    tm_core_set_metrics(pet_core, sprite.size.cx, sprite.size.cy, (int)dpi, (uint32_t)frame_interval_us);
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
        tm_core_arrive(pet_core, -1);
    } else {
        tm_core_resume_here(pet_core);
    }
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
