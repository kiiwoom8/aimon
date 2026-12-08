// aimon_web.c - 아이몬 메뉴 (the web page) in Aimon's own window: a WebView2 control in a second process, `Aimon.exe --web`.
//
// One window: the main process (aimon_net.c aimon_web_open_at) raises the one that is there, or starts the process at once
// and hands it the signed-in address (webCode: #c=<one-time code>) by WM_COPYDATA when the server answers. Its own process,
// so vim hints label the page (hint.c skips Aimon's own windows) and a page that hangs never stops her. Closing hides it,
// so the next opening is instant; 10 minutes hidden, it quits. A new Aimon (an update) makes a hidden one quit at once and
// a shown one when it is closed, so the old exe is not kept open; another account makes it quit at once.
// The page's own address stays in the window; every other address and every new window open in the default browser. A
// page that turns to the Google sign-in asks the main process for a fresh one-time code instead (WM_APP_WEB_CODE), since
// the PC is signed in already.
// WebView2Loader.dll (Microsoft, BSD-3-Clause: assets/webview2/LICENSE.txt) is inside the exe (RCDATA) and is written to
// %LOCALAPPDATA%\Aimon\ when it is missing or differs; the profile (the page's stored session) is %LOCALAPPDATA%\Aimon\WebView2.
// No WebView2 runtime, or the 64-bit build (only the 32-bit loader is inside): aimon_net.c opens Chrome or Edge as before.
// The few COM methods used are called by their vtable slot, from WebView2.h 1.0.4370.26.
#include "common.h"
#include "aimon_text.h"
#include <objbase.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#ifndef SHGFP_TYPE_CURRENT
#define SHGFP_TYPE_CURRENT 0
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

#define WEB_CLASS      L"AimonWebWindow"
#define WEB_CD_NAV     0x4E415657u               // WM_COPYDATA: an address of the page to show (UTF-16)
#define WEB_M_RAISE    (WM_APP + 1)               // show it and bring it to the front
#define WEB_M_STALE    (WM_APP + 2)               // another Aimon started: quit when hidden
#define WEB_M_QUIT     (WM_APP + 3)               // another account: quit now
#define WEB_TM_IDLE    1
#define WEB_IDLE_MS    (10 * 60 * 1000)
#define WEB_PLACE_KEY  L"Software\\vim mouse\\Web"
#define WV_CLIENT_KEY  L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
#define WIDEN2(x)      L##x
#define WIDEN(x)       WIDEN2(x)

// ---------------------------------------------------------------------------
// The main process's side: is there a runtime, start, raise, hand over an address

static HANDLE g_web_proc;   // the web process this Aimon started (to notice it gave up); set by web_start_thread

// The window's process starts on a thread of its own, never on the UI thread. Windows checks an exe it has never seen
// inside CreateProcess, before any of its code runs (58-118 s for a new Aimon build on Kim's PC, tools/aimon_swap.py), and
// GetModuleFileName still names Aimon.exe after a local build renamed the running file to Aimon.exe.old and put the new
// build in its place. On the UI thread 아이몬 메뉴 then froze her for over a minute and her guard ended the run as hung
// (2026-12-09 03:32: "the hung run's UI thread was at ntdll.dll!NtCreateUserProcess < KERNELBASE.dll!CreateProcessInternalW").
// 1 while the thread is inside CreateProcess; g_web_exe and g_web_cmd are its own until then (one start at a time).
static volatile LONG g_web_starting;
static WCHAR g_web_exe[APP_PATH_MAX], g_web_cmd[APP_PATH_MAX + 64];
#define WEB_START_SLOW_MS 3000   // a start this slow is Windows' check (a start otherwise takes about 0.1 s): logged

// a one-time code's memory, zeroed (the compiler may not drop these stores)
static void wipe(void *p, size_t n)
{
    volatile unsigned char *b = (volatile unsigned char *)p;
    while (n--) *b++ = 0;
}

HWND web_client_window(void) { return FindWindowW(WEB_CLASS, NULL); }

