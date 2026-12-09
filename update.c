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
// Silent update (2026-12-03, push = live on the PC as on the phone): 2 minutes after start and every hour (3 hours
// until the update card, 2026-12-03; the phone also looks hourly) the release's Aimon.exe.sha256 ("<sha256> <commit
// time>", written by release.yml) is read. When it names another exe than this one and a newer commit than this
// build's (AIMON_BUILD_TIME, from the Makefile; 0 = unknown), the exe is downloaded and verified against that hash, and
// installed once the PC has been idle for a minute (not while a recording runs). Nothing pops up.
//
// Staged rollout (2026-12-04): the stamp may carry a third word, the release's publish time in ms ("<sha256> <commit
// time> <published ms>", release.yml; an old PC reads the first two and ignores it). A silent check installs a newer
// release only once it is an hour old, so a broken build can be pulled before it reaches every PC, unless this PC has
// 먼저 받기 on ([secretary] early_update) or the user pressed 업데이트 확인. A release that waits shows as UST_HELD and the
// timer looks again when the hour is over. A relay `update` message (web/relay.py watches the releases once a minute for
// every device; tailmon_presence.c) starts the silent check now: an early PC installs about a minute after the publish.
//
// 업데이트 확인 (the private PC menu, the web page's 설정 → 이 PC card; 2026-12-03, as the phone's 이 폰 card): the
// same stamp check, now; a newer release is downloaded, verified and installed at once, a silent update that is
// already downloaded installs at once. Every check leaves a state (update_menu_json) that the menu document
// m-<device> carries to the web page: the build, the last check's time and a line such as "최신 버전이에요".

#include "common.h"
#include "aimon_text.h"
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
#include <time.h>
#include <wchar.h>
#include <wininet.h>

#ifdef AIMON_STORE
// Only the Store flavour carries this marker; release.yml's tools/check_store_build.py looks for it. (Its update line used
// to be the marker, but that text now sits in aimon_text.c's table, which both flavours compile.)
__attribute__((used)) static const char g_store_marker[] = "AIMON-STORE-FLAVOUR: no self-update";
#endif

#ifndef INTERNET_FLAG_PRAGMA_NOCACHE
#define INTERNET_FLAG_PRAGMA_NOCACHE 0x00000100
#endif
#ifndef INTERNET_FLAG_NO_UI
#define INTERNET_FLAG_NO_UI 0x00000200
#endif

// The stamp and the exe come from the same host: the first of AIMON_RELEASE_BASES (common.h) whose stamp answers.
static const WCHAR *const g_hosts[AIMON_RELEASE_HOSTS] = AIMON_RELEASE_BASES;
static volatile LONG g_host;        // the host whose stamp the last check read; download() fetches its Aimon.exe
#ifndef AIMON_BUILD_TIME
#define AIMON_BUILD_TIME 0    // the build's commit time (Makefile); 0 = unknown: any other release is newer
#endif
#define AUTO_FIRST_MS   (2 * 60 * 1000)
#define AUTO_EVERY_MS   (60 * 60 * 1000)   // a check reads the ~80-byte stamp; the exe is fetched only when newer
#define AUTO_IDLE_MS    (60 * 1000)    // install only after this long without input
#define AUTO_RETRY_MS   (30 * 1000)    // a ready update looks for idle this often
#define NEW_EXE_NAME  L"Aimon.exe"
#define OLD_EXE_NAME  L"vim.exe"
#define RUN_KEY_PATH  L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define UPDATED_ARG   L"--updated"

#define UPDATE_TIMEOUT_MS   30000
#define UPDATE_MIN_BYTES    4096
#define UPDATE_MAX_BYTES    (64u * 1024u * 1024u) // 32 MiB before 2026-11-30
// GitHub answered 404 for a file of the release while CI was replacing the release's files (2026-12-06, Kim: "github answered 404
// on update"; the files come back within seconds): both hosts are asked again after a short wait before that is reported.
#define UPDATE_RETRY_ROUNDS 3
#define UPDATE_RETRY_WAIT_MS 8000
// The old instance shuts its threads down with 3 s waits each; give it room.
#define UPDATE_WAIT_OLD_MS  30000
// Right after an update the old process may still be unmapping its exe.
#define OLD_DELETE_TRIES    20
#define OLD_DELETE_WAIT_MS  100

