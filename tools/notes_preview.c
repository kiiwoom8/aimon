// tools/notes_preview.c - opens the real 메모 panel (aimon_notes.c) in its states and saves each as a PNG (PrintWindow): light and
// dark, empty, loading, a list of nine notes (scrolled and not), 메모장 (its list and an edit), a note held in a drag, the hover,
// the keyboard focus ring, edit mode, a note being saved,
// the undo bar, the inline time field, an error line, text size 130 %, 말풍선 테마 1 (night sky), High Contrast (faked colours),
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
    SecretaryPalette v = {0xffffffff, 0xffeef0f3, 0xffe2e5ea, 0xff101216, 0xff5b6270, 0xff8a909b, 0x17101216, 0xff0b8f80, 0xff0a7d71,
                          0xffffffff, 0x1f0b8f80, 0xffc2410c, 0x1cc2410c, FALSE, FALSE};
    *p = v;
}

static void pal_dark(SecretaryPalette *p)
{
    SecretaryPalette v = {0xff15171c, 0xff1d2027, 0xff292d36, 0xfff1f3f6, 0xffa2a9b5, 0xff6f7682, 0x1affffff, 0xff3fd3c0, 0xff68ddcd,
                          0xff04201c, 0x2b3fd3c0, 0xfffb923c, 0x26fb923c, TRUE, FALSE};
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
        if (g_row[i].h < S(52) || g_row[i].th > S(4 * 40)) { printf("WARN %s: row %d height %d\n", name, i, g_row[i].h); ++g_warn; }
    printf("%s: window %dx%d list %d..%d content %d scroll_max %d chips %d rows %d\n", name, L.W, L.H, L.list_t, L.list_b, L.content_h,
           L.scroll_max, L.nchips, g_nrow);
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
        save(NAME("drag"));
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
    // 시간 선택: the inline field, then a bad entry
    time_open();
    save(NAME("time-field"));
    SetWindowTextW(g_ed_time, L"25:99");
    time_confirm();
    save(NAME("time-bad"));
    SetWindowTextW(g_ed_time, L"15:30");
    time_confirm();
    save(NAME("time-picked"));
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

int main(void)
{
    GdiplusStartupInput input = {1, NULL, FALSE, FALSE};
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const WCHAR *lang = argv && argc > 2 ? argv[2] : L"ko";
    typedef BOOL (WINAPI *SetCtx)(HANDLE);
    SetCtx set_ctx = (SetCtx)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");

    g_folder = argv && argc > 1 ? argv[1] : L".";
    if (set_ctx) set_ctx((HANDLE)-4);   // per-monitor v2, as the app is
    g_hinst = GetModuleHandleW(NULL);
    g_cfg.secretary_lang = _wcsicmp(lang, L"en") == 0 ? 2 : _wcsicmp(lang, L"ja") == 0 ? 3 : 1;
    GdiplusStartup(&gdiplus, &input, NULL);
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_file_cs);   // notes_save writes tools/notes_preview.notes (deleted at the end)
    g_inited = TRUE;
    CreateDirectoryW(g_folder, NULL);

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
    if (g_win) { g_closing = TRUE; DestroyWindow(g_win); }
    printf("%d warnings\n", g_warn);
    {
        WCHAR file[APP_PATH_MAX];
        if (notes_path(file, APP_PATH_MAX)) DeleteFileW(file);
    }
    GdiplusShutdown(gdiplus);
    return g_warn ? 1 : 0;
}
