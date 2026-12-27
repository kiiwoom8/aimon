// aimon_alarm_ring.c - the window of a ringing alarm: a topmost card in the corner of the screen with the label, the time, 다시 알림
// and a track "밀어서 끄기" (slide to stop) or a 끄기 button. A hard 2 alarm turns the track into three sums: only solving them stops it.
// Used by the guard (aimon_alarm_guard.c, no pet there) and by the program for what her card cannot show (the slide, the sums).
//
// Never injects a key; nothing here runs in the keyboard hook. The UI thread only; the buttons call alarm_card_click (aimon_alarm.c).
// Mouse, touch (Windows turns a touch drag into the same mouse messages) and keyboard: Enter or Space held 0.6 s fills the track.

#include "common.h"
#include "aimon_theme.h"
#include "aimon_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define RING_CLASS      L"AimonAlarmRing"
#define RING_W          360
#define RING_H          262
#define RING_TRACK_H    56
#define RING_PAD        AT_RING_PAD
#define RING_DONE_PCT   85      // the knob past this stops it
#define RING_HOLD_MS    600     // Enter / Space held this long fills the track
#define RING_SPRING_ID  1
#define RING_HOLD_ID    2
#define RING_FLING      1.2     // px per ms: a fast fling past half of the track also stops it

enum { RING_IDLE = 0, RING_SUMS = 1 };

static HWND g_ring_wnd, g_edit;
static AlarmRingView g_view;
static BOOL g_registered, g_up;
static int g_mode, g_sum_n, g_sum_answer, g_sum_a, g_sum_b, g_sum_c, g_wrong;
static BOOL g_drag;
static double g_knob;            // 0..1 along the track
static int g_grab_dx;
static DWORD g_last_t, g_hold_since;
// The bubble's colours (secretary_palette: Windows' light / dark, the accent, 말풍선 테마, High Contrast), taken when the window opens.
static SecretaryPalette g_pal;
#define PAL(c) RGB(((c) >> 16) & 0xff, ((c) >> 8) & 0xff, (c) & 0xff)
static double g_last_x, g_speed;
static BOOL g_done_sent;

static int scaled(HWND wnd, int v)
{
    UINT dpi = dpi_for_monitor(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY));
    return MulDiv(v, (int)(dpi ? dpi : 96), 96);
}

static RECT track_rect(HWND wnd)
{
    RECT rc;
    GetClientRect(wnd, &rc);
    rc.left += scaled(wnd, RING_PAD);
    rc.right -= scaled(wnd, RING_PAD);
    rc.bottom -= scaled(wnd, RING_PAD);
    rc.top = rc.bottom - scaled(wnd, RING_TRACK_H);
    return rc;
}

static int knob_size(HWND wnd) { return scaled(wnd, RING_TRACK_H - 8); }

static RECT knob_rect(HWND wnd)
{
    RECT t = track_rect(wnd), k;
    int size = knob_size(wnd), span = (t.right - t.left) - size - 8, x;
    x = t.left + 4 + (int)(g_knob * span);
    k.left = x;
    k.right = x + size;
    k.top = t.top + 4;
    k.bottom = k.top + size;
    return k;
}

static RECT snooze_rect(HWND wnd)
{
    RECT t = track_rect(wnd), r;
    r.right = t.right;
    r.left = t.right - scaled(wnd, 116);
    r.bottom = t.top - scaled(wnd, 10);
    r.top = r.bottom - scaled(wnd, 38);
    return r;
}

// 다시 알림 for 5, 10, 15 or 30 minutes: four chips left of the snooze button, on its row (index 0..3 = 5, 10, 15, 30 minutes).
static const int g_snz_mins[4] = { 5, 10, 15, 30 };

static RECT snooze_chip_rect(HWND wnd, int i)
{
    RECT sn = snooze_rect(wnd), r;
    int cw = scaled(wnd, 46), gap = scaled(wnd, 4), right = sn.left - scaled(wnd, 8) - (3 - i) * (cw + gap);
    r.left = right - cw;
    r.right = right;
    r.top = sn.top;
    r.bottom = sn.bottom;
    return r;
}

