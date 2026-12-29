// notice.c - state notices: a short card at the bottom of the screen in front that says what a key just switched and
// how to switch it back. Kim 2026-12-08: "give feedback that they have to alt+t again for turn it on again. same with
// capslock on, or other functions. focus on user convenience, liability and no confusion using this service".
//
// Any thread posts WM_APP_NOTICE (notice_post; the keyboard hook only posts, never draws). The UI thread builds the
// words from the settings in use (each hotkey as configured, the language) and draws one layered, click-through,
// top-most tool window: never activated, on the monitor of the window in front, above Windows' own touchpad and volume
// flyouts. It shows in screenshots and recordings like any window: a user's picture of a confusing moment should show
// what the card said. A new notice replaces the one showing at once: only the newest
// state is true. It shows at full strength on its first frame (Kim 2026-12-08: "vim user feedback is too slow"; a
// 110 ms fade-in with a rise took 125-155 ms to be fully there), holds, and fades out. The fonts are loaded once soon
// after start (notice_warm), so the first card of a run is as quick as the rest, and the last cards drawn are kept
// (CARDS), so a card seen before is only shown, not drawn again. A key in a text is written [Alt+T] (the table's
// rows and the hotkey parts built here) and drawn as a key cap. The switch at the card's left says on or off; a
// warning has an amber dot instead.
//
// The keyboard lock is the one state with a standing card (Kim: "when keyboard is locked ... always show feedback"):
// lock_card_sync keeps one at the top of every monitor from the lock to the unlock, whatever `notices` says, and tells
// input.c whether it is up (input_lock_shown); input.c unlocks a keyboard it gets no card for. It is the lock's only
// card (Kim 2026-12-29: "duplicate notification on top and bottom"): one line (padlock, title, the unlock keycap), a key
// pressed while locked pulses it (NOTICE_LOCKED_KEY draws no card of its own), and the unlock is said where it stood.
//
// Pause, the keyboard lock and the Vim module are noticed here from WM_APP_STATE_CHANGED (notice_state_changed), so
// the hotkeys, the tray, the PC menu and the web page all say the same; the input thread posts the mouse-mode, drag
// and reminder notices, touchpad.c the touchpad's. UI thread only, except notice_post.
#include "common.h"
#include "aimon_theme.h"
#include "aimon_text.h"
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define NOTICE_CLASS L"AimonNotice"
#define ANIM_TIMER   1
#define HOLD_TIMER   2
#define ANIM_MS      AT_MS_NOTICE_FRAME
#define FADE_OUT_MS  AT_MS_NOTICE_FADE_OUT
#define WARM_MS      2000   // after start, when the fonts are loaded (off the start's own work)
#define LIFT         112    // the card's bottom above the work area's bottom: clear of Windows' own flyouts
#define PAD          AT_NOTICE_SHADOW_PAD     // room around the card for its shadow
#define MAX_RUNS     24
#define CARDS        8      // drawn cards kept (about 150 KB each at 100 %): CapsLock on, off, on again draws nothing
#define LOCK_CLASS   L"AimonLockCard"
#define LOCK_CARDS   16     // monitors
#define LOCK_SYNC_MS 500    // while locked: monitors, words and the z-order looked at again
#define LOCK_TOP     12     // the lock card's top below the work area's top
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif
#ifndef SPI_GETCLIENTAREAANIMATION
#define SPI_GETCLIENTAREAANIMATION 0x1042
#endif
#define GLYPH_LOCK   L"\xE72E"  // Segoe Fluent Icons / MDL2 Assets
#define GLYPH_UNLOCK L"\xE785"

// LOOK_LOCKED and LOOK_UNLOCKED: the one-line card with a padlock.
enum { LOOK_ON = 1, LOOK_OFF, LOOK_WARN, LOOK_LOCKED, LOOK_UNLOCKED };
enum { LA_NONE = 0, LA_ENTER, LA_PULSE };   // the standing card's short motion
enum { PH_HIDDEN = 0, PH_HOLD, PH_OUT };

typedef struct {
    HDC dc;
    HBITMAP dib;
    HGDIOBJ old;
    DWORD *pixels;
    GpBitmap *bitmap;
    GpGraphics *graphics;
    SIZE size;
} NCanvas;

typedef struct {
    const WCHAR *s;   // into the hint text
    int n;
    BOOL cap;         // a key cap ([...] in the text, brackets left out)
    double w;         // measured, device px
} Run;

static HWND g_wnd;
static NCanvas g_canvas;           // draw_card draws here; render then moves it into g_cards
static ULONG_PTR g_gdiplus;
static BOOL g_gdiplus_ok, g_gdiplus_tried;
static int g_phase = PH_HIDDEN;
static DWORD g_phase_at;
static POINT g_at;                 // the window's top-left at rest
static SIZE g_size;
static DWORD g_hold_ms;
static int g_mouse_on_count;       // mouse mode notices this run: the first ones name the keys
static BOOL g_base_set;            // notice_state_changed's last states
static BOOL g_was_paused, g_was_locked, g_was_vim, g_was_slide, g_was_mic;
static BOOL g_clipped;               // the last card cut its words short (tools/notice_preview checks)
static UINT_PTR g_warm_timer;

// A drawn card and what it was drawn for: the same words, look, dpi and room on the monitor show it as it is.
typedef struct {
    NCanvas c;                     // c.dc NULL: an empty slot
    int look;
    UINT dpi;
    int maxw;
    BOOL clipped;
    DWORD used;                    // g_card_clock at its last show: the oldest goes first
    WCHAR title[128], hint[320];
} Card;
static Card g_cards[CARDS];
static Card *g_card;               // the card drawn or shown last (tools/notice_preview saves it)
static DWORD g_card_clock;

// The keyboard lock's standing card on one monitor, and what it shows.
typedef struct {
    HMONITOR mon;
    HWND wnd;
    BOOL drawn;                    // wnd holds the words below, for this dpi and work area
    UINT dpi;
    int look;
    POINT at;                      // the window's top-left at rest
    RECT work, face;               // the monitor's work area; the card itself on the screen, without its shadow
    WCHAR title[128], hint[320];
} LockCard;
static LockCard g_lock[LOCK_CARDS];
static int g_lock_n;
static UINT_PTR g_lock_timer;
static int g_anim;                 // LA_*, while g_anim_timer runs
static DWORD g_anim_at;
static UINT_PTR g_anim_timer;
static LONG g_anim_gen;            // the lock whose card has slid in: a redraw of it moves nothing

// ---------------------------------------------------------------------------
// Any thread

void notice_post(int id)
{
    HWND wnd = g_main_wnd;
    // A key while locked pulses the standing card, which `notices` does not turn off.
    if (id <= NOTICE_NONE || id >= NOTICE__COUNT || (!g_cfg.notices && id != NOTICE_LOCKED_KEY) || !wnd)
        return;
    PostMessageW(wnd, WM_APP_NOTICE, (WPARAM)id, 0);
}

// ---------------------------------------------------------------------------
// The words

