// snip.c - the screen snipping tool, the record module's second tool (snip_hotkey, Ctrl+Alt+S; the 캡처 row of the recorder's menu and of
// the tray's 화면 녹화 submenu). The hotkey only posts (input.c): this file runs on the UI thread, and the picture is made on a worker.
//
//   1. The whole virtual desktop is copied once into a picture (every monitor, negative coordinates included; the process is per-monitor
//      DPI aware, so a pixel here is a physical pixel).
//   2. One topmost overlay over all monitors shows that picture dimmed, with a small toolbar at the top centre of the pointer's monitor:
//      1 사각형 (drag), 2 자유형 (lasso, closed on release), 3 창 (the top-level window under the pointer is lit), 4 전체 화면
//      (click or Enter = this monitor, Shift = all of them), Esc.
//   3. A pick hands the picture to a worker: the crop (a window through PrintWindow, else the crop), the lasso mask (outside transparent in the
//      PNG, white in CF_DIB), the PNG file (Pictures\Aimon, or a temp file when snip_save is off) and the two clipboard formats. The UI thread
//      then only puts them on the clipboard and shows her card.
//
// It can never trap the owner: Esc (also read by polling, so it works with no keyboard focus), a right click, losing focus, a display change,
// a lock or a session switch, and 2 minutes without input all close it. Nothing here runs in kb_proc.
#include "common.h"
#include "aimon_text.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 2
#endif
#ifndef CAPTUREBLT
#define CAPTUREBLT 0x40000000
#endif
#ifndef WM_WTSSESSION_CHANGE
#define WM_WTSSESSION_CHANGE 0x02B1
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef NOTIFY_FOR_THIS_SESSION
#define NOTIFY_FOR_THIS_SESSION 0
#endif
#ifndef WTS_SESSION_LOCK
#define WTS_SESSION_LOCK 0x7
#endif
#ifndef WTS_SESSION_LOGOFF
#define WTS_SESSION_LOGOFF 0x6
#endif
#ifndef WTS_CONSOLE_DISCONNECT
#define WTS_CONSOLE_DISCONNECT 0x2
#endif
#ifndef WTS_REMOTE_DISCONNECT
#define WTS_REMOTE_DISCONNECT 0x4
#endif
#ifndef WTS_SESSION_REMOTE_CONTROL
#define WTS_SESSION_REMOTE_CONTROL 0x9
#endif
BOOL WINAPI WTSRegisterSessionNotification(HWND hWnd, DWORD dwFlags);
BOOL WINAPI WTSUnRegisterSessionNotification(HWND hWnd);

#define SNIP_CLASS      L"AimonSnipOverlay"
#define SNIP_TIMER      1
#define SNIP_TICK_MS    50
#define SNIP_IDLE_MS    120000
#define SNIP_MAX_PIXELS (140LL * 1000 * 1000)   // a picture of the whole desktop above this is refused (4 x 4K is 33 M)
#define SNIP_MAX_PTS    8192
#define SNIP_MIN_SIDE   3
#define SNIP_BTNS       (SNIP_MODES + 1)         // the four modes and the close button
#define SNIP_BTN_CLOSE  SNIP_MODES

typedef struct {
    HWND wnd;
    int vx, vy, vw, vh;              // the virtual screen
    HDC shot_dc;                     // the frozen picture (a 32-bit top-down DIB section)
    HBITMAP shot_bmp, shot_old;
    BYTE *shot_bits;
    HDC black_dc;                    // 1 x 1 black, for the dimming
    HBITMAP black_bmp, black_old;
    int mode;
    int dpi;
    BOOL dark;
    RECT bar, hint;                  // the toolbar and the line under it (client pixels)
    RECT btn[SNIP_BTNS];
    int hot;                         // the button under the pointer, -1 none
    BOOL drag;
    POINT anchor, cur;               // client pixels
    POINT *pts;                      // the lasso (client pixels)
    int npts;
    RECT sel;                        // the rectangle being dragged (client pixels)
    RECT lit;                        // window / screen mode: the rectangle lit now (client pixels)
    BOOL has_lit;
    HWND lit_win;
    WCHAR lit_text[96];
    DWORD last_input;
    BOOL had_focus, esc_was_down;
    HFONT font, font_small;
    RECT vis;                        // what the last paint covered beyond the toolbar (client pixels), to repaint it when it changes
} Snip;

static Snip *g;                      // the overlay while it is up
static HANDLE g_worker;              // the picture being made
static WCHAR g_last_path[MAX_PATH];  // the last saved picture
static BOOL g_last_phone;            // its card's buttons are 폰으로 보내기 and 열기
static BOOL (WINAPI *p_alpha)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION);

typedef struct {
    int mode;
    int vx, vy, vw, vh;
    HDC dc;                          // unused by the worker: the DIB section stays selected nowhere
    HBITMAP bmp;
    BYTE *bits;
    RECT crop;                       // virtual-screen pixels
    POINT *pts;                      // virtual-screen pixels (free)
    int npts;
    HWND win;
    BOOL save;
    DWORD sequence;
} Job;

typedef struct {
    BOOL ok, saved;
    WCHAR path[MAX_PATH];
    int w, h;
    HGLOBAL dib, png;
    DWORD sequence;
} Done;

static DWORD g_capture_sequence;
static Done *g_clip_pending;
static UINT_PTR g_clip_timer;
static DWORD g_clip_started;
static void snip_result(Done *d, BOOL clip);

// ---------------------------------------------------------------------------
// Geometry (pure: tools/snip_test.c)

static int cmp_cross(const void *a, const void *b)
{
    double x = ((const double *)a)[0], y = ((const double *)b)[0];
    return x < y ? -1 : x > y ? 1 : 0;
}

// box (screen pixels, w x h) <- 255 where the pixel's centre is inside the polygon pts (nonzero winding, closed from the last point to the
// first), 0 elsewhere. Returns how many pixels are inside.
int snip_lasso_mask(const POINT *pts, int n, const RECT *box, BYTE *mask)
{
    int w = box->right - box->left, h = box->bottom - box->top, y, i, inside = 0;
    double *cross;
    if (w <= 0 || h <= 0) return 0;
    memset(mask, 0, (size_t)w * (size_t)h);
    if (n < 3) return 0;
    cross = (double *)malloc(sizeof(double) * 2 * (size_t)(n + 1));
    if (!cross) return 0;
    for (y = 0; y < h; ++y) {
        double yc = box->top + y + 0.5;
        int nc = 0, k, wind = 0;
        for (i = 0; i < n; ++i) {
            const POINT *a = &pts[i], *b = &pts[(i + 1) % n];
            double lo, hi, x;
            if (a->y == b->y) continue;
            lo = a->y < b->y ? a->y : b->y;
            hi = a->y < b->y ? b->y : a->y;
            if (yc < lo || yc >= hi) continue;
            x = a->x + (yc - a->y) * (double)(b->x - a->x) / (double)(b->y - a->y);
            cross[nc * 2] = x;
            cross[nc * 2 + 1] = b->y > a->y ? 1 : -1;
            ++nc;
        }
        qsort(cross, (size_t)nc, sizeof(double) * 2, cmp_cross);
        for (k = 0; k + 1 < nc; ++k) {
            double xa = cross[k * 2], xb = cross[(k + 1) * 2];
            int x0, x1, x;
            wind += (int)cross[k * 2 + 1];
            if (wind == 0) continue;
            x0 = (int)ceil(xa - 0.5) - box->left;      // the first pixel whose centre is at or right of xa
            x1 = (int)ceil(xb - 0.5) - box->left;      // one past the last
            if (x0 < 0) x0 = 0;
            if (x1 > w) x1 = w;
            for (x = x0; x < x1; ++x) { mask[(size_t)y * (size_t)w + (size_t)x] = 255; ++inside; }
        }
    }
    free(cross);
    return inside;
}

