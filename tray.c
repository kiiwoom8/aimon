// tray.c - tray icon, tray menu, help window, start-with-Windows.

#ifndef _WIN32_IE
#define _WIN32_IE 0x0601
#endif
#include "common.h"
#include "aimon_text.h"
#include "version.h"

#include <basetyps.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define TRAY_ICON_ID   1
#define HELP_CLASS     L"VimMouseHelpWindow"

// The build time tells one build of the rolling release from another (the
// version number stays 1.0.0): it says whether an update or a local build
// is really the one running.
static const WCHAR HELP_TITLE[] =
    L"Aimon " VIM_VERSION_STR L" (built " __DATE__ L" " __TIME__
    L") - Vim keyboard shortcuts";

#define IDM_HINTS      1001
#define IDM_MOUSE      1002
#define IDM_PAUSE      1003
#define IDM_SHORTCUTS  1004
#define IDM_EDIT       1005
#define IDM_RELOAD     1006
#define IDM_STARTUP    1007
#define IDM_QUIT       1008
#define IDM_TEXT       1009
#define IDM_LOCK       1010
#define IDM_UPDATE     1011
#define IDM_SD_15      1012
#define IDM_SD_30      1013
#define IDM_SD_60      1014
#define IDM_SD_120     1015
#define IDM_SD_AT      1016
#define IDM_SD_CANCEL  1017
#define IDM_SEND_PHONE 1018
#define IDM_PAIR       1019
#define IDM_LOGIN      1020
#define IDM_EXP        1021
#define IDM_SUMMON     1022
#define IDM_WEB        1023
#define IDM_MOD_VIM    1024   // 모듈: the Vim module on / off ([modules] vim)
#define IDM_MOD_REC    1025   // 모듈: the screen recording module on / off ([modules] record)
#define IDM_REC_SCREEN 1026   // 화면 녹화: the monitor under the pointer
#define IDM_REC_WINDOW 1027   // 화면 녹화: the window that was in front of the menu
#define IDM_REC_AIMON  1028   // 화면 녹화: only Tailmon
#define IDM_REC_STOP   1029   // 녹화 중지
#define IDM_REC_FOLDER 1030   // 녹화 폴더 열기
#define IDM_REC_AUDIO  1116   // 화면 녹화: sound only (.m4a)
#define IDM_MOD_MIC    1117   // 모듈: the recording's microphone on / off ([modules] record_mic)
#define IDM_SNIP       1115   // 캡처: the snipping tool (snip.c)
#define IDM_MOD_LOCK   1036   // 모듈: the keyboard lock module on / off ([modules] lock)
#define IDM_MOD_WEATHER 1038  // 모듈: 날씨 기분 on / off ([modules] weather; the city is typed on the web page)
#define IDM_EARLY      1090   // 먼저 받기: [secretary] early_update (a new release installs at once, not an hour after its publish)
#define IDM_MOD_NOTIF  1092   // 모듈: 알림 보기 ([modules] notif)
#define IDM_MOD_FIND   1093   // 모듈: 폰 찾기 ([modules] find)
#define IDM_MOD_BATTERY 1094  // 모듈: 폰 배터리 ([modules] battery)
#define IDM_MOD_SNAP   1095   // 모듈: 화면 보내기 ([modules] snap; aimon_snap.c)
#define IDM_MOD_TIPS   1039   // 모듈: 바로가기 추천 on / off ([modules] shortcut_tips; aimon_notes.c)
#define IDM_MOD_NOTE   1096   // 모듈: 메모 ([modules] note; off only hides it)
#define IDM_MOD_SHORTCUTS 1097 // 모듈: 바로가기 ([modules] shortcuts; off only hides them)
#define IDM_MOD_ALARM  1098   // 모듈: 알람 ([modules] alarm; aimon_alarm.c)
#define IDM_ADD_PROGRAM 1110  // 프로그램 바로가기 추가: a file picker, then the account's shortcut list (zlinks.c)
#define IDM_MOD_ALARMSLIDE 1100 // 모듈: 알람 밀어서 끄기 ([modules] alarm_slide; aimon_alarm_ring.c)
#define IDM_MOD_NOTECAL 1099  // 모듈: 메모의 달력 탭 ([modules] note_cal; aimon_cal.c)
#define IDM_SIZE_1     1031   // 크기: [secretary] size 1 (아주 작게) ... IDM_SIZE_1 + 4 = size 5 (아주 크게)

#define HELP_MAX_ROWS  69
#define HELP_INF       0x3fffffff

#ifndef NIN_SELECT
#define NIN_SELECT     (WM_USER + 0)
#endif
#ifndef NIN_KEYSELECT
#define NIN_KEYSELECT  (WM_USER + 1)
#endif
#ifndef NIN_BALLOONUSERCLICK
#define NIN_BALLOONUSERCLICK (WM_USER + 5)
#endif

static const WCHAR RUN_KEY[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

typedef struct {
    BYTE r, g, b, a;
} RGBA;

typedef struct {
    const WCHAR *section;
    WCHAR        key[96];
    WCHAR        desc[192];
    int          x;
    int          y;
} HelpRow;

static HWND    g_tray_wnd;
static HICON   g_icons[3];
static BOOL    g_icon_added;
static BOOL    g_tray_v4;
static DWORD   g_last_menu_tick;

static HWND    g_help_wnd;
static DWORD   g_help_shown_tick;
static BOOL    g_help_class_registered;

static HelpRow g_help_rows[HELP_MAX_ROWS];
static int     g_help_row_count;

static HFONT   g_help_title_font;
static HFONT   g_help_section_font;
static HFONT   g_help_body_font;
static int     g_help_pad;
static int     g_help_gap;
static int     g_help_keyw;
static int     g_help_footer_y;
static int     g_help_footer_h;
static int     g_help_hint_y;

static void help_close(void);
#define STARTUP_JOB_BOOT 0
static void startup_run_job(int job);
static void pause_label(WCHAR *buf, int cch);

// ---------------------------------------------------------------------------
// Small string helpers

static void copy_wstr(WCHAR *dst, int cch, const WCHAR *src)
{
    if (cch <= 0)
        return;
    lstrcpynW(dst, src ? src : L"", cch);
}

static void truncate_wstr(WCHAR *dst, int cch, const WCHAR *src)
{
    copy_wstr(dst, cch, src);
}

// ---------------------------------------------------------------------------
// Tray icons: the app's own icon (vim.ico, made by tools/aimon_icons.py from the same picture as the phone's
// launcher icon; Kim 2026-12-03: "change pc and its tray icon as same with mobile icon") at the tray's size.
// Mouse mode adds a blue dot with a white ring in the lower right corner; pause and the keyboard lock show the
// icon grey and faded. Nothing is drawn but the dot: the picture itself is only read and recoloured.

enum { TRAY_ICON_NORMAL, TRAY_ICON_MOUSE, TRAY_ICON_PAUSED };

// Straight (not premultiplied) alpha, the way icon bitmaps hold it: src over dst with coverage `cov` (0-1).
static void over_px(RGBA *px, int r, int g, int b, double cov)
{
    double sa = cov, da = px->a / 255.0, oa = sa + da * (1.0 - sa);

    if (sa <= 0.0)
        return;
    if (oa <= 0.0) {
        px->a = 0;
        return;
    }
    px->r = (BYTE)((r * sa + px->r * da * (1.0 - sa)) / oa + 0.5);
    px->g = (BYTE)((g * sa + px->g * da * (1.0 - sa)) / oa + 0.5);
    px->b = (BYTE)((b * sa + px->b * da * (1.0 - sa)) / oa + 0.5);
    px->a = (BYTE)(oa * 255.0 + 0.5);
}

// Share of the pixel (x, y) inside the circle, 4 x 4 samples for smooth edges.
static double disc_cover(int x, int y, double cx, double cy, double rad)
{
    int i, j, in = 0;

    for (j = 0; j < 4; j++)
        for (i = 0; i < 4; i++) {
            double dx = x + (i + 0.5) / 4.0 - cx, dy = y + (j + 0.5) / 4.0 - cy;
            if (dx * dx + dy * dy <= rad * rad)
                in++;
        }
    return in / 16.0;
}

static HICON create_icon(int variant)
{
    int        size = GetSystemMetrics(SM_CXSMICON), x, y, i;
    HICON      base, icon = NULL;
    ICONINFO   ii, out;
    BITMAPINFO bi;
    HBITMAP    color = NULL;
    HDC        dc;
    RGBA      *px = NULL;
    void      *bits = NULL;
    BOOL       read = FALSE;

    if (size <= 0)
        size = 16;
    if (GetSystemMetrics(SM_CYSMICON) > size)
        size = GetSystemMetrics(SM_CYSMICON);
    base = app_load_icon(size, size);
    if (!base || variant == TRAY_ICON_NORMAL)
        return base;

    ZeroMemory(&ii, sizeof(ii));
    if (!GetIconInfo(base, &ii))
        return base;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = size;
    bi.bmiHeader.biHeight      = -size;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    px = (RGBA *)calloc((size_t)size * (size_t)size, sizeof(RGBA));
    dc = GetDC(NULL);
    if (px && ii.hbmColor && dc)
        read = GetDIBits(dc, ii.hbmColor, 0, (UINT)size, px, &bi, DIB_RGB_COLORS) == size;
    if (dc)
        ReleaseDC(NULL, dc);
    if (!read)
        goto done;

    // GetDIBits fills B, G, R, A in memory: RGBA's r holds blue and b holds red. Both edits below treat the
    // channels alike except the dot's colour, which is written in that order.
    if (variant == TRAY_ICON_PAUSED) {
        for (i = 0; i < size * size; i++) {
            int lum = (px[i].b * 30 + px[i].g * 59 + px[i].r * 11) / 100;
            lum = 70 + lum * 150 / 255;                       // lighter grey
            px[i].r = px[i].g = px[i].b = (BYTE)lum;
            px[i].a = (BYTE)(px[i].a * 55 / 100);             // faded
        }
    } else {
        double rad = size * 0.24, cx = size - rad - size * 0.02, cy = cx;
        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++) {
                over_px(&px[y * size + x], 255, 255, 255, disc_cover(x, y, cx, cy, rad));
                over_px(&px[y * size + x], 249, 127, 45, disc_cover(x, y, cx, cy, rad - size * 0.075)); // #2D7FF9
            }
    }

    color = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!color || !bits)
        goto done;
    memcpy(bits, px, (size_t)size * (size_t)size * sizeof(RGBA));
    ZeroMemory(&out, sizeof(out));
    out.fIcon    = TRUE;
    out.hbmColor = color;
    out.hbmMask  = ii.hbmMask;
    icon = CreateIconIndirect(&out);

done:
    if (color)
        DeleteObject(color);
    if (ii.hbmColor)
        DeleteObject(ii.hbmColor);
    if (ii.hbmMask)
        DeleteObject(ii.hbmMask);
    free(px);
    if (!icon)
        return base;
    DestroyIcon(base);
    return icon;
}

static HICON icon_for_state(void)
{
    // The Vim module switched off is not a pause: the pet and the recorder run as usual.
    if ((input_vim_on() && input_is_paused()) || input_is_locked())
        return g_icons[2];
    if (input_mouse_mode_active())
        return g_icons[1];
    return g_icons[0];
}

