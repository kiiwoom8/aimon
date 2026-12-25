// focus_probe.c - what the keys without Alt (bare_keys) would decide for every element that can take the keyboard
// focus, in each visible top-level window: "text field" (the key types), "no text field" (it scrolls) or "unknown"
// (it types). It runs uia.c's own focus_element_kind, so a change to the rule shows here. Read-only: no input, no
// focus change, nothing activated.
//
//   focus_probe [-v] [-o file] [hwnd <hex>]
//   focus_probe [-o file] tree <class prefix>
//   focus_probe [-o file] watch <seconds>
//     -v     one line per element instead of the table per window
//     hwnd   that window alone
//     tree   the child windows of every top window of that class, hidden ones too, and its thread's focus and caret
//            (window functions only, no UI Automation)
//     watch  the front window's focus window and caret, each time they change: what an app has where its user types

#include "../uia.c"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef UIA_HasKeyboardFocusPropertyId
#define UIA_HasKeyboardFocusPropertyId 30008
#endif
#ifndef UIA_AriaRolePropertyId
#define UIA_AriaRolePropertyId 30101
#endif
#ifndef TreeScope_Subtree
#define TreeScope_Subtree 7
#endif

static FILE *g_out;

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

Config g_cfg;
HWND g_main_wnd = NULL;

void app_log(const WCHAR *fmt, ...)
{
    (void)fmt;
}

UINT dpi_for_monitor(HMONITOR mon)
{
    (void)mon;
    return 96;
}

// The rule of focus_element_kind that decided, in its order.
static const WCHAR *why(IUIAutomationElement *el)
{
    int ct = 0;
    BOOL value, value_ro, readonly;

    el->lpVtbl->get_CachedControlType(el, &ct);
    if (cached_bool_property(el, UIA_IsPasswordPropertyId))
        return L"password";
    if (control_takes_no_text(ct))
        return L"a control that takes no text";
    if ((ct == UIA_ComboBoxControlTypeId || ct == UIA_ListControlTypeId) &&
        !cached_bool_property(el, UIA_IsTextPatternAvailablePropertyId))
        return L"list without Text pattern";
    value = cached_bool_property(el, UIA_IsValuePatternAvailablePropertyId);
    value_ro = value && cached_bool_property(el, UIA_ValueIsReadOnlyPropertyId);
    if (value && !value_ro)
        return L"writable Value";
    readonly = value_ro ||
               (cached_bool_property(el, UIA_IsLegacyIAccessiblePatternAvailablePropertyId) &&
                (cached_long_property(el, UIA_LegacyIAccessibleStatePropertyId) & STATE_SYSTEM_READONLY));
    if (ct == UIA_EditControlTypeId || ct == UIA_DocumentControlTypeId)
        return readonly ? L"read-only Edit/Document" : L"Edit/Document";
    if (cached_bool_property(el, UIA_IsTextPatternAvailablePropertyId))
        return L"Text pattern";
    if (ct == 0 || ct == UIA_PaneControlTypeId || ct == UIA_WindowControlTypeId || ct == UIA_CustomControlTypeId)
        return L"bare pane/window/custom";
    return L"other control";
}

static const WCHAR *kind_name(int kind)
{
    return kind == FOCUS_TEXT ? L"TEXT" : kind == FOCUS_OTHER ? L"other" : L"UNKNOWN";
}

static void cached_text(IUIAutomationElement *el, int prop, WCHAR *out, int cch)
{
    VARIANT v;
    int i;

    out[0] = 0;
    VariantInit(&v);
    if (SUCCEEDED(el->lpVtbl->GetCachedPropertyValue(el, prop, &v)) && v.vt == VT_BSTR && v.bstrVal) {
        for (i = 0; i < cch - 1 && v.bstrVal[i]; ++i)
            out[i] = v.bstrVal[i] < 32 ? L' ' : v.bstrVal[i];
        out[i] = 0;
    }
    VariantClear(&v);
}

