// zoom_geom_test.c - where zoom.c puts the pinch's fingers (make zoom-test).
// Zoom out starts with the fingers at the far limit; they must both land in
// the window under the pointer, or one lands on a neighbour and drags there.
#include "../zoom.c"
#include <stdarg.h>
#include <stdio.h>

Config g_cfg;

void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void uia_note_pinch(HWND root) { (void)root; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }

static int fails;

static BOOL is_pill(HWND w)
{
    WCHAR cls[32];

    return GetClassNameW(w, cls, 32) > 0 && wcscmp(cls, L"zoom_geom_pill") == 0;
}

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
    typedef BOOL (WINAPI *SetCtx)(HANDLE);
    SetCtx set_ctx = (SetCtx)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                    "SetProcessDpiAwarenessContext");

    // Physical pixels, as the app sees them, so the window rectangles and DWM's bounds agree.
    if (set_ctx)
        set_ctx((HANDLE)-4);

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

    // The real path: windows of our own, found under a point. The "pill" stands for Aimon's own windows (the MOUSE pill, the pet,
    // the hint overlay): the window under it is the one that counts.
    {
        WNDCLASSW wc;
        HWND w, pill, tall;
        RECT wr, tr;
        MSG msg;

        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = DefWindowProcW;      // not STATIC: it answers hit tests with "transparent"
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"zoom_geom_test";
        RegisterClassW(&wc);
        wc.lpszClassName = L"zoom_geom_pill";
        RegisterClassW(&wc);
        w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"zoom_geom_test", L"zoom test",
                            WS_POPUP | WS_VISIBLE, 200, 200, 600, 450, NULL, NULL, wc.hInstance, NULL);
        pill = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"zoom_geom_pill", L"pill",
                               WS_POPUP | WS_VISIBLE, 470, 380, 80, 30, NULL, NULL, wc.hInstance, NULL);
        tall = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"zoom_geom_test", L"tall",
                               WS_POPUP | WS_VISIBLE, 900, 100, 260, 500, NULL, NULL, wc.hInstance, NULL);
        check("window: created", w && pill && tall);
        if (w && pill && tall) {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            GetWindowRect(w, &wr);
            GetWindowRect(tall, &tr);
            s_is_ours = is_pill;
            p.x = 500; p.y = 395;                 // over the pill, which is over the window
            check("pill: it is what the hit test finds", GetAncestor(WindowFromPoint(p), GA_ROOT) == pill);
            check("pill: placed", grip_place(&g, p));
            check("pill: the window under it is found", g.in_window);
            check("pill: fingers inside the window, not the pill", fingers_in(&g, &wr) && g.far_px > 80.0 * 2);
            check("pill: below the caption inset", g.vertical || g.cy >= wr.top + ZOOM_CAPTION_DIP);
            // a narrow window: side by side does not fit, so above and below, and no finger in the caption strip
            p.x = 1030; p.y = 400;
            check("tall: placed", grip_place(&g, p));
            check("tall: found", g.in_window);
            check("tall: above and below", g.vertical);
            check("tall: fingers inside", fingers_in(&g, &tr));
            check("tall: none in the caption strip", g.cy - g.far_px / 2.0 >= tr.top + ZOOM_CAPTION_DIP);
            // a window as wide as the pinch: side by side
            p.x = 500; p.y = 400;
            check("wide: placed", grip_place(&g, p) && !g.vertical);
            s_is_ours = zoom_own_window;
            p.x = 500; p.y = 395;
            {
                RECT found;
                BOOL any = window_under(p, &found, NULL);

                check("default: windows of this process are never the box",
                      !any || (!EqualRect(&found, &wr) && !EqualRect(&found, &tr)));
            }
            DestroyWindow(pill);
            DestroyWindow(tall);
            DestroyWindow(w);
        }
    }

    printf(fails ? "%d FAILED\n" : "all zoom geometry checks passed\n", fails);
    return fails ? 1 : 0;
}
