/* JNI wrapper around Aimon's portable Tailmon core (tailmon_core.h holds the contract) for the phone
   overlay (TailmonBrain.java). The core runs on the overlay's main thread only. The motion pack is a form's
   pack (docs/SPECIES.md 8): Nyamo's bundled in the APK, another form's fetched from the release and cached in
   filesDir/packs. The Java side hands the pack and its clip table as byte arrays; the pack is zlib blocks
   (the <form>-z.vtm file), inflated with the NDK's uncompress(). */
#include <jni.h>
#include <android/bitmap.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "tailmon_core.h"

typedef struct {
    TmCore *core;
    void *pack;            // malloc'd VTM3 bytes the core keeps (freed here)
    size_t pack_len;
    char *clips;           // the clip table loaded with it (kept so a failed swap can restore it)
    size_t clips_len;
    TmRect work, screen;
    int down;
    int32_t px, py;
    int w, h, dpi;
    uint32_t *a, *b;
    size_t cap;            // pixels a and b hold (a larger form's swap grows them)
    uint32_t frame;
    int32_t frame2;
    uint32_t dissolve;
    int mirrored, mirrored2, painted;
    int bubble;            // the bubble is open beside her: she holds still (TailmonBrain.bubble)
} Host;

static uint32_t now_ms(void *u)
{
    struct timespec t;
    (void)u;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}

static int local_minutes(void *u)
{
    time_t t = time(NULL);
    struct tm l;
    (void)u;
    if (!localtime_r(&t, &l)) return 12 * 60;
    return l.tm_hour * 60 + l.tm_min;
}

static void work_area(void *u, TmRect *o) { *o = ((Host *)u)->work; }
static int bubble_open(void *u) { return ((Host *)u)->bubble; }
static void screen_bounds(void *u, TmRect *o) { *o = ((Host *)u)->screen; }

static int pointer(void *u, int32_t *x, int32_t *y)
{
    Host *h = (Host *)u;
    if (!h->down) return 0;
    *x = h->px;
    *y = h->py;
    return 1;
}

static int inflate_block(void *u, const void *src, size_t src_len, void *dst, size_t dst_len, size_t *written)
{
    uLongf n = (uLongf)dst_len;
    int ok;
    (void)u;
    ok = uncompress((Bytef *)dst, &n, (const Bytef *)src, (uLong)src_len) == Z_OK && n == dst_len;
    if (written) *written = n;
    return ok;
}

static void rects(JNIEnv *env, Host *h, jintArray r)
{
    jint v[8];
    (*env)->GetIntArrayRegion(env, r, 0, 8, v);
    h->work.left = v[0]; h->work.top = v[1]; h->work.right = v[2]; h->work.bottom = v[3];
    h->screen.left = v[4]; h->screen.top = v[5]; h->screen.right = v[6]; h->screen.bottom = v[7];
}

static void destroy(Host *h)
{
    if (!h) return;
    if (h->core) { tm_core_destroy(h->core); free(h->core); }
    free(h->pack);
    free(h->clips);
    free(h->a);
    free(h->b);
    free(h);
}

