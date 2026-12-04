// Console check of the clipboard <-> PNG helpers of aimon_snap.c (screen send, an image sent with 클립보드 보내기): puts a made-up bitmap
// on the clipboard, saves it as a PNG, checks the file (signature, size, opaque pixels), puts the PNG back as a bitmap and saves it again.
// The clipboard's text is put back at the end. Build and run: `mingw32-make snap-test`.
#include "../common.h"
#include "../aimon_text.h"
#include <gdiplus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

HWND g_main_wnd;
Config g_cfg;
BOOL tailmon_presence_holds(void) { return FALSE; }
BOOL secretary_presence_offscreen(void) { return TRUE; }
void secretary_note_show(const WCHAR *when, const WCHAR *title, int life_ms) { (void)when; (void)title; (void)life_ms; }
void tray_balloon(const WCHAR *title, const WCHAR *text) { (void)title; (void)text; }
const WCHAR *TX(TextId id) { (void)id; return L""; }
BOOL aimon_signed_in(void) { return FALSE; }
BOOL parcel_can_send(void) { return FALSE; }
BOOL parcel_send_path(const WCHAR *path, BOOL phone_only) { (void)path; (void)phone_only; return FALSE; }

static int fails, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static BOOL png_info(const WCHAR *path, UINT *w, UINT *h, BYTE *alpha_at_center, BOOL *sig)
{
    GdiplusStartupInput in = {1, NULL, FALSE, TRUE};
    ULONG_PTR tok;
    GpBitmap *b = NULL;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BYTE head[8] = {0};
    DWORD got = 0;
    ARGB px = 0;
    BOOL ok = FALSE;
    *sig = FALSE;
    if (f != INVALID_HANDLE_VALUE) {
        ReadFile(f, head, 8, &got, NULL);
        CloseHandle(f);
        *sig = got == 8 && memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0;
    }
    GdiplusStartup(&tok, &in, NULL);
    if (GdipCreateBitmapFromFile(path, &b) == Ok) {
        GdipGetImageWidth((GpImage *)b, w);
        GdipGetImageHeight((GpImage *)b, h);
        GdipBitmapGetPixel(b, (INT)(*w / 2), (INT)(*h / 2), &px);
        *alpha_at_center = (BYTE)(px >> 24);
        GdipDisposeImage((GpImage *)b);
        ok = TRUE;
    }
    GdiplusShutdown(tok);
    return ok;
}

int main(void)
{
    WCHAR tmp[MAX_PATH], p1[MAX_PATH], p2[MAX_PATH];
    HDC dc = GetDC(NULL), mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, 64, 48), old;
    WCHAR *saved = NULL;
    UINT w = 0, h = 0;
    BYTE a = 0;
    BOOL sig = FALSE;
    ULONG size;

    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(p1, MAX_PATH, L"%lsaimon-snap-test-1.png", tmp);
    _snwprintf(p2, MAX_PATH, L"%lsaimon-snap-test-2.png", tmp);
    if (OpenClipboard(NULL)) {   // the text on the clipboard now, to put back
        HGLOBAL g = GetClipboardData(CF_UNICODETEXT);
        const WCHAR *t = g ? (const WCHAR *)GlobalLock(g) : NULL;
        if (t) { saved = _wcsdup(t); GlobalUnlock(g); }
        CloseClipboard();
    }
    old = (HBITMAP)SelectObject(mem, bmp);
    {
        HBRUSH red = CreateSolidBrush(RGB(200, 30, 30)), blue = CreateSolidBrush(RGB(30, 30, 200));
        RECT r1 = {0, 0, 32, 48}, r2 = {32, 0, 64, 48};
        FillRect(mem, &r1, red);
        FillRect(mem, &r2, blue);
        DeleteObject(red);
        DeleteObject(blue);
    }
    SelectObject(mem, old);
    CHECK(OpenClipboard(NULL));
    EmptyClipboard();
    CHECK(SetClipboardData(CF_BITMAP, bmp) != NULL);
    CloseClipboard();

    CHECK(snap_clipboard_png(p1));
    CHECK(png_info(p1, &w, &h, &a, &sig));
    CHECK(sig && w == 64 && h == 48 && a == 255);
    {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        CHECK(GetFileAttributesExW(p1, GetFileExInfoStandard, &fa));
        size = fa.nFileSizeLow;
        CHECK(size > 100 && size < 100000);
    }

    CHECK(snap_png_to_clipboard(p1));
    CHECK(IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_DIB));
    CHECK(snap_clipboard_png(p2));
    CHECK(png_info(p2, &w, &h, &a, &sig));
    CHECK(sig && w == 64 && h == 48 && a == 255);

    // no bitmap on the clipboard: the call fails and leaves no file
    CHECK(OpenClipboard(NULL));
    EmptyClipboard();
    CloseClipboard();
    DeleteFileW(p1);
    CHECK(!snap_clipboard_png(p1) && GetFileAttributesW(p1) == INVALID_FILE_ATTRIBUTES);

    if (saved) {   // the clipboard's text back
        size_t bytes = (wcslen(saved) + 1) * sizeof(WCHAR);
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (g && OpenClipboard(NULL)) {
            memcpy(GlobalLock(g), saved, bytes);
            GlobalUnlock(g);
            EmptyClipboard();
            SetClipboardData(CF_UNICODETEXT, g);
            CloseClipboard();
        }
        free(saved);
    }
    DeleteFileW(p2);
    DeleteDC(mem);
    ReleaseDC(NULL, dc);
    printf("snap test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
