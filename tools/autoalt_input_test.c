// autoalt_input_test.c - auto Alt ([mouse] auto_alt, autoalt.h) through input.c's own key handling, without a hook: keys
// are handed to handle_key; the focus answer, the front window and SendInput are stubs, nothing is sent to Windows.
//
//   mingw32-make autoalt-test    Exit code 0 = every check passed.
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

static DWORD g_tick = 1000000;
static DWORD WINAPI test_tick(void) { return g_tick; }
static BOOL g_settled, g_has;
static int g_forced;
static BOOL test_settled(void) { return g_settled; }
static BOOL test_has(HWND r) { (void)r; return g_has; }
static void test_force(DWORD ms) { (void)ms; ++g_forced; }
static const WCHAR *g_title = L"tab one";
static int WINAPI test_title(HWND h, LPWSTR b, int n) { (void)h; lstrcpynW(b, g_title, n); return lstrlenW(b); }
static HWND WINAPI test_ancestor(HWND h, UINT f) { (void)f; return h; }
static DWORD WINAPI test_pid(HWND h, LPDWORD p) { (void)h; if (p) *p = 4; return 5; }
static LONG g_cur = 100;    // the pointer, on both axes
static BOOL WINAPI test_cursor(LPPOINT p) { p->x = p->y = g_cur; return TRUE; }
static BOOL WINAPI test_rect(HWND h, LPRECT r) { (void)h; SetRect(r, 0, 0, 500, 500); return TRUE; }
#define GetTickCount test_tick
#define uia_focus_settled_unknown test_settled
#define uia_scroll_has_vertical test_has
#define uia_focus_changed_force test_force
#define GetWindowTextW test_title
#define GetAncestor test_ancestor
#define GetWindowThreadProcessId test_pid
#define GetCursorPos test_cursor
#define GetWindowRect test_rect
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
#define AIMON_LOCK_EVENT L"Local\\Aimon.KeyboardLocked.AutoAltTest"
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
#define CHECK(c, what) do { ++g_checks; if (!(c)) { ++g_fail; wprintf(L"FAIL %d: %ls\n", __LINE__, what); } } while (0)
static BOOL down(UINT vk) { return handle_key(vk, TRUE, 0, 30); }
static BOOL up(UINT vk) { return handle_key(vk, FALSE, LLKHF_UP, 30); }
static LONG gen(int act) { return s_scroll_gen[act - ACT_SCROLL_UP]; }
static BOOL scrolling(int act) { return (s_scroll_flags & (1 << (act - ACT_SCROLL_UP))) != 0; }
static void mods(UINT m) { s_test_mods_on = TRUE; s_test_mods_value = m; }
static BOOL tap(UINT vk) { BOOL a = down(vk); BOOL b = up(vk); CHECK(a == b, L"press and release agree"); g_tick += 50; return a; }
static void fresh(void)
{
    reset_key_state(); aa_reset(&s_aa); mods(0);
    g_kind = FOCUS_UNKNOWN; g_pending = 0; g_settled = TRUE; g_has = TRUE; g_title = L"tab one";
    g_front = (HWND)0x1001; g_cur = 100; g_nsent = 0; g_forced = 0; s_scroll_flags = 0; s_scroll_jump = 0; g_tick += 100000;
}
static void later(void) { g_tick += 900; }