typedef struct {
    int ct, kind, count;
    const WCHAR *why;
    WCHAR role[24], name[40];
} Row;

static Row g_rows[256];
static int g_nrows;
static int g_total[3];      // by kind, over every window
static int g_verbose;

static void tally(IUIAutomationElement *el, BOOL focused)
{
    int ct = 0, kind = focus_element_kind(el), i;
    const WCHAR *reason = why(el);
    WCHAR role[24], name[40];

    el->lpVtbl->get_CachedControlType(el, &ct);
    cached_text(el, UIA_AriaRolePropertyId, role, 24);
    cached_text(el, UIA_NamePropertyId, name, 40);
    ++g_total[kind];
    if (g_verbose || focused)
        print_line(L"    %ls%-7ls type %d role \"%ls\" (%ls) \"%ls\"\n", focused ? L"FOCUS " : L"", kind_name(kind), ct,
                   role, reason, name);
    for (i = 0; i < g_nrows; ++i)
        if (g_rows[i].ct == ct && g_rows[i].kind == kind && g_rows[i].why == reason && !lstrcmpW(g_rows[i].role, role))
            break;
    if (i == g_nrows) {
        if (g_nrows == 256)
            return;
        ++g_nrows;
        g_rows[i].ct = ct;
        g_rows[i].kind = kind;
        g_rows[i].why = reason;
        g_rows[i].count = 0;
        lstrcpynW(g_rows[i].role, role, 24);
        lstrcpynW(g_rows[i].name, name, 40);
    }
    ++g_rows[i].count;
}

static IUIAutomation *g_automation;
static IUIAutomationCacheRequest *g_cache;
static IUIAutomationCondition *g_focusable;

static void probe_window(HWND hwnd)
{
    IUIAutomationElement *root = NULL;
    IUIAutomationElementArray *all = NULL;
    GUITHREADINFO gti;
    WCHAR cls[64], title[41], fcls[64];
    DWORD pid = 0, tid = GetWindowThreadProcessId(hwnd, &pid), started = GetTickCount();
    HWND focus;
    int n = 0, i;

    cls[0] = title[0] = fcls[0] = 0;
    GetClassNameW(hwnd, cls, 64);
    GetWindowTextW(hwnd, title, 41);
    ZeroMemory(&gti, sizeof(gti));
    gti.cbSize = sizeof(gti);
    GetGUIThreadInfo(tid, &gti);
    focus = gti.hwndFocus ? gti.hwndFocus : hwnd;
    GetClassNameW(focus, fcls, 64);
    print_line(L"%p %ls \"%ls\"\n  its thread's focus window: %ls%ls%ls%ls%ls\n", (void *)hwnd, cls, title, fcls,
               text_window(focus) ? L", a text window by class (TEXT)" : L"",
               kakao_drawn_focus(focus) ? L", KakaoTalk's own drawn window (other without a caret)" : L"",
               gti.hwndCaret ? L", has a caret (TEXT)" : L"",
               uia_chromium_window(hwnd) ? L", Chromium" : L"");
    g_nrows = 0;
    if (FAILED(g_automation->lpVtbl->ElementFromHandle(g_automation, (UIA_HWND)hwnd, &root)) || !root) {
        print_line(L"  no UI Automation element\n");
        return;
    }
    if (FAILED(root->lpVtbl->FindAllBuildCache(root, TreeScope_Subtree, g_focusable, g_cache, &all)) || !all) {
        print_line(L"  the search failed (%lu ms)\n", (unsigned long)(GetTickCount() - started));
        root->lpVtbl->Release(root);
        return;
    }
    all->lpVtbl->get_Length(all, &n);
    for (i = 0; i < n; ++i) {
        IUIAutomationElement *el = NULL;

        if (FAILED(all->lpVtbl->GetElement(all, i, &el)) || !el)
            continue;
        tally(el, cached_bool_property(el, UIA_HasKeyboardFocusPropertyId));
        el->lpVtbl->Release(el);
    }
    print_line(L"  %d focusable elements, %lu ms\n", n, (unsigned long)(GetTickCount() - started));
    for (i = 0; i < g_nrows; ++i)
        print_line(L"    %-7ls %5d  type %d role \"%ls\" (%ls) e.g. \"%ls\"\n", kind_name(g_rows[i].kind),
                   g_rows[i].count, g_rows[i].ct, g_rows[i].role, g_rows[i].why, g_rows[i].name);
    all->lpVtbl->Release(all);
    root->lpVtbl->Release(root);
}

