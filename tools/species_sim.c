// species_sim.c - runs the pet brain in species mode (docs/SPECIES.md 8) on a form's pack for simulated hours,
// with presses, holds, drags and taps, and checks what it shows:
//   - every frame is a valid pack frame and paints;
//   - a clip plays in order (a step of at most 2 drawings per tick) and hands over only at its end (a loop may end
//     any time; being picked up cuts straight into grab_start);
//   - the next clip starts at the hub the previous one ended at (no pose pops);
//   - she reaches every hub (stand, sit, lie, walk, hang) and plays most clips.
//
//   Windows (LZMS pack):  gcc -std=gnu11 -O1 -I. -o tools/species_sim.exe tools/species_sim.c tailmon_core.c
//   Linux / CI (zlib):     gcc -std=gnu11 -O1 -I. -o species_sim tools/species_sim.c tailmon_core.c -lz -lm
//   species_sim [assets/species/nyamo/pack/nyamo] [--hours 3] [--seed 4242] [--weather rain|clear] [--ambient music,tired,night,hungry] [--trace trace.txt]
//     --weather sets the 날씨 기분 module's mood (tm_core_set_weather): rain = more grooming and resting, clear = more play
//     --ambient sets tm_core_set_ambient (주변에 반응, 밤에는 졸려요, 배고픔): a comma list; every check still has to pass
//     reads <base>.vtm or <base>-z.vtm and <base>.clips; --trace writes every refresh (tick visible frame frame2 x y
//     mirrored held state) for tools/aimon_playback_check.py, which judges the playback a viewer sees (held: a finger
//     holds her; state: the brain's TM_PET_* state, for reading a trace)
//     --no-pointer leaves out the pointer that now and then darts about near her or rests beside her (the pointer
//     play of docs/ANIMATION.md 5.6: watching, startles, the slow blink)
#ifdef _WIN32
#include <windows.h>
#else
#include <zlib.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tailmon_core.h"

#define SCREEN_W 1920
#define SCREEN_H 1080
#define MAXC 96
#define SIM_FPS 60

static uint32_t sim_now = 100000;
static int finger_down;
static int32_t finger_x, finger_y;
static int mouse_on;                 /* a pointer that is not holding her (darting about, or resting beside her) */
static int32_t mouse_x, mouse_y;
#ifdef _WIN32
static HANDLE decoder;
static BOOL (WINAPI *decompress_fn)(HANDLE, const void *, SIZE_T, void *, SIZE_T, SIZE_T *);
#endif

static uint32_t now_ms(void *u) { (void)u; return sim_now; }
static int local_minutes(void *u) { (void)u; return (int)((sim_now / 60000) % 1440); }
static void work_area(void *u, TmRect *o) { (void)u; o->left = 0; o->top = 0; o->right = SCREEN_W; o->bottom = SCREEN_H - 48; }
static int pointer(void *u, int32_t *x, int32_t *y)
{
    (void)u;
    if (finger_down) { *x = finger_x; *y = finger_y; return 1; }
    if (mouse_on) { *x = mouse_x; *y = mouse_y; return 1; }
    return 0;
}
static int unpack(void *u, const void *src, size_t n, void *dst, size_t dn, size_t *written)
{
    (void)u;
#ifdef _WIN32
    SIZE_T got = 0;
    if (!decompress_fn(decoder, src, n, dst, dn, &got)) return 0;
    *written = got;
    return got == dn;
#else
    uLongf got = (uLongf)dn;
    int ok = uncompress((Bytef *)dst, &got, (const Bytef *)src, (uLong)n) == Z_OK && got == dn;
    *written = got;
    return ok;
#endif
}

static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    char *p;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    p = (char *)malloc((size_t)n + 1);
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); p = NULL; }
    if (p) p[n] = 0;
    fclose(f);
    *size = (size_t)n;
    return p;
}

typedef struct { char id[24], from[8], to[8]; int loop; unsigned first, count; long plays; } Clip;

static int sim_bubble;   /* the bubble is open beside her (TmPlatform.bubble_open) */
static int bubble_open(void *u) { (void)u; return sim_bubble; }

/* The teleport (tailmon_core.c, TM_TELEPORT_FX_MS each way): the same time at an edge and in the middle; the body
   keeps its drawing, place and size and only fades; the effect drawings run 0..N-1 leaving and N-1..0 arriving. */
