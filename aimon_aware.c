// aimon_aware.c - what is around her. One poll thread (never the keyboard hook, never the UI thread; nothing here calls
// UI Automation) looks at the desktop a few times a second and leaves the answers in atomics for the pet's frame
// (secretary.c aware_step / dodge_step):
//   - 전체 화면에서 숨기 (`hide_fullscreen`): every 50 ms, the foreground window covers its whole monitor (a game, a video,
//     F11; Windows' Alt+Tab and Task View switchers too: out after 100 ms and back as soon as they go; any other window
//     after 300 ms in a row, back after 150 ms); twice a second, SHQueryUserNotificationState says QUNS_BUSY (not while a
//     window of this process covers a monitor: the click hints and the recorder's frame make Windows say busy too),
//     QUNS_RUNNING_D3D_FULL_SCREEN or QUNS_PRESENTATION_MODE, or a window that means "your screen is being shared" is up
//     (Zoom, Teams, the browsers' sharing bar: a heuristic that shares nothing with the apps but their window titles; more
//     rules in `share_windows`, vim.ini);
//   - 커서 피하기 (`dodge_caret`), four times a second: GetGUIThreadInfo of the foreground thread, hwndCaret + rcCaret in
//     screen pixels (only apps that keep a system caret report one: not the browsers' pages);
//   - 주변에 반응 (`aware`), every 2 s: the default output's peak meter (IAudioMeterInformation), the CPU load
//     (GetSystemTimes: above 85 % for 30 s) and new, finished files in the Downloads folder.
// The pure rules (the dodge's target, the CPU, the download names, the share windows) are plain
// functions: tools/aware_test.c.
#include "common.h"
#include "aimon_aware.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include <objbase.h>
#include <shellapi.h>

#ifndef CLSCTX_ALL
#define CLSCTX_ALL (CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER | CLSCTX_LOCAL_SERVER | CLSCTX_REMOTE_SERVER)
#endif
#ifndef GUI_CARETBLINKING
#define GUI_CARETBLINKING 0x00000001
#endif

// ---------------------------------------------------------------------------
// The pure rules

static BOOL rects_meet(const RECT *a, const RECT *b)
{
    return a->left < b->right && b->left < a->right && a->top < b->bottom && b->top < a->bottom;
}

static BOOL inside(const RECT *box, const RECT *area, int margin)
{
    return box->left >= area->left + margin && box->top >= area->top + margin &&
           box->right <= area->right - margin && box->bottom <= area->bottom - margin;
}

// The nearest of four places beside the caret's zone (right, left, below, above) where her box is clear of it and
// inside the work area; a place that needs a push along the other axis to fit is pushed there.
BOOL aware_dodge_target(const RECT *box, const RECT *caret, int zone, const RECT *work, int margin, POINT *shift)
{
    RECT z = {caret->left - zone, caret->top - zone, caret->right + zone, caret->bottom + zone};
    long best = -1;
    int i;
    if (!rects_meet(box, &z)) return FALSE;
    for (i = 0; i < 4; ++i) {
        int dx = 0, dy = 0;
        RECT m;
        long cost;
        if (i == 0) dx = z.right - box->left;
        else if (i == 1) dx = z.left - box->right;
        else if (i == 2) dy = z.bottom - box->top;
        else dy = z.top - box->bottom;
        m = (RECT){box->left + dx, box->top + dy, box->right + dx, box->bottom + dy};
        if (m.left < work->left + margin) { dx += work->left + margin - m.left; m.right += work->left + margin - m.left; m.left = work->left + margin; }
        if (m.right > work->right - margin) { dx -= m.right - (work->right - margin); m.left -= m.right - (work->right - margin); m.right = work->right - margin; }
        if (m.top < work->top + margin) { dy += work->top + margin - m.top; m.bottom += work->top + margin - m.top; m.top = work->top + margin; }
        if (m.bottom > work->bottom - margin) { dy -= m.bottom - (work->bottom - margin); m.top -= m.bottom - (work->bottom - margin); m.bottom = work->bottom - margin; }
        if (!inside(&m, work, margin) || rects_meet(&m, &z)) continue;
        cost = labs((long)dx) + labs((long)dy);
        if (best < 0 || cost < best) { best = cost; shift->x = dx; shift->y = dy; }
    }
    return best >= 0;
}

