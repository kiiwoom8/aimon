/*
 * tailmon_core.h - platform-independent desktop pet "Tailmon".
 *
 * This is the whole of what Tailmon decides and which drawing she shows. It is
 * plain C99/C11 with no Windows, GLib, JNI or other host dependency, so the same
 * source builds for the Windows program (secretary.c) and for an Android app
 * through the NDK (clang, Linux). The Windows file keeps all window, GDI+ and PNG
 * work; this file only produces decisions and picture indices.
 *
 * ============================================================================
 * CONTRACT (enough to write a JNI wrapper)
 * ============================================================================
 *
 * Units
 *   - Time: milliseconds (uint32_t) everywhere unless a name ends in _us.
 *   - Display refresh period: microseconds (uint32_t).
 *   - Positions: pixels, int32_t, screen coordinates (the same origin the
 *     TmPlatform work_area uses).
 *   - Angles/weights: the "phase" of a cue and the dissolve weight are in
 *     256ths of a unit (0..256). This is the PIXEL_UNIT the Windows compositor
 *     uses; one unit is a whole step.
 *
 * Thread rules
 *   - A TmCore is single threaded: every function below must be called from the
 *     same thread that owns the core, except nothing here is thread-safe.
 *     The Android side guards the core with its own lock; the PC calls it only
 *     from the UI thread and marshals the low-level hook's command into
 *     tm_core_command().
 *
 * Call order (a frame)
 *   1. Optionally deliver events (tm_core_command, tm_core_react, tm_core_press,
 *      tm_core_drag, tm_core_release, tm_core_hint / hint_hit, tm_core_farewell,
 *      tm_core_leave, tm_core_arrive).
 *   2. Call tm_core_tick() once per display refresh. It advances the state
 *      machine, updates the mood from the pointer and time of day, and fills
 *      TmFrame with the window position and the picture to draw.
 *   3. Paint the picture (tm_motion_paint for a Tailmon motion.bin frame, or
 *      your own atlas/bitmap for frame indices < TM_POSE_COUNT) and present.
 *
 *   tm_core_set_pet_at() should be called with the real window top-left after
 *   presenting, so the next tick's pointer hover test matches what the user
 *   sees (the PC's sub-pixel walk places the window a pixel away from the
 *   logical anchor) and a press starts the drag from it. Required: it is NOT
 *   kept equal to the anchor otherwise, so after a walk a drag jumped her back
 *   to her last drop (PC, 2026-11-30).
 *
 * Pixel format
 *   tm_motion_paint() writes premultiplied BGRA, i.e. little-endian ARGB in a
 *   uint32_t exactly like the Windows DIB (GDI+ PixelFormat32bppPARGB): bits
 *   0..7 blue, 8..15 green, 16..23 red, 24..31 alpha. out_w/out_h must be the
 *   sprite size passed to tm_core_set_metrics() (the same width/height the
 *   pack was opened with).
 *
 * Frame indices
 *   - A TmFrame.frame value in [0, TM_POSE_COUNT) is the drawing for pose
 *     "frame" (motion.bin's first TM_POSE_COUNT frames are the pose drawings,
 *     so frame index p == pose p). A held or dissolving pose is always
 *     reported this way, never as its key: the key's mirror half
 *     (key >= TM_POSE_COUNT) goes to `mirrored` (`mirrored2` for frame2).
 *   - A value >= TM_POSE_COUNT is a motion.bin transition/routine frame; paint
 *     it with tm_motion_paint().
 *   - frame2 is -1 when there is no second picture. Otherwise the picture is a
 *     dissolve from `frame` to `frame2` weighted `dissolve` (0..256 toward
 *     frame2). On the PC the compositor does this between atlas cels; an
 *     Android app can blend the two painted images the same way.
 *   - mirrored flips the picture horizontally.
 *
 * State handoff
 *   tm_core_save_state() writes a NUL-terminated ASCII JSON object of at most
 *   TM_STATE_MAX bytes (including the terminator): version, drives, facing,
 *   awake/asleep/resting, position as fractions of the work area and the last
 *   routines. tm_core_load_state() accepts that (and ignores unknown keys,
 *   keeps current values for missing keys, and leaves the core untouched on
 *   bad input, returning 0). The PC and the Android app use it to hand her
 *   between devices.
 *
 * Device handoff motion
 *   tm_core_leave() teleports her out where she is (TM_TELEPORT_FX_MS: the effect
 *   layer over her while the body fades at its own size) and goes quiet;
 *   tm_core_arrive() teleports her in at her restored anchor once the presence
 *   grants it. A local lease lapse or a park vanishes and resumes at once.
 *   tm_core_morph_out() / tm_core_morph_in() play the same teleport around a
 *   form switch on one device (the old form out, the new one in, same spot).
 *
 * Platform callbacks (all optional; NULL means a documented default)
 *   now_ms        monotonic milliseconds; the clock the brain runs on.
 *   tick_ms       a 32-bit wrapping millisecond tick for command staleness
 *                 (GetTickCount on Windows). NULL = use now_ms.
 *   local_minutes local time of day, 0..1439 (hour*60+minute), for the cat's
 *                 crepuscular activity. NULL = 12*60.
 *   work_area     the usable screen rectangle she lives on. Required for
 *                 walking and clamping; NULL = 0,0,1920,1080.
 *   screen_bounds the whole desktop (GetSystemMetrics virtual screen) used only
 *                 to clamp a dragged pet; NULL = work_area.
 *   pointer       returns nonzero and sets *x,*y when a pointer/touch exists
 *                 (Android passes the finger while it is down). Return 0 or
 *                 leave NULL for "no pointer".
 *   held_motion   the currently held move/scroll shortcut (1..8) or 0, used to
 *                 keep a gesture going while a key is held. NULL = 0.
 *   input_locked  nonzero while the user paused/locked Vim: she idles. NULL=0.
 *   bubble_open   nonzero while the PC shortcut bubble is open. NULL = 0.
 *   hint_open     nonzero while click hints are shown (freezes her). NULL = 0.
 *   editor_visible nonzero while the PC shortcut editor is open. NULL = 0.
 *   decompress    LZMS block decompressor (see below).
 *
 * Motion pack
 *   tm_core_load_motion() takes a whole VTM3 pack in memory. Each block of 12
 *   frames (1024-byte palette + XOR index planes) is compressed; the core does
 *   not link a codec. The host passes a decompress callback:
 *     int decompress(void *user, const void *src, size_t src_len,
 *                    void *dst, size_t dst_len, size_t *written)
 *   It must decompress the block in `src` into exactly `dst_len` bytes at
 *   `dst`, set *written = dst_len and return nonzero (0 on any failure).
 *   Two packs exist, same header, edge directory, offset table and frame
 *   indices; only the block codec differs:
 *   - assets/tailmon/motion.bin   (Windows): LZMS through the Compression API
 *     (COMPRESS_ALGORITHM_LZMS = 5, buffer mode, cabinet.dll Decompress).
 *     secretary_motion.c supplies this callback.
 *   - assets/tailmon/motion-z.bin (Android, any OS): each block is a zlib
 *     stream (RFC 1950: 2-byte header, deflate, Adler-32; level 9). With the
 *     NDK's zlib (-lz):
 *       uLongf n = dst_len;
 *       int ok = uncompress(dst, &n, src, src_len) == Z_OK && n == dst_len;
 *       *written = n; return ok;
 *   motion-z.bin is made from motion.bin by tools/repack_tailmon_z.py (run by
 *   the bake tools whenever motion.bin changes; --check compares every decoded
 *   block, --layout runs in CI).
 *
 * Threading and lifetime for the pack buffer: the core keeps the pointer, so
 * the buffer must stay valid for the core's life (the PC keeps the resource
 * mapped). Decoded frames are cached in the core.
 */
