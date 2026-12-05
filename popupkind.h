// popupkind.h - does an owned window above the foreground window count as an
// open menu? input.c's popup_open walks the windows; this decides each one.
// Pure (no Windows call): the caller reads the styles, the class name and
// whether the window holds the mouse capture, so tools/popup_test.c checks
// the rules on Linux in CI and against live windows on Windows.
//
// An owned, caption-less WS_POPUP is not always a menu. KakaoTalk keeps a
// 390x100 banner (EVA_Window_Dblclk, WS_POPUP, ex-style 0, owned by the main
// window) shown above its main window the whole time that window is open, and
// draws its windows' frames itself (WS_POPUP | WS_THICKFRAME | WS_SYSMENU,
// no caption). Taken for an open menu, every typing key in mouse mode went to
// KakaoTalk and ended mouse mode, Alt was withheld and the keys without Alt
// stayed off (HISTORY, "KakaoTalk's banner is not a menu").
//
// Menus, dropdowns and list popups carry at least one of WS_EX_TOPMOST,
// WS_EX_NOACTIVATE and WS_EX_TOOLWINDOW (Win32 menus and ComboLBox, WinForms
// ToolStripDropDown, WPF Popup, Qt and GTK popups, Chromium's menus), or hold
// the mouse capture while open (a hand-made dropdown closes on a click outside
// it that way). A window with a sizing border or a system menu is a window,
// not a menu (Chrome's picture-in-picture, KakaoTalk's chat windows).
// Chromium's owned popups otherwise keep the rules they had: every one counts
// and popup_open sets its panels apart (uia_chromium_panel).
#ifndef POPUPKIND_H
#define POPUPKIND_H

#include <wchar.h>

#define PK_WS_POPUP          0x80000000UL
#define PK_WS_CAPTION        0x00C00000UL
#define PK_WS_SYSMENU        0x00080000UL
#define PK_WS_THICKFRAME     0x00040000UL
#define PK_WS_EX_TOPMOST     0x00000008UL
#define PK_WS_EX_TRANSPARENT 0x00000020UL
#define PK_WS_EX_TOOLWINDOW  0x00000080UL
#define PK_WS_EX_NOACTIVATE  0x08000000UL

enum {
    PK_NONE = 0,     // not an owned, caption-less popup: a window of its own, a tooltip, the taskbar
    PK_MENU = 1,     // counts as an open menu, dropdown or panel
    PK_FURNITURE = 2 // an owned popup that is part of the app's window (a docked banner, a self-framed window)
};

// The answer needs the capture only for an owned popup without menu styles;
// popup_kind_needs_capture says so, so the caller asks Windows only then.
static inline int popup_kind_base(unsigned long style, unsigned long exstyle,
                                  int owned, const wchar_t *cls)
{
    if (!(style & PK_WS_POPUP) || (style & PK_WS_CAPTION) == PK_WS_CAPTION || !owned)
        return PK_NONE;
    if ((exstyle & PK_WS_EX_TRANSPARENT) || wcscmp(cls, L"tooltips_class32") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0)
        return PK_NONE;
    if (style & (PK_WS_THICKFRAME | PK_WS_SYSMENU))
        return PK_FURNITURE;
    if (wcsncmp(cls, L"Chrome_WidgetWin_", 17) == 0 || wcscmp(cls, L"#32768") == 0)
        return PK_MENU;
    if (exstyle & (PK_WS_EX_TOPMOST | PK_WS_EX_NOACTIVATE | PK_WS_EX_TOOLWINDOW))
        return PK_MENU;
    return -1;   // decided by the capture
}

static inline int popup_kind_needs_capture(unsigned long style, unsigned long exstyle,
                                           int owned, const wchar_t *cls)
{
    return popup_kind_base(style, exstyle, owned, cls) < 0;
}

// captured: the window (or a child of it) holds its thread's mouse capture.
static inline int popup_kind(unsigned long style, unsigned long exstyle, int owned,
                             const wchar_t *cls, int captured)
{
    int kind = popup_kind_base(style, exstyle, owned, cls);
    if (kind >= 0)
        return kind;
    return captured ? PK_MENU : PK_FURNITURE;
}

#endif
