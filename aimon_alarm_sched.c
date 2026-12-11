// aimon_alarm_sched.c - the backstop of the alarm guard (docs/SERVER.md "알람"): a per-user Windows Task Scheduler task
// "Aimon alarms" that starts `Aimon.exe --alarms` at the next alarm times and at every sign-in, so an alarm still rings after the
// guard was ended from outside, after a crash and after a restart. No administrator rights: the task runs as the signed-in user,
// only while that user is signed in (a signed-out Windows rings nothing). With [modules] alarm_wake the task wakes the PC.
//
// schtasks.exe does the work, always from the alarm worker thread (never the UI thread) and never for longer than SCHED_WAIT_MS.

#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define SCHED_WAIT_MS   5000
#define SCHED_LEAD_MS   15000            // the guard starts this long before the time, to be up and listening at it
#define SCHED_XML_CCH   (24 * 1024)

// The program to start: this one, under the name it has in the folder (a swap or an update renames the running file to .old).
BOOL alarm_exe_path(WCHAR *out, int cch)
{
    DWORD n = GetModuleFileNameW(NULL, out, (DWORD)cch);
    size_t len;
    if (n == 0 || n >= (DWORD)cch) return FALSE;
    len = wcslen(out);
    if (len > 4 && (_wcsicmp(out + len - 4, L".old") == 0 || _wcsicmp(out + len - 4, L".new") == 0)) {
        WCHAR trimmed[MAX_PATH * 2];
        lstrcpynW(trimmed, out, (int)len - 3);
        if (GetFileAttributesW(trimmed) != INVALID_FILE_ATTRIBUTES) lstrcpynW(out, trimmed, cch);
    }
    return TRUE;
}

static void xml_text(WCHAR *out, int cch, int *n, const WCHAR *s)
{
    for (; *s && *n < cch - 8; ++s) {
        switch (*s) {
        case L'&': *n += _snwprintf(out + *n, (size_t)(cch - *n), L"&amp;"); break;
        case L'<': *n += _snwprintf(out + *n, (size_t)(cch - *n), L"&lt;"); break;
        case L'>': *n += _snwprintf(out + *n, (size_t)(cch - *n), L"&gt;"); break;
        default: out[(*n)++] = *s; out[*n] = 0; break;
        }
    }
}

// The task's XML: one TimeTrigger per time (local clock, YYYY-MM-DDTHH:MM:SS), a LogonTrigger (`logon`), nothing else that needs rights.
// Exported for tools/alarm_sched_test.c. Returns the length, 0 when `cch` is too small.
int alarm_sched_xml(WCHAR *out, int cch, const SYSTEMTIME *local, int n, BOOL wake, BOOL logon, const WCHAR *exe, const WCHAR *user)
{
    int len = 0, i, r;
    out[0] = 0;
#define ADD(...) do { r = _snwprintf(out + len, (size_t)(cch - len), __VA_ARGS__); if (r < 0 || r >= cch - len) { out[0] = 0; return 0; } len += r; } while (0)
    ADD(
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>Aimon alarms: rings the alarms while Aimon is closed.</Description></RegistrationInfo>\r\n"
        L"<Triggers>\r\n");
    if (logon) {   // left out when a PC refuses it (alarm_sched_apply_named creates the task again without)
        ADD( L"<LogonTrigger><Enabled>true</Enabled><UserId>");
        xml_text(out, cch, &len, user);
        ADD( L"</UserId></LogonTrigger>\r\n");
    }
    for (i = 0; i < n && len < cch - 400; ++i)
        ADD(
            L"<TimeTrigger><StartBoundary>%04d-%02d-%02dT%02d:%02d:%02d</StartBoundary><Enabled>true</Enabled></TimeTrigger>\r\n",
            (int)local[i].wYear, (int)local[i].wMonth, (int)local[i].wDay, (int)local[i].wHour, (int)local[i].wMinute, (int)local[i].wSecond);
    ADD( L"</Triggers>\r\n<Principals><Principal id=\"Author\"><UserId>");
    xml_text(out, cch, &len, user);
    ADD(
        L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><AllowHardTerminate>true</AllowHardTerminate>"
        L"<StartWhenAvailable>true</StartWhenAvailable><RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>"
        L"<AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled><Hidden>true</Hidden><RunOnlyIfIdle>false</RunOnlyIfIdle>"
        L"<WakeToRun>%ls</WakeToRun><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>", wake ? L"true" : L"false");
    xml_text(out, cch, &len, exe);
    ADD( L"</Command><Arguments>--alarms --scheduled</Arguments></Exec></Actions>\r\n</Task>\r\n");
#undef ADD
    return len;
}

static BOOL run_hidden(WCHAR *cmd)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return FALSE;
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(pi.hProcess, SCHED_WAIT_MS) != WAIT_OBJECT_0) { CloseHandle(pi.hProcess); return FALSE; }
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return code == 0;
}

