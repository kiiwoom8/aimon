// autoalt_test.c - checks autoalt.h (which spots scroll without Alt) and scrollpick_choose_force (scrollpick.h), no
// Windows call, so CI runs it on Linux. Exit code 0 = all pass.
#include <stdio.h>
#include <wchar.h>
#include "autoalt.h"
#include "scrollpick.h"

static int g_fail, g_checks;
#define CHECK(cond, what) do { ++g_checks; if (!(cond)) { ++g_fail; printf("FAIL %d: %s\n", __LINE__, what); } } while (0)

static AaSpot spot_of(int n, const wchar_t *title)
{
    AaSpot s = { (const void *)(size_t)(0x1000 + n), (const void *)(size_t)(0x2000 + n), 42, 0 };

    s.title = aa_title_hash(title);
    return s;
}

// T2: j k d u again after a pause, or held.
static void test_repeat_and_hold(void)
{
    static AutoAlt aa;
    AaSpot a = spot_of(1, L"one");
    unsigned long t = 100000;

    CHECK(!aa_bare(&aa, &a, 'J', 1, t), "first j types");
    CHECK(aa_bare(&aa, &a, 'J', 1, t + AA_REPEAT_MIN_MS), "again at the shortest pause scrolls");
    CHECK(aa_active(&aa, &a, t + 1000), "and is remembered");

    aa_reset(&aa);
    CHECK(!aa_bare(&aa, &a, 'D', 1, t), "d types");
    CHECK(!aa_bare(&aa, &a, 'D', 1, t + 120), "a fast dd (two Korean vowels) types");
    CHECK(!aa_bare(&aa, &a, 'D', 1, t + 120 + AA_REPEAT_MAX_MS + 1), "too late is another thought");

    aa_reset(&aa);
    CHECK(!aa_bare(&aa, &a, 'J', 1, t), "j");
    aa_other(&aa, 'A');
    CHECK(!aa_bare(&aa, &a, 'J', 1, t + 900), "another key in between starts over");

    aa_reset(&aa);
    CHECK(!aa_bare(&aa, &a, 'J', 0, t) && !aa_bare(&aa, &a, 'J', 0, t + 900), "nothing to scroll: always types");

    aa_reset(&aa);
    CHECK(!aa_bare(&aa, &a, 'U', 1, t), "u");
    CHECK(!aa_held(&aa, &a, 'U', 1, t + AA_HOLD_MS - 1), "not held long enough");
    CHECK(!aa_held(&aa, &a, 'U', 0, t + AA_HOLD_MS), "held over nothing to scroll");
    CHECK(aa_held(&aa, &a, 'U', 1, t + AA_HOLD_MS), "held scrolls");
}

// T1 and what forgets a spot.
static void test_manual_and_forget(void)
{
    static AutoAlt aa;
    AaSpot a = spot_of(1, L"one"), b = spot_of(1, L"two");
    unsigned long t = 100000;

    CHECK(!aa_manual(&aa, &a, 0, t), "Alt+j with no scroller does not latch");
    CHECK(!aa_active(&aa, &a, t), "so nothing is remembered");
    CHECK(aa_manual(&aa, &a, 1, t), "Alt+j with a scroller latches");
    CHECK(!aa_active(&aa, &b, t), "another tab title is another spot");
    CHECK(aa_active(&aa, &a, t), "back to the first tab");
    b = a;
    b.pid = 43;
    CHECK(!aa_active(&aa, &b, t), "a reused window handle of another process is another spot");

    aa_forget(&aa, &a);
    CHECK(!aa_active(&aa, &a, t + 1) && !aa_any(&aa), "typing or clicking there evicts it from memory");

    CHECK(aa_manual(&aa, &a, 1, t), "latch");
    aa_forget_current(&aa);
    CHECK(!aa_active(&aa, &a, t + 1), "a click forgets the current spot");

    CHECK(aa_manual(&aa, &a, 1, t), "latch");
    aa_drop(&aa);
    CHECK(aa_active(&aa, &a, t + 1), "a pause or menu only drops the counting");
    aa_reset(&aa);
    CHECK(!aa_any(&aa), "auto_alt off forgets all");
}