// The WebView2 runtime is installed (Microsoft's documented check: the version under EdgeUpdate\Clients).
BOOL web_client_usable(void)
{
#ifdef _WIN64
    return FALSE;   // only the 32-bit loader is inside the exe
#else
    static const struct { HKEY root; const WCHAR *key; } where[3] = {
        {HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"},
        {HKEY_LOCAL_MACHINE, WV_CLIENT_KEY},
        {HKEY_CURRENT_USER, WV_CLIENT_KEY}};
    int i;
    for (i = 0; i < 3; ++i) {
        WCHAR pv[40];
        DWORD size = sizeof(pv) - sizeof(WCHAR), type = 0;
        HKEY k;
        if (RegOpenKeyExW(where[i].root, where[i].key, 0, KEY_READ | KEY_WOW64_32KEY, &k) != ERROR_SUCCESS) continue;
        ZeroMemory(pv, sizeof(pv));
        if (RegQueryValueExW(k, L"pv", NULL, &type, (BYTE *)pv, &size) != ERROR_SUCCESS || type != REG_SZ) pv[0] = 0;
        RegCloseKey(k);
        if (pv[0] && wcscmp(pv, L"0.0.0.0") != 0) return TRUE;
    }
    return FALSE;
#endif
}

static void let_front(HWND h)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid) AllowSetForegroundWindow(pid);
}

// UI thread: the window there is shown and raised. FALSE: there is none.
BOOL web_client_show(void)
{
    HWND h = web_client_window();
    if (!h) return FALSE;
    let_front(h);
    PostMessageW(h, WEB_M_RAISE, 0, 0);
    return TRUE;
}

static DWORD WINAPI web_start_thread(LPVOID arg)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD t0 = GetTickCount(), took;
    HANDLE old;
    (void)arg;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (CreateProcessW(g_web_exe, g_web_cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        took = GetTickCount() - t0;
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        old = (HANDLE)InterlockedExchangePointer(&g_web_proc, pi.hProcess);
        if (old) CloseHandle(old);
        if (took >= WEB_START_SLOW_MS)
            app_log(L"web: the window's process took %lu ms to start (Windows checked a build it had not seen)",
                    (unsigned long)took);
    } else {
        app_log(L"web: the window's process did not start (%lu)", GetLastError());
    }
    InterlockedExchange(&g_web_starting, 0);
    return 0;
}

// UI thread: starts the window's process (it shows at once; the address follows) on web_start_thread, so the UI thread
// never waits for CreateProcess. TRUE: starting, started or there already; whether it started at all shows in
// web_client_deliver.
BOOL web_client_start(void)
{
    HANDLE t;
    DWORD n;
    if (web_client_window() || g_web_starting) return TRUE;
    if (g_web_proc && WaitForSingleObject(g_web_proc, 0) == WAIT_TIMEOUT) return TRUE;   // started, no window yet
    n = GetModuleFileNameW(NULL, g_web_exe, APP_PATH_MAX);
    if (n == 0 || n >= APP_PATH_MAX) return FALSE;
    _snwprintf(g_web_cmd, APP_PATH_MAX + 64, L"\"%ls\" --web --lang %d", g_web_exe, text_lang());
    g_web_cmd[APP_PATH_MAX + 63] = 0;
    InterlockedExchange(&g_web_starting, 1);
    t = CreateThread(NULL, 0, web_start_thread, NULL, 0, NULL);
    if (!t) {
        InterlockedExchange(&g_web_starting, 0);
        app_log(L"web: the window's process could not be started (%lu)", GetLastError());
        return FALSE;
    }
    CloseHandle(t);
    return TRUE;
}

// Any thread but the UI thread: waits while web_start_thread is inside CreateProcess, up to wait_ms. TRUE: it is not
// (started, failed, or no start asked for).
BOOL web_client_wait_start(DWORD wait_ms)
{
    DWORD t0 = GetTickCount();
    while (g_web_starting) {
        if (GetTickCount() - t0 >= wait_ms) return FALSE;
        Sleep(50);
    }
    return TRUE;
}

// Any thread but the UI thread: hands the window an address of the page (UTF-8), waiting up to wait_ms for a window still
// starting (after the start itself, up to WEB_START_WAIT_MS). FALSE: no window took it (its process did not start or gave
// up: no runtime, a broken one).
BOOL web_client_deliver(const char *url, DWORD wait_ms)
{
    WCHAR w[1100];
    COPYDATASTRUCT cd;
    DWORD t0;
    DWORD_PTR res = 0;
    HWND h;
    BOOL ok;
    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, w, 1100) <= 0) return FALSE;
    web_client_wait_start(WEB_START_WAIT_MS);
    t0 = GetTickCount();
    for (;;) {
        h = web_client_window();
        if (h) break;
        if (!g_web_proc || WaitForSingleObject(g_web_proc, 0) != WAIT_TIMEOUT || GetTickCount() - t0 > wait_ms) {
            wipe(w, sizeof(w));
            return FALSE;
        }
        Sleep(50);
    }
    cd.dwData = WEB_CD_NAV;
    cd.cbData = (DWORD)((wcslen(w) + 1) * sizeof(WCHAR));
    cd.lpData = w;
    let_front(h);
    ok = SendMessageTimeoutW(h, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 5000, &res) && res;
    wipe(w, sizeof(w));   // a one-time code
    return ok;
}

