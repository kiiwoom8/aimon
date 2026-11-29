// A layered desktop secretary that passes wheel input to the window underneath.
#include "common.h"
#include "secretary_motion.h"
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include <ole2.h>
#include <shellapi.h>
#include <windowsx.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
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
    BYTE pose;
    WORD duration_ms;
} PoseStep;

typedef struct {
    int pose, duration, next;
    DWORD phase;
    unsigned routine;
} PoseCue;

#define HOLD(pose, ms) ((PoseCue){(pose), (ms), -1, 0, 0})
static const PoseCue no_cue = {-1, 0, -1, 0, 0};

enum { REACT_NONE, REACT_CLICK, REACT_MENU, REACT_LAND };
enum { PET_WAIT, PET_TURN, PET_WALK, PET_SETTLE, PET_NAP, PET_GROOM, PET_STRETCH, PET_YAWN,
       PET_REST, PET_WAKE, PET_LOOK, PET_RISE };
// What an idle cat does next; weights depend on her mood (pick_behaviour).
// APPROACH walks up to a resting pointer; FACE turns on the spot toward it.
enum { DO_WALK, DO_GROOM, DO_REST, DO_NAP, DO_LOOK, DO_STRETCH, DO_YAWN, DO_STILL,
       DO_EXPLORE, DO_SCAMPER, DO_APPROACH, DO_FACE, DO_COUNT };
// Bubble buttons. open_bubble lists only the ones that apply: adding the
// page needs a browser in front and a free slot, the next screen a second
// monitor.
enum { BUBBLE_ADD_PAGE, BUBBLE_EDIT, BUBBLE_ROAM, BUBBLE_HOME, BUBBLE_SCREEN, BUBBLE_KINDS };

static const PoseStep idle[] = {
    {0, 1150}, {1, 260}, {0, 450}, {2, 100}, {0, 675}, {3, 310}, {0, 820}
};
static const PoseStep bored[] = {
    {4, 680}, {5, 245}, {6, 570}, {7, 480}, {4, 400}
};
static const PoseStep grabbed[] = {
    {8, 160}, {9, 160}, {8, 120}, {10, 155}, {11, 140}
};
static const PoseStep clicked[] = {
    {12, 90}, {13, 170}, {14, 240}, {15, 230}
};
static const PoseStep idle_custom[] = {
    {IDLE_DETAIL_FIRST, 570}, {IDLE_DETAIL_FIRST + 1, 420}, {IDLE_DETAIL_FIRST + 2, 390}, {IDLE_DETAIL_FIRST + 3, 85}, {IDLE_DETAIL_FIRST + 4, 90},
    {IDLE_DETAIL_FIRST + 5, 70}, {IDLE_DETAIL_FIRST + 6, 210}, {IDLE_DETAIL_FIRST + 7, 490}, {IDLE_DETAIL_FIRST + 6, 375}, {IDLE_DETAIL_FIRST + 1, 410}
};
static const PoseStep idle_breath[] = {
    {IDLE_DETAIL_FIRST, 940}, {IDLE_DETAIL_FIRST + 1, 1340}, {IDLE_DETAIL_FIRST, 360}
};
static const PoseStep idle_blink[] = {
    {IDLE_DETAIL_FIRST, 110}, {IDLE_DETAIL_FIRST + 2, 80}, {IDLE_DETAIL_FIRST + 3, 80}, {IDLE_DETAIL_FIRST + 4, 65}, {IDLE_DETAIL_FIRST + 5, 75}, {IDLE_DETAIL_FIRST + 6, 200}, {IDLE_DETAIL_FIRST, 120}
};
static const PoseStep idle_slow_blink[] = {
    {IDLE_DETAIL_FIRST, 240}, {IDLE_DETAIL_FIRST + 2, 220}, {IDLE_DETAIL_FIRST + 3, 260}, {IDLE_DETAIL_FIRST + 4, 170}, {IDLE_DETAIL_FIRST + 3, 130}, {IDLE_DETAIL_FIRST + 2, 300}, {IDLE_DETAIL_FIRST, 160}
};
static const PoseStep idle_glance[] = {
    {IDLE_DETAIL_FIRST, 340}, {IDLE_DETAIL_FIRST + 6, 210}, {IDLE_DETAIL_FIRST + 7, 460}, {IDLE_DETAIL_FIRST + 7, 390}, {IDLE_DETAIL_FIRST + 6, 330}, {IDLE_DETAIL_FIRST, 150}
};
static const PoseStep idle_listen[] = {
    {IDLE_DETAIL_FIRST, 200}, {ATTENTION_FIRST, 190}, {ATTENTION_FIRST + 1, 210}, {ATTENTION_FIRST + 2, 260}, {ATTENTION_FIRST + 3, 420},
    {ATTENTION_FIRST + 3, 290}, {ATTENTION_FIRST + 2, 170}, {ATTENTION_FIRST + 1, 200}, {ATTENTION_FIRST, 300}, {IDLE_DETAIL_FIRST, 150}
};
static const PoseStep idle_ear_flick[] = {
    {IDLE_DETAIL_FIRST, 125}, {ACCENT_FIRST + 5, 90}, {ACCENT_FIRST + 6, 120}, {IDLE_DETAIL_FIRST, 390}
};
static const PoseStep idle_tail_sweep[] = {
    {IDLE_DETAIL_FIRST, 300}, {ACCENT_FIRST + 7, 460}, {ACCENT_FIRST + 8, 420}, {IDLE_DETAIL_FIRST, 160}
};
static const PoseStep idle_head_tilt[] = {
    {IDLE_DETAIL_FIRST, 260}, {ACCENT_FIRST + 9, 510}, {IDLE_DETAIL_FIRST + 7, 240}, {IDLE_DETAIL_FIRST, 190}
};
static const PoseStep yawn_detail[] = {
    {IDLE_DETAIL_FIRST + 8, 300}, {IDLE_DETAIL_FIRST + 9, 210},
    {IDLE_DETAIL_FIRST + 10, 150}, {IDLE_DETAIL_FIRST + 11, 150},
    {IDLE_DETAIL_FIRST + 12, 520}, {IDLE_DETAIL_FIRST + 13, 200},
    {IDLE_DETAIL_FIRST + 14, 240}, {IDLE_DETAIL_FIRST + 15, 220}
};
static const PoseStep grab_detail[] = {
    {INTERACTION_FIRST, 125}, {INTERACTION_FIRST + 1, 90},
    {INTERACTION_FIRST + 2, 105}, {INTERACTION_FIRST + 3, 130},
    {INTERACTION_FIRST + 4, 135}, {INTERACTION_FIRST + 5, 95},
    {INTERACTION_FIRST + 6, 105}, {INTERACTION_FIRST + 7, 115}
};
static const PoseStep click_detail[] = {
    {INTERACTION_FIRST + 8, 65}, {INTERACTION_FIRST + 9, 80},
    {INTERACTION_FIRST + 10, 90}, {INTERACTION_FIRST + 11, 95},
    {INTERACTION_FIRST + 12, 195}, {INTERACTION_FIRST + 13, 105},
    {INTERACTION_FIRST + 14, 115}, {INTERACTION_FIRST + 15, 130}
};
static const PoseStep landing_detail[] = {
    {INTERACTION_FIRST + 14, 175}, {INTERACTION_FIRST + 15, 170}
};
static const PoseStep menu_reaction[] = {{12, 440}, {15, 210}};
static const PoseStep landed[] = {{15, 175}, {0, 170}};
static const PoseStep settling[] = {
    {WALK_FIRST + 12, 170}, {WALK_FIRST + 12, 155}, {WALK_FIRST + 13, 175}, {WALK_FIRST + 14, 165}, {WALK_FIRST + 15, 130}
};
// Order the detailed walk so both front paws step and the hind legs stay
// stable. walk.png's 16 cels are one stride: the far front paw swings forward
// in cels 1..5, the near one in 8..11. Cels 7, 8 and 11, 12 draw the hind legs
// inconsistently and their baked in-betweens smear them (the flicker Kim saw),
// so skip those, but keep 6, 9 and 10: without them (the earlier 13..5 loop)
// the near paw never swings and the two front paws swap places in one jump at
// the 5 -> 13 seam. Always FORWARD in the sheet's order; reversing gait cels
// makes the legs walk backwards. Bake the exact cycle, including the two
// skipped-cel seams, and give them their original share of stride distance.
static const BYTE walk_detail_cycle[] = {
    13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 9, 10
};
static const PoseStep turning_detail[] = {
    {WALK_FIRST + 15, 125}, {WALK_FIRST + 14, 135}, {WALK_FIRST + 13, 130}, {WALK_FIRST + 12, 175}, {WALK_DETAIL_FIRST + 13, 35}
};
static const PoseStep turning_run[] = {
    {WALK_FIRST + 15, 115}, {WALK_FIRST + 14, 105}, {WALK_FIRST + 13, 100}, {WALK_FIRST + 12, 110}, {WALK_FIRST + 8, 35}
};
static const PoseStep turning_walk[] = {
    {WALK_FIRST + 15, 115}, {WALK_FIRST + 14, 105}, {WALK_FIRST + 13, 100}, {WALK_FIRST + 12, 110}, {WALK_FIRST, 35}
};
static const PoseStep falling_asleep_custom[] = {
    {REST_FIRST, 190}, {REST_FIRST, 570}, {REST_FIRST + 1, 650}, {REST_FIRST + 2, 660}, {REST_FIRST + 2, 850}, {REST_FIRST + 3, 650}, {REST_FIRST + 4, 120}
};
// Resting: lie down into the loaf, hold it, and either curl up or get up.
static const PoseStep lying_down[] = {
    {REST_FIRST, 190}, {REST_FIRST, 530}, {REST_FIRST + 1, 750}, {REST_FIRST + 2, 140}
};
static const PoseStep curling_up_custom[] = {
    {REST_FIRST + 2, 830}, {REST_FIRST + 3, 730}, {REST_FIRST + 4, 120}
};
static const PoseStep falling_asleep[] = {
    {REST_FIRST, 340}, {REST_FIRST + 1, 250}, {ACCENT_FIRST, 460},
    {REST_FIRST + 2, 540}, {ACCENT_FIRST + 1, 620}, {ACCENT_FIRST + 2, 520},
    {REST_FIRST + 3, 470}, {ACCENT_FIRST + 3, 340}, {REST_FIRST + 4, 65}
};
static const PoseStep curling_up[] = {
    {REST_FIRST + 2, 460}, {ACCENT_FIRST + 1, 520}, {ACCENT_FIRST + 2, 440},
    {REST_FIRST + 3, 480}, {ACCENT_FIRST + 3, 340}, {REST_FIRST + 4, 65}
};
#define LOAF_BREATH_MS 3980
static const PoseStep loaf_breath[] = {{REST_FIRST + 2, 1840}, {ACCENT_FIRST + 4, LOAF_BREATH_MS - 1840}};
static const PoseStep getting_up[] = {
    {REST_FIRST + 2, 600}, {REST_FIRST + 1, 490}, {REST_FIRST, 200}
};
// A shift replaces one breath and returns to the same pose at the seam.
#define SLEEP_BREATH_MS 5100
static const PoseStep sleep_breath[] = {{REST_FIRST + 4, 2350}, {REST_FIRST + 5, SLEEP_BREATH_MS - 2350}};
static const PoseStep sleep_shift[] = {
    {REST_FIRST + 4, 680}, {REST_FIRST + 6, 740}, {REST_FIRST + 7, 500}, {REST_FIRST + 7, 810}, {REST_FIRST + 6, 990}, {REST_FIRST + 4, SLEEP_BREATH_MS - 3720}
};
static const PoseStep waking[] = {
    {REST_FIRST + 4, 670}, {REST_FIRST + 3, 670}, {REST_FIRST + 2, 250}, {REST_FIRST + 2, 830}, {REST_FIRST + 1, 700}, {REST_FIRST, 360}
};
static const PoseStep stretching_custom[] = {
    {REST_FIRST + 8, 240}, {REST_FIRST + 9, 235}, {REST_FIRST + 10, 380},
    {REST_FIRST + 9, 200}, {REST_FIRST + 8, 210}, {REST_FIRST + 2, 225},
    {REST_FIRST + 1, 210}, {REST_FIRST, 70}
};
static const PoseStep stretching[] = {
    {REST_FIRST, 155}, {REST_FIRST + 1, 150}, {REST_FIRST + 2, 165}, {REST_FIRST + 8, 190},
    {REST_FIRST + 9, 260}, {REST_FIRST + 10, 400}, {REST_FIRST + 9, 175},
    {ACCENT_FIRST + 10, 165}, {REST_FIRST + 8, 220}, {REST_FIRST + 2, 250},
    {REST_FIRST + 1, 180}, {REST_FIRST, 125}, {IDLE_DETAIL_FIRST, 80}
};
static const PoseStep stretching_short[] = {
    {REST_FIRST, 140}, {REST_FIRST + 1, 125}, {REST_FIRST + 2, 130}, {REST_FIRST + 8, 145},
    {REST_FIRST + 9, 210}, {REST_FIRST + 10, 180}, {REST_FIRST + 9, 140},
    {ACCENT_FIRST + 10, 140}, {REST_FIRST + 8, 180}, {REST_FIRST + 2, 185},
    {REST_FIRST + 1, 150}, {REST_FIRST, 110}, {IDLE_DETAIL_FIRST, 80}
};
static const PoseStep grooming[] = {
    {REST_FIRST + 12, 150}, {REST_FIRST + 12, 310}, {REST_FIRST + 13, 440}, {REST_FIRST + 14, 180}, {REST_FIRST + 13, 280}, {REST_FIRST + 15, 260}
};
static const PoseStep grooming_long[] = {
    {REST_FIRST + 12, 150}, {REST_FIRST + 12, 310}, {REST_FIRST + 13, 340}, {REST_FIRST + 14, 120}, {REST_FIRST + 13, 310}, {REST_FIRST + 14, 220},
    {REST_FIRST + 13, 560}, {REST_FIRST + 14, 230}, {REST_FIRST + 13, 340}, {REST_FIRST + 15, 280}
};
static const PoseStep looking[] = {
    {ATTENTION_FIRST, 145}, {ATTENTION_FIRST, 200}, {ATTENTION_FIRST + 1, 150}, {ATTENTION_FIRST + 2, 165}, {ATTENTION_FIRST + 3, 190}, {ATTENTION_FIRST + 4, 220},
    {ATTENTION_FIRST + 5, 120}, {ATTENTION_FIRST + 6, 90}, {ATTENTION_FIRST + 7, 90}, {ATTENTION_FIRST + 8, 160}, {ATTENTION_FIRST + 10, 220}, {ATTENTION_FIRST + 13, 240}, {ATTENTION_FIRST + 15, 155}
};
static const PoseStep looking_quick[] = {
    {ATTENTION_FIRST, 140}, {ATTENTION_FIRST, 145}, {ATTENTION_FIRST + 1, 165}, {ATTENTION_FIRST + 2, 280}, {ATTENTION_FIRST + 2, 195}, {ATTENTION_FIRST + 1, 230}, {ATTENTION_FIRST, 140}
};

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
static POINT pose_clicks[POSE_COUNT];
static RECT pose_bounds[POSE_COUNT], sprite_bounds;
static int painted_pose = -1, reaction;
static DWORD blend_started, blend_ms, last_yawn;
static SecretaryMotion prepared_motion;
static int blend_sample, sample_to = -1, sample_frame = -1;
static DWORD sample_phase;
static BOOL use_atlas, blend_linear, grab_playing;
static BYTE painted_opacity;
static WCHAR image_path[APP_PATH_MAX];
static POINT anchor, home, pet_at, press, press_at, click_pixel, bubble_at;
static RECT work;
static UINT dpi;
static DWORD born, pulse, reaction_started, bubble_tick, last_hint, last_activity, press_started, grab_started;
static BOOL positioned, pressed, dragging, moved, opened, animate;
static BOOL bubble_left, activating_bubble;
static BOOL bubble_dirty;
static BYTE bubble_opacity;
static POINT bubble_painted_at;
static int rows[SECRETARY_SLOTS], row_count, armed_key, focus_item, selected = -1;
static int actions[BUBBLE_KINDS], action_count;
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
static volatile LONG pending_command;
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
static volatile LONG pending_command_tick;
static DWORD ignore_until, last_reacted, last_nap_end;
static int interest = 80, last_behaviour = -1;
// A behaviour asked for by the routine that led into it (lying down after
// kneading); pick_behaviour starts it instead of choosing.
static int planned_behaviour = -1;
static void land_follow_up(DWORD now);
static BOOL (WINAPI *process_path)(HANDLE, DWORD, LPWSTR, PDWORD);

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