int main(void)
{
    BOOL created = FALSE; static Config c; LONG a, b;
    setvbuf(stdout, NULL, _IONBF, 0);
    ZeroMemory(&g_cfg, sizeof(g_cfg));
    {
        FILE *f = _wfopen(config_path(), L"wb");
        fprintf(f, "[secretary]\r\nsync_folder = off\r\n");
        fclose(f);
        if (!config_load(&c, &created)) return 2;
        DeleteFileW(config_path());
    }
    g_cfg = c;
    g_cfg.log = 0; g_cfg.hold_unfocus = 0; g_cfg.bare_keys = 1;
    CHECK(g_cfg.auto_alt == 1, L"auto_alt on by default");

    /* T2 press */
    fresh();
    a = gen(ACT_SCROLL_DOWN);
    CHECK(!tap('J'), L"first j types"); later();
    CHECK(tap('J'), L"second j later scrolls");
    CHECK(gen(ACT_SCROLL_DOWN) == a + 1, L"one scroll");
    CHECK(tap('K'), L"k too, latched");
    CHECK(tap('D') && tap('U'), L"d u too");
    b = gen(ACT_FAST_UP);
    CHECK(tap('G') && tap('G'), L"g g acts");
    CHECK(gen(ACT_FAST_UP) == b + 2 || gen(ACT_FAST_UP) == b + 1, L"g g jumps");
    mods(KMOD_SHIFT); b = gen(ACT_FAST_DOWN);
    CHECK(tap('G'), L"Shift+g acts"); CHECK(gen(ACT_FAST_DOWN) == b + 1, L"bottom");
    CHECK(!tap('J'), L"Shift+j types"); mods(0);
    CHECK(!tap('J'), L"and forgot the spot");

    fresh();
    CHECK(!tap('J'), L"j"); CHECK(!tap('J'), L"fast second j types");

    fresh();
    CHECK(!tap('J'), L"j"); later(); CHECK(!tap('X'), L"x"); CHECK(!tap('J'), L"another key in between");

    fresh();
    CHECK(!tap('J'), L"j"); later(); CHECK(!tap('K'), L"k is not j again");

    fresh();
    CHECK(!tap('G'), L"g"); later(); CHECK(!tap('G'), L"g g never latches by repeating");

    fresh(); g_has = FALSE;
    CHECK(!tap('J'), L"j"); later(); CHECK(!tap('J'), L"nothing to scroll: types");

    fresh();
    CHECK(!tap('J'), L"j"); later(); g_title = L"tab two"; CHECK(!tap('J'), L"another tab between");

    fresh();
    CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    g_title = L"tab two"; CHECK(!tap('J'), L"other tab not latched");
    g_title = L"tab one"; CHECK(tap('J'), L"back: still latched");

    fresh();
    CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    { POINT p = { 900, 900 }; aa_clicked(p); } CHECK(tap('J'), L"click outside keeps it");
    { POINT p = { 10, 10 }; aa_clicked(p); } CHECK(!tap('J'), L"click inside forgets");

    fresh(); g_settled = FALSE;
    CHECK(!tap('J'), L"j"); later(); CHECK(!tap('J'), L"not settled unknown: types");

    /* T2 hold */
    fresh();
    CHECK(!down('J'), L"j down types"); g_tick += 100;
    CHECK(!down('J'), L"early repeat types"); g_tick += 500;
    CHECK(down('J'), L"held: scrolls"); CHECK(scrolling(ACT_SCROLL_DOWN), L"stream on");
    CHECK(down('J'), L"further repeats swallowed");
    CHECK(!up('J'), L"release reaches the app"); CHECK(!scrolling(ACT_SCROLL_DOWN), L"stream off");
    CHECK(tap('K'), L"and latched");

    /* T1 */
    fresh(); mods(KMOD_ALT);
    tap('J'); mods(0);
    CHECK(tap('J'), L"after Alt+j, j scrolls");
    fresh(); g_has = FALSE; mods(KMOD_ALT);
    tap('J'); mods(0); g_has = TRUE;
    CHECK(!tap('J'), L"Alt+j with nothing to scroll does not latch");

    /* T3 forced */
    fresh();
    CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    CHECK((s_scroll_watch & 2) && !(s_scroll_force & 2), L"watched");
    aa_probed((unsigned)s_aa_gen, AA_PR_STILL, 0); later(); tap('J');
    aa_probed((unsigned)s_aa_gen, AA_PR_STILL, 0); tap('J');
    CHECK((s_scroll_force & 2) && !(s_scroll_watch & 2), L"two still: forced");
    mods(KMOD_ALT); tap('J'); mods(0);
    CHECK(!(s_scroll_force & 2) && !(s_scroll_watch & 2), L"Alt press is plain");

    /* held keys, answered unknown */
    fresh();
    CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    g_settled = FALSE; g_pending = 1; ++g_settles; g_nsent = 0;
    a = gen(ACT_SCROLL_DOWN);
    CHECK(tap('J'), L"held while asked");
    g_pending = 0; g_settled = TRUE; ++g_settles; keys_answer(FALSE);
    CHECK(gen(ACT_SCROLL_DOWN) == a + 1 && g_nsent == 0, L"latched spot: held j scrolls, nothing typed");
    fresh(); g_settled = FALSE; g_pending = 1; ++g_settles;
    a = gen(ACT_SCROLL_DOWN);
    CHECK(tap('J'), L"held"); g_pending = 0; g_settled = TRUE; ++g_settles; keys_answer(FALSE);
    CHECK(gen(ACT_SCROLL_DOWN) == a && g_nsent == 2, L"other spot: typed");
    later(); CHECK(tap('J'), L"and counted: the next one scrolls");

    /* auto_alt off */
    fresh(); g_cfg.auto_alt = 0;
    CHECK(!tap('J'), L"j"); later(); CHECK(!tap('J'), L"off: types"); g_cfg.auto_alt = 1;

    /* Shift+g while asked */
    fresh(); g_settled = FALSE; g_pending = 1; ++g_settles; mods(KMOD_SHIFT);
    b = gen(ACT_FAST_DOWN); tap('G');
    CHECK(s_defer_act == DEFER_BOTTOM, L"deferred"); g_kind = FOCUS_OTHER; g_pending = 0; tap_answer();
    CHECK(gen(ACT_FAST_DOWN) == b + 1, L"Shift+g late jump");

    /* tab keys ask at once */
    fresh(); mods(KMOD_CTRL); tap(VK_TAB); CHECK(g_forced == 1, L"Ctrl+Tab asks at once"); tap('T'); CHECK(g_forced == 1, L"Ctrl+T does not");


    /* a fast dd or two vowels stay typed */
    fresh();
    CHECK(!tap('D'), L"d types"); CHECK(!tap('D'), L"fast dd types"); CHECK(!tap('D'), L"a third fast d types");

    /* typing, a click or a text field evicts the spot: the 5 min memory does not bring it back */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    CHECK(!tap('A'), L"a types"); later(); CHECK(!tap('J'), L"typed there: forgotten");
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    CHECK(!tap(VK_RETURN), L"Enter"); later(); CHECK(!tap('J'), L"Enter forgets");
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    { POINT p = { 10, 10 }; aa_clicked(p); } later(); CHECK(!tap('J'), L"click forgets");
    later(); CHECK(tap('J'), L"and it is learnt anew from there");

    /* Ctrl+T then typing: the new tab has another title and nothing latched */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    mods(KMOD_CTRL); tap('T'); mods(0); CHECK(g_forced == 0, L"Ctrl+T keeps the long wait");
    g_title = L"new tab"; CHECK(!tap('J'), L"Ctrl+T then j types");
    g_title = L"new tab"; CHECK(!tap('K'), L"and k");

    /* Ctrl+T while the answer is still out, same title: the key waits or types, it does not scroll */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    mods(KMOD_CTRL); tap('T'); mods(0); g_settled = FALSE; a = gen(ACT_SCROLL_DOWN);
    tap('J'); CHECK(gen(ACT_SCROLL_DOWN) == a, L"no scroll before the focus is known");

    /* a title change while a probe is out */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    { unsigned g1 = (unsigned)s_aa_gen; g_title = L"tab two";
      aa_probed(g1, AA_PR_STILL, 0); aa_probed(g1, AA_PR_STILL, 0); }
    g_title = L"tab one"; tap('J'); CHECK(!(s_scroll_force & 2), L"late probe after a title change does not force");

    /* a page at its bottom never forces */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    aa_probed((unsigned)s_aa_gen, AA_PR_EDGE, 0); tap('J');
    aa_probed((unsigned)s_aa_gen, AA_PR_EDGE, 0); tap('J');
    CHECK(!(s_scroll_force & 2), L"at the end: stays on the pointer's scroller");

    /* the verdict is about where the press was, not where the pointer has gone since; a forced g g is marked too */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    aa_probed((unsigned)s_aa_gen, AA_PR_STILL, 0); tap('J'); g_cur = 400;
    aa_probed((unsigned)s_aa_gen, AA_PR_STILL, 0); g_cur = 100;
    tap('J'); CHECK(s_scroll_force & 2, L"forced at the press point");
    tap('G'); tap('G'); CHECK(s_scroll_force & (1 << (ACT_FAST_UP - ACT_SCROLL_UP)), L"g g leaves the dead scroller");
    g_tick += AA_FORCE_TTL_MS + 1; tap('J');
    CHECK(!(s_scroll_force & 2) && (s_scroll_watch & 2), L"10 s later: watched again");

    /* a text field answer types again */
    fresh(); CHECK(!tap('J'), L"j"); later(); CHECK(tap('J'), L"latched");
    g_kind = FOCUS_TEXT; g_settled = FALSE; CHECK(!tap('J'), L"text field: types");

    /* Shift+g with Shift still held: UI Automation or the wait for Shift up, no wheel under Shift */
    fresh(); g_settled = FALSE; g_pending = 1; ++g_settles;
    CHECK(!down(VK_LSHIFT), L"Shift down"); mods(KMOD_SHIFT); tap('G');
    CHECK(s_defer_act == DEFER_BOTTOM, L"deferred with Shift held");
    s_end_shift = FALSE; g_kind = FOCUS_OTHER; g_pending = 0; g_nsent = 0; tap_answer();
    CHECK(s_end_shift && s_end_uia == END_UIA_ASK, L"asks UI Automation, the wheel waits for Shift up");
    CHECK(g_nsent == 0, L"no key sent while Shift is down");
    up(VK_LSHIFT); mods(0);

    wprintf(L"autoalt input: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
