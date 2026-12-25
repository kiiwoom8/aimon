// scrollmark.c - brief thin frame around the picked area when a scroll or
// top/bottom jump is redirected away from the pointer.
// One layered, click-through, no-activate, topmost window on the UI thread,
// driven by WM_APP_SCROLL_MARK posted from the movement thread. No UIA and no
// SendMessage. Fades out over ~450 ms; suppresses repeats for the same rect
// until SM_QUIET_MS of quiet on that rect.
#include "common.h"
#include <stdlib.h>
#include <string.h>

#define SCROLLMARK_CLASS L"AimonScrollMark"
#define SM_TIMER_ID      1
#define SM_FRAME_MS      16
#define SM_HOLD_MS       90
#define SM_TOTAL_MS      450
// Guess: flash again on the same rect only after this much quiet between
// redirected presses (refreshed on every request, shown or suppressed).
#define SM_QUIET_MS      8000
#define SM_MAX_DIM       8192
#define SM_PEAK_ALPHA    224

static HWND  g_wnd;
static RECT  g_last_rc;
static DWORD g_last_tick;
static BOOL  g_has_last;
static DWORD g_start_tick;

// Any thread: posts a copy of rc to the main window (UI thread frees it).
void scrollmark_post(const RECT *rc)
{
    HWND wnd = g_main_wnd;
    RECT *copy;

    if (!g_cfg.scroll_frame || !rc || !wnd ||
        rc->right <= rc->left || rc->bottom <= rc->top)
        return;
    copy = (RECT *)malloc(sizeof(*copy));
    if (!copy)
        return;
    *copy = *rc;
    if (!PostMessageW(wnd, WM_APP_SCROLL_MARK, 0, (LPARAM)copy))
        free(copy);
}

static DWORD premul_bgra(BYTE r, BYTE g, BYTE b, BYTE a)
{
    DWORD pr = ((DWORD)r * a + 127) / 255;
    DWORD pg = ((DWORD)g * a + 127) / 255;
    DWORD pb = ((DWORD)b * a + 127) / 255;
    return ((DWORD)a << 24) | (pr << 16) | (pg << 8) | pb;
}

static DWORD accent_pixel(void)
{
    static const DWORD rgb[6] = {
        0x2BC4A9u, // teal (AT_NOTICE_ON)
        0x66A3F5u, // blue
        0xA68BEAu, // violet
        0xE482B4u, // pink
        0xF09D5Eu, // orange
        0x7AC479u  // green
    };
    int idx = g_cfg.secretary_accent;
    DWORD c;

    if (idx < 0 || idx > 5)
        idx = 0;
    c = rgb[idx];
    return premul_bgra((BYTE)((c >> 16) & 0xFF),
                       (BYTE)((c >> 8) & 0xFF),
                       (BYTE)(c & 0xFF), 235);
}

static void paint_frame_pixels(DWORD *px, int w, int h, int bw)
{
    DWORD outer = premul_bgra(0, 0, 0, 105);
    DWORD inner = accent_pixel();
    int halo = (w > 2 * bw + 4 && h > 2 * bw + 4) ? 1 : 0;
    int x, y;

    // Outer 1 px dark halo for contrast on light backgrounds.
    if (halo) {
        for (x = 1; x < w - 1; ++x) {
            px[x] = outer;
            px[(size_t)(h - 1) * (size_t)w + (size_t)x] = outer;
        }
        for (y = 1; y < h - 1; ++y) {
            px[(size_t)y * (size_t)w] = outer;
            px[(size_t)y * (size_t)w + (size_t)(w - 1)] = outer;
        }
    }

    // Crisp accent border of width bw inside the halo.
    {
        int x0 = halo, y0 = halo;
        int x1 = w - halo, y1 = h - halo;
        int t;

        for (t = 0; t < bw; ++t) {
            int top = y0 + t, bot = y1 - 1 - t;
            int lft = x0 + t, rgt = x1 - 1 - t;
            if (top > bot || lft > rgt)
                break;
            for (x = lft; x <= rgt; ++x) {
                px[(size_t)top * (size_t)w + (size_t)x] = inner;
                px[(size_t)bot * (size_t)w + (size_t)x] = inner;
            }
            for (y = top; y <= bot; ++y) {
                px[(size_t)y * (size_t)w + (size_t)lft] = inner;
                px[(size_t)y * (size_t)w + (size_t)rgt] = inner;
            }
        }
        // Soften the 4 outer accent corner pixels slightly.
        if (halo && x1 - x0 >= 4 && y1 - y0 >= 4) {
            DWORD soft = premul_bgra(0, 0, 0, 55);
            px[(size_t)y0 * (size_t)w + (size_t)x0] = soft;
            px[(size_t)y0 * (size_t)w + (size_t)(x1 - 1)] = soft;
            px[(size_t)(y1 - 1) * (size_t)w + (size_t)x0] = soft;
            px[(size_t)(y1 - 1) * (size_t)w + (size_t)(x1 - 1)] = soft;
        }
    }
}

