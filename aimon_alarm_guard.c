// aimon_alarm_guard.c - `Aimon.exe --alarms`: the alarms ring while Aimon is closed (docs/SERVER.md "알람").
//
// What it is: a process of its own with no pet, no keyboard hook and no pet window. It owns the account's alarms while no Aimon runs
// (the named mutex of aimon_alarm.c), reads "<settings>.alarms" like the program does, asks the server on its own worker, rings in the
// ring window (aimon_alarm_ring.c: slide to stop, the sums of a hard 2 alarm) and keeps a tray icon with the next time, 아이몬 켜기 and
// 알람도 끄기.
//
// Who starts it: the program at quit (`--alarms --handoff`, from a thread of its own, aimon_alarm.c launch_guard), and the Task
// Scheduler task of aimon_alarm_sched.c (`--alarms --scheduled`) at the next alarm times and at sign-in. It ends when the next Aimon
// asks for the alarms (that one starts its own worker once this one let go), when the module is off, when nobody is signed in, or
// at 알람도 끄기 (which also removes the task). A scheduled start while Aimon runs, or while a guard runs, ends at once.
//
// It never injects a key, installs no hook and never runs UI Automation. Windows ending the session ends it with the rest.

#ifndef _WIN32_IE
#define _WIN32_IE 0x0601
#endif
#include "common.h"
#include "aimon_text.h"

#include <basetyps.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define GUARD_CLASS    L"VimMouseAlarmGuard"     // tools/vim_post.c: `quit` reaches it too (WM_APP_QUIT)
#define WM_GUARD_TRAY  (WM_APP + 90)
#define GUARD_TIMER    1
#define GUARD_TICK_MS  250
#define GUARD_ID_OPEN  1
#define GUARD_ID_OFF   2
#define GUARD_HANDOFF_MS 15000                   // a handed-over start waits this long for the program that quit to let go
#define GUARD_CONFIG_MS  60000

static HWND g_wnd;
static NOTIFYICONDATAW g_nid;
static UINT g_taskbar_created;
static BOOL g_leaving, g_turn_off;
static DWORD g_started, g_config_at, g_tip_at;

static BOOL has_flag(const WCHAR *flag)
{
    int argc = 0, i;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL found = FALSE;
    if (!argv) return FALSE;
    for (i = 1; i < argc; ++i) if (lstrcmpiW(argv[i], flag) == 0) found = TRUE;
    LocalFree(argv);
    return found;
}

static BOOL program_running(void)
{
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, INSTANCE_MUTEX);
    if (!m) return FALSE;
    CloseHandle(m);
    return TRUE;
}

static void dpi_aware(void)
{
    typedef BOOL (WINAPI *CtxFn)(HANDLE);
    typedef BOOL (WINAPI *AwareFn)(void);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    CtxFn ctx = user32 ? (CtxFn)(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext") : NULL;
    AwareFn aware;
    if (ctx && ctx((HANDLE)(INT_PTR)-4)) return;   // per monitor v2
    aware = user32 ? (AwareFn)(void *)GetProcAddress(user32, "SetProcessDPIAware") : NULL;
    if (aware) aware();
}

// ---------------------------------------------------------------------------
// The tray icon

static void tray_fill(void)
{
    WCHAR next[40], tip[128];
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_GUARD_TRAY;
    g_nid.hIcon = app_load_icon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
    if (alarm_next_text(next, 40)) _snwprintf(tip, 128, TX(T_AL_G_NEXT), next);
    else lstrcpynW(tip, TX(T_AL_G_NONE), 128);
    tip[127] = 0;
    lstrcpynW(g_nid.szTip, tip, 128);
}

static void guard_tray_update(void)
{
    WCHAR before[128];
    lstrcpynW(before, g_nid.szTip, 128);
    tray_fill();
    if (wcscmp(before, g_nid.szTip) != 0) Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void tray_add(void)
{
    tray_fill();
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void guard_balloon(const WCHAR *title, const WCHAR *text)
{
    NOTIFYICONDATAW n;
    ZeroMemory(&n, sizeof(n));
    n.cbSize = sizeof(n);
    n.hWnd = g_wnd;
    n.uID = 1;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_INFO;
    lstrcpynW(n.szInfoTitle, title, 64);
    lstrcpynW(n.szInfo, text, 256);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

// Aimon, started as a double click would: on a thread of its own (never CreateProcess on the UI thread). It asks the guard for the alarms.
static DWORD WINAPI open_program(LPVOID param)
{
    WCHAR exe[MAX_PATH * 2], cmd[MAX_PATH * 2 + 4];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    (void)param;
    if (!alarm_exe_path(exe, MAX_PATH * 2)) return 1;
    _snwprintf(cmd, MAX_PATH * 2 + 3, L"\"%ls\"", exe);
    cmd[MAX_PATH * 2 + 2] = 0;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi) ||
        CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 0;
}

// 알람도 끄기: the backstop is removed (a thread of its own: schtasks takes a moment), then the guard ends.
static DWORD WINAPI remove_task(LPVOID param)
{
    (void)param;
    alarm_sched_apply(NULL, -1, FALSE);
    return 0;
}

static void tray_menu(void)
{
    HMENU menu = CreatePopupMenu();
    POINT pt;
    int cmd;
    if (!menu) return;
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, TX(T_AL_G_ON));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, GUARD_ID_OPEN, TX(T_AL_G_OPEN));
    AppendMenuW(menu, MF_STRING, GUARD_ID_OFF, TX(T_AL_G_OFF));
    GetCursorPos(&pt);
    SetForegroundWindow(g_wnd);
    cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_wnd, NULL);
    DestroyMenu(menu);
    if (cmd == GUARD_ID_OPEN) {
        HANDLE t = CreateThread(NULL, 0, open_program, NULL, 0, NULL);
        if (t) CloseHandle(t);
    } else if (cmd == GUARD_ID_OFF) {
        g_turn_off = TRUE;
        DestroyWindow(g_wnd);
    }
}

