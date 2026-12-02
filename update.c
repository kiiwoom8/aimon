// update.c - self-update, silent by itself and from the menu: downloads the latest release's
// Aimon.exe from GitHub on a worker thread, swaps it in and restarts. Also the
// one-time move from the old name (update_take_new_name): until 2026-11-30 the
// program was vim.exe in the repository kiiwoom8/v (now kiiwoom8/aimon).
//
// A running exe cannot be overwritten or deleted, but it can be renamed. So
// the download goes to "<exe>.new"; the running exe becomes "<exe>.old", the
// new file takes its name (the Run value and vim.ini keep working), and the
// new process starts with --updated. It waits for this instance's mutex
// (main.c) and deletes "<exe>.old" once this process has gone.
//
// Silent update (2026-12-03, push = live on the PC as on the phone): 2 minutes after start and every 3 hours the
// release's Aimon.exe.sha256 ("<sha256> <commit time>", written by release.yml) is read. When it names another exe
// than this one and a newer commit than this build's (AIMON_BUILD_TIME, from the Makefile; 0 = unknown), the exe is
// downloaded and verified against that hash, and installed once the PC has been idle for a minute (not while a
// recording runs). Nothing is shown unless it fails twice in a row (then a log line only).

#include "common.h"
#include "version.h"

#include <basetyps.h>
#include <shellapi.h>
#include <shlobj.h>
#ifndef SHGFP_TYPE_CURRENT
#define SHGFP_TYPE_CURRENT 0
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wininet.h>

#ifndef INTERNET_FLAG_PRAGMA_NOCACHE
#define INTERNET_FLAG_PRAGMA_NOCACHE 0x00000100
#endif
#ifndef INTERNET_FLAG_NO_UI
#define INTERNET_FLAG_NO_UI 0x00000200
#endif

#define UPDATE_URL    L"https://github.com/kiiwoom8/aimon/releases/latest/download/Aimon.exe"
#define STAMP_URL     L"https://github.com/kiiwoom8/aimon/releases/latest/download/Aimon.exe.sha256"
#ifndef AIMON_BUILD_TIME
#define AIMON_BUILD_TIME 0    // the build's commit time (Makefile); 0 = unknown: any other release is newer
#endif
#define AUTO_FIRST_MS   (2 * 60 * 1000)
#define AUTO_EVERY_MS   (3 * 60 * 60 * 1000)
#define AUTO_IDLE_MS    (60 * 1000)    // install only after this long without input
#define AUTO_RETRY_MS   (30 * 1000)    // a ready update looks for idle this often
#define RELEASE_PAGE  L"https://github.com/kiiwoom8/aimon/releases/latest"
#define NEW_EXE_NAME  L"Aimon.exe"
#define OLD_EXE_NAME  L"vim.exe"
#define RUN_KEY_PATH  L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define UPDATED_ARG   L"--updated"

#define UPDATE_TIMEOUT_MS   30000
#define UPDATE_MIN_BYTES    4096
#define UPDATE_MAX_BYTES    (64u * 1024u * 1024u) // 32 MiB before 2026-11-30
// The old instance shuts its threads down with 3 s waits each; give it room.
#define UPDATE_WAIT_OLD_MS  30000
// Right after an update the old process may still be unmapping its exe.
#define OLD_DELETE_TRIES    20
#define OLD_DELETE_WAIT_MS  100

enum { UPDATE_FAILED = 0, UPDATE_SAME = 1, UPDATE_READY = 2 };

static volatile LONG g_running;     // a download is in progress
static volatile LONG g_quiet;       // the running check is the silent one (no balloons, no dialog)
static BOOL          g_ready_quiet; // a silent update is downloaded and waits for an idle minute
static char          g_want_sha[65];// the release's hash the silent download must match
static int           g_restarted = -1;  // -1 = command line not parsed yet
static BOOL          g_paths_ready;
static WCHAR         g_exe_path[APP_PATH_MAX];
static WCHAR         g_new_path[APP_PATH_MAX];
static WCHAR         g_old_path[APP_PATH_MAX];
static WCHAR         g_cmd_line[APP_PATH_MAX];
// Written by the worker before it posts WM_APP_UPDATE_DONE, read after.
static WCHAR         g_error[1024];

// ---------------------------------------------------------------------------
// Helpers