enum { UPDATE_FAILED = 0, UPDATE_SAME = 1, UPDATE_READY = 2 };
// The release stamp against this build (stamp_check).
enum { STAMP_ERROR = -1, STAMP_SAME = 0, STAMP_OLDER = 1, STAMP_NEWER = 2, STAMP_HELD = 3 };
#define HOLD_MS         (60 * 60 * 1000)   // a release this young waits (staged rollout), unless early or asked for
// What the web page's 이 PC card shows (update_menu_json); the names go out as "st".
enum { UST_IDLE, UST_CHECKING, UST_DOWNLOADING, UST_READY, UST_CURRENT, UST_LOCAL, UST_NO_CHECK, UST_FAILED,
       UST_UPDATED, UST_UIACCESS, UST_STORE, UST_HELD, UST_COUNT };
static const char *const g_state_names[UST_COUNT] = {
    "idle", "checking", "downloading", "ready", "current", "local", "nocheck", "failed", "updated", "uiaccess", "store", "held"};

static volatile LONG g_running;     // a check or download is in progress
static volatile LONG g_quiet;       // the running check is the silent one (no balloons; a 업데이트 확인 clears it)
static volatile LONG g_state;       // UST_*: the worker sets CHECKING/DOWNLOADING, the UI thread the rest
static volatile LONG g_stamp;       // STAMP_*: the worker's last answer, read after WM_APP_UPDATE_DONE
static volatile LONG g_forced;      // the running check is 업데이트 확인: a young release is not held back
static volatile LONG g_hold;        // STAMP_HELD: ms until the held release is an hour old
static LONG          g_before;      // the state a silent check started from (kept when it fails once)
static long          g_checked;     // UI thread: time() of the last finished check, 0 = none yet
static WCHAR         g_fail[600];   // UI thread: the failure the card shows (UST_FAILED)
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
    WCHAR     exe_url[256];
    BOOL      ok = FALSE;
    int       first = (int)InterlockedCompareExchange(&g_host, 0, 0), round, k;

    net = InternetOpenW(L"Aimon/" VIM_VERSION_STR,
                        INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) {
        error_text(GetLastError(), why, 256);
        set_error(TX(T_U_START_FAIL), why);
        goto done;
    }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout,
                       sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout,
                       sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout,
                       sizeof(timeout));

    // The host whose stamp was read first, then the other (the file the stamp names is verified by its hash afterwards, so
    // either host is safe); a 404 is a release being replaced: wait and ask again. GitHub redirects to its download host;
    // WinINet follows that itself.
    for (round = 0; round < UPDATE_RETRY_ROUNDS; ++round) {
        if (round) Sleep(UPDATE_RETRY_WAIT_MS);
        for (k = 0; k < AIMON_RELEASE_HOSTS; ++k) {
            _snwprintf(exe_url, 255, L"%lsAimon.exe", g_hosts[(first + k) % AIMON_RELEASE_HOSTS]);
            exe_url[255] = 0;
            status = 0;
            url = InternetOpenUrlW(net, exe_url, NULL, 0,
                                   INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                       INTERNET_FLAG_PRAGMA_NOCACHE |
                                       INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI,
                                   0);
            if (!url) {
                error_text(GetLastError(), why, 256);
                set_error(TX(T_U_GH_CONNECT), why);
                continue;
            }
            len = sizeof(status);
            if (!HttpQueryInfoW(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                                &status, &len, NULL))
                status = 0;
            if (status == 200)
                break;
            set_error(TX(T_U_GH_STATUS), status);
            InternetCloseHandle(url);
            url = NULL;
        }
        if (url || status != 404) break;
    }
    if (!url) goto done;
    len = sizeof(expected);
    if (!HttpQueryInfoW(url,
                        HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER,
                        &expected, &len, NULL))
        expected = 0;
    if (expected > UPDATE_MAX_BYTES) {
        set_error(TX(T_U_TOO_BIG_N), expected);
        goto done;
    }

    out = CreateFileW(g_new_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        error_text(err, why, 256);
        set_error(err == ERROR_ACCESS_DENIED
                      ? TX(T_U_WRITE_RO)
                      : TX(T_U_WRITE),
                  g_new_path, why);
        goto done;
    }

    for (;;) {
        DWORD got = 0, wrote = 0;

        if (!InternetReadFile(url, buf, sizeof(buf), &got)) {
            error_text(GetLastError(), why, 256);
            set_error(TX(T_U_CUT), why);
            goto done;
        }
        if (got == 0)
            break;
        total += got;
        if (total > UPDATE_MAX_BYTES) {
            set_error(TX(T_U_TOO_BIG));
            goto done;
        }
        if (!WriteFile(out, buf, got, &wrote, NULL) || wrote != got) {
            error_text(GetLastError(), why, 256);
            set_error(TX(T_U_WRITE), g_new_path, why);
            goto done;
        }
    }
    if (expected != 0 && total != expected) {
        set_error(TX(T_U_INCOMPLETE), total, expected);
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
        set_error(TX(T_U_REREAD));
        return UPDATE_FAILED;
    }
    if (!looks_like_exe(fresh, fresh_n)) {
        free(fresh);
        set_error(TX(T_U_NOT_EXE));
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

// ms since 1970 (the stamp's publish time is on the same clock)
static long long now_ms(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;

    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)(u.QuadPart / 10000ULL) - 11644473600000LL;
}