// A new Aimon started (an update): a window left by the last one quits once hidden. quit: now (another account).
void web_client_stale(BOOL quit)
{
    HWND h = web_client_window();
    if (h) PostMessageW(h, quit ? WEB_M_QUIT : WEB_M_STALE, 0, 0);
}

// ---------------------------------------------------------------------------
// The window's side (the --web process): WebView2 by vtable slot

typedef struct { void **lpVtbl; } WvObj;            // any WebView2 COM object
typedef struct { INT64 value; } WvToken;            // EventRegistrationToken
typedef struct { BYTE A, R, G, B; } WvColor;        // COREWEBVIEW2_COLOR
#define WV(o) (((WvObj *)(o))->lpVtbl)

typedef ULONG (WINAPI *WvUlongFn)(void *);
typedef HRESULT (WINAPI *WvQiFn)(void *, REFIID, void **);
typedef HRESULT (WINAPI *WvAddFn)(void *, void *, WvToken *);
typedef HRESULT (WINAPI *WvBoolFn)(void *, BOOL);
typedef HRESULT (WINAPI *WvVoidFn)(void *);
typedef HRESULT (WINAPI *WvStrFn)(void *, LPCWSTR);
typedef HRESULT (WINAPI *WvGetStrFn)(void *, LPWSTR *);
typedef HRESULT (WINAPI *WvGetIntFn)(void *, int *);
typedef HRESULT (WINAPI *WvGetUintFn)(void *, UINT *);
typedef HRESULT (WINAPI *WvRectFn)(void *, RECT);
typedef HRESULT (WINAPI *WvColorFn)(void *, WvColor);
typedef HRESULT (WINAPI *WvGetObjFn)(void *, void **);
typedef HRESULT (WINAPI *WvFocusFn)(void *, int);
typedef HRESULT (WINAPI *WvCtlFn)(void *, HWND, void *);
typedef HRESULT (WINAPI *WvCreateEnvFn)(PCWSTR, PCWSTR, void *, void *);

// slots (WebView2.h): ICoreWebView2Environment, ICoreWebView2Controller(2), ICoreWebView2, ICoreWebView2Settings, event args
enum { ENV_CREATE_CONTROLLER = 3,
       CTL_PUT_VISIBLE = 4, CTL_PUT_BOUNDS = 6, CTL_MOVE_FOCUS = 12, CTL_ADD_ACCEL = 19, CTL_PARENT_MOVED = 23, CTL_CLOSE = 24,
       CTL_GET_WEBVIEW = 25, CTL2_PUT_BACKGROUND = 27,
       WV_GET_SETTINGS = 3, WV_NAVIGATE = 5, WV_ADD_NAV_START = 7, WV_ADD_FAILED = 25, WV_RELOAD = 31, WV_ADD_NEW_WINDOW = 44,
       WV_ADD_CLOSE = 59,
       SET_STATUS_BAR = 10, SET_DEVTOOLS = 12,
       NAV_GET_URI = 3, NAV_PUT_CANCEL = 8, NEW_GET_URI = 3, NEW_PUT_HANDLED = 6,
       KEY_GET_KIND = 3, KEY_GET_VK = 4, KEY_PUT_HANDLED = 8, FAIL_GET_KIND = 3 };

