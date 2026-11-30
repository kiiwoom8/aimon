// aimon_pair.c - "Aimon 계정": this PC's place on the Aimon server (docs/SERVER.md, accounts).
//
// One window (tray "Aimon 계정...", bubble "Aimon 계정", and at start while this PC is not signed in): the account
// as the server has it (Google address, the pet's EXP, every device of the account), Google sign-in or switching
// accounts, 소환 (bring Tailmon to this PC), the web page and its shop (상점; the phone's 계정 tab has the same
// button). Aimon works only with a Google account (2026-11-30: the 6-digit link codes are gone). Network calls run
// in aimon_net.c's workers.
#include "common.h"
#include <wchar.h>

#define PAIR_CLASS L"AimonPairWindow"

enum { PAIR_STATUS = 101, PAIR_WHO, PAIR_EXP, PAIR_LIST, PAIR_LOGIN, PAIR_REFRESH, PAIR_WEB, PAIR_SUMMON, PAIR_SHOP };

static HWND pair_wnd, status_text, who_text, exp_text, dev_list, login_btn, web_btn, summon_btn, shop_btn;
static HFONT font, mid_font;
static UINT dpi;

static int px(int n) { return MulDiv(n, dpi, 96); }

static HWND control(HWND parent, const WCHAR *cls, const WCHAR *text, DWORD style, int id,
                    int x, int y, int w, int h, HFONT f)
{
    HWND wnd = CreateWindowExW(wcscmp(cls, L"LISTBOX") == 0 ? WS_EX_CLIENTEDGE : 0,
                               cls, text, WS_CHILD | WS_VISIBLE | style, px(x), px(y), px(w), px(h), parent,
                               (HMENU)(INT_PTR)id, g_hinst, NULL);
    if (wnd && f) SendMessageW(wnd, WM_SETFONT, (WPARAM)f, TRUE);
    return wnd;
}

static void set_buttons(void)
{
    BOOL signed_in = aimon_signed_in();
    if (!login_btn) return;
    SetWindowTextW(login_btn, aimon_login_running() ? L"브라우저에서 로그인 중..."
                              : signed_in ? L"다른 Google 계정으로 바꾸기" : L"Google 계정으로 로그인");
    EnableWindow(login_btn, !aimon_login_running());
    EnableWindow(web_btn, signed_in);
    EnableWindow(shop_btn, signed_in);
    EnableWindow(summon_btn, signed_in && tailmon_presence_can_summon());
}

