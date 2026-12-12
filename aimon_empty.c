// The empty-state component shared by the PC panels (aimon_empty.h; docs/DESIGN.md "Empty state").
#include "common.h"
#include "aimon_theme.h"
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <ole2.h>
#include <gdiplus.h>
#include "aimon_draw.h"
#include "aimon_empty.h"

static const WCHAR *const art_name[AE_COUNT] = {L"EMPTY_NOTES", L"EMPTY_ALARMS", L"EMPTY_CALENDAR", L"EMPTY_OFFLINE"};
static GpBitmap *art_bmp[AE_COUNT];
static BOOL art_tried[AE_COUNT];

// The art of one view from its RCDATA resource (NULL while the build has none), kept as a premultiplied bitmap.
static GpBitmap *art_load(int which)
{
    HRSRC res;
    const void *bytes;
    DWORD size;
    HGLOBAL mem;
    IStream *stream = NULL;
    GpBitmap *src = NULL, *own = NULL;
    UINT w = 0, h = 0;
    if (art_tried[which]) return art_bmp[which];
    art_tried[which] = TRUE;
    res = FindResourceW(g_hinst, art_name[which], RT_RCDATA);
    if (!res) return NULL;
    bytes = LockResource(LoadResource(g_hinst, res));
    size = SizeofResource(g_hinst, res);
    if (!bytes || !size) return NULL;
    mem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!mem) return NULL;
    {
        void *p = GlobalLock(mem);
        if (!p) { GlobalFree(mem); return NULL; }
        CopyMemory(p, bytes, size);
        GlobalUnlock(mem);
    }
    if (CreateStreamOnHGlobal(mem, TRUE, &stream) != S_OK) { GlobalFree(mem); return NULL; }
    if (GdipCreateBitmapFromStream(stream, &src) == Ok) {
        GdipGetImageWidth((GpImage *)src, &w);
        GdipGetImageHeight((GpImage *)src, &h);
        if (w && h && GdipCloneBitmapAreaI(0, 0, (INT)w, (INT)h, PixelFormat32bppPARGB, src, &own) == Ok) art_bmp[which] = own;
        GdipDisposeImage((GpImage *)src);
    }
    stream->lpVtbl->Release(stream);
    return art_bmp[which];
}

void aimon_empty_use_placeholders(void)
{
    int i;
    static const WCHAR *const file[AE_COUNT] = {L"assets/ui/pc/empty-notes.png", L"assets/ui/pc/empty-alarms.png",
                                                L"assets/ui/pc/empty-calendar.png", L"assets/ui/pc/empty-offline.png"};
    for (i = 0; i < AE_COUNT; ++i) {
        GpBitmap *bmp = NULL, *src = NULL;
        GpGraphics *g = NULL;
        UINT w = 0, h = 0;
        if (GdipCreateBitmapFromFile(file[i], &src) == Ok) {   // the real art (a tool runs from the repo's folder), as the resource would give it
            GdipGetImageWidth((GpImage *)src, &w);
            GdipGetImageHeight((GpImage *)src, &h);
            if (w && h && GdipCloneBitmapAreaI(0, 0, (INT)w, (INT)h, PixelFormat32bppPARGB, src, &bmp) == Ok) {
                GdipDisposeImage((GpImage *)src);
                art_bmp[i] = bmp;
                art_tried[i] = TRUE;
                continue;
            }
            GdipDisposeImage((GpImage *)src);
            bmp = NULL;
        }
        if (GdipCreateBitmapFromScan0(320, 240, 0, PixelFormat32bppPARGB, NULL, &bmp) != Ok) continue;
        if (GdipGetImageGraphicsContext((GpImage *)bmp, &g) == Ok) {
            GdipGraphicsClear(g, 0x40808080);
            GdipDeleteGraphics(g);
        }
        art_bmp[i] = bmp;
        art_tried[i] = TRUE;
    }
}

static int measure(GpGraphics *g, GpFont *f, GpStringFormat *fmt, const WCHAR *s, int width, int maxlines)
{
    RectF lay = {0, 0, (REAL)width, 10000}, box = {0, 0, 0, 0};
    REAL one = 0;
    double h;
    GdipGetFontHeight(f, g, &one);
    GdipMeasureString(g, s, -1, f, &lay, fmt, &box, NULL, NULL);
    h = box.Height;
    if (h > (double)one * maxlines) h = (double)one * maxlines;
    if (h < (double)one) h = (double)one;
    return (int)(h + 0.99);
}

BOOL aimon_draw_empty(GpGraphics *g, GpSolidFill *br, int which, const RECT *area, const AeStyle *st, const WCHAR *title, const WCHAR *hint)
{
    GpStringFormat *fmt = NULL;
    GpBitmap *art = NULL;
    int aw = area->right - area->left, ah = area->bottom - area->top;
    int w = (int)(AT_EMPTY_W * st->s + 0.5), art_h = (int)(AT_EMPTY_ART_H * st->s + 0.5), art_w = art_h * 4 / 3;
    int gap_art = (int)(AT_EMPTY_GAP * st->s + 0.5), gap_line = (int)(AT_EMPTY_LINE_GAP * st->s + 0.5);
    int th, hh = 0, total, x, y;
    BOOL drawn = FALSE;
    if (w > aw) w = aw;
    if (w <= 0 || ah <= 0 || !title) return FALSE;
    if (GdipCreateStringFormat(StringFormatFlagsLineLimit, 0, &fmt) != Ok) return FALSE;
    GdipSetStringFormatAlign(fmt, StringAlignmentCenter);
    GdipSetStringFormatTrimming(fmt, StringTrimmingEllipsisCharacter);
    th = measure(g, st->title, fmt, title, w, 3);
    if (hint) hh = measure(g, st->line, fmt, hint, w, 4);
    total = th + (hint ? gap_line + hh : 0);
    // the art only when the whole block fits with 24 px above and below (DESIGN.md "Empty state")
    if (which >= 0 && which < AE_COUNT && ah >= total + art_h + gap_art + 2 * (int)(AT_EMPTY_MARGIN * st->s + 0.5)) {
        art = art_load(which);
        if (art) total += art_h + gap_art;
    }
    x = area->left + (aw - w) / 2;
    y = area->top + (ah > total ? (ah - total) / 2 : 0);
    if (art) {
        InterpolationMode old = InterpolationModeDefault;
        PixelOffsetMode po = PixelOffsetModeDefault;
        GdipGetInterpolationMode(g, &old);
        GdipGetPixelOffsetMode(g, &po);
        GdipSetInterpolationMode(g, InterpolationModeHighQualityBicubic);
        GdipSetPixelOffsetMode(g, PixelOffsetModeHalf);
        GdipDrawImageRectI(g, (GpImage *)art, area->left + (aw - art_w) / 2, y, art_w, art_h);
        GdipSetInterpolationMode(g, old);
        GdipSetPixelOffsetMode(g, po);
        y += art_h + gap_art;
        drawn = TRUE;
    }
    {
        RECT t = {x, y, x + w, y + th};
        aimon_draw_drawtext(g, br, st->title, fmt, title, &t, st->ink);
        if (hint) {
            RECT l = {x, t.bottom + gap_line, x + w, t.bottom + gap_line + hh};
            aimon_draw_drawtext(g, br, st->line, fmt, hint, &l, st->ink2);
        }
    }
    GdipDeleteStringFormat(fmt);
    return drawn;
}
