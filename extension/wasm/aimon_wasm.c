/* aimon_wasm.c - the pet core (tailmon_core.c) as a WebAssembly module for the browser extension: it opens a species
   pack (<form>-z.vtm + <form>.clips, docs/SPECIES.md 8), steps the brain on a clock the page supplies and paints the
   frame the core picked into a BGRA buffer. One pet per module instance; the page owns the clock and the canvas.

   Build (CI, .github/workflows/extension.yml; extension/wasm/build.sh): emscripten, standalone, no JS glue.
   The same file builds natively with gcc for a local check (extension/wasm/native_check.c).

   Calling order: p = aw_alloc(pack_len) ... copy the pack in ... aw_open(p, pack_len, clips, clips_len, sprite_w,
   sprite_h, scene_w, scene_h, minutes, seed); then every animation frame aw_step(now_ms), and when aw_get(AW_REPAINT)
   is 1, read aw_paint(): premultiplied BGRA, sprite_w * sprite_h. aw_close() frees the core and the pack. */
#include "../../tailmon_core.h"
#include "inflate.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define AW_API EMSCRIPTEN_KEEPALIVE
#else
#define AW_API
#endif

/* aw_get fields */
enum { AW_VISIBLE, AW_OPACITY, AW_X, AW_Y, AW_FRAME, AW_MIRRORED, AW_STATE, AW_REPAINT, AW_SPRITE_W, AW_SPRITE_H,
       AW_CANVAS_W, AW_CANVAS_H, AW_FRAMES };

static TmCore *g_core;
static uint8_t *g_pack;
static size_t g_pack_len;
static uint32_t *g_pix;
static int g_w, g_h, g_scene_w, g_scene_h, g_minutes;
static uint32_t g_now;
static TmFrame g_f;
static unsigned g_frames;
static int g_painted_frame = -1, g_painted_mirror = -1, g_repaint;

static uint32_t now_ms(void *u) { (void)u; return g_now; }
static int local_minutes(void *u) { (void)u; return g_minutes; }
static void work_area(void *u, TmRect *o) { (void)u; o->left = 0; o->top = 0; o->right = g_scene_w; o->bottom = g_scene_h; }
static int block(void *u, const void *src, size_t n, void *dst, size_t dn, size_t *written)
{
    (void)u;
    if (!aimon_zlib_exact(src, n, dst, dn)) return 0;
    *written = dn;
    return 1;
}

AW_API void *aw_alloc(size_t n) { return malloc(n ? n : 1); }
AW_API void aw_free(void *p) { free(p); }

AW_API void aw_close(void)
{
    if (g_core) { tm_core_destroy(g_core); free(g_core); }
    g_core = NULL;
    free(g_pack); g_pack = NULL;
    free(g_pix); g_pix = NULL;
    g_painted_frame = g_painted_mirror = -1;
    memset(&g_f, 0, sizeof(g_f));
}

/* `pack` came from aw_alloc and now belongs to the core (aw_close frees it, also when this fails). The sprite is
   w x h px; she lives on a scene_w x scene_h strip and walks along its bottom. Returns 1 on success. */
AW_API int aw_open(uint8_t *pack, size_t pack_len, const char *clips, size_t clips_len, int w, int h, int scene_w,
                   int scene_h, int minutes, unsigned seed)
{
    TmPlatform p;
    aw_close();
    if (!pack) return 0;
    if (pack_len < 12 || memcmp(pack, "VTM3", 4) || w < 16 || h < 16 || scene_w < w || scene_h < h) {
        free(pack);
        return 0;
    }
    g_pack = pack; g_pack_len = pack_len;
    g_frames = (unsigned)(pack[10] | pack[11] << 8);
    g_w = w; g_h = h; g_scene_w = scene_w; g_scene_h = scene_h; g_minutes = minutes;
    g_now = 100000;
    memset(&p, 0, sizeof(p));
    p.now_ms = now_ms; p.local_minutes = local_minutes; p.work_area = work_area; p.decompress = block;
    g_core = tm_core_create(&p);
    g_pix = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
    if (!g_core || !g_pix) { aw_close(); return 0; }
    tm_core_set_flags(g_core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(g_core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(g_core, w, h, 96, 16667);
    if (!tm_core_load_motion(g_core, g_pack, g_pack_len, w, h, block, NULL) ||
        !tm_core_load_species(g_core, clips, clips_len)) {
        aw_close();
        return 0;
    }
    tm_core_set_seed(g_core, seed);
    tm_core_start(g_core, g_now, (scene_w - w) / 2, scene_h - h);
    return 1;
}

/* One refresh at `now` (any monotonic millisecond clock). Returns 1 while she is visible. */
AW_API int aw_step(uint32_t now)
{
    if (!g_core) return 0;
    g_now = now;
    memset(&g_f, 0, sizeof(g_f));
    tm_core_tick(g_core, &g_f);
    if (g_f.visible) tm_core_set_pet_at(g_core, g_f.walk_at_x, g_f.walk_at_y);
    g_repaint = g_f.visible && g_f.frame < g_frames &&
                ((int)g_f.frame != g_painted_frame || g_f.mirrored != g_painted_mirror);
    return g_f.visible;
}

/* The picture of the last step: premultiplied BGRA (little-endian ARGB words), sprite_w * sprite_h; NULL when she is
   hidden or the drawing cannot be painted. */
AW_API uint32_t *aw_paint(void)
{
    if (!g_core || !g_f.visible || g_f.frame >= g_frames) return NULL;
    if (!tm_motion_paint(g_core, g_f.frame, g_f.mirrored, g_pix, g_w, g_h)) return NULL;
    g_painted_frame = (int)g_f.frame;
    g_painted_mirror = g_f.mirrored;
    g_repaint = 0;
    return g_pix;
}

/* a click on her: the happy reaction */
AW_API void aw_click(void) { if (g_core) tm_core_react(g_core, TM_REACT_CLICK); }

AW_API int aw_get(int field)
{
    int cw = 0, ch = 0;
    switch (field) {
    case AW_VISIBLE: return g_f.visible;
    case AW_OPACITY: return g_f.opacity;
    case AW_X: return g_f.walk_at_x;
    case AW_Y: return g_f.walk_at_y;
    case AW_FRAME: return (int)g_f.frame;
    case AW_MIRRORED: return g_f.mirrored;
    case AW_STATE: return g_f.state;
    case AW_REPAINT: return g_repaint;
    case AW_SPRITE_W: return g_w;
    case AW_SPRITE_H: return g_h;
    case AW_CANVAS_W: case AW_CANVAS_H:
        if (!g_core || !tm_core_species_info(g_core, &cw, &ch, NULL, NULL, NULL, NULL)) return 0;
        return field == AW_CANVAS_W ? cw : ch;
    case AW_FRAMES: return (int)g_frames;
    }
    return 0;
}
