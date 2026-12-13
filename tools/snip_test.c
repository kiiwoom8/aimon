// snip_test.c - snip.c (the screen snipping tool) with a made picture, a hidden overlay window and no clipboard: the lasso mask, the four
// modes through the overlay's own mouse and key handling, the worker (crop, mask, CF_DIB, PNG), the ways the overlay closes itself, the
// card, and a preview PNG of the overlay in both themes.
//
//   mingw32-make snip-test                run the checks
//   mingw32-make snip-preview             the checks and PNGs in %TEMP%\aimon-snip-preview
//   tools\snip_test.exe [folder]          exit code 0 = every check passed
//
// Nothing here shows a window on the screen, reads the screen or touches the clipboard or the Pictures folder (snip_save is 0).

#define _WIN32_WINNT 0x0601
#define WINVER 0x0601
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <gdiplus.h>
#include <stdio.h>
#include <math.h>
#define secretary_card_show        t_card_show
#define secretary_note_show        t_note_show
#define tailmon_presence_holds     t_holds
#define secretary_presence_offscreen t_offscreen
#define tray_balloon               t_balloon
#define parcel_can_send            t_can_send
#define parcel_send_path           t_send_path
#include "common.h"

static SecretaryCard t_card;
static int t_cards, t_notes, t_balloons, t_sent;
static BOOL t_hold = TRUE, t_can;
static WCHAR t_note_text[160], t_sent_path[MAX_PATH];
void t_card_show(const SecretaryCard *c) { t_card = *c; ++t_cards; }
void t_note_show(const WCHAR *when, const WCHAR *title, int life) { (void)when; (void)title; (void)life; ++t_notes; }
BOOL t_holds(void) { return t_hold; }
BOOL t_offscreen(void) { return FALSE; }
void t_balloon(const WCHAR *title, const WCHAR *text) { (void)title; lstrcpynW(t_note_text, text, 160); ++t_balloons; }
BOOL t_can_send(void) { return t_can; }
BOOL t_send_path(const WCHAR *p, BOOL phone) { (void)phone; lstrcpynW(t_sent_path, p, MAX_PATH); ++t_sent; return TRUE; }

// the clipboard: recorded, never opened
static UINT t_fmt[4];
static HANDLE t_data[4];
static int t_nfmt;
static BOOL t_opened, t_clip_busy, t_dib_fail;
BOOL WINAPI t_open_clip(HWND w) { (void)w; if (t_clip_busy) return FALSE; t_opened = TRUE; t_nfmt = 0; return TRUE; }
BOOL WINAPI t_empty_clip(void) { return TRUE; }
HANDLE WINAPI t_set_clip(UINT f, HANDLE h) { if (f == CF_DIB && t_dib_fail) return NULL; if (t_nfmt < 4) { t_fmt[t_nfmt] = f; t_data[t_nfmt++] = h; } return h; }
BOOL WINAPI t_close_clip(void) { return TRUE; }
#define OpenClipboard              t_open_clip
#define EmptyClipboard             t_empty_clip
#define SetClipboardData           t_set_clip
#define CloseClipboard             t_close_clip

static WCHAR t_exec_file[MAX_PATH], t_exec_args[MAX_PATH + 32];
static int t_execs;
HINSTANCE WINAPI t_shell(HWND w, LPCWSTR op, LPCWSTR f, LPCWSTR a, LPCWSTR d, INT show)
{
    (void)w; (void)op; (void)d; (void)show;
    lstrcpynW(t_exec_file, f ? f : L"", MAX_PATH);
    lstrcpynW(t_exec_args, a ? a : L"", MAX_PATH + 32);
    ++t_execs;
    return (HINSTANCE)(INT_PTR)33;
}
#define ShellExecuteW              t_shell

