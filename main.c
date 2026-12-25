// main.c - entry point, single instance, DPI awareness, main window, message
// routing, settings file watcher, logging helpers.

#ifndef _WIN32_IE
#define _WIN32_IE 0x0601
#endif
#include "common.h"
#include "aimon_text.h"

#include <basetyps.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <wchar.h>
#include <wininet.h>

HWND      g_main_wnd;
HINSTANCE g_hinst;
Config    g_cfg;

// ---------------------------------------------------------------------------
// Logging

static CRITICAL_SECTION g_log_cs;
static volatile LONG    g_log_state;
static WCHAR            g_log_path[APP_PATH_MAX];
static BOOL             g_log_path_ready;

static void ensure_log_cs(void)
{
    LONG state;

    for (;;) {
        state = InterlockedCompareExchange(&g_log_state, 1, 0);
        if (state == 0) {
            InitializeCriticalSection(&g_log_cs);
            InterlockedExchange(&g_log_state, 2);
            return;
        }
        if (state == 2)
            return;
        Sleep(0);
    }
}

static void append_log_line(const WCHAR *line)
{
    WCHAR        text[1200];
    char         utf8[4096];
    const WCHAR *ini;
    const WCHAR *slash;
    DWORD        n;
    int          len;
    HANDLE       f;

    // The log lives next to the settings file actually in use.
    if (!g_log_path_ready) {
        ini = config_path();
        slash = wcsrchr(ini, L'\\');
        if (slash == NULL)
            return;
        n = (DWORD)(slash - ini) + 1;
        if (n + 7 > APP_PATH_MAX)
            return;
        lstrcpynW(g_log_path, ini, (int)n + 1);
        lstrcpynW(g_log_path + n, L"vim.log", (int)(APP_PATH_MAX - n));
        g_log_path_ready = TRUE;
    }

    _snwprintf(text, 1199, L"%s\r\n", line);
    text[1199] = L'\0';
    len = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, (int)sizeof(utf8),
                              NULL, NULL);
    if (len <= 1)
        return;

    f = CreateFileW(g_log_path, FILE_APPEND_DATA,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    {
        DWORD wrote = 0;
        WriteFile(f, utf8, (DWORD)(len - 1), &wrote, NULL);
    }
    CloseHandle(f);
}

// "[hh:mm:ss] msg" into line (1152 characters); log = 2 is for timing, so
// its lines carry the milliseconds too.
static void stamp_line(WCHAR *line, const WCHAR *msg)
{
    SYSTEMTIME st;

    GetLocalTime(&st);
    if (g_cfg.log >= 2)
        _snwprintf(line, 1151, L"[%02d:%02d:%02d.%03d] %s",
                   (int)st.wHour, (int)st.wMinute, (int)st.wSecond,
                   (int)st.wMilliseconds, msg);
    else
        _snwprintf(line, 1151, L"[%02d:%02d:%02d] %s",
                   (int)st.wHour, (int)st.wMinute, (int)st.wSecond, msg);
    line[1151] = L'\0';
}

void app_log(const WCHAR *fmt, ...)
{
    WCHAR    msg[1024];
    WCHAR    line[1152];
    va_list  ap;

    // Nobody reads it: no file (log = 0) and no debugger. Formatting the
    // line and OutputDebugString (an exception raised and caught, then a
    // look for a viewer) cost the keyboard hook and the scan threads time
    // on every line otherwise.
    if (!g_cfg.log && !IsDebuggerPresent())
        return;

    va_start(ap, fmt);
    _vsnwprintf(msg, 1023, fmt, ap);
    msg[1023] = L'\0';
    va_end(ap);

    stamp_line(line, msg);

    ensure_log_cs();
    EnterCriticalSection(&g_log_cs);
    OutputDebugStringW(line);
    OutputDebugStringW(L"\n");
    if (g_cfg.log)
        append_log_line(line);
    LeaveCriticalSection(&g_log_cs);
}

// A line vim.log gets whatever log says: how the last run ended (rare, and
// the only trace of it).
static void log_always(const WCHAR *fmt, ...)
{
    WCHAR    msg[1024];
    WCHAR    line[1152];
    va_list  ap;

    va_start(ap, fmt);
    _vsnwprintf(msg, 1023, fmt, ap);
    msg[1023] = L'\0';
    va_end(ap);

    stamp_line(line, msg);

    ensure_log_cs();
    EnterCriticalSection(&g_log_cs);
    append_log_line(line);
    LeaveCriticalSection(&g_log_cs);
}

// log_always for a thread that must go on whatever happens (the quit deadline): the lock is tried for about a
// second, and the line is dropped if another thread, perhaps the stuck one, still holds it.
static void log_unless_locked(const WCHAR *fmt, ...)
{
    WCHAR    msg[1024];
    WCHAR    line[1152];
    va_list  ap;
    int      tries;

    va_start(ap, fmt);
    _vsnwprintf(msg, 1023, fmt, ap);
    msg[1023] = L'\0';
    va_end(ap);

    stamp_line(line, msg);

    ensure_log_cs();
    for (tries = 0; tries < 100; ++tries) {
        if (TryEnterCriticalSection(&g_log_cs)) {
            append_log_line(line);
            LeaveCriticalSection(&g_log_cs);
            return;
        }
        Sleep(10);
    }
}

int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{
    HANDLE live[MAXIMUM_WAIT_OBJECTS];
    DWORD  now = GetTickCount();
    int    i, k = 0, stuck = 0;

    for (i = 0; i < n && k < MAXIMUM_WAIT_OBJECTS; ++i)
        if (*threads[i]) live[k++] = *threads[i];
    if (k) WaitForMultipleObjects((DWORD)k, live, TRUE, (LONG)(until - now) > 0 ? until - now : 0);
    for (i = 0; i < n; ++i) {
        if (!*threads[i]) continue;
        if (WaitForSingleObject(*threads[i], 0) != WAIT_OBJECT_0) {
            log_always(L"%ls: its %ls thread did not end on the stop; left to end with the process", who, names[i]);
            ++stuck;
        }
        CloseHandle(*threads[i]);
        *threads[i] = NULL;
    }
    return stuck;
}

// ---------------------------------------------------------------------------
// Leaving the job of the program that started us
//
// A program can keep the processes it starts in a job that Windows ends
// with it (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE): terminals, editors and the
// Claude desktop app do. vim mouse started from one of them then vanished
// whenever that program closed, restarted or updated itself: no quit, no
// crash report, the pointer left hidden and the touchpad off (measured
// 2026-11-16: every vim.exe a session had restarted with Start-Process sat
// in the app's kill-on-close job; one started by Explorer did not). So when
// something other than Explorer starts us inside a job that lets processes
// leave, we start ourselves again outside it (CREATE_BREAKAWAY_FROM_JOB,
// which leaves every nested job up to the first that forbids it) and the
// first process ends. NOJOB_ARG marks the second start, and given by hand
// keeps vim mouse in the job.

#ifndef CREATE_BREAKAWAY_FROM_JOB
#define CREATE_BREAKAWAY_FROM_JOB 0x01000000
#endif
#ifndef JOB_OBJECT_LIMIT_BREAKAWAY_OK
#define JOB_OBJECT_LIMIT_BREAKAWAY_OK 0x00000800
#endif
#ifndef JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK
#define JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK 0x00001000
#endif

#define NOJOB_ARG L"--nojob"
// The guard process (guard_main) and the restart after the input thread stopped answering (input_stalled).
#define GUARD_ARG        L"--guard"
#define GUARD_LAUNCH_ARG L"--guard-launch"
#define RECOVER_ARG      L"--recover"
#define REVIVE_ARG       L"--revived"

// MinGW.org's kernel32 import library has no IsProcessInJob.
typedef BOOL (WINAPI *InJobFn)(HANDLE, HANDLE, PBOOL);

// The number after an argument ("--revived 2"), 0 without one.
static unsigned long arg_number(const WCHAR *name)
{
    int     argc = 0, i;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    unsigned long n = 0;

    if (!argv)
        return 0;
    for (i = 1; i + 1 < argc; i++)
        if (lstrcmpiW(argv[i], name) == 0)
            n = wcstoul(argv[i + 1], NULL, 10);
    LocalFree(argv);
    return n;
}

static BOOL has_arg(const WCHAR *arg)
{
    int     argc = 0, i;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL    found = FALSE;

    if (!argv)
        return FALSE;
    for (i = 1; i < argc; i++)
        if (lstrcmpiW(argv[i], arg) == 0)
            found = TRUE;
    LocalFree(argv);
    return found;
}

