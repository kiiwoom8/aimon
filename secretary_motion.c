// Thin Win32 wrapper over the portable core's VTM3 motion pack player: opens
// the TAILMON_MOTION resource and supplies cabinet.dll's LZMS decoder, then
// forwards every query and paint to the bound Tailmon core.
#include "common.h"
#include "secretary_motion.h"
#include <stdlib.h>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

#define COMPRESS_LZMS 5

static struct {
    TmCore *core;
    HMODULE cabinet;
    HANDLE decoder;
    BOOL (WINAPI *decompress)(HANDLE, const void *, SIZE_T, void *, SIZE_T, SIZE_T *);
    BOOL (WINAPI *close)(HANDLE);
    const void *bytes;   // the mapped resource the core keeps
} wrap;

// Cabinet.dll callback in the shape the core wants.
static int cabinet_decompress(void *user, const void *src, size_t src_len,
                              void *dst, size_t dst_len, size_t *written)
{
    SIZE_T got = 0;
    (void)user;
    if (!wrap.decompress || !wrap.decoder) return 0;
    if (!wrap.decompress(wrap.decoder, src, src_len, dst, dst_len, &got)) return 0;
    *written = (size_t)got;
    return got == dst_len;
}

void secretary_motion_bind(TmCore *core)
{
    wrap.core = core;
}

void secretary_motion_close(void)
{
    if (wrap.decoder && wrap.close) wrap.close(wrap.decoder);
    if (wrap.cabinet) FreeLibrary(wrap.cabinet);
    wrap.decoder = NULL;
    wrap.cabinet = NULL;
    wrap.decompress = NULL;
    wrap.close = NULL;
    wrap.bytes = NULL;
    // The core (owned by secretary.c) destroys its decoded cache itself.
}

static BOOL open_named(HINSTANCE instance, const WCHAR *name, int width, int height);

void secretary_motion_open(HINSTANCE instance, int width, int height)
{
    open_named(instance, L"TAILMON_MOTION", width, height);
}

// The bundled Aimon species (docs/SPECIES.md 8): NYAMO_PACK (VTM3, LZMS) and its clip table NYAMO_CLIPS.
BOOL secretary_motion_open_species(HINSTANCE instance, int width, int height)
{
    HRSRC clips = FindResourceW(instance, L"NYAMO_CLIPS", RT_RCDATA);
    const char *text = clips ? (const char *)LockResource(LoadResource(instance, clips)) : NULL;
    DWORD size = clips ? SizeofResource(instance, clips) : 0;
    if (!text || !size || !open_named(instance, L"NYAMO_PACK", width, height)) return FALSE;
    if (!tm_core_load_species(wrap.core, text, size)) {
        secretary_motion_close();
        return FALSE;
    }
    return TRUE;
}

static BOOL open_named(HINSTANCE instance, const WCHAR *name, int width, int height)
{
    HRSRC resource = FindResourceW(instance, name, RT_RCDATA);
    const void *bytes = resource ? LockResource(LoadResource(instance, resource)) : NULL;
    DWORD size = resource ? SizeofResource(instance, resource) : 0;
    BOOL (WINAPI *create)(DWORD, void *, HANDLE *);

    secretary_motion_close();
    if (!bytes || !size || !wrap.core) return FALSE;
    wrap.cabinet = LoadLibraryExW(L"cabinet.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!wrap.cabinet) return FALSE;
    create = (void *)GetProcAddress(wrap.cabinet, "CreateDecompressor");
    wrap.decompress = (void *)GetProcAddress(wrap.cabinet, "Decompress");
    wrap.close = (void *)GetProcAddress(wrap.cabinet, "CloseDecompressor");
    if (!create || !wrap.decompress || !wrap.close || !create(COMPRESS_LZMS, NULL, &wrap.decoder)) {
        secretary_motion_close();
        return FALSE;
    }
    if (!tm_core_load_motion(wrap.core, bytes, size, width, height, cabinet_decompress, NULL)) {
        secretary_motion_close();
        return FALSE;
    }
    wrap.bytes = bytes;
    return TRUE;
}

SecretaryMotion secretary_motion_find(int from, int to, int pose_count)
{
    if (!wrap.core) return (SecretaryMotion){0};
    return tm_motion_find(wrap.core, from, to, pose_count);
}

unsigned secretary_motion_routine_count(void)
{
    return wrap.core ? tm_motion_routine_count(wrap.core) : 0;
}

unsigned secretary_motion_routine_frame_ms(void)
{
    return wrap.core ? tm_motion_routine_frame_ms(wrap.core) : 0;
}

SecretaryMotion secretary_motion_routine(unsigned number)
{
    if (!wrap.core) return (SecretaryMotion){0};
    return tm_motion_routine(wrap.core, number);
}

unsigned secretary_motion_bridge_count(void)
{
    return wrap.core ? tm_motion_bridge_count(wrap.core) : 0;
}

SecretaryMotion secretary_motion_bridge(unsigned number)
{
    if (!wrap.core) return (SecretaryMotion){0};
    return tm_motion_bridge(wrap.core, number);
}

// A motion is a slice of the pack; the core paints absolute frame indices, so
// resolve the slice frame and flip first.
static uint32_t absolute(const SecretaryMotion *m, unsigned frame)
{
    return m->first + (m->reverse ? m->count - 1 - frame : frame);
}

void secretary_motion_prepare(SecretaryMotion motion, unsigned frame)
{
    if (!wrap.core || frame >= motion.count) return;
    tm_motion_prepare(wrap.core, absolute(&motion, frame));
}

BOOL secretary_motion_paint(SecretaryMotion motion, unsigned frame, DWORD *pixels)
{
    if (!wrap.core || frame >= motion.count) return FALSE;
    return tm_motion_paint(wrap.core, absolute(&motion, frame), motion.flip, (uint32_t *)pixels, 0, 0);
}