static int check_handoff(TmCore *core, int w, int h)
{
    TmFrame frame, held;
    int side, at, t, alpha, fx, seen, limit = TM_TELEPORT_FX_MS / 16 + 2;
    for (side = 0; side < 2; ++side) {
        at = side ? SCREEN_W / 2 : 80;
        tm_core_set_position(core, at, 480);
        tm_core_press(core, at + w / 2, 480 + h / 2, 0);   /* the transfer interrupts a grab */
        sim_now += 200;
        tm_core_tick(core, &held);
        tm_core_leave(core);
        alpha = 255; fx = -1; seen = 0;
        for (t = 0; t < limit; ++t) {
            sim_now += 16;
            tm_core_tick(core, &frame);
            if (!frame.visible) break;
            if (frame.opacity > alpha || frame.fx < fx || frame.frame != held.frame || frame.mirrored != held.mirrored ||
                frame.walk_at_x != held.walk_at_x || frame.walk_at_y != held.walk_at_y) {
                puts("FAIL: teleport out changed the pose, position, fade or effect direction"); return 0;
            }
            if (frame.fx != fx && frame.fx >= 0) ++seen;
            alpha = frame.opacity; fx = frame.fx;
        }
        if (frame.visible || alpha || fx != TM_TELEPORT_FX_FRAMES - 1 || seen < TM_TELEPORT_FX_FRAMES - 1) {
            printf("FAIL: teleport out: visible %d, opacity %d, last effect %d, %d effect drawings shown\n",
                   frame.visible, alpha, fx, seen); return 0;
        }
        tm_core_arrive(core, -1);
        tm_core_tick(core, &frame);
        if (!frame.visible || frame.opacity) { puts("FAIL: teleport in flashed its first frame"); return 0; }
        alpha = 0; fx = TM_TELEPORT_FX_FRAMES; seen = 0;
        for (t = 0; t < limit && (frame.fx >= 0 || frame.opacity < 255 || !t); ++t) {
            sim_now += 16;
            tm_core_tick(core, &frame);
            if (frame.walk_at_x != held.walk_at_x || frame.walk_at_y != held.walk_at_y || !frame.visible ||
                frame.opacity < alpha || (frame.fx >= 0 && frame.fx > fx)) {
                printf("FAIL: teleport in tick %d anchor %d/%d vs %d/%d, opacity %d -> %d, effect %d -> %d\n", t,
                       (int)frame.walk_at_x, (int)frame.walk_at_y, (int)held.walk_at_x, (int)held.walk_at_y, alpha,
                       frame.opacity, fx, frame.fx); return 0;
            }
            if (frame.fx >= 0 && frame.fx != fx) ++seen;
            alpha = frame.opacity; if (frame.fx >= 0) fx = frame.fx;
        }
        if (alpha != 255 || frame.fx >= 0 || seen < TM_TELEPORT_FX_FRAMES - 1) {
            printf("FAIL: teleport in: opacity %d, effect %d at the end, %d effect drawings\n", alpha, frame.fx, seen);
            return 0;
        }
    }
    /* Reverse mid-transfer: the picture continues; duplicate notifications cannot restart an effect. */
    tm_core_leave(core);
    sim_now += 200;
    tm_core_tick(core, &held);
    tm_core_leave(core);
    tm_core_arrive(core, -1);
    tm_core_tick(core, &frame);
    if (frame.opacity != held.opacity || frame.fx != held.fx) { puts("FAIL: reversal jumped"); return 0; }
    sim_now += 40;
    tm_core_arrive(core, -1);
    tm_core_tick(core, &frame);
    if (frame.opacity < held.opacity || frame.fx > held.fx) { puts("FAIL: arrival restarted"); return 0; }
    sim_now += TM_TELEPORT_FX_MS;
    tm_core_tick(core, &frame);
    tm_core_set_position(core, 600, 480);
    tm_core_vanish(core);
    tm_core_tick(core, &frame);
    if (frame.visible) { puts("FAIL: lease lapse left her visible"); return 0; }
    sim_now += 10000;
    tm_core_resume_here(core);
    tm_core_tick(core, &frame);
    if (!frame.visible || frame.opacity != 255 || frame.fx != -1 || frame.walk_at_x != 600 || frame.walk_at_y != 480) {
        puts("FAIL: same-owner lease recovery moved her"); return 0;
    }
    printf("teleport: %d ms per side, %d effect drawings, unchanged scale and anchor, reversible; "
           "local lease recovery in place\n", TM_TELEPORT_FX_MS, TM_TELEPORT_FX_FRAMES);
    return 1;
}

/* A form switch on one device (tm_core_morph_out / _in, Kim 2026-12-03: every Aimon teleports with the effect): the
   old form teleports out and stays on this device faded out (never gone), the host loads the new pack (here: the same
   clip table again), and the new form teleports in at the same anchor. A leave during the switch ends gone; a form
   switch while she is away needs no effect. */