// Explorer started us: a double click, the Start menu, start with Windows.
// Its job ends nothing. When in doubt TRUE: then nothing is done.
static BOOL started_by_explorer(void)
{
    HANDLE          snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    DWORD           me = GetCurrentProcessId();
    DWORD           parent = 0;
    BOOL            explorer = FALSE;

    if (snap == INVALID_HANDLE_VALUE)
        return TRUE;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == me) {
                parent = pe.th32ParentProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    // A parent that is gone already was a launcher (cmd /c start): not Explorer.
    pe.dwSize = sizeof(pe);
    if (parent && Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == parent) {
                explorer = lstrcmpiW(pe.szExeFile, L"explorer.exe") == 0;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return explorer;
}

// TRUE when a copy of this process now runs outside the starter's job; the
// caller then ends without doing anything else.
static BOOL leave_starters_job(void)
{
    static WCHAR exe[APP_PATH_MAX];
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    InJobFn      in_job_fn;
    BOOL         in_job = FALSE;
    const WCHAR *args;
    WCHAR       *cmd;
    size_t       cch;
    DWORD        flags, n;
    BOOL         ok;

    if (has_arg(NOJOB_ARG))
        return FALSE;
    in_job_fn = (InJobFn)(void *)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "IsProcessInJob");
    if (!in_job_fn || !in_job_fn(GetCurrentProcess(), NULL, &in_job) || !in_job)
        return FALSE;
    ZeroMemory(&li, sizeof(li));
    if (!QueryInformationJobObject(NULL, JobObjectExtendedLimitInformation,
                                   &li, sizeof(li), NULL))
        return FALSE;
    flags = li.BasicLimitInformation.LimitFlags;
    if (!(flags & (JOB_OBJECT_LIMIT_BREAKAWAY_OK |
                   JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK)))
        return FALSE;
    if (started_by_explorer())
        return FALSE;

    n = GetModuleFileNameW(NULL, exe, APP_PATH_MAX);
    if (n == 0 || n >= APP_PATH_MAX)
        return FALSE;
    // The same arguments (--updated among them) plus the mark.
    args = GetCommandLineW();
    cch = wcslen(args) + wcslen(NOJOB_ARG) + 2;
    cmd = (WCHAR *)malloc(cch * sizeof(WCHAR));
    if (!cmd)
        return FALSE;
    _snwprintf(cmd, cch, L"%s %s", args, NOJOB_ARG);
    cmd[cch - 1] = L'\0';

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    // A job with silent breakaway lets every child out by itself, and takes
    // the flag only if it allows the asked-for kind too.
    ok = CreateProcessW(exe, cmd, NULL, NULL, FALSE,
                        (flags & JOB_OBJECT_LIMIT_BREAKAWAY_OK)
                            ? CREATE_BREAKAWAY_FROM_JOB : 0,
                        NULL, NULL, &si, &pi);
    free(cmd);
    if (!ok)
        return FALSE;   // (the UIAccess build may not start itself) stay here
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

// ---------------------------------------------------------------------------
// The run record: how the last run ended
//
// "<settings>.run" next to the settings file exists while vim mouse runs;
// quitting (and Windows ending the session) removes it. One found at
// startup, written since Windows last started, means the last run ended
// without quitting: it crashed (the crash filter below added where), or
// Windows or another program ended it (the job above, a kill from Task
// Manager). Either way nothing could be said at the time, so the next start
// says it: a line in vim.log whatever log is, and a balloon.

static WCHAR g_run_path[APP_PATH_MAX];
static char  g_run_text[512];        // what the record holds for this run
static int   g_run_len;
static BOOL  g_run_touchpad;         // "touchpad=1": the touchpad is off by us (app_run_note_touchpad)
static LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter;
static volatile LONG g_crash_once;

typedef ULONGLONG (WINAPI *Tick64Fn)(void);

// When Windows started, in seconds since 1970: the same for the whole time
// it has been up (sleep included), so it tells this start of Windows from
// the one the record was written in.
static unsigned long boot_seconds(void)
{
    Tick64Fn       tick64 = (Tick64Fn)(void *)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "GetTickCount64");
    ULONGLONG      up_ms = tick64 ? tick64() : (ULONGLONG)GetTickCount();
    FILETIME       ft;
    ULARGE_INTEGER now;

    GetSystemTimeAsFileTime(&ft);
    now.LowPart = ft.dwLowDateTime;
    now.HighPart = ft.dwHighDateTime;
    // 100 ns units since 1601; 11644473600 s lie between 1601 and 1970.
    return (unsigned long)(now.QuadPart / 10000000ULL - 11644473600ULL -
                           up_ms / 1000ULL);
}

static BOOL run_path_ready(void)
{
    const WCHAR *ini;
    const WCHAR *dot, *slash;
    size_t       stem;

    if (g_run_path[0])
        return TRUE;
    ini = config_path();
    dot = wcsrchr(ini, L'.');
    slash = wcsrchr(ini, L'\\');
    stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (stem == 0 || stem + 5 > APP_PATH_MAX)
        return FALSE;
    memcpy(g_run_path, ini, stem * sizeof(WCHAR));
    lstrcpynW(g_run_path + stem, L".run", 5);
    return TRUE;
}

static void run_record_write(const char *crash)
{
    HANDLE f;
    DWORD  wrote = 0;

    if (!g_run_path[0])
        return;
    f = CreateFileW(g_run_path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, g_run_text, (DWORD)g_run_len, &wrote, NULL);
    if (g_run_touchpad)
        WriteFile(f, "touchpad=1\r\n", 12, &wrote, NULL);
    if (crash)
        WriteFile(f, crash, (DWORD)strlen(crash), &wrote, NULL);
    CloseHandle(f);
}

static void run_record_clear(void)
{
    if (g_run_path[0])
        DeleteFileW(g_run_path);
}

void app_run_note_touchpad(BOOL off)
{
    if (g_run_touchpad == (off != FALSE))
        return;
    g_run_touchpad = off != FALSE;
    if (g_run_len > 0)
        run_record_write(NULL);
}

// The value of "key=" in the record's text, up to the end of its line.
static BOOL run_value(const char *text, const char *key, char *out, int cch)
{
    const char *p = strstr(text, key);
    int         i = 0;

    if (!p)
        return FALSE;
    p += strlen(key);
    while (*p && *p != '\r' && *p != '\n' && i < cch - 1)
        out[i++] = *p++;
    out[i] = '\0';
    return TRUE;
}

// Startup, once the instance mutex is ours (so the last run is over): says
// how it ended if it did not quit, then starts this run's record.
static void run_record_start(void)
{
    char       old[2048];
    char       boot[32], since[64], crash[200], guard[240], stuck[720];
    WCHAR      text[256];
    HANDLE     f;
    DWORD      got = 0;
    SYSTEMTIME st;

    if (!run_path_ready())
        return;
    f = CreateFileW(g_run_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        if (!ReadFile(f, old, sizeof(old) - 1, &got, NULL))
            got = 0;
        CloseHandle(f);
        old[got] = '\0';
        // A record from before Windows last started ended with Windows (a
        // power cut, a forced shutdown): nothing to say.
        if (run_value(old, "boot=", boot, 32) &&
            run_value(old, "since=", since, 64)) {
            unsigned long then = strtoul(boot, NULL, 10);
            unsigned long now = boot_seconds();
            unsigned long apart = then > now ? then - now : now - then;

            if (!run_value(old, "guard=", guard, 96))
                guard[0] = '\0';
            // Not quit: hide_pointer's blank cursors may still be the system's (the guard puts them back too).
            if (apart <= 30)
                SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);
            if (apart <= 30 && has_arg(RECOVER_ARG)) {
                // Our own restart after the input thread stopped (input_stalled): the balloon says that instead.
                log_always(L"main: restarted after the last run's input thread stopped answering");
            } else if (apart <= 30 && run_value(old, "crash=", crash, 200)) {
                log_always(L"main: the last run (since %hs) crashed: %hs",
                           since, crash);
                _snwprintf(text, 255, L"%hs. The line is in vim.log, next "
                           L"to the settings file.", crash);
                text[255] = L'\0';
                tray_balloon(L"Aimon crashed last time", text);
                report_queue_crash(crash);   // sent only if the account's reports setting is on
            } else if (apart <= 30) {
                log_always(L"main: the last run (since %hs) was ended from "
                           L"outside: it did not quit and did not crash%hs%hs",
                           since, guard[0] ? "; its guard: " : "", guard);
                // A hung run: where its UI thread was (guard_run, stuck.c), "at <stopped> < <caller> < ...".
                if (run_value(old, "stuck=", stuck, (int)sizeof(stuck)))
                    log_always(L"main: the hung run's UI thread was %hs", stuck);
                _snwprintf(text, 255, L"It was running since %hs and did "
                           L"not quit or crash: Windows or another program "
                           L"ended it.%ls The pointer and the touchpad are as "
                           L"they should be again.", since,
                           has_arg(REVIVE_ARG) ? L" Its guard started it again." : L"");
                text[255] = L'\0';
                tray_balloon(L"Aimon was ended last time", text);
            }
        }
    }

    GetLocalTime(&st);
    g_run_len = _snprintf(g_run_text, sizeof(g_run_text) - 1,
                          "boot=%lu\r\nsince=%02d:%02d on %04d-%02d-%02d\r\npid=%lu\r\n",
                          boot_seconds(), (int)st.wHour, (int)st.wMinute,
                          (int)st.wYear, (int)st.wMonth, (int)st.wDay,
                          (unsigned long)GetCurrentProcessId());
    if (g_run_len < 0)
        g_run_len = 0;
    // Started again by the last run's guard: how many times in a row (guard_run stops after REVIVE_MAX).
    if (arg_number(REVIVE_ARG) > 0 && g_run_len < (int)sizeof(g_run_text) - 32)
        g_run_len += _snprintf(g_run_text + g_run_len, sizeof(g_run_text) - 1 - g_run_len, "revived=%lu\r\n",
                               arg_number(REVIVE_ARG));
    g_run_text[g_run_len] = '\0';
    run_record_write(NULL);
}

