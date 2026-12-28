// tools/notes_preview.c - opens the real 메모 panel (aimon_notes.c) in its states and saves each as a PNG (PrintWindow): light and
// dark, empty, loading, a list of nine notes (scrolled and not), 메모장 (its list and an edit), a note held in a drag, the hover,
// the keyboard focus ring, edit mode, a note being saved,
// the undo bar, 시간 선택's sheet (month, hours, minutes, a past time), 할 일's calendar view, an error line, text size 130 %, 말풍선 테마 1 (night sky), High Contrast (faked colours),
// at 100 % and 150 % dpi. No network: the worker is not started and the lists are canned views fed to read_view.
// Build and run: mingw32-make notes-preview, then `tools/notes_preview.exe <out-folder> [ko|en|ja]` (Korean unless given).
// It includes aimon_notes.c to reach its static state and links every other module (secretary.o gives the real palette).
#include "../aimon_notes.c"
#include <shellapi.h>

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
void app_quit_begin(void) {}
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }
void app_quit_step(const WCHAR *step) { (void)step; }
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{
    (void)threads; (void)names; (void)n; (void)until; (void)who;
    return 0;
}

static ULONG_PTR gdiplus;
static const WCHAR *g_folder;
static int g_warn;

// the bubble's palettes (secretary.c bubble_light / bubble_dark), so a shot does not depend on how Windows is set
static void pal_light(SecretaryPalette *p)
{
    SecretaryPalette v = {0xffffffff, 0xffedf2f2, 0xffdee5e5, 0xff17282b, 0xff46595c, 0xff64777a, 0x2417282b, 0xff16766f, 0xff13655f,
                          0xffffffff, 0x1f16766f, 0xffb54141, 0x1cb54141, FALSE, FALSE};
    *p = v;
}

static void pal_dark(SecretaryPalette *p)
{
    SecretaryPalette v = {0xff172326, 0xff1d2c2f, 0xff26383b, 0xffe8f1f1, 0xffb7c9cb, 0xff91a5a8, 0x17e8f1f1, 0xff75c8be, 0xff88d0c7,
                          0xff102527, 0x2475c8be, 0xffee9696, 0x26ee9696, TRUE, FALSE};
    *p = v;
}

// Windows' High Contrast Black, as the system colours would give it
static void pal_hc(SecretaryPalette *p)
{
    SecretaryPalette v = {0xff000000, 0xff000000, 0xff000000, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xff1aebff, 0xff1aebff,
                          0xff000000, 0xff000000, 0xffffffff, 0xff000000, TRUE, TRUE};
    *p = v;
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    do {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(10);
    } while ((long)(GetTickCount() - end) < 0);
}

// The list the preview shows: nine notes (no time, today, tomorrow, overdue, three lines, three done).
static void feed(int count)
{
    static const char *texts[] = {"우유 사기", "치과 예약 전화하기", "보고서 초안 보내기", "어제 못 한 빨래 널기",
                                  "회의 준비: 자료 정리하고 발표 순서 정하고\n질문 예상 답변까지 써 두기\n끝나면 팀에 공유",
                                  "택배 찾아오기", "엄마께 전화", "책 반납", "운동"};
    AimonBuf json = {0};
    long long now = local_utc_ms(), tz = tz_ms_at(now);
    long long due[9] = {0, now + 2 * 3600000LL, nc_morning_due(now, tz), now - 3 * 3600000LL, now + 26 * 3600000LL, 0, 0, 0, 0};
    int done[9] = {0, 0, 0, 0, 0, 1, 1, 1, 0};
    int i, n = count < 9 ? count : 9, order[9] = {0, 3, 1, 2, 4, 8, 5, 6, 7};
    aimon_buf_str(&json, "{\"now\":");
    put_ll(&json, now);
    aimon_buf_str(&json, ",\"seq\":3,\"max\":50,\"items\":[");
    for (i = 0; i < n; ++i) {
        int k = order[i];
        char id[16];
        snprintf(id, sizeof(id), "n%07d", k + 1);
        aimon_buf_str(&json, i ? ",{\"id\":" : "{\"id\":");
        aimon_buf_json(&json, id);
        aimon_buf_str(&json, ",\"text\":");
        aimon_buf_json(&json, texts[k]);
        aimon_buf_str(&json, ",\"due\":");
        put_ll(&json, due[k]);
        aimon_buf_str(&json, ",\"done\":");
        put_ll(&json, done[k] ? now - (long long)(10 - k) * 60000 : 0LL);
        aimon_buf_str(&json, ",\"seen\":0}");
    }
    if (count >= 9) {   // 메모장: notes kept long, in the user's order
        static const char *memos[] = {"와이파이 비밀번호는 공유기 아래 스티커에 있음",
                                      "다음 여행 후보\n- 교토 단풍\n- 삿포로 눈축제\n- 제주 동쪽: 우도 자전거, 성산 일출봉 새벽 등반, 비자림 산책, 세화 해변 카페까지 하루에 돌기\n- 부산 영도",
                                      "읽을 책: 사피엔스, 총 균 쇠, 이기적 유전자"};
        for (i = 0; i < 3; ++i) {
            char id[16];
            snprintf(id, sizeof(id), "n%07d", 101 + i);
            aimon_buf_str(&json, ",{\"id\":");
            aimon_buf_json(&json, id);
            aimon_buf_str(&json, ",\"text\":");
            aimon_buf_json(&json, memos[i]);
            aimon_buf_str(&json, ",\"due\":0,\"done\":0,\"seen\":0,\"k\":1,\"ord\":");
            put_ll(&json, i + 1);
            aimon_buf_str(&json, "}");
        }
    }
    aimon_buf_str(&json, "]}");
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    LeaveCriticalSection(&g_cs);
    read_view(json.p, FALSE);
    free(json.p);
}

static void reset_data(BOOL loaded)
{
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    g_nnotes = 0;
    g_loaded = loaded;
    LeaveCriticalSection(&g_cs);
}