// ---------------------------------------------------------------------------
// Tray icon

static void nid_init(NOTIFYICONDATAW *nid, DWORD flags)
{
    ZeroMemory(nid, sizeof(*nid));
    nid->cbSize  = sizeof(*nid);
    nid->hWnd    = g_tray_wnd;
    nid->uID     = TRAY_ICON_ID;
    nid->uFlags  = flags;
}

static void build_tooltip(WCHAR *dst, int cch)
{
    WCHAR hint[64], mode[64], at[96], off[128], text[256];

    format_hotkey(&g_cfg.hint_hotkey, hint, 64);
    format_key(g_cfg.mouse_mode_key, mode, 64);
    off[0] = L'\0';
    if (shutdown_next(at, 96, NULL, 0)) {
        _snwprintf(off, 127, L"\nShutdown at %s", at);
        off[127] = L'\0';
    }
    if (recorder_running()) {
        DWORD sec = recorder_elapsed_ms() / 1000;
        _snwprintf(text, 255, TX(T_TRAY_REC_TIP), (unsigned long)(sec / 60),
                   (unsigned long)(sec % 60), off);
    } else if (!input_vim_on())
        _snwprintf(text, 255, L"Aimon (Vim off%s)%s", input_is_locked() ? L", keyboard locked" : L"", off);
    else
        _snwprintf(text, 255, L"Aimon - %s hints, %s mouse mode%s%s",
                   hint, mode,
                   input_is_locked() ? L" (keyboard locked)" :
                   input_is_paused() ? L" (paused)" : L"", off);
    text[255] = L'\0';
    copy_wstr(dst, cch, text);
}

static void tray_add(void)
{
    NOTIFYICONDATAW nid;

    if (!g_tray_wnd)
        return;

    nid_init(&nid, NIF_MESSAGE | NIF_ICON | NIF_TIP);
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon            = icon_for_state();
    build_tooltip(nid.szTip, (int)(sizeof(nid.szTip) / sizeof(WCHAR)));

    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        app_log(L"tray: NIM_ADD failed (%lu)", GetLastError());
        return;
    }
    g_icon_added = TRUE;
    app_log(L"tray: icon added");

#ifdef NOTIFYICON_VERSION_4
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize  = sizeof(nid);
    nid.hWnd    = g_tray_wnd;
    nid.uID     = TRAY_ICON_ID;
    nid.uVersion = NOTIFYICON_VERSION_4;
    if (Shell_NotifyIconW(NIM_SETVERSION, &nid)) {
        g_tray_v4 = TRUE;
        app_log(L"tray: callback version 4");
    } else {
        app_log(L"tray: NIM_SETVERSION failed (%lu)", GetLastError());
    }
#endif
}

void tray_init(HWND main_wnd)
{
    g_tray_wnd = main_wnd;
    g_icons[0] = create_icon(TRAY_ICON_NORMAL);
    g_icons[1] = create_icon(TRAY_ICON_MOUSE);     // a blue dot in the corner
    g_icons[2] = create_icon(TRAY_ICON_PAUSED);    // grey and faded
    startup_run_job(STARTUP_JOB_BOOT);
    tray_add();
}

// Any thread (main.c's quit deadline): only the icon, which a process ended from outside leaves behind until
// the pointer passes over it.
void tray_remove_icon(void)
{
    if (g_icon_added && g_tray_wnd) {
        NOTIFYICONDATAW nid;
        nid_init(&nid, 0);
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
}

void tray_shutdown(void)
{
    int i;

    if (g_icon_added && g_tray_wnd) {
        NOTIFYICONDATAW nid;
        nid_init(&nid, 0);
        Shell_NotifyIconW(NIM_DELETE, &nid);
        g_icon_added = FALSE;
        app_log(L"tray: icon removed");
    }
    for (i = 0; i < 3; i++) {
        if (g_icons[i]) {
            DestroyIcon(g_icons[i]);
            g_icons[i] = NULL;
        }
    }
    help_close();
    g_tray_wnd = NULL;
}

void tray_update(void)
{
    NOTIFYICONDATAW nid;

    if (!g_tray_wnd)
        return;
    if (!g_icon_added) {
        tray_add();
        return;
    }

    // Say so whenever the keyboard lock changes: a locked keyboard looks broken. notice.c keeps its card on screen
    // while locked; with notices on it also says the unlock, else a balloon says both.
    {
        static BOOL was_locked;
        BOOL locked = input_is_locked();
        BOOL gave_up = input_lock_gave_up();
        if (gave_up) {   // no lock card could be shown, so input.c unlocked: say why, whatever `notices` is
            was_locked = locked;
            tray_balloon(TX(T_UNLOCKED_TITLE), TX(T_LOCK_GAVE_UP));
        } else if (locked != was_locked && g_cfg.notices) {
            was_locked = locked;
        } else if (locked != was_locked) {
            WCHAR hk[64], text[160];
            was_locked = locked;
            format_hotkey(&g_cfg.lock_hotkey, hk, 64);
            if (locked)
                _snwprintf(text, 159, TX(T_LOCKED_TEXT), hk);
            else
                _snwprintf(text, 159, TX(T_UNLOCKED_TEXT));
            text[159] = L'\0';
            tray_balloon(locked ? TX(T_LOCKED_TITLE) : TX(T_UNLOCKED_TITLE),
                         text);
        }
    }

    nid_init(&nid, NIF_ICON | NIF_TIP);
    nid.hIcon = icon_for_state();
    build_tooltip(nid.szTip, (int)(sizeof(nid.szTip) / sizeof(WCHAR)));
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid))
        app_log(L"tray: NIM_MODIFY failed (%lu)", GetLastError());
}

void tray_on_taskbar_created(void)
{
    g_icon_added = FALSE;
    g_tray_v4 = FALSE;
    tray_add();
    app_log(L"tray: taskbar recreated");
}

// A click on the last balloon opens the recordings folder only when that balloon said a video was saved.
static BOOL g_balloon_record;
// ... and shows the last received file (aimon_parcel.c) only when that balloon said a file arrived.
static BOOL g_balloon_folder;
// ... and stops the alarm that rings (aimon_alarm.c) only when that balloon told of it.
static BOOL g_balloon_alarm;

void tray_balloon_record(const WCHAR *title, const WCHAR *text)
{
    tray_balloon(title, text);
    g_balloon_record = TRUE;
}

void tray_balloon_folder(const WCHAR *title, const WCHAR *text)
{
    tray_balloon(title, text);
    g_balloon_folder = TRUE;
}

void tray_balloon_alarm(const WCHAR *title, const WCHAR *text)
{
    tray_balloon(title, text);
    g_balloon_alarm = TRUE;
}

void tray_balloon(const WCHAR *title, const WCHAR *text)
{
    NOTIFYICONDATAW nid;

    g_balloon_record = FALSE;
    g_balloon_folder = FALSE;
    g_balloon_alarm = FALSE;
    if (!g_tray_wnd)
        return;
    if (!g_icon_added)
        tray_add();
    if (!g_icon_added)
        return;

    nid_init(&nid, NIF_INFO);
    truncate_wstr(nid.szInfoTitle,
                  (int)(sizeof(nid.szInfoTitle) / sizeof(WCHAR)),
                  title ? title : APP_NAME);
    truncate_wstr(nid.szInfo,
                  (int)(sizeof(nid.szInfo) / sizeof(WCHAR)),
                  text ? text : L"");
    nid.dwInfoFlags = NIIF_INFO;
    nid.uTimeout    = 6000;
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid))
        app_log(L"tray: balloon failed (%lu)", GetLastError());
}

// ---------------------------------------------------------------------------
// Start with Windows: on by default (Kim 2026-12-03: "on both pc and phone, implement as start app"; "as immediately of
// turning device up", 2026-12-13): Aimon.exe registers the per-user Task Scheduler task "Aimon" (a sign-in trigger: she starts at
// sign-in, where a Run value waits 20-30 s for Explorer) at start; the Run value stays only as the fallback when the task cannot
// be registered, never together with the task. It all runs on a worker thread (startup_run_job), never on the UI thread. It
// stays off when the user turned it off: in Aimon (the web page's 이 PC card or its device
// menu: StartupOff = 1 under HKCU\Software\vim mouse) or in Task Manager / Settings > Apps > Startup (Windows
// keeps that in StartupApproved\Run; its first byte is odd when disabled). Turning it on here clears both.

#define RUN_VALUE_MAX 2048
#define STARTUP_PREFS_KEY    L"Software\\" APP_NAME
#define STARTUP_OFF_VALUE    L"StartupOff"
#define STARTUP_APPROVED_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run"

static BOOL current_exe(WCHAR *buf, int cch)
{
    DWORD n = GetModuleFileNameW(NULL, buf, (DWORD)cch);

    return n != 0 && n < (DWORD)cch;
}

static BOOL quoted_exe(WCHAR *buf, int cch)
{
    WCHAR path[MAX_PATH];

    if (cch <= 0 || !current_exe(path, MAX_PATH))
        return FALSE;
    _snwprintf(buf, cch - 1, L"\"%s\"", path);
    buf[cch - 1] = L'\0';
    return TRUE;
}

// Extracts the program path from a Run value: "C:\path\vim.exe" [args], or an
// unquoted path. An unquoted value is taken whole when that file exists (a
// hand-written C:\Program Files\...), otherwise up to the first space.
static BOOL run_value_path(const WCHAR *value, WCHAR *path, int cch)
{
    const WCHAR *p = value;
    int n = 0;

    while (*p == L' ' || *p == L'\t')
        p++;
    if (*p == L'"') {
        p++;
        while (p[n] && p[n] != L'"')
            n++;
    } else if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) {
        n = (int)wcslen(p);
    } else {
        while (p[n] && p[n] != L' ' && p[n] != L'\t')
            n++;
    }
    if (n == 0 || cch <= 0)
        return FALSE;
    if (n >= cch)
        n = cch - 1;
    memcpy(path, p, (size_t)n * sizeof(WCHAR));
    path[n] = L'\0';
    return TRUE;
}

// Windows' own switch for our Run value (Task Manager, Settings > Apps > Startup) says disabled.
static BOOL startup_disabled_by_windows(void)
{
    HKEY  key;
    BYTE  data[16];
    DWORD type = 0, size = sizeof(data);
    LONG  rc;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_APPROVED_KEY, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return FALSE;
    rc = RegQueryValueExW(key, APP_NAME, NULL, &type, data, &size);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS && type == REG_BINARY && size >= 1 && (data[0] & 1);
}

static BOOL startup_user_off(void)
{
    HKEY  key;
    DWORD v = 0, type = 0, size = sizeof(v);
    LONG  rc;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_PREFS_KEY, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return FALSE;
    rc = RegQueryValueExW(key, STARTUP_OFF_VALUE, NULL, &type, (BYTE *)&v, &size);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS && type == REG_DWORD && v != 0;
}

static void startup_set_user_off(BOOL off)
{
    HKEY  key;
    DWORD one = 1;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, STARTUP_PREFS_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) !=
        ERROR_SUCCESS)
        return;
    if (off)
        RegSetValueExW(key, STARTUP_OFF_VALUE, 0, REG_DWORD, (const BYTE *)&one, sizeof(one));
    else
        RegDeleteValueW(key, STARTUP_OFF_VALUE);
    RegCloseKey(key);
}