static void new_sum(void)
{
    g_sum_a = 3 + rand() % 7;
    g_sum_b = 3 + rand() % 7;
    g_sum_c = 2 + rand() % 8;
    g_sum_answer = g_sum_a * g_sum_b + g_sum_c;
}

static void start_sums(HWND wnd)
{
    RECT t = track_rect(wnd);
    g_mode = RING_SUMS;
    g_sum_n = 0;
    g_wrong = 0;
    new_sum();
    if (!g_edit) {
        g_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
                                 t.left + scaled(wnd, 150), t.top + scaled(wnd, 8), scaled(wnd, 90), scaled(wnd, 40), wnd, (HMENU)1,
                                 g_hinst, NULL);
        if (g_edit) {
            HFONT f = CreateFontW(-scaled(wnd, AT_FS_DISP_S), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            SendMessageW(g_edit, WM_SETFONT, (WPARAM)f, TRUE);
            SendMessageW(g_edit, EM_LIMITTEXT, 4, 0);
        }
    }
    if (g_edit) {
        SetWindowTextW(g_edit, L"");
        ShowWindow(g_edit, SW_SHOW);
        SetForegroundWindow(wnd);
        SetFocus(g_edit);
    }
    InvalidateRect(wnd, NULL, TRUE);
}

static void finish(HWND wnd, BOOL mission)
{
    if (g_done_sent) return;
    g_done_sent = TRUE;
    (void)wnd;
    alarm_card_click(mission ? 2 : 0);
}

static void fill_done(HWND wnd)
{
    g_knob = 1.0;
    InvalidateRect(wnd, NULL, FALSE);
    if (g_view.mission) { g_knob = 0; start_sums(wnd); return; }
    finish(wnd, FALSE);
}

static void answer_sum(HWND wnd)
{
    WCHAR text[16];
    GetWindowTextW(g_edit, text, 16);
    if (_wtoi(text) == g_sum_answer && text[0]) {
        g_wrong = 0;
        if (++g_sum_n >= (g_view.sums > 3 ? g_view.sums : 3)) { finish(wnd, TRUE); return; }
        new_sum();
    } else {
        g_wrong = 1;
        MessageBeep(MB_ICONEXCLAMATION);
    }
    SetWindowTextW(g_edit, L"");
    InvalidateRect(wnd, NULL, TRUE);
}