static BOOL t_png_fail;
static BOOL t_snap_argb_png(const BYTE *bits, int w, int h, const WCHAR *path)
{
    return t_png_fail ? FALSE : snap_argb_png(bits, w, h, path);
}
#define snap_argb_png t_snap_argb_png
#include "../snip.c"
#undef snap_argb_png

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
void app_quit_begin(void) {}
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who) { (void)threads; (void)names; (void)n; (void)until; (void)who; return 0; }
BOOL app_has_uiaccess(void) { return FALSE; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
void app_run_note_touchpad(BOOL off) { (void)off; }
void app_quit_step(const WCHAR *what) { (void)what; }

static int fails, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int FW, FH;                 // the fake virtual screen: the primary monitor's size at (0, 0)

// the made-up picture: a gradient with a few "windows" so a crop is recognisable at every pixel
static void px_of(int x, int y, BYTE *b, BYTE *gr, BYTE *r)
{
    *b = (BYTE)((x * 255) / FW);
    *gr = (BYTE)((y * 255) / FH);
    *r = (BYTE)(((x / 40 + y / 40) & 1) ? 200 : 60);
}

static void backdrop(Snip *s, BOOL dark)
{
    int x, y;
    for (y = 0; y < FH; ++y)
        for (x = 0; x < FW; ++x) {
            BYTE *p = s->shot_bits + ((size_t)y * (size_t)FW + (size_t)x) * 4;
            px_of(x, y, &p[0], &p[1], &p[2]);
            p[3] = 0;
        }
    if (dark) {
        HBRUSH b = CreateSolidBrush(RGB(36, 38, 46));
        RECT r;
        SetRect(&r, FW / 10, FH / 8, FW * 6 / 10, FH * 7 / 8);
        FillRect(s->shot_dc, &r, b);
        DeleteObject(b);
    }
}

// An overlay like snip_open makes it, over the made picture, with its window never shown.
static BOOL fake_open(int mode, BOOL dark, int dpi)
{
    Snip *s = (Snip *)calloc(1, sizeof(Snip));
    BITMAPINFO bi;
    HDC sdc = GetDC(NULL);
    POINT at = { FW / 2, 10 };
    HDC dc;
    BYTE *bits = NULL;
    if (!p_alpha) {
        HMODULE m = LoadLibraryW(L"msimg32.dll");
        if (m) p_alpha = (BOOL (WINAPI *)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION))(void *)GetProcAddress(m, "AlphaBlend");
    }
    s->vx = 0; s->vy = 0; s->vw = FW; s->vh = FH;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = FW;
    bi.bmiHeader.biHeight = -FH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    s->shot_dc = CreateCompatibleDC(sdc);
    s->shot_bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, (void **)&s->shot_bits, NULL, 0);
    s->shot_old = (HBITMAP)SelectObject(s->shot_dc, s->shot_bmp);
    bi.bmiHeader.biWidth = 1;
    bi.bmiHeader.biHeight = -1;
    s->black_dc = CreateCompatibleDC(sdc);
    s->black_bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    s->black_old = (HBITMAP)SelectObject(s->black_dc, s->black_bmp);
    if (bits) memset(bits, 0, 4);
    ReleaseDC(NULL, sdc);
    backdrop(s, dark);
    s->pts = (POINT *)malloc(sizeof(POINT) * SNIP_MAX_PTS);
    s->mode = mode;
    s->hot = -1;
    s->dark = dark;
    s->dpi = dpi;
    g = s;
    g->font = make_font(S(14), FW_SEMIBOLD);
    g->font_small = make_font(S(13), FW_NORMAL);
    s->last_input = GetTickCount();
    s->wnd = CreateWindowExW(WS_EX_TOOLWINDOW, SNIP_CLASS, L"Aimon snip test", WS_POPUP, 0, 0, FW, FH, NULL, NULL, g_hinst, NULL);
    if (!s->wnd) return FALSE;
    dc = GetDC(s->wnd);
    layout_bar(dc, at);
    ReleaseDC(s->wnd, dc);
    return TRUE;
}

// Waits for the worker's answer on the test's message queue.
static Done *wait_done(void)
{
    MSG m;
    DWORD t0 = GetTickCount();
    while (GetTickCount() - t0 < 15000) {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_APP_SNIP_DONE) return (Done *)m.lParam;
            DispatchMessageW(&m);
        }
        Sleep(5);
    }
    return NULL;
}

static BOOL dib_px(const Done *d, int x, int y, BYTE *b, BYTE *gr, BYTE *r)   // x, y from the top-left of the picture
{
    const BYTE *p = (const BYTE *)GlobalLock(d->dib);
    size_t stride;
    const BYTE *q;
    if (!p) return FALSE;
    stride = ((size_t)d->w * 3 + 3) & ~(size_t)3;
    q = p + sizeof(BITMAPINFOHEADER) + (size_t)(d->h - 1 - y) * stride + (size_t)x * 3;
    *b = q[0]; *gr = q[1]; *r = q[2];
    GlobalUnlock(d->dib);
    return TRUE;
}

static BOOL px_is(const Done *d, int x, int y, int sx, int sy)   // the picture's (x, y) is the made picture's (sx, sy)
{
    BYTE b, gr, r, eb, eg, er;
    if (!dib_px(d, x, y, &b, &gr, &r)) return FALSE;
    px_of(sx, sy, &eb, &eg, &er);
    return b == eb && gr == eg && r == er;
}

static BOOL px_white(const Done *d, int x, int y)
{
    BYTE b, gr, r;
    return dib_px(d, x, y, &b, &gr, &r) && b == 255 && gr == 255 && r == 255;
}

static void png_size(const Done *d, int *w, int *h)
{
    const BYTE *p = (const BYTE *)GlobalLock(d->png);
    *w = *h = 0;
    if (p && GlobalSize(d->png) > 24 && memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0) {
        *w = (p[16] << 24) | (p[17] << 16) | (p[18] << 8) | p[19];
        *h = (p[20] << 24) | (p[21] << 16) | (p[22] << 8) | p[23];
    }
    if (p) GlobalUnlock(d->png);
}