static void clamp_anchor(void)
{
    int margin = px(10);
    anchor.x = clamp(anchor.x, work.left + margin, work.right - sprite.size.cx - margin);
    anchor.y = clamp(anchor.y, work.top + margin, work.bottom - layout_height() - margin);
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

static int actions_y(void) { return 49 + 37 * (row_count ? row_count : 1); }
static int footer_y(void) { return actions_y() + (action_count + 1) / 2 * 34 + 7; }
static int bubble_height(void) { return footer_y() + 33; }

// The i-th listed button, two to a row.
static RECT action_rect(int i)
{
    int x = (bubble_left ? 16 : 30) + (i % 2) * 106;
    int y = actions_y() + (i / 2) * 34;
    return (RECT){x, y, x + 100, y + 29};
}

static const WCHAR *action_label(int kind)
{
    switch (kind) {
    case BUBBLE_ADD_PAGE: return L"이 페이지 추가";
    case BUBBLE_EDIT: return L"바로가기 편집";
    case BUBBLE_ROAM: return g_cfg.secretary_roam ? L"이동 멈춤" : L"자유 이동";
    case BUBBLE_HOME: return L"제자리로";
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
    GpStringFormat *format = NULL;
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
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &format) != Ok)
        goto done;
    GdipSetStringFormatTrimming(format, StringTrimmingEllipsisCharacter);
    write_text(brush, bold, format, L"\xbc14\xb85c\xac00\xae30", x + 13, 16, 190, 25, 0xff302040);
    for (i = 0; i < row_count; ++i) {
        int slot = rows[i], y = 42 + 37 * i;
        WCHAR key[] = {(WCHAR)(L'1' + slot), 0};
        bubble_focus_box(g, brush, (RECT){x + 10, y, right - 10, y + 33},
                         i == focus_item, slot == selected ? 0xffded0f7 : 0xfff1eaf9);
        rounded(g, brush, (RECT){px(x + 16), px(y + 5), px(x + 39), px(y + 28)},
                px(6), slot == selected ? 0xff57368b : 0xff7149a4);
        write_text(brush, bold, format, key, x + 22, y + 7, 16, 22, 0xffffffff);
        write_text(brush, regular, format, g_cfg.secretary_shortcuts[slot].label,
                   x + 48, y + 7, 160, 22, 0xff362447);
    }
    if (!row_count)
        write_text(brush, regular, format, L"\xc124\xc815\xc5d0\xc11c \xbc14\xb85c\xac00\xae30\xb97c \xcd94\xac00\xd558\xc138\xc694",
                   x + 13, 50, 200, 24, 0xff554765);
    for (i = 0; i < action_count; ++i) {
        RECT box = action_rect(i);
        bubble_focus_box(g, brush, box, row_count + i == focus_item, 0xffece1f6);
        write_text(brush, footer_font, format, action_label(actions[i]), box.left + 7, box.top + 6,
                   box.right - box.left - 7, 20, 0xff47305c);
    }
    write_text(brush, footer_font, format, L"Tab 이동   Enter 선택   Esc 닫기",
               x + 13, footer_y(), 205, 18, 0xff685678);
done:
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

static void react(int action);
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
    actions[action_count++] = BUBBLE_HOME;
    if (GetSystemMetrics(SM_CMONITORS) > 1) actions[action_count++] = BUBBLE_SCREEN;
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

static BOOL finishing_idle_gesture(DWORD now);

// Free to start a reaction now without cutting another animation short.
static BOOL pet_available(DWORD now)
{
    return !reaction && !command_pose && !pressed && !dragging && pet_motion.state == PET_WAIT &&
           !finishing_idle_gesture(now);
}

static BOOL sleepy_state(void)
{
    return pet_motion.state == PET_NAP || pet_motion.state == PET_REST || pet_motion.state == PET_WAKE;
}

static void react(int action)
{
    last_activity = pulse = animation_now();
    if (action == REACT_LAND) {
        // A landing follows a drag: the cat was carried, so this always plays.
        pet_motion.state = PET_WAIT;
        pet_motion.next = pulse + 3000;
        command_pose = 0;
        reaction = REACT_LAND;
        reaction_started = pulse;
        land_follow_up(pulse);
    } else if (pet_available(pulse)) {
        reaction = action;
        reaction_started = pulse;
        if ((LONG)(pet_motion.next - (pulse + 3000)) < 0) pet_motion.next = pulse + 3000;
    }
    // Otherwise the cat carries on: a click never cuts an animation short,
    // wakes a sleeper, or plays afterwards. The bubble or menu still opens.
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
    case BUBBLE_EDIT:
        secretary_editor_open();
        break;
    case BUBBLE_SCREEN:
        next_screen();
        break;
    case BUBBLE_ROAM:
        if (secretary_save_setting(-1, NULL, !g_cfg.secretary_roam)) app_config_written();
        else tray_balloon(L"Desktop secretary", L"Could not save the roaming setting.");
        break;
    case BUBBLE_HOME:
        anchor = home;
        update_monitor(anchor);
        clamp_anchor();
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

static void move_from_press(POINT pointer)
{
    if (!dragging && (abs(pointer.x - press.x) >= px(5) || abs(pointer.y - press.y) >= px(5))) {
        dragging = TRUE;
        reaction = REACT_NONE;
        command_pose = 0;
        secretary_dismiss();
    }
    if (dragging) {
        int height = use_atlas && animate ? sprite.size.cy : layout_height();
        anchor.x = press_at.x + pointer.x - press.x;
        anchor.y = press_at.y + pointer.y - press.y;
        anchor.x = clamp(anchor.x, GetSystemMetrics(SM_XVIRTUALSCREEN),
                         GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) - sprite.size.cx);
        anchor.y = clamp(anchor.y, GetSystemMetrics(SM_YVIRTUALSCREEN),
                         GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) - height);
    }
}

static void press_pet(POINT point, BOOL routed)
{
    press = point;
    pressed = TRUE;
    routed_press = routed;
    last_activity = press_started = animation_now();
    grab_playing = FALSE;
    press_at = pet_at;
    if (!routed) SetCapture(pet);
}

static void release_pet(POINT pointer)
{
    if (!pressed) return;
    move_from_press(pointer);
    pressed = routed_press = FALSE;
    if (GetCapture() == pet) ReleaseCapture();
    if (dragging) {
        dragging = FALSE;
        update_monitor(pointer);
        clamp_anchor();
        moved = TRUE;
        home = anchor;
        store_position();
        react(REACT_LAND);
    } else {
        react(REACT_CLICK);
        if (opened) secretary_dismiss();
        else open_bubble();
    }
}

static DWORD clip_length(const PoseStep *steps, size_t count)
{
    DWORD duration = 0;
    size_t i;
    for (i = 0; i < count; ++i) duration += steps[i].duration_ms;
    return duration;
}

static PoseCue step_at(const PoseStep *steps, size_t count, DWORD elapsed, BOOL loop)
{
    size_t i;
    if (loop) elapsed %= clip_length(steps, count);
    for (i = 0; i < count; ++i) {
        if (elapsed < steps[i].duration_ms) return HOLD(steps[i].pose, steps[i].duration_ms);
        elapsed -= steps[i].duration_ms;
    }
    return no_cue;
}

#define CLIP(steps) (steps), (sizeof(steps) / sizeof((steps)[0]))

typedef struct {
    const PoseStep *steps;
    size_t count;
} PoseClip;

static const PoseClip idle_clips[] = {
    {CLIP(idle_breath)}, {CLIP(idle_blink)}, {CLIP(idle_slow_blink)},
    {CLIP(idle_glance)}, {CLIP(idle_ear_flick)}, {CLIP(idle_tail_sweep)}, {CLIP(idle_head_tilt)},
    {CLIP(idle_listen)}
};

typedef struct {
    BYTE source, target;
    BYTE source_trim, entry;
} IdleBridge;

#include "assets/tailmon/handoffs/table.h"

#define IDLE_BRIDGE_CUE 0x10000u

static struct {
    DWORD started, seen;
    unsigned clip, tempo, breaths, last_accent;
    unsigned routine, last_routine, bridge;
    unsigned prev_routine; // the one before last_routine, so A -> B -> A is avoided
    unsigned chain;        // follow-ups played since the bout began
    unsigned follow;       // DO_* + 1 to start once this routine ends, 0 none
    unsigned after;        // a queued routine at the seated seam, 0 none
} idle_motion;

// Tailmon's drives, 0-100 (tuned guesses; see HISTORY "Tailmon behaves like
// a cat"). Sleep restores energy and being awake drains it. Play, grooming
// and curiosity build while she is awake and fall when an action satisfies
// them. prey rises while the pointer darts about near her, social while it
// rests close by. activity follows the local time of day.
static struct {
    double energy, play, groom, curiosity, social, prey, activity;
    double speed;          // pointer speed, px/s, smoothed
    POINT pointer, rest_point;
    BOOL known;
    DWORD updated, still_since, startled_at, stimulus_at, clock_at, last_startle;
} mood;

// A drawn routine a behaviour asked for. The idle player starts it at its
// next beat (an urgent one cuts a breath short) and gives up after until.
static struct {
    unsigned routine, follow, after;
    DWORD at, until;
    BOOL urgent;
} plan;

static PoseCue motion_between(int from, int to, DWORD phase, int duration)
{
    if (from == to) return HOLD(from, duration);
    return (PoseCue){from, duration, to, phase, 0};
}

// Each cue owns the full time between these two drawings. Slow transitions
// no longer use the short, reactive handoff time in paint_atlas_pose.
static PoseCue motion_at(const PoseStep *steps, size_t count, DWORD elapsed, BOOL loop)
{
    size_t i;
    if (loop) elapsed %= clip_length(steps, count);
    for (i = 0; i < count; ++i) {
        DWORD duration = steps[i].duration_ms;
        if (elapsed < duration) {
            DWORD phase = elapsed * PIXEL_UNIT / duration;
            DWORD eased = phase * phase * (3 * PIXEL_UNIT - 2 * phase) / (PIXEL_UNIT * PIXEL_UNIT);
            int next = i + 1 < count ? steps[i + 1].pose : loop ? steps[0].pose : steps[i].pose;
            return motion_between(steps[i].pose, next, (phase + eased) / 2, (int)duration);
        }
        elapsed -= duration;
    }
    return no_cue;
}