// A fresh panel: palette, text size, theme, dpi
static void open_panel(void (*pal)(SecretaryPalette *), int tsize, int theme, UINT dpi)
{
    if (g_win) { g_closing = TRUE; DestroyWindow(g_win); }
    g_pal_hook = pal;
    g_cfg.secretary_tsize = tsize;
    g_cfg.secretary_theme = theme;
    g_dpi_test = dpi;
    panel_open();
    if (g_win) {
        SetWindowPos(g_win, HWND_TOP, 20, 20, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        pump(200);
    }
}

static void rect_check(const char *what, const RECT *r)
{
    if (r->left < 0 || r->top < 0 || r->right > L.W || r->bottom > L.H || r->right <= r->left || r->bottom <= r->top) {
        printf("WARN %s outside the window: %d,%d,%d,%d of %dx%d\n", what, (int)r->left, (int)r->top, (int)r->right, (int)r->bottom, L.W, L.H);
        ++g_warn;
    }
}

// What can be measured: nothing outside the window, the chips inside the width and apart, the pill around the field, the list not
// negative.
static void measure(const char *name)
{
    int i, j;
    rect_check("close", &L.close);
    rect_check("pill", &L.pill);
    rect_check("send", &L.send);
    rect_check("field", &L.field);
    if (L.list_b <= L.list_t) { printf("WARN %s: no room for the list\n", name); ++g_warn; }
    if (L.field.top < L.pill.top || L.field.bottom > L.pill.bottom || L.field.left < L.pill.left || L.field.right > L.pill.right) {
        printf("WARN %s: the field is not inside its pill\n", name);
        ++g_warn;
    }
    if (L.pill.right > L.send.left) { printf("WARN %s: pill and send overlap\n", name); ++g_warn; }
    for (i = 0; i < L.nchips; ++i) {
        rect_check("chip", &L.chips[i].r);
        if (L.chips[i].r.bottom > L.rule.top - 0 && L.rule.top > 0 && L.chips[i].r.top < L.rule.bottom) { printf("WARN %s: a chip over the rule\n", name); ++g_warn; }
        for (j = i + 1; j < L.nchips; ++j) {
            RECT x;
            if (IntersectRect(&x, &L.chips[i].r, &L.chips[j].r)) { printf("WARN %s: chips %d and %d overlap\n", name, i, j); ++g_warn; }
        }
    }
    for (i = 0; i < g_nrow; ++i)
        if (g_row[i].h < S(52) || g_row[i].th > S((row_rich(&g_row[i]) ? 8 : 4) * 40)) { printf("WARN %s: row %d height %d\n", name, i, g_row[i].h); ++g_warn; }
    printf("%s: window %dx%d list %d..%d content %d scroll_max %d chips %d rows %d\n", name, L.W, L.H, L.list_t, L.list_b, L.content_h,
           L.scroll_max, L.nchips, g_nrow);
}

// 시간 선택 and 할 일's calendar driven as a user would (button and key messages into the window): a day, the hour on the inner ring,
// the minutes, 확인; the keys; a typed "30분 뒤"; the calendar view's button and arrow. A wrong value is a warning.
static void click_at(int x, int y)
{
    SendMessageW(g_win, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    SendMessageW(g_win, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
}

static void click_rect(RECT r) { click_at((r.left + r.right) / 2, (r.top + r.bottom) / 2); }

#define PCHECK(c, what) do { if (!(c)) { printf("picker: %s\n", what); ++g_warn; } } while (0)
static void picker_check(void)
{
    long long today = today_local(), want;
    int ym;
    reset_data(FALSE);
    feed(9);
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    tab_switch(0);
    time_open();
    PCHECK(g_time_open && g_pk_step == 0, "opens on the month");
    if (month_rows(g_pk_ym) && today + 1 < g_mo_pk.first + g_mo_pk.len) {
        click_rect(month_cell(&g_mo_pk, today + 1));
        PCHECK(g_pk_day == today + 1 && g_pk_step == 1, "a day click picks it and goes on to the hours");
    } else { g_pk_day = today + 1; g_pk_step = 1; relayout(); }
    PCHECK(g_time_open, "a click on the sheet keeps it open");
    click_at(L.dial_x + (L.dial_r - S(56)), L.dial_y);   // 3 o'clock, inner ring
    PCHECK(g_pk_min / 60 == 15 && g_pk_step == 2, "the inner ring's 3 o'clock is 15, then the minutes");
    click_at(L.dial_x - (L.dial_r - S(22)), L.dial_y);   // 9 o'clock on the minutes
    PCHECK(g_pk_min == 15 * 60 + 45, "9 o'clock on the minutes is :45");
    click_at(L.dial_x, L.dial_y - (L.dial_r - S(22)));   // the outer ring at 12 is :00
    click_rect(L.pk_hour);
    PCHECK(g_pk_step == 1, "the hours button shows the hours");
    click_at(L.dial_x, L.dial_y - (L.dial_r - S(22)));   // outer 12 is 12 o'clock
    PCHECK(g_pk_min / 60 == 12, "the outer ring's 12 is 12");
    click_rect(L.pk_hour);
    click_at(L.dial_x, L.dial_y - (L.dial_r - S(56)));   // inner 12 o'clock is 0
    PCHECK(g_pk_min / 60 == 0, "the inner ring's top is 00");
    g_pk_min = 15 * 60 + 45;
    click_rect(L.pk_ok);
    want = nc_day_minute_ms(today + 1, 15 * 60 + 45, tz_ms_at(local_utc_ms()));
    PCHECK(!g_time_open && g_pick_set && g_chip == NC_R_PICK && g_pick_due == want, "확인 sets tomorrow 15:45 on the chip");
    // the keys
    time_open();
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_DOWN, 0);
    PCHECK(g_pk_day == today + 8, "Down is a week later (from tomorrow 15:45)");
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_UP, 0);
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_UP, 0);
    PCHECK(g_pk_day == today, "Up a week, never before today");
    ym = g_pk_ym;
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_NEXT, 0);
    PCHECK(g_pk_ym == ym + 1, "PgDn is the next month");
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_TAB, 0);
    PCHECK(g_pk_step == 1, "Tab: the hours");
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_UP, 0);
    PCHECK(g_pk_min / 60 == 16, "Up: an hour later");
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_TAB, 0);
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_UP, 0);
    PCHECK(g_pk_min == 16 * 60 + 50, "Up on the minutes: the next five");
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_ESCAPE, 0);
    PCHECK(!g_time_open && g_win, "Esc closes the sheet, not the panel");
    // typed
    time_open();
    SetWindowTextW(g_ed_time, L"30분 뒤");
    {
        long long due = local_utc_ms() + 30 * 60000LL, tz = tz_ms_at(due);
        PCHECK(g_pk_day == nc_local_day(due, tz) && g_pk_min == nc_local_minute(due, tz), "a typed 30분 뒤 moves the sheet");
    }
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_RETURN, 0);
    PCHECK(!g_time_open && g_pick_kind == NC_TIME_AFTER && g_pick_val == 30, "Enter keeps 30분 뒤 as before");
    // a typed time after a picked day is on that day
    time_open();
    pk_set_day(today + 3);
    g_pk_day_set = TRUE;
    SetWindowTextW(g_ed_time, L"7:05");
    SendMessageW(g_ed_time, WM_KEYDOWN, VK_RETURN, 0);
    PCHECK(g_pick_due == nc_day_minute_ms(today + 3, 7 * 60 + 5, tz_ms_at(local_utc_ms())), "7:05 typed after a picked day is that day");
    // the calendar view
    g_chip = NC_R_NONE;
    g_pick_set = FALSE;
    chips_build();
    relayout();
    click_rect(L.cal_btn);
    PCHECK(g_cal_view && g_cal_day == today && g_chip == NC_R_NONE, "the calendar button opens today, the chip as it was");
    ym = g_cal_ym;
    click_rect(g_mo_view.next);
    PCHECK(g_cal_ym == ym + 1, "› shows the next month");
    click_rect(month_cell(&g_mo_view, g_mo_view.first + 4));
    PCHECK(g_cal_day == g_mo_view.first + 4 && g_chip == NC_R_PICK && g_pick_cal &&
           nc_local_minute(g_pick_due, tz_ms_at(g_pick_due)) == 9 * 60, "a later day: the chip is its 9:00");
    click_rect(L.cal_btn);
    PCHECK(!g_cal_view && g_chip == NC_R_NONE, "off again: the chip goes back");
    printf("picker check done\n");
}

// Notes of the longest length (NT_MEMO, 2026-12-08: no 200 cap): the field takes them whole, and a note and a queued add of
// that length come back whole from the file (Aimon.notes), so a long note written offline survives a restart.
static void long_text_check(void)
{
    static WCHAR big[NT_MEMO + 2], back[NT_MEMO + 2];
    static char big8[NT_MEMO * 3 + 8];
    static Note keep;
    int i, n;
    for (i = 0; i < NT_MEMO; ++i) big[i] = (WCHAR)(0xAC00 + (i * 7) % 11172);   // Hangul: three UTF-8 bytes each
    big[NT_MEMO] = 0;
    if ((int)SendMessageW(g_ed_text, EM_GETLIMITTEXT, 0, 0) != NT_MEMO) {
        printf("FAIL field: limit %d, not %d\n", (int)SendMessageW(g_ed_text, EM_GETLIMITTEXT, 0, 0), NT_MEMO);
        ++g_warn;
    }
    set_field_text(big);
    n = field_text(back, NT_MEMO + 2);
    if (n != NT_MEMO || wcscmp(back, big) != 0) { printf("FAIL field: %d characters back of %d\n", n, NT_MEMO); ++g_warn; }
    set_field_text(L"");
    EnterCriticalSection(&g_cs);
    ZeroMemory(&g_notes[0], sizeof(Note));
    ZeroMemory(&g_jobs[0], sizeof(Job));
    lstrcpynA(g_notes[0].id, "n0badcafe", sizeof(g_notes[0].id));
    lstrcpynW(g_notes[0].text, big, NT_MEMO + 1);
    g_jobs[0].op = JOB_ADD;
    lstrcpynA(g_jobs[0].req, "pcroundtrip00001", sizeof(g_jobs[0].req));
    lstrcpynA(g_jobs[0].id, "n0badcaff", sizeof(g_jobs[0].id));
    w_to_utf8(big, g_jobs[0].text, (int)sizeof(g_jobs[0].text));
    g_nnotes = 1;
    g_njobs = 1;
    g_loaded = TRUE;
    g_acct[0] = 0;
    keep = g_notes[0];
    lstrcpynA(big8, g_jobs[0].text, sizeof(big8));
    LeaveCriticalSection(&g_cs);
    notes_save();
    g_nnotes = g_njobs = 0;
    ZeroMemory(&g_notes[0], sizeof(Note));
    ZeroMemory(&g_jobs[0], sizeof(Job));
    notes_load();
    if (g_nnotes != 1 || wcscmp(g_notes[0].text, keep.text) != 0) {
        printf("FAIL file: the %d-character note did not come back whole\n", NT_MEMO);
        ++g_warn;
    } else if (g_njobs != 1 || strlen(big8) != (size_t)NT_MEMO * 3 || strcmp(g_jobs[0].text, big8) != 0) {
        printf("FAIL file: the queued add of it did not come back whole\n");
        ++g_warn;
    } else
        printf("long notes: the field takes %d characters; a note and a queued add of them come back from the file whole\n", NT_MEMO);
}