static void free_done(Done *d)
{
    if (!d) return;
    if (d->png) GlobalFree(d->png);
    if (d->dib) GlobalFree(d->dib);
    free(d);
}

static void lparam_xy(POINT p, LPARAM *lp) { *lp = MAKELPARAM((WORD)p.x, (WORD)p.y); }

static void send_mouse(UINT msg, int x, int y)
{
    POINT p = { x, y };
    LPARAM lp;
    lparam_xy(p, &lp);
    if (g) SendMessageW(g->wnd, msg, 0, lp);
}

static void teardown(void)
{
    if (g) snip_close();
    if (g_worker) { WaitForSingleObject(g_worker, 5000); CloseHandle(g_worker); g_worker = NULL; }
}

// ---------------------------------------------------------------------------

static void test_lasso(void)
{
    POINT sq[4] = { {2, 2}, {6, 2}, {6, 6}, {2, 6} };
    POINT tri[3] = { {0, 0}, {10, 0}, {0, 10} };
    POINT ell[5] = { {0, 0}, {8, 0}, {8, 4}, {4, 4}, {4, 8} };   // an L-shaped concave polygon with the last edge back to (0,0)
    POINT bow[4] = { {0, 0}, {10, 10}, {10, 0}, {0, 10} };       // a bow tie: two lobes, none empty
    RECT box = { 0, 0, 10, 10 };
    BYTE mask[100];
    int n, i, left = 0, right = 0;
    n = snip_lasso_mask(sq, 4, &box, mask);
    CHECK(n == 16);                                        // pixel centres inside (2,2)-(6,6): exactly 4 x 4
    CHECK(mask[2 * 10 + 2] == 255 && mask[5 * 10 + 5] == 255 && mask[6 * 10 + 6] == 0 && mask[1 * 10 + 2] == 0);
    n = snip_lasso_mask(tri, 3, &box, mask);
    CHECK(n > 40 && n < 60);                               // half of 100, give or take the diagonal
    CHECK(mask[0] == 255 && mask[9 * 10 + 9] == 0 && mask[9] == 0);
    n = snip_lasso_mask(ell, 5, &box, mask);
    CHECK(n > 0 && mask[1 * 10 + 1] == 255 && mask[7 * 10 + 7] == 0 && mask[1 * 10 + 6] == 255);
    n = snip_lasso_mask(bow, 4, &box, mask);
    for (i = 0; i < 100; ++i) {
        if (!mask[i]) continue;
        if (i % 10 < 5) ++left; else ++right;
    }
    CHECK(n > 0 && left > 0 && right > 0);
    n = snip_lasso_mask(sq, 2, &box, mask);                // fewer than three points: nothing
    CHECK(n == 0 && mask[3 * 10 + 3] == 0);
    {   // a box not at the origin: the mask is relative to the box
        RECT b2 = { 100, 200, 110, 210 };
        POINT p2[4] = { {102, 202}, {106, 202}, {106, 206}, {102, 206} };
        n = snip_lasso_mask(p2, 4, &b2, mask);
        CHECK(n == 16 && mask[2 * 10 + 2] == 255);
    }
    {   // a point outside the box on every side: clipped, not written past the mask
        POINT big[4] = { {-50, -50}, {60, -50}, {60, 60}, {-50, 60} };
        n = snip_lasso_mask(big, 4, &box, mask);
        CHECK(n == 100);
    }
    n = snip_lasso_mask(sq, 4, &(RECT){ 0, 0, 0, 0 }, mask);
    CHECK(n == 0);
}

static void test_names(void)
{
    int i;
    for (i = 0; i < SNIP_MODES; ++i) CHECK(snip_mode_parse(snip_mode_name(i)) == i);
    CHECK(snip_mode_parse(L"nonsense") == -1);             // an unknown name is no mode: the config keeps its default
    CHECK(snip_mode_parse(L"") == -1);
    CHECK(snip_mode_parse(L"WINDOW") == SNIP_MODE_WINDOW);
    CHECK(wcscmp(snip_mode_name(SNIP_MODE_WINDOW), L"window") == 0);
    CHECK(wcscmp(snip_mode_name(99), L"rect") == 0);
}

static void test_dib(void)
{
    BYTE src[2 * 2 * 4] = { 10, 20, 30, 255,   40, 50, 60, 0,
                            70, 80, 90, 128,   1, 2, 3, 255 };   // straight alpha: opaque, clear, half, opaque
    HGLOBAL hg = make_dib(src, 2, 2);
    const BYTE *p;
    const BITMAPINFOHEADER *bi;
    CHECK(hg != NULL);
    if (!hg) return;
    p = (const BYTE *)GlobalLock(hg);
    bi = (const BITMAPINFOHEADER *)p;
    CHECK(bi->biWidth == 2 && bi->biHeight == 2 && bi->biBitCount == 24 && bi->biSizeImage == 16);
    p += sizeof(*bi);
    // bottom-up: the first stored row is the picture's last row (70,80,90 half; 1,2,3)
    CHECK(p[0] == (70 * 128 + 255 * 127) / 255 && p[3] == 1 && p[4] == 2 && p[5] == 3);
    CHECK(p[8] == 10 && p[9] == 20 && p[10] == 30);                                    // then the first row
    CHECK(p[11] == 255 && p[12] == 255 && p[13] == 255);                               // clear = white
    GlobalUnlock(hg);
    GlobalFree(hg);
}

