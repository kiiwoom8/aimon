// tools/ring_preview.c - draws the PC ring window (aimon_alarm_ring.c paint) and the card after 끄기 (secretary.c draw_note)
// to PNG files, without showing any window: no topmost window over the screen, no sound, no alarm rung.
// States: a normal alarm with the 5 / 10 / 15 / 30 min chips, a hard alarm (the sums: no snooze), a timer, and the
// upcoming-alarm card after 끄기 with 1 and with 12 other alarms left today. At 96 and 144 dpi, light and dark.
// Build and run: mingw32-make ring-preview, then `tools/ring_preview.exe <out-folder> [ko|en|ja]` (the language is
// Korean unless given). One PNG per state, dpi and theme: <state>-<dpi>-<lang>-<light|dark>.png.
// It includes secretary.c and aimon_alarm_ring.c to reach their static drawing code; it links every module but main.c,
// secretary.c and aimon_alarm_ring.c (their code is in this file).
#include "../secretary.c"
#undef small   // rpcndr.h (through objbase.h, in secretary.c) defines `small` as char; the ring window uses it as a font
#include "../aimon_alarm_ring.c"

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return dpi ? dpi : 96; }   // the scale of the state being drawn
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
void app_quit_begin(void) {}
void app_quit_step(const WCHAR *step) { (void)step; }
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{ (void)threads; (void)names; (void)n; (void)until; (void)who; return 0; }
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }

static const CLSID g_png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
static const WCHAR *g_lang = L"ko";
static BOOL g_dark;                 // the theme being drawn: the ring follows Windows' dark mode, so both are kept

// The bitmap as a PNG in the folder: <name>-<dpi>-<lang>.png
static void save_png(const WCHAR *folder, const WCHAR *name, HBITMAP bmp)
{
    GpBitmap *gb = NULL;
    WCHAR path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%ls\\%ls-%d-%ls-%ls.png", folder, name, (int)dpi, g_lang, g_dark ? L"dark" : L"light");
    path[MAX_PATH - 1] = 0;
    if (GdipCreateBitmapFromHBITMAP(bmp, NULL, &gb) != 0 || !gb) return;
    GdipSaveImageToFile((GpImage *)gb, path, &g_png, NULL);
    GdipDisposeImage((GpImage *)gb);
}

// The ring window as it would show: paint() draws into a hidden window's client area, so nothing appears on screen.
static void ring_shot(const WCHAR *folder, const WCHAR *name, const AlarmRingView *v)
{
    HWND wnd;
    HDC screen, mem;
    HBITMAP bmp, old_bmp;
    int w = MulDiv(RING_W, (int)dpi, 96), h = MulDiv(RING_H, (int)dpi, 96);
    wnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, w, h, NULL, NULL, g_hinst, NULL);   // not WS_VISIBLE
    if (!wnd) return;
    g_view = *v;
    g_mode = RING_IDLE;
    g_knob = 0;
    g_drag = FALSE;
    g_done_sent = FALSE;
    // the colours the window reads (secretary_palette's copy, but for this theme and not Windows' current one)
    build_theme(g_dark, FALSE);
    bt = &theme_now;
    g_pal.surface = theme_now.surface; g_pal.surface2 = theme_now.surface2; g_pal.press = theme_now.press;
    g_pal.ink = theme_now.ink; g_pal.ink2 = theme_now.ink2; g_pal.ink3 = theme_now.ink3; g_pal.line = theme_now.line;
    g_pal.acc = theme_now.acc; g_pal.acc_hover = theme_now.acc_hover; g_pal.acc_ink = theme_now.acc_ink;
    g_pal.acc_soft = theme_now.acc_soft; g_pal.bad = theme_now.bad; g_pal.bad_soft = theme_now.bad_soft;
    g_pal.hc = theme_now.hc;
    g_pal.dark = g_dark;
    screen = GetDC(NULL);
    mem = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, w, h);
    old_bmp = (HBITMAP)SelectObject(mem, bmp);
    paint(wnd, mem);
    save_png(folder, name, bmp);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    DestroyWindow(wnd);
}