static unsigned random_below(unsigned limit)
{
    DWORD n = pet_motion.seed;
    n ^= n << 13;
    n ^= n >> 17;
    n ^= n << 5;
    pet_motion.seed = n;
    return n % limit;
}

// The pack assigns IDs in sorted filename order within each animation folder.
enum { ALERT, CARE, PLAY, DISPLAY };
static const BYTE routine_kind[] = {
    PLAY, CARE, CARE, ALERT, ALERT, CARE, CARE, DISPLAY, // swat through giggle
    PLAY, CARE, ALERT, DISPLAY, DISPLAY, DISPLAY, PLAY, PLAY, // hop through pounce
    PLAY, ALERT, CARE, PLAY, PLAY, DISPLAY, DISPLAY, ALERT, // tumble through wink
    PLAY, CARE, PLAY, CARE, PLAY, CARE, PLAY, CARE // chatter through tail wrap
};

static unsigned routine_weight(unsigned routine)
{
    static const BYTE weights[] = {6, 5, 2, 1};
    return routine <= sizeof routine_kind ? weights[routine_kind[routine - 1]] : 1;
}

static unsigned choose_routine(unsigned count, unsigned previous)
{
    unsigned i, total = 0, pick;
    if (count == 1) return 1;
    for (i = 1; i <= count; ++i)
        if (i != previous) total += routine_weight(i);
    pick = random_below(total);
    for (i = 1; i <= count; ++i) {
        if (i == previous) continue;
        if (pick < routine_weight(i)) return i;
        pick -= routine_weight(i);
    }
    return count;
}

// Hold whole display refreshes so a slower gesture still advances evenly.
static DWORD idle_routine_period(unsigned frame_ms, DWORD refresh_us, unsigned routine)
{
    static const BYTE drawing_ms[] = {67, 83, 48, 60};
    DWORD nominal = frame_ms * 1000;
    if (frame_ms != 33) return nominal;
    if (routine && routine <= sizeof routine_kind)
        nominal = drawing_ms[routine_kind[routine - 1]] * 1000u;
    return max(1, (nominal + refresh_us / 2) / refresh_us) * refresh_us;
}

static DWORD idle_routine_frame(DWORD elapsed, DWORD period_us, DWORD slack_us)
{
    return (DWORD)(((ULONGLONG)elapsed * 1000 + slack_us) / period_us);
}

// What each drawn routine means to a cat, in the same order. routine_kind
// only sets the drawing pace; the role decides when a routine fits.
enum { RT_AIR_SWAT = 1, RT_BACKWARD_STRETCH, RT_BELLY_OFFER, RT_HEAD_TILT, RT_EAR_RADAR,
       RT_EAR_SCRATCH, RT_FACE_WASH, RT_GIGGLE, RT_HAPPY_HOP, RT_KNEAD, RT_NOSE_SNIFF,
       RT_PAW_SHAKE, RT_PAW_WAVE, RT_PEEKABOO, RT_PLAY_BOW, RT_POUNCE, RT_SIDE_TUMBLE,
       RT_STARGAZE, RT_STRETCH_ONE_PAW, RT_STARTLE, RT_TAIL_CHASE, RT_TAIL_WINDMILL,
       RT_TWIRL, RT_WINK, RT_CHATTER, RT_CHEEK_RUB, RT_HEAD_SHAKE, RT_LYING_GROOM,
       RT_SIT_TURN, RT_SLEEP_PAW, RT_STALK_WIGGLE, RT_TAIL_WRAP };
#define POUNCE_CROUCH_FRAME 8u
#define SEATED_TURN_MS 840u
// GROOM washes, scratches and shakes a paw dry; STRETCH after lying still;
// SETTLE kneads before lying down; ORIENT looks, listens and sniffs; HUNT
// fixes on a target (tail lashing, play bow, pounce, swat); FRISK is a burst
// of play; ROLL shows the belly; SOCIAL is aimed at a person (the slow
// blink, and the rarer tricks).
enum { R_GROOM, R_STRETCH, R_SETTLE, R_ORIENT, R_HUNT, R_FRISK, R_ROLL, R_STARTLE, R_SOCIAL, R_ROLES };
static const BYTE routine_role[] = {
    R_HUNT, R_STRETCH, R_ROLL, R_ORIENT, R_ORIENT, R_GROOM, R_GROOM, R_SOCIAL, // swat through giggle
    R_FRISK, R_SETTLE, R_ORIENT, R_GROOM, R_SOCIAL, R_SOCIAL, R_HUNT, R_HUNT,  // hop through pounce
    R_ROLL, R_ORIENT, R_STRETCH, R_STARTLE, R_FRISK, R_HUNT, R_FRISK, R_SOCIAL, // tumble through wink
    R_HUNT, R_SOCIAL, R_GROOM, R_GROOM, R_ORIENT, R_SETTLE, R_HUNT, R_SETTLE
};
_Static_assert(RT_WINK == IDLE_BRIDGE_ROUTINE_COUNT, "preserve the bridge routine order");
_Static_assert(sizeof routine_role == RT_TAIL_WRAP && sizeof routine_kind == RT_TAIL_WRAP,
               "one role and pace per drawn routine");
// How readily a routine of one role (row) leads into one of another
// (column), before the drives weigh the target. A watch turns into a hunt,
// play and a fright end in grooming, a stretch in a wash, a roll in a stretch.
static const BYTE role_affinity[R_ROLES][R_ROLES] = {
    /*            GROOM STRETCH SETTLE ORIENT HUNT FRISK ROLL STARTLE SOCIAL */
    /* GROOM   */ {4, 1, 2, 3, 1, 1, 1, 1, 1},
    /* STRETCH */ {5, 1, 1, 3, 2, 1, 2, 1, 1},
    /* SETTLE  */ {1, 1, 1, 3, 1, 1, 1, 1, 1},
    /* ORIENT  */ {1, 1, 1, 3, 4, 1, 1, 1, 2},
    /* HUNT    */ {2, 1, 1, 2, 4, 2, 1, 1, 1},
    /* FRISK   */ {3, 1, 1, 1, 2, 3, 2, 1, 1},
    /* ROLL    */ {2, 4, 1, 1, 1, 2, 1, 1, 1},
    /* STARTLE */ {4, 1, 1, 5, 1, 1, 1, 1, 1},
    /* SOCIAL  */ {1, 1, 1, 2, 1, 1, 2, 1, 2}
};
// Percent chance that a routine of each role runs straight into another
// through its drawn bridge (scaled down when she is tired).
static const BYTE chain_chance[R_ROLES] = {25, 40, 10, 30, 55, 35, 35, 80, 20};

static BOOL routines_ready(void)
{
    return extra_ready[SECRETARY_IDLE_DETAIL] && tailmon_art[1 + SECRETARY_IDLE_DETAIL] &&
           secretary_motion_routine_count() >= IDLE_BRIDGE_ROUTINE_COUNT;
}

static BOOL wanted_ready(unsigned routine)
{
    return routines_ready() && secretary_motion_routine_frame_ms() == 33 &&
           secretary_motion_routine(routine).count;
}

static void drive(double *value, double delta)
{
    *value += delta;
    if (*value < 0) *value = 0;
    if (*value > 100) *value = 100;
}

// Cats are crepuscular: livelier around dawn and dusk, drowsier in the
// afternoon lull and the small hours. 1.0 is an ordinary hour.
static double day_activity(void)
{
    SYSTEMTIME t;
    double h, dawn, dusk, lull, night;
    GetLocalTime(&t);
    h = t.wHour + t.wMinute / 60.0;
    dawn = exp(-pow((h - 6.5) / 1.6, 2));
    dusk = exp(-pow((h - 19.0) / 2.0, 2));
    lull = exp(-pow((h - 14.0) / 2.2, 2));
    night = exp(-pow(((h < 12 ? h + 24 : h) - 27.0) / 2.0, 2));
    return 1.0 + 0.4 * (dawn + dusk) - 0.25 * lull - 0.3 * night;
}

// 0 wide awake .. 1.2 struggling to keep her eyes open.
static double sleepiness(void)
{
    double s = (100.0 - mood.energy) / 100.0 * (1.6 - 0.6 * mood.activity);
    return s < 0 ? 0 : s > 1.2 ? 1.2 : s;
}

static void init_mood(DWORD now)
{
    ZeroMemory(&mood, sizeof mood);
    ZeroMemory(&plan, sizeof plan);
    mood.energy = 70;
    mood.play = 30;
    mood.groom = 25;
    mood.curiosity = 45;
    mood.activity = day_activity();
    mood.updated = mood.still_since = mood.clock_at = now;
    mood.stimulus_at = now + 20000;
    mood.last_startle = now - 90000;
    planned_behaviour = -1;
}

static POINT pet_center(void)
{
    return (POINT){anchor.x + sprite.size.cx / 2, anchor.y + layout_height() * 3 / 5};
}

static double pointer_distance(void)
{
    POINT c = pet_center();
    return hypot(mood.pointer.x - c.x, mood.pointer.y - c.y);
}

// The pointer is on the side she has her back to.
static BOOL pointer_behind(void)
{
    POINT c = pet_center();
    return mood.known && (pet_motion.face_right ? mood.pointer.x < c.x - px(30)
                                                : mood.pointer.x > c.x + px(30));
}

static void update_mood(DWORD now, POINT pointer, BOOL hovered)
{
    DWORD gap = now - mood.updated;
    double dt = min(gap, 1000u) / 1000.0;
    mood.updated = now;
    if (!mood.activity || now - mood.clock_at >= 60000) {
        mood.activity = day_activity();
        mood.clock_at = now;
    }
    if (pointer.x > INT_MIN / 4) {
        double moved = mood.known ? hypot(pointer.x - mood.pointer.x, pointer.y - mood.pointer.y) : 0;
        POINT c = pet_center();
        double dist = hypot(pointer.x - c.x, pointer.y - c.y);
        if (dt > 0) mood.speed += (moved / dt - mood.speed) * fmin(1.0, dt / 0.15);
        if (!mood.known || abs(pointer.x - mood.rest_point.x) > px(4) || abs(pointer.y - mood.rest_point.y) > px(4)) {
            if (mood.known) last_activity = now;
            mood.rest_point = pointer;
            mood.still_since = now;
        }
        // A pointer that jumps or darts in right beside her can make her
        // start. A gap in the updates (hints were open) is no jump.
        if (mood.known && gap <= 100 && !hovered && dist < px(170) &&
            (moved > px(260) || mood.speed > px(3200)))
            mood.startled_at = now;
        mood.pointer = pointer;
        mood.known = TRUE;
        if (!hovered && dist < px(430) && mood.speed > px(140) && mood.speed < px(2600))
            drive(&mood.prey, dt * 45.0 * (1.0 - 0.5 * dist / px(430)));
        if (dist < px(240) && mood.speed < px(25) && now - mood.still_since > 1200)
            drive(&mood.social, dt * 6.0);
        else
            drive(&mood.social, -dt * 4.0);
    }
    drive(&mood.prey, -mood.prey * fmin(1.0, dt * 0.35));
    switch (pet_motion.state) {
    case PET_NAP:
        drive(&mood.energy, dt * 0.06);
        drive(&mood.play, dt * 0.02);
        drive(&mood.curiosity, dt * 0.03);
        break;
    case PET_REST:
        drive(&mood.energy, dt * 0.02);
        drive(&mood.play, dt * 0.015);
        drive(&mood.curiosity, dt * 0.04);
        break;
    case PET_WALK:
        drive(&mood.energy, -dt * (pet_motion.fast ? 0.15 : 0.06));
        drive(&mood.groom, dt * 0.02);
        break;
    default:
        drive(&mood.energy, -dt * 0.03);
        if (mood.energy > 35) drive(&mood.play, dt * 0.07 * mood.activity);
        drive(&mood.groom, dt * 0.015);
        drive(&mood.curiosity, dt * 0.08 * mood.activity);
        break;
    }
}

// A routine satisfies the drive behind it and stirs others.
static void routine_started(unsigned routine)
{
    if (!routine || routine > sizeof routine_role) return;
    switch (routine_role[routine - 1]) {
    case R_GROOM: drive(&mood.groom, -35); break;
    case R_STRETCH: drive(&mood.curiosity, 5); break;
    case R_ORIENT: drive(&mood.curiosity, -10); drive(&mood.prey, -10); break;
    case R_HUNT:
        drive(&mood.play, -22); drive(&mood.energy, -3); drive(&mood.prey, -40); drive(&mood.groom, 10);
        break;
    case R_FRISK: drive(&mood.play, -28); drive(&mood.energy, -4); drive(&mood.groom, 12); break;
    case R_ROLL: drive(&mood.social, -30); drive(&mood.play, -8); drive(&mood.groom, 5); break;
    case R_STARTLE: mood.prey = 0; drive(&mood.groom, 25); drive(&mood.curiosity, 15); break;
    case R_SOCIAL: drive(&mood.social, -40); break;
    default: break;
    }
}