static int check_morph(TmCore *core, const char *clips, size_t clips_len)
{
    TmFrame frame, held;
    int t, alpha = 255, fx = -1, seen = 0, limit = TM_TELEPORT_FX_MS / 16 + 4;
    tm_core_set_position(core, SCREEN_W / 3, 480);
    sim_now += 500;
    tm_core_tick(core, &held);
    if (!held.visible) { puts("FAIL: morph: she was not shown before the switch"); return 0; }
    tm_core_morph_out(core);
    for (t = 0; t < limit && !tm_core_morph_ready(core); ++t) {
        sim_now += 16;
        tm_core_tick(core, &frame);
        if (!frame.visible || frame.opacity > alpha || (frame.fx >= 0 && frame.fx < fx) ||
            frame.walk_at_x != held.walk_at_x || frame.walk_at_y != held.walk_at_y) {
            printf("FAIL: morph out tick %d: visible %d, opacity %d -> %d, effect %d -> %d\n", t, frame.visible, alpha,
                   frame.opacity, fx, frame.fx); return 0;
        }
        if (frame.fx >= 0 && frame.fx != fx) ++seen;
        alpha = frame.opacity; if (frame.fx >= 0) fx = frame.fx;
    }
    if (!tm_core_morph_ready(core) || alpha || seen < TM_TELEPORT_FX_FRAMES - 1) {
        printf("FAIL: morph out: ready %d, opacity %d, %d effect drawings\n", tm_core_morph_ready(core), alpha, seen);
        return 0;
    }
    sim_now += 300;   /* the host is slow to load the new pack: she stays hidden, not gone */
    tm_core_tick(core, &frame);
    if (!frame.visible || frame.opacity || !tm_core_morphing(core)) { puts("FAIL: morph: the faded-out hold showed her or ended"); return 0; }
    if (!tm_core_load_species(core, clips, clips_len)) { puts("FAIL: morph: the new clip table did not load"); return 0; }
    tm_core_morph_in(core);
    alpha = 0; fx = TM_TELEPORT_FX_FRAMES; seen = 0;
    for (t = 0; t < limit; ++t) {
        sim_now += 16;
        tm_core_tick(core, &frame);
        if (!frame.visible || frame.opacity < alpha || (frame.fx >= 0 && frame.fx > fx) ||
            frame.walk_at_x != held.walk_at_x || frame.walk_at_y != held.walk_at_y) {
            printf("FAIL: morph in tick %d: visible %d, opacity %d -> %d, effect %d -> %d, anchor %d/%d vs %d/%d\n", t,
                   frame.visible, alpha, frame.opacity, fx, frame.fx, (int)frame.walk_at_x, (int)frame.walk_at_y,
                   (int)held.walk_at_x, (int)held.walk_at_y); return 0;
        }
        if (frame.fx >= 0 && frame.fx != fx) ++seen;
        alpha = frame.opacity; if (frame.fx >= 0) fx = frame.fx;
        if (alpha == 255 && frame.fx < 0) break;
    }
    if (alpha != 255 || frame.fx >= 0 || seen < TM_TELEPORT_FX_FRAMES - 1 || tm_core_morphing(core)) {
        printf("FAIL: morph in: opacity %d, effect %d, %d effect drawings\n", alpha, frame.fx, seen); return 0;
    }
    /* another device takes her mid-switch: the out-timeline ends gone, and the switch is off */
    tm_core_morph_out(core);
    sim_now += 120;
    tm_core_tick(core, &frame);
    tm_core_leave(core);
    sim_now += TM_TELEPORT_FX_MS;
    tm_core_tick(core, &frame);
    if (frame.visible || tm_core_morphing(core)) { puts("FAIL: morph: a leave during the switch left her shown"); return 0; }
    /* away: a switch has no effect and leaves her away */
    tm_core_morph_out(core);
    if (!tm_core_morph_ready(core)) { puts("FAIL: morph: away, the switch was not ready at once"); return 0; }
    tm_core_morph_in(core);
    tm_core_tick(core, &frame);
    if (frame.visible) { puts("FAIL: morph: away, the switch showed her"); return 0; }
    tm_core_resume_here(core);
    tm_core_tick(core, &frame);
    printf("morph: form switch %d ms out and in, same anchor, held hidden while the pack loads; leave mid-switch ends gone\n",
           TM_TELEPORT_FX_MS);
    return 1;
}

/* Evolution on screen (tm_core_evolve_out, docs/ANIMATION.md 7): out, her drawing stays, the white rises in pulses
   that come faster to a solid silhouette while the evolution effect runs 0..8, held white at the flash until the pack
   is in; in, the new form stays on the same anchor, its white only falls, its size only grows to 1000, the effect
   runs 9..15, and it ends as an ordinary frame. A leave during it ends gone. */