// The card after 끄기 (after_stop_card in aimon_alarm.c sets the same fields), drawn over a grey desktop like note_shot.
static void after_card_shot(const WCHAR *folder, const WCHAR *name, int rest)
{
    Canvas out = {0};
    WCHAR text[96], sub[64];
    int w, h;
    build_theme(g_dark, FALSE);
    bt = &theme_now;
    note_kind = SECRETARY_CARD_ALARM_PRE;
    note_hover = FALSE;
    note_life = 12000; note_rest = note_life * 2 / 3;
    // what after_stop_card puts in the card: the next alarm's day and time, the title, 끄기 and the count
    _snwprintf(text, 96, TX(T_AQ_NEXT_IS), TX(T_CL_TOMORROW), L"07:30");
    text[95] = 0;
    lstrcpynW(note_when, L"07:30", 24);
    lstrcpynW(note_title, text, 128);
    _snwprintf(sub, 64, TX(T_AQ_REST_OFF), rest);
    sub[63] = 0;
    lstrcpynW(note_sub, sub, 64);
    lstrcpynW(note_button, TX(T_AL_STOP), 16);
    note_button2[0] = 0;
    note_close[0] = 0;
    note_left = TRUE;
    pet_at.x = 400; pet_at.y = 200;
    note_at.x = 100; note_at.y = 150 + px(CARD_Y - 4);
    w = px(BUBBLE_W); h = px(CARD_Y + note_height() + SHADOW_PAD);
    if (!make_canvas(&note_canvas, w, h)) return;
    draw_note();
    if (make_canvas(&out, w, h)) {
        WCHAR path[MAX_PATH], file[96];
        GdipGraphicsClear(out.graphics, g_dark ? 0xff3a3f4a : 0xffc9ced6);
        GdipDrawImageRectI(out.graphics, (GpImage *)note_canvas.bitmap, 0, 0, w, h);
        GdipFlush(out.graphics, FlushIntentionSync);
        _snwprintf(file, 96, L"%ls-%d-%ls-%ls", name, (int)dpi, g_lang, g_dark ? L"dark" : L"light");
        _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", folder, file);
        path[MAX_PATH - 1] = 0;
        GdipSaveImageToFile((GpImage *)out.bitmap, path, &g_png, NULL);
        free_canvas(&out);
    }
    free_canvas(&note_canvas);
    note_canvas.graphics = NULL;
}

// One dpi: the three ring states and the card with 1 and 12 others.
static void one_scale(const WCHAR *folder)
{
    AlarmRingView v;

    g_cfg.secretary_accent = g_cfg.secretary_tsize = 0;
    g_cfg.module_alarm_slide = 1;

    // a normal alarm: 다시 알림 chips (5 / 10 / 15 / 30), the slide to stop
    ZeroMemory(&v, sizeof(v));
    lstrcpynW(v.title, TX(T_AL_ALARM), 128);
    lstrcpynW(v.when, L"07:00", 24);
    _snwprintf(v.sub, 64, TX(T_AL_AGAIN_IN), 5);
    v.snooze = TRUE; v.slide = TRUE; v.mission = FALSE;
    ring_shot(folder, L"ring-alarm", &v);

    // a hard alarm (2): the sums, no snooze
    ZeroMemory(&v, sizeof(v));
    lstrcpynW(v.title, TX(T_AL_ALARM), 128);
    lstrcpynW(v.when, L"07:00", 24);
    _snwprintf(v.sub, 64, TX(T_AL_AGAIN_IN), 5);
    v.snooze = FALSE; v.slide = TRUE; v.mission = TRUE;
    ring_shot(folder, L"ring-hard", &v);

    // a timer: its own name in the time line; the chips show as for an alarm
    ZeroMemory(&v, sizeof(v));
    lstrcpynW(v.title, TX(T_AL_TIMER), 128);
    lstrcpynW(v.when, TX(T_AL_TIMER), 24);
    _snwprintf(v.sub, 64, TX(T_AL_AGAIN_IN), 5);
    v.snooze = TRUE; v.slide = TRUE; v.mission = FALSE;
    ring_shot(folder, L"ring-timer", &v);

    after_card_shot(folder, L"after-1-other", 1);
    after_card_shot(folder, L"after-12-others", 12);
}

int main(void)
{
    GdiplusStartupInput input = {1, NULL, FALSE, FALSE};
    int argc = 0, scale, dark;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const WCHAR *folder = argv && argc > 1 ? argv[1] : L".";
    const WCHAR *lang = argv && argc > 2 ? argv[2] : L"ko";

    g_lang = _wcsicmp(lang, L"en") == 0 ? L"en" : _wcsicmp(lang, L"ja") == 0 ? L"ja" : L"ko";
    g_cfg.secretary_lang = _wcsicmp(lang, L"en") == 0 ? 2 : _wcsicmp(lang, L"ja") == 0 ? 3 : 1;
    CreateDirectoryW(folder, NULL);
    GdiplusStartup(&gdiplus, &input, NULL);
    QueryPerformanceFrequency(&animation_frequency);
    for (scale = 0; scale < 2; ++scale) {
        dpi = scale ? 144 : 96;
        for (dark = 0; dark < 2; ++dark) {
            g_dark = dark;
            one_scale(folder);
        }
    }
    GdiplusShutdown(gdiplus);
    return 0;
}