static const IID IID_WvEnvDone = {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
static const IID IID_WvCtlDone = {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
static const IID IID_WvNavStart = {0x9adbe429, 0xf36d, 0x432b, {0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3}};
static const IID IID_WvNewWindow = {0xd4c185fe, 0xc81c, 0x4989, {0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51}};
static const IID IID_WvFailed = {0x79e0aea4, 0x990b, 0x42d9, {0xaa, 0x1d, 0x0f, 0xcc, 0x2e, 0x5b, 0xc7, 0xf1}};
static const IID IID_WvAccel = {0xb29c7e28, 0xfa79, 0x41a8, {0x8e, 0x44, 0x65, 0x81, 0x1c, 0x76, 0xdc, 0xb2}};
static const IID IID_WvClose = {0x5c19e9e0, 0x092f, 0x486b, {0xaf, 0xa5, 0xca, 0x82, 0x31, 0x91, 0x30, 0x39}};
static const IID IID_WvController2 = {0xc979903e, 0xd4ca, 0x4228, {0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab}};

// Our handlers: static objects (AddRef / Release count nothing), QueryInterface answers IUnknown and their own interface.
typedef struct WvHandler WvHandler;
typedef struct {
    HRESULT (WINAPI *qi)(WvHandler *, REFIID, void **);
    ULONG (WINAPI *add_ref)(WvHandler *);
    ULONG (WINAPI *release)(WvHandler *);
    HRESULT (WINAPI *invoke)(WvHandler *, HRESULT, void *);
} WvDoneVtbl;                                       // ...CompletedHandler: Invoke(errorCode, result)
typedef struct {
    HRESULT (WINAPI *qi)(WvHandler *, REFIID, void **);
    ULONG (WINAPI *add_ref)(WvHandler *);
    ULONG (WINAPI *release)(WvHandler *);
    HRESULT (WINAPI *invoke)(WvHandler *, void *, void *);
} WvEventVtbl;                                      // ...EventHandler: Invoke(sender, args)
struct WvHandler { const void *vtbl; const IID *iid; };

static HRESULT WINAPI h_qi(WvHandler *h, REFIID riid, void **out)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, h->iid)) { *out = h; return S_OK; }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI h_ref(WvHandler *h) { (void)h; return 1; }

static HRESULT WINAPI on_env(WvHandler *h, HRESULT hr, void *env);
static HRESULT WINAPI on_ctl(WvHandler *h, HRESULT hr, void *ctl);
static HRESULT WINAPI on_nav(WvHandler *h, void *sender, void *args);
static HRESULT WINAPI on_new_window(WvHandler *h, void *sender, void *args);
static HRESULT WINAPI on_failed(WvHandler *h, void *sender, void *args);
static HRESULT WINAPI on_key(WvHandler *h, void *sender, void *args);
static HRESULT WINAPI on_close(WvHandler *h, void *sender, void *args);

static const WvDoneVtbl v_env = {h_qi, h_ref, h_ref, on_env}, v_ctl = {h_qi, h_ref, h_ref, on_ctl};
static const WvEventVtbl v_nav = {h_qi, h_ref, h_ref, on_nav}, v_new = {h_qi, h_ref, h_ref, on_new_window},
                         v_failed = {h_qi, h_ref, h_ref, on_failed}, v_key = {h_qi, h_ref, h_ref, on_key},
                         v_close = {h_qi, h_ref, h_ref, on_close};
static WvHandler h_env = {&v_env, &IID_WvEnvDone}, h_ctl = {&v_ctl, &IID_WvCtlDone}, h_nav = {&v_nav, &IID_WvNavStart},
                 h_new = {&v_new, &IID_WvNewWindow}, h_failed = {&v_failed, &IID_WvFailed}, h_key = {&v_key, &IID_WvAccel},
                 h_close = {&v_close, &IID_WvClose};

static HWND g_wnd;
static void *g_ctl, *g_view;                          // ICoreWebView2Controller, ICoreWebView2 (held)
static BOOL g_stale, g_dead;
static WCHAR g_pending[1100];                         // an address that came before the control was ready
static DWORD g_asked_code;                            // when the main process was last asked for a fresh sign-in

static void wv_release(void **o)
{
    if (*o) { ((WvUlongFn)WV(*o)[2])(*o); *o = NULL; }
}

static BOOL is_dark(void)
{
    DWORD v = 1, size = sizeof(v);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"AppsUseLightTheme", NULL, NULL, (BYTE *)&v, &size) != ERROR_SUCCESS) v = 1;
        RegCloseKey(k);
    }
    return v == 0;
}

// The page's own background (server/web.html --bg), so nothing flashes white while it loads
static COLORREF page_bg(void) { return is_dark() ? RGB(0x0b, 0x0c, 0x0f) : RGB(0xf4, 0xf5, 0xf7); }

static void title_theme(HWND h)
{
    typedef HRESULT (WINAPI *DwmSetFn)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    DwmSetFn set = dwm ? (DwmSetFn)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute") : NULL;
    BOOL dark = is_dark();
    if (set && FAILED(set(h, 20, &dark, sizeof(dark)))) set(h, 19, &dark, sizeof(dark));   // DWMWA_USE_IMMERSIVE_DARK_MODE
    if (dwm) FreeLibrary(dwm);
}

