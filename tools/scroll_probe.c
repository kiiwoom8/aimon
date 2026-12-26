// scroll_probe.c - read-only survey of visible top-level windows on this PC:
// collects UI Automation scrollable areas (plus the Win32 descendant fallback
// marked W when UIA returns 0) and evaluates scrollpick_choose() at 5 points
// (centre and 10% in from each corner). No input sent, no window messaged.
//
//   tools/scroll_probe.exe [-o file] [hwnd <hex> [hidden]]

#include "../uia.c"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *g_out;
static IUIAutomation *g_automation;
static IUIAutomationCondition *g_cond;
static IUIAutomationCacheRequest *g_cache;
static DwmGetWindowAttributeFn g_dwm;
static LARGE_INTEGER g_qpc_freq;

typedef BOOL (WINAPI *SetDpiCtxFn)(HANDLE);
typedef BOOL (WINAPI *SetDpiAwareFn)(void);
typedef HRESULT (WINAPI *GetDpiForMonitorFn)(HMONITOR, int, UINT *, UINT *);

static void set_dpi_awareness(void)
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    SetDpiCtxFn ctx_fn;
    SetDpiAwareFn aware_fn;

    if (!user32)
        return;
    ctx_fn = (SetDpiCtxFn)(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (ctx_fn && ctx_fn((HANDLE)(INT_PTR)-4))
        return;
    aware_fn = (SetDpiAwareFn)(void *)GetProcAddress(user32, "SetProcessDPIAware");
    if (aware_fn)
        aware_fn();
}

Config g_cfg;
HWND g_main_wnd = NULL;

void app_log(const WCHAR *fmt, ...)
{
    (void)fmt;
}

UINT dpi_for_monitor(HMONITOR mon)
{
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    UINT dx = 0, dy = 0;

    if (shcore) {
        GetDpiForMonitorFn fn = (GetDpiForMonitorFn)(void *)GetProcAddress(
            shcore, "GetDpiForMonitor");
        if (fn && mon && SUCCEEDED(fn(mon, 0, &dx, &dy)) && dy > 0) {
            FreeLibrary(shcore);
            return dy;
        }
        FreeLibrary(shcore);
    }
    return 96;
}

static void print_wide(const WCHAR *text)
{
    char utf8[8192];
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8), NULL, NULL);

    if (n > 1)
        fwrite(utf8, 1, (size_t)(n - 1), g_out ? g_out : stdout);
}

static void print_line(const WCHAR *fmt, ...)
{
    WCHAR line[1024];
    va_list ap;

    va_start(ap, fmt);
    _vsnwprintf(line, 1024, fmt, ap);
    va_end(ap);
    line[1023] = 0;
    print_wide(line);
}

static const WCHAR *reason_name(int reason)
{
    switch (reason) {
    case SP_STAY_INSIDE:   return L"STAY";
    case SP_PICK_NEAR:     return L"NEAR";
    case SP_PICK_DOMINANT: return L"DOMINANT";
    case SP_PICK_CLIENT:   return L"CLIENT";
    case SP_PICK_FORCED:   return L"FORCED";
    case SP_STAY_SMALL:    return L"small";
    default:               return L"none";
    }
}

static double qpc_ms(LARGE_INTEGER t0, LARGE_INTEGER t1)
{
    if (g_qpc_freq.QuadPart <= 0)
        return 0.0;
    return (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)g_qpc_freq.QuadPart;
}

static int g_win_count;
static int g_dom_wins;
static int g_zero_wins;
static int g_small_wins;
static double g_slowest_ms;
static WCHAR g_slowest_name[96];