static BOOL ends_with_i(const WCHAR *s, const WCHAR *tail)
{
    size_t a = wcslen(s), b = wcslen(tail);
    return a >= b && _wcsicmp(s + a - b, tail) == 0;
}

BOOL aware_download_name_ok(const WCHAR *name)
{
    static const WCHAR *const partial[] = {L".crdownload", L".part", L".tmp", L".temp", L".partial", L".download",
                                           L".opdownload", L".aria2", L".!ut", L".bc!"};
    size_t i;
    if (!name || !name[0] || name[0] == L'.' || name[0] == L'~') return FALSE;
    if (_wcsicmp(name, L"desktop.ini") == 0 || _wcsicmp(name, L"thumbs.db") == 0) return FALSE;
    for (i = 0; i < sizeof(partial) / sizeof(partial[0]); ++i)
        if (ends_with_i(name, partial[i])) return FALSE;
    return TRUE;
}

// above 85 % for 30 s -> tired; tired ends below 70 %, or after 6 s below 85 %
BOOL aware_cpu_step(AwareCpu *s, int percent, DWORD now)
{
    if (percent >= 85) {
        s->below_since = 0;
        if (!s->above_since) s->above_since = now ? now : 1;
        if (now - s->above_since >= 30000) s->tired = TRUE;
    } else {
        s->above_since = 0;
        if (percent < 70) s->tired = FALSE;
        else if (s->tired) {
            if (!s->below_since) s->below_since = now ? now : 1;
            if (now - s->below_since >= 6000) s->tired = FALSE;
        }
        if (percent < 70) s->below_since = 0;
    }
    return s->tired;
}

static BOOL has_i(const WCHAR *hay, const WCHAR *needle)
{
    size_t n = wcslen(needle), h = wcslen(hay), i, j;
    if (!n) return FALSE;
    for (i = 0; i + n <= h; ++i) {
        for (j = 0; j < n; ++j)
            if (towlower(hay[i + j]) != towlower(needle[j])) break;
        if (j == n) return TRUE;
    }
    return FALSE;
}

