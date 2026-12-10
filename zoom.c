// zoom.c - Alt + = / Alt + -: zoom in and out like two fingers spreading or
// pinching on a touchpad, around the pointer.
//
// Ctrl + = / Ctrl + - (and Ctrl + wheel) change a browser's page zoom: the
// page reflows, the zoom is kept per site, and it zooms around the top of
// the page. A two-finger pinch on a precision touchpad is something else:
// Chromium, Edge and Firefox magnify the page around the fingers without a
// reflow, and Photos, Maps and PDF viewers zoom around that point. Windows
// cannot inject touchpad contacts, but it injects touch-screen contacts
// (InjectTouchInput, Windows 8), and apps treat a two-finger touch pinch the
// same way. So a held key puts two fingers down either side of the pointer
// and moves them apart (in) or together (out) while it is held; at the far
// or near limit they lift and grip again, as a hand would.
//
// The pinch runs on a thread of its own. The hook only records the press and
// wakes it: zoom_press, zoom_release and zoom_cancel never wait.
#include "common.h"

#include <math.h>

#ifndef MOUSEEVENTF_VIRTUALDESK
#define MOUSEEVENTF_VIRTUALDESK 0x4000
#endif

UINT WINAPI timeBeginPeriod(UINT uPeriod);
UINT WINAPI timeEndPeriod(UINT uPeriod);

// Touch injection, declared here under names of our own: MinGW.org has none
// of it, and mingw-w64 declares it only for WINVER 0x0602 and up (common.h
// sets 0x0601). The layout is winuser.h's POINTER_INFO and
// POINTER_TOUCH_INFO, checked against mingw-w64 on 32 and 64 bit.
typedef struct {
    DWORD     pointerType;
    UINT      pointerId;
    UINT      frameId;
    UINT      pointerFlags;
    HANDLE    sourceDevice;
    HWND      hwndTarget;
    POINT     ptPixelLocation;
    POINT     ptHimetricLocation;
    POINT     ptPixelLocationRaw;
    POINT     ptHimetricLocationRaw;
    DWORD     dwTime;
    UINT      historyCount;
    INT       InputData;
    DWORD     dwKeyStates;
    ULONGLONG PerformanceCount;
    DWORD     ButtonChangeType;
} VmPointerInfo;

typedef struct {
    VmPointerInfo pointerInfo;
    UINT  touchFlags;
    UINT  touchMask;
    RECT  rcContact;
    RECT  rcContactRaw;
    UINT  orientation;
    UINT  pressure;
} VmTouchInfo;

// A wrong layout would inject garbage; stop the build instead.
typedef char vm_touch_info_size_check[
    sizeof(VmTouchInfo) == (sizeof(void *) == 8 ? 144 : 136) ? 1 : -1];

typedef BOOL (WINAPI *InitTouchFn)(UINT, DWORD);
typedef BOOL (WINAPI *InjectTouchFn)(UINT, const VmTouchInfo *);

#define VM_PT_TOUCH            2
#define VM_POINTER_FLAG_INRANGE   0x00000002
#define VM_POINTER_FLAG_INCONTACT 0x00000004
#define VM_POINTER_FLAG_DOWN      0x00010000
#define VM_POINTER_FLAG_UPDATE    0x00020000
#define VM_POINTER_FLAG_UP        0x00040000
#define VM_TOUCH_MASK_CONTACTAREA 0x00000001
#define VM_TOUCH_MASK_ORIENTATION 0x00000002
#define VM_TOUCH_MASK_PRESSURE    0x00000004
// No touch circles drawn under the fingers.
#define VM_TOUCH_FEEDBACK_NONE    0x3

