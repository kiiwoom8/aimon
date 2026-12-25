// keyhold_input_test.c - the keys held for the focus answer (keyhold.h) through input.c's own key handling, without a
// hook: keys are handed to handle_key, the focus answer, the front window and SendInput are stubs, nothing is sent
// to Windows.
//
//   mingw32-make keyhold-test    Exit code 0 = every check passed.
#define INPUT_TEST
#include "../common.h"

static int g_kind, g_pending, g_changed;    // what UI Automation would answer
static LONG g_settles;
static HWND g_front;
static INPUT g_sent[64];                    // what was typed again
static int g_nsent;

static int test_focus_state(void) { return g_kind; }
static int test_focus_wait(DWORD ms) { (void)ms; return g_kind; }
static BOOL test_focus_pending(DWORD ms) { (void)ms; return g_pending != 0; }
static LONG test_focus_settles(void) { return g_settles; }
static void test_focus_changed(DWORD ms) { (void)ms; ++g_changed; }
static LONG test_leave_hold(DWORD ms) { (void)ms; return 0; }
static void test_leave_nothing(void) {}
static HWND WINAPI test_foreground(void) { return g_front; }

static UINT WINAPI keep_input(UINT n, LPINPUT in, int size)
{
    UINT i;
    (void)size;
    for (i = 0; i < n; ++i)
        if (in[i].type == INPUT_KEYBOARD && in[i].ki.wVk != 0xE8 && g_nsent < 64)
            g_sent[g_nsent++] = in[i];
    return n;
}
static HHOOK WINAPI no_hook(int id, HOOKPROC fn, HINSTANCE h, DWORD t) { (void)id; (void)fn; (void)h; (void)t; return NULL; }
static UINT g_timer_ms;      // the limit the last timer was set for
static UINT_PTR WINAPI no_timer(HWND h, UINT_PTR id, UINT ms, TIMERPROC fn) { (void)h; (void)id; (void)fn; g_timer_ms = ms; return 1; }
static BOOL WINAPI no_kill(HWND h, UINT_PTR id) { (void)h; (void)id; return TRUE; }
static BOOL WINAPI no_spi(UINT a, UINT b, PVOID c, UINT d) { (void)a; (void)b; (void)c; (void)d; return TRUE; }

#define uia_focus_state test_focus_state
#define uia_focus_wait test_focus_wait
#define uia_focus_pending test_focus_pending
#define uia_focus_settles test_focus_settles
#define uia_focus_changed test_focus_changed
#define uia_focus_leave_hold test_leave_hold
#define uia_focus_leave_down test_leave_nothing
#define uia_focus_leave_up test_leave_nothing
#define uia_focus_leave_cancel test_leave_nothing
#define GetForegroundWindow test_foreground
#define SendInput keep_input
#define SetWindowsHookExW no_hook
#define SetSystemCursor(c, id) ((void)(c), (void)(id), TRUE)
#define SystemParametersInfoW no_spi
#define SetTimer no_timer
#define KillTimer no_kill
#define AIMON_LOCK_EVENT L"Local\\Aimon.KeyboardLocked.KeyHoldTest"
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

static BOOL down(UINT vk) { return handle_key(vk, TRUE, 0, 30); }
static BOOL up(UINT vk) { return handle_key(vk, FALSE, LLKHF_UP, 30); }

// A fresh start: the focus is being asked for.
static void fresh(void)
{
    g_pending = 0;
    reset_key_state();
    flag_set(&s_capture, FALSE);
    s_test_popup_value = FALSE;
    g_kind = FOCUS_UNKNOWN;
    g_pending = 1;
    ++g_settles;
    g_front = (HWND)0x1001;
    g_nsent = 0;
    g_changed = 0;
}

static void answer(int kind)
{
    g_kind = kind;
    g_pending = 0;
    ++g_settles;
    keys_answer(FALSE);
}

// What was typed, as "j+ j- k+".
static BOOL typed(const char *want)
{
    char got[256];
    int i, n = 0;

    got[0] = 0;
    for (i = 0; i < g_nsent; ++i)
        n += snprintf(got + n, sizeof(got) - (size_t)n, "%s%c%c", i ? " " : "", (char)(g_sent[i].ki.wVk | 0x20),
                      g_sent[i].ki.dwFlags & KEYEVENTF_KEYUP ? '-' : '+');
    if (strcmp(got, want))
        printf("  typed \"%s\", wanted \"%s\"\n", got, want);
    return !strcmp(got, want);
}

