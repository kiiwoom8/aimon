// tools/bubble_preview.c - draws the pet's bubble (secretary.c draw_bubble) in its states to PNG files, without
// showing her: light and dark, the keyboard focus, hover, a press, the empty list and a scrolled long list, pinned
// rows, a typed filter, a row's inline menu, the undo note, the accents, the text sizes, High Contrast.
// Build and run: mingw32-make bubble-preview, then `tools/bubble_preview.exe <out-folder> [ko|en|ja]` (one PNG per state;
// the language is Korean unless given).
// It includes secretary.c to reach its static drawing code and links every module but main.c. The pins and use counts
// live in the registry: it saves this PC's and puts them back at the end.
// A button move's server call is recorded, never sent: this PC may be signed in, and the real one would move a button in
// that account's bubble (the checks of secretary_bubble_moved, 2026-12-09).
#define aimon_bubble_move preview_bubble_move
#define aimon_bubble_key preview_bubble_key
#include "../secretary.c"

static int g_moves_sent;
static char g_move_sent[64];
BOOL preview_bubble_move(const char *id, const char *ref, BOOL after, int seq)
{
    ++g_moves_sent;
    snprintf(g_move_sent, sizeof(g_move_sent), "%s %s %s %d", id, after ? "after" : "before", ref, seq);
    return TRUE;
}

static char g_key_sent[64];
BOOL preview_bubble_key(const char *id, char key, int seq)
{
    ++g_moves_sent;
    snprintf(g_key_sent, sizeof(g_key_sent), "%s %c %d", id, key ? key : '-', seq);
    return TRUE;
}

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
void app_quit_step(const WCHAR *step) { (void)step; }
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{ (void)threads; (void)names; (void)n; (void)until; (void)who; return 0; }
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }   // main.c's run record (touchpad.c tells it)

static const WCHAR *const names[] = {L"Gmail", L"YouTube", L"네이버 카페", L"Claude", L"쿠팡 장바구니 아주 긴 이름의 바로가기",
                                     L"GitHub", L"z wiki", L"ChatGPT", L"Notion", L"카카오맵", L"Figma"};

static int g_fail, g_checks;
#define CHECK(cond, what) do { ++g_checks; if (!(cond)) { ++g_fail; printf("FAIL: %s\n", what); } } while (0)


static void shortcuts(int n)
{
    int i;
    ZeroMemory(g_cfg.secretary_shortcuts, sizeof(g_cfg.secretary_shortcuts));
    for (i = 0; i < n; ++i) {
        lstrcpynW(g_cfg.secretary_shortcuts[i].label, names[i % 11], 64);
        lstrcpynW(g_cfg.secretary_shortcuts[i].target, i == 3 ? L"claude" : L"https://example.com", 64);
    }
}

static void save(const WCHAR *folder, const WCHAR *name)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    WCHAR path[MAX_PATH];
    Canvas out = {0};
    // the bubble over a mid-grey desktop, as on screen (its shadow and edges show)
    if (!make_canvas(&out, speech.size.cx, speech.size.cy)) return;
    GdipGraphicsClear(out.graphics, theme_now.surface == 0xff15171c ? 0xff3a3f4a : 0xffc9ced6);
    GdipDrawImageRectI(out.graphics, (GpImage *)speech.bitmap, 0, 0, speech.size.cx, speech.size.cy);
    GdipFlush(out.graphics, FlushIntentionSync);
    _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", folder, name);
    path[MAX_PATH - 1] = 0;
    GdipSaveImageToFile((GpImage *)out.bitmap, path, &png, NULL);
    free_canvas(&out);
}

// One state: n shortcuts, the theme, the pet's side; then the item states. Rows are built as open_bubble builds them.
static void state(int n, BOOL dark, BOOL left_side)
{
    shortcuts(n);
    base_count = n;
    list_slots = n < SECRETARY_BUBBLE_ROWS ? n : SECRETARY_BUBBLE_ROWS;
    filter[0] = comp[0] = 0;
    filter_len = 0;
    row_menu = -1;
    undo_until = 0;
    build_rows();
    action_count = 0;
    ZeroMemory(action_key, sizeof(action_key));
    actions[action_count++] = BUBBLE_ADD_PAGE;
    actions[action_count++] = BUBBLE_EDIT;
    actions[action_count++] = BUBBLE_WEB;
    actions[action_count++] = BUBBLE_QUIT;
    build_theme(dark, FALSE);
    bubble_left = left_side;
    make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
    bubble_at = (POINT){0, 0};
    pet_at = (POINT){0, px(80)};
    hover_item = press_item = lit_item = -1;
    press_in = focus_visible = FALSE;
    list_off = list_goal = 0;
    selected = -1;
    focus_item = 0;
    bubble_motion = FALSE;
    lit_since = animation_now() - 1000;
}

// The card menus: the tray's three items and the recorder's choice menu (a checked item, a grayed one, a submenu).
static const WCHAR *card_folder, *card_name;
static int card_hover;
static void card_hook(CardMenu *m)
{
    m->hover = card_hover;
    m->focus = card_hover;
    m->focus_vis = card_hover >= 0 && card_hover == 2;
    card_paint(m, 255);
    {
        WCHAR name[64];
        Canvas keep = speech;
        speech = m->canvas;
        _snwprintf(name, 64, L"%ls-%d", card_name, (int)dpi);
        name[63] = 0;
        theme_now.surface = bt->surface;
        save(card_folder, name);
        speech = keep;
    }
}

static void card_shot(const WCHAR *folder, const WCHAR *what, BOOL dark, BOOL tray, int hover)
{
    HMENU menu = CreatePopupMenu(), sub = CreatePopupMenu();
    POINT at = {40, 40};
    if (tray) {
        AppendMenuW(menu, MF_STRING, 1, L"아이몬을 이 PC로 소환");
        AppendMenuW(menu, MF_STRING, 2, L"아이몬 메뉴 열기");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, 3, L"종료");
    } else {
        AppendMenuW(sub, MF_STRING, 10, L"30분 뒤");
        AppendMenuW(menu, MF_STRING, 4, L"&1  화면 녹화 (이 모니터)");
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 5, L"&2  창 녹화: 없음");
        AppendMenuW(menu, MF_STRING | MF_CHECKED, 6, L"&3  아이몬만 녹화 (초록 배경)	Ctrl+R");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING | MF_POPUP, (UINT_PTR)sub, L"종료 예약");
        AppendMenuW(menu, MF_STRING, 7, L"녹화 폴더 열기");
    }
    card_folder = folder; card_name = what; card_hover = hover;
    card_shot_hook = card_hook;
    build_theme(dark, FALSE);
    card_run(menu, at, NULL, FALSE, 0);
    card_shot_hook = NULL;
    DestroyMenu(menu);
    DestroyMenu(sub);
}