static LRESULT CALLBACK pair_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        LOGFONTW lf;
        NONCLIENTMETRICSW ncm;
        ZeroMemory(&ncm, sizeof(ncm));
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
        lf = ncm.lfMessageFont;
        lf.lfHeight = -px(14);
        font = CreateFontIndirectW(&lf);
        lf.lfHeight = -px(17);
        lf.lfWeight = FW_BOLD;
        mid_font = CreateFontIndirectW(&lf);
        control(hwnd, L"STATIC", L"Google 계정", 0, 0, 20, 14, 400, 22, font);
        who_text = control(hwnd, L"STATIC", L"서버에서 읽는 중...", SS_ENDELLIPSIS, PAIR_WHO, 20, 36, 400, 26, mid_font);
        exp_text = control(hwnd, L"STATIC", L"", 0, PAIR_EXP, 20, 64, 400, 22, font);
        dev_list = control(hwnd, L"LISTBOX", L"", WS_VSCROLL | LBS_NOSEL | LBS_NOINTEGRALHEIGHT, PAIR_LIST,
                           20, 90, 400, 92, font);
        login_btn = control(hwnd, L"BUTTON", L"", WS_TABSTOP | BS_DEFPUSHBUTTON, PAIR_LOGIN, 20, 190, 250, 30, font);
        control(hwnd, L"BUTTON", L"새로고침", WS_TABSTOP | BS_PUSHBUTTON, PAIR_REFRESH, 330, 190, 90, 30, font);
        summon_btn = control(hwnd, L"BUTTON", L"이 PC로 소환", WS_TABSTOP | BS_PUSHBUTTON, PAIR_SUMMON, 20, 228, 128, 30, font);
        web_btn = control(hwnd, L"BUTTON", L"Aimon 웹 열기", WS_TABSTOP | BS_PUSHBUTTON, PAIR_WEB, 156, 228, 128, 30, font);
        shop_btn = control(hwnd, L"BUTTON", L"상점", WS_TABSTOP | BS_PUSHBUTTON, PAIR_SHOP, 292, 228, 128, 30, font);
        control(hwnd, L"STATIC",
                L"Aimon은 Google 계정으로만 써요. 같은 계정으로 로그인한 PC와 폰이 펫, EXP, 바로가기를 함께 쓰고, "
                L"펫은 한 번에 한 화면에만 나타나요. 로그인하기 전에는 펫이 나오지 않아요.",
                0, 0, 20, 268, 400, 58, font);
        status_text = control(hwnd, L"STATIC", L"", 0, PAIR_STATUS, 20, 330, 400, 40, font);
        control(hwnd, L"BUTTON", L"닫기", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, 340, 374, 80, 28, font);
        set_buttons();
        SetTimer(hwnd, 1, 1000, NULL);
        return 0;
    }
    case WM_TIMER:
        set_buttons();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
        case PAIR_LOGIN:
            aimon_login_start();
            set_buttons();
            SetWindowTextW(status_text, L"브라우저에서 Google 계정을 고르고 '연결'을 누르세요.");
            return 0;
        case PAIR_REFRESH:
            SetWindowTextW(who_text, L"서버에서 읽는 중...");
            aimon_who_refresh();
            return 0;
        case PAIR_WEB:
            aimon_web_open();
            SetWindowTextW(status_text, L"Aimon 웹을 여는 중...");
            return 0;
        case PAIR_SHOP:   // the web page's shop (server/web.html), the same one the phone opens
            aimon_web_open_at("shop");
            SetWindowTextW(status_text, L"Aimon 상점을 여는 중...");
            return 0;
        case PAIR_SUMMON:
            tailmon_presence_summon();
            SetWindowTextW(status_text, L"Tailmon을 이 PC로 부르는 중... 다른 화면에서 걸어 나간 뒤 들어와요.");
            return 0;
        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        pair_wnd = status_text = who_text = exp_text = dev_list = login_btn = web_btn = summon_btn = shop_btn = NULL;
        if (font) DeleteObject(font);
        if (mid_font) DeleteObject(mid_font);
        font = mid_font = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void aimon_pair_open(void)
{
    POINT cursor = {0, 0};
    MONITORINFO mi = {sizeof(mi), {0}, {0}, 0};
    RECT r;
    WNDCLASSW cls = {0};
    HMONITOR display;
    const DWORD style = WS_CAPTION | WS_SYSMENU;
    int w, h, top;

    if (pair_wnd) { SetForegroundWindow(pair_wnd); aimon_who_refresh(); return; }
    cls.hInstance = g_hinst;
    cls.lpfnWndProc = pair_proc;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    cls.lpszClassName = PAIR_CLASS;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    GetCursorPos(&cursor);
    display = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    dpi = dpi_for_monitor(display);
    GetMonitorInfoW(display, &mi);
    r = (RECT){0, 0, px(440), px(414)};
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    w = r.right - r.left;
    h = r.bottom - r.top;
    top = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    if (top < mi.rcWork.top) top = mi.rcWork.top;
    pair_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT | WS_EX_TOPMOST, PAIR_CLASS,
                               L"Aimon 계정", style, (mi.rcWork.left + mi.rcWork.right - w) / 2, top,
                               w, h, g_main_wnd, NULL, g_hinst, NULL);
    if (!pair_wnd) return;
    ShowWindow(pair_wnd, SW_SHOW);
    SetForegroundWindow(pair_wnd);
    SetFocus(login_btn);
    aimon_who_refresh();
}

static void set_utf8(HWND wnd, const char *s)
{
    WCHAR w[300];
    if (!wnd) return;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 300) <= 0) w[0] = 0;
    w[299] = 0;
    SetWindowTextW(wnd, w);
}

// whoami's answer (aimon_net.c): lines is UTF-8, one device per line.
void aimon_pair_show_account(BOOL ok, const char *email, long long exp, long long coins, int devices,
                             const char *lines, const char *why)
{
    WCHAR text[200];
    const char *p;
    if (!pair_wnd) return;
    set_buttons();
    SendMessageW(dev_list, LB_RESETCONTENT, 0, 0);
    if (!ok) {
        BOOL none = why && strstr(why, "not registered");
        SetWindowTextW(who_text, none ? L"로그인 전" : L"서버에 연결하지 못했어요");
        SetWindowTextW(exp_text, none ? L"아래 버튼으로 Google 계정에 로그인하세요."
                                      : L"인터넷 연결을 확인하고 '새로고침'을 누르세요.");
        return;
    }
    if (email && email[0]) set_utf8(who_text, email);
    else SetWindowTextW(who_text, L"로그인 전 (Google 계정으로 로그인하세요)");
    _snwprintf(text, 200, L"Tailmon EXP %I64d   ·   %I64d 코인   ·   기기 %d대", exp, coins, devices);
    text[199] = 0;
    SetWindowTextW(exp_text, text);
    for (p = lines; p && *p;) {
        char line[256];
        WCHAR wline[256];
        int n = 0;
        while (*p && *p != '\n' && n < 255) line[n++] = *p++;
        line[n] = 0;
        while (*p && *p != '\n') ++p;
        if (*p == '\n') ++p;
        if (MultiByteToWideChar(CP_UTF8, 0, line, -1, wline, 256) > 0)
            SendMessageW(dev_list, LB_ADDSTRING, 0, (LPARAM)wline);
    }
}

// Sign-in finished (aimon_net.c): the window, when open, shows the new account.
void aimon_pair_logged_in(BOOL ok, const WCHAR *text)
{
    if (!pair_wnd) return;
    SetWindowTextW(status_text, text);
    set_buttons();
    if (ok) aimon_who_refresh();
}

BOOL aimon_pair_message(MSG *m) { return pair_wnd && IsDialogMessageW(pair_wnd, m); }
