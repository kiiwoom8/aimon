// popup_test.c - checks popupkind.h, the rules that decide whether an owned
// window above the foreground window is an open menu (input.c popup_open).
//   popup_test                 the table below (CI runs it on Linux)
//   popup_test --live [pid]    Windows: every owned popup of the process (the
//                              foreground window's when no pid is given) with
//                              its styles and the verdict, read-only
//   popup_test --watch pid ms  Windows: for ms milliseconds, every 20 ms, print each
//                              change of the foreground window (hwnd, class, pid,
//                              menu-mode flags, capture) and of the process's visible
//                              windows above its foreground root with their verdict
//                              (the walk of input.c popup_open), read-only
// make popup-test
#include "popupkind.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    const char    *what;
    unsigned long  style, exstyle;
    int            owned;
    const wchar_t *cls;
    int            captured;
    int            want;
} Case;

// Styles measured with Spy-style reads on Windows 11 (KakaoTalk 2026-12-06) or
// taken from the toolkit's source (Chromium widget_hwnd_utils.cc, WinForms
// ToolStripDropDown.CreateParams, WPF Popup, Qt qwindowswindow.cpp).
static const Case k_cases[] = {
    { "KakaoTalk banner over the main window", 0x86000000UL, 0x00000000UL, 1, L"EVA_Window_Dblclk", 0, PK_FURNITURE },
    { "KakaoTalk banner, mouse button held on it", 0x86000000UL, 0x00000000UL, 1, L"EVA_Window_Dblclk", 1, PK_MENU },
    { "KakaoTalk main window (unowned)", 0x860F0000UL, 0x00040100UL, 0, L"EVA_Window_Dblclk", 0, PK_NONE },
    { "self-framed owned window (KakaoTalk chat)", 0x860F0000UL, 0x00000100UL, 1, L"EVA_Window_Dblclk", 0, PK_FURNITURE },
    { "KakaoTalk layered no-activate host (unowned)", 0x96000000UL, 0x08080008UL, 0, L"EVA_Window", 0, PK_NONE },
    { "owned no-activate topmost popup (custom menu)", 0x96000000UL, 0x08080008UL, 1, L"EVA_Window", 0, PK_MENU },
    { "Win32 menu window", 0x84800000UL, 0x00000189UL, 1, L"#32768", 0, PK_MENU },
    { "Chrome menu", 0x96000000UL, 0x08000088UL, 1, L"Chrome_WidgetWin_1", 0, PK_MENU },
    { "Chrome omnibox dropdown", 0x96000000UL, 0x08000080UL, 1, L"Chrome_WidgetWin_1", 0, PK_MENU },
    { "Chrome downloads panel (popup_open sets panels apart)", 0x96000000UL, 0x00000080UL, 1, L"Chrome_WidgetWin_1", 0, PK_MENU },
    { "Chrome panel without tool-window style", 0x96000000UL, 0x00000000UL, 1, L"Chrome_WidgetWin_1", 0, PK_MENU },
    { "Chrome link status bubble", 0x96000000UL, 0x080800A8UL, 1, L"Chrome_WidgetWin_1", 0, PK_NONE },
    { "Chrome picture-in-picture (sizing border)", 0x96040000UL, 0x00000088UL, 1, L"Chrome_WidgetWin_1", 0, PK_FURNITURE },
    { "WinForms ToolStripDropDown", 0x96000000UL, 0x00000088UL, 1, L"WindowsForms10.Window.808.app.0.141b42a_r6_ad1", 0, PK_MENU },
    { "WPF Popup", 0x96000000UL, 0x08000088UL, 1, L"HwndWrapper[app;;1a2b]", 0, PK_MENU },
    { "Qt menu", 0x96000000UL, 0x00000080UL, 1, L"Qt5QWindowPopupDropShadowSaveBits", 0, PK_MENU },
    { "hand-made dropdown holding the capture", 0x94000000UL, 0x00000000UL, 1, L"MyDropDown", 1, PK_MENU },
    { "hand-made docked strip, no capture", 0x94000000UL, 0x00000000UL, 1, L"MyStrip", 0, PK_FURNITURE },
    { "tooltip", 0x94000003UL, 0x00000088UL, 1, L"tooltips_class32", 0, PK_NONE },
    { "click-through overlay", 0x94000000UL, 0x08080028UL, 1, L"Overlay", 0, PK_NONE },
    { "taskbar", 0x96000000UL, 0x00000088UL, 1, L"Shell_TrayWnd", 0, PK_NONE },
    { "dialog with a caption", 0x94C80000UL, 0x00010101UL, 1, L"#32770", 0, PK_NONE },
    { "child-style window (no WS_POPUP)", 0x56000000UL, 0x00000000UL, 1, L"Edit", 0, PK_NONE },
};

static int run_table(void)
{
    int failed = 0;
    size_t i;

    for (i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        const Case *c = &k_cases[i];
        int got = popup_kind(c->style, c->exstyle, c->owned, c->cls, c->captured);
        int asks = popup_kind_needs_capture(c->style, c->exstyle, c->owned, c->cls);
        // The capture is asked for exactly when the answer depends on it.
        int depends = popup_kind(c->style, c->exstyle, c->owned, c->cls, 0) !=
                      popup_kind(c->style, c->exstyle, c->owned, c->cls, 1);
        if (got != c->want || asks != depends) {
            printf("FAIL %s: got %d want %d (needs capture %d, depends %d)\n",
                   c->what, got, c->want, asks, depends);
            failed++;
        }
    }
    printf("popup_test: %d of %d cases passed\n",
           (int)(sizeof(k_cases) / sizeof(k_cases[0])) - failed,
           (int)(sizeof(k_cases) / sizeof(k_cases[0])));
    return failed ? 1 : 0;
}

