// away_sim.c - checks the pet core's away/back behaviour and the walk across monitors with a simulated clock:
//  - tm_core_user_away(1): within 2 minutes she is asleep (TM_PET_NAP) and stays asleep for 20 simulated minutes;
//  - tm_core_user_away(0): she wakes (TM_PET_WAKE) and greets once (TM_REACT_MENU), never twice;
//  - tm_core_set_neighbors(3), roam on: within 2 simulated hours she walks to an edge and tm_core_take_cross()
//    reports -1 or 1, and with no neighbors never.
//   Windows: gcc -std=gnu11 -O1 -I. -o tools/away_sim.exe tools/away_sim.c tailmon_core.c
//   Linux:   gcc -std=gnu11 -O1 -I. -o away_sim tools/away_sim.c tailmon_core.c -lz -lm
// Exit code 0 when every check passes.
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


static TmCore *make_core(unsigned char *pack, size_t size, int w, int h, int dpi, unsigned seed, int roam)
{
    TmPlatform p;
    TmCore *core;
    memset(&p, 0, sizeof(p));
    p.now_ms = now_ms; p.local_minutes = local_minutes; p.work_area = work_area;
    p.screen_bounds = screen_bounds; p.pointer = pointer; p.decompress = lzms;
    core = tm_core_create(&p);
    tm_core_set_flags(core, 1, 1, roam, 1, 1, 1);
    tm_core_set_art(core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(core, w, h, dpi, 33333);
    if (!tm_core_load_motion(core, pack, size, w, h, lzms, NULL)) { fprintf(stderr, "pack refused\n"); exit(2); }
    tm_core_start(core, sim_now, 600, 1500);
    tm_core_set_seed(core, seed);
    return core;
}

int main(void)
{
    size_t size;
    unsigned char *pack;
    int w, h, dpi, failures = 0, seed, ok_away = 0, ok_back = 0, runs = 0;
    TmFrame f;
    TmView view;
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
    }
    for (seed = 1; seed <= 12; ++seed) {
        TmCore *core = make_core(pack, size, w, h, dpi, (unsigned)seed * 7919u, 1);
        int i, napped_at = -1, asleep_at_end = 1, greets = 0, was_react = 0, woke = 0;
        ++runs;
        sim_now = 100000;
        tm_core_start(core, sim_now, 600, 1500);
        for (i = 0; i < 30 * 30; ++i) { tm_core_tick(core, &f); tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y); sim_now += 33; }
        tm_core_user_away(core, 1);
        for (i = 0; i < 30 * 60 * 20; ++i) {   /* 20 minutes away */
            tm_core_tick(core, &f);
            tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
            if (napped_at < 0 && f.state == TM_PET_NAP) napped_at = i / 30;
            if (napped_at >= 0 && f.state != TM_PET_NAP) asleep_at_end = 0;
            sim_now += 33;
        }
        if (napped_at < 0 || napped_at > 120) { printf("FAIL seed %d: asleep after %d s (want <= 120)\n", seed, napped_at); ++failures; }
        else ++ok_away;
        if (!asleep_at_end) { printf("FAIL seed %d: she woke while the user was away\n", seed); ++failures; }
        tm_core_user_away(core, 0);
        for (i = 0; i < 30 * 120; ++i) {
            tm_core_tick(core, &f);
            tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
            tm_core_view(core, &view);
            if (f.state == TM_PET_WAKE) woke = 1;
            if (view.reaction == TM_REACT_MENU && !was_react) ++greets;
            was_react = view.reaction == TM_REACT_MENU;
            sim_now += 33;
        }
        if (!woke || greets != 1) { printf("FAIL seed %d: woke %d, greetings %d (want 1 and exactly 1)\n", seed, woke, greets); ++failures; }
        else ++ok_back;
        tm_core_destroy(core); free(core);
    }
    printf("away: asleep in time %d/%d, woke and greeted once %d/%d\n", ok_away, runs, ok_back, runs);

    {   /* a host that does not tick while the user is away (the phone): tm_core_user_back */
        TmCore *core = make_core(pack, size, w, h, dpi, 4242u, 1);
        int i, was_react = 0, greets = 0, slept = 0, woke = 0;
        sim_now = 100000;
        tm_core_start(core, sim_now, 600, 1500);
        for (i = 0; i < 30 * 20; ++i) { tm_core_tick(core, &f); tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y); sim_now += 33; }
        tm_core_user_back(core, 10000);   /* a glance: nothing */
        tm_core_tick(core, &f);
        if (tm_core_sleeping(core)) { printf("FAIL: slept after a 10 s glance\n"); ++failures; }
        tm_core_user_back(core, 300000);
        for (i = 0; i < 30 * 60; ++i) {
            tm_core_tick(core, &f);
            tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
            tm_core_view(core, &view);
            if (i == 0 && tm_core_sleeping(core)) slept = 1;
            if (f.state == TM_PET_WAKE) woke = 1;
            if (view.reaction == TM_REACT_MENU && !was_react) ++greets;
            was_react = view.reaction == TM_REACT_MENU;
            sim_now += 33;
        }
        printf("back after 5 min dark: asleep at once %d, woke %d, greetings %d\n", slept, woke, greets);
        if (!slept || !woke || greets != 1) { printf("FAIL: user_back\n"); ++failures; }
        tm_core_destroy(core); free(core);
    }
    {   /* across monitors */
        int crossed = 0, bad = 0;
        TmCore *core;
        int i, any = 0;
        for (seed = 1; seed <= 6; ++seed) {
            int first_at = -1;
            core = make_core(pack, size, w, h, dpi, (unsigned)seed * 104729u, 1);
            sim_now = 100000;
            tm_core_start(core, sim_now, 600, 1500);
            tm_core_set_neighbors(core, 3);
            for (i = 0; i < 30 * 3600 * 2 && first_at < 0; ++i) {
                int d;
                tm_core_tick(core, &f);
                tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
                d = tm_core_take_cross(core);
                if (d) {
                    first_at = i / 30;
                    if (d != -1 && d != 1) ++bad;
                    if (d > 0 && f.walk_at_x < SCREEN_W - w - 60) ++bad;   /* she stands at that edge */
                    if (d < 0 && f.walk_at_x > 60) ++bad;
                }
                sim_now += 33;
            }
            if (first_at >= 0) ++crossed;
            tm_core_destroy(core); free(core);
        }
        printf("monitors: %d of 6 pets walked to an edge within 2 h, %d wrong\n", crossed, bad);
        if (crossed < 4 || bad) { printf("FAIL: crossing\n"); ++failures; }
        core = make_core(pack, size, w, h, dpi, 99u, 1);
        sim_now = 100000;
        tm_core_start(core, sim_now, 600, 1500);
        for (i = 0; i < 30 * 3600 * 2; ++i) {
            tm_core_tick(core, &f);
            tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
            if (tm_core_take_cross(core)) any = 1;
            sim_now += 33;
        }
        if (any) { printf("FAIL: crossed with no neighbors\n"); ++failures; }
        tm_core_destroy(core); free(core);
    }
    printf(failures ? "FAILED\n" : "all checks passed\n");
    free(pack);   /* everything freed, so the CI leak check (tools/ci_memcheck.sh) reports only real leaks */
    return failures ? 1 : 0;
}
