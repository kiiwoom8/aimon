// aimon_snap.c - the 화면 보내기 module: snap_hotkey (default Alt+Shift+S) starts Windows' own snipping tool (ShellExecute
// "ms-screenclip:"); a worker waits up to 60 s for a new bitmap on the clipboard (GetClipboardSequenceNumber moves and a bitmap
// format is there), saves it as a PNG in the temp folder (GDI+, aimon-snap-<date>-<time>.png) and the picture goes to the phone as a
// parcel, carried by the pet the way parcels are (aimon_parcel.c parcel_send_path). Also the clipboard <-> PNG helpers of
// aimon_handoff.c (an image sent with 클립보드 보내기 or received from the phone). The keyboard hook only posts HO_OP_SNAP_KEY.
#include "common.h"
#include "aimon_text.h"

#include <objbase.h> // COM property types (PROPID) before the MinGW-w64 GDI+ headers, as secretary.c
#include <gdiplus.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define SNAP_WAIT_MS 60000

typedef struct { BOOL ok; WCHAR path[MAX_PATH]; } SnapResult;

static HANDLE g_thread, g_stop_ev;      // UI
static BOOL g_waiting;                  // UI: a snip was started and not answered yet

// A short card (or the tray balloon while she is away): the snap module's messages.
static void say(const WCHAR *text)
{
    if (tailmon_presence_holds() && !secretary_presence_offscreen()) secretary_note_show(TX(T_MOD_SNAP), text, SECRETARY_NOTE_MS);
    else tray_balloon(TX(T_MOD_SNAP), text);
}

// ---------------------------------------------------------------------------
// The clipboard's bitmap as a PNG (any thread)

static BOOL png_clsid(CLSID *out)
{
    UINT num = 0, size = 0, i;
    ImageCodecInfo *info;
    BOOL found = FALSE;
    if (GdipGetImageEncodersSize(&num, &size) != Ok || size == 0) return FALSE;
    info = (ImageCodecInfo *)malloc(size);
    if (!info) return FALSE;
    if (GdipGetImageEncoders(num, size, info) == Ok)
        for (i = 0; i < num && !found; ++i)
            if (info[i].MimeType && wcscmp(info[i].MimeType, L"image/png") == 0) { *out = info[i].Clsid; found = TRUE; }
    free(info);
    return found;
}

BOOL snap_clipboard_png(const WCHAR *path)
{
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    ULONG_PTR token = 0;
    GpBitmap *bmp = NULL;
    HBITMAP hbm;
    BOOL ok = FALSE, opened = FALSE;
    int tries;
    CLSID png;

    if (GdiplusStartup(&token, &input, NULL) != Ok) return FALSE;
    for (tries = 0; tries < 20 && !opened; ++tries) {
        opened = OpenClipboard(NULL);
        if (!opened) Sleep(25);
    }
    if (!opened) goto done;
    hbm = (HBITMAP)GetClipboardData(CF_BITMAP);   // Windows makes it from a DIB when only that is there
    if (hbm && GdipCreateBitmapFromHBITMAP(hbm, NULL, &bmp) != Ok) bmp = NULL;   // a copy: the clipboard may go now
    CloseClipboard();
    if (!bmp) goto done;
    {   // a screenshot has no transparency, but a 32-bit bitmap may arrive with alpha 0: every pixel opaque
        UINT w = 0, h = 0, y, x;
        BitmapData bd;
        GpRect r;
        GdipGetImageWidth((GpImage *)bmp, &w);
        GdipGetImageHeight((GpImage *)bmp, &h);
        if (w == 0 || h == 0 || w > 16384 || h > 16384) goto done;
        r.X = 0; r.Y = 0; r.Width = (INT)w; r.Height = (INT)h;
        if (GdipBitmapLockBits(bmp, &r, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppARGB, &bd) != Ok) goto done;
        for (y = 0; y < h; ++y) {
            BYTE *row = (BYTE *)bd.Scan0 + (ptrdiff_t)y * bd.Stride;
            for (x = 0; x < w; ++x) row[x * 4 + 3] = 0xFF;
        }
        GdipBitmapUnlockBits(bmp, &bd);
    }
    if (png_clsid(&png) && GdipSaveImageToFile((GpImage *)bmp, path, &png, NULL) == Ok) ok = TRUE;
done:
    if (bmp) GdipDisposeImage((GpImage *)bmp);
    GdiplusShutdown(token);
    if (!ok) DeleteFileW(path);
    return ok;
}

// A picture in memory (w x h, 4 bytes a pixel: blue, green, red, alpha; top-down, alpha NOT premultiplied) as a PNG file. Any thread;
// the screen snipping tool's worker (snip.c) is the user. FALSE (and no file) on a failure.
BOOL snap_argb_png(const BYTE *bgra, int w, int h, const WCHAR *path)
{
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    ULONG_PTR token = 0;
    GpBitmap *bmp = NULL;
    CLSID png;
    BOOL ok = FALSE;
    if (!bgra || w < 1 || h < 1 || w > 32768 || h > 32768 || !path) return FALSE;
    if (GdiplusStartup(&token, &input, NULL) != Ok) return FALSE;
    if (GdipCreateBitmapFromScan0(w, h, w * 4, PixelFormat32bppARGB, (BYTE *)bgra, &bmp) == Ok && png_clsid(&png) &&
        GdipSaveImageToFile((GpImage *)bmp, path, &png, NULL) == Ok)
        ok = TRUE;
    if (bmp) GdipDisposeImage((GpImage *)bmp);
    GdiplusShutdown(token);
    if (!ok) DeleteFileW(path);
    return ok;
}