static int g_trace_off;   // 1 while a state draws one text over another on purpose (a note held in a drag)

static void save(const WCHAR *name)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    WCHAR path[MAX_PATH];
    RECT wr;
    HDC screen, dc;
    HBITMAP bmp, old;
    GpBitmap *image = NULL;
    char label[64];
    if (!g_win) return;
    relayout();
    pump(120);
    UpdateWindow(g_win);
    GetWindowRect(g_win, &wr);
    screen = GetDC(NULL);
    dc = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, wr.right - wr.left, wr.bottom - wr.top);
    old = (HBITMAP)SelectObject(dc, bmp);
    aimon_draw_trace(TRUE);
    PrintWindow(g_win, dc, 2 /* PW_RENDERFULLCONTENT */);
    SelectObject(dc, old);
    if (GdipCreateBitmapFromHBITMAP(bmp, NULL, &image) == Ok) {
        _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", g_folder, name);
        path[MAX_PATH - 1] = 0;
        GdipSaveImageToFile((GpImage *)image, path, &png, NULL);
        GdipDisposeImage((GpImage *)image);
    }
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    WideCharToMultiByte(CP_ACP, 0, name, -1, label, sizeof(label), NULL, NULL);
    {   // every text drawn: none of ours wider or taller than its box, no two that meet
        char why[2048];
        int bad = aimon_draw_trace_problems(why, sizeof(why));
        aimon_draw_trace(FALSE);
        if (bad && !g_trace_off) { printf("WARN %s: %d text problem(s)\n%s", label, bad, why); g_warn += bad; }
    }
    measure(label);
}

static void run_set(const char *tag, void (*pal)(SecretaryPalette *), int theme, UINT dpi)
{
    WCHAR n[80];
#define NAME(s) (_snwprintf(n, 80, L"%hs-%hs", tag, s), n)
    // the list, as it opens (the list shows first, no caret in the field)
    reset_data(FALSE);
    open_panel(pal, 0, theme, dpi);
    save(NAME("loading"));
    feed(9);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    save(NAME("list"));
    g_scroll = L.scroll_max / 2;
    relayout();
    save(NAME("list-scrolled"));
    g_scroll = L.scroll_max;
    relayout();
    save(NAME("list-bottom"));
    g_scroll = 0;
    g_hover.k = H_ROW; g_hover.i = 2;
    relayout();
    save(NAME("hover-row"));
    g_hover.k = H_TRASH; g_hover.i = 2;
    relayout();
    save(NAME("hover-trash"));
    g_hover.k = H_CHECK; g_hover.i = 1;
    relayout();
    save(NAME("hover-check"));
    g_hover.k = H_NONE;
    g_zone = Z_LIST; g_frow = 1; g_key_nav = TRUE;
    relayout();
    save(NAME("focus-row"));
    g_zone = Z_CHIPS; g_fchip = 2;
    relayout();
    save(NAME("focus-chip"));
    g_zone = Z_NONE; g_key_nav = FALSE;
    // a drag: the second note held between the fourth and the fifth, the others moved aside
    {
        int k;
        RECT r1 = row_rect(1), r4 = row_rect(4);
        g_mv_grab = S(20);
        mv_start(1, r1.top + S(20));
        g_mv_y = r4.top + S(10);
        for (k = 0; k < 60; ++k) anim_tick();
        g_trace_off = 1;   // the held note is drawn over the ones it passes
        save(NAME("drag"));
        g_trace_off = 0;
        mv_drop(FALSE);
        for (k = 0; k < 60; ++k) anim_tick();
    }
    // 메모장: its list (no circles, no times), an edit (메모장 has no chips), a long text being written
    tab_switch(1);
    save(NAME("memo-list"));
    start_edit(row_index("n0000102"));
    save(NAME("memo-edit"));
    stop_edit();
    set_field_text(L"회의록 요약\n1. 다음 분기 목표\n2. 담당자 정하기\n3. 예산 검토\n4. 일정표 공유\n5. 다음 회의 날짜\n6. 참석자 연락\n7. 회의실 예약\n8. 마무리");
    relayout();
    save(NAME("memo-composer"));
    set_field_text(L"");
    tab_switch(0);
    // typing: a long text over three lines and the 30 min chip
    set_field_text(L"내일 회의 자료를 정리해서 팀에 공유하기\n발표 순서도 정하고 질문 예상 답변까지 써 두기\n끝나면 알려 주기");
    g_chip = NC_R_30;
    chips_build();
    relayout();
    save(NAME("composer-text"));
    set_field_text(L"");
    g_chip = NC_R_NONE;
    // edit mode on the tomorrow note (its own time is the first chip)
    start_edit(row_index("n0000003"));
    save(NAME("edit"));
    stop_edit();
    // a note being saved (its job is queued, the worker is not running)
    set_field_text(L"치과 예약 확인하기");
    g_chip = NC_R_MORNING;
    do_send();
    save(NAME("pending"));
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    LeaveCriticalSection(&g_cs);
    rows_rebuild();
    // the undo bar after a delete
    do_delete(g_row[2].id);
    save(NAME("undo"));
    do_undo();
    // 시간 선택: the sheet's month, the dial's hours and minutes, a past time refused, a bad entry, then a typed time
    time_open();
    save(NAME("time-field"));
    g_pk_step = 1;
    g_pk_min = 15 * 60 + 30;
    relayout();
    save(NAME("time-hours"));
    g_pk_step = 2;
    g_pk_min = 21 * 60 + 47;
    relayout();
    save(NAME("time-minutes"));
    pk_set_day(today_local());
    g_pk_min = 0;
    pk_confirm();
    save(NAME("time-past"));
    SetWindowTextW(g_ed_time, L"25:99");
    time_confirm(FALSE);
    save(NAME("time-bad"));
    SetWindowTextW(g_ed_time, L"15:30");
    time_confirm(FALSE);
    save(NAME("time-picked"));
    // 할 일's calendar view: today, then tomorrow (a new to-do goes in at its 9:00)
    cal_toggle();
    save(NAME("cal-today"));
    cal_pick_day(today_local() + 1);
    save(NAME("cal-tomorrow"));
    cal_pick_day(today_local() + 5);
    save(NAME("cal-empty"));
    cal_toggle();
    set_field_text(L"할 일");
    set_problem(L"메모가 가득 찼어요. 하나를 지우고 다시 시도해 주세요");
    relayout();
    save(NAME("error"));
    set_problem(NULL);
    set_field_text(L"");
    // the empty lists
    reset_data(TRUE);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    save(NAME("empty"));
    tab_switch(1);
    save(NAME("memo-empty"));
    tab_switch(0);
#undef NAME
}


// Keyboard and draft behaviour of the real panel (the composer's field and the list): Tab from the field selects the notes, Tab
// and Shift+Tab move through them, Enter edits, Esc comes back; what is typed is kept in the file and comes back.
static int g_kfail;

static void expect(const char *what, BOOL ok)
{
    if (!ok) { printf("FAIL %s\n", what); ++g_kfail; }
}

static void shift_state(BOOL on)
{
    BYTE k[256];
    GetKeyboardState(k);
    k[VK_SHIFT] = k[VK_LSHIFT] = on ? 0x80 : 0;
    SetKeyboardState(k);
}

static void field_key(WPARAM vk, BOOL shift)
{
    shift_state(shift);
    SendMessageW(g_ed_text, WM_KEYDOWN, vk, 0);
    shift_state(FALSE);
}

static void panel_press(WPARAM vk, BOOL shift)
{
    shift_state(shift);
    SendMessageW(g_win, WM_KEYDOWN, vk, 0);
    shift_state(FALSE);
}

static BOOL file_has(const char *needle)
{
    WCHAR file[APP_PATH_MAX];
    HANDLE f;
    static char buf[1 << 16];
    DWORD got = 0;
    BOOL has;
    if (!notes_path(file, APP_PATH_MAX)) return FALSE;
    f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile(f, buf, sizeof(buf) - 1, &got, NULL);
    CloseHandle(f);
    buf[got] = 0;
    has = strstr(buf, needle) != NULL;
    return has;
}