static void cap_append(WCHAR *out, int cch, const WCHAR *key)
{
    size_t len = wcslen(out);
    if (len && len + 1 < (size_t)cch)
        out[len++] = L' ', out[len] = 0;
    _snwprintf(out + len, (size_t)cch - len, L"[%ls]", key);
    out[cch - 1] = 0;
}

static void hotkey_caps(const Hotkey *hk, WCHAR *out, int cch)
{
    WCHAR key[64];
    out[0] = 0;
    format_hotkey(hk, key, 64);
    cap_append(out, cch, key);
}

static void key_caps(UINT vk, WCHAR *out, int cch)
{
    WCHAR key[64];
    out[0] = 0;
    format_key(vk, key, 64);
    cap_append(out, cch, key);
}

// Alt+P P: the hotkey and then its key alone, as pressed.
static void pause_caps(WCHAR *out, int cch)
{
    hotkey_caps(&g_cfg.pause_hotkey, out, cch);
    if (g_cfg.pause_tap_ms > 0 && g_cfg.pause_hotkey.vk) {
        WCHAR key[64];
        format_key(g_cfg.pause_hotkey.vk, key, 64);
        if (key[0] >= L'a' && key[0] <= L'z' && key[1] == 0)
            key[0] = (WCHAR)(key[0] - 32);
        cap_append(out, cch, key);
    }
}

// The card's look, title and hint for a notice; FALSE when it has nothing to say (a hotkey set to none).
static BOOL notice_words(int id, int *look, WCHAR *title, int tcch, WCHAR *hint, int hcch)
{
    WCHAR a[96], b[96], c[96];
    TextId t = T__COUNT;

    hint[0] = 0;
    a[0] = b[0] = c[0] = 0;
    switch (id) {
    case NOTICE_MOUSE_ON:
        *look = LOOK_ON;
        t = T_NC_MOUSE_ON;
        key_caps(g_cfg.mouse_mode_key, c, 96);
        if (g_mouse_on_count++ < 3) {   // the first ones a run name the keys; later the way out is enough
            {
                WCHAR k[16];
                UINT vks[4];
                int i;
                vks[0] = g_cfg.key_left; vks[1] = g_cfg.key_down; vks[2] = g_cfg.key_up; vks[3] = g_cfg.key_right;
                for (i = 0; i < 4; i++) {
                    format_key(vks[i], k, 16);
                    cap_append(a, 96, k);
                }
            }
            key_caps(g_cfg.key_left_button, b, 96);
            _snwprintf(hint, (size_t)hcch, TX(T_NC_MOUSE_ON_H), a, b, c);
        } else {
            _snwprintf(hint, (size_t)hcch, TX(T_NC_AGAIN_OFF), c);
        }
        break;
    case NOTICE_MOUSE_OFF:
    case NOTICE_MOUSE_TYPED:
    case NOTICE_MOUSE_MENU:
    case NOTICE_MOUSE_ADMIN:
        *look = LOOK_OFF;
        t = T_NC_MOUSE_OFF;
        key_caps(g_cfg.mouse_mode_key, a, 96);
        _snwprintf(hint, (size_t)hcch,
                   TX(id == NOTICE_MOUSE_TYPED ? T_NC_MOUSE_TYPED_H : id == NOTICE_MOUSE_MENU ? T_NC_MOUSE_MENU_H :
                      id == NOTICE_MOUSE_ADMIN ? T_NC_MOUSE_ADMIN_H : T_NC_AGAIN_ON), a);
        break;
    case NOTICE_DRAG_ON:
        *look = LOOK_ON;
        t = T_NC_DRAG_ON;
        key_caps(g_cfg.key_drag_toggle, a, 96);
        key_caps(g_cfg.key_left_button, b, 96);
        _snwprintf(hint, (size_t)hcch, TX(T_NC_DRAG_ON_H), a, b);
        break;
    case NOTICE_DRAG_OFF:
        *look = LOOK_OFF;
        t = T_NC_DRAG_OFF;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_DRAG_OFF_H));
        break;
    case NOTICE_PAUSED:
    case NOTICE_PAUSED_KEY:
        if (!g_cfg.pause_hotkey.vk)
            return FALSE;
        *look = LOOK_OFF;
        t = id == NOTICE_PAUSED ? T_NC_PAUSED : T_NC_PAUSED_KEY;
        pause_caps(a, 96);
        _snwprintf(hint, (size_t)hcch, TX(id == NOTICE_PAUSED ? T_NC_PAUSED_H : T_NC_PAUSED_KEY_H), a);
        break;
    case NOTICE_RESUMED:
        *look = LOOK_ON;
        t = T_NC_RESUMED;
        if (g_cfg.pause_hotkey.vk) {
            pause_caps(a, 96);
            _snwprintf(hint, (size_t)hcch, TX(T_NC_RESUMED_H), a);
        }
        break;
    case NOTICE_LOCKED:
    case NOTICE_LOCKED_KEY:
        *look = LOOK_LOCKED;
        t = T_LOCKED_TITLE;
        if (g_cfg.lock_hotkey.vk) {
            hotkey_caps(&g_cfg.lock_hotkey, a, 96);
            _snwprintf(hint, (size_t)hcch, TX(T_NC_LOCKED_H), a);
        } else {
            _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_LOCKED_MENU_H));
        }
        break;
    case NOTICE_UNLOCKED:
        *look = LOOK_UNLOCKED;
        t = T_UNLOCKED_TITLE;
        break;
    case NOTICE_TOUCHPAD_ON:
    case NOTICE_TOUCHPAD_OFF:
        *look = id == NOTICE_TOUCHPAD_ON ? LOOK_ON : LOOK_OFF;
        t = id == NOTICE_TOUCHPAD_ON ? T_NC_TP_ON : T_NC_TP_OFF;
        if (g_cfg.touchpad_hotkey.vk) {
            hotkey_caps(&g_cfg.touchpad_hotkey, a, 96);
            _snwprintf(hint, (size_t)hcch, TX(id == NOTICE_TOUCHPAD_ON ? T_NC_AGAIN_OFF : T_NC_AGAIN_ON), a);
        }
        break;
    case NOTICE_TOUCHPAD_NONE:
        *look = LOOK_WARN;
        t = T_NC_TP_NONE;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_TP_NONE_H));
        break;
    case NOTICE_TOUCHPAD_FAIL:
        *look = LOOK_WARN;
        t = T_NC_TP_FAIL;
        hotkey_caps(&g_cfg.touchpad_hotkey, a, 96);
        _snwprintf(hint, (size_t)hcch, TX(T_NC_TP_FAIL_H), a);
        break;
    case NOTICE_TOUCHPAD_TOUCHED:
        if (!g_cfg.touchpad_hotkey.vk)
            return FALSE;
        *look = LOOK_OFF;
        t = T_NC_TP_TOUCHED;
        hotkey_caps(&g_cfg.touchpad_hotkey, a, 96);
        _snwprintf(hint, (size_t)hcch, TX(T_NC_TP_TOUCHED_H), a);
        break;
    case NOTICE_CAPS_SHIFT:
        *look = LOOK_OFF;
        t = T_NC_CAPS;
        if (g_cfg.mouse_mode_key == VK_CAPITAL) {
            key_caps(VK_CAPITAL, a, 96);
            _snwprintf(hint, (size_t)hcch, TX(T_NC_CAPS_MODE_H), a);
        } else {
            _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_CAPS_H));
        }
        break;
    case NOTICE_VIM_ON:
        *look = LOOK_ON;
        t = T_NC_VIM_ON;
        key_caps(g_cfg.mouse_mode_key, a, 96);
        hotkey_caps(&g_cfg.hint_hotkey, b, 96);
        _snwprintf(hint, (size_t)hcch, TX(T_NC_VIM_ON_H), a, b);
        break;
    case NOTICE_VIM_OFF:
        *look = LOOK_OFF;
        t = T_NC_VIM_OFF;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_VIM_OFF_H));
        break;
    case NOTICE_SLIDE_ON:
        *look = LOOK_ON;
        t = T_NC_SLIDE_ON;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_SLIDE_ON_H));
        break;
    case NOTICE_SLIDE_OFF:
        *look = LOOK_OFF;
        t = T_NC_SLIDE_OFF;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_SLIDE_OFF_H));
        break;
    case NOTICE_MIC_ON:
        *look = LOOK_ON;
        t = T_NC_MIC_ON;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_MIC_ON_H));
        break;
    case NOTICE_MIC_OFF:
        *look = LOOK_OFF;
        t = T_NC_MIC_OFF;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_MIC_OFF_H));
        break;
    case NOTICE_VOICE_NONE:
        *look = LOOK_OFF;
        t = T_NC_VOICE_NONE;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_VOICE_NONE_H));
        break;
    case NOTICE_STARTUP_ON:
        *look = LOOK_ON;
        t = T_NC_STARTUP_ON;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_STARTUP_ON_H));
        break;
    case NOTICE_STARTUP_OFF:
        *look = LOOK_OFF;
        t = T_NC_STARTUP_OFF;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_STARTUP_OFF_H));
        break;
    case NOTICE_STARTUP_RUN:
        *look = LOOK_ON;
        t = T_NC_STARTUP_RUN;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_STARTUP_RUN_H));
        break;
    case NOTICE_STARTUP_FAIL:
        *look = LOOK_OFF;
        t = T_NC_STARTUP_FAIL;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_STARTUP_FAIL_H));
        break;
    case NOTICE_DISMISSED:
        *look = LOOK_OFF;
        t = T_NC_DISMISSED;
        _snwprintf(hint, (size_t)hcch, L"%ls", TX(T_NC_DISMISSED_H));
        break;
    case NOTICE_BARE_UNKNOWN: {
        Hotkey alt;

        alt.vk = input_bare_note_key() ? input_bare_note_key() : g_cfg.key_down;   // none yet: the preview
        alt.mods = KMOD_ALT;
        if (!alt.vk)
            return FALSE;
        *look = LOOK_WARN;
        t = T_NC_BARE_UNKNOWN;
        key_caps(alt.vk, a, 96);
        hotkey_caps(&alt, b, 96);
        _snwprintf(hint, (size_t)hcch, TX(T_NC_BARE_UNKNOWN_H), a, b);
        break;
    }
    default:
        return FALSE;
    }
    hint[hcch - 1] = 0;
    _snwprintf(title, (size_t)tcch, L"%ls", TX(t));
    title[tcch - 1] = 0;
    return TRUE;
}

