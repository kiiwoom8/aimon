// tools/ring_preview.c - draws the PC ring window (aimon_alarm_ring.c paint) and the alarm cards (secretary.c draw_note)
// to PNG files, without showing any window: no topmost window over the screen, no sound, no alarm rung.
// Ring: a normal alarm with the 5 / 10 / 15 / 30 min chips, a hard alarm (the sums, and the slide once they are done), a
// timer without and with a name. Cards: the upcoming ring (the day it skips; what rings next), the answer to 오늘 끄기,
// the waiting 다시 알림 (with and without 지금 끄기), and the card after 끄기 with 1, 12 and no other alarm left today.
// At 96 and 144 dpi, light and dark.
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
static void ring_shot(const WCHAR *folder, const WCHAR *name, const AlarmRingView *v, BOOL sums)
{
    HWND wnd;
    HDC screen, mem;
    HBITMAP bmp, old_bmp;
    int w = MulDiv(RING_W, (int)dpi, 96), h = MulDiv(RING_H, (int)dpi, 96);
    wnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, w, h, NULL, NULL, g_hinst, NULL);   // not WS_VISIBLE
    if (!wnd) return;
    g_view = *v;
    g_mode = sums ? RING_SUMS : RING_IDLE;
    g_sum_n = 0; g_sum_a = 7; g_sum_b = 8; g_sum_c = 9; g_wrong = FALSE;   // the sums: "7×8+9 ="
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

