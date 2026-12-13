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

// ---------------------------------------------------------------------------
// Start with Windows (tray.c): a per-user task "Aimon" with only a sign-in trigger, so she starts at sign-in, not 20-30 s later
// like a Run value (Explorer starts those after the shell is up; measured 2026-12-13). Same rules as the alarm task: schtasks.exe,
// no administrator rights, worker threads only (startup_task_apply_named); reading it (startup_task_target_named) is a file read.

#define STARTUP_TASK  L"Aimon"

static int startup_task_xml(WCHAR *out, int cch, const WCHAR *exe, const WCHAR *user)
{
    WCHAR dir[MAX_PATH * 2];
    WCHAR *slash;
    int len = 0, r;
    out[0] = 0;
    lstrcpynW(dir, exe, MAX_PATH * 2);
    slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0; else dir[0] = 0;
#define ADD(...) do { r = _snwprintf(out + len, (size_t)(cch - len), __VA_ARGS__); if (r < 0 || r >= cch - len) { out[0] = 0; return 0; } len += r; } while (0)
    ADD(
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>Aimon: starts with Windows, at sign-in.</Description></RegistrationInfo>\r\n"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>");
    xml_text(out, cch, &len, user);
    ADD( L"</UserId></LogonTrigger></Triggers>\r\n<Principals><Principal id=\"Author\"><UserId>");
    xml_text(out, cch, &len, user);
    ADD(
        L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><AllowHardTerminate>true</AllowHardTerminate>"
        L"<StartWhenAvailable>false</StartWhenAvailable><RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>"
        L"<AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled><Hidden>true</Hidden><RunOnlyIfIdle>false</RunOnlyIfIdle>"
        L"<WakeToRun>false</WakeToRun><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>");
    xml_text(out, cch, &len, exe);
    ADD( L"</Command>");
    if (dir[0]) {
        ADD( L"<WorkingDirectory>");
        xml_text(out, cch, &len, dir);
        ADD( L"</WorkingDirectory>");
    }
    ADD( L"</Exec></Actions>\r\n</Task>\r\n");
#undef ADD
    return len;
}

// Registers (`on`, starting `exe`, NULL = this program) or deletes the task `task`. Returns FALSE when schtasks refused. Worker thread only.
BOOL startup_task_apply_named(const WCHAR *task, const WCHAR *exe_in, BOOL on)
{
    WCHAR exe[MAX_PATH * 2], user[300], xml[4096], tmp[MAX_PATH + 40], cmd[MAX_PATH * 2 + 200];
    HANDLE f;
    DWORD wrote = 0, dir;
    WORD bom = 0xFEFF;
    int len;
    BOOL ok;

    if (!on) {
        WCHAR t[MAX_PATH * 2];
        _snwprintf(cmd, MAX_PATH * 2 + 199, L"schtasks.exe /Delete /TN \"%ls\" /F", task);
        cmd[MAX_PATH * 2 + 198] = 0;
        ok = run_hidden(cmd);
        return ok || !startup_task_target_named(task, t, MAX_PATH * 2);   // not there is as good as gone
    }
    if (exe_in) lstrcpynW(exe, exe_in, MAX_PATH * 2);
    else if (!alarm_exe_path(exe, MAX_PATH * 2)) return FALSE;
    current_user(user, 300);
    if (!user[0]) return FALSE;
    len = startup_task_xml(xml, 4096, exe, user);
    if (!len) return FALSE;
    dir = GetTempPathW(MAX_PATH, tmp);
    if (dir == 0 || dir >= MAX_PATH - 24) return FALSE;
    _snwprintf(tmp + dir, 24, L"aimon-start-task.xml");
    tmp[MAX_PATH + 39] = 0;
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ok = WriteFile(f, &bom, 2, &wrote, NULL) && WriteFile(f, xml, (DWORD)len * sizeof(WCHAR), &wrote, NULL);
    CloseHandle(f);
    if (ok) {
        _snwprintf(cmd, MAX_PATH * 2 + 199, L"schtasks.exe /Create /TN \"%ls\" /XML \"%ls\" /F", task, tmp);
        cmd[MAX_PATH * 2 + 198] = 0;
        ok = run_hidden(cmd);
    }
    DeleteFileW(tmp);
    return ok;
}