// ---------------------------------------------------------------------------
// Drawing

static void canvas_free(NCanvas *c)
{
    if (c->graphics) GdipDeleteGraphics(c->graphics);
    if (c->bitmap) GdipDisposeImage((GpImage *)c->bitmap);
    if (c->old) SelectObject(c->dc, c->old);
    if (c->dib) DeleteObject(c->dib);
    if (c->dc) DeleteDC(c->dc);
    ZeroMemory(c, sizeof(*c));
}

static BOOL canvas_make(NCanvas *c, int width, int height)
{
    BITMAPINFO info;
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
    ZeroMemory(c->pixels, (size_t)width * (size_t)height * 4);
    if (GdipCreateBitmapFromScan0(width, height, width * 4, PixelFormat32bppPARGB, (BYTE *)c->pixels, &c->bitmap) != Ok ||
        GdipGetImageGraphicsContext((GpImage *)c->bitmap, &c->graphics) != Ok)
        goto fail;
    c->size.cx = width;
    c->size.cy = height;
    GdipSetSmoothingMode(c->graphics, SmoothingModeAntiAlias);
    GdipSetPixelOffsetMode(c->graphics, PixelOffsetModeHighQuality);
    GdipSetTextRenderingHint(c->graphics, TextRenderingHintAntiAliasGridFit);
    return TRUE;
fail:
    canvas_free(c);
    return FALSE;
}

static void round_path(GpPath *path, REAL l, REAL t, REAL r, REAL b, REAL radius)
{
    REAL d = radius * 2;
    if (d > r - l) d = r - l;
    if (d > b - t) d = b - t;
    GdipAddPathArc(path, l, t, d, d, 180, 90);
    GdipAddPathArc(path, r - d, t, d, d, 270, 90);
    GdipAddPathArc(path, r - d, b - d, d, d, 0, 90);
    GdipAddPathArc(path, l, b - d, d, d, 90, 90);
    GdipClosePathFigure(path);
}

static void fill_round(GpGraphics *g, REAL l, REAL t, REAL r, REAL b, REAL radius, ARGB colour)
{
    GpPath *path;
    GpSolidFill *brush;
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    round_path(path, l, t, r, b, radius);
    if (GdipCreateSolidFill(colour, &brush) == Ok) {
        GdipFillPath(g, (GpBrush *)brush, path);
        GdipDeleteBrush((GpBrush *)brush);
    }
    GdipDeletePath(path);
}

static void stroke_round(GpGraphics *g, REAL l, REAL t, REAL r, REAL b, REAL radius, REAL width, ARGB colour)
{
    GpPath *path;
    GpPen *pen;
    REAL h = width / 2;
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    round_path(path, l + h, t + h, r - h, b - h, radius - h);
    if (GdipCreatePen1(colour, width, UnitPixel, &pen) == Ok) {
        GdipDrawPath(g, pen, path);
        GdipDeletePen(pen);
    }
    GdipDeletePath(path);
}

static GpFontFamily *ui_family(void)
{
    static const WCHAR *ko[] = {L"Malgun Gothic", L"Segoe UI", NULL};
    static const WCHAR *ja[] = {L"Yu Gothic UI", L"Meiryo UI", L"Malgun Gothic", L"Segoe UI", NULL};
    static const WCHAR *en[] = {L"Segoe UI", L"Malgun Gothic", NULL};
    int lang = text_lang();
    const WCHAR **names = lang == 3 ? ja : lang == 2 ? en : ko;
    GpFontFamily *family = NULL;
    for (; *names; names++)
        if (GdipCreateFontFamilyFromName(*names, NULL, &family) == Ok)
            return family;
    return NULL;
}

static double measure(GpGraphics *g, GpFont *font, GpStringFormat *fmt, const WCHAR *s, int n)
{
    RectF layout = {0, 0, 8000, 400}, box = {0, 0, 0, 0};
    if (n <= 0) return 0;
    GdipMeasureString(g, s, n, font, &layout, fmt, &box, NULL, NULL);
    return box.Width;
}

