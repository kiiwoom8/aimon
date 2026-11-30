/* JNI wrapper around Aimon's portable Tailmon core (tailmon_core.h holds the contract) for the phone
   overlay (TailmonBrain.java). The core runs on the overlay's main thread only. The motion pack is the APK asset
   motion-z.bin, stored uncompressed so AAsset maps it; each block is a zlib stream, inflated with the
   NDK's uncompress(). */
#include <jni.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/bitmap.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "tailmon_core.h"

typedef struct {
    TmCore *core;
    AAsset *asset;
    TmRect work, screen;
    int down;
    int32_t px, py;
    int w, h;
    uint32_t *a, *b;
    uint32_t frame;
    int32_t frame2;
    uint32_t dissolve;
    int mirrored, mirrored2, painted;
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
    if (h->asset) AAsset_close(h->asset);
    free(h->a);
    free(h->b);
    free(h);
}

JNIEXPORT jlong JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nCreate(JNIEnv *env, jclass cls, jobject assets, jint w, jint hgt, jint dpi,
                                         jint refresh_us, jint slop, jintArray rect, jint x, jint y, jint seed)
{
    Host *h = (Host *)calloc(1, sizeof(Host));
    AAssetManager *am = AAssetManager_fromJava(env, assets);
    TmPlatform p;
    const void *pack;
    (void)cls;
    if (!h || !am || w <= 0 || hgt <= 0) { free(h); return 0; }
    h->w = w;
    h->h = hgt;
    h->frame2 = -1;
    rects(env, h, rect);
    h->asset = AAssetManager_open(am, "nyamo-z.vtm", AASSET_MODE_BUFFER);   /* Nyamo, docs/SPECIES.md 8 */
    pack = h->asset ? AAsset_getBuffer(h->asset) : NULL;
    h->a = (uint32_t *)malloc((size_t)w * hgt * 4);
    h->b = (uint32_t *)malloc((size_t)w * hgt * 4);
    if (!pack || !h->a || !h->b) { destroy(h); return 0; }
    memset(&p, 0, sizeof(p));
    p.user = h;
    p.now_ms = now_ms;
    p.local_minutes = local_minutes;
    p.work_area = work_area;
    p.screen_bounds = screen_bounds;
    p.pointer = pointer;
    p.decompress = inflate_block;
    h->core = tm_core_create(&p);
    if (!h->core) { destroy(h); return 0; }
    tm_core_set_touch(h->core, slop);
    tm_core_set_flags(h->core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(h->core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(h->core, w, hgt, dpi, (uint32_t)refresh_us);
    if (!tm_core_load_motion(h->core, pack, (size_t)AAsset_getLength(h->asset), w, hgt, inflate_block, h)) {
        destroy(h);
        return 0;
    }
    {   /* species mode: the clip table picks every picture from the pack */
        AAsset *clips = AAssetManager_open(am, "nyamo.clips", AASSET_MODE_BUFFER);
        const char *text = clips ? (const char *)AAsset_getBuffer(clips) : NULL;
        int ok = text && tm_core_load_species(h->core, text, (size_t)AAsset_getLength(clips));
        if (clips) AAsset_close(clips);
        if (!ok) { destroy(h); return 0; }
    }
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

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nWork(JNIEnv *env, jclass cls, jlong ptr, jintArray rect)
{
    (void)cls;
    rects(env, (Host *)(intptr_t)ptr, rect);
}

/* premultiplied BGRA (0xAARRGGBB) -> Android RGBA_8888 memory (R,G,B,A bytes = 0xAABBGGRR) */
static inline uint32_t swap_rb(uint32_t v) { return (v & 0xff00ff00u) | ((v >> 16) & 0xffu) | ((v & 0xffu) << 16); }

/* one refresh: out = {visible, x, y}; paints into the bitmap when the picture changed and returns 1 then */
JNIEXPORT jint JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nTick(JNIEnv *env, jclass cls, jlong ptr, jobject bitmap, jintArray out)
{
    Host *h = (Host *)(intptr_t)ptr;
    TmFrame f;
    jint o[3];
    AndroidBitmapInfo info;
    void *dst;
    int changed, ok, blend, i;
    (void)cls;
    tm_core_tick(h->core, &f);
    /* the window goes to the pixel anchor (it follows walks, drags and the handoff walk); the core is told so */
    o[0] = f.visible; o[1] = f.walk_at_x; o[2] = f.walk_at_y;
    if (f.visible) tm_core_set_pet_at(h->core, f.walk_at_x, f.walk_at_y);
    (*env)->SetIntArrayRegion(env, out, 0, 3, o);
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
Java_com_kiiwoom8_aimon_TailmonBrain_nLeave(JNIEnv *env, jclass cls, jlong ptr)
{
    (void)env; (void)cls;
    tm_core_leave(((Host *)(intptr_t)ptr)->core);
}

JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nArrive(JNIEnv *env, jclass cls, jlong ptr, jint edge)
{
    (void)env; (void)cls;
    tm_core_arrive(((Host *)(intptr_t)ptr)->core, edge);
}

/* The account's pet switches (document `pet`, the PC's [secretary] roam / play): 이동 멈춤 / 자유 이동 keeps
   her put while roam is off; play off stops exploring, scampers and pointer play. */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nFlags(JNIEnv *env, jclass cls, jlong ptr, jboolean roam, jboolean play)
{
    (void)env; (void)cls;
    tm_core_set_flags(((Host *)(intptr_t)ptr)->core, 1, 1, roam ? 1 : 0, play ? 1 : 0, 1, 1);
}

/* 제자리로: put her at (x, y) and make it her home, as the PC bubble does */
JNIEXPORT void JNICALL
Java_com_kiiwoom8_aimon_TailmonBrain_nPlace(JNIEnv *env, jclass cls, jlong ptr, jint x, jint y)
{
    (void)env; (void)cls;
    tm_core_set_position(((Host *)(intptr_t)ptr)->core, x, y);
}