BOOL startup_task_apply(BOOL on)
{
    return startup_task_apply_named(STARTUP_TASK, NULL, on);
}

static void xml_unescape(WCHAR *s)
{
    static const struct { const WCHAR *ent; WCHAR ch; } map[] = {
        {L"&amp;", L'&'}, {L"&lt;", L'<'}, {L"&gt;", L'>'}, {L"&quot;", L'"'}, {L"&apos;", L'\''}};
    WCHAR *w = s;
    while (*s) {
        int i, hit = 0;
        if (*s == L'&')
            for (i = 0; i < 5; ++i) {
                size_t k = wcslen(map[i].ent);
                if (wcsncmp(s, map[i].ent, k) == 0) { *w++ = map[i].ch; s += k; hit = 1; break; }
            }
        if (!hit) *w++ = *s++;
    }
    *w = 0;
}

// The program the task `task` starts, from its file under System32\Tasks (readable without rights; the registry's TaskCache is not).
// A 32-bit program on 64-bit Windows reads it through Sysnative. FALSE when there is no such task. A few KB read: fine on the UI thread.
BOOL startup_task_target_named(const WCHAR *task, WCHAR *out, int cch)
{
    WCHAR path[MAX_PATH * 2], win[MAX_PATH], text[16 * 1024];
    BYTE *raw;
    HANDLE f;
    DWORD got = 0, size;
    WCHAR *a, *b;
    int n, tcch = (int)(sizeof(text) / sizeof(WCHAR));

    if (cch <= 0) return FALSE;
    out[0] = 0;
    if (!GetWindowsDirectoryW(win, MAX_PATH)) return FALSE;
    _snwprintf(path, MAX_PATH * 2 - 1, L"%ls\\Sysnative\\Tasks\\%ls", win, task);
    path[MAX_PATH * 2 - 1] = 0;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        _snwprintf(path, MAX_PATH * 2 - 1, L"%ls\\System32\\Tasks\\%ls", win, task);
        path[MAX_PATH * 2 - 1] = 0;
    }
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    size = GetFileSize(f, NULL);
    if (size == INVALID_FILE_SIZE || size < 4 || size > sizeof(text) - 8) { CloseHandle(f); return FALSE; }
    raw = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 4);
    if (!raw) { CloseHandle(f); return FALSE; }
    if (!ReadFile(f, raw, size, &got, NULL) || got != size) { CloseHandle(f); HeapFree(GetProcessHeap(), 0, raw); return FALSE; }
    CloseHandle(f);
    if (raw[0] == 0xFF && raw[1] == 0xFE)       // UTF-16LE with a BOM, as the scheduler writes it
        lstrcpynW(text, (const WCHAR *)(raw + 2), (int)(size / 2));
    else if (raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF)
        MultiByteToWideChar(CP_UTF8, 0, (const char *)raw + 3, -1, text, tcch - 1);
    else if (raw[1] == 0)
        lstrcpynW(text, (const WCHAR *)raw, (int)(size / 2) + 1);
    else
        MultiByteToWideChar(CP_UTF8, 0, (const char *)raw, -1, text, tcch - 1);
    HeapFree(GetProcessHeap(), 0, raw);
    text[tcch - 1] = 0;
    a = wcsstr(text, L"<Command>");
    if (!a) return FALSE;
    a += 9;
    b = wcsstr(a, L"</Command>");
    if (!b) return FALSE;
    *b = 0;
    xml_unescape(a);
    while (*a == L' ' || *a == L'\t' || *a == L'\r' || *a == L'\n') ++a;
    n = (int)wcslen(a);
    while (n > 0 && (a[n - 1] == L' ' || a[n - 1] == L'\t' || a[n - 1] == L'\r' || a[n - 1] == L'\n')) a[--n] = 0;
    if (n >= 2 && a[0] == L'"' && a[n - 1] == L'"') { a[n - 1] = 0; ++a; }
    lstrcpynW(out, a, cch);
    return out[0] != 0;
}

BOOL startup_task_target(WCHAR *out, int cch)
{
    return startup_task_target_named(STARTUP_TASK, out, cch);
}
