// aimon_widget.c - the summon widget: a small orb on the screen while Aimon is on another device (or parked, or with
// nobody). Pressing it summons her to this PC; dragging it moves it, and it settles on the nearer side edge.
// Kim 2026-12-03: "leave small modern designed widget on the screen when not on the screen, then pressing them to
// summon aimon both on pc and mobile". The phone has the same widget (TailmonService.java SummonWidget).
//
// Look: a dark glass orb with a violet-to-teal ring and the active form's standing drawing inside (her own picture,
// secretary_still_picture: no drawn art), a soft shadow; hovering lights the ring and slides out a pill with
// "이 PC로 소환"; a press shrinks it a little and sends a ring outwards. It fades in and out.
//
// A long press (held 500 ms without dragging) or a right-click opens the tray's menu (아이몬을 이 PC로 소환, 아이몬 메뉴
// 열기, 종료; Kim 2026-12-03: "long press of circle widget ... equals to right clicking tray").
//
// One layered top-most tool window of its own (no activation, left out of screen captures); a 400 ms timer decides
// whether it shows (tailmon_presence_elsewhere, no full-screen window in front) and a 15 ms timer runs while it
// animates. Its place is stored per PC (registry, next to the pet's), as the orb's centre. UI thread only.
#include "common.h"
#include "aimon_text.h"
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>

#define WIDGET_CLASS   L"AimonSummonWidget"
#define WIDGET_KEY     L"Software\\vim mouse\\Secretary"
#define CHECK_TIMER    1
#define ANIM_TIMER     2
#define HOLD_TIMER     3
#define HOLD_MS        500    // a press held this long without dragging is a long press: the tray menu
#define CHECK_MS       400
#define ANIM_MS        15
#define ORB            50     // the orb's diameter (96-dpi px)
#define PAD            8      // room for the shadow, the glow and the press ring
#define PILL_W         128    // the label's width (fits "기기가 꺼져 있어요")
#define PILL_H         30
#define GAP            8      // between the orb and the label
#define EDGE           10     // from the screen's side edge
#define FADE_MS        180
#define HOVER_MS       140
#define PULSE_MS       520
#define DRAG_SLOP      4

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

typedef struct {
    HDC dc;
    HBITMAP dib;
    HGDIOBJ old;
    DWORD *pixels;
    GpBitmap *bitmap;
    GpGraphics *graphics;
    SIZE size;
} WCanvas;

static HWND g_wnd;
static WCanvas g_canvas;
static ULONG_PTR g_gdiplus;
static BOOL g_gdiplus_ok;
static UINT g_dpi = 96;
static POINT g_center;           // the orb's centre on the screen
static BOOL g_center_set;
static BOOL g_left;              // on the left edge: the label opens to the right
static BOOL g_want;              // it should show (the check timer's last answer)
static double g_alpha;           // 0..1 fade
static double g_hover_t;         // 0..1 hover
static BOOL g_hover, g_pressed, g_dragging, g_tracking, g_held;
static POINT g_press_at, g_press_center;
static DWORD g_last_anim, g_pulse_at;
static BOOL g_animating;
// Feedback after a tap (Kim 2026-12-03: "when i click widget, no feedback on the ui"): 1 = summoning (a rotating arc on
// the ring, the label "소환 중…"), 2 = failed (red ring, the reason in the label for a moment); see
// tailmon_presence_summon_state. g_mode_t fades the label and the ring's overlay in and out.
#define SPIN_MS        1100
static int g_mode, g_mode_kind;  // now / the last non-zero one (the overlay fades out as that kind)
static double g_mode_t;
static WCHAR g_note[40];
static DWORD *g_still;          // the active form's standing drawing (BGRA, premultiplied)
static int g_still_w, g_still_h;
static char g_still_form[40];

static int wpx(int n) { return MulDiv(n, (int)g_dpi, 96); }

