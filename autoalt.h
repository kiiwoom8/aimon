// autoalt.h - auto Alt ([mouse] auto_alt, HISTORY "Auto Alt"): where the app never says whether the focus is a text
// field (FOCUS_UNKNOWN), a scroll key without Alt types. A sign that the spot is not for typing makes g g, Shift + g
// and j k d u scroll there as Alt + key does:
//   T1  an Alt + scroll key there (aa_manual);
//   T2  j k d u pressed again AA_REPEAT_MIN_MS to AA_REPEAT_MAX_MS later with no other key between (aa_bare), or
//       held AA_HOLD_MS (aa_held);
//   T3  two bare scrolls the same way that move nothing although the window has a scroller: the next ones go to
//       another one for AA_FORCE_TTL_MS, then the pointer's is watched again (aa_probe, aa_force).
// The caller applies T1 and T2 only to a settled unknown focus, and says whether the window has a vertical scroller
// (has_scroll). A spot is (top window, focus window, process, title): remembered AA_TTL_MS after its last use and
// forgotten at once when the user types or clicks there or it shows a text field (aa_forget). aa_drop ends only what
// is being counted. Pure (no Windows call), so tools/autoalt_test.c checks it anywhere. Times are GetTickCount
// milliseconds and may wrap; windows are compared only.
#ifndef AUTOALT_H
#define AUTOALT_H

#include <stddef.h>

#define AA_TTL_MS        300000u    // a remembered spot, after its last use
#define AA_SLOTS         8          // spots remembered; the least recently used goes first
#define AA_REPEAT_MIN_MS 500u       // T2: a faster second press is typing ("dd", two Korean vowels) ...
#define AA_REPEAT_MAX_MS 3000u      // ... and a later one is another thought
#define AA_HOLD_MS       500u       // T2: or held this long
#define AA_FAIL_MS       2500u      // T3: two scrolls that moved nothing within this
#define AA_FORCE_TTL_MS  10000u     // T3: how long after the verdict the pointer's scroller is left alone
#define AA_NEAR_PX       64         // T3: the pointer's scroller is left alone only this near where it failed

// What a probe saw after a bare scroll (T3).
enum {
    AA_PR_MOVED,    // it scrolled
    AA_PR_EDGE,     // the scroller is at that end: it cannot move, which says nothing
    AA_PR_STILL,    // not at the end, and it did not move
    AA_PR_NONE      // nothing under the pointer scrolls, but the window has another vertical scroller (as STILL:
                    // some panes scroll without saying so, so it takes two)
};

typedef struct {
    const void *root, *focus;   // top window and focus window
    unsigned long pid;          // of root (a reused window handle is another spot)
    unsigned title;             // aa_title_hash of root's title: another tab is another spot
} AaSpot;

typedef struct {
    AaSpot spot;
    unsigned long seen;         // last use
    int used;
    int force, x, y;            // T3: the scroller at x, y does not move ...
    unsigned long force_ms;     // ... as found then
} AaSlot;

typedef struct {
    AaSpot spot;                // where the keys went last (aa_see)
    unsigned gen;               // of what is counted; a probe started under an older one is ignored
    int key;                    // T2: the j k d u that typed there last, 0 = none
    unsigned long key_ms;
    int fails;                  // T3: probes in a row that saw no move, all one way
    unsigned long fail_ms;
    int fail_x, fail_y, fail_up;
    AaSlot slot[AA_SLOTS];
} AutoAlt;

// FNV-1a. The title itself is never kept.
static inline unsigned aa_title_hash(const wchar_t *title)
{
    unsigned h = 2166136261u;

    for (; title && *title; ++title) {
        h = (h ^ ((unsigned)*title & 0xffu)) * 16777619u;
        h = (h ^ (((unsigned)*title >> 8) & 0xffu)) * 16777619u;
    }
    return h;
}

static inline int aa_same_spot(const AaSpot *a, const AaSpot *b)
{
    return a->root == b->root && a->focus == b->focus && a->pid == b->pid && a->title == b->title;
}

static inline int aa_near(int ax, int ay, int bx, int by)
{
    return ax - bx <= AA_NEAR_PX && bx - ax <= AA_NEAR_PX && ay - by <= AA_NEAR_PX && by - ay <= AA_NEAR_PX;
}

// What is being counted ends (another key, a menu, a pause, another spot); remembered spots stay.
static inline void aa_drop(AutoAlt *aa)
{
    aa->key = 0;
    aa->fails = 0;
    ++aa->gen;
}

// Everything is forgotten (auto_alt or bare_keys went off).
static inline void aa_reset(AutoAlt *aa)
{
    int i;

    for (i = 0; i < AA_SLOTS; ++i)
        aa->slot[i].used = 0;
    aa_drop(aa);
}

// Anything remembered or counted: FALSE lets the caller skip looking the spot up at every key.
static inline int aa_any(const AutoAlt *aa)
{
    int i;

    if (aa->key || aa->fails)
        return 1;
    for (i = 0; i < AA_SLOTS; ++i)
        if (aa->slot[i].used)
            return 1;
    return 0;
}

// The keys go to this spot now; what was counted at another one ends.
static inline void aa_see(AutoAlt *aa, const AaSpot *spot)
{
    if (aa_same_spot(&aa->spot, spot))
        return;
    aa->spot = *spot;
    aa_drop(aa);
}