// What crashed, for the helper thread below.
static DWORD g_crash_code;
static void *g_crash_addr;

// A thread of its own, so a stack overflow's handler needs no stack of the
// thread that ran out of it: the pointer comes back (the blank cursors
// would outlive us), and the record and vim.log get the place.
static DWORD WINAPI crash_note_thread(LPVOID param)
{
    static WCHAR path[MAX_PATH];
    static char  note[200];
    static WCHAR line[400];
    MEMORY_BASIC_INFORMATION mbi;
    const WCHAR *name = L"?";
    ULONG_PTR    offset = (ULONG_PTR)g_crash_addr;
    SYSTEMTIME   st;

    (void)param;
    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);

    if (VirtualQuery(g_crash_addr, &mbi, sizeof(mbi)) && mbi.AllocationBase &&
        GetModuleFileNameW((HMODULE)mbi.AllocationBase, path, MAX_PATH)) {
        const WCHAR *slash = wcsrchr(path, L'\\');

        path[MAX_PATH - 1] = L'\0';
        name = slash ? slash + 1 : path;
        offset = (ULONG_PTR)g_crash_addr - (ULONG_PTR)mbi.AllocationBase;
    }
    _snprintf(note, sizeof(note) - 1, "crash=exception %08lX at %ls+0x%lX\r\n",
              (unsigned long)g_crash_code, name, (unsigned long)offset);
    note[sizeof(note) - 1] = '\0';
    run_record_write(note);

    GetLocalTime(&st);
    _snwprintf(line, 399, L"[%02d:%02d:%02d] main: crashed: exception %08lX "
               L"at %ls+0x%lX (thread %lu), built " __DATE__ L" " __TIME__,
               (int)st.wHour, (int)st.wMinute, (int)st.wSecond,
               (unsigned long)g_crash_code, name, (unsigned long)offset,
               (unsigned long)(ULONG_PTR)param);
    line[399] = L'\0';
    // Without the log lock: the thread that crashed may hold it.
    append_log_line(line);
    return 0;
}

// Runs when nothing handled an exception, before Windows reports it. The
// crash goes on to Windows Error Reporting as before.
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    if (ep && ep->ExceptionRecord &&
        InterlockedExchange(&g_crash_once, 1) == 0) {
        HANDLE t;

        g_crash_code = ep->ExceptionRecord->ExceptionCode;
        g_crash_addr = ep->ExceptionRecord->ExceptionAddress;
        t = CreateThread(NULL, 0, crash_note_thread,
                         (LPVOID)(ULONG_PTR)GetCurrentThreadId(), 0, NULL);
        if (t) {
            // A thread that cannot start (the crash holds the loader lock)
            // is not waited for long.
            WaitForSingleObject(t, 2000);
            CloseHandle(t);
        }
    }
    return g_prev_filter ? g_prev_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

// ---------------------------------------------------------------------------
// The guard: what only Aimon puts back, put back when Aimon is gone without quitting
//
// Kim 2026-12-05: the MOUSE pill stayed, nothing moved, and "even after terminating aimon" the PC needed a
// reboot. Killed (Task Manager), crashed or wedged, Aimon cannot undo what lasts beyond it: hide_pointer's
// blank system cursors and the touchpad it switched off (touchpad_off persists like the Settings toggle).
// So each run starts a guard, a second copy of this exe with no window: "--guard <pid> <run record>". It is
// started through a launcher copy that exits at once (GUARD_LAUNCH_ARG), so it is not in our process tree and
// Task Manager's End task on Aimon leaves it. It waits for this process. A run that quit removed its record;
// a record still there with our pid means it did not quit. Unless a new Aimon already runs (it sets both
// itself), the guard restores the user's cursors and, when the record says the touchpad was off by us
// ("touchpad=1"), switches it back on (touchpad_force_on, the same Ctrl+Win+F24 as quitting), and adds a
// "guard=" line the next start logs.
//
// Then it starts Aimon again (Kim 2026-12-05: "sometimes aimon disappears from pc"). Windows closing her as hung,
// a crash, End task, or a program that ends its children with itself all left no Aimon until Kim noticed (the
// log has three such ends on 2026-12-02 and 12-03, and a stack overflow). Not while Windows shuts down, not when a
// new Aimon already runs (REVIVE_DELAY_MS gives a restart by hand the time to get there first), and not after
// REVIVE_MAX starts in a row that each ended within REVIVE_CALM_S (a crash at every start stays down). Quitting
// (the tray, the quit hotkey) removes the record, so nothing starts her again.
//
// A hung Aimon is ended by its guard too: Windows only closes a hung program when the user clicks it, so her UI
// thread stuck (no messages taken) left a frozen pet on screen until then. The guard asks the main window every
// GUARD_CHECK_MS (WM_NULL, aborted at once while Windows counts the window as hung: 5 s without taking a message)
// and ends the run after GUARD_HUNG_CHECKS answers in a row did not come, then starts her again as above. Checks,
// not clock time, so a sleep in between adds nothing.
#define REVIVE_MAX      3
#define REVIVE_CALM_S   600
#define REVIVE_DELAY_MS 3000
#define GUARD_CHECK_MS    5000
#define GUARD_HUNG_CHECKS 12        // about 60 s
#define GUARD_HUNG_CODE   0xCFFFFFFEu   // the exit code it gives the hung run (Windows' own is 0xCFFFFFFF)
#ifndef SM_SHUTTINGDOWN
#define SM_SHUTTINGDOWN 0x2000
#endif
#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif

static BOOL instance_running(void)
{
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, INSTANCE_MUTEX);

    if (!m)
        return FALSE;
    CloseHandle(m);
    return TRUE;
}

// How long an ended process ran, in seconds.
static unsigned long process_lived_s(HANDLE p)
{
    FILETIME  made, ended, k, u;
    ULONGLONG a, b;

    if (!GetProcessTimes(p, &made, &ended, &k, &u))
        return 0;
    a = ((ULONGLONG)made.dwHighDateTime << 32) | made.dwLowDateTime;
    b = ((ULONGLONG)ended.dwHighDateTime << 32) | ended.dwLowDateTime;
    return b > a ? (unsigned long)((b - a) / 10000000ULL) : 0;
}

static void guard_note(const WCHAR *run_path, const char *line)
{
    HANDLE f = CreateFileW(run_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD  wrote = 0;

    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, line, (DWORD)strlen(line), &wrote, NULL);
    CloseHandle(f);
}