static void canvas_free(WCanvas *c)
{
    if (c->graphics) GdipDeleteGraphics(c->graphics);
    if (c->bitmap) GdipDisposeImage((GpImage *)c->bitmap);
    if (c->old) SelectObject(c->dc, c->old);
    if (c->dib) DeleteObject(c->dib);
    if (c->dc) DeleteDC(c->dc);
    ZeroMemory(c, sizeof(*c));
}

static BOOL canvas_make(WCanvas *c, int width, int height)
{
    BITMAPINFO info;
    if (c->dib && c->size.cx == width && c->size.cy == height) return TRUE;
    canvas_free(c);
    ZeroMemory(&info, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    c->dc = CreateCompatibleDC(NULL);
    if (!c->dc) return FALSE;
    c->dib = CreateDIBSection(c->dc, &info, DIB_RGB_COLORS, (void **)&c->pixels, NULL, 0);
    if (!c->dib) goto fail;
    c->old = SelectObject(c->dc, c->dib);
    if (GdipCreateBitmapFromScan0(width, height, width * 4, PixelFormat32bppPARGB, (BYTE *)c->pixels, &c->bitmap) != Ok ||
        GdipGetImageGraphicsContext((GpImage *)c->bitmap, &c->graphics) != Ok)
        goto fail;
    c->size.cx = width;
    c->size.cy = height;
    GdipSetSmoothingMode(c->graphics, SmoothingModeAntiAlias);
    GdipSetInterpolationMode(c->graphics, InterpolationModeHighQualityBicubic);
    GdipSetPixelOffsetMode(c->graphics, PixelOffsetModeHighQuality);
    GdipSetTextRenderingHint(c->graphics, TextRenderingHintAntiAliasGridFit);
    return TRUE;
fail:
    canvas_free(c);
    return FALSE;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static double ease_out(double t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t); }
static ARGB argb(int a, int r, int g, int b)
{
    return ((ARGB)clampi(a, 0, 255) << 24) | ((ARGB)r << 16) | ((ARGB)g << 8) | (ARGB)b;
}

// ---------------------------------------------------------------------------
// Place

static RECT work_at(POINT p)
{
    MONITORINFO mi;
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    RECT r = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) r = mi.rcWork;
    g_dpi = mon ? dpi_for_monitor(mon) : 96;
    if (!g_dpi) g_dpi = 96;
    return r;
}

// The orb's centre kept on its monitor, on the nearer side edge (Kim: a small widget, out of the way).
static void settle(void)
{
    RECT w = work_at(g_center);
    int r = wpx(ORB) / 2, top = w.top + wpx(EDGE) + r, bottom = w.bottom - wpx(EDGE) - r;
    g_left = g_center.x < (w.left + w.right) / 2;
    g_center.x = g_left ? w.left + wpx(EDGE) + r : w.right - wpx(EDGE) - r;
    g_center.y = clampi(g_center.y, top, bottom);
}

static void load_place(void)
{
    HKEY key;
    POINT p;
    DWORD size = sizeof(p), type = 0;
    g_center_set = FALSE;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, WIDGET_KEY, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"Widget", NULL, &type, (BYTE *)&p, &size) == ERROR_SUCCESS && type == REG_BINARY &&
            size == sizeof(p)) {
            g_center = p;
            g_center_set = TRUE;
        }
        RegCloseKey(key);
    }
    if (!g_center_set) {   // first time: the primary monitor's right edge, a little below the middle
        RECT w;
        POINT origin = {0, 0};
        w = work_at(origin);
        g_center.x = w.right;
        g_center.y = w.top + (w.bottom - w.top) * 62 / 100;
    }
    settle();
}

static void store_place(void)
{
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, WIDGET_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(key, L"Widget", 0, REG_BINARY, (const BYTE *)&g_center, sizeof(g_center));
        RegCloseKey(key);
    }
}

