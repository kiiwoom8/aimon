// touchpad.c - the touchpad off while vim mouse is active, by touchpad_off or touchpad_hotkey.
//
// Main/UI thread only. touchpad_off = 0 (the default since 2026-12-08: Kim, "set trackpad on as default for vim
// unlike the current") leaves the touchpad on; touchpad_hotkey (Alt+T) turns it off while vim mouse runs and, pressed
// again, on (touchpad_toggle, s_flip). With touchpad_off = 1 the precision touchpad is switched off while vim mouse
// runs and is not paused, and the hotkey turns it on instead. Whichever way it is off, pausing, locking the keyboard
// (lock_hotkey), quitting or a reload that changes touchpad_off switches it back on, and resuming or unlocking
// switches it off again. A reload that changes touchpad_off drops the flip, so the setting wins. Every press says
// what it did in a notice (notice.c), and a switch that cannot happen or did not take says so too.
// While the hotkey has it on, the pointer shows too (hide_pointer waits:
// touchpad_shows_pointer), and once it reads on a zero mouse move clears
// Windows' own hiding of the pointer after touch or pen (CURSOR_SUPPRESSED).
// While the hotkey has it off, touching it brings a notice that names the hotkey (the touchpad's raw reports, if
// Windows still sends them for a switched-off touchpad; nothing otherwise).
//
// Reading the state: SystemParametersInfo(SPI_GETTOUCHPADPARAMETERS)
// (Windows 11 24H2 and later). Writing it: SPI_SETTOUCHPADPARAMETERS changes
// tap and the other options but ignores touchpadEnabled (measured on build
// 26300: the call succeeds and nothing changes), so the switch is
// Ctrl+Win+F24, the shortcut a laptop's touchpad key sends, which flips the
// same setting as the Settings app's toggle (and its registry value). It is
// a toggle, so we read the state first and press only when it differs, and
// read it again afterwards. The shortcut is injected only while no modifier
// is physically down (never mix injected modifiers with held ones; the
// hook's key state counts too, since the lock swallows the unlock chord's
// Ctrl and Alt before GetAsyncKeyState sees them), in one
// SendInput call so no real key lands inside it; our hook passes injected
// keys untouched. Where it cannot work (no precision touchpad, older
// Windows, an elevated window in front swallowing the keys) we log and give
// up until the next change.
//
// Waking from sleep (Modern Standby) can bring the touchpad back working
// although Windows still reads it as off: the device resets and the off
// setting is not sent to it again. So after a wake, an unlock or the
// display coming back on (input.c posts WM_APP_TOUCHPAD_WAKE), once the
// lock screen is gone, touchpad_wake switches it on and off again, which
// sends the setting anew; if it reads on, one press turns it off.
//
// The setting persists like the Settings toggle: if vim mouse is killed or
// Windows shuts down while it is off, it stays off until vim mouse runs and
// pauses or quits, or the user switches it on.

#include "common.h"

#ifndef SPI_GETTOUCHPADPARAMETERS
#define SPI_GETTOUCHPADPARAMETERS 0x00AE
#endif

// TOUCHPAD_PARAMETERS (version 1), declared by hand for older headers. The
// bitfields are spelled as words and masks so the layout cannot depend on
// the compiler: first word bit 0 touchpadPresent, bit 3 touchpadEnabled.
typedef struct {
    UINT versionNumber;
    UINT maxSupportedContacts;
    int  legacyTouchpadFeatures;
    UINT flags1;
    UINT flags2;
    int  sensitivityLevel;
    UINT cursorSpeed;
    UINT feedbackIntensity;
    UINT clickForceSensitivity;
    UINT rightClickZoneWidth;
    UINT rightClickZoneHeight;
} TouchpadParams;

#define TP_PRESENT 0x1u
#define TP_ENABLED 0x8u

#define TP_TIMER_MS     50     // modifiers and the result are checked this often
#define TP_CONFIRM_MS   600    // after a press, how long the state may take to flip
#define TP_WAIT_MAX_MS  15000  // how long we wait for the modifiers to be released
#define TP_PRESSES      2      // presses before giving up
#define TP_QUIT_WAIT_MS 2000   // at quit, the wait for the modifiers to be released
#define TP_WAKE_DELAY_MS 2000  // after a wake, how long the device gets to settle first
#define TP_RETRY_MS     30000  // after a give-up, how long before a later update tries again

enum { GOAL_NONE = 0, GOAL_OFF = 1, GOAL_ON = 2 };

