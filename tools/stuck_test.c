// tools/stuck_test.c - stuck.c names where a blocked thread is (`mingw32-make stuck-test`): a thread of this process
// waits inside stuck_test_waiter, and stuck_where must name the export it waits in and that function, from this exe's
// symbol table, in that order. Prints the line it got, then PASS or FAIL.
#include "common.h"

#include <stdio.h>
#include <string.h>

static HANDLE g_never, g_ready;
static int    g_fails, g_checks;

static void check(int ok, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_fails;
        printf("FAIL: %s\n", what);
    }
}

__attribute__((noinline)) static DWORD stuck_test_waiter(void)
{
    SetEvent(g_ready);
    return WaitForSingleObject(g_never, INFINITE) + 1;   // + 1: a call, not a jump, so a return address stays
}

static DWORD WINAPI waiter_thread(LPVOID arg)
{
    (void)arg;
    return stuck_test_waiter() + 1;
}

// Another process, as the guard sees a hung Aimon: this exe copied, started with --child (its main thread waits in
// stuck_test_waiter), then renamed to .old with another build in its place, as aimon_swap.py and the update leave it.
static void child_case(void)
{
    WCHAR               self[MAX_PATH], dir[MAX_PATH], copy[MAX_PATH], old[MAX_PATH + 8], cmd[MAX_PATH + 16];
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    HANDLE              r;
    char                where[720];
    char               *wait, *mine;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    GetTempPathW(MAX_PATH, dir);
    _snwprintf(copy, MAX_PATH - 1, L"%lsstuck_child_%lu.exe", dir, (unsigned long)GetCurrentProcessId());
    copy[MAX_PATH - 1] = L'\0';
    _snwprintf(old, MAX_PATH + 7, L"%ls.old", copy);
    old[MAX_PATH + 7] = L'\0';
    _snwprintf(cmd, MAX_PATH + 15, L"\"%ls\" --child", copy);
    cmd[MAX_PATH + 15] = L'\0';
    DeleteFileW(old);
    check(CopyFileW(self, copy, FALSE), "copy for the child");
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(copy, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        check(0, "start the child");
        DeleteFileW(copy);
        return;
    }
    Sleep(700);
    // The swap: the running exe becomes .old, another build (here kernel32's file: another link stamp) takes its name.
    check(MoveFileW(copy, old), "rename the running child to .old");
    {
        WCHAR k32[MAX_PATH];
        GetSystemDirectoryW(k32, MAX_PATH);
        lstrcatW(k32, L"\\kernel32.dll");
        check(CopyFileW(k32, copy, FALSE), "another file in its place");
    }
    r = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pi.dwProcessId);
    check(r != NULL, "open the child as the guard does");
    if (r) {
        stuck_where(r, pi.dwThreadId, where, (int)sizeof(where));
        printf("child: %s\n", where);
        wait = strstr(where, "WaitForSingleObject");
        mine = strstr(where, "!stuck_test_waiter+0x");
        check(wait && mine && wait < mine, "another process: the wait, then the function from the .old file's symbols");
        CloseHandle(r);
    }
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 3000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DeleteFileW(copy);
    DeleteFileW(old);
}

int main(int argc, char **argv)
{
    char   where[720], small[48];
    char  *wait, *mine;
    DWORD  tid = 0;
    HANDLE t;
    size_t i;

    g_never = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (argc > 1 && strcmp(argv[1], "--child") == 0)
        return (int)stuck_test_waiter();   // waits until the parent ends it
    t = CreateThread(NULL, 0, waiter_thread, NULL, 0, &tid);
    if (!g_never || !g_ready || !t) {
        printf("FAIL: setup\n");
        return 1;
    }
    WaitForSingleObject(g_ready, 5000);
    Sleep(300);   // into the wait

    stuck_where(GetCurrentProcess(), tid, where, (int)sizeof(where));
    printf("%s\n", where);
    wait = strstr(where, "WaitForSingleObject");
    mine = strstr(where, "!stuck_test_waiter+0x");
    check(strncmp(where, "at ", 3) == 0, "the line starts with the place it stopped");
    check(wait != NULL, "names the export it waits in (WaitForSingleObject...)");
    check(mine != NULL, "names the waiting function from the exe's symbol table");
    check(wait && mine && wait < mine, "nearest first: the wait before the function that called it");
    check(strstr(where, "!waiter_thread+0x") != NULL, "names the function under it too");

    // A short buffer: cut, never overrun.
    memset(small, 'x', sizeof(small));
    stuck_where(GetCurrentProcess(), tid, small, 32);
    check(strlen(small) < 32, "a 32-byte buffer holds a terminated line");
    for (i = 33; i < sizeof(small); ++i)
        if (small[i] != 'x')
            break;
    check(i == sizeof(small), "nothing written past the buffer");

    // A thread that does not exist.
    stuck_where(GetCurrentProcess(), 4, where, (int)sizeof(where));
    check(strncmp(where, "its thread could not be opened", 30) == 0, "a missing thread says so");

    SetEvent(g_never);
    WaitForSingleObject(t, 2000);
    child_case();
    printf("%s: %d of %d checks\n", g_fails ? "FAIL" : "PASS", g_checks - g_fails, g_checks);
    return g_fails != 0;
}