// A touch screen reports about 120 times a second.
#define ZOOM_FRAME_MS   8
// The fingers' spread in pixels at 100% scaling (the monitor's DPI scales
// them). Chromium starts a pinch only between fingers at least 125 apart
// (min_scaling_span) and only once their spread has changed by 30
// (span_slop, twice its touch slop), so the near limit stays well above
// the first and the first frame moves the fingers past the second at once:
// what follows is the zoom itself, not slop eaten by the browser. Zoom in
// starts at the near limit: at 160 (its first value) it did nothing for
// the user while zoom out, starting at the far one, worked, so the near
// limit is 240, clear of where a browser may count the fingers' own size
// against the spread or a DPI read wrong shrinks it under 125.
#define ZOOM_NEAR_DIP   240.0
#define ZOOM_FAR_DIP    800.0
#define ZOOM_SLOP_DIP   32.0
// Kept clear of the monitor's edges.
#define ZOOM_MARGIN_DIP 8.0
// A tap still zooms one step: the fingers move on, after the slop, until
// their spread has grown (or shrunk) by this factor, then lift.
#define ZOOM_TAP_STEP   1.25
// Fingers lifted at a limit grip again this long after.
#define ZOOM_REGRIP_MS  40

static HANDLE s_zoom_thread = NULL;
static HANDLE s_zoom_event = NULL;
static volatile LONG s_zoom_exit = 0;
// The zoom key held now: 1 in, -1 out, 0 none. The last press wins.
static volatile LONG s_zoom_held = 0;
// Which way the last press went, and how many presses so far: a tap already
// released when the thread wakes still pinches one step.
static volatile LONG s_zoom_press_dir = 0;
static volatile LONG s_zoom_gen = 0;
// Bumped by zoom_cancel (pause, lock, sleep, quit): the fingers lift now.
static volatile LONG s_zoom_cancel = 0;

static InitTouchFn   s_init_touch = NULL;
static InjectTouchFn s_inject_touch = NULL;
static BOOL s_touch_ready = FALSE;
static BOOL s_touch_tried = FALSE;

static LONG read_long(volatile LONG *v)
{
    return InterlockedCompareExchange(v, 0, 0);
}

static DWORD now_ms(LARGE_INTEGER freq)
{
    LARGE_INTEGER c;

    QueryPerformanceCounter(&c);
    if (freq.QuadPart <= 0)
        return GetTickCount();
    return (DWORD)((c.QuadPart * 1000) / freq.QuadPart);
}

// Zoom thread, first pinch: Windows 8 and up have touch injection.
static BOOL touch_ready(void)
{
    HMODULE user32;

    if (s_touch_tried)
        return s_touch_ready;
    s_touch_tried = TRUE;
    user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        s_init_touch = (InitTouchFn)(void *)GetProcAddress(
            user32, "InitializeTouchInjection");
        s_inject_touch = (InjectTouchFn)(void *)GetProcAddress(
            user32, "InjectTouchInput");
    }
    if (!s_init_touch || !s_inject_touch) {
        app_log(L"zoom: this Windows has no touch injection (Windows 8 and "
                L"up); Alt + = / Alt + - do nothing");
        return FALSE;
    }
    if (!s_init_touch(2, VM_TOUCH_FEEDBACK_NONE)) {
        app_log(L"zoom: InitializeTouchInjection failed (%lu)",
                GetLastError());
        return FALSE;
    }
    s_touch_ready = TRUE;
    return TRUE;
}

// One grip: the middle between the fingers, along which axis they lie, and
// how far apart they may go.
typedef struct {
    double cx, cy;
    BOOL   vertical;
    double near_px, far_px, slop_px;
    double span;          // where the fingers are now
    BOOL   in_window;     // kept inside the window under the pointer
    HWND   win;           // that window (its top-level), NULL when none: uia_note_pinch's
} Grip;