static int      s_goal = GOAL_NONE;  // what we are bringing about (or brought about)
static BOOL     s_busy = FALSE;      // the timer runs until s_goal holds or we give up
static BOOL     s_ours = FALSE;      // the touchpad is off because touchpad_off is on (ours_set)
static UINT_PTR s_timer = 0;
static DWORD    s_start = 0;         // when the current goal was set
static DWORD    s_pressed = 0;       // when we last pressed the shortcut (0 = not yet)
static int      s_presses = 0;
static BOOL     s_unsupported_logged = FALSE;
static BOOL     s_resync = FALSE;    // after a wake: going on now, then off again
static UINT_PTR s_wake_timer = 0;
static BOOL     s_flip = FALSE;      // touchpad_hotkey pressed an odd number of times
static int      s_cfg_off = -1;      // touchpad_off when s_flip was last checked against it
static volatile LONG s_ptr_shown = 0; // the hotkey has the touchpad on: the pointer shows
static BOOL     s_gave_up = FALSE;   // the last try ended with the touchpad still wrong
static DWORD    s_gave_up_tick = 0;
static BOOL     s_hotkey_on = FALSE; // the last hotkey press turned it on: the pointer shows (s_ptr_shown)
static BOOL     s_notice_watch = FALSE; // a hotkey switch under way: a give-up says so in a notice
static HWND     s_raw_wnd = NULL;    // receives the touchpad's raw reports while the hotkey has it off
static BOOL     s_raw_on = FALSE;
static DWORD    s_touch_first, s_touch_last, s_touch_told;
static int      s_touch_reports;

#define TOUCH_GAP_MS     300    // reports further apart start a new touch
#define TOUCH_MIN_MS     350    // a touch this long (a swipe, not a brush) ...
#define TOUCH_MIN_REPORTS 20    // ... with this many reports counts
#define TOUCH_TYPING_MS  1500   // not within this long of a key: a palm while typing is not a try
#define TOUCH_TELL_MS    15000  // at most one such notice this often

// -1 = unknown (no precision touchpad, or Windows before 11 24H2), 0 = off, 1 = on.
static int tp_state(void)
{
    TouchpadParams p;

    ZeroMemory(&p, sizeof(p));
    p.versionNumber = 1;
    if (!SystemParametersInfoW(SPI_GETTOUCHPADPARAMETERS, sizeof(p), &p, 0) ||
        !(p.flags1 & TP_PRESENT))
        return -1;
    return (p.flags1 & TP_ENABLED) ? 1 : 0;
}

static BOOL modifiers_down(void)
{
    static const int vks[] = {
        VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN
    };
    size_t i;

    for (i = 0; i < sizeof(vks) / sizeof(vks[0]); i++)
        if (GetAsyncKeyState(vks[i]) & 0x8000)
            return TRUE;
    return input_modifier_held();
}