static void shot(const WCHAR *folder, const WCHAR *what)
{
    WCHAR name[64];
    draw_bubble();
    _snwprintf(name, 64, L"%ls-%d", what, (int)dpi);
    name[63] = 0;
    save(folder, name);
}

// A received file's card and the schedule card, drawn as the note window draws them (no window): saved over a grey desktop.
static void note_shot(const WCHAR *folder, const WCHAR *name, BOOL dark, int kind)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    WCHAR path[MAX_PATH], file[96];
    Canvas out = {0};
    int w, h;
    build_theme(dark, FALSE);
    bt = &theme_now;
    note_kind = kind;
    note_hover = FALSE;
    note_life = SECRETARY_NOTE_ACTION_MS; note_rest = note_life * 2 / 3;   // the progress line, two thirds left
    if (kind == SECRETARY_CARD_DOWNLOAD) {   // aimon_aware.c: a finished download
        lstrcpynW(note_when, L"다운로드 완료", 24);
        lstrcpynW(note_title, L"report-final-v3.pdf", 128);
        note_sub[0] = 0;
        lstrcpynW(note_button, L"열기", 16);
    } else if (kind == SECRETARY_CARD_FILE) {
        lstrcpynW(note_when, L"파일이 왔어요", 24);
        lstrcpynW(note_title, L"여행 사진 모음 아주 긴 이름의 파일.zip", 128);
        lstrcpynW(note_sub, L"폰 Pixel 8에서", 64);
        lstrcpynW(note_button, L"폴더에서 보기", 16);
    } else if (kind == SECRETARY_CARD_NOTE) {   // aimon_notes.c: a note whose time came
        lstrcpynW(note_when, TX(T_NOTE_TITLE), 24);
        lstrcpynW(note_title, L"우유 사기", 128);
        lstrcpynW(note_sub, L"15:30", 64);
        lstrcpynW(note_button, TX(T_NOTE_DONE), 16);
        note_close[0] = 0;
    } else if (kind == SECRETARY_CARD_TIP) {    // aimon_notes.c: 바로가기 추천
        lstrcpynW(note_when, TX(T_MOD_TIPS), 24);
        _snwprintf(note_title, 128, TX(T_TIP_ASK), L"Slack");
        _snwprintf(note_sub, 64, TX(T_TIP_DAYS), 5);
        lstrcpynW(note_button, TX(T_TIP_ADD), 16);
        lstrcpynW(note_close, TX(T_TIP_NO), 16);
    } else if (kind == SECRETARY_CARD_ALARM) {  // aimon_alarm.c: an alarm rings (no time limit)
        lstrcpynW(note_when, L"07:00", 24);
        lstrcpynW(note_title, L"출근 준비", 128);
        _snwprintf(note_sub, 64, TX(T_AL_AGAIN_IN), 5);
        lstrcpynW(note_button, TX(T_AL_STOP), 16);
        lstrcpynW(note_close, TX(T_AL_AGAIN), 16);
        note_life = note_rest = 0;
    } else {
        lstrcpynW(note_when, L"10분 뒤", 24);
        lstrcpynW(note_title, L"팀 회의", 128);
        note_button[0] = 0;
        note_close[0] = 0;
    }
    note_left = TRUE;
    pet_at.x = 400; pet_at.y = 200;
    note_at.x = 100; note_at.y = 150 + px(CARD_Y - 4);
    w = px(BUBBLE_W); h = px(CARD_Y + note_height() + SHADOW_PAD);
    if (!make_canvas(&note_canvas, w, h)) return;
    draw_note();
    if (!make_canvas(&out, w, h)) return;
    GdipGraphicsClear(out.graphics, dark ? 0xff3a3f4a : 0xffc9ced6);
    GdipDrawImageRectI(out.graphics, (GpImage *)note_canvas.bitmap, 0, 0, w, h);
    GdipFlush(out.graphics, FlushIntentionSync);
    _snwprintf(file, 96, L"%ls-%d", name, (int)dpi);
    _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", folder, file);
    path[MAX_PATH - 1] = 0;
    GdipSaveImageToFile((GpImage *)out.bitmap, path, &png, NULL);
    free_canvas(&out);
    free_canvas(&note_canvas);
    note_canvas.graphics = NULL;
}