// The stamp's third word (after the 64 hex digits and the commit time): when the release was published, ms; 0 = none
static long long stamp_published(const char *rest)
{
    const char *p = rest;
    while (*p == ' ') p++;
    while (*p >= '0' && *p <= '9') p++;
    while (*p == ' ') p++;
    return _atoi64(p);
}

// The release's stamp ("<sha256 hex> <commit time>") against this build: STAMP_NEWER (sha = the exe to install),
// STAMP_SAME (the release is this exe), STAMP_OLDER (a local build from the same or a newer commit: kept) or
// STAMP_ERROR (g_error says why).
static int stamp_check(char sha[65])
{
    HINTERNET net = NULL, url = NULL;
    DWORD timeout = UPDATE_TIMEOUT_MS, status = 0, len = sizeof(status), got = 0, n = 0;
    char text[160];
    long long when = 0;
    BYTE *mine;
    DWORD mine_n = 0;
    char own[65];
    WCHAR why[256];
    int result = STAMP_ERROR, i, round;

    sha[0] = 0;
    net = InternetOpenW(L"Aimon/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) {
        error_text(GetLastError(), why, 256);
        set_error(TX(T_U_NO_NET), why);
        return STAMP_ERROR;
    }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    for (round = 0; round < UPDATE_RETRY_ROUNDS; ++round) {   // a 404 on both hosts is a release being replaced: ask again
        if (round) Sleep(UPDATE_RETRY_WAIT_MS);
        for (i = 0; i < AIMON_RELEASE_HOSTS; ++i) {     // the first host that answers; the last one's failure is shown
            WCHAR stamp_url[256];
            _snwprintf(stamp_url, 255, L"%lsAimon.exe.sha256", g_hosts[i]);
            stamp_url[255] = 0;
            status = 0;
            len = sizeof(status);
            url = InternetOpenUrlW(net, stamp_url, NULL, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                   INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0);
            if (!url) {
                error_text(GetLastError(), why, 256);
                set_error(TX(T_U_GH_CONNECT), why);
                continue;
            }
            if (HttpQueryInfoW(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL) && status == 200)
                break;
            set_error(TX(T_U_REL_STATUS), status);
            InternetCloseHandle(url);
            url = NULL;
        }
        if (url || status != 404) break;
    }
    if (!url)
        goto done;
    InterlockedExchange(&g_host, i);
    if (i > 0)
        app_log(L"update: %s answered", g_hosts[i]);
    while (n < sizeof(text) - 1 && InternetReadFile(url, text + n, (DWORD)(sizeof(text) - 1 - n), &got) && got) n += got;
    text[n] = 0;
    for (i = 0; i < 64; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            set_error(TX(T_U_REL_READ));
            goto done;
        }
        sha[i] = c;
    }
    sha[64] = 0;
    when = _atoi64(text + 64);
    mine = read_all(g_exe_path, &mine_n);
    if (!mine) {
        set_error(TX(T_U_EXE_READ));
        goto done;
    }
    aimon_sha256_hex(mine, mine_n, own);
    free(mine);
    if (strcmp(own, sha) == 0) {                                 // the release is this exe
        result = STAMP_SAME;
    } else if (AIMON_BUILD_TIME && when <= (long long)AIMON_BUILD_TIME) {
        app_log(L"update: the release (%ld) is not newer than this build (%ld); kept", (long)when, (long)AIMON_BUILD_TIME);
        result = STAMP_OLDER;                                    // a local build from the same or a newer commit
    } else {
        long long pub = stamp_published(text + 64), now = now_ms();
        if (pub > 0 && !g_forced && !g_cfg.secretary_early_update && now >= pub - 5 * 60 * 1000 && now < pub + HOLD_MS) {
            InterlockedExchange(&g_hold, (LONG)(pub + HOLD_MS - now));   // a clock far behind the release's does not hold it
            app_log(L"update: a newer release is out, held %ld s (staged rollout)", (long)(g_hold / 1000));
            result = STAMP_HELD;
        } else {
            result = STAMP_NEWER;
        }
    }