static BOOL startup_registered(void)
{
    HKEY    key;
    WCHAR   exe[MAX_PATH];
    WCHAR   got[RUN_VALUE_MAX];
    WCHAR   path[RUN_VALUE_MAX];
    DWORD   type = 0, size = (DWORD)sizeof(got);
    LONG    rc;

    if (!current_exe(exe, MAX_PATH))
        return FALSE;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_QUERY_VALUE, &key) !=
        ERROR_SUCCESS)
        return FALSE;
    rc = RegQueryValueExW(key, APP_NAME, NULL, &type, (BYTE *)got, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_SZ)
        return FALSE;
    got[(sizeof(got) / sizeof(WCHAR)) - 1] = L'\0';
    if (!run_value_path(got, path, RUN_VALUE_MAX))
        return FALSE;
    return lstrcmpiW(path, exe) == 0;
}

// The task "Aimon" (aimon_alarm_sched.c) starts this exe at sign-in.
static BOOL startup_task_ours(void)
{
    WCHAR exe[MAX_PATH * 2], got[MAX_PATH * 2];

    if (!alarm_exe_path(exe, MAX_PATH * 2) || !startup_task_target(got, MAX_PATH * 2))
        return FALSE;
    return lstrcmpiW(got, exe) == 0;
}

// Windows will start this exe at login: our sign-in task, or our Run value not switched off in Task Manager.
// Cheap (a small file read and two registry reads): the menu and the web page's switch ask on the UI thread.
static BOOL startup_enabled(void)
{
    return startup_task_ours() || (startup_registered() && !startup_disabled_by_windows());
}

// The Run value, where Windows starts her when the task cannot be registered. TRUE when a value exists; `path` is its program.
static BOOL startup_run_value(WCHAR *path, int cch)
{
    HKEY  key;
    WCHAR value[RUN_VALUE_MAX];
    DWORD type = 0, size = (DWORD)sizeof(value);
    LONG  rc;

    path[0] = L'\0';
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return FALSE;
    rc = RegQueryValueExW(key, APP_NAME, NULL, &type, (BYTE *)value, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_SZ)
        return FALSE;
    value[RUN_VALUE_MAX - 1] = L'\0';
    if (!run_value_path(value, path, cch))
        path[0] = L'\0';
    return TRUE;
}

static BOOL startup_run_write(BOOL on)
{
    HKEY  key;
    WCHAR want[MAX_PATH + 4];
    LONG  rc;

    if (!quoted_exe(want, MAX_PATH + 4))
        return FALSE;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL) !=
        ERROR_SUCCESS) {
        app_log(L"startup: cannot open Run key");
        return FALSE;
    }
    if (on)
        rc = RegSetValueExW(key, APP_NAME, 0, REG_SZ, (const BYTE *)want, (DWORD)((wcslen(want) + 1) * sizeof(WCHAR)));
    else {
        rc = RegDeleteValueW(key, APP_NAME);
        if (rc == ERROR_FILE_NOT_FOUND)
            rc = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    app_log(L"startup: Run value %s (%ld)", on ? L"written" : L"removed", rc);
    return rc == ERROR_SUCCESS;
}

static BOOL exe_is_aimon(void)
{
    WCHAR        exe[MAX_PATH];
    const WCHAR *base;

    if (!current_exe(exe, MAX_PATH))
        return FALSE;
    base = wcsrchr(exe, L'\\');
    return lstrcmpiW(base ? base + 1 : exe, L"Aimon.exe") == 0;
}

// Start with Windows on: the sign-in task, and the Run value only where the task cannot be registered. Worker thread.
// Returns 1 for the task, 2 for the Run value alone, 0 for neither.
static int startup_register(void)
{
    WCHAR path[MAX_PATH * 2];

    if (startup_task_apply(TRUE)) {
        if (startup_run_value(path, MAX_PATH * 2) && startup_registered())
            startup_run_write(FALSE);   // never both: a second start would only show "already running"
        app_log(L"startup: sign-in task registered");
        return 1;
    }
    app_log(L"startup: the Task Scheduler refused the task; using the Run value");
    return startup_run_write(TRUE) ? 2 : 0;
}

// A moved exe leaves the Run value or the task pointing at a file that no longer exists, so Windows tries to start it at every
// login. Repair only that case: another existing exe may be a second copy that owns it.
static void startup_repair(void)
{
    WCHAR path[RUN_VALUE_MAX];
    WCHAR task[MAX_PATH * 2];
    BOOL  fixed = FALSE;

    if (startup_task_target(task, MAX_PATH * 2) && GetFileAttributesW(task) == INVALID_FILE_ATTRIBUTES) {
        fixed = startup_task_apply(TRUE);
        app_log(L"startup: repaired stale task pointing at %s (%d)", task, (int)fixed);
    }
    if (startup_run_value(path, RUN_VALUE_MAX) && path[0] && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        if (fixed || startup_task_ours()) {
            startup_run_write(FALSE);
        } else {
            startup_run_write(TRUE);
            app_log(L"startup: repaired stale Run value pointing at %s", path);
        }
    }
}

// At start: Aimon.exe (not a test build or a vim.exe on its way to the new name) puts itself on the sign-in task unless the user
// turned it off in Aimon or in Windows, or another copy's task or Run value is there. A Run value of ours moves to the task.
static void startup_default(void)
{
    WCHAR path[RUN_VALUE_MAX];
    WCHAR task[MAX_PATH * 2];
    BOOL  has_task, has_run, ours;

    if (!exe_is_aimon())
        return;
    ours = startup_task_ours();
    if (startup_user_off()) {
        if (ours)
            startup_task_apply(FALSE);   // off in Aimon: the task goes too
        return;
    }
    has_task = startup_task_target(task, MAX_PATH * 2);
    has_run = startup_run_value(path, RUN_VALUE_MAX);
    if (has_task && !ours)
        return;   // another copy's task
    if (has_run && !startup_registered() && path[0])
        return;   // another copy's Run value
    if (ours) {
        if (has_run && startup_registered())
            startup_run_write(FALSE);   // a Run value beside the task would start her twice
        return;
    }
    if (has_run && startup_disabled_by_windows())
        return;   // switched off in Task Manager: leave it off
    if (!has_run)
        app_log(L"startup: on by default");
    if (startup_register() == 2 && !has_run)
        notice_post(NOTICE_STARTUP_RUN);
}

#define STARTUP_JOB_ON   1
#define STARTUP_JOB_OFF  2

static volatile LONG g_startup_busy;

static DWORD WINAPI startup_worker(LPVOID param)
{
    int job = (int)(INT_PTR)param;

    if (job == STARTUP_JOB_BOOT) {
        startup_repair();
        startup_default();
    } else if (job == STARTUP_JOB_ON) {
        HKEY key;
        int  how;

        startup_set_user_off(FALSE);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_APPROVED_KEY, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
            RegDeleteValueW(key, APP_NAME);   // a Task Manager "disabled" would keep Windows from starting it
            RegCloseKey(key);
        }
        how = startup_register();
        notice_post(how == 1 ? NOTICE_STARTUP_ON : how == 2 ? NOTICE_STARTUP_RUN : NOTICE_STARTUP_FAIL);
    } else {
        startup_set_user_off(TRUE);
        if (startup_task_ours())
            startup_task_apply(FALSE);   // another copy's task is left to it
        startup_run_write(FALSE);
        app_log(L"startup: disabled");
        notice_post(NOTICE_STARTUP_OFF);
    }
    InterlockedExchange(&g_startup_busy, 0);
    tailmon_presence_menu_changed();   // the web page's switch
    return 0;
}

// One job at a time (schtasks takes a second): never on the UI thread. A switch pressed meanwhile is dropped.
static void startup_run_job(int job)
{
    HANDLE h;

    if (InterlockedExchange(&g_startup_busy, 1)) {
        app_log(L"startup: busy, ignored");
        return;
    }
    h = CreateThread(NULL, 0, startup_worker, (LPVOID)(INT_PTR)job, 0, NULL);
    if (!h) {
        InterlockedExchange(&g_startup_busy, 0);
        return;
    }
    CloseHandle(h);
}

static void toggle_startup(void)
{
    startup_run_job(startup_enabled() ? STARTUP_JOB_OFF : STARTUP_JOB_ON);
}

static void edit_settings(void)
{
    const WCHAR *path = config_path();
    HINSTANCE    r = ShellExecuteW(NULL, L"open", path, NULL, NULL,
                                   SW_SHOWNORMAL);

    if ((INT_PTR)r <= 32) {
        static WCHAR args[APP_PATH_MAX + 4];
        _snwprintf(args, APP_PATH_MAX + 3, L"\"%s\"", path);
        args[APP_PATH_MAX + 3] = L'\0';
        r = ShellExecuteW(NULL, L"open", L"notepad.exe", args, NULL,
                          SW_SHOWNORMAL);
        if ((INT_PTR)r <= 32)
            app_log(L"tray: cannot open settings file");
    }
}

// ---------------------------------------------------------------------------
// Tray menu

static void append_item(HMENU menu, UINT id, const WCHAR *label,
                        const WCHAR *accel, BOOL checked)
{
    WCHAR text[256];
    UINT  flags = MF_STRING;

    if (checked)
        flags |= MF_CHECKED;
    if (accel && accel[0] && wcscmp(accel, L"none") != 0)
        _snwprintf(text, 255, L"%s\t%s", label, accel);
    else
        copy_wstr(text, 256, label);
    text[255] = L'\0';
    AppendMenuW(menu, flags, id, text);
}

// "Schedule shutdown" submenu; the item itself names a pending shutdown.
static void append_shutdown_menu(HMENU menu)
{
    HMENU sub = CreatePopupMenu();
    WCHAR at[96], left[48], text[192];
    BOOL  pending;

    if (!sub)
        return;
    pending = shutdown_next(at, 96, left, 48);
    append_item(sub, IDM_SD_15, TX(T_SD_15), NULL, FALSE);
    append_item(sub, IDM_SD_30, TX(T_SD_30), NULL, FALSE);
    append_item(sub, IDM_SD_60, TX(T_SD_60), NULL, FALSE);
    append_item(sub, IDM_SD_120, TX(T_SD_120), NULL, FALSE);
    append_item(sub, IDM_SD_AT, TX(T_SD_AT), NULL, FALSE);
    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    if (pending) {
        _snwprintf(text, 191, TX(T_SD_CANCEL_AT), at, left);
        text[191] = L'\0';
        append_item(sub, IDM_SD_CANCEL, text, NULL, FALSE);
        _snwprintf(text, 191, TX(T_SD_AT_LABEL), at);
        text[191] = L'\0';
    } else {
        append_item(sub, IDM_SD_CANCEL, TX(T_SD_CANCEL), NULL,
                    FALSE);
        EnableMenuItem(sub, IDM_SD_CANCEL, MF_BYCOMMAND | MF_GRAYED);
        copy_wstr(text, 192, TX(T_SD_SCHEDULE));
    }
    AppendMenuW(menu, MF_STRING | MF_POPUP | (pending ? MF_CHECKED : 0),
                (UINT_PTR)sub, text);
}