static void paint(HWND wnd, HDC dc)
{
    RECT rc, t, k, sn;
    HDC mem;
    HBITMAP bmp, old;
    HBRUSH b;
    HFONT big, mid, small, oldf;
    WCHAR line[96];
    int pad, w, h;

    GetClientRect(wnd, &rc);
    w = rc.right;
    h = rc.bottom;
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, w, h);
    old = (HBITMAP)SelectObject(mem, bmp);
    pad = scaled(wnd, RING_PAD);
    b = CreateSolidBrush(PAL(g_pal.surface));
    FillRect(mem, &rc, b);
    DeleteObject(b);
    SetBkMode(mem, TRANSPARENT);
    big = CreateFontW(-scaled(wnd, AT_FS_NUM_M), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    mid = CreateFontW(-scaled(wnd, AT_FS_TITLE_S), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    small = CreateFontW(-scaled(wnd, AT_FS_SM), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    oldf = (HFONT)SelectObject(mem, big);
    SetTextColor(mem, PAL(g_pal.ink));
    {
        RECT r = {pad, pad, w - pad, pad + scaled(wnd, 50)};
        DrawTextW(mem, g_view.when, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(mem, mid);
    {
        RECT r = {pad, pad + scaled(wnd, 52), w - pad, pad + scaled(wnd, 80)};
        DrawTextW(mem, g_view.title, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(mem, small);
    SetTextColor(mem, PAL(g_pal.ink2));
    {
        RECT r = {pad, pad + scaled(wnd, 82), w - pad - scaled(wnd, 140), pad + scaled(wnd, 104)};
        if (g_mode == RING_SUMS) { _snwprintf(line, 96, TX(T_AL_SUMS), g_sum_n + 1, g_view.sums > 3 ? g_view.sums : 3); line[95] = 0; DrawTextW(mem, line, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS); }
        else DrawTextW(mem, g_view.sub, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    t = track_rect(wnd);
    if (g_mode == RING_IDLE && g_view.snooze) {
        sn = snooze_rect(wnd);
        b = CreateSolidBrush(PAL(g_pal.acc_soft));
        SelectObject(mem, b);
        SelectObject(mem, GetStockObject(NULL_PEN));
        RoundRect(mem, sn.left, sn.top, sn.right, sn.bottom, scaled(wnd, 2 * AT_R_CHIP), scaled(wnd, 2 * AT_R_CHIP));
        SelectObject(mem, GetStockObject(NULL_BRUSH));
        DeleteObject(b);
        SelectObject(mem, mid);
        SetTextColor(mem, PAL(g_pal.ink));
        DrawTextW(mem, TX(T_AL_AGAIN), -1, &sn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        {
            int i;
            WCHAR label[16];
            for (i = 0; i < 4; ++i) {
                RECT cr = snooze_chip_rect(wnd, i);
                b = CreateSolidBrush(PAL(g_pal.acc_soft));
                SelectObject(mem, b);
                SelectObject(mem, GetStockObject(NULL_PEN));
                RoundRect(mem, cr.left, cr.top, cr.right, cr.bottom, scaled(wnd, 2 * AT_R_CHIP), scaled(wnd, 2 * AT_R_CHIP));
                SelectObject(mem, GetStockObject(NULL_BRUSH));
                DeleteObject(b);
                SelectObject(mem, small);
                SetTextColor(mem, PAL(g_pal.ink));
                _snwprintf(label, 16, TX(T_AQ_SNZ_N), g_snz_mins[i]);
                label[15] = 0;
                DrawTextW(mem, label, -1, &cr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }
    }
    if (g_mode == RING_SUMS) {
        SelectObject(mem, big);
        SetTextColor(mem, PAL(g_pal.ink));
        {
            RECT r = {t.left, t.top - scaled(wnd, 60), t.left + scaled(wnd, 140), t.top + scaled(wnd, 56)};
            r.top = t.top;
            r.bottom = t.bottom;
            _snwprintf(line, 96, L"%d×%d+%d =", g_sum_a, g_sum_b, g_sum_c);
            line[95] = 0;
            SelectObject(mem, mid);
            DrawTextW(mem, line, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        if (g_wrong) {
            RECT r = {t.left + scaled(wnd, 252), t.top, t.right, t.bottom};
            SelectObject(mem, small);
            SetTextColor(mem, PAL(g_pal.bad));
            DrawTextW(mem, TX(T_AL_SUM_WRONG), -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    } else {
        SelectObject(mem, GetStockObject(NULL_PEN));   // no outline on the track, the knob or the stop bar (the DC's default pen is black)
        b = CreateSolidBrush(PAL(g_pal.surface2));
        SelectObject(mem, b);
        RoundRect(mem, t.left, t.top, t.right, t.bottom, scaled(wnd, RING_TRACK_H), scaled(wnd, RING_TRACK_H));
        DeleteObject(b);
        if (g_view.slide) {
            RECT r = t;
            r.left += knob_size(wnd) + 12;
            SelectObject(mem, mid);
            SetTextColor(mem, PAL(g_pal.ink2));
            DrawTextW(mem, TX(T_AL_SLIDE), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            k = knob_rect(wnd);
            b = CreateSolidBrush(PAL(g_pal.acc));
            SelectObject(mem, b);
            Ellipse(mem, k.left, k.top, k.right, k.bottom);
            DeleteObject(b);
            {   // an arrow on the knob
                int cx = (k.left + k.right) / 2, cy = (k.top + k.bottom) / 2, a = scaled(wnd, 7);
                HPEN pen = CreatePen(PS_SOLID, scaled(wnd, 3), PAL(g_pal.acc_ink)), op = (HPEN)SelectObject(mem, pen);
                MoveToEx(mem, cx - a, cy, NULL); LineTo(mem, cx + a, cy);
                MoveToEx(mem, cx + a - scaled(wnd, 6), cy - scaled(wnd, 6), NULL); LineTo(mem, cx + a, cy); LineTo(mem, cx + a - scaled(wnd, 6), cy + scaled(wnd, 6));
                SelectObject(mem, op);
                DeleteObject(pen);
            }
        } else {
            b = CreateSolidBrush(PAL(g_pal.acc));
            SelectObject(mem, b);
            RoundRect(mem, t.left, t.top, t.right, t.bottom, scaled(wnd, RING_TRACK_H), scaled(wnd, RING_TRACK_H));
            DeleteObject(b);
            SelectObject(mem, mid);
            SetTextColor(mem, PAL(g_pal.acc_ink));
            DrawTextW(mem, TX(T_AL_STOP), -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    SelectObject(mem, oldf);
    DeleteObject(big);
    DeleteObject(mid);
    DeleteObject(small);
    BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static BOOL in_rect(const RECT *r, int x, int y) { return x >= r->left && x < r->right && y >= r->top && y < r->bottom; }

static double knob_at(HWND wnd, int x)
{
    RECT t = track_rect(wnd);
    int size = knob_size(wnd), span = (t.right - t.left) - size - 8;
    double v = span > 0 ? (double)(x - g_grab_dx - t.left - 4) / span : 0;
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static LRESULT CALLBACK ring_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        paint(wnd, dc);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN: {
        RECT k = knob_rect(wnd), t = track_rect(wnd), sn = snooze_rect(wnd);
        if (g_mode == RING_IDLE && g_view.snooze) {
            int i;
            for (i = 0; i < 4; ++i) {
                RECT cr = snooze_chip_rect(wnd, i);
                if (in_rect(&cr, x, y)) { alarm_card_snooze(g_snz_mins[i]); return 0; }
            }
        }
        if (g_mode == RING_IDLE && g_view.snooze && in_rect(&sn, x, y)) { alarm_card_click(1); return 0; }
        if (g_mode != RING_IDLE) return 0;
        if (!g_view.slide) { if (in_rect(&t, x, y)) { if (g_view.mission) start_sums(wnd); else finish(wnd, FALSE); } return 0; }
        if (in_rect(&t, x, y)) {
            KillTimer(wnd, RING_SPRING_ID);
            g_drag = TRUE;
            g_grab_dx = in_rect(&k, x, y) ? x - k.left : knob_size(wnd) / 2;   // a press beside the knob only nudges it along
            g_last_x = x;
            g_last_t = GetTickCount();
            g_speed = 0;
            SetCapture(wnd);
            g_knob = knob_at(wnd, x);
            if (!in_rect(&k, x, y) && g_knob > 0.12) g_knob = 0.12;
            InvalidateRect(wnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_drag) {
            DWORD now = GetTickCount();
            if (now != g_last_t) g_speed = (x - g_last_x) / (double)(now - g_last_t);
            g_last_x = x;
            g_last_t = now;
            g_knob = knob_at(wnd, x);
            InvalidateRect(wnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_drag) {
            BOOL stop = g_knob * 100 >= RING_DONE_PCT || (g_knob > 0.5 && g_speed >= RING_FLING);
            g_drag = FALSE;
            ReleaseCapture();
            if (stop) fill_done(wnd);
            else SetTimer(wnd, RING_SPRING_ID, 16, NULL);   // let go early: it springs back, nothing happens
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (g_drag) { g_drag = FALSE; SetTimer(wnd, RING_SPRING_ID, 16, NULL); }
        return 0;
    case WM_TIMER:
        if (wp == RING_SPRING_ID) {
            g_knob *= 0.72;
            if (g_knob < 0.01) { g_knob = 0; KillTimer(wnd, RING_SPRING_ID); }
            InvalidateRect(wnd, NULL, FALSE);
        } else if (wp == RING_HOLD_ID) {
            DWORD held = GetTickCount() - g_hold_since;
            g_knob = held >= RING_HOLD_MS ? 1.0 : (double)held / RING_HOLD_MS;
            InvalidateRect(wnd, NULL, FALSE);
            if (held >= RING_HOLD_MS) { KillTimer(wnd, RING_HOLD_ID); fill_done(wnd); }
        }
        return 0;
    case WM_KEYDOWN:
        if ((wp == VK_RETURN || wp == VK_SPACE) && g_mode == RING_IDLE && !(lp & 0x40000000)) {
            if (!g_view.slide) { if (g_view.mission) start_sums(wnd); else finish(wnd, FALSE); return 0; }
            g_hold_since = GetTickCount();
            SetTimer(wnd, RING_HOLD_ID, 16, NULL);
        }
        return 0;
    case WM_KEYUP:
        if ((wp == VK_RETURN || wp == VK_SPACE) && g_mode == RING_IDLE && KillTimer(wnd, RING_HOLD_ID)) SetTimer(wnd, RING_SPRING_ID, 16, NULL);
        return 0;
    case WM_COMMAND:
        return 0;
    case WM_CLOSE:
        return 0;   // nothing but the slide, the sums or the buttons ends a ring
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, IDC_ARROW));
        return TRUE;
    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;   // a click gives it the keyboard (Enter or Space held); it never takes it by itself when it appears
    case WM_KILLFOCUS:
        if (KillTimer(wnd, RING_HOLD_ID)) SetTimer(wnd, RING_SPRING_ID, 16, NULL);   // a hold the keyboard lost is no hold
        return 0;
    case WM_DESTROY:
        g_ring_wnd = NULL;
        g_edit = NULL;
        g_up = FALSE;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

// The edit box takes Enter for the answer: a subclass would be heavier than looking at the keyboard from the pump.
BOOL alarm_ring_message(MSG *msg)
{
    if (g_ring_wnd && g_edit && msg->hwnd == g_edit && msg->message == WM_KEYDOWN && msg->wParam == VK_RETURN) {
        answer_sum(g_ring_wnd);
        return TRUE;
    }
    return FALSE;
}

static void place(HWND wnd)
{
    MONITORINFO mi = {sizeof(mi), {0}, {0}, 0};
    HMONITOR mon = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    int w = scaled(wnd, RING_W), h = scaled(wnd, RING_H), m = scaled(wnd, 24);
    if (!GetMonitorInfoW(mon, &mi)) { SetRect(&mi.rcWork, 0, 0, 1280, 720); }
    SetWindowPos(wnd, HWND_TOPMOST, mi.rcWork.right - w - m, mi.rcWork.bottom - h - m, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Shown again every second while the alarm rings: the text, a newer time and the topmost order are kept.
void alarm_ring_show(const AlarmRingView *v)
{
    BOOL fresh = !g_ring_wnd;
    if (!g_registered) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ring_proc;
        wc.hInstance = g_hinst;
        wc.lpszClassName = RING_CLASS;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.hIcon = app_load_icon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
        if (!RegisterClassExW(&wc)) return;
        g_registered = TRUE;
        srand((unsigned)GetTickCount());
    }
    if (fresh) {
        g_ring_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, RING_CLASS, L"Aimon", WS_POPUP | WS_BORDER, 0, 0, RING_W, RING_H, NULL, NULL, g_hinst, NULL);
        if (!g_ring_wnd) return;
        secretary_palette(&g_pal);
        g_mode = RING_IDLE;
        g_knob = 0;
        g_drag = FALSE;
        g_done_sent = FALSE;
    }
    g_view = *v;
    if (g_view.mission && !g_view.slide && fresh) g_mode = RING_IDLE;
    place(g_ring_wnd);
    g_up = TRUE;
    InvalidateRect(g_ring_wnd, NULL, FALSE);
}

void alarm_ring_hide(void)
{
    if (g_ring_wnd) DestroyWindow(g_ring_wnd);
    g_ring_wnd = NULL;
    g_edit = NULL;
    g_up = FALSE;
    g_mode = RING_IDLE;
    g_drag = FALSE;
}

BOOL alarm_ring_visible(void) { return g_up && g_ring_wnd != NULL; }
