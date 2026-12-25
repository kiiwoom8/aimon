// scrollpick_test.c - checks scrollpick.h: inside, near/in-line, >=40% dominant
// fallback, Teams-like non-hijack, and empty-list client-rect fallback.
// Exit code 0 = all pass.
#include <stdio.h>
#include "scrollpick.h"

static int g_fail, g_checks;
#define CHECK(cond, what) do { ++g_checks; if (!(cond)) { ++g_fail; printf("FAIL: %s\n", what); } } while (0)

static int rect_eq(SpRect a, SpRect b)
{
    return a.l == b.l && a.t == b.t && a.r == b.r && a.b == b.b;
}

static void test_inside_and_near(void)
{
    SpRect win = { 0, 0, 1000, 800 };
    SpRect client = { 8, 32, 992, 792 };
    SpArea areas[2] = {
        { { 10, 100, 990, 790 }, 1, 0 },  // main vertical page
        { { 200, 300, 500, 500 }, 1, 1 }  // nested scrollable box
    };
    SpPick p;

    // Inside main page -> stay at pointer, record smallest containing area
    p = scrollpick_choose(areas, 2, 100, 200, 1, win, 1, client, 1);
    CHECK(!p.redirect && p.reason == SP_STAY_INSIDE && p.index == 0, "inside outer vertical stays at pointer");

    // Inside nested box -> smallest containing area index recorded
    p = scrollpick_choose(areas, 2, 300, 400, 1, win, 1, client, 1);
    CHECK(!p.redirect && p.reason == SP_STAY_INSIDE && p.index == 1, "inside nested vertical picks smallest index");

    // Toolbar above main page -> in line (side_gap 0) -> SP_PICK_NEAR
    p = scrollpick_choose(areas, 2, 150, 50, 1, win, 1, client, 1);
    CHECK(p.redirect && p.reason == SP_PICK_NEAR && p.index == 0, "toolbar above page redirects near");
    CHECK(p.x == 150 && p.y == 124, "inset keeps x and steps 24px below top edge");
    CHECK(rect_eq(p.rc, areas[0].rc), "picked rect returned");

    // Sideways scroll: pointer inside vertical-only area, beside horizontal box within 64px
    p = scrollpick_choose(areas, 2, 150, 550, 0, win, 1, client, 1);
    CHECK(p.redirect && p.reason == SP_PICK_NEAR && p.index == 1, "horizontal within 64px vertically redirects");
    CHECK(p.x == 224 && p.y == 475, "horizontal inset lands inside box");

    // Pointer on desktop (outside window) -> nearest scrollable area regardless of side gap
    p = scrollpick_choose(areas, 2, 1300, 400, 1, win, 1, client, 1);
    CHECK(p.redirect && p.reason == SP_PICK_NEAR && p.index == 0, "outside window redirects to nearest");
}

static void test_dominant_and_teams(void)
{
    SpRect win = { 0, 0, 1000, 1000 };       // area = 1,000,000
    SpRect client = { 0, 32, 1000, 1000 };
    SpPick p;

    // Chrome side panel (non-scrolling right 250px) + main page (750x900 = 67.5% >= 40%)
    {
        SpArea chrome[1] = { { { 0, 100, 750, 1000 }, 1, 0 } };
        // Pointer at x=900: side_gap = 900 - 749 = 151 > 64 -> Rule 3 dominant
        p = scrollpick_choose(chrome, 1, 900, 500, 1, win, 1, client, 1);
        CHECK(p.redirect && p.reason == SP_PICK_DOMINANT && p.index == 0, "Chrome side panel redirects to dominant page");
        CHECK(p.x == 725 && p.y == 500, "dominant point inset inside main page");
        CHECK(rect_eq(p.rc, chrome[0].rc), "dominant rect is main page");
    }

    // Chrome side panel when the side panel ITSELF is scrollable -> stay in side panel
    {
        SpArea chrome_scroll_panel[2] = {
            { { 0, 100, 750, 1000 }, 1, 0 },
            { { 750, 100, 1000, 1000 }, 1, 0 }
        };
        p = scrollpick_choose(chrome_scroll_panel, 2, 900, 500, 1, win, 1, client, 1);
        CHECK(!p.redirect && p.reason == SP_STAY_INSIDE && p.index == 1, "scrollable side panel stays at pointer");
    }

    // Explorer: nav tree (20% of win) + file list (50% of win) + non-scrolling details pane on right
    {
        SpArea explorer[2] = {
            { { 0, 100, 220, 1000 }, 1, 0 },     // 198,000 = 19.8%
            { { 220, 100, 780, 1000 }, 1, 0 }    // 504,000 = 50.4%
        };
        p = scrollpick_choose(explorer, 2, 920, 500, 1, win, 1, client, 1);
        CHECK(p.redirect && p.reason == SP_PICK_DOMINANT && p.index == 1, "Explorer details pane picks file list over nav tree");
        CHECK(rect_eq(p.rc, explorer[1].rc), "Explorer picked rect is file list");
    }

    // Teams: left chat list (250x900 = 22.5% < 40%), conversation pane on right has NO UIA ScrollPattern
    {
        SpArea teams[1] = { { { 0, 100, 250, 1000 }, 1, 0 } };
        p = scrollpick_choose(teams, 1, 600, 500, 1, win, 1, client, 1);
        CHECK(!p.redirect && p.reason == SP_STAY_SMALL, "Teams conversation pane not hijacked by 22.5% sidebar");
    }

    // Exact 40% threshold boundary: 400x1000 = 400,000 (40.0%) redirects; 399x1000 (39.9%) stays
    {
        SpArea exact40[1] = { { { 0, 0, 400, 1000 }, 1, 0 } };
        SpArea under40[1] = { { { 0, 0, 399, 1000 }, 1, 0 } };
        p = scrollpick_choose(exact40, 1, 700, 500, 1, win, 1, client, 1);
        CHECK(p.redirect && p.reason == SP_PICK_DOMINANT, "exactly 40% redirects");
        p = scrollpick_choose(under40, 1, 700, 500, 1, win, 1, client, 1);
        CHECK(!p.redirect && p.reason == SP_STAY_SMALL, "39.9% stays at pointer");
    }

    // Side gap boundary: exactly 64px -> SP_PICK_NEAR even for small pane; 65px -> SP_STAY_SMALL
    {
        SpArea small[1] = { { { 0, 100, 200, 900 }, 1, 0 } }; // 16%
        // right edge is 200 (last inside pixel 199): 199 + 64 = 263 -> gap 64; 264 -> gap 65
        p = scrollpick_choose(small, 1, 263, 500, 1, win, 1, client, 1);
        CHECK(p.redirect && p.reason == SP_PICK_NEAR, "64px beside picks near");
        p = scrollpick_choose(small, 1, 264, 500, 1, win, 1, client, 1);
        CHECK(!p.redirect && p.reason == SP_STAY_SMALL, "65px beside small pane stays at pointer");
    }
}

