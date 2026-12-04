/* native_check.c - a local check of the extension's wasm wrapper without emscripten: the same aimon_wasm.c and
   inflate.c, built natively, open a real species pack, step the core for simulated minutes and paint what it picks.
   Also reads a zlib file against its expected bytes (inflate.c against zlib).
     gcc -std=gnu11 -O1 -I../.. -o native_check native_check.c inflate.c ../../tailmon_core.c -lm
     native_check <pack-z.vtm> <form.clips> [minutes]
     native_check --inflate <file.zz> <file.raw> */
#include "aimon_wasm.c"
#include <stdio.h>

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *p;
    long len;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    p = (uint8_t *)aw_alloc((size_t)len + 1);
    if (p && fread(p, 1, (size_t)len, f) != (size_t)len) { free(p); p = NULL; }
    if (p) p[len] = 0;
    fclose(f);
    *n = (size_t)len;
    return p;
}

int main(int argc, char **argv)
{
    size_t pn, cn, i;
    uint8_t *pack, *clips;
    int minutes = argc > 3 ? atoi(argv[3]) : 20, cw, ch, w, h, scene_w = 336, scene_h = 150, shown = 0, painted = 0;
    long ticks, t, left = 0, right = 0, repaints = 0;
    int minx = 1 << 30, maxx = -1, maxy = -1, miny = 1 << 30;

    if (argc >= 4 && !strcmp(argv[1], "--inflate")) {
        size_t zn, rn;
        uint8_t *z = slurp(argv[2], &zn), *r = slurp(argv[3], &rn), *out;
        if (!z || !r) { puts("cannot read"); return 2; }
        out = (uint8_t *)malloc(rn + 1);
        if (!aimon_zlib_exact(z, zn, out, rn) || memcmp(out, r, rn)) { puts("FAIL: inflate differs"); return 1; }
        /* a short output buffer and a cut stream must be refused, never overrun */
        if (rn > 1 && aimon_zlib_exact(z, zn, out, rn - 1)) { puts("FAIL: short buffer accepted"); return 1; }
        if (zn > 8 && aimon_zlib_exact(z, zn - 8, out, rn)) { puts("FAIL: cut stream accepted"); return 1; }
        printf("inflate ok: %zu -> %zu bytes\n", zn, rn);
        return 0;
    }
    if (argc < 3) { puts("usage"); return 2; }
    pack = slurp(argv[1], &pn);
    clips = slurp(argv[2], &cn);
    if (!pack || !clips) { puts("cannot read the pack"); return 2; }
    {
        const char *c = strstr((const char *)clips, "canvas ");
        if (!c || sscanf(c, "canvas %d %d", &cw, &ch) != 2) { puts("no canvas"); return 2; }
    }
    h = 128; w = cw * h / ch;
    if (!aw_open(pack, pn, (const char *)clips, cn, w, h, scene_w, scene_h, 14 * 60, 4242)) { puts("FAIL: aw_open"); return 1; }
    printf("pack %d drawings, canvas %dx%d, sprite %dx%d\n", aw_get(AW_FRAMES), aw_get(AW_CANVAS_W), aw_get(AW_CANVAS_H), w, h);
    ticks = (long)minutes * 60 * 60;
    for (t = 0; t < ticks; ++t) {
        uint32_t *px;
        if (!aw_step(100000 + (uint32_t)(t * 1000 / 60))) continue;
        ++shown;
        if (aw_get(AW_X) < minx) minx = aw_get(AW_X);
        if (aw_get(AW_X) > maxx) maxx = aw_get(AW_X);
        if (aw_get(AW_Y) < miny) miny = aw_get(AW_Y);
        if (aw_get(AW_Y) > maxy) maxy = aw_get(AW_Y);
        if (aw_get(AW_REPAINT)) {
            ++repaints;
            px = aw_paint();
            if (!px) { printf("FAIL: frame %d cannot be painted\n", aw_get(AW_FRAME)); return 1; }
            ++painted;
            if (painted == 1) {   /* the first picture has some opaque pixels */
                size_t k; int opaque = 0;
                for (k = 0; k < (size_t)w * h; ++k) if (px[k] >> 24) ++opaque;
                if (opaque < 100) { puts("FAIL: the first picture is empty"); return 1; }
            }
        }
        if (t == 300) aw_click();
    }
    (void)left; (void)right; (void)i;
    printf("%ld ticks, shown %d, repaints %ld, x %d..%d, y %d..%d (scene %dx%d)\n", ticks, shown, repaints, minx, maxx, miny, maxy, scene_w, scene_h);
    if (shown < ticks / 2 || minx < 0 || maxx > scene_w - w || maxy > scene_h - h || miny < 0) { puts("FAIL: out of the scene or hidden"); return 1; }
    aw_close();
    puts("ok");
    return 0;
}
