// aimon_engage.c - 집중 sessions, the first-summon hint card and the achievement note cards on this PC (docs/SERVER.md
// "Focus, achievements and the first-run tour"; the phone does the same in TailmonService).
//
// The server decides every number: it records this PC's focusStart, checks at focusDone that the session's length has really
// passed, awards the exp (capped per Korean day), keeps the streak, and says which achievements were earned. This file only
// asks and shows: the countdown (bubble header, tray tip), her settling while a session runs (tm_core_set_focus through
// secretary_set_focus), and the cards beside her (the 일정 알림 card's window: secretary_note_show). Leaving early is no failure:
// 집중 끝내기 tells the server (focusStop) and nothing else happens, no card, no message. A session does not survive a restart.
// All on the UI thread; the server calls run on the workers of aimon_net.c (aimon_engage_call).
#include "common.h"
#include "aimon_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- every user-facing string of this file, in one place (a later translation worker finds them here) ----
#define TXT_FOCUS_TIP   TX(T_E_FOCUS_TIP)       // the tray's tooltip while a session runs
#define TXT_FOCUS_HEAD  TX(T_E_FOCUS_HEAD)                // the bubble header's right side
#define TXT_DONE_WHEN   TX(T_E_DONE_WHEN)         // the note card's accent line
#define TXT_DONE_EXP    TX(T_E_DONE_EXP)
#define TXT_DONE_STREAK TX(T_E_DONE_STREAK)
#define TXT_DONE_PLAIN  TX(T_E_DONE_PLAIN)
#define TXT_DONE_CAP    TX(T_E_DONE_CAP)
#define TXT_HINT_WHEN   TX(T_E_HINT_WHEN)
#define TXT_HINT_TEXT   TX(T_E_HINT_TEXT)
#define TXT_ACHV_WHEN   TX(T_E_ACHV_WHEN)

enum { OP_START = 1, OP_DONE, OP_STOP, OP_ACHV, OP_SEEN, OP_TOUR_GET, OP_TOUR_DONE };

#define NOTE_QUEUE 6
#define ACHV_POLL_MS 45000
#define TOUR_DELAY_MS 6000   // after she is on screen: the first-summon hint waits a moment so it is not lost in the start-up

typedef struct { WCHAR when[24], text[128]; } Note;

static struct {
    BOOL timer_on;
    BOOL running, starting, finishing, stopping;
    DWORD end_tick;       // GetTickCount() at which the session's length has passed (compared wrap-safe)
    DWORD retry_tick;     // finishing again after a refusal for a few seconds of clock difference
    int len;              // minutes
    int shown_sec;        // the seconds last drawn (a redraw only when it changes)
    int shown_min;        // the minutes last put in the tray tip
    BOOL tour_asked, tour_busy;
    DWORD seen_since;     // when she was first seen on screen (tick), 0 = not yet
    DWORD achv_next;      // the next achievement poll (tick)
    BOOL achv_busy;
    Note queue[NOTE_QUEUE];
    int queued;
} g;

// ---- tiny readers of the server's answers (it writes plain JSON: no whitespace, strings escape only quotes and controls) ----

static const char *jkey(const char *json, const char *key)
{
    char pat[48];
    const char *p;
    if (!json) return NULL;
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(json, pat);
    return p ? p + strlen(pat) : NULL;
}

static long long jnum(const char *json, const char *key, long long def)
{
    const char *p = jkey(json, key);
    if (!p) return def;
    if (*p != '-' && (*p < '0' || *p > '9')) return def;
    return _atoi64(p);
}

// The string after `from` (a JSON value starting at its opening quote) as UTF-16; returns the position after it or NULL.
static const char *jtext(const char *from, WCHAR *out, int cch)
{
    char utf8[400];
    int n = 0;
    const char *p = from;
    if (!p || *p != '"') return NULL;
    for (++p; *p && *p != '"' && n < (int)sizeof(utf8) - 1; ++p) {
        if (*p == '\\' && p[1]) {
            ++p;
            utf8[n++] = *p == 'n' ? ' ' : *p == 't' ? ' ' : *p;   // \" \\ \/ stay; \n \t become a space; \uXXXX is not made by the server
        } else {
            utf8[n++] = *p;
        }
    }
    utf8[n] = 0;
    if (*p != '"') return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, cch) <= 0) out[0] = 0;
    out[cch - 1] = 0;
    return p + 1;
}

// ---- the cards beside her ----

static void queue_note(const WCHAR *when, const WCHAR *text)
{
    if (g.queued >= NOTE_QUEUE) return;
    lstrcpynW(g.queue[g.queued].when, when, 24);
    lstrcpynW(g.queue[g.queued].text, text, 128);
    ++g.queued;
}

