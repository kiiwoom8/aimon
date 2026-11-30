// aimon_pair.c - "Aimon 계정": this PC's place on the Aimon server (docs/SERVER.md, accounts).
//
// One window (tray "Aimon 계정...", bubble "Aimon 계정"): the top shows the account as the server has it (Google
// address, the pet's EXP, every linked device) with Google sign-in or switching accounts; the bottom keeps the
// 6-digit codes for linking without sign-in: this PC's code (10 minutes, once) for the phone or another PC, and a
// field for another device's code, so this PC joins that device's account. Network calls run in aimon_net.c's
// workers.
#include "common.h"
#include <wchar.h>

#define PAIR_CLASS L"AimonPairWindow"
#define CODE_Y 236   // the code section starts here (pixels at 96 dpi)

enum { PAIR_CODE_TEXT = 101, PAIR_INFO, PAIR_EDIT, PAIR_JOIN, PAIR_STATUS, PAIR_NEW,
       PAIR_WHO, PAIR_EXP, PAIR_LIST, PAIR_LOGIN, PAIR_REFRESH };

static HWND pair_wnd, code_text, info_text, edit_box, status_text, who_text, exp_text, dev_list, login_btn;
static HFONT font, big_font, mid_font;
static UINT dpi;
static DWORD code_until;   // GetTickCount when the shown code expires

static int px(int n) { return MulDiv(n, dpi, 96); }