static int guard_run(DWORD pid, const WCHAR *run_path)
{
    static WCHAR        exe[APP_PATH_MAX], cmd[APP_PATH_MAX + 48];
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
    HANDLE f;
    char   text[600], want[32], got[32], how[48], line[240];
    static char stuck[720];   // "stuck=<where its UI thread was>\r\n" for a run ended as hung (stuck.c)
    const char *tp, *again = NULL;
    DWORD  n = 0, code = 0;
    unsigned long lived, revived;
    int    hung = 0;

    if (!p)
        p = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p)
        return 0;
    while (WaitForSingleObject(p, GUARD_CHECK_MS) == WAIT_TIMEOUT) {
        HWND      w = FindWindowW(MAIN_WND_CLASS, NULL);
        DWORD     owner = 0;
        DWORD_PTR res = 0;

        if (w)
            GetWindowThreadProcessId(w, &owner);
        if (owner != pid || GetSystemMetrics(SM_SHUTTINGDOWN) ||
            SendMessageTimeoutW(w, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, GUARD_CHECK_MS, &res)) {
            hung = 0;
            continue;
        }
        if (++hung < GUARD_HUNG_CHECKS)
            continue;
        // Where its UI thread is stuck, read before it is ended: the only trace of the cause (Kim 2026-12-08:
        // "aimon crashes a lot"; the line said "hung" and nothing said where).
        if (!stuck[0]) {
            HANDLE r = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
            DWORD  tid = GetWindowThreadProcessId(w, NULL);

            lstrcpynA(stuck, "stuck=", (int)sizeof(stuck));
            if (r && tid)
                stuck_where(r, tid, stuck + 6, (int)sizeof(stuck) - 8);
            else
                _snprintf(stuck + 6, sizeof(stuck) - 9, "its process could not be read (%lu)",
                          (unsigned long)GetLastError());
            stuck[sizeof(stuck) - 3] = '\0';
            lstrcatA(stuck, "\r\n");
            if (r)
                CloseHandle(r);
        }
        if (TerminateProcess(p, GUARD_HUNG_CODE)) {
            WaitForSingleObject(p, 10000);
            break;
        }
    }
    if (!GetExitCodeProcess(p, &code))
        code = 0;
    lived = process_lived_s(p);
    CloseHandle(p);
    f = CreateFileW(run_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;   // it quit: nothing left to put back
    if (!ReadFile(f, text, sizeof(text) - 1, &n, NULL))
        n = 0;
    CloseHandle(f);
    text[n] = '\0';
    _snprintf(want, sizeof(want) - 1, "%lu", (unsigned long)pid);
    want[sizeof(want) - 1] = '\0';
    if (!run_value(text, "pid=", got, (int)sizeof(got)) || strcmp(got, want) != 0)
        return 0;   // a newer run's record (an update started the next one at once)
    if (instance_running())
        return 0;   // a new Aimon runs and sets the pointer and the touchpad itself
    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);
    tp = !strstr(text, "touchpad=1") ? "" : touchpad_force_on() ? ", touchpad on" : ", the touchpad did not come on";
    // 1 = End task or taskkill, 0xFFFFFFFF = PowerShell Stop-Process, 0xCFFFFFFF = closed by Windows as hung,
    // 0xC00000FD = a stack overflow
    if (code == GUARD_HUNG_CODE)
        _snprintf(how, sizeof(how) - 1, "hung (no message taken for about %d s), ended",
                  GUARD_HUNG_CHECKS * GUARD_CHECK_MS / 1000);
    else
        _snprintf(how, sizeof(how) - 1, code > 0xFFFF ? "exit code 0x%08lX" : "exit code %lu", (unsigned long)code);
    how[sizeof(how) - 1] = '\0';
    revived = run_value(text, "revived=", got, (int)sizeof(got)) ? strtoul(got, NULL, 10) : 0;
    revived = lived >= REVIVE_CALM_S ? 1 : revived + 1;
    if (GetSystemMetrics(SM_SHUTTINGDOWN))
        again = "not started again: Windows is shutting down";
    else if (revived > REVIVE_MAX)
        again = "not started again: it ended 3 times in a row within 10 minutes";
    else {
        Sleep(REVIVE_DELAY_MS);
        if (instance_running())
            again = "a new Aimon was already starting";
    }
    if (!again) {
        n = GetModuleFileNameW(NULL, exe, APP_PATH_MAX);
        _snwprintf(cmd, APP_PATH_MAX + 47, L"\"%ls\" " REVIVE_ARG L" %lu", exe, revived);
        cmd[APP_PATH_MAX + 47] = L'\0';
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        // Suspended until the note is in the record, which the new run reads at its start.
        if (n > 0 && n < APP_PATH_MAX &&
            CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) {
            _snprintf(line, sizeof(line) - 1, "guard=%s after %lu s; cursors back%s; started Aimon again\r\n",
                      how, lived, tp);
            line[sizeof(line) - 1] = '\0';
            if (code == GUARD_HUNG_CODE && stuck[0])
                guard_note(run_path, stuck);
            guard_note(run_path, line);
            ResumeThread(pi.hThread);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 0;
        }
        again = "could not start Aimon again";
    }
    _snprintf(line, sizeof(line) - 1, "guard=%s after %lu s; cursors back%s; %s\r\n", how, lived, tp, again);
    line[sizeof(line) - 1] = '\0';
    if (code == GUARD_HUNG_CODE && stuck[0])
        guard_note(run_path, stuck);
    guard_note(run_path, line);
    return 0;
}

// The command line of a guard or its launcher: TRUE (and *code) when this process is one and is done.
static BOOL guard_main(int *code)
{
    static WCHAR exe[APP_PATH_MAX], cmd[APP_PATH_MAX * 2 + 64];
    int     argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL    launch, guard;

    *code = 0;
    if (!argv)
        return FALSE;
    if (argc >= 2 && lstrcmpiW(argv[1], PROBE_ARG) == 0) {
        LocalFree(argv);
        return TRUE;   // the update's first start of a download (update.c probe_new_exe)
    }
    launch = argc >= 4 && lstrcmpiW(argv[1], GUARD_LAUNCH_ARG) == 0;
    guard = argc >= 4 && lstrcmpiW(argv[1], GUARD_ARG) == 0;
    if (guard) {
        *code = guard_run((DWORD)wcstoul(argv[2], NULL, 10), argv[3]);
    } else if (launch) {
        STARTUPINFOW        si;
        PROCESS_INFORMATION pi;
        DWORD n = GetModuleFileNameW(NULL, exe, APP_PATH_MAX);

        if (n > 0 && n < APP_PATH_MAX) {
            _snwprintf(cmd, APP_PATH_MAX * 2 + 63, L"\"%ls\" " GUARD_ARG L" %ls \"%ls\"", exe, argv[2], argv[3]);
            cmd[APP_PATH_MAX * 2 + 63] = L'\0';
            ZeroMemory(&si, sizeof(si));
            si.cb = sizeof(si);
            ZeroMemory(&pi, sizeof(pi));
            if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi) ||
                CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }
    LocalFree(argv);
    return guard || launch;
}