// Window classes that only exist while sharing (unchecked on a real call: Zoom's floating sharing controls) and titles of
// the small sharing bars (Zoom "You are screen sharing", Teams "Sharing control bar", the browsers' "... is sharing your
// screen"). Titles count only for a small window (a bar, not a page whose title says it).
BOOL aware_share_window(const WCHAR *cls, const WCHAR *title, int width, int height, const WCHAR *extra)
{
    static const WCHAR *const classes[] = {L"ZPFloatToolbarClass"};
    static const WCHAR *const titles[] = {
        L"is sharing your screen", L"is sharing a window", L"is sharing a tab", L"is sharing your entire screen",
        L"you are screen sharing", L"you're screen sharing", L"sharing toolbar", L"sharing control bar",
        L"\uD654\uBA74 \uACF5\uC720 \uC911", L"\uD654\uBA74\uC744 \uACF5\uC720\uD558\uACE0 \uC788", L"\u753B\u9762\u3092\u5171\u6709\u3057\u3066\u3044\u307E\u3059", L"\u753B\u9762\u5171\u6709\u4E2D"};
    size_t i;
    const WCHAR *p;
    for (i = 0; i < sizeof(classes) / sizeof(classes[0]); ++i)
        if (cls && _wcsicmp(cls, classes[i]) == 0) return TRUE;
    if (title && title[0] && width <= 1000 && height <= 220)
        for (i = 0; i < sizeof(titles) / sizeof(titles[0]); ++i)
            if (has_i(title, titles[i])) return TRUE;
    for (p = extra; p && *p;) {   // the user's rules: class:Name or title:text, separated by |
        WCHAR rule[96];
        size_t n = 0;
        while (*p == L' ' || *p == L'|') ++p;
        while (p[n] && p[n] != L'|' && n < 95) { rule[n] = p[n]; ++n; }
        rule[n] = 0;
        p += n;
        while (*p && *p != L'|') ++p;
        while (n && rule[n - 1] == L' ') rule[--n] = 0;
        if (_wcsnicmp(rule, L"class:", 6) == 0) {
            if (rule[6] && cls && _wcsicmp(cls, rule + 6) == 0) return TRUE;
        } else if (_wcsnicmp(rule, L"title:", 6) == 0) {
            if (rule[6] && title && title[0] && width <= 1000 && height <= 220 && has_i(title, rule + 6)) return TRUE;
        }
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// What the poll thread has seen (atomics: the UI thread reads them in every frame)

static volatile LONG s_hide_all;                 // QUNS says a full-screen app or a presentation runs, or a share is up
static volatile LONG s_fs_valid;                 // a full-screen window covers the monitor in s_fs_rect
static volatile LONG s_fs_rect[4];
static volatile LONG s_caret_rect[4];
static volatile LONG s_caret_tick;               // GetTickCount() of the last caret seen, 0 = none
static volatile LONG s_music, s_tired;
static CRITICAL_SECTION s_lock;                  // the finished download
static WCHAR s_dl_name[128], s_dl_path[MAX_PATH];
static BOOL s_dl_new, s_lock_ready;
static HANDLE s_thread, s_stop;

BOOL aware_hide_wanted(const POINT *center)
{
    if (InterlockedCompareExchange(&s_hide_all, 0, 0)) return TRUE;
    if (InterlockedCompareExchange(&s_fs_valid, 0, 0) && center &&
        center->x >= InterlockedCompareExchange(&s_fs_rect[0], 0, 0) && center->y >= InterlockedCompareExchange(&s_fs_rect[1], 0, 0) &&
        center->x < InterlockedCompareExchange(&s_fs_rect[2], 0, 0) && center->y < InterlockedCompareExchange(&s_fs_rect[3], 0, 0))
        return TRUE;
    return FALSE;
}

BOOL aware_caret(RECT *screen)
{
    LONG tick = InterlockedCompareExchange(&s_caret_tick, 0, 0);
    if (!tick || (LONG)(GetTickCount() - (DWORD)tick) > 1500) return FALSE;
    screen->left = InterlockedCompareExchange(&s_caret_rect[0], 0, 0);
    screen->top = InterlockedCompareExchange(&s_caret_rect[1], 0, 0);
    screen->right = InterlockedCompareExchange(&s_caret_rect[2], 0, 0);
    screen->bottom = InterlockedCompareExchange(&s_caret_rect[3], 0, 0);
    return TRUE;
}

BOOL aware_music(void) { return InterlockedCompareExchange(&s_music, 0, 0) != 0; }
BOOL aware_tired(void) { return InterlockedCompareExchange(&s_tired, 0, 0) != 0; }

BOOL aware_take_download(WCHAR *name, int name_cch, WCHAR *path, int path_cch)
{
    BOOL got = FALSE;
    if (!s_lock_ready) return FALSE;
    EnterCriticalSection(&s_lock);
    if (s_dl_new) {
        lstrcpynW(name, s_dl_name, name_cch);
        lstrcpynW(path, s_dl_path, path_cch);
        s_dl_new = FALSE;
        got = TRUE;
    }
    LeaveCriticalSection(&s_lock);
    return got;
}

void aware_open_download(void)
{
    WCHAR path[MAX_PATH], args[MAX_PATH + 16];
    if (!s_lock_ready) return;
    EnterCriticalSection(&s_lock);
    lstrcpynW(path, s_dl_path, MAX_PATH);
    LeaveCriticalSection(&s_lock);
    if (!path[0]) return;
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {   // Explorer only shows it in its folder; nothing opens the file
        _snwprintf(args, MAX_PATH + 16, L"/select,\"%ls\"", path);
    } else {
        WCHAR *slash;
        lstrcpynW(args, path, MAX_PATH);
        slash = wcsrchr(args, L'\\');
        if (slash) *slash = 0;
        _snwprintf(path, MAX_PATH, L"\"%ls\"", args);
        lstrcpynW(args, path, MAX_PATH);
    }
    args[MAX_PATH + 15] = 0;
    ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------------------
// Full screen, presentations, screen sharing

typedef HRESULT (WINAPI *QueryNotificationFn)(int *state);

// QUERY_USER_NOTIFICATION_STATE: 2 busy, 3 Direct3D full screen, 4 presentation mode, 5 accepts notifications (0: unknown)
static int notification_state(void)
{
    static QueryNotificationFn fn;
    static BOOL looked;
    int state = 0;
    if (!looked) {
        HMODULE shell = GetModuleHandleW(L"shell32.dll");
        FARPROC p = shell ? GetProcAddress(shell, "SHQueryUserNotificationState") : NULL;
        looked = TRUE;
        CopyMemory(&fn, &p, sizeof(fn));
    }
    if (!fn || FAILED(fn(&state))) return 0;
    return state;
}

// Windows' window switchers (Alt+Tab held: Windows 11 XamlExplorerHostIslandWindow, Windows 10 MultitaskingViewFrame, the
// classic TaskSwitcherWnd; Task View): up only for a moment, so she reacts to them at once.
static BOOL switcher_class(const WCHAR *cls)
{
    return !wcscmp(cls, L"XamlExplorerHostIslandWindow") || !wcscmp(cls, L"MultitaskingViewFrame") ||
           !wcscmp(cls, L"TaskSwitcherWnd") || !wcscmp(cls, L"TaskSwitcherOverlayWnd");
}

// The foreground window covers its whole monitor and is not the desktop. A maximized window with a title bar is not full
// screen (with an auto-hiding taskbar it still reaches over the monitor's edge: aimon_widget.c fullscreen_in_front).
// *switcher: it is one of Windows' window switchers.
static BOOL fullscreen_window(RECT *monitor, BOOL *switcher)
{
    HWND fg = GetForegroundWindow();
    RECT r;
    MONITORINFO mi;
    WCHAR cls[64];
    DWORD pid = 0;
    LONG style;
    *switcher = FALSE;
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg) || !GetWindowRect(fg, &r)) return FALSE;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return FALSE;
    cls[0] = 0;
    if (GetClassNameW(fg, cls, 64) &&
        (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") ||
         !wcscmp(cls, L"Shell_SecondaryTrayWnd")))
        return FALSE;
    *switcher = switcher_class(cls);
    style = GetWindowLongW(fg, GWL_STYLE);
    if (IsZoomed(fg) && (style & WS_CAPTION) == WS_CAPTION) return FALSE;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi)) return FALSE;
    if (r.left > mi.rcMonitor.left || r.top > mi.rcMonitor.top || r.right < mi.rcMonitor.right || r.bottom < mi.rcMonitor.bottom)
        return FALSE;
    *monitor = mi.rcMonitor;
    return TRUE;
}

