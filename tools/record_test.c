// record_test.c - console check of recorder.c without the rest of Aimon (make record-test).
//
//   tools/record_test.exe <screen|window|aimon|audio> <seconds> [folder] [fps] [noaudio]
//   environment: REC_MIC=0|1 (default 1), REC_TRACKS=mix|split, REC_KBPS, REC_MIC_GAIN, REC_MIC_DEVICE
//
// Records like record_hotkey would (window = the window in front when it starts; aimon = a
// made-up pet picture moving across the monitor), waits for the saved file and prints the
// result. Check the file with ffprobe. Nothing is typed or clicked.
#include "../common.h"
#include "../aimon_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Config g_cfg;
HWND g_main_wnd;
HINSTANCE g_hinst;
static int g_done;

void app_log(const WCHAR *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(stdout, fmt, ap);
    va_end(ap);
    fputwc(L'\n', stdout);
    fflush(stdout);
}
void tray_balloon(const WCHAR *title, const WCHAR *text) { app_log(L"[balloon] %ls: %ls", title, text); }
void tray_balloon_record(const WCHAR *title, const WCHAR *text) { tray_balloon(title, text); }
void notice_post(int id) { app_log(L"[notice] %d", id); }
void tray_update(void) {}
void tailmon_presence_menu_changed(void) {}
void snip_open(int mode) { (void)mode; }
const WCHAR *TX(TextId id)
{
    if (id == T_REC_MODE_SCREEN || id == T_REC_MODE_WINDOW || id == T_REC_MODE_AUDIO) return L"test";   // file names: no colon
    return L"%lu:%02lu";
}
UINT secretary_card_menu(HMENU menu, POINT at, HWND owner) { (void)menu; (void)at; (void)owner; return 0; }   // no menu in a console test
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
void format_hotkey(const Hotkey *hk, WCHAR *buf, int cch) { (void)hk; lstrcpynW(buf, L"Ctrl+Alt+R", cch); }
const WCHAR *record_mode_name(int mode)
{
    return mode == REC_MODE_SCREEN ? L"screen" : mode == REC_MODE_WINDOW ? L"window" : mode == REC_MODE_AIMON ? L"aimon" :
           mode == REC_MODE_AUDIO ? L"audio" : L"ask";
}
const WCHAR *record_tracks_name(int tracks) { return tracks == REC_TRACKS_SPLIT ? L"split" : L"mix"; }

static HWND g_fake_pet;
static BYTE *g_pet_px;
#define PET 160

static void fake_pet(int step)
{
    int x, y;
    POINT at;
    for (y = 0; y < PET; ++y)
        for (x = 0; x < PET; ++x) {
            BYTE *p = g_pet_px + ((size_t)y * PET + x) * 4;
            int dx = x - PET / 2, dy = y - PET / 2, a = dx * dx + dy * dy < (PET / 2 - 4) * (PET / 2 - 4) ? 255 : 0;
            if (a && dx * dx + dy * dy > (PET / 2 - 14) * (PET / 2 - 14)) a = 128;   // a half see-through rim
            p[0] = (BYTE)(40 * a / 255);    // premultiplied: a white-and-orange ball
            p[1] = (BYTE)(140 * a / 255);
            p[2] = (BYTE)(250 * a / 255);
            p[3] = (BYTE)a;
        }
    at.x = 100 + (step * 8) % 1200;
    at.y = 300;
    recorder_pet_frame(g_fake_pet, g_pet_px, PET, PET, at, 255);
}

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_APP_RECORD_DONE) {
        recorder_on_done(lp);
        g_done = 1;
        return 0;
    }
    if (msg == WM_TIMER && wp == RECORD_TIMER) { recorder_on_timer(); return 0; }
    return DefWindowProcW(w, msg, wp, lp);
}

int main(int argc, char **argv)
{
    WNDCLASSW wc;
    MSG m;
    int mode, seconds, step = 0, repeat, i;
    DWORD end;
    HWND front = GetForegroundWindow();

    if (argc < 3) {
        fprintf(stderr, "usage: record_test <screen|window|aimon|audio> <seconds> [folder] [fps] [noaudio]\n");
        return 2;
    }
    {   // physical pixels, like Aimon (per-monitor aware)
        typedef BOOL (WINAPI *AwareFn)(void);
        AwareFn aware = (AwareFn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDPIAware");
        if (aware) aware();
    }
    mode = strcmp(argv[1], "window") == 0 ? REC_MODE_WINDOW : strcmp(argv[1], "aimon") == 0 ? REC_MODE_AIMON :
           strcmp(argv[1], "audio") == 0 ? REC_MODE_AUDIO : REC_MODE_SCREEN;
    seconds = atoi(argv[2]);
    g_hinst = GetModuleHandleW(NULL);
    g_cfg.module_record = 1;
    g_cfg.record_fps = argc > 4 ? atoi(argv[4]) : 30;
    g_cfg.record_audio = !(argc > 5 && strcmp(argv[5], "noaudio") == 0);
    g_cfg.record_cursor = 1;
    g_cfg.record_mic = getenv("REC_MIC") ? atoi(getenv("REC_MIC")) : 1;
    g_cfg.record_mic_gain = getenv("REC_MIC_GAIN") ? atoi(getenv("REC_MIC_GAIN")) : 0;
    g_cfg.record_audio_kbps = getenv("REC_KBPS") ? atoi(getenv("REC_KBPS")) : 192;
    g_cfg.record_tracks = getenv("REC_TRACKS") && strcmp(getenv("REC_TRACKS"), "split") == 0 ? REC_TRACKS_SPLIT : REC_TRACKS_MIX;
    if (getenv("REC_MIC_DEVICE")) MultiByteToWideChar(CP_ACP, 0, getenv("REC_MIC_DEVICE"), -1, g_cfg.record_mic_device, 127);
    if (argc > 3) MultiByteToWideChar(CP_ACP, 0, argv[3], -1, g_cfg.record_folder, MAX_PATH);
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = proc;
    wc.hInstance = g_hinst;
    wc.lpszClassName = L"RecordTest";
    RegisterClassW(&wc);
    g_main_wnd = CreateWindowW(L"RecordTest", L"record test", WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, NULL, NULL, g_hinst, NULL);
    // the "pet": a visible 1 x 1 tool window far off screen, so IsWindowVisible holds
    g_fake_pet = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"RecordTest", L"pet", WS_POPUP | WS_VISIBLE,
                                 -32000, -32000, 1, 1, NULL, NULL, g_hinst, NULL);
    g_pet_px = (BYTE *)malloc(PET * PET * 4);
    if (mode == REC_MODE_AIMON) {
        // recorder_start finds the monitor through the real pet's class; a missing one means the pointer's monitor.
        fake_pet(0);
    }
    // REC_REPEAT=n: n recordings in one process (the second and later show the warm start).
    repeat = getenv("REC_REPEAT") ? atoi(getenv("REC_REPEAT")) : 1;
    for (i = 0; i < repeat; ++i) {
        if (i) Sleep(1100);   // a new file name (it has seconds)
        g_done = 0;
        recorder_start(mode, front);
        if (!recorder_running()) { fprintf(stderr, "did not start\n"); return 1; }
        end = GetTickCount() + (DWORD)seconds * 1000;
        while (!g_done) {
            if (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
                continue;
            }
            if (mode == REC_MODE_AIMON) fake_pet(++step);
            if (recorder_running() && GetTickCount() >= end) recorder_stop();
            MsgWaitForMultipleObjects(0, NULL, FALSE, 16, QS_ALLINPUT);
        }
    }
    return 0;
}
