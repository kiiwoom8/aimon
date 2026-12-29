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

// WM_APP_STATE_CHANGED is what makes the UI thread draw or drop the lock card: how many are waiting, taken.
static int state_posts(void)
{
    MSG msg;
    int n = 0;
    while (PeekMessageW(&msg, g_main_wnd, WM_APP_STATE_CHANGED, WM_APP_STATE_CHANGED, PM_REMOVE))
        ++n;
    return n;
}

static LONG lock_now(void)
{
    state_posts();
    input_set_locked(TRUE);
    return input_lock_gen();
}

// A new lock by any path: a number, a watch, and the UI thread told.
static void locked_right(const WCHAR *what)
{
    CHECK(input_is_locked() && input_lock_gen() != 0 && s_lock_timer != 0 && state_posts() > 0, what);
}

static void unlocked_right(const WCHAR *what)
{
    CHECK(!input_is_locked() && input_lock_gen() == 0 && s_lock_timer == 0 && state_posts() > 0, what);
}

// Every way in and out tells the UI, so no lock is without its card and no card outlives its lock.
static void paths(void)
{
    LONG gen;

    state_posts();
    chord(VK_LCONTROL, VK_LMENU);
    locked_right(L"hotkey lock: numbered, watched, posted");
    chord(VK_LCONTROL, VK_LMENU);
    unlocked_right(L"hotkey unlock: watch stopped, posted");

    input_set_locked(TRUE);   // the tray and 아이몬 menu
    locked_right(L"menu lock: numbered, watched, posted");
    input_set_locked(FALSE);
    unlocked_right(L"menu unlock");

    input_set_locked(TRUE);
    state_posts();
    g_cfg.module_lock = 0;
    input_vim_apply();
    unlocked_right(L"turning the lock module off unlocks and posts");
    input_set_locked(TRUE);
    CHECK(!input_is_locked() && !input_lock_gen() && !s_lock_timer, L"module off: the menu locks nothing");
    g_cfg.module_lock = 1;

    flag_set(&s_paused, TRUE);
    chord(VK_LCONTROL, VK_LMENU);
    locked_right(L"locked while Vim is paused");
    chord(VK_LCONTROL, VK_LMENU);
    flag_set(&s_paused, FALSE);
    g_cfg.module_vim = 0; input_vim_apply();
    state_posts();
    chord(VK_LCONTROL, VK_LMENU);
    locked_right(L"locked with the Vim module off");
    chord(VK_LCONTROL, VK_LMENU);
    g_cfg.module_vim = 1; input_vim_apply();

    gen = lock_now();
    input_set_locked(TRUE);
    CHECK(input_lock_gen() == gen, L"locking a locked keyboard keeps its number");
    input_set_locked(FALSE);
}