static void set_error(const WCHAR *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    _vsnwprintf(g_error, 1023, fmt, ap);
    g_error[1023] = L'\0';
    va_end(ap);
    app_log(L"update: %s", g_error);
}

// WinINet keeps the text for its own codes (12000-12999) in wininet.dll.
static void error_text(DWORD err, WCHAR *buf, int cch)
{
    DWORD n = 0;

    if (err >= 12000 && err <= 12999)
        n = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE |
                               FORMAT_MESSAGE_IGNORE_INSERTS,
                           GetModuleHandleW(L"wininet.dll"), err, 0, buf,
                           (DWORD)cch, NULL);
    if (n == 0)
        n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM |
                               FORMAT_MESSAGE_IGNORE_INSERTS,
                           NULL, err, 0, buf, (DWORD)cch, NULL);
    if (n == 0 || n >= (DWORD)cch) {
        _snwprintf(buf, cch - 1, L"error %lu", err);
        buf[cch - 1] = L'\0';
        return;
    }
    while (n > 0 && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' ||
                     buf[n - 1] == L' ' || buf[n - 1] == L'.'))
        buf[--n] = L'\0';
}

static BOOL add_suffix(WCHAR *out, const WCHAR *path, const WCHAR *suffix)
{
    size_t n = wcslen(path), s = wcslen(suffix);

    if (n + s + 1 > APP_PATH_MAX)
        return FALSE;
    memcpy(out, path, n * sizeof(WCHAR));
    memcpy(out + n, suffix, (s + 1) * sizeof(WCHAR));
    return TRUE;
}

// Main thread only; the worker reads the paths after CreateThread.
static BOOL init_paths(void)
{
    DWORD n;

    if (g_paths_ready)
        return TRUE;
    n = GetModuleFileNameW(NULL, g_exe_path, APP_PATH_MAX);
    if (n == 0 || n >= APP_PATH_MAX)
        return FALSE;
    if (!add_suffix(g_new_path, g_exe_path, L".new") ||
        !add_suffix(g_old_path, g_exe_path, L".old"))
        return FALSE;
    g_paths_ready = TRUE;
    return TRUE;
}