static int split_runs(const WCHAR *hint, Run *runs)
{
    int n = 0;
    const WCHAR *p = hint;
    while (*p && n < MAX_RUNS) {
        if (*p == L'[') {
            const WCHAR *e = wcschr(p + 1, L']');
            if (e && e > p + 1) {
                runs[n].s = p + 1;
                runs[n].n = (int)(e - p - 1);
                runs[n].cap = TRUE;
                n++;
                p = e + 1;
                continue;
            }
        }
        {
            const WCHAR *e = p + 1;
            while (*e && *e != L'[') e++;
            runs[n].s = p;
            runs[n].n = (int)(e - p);
            runs[n].cap = FALSE;
            n++;
            p = e;
        }
    }
    return n;
}

static UINT monitor_dpi(HMONITOR mon)
{
    UINT dpi = dpi_for_monitor(mon);
    return dpi ? dpi : 96;
}

// The monitor the user looks at: the window in front's, else the pointer's.
static HMONITOR target_monitor(void)
{
    HWND fg = GetForegroundWindow();
    POINT pt;
    if (fg && IsWindowVisible(fg) && !IsIconic(fg))
        return MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    GetCursorPos(&pt);
    return MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
}

static void apply_frame(double alpha, int rise)
{
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    POINT at;
    if (!g_wnd) return;
    if (alpha < 0) alpha = 0;
    if (alpha > 1) alpha = 1;
    blend.SourceConstantAlpha = (BYTE)(alpha * 255 + 0.5);
    at.x = g_at.x;
    at.y = g_at.y + rise;
    UpdateLayeredWindow(g_wnd, NULL, &at, NULL, NULL, NULL, 0, &blend, ULW_ALPHA);
}

// The system's icon font (Windows 11's, else Windows 10's); NULL where neither is.
static GpFontFamily *icon_family(void)
{
    GpFontFamily *family = NULL;
    if (GdipCreateFontFamilyFromName(L"Segoe Fluent Icons", NULL, &family) != Ok &&
        GdipCreateFontFamilyFromName(L"Segoe MDL2 Assets", NULL, &family) != Ok)
        return NULL;
    return family;
}