static inline AaSlot *aa_find(AutoAlt *aa, const AaSpot *spot, unsigned long now)
{
    int i;

    for (i = 0; i < AA_SLOTS; ++i) {
        AaSlot *s = &aa->slot[i];

        if (!s->used)
            continue;
        if (now - s->seen > AA_TTL_MS)
            s->used = 0;
        else if (aa_same_spot(&s->spot, spot))
            return s;
    }
    return NULL;
}

static inline AaSlot *aa_latch(AutoAlt *aa, const AaSpot *spot, unsigned long now)
{
    AaSlot *s = aa_find(aa, spot, now);
    int i;

    if (!s) {
        s = &aa->slot[0];
        for (i = 0; i < AA_SLOTS && s->used; ++i)
            if (!aa->slot[i].used || now - aa->slot[i].seen > now - s->seen)
                s = &aa->slot[i];
        s->spot = *spot;
        s->used = 1;
        s->force = 0;
    }
    s->seen = now;
    return s;
}

// The spot scrolls without Alt (and stays remembered from now).
static inline int aa_active(AutoAlt *aa, const AaSpot *spot, unsigned long now)
{
    AaSlot *s = aa_find(aa, spot, now);

    if (!s)
        return 0;
    s->seen = now;
    return 1;
}

// T1: an Alt + scroll key at a spot whose focus is unknown. 1: the spot is active.
static inline int aa_manual(AutoAlt *aa, const AaSpot *spot, int has_scroll, unsigned long now)
{
    aa_see(aa, spot);
    aa->key = 0;
    if (aa_active(aa, spot, now))
        return 1;
    if (!has_scroll)
        return 0;
    aa_latch(aa, spot, now);
    return 1;
}

// A press of j k d u (key: its virtual key) without Alt at a settled unknown focus. 1: it scrolls, 0: it types and
// is counted for T2.
static inline int aa_bare(AutoAlt *aa, const AaSpot *spot, int key, int has_scroll, unsigned long now)
{
    aa_see(aa, spot);
    if (aa_active(aa, spot, now)) {
        aa->key = 0;
        return 1;
    }
    if (has_scroll && aa->key == key && now - aa->key_ms >= AA_REPEAT_MIN_MS && now - aa->key_ms <= AA_REPEAT_MAX_MS) {
        aa_latch(aa, spot, now);
        aa->key = 0;
        return 1;
    }
    aa->key = key;
    aa->key_ms = now;
    return 0;
}

// A press of key: any other one in between and the T2 count starts over.
static inline void aa_other(AutoAlt *aa, int key)
{
    if (aa->key != key)
        aa->key = 0;
}

// An autorepeat of the key that typed (aa_bare returned 0). 1: held long enough, it scrolls from now.
static inline int aa_held(AutoAlt *aa, const AaSpot *spot, int key, int has_scroll, unsigned long now)
{
    aa_see(aa, spot);
    if (!has_scroll || aa->key != key || now - aa->key_ms < AA_HOLD_MS)
        return 0;
    aa_latch(aa, spot, now);
    aa->key = 0;
    return 1;
}

// The user typed or clicked there, or it shows a text field: the spot is forgotten.
static inline void aa_forget(AutoAlt *aa, const AaSpot *spot)
{
    int i;

    for (i = 0; i < AA_SLOTS; ++i)
        if (aa->slot[i].used && aa_same_spot(&aa->slot[i].spot, spot))
            aa->slot[i].used = 0;
    if (aa_same_spot(&aa->spot, spot))
        aa_drop(aa);
}

// The same for the spot the keys went to last (a click, which the mouse hook hears without looking windows up).
static inline void aa_forget_current(AutoAlt *aa)
{
    aa_forget(aa, &aa->spot);
}

// T3: a probe's answer for a bare scroll at x, y; gen is aa->gen as it was when the press was made. 1: the
// pointer's scroller does not work, the next bare scroll there goes to another one.
static inline int aa_probe(AutoAlt *aa, unsigned gen, int result, int up, int x, int y, unsigned long now)
{
    AaSlot *s;

    if (gen != aa->gen)
        return 0;
    switch (result) {
    case AA_PR_MOVED:
        aa->fails = 0;
        s = aa_find(aa, &aa->spot, now);
        if (s)
            s->force = 0;
        return 0;
    case AA_PR_STILL:
    case AA_PR_NONE:
        // j then k on a working scroller can end where it began: only fails the same way count together.
        if (aa->fails && (aa->fail_up != up || now - aa->fail_ms > AA_FAIL_MS ||
                          !aa_near(aa->fail_x, aa->fail_y, x, y)))
            aa->fails = 0;
        aa->fail_ms = now;
        aa->fail_x = x;
        aa->fail_y = y;
        aa->fail_up = up;
        if (++aa->fails < 2)
            return 0;
        break;
    default:
        return 0;
    }
    s = aa_latch(aa, &aa->spot, now);
    s->force = 1;
    s->force_ms = now;
    s->x = x;
    s->y = y;
    aa->fails = 0;
    return 1;
}

// A bare scroll at x, y there must leave the pointer's scroller (T3). A pointer moved away forgets that, and so does
// time: use does not extend it, so a wrong verdict ends by itself and the next press is watched again.
static inline int aa_force(AutoAlt *aa, const AaSpot *spot, int x, int y, unsigned long now)
{
    AaSlot *s = aa_find(aa, spot, now);

    if (!s || !s->force)
        return 0;
    if (now - s->force_ms > AA_FORCE_TTL_MS || !aa_near(s->x, s->y, x, y)) {
        s->force = 0;
        return 0;
    }
    s->seen = now;
    return 1;
}

#endif