static BOOL CALLBACK share_enum(HWND wnd, LPARAM lp)
{
    WCHAR cls[96], title[160];
    RECT r;
    DWORD pid = 0;
    if (!IsWindowVisible(wnd) || !GetWindowRect(wnd, &r)) return TRUE;
    GetWindowThreadProcessId(wnd, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    WCHAR extra[384];
    cls[0] = title[0] = 0;
    GetClassNameW(wnd, cls, 96);
    GetWindowTextW(wnd, title, 160);
    lstrcpynW(extra, g_cfg.secretary_share, 384);   // a copy: a config reload may be rewriting it
    if (aware_share_window(cls, title, (int)(r.right - r.left), (int)(r.bottom - r.top), extra)) {
        *(BOOL *)lp = TRUE;
        return FALSE;
    }
    return TRUE;
}

static BOOL sharing_now(void)
{
    BOOL found = FALSE;
    EnumWindows(share_enum, (LPARAM)&found);
    return found;
}

// A window of this process covers a whole monitor (the click hints' layer, the recorder's frame, the zoom): Windows then
// answers QUNS_BUSY as for a full-screen app, which must not send her away from her own hints.
static BOOL CALLBACK own_overlay_enum(HWND wnd, LPARAM lp)
{
    DWORD pid = 0;
    RECT r;
    MONITORINFO mi;
    GetWindowThreadProcessId(wnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(wnd) || IsIconic(wnd) || !GetWindowRect(wnd, &r)) return TRUE;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST), &mi)) return TRUE;
    if (r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom) {
        *(BOOL *)lp = TRUE;
        return FALSE;
    }
    return TRUE;
}