// One card at a time, when she is on this screen, no card is up and the bubble is closed (it is a menu: the card never covers it).
static void pump_notes(void)
{
    int i;
    if (!g.queued || tailmon_social_visit_waiting() || secretary_note_shown() || secretary_bubble_open() || secretary_presence_hidden()) return;
    secretary_note_show(g.queue[0].when, g.queue[0].text);
    for (i = 1; i < g.queued; ++i) g.queue[i - 1] = g.queue[i];
    --g.queued;
}

// ---- the countdown ----

static int left_ms(void) { return (int)(g.end_tick - GetTickCount()); }

BOOL engage_focus_running(void) { return g.running; }

BOOL engage_focus_text(WCHAR *out, int cch)
{
    int left, sec;
    if (!g.running) return FALSE;
    left = left_ms();
    sec = left > 0 ? (left + 999) / 1000 : 0;
    _snwprintf(out, (size_t)cch, TXT_FOCUS_HEAD, sec / 60, sec % 60);
    out[cch - 1] = 0;
    return TRUE;
}

static void focus_ended(void)
{
    g.running = g.starting = g.finishing = g.stopping = FALSE;
    g.shown_sec = g.shown_min = -1;
    secretary_set_focus(FALSE);
    secretary_focus_changed();
    tray_update();
}

void engage_focus_toggle(void)
{
    if (!aimon_signed_in()) { aimon_pair_open(); return; }
    if (g.starting || g.finishing || g.stopping) return;
    if (g.running) {   // leaving early: the server forgets the start; nothing is awarded, counted against anyone, or said
        g.stopping = TRUE;
        aimon_engage_call(OP_STOP, "focusStop", "[]");
        focus_ended();   // at once on screen; the answer changes nothing
        g.stopping = FALSE;
        return;
    }
    g.starting = TRUE;
    aimon_engage_call(OP_START, "focusStart", "[]");
}

// ---- the server's answers ----

static void on_start(BOOL ok, const char *json, const char *why)
{
    int len;
    g.starting = FALSE;
    if (!ok) {   // a refusal ("집중 요청이 너무 잦아요...") is shown as a balloon, the way a meal's is
        const char *msg = why, *sep = strstr(why, ": ");
        WCHAR text[300];
        if (sep) { sep = strstr(sep + 2, ": "); if (sep) msg = sep + 2; }
        if (MultiByteToWideChar(CP_UTF8, 0, msg, -1, text, 300) <= 0) wcscpy(text, TX(T_E_START_FAIL));
        text[299] = 0;
        tray_balloon(TX(T_AIMON), text);
        return;
    }
    len = (int)jnum(json, "len", 25);
    if (len != 15 && len != 25 && len != 50) len = 25;
    g.len = len;
    g.end_tick = GetTickCount() + (DWORD)len * 60000u;
    g.running = TRUE;
    g.shown_sec = g.shown_min = -1;
    secretary_set_focus(TRUE);
    secretary_focus_changed();
    tray_update();
}

static void on_done(BOOL ok, const char *json, const char *why)
{
    g.finishing = FALSE;
    if (!ok) {
        // a few seconds of clock difference: the server says the session has not run its length yet; ask again shortly
        if (strstr(why, "invalid_argument")) { g.retry_tick = GetTickCount() + 4000; return; }
        focus_ended();   // not_found (the start is gone) and anything else: the session is over here
        return;
    }
    {
        WCHAR when[24], text[128], part[64];
        long long exp = jnum(json, "exp", 0), streak = jnum(json, "streak", 0), min = jnum(json, "min", g.len);
        BOOL capped = strstr(json, "\"capped\":true") != NULL;
        _snwprintf(when, 24, TXT_DONE_WHEN, (int)min);
        when[23] = 0;
        text[0] = 0;
        if (exp > 0) { _snwprintf(text, 128, TXT_DONE_EXP, (int)exp); text[127] = 0; }
        else if (capped) lstrcpynW(text, TXT_DONE_CAP, 128);
        if (streak >= 2) {
            _snwprintf(part, 64, TXT_DONE_STREAK, (int)streak);
            part[63] = 0;
            if (text[0] && wcslen(text) + wcslen(part) + 4 < 128) { wcscat(text, L" · "); wcscat(text, part); }
            else if (!text[0]) lstrcpynW(text, part, 128);
        }
        if (!text[0]) lstrcpynW(text, TXT_DONE_PLAIN, 128);
        queue_note(when, text);
    }
    focus_ended();
    g.achv_next = GetTickCount();   // an achievement earned with it shows right after
}