static void probe_window(HWND hwnd, BOOL hidden_win32, BOOL detail)
{
    IUIAutomationElement *root_el = NULL;
    IUIAutomationElementArray *array = NULL;
    ScrollArea *areas = NULL;
    int count = 0, cap = 0, vcount = 0, i, n = 0;
    BOOL used_win32 = FALSE;
    RECT win, client;
    SpRect sp_win = { 0, 0, 0, 0 }, sp_client = { 0, 0, 0, 0 };
    BOOL has_client;
    WCHAR cls[64], title[31];
    LARGE_INTEGER t0, t1;
    double find_ms = 0.0;
    long long win_area, max_v_area = 0;
    double max_v_pct = 0.0;
    int w, h;
    int pts[5][2];
    const WCHAR *ans[5];
    BOOL has_dom = FALSE, has_small = FALSE;

    if (!GetWindowRect(hwnd, &win))
        return;
    w = (int)(win.right - win.left);
    h = (int)(win.bottom - win.top);
    if (w < SCROLL_MIN_SIZE || h < SCROLL_MIN_SIZE)
        return;

    cls[0] = 0;
    title[0] = 0;
    GetClassNameW(hwnd, cls, 64);
    GetWindowTextW(hwnd, title, 31);
    for (i = 0; title[i]; ++i) {
        if (title[i] < 32)
            title[i] = L' ';
    }

    sp_win.l = (int)win.left;
    sp_win.t = (int)win.top;
    sp_win.r = (int)win.right;
    sp_win.b = (int)win.bottom;
    win_area = sp_rect_area(sp_win);

    has_client = scroll_client_rect(hwnd, &win, &client);
    if (has_client) {
        sp_client.l = (int)client.left;
        sp_client.t = (int)client.top;
        sp_client.r = (int)client.right;
        sp_client.b = (int)client.bottom;
    }

    if (hidden_win32) {
        QueryPerformanceCounter(&t0);
        scroll_collect_win32(hwnd, TRUE, &areas, &count, &cap);
        QueryPerformanceCounter(&t1);
        find_ms = qpc_ms(t0, t1);
        used_win32 = count > 0;
    } else {
        if (SUCCEEDED(g_automation->lpVtbl->ElementFromHandle(
                g_automation, (UIA_HWND)hwnd, &root_el)) && root_el) {
            QueryPerformanceCounter(&t0);
            if (SUCCEEDED(root_el->lpVtbl->FindAllBuildCache(
                    root_el, UIA_TREESCOPE_SUBTREE, g_cond, g_cache, &array)) && array) {
                QueryPerformanceCounter(&t1);
                find_ms = qpc_ms(t0, t1);
                array->lpVtbl->get_Length(array, &n);
                for (i = 0; i < n; ++i) {
                    IUIAutomationElement *el = NULL;
                    ScrollArea area;
                    RECT rc;

                    if (FAILED(array->lpVtbl->GetElement(array, i, &el)) || !el)
                        continue;
                    area.vertical = cached_bool_property(
                        el, UIA_ScrollVerticallyScrollablePropertyId) ? 1 : 0;
                    area.horizontal = cached_bool_property(
                        el, UIA_ScrollHorizontallyScrollablePropertyId) ? 1 : 0;
                    if ((area.vertical || area.horizontal) &&
                        SUCCEEDED(el->lpVtbl->get_CachedBoundingRectangle(el, &rc)) &&
                        IntersectRect(&rc, &rc, &win) &&
                        rc.right - rc.left >= SCROLL_MIN_SIZE &&
                        rc.bottom - rc.top >= SCROLL_MIN_SIZE) {
                        area.rc.l = (int)rc.left;
                        area.rc.t = (int)rc.top;
                        area.rc.r = (int)rc.right;
                        area.rc.b = (int)rc.bottom;
                        if (!scroll_list_add(&areas, &count, &cap, &area)) {
                            el->lpVtbl->Release(el);
                            break;
                        }
                    }
                    el->lpVtbl->Release(el);
                }
                array->lpVtbl->Release(array);
            } else {
                QueryPerformanceCounter(&t1);
                find_ms = qpc_ms(t0, t1);
            }
            root_el->lpVtbl->Release(root_el);
        }
        if (count == 0) {
            scroll_collect_win32(hwnd, FALSE, &areas, &count, &cap);
            used_win32 = count > 0;
        }
    }

    for (i = 0; i < count; ++i) {
        if (areas[i].vertical) {
            long long a = sp_rect_area(areas[i].rc);
            ++vcount;
            if (a > max_v_area)
                max_v_area = a;
        }
    }
    if (win_area > 0 && max_v_area > 0)
        max_v_pct = (double)max_v_area * 100.0 / (double)win_area;

    // 5 test points: centre, then 10% in from TL, TR, BL, BR.
    pts[0][0] = sp_win.l + w / 2;
    pts[0][1] = sp_win.t + h / 2;
    pts[1][0] = sp_win.l + w / 10;
    pts[1][1] = sp_win.t + h / 10;
    pts[2][0] = sp_win.r - 1 - w / 10;
    pts[2][1] = sp_win.t + h / 10;
    pts[3][0] = sp_win.l + w / 10;
    pts[3][1] = sp_win.b - 1 - h / 10;
    pts[4][0] = sp_win.r - 1 - w / 10;
    pts[4][1] = sp_win.b - 1 - h / 10;

    for (i = 0; i < 5; ++i) {
        SpPick p = scrollpick_choose(areas, count, pts[i][0], pts[i][1], 1,
                                     sp_win, 1, sp_client, has_client ? 1 : 0);
        ans[i] = reason_name(p.reason);
        if (p.reason == SP_PICK_DOMINANT)
            has_dom = TRUE;
        if (p.reason == SP_STAY_SMALL)
            has_small = TRUE;
    }

    ++g_win_count;
    if (has_dom)
        ++g_dom_wins;
    if (count == 0)
        ++g_zero_wins;
    if (has_small)
        ++g_small_wins;
    if (find_ms > g_slowest_ms) {
        g_slowest_ms = find_ms;
        _snwprintf(g_slowest_name, 96, L"%ls \"%ls\"", cls, title);
        g_slowest_name[95] = 0;
    }

    print_line(L"%-26.26ls | %-30.30ls | %4dx%-4d | %2d(%2dv)%ls | %5.1f%% | %6.1f | %-8ls %-8ls %-8ls %-8ls %-8ls\n",
               cls, title, w, h, count, vcount, used_win32 ? L"W" : L" ",
               max_v_pct, find_ms,
               ans[0], ans[1], ans[2], ans[3], ans[4]);
    if (detail) {
        for (i = 0; i < count; ++i) {
            SpRect r = areas[i].rc;
            double pct = win_area > 0 ? (double)sp_rect_area(r) * 100.0 / (double)win_area : 0.0;
            print_line(L"  area[%d]%ls: (%d,%d)-(%d,%d) %dx%d (%.1f%%) %ls%ls\n",
                       i, used_win32 ? L"(W)" : L"",
                       r.l, r.t, r.r, r.b, r.r - r.l, r.b - r.t, pct,
                       areas[i].vertical ? L"V" : L"",
                       areas[i].horizontal ? L"H" : L"");
        }
    }
    free(areas);
}