// The handshake and the 2 s watch: no card, no lock.
static void watchdog(void)
{
    LONG old, gen;
    DWORD t;

    old = lock_now();
    t = s_lock_seen;
    lock_watch(t + 250);
    CHECK(input_is_locked() && state_posts() > 0, L"no card yet: still locked, the UI asked again");
    lock_watch(t + 1999);
    CHECK(input_is_locked(), L"1999 ms without a card: still locked");
    CHECK(!input_lock_gave_up(), L"not given up before 2 s");
    state_posts();
    lock_watch(t + 2000);
    unlocked_right(L"2000 ms without a card: unlocked and posted");
    CHECK(input_lock_gave_up(), L"gave up is reported");
    CHECK(!input_lock_gave_up(), L"and only once");

    gen = lock_now();
    CHECK(gen && gen != old, L"each lock has its own number");
    t = s_lock_seen;
    input_lock_shown(old, TRUE);
    input_lock_shown(0, TRUE);
    lock_watch(t + 2000);
    CHECK(!input_is_locked(), L"an earlier lock's card (or number 0) does not count");
    input_lock_gave_up();

    gen = lock_now();
    t = s_lock_seen;
    input_lock_shown(gen, TRUE);
    state_posts();
    lock_watch(t + 250);
    lock_watch(t + 60000);
    CHECK(input_is_locked(), L"with its card up the keyboard stays locked");
    CHECK(state_posts() == 0, L"with its card up the watch asks for nothing");
    input_lock_shown(old, FALSE);
    lock_watch(t + 70000);
    CHECK(input_is_locked(), L"an old lock's failure does not drop this card");
    input_lock_shown(gen, FALSE);
    lock_watch(t + 70250);
    CHECK(input_is_locked(), L"the card lost: not at once");
    lock_watch(t + 71999);
    CHECK(input_is_locked(), L"the card lost: 1999 ms after it was last seen");
    lock_watch(t + 72000);
    CHECK(!input_is_locked() && input_lock_gave_up(), L"the card lost for 2 s: unlocked, said");

    gen = lock_now();
    t = s_lock_seen;
    lock_watch(t + 1500);
    input_lock_shown(gen, TRUE);
    lock_watch(t + 1750);
    CHECK(input_is_locked(), L"a late card still counts");
    input_set_locked(FALSE);

    // A locked or disconnected Windows session shows no window: its time does not count.
    lock_now();
    t = s_lock_seen;
    InterlockedExchange(&s_session_away, 1);
    lock_watch(t + 100000);
    CHECK(input_is_locked(), L"session away: the watch waits");
    InterlockedExchange(&s_session_away, 0);
    lock_watch(t + 101999);
    CHECK(input_is_locked(), L"back: 2 s start again");
    lock_watch(t + 102000);
    CHECK(!input_is_locked() && input_lock_gave_up(), L"back and still no card: unlocked");

    lock_now();
    s_lock_seen = 0xFFFFFF00u;   // GetTickCount wraps every 49 days
    lock_watch(0xFFFFFF00u + 1999);
    CHECK(input_is_locked(), L"tick wrap: not early");
    lock_watch(0xFFFFFF00u + 2000);
    CHECK(!input_is_locked(), L"tick wrap: not late");

    lock_now();
    CHECK(!input_lock_gave_up(), L"a new lock forgets the last one's giving up");
    input_set_locked(FALSE);
    lock_watch(GetTickCount() + 5000);
    CHECK(!input_is_locked() && !input_lock_gave_up(), L"the watch after an unlock does nothing");
}

// A key pressed while locked asks the UI for the lock card's pulse, not for every key, `notices` off too.
static int key_notices(void)
{
    MSG msg;
    int n = 0;
    while (PeekMessageW(&msg, g_main_wnd, WM_APP_NOTICE, WM_APP_NOTICE, PM_REMOVE))
        if (msg.wParam == NOTICE_LOCKED_KEY)
            ++n;
    return n;
}

static void locked_key(void)
{
    int notices;

    for (notices = 1; notices >= 0; notices--) {
        g_cfg.notices = notices;
        lock_now();
        s_lock_told = 0;
        key_notices();
        key('A', TRUE); key('A', FALSE);
        key('S', TRUE); key('S', FALSE);
        CHECK(key_notices() == 1, L"keys pressed while locked: one pulse for a burst");
        s_lock_told = GetTickCount() - 600;
        key('D', TRUE); key('D', FALSE);
        CHECK(key_notices() == 1, L"and again 600 ms later");
        input_set_locked(FALSE);
    }
    g_cfg.notices = 1;
}

int main(void)
{
    Hotkey l;
    config_set_defaults(&g_cfg);
    g_cfg.hide_pointer = 0;
    g_main_wnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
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

    paths();
    watchdog();
    locked_key();
    // Waking with no card yet: no timer ran while asleep, so the 2 s start at the wake.
    lock_now();
    InterlockedExchange(&s_lock_ack, 0);
    s_lock_seen = GetTickCount() - 60000;
    resume_input();
    lock_watch(GetTickCount());
    CHECK(input_is_locked(), L"waking from sleep gives the card its 2 s again");
    lock_watch(s_lock_seen + LOCK_CARD_MS);
    CHECK(!input_is_locked() && input_lock_gave_up(), L"and unlocks when none comes after the wake");
    lock_now();
    cleanup_input();   // quitting ends the lock and its watch
    CHECK(!input_is_locked() && !input_lock_gen() && !s_lock_timer, L"quit ends the lock");

    wprintf(L"%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
