// scrollstop_test.c - the scroll stream of input.c's movement thread, run for real: a scroll key's wheel starts with
// the press and stops when the key is let go (no coast), and a tap sends its notch at its running speed (no ease-out).
// SendInput is kept and the pet and the window under the pointer are stubs: nothing is sent to Windows.
//
//   mingw32-make scrollstop-test    Exit code 0 = every check passed. It measures time, so run it on an idle PC
//                                   (not in CI). The limits sit between the stream's own times and those of the
//                                   coast and ease-out of 2026-12-25 (HISTORY, section 6): see each check.
#define INPUT_TEST
#include "../common.h"

#ifndef MOUSEEVENTF_HWHEEL
#define MOUSEEVENTF_HWHEEL 0x01000
#endif
#define MAX_WHEEL 16384
typedef struct { LONGLONG qpc; int delta; } Wheel;
static Wheel g_wheel[MAX_WHEEL];            // every wheel event the movement thread sent
static volatile LONG g_nwheel;
static LARGE_INTEGER g_freq;

static UINT WINAPI keep_input(UINT n, LPINPUT in, int size)
{
    LARGE_INTEGER now;
    UINT i;

    (void)size;
    QueryPerformanceCounter(&now);
    for (i = 0; i < n; ++i) {
        LONG k = g_nwheel;                  // one writer: the movement thread
        if (in[i].type != INPUT_MOUSE || !(in[i].mi.dwFlags & (MOUSEEVENTF_WHEEL | MOUSEEVENTF_HWHEEL)) ||
            k >= MAX_WHEEL)
            continue;
        g_wheel[k].qpc = now.QuadPart;
        g_wheel[k].delta = (int)(LONG)in[i].mi.mouseData;
        InterlockedExchange(&g_nwheel, k + 1);
    }
    return n;
}
static HWND test_scroll_window(POINT pt, BOOL *over_pet) { (void)pt; if (over_pet) *over_pet = FALSE; return NULL; }
static void test_passthrough(POINT at) { (void)at; }

#define SendInput keep_input
#define uia_scroll_window test_scroll_window
#define secretary_wheel_passthrough test_passthrough
#define AIMON_LOCK_EVENT L"Local\\Aimon.KeyboardLocked.ScrollStopTest"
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
#define CHECK(c, what) do { ++g_checks; if (!(c)) { ++g_fail; printf("FAIL: %s\n", what); } } while (0)

static double ms_between(LONGLONG from, LONGLONG to)
{
    return (double)(to - from) * 1000.0 / (double)g_freq.QuadPart;
}

// What one press sent: how many events, their sum, the largest one, and when the first and the last went out,
// counted from the press and from the release.
typedef struct { int n, sum, biggest; double first_ms, last_ms, after_up_ms; } Run;

// Press the key, hold it hold_ms (0 = let go at once, a tap), then wait until the stream has ended.
static Run run(const char *name, int act, DWORD hold_ms)
{
    Run r = { 0, 0, 0, -1.0, -1.0, -1.0 };
    LARGE_INTEGER down, up;
    LONG i, n;

    InterlockedExchange(&g_nwheel, 0);
    QueryPerformanceCounter(&down);
    scroll_press(act, FALSE, FALSE);
    if (hold_ms)
        Sleep(hold_ms);
    scroll_release(act);
    QueryPerformanceCounter(&up);
    Sleep(700);
    n = InterlockedCompareExchange(&g_nwheel, 0, 0);
    for (i = 0; i < n; ++i) {
        int size = abs(g_wheel[i].delta);

        r.sum += g_wheel[i].delta;
        if (size > r.biggest)
            r.biggest = size;
        r.last_ms = ms_between(down.QuadPart, g_wheel[i].qpc);
        r.after_up_ms = ms_between(up.QuadPart, g_wheel[i].qpc);
        if (i == 0)
            r.first_ms = r.last_ms;
    }
    r.n = (int)n;
    printf("%-34s %4d events, %6d units, first %5.1f ms after the press, last %6.1f ms after it, "
           "%6.1f ms after the release\n", name, r.n, r.sum, r.first_ms, r.last_ms, r.after_up_ms);
    return r;
}

int main(void)
{
    Run r;

    QueryPerformanceFrequency(&g_freq);
    config_set_defaults(&g_cfg);
    g_cfg.log = 0;
    s_move_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    start_movement_thread();
    CHECK(s_move_event && s_move_thread, "the movement thread runs");
    Sleep(50);

    // Small steps once per display frame (smooth_scroll = 1, the default).
    g_cfg.smooth_scroll = 1;
    r = run("held j, 400 ms", ACT_SCROLL_DOWN, 400);
    CHECK(r.n > 0 && r.sum < 0, "held j: the wheel goes down");
    CHECK(r.first_ms >= 0.0 && r.first_ms <= 50.0, "held j: the first wheel within 50 ms of the press");
    // The stream ends with the key; what one frame had gathered goes out on the next (17 ms at 60 Hz). The coast
    // kept sending for about 200 ms.
    CHECK(r.after_up_ms <= 70.0, "held j: nothing later than 70 ms after the key is up (no coast)");

    r = run("held k, 400 ms", ACT_SCROLL_UP, 400);
    CHECK(r.n > 0 && r.sum > 0, "held k: the wheel goes up");
    CHECK(r.after_up_ms <= 70.0, "held k: nothing later than 70 ms after the key is up (no coast)");

    // A tap's notch at the base speed of 10 notches a second takes 100 ms, and up to a frame more to go out. Eased
    // out it took 200 ms.
    r = run("tap j", ACT_SCROLL_DOWN, 0);
    CHECK(r.sum == -120, "tap j: exactly one notch down");
    CHECK(r.first_ms >= 0.0 && r.first_ms <= 50.0, "tap j: the first wheel within 50 ms of the press");
    CHECK(r.last_ms <= 150.0, "tap j: the notch is out within 150 ms (no ease-out)");

    r = run("tap k", ACT_SCROLL_UP, 0);
    CHECK(r.sum == 120, "tap k: exactly one notch up");
    CHECK(r.last_ms <= 150.0, "tap k: the notch is out within 150 ms (no ease-out)");

    r = run("tap d", ACT_FAST_DOWN, 0);
    CHECK(r.sum == -120 * g_cfg.fast_scroll_lines, "tap d: exactly its lines down");

    r = run("held d, 300 ms", ACT_FAST_DOWN, 300);
    CHECK(r.n > 0 && r.sum < 0, "held d: the wheel goes down");
    CHECK(r.after_up_ms <= 70.0, "held d: nothing later than 70 ms after the key is up (no coast)");

    // Whole notches only (smooth_scroll = 0): the first one goes out with the press.
    g_cfg.smooth_scroll = 0;
    r = run("whole notches: tap j", ACT_SCROLL_DOWN, 0);
    CHECK(r.n == 1 && r.sum == -120, "whole notches, tap j: one event of one notch");
    CHECK(r.first_ms >= 0.0 && r.first_ms <= 50.0, "whole notches, tap j: within 50 ms of the press");

    r = run("whole notches: held j, 400 ms", ACT_SCROLL_DOWN, 400);
    CHECK(r.n > 1 && r.biggest == 120 && r.sum == -120 * r.n, "whole notches, held j: every event is one notch");
    CHECK(r.after_up_ms <= 70.0, "whole notches, held j: nothing later than 70 ms after the key is up");

    stop_movement_thread();
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