typedef HRESULT (WINAPI *DwmGetAttrFn)(HWND, DWORD, void *, DWORD);

static BOOL cloaked(HWND w)
{
    static DwmGetAttrFn get;
    static BOOL tried;
    DWORD c = 0;
    if (!tried) {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        tried = TRUE;
        if (dwm) get = (DwmGetAttrFn)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute");
    }
    return get && SUCCEEDED(get(w, 14 /* DWMWA_CLOAKED */, &c, sizeof(c))) && c != 0;
}

// The top-level window under pt (screen pixels): the first of the z-order, from the top, that is shown, not minimised, not cloaked (a hidden
// UWP window, another virtual desktop's), not ours (the pet, her cards, this overlay) and not a see-through layer.
BOOL snip_pick_window_at(POINT pt, RECT *frame, HWND *win)
{
    DWORD pid = GetCurrentProcessId();
    HWND h;
    int guard = 0;
    for (h = GetTopWindow(NULL); h && guard < 2000; h = GetWindow(h, GW_HWNDNEXT), ++guard) {
        DWORD p = 0;
        LONG ex;
        RECT r;
        if (!IsWindowVisible(h) || IsIconic(h)) continue;
        GetWindowThreadProcessId(h, &p);
        if (p == pid) continue;
        if (cloaked(h)) continue;
        ex = GetWindowLongW(h, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) && (ex & WS_EX_LAYERED)) continue;   // a click-through layer
        if (ex & WS_EX_LAYERED) {
            BYTE alpha = 255;
            DWORD flags = 0;
            COLORREF key = 0;
            if (GetLayeredWindowAttributes(h, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 8) continue;
        }
        if (!window_frame(h, &r) || r.right <= r.left || r.bottom <= r.top) continue;
        if (!PtInRect(&r, pt)) continue;
        *frame = r;
        *win = h;
        return TRUE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// The worker: crop, mask, PNG, clipboard formats

static HGLOBAL file_to_global(const WCHAR *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD size, got = 0;
    HGLOBAL hg = NULL;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    size = GetFileSize(f, NULL);
    if (size != INVALID_FILE_SIZE && size > 0 && size < 512u * 1024 * 1024) {
        hg = GlobalAlloc(GMEM_MOVEABLE, size);
        if (hg) {
            void *p = GlobalLock(hg);
            if (p && ReadFile(f, p, size, &got, NULL) && got == size) {
                GlobalUnlock(hg);
            } else {
                if (p) GlobalUnlock(hg);
                GlobalFree(hg);
                hg = NULL;
            }
        }
    }
    CloseHandle(f);
    return hg;
}

// 24-bit bottom-up CF_DIB from the straight-alpha BGRA: transparent parts white.
static HGLOBAL make_dib(const BYTE *bgra, int w, int h)
{
    size_t stride = ((size_t)w * 3 + 3) & ~(size_t)3, bytes = sizeof(BITMAPINFOHEADER) + stride * (size_t)h;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    BYTE *p;
    BITMAPINFOHEADER *bi;
    int x, y;
    if (!hg) return NULL;
    p = (BYTE *)GlobalLock(hg);
    if (!p) { GlobalFree(hg); return NULL; }
    bi = (BITMAPINFOHEADER *)p;
    ZeroMemory(bi, sizeof(*bi));
    bi->biSize = sizeof(*bi);
    bi->biWidth = w;
    bi->biHeight = h;
    bi->biPlanes = 1;
    bi->biBitCount = 24;
    bi->biCompression = BI_RGB;
    bi->biSizeImage = (DWORD)(stride * (size_t)h);
    for (y = 0; y < h; ++y) {
        const BYTE *src = bgra + (size_t)(h - 1 - y) * (size_t)w * 4;
        BYTE *dst = p + sizeof(*bi) + (size_t)y * stride;
        for (x = 0; x < w; ++x, src += 4, dst += 3) {
            int a = src[3];
            dst[0] = (BYTE)((src[0] * a + 255 * (255 - a)) / 255);
            dst[1] = (BYTE)((src[1] * a + 255 * (255 - a)) / 255);
            dst[2] = (BYTE)((src[2] * a + 255 * (255 - a)) / 255);
        }
    }
    GlobalUnlock(hg);
    return hg;
}

// Pictures\Aimon\Aimon 2026-12-11 22-57-03.png (a second one in the same second: " (2)"), or a temp file when nothing is to be kept.
static BOOL pick_path(BOOL keep, WCHAR *out, int cch)
{
    WCHAR dir[MAX_PATH];
    SYSTEMTIME st;
    int i;
    GetLocalTime(&st);
    if (keep) {
        if (FAILED(SHGetFolderPathW(NULL, CSIDL_MYPICTURES | CSIDL_FLAG_CREATE, NULL, 0, dir)) || wcslen(dir) + 48 >= MAX_PATH) return FALSE;
        wcscat(dir, L"\\Aimon");
        if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    } else {
        DWORD n = GetTempPathW(MAX_PATH, dir);
        if (n == 0 || n + 48 >= MAX_PATH) return FALSE;
        if (dir[n - 1] == L'\\') dir[n - 1] = 0;
    }
    for (i = 1; i < 50; ++i) {
        if (keep) {
            if (i == 1) _snwprintf(out, (size_t)cch - 1, L"%ls\\Aimon %04d-%02d-%02d %02d-%02d-%02d.png", dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            else _snwprintf(out, (size_t)cch - 1, L"%ls\\Aimon %04d-%02d-%02d %02d-%02d-%02d (%d).png", dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, i);
        } else {
            _snwprintf(out, (size_t)cch - 1, L"%ls\\aimon-snip-%lu-%d.png", dir, (unsigned long)GetTickCount(), i);
        }
        out[cch - 1] = 0;
        if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) return TRUE;
    }
    return FALSE;
}

static void rows_copy(BYTE *dst, int w, int h, const BYTE *src, int src_w, int sx, int sy)
{
    int y, x;
    for (y = 0; y < h; ++y) {
        const BYTE *s = src + ((size_t)(sy + y) * (size_t)src_w + (size_t)sx) * 4;
        BYTE *d = dst + (size_t)y * (size_t)w * 4;
        memcpy(d, s, (size_t)w * 4);
        for (x = 0; x < w; ++x) d[x * 4 + 3] = 0xFF;
    }
}

// The window itself through PrintWindow into buf (w x h = the crop, its frame on the screen): FALSE when it cannot (hung, closed, nothing but black).
static BOOL print_window(const Job *j, const RECT *crop, BYTE *buf, int w, int h)
{
    RECT wr;
    BITMAPINFO bi;
    BYTE *bits = NULL;
    HDC dc, mem;
    HBITMAP bmp, old;
    int ww, wh, ox, oy, x, y, lit = 0, samples = 0;
    BOOL ok = FALSE;
    if (!j->win || !IsWindow(j->win) || IsHungAppWindow(j->win) || !GetWindowRect(j->win, &wr)) return FALSE;
    ww = wr.right - wr.left;
    wh = wr.bottom - wr.top;
    ox = crop->left - wr.left;   // the part on the screen: a window half off it starts before the crop
    oy = crop->top - wr.top;
    if (ww < 1 || wh < 1 || ww > 16384 || wh > 16384 || ox < 0 || oy < 0 || ox + w > ww || oy + h > wh) return FALSE;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = ww;
    bi.bmiHeader.biHeight = -wh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc = GetDC(NULL);
    mem = CreateCompatibleDC(dc);
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    ReleaseDC(NULL, dc);
    if (mem && bmp && bits) {
        old = (HBITMAP)SelectObject(mem, bmp);
        ZeroMemory(bits, (size_t)ww * (size_t)wh * 4);
        if (PrintWindow(j->win, mem, PW_RENDERFULLCONTENT)) {
            for (y = 0; y < 16; ++y)
                for (x = 0; x < 16; ++x) {
                    const BYTE *px = bits + ((size_t)(oy + (h - 1) * y / 15) * (size_t)ww + (size_t)(ox + (w - 1) * x / 15)) * 4;
                    ++samples;
                    if (px[0] || px[1] || px[2]) ++lit;
                }
            if (lit * 20 > samples) {   // more than 5 % of the sampled points are not black: a real picture
                rows_copy(buf, w, h, bits, ww, ox, oy);
                ok = TRUE;
            }
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    return ok;
}

static DWORD WINAPI snip_worker(LPVOID param)
{
    Job *j = (Job *)param;
    Done *d = (Done *)calloc(1, sizeof(Done));
    int w, h, x, y;
    BYTE *buf = NULL;
    WCHAR path[MAX_PATH] = L"";
    BOOL keep = j->save, path_ok;
    RECT c = j->crop;
    if (!d) goto out;
    d->sequence = j->sequence;
    if (c.left < j->vx) c.left = j->vx;
    if (c.top < j->vy) c.top = j->vy;
    if (c.right > j->vx + j->vw) c.right = j->vx + j->vw;
    if (c.bottom > j->vy + j->vh) c.bottom = j->vy + j->vh;
    w = c.right - c.left;
    h = c.bottom - c.top;
    if (w < 1 || h < 1) goto post;
    buf = (BYTE *)malloc((size_t)w * (size_t)h * 4);
    if (!buf) goto post;
    if (!(j->mode == SNIP_MODE_WINDOW && print_window(j, &c, buf, w, h)))
        rows_copy(buf, w, h, j->bits, j->vw, c.left - j->vx, c.top - j->vy);
    if (j->mode == SNIP_MODE_FREE && j->npts >= 3) {
        BYTE *mask = (BYTE *)malloc((size_t)w * (size_t)h);
        if (!mask) goto post;
        snip_lasso_mask(j->pts, j->npts, &c, mask);
        for (y = 0; y < h; ++y)
            for (x = 0; x < w; ++x)
                if (!mask[(size_t)y * (size_t)w + (size_t)x]) memset(buf + ((size_t)y * (size_t)w + (size_t)x) * 4, 0, 4);
        free(mask);
    }
    d->dib = make_dib(buf, w, h);
    d->w = w;
    d->h = h;
    path_ok = pick_path(keep, path, MAX_PATH);
    if (!path_ok) { keep = FALSE; path_ok = pick_path(FALSE, path, MAX_PATH); }
    if (path_ok && snap_argb_png(buf, w, h, path)) {
        d->png = file_to_global(path);
        if (keep) { d->saved = TRUE; lstrcpynW(d->path, path, MAX_PATH); }
        else DeleteFileW(path);
    }
    d->ok = d->saved || d->png != NULL || d->dib != NULL;
post:
    free(buf);
    if (!d) goto out;
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_SNIP_DONE, 0, (LPARAM)d)) {
        if (d->png) GlobalFree(d->png);
        if (d->dib) GlobalFree(d->dib);
        free(d);
    }
out:
    if (j->bmp) DeleteObject(j->bmp);
    free(j->pts);
    free(j);
    return 0;
}

// ---------------------------------------------------------------------------
// The overlay

#define S(v) MulDiv((v), g->dpi, 96)

static void say(const WCHAR *text)
{
    if (tailmon_presence_holds() && !secretary_presence_offscreen()) secretary_note_show(TX(T_SNIP_ITEM), text, SECRETARY_NOTE_MS);
    else tray_balloon(TX(T_SNIP_ITEM), text);
}

static BOOL dark_mode(void)
{
    HKEY k;
    DWORD v = 1, size = sizeof(v);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"AppsUseLightTheme", NULL, NULL, (BYTE *)&v, &size) != ERROR_SUCCESS) v = 1;
        RegCloseKey(k);
    }
    return v == 0;
}