// How much she wants a routine of this role now, per routine (x100).
static unsigned role_weight(unsigned role)
{
    double sleepy = sleepiness(), w;
    unsigned i, size = 0;
    switch (role) {
    case R_GROOM: w = 3.0 + mood.groom / 12; break;
    case R_STRETCH: w = 1.2 + (mood.energy > 70 ? 0.8 : 0); break;
    case R_SETTLE: w = 0.4 + 2.0 * sleepy; break;
    case R_ORIENT: w = 4.5 + mood.curiosity / 20 + mood.prey / 12; break;
    case R_HUNT: w = mood.energy < 25 ? 0 : mood.play * mood.energy * mood.activity / 1400 + mood.prey / 10; break;
    case R_FRISK: w = mood.energy < 40 ? 0 : mood.play * mood.energy * mood.activity / 2200; break;
    case R_ROLL: w = 0.4 + mood.social / 50 + (sleepy < 0.5 ? mood.play / 120 : 0); break;
    case R_STARTLE: w = 0.12; break;
    default: w = 0.35 + fmin(mood.social, 60) / 25; break;
    }
    for (i = 0; i < IDLE_BRIDGE_ROUTINE_COUNT; ++i) size += routine_role[i] == role;
    return size ? (unsigned)(w * 100.0 / size) : 0;
}

static unsigned choose_natural_routine(void)
{
    unsigned weight[IDLE_BRIDGE_ROUTINE_COUNT + 1] = {0}, i, total = 0, pick;
    for (i = 1; i <= IDLE_BRIDGE_ROUTINE_COUNT; ++i)
        if (i != idle_motion.last_routine && i != idle_motion.prev_routine)
            total += weight[i] = role_weight(routine_role[i - 1]);
    if (!total) return 0;
    pick = random_below(total);
    for (i = 1; i <= IDLE_BRIDGE_ROUTINE_COUNT; ++i) {
        if (pick < weight[i]) return i;
        pick -= weight[i];
    }
    return 0;
}

// Picks the drawn bridge from this routine straight into a follow-up, or 0
// to end the bout. Any of the 200 bridges can play when the follow-up suits
// the moment. A hunt (watch, lash, bow, pounce) or a fright (start, look,
// wash) can run to three routines; anything else stops after two.
static unsigned choose_follow_bridge(unsigned source, unsigned chain)
{
    const unsigned length = sizeof idle_bridges / sizeof *idle_bridges;
    unsigned weight[sizeof idle_bridges / sizeof *idle_bridges], index, total = 0, pick, role, limit;
    if (secretary_motion_bridge_count() != length || !source || source > IDLE_BRIDGE_ROUTINE_COUNT) return 0;
    role = routine_role[source - 1];
    limit = role == R_HUNT || role == R_STARTLE || (role == R_ORIENT && mood.prey > 40) ? 2 : 1;
    if (chain >= limit || random_below(100) >= chain_chance[role] * (0.45 + mood.energy / 250.0))
        return 0;
    for (index = 0; index < length; ++index) {
        unsigned target = idle_bridges[index].target;
        weight[index] = 0;
        if (idle_bridges[index].source != source || target == idle_motion.prev_routine ||
            !target || target > IDLE_BRIDGE_ROUTINE_COUNT) continue;
        total += weight[index] = role_affinity[role][routine_role[target - 1]] *
                                 role_weight(routine_role[target - 1]);
    }
    if (!total) return 0;
    pick = random_below(total);
    for (index = 0; index < length; ++index) {
        if (pick < weight[index]) return index + 1;
        pick -= weight[index];
    }
    return 0;
}

// One routine from a list (repeat an entry to favour it), not the last one.
static unsigned pick_routine(const BYTE *choices, unsigned count)
{
    unsigned options[16], i, n = 0;
    for (i = 0; i < count && n < 16; ++i)
        if (choices[i] != idle_motion.last_routine) options[n++] = choices[i];
    return n ? options[random_below(n)] : choices[0];
}
#define PICK(...) pick_routine((const BYTE[]){__VA_ARGS__}, sizeof((const BYTE[]){__VA_ARGS__}))

static unsigned groom_routine(void)
{
    return PICK(RT_FACE_WASH, RT_FACE_WASH, RT_EAR_SCRATCH, RT_EAR_SCRATCH, RT_PAW_SHAKE);
}

static unsigned frisk_routine(void)
{
    return PICK(RT_HAPPY_HOP, RT_TAIL_CHASE, RT_TWIRL);
}

static unsigned watch_routine(void)
{
    return PICK(RT_EAR_RADAR, RT_EAR_RADAR, RT_HEAD_TILT, RT_HEAD_TILT, RT_STARGAZE, RT_NOSE_SNIFF);
}

static unsigned social_routine(void)
{
    if (sleepiness() > 0.6) return PICK(RT_WINK, RT_WINK, RT_BELLY_OFFER);
    return PICK(RT_WINK, RT_WINK, RT_WINK, RT_BELLY_OFFER, RT_BELLY_OFFER, RT_SIDE_TUMBLE,
                RT_PAW_WAVE, RT_PEEKABOO, RT_GIGGLE);
}

// Asks the idle player for a routine; it pushes roaming back so that the
// routine plays first. follow: DO_* to start once it ends, or -1.
static BOOL plan_routine(DWORD now, unsigned routine, DWORD delay, BOOL urgent, int follow)
{
    if (!routine || routine > sizeof routine_role || !routines_ready() ||
        !secretary_motion_routine(routine).count) return FALSE;
    plan.routine = routine;
    plan.follow = follow >= 0 ? (unsigned)follow + 1 : 0;
    plan.after = 0;
    plan.at = now + delay;
    plan.until = plan.at + 6000;
    plan.urgent = urgent;
    if ((LONG)(pet_motion.next - (plan.at + 1500)) < 0) pet_motion.next = plan.at + 1500;
    return TRUE;
}

// Odds (percent) that a quiet spell ends in a routine rather than an accent.
static unsigned spontaneous_chance(BOOL roles)
{
    double arousal, p;
    if (!roles) return 34;
    arousal = (mood.curiosity + mood.play + 2.0 * mood.prey) / 200.0;
    p = 24.0 * (0.6 + arousal) * (1.0 - 0.45 * sleepiness());
    return (unsigned)(p < 10 ? 10 : p > 50 ? 50 : p);
}

// Accents between breaths: a drowsy or friendly cat slow-blinks, an alert
// one glances, flicks an ear, lashes her tail or listens.
static unsigned accent_weight(unsigned clip)
{
    double sleepy = sleepiness(), w;
    switch (clip) {
    case 1: w = 40; break;
    case 2: w = 20 + 40 * sleepy + mood.social / 2.5; break;
    case 3: w = 30 + mood.prey / 2 + mood.curiosity / 4; break;
    case 4: w = 30 + mood.prey / 5; break;
    case 5: w = 20 + mood.prey / 4; break;
    case 6: w = 20 + mood.curiosity / 4; break;
    default: w = 20 + mood.curiosity / 3 + mood.prey / 3; break;
    }
    return (unsigned)w;
}

static unsigned idle_routine_end(SecretaryMotion routine, unsigned bridge)
{
    // Keep the slice through the exit drawing, then show one bridge drawing.
    return bridge ? routine.count + 4 - idle_bridges[bridge - 1].source_trim
                  : routine.count + 2;
}

static PoseCue natural_idle(DWORD now)
{
    PoseClip clip = idle_clips[idle_motion.clip];
    SecretaryMotion routine = secretary_motion_routine(idle_motion.routine);
    unsigned frame_ms = secretary_motion_routine_frame_ms();
    DWORD refresh_us = (DWORD)frame_interval_us;
    DWORD period_us = idle_routine_period(frame_ms, refresh_us, idle_motion.routine);
    // A timer can wake slightly before or after its display slot.
    DWORD slack_us = frame_ms == 33 ? refresh_us / 2 : 0;
    DWORD elapsed = (now - idle_motion.started) * idle_motion.tempo / 100;
    DWORD frame = routine.count ? idle_routine_frame(elapsed, period_us, slack_us) : 0;
    unsigned end = idle_routine_end(routine, idle_motion.bridge);
    // The stalking clip joins the low crouch in pounce without standing up.
    if (idle_motion.routine == RT_STALK_WIGGLE) --end;
    BOOL finished = routine.count ? frame >= end : elapsed >= clip_length(clip.steps, clip.count);
    BOOL resumed = !idle_motion.tempo || now - idle_motion.seen > 100;
    BOOL roles = routines_ready();
    // An urgent plan (a fright, something darting past) cuts a breath short.
    BOOL cut = roles && plan.routine && plan.urgent && !idle_motion.routine && !idle_motion.clip &&
               (LONG)(now - plan.at) >= 0;
    idle_motion.seen = now;
    if (resumed || finished || cut) {
        unsigned routines = min(secretary_motion_routine_count(), IDLE_BRIDGE_ROUTINE_COUNT);
        BOOL join_next = !resumed && idle_motion.bridge;
        BOOL follow_routine = !resumed && finished && routine.count && idle_motion.after;
        BOOL planned = FALSE;
        unsigned entry = join_next ? idle_bridges[idle_motion.bridge - 1].entry : 0;
        unsigned target = join_next ? idle_bridges[idle_motion.bridge - 1].target :
                          follow_routine ? idle_motion.after : 0;
        unsigned chain = join_next ? idle_motion.chain + 1 : 0;
        DWORD joined_offset = join_next ? ((end - entry) * period_us + 500) / 1000 : 0;
        if (follow_routine && idle_motion.routine == RT_STALK_WIGGLE) entry = POUNCE_CROUCH_FRAME;
        if (routine.count && !join_next && !follow_routine && !resumed) {
            if (idle_motion.follow) {
                // The routine was the first step of something (kneading
                // before lying down): go on with it after a beat.
                planned_behaviour = (int)idle_motion.follow - 1;
                pet_motion.next = now + 300 + random_below(500);
            } else {
                // Both idle routines and the independent roaming scheduler must
                // leave room for the cat to settle after the final drawing.
                DWORD rest = 6000 + random_below(6001);
                if ((LONG)(pet_motion.next - now) < (LONG)rest) pet_motion.next = now + rest;
            }
            idle_motion.breaths = 3 + random_below(4);
        }
        if (!join_next) idle_motion.follow = 0;
        idle_motion.after = 0;
        idle_motion.routine = idle_motion.bridge = 0;
        routine = (SecretaryMotion){0};
        if (resumed) idle_motion.breaths = 3 + random_below(3);
        if (plan.routine && (LONG)(now - plan.until) > 0) plan.routine = 0;
        if (!join_next && !follow_routine && roles && plan.routine && (LONG)(now - plan.at) >= 0) {
            target = plan.routine;
            idle_motion.follow = plan.follow;
            idle_motion.after = plan.after;
            plan.routine = 0;
            planned = TRUE;
        }
        if (idle_motion.breaths && !join_next && !follow_routine && !planned) {
            --idle_motion.breaths;
            idle_motion.clip = 0;
        } else if (routines && (join_next || follow_routine || planned || random_below(100) < spontaneous_chance(roles))) {
            unsigned pick = target ? target : roles ? choose_natural_routine() : 0;
            if (!pick) pick = choose_routine(routines, idle_motion.last_routine);
            idle_motion.prev_routine = idle_motion.last_routine;
            idle_motion.routine = idle_motion.last_routine = pick;
            idle_motion.chain = chain;
            routine = secretary_motion_routine(pick);
            period_us = idle_routine_period(frame_ms, refresh_us, pick);
            idle_motion.clip = 0;
            if (roles) routine_started(pick);
            if (pick == RT_STALK_WIGGLE) idle_motion.after = RT_POUNCE;
            if (pick == RT_EAR_SCRATCH && !idle_motion.after && !idle_motion.follow &&
                wanted_ready(RT_HEAD_SHAKE) && random_below(3) == 0)
                idle_motion.after = RT_HEAD_SHAKE;
            if (roles && frame_ms == 33 && !idle_motion.follow && !idle_motion.after)
                idle_motion.bridge = choose_follow_bridge(pick, chain);
        } else {
            unsigned last = sizeof idle_clips / sizeof *idle_clips - 1;
            unsigned weights[sizeof idle_clips / sizeof *idle_clips] = {0}, total = 0, i, pick = 1, roll;
            for (i = 1; i <= (bundled_accents ? last - 1 : 3); ++i)
                if (i != idle_motion.last_accent) total += weights[i] = accent_weight(i);
            if (extra_ready[SECRETARY_ATTENTION] && idle_motion.last_accent != last)
                total += weights[last] = accent_weight(last);
            roll = random_below(total);
            for (i = 1; i <= last; ++i) {
                if (roll < weights[i]) { pick = i; break; }
                roll -= weights[i];
            }
            idle_motion.clip = idle_motion.last_accent = pick;
            idle_motion.breaths = 1 + random_below(3) + (sleepiness() > 0.7);
        }
        if (join_next) {
            idle_motion.started += joined_offset;
            elapsed = now - idle_motion.started;
        } else {
            elapsed = (entry * period_us + 500) / 1000;
            idle_motion.started = now - elapsed;
        }
        frame = routine.count ? idle_routine_frame(elapsed, period_us, slack_us) : 0;
        // A drowsy cat breathes more slowly.
        idle_motion.tempo = routine.count && frame_ms == 33 ? 100 :
                            80 + random_below(26) - (unsigned)(12 * sleepiness());
        clip = idle_clips[idle_motion.clip];
    }
    if (routine.count) {
        int sample_ms = (int)((period_us + 500) / 1000);
        if (idle_motion.bridge && frame + 1 == idle_routine_end(routine, idle_motion.bridge))
            return (PoseCue){IDLE_DETAIL_FIRST, sample_ms, -1, 0, IDLE_BRIDGE_CUE + idle_motion.bridge};
        if (frame && frame <= routine.count)
            return (PoseCue){IDLE_DETAIL_FIRST, sample_ms, -1, frame - 1, idle_motion.routine};
        return HOLD(IDLE_DETAIL_FIRST, sample_ms);
    }
    return motion_at(clip.steps, clip.count, elapsed, FALSE);
}