// The window: the orb plus room for the label on the screen's inner side.
static void window_rect(RECT *out)
{
    int r = wpx(ORB) / 2 + wpx(PAD), label = wpx(GAP + PILL_W);
    out->top = g_center.y - r;
    out->bottom = g_center.y + r;
    if (g_left) { out->left = g_center.x - r; out->right = g_center.x + r + label; }
    else { out->left = g_center.x - r - label; out->right = g_center.x + r; }
}

// ---------------------------------------------------------------------------
// Picture

static void refresh_still(void)
{
    const char *form = secretary_active_form();
    int w = 0, h = 0;
    DWORD *p;
    if (g_still && strcmp(form, g_still_form) == 0) return;
    p = secretary_still_picture(&w, &h);
    if (!p) return;   // not built yet: the orb shows without her for now
    free(g_still);
    g_still = p;
    g_still_w = w;
    g_still_h = h;
    snprintf(g_still_form, sizeof(g_still_form), "%s", form);
}

static void fill_circle(GpGraphics *g, REAL cx, REAL cy, REAL r, ARGB c)
{
    GpSolidFill *b;
    if (GdipCreateSolidFill(c, &b) != Ok) return;
    GdipFillEllipse(g, (GpBrush *)b, cx - r, cy - r, r * 2, r * 2);
    GdipDeleteBrush((GpBrush *)b);
}

static void rounded_path(GpPath *path, REAL x, REAL y, REAL w, REAL h, REAL r)
{
    REAL d = r * 2;
    GdipAddPathArc(path, x, y, d, d, 180, 90);
    GdipAddPathArc(path, x + w - d, y, d, d, 270, 90);
    GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArc(path, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(path);
}

static void draw_label(GpGraphics *g, REAL orb_cx, REAL cy, REAL r, double t, const WCHAR *text)
{
    GpPath *path = NULL;
    GpSolidFill *fill = NULL, *ink = NULL;
    GpFontFamily *family = NULL;
    GpFont *font = NULL;
    GpStringFormat *format = NULL;
    REAL w = (REAL)wpx(PILL_W), h = (REAL)wpx(PILL_H), slide = (REAL)(wpx(10) * (1.0 - t));
    REAL x = g_left ? orb_cx + r + wpx(GAP) - slide : orb_cx - r - wpx(GAP) - w + slide, y = cy - h / 2;
    RectF box;
    int a = (int)(235 * t * g_alpha);
    if (a <= 0) return;
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    rounded_path(path, x, y, w, h, h / 2);
    if (GdipCreateSolidFill(argb(a, 24, 22, 38), &fill) == Ok) GdipFillPath(g, (GpBrush *)fill, path);
    {
        GpPen *pen;
        if (GdipCreatePen1(argb((int)(70 * t * g_alpha), 255, 255, 255), (REAL)wpx(1), UnitPixel, &pen) == Ok) {
            GdipDrawPath(g, pen, path);
            GdipDeletePen(pen);
        }
    }
    if ((GdipCreateFontFamilyFromName(L"Malgun Gothic", NULL, &family) == Ok ||
         GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &family) == Ok) &&
        GdipCreateFont(family, (REAL)wpx(13), FontStyleBold, UnitPixel, &font) == Ok &&
        GdipCreateStringFormat(0, 0, &format) == Ok &&
        GdipCreateSolidFill(argb((int)(255 * t * g_alpha), 255, 255, 255), &ink) == Ok) {
        GdipSetStringFormatAlign(format, StringAlignmentCenter);
        GdipSetStringFormatLineAlign(format, StringAlignmentCenter);
        box.X = x; box.Y = y; box.Width = w; box.Height = h;
        GdipDrawString(g, text, -1, font, &box, format, (GpBrush *)ink);
    }
    if (ink) GdipDeleteBrush((GpBrush *)ink);
    if (format) GdipDeleteStringFormat(format);
    if (font) GdipDeleteFont(font);
    if (family) GdipDeleteFontFamily(family);
    if (fill) GdipDeleteBrush((GpBrush *)fill);
    GdipDeletePath(path);
}

