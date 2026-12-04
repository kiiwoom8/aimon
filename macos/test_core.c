/* test_core.c - the headless test of Aimon for macOS (CI: .github/workflows/macos.yml; also builds on Linux and Windows):
     1. a real species pack loads in the pet core (zlib blocks), the brain steps for simulated minutes, every picked
        drawing paints, she walks along the bottom of a screen-sized work area, state saves and loads back, and a
        teleport out and in works (the calls the app makes);
     2. the presence state machine (aimon_logic.c) follows the rules of docs/SERVER.md "Presence".
   macOS:  clang -std=gnu11 -O1 -I.. -o test_core test_core.c aimon_logic.c ../tailmon_core.c -lz -lm
   other:  add -DAIMON_OWN_INFLATE and ../extension/wasm/inflate.c instead of -lz
     test_core <form-z.vtm> <form.clips> [minutes]      (run from the repository root, or pass the paths) */
#include "../tailmon_core.h"
#include "aimon_logic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef AIMON_OWN_INFLATE
#include "../extension/wasm/inflate.h"
#else
#include <zlib.h>
#endif

#define SCREEN_W 1440
#define SCREEN_H 860
static uint32_t sim_now = 100000;
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); ++failures; } } while (0)

static uint32_t now_ms(void *u) { (void)u; return sim_now; }
static int local_minutes(void *u) { (void)u; return 14 * 60; }
static void work_area(void *u, TmRect *o) { (void)u; o->left = 0; o->top = 0; o->right = SCREEN_W; o->bottom = SCREEN_H; }
static int unpack(void *u, const void *src, size_t n, void *dst, size_t dn, size_t *written)
{
    (void)u;
#ifdef AIMON_OWN_INFLATE
    if (!aimon_zlib_exact(src, n, dst, dn)) return 0;
    *written = dn;
    return 1;
#else
    uLongf got = (uLongf)dn;
    int ok = uncompress((Bytef *)dst, &got, (const Bytef *)src, (uLong)n) == Z_OK && got == dn;
    *written = got;
    return ok;
#endif
}

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    char *p;
    long len;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    p = (char *)malloc((size_t)len + 1);
    if (p && fread(p, 1, (size_t)len, f) != (size_t)len) { free(p); p = NULL; }
    if (p) p[len] = 0;
    fclose(f);
    *n = (size_t)len;
    return p;
}