// "화면 녹화" submenu: what to record (the web page shows it under the PC's menu too).
static void append_record_menu(HMENU menu, const WCHAR *hk)
{
    HMENU sub = CreatePopupMenu();
    WCHAR text[160], title[64], label[96];
    HWND front = recorder_front();

    if (!sub)
        return;
    append_item(sub, IDM_REC_SCREEN, TX(T_REC_SCREEN_MON), NULL, FALSE);
    title[0] = 0;
    if (front)
        GetWindowTextW(front, title, 40);
    if (wcslen(title) >= 39)
        wcscpy(title + 36, L"...");
    _snwprintf(text, 159, TX(T_REC_WINDOW_ITEM), front ? (title[0] ? title : TX(T_NO_TITLE)) : TX(T_NONE));
    text[159] = 0;
    append_item(sub, IDM_REC_WINDOW, text, NULL, FALSE);
    if (!front)
        EnableMenuItem(sub, IDM_REC_WINDOW, MF_BYCOMMAND | MF_GRAYED);
    append_item(sub, IDM_REC_AIMON, TX(T_REC_AIMON_ITEM), NULL, FALSE);
    append_item(sub, IDM_REC_AUDIO, TX(T_REC_AUDIO_ITEM), NULL, FALSE);
    {
        WCHAR snip_hk[64];
        format_hotkey(&g_cfg.snip_hotkey, snip_hk, 64);
        append_item(sub, IDM_SNIP, TX(T_SNIP_ITEM), g_cfg.snip_hotkey.vk ? snip_hk : NULL, FALSE);
    }
    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    append_item(sub, IDM_REC_FOLDER, TX(T_REC_FOLDER_ITEM), NULL, FALSE);
    if (hk && hk[0] && wcscmp(hk, L"none") != 0)
        _snwprintf(label, 95, L"%ls\t%ls", TX(T_REC_TITLE), hk);   // 화면 녹화 <hotkey>
    else
        _snwprintf(label, 95, TX(T_REC_TITLE));
    label[95] = 0;
    AppendMenuW(menu, MF_STRING | MF_POPUP, (UINT_PTR)sub, label);
}

// "모듈" submenu: each of Aimon's modules on or off (synced to every PC of the account).
static void append_module_menu(HMENU menu)
{
    HMENU sub = CreatePopupMenu();
    if (!sub)
        return;
    append_item(sub, IDM_MOD_NOTE, TX(T_B_NOTE), NULL, g_cfg.module_note != 0);             // 메모
    append_item(sub, IDM_MOD_SHORTCUTS, TX(T_MOD_SHORTCUTS), NULL, g_cfg.module_shortcuts != 0);   // 바로가기
    append_item(sub, IDM_MOD_ALARM, TX(T_MOD_ALARM), NULL, g_cfg.module_alarm != 0);         // 알람
    if (g_cfg.module_alarm) append_item(sub, IDM_MOD_ALARMSLIDE, TX(T_MOD_ALARM_SLIDE), NULL, g_cfg.module_alarm_slide != 0);   // 알람 밀어서 끄기
    append_item(sub, IDM_MOD_NOTECAL, TX(T_MOD_NOTECAL), NULL, g_cfg.module_note_cal != 0);  // 메모의 달력 탭
    append_item(sub, IDM_MOD_VIM, TX(T_MOD_VIM), NULL, g_cfg.module_vim != 0);
    append_item(sub, IDM_MOD_LOCK, TX(T_MOD_LOCK), NULL, g_cfg.module_lock != 0);
    append_item(sub, IDM_MOD_REC, TX(T_REC_TITLE), NULL, g_cfg.module_record != 0);
    if (g_cfg.module_record) append_item(sub, IDM_MOD_MIC, TX(T_MOD_MIC), NULL, g_cfg.record_mic != 0);   // 녹화에 마이크 넣기
    append_item(sub, IDM_MOD_WEATHER, TX(T_MOD_WEATHER), NULL, g_cfg.module_weather != 0);   // 날씨 기분
    append_item(sub, IDM_MOD_NOTIF, TX(T_MOD_NOTIF), NULL, g_cfg.module_notif != 0);         // 알림 보기
    append_item(sub, IDM_MOD_FIND, TX(T_MOD_FIND), NULL, g_cfg.module_find != 0);            // 폰 찾기
    append_item(sub, IDM_MOD_BATTERY, TX(T_MOD_BATTERY), NULL, g_cfg.module_battery != 0);   // 폰 배터리
    append_item(sub, IDM_MOD_SNAP, TX(T_MOD_SNAP), NULL, g_cfg.module_snap != 0);            // 화면 보내기
    append_item(sub, IDM_MOD_TIPS, TX(T_MOD_TIPS), NULL, g_cfg.module_tips != 0);            // 바로가기 추천
    AppendMenuW(menu, MF_STRING | MF_POPUP, (UINT_PTR)sub, TX(T_MODULES));
}

// "크기" submenu: her size on this PC (Kim 2026-12-03: "set aimon's size change into the device's setting, rather than
// whole"). The web page's 설정 → 이 PC runs these items (tray_menu_json gives "size": the size now and IDM_SIZE_1).
static const WCHAR *size_name(int n)
{
    static const TextId id[SECRETARY_SIZE_MAX] = {T_SIZE_1, T_SIZE_2, T_SIZE_3, T_SIZE_4, T_SIZE_5};
    return TX(id[n - 1]);
}
static void append_size_menu(HMENU menu)
{
    HMENU sub = CreatePopupMenu();
    int n;
    if (!sub)
        return;
    for (n = SECRETARY_SIZE_MIN; n <= SECRETARY_SIZE_MAX; ++n)
        append_item(sub, IDM_SIZE_1 + n - 1, size_name(n), NULL, g_cfg.secretary_size == n);
    AppendMenuW(menu, MF_STRING | MF_POPUP, (UINT_PTR)sub, TX(T_B_SIZE));   // 크기
}

// [secretary] size on this PC only: the settings file, then the reload resizes her (secretary_config_changed).
static void set_size(int n)
{
    if (n == g_cfg.secretary_size)
        return;
    if (secretary_save_flag(L"size", n))
        app_config_written();
    else
        tray_balloon(TX(T_SETTINGS_PROBLEM), TX(T_SETTINGS_WRITE_FAIL));
}

// The bubble's size control (secretary.c quick_action): the same as the 크기 menu.
void tray_set_size(int n)
{
    set_size(n);
}

// One [modules] switch from the private device menu; the sync takes it to the account.
static void toggle_module(const WCHAR *key, int now)
{
    if (config_save_value(L"modules", key, now ? L"0" : L"1"))
        app_config_written();
    else
        tray_balloon(TX(T_SETTINGS_PROBLEM), TX(T_SETTINGS_WRITE_FAIL));
}

// Published only to this account's private web settings. The same live menu validates commands.
static HMENU build_settings_menu(void)
{
    HMENU  menu;
    WCHAR  hk[64];

    menu = CreatePopupMenu();
    if (!menu)
        return NULL;

    if (input_vim_on()) {
        format_hotkey(&g_cfg.hint_hotkey, hk, 64);
        append_item(menu, IDM_HINTS, TX(T_MENU_HINTS), hk, FALSE);

        format_key(g_cfg.mouse_mode_key, hk, 64);
        append_item(menu, IDM_MOUSE, TX(T_MENU_MOUSE), hk,
                    input_mouse_mode_active());

        pause_label(hk, 64);
        append_item(menu, IDM_PAUSE, TX(T_MENU_PAUSE), hk, input_is_paused());
    }
    // The keyboard lock is a module of its own: its item stays while Vim is off.
    if (g_cfg.module_lock) {
        format_hotkey(&g_cfg.lock_hotkey, hk, 64);
        append_item(menu, IDM_LOCK, TX(T_MENU_LOCK), hk, input_is_locked());
    }
    if (input_vim_on() || g_cfg.module_lock)
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    if (g_cfg.module_record) {
        format_hotkey(&g_cfg.record_hotkey, hk, 64);
        if (recorder_running()) {
            WCHAR stop[96];
            DWORD sec = recorder_elapsed_ms() / 1000;
            _snwprintf(stop, 95, TX(T_REC_STOP_ITEM), (unsigned long)(sec / 60),
                       (unsigned long)(sec % 60));   // 녹화 중지 (m:ss)
            stop[95] = 0;
            append_item(menu, IDM_REC_STOP, stop, hk, TRUE);
        } else {
            append_record_menu(menu, hk);
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    if (g_cfg.secretary_enabled)
        append_size_menu(menu);
    append_module_menu(menu);
    if (input_vim_on()) {
        append_item(menu, IDM_SHORTCUTS, TX(T_MENU_SHORTCUTS), NULL, FALSE);
        append_item(menu, IDM_TEXT, TX(T_MENU_TEXT), NULL, FALSE);
    }
    if (g_cfg.module_shortcuts && aimon_signed_in()) {
        WCHAR label[96];
        _snwprintf(label, 96, L"%ls...", TX(T_ZL_ADD_PROGRAM));
        label[95] = 0;
        append_item(menu, IDM_ADD_PROGRAM, label, NULL, FALSE);
    }
    append_item(menu, IDM_EDIT, TX(T_MENU_EDIT), NULL, FALSE);
    append_item(menu, IDM_RELOAD, TX(T_MENU_RELOAD), NULL, FALSE);
    append_item(menu, IDM_STARTUP, TX(T_START_WITH_WINDOWS), NULL,
                startup_enabled());   // Windows 시작 시 자동 실행
    append_item(menu, IDM_EARLY, TX(T_EARLY_UPDATE), NULL, g_cfg.secretary_early_update != 0);   // 먼저 받기
    // 업데이트 확인, as on the phone; the web page's 이 PC card runs this item (update_menu_json gives its id)
    append_item(menu, IDM_UPDATE,
                update_busy() ? TX(T_UPD_CHECKING)
                : update_ready() ? TX(T_UPD_INSTALL)
                                 : TX(T_UPD_CHECK),
                NULL, FALSE);
    if (update_busy())
        EnableMenuItem(menu, IDM_UPDATE, MF_BYCOMMAND | MF_GRAYED);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    append_item(menu, IDM_SUMMON, TX(T_SUMMON_HERE), NULL, FALSE);
    if (!tailmon_presence_can_summon())
        EnableMenuItem(menu, IDM_SUMMON, MF_BYCOMMAND | MF_GRAYED);
    append_item(menu, IDM_SEND_PHONE, TX(T_SEND_PHONE), NULL, FALSE);
    if (!tailmon_presence_can_send())
        EnableMenuItem(menu, IDM_SEND_PHONE, MF_BYCOMMAND | MF_GRAYED);
    append_item(menu, IDM_WEB, TX(T_WEB_STATUS), NULL, FALSE);
    if (!aimon_signed_in())
        EnableMenuItem(menu, IDM_WEB, MF_BYCOMMAND | MF_GRAYED);
    {
        AimonId id;
        WCHAR who[220], mail[130];
        int exp = tailmon_presence_exp();
        BOOL have = aimon_identity(&id);
        if (aimon_login_running())
            lstrcpynW(who, TX(T_LOGIN_RUNNING), 220);
        else if (have && id.email[0] &&
                 MultiByteToWideChar(CP_UTF8, 0, id.email, -1, mail, 130) > 0)
            _snwprintf(who, 220, TX(T_LOGIN_AS), mail);
        else
            lstrcpynW(who, TX(T_LOGIN_ITEM), 220);
        who[219] = 0;
        ZeroMemory(&id, sizeof(id));
        append_item(menu, IDM_LOGIN, who, NULL, FALSE);
        if (aimon_login_running())
            EnableMenuItem(menu, IDM_LOGIN, MF_BYCOMMAND | MF_GRAYED);
        if (exp >= 0) {
            _snwprintf(who, 220, TX(T_EXP_ITEM), exp);
            who[219] = 0;
            append_item(menu, IDM_EXP, who, NULL, FALSE);
            EnableMenuItem(menu, IDM_EXP, MF_BYCOMMAND | MF_GRAYED);
        }
    }
    append_item(menu, IDM_PAIR, TX(T_PAIR_ITEM), NULL, FALSE);
    append_shutdown_menu(menu);
    append_item(menu, IDM_QUIT, TX(T_MENU_QUIT), NULL, FALSE);
    return menu;
}

void tray_show_menu(POINT pt)
{
    HMENU  menu;
    UINT   cmd;

    // v4 can deliver both WM_CONTEXTMENU and WM_RBUTTONUP for one click.
    {
        DWORD now = GetTickCount();
        if (now - g_last_menu_tick < 250)
            return;
        g_last_menu_tick = now;
    }

    // Keep the window selection for the recording command in private settings.
    recorder_remember_front(GetForegroundWindow());
    menu = CreatePopupMenu();
    if (!menu)
        return;
    append_item(menu, IDM_SUMMON, TX(T_SUMMON_HERE), NULL, FALSE);
    if (!tailmon_presence_can_summon())
        EnableMenuItem(menu, IDM_SUMMON, MF_BYCOMMAND | MF_GRAYED);
    // Also available on first launch: aimon_web_open offers Google sign-in for this PC.
    append_item(menu, IDM_WEB, TX(T_WEB_OPEN), NULL, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    append_item(menu, IDM_QUIT, TX(T_QUIT_KO), NULL, FALSE);

    SetForegroundWindow(g_tray_wnd);
    cmd = secretary_card_menu(menu, pt, g_tray_wnd);
    DestroyMenu(menu);
    PostMessageW(g_tray_wnd, WM_NULL, 0, 0);

    if (cmd)
        tray_on_command((WORD)cmd);
}

// One menu level as JSON: [{"id":n,"t":label,"a":accelerator,"c":checked,"d":disabled,"x":asks first},
// {"s":1} for a separator, {"t":label,"c":checked,"k":[...]} for a submenu].
static void menu_level_json(HMENU menu, AimonBuf *out, int depth)
{
    int i, n = GetMenuItemCount(menu);
    aimon_buf_str(out, "[");
    for (i = 0; i < n; ++i) {
        MENUITEMINFOW mii;
        WCHAR text[256], *tab;
        char utf[768];
        ZeroMemory(&mii, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
        mii.dwTypeData = text;
        mii.cch = 255;
        text[0] = 0;
        if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &mii)) continue;
        if (i) aimon_buf_str(out, ",");
        if (mii.fType & MFT_SEPARATOR) { aimon_buf_str(out, "{\"s\":1}"); continue; }
        text[255] = 0;
        tab = wcschr(text, L'\t');
        if (tab) *tab++ = 0;
        aimon_buf_str(out, "{\"t\":");
        if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf, sizeof(utf), NULL, NULL) <= 0) utf[0] = 0;
        aimon_buf_json(out, utf);
        if (tab && *tab) {
            aimon_buf_str(out, ",\"a\":");
            if (WideCharToMultiByte(CP_UTF8, 0, tab, -1, utf, sizeof(utf), NULL, NULL) <= 0) utf[0] = 0;
            aimon_buf_json(out, utf);
        }
        if (mii.fState & MFS_CHECKED) aimon_buf_str(out, ",\"c\":true");
        if (mii.hSubMenu && depth < 3) {
            aimon_buf_str(out, ",\"k\":");
            menu_level_json(mii.hSubMenu, out, depth + 1);
        } else {
            char num[16];
            snprintf(num, sizeof(num), ",\"id\":%u", mii.wID);
            aimon_buf_str(out, num);
            if (mii.fState & MFS_DISABLED) aimon_buf_str(out, ",\"d\":true");
            // Asked on the web before it runs: quitting, locking the keyboard, shutting the PC down.
            if (mii.wID == IDM_QUIT || mii.wID == IDM_LOCK || (mii.wID >= IDM_SD_15 && mii.wID <= IDM_SD_120))
                aimon_buf_str(out, ",\"x\":true");
        }
        aimon_buf_str(out, "}");
    }
    aimon_buf_str(out, "]");
}

