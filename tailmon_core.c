/*
 * tailmon_core.c - portable brain and VTM3 motion player for Tailmon.
 *
 * Built from the Windows secretary.c (brain) and secretary_motion.c (the VTM3
 * decoder/player). Plain C99, no Windows, no GDI+, no common.h: all state lives
 * in one struct TmCore. See tailmon_core.h for the contract. The Windows file
 * keeps the windows, GDI+, PNG decoding and the per-refresh pixel compositor;
 * this file decides what she does and which motion.bin frame shows.
 *
 * Layout of this file:
 *   1. Windows-spelled types and the core struct (opaque in the header).
 *   2. helpers with the Windows semantics (clamp, px, work area, callbacks).
 *   3. the VTM3 motion pack decoder/player (from secretary_motion.c).
 *   4. the pose/clip tables and the brain (from secretary.c), functions moved
 *      verbatim with a leading TmCore * and state read through it.
 *   5. the public API: init, tick, events, state JSON, leave/arrive.
 */
#include "tailmon_core.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string.h>

/* Windows spelling used by the moved source, kept so the brain reads the same. */
typedef int BOOL;
typedef uint32_t DWORD;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef int32_t LONG;
typedef unsigned UINT;

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#endif
#define ZeroMemory(dst, n) memset((dst), 0, (n))
#define CopyMemory(dst, src, n) memcpy((dst), (src), (n))

#define PIXEL_UNIT 256
#define FRAMES_PER_BLOCK 12
#define MAX_FRAME_SIDE 1024   // 640 until 2026-12-04: the phone's 아주 크게 (170 dp x 150 % = 670 px at 2.625x) was refused
                              // and did nothing; TailmonBrain.MAX_SIDE mirrors it
#define PALETTE_BYTES (256 * 4)
#define ROUTINE_MARKER 0xffffu
#define BRIDGE_ROUTINE_MARKER 0xfffeu

/* Pose layout, matching the Windows secretary.c. */
#define POSES_PER_ROW 4
#define POSES_PER_SHEET 16
#define POSE_COUNT (TM_POSE_COUNT_RAW)
#define WALK_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_MOVEMENT))
#define REST_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_REST))
#define COMMAND_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_REACTIONS))
#define WALK_DETAIL_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_WALK_DETAIL))
#define ATTENTION_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_ATTENTION))
#define SCROLL_DETAIL_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_SCROLL_DETAIL))
#define IDLE_DETAIL_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_IDLE_DETAIL))
#define INTERACTION_FIRST (POSES_PER_SHEET * (1 + TM_SHEET_INTERACTION_DETAIL))
#define ACCENT_FIRST SCROLL_DETAIL_FIRST

/* Sheet slots as indexed by extra_ready[] / tailmon_art[]. */
#define SECRETARY_MOVEMENT TM_SHEET_MOVEMENT
#define SECRETARY_REST TM_SHEET_REST
#define SECRETARY_REACTIONS TM_SHEET_REACTIONS
#define SECRETARY_WALK_DETAIL TM_SHEET_WALK_DETAIL
#define SECRETARY_ATTENTION TM_SHEET_ATTENTION
#define SECRETARY_SCROLL_DETAIL TM_SHEET_SCROLL_DETAIL
#define SECRETARY_IDLE_DETAIL TM_SHEET_IDLE_DETAIL
#define SECRETARY_INTERACTION_DETAIL TM_SHEET_INTERACTION_DETAIL
#define SECRETARY_EXTRA_SHEETS TM_EXTRA_SHEETS

/* Commands the brain reacts to, same numbers as the Windows source. */
#define SECRETARY_MOVE TM_COMMAND_MOVE
#define SECRETARY_SCROLL TM_COMMAND_SCROLL
#define SECRETARY_HINT TM_COMMAND_HINT
#define SECRETARY_CLICK TM_COMMAND_CLICK
#define SECRETARY_ACTION TM_COMMAND_ACTION
#define SECRETARY_MODE TM_COMMAND_MODE
#define SECRETARY_SCROLL_UP TM_COMMAND_SCROLL_UP
#define SECRETARY_SCROLL_DOWN TM_COMMAND_SCROLL_DOWN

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
enum { DO_WALK, DO_GROOM, DO_REST, DO_NAP, DO_LOOK, DO_STRETCH, DO_YAWN, DO_STILL,
       DO_EXPLORE, DO_SCAMPER, DO_APPROACH, DO_FACE, DO_CROSS, DO_CHEER, DO_COUNT };

typedef struct {
    unsigned first, count;
    BOOL reverse, flip;
} TmMotionV;

typedef struct { int low, high; DWORD fraction; } Sample;

typedef struct { BYTE source, target; BYTE source_trim, entry; } IdleBridge;


/* ---- Windows-spelled types the moved source uses ---- */
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute,
                 wSecond, wMilliseconds; } SYSTEMTIME;

typedef struct { LONG cx, cy; } SIZE;
typedef struct { SIZE size; } SpriteV;

/* The configuration bits the brain reads. */
typedef struct {
    int secretary_enabled, secretary_animate, secretary_roam, secretary_react,
        secretary_play, secretary_smooth, secretary_shift_tap;
} TmConfig;

typedef struct {
    int visible;
} TmConfigUnused;

/* Motion pack (VTM3) — same layout secretary_motion.c decodes. */
typedef struct { char magic[4]; WORD width, height, edges, frames; } MotionHeader;
typedef struct { WORD from, to, first, count; } MotionEntry;

typedef struct {
    int (*decompress)(void *user, const void *src, size_t src_len,
                      void *dst, size_t dst_len, size_t *written);
    void *user;
    const MotionHeader *header;
    const MotionEntry *entries;
    const DWORD *offsets;
    const BYTE *packets;
    BYTE *decoded;
    unsigned block;
    unsigned decoded_frames;
    int width, height;
    Sample x[MAX_FRAME_SIDE], y[MAX_FRAME_SIDE];
    int loaded;
} TmPack;

/* One walk. Mirrors the Windows pet_motion. */
typedef struct {
    double speed, cruise, distance, traveled, stop, gait;
    POINT origin, goal;
    int curve;
    DWORD started, next, last_frame, duration, seed, clip_ms;
    int state;
    BOOL left, fast, face_right;
    BOOL curious;
    BOOL then_look;
    int walk_kind;
    unsigned then_routine, then_after;
    BOOL from_rest;
    DWORD twitch_at;
    BOOL paw_shift, loaf_groom;
    BOOL long_clip;
} TmPetMotion;

typedef struct {
    double energy, play, groom, curiosity, social, prey, activity;
    double speed;
    POINT pointer, rest_point;
    BOOL known;
    DWORD updated, still_since, startled_at, stimulus_at, clock_at, last_startle;
} TmMood;

typedef struct {
    DWORD started, seen;
    unsigned clip, tempo, breaths, last_accent;
    unsigned routine, last_routine, bridge;
    unsigned prev_routine;
    unsigned chain;
    unsigned follow;
    unsigned after;
} TmIdleMotion;

typedef struct {
    unsigned routine, follow, after;
    DWORD at, until;
    BOOL urgent;
} TmPlan;

struct TmSpecies;
struct TmCore {
    struct TmSpecies *species;   /* species mode (docs/SPECIES.md 8): pictures from a form's clips */
    int species_egg;             /* that form is an egg: it never roams (tm_core_set_art keeps it so) */
    unsigned ambient;            /* TM_AMB_* (tm_core_set_ambient): what the host sees around her */
    BOOL cheer;                  /* tm_core_cheer: one happy hop once she is free */
    DWORD cheer_until;           /* a hop not shown by then is dropped */
    DWORD last_cheer;
    int weather;                 /* TM_WEATHER_*: the weather module's mood (tm_core_set_weather); 0 = no effect */
    TmPlatform platform;
    TmConfig g_cfg;
    TmPack pack;

    int sprite_w, sprite_h, dpi;
    DWORD refresh_us;

    BOOL animate, atlas, bundled_accents;
    BOOL extra_ready[SECRETARY_EXTRA_SHEETS];
    BOOL tailmon_art[1 + SECRETARY_EXTRA_SHEETS];

    SpriteV sprite;
    RECT work;
    RECT screen;
    POINT anchor, home, pet_at;

    /* brain state */
    TmPetMotion pet_motion;
    TmMood mood;
    TmIdleMotion idle_motion;
    TmPlan plan;
    POINT walk_at;
    double walk_x, walk_y;

    /* species mode: the brain in step with the drawings (docs/ANIMATION.md 5.6) */
    BOOL sp_sit;                 /* this wait is spent sitting (wait_to_roam) */
    DWORD sp_state_ms;           /* the drawn length of the brain state now (start_state), 0 = its old Tailmon timing */
    DWORD walk_gate_since;       /* when the walk began waiting for its drawing (sp_walk_drawn), 0 = not waiting */
    /* let go where she does not fit (over the taskbar, at an edge): she hops back inside over TM_DROP_MS instead of
       snapping there (tm_core_release, tm_drop_step) */
    BOOL dropping;
    POINT drop_from, drop_to;
    DWORD drop_at;

    int reaction;
    DWORD reaction_started;
    int command_pose;
    DWORD command_started;
    DWORD last_yawn;
    DWORD last_activity;
    int neighbors;       // bit 0: a screen to the left of this one, bit 1: to the right (host sets it)
    int cross_want;      // the edge she is walking to (-1 left, 1 right)
    int cross_dir;       // she reached that edge: the host moves her over (tm_core_take_cross)
    BOOL away;           // the user is away (idle, locked, display off): she settles and sleeps
    BOOL greet;          // the user came back: wake, then greet once
    DWORD greet_until;   // a greeting not yet shown by then is dropped
    int interest, last_behaviour;
    DWORD ignore_until, last_reacted, last_nap_end;
    int planned_behaviour;
    DWORD born;
    DWORD pulse;

    int pending_command;
    DWORD pending_tick;

    BOOL pressed, dragging, routed_press, moved;
    DWORD press_started, press_x, press_y;
    BOOL grab_playing;
    DWORD grab_started;
    POINT press, press_at;
    /* touch hosts (tm_core_set_touch): a finger-sized drag threshold and a lift that
       makes her hang from the finger by the scruff while held, instead of hiding under it */
    int32_t touch_slop;
    POINT finger;

    /* hints */
    BOOL hint_waiting, hint_animate, hint_sleeping;
    DWORD attention_started;
    POINT hint_hit;
    DWORD last_hint;
    DWORD pause_shift;

    BOOL saying_goodbye;

    /* her bag of files (tm_core_parcel, docs/SERVER.md "Parcels"): 1 she puts it on and then wears it, 2 she takes it off,
       3 she wears it (it goes with her through a leave and an arrival). A form with a drawn bag stands still meanwhile. */
    int parcel;
    DWORD parcel_started;
    int parcel_done;   /* the phase's clip has played */

    /* device handoff */
    int teleport;    /* -1 teleporting out, +1 teleporting in, 0 at rest */
    DWORD teleport_started;
    int teleport_from; /* the out-timeline position (ms) when this direction started (a reversal continues it) */
    int gone;
    int morph;       /* a form switch (tm_core_morph_out): the out-timeline ends held invisible, not gone */
    int evolve;      /* evolution on screen (tm_core_evolve_out): 1 gathering, 2 held white for the swap, 3 revealing */
    DWORD evolve_started;
    int evolve_old_h;  /* the old form's canvas height: the new one grows from it */
    TmFrame last_picture; /* a departure dissolves the exact drawing on screen */

    /* saved-state / handoff helper */
    int initialized;
};

/* ---- helpers with the Windows semantics ---- */
static int clamp(int value, int low, int high)
{
    if (high < low || value < low) return low;
    return value > high ? high : value;
}

static int tm_px(TmCore *c, int n)
{
    long long v = (long long)n * c->dpi;
    if (v >= 0) return (int)((v + 48) / 96);
    return (int)(-((-v + 48) / 96));
}

static int tm_layout_height(TmCore *c)
{
    return c->atlas ? c->sprite.size.cx : c->sprite.size.cy;
}

static BOOL tm_pt_in_rect(const RECT *r, POINT p)
{
    return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom;
}

static void tm_inflate_rect(RECT *r, int dx, int dy)
{
    r->left -= dx; r->right += dx; r->top -= dy; r->bottom += dy;
}

static DWORD tm_now(TmCore *c)
{
    return c->platform.now_ms ? c->platform.now_ms(c->platform.user) : 0;
}
static DWORD tm_tick(TmCore *c)
{
    if (c->platform.tick_ms) return c->platform.tick_ms(c->platform.user);
    return tm_now(c);
}
static int tm_local_minutes(TmCore *c)
{
    return c->platform.local_minutes ? c->platform.local_minutes(c->platform.user) : 720;
}
static void tm_get_work(TmCore *c, RECT *r)
{
    TmRect w;
    if (c->platform.work_area) {
        c->platform.work_area(c->platform.user, &w);
        r->left = w.left; r->top = w.top; r->right = w.right; r->bottom = w.bottom;
    } else {
        r->left = 0; r->top = 0; r->right = 1920; r->bottom = 1080;
    }
}
static int tm_cb_pointer(TmCore *c, POINT *out)
{
    int32_t x, y;
    if (c->platform.pointer && c->platform.pointer(c->platform.user, &x, &y)) {
        out->x = x; out->y = y;
        return 1;
    }
    return 0;
}
static int tm_cb_held(TmCore *c)
{
    return c->platform.held_motion ? c->platform.held_motion(c->platform.user) : 0;
}
static int tm_cb_locked(TmCore *c)
{
    return c->platform.input_locked ? c->platform.input_locked(c->platform.user) : 0;
}
static int tm_cb_bubble(TmCore *c)
{
    return c->platform.bubble_open ? c->platform.bubble_open(c->platform.user) : 0;
}
static int tm_cb_hint(TmCore *c)
{
    return c->platform.hint_open ? c->platform.hint_open(c->platform.user) : 0;
}
static int tm_cb_editor(TmCore *c)
{
    return c->platform.editor_visible ? c->platform.editor_visible(c->platform.user) : 0;
}

/* forward declarations for brain helpers defined in the glue after the brain */
static void tm_clamp_anchor(TmCore *c);
static BOOL sleepy_state(TmCore *c);
static BOOL pet_available(TmCore *c, DWORD now);
static void react(TmCore *c, int action);
static void tm_touch_lift(TmCore *c, DWORD now);
static void tm_drop_step(TmCore *c, DWORD now);
static DWORD tm_animation_now(TmCore *c);
/* species mode (defined with the species section): drawn gestures for the brain's routines, the drawn length of a
   state, and whether the walk is drawn yet (docs/ANIMATION.md 5.6) */
static BOOL sp_request(TmCore *c, DWORD now, unsigned routine, DWORD delay, int follow);
static BOOL sp_routine_ready(TmCore *c, unsigned routine);
static BOOL sp_busy(TmCore *c, DWORD now);
static void sp_cancel(TmCore *c);
static DWORD sp_state_ms(TmCore *c, int state);
static BOOL sp_walk_drawn(TmCore *c, DWORD now);
static BOOL sp_starting_walk(const TmCore *c);
static BOOL sp_undoes_pose(TmCore *c, DWORD now, int state);
static BOOL sp_sit_wait(TmCore *c, DWORD delay);


/* ==========================================================================
 * VTM3 motion pack: decoder/player (moved from secretary_motion.c).
 * ========================================================================== */

static void tm_samples(Sample *lookup, int output, int source)
{
    int i;
    for (i = 0; i < output; ++i) {
        int at = ((2 * i + 1) * source * 128 / output) - 128;
        at = max(0, min(at, (source - 1) * 256));
        lookup[i].low = at / 256;
        lookup[i].high = min(lookup[i].low + 1, source - 1);
        lookup[i].fraction = at % 256;
    }
}

static void tm_pack_close(TmPack *p)
{
    free(p->decoded);
    ZeroMemory(p, sizeof(*p));
}

/* Validates and keeps a memory pack; the buffer must outlive the core. */
static int tm_pack_open(TmPack *p, const void *pack, size_t size, int width, int height,
                        int (*decompress)(void *, const void *, size_t, void *, size_t, size_t *),
                        void *user)
{
    const MotionHeader *header = (const MotionHeader *)pack;
    size_t data_at;
    unsigned i, blocks;

    tm_pack_close(p);
    if (!header || size < sizeof(*header) || memcmp(header->magic, "VTM3", 4) ||
        !header->width || header->width > MAX_FRAME_SIDE || !header->height ||
        header->height > MAX_FRAME_SIDE || !header->edges || !header->frames ||
        width <= 0 || width > MAX_FRAME_SIDE || height <= 0 || height > MAX_FRAME_SIDE ||
        !decompress)
        return 0;
    blocks = (header->frames + FRAMES_PER_BLOCK - 1) / FRAMES_PER_BLOCK;
    data_at = sizeof(*header) + header->edges * sizeof(MotionEntry) + (blocks + 1) * sizeof(DWORD);
    if (data_at >= size) return 0;
    p->entries = (const MotionEntry *)(header + 1);
    p->offsets = (const DWORD *)(p->entries + header->edges);
    if (p->offsets[0]) return 0;
    for (i = 0; i < blocks; ++i)
        if (p->offsets[i] >= p->offsets[i + 1]) return 0;
    if (p->offsets[blocks] != size - data_at) return 0;
    p->packets = (const BYTE *)(p->offsets + blocks + 1);
    p->decoded = (BYTE *)malloc(PALETTE_BYTES + (size_t)header->width * header->height * FRAMES_PER_BLOCK);
    if (!p->decoded) return 0;
    p->header = header;
    p->block = UINT32_MAX;
    p->width = width;
    p->height = height;
    p->decompress = decompress;
    p->user = user;
    p->loaded = 1;
    tm_samples(p->x, width, header->width);
    tm_samples(p->y, height, header->height);
    return 1;
}

static TmMotionV tm_find(TmPack *p, int from, int to, int pose_count)
{
    TmMotionV motion = {0};
    int low, high, a, b;
    BOOL flip_from, flip_to;
    if (!p->loaded || from < 0 || to < 0 || from == to) return motion;
    flip_from = from >= pose_count;
    flip_to = to >= pose_count;
    from %= pose_count;
    to %= pose_count;
    a = min(from, to);
    b = max(from, to) + (flip_from != flip_to ? pose_count : 0);
    low = 0;
    high = p->header->edges;
    while (low < high) {
        int mid = low + (high - low) / 2;
        const MotionEntry *edge = &p->entries[mid];
        if (edge->from == a && edge->to == b) {
            if (edge->first + edge->count <= p->header->frames) {
                motion.first = edge->first;
                motion.count = edge->count;
                motion.reverse = from > to;
                motion.flip = motion.reverse ? flip_to : flip_from;
            }
            break;
        }
        if (a < edge->from || (a == edge->from && b < edge->to)) high = mid;
        else low = mid + 1;
    }
    return motion;
}

static unsigned tm_routine_frame_ms(TmPack *p)
{
    const MotionEntry *last;
    if (!p->loaded) return 0;
    last = &p->entries[p->header->edges - 1];
    if (last->from == BRIDGE_ROUTINE_MARKER) return 33;
    return last->from == ROUTINE_MARKER ? 50 : 0;
}

static unsigned tm_routine_count(TmPack *p)
{
    const MotionEntry *last;
    if (!tm_routine_frame_ms(p)) return 0;
    last = &p->entries[p->header->edges - 1];
    return last->to <= p->header->edges ? last->to : 0;
}

static TmMotionV tm_routine(TmPack *p, unsigned number)
{
    unsigned count = tm_routine_count(p);
    const MotionEntry *entry;
    if (!number || number > count) return (TmMotionV){0};
    entry = &p->entries[p->header->edges - count + number - 1];
    if (entry->from != p->entries[p->header->edges - 1].from || entry->to != number ||
        entry->first + entry->count > p->header->frames) return (TmMotionV){0};
    return (TmMotionV){entry->first, entry->count, FALSE, FALSE};
}

static unsigned tm_bridge_start(TmPack *p)
{
    TmMotionV last;
    unsigned end, first;
    if (tm_routine_frame_ms(p) != 33) return 0;
    last = tm_routine(p, tm_routine_count(p));
    if (!last.count) return 0;
    end = last.first + last.count;
    first = (end + FRAMES_PER_BLOCK - 1) / FRAMES_PER_BLOCK * FRAMES_PER_BLOCK;
    return first <= p->header->frames ? first : 0;
}

static unsigned tm_bridge_count(TmPack *p)
{
    unsigned first = tm_bridge_start(p);
    return first ? p->header->frames - first : 0;
}

static TmMotionV tm_bridge(TmPack *p, unsigned number)
{
    unsigned first = tm_bridge_start(p);
    if (!first || !number || number > p->header->frames - first) return (TmMotionV){0};
    return (TmMotionV){first + number - 1, 1, FALSE, FALSE};
}

static DWORD tm_blend(DWORD a, DWORD b, DWORD fraction)
{
    const DWORD mask = 0x00ff00ff;
    DWORD rb = ((a & mask) * (256 - fraction) + (b & mask) * fraction) >> 8;
    DWORD ag = (((a >> 8) & mask) * (256 - fraction) + ((b >> 8) & mask) * fraction);
    return (rb & mask) | (ag & ~mask);
}

static const BYTE *tm_frame_image(TmPack *p, unsigned index)
{
    unsigned block = index / FRAMES_PER_BLOCK, frame = index % FRAMES_PER_BLOCK;
    const MotionHeader *header = p->header;
    size_t area = (size_t)header->width * header->height;
    BYTE *images = p->decoded + PALETTE_BYTES;
    if (block != p->block) {
        unsigned count = min(FRAMES_PER_BLOCK, header->frames - block * FRAMES_PER_BLOCK);
        size_t written, wanted = PALETTE_BYTES + area * count;
        p->block = UINT32_MAX;
        if (!p->decompress(p->user, p->packets + p->offsets[block],
                           p->offsets[block + 1] - p->offsets[block], p->decoded, wanted, &written) ||
            written != wanted) return NULL;
        p->block = block;
        p->decoded_frames = 1;
    }
    while (p->decoded_frames <= frame) {
        BYTE *current = images + area * p->decoded_frames++;
        const BYTE *previous = current - area;
        size_t pixel;
        for (pixel = 0; pixel < area; ++pixel) current[pixel] ^= previous[pixel];
    }
    return images + area * frame;
}

static const BYTE *tm_motion_image(TmPack *p, TmMotionV motion, unsigned frame)
{
    unsigned index;
    if (!p->loaded || frame >= motion.count) return NULL;
    index = motion.first + (motion.reverse ? motion.count - 1 - frame : frame);
    return index < p->header->frames ? tm_frame_image(p, index) : NULL;
}

static int tm_do_prepare(TmCore *c, TmMotionV motion, unsigned frame)
{
    return tm_motion_image(&c->pack, motion, frame) != NULL;
}

static BOOL tm_do_paint(TmCore *c, TmMotionV motion, unsigned frame, DWORD *pixels)
{
    TmPack *p = &c->pack;
    const MotionHeader *header = p->header;
    int x, y;
    const DWORD *palette = (const DWORD *)p->decoded;
    const BYTE *image = tm_motion_image(p, motion, frame);
    if (!image) return FALSE;
    if (p->width == header->width && p->height == header->height) {
        for (y = 0; y < p->height; ++y) {
            for (x = 0; x < p->width; ++x)
                pixels[x] = palette[image[motion.flip ? p->width - 1 - x : x]];
            image += p->width;
            pixels += p->width;
        }
        return TRUE;
    }
    for (y = 0; y < p->height; ++y) {
        Sample sy = p->y[y];
        const BYTE *top = image + sy.low * header->width, *bottom = image + sy.high * header->width;
        for (x = 0; x < p->width; ++x) {
            Sample sx = p->x[motion.flip ? p->width - 1 - x : x];
            DWORD a = tm_blend(palette[top[sx.low]], palette[top[sx.high]], sx.fraction);
            DWORD b = tm_blend(palette[bottom[sx.low]], palette[bottom[sx.high]], sx.fraction);
            pixels[x] = tm_blend(a, b, sy.fraction);
        }
        pixels += p->width;
    }
    return TRUE;
}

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
static DWORD clip_length(TmCore *c, const PoseStep *steps, size_t count)
{
    (void)c;
    DWORD duration = 0;
    size_t i;
    for (i = 0; i < count; ++i) duration += steps[i].duration_ms;
    return duration;
}

