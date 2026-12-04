// aware_test.c - the pure rules of aimon_aware.c (the night's tint, the dodge's target, the CPU rule, the download names,
// the screen-share windows), and one real call of each Windows probe it makes (the output's peak meter, the
// notification state, the full-screen test), printed.
//
//   mingw32-make aware-test
//   tools\aware_test.exe
//
// Exit code 0 = every check passed.

#include "common.h"

#include <stdio.h>

#include "aimon_aware.c"

Config g_cfg;

static int g_fails, g_checks;

#define CHECK(c)                                                         \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(c)) {                                                      \
            ++g_fails;                                                   \
            printf("FAIL line %d: %s\n", __LINE__, #c);                  \
        }                                                                \
    } while (0)

int main(void)
{
    int r, g, b, i, last;
    POINT shift;
    AwareCpu cpu;
    RECT work = {0, 0, 1920, 1040}, caret, box;

    // the night: nothing in the day, full from 22:00 to 05:00, a ramp of one hour at each end
    CHECK(aware_night_level(12 * 60) == 0 && aware_night_level(6 * 60) == 0 && aware_night_level(20 * 60 + 59) == 0);
    CHECK(aware_night_level(21 * 60) == 0 && aware_night_level(21 * 60 + 30) == 128 && aware_night_level(22 * 60) == 256);
    CHECK(aware_night_level(23 * 60 + 59) == 256 && aware_night_level(0) == 256 && aware_night_level(4 * 60 + 59) == 256);
    CHECK(aware_night_level(5 * 60) == 256 && aware_night_level(5 * 60 + 30) == 128 && aware_night_level(5 * 60 + 59) > 0);
    last = -1;
    for (i = 21 * 60; i <= 22 * 60; ++i) { int v = aware_night_level(i); CHECK(v >= last); last = v; }
    aware_night_factors(0, &r, &g, &b);
    CHECK(r == 256 && g == 256 && b == 256);
    aware_night_factors(256, &r, &g, &b);
    CHECK(r < 256 && g < r && b < g && b > 170);   // darker, and warmer: blue goes first
    printf("night tint at full: red %d, green %d, blue %d of 256\n", r, g, b);

    // the dodge: clear when far, else the nearest side that fits
    box = (RECT){800, 500, 1040, 740};
    caret = (RECT){300, 300, 302, 320};
    CHECK(!aware_dodge_target(&box, &caret, 100, &work, 10, &shift));
    caret = (RECT){900, 600, 902, 620};   // inside her box
    CHECK(aware_dodge_target(&box, &caret, 100, &work, 10, &shift));
    {
        RECT m = {box.left + shift.x, box.top + shift.y, box.right + shift.x, box.bottom + shift.y};
        RECT z = {caret.left - 100, caret.top - 100, caret.right + 100, caret.bottom + 100};
        CHECK(!(m.left < z.right && z.left < m.right && m.top < z.bottom && z.top < m.bottom));
        CHECK(m.left >= 10 && m.top >= 10 && m.right <= 1910 && m.bottom <= 1030);
        printf("dodge: shift %ld, %ld\n", (long)shift.x, (long)shift.y);
    }
    // 99 px away on the left is still inside the zone, 101 px is not
    caret = (RECT){box.left - 99, 600, box.left - 98, 620};
    CHECK(aware_dodge_target(&box, &caret, 100, &work, 10, &shift));
    caret = (RECT){box.left - 101, 600, box.left - 100, 620};
    CHECK(!aware_dodge_target(&box, &caret, 100, &work, 10, &shift));
    // in a corner she moves along the free side; on a tiny work area there is no room
    box = (RECT){10, 10, 250, 250};
    caret = (RECT){100, 100, 102, 120};
    CHECK(aware_dodge_target(&box, &caret, 100, &work, 10, &shift) && shift.x > 0);
    work = (RECT){0, 0, 300, 300};
    CHECK(!aware_dodge_target(&box, &caret, 100, &work, 10, &shift));

    // the CPU: 30 s above 85 %, a dip below 70 % ends it, a short dip below 85 % does not
    ZeroMemory(&cpu, sizeof(cpu));
    CHECK(!aware_cpu_step(&cpu, 90, 1000));
    CHECK(!aware_cpu_step(&cpu, 95, 20000));
    CHECK(aware_cpu_step(&cpu, 90, 31000));
    CHECK(aware_cpu_step(&cpu, 80, 33000));
    CHECK(aware_cpu_step(&cpu, 90, 35000));
    CHECK(aware_cpu_step(&cpu, 80, 36000));
    CHECK(!aware_cpu_step(&cpu, 80, 43000));   // 7 s below 85 %
    CHECK(!aware_cpu_step(&cpu, 90, 44000));   // starts counting again
    ZeroMemory(&cpu, sizeof(cpu));
    aware_cpu_step(&cpu, 90, 1000);
    aware_cpu_step(&cpu, 50, 10000);           // the run is broken: 30 s start over
    CHECK(!aware_cpu_step(&cpu, 90, 30000));
    CHECK(!aware_cpu_step(&cpu, 90, 50000));
    CHECK(aware_cpu_step(&cpu, 90, 60500));

    // download names
    CHECK(aware_download_name_ok(L"report.pdf") && aware_download_name_ok(L"setup (1).exe") && aware_download_name_ok(L"사진.jpg"));
    CHECK(!aware_download_name_ok(L"a.zip.crdownload") && !aware_download_name_ok(L"A.ZIP.PART") && !aware_download_name_ok(L"x.tmp"));
    CHECK(!aware_download_name_ok(L"x.opdownload") && !aware_download_name_ok(L"desktop.ini") && !aware_download_name_ok(L"~$doc.docx"));
    CHECK(!aware_download_name_ok(L"") && !aware_download_name_ok(L".hidden") && !aware_download_name_ok(NULL));

    // screen-share windows: a small bar by its title, a page whose title says it does not count, the user's own rules
    CHECK(aware_share_window(L"Chrome_WidgetWin_1", L"meet.example is sharing your screen.", 560, 60, L""));
    CHECK(!aware_share_window(L"Chrome_WidgetWin_1", L"How to tell who is sharing your screen - Chrome", 1600, 900, L""));
    CHECK(aware_share_window(L"X", L"You are screen sharing", 400, 50, NULL));
    CHECK(aware_share_window(L"X", L"Sharing control bar | Teams", 500, 70, NULL));
    CHECK(aware_share_window(L"X", L"화면 공유 중입니다", 500, 70, NULL));
    CHECK(aware_share_window(L"ZPFloatToolbarClass", L"", 500, 70, NULL));
    CHECK(!aware_share_window(L"Notepad", L"notes", 500, 70, L""));
    CHECK(aware_share_window(L"MyShareBar", L"", 300, 40, L"class:Other|class:MyShareBar"));
    CHECK(aware_share_window(L"X", L"Now presenting", 300, 40, L"title:presenting"));
    CHECK(!aware_share_window(L"X", L"Now presenting", 1600, 900, L"title:presenting"));
    CHECK(!aware_share_window(L"X", L"Now presenting", 300, 40, L"class:|title:"));

    // the real probes: they must answer without crashing; what they say depends on this machine
    {
        RECT mon;
        float peak;
        CoInitializeEx(NULL, COINIT_MULTITHREADED);
        peak = output_peak();
        printf("output peak now: %.3f (-1 = no output device)\n", (double)peak);
        printf("notification busy: %d, full-screen foreground: %d, sharing: %d\n", notification_busy(), fullscreen_window(&mon), sharing_now());
        printf("caret / downloads folder: ");
        {
            WCHAR dir[MAX_PATH];
            printf("%s\n", downloads_dir(dir, MAX_PATH) ? "found" : "none");
        }
        CoUninitialize();
    }

    printf("aware_test: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