static void current_user(WCHAR *out, int cch)
{
    WCHAR dom[128], name[128];
    DWORD d = GetEnvironmentVariableW(L"USERDOMAIN", dom, 128), u = GetEnvironmentVariableW(L"USERNAME", name, 128);
    if (u && u < 128 && d && d < 128) _snwprintf(out, (size_t)cch, L"%ls\\%ls", dom, name);
    else if (u && u < 128) lstrcpynW(out, name, cch);
    else out[0] = 0;
    out[cch - 1] = 0;
}

// utc_ms: the times (this PC's clock, UTC ms since 1970), earliest first; none is fine (the sign-in trigger stays). n < 0 removes the
// task. Worker thread only.
// `task` is the task's name (the caller's own for tests). Returns FALSE when schtasks refused or was not found.
BOOL alarm_sched_apply_named(const WCHAR *task, const long long *utc_ms, int n, BOOL wake)
{
    static WCHAR last_task[64];
    static unsigned long long last_sig;
    unsigned long long sig = 1469598103934665603ULL;
    WCHAR exe[MAX_PATH * 2], user[300], xml[SCHED_XML_CCH], tmp[MAX_PATH + 40], cmd[MAX_PATH * 2 + 200];
    SYSTEMTIME local[8];
    BOOL ok, remove = n < 0;
    int i, len, k = 0;

    if (n < 0) n = 0;
    if (n > 8) n = 8;
    if (!alarm_exe_path(exe, MAX_PATH * 2)) return FALSE;
    for (i = 0; i < n; ++i) {
        ULARGE_INTEGER u;
        FILETIME ft, lft;
        SYSTEMTIME st;
        long long at = (utc_ms[i] - SCHED_LEAD_MS + 500) / 1000 * 1000;   // whole seconds, as the XML has them: the ms move with the clock difference and would rewrite the task on every read
        sig = (sig ^ (unsigned long long)at) * 1099511628211ULL;
        u.QuadPart = (unsigned long long)at * 10000ULL + 116444736000000000ULL;
        ft.dwLowDateTime = u.LowPart;
        ft.dwHighDateTime = u.HighPart;
        if (FileTimeToLocalFileTime(&ft, &lft) && FileTimeToSystemTime(&lft, &st)) local[k++] = st;
    }
    n = k;
    sig = (sig ^ (remove ? 11ULL : wake ? 7ULL : 3ULL)) * 1099511628211ULL;
    for (i = 0; exe[i]; ++i) sig = (sig ^ (unsigned long long)exe[i]) * 1099511628211ULL;
    if (last_sig == sig && wcscmp(last_task, task) == 0) return TRUE;   // as it was left

    if (remove) {
        _snwprintf(cmd, MAX_PATH * 2 + 199, L"schtasks.exe /Delete /TN \"%ls\" /F", task);
        cmd[MAX_PATH * 2 + 198] = 0;
        run_hidden(cmd);   // not there is as good as gone
        lstrcpynW(last_task, task, 64);
        last_sig = sig;
        return TRUE;
    }
    current_user(user, 300);
    {
        HANDLE f;
        DWORD wrote = 0, dir = GetTempPathW(MAX_PATH, tmp);
        WORD bom = 0xFEFF;
        int logon;
        if (dir == 0 || dir >= MAX_PATH - 24) return FALSE;
        _snwprintf(tmp + dir, 24, L"aimon-alarms-task.xml");
        tmp[MAX_PATH + 39] = 0;
        for (logon = 1, ok = FALSE; logon >= 0 && !ok; --logon) {   // with the sign-in trigger; a PC that refuses it gets the task without (the times alone)
            len = alarm_sched_xml(xml, SCHED_XML_CCH, local, n, wake, logon != 0, exe, user);
            if (!len) return FALSE;
            f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (f == INVALID_HANDLE_VALUE) return FALSE;
            ok = WriteFile(f, &bom, 2, &wrote, NULL) && WriteFile(f, xml, (DWORD)len * sizeof(WCHAR), &wrote, NULL);
            CloseHandle(f);
            if (!ok) { DeleteFileW(tmp); return FALSE; }
            _snwprintf(cmd, MAX_PATH * 2 + 199, L"schtasks.exe /Create /TN \"%ls\" /XML \"%ls\" /F", task, tmp);
            cmd[MAX_PATH * 2 + 198] = 0;
            ok = run_hidden(cmd);
            if (!ok && logon) app_log(L"alarm: the Task Scheduler refused the sign-in trigger; trying the times alone");
        }
        DeleteFileW(tmp);
    }
    if (ok) { lstrcpynW(last_task, task, 64); last_sig = sig; }
    return ok;
}

BOOL alarm_sched_apply(const long long *utc_ms, int n, BOOL wake)
{
    return alarm_sched_apply_named(L"Aimon alarms", utc_ms, n, wake);
}