static BOOL own_overlay(void)
{
    BOOL found = hint_is_open();
    if (!found) EnumWindows(own_overlay_enum, (LPARAM)&found);
    return found;
}

static int s_fs_votes;          // fast poll: + ticks full screen in a row, - ticks not
static BOOL s_fs_switcher;      // the full screen that hid her is a window switcher
static BOOL s_fs_now;           // the last fast poll saw a full-screen foreground window

// Every 50 ms: the foreground window. A switcher hides her after 2 ticks and lets her back after 1; any other full-screen
// window after 6 ticks (a window changing size or a dialog flashing never hides her) and back after 3.
static void poll_fullscreen(void)
{
    RECT mon;
    BOOL switcher = FALSE, fs = fullscreen_window(&mon, &switcher), valid = InterlockedCompareExchange(&s_fs_valid, 0, 0) != 0;
    s_fs_now = fs;
    if (fs) {
        s_fs_votes = s_fs_votes < 0 ? 1 : (s_fs_votes < 100 ? s_fs_votes + 1 : 100);
        if (!valid && s_fs_votes >= (switcher ? 2 : 6)) {
            InterlockedExchange(&s_fs_rect[0], mon.left);
            InterlockedExchange(&s_fs_rect[1], mon.top);
            InterlockedExchange(&s_fs_rect[2], mon.right);
            InterlockedExchange(&s_fs_rect[3], mon.bottom);
            s_fs_switcher = switcher;
            InterlockedExchange(&s_fs_valid, 1);
        } else if (valid) {   // still full screen: the monitor may be another one now (a game moved, Alt+Tab on another screen)
            InterlockedExchange(&s_fs_rect[0], mon.left);
            InterlockedExchange(&s_fs_rect[1], mon.top);
            InterlockedExchange(&s_fs_rect[2], mon.right);
            InterlockedExchange(&s_fs_rect[3], mon.bottom);
            if (!switcher) s_fs_switcher = FALSE;
        }
    } else {
        s_fs_votes = s_fs_votes > 0 ? -1 : (s_fs_votes > -100 ? s_fs_votes - 1 : -100);
        if (valid && -s_fs_votes >= (s_fs_switcher ? 1 : 3)) InterlockedExchange(&s_fs_valid, 0);
    }
}

// Twice a second: what the foreground window does not tell. Two looks in a row hide her, one brings her back.
static void poll_hide(void)
{
    static int all_votes;
    static DWORD own_seen;
    int state = notification_state();
    BOOL all, own = own_overlay();
    DWORD now = GetTickCount();
    if (own) own_seen = now | 1;
    // QUNS_BUSY counts only when nothing else explains it: not for a full-screen foreground window (the fast poll's) and not
    // within 1.5 s of a monitor-sized window of our own (Windows says busy a moment after the hints close)
    all = state == 3 || state == 4 ||
          (state == 2 && !own && !s_fs_now && (!own_seen || now - own_seen > 1500)) || sharing_now();
    all_votes = all ? (all_votes < 2 ? all_votes + 1 : 2) : -1;
    if (all_votes >= 2) InterlockedExchange(&s_hide_all, 1);
    else if (all_votes < 0) InterlockedExchange(&s_hide_all, 0);
}