static void on_achv(BOOL ok, const char *json)
{
    const char *items, *p;
    char ids[96];
    int n = 0, coins;
    g.achv_busy = FALSE;
    if (!ok) return;
    items = jkey(json, "items");
    if (!items || *items != '[') return;
    ids[0] = 0;
    for (p = items; (p = strstr(p, "{\"id\":")) != NULL; ) {   // each item {"id":"focus1","name":"첫 집중","desc":"...","coins":5}
        char id[40];
        WCHAR name[96], when[24];
        const char *q = p + 6, *end;
        int i = 0;
        if (*q != '"') break;
        for (++q; *q && *q != '"' && i < (int)sizeof(id) - 1; ++q) id[i++] = *q;
        id[i] = 0;
        end = strstr(p, "}");
        {
            const char *nm = strstr(p, "\"name\":");
            if (nm && (!end || nm < end)) jtext(nm + 7, name, 96); else name[0] = 0;
        }
        coins = (int)jnum(p, "coins", 0);
        if (name[0]) {
            _snwprintf(when, 24, TXT_ACHV_WHEN, coins);
            when[23] = 0;
            queue_note(when, name);
        }
        if (n < 3 && strlen(ids) + strlen(id) + 4 < sizeof(ids)) {
            strcat(ids, n ? ",\"" : "\"");
            strcat(ids, id);
            strcat(ids, "\"");
            ++n;
        }
        p = end ? end : p + 6;
    }
    if (n) {   // shown on this PC now: tell the server so no other device shows them again
        char args[120];
        snprintf(args, sizeof(args), "[[%s]]", ids);
        aimon_engage_call(OP_SEEN, "achvSeen", args);
    }
}

static void on_tour_get(BOOL ok, const char *json)
{
    g.tour_busy = FALSE;
    if (!ok) return;   // asked again at the next check
    g.tour_asked = TRUE;
    if (jnum(json, "hint", 0) > 0) return;   // already shown on some device of this account
    queue_note(TXT_HINT_WHEN, TXT_HINT_TEXT);
    aimon_engage_call(OP_TOUR_DONE, "tourDone", "[\"hint\"]");   // once per account: marked as soon as it is queued
}

void engage_on_result(int op, BOOL ok, const char *json, const char *why)
{
    switch (op) {
    case OP_START: on_start(ok, json, why); break;
    case OP_DONE: on_done(ok, json, why); break;
    case OP_ACHV: on_achv(ok, json); break;
    case OP_TOUR_GET: on_tour_get(ok, json); break;
    default: break;   // OP_STOP, OP_SEEN, OP_TOUR_DONE: nothing to do with the answer
    }
}

// ---- the 1 s timer ----

void engage_on_timer(void)
{
    DWORD now = GetTickCount();
    if (g.running && !g.starting) {
        int left = left_ms(), sec = left > 0 ? (left + 999) / 1000 : 0;
        if (sec != g.shown_sec) {
            g.shown_sec = sec;
            secretary_focus_changed();
            if (sec / 60 != g.shown_min) { g.shown_min = sec / 60; tray_update(); }
        }
        if (left <= 0 && !g.finishing && (!g.retry_tick || (int)(now - g.retry_tick) >= 0)) {
            g.finishing = TRUE;
            g.retry_tick = 0;
            aimon_engage_call(OP_DONE, "focusDone", "[]");
        }
    }
    if (!aimon_signed_in() || secretary_presence_hidden()) { g.seen_since = 0; pump_notes(); return; }
    if (!g.seen_since) g.seen_since = now ? now : 1;
    // the first-summon hint card: asked once she has been on screen a few seconds; shown once per account
    if (!g.tour_asked && !g.tour_busy && (int)(now - g.seen_since) >= TOUR_DELAY_MS) {
        g.tour_busy = TRUE;
        aimon_engage_call(OP_TOUR_GET, "get", "[\"tour\"]");
    }
    // achievements earned (by time, a battle, a meal ...): the device that holds her shows them
    if (!g.achv_busy && g.tour_asked && (int)(now - g.achv_next) >= 0) {
        g.achv_busy = TRUE;
        g.achv_next = now + ACHV_POLL_MS;
        aimon_engage_call(OP_ACHV, "achvPending", "[]");
    }
    pump_notes();
}

void engage_start(void)
{
    if (g.timer_on || !g_main_wnd) return;
    g.shown_sec = g.shown_min = -1;
    g.achv_next = GetTickCount();
    if (SetTimer(g_main_wnd, ENGAGE_TIMER, 1000, NULL)) g.timer_on = TRUE;
}

void engage_stop(void)
{
    if (g.timer_on && g_main_wnd) KillTimer(g_main_wnd, ENGAGE_TIMER);
    g.timer_on = FALSE;
}

// A new sign-in: the session of the old account is gone, and the hint is asked again for the new one.
void engage_identity_changed(void)
{
    if (g.running) focus_ended();
    g.tour_asked = g.tour_busy = FALSE;
    g.seen_since = 0;
    g.queued = 0;
    g.achv_busy = FALSE;
    g.achv_next = GetTickCount();
}

// tools/bubble_preview.c: shows the header timer without a server (secs left; 0 = off).
void engage_preview_set(int secs)
{
    g.running = secs > 0;
    g.end_tick = GetTickCount() + (DWORD)secs * 1000 + 500;
}