static void render(void)
{
    RECT wr;
    GpGraphics *g;
    REAL r, cx, cy, scale;
    DWORD now = GetTickCount();
    double pulse = g_pulse_at ? (double)(now - g_pulse_at) / PULSE_MS : 2.0;
    double appear = ease_out(g_alpha), hover = ease_out(g_hover_t);
    POINT at, src = {0, 0};
    SIZE size;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};

    if (!g_wnd || !g_gdiplus_ok) return;
    window_rect(&wr);
    if (!canvas_make(&g_canvas, wr.right - wr.left, wr.bottom - wr.top)) return;
    g = g_canvas.graphics;
    GdipGraphicsClear(g, 0);
    scale = (REAL)((0.86 + 0.14 * appear) * (g_pressed ? 0.93 : 1.0) * (1.0 + 0.04 * hover));
    r = (REAL)wpx(ORB) / 2 * scale;
    cx = (REAL)(g_center.x - wr.left);
    cy = (REAL)(g_center.y - wr.top);

    // the press ring going outwards
    if (pulse < 1.0) {
        GpPen *pen;
        double k = ease_out(pulse);
        REAL rr = r + (REAL)(wpx(PAD) * k);
        if (GdipCreatePen1(argb((int)(200 * (1.0 - k) * g_alpha), 139, 124, 255), (REAL)wpx(2), UnitPixel, &pen) == Ok) {
            GdipDrawEllipse(g, pen, cx - rr, cy - rr, rr * 2, rr * 2);
            GdipDeletePen(pen);
        }
    }
    // shadow and glow
    fill_circle(g, cx, cy + (REAL)wpx(2), r + (REAL)wpx(3), argb((int)(28 * g_alpha), 0, 0, 0));
    fill_circle(g, cx, cy + (REAL)wpx(1), r + (REAL)wpx(1), argb((int)(40 * g_alpha), 0, 0, 0));
    if (hover > 0) fill_circle(g, cx, cy, r + (REAL)wpx(4), argb((int)(70 * hover * g_alpha), 124, 108, 255));
    // the glass orb: a dark violet gradient
    {
        GpLineGradient *body;
        GpPointF a = {cx - r, cy - r}, b = {cx + r, cy + r};
        if (GdipCreateLineBrush(&a, &b, argb((int)(240 * g_alpha), 46, 40, 78), argb((int)(240 * g_alpha), 20, 22, 38),
                                WrapModeTile, &body) == Ok) {
            GdipFillEllipse(g, (GpBrush *)body, cx - r, cy - r, r * 2, r * 2);
            GdipDeleteBrush((GpBrush *)body);
        }
    }
    // her standing drawing, clipped to the orb, feet near the bottom
    if (g_still) {
        GpBitmap *pic;
        GpPath *clip;
        if (GdipCreateBitmapFromScan0(g_still_w, g_still_h, g_still_w * 4, PixelFormat32bppPARGB, (BYTE *)g_still, &pic) == Ok) {
            REAL inner = r * 0.92f, dh = r * 2.05f, dw = dh * (REAL)g_still_w / (REAL)g_still_h;
            GpImageAttributes *ia = NULL;
            if (GdipCreatePath(FillModeAlternate, &clip) == Ok) {
                GdipAddPathEllipse(clip, cx - inner, cy - inner, inner * 2, inner * 2);
                GdipSetClipPath(g, clip, CombineModeReplace);
                if (g_alpha < 0.999 && GdipCreateImageAttributes(&ia) == Ok) {
                    ColorMatrix m;
                    ZeroMemory(&m, sizeof(m));
                    m.m[0][0] = m.m[1][1] = m.m[2][2] = m.m[4][4] = 1.0f;
                    m.m[3][3] = (REAL)g_alpha;
                    GdipSetImageAttributesColorMatrix(ia, ColorAdjustTypeDefault, TRUE, &m, NULL, ColorMatrixFlagsDefault);
                }
                GdipDrawImageRectRect(g, (GpImage *)pic, cx - dw / 2, cy + inner - dh * 0.96f, dw, dh, 0, 0,
                                      (REAL)g_still_w, (REAL)g_still_h, UnitPixel, ia, NULL, NULL);
                if (ia) GdipDisposeImageAttributes(ia);
                GdipResetClip(g);
                GdipDeletePath(clip);
            }
            GdipDisposeImage((GpImage *)pic);
        }
    }
    // the ring: violet to teal, brighter on hover; a soft highlight across the top
    {
        GpLineGradient *ring;
        GpPen *pen;
        GpPointF a = {cx - r, cy - r}, b = {cx + r, cy + r};
        int ra = (int)((170 + 85 * hover) * g_alpha);
        if (GdipCreateLineBrush(&a, &b, argb(ra, 139, 124, 255), argb(ra, 94, 234, 212), WrapModeTile, &ring) == Ok) {
            if (GdipCreatePen2((GpBrush *)ring, (REAL)wpx(2), UnitPixel, &pen) == Ok) {
                REAL rr = r - (REAL)wpx(1);
                GdipDrawEllipse(g, pen, cx - rr, cy - rr, rr * 2, rr * 2);
                GdipDeletePen(pen);
            }
            GdipDeleteBrush((GpBrush *)ring);
        }
        if (GdipCreatePen1(argb((int)(46 * g_alpha), 255, 255, 255), (REAL)wpx(1), UnitPixel, &pen) == Ok) {
            REAL rr = r - (REAL)wpx(4);
            GdipDrawArc(g, pen, cx - rr, cy - rr, rr * 2, rr * 2, 200, 140);
            GdipDeletePen(pen);
        }
    }
    if (g_mode_t > 0.01) {   // the summoning arc, or the failure ring
        GpPen *pen;
        double k = ease_out(g_mode_t);
        REAL rr = r - (REAL)wpx(1);
        if (g_mode_kind == 1) {
            REAL start = (REAL)((now % SPIN_MS) * 360.0 / SPIN_MS - 90.0);
            fill_circle(g, cx, cy, r + (REAL)wpx(4), argb((int)((34 + 26 * sin(now * 6.2832 / 900.0)) * k * g_alpha), 124, 108, 255));
            if (GdipCreatePen1(argb((int)(150 * k * g_alpha), 139, 124, 255), (REAL)wpx(3), UnitPixel, &pen) == Ok) {
                GdipDrawArc(g, pen, cx - rr, cy - rr, rr * 2, rr * 2, start - 80, 80);
                GdipDeletePen(pen);
            }
            if (GdipCreatePen1(argb((int)(255 * k * g_alpha), 94, 234, 212), (REAL)wpx(3), UnitPixel, &pen) == Ok) {
                GdipDrawArc(g, pen, cx - rr, cy - rr, rr * 2, rr * 2, start, 100);
                GdipDeletePen(pen);
            }
        } else if (GdipCreatePen1(argb((int)(230 * k * g_alpha), 255, 120, 140), (REAL)wpx(2), UnitPixel, &pen) == Ok) {
            GdipDrawEllipse(g, pen, cx - rr, cy - rr, rr * 2, rr * 2);
            GdipDeletePen(pen);
        }
    }
    {
        double lab = hover > ease_out(g_mode_t) ? hover : ease_out(g_mode_t);
        if (lab > 0.01 && !g_dragging)
            draw_label(g, cx, cy, r, lab, g_mode_t <= 0.01 ? TX(T_W_SUMMON) : g_mode_kind == 1 ? TX(T_W_SUMMONING) : g_note);
    }
    GdipFlush(g, FlushIntentionSync);

    at.x = wr.left;
    at.y = wr.top;
    size = g_canvas.size;
    UpdateLayeredWindow(g_wnd, NULL, &at, &size, g_canvas.dc, &src, 0, &blend, ULW_ALPHA);
}