static void apply_background(void)
{
    void *ctl2 = NULL;
    COLORREF c = page_bg();
    WvColor col;
    if (!g_ctl || FAILED(((WvQiFn)WV(g_ctl)[0])(g_ctl, &IID_WvController2, &ctl2)) || !ctl2) return;
    col.A = 255;
    col.R = GetRValue(c);
    col.G = GetGValue(c);
    col.B = GetBValue(c);
    ((WvColorFn)WV(ctl2)[CTL2_PUT_BACKGROUND])(ctl2, col);
    wv_release(&ctl2);
}

static void fit(void)
{
    RECT rc;
    if (!g_ctl) return;
    GetClientRect(g_wnd, &rc);
    ((WvRectFn)WV(g_ctl)[CTL_PUT_BOUNDS])(g_ctl, rc);
}

// The page's own host (or nothing at all)
static BOOL ours(const WCHAR *u)
{
    static const WCHAR page[] = WIDEN(AIMON_WEB_PAGE);
    return wcsncmp(u, page, wcslen(page)) == 0 || wcsncmp(u, L"about:", 6) == 0 || wcsncmp(u, L"data:", 5) == 0;
}

// The Google sign-in (the page lost its session): the PC is signed in, so a fresh one-time code is the way back in.
static BOOL sign_in(const WCHAR *u)
{
    return wcsncmp(u, L"https://accounts.google.com/", 28) == 0 || wcsncmp(u, L"https://script.google.com/", 26) == 0;
}

static void open_outside(const WCHAR *u)
{
    if (wcsncmp(u, L"https://", 8) == 0 || wcsncmp(u, L"http://", 7) == 0 || wcsncmp(u, L"mailto:", 7) == 0)
        ShellExecuteW(NULL, L"open", u, NULL, NULL, SW_SHOWNORMAL);
}

static void navigate(const WCHAR *u)
{
    if (g_view) ((WvStrFn)WV(g_view)[WV_NAVIGATE])(g_view, u);
    else lstrcpynW(g_pending, u, 1100);
}

static void save_place(void)
{
    WINDOWPLACEMENT wp;
    HKEY k;
    INT32 v[5];
    wp.length = sizeof(wp);
    if (!g_wnd || !GetWindowPlacement(g_wnd, &wp)) return;
    v[0] = wp.rcNormalPosition.left;
    v[1] = wp.rcNormalPosition.top;
    v[2] = wp.rcNormalPosition.right;
    v[3] = wp.rcNormalPosition.bottom;
    v[4] = wp.showCmd == SW_SHOWMAXIMIZED || (IsWindowVisible(g_wnd) && IsZoomed(g_wnd));
    if (RegCreateKeyExW(HKEY_CURRENT_USER, WEB_PLACE_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"Place", 0, REG_BINARY, (const BYTE *)v, sizeof(v));
        RegCloseKey(k);
    }
}

// Where it was last (on a screen that is still there), else 760 x 900 in the middle of the screen the pointer is on.
static BOOL load_place(RECT *r, BOOL *maxed)
{
    INT32 v[5];
    DWORD size = sizeof(v), type = 0;
    HKEY k;
    BOOL ok = FALSE;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, WEB_PLACE_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExW(k, L"Place", NULL, &type, (BYTE *)v, &size) == ERROR_SUCCESS && type == REG_BINARY && size == sizeof(v);
        RegCloseKey(k);
    }
    if (ok) {
        SetRect(r, v[0], v[1], v[2], v[3]);
        *maxed = v[4] != 0;
        ok = r->right - r->left >= 200 && r->bottom - r->top >= 200 && MonitorFromRect(r, MONITOR_DEFAULTTONULL) != NULL;
    }
    if (!ok) {
        POINT pt;
        MONITORINFO mi;
        UINT dpi;
        int w, h;
        GetCursorPos(&pt);
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
        dpi = dpi_for_monitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
        w = MulDiv(760, (int)dpi, 96);
        h = MulDiv(900, (int)dpi, 96);
        if (w > mi.rcWork.right - mi.rcWork.left) w = mi.rcWork.right - mi.rcWork.left;
        if (h > mi.rcWork.bottom - mi.rcWork.top) h = mi.rcWork.bottom - mi.rcWork.top;
        r->left = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
        r->top = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
        r->right = r->left + w;
        r->bottom = r->top + h;
        *maxed = FALSE;
    }
    return TRUE;
}

static void show_front(void)
{
    KillTimer(g_wnd, WEB_TM_IDLE);
    if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    else if (!IsWindowVisible(g_wnd)) ShowWindow(g_wnd, SW_SHOW);
    if (g_ctl) ((WvBoolFn)WV(g_ctl)[CTL_PUT_VISIBLE])(g_ctl, TRUE);
    SetForegroundWindow(g_wnd);
}

