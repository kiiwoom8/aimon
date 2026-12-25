// latescroll.h - a scroll key without Alt (j k u d) that typed because the focus was not known yet (input.c
// bare_key_ok, s_bare_asked). Two rules: the late scroll (LateScroll: the focus answer arrives and says "no text
// field", so the presses scroll after all) and the notice (BareNote: the app never says, so tell the user once that
// Alt + the key scrolls). Pure (no Windows call), so tools/latescroll_test.c checks them anywhere. Ticks are
// GetTickCount milliseconds and may wrap; `focus` is the focus window, compared only.
#ifndef LATESCROLL_H
#define LATESCROLL_H

#define LS_TAPS_MAX     5       // presses one late scroll may stand for
#define BN_AGAIN_MIN_MS 500     // the same key again this long after its last press ...
#define BN_AGAIN_MAX_MS 3000    // ... and no later: it did not do what the user wanted (fast "dd" is typing)
#define BN_HELD_MS      500     // or held this long
#define BN_GAP_MS       10000   // no second notice within this
#define BN_PIDS         16      // processes already told this run

typedef struct {
    unsigned vk;                // the key waiting for the answer, 0 = none
    int act;                    // its scroll action
    int taps;                   // its presses
    unsigned tick;              // the first one
    const void *focus;
} LateScroll;

typedef struct {
    unsigned vk;                // the last scroll key that typed unknown, 0 = another key came since
    unsigned tick;              // its last press
    int held_done;              // this press was already looked at by the held rule
    const void *focus;
    unsigned long pids[BN_PIDS];
    int n, next;
    int told;                   // a notice went out at told_tick
    unsigned told_tick;
} BareNote;

typedef struct {
    unsigned late, note;        // LateScroll.vk and BareNote.vk as ls_end found them
} LsKept;

enum { LS_NONE = 0, LS_WAIT, LS_DROP_LATE, LS_DROP_MOVED, LS_DROP_TEXT, LS_SCROLL };

// Every key down, before its own rules (modifiers too): both end here. Only a press that types unknown again takes
// them up (ls_resume), so no other path of that key (it scrolls, it types in a text field or a menu) leaves them
// behind.
static inline LsKept ls_end(LateScroll *s, BareNote *b)
{
    LsKept k;

    k.late = s->vk;
    k.note = b->vk;
    s->vk = 0;
    b->vk = 0;
    return k;
}

// This press typed unknown too: what ls_end took stands again (ls_press and bn_press compare the key).
static inline void ls_resume(LateScroll *s, BareNote *b, LsKept k)
{
    s->vk = k.late;
    b->vk = k.note;
}

static inline void ls_press(LateScroll *s, unsigned vk, int act, unsigned now, const void *focus, unsigned window_ms)
{
    if (s->vk == vk && s->focus == focus && now - s->tick <= window_ms) {
        if (s->taps < LS_TAPS_MAX)
            ++s->taps;
        return;
    }
    s->vk = vk;
    s->act = act;
    s->taps = 1;
    s->tick = now;
    s->focus = focus;
}

// A focus answer arrived: what becomes of the pending presses. LS_WAIT and LS_NONE keep the state as it is.
// blocked: paused, the hints, mouse mode, a menu open or a modifier down.
// unknown: still not known. other: no text field.
static inline int ls_decide(const LateScroll *s, unsigned now, unsigned window_ms, const void *focus, int blocked,
                            int unknown, int other)
{
    if (!s->vk)
        return LS_NONE;
    if (now - s->tick > window_ms)
        return LS_DROP_LATE;
    if (blocked || focus != s->focus)
        return LS_DROP_MOVED;
    if (unknown)
        return LS_WAIT;
    return other ? LS_SCROLL : LS_DROP_TEXT;
}

// A press that typed unknown. 1: the same key again in the same window after a pause, a notice is due.
static inline int bn_press(BareNote *b, unsigned vk, unsigned now, const void *focus)
{
    int again = b->vk == vk && b->focus == focus && now - b->tick >= BN_AGAIN_MIN_MS &&
                now - b->tick <= BN_AGAIN_MAX_MS;

    b->vk = vk;
    b->tick = now;
    b->focus = focus;
    b->held_done = 0;
    return again;
}

// A focus answer arrived. A known one (text field or not) says the app does tell: what typed before it was only
// early, so it is not the first of a pair (click, j, click, j must say nothing).
static inline void bn_answer(BareNote *b, int unknown)
{
    if (!unknown)
        b->vk = 0;
}

// An autorepeat of vk. 1, once per press: it has been held long enough.
static inline int bn_held(BareNote *b, unsigned vk, unsigned now)
{
    if (b->vk != vk || b->held_done || now - b->tick < BN_HELD_MS)
        return 0;
    b->held_done = 1;
    return 1;
}

// A notice is due for process pid: 1 if it goes out (once per process, BN_GAP_MS apart).
static inline int bn_take(BareNote *b, unsigned long pid, unsigned now)
{
    int i;

    if (b->told && now - b->told_tick < BN_GAP_MS)
        return 0;
    for (i = 0; i < b->n; ++i)
        if (b->pids[i] == pid)
            return 0;
    b->pids[b->next] = pid;
    b->next = (b->next + 1) % BN_PIDS;
    if (b->n < BN_PIDS)
        ++b->n;
    b->told = 1;
    b->told_tick = now;
    return 1;
}

#endif