static BOOL finishing_idle_gesture(DWORD now)
{
    PoseClip clip = idle_clips[idle_motion.clip];
    DWORD elapsed = (now - idle_motion.started) * idle_motion.tempo / 100;
    if (now - idle_motion.seen > 100) return FALSE;
    // The idle player clears the routine and schedules the settling interval
    // on its last tick. Let it do so before roaming can claim that tick.
    if (idle_motion.routine) return TRUE;
    // A routine asked for plays before anything else starts.
    if (plan.routine && (LONG)(now - plan.until) <= 0 && routines_ready()) return TRUE;
    return idle_motion.clip && elapsed < clip_length(clip.steps, clip.count);
}

static void wait_to_roam(DWORD now, DWORD delay)
{
    pet_motion.state = PET_WAIT;
    pet_motion.next = now + delay;
}

static void start_state(DWORD now, int state)
{
    pet_motion.state = state;
    pet_motion.started = now;
}

static PoseClip turn_clip(void)
{
    if (pet_motion.fast) return (PoseClip){CLIP(turning_run)};
    if (extra_ready[SECRETARY_WALK_DETAIL]) return (PoseClip){CLIP(turning_detail)};
    return (PoseClip){CLIP(turning_walk)};
}

static PoseClip gesture_clip(int state)
{
    if (state == PET_LOOK)
        return pet_motion.long_clip ? (PoseClip){CLIP(looking)} : (PoseClip){CLIP(looking_quick)};
    return pet_motion.long_clip ? (PoseClip){CLIP(grooming_long)} : (PoseClip){CLIP(grooming)};
}

static void start_gesture(DWORD now, int state)
{
    PoseClip clip;
    start_state(now, state);
    if (state == PET_GROOM) drive(&mood.groom, -45);
    else drive(&mood.curiosity, -12);
    pet_motion.long_clip = random_below(100) < 55;
    clip = gesture_clip(state);
    pet_motion.clip_ms = clip_length(clip.steps, clip.count);
    pet_motion.duration = pet_motion.clip_ms * (85 + random_below(41)) / 100;
}

// Idle pauses: mostly short, often longer, sometimes a long still sit.
static DWORD idle_pause(void)
{
    unsigned roll = random_below(100);
    if (roll < 55) return 8000 + random_below(10000);
    if (roll < 87) return 18000 + random_below(17000);
    return 35000 + random_below(25000);
}

// Deep sleep lasts minutes: usually 2-6, often 6-15, sometimes 15-35.
static DWORD nap_length(void)
{
    unsigned roll = random_below(100);
    if (roll < 45) return 120000 + random_below(240000);
    if (roll < 80) return 360000 + random_below(540000);
    return 900000 + random_below(1200000);
}

static void schedule_twitch(DWORD now)
{
    pet_motion.twitch_at = now + SLEEP_BREATH_MS * (5 + random_below(14));
    pet_motion.paw_shift = bundled_accents && wanted_ready(RT_SLEEP_PAW) && random_below(3) == 0;
}

static PoseClip nap_entry(void)
{
    if (pet_motion.from_rest)
        return bundled_accents ? (PoseClip){CLIP(curling_up)} : (PoseClip){CLIP(curling_up_custom)};
    return bundled_accents ? (PoseClip){CLIP(falling_asleep)} : (PoseClip){CLIP(falling_asleep_custom)};
}

static void start_nap(DWORD now, BOOL from_rest)
{
    PoseClip clip;
    start_state(now, PET_NAP);
    pet_motion.from_rest = from_rest;
    clip = nap_entry();
    pet_motion.clip_ms = clip_length(clip.steps, clip.count);
    // A tired cat sleeps longer; a barely sleepy one only dozes.
    pet_motion.duration = pet_motion.clip_ms + SLEEP_BREATH_MS *
                          (DWORD)(nap_length() * (0.55 + 0.6 * sleepiness()) / SLEEP_BREATH_MS);
    schedule_twitch(now + pet_motion.clip_ms);
    reaction = REACT_NONE;
    command_pose = 0;
}

static PoseClip stretch_clip(void)
{
    if (!bundled_accents) return (PoseClip){CLIP(stretching_custom)};
    if (pet_motion.long_clip) return (PoseClip){CLIP(stretching)};
    return (PoseClip){CLIP(stretching_short)};
}

static void start_stretch(DWORD now)
{
    PoseClip clip;
    start_state(now, PET_STRETCH);
    pet_motion.long_clip = random_below(100) < 65;
    clip = stretch_clip();
    pet_motion.clip_ms = clip_length(clip.steps, clip.count);
}

static void start_walk(DWORD now)
{
    PoseClip turn;
    int margin = px(17);
    // Explore takes a shorter, deliberate hop; a scamper is a short dash; else a full roam.
    int distance = pet_motion.walk_kind == 1 ? px(60 + random_below(110)) :
                   pet_motion.walk_kind == 2 ? px(70 + random_below(120)) :
                   px(105 + random_below(270));
    int left = work.left + margin, right = work.right - sprite.size.cx - margin;
    int top = work.top + (work.bottom - work.top) * 2 / 5;
    int bottom = work.bottom - layout_height() - margin;
    int direction = random_below(2) ? 1 : -1;
    int x = clamp(anchor.x + direction * distance, left, right);
    BOOL stay_low = random_below(3) != 0;
    int y_drift = (int)random_below(stay_low ? 111 : 271) - (stay_low ? 55 : 135);
    BOOL approach = pet_motion.walk_kind == 3 && mood.known;
    int dy;

    if (approach) {
        // Walk up to a resting pointer and sit a little short of it, on her
        // own side, so it never ends up over her (and a click there still
        // reaches the window under it).
        POINT c = pet_center();
        int side = mood.pointer.x < c.x ? 1 : -1;
        x = clamp(mood.pointer.x + side * px(170) - sprite.size.cx / 2, left, right);
    } else if (abs(x - anchor.x) < px(55))
        x = clamp(anchor.x - direction * distance, left, right);
    int rise = abs(x - anchor.x) / 4;
    dy = approach ? clamp(mood.pointer.y - layout_height() * 3 / 5 - anchor.y, -rise, rise)
                  : clamp(px(y_drift), -rise, rise);
    pet_motion.goal = (POINT){x, clamp(anchor.y + dy, top, bottom)};
    pet_motion.origin = anchor;
    pet_motion.distance = hypot(pet_motion.goal.x - anchor.x, pet_motion.goal.y - anchor.y);
    pet_motion.stop = pet_motion.distance;
    pet_motion.curve = (int)random_below(2 * (unsigned)(rise / 4) + 1) - rise / 4;
    pet_motion.left = x < anchor.x;
    pet_motion.face_right = !pet_motion.left;
    // A scamper always runs; otherwise a long trip now and then becomes a
    // spontaneous run. Only some walks stop for a pointer that comes close, and
    // a scamper commits to its dash. Explore ends by looking around the new spot.
    pet_motion.fast = pet_motion.walk_kind == 2 ||
                      (!approach && abs(x - anchor.x) > px(200) && random_below(5) == 0);
    pet_motion.then_look = pet_motion.walk_kind == 1 || approach;
    pet_motion.then_routine = pet_motion.then_after = 0;
    pet_motion.curious = approach || (pet_motion.walk_kind != 2 && random_below(100) < 40);
    // An approach is a slow, deliberate walk.
    pet_motion.cruise = px(pet_motion.fast ? 68 + random_below(17) :
                           approach ? 30 + random_below(10) : 37 + random_below(19));
    pet_motion.speed = pet_motion.gait = pet_motion.traveled = 0.0;
    start_state(now, PET_TURN);
    turn = turn_clip();
    pet_motion.clip_ms = clip_length(turn.steps, turn.count);
}

static BOOL seated_turn(void)
{
    return pet_motion.walk_kind == 4 && wanted_ready(RT_SIT_TURN);
}

// Turn on the spot. With the seated drawing, keep the old facing direction
// until the pose reaches its mirrored endpoint.
static void start_face(DWORD now)
{
    PoseClip turn;
    pet_motion.walk_kind = 4;
    pet_motion.origin = pet_motion.goal = anchor;
    pet_motion.distance = pet_motion.stop = pet_motion.traveled = 0.0;
    pet_motion.speed = pet_motion.gait = 0.0;
    pet_motion.curve = 0;
    pet_motion.fast = pet_motion.curious = pet_motion.then_look = FALSE;
    pet_motion.then_routine = pet_motion.then_after = 0;
    pet_motion.cruise = px(40);
    start_state(now, PET_TURN);
    if (seated_turn()) {
        pet_motion.clip_ms = SEATED_TURN_MS;
        return;
    }
    pet_motion.face_right = !pet_motion.face_right;
    pet_motion.left = !pet_motion.face_right;
    turn = turn_clip();
    pet_motion.clip_ms = clip_length(turn.steps, turn.count);
}

// Plays a drawn routine from the idle loop next. FALSE: no routines.
static BOOL idle_then(DWORD now, unsigned routine, int follow)
{
    if (!routine || !routines_ready()) return FALSE;
    wait_to_roam(now, idle_pause());
    return plan_routine(now, routine, 0, FALSE, follow);
}

static void groom_now(DWORD now)
{
    if (random_below(100) < 40 && idle_then(now, groom_routine(), -1)) return;
    if (extra_ready[SECRETARY_REST]) start_gesture(now, PET_GROOM);
    else wait_to_roam(now, idle_pause());
}

// Either stretch: the drawn forward and backward stretches or the original.
static void stretch_now(DWORD now, BOOL waking)
{
    int follow = waking && now - last_yawn >= 60000 && random_below(100) < 30 ? DO_YAWN : -1;
    if (random_below(100) < 50 &&
        idle_then(now, PICK(RT_BACKWARD_STRETCH, RT_STRETCH_ONE_PAW), follow)) return;
    if (extra_ready[SECRETARY_REST]) start_stretch(now);
    else wait_to_roam(now, idle_pause());
}

static BOOL play_roaming(void)
{
    return g_cfg.secretary_play && g_cfg.secretary_roam && extra_ready[SECRETARY_MOVEMENT];
}

// What she does on reaching a new spot: sniff it, look about, or after a
// dash keep playing or groom.
static void arrive(DWORD now)
{
    int kind = pet_motion.walk_kind;
    unsigned routine = pet_motion.then_routine, after = pet_motion.then_after, roll = random_below(100);
    BOOL look = pet_motion.then_look && g_cfg.secretary_play && extra_ready[SECRETARY_ATTENTION];
    pet_motion.then_look = FALSE;
    pet_motion.then_routine = pet_motion.then_after = 0;
    pet_motion.walk_kind = 0;
    if (!routine && kind != 4) {
        switch (kind) {
        case 0: routine = roll < 15 ? RT_NOSE_SNIFF : roll < 22 ? RT_EAR_RADAR : roll < 26 ? RT_STARGAZE : 0; break;
        case 1: routine = roll < 40 ? RT_NOSE_SNIFF : roll < 50 ? RT_HEAD_TILT : 0; break;
        case 2: routine = roll < 30 && mood.play > 35 ? frisk_routine() : roll < 60 ? groom_routine() : 0; break;
        default:
            if (wanted_ready(RT_CHEEK_RUB) && mood.known && !pointer_behind() &&
                now - mood.still_since > 3000 && pointer_distance() < px(250) && roll < 55)
                routine = RT_CHEEK_RUB;
            else
                routine = roll < 35 ? RT_NOSE_SNIFF : roll < 60 ? RT_WINK : roll < 80 ? RT_HEAD_TILT : 0;
            break;
        }
    }
    if (routine && idle_then(now, routine, -1)) {
        plan.after = after;
        return;
    }
    if (look) start_gesture(now, PET_LOOK);
    else wait_to_roam(now, idle_pause());
}

// Waking: usually a stretch, sometimes a wash first.
static void after_wake(DWORD now)
{
    unsigned roll = random_below(100);
    drive(&mood.groom, 30);
    drive(&mood.curiosity, 15);
    if (roll < 70) stretch_now(now, TRUE);
    else if (roll < 85) groom_now(now);
    else wait_to_roam(now, idle_pause());
}

// After a stretch: a yawn, a wash, or (rested and frisky) a sudden dash.
static void after_stretch(DWORD now)
{
    unsigned roll = random_below(100);
    if (roll < 30 && now - last_yawn >= 60000) {
        start_state(now, PET_YAWN);
        last_yawn = now;
    } else if (roll < 55)
        groom_now(now);
    else if (roll < 68 && mood.energy > 85 && mood.play > 45 && play_roaming()) {
        pet_motion.walk_kind = 2;
        drive(&mood.play, -40);
        start_walk(now);
    } else
        wait_to_roam(now, idle_pause());
}