// Reads a whole file of at most UPDATE_MAX_BYTES; malloc'd, NULL on failure.
static BYTE *read_all(const WCHAR *path, DWORD *size)
{
    HANDLE f;
    DWORD  n, got = 0;
    BYTE  *buf;

    // The running exe is mapped by the loader, which shares read and delete.
    f = CreateFileW(path, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return NULL;
    n = GetFileSize(f, NULL);
    if (n == INVALID_FILE_SIZE || n > UPDATE_MAX_BYTES) {
        CloseHandle(f);
        return NULL;
    }
    buf = (BYTE *)malloc(n ? n : 1);
    if (buf && (!ReadFile(f, buf, n, &got, NULL) || got != n)) {
        free(buf);
        buf = NULL;
    }
    CloseHandle(f);
    if (buf)
        *size = n;
    return buf;
}

// "MZ", and e_lfanew pointing at "PE\0\0" inside the file. Catches an HTML
// error page or a cut-off download before it replaces a working exe.
static BOOL looks_like_exe(const BYTE *p, DWORD n)
{
    DWORD pe;

    if (n < UPDATE_MIN_BYTES || p[0] != 'M' || p[1] != 'Z')
        return FALSE;
    pe = (DWORD)p[0x3c] | ((DWORD)p[0x3d] << 8) | ((DWORD)p[0x3e] << 16) |
         ((DWORD)p[0x3f] << 24);
    return pe <= n - 4 && memcmp(p + pe, "PE\0\0", 4) == 0;
}

// ---------------------------------------------------------------------------
// Worker

static BOOL download(void)
{
    HINTERNET net = NULL, url = NULL;
    HANDLE    out = INVALID_HANDLE_VALUE;
    DWORD     timeout = UPDATE_TIMEOUT_MS;
    DWORD     status = 0, expected = 0, total = 0, len;
    WCHAR     why[256];
    BYTE      buf[16384];
    BOOL      ok = FALSE;

    net = InternetOpenW(L"Aimon/" VIM_VERSION_STR,
                        INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) {
        error_text(GetLastError(), why, 256);
        set_error(L"Could not start the download: %s.", why);
        goto done;
    }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout,
                       sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout,
                       sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout,
                       sizeof(timeout));

    // GitHub redirects to its download host; WinINet follows that itself.
    url = InternetOpenUrlW(net, UPDATE_URL, NULL, 0,
                           INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                               INTERNET_FLAG_PRAGMA_NOCACHE |
                               INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI,
                           0);
    if (!url) {
        error_text(GetLastError(), why, 256);
        set_error(L"Could not connect to GitHub: %s.", why);
        goto done;
    }
    len = sizeof(status);
    if (!HttpQueryInfoW(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                        &status, &len, NULL))
        status = 0;
    if (status != 200) {
        set_error(L"GitHub answered %lu instead of the file.", status);
        goto done;
    }
    len = sizeof(expected);
    if (!HttpQueryInfoW(url,
                        HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER,
                        &expected, &len, NULL))
        expected = 0;
    if (expected > UPDATE_MAX_BYTES) {
        set_error(L"The download is too large (%lu bytes).", expected);
        goto done;
    }

    out = CreateFileW(g_new_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        error_text(err, why, 256);
        set_error(err == ERROR_ACCESS_DENIED
                      ? L"Could not write %s: %s. The folder may be "
                        L"read-only (for example under Program Files)."
                      : L"Could not write %s: %s.",
                  g_new_path, why);
        goto done;
    }

    for (;;) {
        DWORD got = 0, wrote = 0;

        if (!InternetReadFile(url, buf, sizeof(buf), &got)) {
            error_text(GetLastError(), why, 256);
            set_error(L"The download stopped: %s.", why);
            goto done;
        }
        if (got == 0)
            break;
        total += got;
        if (total > UPDATE_MAX_BYTES) {
            set_error(L"The download is too large.");
            goto done;
        }
        if (!WriteFile(out, buf, got, &wrote, NULL) || wrote != got) {
            error_text(GetLastError(), why, 256);
            set_error(L"Could not write %s: %s.", g_new_path, why);
            goto done;
        }
    }
    if (expected != 0 && total != expected) {
        set_error(L"The download is incomplete (%lu of %lu bytes).", total,
                  expected);
        goto done;
    }
    app_log(L"update: downloaded %lu bytes", total);
    ok = TRUE;

done:
    if (out != INVALID_HANDLE_VALUE)
        CloseHandle(out);
    if (url)
        InternetCloseHandle(url);
    if (net)
        InternetCloseHandle(net);
    return ok;
}

static int check_download(void)
{
    BYTE *fresh, *mine;
    DWORD fresh_n = 0, mine_n = 0;
    int   result;

    fresh = read_all(g_new_path, &fresh_n);
    if (!fresh) {
        set_error(L"Could not read the downloaded file back.");
        return UPDATE_FAILED;
    }
    if (!looks_like_exe(fresh, fresh_n)) {
        free(fresh);
        set_error(L"The download is not a Windows program.");
        return UPDATE_FAILED;
    }
    // Unreadable running exe: install anyway, the user asked for the latest.
    mine = read_all(g_exe_path, &mine_n);
    result = (mine && mine_n == fresh_n && memcmp(mine, fresh, fresh_n) == 0)
                 ? UPDATE_SAME
                 : UPDATE_READY;
    free(mine);
    free(fresh);
    return result;
}

// The release's stamp ("<sha256 hex> <commit time>"): TRUE when it names a newer build than this one.
static BOOL stamp_newer(char sha[65])
{
    HINTERNET net = NULL, url = NULL;
    DWORD timeout = UPDATE_TIMEOUT_MS, status = 0, len = sizeof(status), got = 0, n = 0;
    char text[160];
    long long when = 0;
    BYTE *mine;
    DWORD mine_n = 0;
    char own[65];
    BOOL newer = FALSE;
    int i;

    sha[0] = 0;
    net = InternetOpenW(L"Aimon/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) return FALSE;
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    url = InternetOpenUrlW(net, STAMP_URL, NULL, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                           INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0);
    if (!url || !HttpQueryInfoW(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL) ||
        status != 200)
        goto done;
    while (n < sizeof(text) - 1 && InternetReadFile(url, text + n, (DWORD)(sizeof(text) - 1 - n), &got) && got) n += got;
    text[n] = 0;
    for (i = 0; i < 64; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) goto done;
        sha[i] = c;
    }
    sha[64] = 0;
    when = _atoi64(text + 64);
    mine = read_all(g_exe_path, &mine_n);
    if (!mine) goto done;
    aimon_sha256_hex(mine, mine_n, own);
    free(mine);
    if (strcmp(own, sha) == 0) goto done;                       // the release is this exe
    if (AIMON_BUILD_TIME && when <= (long long)AIMON_BUILD_TIME) {
        app_log(L"update: the release (%ld) is not newer than this build (%ld); kept", (long)when, (long)AIMON_BUILD_TIME);
        goto done;                                               // a local build from the same or a newer commit
    }
    newer = TRUE;
done:
    if (url) InternetCloseHandle(url);
    if (net) InternetCloseHandle(net);
    if (!newer) sha[0] = 0;
    return newer;
}