static BOOL CALLBACK each_window(HWND hwnd, LPARAM lp)
{
    WCHAR cls[64];
    DWORD pid = 0, cloaked = 0;

    (void)lp;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) ||
        pid == GetCurrentProcessId() || hwnd == GetShellWindow() ||
        (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        return TRUE;
    if (g_dwm && SUCCEEDED(g_dwm(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return TRUE;
    cls[0] = 0;
    GetClassNameW(hwnd, cls, 64);
    if (lstrcmpW(cls, L"Progman") == 0 || lstrcmpW(cls, L"WorkerW") == 0 ||
        lstrcmpW(cls, L"Shell_TrayWnd") == 0 ||
        lstrcmpW(cls, L"Shell_SecondaryTrayWnd") == 0)
        return TRUE;
    probe_window(hwnd, FALSE, FALSE);
    return TRUE;
}

int main(int argc, char **argv)
{
    HRESULT hr;
    HWND target = NULL;
    BOOL hidden_mode = FALSE;
    int i;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            g_out = fopen(argv[++i], "wb");
            if (!g_out) {
                fprintf(stderr, "cannot open %s\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "hwnd") == 0 && i + 1 < argc) {
            unsigned long long raw = strtoull(argv[++i], NULL, 16);
            target = (HWND)(UINT_PTR)raw;
            if (i + 1 < argc && strcmp(argv[i + 1], "hidden") == 0) {
                hidden_mode = TRUE;
                ++i;
            }
        }
    }

    set_dpi_awareness();
    QueryPerformanceFrequency(&g_qpc_freq);
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (hr != S_OK && hr != S_FALSE) {
        fprintf(stderr, "CoInitializeEx failed: 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    if (!hidden_mode && !scroll_engine_init(&g_automation, &g_cond, &g_cache)) {
        fprintf(stderr, "scroll_engine_init failed\n");
        CoUninitialize();
        return 1;
    }

    print_line(L"%-26ls | %-30ls | %-9ls | %-8ls | %-6ls | %-6ls | %-8ls %-8ls %-8ls %-8ls %-8ls\n",
               L"Class", L"Title (30)", L"Size", L"Areas", L"MaxV%", L"FindMs",
               L"Centre", L"TL10%", L"TR10%", L"BL10%", L"BR10%");
    print_line(L"---------------------------+--------------------------------+-----------+----------+--------+--------+---------------------------------------------\n");

    if (target) {
        if (!IsWindow(target)) {
            fprintf(stderr, "not a window: %p\n", (void *)target);
        } else {
            probe_window(target, hidden_mode, TRUE);
        }
    } else {
        g_dwm = dwm_get_window_attribute();
        EnumWindows(each_window, 0);
        print_line(L"\nSummary: %d windows, %d with DOMINANT pick, %d with 0 scroll areas, %d with small (<40%%) stay\n",
                   g_win_count, g_dom_wins, g_zero_wins, g_small_wins);
        print_line(L"Slowest FindAllBuildCache: %.1f ms (%ls) vs g g timeout 300 ms / auto-target 500 ms\n",
                   g_slowest_ms, g_slowest_name[0] ? g_slowest_name : L"none");
    }

    if (g_cache)
        g_cache->lpVtbl->Release(g_cache);
    if (g_cond)
        g_cond->lpVtbl->Release(g_cond);
    if (g_automation)
        g_automation->lpVtbl->Release(g_automation);
    CoUninitialize();
    if (g_out)
        fclose(g_out);
    return 0;
}