// ---------------------------------------------------------------------------
// When it shows

// A window that covers its whole monitor (a game, a video, a presentation) is in front: stay out of the way.
// A maximized window is not one: with the taskbar set to auto-hide the work area is the whole monitor, so every
// maximized browser or app covered it and the widget never showed (Kim 2026-12-03: "i don't see widget from pc
// when aimon is on my phone"). Real full screen (F11, video, games) is not maximized.
static BOOL fullscreen_in_front(void)
{
    HWND fg = GetForegroundWindow();
    RECT r;
    MONITORINFO mi;
    WCHAR cls[64];
    if (!fg || fg == g_wnd || IsZoomed(fg) || !GetWindowRect(fg, &r)) return FALSE;
    if (GetClassNameW(fg, cls, 64) &&
        (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")))
        return FALSE;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi)) return FALSE;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right &&
           r.bottom >= mi.rcMonitor.bottom;
}

static void animate(BOOL on)
{
    if (on && !g_animating) {
        g_animating = TRUE;
        g_last_anim = GetTickCount();
        SetTimer(g_wnd, ANIM_TIMER, ANIM_MS, NULL);
    } else if (!on && g_animating) {
        g_animating = FALSE;
        KillTimer(g_wnd, ANIM_TIMER);
    }
}

// Takes the presence module's summoning state; TRUE when it changed.
static BOOL sync_mode(void)
{
    WCHAR note[40];
    int m;
    note[0] = 0;
    m = tailmon_presence_summon_state(note, 40);
    if (m == 2) lstrcpynW(g_note, note, 40);
    if (m == g_mode) return FALSE;
    g_mode = m;
    if (m) g_mode_kind = m;
    return TRUE;
}