static DWORD WINAPI update_worker(LPVOID param)
{
    int result = UPDATE_FAILED;

    (void)param;
    if (InterlockedCompareExchange(&g_quiet, 0, 0) && !stamp_newer(g_want_sha)) {
        result = UPDATE_SAME;   // nothing newer: no download at all
    } else if (download()) {
        result = check_download();
        if (result == UPDATE_READY && g_want_sha[0]) {   // the silent one installs only the exe the stamp names
            DWORD n = 0;
            BYTE *fresh = read_all(g_new_path, &n);
            char got[65];
            if (!fresh) result = UPDATE_FAILED;
            else {
                aimon_sha256_hex(fresh, n, got);
                free(fresh);
                if (strcmp(got, g_want_sha) != 0) {
                    set_error(L"The download does not match the release's hash.");
                    result = UPDATE_FAILED;
                }
            }
        }
    }
    if (result != UPDATE_READY)
        DeleteFileW(g_new_path);
    app_log(L"update: %s", result == UPDATE_READY  ? L"new version downloaded"
                           : result == UPDATE_SAME ? L"already up to date"
                                                   : L"failed");
    // g_running stays set until update_on_done, so no second download can
    // overwrite the file being installed.
    if (!PostMessageW(g_main_wnd, WM_APP_UPDATE_DONE, (WPARAM)result, 0)) {
        DeleteFileW(g_new_path);
        InterlockedExchange(&g_running, 0);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Install (main thread)

static BOOL install_and_restart(void)
{
    static WCHAR        dir[APP_PATH_MAX];
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    WCHAR              *slash;
    WCHAR               why[256];
    DWORD               err;

    if (wcslen(g_exe_path) + wcslen(UPDATED_ARG) + 4 > APP_PATH_MAX) {
        set_error(L"The program's path is too long to restart it.");
        DeleteFileW(g_new_path);
        return FALSE;
    }
    if (!MoveFileExW(g_exe_path, g_old_path, MOVEFILE_REPLACE_EXISTING)) {
        error_text(GetLastError(), why, 256);
        set_error(L"Could not rename %s: %s.", g_exe_path, why);
        DeleteFileW(g_new_path);
        return FALSE;
    }
    if (!MoveFileExW(g_new_path, g_exe_path, MOVEFILE_REPLACE_EXISTING)) {
        error_text(GetLastError(), why, 256);
        set_error(L"Could not put the new version in place: %s.", why);
        MoveFileExW(g_old_path, g_exe_path, 0);
        DeleteFileW(g_new_path);
        return FALSE;
    }

    lstrcpynW(dir, g_exe_path, APP_PATH_MAX);
    slash = wcsrchr(dir, L'\\');
    if (slash)
        *slash = L'\0';
    _snwprintf(g_cmd_line, APP_PATH_MAX - 1, L"\"%s\" " UPDATED_ARG,
               g_exe_path);
    g_cmd_line[APP_PATH_MAX - 1] = L'\0';

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(g_exe_path, g_cmd_line, NULL, NULL, FALSE, 0, NULL,
                        slash ? dir : NULL, &si, &pi)) {
        err = GetLastError();
        // Put the old exe back: the next start must run something that works.
        MoveFileExW(g_exe_path, g_new_path, MOVEFILE_REPLACE_EXISTING);
        MoveFileExW(g_old_path, g_exe_path, 0);
        DeleteFileW(g_new_path);
        error_text(err, why, 256);
        set_error(L"Could not start the new version: %s.", why);
        return FALSE;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    app_log(L"update: installed, restarting");
    app_quit();
    return TRUE;
}

// ---------------------------------------------------------------------------
// Public

BOOL update_running(void)
{
    return g_running != 0;
}

void update_start(void)
{
    HANDLE thread;

    if (InterlockedCompareExchange(&g_running, 1, 0) != 0) {
        if (g_ready_quiet && g_main_wnd) {   // the silent update is ready: install it now, as asked
            g_ready_quiet = FALSE;
            KillTimer(g_main_wnd, UPDATE_TIMER);
            if (install_and_restart()) return;
            InterlockedExchange(&g_running, 0);
            return;
        }
        tray_balloon(L"Updating", L"Already downloading the update.");
        return;
    }
    g_want_sha[0] = 0;
    // The release's Aimon.exe is not signed and carries the plain manifest, so
    // it would turn the UIAccess install back into an ordinary one (and the
    // swap in Program Files needs administrator rights anyway).
    if (app_has_uiaccess()) {
        InterlockedExchange(&g_running, 0);
        MessageBoxW(NULL, L"This is the signed UIAccess install, which the "
                          L"downloaded release would replace with an "
                          L"ordinary one. To update it, build the new "
                          L"version (mingw32-make uiaccess) and run "
                          L"tools\\uiaccess_setup.ps1 again.",
                    APP_NAME, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        return;
    }
    if (!init_paths()) {
        InterlockedExchange(&g_running, 0);
        MessageBoxW(NULL, L"The program's own path could not be read, so it "
                          L"cannot be updated.",
                    APP_NAME, MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        return;
    }
    g_error[0] = L'\0';
    app_log(L"update: downloading %s", UPDATE_URL);
    thread = CreateThread(NULL, 0, update_worker, NULL, 0, NULL);
    if (!thread) {
        InterlockedExchange(&g_running, 0);
        app_log(L"update: CreateThread failed (%lu)", GetLastError());
        tray_balloon(L"Update failed", L"Could not start the download.");
        return;
    }
    CloseHandle(thread);
    tray_balloon(L"Updating", L"Downloading the latest version...");
}

// The silent update's answer (UI thread): install when the PC has been idle a minute, else wait for that.
static BOOL idle_long_enough(void)
{
    LASTINPUTINFO li;
    li.cbSize = sizeof(li);
    if (!GetLastInputInfo(&li)) return TRUE;
    return GetTickCount() - li.dwTime >= AUTO_IDLE_MS && !recorder_running();
}

static void quiet_done(WPARAM result)
{
    static int failures;
    InterlockedExchange(&g_quiet, 0);
    if (result == UPDATE_READY) {
        failures = 0;
        g_ready_quiet = TRUE;
        app_log(L"update: a newer release is downloaded; installing when the PC is idle");
        if (g_main_wnd) SetTimer(g_main_wnd, UPDATE_TIMER, idle_long_enough() ? 10 : AUTO_RETRY_MS, NULL);
        return;
    }
    InterlockedExchange(&g_running, 0);
    if (result == UPDATE_FAILED && ++failures >= 2)
        app_log(L"update: the silent update failed twice: %s", g_error[0] ? g_error : L"unknown");
}

void update_auto_start(void)
{
    if (g_main_wnd) SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_FIRST_MS, NULL);
}

// UPDATE_TIMER: the silent check, or the install of a downloaded update once the PC is idle.
void update_on_timer(void)
{
    HANDLE thread;
    if (!g_main_wnd) return;
    KillTimer(g_main_wnd, UPDATE_TIMER);
    if (g_ready_quiet) {
        if (!idle_long_enough()) { SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_RETRY_MS, NULL); return; }
        g_ready_quiet = FALSE;
        app_log(L"update: idle, installing the newer release");
        if (install_and_restart()) return;
        InterlockedExchange(&g_running, 0);
        app_log(L"update: the silent install failed: %s", g_error[0] ? g_error : L"unknown");
        SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_EVERY_MS, NULL);
        return;
    }
    SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_EVERY_MS, NULL);
    if (app_has_uiaccess() || recorder_running() || !init_paths()) return;
    if (InterlockedCompareExchange(&g_running, 1, 0) != 0) return;
    InterlockedExchange(&g_quiet, 1);
    g_error[0] = L'\0';
    g_want_sha[0] = 0;
    thread = CreateThread(NULL, 0, update_worker, NULL, 0, NULL);
    if (!thread) {
        InterlockedExchange(&g_quiet, 0);
        InterlockedExchange(&g_running, 0);
        return;
    }
    CloseHandle(thread);
}