void tray_menu_json(AimonBuf *out)
{
    HMENU menu = build_settings_menu();
    if (!menu) { out->failed = TRUE; return; }
    aimon_buf_str(out, "{\"kind\":\"pc\",\"items\":");
    menu_level_json(menu, out, 0);
    update_menu_json(out, IDM_UPDATE);   // "app": the build and the update state (설정 → 이 PC)
    {                                    // "boot": start with Windows and its toggle item (설정 → 이 PC)
        char num[64];
        snprintf(num, sizeof(num), ",\"boot\":{\"on\":%d,\"cmd\":%d}", startup_enabled() ? 1 : 0, IDM_STARTUP);
        aimon_buf_str(out, num);
    }
    {                                    // "early": 먼저 받기 and its toggle item (설정 → 이 PC)
        char num[64];
        snprintf(num, sizeof(num), ",\"early\":{\"on\":%d,\"cmd\":%d}", g_cfg.secretary_early_update ? 1 : 0, IDM_EARLY);
        aimon_buf_str(out, num);
    }
    if (g_cfg.secretary_enabled) {       // "size": her size on this PC and the 크기 item of size 1 (설정 → 이 PC)
        char num[64];
        snprintf(num, sizeof(num), ",\"size\":{\"now\":%d,\"cmd\":%d}", g_cfg.secretary_size, IDM_SIZE_1);
        aimon_buf_str(out, num);
    }
    aimon_buf_str(out, "}");
    DestroyMenu(menu);
}

// The item is in the menu as it is now and enabled (anywhere in a submenu too).
static BOOL menu_has(HMENU menu, UINT id, int depth)
{
    int i, n = GetMenuItemCount(menu);
    for (i = 0; i < n; ++i) {
        MENUITEMINFOW mii;
        ZeroMemory(&mii, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
        if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &mii) || (mii.fType & MFT_SEPARATOR)) continue;
        if (mii.hSubMenu) { if (depth < 3 && menu_has(mii.hSubMenu, id, depth + 1)) return TRUE; continue; }
        if (mii.wID == id) return !(mii.fState & MFS_DISABLED);
    }
    return FALSE;
}

BOOL tray_remote_command(int id)
{
    HMENU menu;
    BOOL ok;
    if (id <= 0 || id > 0xFFFF) return FALSE;
    menu = build_settings_menu();
    if (!menu) return FALSE;
    ok = menu_has(menu, (UINT)id, 0);
    DestroyMenu(menu);
    return ok && tray_on_command((WORD)id);
}

BOOL tray_on_command(WORD id)
{
    if (id >= IDM_HINTS && id <= IDM_SD_CANCEL) secretary_command(SECRETARY_ACTION);
    switch (id) {
    case IDM_HINTS:
        secretary_dismiss();
        secretary_hint_reaction();
        hint_open();
        return TRUE;
    case IDM_MOUSE:
        input_set_mouse_mode(!input_mouse_mode_active());
        tray_update();
        return TRUE;
    case IDM_PAUSE: {
        BOOL paused = !input_is_paused();
        input_set_paused(paused);
        if (paused)
            hint_close();
        tray_update();
        return TRUE;
    }
    case IDM_SHORTCUTS:
        help_toggle();
        return TRUE;
    case IDM_TEXT:
        snippet_editor_open();
        return TRUE;
    case IDM_ADD_PROGRAM:
        zlinks_add_program();
        return TRUE;
    case IDM_LOCK:
        if (g_cfg.module_lock)
            input_set_locked(!input_is_locked());
        return TRUE;
    case IDM_EDIT:
        edit_settings();
        return TRUE;
    case IDM_RELOAD:
        app_reload_config(TRUE);
        return TRUE;
    case IDM_STARTUP:
        toggle_startup();
        return TRUE;
    case IDM_EARLY:   // this PC's own, in vim.ini; update.c reads it at the next check
        if (secretary_save_flag(L"early_update", !g_cfg.secretary_early_update)) app_config_written();
        else tray_balloon(TX(T_SETTINGS_PROBLEM), TX(T_SETTINGS_WRITE_FAIL));
        return TRUE;
    case IDM_UPDATE:
        update_start();
        return TRUE;
    case IDM_SD_15:
        shutdown_in(15);
        return TRUE;
    case IDM_SD_30:
        shutdown_in(30);
        return TRUE;
    case IDM_SD_60:
        shutdown_in(60);
        return TRUE;
    case IDM_SD_120:
        shutdown_in(120);
        return TRUE;
    case IDM_SD_AT:
        shutdown_dialog_open();
        return TRUE;
    case IDM_SEND_PHONE:
        tailmon_presence_send();
        return TRUE;
    case IDM_SUMMON:
        tailmon_presence_summon();
        return TRUE;
    case IDM_WEB:
        aimon_web_open();
        return TRUE;
    case IDM_LOGIN:
        aimon_login_start();
        return TRUE;
    case IDM_PAIR:
        aimon_pair_open();
        return TRUE;
    case IDM_SD_CANCEL:
        shutdown_cancel();
        return TRUE;
    case IDM_MOD_VIM:
        toggle_module(L"vim", g_cfg.module_vim);
        return TRUE;
    case IDM_MOD_LOCK:
        toggle_module(L"lock", g_cfg.module_lock);
        return TRUE;
    case IDM_MOD_REC:
        toggle_module(L"record", g_cfg.module_record);
        return TRUE;
    case IDM_MOD_MIC:
        toggle_module(L"record_mic", g_cfg.record_mic);
        return TRUE;
    case IDM_MOD_WEATHER:
        toggle_module(L"weather", g_cfg.module_weather);
        return TRUE;
    case IDM_MOD_NOTIF:
        toggle_module(L"notif", g_cfg.module_notif);
        return TRUE;
    case IDM_MOD_FIND:
        toggle_module(L"find", g_cfg.module_find);
        return TRUE;
    case IDM_MOD_BATTERY:
        toggle_module(L"battery", g_cfg.module_battery);
        return TRUE;
    case IDM_MOD_SNAP:
        toggle_module(L"snap", g_cfg.module_snap);
        return TRUE;
    case IDM_MOD_TIPS:
        toggle_module(L"shortcut_tips", g_cfg.module_tips);
        return TRUE;
    case IDM_MOD_NOTE:
        toggle_module(L"note", g_cfg.module_note);
        return TRUE;
    case IDM_MOD_SHORTCUTS:
        toggle_module(L"shortcuts", g_cfg.module_shortcuts);
        return TRUE;
    case IDM_MOD_ALARM:
        if (g_cfg.module_alarm && alarm_proof_locked()) tray_balloon(TX(T_MOD_ALARM), TX(T_AL_PROOF_PHONE));   // 잠결 끄기 방지: switching it off here would silence the ring
        else toggle_module(L"alarm", g_cfg.module_alarm);
        return TRUE;
    case IDM_MOD_ALARMSLIDE:
        toggle_module(L"alarm_slide", g_cfg.module_alarm_slide);
        return TRUE;
    case IDM_MOD_NOTECAL:
        toggle_module(L"note_cal", g_cfg.module_note_cal);
        return TRUE;
    case IDM_SIZE_1:
    case IDM_SIZE_1 + 1:
    case IDM_SIZE_1 + 2:
    case IDM_SIZE_1 + 3:
    case IDM_SIZE_1 + 4:
        set_size(id - IDM_SIZE_1 + 1);
        return TRUE;
    case IDM_REC_SCREEN:
        recorder_start(REC_MODE_SCREEN, NULL);
        return TRUE;
    case IDM_REC_WINDOW:
        recorder_start(REC_MODE_WINDOW, recorder_front());
        return TRUE;
    case IDM_REC_AIMON:
        recorder_start(REC_MODE_AIMON, NULL);
        return TRUE;
    case IDM_REC_AUDIO:
        recorder_start(REC_MODE_AUDIO, NULL);
        return TRUE;
    case IDM_SNIP:
        snip_open(-1);
        return TRUE;
    case IDM_REC_STOP:
        recorder_stop();
        return TRUE;
    case IDM_REC_FOLDER:
        recorder_open_folder();
        return TRUE;
    case IDM_QUIT:
        app_quit_begin();
        if (!secretary_farewell()) app_quit();
        return TRUE;
    default:
        return FALSE;
    }
}