static void keys_check(void)
{
    WCHAR cur[NT_MEMO + 2];
    reset_data(FALSE);
    feed(9);
    g_draft[0] = 0;
    g_edraft[0] = 0;
    g_edraft_id[0] = 0;
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    expect("starts in the field", g_zone == Z_NONE);
    // Tab from the field: the first note, visibly (the focus ring is drawn for Z_LIST)
    field_key(VK_TAB, FALSE);
    expect("Tab from the field selects the first note", g_zone == Z_LIST && g_frow == 0);
    expect("no tab character typed", GetWindowTextLengthW(g_ed_text) == 0);
    panel_press(VK_TAB, FALSE);
    expect("Tab in the list: the next note", g_zone == Z_LIST && g_frow == 1);
    panel_press(VK_TAB, TRUE);
    expect("Shift+Tab in the list: the previous note", g_zone == Z_LIST && g_frow == 0);
    panel_press(VK_TAB, TRUE);
    expect("Shift+Tab at the first note: the field", g_zone == Z_NONE && GetFocus() == g_ed_text);
    field_key(VK_TAB, FALSE);
    focus_row(g_nrow - 1, TRUE);
    panel_press(VK_TAB, FALSE);
    expect("Tab at the last note: the time chips", g_zone == Z_CHIPS);
    panel_press(VK_TAB, FALSE);
    expect("Tab in the chips: the field", g_zone == Z_NONE && GetFocus() == g_ed_text);
    field_key(VK_TAB, TRUE);
    expect("Shift+Tab from the field: the last note", g_zone == Z_LIST && g_frow == g_nrow - 1);
    focus_chips(0);
    panel_press(VK_TAB, TRUE);
    expect("Shift+Tab in the chips: the last note", g_zone == Z_LIST && g_frow == g_nrow - 1);
    focus_field();
    // Enter edits the note in focus; Esc leaves the edit, Esc again the list
    field_key(VK_TAB, FALSE);
    panel_press(VK_RETURN, FALSE);
    expect("Enter edits the selected note", g_editing && g_zone == Z_NONE);
    panel_press(VK_ESCAPE, FALSE);
    expect("Esc in the edit leaves it", !g_editing);
    field_key(VK_TAB, FALSE);
    panel_press(VK_ESCAPE, FALSE);
    expect("Esc in the list returns to the field", g_zone == Z_NONE && GetFocus() == g_ed_text);
    // An IME's Tab arrives as VK_PROCESSKEY: the field keeps it
    field_key(VK_PROCESSKEY, FALSE);
    expect("a Tab inside an IME composition stays in the field", g_zone == Z_NONE);
    // No notes: Tab goes to the chips, not into an empty list
    reset_data(TRUE);
    rows_rebuild();
    relayout();
    focus_field();
    field_key(VK_TAB, FALSE);
    expect("Tab with an empty list: the chips", g_zone == Z_CHIPS);
    focus_field();

    // Draft: written 500 ms after the last keystroke, gone when the field is emptied
    reset_data(FALSE);
    feed(9);
    set_field_text(L"draft on");
    SendMessageW(g_ed_text, EM_SETSEL, 9, 9);
    SendMessageW(g_ed_text, WM_CHAR, L'e', 0);   // typed: EN_CHANGE
    pump(200);
    expect("not written before the pause", !file_has("draft "));
    pump(600);
    expect("written after the pause", file_has("draft 6472616674206f6e65"));
    set_field_text(L"");
    pump(700);
    expect("an empty field leaves no draft", !file_has("draft "));
    // the account's draft (typed on another device): into an empty field, never over what is typed here, cleared when it was sent
    g_synced[0] = 0;
    g_push_pending = FALSE;
    g_rdraft_known = TRUE;
    lstrcpynW(g_rdraft, L"from the phone", NT_MEMO + 2);
    draft_pull();
    field_text(cur, NT_MEMO + 2);
    expect("sync: the account's draft fills an empty field", wcscmp(cur, L"from the phone") == 0 && wcscmp(g_synced, L"from the phone") == 0);
    lstrcpynW(g_rdraft, L"from the phone, more", NT_MEMO + 2);
    draft_pull();
    field_text(cur, NT_MEMO + 2);
    expect("sync: a newer draft replaces the one it showed", wcscmp(cur, L"from the phone, more") == 0);
    set_field_text(L"from the phone, more, and mine");
    lstrcpynW(g_rdraft, L"someone else again", NT_MEMO + 2);
    draft_pull();
    field_text(cur, NT_MEMO + 2);
    expect("sync: what was typed here stays", wcscmp(cur, L"from the phone, more, and mine") == 0);
    draft_commit();
    expect("sync: and goes up with the next pause", g_push_pending && wcscmp(g_push_text, L"from the phone, more, and mine") == 0);
    g_push_pending = FALSE;
    set_field_text(L"mine");
    lstrcpynW(g_synced, L"mine", NT_MEMO + 2);
    g_rdraft[0] = 0;
    draft_pull();
    field_text(cur, NT_MEMO + 2);
    expect("sync: a draft cleared elsewhere (sent) clears the field that still holds it", cur[0] == 0);
    g_rdraft_known = FALSE;
    lstrcpynW(g_rdraft, L"ignored", NT_MEMO + 2);
    draft_pull();
    field_text(cur, NT_MEMO + 2);
    expect("sync: an old server (no draft field) changes nothing", cur[0] == 0);
    set_field_text(L"saved sync state");
    lstrcpynW(g_synced, L"saved sync state", NT_MEMO + 2);
    notes_save();
    expect("sync: the file keeps what was synced", file_has("dsync "));
    set_field_text(L"");
    g_synced[0] = 0;
    g_push_pending = FALSE;
    pump(700);
    // an unsent edit survives closing the panel
    set_field_text(L"later");
    start_edit(row_index("n0000003"));
    set_field_text(L"치과 예약 확인하기");
    g_closing = TRUE;
    DestroyWindow(g_win);
    expect("closing keeps the new note put aside", wcscmp(g_draft, L"later") == 0);
    expect("closing keeps the edit", strcmp(g_edraft_id, "n0000003") == 0 && wcscmp(g_edraft, L"치과 예약 확인하기") == 0);
    expect("the file has both", file_has("draft ") && file_has("edraft n0000003 "));
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    field_text(cur, NT_MEMO + 2);
    expect("the edit comes back", g_editing && wcscmp(cur, L"치과 예약 확인하기") == 0);
    panel_press(VK_ESCAPE, FALSE);
    field_text(cur, NT_MEMO + 2);
    expect("cancelling it brings back the note put aside", !g_editing && wcscmp(cur, L"later") == 0);
    pump(700);
    expect("a cancelled edit leaves no edit draft", !file_has("edraft "));
    set_field_text(L"");
    pump(700);
    // the draft in the server's answer
    g_rdraft_known = FALSE;
    g_rdraft[0] = 0;
    read_view("{\"now\":1,\"seq\":1,\"items\":[]}", FALSE);
    expect("answer: an old server's view has no draft", !g_rdraft_known);
    read_view("{\"now\":1,\"seq\":1,\"items\":[],\"draft\":{\"k\":1,\"text\":\"hi\\nthere \\u00e9\",\"at\":5,\"by\":\"web\"}}", FALSE);
    expect("answer: a draft is read, line breaks and all", g_rdraft_known && wcscmp(g_rdraft, L"hi\nthere \u00e9") == 0);
    read_view("{\"now\":1,\"seq\":1,\"items\":[],\"draft\":null}", FALSE);
    expect("answer: draft null is no draft", g_rdraft_known && g_rdraft[0] == 0);
    printf("%d key and draft checks failed\n", g_kfail);
}

// Leaving an edit saves it (another note, its row again, a tab, 보관함); an emptied or too long one does not, and Esc / 취소 drop it.
static BOOL row_says(const char *id, const WCHAR *text) { int i = row_index(id); return i >= 0 && wcscmp(g_row[i].text, text) == 0; }

