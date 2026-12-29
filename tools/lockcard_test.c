// lockcard_test.c - the keyboard lock's standing card (notice.c lock_card_sync) with real windows on this desktop: one
// per monitor, on top, click-through, never focused, redrawn only when it changes, "not shown" reported when it cannot
// be, gone at the unlock. input.c is stubbed: the keyboard is never locked (its side is tools/lock_test.c).
//
//   mingw32-make lockcard-test          Exit code 0 = every check passed. Cards show at the top of the screen for ~10 s.
#include "../common.h"
#include <objbase.h>
#include <gdiplus.h>

// Calls counted, and made to fail on demand.
static int s_creates, s_destroys, s_draws, s_places;
static BOOL s_fail_create, s_fail_draw, s_fail_gdiplus, s_cloaked, s_no_monitors, s_other_pid;

static HWND WINAPI t_create(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent,
                            HMENU menu, HINSTANCE inst, LPVOID param)
{
    if (s_fail_create) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return NULL; }
    ++s_creates;
    return CreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
}
static BOOL WINAPI t_destroy(HWND wnd) { ++s_destroys; return DestroyWindow(wnd); }
static BOOL WINAPI t_ulw(HWND wnd, HDC dst, POINT *at, SIZE *size, HDC src, POINT *from, COLORREF key,
                         BLENDFUNCTION *blend, DWORD flags)
{
    if (s_fail_draw) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    ++s_draws;
    return UpdateLayeredWindow(wnd, dst, at, size, src, from, key, blend, flags);
}
static BOOL WINAPI t_swp(HWND wnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    ++s_places;
    return SetWindowPos(wnd, after, x, y, cx, cy, flags);
}
static GpStatus WINAPI t_gdiplus(ULONG_PTR *token, const GdiplusStartupInput *in, GdiplusStartupOutput *out)
{
    return s_fail_gdiplus ? GenericError : GdiplusStartup(token, in, out);
}
static BOOL WINAPI t_enum(HDC dc, LPCRECT clip, MONITORENUMPROC fn, LPARAM lp)
{
    return s_no_monitors ? TRUE : EnumDisplayMonitors(dc, clip, fn, lp);
}
// Another process, as far as card_covered can tell, so this test's own window can cover a card.
static DWORD WINAPI t_pid(void) { return GetCurrentProcessId() + (s_other_pid ? 1 : 0); }

typedef HRESULT (WINAPI *AttrFn)(HWND, DWORD, PVOID, DWORD);
static AttrFn s_real_attr;
static HRESULT WINAPI t_attr(HWND wnd, DWORD attr, PVOID out, DWORD size)
{
    if (s_cloaked && attr == 14) { *(DWORD *)out = 1; return S_OK; }
    return s_real_attr(wnd, attr, out, size);
}
static FARPROC WINAPI t_proc(HMODULE dll, LPCSTR name)
{
    FARPROC real = GetProcAddress(dll, name);
    if (real && !strcmp(name, "DwmGetWindowAttribute")) {
        s_real_attr = (AttrFn)(void *)real;
        return (FARPROC)(void *)t_attr;
    }
    return real;
}

#define CreateWindowExW t_create
#define DestroyWindow t_destroy
#define UpdateLayeredWindow t_ulw
#define SetWindowPos t_swp
#define GdiplusStartup t_gdiplus
#define EnumDisplayMonitors t_enum
#define GetCurrentProcessId t_pid
#define GetProcAddress t_proc
#include "../notice.c"
#undef CreateWindowExW
#undef DestroyWindow
#undef UpdateLayeredWindow
#undef SetWindowPos
#undef GdiplusStartup
#undef EnumDisplayMonitors
#undef GetCurrentProcessId
#undef GetProcAddress

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
static UINT s_dpi = 96;
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return s_dpi; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void zsync_config_changed(void) {}

static LONG s_gen, s_said_gen;
static BOOL s_said_up;
static int s_said;
LONG input_lock_gen(void) { return s_gen; }
void input_lock_shown(LONG gen, BOOL shown) { s_said_gen = gen; s_said_up = shown; ++s_said; }
BOOL input_is_locked(void) { return s_gen != 0; }
BOOL input_vim_on(void) { return TRUE; }
BOOL input_is_paused(void) { return FALSE; }
UINT input_bare_note_key(void) { return 0; }

static int s_fail, s_checks;
#define CHECK(c, what) do { ++s_checks; if (!(c)) { ++s_fail; wprintf(L"FAIL: %ls (line %d)\n", what, __LINE__); } } while (0)