static void key_input(INPUT *in, WORD vk, DWORD flags)
{
    ZeroMemory(in, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.dwFlags = flags;
}

// Ctrl+Win+F24 in one SendInput call, so no real key lands between them.
static BOOL press_toggle(void)
{
    INPUT in[6];

    key_input(&in[0], VK_LCONTROL, 0);
    key_input(&in[1], VK_LWIN, 0);
    key_input(&in[2], VK_F24, 0);
    key_input(&in[3], VK_F24, KEYEVENTF_KEYUP);
    key_input(&in[4], VK_LWIN, KEYEVENTF_KEYUP);
    key_input(&in[5], VK_LCONTROL, KEYEVENTF_KEYUP);
    if (SendInput(6, in, sizeof(INPUT)) != 6) {
        app_log(L"touchpad: SendInput failed (%lu)", GetLastError());
        return FALSE;
    }
    return TRUE;
}

// A zero relative move: real mouse input to Windows, which shows a pointer
// it hid after touch or pen. Injected, so our mouse hook leaves it alone.
static void pointer_nudge(void)
{
    INPUT in;

    ZeroMemory(&in, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    if (SendInput(1, &in, sizeof(INPUT)) != 1)
        app_log(L"touchpad: pointer nudge failed (%lu)", GetLastError());
}

static void stop_timer(void)
{
    if (s_timer) {
        KillTimer(NULL, s_timer);
        s_timer = 0;
    }
    s_busy = FALSE;
}

static void restart(int goal);
static void raw_follow(void);

// s_ours, and the run record's line for the guard process (main.c): if Aimon is ended while the touchpad is off by
// us, the guard turns it back on, as quitting would. The touch watch follows it: s_ours turns true only once the
// switch has taken, after touchpad_update has returned.
static void ours_set(BOOL ours)
{
    if (s_ours == ours)
        return;
    s_ours = ours;
    app_run_note_touchpad(ours);
    raw_follow();
}

// One step towards s_goal. Returns FALSE once there is nothing more to do.
static BOOL step(void)
{
    int want = s_goal == GOAL_OFF ? 0 : 1;
    int state = tp_state();
    DWORD now = GetTickCount();

    if (state < 0) {
        if (!s_unsupported_logged) {
            app_log(L"touchpad: no precision touchpad state to read "
                    L"(none, or Windows before 11 24H2); touchpad_off does nothing");
            s_unsupported_logged = TRUE;
        }
        return FALSE;
    }
    if (state == want) {
        ours_set(s_goal == GOAL_OFF);
        s_notice_watch = FALSE;
        if (g_cfg.log && s_presses > 0)
            app_log(L"touchpad: %s", want ? L"on" : L"off");
        if (want && InterlockedCompareExchange(&s_ptr_shown, 0, 0))
            pointer_nudge();
        if (s_resync && s_goal == GOAL_ON) {
            // Halfway through the re-sync after a wake: off again, after
            // TP_CONFIRM_MS so the device has taken the "on".
            s_resync = FALSE;
            s_goal = GOAL_OFF;
            s_start = now;
            s_pressed = now ? now : 1;
            s_presses = 0;
            return TRUE;
        }
        return FALSE;
    }
    if (s_pressed && now - s_pressed < TP_CONFIRM_MS)
        return TRUE;  // give the last press time to take effect
    if (s_presses >= TP_PRESSES) {
        app_log(L"touchpad: Ctrl+Win+F24 did not turn it %s",
                want ? L"on" : L"off");
        s_gave_up = TRUE;
        s_gave_up_tick = now;
        if (s_notice_watch) {
            s_notice_watch = FALSE;
            notice_show(NOTICE_TOUCHPAD_FAIL);
        }
        return FALSE;
    }
    if (modifiers_down()) {
        if (now - s_start > TP_WAIT_MAX_MS) {
            app_log(L"touchpad: a modifier stayed down; not turned %s",
                    want ? L"on" : L"off");
            s_gave_up = TRUE;
            s_gave_up_tick = now;
            if (s_notice_watch) {
                s_notice_watch = FALSE;
                notice_show(NOTICE_TOUCHPAD_FAIL);
            }
            return FALSE;
        }
        return TRUE;
    }
    s_presses++;
    s_pressed = now ? now : 1;
    if (!press_toggle())
        return FALSE;
    return TRUE;
}

// Done with a goal (reached or given up). A re-sync given up halfway leaves
// the goal off: that is still what we want, tried again at the next change.
static void finish(void)
{
    stop_timer();
    if (s_resync) {
        s_resync = FALSE;
        s_goal = GOAL_OFF;
    }
}

static void CALLBACK tp_timer_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD tick)
{
    (void)hwnd;
    (void)msg;
    (void)id;
    (void)tick;
    if (!step())
        finish();
}

static void set_goal(int goal)
{
    if (goal == s_goal) {
        // Paused during a re-sync's "on" half: stay on.
        s_resync = FALSE;
        // A give-up (presses that did not take, a modifier held) leaves the
        // goal set but the touchpad wrong: a later update tries again, at
        // most every TP_RETRY_MS. Only after our own give-up: a touchpad the
        // user switched in Settings is theirs until the goal changes.
        if (!s_busy && s_gave_up && goal != GOAL_NONE &&
            GetTickCount() - s_gave_up_tick >= TP_RETRY_MS) {
            int state = tp_state();
            if (state >= 0 && state != (goal == GOAL_OFF ? 0 : 1))
                restart(goal);
            else
                s_gave_up = FALSE;
        }
        return;
    }
    s_resync = FALSE;
    restart(goal);
}

static void restart(int goal)
{
    s_goal = goal;
    s_gave_up = FALSE;
    stop_timer();
    if (goal == GOAL_NONE)
        return;
    s_start = GetTickCount();
    s_pressed = 0;
    s_presses = 0;
    if (!step()) {
        finish();
        return;
    }
    s_timer = SetTimer(NULL, 0, TP_TIMER_MS, tp_timer_proc);
    s_busy = s_timer != 0;
    if (!s_timer)
        app_log(L"touchpad: SetTimer failed (%lu)", GetLastError());
}

// Off is wanted: touchpad_off, flipped by the hotkey.
static BOOL want_off(void)
{
    int off = g_cfg.touchpad_off ? 1 : 0;

    if (s_cfg_off != off) {
        if (s_cfg_off >= 0) {
            s_flip = FALSE;  // the setting changed on a reload: it wins
            s_hotkey_on = FALSE;
        }
        s_cfg_off = off;
    }
    return off != (s_flip ? 1 : 0);
}

// ---------------------------------------------------------------------------
// A touch while the hotkey has the touchpad off: a notice names the hotkey, so a touchpad that does nothing is never
// a mystery. Only for the hotkey's off (touchpad_off = 1 is a choice for good, and a palm on it is why). Raw input of
// the touchpad (HID digitizer page 0x0D, usage 0x05), registered only while it is off that way.

static LRESULT CALLBACK raw_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INPUT) {
        DWORD now = GetTickCount();
        if (s_touch_reports == 0 || now - s_touch_last > TOUCH_GAP_MS) {
            s_touch_first = now;
            s_touch_reports = 0;
        }
        s_touch_last = now;
        s_touch_reports++;
        if (s_raw_on && s_ours && s_goal == GOAL_OFF && !s_busy && s_flip && !g_cfg.touchpad_off &&
            s_touch_reports >= TOUCH_MIN_REPORTS && now - s_touch_first >= TOUCH_MIN_MS &&
            now - input_last_key_tick() >= TOUCH_TYPING_MS &&
            (s_touch_told == 0 || now - s_touch_told >= TOUCH_TELL_MS)) {
            s_touch_told = now ? now : 1;
            app_log(L"touchpad: touched while the hotkey has it off; a notice names the hotkey");
            notice_show(NOTICE_TOUCHPAD_TOUCHED);
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void raw_follow(void)
{
    BOOL want = s_ours && s_goal == GOAL_OFF && s_flip && !g_cfg.touchpad_off && g_cfg.notices &&
                g_cfg.touchpad_hotkey.vk != 0;
    RAWINPUTDEVICE dev;

    if (want == s_raw_on)
        return;
    if (want && !s_raw_wnd) {
        WNDCLASSW cls;
        ZeroMemory(&cls, sizeof(cls));
        cls.lpfnWndProc = raw_proc;
        cls.hInstance = g_hinst;
        cls.lpszClassName = L"AimonTouchpadWatch";
        RegisterClassW(&cls);
        s_raw_wnd = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_hinst, NULL);
        if (!s_raw_wnd)
            return;
    }
    if (!s_raw_wnd)
        return;
    ZeroMemory(&dev, sizeof(dev));
    dev.usUsagePage = 0x0D;
    dev.usUsage = 0x05;
    dev.dwFlags = want ? RIDEV_INPUTSINK : RIDEV_REMOVE;
    dev.hwndTarget = want ? s_raw_wnd : NULL;
    if (RegisterRawInputDevices(&dev, 1, sizeof(dev))) {
        s_raw_on = want;
        s_touch_reports = 0;
    } else if (g_cfg.log) {
        app_log(L"touchpad: raw input %s failed (%lu)", want ? L"on" : L"off", GetLastError());
    }
}

void touchpad_update(void)
{
    int goal;
    LONG shown;

    // Not while an administrator window is in front (input_admin_front): Windows drops our Ctrl+Win+F24 there
    // (measured 2026-12-05 with Task Manager: "did not turn it on"), so the touchpad stays as it is.
    if (want_off())
        goal = (input_is_paused() || input_is_locked()) ? GOAL_ON : GOAL_OFF;
    else
        goal = (s_ours || (s_busy && s_goal == GOAL_OFF)) ? GOAL_ON : GOAL_NONE;
    // After want_off, so a reload that dropped the flip hides it again.
    shown = (s_hotkey_on && !want_off()) ? 1 : 0;
    if (InterlockedExchange(&s_ptr_shown, shown) != shown)
        input_pointer_refresh();
    // The input thread posts a state change when the foreground leaves the administrator window, so this runs again then.
    if (input_admin_front())
        return;
    set_goal(goal);
    raw_follow();
}

BOOL touchpad_shows_pointer(void)
{
    return InterlockedCompareExchange(&s_ptr_shown, 0, 0) != 0;
}

// touchpad_hotkey: on while vim mouse runs, or off again. The press itself
// waits in step for the hotkey's Alt to come up.
void touchpad_toggle(void)
{
    BOOL off;

    if (input_is_paused() || input_is_locked())
        return;
    want_off();
    // Nothing to switch (no precision touchpad, Windows before 11 24H2): say so rather than flip a state nobody sees.
    if (tp_state() < 0) {
        app_log(L"touchpad: the hotkey has no touchpad state to switch");
        notice_show(NOTICE_TOUCHPAD_NONE);
        return;
    }
    s_flip = !s_flip;
    off = want_off();
    s_hotkey_on = !off;
    s_notice_watch = TRUE;
    if (g_cfg.log)
        app_log(L"touchpad: %s by the hotkey", off ? L"off" : L"on");
    // The goal at once (the switch itself waits for Alt to come up); a switch that does not take says so later.
    notice_show(off ? NOTICE_TOUCHPAD_OFF : NOTICE_TOUCHPAD_ON);
    touchpad_update();
}

// The lock screen (another desktop) takes no injected keys; its unlock
// posts WM_APP_TOUCHPAD_WAKE again.
static BOOL desktop_is_ours(void)
{
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);

    if (!desk)
        return FALSE;
    CloseDesktop(desk);
    return TRUE;
}