static LONG gen(int act) { return s_scroll_gen[act - ACT_SCROLL_UP]; }
static LONG taps(int act) { return s_scroll_taps[act - ACT_SCROLL_UP]; }
static BOOL scrolling(int act) { return (s_scroll_flags & (1 << (act - ACT_SCROLL_UP))) != 0; }

// bare_hold_ms as read from a settings file next to this test (sync off: no shared file is touched).
static int parsed_hold(const char *value)
{
    static Config c;
    BOOL created = FALSE;
    FILE *f = _wfopen(config_path(), L"wb");
    int ms = -1;

    if (!f)
        return ms;
    fprintf(f, "[secretary]\r\nsync_folder = off\r\n[mouse]\r\nbare_hold_ms = %s\r\n", value);
    fclose(f);
    if (config_load(&c, &created) && !created)
        ms = c.bare_hold_ms;
    DeleteFileW(config_path());
    return ms;
}

int main(void)
{
    LONG before;
    int act_j, act_d, i;
    MSLLHOOKSTRUCT click;

    config_set_defaults(&g_cfg);
    g_cfg.log = 0;
    g_cfg.bare_keys = 1;
    s_test_mods_on = TRUE;
    s_test_mods_value = 0;
    s_test_popup_on = TRUE;
    act_j = alt_key_action('J');
    act_d = alt_key_action('D');
    CHECK(late_act(act_j) && late_act(act_d), L"j and d scroll");

    fresh();
    before = gen(act_j);
    CHECK(down('J') && up('J') && !g_nsent, L"asked: j is kept from the app");
    answer(FOCUS_OTHER);
    CHECK(!g_nsent && gen(act_j) == before + 1 && taps(act_j) == 1 && !scrolling(act_j),
          L"no text field: it scrolls one tap, nothing is typed");

    fresh();
    down('D'); up('D'); down('D'); up('D'); down('D');
    CHECK(down('D'), L"a repeat of a held key is swallowed");
    answer(FOCUS_OTHER);
    CHECK(taps(act_d) == 3 && scrolling(act_d) && !g_nsent, L"d d d: three notches, still down");
    CHECK(up('D') && !scrolling(act_d), L"its release stops the scroll and never reaches the app");

    fresh();
    CHECK(down('D') && down('J') && up('D') && down('K') && up('J') && down('U') && up('K'), L"d j k u are kept");
    answer(FOCUS_TEXT);
    CHECK(typed("d+ j+ d- k+ j- u+ k-"), L"a text field: typed in the order pressed");
    CHECK(!up('U'), L"the key still down: its release reaches the app");

    fresh();
    down('J'); up('J');
    CHECK(!down('A') && typed("j+ j-"), L"another key: the held ones go first, then it passes");

    fresh();
    down('J');
    CHECK(!down(VK_LSHIFT) && typed("j+"), L"a modifier: the held key goes first");
    CHECK(!up('J') && !up(VK_LSHIFT), L"... and the releases pass");

    fresh();
    down('J'); up('J');
    keys_answer(TRUE);
    CHECK(typed("j+ j-") && s_late.vk == 'J', L"the time limit: typed, and it may still scroll late");
    CHECK(!down('J') && !up('J') && g_nsent == 2, L"... and nothing more is held there");
    ++g_settles;
    CHECK(down('J') && up('J'), L"... until an answer settles");

    fresh();
    down('J'); up('J');
    ZeroMemory(&click, sizeof(click));
    mouse_proc(HC_ACTION, WM_LBUTTONDOWN, (LPARAM)&click);
    CHECK(typed("j+ j-") && !s_late.vk, L"a click: typed, no late scroll");
    CHECK(down('J'), L"... and the next key is held again");

    fresh();
    down('J'); up('J');
    CHECK(!handle_key('Z', TRUE, LLKHF_INJECTED, 0) && typed("j+ j-"), L"another program types: held keys first");

    fresh();
    down('J'); up('J');
    g_front = (HWND)0x1002;
    answer(FOCUS_OTHER);
    CHECK(typed("j+ j-"), L"another window has the focus: typed");

    fresh();
    down('J'); up('J');
    s_test_popup_value = TRUE;
    answer(FOCUS_OTHER);
    CHECK(typed("j+ j-"), L"a menu came: typed");

    fresh();
    down('J'); up('J');
    answer(FOCUS_UNKNOWN);
    CHECK(typed("j+ j-"), L"the app never says: typed");

    fresh();
    down('J'); up('J');
    keys_answer(FALSE);
    CHECK(!g_nsent && s_keys.n == 2, L"still asked: still held");
    reset_key_state();
    CHECK(typed("j+ j-"), L"lock, sleep, quit: typed");

    fresh();
    for (i = 0; i < KH_PRESSES; ++i) {
        down('J');
        up('J');
    }
    CHECK(!g_nsent, L"eight presses are held");
    CHECK(down('J') && g_nsent == 2 * KH_PRESSES, L"a ninth types them first, then waits itself");

    fresh();
    down('F'); up('F');
    answer(FOCUS_OTHER);
    CHECK(flag_get(&s_capture) && !g_nsent, L"f opens the hints");

    fresh();
    down('J'); up('J');
    flag_set(&s_capture, TRUE);     // hints opened from the tray while j waited
    CHECK(down('K') && typed("j+ j-") && !s_keys.n, L"hints came: the held key is typed, the next is a hint letter");

    fresh();
    down('F'); up('F');
    CHECK(down('J') && typed("f+ f-") && !flag_get(&s_capture), L"f then j: nothing waits behind the hint key");
    answer(FOCUS_OTHER);
    CHECK(!flag_get(&s_capture) && scrolling(act_j), L"... f was typed, j scrolls");
    up('J');

    fresh();
    down('J'); up('J');
    CHECK(down('F') && typed("j+ j-"), L"j then f: j is typed, f waits alone");
    answer(FOCUS_OTHER);
    CHECK(flag_get(&s_capture) && g_nsent == 2, L"... and opens the hints");

    fresh();
    down('F'); up('F');
    for (i = 0; i < 2; ++i) {       // behind the hint key all the same: the keys after it are hint letters
        kh_push(&s_keys, 'J', 30, 0, 0, GetTickCount(), s_keys.focus);
        kh_push(&s_keys, 'J', 30, 0, 1, GetTickCount(), s_keys.focus);
    }
    before = taps(act_j);
    answer(FOCUS_OTHER);
    CHECK(flag_get(&s_capture) && !g_nsent && taps(act_j) == before,
          L"hints opened mid-queue: no key scrolls, no scroll count left behind");

    fresh();
    g_pending = 0;
    CHECK(!down('J') && !up('J') && !g_nsent, L"an app that never says: nothing is held");

    fresh();
    g_cfg.bare_hold_ms = 0;
    CHECK(!down('J') && !up('J') && !g_nsent && !s_keys.n, L"bare_hold_ms = 0: nothing is held");

    fresh();
    g_cfg.bare_hold_ms = 400;
    g_timer_ms = 0;
    CHECK(down('J') && up('J') && g_timer_ms == 400, L"a set value: its time limit");
    Sleep(300);
    keys_answer(FALSE);
    CHECK(!g_nsent && s_keys.n == 2, L"... still held past the default 250 ms");
    Sleep(150);
    keys_answer(FALSE);
    CHECK(typed("j+ j-"), L"... and typed once it ran out");

    fresh();
    down('J'); up('J');
    g_cfg.bare_hold_ms = 0;      // the settings changed while a key waited
    CHECK(!down('K') && typed("j+ j-"), L"switched off meanwhile: typed, the next key passes");
    g_cfg.bare_hold_ms = KH_MS;

    {
        static const struct { const char *ini; int ms; } rows[] = {
            { "0", 0 }, { "400", 400 }, { "1", 50 }, { "49", 50 }, { "9999", 500 }, { "x", KH_MS } };
        for (i = 0; i < (int)(sizeof(rows) / sizeof(rows[0])); ++i)
            CHECK(parsed_hold(rows[i].ini) == rows[i].ms, L"vim.ini bare_hold_ms: 0 or 50..500");
    }

    printf("keyhold_input_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