#ifndef TAILMON_CORE_H
#define TAILMON_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sheet slots, indexed exactly like the Windows SECRETARY_* enum (0-based,
 * poses sheet is separate). extra_ready[] / tailmon_art[] use these. */
enum TmSheet {
    TM_SHEET_MOVEMENT = 0,
    TM_SHEET_REST,
    TM_SHEET_REACTIONS,
    TM_SHEET_WALK_DETAIL,
    TM_SHEET_ATTENTION,
    TM_SHEET_SCROLL_DETAIL,
    TM_SHEET_IDLE_DETAIL,
    TM_SHEET_INTERACTION_DETAIL,
    TM_SHEET_LAST = TM_SHEET_INTERACTION_DETAIL
};

/* Extra sheets the PC can load besides the poses sheet. */
#define TM_EXTRA_SHEETS (TM_SHEET_LAST + 1)
#define TM_ART_SLOTS (1 + TM_EXTRA_SHEETS)

/* Pose layout of the bundled Tailmon sheets. The first TM_POSE_COUNT frames of
 * motion.bin are these drawings; the whole pack's frames are also addressed by
 * these indices. */
#define TM_POSES_PER_ROW 4
#define TM_POSES_PER_SHEET 16
/* One poses sheet plus one sheet per extra slot, 4x4 cels each. */
#define TM_SHEET_COUNT (1 + TM_EXTRA_SHEETS)
#define TM_POSE_COUNT (TM_POSE_COUNT_RAW)
#define TM_POSE_COUNT_RAW (TM_SHEET_COUNT * TM_POSES_PER_SHEET)