static int check_evolve(TmCore *core, const char *clips, size_t clips_len)
{
    TmFrame frame, held;
    int t, fx = -1, seen = 0, white = 0, peaks = 0, rising = 0, scale = 0, out_ms, limit;
    unsigned hatch_first = 0, hatch_count = 0, last_frame = 0;
    const char *h = strstr(clips, "clip egg_hatch ");
    tm_core_set_position(core, SCREEN_W / 3, 480);
    sim_now += 500;
    tm_core_tick(core, &held);
    if (!held.visible) { puts("FAIL: evolve: she was not shown before it"); return 0; }
    /* an egg with a drawn hatch plays it through the out part (docs/ANIMATION.md 7): forward, inside that clip */
    if (h) sscanf(h, "clip egg_hatch %*d %*s %*s %u %u", &hatch_first, &hatch_count);
    out_ms = tm_core_evolve_out_ms(core);
    if (hatch_count ? out_ms <= TM_EVOLVE_OUT_MS : out_ms != TM_EVOLVE_OUT_MS) {
        printf("FAIL: evolve: out part %d ms (hatch %u drawings)\n", out_ms, hatch_count); return 0;
    }
    limit = out_ms / 16 + 4;
    tm_core_evolve_out(core);
    if (!tm_core_evolving(core) || !tm_core_morphing(core)) { puts("FAIL: evolve: it did not start"); return 0; }
    for (t = 0; t < limit && !tm_core_morph_ready(core); ++t) {
        int drawing_ok;
        sim_now += 16;
        tm_core_tick(core, &frame);
        drawing_ok = hatch_count ? frame.frame >= hatch_first && frame.frame < hatch_first + hatch_count &&
                                   frame.frame >= last_frame
                                 : frame.frame == held.frame;
        last_frame = frame.frame;
        if (!frame.visible || frame.opacity != 255 || frame.fx_sheet != TM_FX_EVOLVE || frame.fx < 0 ||
            frame.fx < fx || frame.fx > TM_EVOLVE_FX_PEAK || !drawing_ok || frame.scale != 1000 ||
            frame.walk_at_x != held.walk_at_x || frame.walk_at_y != held.walk_at_y) {
            printf("FAIL: evolve out tick %d: visible %d, opacity %d, sheet %d, effect %d -> %d, drawing %u vs %u, "
                   "scale %d\n", t, frame.visible, frame.opacity, frame.fx_sheet, fx, frame.fx, frame.frame, held.frame,
                   frame.scale); return 0;
        }
        if (frame.white > white) rising = 1;
        else if (frame.white < white && rising) { ++peaks; rising = 0; }
        if (frame.fx != fx) ++seen;
        fx = frame.fx; white = frame.white;
    }
    sim_now += 16;
    tm_core_tick(core, &frame);
    if (!tm_core_morph_ready(core) || frame.white != 255 || frame.fx != TM_EVOLVE_FX_PEAK ||
        seen < TM_EVOLVE_FX_PEAK + 1 || peaks < 5 ||
        (hatch_count && last_frame != hatch_first + hatch_count - 1)) {
        printf("FAIL: evolve out: ready %d, white %d, effect %d, %d effect drawings, %d pulses\n",
               tm_core_morph_ready(core), frame.white, frame.fx, seen, peaks); return 0;
    }
    sim_now += 300;   /* the host is slow to load the new pack: she stays white at the flash */
    tm_core_tick(core, &frame);
    if (!frame.visible || frame.white != 255 || !tm_core_morphing(core)) { puts("FAIL: evolve: the hold ended"); return 0; }
    if (!tm_core_load_species(core, clips, clips_len)) { puts("FAIL: evolve: the new clip table did not load"); return 0; }
    tm_core_morph_in(core);
    white = 255; fx = TM_EVOLVE_FX_PEAK; seen = 0; scale = 0;
    for (t = 0; t < TM_EVOLVE_IN_MS / 16 + 4; ++t) {
        sim_now += 16;
        tm_core_tick(core, &frame);
        if (!tm_core_evolving(core)) break;
        if (!frame.visible || frame.opacity != 255 || frame.white > white || frame.scale < scale ||
            frame.scale < 250 || frame.scale > 1000 || frame.fx <= TM_EVOLVE_FX_PEAK || frame.fx < fx ||
            frame.fx >= TM_EVOLVE_FX_FRAMES || frame.walk_at_x != held.walk_at_x || frame.walk_at_y != held.walk_at_y) {
            printf("FAIL: evolve in tick %d: visible %d, opacity %d, white %d -> %d, scale %d -> %d, effect %d -> %d, "
                   "anchor %d/%d vs %d/%d\n", t, frame.visible, frame.opacity, white, frame.white, scale, frame.scale,
                   fx, frame.fx, (int)frame.walk_at_x, (int)frame.walk_at_y, (int)held.walk_at_x, (int)held.walk_at_y);
            return 0;
        }
        if (frame.fx != fx) ++seen;
        fx = frame.fx; white = frame.white; scale = frame.scale;
    }
    if (tm_core_evolving(core) || tm_core_morphing(core) || !frame.visible || frame.fx >= 0 || frame.white ||
        frame.scale != 1000 || frame.opacity != 255 || seen < TM_EVOLVE_FX_FRAMES - TM_EVOLVE_FX_PEAK - 2 || white > 8) {
        printf("FAIL: evolve in: still %d, effect %d, white %d (last %d), scale %d, %d effect drawings\n",
               tm_core_evolving(core), frame.fx, frame.white, white, frame.scale, seen); return 0;
    }
    /* another device takes her mid-evolution: she teleports out and ends gone, the switch is off */
    tm_core_evolve_out(core);
    sim_now += 400;
    tm_core_tick(core, &frame);
    tm_core_leave(core);
    sim_now += TM_TELEPORT_FX_MS + 16;
    tm_core_tick(core, &frame);
    if (frame.visible || tm_core_morphing(core) || tm_core_evolving(core)) {
        puts("FAIL: evolve: a leave during it left her shown"); return 0;
    }
    tm_core_resume_here(core);
    tm_core_tick(core, &frame);
    printf("evolve: %d ms out (%d white pulses%s) + %d ms in, %d effect drawings, same anchor, held at the flash while "
           "the pack loads; leave mid-evolution ends gone\n", out_ms, peaks, hatch_count ? ", the egg hatching" : "",
           TM_EVOLVE_IN_MS, TM_EVOLVE_FX_FRAMES);
    return 1;
}