// Closing hides it: the next opening shows the page as it was, at once. Hidden 10 minutes, or left by an older Aimon, it quits.
static void hide(void)
{
    save_place();
    if (g_stale || g_dead) { DestroyWindow(g_wnd); return; }
    ShowWindow(g_wnd, SW_HIDE);
    if (g_ctl) ((WvBoolFn)WV(g_ctl)[CTL_PUT_VISIBLE])(g_ctl, FALSE);
    SetTimer(g_wnd, WEB_TM_IDLE, WEB_IDLE_MS, NULL);
}

// The control could not be made: the address goes to the default browser and the process ends (the next opening tries again).
static void give_up(HRESULT hr)
{
    app_log(L"web: WebView2 failed (0x%08lx)", (unsigned long)hr);
    g_dead = TRUE;
    if (g_pending[0]) open_outside(g_pending);
    wipe(g_pending, sizeof(g_pending));
    DestroyWindow(g_wnd);
}

static HRESULT WINAPI on_env(WvHandler *h, HRESULT hr, void *env)
{
    (void)h;
    if (FAILED(hr) || !env) { give_up(hr); return S_OK; }
    hr = ((WvCtlFn)WV(env)[ENV_CREATE_CONTROLLER])(env, g_wnd, &h_ctl);
    if (FAILED(hr)) give_up(hr);
    return S_OK;
}

static HRESULT WINAPI on_ctl(WvHandler *h, HRESULT hr, void *ctl)
{
    void *settings = NULL;
    WvToken tok;
    (void)h;
    if (FAILED(hr) || !ctl || !g_wnd) { give_up(hr); return S_OK; }
    g_ctl = ctl;
    ((WvUlongFn)WV(ctl)[1])(ctl);   // AddRef: kept
    if (FAILED(((WvGetObjFn)WV(ctl)[CTL_GET_WEBVIEW])(ctl, &g_view)) || !g_view) { give_up(E_FAIL); return S_OK; }
    if (SUCCEEDED(((WvGetObjFn)WV(g_view)[WV_GET_SETTINGS])(g_view, &settings)) && settings) {
        ((WvBoolFn)WV(settings)[SET_STATUS_BAR])(settings, FALSE);
        ((WvBoolFn)WV(settings)[SET_DEVTOOLS])(settings, FALSE);
        wv_release(&settings);
    }
    ((WvAddFn)WV(g_view)[WV_ADD_NAV_START])(g_view, &h_nav, &tok);
    ((WvAddFn)WV(g_view)[WV_ADD_NEW_WINDOW])(g_view, &h_new, &tok);
    ((WvAddFn)WV(g_view)[WV_ADD_FAILED])(g_view, &h_failed, &tok);
    ((WvAddFn)WV(g_view)[WV_ADD_CLOSE])(g_view, &h_close, &tok);
    ((WvAddFn)WV(ctl)[CTL_ADD_ACCEL])(ctl, &h_key, &tok);
    apply_background();
    fit();
    ((WvBoolFn)WV(ctl)[CTL_PUT_VISIBLE])(ctl, IsWindowVisible(g_wnd));
    if (g_pending[0]) {
        ((WvStrFn)WV(g_view)[WV_NAVIGATE])(g_view, g_pending);
        wipe(g_pending, sizeof(g_pending));
    }
    if (GetForegroundWindow() == g_wnd) ((WvFocusFn)WV(ctl)[CTL_MOVE_FOCUS])(ctl, 0);
    return S_OK;
}

// Every address the page goes to: its own stays; the Google sign-in turns into a fresh one-time code; the rest goes outside.
static HRESULT WINAPI on_nav(WvHandler *h, void *sender, void *args)
{
    LPWSTR u = NULL;
    (void)h;
    (void)sender;
    if (FAILED(((WvGetStrFn)WV(args)[NAV_GET_URI])(args, &u)) || !u) return S_OK;
    if (!ours(u)) {
        ((WvBoolFn)WV(args)[NAV_PUT_CANCEL])(args, TRUE);
        if (sign_in(u) && GetTickCount() - g_asked_code > 30000) {
            HWND main_wnd = FindWindowW(MAIN_WND_CLASS, NULL);
            g_asked_code = GetTickCount();
            if (main_wnd) PostMessageW(main_wnd, WM_APP_WEB_CODE, 0, 0);
            else open_outside(u);
        } else {
            open_outside(u);
        }
    }
    CoTaskMemFree(u);
    return S_OK;
}

