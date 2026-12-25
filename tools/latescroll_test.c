// latescroll_test.c - latescroll.h: when a scroll key that typed scrolls after all, and when the "scroll with Alt"
// notice shows. Exit code 0 = all pass.
#include <stdio.h>
#include <string.h>
#include "latescroll.h"

static int g_fail, g_checks;
#define CHECK(cond, what) do { ++g_checks; if (!(cond)) { ++g_fail; printf("FAIL: %s\n", what); } } while (0)

#define WIN ((const void *)(size_t)1)
#define WIN2 ((const void *)(size_t)2)

static void late_rules(void)
{
    LateScroll s;
    BareNote b;
    int i;

    memset(&s, 0, sizeof(s));
    memset(&b, 0, sizeof(b));
    CHECK(ls_decide(&s, 100, 1000, WIN, 0, 0, 1) == LS_NONE, "nothing pending");
    ls_press(&s, 'J', 7, 1000, WIN, 1000);
    CHECK(ls_decide(&s, 1100, 1000, WIN, 0, 1, 0) == LS_WAIT, "still unknown waits");
    CHECK(ls_decide(&s, 1100, 1000, WIN, 0, 0, 1) == LS_SCROLL, "no text field scrolls");
    CHECK(s.taps == 1 && s.act == 7, "one tap");
    CHECK(ls_decide(&s, 1100, 1000, WIN, 0, 0, 0) == LS_DROP_TEXT, "a text field drops it");
    CHECK(ls_decide(&s, 1100, 1000, WIN2, 0, 0, 1) == LS_DROP_MOVED, "a moved focus drops it");
    CHECK(ls_decide(&s, 1100, 1000, WIN, 1, 0, 1) == LS_DROP_MOVED, "a menu or mouse mode drops it");
    CHECK(ls_decide(&s, 2001, 1000, WIN, 0, 0, 1) == LS_DROP_LATE, "a late answer drops it");
    for (i = 0; i < 8; ++i) {
        ls_key(&s, &b, 'J', 0);             // the same key again keeps it
        ls_press(&s, 'J', 7, 1100 + (unsigned)i * 50, WIN, 1000);
    }
    CHECK(s.taps == LS_TAPS_MAX && s.tick == 1000, "taps add up to the cap, the first press's time stays");
    ls_press(&s, 'J', 7, 3000, WIN, 1000);
    CHECK(s.taps == 1 && s.tick == 3000, "a press after the window starts over");
    ls_key(&s, &b, 'S', 0);
    CHECK(s.vk == 0, "another key drops it");
    ls_press(&s, 'J', 7, 4000, WIN, 1000);
    ls_key(&s, &b, 'J', 1);
    CHECK(s.vk == 0, "the key with a modifier (Alt+J) drops it");
    ls_press(&s, 'J', 7, 0xFFFFFF00u, WIN, 1000);
    CHECK(ls_decide(&s, 0x00000100u, 1000, WIN, 0, 0, 1) == LS_SCROLL, "the tick may wrap");
}

// One press of vk that typed unknown, as input.c does it; returns 1 when the notice goes out.
static int press(BareNote *b, unsigned vk, unsigned long pid, unsigned now)
{
    LateScroll s;

    memset(&s, 0, sizeof(s));
    ls_key(&s, b, vk, 0);
    return bn_press(b, vk, now, (const void *)(size_t)pid) && bn_take(b, pid, now);   // a window per process
}

static void note_rules(void)
{
    BareNote b;
    LateScroll s;
    unsigned long pid;
    int told;

    memset(&b, 0, sizeof(b));
    memset(&s, 0, sizeof(s));
    CHECK(!press(&b, 'D', 1, 1000), "a first press says nothing");
    CHECK(!press(&b, 'D', 1, 1200), "fast dd is typing");
    CHECK(press(&b, 'D', 1, 1900), "d, 700 ms, d says it");
    CHECK(!press(&b, 'D', 1, 2600), "once per process");
    CHECK(!press(&b, 'D', 1, 60000), "not again much later");
    CHECK(!press(&b, 'D', 1, 61000), "once per process, also after the gap");
    CHECK(!press(&b, 'D', 2, 62000), "d in another process ...");
    CHECK(press(&b, 'D', 2, 62700), "... is told too");
    CHECK(!press(&b, 'D', 3, 63400), "another process within 10 s waits");
    CHECK(!press(&b, 'D', 3, 73000), "3 s past the last press is a new start");
    CHECK(press(&b, 'D', 3, 73700), "and after the gap it is told");

    memset(&b, 0, sizeof(b));
    CHECK(!press(&b, 'D', 1, 1000), "d");
    CHECK(!press(&b, 'S', 1, 1700), "s");
    CHECK(!press(&b, 'D', 1, 2400), "d, s, d says nothing");
    CHECK(!press(&b, 'U', 1, 3100), "a different scroll key in between starts over");
    CHECK(!bn_press(&b, 'U', 3800, WIN2), "the same key in another window starts over");

    memset(&b, 0, sizeof(b));
    CHECK(!bn_press(&b, 'J', 1000, WIN), "j down");
    CHECK(!bn_held(&b, 'J', 1300), "not held long enough");
    CHECK(bn_held(&b, 'J', 1500), "held 500 ms");
    CHECK(!bn_held(&b, 'J', 1530), "once per press");
    CHECK(!bn_held(&b, 'K', 1600), "another key's repeat is nothing");
    ls_key(&s, &b, 'S', 0);
    CHECK(!bn_held(&b, 'J', 9000), "after another key the held rule is off");

    memset(&b, 0, sizeof(b));
    told = 0;
    for (pid = 1; pid <= BN_PIDS + 1; ++pid)
        told += bn_take(&b, pid, (unsigned)pid * BN_GAP_MS);
    CHECK(told == BN_PIDS + 1, "every new process is told");
    CHECK(!bn_take(&b, BN_PIDS + 1, 100u * BN_GAP_MS), "the last ones are remembered");
    CHECK(bn_take(&b, 1, 101u * BN_GAP_MS), "only the last BN_PIDS are remembered");
}

int main(void)
{
    late_rules();
    note_rules();
    printf("latescroll_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