static void test_memory_limits(void)
{
    static AutoAlt aa;
    unsigned long t = 100000;
    AaSpot s[AA_SLOTS + 1];
    int i;

    for (i = 0; i <= AA_SLOTS; ++i)
        s[i] = spot_of(i, L"page");
    aa_manual(&aa, &s[0], 1, t);
    CHECK(aa_active(&aa, &s[0], t + AA_TTL_MS), "kept for the whole time to live");
    CHECK(!aa_active(&aa, &s[0], t + 2 * AA_TTL_MS + 1), "gone after it, counted from the last use");

    aa_reset(&aa);
    for (i = 0; i < AA_SLOTS; ++i)
        aa_manual(&aa, &s[i], 1, t + i);
    aa_active(&aa, &s[0], t + 100);             // s[1] is now the least recently used
    aa_manual(&aa, &s[AA_SLOTS], 1, t + 200);
    CHECK(aa_active(&aa, &s[0], t + 201), "a used one stays");
    CHECK(!aa_active(&aa, &s[1], t + 201), "the least recently used goes");
    CHECK(aa_active(&aa, &s[AA_SLOTS], t + 201), "the new one is in");

    aa_reset(&aa);
    CHECK(!aa_bare(&aa, &s[0], 'J', 1, 0xFFFFFF00ul), "j before the tick wraps");
    CHECK(aa_bare(&aa, &s[0], 'J', 1, (0xFFFFFF00ul + 900) & 0xFFFFFFFFul), "j after it");
}

// T3: the end of a page says nothing; a dead scroller takes two.
static void test_probe(void)
{
    static AutoAlt aa;
    AaSpot a = spot_of(1, L"one"), b = spot_of(1, L"two");
    unsigned long t = 100000;
    unsigned gen;
    int i;

    aa_see(&aa, &a);
    gen = aa.gen;
    for (i = 0; i < 5; ++i)
        CHECK(!aa_probe(&aa, gen, AA_PR_EDGE, i & 1, 10, 10, t + i * 100), "top / bottom never triggers");
    CHECK(!aa_active(&aa, &a, t), "nothing latched at a page end");

    CHECK(!aa_probe(&aa, gen, AA_PR_STILL, 0, 10, 10, t), "one still is not enough");
    CHECK(!aa_probe(&aa, gen, AA_PR_MOVED, 0, 10, 10, t + 100), "a move");
    CHECK(!aa_probe(&aa, gen, AA_PR_STILL, 0, 10, 10, t + 200), "starts the count over");
    CHECK(!aa_probe(&aa, gen, AA_PR_STILL, 0, 10, 10, t + 200 + AA_FAIL_MS + 1), "too far apart");
    CHECK(!aa_probe(&aa, gen, AA_PR_STILL, 0, 10 + AA_NEAR_PX + 1, 10, t + 3000), "another place");
    CHECK(aa_probe(&aa, gen, AA_PR_STILL, 0, 10 + AA_NEAR_PX + 1, 10, t + 3100), "two in a row there: force");
    CHECK(aa_force(&aa, &a, 10 + AA_NEAR_PX + 1, 10, t + 3200), "leaves the scroller there");
    CHECK(!aa_force(&aa, &a, 500, 500, t + 3300), "not where the pointer moved to");
    CHECK(!aa_force(&aa, &a, 10 + AA_NEAR_PX + 1, 10, t + 3400), "and that is forgotten");

    aa_reset(&aa);
    gen = aa.gen;
    aa_see(&aa, &b);                            // the tab changed while a probe was out
    CHECK(!aa_probe(&aa, gen, AA_PR_STILL, 0, 10, 10, t) && !aa_probe(&aa, gen, AA_PR_STILL, 0, 10, 10, t + 1),
          "a probe from before a title change is ignored");

    aa_reset(&aa);
    aa_see(&aa, &a);
    CHECK(!aa_probe(&aa, aa.gen, AA_PR_NONE, 0, 10, 10, t), "nothing under the pointer once");
    CHECK(aa_probe(&aa, aa.gen, AA_PR_NONE, 0, 10, 10, t + 100), "twice: force");
}

