// lock_test.c - the keyboard lock (lock_hotkey, [modules] lock) through input.c's own key handling, without a hook:
// keys are handed to handle_key and nothing is sent to Windows (SendInput and the hooks are stubbed below).
//
//   mingw32-make lock-test          Exit code 0 = every check passed.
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
#define AIMON_LOCK_EVENT L"Local\\Aimon.KeyboardLocked.Test"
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
    UINT bit = vk == VK_LCONTROL ? KMOD_CTRL : vk == VK_LMENU ? KMOD_ALT : 0;
    BOOL eaten = handle_key(vk, down, 0, 0);
    // what GetAsyncKeyState says: the modifiers Windows got
    if (bit && down && !eaten) s_mods |= bit;
    if (bit && !down) s_mods &= ~bit;
    s_test_mods_on = TRUE;
    s_test_mods_value = s_mods | (s_owner[VK_LMENU] == OWN_ALT_HELD ? KMOD_ALT : 0);   // as current_mods adds it
    return eaten;
}

static void chord(UINT first, UINT second)
{
    key(first, TRUE); key(second, TRUE); key('L', TRUE);
    key('L', FALSE); key(second, FALSE); key(first, FALSE);
}

static void toggles(const WCHAR *what, UINT first, UINT second)
{
    chord(first, second);
    CHECK(input_is_locked(), what);
    HANDLE report = OpenEventW(SYNCHRONIZE, FALSE, AIMON_LOCK_EVENT);
    CHECK(report != NULL, L"lock visible to AI HQ");
    if (report) CloseHandle(report);
    CHECK(key('A', TRUE), L"a letter is ignored while locked");
    key('A', FALSE);
    chord(first, second);
    CHECK(!input_is_locked(), what);
    report = OpenEventW(SYNCHRONIZE, FALSE, AIMON_LOCK_EVENT);
    CHECK(report == NULL, L"unlock clears the report");
    if (report) CloseHandle(report);
}

int main(void)
{
    Hotkey l;
    config_set_defaults(&g_cfg);
    g_cfg.hide_pointer = 0;
    s_test_popup_on = TRUE;
    s_test_mods_on = TRUE;

    ZeroMemory(&l, sizeof(l));
    l.vk = 'L'; l.mods = KMOD_CTRL | KMOD_ALT;
    CHECK(g_cfg.module_lock == 1, L"the lock module is on by default");
    CHECK(g_cfg.lock_hotkey.vk == l.vk && g_cfg.lock_hotkey.mods == l.mods, L"the default key is Ctrl+Alt+L");

    toggles(L"Ctrl, Alt, L locks and unlocks", VK_LCONTROL, VK_LMENU);
    toggles(L"Alt, Ctrl, L locks and unlocks", VK_LMENU, VK_LCONTROL);
    s_test_popup_value = TRUE;      // a menu is open: Alt is withheld
    toggles(L"over a menu, Ctrl first", VK_LCONTROL, VK_LMENU);
    toggles(L"over a menu, Alt first", VK_LMENU, VK_LCONTROL);
    s_test_popup_value = FALSE;
    flag_set(&s_paused, TRUE);
    toggles(L"while Vim is paused", VK_LCONTROL, VK_LMENU);
    flag_set(&s_paused, FALSE);
    g_cfg.module_vim = 0; input_vim_apply();
    toggles(L"with the Vim module off", VK_LCONTROL, VK_LMENU);
    g_cfg.module_vim = 1; input_vim_apply();
    // Win+L: the lock screen takes the L release; WTS_SESSION_LOCK's reset must forget that L
    key('L', TRUE);
    reset_key_state();
    toggles(L"after the lock screen took an L release", VK_LCONTROL, VK_LMENU);
    g_cfg.module_lock = 0;
    chord(VK_LCONTROL, VK_LMENU);
    CHECK(!input_is_locked(), L"the module off: the key locks nothing");
    g_cfg.module_lock = 1;

    wprintf(L"%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