// Draws the card for one notice into g_canvas for a monitor's dpi and room; FALSE when it could not. The lock's two
// looks are one line (padlock, title, the hint beside it), the others a title over a hint. lit: the pulse's ring.
static BOOL draw_card(int look, const WCHAR *title, const WCHAR *hint, UINT dpi, double maxw, BOOL lit)
{
    double k = dpi / 96.0, scale = 1.0;
    GpFontFamily *family = ui_family();
    GpFontFamily *icons = look == LOOK_LOCKED || look == LOOK_UNLOCKED ? icon_family() : NULL;
    BOOL line = icons != NULL;
    double mid = 0;
    GpFont *f_title = NULL, *f_hint = NULL, *f_cap = NULL, *f_icon = NULL;
    GpStringFormat *fmt = NULL, *fmt_c = NULL, *generic = NULL;
    GpSolidFill *ink = NULL;
    Run runs[MAX_RUNS];
    int nruns = split_runs(hint, runs), i, attempt;
    double title_w = 0, hint_w = 0, title_h, hint_h, cap_pad, cap_gap, sw_w, sw_h, pad_x, pad_y, gap, card_w = 0, card_h = 0;
    int win_w, win_h;
    BOOL ok = FALSE;

    if (!family) goto done;
    // Typographic: no padding around each run, so the words and key caps sit where they are measured.
    if (GdipStringFormatGetGenericTypographic(&generic) != Ok || GdipCloneStringFormat(generic, &fmt) != Ok ||
        GdipCloneStringFormat(generic, &fmt_c) != Ok)
        goto done;
    {
        INT flags = 0;
        GdipGetStringFormatFlags(fmt, &flags);
        flags |= StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces;
        flags &= ~StringFormatFlagsNoClip;
        GdipSetStringFormatFlags(fmt, flags);
        GdipSetStringFormatFlags(fmt_c, flags);
        GdipSetStringFormatAlign(fmt_c, StringAlignmentCenter);
        GdipSetStringFormatLineAlign(fmt_c, StringAlignmentCenter);
    }
    // A small canvas to measure with; then the card's size, smaller fonts when it would not fit the screen.
    if (!canvas_make(&g_canvas, 8, 8)) goto done;
    for (attempt = 0; attempt < 2; attempt++) {
        double s = k * scale;
        if (f_title) GdipDeleteFont(f_title);
        if (f_hint) GdipDeleteFont(f_hint);
        if (f_cap) GdipDeleteFont(f_cap);
        if (f_icon) GdipDeleteFont(f_icon);
        f_title = f_hint = f_cap = f_icon = NULL;
        if (line && GdipCreateFont(icons, (REAL)(16 * s), FontStyleRegular, UnitPixel, &f_icon) != Ok)
            goto done;
        if (GdipCreateFont(family, (REAL)(AT_FS_BODY * s), FontStyleBold, UnitPixel, &f_title) != Ok ||
            GdipCreateFont(family, (REAL)(AT_FS_SM * s), FontStyleRegular, UnitPixel, &f_hint) != Ok ||
            GdipCreateFont(family, (REAL)(AT_FS_CAP * s), FontStyleBold, UnitPixel, &f_cap) != Ok)
            goto done;
        cap_pad = 5.5 * s;
        cap_gap = 2 * s;
        sw_w = AT_SWITCH_W * s;
        sw_h = AT_SWITCH_H * s;
        pad_x = 16 * s;
        pad_y = 11 * s;
        gap = 12 * s;
        title_h = 21 * s;
        hint_h = hint[0] ? 22 * s : 0;
        title_w = measure(g_canvas.graphics, f_title, fmt, title, (int)wcslen(title));
        hint_w = 0;
        for (i = 0; i < nruns; i++) {
            runs[i].w = measure(g_canvas.graphics, runs[i].cap ? f_cap : f_hint, fmt, runs[i].s, runs[i].n);
            if (runs[i].cap) runs[i].w += 2 * cap_pad + 2 * cap_gap;
            hint_w += runs[i].w;
        }
        if (line) {
            sw_w = 18 * s;               // the padlock's box
            gap = 10 * s;
            pad_x = 14 * s;
            pad_y = 10 * s;
            title_h = hint_h = 22 * s;
            mid = hint[0] ? 12 * s : 0;
            card_w = pad_x + sw_w + gap + title_w + mid + hint_w + pad_x + 2 * s;
            card_h = pad_y + title_h + pad_y;
        } else {
            card_w = pad_x + sw_w + gap + (title_w > hint_w ? title_w : hint_w) + pad_x;
            card_h = pad_y + title_h + hint_h + pad_y;
        }
        if (card_w <= maxw || attempt == 1) break;
        scale = maxw / card_w;
        if (scale < 0.7) scale = 0.7;
    }
    g_clipped = card_w > maxw + 0.5;
    if (card_w > maxw) card_w = maxw;

    win_w = (int)(card_w + 2 * PAD * k + 0.5);
    win_h = (int)(card_h + 2 * PAD * k + 0.5);
    if (!canvas_make(&g_canvas, win_w, win_h)) goto done;
    {
        GpGraphics *g = g_canvas.graphics;
        REAL l = (REAL)(PAD * k), t = (REAL)(PAD * k), r = (REAL)(l + card_w), b = (REAL)(t + card_h);
        REAL radius = (REAL)(AT_R_NOTICE * k * scale);
        double s = k * scale, x, y, cy;
        ARGB accent = look == LOOK_ON || look == LOOK_LOCKED ? AT_NOTICE_ON : look == LOOK_WARN ? AT_NOTICE_WARN : AT_NOTICE_OFF;
        RectF box;

        // A soft shadow, then the card: dark glass with a faint rim, readable over any page.
        for (i = 4; i >= 1; i--) {
            REAL d = (REAL)(i * 2.4 * k);
            fill_round(g, l - d, t - d + (REAL)(3 * k), r + d, b + d + (REAL)(3 * k), radius + d,
                       (ARGB)((5 + (4 - i) * 4) << 24));
        }
        fill_round(g, l, t, r, b, radius, AT_NOTICE_CARD);
        stroke_round(g, l, t, r, b, radius, (REAL)((lit ? 2 : 1) * k), lit ? AT_NOTICE_ON : AT_NOTICE_RIM);

        // The state: a padlock for the lock, a switch on or off, or an amber dot for a warning.
        x = l + pad_x;
        cy = t + card_h / 2;
        if (line) {
            GpSolidFill *tint;
            if (GdipCreateSolidFill(look == LOOK_LOCKED ? AT_NOTICE_ON : AT_NOTICE_INK_SOFT, &tint) != Ok) goto done;
            box.X = (REAL)(x - 3 * s); box.Y = (REAL)(cy - 12 * s); box.Width = (REAL)(sw_w + 6 * s);
            box.Height = (REAL)(24 * s);
            GdipDrawString(g, look == LOOK_LOCKED ? GLYPH_LOCK : GLYPH_UNLOCK, 1, f_icon, &box, fmt_c,
                           (GpBrush *)tint);
            GdipDeleteBrush((GpBrush *)tint);
        } else if (look == LOOK_WARN) {
            double rr = 7 * s;
            fill_round(g, (REAL)(x + sw_w / 2 - rr), (REAL)(cy - rr), (REAL)(x + sw_w / 2 + rr), (REAL)(cy + rr),
                       (REAL)rr, accent);
        } else {
            double knob = AT_SWITCH_THUMB * s;
            REAL sl = (REAL)x, st = (REAL)(cy - sw_h / 2), sr = (REAL)(x + sw_w), sb = (REAL)(cy + sw_h / 2);
            if (look == LOOK_ON || look == LOOK_LOCKED) {
                fill_round(g, sl, st, sr, sb, (REAL)(sw_h / 2), accent);
                fill_round(g, (REAL)(sr - 2 * s - knob), (REAL)(cy - knob / 2), (REAL)(sr - 2 * s), (REAL)(cy + knob / 2),
                           (REAL)(knob / 2), AT_NOTICE_INK);
            } else {
                fill_round(g, sl, st, sr, sb, (REAL)(sw_h / 2), AT_NOTICE_OFF_LINE);   // off: a line-strong track, a white thumb (DESIGN.md)
                fill_round(g, (REAL)(sl + 2 * s), (REAL)(cy - knob / 2), (REAL)(sl + 2 * s + knob),
                           (REAL)(cy + knob / 2), (REAL)(knob / 2), AT_NOTICE_INK);
            }
        }

        x = l + pad_x + sw_w + gap;
        y = line ? cy - title_h / 2 : t + pad_y;
        if (GdipCreateSolidFill(AT_NOTICE_INK, &ink) != Ok) goto done;
        GdipSetStringFormatLineAlign(fmt, StringAlignmentCenter);
        GdipSetStringFormatTrimming(fmt, StringTrimmingEllipsisCharacter);
        box.X = (REAL)x; box.Y = (REAL)y; box.Width = (REAL)(r - x - pad_x / 2); box.Height = (REAL)title_h;
        GdipDrawString(g, title, -1, f_title, &box, fmt, (GpBrush *)ink);
        if (line)
            x += title_w + mid;
        else
            y += title_h;
        for (i = 0; i < nruns && hint[0]; i++) {
            double w = runs[i].w;
            if (x >= r - pad_x / 2) break;
            if (x + w > r - pad_x / 2) w = r - pad_x / 2 - x;
            if (runs[i].cap) {
                REAL cl = (REAL)(x + cap_gap), cr = (REAL)(x + runs[i].w - cap_gap);
                REAL ct = (REAL)(y + 2.5 * s), cb = (REAL)(y + hint_h - 2.5 * s);
                if (cr > r - pad_x / 2) cr = (REAL)(r - pad_x / 2);
                fill_round(g, cl, ct, cr, cb, (REAL)(AT_R_NOTICE_CAP * s), AT_NOTICE_CAP_FILL);
                stroke_round(g, cl, ct, cr, cb, (REAL)(AT_R_NOTICE_CAP * s), (REAL)(1 * k), AT_NOTICE_CAP_RIM);
                fill_round(g, cl + (REAL)k, cb - (REAL)(2 * k), cr - (REAL)k, cb - (REAL)k, (REAL)(1 * k), AT_NOTICE_CAP_FOOT);
                GdipSetSolidFillColor(ink, AT_NOTICE_INK);
                box.X = cl; box.Y = ct; box.Width = cr - cl; box.Height = cb - ct - (REAL)(1 * k);
                if (box.Width > 0) GdipDrawString(g, runs[i].s, runs[i].n, f_cap, &box, fmt_c, (GpBrush *)ink);
            } else {
                GdipSetSolidFillColor(ink, AT_NOTICE_INK_SOFT);
                box.X = (REAL)x; box.Y = (REAL)y; box.Width = (REAL)(w + 2 * s); box.Height = (REAL)hint_h;
                GdipDrawString(g, runs[i].s, runs[i].n, f_hint, &box, fmt, (GpBrush *)ink);
            }
            x += runs[i].w;
        }
    }

    ok = TRUE;
done:
    if (ink) GdipDeleteBrush((GpBrush *)ink);
    if (fmt) GdipDeleteStringFormat(fmt);
    if (fmt_c) GdipDeleteStringFormat(fmt_c);
    if (f_title) GdipDeleteFont(f_title);
    if (f_hint) GdipDeleteFont(f_hint);
    if (f_cap) GdipDeleteFont(f_cap);
    if (f_icon) GdipDeleteFont(f_icon);
    if (icons) GdipDeleteFontFamily(icons);
    if (family) GdipDeleteFontFamily(family);
    return ok;
}