// window.open / a link to a new window: never a second window; the page's own address opens here, anything else outside
static HRESULT WINAPI on_new_window(WvHandler *h, void *sender, void *args)
{
    LPWSTR u = NULL;
    (void)h;
    (void)sender;
    ((WvBoolFn)WV(args)[NEW_PUT_HANDLED])(args, TRUE);
    if (FAILED(((WvGetStrFn)WV(args)[NEW_GET_URI])(args, &u)) || !u) return S_OK;
    if (ours(u) && wcsncmp(u, L"about:", 6) != 0) navigate(u);
    else open_outside(u);
    CoTaskMemFree(u);
    return S_OK;
}

// The page's process ended or hangs: it loads again. The browser process ended: this one ends too (the next opening starts anew).
static HRESULT WINAPI on_failed(WvHandler *h, void *sender, void *args)
{
    int kind = 0;
    (void)h;
    (void)sender;
    ((WvGetIntFn)WV(args)[FAIL_GET_KIND])(args, &kind);
    app_log(L"web: the page's process failed (kind %d)", kind);
    if (kind == 0) { g_dead = TRUE; DestroyWindow(g_wnd); }
    else if (g_view) ((WvVoidFn)WV(g_view)[WV_RELOAD])(g_view);
    return S_OK;
}

// Ctrl+W closes (hides) the window, as a browser tab would
static HRESULT WINAPI on_key(WvHandler *h, void *sender, void *args)
{
    int kind = -1;
    UINT vk = 0;
    (void)h;
    (void)sender;
    ((WvGetIntFn)WV(args)[KEY_GET_KIND])(args, &kind);
    ((WvGetUintFn)WV(args)[KEY_GET_VK])(args, &vk);
    if (kind == 0 && vk == 'W' && GetKeyState(VK_CONTROL) < 0) {
        ((WvBoolFn)WV(args)[KEY_PUT_HANDLED])(args, TRUE);
        PostMessageW(g_wnd, WM_CLOSE, 0, 0);
    }
    return S_OK;
}

static HRESULT WINAPI on_close(WvHandler *h, void *sender, void *args)
{
    (void)h;
    (void)sender;
    (void)args;
    PostMessageW(g_wnd, WM_CLOSE, 0, 0);   // window.close()
    return S_OK;
}

static LRESULT CALLBACK web_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        fit();
        return 0;
    case WM_MOVE:
        if (g_ctl) ((WvVoidFn)WV(g_ctl)[CTL_PARENT_MOVED])(g_ctl);
        return 0;
    case WM_SETFOCUS:
        if (g_ctl) ((WvFocusFn)WV(g_ctl)[CTL_MOVE_FOCUS])(g_ctl, 0);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        UINT dpi = dpi_for_monitor(MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST));
        mm->ptMinTrackSize.x = MulDiv(360, (int)dpi, 96);
        mm->ptMinTrackSize.y = MulDiv(420, (int)dpi, 96);
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT *to = (const RECT *)lp;
        SetWindowPos(wnd, NULL, to->left, to->top, to->right - to->left, to->bottom - to->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (lp && lstrcmpiW((const WCHAR *)lp, L"ImmersiveColorSet") == 0) {
            HBRUSH old = (HBRUSH)SetClassLongPtrW(wnd, GCLP_HBRBACKGROUND, (LONG_PTR)CreateSolidBrush(page_bg()));
            if (old) DeleteObject(old);
            title_theme(wnd);
            apply_background();
            InvalidateRect(wnd, NULL, TRUE);
        }
        break;
    case WM_COPYDATA: {
        const COPYDATASTRUCT *cd = (const COPYDATASTRUCT *)lp;
        WCHAR u[1100];
        size_t n;
        if (!cd || cd->dwData != WEB_CD_NAV || !cd->lpData || cd->cbData < sizeof(WCHAR) || cd->cbData > sizeof(u)) return FALSE;
        n = cd->cbData / sizeof(WCHAR);
        memcpy(u, cd->lpData, n * sizeof(WCHAR));
        u[n - 1] = 0;
        if (!ours(u)) return FALSE;   // only the page's own addresses
        navigate(u);
        wipe(u, sizeof(u));
        show_front();
        return TRUE;
    }
    case WEB_M_RAISE:
        show_front();
        return 0;
    case WEB_M_STALE:
        g_stale = TRUE;
        if (!IsWindowVisible(wnd)) DestroyWindow(wnd);
        return 0;
    case WEB_M_QUIT:
        DestroyWindow(wnd);
        return 0;
    case WM_TIMER:
        if (wp == WEB_TM_IDLE && !IsWindowVisible(wnd)) DestroyWindow(wnd);
        return 0;
    case WM_CLOSE:
        hide();
        return 0;
    case WM_DESTROY:
        save_place();
        if (g_ctl) ((WvVoidFn)WV(g_ctl)[CTL_CLOSE])(g_ctl);
        wv_release(&g_view);
        wv_release(&g_ctl);
        g_wnd = NULL;
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

// %LOCALAPPDATA%\Aimon\<name> (the folder made)
static BOOL local_path(const WCHAR *name, WCHAR *out, int cch)
{
    WCHAR base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, base))) return FALSE;
    _snwprintf(out, cch, L"%ls\\Aimon", base);
    out[cch - 1] = 0;
    CreateDirectoryW(out, NULL);
    if (!name) return TRUE;
    _snwprintf(out, cch, L"%ls\\Aimon\\%ls", base, name);
    out[cch - 1] = 0;
    return TRUE;
}

