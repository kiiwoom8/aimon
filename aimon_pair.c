// aimon_pair.c - "기기 연결": link this PC with the owner's other devices (docs/SERVER.md, accounts).
//
// One small window: the top half shows a 6-digit code (10 minutes, used once) to type into the Aimon app on the
// phone or into another PC's dialog; the bottom half takes a code shown by another device, so this PC joins that
// device's account (its pet, its 바로가기). Network calls run in aimon_net.c's workers.
#include "common.h"
#include <wchar.h>

#define PAIR_CLASS L"AimonPairWindow"

enum { PAIR_CODE_TEXT = 101, PAIR_INFO, PAIR_EDIT, PAIR_JOIN, PAIR_STATUS, PAIR_NEW };

static HWND pair_wnd, code_text, info_text, edit_box, status_text;
static HFONT font, big_font;
static UINT dpi;
static DWORD code_until;   // GetTickCount when the shown code expires

static int px(int n) { return MulDiv(n, dpi, 96); }

static HWND control(HWND parent, const WCHAR *cls, const WCHAR *text, DWORD style, int id,
                    int x, int y, int w, int h, HFONT f)
{
    HWND wnd = CreateWindowExW(wcscmp(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, text,
                               WS_CHILD | WS_VISIBLE | style, px(x), px(y), px(w), px(h), parent,
                               (HMENU)(INT_PTR)id, g_hinst, NULL);
    if (wnd && f) SendMessageW(wnd, WM_SETFONT, (WPARAM)f, TRUE);
    return wnd;
}

static void set_info(void)
{
    WCHAR text[200];
    DWORD left = code_until ? code_until - GetTickCount() : 0;
    if (!code_until || (long)left <= 0) {
        if (code_until) SetWindowTextW(code_text, L"--- ---");
        SetWindowTextW(info_text, code_until ? L"코드가 만료됐어요. '새 코드'를 누르세요." : L"코드를 받는 중...");
        return;
    }
    _snwprintf(text, 200, L"폰의 Aimon 앱 → 기기 연결에 입력하세요. %lu분 %02lu초 남음, 한 번만 쓸 수 있어요.",
               left / 60000, (left / 1000) % 60);
    text[199] = 0;
    SetWindowTextW(info_text, text);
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
        lf.lfHeight = -px(34);
        lf.lfWeight = FW_BOLD;
        big_font = CreateFontIndirectW(&lf);
        control(hwnd, L"STATIC", L"이 PC의 연결 코드", 0, 0, 20, 16, 400, 22, font);
        code_text = control(hwnd, L"STATIC", L"··· ···", SS_CENTER, PAIR_CODE_TEXT, 20, 42, 400, 48, big_font);
        info_text = control(hwnd, L"STATIC", L"", 0, PAIR_INFO, 20, 96, 400, 40, font);
        control(hwnd, L"BUTTON", L"새 코드", WS_TABSTOP | BS_PUSHBUTTON, PAIR_NEW, 340, 140, 80, 28, font);
        control(hwnd, L"STATIC", L"다른 기기의 코드로 이 PC를 그 기기의 Aimon에 연결", 0, 0, 20, 186, 400, 22, font);
        edit_box = control(hwnd, L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_CENTER, PAIR_EDIT, 20, 212, 200, 30, font);
        control(hwnd, L"BUTTON", L"연결", WS_TABSTOP | BS_DEFPUSHBUTTON, PAIR_JOIN, 230, 212, 90, 30, font);
        status_text = control(hwnd, L"STATIC", L"", 0, PAIR_STATUS, 20, 250, 400, 40, font);
        control(hwnd, L"BUTTON", L"닫기", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, 340, 292, 80, 28, font);
        SendMessageW(edit_box, EM_SETLIMITTEXT, 7, 0);
        SetTimer(hwnd, 1, 1000, NULL);
        return 0;
    }
    case WM_TIMER:
        set_info();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case PAIR_NEW:
            code_until = 0;
            SetWindowTextW(code_text, L"··· ···");
            set_info();
            aimon_pair_code();
            return 0;
        case IDOK:
        case PAIR_JOIN: {
            WCHAR w[16];
            char digits[16];
            int i, n = 0;
            GetWindowTextW(edit_box, w, 16);
            for (i = 0; w[i] && n < 6; ++i)
                if (w[i] >= L'0' && w[i] <= L'9') digits[n++] = (char)w[i];
            digits[n] = 0;
            if (n != 6) { SetWindowTextW(status_text, L"6자리 숫자를 입력하세요."); return 0; }
            SetWindowTextW(status_text, L"연결하는 중...");
            aimon_pair_join(digits);
            return 0;
        }
        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        pair_wnd = code_text = info_text = edit_box = status_text = NULL;
        if (font) DeleteObject(font);
        if (big_font) DeleteObject(big_font);
        font = big_font = NULL;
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
    int w, h;

    if (pair_wnd) { SetForegroundWindow(pair_wnd); return; }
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
    r = (RECT){0, 0, px(440), px(332)};
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    w = r.right - r.left;
    h = r.bottom - r.top;
    code_until = 0;
    pair_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT | WS_EX_TOPMOST, PAIR_CLASS,
                               L"Aimon - 기기 연결", style,
                               (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2,
                               w, h, g_main_wnd, NULL, g_hinst, NULL);
    if (!pair_wnd) return;
    set_info();
    ShowWindow(pair_wnd, SW_SHOW);
    SetForegroundWindow(pair_wnd);
    SetFocus(edit_box);
    aimon_net_start();   // not registered yet (first start offline): try now
    aimon_pair_code();
}

void aimon_pair_show_code(const char *code, long long expires_in, const char *why)
{
    WCHAR text[32];
    if (!pair_wnd) return;
    if (!code) {
        SetWindowTextW(code_text, L"--- ---");
        SetWindowTextW(info_text, why && strstr(why, "not registered")
                                      ? L"아직 서버에 등록되지 않았어요. 인터넷 연결을 확인하고 '새 코드'를 누르세요."
                                      : L"코드를 받지 못했어요. 인터넷 연결을 확인하고 '새 코드'를 누르세요.");
        code_until = 0;
        return;
    }
    _snwprintf(text, 32, L"%.3hs %.3hs", code, code + 3);
    text[31] = 0;
    SetWindowTextW(code_text, text);
    code_until = GetTickCount() + (DWORD)(expires_in > 0 && expires_in < 3600000 ? expires_in : 600000);
    set_info();
}

void aimon_pair_joined(BOOL ok, const char *why)
{
    WCHAR text[240];
    if (!pair_wnd) {
        if (ok) tray_balloon(L"Aimon", L"다른 기기의 Aimon에 연결됐어요.");
        return;
    }
    if (ok) {
        SetWindowTextW(status_text, L"연결됐어요. 이제 이 PC는 그 기기와 같은 Aimon과 바로가기를 써요.");
        SetWindowTextW(edit_box, L"");
        aimon_pair_code();   // the code of the account this PC is in now
        return;
    }
    if (why && strstr(why, "not_found"))
        _snwprintf(text, 240, L"코드가 틀렸거나 만료됐어요. 다른 기기에서 새 코드를 받아 다시 입력하세요.");
    else if (why && strstr(why, "busy"))
        _snwprintf(text, 240, L"잠시 뒤에 다시 시도하세요 (틀린 코드가 많았어요).");
    else
        _snwprintf(text, 240, L"연결하지 못했어요: %hs", why ? why : "");
    text[239] = 0;
    SetWindowTextW(status_text, text);
}

BOOL aimon_pair_message(MSG *m) { return pair_wnd && IsDialogMessageW(pair_wnd, m); }