// T3 after the review: j then k is no failure, and a redirect ends by itself or with a move.
static void test_force_ends(void)
{
    static AutoAlt aa;
    AaSpot a = spot_of(1, L"one");
    unsigned long t = 100000, v = t + 100;

    aa_see(&aa, &a);
    CHECK(!aa_probe(&aa, aa.gen, AA_PR_STILL, 0, 10, 10, t) && !aa_probe(&aa, aa.gen, AA_PR_STILL, 1, 10, 10, v),
          "still down then still up does not latch");
    CHECK(!aa_active(&aa, &a, v), "nothing remembered");

    aa_reset(&aa);
    aa_see(&aa, &a);
    aa_probe(&aa, aa.gen, AA_PR_STILL, 0, 10, 10, t);
    CHECK(aa_probe(&aa, aa.gen, AA_PR_STILL, 0, 10, 10, v), "two the same way force");
    CHECK(aa_force(&aa, &a, 10, 10, v + AA_FORCE_TTL_MS / 2), "forced");
    CHECK(aa_force(&aa, &a, 10, 10, v + AA_FORCE_TTL_MS), "forced for the whole time");
    CHECK(!aa_force(&aa, &a, 10, 10, v + AA_FORCE_TTL_MS + 1), "use does not extend it");
    CHECK(aa_active(&aa, &a, v + AA_FORCE_TTL_MS + 1), "the spot stays active");

    aa_reset(&aa);
    aa_see(&aa, &a);
    aa_probe(&aa, aa.gen, AA_PR_STILL, 1, 10, 10, t);
    aa_probe(&aa, aa.gen, AA_PR_STILL, 1, 10, 10, v);
    aa_probe(&aa, aa.gen, AA_PR_MOVED, 1, 10, 10, v + 100);
    CHECK(!aa_force(&aa, &a, 10, 10, v + 200), "a move ends the redirect");
}

static void test_title_hash(void)
{
    CHECK(aa_title_hash(L"a") != aa_title_hash(L"b"), "titles differ");
    CHECK(aa_title_hash(L"새 탭") != aa_title_hash(L"새 창"), "Korean titles differ");
    CHECK(aa_title_hash(L"") == aa_title_hash(NULL), "no title");
}

static void test_force_pick(void)
{
    SpRect win = { 0, 0, 1000, 800 };
    SpArea areas[4] = {
        { { 0, 0, 1000, 800 }, 1, 0 },      // the dead one holding the pointer
        { { 700, 100, 800, 700 }, 1, 0 },   // near, small
        { { 850, 100, 990, 700 }, 1, 0 },   // farther
        { { 1200, 0, 1500, 800 }, 1, 0 }    // outside the window
    };
    SpPick p = scrollpick_choose_force(areas, 4, 500, 400, 1, win, 1);

    CHECK(p.redirect && p.reason == SP_PICK_FORCED && p.index == 1, "the nearest other area, however small");
    CHECK(p.x >= 700 && p.x < 800 && p.y >= 100 && p.y < 700, "aimed inside it");
    p = scrollpick_choose_force(areas, 1, 500, 400, 1, win, 1);
    CHECK(!p.redirect && p.index < 0, "no other area: stays");
    p = scrollpick_choose_force(areas, 4, 500, 400, 0, win, 1);
    CHECK(!p.redirect, "none scrolls that way");
}

int main(void)
{
    test_repeat_and_hold();
    test_manual_and_forget();
    test_memory_limits();
    test_probe();
    test_force_ends();
    test_title_hash();
    test_force_pick();
    printf("autoalt: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