static HWND control(HWND parent, const WCHAR *cls, const WCHAR *text, DWORD style, int id,
                    int x, int y, int w, int h, HFONT f)
{
    HWND wnd = CreateWindowExW(wcscmp(cls, L"EDIT") == 0 || wcscmp(cls, L"LISTBOX") == 0 ? WS_EX_CLIENTEDGE : 0,
                               cls, text, WS_CHILD | WS_VISIBLE | style, px(x), px(y), px(w), px(h), parent,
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
    _snwprintf(text, 200, L"폰의 Aimon 앱 → 계정 → 다른 기기의 코드 입력. %lu분 %02lu초 남음, 한 번만 쓸 수 있어요.",
               left / 60000, (left / 1000) % 60);
    text[199] = 0;
    SetWindowTextW(info_text, text);
}

static void set_login_label(void)
{
    AimonId id;
    BOOL signed_in = aimon_identity(&id) && id.email[0];
    ZeroMemory(&id, sizeof(id));
    if (!login_btn) return;
    SetWindowTextW(login_btn, aimon_login_running() ? L"브라우저에서 로그인 중..."
                              : signed_in ? L"다른 Google 계정으로 바꾸기" : L"Google 계정으로 로그인");
    EnableWindow(login_btn, !aimon_login_running());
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
        lf.lfHeight = -px(34);
        big_font = CreateFontIndirectW(&lf);
        control(hwnd, L"STATIC", L"계정", 0, 0, 20, 14, 400, 22, font);
        who_text = control(hwnd, L"STATIC", L"서버에서 읽는 중...", SS_ENDELLIPSIS, PAIR_WHO, 20, 36, 400, 26, mid_font);
        exp_text = control(hwnd, L"STATIC", L"", 0, PAIR_EXP, 20, 64, 400, 22, font);
        dev_list = control(hwnd, L"LISTBOX", L"", WS_VSCROLL | LBS_NOSEL | LBS_NOINTEGRALHEIGHT, PAIR_LIST,
                           20, 90, 400, 92, font);
        login_btn = control(hwnd, L"BUTTON", L"", WS_TABSTOP | BS_PUSHBUTTON, PAIR_LOGIN, 20, 190, 250, 30, font);
        control(hwnd, L"BUTTON", L"새로고침", WS_TABSTOP | BS_PUSHBUTTON, PAIR_REFRESH, 330, 190, 90, 30, font);
        control(hwnd, L"STATIC", L"로그인 없이 코드로 연결: 이 PC의 연결 코드", 0, 0, 20, CODE_Y, 400, 22, font);
        code_text = control(hwnd, L"STATIC", L"··· ···", SS_CENTER, PAIR_CODE_TEXT, 20, CODE_Y + 26, 400, 48, big_font);
        info_text = control(hwnd, L"STATIC", L"", 0, PAIR_INFO, 20, CODE_Y + 80, 400, 40, font);
        control(hwnd, L"BUTTON", L"새 코드", WS_TABSTOP | BS_PUSHBUTTON, PAIR_NEW, 340, CODE_Y + 124, 80, 28, font);
        control(hwnd, L"STATIC", L"다른 기기의 코드로 이 PC를 그 기기의 Aimon에 연결", 0, 0, 20, CODE_Y + 170, 400, 22, font);
        edit_box = control(hwnd, L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_CENTER, PAIR_EDIT, 20, CODE_Y + 196, 200, 30, font);
        control(hwnd, L"BUTTON", L"연결", WS_TABSTOP | BS_DEFPUSHBUTTON, PAIR_JOIN, 230, CODE_Y + 196, 90, 30, font);
        status_text = control(hwnd, L"STATIC", L"", 0, PAIR_STATUS, 20, CODE_Y + 234, 400, 40, font);
        control(hwnd, L"BUTTON", L"닫기", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, 340, CODE_Y + 276, 80, 28, font);
        SendMessageW(edit_box, EM_SETLIMITTEXT, 7, 0);
        set_login_label();
        SetTimer(hwnd, 1, 1000, NULL);
        return 0;
    }
    case WM_TIMER:
        set_info();
        set_login_label();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case PAIR_LOGIN:
            aimon_login_start();
            set_login_label();
            SetWindowTextW(status_text, L"브라우저에서 Google 계정을 고르고 '연결'을 누르세요.");
            return 0;
        case PAIR_REFRESH:
            SetWindowTextW(who_text, L"서버에서 읽는 중...");
            aimon_who_refresh();
            return 0;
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
        who_text = exp_text = dev_list = login_btn = NULL;
        if (font) DeleteObject(font);
        if (big_font) DeleteObject(big_font);
        if (mid_font) DeleteObject(mid_font);
        font = big_font = mid_font = NULL;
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
    r = (RECT){0, 0, px(440), px(CODE_Y + 316)};
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    w = r.right - r.left;
    h = r.bottom - r.top;
    top = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    if (top < mi.rcWork.top) top = mi.rcWork.top;
    code_until = 0;
    pair_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT | WS_EX_TOPMOST, PAIR_CLASS,
                               L"Aimon 계정", style, (mi.rcWork.left + mi.rcWork.right - w) / 2, top,
                               w, h, g_main_wnd, NULL, g_hinst, NULL);
    if (!pair_wnd) return;
    set_info();
    ShowWindow(pair_wnd, SW_SHOW);
    SetForegroundWindow(pair_wnd);
    SetFocus(login_btn);
    aimon_net_start();   // not registered yet (first start offline): try now
    aimon_who_refresh();
    aimon_pair_code();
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
void aimon_pair_show_account(BOOL ok, const char *email, long long exp, int devices, const char *lines,
                             const char *why)
{
    WCHAR text[200];
    const char *p;
    if (!pair_wnd) return;
    set_login_label();
    SendMessageW(dev_list, LB_RESETCONTENT, 0, 0);
    if (!ok) {
        SetWindowTextW(who_text, why && strstr(why, "not registered") ? L"아직 서버에 등록되지 않았어요"
                                                                       : L"서버에 연결하지 못했어요");
        SetWindowTextW(exp_text, L"인터넷 연결을 확인하고 '새로고침'을 누르세요.");
        return;
    }
    if (email && email[0]) set_utf8(who_text, email);
    else SetWindowTextW(who_text, L"Google 로그인 전 (이 PC만의 계정)");
    _snwprintf(text, 200, L"Tailmon EXP %I64d   ·   연결된 기기 %d대   ·   펫은 한 번에 한 기기에만", exp, devices);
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
        aimon_who_refresh();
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

// Sign-in finished (aimon_net.c): the window, when open, shows the new account.
void aimon_pair_logged_in(BOOL ok, const WCHAR *text)
{
    if (!pair_wnd) return;
    SetWindowTextW(status_text, text);
    set_login_label();
    if (ok) { aimon_pair_code(); aimon_who_refresh(); }
}

BOOL aimon_pair_message(MSG *m) { return pair_wnd && IsDialogMessageW(pair_wnd, m); }