// A PNG file as the clipboard's bitmap (UI thread). The file is not locked afterwards.
BOOL snap_png_to_clipboard(const WCHAR *path)
{
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    ULONG_PTR token = 0;
    GpBitmap *bmp = NULL;
    HBITMAP hbm = NULL;
    BOOL ok = FALSE;
    int tries;

    if (GdiplusStartup(&token, &input, NULL) != Ok) return FALSE;
    if (GdipCreateBitmapFromFile(path, &bmp) == Ok) {
        if (GdipCreateHBITMAPFromBitmap(bmp, &hbm, 0xFFFFFFFF) != Ok) hbm = NULL;   // on white where it is transparent
        GdipDisposeImage((GpImage *)bmp);
    }
    if (hbm) {
        for (tries = 0; tries < 10; ++tries) {
            if (OpenClipboard(g_main_wnd)) {
                EmptyClipboard();
                if (SetClipboardData(CF_BITMAP, hbm)) ok = TRUE;   // the clipboard owns it now
                CloseClipboard();
                break;
            }
            Sleep(15);
        }
        if (!ok) DeleteObject(hbm);
    }
    GdiplusShutdown(token);
    return ok;
}

// ---------------------------------------------------------------------------
// The wait for a snip

static BOOL has_bitmap(void)
{
    return IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5);
}

static DWORD WINAPI snap_worker(LPVOID param)
{
    DWORD seq = (DWORD)(ULONG_PTR)param, start = GetTickCount();
    SnapResult *r = (SnapResult *)calloc(1, sizeof(SnapResult));
    HANDLE ev = g_stop_ev;

    if (!r) return 0;
    while (GetTickCount() - start < SNAP_WAIT_MS) {
        DWORD now;
        if (WaitForSingleObject(ev, 150) == WAIT_OBJECT_0) { free(r); return 0; }   // the module was switched off or Aimon quits
        now = GetClipboardSequenceNumber();
        if (now == seq) continue;
        seq = now;
        if (!has_bitmap()) continue;   // something else was copied: keep waiting for the snip
        if (WaitForSingleObject(ev, 200) == WAIT_OBJECT_0) { free(r); return 0; }   // the tool finishes writing its formats
        {
            WCHAR dir[MAX_PATH];
            SYSTEMTIME st;
            DWORD n = GetTempPathW(MAX_PATH, dir);
            GetLocalTime(&st);
            if (n == 0 || n >= MAX_PATH) lstrcpynW(dir, L".\\", MAX_PATH);
            _snwprintf(r->path, MAX_PATH, L"%lsaimon-snap-%04d%02d%02d-%02d%02d%02d.png", dir, st.wYear, st.wMonth, st.wDay,
                       st.wHour, st.wMinute, st.wSecond);
            r->path[MAX_PATH - 1] = 0;
        }
        r->ok = snap_clipboard_png(r->path);
        break;
    }
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_HANDOFF, HO_OP_SNAP_DONE, (LPARAM)r)) free(r);
    return 0;
}

// snap_hotkey (from the keyboard hook's post): Windows' snipping tool, then the wait.
void snap_hotkey(void)
{
    INT_PTR rc;
    if (!g_cfg.module_snap || !aimon_signed_in()) return;
    if (g_waiting) { say(TX(T_HO_SNAP_WAIT)); return; }
    if (!parcel_can_send()) { say(TX(T_PC_NOT_HERE)); return; }   // she carries it: she must be here
    if (g_thread) { WaitForSingleObject(g_thread, 0); CloseHandle(g_thread); g_thread = NULL; }
    if (!g_stop_ev) g_stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_stop_ev) return;
    ResetEvent(g_stop_ev);
    rc = (INT_PTR)ShellExecuteW(NULL, L"open", L"ms-screenclip:", NULL, NULL, SW_SHOWNORMAL);
    if (rc <= 32) { say(TX(T_HO_SNAP_FAIL)); return; }
    g_thread = CreateThread(NULL, 0, snap_worker, (LPVOID)(ULONG_PTR)GetClipboardSequenceNumber(), 0, NULL);
    if (!g_thread) { say(TX(T_HO_SNAP_FAIL)); return; }
    g_waiting = TRUE;
    say(TX(T_HO_SNAP_WAIT));
}

void snap_on_msg(WPARAM op, LPARAM lp)
{
    SnapResult *r = (SnapResult *)lp;
    if (op != HO_OP_SNAP_DONE) return;
    g_waiting = FALSE;
    if (!r) return;
    if (!g_cfg.module_snap) {
        DeleteFileW(r->path);
    } else if (!r->path[0]) {
        say(TX(T_HO_SNAP_TIMEOUT));   // nothing was snipped in 60 s
    } else if (!r->ok) {
        say(TX(T_HO_SNAP_FAIL));
    } else if (!parcel_send_path(r->path, TRUE)) {
        DeleteFileW(r->path);
    }
    free(r);
}

void snap_stop(void)
{
    if (g_stop_ev) SetEvent(g_stop_ev);
    if (g_thread) { WaitForSingleObject(g_thread, 2000); CloseHandle(g_thread); g_thread = NULL; }
    g_waiting = FALSE;
    if (g_stop_ev) { CloseHandle(g_stop_ev); g_stop_ev = NULL; }
}
