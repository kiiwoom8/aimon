// keyhold_test.c - keyhold.h: which keys are held while the focus is asked for, when they act and when they are
// typed, and in what order. Exit code 0 = all pass.
#include <stdio.h>
#include <string.h>
#include "keyhold.h"

static int g_fail, g_checks;
#define CHECK(cond, what) do { ++g_checks; if (!(cond)) { ++g_fail; printf("FAIL: %s\n", what); } } while (0)

#define WIN ((const void *)(size_t)1)
#define WIN2 ((const void *)(size_t)2)

static int scroll_key(unsigned vk) { return vk == 'J' || vk == 'K' || vk == 'U' || vk == 'D'; }

static void down(KeyHold *h, unsigned vk, unsigned now) { kh_push(h, vk, vk, 0, 0, now, WIN); }
static void up(KeyHold *h, unsigned vk, unsigned now) { kh_push(h, vk, vk, 0, 1, now, WIN); }

static void decide_rules(void)
{
    KeyHold h;

    memset(&h, 0, sizeof(h));
    down(&h, 'J', 1000);
    CHECK(kh_decide(&h, 1100, KH_MS, WIN, 0, 1, 0, 0) == KH_WAIT, "still asked: keep holding");
    CHECK(kh_decide(&h, 1000 + KH_MS, KH_MS, WIN, 0, 1, 0, 0) == KH_TIMEOUT, "no answer in time");
    CHECK(kh_decide(&h, 1100, KH_MS, WIN, 0, 0, 0, 1) == KH_ACT, "no text field: act");
    CHECK(kh_decide(&h, 9000, KH_MS, WIN, 0, 0, 0, 1) == KH_ACT, "an answer that is in decides, however late the timer");
    CHECK(kh_decide(&h, 1100, KH_MS, WIN, 0, 0, 1, 0) == KH_TEXT, "a text field: type them");
    CHECK(kh_decide(&h, 1100, KH_MS, WIN, 0, 0, 0, 0) == KH_UNKNOWN, "an app that never says: type them");
    CHECK(kh_decide(&h, 1100, KH_MS, WIN2, 0, 0, 0, 1) == KH_MOVED, "another window: type them");
    CHECK(kh_decide(&h, 1100, KH_MS, WIN, 1, 0, 0, 1) == KH_BLOCKED, "a menu, a modifier or a pause: type them");
    CHECK(kh_decide(&h, 1399, 400, WIN, 0, 1, 0, 0) == KH_WAIT, "a longer limit: still asked before it");
    CHECK(kh_decide(&h, 1400, 400, WIN, 0, 1, 0, 0) == KH_TIMEOUT, "... and out at exactly that");
    CHECK(kh_decide(&h, 1050, 50, WIN, 0, 1, 0, 0) == KH_TIMEOUT, "a shorter one too");
    memset(&h, 0, sizeof(h));
    down(&h, 'J', 0xFFFFFFF0u);
    CHECK(kh_decide(&h, 0x00000010u, KH_MS, WIN, 0, 1, 0, 0) == KH_WAIT, "the tick may wrap");
    CHECK(kh_decide(&h, 0x00000200u, KH_MS, WIN, 0, 1, 0, 0) == KH_TIMEOUT, "... and still runs out");
    down(&h, 'K', 0x00000020u);
    CHECK(h.tick == 0xFFFFFFF0u, "the first press's time counts");
}