// Startup, once the run record exists: the guard for this run (through its launcher, see above).
static void guard_start(void)
{
    static WCHAR exe[APP_PATH_MAX], cmd[APP_PATH_MAX * 2 + 64];
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    DWORD n;

    if (!g_run_path[0])
        return;
    n = GetModuleFileNameW(NULL, exe, APP_PATH_MAX);
    if (n == 0 || n >= APP_PATH_MAX)
        return;
    _snwprintf(cmd, APP_PATH_MAX * 2 + 63, L"\"%ls\" " GUARD_LAUNCH_ARG L" %lu \"%ls\"", exe,
               (unsigned long)GetCurrentProcessId(), g_run_path);
    cmd[APP_PATH_MAX * 2 + 63] = L'\0';
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        app_log(L"main: the guard could not start (%lu)", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// The input thread stopped answering (input_watchdog_tick): Windows has dropped its hook, the MOUSE pill hangs
// where it was, CapsLock is no longer kept off and the touchpad stays off, so nothing steers the pointer. A
// fresh Aimon ("--recover <s>", which waits for this one like an update) takes over; this one quits as
// usual, which puts the touchpad and the cursors back, and is ended after RECOVER_QUIT_MS if the stuck thread
// holds the quit up (the guard and the new run then put them back).
#define RECOVER_QUIT_MS 15000
static BOOL g_input_stalled;

static DWORD WINAPI recover_deadline(LPVOID param)
{
    (void)param;
    Sleep(RECOVER_QUIT_MS);
    TerminateProcess(GetCurrentProcess(), 3);
    return 0;
}

// The new Aimon of input_stalled: it waits for this one's quit (or the deadline's end) like an update's.
static BOOL recover_wait_for_old(HANDLE mutex)
{
    DWORD w;

    if (!has_arg(RECOVER_ARG))
        return FALSE;
    w = WaitForSingleObject(mutex, RECOVER_QUIT_MS + 15000);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

// "--recover <s>": how long the last run's input thread was silent.
static unsigned long recover_seconds(void)
{
    return arg_number(RECOVER_ARG);
}

static void input_stalled(DWORD silent_ms)
{
    static WCHAR exe[APP_PATH_MAX], cmd[APP_PATH_MAX + 64];
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    HANDLE t;
    DWORD  n;
    BOOL   started = FALSE;
    WCHAR  where[200];

    if (g_input_stalled)
        return;
    g_input_stalled = TRUE;
    KillTimer(g_main_wnd, INPUT_WATCH_TIMER);
    input_stall_where(where, 200);
    log_always(L"main: the input thread has not answered for %lu s (the hook, the MOUSE pill and the CapsLock "
               L"check live there; %ls); starting a new Aimon, built " __DATE__ L" " __TIME__,
               (unsigned long)(silent_ms / 1000), where);
    // The deadline before the start: CreateProcess holds this thread while Windows checks a build it has not seen (a new
    // local build at our path: a minute or two, aimon_web.c web_start_thread); then the guard starts her again.
    t = CreateThread(NULL, 0, recover_deadline, NULL, 0, NULL);
    if (t)
        CloseHandle(t);
    n = GetModuleFileNameW(NULL, exe, APP_PATH_MAX);
    if (n > 0 && n < APP_PATH_MAX) {
        _snwprintf(cmd, APP_PATH_MAX + 63, L"\"%ls\" " RECOVER_ARG L" %lu " NOJOB_ARG, exe,
                   (unsigned long)(silent_ms / 1000));
        cmd[APP_PATH_MAX + 63] = L'\0';
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        started = CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
        if (started) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else {
            log_always(L"main: the new Aimon did not start (%lu); quitting", GetLastError());
        }
    }
    app_quit();
}

// ---------------------------------------------------------------------------
// WinINet's connections per server
//
// Outside Internet Explorer WinINet opens at most 2 connections per HTTP/1.1 server for the whole process, and a
// request beyond them waits for one to free up. Since the API moved to the VM (2026-12-04) the presence `wait` and
// the relay `wait`, each held up to 25 s, go to the same host as every other call: they took both connections, and
// renew, claim, the menu document and the module calls queued behind them until their own 20 s timeout ("tailmon:
// send 12002" every ~25 s), so her lease ran out and she hid in place again and again (Kim 2026-12-05: "aimon not
// appears on screen"). Measured: a third request behind two slow ones finished after 9 s at the default, after
// 1.3 s at 16. Set once, before any thread opens a connection.
#ifndef INTERNET_OPTION_MAX_CONNS_PER_SERVER
#define INTERNET_OPTION_MAX_CONNS_PER_SERVER 73
#endif
#ifndef INTERNET_OPTION_MAX_CONNS_PER_1_0_SERVER
#define INTERNET_OPTION_MAX_CONNS_PER_1_0_SERVER 74
#endif
#define NET_CONNS_PER_SERVER 16

static void net_raise_connection_cap(void)
{
    DWORD n = NET_CONNS_PER_SERVER;

    if (!InternetSetOptionW(NULL, INTERNET_OPTION_MAX_CONNS_PER_SERVER, &n, sizeof(n)) ||
        !InternetSetOptionW(NULL, INTERNET_OPTION_MAX_CONNS_PER_1_0_SERVER, &n, sizeof(n)))
        log_always(L"main: WinINet kept its 2 connections per server (%lu): server calls can wait behind the "
                   L"long polls", GetLastError());
}

// ---------------------------------------------------------------------------
// DPI

typedef BOOL (WINAPI *SetDpiCtxFn)(HANDLE);
typedef HRESULT (WINAPI *SetDpiAwarenessFn)(int);
typedef BOOL (WINAPI *SetDpiAwareFn)(void);
typedef HRESULT (WINAPI *GetDpiForMonitorFn)(HMONITOR, int, UINT *, UINT *);

#define DPI_CTX_PER_MONITOR_V2 ((HANDLE)-4)
#define MDT_EFFECTIVE_DPI 0

// The manifest normally sets the awareness before this runs, so every call
// here fails with ERROR_ACCESS_DENIED / E_ACCESSDENIED. That is expected; this
// is only the fallback for an older host that ignores the manifest.
static void set_dpi_awareness(void)
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    HMODULE shcore  = LoadLibraryW(L"shcore.dll");
    SetDpiCtxFn         ctx_fn = NULL;
    SetDpiAwarenessFn   awareness_fn = NULL;
    SetDpiAwareFn       aware_fn = NULL;

    if (user32) {
        ctx_fn = (SetDpiCtxFn)(void *)GetProcAddress(
            user32, "SetProcessDpiAwarenessContext");
        aware_fn = (SetDpiAwareFn)(void *)GetProcAddress(
            user32, "SetProcessDPIAware");
    }
    if (shcore) {
        awareness_fn = (SetDpiAwarenessFn)(void *)GetProcAddress(
            shcore, "SetProcessDpiAwareness");
    }

    if (ctx_fn && ctx_fn(DPI_CTX_PER_MONITOR_V2)) {
        if (shcore)
            FreeLibrary(shcore);
        return;
    }
    if (awareness_fn && SUCCEEDED(awareness_fn(2))) {
        if (shcore)
            FreeLibrary(shcore);
        return;
    }
    if (aware_fn)
        aware_fn();
    if (shcore)
        FreeLibrary(shcore);
}

static GetDpiForMonitorFn get_dpi_for_monitor_fn(void)
{
    static GetDpiForMonitorFn fn;
    static BOOL tried;

    if (!tried) {
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        if (shcore)
            fn = (GetDpiForMonitorFn)(void *)GetProcAddress(
                shcore, "GetDpiForMonitor");
        tried = TRUE;
    }
    return fn;
}

UINT dpi_for_monitor(HMONITOR mon)
{
    GetDpiForMonitorFn fn = get_dpi_for_monitor_fn();

    if (fn && mon) {
        UINT x = 0, y = 0;
        if (SUCCEEDED(fn(mon, MDT_EFFECTIVE_DPI, &x, &y)) && x != 0)
            return x;
    }
    {
        HDC  dc = GetDC(NULL);
        UINT dpi = 96;
        if (dc) {
            dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(NULL, dc);
        }
        return dpi ? dpi : 96;
    }
}

HICON app_load_icon(int cx, int cy)
{
    return (HICON)LoadImageW(g_hinst, MAKEINTRESOURCEW(APP_ICON_ID),
                             IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR);
}

// ---------------------------------------------------------------------------
// Settings file watcher

static HANDLE g_watch_thread;
static HANDLE g_watch_stop;
static HANDLE g_watch_find;
static WCHAR  g_watch_dir[APP_PATH_MAX];
static WCHAR  g_watch_file[APP_PATH_MAX];

static BOOL read_write_time(FILETIME *ft)
{
    HANDLE h = CreateFileW(g_watch_file, FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE |
                               FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ok;
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    ok = GetFileTime(h, NULL, NULL, ft);
    CloseHandle(h);
    return ok;
}

static BOOL same_time(const FILETIME *a, const FILETIME *b)
{
    return a->dwLowDateTime == b->dwLowDateTime &&
           a->dwHighDateTime == b->dwHighDateTime;
}

static DWORD WINAPI watch_thread_proc(LPVOID param)
{
    FILETIME last;
    HANDLE   handles[2];

    (void)param;
    ZeroMemory(&last, sizeof(last));
    read_write_time(&last);

    g_watch_find = FindFirstChangeNotificationW(
        g_watch_dir, FALSE,
        FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME |
            FILE_NOTIFY_CHANGE_SIZE);
    if (g_watch_find == INVALID_HANDLE_VALUE) {
        app_log(L"settings watcher: cannot watch %s", g_watch_dir);
        g_watch_find = NULL;
        return 0;
    }
    app_log(L"settings watcher: watching %s", g_watch_dir);

    handles[0] = g_watch_stop;
    handles[1] = g_watch_find;
    for (;;) {
        DWORD w = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        FILETIME now;

        if (w == WAIT_OBJECT_0)
            break;
        if (w != WAIT_OBJECT_0 + 1)
            break;

        // Debounce: editors often produce a burst of writes.
        if (WaitForSingleObject(g_watch_stop, 300) == WAIT_OBJECT_0)
            break;

        if (read_write_time(&now) && !same_time(&last, &now)) {
            last = now;
            PostMessageW(g_main_wnd, WM_APP_RELOAD_CONFIG, 0, 0);
        }
        if (!FindNextChangeNotification(g_watch_find))
            break;
    }

    if (g_watch_find) {
        FindClose(g_watch_find);
        g_watch_find = NULL;
    }
    return 0;
}

static void start_watch_thread(void)
{
    WCHAR *slash;

    lstrcpynW(g_watch_file, config_path(), APP_PATH_MAX);
    lstrcpynW(g_watch_dir, g_watch_file, APP_PATH_MAX);
    slash = wcsrchr(g_watch_dir, L'\\');
    if (slash)
        *slash = L'\0';

    g_watch_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_watch_stop)
        return;
    g_watch_thread = CreateThread(NULL, 0, watch_thread_proc, NULL, 0, NULL);
    if (!g_watch_thread) {
        CloseHandle(g_watch_stop);
        g_watch_stop = NULL;
    }
}

static void stop_watch_thread(void)
{
    if (g_watch_stop)
        SetEvent(g_watch_stop);
    if (g_watch_thread) {
        WaitForSingleObject(g_watch_thread, 3000);
        CloseHandle(g_watch_thread);
        g_watch_thread = NULL;
    }
    if (g_watch_stop) {
        CloseHandle(g_watch_stop);
        g_watch_stop = NULL;
    }
}

// ---------------------------------------------------------------------------
// Public app helpers

// When we rewrote vim.ini ourselves (text shortcut editor, a shortcut added or deleted); the reload is quiet.
void app_config_written(void)
{
    app_reload_config(FALSE);
}

#ifndef SKF_STICKYKEYSON
#define SKF_STICKYKEYSON 0x00000001
#endif
#ifndef SKF_HOTKEYACTIVE
#define SKF_HOTKEYACTIVE 0x00000004
#endif
#ifndef SKF_CONFIRMHOTKEY
#define SKF_CONFIRMHOTKEY 0x00000008
#endif

// sticky_keys_off: Windows' Sticky Keys and its shortcut (Shift five times,
// which asks whether to turn them on) off, saved in the profile. Shift tapped
// twice opens Tailmon, so Shift is tapped often. Only when something is on:
// an unchanged setting is not written again.
static void sticky_keys_off(void)
{
    STICKYKEYS sk;
    DWORD off = SKF_STICKYKEYSON | SKF_HOTKEYACTIVE | SKF_CONFIRMHOTKEY;

    ZeroMemory(&sk, sizeof(sk));
    sk.cbSize = sizeof(sk);
    if (!g_cfg.sticky_keys_off || !g_cfg.module_vim ||
        !SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof(sk), &sk, 0) ||
        !(sk.dwFlags & off))
        return;
    sk.dwFlags &= ~off;
    if (SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof(sk), &sk,
                              SPIF_UPDATEINIFILE | SPIF_SENDCHANGE))
        app_log(L"main: Sticky Keys and their shortcut turned off (sticky_keys_off)");
}