// ---------------------------------------------------------------------------

// The settings may change while the guard runs (the account's modules reach the settings file through the program only): the switch of
// the module and the wake option are read again; the rest of g_cfg is left as it is (the alarm worker reads it).
static void config_again(void)
{
    static Config fresh;
    BOOL created = FALSE;
    if (!config_load(&fresh, &created)) return;
    g_cfg.module_alarm_wake = fresh.module_alarm_wake;
    g_cfg.module_alarm_slide = fresh.module_alarm_slide;
    g_cfg.module_alarm = fresh.module_alarm;
}

static LRESULT CALLBACK guard_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (wp != GUARD_TIMER || g_leaving) return 0;
        if (alarm_guard_asked()) {   // the program started later wants them: let go (aimon_alarm.c: it retries every 250 ms)
            app_log(L"alarm guard: the program asks for the alarms; leaving");
            DestroyWindow(wnd);
            return 0;
        }
        if (GetTickCount() - g_config_at >= GUARD_CONFIG_MS) { g_config_at = GetTickCount(); config_again(); }
        if (GetTickCount() - g_tip_at >= 5000) { g_tip_at = GetTickCount(); guard_tray_update(); }
        if (GetTickCount() - g_started > 10000 && alarm_guard_idle()) {
            app_log(L"alarm guard: nothing to ring any more; leaving");
            DestroyWindow(wnd);
        }
        return 0;
    case WM_APP_ALARM:
        alarm_step();
        return 0;
    case WM_GUARD_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) tray_menu();
        else if (LOWORD(lp) == WM_LBUTTONDBLCLK) { HANDLE t = CreateThread(NULL, 0, open_program, NULL, 0, NULL); if (t) CloseHandle(t); }
        return 0;
    case WM_APP_QUIT:   // tools/vim_post quit (aimon_swap.py): the guard of an old build leaves, nothing else changes
        DestroyWindow(wnd);
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND || wp == PBT_APMRESUMEAUTOMATIC) alarm_trace_power(wp == PBT_APMRESUMEAUTOMATIC);
        return TRUE;
    case WM_ENDSESSION:
        if (wp) alarm_session_ending();
        return 0;
    case WM_DESTROY:
        g_leaving = TRUE;
        KillTimer(wnd, GUARD_TIMER);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        alarm_ring_hide();
        PostQuitMessage(0);
        return 0;
    default:
        if (g_taskbar_created && msg == g_taskbar_created) { tray_add(); return 0; }   // Explorer restarted
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

// FALSE: this process is not to ring (Aimon runs, another guard runs, the module is off); the exit code is 0.
int alarm_guard_main(void)
{
    WNDCLASSEXW wc;
    MSG msg;
    BOOL created = FALSE, handoff = has_flag(L"--handoff");
    DWORD began = GetTickCount();
    int tries = 0;
    HANDLE t;

    g_hinst = GetModuleHandleW(NULL);
    if (program_running() && !handoff) return 0;   // the program has them (a handed-over start is the one that quit: it is going)
    dpi_aware();
    config_path();
    if (!config_load(&g_cfg, &created)) return 0;
    app_log(L"alarm guard: started%ls%ls", handoff ? L" (handed over at quit)" : L"", has_flag(L"--scheduled") ? L" (by the Task Scheduler)" : L"");
    if (!g_cfg.module_alarm) { app_log(L"alarm guard: the alarm module is off"); return 0; }

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = guard_proc;
    wc.hInstance = g_hinst;
    wc.lpszClassName = GUARD_CLASS;
    if (!RegisterClassExW(&wc)) return 1;
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, GUARD_CLASS, L"Aimon alarms", WS_POPUP, 0, 0, 0, 0, NULL, NULL, g_hinst, NULL);
    if (!g_wnd) return 1;
    g_main_wnd = g_wnd;
    if (!tailmon_alarm_transport_start()) { DestroyWindow(g_wnd); return 1; }

    // The program that quit lets go of the alarms right after it started this process; a start of the Task Scheduler gets one try.
    alarm_guard_mode();
    alarm_guard_set_balloon(guard_balloon);
    for (;;) {
        alarm_start();
        if (alarm_guard_started()) break;
        if (!handoff || GetTickCount() - began > GUARD_HANDOFF_MS || ++tries > 1000) {
            app_log(L"alarm guard: the alarms are held by %ls; leaving", program_running() ? L"the program" : L"another process");
            tailmon_alarm_transport_stop();
            DestroyWindow(g_wnd);
            return 0;
        }
        Sleep(100);
    }
    g_started = g_config_at = g_tip_at = GetTickCount();
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    tray_add();
    SetTimer(g_wnd, GUARD_TIMER, GUARD_TICK_MS, NULL);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (alarm_ring_message(&msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Quit: the connection calls are cancelled first so the worker joins at once; the saved list is what the next owner reads.
    if (g_turn_off) { t = CreateThread(NULL, 0, remove_task, NULL, 0, NULL); if (t) { WaitForSingleObject(t, 6000); CloseHandle(t); } }
    tailmon_alarm_transport_stop_begin();
    if (alarm_stop(GetTickCount() + 4000) == 0) tailmon_alarm_transport_stop();
    app_log(L"alarm guard: ended");
    return 0;
}