static const WCHAR *mode_text(int m)
{
    switch (m) {
    case SNIP_MODE_FREE:   return TX(T_SNIP_FREE);
    case SNIP_MODE_WINDOW: return TX(T_SNIP_WINDOW);
    case SNIP_MODE_SCREEN: return TX(T_SNIP_SCREEN);
    default:               return TX(T_SNIP_RECT);
    }
}

static const WCHAR *hint_text(int m)
{
    switch (m) {
    case SNIP_MODE_FREE:   return TX(T_SNIP_HINT_FREE);
    case SNIP_MODE_WINDOW: return TX(T_SNIP_HINT_WINDOW);
    case SNIP_MODE_SCREEN: return TX(T_SNIP_HINT_SCREEN);
    default:               return TX(T_SNIP_HINT_RECT);
    }
}

static int text_w(HDC dc, HFONT f, const WCHAR *t)
{
    SIZE sz;
    HFONT old = (HFONT)SelectObject(dc, f);
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

// The toolbar and the hint line at the top centre of the monitor under `at` (screen pixels), in client pixels.
static void layout_bar(HDC dc, POINT at)
{
    HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    RECT mr;
    WCHAR label[80];
    int i, total = 0, w[SNIP_BTNS], pad = S(6), gap = S(4), bh = S(30), x, hw;
    monitor_rect(mon, &mr);
    OffsetRect(&mr, -g->vx, -g->vy);
    for (i = 0; i < SNIP_MODES; ++i) {
        _snwprintf(label, 79, L"%d  %ls", i + 1, mode_text(i));
        label[79] = 0;
        w[i] = text_w(dc, g->font, label) + S(26);
    }
    w[SNIP_BTN_CLOSE] = text_w(dc, g->font, L"Esc") + S(22);
    for (i = 0; i < SNIP_BTNS; ++i) total += w[i] + (i ? gap : 0);
    x = (mr.left + mr.right - (total + 2 * pad)) / 2;
    g->bar.left = x;
    g->bar.right = x + total + 2 * pad;
    g->bar.top = mr.top + S(16);
    g->bar.bottom = g->bar.top + bh + 2 * pad;
    x += pad;
    for (i = 0; i < SNIP_BTNS; ++i) {
        g->btn[i].left = x;
        g->btn[i].right = x + w[i];
        g->btn[i].top = g->bar.top + pad;
        g->btn[i].bottom = g->btn[i].top + bh;
        x += w[i] + gap;
    }
    _snwprintf(label, 79, L"%ls  \x00B7  %ls", hint_text(g->mode), TX(T_SNIP_CLOSE));
    label[79] = 0;
    hw = text_w(dc, g->font_small, label) + S(28);
    g->hint.left = (g->bar.left + g->bar.right - hw) / 2;
    g->hint.right = g->hint.left + hw;
    g->hint.top = g->bar.bottom + S(8);
    g->hint.bottom = g->hint.top + S(26);
}

static void pill(HDC dc, const RECT *r, COLORREF fill, COLORREF line, int radius)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void label_pill(HDC dc, const RECT *at, const WCHAR *text, HFONT font)
{
    SIZE sz;
    RECT r;
    HFONT old = (HFONT)SelectObject(dc, font);
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    r.left = at->left;
    r.top = at->top;
    r.right = r.left + sz.cx + S(16);
    r.bottom = r.top + sz.cy + S(8);
    pill(dc, &r, g->dark ? RGB(32, 33, 38) : RGB(252, 252, 253), g->dark ? RGB(70, 72, 80) : RGB(205, 208, 214), S(10));
    SetTextColor(dc, g->dark ? RGB(240, 241, 244) : RGB(30, 31, 36));
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, r.left + S(8), r.top + S(4), text, (int)wcslen(text));
    SelectObject(dc, old);
}