void tray_on_message(WPARAM wp, LPARAM lp)
{
    UINT event;
    POINT at;

    (void)wp;
    event = g_tray_v4 ? (UINT)LOWORD(lp) : (UINT)lp;
    switch (event) {
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
    case NIN_SELECT:
    case NIN_KEYSELECT:
        if (alarm_ringing() && !secretary_note_shown()) {   // no pet, so no card to stop it on
            alarm_card_click(0);
            break;
        }
        if (GetCursorPos(&at)) tray_show_menu(at);
        break;
    case NIN_BALLOONUSERCLICK:
        if (g_balloon_record) {
            g_balloon_record = FALSE;
            recorder_open_folder();
        } else if (g_balloon_folder) {
            g_balloon_folder = FALSE;
            parcel_open_folder();
        } else if (g_balloon_alarm) {
            g_balloon_alarm = FALSE;
            alarm_card_click(0);
        }
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Help window

static void help_add_header(const WCHAR *title)
{
    HelpRow *r;
    if (g_help_row_count >= HELP_MAX_ROWS)
        return;
    r = &g_help_rows[g_help_row_count++];
    ZeroMemory(r, sizeof(*r));
    r->section = title;
}

static void help_add_row(const WCHAR *key, const WCHAR *desc)
{
    HelpRow *r;
    if (g_help_row_count >= HELP_MAX_ROWS)
        return;
    r = &g_help_rows[g_help_row_count++];
    r->section = NULL;
    copy_wstr(r->key, 96, key);
    copy_wstr(r->desc, 192, desc);
}

static void help_add_hotkey(const Hotkey *hk, const WCHAR *desc)
{
    WCHAR buf[64];
    format_hotkey(hk, buf, 64);
    help_add_row(buf, desc);
}

// The pause hotkey as the help and the menu show it: "Alt+P P" when it takes
// two taps (pause_tap_ms), else the hotkey alone.
static void pause_label(WCHAR *buf, int cch)
{
    WCHAR key[64];

    format_hotkey(&g_cfg.pause_hotkey, buf, cch);
    if (!g_cfg.pause_hotkey.vk || g_cfg.pause_tap_ms <= 0)
        return;
    format_key(g_cfg.pause_hotkey.vk, key, 64);
    if (key[0] >= L'a' && key[0] <= L'z' && key[1] == 0)
        key[0] = (WCHAR)(key[0] - 32);
    if ((int)(wcslen(buf) + 1 + wcslen(key)) < cch) {
        wcscat(buf, L" ");
        wcscat(buf, key);
    }
}

static void help_add_key(UINT vk, const WCHAR *desc)
{
    WCHAR buf[64];
    format_key(vk, buf, 64);
    help_add_row(buf, desc);
}

static void build_help_rows(void)
{
    WCHAR buf[128];
    WCHAR mode[64];

    g_help_row_count = 0;

    if (g_cfg.module_record && g_cfg.record_hotkey.vk) {
        help_add_header(L"Screen recording");
        help_add_hotkey(&g_cfg.record_hotkey,
                        g_cfg.record_mode == REC_MODE_ASK
                            ? L"Record the screen, a window, only Tailmon or only your voice (a menu asks), with the PC's sound and your microphone (record_mic); again = stop and save"
                            : L"Start recording (record_mode) with the PC's sound and your microphone; again = stop and save to Videos\\Aimon");
    }
    if (g_cfg.module_record && g_cfg.snip_hotkey.vk) {
        help_add_header(L"Screen capture");
        help_add_hotkey(&g_cfg.snip_hotkey,
                        L"Snipping tool: 1 rectangle, 2 freeform, 3 window, 4 screen; the picture goes to the clipboard (and Pictures\\Aimon)");
    }
    if (g_cfg.clip_hotkey.vk) {
        help_add_header(L"Send clipboard");
        help_add_hotkey(&g_cfg.clip_hotkey, L"Send the clipboard text (or image) to your phone (also in the Send file menu)");
    }
    if (g_cfg.module_snap && g_cfg.snap_hotkey.vk) {
        help_add_header(L"Send screen");
        help_add_hotkey(&g_cfg.snap_hotkey, L"Snip part of the screen with Windows' tool; the picture goes to your phone");
    }
    if (g_cfg.module_lock && g_cfg.lock_hotkey.vk && !g_cfg.module_vim) {
        help_add_header(L"Keyboard lock");
        help_add_hotkey(&g_cfg.lock_hotkey,
                        L"Lock / unlock the keyboard (all keys ignored)");
    }
    if (!g_cfg.module_vim) {
        help_add_header(L"Vim module");
        help_add_row(L"Off", L"Turn it on in private settings on Aimon menu");
        return;
    }
    help_add_header(L"Global");
    help_add_hotkey(&g_cfg.hint_hotkey,
                    L"Open click hints (press again to rescan)");
    format_key(g_cfg.mouse_mode_key, mode, 64);
    _snwprintf(buf, 127, L"%s tap / hold", mode);
    buf[127] = L'\0';
    help_add_row(buf, L"Mouse mode on/off; hold for momentary");
    if (g_cfg.capslock_off) {
        help_add_row(L"CapsLock state", L"Kept off while Aimon runs");
    } else {
        _snwprintf(buf, 127, L"Shift + %s", mode);
        buf[127] = L'\0';
        help_add_row(buf, L"Real CapsLock (passes through)");
    }
    if (g_cfg.hide_pointer > 0)
        help_add_row(L"Pointer", L"Hidden outside mouse mode; the real mouse shows it");
    if (g_cfg.touch_top > 0)
        help_add_row(L"Touchscreen top", L"A touch there (closing the lid) does not move the pointer");
    if (g_cfg.touchpad_off)
        help_add_row(L"Touchpad", L"Off while Aimon runs; back on when paused, locked or quit");
    if (g_cfg.touchpad_hotkey.vk)
        help_add_hotkey(&g_cfg.touchpad_hotkey, g_cfg.touchpad_off
                        ? L"Touchpad on / off while Aimon runs (on: pointer shown)"
                        : L"Touchpad off / on while Aimon runs (back on when paused, locked or quit)");
    if (g_cfg.notices)
        help_add_row(L"Notices", L"A card at the bottom says what a key switched and which key switches it back");
    if (g_cfg.key_center && g_cfg.center_tap_ms > 0) {
        WCHAR k[16];
        format_key(g_cfg.key_center, k, 16);
        _snwprintf(buf, 127, L"%s %s", k, k);
        buf[127] = L'\0';
        help_add_row(buf, L"Pointer to the middle of the screen (two taps; outside text fields or in mouse mode)");
        _snwprintf(buf, 127, L"Alt + %s %s", k, k);
        buf[127] = L'\0';
        help_add_row(buf, L"The same anywhere, text fields included (both taps swallowed)");
    }
    if (g_cfg.tab_move_tap_ms > 0 && g_cfg.bare_keys)
        help_add_row(L"> > / < <",
                     g_cfg.tab_move_skip[0]
                     ? L"Move the browser tab right / left (outside text fields; not on tab_move_skip pages such as YouTube)"
                     : L"Move the browser tab right / left (outside text fields)");
    if (g_cfg.esc_unfocus)
        help_add_row(L"Esc in a text field",
                     g_cfg.esc_unfocus >= 3
                     ? L"Leave it, in every program (browsers: the focus goes to the page)"
                     : g_cfg.esc_unfocus >= 2
                     ? L"Leave it: the focus goes to the page (browsers and web apps)"
                     : L"Leave it: the focus goes to the page (web browsers)");
    if (g_cfg.alt_unfocus)
        help_add_row(L"Alt + j, f and the other Alt keys in a text field",
                     L"Leave it like Esc (the hints once they are done)");
    if (g_cfg.hold_unfocus > 0 && g_cfg.bare_keys && g_cfg.alt_scroll) {
        _snwprintf(buf, 127, L"j k u d held %d ms in a text field",
                   g_cfg.hold_unfocus);
        buf[127] = L'\0';
        help_add_row(buf, L"Leave it like Esc (the letter is taken back) and scroll");
    }
    help_add_hotkey(&g_cfg.quit_hotkey, L"Quit Aimon");
    if (g_cfg.module_lock && g_cfg.lock_hotkey.vk)
        help_add_hotkey(&g_cfg.lock_hotkey,
                        L"Lock / unlock the keyboard (all keys ignored)");
    if (g_cfg.pause_hotkey.vk) {
        pause_label(buf, 128);
        help_add_row(buf, g_cfg.pause_tap_ms > 0
                     ? L"Pause / resume everything (two quick taps)"
                     : L"Pause / resume everything");
    }
    if (g_cfg.alt_scroll) {
        WCHAR k1[16], k2[16], k3[16], k4[16];
        format_key(g_cfg.key_left, k1, 16);
        format_key(g_cfg.key_down, k2, 16);
        format_key(g_cfg.key_up, k3, 16);
        format_key(g_cfg.key_right, k4, 16);
        if (g_cfg.alt_nav) {
            _snwprintf(buf, 127, L"Alt + %s %s", k2, k3);
            buf[127] = L'\0';
            help_add_row(buf, L"Scroll down / up");
            _snwprintf(buf, 127, L"Alt + %s / %s", k1, k4);
            buf[127] = L'\0';
            help_add_row(buf, L"Back / forward (Alt+Left / Alt+Right)");
            format_key(g_cfg.key_scroll_left, k1, 16);
            format_key(g_cfg.key_scroll_right, k4, 16);
            _snwprintf(buf, 127, L"Alt + %s %s", k1, k4);
            buf[127] = L'\0';
            help_add_row(buf, L"Scroll left / right");
        } else {
            _snwprintf(buf, 127, L"Alt + %s %s %s %s", k1, k2, k3, k4);
            buf[127] = L'\0';
            help_add_row(buf, L"Scroll left / down / up / right");
        }
        format_key(g_cfg.key_scroll_up, k1, 16);
        format_key(g_cfg.key_scroll_down, k2, 16);
        _snwprintf(buf, 127, L"Alt + %s / %s", k1, k2);
        buf[127] = L'\0';
        help_add_row(buf, L"Fast scroll up / down");
        if (g_cfg.key_scroll_end && g_cfg.scroll_end_tap_ms > 0) {
            format_key(g_cfg.key_scroll_end, k1, 16);
            _snwprintf(buf, 127, L"Alt + %s %s / Alt + Shift + %s", k1, k1, k1);
            buf[127] = L'\0';
            help_add_row(buf, L"Scroll to the top / bottom");
        }
    }
    if (g_cfg.bare_keys &&
        (g_cfg.alt_scroll || g_cfg.hint_hotkey.mods == KMOD_ALT))
        help_add_row(L"same keys, no Alt",
                     L"Outside text fields Alt is not needed");
    if (g_cfg.bare_keys && g_cfg.alt_scroll && g_cfg.auto_alt)
        help_add_row(L"where the key types",
                     L"Use Alt once, or press j k d u again or hold it: no Alt there from then");
    if (g_cfg.key_zoom_in || g_cfg.key_zoom_out) {
        WCHAR k1[16], k2[16];
        format_key(g_cfg.key_zoom_in, k1, 16);
        format_key(g_cfg.key_zoom_out, k2, 16);
        _snwprintf(buf, 127, L"Alt + %s / %s", k1, k2);
        buf[127] = L'\0';
        help_add_row(buf, L"Zoom in / out at the pointer like two fingers on a touchpad (hold; always with Alt; Shift and the number pad's + - work too)");
    }
    help_add_row(L"Alt + abbreviation",
                 L"Type a text shortcut (tray: Text shortcuts...)");

    help_add_header(L"Mouse mode");
    help_add_key(g_cfg.key_left, L"Move cursor left");
    help_add_key(g_cfg.key_down, L"Move cursor down");
    help_add_key(g_cfg.key_up, L"Move cursor up");
    help_add_key(g_cfg.key_right, L"Move cursor right");
    help_add_row(L"Shift + move", L"Slow, precise movement");
    if (g_cfg.magnet > 0)
        help_add_row(L"move onto a link",
                     g_cfg.magnet_skip > 0
                         ? L"Pauses where the hand cursor shows (magnet), "
                           L"not once held long (magnet_skip)"
                         : L"Pauses where the hand cursor shows (magnet)");
    help_add_key(g_cfg.key_left_button,
                 L"Left click: tap, double-tap, hold to drag");
    help_add_key(g_cfg.key_right_click, L"Right click");
    help_add_key(g_cfg.key_middle_click, L"Middle click");
    help_add_key(g_cfg.key_drag_toggle,
                 L"Hold / release the left button (drag)");
    help_add_key(g_cfg.key_scroll_up, L"Scroll up");
    help_add_key(g_cfg.key_scroll_down, L"Scroll down");
    help_add_key(g_cfg.key_scroll_left, L"Scroll left");
    help_add_key(g_cfg.key_scroll_right, L"Scroll right");
    if (g_cfg.key_scroll_end && g_cfg.scroll_end_tap_ms > 0) {
        format_key(g_cfg.key_scroll_end, mode, 64);
        _snwprintf(buf, 127, L"%s %s / Shift + %s", mode, mode, mode);
        buf[127] = L'\0';
        help_add_row(buf, L"Scroll to the top / bottom");
    }
    if (g_cfg.key_zoom_in || g_cfg.key_zoom_out) {
        WCHAR k1[16], k2[16];
        format_key(g_cfg.key_zoom_in, k1, 16);
        format_key(g_cfg.key_zoom_out, k2, 16);
        _snwprintf(buf, 127, L"%s / %s", k1, k2);
        buf[127] = L'\0';
        help_add_row(buf, L"Pinch zoom in / out at the pointer (hold)");
    }
    help_add_key(g_cfg.key_hints, L"Click hints (mouse mode ends)");
    help_add_key(g_cfg.key_help, L"This help window (also ?)");
    format_key(g_cfg.key_exit, mode, 64);
    _snwprintf(buf, 127, L"Esc / %s", mode);
    buf[127] = L'\0';
    help_add_row(buf, L"Leave mouse mode");
    help_add_row(L"Menu or dropdown open",
                 L"The move keys steer in it, then every key above works (a picks); other letters go to it");

    help_add_header(L"Hint mode");
    help_add_row(L"type the label", g_cfg.click_return
                 ? L"Click the element (the pointer stays where it was)"
                 : L"Click the element showing it");
    help_add_row(L"Shift / Ctrl + label", L"Right click / double click");
    help_add_row(L"Ctrl+Shift + label", L"Middle click");
    help_add_row(L"Alt + label", L"Move the pointer there, no click");
    if (g_cfg.key_grid)
        help_add_key(g_cfg.key_grid, L"Grid instead of labels, and back");
    help_add_row(L"Tab / Shift+Tab", L"Next / previous monitor");
    format_hotkey(&g_cfg.hint_hotkey, mode, 64);
    _snwprintf(buf, 127, L"%s again", mode);
    buf[127] = L'\0';
    help_add_row(buf, L"Rescan (Esc closes)");

    if (g_cfg.secretary_enabled) {
        help_add_header(L"Desktop secretary");
        help_add_row(L"Click / drag", L"Open shortcuts / move the secretary");
        if (g_cfg.secretary_shift_tap)
            help_add_row(L"Shift twice", L"Open or close the shortcuts (in a text field too)");
        help_add_row(L"1-9 / Esc", L"Open a full-screen shortcut / close the bubble");
        help_add_row(L"Tab / Shift+Tab", L"Move between bubble actions and use Enter to select");
        help_add_row(L"A-Z", L"Press the bubble button that has that letter (Aimon menu > settings > bubble layout), as the first key typed");
        help_add_row(L"Drag a row or a button", L"Move it in the bubble, for every PC and phone (Alt+arrows: the highlighted one; Aimon menu and quit stay last)");
        help_add_row(L"Up / Down / wheel", L"Scroll the shortcut list (8 rows show, up to 30 shortcuts; a finger can drag it)");
        help_add_row(L"Right-click", L"Summon Aimon, open Aimon menu or quit");
        help_add_row(L"Summon widget", L"Press: summon her here; long press or right-click: the same menu as the tray");
        help_add_row(L"[secretary] size", L"1-5: 60, 80, 100 (3), 125 or 150 percent, this PC only; Aimon menu -> 설정 -> 이 PC changes it");
        help_add_row(L"[secretary] enabled", L"Set to 0 in the settings file to hide the secretary");
        help_add_row(L"[secretary] play", L"Set to 0 to stop exploring, scampers and play with the pointer");
        help_add_row(L"[secretary] smooth", L"Set to 0 to hold each drawing instead of easing every display refresh");
        help_add_row(L"Tray: 아이몬을 이 PC로 소환", L"Bring her to this PC; she teleports off the phone or other PC first, never on two screens");
    help_add_row(L"Tray: 아이몬 메뉴", L"The web page: level, stat points, PvP, where she is, and every device's menu to use remotely");
    }

    // The grid opens with hint_mode = grid or the grid key.
    if (g_cfg.hint_mode != HINT_MODE_GRID && !g_cfg.key_grid)
        return;
    help_add_header(L"Grid");
    help_add_row(L"row letter, column letter", L"Pick a grid cell");
    help_add_row(L"subgrid key", L"Pick a point inside the cell");
    help_add_row(L"Enter", L"Click the cell centre");
    help_add_row(L"Space", L"Move the cursor only");
    help_add_row(L"Shift / Ctrl + final key", L"Right click / double click");
    help_add_row(L"Ctrl+Shift + final key", L"Middle click");
    help_add_row(L"Backspace", L"Undo one step");
    help_add_row(L"Tab / Shift+Tab", L"Next / previous monitor");
    help_add_row(L"Esc", L"Cancel");
}

static int text_width(HDC dc, HFONT font, const WCHAR *text)
{
    HFONT old = (HFONT)SelectObject(dc, font);
    SIZE  sz;
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

static HFONT make_font(int px, int weight)
{
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

static void help_delete_fonts(void)
{
    if (g_help_title_font) {
        DeleteObject(g_help_title_font);
        g_help_title_font = NULL;
    }
    if (g_help_section_font) {
        DeleteObject(g_help_section_font);
        g_help_section_font = NULL;
    }
    if (g_help_body_font) {
        DeleteObject(g_help_body_font);
        g_help_body_font = NULL;
    }
}

static int scaled_px(int px, int dpi, int scale)
{
    return MulDiv(MulDiv(px, dpi, 96), scale, 100);
}

static BOOL help_make_fonts(int dpi, int scale)
{
    int title   = scaled_px(20, dpi, scale);
    int section = scaled_px(15, dpi, scale);
    int body    = scaled_px(13, dpi, scale);

    if (title < 1)
        title = 1;
    if (section < 1)
        section = 1;
    if (body < 1)
        body = 1;
    g_help_title_font = make_font(title, FW_BOLD);
    g_help_section_font = make_font(section, FW_BOLD);
    g_help_body_font = make_font(body, FW_NORMAL);
    if (!g_help_title_font || !g_help_section_font || !g_help_body_font) {
        help_delete_fonts();
        return FALSE;
    }
    return TRUE;
}

// Splits the contiguous sections into k columns, minimising the tallest column.
static int help_partition(const int *prefix, int count, int k,
                          int split[][HELP_MAX_ROWS + 1])
{
    int best[HELP_MAX_ROWS + 1][HELP_MAX_ROWS + 1];
    int i, j, p, sum, cand;

    for (j = 0; j <= k; j++) {
        for (i = 0; i <= count; i++) {
            best[j][i] = HELP_INF;
            split[j][i] = -1;
        }
    }
    best[0][0] = 0;
    for (j = 1; j <= k; j++) {
        for (i = 1; i <= count; i++) {
            for (p = j - 1; p < i; p++) {
                if (best[j - 1][p] >= HELP_INF)
                    continue;
                sum = prefix[i] - prefix[p];
                cand = best[j - 1][p] > sum ? best[j - 1][p] : sum;
                if (cand < best[j][i]) {
                    best[j][i] = cand;
                    split[j][i] = p;
                }
            }
        }
    }
    return best[k][count];
}

// Measures the rows and stores where each one goes, in one or more balanced
// columns. Returns FALSE only when strict and no layout fits the work area.
static BOOL help_layout(HDC dc, const RECT *work, int dpi, int scale,
                        BOOL strict, int *out_w, int *out_h)
{
    int      i, j, k, p;
    int      maxkey = 0, maxdesc = 0, titlew;
    int      pad, gap, line, title_line, section_line, sec_gap, footer_gap;
    int      colw, colgap, width, footer_h, avail, maxcol;
    int      workw, workh, w_limit, h_limit, y0, tail, bottom;
    int      sec_start[HELP_MAX_ROWS], sec_rows[HELP_MAX_ROWS];
    int      sec_h[HELP_MAX_ROWS], prefix[HELP_MAX_ROWS + 1];
    int      starts[HELP_MAX_ROWS], ends[HELP_MAX_ROWS];
    int      split[HELP_MAX_ROWS + 1][HELP_MAX_ROWS + 1];
    int      sec_count = 0, chosen_k = 0;
    BOOL     found = FALSE;
    WCHAR    footer[512];
    RECT     fr;
    HelpRow *r;

    pad          = scaled_px(20, dpi, scale);
    gap          = scaled_px(20, dpi, scale);
    line         = scaled_px(22, dpi, scale);
    title_line   = scaled_px(30, dpi, scale);
    section_line = scaled_px(26, dpi, scale);
    sec_gap      = scaled_px(10, dpi, scale);
    footer_gap   = scaled_px(12, dpi, scale);
    tail         = scaled_px(10, dpi, scale);
    if (line < 1)
        line = 1;
    if (title_line < 1)
        title_line = 1;
    if (section_line < 1)
        section_line = 1;

    titlew = text_width(dc, g_help_title_font, HELP_TITLE);
    for (i = 0; i < g_help_row_count; i++) {
        int w;
        r = &g_help_rows[i];
        if (r->section)
            continue;
        w = text_width(dc, g_help_body_font, r->key);
        if (w > maxkey)
            maxkey = w;
        w = text_width(dc, g_help_body_font, r->desc);
        if (w > maxdesc)
            maxdesc = w;
    }

    g_help_pad  = pad;
    g_help_gap  = gap;
    g_help_keyw = maxkey + scaled_px(28, dpi, scale);

    workw = (int)(work->right - work->left);
    workh = (int)(work->bottom - work->top);
    w_limit = workw - scaled_px(40, dpi, scale);
    h_limit = workh - scaled_px(40, dpi, scale);
    if (w_limit < 1)
        w_limit = workw;
    if (h_limit < 1)
        h_limit = workh;

    y0 = pad + title_line + scaled_px(4, dpi, scale);

    for (i = 0; i < g_help_row_count; i++) {
        if (g_help_rows[i].section) {
            if (sec_count >= HELP_MAX_ROWS)
                break;
            sec_start[sec_count] = i;
            sec_rows[sec_count] = 0;
            sec_count++;
        } else if (sec_count > 0) {
            sec_rows[sec_count - 1]++;
        }
    }
    prefix[0] = 0;
    for (i = 0; i < sec_count; i++) {
        sec_h[i] = (i ? sec_gap : 0) + section_line + sec_rows[i] * line;
        prefix[i + 1] = prefix[i] + sec_h[i];
    }

    _snwprintf(footer, 511, L"Settings: %s (saved changes apply immediately)",
               config_path());
    footer[511] = L'\0';

    colgap = pad;
    colw = g_help_keyw + gap + maxdesc;

    for (k = 1; k <= sec_count; k++) {
        width = pad * 2 + k * colw + (k - 1) * colgap;
        if (width < titlew + pad * 2)
            width = titlew + pad * 2;
        fr.left   = 0;
        fr.top    = 0;
        fr.right  = width - pad * 2;
        if (fr.right < 1)
            fr.right = 1;
        fr.bottom = 0;
        DrawTextW(dc, footer, -1, &fr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        footer_h = fr.bottom;
        avail = h_limit - y0 - footer_gap - footer_h - tail - line - pad;
        maxcol = help_partition(prefix, sec_count, k, split);
        if (maxcol < HELP_INF && maxcol <= avail &&
            (!strict || width <= w_limit)) {
            found = TRUE;
            chosen_k = k;
            break;
        }
    }

    if (!found) {
        if (strict)
            return FALSE;
        // Last resort: as many columns as sections, then clip to the work area.
        chosen_k = sec_count > 0 ? sec_count : 1;
        width = pad * 2 + chosen_k * colw + (chosen_k - 1) * colgap;
        if (width < titlew + pad * 2)
            width = titlew + pad * 2;
        fr.left   = 0;
        fr.top    = 0;
        fr.right  = width - pad * 2;
        if (fr.right < 1)
            fr.right = 1;
        fr.bottom = 0;
        DrawTextW(dc, footer, -1, &fr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        footer_h = fr.bottom;
        maxcol = help_partition(prefix, sec_count, chosen_k, split);
        if (maxcol >= HELP_INF)
            maxcol = 0;
    }

    p = sec_count;
    for (k = chosen_k; k >= 1; k--) {
        int start = split[k][p];
        if (start < 0)
            start = 0;
        starts[k - 1] = start;
        ends[k - 1] = p;
        p = start;
    }
    for (k = 0; k < chosen_k; k++) {
        int col_left = pad + k * (colw + colgap);
        int y = y0;
        for (j = starts[k]; j < ends[k]; j++) {
            int row;
            if (j != starts[k])
                y += sec_gap;
            r = &g_help_rows[sec_start[j]];
            r->x = col_left;
            r->y = y;
            y += section_line;
            for (row = sec_start[j] + 1;
                 row <= sec_start[j] + sec_rows[j]; row++) {
                g_help_rows[row].x = col_left;
                g_help_rows[row].y = y;
                y += line;
            }
        }
    }

    bottom = y0 + maxcol;
    g_help_footer_y = bottom + footer_gap;
    g_help_footer_h = footer_h;
    g_help_hint_y   = g_help_footer_y + footer_h + tail;
    *out_h = g_help_hint_y + line + pad;
    *out_w = width;

    if (!strict) {
        if (*out_w > w_limit)
            *out_w = w_limit;
        if (*out_h > h_limit)
            *out_h = h_limit;
    }
    return TRUE;
}

static void help_paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC         dc = BeginPaint(hwnd, &ps);
    RECT        rc;
    HDC         mem;
    HBITMAP     bmp, old_bmp;
    HBRUSH      bg;
    int         i;
    WCHAR       footer[512];
    const WCHAR *hint = L"Press any key or click to close";
    RECT        fr;

    GetClientRect(hwnd, &rc);
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    old_bmp = (HBITMAP)SelectObject(mem, bmp);

    bg = CreateSolidBrush(RGB(30, 30, 30));
    FillRect(mem, &rc, bg);
    DeleteObject(bg);
    SetBkMode(mem, TRANSPARENT);

    SelectObject(mem, g_help_title_font);
    SetTextColor(mem, RGB(255, 255, 255));
    TextOutW(mem, g_help_pad, g_help_pad, HELP_TITLE,
             (int)wcslen(HELP_TITLE));

    for (i = 0; i < g_help_row_count; i++) {
        HelpRow *r = &g_help_rows[i];
        if (r->section) {
            SelectObject(mem, g_help_section_font);
            SetTextColor(mem, RGB(154, 160, 166));
            TextOutW(mem, r->x, r->y, r->section,
                     (int)wcslen(r->section));
        } else {
            SelectObject(mem, g_help_body_font);
            SetTextColor(mem, RGB(77, 163, 255));
            TextOutW(mem, r->x, r->y, r->key, (int)wcslen(r->key));
            SetTextColor(mem, RGB(221, 221, 221));
            TextOutW(mem, r->x + g_help_keyw + g_help_gap, r->y,
                     r->desc, (int)wcslen(r->desc));
        }
    }

    _snwprintf(footer, 511, L"Settings: %s (saved changes apply immediately)",
               config_path());
    footer[511] = L'\0';
    SelectObject(mem, g_help_body_font);
    SetTextColor(mem, RGB(170, 170, 170));
    fr.left   = g_help_pad;
    fr.top    = g_help_footer_y;
    fr.right  = rc.right - g_help_pad;
    fr.bottom = g_help_footer_y + g_help_footer_h;
    DrawTextW(mem, footer, -1, &fr, DT_WORDBREAK | DT_NOPREFIX);

    SetTextColor(mem, RGB(130, 130, 130));
    TextOutW(mem, g_help_pad, g_help_hint_y, hint, (int)wcslen(hint));

    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK help_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                      LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        help_paint(hwnd);
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        help_close();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE &&
            GetTickCount() - g_help_shown_tick > 250)
            help_close();
        return 0;
    case WM_DESTROY:
        help_delete_fonts();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL help_register_class(void)
{
    WNDCLASSEXW wc;

    if (g_help_class_registered)
        return TRUE;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = help_wnd_proc;
    wc.hInstance     = g_hinst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon         = app_load_icon(GetSystemMetrics(SM_CXICON),
                                     GetSystemMetrics(SM_CYICON));
    wc.hIconSm       = app_load_icon(GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON));
    wc.lpszClassName = HELP_CLASS;
    if (!RegisterClassExW(&wc))
        return FALSE;
    g_help_class_registered = TRUE;
    return TRUE;
}

static void help_open(void)
{
    MONITORINFO mi;
    POINT       pt;
    HMONITOR    mon;
    UINT        dpi;
    HDC         dc;
    HFONT       old;
    RECT        work;
    int         scale, width = 0, height = 0, x, yy;
    BOOL        fit = FALSE;

    if (g_help_wnd)
        return;
    if (!help_register_class())
        return;

    build_help_rows();

    pt.x = 0;
    pt.y = 0;
    GetCursorPos(&pt);
    mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    dpi = dpi_for_monitor(mon);

    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi))
        work = mi.rcWork;
    else
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);

    for (scale = 100; scale >= 50; scale -= 5) {
        if (!help_make_fonts((int)dpi, scale))
            return;
        dc = GetDC(NULL);
        old = (HFONT)SelectObject(dc, g_help_body_font);
        fit = help_layout(dc, &work, (int)dpi, scale, TRUE, &width, &height);
        SelectObject(dc, old);
        ReleaseDC(NULL, dc);
        if (fit)
            break;
        help_delete_fonts();
    }
    if (!fit) {
        scale = 50;
        if (!help_make_fonts((int)dpi, scale))
            return;
        dc = GetDC(NULL);
        old = (HFONT)SelectObject(dc, g_help_body_font);
        help_layout(dc, &work, (int)dpi, scale, FALSE, &width, &height);
        SelectObject(dc, old);
        ReleaseDC(NULL, dc);
    }

    if (work.right > work.left && work.bottom > work.top) {
        x = (int)work.left + ((int)(work.right - work.left) - width) / 2;
        yy = (int)work.top + ((int)(work.bottom - work.top) - height) / 2;
    } else {
        x = (int)work.left;
        yy = (int)work.top;
    }
    if (x + width > work.right)
        x = (int)work.right - width;
    if (yy + height > work.bottom)
        yy = (int)work.bottom - height;
    if (x < work.left)
        x = (int)work.left;
    if (yy < work.top)
        yy = (int)work.top;

    g_help_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                 HELP_CLASS, HELP_TITLE,
                                 WS_POPUP, x, yy, width, height, NULL, NULL,
                                 g_hinst, NULL);
    if (!g_help_wnd) {
        app_log(L"help: CreateWindowEx failed (%lu)", GetLastError());
        help_delete_fonts();
        return;
    }

    g_help_shown_tick = GetTickCount();
    ShowWindow(g_help_wnd, SW_SHOW);
    SetForegroundWindow(g_help_wnd);
    SetFocus(g_help_wnd);
    InvalidateRect(g_help_wnd, NULL, TRUE);
    app_log(L"help: opened");
}

static void help_close(void)
{
    HWND h = g_help_wnd;

    if (!h)
        return;
    g_help_wnd = NULL;
    DestroyWindow(h);
    app_log(L"help: closed");
}

void help_toggle(void)
{
    if (g_help_wnd)
        help_close();
    else
        help_open();
}
