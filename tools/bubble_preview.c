// tools/bubble_preview.c - draws the pet's bubble (secretary.c draw_bubble) in its states to PNG files, without
// showing her: light and dark, the keyboard focus, hover, a press, the empty list and a scrolled long list.
// Build and run: mingw32-make bubble-preview, then `tools/bubble_preview.exe <out-folder>` (one PNG per state).
// It includes secretary.c to reach its static drawing code and links every module but main.c.
#include "../secretary.c"

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
BOOL app_has_uiaccess(void) { return FALSE; }

static const WCHAR *const names[] = {L"Gmail", L"YouTube", L"네이버 카페", L"Claude", L"쿠팡 장바구니 아주 긴 이름의 바로가기",
                                     L"GitHub", L"z wiki", L"ChatGPT", L"Notion", L"카카오맵", L"Figma"};

static void shortcuts(int n)
{
    int i;
    ZeroMemory(g_cfg.secretary_shortcuts, sizeof(g_cfg.secretary_shortcuts));
    for (i = 0; i < n; ++i) {
        lstrcpynW(g_cfg.secretary_shortcuts[i].label, names[i % 11], 64);
        lstrcpynW(g_cfg.secretary_shortcuts[i].target, L"https://example.com", 64);
    }
}

static void save(const WCHAR *folder, const WCHAR *name)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    WCHAR path[MAX_PATH];
    Canvas out = {0};
    // the bubble over a mid-grey desktop, as on screen (its shadow and edges show)
    if (!make_canvas(&out, speech.size.cx, speech.size.cy)) return;
    GdipGraphicsClear(out.graphics, bt == &bubble_dark ? 0xff3a3f4a : 0xffc9ced6);
    GdipDrawImageRectI(out.graphics, (GpImage *)speech.bitmap, 0, 0, speech.size.cx, speech.size.cy);
    GdipFlush(out.graphics, FlushIntentionSync);
    _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", folder, name);
    path[MAX_PATH - 1] = 0;
    GdipSaveImageToFile((GpImage *)out.bitmap, path, &png, NULL);
    free_canvas(&out);
}

// One state: n shortcuts, the theme, the pet's side; then the item states.
static void state(int n, BOOL dark, BOOL left_side)
{
    int i;
    shortcuts(n);
    row_count = 0;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (g_cfg.secretary_shortcuts[i].target[0]) rows[row_count++] = i;
    action_count = 0;
    actions[action_count++] = BUBBLE_ADD_PAGE;
    actions[action_count++] = BUBBLE_EDIT;
    actions[action_count++] = BUBBLE_ROAM;
    actions[action_count++] = BUBBLE_WEB;
    actions[action_count++] = BUBBLE_PAIR;
    actions[action_count++] = BUBBLE_QUIT;
    bt = dark ? &bubble_dark : &bubble_light;
    bubble_left = left_side;
    make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
    bubble_at = (POINT){0, 0};
    pet_at = (POINT){0, px(80)};
    hover_item = press_item = lit_item = -1;
    press_in = focus_visible = FALSE;
    list_off = list_goal = 0;
    selected = -1;
    focus_item = 0;
    lit_since = animation_now() - 1000;
}

int main(void)
{
    GdiplusStartupInput input = {1, NULL, FALSE, FALSE};
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const WCHAR *folder = argv && argc > 1 ? argv[1] : L".";
    int scale;
    GdiplusStartup(&gdiplus, &input, NULL);
    QueryPerformanceFrequency(&animation_frequency);
    for (scale = 0; scale < 2; ++scale) {
        WCHAR name[64];
        dpi = scale ? 144 : 96;
        g_cfg.secretary_roam = 1;
        // light: hover on row 2, a press on 아이몬 웹
        state(5, FALSE, TRUE);
        hover_item = 1; relight(); lit_since -= 1000;
        press_item = 5 + 3; press_in = TRUE;
        draw_bubble();
        _snwprintf(name, 64, L"light-hover-press-%d", dpi); save(folder, name);
        // dark: the keyboard focus on 바로가기 편집, the bubble right of her
        state(5, TRUE, FALSE);
        focus_visible = TRUE; focus_item = 5 + 1; relight(); lit_since -= 1000;
        draw_bubble();
        _snwprintf(name, 64, L"dark-focus-%d", dpi); save(folder, name);
        // dark: eleven shortcuts scrolled to the middle, the mouse on 아이몬 종료
        state(11, TRUE, TRUE);
        list_off = list_goal = 60;
        hover_item = 11 + 5; relight(); lit_since -= 1000;
        draw_bubble();
        _snwprintf(name, 64, L"dark-scrolled-%d", dpi); save(folder, name);
        // light: no shortcuts yet
        state(0, FALSE, TRUE);
        actions[0] = BUBBLE_EDIT; actions[1] = BUBBLE_ROAM; actions[2] = BUBBLE_WEB; actions[3] = BUBBLE_PAIR;
        actions[4] = BUBBLE_QUIT; action_count = 5;
        make_canvas(&speech, px(BUBBLE_W), px(bubble_height()));
        draw_bubble();
        _snwprintf(name, 64, L"light-empty-%d", dpi); save(folder, name);
        // the opening animation's first frame (scale 0.86 about the tail's tip)
        state(5, TRUE, TRUE);
        draw_bubble();
        { const Canvas *c = bubble_picture(0.9); Canvas keep = speech; speech = *c; _snwprintf(name, 64, L"dark-opening-%d", dpi); save(folder, name); speech = keep; }
        bubble_free_fonts();
    }
    GdiplusShutdown(gdiplus);
    return 0;
}