static void hide_now(void)
{
    if (g_wnd) {
        KillTimer(g_wnd, SM_TIMER_ID);
        ShowWindow(g_wnd, SW_HIDE);
    }
}

static LRESULT CALLBACK scrollmark_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (wp == SM_TIMER_ID) {
            DWORD age = GetTickCount() - g_start_tick;

            if (age >= SM_TOTAL_MS) {
                hide_now();
                return 0;
            }
            if (age > SM_HOLD_MS) {
                double u = (double)(age - SM_HOLD_MS) /
                           (double)(SM_TOTAL_MS - SM_HOLD_MS);
                double fade = (1.0 - u) * (1.0 - u);
                BYTE alpha = (BYTE)(SM_PEAK_ALPHA * fade + 0.5);
                BLENDFUNCTION blend = { AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };

                if (alpha == 0) {
                    hide_now();
                    return 0;
                }
                UpdateLayeredWindow(hwnd, NULL, NULL, NULL, NULL, NULL,
                                    0, &blend, ULW_ALPHA);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL ensure_window(void)
{
    WNDCLASSW cls;

    if (g_wnd)
        return TRUE;
    ZeroMemory(&cls, sizeof(cls));
    cls.lpfnWndProc = scrollmark_proc;
    cls.hInstance = g_hinst;
    cls.lpszClassName = SCROLLMARK_CLASS;
    RegisterClassW(&cls);
    g_wnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        SCROLLMARK_CLASS, L"", WS_POPUP, 0, 0, 1, 1,
        NULL, NULL, g_hinst, NULL);
    if (!g_wnd) {
        app_log(L"scrollmark: no window (%lu)", GetLastError());
        return FALSE;
    }
    return TRUE;
}

static BOOL upload_frame(const RECT *r, int bw)
{
    int w = r->right - r->left;
    int h = r->bottom - r->top;
    BITMAPINFO bi;
    HDC dc;
    HBITMAP dib;
    HGDIOBJ old;
    DWORD *pixels = NULL;
    POINT pos = { r->left, r->top };
    POINT src = { 0, 0 };
    SIZE sz = { w, h };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, SM_PEAK_ALPHA, AC_SRC_ALPHA };
    BOOL ok;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    dc = CreateCompatibleDC(NULL);
    if (!dc)
        return FALSE;
    dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
    if (!dib || !pixels) {
        if (dib)
            DeleteObject(dib);
        DeleteDC(dc);
        return FALSE;
    }
    old = SelectObject(dc, dib);
    ZeroMemory(pixels, (size_t)w * (size_t)h * 4);
    paint_frame_pixels(pixels, w, h, bw);
    ok = UpdateLayeredWindow(g_wnd, NULL, &pos, &sz, dc, &src, 0, &blend,
                             ULW_ALPHA);
    SelectObject(dc, old);
    DeleteObject(dib);
    DeleteDC(dc);
    if (!ok)
        app_log(L"scrollmark: UpdateLayeredWindow failed (%lu)", GetLastError());
    return ok;
}

static void scrollmark_show(const RECT *rc)
{
    HMONITOR mon;
    MONITORINFO mi;
    RECT r;
    int w, h, bw;
    UINT dpi;
    DWORD now;

    if (!g_cfg.scroll_frame || !rc ||
        rc->right <= rc->left || rc->bottom <= rc->top)
        return;
    mon = MonitorFromRect(rc, MONITOR_DEFAULTTONEAREST);
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        if (!IntersectRect(&r, rc, &mi.rcMonitor))
            return;
    } else {
        r = *rc;
    }
    w = r.right - r.left;
    h = r.bottom - r.top;
    if (w < 8 || h < 8 || w > SM_MAX_DIM || h > SM_MAX_DIM)
        return;

    now = GetTickCount();
    if (g_has_last && EqualRect(&r, &g_last_rc)) {
        BOOL quiet = (DWORD)(now - g_last_tick) >= SM_QUIET_MS;
        g_last_tick = now;
        if (!quiet)
            return;
    }

    if (!ensure_window())
        return;
    KillTimer(g_wnd, SM_TIMER_ID);
    dpi = mon ? dpi_for_monitor(mon) : 96;
    bw = (int)((2 * dpi + 48) / 96);
    if (bw < 2) bw = 2;
    if (bw > 6) bw = 6;
    if (!upload_frame(&r, bw)) {
        hide_now();
        return;
    }
    g_last_rc = r;
    g_last_tick = now;
    g_has_last = TRUE;
    g_start_tick = now;
    SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(g_wnd, SM_TIMER_ID, SM_FRAME_MS, NULL);
}

void scrollmark_on_msg(LPARAM lp)
{
    RECT *rc = (RECT *)lp;
    if (!rc)
        return;
    scrollmark_show(rc);
    free(rc);
}

void scrollmark_shutdown(void)
{
    if (g_wnd) {
        KillTimer(g_wnd, SM_TIMER_ID);
        DestroyWindow(g_wnd);
        g_wnd = NULL;
    }
    g_has_last = FALSE;
}