static void leave_check(void)
{
    char a[16], b[16];
    WCHAR was[NT_MEMO + 2], cur[NT_MEMO + 2], longer[NT_MEMO + 2];
    int i, jobs, fail = g_kfail;
    RECT r;
    reset_data(FALSE);
    feed(9);
    g_draft[0] = 0;
    g_edraft[0] = 0;
    g_edraft_id[0] = 0;
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    snprintf(a, sizeof(a), "%s", g_row[0].id);
    snprintf(b, sizeof(b), "%s", g_row[1].id);
    set_field_text(L"a new one, not sent");
    start_edit(row_index(a));
    set_field_text(L"saved by leaving");
    start_edit(row_index(b));
    expect("leave: another note saves the first", row_says(a, L"saved by leaving"));
    expect("leave: and opens that one", g_editing && strcmp(g_edit_id, b) == 0);
    set_field_text(L"saved by its own row");
    start_edit(row_index(b));
    field_text(cur, NT_MEMO + 2);
    expect("leave: its row again saves and closes", !g_editing && row_says(b, L"saved by its own row"));
    expect("leave: the new note comes back to the field", wcscmp(cur, L"a new one, not sent") == 0);
    set_field_text(L"");
    start_edit(row_index(a));
    set_field_text(L"saved by the tab");
    tab_switch(1);
    expect("leave: a tab saves", !g_editing && cur_tab() == 1);
    tab_switch(0);
    expect("leave: and the text is there", row_says(a, L"saved by the tab"));
    jobs = g_njobs;
    lstrcpynW(was, g_row[row_index(a)].text, NT_MEMO + 2);
    start_edit(row_index(a));
    set_field_text(L"");
    start_edit(row_index(b));
    expect("leave: an emptied note is not saved", g_njobs == jobs && row_says(a, was));
    stop_edit();
    start_edit(row_index(a));
    set_field_text(L"dropped");
    panel_press(VK_ESCAPE, FALSE);
    expect("leave: Esc drops the change", !g_editing && g_njobs == jobs && row_says(a, was));
    for (i = 0; i < NT_TEXT + 1; ++i) longer[i] = L'x';
    longer[i] = 0;
    start_edit(row_index(a));
    SendMessageW(g_ed_text, EM_SETLIMITTEXT, NT_MEMO, 0);
    set_field_text(longer);
    start_edit(row_index(b));
    expect("leave: a too long note stays open", g_editing && strcmp(g_edit_id, a) == 0 && g_njobs == jobs && g_problem[0]);
    tab_switch(1);
    expect("leave: and keeps its tab", cur_tab() == 0 && g_editing);
    stop_edit();
    // the edited row stays in view above the composer
    g_scroll = 0;
    relayout();
    for (i = g_nrow - 1; i > 0 && !g_row[i].id[0]; --i) {}
    start_edit(i);
    r = row_rect(row_index(g_edit_id));
    expect("leave: the edited row is in view", r.top >= L.list_t && r.bottom <= L.list_b);
    stop_edit();
    set_field_text(L"");
    pump(700);
    printf("%d leave checks failed\n", g_kfail - fail);
}

// The 달력 tab (aimon_cal.c) with [modules] note_cal on: the pane over the body in light and dark, the tabs' keys, and back to 할 일.
// The 달력 pane with a day of events: a canned list is read as if the worker had brought it (cal_pane_feed). The picture goes through the
// layout check in save().
static void cal_states(const WCHAR *tag)
{
    long long today = today_local(), now = local_utc_ms();
    char day[16], buf[1600];
    int y, m, d;
    WCHAR nm[64];
    nc_civil(today, &y, &m, &d);
    _snprintf(day, sizeof(day), "%04d-%02d-%02d", y, m, d);
    _snprintf(buf, sizeof(buf),
              "{\"items\":[{\"id\":\"e1\",\"title\":\"Team standup with the whole group\",\"day\":\"%s\",\"t\":\"09:30\",\"mins\":30},"
              "{\"id\":\"e2\",\"title\":\"Dentist\",\"day\":\"%s\",\"t\":\"14:00\",\"mins\":60},"
              "{\"id\":\"e3\",\"title\":\"Mina's birthday\",\"day\":\"%s\"}],"
              "\"notes\":{},\"tz\":\"Asia/Seoul\",\"now\":%lld}",
              day, day, day, now);
    buf[sizeof(buf) - 1] = 0;
    cal_pane_feed(g_cal_pane, buf);
    pump(80);
    _snwprintf(nm, 64, L"cal-%ls-day", tag);
    nm[63] = 0;
    save(nm);
    cal_pane_feed(g_cal_pane, NULL);
}