static void clear_hide(void)
{
    InterlockedExchange(&s_fs_valid, 0);
    InterlockedExchange(&s_hide_all, 0);
    s_fs_votes = 0;
    s_fs_now = FALSE;
}

// ---------------------------------------------------------------------------
// The text caret

static void poll_caret(void)
{
    HWND fg = GetForegroundWindow();
    DWORD tid, pid = 0;
    GUITHREADINFO gi;
    POINT tl, br;
    if (!fg) return;
    tid = GetWindowThreadProcessId(fg, &pid);
    if (!tid || pid == GetCurrentProcessId()) return;
    ZeroMemory(&gi, sizeof(gi));
    gi.cbSize = sizeof(gi);
    if (!GetGUIThreadInfo(tid, &gi) || !gi.hwndCaret || gi.rcCaret.bottom <= gi.rcCaret.top || gi.rcCaret.right < gi.rcCaret.left) {
        InterlockedExchange(&s_caret_tick, 0);
        return;
    }
    tl = (POINT){gi.rcCaret.left, gi.rcCaret.top};
    br = (POINT){gi.rcCaret.right, gi.rcCaret.bottom};
    if (!ClientToScreen(gi.hwndCaret, &tl) || !ClientToScreen(gi.hwndCaret, &br)) return;
    InterlockedExchange(&s_caret_rect[0], tl.x);
    InterlockedExchange(&s_caret_rect[1], tl.y);
    InterlockedExchange(&s_caret_rect[2], br.x < tl.x + 1 ? tl.x + 1 : br.x);
    InterlockedExchange(&s_caret_rect[3], br.y);
    InterlockedExchange(&s_caret_tick, (LONG)(GetTickCount() | 1u));
}

// ---------------------------------------------------------------------------
// Music: the default output's peak meter. mmdeviceapi.h is not in MinGW.org, so the three interfaces are declared here
// by their vtables (their order is Windows' own).

static const GUID AW_CLSID_MMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID AW_IID_IMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID AW_IID_IAudioMeterInformation = {0xC02216F6, 0x8C67, 0x4B5B, {0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64}};

typedef struct AwEnumerator AwEnumerator;
typedef struct AwDevice AwDevice;
typedef struct AwMeter AwMeter;
struct AwEnumerator {
    const struct {
        HRESULT (WINAPI *QueryInterface)(AwEnumerator *, REFIID, void **);
        ULONG (WINAPI *AddRef)(AwEnumerator *);
        ULONG (WINAPI *Release)(AwEnumerator *);
        HRESULT (WINAPI *EnumAudioEndpoints)(AwEnumerator *, int, DWORD, void **);
        HRESULT (WINAPI *GetDefaultAudioEndpoint)(AwEnumerator *, int flow, int role, AwDevice **device);
    } *v;
};
struct AwDevice {
    const struct {
        HRESULT (WINAPI *QueryInterface)(AwDevice *, REFIID, void **);
        ULONG (WINAPI *AddRef)(AwDevice *);
        ULONG (WINAPI *Release)(AwDevice *);
        HRESULT (WINAPI *Activate)(AwDevice *, REFIID, DWORD, void *, void **);
    } *v;
};
struct AwMeter {
    const struct {
        HRESULT (WINAPI *QueryInterface)(AwMeter *, REFIID, void **);
        ULONG (WINAPI *AddRef)(AwMeter *);
        ULONG (WINAPI *Release)(AwMeter *);
        HRESULT (WINAPI *GetPeakValue)(AwMeter *, float *);
    } *v;
};