/* An open bubble: she stops where she is and stays put until it closes, not one pixel more (Kim 2026-12-02: "when
   menu is opened (chat bubble), don't let aimon move around"; 2026-12-03: the 8-69 px brake was still moving). */
static int check_bubble(TmCore *core)
{
    TmFrame f;
    long t, tries = 0;
    int32_t x0, y0;
    for (;;) {   /* wait until she walks */
        sim_now += 1000 / SIM_FPS;
        tm_core_tick(core, &f);
        if (f.visible) tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
        if (f.visible && f.state == TM_PET_WALK) break;
        if (++tries > 6L * 3600 * SIM_FPS) { puts("bubble: she never walked (skipped)"); return 1; }
    }
    x0 = f.walk_at_x; y0 = f.walk_at_y;
    sim_bubble = 1;
    for (t = 0; t < 60 * SIM_FPS; ++t) {   /* a minute with the bubble open */
        sim_now += 1000 / SIM_FPS;
        tm_core_tick(core, &f);
        if (f.visible) tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
        if (f.walk_at_x != x0 || f.walk_at_y != y0) {
            printf("FAIL: she moved with the bubble open (%d,%d -> %d,%d after %ld ms)\n", (int)x0, (int)y0,
                   (int)f.walk_at_x, (int)f.walk_at_y, t * 1000 / SIM_FPS);
            sim_bubble = 0; return 0;
        }
    }
    sim_bubble = 0;
    puts("bubble: stopped on the spot mid-walk, then still for 60 s while open");
    return 1;
}

/* Her bag (tm_core_parcel, docs/SERVER.md "Parcels"): she puts it on (a form without it: her happy hop) and wears it. With a
   drawn bag she then holds bag_on's last drawing, still, also after being carried about, through the teleport out and the
   teleport in on the next screen, until the bag-off clip; without one she lives on. Then life goes on. */
static void bag_step(TmCore *core, TmFrame *f)
{
    sim_now += 1000 / SIM_FPS;
    tm_core_tick(core, f);
    if (f->visible) tm_core_set_pet_at(core, f->walk_at_x, f->walk_at_y);
}

static int bag_clip(TmCore *core, int phase)   /* plays phase 1 or 2 to its end */
{
    TmFrame f;
    long t;
    int state = 0;
    tm_core_parcel(core, phase);
    for (t = 0; t < 20 * SIM_FPS && (state = tm_core_parcel_state(core)) == 1; ++t) bag_step(core, &f);
    if (state == 2) return 1;
    printf("FAIL: bag: phase %d never finished (state %d)\n", phase, state);
    return 0;
}

static int bag_held(TmCore *core, int bag, unsigned worn, const char *when)
{
    TmFrame f;
    long t;
    unsigned first = 0;
    int moved = 0;
    for (t = 0; t < 60 * SIM_FPS; ++t) {
        bag_step(core, &f);
        if (!f.visible) { printf("FAIL: bag: not shown %s\n", when); return 0; }
        if (bag && f.frame != worn) { printf("FAIL: bag: drawing %u instead of the bag's %u %s\n", (unsigned)f.frame, worn, when); return 0; }
        if (!t) first = f.frame; else if (f.frame != first) moved = 1;
    }
    if (!bag && !moved) { printf("FAIL: bag: a form without one froze %s\n", when); return 0; }
    return 1;
}