// The 달력 editor: 저장 is on the pane however long the editor is; leaving it saves, a save that is refused stays.
static void spot_click(int what, int n, int *fail)
{
    POINT pt = {0, 0};
    if (!cal_pane_spot(g_cal_pane, what, n, &pt)) { printf("cal: spot %d/%d is not on the pane\n", what, n); ++*fail; return; }
    SendMessageW(g_cal_pane, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
    SendMessageW(g_cal_pane, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    pump(50);
}

static BOOL CALLBACK find_field(HWND w, LPARAM lp)
{
    WCHAR t[64];
    HWND *out = (HWND *)lp;
    GetWindowTextW(w, t, 64);
    if (wcscmp(t, L"09:30") != 0) return TRUE;
    *out = w;
    return FALSE;
}

static void cal_edit_check(int *fail)
{
    long long today = today_local();
    char day[16], buf[800];
    int y, m, d;
    POINT pt;
    HWND time = NULL;
    nc_civil(today, &y, &m, &d);
    _snprintf(day, sizeof(day), "%04d-%02d-%02d", y, m, d);
    _snprintf(buf, sizeof(buf), "{\"items\":[{\"id\":\"e1\",\"title\":\"Standup\",\"day\":\"%s\",\"t\":\"09:30\",\"mins\":30},"
              "{\"id\":\"e2\",\"title\":\"Dentist\",\"day\":\"%s\",\"t\":\"14:00\",\"mins\":60}],\"notes\":{},\"tz\":\"Asia/Seoul\"}", day, day);
    buf[sizeof(buf) - 1] = 0;
    cal_pane_feed(g_cal_pane, buf);
    pump(80);
    spot_click(CAL_SPOT_ROW, 0, fail);
    if (!cal_pane_editing(g_cal_pane)) { printf("cal: a row click did not open its editor\n"); ++*fail; return; }
    if (!cal_pane_spot(g_cal_pane, CAL_SPOT_SAVE, 0, &pt)) { printf("cal: 저장 is not on the pane\n"); ++*fail; }
    save(L"cal-editor");
    spot_click(CAL_SPOT_ROW, 0, fail);
    if (cal_pane_editing(g_cal_pane)) { printf("cal: its own row did not close an unchanged editor\n"); ++*fail; }
    spot_click(CAL_SPOT_ROW, 0, fail);
    EnumChildWindows(g_cal_pane, find_field, (LPARAM)&time);
    if (!time) { printf("cal: no time field\n"); ++*fail; return; }
    SetWindowTextW(time, L"99:99");
    spot_click(CAL_SPOT_NEXT, 0, fail);
    if (!cal_pane_editing(g_cal_pane)) { printf("cal: another month dropped a wrong time\n"); ++*fail; }
    tab_switch(0);
    if (!g_cal_tab || !cal_pane_editing(g_cal_pane)) { printf("cal: another tab dropped a wrong time\n"); ++*fail; }
    save(L"cal-editor-refused");
    SetWindowTextW(time, L"09:30");
    tab_switch(0);
    if (g_cal_tab) { printf("cal: an unchanged editor held the tab\n"); ++*fail; }
    tab_switch(2);
    pump(100);
    cal_pane_feed(g_cal_pane, NULL);
}

// No network here: the pane shows its "loading" / offline state and the timed to-dos fed from the list.
static void cal_tab_check(void)
{
    int fail = 0;
    g_cfg.module_note_cal = 1;
    reset_data(FALSE);
    feed(9);
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    if (!g_cal_pane || tab_count() != 3) { printf("cal: no pane / tab count %d\n", tab_count()); ++fail; }
    tab_step(1);   // 할 일 -> 메모장
    tab_step(1);   // -> 달력
    pump(300);
    if (!g_cal_tab || cur_tab() != 2 || g_tab_saved != 2) { printf("cal: Ctrl+Tab did not reach the 달력 tab\n"); ++fail; }
    if (g_cal_pane && !(GetWindowLongW(g_cal_pane, GWL_STYLE) & WS_VISIBLE)) { printf("cal: pane not shown\n"); ++fail; }
    if (IsWindowVisible(g_ed_text)) { printf("cal: the field is still shown\n"); ++fail; }
    save(L"cal-light");
    cal_states(L"light");
    cal_edit_check(&fail);
    tab_step(1);   // -> 할 일 again
    if (g_cal_tab || cur_tab() != 0 || !IsWindowVisible(g_ed_text)) { printf("cal: back to 할 일 failed\n"); ++fail; }
    tab_switch(2);
    pump(100);
    DestroyWindow(g_win);
    pump(50);
    open_panel(pal_dark, 0, 0, 144);   // the tab it closed on (달력) comes back
    pump(300);
    if (!g_cal_tab) { printf("cal: the last tab was not kept\n"); ++fail; }
    save(L"cal-dark-150dpi");
    cal_states(L"dark150");
    open_panel(pal_dark, 2, 0, 192);   // 200 % and text size 130 %
    pump(300);
    if (g_cal_tab) { cal_states(L"dark200-130"); }
    else { printf("cal: the 200 %% panel did not open on the 달력 tab\n"); ++fail; }
    g_cfg.module_note_cal = 0;
    notes_config_changed();
    if (g_cal_tab || g_cal_pane) { printf("cal: module off left the tab on\n"); ++fail; }
    tab_switch(0);
    printf("%d cal tab checks failed\n", fail);
    g_warn += fail;
}

// ---------------------------------------------------------------------------
// The Keep-like parts (memo.md part A): pinned, coloured, checklist and labelled notes, a note's menu, the 보관함, driven as a user would.

static int g_kfail2;
#define KCHECK(c, what) do { if (!(c)) { printf("keep: %s\n", what); ++g_kfail2; } } while (0)

static void keep_feed(void)
{
    static const struct { const char *text; int k, pin, c, done; } n[] = {
        {"여권 사진 찍기", 0, 1, 0, 0},
        {"세금 신고 서류 모으기", 0, 1, 3, 0},
        {"우유 사기", 0, 0, 0, 0},
        {"주말 청소\n[ ] 욕실\n[x] 침대 시트 갈기\n[ ] 베란다 정리\n[x] 쓰레기 버리기\n#집안일", 0, 0, 4, 0},
        {"치과 예약 전화하기 #병원", 0, 0, 0, 0},
        {"책 반납", 0, 0, 7, 1},
        {"여행 준비물\n[ ] 여권\n[ ] 충전기\n[x] 우산\n#여행 #체크리스트", 1, 1, 1, 0},
        {"와이파이 비밀번호는 공유기 아래 스티커에 있음", 1, 0, 0, 0},
        {"읽을 책: 사피엔스\n#독서", 1, 0, 9, 0},
    };
    AimonBuf json = {0};
    long long now = local_utc_ms();
    int i;
    aimon_buf_str(&json, "{\"now\":");
    put_ll(&json, now);
    aimon_buf_str(&json, ",\"seq\":3,\"max\":50,\"feat\":2,\"arc\":3,\"items\":[");
    for (i = 0; i < (int)(sizeof(n) / sizeof(n[0])); ++i) {
        char id[16];
        snprintf(id, sizeof(id), "n%07d", 201 + i);
        aimon_buf_str(&json, i ? ",{\"id\":" : "{\"id\":");
        aimon_buf_json(&json, id);
        aimon_buf_str(&json, ",\"text\":");
        aimon_buf_json(&json, n[i].text);
        aimon_buf_str(&json, ",\"due\":0,\"done\":");
        put_ll(&json, n[i].done ? now - 60000 : 0LL);
        aimon_buf_str(&json, ",\"seen\":0,\"k\":");
        put_ll(&json, n[i].k);
        aimon_buf_str(&json, ",\"ord\":");
        put_ll(&json, i + 1);
        aimon_buf_str(&json, ",\"pin\":");
        put_ll(&json, n[i].pin);
        aimon_buf_str(&json, ",\"c\":");
        put_ll(&json, n[i].c);
        aimon_buf_str(&json, "}");
    }
    aimon_buf_str(&json, "]}");
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    LeaveCriticalSection(&g_cs);
    read_view(json.p, FALSE);
    free(json.p);
}

// The 보관함 as the server would have answered: three notes, one coloured.
static void keep_arc_load(void)
{
    EnterCriticalSection(&g_cs);
    free(g_arc);
    g_arc = (Note *)calloc(3, sizeof(Note));
    if (g_arc) {
        snprintf(g_arc[0].id, sizeof(g_arc[0].id), "a0000001");
        wcscpy(g_arc[0].text, L"작년 여행 사진 정리하기");
        snprintf(g_arc[1].id, sizeof(g_arc[1].id), "a0000002");
        wcscpy(g_arc[1].text, L"이사 체크리스트\n[x] 전입신고\n[x] 인터넷 이전\n[ ] 우편물 주소 변경");
        g_arc[1].c = 6;
        snprintf(g_arc[2].id, sizeof(g_arc[2].id), "a0000003");
        wcscpy(g_arc[2].text, L"예전 와이파이 비밀번호");
        g_arc[2].k = 1;
        g_arc_n = 3;
    }
    g_arc_state = NT_ARC_LOADED;
    LeaveCriticalSection(&g_cs);
}

static void keep_open(void (*pal)(SecretaryPalette *), int tsize, int theme, UINT dpi)
{
    reset_data(FALSE);
    keep_feed();
    open_panel(pal, tsize, theme, dpi);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
}

static int lab_find(const WCHAR *w);

static void keep_states(const char *tag, void (*pal)(SecretaryPalette *), int tsize, int theme, UINT dpi)
{
    WCHAR n[80];
    int i;
#define KNAME(s) (_snwprintf(n, 80, L"keep-%hs-%hs", tag, s), n)
    keep_open(pal, tsize, theme, dpi);
    save(KNAME("list"));
    g_hover.k = H_ROW; g_hover.i = 3;
    relayout();
    save(KNAME("hover-coloured"));
    g_hover.k = H_BOX; g_hover.i = 3 * 1024 + 1;   // the pointer on the second line's box
    relayout();
    save(KNAME("box-hover"));
    g_hover.k = H_NONE;
    lab_pick(lab_find(L"집안일"));   // the label's chip picked: only its notes
    save(KNAME("label"));
    lab_pick(0);
    g_hover.k = H_LAB; g_hover.i = 2;
    relayout();
    save(KNAME("label-hover"));
    g_hover.k = H_NONE;
    set_field_text(L"[ ] 우유\n[x] 계란");
    relayout();
    save(KNAME("composer-check"));
    set_field_text(L"");
    ensure_visible(row_index("n0000204"));
    relayout();
    save(KNAME("checklist"));
    g_scroll = L.scroll_max;
    relayout();
    save(KNAME("scrolled-end"));
    g_scroll = 0;
    relayout();
    g_hover.k = H_MORE; g_hover.i = 0;
    relayout();
    save(KNAME("hover-more"));
    g_hover.k = H_COPY; g_hover.i = 2;
    relayout();
    save(KNAME("hover-copy"));
    snprintf(g_copied, sizeof(g_copied), "%s", g_row[2].id);   // as after a copy (the clipboard itself: copy_check)
    lstrcpynW(g_info, TX(T_NT_COPIED), 96);
    relayout();
    save(KNAME("copied"));
    g_copied[0] = g_info[0] = 0;
    g_hover.k = H_NONE;
    // the menu of the coloured checklist note, then the pointer on a swatch, then the keyboard
    i = row_index("n0000204");
    menu_open(i, FALSE);
    relayout();
    save(KNAME("menu"));
    g_hover.k = H_MENU_SW; g_hover.i = 5;
    relayout();
    save(KNAME("menu-swatch"));
    g_hover.k = H_MENU_IT; g_hover.i = 1;
    relayout();
    save(KNAME("menu-item"));
    g_hover.k = H_NONE;
    menu_close();
    g_zone = Z_LIST; g_frow = 1; g_key_nav = TRUE;
    menu_open(1, TRUE);
    relayout();
    save(KNAME("menu-keys"));
    menu_close();
    g_zone = Z_NONE; g_key_nav = FALSE;
    // a note archived: the bar offers to take it back; the text sent to Keep
    do_archive("n0000203");
    save(KNAME("archived"));
    do_undo();
    bar_clear();
    lstrcpynW(g_info, TX(T_NT_KEEP_COPIED), 96);
    relayout();
    save(KNAME("keep-info"));
    bar_clear();
    // 메모장 and its pinned note
    tab_switch(1);
    save(KNAME("memo"));
    menu_open(row_index("n0000207"), FALSE);
    save(KNAME("memo-menu"));
    menu_close();
    tab_switch(0);
    // the 보관함: loading, loaded, its menu, empty, failed
    g_arc_view = TRUE;
    g_arc_state = NT_ARC_LOADING;
    g_scroll = 0;
    rows_rebuild();
    relayout();
    save(KNAME("arc-loading"));
    keep_arc_load();
    rows_rebuild();
    relayout();
    save(KNAME("arc"));
    menu_open(1, FALSE);
    save(KNAME("arc-menu"));
    menu_close();
    EnterCriticalSection(&g_cs);
    free(g_arc);
    g_arc = NULL;
    g_arc_n = 0;
    g_arc_state = NT_ARC_FAILED;
    LeaveCriticalSection(&g_cs);
    rows_rebuild();
    relayout();
    save(KNAME("arc-failed"));
    keep_arc_load();
    g_arc_n = 0;
    rows_rebuild();
    relayout();
    save(KNAME("arc-empty"));
    g_arc_view = FALSE;
    notes_arc_close();
    rows_rebuild();
    relayout();
#undef KNAME
}

static int pin_index(const char *id)
{
    int i = row_index(id);
    return i;
}

static int lab_find(const WCHAR *w)
{
    int k;
    for (k = 0; k < g_labs.n; ++k) if (_wcsicmp(g_labs.w[k], w) == 0) return k + 1;
    return 0;
}

static BOOL field_is(const WCHAR *want)
{
    WCHAR lf[200];
    int a, b;
    field_lf(lf, 200, &a, &b);
    return wcscmp(lf, want) == 0;
}

// Clicks and keys through the real handlers: the menu, pin, colour, 보관, undo, 보관함, and an older server seeing none of it.
static void keep_check(void)
{
    int i, before;
    reset_data(FALSE);
    keep_feed();
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    tab_switch(0);
    KCHECK(notes_feat2(), "the feed says feat 2");
    KCHECK(g_pin_n == 2, "two pinned notes lead the list");
    KCHECK(row_head(0) == T_NT_PINNED && row_head(2) == T_NT_OTHERS, "the headings over the pinned and the others");
    // a click on the button of a row opens its menu (the row hovered first), a click outside closes it
    i = row_index("n0000203");
    g_hover.k = H_ROW; g_hover.i = i;
    click_rect(row_trash(i));
    KCHECK(g_menu_on && strcmp(g_menu_id, "n0000203") == 0, "the button opens the menu");
    KCHECK(M.colors && M.nit == 5 && M.act[2] == MA_COPY, "the menu has twelve swatches and pin, 보관, 복사, Keep, delete");
    {
        RECT out = R(5, L.head_h + 2, 9, L.head_h + 6);
        click_rect(out);
        KCHECK(!g_menu_on, "a click outside closes the menu");
    }
    // pin: the note goes last among the pinned
    i = row_index("n0000203");
    g_hover.k = H_ROW; g_hover.i = i;
    click_rect(row_trash(i));
    click_rect(M.it[0]);
    KCHECK(!g_menu_on, "an item closes the menu");
    KCHECK(row_by_id("n0000203") && row_by_id("n0000203")->pin == 1, "pin sets the note's pin");
    KCHECK(g_pin_n == 3 && row_index("n0000203") == 2, "a pinned note goes last among the pinned");
    // unpin: the note goes first among the unpinned
    i = row_index("n0000203");
    g_hover.k = H_ROW; g_hover.i = i;
    click_rect(row_trash(i));
    click_rect(M.it[0]);
    KCHECK(row_by_id("n0000203")->pin == 0 && row_index("n0000203") == 2, "unpin: the note is first among the unpinned");
    KCHECK(g_pin_n == 2, "two pinned again");
    // colour
    i = row_index("n0000203");
    g_hover.k = H_ROW; g_hover.i = i;
    click_rect(row_trash(i));
    click_rect(M.sw[5]);
    KCHECK(!g_menu_on && row_by_id("n0000203")->c == 5, "a swatch sets the colour");
    // 보관 and its undo
    before = g_nrow;
    i = row_index("n0000203");
    g_hover.k = H_ROW; g_hover.i = i;
    click_rect(row_trash(i));
    click_rect(M.it[1]);
    KCHECK(g_nrow == before - 1 && row_index("n0000203") < 0, "보관 takes the note off the list");
    KCHECK(strcmp(g_arc_undo, "n0000203") == 0 && L.undo_on, "the bar offers the undo");
    click_rect(L.undo_btn);
    KCHECK(!g_arc_undo[0] && row_index("n0000203") >= 0, "the undo brings it back");
    // the keyboard: the menu key, Down to the items, Esc
    g_zone = Z_LIST; g_frow = 2; g_key_nav = TRUE;
    KCHECK(panel_key(VK_APPS) && g_menu_on, "the menu key opens the menu");
    panel_key(VK_DOWN);
    KCHECK(g_menu_f >= 0, "an arrow puts the focus in the menu");
    panel_key(VK_ESCAPE);
    KCHECK(!g_menu_on, "Esc closes the menu");
    g_zone = Z_NONE; g_key_nav = FALSE;
    // the checklist of 주말 청소 (4 boxes, 2 ticked): a click on a box ticks its line, the progress follows
    {
        ChkBox bx[CHK_MAX];
        int nb = 0, d, a, k;
        i = row_index("n0000204");
        ensure_visible(i);
        relayout();
        rich_walk(NULL, NULL, &g_row[i], i, row_text_x(), row_rect(i).top + S(13), row_text_w(), rich_lines(), 0, 0, 0, 0, bx, &nb, CHK_MAX);
        KCHECK(nb == 4 && bx[0].line == 1, "the checklist note shows its four boxes");
        nc_check_progress(g_row[i].text, &d, &a);
        KCHECK(d == 2 && a == 4, "two of four are ticked");
        if (nb == 4) {
            click_rect(bx[0].box);
            i = row_index("n0000204");
            nc_check_progress(g_row[i].text, &d, &a);
            KCHECK(d == 3 && a == 4 && wcsstr(g_row[i].text, L"[x] 욕실"), "a click on a box ticks its line");
            relayout();
            rich_walk(NULL, NULL, &g_row[i], i, row_text_x(), row_rect(i).top + S(13), row_text_w(), rich_lines(), 0, 0, 0, 0, bx, &nb, CHK_MAX);
            click_rect(bx[1].box);
            i = row_index("n0000204");
            nc_check_progress(g_row[i].text, &d, &a);
            KCHECK(d == 2 && a == 4, "and unticks a ticked one");
        }
        // the label chips: pick one, only its notes stay; again, all
        KCHECK(L.lab_on && L.nlab == g_labs.n + 1 && lab_find(L"집안일") > 0, "the labels of the list are chips");
        k = lab_find(L"병원");
        KCHECK(k > 0, "병원 is a label");
        lab_pick(k);
        KCHECK(g_nrow == 1 && wcsstr(g_row[0].text, L"치과"), "a label chip filters the list");
        click_rect(L.labc[0]);
        KCHECK(!g_lab[0] && g_nrow == 6, "모두 shows them all again");
        tab_switch(1);
        KCHECK(g_lab[0] == 0, "a tab switch clears the filter");
        tab_switch(0);
        // the composer: the button puts a box on the line, Enter goes on to the next, an empty one ends the list
        set_field_text(L"장보기");
        click_rect(L.chk);
        KCHECK(field_is(L"[ ] 장보기"), "the checklist button puts a box in front of the line");
        click_rect(L.chk);
        KCHECK(field_is(L"장보기"), "and takes it off again");
        set_field_text(L"[ ] 우유");
        KCHECK(check_enter() && field_is(L"[ ] 우유\n[ ] "), "Enter on a checklist line goes on to a next box");
        KCHECK(check_enter() && field_is(L"[ ] 우유\n"), "Enter on an empty box ends the list");
        set_field_text(L"그냥 글");
        KCHECK(!check_enter(), "Enter on another line sends as before");
        set_field_text(L"");
    }
    // the 보관함 button
    click_rect(L.arc_btn);
    KCHECK(g_arc_view, "the head's button opens the 보관함");
    keep_arc_load();
    rows_rebuild();
    relayout();
    KCHECK(g_nrow == 3, "the 보관함 shows what the server sent");
    g_hover.k = H_ROW; g_hover.i = 0;
    click_rect(row_trash(0));
    KCHECK(g_menu_on && !M.colors && M.act[0] == MA_RESTORE, "a 보관함 note's menu: 복원 first, no swatches");
    click_rect(M.it[0]);
    KCHECK(!g_menu_on, "복원 closes the menu");
    click_rect(L.arc_btn);
    KCHECK(!g_arc_view, "the button again leaves the 보관함");
    notes_arc_close();
    // an older server (feat 1): none of the new parts
    EnterCriticalSection(&g_cs);
    g_feat = 1;
    LeaveCriticalSection(&g_cs);
    rows_rebuild();
    relayout();
    KCHECK(!notes_feat2() && g_pin_n == 0 && L.arc_btn.right <= L.arc_btn.left, "feat 1: no headings, no 보관함 button");
    g_hover.k = H_ROW; g_hover.i = 2;
    click_rect(row_trash(2));
    KCHECK(!g_menu_on, "feat 1: the button is the bin, no menu");
    (void)pin_index;
    g_kfail2 += 0;
    printf("%d keep checks failed\n", g_kfail2);
    g_warn += g_kfail2;
}

static BOOL clip_is(const WCHAR *want)
{
    BOOL same = FALSE;
    HANDLE mem;
    if (!OpenClipboard(NULL)) return FALSE;
    mem = GetClipboardData(CF_UNICODETEXT);
    if (mem) {
        const WCHAR *p = (const WCHAR *)GlobalLock(mem);
        if (p) { same = wcscmp(p, want) == 0; GlobalUnlock(mem); }
    }
    CloseClipboard();
    return same;
}

// The whole program on a window station of its own: that has its own clipboard, so the user's is never touched.
static BOOL own_station(void)
{
    HWINSTA ws = CreateWindowStationW(NULL, 0, GENERIC_ALL, NULL);
    HDESK desk;
    if (!ws || !SetProcessWindowStation(ws)) return FALSE;
    desk = CreateDesktopW(L"notes", NULL, NULL, 0, GENERIC_ALL, NULL);
    return desk && SetThreadDesktop(desk);
}

// 복사 by its button, the menu and Ctrl+C: the note's whole text, a running 실행 취소 kept, an open edit left as it is.
static void copy_check(void)
{
    static const WCHAR sheets[] = L"주말 청소\r\n[ ] 욕실\r\n[x] 침대 시트 갈기\r\n[ ] 베란다 정리\r\n[x] 쓰레기 버리기\r\n#집안일";
    BYTE keys[256];
    int i;
    reset_data(FALSE);
    keep_feed();
    open_panel(pal_light, 0, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    tab_switch(0);
    i = row_index("n0000204");
    ensure_visible(i);
    relayout();
    KCHECK(row_copy(i).left >= row_text_r() && row_copy(i).right <= row_trash(i).left, "복사 is clear of the text and of the menu's button");
    g_hover.k = H_ROW; g_hover.i = i;
    click_rect(row_copy(i));
    KCHECK(clip_is(sheets), "the button copies every line, the checklist as it is stored");
    KCHECK(!g_editing && !g_menu_on, "the button opens neither the note nor its menu");
    KCHECK(strcmp(g_copied, "n0000204") == 0 && !g_copied_bad && wcscmp(g_info, TX(T_NT_COPIED)) == 0, "the check and the bar say it");
    pump(NP_COPY_MS - 500);
    KCHECK(g_copied[0], "the check stays for its moment");
    for (i = 0; g_copied[0] && i < 50; ++i) pump(100);   // a busy PC delivers the timer late
    KCHECK(!g_copied[0], "the check goes after its moment");
    // a delete that can still be taken back stays so
    do_delete("n0000203");
    do_copy("n0000202");
    KCHECK(clip_is(L"세금 신고 서류 모으기"), "a copy while the 실행 취소 bar shows");
    KCHECK(strcmp(g_deleting, "n0000203") == 0 && !g_info[0], "the 실행 취소 bar stays");
    do_undo();
    KCHECK(row_index("n0000203") >= 0, "and still brings the note back");
    // the menu
    menu_open(row_index("n0000205"), FALSE);
    relayout();
    for (i = 0; i < M.nit && M.act[i] != MA_COPY; ++i) ;
    KCHECK(i < M.nit, "the menu has 복사");
    if (i < M.nit) click_rect(M.it[i]);
    KCHECK(clip_is(L"치과 예약 전화하기 #병원"), "the menu's 복사");
    // Ctrl+C on a selected note
    g_zone = Z_LIST;
    g_frow = row_index("n0000201");
    GetKeyboardState(keys);
    keys[VK_CONTROL] = 0x80;
    SetKeyboardState(keys);
    panel_key('C');
    keys[VK_CONTROL] = 0;
    SetKeyboardState(keys);
    KCHECK(clip_is(L"여권 사진 찍기"), "Ctrl+C on a selected note");
    // the note being changed: what the field holds, and nothing is saved
    g_zone = Z_NONE;
    start_edit(row_index("n0000203"));
    set_field_text(L"귤 \U0001F34A\n그리고 우유");
    do_copy("n0000203");
    KCHECK(clip_is(L"귤 \U0001F34A\r\n그리고 우유"), "an open edit copies the field");
    KCHECK(g_editing && wcscmp(row_by_id("n0000203")->text, L"우유 사기") == 0, "and is neither closed nor saved");
    stop_edit();
    // the clipboard held by another program: it says so, and what was there stays
    {
        HWND other = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, g_hinst, NULL);
        BOOL held = OpenClipboard(other);
        do_copy("n0000201");
        KCHECK(held && g_copied_bad && wcscmp(g_info, TX(T_NT_COPY_FAIL)) == 0, "a refused copy says so");
        CloseClipboard();
        DestroyWindow(other);
        KCHECK(clip_is(L"귤 \U0001F34A\r\n그리고 우유"), "and the clipboard keeps what it had");
    }
}

int main(void)
{
    GdiplusStartupInput input = {1, NULL, FALSE, FALSE};
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const WCHAR *lang = argv && argc > 2 ? argv[2] : L"ko";
    const BOOL copy_only = _wcsicmp(lang, L"copy") == 0;   // notes_preview.exe <folder> copy: only copy_check, on its own clipboard
    typedef BOOL (WINAPI *SetCtx)(HANDLE);
    SetCtx set_ctx = (SetCtx)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");

    if (copy_only && !own_station()) { printf("no window station of its own (error %lu)\n", GetLastError()); return 2; }
    g_folder = argv && argc > 1 ? argv[1] : L".";
    if (set_ctx) set_ctx((HANDLE)-4);   // per-monitor v2, as the app is
    g_hinst = GetModuleHandleW(NULL);
    g_cfg.secretary_lang = _wcsicmp(lang, L"en") == 0 ? 2 : _wcsicmp(lang, L"ja") == 0 ? 3 : 1;
    GdiplusStartup(&gdiplus, &input, NULL);
    if (!GetEnvironmentVariableW(L"AIMON_PREVIEW_NOART", NULL, 0)) aimon_empty_use_placeholders();   // a block where the art goes
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_file_cs);   // notes_save writes tools/notes_preview.notes (deleted at the end)
    g_inited = TRUE;
    CreateDirectoryW(g_folder, NULL);

    if (copy_only) { copy_check(); printf("%d copy checks failed\n", g_kfail2); g_warn += g_kfail2; goto done; }
    run_set("light-100", pal_light, 0, 96);
    run_set("dark-100", pal_dark, 0, 96);
    run_set("night-100", NULL, 1, 96);
    run_set("hc-100", pal_hc, 0, 96);
    // the other text size and dpi: the list, the edit mode and the composer
    reset_data(FALSE);
    feed(9);
    open_panel(pal_light, 2, 0, 96);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    save(L"light-130-list");
    start_edit(row_index("n0000003"));
    save(L"light-130-edit");
    stop_edit();
    set_field_text(L"치과 예약 확인하기");
    time_open();
    save(L"light-130-time");
    g_pk_step = 1;
    relayout();
    save(L"light-130-time-dial");
    time_close(FALSE);
    cal_toggle();
    save(L"light-130-cal");
    cal_toggle();
    open_panel(pal_dark, 0, 0, 144);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    save(L"dark-150dpi-list");
    start_edit(row_index("n0000003"));
    save(L"dark-150dpi-edit");
    open_panel(pal_dark, 2, 0, 144);
    PostMessageW(g_win, WM_NT_VIEW, 0, 0);
    pump(100);
    save(L"dark-150dpi-130-list");
    long_text_check();
    picker_check();
    keys_check();
    leave_check();
    cal_tab_check();
    keep_states("light", pal_light, 0, 0, 96);
    keep_states("dark", pal_dark, 0, 0, 96);
    keep_states("hc", pal_hc, 0, 0, 96);
    keep_states("light130", pal_light, 2, 0, 96);
    keep_states("dark150", pal_dark, 0, 0, 144);
    keep_check();
done:
    if (g_win) { g_closing = TRUE; DestroyWindow(g_win); }
    printf("%d warnings\n", g_warn);
    {
        WCHAR file[APP_PATH_MAX];
        if (notes_path(file, APP_PATH_MAX)) DeleteFileW(file);
    }
    GdiplusShutdown(gdiplus);
    return g_warn || g_kfail ? 1 : 0;
}