/* Pose ids, named as in the Windows source. */
enum {
    TM_WALK_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_MOVEMENT),
    TM_REST_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_REST),
    TM_COMMAND_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_REACTIONS),
    TM_WALK_DETAIL_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_WALK_DETAIL),
    TM_ATTENTION_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_ATTENTION),
    TM_SCROLL_DETAIL_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_SCROLL_DETAIL),
    TM_IDLE_DETAIL_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_IDLE_DETAIL),
    TM_INTERACTION_FIRST = TM_POSES_PER_SHEET * (1 + TM_SHEET_INTERACTION_DETAIL),
    TM_ACCENT_FIRST = TM_SCROLL_DETAIL_FIRST
};

/* Pet states and how an idle cat picks what to do next (see the Windows file). */
enum { TM_PET_WAIT, TM_PET_TURN, TM_PET_WALK, TM_PET_SETTLE, TM_PET_NAP, TM_PET_GROOM,
       TM_PET_STRETCH, TM_PET_YAWN, TM_PET_REST, TM_PET_WAKE, TM_PET_LOOK, TM_PET_RISE };

/* Reactions the host can request. */
enum { TM_REACT_NONE, TM_REACT_CLICK, TM_REACT_MENU, TM_REACT_LAND };

/* Vim command ids the brain reacts to (same numbers as the Windows source). */
enum {
    TM_COMMAND_MOVE = 1, TM_COMMAND_SCROLL, TM_COMMAND_HINT, TM_COMMAND_CLICK,
    TM_COMMAND_ACTION, TM_COMMAND_MODE, TM_COMMAND_SCROLL_UP, TM_COMMAND_SCROLL_DOWN
};

/* A cue from the brain: hold `pose` for `duration` ms. When `next` >= 0 the
 * drawing is moving from `pose` toward `next` with `phase` (0..256). `routine`
 * is the drawn clip in play (0 none, >= TM_IDLE_BRIDGE_CUE a drawn bridge). */
typedef struct {
    int32_t pose;
    int32_t duration;
    int32_t next;
    uint32_t phase;
    uint32_t routine;
} TmCue;

/* A motion segment in the pack: `count` frames starting at `first`. */
typedef struct {
    unsigned first, count;
    int reverse, flip;
} TmMotion;

typedef struct { int32_t left, top, right, bottom; } TmRect;

typedef struct {
    int32_t x, y;
} TmPoint;