#ifdef _WIN32
#include <windows.h>
#include <stdlib.h>

static DWORD s_pid;

static BOOL holds_capture(HWND hwnd)
{
    GUITHREADINFO gti;
    DWORD tid = GetWindowThreadProcessId(hwnd, NULL);

    ZeroMemory(&gti, sizeof(gti));
    gti.cbSize = sizeof(gti);
    if (!tid || !GetGUIThreadInfo(tid, &gti) || !gti.hwndCapture)
        return FALSE;
    return gti.hwndCapture == hwnd || IsChild(hwnd, gti.hwndCapture);
}

static BOOL CALLBACK list_one(HWND hwnd, LPARAM lp)
{
    static const char *names[] = { "not a popup", "MENU", "part of the window" };
    DWORD pid = 0;
    WCHAR cls[64];
    unsigned long style, exstyle;
    int owned, kind;
    RECT rc;

    (void)lp;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != s_pid)
        return TRUE;
    style = (unsigned long)GetWindowLongW(hwnd, GWL_STYLE);
    if (!(style & WS_POPUP))
        return TRUE;
    exstyle = (unsigned long)GetWindowLongW(hwnd, GWL_EXSTYLE);
    owned = GetWindow(hwnd, GW_OWNER) != NULL;
    if (!GetClassNameW(hwnd, cls, 64))
        cls[0] = 0;
    kind = popup_kind(style, exstyle, owned, cls, holds_capture(hwnd));
    GetWindowRect(hwnd, &rc);
    printf("%p %-28ls %s style %08lx ex %08lx %s %ldx%ld -> %s\n", (void *)hwnd, cls,
           IsWindowVisible(hwnd) ? "visible" : "hidden ", style, exstyle,
           owned ? "owned  " : "unowned", (long)(rc.right - rc.left), (long)(rc.bottom - rc.top),
           names[kind]);
    return TRUE;
}

static int run_live(const char *arg)
{
    if (arg) {
        s_pid = (DWORD)strtoul(arg, NULL, 10);
    } else {
        HWND fg = GetForegroundWindow();
        if (fg)
            GetWindowThreadProcessId(fg, &s_pid);
    }
    if (!s_pid) {
        printf("no process\n");
        return 1;
    }
    printf("pid %lu: windows with WS_POPUP\n", (unsigned long)s_pid);
    EnumWindows(list_one, 0);
    return 0;
}

// --watch: what input.c popup_open sees, sampled, to find which window ends mouse mode
// after a click that opens a window (KakaoTalk's chat room, 2026-12-21).
static void watch_line(char *out, size_t cap, DWORD pid)
{
    static const char *names[] = { "none", "MENU", "furniture" };
    HWND fg = GetForegroundWindow(), root, w;
    GUITHREADINFO gti;
    DWORD fpid = 0, tid, wpid;
    WCHAR cls[64];
    size_t n = 0;
    int steps = 0;

    out[0] = 0;
    if (!fg) {
        snprintf(out, cap, "fg none");
        return;
    }
    tid = GetWindowThreadProcessId(fg, &fpid);
    if (!GetClassNameW(fg, cls, 64))
        cls[0] = 0;
    ZeroMemory(&gti, sizeof(gti));
    gti.cbSize = sizeof(gti);
    if (tid)
        GetGUIThreadInfo(tid, &gti);
    n += (size_t)snprintf(out + n, cap - n, "fg %p %ls pid %lu menumode %lx capture %p",
                          (void *)fg, cls, (unsigned long)fpid,
                          (unsigned long)(gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)),
                          (void *)gti.hwndCapture);
    root = GetAncestor(fg, GA_ROOT);
    for (w = GetTopWindow(NULL); w && steps < 256 && n + 200 < cap; w = GetWindow(w, GW_HWNDNEXT), steps++) {
        unsigned long style, exstyle;
        int owned, kind;

        if (w == root)
            break;
        if (!IsWindowVisible(w))
            continue;
        GetWindowThreadProcessId(w, &wpid);
        if (wpid != pid)
            continue;
        style = (unsigned long)GetWindowLongW(w, GWL_STYLE);
        exstyle = (unsigned long)GetWindowLongW(w, GWL_EXSTYLE);
        owned = GetWindow(w, GW_OWNER) != NULL;
        if (!GetClassNameW(w, cls, 64))
            cls[0] = 0;
        kind = (style & WS_POPUP) ? popup_kind(style, exstyle, owned, cls, holds_capture(w)) : PK_NONE;
        n += (size_t)snprintf(out + n, cap - n, " | above %p %ls style %08lx ex %08lx %s -> %s",
                              (void *)w, cls, style, exstyle, owned ? "owned" : "unowned", names[kind]);
    }
}

static int run_watch(const char *pidarg, const char *msarg)
{
    DWORD pid = (DWORD)strtoul(pidarg, NULL, 10);
    DWORD ms = (DWORD)strtoul(msarg, NULL, 10), start = GetTickCount();
    char cur[4096], last[4096];

    last[0] = 0;
    while ((DWORD)(GetTickCount() - start) < ms) {
        watch_line(cur, sizeof(cur), pid);
        if (strcmp(cur, last) != 0) {
            printf("%6lu ms  %s\n", (unsigned long)(GetTickCount() - start), cur);
            fflush(stdout);
            strcpy(last, cur);
        }
        Sleep(20);
    }
    return 0;
}
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    if (argc > 1 && strcmp(argv[1], "--live") == 0)
        return run_live(argc > 2 ? argv[2] : NULL);
    if (argc > 3 && strcmp(argv[1], "--watch") == 0)
        return run_watch(argv[2], argv[3]);
#else
    (void)argv;
#endif
    (void)argc;
    return run_table();
}