// The default render endpoint's peak now (0..1), or -1 when there is none. The device is asked for every time: the default
// output changes (headphones), and one call every 2 s costs nothing.
static float output_peak(void)
{
    AwEnumerator *en = NULL;
    AwDevice *dev = NULL;
    AwMeter *meter = NULL;
    float peak = -1.0f;
    if (FAILED(CoCreateInstance(&AW_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &AW_IID_IMMDeviceEnumerator, (void **)&en)) || !en)
        return -1.0f;
    if (SUCCEEDED(en->v->GetDefaultAudioEndpoint(en, 0 /* eRender */, 1 /* eMultimedia */, &dev)) && dev) {
        if (SUCCEEDED(dev->v->Activate(dev, &AW_IID_IAudioMeterInformation, CLSCTX_ALL, NULL, (void **)&meter)) && meter) {
            float v = 0;
            if (SUCCEEDED(meter->v->GetPeakValue(meter, &v))) peak = v;
            meter->v->Release(meter);
        }
        dev->v->Release(dev);
    }
    en->v->Release(en);
    return peak;
}

// two of the last three looks at the meter heard something: a notification sound alone is not music
static void poll_music(void)
{
    static unsigned history;
    float peak = output_peak();
    history = ((history << 1) | (peak > 0.01f ? 1u : 0u)) & 7u;
    InterlockedExchange(&s_music, history == 3 || history == 5 || history == 6 || history == 7);
}

// ---------------------------------------------------------------------------
// The CPU

static ULONGLONG ft_u64(FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }

static void poll_cpu(AwareCpu *state)
{
    static ULONGLONG last_idle, last_total;
    FILETIME idle, kernel, user;
    ULONGLONG i, k, u, total, d_total, d_idle;
    if (!GetSystemTimes(&idle, &kernel, &user)) return;
    i = ft_u64(idle);
    k = ft_u64(kernel);
    u = ft_u64(user);
    total = k + u;   // the kernel time includes the idle time
    d_total = total - last_total;
    d_idle = i - last_idle;
    last_total = total;
    last_idle = i;
    if (!d_total || d_total > (ULONGLONG)1 << 60) return;   // the first call, or a counter that went back
    InterlockedExchange(&s_tired, aware_cpu_step(state, (int)(100 - d_idle * 100 / d_total), GetTickCount()));
}

// ---------------------------------------------------------------------------
// Downloads: a new, finished file in the Downloads folder. A file counts when its name is new and its size has not moved for
// two looks; .crdownload / .part / .tmp files are not looked at (the browser renames the finished file: that name is new).

#define DL_MAX 600
typedef struct {
    WCHAR name[128];
    ULONGLONG size;
    int stable;
    BOOL seen;     // present in this scan
    BOOL done;     // reported, or there before we started
} DlEntry;
static DlEntry s_dl[DL_MAX];
static int s_dl_n;
static BOOL s_dl_first = TRUE;

