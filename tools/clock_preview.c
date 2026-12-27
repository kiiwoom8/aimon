// tools/clock_preview.c - drives the real 알람 window (aimon_clock.c) with canned lists and no network: every control is clicked as a user
// would (messages into the window) and the queue of changes it makes is checked; each state is also saved as a PNG (PrintWindow) in
// light and dark and High Contrast, at 100 % and 150 % dpi, so the layout can be read. A failed check is printed and the exit code is 1.
// Build and run: mingw32-make clock-test, then `tools/clock_preview.exe <out-folder> [ko|en|ja]`.
// It includes aimon_clock.c to reach its static state and links every other module (secretary.o gives the real palette).
#include "../aimon_clock.c"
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
static int g_warn, g_checks;

#define CHECK(c, what) do { ++g_checks; if (!(c)) { printf("FAIL %s (line %d)\n", what, __LINE__); ++g_warn; } } while (0)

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

// The server's answer for four items: a weekday alarm with a name, a one-time alarm that is off, a hard weekend alarm and a timer.
static const char *VIEW =
    "{\"now\":1780000000000,\"seq\":7,\"tz\":\"Asia/Seoul\",\"max\":30,\"phone\":1,\"armed\":7,\"items\":["
    "{\"id\":\"a0000001\",\"kind\":\"alarm\",\"label\":\"출근\",\"on\":1,\"t\":\"07:30\",\"days\":31,\"at\":0,\"mins\":0,\"dev\":\"auto\",\"rise\":1,\"hol\":0,\"snz\":5,\"hard\":0,\"pre\":30,\"fires\":[1780003000000],\"live\":0},"
    "{\"id\":\"a0000002\",\"kind\":\"alarm\",\"label\":\"\",\"on\":0,\"t\":\"22:15\",\"days\":0,\"at\":1780150000000,\"mins\":0,\"dev\":\"auto\",\"rise\":1,\"hol\":0,\"snz\":10,\"hard\":0,\"pre\":0,\"fires\":[],\"live\":0},"
    "{\"id\":\"a0000003\",\"kind\":\"alarm\",\"label\":\"주말 등산 가는 날: 새벽에 일어나야 해요 정말로\",\"on\":1,\"t\":\"05:40\",\"days\":96,\"at\":0,\"mins\":0,\"dev\":\"all\",\"rise\":1,\"hol\":0,\"snz\":5,\"hard\":2,\"pre\":60,\"fires\":[],\"live\":0},"
    "{\"id\":\"a0000004\",\"kind\":\"timer\",\"label\":\"라면\",\"on\":1,\"t\":\"12:20\",\"days\":0,\"at\":1780000600000,\"mins\":10,\"dev\":\"auto\",\"rise\":1,\"hol\":0,\"snz\":5,\"hard\":0,\"pre\":0,\"fires\":[],\"live\":0}"
    "]}";

// The stopwatch: running since 65.43 s before `now` with 1 s kept and two laps (20.0 s, 45.12 s), revision 4.
static const char *CLOCK_RUN =
    "{\"now\":1780000000000,\"seq\":7,\"cities\":[],\"sw\":{\"on\":1,\"start\":1779999934570,\"acc\":1000,\"laps\":[20000,45120]},\"swrev\":4}";

static void feed(void)
{
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    g_nfails = 0;
    LeaveCriticalSection(&g_cs);
    take_view(_strdup(VIEW));
    take_clock(_strdup(CLOCK_RUN));
    g_loaded = 1;
}