// The card as draw_note draws it over a grey desktop. The fields are the ones aimon_alarm.c sets (the same strings).
static void card_shot(const WCHAR *folder, const WCHAR *name, const WCHAR *when, const WCHAR *title, const WCHAR *sub,
                      const WCHAR *button, const WCHAR *button2, const WCHAR *close)
{
    Canvas out = {0};
    int w, h;
    build_theme(g_dark, FALSE);
    bt = &theme_now;
    note_kind = SECRETARY_CARD_ALARM_PRE;
    note_hover = FALSE;
    note_life = 12000; note_rest = note_life * 2 / 3;
    lstrcpynW(note_when, when, 24);
    lstrcpynW(note_title, title, 128);
    lstrcpynW(note_sub, sub, 64);
    lstrcpynW(note_button, button, 16);
    lstrcpynW(note_button2, button2, 16);
    lstrcpynW(note_close, close, 16);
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

// The weekday word k (0 = Sunday) of T_AL_WEEKDAYS: the word a card uses for a day within the week.
static void weekday_word(int k, WCHAR *out, int cch)
{
    const WCHAR *p = TX(T_AL_WEEKDAYS);
    int i, n;
    for (i = 0; i < k && p; ++i) { p = wcschr(p, L','); if (p) ++p; }
    for (n = 0; p && p[n] && p[n] != L',' && n < cch - 1; ++n) out[n] = p[n];
    out[n] = 0;
}

// One dpi: the ring states and the cards.
static void one_scale(const WCHAR *folder)
{
    AlarmRingView v;
    WCHAR sub[64], title[128], word[24], button[16];

    g_cfg.secretary_accent = g_cfg.secretary_tsize = 0;
    g_cfg.module_alarm_slide = 1;

    // a normal alarm: 다시 알림 chips (5 / 10 / 15 / 30), the slide to stop
    ZeroMemory(&v, sizeof(v));
    lstrcpynW(v.title, TX(T_AL_ALARM), 128);
    lstrcpynW(v.when, L"07:00", 24);
    _snwprintf(v.sub, 64, TX(T_AL_AGAIN_IN), 5);
    v.snooze = TRUE; v.slide = TRUE; v.mission = FALSE;
    ring_shot(folder, L"ring-alarm", &v, FALSE);

    // a hard alarm (2): the sums, no snooze and no 다시 알림 line
    ZeroMemory(&v, sizeof(v));
    lstrcpynW(v.title, TX(T_AL_ALARM), 128);
    lstrcpynW(v.when, L"07:00", 24);
    v.snooze = FALSE; v.slide = TRUE; v.mission = TRUE;
    ring_shot(folder, L"ring-hard-sums", &v, TRUE);

    // the same hard alarm with the sums done: the slide (no outline round it), and the note that the tone could not play
    lstrcpynW(v.sub, TX(T_AL_TONE_OFF), 64);
    ring_shot(folder, L"ring-hard", &v, FALSE);

    // a timer with no name: its big line says the timer once; with a name, the name is the second line
    ZeroMemory(&v, sizeof(v));
    lstrcpynW(v.when, TX(T_AL_TIMER), 24);
    _snwprintf(v.sub, 64, TX(T_AL_AGAIN_IN), 5);
    v.snooze = TRUE; v.slide = TRUE; v.mission = FALSE;
    ring_shot(folder, L"ring-timer", &v, FALSE);
    lstrcpynW(v.title, L"Tea", 128);
    ring_shot(folder, L"ring-timer-named", &v, FALSE);

    // the upcoming ring, today: the button names the day it skips; 오늘 끄기 while the ring is still today
    _snwprintf(sub, 64, TX(T_AQ_UPC_NEXT), TX(T_CL_TODAY), L"09:00");
    sub[63] = 0;
    card_shot(folder, L"notice-upcoming-today", L"07:00", TX(T_AL_ALARM), sub, TX(T_AQ_JUST_TODAY), TX(T_AL_OFFDAY), TX(T_AL_OPEN));

    // the upcoming ring on a later day: the day word on the button, and no 오늘 끄기 (the ring is past 0:00)
    weekday_word(3, word, 24);
    _snwprintf(sub, 64, TX(T_AQ_UPC_NEXT), word, L"07:30");
    sub[63] = 0;
    _snwprintf(button, 16, TX(T_AQ_JUST_DAY), word);
    button[15] = 0;
    card_shot(folder, L"notice-upcoming-day", L"07:00", TX(T_AL_ALARM), sub, button, L"", TX(T_AL_OPEN));

    // the answer to 오늘 끄기: the first ring after it, and 되돌리기 for as long as the alarms are off
    _snwprintf(sub, 64, TX(T_AQ_NEXT_IS), TX(T_CL_TOMORROW), L"07:30");
    sub[63] = 0;
    card_shot(folder, L"notice-off-today", TX(T_AL_OFFDAY_DONE), TX(T_AL_OFFDAY_ALL), sub, TX(T_CL_UNDO), L"", L"");

    // while 다시 알림 waits: the time it rings again, 지금 끄기 stops that ring; a hard alarm gets the text only
    _snwprintf(title, 128, TX(T_AQ_SNZ_PENDING), L"07:10");
    title[127] = 0;
    card_shot(folder, L"notice-snooze", TX(T_AL_ALARM), title, L"", TX(T_AL_SKIP), L"", L"");
    card_shot(folder, L"notice-snooze-hard", TX(T_AL_ALARM), title, L"", L"", L"", L"");

    // the card after 끄기: the next ring, and the rest of today's alarms to turn off (1, 12); none left: no button
    _snwprintf(title, 128, TX(T_AQ_NEXT_IS), TX(T_CL_TODAY), L"09:00");
    title[127] = 0;
    _snwprintf(sub, 64, TX(T_AQ_REST_OFF), 1);
    sub[63] = 0;
    card_shot(folder, L"after-1-other", L"", title, sub, TX(T_AL_STOP), L"", L"");
    _snwprintf(sub, 64, TX(T_AQ_REST_OFF), 12);
    sub[63] = 0;
    card_shot(folder, L"after-12-others", L"", title, sub, TX(T_AL_STOP), L"", L"");
    _snwprintf(title, 128, TX(T_AQ_NEXT_IS), TX(T_CL_TOMORROW), L"07:30");
    title[127] = 0;
    card_shot(folder, L"after-none", L"", title, L"", L"", L"", L"");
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