// The card for one notice in the window, at full strength in its place: drawn, or one of g_cards as it is; then
// notice_show only has to show the window. FALSE when it could not.
static BOOL render(int look, const WCHAR *title, const WCHAR *hint)
{
    HMONITOR mon = target_monitor();
    MONITORINFO mi;
    UINT dpi = monitor_dpi(mon);
    double k = dpi / 96.0;
    int maxw, i;
    Card *card = NULL;
    POINT src = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    BOOL ok;

    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        SetRect(&mi.rcWork, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        mi.rcMonitor = mi.rcWork;
    }
    maxw = (int)((mi.rcWork.right - mi.rcWork.left) * 0.86 - 2 * PAD * k);
    for (i = 0; i < CARDS && !card; i++) {
        Card *c = &g_cards[i];
        if (c->c.dc && c->look == look && c->dpi == dpi && c->maxw == maxw && wcscmp(c->title, title) == 0 &&
            wcscmp(c->hint, hint) == 0)
            card = c;
    }
    if (!card) {
        if (!draw_card(look, title, hint, dpi, maxw, FALSE))
            return FALSE;
        // An empty slot, else the card shown longest ago. The window keeps its own copy of what it shows.
        for (i = 0; i < CARDS; i++) {
            if (!g_cards[i].c.dc) {
                card = &g_cards[i];
                break;
            }
            if (!card || g_cards[i].used < card->used)
                card = &g_cards[i];
        }
        canvas_free(&card->c);
        card->c = g_canvas;
        ZeroMemory(&g_canvas, sizeof(g_canvas));
        card->look = look;
        card->dpi = dpi;
        card->maxw = maxw;
        card->clipped = g_clipped;
        _snwprintf(card->title, 128, L"%ls", title);
        card->title[127] = 0;
        _snwprintf(card->hint, 320, L"%ls", hint);
        card->hint[319] = 0;
    }
    card->used = ++g_card_clock;
    g_card = card;
    g_clipped = card->clipped;
    g_size = card->c.size;
    {
        int cx = (mi.rcWork.left + mi.rcWork.right) / 2;
        g_at.x = cx - g_size.cx / 2;
        g_at.y = mi.rcWork.bottom - (int)(LIFT * k) - g_size.cy + (int)(PAD * k);
        if (g_at.x < mi.rcWork.left) g_at.x = mi.rcWork.left;
        if (g_at.y < mi.rcWork.top) g_at.y = mi.rcWork.top;
        if (look == LOOK_UNLOCKED)   // where the lock's standing card was
            g_at.y = mi.rcWork.top + (int)(LOCK_TOP * k) - (int)(PAD * k);
    }
    ok = UpdateLayeredWindow(g_wnd, NULL, &g_at, &g_size, card->c.dc, &src, 0, &blend, ULW_ALPHA);
    if (!ok) app_log(L"notice: UpdateLayeredWindow failed (%lu)", GetLastError());
    return ok;
}

// ---------------------------------------------------------------------------
// The window

// Windows' animation effects (Settings, Accessibility): off, nothing slides or fades.
static BOOL motion_on(void)
{
    BOOL on = TRUE;
    return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) || on;
}

static void hide_now(void)
{
    if (g_wnd) {
        KillTimer(g_wnd, ANIM_TIMER);
        KillTimer(g_wnd, HOLD_TIMER);
        ShowWindow(g_wnd, SW_HIDE);
    }
    g_phase = PH_HIDDEN;
}

static void anim_tick(void)
{
    DWORD now = GetTickCount(), age = now - g_phase_at;
    if (g_phase == PH_OUT) {
        double t = (double)age / FADE_OUT_MS;
        if (t >= 1) {
            hide_now();
            return;
        }
        apply_frame(1 - t, 0);
    } else {
        KillTimer(g_wnd, ANIM_TIMER);
    }
}

static LRESULT CALLBACK notice_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (wp == ANIM_TIMER) {
            anim_tick();
            return 0;
        }
        if (wp == HOLD_TIMER) {
            KillTimer(hwnd, HOLD_TIMER);
            if (g_phase == PH_HOLD && !motion_on()) {
                hide_now();
            } else if (g_phase == PH_HOLD) {
                g_phase = PH_OUT;
                g_phase_at = GetTickCount();
                SetTimer(hwnd, ANIM_TIMER, ANIM_MS, NULL);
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

static BOOL gdiplus_start(void)
{
    GdiplusStartupInput input = {1, NULL, FALSE, TRUE};
    if (g_gdiplus_ok) return TRUE;
    if (GdiplusStartup(&g_gdiplus, &input, NULL) != Ok) {
        app_log(L"notice: GDI+ did not start");
        return FALSE;
    }
    g_gdiplus_ok = TRUE;
    return TRUE;
}

// A card's window: layered, click-through, top-most, never activated, not in the taskbar or Alt+Tab.
static HWND card_window(const WCHAR *name)
{
    WNDCLASSW cls;
    HWND wnd;
    ZeroMemory(&cls, sizeof(cls));
    cls.lpfnWndProc = notice_proc;
    cls.hInstance = g_hinst;
    cls.lpszClassName = name;
    RegisterClassW(&cls);
    wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                          name, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, g_hinst, NULL);
    if (!wnd)
        app_log(L"notice: no window (%lu)", GetLastError());
    return wnd;
}

static BOOL ensure_window(void)
{
    if (g_wnd) return TRUE;
    if (!g_gdiplus_ok) {
        if (g_gdiplus_tried) return FALSE;
        g_gdiplus_tried = TRUE;
        if (!gdiplus_start()) return FALSE;
    }
    g_wnd = card_window(NOTICE_CLASS);
    return g_wnd != NULL;
}

// ---------------------------------------------------------------------------
// The keyboard lock's standing card

// Shown to Windows but not on the screen: on another virtual desktop, or held back by the shell.
static BOOL window_cloaked(HWND wnd)
{
    typedef HRESULT (WINAPI *GetAttrFn)(HWND, DWORD, PVOID, DWORD);
    static GetAttrFn get;
    static BOOL tried;
    DWORD cloaked = 0;

    if (!tried) {
        HMODULE dll = LoadLibraryW(L"dwmapi.dll");
        if (dll)
            get = (GetAttrFn)(void *)GetProcAddress(dll, "DwmGetWindowAttribute");
        tried = TRUE;
    }
    return get && get(wnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)) == S_OK && cloaked;
}

// Another program's top-most window lies over the card (in our own band: a higher one cannot be passed).
static BOOL card_covered(const LockCard *c)
{
    DWORD band = uia_window_band(c->wnd), own = GetCurrentProcessId();
    HWND w;
    int n = 0;

    for (w = GetWindow(c->wnd, GW_HWNDPREV); w && n < 4096; w = GetWindow(w, GW_HWNDPREV), ++n) {
        DWORD pid = 0;
        RECT rc, hit;
        if (!(GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) || !IsWindowVisible(w))
            continue;
        GetWindowThreadProcessId(w, &pid);
        if (pid == own || !GetWindowRect(w, &rc) || !IntersectRect(&hit, &rc, &c->face))
            continue;
        if ((band && uia_window_band(w) != band) || window_cloaked(w))
            continue;
        return TRUE;
    }
    return FALSE;
}

static DWORD anim_length(void)
{
    return g_anim == LA_PULSE ? AT_MS_LOCK_PULSE : AT_MS_LOCK_ENTER;
}