void update_on_done(WPARAM result)
{
    WCHAR msg[1400];

    if (InterlockedCompareExchange(&g_quiet, 0, 0)) { quiet_done(result); return; }
    InterlockedExchange(&g_running, 0);
    if (result == UPDATE_SAME) {
        tray_balloon(L"Up to date", L"You already have the latest version.");
        return;
    }
    if (result == UPDATE_READY && install_and_restart())
        return;

    _snwprintf(msg, 1399,
               L"The update did not work.\n\n%s\n\nOpen the download page to "
               L"get Aimon.exe yourself?",
               g_error[0] ? g_error : L"Unknown error.");
    msg[1399] = L'\0';
    if (MessageBoxW(NULL, msg, APP_NAME,
                    MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND) == IDYES)
        ShellExecuteW(NULL, L"open", RELEASE_PAGE, NULL, NULL, SW_SHOWNORMAL);
}

BOOL update_restarted(void)
{
    if (g_restarted < 0) {
        int     argc = 0, i;
        LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);

        g_restarted = 0;
        if (argv) {
            for (i = 1; i < argc; i++)
                if (lstrcmpiW(argv[i], UPDATED_ARG) == 0)
                    g_restarted = 1;
            LocalFree(argv);
        }
    }
    return g_restarted == 1;
}