done:
    if (url) InternetCloseHandle(url);
    if (net) InternetCloseHandle(net);
    if (result != STAMP_NEWER) sha[0] = 0;
    return result;
}

// Windows checks a program it has never seen before it lets it start: 38-42 s on Kim's PC for every release
// (measured 2026-12-05 with never-seen copies; the same bytes again, renamed too, 0.1 s). install_and_restart starts
// the new exe on the main thread, so that check froze the pet for 40 s, long enough for Windows to call her hung
// and close her when she was clicked ("sometimes aimon disappears from pc", Kim 2026-12-05). Started once here
// ("--probe" ends at once), the download takes the check on this thread instead, and shows it starts at all.
// The check took 58-118 s for new builds on 2026-12-06 (tools/aimon_swap.py); the old 120 s limit ended the probe
// mid-check and threw the download away, so a slow day would fail every update. Waiting costs nothing on screen.
#define PROBE_WAIT_MS 600000

static BOOL probe_new_exe(void)
{
    static WCHAR        cmd[APP_PATH_MAX + 16];
    STARTUPINFOW        si;
    PROCESS_INFORMATION pi;
    WCHAR why[256];
    DWORD code = 1, w, t0 = GetTickCount();

    _snwprintf(cmd, APP_PATH_MAX + 15, L"\"%ls\" " PROBE_ARG, g_new_path);
    cmd[APP_PATH_MAX + 15] = L'\0';
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(g_new_path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        error_text(GetLastError(), why, 256);
        set_error(TX(T_U_LAUNCH), why);
        return FALSE;
    }
    CloseHandle(pi.hThread);
    w = WaitForSingleObject(pi.hProcess, PROBE_WAIT_MS);
    if (w == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    app_log(L"update: the new version's first start took %lu ms (exit code %lu)", GetTickCount() - t0, code);
    if (w != WAIT_OBJECT_0 || code != 0) {
        if (w != WAIT_OBJECT_0)
            lstrcpynW(why, L"--probe did not end", 256);
        else
            _snwprintf(why, 255, L"--probe ended with %lu", code);
        why[255] = L'\0';
        set_error(TX(T_U_LAUNCH), why);
        return FALSE;
    }
    return TRUE;
}

// Both the silent check and 업데이트 확인: the stamp first, the exe only when it names a newer one, and only the exe
// it names (its sha256) is installed.
static DWORD WINAPI update_worker(LPVOID param)
{
    int result = UPDATE_FAILED, stamp;

    (void)param;
    stamp = stamp_check(g_want_sha);
    InterlockedExchange(&g_stamp, stamp);
    if (stamp == STAMP_SAME || stamp == STAMP_OLDER || stamp == STAMP_HELD) {
        result = UPDATE_SAME;   // nothing newer (or not yet): no download at all
    } else if (stamp == STAMP_NEWER) {
        InterlockedExchange(&g_state, UST_DOWNLOADING);
        if (download()) {
            result = check_download();
            if (result == UPDATE_READY) {
                DWORD n = 0;
                BYTE *fresh = read_all(g_new_path, &n);
                char got[65];
                if (!fresh) result = UPDATE_FAILED;
                else {
                    aimon_sha256_hex(fresh, n, got);
                    free(fresh);
                    if (strcmp(got, g_want_sha) != 0) {
                        set_error(TX(T_U_HASH));
                        result = UPDATE_FAILED;
                    }
                }
            }
            if (result == UPDATE_READY && !probe_new_exe())
                result = UPDATE_FAILED;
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
        set_error(TX(T_U_PATH_LONG));
        DeleteFileW(g_new_path);
        return FALSE;
    }
    if (!MoveFileExW(g_exe_path, g_old_path, MOVEFILE_REPLACE_EXISTING)) {
        error_text(GetLastError(), why, 256);
        set_error(TX(T_U_RENAME), g_exe_path, why);
        DeleteFileW(g_new_path);
        return FALSE;
    }
    if (!MoveFileExW(g_new_path, g_exe_path, MOVEFILE_REPLACE_EXISTING)) {
        error_text(GetLastError(), why, 256);
        set_error(TX(T_U_PLACE), why);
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
        set_error(TX(T_U_LAUNCH), why);
        return FALSE;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    app_log(L"update: installed, restarting");
    app_quit();
    return TRUE;
}

// ---------------------------------------------------------------------------
// The state the web page shows (UI thread)

static void set_state(LONG st)
{
    InterlockedExchange(&g_state, st);
}

// A check finished: the time, and the state its answer leaves.
static void checked(LONG st)
{
    g_checked = (long)time(NULL);
    set_state(st);
}

static void failed(const WCHAR *why)
{
    lstrcpynW(g_fail, why && why[0] ? why : TX(T_U_UNKNOWN), 600);
    checked(UST_FAILED);
}

// The 이 PC card's line (server/web.html renderPc); "" = the page's own "새 버전이 나오면 스스로 업데이트해요".
static void state_line(WCHAR *out, int cch)
{
    switch (g_state) {
    case UST_CHECKING:    lstrcpynW(out, TX(T_U_ST_CHECKING), cch); break;
    case UST_DOWNLOADING: lstrcpynW(out, TX(T_U_ST_DOWNLOADING), cch); break;
    case UST_READY:       lstrcpynW(out, TX(T_U_ST_READY), cch); break;
    case UST_CURRENT:     lstrcpynW(out, TX(T_U_ST_CURRENT), cch); break;
    case UST_LOCAL:       lstrcpynW(out, TX(T_U_ST_LOCAL), cch); break;
    case UST_NO_CHECK:    lstrcpynW(out, TX(T_U_ST_NOCHECK), cch); break;
    case UST_UPDATED:     lstrcpynW(out, TX(T_U_ST_UPDATED), cch); break;
#ifdef AIMON_STORE
    case UST_STORE:       lstrcpynW(out, TX(T_U_ST_STORE), cch); break;
#endif
    case UST_UIACCESS:    lstrcpynW(out, TX(T_U_ST_UIACCESS), cch); break;
    case UST_HELD:        lstrcpynW(out, TX(T_U_ST_HELD), cch); break;
    case UST_FAILED:
        _snwprintf(out, cch - 1, TX(T_U_ST_FAIL), g_fail);
        out[cch - 1] = 0;
        break;
    default: out[0] = 0;
    }
}

void update_menu_json(AimonBuf *out, int command)
{
    WCHAR line[700];
    char utf[2100], num[96];
    LONG st = g_state;
    state_line(line, 700);
    if (WideCharToMultiByte(CP_UTF8, 0, line, -1, utf, sizeof(utf), NULL, NULL) <= 0) utf[0] = 0;
    aimon_buf_str(out, ",\"app\":{\"ver\":");
    aimon_buf_json(out, VIM_VERSION_RC_STR);
    snprintf(num, sizeof(num), ",\"build\":%ld,\"chk\":%ld,\"cmd\":%d,\"st\":", (long)AIMON_BUILD_TIME, g_checked,
             command);
    aimon_buf_str(out, num);
    aimon_buf_json(out, g_state_names[st >= 0 && st < UST_COUNT ? st : UST_IDLE]);
    aimon_buf_str(out, ",\"upd\":");
    aimon_buf_json(out, utf);
    aimon_buf_str(out, "}");
}

// ---------------------------------------------------------------------------
// Public

BOOL update_running(void)
{
    return g_running != 0;
}

// 업데이트 확인 runs: a check of the user's own (a silent one in progress counts, it is turned into this).
BOOL update_busy(void)
{
    return g_running != 0 && !g_quiet && !g_ready_quiet;
}

BOOL update_ready(void)
{
    return g_ready_quiet;
}

// 업데이트 확인: the stamp check now; a newer release is downloaded and installed at once, a downloaded silent update
// installs at once. The state goes to the web page; balloons on this PC say the outcome.
void update_start(void)
{
    HANDLE thread;
#ifdef AIMON_STORE
    // The Microsoft Store build never fetches or installs a program of its own (Store policy; docs/LAUNCH.md 2)
    set_state(UST_STORE);
    tray_balloon(TX(T_UPD_TITLE), TX(T_U_STORE_BALLOON));
    return;
#endif

    if (InterlockedCompareExchange(&g_running, 1, 0) != 0) {
        if (g_ready_quiet && g_main_wnd) {   // the silent update is ready: install it now, as asked
            g_ready_quiet = FALSE;
            KillTimer(g_main_wnd, UPDATE_TIMER);
            if (install_and_restart()) return;
            InterlockedExchange(&g_running, 0);
            failed(g_error);
            tray_balloon(TX(T_UPD_TITLE), g_fail);
            SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_EVERY_MS, NULL);
            return;
        }
        // A silent check is running: its answer is now this one's (installs at once, says the outcome).
        InterlockedExchange(&g_forced, 1);
        if (InterlockedExchange(&g_quiet, 0) && g_state != UST_DOWNLOADING) set_state(UST_CHECKING);
        return;
    }
    g_want_sha[0] = 0;
    InterlockedExchange(&g_forced, 1);   // asked for: never held back
    // The release's Aimon.exe is not signed and carries the plain manifest, so
    // it would turn the UIAccess install back into an ordinary one (and the
    // swap in Program Files needs administrator rights anyway).
    if (app_has_uiaccess()) {
        InterlockedExchange(&g_running, 0);
        checked(UST_UIACCESS);
        tray_balloon(TX(T_UPD_TITLE), TX(T_U_UIACCESS_BALLOON));
        return;
    }
    if (!init_paths()) {
        InterlockedExchange(&g_running, 0);
        failed(TX(T_U_EXE_PATH));
        tray_balloon(TX(T_UPD_TITLE), g_fail);
        return;
    }
    g_error[0] = L'\0';
    app_log(L"update: checking %s", g_hosts[0]);
    set_state(UST_CHECKING);
    thread = CreateThread(NULL, 0, update_worker, NULL, 0, NULL);
    if (!thread) {
        InterlockedExchange(&g_running, 0);
        app_log(L"update: CreateThread failed (%lu)", GetLastError());
        failed(TX(T_U_CHECK_START));
        tray_balloon(TX(T_UPD_TITLE), g_fail);
        return;
    }
    CloseHandle(thread);
}

// The silent update's answer (UI thread): install when the PC has been idle a minute, else wait for that.
static BOOL idle_long_enough(void)
{
    LASTINPUTINFO li;
    li.cbSize = sizeof(li);
    if (!GetLastInputInfo(&li)) return TRUE;
    return GetTickCount() - li.dwTime >= AUTO_IDLE_MS && !recorder_running() && !parcel_transferring();   // a file going up or down would be cut
}

static void quiet_done(WPARAM result)
{
    static int failures;
    InterlockedExchange(&g_quiet, 0);
    if (result == UPDATE_READY) {
        failures = 0;
        g_ready_quiet = TRUE;
        checked(UST_READY);
        app_log(L"update: a newer release is downloaded; installing when the PC is idle");
        if (g_main_wnd) SetTimer(g_main_wnd, UPDATE_TIMER, idle_long_enough() ? 10 : AUTO_RETRY_MS, NULL);
        return;
    }
    InterlockedExchange(&g_running, 0);
    if (result == UPDATE_SAME) {
        failures = 0;
        if (g_stamp == STAMP_HELD && g_main_wnd) {   // look again when the release is an hour old
            DWORD ms = (DWORD)g_hold + 5000;
            checked(UST_HELD);
            SetTimer(g_main_wnd, UPDATE_TIMER, ms < 30000 ? 30000 : ms > AUTO_EVERY_MS ? AUTO_EVERY_MS : ms, NULL);
            return;
        }
        checked(g_stamp == STAMP_OLDER ? UST_LOCAL : UST_CURRENT);
        return;
    }
    // A failure shows from the second in a row (a dropped connection once is not news); until then the card keeps
    // what it showed before this check.
    if (++failures >= 2) {
        app_log(L"update: the silent update failed twice: %s", g_error[0] ? g_error : L"unknown");
        if (g_stamp == STAMP_ERROR) checked(UST_NO_CHECK);
        else failed(g_error);
    } else {
        set_state(g_before);
    }
}

void update_auto_start(void)
{
#ifdef AIMON_STORE
    set_state(UST_STORE);   // no timer: the Store build is updated by the Store only
    return;
#endif
    if (update_restarted()) checked(UST_UPDATED);
    if (g_main_wnd) SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_FIRST_MS, NULL);
}

// The silent check (the timer's, or a relay hint's): a worker reads the stamp; the answer comes as WM_APP_UPDATE_DONE.
static void start_quiet_check(void)
{
    HANDLE thread;
    if (app_has_uiaccess()) { if (g_state == UST_IDLE) set_state(UST_UIACCESS); return; }
    if (recorder_running() || !init_paths()) return;
    if (InterlockedCompareExchange(&g_running, 1, 0) != 0) return;
    InterlockedExchange(&g_quiet, 1);
    InterlockedExchange(&g_forced, 0);
    g_before = g_state;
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

// UPDATE_TIMER: the silent check, or the install of a downloaded update once the PC is idle.
void update_on_timer(void)
{
#ifdef AIMON_STORE
    return;
#endif
    if (!g_main_wnd) return;
    KillTimer(g_main_wnd, UPDATE_TIMER);
    if (g_ready_quiet) {
        if (!idle_long_enough()) { SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_RETRY_MS, NULL); return; }
        g_ready_quiet = FALSE;
        app_log(L"update: idle, installing the newer release");
        if (install_and_restart()) return;
        InterlockedExchange(&g_running, 0);
        app_log(L"update: the silent install failed: %s", g_error[0] ? g_error : L"unknown");
        failed(g_error);
        SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_EVERY_MS, NULL);
        return;
    }
    SetTimer(g_main_wnd, UPDATE_TIMER, AUTO_EVERY_MS, NULL);
    start_quiet_check();
}