int main(void)
{
    GdiplusStartupInput input = {1, NULL, FALSE, FALSE};
    int argc = 0, i, scale;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const WCHAR *folder = argv && argc > 1 ? argv[1] : L".";
    const WCHAR *lang = argv && argc > 2 ? argv[2] : L"ko";
    int kept_uses[SECRETARY_SLOTS];
    BOOL kept_pin[SECRETARY_SLOTS];
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        kept_uses[i] = slotmeta_uses(i);
        kept_pin[i] = slotmeta_pinned(i);
        slotmeta_set(i, FALSE, 0);
    }
    g_cfg.secretary_lang = _wcsicmp(lang, L"en") == 0 ? 2 : _wcsicmp(lang, L"ja") == 0 ? 3 : 1;
    GdiplusStartup(&gdiplus, &input, NULL);
    QueryPerformanceFrequency(&animation_frequency);
    for (scale = 0; scale < 2; ++scale) {
        dpi = scale ? 144 : 96;
        g_cfg.module_shortcuts = 1;
        g_cfg.secretary_roam = 1;
        g_cfg.secretary_play = 0;
        g_cfg.secretary_size = 4;
        g_cfg.secretary_accent = g_cfg.secretary_tsize = 0;
        for (i = 0; i < ICON_MAX; ++i) icons[i].state = 3;   // no network in the preview: the letter avatars show
        icon_count = ICON_MAX;
        // light: hover on row 2, a press on 아이몬 메뉴
        state(5, FALSE, TRUE);
        hover_item = 1; relight(); lit_since -= 1000;
        press_item = act_base() + 2; press_in = TRUE;
        shot(folder, L"light-hover-press");
        // dark: the keyboard focus on 바로가기 편집, the bubble right of her
        state(5, TRUE, FALSE);
        focus_visible = TRUE; focus_item = act_base() + 1; relight(); lit_since -= 1000;
        shot(folder, L"dark-focus");
        // dark: eleven shortcuts scrolled to the middle, the mouse on 아이몬 종료
        state(11, TRUE, TRUE);
        list_off = list_goal = 60;
        hover_item = act_base() + 3; relight(); lit_since -= 1000;
        shot(folder, L"dark-scrolled");
        // light: no shortcuts yet
        state(0, FALSE, TRUE);
        actions[0] = BUBBLE_EDIT; actions[1] = BUBBLE_WEB; actions[2] = BUBBLE_QUIT; action_count = 3;   // odd: the last button spans the row
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        shot(folder, L"light-empty");
        // the opening animation's first frame (scale 0.86 about the tail's tip)
        state(5, TRUE, TRUE);
        draw_bubble();
        {
            const Canvas *c = bubble_picture(0.9);
            Canvas keep = speech;
            WCHAR name[64];
            speech = *c;
            _snwprintf(name, 64, L"dark-opening-%d", (int)dpi);
            save(folder, name);
            speech = keep;
        }
        // pinned and most used first (row 6 pinned, row 2 used nine times), then typed "g": the header shows it, the
        // list narrows in the same room, the first match has the focus
        state(11, FALSE, TRUE);
        slotmeta_set(5, TRUE, 3);
        slotmeta_set(1, FALSE, 9);
        build_rows();
        shot(folder, L"light-pinned-first");
        filter[0] = L'g'; filter[1] = 0; filter_len = 1;
        build_rows();
        focus_visible = TRUE; focus_item = 0; relight(); lit_since -= 1000;
        shot(folder, L"light-filter");
        // the account's other shortcuts (zlinks.c) after the numbered ones: two programs of this PC (one pinned) and two web
        // shortcuts past slot 30; the search finds them too
        {
            ZLink z[4];
            ZeroMemory(z, sizeof(z));
            snprintf(z[0].id, sizeof(z[0].id), "l0000000a"); lstrcpynW(z[0].label, L"메모장", ZLINK_LABEL_MAX);
            z[0].target = L"C:\\Windows\\notepad.exe"; z[0].pc = TRUE; z[0].ord = 101;
            snprintf(z[1].id, sizeof(z[1].id), "l0000000b"); lstrcpynW(z[1].label, L"계산기", ZLINK_LABEL_MAX);
            z[1].target = L"C:\\Windows\\System32\\calc.exe"; z[1].pc = TRUE; z[1].pin = 1; z[1].ord = 102;
            snprintf(z[2].id, sizeof(z[2].id), "l0000000c"); lstrcpynW(z[2].label, L"Wikipedia", ZLINK_LABEL_MAX);
            z[2].target = L"https://en.wikipedia.org/"; z[2].ord = 103;
            snprintf(z[3].id, sizeof(z[3].id), "l0000000d"); lstrcpynW(z[3].label, L"Hacker News", ZLINK_LABEL_MAX);
            z[3].target = L"https://news.ycombinator.com/"; z[3].ord = 104;
            zlinks_set_for_test(z, 4);
            state(6, FALSE, TRUE);
            base_count = 10;
            list_slots = SECRETARY_BUBBLE_ROWS < 10 ? SECRETARY_BUBBLE_ROWS : 10;
            build_rows();
            shot(folder, L"light-extra-rows");
            Sleep(600);   // the programs' icons come from the shell on threads
            shot(folder, L"light-extra-rows-icons");
            lstrcpynW(filter, L"w", 40); filter_len = 1;
            build_rows();
            shot(folder, L"light-extra-filter");
            filter[0] = 0; filter_len = 0;
            zlinks_set_for_test(NULL, 0);
        }
        // a filter that matches nothing, a Korean composition in the header
        state(8, TRUE, TRUE);
        lstrcpynW(filter, L"zz", 40); filter_len = 2; lstrcpynW(comp, L"ㅂ", 16);
        build_rows();
        shot(folder, L"dark-filter-none");
        // the action list as the bubble builds it with the 화면 녹화 module on: 바로가기 편집, 화면 녹화, 밥 주기, 아이몬 메뉴, 아이몬 종료
        // (five: the odd last button spans the row)
        state(5, FALSE, TRUE);
        actions[0] = BUBBLE_EDIT; actions[1] = BUBBLE_RECORD; actions[2] = BUBBLE_FEED; actions[3] = BUBBLE_WEB; actions[4] = BUBBLE_QUIT; action_count = 5;
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        shot(folder, L"light-five-actions");
        // with 파일 보내기 (she is shown here and signed in): six buttons, three rows of two
        state(5, FALSE, TRUE);
        actions[0] = BUBBLE_EDIT; actions[1] = BUBBLE_RECORD; actions[2] = BUBBLE_FEED; actions[3] = BUBBLE_FILE; actions[4] = BUBBLE_WEB; actions[5] = BUBBLE_QUIT; action_count = 6;
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        shot(folder, L"light-six-actions");
        state(5, TRUE, TRUE);
        actions[0] = BUBBLE_EDIT; actions[1] = BUBBLE_FEED; actions[2] = BUBBLE_FILE; actions[3] = BUBBLE_WEB; actions[4] = BUBBLE_QUIT; action_count = 5;   // odd: the last spans the row
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        shot(folder, L"dark-five-actions-file");
        // 말풍선 구성 (bubble_layout): the layout's order without its hidden buttons, then 아이몬 메뉴 and 아이몬 종료; with the
        // quick settings hidden (and the keyboard on the first button), and with every editable item hidden (dark)
        {
            // the third has a letter on some buttons (`id:k`): a keycap at the button's right edge; a repeated letter, an
            // upper-case one, one on quick and a word of two letters are dropped (the last: -record shows none)
            // the fourth gives 아이몬 메뉴 its letter (`web:k`, 2026-12-08)
            static const WCHAR *const layouts[4] = {L"note,feed,-page,edit,-screen,-record,file,-find,-quick",
                                                     L"-page,-edit,-screen,-record,-feed,-file,-find,-note,-quick",
                                                     L"note:m,feed:f,-page:p,edit:e,screen:f,record:rr,file:F,find,quick:q",
                                                     L"note:m,edit:e,-page,-screen,-record,-find,web:w"};
            static const WCHAR *const shots[4] = {L"layout-custom", L"layout-only-fixed-dark", L"layout-keys", L"layout-web-key"};
            int kinds[BUBBLE_ITEMS], n, k, v;
            BOOL off[BUBBLE_ITEMS];
            WCHAR keys[BUBBLE_ITEMS], web = 0;
            for (v = 0; v < 4; ++v) {
                lstrcpynW(g_cfg.secretary_bubble, layouts[v], 256);
                state(5, v == 1, TRUE);
                n = bubble_layout(g_cfg.secretary_bubble, kinds, off, keys, &quick_shown, &web);
                action_count = 0;
                for (k = 0; k < n; ++k)
                    if (!off[k]) { action_key[action_count] = keys[k]; actions[action_count++] = kinds[k]; }
                action_key[action_count] = web;
                actions[action_count++] = BUBBLE_WEB;
                action_key[action_count] = 0;
                actions[action_count++] = BUBBLE_QUIT;
                make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
                focus_visible = TRUE; focus_item = act_base(); relight(); lit_since -= 1000;
                shot(folder, shots[v]);
            }
            g_cfg.secretary_bubble[0] = 0;
            quick_shown = TRUE;
        }
        // a row's inline menu (right-click) with the mouse on 삭제, then the undo note after a deletion
        state(5, FALSE, TRUE);
        row_menu = 2;
        hover_item = rm_base() + 2; relight(); lit_since -= 1000;
        shot(folder, L"light-row-menu");
        state(5, TRUE, TRUE);
        undo_until = animation_now() + 5000;
        hover_item = undo_item(); relight(); lit_since -= 1000;
        shot(folder, L"dark-undo");
        // the accents (light and dark), the text sizes, High Contrast
        for (i = 1; i < 6; i += 2) {
            WCHAR name[32];
            g_cfg.secretary_accent = i;
            state(5, i == 3, TRUE);
            focus_visible = TRUE; focus_item = quick_base(); relight(); lit_since -= 1000;
            _snwprintf(name, 32, L"accent-%d", i);
            shot(folder, name);
        }
        g_cfg.secretary_accent = 0;
        for (i = 1; i < 3; ++i) {
            WCHAR name[32];
            g_cfg.secretary_tsize = i;
            bubble_free_fonts();
            state(5, FALSE, TRUE);
            _snwprintf(name, 32, L"text-size-%d", i);
            shot(folder, name);
        }
        g_cfg.secretary_tsize = 0;
        // 말풍선 테마: night sky, cherry blossom, mint, mono (the bubble with the keyboard focus, and the download card)
        for (i = 1; i < BUBBLE_THEMES; ++i) {
            WCHAR name[32];
            g_cfg.secretary_theme = i;
            state(5, FALSE, TRUE);
            focus_visible = TRUE; focus_item = quick_base(); relight(); lit_since -= 1000;
            _snwprintf(name, 32, L"theme-%d", i);
            shot(folder, name);
            _snwprintf(name, 32, L"theme-%d-download", i);
            note_shot(folder, name, FALSE, SECRETARY_CARD_DOWNLOAD);
        }
        g_cfg.secretary_theme = 0;
        bubble_free_fonts();
        state(5, FALSE, TRUE);
        build_theme(FALSE, TRUE);
        hover_item = 1; relight(); lit_since -= 1000;
        shot(folder, L"high-contrast");
        bubble_free_fonts();
        // 날씨 기분: the weather line in the header (light, dark, High Contrast, with the filter open, a long list)
        g_cfg.module_weather = g_cfg.weather_line = 1;
        lstrcpynW(weather_text, L"서울 · 맑음 12°", 96);
        state(5, FALSE, TRUE);
        shot(folder, L"weather-light");
        state(5, TRUE, TRUE);
        shot(folder, L"weather-dark");
        state(5, FALSE, TRUE);
        build_theme(FALSE, TRUE);
        shot(folder, L"weather-high-contrast");
        state(5, FALSE, TRUE);
        lstrcpynW(filter, L"gm", 40); filter_len = 2;
        build_rows();
        shot(folder, L"weather-filter");
        g_cfg.secretary_tsize = 1;
        bubble_free_fonts();
        state(5, FALSE, TRUE);
        shot(folder, L"weather-text-size-1");
        g_cfg.secretary_tsize = 2;
        bubble_free_fonts();
        state(5, FALSE, TRUE);
        shot(folder, L"weather-text-size-2");
        g_cfg.secretary_tsize = 0;
        bubble_free_fonts();
        state(11, TRUE, TRUE);
        shot(folder, L"weather-11-rows");
        weather_text[0] = 0;
        g_cfg.module_weather = g_cfg.weather_line = 0;
        note_shot(folder, L"card-schedule-light", FALSE, 0);
        note_shot(folder, L"card-file-light", FALSE, SECRETARY_CARD_FILE);
        note_shot(folder, L"card-file-dark", TRUE, SECRETARY_CARD_FILE);
        note_shot(folder, L"card-download-light", FALSE, SECRETARY_CARD_DOWNLOAD);
        note_shot(folder, L"card-download-dark", TRUE, SECRETARY_CARD_DOWNLOAD);
        note_shot(folder, L"card-note-light", FALSE, SECRETARY_CARD_NOTE);
        note_shot(folder, L"card-note-dark", TRUE, SECRETARY_CARD_NOTE);
        note_shot(folder, L"card-tip-light", FALSE, SECRETARY_CARD_TIP);
        note_shot(folder, L"card-tip-dark", TRUE, SECRETARY_CARD_TIP);
        note_shot(folder, L"card-alarm-light", FALSE, SECRETARY_CARD_ALARM);
        note_shot(folder, L"card-alarm-dark", TRUE, SECRETARY_CARD_ALARM);
        offscreen = TRUE;
        note_shot(folder, L"card-alarm-corner", FALSE, SECRETARY_CARD_ALARM);   // she is not on the screen: no tail
        offscreen = FALSE;
        card_shot(folder, L"card-tray-light", FALSE, TRUE, 1);
        card_shot(folder, L"card-tray-dark", TRUE, TRUE, 2);
        card_shot(folder, L"card-record-dark", TRUE, FALSE, 4);
        card_shot(folder, L"card-record-light", FALSE, FALSE, 3);
        // The open bubble refreshed from new settings (zsync.c brought a layout under it; secretary_config_changed): the same
        // card with the new buttons and their letters, what was typed and the focus kept; a letter presses only the first key
        {
            int before;
            state(5, FALSE, TRUE);
            lstrcpynW(g_cfg.secretary_bubble, L"feed:f,edit:e,-page,-screen,-record,-file,-find,-note", 256);
            opened = TRUE;
            {   // the 바로가기 module off ([modules] shortcuts): no row, no 바로가기 편집, the number keys and typing do nothing; the
                // settings keep every shortcut, and on again they are all back
                int full, slots_before = 0, slots_after = 0, k;
                SecretaryShortcut kept[SECRETARY_SLOTS];
                CopyMemory(kept, g_cfg.secretary_shortcuts, sizeof(kept));
                for (k = 0; k < SECRETARY_SLOTS; ++k) slots_before += g_cfg.secretary_shortcuts[k].target[0] != 0;
                build_bubble(FALSE, TRUE);
                full = speech.size.cy;
                g_cfg.module_shortcuts = 0;
                filter[0] = L'g'; filter[1] = 0; filter_len = 1;
                build_bubble(FALSE, TRUE);
                shot(folder, L"shortcuts-off");
                CHECK(row_count == 0 && base_count == 0 && filter_len == 0, "shortcuts off: no rows, the typed filter is gone");
                for (k = 0; k < action_count; ++k) CHECK(actions[k] != BUBBLE_EDIT && actions[k] != BUBBLE_ADD_PAGE, "shortcuts off: no 바로가기 편집, no 이 페이지 추가");
                CHECK(speech.size.cy < full && list_area() == -9 && visible_rows() == 0, "shortcuts off: the list takes no room");
                select_slot(0);
                CHECK(pending_slot < 0 && opened, "shortcuts off: a number key opens nothing");
                filter_add(L"g");
                CHECK(filter_len == 0, "shortcuts off: typing filters nothing");
                CHECK(free_slot() < 0, "shortcuts off: nothing can be added");
                for (k = 0; k < SECRETARY_SLOTS; ++k) slots_after += g_cfg.secretary_shortcuts[k].target[0] != 0;
                CHECK(slots_after == slots_before && memcmp(kept, g_cfg.secretary_shortcuts, sizeof(kept)) == 0, "shortcuts off: the shortcuts are kept");
                g_cfg.module_shortcuts = 1;
                build_bubble(FALSE, TRUE);
                CHECK(row_count == 5 && speech.size.cy == full, "shortcuts on again: all rows are back");
                state(5, FALSE, TRUE);
                opened = TRUE;
            }
            bubble_front = NULL;
            action_count = 0;
            build_bubble(FALSE, TRUE);   // from the layout now in the settings
            before = speech.size.cy;
            CHECK(action_count == 4, "refresh: feed, edit, 아이몬 메뉴, 아이몬 종료");
            CHECK(actions[0] == BUBBLE_FEED && action_key[0] == L'f' && actions[1] == BUBBLE_EDIT && action_key[1] == L'e', "refresh: buttons and letters");
            CHECK(action_key[2] == 0 && action_key[3] == 0, "refresh: the fixed two have no letter");
            CHECK(key_action('F') == 0 && key_action('e') == 1 && key_action('x') == -1 && key_action('1') == -1 && key_action(0xC9C0) == -1,
                  "key_action: letters of either case, nothing else");
            filter[0] = L'g'; filter[1] = 0; filter_len = 1;
            focus_item = act_base() + 1;
            focus_visible = TRUE;
            lstrcpynW(g_cfg.secretary_bubble, L"edit:e,feed:f,-page,-screen,-record,-file,-find,-note,-quick", 256);
            refresh_bubble();
            CHECK(opened && filter_len == 1 && filter[0] == L'g', "refresh: what was typed stays");
            CHECK(actions[0] == BUBBLE_EDIT && action_key[0] == L'e' && actions[1] == BUBBLE_FEED && action_key[1] == L'f', "refresh: the new order");
            CHECK(!quick_shown && speech.size.cy < before, "refresh: the card is shorter without the quick settings");
            CHECK(focus_item < row_count + quick_n() + action_count, "refresh: the focus is on an item");
            lstrcpynW(g_cfg.secretary_bubble, L"feed:f,edit:f,-page:p,screen:mm,quick:q", 256);
            refresh_bubble();
            CHECK(action_key[0] == L'f' && action_key[1] == 0, "a letter given twice stays with the first button");
            opened = FALSE;
            action_count = 2;
            refresh_bubble();
            CHECK(action_count == 2, "a closed bubble is not built by a refresh");
            CHECK(!opened && key_action('f') == -1, "no letter works while the bubble is closed");
            // 아이몬 메뉴's letter (`web:k`, 2026-12-08): the second-to-last button gets it, wherever the word stands; a letter a
            // button before it has, a hidden `-web`, a bare `web` and a second `web` give it none; 아이몬 종료 never has one
            {
                int kinds[BUBBLE_ITEMS], n;
                BOOL off[BUBBLE_ITEMS], quick;
                WCHAR keys[BUBBLE_ITEMS], web = 1;
                n = bubble_layout(L"web:w,note:m", kinds, off, keys, &quick, &web);
                CHECK(n == BUBBLE_ITEMS - 1 && web == L'w', "web:w gives 아이몬 메뉴 its letter, and is no button of the layout");
                bubble_layout(L"note:m,web:m", kinds, off, keys, &quick, &web);
                CHECK(web == 0, "a letter a button has is not 아이몬 메뉴's");
                bubble_layout(L"-web:w", kinds, off, keys, &quick, &web);
                CHECK(web == 0, "-web gives no letter");
                bubble_layout(L"web,web:w", kinds, off, keys, &quick, &web);
                CHECK(web == 0, "a second web is skipped");
                bubble_layout(L"web:W", kinds, off, keys, &quick, &web);
                CHECK(web == L'w', "an upper-case letter is read as lower case");
                bubble_layout(L"edit:w,web:w", kinds, off, keys, &quick, &web);
                CHECK(web == 0 && keys[0] == L'w', "the first word keeps a letter given twice");
                state(5, FALSE, TRUE);
                lstrcpynW(g_cfg.secretary_bubble, L"edit:e,web:w", 256);
                opened = TRUE;
                build_bubble(FALSE, TRUE);
                CHECK(actions[action_count - 2] == BUBBLE_WEB && action_key[action_count - 2] == L'w' &&
                      actions[action_count - 1] == BUBBLE_QUIT && action_key[action_count - 1] == 0, "아이몬 메뉴 has W, 아이몬 종료 none");
                CHECK(key_action('w') == action_count - 2, "W presses 아이몬 메뉴");
                opened = FALSE;
            }
            g_cfg.secretary_bubble[0] = 0;
            quick_shown = TRUE;
            printf("bubble refresh and keys: %d checks, %d failed\n", g_checks, g_fail);
        }
        // Reordering by drag (2026-12-08): the plan keeps the filled slots filled and shifts only what lies between
        {
            BOOL filled[SECRETARY_SLOTS] = {0};
            int from[SECRETARY_SLOTS], i2;
            filled[0] = filled[1] = filled[4] = filled[7] = TRUE;   // A B . . C . . D
            CHECK(slot_move_plan(filled, 7, 1, FALSE, from) && from[0] == 0 && from[1] == 7 && from[4] == 1 && from[7] == 4,
                  "D before B: A D B C in the same filled slots");
            CHECK(slot_move_plan(filled, 0, 4, TRUE, from) && from[0] == 1 && from[1] == 4 && from[4] == 0 && from[7] == 7,
                  "A after C: B C A D");
            CHECK(slot_move_plan(filled, 0, 7, TRUE, from) && from[0] == 1 && from[1] == 4 && from[4] == 7 && from[7] == 0,
                  "A after D: to the end");
            CHECK(slot_move_plan(filled, 4, 0, FALSE, from) && from[0] == 4 && from[1] == 0 && from[4] == 1, "C before A: to the top");
            CHECK(!slot_move_plan(filled, 1, 4, FALSE, from), "B before C: where it is, nothing moves");
            CHECK(!slot_move_plan(filled, 1, 0, TRUE, from), "B after A: where it is, nothing moves");
            CHECK(!slot_move_plan(filled, 2, 0, FALSE, from) && !slot_move_plan(filled, 1, 3, FALSE, from) &&
                  !slot_move_plan(filled, 1, 1, FALSE, from), "an empty slot or the same one: nothing moves");
            for (i2 = 0; i2 < SECRETARY_SLOTS; ++i2)
                if (!filled[i2]) CHECK(from[i2] == i2, "an empty slot stays empty");
            printf("bubble reorder plan: %d checks, %d failed\n", g_checks, g_fail);
        }
        // One order for every row (2026-12-12; Kim: "shortcut sequence not applied ... automatic reassigning numbers"): pinned first,
        // the folder's place, `ord`, id; a numbered slot takes its place from the link with its text; a number is the place in the list.
        {
            ZLink z[6];
            char id[12];
            int lo, hi, k;
            for (k = 0; k < SECRETARY_SLOTS; ++k) slotmeta_set(k, FALSE, 0);   // the earlier pictures pinned some
            ZeroMemory(g_cfg.secretary_shortcuts, sizeof(g_cfg.secretary_shortcuts));
            lstrcpynW(g_cfg.secretary_shortcuts[0].label, L"Alpha", 80); lstrcpynW(g_cfg.secretary_shortcuts[0].target, L"https://a.example/", 64);
            lstrcpynW(g_cfg.secretary_shortcuts[5].label, L"Beta", 80);  lstrcpynW(g_cfg.secretary_shortcuts[5].target, L"https://b.example/", 64);
            lstrcpynW(g_cfg.secretary_shortcuts[7].label, L"Gamma", 80); lstrcpynW(g_cfg.secretary_shortcuts[7].target, L"https://c.example/", 64);
            ZeroMemory(z, sizeof(z));
            snprintf(z[0].id, 12, "la"); lstrcpynW(z[0].label, L"Alpha", 80); z[0].target = L"https://a.example/"; z[0].ord = 1;
            snprintf(z[1].id, 12, "lb"); lstrcpynW(z[1].label, L"Beta", 80);  z[1].target = L"https://b.example/"; z[1].ord = 2;
            snprintf(z[2].id, 12, "lc"); lstrcpynW(z[2].label, L"Gamma", 80); z[2].target = L"https://c.example/"; z[2].ord = 3;
            snprintf(z[3].id, 12, "lp"); lstrcpynW(z[3].label, L"Notepad", 80); z[3].target = L"C:\\Windows\\notepad.exe"; z[3].pc = TRUE; z[3].ord = 1.5;
            zlinks_set_for_test(z, 4);
            list_shown = TRUE;
            build_rows();
            CHECK(row_count == 4 && all_count == 4, "order: three slots and a program, the slots' own links are no rows of their own");
            CHECK(rows[0] == 0 && rows[1] == SECRETARY_SLOTS + 3 && rows[2] == 5 && rows[3] == 7,
                  "order: the program sits between Alpha and Beta by its ord (not after every slot)");
            CHECK(row_num[0] == 1 && row_num[SECRETARY_SLOTS + 3] == 2 && row_num[5] == 3 && row_num[7] == 4,
                  "numbers: places in the list, no gaps (slot 6 is number 3, slot 8 number 4)");
            CHECK(all_rows[2] == 5 && all_rows[0] == 0, "the keys 1-9 open all_rows by place");
            // a pin comes first, then a folder (rank 1) after the root whatever its ord
            z[2].pin = 1;
            z[0].frank = 1;
            zlinks_set_for_test(z, 4);
            build_rows();
            CHECK(rows[0] == 7 && rows[1] == SECRETARY_SLOTS + 3 && rows[2] == 5 && rows[3] == 0,
                  "order: pinned first, then the root, then the folder's rows (Alpha is in folder 1)");
            CHECK(row_num[0] == 4 && row_num[7] == 1, "numbers follow the order again");
            z[2].pin = 0;
            z[0].frank = 0;
            zlinks_set_for_test(z, 4);
            build_rows();
            // a slot with a link takes its pin from the link (the slots document may not have arrived), and the numbers stay
            // those of the list as it shows after a balloon asked for a slot's number
            z[1].pin = 1;
            zlinks_set_for_test(z, 4);
            build_rows();
            CHECK(row_pinned(5) && rows[0] == 5 && row_num[5] == 1, "a slot's pin is its link's pin: Beta pinned goes first");
            CHECK(slot_number(7) == 4 && all_count == 4 && all_rows[0] == 5 && row_num[5] == 1, "slot_number leaves the list's order as it was");
            z[1].pin = 0;
            zlinks_set_for_test(z, 4);
            build_rows();
            // a drag: the program after Gamma (zlinks_move gives it an ord between Gamma's and nothing: last), Beta before Alpha
            move_group(1, &lo, &hi);
            CHECK(lo == 0 && hi == 3, "move group: every row of the root, unpinned, can be dragged among the others");
            CHECK(move_row(1, 3), "move: the program to the end");
            CHECK(zlinks_at(3)->ord == 4, "move: it takes the ord after Gamma's at once");
            build_rows();
            CHECK(rows[0] == 0 && rows[1] == 5 && rows[2] == 7 && rows[3] == SECRETARY_SLOTS + 3, "move: Alpha, Beta, Gamma, Notepad");
            CHECK(move_row(1, 0), "move: Beta to the top");
            CHECK(zlinks_at(slot_link[5])->ord == 0, "move: before Alpha: one below Alpha's ord");
            build_rows();
            CHECK(rows[0] == 5 && rows[1] == 0 && row_num[5] == 1 && row_num[0] == 2, "move: Beta is number 1, Alpha number 2");
            row_link_id(rows[0], id);
            CHECK(strcmp(id, "lb") == 0, "a slot row moves by its link's id");
            CHECK(!move_row(0, 0) && !move_row(0, 9), "move: onto itself or out of its group: nothing");
            // no links read yet: the slots keep their order by number and move together; the numbers are still places
            zlinks_set_for_test(NULL, 0);
            build_rows();
            CHECK(rows[0] == 0 && rows[1] == 5 && rows[2] == 7 && row_num[7] == 3, "no links: slot order, numbers are places");
            move_group(1, &lo, &hi);
            CHECK(lo == 0 && hi == 2, "no links: the slots move among themselves by their texts");
            // a slot whose link is not read yet beside a program: the program cannot be moved by a slot plan
            z[0].ord = 1; z[1].ord = 2;
            zlinks_set_for_test(&z[3], 1);   // only the program
            build_rows();
            move_group(1, &lo, &hi);
            CHECK(rows[1] == SECRETARY_SLOTS && lo == 1 && hi == 1, "unlinked slots beside a program: nothing moves (a slot plan cannot place a program)");
            zlinks_set_for_test(NULL, 0);
            ZeroMemory(g_cfg.secretary_shortcuts, sizeof(g_cfg.secretary_shortcuts));
            printf("bubble shared order: %d checks, %d failed\n", g_checks, g_fail);
        }
        // a carried row: lifted over the others, which slid aside (row 1 carried down past row 2, half way to row 3)
        state(6, FALSE, TRUE);
        opened = TRUE;
        move_item = 1;
        move_lo = 0;
        move_hi = row_count - 1;
        move_top = ROW_PITCH * 2 + 14;
        move_to = 2;
        row_shift[2] = -ROW_PITCH;
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        shot(folder, L"light-carry");
        state(6, TRUE, TRUE);
        move_item = 3; move_lo = 0; move_hi = row_count - 1; move_top = 30; move_to = 1;
        row_shift[1] = row_shift[2] = ROW_PITCH;
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        shot(folder, L"dark-carry");
        move_reset();
        // A button moved by drag (bmove_*, 2026-12-08): the layout text a move writes, then a carried button over the others
        {
            WCHAR out[256];
            int j, steps;
            CHECK(bubble_layout_move(L"", BUBBLE_NOTE, BUBBLE_ADD_PAGE, FALSE, out, 256) &&
                  wcscmp(out, L"note,page,edit,screen,record,feed,file,find,alarm,dismiss") == 0, "move: note first, from the default");
            CHECK(bubble_layout_move(L"note:m,-feed,edit,web:w,-quick", BUBBLE_EDIT, BUBBLE_NOTE, FALSE, out, 256) &&
                  wcscmp(out, L"edit,note:m,-feed,page,screen,record,file,find,alarm,dismiss,-quick,web:w") == 0,
                  "move: hidden buttons, letters, -quick and web:w stay");
            CHECK(bubble_layout_move(L"note:m,-feed,edit", BUBBLE_NOTE, BUBBLE_DISMISS, TRUE, out, 256) &&
                  wcscmp(out, L"-feed,edit,page,screen,record,file,find,alarm,dismiss,note:m") == 0, "move: after the last");
            CHECK(!bubble_layout_move(L"", BUBBLE_NOTE, BUBBLE_NOTE, FALSE, out, 256) &&
                  !bubble_layout_move(L"", BUBBLE_WEB, BUBBLE_NOTE, FALSE, out, 256) &&
                  !bubble_layout_move(L"", BUBBLE_NOTE, BUBBLE_QUIT, FALSE, out, 256) &&
                  !bubble_layout_move(L"", BUBBLE_NOTE, BUBBLE_EDIT, FALSE, out, 8), "move: not onto itself, never 아이몬 메뉴 or 종료, room checked");
            state(3, FALSE, TRUE);
            lstrcpynW(g_cfg.secretary_bubble, L"edit,feed,note", 256);
            opened = TRUE;
            build_bubble(FALSE, TRUE);
            CHECK(bmove_count() == action_count - 2 && bmove_count() >= 2, "move: every button but the last two moves");
            CHECK(!bmove_can(action_count - 2) && !bmove_can(action_count - 1) && bmove_can(0), "move: 아이몬 메뉴 and 아이몬 종료 never");
            bmove_item = 0;   // 바로가기 편집 carried to the second row's right, past 밥 주기 and the next
            bmove_from = (POINT){px(action_rect(0).left + 20), px(action_rect(0).top + 10)};
            bmove_gx = 20;
            bmove_gy = 10;
            bmove_track(px(action_rect(3).left + 30), px(action_rect(3).top + 14));
            CHECK(bmove_to == 3 || bmove_to == bmove_count() - 1, "move: it would land where it is held");
            for (steps = 0; steps < 200 && bmove_tick(); ++steps) {}
            CHECK(steps < 200, "move: the others settle");
            for (j = 1; j <= bmove_to && j < action_count; ++j)
                CHECK(fabs(action_rect(j).left + bshift_x[j] - action_rect(j - 1).left) < 1 &&
                      fabs(action_rect(j).top + bshift_y[j] - action_rect(j - 1).top) < 1, "move: the ones it passed slid one place back");
            CHECK(fabs(bshift_x[action_count - 1]) < 0.01 && fabs(bshift_y[action_count - 1]) < 0.01, "move: 아이몬 종료 stays");
            make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
            shot(folder, L"light-button-carry");
            secretary_dismiss();   // closing mid-carry lets the button go: a release during the close moves nothing
            CHECK(bmove_item < 0 && bmove_pending < 0 && fabs(bshift_x[1]) < 0.01, "move: closing the bubble ends the carry");
            g_cfg.secretary_bubble[0] = 0;
            // The moves waiting for the server (미나미 #30): one in flight; its answer sends the next; a failed one is left out
            // and the bubble shows the confirmed layout with the ones still waiting; the last answer ends the wait.
            bubble_confirmed[0] = 0;
            g_moves_sent = 0;
            bmove_queue[0].kind = BUBBLE_NOTE; bmove_queue[0].ref = BUBBLE_ADD_PAGE; bmove_queue[0].after = FALSE;
            bmove_queue[1].kind = BUBBLE_FIND; bmove_queue[1].ref = BUBBLE_EDIT; bmove_queue[1].after = TRUE;
            bmove_queued = 2;
            bmove_seq = 40;
            lstrcpynW(bubble_moved, L"(both moves)", 256);
            secretary_bubble_moved(39, TRUE, L"page");
            CHECK(bmove_queued == 2 && g_moves_sent == 0 && wcscmp(bubble_moved, L"(both moves)") == 0,
                  "move answer: another move's answer changes nothing");
            secretary_bubble_moved(40, FALSE, NULL);
            bubble_layout_move(L"", BUBBLE_FIND, BUBBLE_EDIT, TRUE, out, 256);
            CHECK(bmove_queued == 1 && g_moves_sent == 1 && strcmp(g_move_sent, "find after edit 41") == 0,
                  "move answer: after a failure the next move goes");
            CHECK(wcscmp(bubble_moved, out) == 0, "move answer: the bubble shows the confirmed layout with the waiting move");
            secretary_bubble_moved(41, TRUE, L"");
            CHECK(bmove_queued == 0 && g_moves_sent == 1 && !bubble_moved[0] && !bubble_confirmed[0],
                  "move answer: the last answer ends the wait (the account's layout, the same as here: nothing written)");
            // A letter set in the bubble itself (2026-12-12): the layout text, a letter taken from the button that had it, the
            // waiting queue, and the waiting-for-a-letter state of a button (never 아이몬 종료)
            CHECK(bubble_layout_setkey(L"", BUBBLE_FILE, L'c', out, 256) &&
                  wcscmp(out, L"page,edit,screen,record,feed,file:c,find,note,alarm,dismiss") == 0, "key: a letter on a button of the default layout");
            CHECK(bubble_layout_setkey(L"note:m,-feed,edit,web:w,-quick", BUBBLE_EDIT, L'w', out, 256) &&
                  wcscmp(out, L"note:m,-feed,edit:w,page,screen,record,file,find,alarm,dismiss,-quick") == 0,
                  "key: the letter goes to the button that asks, 아이몬 메뉴 loses it; hidden and -quick stay");
            CHECK(bubble_layout_setkey(L"note:m,edit,web:w", BUBBLE_WEB, L'm', out, 256) &&
                  wcscmp(out, L"note,edit,page,screen,record,feed,file,find,alarm,dismiss,web:m") == 0, "key: 아이몬 메뉴 takes a button's letter");
            CHECK(bubble_layout_setkey(L"note:m,edit:e", BUBBLE_NOTE, 0, out, 256) &&
                  wcscmp(out, L"note,edit:e,page,screen,record,feed,file,find,alarm,dismiss") == 0, "key: Backspace takes the letter away");
            CHECK(!bubble_layout_setkey(L"", BUBBLE_QUIT, L'q', out, 256) && !bubble_layout_setkey(L"", BUBBLE_NOTE, L'n', out, 8),
                  "key: never 아이몬 종료, room checked");
            {   // the server without bubbleKey (aimon_net.c bubble_key_by_put): the layout text and the pet document's JSON
                char cur[300], pet[600];
                CHECK(secretary_bubble_key_text("note:m,-feed,edit,web:w,-quick", "edit", 'w', cur, sizeof(cur)) &&
                      strcmp(cur, "note:m,-feed,edit:w,page,screen,record,file,find,alarm,dismiss,-quick") == 0,
                      "key put: the layout text as bubbleKey writes it (the letter moves, 아이몬 메뉴 loses it)");
                CHECK(secretary_bubble_key_text("", "web", 'q', cur, sizeof(cur)) && strstr(cur, "web:q") &&
                      !secretary_bubble_key_text("", "quit", 'q', cur, sizeof(cur)) && !secretary_bubble_key_text("", "nope", 'q', cur, sizeof(cur)),
                      "key put: 아이몬 메뉴 yes, 아이몬 종료 and an unknown id no");
                CHECK(secretary_pet_with_bubble("{\"roam\":1,\"bubble\":\"old\",\"by\":\"web\"},\"at\":5}", "note:m", pet, sizeof(pet)) &&
                      strcmp(pet, "{\"roam\":1,\"bubble\":\"note:m\",\"by\":\"web\"}") == 0,
                      "key put: the bubble member is replaced, the others stay, what follows the object is left out");
                CHECK(secretary_pet_with_bubble("{\"roam\":1,\"x\":{\"bubble\":\"in\",\"a\":[1,\"}\"]},\"s\":\"a\\\"b\"}", "edit:e", pet, sizeof(pet)) &&
                      strcmp(pet, "{\"bubble\":\"edit:e\",\"roam\":1,\"x\":{\"bubble\":\"in\",\"a\":[1,\"}\"]},\"s\":\"a\\\"b\"}") == 0,
                      "key put: a member without bubble gets one first; nested bubbles, braces in strings and escapes are not touched");
                CHECK(secretary_pet_with_bubble(" {} ", "a:b", pet, sizeof(pet)) && strcmp(pet, "{\"bubble\":\"a:b\"}") == 0 &&
                      !secretary_pet_with_bubble("[1]", "a", pet, sizeof(pet)) && !secretary_pet_with_bubble("{\"a\":1}", "A\"", pet, sizeof(pet)) &&
                      !secretary_pet_with_bubble("{\"a\":1}", "note:m", pet, 8),
                      "key put: an empty object, not an object, a bad text and no room are refused");
            }
            g_moves_sent = 0;
            g_cfg.secretary_bubble[0] = 0;
            bubble_confirmed[0] = 0;
            bmove_queue[0].kind = BUBBLE_NOTE; bmove_queue[0].keyop = TRUE; bmove_queue[0].letter = L'n';
            bmove_queue[1].kind = BUBBLE_WEB; bmove_queue[1].keyop = TRUE; bmove_queue[1].letter = L'n';
            bmove_queue[2].kind = BUBBLE_FIND; bmove_queue[2].ref = BUBBLE_EDIT; bmove_queue[2].after = TRUE; bmove_queue[2].keyop = FALSE;
            bmove_queued = 3;
            bmove_seq = 50;
            secretary_bubble_moved(50, TRUE, L"note:n");
            CHECK(bmove_queued == 2 && g_moves_sent == 1 && strcmp(g_key_sent, "web n 51") == 0, "key answer: the next letter goes to the server");
            CHECK(bubble_layout_setkey(L"note:n", BUBBLE_WEB, L'n', out, 256) && wcscmp(bubble_moved, L"") != 0 &&
                  wcsstr(bubble_moved, L"web:n") && !wcsstr(bubble_moved, L"note:n"), "key answer: the bubble shows the waiting letters on the confirmed layout");
            secretary_bubble_moved(51, FALSE, NULL);
            secretary_bubble_moved(52, TRUE, L"");
            CHECK(bmove_queued == 0 && !bubble_moved[0], "key answer: the last answer ends the wait");
            bmove_queue[0].keyop = bmove_queue[1].keyop = bmove_queue[2].keyop = FALSE;
            g_cfg.secretary_bubble[0] = 0;
            state(3, FALSE, TRUE);
            opened = TRUE;
            build_bubble(FALSE, TRUE);
            CHECK(key_can(0) && key_can(action_count - 2) && !key_can(action_count - 1), "key: any button but 아이몬 종료");
            key_begin(1);
            CHECK(key_item == 1 && focus_item == act_base() + 1, "key: right-click puts the button on waiting for its letter");
            make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
            shot(folder, L"dark-keyset");
            key_end();
            CHECK(key_item < 0, "key: Esc or a click leaves");
            // the footer says what the letter did (as the web editor's toast): moved from another button, set, cleared
            key_note_make(BUBBLE_EDIT, L'n', BUBBLE_NOTE);
            CHECK(wcsstr(key_note, L"N") && wcsstr(key_note, action_label(BUBBLE_NOTE)) && wcsstr(key_note, action_label(BUBBLE_EDIT)),
                  "key note: a letter taken from another button names the letter, that button and this one");
            make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
            shot(folder, L"dark-keymoved");
            key_note_make(BUBBLE_EDIT, L'n', -1);
            CHECK(wcsstr(key_note, L"N") && wcsstr(key_note, action_label(BUBBLE_EDIT)) && !wcsstr(key_note, action_label(BUBBLE_NOTE)),
                  "key note: a free letter names the button and the letter");
            key_note_make(BUBBLE_WEB, 0, -1);
            CHECK(wcsstr(key_note, action_label(BUBBLE_WEB)) && key_note_until > 0, "key note: a cleared letter names the button; it lasts a few seconds");
            undo_until = animation_now() + 8000;   // 실행 취소 shows: the note gives way and the button stays where it is
            make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
            key_note_make(BUBBLE_EDIT, L'n', -1);
            CHECK(undo_until && !key_note[0], "key note: with 실행 취소 up the line goes to a balloon and leaves no footer note behind (not again after it ends)");
            shot(folder, L"dark-keynote-undo");
            undo_until = 0;
            key_note[0] = 0;
            key_note_until = 0;
            printf("bubble button move: %d checks, %d failed\n", g_checks, g_fail);
        }
        opened = FALSE;
        bubble_free_fonts();
    }
    GdiplusShutdown(gdiplus);
    for (i = 0; i < SECRETARY_SLOTS; ++i) slotmeta_set(i, kept_pin[i], kept_uses[i]);
    return g_fail ? 1 : 0;
}