void app_reload_config(BOOL notify)
{
    static Config tmp;   // 200 KB with 30 shortcut slots: static, never on the stack (UI thread only)
    BOOL   created = FALSE;

    if (!config_load(&tmp, &created)) {
        const WCHAR *w = config_warnings();
        app_log(L"config: reload failed");
        if (notify)
            tray_balloon(TX(T_SETTINGS_PROBLEM),
                         (w && w[0]) ? w
                                     : L"Could not read the settings file.");
        return;
    }

    // The open hints read the alphabet, the grid and refresh settings and the label colours on every key and
    // paint; a change to any of them under them gave blank or wrong labels and keys that matched nothing. They
    // close first then (a settings sync that changed none of them leaves them open).
    if (hint_is_open() &&
        (lstrcmpW(tmp.alphabet, g_cfg.alphabet) != 0 || lstrcmpW(tmp.subgrid_keys, g_cfg.subgrid_keys) != 0 ||
         tmp.subgrid != g_cfg.subgrid || tmp.cell_size != g_cfg.cell_size || tmp.font_size != g_cfg.font_size ||
         tmp.key_grid != g_cfg.key_grid || tmp.scan_refresh != g_cfg.scan_refresh ||
         tmp.keep_labels != g_cfg.keep_labels || tmp.hint_mode != g_cfg.hint_mode))
        hint_close();
    g_cfg = tmp;
    sticky_keys_off();
    snippet_editor_refresh();
    input_config_changed();
    shutdown_config_changed();
    secretary_config_changed();
    zsync_config_changed();
    tailmon_presence_config_changed();
    recorder_config_changed();
    snip_config_changed();
    notes_config_changed();
    tray_update();
    touchpad_update();
    app_log(L"config: reloaded");

    if (notify) {
        const WCHAR *w = config_warnings();
        if (w && w[0])
            tray_balloon(TX(T_SETTINGS_PROBLEM), w);
        else if (notify != RELOAD_PROBLEMS_ONLY)   // the tray's 설정 다시 읽기 only: the owner asked for it
            tray_balloon(L"Settings reloaded", L"Changes apply immediately.");
    }
}

void app_quit(void)
{
    if (g_main_wnd)
        DestroyWindow(g_main_wnd);
    else
        PostQuitMessage(0);
}

// Quitting (WM_DESTROY) stops every module in turn, each with waits of its own (threads joined for up to 2-5 s,
// a recording finished for up to 15 s). A quit once kept the main window from taking messages past the guard's
// 60 s, and the guard ended a run that was quitting as hung and started it again (vim.log 2026-12-05 05:43 and
// 2026-12-06 00:08: "main: quitting", then nothing, then "hung ... ended" 63 s later). Each step's name is kept
// in g_quit_step; one slower than QUIT_SLOW_MS gets a vim.log line whatever log says, and a quit still running
// QUIT_DEADLINE_MS after it began (RECORD_FINISH_MS more while a recording is being finished) is ended from a
// thread of its own: the cursors back, the touchpad on when we had turned it off (unless the touchpad step is
// the stuck one), the tray icon removed and the run record deleted, so the guard neither reports a hang nor
// starts her again. TerminateProcess, not ExitProcess: the stuck thread may hold the loader lock.
#define QUIT_SLOW_MS       1500
#define QUIT_DEADLINE_MS   12000
#define RECORD_FINISH_MS   15000
static const WCHAR * volatile g_quit_step;

void app_quit_step(const WCHAR *step)
{
    g_quit_step = step;
}

static DWORD WINAPI quit_deadline_thread(LPVOID arg)
{
    DWORD        ms = (DWORD)(UINT_PTR)arg;
    const WCHAR *step;

    Sleep(ms);
    step = g_quit_step;
    if (!step)
        step = L"?";
    // Not log_always: the stuck thread may be the one inside the log's lock, and this run must end regardless.
    log_unless_locked(L"main: quitting still running after %lu s, in %ls; ended here", (unsigned long)(ms / 1000),
                      step);
    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);
    if (g_run_touchpad && lstrcmpW(step, L"touchpad") != 0)
        touchpad_force_on();
    tray_remove_icon();
    run_record_clear();
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

// From the quit request on, not only from WM_DESTROY: the quit hotkey and the tray first play her farewell, and a
// UI thread stuck before WM_DESTROY had no deadline, only the guard's minute (2026-12-08 05:29: a rebuild's
// `vim_post quit`, then "hung ... ended" with no quit line). Once per run.
void app_quit_begin(void)
{
    static volatile LONG started;
    DWORD  ms;
    HANDLE t;

    if (InterlockedExchange(&started, 1))
        return;
    if (!g_quit_step)
        g_quit_step = L"farewell";
    ms = QUIT_DEADLINE_MS + (recorder_running() ? RECORD_FINISH_MS : 0);
    t = CreateThread(NULL, 0, quit_deadline_thread, (LPVOID)(UINT_PTR)ms, 0, NULL);
    if (t)
        CloseHandle(t);
}

#define QUIT_STEP(name, call)                                                                       do {                                                                                                DWORD quit_t0_ = GetTickCount();                                                                g_quit_step = (name);                                                                           call;                                                                                           quit_t0_ = GetTickCount() - quit_t0_;                                                           if (quit_t0_ >= QUIT_SLOW_MS)                                                                       log_always(L"main: quitting: %ls took %lu ms", (name), (unsigned long)quit_t0_);        } while (0)

// ---------------------------------------------------------------------------
// Main window