static int check_parcel(TmCore *core, const char *clips)
{
    TmFrame f;
    long t;
    unsigned worn = 0, frame, count;
    int bag = 0, x, y;
    const char *p = strstr(clips, "\nclip bag_on ");
    if (p && sscanf(p, "\nclip bag_on %*d %*s %*s %u %u", &frame, &count) == 2) { bag = 1; worn = frame + count - 1; }
    tm_core_tick(core, &f);
    tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
    if (!bag_clip(core, 1) || !bag_held(core, bag, worn, "after putting it on")) return 0;
    /* carried about: hanging meanwhile, the bag again once she is down */
    x = f.walk_at_x + 60; y = f.walk_at_y + 60;
    tm_core_press(core, x, y, 0);
    for (t = 1; t <= SIM_FPS; ++t) { tm_core_drag(core, x + (int)t * 2, y - (int)t); bag_step(core, &f); }
    if (bag && f.frame == worn) { puts("FAIL: bag: carried, she does not hang"); return 0; }
    tm_core_release(core, x + 2 * SIM_FPS, y - SIM_FPS);
    for (t = 0; t < 2 * SIM_FPS; ++t) bag_step(core, &f);
    if (!bag_held(core, bag, worn, "after being carried")) return 0;
    for (x = 0; x < 2; ++x) {   /* to the next screen and on: the bag goes with her */
        tm_core_leave(core);
        for (t = 0; t < TM_TELEPORT_FX_MS / 16 + 4; ++t) {
            bag_step(core, &f);
            if (bag && f.visible && f.frame != worn) { puts("FAIL: bag: the teleport out lost it"); return 0; }
        }
        tm_core_arrive(core, -1);
        tm_core_parcel(core, 3);
        for (t = 0; t < TM_TELEPORT_FX_MS / 16 + 4; ++t) {
            bag_step(core, &f);
            if (bag && f.visible && f.frame != worn) { printf("FAIL: bag: teleporting in without it (%u)\n", (unsigned)f.frame); return 0; }
        }
        if (!bag_held(core, bag, worn, "after arriving")) return 0;
    }
    tm_core_vanish(core);
    tm_core_parcel(core, 0);
    tm_core_arrive(core, -1);
    for (t = 0; t < 2 * SIM_FPS; ++t) bag_step(core, &f);
    if (tm_core_parcel_state(core) || (bag && f.frame == worn)) { puts("FAIL: bag: emptied elsewhere, she still arrives with it"); return 0; }
    tm_core_parcel(core, 3);   /* a restart while the bag is on */
    bag_step(core, &f);
    if (bag && f.frame != worn) { puts("FAIL: bag: not worn at once"); return 0; }
    if (!bag_clip(core, 2)) return 0;
    tm_core_parcel(core, 0);
    for (t = 0; t < 2 * SIM_FPS; ++t) bag_step(core, &f);
    if (!f.visible || (bag && f.frame == worn)) { puts("FAIL: bag: it stayed on, or she is not shown afterwards"); return 0; }
    printf("bag: %s, carried, through two screens, off again\n", bag ? "worn still" : "none drawn, she lives on");
    return 1;
}

int main(int argc, char **argv)
{
    const char *base = "assets/species/nyamo/pack/nyamo";
    double hours = 3;
    unsigned seed = 4242u;
    int weather = TM_WEATHER_NONE;
    unsigned ambient = 0;
    int with_pointer = 1;
    char path[512], *clips_text, *line;
    size_t size, csize;
    unsigned char *pack;
    Clip clip[MAXC];
    int nclips = 0, i, failures = 0, prev_clip = -1, prev_pos = -1, w, h, cw = 0, ch = 0;
    const Clip *walk = NULL;
    unsigned frames;
    uint32_t sim_start = sim_now;
    long ticks, t, jumps = 0, pops = 0;
    int hub_seen[8] = {0};
    TmPlatform p;
    TmCore *core;
    TmFrame f;
    uint32_t *pixels;
    FILE *trace = NULL;

    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--hours") && i + 1 < argc) hours = atof(argv[++i]);
        else if (!strcmp(argv[i], "--trace") && i + 1 < argc) trace = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (unsigned)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--no-pointer")) with_pointer = 0;
        else if (!strcmp(argv[i], "--weather") && i + 1 < argc) {
            const char *w = argv[++i];
            weather = !strcmp(w, "rain") ? TM_WEATHER_RAIN : !strcmp(w, "clear") ? TM_WEATHER_CLEAR : TM_WEATHER_NONE;
        }
        else if (!strcmp(argv[i], "--ambient") && i + 1 < argc) {
            const char *a = argv[++i];
            if (strstr(a, "music")) ambient |= TM_AMB_MUSIC;
            if (strstr(a, "tired")) ambient |= TM_AMB_TIRED;
            if (strstr(a, "night")) ambient |= TM_AMB_NIGHT;
            if (strstr(a, "hungry")) ambient |= TM_AMB_HUNGRY;
        }
        else base = argv[i];
    }