static void queue_rules(void)
{
    KeyHold h;
    int i, at;
    unsigned vk;
    int taps, held;

    memset(&h, 0, sizeof(h));
    for (i = 0; i < KH_PRESSES; ++i) {
        CHECK(kh_push(&h, 'J', 36, 0, 0, 1000, WIN), "a press is held");
        CHECK(kh_push(&h, 'J', 36, 0, 1, 1000, WIN), "... and its release");
    }
    CHECK(!kh_push(&h, 'J', 36, 0, 0, 1000, WIN) && h.n == KH_EVENTS, "a ninth press is not");
    memset(&h, 0, sizeof(h));
    for (i = 0; i < KH_PRESSES; ++i)
        kh_push(&h, "JKUDFGHL"[i], 1, 0, 0, 1000, WIN);
    CHECK(!kh_push(&h, ',', 1, 0, 0, 1000, WIN), "a ninth key is not");
    for (i = 0; i < KH_PRESSES; ++i)
        CHECK(kh_push(&h, "JKUDFGHL"[i], 1, 0, 1, 1000, WIN), "every held key's release has room");

    // d j k u typed fast in Korean (ㅇ ㅓ ㅏ ㅕ), the releases overlapping: the order stays.
    memset(&h, 0, sizeof(h));
    down(&h, 'D', 1000); down(&h, 'J', 1010); up(&h, 'D', 1020); down(&h, 'K', 1030);
    up(&h, 'J', 1040); down(&h, 'U', 1050); up(&h, 'K', 1060);
    CHECK(h.n == 7 && h.ev[0].vk == 'D' && !h.ev[0].up && h.ev[1].vk == 'J' && h.ev[2].vk == 'D' && h.ev[2].up &&
          h.ev[3].vk == 'K' && h.ev[4].vk == 'J' && h.ev[5].vk == 'U' && h.ev[6].vk == 'K' && h.ev[6].up,
          "every press and release in the order it came");
    CHECK(!kh_still_down(&h, 0) && !kh_still_down(&h, 1) && !kh_still_down(&h, 3) && kh_still_down(&h, 5),
          "only the last key is still down");

    // Acting: d d d is one step of three notches, d j d is three steps.
    memset(&h, 0, sizeof(h));
    down(&h, 'D', 1); up(&h, 'D', 2); down(&h, 'D', 3); up(&h, 'D', 4); down(&h, 'D', 5);
    at = 0;
    CHECK(kh_next(&h, &at, scroll_key, &vk, &taps, &held) && vk == 'D' && taps == 3 && held,
          "presses in a row add up, the last still down");
    CHECK(!kh_next(&h, &at, scroll_key, &vk, &taps, &held), "... and that is all");
    memset(&h, 0, sizeof(h));
    down(&h, 'D', 1); up(&h, 'D', 2); down(&h, 'J', 3); up(&h, 'J', 4); down(&h, 'D', 5); up(&h, 'D', 6);
    at = 0;
    CHECK(kh_next(&h, &at, scroll_key, &vk, &taps, &held) && vk == 'D' && taps == 1 && !held, "d");
    CHECK(kh_next(&h, &at, scroll_key, &vk, &taps, &held) && vk == 'J' && taps == 1 && !held, "then j");
    CHECK(kh_next(&h, &at, scroll_key, &vk, &taps, &held) && vk == 'D' && taps == 1 && !held, "then d");
    CHECK(!kh_next(&h, &at, scroll_key, &vk, &taps, &held), "no more");
    memset(&h, 0, sizeof(h));
    down(&h, 'G', 1); up(&h, 'G', 2); down(&h, 'G', 3); up(&h, 'G', 4);
    at = 0;
    CHECK(kh_next(&h, &at, scroll_key, &vk, &taps, &held) && vk == 'G' && taps == 1 && !held, "g g is two presses");
    CHECK(kh_next(&h, &at, scroll_key, &vk, &taps, &held) && vk == 'G' && taps == 1, "... both");
}

static void gate_rules(void)
{
    KhGate g;
    int why;

    memset(&g, 0, sizeof(g));
    CHECK(kh_gate_open(&g, WIN, 0), "open at the start");
    for (why = KH_ACT; why <= KH_END; ++why) {
        if (why == KH_TIMEOUT)
            continue;
        memset(&g, 0, sizeof(g));
        kh_replayed(&g, why, WIN, 5);
        CHECK(kh_gate_open(&g, WIN, 5), "another key, a click or an answer ends only that queue");
    }
    kh_replayed(&g, KH_TIMEOUT, WIN, 5);
    CHECK(!kh_gate_open(&g, WIN, 5), "after the time limit nothing more is held there");
    CHECK(kh_gate_open(&g, WIN2, 5), "... other windows still are");
    kh_replayed(&g, KH_OTHER_KEY, WIN, 5);
    CHECK(!kh_gate_open(&g, WIN, 5), "... a later flush does not open it");
    CHECK(kh_gate_open(&g, WIN, 6), "... the next settled answer does");
}

int main(void)
{
    decide_rules();
    queue_rules();
    gate_rules();
    printf("keyhold_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
