// menu_steer_test.c - mouse mode over an open menu or a popup (s_menu_steer, s_click_root in input.c) through input.c's own
// key handling, without a hook: keys are handed to handle_key, popup_open and the front window are stubs (INPUT_TEST),
// nothing is sent to Windows. Kim 2026-12-21: mouse mode ended on the second a of a double click in KakaoTalk.
//
//   mingw32-make menu-steer-test    Exit code 0 = every check passed.
#define INPUT_TEST
#include "../common.h"

static UINT s_mods;   // the modifiers Windows would report (GetAsyncKeyState): the real keys let through and the replays below

// Windows gets nothing; a replayed Alt or Ctrl counts as held, as it would be.
static UINT WINAPI no_send(UINT n, LPINPUT in, int size)
{
    UINT i;
    (void)size;
    for (i = 0; i < n; ++i)
        if (in[i].type == INPUT_KEYBOARD) {
            UINT vk = in[i].ki.wVk ? in[i].ki.wVk : MapVirtualKeyW(in[i].ki.wScan, 1);
            UINT bit = 0;
            if (vk == VK_LMENU || vk == VK_MENU) bit = KMOD_ALT;
            if (vk == VK_LCONTROL || vk == VK_CONTROL) bit = KMOD_CTRL;
            if (in[i].ki.dwFlags & KEYEVENTF_KEYUP) s_mods &= ~bit;
            else s_mods |= bit;
        }
    return n;
}
static HHOOK WINAPI no_hook(int id, HOOKPROC fn, HINSTANCE h, DWORD t) { (void)id; (void)fn; (void)h; (void)t; return NULL; }
#define SendInput no_send
#define SetWindowsHookExW no_hook
#define SetSystemCursor(c, id) ((void)(c), (void)(id), TRUE)
static BOOL WINAPI no_spi(UINT a, UINT b, PVOID c, UINT d) { (void)a; (void)b; (void)c; (void)d; return TRUE; }
#define SystemParametersInfoW no_spi
#define AIMON_LOCK_EVENT L"Local\\Aimon.KeyboardLocked.MenuSteerTest"
#include "../input.c"

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
void app_quit_step(const WCHAR *step) { (void)step; }
void app_quit_begin(void) {}
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{ (void)threads; (void)names; (void)n; (void)until; (void)who; return 0; }
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }

static int g_fail, g_checks;
#define CHECK(c, what) do { ++g_checks; if (!(c)) { ++g_fail; wprintf(L"FAIL: %ls\n", what); } } while (0)

static BOOL key(UINT vk, BOOL down)
{
    BOOL eaten = handle_key(vk, down, 0, 0);
    return eaten;
}

static BOOL mouse_on(void) { return flag_get(&s_mouse_mode) != 0; }

// popup: the window popup_open reports (NULL = none open); root: the top-level window in front.
static void world(HWND popup, HWND root)
{
    s_test_popup_value = popup != NULL;
    s_test_popup_hwnd = popup;
    s_test_fg_root = root;
    s_test_owner_root = NULL;
}

// A CapsLock tap: mouse mode on and latched (over an open menu it is steered there at once).
static void tap_caps(void)
{
    key(VK_CAPITAL, TRUE);
    key(VK_CAPITAL, FALSE);
}

// A tap of a typing key: whether Aimon kept it from the app (down), and whether mouse mode is still on afterwards.
static BOOL tap(UINT vk)
{
    BOOL eaten = key(vk, TRUE);
    key(vk, FALSE);
    return eaten;
}

static void fresh(void)
{
    leave_mouse_mode();
    reset_key_state();
    world(NULL, NULL);
}