// Put down after being carried, a cat often shakes a paw or washes, or
// walks a few steps off.
static void land_follow_up(DWORD now)
{
    unsigned roll = random_below(100);
    drive(&mood.groom, 35);
    if (!routines_ready()) return;
    if (roll < 30 && wanted_ready(RT_HEAD_SHAKE))
        plan_routine(now, RT_HEAD_SHAKE, 500, FALSE, -1);
    else if (roll < 45) plan_routine(now, random_below(2) ? RT_PAW_SHAKE : RT_FACE_WASH, 500, FALSE, -1);
    else if (roll < 65 && g_cfg.secretary_roam && extra_ready[SECRETARY_MOVEMENT])
        planned_behaviour = DO_EXPLORE;
}

// Pointer stimuli while she sits free: a pointer jumping in beside her can
// startle her, one darting about nearby makes her watch and then hunt it, and
// one resting close by gets a slow blink or a roll. If it is behind her she
// turns round first. play = 0 turns all of this off.
static BOOL respond_to_pointer(DWORD now, BOOL hovered)
{
    POINT c;
    BOOL behind, above, turn_ok;
    if (!g_cfg.secretary_play || !routines_ready() || plan.routine || idle_motion.routine ||
        now - idle_motion.seen > 100 || !mood.known || (LONG)(now - mood.stimulus_at) < 0)
        return FALSE;
    c = pet_center();
    behind = pointer_behind();
    above = mood.pointer.y < c.y - px(110);
    turn_ok = extra_ready[SECRETARY_MOVEMENT] && !hovered;
    if (!hovered && now - mood.startled_at < 300 && now - mood.last_startle > 90000 && mood.energy > 15) {
        mood.last_startle = now;
        if (random_below(100) < 30) {
            mood.stimulus_at = now + 20000;
            return plan_routine(now, RT_STARTLE, 0, TRUE, -1);
        }
    }
    if (!hovered && mood.prey > 55 && mood.energy > 25 && mood.play > 20) {
        unsigned watch = above ? PICK(RT_STARGAZE, RT_STARGAZE, RT_HEAD_TILT)
                               : PICK(RT_EAR_RADAR, RT_EAR_RADAR, RT_HEAD_TILT, RT_TAIL_WINDMILL);
        unsigned hunt = above ? RT_AIR_SWAT : PICK(RT_PLAY_BOW, RT_PLAY_BOW, RT_POUNCE, RT_TAIL_WINDMILL);
        BOOL keen = mood.prey > 85 && mood.play > 55;
        BOOL stalk = !above && mood.play > 30 && wanted_ready(RT_STALK_WIGGLE);
        mood.stimulus_at = now + 15000 + random_below(20000);
        if (above && wanted_ready(RT_CHATTER) && random_below(3) != 0) watch = RT_CHATTER;
        if (behind && turn_ok && random_below(100) < 70) {
            start_face(now);
            pet_motion.then_routine = watch;
            pet_motion.then_after = stalk ? RT_STALK_WIGGLE : 0;
            return TRUE;
        }
        if (!behind && stalk) {
            if (!plan_routine(now, watch, 0, TRUE, -1)) return FALSE;
            plan.after = RT_STALK_WIGGLE;
            return TRUE;
        }
        return plan_routine(now, keen && random_below(100) < 40 ? hunt : watch, 0, TRUE, -1);
    }
    if (mood.social > 70) {
        mood.social = 0;
        mood.stimulus_at = now + 45000 + random_below(45000);
        if (random_below(2)) return FALSE;
        if (behind && turn_ok && random_below(100) < 60) {
            start_face(now);
            pet_motion.then_routine = random_below(2) ? RT_WINK : 0;
            return TRUE;
        }
        return plan_routine(now, hovered ? RT_WINK : social_routine(), 0, FALSE, -1);
    }
    return FALSE;
}

// Before lying down a cat often kneads the spot or turns round on it.
static BOOL pre_rest(DWORD now, int behaviour)
{
    unsigned roll = random_below(100);
    unsigned routine = roll < 25 ? RT_KNEAD : roll < 33 ? RT_TWIRL :
                       roll < 53 && wanted_ready(RT_TAIL_WRAP) ? RT_TAIL_WRAP : 0;
    return routine && idle_then(now, routine, behaviour);
}

static BOOL approach_ok(DWORD now, DWORD user_idle)
{
    POINT c = pet_center();
    return mood.known && user_idle > 8000 && now - mood.still_since > 3000 &&
           PtInRect(&work, mood.pointer) && abs(mood.pointer.x - c.x) > px(240) &&
           pointer_distance() < px(1100) && (mood.curiosity > 15 || mood.social > 15);
}

static BOOL face_ok(DWORD now, BOOL hovered)
{
    return extra_ready[SECRETARY_MOVEMENT] && !hovered && pointer_behind() &&
           now - mood.still_since > 2500 && pointer_distance() < px(700) &&
           PtInRect(&work, mood.pointer);
}

// Where the walk has really carried her, before rounding to the anchor pixel
// (walk_at): frame places the window between pixels from it (place_subpixel).
static double walk_x, walk_y;
static POINT walk_at = {LONG_MIN, LONG_MIN};

static void advance_walk(DWORD now, double seconds, BOOL stopping)
{
    double acceleration = px(pet_motion.fast ? 115 : 80);
    double remaining, goal_speed, step, progress;
    if (stopping && pet_motion.stop == pet_motion.distance)
        pet_motion.stop = fmin(pet_motion.distance, pet_motion.traveled +
                              pet_motion.speed * pet_motion.speed / (2.0 * acceleration) + px(4));
    remaining = fmax(0.0, pet_motion.stop - pet_motion.traveled);
    goal_speed = fmin(pet_motion.cruise, sqrt(2.0 * acceleration * remaining));

    if (pet_motion.speed < goal_speed)
        pet_motion.speed = fmin(goal_speed, pet_motion.speed + acceleration * seconds);
    else
        pet_motion.speed = fmax(goal_speed, pet_motion.speed - acceleration * seconds);
    step = fmin(remaining, pet_motion.speed * seconds);
    if (remaining <= 1.0 || step >= remaining) {
        step = remaining;
        pet_motion.state = PET_SETTLE;
        pet_motion.started = now;
    }
    pet_motion.traveled += step;
    pet_motion.gait += step / px(pet_motion.fast ? 8 : extra_ready[SECRETARY_WALK_DETAIL] ? 3 : 7);
    progress = pet_motion.distance > 0 ? pet_motion.traveled / pet_motion.distance : 1.0;
    walk_x = pet_motion.origin.x + (pet_motion.goal.x - pet_motion.origin.x) * progress;
    walk_y = pet_motion.origin.y + (pet_motion.goal.y - pet_motion.origin.y) * progress +
             pet_motion.curve * sin(progress * 3.14159265);
    anchor.x = (LONG)lround(walk_x);
    anchor.y = (LONG)lround(walk_y);
    clamp_anchor();
    walk_at = anchor;
}

// Chooses what an idle cat does next. Weights follow her mood and the
// context: low energy, the afternoon lull or a quiet user make rest and
// sleep likelier, a recent nap makes them rarer, curiosity sends her
// walking, an urge to groom or play shows, and the last choice is damped so
// the same behaviour seldom repeats. A behaviour the previous routine led
// into (planned_behaviour) goes first.
static void pick_behaviour(DWORD now, BOOL hovered)
{
    unsigned weight[DO_COUNT] = {0}, total = 0, roll;
    DWORD user_idle = now - last_activity;
    BOOL slept_lately = last_nap_end && now - last_nap_end < 240000;
    BOOL roam = g_cfg.secretary_roam && extra_ready[SECRETARY_MOVEMENT];
    BOOL planned = planned_behaviour >= 0 && planned_behaviour < DO_COUNT;
    double sleepy = sleepiness(), w[DO_COUNT] = {0};
    int i, pick = DO_STILL;

    if (planned) {
        pick = planned_behaviour;
    } else {
        if (roam && !hovered) w[DO_WALK] = (user_idle > 120000 ? 10 : 18) + mood.curiosity / 7;
        // Playful extras: explore walks to a spot and looks around there, a
        // scamper is a short dash, an approach walks up to a resting pointer.
        // All are roaming moves, so roam gates them as well.
        if (g_cfg.secretary_play && roam && !hovered) {
            if (extra_ready[SECRETARY_ATTENTION])
                w[DO_EXPLORE] = (user_idle > 60000 ? 7 : 5) + mood.curiosity / 12;
            if (mood.energy > 40) w[DO_SCAMPER] = 2 + mood.play * mood.energy * mood.activity / 2500;
            if (approach_ok(now, user_idle)) w[DO_APPROACH] = 10 + mood.curiosity / 8 + mood.social / 8;
        }
        if (g_cfg.secretary_play && face_ok(now, hovered)) w[DO_FACE] = 6 + mood.social / 8 + mood.curiosity / 20;
        if (extra_ready[SECRETARY_REST]) {
            w[DO_GROOM] = 7 + mood.groom / 7;
            w[DO_STRETCH] = slept_lately ? 3 : mood.energy > 60 ? 6 : 4;
            w[DO_REST] = slept_lately ? 4 : 6 + 22 * sleepy + min(user_idle / 20000, 14u);
            w[DO_NAP] = slept_lately ? 1 : 1 + 16 * sleepy * sleepy + min(user_idle / 30000, 10u);
            // Freshly rested, she stays up for a while.
            if (mood.energy > 85) {
                w[DO_NAP] *= 0.3;
                w[DO_REST] *= 0.6;
            }
        }
        if (extra_ready[SECRETARY_ATTENTION]) w[DO_LOOK] = 8 + mood.curiosity / 10 + mood.prey / 10;
        if (now - last_yawn >= 90000) w[DO_YAWN] = 3 + 6 * sleepy;
        w[DO_STILL] = 16;
        for (i = 0; i < DO_COUNT; ++i) weight[i] = (unsigned)(w[i] * 10);
        if (last_behaviour >= 0 && weight[last_behaviour] > 30) weight[last_behaviour] /= 3;
        for (i = 0; i < DO_COUNT; ++i) total += weight[i];
        roll = random_below(total);
        for (i = 0; i < DO_COUNT; ++i) {
            if (roll < weight[i]) { pick = i; break; }
            roll -= weight[i];
        }
    }
    planned_behaviour = -1;
    last_behaviour = pick;
    switch (pick) {
    case DO_WALK:
    case DO_EXPLORE:
    case DO_SCAMPER:
    case DO_APPROACH:
        if (!roam || (pick == DO_APPROACH && !mood.known)) {
            wait_to_roam(now, idle_pause());
            break;
        }
        pet_motion.walk_kind = pick == DO_EXPLORE ? 1 : pick == DO_SCAMPER ? 2 : pick == DO_APPROACH ? 3 : 0;
        if (pick == DO_SCAMPER) {
            drive(&mood.play, -30);
            drive(&mood.energy, -5);
            drive(&mood.groom, 12);
        } else
            drive(&mood.curiosity, pick == DO_WALK ? -25 : -20);
        if (pick == DO_APPROACH) drive(&mood.social, -10);
        start_walk(now);
        break;
    case DO_FACE:
        if (extra_ready[SECRETARY_MOVEMENT]) start_face(now);
        else wait_to_roam(now, idle_pause());
        break;
    case DO_GROOM:
        groom_now(now);
        break;
    case DO_STRETCH:
        stretch_now(now, FALSE);
        break;
    case DO_REST:
        if (!planned && pre_rest(now, DO_REST)) break;
        start_state(now, PET_REST);
        pet_motion.loaf_groom = bundled_accents && wanted_ready(RT_LYING_GROOM) &&
                                random_below(100) < 20 + mood.groom / 2;
        pet_motion.duration = bundled_accents ? (4 + random_below(19)) * LOAF_BREATH_MS
                                            : 15000 + random_below(75000);
        pet_motion.duration += clip_length(CLIP(lying_down));
        break;
    case DO_NAP:
        if (!planned && pre_rest(now, DO_NAP)) break;
        start_nap(now, FALSE);
        break;
    case DO_LOOK:
        if (random_below(100) < 30 && idle_then(now, watch_routine(), -1)) break;
        start_gesture(now, PET_LOOK);
        break;
    case DO_YAWN:
        start_state(now, PET_YAWN);
        last_yawn = now;
        break;
    default:
        wait_to_roam(now, idle_pause());
        break;
    }
}