/* One per-refresh result. */
typedef struct {
    int visible;                 /* 0 = draw nothing; the host may now release */
    int opacity;                 /* 0..255, applied to the whole sprite at its usual size */
    int fx;                      /* effect drawing to draw over her from sheet fx_sheet, -1 none */
    int fx_sheet;                /* TM_FX_TELEPORT (0..TM_TELEPORT_FX_FRAMES-1) or TM_FX_EVOLVE (0..TM_EVOLVE_FX_FRAMES-1) */
    int white;                   /* 0..255: tint the body toward a white silhouette (rgb -> alpha), evolution only */
    int scale;                   /* body size in 1/1000 of the cell, drawn about (scale_ox, scale_oy); 1000 = as is */
    int scale_ox, scale_oy;      /* the scale origin in 1/1000 of the cell (her ground point) */
    int32_t x, y;                /* window top-left in px (= at or left of walk) */
    int32_t walk_at_x, walk_at_y;/* the pixel anchor: place the window here (it
                                    follows walks and drags) and feed the placed
                                    top-left back with tm_core_set_pet_at */
    double walk_x, walk_y;       /* exact position while walking (sub-pixel) */
    int pinned;                  /* hints are freezing her on the spot */
    int state;                   /* TM_PET_* state after this tick */
    TmCue cue;
    int32_t key;                 /* pose key incl. the confine/mirror bit */
    uint32_t frame;              /* picture to draw (see frame indices above) */
    int32_t frame2;              /* second picture for a dissolve, or -1 */
    uint32_t dissolve;           /* 0..256 weight toward frame2 */
    int mirrored;                /* flip the picture (frame) */
    int mirrored2;               /* flip frame2 (a dissolve between a walking and a
                                    seated drawing can face two ways) */
} TmFrame;

/* Platform interface. See the contract above for each callback. */
typedef struct {
    void *user;
    uint32_t (*now_ms)(void *user);
    uint32_t (*tick_ms)(void *user);
    int (*local_minutes)(void *user);
    void (*work_area)(void *user, TmRect *out);
    void (*screen_bounds)(void *user, TmRect *out);
    int (*pointer)(void *user, int32_t *x, int32_t *y);
    int (*held_motion)(void *user);
    int (*input_locked)(void *user);
    int (*bubble_open)(void *user);
    int (*hint_open)(void *user);
    int (*editor_visible)(void *user);
    int (*decompress)(void *user, const void *src, size_t src_len,
                      void *dst, size_t dst_len, size_t *written);
} TmPlatform;

typedef struct TmCore TmCore;

#define TM_STATE_MAX 4096

/* Placement (no malloc) or heap helpers. tm_core_size() is the byte size to
 * allocate for tm_core_init(). */
size_t tm_core_size(void);
void tm_core_init(TmCore *core, const TmPlatform *platform);
void tm_core_destroy(TmCore *core);           /* release the decoded cache */
TmCore *tm_core_create(const TmPlatform *platform);  /* malloc + init, or NULL */

/* Configuration. */
void tm_core_set_seed(TmCore *core, uint32_t seed);
/* The weather module's mood (docs/SERVER.md "Modules": 날씨 기분), from the agenda service's `mood`: TM_WEATHER_RAIN
 * (she washes and settles more, plays less, sits and naps longer), TM_WEATHER_CLEAR (a clear day: she plays more) or
 * TM_WEATHER_NONE (the default). It only reweights the routines and pauses she already has; no new clip. */
enum { TM_WEATHER_NONE = 0, TM_WEATHER_CLEAR = 1, TM_WEATHER_RAIN = 2 };
void tm_core_set_weather(TmCore *core, int weather);
/* The surroundings she reacts to (주변에 반응, 밤에는 졸려요, 배고픔; the hosts' pet settings `aware`, `night`, `hungry`): a
 * mask of TM_AMB_*, set whenever it changes (0 = none). Only choices she already has get likelier, never new art:
 *   MUSIC   sound is playing: more happy hops (the drawn "happy" clip), dashes and play, less napping
 *   TIRED   the computer has been busy for a while: more yawns, loafing and napping, less dashing
 *   NIGHT   the night mode is on: between midnight and 5 am more yawns, loafing and naps
 *   HUNGRY  a day without a meal (mood only): more sitting about and yawning, less play
 * tm_core_cheer() is one happy hop as soon as she is free (a finished download); it is dropped after 20 s. */
enum { TM_AMB_MUSIC = 1, TM_AMB_TIRED = 2, TM_AMB_NIGHT = 4, TM_AMB_HUNGRY = 8 };
void tm_core_set_ambient(TmCore *core, unsigned mask);
void tm_core_cheer(TmCore *core);
void tm_core_set_metrics(TmCore *core, int sprite_w, int sprite_h, int dpi,
                         uint32_t refresh_us);
/* ready_mask: bit (1<<sheet) for each extra sheet drawn; bit 0 = poses sheet.
 * tailmon_mask: bit (1<<slot) of art that is the real Tailmon (slot 0 poses). */