static COLORREF accent(void) { return RGB(32, 160, 148); }

// The rectangle that carries the size label next to a selection (client pixels).
static void size_label_rect(const RECT *sel, RECT *out)
{
    int h = S(26), y = sel->bottom + S(6);
    if (y + h > g->vh) y = sel->top - h - S(6);
    if (y < 0) y = sel->top + S(6);
    out->left = sel->left;
    out->top = y;
    out->right = sel->left + S(120);
    out->bottom = y + h;
}

static void lasso_bounds(RECT *out)
{
    int i;
    SetRect(out, 0, 0, 0, 0);
    if (g->npts < 1) return;
    SetRect(out, g->pts[0].x, g->pts[0].y, g->pts[0].x + 1, g->pts[0].y + 1);
    for (i = 1; i < g->npts; ++i) {
        if (g->pts[i].x < out->left) out->left = g->pts[i].x;
        if (g->pts[i].y < out->top) out->top = g->pts[i].y;
        if (g->pts[i].x + 1 > out->right) out->right = g->pts[i].x + 1;
        if (g->pts[i].y + 1 > out->bottom) out->bottom = g->pts[i].y + 1;
    }
}

// Where the overlay draws beyond the toolbar now (the lit rectangle, the selection, the lasso and the label), client pixels.
static void visual_bounds(RECT *out)
{
    RECT r;
    SetRect(out, 0, 0, 0, 0);
    if (g->mode == SNIP_MODE_RECT && g->drag) {
        RECT l;
        r = g->sel;
        size_label_rect(&g->sel, &l);
        UnionRect(out, &r, &l);
    } else if (g->mode == SNIP_MODE_FREE && g->npts > 0) {
        RECT l, box;
        lasso_bounds(&box);
        l.left = box.left; l.top = box.bottom + S(6); l.right = l.left + S(120); l.bottom = l.top + S(26);
        UnionRect(out, &box, &l);
    } else if (g->has_lit) {
        RECT l;
        r = g->lit;
        l.left = r.left; l.top = r.top; l.right = r.left + S(420); l.bottom = r.top + S(30);
        UnionRect(out, &r, &l);
    }
    if (!IsRectEmpty(out)) InflateRect(out, S(8), S(8));
}

static void invalidate_visual(const RECT *old_vis)
{
    RECT now;
    if (!g->wnd) return;
    visual_bounds(&now);
    if (old_vis && !IsRectEmpty(old_vis)) InvalidateRect(g->wnd, old_vis, FALSE);
    if (!IsRectEmpty(&now)) InvalidateRect(g->wnd, &now, FALSE);
}