static void advance_pet(DWORD now, POINT pointer)
{
    DWORD gap = now - pet_motion.last_frame;
    double seconds = clamp((int)gap, 0, 60) / 1000.0;
    DWORD elapsed = now - pet_motion.started;
    RECT hover_zone = {pet_at.x, pet_at.y, pet_at.x + sprite.size.cx, pet_at.y + layout_height()};
    BOOL hovered;

    pet_motion.last_frame = now;
    InflateRect(&hover_zone, px(25), px(19));
    hovered = PtInRect(&hover_zone, pointer);
    update_mood(now, pointer, hovered);
    if (!animate || !use_atlas || (input_is_locked() && !sleepy_state() &&
        pet_motion.state != PET_STRETCH)) {
        wait_to_roam(now, 3000);
        return;
    }
    // Every action runs to its end; only being picked up (pressed) stops one.
    switch (pet_motion.state) {
    case PET_TURN:
        // Turning round on the spot (walk_kind 4) is no roaming.
        if (pressed || (!g_cfg.secretary_roam && pet_motion.walk_kind != 4))
            wait_to_roam(now, 3000);
        else if (elapsed >= pet_motion.clip_ms) {
            if (seated_turn()) {
                pet_motion.face_right = !pet_motion.face_right;
                pet_motion.left = !pet_motion.face_right;
                arrive(now);
            } else {
                start_state(now, PET_WALK);
            }
        }
        return;
    case PET_WALK:
        // An open bubble, or a pointer this walk is curious about, makes the
        // cat slow to a stop instead of halting on the spot.
        if (!pressed && (g_cfg.secretary_roam || pet_motion.walk_kind == 4))
            advance_walk(now, seconds, opened || (pet_motion.curious && hovered));
        else
            start_state(now, PET_SETTLE);
        return;
    case PET_SETTLE:
        if (elapsed >= clip_length(CLIP(settling))) arrive(now);
        return;
    case PET_REST: {
        DWORD entry = clip_length(CLIP(lying_down));
        DWORD groom_at = entry + LOAF_BREATH_MS;
        if (pet_motion.loaf_groom && elapsed >= groom_at && elapsed < groom_at + LOAF_BREATH_MS) {
            if (elapsed - groom_at < gap) routine_started(RT_LYING_GROOM);
            return;
        }
        // Something darting about nearby gets a resting cat up to watch it.
        // She gets up at the seam of a breath, where getting up begins.
        if (g_cfg.secretary_play && bundled_accents && mood.prey > 70 && mood.energy > 30 &&
            elapsed > groom_at && (elapsed - entry) % LOAF_BREATH_MS < 100 && routines_ready()) {
            start_state(now, PET_RISE);
            pet_motion.then_routine = watch_routine();
            return;
        }
        if (elapsed >= pet_motion.duration) {
            // The sleepier she is, the likelier the loaf becomes a nap.
            if (random_below(100) < 35 + 50 * sleepiness()) start_nap(now, TRUE);
            else start_state(now, PET_RISE);
        }
        return;
    }
    case PET_RISE:
        if (elapsed >= clip_length(CLIP(getting_up))) {
            unsigned watch = pet_motion.then_routine;
            pet_motion.then_routine = 0;
            // Up to watch something, or the stretch cats give on getting up.
            if (watch && idle_then(now, watch, -1)) return;
            if (random_below(100) < 35) stretch_now(now, FALSE);
            else wait_to_roam(now, idle_pause());
        }
        return;
    case PET_NAP:
        if (elapsed >= pet_motion.duration && (elapsed - pet_motion.clip_ms) % SLEEP_BREATH_MS < 100) {
            start_state(now, PET_WAKE);
            last_nap_end = now;
        } else if ((LONG)(now - (pet_motion.twitch_at + SLEEP_BREATH_MS)) >= 0) {
            // Use the clock origin, so a late display tick cannot move the
            // shift off the breathing cycle's seam.
            schedule_twitch(now - (elapsed - pet_motion.clip_ms) % SLEEP_BREATH_MS);
        }
        return;
    case PET_WAKE:
        if (elapsed >= clip_length(CLIP(waking))) after_wake(now);
        return;
    case PET_STRETCH:
        if (elapsed >= pet_motion.clip_ms) after_stretch(now);
        return;
    case PET_YAWN:
        if (elapsed >= (extra_ready[SECRETARY_IDLE_DETAIL] ? clip_length(CLIP(yawn_detail)) : clip_length(CLIP(bored)))) {
            if (random_below(100) < 25) groom_now(now);
            else wait_to_roam(now, idle_pause());
        }
        return;
    case PET_GROOM:
    case PET_LOOK:
        if (elapsed >= pet_motion.duration) wait_to_roam(now, idle_pause());
        return;
    }
    if (pressed || opened || secretary_editor_visible() || reaction || command_pose) {
        if ((LONG)(now - pet_motion.next) >= 0) pet_motion.next = now + 1500;
        return;
    }
    if (finishing_idle_gesture(now) || respond_to_pointer(now, hovered)) return;
    if ((LONG)(now - pet_motion.next) < 0) return;
    pick_behaviour(now, hovered);
}

void secretary_command(int command)
{
    // Hooks and worker threads leave a single event with its time. Nothing
    // here touches a window.
    if (g_cfg.secretary_enabled && g_cfg.secretary_react) {
        InterlockedExchange(&pending_command_tick, (LONG)GetTickCount());
        InterlockedExchange(&pending_command, command);
    }
}

// The cat notices only some stimuli. Interest drops as they repeat and comes
// back after a quiet spell; an ignored stimulus starts a short spell of
// ignoring everything.
static BOOL notices(DWORD now)
{
    if ((LONG)(now - ignore_until) < 0) return FALSE;
    if (now - last_reacted > 25000) interest = 80;
    if ((int)random_below(100) >= interest) {
        ignore_until = now + 2000 + random_below(7000);
        return FALSE;
    }
    interest = max(20, interest - 15);
    last_reacted = now;
    ignore_until = now + 3000;
    return TRUE;
}

// A command either starts its reaction now or is dropped. Nothing waits for
// the cat to become free, so no reaction ever plays late.
static void receive_command(DWORD now)
{
    int command = (int)InterlockedExchange(&pending_command, 0);
    DWORD posted = (DWORD)InterlockedCompareExchange(&pending_command_tick, 0, 0);
    if (command && GetTickCount() - posted > 150) command = 0;
    if (!g_cfg.secretary_react) command_pose = 0;
    if (!animate || !use_atlas || !g_cfg.secretary_react) return;
    if (!command) command = input_secretary_motion();
    if (!command) return;
    last_activity = now;
    if (!pet_available(now) || !notices(now)) return;
    command_pose = command;
    command_started = now;
    if ((LONG)(pet_motion.next - (now + 2400)) < 0) pet_motion.next = now + 2400;
}

static PoseCue command_frame(DWORD now)
{
    DWORD elapsed = now - command_started;
    int row, col;
    static const BYTE up[] = {0, 1, 2, 3, 4, 5, 7, 10, 13, 15};
    if (!command_pose || !g_cfg.secretary_react || pet_motion.state == PET_NAP) return no_cue;
    if (command_pose == SECRETARY_SCROLL || command_pose == SECRETARY_SCROLL_UP || command_pose == SECRETARY_SCROLL_DOWN) {
        DWORD cycle = extra_ready[SECRETARY_SCROLL_DETAIL] ? 8 * 110 : 10 * 100;
        BOOL upward = command_pose == SECRETARY_SCROLL_UP;
        if (elapsed >= cycle) return no_cue;
        if (extra_ready[SECRETARY_SCROLL_DETAIL])
            return HOLD(SCROLL_DETAIL_FIRST + (upward ? 8 : 0) + (int)(elapsed / 110), 110);
        if (upward && extra_ready[SECRETARY_ATTENTION])
            return HOLD(ATTENTION_FIRST + up[elapsed / 100], 100);
        if (!upward && extra_ready[SECRETARY_REACTIONS]) {
            static const BYTE down[] = {4, 4, 5, 5, 6, 6, 6, 5, 7, 7};
            return HOLD(COMMAND_FIRST + down[elapsed / 100], 140);
        }
    }
    if (extra_ready[SECRETARY_ATTENTION] && (command_pose == SECRETARY_MOVE || command_pose == SECRETARY_HINT)) {
        if (elapsed >= 16 * 108) return no_cue;
        return HOLD(ATTENTION_FIRST + (int)(elapsed / 108), 108);
    }
    if (elapsed >= 600) return no_cue;
    if (!extra_ready[SECRETARY_REACTIONS]) return HOLD(12 + (int)(elapsed / 150), 150);
    switch (command_pose) {
    case SECRETARY_MOVE:
    case SECRETARY_HINT: row = 0; break;
    case SECRETARY_SCROLL:
    case SECRETARY_SCROLL_UP:
    case SECRETARY_SCROLL_DOWN: row = 1; break;
    case SECRETARY_CLICK: row = 2; break;
    default: row = 3; break;
    }
    col = (int)(elapsed / 150);
    return HOLD(COMMAND_FIRST + row * POSES_PER_ROW + col, 150);
}

static PoseCue reaction_frame(DWORD now)
{
    DWORD elapsed = now - reaction_started;
    BOOL interactions = extra_ready[SECRETARY_INTERACTION_DETAIL];
    switch (reaction) {
    case REACT_CLICK:
        return interactions ? step_at(CLIP(click_detail), elapsed, FALSE)
                            : step_at(CLIP(clicked), elapsed, FALSE);
    case REACT_MENU: return step_at(CLIP(menu_reaction), elapsed, FALSE);
    case REACT_LAND:
        return interactions ? step_at(CLIP(landing_detail), elapsed, FALSE)
                            : step_at(CLIP(landed), elapsed, FALSE);
    }
    return no_cue;
}

// Play a packed clip within an existing state, between the state's own cels.
static PoseCue state_routine(unsigned routine, int pose, DWORD elapsed, DWORD duration)
{
    SecretaryMotion motion = secretary_motion_routine(routine);
    DWORD frame = elapsed * (motion.count + 1) / duration;
    if (!frame || frame > motion.count) return HOLD(pose, 0);
    return (PoseCue){pose, 0, -1, frame - 1, routine};
}

static PoseCue animated_pose(DWORD now)
{
    DWORD elapsed = now - pet_motion.started;
    PoseCue cue = no_cue;
    BOOL detailed_idle = extra_ready[SECRETARY_IDLE_DETAIL];

    if (!animate) {
        reaction = REACT_NONE;
        command_pose = 0;
        return HOLD(0, 0);
    }
    if (dragging || (pressed && now - press_started >= 160)) {
        if (!grab_playing) grab_started = now;
        grab_playing = TRUE;
        elapsed = now - grab_started;
        return extra_ready[SECRETARY_INTERACTION_DETAIL] ? step_at(CLIP(grab_detail), elapsed, TRUE)
                                                        : step_at(CLIP(grabbed), elapsed, TRUE);
    }
    grab_playing = FALSE;
    cue = reaction_frame(now);
    if (cue.pose >= 0) return cue;
    reaction = REACT_NONE;
    cue = command_frame(now);
    if (cue.pose >= 0) return cue;
    // A key still held keeps the same gesture going without a pause.
    if (command_pose && g_cfg.secretary_react && pet_motion.state == PET_WAIT &&
        command_pose == input_secretary_motion()) {
        command_started = now;
        cue = command_frame(now);
        if (cue.pose >= 0) return cue;
    }
    command_pose = 0;
    switch (pet_motion.state) {
    case PET_TURN: {
        if (seated_turn()) return state_routine(RT_SIT_TURN, IDLE_DETAIL_FIRST, elapsed, pet_motion.clip_ms);
        PoseClip clip = turn_clip();
        cue = motion_at(clip.steps, clip.count, elapsed, FALSE);
        break;
    }
    case PET_WALK: {
        static const BYTE walk_cycle[] = {16, 17, 18, 19, 20, 21, 22, 23};
        static const BYTE run_cycle[] = {24, 25, 26, 27};
        const BYTE *cycle;
        int count, step = (int)pet_motion.gait;
        if (pet_motion.fast) {
            cycle = run_cycle;
            count = sizeof run_cycle;
        } else if (extra_ready[SECRETARY_WALK_DETAIL]) {
            double phase = fmod(pet_motion.gait + walk_detail_cycle[0], POSES_PER_SHEET);
            unsigned i;
            count = sizeof walk_detail_cycle;
            for (i = 0; i < (unsigned)count; ++i) {
                int from = walk_detail_cycle[i], to = walk_detail_cycle[(i + 1) % count];
                int span = (to - from + POSES_PER_SHEET) % POSES_PER_SHEET;
                double offset = phase - from;
                if (offset < 0) offset += POSES_PER_SHEET;
                if (offset < span)
                    return motion_between(WALK_DETAIL_FIRST + from, WALK_DETAIL_FIRST + to,
                                          (DWORD)(offset * PIXEL_UNIT / span), 150);
            }
            return HOLD(WALK_DETAIL_FIRST + walk_detail_cycle[0], 150);
        } else {
            cycle = walk_cycle;
            count = sizeof walk_cycle;
        }
        return motion_between(cycle[step % count], cycle[(step + 1) % count],
                              (DWORD)((pet_motion.gait - step) * PIXEL_UNIT), 150);
    }
    case PET_SETTLE:
        cue = motion_at(CLIP(settling), elapsed, FALSE);
        break;
    case PET_REST: {
        DWORD groom_at = clip_length(CLIP(lying_down)) + LOAF_BREATH_MS;
        if (pet_motion.loaf_groom && elapsed >= groom_at && elapsed < groom_at + LOAF_BREATH_MS)
            return state_routine(RT_LYING_GROOM, REST_FIRST + 2, elapsed - groom_at, LOAF_BREATH_MS);
        cue = motion_at(CLIP(lying_down), elapsed, FALSE);
        if (cue.pose < 0 && bundled_accents)
            cue = motion_at(CLIP(loaf_breath), elapsed - clip_length(CLIP(lying_down)), TRUE);
        if (cue.pose < 0) cue = HOLD(REST_FIRST + 2, 1000);
        break;
    }
    case PET_RISE:
        // The last drawing holds only while hints freeze the state.
        cue = motion_at(CLIP(getting_up), elapsed, FALSE);
        if (cue.pose < 0) cue = HOLD(REST_FIRST, 1000);
        break;
    case PET_NAP: {
        PoseClip clip = nap_entry();
        DWORD shift = now - pet_motion.twitch_at;
        cue = motion_at(clip.steps, clip.count, elapsed, FALSE);
        if (cue.pose >= 0) break;
        if (shift < SLEEP_BREATH_MS && pet_motion.paw_shift)
            return state_routine(RT_SLEEP_PAW, REST_FIRST + 4, shift, SLEEP_BREATH_MS);
        if (shift < SLEEP_BREATH_MS)
            cue = motion_at(CLIP(sleep_shift), shift, FALSE);
        else
            cue = motion_at(CLIP(sleep_breath), elapsed - pet_motion.clip_ms, TRUE);
        break;
    }
    case PET_WAKE:
        cue = motion_at(CLIP(waking), elapsed, FALSE);
        if (cue.pose < 0) cue = HOLD(REST_FIRST, 1000);
        break;
    case PET_LOOK:
    case PET_GROOM: {
        PoseClip clip = gesture_clip(pet_motion.state);
        DWORD time = min(elapsed, pet_motion.duration - 1) * pet_motion.clip_ms / pet_motion.duration;
        cue = motion_at(clip.steps, clip.count, time, FALSE);
        break;
    }
    case PET_STRETCH: {
        PoseClip clip = stretch_clip();
        cue = motion_at(clip.steps, clip.count, elapsed, FALSE);
        if (cue.pose < 0) cue = HOLD(clip.steps[clip.count - 1].pose, 100);
        break;
    }
    case PET_YAWN:
        cue = detailed_idle ? motion_at(CLIP(yawn_detail), elapsed, FALSE)
                            : step_at(CLIP(bored), elapsed, FALSE);
        break;
    }
    if (cue.pose >= 0) return cue;
    if (detailed_idle && tailmon_art[1 + SECRETARY_IDLE_DETAIL]) return natural_idle(now);
    return detailed_idle ? step_at(CLIP(idle_custom), now - born, TRUE)
                         : step_at(CLIP(idle), now - born, TRUE);
}