void tm_core_set_art(TmCore *core, uint32_t ready_mask, uint32_t tailmon_mask,
                     int bundled_accents);
void tm_core_set_flags(TmCore *core, int animate, int atlas, int roam, int play,
                       int react, int enabled);
/* Touch screens: slop_px > 0 is the finger's drag threshold (Android: ViewConfiguration
 * touch slop) and turns on the lift: once her grab starts (a drag, or a hold of 160 ms) she
 * is eased within 180 ms to hang from the finger by the scruff (finger at her horizontal
 * centre, a fifth down from her top) and follows it there, so the grab drawings are not
 * hidden under the finger. Release puts her down where she hangs (REACT_LAND); a short tap
 * stays a click (REACT_CLICK). 0 (default) = mouse behaviour, unchanged. */
void tm_core_set_touch(TmCore *core, int32_t slop_px);

/* Load the VTM3 motion pack from memory (kept by the core). Returns nonzero on
 * success. w/h are the paint size (sprite size). */
int tm_core_load_motion(TmCore *core, const void *pack, size_t size, int w, int h,
                        int (*decompress)(void *user, const void *src, size_t src_len,
                                          void *dst, size_t dst_len, size_t *written),
                        void *user);

/* Pack queries (also used by the Windows secretary_motion.c wrapper). All take
 * the core whose pack is meant. */
unsigned tm_motion_routine_count(TmCore *core);
unsigned tm_motion_routine_frame_ms(TmCore *core);
TmMotion tm_motion_routine(TmCore *core, unsigned number);
unsigned tm_motion_bridge_count(TmCore *core);
TmMotion tm_motion_bridge(TmCore *core, unsigned number);
TmMotion tm_motion_find(TmCore *core, int from, int to, int pose_count);
int tm_motion_prepare(TmCore *core, uint32_t index);
/* Paint absolute motion.bin frame `index` (optionally mirrored) into argb_out
 * (premultiplied BGRA), out_w * out_h. Returns nonzero on success. */
int tm_motion_paint(TmCore *core, uint32_t index, int mirrored, uint32_t *argb_out,
                    int out_w, int out_h);
/* The paint size the pack was opened with (0,0 when no pack is loaded). */
void tm_motion_size(TmCore *core, int *w, int *h);

/* Species mode (docs/SPECIES.md 8): after tm_core_load_motion() with a form's pack (<form>.vtm / <form>-z.vtm), give
 * the core that form's clip table (<form>.clips, the text tools/aimon_pack_species.py writes). From then on every
 * TmFrame.frame is a pack frame index (paint it with tm_motion_paint), frame2 is -1, and the picture comes from the
 * form's clips; the brain, walks, holds and presence are unchanged. Returns nonzero when the table is valid. */
int tm_core_load_species(TmCore *core, const char *text, size_t len);
/* The loaded form's canvas (1x px), pivot (ground contact) and hold point; 0 when not in species mode. */
int tm_core_species_info(TmCore *core, int *canvas_w, int *canvas_h, int *pivot_x, int *pivot_y, int *hold_x, int *hold_y);

/* One per-refresh call. Reads the platform clock/pointer/work area, advances
 * the brain, and fills `out`. */
void tm_core_tick(TmCore *core, TmFrame *out);

/* A read-only snapshot of the brain state a host's compositor may need (the PC
 * tween/paint path mirrors these). Fill with tm_core_view(). */
typedef struct {
    int state;                         /* TM_PET_* */
    int32_t anchor_x, anchor_y;        /* logical anchor (window top-left clamp) */
    int32_t walk_at_x, walk_at_y;      /* pixel anchor while walking */
    double walk_x, walk_y;             /* exact position while walking */
    unsigned idle_routine;             /* current drawn routine, 0 none */
    unsigned idle_bridge;              /* current drawn bridge, 0 none */
    int face_right, walk_left;         /* facing / walk direction (mirror bit) */
    int loaf_groom, paw_shift;         /* PET_REST / PET_NAP accent flags */
    int reaction, command_pose;        /* active reaction / command */
    int hint_waiting, hint_sleeping, hint_animate;
    int32_t hint_hit_x, hint_hit_y;    /* the stable hint pixel */
    uint32_t born, pulse, last_hint, last_yawn, last_activity;
    uint32_t command_started, reaction_started, attention_started;
    int saying_goodbye;
    int pressed, dragging, moved;
} TmView;
void tm_core_view(TmCore *core, TmView *out);