static void open_win(void (*pal)(SecretaryPalette *), int tsize, UINT dpi)
{
    if (g_win) { g_gone_id[0] = 0; g_closing = TRUE; DestroyWindow(g_win); }
    feed();
    g_pal_hook = pal;
    g_cfg.secretary_tsize = tsize;
    g_dpi_test = dpi;
    window_open();
    if (g_win) {
        SetWindowPos(g_win, HWND_TOP, 20, 20, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        pump(150);
    }
}

static void rect_check(const char *what, const RECT *r)
{
    if (r->left < 0 || r->top < 0 || r->right > L.W || r->bottom > L.H || r->right <= r->left || r->bottom <= r->top) {
        printf("WARN %s outside the window: %d,%d,%d,%d of %dx%d\n", what, (int)r->left, (int)r->top, (int)r->right, (int)r->bottom, L.W, L.H);
        ++g_warn;
    }
}

// What can be measured: the fixed controls inside the window, the open row's controls inside its card and not on each other, the field and send apart.
static void measure(const char *name)
{
    int i, j;
    if (has_field()) rect_check("field", &L.field);
    if (has_field()) rect_check("send", &L.send);
    if (has_field() && L.field.right > L.send.left) { printf("WARN %s: field and send overlap\n", name); ++g_warn; }
    if (L.list_b <= L.list_t && !g_pick.on) { printf("WARN %s: no room for the list\n", name); ++g_warn; }
    for (i = 0; i < g_nh; ++i) {
        if (g_h[i].k < H_DAY || g_h[i].k > H_DEL) continue;
        if (g_h[i].r.left < 0 || g_h[i].r.right > L.W) { printf("WARN %s: control %d outside the width\n", name, g_h[i].k); ++g_warn; }
        for (j = i + 1; j < g_nh; ++j) {
            RECT x;
            if (g_h[j].k >= H_DAY && g_h[j].k <= H_DEL && g_h[j].i == g_h[i].i && IntersectRect(&x, &g_h[i].r, &g_h[j].r)) {
                printf("WARN %s: controls %d and %d overlap\n", name, g_h[i].k, g_h[j].k);
                ++g_warn;
            }
        }
    }
    printf("%s: window %dx%d list %d..%d content %d scroll_max %d rows %d hits %d\n", name, L.W, L.H, L.list_t, L.list_b, L.content_h, L.scroll_max, g_nrows, g_nh);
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
    {   // every text drawn: none wider or taller than its box, no two that meet (the timers' two empty lines sat on each other)
        char why[2048];
        int bad = aimon_draw_trace_problems(why, sizeof(why));
        aimon_draw_trace(FALSE);
        if (bad) { printf("WARN %s: %d text problem(s)\n%s", label, bad, why); g_warn += bad; }
    }
    measure(label);
}

// ---- driving the window as a user does

static void click_at(int x, int y)
{
    POINT sp;
    sp.x = x;
    sp.y = y;
    ClientToScreen(g_win, &sp);
    // a press the window takes as a click, not as the start of a drag by its header (the tabs, chips and stopwatch buttons sit there)
    CHECK(SendMessageW(g_win, WM_NCHITTEST, 0, MAKELPARAM((short)sp.x, (short)sp.y)) == HTCLIENT, "a control's press is a client click, not the window's caption");
    SendMessageW(g_win, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    SendMessageW(g_win, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
}

// The first control of a kind on row `id` (d: which day for H_DAY, else ignored); clicks its middle. FALSE when it is not on the layout.
static BOOL click_hit(int kind, const char *id, int d)
{
    int i;
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        if (h->k != kind) continue;
        if (id && !(h->i < g_nrows && strcmp(g_rows[h->i].id, id) == 0)) continue;
        if ((kind == H_DAY || kind == H_TAB || kind == H_QUICK || kind == H_NEWDAY || kind == H_NEWSTEP || kind == H_PICKDAY || kind == H_PRESET) && h->d != d) continue;
        if (h->r.top < L.list_t && h->k != H_CLOSE && h->k != H_SEND && h->k != H_TAB && h->k != H_QUICK && h->k != H_SWMAIN && h->k != H_SWSIDE &&
            h->k != H_HEAD && h->k != H_PICKDAY) continue;
        click_at((h->r.left + h->r.right) / 2, (h->r.top + h->r.bottom) / 2);
        return TRUE;
    }
    return FALSE;
}

static int njobs(void)
{
    int n;
    EnterCriticalSection(&g_cs);
    n = g_njobs;
    LeaveCriticalSection(&g_cs);
    return n;
}

static ClJob last_job(void)
{
    ClJob j;
    ZeroMemory(&j, sizeof(j));
    EnterCriticalSection(&g_cs);
    if (g_njobs) j = g_jobs[g_njobs - 1];
    LeaveCriticalSection(&g_cs);
    return j;
}

static void clear_jobs(void)
{
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    LeaveCriticalSection(&g_cs);
    rows_rebuild();
    relayout();
}

static const ClItem *row_of(const char *id) { return row_by_id(id); }

static void json_check(const ClJob *j, const char *want)
{
    AimonBuf b = {0};
    put_json_item_patch(&b, j);
    CHECK(b.p && strcmp(b.p, want) == 0, want);
    if (b.p && strcmp(b.p, want) != 0) printf("   got %s\n", b.p);
    free(b.p);
}

// What the next menu answers (0 = closed without a choice): a real menu would wait for a person.
static UINT g_pick_cmd;
static char g_menu_ids[80];   // what that menu offered: each choice's number, "+" for a menu of days inside it
static UINT pick_menu(HMENU m)
{
    int i, n = GetMenuItemCount(m);
    g_menu_ids[0] = 0;
    for (i = 0; i < n; ++i) {
        UINT id = GetMenuItemID(m, i);
        char one[16];
        if (!id) continue;   // a line, or the question itself
        if (id == (UINT)-1) snprintf(one, sizeof(one), "+ ");
        else snprintf(one, sizeof(one), "%u ", id);
        if (strlen(g_menu_ids) + strlen(one) < sizeof(g_menu_ids)) strcat(g_menu_ids, one);
    }
    return g_pick_cmd;
}

static BOOL menu_offered(const UINT *ids, int n, BOOL days)
{
    char want[80] = "";
    int i;
    for (i = 0; i < n; ++i) {
        char one[16];
        snprintf(one, sizeof(one), "%u ", ids[i]);
        strcat(want, one);
        if (!i && days) strcat(want, "+ ");
    }
    if (strcmp(want, g_menu_ids) == 0) return TRUE;
    printf("   menu offered %s, wanted %s\n", g_menu_ids, want);
    return FALSE;
}

// A right click in the middle of the first control of a kind
static BOOL right_click(int kind, const char *id)
{
    int i;
    for (i = 0; i < g_nh; ++i) {
        POINT p;
        if (g_h[i].k != kind || (id && !(g_h[i].i < g_nrows && strcmp(g_rows[g_h[i].i].id, id) == 0))) continue;
        p.x = (g_h[i].r.left + g_h[i].r.right) / 2;
        p.y = (g_h[i].r.top + g_h[i].r.bottom) / 2;
        ClientToScreen(g_win, &p);
        SendMessageW(g_win, WM_CONTEXTMENU, (WPARAM)g_win, MAKELPARAM((short)p.x, (short)p.y));
        return TRUE;
    }
    return FALSE;
}

static void behaviour(void)
{
    ClJob j;

    g_menu_pick = pick_menu;
    open_win(pal_light, 0, 96);
    CHECK(g_nrows == 4, "four rows from the view");
    CHECK(row_of("a0000001") && row_of("a0000001")->days == 31 && row_of("a0000001")->hard == 0 && row_of("a0000001")->pre == 30, "row 1 fields");
    CHECK(row_of("a0000003") && row_of("a0000003")->hard == 2 && row_of("a0000003")->pre == 60 && row_of("a0000003")->days == 96, "row 3 hard / pre / days");
    CHECK(row_of("a0000004") && row_of("a0000004")->timer && row_of("a0000004")->mins == 10, "row 4 is a timer");

    // the switch of a repeating alarm asks how long; 계속 끄기: off at once, one SET with on 0, shown pending
    g_pick_cmd = MI_ALWAYS;
    CHECK(click_hit(H_SW, "a0000001", 0), "switch is on the layout");
    CHECK(njobs() == 1, "a switch queues one job");
    j = last_job();
    CHECK(j.op == CJ_SET && j.mask == PM_ON && j.p.on == 0 && strcmp(j.id, "a0000001") == 0 && j.req[0], "switch job");
    json_check(&j, "{\"on\":0}");
    CHECK(row_of("a0000001")->on == 0 && row_of("a0000001")->pending, "the row shows the change before the answer");
    save(L"light-100-list");
    clear_jobs();
    CHECK(row_of("a0000001")->on == 1, "without the job the row is as the server has it");

    // the row opens; days, 강한 알람, 미리 알림, 다시 알림
    CHECK(click_hit(H_ROW, "a0000001", 0), "row click");
    CHECK(strcmp(g_open_id, "a0000001") == 0, "the row opens");
    save(L"light-100-open");
    CHECK(click_hit(H_DAY, "a0000001", 5), "Saturday is on the layout");
    j = last_job();
    CHECK(j.mask == PM_DAYS && j.p.days == (31 | 32), "Saturday added to the weekdays");
    json_check(&j, "{\"days\":63}");
    CHECK(click_hit(H_DAY, "a0000001", 0), "Monday");
    j = last_job();
    CHECK(j.p.days == ((31 | 32) & ~1), "Monday taken out (after the first, which is still queued)");
    clear_jobs();
    CHECK(click_hit(H_HARD, "a0000001", 0), "hard chip");
    j = last_job();
    CHECK(j.mask == PM_HARD && j.p.hard == 1, "hard goes 0 -> 1");
    clear_jobs();
    CHECK(click_hit(H_PRE, "a0000001", 0), "pre chip");
    j = last_job();
    CHECK(j.mask == PM_PRE && j.p.pre == 60, "pre goes 30 -> 60");
    json_check(&j, "{\"pre\":60}");
    clear_jobs();
    g_scroll = 120;   // it sits under the fold of the opened row
    relayout();
    CHECK(click_hit(H_SNZ, "a0000001", 0), "snooze chip");
    j = last_job();
    CHECK(j.mask == PM_SNZ && j.p.snz == 10, "snooze goes 5 -> 10");
    clear_jobs();
    {   // the day presets and 공휴일에는 울리지 않기
        static const int DAYS[] = {127, 31, 96};
        int k;
        for (k = 0; k < 3; ++k) {
            char want[32];
            CHECK(click_hit(H_PRESET, "a0000001", DAYS[k]), "매일 / 평일 / 주말 are on the layout");
            j = last_job();
            snprintf(want, sizeof(want), "{\"days\":%d}", DAYS[k]);
            CHECK(j.mask == PM_DAYS && row_of("a0000001")->days == DAYS[k], "a preset sets its days");
            json_check(&j, want);
        }
        clear_jobs();
        g_scroll = 120;   // it sits under the fold of the opened row
        relayout();
        CHECK(click_hit(H_HOL, "a0000001", 0), "the holiday switch is on the layout");
        j = last_job();
        CHECK(j.mask == PM_HOL && row_of("a0000001")->hol == 1, "holidays 0 -> 1");
        json_check(&j, "{\"hol\":1}");
        g_scroll = 0;
        clear_jobs();
    }

    // the time: typed over, "7:05" -> "07:05"; a bad one says so and queues nothing
    CHECK(click_hit(H_TIME, "a0000001", 0), "time click");
    CHECK(g_ed_what == PM_T && IsWindowVisible(g_ed_row), "the time is edited in place");
    save(L"light-100-edit-time");
    SetWindowTextW(g_ed_row, L"99:99");
    edit_end(TRUE);
    CHECK(g_problem[0] && njobs() == 0 && g_ed_what == PM_T, "a bad time is refused and stays open");
    SetWindowTextW(g_ed_row, L"7:05");
    edit_end(TRUE);
    j = last_job();
    CHECK(njobs() == 1 && j.mask == PM_T && strcmp(j.p.t, "07:05") == 0 && !g_problem[0], "7:05 becomes 07:05");
    json_check(&j, "{\"t\":\"07:05\"}");
    CHECK(strcmp(row_of("a0000001")->t, "07:05") == 0, "the row shows the new time");
    clear_jobs();
    CHECK(click_hit(H_LABEL, "a0000001", 0), "label click");
    CHECK(g_ed_what == PM_LABEL, "the name is edited in place");
    SetWindowTextW(g_ed_row, L"출근 \"빨리\"");
    edit_end(TRUE);
    j = last_job();
    CHECK(j.mask == PM_LABEL && wcscmp(j.p.label, L"출근 \"빨리\"") == 0, "label job");
    json_check(&j, "{\"label\":\"\xEC\xB6\x9C\xEA\xB7\xBC \\\"\xEB\xB9\xA8\xEB\xA6\xAC\\\"\"}");
    clear_jobs();
    SetWindowTextW(g_ed_row, L"");
    CHECK(click_hit(H_LABEL, "a0000001", 0), "label again");
    edit_end(FALSE);
    CHECK(njobs() == 0 && !g_ed_what, "Esc leaves the name as it was");

    // delete: the row goes at once, 되돌리기 brings it back and queues nothing, otherwise one DEL
    g_scroll = 120;   // 삭제 sits under the fold of the opened row
    relayout();
    CHECK(click_hit(H_DEL, "a0000001", 0), "delete chip");
    CHECK(g_nrows == 3 && !row_of("a0000001") && njobs() == 0, "the row is hidden, nothing sent yet");
    save(L"light-100-undo");
    CHECK(click_hit(H_UNDO, NULL, 0), "undo");
    CHECK(g_nrows == 4 && row_of("a0000001") && njobs() == 0, "undo brings it back and sends nothing");
    CHECK(click_hit(H_ROW, "a0000001", 0), "open again");
    g_scroll = 120;
    relayout();
    CHECK(click_hit(H_DEL, "a0000001", 0), "delete again");
    g_scroll = 0;
    flush_gone();
    j = last_job();
    CHECK(njobs() == 1 && j.op == CJ_DEL && strcmp(j.id, "a0000001") == 0 && g_nrows == 3, "the delete is one job once the five seconds are over");
    clear_jobs();
    CHECK(g_nrows == 4, "(job dropped: the view still has it)");

    // the timer tab: only the timers, a cancel (not a switch), the quick chips; the countdown counts from the server's clock
    CHECK(click_hit(H_TAB, NULL, TAB_TIMER), "timer tab");
    CHECK(g_tab == TAB_TIMER && L.nvis == 1, "the timer tab shows the one timer");
    {
        int i, sw = 0, del = 0, quick = 0;
        WCHAR left[96];
        for (i = 0; i < g_nh; ++i) { sw += g_h[i].k == H_SW; del += g_h[i].k == H_DEL; quick += g_h[i].k == H_QUICK; }
        CHECK(sw == 0 && del == 1 && quick == 6, "a timer has a cancel and no switch; six quick chips");
        left_text(row_of("a0000004"), left, 96);
        CHECK(wcsncmp(left, L"10:0", 4) == 0 || wcsncmp(left, L"9:5", 3) == 0, "the countdown is about ten minutes");
        length_text(1.5, left, 96);
        CHECK(wcscmp(left, L"1분 30초") == 0 || g_cfg.secretary_lang != 1, "1.5 minutes in words");
        length_text(60, left, 96);
        CHECK(wcscmp(left, L"1시간") == 0 || g_cfg.secretary_lang != 1, "60 minutes in words");
    }
    save(L"light-100-timers");
    CHECK(click_hit(H_ROW, "a0000004", 0) && g_open_id[0] == 0, "a timer row does not open");
    CHECK(click_hit(H_QUICK, NULL, 3), "quick chip 10");
    j = last_job();
    CHECK(njobs() == 1 && j.op == CJ_ADD && !j.text[0] && j.p.timer && j.p.mins == 10, "a quick chip adds a 10 minute timer");
    {
        AimonBuf b = {0};
        put_job_args(&b, &j, "Asia/Seoul");
        CHECK(b.p && strstr(b.p, "\"alarm\":{\"kind\":\"timer\",\"mins\":10.0000}") && strstr(b.p, "\"tz\":\"Asia/Seoul\"") && !strstr(b.p, "text"), "the quick timer's arguments");
        free(b.p);
    }
    CHECK(g_nrows == 5 && row_of(j.id) && row_of(j.id)->timer && row_of(j.id)->pending == PEND_NEW, "a saving timer row shows");
    CHECK(L.nvis == 2, "...on the timer tab");
    save(L"light-100-timer-adding");
    clear_jobs();
    SetWindowTextW(g_ed_new, L"7.5");
    add_words();
    j = last_job();
    CHECK(njobs() == 1 && !j.text[0] && j.p.mins == 7.5 && j.p.timer, "a number on the timer tab is minutes");
    clear_jobs();
    SetWindowTextW(g_ed_new, L"20분 라면");
    add_words();
    j = last_job();
    CHECK(njobs() == 1 && j.text[0] && j.p.mins == 0 && j.p.timer, "words go to the server to read");
    {
        AimonBuf b = {0};
        put_job_args(&b, &j, "");
        CHECK(b.p && strstr(b.p, "\"text\":") && !strstr(b.p, "tz"), "the words' arguments");
        free(b.p);
    }
    clear_jobs();
    CHECK(click_hit(H_DEL, "a0000004", 0), "cancel the timer");
    CHECK(L.nvis == 0 && g_gone_id[0], "it is hidden with the undo bar");
    save(L"light-100-timer-undo");
    CHECK(click_hit(H_UNDO, NULL, 0) && L.nvis == 1, "undo");
    CHECK(click_hit(H_TAB, NULL, TAB_ALARM) && g_tab == TAB_ALARM && L.nvis == 3, "back to the alarms: the three alarms");
    {   // 모든 알람 끄기 sits under the list of the alarm tab only, inside the window
        int i, n = 0, ok = 1;
        for (i = 0; i < g_nh; ++i) if (g_h[i].k == H_OFFDAY) { ++n; ok = ok && g_h[i].r.top >= L.list_b && g_h[i].r.bottom <= L.H && g_h[i].r.left > 0; }
        CHECK(n == 1 && ok, "the 모든 알람 끄기 button is under the alarm list");
        click_hit(H_TAB, NULL, TAB_TIMER);
        for (i = 0, n = 0; i < g_nh; ++i) if (g_h[i].k == H_OFFDAY) ++n;
        CHECK(n == 0, "and not on the timer tab");
        click_hit(H_TAB, NULL, TAB_ALARM);
    }
    SetWindowTextW(g_ed_new, L"");

    // 알람 추가: no field; the button opens a draft, its arrows and days set it, 저장 queues one add
    CHECK(!has_field() && !IsWindowVisible(g_ed_new) && GetFocus() != g_ed_new, "nothing to type on the alarm tab");
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        CHECK(click_hit(H_ADD, NULL, 0) && g_new_on && njobs() == 0, "the button opens a draft and adds nothing");
        CHECK(g_new_min % 60 == 0 && (g_new_min / 60 == (st.wHour + 1) % 24 || g_new_min / 60 == (st.wHour + 2) % 24), "at the next full hour");
    }
    save(L"light-100-new");
    SendMessageW(g_win, WM_KEYDOWN, VK_ESCAPE, 0);
    CHECK(g_win && !g_new_on && njobs() == 0, "Esc drops the draft and keeps the window");
    CHECK(click_hit(H_ADD, NULL, 0), "again");
    CHECK(click_hit(H_NEWCANCEL, NULL, 0) && !g_new_on && njobs() == 0, "취소 drops it");
    CHECK(click_hit(H_ADD, NULL, 0), "again");
    g_new_min = 23 * 60 + 57;
    CHECK(click_hit(H_NEWSTEP, NULL, 1) && g_new_min == 57, "the hour's arrow: 23 to 0, the minute stays");
    {
        int i, n = 0;
        for (i = 0; i < g_nh; ++i) {
            if (g_h[i].k == H_NEWSTEP && g_h[i].i == 1 && g_h[i].d == 1) { Hit c = g_h[i]; activate(&c); ++n; break; }
        }
        CHECK(n == 1 && g_new_min == 2, "the minute's arrow: 57 to 02, the hour stays");
    }
    g_new_min = 7 * 60 + 30;
    CHECK(click_hit(H_NEWDAY, NULL, 0) && click_hit(H_NEWDAY, NULL, 4) && g_new_days == 17, "Monday and Friday");
    save(L"light-100-new-set");
    CHECK(click_hit(H_ADD, NULL, 0) && !g_new_on, "저장");
    j = last_job();
    CHECK(njobs() == 1 && j.op == CJ_ADD && !j.text[0] && !j.p.timer && strcmp(j.p.t, "07:30") == 0 && j.p.days == 17, "one add job");
    {
        AimonBuf b = {0};
        put_job_args(&b, &j, "Asia/Seoul");
        CHECK(b.p && strstr(b.p, "\"alarm\":{\"kind\":\"alarm\",\"t\":\"07:30\",\"days\":17}") && strstr(b.p, "\"tz\":\"Asia/Seoul\"") && !strstr(b.p, "text"), "the new alarm's arguments");
        free(b.p);
    }
    CHECK(row_of(j.id) && strcmp(row_of(j.id)->t, "07:30") == 0 && row_of(j.id)->pending == PEND_NEW && L.nvis == 4, "a saving row shows its time");
    save(L"light-100-new-saving");
    clear_jobs();
    CHECK(click_hit(H_ADD, NULL, 0) && click_hit(H_TAB, NULL, TAB_TIMER) && !g_new_on, "another tab drops the draft");

    // a timer's words; the server's refusal puts the words back and says why
    SetWindowTextW(g_ed_new, L"내일 7시 반 기상");
    add_words();
    j = last_job();
    CHECK(njobs() == 1 && j.op == CJ_ADD && wcscmp(j.text, L"내일 7시 반 기상") == 0, "words queue an add");
    CHECK(GetWindowTextLengthW(g_ed_new) == 0, "the field is emptied");
    CHECK(g_nrows == 5 && row_of(j.id) && row_of(j.id)->pending, "a saving row shows");
    save(L"light-100-adding");
    {
        ClFail f;
        ZeroMemory(&f, sizeof(f));
        snprintf(f.req, sizeof(f.req), "%s", j.req);
        f.op = CJ_ADD;
        lstrcpynW(f.text, j.text, 200);
        lstrcpynW(f.words, L"시간을 알 수 없어요", 200);
        EnterCriticalSection(&g_cs);
        g_njobs = 0;
        g_fails[g_nfails++] = f;
        LeaveCriticalSection(&g_cs);
        SendMessageW(g_win, WM_CL_FAIL, 0, 0);
    }
    CHECK(wcscmp(g_problem, L"시간을 알 수 없어요") == 0, "the server's words show");
    {
        WCHAR back[200];
        GetWindowTextW(g_ed_new, back, 200);
        CHECK(wcscmp(back, L"내일 7시 반 기상") == 0, "the typed words come back");
    }
    CHECK(g_nrows == 4, "the saving row is gone");
    save(L"light-100-refused");
    SetWindowTextW(g_ed_new, L"");
    g_problem[0] = 0;

    // the server's refusal of a change with no words says the connection message
    j.op = CJ_SET;
    EnterCriticalSection(&g_cs);
    snprintf(g_fails[0].req, sizeof(g_fails[0].req), "x");
    g_fails[0].op = CJ_SET;
    g_fails[0].words[0] = 0;
    g_fails[0].text[0] = 0;
    g_nfails = 1;
    LeaveCriticalSection(&g_cs);
    SendMessageW(g_win, WM_CL_FAIL, 0, 0);
    CHECK(wcscmp(g_problem, TX(T_CL_FAIL)) == 0, "no words: the connection message");
    g_problem[0] = 0;

    // thirty rows: no add past the limit
    {
        AimonBuf b = {0};
        int i;
        aimon_buf_str(&b, "{\"now\":1,\"seq\":1,\"items\":[");
        for (i = 0; i < 30; ++i) {
            char one[200];
            snprintf(one, sizeof(one), "%s{\"id\":\"b%07d\",\"kind\":\"alarm\",\"label\":\"n%d\",\"on\":1,\"t\":\"%02d:00\",\"days\":127,\"hard\":0,\"pre\":30,\"snz\":5}", i ? "," : "", i, i, i % 24);
            aimon_buf_str(&b, one);
        }
        aimon_buf_str(&b, "]}");
        take_view(b.p);
    }
    rows_rebuild();
    CHECK(g_nrows == 30, "thirty rows");
    CHECK(click_hit(H_TAB, NULL, TAB_ALARM) && click_hit(H_ADD, NULL, 0), "the button");
    CHECK(njobs() == 0 && g_problem[0] && !g_new_on, "the 31st is refused at the window");
    save(L"light-100-thirty");
    g_scroll = 1 << 20;
    relayout();
    save(L"light-100-thirty-end");
    CHECK(g_scroll > 0 && g_scroll <= L.scroll_max, "scroll is clamped to the content");

    // a row opened at the bottom edge is scrolled to: its editor is not left below the window
    g_scroll = 0;
    g_open_id[0] = 0;
    relayout();
    {
        char low[16] = "";
        int i, top = -1, bot = 0;
        for (i = 0; i < g_nh && !low[0]; ++i)
            if (g_h[i].k == H_ROW && g_h[i].r.bottom > L.list_b) snprintf(low, sizeof(low), "%s", g_rows[g_h[i].i].id);
        CHECK(low[0] && click_hit(H_ROW, low, 0) && strcmp(g_open_id, low) == 0, "open a row at the bottom edge");
        for (i = 0; i < g_nh; ++i)
            if (g_h[i].k == H_ROW && strcmp(g_rows[g_h[i].i].id, low) == 0) { top = g_h[i].r.top; bot = g_h[i].r.bottom; }
        CHECK(g_scroll > 0 && top >= L.list_t && (bot <= L.list_b || top == L.list_t), "the opened row is scrolled into view");
    }
    g_open_id[0] = 0;

    // an answered save far down the list is scrolled to and marked (the PC's new alarm sorts among the others)
    g_scroll = 0;
    relayout();
    {
        char last[16] = "";
        ClJob j;
        int i, top = -1, bot = 0;
        for (i = 0; i < g_nrows; ++i) if (!g_rows[i].timer) snprintf(last, sizeof(last), "%s", g_rows[i].id);
        ZeroMemory(&j, sizeof(j));
        j.op = CJ_ADD;
        EnterCriticalSection(&g_cs);
        note_answer(&j, last);
        LeaveCriticalSection(&g_cs);
        SendMessageW(g_win, WM_CL_VIEW, 0, 0);
        for (i = 0; i < g_nh; ++i)
            if (g_h[i].k == H_ROW && strcmp(g_rows[g_h[i].i].id, last) == 0) { top = g_h[i].r.top; bot = g_h[i].r.bottom; }
        CHECK(g_scroll > 0 && top >= L.list_t && bot <= L.list_b && strcmp(g_flash, last) == 0, "an answered save is shown and marked");
    }

    // when it rings: said for a time / day / on change, not for a name, an alarm that is off or a ring left out
    feed();
    g_scroll = 0;
    rows_rebuild();
    relayout();
    {
        ClJob j;
        ZeroMemory(&j, sizeof(j));
        j.op = CJ_SET;
        j.mask = PM_LABEL;
        snprintf(j.id, sizeof(j.id), "a0000001");
        EnterCriticalSection(&g_cs);
        note_answer(&j, "");
        LeaveCriticalSection(&g_cs);
        g_note[0] = 0;
        SendMessageW(g_win, WM_CL_VIEW, 0, 0);
        CHECK(!g_note[0], "a new name says nothing about ringing");
        j.mask = PM_T;
        EnterCriticalSection(&g_cs);
        note_answer(&j, "");
        LeaveCriticalSection(&g_cs);
        SendMessageW(g_win, WM_CL_VIEW, 0, 0);
        CHECK(wcsstr(g_note, L"50") != NULL, "a new time says when it rings");
        save(L"light-100-rings");
        g_note[0] = 0;
        snprintf(j.id, sizeof(j.id), "a0000002");
        EnterCriticalSection(&g_cs);
        note_answer(&j, "");
        LeaveCriticalSection(&g_cs);
        SendMessageW(g_win, WM_CL_VIEW, 0, 0);
        CHECK(!g_note[0], "an alarm that is off says nothing");
        {
            ClItem one = *row_of("a0000001");
            WCHAR w[96];
            CHECK(rings_text(&one, 1780000000000LL, w, 96), "rings");
            one.skip = one.fires[0];
            CHECK(!rings_text(&one, 1780000000000LL, w, 96), "the ring left out is not promised");
        }
    }

    // Esc goes back one step: the opened row first, then the window
    CHECK(click_hit(H_ROW, "a0000001", 0) && g_open_id[0], "open for Esc");
    SendMessageW(g_win, WM_KEYDOWN, VK_ESCAPE, 0);
    CHECK(g_win && !g_open_id[0], "Esc closes the opened row and keeps the window");

    // one ring left out from the row, taken back from the bar; a pause to a picked day; 다시 켜기; menus closed; the keyboard
    feed();
    rows_rebuild();
    relayout();
    {
        int i, head = 0;
        char day[12];
        for (i = 0; i < g_nh; ++i) head += g_h[i].k == H_HEAD;
        CHECK(head == 1, "the headline has one button");
        CHECK(click_hit(H_QUIET, "a0000001", 0), "the row offers to leave the next ring out");
        j = last_job();
        CHECK(njobs() == 1 && j.op == CJ_SET && j.mask == PM_SKIP && j.skip_at == 1780003000000LL && j.w >= 1780000000000LL, "one skip of the ring it named, with the press time");
        json_check(&j, "{\"skipNext\":1,\"skipAt\":1780003000000}");
        save(L"light-100-skipped");
        CHECK(click_hit(H_UNDO, NULL, 0), "the bar takes it back");
        j = last_job();
        CHECK(j.op == CJ_SET && j.mask == PM_UNSKIP && j.skip_at == 1780003000000LL, "...that ring only");
        clear_jobs();

        {   // 오늘 꺼 둔 알람: a ring turned off for today is listed, 다시 켜기 there brings it back, and it is gone the next day
            long long keep = g_off;
            CHECK(!click_hit(H_BACK, "a0000001", 0), "nothing turned off, no entry");
            CHECK(click_hit(H_QUIET, "a0000001", 0), "turned off for today");
            toast_end();
            g_scroll = 0;   // (the skip scrolled to its row)
            relayout();
            save(L"light-100-shelf");
            CHECK(click_hit(H_BACK, "a0000001", 0), "the shelf lists it, and 다시 켜기 is pressed");
            j = last_job();
            CHECK(j.op == CJ_SET && j.mask == PM_UNSKIP && j.skip_at == 1780003000000LL, "...which takes that ring back");
            json_check(&j, "{\"skipNext\":0,\"skipAt\":1780003000000}");
            CHECK(!row_of("a0000001")->nskips && row_of("a0000001")->fires[0] == 1780003000000LL && !click_hit(H_BACK, "a0000001", 0), "it rings again and leaves the shelf");
            CHECK(click_hit(H_QUIET, "a0000001", 0), "turned off again");
            toast_end();
            g_off += 86400000LL;
            relayout();
            CHECK(!click_hit(H_BACK, "a0000001", 0), "the next day the entry is gone");
            g_off = keep;
            clear_jobs();
            feed();
            rows_rebuild();
            g_off += 146400000LL;   // an hour before the one-time alarm that is off (a0000002)
            g_scroll = 0;
            relayout();
            CHECK(click_hit(H_BACK, "a0000002", 0), "a one-time alarm that is off before its time today is listed");
            {
                Head hd;
                head_info(&hd);
                CHECK(row_of("a0000002")->on == 1 && row_of("a0000002")->fires[0] == 1780150000000LL && hd.at == 1780150000000LL, "back on, its ring is the next one before the server answers");
            }
            g_off = keep;
            clear_jobs();
            feed();
            rows_rebuild();
            relayout();
        }

        g_pick_cmd = 0;
        CHECK(click_hit(H_SW, "a0000001", 0) && njobs() == 0 && row_of("a0000001")->on == 1, "a menu closed without a choice changes nothing");
        {   // the question of the switch, and the menu of a right click with every choice
            static const UINT ASK[] = {MI_JUST, MI_ALWAYS}, ALL[] = {MI_JUST, MI_ALWAYS, MI_COPY, MI_DEL};
            CHECK(menu_offered(ASK, 2, TRUE), "the switch asks: just this day, some days, keep it off");
            g_pick_cmd = MI_JUST;
            CHECK(click_hit(H_SW, "a0000001", 0), "the switch again");
            j = last_job();
            CHECK(njobs() == 1 && j.mask == PM_SKIP && j.skip_at == 1780003000000LL && row_of("a0000001")->on == 1, "just this day leaves out one ring, never the alarm");
            toast_end();
            clear_jobs();
            g_pick_cmd = 0;
            CHECK(right_click(H_ROW, "a0000001") && menu_offered(ALL, 4, TRUE) && njobs() == 0, "a right click offers every choice, 복사 and 삭제");
            g_pick_cmd = MI_COPY;
            CHECK(right_click(H_ROW, "a0000001"), "복사");
            j = last_job();
            CHECK(njobs() == 1 && j.op == CJ_ADD && j.copy && strcmp(j.p.t, "07:30") == 0 && j.p.days == 31 && !j.p.nskips && !j.p.pause, "a copy has the time and the days, with nothing left out");
            clear_jobs();
        }
        g_pick_cmd = MI_D_PICK;
        CHECK(click_hit(H_SW, "a0000001", 0) && g_pick.on && njobs() == 0, "날짜 고르기 opens the days and changes nothing yet");
        save(L"light-100-pick");
        SendMessageW(g_win, WM_KEYDOWN, VK_ESCAPE, 0);
        CHECK(g_win && !g_pick.on && njobs() == 0, "Esc leaves the days and changes nothing");
        CHECK(click_hit(H_SW, "a0000001", 0) && g_pick.on, "the days again");
        date_text(today_day() + 1, day);
        CHECK(click_hit(H_PICKDAY, NULL, 1), "tomorrow is on the layout");
        j = last_job();
        CHECK(!g_pick.on && njobs() == 1 && j.op == CJ_SET && j.mask == PM_PAUSE && strcmp(j.pause_to, day) == 0, "paused to that day");
        CHECK(row_of("a0000001")->pause > server_now(), "the row shows it off");
        save(L"light-100-paused");
        {   // the wire: one alarmSet whose patch is the pauseTo alone, with the press time
            AimonBuf b = {0};
            char want[80];
            snprintf(want, sizeof(want), "{\"pauseTo\":\"%s\"}", day);
            json_check(&j, want);
            put_job_args(&b, &j, "Asia/Seoul");
            CHECK(b.p && strstr(b.p, "\"id\":\"a0000001\",\"patch\":{\"pauseTo\":\"") && strstr(b.p, "\"w\":") && !strstr(b.p, "\"on\""), "the pause is one alarmSet: patch pauseTo, with the press time");
            free(b.p);
        }
        {   // the bar's 되돌리기 takes the pause back: no pause was there before, so it rings again
            char day2[12];
            CHECK(click_hit(H_UNDO, NULL, 0), "the bar takes the pause back");
            j = last_job();
            CHECK(j.op == CJ_SET && j.mask == PM_PAUSE && !j.pause_to[0], "...it rings again");
            json_check(&j, "{\"pauseTo\":\"\"}");
            // and a new pause to two days ahead, then 다시 켜기 on the row
            date_text(today_day() + 2, day2);
            g_pick_cmd = MI_D_PICK;
            CHECK(click_hit(H_SW, "a0000001", 0) && g_pick.on, "the days open again");
            CHECK(click_hit(H_PICKDAY, NULL, 2), "two days ahead is on the layout");
            j = last_job();
            CHECK(!g_pick.on && j.mask == PM_PAUSE && strcmp(j.pause_to, day2) == 0, "paused to the day picked");
            { char want[80]; snprintf(want, sizeof(want), "{\"pauseTo\":\"%s\"}", day2); json_check(&j, want); }
        }
        CHECK(click_hit(H_QUIET, "a0000001", 0), "다시 켜기 on the row");
        j = last_job();
        CHECK(j.mask == PM_PAUSE && !j.pause_to[0], "...rings again");
        json_check(&j, "{\"pauseTo\":\"\"}");
        clear_jobs();

        {   // a server time is UTC whatever this PC's clock is off by: the day never slips at 0:00
            static const long long OFF[] = {0, 80, 2000, -2000};
            long long keep = g_off;
            SYSTEMTIME st;
            ClItem w;
            int k;
            for (k = 0; k < 4; ++k) {
                char got[12] = "";
                g_off = OFF[k];
                ZeroMemory(&st, sizeof(st));
                if (local_of(day_start("2027-01-03"), &st)) date_text(day_of(&st), got);
                CHECK(strcmp(got, "2027-01-03") == 0 && st.wHour == 0, "0:00 of a day stays that day");
            }
            g_off = keep;
            ZeroMemory(&w, sizeof(w));
            w.base[0] = 100; w.base[1] = 200; w.base[2] = 300; w.fires[0] = 900;
            CHECK(ring_after(&w, 250) == 900, "the server's next ring wins over the short list without the windows");
        }

        SendMessageW(g_win, WM_KEYDOWN, VK_TAB, 0);
        CHECK(g_kbd && njobs() == 0, "Tab puts a focus ring on a control and presses nothing");
        save(L"light-100-focus");
    }

    // closed: x closes; the window state is gone
    feed();
    rows_rebuild();
    relayout();
    CHECK(click_hit(H_CLOSE, NULL, 0), "close");
    CHECK(g_win == NULL, "the window is gone");
}

// ---- the stopwatch

static char g_fn[8][16], g_fargs[8][400];
static int g_ncalls, g_script_i;
static const char *g_script[8];   // answers in order; NULL = the server cannot be reached

static char *fake_call(const char *fn, const char *args, int slot, char *why, int cch)
{
    const char *a;
    (void)slot;
    if (g_ncalls < 8) {
        snprintf(g_fn[g_ncalls], sizeof(g_fn[0]), "%s", fn);
        snprintf(g_fargs[g_ncalls], sizeof(g_fargs[0]), "%s", args);
    }
    ++g_ncalls;
    a = g_script[g_script_i < 8 ? g_script_i : 7];
    ++g_script_i;
    if (!a) { snprintf(why, (size_t)cch, "connection failed"); return NULL; }
    return _strdup(a);
}

static void script(const char *a, const char *b, const char *c)
{
    g_ncalls = 0;
    g_script_i = 0;
    ZeroMemory(g_script, sizeof(g_script));
    g_script[0] = a;
    g_script[1] = b;
    g_script[2] = c;
}

static BOOL has_swv(int on, long long acc, int nlaps)
{
    return g_swv.on == on && g_swv.acc == acc && g_swv.nlaps == nlaps;
}

// 잠결 끄기 방지: the row's switch, what a locked alarm refuses on this PC (it asks no sums), and what 오늘 끄기 leaves ringing.
static const char *GUARD_VIEW =
    "{\"now\":1780000000000,\"seq\":8,\"tz\":\"Asia/Seoul\",\"max\":30,\"phone\":1,\"armed\":7,\"items\":["
    "{\"id\":\"a0000001\",\"kind\":\"alarm\",\"label\":\"출근\",\"on\":1,\"t\":\"07:30\",\"days\":31,\"at\":0,\"mins\":0,\"dev\":\"auto\",\"rise\":1,\"hol\":0,\"snz\":5,\"hard\":2,\"pre\":30,\"guard\":1,\"fires\":[1780003000000],\"live\":0},"
    "{\"id\":\"a0000003\",\"kind\":\"alarm\",\"label\":\"\",\"on\":1,\"t\":\"05:40\",\"days\":96,\"at\":0,\"mins\":0,\"dev\":\"all\",\"rise\":1,\"hol\":0,\"snz\":5,\"hard\":2,\"pre\":0,\"guard\":1,\"fires\":[1780090000000],\"live\":0}"
    "]}";

static void guard_checks(void)
{
    const ClItem *a;
    WCHAR meta[160];
    long long now;
    Head hd;
    ClJob j;

    open_win(pal_light, 100, 96);
    if (!g_win) return;
    take_view(_strdup(GUARD_VIEW));
    rows_rebuild();
    relayout();
    a = row_of("a0000001");
    now = server_now();
    CHECK(a && a->guard && a->hard == 2 && proof_row_locked(a, now), "a sleep-proof alarm about to ring is locked");
    CHECK(row_of("a0000003") && !proof_row_locked(row_of("a0000003"), now), "one that rings in a day is not");
    days_text(a, meta, 160);
    CHECK(wcsstr(meta, TX(T_AL_PROOF)) != NULL, "the row names the option");
    CHECK(proof_through(a, a->fires[0], now, now + 86400000LL) && !all_off_covers(a, a->fires[0], now, now + 86400000LL), "오늘 끄기 does not leave it out");
    head_info(&hd);
    CHECK(hd.act == HA_NONE, "no button on the headline to turn it off");
    CHECK(!click_hit(H_QUIET, "a0000001", 0), "no 오늘만 끄기 chip on the row");
    g_pick_cmd = MI_ALWAYS;
    CHECK(click_hit(H_SW, "a0000001", 0), "its switch");
    CHECK(njobs() == 0 && wcscmp(g_problem, TX(T_AL_PROOF_PHONE)) == 0, "the switch says to use the phone and sends nothing");
    g_problem[0] = 0;
    CHECK(click_hit(H_TIME, "a0000001", 0), "its time");
    CHECK(!g_ed_what && njobs() == 0 && g_problem[0], "the time is not edited here");
    g_problem[0] = 0;
    CHECK(strcmp(g_open_id, "a0000001") == 0, "the row is open");
    save(L"light-100-proof");
    CHECK(!click_hit(H_SNZ, "a0000001", 0), "no 다시 알림 length on a sleep-proof alarm");
    CHECK(click_hit(H_DAY, "a0000001", 5) && click_hit(H_HARD, "a0000001", 0) && click_hit(H_GUARD, "a0000001", 0), "day, sums and the option");
    CHECK(njobs() == 0 && g_problem[0], "none of them changes a locked alarm");
    g_problem[0] = 0;
    g_scroll = 120;
    relayout();
    CHECK(click_hit(H_DEL, "a0000001", 0), "delete");
    CHECK(njobs() == 0 && g_toast.kind == TK_NONE && row_of("a0000001") && g_problem[0], "a locked alarm is not deleted here");
    g_problem[0] = 0;

    g_open_id[0] = 0;
    g_scroll = 0;
    relayout();
    CHECK(click_hit(H_ROW, "a0000003", 0), "the other row");
    g_scroll = 120;
    relayout();
    CHECK(click_hit(H_GUARD, "a0000003", 0), "the option, while not locked");
    j = last_job();
    CHECK(j.mask == PM_GUARD && j.p.guard == 0 && !row_of("a0000003")->guard, "it is switched off");
    json_check(&j, "{\"guard\":0}");
    relayout();
    CHECK(click_hit(H_GUARD, "a0000003", 0), "and on again");
    j = last_job();
    CHECK(j.mask == PM_GUARD && j.p.guard == 1 && row_of("a0000003")->guard && row_of("a0000003")->hard == 2, "on: five sums");
    json_check(&j, "{\"guard\":1}");
    relayout();
    CHECK(click_hit(H_HARD, "a0000003", 0), "fewer sums");
    CHECK(!row_of("a0000003")->guard && wcscmp(g_note, TX(T_AL_PROOF_OFF)) == 0, "that switches the option off, and says so");
    g_scroll = 0;
    g_note[0] = 0;
    g_open_id[0] = 0;
    clear_jobs();
}

static void stopwatch(void)
{
    ClSw a, b;
    AimonBuf buf = {0};
    ClJob j;
    int i;
    const char *STOPPED = "{\"now\":1780000000000,\"sw\":{\"on\":0,\"start\":0,\"acc\":66430,\"laps\":[20000,45120]},\"swrev\":5,\"stored\":true}";
    const char *OTHER = "{\"now\":1780000000000,\"sw\":{\"on\":0,\"start\":0,\"acc\":9000,\"laps\":[]},\"swrev\":9,\"stored\":false}";

    // press logic (what the server will hold after the press)
    ZeroMemory(&a, sizeof(a));
    CHECK(sw_step(&a, SWA_START, 1000, &b) && b.on && b.start == 1000, "start");
    a = b;
    CHECK(!sw_step(&a, SWA_START, 2000, &b), "start of a running one changes nothing");
    CHECK(sw_step(&a, SWA_LAP, 4000, &b) && b.nlaps == 1 && b.laps[0] == 3000, "lap = elapsed so far");
    a = b;
    CHECK(sw_step(&a, SWA_STOP, 6000, &b) && !b.on && b.acc == 5000 && b.nlaps == 1, "stop keeps the elapsed time and laps");
    a = b;
    CHECK(!sw_step(&a, SWA_LAP, 7000, &b), "no lap while it stands");
    CHECK(sw_step(&a, SWA_RESET, 7000, &b) && !b.on && !b.acc && !b.nlaps, "reset clears");
    a = b;
    CHECK(!sw_step(&a, SWA_RESET, 8000, &b), "reset of a reset one changes nothing");
    ZeroMemory(&a, sizeof(a));
    a.on = 1;
    a.start = 1;
    a.nlaps = CL_LAPS;
    CHECK(!sw_step(&a, SWA_LAP, 9000, &b), "the 100th lap is refused");

    // the wire
    ZeroMemory(&a, sizeof(a));
    a.acc = 66430;
    a.nlaps = 2;
    a.laps[0] = 20000;
    a.laps[1] = 45120;
    put_sw_args(&buf, "r1", &a, 4);
    CHECK(buf.p && strcmp(buf.p, "{\"req\":\"r1\",\"sw\":{\"on\":0,\"start\":0,\"acc\":66430,\"laps\":[20000,45120]},\"baseSwRev\":4}") == 0, "clockSet arguments");
    if (buf.p) printf("   %s\n", buf.p);
    free(buf.p);

    // the view: the answer read, the digits count on from the server's time
    feed();
    rows_rebuild();
    CHECK(g_sw.on && g_sw.acc == 1000 && g_sw.nlaps == 2 && g_swrev == 4, "clock answer read");
    CHECK(has_swv(1, 1000, 2), "view runs");
    {
        long long e = sw_elapsed(&g_swv, server_now());
        CHECK(e >= 66430 && e < 70000, "elapsed counts from the server clock");
    }

    // presses through the window
    open_win(pal_light, 0, 96);
    CHECK(click_hit(H_TAB, NULL, TAB_SW), "stopwatch tab opens");
    CHECK(g_tab == TAB_SW && !has_field(), "no field on the stopwatch");
    CHECK(g_frame_on, "digits tick while it runs");
    CHECK(click_hit(H_SWSIDE, NULL, 0), "lap pressed");
    CHECK(njobs() == 1 && last_job().op == CJ_SW && last_job().mask == SWA_LAP && g_swv.nlaps == 3, "lap queued and shown at once");
    CHECK(click_hit(H_SWMAIN, NULL, 0), "stop pressed");
    CHECK(njobs() == 2 && last_job().mask == SWA_STOP && !g_swv.on && g_swv.nlaps == 3 && !g_frame_on, "stop queued, shown stopped, ticking ends");
    CHECK(click_hit(H_SWSIDE, NULL, 0), "reset pressed");
    CHECK(has_swv(0, 0, 0), "reset shown at once");
    clear_jobs();
    CHECK(has_swv(1, 1000, 2), "view returns to the server's state when the queue is empty");

    // the worker's side of a press
    {
        char why[200];
        feed();
        ZeroMemory(&j, sizeof(j));
        j.op = CJ_SW;
        j.mask = SWA_STOP;
        j.p.at = 1780000000000LL;
        snprintf(j.req, sizeof(j.req), "q1");
        g_call = fake_call;
        script(STOPPED, NULL, NULL);
        i = do_job(&j, why, sizeof(why), NULL);
        CHECK(i == JR_OK && g_ncalls == 1 && strcmp(g_fn[0], "clockSet") == 0, "a press is one clockSet");
        printf("   %s\n", g_fargs[0]);
        CHECK(strstr(g_fargs[0], "\"baseSwRev\":4") && strstr(g_fargs[0], "\"acc\":66430") && strstr(g_fargs[0], "\"on\":0"), "stop worked out on the server's state");
        CHECK(g_swrev == 5 && !g_sw.on, "the answer's state replaces ours");

        feed();
        script(OTHER, STOPPED, NULL);   // another device stopped it first: the same press is worked out on its state once more
        j.mask = SWA_RESET;
        j.p.at = 1780000001000LL;
        i = do_job(&j, why, sizeof(why), NULL);
        CHECK(i == JR_OK && g_ncalls == 2, "a stale press is applied once more on the returned state");
        CHECK(strstr(g_fargs[1], "\"baseSwRev\":9") && strstr(g_fargs[1], "\"on\":0") && strstr(g_fargs[1], "\"acc\":0") && strstr(g_fargs[1], "\"laps\":[]"), "the retry builds on the returned state and revision");

        feed();
        script(OTHER, OTHER, OTHER);
        i = do_job(&j, why, sizeof(why), NULL);
        CHECK(i == JR_REFUSED && g_ncalls == 3 && strstr(why, "invalid_argument"), "three stale answers: say so, never drop silently");

        feed();
        script(NULL, NULL, NULL);
        i = do_job(&j, why, sizeof(why), NULL);
        CHECK(i == JR_RETRY, "no connection: retried by the queue");
        g_call = tailmon_call;
    }

    // the 100th lap at the window
    open_win(pal_light, 0, 96);
    click_hit(H_TAB, NULL, TAB_SW);
    g_sw.nlaps = CL_LAPS;
    for (i = 0; i < CL_LAPS; ++i) g_sw.laps[i] = (long long)(i + 1) * 1500;
    rows_rebuild();
    relayout();
    clear_jobs();
    CHECK(click_hit(H_SWSIDE, NULL, 0) && njobs() == 0 && g_problem[0], "the 100th lap says why it did nothing");
    save(L"sw-lap-full");
    g_problem[0] = 0;
    feed();
    rows_rebuild();
    relayout();
    CHECK(click_hit(H_TAB, NULL, TAB_TIMER) && has_field(), "the field is back on the timer tab");
}

// ---- the world clock

static int hits_of(int kind)
{
    int i, n = 0;
    for (i = 0; i < g_nh; ++i) if (g_h[i].k == kind) ++n;
    return n;
}

static void type_query(const WCHAR *q)
{
    SetWindowTextW(g_ed_new, q);
    world_search_changed();
    relayout();
}

static void world(void)
{
    const char *CITIES3 = "{\"now\":1780000000000,\"cities\":[\"Asia/Tokyo\",\"America/New_York\",\"Europe/London\"],\"sw\":{\"on\":0,\"start\":0,\"acc\":0,\"laps\":[]},\"swrev\":1}";
    const long long T = 1780000000000LL;   // 20:26:40 UTC
    WCHAR b[160];
    AimonBuf buf = {0};
    ClJob j;
    char why[200];
    int off = 0, i;

    // names and offsets
    utc_text(330, b, 24);
    CHECK(wcscmp(b, L"UTC+5:30") == 0, "UTC+5:30");
    utc_text(-210, b, 24);
    CHECK(wcscmp(b, L"UTC-3:30") == 0, "UTC-3:30");
    utc_text(540, b, 24);
    CHECK(wcscmp(b, L"UTC+9") == 0, "UTC+9");
    city_name("America/Argentina/Buenos_Aires", b, 64);
    CHECK(wcscmp(b, L"Buenos Aires") == 0, "city name");
    g_h24 = TRUE;
    world_time(T, 540, b, 32);
    CHECK(wcscmp(b, L"05:26") == 0, "Tokyo 05:26 against 20:26 UTC");
    world_time(T, -240, b, 32);
    CHECK(wcscmp(b, L"16:26") == 0, "New York 16:26");
    world_time(T, 330, b, 32);
    CHECK(wcscmp(b, L"01:56") == 0, "India 01:56 (half hour)");
    g_h24 = FALSE;
    world_time(T, 540, b, 32);
    CHECK(wcsstr(b, L"5:26") && wcsstr(b, TX(T_CL_AM)), "12-hour face: AM");
    world_time(T, -240, b, 32);
    CHECK(wcsstr(b, L"4:26") && wcsstr(b, TX(T_CL_PM)), "12-hour face: PM");
    world_time(T + 3600000LL * 3 + 1800000, 0, b, 32);
    CHECK(wcsstr(b, L"12:") == NULL || wcsstr(b, L"11:56"), "noon and midnight read 12, not 0");
    g_h24 = TRUE;
    g_loff_test = 540;   // this PC is in Seoul
    world_sub(T, 540, FALSE, b, 160);
    CHECK(wcsstr(b, TX(T_CL_TODAY)) && wcsstr(b, L"UTC+9") && !wcsstr(b, L"\u00b7 \u00b7"), "Tokyo: today, no hours from here");
    world_sub(T, -240, FALSE, b, 160);
    CHECK(wcsstr(b, TX(T_CL_YESTERDAY)) && wcsstr(b, L"UTC-4") && wcsstr(b, L"-13"), "New York: yesterday, -13 hours");
    world_sub(T, 330, FALSE, b, 160);
    CHECK(wcsstr(b, L"-3:30"), "India: -3:30 from Seoul");
    world_sub(T, 540, TRUE, b, 160);
    CHECK(wcsstr(b, L"\u00b7") && !wcsstr(wcsstr(b, L"\u00b7") + 1, L"\u00b7"), "this PC shows no hours from here");
    if (icu_load()) {
        CHECK(zone_offset("Asia/Tokyo", T, &off) && off == 540, "ICU: Tokyo +9");
        CHECK(zone_offset("America/New_York", T, &off) && off == -240, "ICU: New York in summer -4");
        CHECK(zone_offset("America/New_York", 1767225600000LL, &off) && off == -300, "ICU: New York in winter -5");
        CHECK(zone_offset("Asia/Kolkata", T, &off) && off == 330, "ICU: India +5:30");
        CHECK(zone_offset("UTC", T, &off) && off == 0, "ICU: UTC");
    }

    // the answer's cities
    feed();
    take_clock(_strdup(CITIES3));
    rows_rebuild();
    CHECK(g_ncities == 3 && strcmp(g_cities[1], "America/New_York") == 0 && g_ncshow == 3, "the clock answer's cities are read");
    open_win(pal_light, 0, 96);
    take_clock(_strdup(CITIES3));
    rows_rebuild();
    click_hit(H_TAB, NULL, TAB_WORLD);
    CHECK(g_tab == TAB_WORLD && has_field(), "world tab has the search field");
    CHECK(hits_of(H_CITYDEL) == 3 && hits_of(H_CITYADD) == 0 && world_rows() == 4, "a row for here and one for each city, each with its own 삭제");
    save(L"world-list");
    measure("world-list");

    // the search
    type_query(L"tok");
    CHECK(g_wq_on && g_nfound >= 1 && strcmp(g_found[0], "Asia/Tokyo") != 0, "a city already in the list is not offered again");
    type_query(L"seo");
    CHECK(g_nfound >= 1 && strcmp(g_found[0], "Asia/Seoul") == 0, "seo finds Seoul first");
    CHECK(hits_of(H_CITYADD) == g_nfound && hits_of(H_CITYDEL) == 0, "results are rows to add, no 삭제 while searching");
    save(L"world-search");
    type_query(L"zzzzqq");
    CHECK(g_wq_on && g_nfound == 0 && L.nvis == 0, "nothing found");
    save(L"world-none");
    type_query(L"seo");
    CHECK(click_hit(H_CITYADD, NULL, 0), "result clicked");
    CHECK(njobs() == 1 && last_job().op == CJ_CITIES && last_job().nzones == 4 && strcmp(last_job().zones[3], "Asia/Seoul") == 0, "one write of the whole list, Seoul last");
    CHECK(g_ncshow == 4 && !g_wq_on && GetWindowTextLengthW(g_ed_new) == 0, "shown at once, the field is cleared");
    CHECK(click_hit(H_CITYDEL, NULL, 0), "삭제 clicked");
    CHECK(njobs() == 2 && last_job().nzones == 3 && strcmp(last_job().zones[0], "America/New_York") == 0 && g_ncshow == 3, "삭제 writes the list without it (the first one gone)");
    clear_jobs();
    CHECK(g_ncshow == 3 && strcmp(g_cshow[0], "Asia/Tokyo") == 0, "an empty queue shows the server's list again");

    // Enter takes the first result
    type_query(L"par");
    add_words();
    CHECK(njobs() == 1 && last_job().op == CJ_CITIES && last_job().nzones == 4, "Enter adds the first result");
    clear_jobs();
    type_query(L"zzzzqq");
    add_words();
    CHECK(njobs() == 0 && g_problem[0], "Enter on no result says so");
    g_problem[0] = 0;
    type_query(L"");

    // 20 at most
    {
        AimonBuf big = {0};
        aimon_buf_str(&big, "{\"now\":1780000000000,\"cities\":[");
        for (i = 0; i < 20; ++i) {
            aimon_buf_str(&big, "\"");
            aimon_buf_str(&big, i < 10 ? "Africa/Abidjan" : "Asia/Seoul");
            aimon_buf_str(&big, "\"");
            if (i < 19) aimon_buf_str(&big, ",");
        }
        aimon_buf_str(&big, "],\"sw\":{\"on\":0,\"start\":0,\"acc\":0,\"laps\":[]},\"swrev\":1}");
        take_clock(big.p);
    }
    rows_rebuild();
    CHECK(g_ncshow == 20, "twenty cities held");
    world_add("Europe/Paris");
    CHECK(njobs() == 0 && g_problem[0], "the 21st is refused at the window");
    g_problem[0] = 0;
    take_clock(_strdup(CITIES3));
    rows_rebuild();
    relayout();

    // the wire
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_CITIES;
    snprintf(j.zones[0], sizeof(ClZone), "Asia/Tokyo");
    snprintf(j.zones[1], sizeof(ClZone), "UTC");
    j.nzones = 2;
    put_cities_args(&buf, "r9", &j);
    CHECK(buf.p && strcmp(buf.p, "{\"req\":\"r9\",\"cities\":[\"Asia/Tokyo\",\"UTC\"]}") == 0, "clockSet cities arguments");
    free(buf.p);
    j.nzones = 0;
    memset(&buf, 0, sizeof(buf));
    put_cities_args(&buf, "r9", &j);
    CHECK(buf.p && strcmp(buf.p, "{\"req\":\"r9\",\"cities\":[]}") == 0, "an empty list is written as []");
    free(buf.p);
    {
        const char *SAVED = "{\"now\":1780000000000,\"cities\":[\"Asia/Tokyo\",\"UTC\"],\"sw\":{\"on\":0,\"start\":0,\"acc\":0,\"laps\":[]},\"swrev\":1,\"stored\":true}";
        j.nzones = 2;
        snprintf(j.req, sizeof(j.req), "q9");
        g_call = fake_call;
        script(SAVED, NULL, NULL);
        i = do_job(&j, why, sizeof(why), NULL);
        CHECK(i == JR_OK && g_ncalls == 1 && strcmp(g_fn[0], "clockSet") == 0 && strstr(g_fargs[0], "\"cities\":[\"Asia/Tokyo\",\"UTC\"]") && !strstr(g_fargs[0], "baseSwRev"), "a city change is one clockSet without baseSwRev");
        CHECK(g_ncities == 2 && strcmp(g_cities[1], "UTC") == 0, "the answer's list replaces ours");
        script(NULL, NULL, NULL);
        CHECK(do_job(&j, why, sizeof(why), NULL) == JR_RETRY, "no connection: retried");
        g_call = tailmon_call;
    }

    // no ICU: a short list for the search, "--:--" for the clocks, nothing breaks
    free(g_zlist);
    g_zlist = NULL;
    g_nzlist = 0;
    g_icu_off_test = TRUE;
    take_clock(_strdup(CITIES3));
    rows_rebuild();
    relayout();
    type_query(L"tok");
    CHECK(g_wq_on && g_nfound == 0, "without ICU: Tokyo is on the short list and already added");
    type_query(L"par");
    CHECK(g_nfound == 1 && strcmp(g_found[0], "Europe/Paris") == 0, "without ICU the short list answers (Paris)");
    type_query(L"");
    save(L"world-noicu");
    CHECK(!zone_offset("Asia/Tokyo", T, &off), "without ICU no offset");
    g_icu_off_test = FALSE;
    free(g_zlist);
    g_zlist = NULL;
    g_nzlist = 0;
    g_loff_test = 1 << 30;
    g_tab = TAB_ALARM;
    if (g_win) { g_gone_id[0] = 0; g_closing = TRUE; DestroyWindow(g_win); }
}

static void shots(const char *tag, void (*pal)(SecretaryPalette *), int tsize, UINT dpi)
{
    WCHAR name[64];
    open_win(pal, tsize, dpi);
    _snwprintf(name, 64, L"%hs-list", tag);
    save(name);
    click_hit(H_ROW, "a0000003", 0);
    _snwprintf(name, 64, L"%hs-open", tag);
    save(name);
    {   // a hovered weekday button must show on the white row (review: light press = line)
        int k;
        relayout();
        for (k = 0; k < g_nh; ++k)
            if (g_h[k].k == H_DAY && g_h[k].d == 2) { set_hover(&g_h[k]); break; }
        _snwprintf(name, 64, L"%hs-hover-day", tag);
        save(name);
        set_hover(NULL);
    }
    click_hit(H_TIME, "a0000003", 0);
    _snwprintf(name, 64, L"%hs-edit", tag);
    save(name);
    edit_end(FALSE);
    g_open_id[0] = 0;
    g_scroll = 0;   // the reveal of the row above left the list scrolled
    relayout();
    CHECK(click_hit(H_ROW, "a0000002", 0), "open a row to delete");
    CHECK(click_hit(H_DEL, "a0000002", 0), "delete it: the next picture has the undo bar");
    _snwprintf(name, 64, L"%hs-undo", tag);
    save(name);
    g_open_id[0] = 0;
    click_hit(H_TAB, NULL, TAB_TIMER);
    _snwprintf(name, 64, L"%hs-timers", tag);
    save(name);
    click_hit(H_TAB, NULL, TAB_SW);
    _snwprintf(name, 64, L"%hs-sw-run", tag);
    save(name);
    {   // stopped, five laps, so the best and worst show
        int k;
        long long t = 0, sp[5] = {9100, 7400, 8800, 12000, 8100};
        ZeroMemory(&g_sw, sizeof(g_sw));
        for (k = 0; k < 5; ++k) { t += sp[k]; g_sw.laps[k] = t; }
        g_sw.nlaps = 5;
        g_sw.acc = t + 1230;
        rows_rebuild();
        relayout();
        _snwprintf(name, 64, L"%hs-sw-stop", tag);
        save(name);
        take_clock(_strdup(CLOCK_RUN));
        rows_rebuild();
    }
    click_hit(H_TAB, NULL, TAB_WORLD);
    take_clock(_strdup("{\"now\":1780000000000,\"cities\":[\"Asia/Tokyo\",\"America/New_York\",\"Europe/London\",\"Asia/Kolkata\",\"Australia/Adelaide\"],\"sw\":{\"on\":0,\"start\":0,\"acc\":0,\"laps\":[]},\"swrev\":1}"));
    rows_rebuild();
    relayout();
    _snwprintf(name, 64, L"%hs-world", tag);
    save(name);
    type_query(L"s");
    _snwprintf(name, 64, L"%hs-world-search", tag);
    save(name);
    type_query(L"");
    take_clock(_strdup(CLOCK_RUN));
    click_hit(H_TAB, NULL, TAB_ALARM);
    click_hit(H_ADD, NULL, 0);
    _snwprintf(name, 64, L"%hs-new", tag);
    save(name);
    click_hit(H_NEWCANCEL, NULL, 0);
    {   // nothing yet
        EnterCriticalSection(&g_cs);
        g_nview = 0;
        LeaveCriticalSection(&g_cs);
        g_gone_id[0] = 0;
        rows_rebuild();
        _snwprintf(name, 64, L"%hs-empty", tag);
        save(name);
        click_hit(H_TAB, NULL, TAB_TIMER);
        _snwprintf(name, 64, L"%hs-timers-empty", tag);
        save(name);
    }
}

// The account changes: what the window holds, queued and read is the last one's and goes.
static void identity(void)
{
    ClJob j;
    LONG gen0;
    LRESULT cap;
    POINT sp;
    open_win(pal_light, 0, 96);
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_ADD;
    snprintf(j.id, sizeof(j.id), "idt1");
    lstrcpynW(j.text, L"queued under A", 100);
    queue_job(&j);
    CHECK(njobs() == 1 && g_nview > 0, "A's list and a change queued under A");
    gen0 = g_gen;
    clock_identity_changed();
    pump(80);
    CHECK(g_gen == gen0 + 1, "the generation moves");
    CHECK(njobs() == 0 && g_nview == 0 && g_nfails == 0, "B starts with no list, no queue, no refusals");
    CHECK(!g_loaded && !g_clock_loaded && g_swrev == 0 && !g_sw.on && !g_sw.acc && !g_sw.nlaps && g_ncities == 0, "B starts with no stopwatch, cities or first read");
    CHECK(g_ncshow == 0, "the window shows none of A's cities");
    world_add("Asia/Tokyo");
    CHECK(njobs() == 0, "a city added before B's first read queues nothing (it would write A's list into B)");
    CHECK(g_nrows == 0 && g_swv.acc == 0 && !g_swv.on, "the window shows none of A's rows or stopwatch");
    CHECK(!take_view(_strdup(VIEW)) && g_nview == 0, "a list asked for under A is dropped");
    CHECK(!take_clock(_strdup(CLOCK_RUN)) && g_swrev == 0 && !g_sw.on, "a stopwatch asked for under A is dropped");
    g_wgen = g_gen;   // the worker's next request begins under B
    CHECK(take_view(_strdup(VIEW)) && g_nview > 0, "a list asked for under B is taken");
    CHECK(take_clock(_strdup(CLOCK_RUN)) && g_swrev == 4, "a stopwatch asked for under B is taken");
    g_loaded = 1;
    // the header: a tab is a click, empty header is the caption
    sp.x = L.W / 2;
    sp.y = 3;
    ClientToScreen(g_win, &sp);
    cap = SendMessageW(g_win, WM_NCHITTEST, 0, MAKELPARAM((short)sp.x, (short)sp.y));
    CHECK(cap == HTCAPTION || cap == HTCLIENT, "the header answers");
    CHECK(click_hit(H_TAB, NULL, TAB_SW) && g_tab == TAB_SW, "the mouse reaches the stopwatch tab");
    CHECK(click_hit(H_TAB, NULL, TAB_ALARM) && g_tab == TAB_ALARM, "and back to the alarms");
}

// The waveform strip: the time <-> x mapping, the handles' limits, the peak reduction, and the real peaks of a committed FLAC.
static void waveform(void)
{
    AlarmTone t;
    BYTE bars[10];
    short pcm[8];
    BYTE fb[WF_BARS];
    long long dur = 0;
    ZeroMemory(&t, sizeof(t));
    CHECK(wf_x_of_ms(0, 10000, 100, 200) == 100 && wf_x_of_ms(10000, 10000, 100, 200) == 300 && wf_x_of_ms(5000, 10000, 100, 200) == 200, "wf: ms -> x");
    CHECK(wf_x_of_ms(-5, 10000, 100, 200) == 100 && wf_x_of_ms(99999, 10000, 100, 200) == 300 && wf_x_of_ms(5, 0, 100, 200) == 100, "wf: ms -> x clamps");
    CHECK(wf_ms_of_x(200, 10000, 100, 200) == 5000 && wf_ms_of_x(0, 10000, 100, 200) == 0 && wf_ms_of_x(999, 10000, 100, 200) == 10000, "wf: x -> ms");
    CHECK(wf_ms_of_x(103, 10000, 100, 200) % 100 == 0 && wf_ms_of_x(103, 10000, 100, 200) == 200, "wf: x -> ms snaps to 0.1 s");
    t.s = 1000; t.e = 5000;
    wf_drag_to(&t, 0, 4950, 600000);
    CHECK(t.s == 4900 && t.e == 5000, "wf: the start stops 0.1 s before the end");
    wf_drag_to(&t, 1, 100, 600000);
    CHECK(t.e == t.s + 100, "wf: the end stops 0.1 s after the start");
    t.s = 0; t.e = 5000;
    wf_drag_to(&t, 1, 500000, 600000);
    CHECK(t.e == TONE_MAX_MS && t.s == 0, "wf: the end stops 3 minutes after the start");
    t.s = 100000; t.e = 200000;
    wf_drag_to(&t, 0, 1000, 600000);
    CHECK(t.s == t.e - TONE_MAX_MS && t.s == 20000, "wf: the start stops 3 minutes before the end");
    wf_drag_to(&t, 1, 700000, 600000);
    CHECK(t.e <= 600000 && t.e - t.s <= TONE_MAX_MS, "wf: the end stays inside the file");
    // peaks: 4 frames into 2 bars, a negative peak counts, loud ones cap at 255, and a quiet file is raised
    memset(bars, 0, sizeof(bars));
    pcm[0] = 1280; pcm[1] = -2560; pcm[2] = 32767; pcm[3] = -32768;
    tone_peaks_add(bars, 2, 4, 0, pcm, 4, 1);
    CHECK(bars[0] == 20 && bars[1] == 255, "peaks: the loudest sample of each bar, capped");
    memset(bars, 0, sizeof(bars));
    pcm[0] = 128; pcm[1] = 0; pcm[2] = 64; pcm[3] = 0;   // stereo: 2 frames, the louder channel counts
    tone_peaks_add(bars, 2, 4, 2, pcm, 2, 2);
    CHECK(bars[0] == 0 && bars[1] == 1 && bars[2] == 0, "peaks: frame0 places the block, a stereo frame counts its louder channel");
    bars[0] = 10; bars[1] = 20;
    tone_peaks_norm(bars, 2);
    CHECK(bars[0] == 127 && bars[1] == 255, "peaks: the loudest bar becomes 255");
    memset(fb, 0, sizeof(fb));
    CHECK(tone_peaks(L"tools\\tone_test.flac", fb, WF_BARS, &dur) && dur > 900 && dur < 1100, "peaks: a real FLAC decodes to its length");
    {
        int i, zero = 0, top = 0;
        for (i = 0; i < WF_BARS; ++i) { if (!fb[i]) ++zero; if (fb[i] > top) top = fb[i]; }
        CHECK(zero == 0 && top == 255, "peaks: every bar of the FLAC has sound and the loudest is 255");
    }
    CHECK(!tone_peaks(L"tools\\no_such_file.flac", fb, WF_BARS, &dur), "peaks: a missing file fails");
}

// The strip in the open row: peaks load off the UI thread, the handles drag, and let go queues one tone patch.
static void waveform_ui(void)
{
    AlarmTone t;
    WCHAR cache[APP_PATH_MAX], dir[APP_PATH_MAX];
    int i, strip = -1, x0, w;
    ClJob j;
    ZeroMemory(&t, sizeof(t));
    if (!tone_file_hash(L"tools\\tone_test.flac", t.k)) { CHECK(0, "wf ui: hash of the FLAC"); return; }
    snprintf(t.n, sizeof(t.n), "tone_test.flac");
    t.s = 100; t.e = 900;
    if (!tone_dir(dir, APP_PATH_MAX)) { CHECK(0, "wf ui: the cache folder"); return; }
    CreateDirectoryW(dir, NULL);
    if (!tone_path(&t, cache, APP_PATH_MAX) || !CopyFileW(L"tools\\tone_test.flac", cache, FALSE)) { CHECK(0, "wf ui: the FLAC is cached"); return; }
    open_win(pal_light, 0, 96);
    for (i = 0; i < g_nview; ++i) if (strcmp(g_view[i].id, "a0000003") == 0) { g_view[i].has_tone = TRUE; g_view[i].tone = t; }
    rows_rebuild();
    relayout();
    g_open_id[0] = 0;
    click_hit(H_ROW, "a0000003", 0);
    g_scroll = L.scroll_max;   // the strip is below the fold of this small window
    relayout();
    save(L"wf-loading");   // a paint asks for the peaks
    pump(100);
    for (i = 0; i < 40 && !(wf_find(t.k, FALSE) && wf_find(t.k, FALSE)->state >= 2); ++i) { relayout(); pump(100); }
    CHECK(wf_find(t.k, FALSE) && wf_find(t.k, FALSE)->state == 2 && wf_find(t.k, FALSE)->dur > 900, "wf ui: the peaks arrive off the UI thread");
    relayout();
    save(L"wf-open");
    for (i = 0; i < g_nh; ++i) if (g_h[i].k == H_WF) strip = i;
    CHECK(strip >= 0, "wf ui: the strip is on the layout");
    if (strip < 0) return;
    {
        RECT r = g_h[strip].r;
        long long dur = wf_find(t.k, FALSE) ? wf_find(t.k, FALSE)->dur : 0;
        int pad = S(8), y = (r.top + r.bottom) / 2, xs, xm;
        ClItem *a;
        clear_jobs();
        x0 = r.left + pad;
        w = r.right - r.left - 2 * pad;
        xs = wf_x_of_ms(t.s, dur, x0, w);
        xm = wf_x_of_ms(500, dur, x0, w);
        SendMessageW(g_win, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(xs + 1, y));
        SendMessageW(g_win, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(xm, y));
        a = row_by_id("a0000003");
        CHECK(a && a->tone.s >= 400 && a->tone.s <= 600 && a->tone.e == 900, "wf ui: dragging the start moves it, the end stays");
        CHECK(njobs() == 0, "wf ui: nothing is queued while dragging");
        save(L"wf-drag");
        SendMessageW(g_win, WM_LBUTTONUP, 0, MAKELPARAM(xm, y));
        CHECK(njobs() == 1, "wf ui: letting go queues one change");
        j = last_job();
        CHECK(j.mask == PM_TONE && j.p.has_tone && j.p.tone.s == a->tone.s && j.p.tone.e == 900 && strcmp(j.p.tone.k, t.k) == 0, "wf ui: the patch holds the new part");
        a = row_by_id("a0000003");
        CHECK(a && a->tone.s == j.p.tone.s, "wf ui: the typed field shows the dragged start");
    }
    clear_jobs();
    if (g_win) { g_gone_id[0] = 0; g_closing = TRUE; DestroyWindow(g_win); g_closing = FALSE; }
    DeleteFileW(cache);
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
    if (!GetEnvironmentVariableW(L"AIMON_PREVIEW_NOART", NULL, 0)) aimon_empty_use_placeholders();   // a block where the art goes
    InitializeCriticalSection(&g_cs);
    g_inited = TRUE;   // no worker: the queue is read here
    CreateDirectoryW(g_folder, NULL);

    waveform();
    behaviour();
    guard_checks();
    waveform_ui();
    stopwatch();
    world();
    identity();
    shots("light-100", pal_light, 0, 96);
    shots("dark-100", pal_dark, 0, 96);
    shots("hc-100", pal_hc, 0, 96);
    shots("light-150", pal_light, 1, 144);
    shots("dark-130", pal_dark, 2, 96);
    shots("light-200", pal_light, 0, 192);
    shots("dark-200-130", pal_dark, 2, 192);
    if (g_win) { g_gone_id[0] = 0; g_closing = TRUE; DestroyWindow(g_win); }
    printf("%d checks, %d problem(s)\n", g_checks, g_warn);
    return g_warn ? 1 : 0;
}