// A relay `update` message for the PC (web/relay.py): the silent check now, as the timer would have made it an hour later.
// Nothing while a downloaded update waits for idle or a check runs.
void update_relay_hint(void)
{
#ifdef AIMON_STORE
    return;
#endif
    if (!g_main_wnd || g_ready_quiet) return;
    app_log(L"update: the relay says a release is out; looking now");
    start_quiet_check();
}

void update_on_done(WPARAM result)
{
    WCHAR msg[700];

    if (InterlockedCompareExchange(&g_quiet, 0, 0)) { quiet_done(result); return; }
    if (result == UPDATE_READY) {
        set_state(UST_READY);
        if (install_and_restart()) return;   // g_running stays set: this process is quitting
    }
    InterlockedExchange(&g_running, 0);
    if (result == UPDATE_SAME && g_stamp == STAMP_HELD) {   // the silent check held it before the user asked: ask again
        update_start();
        return;
    }
    if (result == UPDATE_SAME) {
        checked(g_stamp == STAMP_OLDER ? UST_LOCAL : UST_CURRENT);
        state_line(msg, 700);
        tray_balloon(TX(T_UPD_TITLE), msg);
        return;
    }
    if (result == UPDATE_FAILED && g_stamp == STAMP_ERROR) {
        checked(UST_NO_CHECK);
        _snwprintf(msg, 699, TX(T_U_BAL_CHECK_FAIL), g_error[0] ? g_error : TX(T_U_UNKNOWN));
    } else {
        failed(g_error);
        _snwprintf(msg, 699, TX(T_U_BAL_FAIL), g_fail);
    }
    msg[699] = L'\0';
    tray_balloon(TX(T_UPD_TITLE), msg);
}

// The build's commit time (0 = unknown): the PC's reports name the build 1.1.0+<this> (aimon_report.c)
long update_build_time(void)
{
    return (long)AIMON_BUILD_TIME;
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