// What this overlay draws into dst for the client rectangle rc: the frozen picture, dimmed, the lit part undimmed, the toolbar.
static void paint_overlay(HDC dst, const RECT *rc)
{
    int w = rc->right - rc->left, h = rc->bottom - rc->top;
    HDC mem = CreateCompatibleDC(dst);
    HBITMAP bmp = CreateCompatibleBitmap(dst, w, h), old;
    BLENDFUNCTION bf;
    HRGN lit_rgn = NULL;
    WCHAR text[160];
    int i;
    if (!mem || !bmp) { if (bmp) DeleteObject(bmp); if (mem) DeleteDC(mem); return; }
    old = (HBITMAP)SelectObject(mem, bmp);
    SetWindowOrgEx(mem, rc->left, rc->top, NULL);
    BitBlt(mem, rc->left, rc->top, w, h, g->shot_dc, rc->left, rc->top, SRCCOPY);
    bf.BlendOp = AC_SRC_OVER; bf.BlendFlags = 0; bf.SourceConstantAlpha = 140; bf.AlphaFormat = 0;
    if (p_alpha) p_alpha(mem, rc->left, rc->top, w, h, g->black_dc, 0, 0, 1, 1, bf);
    // the lit part
    if (g->mode == SNIP_MODE_RECT && g->drag) {
        lit_rgn = CreateRectRgn(g->sel.left, g->sel.top, g->sel.right, g->sel.bottom);
    } else if (g->has_lit && (g->mode == SNIP_MODE_WINDOW || g->mode == SNIP_MODE_SCREEN)) {
        lit_rgn = CreateRectRgn(g->lit.left, g->lit.top, g->lit.right, g->lit.bottom);
    } else if (g->mode == SNIP_MODE_FREE && g->npts > 2) {
        lit_rgn = CreatePolygonRgn(g->pts, g->npts, WINDING);   // what the lasso takes, as the mask will
    }
    if (lit_rgn) {
        HRGN clip = CreateRectRgn(0, 0, 0, 0);
        CombineRgn(clip, lit_rgn, NULL, RGN_COPY);
        OffsetRgn(clip, -rc->left, -rc->top);   // device pixels: the window origin is rc
        SelectClipRgn(mem, clip);
        BitBlt(mem, rc->left, rc->top, w, h, g->shot_dc, rc->left, rc->top, SRCCOPY);
        SelectClipRgn(mem, NULL);
        DeleteObject(clip);
        if (g->mode != SNIP_MODE_FREE) {
            RECT b;
            HBRUSH nb = (HBRUSH)GetStockObject(NULL_BRUSH);
            HPEN pen = CreatePen(PS_SOLID, S(2) > 1 ? S(2) : 2, accent());
            HGDIOBJ ob = SelectObject(mem, nb), op = SelectObject(mem, pen);
            b.left = g->mode == SNIP_MODE_RECT ? g->sel.left : g->lit.left;
            b.top = g->mode == SNIP_MODE_RECT ? g->sel.top : g->lit.top;
            b.right = g->mode == SNIP_MODE_RECT ? g->sel.right : g->lit.right;
            b.bottom = g->mode == SNIP_MODE_RECT ? g->sel.bottom : g->lit.bottom;
            Rectangle(mem, b.left, b.top, b.right, b.bottom);
            SelectObject(mem, ob);
            SelectObject(mem, op);
            DeleteObject(pen);
        }
        DeleteObject(lit_rgn);
    }
    if (g->mode == SNIP_MODE_FREE && g->npts > 1) {
        HPEN under = CreatePen(PS_SOLID, S(4), RGB(0, 0, 0)), over = CreatePen(PS_SOLID, S(2) > 1 ? S(2) : 2, RGB(255, 255, 255));
        HGDIOBJ prev;
        int k;
        for (k = 0; k < 2; ++k) {
            prev = SelectObject(mem, k ? over : under);
            MoveToEx(mem, g->pts[0].x, g->pts[0].y, NULL);
            for (i = 1; i < g->npts; ++i) LineTo(mem, g->pts[i].x, g->pts[i].y);
            LineTo(mem, g->pts[0].x, g->pts[0].y);   // closed, as it will be
            SelectObject(mem, prev);
        }
        DeleteObject(under);
        DeleteObject(over);
    }
    // labels
    if (g->mode == SNIP_MODE_RECT && g->drag) {
        RECT l;
        _snwprintf(text, 159, L"%d \x00D7 %d", (int)(g->sel.right - g->sel.left), (int)(g->sel.bottom - g->sel.top));
        text[159] = 0;
        size_label_rect(&g->sel, &l);
        label_pill(mem, &l, text, g->font_small);
    } else if (g->mode == SNIP_MODE_FREE && g->npts > 1) {
        RECT box, l;
        lasso_bounds(&box);
        _snwprintf(text, 159, L"%d \x00D7 %d", (int)(box.right - box.left), (int)(box.bottom - box.top));
        text[159] = 0;
        l.left = box.left; l.top = box.bottom + S(6);
        if (l.top + S(26) > g->vh) l.top = box.top - S(32);
        label_pill(mem, &l, text, g->font_small);
    } else if (g->has_lit && g->lit_text[0]) {
        RECT l;
        l.left = g->lit.left + S(8);
        l.top = g->lit.top + S(8);
        label_pill(mem, &l, g->lit_text, g->font_small);
    }
    // the toolbar
    {
        RECT bar = g->bar, hint = g->hint;
        COLORREF fill = g->dark ? RGB(32, 33, 38) : RGB(252, 252, 253), line = g->dark ? RGB(70, 72, 80) : RGB(205, 208, 214);
        COLORREF fg = g->dark ? RGB(240, 241, 244) : RGB(30, 31, 36);
        HFONT of;
        RECT t;
        pill(mem, &bar, fill, line, S(16));
        of = (HFONT)SelectObject(mem, g->font);
        SetBkMode(mem, TRANSPARENT);
        for (i = 0; i < SNIP_BTNS; ++i) {
            BOOL on = i < SNIP_MODES && i == g->mode;
            COLORREF bg = on ? accent() : (i == g->hot ? (g->dark ? RGB(58, 60, 68) : RGB(232, 234, 238)) : fill);
            SIZE sz;
            if (i < SNIP_MODES) { _snwprintf(text, 159, L"%d  %ls", i + 1, mode_text(i)); text[159] = 0; }
            else wcscpy(text, L"Esc");
            if (on || i == g->hot) pill(mem, &g->btn[i], bg, bg, S(12));
            SetTextColor(mem, on ? RGB(255, 255, 255) : fg);
            GetTextExtentPoint32W(mem, text, (int)wcslen(text), &sz);
            t = g->btn[i];
            TextOutW(mem, (t.left + t.right - sz.cx) / 2, (t.top + t.bottom - sz.cy) / 2, text, (int)wcslen(text));
        }
        SelectObject(mem, of);
        _snwprintf(text, 159, L"%ls  \x00B7  %ls", hint_text(g->mode), TX(T_SNIP_CLOSE));
        text[159] = 0;
        pill(mem, &hint, fill, line, S(12));
        of = (HFONT)SelectObject(mem, g->font_small);
        SetTextColor(mem, g->dark ? RGB(200, 202, 210) : RGB(80, 82, 90));
        TextOutW(mem, hint.left + S(14), hint.top + S(4), text, (int)wcslen(text));
        SelectObject(mem, of);
    }
    BitBlt(dst, rc->left, rc->top, w, h, mem, rc->left, rc->top, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ---------------------------------------------------------------------------
// Lighting a window / a monitor under the pointer

static void update_lit(POINT sp)
{
    RECT old_vis, fr;
    HWND win = NULL;
    BOOL had = g->has_lit;
    RECT prev = g->lit;
    visual_bounds(&old_vis);
    g->has_lit = FALSE;
    g->lit_win = NULL;
    g->lit_text[0] = 0;
    if (PtInRect(&g->bar, (POINT){sp.x - g->vx, sp.y - g->vy}) || PtInRect(&g->hint, (POINT){sp.x - g->vx, sp.y - g->vy})) {
        // over the toolbar nothing is lit
    } else if (g->mode == SNIP_MODE_WINDOW) {
        if (snip_pick_window_at(sp, &fr, &win)) {
            WCHAR title[80];
            RECT v;
            SetRect(&v, g->vx, g->vy, g->vx + g->vw, g->vy + g->vh);
            IntersectRect(&g->lit, &fr, &v);
            OffsetRect(&g->lit, -g->vx, -g->vy);
            g->has_lit = !IsRectEmpty(&g->lit);
            g->lit_win = win;
            title[0] = 0;
            GetWindowTextW(win, title, 60);
            if (wcslen(title) >= 59) wcscpy(title + 56, L"...");
            lstrcpynW(g->lit_text, title[0] ? title : TX(T_NO_TITLE), 96);
        }
    } else if (g->mode == SNIP_MODE_SCREEN) {
        if (GetKeyState(VK_SHIFT) < 0) {
            SetRect(&g->lit, 0, 0, g->vw, g->vh);
        } else {
            monitor_rect(MonitorFromPoint(sp, MONITOR_DEFAULTTONEAREST), &fr);
            g->lit = fr;
            OffsetRect(&g->lit, -g->vx, -g->vy);
        }
        g->has_lit = TRUE;
        _snwprintf(g->lit_text, 95, L"%d \x00D7 %d", (int)(g->lit.right - g->lit.left), (int)(g->lit.bottom - g->lit.top));
        g->lit_text[95] = 0;
    }
    if (had != g->has_lit || !EqualRect(&prev, &g->lit)) invalidate_visual(&old_vis);
}

// ---------------------------------------------------------------------------
// Opening, closing, finishing

static void free_shot(Snip *s, BOOL keep_bitmap)
{
    if (s->shot_dc) {
        if (s->shot_old) SelectObject(s->shot_dc, s->shot_old);
        DeleteDC(s->shot_dc);
    }
    if (s->shot_bmp && !keep_bitmap) DeleteObject(s->shot_bmp);
    if (s->black_dc) {
        if (s->black_old) SelectObject(s->black_dc, s->black_old);
        DeleteDC(s->black_dc);
    }
    if (s->black_bmp) DeleteObject(s->black_bmp);
    s->shot_dc = s->black_dc = NULL;
    s->shot_bmp = s->black_bmp = NULL;
}

static void destroy_overlay(BOOL keep_bitmap)
{
    Snip *s = g;
    if (!s) return;
    g = NULL;   // WM_DESTROY and the messages it sends find nothing to close twice
    if (s->wnd) {
        KillTimer(s->wnd, SNIP_TIMER);
        WTSUnRegisterSessionNotification(s->wnd);
        if (GetCapture() == s->wnd) ReleaseCapture();
        DestroyWindow(s->wnd);
    }
    free_shot(s, keep_bitmap);
    if (s->font) DeleteObject(s->font);
    if (s->font_small) DeleteObject(s->font_small);
    free(s->pts);
    free(s);
}

void snip_close(void)
{
    destroy_overlay(FALSE);
}

BOOL snip_active(void) { return g != NULL; }

// Hands the frozen picture and the pick to the worker and closes the overlay.
static void finish(const RECT *crop_client, HWND win)
{
    Job *j = (Job *)calloc(1, sizeof(Job));
    Snip *s = g;
    HANDLE th;
    int i;
    if (!j) { snip_close(); say(TX(T_SNIP_FAIL)); return; }
    j->sequence = ++g_capture_sequence;
    j->mode = s->mode;
    j->vx = s->vx; j->vy = s->vy; j->vw = s->vw; j->vh = s->vh;
    j->bmp = s->shot_bmp;
    j->bits = s->shot_bits;
    j->crop = *crop_client;
    OffsetRect(&j->crop, s->vx, s->vy);
    j->win = win;
    j->save = g_cfg.snip_save != 0;
    if (s->mode == SNIP_MODE_FREE) {
        j->pts = (POINT *)malloc(sizeof(POINT) * (size_t)(s->npts ? s->npts : 1));
        if (!j->pts) { free(j); snip_close(); say(TX(T_SNIP_FAIL)); return; }
        for (i = 0; i < s->npts; ++i) { j->pts[i].x = s->pts[i].x + s->vx; j->pts[i].y = s->pts[i].y + s->vy; }
        j->npts = s->npts;
    }
    if (g_worker) { WaitForSingleObject(g_worker, 0); CloseHandle(g_worker); g_worker = NULL; }
    destroy_overlay(TRUE);   // the picture stays alive for the worker
    // the overlay is gone before a window is printed or the screen is read again
    th = CreateThread(NULL, 0, snip_worker, j, 0, NULL);
    if (!th) {
        if (j->bmp) DeleteObject(j->bmp);
        free(j->pts);
        free(j);
        say(TX(T_SNIP_FAIL));
        return;
    }
    g_worker = th;
}

static void set_mode(int m)
{
    RECT old_vis;
    POINT pt;
    if (m < 0 || m >= SNIP_MODES || m == g->mode || g->drag) return;
    visual_bounds(&old_vis);
    g->mode = m;
    g->npts = 0;
    g->has_lit = FALSE;
    g->lit_win = NULL;
    InvalidateRect(g->wnd, NULL, FALSE);
    GetCursorPos(&pt);
    update_lit(pt);
}

static int button_at(POINT p)
{
    int i;
    for (i = 0; i < SNIP_BTNS; ++i)
        if (PtInRect(&g->btn[i], p)) return i;
    return -1;
}

static void touch(void) { g->last_input = GetTickCount(); }

static void on_lbutton_down(POINT p)
{
    int b;
    touch();
    b = button_at(p);
    if (b == SNIP_BTN_CLOSE) { snip_close(); return; }
    if (b >= 0) { set_mode(b); return; }
    if (PtInRect(&g->bar, p) || PtInRect(&g->hint, p)) return;
    switch (g->mode) {
    case SNIP_MODE_RECT:
        g->drag = TRUE;
        g->anchor = g->cur = p;
        SetRect(&g->sel, p.x, p.y, p.x, p.y);
        SetCapture(g->wnd);
        break;
    case SNIP_MODE_FREE:
        g->drag = TRUE;
        g->npts = 0;
        g->pts[g->npts++] = p;
        g->anchor = g->cur = p;
        SetCapture(g->wnd);
        InvalidateRect(g->wnd, NULL, FALSE);
        break;
    case SNIP_MODE_WINDOW:
        if (g->has_lit && g->lit_win) finish(&g->lit, g->lit_win);
        break;
    case SNIP_MODE_SCREEN:
        if (g->has_lit) {
            POINT sp;
            RECT r;
            GetCursorPos(&sp);
            update_lit(sp);   // Shift may have changed since the last move
            r = g->lit;
            if (g->has_lit) finish(&r, NULL);
        }
        break;
    }
}

static void on_mouse_move(POINT p)
{
    RECT old_vis;
    POINT sp;
    int hot = button_at(p);
    touch();
    if (hot != g->hot) {
        g->hot = hot;
        InvalidateRect(g->wnd, &g->bar, FALSE);
    }
    sp.x = p.x + g->vx;
    sp.y = p.y + g->vy;
    if (g->drag && g->mode == SNIP_MODE_RECT) {
        visual_bounds(&old_vis);
        g->cur = p;
        if (p.x < 0) g->cur.x = 0;
        if (p.y < 0) g->cur.y = 0;
        if (p.x > g->vw) g->cur.x = g->vw;
        if (p.y > g->vh) g->cur.y = g->vh;
        g->sel.left = g->anchor.x < g->cur.x ? g->anchor.x : g->cur.x;
        g->sel.right = g->anchor.x < g->cur.x ? g->cur.x : g->anchor.x;
        g->sel.top = g->anchor.y < g->cur.y ? g->anchor.y : g->cur.y;
        g->sel.bottom = g->anchor.y < g->cur.y ? g->cur.y : g->anchor.y;
        invalidate_visual(&old_vis);
    } else if (g->drag && g->mode == SNIP_MODE_FREE) {
        POINT last = g->pts[g->npts - 1];
        int dx = p.x - last.x, dy = p.y - last.y;
        if (dx * dx + dy * dy >= 4 && g->npts < SNIP_MAX_PTS) {
            RECT seg;
            g->pts[g->npts++] = p;
            SetRect(&seg, (last.x < p.x ? last.x : p.x) - S(8), (last.y < p.y ? last.y : p.y) - S(8),
                    (last.x > p.x ? last.x : p.x) + S(8), (last.y > p.y ? last.y : p.y) + S(8));
            InvalidateRect(g->wnd, &seg, FALSE);
            {   // the size label moves with the box
                RECT box, l;
                lasso_bounds(&box);
                l.left = box.left - S(8); l.top = box.bottom - S(8); l.right = box.left + S(140); l.bottom = box.bottom + S(40);
                InvalidateRect(g->wnd, &l, FALSE);
            }
        }
    } else if (!g->drag) {
        update_lit(sp);
    }
}

static void on_lbutton_up(POINT p)
{
    touch();
    if (!g->drag) return;
    g->drag = FALSE;
    if (GetCapture() == g->wnd) ReleaseCapture();
    if (g->mode == SNIP_MODE_RECT) {
        RECT r = g->sel;
        (void)p;
        if (r.right - r.left >= SNIP_MIN_SIDE && r.bottom - r.top >= SNIP_MIN_SIDE) finish(&r, NULL);
        else { RECT old = g->sel; SetRect(&g->sel, 0, 0, 0, 0); InflateRect(&old, S(8), S(40)); InvalidateRect(g->wnd, &old, FALSE); }
    } else if (g->mode == SNIP_MODE_FREE) {
        RECT box;
        lasso_bounds(&box);
        if (g->npts >= 3 && box.right - box.left >= SNIP_MIN_SIDE && box.bottom - box.top >= SNIP_MIN_SIDE) {
            finish(&box, NULL);
        } else {
            g->npts = 0;
            InvalidateRect(g->wnd, NULL, FALSE);
        }
    }
}

static LRESULT CALLBACK snip_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    POINT p;
    if (!g || wnd != g->wnd) return DefWindowProcW(wnd, msg, wp, lp);
    p.x = (short)LOWORD(lp);
    p.y = (short)HIWORD(lp);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        RECT rc = ps.rcPaint;
        if (!IsRectEmpty(&rc)) paint_overlay(dc, &rc);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;
    case WM_SETFOCUS:
        g->had_focus = TRUE;
        return 0;
    case WM_KILLFOCUS:
        if (g->had_focus && !g->drag) snip_close();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && g->had_focus) snip_close();
        else if (LOWORD(wp) != WA_INACTIVE) g->had_focus = TRUE;
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT cp;
            GetCursorPos(&cp);
            cp.x -= g->vx; cp.y -= g->vy;
            SetCursor(LoadCursorW(NULL, (PtInRect(&g->bar, cp) || PtInRect(&g->hint, cp)) ? IDC_ARROW : IDC_CROSS));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        on_mouse_move(p);
        return 0;
    case WM_LBUTTONDOWN:
        on_lbutton_down(p);
        return 0;
    case WM_LBUTTONUP:
        on_lbutton_up(p);
        return 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
        snip_close();
        return 0;
    case WM_CAPTURECHANGED:
        if (g->drag) {   // the pointer was taken from us mid-drag: nothing is picked
            g->drag = FALSE;
            g->npts = 0;
            SetRect(&g->sel, 0, 0, 0, 0);
            InvalidateRect(wnd, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
        touch();
        if (wp == VK_SHIFT && g->mode == SNIP_MODE_SCREEN) { POINT sp; GetCursorPos(&sp); update_lit(sp); }
        if (msg == WM_KEYUP) return 0;
        if (wp == VK_ESCAPE) { snip_close(); return 0; }
        if (g->drag) return 0;
        if (wp >= '1' && wp <= '4') set_mode((int)(wp - '1'));
        else if (wp >= VK_NUMPAD1 && wp <= VK_NUMPAD4) set_mode((int)(wp - VK_NUMPAD1));
        else if ((wp == VK_RETURN || wp == VK_SPACE) && g->mode == SNIP_MODE_SCREEN) {
            POINT sp;
            RECT r;
            GetCursorPos(&sp);
            update_lit(sp);
            r = g->lit;
            if (g->has_lit) finish(&r, NULL);
        }
        return 0;
    case WM_CLOSE:
    case WM_DISPLAYCHANGE:
        snip_close();
        return 0;
    case WM_DPICHANGED:   // sent when the window is first put across monitors of another density: it keeps its size, never closes
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK || wp == WTS_SESSION_LOGOFF || wp == WTS_CONSOLE_DISCONNECT || wp == WTS_REMOTE_DISCONNECT ||
            wp == WTS_SESSION_REMOTE_CONTROL)
            snip_close();
        return 0;
    case WM_POWERBROADCAST:
    case WM_ENDSESSION:
        snip_close();
        return 0;
    case WM_TIMER:
        if (wp == SNIP_TIMER) {
            BOOL esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
            if (esc && !g->esc_was_down) { snip_close(); return 0; }   // Esc by polling: it works with no keyboard focus
            g->esc_was_down = esc;
            if ((long)(GetTickCount() - g->last_input) > SNIP_IDLE_MS) { snip_close(); return 0; }
            if (g->had_focus && GetForegroundWindow() != g->wnd && !g->drag) { snip_close(); return 0; }   // something else took the front
            if (!g->had_focus && GetForegroundWindow() == g->wnd) g->had_focus = TRUE;
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static BOOL register_class(void)
{
    static BOOL done;
    WNDCLASSEXW wc;
    if (done) return TRUE;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = snip_proc;
    wc.hInstance = g_hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_CROSS);
    wc.lpszClassName = SNIP_CLASS;
    if (!RegisterClassExW(&wc)) return FALSE;
    done = TRUE;
    return TRUE;
}

static HFONT make_font(int px, int weight)
{
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

// The picture of the whole virtual desktop in a 32-bit top-down DIB section.
static BOOL grab(Snip *s)
{
    BITMAPINFO bi;
    HDC screen = GetDC(NULL);
    BOOL ok = FALSE;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = s->vw;
    bi.bmiHeader.biHeight = -s->vh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    s->shot_dc = CreateCompatibleDC(screen);
    if (s->shot_dc) s->shot_bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&s->shot_bits, NULL, 0);
    if (s->shot_bmp && s->shot_bits) {
        s->shot_old = (HBITMAP)SelectObject(s->shot_dc, s->shot_bmp);
        ok = BitBlt(s->shot_dc, 0, 0, s->vw, s->vh, screen, s->vx, s->vy, SRCCOPY | CAPTUREBLT) != 0;
    }
    ReleaseDC(NULL, screen);
    return ok;
}

void snip_open(int mode)
{
    Snip *s;
    POINT at;
    HMONITOR mon;
    HDC dc;
    INPUT in;
    if (!g_cfg.module_record || g) return;
    if (!register_class()) return;
    if (!p_alpha) {
        HMODULE m = LoadLibraryW(L"msimg32.dll");
        if (m) p_alpha = (BOOL (WINAPI *)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION))(void *)GetProcAddress(m, "AlphaBlend");
    }
    s = (Snip *)calloc(1, sizeof(Snip));
    if (!s) return;
    s->vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    s->vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    s->vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    s->vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (s->vw < 1 || s->vh < 1 || (long long)s->vw * s->vh > SNIP_MAX_PIXELS) { free(s); say(TX(T_SNIP_FAIL)); return; }
    s->pts = (POINT *)malloc(sizeof(POINT) * SNIP_MAX_PTS);
    s->mode = mode >= 0 && mode < SNIP_MODES ? mode : (g_cfg.snip_mode >= 0 && g_cfg.snip_mode < SNIP_MODES ? g_cfg.snip_mode : SNIP_MODE_RECT);
    s->hot = -1;
    s->dark = dark_mode();
    if (!s->pts || !grab(s)) {
        free_shot(s, FALSE);
        free(s->pts);
        free(s);
        say(TX(T_SNIP_FAIL));
        return;
    }
    {   // 1 x 1 black for the dimming
        BITMAPINFO bi;
        BYTE *bits = NULL;
        HDC sdc = GetDC(NULL);
        ZeroMemory(&bi, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = 1;
        bi.bmiHeader.biHeight = -1;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        s->black_dc = CreateCompatibleDC(sdc);
        s->black_bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        ReleaseDC(NULL, sdc);
        if (s->black_dc && s->black_bmp) s->black_old = (HBITMAP)SelectObject(s->black_dc, s->black_bmp);
        if (bits) memset(bits, 0, 4);
    }
    GetCursorPos(&at);
    mon = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    s->dpi = (int)dpi_for_monitor(mon);
    if (s->dpi < 96) s->dpi = 96;
    g = s;
    g->font = make_font(S(14), FW_SEMIBOLD);
    g->font_small = make_font(S(13), FW_NORMAL);
    s->last_input = GetTickCount();
    s->esc_was_down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    s->wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, SNIP_CLASS, L"Aimon snip", WS_POPUP, s->vx, s->vy, s->vw, s->vh, NULL, NULL,
                             g_hinst, NULL);
    if (!s->wnd) {
        destroy_overlay(FALSE);
        say(TX(T_SNIP_FAIL));
        return;
    }
    dc = GetDC(s->wnd);
    layout_bar(dc, at);
    ReleaseDC(s->wnd, dc);
    WTSRegisterSessionNotification(s->wnd, NOTIFY_FOR_THIS_SESSION);
    ShowWindow(s->wnd, SW_SHOWNA);
    SetWindowPos(s->wnd, HWND_TOPMOST, s->vx, s->vy, s->vw, s->vh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    // The hotkey came through a hook, so Windows may not let her take the front: one empty mouse event makes this process the last to have
    // had input. Never a key (no modifier is ever injected).
    ZeroMemory(&in, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof(in));
    SetForegroundWindow(s->wnd);
    SetFocus(s->wnd);
    if (GetForegroundWindow() == s->wnd) s->had_focus = TRUE;
    SetTimer(s->wnd, SNIP_TIMER, SNIP_TICK_MS, NULL);
    InvalidateRect(s->wnd, NULL, FALSE);
    update_lit(at);
}

void snip_hotkey(void)
{
    if (!g_cfg.module_record) return;
    if (g) { snip_close(); return; }
    snip_open(-1);
}

void snip_config_changed(void)
{
    if (!g_cfg.module_record) snip_close();
}

void snip_shutdown(void)
{
    snip_close();
    if (g_clip_timer) { KillTimer(NULL, g_clip_timer); g_clip_timer = 0; }
    if (g_clip_pending) {
        if (g_clip_pending->png) GlobalFree(g_clip_pending->png);
        if (g_clip_pending->dib) GlobalFree(g_clip_pending->dib);
        free(g_clip_pending);
        g_clip_pending = NULL;
    }
    if (g_worker) { WaitForSingleObject(g_worker, 3000); CloseHandle(g_worker); g_worker = NULL; }
}

// ---------------------------------------------------------------------------
// The result

// -1 means another application has the clipboard; the UI timer retries it.
static int clipboard_set(Done *d)
{
    UINT png_fmt = RegisterClipboardFormatW(L"PNG");
    BOOL ok = FALSE;
    if (!d->dib && (!png_fmt || !d->png)) return 0;
    if (!OpenClipboard(g_main_wnd)) return -1;
    if (EmptyClipboard()) {
        if (d->dib && SetClipboardData(CF_DIB, d->dib)) { d->dib = NULL; ok = TRUE; }
        if (png_fmt && d->png && SetClipboardData(png_fmt, d->png)) { d->png = NULL; ok = TRUE; }
    }
    CloseClipboard();
    return ok ? 1 : 0;
}

static void CALLBACK clipboard_retry(HWND hwnd, UINT msg, UINT_PTR id, DWORD now)
{
    int result;
    Done *d;
    (void)hwnd; (void)msg; (void)now;
    if (!g_clip_pending || id != g_clip_timer) return;
    if (g_clip_pending->sequence != g_capture_sequence) {
        KillTimer(NULL, g_clip_timer);
        g_clip_timer = 0;
        d = g_clip_pending;
        g_clip_pending = NULL;
        if (d->sequence == g_capture_sequence) snip_result(d, FALSE);
        else {
            if (d->png) GlobalFree(d->png);
            if (d->dib) GlobalFree(d->dib);
            free(d);
        }
        return;
    }
    result = clipboard_set(g_clip_pending);
    if (result < 0 && GetTickCount() - g_clip_started < 2000) return;
    KillTimer(NULL, g_clip_timer);
    g_clip_timer = 0;
    d = g_clip_pending;
    g_clip_pending = NULL;
    snip_result(d, result > 0);
}

static const WCHAR *file_part(const WCHAR *path)
{
    const WCHAR *s = wcsrchr(path, L'\\');
    return s ? s + 1 : path;
}

void snip_on_done(LPARAM lp)
{
    Done *d = (Done *)lp;
    int result;
    if (!d) return;
    if (d->sequence != g_capture_sequence) {
        if (d->png) GlobalFree(d->png);
        if (d->dib) GlobalFree(d->dib);
        free(d);
        return;
    }
    // A later capture supersedes a pending one: it must not overwrite the newer image.
    if (g_clip_pending) {
        Done *old = g_clip_pending;
        KillTimer(NULL, g_clip_timer);
        g_clip_timer = 0;
        g_clip_pending = NULL;
        if (old->png) GlobalFree(old->png);
        if (old->dib) GlobalFree(old->dib);
        free(old);
    }
    if (!d->ok) { snip_result(d, FALSE); return; }
    result = clipboard_set(d);
    if (result < 0) {
        g_clip_pending = d;
        g_clip_started = GetTickCount();
        g_clip_timer = SetTimer(NULL, 0, 50, clipboard_retry);
        if (g_clip_timer) return;
        g_clip_pending = NULL;
    }
    snip_result(d, result > 0);
}

static void snip_result(Done *d, BOOL clip)
{
    if (!d->ok) {
        say(TX(T_SNIP_FAIL));
    } else {
        SecretaryCard c;
        WCHAR size[64];
        if (d->saved) lstrcpynW(g_last_path, d->path, MAX_PATH);
        else g_last_path[0] = 0;
        if (!clip && !d->saved) {
            say(TX(T_SNIP_FAIL));
        } else if (tailmon_presence_holds() && !secretary_presence_offscreen()) {
            ZeroMemory(&c, sizeof(c));
            c.kind = SECRETARY_CARD_SNIP;
            c.life_ms = SECRETARY_NOTE_ACTION_MS;
            lstrcpynW(c.when, TX(T_SNIP_DONE), 24);
            _snwprintf(size, 63, L"%d \x00D7 %d", d->w, d->h);
            size[63] = 0;
            if (clip) {
                lstrcpynW(c.title, TX(T_SNIP_PASTE), 128);
                lstrcpynW(c.sub, size, 64);
            } else {
                lstrcpynW(c.title, file_part(d->path), 128);   // the clipboard was busy: the file is what there is
                lstrcpynW(c.sub, size, 64);
            }
            g_last_phone = FALSE;
            if (d->saved) {
                if (g_cfg.module_snap && parcel_can_send()) {   // 화면 보내기 is on: the button sends it to the phone
                    g_last_phone = TRUE;
                    lstrcpynW(c.button, TX(T_SNIP_PHONE), 16);
                    lstrcpynW(c.close, TX(T_AW_DL_OPEN), 16);
                } else {
                    lstrcpynW(c.button, TX(T_AW_DL_OPEN), 16);
                    lstrcpynW(c.close, TX(T_SNIP_FOLDER), 16);
                }
            }
            secretary_card_show(&c);
        } else {
            WCHAR text[200];
            _snwprintf(text, 199, L"%ls \x00B7 %ls", TX(T_SNIP_DONE), clip ? TX(T_SNIP_PASTE) : file_part(d->path));
            text[199] = 0;
            tray_balloon(TX(T_SNIP_ITEM), text);
        }
    }
    if (d->png) GlobalFree(d->png);
    if (d->dib) GlobalFree(d->dib);
    free(d);
}

// The card's two actions (secretary.c). With 화면 보내기 on: 0 = 폰으로 보내기, 1 = 열기; else 0 = 열기, 1 = 폴더.
void snip_card_click(int which)
{
    WCHAR args[MAX_PATH + 24];
    if (!g_last_path[0] || GetFileAttributesW(g_last_path) == INVALID_FILE_ATTRIBUTES) return;
    if (g_last_phone && which == 0) {
        parcel_send_path(g_last_path, TRUE);
    } else if (which == 0 || g_last_phone) {
        ShellExecuteW(NULL, L"open", g_last_path, NULL, NULL, SW_SHOWNORMAL);
    } else {
        _snwprintf(args, MAX_PATH + 23, L"/select,\"%ls\"", g_last_path);
        args[MAX_PATH + 23] = 0;
        ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
    }
}