static void CALLBACK wake_timer_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD tick)
{
    int state;

    (void)hwnd;
    (void)msg;
    (void)id;
    (void)tick;
    if (s_wake_timer) {
        KillTimer(NULL, s_wake_timer);
        s_wake_timer = 0;
    }
    if (!want_off() || s_goal != GOAL_OFF || s_busy ||
        input_is_paused() || input_is_locked())
        return;
    if (!desktop_is_ours()) {
        app_log(L"touchpad: woke on the lock screen; checked again after unlocking");
        return;
    }
    state = tp_state();
    if (state < 0)
        return;
    app_log(L"touchpad: after a wake it reads %s; switching it %s",
            state ? L"on" : L"off", state ? L"off" : L"on and off again");
    s_resync = state == 0;
    restart(s_resync ? GOAL_ON : GOAL_OFF);
}

void touchpad_wake(void)
{
    if (!want_off())
        return;
    if (s_wake_timer)
        KillTimer(NULL, s_wake_timer);
    s_wake_timer = SetTimer(NULL, 0, TP_WAKE_DELAY_MS, wake_timer_proc);
}

void touchpad_stop(void)
{
    BOOL was_off = s_ours || (s_busy && s_goal == GOAL_OFF) || s_resync;
    DWORD start = GetTickCount();

    if (s_wake_timer) {
        KillTimer(NULL, s_wake_timer);
        s_wake_timer = 0;
    }
    s_resync = FALSE;
    s_notice_watch = FALSE;
    InterlockedExchange(&s_ptr_shown, 0);
    stop_timer();
    if (s_raw_wnd) {
        if (s_raw_on) {
            RAWINPUTDEVICE dev;
            ZeroMemory(&dev, sizeof(dev));
            dev.usUsagePage = 0x0D;
            dev.usUsage = 0x05;
            dev.dwFlags = RIDEV_REMOVE;
            RegisterRawInputDevices(&dev, 1, sizeof(dev));
            s_raw_on = FALSE;
        }
        DestroyWindow(s_raw_wnd);
        s_raw_wnd = NULL;
    }
    if (!was_off)
        return;
    // Quitting: the quit hotkey's Ctrl+Alt may still be down. The input
    // thread is gone by now, so waiting here blocks no hook.
    s_goal = GOAL_ON;
    s_start = start;
    s_pressed = 0;
    s_presses = 0;
    while (step()) {
        if (GetTickCount() - start > TP_QUIT_WAIT_MS + TP_CONFIRM_MS) {
            app_log(L"touchpad: not turned back on at quit");
            break;
        }
        Sleep(20);
    }
    ours_set(FALSE);
}

// The guard process (main.c guard_run): Aimon ended without quitting while the touchpad was off by it. On, as
// touchpad_stop would have done, with the same wait for the modifiers (no hook in this process: GetAsyncKeyState).
BOOL touchpad_force_on(void)
{
    DWORD start = GetTickCount();

    if (tp_state() != 0)
        return tp_state() == 1;
    s_goal = GOAL_ON;
    s_start = start;
    s_pressed = 0;
    s_presses = 0;
    while (step()) {
        if (GetTickCount() - start > TP_WAIT_MAX_MS + TP_CONFIRM_MS)
            break;
        Sleep(20);
    }
    return tp_state() == 1;
}