static void check(void)
{
    BOOL want;
    if (sync_mode()) animate(TRUE);
    // While she is on her way this PC owns her, so she is no longer "elsewhere": the orb stays for the summoning.
    want = g_cfg.secretary_enabled && (tailmon_presence_elsewhere() || g_mode) && !fullscreen_in_front();
    if (want && !g_want) {
        refresh_still();
        settle();
        if (!IsWindowVisible(g_wnd)) {
            g_alpha = 0;
            render();
            ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
        }
        SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (want && IsWindowVisible(g_wnd) &&
               (!(GetWindowLongW(g_wnd, GWL_EXSTYLE) & WS_EX_TOPMOST) || uia_window_sunk(g_wnd))) {
        // Shown, but put under ordinary windows since (secretary.c restore_topmost): back on top.
        SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (want && strcmp(secretary_active_form(), g_still_form) != 0) {   // another Aimon became active
        refresh_still();
        render();
    }
    if (want != g_want) {
        g_want = want;
        animate(TRUE);
    }
}

static void step(void)
{
    DWORD now = GetTickCount();
    double dt = (double)(now - g_last_anim);
    BOOL busy = FALSE;
    g_last_anim = now;
    if (sync_mode()) check();
    if (g_mode) { tailmon_presence_summon_poll(); busy = TRUE; }
    if (g_mode && g_mode_t < 1.0) { g_mode_t += dt / HOVER_MS; if (g_mode_t > 1.0) g_mode_t = 1.0; }
    if (!g_mode && g_mode_t > 0.0) { g_mode_t -= dt / HOVER_MS; if (g_mode_t < 0.0) g_mode_t = 0.0; busy = TRUE; }
    if (g_want && g_alpha < 1.0) { g_alpha += dt / FADE_MS; if (g_alpha > 1.0) g_alpha = 1.0; busy = TRUE; }
    if (!g_want && g_alpha > 0.0) { g_alpha -= dt / FADE_MS; if (g_alpha < 0.0) g_alpha = 0.0; busy = TRUE; }
    if (g_hover && g_hover_t < 1.0) { g_hover_t += dt / HOVER_MS; if (g_hover_t > 1.0) g_hover_t = 1.0; busy = TRUE; }
    if (!g_hover && g_hover_t > 0.0) { g_hover_t -= dt / HOVER_MS; if (g_hover_t < 0.0) g_hover_t = 0.0; busy = TRUE; }
    if (g_pulse_at && now - g_pulse_at < PULSE_MS) busy = TRUE;
    else g_pulse_at = 0;
    if (!g_want && g_alpha <= 0.0) {
        ShowWindow(g_wnd, SW_HIDE);
        g_hover = FALSE;
        g_hover_t = 0;
        animate(FALSE);
        return;
    }
    render();
    if (!busy && !g_pressed) animate(FALSE);
}

// ---------------------------------------------------------------------------
// Window

static BOOL on_orb(LPARAM lp)
{
    RECT wr;
    int dx, dy, r = wpx(ORB) / 2 + wpx(2);
    window_rect(&wr);
    dx = GET_X_LPARAM(lp) + wr.left - g_center.x;
    dy = GET_Y_LPARAM(lp) + wr.top - g_center.y;
    return dx * dx + dy * dy <= r * r;
}

// The tray's right-click menu at the pointer (main.c runs it on its own window, as for a right-click on her).
static void open_menu(void)
{
    POINT p;
    GetCursorPos(&p);
    app_log(L"aimon widget: menu");
    PostMessageW(g_main_wnd, WM_APP_SECRETARY_MENU, (WPARAM)p.x, (LPARAM)p.y);
}

static LRESULT CALLBACK widget_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (wp == CHECK_TIMER) check();
        else if (wp == ANIM_TIMER) step();
        else if (wp == HOLD_TIMER) {
            KillTimer(hwnd, HOLD_TIMER);
            if (g_pressed && !g_dragging) {   // a long press: the menu, and the release that follows does nothing
                g_held = TRUE;
                g_pressed = FALSE;
                g_hover = FALSE;
                if (GetCapture() == hwnd) ReleaseCapture();
                animate(TRUE);
                render();
                open_menu();
            }
        }
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        POINT p;
        if (!g_tracking) {
            TRACKMOUSEEVENT t;
            ZeroMemory(&t, sizeof(t));
            t.cbSize = sizeof(t);
            t.dwFlags = TME_LEAVE;
            t.hwndTrack = hwnd;
            g_tracking = TrackMouseEvent(&t);
        }
        if (g_pressed) {
            GetCursorPos(&p);
            if (!g_dragging && (abs(p.x - g_press_at.x) > wpx(DRAG_SLOP) || abs(p.y - g_press_at.y) > wpx(DRAG_SLOP))) {
                g_dragging = TRUE;
                KillTimer(hwnd, HOLD_TIMER);   // a drag is not a long press
            }
            if (g_dragging) {
                g_center.x = g_press_center.x + p.x - g_press_at.x;
                g_center.y = g_press_center.y + p.y - g_press_at.y;
                g_hover = FALSE;
                render();
            }
        } else if (on_orb(lp) != g_hover) {
            g_hover = !g_hover;
            animate(TRUE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = FALSE;
        if (g_hover && !g_pressed) { g_hover = FALSE; animate(TRUE); }
        return 0;
    case WM_LBUTTONDOWN:
        if (!on_orb(lp)) return 0;
        g_pressed = TRUE;
        g_dragging = FALSE;
        g_held = FALSE;
        GetCursorPos(&g_press_at);
        g_press_center = g_center;
        SetCapture(hwnd);
        SetTimer(hwnd, HOLD_TIMER, HOLD_MS, NULL);
        animate(TRUE);
        render();
        return 0;
    case WM_RBUTTONUP:
        if (on_orb(lp) && !g_pressed) open_menu();
        return 0;
    case WM_LBUTTONUP:
        KillTimer(hwnd, HOLD_TIMER);
        if (g_held) { g_held = FALSE; return 0; }
        if (!g_pressed) return 0;
        g_pressed = FALSE;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (g_dragging) {
            g_dragging = FALSE;
            settle();
            store_place();
        } else {
            if (g_mode == 1) {   // she is on her way already: a second tap does nothing
                app_log(L"aimon widget: tap while summoning, ignored");
            } else {
                app_log(L"aimon widget: summon");
                g_pulse_at = GetTickCount();
                tailmon_presence_summon();
                if (sync_mode()) check();   // the arc and "소환 중…" start with the tap, not 400 ms later
            }
        }
        animate(TRUE);
        render();
        return 0;
    case WM_CAPTURECHANGED:
        if (g_pressed && (HWND)lp != hwnd) {
            KillTimer(hwnd, HOLD_TIMER);
            g_pressed = g_dragging = FALSE;
            settle();
            animate(TRUE);
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        settle();
        if (IsWindowVisible(hwnd)) render();
        return 0;
    case WM_DPICHANGED:
        return 0;   // the size follows the monitor under the orb (work_at), not Windows' suggestion
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// The orb as a target of Vim's click hints (hint.c include_secretary; Kim 2026-12-08: "make aimon summon clickable with vim
// navigator"): UI Automation skips this process, so the orb is offered like her own body. The hint's click is a real
// press and release at the orb's centre, which the window takes as a tap (a right-click hint opens the menu).
BOOL aimon_widget_hint_target(const RECT *monitor, ClickTarget *target)
{
    int r;
    if (!g_wnd || !g_want || !IsWindowVisible(g_wnd) || g_pressed || g_dragging || !PtInRect(monitor, g_center))
        return FALSE;
    r = wpx(ORB) / 2;
    target->click = g_center;
    SetRect(&target->rc, g_center.x - r, g_center.y - r, g_center.x + r, g_center.y + r);
    IntersectRect(&target->rc, &target->rc, monitor);
    return TRUE;
}

void aimon_widget_init(void)
{
    WNDCLASSW cls;
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    if (g_wnd) return;
    if (GdiplusStartup(&g_gdiplus, &input, NULL) != Ok) { app_log(L"aimon widget: GDI+ did not start"); return; }
    g_gdiplus_ok = TRUE;
    ZeroMemory(&cls, sizeof(cls));
    cls.lpfnWndProc = widget_proc;
    cls.hInstance = g_hinst;
    cls.hCursor = LoadCursorW(NULL, IDC_HAND);
    cls.lpszClassName = WIDGET_CLASS;
    RegisterClassW(&cls);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, WIDGET_CLASS,
                            TX(T_W_TITLE), WS_POPUP, 0, 0, 1, 1, NULL, NULL, g_hinst, NULL);
    if (!g_wnd) { app_log(L"aimon widget: no window (%lu)", GetLastError()); return; }
    {   // a desktop control, not content: left out of screen recordings and captures (Windows 10 2004+)
        typedef BOOL (WINAPI *Affinity)(HWND, DWORD);
        Affinity set = (Affinity)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowDisplayAffinity");
        if (set) set(g_wnd, WDA_EXCLUDEFROMCAPTURE);
    }
    load_place();
    SetTimer(g_wnd, CHECK_TIMER, CHECK_MS, NULL);
}

void aimon_widget_shutdown(void)
{
    if (g_wnd) {
        KillTimer(g_wnd, CHECK_TIMER);
        KillTimer(g_wnd, ANIM_TIMER);
        KillTimer(g_wnd, HOLD_TIMER);
        DestroyWindow(g_wnd);
        g_wnd = NULL;
    }
    canvas_free(&g_canvas);
    free(g_still);
    g_still = NULL;
    g_still_form[0] = 0;
    g_want = FALSE;
    g_animating = FALSE;
    g_alpha = 0;
    g_mode = g_mode_kind = 0;
    g_mode_t = 0;
    if (g_gdiplus_ok) { GdiplusShutdown(g_gdiplus); g_gdiplus_ok = FALSE; }
}