JNIEXPORT jlong JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nCreate(JNIEnv *env, jclass cls, jbyteArray packBits, jbyteArray clipsBits,
                                         jint w, jint hgt, jint dpi, jint refresh_us, jint slop, jintArray rect,
                                         jint x, jint y, jint seed)
{
    Host *h = (Host *)calloc(1, sizeof(Host));
    TmPlatform p;
    jbyte *pack = NULL, *clips = NULL;
    jsize packLen = 0, clipsLen = 0;
    int ok = 0;
    (void)cls;
    if (!h || !packBits || !clipsBits || w <= 0 || hgt <= 0) { free(h); return 0; }
    h->w = w;
    h->h = hgt;
    h->frame2 = -1;
    rects(env, h, rect);
    h->a = (uint32_t *)malloc((size_t)w * hgt * 4);
    h->b = (uint32_t *)malloc((size_t)w * hgt * 4);
    if (!h->a || !h->b) { destroy(h); return 0; }
    h->cap = (size_t)w * hgt;
    packLen = (*env)->GetArrayLength(env, packBits);
    clipsLen = (*env)->GetArrayLength(env, clipsBits);
    h->pack = malloc(packLen ? (size_t)packLen : 1);      // the core keeps these bytes
    if (!h->pack) { destroy(h); return 0; }
    pack = (*env)->GetByteArrayElements(env, packBits, NULL);
    if (!pack) { destroy(h); return 0; }
    memcpy(h->pack, pack, (size_t)packLen);
    (*env)->ReleaseByteArrayElements(env, packBits, pack, JNI_ABORT);
    memset(&p, 0, sizeof(p));
    p.user = h;
    p.now_ms = now_ms;
    p.local_minutes = local_minutes;
    p.work_area = work_area;
    p.screen_bounds = screen_bounds;
    p.pointer = pointer;
    p.bubble_open = bubble_open;
    p.decompress = inflate_block;
    h->core = tm_core_create(&p);
    if (!h->core) { destroy(h); return 0; }
    tm_core_set_touch(h->core, slop);
    tm_core_set_flags(h->core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(h->core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(h->core, w, hgt, dpi, (uint32_t)refresh_us);
    if (!tm_core_load_motion(h->core, h->pack, (size_t)packLen, w, hgt, inflate_block, h)) {
        destroy(h);
        return 0;
    }
    clips = (*env)->GetByteArrayElements(env, clipsBits, NULL);
    if (clips) {
        ok = tm_core_load_species(h->core, (const char *)clips, (size_t)clipsLen);
        (*env)->ReleaseByteArrayElements(env, clipsBits, clips, JNI_ABORT);
    }
    if (!ok) { destroy(h); return 0; }
    h->clips = (char *)malloc((size_t)clipsLen);
    if (h->clips) {
        clips = (*env)->GetByteArrayElements(env, clipsBits, NULL);
        if (clips) {
            memcpy(h->clips, clips, (size_t)clipsLen);
            (*env)->ReleaseByteArrayElements(env, clipsBits, clips, JNI_ABORT);
        }
        h->clips_len = (size_t)clipsLen;
    }
    h->pack_len = (size_t)packLen;
    h->dpi = dpi;
    tm_core_start(h->core, now_ms(h), x, y);
    tm_core_set_seed(h->core, (uint32_t)seed | 1u);
    return (jlong)(intptr_t)h;
}

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nDestroy(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    destroy((Host *)(intptr_t)ptr);
}

/* Swap the form's pack in place (docs/SPECIES.md 8): the brain (position, facing, presence) stays; only the
   pictures change. Returns 1 when the new pack and clip table loaded. The old pack is freed. */
JNIEXPORT jint JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nSwap(JNIEnv *env, jclass cls, jlong ptr, jbyteArray packBits,
                                          jbyteArray clipsBits, jint w, jint hgt, jint dpi, jint refresh_us)
{
    Host *h = (Host *)(intptr_t)ptr;
    jbyte *pack, *clips;
    jsize packLen, clipsLen;
    void *copy;
    char *clipsCopy;
    int ok;
    (void)cls;
    if (!h || !h->core || !packBits || !clipsBits) return 0;
    packLen = (*env)->GetArrayLength(env, packBits);
    clipsLen = (*env)->GetArrayLength(env, clipsBits);
    if (packLen <= 0 || clipsLen <= 0) return 0;
    copy = malloc((size_t)packLen);
    clipsCopy = (char *)malloc((size_t)clipsLen);
    if (!copy || !clipsCopy) { free(copy); free(clipsCopy); return 0; }
    pack = (*env)->GetByteArrayElements(env, packBits, NULL);
    clips = (*env)->GetByteArrayElements(env, clipsBits, NULL);
    if (!pack || !clips) {
        if (pack) (*env)->ReleaseByteArrayElements(env, packBits, pack, JNI_ABORT);
        if (clips) (*env)->ReleaseByteArrayElements(env, clipsBits, clips, JNI_ABORT);
        free(copy);
        free(clipsCopy);
        return 0;
    }
    memcpy(copy, pack, (size_t)packLen);
    memcpy(clipsCopy, clips, (size_t)clipsLen);
    (*env)->ReleaseByteArrayElements(env, packBits, pack, JNI_ABORT);
    (*env)->ReleaseByteArrayElements(env, clipsBits, clips, JNI_ABORT);
    if ((size_t)w * hgt > h->cap) {   // forms differ in size (egg, baby, partner): the paint buffers must fit
        uint32_t *na = (uint32_t *)malloc((size_t)w * hgt * 4), *nb = (uint32_t *)malloc((size_t)w * hgt * 4);
        if (!na || !nb) { free(na); free(nb); free(copy); free(clipsCopy); return 0; }
        free(h->a);
        free(h->b);
        h->a = na;
        h->b = nb;
        h->cap = (size_t)w * hgt;
    }
    tm_core_set_metrics(h->core, w, hgt, dpi, (uint32_t)refresh_us);
    ok = tm_core_load_motion(h->core, copy, (size_t)packLen, w, hgt, inflate_block, h);
    if (ok) ok = tm_core_load_species(h->core, clipsCopy, (size_t)clipsLen);
    if (!ok) {
        // The failed load left the core with no pack: put the form that was showing back so it keeps painting.
        free(copy);
        free(clipsCopy);
        if (h->pack && h->clips) {
            if (tm_core_load_motion(h->core, h->pack, h->pack_len, h->w, h->h, inflate_block, h))
                tm_core_load_species(h->core, h->clips, h->clips_len);
        }
        return 0;
    }
    free(h->pack);
    free(h->clips);
    h->pack = copy;
    h->pack_len = (size_t)packLen;
    h->clips = clipsCopy;
    h->clips_len = (size_t)clipsLen;
    h->w = w;
    h->h = hgt;
    h->dpi = dpi;
    h->painted = 0;
    h->frame2 = -1;
    return 1;
}

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nWork(JNIEnv *env, jclass cls, jlong ptr, jintArray rect)
{
    (void)cls;
    rects(env, (Host *)(intptr_t)ptr, rect);
}

/* premultiplied BGRA (0xAARRGGBB) -> Android RGBA_8888 memory (R,G,B,A bytes = 0xAABBGGRR) */
static inline uint32_t swap_rb(uint32_t v) { return (v & 0xff00ff00u) | ((v >> 16) & 0xffu) | ((v & 0xffu) << 16); }

/* one refresh: out = {visible, x, y, opacity, teleport effect drawing or -1}; paints into the bitmap when the picture changed and returns 1 then */
JNIEXPORT jint JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nTick(JNIEnv *env, jclass cls, jlong ptr, jobject bitmap, jintArray out)
{
    Host *h = (Host *)(intptr_t)ptr;
    TmFrame f;
    jint o[10];
    AndroidBitmapInfo info;
    void *dst;
    int changed, ok, blend, i;
    (void)cls;
    tm_core_tick(h->core, &f);
    /* the window goes to the pixel anchor (it follows walks and drags); the core is told so */
    o[0] = f.visible; o[1] = f.walk_at_x; o[2] = f.walk_at_y; o[3] = f.opacity; o[4] = f.fx;
    /* the effect's sheet, the white tint and the growth of an evolution (tailmon_core.h TmFrame, docs/ANIMATION.md 7) */
    o[5] = f.fx_sheet; o[6] = f.white; o[7] = f.scale; o[8] = f.scale_ox; o[9] = f.scale_oy;
    if (f.visible) tm_core_set_pet_at(h->core, f.walk_at_x, f.walk_at_y);
    (*env)->SetIntArrayRegion(env, out, 0, 10, o);
    if (!f.visible) return 0;
    blend = f.frame2 >= 0 && f.dissolve > 0;
    changed = !h->painted || f.frame != h->frame || f.frame2 != h->frame2 || f.mirrored != h->mirrored ||
              (blend && (f.dissolve != h->dissolve || f.mirrored2 != h->mirrored2));
    if (!changed) return 0;
    ok = tm_motion_paint(h->core, f.frame, f.mirrored, h->a, h->w, h->h);
    if (ok && blend) ok = tm_motion_paint(h->core, (uint32_t)f.frame2, f.mirrored2, h->b, h->w, h->h);
    if (!ok) return 0;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || (int)info.width != h->w || (int)info.height != h->h) return 0;
    if (AndroidBitmap_lockPixels(env, bitmap, &dst) != ANDROID_BITMAP_RESULT_SUCCESS) return 0;
    for (i = 0; i < h->h; ++i) {
        uint32_t *row = (uint32_t *)((uint8_t *)dst + (size_t)i * info.stride);
        const uint32_t *pa = h->a + (size_t)i * h->w, *pb = h->b + (size_t)i * h->w;
        int x;
        if (blend) {
            uint32_t wb = f.dissolve > 256 ? 256 : f.dissolve, wa = 256 - wb;
            for (x = 0; x < h->w; ++x) {
                uint32_t p = pa[x], q = pb[x];
                uint32_t rb = (((p & 0x00ff00ffu) * wa + (q & 0x00ff00ffu) * wb) >> 8) & 0x00ff00ffu;
                uint32_t ag = (((p >> 8) & 0x00ff00ffu) * wa + ((q >> 8) & 0x00ff00ffu) * wb) & 0xff00ff00u;
                row[x] = swap_rb(rb | ag);
            }
        } else {
            for (x = 0; x < h->w; ++x) row[x] = swap_rb(pa[x]);
        }
    }
    AndroidBitmap_unlockPixels(env, bitmap);
    h->frame = f.frame; h->frame2 = f.frame2; h->dissolve = f.dissolve; h->mirrored = f.mirrored; h->mirrored2 = f.mirrored2; h->painted = 1;
    return 1;
}

/* finger in screen coordinates: 0 down, 1 move, 2 up or cancel */
JNIEXPORT jboolean JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nTouch(JNIEnv *env, jclass cls, jlong ptr, jint what, jint x, jint y)
{
    Host *h = (Host *)(intptr_t)ptr;
    (void)env; (void)cls;
    h->px = x; h->py = y;
    if (what == 0) { h->down = 1; tm_core_press(h->core, x, y, 0); }
    else if (what == 1) tm_core_drag(h->core, x, y);
    else if (h->down) {
        h->down = 0;
        return tm_core_release(h->core, x, y) ? JNI_TRUE : JNI_FALSE;
    }
    return JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nSave(JNIEnv *env, jclass cls, jlong ptr)
{
    char buf[TM_STATE_MAX];
    (void)cls;
    if (!tm_core_save_state(((Host *)(intptr_t)ptr)->core, buf, sizeof(buf))) return (*env)->NewStringUTF(env, "");
    buf[sizeof(buf) - 1] = 0;
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT jboolean JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nLoad(JNIEnv *env, jclass cls, jlong ptr, jstring json)
{
    const char *s;
    int ok;
    (void)cls;
    if (!json) return JNI_FALSE;
    s = (*env)->GetStringUTFChars(env, json, NULL);
    if (!s) return JNI_FALSE;
    ok = tm_core_load_state(((Host *)(intptr_t)ptr)->core, s);
    (*env)->ReleaseStringUTFChars(env, json, s);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nLeave(JNIEnv *env, jclass cls, jlong ptr, jboolean teleport)
{
    (void)env; (void)cls;
    TmCore *core = ((Host *)(intptr_t)ptr)->core;
    if (teleport) tm_core_leave(core); else tm_core_vanish(core);
}

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nArrive(JNIEnv *env, jclass cls, jlong ptr, jboolean teleport)
{
    (void)env; (void)cls;
    TmCore *core = ((Host *)(intptr_t)ptr)->core;
    if (teleport) tm_core_arrive(core, -1); else tm_core_resume_here(core);
}

/* The account's pet switches (document `pet`, the PC's [secretary] roam / play): 이동 멈춤 / 자유 이동 keeps
   her put while roam is off; play off stops exploring, scampers and pointer play. */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nFlags(JNIEnv *env, jclass cls, jlong ptr, jboolean roam, jboolean play)
{
    (void)env; (void)cls;
    tm_core_set_flags(((Host *)(intptr_t)ptr)->core, 1, 1, roam ? 1 : 0, play ? 1 : 0, 1, 1);
}

/* The screen came on after being dark for `ms` (the loop does not run meanwhile): she sleeps through a long dark
   spell, then wakes and greets once (tm_core_user_back). */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nBack(JNIEnv *env, jclass cls, jlong ptr, jlong ms)
{
    (void)env; (void)cls;
    tm_core_user_back(((Host *)(intptr_t)ptr)->core, ms < 0 ? 0u : ms > 0x7fffffffL ? 0x7fffffffu : (uint32_t)ms);
}

JNIEXPORT jboolean JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nSleeping(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    return tm_core_sleeping(((Host *)(intptr_t)ptr)->core) ? JNI_TRUE : JNI_FALSE;
}

/* Her bag of files (tailmon_core.h tm_core_parcel; docs/SERVER.md "Parcels"): phase 1 she puts it on, 3 she wears it already,
   2 she takes it off, 0 ends the phase. nParcelState: 0 no phase, 1 its clip plays, 2 it has played. */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nParcel(JNIEnv *env, jclass cls, jlong ptr, jint phase)
{
    (void)env; (void)cls;
    tm_core_parcel(((Host *)(intptr_t)ptr)->core, phase);
}

JNIEXPORT jint JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nParcelState(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    return tm_core_parcel_state(((Host *)(intptr_t)ptr)->core);
}

/* The 날씨 기분 module's mood (docs/SERVER.md "Modules"): 0 none, 1 a clear day, 2 rain. Only reweights what she already does. */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nWeather(JNIEnv *env, jclass cls, jlong ptr, jint kind)
{
    (void)env; (void)cls;
    tm_core_set_weather(((Host *)(intptr_t)ptr)->core, kind);
}

/* The surroundings (tailmon_core.h TM_AMB_*): 1 music, 4 night mode, 8 hungry. Only reweights what she already does. */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nAmbient(JNIEnv *env, jclass cls, jlong ptr, jint mask)
{
    (void)env; (void)cls;
    tm_core_set_ambient(((Host *)(intptr_t)ptr)->core, (unsigned)mask);
}

/* The bubble opened or closed beside her: while it is open she stops (a walk brakes to its stride seam) and starts
   nothing new, as on the PC (Kim 2026-12-02: "when menu is opened (chat bubble), don't let aimon move around") */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nBubble(JNIEnv *env, jclass cls, jlong ptr, jboolean open)
{
    (void)env; (void)cls;
    ((Host *)(intptr_t)ptr)->bubble = open ? 1 : 0;
}

/* A form switch with the teleport (tailmon_core.h tm_core_morph_*; Kim 2026-12-03: every Aimon teleports with the
   effect): the old form teleports out and holds faded out, TailmonBrain swaps the pack once ready, the new one
   teleports in at the same spot. */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nMorphOut(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    tm_core_morph_out(((Host *)(intptr_t)ptr)->core);
}

/* the same pet grew a stage (docs/ANIMATION.md 7): the evolution instead of the teleport; the rest of the switch is
   the same (nMorphReady, nMorphIn) */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nEvolveOut(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    tm_core_evolve_out(((Host *)(intptr_t)ptr)->core);
}

JNIEXPORT jboolean JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nMorphReady(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    return tm_core_morph_ready(((Host *)(intptr_t)ptr)->core) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nMorphing(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    return tm_core_morphing(((Host *)(intptr_t)ptr)->core) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nMorphIn(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    tm_core_morph_in(((Host *)(intptr_t)ptr)->core);
}

/* The summon widget's picture (SummonWidget.java): the shown form's standing drawing into `bitmap` (her size,
   RGBA_8888). JNI_FALSE without species or a bitmap of another size. */
JNIEXPORT jboolean JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nStill(JNIEnv *env, jclass cls, jlong ptr, jobject bitmap)
{
    Host *h = (Host *)(intptr_t)ptr;
    AndroidBitmapInfo info;
    void *dst;
    int frame, i, x;
    (void)cls;
    if (!h || !h->core || (frame = tm_core_still_frame(h->core)) < 0) return JNI_FALSE;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || (int)info.width != h->w || (int)info.height != h->h) return JNI_FALSE;
    if (!tm_motion_paint(h->core, (uint32_t)frame, 0, h->b, h->w, h->h)) return JNI_FALSE;
    if (AndroidBitmap_lockPixels(env, bitmap, &dst) != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;
    for (i = 0; i < h->h; ++i) {
        uint32_t *row = (uint32_t *)((uint8_t *)dst + (size_t)i * info.stride);
        const uint32_t *pb = h->b + (size_t)i * h->w;
        for (x = 0; x < h->w; ++x) row[x] = swap_rb(pb[x]);
    }
    AndroidBitmap_unlockPixels(env, bitmap);
    h->painted = 0;   /* b held a blend frame: the next tick paints in full */
    return JNI_TRUE;
}

/* moves her window's top-left to (x, y) without making it her home (a form switch keeps her feet in place) */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nMove(JNIEnv *env, jclass cls, jlong ptr, jint x, jint y)
{
    (void)env; (void)cls;
    tm_core_set_position(((Host *)(intptr_t)ptr)->core, x, y);
}

/* 제자리로: put her at (x, y) and make it her home, as the PC bubble does */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nPlace(JNIEnv *env, jclass cls, jlong ptr, jint x, jint y)
{
    (void)env; (void)cls;
    tm_core_set_position(((Host *)(intptr_t)ptr)->core, x, y);
}