// The fingers lie either side of the pointer, along whichever axis of `box`
// leaves them more room. Near an edge the far limit shrinks to fit; only in
// a corner too tight for any pinch does the middle move inward.
static BOOL grip_place_in(Grip *g, POINT at, const RECT *box, double scale)
{
    double margin, lo, hi, c, room, extent, need;

    margin = ZOOM_MARGIN_DIP * scale;
    g->near_px = ZOOM_NEAR_DIP * scale;
    g->far_px = ZOOM_FAR_DIP * scale;
    g->slop_px = ZOOM_SLOP_DIP * scale;
    g->cx = at.x;
    g->cy = at.y;
    // A pinch needs the far limit well past the near one and the slop.
    need = g->near_px * 1.5 + g->slop_px;
    {
        double roomX = 2.0 * fmin(at.x - (box->left + margin),
                                  (box->right - 1 - margin) - at.x);
        double roomY = 2.0 * fmin(at.y - (box->top + margin),
                                  (box->bottom - 1 - margin) - at.y);
        // Side by side unless that is too tight for a pinch: fingers above
        // and below the pointer can land on a title bar or a tab strip.
        g->vertical = roomX < need && roomY > roomX;
        room = g->vertical ? roomY : roomX;
    }
    if (g->vertical) {
        lo = box->top + margin;
        hi = box->bottom - 1 - margin;
        c = g->cy;
    } else {
        lo = box->left + margin;
        hi = box->right - 1 - margin;
        c = g->cx;
    }
    extent = hi - lo;
    if (extent < need)
        return FALSE;
    if (room < 0.0)
        room = 0.0;
    if (g->far_px > room)
        g->far_px = room;
    if (g->far_px < need) {
        g->far_px = need;
        if (c - need / 2.0 < lo)
            c = lo + need / 2.0;
        if (c + need / 2.0 > hi)
            c = hi - need / 2.0;
        if (g->vertical)
            g->cy = c;
        else
            g->cx = c;
    }
    return TRUE;
}

// A touch belongs to the window it lands on, and a pinch needs both fingers
// in one. Zoom out starts at the far limit (800 DIP between the fingers), so
// beside a window's edge, in a snapped half or in a small window one finger
// landed on a neighbour (or the desktop) and went on alone: the pointer
// jumped left and the pinch turned into a horizontal drag there. Zoom in
// starts near the pointer and never met it. So the fingers stay inside the
// window under the pointer; a window too small for a pinch, or no window,
// leaves the monitor as the only limit.
//
// The window is the first visible top-level window under the pointer that is
// not one of ours: the MOUSE pill, the pet and the hint overlay lie over the
// pointer in mouse mode, and a box the size of the pill would leave no room.
// Its box is what the user sees (DWM's extended frame bounds, without the
// invisible resize borders a finger would land on), and below the caption
// height, where a finger would drag the window or a browser tab.
#define ZOOM_CAPTION_DIP 40.0

typedef HRESULT (WINAPI *DwmGetAttrFn)(HWND, DWORD, PVOID, DWORD);
#define VM_DWMWA_EXTENDED_FRAME_BOUNDS 9
#define VM_DWMWA_CLOAKED 14