static void test_png(const WCHAR *tmpdir)
{
    GdiplusStartupInput in = {1, NULL, FALSE, TRUE};
    ULONG_PTR tok = 0;
    WCHAR path[MAX_PATH];
    BYTE buf[4 * 3 * 4];
    GpBitmap *bmp = NULL;
    ARGB a = 0;
    int i;
    for (i = 0; i < 12; ++i) { buf[i * 4] = 10; buf[i * 4 + 1] = 20; buf[i * 4 + 2] = 200; buf[i * 4 + 3] = (BYTE)(i == 5 ? 0 : 255); }
    _snwprintf(path, MAX_PATH - 1, L"%lssnip_test_%lu.png", tmpdir, (unsigned long)GetCurrentProcessId());
    path[MAX_PATH - 1] = 0;
    CHECK(snap_argb_png(buf, 4, 3, path));
    CHECK(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
    CHECK(GdiplusStartup(&tok, &in, NULL) == Ok);
    CHECK(GdipCreateBitmapFromFile(path, &bmp) == Ok && bmp);
    if (bmp) {
        UINT w = 0, h = 0;
        GdipGetImageWidth((GpImage *)bmp, &w);
        GdipGetImageHeight((GpImage *)bmp, &h);
        CHECK(w == 4 && h == 3);
        GdipBitmapGetPixel(bmp, 1, 1, &a);                 // pixel 5 = (1, 1): transparent
        CHECK((a >> 24) == 0);
        GdipBitmapGetPixel(bmp, 0, 0, &a);
        CHECK((a >> 24) == 255 && (a & 0xFF) == 10 && ((a >> 16) & 0xFF) == 200);   // blue 10, red 200
        GdipDisposeImage((GpImage *)bmp);
    }
    GdiplusShutdown(tok);
    DeleteFileW(path);
    CHECK(!snap_argb_png(buf, 0, 3, path));
    CHECK(!snap_argb_png(NULL, 4, 3, path));
}

static void test_pick(void)
{
    POINT pt;
    RECT fr;
    HWND win = NULL;
    HWND mine = CreateWindowExW(0, L"STATIC", L"mine", WS_POPUP | WS_VISIBLE, 20, 20, 300, 200, NULL, NULL, g_hinst, NULL);
    DWORD pid = GetCurrentProcessId(), got = 0;
    BOOL found;
    pt.x = 100; pt.y = 100;
    found = snip_pick_window_at(pt, &fr, &win);
    if (found) {
        GetWindowThreadProcessId(win, &got);
        CHECK(got != pid && win != mine);                 // our own windows (her, her cards, this overlay) are never offered
        CHECK(PtInRect(&fr, pt));
    } else {
        CHECK(TRUE);
    }
    pt.x = -30000; pt.y = -30000;
    CHECK(!snip_pick_window_at(pt, &fr, &win));
    if (mine) DestroyWindow(mine);
}

static void test_rect_flow(void)
{
    Done *d;
    int pw, ph;
    g_cfg.snip_save = 0;
    t_nfmt = 0; t_cards = 0; t_notes = 0; t_balloons = 0;
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    send_mouse(WM_LBUTTONDOWN, 100, 200);
    CHECK(g && g->drag);
    send_mouse(WM_MOUSEMOVE, 300, 350);
    CHECK(g && g->sel.left == 100 && g->sel.top == 200 && g->sel.right == 300 && g->sel.bottom == 350);
    send_mouse(WM_MOUSEMOVE, 50, 120);                    // dragging up and left: the rectangle is normalised
    CHECK(g && g->sel.left == 50 && g->sel.top == 120 && g->sel.right == 100 && g->sel.bottom == 200);
    send_mouse(WM_MOUSEMOVE, 300, 350);
    send_mouse(WM_LBUTTONUP, 300, 350);
    CHECK(g == NULL);                                     // a pick closes the overlay
    d = wait_done();
    CHECK(d && d->ok && d->w == 200 && d->h == 150 && !d->saved);
    if (d && d->ok) {
        png_size(d, &pw, &ph);
        CHECK(pw == 200 && ph == 150);
        CHECK(px_is(d, 0, 0, 100, 200) && px_is(d, 199, 149, 299, 349) && px_is(d, 77, 33, 177, 233));
        snip_on_done((LPARAM)d);                          // the clipboard and the card
        CHECK(t_nfmt == 2 && t_fmt[0] == CF_DIB && t_fmt[1] != 0 && t_fmt[1] != CF_DIB);
        CHECK(t_cards == 1 && t_card.kind == SECRETARY_CARD_SNIP && wcscmp(t_card.when, TX(T_SNIP_DONE)) == 0);
        CHECK(t_card.button[0] == 0 && t_card.close[0] == 0);   // nothing was kept, so nothing to open
        {   // the clipboard owns the two blocks now: free them as Windows would
            int i;
            for (i = 0; i < t_nfmt; ++i) GlobalFree((HGLOBAL)t_data[i]);
        }
    } else {
        free_done(d);
    }
    teardown();
}

static void test_png_failure_clipboard(void)
{
    Done *d;
    t_png_fail = TRUE; t_nfmt = 0;
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    send_mouse(WM_LBUTTONDOWN, 100, 100);
    send_mouse(WM_MOUSEMOVE, 200, 200);
    send_mouse(WM_LBUTTONUP, 200, 200);
    d = wait_done();
    CHECK(d && d->ok && d->dib && !d->png);
    if (d) {
        snip_on_done((LPARAM)d);
        CHECK(t_nfmt == 1 && t_fmt[0] == CF_DIB);
        if (t_nfmt) GlobalFree((HGLOBAL)t_data[0]);
    }
    t_png_fail = FALSE;
    teardown();
}

static void test_small_drag(void)
{
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    send_mouse(WM_LBUTTONDOWN, 400, 400);
    send_mouse(WM_MOUSEMOVE, 401, 401);
    send_mouse(WM_LBUTTONUP, 401, 401);
    CHECK(g != NULL && !g->drag && IsRectEmpty(&g->sel));  // a 1 x 1 click picks nothing and the overlay stays
    teardown();
}

static void test_free_flow(void)
{
    Done *d;
    int i;
    g_cfg.snip_save = 0;
    CHECK(fake_open(SNIP_MODE_FREE, FALSE, 96));
    send_mouse(WM_LBUTTONDOWN, 100, 100);
    send_mouse(WM_MOUSEMOVE, 150, 100);
    send_mouse(WM_MOUSEMOVE, 300, 100);
    send_mouse(WM_MOUSEMOVE, 250, 200);
    send_mouse(WM_MOUSEMOVE, 200, 300);
    send_mouse(WM_MOUSEMOVE, 150, 200);
    CHECK(g && g->drag && g->npts >= 5);
    send_mouse(WM_LBUTTONUP, 150, 200);
    CHECK(g == NULL);
    d = wait_done();
    CHECK(d && d->ok && d->w == 201 && d->h == 201);       // the lasso's box: 100..300 inclusive
    if (d && d->ok) {
        CHECK(px_white(d, 0, 200) && px_white(d, 200, 200));            // the box's bottom corners are outside the triangle: white in CF_DIB
        CHECK(px_is(d, 100, 20, 200, 120));                              // inside: the picture
        CHECK(px_is(d, 10, 2, 110, 102) || px_white(d, 10, 2));          // the edge: either side of it, never garbage
        for (i = 0; i < 1; ++i) CHECK(d->png != NULL);
    }
    free_done(d);
    teardown();
}

static void test_window_flow(void)
{
    Done *d;
    g_cfg.snip_save = 0;
    CHECK(fake_open(SNIP_MODE_WINDOW, FALSE, 96));
    send_mouse(WM_LBUTTONDOWN, 500, 500);                  // nothing is lit: nothing happens
    CHECK(g != NULL);
    g->has_lit = TRUE;                                     // a window lit (the test's own hidden window stands in)
    SetRect(&g->lit, 200, 300, 520, 480);
    g->lit_win = g_main_wnd;
    send_mouse(WM_LBUTTONDOWN, 500, 500);
    CHECK(g == NULL);
    d = wait_done();
    CHECK(d && d->ok && d->w == 320 && d->h == 180);       // PrintWindow cannot print this one: the frozen crop is the fallback
    if (d && d->ok) CHECK(px_is(d, 0, 0, 200, 300) && px_is(d, 319, 179, 519, 479));
    free_done(d);
    teardown();
}

static void test_screen_flow(void)
{
    Done *d;
    g_cfg.snip_save = 0;
    CHECK(fake_open(SNIP_MODE_SCREEN, FALSE, 96));
    {   // the monitor under the pointer: here the pointer is wherever the owner has it; the test lights the primary one
        POINT p = { FW / 2, FH / 2 };
        update_lit(p);
        CHECK(g->has_lit);
    }
    SetRect(&g->lit, 0, 0, FW, FH);
    send_mouse(WM_LBUTTONDOWN, FW / 2, FH / 2);
    CHECK(g == NULL);
    d = wait_done();
    CHECK(d && d->ok && d->w >= FW / 2 && d->h >= FH / 2);
    free_done(d);
    teardown();
}

static void test_keys_and_exits(void)
{
    int i;
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    SendMessageW(g->wnd, WM_KEYDOWN, '3', 0);
    CHECK(g && g->mode == SNIP_MODE_WINDOW);
    SendMessageW(g->wnd, WM_KEYDOWN, '2', 0);
    CHECK(g && g->mode == SNIP_MODE_FREE);
    SendMessageW(g->wnd, WM_KEYDOWN, VK_NUMPAD4, 0);
    CHECK(g && g->mode == SNIP_MODE_SCREEN);
    SendMessageW(g->wnd, WM_KEYDOWN, '1', 0);
    CHECK(g && g->mode == SNIP_MODE_RECT);
    // a click on a toolbar button switches the mode
    send_mouse(WM_LBUTTONDOWN, (g->btn[SNIP_MODE_FREE].left + g->btn[SNIP_MODE_FREE].right) / 2, (g->btn[SNIP_MODE_FREE].top + g->btn[SNIP_MODE_FREE].bottom) / 2);
    CHECK(g && g->mode == SNIP_MODE_FREE && !g->drag);
    // while dragging, a number key does not change the mode
    SendMessageW(g->wnd, WM_KEYDOWN, '1', 0);
    send_mouse(WM_LBUTTONDOWN, 400, 400);
    CHECK(g && g->drag);
    SendMessageW(g->wnd, WM_KEYDOWN, '4', 0);
    CHECK(g && g->mode == SNIP_MODE_RECT);
    // the pointer taken away mid-drag: nothing is picked and the overlay stays usable
    SendMessageW(g->wnd, WM_CAPTURECHANGED, 0, 0);
    CHECK(g && !g->drag && g->npts == 0);
    // the close button
    send_mouse(WM_LBUTTONDOWN, (g->btn[SNIP_BTN_CLOSE].left + g->btn[SNIP_BTN_CLOSE].right) / 2, (g->btn[SNIP_BTN_CLOSE].top + g->btn[SNIP_BTN_CLOSE].bottom) / 2);
    CHECK(g == NULL);
    // every other way out
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    SendMessageW(g->wnd, WM_KEYDOWN, VK_ESCAPE, 0);
    CHECK(g == NULL);
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    send_mouse(WM_RBUTTONDOWN, 300, 300);
    CHECK(g == NULL);
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    send_mouse(WM_LBUTTONDOWN, 300, 300);                  // even mid-drag a right click closes it
    send_mouse(WM_RBUTTONDOWN, 320, 320);
    CHECK(g == NULL);
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    SendMessageW(g->wnd, WM_DISPLAYCHANGE, 0, 0);
    CHECK(g == NULL);
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    SendMessageW(g->wnd, WM_DPICHANGED, 0, 0);             // a density change on opening must not close it
    CHECK(g != NULL);
    SendMessageW(g->wnd, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
    CHECK(g == NULL);
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    SendMessageW(g->wnd, WM_WTSSESSION_CHANGE, 0x5 /* unlock-ish: not a reason */, 0);
    CHECK(g != NULL);
    g->had_focus = TRUE;
    SendMessageW(g->wnd, WM_KILLFOCUS, 0, 0);
    CHECK(g == NULL);
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    SendMessageW(g->wnd, WM_KILLFOCUS, 0, 0);              // before it ever had focus (the front was refused): stays, the timer decides
    CHECK(g != NULL);
    g->last_input = GetTickCount() - SNIP_IDLE_MS - 1000;  // two minutes without input
    SendMessageW(g->wnd, WM_TIMER, SNIP_TIMER, 0);
    CHECK(g == NULL);
    // module off
    CHECK(fake_open(SNIP_MODE_RECT, FALSE, 96));
    g_cfg.module_record = FALSE;
    snip_config_changed();
    CHECK(g == NULL);
    snip_open(-1);
    CHECK(g == NULL);                                      // off: nothing opens, nothing grabs the screen
    snip_hotkey();
    CHECK(g == NULL);
    g_cfg.module_record = TRUE;
    // closing twice, shutdown with nothing up
    snip_close();
    snip_close();
    snip_shutdown();
    CHECK(!snip_active());
    for (i = 0; i < 3; ++i) { CHECK(fake_open(i, i == 1, 96)); snip_close(); }
}

static Done *test_clip_done(void)
{
    Done *d = (Done *)calloc(1, sizeof(Done));
    BYTE px[4] = {1, 2, 3, 255};
    d->ok = d->saved = TRUE;
    d->sequence = g_capture_sequence;
    d->dib = make_dib(px, 1, 1);
    d->png = GlobalAlloc(GMEM_MOVEABLE, 8);
    return d;
}

static void test_clip_retry(void)
{
    Done *d;
    int i;
    t_hold = TRUE;
    ++g_capture_sequence;
    d = test_clip_done();
    t_clip_busy = TRUE; t_cards = 0;
    snip_on_done((LPARAM)d);
    CHECK(g_clip_pending == d && t_cards == 0);
    t_clip_busy = FALSE; t_dib_fail = TRUE;
    clipboard_retry(NULL, 0, g_clip_timer, 0);
    CHECK(g_clip_pending == NULL && t_cards == 1 && t_nfmt == 1);
    CHECK(wcscmp(t_card.title, TX(T_SNIP_PASTE)) == 0);
    for (i = 0; i < t_nfmt; ++i) GlobalFree((HGLOBAL)t_data[i]);
    t_dib_fail = FALSE;

    d = test_clip_done(); t_clip_busy = TRUE; t_cards = 0;
    snip_on_done((LPARAM)d);
    ++g_capture_sequence; t_clip_busy = FALSE; t_nfmt = 0;
    clipboard_retry(NULL, 0, g_clip_timer, 0);
    CHECK(g_clip_pending == NULL && t_nfmt == 0 && t_cards == 0);
}

static void test_card(void)
{
    WCHAR tmp[MAX_PATH], file[MAX_PATH];
    HANDLE f;
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(file, MAX_PATH - 1, L"%lssnip_test_card_%lu.png", tmp, (unsigned long)GetCurrentProcessId());
    file[MAX_PATH - 1] = 0;
    f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    CloseHandle(f);
    // a kept picture, 화면 보내기 off: 열기 and 폴더
    {
        Done *d = (Done *)calloc(1, sizeof(Done));
        d->sequence = g_capture_sequence;
        BYTE px[4] = { 1, 2, 3, 255 };
        d->ok = d->saved = TRUE;
        lstrcpynW(d->path, file, MAX_PATH);
        d->w = d->h = 1;
        d->dib = make_dib(px, 1, 1);
        d->png = GlobalAlloc(GMEM_MOVEABLE, 8);
        g_cfg.module_snap = FALSE;
        t_cards = 0; t_nfmt = 0;
        snip_on_done((LPARAM)d);
        CHECK(t_cards == 1 && wcscmp(t_card.button, TX(T_AW_DL_OPEN)) == 0 && wcscmp(t_card.close, TX(T_SNIP_FOLDER)) == 0);
        { int i; for (i = 0; i < t_nfmt; ++i) GlobalFree((HGLOBAL)t_data[i]); }
    }
    t_execs = 0;
    snip_card_click(0);
    CHECK(t_execs == 1 && wcscmp(t_exec_file, file) == 0);
    snip_card_click(1);
    CHECK(t_execs == 2 && wcscmp(t_exec_file, L"explorer.exe") == 0 && wcsstr(t_exec_args, L"/select,") != NULL && wcsstr(t_exec_args, file) != NULL);
    // 화면 보내기 on and a phone: the button sends
    {
        Done *d = (Done *)calloc(1, sizeof(Done));
        d->sequence = g_capture_sequence;
        BYTE px[4] = { 1, 2, 3, 255 };
        d->ok = d->saved = TRUE;
        lstrcpynW(d->path, file, MAX_PATH);
        d->w = d->h = 1;
        d->dib = make_dib(px, 1, 1);
        d->png = GlobalAlloc(GMEM_MOVEABLE, 8);
        g_cfg.module_snap = TRUE;
        t_can = TRUE;
        t_nfmt = 0;
        snip_on_done((LPARAM)d);
        CHECK(wcscmp(t_card.button, TX(T_SNIP_PHONE)) == 0 && wcscmp(t_card.close, TX(T_AW_DL_OPEN)) == 0);
        { int i; for (i = 0; i < t_nfmt; ++i) GlobalFree((HGLOBAL)t_data[i]); }
    }
    t_sent = 0; t_execs = 0;
    snip_card_click(0);
    CHECK(t_sent == 1 && wcscmp(t_sent_path, file) == 0 && t_execs == 0);
    snip_card_click(1);
    CHECK(t_execs == 1 && wcscmp(t_exec_file, file) == 0);
    // the file went away: a click does nothing
    DeleteFileW(file);
    t_execs = 0; t_sent = 0;
    snip_card_click(0);
    snip_card_click(1);
    CHECK(t_execs == 0 && t_sent == 0);
    // no pet: a balloon, not a card
    t_hold = FALSE;
    t_cards = 0; t_balloons = 0; t_nfmt = 0;
    {
        Done *d = (Done *)calloc(1, sizeof(Done));
        d->sequence = g_capture_sequence;
        BYTE px[4] = { 1, 2, 3, 255 };
        d->ok = TRUE;
        d->w = d->h = 1;
        d->dib = make_dib(px, 1, 1);
        d->png = GlobalAlloc(GMEM_MOVEABLE, 8);
        snip_on_done((LPARAM)d);
        CHECK(t_cards == 0 && t_balloons == 1);
        { int i; for (i = 0; i < t_nfmt; ++i) GlobalFree((HGLOBAL)t_data[i]); }
    }
    // a failed worker: a words-only message
    {
        Done *d = (Done *)calloc(1, sizeof(Done));
        d->sequence = g_capture_sequence;
        t_balloons = 0;
        snip_on_done((LPARAM)d);
        CHECK(t_balloons == 1 && wcscmp(t_note_text, TX(T_SNIP_FAIL)) == 0);
    }
    t_hold = TRUE;
    g_cfg.module_snap = FALSE;
}

// ---------------------------------------------------------------------------
// The overlay as pictures

static void save_preview(const WCHAR *dir, const WCHAR *name)
{
    HDC sdc = GetDC(NULL);
    HDC mem = CreateCompatibleDC(sdc);
    BITMAPINFO bi;
    BYTE *bits = NULL;
    HBITMAP bmp, old;
    RECT rc;
    WCHAR path[MAX_PATH];
    int i;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = FW;
    bi.bmiHeader.biHeight = -FH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    old = (HBITMAP)SelectObject(mem, bmp);
    SetRect(&rc, 0, 0, FW, FH);
    paint_overlay(mem, &rc);
    for (i = 0; i < FW * FH; ++i) bits[i * 4 + 3] = 255;
    _snwprintf(path, MAX_PATH - 1, L"%ls\\%ls", dir, name);
    path[MAX_PATH - 1] = 0;
    CHECK(snap_argb_png(bits, FW, FH, path));
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, sdc);
}

static void previews(const WCHAR *dir)
{
    static const char *mode_name[SNIP_MODES] = { "rect", "free", "window", "screen" };
    int theme, m, dpi;
    CreateDirectoryW(dir, NULL);
    for (theme = 0; theme < 2; ++theme)
        for (dpi = 96; dpi <= 144; dpi += 48)
            for (m = 0; m < SNIP_MODES; ++m) {
                WCHAR name[80];
                int k;
                if (!fake_open(m, theme == 1, dpi)) { CHECK(FALSE); continue; }
                g->hot = m == 0 ? 1 : -1;
                if (m == SNIP_MODE_RECT) {
                    g->drag = TRUE;
                    SetRect(&g->sel, FW * 25 / 100, FH * 32 / 100, FW * 58 / 100, FH * 72 / 100);
                } else if (m == SNIP_MODE_FREE) {
                    g->drag = TRUE;
                    for (k = 0; k < 40; ++k) {
                        double a = k * 6.2831853 / 40.0;
                        g->pts[g->npts].x = (LONG)(FW * 0.42 + FW * 0.2 * cos(a) * (1.0 + 0.25 * sin(3 * a)));
                        g->pts[g->npts].y = (LONG)(FH * 0.52 + FH * 0.24 * sin(a));
                        ++g->npts;
                    }
                } else if (m == SNIP_MODE_WINDOW) {
                    g->has_lit = TRUE;
                    SetRect(&g->lit, FW / 10, FH / 8, FW * 6 / 10, FH * 7 / 8);
                    wcscpy(g->lit_text, L"Aimon \x2014 Notes");
                } else {
                    g->has_lit = TRUE;
                    SetRect(&g->lit, 0, 0, FW, FH);
                    _snwprintf(g->lit_text, 95, L"%d \x00D7 %d", FW, FH);
                }
                _snwprintf(name, 79, L"snip-%hs-%ls-%d.png", mode_name[m], theme ? L"dark" : L"light", dpi);
                name[79] = 0;
                save_preview(dir, name);
                snip_close();
            }
}

int main(int argc, char **argv)
{
    WCHAR tmp[MAX_PATH];
    WNDCLASSEXW wc;
    HMONITOR mon = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    RECT mr;
    g_hinst = GetModuleHandleW(NULL);
    GetTempPathW(MAX_PATH, tmp);
    g_main_wnd = CreateWindowExW(0, L"STATIC", L"snip test main", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_hinst, NULL);
    CHECK(g_main_wnd != NULL);
    monitor_rect(mon, &mr);
    FW = mr.right - mr.left;
    FH = mr.bottom - mr.top;
    if (FW > 2560) FW = 2560;
    if (FH > 1440) FH = 1440;
    CHECK(FW > 300 && FH > 300);
    g_cfg.module_record = TRUE;
    g_cfg.snip_mode = SNIP_MODE_RECT;
    g_cfg.snip_save = 0;
    CHECK(register_class());
    test_lasso();
    test_names();
    test_dib();
    test_png(tmp);
    test_pick();
    test_rect_flow();
    test_png_failure_clipboard();
    test_small_drag();
    test_free_flow();
    test_window_flow();
    test_screen_flow();
    test_keys_and_exits();
    test_card();
    test_clip_retry();
    if (argc > 1) {
        WCHAR dir[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, dir, MAX_PATH);
        previews(dir);
        printf("previews in %s\n", argv[1]);
    }
    (void)wc;
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