BOOL update_wait_for_old(HANDLE mutex)
{
    DWORD w;

    if (!update_restarted())
        return FALSE;
    w = WaitForSingleObject(mutex, UPDATE_WAIT_OLD_MS);
    // WAIT_ABANDONED: the old instance exited holding it; it is ours now.
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

void update_cleanup(void)
{
    int   tries = update_restarted() ? OLD_DELETE_TRIES : 1;
    int   i;
    DWORD err = 0;

    if (!init_paths())
        return;
    // A download cut off by quitting leaves a partial file.
    DeleteFileW(g_new_path);
    for (i = 0; i < tries; i++) {
        if (DeleteFileW(g_old_path))
            return;
        err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND)
            return;
        if (i + 1 < tries)
            Sleep(OLD_DELETE_WAIT_MS);
    }
    app_log(L"update: could not delete %s (%lu)", g_old_path, err);
}

// ---------------------------------------------------------------------------
// The move from vim.exe to Aimon.exe (2026-11-30)

static void dir_of(const WCHAR *path, WCHAR *dir, int cch)
{
    const WCHAR *slash = wcsrchr(path, L'\\');
    int n = slash ? (int)(slash - path) + 1 : 0;
    if (n >= cch) n = cch - 1;
    memcpy(dir, path, (size_t)n * sizeof(WCHAR));
    dir[n] = 0;
}

// old -> new in `dir` when the new one is not there yet (settings, run record, log).
static void carry_over(const WCHAR *dir, const WCHAR *old_name, const WCHAR *new_name)
{
    WCHAR from[MAX_PATH * 2], to[MAX_PATH * 2];
    _snwprintf(from, MAX_PATH * 2, L"%ls%ls", dir, old_name);
    _snwprintf(to, MAX_PATH * 2, L"%ls%ls", dir, new_name);
    from[MAX_PATH * 2 - 1] = to[MAX_PATH * 2 - 1] = 0;
    if (GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES)
        return;
    if (!MoveFileW(from, to)) CopyFileW(from, to, TRUE);
}

static BOOL contains_nocase(const WCHAR *hay, const WCHAR *needle)
{
    size_t n = wcslen(needle);
    for (; *hay; ++hay)
        if (_wcsnicmp(hay, needle, n) == 0) return TRUE;
    return FALSE;
}