static BOOL CALLBACK each_window(HWND hwnd, LPARAM lp)
{
    RECT rc;
    DWORD pid = 0;

    (void)lp;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || pid == GetCurrentProcessId() || !GetWindowRect(hwnd, &rc) ||
        rc.right - rc.left < 200 || rc.bottom - rc.top < 120 ||
        (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        return TRUE;
    probe_window(hwnd);
    return TRUE;
}

// One window as window functions tell it: nothing is sent to it.
static void window_line(HWND hwnd, int depth)
{
    WCHAR cls[64];
    RECT rc;

    cls[0] = 0;
    GetClassNameW(hwnd, cls, 64);
    ZeroMemory(&rc, sizeof(rc));
    GetWindowRect(hwnd, &rc);
    print_line(L"%*ls%p %ls style %08lX ex %08lX %ldx%ld%ls%ls%ls\n", depth * 2, L"", (void *)hwnd, cls,
               (unsigned long)GetWindowLongW(hwnd, GWL_STYLE), (unsigned long)GetWindowLongW(hwnd, GWL_EXSTYLE),
               rc.right - rc.left, rc.bottom - rc.top, IsWindowVisible(hwnd) ? L"" : L", hidden",
               text_window(hwnd) ? L", a text window by class" : L"",
               kakao_drawn_focus(hwnd) ? L", KakaoTalk drawn" : L"");
}

static void focus_line(DWORD tid)
{
    GUITHREADINFO gti;
    WCHAR fcls[64], ccls[64];

    ZeroMemory(&gti, sizeof(gti));
    gti.cbSize = sizeof(gti);
    if (!GetGUIThreadInfo(tid, &gti)) {
        print_line(L"  focus: not told\n");
        return;
    }
    fcls[0] = ccls[0] = 0;
    if (gti.hwndFocus)
        GetClassNameW(gti.hwndFocus, fcls, 64);
    if (gti.hwndCaret)
        GetClassNameW(gti.hwndCaret, ccls, 64);
    print_line(L"  focus %p %ls, caret %p %ls %ldx%ld%ls\n", (void *)gti.hwndFocus, fcls, (void *)gti.hwndCaret, ccls,
               gti.rcCaret.right - gti.rcCaret.left, gti.rcCaret.bottom - gti.rcCaret.top,
               gti.flags & GUI_CARETBLINKING ? L", blinking" : L"");
}

static BOOL CALLBACK tree_child(HWND hwnd, LPARAM top)
{
    HWND up = GetAncestor(hwnd, GA_PARENT);
    int depth = 1;

    for (; up && up != (HWND)top && depth < 8; up = GetAncestor(up, GA_PARENT))
        ++depth;
    window_line(hwnd, depth);
    return TRUE;
}

static BOOL CALLBACK tree_top(HWND hwnd, LPARAM lp)
{
    const WCHAR *prefix = (const WCHAR *)lp;
    WCHAR cls[64];
    DWORD tid;

    cls[0] = 0;
    GetClassNameW(hwnd, cls, 64);
    if (_wcsnicmp(cls, prefix, wcslen(prefix)) != 0)
        return TRUE;
    window_line(hwnd, 0);
    tid = GetWindowThreadProcessId(hwnd, NULL);
    focus_line(tid);
    EnumChildWindows(hwnd, tree_child, (LPARAM)hwnd);
    return TRUE;
}

static void watch(int seconds)
{
    DWORD started = GetTickCount();
    HWND was_focus = NULL, was_caret = NULL, was_top = NULL;

    while ((DWORD)(GetTickCount() - started) < (DWORD)seconds * 1000) {
        HWND top = GetForegroundWindow();
        DWORD tid = top ? GetWindowThreadProcessId(top, NULL) : 0;
        GUITHREADINFO gti;

        ZeroMemory(&gti, sizeof(gti));
        gti.cbSize = sizeof(gti);
        if (tid && GetGUIThreadInfo(tid, &gti) &&
            (top != was_top || gti.hwndFocus != was_focus || gti.hwndCaret != was_caret)) {
            was_top = top;
            was_focus = gti.hwndFocus;
            was_caret = gti.hwndCaret;
            print_line(L"%5lu s\n", (unsigned long)((GetTickCount() - started) / 1000));
            window_line(top, 1);
            if (gti.hwndFocus && gti.hwndFocus != top)
                window_line(gti.hwndFocus, 2);
            focus_line(tid);
            fflush(g_out ? g_out : stdout);
        }
        Sleep(100);
    }
}

int main(int argc, char **argv)
{
    static const int more[] = { UIA_NamePropertyId, UIA_IsKeyboardFocusablePropertyId, UIA_HasKeyboardFocusPropertyId,
                                UIA_AriaRolePropertyId };
    IUIAutomation2 *a2 = NULL;
    HWND one = NULL;
    WCHAR prefix[64] = L"";
    int watch_s = 0;
    VARIANT v;
    HRESULT hr;
    int i;

    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-v"))
            g_verbose = 1;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc)
            g_out = fopen(argv[++i], "wb");
        else if (!strcmp(argv[i], "hwnd") && i + 1 < argc)
            one = (HWND)(UINT_PTR)strtoull(argv[++i], NULL, 16);
        else if (!strcmp(argv[i], "tree") && i + 1 < argc)
            MultiByteToWideChar(CP_ACP, 0, argv[++i], -1, prefix, 63);
        else if (!strcmp(argv[i], "watch") && i + 1 < argc)
            watch_s = atoi(argv[++i]);
    }
    if (prefix[0] || watch_s > 0) {
        if (prefix[0])
            EnumWindows(tree_top, (LPARAM)prefix);
        if (watch_s > 0)
            watch(watch_s);
        if (g_out)
            fclose(g_out);
        return 0;
    }
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (hr != S_OK && hr != S_FALSE)
        return 1;
    if (!focus_engine_init(&g_automation, &g_cache)) {
        print_line(L"UI Automation unavailable\n");
        return 1;
    }
    // A whole page in one search: longer than the focus worker's one element.
    if (SUCCEEDED(g_automation->lpVtbl->QueryInterface(g_automation, &g_iid_uia2, (void **)&a2)) && a2) {
        a2->lpVtbl->put_TransactionTimeout(a2, 20000);
        a2->lpVtbl->base.Release((IUIAutomation *)a2);
    }
    for (i = 0; i < (int)(sizeof(more) / sizeof(more[0])); ++i)
        g_cache->lpVtbl->AddProperty(g_cache, more[i]);
    VariantInit(&v);
    v.vt = VT_BOOL;
    v.boolVal = (VARIANT_BOOL)-1;
    if (FAILED(g_automation->lpVtbl->CreatePropertyCondition(g_automation, UIA_IsKeyboardFocusablePropertyId, v,
                                                             &g_focusable)) || !g_focusable)
        return 1;
    if (one)
        probe_window(one);
    else
        EnumWindows(each_window, 0);
    print_line(L"all windows: %d no text field (the keys scroll), %d text field, %d unknown (the keys type)\n",
               g_total[FOCUS_OTHER], g_total[FOCUS_TEXT], g_total[FOCUS_UNKNOWN]);
    if (g_out)
        fclose(g_out);
    return 0;
}