static void test_empty_client_fallback(void)
{
    SpRect win = { 100, 100, 900, 700 };
    SpRect client = { 108, 132, 892, 692 };
    SpPick p;

    // Empty list + pointer on caption (title bar, inside win, outside client) -> client centre
    p = scrollpick_choose(NULL, 0, 400, 115, 1, win, 1, client, 1);
    CHECK(p.redirect && p.reason == SP_PICK_CLIENT && p.index == -1, "caption with empty list redirects to client centre");
    CHECK(p.x == 500 && p.y == 412, "client centre coords exact");
    CHECK(rect_eq(p.rc, client), "client rect returned");

    // Empty list + pointer on left border -> client centre
    p = scrollpick_choose(NULL, 0, 102, 400, 1, win, 1, client, 1);
    CHECK(p.redirect && p.reason == SP_PICK_CLIENT, "border with empty list redirects to client centre");

    // Empty list + pointer on desktop (foreground fallback) -> client centre
    p = scrollpick_choose(NULL, 0, 1200, 500, 1, win, 1, client, 1);
    CHECK(p.redirect && p.reason == SP_PICK_CLIENT, "desktop fallback with empty list redirects to client centre");

    // Empty list + pointer INSIDE client rect -> stay at pointer (no false redirect/flash)
    p = scrollpick_choose(NULL, 0, 500, 400, 1, win, 1, client, 1);
    CHECK(!p.redirect && p.reason == SP_STAY_NONE, "inside client rect with empty list stays at pointer");

    // Non-empty list (vertical only) + horizontal scroll from caption -> no false client fallback
    {
        SpArea v_only[1] = { { { 108, 132, 892, 692 }, 1, 0 } };
        p = scrollpick_choose(v_only, 1, 400, 115, 0, win, 1, client, 1);
        CHECK(!p.redirect && p.reason == SP_STAY_NONE, "horizontal on vertical-only UIA window does not trigger empty-list fallback");
    }

    // Negative multi-monitor coordinates (left monitor)
    {
        SpRect lwin = { -1920, 0, -920, 800 };
        SpRect lcl  = { -1912, 32, -928, 792 };
        p = scrollpick_choose(NULL, 0, -1500, 10, 1, lwin, 1, lcl, 1);
        CHECK(p.redirect && p.reason == SP_PICK_CLIENT, "negative monitor caption redirects");
        CHECK(p.x == -1420 && p.y == 412, "negative monitor centre exact");
    }

    // Tiny client rect (< SP_MIN_SIZE) ignored
    {
        SpRect tiny = { 108, 132, 118, 140 };
        p = scrollpick_choose(NULL, 0, 400, 115, 1, win, 1, tiny, 1);
        CHECK(!p.redirect && p.reason == SP_STAY_NONE, "tiny client rect does not redirect");
    }
}

int main(void)
{
    test_inside_and_near();
    test_dominant_and_teams();
    test_empty_client_fallback();
    printf("scrollpick_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