static void pet_test(const char *packfile, const char *clipsfile, int minutes)
{
    size_t pn, cn, k;
    char *pack = slurp(packfile, &pn), *clips = slurp(clipsfile, &cn);
    int cw = 0, ch = 0, w, h, shown = 0, minx = 1 << 30, maxx = -1, maxy = -1;
    long t, ticks = (long)minutes * 3600, painted = 0;
    unsigned frames;
    TmPlatform p;
    TmCore *core;
    TmFrame f;
    uint32_t *px;
    char state[TM_STATE_MAX + 1];
    const char *c;

    if (!pack || !clips) { printf("FAIL: cannot read %s / %s\n", packfile, clipsfile); ++failures; return; }
    c = strstr(clips, "canvas ");
    CHECK(c && sscanf(c, "canvas %d %d", &cw, &ch) == 2, "no canvas in the clip table");
    if (failures) return;
    h = 256; w = cw * h / ch;   /* a 128 pt pet on a 2x display, in pixels */
    CHECK(pn > 12 && !memcmp(pack, "VTM3", 4), "not a VTM3 pack");
    frames = (unsigned)((unsigned char)pack[10] | (unsigned char)pack[11] << 8);
    memset(&p, 0, sizeof(p));
    p.now_ms = now_ms; p.local_minutes = local_minutes; p.work_area = work_area; p.decompress = unpack;
    core = tm_core_create(&p);
    tm_core_set_flags(core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(core, w, h, 144, 16667);
    CHECK(tm_core_load_motion(core, pack, pn, w, h, unpack, NULL), "the pack is refused");
    CHECK(tm_core_load_species(core, clips, cn), "the clip table is refused");
    if (failures) return;
    tm_core_set_seed(core, 4242);
    tm_core_start(core, sim_now, (SCREEN_W - w) / 2, SCREEN_H - h);
    px = (uint32_t *)malloc((size_t)w * h * 4);
    for (t = 0; t < ticks; ++t) {
        sim_now = 100000 + (uint32_t)((uint64_t)t * 1000 / 60);
        memset(&f, 0, sizeof(f));
        tm_core_tick(core, &f);
        if (f.visible) tm_core_set_pet_at(core, f.walk_at_x, f.walk_at_y);
        if (!f.visible) continue;
        ++shown;
        if (f.walk_at_x < minx) minx = f.walk_at_x;
        if (f.walk_at_x > maxx) maxx = f.walk_at_x;
        if (f.walk_at_y > maxy) maxy = f.walk_at_y;
        CHECK(f.frame < frames && f.frame2 == -1, "frame %u of %u (frame2 %d)", f.frame, frames, f.frame2);
        if (t % 7 == 0) {
            if (!tm_motion_paint(core, f.frame, f.mirrored, px, w, h)) { printf("FAIL: frame %u does not paint\n", f.frame); ++failures; break; }
            ++painted;
        }
        if (failures) break;
    }
    CHECK(shown == ticks, "shown %d of %ld ticks", shown, ticks);
    CHECK(minx >= 0 && maxx <= SCREEN_W - w && maxy <= SCREEN_H - h, "left the work area (x %d..%d, y max %d, h %d)", minx, maxx, maxy, h);
    CHECK(strstr(clips, "egg_idle") || maxx - minx > w / 2, "she never walked (x %d..%d)", minx, maxx);   /* an egg never roams */
    CHECK(maxy >= SCREEN_H - h - h / 10, "she is not on the bottom (y max %d of %d)", maxy, SCREEN_H - h);   /* her feet stand on it: the drawing has a little air below them */
    for (k = 0; k < (size_t)w * h; ++k) if (px[k] >> 24) break;
    CHECK(k < (size_t)w * h, "the last painted picture is empty");
    printf("pet: %u drawings, canvas %dx%d, sprite %dx%d, %d ticks, %ld painted, x %d..%d, y max %d\n", frames, cw, ch, w, h, shown, painted, minx, maxx, maxy);

    /* the hand-over calls the app makes: save, teleport out, hidden, load, arrive */
    CHECK(tm_core_save_state(core, state, sizeof(state)) > 2, "save_state wrote nothing");
    CHECK(strchr(state, '{') != NULL, "the saved state is not JSON");
    tm_core_leave(core);
    for (t = 0, shown = 1; t < 60 && shown; ++t) { sim_now += 16; tm_core_tick(core, &f); shown = f.visible; }
    CHECK(!shown, "she did not leave");
    CHECK(tm_core_load_state(core, state), "load_state refused her own state");
    tm_core_arrive(core, -1);
    sim_now += 16; tm_core_tick(core, &f);
    CHECK(f.visible, "she did not arrive");
    for (t = 0; t < 60; ++t) { sim_now += 16; tm_core_tick(core, &f); }
    CHECK(f.visible && f.opacity == 255, "she is not fully shown after the teleport (opacity %d)", f.opacity);
    tm_core_vanish(core);
    sim_now += 16; tm_core_tick(core, &f);
    CHECK(!f.visible, "vanish left her visible");
    tm_core_resume_here(core);
    sim_now += 16; tm_core_tick(core, &f);
    CHECK(f.visible, "resume_here did not show her");
    tm_core_react(core, TM_REACT_CLICK);
    for (t = 0; t < 120; ++t) { sim_now += 16; tm_core_tick(core, &f); }
    CHECK(f.visible, "a click hid her");
    tm_core_destroy(core);
    free(core); free(px); free(pack); free(clips);
}

/* ---- the presence rules */
static MpDoc doc(const char *owner, long long seq, long long lease, long long now, int clear)
{
    MpDoc d;
    memset(&d, 0, sizeof(d));
    if (owner) { d.has_owner = 1; snprintf(d.owner, sizeof(d.owner), "%s", owner); }
    d.seq = seq; d.lease = lease; d.now = now; d.clear = clear;
    return d;
}

static void presence_test(void)
{
    MpState s;
    MpDoc d;
    MpOut o;
    uint32_t t = 1000;

    mp_init(&s, "pc:aaaaaaaaaaaa");
    /* start: nobody has her -> claim first; the answer names this device, clear -> teleport in */
    d = doc(NULL, 1, 0, 5000, 0);
    o = mp_apply(&s, &d, MP_KIND_OTHER, t, t, 0);
    CHECK((o.act & MP_CLAIM) && !strcmp(o.reason, "first"), "no owner at start must claim first");
    d = doc("pc:aaaaaaaaaaaa", 2, 95000, 5100, 1);
    o = mp_apply(&s, &d, MP_KIND_CLAIM, t, t + 1500, 1);
    CHECK((o.act & MP_ARRIVE) && !(o.act & MP_CLAIM), "own clear claim answer must arrive");
    CHECK(s.valid && s.valid_until == t + (95000 - 5100 - MP_LEASE_MARGIN), "the lease counts from the send time");
    /* renew timing */
    o = mp_timer(&s, t + 5000);
    CHECK(!(o.act & MP_RENEW), "no renew before 30 s");
    s.last_renew = t + 1500;
    o = mp_timer(&s, t + 1500 + MP_RENEW_MS);
    CHECK(o.act & MP_RENEW, "renew due after 30 s");
    o = mp_timer(&s, t + 1500 + MP_RENEW_MS + 1000);
    CHECK(!(o.act & MP_RENEW), "one renew at a time");
    mp_renew_done(&s, 0, t + 40000);
    o = mp_timer(&s, t + 40000 + MP_RENEW_RETRY_MS + 1);
    CHECK(o.act & MP_RENEW, "a failed renew is retried after 5 s");
    mp_renew_done(&s, 1, t + 45000);
    /* fail closed: nothing confirms the lease -> vanish; the next confirmation resumes in place */
    o = mp_timer(&s, s.valid_until + 1);
    CHECK(o.act & MP_VANISH, "an unconfirmed lease must hide her");
    CHECK(s.lease_hidden && s.hidden, "lease_hidden after the vanish");
    d = doc("pc:aaaaaaaaaaaa", 2, 200000, 100000, 1);
    o = mp_apply(&s, &d, MP_KIND_OTHER, s.valid_until + 2000, s.valid_until + 2100, 1);
    CHECK(o.act == MP_RESUME, "a confirmed lapse resumes without a teleport (act %u)", o.act);
    /* another device takes her: leave, and release when it waited for this one */
    d = doc("android:bbbbbbbbbbbb", 3, 300000, 101000, 0);
    d.has_from = 1; snprintf(d.from, sizeof(d.from), "pc:aaaaaaaaaaaa");
    o = mp_apply(&s, &d, MP_KIND_OTHER, 200000, 200100, 1);
    CHECK((o.act & MP_LEAVE) && (o.act & MP_RELEASE), "losing her leaves and releases (act %u)", o.act);
    CHECK(!s.owner && s.hidden, "not the owner and hidden");
    o = mp_timer(&s, 200200);
    CHECK(!(o.act & MP_RELEASE), "released once");
    /* a document older than the last one is ignored */
    d = doc("pc:aaaaaaaaaaaa", 2, 300000, 99000, 1);
    o = mp_apply(&s, &d, MP_KIND_OTHER, 201000, 201100, 1);
    CHECK(o.act == 0 && !s.owner, "an old document changes nothing");
    /* the phone holds a live lease: input does not claim; an expired lease claims only when in use */
    d = doc("android:bbbbbbbbbbbb", 4, 400000, 102000, 1);
    o = mp_apply(&s, &d, MP_KIND_OTHER, 202000, 202100, 1);
    CHECK(!(o.act & MP_CLAIM), "a live lease of another device is not claimed by the document");
    d = doc("android:bbbbbbbbbbbb", 5, 100000, 150000, 1);
    o = mp_apply(&s, &d, MP_KIND_OTHER, 203000, 203100, 0);
    CHECK(!(o.act & MP_CLAIM), "an expired lease is not claimed while the user is away");
    d = doc("android:bbbbbbbbbbbb", 6, 100000, 160000, 1);
    o = mp_apply(&s, &d, MP_KIND_OTHER, 204000, 204100, 1);
    CHECK((o.act & MP_CLAIM) && !strcmp(o.reason, "lease"), "an expired lease is claimed when the user is here");
    o = mp_wake(&s, "input");
    CHECK((o.act & MP_CLAIM) && !strcmp(o.reason, "input"), "input claims when she is elsewhere");
    /* park: stays the owner, no renews, a claim answer that is not parked ends it */
    mp_init(&s, "pc:aaaaaaaaaaaa");
    d = doc("pc:aaaaaaaaaaaa", 1, 90000, 1000, 1);
    mp_apply(&s, &d, MP_KIND_CLAIM, 100, 200, 1);
    CHECK(mp_park(&s, 300) == 1 && mp_park(&s, 301) == 0, "park once");
    s.last_renew = 0;
    o = mp_timer(&s, 99999);
    CHECK(!(o.act & MP_RENEW), "no renew while parked");
    CHECK(mp_summon(&s) == MP_SUMMON_CLAIM, "a summon while parked claims");
    d = doc("pc:aaaaaaaaaaaa", 1, 190000, 2000, 1);
    o = mp_apply(&s, &d, MP_KIND_CLAIM, 400, 500, 1);
    CHECK(!s.parked && s.owner, "a claim answer ends the park");
    CHECK(mp_summon(&s) == MP_SUMMON_HERE, "a summon while she is here brings her on screen");
    s.hidden = 1; s.owner = 0;
    CHECK(mp_summon(&s) == MP_SUMMON_CALL, "a summon while she is elsewhere calls the server");
    /* JSON strings and the pack rule */
    {
        char out[64];
        CHECK(mp_unescape("{\\\"a\\\":1,\\u00e9\\n}", 18, out, sizeof(out)) && !strcmp(out, "{\"a\":1,\xc3\xa9\n}"), "unescape: %s", out);
        MpPack packs[] = {{"nyamo", "nyamo", 2}, {"dambi", "dambi", 2}, {"damkong", "dambi", 2}, {"dambi-egg", "dambi", 0}};
        CHECK(mp_pick_pack(packs, 4, "damkong", "dambi") == 2, "exact form");
        CHECK(mp_pick_pack(packs, 4, "dambi-x", "dambi") == 1, "the first stage-2 form of the line (%d)", mp_pick_pack(packs, 4, "dambi-x", "dambi"));
        CHECK(mp_pick_pack(packs, 4, "other", "nowhere") == -1, "no pack for an unknown line");
    }
    printf("presence: rules ok\n");
}

int main(int argc, char **argv)
{
    int minutes = argc > 3 ? atoi(argv[3]) : 10;
    presence_test();
    if (argc >= 3) pet_test(argv[1], argv[2], minutes);
    else printf("(no pack given: the pet checks are skipped)\n");
    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    puts("ok");
    return 0;
}