// The loader from the exe's resources (written when missing or different), loaded
static HMODULE load_loader(void)
{
    WCHAR path[MAX_PATH + 40], tmp[MAX_PATH + 48];
    HRSRC res = FindResourceW(NULL, L"WEBVIEW2LOADER", RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(NULL, res) : NULL;
    const void *bytes = mem ? LockResource(mem) : NULL;
    DWORD size = res ? SizeofResource(NULL, res) : 0;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!bytes || !size || !local_path(L"WebView2Loader.dll", path, MAX_PATH + 40)) return NULL;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fa) || fa.nFileSizeHigh || fa.nFileSizeLow != size) {
        HANDLE f;
        DWORD wrote = 0;
        BOOL ok;
        _snwprintf(tmp, MAX_PATH + 48, L"%ls.tmp", path);
        tmp[MAX_PATH + 47] = 0;
        f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) return NULL;
        ok = WriteFile(f, bytes, size, &wrote, NULL) && wrote == size;
        CloseHandle(f);
        if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp); return NULL; }
    }
    return LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}

// `Aimon.exe --web [--lang N]`: the window and nothing else of Aimon (no tray, no keys, no pet).
int aimon_web_main(void)
{
    typedef BOOL (WINAPI *SetCtxFn)(HANDLE);
    SetCtxFn set_ctx = (SetCtxFn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    WvCreateEnvFn create;
    WNDCLASSEXW wc;
    HMODULE loader;
    RECT r;
    BOOL maxed = FALSE;
    WCHAR data[MAX_PATH + 40];
    MSG m;
    HRESULT hr;
    int argc = 0, i;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    HWND there = FindWindowW(WEB_CLASS, NULL);

    for (i = 1; argv && i + 1 < argc; ++i)
        if (lstrcmpiW(argv[i], L"--lang") == 0) g_cfg.secretary_lang = _wtoi(argv[i + 1]);
    if (argv) LocalFree(argv);
    if (there) { PostMessageW(there, WEB_M_RAISE, 0, 0); return 0; }
    if (set_ctx) set_ctx((HANDLE)-4);   // per-monitor v2
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 1;
    loader = load_loader();
    create = loader ? (WvCreateEnvFn)(void *)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions") : NULL;
    if (!create || !local_path(L"WebView2", data, MAX_PATH + 40)) { app_log(L"web: no WebView2 loader"); CoUninitialize(); return 1; }

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = web_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(page_bg());
    wc.hIcon = app_load_icon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
    wc.hIconSm = app_load_icon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
    wc.lpszClassName = WEB_CLASS;
    if (!RegisterClassExW(&wc)) { CoUninitialize(); return 1; }
    load_place(&r, &maxed);
    g_wnd = CreateWindowExW(0, WEB_CLASS, TX(T_B_WEB), WS_OVERLAPPEDWINDOW, r.left, r.top, r.right - r.left, r.bottom - r.top,
                            NULL, NULL, wc.hInstance, NULL);
    if (!g_wnd) { CoUninitialize(); return 1; }
    title_theme(g_wnd);
    ShowWindow(g_wnd, maxed ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    SetForegroundWindow(g_wnd);
    UpdateWindow(g_wnd);
    hr = create(NULL, data, NULL, &h_env);
    if (FAILED(hr)) give_up(hr);
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    CoUninitialize();
    return 0;
}
