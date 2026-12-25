// tools/notice_preview.c - draws every state notice (notice.c) to PNG files without showing one: each card over a
// light and a dark page, at 100 % and 150 %, in Korean, English and Japanese. Checks that no card cuts its words short
// and that every notice has words. Build and run: mingw32-make notice-preview, then
// `tools/notice_preview.exe <out-folder>`. Exit code 0 = every check passed.
// It includes notice.c to reach its static drawing code and links every module but main.c.
#include "../notice.c"
#include <shellapi.h>

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
static UINT g_test_dpi = 96;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return g_test_dpi; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
void app_quit_step(const WCHAR *step) { (void)step; }
void app_quit_begin(void) {}
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{ (void)threads; (void)names; (void)n; (void)until; (void)who; return 0; }
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }

static int g_fail, g_checks;
#define CHECK(cond, what) do { ++g_checks; if (!(cond)) { ++g_fail; wprintf(L"FAIL: %ls\n", what); } } while (0)

static const WCHAR *const ids[NOTICE__COUNT] = {
    L"", L"mouse_on", L"mouse_off", L"mouse_typed", L"mouse_menu", L"mouse_admin", L"drag_on", L"drag_off",
    L"paused", L"resumed", L"paused_key", L"locked", L"unlocked", L"locked_key", L"touchpad_on", L"touchpad_off",
    L"touchpad_none", L"touchpad_fail", L"touchpad_touched", L"caps_shift", L"vim_on", L"vim_off", L"dismissed", L"slide_on", L"slide_off", L"mic_on", L"mic_off", L"voice_none",
    L"startup_on", L"startup_off", L"startup_run", L"startup_fail",
    L"bare_unknown"};

// The card over a white and a dark page, side by side.
static void save(const WCHAR *folder, const WCHAR *name)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    WCHAR path[MAX_PATH];
    GpBitmap *out = NULL, *card = NULL;
    GpGraphics *g = NULL;
    GpSolidFill *bg = NULL;
    NCanvas *cv = g_card ? &g_card->c : &g_canvas;   // the card render drew or found
    int w = cv->size.cx, h = cv->size.cy;

    CHECK(w > 0 && h > 0 && cv->pixels, name);
    if (GdipCreateBitmapFromScan0(w * 2, h, 0, PixelFormat32bppARGB, NULL, &out) != Ok) {
        CHECK(FALSE, name);
        return;
    }
    if (GdipGetImageGraphicsContext((GpImage *)out, &g) == Ok &&
        GdipCreateBitmapFromScan0(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *)cv->pixels, &card) == Ok &&
        GdipCreateSolidFill(0xFFFFFFFF, &bg) == Ok) {
        GdipFillRectangleI(g, (GpBrush *)bg, 0, 0, w, h);
        GdipSetSolidFillColor(bg, 0xFF1E1F24);
        GdipFillRectangleI(g, (GpBrush *)bg, w, 0, w, h);
        GdipDrawImageRectI(g, (GpImage *)card, 0, 0, w, h);
        GdipDrawImageRectI(g, (GpImage *)card, w, 0, w, h);
        GdipFlush(g, FlushIntentionSync);
        _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", folder, name);
        path[MAX_PATH - 1] = 0;
        CHECK(GdipSaveImageToFile((GpImage *)out, path, &png, NULL) == Ok, path);
    }
    if (bg) GdipDeleteBrush((GpBrush *)bg);
    if (card) GdipDisposeImage((GpImage *)card);
    if (g) GdipDeleteGraphics(g);
    GdipDisposeImage((GpImage *)out);
}

int main(void)
{
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    static const WCHAR *const langs[] = {L"", L"ko", L"en", L"ja"};
    static const UINT dpis[] = {96, 144};
    int lang, id, d;

    if (argc < 2) {
        wprintf(L"usage: notice_preview <out-folder>\n");
        return 2;
    }
    g_hinst = GetModuleHandleW(NULL);
    config_set_defaults(&g_cfg);
    CreateDirectoryW(argv[1], NULL);
    if (!ensure_window()) {
        wprintf(L"FAIL: no notice window\n");
        return 1;
    }
    for (lang = 1; lang <= 3; lang++) {
        g_cfg.secretary_lang = lang;
        for (d = 0; d < 2; d++) {
            g_test_dpi = dpis[d];
            for (id = 1; id < NOTICE__COUNT; id++) {
                WCHAR title[128], hint[320], name[96], what[160];
                int look = LOOK_OFF;
                BOOL words;
                g_mouse_on_count = 0;   // the first mouse notice names the keys
                words = notice_words(id, &look, title, 128, hint, 320);
                _snwprintf(what, 160, L"%ls %ls %u dpi", langs[lang], ids[id], dpis[d]);
                what[159] = 0;
                CHECK(words && title[0], what);
                if (!words) continue;
                CHECK(render(look, title, hint), what);
                CHECK(!g_clipped, what);
                _snwprintf(name, 96, L"%ls_%ls_%u", langs[lang], ids[id], dpis[d]);
                name[95] = 0;
                save(argv[1], name);
            }
        }
    }
    notice_shutdown();
    wprintf(L"notice preview: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