// The Run value (Start with Windows) pointing at `from` now points at `to`.
static void move_run_value(const WCHAR *from, const WCHAR *to)
{
    HKEY key;
    WCHAR value[2048], want[MAX_PATH * 2 + 4];
    DWORD type = 0, size = sizeof(value) - sizeof(WCHAR);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY_PATH, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    if (RegQueryValueExW(key, APP_NAME, NULL, &type, (BYTE *)value, &size) == ERROR_SUCCESS && type == REG_SZ) {
        value[size / sizeof(WCHAR)] = 0;
        if (contains_nocase(value, from)) {
            _snwprintf(want, MAX_PATH * 2 + 4, L"\"%ls\"", to);
            want[MAX_PATH * 2 + 3] = 0;
            RegSetValueExW(key, APP_NAME, 0, REG_SZ, (const BYTE *)want, (DWORD)((wcslen(want) + 1) * sizeof(WCHAR)));
        }
    }
    RegCloseKey(key);
}

// Started as vim.exe: copy this program to Aimon.exe beside it, carry the settings file, run record and log
// over to the new names (next to the exe and in %APPDATA%\vim mouse), point Start with Windows at Aimon.exe,
// start it with the same arguments and return TRUE (the caller exits). Aimon.exe removes vim.exe once this
// process is gone (update_cleanup). Called before the single-instance mutex, so Aimon.exe takes it over.
BOOL update_take_new_name(void)
{
    static WCHAR exe[MAX_PATH * 2], dir[MAX_PATH * 2], target[MAX_PATH * 2], cmd[APP_PATH_MAX];
    WCHAR appdata[MAX_PATH], adir[MAX_PATH * 2];
    const WCHAR *base, *args;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
    BOOL quoted;

    if (n == 0 || n >= MAX_PATH * 2) return FALSE;
    base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;
    if (_wcsicmp(base, OLD_EXE_NAME) != 0) return FALSE;
    dir_of(exe, dir, MAX_PATH * 2);
    _snwprintf(target, MAX_PATH * 2, L"%ls%ls", dir, NEW_EXE_NAME);
    target[MAX_PATH * 2 - 1] = 0;
    if (!CopyFileW(exe, target, FALSE)) {
        // Aimon.exe is running or the folder is read-only: carry on as vim.exe.
        app_log(L"update: could not copy myself to %ls (%lu)", target, GetLastError());
        return FALSE;
    }
    carry_over(dir, L"vim.ini", L"Aimon.ini");
    carry_over(dir, L"vim.run", L"Aimon.run");
    carry_over(dir, L"vim.log", L"Aimon.log");
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, appdata))) {
        _snwprintf(adir, MAX_PATH * 2, L"%ls\\" APP_NAME L"\\", appdata);
        adir[MAX_PATH * 2 - 1] = 0;
        carry_over(adir, L"vim.ini", L"Aimon.ini");
        carry_over(adir, L"vim.run", L"Aimon.run");
    }
    move_run_value(exe, target);

    // the same arguments after the program name
    args = GetCommandLineW();
    quoted = *args == L'"';
    if (quoted) { ++args; while (*args && *args != L'"') ++args; if (*args) ++args; }
    else while (*args && *args != L' ' && *args != L'\t') ++args;
    _snwprintf(cmd, APP_PATH_MAX, L"\"%ls\"%ls", target, args);
    cmd[APP_PATH_MAX - 1] = 0;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(target, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        app_log(L"update: could not start %ls (%lu)", target, GetLastError());
        return FALSE;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

// Running as Aimon.exe: vim.exe beside it (and an old updater's leftovers) go, once the process that
// started this one has let go of the file.
void update_drop_old_name(void)
{
    WCHAR exe[MAX_PATH * 2], dir[MAX_PATH * 2], path[MAX_PATH * 2];
    const WCHAR *base, *names[] = {OLD_EXE_NAME, L"vim.exe.old", L"vim.exe.new"};
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
    int i, tries;

    if (n == 0 || n >= MAX_PATH * 2) return;
    base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;
    if (_wcsicmp(base, NEW_EXE_NAME) != 0) return;
    dir_of(exe, dir, MAX_PATH * 2);
    for (i = 0; i < 3; ++i) {
        _snwprintf(path, MAX_PATH * 2, L"%ls%ls", dir, names[i]);
        path[MAX_PATH * 2 - 1] = 0;
        for (tries = 0; tries < 30 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; ++tries) {
            if (DeleteFileW(path)) { app_log(L"update: removed %ls (the program is Aimon.exe now)", path); break; }
            Sleep(100);
        }
    }
}