int main(void)
{
    HWND W = (HWND)0x1001, W2 = (HWND)0x1002, M = (HWND)0x1003, N = (HWND)0x1004;
    HWND R1 = (HWND)0x2001, R2 = (HWND)0x2002, R3 = (HWND)0x2003;
    BOOL e;

    config_set_defaults(&g_cfg);
    g_cfg.hide_pointer = 0;
    g_cfg.capslock_off = 0;
    s_test_popup_on = TRUE;
    s_test_mods_on = TRUE;
    s_test_mods_value = 0;

    // (a) the window the tap turned mouse mode on over is steered: both a of a double click stay mouse mode's
    fresh();
    world(W, R1);
    tap_caps();
    CHECK(mouse_on() && s_menu_steer == W, L"(a) mouse mode turned on over a popup steers in it");
    e = tap('A');
    CHECK(e && mouse_on(), L"(a) the first a clicks and mouse mode stays");
    CHECK(s_menu_steer == W, L"(a) a left click keeps the steered window");
    e = tap('A');
    CHECK(e && mouse_on(), L"(a) the second a of a double click is swallowed and mouse mode stays");

    // (b) a double click that brings another window to the front, a popup over it: steered, not an ended mode
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    CHECK(mouse_on() && s_click_root == R1, L"(b) a left click remembers the front window");
    world(W2, R2);
    e = tap('D');
    CHECK(e && mouse_on(), L"(b) over a window the click brought to the front the popup is steered, d scrolls");
    CHECK(s_menu_steer == W2, L"(b) the popup is the steered window");

    // (c) a right click opens a menu: its keys win, v picks there (Kim 2026-12-05)
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('S');
    CHECK(mouse_on() && s_menu_steer == NULL && s_click_root == NULL, L"(c) a right click drops the steer and the root");
    world(M, R1);
    e = tap('V');
    CHECK(!e && !mouse_on(), L"(c) v goes to the menu the right click opened and ends mouse mode");

    // (d) a left click on the same window, a menu it opened: its keys win as before
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    world(N, R1);
    e = tap('D');
    CHECK(!e && !mouse_on(), L"(d) a popup the click opened over the same window gets the key and ends mouse mode");

    // (e) a steered window that closed is forgotten: the same window open again is a new menu
    fresh();
    world(W, R1);
    tap_caps();
    CHECK(s_menu_steer == W, L"(e) steered at the start");
    world(NULL, R1);
    tap('A');
    CHECK(mouse_on() && s_menu_steer == NULL, L"(e) the steered window closed: forgotten at the next key");
    world(W, R1);
    e = tap('A');
    CHECK(!e && !mouse_on(), L"(e) the window open again is a new menu: its key ends mouse mode");

    // (f) a move key makes the open menu one to steer in, as before
    fresh();
    world(NULL, R1);
    tap_caps();
    world(W, R1);
    e = tap('J');
    CHECK(e && mouse_on() && s_menu_steer == W, L"(f) a move key steers in an open menu");
    e = tap('A');
    CHECK(e && mouse_on(), L"(f) and a clicks in it");

    // (g) a left click keeps a steered menu only while it stays the same window
    fresh();
    world(W, R1);
    tap_caps();
    tap('A');
    world(N, R1);
    e = tap('D');
    CHECK(!e && !mouse_on(), L"(g) another popup after a click is not the steered one");

    // (h) an activating popup (its own root; GetAncestor stops at an owned window) opened by a click on R1: not steered
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    world(M, M);
    s_test_owner_root = R1;
    e = tap('D');
    CHECK(!e && !mouse_on(), L"(h) a popup over R1 that took the foreground gets its keys, it is R1's");

    // (i) the front window changed twice, the second not by the click: the click is forgotten
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    world(NULL, R2);
    tap('J');
    CHECK(s_click_to == R2, L"(i) the window after the click is learned");
    world(NULL, R3);
    tap('J');
    CHECK(s_click_root == NULL && s_click_to == NULL, L"(i) a third window forgets the click");
    world(W, R3);
    e = tap('D');
    CHECK(!e && !mouse_on(), L"(i) a menu there is a new menu");

    // (m) back to the first window: also not the click's doing
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    world(NULL, R2);
    tap('J');
    world(NULL, R1);
    tap('J');
    world(W2, R2);
    e = tap('D');
    CHECK(!e && !mouse_on(), L"(m) R1, R2, R1 forgets the click: a menu over R2 is a new menu");

    // (j) a chord with Ctrl, Alt or Win (Alt+Tab) forgets the click
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    s_test_mods_value = KMOD_ALT;
    tap('C');
    s_test_mods_value = 0;
    CHECK(s_click_root == NULL && s_click_to == NULL, L"(j) a chord forgets the click");
    world(W2, R2);
    e = tap('D');
    CHECK(!e && !mouse_on(), L"(j) a popup over the window the chord brought is a menu");

    // (k) a key mouse mode has no use for over the steered-to window ends it, no steer
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    world(W2, R2);
    CHECK(binding_action('Q') == ACT_NONE, L"(k) q is unbound");
    e = tap('Q');
    CHECK(!e && !mouse_on() && s_menu_steer != W2, L"(k) an unbound key ends mouse mode and steers nothing");

    // (l) Esc over it: passed to close the popup, mouse mode stays, nothing steered
    fresh();
    world(NULL, R1);
    tap_caps();
    tap('A');
    world(W2, R2);
    e = tap(VK_ESCAPE);
    CHECK(!e && mouse_on() && s_menu_steer != W2, L"(l) Esc closes the popup, mouse mode stays, nothing is steered");

    fresh();
    wprintf(L"%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
