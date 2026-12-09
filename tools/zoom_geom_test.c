// zoom_geom_test.c - where zoom.c puts the pinch's fingers (make zoom-test).
// Zoom out starts with the fingers at the far limit; they must both land in
// the window under the pointer, or one lands on a neighbour and drags there.
#include "../zoom.c"
#include <stdarg.h>
#include <stdio.h>

Config g_cfg;

void app_log(const WCHAR *fmt, ...) { (void)fmt; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }

static int fails;

static void check(const char *what, BOOL ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        fails++;
    }
}

// Both fingers of a grip, at its far spread, lie inside `box`.
static BOOL fingers_in(const Grip *g, const RECT *box)
{
    double half = g->far_px / 2.0;
    double x0 = g->vertical ? g->cx : g->cx - half;
    double x1 = g->vertical ? g->cx : g->cx + half;
    double y0 = g->vertical ? g->cy - half : g->cy;
    double y1 = g->vertical ? g->cy + half : g->cy;

    return x0 >= box->left && x1 <= box->right - 1 &&
           y0 >= box->top && y1 <= box->bottom - 1;
}

int main(void)
{
    RECT mon = { 0, 0, 3000, 600 };        // a wide, short screen
    RECT half = { 0, 0, 1500, 600 };       // a window snapped to the left
    RECT small = { 100, 100, 700, 500 };   // 600 x 400
    RECT tiny = { 100, 100, 300, 250 };    // too small for any pinch
    Grip g;
    POINT p;

    // Whole monitor, pointer in the middle: the full far limit.
    p.x = 1500; p.y = 300;
    check("monitor: placed", grip_place_in(&g, p, &mon, 1.0));
    check("monitor: far limit 800", g.far_px == ZOOM_FAR_DIP);
    check("monitor: fingers inside", fingers_in(&g, &mon));

    // Snapped half, pointer 100 from its right edge: the monitor alone would
    // lay the fingers left and right, the right one in the next window.
    p.x = 1400; p.y = 300;
    check("half: placed", grip_place_in(&g, p, &half, 1.0));
    check("half: fingers inside", fingers_in(&g, &half));
    check("half: not wider than the window allows", g.far_px < ZOOM_FAR_DIP);
    check("half: the monitor alone would have let them out",
          grip_place_in(&g, p, &mon, 1.0) && !fingers_in(&g, &half));

    // A small window: the fingers lie along its longer side.
    p.x = 400; p.y = 300;
    check("small: placed", grip_place_in(&g, p, &small, 1.0));
    check("small: fingers inside", fingers_in(&g, &small));
    check("small: along the long side", !g.vertical);

    // Scaled 150%: the limits scale with it.
    p.x = 1500; p.y = 300;
    check("scaled: placed", grip_place_in(&g, p, &mon, 1.5));
    check("scaled: far limit 1200", g.far_px == ZOOM_FAR_DIP * 1.5);

    // A window too small for a pinch is refused (grip_place then falls back
    // to the monitor).
    p.x = 200; p.y = 175;
    check("tiny: refused", !grip_place_in(&g, p, &tiny, 1.0));

    // The real path: a window of our own, found under a point.
    {
        WNDCLASSW wc;
        HWND w;

        // Not STATIC: a static control answers hit tests with "transparent".
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"zoom_geom_test";
        RegisterClassW(&wc);
        w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"zoom_geom_test", L"zoom test",
                                 WS_POPUP | WS_VISIBLE, 200, 200, 600, 450,
                                 NULL, NULL, GetModuleHandleW(NULL), NULL);
        RECT wr;
        MSG msg;

        check("window: created", w != NULL);
        if (w) {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            GetWindowRect(w, &wr);
            p.x = 500; p.y = 400;
            check("window: placed", grip_place(&g, p));
            check("window: found under the point", g.in_window);
            check("window: fingers inside it", fingers_in(&g, &wr));
            p.x = 5; p.y = 5;       // not over it: the monitor limits
            if (WindowFromPoint(p) != w && grip_place(&g, p))
                check("window: other point is not bounded by it", !g.in_window ||
                      GetAncestor(WindowFromPoint(p), GA_ROOT) != w);
            DestroyWindow(w);
        }
    }

    printf(fails ? "%d FAILED\n" : "all zoom geometry checks passed\n", fails);
    return fails ? 1 : 0;
}