static void pump(DWORD ms)
{
    DWORD until = GetTickCount() + ms;
    MSG msg;
    do {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while ((int)(until - GetTickCount()) > 0);
}

static int s_found;
static BOOL CALLBACK count_card(HWND wnd, LPARAM lp)
{
    WCHAR cls[32];
    DWORD pid = 0;
    (void)lp;
    GetWindowThreadProcessId(wnd, &pid);
    if (pid == GetCurrentProcessId() && GetClassNameW(wnd, cls, 32) && !wcscmp(cls, LOCK_CLASS) && IsWindowVisible(wnd))
        ++s_found;
    return TRUE;
}
static int cards(void) { s_found = 0; EnumWindows(count_card, 0); return s_found; }

static void lock(void) { ++s_gen; s_said = 0; s_said_up = FALSE; notice_state_changed(); }
static LONG s_last_gen;
static void unlock(void) { s_last_gen = s_gen; s_gen = 0; notice_state_changed(); }
static void relock(void) { s_gen = s_last_gen; lock(); }

static void quiet(void) { s_creates = s_destroys = s_draws = s_places = 0; }

// Each card at the top centre of its monitor, shown, top-most, click-through, never activated.
static void check_cards(const WCHAR *what, int monitors)
{
    int i;
    CHECK(g_lock_n == monitors && cards() == monitors, what);
    for (i = 0; i < g_lock_n; i++) {
        HWND w = g_lock[i].wnd;
        DWORD ex = w ? (DWORD)GetWindowLongW(w, GWL_EXSTYLE) : 0;
        DWORD want = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        MONITORINFO mi = {sizeof(mi), {0, 0, 0, 0}, {0, 0, 0, 0}, 0};
        RECT f = g_lock[i].face;
        POINT mid = {(f.left + f.right) / 2, (f.top + f.bottom) / 2};
        CHECK(w && IsWindowVisible(w), what);
        CHECK((ex & want) == want, L"layered, click-through, top-most, tool window, no activate");
        CHECK(GetMonitorInfoW(g_lock[i].mon, &mi), what);
        CHECK(f.right > f.left && f.left >= mi.rcWork.left && f.right <= mi.rcWork.right, L"inside its monitor");
        CHECK(abs((int)((f.left + f.right) - (mi.rcWork.left + mi.rcWork.right))) <= 4, L"centred");
        CHECK(f.top >= mi.rcWork.top && f.top <= mi.rcWork.top + 24, L"at the top");
        CHECK(WindowFromPoint(mid) != w, L"a click goes through");
        CHECK(GetForegroundWindow() != w, L"never focused");
    }
}

int main(void)
{
    int monitors, i;
    HWND fg, cover;
    WCHAR hint[320];

    {   // real pixels, as in the app (the manifest); old MinGW headers do not declare it
        BOOL (WINAPI *aware)(void) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDPIAware");
        if (aware) aware();
    }
    g_hinst = GetModuleHandleW(NULL);
    config_set_defaults(&g_cfg);
    g_cfg.notices = 0;          // the card shows whatever `notices` says
    g_cfg.secretary_lang = 2;
    monitors = GetSystemMetrics(SM_CMONITORS);
    if (monitors > LOCK_CARDS) monitors = LOCK_CARDS;
    notice_state_changed();     // the start: nothing locked
    CHECK(cards() == 0 && !g_lock_timer, L"unlocked: no card, no timer");
    pump(100);
    fg = GetForegroundWindow();

    // Failures first (GDI+ has not started yet): said "not shown", tried again.
    s_fail_gdiplus = TRUE;
    lock();
    CHECK(s_said && s_said_gen == s_gen && !s_said_up && cards() == 0, L"GDI+ fails: not shown");
    s_fail_gdiplus = FALSE;
    s_fail_create = TRUE;
    s_said = 0;
    pump(700);
    CHECK(s_said && !s_said_up && cards() == 0, L"no window: not shown, asked again by the timer");
    s_fail_create = FALSE;
    s_fail_draw = TRUE;
    pump(700);
    CHECK(!s_said_up && cards() == 0, L"not drawn: not shown, no empty window on screen");
    s_fail_draw = FALSE;
    pump(700);
    CHECK(s_said_up && s_said_gen == s_gen, L"it recovers and says shown");
    check_cards(L"a card per monitor, with notices off", monitors);
    CHECK(GetForegroundWindow() == fg, L"the window in front did not change");

    // Nothing changed: the card stays for 5 s with no window call, and input.c keeps hearing it.
    quiet();
    s_said = 0;
    pump(5000);
    CHECK(s_said >= 8 && s_said_up, L"the timer keeps answering");
    CHECK(!s_creates && !s_destroys && !s_draws && !s_places, L"no window call when nothing changed (no flicker)");
    check_cards(L"still there after 5 s", monitors);
    for (i = 0; i < 20; i++)
        notice_state_changed();
    CHECK(!s_creates && !s_draws && !s_places, L"state posts change nothing");

    // Changes redraw the same window.
    quiet();
    g_cfg.secretary_lang = 1;
    notice_state_changed();
    CHECK(s_draws == monitors && !s_creates, L"another language: redrawn");
    quiet();
    g_cfg.lock_hotkey.vk = 'K';
    notice_state_changed();
    CHECK(s_draws == monitors && !s_creates, L"another hotkey: redrawn");
    quiet();
    g_cfg.lock_hotkey.vk = 0;
    notice_state_changed();
    _snwprintf(hint, 320, L"%ls", TX(T_NC_LOCKED_MENU_H));
    CHECK(g_lock_n && !wcscmp(g_lock[0].hint, hint), L"no hotkey: the hint points to the menu");
    g_cfg.lock_hotkey.vk = 'L';
    notice_state_changed();
    quiet();
    s_dpi = 144;
    notice_state_changed();
    CHECK(s_draws == monitors && !s_creates, L"another scaling: redrawn");
    s_dpi = 96;
    notice_state_changed();

    // Lost top-most, sunk, covered, cloaked, destroyed, monitor gone.
    SetWindowPos(g_lock[0].wnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    pump(700);
    CHECK(GetWindowLongW(g_lock[0].wnd, GWL_EXSTYLE) & WS_EX_TOPMOST, L"top-most again");
    cover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"cover", WS_POPUP,
                            g_lock[0].face.left, g_lock[0].face.top, 100, 20, NULL, NULL, g_hinst, NULL);
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    s_other_pid = TRUE;
    pump(700);
    {
        HWND w;
        BOOL above = FALSE;
        for (w = GetWindow(g_lock[0].wnd, GW_HWNDPREV); w; w = GetWindow(w, GW_HWNDPREV))
            if (w == cover) above = TRUE;
        CHECK(!above, L"raised above a top-most window over it");
    }
    s_other_pid = FALSE;
    DestroyWindow(cover);
    s_cloaked = TRUE;
    s_said = 0;
    pump(700);
    CHECK(s_said && !s_said_up, L"cloaked (another virtual desktop): not counted as shown");
    s_cloaked = FALSE;
    pump(700);
    CHECK(s_said_up, L"and shown again");
    check_cards(L"after cloaking", monitors);
    DestroyWindow(g_lock[0].wnd);
    pump(700);
    check_cards(L"a destroyed card is made again", monitors);
    s_no_monitors = TRUE;
    pump(700);
    CHECK(!s_said_up && cards() == 0 && g_lock_n == 0, L"monitors gone: their cards go, not shown");
    s_no_monitors = FALSE;
    pump(700);
    check_cards(L"monitors back", monitors);

    // Unlock: gone at once, the timer too.
    unlock();
    CHECK(cards() == 0 && !g_lock_n && !g_lock_timer, L"unlock removes every card at once");
    s_said = 0;
    pump(700);
    CHECK(!s_said && cards() == 0, L"nothing comes back");

    // Again, with notices on: an older bottom card does not stay beside the standing one.
    g_cfg.notices = 1;
    notice_show(NOTICE_UNLOCKED);
    relock();
    check_cards(L"a second lock", monitors);
    CHECK(!g_wnd || !IsWindowVisible(g_wnd), L"the older card is hidden at the lock");
    unlock();
    CHECK(cards() == 0, L"unlocked again");
    CHECK(g_wnd && IsWindowVisible(g_wnd), L"with notices on the unlock is said");
    CHECK(GetForegroundWindow() == fg, L"focus never taken");

    s_gen = s_last_gen + 1;
    notice_state_changed();
    notice_shutdown();
    CHECK(cards() == 0 && !g_lock_timer, L"shutdown frees the cards");

    wprintf(L"lockcard: %d checks, %d failed, %d monitor(s)\n", s_checks, s_fail, monitors);
    return s_fail ? 1 : 0;
}