// Where the running motion has a card now: dy px from its rest, and its strength. Enter: down into place from above,
// from a third to full. Pulse: a dip and back.
static void anim_frame(UINT dpi, int *dy, BYTE *alpha)
{
    double k = dpi / 96.0, t, e;

    *dy = 0;
    *alpha = 255;
    if (g_anim == LA_NONE)
        return;
    t = (double)(GetTickCount() - g_anim_at) / anim_length();
    if (t >= 1)
        return;
    if (g_anim == LA_ENTER) {
        e = 1 - (1 - t) * (1 - t) * (1 - t);
        *dy = -(int)((1 - e) * AT_LOCK_SLIDE * k + 0.5);
        *alpha = (BYTE)(90 + 165 * e);
    } else if (motion_on()) {
        e = t < 0.5 ? t * 2 : (1 - t) * 2;   // out and back
        *dy = (int)(e * (2 - e) * AT_LOCK_DIP * k + 0.5);
    }
}

// Draws the card into its window at the top centre of the work area.
static BOOL lock_card_draw(LockCard *c, int look, const WCHAR *title, const WCHAR *hint, UINT dpi, const RECT *work)
{
    double k = dpi / 96.0;
    int pad = (int)(PAD * k);
    BOOL clipped = g_clipped, ok;
    POINT at, moved, src = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    int dy;
    BOOL lit = g_anim == LA_PULSE && GetTickCount() - g_anim_at < AT_MS_LOCK_PULSE;

    ok = draw_card(look, title, hint, dpi, (int)((work->right - work->left) * 0.86 - 2 * PAD * k), lit);
    g_clipped = clipped;
    if (ok) {
        at.x = (work->left + work->right) / 2 - g_canvas.size.cx / 2;
        if (at.x < work->left) at.x = work->left;
        at.y = work->top + (int)(LOCK_TOP * k) - pad;
        anim_frame(dpi, &dy, &blend.SourceConstantAlpha);
        moved = at;
        moved.y += dy;
        ok = UpdateLayeredWindow(c->wnd, NULL, &moved, &g_canvas.size, g_canvas.dc, &src, 0, &blend, ULW_ALPHA);
        if (ok) {
            c->at = at;
            SetRect(&c->face, at.x + pad, at.y + pad, at.x + g_canvas.size.cx - pad, at.y + g_canvas.size.cy - pad);
        } else {
            app_log(L"notice: lock card not drawn (%lu)", GetLastError());
        }
    }
    canvas_free(&g_canvas);   // the window keeps its own copy
    return ok;
}

// Brings one monitor's card up to date and says whether it is on the screen. Nothing changed: no window call.
static BOOL lock_card_show(LockCard *c, int look, const WCHAR *title, const WCHAR *hint)
{
    MONITORINFO mi;
    UINT dpi = monitor_dpi(c->mon);
    BOOL raise = FALSE;

    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(c->mon, &mi))
        return FALSE;
    if (c->wnd && (!IsWindow(c->wnd) || window_cloaked(c->wnd))) {
        if (IsWindow(c->wnd))
            DestroyWindow(c->wnd);   // a new one opens on the desktop in front
        c->wnd = NULL;
    }
    if (!c->wnd) {
        c->drawn = FALSE;
        c->wnd = card_window(LOCK_CLASS);
        if (!c->wnd)
            return FALSE;
        raise = TRUE;
    }
    if (!c->drawn || c->dpi != dpi || !EqualRect(&c->work, &mi.rcWork) || wcscmp(c->title, title) != 0 ||
        wcscmp(c->hint, hint) != 0) {
        c->drawn = FALSE;
        if (!lock_card_draw(c, look, title, hint, dpi, &mi.rcWork))
            return FALSE;
        c->drawn = TRUE;
        c->dpi = dpi;
        c->look = look;
        c->work = mi.rcWork;
        _snwprintf(c->title, 128, L"%ls", title);
        c->title[127] = 0;
        _snwprintf(c->hint, 320, L"%ls", hint);
        c->hint[319] = 0;
    }
    if (!raise)
        raise = !IsWindowVisible(c->wnd) || !(GetWindowLongW(c->wnd, GWL_EXSTYLE) & WS_EX_TOPMOST) ||
                uia_window_sunk(c->wnd) || card_covered(c);
    if (raise)
        SetWindowPos(c->wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return IsWindowVisible(c->wnd) && !window_cloaked(c->wnd);
}

static void lock_card_drop(int i)
{
    if (g_lock[i].wnd)
        DestroyWindow(g_lock[i].wnd);
    g_lock[i] = g_lock[--g_lock_n];
    ZeroMemory(&g_lock[g_lock_n], sizeof(g_lock[0]));
}

static void anim_stop(void)
{
    if (g_anim_timer) {
        KillTimer(NULL, g_anim_timer);
        g_anim_timer = 0;
    }
    g_anim = LA_NONE;
}

// One frame of the running motion: the pictures the windows hold are moved, not drawn again. At its end the timer goes,
// and a pulsed card is drawn once more without its ring.
static void CALLBACK anim_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD tick)
{
    int i, was = g_anim;
    BOOL done = GetTickCount() - g_anim_at >= anim_length();

    (void)hwnd; (void)msg; (void)id; (void)tick;
    if (done)
        anim_stop();
    for (i = 0; i < g_lock_n; i++) {
        LockCard *c = &g_lock[i];
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        POINT at = c->at;
        int dy;

        if (!c->wnd || !c->drawn)
            continue;
        if (done && was == LA_PULSE) {
            if (!lock_card_draw(c, c->look, c->title, c->hint, c->dpi, &c->work))
                c->drawn = FALSE;   // the next look draws it
            continue;
        }
        anim_frame(c->dpi, &dy, &blend.SourceConstantAlpha);
        at.y += dy;
        UpdateLayeredWindow(c->wnd, NULL, &at, NULL, NULL, NULL, 0, &blend, ULW_ALPHA);
    }
}

// A key was pressed while locked: the standing card answers (a lit ring, and a dip with animation effects on).
static void lock_card_pulse(void)
{
    int i;

    if (!g_lock_n || !input_lock_gen())
        return;
    g_anim = LA_PULSE;
    g_anim_at = GetTickCount();
    for (i = 0; i < g_lock_n; i++)
        if (g_lock[i].wnd && g_lock[i].drawn)
            lock_card_draw(&g_lock[i], g_lock[i].look, g_lock[i].title, g_lock[i].hint, g_lock[i].dpi, &g_lock[i].work);
    if (!g_anim_timer)
        g_anim_timer = SetTimer(NULL, 0, ANIM_MS, anim_proc);
}

static void lock_card_remove(void)
{
    anim_stop();
    g_anim_gen = 0;
    if (g_lock_timer) {
        KillTimer(NULL, g_lock_timer);
        g_lock_timer = 0;
    }
    while (g_lock_n)
        lock_card_drop(g_lock_n - 1);
}

typedef struct {
    HMONITOR mon[LOCK_CARDS];
    int n;
} Monitors;

static BOOL CALLBACK add_monitor(HMONITOR mon, HDC dc, LPRECT rc, LPARAM lp)
{
    Monitors *m = (Monitors *)lp;
    (void)dc; (void)rc;
    if (m->n < LOCK_CARDS)
        m->mon[m->n++] = mon;
    return TRUE;
}