#ifdef _WIN32
    {
        HMODULE cab = LoadLibraryW(L"cabinet.dll");
        BOOL (WINAPI *create)(DWORD, void *, HANDLE *) = cab ? (void *)GetProcAddress(cab, "CreateDecompressor") : NULL;
        decompress_fn = cab ? (void *)GetProcAddress(cab, "Decompress") : NULL;
        if (!create || !decompress_fn || !create(5, NULL, &decoder)) { fprintf(stderr, "no LZMS\n"); return 2; }
        snprintf(path, sizeof(path), "%s.vtm", base);
    }
#else
    snprintf(path, sizeof(path), "%s-z.vtm", base);
#endif
    pack = (unsigned char *)read_file(path, &size);
    if (!pack || size < 12 || memcmp(pack, "VTM3", 4)) { fprintf(stderr, "no pack %s\n", path); return 2; }
    frames = (unsigned)(pack[10] | pack[11] << 8);
    snprintf(path, sizeof(path), "%s.clips", base);
    clips_text = read_file(path, &csize);
    if (!clips_text) { fprintf(stderr, "no %s\n", path); return 2; }
    for (line = clips_text; line && *line && nclips < MAXC; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        Clip *k = &clip[nclips];
        if (sscanf(line, "form %*s canvas %d %d", &cw, &ch) == 2) continue;
        if (sscanf(line, "clip %23s %d %7s %7s %u %u", k->id, &k->loop, k->from, k->to, &k->first, &k->count) == 6) {
            if (!strcmp(k->id, "walk")) walk = k;
            k->plays = 0;
            ++nclips;
        }
    }
    w = cw * 3 / 2; h = ch * 3 / 2;   /* a 150 % screen */
    memset(&p, 0, sizeof(p));
    p.now_ms = now_ms; p.local_minutes = local_minutes; p.work_area = work_area; p.pointer = pointer; p.decompress = unpack; p.bubble_open = bubble_open;
    core = tm_core_create(&p);
    tm_core_set_flags(core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(core, w, h, 144, 16667);
    if (!tm_core_load_motion(core, pack, size, w, h, unpack, NULL)) { fprintf(stderr, "pack refused\n"); return 2; }
    if (!tm_core_load_species(core, clips_text, csize)) { fprintf(stderr, "clip table refused\n"); return 2; }
    tm_core_start(core, sim_now, 900, 600);
    tm_core_set_seed(core, seed);
    tm_core_set_weather(core, weather);
    tm_core_set_ambient(core, ambient);
    pixels = (uint32_t *)malloc((size_t)w * h * 4);
    for (i = 0; (unsigned)i < frames; ++i) {
        if (!tm_motion_paint(core, (unsigned)i, 0, pixels, w, h)) {
            fprintf(stderr, "pack frame %d cannot be painted\n", i);
            return 2;
        }
    }
    printf("pack %u frames, %d clips, sprite %dx%d, %.1f simulated hours\n", frames, nclips, w, h, hours);
    ticks = (long)(hours * 3600 * SIM_FPS);
    for (t = 0; t < ticks; ++t) {
        long phase = t % (10 * 60 * SIM_FPS);   /* every 10 minutes: hold her 2 s and drag; every 7: a tap */
        int cx = 0, cy = 0, c, pos;
        sim_now = sim_start + (uint32_t)((uint64_t)t * 1000 / SIM_FPS);
        memset(&f, 0, sizeof(f));
        tm_core_tick(core, &f);
        cx = f.x + w / 2; cy = f.y + h / 2;
        if (phase == 200) { finger_down = 1; finger_x = cx; finger_y = cy; tm_core_press(core, cx, cy, 0); }
        else if (phase > 220 && phase <= 320) { finger_x -= 2; tm_core_drag(core, finger_x, finger_y); }
        else if (phase == 322) { finger_down = 0; tm_core_release(core, finger_x, finger_y); }
        if (t % (7 * 60 * SIM_FPS) == 100) { tm_core_press(core, cx, cy, 0); tm_core_release(core, cx, cy); }
        /* every 3 minutes a pointer darts about near her for 5 s; every 5 it rests beside her for 8 s */
        if (with_pointer) {
            long dart = t % (3 * 60 * SIM_FPS), rest = (t + 40 * SIM_FPS) % (5 * 60 * SIM_FPS);
            if (dart < 5 * SIM_FPS) {
                mouse_on = 1;
                mouse_x = cx + (int32_t)(260 * ((dart * 37 % 200) - 100) / 100);
                mouse_y = cy - 60 + (int32_t)(90 * ((dart * 53 % 160) - 80) / 80);
            } else if (rest < 8 * SIM_FPS) {
                if (rest == 0) { mouse_x = cx + w; mouse_y = cy; }
                mouse_on = 1;
            } else mouse_on = 0;
        }
        if (f.visible) tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
        if (trace) fprintf(trace, "%ld %d %u %d %d %d %d %d %d\n", t, f.visible, f.frame, f.frame2, (int)f.x, (int)f.y,
                           f.mirrored, finger_down, f.state);
        if (!f.visible) continue;
        if (f.frame >= frames || f.frame2 != -1) { printf("FAIL t=%ld frame %u frame2 %d\n", t, f.frame, f.frame2); ++failures; break; }
        for (c = 0; c < nclips; ++c)
            if (f.frame >= clip[c].first && f.frame < clip[c].first + clip[c].count) break;
        if (c == nclips) { printf("FAIL frame %u in no clip\n", f.frame); ++failures; break; }
        pos = (int)(f.frame - clip[c].first);
        if (c != prev_clip) {
            if (prev_clip >= 0) {
                int prev_ended = clip[prev_clip].loop || prev_pos >= (int)clip[prev_clip].count - 2;
                int cut_ok = !strcmp(clip[c].id, "grab_start");
                if (!prev_ended && !cut_ok) {
                    if (jumps++ < 5) printf("jump: %s cut at %d/%u into %s\n", clip[prev_clip].id, prev_pos, clip[prev_clip].count, clip[c].id);
                }
                if (strcmp(clip[prev_clip].to, clip[c].from) && !cut_ok) {
                    if (pops++ < 5) printf("pop: %s ends at %s, %s starts at %s\n", clip[prev_clip].id, clip[prev_clip].to, clip[c].id, clip[c].from);
                }
            }
            if (pos > 1 && strcmp(clip[c].id, "grab_start")) { if (jumps++ < 5) printf("jump: %s entered at drawing %d\n", clip[c].id, pos); }
            clip[c].plays++;
            prev_clip = c;
        } else if (pos > prev_pos + 2 && !(clip[c].loop && pos < prev_pos)) {
            if (jumps++ < 5) printf("jump: %s %d -> %d\n", clip[c].id, prev_pos, pos);
        }
        prev_pos = pos;
        if (!strcmp(clip[c].from, "stand")) hub_seen[0] = 1;
        if (!strcmp(clip[c].from, "sit")) hub_seen[1] = 1;
        if (!strcmp(clip[c].from, "lie")) hub_seen[2] = 1;
        if (!strcmp(clip[c].id, "walk")) hub_seen[3] = 1;
        if (!strcmp(clip[c].from, "hang")) hub_seen[4] = 1;
        if (t % 5000 == 0 && !tm_motion_paint(core, f.frame, f.mirrored, pixels, w, h)) { printf("FAIL paint %u\n", f.frame); ++failures; break; }
    }
    printf("plays:");
    for (i = 0; i < nclips; ++i) printf(" %s=%ld", clip[i].id, clip[i].plays);
    printf("\njumps %ld, pops %ld, hubs stand %d sit %d lie %d walk %d hang %d\n", jumps, pops,
           hub_seen[0], hub_seen[1], hub_seen[2], hub_seen[3], hub_seen[4]);
    if (jumps) { printf("FAIL: a clip was cut or skipped\n"); ++failures; }
    if (pops) { printf("FAIL: a clip started at another hub than the last one ended\n"); ++failures; }
    /* an egg (no walk clip, egg_idle: docs/ANIMATION.md 1) stands where it is: only its standing hub, no handoff */
    if (!walk && strstr(clips_text, "clip egg_idle ")) {
        if (!hub_seen[0]) { puts("FAIL: the egg never showed its standing loop"); ++failures; }
        else puts("egg: stands in place (no walk)");
        if (!check_handoff(core, w, h)) ++failures;   /* every Aimon teleports, eggs too (Kim 2026-12-03) */
    } else {
        for (i = 0; i < 5; ++i) if (!hub_seen[i]) { printf("FAIL: hub %d never reached\n", i); ++failures; }
        if (!walk || !check_handoff(core, w, h)) ++failures;
        if (walk && !check_bubble(core)) ++failures;
    }
    mouse_on = 0;
    if (!check_parcel(core, clips_text)) ++failures;
    if (!check_morph(core, clips_text, csize)) ++failures;
    if (!check_evolve(core, clips_text, csize)) ++failures;
    if (trace) fclose(trace);
    printf(failures ? "FAILED\n" : "PASSED\n");
    tm_core_destroy(core);
    free(core); free(pixels); free(clips_text); free(pack);   /* everything freed, so the CI leak check (tools/ci_memcheck.sh) reports only real leaks */
    return failures ? 1 : 0;
}