static BOOL zoom_own_window(HWND w)
{
    DWORD pid = 0;

    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

// Replaced by the test, which has only windows of its own.
static BOOL (*s_is_ours)(HWND) = zoom_own_window;

// What the user sees of w: the extended frame bounds, else its rectangle.
static BOOL visible_bounds(HWND w, RECT *r)
{
    static DwmGetAttrFn fn;
    static BOOL tried;

    if (!tried) {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");

        tried = TRUE;
        if (dwm)
            fn = (DwmGetAttrFn)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute");
    }
    if (fn && fn(w, VM_DWMWA_EXTENDED_FRAME_BOUNDS, r, sizeof(*r)) == S_OK &&
        r->right > r->left && r->bottom > r->top)
        return TRUE;
    return GetWindowRect(w, r);
}

static BOOL window_covers(HWND w, POINT at, RECT *r)
{
    static DwmGetAttrFn cloak_fn;
    DWORD cloaked = 0;
    LONG ex;

    if (!IsWindowVisible(w) || IsIconic(w))
        return FALSE;
    ex = GetWindowLongW(w, GWL_EXSTYLE);
    if (ex & WS_EX_TRANSPARENT)       // click-through: touches pass it
        return FALSE;
    if (!cloak_fn) {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");

        if (dwm)
            cloak_fn = (DwmGetAttrFn)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute");
    }
    if (cloak_fn && cloak_fn(w, VM_DWMWA_CLOAKED, &cloaked, sizeof(cloaked)) == S_OK &&
        cloaked)
        return FALSE;
    return visible_bounds(w, r) && PtInRect(r, at);
}

// The window the fingers must stay in, or FALSE; `which` (may be NULL) gets it.
static BOOL window_under(POINT at, RECT *out, HWND *which)
{
    HWND w = WindowFromPoint(at);

    if (!w)
        return FALSE;
    w = GetAncestor(w, GA_ROOT);
    // down the z-order from the hit window, past ours
    for (; w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (s_is_ours(w))
            continue;
        if (window_covers(w, at, out)) {
            if (which)
                *which = w;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL grip_place(Grip *g, POINT at)
{
    HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    RECT box, win;
    HWND under = NULL;
    double scale;

    g->win = NULL;
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi))
        return FALSE;
    scale = (double)dpi_for_monitor(mon) / 96.0;
    if (scale <= 0.0)
        scale = 1.0;
    if (window_under(at, &win, &under) && IntersectRect(&box, &win, &mi.rcMonitor)) {
        g->win = under;
        // not the caption or tab strip; a pointer already there keeps its row
        box.top = (LONG)fmin(box.top + ZOOM_CAPTION_DIP * scale, at.y);
        if (PtInRect(&box, at) && grip_place_in(g, at, &box, scale)) {
            g->in_window = TRUE;
            return TRUE;
        }
    }
    g->in_window = FALSE;
    return grip_place_in(g, at, &mi.rcMonitor, scale);
}

static BOOL touch_send(const Grip *g, UINT flags)
{
    VmTouchInfo t[2];
    int i;

    ZeroMemory(t, sizeof(t));
    for (i = 0; i < 2; i++) {
        double off = (i == 0 ? -0.5 : 0.5) * g->span;
        LONG x = (LONG)floor((g->vertical ? g->cx : g->cx + off) + 0.5);
        LONG y = (LONG)floor((g->vertical ? g->cy + off : g->cy) + 0.5);

        t[i].pointerInfo.pointerType = VM_PT_TOUCH;
        t[i].pointerInfo.pointerId = (UINT)i;
        t[i].pointerInfo.pointerFlags = flags;
        t[i].pointerInfo.ptPixelLocation.x = x;
        t[i].pointerInfo.ptPixelLocation.y = y;
        t[i].touchMask = VM_TOUCH_MASK_CONTACTAREA |
                         VM_TOUCH_MASK_ORIENTATION | VM_TOUCH_MASK_PRESSURE;
        t[i].rcContact.left = x - 2;
        t[i].rcContact.top = y - 2;
        t[i].rcContact.right = x + 2;
        t[i].rcContact.bottom = y + 2;
        t[i].orientation = 90;
        t[i].pressure = 32000;
    }
    return s_inject_touch(2, t);
}

// The pointer goes back where it was: touch moves it to the first finger.
// An injected move (not SetCursorPos) also brings back a pointer Windows
// hid for the touch; the mouse hook ignores injected moves.
static void pointer_back(POINT at)
{
    INPUT in;
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    if (vw <= 0)
        vw = 1;
    if (vh <= 0)
        vh = 1;
    ZeroMemory(&in, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)(((LONGLONG)(at.x - vx) * 65536 + vw - 1) / vw);
    in.mi.dy = (LONG)(((LONGLONG)(at.y - vy) * 65536 + vh - 1) / vh);
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE |
                    MOUSEEVENTF_VIRTUALDESK;
    SendInput(1, &in, sizeof(in));
}

// The spread after `ms` of this grip: the slop at once, then growing (in) or
// shrinking (out) by zoom_speed percent a second, the same rate at any
// spread, as a pinch magnifies by the ratio of the spreads.
static double grip_span(const Grip *g, int dir, DWORD ms)
{
    double rate = 1.0 + g_cfg.zoom_speed / 100.0;
    double f = pow(rate, ms / 1000.0);

    if (dir > 0)
        return (g->near_px + g->slop_px) * f;
    return (g->far_px - g->slop_px) / f;
}

// The fingers come up and the pointer goes back. log = 1 says how the grip
// went: a pinch that ran here but did not zoom is the app's, one that
// stopped on an error is Windows refusing the touch.
static void grip_end(const Grip *g, POINT at, int dir, const WCHAR *why,
                     DWORD ms, int frames)
{
    BOOL up = touch_send(g, VM_POINTER_FLAG_UP);
    DWORD err = up ? 0 : GetLastError();

    pointer_back(at);
    uia_note_pinch(g->win);   // the pinch is over: the page's rects are old until the scan nudges it
    if (g_cfg.log || !up)
        app_log(L"zoom: %ls lifted (%ls) after %lu ms, %d frames, spread "
                L"now %.0f px%ls", dir > 0 ? L"in" : L"out", why,
                (unsigned long)ms, frames, g->span,
                up ? L"" : L"; the lift failed");
    if (!up)
        app_log(L"zoom: InjectTouchInput (up) failed (%lu)", err);
}

// One press, held or tapped, from the first grip to the last lift. Returns
// when the fingers are up.
static void pinch(int dir, LONG *seen_gen, LONG seen_cancel,
                  LARGE_INTEGER freq)
{
    static DWORD fail_logged_gen;
    POINT at = { 0, 0 };
    Grip g;
    DWORD start, ms = 0;
    double tap_target, limit;
    BOOL held, lift, tapped;
    int frames;

    for (;;) {
        if (!GetCursorPos(&at) || !grip_place(&g, at)) {
            app_log(L"zoom: no room for two fingers at %ld,%ld",
                    at.x, at.y);
            return;
        }
        g.span = dir > 0 ? g.near_px : g.far_px;
        limit = dir > 0 ? g.far_px : g.near_px;
        tap_target = dir > 0 ? (g.near_px + g.slop_px) * ZOOM_TAP_STEP
                             : (g.far_px - g.slop_px) / ZOOM_TAP_STEP;
        if (!touch_send(&g, VM_POINTER_FLAG_DOWN | VM_POINTER_FLAG_INRANGE |
                                VM_POINTER_FLAG_INCONTACT)) {
            // Once per press: a window running as administrator refuses it
            // (ERROR_ACCESS_DENIED) unless vim mouse does too.
            if (fail_logged_gen != (DWORD)*seen_gen) {
                fail_logged_gen = (DWORD)*seen_gen;
                app_log(L"zoom: InjectTouchInput (down) failed (%lu)",
                        GetLastError());
            }
            pointer_back(at);
            return;
        }
        uia_note_pinch(g.win);   // a scan started mid-pinch must not use up the note: grip_end notes again
        if (g_cfg.log)
            app_log(L"zoom: %ls at %ld,%ld, fingers %ls, %.0f to %.0f px%ls",
                    dir > 0 ? L"in" : L"out", at.x, at.y,
                    g.vertical ? L"above and below" : L"left and right",
                    g.span, limit,
                    g.in_window ? L", inside the window" : L", window too small or unknown: monitor limits");
        start = now_ms(freq);
        tapped = FALSE;
        lift = FALSE;
        frames = 0;
        for (;;) {
            LONG gen;

            Sleep(ZOOM_FRAME_MS);
            if (read_long(&s_zoom_exit) ||
                read_long(&s_zoom_cancel) != seen_cancel) {
                grip_end(&g, at, dir, L"cancelled", ms, frames);
                return;
            }
            // A new press, either way: this grip ends and the press starts
            // its own.
            gen = read_long(&s_zoom_gen);
            if (gen != *seen_gen) {
                *seen_gen = gen;
                grip_end(&g, at, dir, L"a new press", ms, frames);
                dir = read_long(&s_zoom_press_dir);
                if (dir == 0)
                    return;
                Sleep(ZOOM_REGRIP_MS);
                break;
            }
            ms = now_ms(freq) - start;
            g.span = grip_span(&g, dir, ms);
            if (dir > 0 ? g.span >= tap_target : g.span <= tap_target)
                tapped = TRUE;
            if (dir > 0 ? g.span >= limit : g.span <= limit) {
                g.span = limit;
                lift = TRUE;
            }
            held = read_long(&s_zoom_held) == dir;
            if (!held && tapped)
                lift = TRUE;
            if (!touch_send(&g, VM_POINTER_FLAG_UPDATE |
                                    VM_POINTER_FLAG_INRANGE |
                                    VM_POINTER_FLAG_INCONTACT)) {
                app_log(L"zoom: InjectTouchInput (move, frame %d) failed "
                        L"(%lu)", frames + 1, GetLastError());
                grip_end(&g, at, dir, L"a failed move", ms, frames);
                return;
            }
            frames++;
            if (lift) {
                grip_end(&g, at, dir, held ? L"at the limit"
                                           : L"key released", ms, frames);
                // Still held at the limit: grip again, as a hand would.
                if (!held)
                    return;
                Sleep(ZOOM_REGRIP_MS);
                if (read_long(&s_zoom_held) != dir ||
                    read_long(&s_zoom_gen) != *seen_gen)
                    return;
                break;
            }
        }
    }
}

static DWORD WINAPI zoom_thread(LPVOID param)
{
    LARGE_INTEGER freq;
    LONG seen_gen = 0;

    (void)param;
    // Steady frames while other programs load the CPU, as for movement.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    QueryPerformanceFrequency(&freq);
    for (;;) {
        LONG gen, cancel;
        int dir;

        WaitForSingleObject(s_zoom_event, INFINITE);
        if (read_long(&s_zoom_exit))
            break;
        gen = read_long(&s_zoom_gen);
        if (gen == seen_gen)
            continue;
        seen_gen = gen;
        cancel = read_long(&s_zoom_cancel);
        dir = (int)read_long(&s_zoom_press_dir);
        if (dir == 0 || !touch_ready())
            continue;
        // Frames 8 ms apart need the 1 ms timer while a pinch runs.
        timeBeginPeriod(1);
        pinch(dir, &seen_gen, cancel, freq);
        timeEndPeriod(1);
    }
    return 0;
}

void zoom_start(void)
{
    if (s_zoom_thread)
        return;
    InterlockedExchange(&s_zoom_exit, 0);
    s_zoom_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!s_zoom_event)
        return;
    s_zoom_thread = CreateThread(NULL, 0, zoom_thread, NULL, 0, NULL);
    if (!s_zoom_thread) {
        CloseHandle(s_zoom_event);
        s_zoom_event = NULL;
    }
}

void zoom_stop(void)
{
    if (!s_zoom_thread)
        return;
    InterlockedExchange(&s_zoom_held, 0);
    InterlockedExchange(&s_zoom_exit, 1);
    SetEvent(s_zoom_event);
    // The thread lifts the fingers within a frame.
    WaitForSingleObject(s_zoom_thread, 2000);
    CloseHandle(s_zoom_thread);
    s_zoom_thread = NULL;
    CloseHandle(s_zoom_event);
    s_zoom_event = NULL;
}

void zoom_press(BOOL in)
{
    LONG dir = in ? 1 : -1;

    if (!s_zoom_event)
        return;
    InterlockedExchange(&s_zoom_held, dir);
    InterlockedExchange(&s_zoom_press_dir, dir);
    InterlockedIncrement(&s_zoom_gen);
    SetEvent(s_zoom_event);
}

void zoom_release(BOOL in)
{
    LONG dir = in ? 1 : -1;

    // Only the key that is driving the pinch; a key released after the
    // other one took over leaves it alone.
    InterlockedCompareExchange(&s_zoom_held, 0, dir);
}

void zoom_cancel(void)
{
    InterlockedExchange(&s_zoom_held, 0);
    InterlockedIncrement(&s_zoom_cancel);
    if (s_zoom_event)
        SetEvent(s_zoom_event);
}