/* The pose key the paint path uses: the pose plus TM_POSE_COUNT when it is
 * mirrored. Matches secretary.c's pose_key_for(). */
int tm_core_pose_key(TmCore *core, int pose);
/* Decode-cache warm-up: prepare the drawing that follows `cue` (a hint, no
 * state change). Safe to call every frame. */
void tm_core_prepare_cue(TmCore *core, const TmCue *cue);

/* Across monitors: the host tells which screens lie beside the one she is on (bit 0 left, bit 1 right; 0 none, the
 * default and the phone). With roaming on she sometimes walks to the edge facing one; tm_core_take_cross() then
 * returns -1 / 1 once (0 otherwise): the host plays the teleport (tm_core_leave), moves her onto that screen's
 * work area when she is gone and calls tm_core_arrive(core, 0) after a 1 (she walked off the right edge: in at the new screen's left edge) or
 * tm_core_arrive(core, 1) after a -1. */
void tm_core_set_neighbors(TmCore *core, int mask);
int tm_core_take_cross(TmCore *core);

/* Events. */
/* The user is away (no input for a while, screen locked, display off) or back. Away: she settles and sleeps (a nap
 * that does not end while it lasts). Back: she wakes (or gets up) and greets once with the happy reaction. */
void tm_core_user_away(TmCore *core, int away);
/* For a host that does not tick while the user is away (the phone with its screen off): the user is back after
 * away_ms. Under 30 s nothing happens; from 2 minutes she is found in deep sleep; then she wakes and greets once. */
void tm_core_user_back(TmCore *core, uint32_t away_ms);
/* Nonzero while she lies asleep or resting (the phone's widget says so). */
int tm_core_sleeping(const TmCore *core);
void tm_core_command(TmCore *core, int command, uint32_t posted_tick);
void tm_core_react(TmCore *core, int reaction);
void tm_core_press(TmCore *core, int32_t x, int32_t y, int routed);
void tm_core_drag(TmCore *core, int32_t x, int32_t y);   /* while pressed */
int tm_core_release(TmCore *core, int32_t x, int32_t y); /* 1 for a click, 0 for a carry or absent press */
/* Hint reaction. Before opening hints call tm_core_hint_begin(), which returns
 * the leading pose keys in `keys` (up to `cap`) and their count. The host runs
 * its pixel hit test and calls tm_core_hint_hit(core, x, y, ok). */
int tm_core_hint_begin(TmCore *core, int32_t *keys, int cap);
void tm_core_hint_hit(TmCore *core, int32_t x, int32_t y, int ok);
/* Farewell: returns nonzero if she will wave, and primes the pose. */
int tm_core_farewell(TmCore *core);
/* Her bag of files (docs/SERVER.md "Parcels"; Kim 2026-12-10: "when i let aimon bag a file, then on pc i summon the aimon
   still wearing the bag, then the aimon put the bag down"). Phase 1: she stops, puts the bag on (clip bag_on) and wears
   it. Phase 3: she wears it already (right after tm_core_arrive, so the teleport in shows it; after a restart). Wearing it
   she stands on bag_on's last drawing, also after being carried about, through tm_core_leave and tm_core_arrive (which keep
   it as phase 3), until phase 2 takes it off (bag_off) and, that played, 0 ends it. A form without those clips plays happy
   for 1 and 2 (an egg egg_wobble) and lives on as ever in between. Nothing happens without a species pack; 1 and 2 only
   on screen. */
void tm_core_parcel(TmCore *core, int phase);
/* 0 no phase, 1 its clip plays, 2 it has played (phases 1 and 3: she wears the bag; phase 2: the host ends it with 0) */
int tm_core_parcel_state(TmCore *core);
/* Tell the core the real window top-left (sub-pixel walk correction). */
void tm_core_set_pet_at(TmCore *core, int32_t x, int32_t y);
/* Place her: set the anchor (window top-left) and make it her home. Pass the
 * intended pixel; it is clamped to the work area. Call before the first tick. */