static UINT g_taskbar_created;

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                      LPARAM lp)
{
    if (g_taskbar_created != 0 && msg == g_taskbar_created) {
        tray_on_taskbar_created();
        return 0;
    }

    switch (msg) {
    case WM_APP_HINT_OPEN:
        secretary_dismiss();
        secretary_hint_reaction();
        hint_open();
        return 0;
    case WM_APP_HINT_PREPARE:
        hint_prepare((int)wp);
        return 0;
    case WM_APP_HINT_CLOSE:
        hint_close();
        return 0;
    case WM_APP_HINT_KEY:
        hint_on_key((UINT)wp, (UINT)lp);
        return 0;
    case WM_APP_HINT_AGAIN:
        hint_hotkey_again();
        return 0;
    case WM_APP_PAGE_ACTED:
        hint_page_acted();
        return 0;
    case WM_APP_FLUSH_DONE:
        hint_flush_done(wp != 0, (UINT)lp);
        return 0;
    case WM_APP_ELEMENTS:
        hint_on_elements((ClickList *)lp);
        return 0;
    case WM_APP_SHOW_HELP:
        help_toggle();
        return 0;
    case WM_APP_STATE_CHANGED:
        notice_state_changed();   // first: the card before the pet, the tray and the touchpad catch up
        secretary_command(SECRETARY_MODE);
        if (input_is_locked())
            secretary_dismiss();
        tray_update();
        touchpad_update();
        return 0;
    case WM_APP_NOTICE:
        notice_show((int)wp);
        return 0;
    case WM_APP_SCROLL_MARK:
        scrollmark_on_msg(lp);
        return 0;
    case WM_APP_TOUCHPAD_WAKE:
        touchpad_wake();
        return 0;
    case WM_APP_TOUCHPAD_TOGGLE:
        touchpad_toggle();
        return 0;
    case WM_APP_QUIT:
        app_log(L"main: quitting (the quit hotkey)");
        app_quit_begin();
        if (!secretary_farewell()) app_quit();
        return 0;
    case WM_TIMER:
        if (wp == SECRETARY_FAREWELL_TIMER) {
            KillTimer(hwnd, SECRETARY_FAREWELL_TIMER);
            app_quit();
            return 0;
        }
        if (wp == ZSYNC_TIMER) {
            zsync_on_timer();
            return 0;
        }
        if (wp == TAILMON_TIMER) {
            tailmon_presence_on_timer();
            return 0;
        }
        if (wp == RECORD_TIMER) {
            recorder_on_timer();
            return 0;
        }
        if (wp == PACK_TIMER) {
            aimon_packs_on_timer();
            return 0;
        }
        if (wp == PARCEL_TIMER) {
            parcel_on_timer();
            return 0;
        }
        if (wp == UPDATE_TIMER) {
            update_on_timer();
            return 0;
        }
        if (wp == INPUT_WATCH_TIMER) {
            DWORD silent = 0;
            if (input_watchdog_tick(&silent))
                input_stalled(silent);
            return 0;
        }
        break;
    case WM_APP_WEB_CODE:   // wParam 1: tools/vim_post web (opens it as the tray does)
        if (wp) aimon_web_open();
        else aimon_web_sign_in_again();
        return 0;
    case WM_APP_NOTES_OPEN:
        notes_open();
        return 0;
    case WM_APP_ADMIN_FRONT:
        tray_balloon(TX(T_ADMIN_TITLE), TX(T_ADMIN_TEXT));
        return 0;
    case WM_APP_TRAY:
        tray_on_message(wp, lp);
        return 0;
    case WM_APP_SECRETARY_MENU:
        tray_show_menu((POINT){(LONG)wp, (LONG)lp});
        return 0;
    case WM_APP_SECRETARY_TAB:
        secretary_browser_result((UINT)wp, (HWND)lp);
        return 0;
    case WM_APP_SECRETARY_TOGGLE:
        secretary_toggle_bubble();
        return 0;
    case WM_APP_SECRETARY_PAGE:
        secretary_page_result((UINT)wp, (BrowserPage *)lp);
        return 0;
    case WM_COMMAND:
        if (tray_on_command((WORD)LOWORD(wp)))
            return 0;
        break;
    case WM_APP_ALREADY_RUNNING:
        // Started again: the note alone. It opened the shortcut list too until Kim 2026-12-06 ("remove vim shortcuts
        // list when executing aimon"); the tray menu's shortcuts item and the help key still open it.
        tray_balloon(TX(T_ALREADY_TITLE),
                     TX(T_ALREADY_TEXT));
        return 0;
    case WM_APP_RELOAD_CONFIG:
        // The file changed under us (a sync from another device, a hand edit): no "Settings reloaded" note (Kim
        // 2026-12-14: no notice of a setting change); only a problem in the file is told (RELOAD_PROBLEMS_ONLY).
        app_reload_config(RELOAD_PROBLEMS_ONLY);
        return 0;
    case WM_APP_TYPE_TEXT:
        snippet_insert((const WCHAR *)lp);
        free((void *)lp);
        return 0;
    case WM_APP_UPDATE_DONE:
        update_on_done(wp);
        return 0;
    case WM_APP_ZSYNC_DONE:
        if (wp == ZLINKS_DONE_WPARAM) zlinks_on_done(lp);   // zlinks.c: the account's extra shortcuts (wParam 0 is zsync.c's)
        else zsync_on_done(lp);
        return 0;
    case WM_APP_TAILMON_DONE:
        tailmon_presence_on_done(lp);
        return 0;
    case WM_APP_TAILMON_EVENT:
        tailmon_presence_event((int)wp);
        return 0;
    case WM_APP_AIMON_DONE:
        aimon_on_done(lp);
        return 0;
    case WM_APP_RECORD_HOTKEY:
        recorder_hotkey((HWND)lp);
        return 0;
    case WM_APP_RECORD_DONE:
        recorder_on_done(lp);
        return 0;
    case WM_APP_SNIP_HOTKEY:
        if (wp) snip_close();   // Esc: never opens one that has closed meanwhile
        else snip_hotkey();
        return 0;
    case WM_APP_SNIP_DONE:
        snip_on_done(lp);
        return 0;
    case WM_APP_PACK_DONE:
        aimon_packs_on_done(lp);
        return 0;
    case WM_APP_PARCEL_DONE:
        parcel_on_done(wp, lp);
        return 0;
    case WM_APP_HANDOFF:
        handoff_on_msg(wp, lp);
        return 0;
    case WM_APP_ALARM:
        alarm_step();
        return 0;
    case WM_TIMECHANGE:
        alarm_step();
        shutdown_time_changed();
        return 0;
    case WM_CLOSE:
        // The window is never shown: this is another program asking.
        app_log(L"main: quitting (asked to close by another program)");
        app_quit();
        return 0;
    case WM_ENDSESSION:
        // Signing out or shutting down ends this run as it should; without
        // this the next start would say it was ended from outside.
        if (wp) {
            app_log(L"main: Windows is ending the session");
            alarm_session_ending();   // no alarm guard at this quit: the Task Scheduler brings it back after sign-in
            run_record_clear();
        }
        return 0;
    case WM_DESTROY:
        app_quit_begin();
        KillTimer(hwnd, INPUT_WATCH_TIMER);
        // First: a running recording is finished and saved while every window it records still exists.
        QUIT_STEP(L"snip", snip_shutdown());
        QUIT_STEP(L"recorder", recorder_shutdown());
        QUIT_STEP(L"settings watcher", stop_watch_thread());
        QUIT_STEP(L"shortcut editor", snippet_editor_close());
        // A shortcut pasted just before quitting: the user's clipboard comes back now, not 600 ms later.
        QUIT_STEP(L"clipboard", snippet_shutdown());
        QUIT_STEP(L"scheduled shutdown", shutdown_stop());
        QUIT_STEP(L"hints", hint_shutdown());
        // Stop input first: its movement thread calls into UIA until joined.
        QUIT_STEP(L"input", input_stop());
        // A stuck input thread never ran its cleanup: the pointer thread did not put the cursors back.
        if (g_input_stalled)
            SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);
        // Before the secretary shuts down: its presence helpers are still live,
        // and no UI Automation runs while Tailmon is moved off.
        QUIT_STEP(L"summon widget", aimon_widget_shutdown());
        QUIT_STEP(L"presence", tailmon_presence_stop());
        QUIT_STEP(L"packs", aimon_packs_stop());
        QUIT_STEP(L"pet", secretary_shutdown());
        QUIT_STEP(L"UI Automation", uia_stop());
        // After input_stop: the wait for the quit hotkey's keys blocks no hook.
        QUIT_STEP(L"touchpad", touchpad_stop());
        QUIT_STEP(L"notices", notice_shutdown());
        QUIT_STEP(L"scroll mark", scrollmark_shutdown());
        QUIT_STEP(L"tray", tray_shutdown());
        run_record_clear();
        g_quit_step = L"message loop end";
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// The popup menus (the tray's, a right-click on her, the recorder's choice) follow Windows' app mode, dark or light
// (Kim 2026-12-03: "improve every ui reactions and styles"; they were always light on a dark desktop). uxtheme's
// SetPreferredAppMode (ordinal 135, AllowDark) and FlushMenuThemes (136) are what Explorer and Notepad++ use; they
// have no name export, so only Windows 10 1903 (build 18362) and later get the call.
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
static void allow_dark_menus(void)
{
    typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW *);
    typedef int (WINAPI *SetModeFn)(int);
    typedef void (WINAPI *FlushFn)(void);
    OSVERSIONINFOW version = {sizeof(version), 0, 0, 0, 0, {0}};
    FARPROC fn = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    RtlGetVersionFn get_version;
    HMODULE theme;
    SetModeFn set_mode;
    FlushFn flush;
    CopyMemory(&get_version, &fn, sizeof(get_version));
    if (!get_version || get_version(&version) != 0 || version.dwMajorVersion < 10 || version.dwBuildNumber < 18362)
        return;
    theme = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!theme) return;
    fn = GetProcAddress(theme, MAKEINTRESOURCEA(135));
    CopyMemory(&set_mode, &fn, sizeof(set_mode));
    fn = GetProcAddress(theme, MAKEINTRESOURCEA(136));
    CopyMemory(&flush, &fn, sizeof(flush));
    if (!set_mode || !flush) return;
    set_mode(1);   // AllowDark: dark exactly when Windows' apps are
    flush();
}

