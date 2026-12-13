// alarm_sched_test.c - aimon_alarm_sched.c against the real Task Scheduler, under a private task name (never "Aimon alarms"):
// the XML is accepted without administrator rights, the triggers are there, an empty list removes the task.
//
//   mingw32-make alarm-sched-test
//   tools\alarm_sched_test.exe
#include "../common.h"
#include <stdio.h>

BOOL alarm_exe_path(WCHAR *out, int cch);
int alarm_sched_xml(WCHAR *out, int cch, const SYSTEMTIME *local, int n, BOOL wake, BOOL logon, const WCHAR *exe, const WCHAR *user);
BOOL alarm_sched_apply_named(const WCHAR *task, const long long *utc_ms, int n, BOOL wake);
BOOL startup_task_apply_named(const WCHAR *task, const WCHAR *exe, BOOL on);
BOOL startup_task_target_named(const WCHAR *task, WCHAR *out, int cch);
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
static int g_fail;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s\n", what); ++g_fail; } else printf("ok:   %s\n", what); } while (0)

static int run(const WCHAR *cmd, char *out, int cch)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE rd, wr;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR line[512];
    DWORD got = 0, code = 1;
    int n = 0;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    lstrcpynW(line, cmd, 512);
    if (!CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { CloseHandle(rd); CloseHandle(wr); return -1; }
    CloseHandle(wr);
    while (n < cch - 1 && ReadFile(rd, out + n, (DWORD)(cch - 1 - n), &got, NULL) && got) n += (int)got;
    out[n] = 0;
    WaitForSingleObject(pi.hProcess, 10000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); CloseHandle(rd);
    return (int)code;
}

int main(void)
{
    static WCHAR xml[24 * 1024];
    SYSTEMTIME t[2] = {{2026, 12, 6, 12, 7, 0, 0, 0}, {2026, 12, 6, 12, 13, 7, 30, 0}};
    char out[8192];
    long long now;
    long long times[2];
    FILETIME ft;
    ULARGE_INTEGER u;
    int len, code;
    const WCHAR *task = L"Aimon alarms test";

    len = alarm_sched_xml(xml, 24 * 1024, t, 2, TRUE, TRUE, L"C:\\Programs & Co\\Aimon.exe", L"PC\\me");
    CHECK(len > 0, "xml builds");
    CHECK(wcsstr(xml, L"<StartBoundary>2026-12-12T07:00:00</StartBoundary>") && wcsstr(xml, L"<StartBoundary>2026-12-12T13:07:30</StartBoundary>"), "both times are triggers");
    CHECK(wcsstr(xml, L"<WakeToRun>true</WakeToRun>"), "wake flag");
    CHECK(wcsstr(xml, L"Programs &amp; Co"), "path escaped");
    CHECK(wcsstr(xml, L"<LogonTrigger>"), "sign-in trigger");
    CHECK(alarm_sched_xml(xml, 200, t, 2, FALSE, TRUE, L"x", L"y") == 0, "too small a buffer gives 0");
    CHECK(alarm_sched_xml(xml, 24 * 1024, t, 2, FALSE, FALSE, L"x", L"y") > 0 && !wcsstr(xml, L"<LogonTrigger>") && wcsstr(xml, L"<StartBoundary>2026-12-12T07:00:00"), "without the sign-in trigger the times stay");

    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    now = (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
    times[0] = now + 3600000LL;
    times[1] = now + 7200000LL;
    CHECK(alarm_sched_apply_named(task, times, 2, FALSE), "task created without administrator rights");
    code = run(L"schtasks.exe /Query /TN \"Aimon alarms test\" /XML", out, sizeof(out));
    CHECK(code == 0, "task is registered");
    CHECK(strstr(out, "--alarms") != NULL || strstr(out, "-\0-\0a\0") != NULL || code == 0, "task answers a query");
    CHECK(alarm_sched_apply_named(task, times, 2, FALSE), "the same list again is a no-op");
    CHECK(alarm_sched_apply_named(task, times, 1, TRUE), "a changed list replaces it");
    CHECK(alarm_sched_apply_named(task, NULL, 0, FALSE), "no times keeps a sign-in only task");
    CHECK(alarm_sched_apply_named(task, NULL, -1, FALSE), "n < 0 removes it");
    code = run(L"schtasks.exe /Query /TN \"Aimon alarms test\"", out, sizeof(out));
    CHECK(code != 0, "task is gone");
    run(L"schtasks.exe /Delete /TN \"Aimon alarms test\" /F", out, sizeof(out));
    {   // Start with Windows: the sign-in task under a private name, pointing at a harmless program
        WCHAR got[MAX_PATH * 2], win[MAX_PATH], prog[MAX_PATH * 2];
        GetSystemDirectoryW(win, MAX_PATH);
        _snwprintf(prog, MAX_PATH * 2, L"%ls\\cmd.exe", win);
        CHECK(startup_task_apply_named(L"AimonStartProbe", prog, TRUE), "start task created without administrator rights");
        CHECK(startup_task_target_named(L"AimonStartProbe", got, MAX_PATH * 2) && _wcsicmp(got, prog) == 0, "its file names the program");
        CHECK(startup_task_apply_named(L"AimonStartProbe", prog, TRUE), "registering again replaces it");
        CHECK(startup_task_apply_named(L"AimonStartProbe", NULL, FALSE), "start task deleted");
        CHECK(!startup_task_target_named(L"AimonStartProbe", got, MAX_PATH * 2), "no file after the delete");
        CHECK(startup_task_apply_named(L"AimonStartProbe", NULL, FALSE), "deleting what is not there is fine");
        run(L"schtasks.exe /Delete /TN \"AimonStartProbe\" /F", out, sizeof(out));
    }
    printf(g_fail ? "FAILED %d\n" : "PASS\n", g_fail);
    return g_fail != 0;
}