static PoseCue hint_pose(DWORD now)
{
    if (hint_waiting) {
        PoseCue cue = reaction_frame(now);
        if (cue.pose < 0) cue = command_frame(now);
        if (cue.pose >= 0) return cue;
        reaction = REACT_NONE;
        command_pose = 0;
        hint_waiting = FALSE;
        attention_started = now;
    }
    return HOLD(ATTENTION_FIRST + (int)((now - attention_started) / 108 % 16), 108);
}

static int pose_key_for(int pose)
{
    BOOL locomotion = (pose >= WALK_FIRST && pose < REST_FIRST) ||
                      (pose >= WALK_DETAIL_FIRST && pose < ATTENTION_FIRST);
    BOOL flip = locomotion ? pet_motion.left : tailmon_art[pose / POSES_PER_SHEET] && pet_motion.face_right;
    return pose + (animate && flip ? POSE_COUNT : 0);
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

static void keep_above_foreign_topmost(void)
{
    static HWND last_cover;
    static DWORD below_checked;
    RECT mine;
    HWND w, cover = NULL, after;
    DWORD pid, tick = GetTickCount();
    LONG ex;

    if (!pet || !GetWindowRect(pet, &mine)) return;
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
    after = GetWindow(cover, GW_HWNDPREV);
    if (!after) after = HWND_TOPMOST;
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
            unsigned steps = refreshes_in(pace);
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

static void frame(void)
{
    DWORD now = animation_now();
    POINT pointer = {INT_MIN / 2, INT_MIN / 2}, at;
    BYTE opacity = 255;
    BOOL hints = hint_is_open();
    BOOL pinned;
    PoseCue cue = HOLD(0, 0);
    int pose_key = 0;
    BOOL can_route = input_mouse_hook_active(), changed = painted_pose != 0;
    const Canvas *out = &sprite;

    if (GetCursorPos(&pointer) && pressed) {
        if (routed_press && can_route) {
            // A quick hint click can already have returned the real pointer.
            // If the hook saw the release, wait for its queued coordinates.
            if (InterlockedCompareExchange(&routed_left_down, 0, 0))
                move_from_press(pointer);
        } else if (!routed_press && (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
            move_from_press(pointer);
        else
            release_pet(pointer);
    }
    if (can_route != route_mouse) {
        LONG style = GetWindowLongW(pet, GWL_EXSTYLE);
        route_mouse = can_route;
        if (route_mouse) {
            if (painted_pose >= 0) publish_hit_map();
            SetWindowLongW(pet, GWL_EXSTYLE, style | WS_EX_TRANSPARENT);
        } else {
            SetWindowLongW(pet, GWL_EXSTYLE, style & ~WS_EX_TRANSPARENT);
            clear_hit_map();
        }
    }
    if (pending_slot >= 0 && (!animate || now - bubble_tick >= BUBBLE_MS)) {
        int slot = pending_slot;
        pending_slot = -1;
        ShowWindow(bubble, SW_HIDE);
        start_shortcut(slot, now);
    }
    finish_launch(now);
    render_bubble(now);
    // Every frame (8-16 ms): Chrome re-raises its topmost window with a bare
    // z-order change that fires no event, 16-90 ms of hidden cat at the old
    // 100 ms check. The walk covers only the few windows above her.
    if (!hints) keep_above_foreign_topmost();
    if (hints) last_hint = now;
    pinned = !dragging && now - last_hint < 400 && (hints || now - pulse > now - last_hint);
    if (pinned) {
        DWORD paused = now - pet_motion.last_frame;
        pet_motion.last_frame = now;
        if (sleepy_state()) InterlockedExchange(&pending_command, 0);
        else InterlockedCompareExchange(&pending_command, 0, SECRETARY_HINT);
        if (!hint_animate || !animate) {
            // Frozen under the hints: resume from the same drawing afterwards.
            if (paused < 1000) {
                pet_motion.started += paused;
                if (pet_motion.state == PET_NAP) pet_motion.twitch_at += paused;
                reaction_started += paused;
                command_started += paused;
            }
            tween_settle();
            return;
        }
    } else if (!saying_goodbye) {
        receive_command(now);
        advance_pet(now, pointer);
    }
    at = pinned ? pet_at : (pressed && !dragging ? press_at : anchor);
    if (use_atlas) {
        if (!pose_pixels) return;
        cue = pinned && !hint_sleeping ? hint_pose(now) : animated_pose(now);
        pose_key = pose_key_for(cue.pose);
    } else if (animate && !pressed && !opened) {
        if (!moved) at.x += (int)(px(6) * sin((now - born) / 1450.0));
        at.y -= (int)(px(4) * (1.0 + sin((now - born) / 540.0)));
        if (now - born < 320) opacity = (BYTE)(80 + (now - born) * 175 / 320);
        if (now - pulse < 290) at.y -= (int)(px(10) * sin((now - pulse) * 3.14159 / 290.0));
    }
    if (dragging && !use_atlas) opacity = 218;
    if (use_atlas && (painted_pose != pose_key || blend_ms || cue.next >= 0 || cue.routine || sample_to >= 0))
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
        changed = TRUE; // show the drawing itself again, not the last eased image
    }
    if (!changed && painted_opacity == opacity && pet_at.x == at.x && pet_at.y == at.y) return;
    painted_opacity = opacity;
    pet_at = at;
    if (present(pet, out, pet_at, opacity) && route_mouse)
        publish_hit_map();
}

void secretary_hint_reaction(void)
{
    DWORD now = animation_now();
    int leading[POSES_PER_SHEET * 2], count = 0;
    if (!pet || hint_is_open()) return;
    hint_sleeping = sleepy_state() || pet_motion.state == PET_RISE;
    if (hint_sleeping) InterlockedExchange(&pending_command, 0);
    else {
        InterlockedCompareExchange(&pending_command, 0, SECRETARY_HINT);
        if ((pet_motion.state == PET_TURN && !seated_turn()) || pet_motion.state == PET_WALK) {
            pet_motion.state = PET_SETTLE;
            pet_motion.started = now;
        }
    }
    last_hint = now - 400;
    ensure_measured();
    // Grooming, stretching and yawning pause under the hints rather than
    // jumping to the attention loop; they finish once the hints close.
    hint_animate = use_atlas && animate && pet_motion.state != PET_GROOM &&
                   pet_motion.state != PET_STRETCH && pet_motion.state != PET_YAWN &&
                   pet_motion.state != PET_LOOK &&
                   !(pet_motion.state == PET_TURN && seated_turn()) &&
                   !(pet_motion.state == PET_REST && pet_motion.loaf_groom) &&
                   !(pet_motion.state == PET_NAP && pet_motion.paw_shift) &&
                   (hint_sleeping ? extra_ready[SECRETARY_REST] :
                   g_cfg.secretary_react && extra_ready[SECRETARY_ATTENTION]);
    hint_hit = click_pixel;
    if (hint_animate && !hint_sleeping) {
        DWORD t;
        for (t = 0; t <= 16 * 108 && count < (int)(sizeof(leading) / sizeof(leading[0])); t += FRAME_MS) {
            PoseCue cue = reaction_frame(now + t);
            int key;
            if (cue.pose < 0) cue = command_frame(now + t);
            if (cue.pose < 0) break;
            key = pose_key_for(cue.pose);
            if (!count || leading[count - 1] != key) leading[count++] = key;
        }
    }
    hint_waiting = count > 0;
    if (hint_animate)
        hint_animate = stable_clip_hit(pose_key_for(hint_sleeping ? REST_FIRST : ATTENTION_FIRST),
                                      hint_sleeping ? 8 : 16, leading, count, &hint_hit);
    attention_started = now;
}

BOOL secretary_farewell(void)
{
    DWORD now = animation_now();
    if (!pet || !animate || !use_atlas || !g_cfg.secretary_react || input_is_locked() || sleepy_state())
        return FALSE;
    if (saying_goodbye) return TRUE;
    if (!SetTimer(g_main_wnd, SECRETARY_FAREWELL_TIMER, 590, NULL)) return FALSE;
    saying_goodbye = TRUE;
    hint_close();
    secretary_dismiss();
    pressed = dragging = FALSE;
    if (GetCapture() == pet) ReleaseCapture();
    pending_slot = -1;
    launch.exe = NULL;
    uia_cancel_browser_tab();
    reaction = REACT_NONE;
    command_pose = SECRETARY_ACTION;
    command_started = now;
    last_hint = now - 400;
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
                focus_item = (focus_item + count + offset) % count;
                armed_key = 0;
                draw_bubble();
                render_bubble(animation_now());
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
        case WM_LBUTTONUP: {
            int row = GET_Y_LPARAM(lp) - px(42);
            int x = GET_X_LPARAM(lp), left = px(bubble_left ? 16 : 30);
            POINT logical = {MulDiv(x, 96, dpi), MulDiv(GET_Y_LPARAM(lp), 96, dpi)};
            int index = row / px(37);
            int action;
            if (!opened) return 0;
            for (action = 0; action < action_count; ++action) {
                RECT box = action_rect(action);
                if (PtInRect(&box, logical)) {
                    run_bubble_action(actions[action]);
                    return 0;
                }
            }
            if (row >= 0 && index < row_count && x >= left && x < left + px(206))
                select_slot(rows[index]);
            return 0;
        }
        }
    } else if (wnd == pet) {
        switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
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
    watch_topmost(FALSE);
    if (pet) DestroyWindow(pet);
    if (bubble) DestroyWindow(bubble);
    pet = bubble = NULL;
    free_canvas(&speech);
    tween_free();
    free_canvas(&sprite);
    secretary_motion_close();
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

void secretary_config_changed(void)
{
    const WCHAR *art = g_cfg.secretary_sprite_sheet[0] ? g_cfg.secretary_sprite_sheet : g_cfg.secretary_image;
    BOOL tailmon = !*art;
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
        memcmp(extra_settings, g_cfg.secretary_extra, sizeof(extra_settings)) == 0) return;
    secretary_shutdown();
    use_atlas = atlas;
    if (GdiplusStartup(&gdiplus, &input, NULL) != Ok) goto fail;
    if (tailmon) {
        if (!load_tailmon_sheet(L"TAILMON_POSES", &image, &image_stream)) goto fail;
    } else if (GdipLoadImageFromFile(path, &image) != Ok) {
        goto fail;
    }
    ZeroMemory(tailmon_art, sizeof(tailmon_art));
    tailmon_art[0] = tailmon || (atlas && is_tailmon_sheet(path, L"TAILMON_POSES", image));
    lstrcpynW(image_path, path, APP_PATH_MAX);
    CopyMemory(extra_settings, g_cfg.secretary_extra, sizeof(extra_settings));
    for (extra = 0; atlas && extra < SECRETARY_EXTRA_SHEETS; ++extra) {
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
    ZeroMemory(&idle_motion, sizeof(idle_motion));
    last_activity = born;
    reaction = REACT_NONE;
    command_pose = 0;
    last_yawn = born - 90000;
    init_mood(born);
    pet_motion.seed = (born ^ GetCurrentProcessId() ^ GetCurrentThreadId()) | 1;
    pet_motion.face_right = FALSE;
    pet_motion.last_frame = born;
    wait_to_roam(born, 2500);
    pulse = born - 300;
    last_hint = born - 400;
    frame();
    ShowWindow(pet, SW_SHOWNOACTIVATE);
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