static BOOL downloads_dir(WCHAR *out, int cch)
{
    HKEY key;
    WCHAR raw[MAX_PATH];
    DWORD type = 0, size = sizeof(raw) - sizeof(WCHAR);
    BOOL ok = FALSE;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"{374DE290-123F-4565-9164-39C4925E467B}", NULL, &type, (BYTE *)raw, &size) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ)) {
            raw[size / sizeof(WCHAR)] = 0;
            ok = ExpandEnvironmentStringsW(raw, out, (DWORD)cch) > 0;
        }
        RegCloseKey(key);
    }
    if (!ok) {
        WCHAR home[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
        if (!n || n >= MAX_PATH) return FALSE;
        _snwprintf(out, (size_t)cch, L"%ls\\Downloads", home);
        out[cch - 1] = 0;
    }
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

static void poll_downloads(void)
{
    WCHAR dir[MAX_PATH], pattern[MAX_PATH + 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int i;
    WCHAR found[128];
    BOOL got = FALSE;
    if (!downloads_dir(dir, MAX_PATH)) return;
    _snwprintf(pattern, MAX_PATH + 4, L"%ls\\*", dir);
    pattern[MAX_PATH + 3] = 0;
    for (i = 0; i < s_dl_n; ++i) s_dl[i].seen = FALSE;
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        ULONGLONG size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        int at = -1;
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
            !aware_download_name_ok(fd.cFileName) || wcslen(fd.cFileName) >= 128)
            continue;
        for (i = 0; i < s_dl_n; ++i)
            if (wcscmp(s_dl[i].name, fd.cFileName) == 0) { at = i; break; }
        if (at < 0) {
            if (s_dl_n >= DL_MAX) continue;
            at = s_dl_n++;
            lstrcpynW(s_dl[at].name, fd.cFileName, 128);
            s_dl[at].size = size;
            s_dl[at].stable = 0;
            s_dl[at].done = s_dl_first;   // what was there when we started is not news
        } else if (s_dl[at].size != size) {
            s_dl[at].size = size;
            s_dl[at].stable = 0;
            s_dl[at].done = FALSE;   // grown after it was reported: still being written
        } else if (s_dl[at].stable < 100) {
            ++s_dl[at].stable;
        }
        s_dl[at].seen = TRUE;
        if (!s_dl[at].done && s_dl[at].stable >= 2 && size > 0) {
            s_dl[at].done = TRUE;
            lstrcpynW(found, s_dl[at].name, 128);   // the last one of this look
            got = TRUE;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (i = s_dl_n - 1; i >= 0; --i)   // gone files leave the table
        if (!s_dl[i].seen) s_dl[i] = s_dl[--s_dl_n];
    if (got && !s_dl_first) {
        EnterCriticalSection(&s_lock);
        lstrcpynW(s_dl_name, found, 128);
        _snwprintf(s_dl_path, MAX_PATH, L"%ls\\%ls", dir, found);
        s_dl_path[MAX_PATH - 1] = 0;
        s_dl_new = TRUE;
        LeaveCriticalSection(&s_lock);
    }
    s_dl_first = FALSE;
}

// ---------------------------------------------------------------------------
// The thread

static DWORD WINAPI aware_worker(LPVOID param)
{
    AwareCpu cpu;
    unsigned n;
    (void)param;
    ZeroMemory(&cpu, sizeof(cpu));
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (n = 0; WaitForSingleObject(s_stop, 50) == WAIT_TIMEOUT; ++n) {
        if (!g_cfg.secretary_enabled) continue;
        if (g_cfg.secretary_hidefs) poll_fullscreen();       // 20 a second: a few cheap calls
        if (n % 5 == 0) {                                    // 4 a second
            if (g_cfg.secretary_dodge) poll_caret();
            else InterlockedExchange(&s_caret_tick, 0);
        }
        if (n % 10 == 0) {                                   // 2 a second
            if (g_cfg.secretary_hidefs) poll_hide();
            else clear_hide();
        }
        if (n % 40 == 0) {                                   // every 2 s
            if (g_cfg.secretary_aware) {
                poll_music();
                poll_cpu(&cpu);
                poll_downloads();
            } else {
                InterlockedExchange(&s_music, 0);
                InterlockedExchange(&s_tired, 0);
                ZeroMemory(&cpu, sizeof(cpu));
                s_dl_first = TRUE;   // the next time it looks, what is there is not news
                s_dl_n = 0;
            }
        }
    }
    CoUninitialize();
    return 0;
}

void aware_start(void)
{
    if (s_thread) return;
    if (!s_lock_ready) {
        InitializeCriticalSection(&s_lock);
        s_lock_ready = TRUE;
    }
    s_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s_stop) return;
    s_thread = CreateThread(NULL, 0, aware_worker, NULL, 0, NULL);
    if (!s_thread) {
        CloseHandle(s_stop);
        s_stop = NULL;
    }
}

void aware_stop(void)
{
    if (!s_thread) return;
    SetEvent(s_stop);
    WaitForSingleObject(s_thread, 2000);
    CloseHandle(s_thread);
    CloseHandle(s_stop);
    s_thread = NULL;
    s_stop = NULL;
    clear_hide();
    InterlockedExchange(&s_caret_tick, 0);
    InterlockedExchange(&s_music, 0);
    InterlockedExchange(&s_tired, 0);
}