static PoseCue step_at(TmCore *c, const PoseStep *steps, size_t count, DWORD elapsed, BOOL loop)
{
    size_t i;
    if (loop) elapsed %= clip_length(c, steps, count);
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

#include "assets/tailmon/handoffs/table.h"

#define IDLE_BRIDGE_CUE 0x10000u


// Tailmon's drives, 0-100 (tuned guesses; see HISTORY "Tailmon behaves like
// a cat"). Sleep restores energy and being awake drains it. Play, grooming
// and curiosity build while she is awake and fall when an action satisfies
// them. prey rises while the pointer darts about near her, social while it
// rests close by. activity follows the local time of day.

// A drawn routine a behaviour asked for. The idle player starts it at its
// next beat (an urgent one cuts a breath short) and gives up after until.

static PoseCue motion_between(TmCore *c, int from, int to, DWORD phase, int duration)
{
    (void)c;
    if (from == to) return HOLD(from, duration);
    return (PoseCue){from, duration, to, phase, 0};
}

// Each cue owns the full time between these two drawings. Slow transitions
// no longer use the short, reactive handoff time in paint_atlas_pose.
static PoseCue motion_at(TmCore *c, const PoseStep *steps, size_t count, DWORD elapsed, BOOL loop)
{
    size_t i;
    if (loop) elapsed %= clip_length(c, steps, count);
    for (i = 0; i < count; ++i) {
        DWORD duration = steps[i].duration_ms;
        if (elapsed < duration) {
            DWORD phase = elapsed * PIXEL_UNIT / duration;
            DWORD eased = phase * phase * (3 * PIXEL_UNIT - 2 * phase) / (PIXEL_UNIT * PIXEL_UNIT);
            int next = i + 1 < count ? steps[i + 1].pose : loop ? steps[0].pose : steps[i].pose;
            return motion_between(c, steps[i].pose, next, (phase + eased) / 2, (int)duration);
        }
        elapsed -= duration;
    }
    return no_cue;
}

static unsigned random_below(TmCore *c, unsigned limit)
{
    DWORD n = c->pet_motion.seed;
    n ^= n << 13;
    n ^= n >> 17;
    n ^= n << 5;
    c->pet_motion.seed = n;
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

static unsigned routine_weight(TmCore *c, unsigned routine)
{
    (void)c;
    static const BYTE weights[] = {6, 5, 2, 1};
    return routine <= sizeof routine_kind ? weights[routine_kind[routine - 1]] : 1;
}

static unsigned choose_routine(TmCore *c, unsigned count, unsigned previous)
{
    unsigned i, total = 0, pick;
    if (count == 1) return 1;
    for (i = 1; i <= count; ++i)
        if (i != previous) total += routine_weight(c, i);
    pick = random_below(c, total);
    for (i = 1; i <= count; ++i) {
        if (i == previous) continue;
        if (pick < routine_weight(c, i)) return i;
        pick -= routine_weight(c, i);
    }
    return count;
}

// Hold whole display refreshes so a slower gesture still advances evenly.
static DWORD idle_routine_period(TmCore *c, unsigned frame_ms, DWORD refresh_us, unsigned routine)
{
    (void)c;
    static const BYTE drawing_ms[] = {67, 83, 48, 60};
    DWORD nominal = frame_ms * 1000;
    if (frame_ms != 33) return nominal;
    if (routine && routine <= sizeof routine_kind)
        nominal = drawing_ms[routine_kind[routine - 1]] * 1000u;
    return max(1, (nominal + refresh_us / 2) / refresh_us) * refresh_us;
}

static DWORD idle_routine_frame(TmCore *c, DWORD elapsed, DWORD period_us, DWORD slack_us)
{
    (void)c;
    return (DWORD)(((unsigned long long)elapsed * 1000 + slack_us) / period_us);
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
typedef char tm_assert_wink[(RT_WINK == IDLE_BRIDGE_ROUTINE_COUNT) ? 1 : -1];
typedef char tm_assert_roles[(sizeof routine_role == RT_TAIL_WRAP && sizeof routine_kind == RT_TAIL_WRAP) ? 1 : -1];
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

static BOOL routines_ready(TmCore *c)
{
    return c->extra_ready[SECRETARY_IDLE_DETAIL] && c->tailmon_art[1 + SECRETARY_IDLE_DETAIL] &&
           tm_routine_count(&c->pack) >= IDLE_BRIDGE_ROUTINE_COUNT;
}

static BOOL wanted_ready(TmCore *c, unsigned routine)
{
    if (c->species) return sp_routine_ready(c, routine);
    return routines_ready(c) && tm_routine_frame_ms(&c->pack) == 33 &&
           tm_routine(&c->pack, routine).count;
}

static void drive(TmCore *c, double *value, double delta)
{
    (void)c;
    *value += delta;
    if (*value < 0) *value = 0;
    if (*value > 100) *value = 100;
}

// Cats are crepuscular: livelier around dawn and dusk, drowsier in the
// afternoon lull and the small hours. 1.0 is an ordinary hour.
static double day_activity(TmCore *c)
{
    double h, dawn, dusk, lull, night;
    int minutes = tm_local_minutes(c);
    h = (minutes / 60) + (minutes % 60) / 60.0;
    dawn = exp(-pow((h - 6.5) / 1.6, 2));
    dusk = exp(-pow((h - 19.0) / 2.0, 2));
    lull = exp(-pow((h - 14.0) / 2.2, 2));
    night = exp(-pow(((h < 12 ? h + 24 : h) - 27.0) / 2.0, 2));
    // 날씨 기분: a clear day lifts her a little, rain slows her (night and the cat's hours are the clock's job above)
    return 1.0 + 0.4 * (dawn + dusk) - 0.25 * lull - 0.3 * night +
           (c->weather == TM_WEATHER_CLEAR ? 0.08 : c->weather == TM_WEATHER_RAIN ? -0.1 : 0.0);
}

// The night mode's small hours (00:00-05:00): the core's own clock, so the phone and the PC agree
static BOOL small_hours(TmCore *c)
{
    return (c->ambient & TM_AMB_NIGHT) && tm_local_minutes(c) < 5 * 60;
}

// 0 wide awake .. 1.2 struggling to keep her eyes open.
static double sleepiness(TmCore *c)
{
    double s = (100.0 - c->mood.energy) / 100.0 * (1.6 - 0.6 * c->mood.activity);
    return s < 0 ? 0 : s > 1.2 ? 1.2 : s;
}

static void init_mood(TmCore *c, DWORD now)
{
    ZeroMemory(&c->mood, sizeof c->mood);
    ZeroMemory(&c->plan, sizeof c->plan);
    c->mood.energy = 70;
    c->mood.play = 30;
    c->mood.groom = 25;
    c->mood.curiosity = 45;
    c->mood.activity = day_activity(c);
    c->mood.updated = c->mood.still_since = c->mood.clock_at = now;
    c->mood.stimulus_at = now + 20000;
    c->mood.last_startle = now - 90000;
    c->planned_behaviour = -1;
}

static POINT pet_center(TmCore *c)
{
    return (POINT){c->anchor.x + c->sprite.size.cx / 2, c->anchor.y + tm_layout_height(c) * 3 / 5};
}

static double pointer_distance(TmCore *c)
{
    POINT pc = pet_center(c);
    return hypot(c->mood.pointer.x - pc.x, c->mood.pointer.y - pc.y);
}

// The pointer is on the side she has her back to.
static BOOL pointer_behind(TmCore *c)
{
    POINT pc = pet_center(c);
    return c->mood.known && (c->pet_motion.face_right ? c->mood.pointer.x < pc.x - tm_px(c, 30)
                                                : c->mood.pointer.x > pc.x + tm_px(c, 30));
}

static void update_mood(TmCore *c, DWORD now, POINT pointer, BOOL hovered)
{
    DWORD gap = now - c->mood.updated;
    double dt = min(gap, 1000u) / 1000.0;
    c->mood.updated = now;
    if (!c->mood.activity || now - c->mood.clock_at >= 60000) {
        c->mood.activity = day_activity(c);
        c->mood.clock_at = now;
    }
    if (pointer.x > INT_MIN / 4) {
        double moved_px = c->mood.known ? hypot(pointer.x - c->mood.pointer.x, pointer.y - c->mood.pointer.y) : 0;
        POINT pc = pet_center(c);
        double dist = hypot(pointer.x - pc.x, pointer.y - pc.y);
        if (dt > 0) c->mood.speed += (moved_px / dt - c->mood.speed) * fmin(1.0, dt / 0.15);
        if (!c->mood.known || abs(pointer.x - c->mood.rest_point.x) > tm_px(c, 4) || abs(pointer.y - c->mood.rest_point.y) > tm_px(c, 4)) {
            if (c->mood.known) c->last_activity = now;
            c->mood.rest_point = pointer;
            c->mood.still_since = now;
        }
        // A pointer that jumps or darts in right beside her can make her
        // start. A gap in the updates (hints were open) is no jump.
        if (c->mood.known && gap <= 100 && !hovered && dist < tm_px(c, 170) &&
            (moved_px > tm_px(c, 260) || c->mood.speed > tm_px(c, 3200)))
            c->mood.startled_at = now;
        c->mood.pointer = pointer;
        c->mood.known = TRUE;
        if (!hovered && dist < tm_px(c, 430) && c->mood.speed > tm_px(c, 140) && c->mood.speed < tm_px(c, 2600))
            drive(c, &c->mood.prey, dt * 45.0 * (1.0 - 0.5 * dist / tm_px(c, 430)));
        if (dist < tm_px(c, 240) && c->mood.speed < tm_px(c, 25) && now - c->mood.still_since > 1200)
            drive(c, &c->mood.social, dt * 6.0);
        else
            drive(c, &c->mood.social, -dt * 4.0);
    }
    drive(c, &c->mood.prey, -c->mood.prey * fmin(1.0, dt * 0.35));
    switch (c->pet_motion.state) {
    case PET_NAP:
        drive(c, &c->mood.energy, dt * 0.06);
        drive(c, &c->mood.play, dt * 0.02);
        drive(c, &c->mood.curiosity, dt * 0.03);
        break;
    case PET_REST:
        drive(c, &c->mood.energy, dt * 0.02);
        drive(c, &c->mood.play, dt * 0.015);
        drive(c, &c->mood.curiosity, dt * 0.04);
        break;
    case PET_WALK:
        drive(c, &c->mood.energy, -dt * (c->pet_motion.fast ? 0.15 : 0.06));
        drive(c, &c->mood.groom, dt * 0.02);
        break;
    default:
        drive(c, &c->mood.energy, -dt * 0.03);
        if (c->mood.energy > 35) drive(c, &c->mood.play, dt * 0.07 * c->mood.activity);
        drive(c, &c->mood.groom, dt * 0.015);
        drive(c, &c->mood.curiosity, dt * 0.08 * c->mood.activity);
        break;
    }
}

// A routine satisfies the drive behind it and stirs others.
static void routine_started(TmCore *c, unsigned routine)
{
    if (!routine || routine > sizeof routine_role) return;
    switch (routine_role[routine - 1]) {
    case R_GROOM: drive(c, &c->mood.groom, -35); break;
    case R_STRETCH: drive(c, &c->mood.curiosity, 5); break;
    case R_ORIENT: drive(c, &c->mood.curiosity, -10); drive(c, &c->mood.prey, -10); break;
    case R_HUNT:
        drive(c, &c->mood.play, -22); drive(c, &c->mood.energy, -3); drive(c, &c->mood.prey, -40); drive(c, &c->mood.groom, 10);
        break;
    case R_FRISK: drive(c, &c->mood.play, -28); drive(c, &c->mood.energy, -4); drive(c, &c->mood.groom, 12); break;
    case R_ROLL: drive(c, &c->mood.social, -30); drive(c, &c->mood.play, -8); drive(c, &c->mood.groom, 5); break;
    case R_STARTLE: c->mood.prey = 0; drive(c, &c->mood.groom, 25); drive(c, &c->mood.curiosity, 15); break;
    case R_SOCIAL: drive(c, &c->mood.social, -40); break;
    default: break;
    }
}

// How much she wants a routine of this role now, per routine (x100).
static unsigned role_weight(TmCore *c, unsigned role)
{
    double sleepy = sleepiness(c), w;
    unsigned i, size = 0;
    switch (role) {
    case R_GROOM: w = 3.0 + c->mood.groom / 12; break;
    case R_STRETCH: w = 1.2 + (c->mood.energy > 70 ? 0.8 : 0); break;
    case R_SETTLE: w = 0.4 + 2.0 * sleepy; break;
    case R_ORIENT: w = 4.5 + c->mood.curiosity / 20 + c->mood.prey / 12; break;
    case R_HUNT: w = c->mood.energy < 25 ? 0 : c->mood.play * c->mood.energy * c->mood.activity / 1400 + c->mood.prey / 10; break;
    case R_FRISK: w = c->mood.energy < 40 ? 0 : c->mood.play * c->mood.energy * c->mood.activity / 2200; break;
    case R_ROLL: w = 0.4 + c->mood.social / 50 + (sleepy < 0.5 ? c->mood.play / 120 : 0); break;
    case R_STARTLE: w = 0.12; break;
    default: w = 0.35 + fmin(c->mood.social, 60) / 25; break;
    }
    // 날씨 기분 (existing routines only): rain, she washes and settles more and plays less; a clear day, the other way
    if (c->weather == TM_WEATHER_RAIN) {
        if (role == R_GROOM) w *= 1.5;
        else if (role == R_SETTLE) w *= 1.7;
        else if (role == R_HUNT || role == R_FRISK) w *= 0.6;
    } else if (c->weather == TM_WEATHER_CLEAR) {
        if (role == R_HUNT || role == R_FRISK) w *= 1.35;
        else if (role == R_GROOM) w *= 0.9;
    }
    // 주변에 반응 / 배고픔 / 밤 (existing routines only): music, she plays; tired or hungry, she settles and plays less
    if ((c->ambient & TM_AMB_MUSIC) && (role == R_FRISK || role == R_SOCIAL || role == R_HUNT)) w *= 1.4;
    if ((c->ambient & (TM_AMB_TIRED | TM_AMB_HUNGRY)) || small_hours(c)) {
        if (role == R_SETTLE) w *= 1.6;
        else if (role == R_HUNT || role == R_FRISK) w *= 0.6;
    }
    for (i = 0; i < IDLE_BRIDGE_ROUTINE_COUNT; ++i) size += routine_role[i] == role;
    return size ? (unsigned)(w * 100.0 / size) : 0;
}

static unsigned choose_natural_routine(TmCore *c)
{
    unsigned weight[IDLE_BRIDGE_ROUTINE_COUNT + 1] = {0}, i, total = 0, pick;
    for (i = 1; i <= IDLE_BRIDGE_ROUTINE_COUNT; ++i)
        if (i != c->idle_motion.last_routine && i != c->idle_motion.prev_routine)
            total += weight[i] = role_weight(c, routine_role[i - 1]);
    if (!total) return 0;
    pick = random_below(c, total);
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
static unsigned choose_follow_bridge(TmCore *c, unsigned source, unsigned chain)
{
    const unsigned length = sizeof idle_bridges / sizeof *idle_bridges;
    unsigned weight[sizeof idle_bridges / sizeof *idle_bridges], index, total = 0, pick, role, limit;
    if (tm_bridge_count(&c->pack) != length || !source || source > IDLE_BRIDGE_ROUTINE_COUNT) return 0;
    role = routine_role[source - 1];
    limit = role == R_HUNT || role == R_STARTLE || (role == R_ORIENT && c->mood.prey > 40) ? 2 : 1;
    if (chain >= limit || random_below(c, 100) >= chain_chance[role] * (0.45 + c->mood.energy / 250.0))
        return 0;
    for (index = 0; index < length; ++index) {
        unsigned target = idle_bridges[index].target;
        weight[index] = 0;
        if (idle_bridges[index].source != source || target == c->idle_motion.prev_routine ||
            !target || target > IDLE_BRIDGE_ROUTINE_COUNT) continue;
        total += weight[index] = role_affinity[role][routine_role[target - 1]] *
                                 role_weight(c, routine_role[target - 1]);
    }
    if (!total) return 0;
    pick = random_below(c, total);
    for (index = 0; index < length; ++index) {
        if (pick < weight[index]) return index + 1;
        pick -= weight[index];
    }
    return 0;
}

// One routine from a list (repeat an entry to favour it), not the last one.
static unsigned pick_routine(TmCore *c, const BYTE *choices, unsigned count)
{
    unsigned options[16], i, n = 0;
    for (i = 0; i < count && n < 16; ++i)
        if (choices[i] != c->idle_motion.last_routine) options[n++] = choices[i];
    return n ? options[random_below(c, n)] : choices[0];
}
#define PICK(...) pick_routine(c, (const BYTE[]){__VA_ARGS__}, sizeof((const BYTE[]){__VA_ARGS__}))

static unsigned groom_routine(TmCore *c)
{
    return PICK(RT_FACE_WASH, RT_FACE_WASH, RT_EAR_SCRATCH, RT_EAR_SCRATCH, RT_PAW_SHAKE);
}

static unsigned frisk_routine(TmCore *c)
{
    return PICK(RT_HAPPY_HOP, RT_TAIL_CHASE, RT_TWIRL);
}

static unsigned watch_routine(TmCore *c)
{
    return PICK(RT_EAR_RADAR, RT_EAR_RADAR, RT_HEAD_TILT, RT_HEAD_TILT, RT_STARGAZE, RT_NOSE_SNIFF);
}

static unsigned social_routine(TmCore *c)
{
    if (sleepiness(c) > 0.6) return PICK(RT_WINK, RT_WINK, RT_BELLY_OFFER);
    return PICK(RT_WINK, RT_WINK, RT_WINK, RT_BELLY_OFFER, RT_BELLY_OFFER, RT_SIDE_TUMBLE,
                RT_PAW_WAVE, RT_PEEKABOO, RT_GIGGLE);
}

// Asks the idle player for a routine; it pushes roaming back so that the
// routine plays first. follow: DO_* to start once it ends, or -1.
static BOOL plan_routine(TmCore *c, DWORD now, unsigned routine, DWORD delay, BOOL urgent, int follow)
{
    if (c->species) return sp_request(c, now, routine, delay, follow);   /* the form's drawn gesture for it */
    if (!routine || routine > sizeof routine_role || !routines_ready(c) ||
        !tm_routine(&c->pack, routine).count) return FALSE;
    c->plan.routine = routine;
    c->plan.follow = follow >= 0 ? (unsigned)follow + 1 : 0;
    c->plan.after = 0;
    c->plan.at = now + delay;
    c->plan.until = c->plan.at + 6000;
    c->plan.urgent = urgent;
    if ((LONG)(c->pet_motion.next - (c->plan.at + 1500)) < 0) c->pet_motion.next = c->plan.at + 1500;
    return TRUE;
}

// Odds (percent) that a quiet spell ends in a routine rather than an accent.
static unsigned spontaneous_chance(TmCore *c, BOOL roles)
{
    double arousal, p;
    if (!roles) return 34;
    arousal = (c->mood.curiosity + c->mood.play + 2.0 * c->mood.prey) / 200.0;
    p = 24.0 * (0.6 + arousal) * (1.0 - 0.45 * sleepiness(c));
    return (unsigned)(p < 10 ? 10 : p > 50 ? 50 : p);
}

// Accents between breaths: a drowsy or friendly cat slow-blinks, an alert
// one glances, flicks an ear, lashes her tail or listens.
static unsigned accent_weight(TmCore *c, unsigned clip)
{
    double sleepy = sleepiness(c), w;
    switch (clip) {
    case 1: w = 40; break;
    case 2: w = 20 + 40 * sleepy + c->mood.social / 2.5; break;
    case 3: w = 30 + c->mood.prey / 2 + c->mood.curiosity / 4; break;
    case 4: w = 30 + c->mood.prey / 5; break;
    case 5: w = 20 + c->mood.prey / 4; break;
    case 6: w = 20 + c->mood.curiosity / 4; break;
    default: w = 20 + c->mood.curiosity / 3 + c->mood.prey / 3; break;
    }
    return (unsigned)w;
}

static unsigned idle_routine_end(TmCore *c, TmMotionV routine, unsigned bridge)
{
    (void)c;
    // Keep the slice through the exit drawing, then show one bridge drawing.
    return bridge ? routine.count + 4 - idle_bridges[bridge - 1].source_trim
                  : routine.count + 2;
}

static PoseCue natural_idle(TmCore *c, DWORD now)
{
    PoseClip clip = idle_clips[c->idle_motion.clip];
    TmMotionV routine = tm_routine(&c->pack, c->idle_motion.routine);
    unsigned frame_ms = tm_routine_frame_ms(&c->pack);
    DWORD refresh_us = (DWORD)c->refresh_us;
    DWORD period_us = idle_routine_period(c, frame_ms, refresh_us, c->idle_motion.routine);
    // A timer can wake slightly before or after its display slot.
    DWORD slack_us = frame_ms == 33 ? refresh_us / 2 : 0;
    DWORD elapsed = (now - c->idle_motion.started) * c->idle_motion.tempo / 100;
    DWORD frame = routine.count ? idle_routine_frame(c, elapsed, period_us, slack_us) : 0;
    unsigned end = idle_routine_end(c, routine, c->idle_motion.bridge);
    // The stalking clip joins the low crouch in pounce without standing up.
    if (c->idle_motion.routine == RT_STALK_WIGGLE) --end;
    BOOL finished = routine.count ? frame >= end : elapsed >= clip_length(c, clip.steps, clip.count);
    BOOL resumed = !c->idle_motion.tempo || now - c->idle_motion.seen > 100;
    BOOL roles = routines_ready(c);
    // An urgent c->plan (a fright, something darting past) cuts a breath short.
    BOOL cut = roles && c->plan.routine && c->plan.urgent && !c->idle_motion.routine && !c->idle_motion.clip &&
               (LONG)(now - c->plan.at) >= 0;
    c->idle_motion.seen = now;
    if (resumed || finished || cut) {
        unsigned routines = min(tm_routine_count(&c->pack), IDLE_BRIDGE_ROUTINE_COUNT);
        BOOL join_next = !resumed && c->idle_motion.bridge;
        BOOL follow_routine = !resumed && finished && routine.count && c->idle_motion.after;
        BOOL planned = FALSE;
        unsigned entry = join_next ? idle_bridges[c->idle_motion.bridge - 1].entry : 0;
        unsigned target = join_next ? idle_bridges[c->idle_motion.bridge - 1].target :
                          follow_routine ? c->idle_motion.after : 0;
        unsigned chain = join_next ? c->idle_motion.chain + 1 : 0;
        DWORD joined_offset = join_next ? ((end - entry) * period_us + 500) / 1000 : 0;
        if (follow_routine && c->idle_motion.routine == RT_STALK_WIGGLE) entry = POUNCE_CROUCH_FRAME;
        if (routine.count && !join_next && !follow_routine && !resumed) {
            if (c->idle_motion.follow) {
                // The routine was the first step of something (kneading
                // before lying down): go on with it after a beat.
                c->planned_behaviour = (int)c->idle_motion.follow - 1;
                c->pet_motion.next = now + 300 + random_below(c, 500);
            } else {
                // Both idle routines and the independent roaming scheduler must
                // leave room for the cat to settle after the final drawing.
                DWORD rest = 6000 + random_below(c, 6001);
                if ((LONG)(c->pet_motion.next - now) < (LONG)rest) c->pet_motion.next = now + rest;
            }
            c->idle_motion.breaths = 3 + random_below(c, 4);
        }
        if (!join_next) c->idle_motion.follow = 0;
        c->idle_motion.after = 0;
        c->idle_motion.routine = c->idle_motion.bridge = 0;
        routine = (TmMotionV){0};
        if (resumed) c->idle_motion.breaths = 3 + random_below(c, 3);
        if (c->plan.routine && (LONG)(now - c->plan.until) > 0) c->plan.routine = 0;
        if (!join_next && !follow_routine && roles && c->plan.routine && (LONG)(now - c->plan.at) >= 0) {
            target = c->plan.routine;
            c->idle_motion.follow = c->plan.follow;
            c->idle_motion.after = c->plan.after;
            c->plan.routine = 0;
            planned = TRUE;
        }
        if (c->idle_motion.breaths && !join_next && !follow_routine && !planned) {
            --c->idle_motion.breaths;
            c->idle_motion.clip = 0;
        } else if (routines && (join_next || follow_routine || planned || random_below(c, 100) < spontaneous_chance(c, roles))) {
            unsigned pick = target ? target : roles ? choose_natural_routine(c) : 0;
            if (!pick) pick = choose_routine(c, routines, c->idle_motion.last_routine);
            c->idle_motion.prev_routine = c->idle_motion.last_routine;
            c->idle_motion.routine = c->idle_motion.last_routine = pick;
            c->idle_motion.chain = chain;
            routine = tm_routine(&c->pack, pick);
            period_us = idle_routine_period(c, frame_ms, refresh_us, pick);
            c->idle_motion.clip = 0;
            if (roles) routine_started(c, pick);
            if (pick == RT_STALK_WIGGLE) c->idle_motion.after = RT_POUNCE;
            if (pick == RT_EAR_SCRATCH && !c->idle_motion.after && !c->idle_motion.follow &&
                wanted_ready(c, RT_HEAD_SHAKE) && random_below(c, 3) == 0)
                c->idle_motion.after = RT_HEAD_SHAKE;
            if (roles && frame_ms == 33 && !c->idle_motion.follow && !c->idle_motion.after)
                c->idle_motion.bridge = choose_follow_bridge(c, pick, chain);
        } else {
            unsigned last = sizeof idle_clips / sizeof *idle_clips - 1;
            unsigned weights[sizeof idle_clips / sizeof *idle_clips] = {0}, total = 0, i, pick = 1, roll;
            for (i = 1; i <= (c->bundled_accents ? last - 1 : 3); ++i)
                if (i != c->idle_motion.last_accent) total += weights[i] = accent_weight(c, i);
            if (c->extra_ready[SECRETARY_ATTENTION] && c->idle_motion.last_accent != last)
                total += weights[last] = accent_weight(c, last);
            roll = random_below(c, total);
            for (i = 1; i <= last; ++i) {
                if (roll < weights[i]) { pick = i; break; }
                roll -= weights[i];
            }
            c->idle_motion.clip = c->idle_motion.last_accent = pick;
            c->idle_motion.breaths = 1 + random_below(c, 3) + (sleepiness(c) > 0.7);
        }
        if (join_next) {
            c->idle_motion.started += joined_offset;
            elapsed = now - c->idle_motion.started;
        } else {
            elapsed = (entry * period_us + 500) / 1000;
            c->idle_motion.started = now - elapsed;
        }
        frame = routine.count ? idle_routine_frame(c, elapsed, period_us, slack_us) : 0;
        // A drowsy cat breathes more slowly.
        c->idle_motion.tempo = routine.count && frame_ms == 33 ? 100 :
                            80 + random_below(c, 26) - (unsigned)(12 * sleepiness(c));
        clip = idle_clips[c->idle_motion.clip];
    }
    if (routine.count) {
        int sample_ms = (int)((period_us + 500) / 1000);
        if (c->idle_motion.bridge && frame + 1 == idle_routine_end(c, routine, c->idle_motion.bridge))
            return (PoseCue){IDLE_DETAIL_FIRST, sample_ms, -1, 0, IDLE_BRIDGE_CUE + c->idle_motion.bridge};
        if (frame && frame <= routine.count)
            return (PoseCue){IDLE_DETAIL_FIRST, sample_ms, -1, frame - 1, c->idle_motion.routine};
        return HOLD(IDLE_DETAIL_FIRST, sample_ms);
    }
    return motion_at(c, clip.steps, clip.count, elapsed, FALSE);
}

static BOOL finishing_idle_gesture(TmCore *c, DWORD now)
{
    PoseClip clip = idle_clips[c->idle_motion.clip];
    /* species mode: only a drawn gesture on screen counts; Tailmon's idle accents are not drawn there, and while one
       ran unseen a tap got no answer */
    if (c->species) return sp_busy(c, now);
    DWORD elapsed = (now - c->idle_motion.started) * c->idle_motion.tempo / 100;
    if (now - c->idle_motion.seen > 100) return FALSE;
    // The idle player clears the routine and schedules the settling interval
    // on its last tick. Let it do so before roaming can claim that tick.
    if (c->idle_motion.routine) return TRUE;
    // A routine asked for plays before anything else starts.
    if (c->plan.routine && (LONG)(now - c->plan.until) <= 0 && routines_ready(c)) return TRUE;
    return c->idle_motion.clip && elapsed < clip_length(c, clip.steps, clip.count);
}

static void wait_to_roam(TmCore *c, DWORD now, DWORD delay)
{
    c->pet_motion.state = PET_WAIT;
    if (c->away && delay > 1500) delay = 1500;   // the user left: go and sleep soon
    c->pet_motion.next = now + delay;
    c->sp_sit = c->species ? sp_sit_wait(c, delay) : FALSE;   // species mode: some waits are spent sitting
}

// A happy hop (the drawn "happy" clip, the greeting's reaction) for the music or a finished download; the user's own
// activity clock stays as it was.
static void cheer_now(TmCore *c, DWORD now)
{
    DWORD kept = c->last_activity;
    c->cheer = FALSE;
    c->last_cheer = now ? now : 1;
    wait_to_roam(c, now, 3000);
    react(c, REACT_MENU);
    c->last_activity = kept;
}

// The user is back: the one greeting, the drawn "happy" reaction (menu reaction), once she is free.
static void greet_now(TmCore *c, DWORD now)
{
    c->greet = FALSE;
    wait_to_roam(c, now, 3000);
    react(c, REACT_MENU);
}

static void start_state(TmCore *c, DWORD now, int state)
{
    c->pet_motion.state = state;
    c->pet_motion.started = now;
    c->sp_sit = FALSE;
    c->walk_gate_since = 0;
    /* species mode: the state lasts as long as its drawings take from where she is (docs/ANIMATION.md 5.6) */
    c->sp_state_ms = c->species ? sp_state_ms(c, state) : 0;
}

static PoseClip turn_clip(TmCore *c)
{
    if (c->pet_motion.fast) return (PoseClip){CLIP(turning_run)};
    if (c->extra_ready[SECRETARY_WALK_DETAIL]) return (PoseClip){CLIP(turning_detail)};
    return (PoseClip){CLIP(turning_walk)};
}

static PoseClip gesture_clip(TmCore *c, int state)
{
    if (state == PET_LOOK)
        return c->pet_motion.long_clip ? (PoseClip){CLIP(looking)} : (PoseClip){CLIP(looking_quick)};
    return c->pet_motion.long_clip ? (PoseClip){CLIP(grooming_long)} : (PoseClip){CLIP(grooming)};
}

static void start_gesture(TmCore *c, DWORD now, int state)
{
    PoseClip clip;
    if (c->species && sp_undoes_pose(c, now, state)) { wait_to_roam(c, now, 1500); return; }
    start_state(c, now, state);
    if (state == PET_GROOM) drive(c, &c->mood.groom, -45);
    else drive(c, &c->mood.curiosity, -12);
    c->pet_motion.long_clip = random_below(c, 100) < 55;
    clip = gesture_clip(c, state);
    c->pet_motion.clip_ms = clip_length(c, clip.steps, clip.count);
    c->pet_motion.duration = c->pet_motion.clip_ms * (85 + random_below(c, 41)) / 100;
    if (c->sp_state_ms) {   // species mode: the drawn look or wash, then a short settle
        c->pet_motion.clip_ms = c->sp_state_ms;
        c->pet_motion.duration = c->sp_state_ms + random_below(c, 500);
    }
}

// Idle pauses: mostly short, often longer, sometimes a long still sit.
static DWORD idle_pause(TmCore *c)
{
    unsigned roll = random_below(c, 100), ms;
    if (roll < 55) ms = 8000 + random_below(c, 10000);
    else if (roll < 87) ms = 18000 + random_below(c, 17000);
    else ms = 35000 + random_below(c, 25000);
    // 날씨 기분: she sits longer in the rain and is up sooner on a clear day
    return c->weather == TM_WEATHER_RAIN ? ms * 13 / 10 : c->weather == TM_WEATHER_CLEAR ? ms * 9 / 10 : ms;
}

// Deep sleep lasts minutes: usually 2-6, often 6-15, sometimes 15-35.
static DWORD nap_length(TmCore *c)
{
    unsigned roll = random_below(c, 100), ms;
    if (roll < 45) ms = 120000 + random_below(c, 240000);
    else if (roll < 80) ms = 360000 + random_below(c, 540000);
    else ms = 900000 + random_below(c, 1200000);
    return c->weather == TM_WEATHER_RAIN ? ms * 5 / 4 : ms;   // 날씨 기분: naps run longer in the rain
}

static void schedule_twitch(TmCore *c, DWORD now)
{
    c->pet_motion.twitch_at = now + SLEEP_BREATH_MS * (5 + random_below(c, 14));
    c->pet_motion.paw_shift = c->bundled_accents && wanted_ready(c, RT_SLEEP_PAW) && random_below(c, 3) == 0;
}

static PoseClip nap_entry(TmCore *c)
{
    if (c->pet_motion.from_rest)
        return c->bundled_accents ? (PoseClip){CLIP(curling_up)} : (PoseClip){CLIP(curling_up_custom)};
    return c->bundled_accents ? (PoseClip){CLIP(falling_asleep)} : (PoseClip){CLIP(falling_asleep_custom)};
}

static void start_nap(TmCore *c, DWORD now, BOOL from_rest)
{
    PoseClip clip;
    start_state(c, now, PET_NAP);
    c->pet_motion.from_rest = from_rest;
    clip = nap_entry(c);
    c->pet_motion.clip_ms = clip_length(c, clip.steps, clip.count);
    // A tired cat sleeps longer; a barely sleepy one only dozes.
    c->pet_motion.duration = c->pet_motion.clip_ms + SLEEP_BREATH_MS *
                          (DWORD)(nap_length(c) * (0.55 + 0.6 * sleepiness(c)) / SLEEP_BREATH_MS);
    schedule_twitch(c, now + c->pet_motion.clip_ms);
    c->reaction = REACT_NONE;
    c->command_pose = 0;
}

static PoseClip stretch_clip(TmCore *c)
{
    if (!c->bundled_accents) return (PoseClip){CLIP(stretching_custom)};
    if (c->pet_motion.long_clip) return (PoseClip){CLIP(stretching)};
    return (PoseClip){CLIP(stretching_short)};
}

static void start_stretch(TmCore *c, DWORD now)
{
    PoseClip clip;
    if (c->species && sp_undoes_pose(c, now, PET_STRETCH)) { wait_to_roam(c, now, 1500); return; }
    start_state(c, now, PET_STRETCH);
    c->pet_motion.long_clip = random_below(c, 100) < 65;
    clip = stretch_clip(c);
    c->pet_motion.clip_ms = c->sp_state_ms ? c->sp_state_ms : clip_length(c, clip.steps, clip.count);
}

static void start_walk(TmCore *c, DWORD now)
{
    PoseClip turn;
    int margin = tm_px(c, 17);
    // Explore takes a shorter, deliberate hop; a scamper is a short dash; else a full roam.
    int distance = c->pet_motion.walk_kind == 1 ? tm_px(c, 60 + random_below(c, 110)) :
                   c->pet_motion.walk_kind == 2 ? tm_px(c, 70 + random_below(c, 120)) :
                   tm_px(c, 105 + random_below(c, 270));
    int left = c->work.left + margin, right = c->work.right - c->sprite.size.cx - margin;
    int top = c->work.top + (c->work.bottom - c->work.top) * 2 / 5;
    int bottom = c->work.bottom - tm_layout_height(c) - margin;
    int direction = random_below(c, 2) ? 1 : -1;
    int x;
    BOOL stay_low = random_below(c, 3) != 0;
    int y_drift = (int)random_below(c, stay_low ? 111 : 271) - (stay_low ? 55 : 135);
    BOOL approach = c->pet_motion.walk_kind == 3 && c->mood.known;
    int dy;

    if (c->pet_motion.walk_kind == 5) {   // to the edge of the screen the next one lies beyond
        direction = c->cross_want;
        distance = tm_px(c, 100000);
    }
    x = clamp(c->anchor.x + direction * distance, left, right);
    if (approach) {
        // Walk up to a resting pointer and sit a little short of it, on her
        // own side, so it never ends up over her (and a click there still
        // reaches the window under it).
        POINT pc = pet_center(c);
        int side = c->mood.pointer.x < pc.x ? 1 : -1;
        x = clamp(c->mood.pointer.x + side * tm_px(c, 170) - c->sprite.size.cx / 2, left, right);
    } else if (c->pet_motion.walk_kind != 5 && abs(x - c->anchor.x) < tm_px(c, 55))
        x = clamp(c->anchor.x - direction * distance, left, right);
    int rise = abs(x - c->anchor.x) / 4;
    dy = approach ? clamp(c->mood.pointer.y - tm_layout_height(c) * 3 / 5 - c->anchor.y, -rise, rise)
                  : clamp(tm_px(c, y_drift), -rise, rise);
    c->pet_motion.goal = (POINT){x, clamp(c->anchor.y + dy, top, bottom)};
    c->pet_motion.origin = c->anchor;
    c->pet_motion.distance = hypot(c->pet_motion.goal.x - c->anchor.x, c->pet_motion.goal.y - c->anchor.y);
    c->pet_motion.stop = c->pet_motion.distance;
    c->pet_motion.curve = (int)random_below(c, 2 * (unsigned)(rise / 4) + 1) - rise / 4;
    c->pet_motion.left = x < c->anchor.x;
    c->pet_motion.face_right = !c->pet_motion.left;
    // A scamper always runs; otherwise a long trip now and then becomes a
    // spontaneous run. Only some walks stop for a pointer that comes close, and
    // a scamper commits to its dash. Explore ends by looking around the new spot.
    c->pet_motion.fast = c->pet_motion.walk_kind == 2 ||
                      (!approach && abs(x - c->anchor.x) > tm_px(c, 200) && random_below(c, 5) == 0);
    c->pet_motion.then_look = c->pet_motion.walk_kind == 1 || approach;
    c->pet_motion.then_routine = c->pet_motion.then_after = 0;
    c->pet_motion.curious = approach || (c->pet_motion.walk_kind != 2 && random_below(c, 100) < 40);
    // An approach is a slow, deliberate walk.
    c->pet_motion.cruise = tm_px(c, c->pet_motion.fast ? 68 + random_below(c, 17) :
                           approach ? 30 + random_below(c, 10) : 37 + random_below(c, 19));
    c->pet_motion.speed = c->pet_motion.gait = c->pet_motion.traveled = 0.0;
    start_state(c, now, PET_TURN);
    turn = turn_clip(c);
    c->pet_motion.clip_ms = clip_length(c, turn.steps, turn.count);
}

static BOOL seated_turn(TmCore *c)
{
    return c->pet_motion.walk_kind == 4 && wanted_ready(c, RT_SIT_TURN);
}

// Turn on the spot. With the seated drawing, keep the old facing direction
// until the pose reaches its mirrored endpoint.
static void start_face(TmCore *c, DWORD now)
{
    PoseClip turn;
    c->pet_motion.walk_kind = 4;
    c->pet_motion.origin = c->pet_motion.goal = c->anchor;
    c->pet_motion.distance = c->pet_motion.stop = c->pet_motion.traveled = 0.0;
    c->pet_motion.speed = c->pet_motion.gait = 0.0;
    c->pet_motion.curve = 0;
    c->pet_motion.fast = c->pet_motion.curious = c->pet_motion.then_look = FALSE;
    c->pet_motion.then_routine = c->pet_motion.then_after = 0;
    c->pet_motion.cruise = tm_px(c, 40);
    start_state(c, now, PET_TURN);
    if (seated_turn(c)) {
        c->pet_motion.clip_ms = SEATED_TURN_MS;
        return;
    }
    c->pet_motion.face_right = !c->pet_motion.face_right;
    c->pet_motion.left = !c->pet_motion.face_right;
    turn = turn_clip(c);
    c->pet_motion.clip_ms = clip_length(c, turn.steps, turn.count);
}

// Plays a drawn routine from the idle loop next. FALSE: no routines.
static BOOL idle_then(TmCore *c, DWORD now, unsigned routine, int follow)
{
    if (!routine || !(routines_ready(c) || (c->species && sp_routine_ready(c, routine)))) return FALSE;
    wait_to_roam(c, now, idle_pause(c));
    return plan_routine(c, now, routine, 0, FALSE, follow);
}

static void groom_now(TmCore *c, DWORD now)
{
    if (random_below(c, 100) < 40 && idle_then(c, now, groom_routine(c), -1)) return;
    if (c->extra_ready[SECRETARY_REST]) start_gesture(c, now, PET_GROOM);
    else wait_to_roam(c, now, idle_pause(c));
}

// Either stretch: the drawn forward and backward stretches or the original.
static void stretch_now(TmCore *c, DWORD now, BOOL waking)
{
    int follow = waking && now - c->last_yawn >= 60000 && random_below(c, 100) < 30 ? DO_YAWN : -1;
    if (random_below(c, 100) < 50 &&
        idle_then(c, now, PICK(RT_BACKWARD_STRETCH, RT_STRETCH_ONE_PAW), follow)) return;
    if (c->extra_ready[SECRETARY_REST]) start_stretch(c, now);
    else wait_to_roam(c, now, idle_pause(c));
}

static BOOL play_roaming(TmCore *c)
{
    return c->g_cfg.secretary_play && c->g_cfg.secretary_roam && c->extra_ready[SECRETARY_MOVEMENT];
}

// What she does on reaching a new spot: sniff it, look about, or after a
// dash keep playing or groom.
static void arrive(TmCore *c, DWORD now)
{
    int kind = c->pet_motion.walk_kind;
    unsigned routine = c->pet_motion.then_routine, after = c->pet_motion.then_after, roll = random_below(c, 100);
    BOOL look = c->pet_motion.then_look && c->g_cfg.secretary_play && c->extra_ready[SECRETARY_ATTENTION];
    c->pet_motion.then_look = FALSE;
    c->pet_motion.then_routine = c->pet_motion.then_after = 0;
    c->pet_motion.walk_kind = 0;
    if (kind == 5) {   // at the screen's edge: the host takes her over to the next screen
        if (c->g_cfg.secretary_roam && (c->neighbors & (c->cross_want > 0 ? 2 : 1))) c->cross_dir = c->cross_want;
        wait_to_roam(c, now, idle_pause(c));
        return;
    }
    if (!routine && kind != 4) {
        switch (kind) {
        case 0: routine = roll < 15 ? RT_NOSE_SNIFF : roll < 22 ? RT_EAR_RADAR : roll < 26 ? RT_STARGAZE : 0; break;
        case 1: routine = roll < 40 ? RT_NOSE_SNIFF : roll < 50 ? RT_HEAD_TILT : 0; break;
        case 2: routine = roll < 30 && c->mood.play > 35 ? frisk_routine(c) : roll < 60 ? groom_routine(c) : 0; break;
        default:
            if (wanted_ready(c, RT_CHEEK_RUB) && c->mood.known && !pointer_behind(c) &&
                now - c->mood.still_since > 3000 && pointer_distance(c) < tm_px(c, 250) && roll < 55)
                routine = RT_CHEEK_RUB;
            else
                routine = roll < 35 ? RT_NOSE_SNIFF : roll < 60 ? RT_WINK : roll < 80 ? RT_HEAD_TILT : 0;
            break;
        }
    }
    if (routine && idle_then(c, now, routine, -1)) {
        c->plan.after = after;
        return;
    }
    if (look) start_gesture(c, now, PET_LOOK);
    else wait_to_roam(c, now, idle_pause(c));
}

// Waking: usually a stretch, sometimes a wash first.
static void after_wake(TmCore *c, DWORD now)
{
    unsigned roll = random_below(c, 100);
    if (c->greet) { greet_now(c, now); return; }
    drive(c, &c->mood.groom, 30);
    drive(c, &c->mood.curiosity, 15);
    if (roll < 70) stretch_now(c, now, TRUE);
    else if (roll < 85) groom_now(c, now);
    else wait_to_roam(c, now, idle_pause(c));
}

// After a stretch: a yawn, a wash, or (rested and frisky) a sudden dash.
static void after_stretch(TmCore *c, DWORD now)
{
    unsigned roll = random_below(c, 100);
    if (roll < 30 && now - c->last_yawn >= 60000) {
        if (c->species && sp_undoes_pose(c, now, PET_YAWN)) wait_to_roam(c, now, 1500);
        else {
            start_state(c, now, PET_YAWN);
            c->last_yawn = now;
        }
    } else if (roll < 55)
        groom_now(c, now);
    else if (roll < 68 && c->mood.energy > 85 && c->mood.play > 45 && play_roaming(c)) {
        c->pet_motion.walk_kind = 2;
        drive(c, &c->mood.play, -40);
        start_walk(c, now);
    } else
        wait_to_roam(c, now, idle_pause(c));
}

// Put down after being carried, a cat often shakes a paw or washes, or
// walks a few steps off.
static void land_follow_up(TmCore *c, DWORD now)
{
    unsigned roll = random_below(c, 100);
    drive(c, &c->mood.groom, 35);
    if (!routines_ready(c) && !c->species) return;
    if (roll < 30 && wanted_ready(c, RT_HEAD_SHAKE))
        plan_routine(c, now, RT_HEAD_SHAKE, 500, FALSE, -1);
    else if (roll < 45) plan_routine(c, now, random_below(c, 2) ? RT_PAW_SHAKE : RT_FACE_WASH, 500, FALSE, -1);
    else if (roll < 65 && c->g_cfg.secretary_roam && c->extra_ready[SECRETARY_MOVEMENT])
        c->planned_behaviour = DO_EXPLORE;
}

// Pointer stimuli while she sits free: a pointer jumping in beside her can
// startle her, one darting about nearby makes her watch and then hunt it, and
// one resting close by gets a slow blink or a roll. If it is behind her she
// turns round first. play = 0 turns all of this off.
static BOOL respond_to_pointer(TmCore *c, DWORD now, BOOL hovered)
{
    POINT pc;
    BOOL behind, above, turn_ok;
    if (!c->g_cfg.secretary_play || !(routines_ready(c) || c->species) || c->plan.routine || c->idle_motion.routine ||
        (c->species && sp_busy(c, now)) || now - c->idle_motion.seen > 100 || !c->mood.known ||
        (LONG)(now - c->mood.stimulus_at) < 0)
        return FALSE;
    pc = pet_center(c);
    behind = pointer_behind(c);
    above = c->mood.pointer.y < pc.y - tm_px(c, 110);
    turn_ok = c->extra_ready[SECRETARY_MOVEMENT] && !hovered;
    if (!hovered && now - c->mood.startled_at < 300 && now - c->mood.last_startle > 90000 && c->mood.energy > 15) {
        c->mood.last_startle = now;
        if (random_below(c, 100) < 30) {
            c->mood.stimulus_at = now + 20000;
            return plan_routine(c, now, RT_STARTLE, 0, TRUE, -1);
        }
    }
    if (!hovered && c->mood.prey > 55 && c->mood.energy > 25 && c->mood.play > 20) {
        unsigned watch = above ? PICK(RT_STARGAZE, RT_STARGAZE, RT_HEAD_TILT)
                               : PICK(RT_EAR_RADAR, RT_EAR_RADAR, RT_HEAD_TILT, RT_TAIL_WINDMILL);
        unsigned hunt = above ? RT_AIR_SWAT : PICK(RT_PLAY_BOW, RT_PLAY_BOW, RT_POUNCE, RT_TAIL_WINDMILL);
        BOOL keen = c->mood.prey > 85 && c->mood.play > 55;
        BOOL stalk = !above && c->mood.play > 30 && wanted_ready(c, RT_STALK_WIGGLE);
        c->mood.stimulus_at = now + 15000 + random_below(c, 20000);
        if (above && wanted_ready(c, RT_CHATTER) && random_below(c, 3) != 0) watch = RT_CHATTER;
        if (behind && turn_ok && random_below(c, 100) < 70) {
            start_face(c, now);
            c->pet_motion.then_routine = watch;
            c->pet_motion.then_after = stalk ? RT_STALK_WIGGLE : 0;
            return TRUE;
        }
        if (!behind && stalk) {
            if (!plan_routine(c, now, watch, 0, TRUE, -1)) return FALSE;
            c->plan.after = RT_STALK_WIGGLE;
            return TRUE;
        }
        return plan_routine(c, now, keen && random_below(c, 100) < 40 ? hunt : watch, 0, TRUE, -1);
    }
    if (c->mood.social > 70) {
        c->mood.social = 0;
        c->mood.stimulus_at = now + 45000 + random_below(c, 45000);
        if (random_below(c, 2)) return FALSE;
        if (behind && turn_ok && random_below(c, 100) < 60) {
            start_face(c, now);
            c->pet_motion.then_routine = random_below(c, 2) ? RT_WINK : 0;
            return TRUE;
        }
        return plan_routine(c, now, hovered ? RT_WINK : social_routine(c), 0, FALSE, -1);
    }
    return FALSE;
}

// Before lying down a cat often kneads the spot or turns round on it.
static BOOL pre_rest(TmCore *c, DWORD now, int behaviour)
{
    unsigned roll = random_below(c, 100);
    unsigned routine = roll < 25 ? RT_KNEAD : roll < 33 ? RT_TWIRL :
                       roll < 53 && wanted_ready(c, RT_TAIL_WRAP) ? RT_TAIL_WRAP : 0;
    return routine && idle_then(c, now, routine, behaviour);
}

static BOOL approach_ok(TmCore *c, DWORD now, DWORD user_idle)
{
    POINT pc = pet_center(c);
    return c->mood.known && user_idle > 8000 && now - c->mood.still_since > 3000 &&
           tm_pt_in_rect(&c->work, c->mood.pointer) && abs(c->mood.pointer.x - pc.x) > tm_px(c, 240) &&
           pointer_distance(c) < tm_px(c, 1100) && (c->mood.curiosity > 15 || c->mood.social > 15);
}

static BOOL face_ok(TmCore *c, DWORD now, BOOL hovered)
{
    return c->extra_ready[SECRETARY_MOVEMENT] && !hovered && pointer_behind(c) &&
           now - c->mood.still_since > 2500 && pointer_distance(c) < tm_px(c, 700) &&
           tm_pt_in_rect(&c->work, c->mood.pointer);
}

// Where the walk has really carried her, before rounding to the c->anchor pixel
// (c->walk_at): frame places the window between pixels from it (place_subpixel).

static double sp_aligned_stop(TmCore *c, double stop);

static void advance_walk(TmCore *c, DWORD now, double seconds, BOOL stopping)
{
    double acceleration = tm_px(c, c->pet_motion.fast ? 115 : 80);
    double remaining, goal_speed, step, progress;
    // Species mode: a stop asked for while walk_start is drawn waits for the stride cycle (sp_aligned_stop then ends
    // it with the cycle): stopped inside walk_start, she went straight into walk_stop, a false start.
    if (c->species && sp_starting_walk(c)) stopping = FALSE;
    if (stopping && c->pet_motion.stop == c->pet_motion.distance)
        c->pet_motion.stop = fmin(c->pet_motion.distance, c->pet_motion.traveled +
                              c->pet_motion.speed * c->pet_motion.speed / (2.0 * acceleration) + tm_px(c, 4));
    /* species mode: the walk ends where a stride cycle ends, so walk_stop starts from the cycle's first drawing */
    remaining = fmax(0.0, sp_aligned_stop(c, c->pet_motion.stop) - c->pet_motion.traveled);
    goal_speed = fmin(c->pet_motion.cruise, sqrt(2.0 * acceleration * remaining));

    if (c->pet_motion.speed < goal_speed)
        c->pet_motion.speed = fmin(goal_speed, c->pet_motion.speed + acceleration * seconds);
    else
        c->pet_motion.speed = fmax(goal_speed, c->pet_motion.speed - acceleration * seconds);
    step = fmin(remaining, c->pet_motion.speed * seconds);
    if (remaining <= 1.0 || step >= remaining) {
        step = remaining;
        start_state(c, now, PET_SETTLE);
    }
    c->pet_motion.traveled += step;
    c->pet_motion.gait += step / tm_px(c, c->pet_motion.fast ? 8 : c->extra_ready[SECRETARY_WALK_DETAIL] ? 3 : 7);
    progress = c->pet_motion.distance > 0 ? c->pet_motion.traveled / c->pet_motion.distance : 1.0;
    c->walk_x = c->pet_motion.origin.x + (c->pet_motion.goal.x - c->pet_motion.origin.x) * progress;
    c->walk_y = c->pet_motion.origin.y + (c->pet_motion.goal.y - c->pet_motion.origin.y) * progress +
             c->pet_motion.curve * sin(progress * 3.14159265);
    c->anchor.x = (LONG)lround(c->walk_x);
    c->anchor.y = (LONG)lround(c->walk_y);
    tm_clamp_anchor(c);
    c->walk_at = c->anchor;
}

// Chooses what an idle cat does next. Weights follow her c->mood and the
// context: low energy, the afternoon lull or a quiet user make rest and
// sleep likelier, a recent nap makes them rarer, curiosity sends her
// walking, an urge to groom or play shows, and the last choice is damped so
// the same behaviour seldom repeats. A behaviour the previous routine led
// into (c->planned_behaviour) goes first.
static void pick_behaviour(TmCore *c, DWORD now, BOOL hovered)
{
    unsigned weight[DO_COUNT] = {0}, total = 0, roll;
    DWORD user_idle = now - c->last_activity;
    BOOL slept_lately = c->last_nap_end && now - c->last_nap_end < 240000;
    BOOL roam = c->g_cfg.secretary_roam && c->extra_ready[SECRETARY_MOVEMENT];
    BOOL planned;
    double sleepy = sleepiness(c), w[DO_COUNT] = {0};
    int i, pick = DO_STILL;

    if (c->away) c->planned_behaviour = DO_NAP;   // the user is away: settle and sleep
    planned = c->planned_behaviour >= 0 && c->planned_behaviour < DO_COUNT;
    if (planned) {
        pick = c->planned_behaviour;
    } else {
        if (roam && !hovered) w[DO_WALK] = (user_idle > 120000 ? 10 : 18) + c->mood.curiosity / 7;
        // Playful extras: explore walks to a spot and looks around there, a
        // scamper is a short dash, an approach walks up to a resting pointer.
        // All are roaming moves, so roam gates them as well.
        if (c->g_cfg.secretary_play && roam && !hovered) {
            if (c->extra_ready[SECRETARY_ATTENTION])
                w[DO_EXPLORE] = (user_idle > 60000 ? 7 : 5) + c->mood.curiosity / 12;
            if (c->mood.energy > 40) w[DO_SCAMPER] = 2 + c->mood.play * c->mood.energy * c->mood.activity / 2500;
            if (approach_ok(c, now, user_idle)) w[DO_APPROACH] = 10 + c->mood.curiosity / 8 + c->mood.social / 8;
        }
        if (roam && !hovered && c->neighbors && c->mood.energy > 25 && !c->cross_dir) w[DO_CROSS] = 4;
        if (c->g_cfg.secretary_play && face_ok(c, now, hovered)) w[DO_FACE] = 6 + c->mood.social / 8 + c->mood.curiosity / 20;
        if (c->extra_ready[SECRETARY_REST]) {
            w[DO_GROOM] = 7 + c->mood.groom / 7;
            w[DO_STRETCH] = slept_lately ? 3 : c->mood.energy > 60 ? 6 : 4;
            w[DO_REST] = slept_lately ? 4 : 6 + 22 * sleepy + min(user_idle / 20000, 14u);
            w[DO_NAP] = slept_lately ? 1 : 1 + 16 * sleepy * sleepy + min(user_idle / 30000, 10u);
            // Freshly rested, she stays up for a while.
            if (c->mood.energy > 85) {
                w[DO_NAP] *= 0.3;
                w[DO_REST] *= 0.6;
            }
        }
        if (c->extra_ready[SECRETARY_ATTENTION]) w[DO_LOOK] = 8 + c->mood.curiosity / 10 + c->mood.prey / 10;
        if (now - c->last_yawn >= 90000) w[DO_YAWN] = 3 + 6 * sleepy;
        w[DO_STILL] = 16;
        // 주변에 반응 (the host's ambient mask; only the choices she already has): music, a happy hop now and then and
        // more play; a busy computer or a day without a meal, yawns, loafing and less dashing; the small hours after
        // midnight (night mode), yawns, loafing and naps
        if ((c->ambient & TM_AMB_MUSIC) && !c->away && now - c->last_cheer >= 25000) {
            w[DO_CHEER] = 26;
            w[DO_SCAMPER] *= 1.4; w[DO_NAP] *= 0.4; w[DO_REST] *= 0.6;
        }
        if (c->ambient & TM_AMB_TIRED) {
            w[DO_YAWN] *= 3; w[DO_REST] *= 2; w[DO_NAP] *= 1.5;
            w[DO_WALK] *= 0.6; w[DO_EXPLORE] *= 0.5; w[DO_SCAMPER] *= 0.3;
        }
        if (c->ambient & TM_AMB_HUNGRY) {
            w[DO_YAWN] *= 1.8; w[DO_REST] *= 1.5; w[DO_LOOK] *= 1.3;
            w[DO_WALK] *= 0.8; w[DO_EXPLORE] *= 0.6; w[DO_SCAMPER] *= 0.4;
        }
        if (small_hours(c)) {
            w[DO_YAWN] *= 2.5; w[DO_REST] *= 1.5; w[DO_NAP] *= 1.6;
            w[DO_WALK] *= 0.8; w[DO_SCAMPER] *= 0.6;
        }
        // 날씨 기분 (the module's mood; only the choices she already has): rain, she washes, loafs and naps more and
        // roams and dashes less; a clear day, she walks and dashes more
        if (c->weather == TM_WEATHER_RAIN) {
            w[DO_GROOM] *= 1.6; w[DO_REST] *= 1.4; w[DO_NAP] *= 1.3;
            w[DO_WALK] *= 0.75; w[DO_EXPLORE] *= 0.7; w[DO_SCAMPER] *= 0.5;
        } else if (c->weather == TM_WEATHER_CLEAR) {
            w[DO_WALK] *= 1.15; w[DO_EXPLORE] *= 1.2; w[DO_SCAMPER] *= 1.5;
        }
        for (i = 0; i < DO_COUNT; ++i) weight[i] = (unsigned)(w[i] * 10);
        if (c->last_behaviour >= 0 && weight[c->last_behaviour] > 30) weight[c->last_behaviour] /= 3;
        for (i = 0; i < DO_COUNT; ++i) total += weight[i];
        roll = random_below(c, total);
        for (i = 0; i < DO_COUNT; ++i) {
            if (roll < weight[i]) { pick = i; break; }
            roll -= weight[i];
        }
    }
    c->planned_behaviour = -1;
    c->last_behaviour = pick;
    switch (pick) {
    case DO_WALK:
    case DO_EXPLORE:
    case DO_SCAMPER:
    case DO_APPROACH:
        if (!roam || (pick == DO_APPROACH && !c->mood.known)) {
            wait_to_roam(c, now, idle_pause(c));
            break;
        }
        c->pet_motion.walk_kind = pick == DO_EXPLORE ? 1 : pick == DO_SCAMPER ? 2 : pick == DO_APPROACH ? 3 : 0;
        if (pick == DO_SCAMPER) {
            drive(c, &c->mood.play, -30);
            drive(c, &c->mood.energy, -5);
            drive(c, &c->mood.groom, 12);
        } else
            drive(c, &c->mood.curiosity, pick == DO_WALK ? -25 : -20);
        if (pick == DO_APPROACH) drive(c, &c->mood.social, -10);
        start_walk(c, now);
        break;
    case DO_CROSS:
        if (!roam || !c->neighbors) {
            wait_to_roam(c, now, idle_pause(c));
            break;
        }
        c->cross_want = c->neighbors == 3 ? (random_below(c, 2) ? 1 : -1) : c->neighbors == 2 ? 1 : -1;
        c->pet_motion.walk_kind = 5;
        drive(c, &c->mood.curiosity, -20);
        start_walk(c, now);
        break;
    case DO_FACE:
        if (c->extra_ready[SECRETARY_MOVEMENT]) start_face(c, now);
        else wait_to_roam(c, now, idle_pause(c));
        break;
    case DO_GROOM:
        groom_now(c, now);
        break;
    case DO_CHEER:
        cheer_now(c, now);
        break;
    case DO_STRETCH:
        stretch_now(c, now, FALSE);
        break;
    case DO_REST:
        if (!planned && pre_rest(c, now, DO_REST)) break;
        start_state(c, now, PET_REST);
        c->pet_motion.loaf_groom = c->bundled_accents && wanted_ready(c, RT_LYING_GROOM) &&
                                random_below(c, 100) < 20 + c->mood.groom / 2;
        c->pet_motion.duration = c->bundled_accents ? (4 + random_below(c, 19)) * LOAF_BREATH_MS
                                            : 15000 + random_below(c, 75000);
        c->pet_motion.duration += clip_length(c, CLIP(lying_down));
        break;
    case DO_NAP:
        if (!planned && pre_rest(c, now, DO_NAP)) break;
        start_nap(c, now, FALSE);
        break;
    case DO_LOOK:
        if (random_below(c, 100) < 30 && idle_then(c, now, watch_routine(c), -1)) break;
        start_gesture(c, now, PET_LOOK);
        break;
    case DO_YAWN:
        if (c->species && sp_undoes_pose(c, now, PET_YAWN)) { wait_to_roam(c, now, 1500); break; }
        start_state(c, now, PET_YAWN);
        c->last_yawn = now;
        break;
    default:
        wait_to_roam(c, now, idle_pause(c));
        break;
    }
}

static void advance_pet(TmCore *c, DWORD now, POINT pointer)
{
    DWORD gap = now - c->pet_motion.last_frame;
    double seconds = clamp((int)gap, 0, 60) / 1000.0;
    DWORD elapsed = now - c->pet_motion.started;
    RECT hover_zone = {c->pet_at.x, c->pet_at.y, c->pet_at.x + c->sprite.size.cx, c->pet_at.y + tm_layout_height(c)};
    BOOL hovered;

    c->pet_motion.last_frame = now;
    tm_inflate_rect(&hover_zone, tm_px(c, 25), tm_px(c, 19));
    hovered = tm_pt_in_rect(&hover_zone, pointer);
    update_mood(c, now, pointer, hovered);
    if (!c->animate || !c->atlas || (tm_cb_locked(c) && !sleepy_state(c) &&
        c->pet_motion.state != PET_STRETCH)) {
        wait_to_roam(c, now, 3000);
        return;
    }
    // Every action runs to its end; only being picked up (c->pressed) stops one.
    switch (c->pet_motion.state) {
    case PET_TURN:
        // Turning round on the spot (walk_kind 4) is no roaming. An open bubble ends a turn before the walk it
        // leads into (Kim 2026-12-03: "when bubble chat is opened, don't let aimons move around").
        if (c->pressed || ((tm_cb_bubble(c) || !c->g_cfg.secretary_roam) && c->pet_motion.walk_kind != 4))
            wait_to_roam(c, now, 3000);
        else if (elapsed >= c->pet_motion.clip_ms) {
            if (seated_turn(c)) {
                c->pet_motion.face_right = !c->pet_motion.face_right;
                c->pet_motion.left = !c->pet_motion.face_right;
                arrive(c, now);
            } else if (c->species && c->pet_motion.walk_kind == 4) {
                // Species mode: a turn on the spot is the drawn turn alone. Through a walk of no length the picture
                // started walk_start for one tick and had to walk_stop at once (1-4 false starts an hour).
                arrive(c, now);
            } else {
                start_state(c, now, PET_WALK);
            }
        }
        return;
    case PET_WALK:
        // A pointer this walk is curious about makes the cat slow to a stop instead of halting on the spot.
        // Species mode: a short press (a tap, before it becomes a grab at 160 ms) makes her brake to the end of the
        // stride on screen instead of halting mid-stride, so walk_stop starts from the cycle's first drawing.
        // An open bubble halts her where she is (Kim 2026-12-03: no moving while it is open); in species mode the
        // stride on screen plays out in place to its seam (tm_species_picture) before walk_stop.
        if ((!c->pressed || (c->species && now - c->press_started < 160)) && !tm_cb_bubble(c) &&
            (c->g_cfg.secretary_roam || c->pet_motion.walk_kind == 4)) {
            // Species mode: she sets off when her drawing does (walk_start or the cycle), not under a turn or a
            // stand-up still playing (Porong slid 17 px under her turn, 2026-12-06); a tap meanwhile ends the walk.
            if (c->species && !sp_walk_drawn(c, now)) {
                if (c->reaction == REACT_CLICK || c->reaction == REACT_MENU) start_state(c, now, PET_SETTLE);
                return;
            }
            advance_walk(c, now, seconds, c->pressed || (c->pet_motion.curious && hovered) ||
                         (c->species && (c->reaction == REACT_CLICK || c->reaction == REACT_MENU)));
        } else
            start_state(c, now, PET_SETTLE);
        return;
    case PET_SETTLE:
        if (elapsed >= (c->sp_state_ms ? c->sp_state_ms : clip_length(c, CLIP(settling)))) arrive(c, now);
        return;
    case PET_REST: {
        DWORD entry = clip_length(c, CLIP(lying_down));
        DWORD groom_at = entry + LOAF_BREATH_MS;
        if (c->pet_motion.loaf_groom && elapsed >= groom_at && elapsed < groom_at + LOAF_BREATH_MS) {
            if (elapsed - groom_at < gap) routine_started(c, RT_LYING_GROOM);
            return;
        }
        // Something darting about nearby gets a resting cat up to watch it.
        // She gets up at the seam of a breath, where getting up begins.
        if (c->g_cfg.secretary_play && c->bundled_accents && c->mood.prey > 70 && c->mood.energy > 30 &&
            elapsed > groom_at && (elapsed - entry) % LOAF_BREATH_MS < 100 && routines_ready(c)) {
            start_state(c, now, PET_RISE);
            c->pet_motion.then_routine = watch_routine(c);
            return;
        }
        if (elapsed >= c->pet_motion.duration || (c->greet && elapsed > groom_at)) {
            // The sleepier she is, the likelier the loaf becomes a nap; one who got up for the user's return rises.
            if (c->away || (!c->greet && random_below(c, 100) < 35 + 50 * sleepiness(c))) start_nap(c, now, TRUE);
            else start_state(c, now, PET_RISE);
        }
        return;
    }
    case PET_RISE:
        if (elapsed >= (c->sp_state_ms ? c->sp_state_ms : clip_length(c, CLIP(getting_up)))) {
            unsigned watch = c->pet_motion.then_routine;
            c->pet_motion.then_routine = 0;
            // Up to watch something, or the stretch cats give on getting up.
            if (c->greet) { greet_now(c, now); return; }
            if (watch && idle_then(c, now, watch, -1)) return;
            if (random_below(c, 100) < 35) stretch_now(c, now, FALSE);
            else wait_to_roam(c, now, idle_pause(c));
        }
        return;
    case PET_NAP:
        if (((elapsed >= c->pet_motion.duration && !c->away) || (c->greet && elapsed >= c->pet_motion.clip_ms)) &&
            (elapsed - c->pet_motion.clip_ms) % SLEEP_BREATH_MS < 100) {
            start_state(c, now, PET_WAKE);
            c->last_nap_end = now;
        } else if ((LONG)(now - (c->pet_motion.twitch_at + SLEEP_BREATH_MS)) >= 0) {
            // Use the clock origin, so a late display tick cannot move the
            // shift off the breathing cycle's seam.
            schedule_twitch(c, now - (elapsed - c->pet_motion.clip_ms) % SLEEP_BREATH_MS);
        }
        return;
    case PET_WAKE:
        if (elapsed >= (c->sp_state_ms ? c->sp_state_ms : clip_length(c, CLIP(waking)))) after_wake(c, now);
        return;
    case PET_STRETCH:
        if (elapsed >= c->pet_motion.clip_ms) after_stretch(c, now);
        return;
    case PET_YAWN:
        if (elapsed >= (c->sp_state_ms ? c->sp_state_ms :
                        c->extra_ready[SECRETARY_IDLE_DETAIL] ? clip_length(c, CLIP(yawn_detail)) : clip_length(c, CLIP(bored)))) {
            if (random_below(c, 100) < 25) groom_now(c, now);
            else wait_to_roam(c, now, idle_pause(c));
        }
        return;
    case PET_GROOM:
    case PET_LOOK:
        if (elapsed >= c->pet_motion.duration) wait_to_roam(c, now, idle_pause(c));
        return;
    }
    if (c->pressed || tm_cb_bubble(c) || tm_cb_editor(c) || c->reaction || c->command_pose) {
        if ((LONG)(now - c->pet_motion.next) >= 0) c->pet_motion.next = now + 1500;
        return;
    }
    if (c->greet && (LONG)(now - c->greet_until) >= 0) c->greet = FALSE;
    if (c->greet && !c->away && !finishing_idle_gesture(c, now)) { greet_now(c, now); return; }
    if (c->cheer && (LONG)(now - c->cheer_until) >= 0) c->cheer = FALSE;
    if (c->cheer && !c->away && !finishing_idle_gesture(c, now)) { cheer_now(c, now); return; }
    if (finishing_idle_gesture(c, now) || respond_to_pointer(c, now, hovered)) return;
    if ((LONG)(now - c->pet_motion.next) < 0) return;
    pick_behaviour(c, now, hovered);
}

static void tm_post_command(TmCore *c, int command)
{
    // Hooks and worker threads leave a single event with its time. Nothing
    // here touches a window.
    if (c->g_cfg.secretary_enabled && c->g_cfg.secretary_react) {
        c->pending_tick = tm_tick(c);
        c->pending_command = command;
    }
}

// The cat notices only some stimuli. Interest drops as they repeat and comes
// back after a quiet spell; an ignored stimulus starts a short spell of
// ignoring everything.
static BOOL notices(TmCore *c, DWORD now)
{
    if ((LONG)(now - c->ignore_until) < 0) return FALSE;
    if (now - c->last_reacted > 25000) c->interest = 80;
    if ((int)random_below(c, 100) >= c->interest) {
        c->ignore_until = now + 2000 + random_below(c, 7000);
        return FALSE;
    }
    c->interest = max(20, c->interest - 15);
    c->last_reacted = now;
    c->ignore_until = now + 3000;
    return TRUE;
}

// A command either starts its c->reaction now or is dropped. Nothing waits for
// the cat to become free, so no c->reaction ever plays late.
static void receive_command(TmCore *c, DWORD now)
{
    int command = c->pending_command;
    DWORD posted = c->pending_tick;
    c->pending_command = 0;
    if (command && tm_tick(c) - posted > 150) command = 0;
    if (!c->g_cfg.secretary_react) c->command_pose = 0;
    if (!c->animate || !c->atlas || !c->g_cfg.secretary_react) return;
    if (!command) command = tm_cb_held(c);
    if (!command) return;
    c->last_activity = now;
    if (!pet_available(c, now) || !notices(c, now)) return;
    c->command_pose = command;
    c->command_started = now;
    if ((LONG)(c->pet_motion.next - (now + 2400)) < 0) c->pet_motion.next = now + 2400;
}

static PoseCue command_frame(TmCore *c, DWORD now)
{
    DWORD elapsed = now - c->command_started;
    int row, col;
    static const BYTE up[] = {0, 1, 2, 3, 4, 5, 7, 10, 13, 15};
    if (!c->command_pose || !c->g_cfg.secretary_react || c->pet_motion.state == PET_NAP) return no_cue;
    if (c->command_pose == SECRETARY_SCROLL || c->command_pose == SECRETARY_SCROLL_UP || c->command_pose == SECRETARY_SCROLL_DOWN) {
        DWORD cycle = c->extra_ready[SECRETARY_SCROLL_DETAIL] ? 8 * 110 : 10 * 100;
        BOOL upward = c->command_pose == SECRETARY_SCROLL_UP;
        if (elapsed >= cycle) return no_cue;
        if (c->extra_ready[SECRETARY_SCROLL_DETAIL])
            return HOLD(SCROLL_DETAIL_FIRST + (upward ? 8 : 0) + (int)(elapsed / 110), 110);
        if (upward && c->extra_ready[SECRETARY_ATTENTION])
            return HOLD(ATTENTION_FIRST + up[elapsed / 100], 100);
        if (!upward && c->extra_ready[SECRETARY_REACTIONS]) {
            static const BYTE down[] = {4, 4, 5, 5, 6, 6, 6, 5, 7, 7};
            return HOLD(COMMAND_FIRST + down[elapsed / 100], 140);
        }
    }
    if (c->extra_ready[SECRETARY_ATTENTION] && (c->command_pose == SECRETARY_MOVE || c->command_pose == SECRETARY_HINT)) {
        if (elapsed >= 16 * 108) return no_cue;
        return HOLD(ATTENTION_FIRST + (int)(elapsed / 108), 108);
    }
    if (elapsed >= 600) return no_cue;
    if (!c->extra_ready[SECRETARY_REACTIONS]) return HOLD(12 + (int)(elapsed / 150), 150);
    switch (c->command_pose) {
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

static PoseCue reaction_frame(TmCore *c, DWORD now)
{
    DWORD elapsed = now - c->reaction_started;
    BOOL interactions = c->extra_ready[SECRETARY_INTERACTION_DETAIL];
    switch (c->reaction) {
    case REACT_CLICK:
        return interactions ? step_at(c, CLIP(click_detail), elapsed, FALSE)
                            : step_at(c, CLIP(clicked), elapsed, FALSE);
    case REACT_MENU: return step_at(c, CLIP(menu_reaction), elapsed, FALSE);
    case REACT_LAND:
        return interactions ? step_at(c, CLIP(landing_detail), elapsed, FALSE)
                            : step_at(c, CLIP(landed), elapsed, FALSE);
    }
    return no_cue;
}

// Play a packed clip within an existing state, between the state's own cels.
static PoseCue state_routine(TmCore *c, unsigned routine, int pose, DWORD elapsed, DWORD duration)
{
    TmMotionV motion = tm_routine(&c->pack, routine);
    DWORD frame = elapsed * (motion.count + 1) / duration;
    if (!frame || frame > motion.count) return HOLD(pose, 0);
    return (PoseCue){pose, 0, -1, frame - 1, routine};
}

static PoseCue animated_pose(TmCore *c, DWORD now)
{
    DWORD elapsed = now - c->pet_motion.started;
    PoseCue cue = no_cue;
    BOOL detailed_idle = c->extra_ready[SECRETARY_IDLE_DETAIL];

    if (!c->animate) {
        c->reaction = REACT_NONE;
        c->command_pose = 0;
        return HOLD(0, 0);
    }
    if (c->dragging || (c->pressed && now - c->press_started >= 160)) {
        if (!c->grab_playing) c->grab_started = now;
        c->grab_playing = TRUE;
        elapsed = now - c->grab_started;
        return c->extra_ready[SECRETARY_INTERACTION_DETAIL] ? step_at(c, CLIP(grab_detail), elapsed, TRUE)
                                                        : step_at(c, CLIP(grabbed), elapsed, TRUE);
    }
    c->grab_playing = FALSE;
    cue = reaction_frame(c, now);
    if (cue.pose >= 0) return cue;
    c->reaction = REACT_NONE;
    cue = command_frame(c, now);
    if (cue.pose >= 0) return cue;
    // A key still held keeps the same gesture going without a pause.
    if (c->command_pose && c->g_cfg.secretary_react && c->pet_motion.state == PET_WAIT &&
        c->command_pose == tm_cb_held(c)) {
        c->command_started = now;
        cue = command_frame(c, now);
        if (cue.pose >= 0) return cue;
    }
    c->command_pose = 0;
    switch (c->pet_motion.state) {
    case PET_TURN: {
        if (seated_turn(c)) return state_routine(c, RT_SIT_TURN, IDLE_DETAIL_FIRST, elapsed, c->pet_motion.clip_ms);
        PoseClip clip = turn_clip(c);
        cue = motion_at(c, clip.steps, clip.count, elapsed, FALSE);
        break;
    }
    case PET_WALK: {
        static const BYTE walk_cycle[] = {16, 17, 18, 19, 20, 21, 22, 23};
        static const BYTE run_cycle[] = {24, 25, 26, 27};
        const BYTE *cycle;
        int count, step = (int)c->pet_motion.gait;
        if (c->pet_motion.fast) {
            cycle = run_cycle;
            count = sizeof run_cycle;
        } else if (c->extra_ready[SECRETARY_WALK_DETAIL]) {
            double phase = fmod(c->pet_motion.gait + walk_detail_cycle[0], POSES_PER_SHEET);
            unsigned i;
            count = sizeof walk_detail_cycle;
            for (i = 0; i < (unsigned)count; ++i) {
                int from = walk_detail_cycle[i], to = walk_detail_cycle[(i + 1) % count];
                int span = (to - from + POSES_PER_SHEET) % POSES_PER_SHEET;
                double offset = phase - from;
                if (offset < 0) offset += POSES_PER_SHEET;
                if (offset < span)
                    return motion_between(c, WALK_DETAIL_FIRST + from, WALK_DETAIL_FIRST + to,
                                          (DWORD)(offset * PIXEL_UNIT / span), 150);
            }
            return HOLD(WALK_DETAIL_FIRST + walk_detail_cycle[0], 150);
        } else {
            cycle = walk_cycle;
            count = sizeof walk_cycle;
        }
        return motion_between(c, cycle[step % count], cycle[(step + 1) % count],
                              (DWORD)((c->pet_motion.gait - step) * PIXEL_UNIT), 150);
    }
    case PET_SETTLE:
        cue = motion_at(c, CLIP(settling), elapsed, FALSE);
        break;
    case PET_REST: {
        DWORD groom_at = clip_length(c, CLIP(lying_down)) + LOAF_BREATH_MS;
        if (c->pet_motion.loaf_groom && elapsed >= groom_at && elapsed < groom_at + LOAF_BREATH_MS)
            return state_routine(c, RT_LYING_GROOM, REST_FIRST + 2, elapsed - groom_at, LOAF_BREATH_MS);
        cue = motion_at(c, CLIP(lying_down), elapsed, FALSE);
        if (cue.pose < 0 && c->bundled_accents)
            cue = motion_at(c, CLIP(loaf_breath), elapsed - clip_length(c, CLIP(lying_down)), TRUE);
        if (cue.pose < 0) cue = HOLD(REST_FIRST + 2, 1000);
        break;
    }
    case PET_RISE:
        // The last drawing holds only while hints freeze the state.
        cue = motion_at(c, CLIP(getting_up), elapsed, FALSE);
        if (cue.pose < 0) cue = HOLD(REST_FIRST, 1000);
        break;
    case PET_NAP: {
        PoseClip clip = nap_entry(c);
        DWORD shift = now - c->pet_motion.twitch_at;
        cue = motion_at(c, clip.steps, clip.count, elapsed, FALSE);
        if (cue.pose >= 0) break;
        if (shift < SLEEP_BREATH_MS && c->pet_motion.paw_shift)
            return state_routine(c, RT_SLEEP_PAW, REST_FIRST + 4, shift, SLEEP_BREATH_MS);
        if (shift < SLEEP_BREATH_MS)
            cue = motion_at(c, CLIP(sleep_shift), shift, FALSE);
        else
            cue = motion_at(c, CLIP(sleep_breath), elapsed - c->pet_motion.clip_ms, TRUE);
        break;
    }
    case PET_WAKE:
        cue = motion_at(c, CLIP(waking), elapsed, FALSE);
        if (cue.pose < 0) cue = HOLD(REST_FIRST, 1000);
        break;
    case PET_LOOK:
    case PET_GROOM: {
        PoseClip clip = gesture_clip(c, c->pet_motion.state);
        DWORD time = min(elapsed, c->pet_motion.duration - 1) * c->pet_motion.clip_ms / c->pet_motion.duration;
        cue = motion_at(c, clip.steps, clip.count, time, FALSE);
        break;
    }
    case PET_STRETCH: {
        PoseClip clip = stretch_clip(c);
        cue = motion_at(c, clip.steps, clip.count, elapsed, FALSE);
        if (cue.pose < 0) cue = HOLD(clip.steps[clip.count - 1].pose, 100);
        break;
    }
    case PET_YAWN:
        cue = detailed_idle ? motion_at(c, CLIP(yawn_detail), elapsed, FALSE)
                            : step_at(c, CLIP(bored), elapsed, FALSE);
        break;
    }
    if (cue.pose >= 0) return cue;
    if (detailed_idle && c->tailmon_art[1 + SECRETARY_IDLE_DETAIL]) return natural_idle(c, now);
    return detailed_idle ? step_at(c, CLIP(idle_custom), now - c->born, TRUE)
                         : step_at(c, CLIP(idle), now - c->born, TRUE);
}

static PoseCue hint_pose(TmCore *c, DWORD now)
{
    if (c->hint_waiting) {
        PoseCue cue = reaction_frame(c, now);
        if (cue.pose < 0) cue = command_frame(c, now);
        if (cue.pose >= 0) return cue;
        c->reaction = REACT_NONE;
        c->command_pose = 0;
        c->hint_waiting = FALSE;
        c->attention_started = now;
    }
    return HOLD(ATTENTION_FIRST + (int)((now - c->attention_started) / 108 % 16), 108);
}

static int pose_key_for(TmCore *c, int pose)
{
    BOOL locomotion = (pose >= WALK_FIRST && pose < REST_FIRST) ||
                      (pose >= WALK_DETAIL_FIRST && pose < ATTENTION_FIRST);
    BOOL flip = locomotion ? c->pet_motion.left : c->tailmon_art[pose / POSES_PER_SHEET] && c->pet_motion.face_right;
    return pose + (c->animate && flip ? POSE_COUNT : 0);
}

/* ==========================================================================
 * Glue helpers shared with the old Windows file, then the public API.
 * ========================================================================== */

static DWORD tm_animation_now(TmCore *c) { return tm_now(c); }

static void tm_clamp_anchor(TmCore *c)
{
    int margin = tm_px(c, 10);
    c->anchor.x = clamp(c->anchor.x, c->work.left + margin,
                        c->work.right - c->sprite.size.cx - margin);
    c->anchor.y = clamp(c->anchor.y, c->work.top + margin,
                        c->work.bottom - tm_layout_height(c) - margin);
}

static BOOL sleepy_state(TmCore *c)
{
    return c->pet_motion.state == PET_NAP || c->pet_motion.state == PET_REST ||
           c->pet_motion.state == PET_WAKE;
}

static BOOL pet_available(TmCore *c, DWORD now)
{
    return !c->reaction && !c->command_pose && !c->pressed && !c->dragging &&
           c->pet_motion.state == PET_WAIT && !finishing_idle_gesture(c, now);
}

static void react(TmCore *c, int action)
{
    c->last_activity = c->pulse = tm_animation_now(c);
    if (action == REACT_LAND) {
        c->pet_motion.state = PET_WAIT;
        c->pet_motion.next = c->pulse + 3000;
        c->command_pose = 0;
        c->reaction = REACT_LAND;
        c->reaction_started = c->pulse;
        land_follow_up(c, c->pulse);
    } else if (pet_available(c, c->pulse)) {
        c->reaction = action;
        c->reaction_started = c->pulse;
        // Species mode: up for the tap, she stays up for the rest of the wait, and a gesture she was about to make is
        // dropped (a seated wash still waiting sat her straight back down after the tap: a sit-and-rise)
        c->sp_sit = FALSE;
        sp_cancel(c);
        if ((LONG)(c->pet_motion.next - (c->pulse + 3000)) < 0) c->pet_motion.next = c->pulse + 3000;
    } else if (c->species && action == REACT_CLICK && !c->pressed && !c->dragging && !c->reaction) {
        // Species mode, a tap where she used to show nothing (docs/ANIMATION.md 5.6): asleep, she stirs and sleeps
        // on (the drawn sleep_shift); lying awake, she wakes and gets up.
        if (c->pet_motion.state == PET_NAP) sp_request(c, c->pulse, RT_SLEEP_PAW, 0, -1);
        else if (c->pet_motion.state == PET_REST) start_state(c, c->pulse, PET_WAKE);
    }
}

/* The pure picture selection: reproduce paint_atlas_pose / paint_motion_sample
 * decisions into a TmFrame (frame, frame2, dissolve, mirrored). This must match
 * the Windows paint path byte for byte. */
static void tm_select_picture(TmCore *c, PoseCue cue, int key, TmFrame *out)
{
    BOOL flip = key >= POSE_COUNT;
    int pose = cue.pose;
    out->mirrored = flip;
    out->cue.pose = cue.pose;
    out->cue.duration = cue.duration;
    out->cue.next = cue.next;
    out->cue.phase = cue.phase;
    out->cue.routine = cue.routine;
    out->key = key;
    out->dissolve = 0;
    out->frame2 = -1;

    if (cue.routine) {
        unsigned link = cue.routine >= IDLE_BRIDGE_CUE ? cue.routine - IDLE_BRIDGE_CUE : 0;
        TmMotionV motion = link ? tm_bridge(&c->pack, link) : tm_routine(&c->pack, cue.routine);
        TmMotion m = {motion.first, motion.count, motion.reverse, motion.flip};
        m.flip = flip;
        out->frame = motion.first + cue.phase;
        (void)m;
        return;
    }
    if (cue.next >= 0) {
        int next_key = pose_key_for(c, cue.next);
        BOOL bundled = c->tailmon_art[pose / POSES_PER_SHEET] &&
                       c->tailmon_art[cue.next / POSES_PER_SHEET];
        TmMotionV motion = {0};
        int step = (int)cue.phase;
        if (bundled) motion = tm_find(&c->pack, key, next_key, POSE_COUNT);
        if (motion.count) {
            step = (int)((cue.phase * (motion.count + 1) + PIXEL_UNIT / 2) / PIXEL_UNIT);
            if (step > 0 && step <= (int)motion.count) {
                out->frame = motion.first + (motion.reverse ? motion.count - 1 - (unsigned)(step - 1) : (unsigned)(step - 1));
                out->mirrored = motion.flip;
                return;
            }
        }
        /* fall back to a dissolve between pose and next pose. frame/frame2 are pose drawings
           (< POSE_COUNT); the mirror half of each key goes to mirrored / mirrored2. Before
           2026-11-30 the keys themselves were reported, so a right-facing pose (key + POSE_COUNT)
           named an unrelated motion frame and Android painted that (no grab animation). */
        out->frame = (uint32_t)(key >= POSE_COUNT ? key - POSE_COUNT : key);
        out->frame2 = next_key >= POSE_COUNT ? next_key - POSE_COUNT : next_key;
        out->mirrored2 = next_key >= POSE_COUNT;
        out->dissolve = (uint32_t)cue.phase;
        return;
    }
    out->frame = (uint32_t)(key < 0 ? 0 : key >= POSE_COUNT ? key - POSE_COUNT : key);
}

/* Reproduce the "prepare the next drawing" hint the Windows paint path used to
 * make decoding ahead cheap. Harmless if it does nothing. */
static void tm_prepare_next(TmCore *c, PoseCue cue)
{
    if (cue.routine) {
        unsigned link = cue.routine >= IDLE_BRIDGE_CUE ? cue.routine - IDLE_BRIDGE_CUE : 0;
        if (link) {
            const IdleBridge *join = &idle_bridges[link - 1];
            TmMotionV target = tm_routine(&c->pack, join->target);
            tm_do_prepare(c, target, join->entry - 1);
        } else {
            TmMotionV motion = tm_routine(&c->pack, cue.routine);
            if (c->idle_motion.bridge && cue.routine == c->idle_motion.routine &&
                cue.phase + 3 == idle_routine_end(c, motion, c->idle_motion.bridge))
                tm_do_prepare(c, tm_bridge(&c->pack, c->idle_motion.bridge), 0);
            else
                tm_do_prepare(c, motion, cue.phase + 1);
        }
    }
}

/* ---- public API ---- */

size_t tm_core_size(void) { return sizeof(struct TmCore); }

void tm_core_init(TmCore *c, const TmPlatform *platform)
{
    ZeroMemory(c, sizeof(*c));
    if (platform) c->platform = *platform;
    c->sprite.size.cx = 0;
    c->sprite.size.cy = 0;
    c->dpi = 96;
    c->refresh_us = 16000;
    c->pack.block = UINT32_MAX;
    c->walk_at.x = INT32_MIN;
    c->walk_at.y = INT32_MIN;
    c->interest = 80;
    c->last_behaviour = -1;
    c->planned_behaviour = -1;
    c->initialized = 0;
}

void tm_core_destroy(TmCore *c) { if (c) { tm_pack_close(&c->pack); free(c->species); c->species = NULL; } }

TmCore *tm_core_create(const TmPlatform *platform)
{
    TmCore *c = (TmCore *)malloc(sizeof(struct TmCore));
    if (!c) return NULL;
    tm_core_init(c, platform);
    return c;
}

void tm_core_set_seed(TmCore *c, uint32_t seed) { c->pet_motion.seed = seed | 1u; }

void tm_core_set_ambient(TmCore *c, unsigned mask)
{
    c->ambient = mask & (TM_AMB_MUSIC | TM_AMB_TIRED | TM_AMB_NIGHT | TM_AMB_HUNGRY);
}

void tm_core_cheer(TmCore *c)
{
    c->cheer = TRUE;
    c->cheer_until = tm_animation_now(c) + 20000;
}

void tm_core_set_weather(TmCore *c, int weather)
{
    c->weather = weather == TM_WEATHER_CLEAR || weather == TM_WEATHER_RAIN ? weather : TM_WEATHER_NONE;
    c->mood.activity = 0;   // the next tick reads the day's activity again with it
}

void tm_core_set_metrics(TmCore *c, int sprite_w, int sprite_h, int dpi, uint32_t refresh_us)
{
    c->sprite.size.cx = sprite_w;
    c->sprite.size.cy = sprite_h;
    c->sprite_w = sprite_w;
    c->sprite_h = sprite_h;
    c->dpi = dpi > 0 ? dpi : 96;
    c->refresh_us = refresh_us ? refresh_us : 16000;
}

void tm_core_set_art(TmCore *c, uint32_t ready_mask, uint32_t tailmon_mask, int bundled)
{
    unsigned i;
    for (i = 0; i < SECRETARY_EXTRA_SHEETS; ++i)
        c->extra_ready[i] = (ready_mask >> (i + 1)) & 1u;
    if (c->species_egg) c->extra_ready[SECRETARY_MOVEMENT] = 0;
    for (i = 0; i < 1 + SECRETARY_EXTRA_SHEETS; ++i)
        c->tailmon_art[i] = (tailmon_mask >> i) & 1u;
    c->bundled_accents = bundled != 0;
}

void tm_core_set_flags(TmCore *c, int animate, int atlas, int roam, int play, int react, int enabled)
{
    c->animate = animate != 0;
    c->atlas = atlas != 0;
    c->g_cfg.secretary_roam = roam != 0;
    c->g_cfg.secretary_play = play != 0;
    c->g_cfg.secretary_react = react != 0;
    c->g_cfg.secretary_enabled = enabled != 0;
    c->g_cfg.secretary_animate = animate;
    c->g_cfg.secretary_smooth = 1;
}

int tm_core_load_motion(TmCore *c, const void *pack, size_t size, int w, int h,
                        int (*decompress)(void *user, const void *src, size_t src_len,
                                          void *dst, size_t dst_len, size_t *written),
                        void *user)
{
    return tm_pack_open(&c->pack, pack, size, w, h, decompress, user);
}

unsigned tm_motion_routine_count(TmCore *c) { return tm_routine_count(&c->pack); }
unsigned tm_motion_routine_frame_ms(TmCore *c) { return tm_routine_frame_ms(&c->pack); }
unsigned tm_motion_bridge_count(TmCore *c) { return tm_bridge_count(&c->pack); }

TmMotion tm_motion_routine(TmCore *c, unsigned number)
{
    TmMotionV v = tm_routine(&c->pack, number);
    TmMotion m = {v.first, v.count, v.reverse, v.flip};
    return m;
}
TmMotion tm_motion_bridge(TmCore *c, unsigned number)
{
    TmMotionV v = tm_bridge(&c->pack, number);
    TmMotion m = {v.first, v.count, v.reverse, v.flip};
    return m;
}
TmMotion tm_motion_find(TmCore *c, int from, int to, int pose_count)
{
    TmMotionV v = tm_find(&c->pack, from, to, pose_count);
    TmMotion m = {v.first, v.count, v.reverse, v.flip};
    return m;
}

int tm_motion_prepare(TmCore *c, uint32_t index)
{
    TmMotionV one = {index, 1, FALSE, FALSE};
    return tm_do_prepare(c, one, 0);
}

int tm_motion_paint(TmCore *c, uint32_t index, int mirrored, uint32_t *argb_out,
                    int out_w, int out_h)
{
    TmMotionV one = {index, 1, FALSE, mirrored != 0};
    if (!c->pack.loaded) return 0;
    if ((out_w && out_w != c->pack.width) || (out_h && out_h != c->pack.height)) return 0;
    return tm_do_paint(c, one, 0, (DWORD *)argb_out) ? 1 : 0;
}

void tm_motion_size(TmCore *c, int *w, int *h)
{
    if (w) *w = c->pack.loaded ? c->pack.width : 0;
    if (h) *h = c->pack.loaded ? c->pack.height : 0;
}


int tm_core_pose_key(TmCore *c, int pose)
{
    return pose_key_for(c, pose);
}

void tm_core_prepare_cue(TmCore *c, const TmCue *tcue)
{
    PoseCue cue;
    cue.pose = tcue->pose;
    cue.duration = tcue->duration;
    cue.next = tcue->next;
    cue.phase = tcue->phase;
    cue.routine = tcue->routine;
    tm_prepare_next(c, cue);
}


/* ---- initialization shared by init/load ---- */
static void tm_start_life(TmCore *c, DWORD now)
{
    unsigned i;
    c->work.left = 0; c->work.top = 0; c->work.right = 1920; c->work.bottom = 1080;
    tm_get_work(c, &c->work);
    c->screen = c->work;
    if (c->platform.screen_bounds) {
        TmRect s;
        c->platform.screen_bounds(c->platform.user, &s);
        c->screen.left = s.left; c->screen.top = s.top; c->screen.right = s.right; c->screen.bottom = s.bottom;
    }
    c->born = now;
    ZeroMemory(&c->idle_motion, sizeof(c->idle_motion));
    c->last_activity = now;
    c->reaction = REACT_NONE;
    c->command_pose = 0;
    c->last_yawn = now - 90000;
    init_mood(c, now);
    c->pet_motion.face_right = FALSE;
    c->pet_motion.last_frame = now;
    wait_to_roam(c, now, 2500);
    c->pulse = now - 300;
    c->last_hint = now - 400;
    if (!c->pet_motion.seed) c->pet_motion.seed = 1;
    /* default anchor: bottom-right of the work area, like the Windows default */
    c->anchor.x = c->work.right - c->sprite.size.cx - tm_px(c, 27);
    c->anchor.y = c->work.bottom - tm_layout_height(c) - tm_px(c, 25);
    tm_clamp_anchor(c);
    c->home = c->anchor;
    c->pet_at = c->anchor;
    for (i = 0; i < SECRETARY_EXTRA_SHEETS; ++i) (void)i;
    c->initialized = 1;
}

/* Ensure a lazy init at the first tick. */
static void tm_ensure_started(TmCore *c)
{
    if (!c->initialized) tm_start_life(c, tm_now(c));
}

/* The work area and desktop as the platform reports them now. They were read only at start, so after a display
   change (sleep, a new resolution or scale, a monitor added or removed, a phone turned) she roamed the old area
   and could walk off the screen for good (Kim 2026-12-02: "aimon goes off screen and never return"). */
static void tm_refresh_bounds(TmCore *c, DWORD now)
{
    RECT w, s;
    tm_get_work(c, &w);
    if (w.right <= w.left || w.bottom <= w.top) return;
    s = w;
    if (c->platform.screen_bounds) {
        TmRect b;
        c->platform.screen_bounds(c->platform.user, &b);
        if (b.right > b.left && b.bottom > b.top) {
            s.left = b.left; s.top = b.top; s.right = b.right; s.bottom = b.bottom;
        }
    }
    c->screen = s;
    if (w.left == c->work.left && w.top == c->work.top && w.right == c->work.right && w.bottom == c->work.bottom)
        return;
    c->work = w;
    /* a teleport and a held pet place her themselves; both end with a clamp */
    if (c->gone || c->teleport || c->pressed || c->dragging) return;
    if (c->pet_motion.state == PET_WALK) wait_to_roam(c, now, 1500);   /* its goal may lie outside now */
    tm_clamp_anchor(c);
    c->home = c->pet_at = c->walk_at = c->anchor;
    c->walk_x = c->anchor.x;
    c->walk_y = c->anchor.y;
}

/* ---- per-refresh tick ---- */

/* ==========================================================================
 * Species mode (docs/SPECIES.md 8). The brain above decides what she does (states, walks, reactions, holds,
 * presence); this picks the picture from a form's clips (assets/species/<line>/pack/<form>.clips + .vtm, written by
 * tools/aimon_pack_species.py). She moves between hub poses only through drawn transition clips (the shortest path
 * over the clips' from/to hubs), plays an activity clip once per brain state, and loops the hub's breathing between.
 * ========================================================================== */
enum { HUB_STAND, HUB_SIT, HUB_LIE, HUB_HANG, HUB_READY, HUB_WALK, HUB_COUNT };
#define SP_MAX_CLIPS 96
#define SP_MAX_MS 4096

typedef struct { char id[24]; int loop, from, to; unsigned first, count, ms_at, total; } SpClip;

struct TmSpecies {
    SpClip clip[SP_MAX_CLIPS];
    int clips;
    unsigned short ms[SP_MAX_MS];
    int ms_used;
    int canvas_w, canvas_h, pivot_x, pivot_y, body, hold_x, hold_y, scale;
    int cur, hub, shown_mirror, cur_mirror;
    DWORD cur_start;
    unsigned act_key, done_key, last_frame;
    int loops;
    int walk_gait;               /* the walk or run cycle follows the distance walked (sp_elapsed) */
    double walk_d0;              /* pet_motion.traveled when that cycle started */
    int finishing;               /* leaving a walk or run cycle off its seam: it plays on to the seam first */
    int finish_cycles;           /* the cycle count when finishing started */
    int idle;                    /* the standing loop: idle_breath, or egg_idle for an egg */
    int egg;                     /* an egg (stage 0): stays where it is, rocks, wobbles when tapped (docs/ANIMATION.md 1) */
    int loop_seen;               /* the loop's cycles counted so far: a new one means it is back on its seam */
    DWORD next_extra;            /* the next blink (or look about, an egg's wobble) while she stands idle */
    int egg_holds;               /* wobbles an egg has played while held: each held wobble is a new activity */
    int wake_meets;              /* the drawn stir's last drawing meets the get-up's first: 1, 0, -1 = not measured */
    int posed_from, posed_to;    /* the last change of hub (a transition clip's ends) and when it ended */
    DWORD posed_at;
    /* a drawn gesture the brain asked for (sp_request: pointer play, an arrival, a landing, a stir; 5.6) */
    int req;                     /* its clip, -1 none */
    unsigned req_key, req_serial;
    DWORD req_at, req_until;     /* due from req_at; dropped when it has not started by req_until */
    int req_follow;              /* a behaviour to go on with afterwards + 1 (idle_then's follow), 0 none */
    DWORD last_req[SP_MAX_CLIPS];/* when each clip was last asked for: no back-to-back repeats */
};

static int sp_hub(const char *s)
{
    static const char *const names[HUB_COUNT] = {"stand", "sit", "lie", "hang", "ready", "walk"};
    int i;
    for (i = 0; i < HUB_COUNT; ++i) if (!strcmp(s, names[i])) return i;
    return -1;
}

static int sp_find(const struct TmSpecies *s, const char *id)
{
    int i;
    for (i = 0; i < s->clips; ++i) if (!strcmp(s->clip[i].id, id)) return i;
    return -1;
}

/* Reads the clip table; the motion pack must be loaded first (frame ranges are checked against it). */
int tm_core_load_species(TmCore *c, const char *text, size_t len)
{
    struct TmSpecies *s;
    char *buf, *line, *next;
    int ok = 0;
    if (!c || !text || !len || len > 1 << 20) return 0;
    s = (struct TmSpecies *)calloc(1, sizeof(*s));
    buf = (char *)malloc(len + 1);
    if (!s || !buf) { free(s); free(buf); return 0; }
    memcpy(buf, text, len);
    buf[len] = 0;
    for (line = buf; line && *line; line = next) {
        char word[16] = {0};
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (sscanf(line, "%15s", word) != 1) continue;
        if (!strcmp(word, "AIMONCLIPS")) ok = 1;
        else if (!strcmp(word, "form")) {
            char id[32];
            sscanf(line, "form %31s canvas %d %d pivot %d %d body %d hold %d %d scale %d", id, &s->canvas_w, &s->canvas_h,
                   &s->pivot_x, &s->pivot_y, &s->body, &s->hold_x, &s->hold_y, &s->scale);
        } else if (!strcmp(word, "clip") && s->clips < SP_MAX_CLIPS) {
            SpClip *k = &s->clip[s->clips];
            char from[16], to[16];
            int used = 0;
            unsigned i;
            const char *p;
            if (sscanf(line, "clip %23s %d %15s %15s %u %u%n", k->id, &k->loop, from, to, &k->first, &k->count, &used) < 6)
                continue;
            k->from = sp_hub(from);
            k->to = sp_hub(to);
            if (k->from < 0 || k->to < 0 || !k->count || s->ms_used + (int)k->count > SP_MAX_MS) continue;
            if (c->pack.loaded && k->first + k->count > c->pack.header->frames) continue;
            k->ms_at = (unsigned)s->ms_used;
            k->total = 0;
            for (i = 0, p = line + used; i < k->count; ++i) {
                char *end;
                long ms = strtol(p, &end, 10);
                if (end == p || ms <= 0 || ms > 60000) break;
                s->ms[s->ms_used + i] = (unsigned short)ms;
                k->total += (unsigned)ms;
                p = end;
            }
            if (i < k->count) continue;
            s->ms_used += (int)k->count;
            ++s->clips;
        }
    }
    free(buf);
    s->idle = sp_find(s, "idle_breath");
    if (s->idle < 0 && (s->idle = sp_find(s, "egg_idle")) >= 0) s->egg = 1;
    if (!ok || s->idle < 0 || s->canvas_w <= 0) { free(s); return 0; }
    s->cur = s->idle;
    s->hub = HUB_STAND;
    s->req = -1;
    s->wake_meets = -1;
    s->posed_from = s->posed_to = -1;
    s->cur_start = tm_animation_now(c);
    s->shown_mirror = s->cur_mirror = c->pet_motion.face_right;
    free(c->species);
    c->species = s;
    /* the brain's whole repertoire: what it would hold back for missing cat sheets the clips cover */
    {
        unsigned i;
        for (i = 0; i < SECRETARY_EXTRA_SHEETS; ++i) c->extra_ready[i] = 1;
        for (i = 0; i < 1 + SECRETARY_EXTRA_SHEETS; ++i) c->tailmon_art[i] = 1;
        c->bundled_accents = 1;
        c->species_egg = s->egg;
        if (s->egg) c->extra_ready[SECRETARY_MOVEMENT] = 0;   /* an egg never roams: no walks, no hops */
    }
    return 1;
}

int tm_core_species_info(TmCore *c, int *canvas_w, int *canvas_h, int *pivot_x, int *pivot_y, int *hold_x, int *hold_y)
{
    struct TmSpecies *s = c ? c->species : NULL;
    if (!s) return 0;
    if (canvas_w) *canvas_w = s->canvas_w;
    if (canvas_h) *canvas_h = s->canvas_h;
    if (pivot_x) *pivot_x = s->pivot_x;
    if (pivot_y) *pivot_y = s->pivot_y;
    if (hold_x) *hold_x = s->hold_x;
    if (hold_y) *hold_y = s->hold_y;
    return 1;
}

/* The first clip on the shortest path of transitions from hub `from` to hub `to`, or -1. */
static int sp_path_first(const struct TmSpecies *s, int from, int to)
{
    int prev[HUB_COUNT], via[HUB_COUNT], queue[HUB_COUNT], head = 0, tail = 0, i, h;
    for (i = 0; i < HUB_COUNT; ++i) prev[i] = -2;
    prev[from] = -1;
    queue[tail++] = from;
    while (head < tail) {
        h = queue[head++];
        if (h == to) break;
        for (i = 0; i < s->clips; ++i) {
            const SpClip *k = &s->clip[i];
            if (k->loop || k->from != h || k->to == h || prev[k->to] != -2) continue;
            /* The battle stance is not a way through the day: a form with battle clips (Dambi) went stand -> ready ->
               lie (battle_enter, faint) to sleep, because that path ties with sit_down -> lie_down and its clips come
               first in the table. Only a path to or from the stance itself uses it. */
            if (k->to == HUB_READY && to != HUB_READY && from != HUB_READY) continue;
            prev[k->to] = h;
            via[k->to] = i;
            queue[tail++] = k->to;
        }
    }
    if (prev[to] == -2 || to == from) return -1;
    for (h = to; prev[h] != from; h = prev[h]) {}
    return via[h];
}

static int sp_loop_for(const struct TmSpecies *s, int hub, int fast)
{
    static const char *const loops[HUB_COUNT] = {"idle_breath", "idle_sit", "sleep_loop", "hang_loop", "battle_idle", "walk"};
    int k = hub == HUB_WALK && fast ? sp_find(s, "run") : -1;
    if (k < 0) k = sp_find(s, loops[hub]);
    if (k < 0) k = s->idle;   /* a pose the form has no drawings for (an egg has only its standing loop) */
    return k;
}

/* ---- the brain in step with the drawings (docs/ANIMATION.md 5.6) ---- */

/* The drawn gesture that stands for one of the brain's Tailmon routines (the forms have no routine sheets, so before
   2026-12-06 every pointer game, arrival sniff, wash after a landing and sleepy paw was invisible on them): its clip
   name, or NULL. react_tap and wave fall back to the happy hop on a form without them. */
static const char *sp_routine_name(unsigned routine)
{
    switch (routine) {
    case RT_HEAD_TILT: case RT_EAR_RADAR: case RT_NOSE_SNIFF: case RT_STARGAZE: case RT_TAIL_WINDMILL:
    case RT_CHATTER: case RT_STALK_WIGGLE:
        return "look_around";                              /* orient and watch */
    case RT_AIR_SWAT: case RT_GIGGLE: case RT_HAPPY_HOP: case RT_PEEKABOO: case RT_PLAY_BOW: case RT_POUNCE:
    case RT_TAIL_CHASE: case RT_CHEEK_RUB:
        return "happy";                                    /* play and greet */
    case RT_EAR_SCRATCH: case RT_FACE_WASH: return "groom";
    case RT_BACKWARD_STRETCH: case RT_STRETCH_ONE_PAW: return "stretch";
    case RT_STARTLE: return "react_tap";
    case RT_PAW_WAVE: return "wave";
    case RT_WINK: return "blink";
    case RT_SLEEP_PAW: return "sleep_shift";
    default: return NULL;                                  /* knead, tumble, belly, twirl, tail wrap, ...: none drawn */
    }
}

/* a one-shot clip by name with the tap and wave fallbacks, -1 when the form has none */
static int sp_gesture(const struct TmSpecies *s, const char *name)
{
    int k = name ? sp_find(s, name) : -1;
    if (k < 0 && name && (!strcmp(name, "react_tap") || !strcmp(name, "wave"))) k = sp_find(s, "happy");
    return k >= 0 && !s->clip[k].loop ? k : -1;
}

static int sp_routine_clip(const TmCore *c, unsigned routine)
{
    const struct TmSpecies *s = c->species;
    return s && !s->egg ? sp_gesture(s, sp_routine_name(routine)) : -1;
}

static BOOL sp_routine_ready(TmCore *c, unsigned routine) { return sp_routine_clip(c, routine) >= 0; }

/* How soon the same gesture may be asked for again: a hop or a wash every few seconds reads as a tic. */
static DWORD sp_cooldown(const char *id)
{
    if (!strcmp(id, "happy") || !strcmp(id, "wave")) return 45000;
    if (!strcmp(id, "groom") || !strcmp(id, "stretch")) return 30000;
    if (!strcmp(id, "look_around")) return 15000;
    if (!strcmp(id, "react_tap")) return 8000;
    return 3000;   /* blink, sleep_shift */
}

/* The brain asks for a drawn gesture in place of a routine (plan_routine, idle_then): it plays once she is waiting
   (or, for a stir, where she lies) from `delay` on, and is dropped if it has not started 6 s later. */
/* The hub she has just taken: a sit, stand-up, lie-down or get-up on screen, or one that ended under 1.5 s ago; else
   -1. The brain does not undo it at once (a sit-and-rise reads as a twitch: the playback check's bounce). */
static int sp_fresh_hub(const struct TmSpecies *s, DWORD now)
{
    const SpClip *k = &s->clip[s->cur];
    if (k->from != k->to && k->from != HUB_WALK && k->to != HUB_WALK && k->from != HUB_HANG) return k->to;
    if (s->posed_to >= 0 && now - s->posed_at < 1500) return s->posed_to;
    return -1;
}

/* a drawn gesture state whose clip starts at another hub than the one she has just taken */
static BOOL sp_undoes_pose(TmCore *c, DWORD now, int state)
{
    struct TmSpecies *s = c->species;
    const char *name = state == PET_YAWN ? "yawn" : state == PET_GROOM ? "groom" : state == PET_LOOK ? "look_around" :
                       state == PET_STRETCH ? "stretch" : NULL;
    int k = name && s && !s->egg ? sp_find(s, name) : -1, h;
    if (k < 0) return FALSE;
    h = sp_fresh_hub(s, now);
    return h >= 0 && s->clip[k].from != h;
}

static BOOL sp_request(TmCore *c, DWORD now, unsigned routine, DWORD delay, int follow)
{
    struct TmSpecies *s = c->species;
    int k = sp_routine_clip(c, routine), h;
    if (k < 0 || s->req >= 0) return FALSE;
    if ((h = sp_fresh_hub(s, now)) >= 0 && s->clip[k].from != h) return FALSE;   /* not undoing a fresh pose */
    if (s->last_req[k] && now - s->last_req[k] < sp_cooldown(s->clip[k].id)) return FALSE;
    s->req = k;
    s->req_key = 0x10000000u | (++s->req_serial & 0x0FFFFFFFu);
    s->req_at = now + delay;
    s->req_until = s->req_at + 6000;
    s->req_follow = follow >= 0 ? follow + 1 : 0;
    s->last_req[k] = now ? now : 1;
    routine_started(c, routine);
    return TRUE;
}

static BOOL sp_busy(TmCore *c, DWORD now)
{
    struct TmSpecies *s = c->species;
    if (!s || s->req < 0) return FALSE;
    if ((LONG)(now - s->req_until) > 15000) { s->req = -1; return FALSE; }   /* never stuck (the picture not ticking) */
    return TRUE;
}

static void sp_cancel(TmCore *c) { if (c->species) c->species->req = -1; }

/* the gesture has played (or could not): a follow-up the routine led into, else a short settle (rule 6) */
static void sp_request_done(TmCore *c, struct TmSpecies *s, DWORD now, int played)
{
    int follow = s->req_follow, k = s->req;
    s->req = -1;
    s->req_follow = 0;
    if (c->pet_motion.state != PET_WAIT) return;
    if (played && k >= 0) {
        /* it counts as that behaviour (the picker damps a repeat: a wash, she stood up, and sat down to wash again),
           and after a seated one she stays seated for the rest of the wait (she stood up from a wash and sat
           straight back down to yawn) */
        const char *id = s->clip[k].id;
        if (!strcmp(id, "groom")) c->last_behaviour = DO_GROOM;
        else if (!strcmp(id, "look_around")) c->last_behaviour = DO_LOOK;
        else if (!strcmp(id, "stretch")) c->last_behaviour = DO_STRETCH;
        if (s->clip[k].to == HUB_SIT) c->sp_sit = TRUE;
        else if (s->clip[k].to != HUB_SIT) c->sp_sit = FALSE;   /* up for it (a startle), she stays up */
    }
    if (played && follow) {
        c->planned_behaviour = follow - 1;
        c->pet_motion.next = now + 300 + random_below(c, 500);
    } else if ((LONG)(c->pet_motion.next - (now + 700)) < 0) {
        c->pet_motion.next = now + 700;
    }
}

/* How long from now until the picture stands at hub `to`: the rest of a one-shot clip on screen, then the drawn
   transitions on the way (sp_path_first). */
static DWORD sp_lead_ms(TmCore *c, int to)
{
    struct TmSpecies *s = c->species;
    const SpClip *k = &s->clip[s->cur];
    DWORD now = tm_animation_now(c), t = 0, el = now - s->cur_start;
    int hub = s->hub, guard;
    if (!k->loop) {
        t = el < k->total ? k->total - el : 0;
        hub = k->to;
    }
    for (guard = 0; guard < HUB_COUNT && hub != to; ++guard) {
        int n = sp_path_first(s, hub, to);
        if (n < 0) break;
        t += s->clip[n].total;
        hub = s->clip[n].to;
    }
    return t;
}

/* The opaque box of a pack drawing (alpha >= 128) in *w x *h; FALSE if it cannot be painted. */
static BOOL sp_drawing_box(TmCore *c, unsigned index, DWORD *px, int *w, int *h)
{
    TmMotionV one = {index, 1, FALSE, FALSE};
    int x, y, W = c->pack.width, H = c->pack.height, l = W, r = -1, t = H, b = -1;
    if (!tm_do_paint(c, one, 0, px)) return FALSE;
    for (y = 0; y < H; ++y)
        for (x = 0; x < W; ++x)
            if ((px[y * W + x] >> 24) >= 128) {
                if (x < l) l = x;
                if (x > r) r = x;
                if (y < t) t = y;
                if (y > b) b = y;
            }
    *w = r - l + 1;
    *h = b - t + 1;
    return r >= l && b >= t;
}

/* Whether one drawing follows another without a visible pop: boxes within 3 % in width and height, the playback
   check's shape limit (tools/aimon_playback_check.py). 1 yes, 0 no, -1 cannot tell (no pack loaded). */
static int sp_drawings_meet(TmCore *c, unsigned a, unsigned b)
{
    DWORD *px;
    int wa, ha, wb, hb, ok;
    if (!c->pack.loaded || c->pack.width <= 0 || c->pack.height <= 0) return -1;
    px = (DWORD *)malloc((size_t)c->pack.width * c->pack.height * sizeof(DWORD));
    if (!px) return -1;
    ok = sp_drawing_box(c, a, px, &wa, &ha) && sp_drawing_box(c, b, px, &wb, &hb);
    free(px);
    if (!ok) return -1;
    return abs(wa - wb) * 100 <= 3 * (wa > wb ? wa : wb) && abs(ha - hb) * 100 <= 3 * (ha > hb ? ha : hb);
}

/* The drawn wake for waking up, or -1. In every form it is a stir that ends asleep; she gets up straight from it only
   where its last drawing meets the get-up's first (Nyamo's ends 3.6 % taller, a pop in the playback check, so she gets
   up from the sleeping loop instead). Measured once per clip table. */
static int sp_wake_clip(TmCore *c)
{
    struct TmSpecies *s = c->species;
    int k = sp_find(s, "wake"), up;
    if (k < 0) return -1;
    if (s->wake_meets < 0) {
        up = sp_path_first(s, HUB_LIE, HUB_SIT);
        if (up < 0) s->wake_meets = 1;
        else {
            int m = sp_drawings_meet(c, s->clip[k].first + s->clip[k].count - 1, s->clip[up].first);
            if (m < 0) return k;   /* no pack to measure: as drawn */
            s->wake_meets = m;
        }
    }
    return s->wake_meets ? k : -1;
}

/* The drawn length of a brain state from where she is now: the way to its hub, its clip, a short settle. The old
   Tailmon timings left her standing 0.8 s after a stretch, cut the get-up short, and kept the brain in PET_WAKE
   2.4 s after the drawn wake had ended, so she lay back down asleep before getting up. 0 = keep the old timing. */
static DWORD sp_state_ms(TmCore *c, int state)
{
    struct TmSpecies *s = c->species;
    const char *name = NULL;
    int to = HUB_STAND, k;
    DWORD settle = 400;
    if (!s || s->egg) return 0;
    switch (state) {
    case PET_WAKE:
        if (sp_wake_clip(c) < 0) return sp_lead_ms(c, HUB_LIE) + 300;   /* a beat, then up from the sleeping loop */
        name = "wake"; to = HUB_LIE; settle = 0; break;
    case PET_STRETCH: name = "stretch"; break;
    case PET_YAWN: name = "yawn"; to = HUB_SIT; break;
    case PET_GROOM: name = "groom"; to = HUB_SIT; break;
    case PET_LOOK: name = "look_around"; break;
    case PET_SETTLE: settle = 300; break;                  /* walk_stop is the settle */
    case PET_RISE: settle = 200; break;
    default: return 0;
    }
    k = name ? sp_find(s, name) : -1;
    return sp_lead_ms(c, to) + (k >= 0 ? s->clip[k].total : name ? 600 : 0) + settle;
}

/* Whether her walk is drawn yet: walk_start, a bridge or a cycle on screen. Until then the window stays (a form with
   no way to its walk sets off after 4 s anyway). */
static BOOL sp_walk_drawn(TmCore *c, DWORD now)
{
    const struct TmSpecies *s = c->species;
    const SpClip *k;
    if (!s || s->egg) return TRUE;
    k = &s->clip[s->cur];
    if (k->from == HUB_WALK || k->to == HUB_WALK) { c->walk_gate_since = 0; return TRUE; }
    if (!c->walk_gate_since) c->walk_gate_since = now | 1u;
    return now - c->walk_gate_since > 4000;
}

/* walk_start on screen: she is setting off */
static BOOL sp_starting_walk(const TmCore *c)
{
    const struct TmSpecies *s = c->species;
    return s && s->clip[s->cur].to == HUB_WALK && s->clip[s->cur].from != HUB_WALK;
}

/* seated now or sitting down (the hub she is at or the one the clip on screen ends at) */
static BOOL sp_seated(const struct TmSpecies *s)
{
    const SpClip *k = &s->clip[s->cur];
    return k->loop ? s->hub == HUB_SIT : k->to == HUB_SIT;
}

/* Whether a wait is spent sitting (Kim's cats sit a lot): a short wait keeps the pose she has; a longer one usually
   stays seated after a wash or a yawn, and otherwise sits now and then, more when she is sleepy, it rains or the
   computer has worn her out. Before 2026-12-06 she sat after every walk and stood up again 33 ms later. */
static BOOL sp_sit_wait(TmCore *c, DWORD delay)
{
    const struct TmSpecies *s = c->species;
    unsigned chance;
    if (!s || s->egg || sp_find(s, "idle_sit") < 0 || sp_path_first(s, HUB_STAND, HUB_SIT) < 0) return FALSE;
    /* a sit or a stand-up of the last 1.5 s is not undone: up from a rest, she sat straight back down */
    if (s->posed_from == HUB_SIT && s->posed_to == HUB_STAND && tm_animation_now(c) - s->posed_at < 1500) return FALSE;
    if (s->posed_from == HUB_STAND && s->posed_to == HUB_SIT && tm_animation_now(c) - s->posed_at < 1500) return TRUE;
    if (delay < 6000) return sp_seated(s);
    chance = sp_seated(s) ? 70 : 20 + (unsigned)(30 * sleepiness(c));
    if (c->weather == TM_WEATHER_RAIN) chance += 15;
    if (c->ambient & (TM_AMB_TIRED | TM_AMB_HUNGRY)) chance += 10;
    return random_below(c, 100) < chance;
}

/* A delivery's clip (tm_core_parcel): bag_on / bag_off, drawn for the form; a form without them hops happily instead
   (an egg wobbles), so the delivery works for every Aimon before its bag clips exist. */
static int sp_parcel_clip(const TmCore *c, const struct TmSpecies *s)
{
    int k = sp_find(s, c->parcel == 2 ? "bag_off" : "bag_on");
    if (k < 0 && !s->egg) k = sp_find(s, "happy");
    if (k < 0) k = sp_find(s, s->egg ? "egg_wobble" : "wave");
    return k;
}

/* she wears the bag: it went on here, or she came with it */
static int sp_wearing(const TmCore *c) { return c->parcel == 3 || (c->parcel == 1 && c->parcel_done); }

/* the bag leaves her free to move: she wears it in a form that has no drawing of it */
static int sp_bag_unseen(const TmCore *c) { return c->species && sp_wearing(c) && sp_find(c->species, "bag_on") < 0; }

static unsigned sp_parcel_key(const TmCore *c) { return 0x20000000u | ((unsigned)c->parcel << 27) | (c->parcel_started & 0x07FFFFFFu); }

/* What the brain wants: the hub to be at, and an activity clip to play there once (-1 none). */
/* A tap's answer: the drawn surprise, or the hop on a form without it (Porong showed nothing); the menu's (greeting,
   cheer) is the hop. Not the wave from a seated pose: cut in mid-breath, Dambi's wave starts 15 % wider than her
   sitting loop (the playback check, 2026-12-06). */
static int sp_reaction_clip(const TmCore *c, const struct TmSpecies *s)
{
    if (s->egg) return sp_find(s, "egg_wobble");
    return sp_gesture(s, c->reaction == REACT_CLICK ? "react_tap" : "happy");
}

static void sp_desire(TmCore *c, struct TmSpecies *s, DWORD now, int *hub, int *act, unsigned *key)
{
    *act = -1;
    *key = 0;
    if (c->dragging || (c->pressed && now - c->press_started >= 160)) {
        int wobble = s->egg ? sp_find(s, "egg_wobble") : -1;
        s->req = -1;   /* picked up: a gesture still waiting is dropped */
        if (wobble >= 0) {   /* an egg held wobbles the whole time (clips.json egg_wobble), one wobble after another */
            *hub = HUB_STAND;
            *act = wobble;
            *key = 0x50000000u ^ c->press_started ^ ((unsigned)s->egg_holds << 20);
            return;
        }
        *hub = HUB_HANG;
        return;
    }
    *hub = HUB_STAND;
    if (c->saying_goodbye) {   /* a normal quit: she waves */
        *act = sp_find(s, "wave");
        *hub = *act >= 0 ? s->clip[*act].from : HUB_STAND;
        *key = 0x40000000u;
        return;
    }
    if (c->parcel && !sp_bag_unseen(c)) {   /* the bag goes on, or comes off */
        s->req = -1;
        *act = sp_parcel_clip(c, s);
        *hub = *act >= 0 ? s->clip[*act].from : HUB_STAND;
        *key = sp_parcel_key(c);
        return;
    }
    if ((c->reaction == REACT_CLICK || c->reaction == REACT_MENU) && c->pet_motion.state == PET_WALK) {
        *hub = HUB_WALK;   /* tapped while walking: she brakes to the end of a stride first (advance_walk), then reacts */
        return;
    }
    if (c->reaction == REACT_CLICK || c->reaction == REACT_MENU) {
        *act = sp_reaction_clip(c, s);
        *key = 0x80000000u | (c->reaction_started & 0x7FFFFFFFu);
        /* tapped as she sat down: a third of a second of sitting first, then up for it (no sit-and-rise twitch) */
        if (*act >= 0 && s->clip[*act].from != s->hub && s->posed_to == s->hub && now - s->posed_at < 334 &&
            s->clip[s->cur].loop) {
            *act = -1;
            *hub = s->hub;
        }
        return;
    }
    *key = ((unsigned)c->pet_motion.state << 28) ^ (unsigned)c->pet_motion.started;
    switch (c->pet_motion.state) {
    case PET_WAIT: if (c->sp_sit) *hub = HUB_SIT; break;   /* a seated wait (sp_sit_wait) */
    case PET_WALK: *hub = HUB_WALK; break;
    /* the drawn turn ends mirrored: play it only when she faces the other way on screen than the brain wants
       (a turn played anyway was snapped back to the brain's facing by the next clip) */
    case PET_TURN: if (s->shown_mirror != c->pet_motion.face_right) *act = sp_find(s, "turn"); break;
    case PET_SETTLE: *hub = HUB_STAND; break;   /* walk_stop is the settle: no sit that stands up at once */
    case PET_REST: *hub = HUB_LIE; break;
    case PET_NAP: *hub = HUB_LIE; break;
    case PET_WAKE:   /* once the drawn wake has played she goes on getting up, never back to the sleeping loop */
        if (*key == s->done_key) *hub = HUB_SIT;
        else { *hub = HUB_LIE; *act = sp_wake_clip(c); }
        break;
    case PET_RISE: *hub = HUB_STAND; break;
    case PET_STRETCH: *act = sp_find(s, "stretch"); break;
    case PET_YAWN: *hub = HUB_SIT; *act = sp_find(s, "yawn"); break;
    case PET_GROOM: *hub = HUB_SIT; *act = sp_find(s, "groom"); break;
    case PET_LOOK: *act = sp_find(s, "look_around"); break;
    default: break;
    }
    /* a gesture the brain asked for (sp_request): while she waits, or a stir where she lies asleep */
    if (*act < 0 && s->req >= 0 && (LONG)(now - s->req_at) >= 0 &&
        (c->pet_motion.state == PET_WAIT || s->clip[s->req].from == *hub)) {
        *act = s->req;
        *key = s->req_key;
    }
    if (*act >= 0 && s->clip[*act].from != *hub) *hub = s->clip[*act].from;
}

static void sp_start(TmCore *c, struct TmSpecies *s, int clip, DWORD now)
{
    int turning = !strcmp(s->clip[clip].id, "turn");
    s->cur = clip;
    s->cur_start = now;
    /* A walk or run cycle is played by distance while the brain walks: at the walk's cruise speed it runs at the
       drawn timing, it slows down with her when she brakes, and it never steps on the spot once she stands. */
    s->walk_gait = s->clip[clip].loop && s->clip[clip].from == HUB_WALK && c->pet_motion.state == PET_WALK &&
                   c->pet_motion.cruise > 0;
    s->walk_d0 = c->pet_motion.traveled;
    s->finishing = 0;
    /* On screen her facing changes only through the drawn turn, which starts from the facing shown and ends as its
       mirror; every other clip keeps the facing shown (the picture code turns her at the standing hub when the brain
       wants the other way). */
    s->cur_mirror = s->shown_mirror;
    if (turning) s->shown_mirror = !s->shown_mirror;
    s->loops = 0;
    s->loop_seen = 0;
}

/* How far into the current clip she is, in ms of its timing. Time-based clips are sampled in the middle of the
   refresh: the pack puts drawing boundaries on the 60 Hz grid (tools/aimon_dense_motion.py), and sampling half a
   refresh later keeps timer jitter from moving a boundary (a drawing shown 0 or 2 refreshes instead of 1). */
static DWORD sp_elapsed(const TmCore *c, const struct TmSpecies *s, DWORD now)
{
    if (s->walk_gait && c->pet_motion.traveled >= s->walk_d0)
        return (DWORD)((c->pet_motion.traveled - s->walk_d0) * 1000.0 / c->pet_motion.cruise + 0.5);
    return now - s->cur_start + c->refresh_us / 2000u;
}

/* The brain's stop moved to where the walk cycle on screen ends: the nearest cycle end before `stop` that she can
   still brake for, else the next one. Outside species walking it is `stop` itself. */
static double sp_aligned_stop(TmCore *c, double stop)
{
    const struct TmSpecies *s = c->species;
    const SpClip *k;
    double cycle, n, end, braking;
    if (!s || !s->walk_gait || c->pet_motion.cruise <= 0) return stop;
    k = &s->clip[s->cur];
    if (!k->loop || !k->total) return stop;
    cycle = c->pet_motion.cruise * k->total / 1000.0;
    if (cycle < 1.0) return stop;
    n = floor((stop - s->walk_d0) / cycle + 1e-6);
    end = s->walk_d0 + n * cycle;
    braking = c->pet_motion.speed * c->pet_motion.speed / (2.0 * tm_px(c, c->pet_motion.fast ? 115 : 80));
    if (n < 1 || end < c->pet_motion.traveled + braking) end += cycle;
    return end;
}

/* frame (0-based in the clip) at `elapsed`; *ended when a one-shot clip has run out */
static unsigned sp_frame_at(const struct TmSpecies *s, const SpClip *k, DWORD elapsed, int *ended, int *cycles)
{
    unsigned i, t;
    *ended = 0;
    if (cycles) *cycles = 0;
    if (k->loop) {
        if (cycles) *cycles = (int)(elapsed / k->total);
        elapsed %= k->total;
    } else if (elapsed >= k->total) {
        *ended = 1;
        return k->count - 1;
    }
    for (i = 0, t = 0; i < k->count; ++i) {
        t += s->ms[k->ms_at + i];
        if (elapsed < t) return i;
    }
    return k->count - 1;
}

/* Whether the walking hub should show the run: a fast walk runs until, braking in the second half of the trip,
   she drops below 70 % of her cruise speed; then she slows into the walk cycle before she stops. */
static int sp_wants_run(const TmCore *c)
{
    const double v = c->pet_motion.speed, cruise = c->pet_motion.cruise;
    if (!c->pet_motion.fast) return 0;
    return !(c->pet_motion.state == PET_WALK && cruise > 0 && v < 0.7 * cruise &&
             c->pet_motion.traveled > 0.5 * c->pet_motion.distance);
}

/* The drawn bridge between the walk and run cycles: run_start before the run, run_stop after it. */
static int sp_bridge(const struct TmSpecies *s, int next)
{
    int run = sp_find(s, "run"), into = sp_find(s, "run_start"), out = sp_find(s, "run_stop");
    if (run < 0) return next;
    if (next == run && s->cur != run && s->cur != into && into >= 0) return into;
    if (s->cur == run && next != run && next != out && out >= 0) return out;
    return next;
}

static void tm_species_picture(TmCore *c, DWORD now, int pinned, TmFrame *out)
{
    struct TmSpecies *s = c->species;
    const SpClip *k;
    int hub, act, ended, cycles, next = -1, guard, close_cycle = 0;
    unsigned key, frame;

    out->frame2 = -1;
    out->dissolve = 0;
    out->mirrored2 = 0;
    if (pinned) {   /* hints freeze her on the drawing she shows */
        out->frame = s->last_frame;
        out->mirrored = s->cur_mirror;
        s->cur_start += 0;
        return;
    }
    /* wearing the bag: bag_on's last drawing for as long as it is on, whatever she did before (she came with it, or was
       carried about). The clip counts as just played, so taking the bag off starts from this very drawing. */
    if (sp_wearing(c) && !c->saying_goodbye && !c->dragging && !(c->pressed && now - c->press_started >= 160) &&
        (next = sp_find(s, "bag_on")) >= 0) {
        k = &s->clip[next];
        if (s->cur != next) sp_start(c, s, next, now);
        s->cur_start = now - k->total;
        s->hub = k->to;
        s->req = -1;
        c->pet_motion.face_right = s->shown_mirror;   /* and no turn (it has no bag) comes in between */
        s->last_frame = k->first + k->count - 1;
        out->frame = s->last_frame;
        out->mirrored = s->cur_mirror = s->shown_mirror;
        return;
    }
    sp_desire(c, s, now, &hub, &act, &key);
    /* picked up: straight into the lift, whatever she was doing */
    if (hub == HUB_HANG && s->hub != HUB_HANG && strcmp(s->clip[s->cur].id, "grab_start")) {
        int g = sp_find(s, "grab_start");
        if (g >= 0) { sp_start(c, s, g, now); s->hub = HUB_STAND; }
    }
    for (guard = 0; guard < 4; ++guard) {
        k = &s->clip[s->cur];
        frame = sp_frame_at(s, k, sp_elapsed(c, s, now), &ended, &cycles);
        if (k->loop) {
            /* A loop ends as soon as she should be elsewhere or do something. Standing idle she blinks every 3-9 s
               (a look about now and then; an egg wobbles), and asleep she stirs now and then: those start where the
               loop is back on its seam, so the gesture's first drawing (the hub's own) follows the loop's first, not a
               breath 1-2 % of her height away (5.6). */
            int idle_extra = -1, quiet = hub == s->hub && (act < 0 || key == s->done_key);
            int wrapped = cycles > s->loop_seen;
            if (wrapped) s->loop_seen = cycles;
            if (quiet && wrapped && hub == HUB_STAND && c->pet_motion.state == PET_WAIT &&
                (LONG)(now - s->next_extra) >= 0) {
                int blink = sp_find(s, "blink"), look = sp_find(s, "look_around");
                if (s->egg) idle_extra = sp_find(s, "egg_wobble");
                else idle_extra = blink >= 0 && (look < 0 || random_below(c, 6)) ? blink : look;
                /* a form without a blink looks about every 20-45 s, as often as before 2026-12-06 */
                s->next_extra = now + (s->egg ? 8000 + random_below(c, 12000) :
                                       blink >= 0 ? 3000 + random_below(c, 6000) : 20000 + random_below(c, 25000));
            }
            int wrong_way = s->hub == HUB_STAND && s->shown_mirror != c->pet_motion.face_right && sp_find(s, "turn") >= 0;
            /* walk <-> run: change gait only where the cycle on screen starts again, through the drawn bridge */
            int running = !strcmp(k->id, "run");
            int gait_change = s->hub == HUB_WALK && hub == HUB_WALK && k->from == HUB_WALK &&
                              (running || !strcmp(k->id, "walk")) && sp_wants_run(c) != running &&
                              sp_find(s, running ? "walk" : "run") >= 0;
            if (gait_change && !(frame == 0 && cycles >= 1)) break;
            /* Leaving the walking hub (she stopped): only where the cycle starts again, so the bridge starts from
               the cycle's first drawing. The stop is normally moved there (sp_aligned_stop); if she stopped
               anywhere else, the cycle plays on, on the clock, to its seam. A grab cuts in above, at once. */
            if (s->hub == HUB_WALK && hub != HUB_WALK && k->from == HUB_WALK && !(frame == 0 && cycles >= 1)) {
                if (!s->finishing) {
                    s->cur_start = now - sp_elapsed(c, s, now);
                    s->walk_gait = 0;
                    s->finishing = 1;
                    s->finish_cycles = cycles;
                }
                if (cycles <= s->finish_cycles) break;
            }
            /* The cycle's closing drawing (the pack's in-between from its last stride drawing into its first) can be
               missed by the sampling when she slows to a stop: show it once, or the bridge starts 3 % of her height
               away from the last stride drawing (Dambi, 1 stop in 66 of a 3-hour replay). */
            if (s->hub == HUB_WALK && hub != HUB_WALK && k->from == HUB_WALK && k->count > 1 &&
                s->last_frame != k->first + k->count - 1) {
                close_cycle = 1;
                break;
            }
            if (quiet && idle_extra < 0 && !wrong_way && !gait_change) {
                /* asleep she stirs about every half minute (one breath in six), calm in between */
                if (hub == HUB_LIE && c->pet_motion.state == PET_NAP && wrapped && random_below(c, 6) == 0 &&
                    (next = sp_find(s, "sleep_shift")) >= 0) { sp_start(c, s, next, now); continue; }
                break;
            }
            if (idle_extra >= 0) {
                sp_start(c, s, idle_extra, now);
                continue;
            }
        } else if (!ended) {
            break;
        } else {
            s->hub = k->to;
            if (k->from != k->to) { s->posed_from = k->from; s->posed_to = k->to; s->posed_at = now; }
            if (s->act_key && s->cur == act) s->done_key = key;
            if (s->egg && (c->dragging || c->pressed) && s->cur == act && !strcmp(k->id, "egg_wobble")) ++s->egg_holds;
            /* the bag's clip has played; putting it on holds its last drawing (the bag on her back) from here on */
            if (c->parcel && s->cur == act && key == s->done_key && key == sp_parcel_key(c)) {
                c->parcel_done = 1;
                if (c->parcel == 1) break;
            }
        }
        /* choose the next clip: a turn when she stands facing the other way than the brain wants, else the way to
           the hub, the activity, else the hub's loop */
        if (s->hub == HUB_STAND && s->shown_mirror != c->pet_motion.face_right && hub != HUB_HANG &&
            (next = sp_find(s, "turn")) >= 0) {
            if (act == next) s->act_key = key;
        } else if (s->hub != hub && (next = sp_path_first(s, s->hub, hub)) >= 0) {
        } else if (act >= 0 && key != s->done_key && s->clip[act].from == s->hub) {
            next = act;
            s->act_key = key;
        } else {
            next = sp_loop_for(s, s->hub, sp_wants_run(c));
            if (act >= 0 && key != s->done_key) {   /* unreachable activity: skip it */
                s->done_key = key;
                if (c->parcel && key == sp_parcel_key(c)) c->parcel_done = 1;   /* a delivery's clip counts as played */
            }
        }
        if (next < 0) break;
        next = sp_bridge(s, next);
        if (next == s->cur && s->clip[next].loop) break;
        sp_start(c, s, next, now);
    }
    /* a gesture the brain asked for has played (or could not be reached), or was never started in time */
    if (s->req >= 0) {
        if (s->done_key == s->req_key) sp_request_done(c, s, now, 1);
        else if (s->cur != s->req && (LONG)(now - s->req_until) >= 0) sp_request_done(c, s, now, 0);
    }
    k = &s->clip[s->cur];
    frame = sp_frame_at(s, k, sp_elapsed(c, s, now), &ended, &cycles);
    if (close_cycle) frame = k->count - 1;
    s->last_frame = k->first + frame;
    out->frame = s->last_frame;
    out->mirrored = s->cur_mirror;
}

static void tm_life_frame(TmCore *c, TmFrame *out)
{
    DWORD now;
    POINT pointer = {INT_MIN / 2, INT_MIN / 2};
    BOOL hints, pinned;
    PoseCue cue = HOLD(0, 0);
    int key;
    int have_pointer;

    ZeroMemory(out, sizeof(*out));
    out->frame2 = -1;
    tm_ensure_started(c);

    now = tm_now(c);
    tm_refresh_bounds(c, now);

    /* off screen and quiet until tm_core_arrive() */
    if (c->gone) {
        out->visible = 0;
        out->cue.pose = no_cue.pose; out->cue.duration = no_cue.duration; out->cue.next = no_cue.next; out->cue.phase = no_cue.phase; out->cue.routine = no_cue.routine;
        return;
    }
    hints = !c->teleport && tm_cb_hint(c) != 0;
    have_pointer = tm_cb_pointer(c, &pointer);
    if (!have_pointer) {
        pointer.x = INT_MIN / 2;
        pointer.y = INT_MIN / 2;
    }

    if (hints) c->last_hint = now;
    pinned = !c->teleport && !c->dragging && now - c->last_hint < 400 &&
             (hints || (LONG)(now - c->pulse) > (LONG)(now - c->last_hint));

    if (pinned) {
        DWORD paused = now - c->pet_motion.last_frame;
        c->pet_motion.last_frame = now;
        if (sleepy_state(c)) c->pending_command = 0;
        else if (!c->pending_command) c->pending_command = SECRETARY_HINT;
        if (!c->hint_animate || !c->animate) {
            if (paused < 1000) {
                c->pet_motion.started += paused;
                if (c->pet_motion.state == PET_NAP) c->pet_motion.twitch_at += paused;
                c->reaction_started += paused;
                c->command_started += paused;
            }
            /* frozen under hints: keep showing the current pose */
            out->visible = 1;
            out->pinned = 1;
            out->x = c->pet_at.x;
            out->y = c->pet_at.y;
            out->walk_at_x = c->anchor.x;
            out->walk_at_y = c->anchor.y;
            out->walk_x = c->walk_x;
            out->walk_y = c->walk_y;
            out->cue.pose = no_cue.pose; out->cue.duration = no_cue.duration; out->cue.next = no_cue.next; out->cue.phase = no_cue.phase; out->cue.routine = no_cue.routine;
            out->frame = 0;
            out->state = c->pet_motion.state;
            return;
        }
    } else if (!c->saying_goodbye && !c->teleport && (!c->parcel || sp_bag_unseen(c))) {   /* she stands for the bag */
        receive_command(c, now);
        advance_pet(c, now, pointer);
    }
    tm_drop_step(c, now);

    out->visible = 1;
    out->pinned = pinned;
    out->x = c->pet_at.x;
    out->y = c->pet_at.y;
    out->walk_at_x = c->anchor.x;
    out->walk_at_y = c->anchor.y;
    out->walk_x = c->walk_x;
    out->walk_y = c->walk_y;

    cue = pinned && !c->hint_sleeping ? hint_pose(c, now) : animated_pose(c, now);
    if (c->touch_slop && c->grab_playing) {
        tm_touch_lift(c, now);
        out->x = c->pet_at.x;
        out->y = c->pet_at.y;
        out->walk_at_x = c->anchor.x;
        out->walk_at_y = c->anchor.y;
    }
    key = pose_key_for(c, cue.pose);
    out->cue.pose = cue.pose;
    out->cue.duration = cue.duration;
    out->cue.next = cue.next;
    out->cue.phase = cue.phase;
    out->cue.routine = cue.routine;
    out->key = key;
    out->state = c->pet_motion.state;
    if (c->species) {
        tm_species_picture(c, now, pinned && !c->hint_sleeping, out);
        return;
    }
    tm_select_picture(c, cue, key, out);
    tm_prepare_next(c, cue);
}

void tm_core_view(TmCore *c, TmView *v)
{
    ZeroMemory(v, sizeof(*v));
    v->state = c->pet_motion.state;
    v->anchor_x = c->anchor.x; v->anchor_y = c->anchor.y;
    v->walk_at_x = c->walk_at.x; v->walk_at_y = c->walk_at.y;
    v->walk_x = c->walk_x; v->walk_y = c->walk_y;
    v->idle_routine = c->idle_motion.routine;
    v->idle_bridge = c->idle_motion.bridge;
    v->face_right = c->pet_motion.face_right;
    v->walk_left = c->pet_motion.left;
    v->loaf_groom = c->pet_motion.loaf_groom;
    v->paw_shift = c->pet_motion.paw_shift;
    v->reaction = c->reaction; v->command_pose = c->command_pose;
    v->hint_waiting = c->hint_waiting; v->hint_sleeping = c->hint_sleeping;
    v->hint_animate = c->hint_animate;
    v->hint_hit_x = c->hint_hit.x; v->hint_hit_y = c->hint_hit.y;
    v->born = c->born; v->pulse = c->pulse; v->last_hint = c->last_hint;
    v->last_yawn = c->last_yawn; v->last_activity = c->last_activity;
    v->command_started = c->command_started; v->reaction_started = c->reaction_started;
    v->attention_started = c->attention_started;
    v->saying_goodbye = c->saying_goodbye;
    v->pressed = c->pressed; v->dragging = c->dragging; v->moved = c->moved;
}

/* ---- events ---- */

void tm_core_command(TmCore *c, int command, uint32_t posted_tick)
{
    (void)posted_tick;
    tm_post_command(c, command);
}

void tm_core_set_neighbors(TmCore *c, int mask)
{
    c->neighbors = mask & 3;
}

int tm_core_take_cross(TmCore *c)
{
    int dir = c->cross_dir;
    c->cross_dir = 0;
    return dir;
}

void tm_core_user_away(TmCore *c, int away)
{
    DWORD now = tm_animation_now(c);
    if (!away == !c->away) return;
    c->away = away ? TRUE : FALSE;
    if (away) {
        c->greet = FALSE;
        if (c->pet_motion.state == PET_WAIT) c->pet_motion.next = now;   // choose at once (a nap, see pick_behaviour)
    } else {
        c->greet = TRUE;
        c->greet_until = now + 20000;
        c->last_activity = now;
    }
}

void tm_core_user_back(TmCore *c, uint32_t away_ms)
{
    DWORD now = tm_animation_now(c);
    if (away_ms < 30000) return;   // a glance away: no greeting
    if (away_ms >= 120000 && c->pet_motion.state != PET_NAP && !c->saying_goodbye) {
        // she slept while the host did not tick: in deep sleep already (the lying-down clip is over)
        start_nap(c, now, FALSE);
        c->pet_motion.started = now - c->pet_motion.clip_ms - 1000;
    }
    c->away = TRUE;
    tm_core_user_away(c, 0);
}

int tm_core_sleeping(const TmCore *c)
{
    return c && (c->pet_motion.state == PET_NAP || c->pet_motion.state == PET_REST);
}

void tm_core_react(TmCore *c, int reaction)
{
    react(c, reaction);
}

void tm_core_press(TmCore *c, int32_t x, int32_t y, int routed)
{
    c->press.x = x;
    c->press.y = y;
    c->pressed = TRUE;
    c->routed_press = routed != 0;
    c->last_activity = c->press_started = tm_animation_now(c);
    c->grab_playing = FALSE;
    c->press_at = c->pet_at;
    c->finger.x = x;
    c->finger.y = y;
}

/* Let go where she does not fit: from where she was dropped to the clamped spot over TM_DROP_MS (smoothstep), while
   her landing plays. Before 2026-12-06 the window snapped there at once (15 px at a screen edge in the playback
   check; the height of the overlap over a taskbar). A new press ends it where she is. */
#define TM_DROP_MS 200
static void tm_drop_step(TmCore *c, DWORD now)
{
    double k;
    if (!c->dropping) return;
    if (c->pressed || c->dragging || c->gone || c->teleport) { c->dropping = FALSE; return; }
    k = (double)(now - c->drop_at) / TM_DROP_MS;
    if (k >= 1.0) {
        c->dropping = FALSE;
        k = 1.0;
    }
    k = k * k * (3.0 - 2.0 * k);
    c->anchor.x = c->drop_from.x + (LONG)lround((c->drop_to.x - c->drop_from.x) * k);
    c->anchor.y = c->drop_from.y + (LONG)lround((c->drop_to.y - c->drop_from.y) * k);
    c->pet_at = c->walk_at = c->anchor;
    c->walk_x = c->anchor.x;
    c->walk_y = c->anchor.y;
}

/* Where a held pet hangs from a finger: the scruff, centred, a fifth down from her top. */
static POINT tm_touch_hold(TmCore *c)
{
    int height = c->atlas && c->animate ? c->sprite.size.cy : tm_layout_height(c);
    POINT at;
    at.x = c->finger.x - c->sprite.size.cx / 2;
    at.y = c->finger.y - height / 5;
    at.x = clamp(at.x, c->screen.left, c->screen.right - c->sprite.size.cx);
    at.y = clamp(at.y, c->screen.top, c->screen.bottom - height);
    return at;
}

/* Touch lift, once per tick while held: ease from where the press found her to hanging from
   the finger over 180 ms (smoothstep), then follow the finger there. */
static void tm_touch_lift(TmCore *c, DWORD now)
{
    POINT base, hold;
    double k;
    int height;
    if (!c->touch_slop || !c->pressed || !c->grab_playing) return;
    height = c->atlas && c->animate ? c->sprite.size.cy : tm_layout_height(c);
    k = (double)(now - c->grab_started) / 180.0;
    if (k > 1.0) k = 1.0;
    k = k * k * (3.0 - 2.0 * k);
    base.x = c->press_at.x + c->finger.x - c->press.x;
    base.y = c->press_at.y + c->finger.y - c->press.y;
    hold = tm_touch_hold(c);
    c->anchor.x = base.x + (LONG)lround((hold.x - base.x) * k);
    c->anchor.y = base.y + (LONG)lround((hold.y - base.y) * k);
    c->anchor.x = clamp(c->anchor.x, c->screen.left, c->screen.right - c->sprite.size.cx);
    c->anchor.y = clamp(c->anchor.y, c->screen.top, c->screen.bottom - height);
    c->pet_at = c->anchor;
}

void tm_core_set_touch(TmCore *c, int32_t slop_px)
{
    c->touch_slop = slop_px > 0 ? slop_px : 0;
}

void tm_core_drag(TmCore *c, int32_t x, int32_t y)
{
    int32_t slop = c->touch_slop ? c->touch_slop : tm_px(c, 5);
    c->finger.x = x;
    c->finger.y = y;
    if (c->touch_slop) {   /* the lift places her (tm_touch_lift, every tick) */
        if (!c->dragging && (abs(x - (int)c->press.x) >= slop || abs(y - (int)c->press.y) >= slop)) {
            c->dragging = TRUE;
            c->reaction = REACT_NONE;
            c->command_pose = 0;
        }
        return;
    }
    if (!c->dragging && (abs(x - (int)c->press.x) >= slop ||
                         abs(y - (int)c->press.y) >= slop)) {
        c->dragging = TRUE;
        c->reaction = REACT_NONE;
        c->command_pose = 0;
    }
    if (c->dragging) {
        int height = c->atlas && c->animate ? c->sprite.size.cy : tm_layout_height(c);
        c->anchor.x = c->press_at.x + x - c->press.x;
        c->anchor.y = c->press_at.y + y - c->press.y;
        c->anchor.x = clamp(c->anchor.x, c->screen.left, c->screen.right - c->sprite.size.cx);
        c->anchor.y = clamp(c->anchor.y, c->screen.top, c->screen.bottom - height);
    }
}

int tm_core_release(TmCore *c, int32_t x, int32_t y)
{
    if (!c->pressed) return 0;
    tm_core_drag(c, x, y);
    if (c->touch_slop && c->grab_playing && !c->dragging) {
        /* lifted and put down on the spot: counts as being carried */
        c->dragging = TRUE;
    }
    c->pressed = c->routed_press = FALSE;
    if (c->dragging) {
        POINT dropped = c->anchor;
        c->dragging = FALSE;
        tm_clamp_anchor(c);
        c->moved = TRUE;
        c->home = c->anchor;
        if (dropped.x != c->anchor.x || dropped.y != c->anchor.y) {   /* she hops back inside (tm_drop_step) */
            c->dropping = TRUE;
            c->drop_from = dropped;
            c->drop_to = c->anchor;
            c->drop_at = tm_animation_now(c);
            c->anchor = c->pet_at = dropped;
        }
        react(c, REACT_LAND);
        return 0;
    }
    react(c, REACT_CLICK);
    return 1;
}

int tm_core_hint_begin(TmCore *c, int32_t *keys, int cap)
{
    DWORD now = tm_animation_now(c);
    int leading[POSES_PER_SHEET * 2], count = 0, i;
    int32_t *out = keys;
    int outn = 0;
    c->hint_sleeping = sleepy_state(c) || c->pet_motion.state == PET_RISE;
    if (c->hint_sleeping) c->pending_command = 0;
    else {
        if (!c->pending_command) c->pending_command = SECRETARY_HINT;
        if ((c->pet_motion.state == PET_TURN && !seated_turn(c)) || c->pet_motion.state == PET_WALK) {
            c->pet_motion.state = PET_SETTLE;
            c->pet_motion.started = now;
        }
    }
    c->last_hint = now - 400;
    c->hint_animate = c->animate && c->pet_motion.state != PET_GROOM &&
                      c->pet_motion.state != PET_STRETCH && c->pet_motion.state != PET_YAWN &&
                      c->pet_motion.state != PET_LOOK &&
                      !(c->pet_motion.state == PET_TURN && seated_turn(c)) &&
                      !(c->pet_motion.state == PET_REST && c->pet_motion.loaf_groom) &&
                      !(c->pet_motion.state == PET_NAP && c->pet_motion.paw_shift) &&
                      (c->hint_sleeping ? c->extra_ready[SECRETARY_REST] :
                       c->g_cfg.secretary_react && c->extra_ready[SECRETARY_ATTENTION]);
    c->hint_hit.x = c->hint_hit.y = 0;
    if (c->hint_animate && !c->hint_sleeping) {
        DWORD t;
        for (t = 0; t <= 16 * 108 && count < (int)(sizeof(leading) / sizeof(leading[0])); t += 8) {
            PoseCue cue = reaction_frame(c, now + t);
            int key;
            if (cue.pose < 0) cue = command_frame(c, now + t);
            if (cue.pose < 0) break;
            key = pose_key_for(c, cue.pose);
            if (!count || leading[count - 1] != key) leading[count++] = key;
        }
    }
    c->hint_waiting = count > 0;
    if (c->hint_animate && !c->hint_sleeping) {
        for (i = 0; i < count && outn < cap; ++i) out[outn++] = leading[i];
    }
    c->attention_started = now;
    return outn;
}

void tm_core_hint_hit(TmCore *c, int32_t x, int32_t y, int ok)
{
    if (ok) { c->hint_hit.x = x; c->hint_hit.y = y; }
}

int tm_core_farewell(TmCore *c)
{
    DWORD now = tm_animation_now(c);
    if (!c->animate || !c->atlas || !c->g_cfg.secretary_react || tm_cb_locked(c) || sleepy_state(c))
        return 0;
    if (c->saying_goodbye) return 1;
    c->saying_goodbye = TRUE;
    c->pressed = c->dragging = FALSE;
    c->reaction = REACT_NONE;
    c->command_pose = SECRETARY_ACTION;
    c->command_started = now;
    c->last_hint = now - 400;
    return 1;
}

void tm_core_set_pet_at(TmCore *c, int32_t x, int32_t y)
{
    c->pet_at.x = x;
    c->pet_at.y = y;
}

void tm_core_start(TmCore *c, uint32_t now_ms, int32_t x, int32_t y)
{
    /* temporaries: run the life start at now_ms with the given anchor */
    struct TmCore saved;
    (void)saved;
    tm_start_life(c, now_ms);
    c->anchor.x = x;
    c->anchor.y = y;
    tm_clamp_anchor(c);
    c->home = c->anchor;
    c->pet_at = c->anchor;
}

void tm_core_set_position(TmCore *c, int32_t x, int32_t y)
{
    tm_ensure_started(c);
    c->anchor.x = x;
    c->anchor.y = y;
    tm_clamp_anchor(c);
    c->home = c->anchor;
    c->pet_at = c->anchor;
    c->walk_x = c->anchor.x;
    c->walk_y = c->anchor.y;
    c->walk_at = c->anchor;
}

void tm_core_pause(TmCore *c, uint32_t paused_ms)
{
    if (!paused_ms) return;
    c->pet_motion.started += paused_ms;
    if (c->pet_motion.state == PET_NAP) c->pet_motion.twitch_at += paused_ms;
    c->reaction_started += paused_ms;
    c->command_started += paused_ms;
    c->pause_shift += paused_ms;
}


/* The teleport (Kim 2026-12-02: "add new animation of teleporting ... for faster transition"): one timeline u of
 * TM_TELEPORT_FX_MS, played forwards to leave and backwards to arrive, so a reversal mid-way continues from the
 * same picture. Over it the effect layer (docs/ANIMATION.md 6: light sprites drawn above the body, the same for every
 * form) gathers sparkles into a column of light that bursts; the body keeps its drawing, place and size and only
 * fades, under the column (u 100..280 ms). It depends on elapsed time, so a delayed display frame cannot postpone
 * the release or slow the effect. */
#define TM_TELEPORT_FADE_FROM 100
#define TM_TELEPORT_FADE_TO   280

static int teleport_u(TmCore *c, DWORD now)
{
    int elapsed = (int)(now - c->teleport_started);
    if (elapsed < 0) elapsed = 0;
    if (elapsed > TM_TELEPORT_FX_MS) elapsed = TM_TELEPORT_FX_MS;
    return clamp(c->teleport < 0 ? c->teleport_from + elapsed : c->teleport_from - elapsed, 0, TM_TELEPORT_FX_MS);
}

static int teleport_opacity(int u)
{
    double k;
    if (u <= TM_TELEPORT_FADE_FROM) return 255;
    if (u >= TM_TELEPORT_FADE_TO) return 0;
    k = 1.0 - (double)(u - TM_TELEPORT_FADE_FROM) / (TM_TELEPORT_FADE_TO - TM_TELEPORT_FADE_FROM);
    return clamp((int)lround(255.0 * k * k * (3.0 - 2.0 * k)), 1, 254);
}

/* Evolution on screen (Kim 2026-12-03: "add awesome evolution effect for aimon"; docs/ANIMATION.md 7). Out: her
 * drawing freezes and turns into a white silhouette in pulses that come faster and faster (1.5 Hz to 9 Hz) while the
 * evolution effect gathers round her (drawings 0..8, 8 = the flash), held white at the flash until the host has the
 * new pack in. In: the new form, in its stand loop, starts white at the old form's height, grows to its own over
 * 800 ms (smoothstep, from her ground point; docs/ANIMATION.md 7 asks at least 600 ms) and gets its colour back under
 * the burst (drawings 9..15). Elapsed time drives it, like the teleport. */
#define TM_EVOLVE_GROW_MS 800
#define TM_EVOLVE_WHITE_HOLD 160
#define TM_EVOLVE_WHITE_FADE 900

static double smooth01(double k)
{
    if (k <= 0.0) return 0.0;
    if (k >= 1.0) return 1.0;
    return k * k * (3.0 - 2.0 * k);
}

static int evolve_white_out(int t)
{
    const double tau = 6.283185307179586, f0 = 1.5, f1 = 9.0, len = TM_EVOLVE_OUT_MS / 1000.0;
    double sec = t / 1000.0, k = (double)t / TM_EVOLVE_OUT_MS, base, pulse, w;
    if (k >= 1.0) return 255;
    base = smooth01((k - 0.08) / 0.9);                          /* the steady white under the pulses */
    pulse = 0.5 - 0.5 * cos(tau * (f0 * sec + (f1 - f0) * sec * sec / (2.0 * len)));   /* frequency rises f0 -> f1 */
    w = base + (1.0 - base) * 0.85 * pulse * smooth01(k * 4.0);
    return clamp((int)lround(255.0 * w), 0, 255);
}

static int evolve_white_in(int t)
{
    if (t <= TM_EVOLVE_WHITE_HOLD) return 255;
    return clamp((int)lround(255.0 * (1.0 - smooth01((double)(t - TM_EVOLVE_WHITE_HOLD) / TM_EVOLVE_WHITE_FADE))),
                 0, 255);
}

/* the new form's height through the in part, in 1/1000 of its cell: from the old form's height, never above its own */
static int evolve_scale_in(TmCore *c, int t)
{
    int to = c->species ? c->species->canvas_h : 0, from = 1000;
    if (to > 0 && c->evolve_old_h > 0 && c->evolve_old_h < to) from = clamp(c->evolve_old_h * 1000 / to, 250, 1000);
    return clamp(from + (int)lround((1000 - from) * smooth01((double)t / TM_EVOLVE_GROW_MS)), 250, 1000);
}

/* An egg hatches on screen (docs/ANIMATION.md 7): its drawn egg_hatch plays through the out part, which is then the
   clip's length and 400 ms more; the white pulses and the flash take the last TM_EVOLVE_OUT_MS of it, the effect's
   gathering drawings the whole of it. -1 without that clip (every other form: the drawing freezes as before). */
static int evolve_hatch(const TmCore *c)
{
    return c->species && c->species->egg ? sp_find(c->species, "egg_hatch") : -1;
}

int tm_core_evolve_out_ms(const TmCore *c)
{
    int h = c ? evolve_hatch(c) : -1;
    int len = h >= 0 ? (int)c->species->clip[h].total + 400 : TM_EVOLVE_OUT_MS;
    return len > TM_EVOLVE_OUT_MS ? len : TM_EVOLVE_OUT_MS;
}

/* fills `out` while she evolves; 0 when the in part has just ended (the ordinary tick takes over) */
static int evolve_tick(TmCore *c, DWORD now, TmFrame *out)
{
    int t = (int)(now - c->evolve_started);
    if (t < 0) t = 0;
    if (c->evolve == 3 && t >= TM_EVOLVE_IN_MS) {
        c->evolve = 0;
        c->pet_motion.last_frame = now;
        return 0;
    }
    if (c->evolve < 3) {
        int len = tm_core_evolve_out_ms(c), hatch = evolve_hatch(c);
        if (t >= len) c->evolve = 2;
        if (c->last_picture.visible) {
            *out = c->last_picture;
            out->pinned = 0;
        } else {
            tm_life_frame(c, out);
            if (out->visible) c->last_picture = *out;
        }
        if (hatch >= 0 && out->visible) {   /* the egg cracks and opens under the light */
            const SpClip *k = &c->species->clip[hatch];
            int ended;
            out->frame = k->first + sp_frame_at(c->species, k, (DWORD)t, &ended, NULL);
            c->species->last_frame = out->frame;
        }
        out->white = t < len - TM_EVOLVE_OUT_MS ? 0 : evolve_white_out(t - (len - TM_EVOLVE_OUT_MS));
        out->scale = 1000;
        out->fx = t >= len ? TM_EVOLVE_FX_PEAK : clamp(t * (TM_EVOLVE_FX_PEAK + 1) / len, 0, TM_EVOLVE_FX_PEAK);
    } else {
        tm_life_frame(c, out);
        if (out->visible) c->last_picture = *out;
        out->white = evolve_white_in(t);
        out->scale = evolve_scale_in(c, t);
        out->fx = clamp(TM_EVOLVE_FX_PEAK + 1 + t * (TM_EVOLVE_FX_FRAMES - TM_EVOLVE_FX_PEAK - 1) / TM_EVOLVE_IN_MS,
                        TM_EVOLVE_FX_PEAK + 1, TM_EVOLVE_FX_FRAMES - 1);
    }
    out->scale_ox = 500;
    out->scale_oy = 1000;
    if (c->species && c->species->canvas_w > 0 && c->species->canvas_h > 0) {
        out->scale_ox = clamp(c->species->pivot_x * 1000 / c->species->canvas_w, 0, 1000);
        out->scale_oy = clamp(c->species->pivot_y * 1000 / c->species->canvas_h, 0, 1000);
    }
    out->opacity = out->visible ? 255 : 0;
    out->fx_sheet = TM_FX_EVOLVE;
    if (!out->visible) out->fx = -1;
    return 1;
}

void tm_core_tick(TmCore *c, TmFrame *out)
{
    DWORD now = tm_now(c);
    int u, fx = -1;
    if (c->evolve && evolve_tick(c, now, out)) return;
    u = c->teleport ? teleport_u(c, now) : 0;
    /* a form switch holds the faded-out picture until the host swaps the pack (tm_core_morph_ready) */
    if (c->teleport < 0 && u >= TM_TELEPORT_FX_MS && !c->morph) tm_core_vanish(c);
    if (c->teleport > 0 && u <= 0) {
        c->teleport = 0;
        c->pet_motion.last_frame = now;
    }
    if (c->teleport && u < TM_TELEPORT_FX_MS && (c->teleport < 0 || u > 0))
        fx = clamp(u * TM_TELEPORT_FX_FRAMES / TM_TELEPORT_FX_MS, 0, TM_TELEPORT_FX_FRAMES - 1);
    if (c->teleport < 0 && c->last_picture.visible) {
        *out = c->last_picture;
        out->pinned = 0;
    } else {
        tm_life_frame(c, out);
        if (out->visible && !(out->pinned && (!c->hint_animate || !c->animate) && c->last_picture.visible))
            c->last_picture = *out;
    }
    out->opacity = out->visible ? teleport_opacity(u) : 0;
    out->fx = out->visible ? fx : -1;
    out->fx_sheet = TM_FX_TELEPORT;
    out->white = 0;
    out->scale = 1000;
    out->scale_ox = 500;
    out->scale_oy = 1000;
}

static void cancel_transfer_input(TmCore *c)
{
    c->idle_motion.routine = c->idle_motion.bridge = 0;
    c->plan.routine = 0;
    c->reaction = REACT_NONE;
    c->command_pose = c->pending_command = 0;
    c->hint_waiting = FALSE;
    c->planned_behaviour = -1;
    c->pet_motion.distance = 0.0;
    c->pressed = c->dragging = c->routed_press = c->grab_playing = FALSE;
    c->saying_goodbye = FALSE;
    c->parcel = c->parcel == 1 || c->parcel == 3 ? 3 : 0;   /* the bag goes with her (the teleport out shows the last picture) */
    c->parcel_done = c->parcel != 0;
    sp_cancel(c);
}

void tm_core_parcel(TmCore *c, int phase)
{
    tm_ensure_started(c);
    if (phase < 0 || phase > 3) phase = 0;
    if (!c->species || ((phase == 1 || phase == 2) && c->gone)) phase = 0;   /* nothing drawn to play, or not on this screen */
    if (c->parcel && !phase && c->pet_motion.state == PET_WALK) wait_to_roam(c, tm_now(c), 1500);   /* a walk the bag cut short */
    c->parcel = phase;
    c->parcel_done = phase == 3;
    c->parcel_started = tm_animation_now(c) | 1u;
    if (phase) c->reaction = REACT_NONE;   /* a tap's reaction waits; a held pet hangs first and plays it when let go */
}

int tm_core_parcel_state(TmCore *c)
{
    if (!c->parcel) return 0;
    if (c->parcel_done) return 2;
    /* an activity the hubs cannot reach is skipped (sp_desire's caller marks it done without playing it) */
    if (c->species && c->species->done_key == sp_parcel_key(c) && c->species->cur != sp_parcel_clip(c, c->species)) return 2;
    return 1;
}

void tm_core_leave(TmCore *c)
{
    DWORD now;
    tm_ensure_started(c);
    c->evolve = 0;    /* leaving mid-evolution: she teleports out as she is */
    if (c->morph) {   /* leaving the device during a form switch: the out-timeline now ends in vanish */
        c->morph = 0;
        if (c->teleport < 0) return;
    }
    if (c->gone || c->teleport < 0) return;
    now = tm_now(c);
    c->teleport_from = c->teleport ? teleport_u(c, now) : 0;
    c->teleport_started = now;
    c->teleport = -1;
    cancel_transfer_input(c);
}

void tm_core_vanish(TmCore *c)
{
    tm_ensure_started(c);
    cancel_transfer_input(c);
    c->teleport = 0;
    c->gone = 1;
    c->morph = 0;
    c->evolve = 0;
    c->last_picture.visible = 0;
}

/* a form just shown (arrive, evolution): its standing loop, or lying when she is sleepy */
static void start_rest_loop(TmCore *c, DWORD now)
{
    if (c->species) {
        struct TmSpecies *s = c->species;
        int hub = sleepy_state(c) ? HUB_LIE : HUB_STAND;
        int loop = sp_loop_for(s, hub, 0);
        if (loop >= 0) {
            s->shown_mirror = c->pet_motion.face_right;
            s->hub = hub;
            sp_start(c, s, loop, now);
        }
    }
}

void tm_core_arrive(TmCore *c, int edge)
{
    DWORD now;
    int u;
    tm_ensure_started(c);
    c->morph = 0;
    c->evolve = 0;
    if (c->teleport > 0) return;
    now = tm_now(c);
    u = c->teleport < 0 ? teleport_u(c, now) : TM_TELEPORT_FX_MS;
    /* Normally use the transferred position normalized to the destination's
       work area. An explicit edge still selects its in-bounds landing spot. */
    if (edge == 0) c->anchor.x = c->work.left + tm_px(c, 40);
    if (edge == 1) c->anchor.x = c->work.right - c->sprite.size.cx - tm_px(c, 40);
    tm_core_resume_here(c);
    start_rest_loop(c, now);
    c->teleport_from = u;
    c->teleport_started = now;
    c->teleport = 1;
}

void tm_core_resume_here(TmCore *c)
{
    DWORD now = tm_now(c);
    tm_clamp_anchor(c);
    tm_core_set_position(c, c->anchor.x, c->anchor.y);
    if (c->pet_motion.state == PET_WALK) wait_to_roam(c, now, 1500);
    c->pet_motion.last_frame = now;
    c->teleport = 0;
    c->gone = 0;
    c->morph = 0;
    c->evolve = 0;
}

/* A form switch with the teleport (Kim 2026-12-03: every Aimon teleports with the effect): the old form teleports
 * out where she stands and stays faded out (not gone: she is still on this device); once tm_core_morph_ready says so
 * the host loads the new form's pack and calls tm_core_morph_in, which teleports the new form in at the same anchor.
 * Not shown here (gone) or already leaving the device: no effect, ready at once, and morph_in leaves her as she is. */
void tm_core_morph_out(TmCore *c)
{
    DWORD now;
    tm_ensure_started(c);
    if (c->gone || c->morph || c->teleport < 0) { if (c->gone) c->morph = 1; return; }
    now = tm_now(c);
    c->teleport_from = c->teleport ? teleport_u(c, now) : 0;
    c->teleport_started = now;
    c->teleport = -1;
    c->morph = 1;
    cancel_transfer_input(c);
}

int tm_core_morphing(const TmCore *c) { return c && c->morph; }

/* the shown form's standing drawing (the first of its standing loop: idle_breath, or egg_idle), -1 without species */
int tm_core_still_frame(const TmCore *c)
{
    if (!c || !c->species || c->species->idle < 0) return -1;
    return (int)c->species->clip[c->species->idle].first;
}

int tm_core_morph_ready(TmCore *c)
{
    if (!c || !c->morph) return 0;
    if (c->gone || !c->last_picture.visible) return 1;
    if (c->evolve) return (int)(tm_now(c) - c->evolve_started) >= tm_core_evolve_out_ms(c);
    return c->teleport < 0 && teleport_u(c, tm_now(c)) >= TM_TELEPORT_FX_MS;
}

void tm_core_morph_in(TmCore *c)
{
    int was = c->morph, gone = c->gone, evolving = c->evolve;
    DWORD now;
    c->morph = 0;
    c->evolve = 0;
    if (!was || gone) return;
    if (!evolving) {
        tm_core_arrive(c, -1);
        return;
    }
    /* the new form comes out of the white where the old one stood, and stays there while it is revealed */
    now = tm_now(c);
    tm_core_resume_here(c);
    start_rest_loop(c, now);
    if (c->pet_motion.state == PET_WAIT && (LONG)(c->pet_motion.next - (now + TM_EVOLVE_IN_MS + 600)) < 0)
        c->pet_motion.next = now + TM_EVOLVE_IN_MS + 600;
    c->last_picture.visible = 0;
    c->evolve = 3;
    c->evolve_started = now;
}

void tm_core_evolve_out(TmCore *c)
{
    tm_ensure_started(c);
    if (c->gone || c->morph || c->teleport) {   /* not on screen, or already switching or teleporting */
        tm_core_morph_out(c);
        return;
    }
    c->evolve_old_h = c->species ? c->species->canvas_h : 0;
    c->evolve = 1;
    c->evolve_started = tm_now(c);
    c->morph = 1;
    cancel_transfer_input(c);
}

int tm_core_evolving(const TmCore *c) { return c && c->evolve; }

/* ---- state handoff (JSON) ---- */
static size_t tm_put(char *buf, size_t cap, size_t at, const char *s)
{
    while (*s && at + 1 < cap) buf[at++] = *s++;
    if (cap) buf[at < cap ? at : cap - 1] = 0;
    return at;
}
static size_t tm_put_int(char *buf, size_t cap, size_t at, long v)
{
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%ld", v);
    size_t i;
    for (i = 0; i < (size_t)n; ++i) { if (at + 1 < cap) buf[at++] = tmp[i]; }
    if (cap) buf[at < cap ? at : cap - 1] = 0;
    return at;
}
static size_t tm_put_u(char *buf, size_t cap, size_t at, unsigned long v) { return tm_put_int(buf, cap, at, (long)v); }

static int tm_frac(double pos, int lo, int span, int *num) /* pos as 0..1000 of work */
{
    double f;
    if (span <= 0) { *num = 0; return 0; }
    f = (pos - lo) / span;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    *num = (int)(f * 1000.0 + 0.5);
    return 1;
}

size_t tm_core_save_state(TmCore *c, char *buf, size_t cap)
{
    size_t at = 0;
    int fx = 0, fy = 0, awake, resting, asleep;
    int wspan = c->work.right - c->work.left;
    int hspan = c->work.bottom - c->work.top;
    tm_ensure_started(c);
    tm_frac(c->anchor.x, c->work.left, wspan, &fx);
    tm_frac(c->anchor.y, c->work.top, hspan, &fy);
    asleep = c->pet_motion.state == PET_NAP;
    resting = c->pet_motion.state == PET_REST;
    awake = !asleep && !resting;
    at = tm_put(buf, cap, at, "{\"v\":1");
    at = tm_put(buf, cap, at, ",\"energy\":"); at = tm_put_int(buf, cap, at, (long)(c->mood.energy + 0.5));
    at = tm_put(buf, cap, at, ",\"play\":"); at = tm_put_int(buf, cap, at, (long)(c->mood.play + 0.5));
    at = tm_put(buf, cap, at, ",\"groom\":"); at = tm_put_int(buf, cap, at, (long)(c->mood.groom + 0.5));
    at = tm_put(buf, cap, at, ",\"curiosity\":"); at = tm_put_int(buf, cap, at, (long)(c->mood.curiosity + 0.5));
    at = tm_put(buf, cap, at, ",\"social\":"); at = tm_put_int(buf, cap, at, (long)(c->mood.social + 0.5));
    at = tm_put(buf, cap, at, ",\"prey\":"); at = tm_put_int(buf, cap, at, (long)(c->mood.prey + 0.5));
    at = tm_put(buf, cap, at, ",\"facing\":");
    at = tm_put(buf, cap, at, c->pet_motion.face_right ? "\"right\"" : "\"left\"");
    at = tm_put(buf, cap, at, ",\"awake\":"); at = tm_put_int(buf, cap, at, awake);
    at = tm_put(buf, cap, at, ",\"resting\":"); at = tm_put_int(buf, cap, at, resting);
    at = tm_put(buf, cap, at, ",\"asleep\":"); at = tm_put_int(buf, cap, at, asleep);
    at = tm_put(buf, cap, at, ",\"x\":"); at = tm_put_int(buf, cap, at, fx);
    at = tm_put(buf, cap, at, ",\"y\":"); at = tm_put_int(buf, cap, at, fy);
    at = tm_put(buf, cap, at, ",\"routine\":"); at = tm_put_u(buf, cap, at, c->idle_motion.last_routine);
    at = tm_put(buf, cap, at, ",\"prev\":"); at = tm_put_u(buf, cap, at, c->idle_motion.prev_routine);
    at = tm_put(buf, cap, at, "}");
    return at + 1; /* include NUL */
}

/* Tolerant mini JSON scan: find "key": then an integer or a quoted word. */
static const char *tm_find_key(const char *json, const char *key, char *kind)
{
    char pat[64];
    const char *p = json;
    if (strlen(key) + 3 > sizeof(pat)) return NULL;
    pat[0] = '"';
    strcpy(pat + 1, key);
    strcpy(pat + 1 + strlen(key), "\"");
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = p + strlen(pat);
        while (*q == ' ' || *q == '\t') ++q;
        if (*q != ':') { p = q; continue; }
        ++q;
        while (*q == ' ' || *q == '\t') ++q;
        if (*q == '"') { *kind = 's'; return q + 1; }
        *kind = 'n';
        return q;
    }
    return NULL;
}
static int tm_json_int(const char *json, const char *key, int *out)
{
    char kind;
    const char *v = tm_find_key(json, key, &kind);
    char *end;
    long n;
    if (!v || kind != 'n') return 0;
    n = strtol(v, &end, 10);
    if (end == v) return 0;
    *out = (int)n;
    return 1;
}
static int tm_json_word(const char *json, const char *key, char *out, size_t cap)
{
    char kind;
    const char *v = tm_find_key(json, key, &kind);
    size_t n = 0;
    if (!v || kind != 's') return 0;
    while (v[n] && v[n] != '"' && n + 1 < cap) { out[n] = v[n]; ++n; }
    out[n] = 0;
    return 1;
}

int tm_core_load_state(TmCore *c, const char *json)
{
    int v = 0, n, fx, fy, awake, resting, asleep, routine = 0, prev = 0;
    char word[16];
    DWORD now;
    if (!json) return 0;
    if (!tm_json_int(json, "v", &v) || v != 1) return 0;
    tm_ensure_started(c);
    now = tm_now(c);
    if (tm_json_int(json, "energy", &n)) c->mood.energy = n;
    if (tm_json_int(json, "play", &n)) c->mood.play = n;
    if (tm_json_int(json, "groom", &n)) c->mood.groom = n;
    if (tm_json_int(json, "curiosity", &n)) c->mood.curiosity = n;
    if (tm_json_int(json, "social", &n)) c->mood.social = n;
    if (tm_json_int(json, "prey", &n)) c->mood.prey = n;
    if (tm_json_word(json, "facing", word, sizeof(word)))
        c->pet_motion.face_right = strcmp(word, "right") == 0;
    if (tm_json_int(json, "x", &fx) && tm_json_int(json, "y", &fy)) {
        int wspan = c->work.right - c->work.left, hspan = c->work.bottom - c->work.top;
        c->anchor.x = c->work.left + (LONG)lround((double)fx / 1000.0 * wspan);
        c->anchor.y = c->work.top + (LONG)lround((double)fy / 1000.0 * hspan);
        tm_clamp_anchor(c);
        c->home = c->anchor;
        c->pet_at = c->anchor;
    }
    if (tm_json_int(json, "routine", &routine)) c->idle_motion.last_routine = (unsigned)routine;
    if (tm_json_int(json, "prev", &prev)) c->idle_motion.prev_routine = (unsigned)prev;
    /* awake/asleep/resting: start the matching state quietly */
    if (tm_json_int(json, "asleep", &asleep) && asleep) {
        c->pet_motion.state = PET_NAP; c->pet_motion.started = now;
        c->pet_motion.duration = now + 600000;
    } else if (tm_json_int(json, "resting", &resting) && resting) {
        c->pet_motion.state = PET_REST; c->pet_motion.started = now;
        c->pet_motion.duration = now + 300000;
    } else if (tm_json_int(json, "awake", &awake) && awake) {
        c->pet_motion.state = PET_WAIT; c->pet_motion.next = now + 2000;
    }
    return 1;
}
