// aimon_engage.c - the first-summon hint card and the achievement note cards on this PC (docs/SERVER.md "Achievements and the
// first-run tour"; the phone does the same in TailmonService).
//
// The server decides everything: which achievements were earned and whether the hint was shown on some device of the account.
// This file only asks and shows the cards beside her (the 일정 알림 card's window: secretary_note_show). All on the UI thread; the
// server calls run on the workers of aimon_net.c (aimon_engage_call).
#include "common.h"
#include "aimon_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- every user-facing string of this file, in one place (a later translation worker finds them here) ----
#define TXT_HINT_WHEN   TX(T_E_HINT_WHEN)
#define TXT_HINT_TEXT   TX(T_E_HINT_TEXT)
#define TXT_ACHV_WHEN   TX(T_E_ACHV_WHEN)

enum { OP_ACHV = 1, OP_SEEN, OP_TOUR_GET, OP_TOUR_DONE };

#define NOTE_QUEUE 6
#define ACHV_POLL_MS 45000
#define TOUR_DELAY_MS 6000   // after she is on screen: the first-summon hint waits a moment so it is not lost in the start-up

typedef struct { WCHAR when[24], text[128]; } Note;

static struct {
    BOOL timer_on;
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
    secretary_note_show(g.queue[0].when, g.queue[0].text, SECRETARY_NOTE_MS);
    for (i = 1; i < g.queued; ++i) g.queue[i - 1] = g.queue[i];
    --g.queued;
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
    for (p = items; (p = strstr(p, "{\"id\":")) != NULL; ) {   // each item {"id":"hatch","name":"첫 부화","desc":"...","coins":5}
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

void engage_on_result(int op, BOOL ok, const char *json)
{
    switch (op) {
    case OP_ACHV: on_achv(ok, json); break;
    case OP_TOUR_GET: on_tour_get(ok, json); break;
    default: break;   // OP_SEEN, OP_TOUR_DONE: nothing to do with the answer
    }
}

// ---- the 1 s timer ----

void engage_on_timer(void)
{
    DWORD now = GetTickCount();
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
    g.achv_next = GetTickCount();
    if (SetTimer(g_main_wnd, ENGAGE_TIMER, 1000, NULL)) g.timer_on = TRUE;
}

void engage_stop(void)
{
    if (g.timer_on && g_main_wnd) KillTimer(g_main_wnd, ENGAGE_TIMER);
    g.timer_on = FALSE;
}

// A new sign-in: the hint is asked again for the new account.
void engage_identity_changed(void)
{
    g.tour_asked = g.tour_busy = FALSE;
    g.seen_since = 0;
    g.queued = 0;
    g.achv_busy = FALSE;
    g.achv_next = GetTickCount();
}
