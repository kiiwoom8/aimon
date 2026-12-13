// core_sim.c - drives the portable pet core (tailmon_core.c) the way the Android overlay does, without a
// window: a simulated clock and finger, the motion pack, and a printed log of what every tick reports.
// Checks: the grab drawings play while she is held and are painted from their own drawing facing
// either way (frame == pose; before 2026-11-30 a right-facing pose reported frame = pose + 144),
// and with --touch she hangs from the finger after the lift and a jittery tap stays a tap.
//
//   Windows (motion.bin, LZMS from cabinet.dll):
//     gcc -std=gnu11 -O1 -I. -o tools/core_sim.exe tools/core_sim.c tailmon_core.c
//   Linux / CI (motion-z.bin, zlib - the Android codepath):
//     gcc -std=gnu11 -O1 -I. -o core_sim tools/core_sim.c tailmon_core.c -lz -lm
//   core_sim [--face-right] [--touch] [--dump DIR [--poses]]
//
// --dump writes painted pictures as DIR/<tick>.bgra (w, h as two int32 first, then BGRA rows);
// --poses dumps the pack's 144 pose drawings instead. Exit code 0 when every check passes.
#ifdef _WIN32
#include <windows.h>
#else
#include <limits.h>
#include <zlib.h>
#define MAX_PATH PATH_MAX
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tailmon_core.h"

#define COMPRESS_LZMS 5
#define SCREEN_W 1080
#define SCREEN_H 2340
#define SPRITE_H 252

static uint32_t sim_now = 100000;
static int finger_down;
static int32_t finger_x, finger_y;
#ifdef _WIN32
static HANDLE decoder;
static BOOL (WINAPI *decompress_fn)(HANDLE, const void *, SIZE_T, void *, SIZE_T, SIZE_T *);
#define PACK "assets/tailmon/motion.bin"
#else
#define PACK "assets/tailmon/motion-z.bin"
#endif

static uint32_t now_ms(void *u) { (void)u; return sim_now; }
static int local_minutes(void *u) { (void)u; return 14 * 60; }
static void work_area(void *u, TmRect *o) { (void)u; o->left = 0; o->top = 80; o->right = SCREEN_W; o->bottom = SCREEN_H - 130; }
static void screen_bounds(void *u, TmRect *o) { (void)u; o->left = 0; o->top = 0; o->right = SCREEN_W; o->bottom = SCREEN_H; }
static int pointer(void *u, int32_t *x, int32_t *y)
{
    (void)u;
    if (!finger_down) return 0;
    *x = finger_x; *y = finger_y;
    return 1;
}
static int lzms(void *u, const void *src, size_t n, void *dst, size_t dn, size_t *written)
{
#ifdef _WIN32
    SIZE_T got = 0;
    (void)u;
    if (!decompress_fn(decoder, src, n, dst, dn, &got)) return 0;
    *written = got;
    return got == dn;
#else
    uLongf got = (uLongf)dn;
    int ok;
    (void)u;
    ok = uncompress((Bytef *)dst, &got, (const Bytef *)src, (uLong)n) == Z_OK && got == dn;
    *written = got;
    return ok;
#endif
}

static void *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    void *p;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    p = malloc((size_t)n);
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); p = NULL; }
    fclose(f);
    *size = (size_t)n;
    return p;
}

int main(int argc, char **argv)
{
    const char *dump = NULL;
    int face_right = 0, touch = 0, i, w, h, dpi, failures = 0, grab_ticks = 0, grab_real = 0, press_ticks = 0;
    int hang_ok = 0, hang_ticks = 0, tap_click = 0;
    size_t size;
    unsigned char *pack;
    TmPlatform p;
    TmCore *core;
    TmFrame f;
    TmView view;
    uint32_t *pixels;

    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--face-right")) face_right = 1;
        else if (!strcmp(argv[i], "--touch")) touch = 1;
    }
#ifdef _WIN32
    {
        HMODULE cab = LoadLibraryW(L"cabinet.dll");
        BOOL (WINAPI *create)(DWORD, void *, HANDLE *) = cab ? (void *)GetProcAddress(cab, "CreateDecompressor") : NULL;
        decompress_fn = cab ? (void *)GetProcAddress(cab, "Decompress") : NULL;
        if (!create || !decompress_fn || !create(COMPRESS_LZMS, NULL, &decoder)) { fprintf(stderr, "no LZMS\n"); return 2; }
    }