void tm_core_set_position(TmCore *core, int32_t x, int32_t y);
/* Start her life at `now_ms` with the anchor (x,y): initialises the mood and
 * schedules the first idle pause. Optional: the first tm_core_tick() starts
 * her itself if this is not called. Call it when you want her born at a known
 * time (the PC passes its start time). */
void tm_core_start(TmCore *core, uint32_t now_ms, int32_t x, int32_t y);
/* Freeze-resume: shift the brain clocks forward by `paused_ms` (hints frozen). */
void tm_core_pause(TmCore *core, uint32_t paused_ms);

/* Device handoff motion: a teleport of TM_TELEPORT_FX_MS each way. The effect sheet
   (assets/effects/teleport, docs/ANIMATION.md 6) has TM_TELEPORT_FX_FRAMES drawings in its
   leaving order; TmFrame.fx says which one to draw over her, scaled to the cell width and
   standing on the cell's bottom edge, blended "over" (its alpha is its brightness). */
#define TM_TELEPORT_FX_FRAMES 12
#define TM_TELEPORT_FX_MS 360
void tm_core_leave(TmCore *core);
/* gone at once (visible = 0 from the next tick): a host that
   must not show her (not signed in, no confirmed lease) hides immediately; tm_core_arrive brings her back */
void tm_core_vanish(TmCore *core);
void tm_core_arrive(TmCore *core, int edge); /* -1 saved pos, 0 left, 1 right */
void tm_core_resume_here(TmCore *core); /* after vanish, resume at the current anchor */
/* Form switch with the teleport: morph_out plays the out-timeline and holds her faded out (still on this device);
   when morph_ready returns 1 the host loads the new pack (tm_core_load_motion + tm_core_load_species) and calls
   morph_in, which teleports the new form in at the same anchor. morphing is 1 from morph_out until morph_in (a
   leave, vanish or arrive in between cancels it: then swap without the effect). Not shown: ready at once, no effect. */
void tm_core_morph_out(TmCore *core);
int tm_core_morphing(const TmCore *core);
int tm_core_morph_ready(TmCore *core);
void tm_core_morph_in(TmCore *core);
/* Evolution on screen (an egg hatches, a baby becomes the partner; docs/ANIMATION.md 7): called instead of morph_out
   when the same pet reached a higher stage. The out part (TM_EVOLVE_OUT_MS) freezes her drawing, tints it toward a
   white silhouette in faster and faster pulses and gathers the evolution effect (TM_FX_EVOLVE drawings 0..8) up to a
   flash; she is held there, white, until morph_ready. morph_in then plays the in part (TM_EVOLVE_IN_MS): the new form
   in its stand loop grows from the old form's height to its own (smoothstep) and its colour comes back under the burst
   (drawings 9..15). morphing / morph_ready / morph_in and the cancels are the same as for morph_out. Already
   teleporting: an ordinary morph_out. */
#define TM_FX_TELEPORT 0
#define TM_FX_EVOLVE 1
#define TM_EVOLVE_FX_FRAMES 16
#define TM_EVOLVE_FX_PEAK 8
#define TM_EVOLVE_OUT_MS 1500
#define TM_EVOLVE_IN_MS 1400
void tm_core_evolve_out(TmCore *core);
int tm_core_evolving(const TmCore *core);
/* The out part's length in ms: TM_EVOLVE_OUT_MS, or for an egg with a drawn egg_hatch that clip and 400 ms more (the
   egg cracks and opens on screen; the pulses and the flash take the last TM_EVOLVE_OUT_MS). morph_ready waits for it. */
int tm_core_evolve_out_ms(const TmCore *core);
/* The shown form's standing drawing as a pack frame index (paint it with tm_motion_paint), -1 without species: the
   summon widget's picture of her while she is on another device. */
int tm_core_still_frame(const TmCore *core);

/* State handoff. save writes <= TM_STATE_MAX bytes (incl. NUL) and returns the
 * length written (0 on error). load returns nonzero on success. */
size_t tm_core_save_state(TmCore *core, char *buf, size_t cap);
int tm_core_load_state(TmCore *core, const char *json);

#ifdef __cplusplus
}
#endif

#endif /* TAILMON_CORE_H */