static void lock_card_sync(void);

static void CALLBACK lock_timer_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD tick)
{
    (void)hwnd; (void)msg; (void)id; (void)tick;
    lock_card_sync();
}

// Locked: a card at the top of every monitor, and input.c told whether one is up. Not locked: none.
static void lock_card_sync(void)
{
    LONG gen = input_lock_gen();
    WCHAR title[128], hint[320];
    int look = LOOK_LOCKED, i, j;
    Monitors m;
    BOOL up = FALSE, entering = FALSE;

    if (!gen) {
        lock_card_remove();
        return;
    }
    if (!g_lock_timer)
        g_lock_timer = SetTimer(NULL, 0, LOCK_SYNC_MS, lock_timer_proc);
    if (gdiplus_start() && notice_words(NOTICE_LOCKED, &look, title, 128, hint, 320)) {
        if (gen != g_anim_gen && motion_on()) {   // a new lock: its card slides in, set before it is first shown
            g_anim = LA_ENTER;
            g_anim_at = GetTickCount();
            entering = TRUE;
        }
        m.n = 0;
        EnumDisplayMonitors(NULL, NULL, add_monitor, (LPARAM)&m);
        for (i = g_lock_n - 1; i >= 0; i--) {   // monitors gone
            for (j = 0; j < m.n && m.mon[j] != g_lock[i].mon; j++)
                ;
            if (j == m.n)
                lock_card_drop(i);
        }
        for (j = 0; j < m.n; j++) {
            for (i = 0; i < g_lock_n && g_lock[i].mon != m.mon[j]; i++)
                ;
            if (i == g_lock_n)
                g_lock[g_lock_n++].mon = m.mon[j];
            if (lock_card_show(&g_lock[i], look, title, hint))
                up = TRUE;
        }
    }
    if (up) {
        g_anim_gen = gen;
        if (entering && !g_anim_timer)
            g_anim_timer = SetTimer(NULL, 0, ANIM_MS, anim_proc);
    } else if (entering) {
        anim_stop();
    }
    input_lock_shown(gen, up);
}

void notice_show(int id)
{
    WCHAR title[128], hint[320];
    int look = LOOK_OFF;
    size_t len;

    if (id == NOTICE_LOCKED_KEY) {   // no second card: the standing one answers, `notices` off too
        lock_card_pulse();
        return;
    }
    if (!g_cfg.notices || !notice_words(id, &look, title, 128, hint, 320))
        return;
    if (!ensure_window())
        return;
    // Stop a fade-out first: a tick between the drawing and the show would dim the new card.
    KillTimer(g_wnd, ANIM_TIMER);
    if (!render(look, title, hint)) {
        hide_now();
        return;
    }
    if (g_cfg.log)
        app_log(L"notice: %ls | %ls", title, hint);
    // Long enough to read: more words stay longer, a warning longer still.
    len = wcslen(hint);
    g_hold_ms = 1500 + (len > 24 ? (DWORD)(len - 24) * 30 : 0) + (look == LOOK_WARN ? 1500 : 0);
    if (g_hold_ms > 4500) g_hold_ms = 4500;
    KillTimer(g_wnd, HOLD_TIMER);
    // The card is drawn at full strength in its place (render): showing the window is the whole of it, and a newer
    // state over the one showing replaces it the same way.
    SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g_phase = PH_HOLD;
    g_phase_at = GetTickCount();
    SetTimer(g_wnd, HOLD_TIMER, g_hold_ms, NULL);
}

// GDI+ and the fonts load on the first drawing (35-75 ms measured, against 3-5 ms for every later card): WARM_MS after
// start the cards a user meets first are drawn, never shown, so even the first of them only has to be shown.
static void CALLBACK warm_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD tick)
{
    static const int first[] = {NOTICE_MOUSE_ON, NOTICE_MOUSE_OFF, NOTICE_TOUCHPAD_OFF, NOTICE_TOUCHPAD_ON};
    int count = g_mouse_on_count;   // a drawing is not a notice: the first shown ones still name the keys
    size_t i;

    (void)hwnd; (void)msg; (void)tick;
    KillTimer(NULL, id);
    g_warm_timer = 0;
    if (!g_cfg.notices || g_phase != PH_HIDDEN || !ensure_window())
        return;
    for (i = 0; i < sizeof(first) / sizeof(first[0]); i++) {
        WCHAR title[128], hint[320];
        int look = LOOK_OFF;
        if (notice_words(first[i], &look, title, 128, hint, 320))
            render(look, title, hint);
    }
    g_mouse_on_count = count;
}

void notice_warm(void)
{
    if (!g_warm_timer && !g_wnd)
        g_warm_timer = SetTimer(NULL, 0, WARM_MS, warm_proc);
}

// The states a key, the tray, the PC menu or the web page can switch, compared with the last ones seen.
void notice_state_changed(void)
{
    BOOL vim = input_vim_on();
    BOOL paused = vim && input_is_paused();
    BOOL locked = input_is_locked();
    BOOL slide = g_cfg.module_alarm_slide != 0;
    BOOL mic = g_cfg.record_mic != 0;

    lock_card_sync();   // by the state, not by its change: also at start and at every retry
    if (!g_base_set) {
        g_base_set = TRUE;
        g_was_slide = slide;
        g_was_mic = mic;
        g_was_vim = vim;
        g_was_paused = paused;
        g_was_locked = locked;
        return;
    }
    if (locked != g_was_locked) {
        if (locked)
            hide_now();   // the standing card says it; an older card must not say otherwise
        else
            notice_show(NOTICE_UNLOCKED);
    } else if (vim != g_was_vim)
        notice_show(vim ? NOTICE_VIM_ON : NOTICE_VIM_OFF);
    else if (paused != g_was_paused)
        notice_show(paused ? NOTICE_PAUSED : NOTICE_RESUMED);
    else if (slide != g_was_slide && g_cfg.module_alarm)
        notice_show(slide ? NOTICE_SLIDE_ON : NOTICE_SLIDE_OFF);
    else if (mic != g_was_mic && g_cfg.module_record)
        notice_show(mic ? NOTICE_MIC_ON : NOTICE_MIC_OFF);
    g_was_slide = slide;
    g_was_mic = mic;
    g_was_vim = vim;
    g_was_paused = paused;
    g_was_locked = locked;
}

void notice_shutdown(void)
{
    if (g_warm_timer) {
        KillTimer(NULL, g_warm_timer);
        g_warm_timer = 0;
    }
    if (g_wnd) {
        KillTimer(g_wnd, ANIM_TIMER);
        KillTimer(g_wnd, HOLD_TIMER);
        DestroyWindow(g_wnd);
        g_wnd = NULL;
    }
    lock_card_remove();
    canvas_free(&g_canvas);
    {
        int i;
        for (i = 0; i < CARDS; i++)
            canvas_free(&g_cards[i].c);
        g_card = NULL;
    }
    g_phase = PH_HIDDEN;
    if (g_gdiplus_ok) {
        GdiplusShutdown(g_gdiplus);
        g_gdiplus_ok = FALSE;
    }
}