int main(void)
{
    MSG           msg;
    HANDLE        mutex;
    BOOL          created = FALSE;
    WNDCLASSEXW   wc;
    HWND          existing;

    g_hinst = GetModuleHandleW(NULL);

    // 아이몬 메뉴's own window (aimon_web.c): its own process, nothing else of the program runs in it.
    if (has_arg(L"--web"))
        return aimon_web_main();

    // The alarm guard (aimon_alarm_guard.c): rings the alarms while no Aimon runs; no pet, no hook.
    if (has_arg(L"--alarms"))
        return alarm_guard_main();

    // A guard (or its launcher) for another run: nothing else of the program runs here.
    {
        int code;
        if (guard_main(&code))
            return code;
    }

    // Started inside the job of a program that ends its children with
    // itself: the copy outside it carries on, this one is done.
    if (leave_starters_job())
        return 0;

    // Before any thread opens a connection (see net_raise_connection_cap).
    net_raise_connection_cap();

    // 2026-11-30: vim.exe is Aimon.exe now. Started under the old name, this copy moves the program, its
    // settings and Start with Windows to the new name, starts Aimon.exe and leaves.
    if (update_take_new_name())
        return 0;

    // After an update the new exe starts while the old instance is still
    // quitting; update_wait_for_old waits for it to let go of the mutex.
    mutex = CreateMutexW(NULL, TRUE, INSTANCE_MUTEX);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS &&
        !update_wait_for_old(mutex) && !recover_wait_for_old(mutex)) {
        existing = FindWindowW(MAIN_WND_CLASS, NULL);
        if (existing)
            PostMessageW(existing, WM_APP_ALREADY_RUNNING, 0, 0);
        CloseHandle(mutex);
        return 0;
    }

    set_dpi_awareness();
    allow_dark_menus();

    // Pick the settings folder once, before any worker thread can ask for it.
    config_path();
    g_prev_filter = SetUnhandledExceptionFilter(crash_filter);

    if (!config_load(&g_cfg, &created))
        app_log(L"config: initial load failed");
    else
        config_migrate_touchpad(&g_cfg);   // the touchpad's new default reaches a file written with the old one
    app_log(L"config: settings file %s", config_path());
    app_log(L"uiaccess: %s", app_has_uiaccess()
                ? L"on (the overlay may be drawn above the Start menu, "
                  L"Search, the notification centre and banners)"
                : L"off (labels inside the Start menu, Search, the "
                  L"notification centre and banners stay hidden under "
                  L"them; see README)");

    update_cleanup();
    update_drop_old_name();
    web_client_stale(FALSE);   // a 아이몬 메뉴 window of the last run quits once hidden (it keeps the old exe open)

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = main_wnd_proc;
    wc.hInstance     = g_hinst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon         = app_load_icon(GetSystemMetrics(SM_CXICON),
                                     GetSystemMetrics(SM_CYICON));
    wc.hIconSm       = app_load_icon(GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON));
    wc.lpszClassName = MAIN_WND_CLASS;
    if (!RegisterClassExW(&wc)) {
        app_log(L"main: RegisterClassEx failed (%lu)", GetLastError());
        if (mutex)
            CloseHandle(mutex);
        return 1;
    }

    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");

    g_main_wnd = CreateWindowExW(0, MAIN_WND_CLASS, APP_NAME,
                                 WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                 CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                 NULL, NULL, g_hinst, NULL);
    if (!g_main_wnd) {
        app_log(L"main: CreateWindowEx failed (%lu)", GetLastError());
        if (mutex)
            CloseHandle(mutex);
        return 1;
    }

    hint_init(g_hinst);
    tray_init(g_main_wnd);
    sticky_keys_off();
    // After the tray: how the last run ended may need a balloon.
    run_record_start();
    guard_start();

    if (!input_start()) {
        MessageBoxW(NULL,
                    L"The keyboard hook could not be installed, so Aimon's Vim keys "
                    L"cannot work.\n\nAnother program may be blocking it. Try "
                    L"again, or restart Windows.",
                    APP_NAME, MB_OK | MB_ICONERROR);
        app_log(L"input: keyboard hook could not be installed");
        DestroyWindow(g_main_wnd);
        if (mutex)
            CloseHandle(mutex);
        return 1;
    }
    // The input thread must keep answering (input_watchdog_tick); a stuck one restarts Aimon (input_stalled).
    SetTimer(g_main_wnd, INPUT_WATCH_TIMER, 1000, NULL);
    secretary_init();
    aimon_packs_start();  // the active Aimon's form, fetched on demand (docs/SPECIES.md 8)
    aimon_net_start();   // not signed in with Google: the account window asks (docs/SERVER.md)
    zlinks_start();
    zsync_start();
    report_start();       // opt-in crash and frame-time reports (aimon_report.c; off unless the account turned them on)
    tailmon_presence_start();
    aimon_widget_init();  // the summon widget while she is on another device
    update_auto_start();  // push = live: the release replaces this exe by itself when it is newer

    // Without UI Automation only hint_mode = grid opens anything.
    if (!uia_start())
        app_log(L"uia: UI Automation unavailable, element hints disabled");

    start_watch_thread();
    shutdown_init();
    touchpad_update();
    notice_state_changed();   // the states at start: later changes are noticed, these are not
    notice_warm();            // the fonts, soon after start: the first card as quick as the rest

    if (created) {
        WCHAR hint[64], mode[64], text[512];
        format_hotkey(&g_cfg.hint_hotkey, hint, 64);
        format_key(g_cfg.mouse_mode_key, mode, 64);
        _snwprintf(text, 511,
                   TX(T_RUNNING_TEXT),
                   hint, mode);
        text[511] = L'\0';
        tray_balloon(TX(T_RUNNING_TITLE), text);
    }
    if (update_restarted())
        tray_balloon(TX(T_UPD_TITLE), TX(T_UPD_DONE));
    if (has_arg(RECOVER_ARG)) {
        WCHAR text[400];
        _snwprintf(text, 399, TX(T_STALL_TEXT), (unsigned long)recover_seconds());
        text[399] = L'\0';
        tray_balloon(TX(T_STALL_TITLE), text);
    }
    if (config_warnings()[0])
        tray_balloon(TX(T_SETTINGS_PROBLEM), config_warnings());

    // Which build is running (also in the help window's title).
    app_log(L"main: started, built " __DATE__ L" " __TIME__);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (snippet_editor_dialog_message(&msg) ||
            aimon_pair_message(&msg) ||
            alarm_ring_message(&msg) ||
            shutdown_dialog_message(&msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (mutex)
        CloseHandle(mutex);
    return (int)msg.wParam;
}

// Whether Windows gave this process UIAccess: the build with uiAccess="true"
// in its manifest (make uiaccess), signed by a certificate the machine trusts
// and started from Program Files (tools/uiaccess_setup.ps1). Then a topmost
// window of ours sits above the Start menu, Search, the notification centre
// and notification banners, which otherwise cover the hint overlay, and the
// keyboard hook and clicks reach administrator windows. TokenUIAccess is 26
// in TOKEN_INFORMATION_CLASS; the number keeps old MinGW.org headers happy.
BOOL app_has_uiaccess(void)
{
    static int known = -1;
    HANDLE token;
    DWORD ui = 0;
    DWORD size = 0;

    if (known < 0) {
        known = 0;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            if (GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)26, &ui,
                                    sizeof(ui), &size) && ui)
                known = 1;
            CloseHandle(token);
        }
    }
    return known > 0;
}