#endif
    pack = read_file(PACK, &size);
    if (!pack || size < 8 || memcmp(pack, "VTM", 3)) { fprintf(stderr, "no %s\n", PACK); return 2; }
    {
        int pw = pack[4] | pack[5] << 8, ph = pack[6] | pack[7] << 8;
        h = SPRITE_H;
        w = (h * pw + ph / 2) / ph;
        dpi = 96 * h / ph;
        if (dpi < 24) dpi = 24;
        printf("pack %dx%d, sprite %dx%d, dpi %d\n", pw, ph, w, h, dpi);
    }
    memset(&p, 0, sizeof(p));
    p.now_ms = now_ms; p.local_minutes = local_minutes; p.work_area = work_area;
    p.screen_bounds = screen_bounds; p.pointer = pointer; p.decompress = lzms;
    core = tm_core_create(&p);
    tm_core_set_flags(core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(core, w, h, dpi, 33333);
    if (touch) tm_core_set_touch(core, 24);
    if (!tm_core_load_motion(core, pack, size, w, h, lzms, NULL)) { fprintf(stderr, "pack refused\n"); return 2; }
    tm_core_start(core, sim_now, 600, 1500);
    tm_core_set_seed(core, 12345u);
    if (face_right) tm_core_load_state(core, "{\"v\":1,\"facing\":\"right\"}");
    pixels = (uint32_t *)malloc((size_t)w * h * 4);
    if (dump && argc > 3 && !strcmp(argv[argc - 1], "--poses")) {
        // every pose drawing of the pack (frames 0 .. TM_POSE_COUNT-1) as DIR/pose<n>.bgra
        for (i = 0; i < TM_POSE_COUNT; ++i) {
            char path[MAX_PATH];
            FILE *o;
            if (!tm_motion_paint(core, (uint32_t)i, 0, pixels, w, h)) continue;
            snprintf(path, sizeof(path), "%s/pose%03d.bgra", dump, i);
            if ((o = fopen(path, "wb"))) {
                int32_t dims[2] = {w, h};
                fwrite(dims, sizeof(dims), 1, o);
                fwrite(pixels, 4, (size_t)w * h, o);
                fclose(o);
            }
        }
        return 0;
    }

    // 0-3 s idle, 3 s press on her middle, 3.0-3.6 s hold, 3.6-4.6 s drag 300 px left, release, 2 s more.
    for (i = 0; i < 6 * 30; ++i) {
        int32_t cx, cy;
        double t = i / 30.0;
        tm_core_tick(core, &f);
        if (f.visible) tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
        cx = f.walk_at_x + w / 2; cy = f.walk_at_y + h / 2;
        tm_core_view(core, &view);
        if (finger_down) {
            int grab_pose = f.cue.pose >= TM_INTERACTION_FIRST && f.cue.pose < TM_INTERACTION_FIRST + 8;
            ++press_ticks;
            if (grab_pose) ++grab_ticks;
            // a held pose must be painted from its own drawing: frame == pose
            if (grab_pose && f.cue.next < 0 && !f.cue.routine && f.frame == (uint32_t)f.cue.pose) ++grab_real;
            // touch: 180 ms into the grab she hangs from the finger (centre, a fifth down)
            if (touch && grab_pose && i >= 104 && i <= 139) {
                ++hang_ticks;
                if (abs(finger_x - (f.walk_at_x + w / 2)) <= 1 && abs(finger_y - (f.walk_at_y + h / 5)) <= 1) ++hang_ok;
            }
        }
        if (i >= 160 && i <= 170 && view.reaction == TM_REACT_CLICK) tap_click = 1;
        if (i % 3 == 0 || finger_down)
            printf("t=%.2f vis=%d at=%d,%d state=%d pose=%d next=%d routine=%u key=%d frame=%u frame2=%d mir=%d pressed=%d drag=%d\n",
                   t, f.visible, f.walk_at_x, f.walk_at_y, f.state, f.cue.pose, f.cue.next, f.cue.routine, f.key,
                   f.frame, f.frame2, f.mirrored, view.pressed, view.dragging);
        if (dump && (i % 6 == 0 || finger_down) && f.visible && tm_motion_paint(core, f.frame, f.mirrored, pixels, w, h)) {
            char path[MAX_PATH];
            FILE *o;
            snprintf(path, sizeof(path), "%s/%03d.bgra", dump, i);
            if ((o = fopen(path, "wb"))) {
                int32_t dims[2] = {w, h};
                fwrite(dims, sizeof(dims), 1, o);
                fwrite(pixels, 4, (size_t)w * h, o);
                fclose(o);
            }
        }
        // next tick's input
        if (i == 90) { finger_down = 1; finger_x = cx; finger_y = cy; tm_core_press(core, finger_x, finger_y, 0); }
        else if (i > 108 && i <= 138) { finger_x -= 10; tm_core_drag(core, finger_x, finger_y); }
        else if (i == 139) { finger_down = 0; if (tm_core_release(core, finger_x, finger_y)) ++failures; }
        else if (i == 158) { finger_down = 1; finger_x = cx; finger_y = cy; tm_core_press(core, finger_x, finger_y, 0); }
        else if (i == 159) { finger_x += 5; tm_core_drag(core, finger_x, finger_y); }  // finger jitter
        else if (i == 160) { finger_down = 0; if (!tm_core_release(core, finger_x, finger_y) && touch) ++failures; }
        sim_now += 33;
    }
    printf("press ticks %d, grab poses %d, painted from their own drawing %d\n", press_ticks, grab_ticks, grab_real);
    if (grab_ticks < press_ticks - 8) { printf("FAIL: no grab animation while held\n"); ++failures; }
    if (touch) {
        printf("touch: hanging from the finger %d of %d held ticks after the lift, tap -> click %d\n", hang_ok, hang_ticks, tap_click);
        if (hang_ok < hang_ticks) { printf("FAIL: not hanging from the finger\n"); ++failures; }
        if (!tap_click) { printf("FAIL: a tap with 5 px jitter did not count as a click\n"); ++failures; }
    }
    if (grab_real < grab_ticks) { printf("FAIL: %d grab ticks report another drawing (frame != pose)\n", grab_ticks - grab_real); ++failures; }
    tm_core_destroy(core);
    free(core); free(pixels); free(pack);   /* everything freed, so the CI leak check (tools/ci_memcheck.sh) reports only real leaks */
    return failures ? 1 : 0;
}
