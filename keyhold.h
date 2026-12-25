// keyhold.h - scroll and other bare keys pressed while the focus answer is still being asked for are kept from the
// app until it comes (input.c): then they act, or they are typed in the order pressed. Typed at once, a key went to a
// window with no text box, and with the Korean IME on showed as a half-made letter at the screen's top left instead of
// scrolling. Pure (no Windows call), so tools/keyhold_test.c checks it anywhere. Ticks are GetTickCount milliseconds
// and may wrap; `focus` is the focus window, compared only.
#ifndef KEYHOLD_H
#define KEYHOLD_H

#define KH_PRESSES 8                    // presses held at most; the next one types them all
#define KH_EVENTS  (2 * KH_PRESSES)     // a press and its release
#define KH_MS      250                  // [mouse] bare_hold_ms: no answer this long after the first press, type them

typedef struct {
    unsigned short vk, scan;
    unsigned char extended, up;
} KhEvent;

typedef struct {
    KhEvent ev[KH_EVENTS];
    int n, presses;                     // n == 0: nothing is held
    unsigned tick;                      // the first press
    const void *focus;                  // the window it was pressed in
} KeyHold;

// What becomes of the held keys.
enum {
    KH_WAIT = 0,        // still being asked
    KH_ACT,             // no text field: they do what the key does there
    // every other one types them
    KH_TEXT,            // a text field
    KH_UNKNOWN,         // the app never says
    KH_TIMEOUT,         // no answer in time
    KH_MOVED,           // another window has the focus
    KH_BLOCKED,         // paused, the hints, mouse mode, a menu or a modifier meanwhile
    KH_OTHER_KEY,       // a key that is not held: they go first
    KH_CLICK,           // a mouse button: they go first
    KH_END              // lock, pause, module off, quit
};

// One press or release. 0: no room (a ninth press), nothing was stored. A release always has room.
static inline int kh_push(KeyHold *h, unsigned vk, unsigned scan, int extended, int up, unsigned now,
                          const void *focus)
{
    KhEvent *e;

    if (h->n >= KH_EVENTS || (!up && h->presses >= KH_PRESSES))
        return 0;
    if (!h->n) {
        h->tick = now;
        h->focus = focus;
    }
    e = &h->ev[h->n++];
    e->vk = (unsigned short)vk;
    e->scan = (unsigned short)scan;
    e->extended = extended != 0;
    e->up = up != 0;
    if (!up)
        ++h->presses;
    return 1;
}

// The focus answer as it stands. blocked: paused, the hints, mouse mode, a menu open or a modifier down.
// pending: still being asked. text / other: a text field / no text field; neither and not pending: never says.
// limit: how long after the first press the answer may still come.
static inline int kh_decide(const KeyHold *h, unsigned now, unsigned limit, const void *focus, int blocked,
                            int pending, int text, int other)
{
    if (focus != h->focus)
        return KH_MOVED;
    if (blocked)
        return KH_BLOCKED;
    if (other)
        return KH_ACT;
    if (text)
        return KH_TEXT;
    if (!pending)
        return KH_UNKNOWN;
    return now - h->tick >= limit ? KH_TIMEOUT : KH_WAIT;
}

// After a replay by the time limit, nothing more is held in that window until an answer settles: an app whose
// answer is slow would otherwise lag every letter typed there by the whole time limit. A replay by another key or
// a click ends only that queue. settles: how many settled answers there have been (uia_focus_settles).
typedef struct { const void *focus; unsigned settles; int shut; } KhGate;

static inline void kh_replayed(KhGate *g, int why, const void *focus, unsigned settles)
{
    if (why == KH_TIMEOUT) {
        g->focus = focus;
        g->settles = settles;
        g->shut = 1;
    }
}

static inline int kh_gate_open(const KhGate *g, const void *focus, unsigned settles)
{
    return !g->shut || g->focus != focus || g->settles != settles;
}

// The key of event i is still down: no release of it follows.
static inline int kh_still_down(const KeyHold *h, int i)
{
    int j;

    for (j = i + 1; j < h->n; ++j)
        if (h->ev[j].vk == h->ev[i].vk)
            return !h->ev[j].up && kh_still_down(h, j);
    return 1;
}

// The held presses one at a time, to act on. *at starts at 0; 0 when there is no more. repeats says whether
// presses of this key in a row stand for one step with a count (the scroll keys: d d is two notches of one
// scroll; g g is two presses). *down: the key is still held after the step's last press.
static inline int kh_next(const KeyHold *h, int *at, int (*repeats)(unsigned vk), unsigned *vk, int *taps, int *down)
{
    int i = *at, j, last;

    while (i < h->n && h->ev[i].up)
        ++i;
    if (i >= h->n)
        return 0;
    *vk = h->ev[i].vk;
    *taps = 1;
    last = i;
    for (j = i + 1; j < h->n && repeats((unsigned)*vk); ++j) {
        if (h->ev[j].up)
            continue;                   // a release does not end the run
        if (h->ev[j].vk != *vk)
            break;
        ++*taps;
        last = j;
    }
    *down = kh_still_down(h, last);
    *at = last + 1;
    return 1;
}

#endif
