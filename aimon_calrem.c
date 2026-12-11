// aimon_calrem.c - the 달력 tab's reminders as her card (docs/SERVER.md "달력"; Kim 2026-12-11: the editor offers 알림, so an Aimon-only event
// must remind too). The server's calList answers `fires`: the next reminders of the next three days (calFires_ in server/Cal.js: id, day, t,
// at = the reminder's time, start = the event's, rem, title). The notes worker (aimon_notes.c, its tailmon_call slot) reads them once a
// minute while she is here; the UI thread, every 3 s (notes_on_timer), shows the one whose time has come as a card with the title and the time
// and a button 열기 that opens the 메모 panel on the 달력 tab at that day.
//
//   - once per event and start (`id@start`), kept in "<settings>.calrem" so a restart does not show it twice; a repeat of an event is a
//     new start and a new card;
//   - not before its time, and while the event has not begun (a minute of grace after it): a card for a past event is never shown;
//   - not with [modules] note or note_cal off, not while she is away, not while another card or the bubble or the panel is up;
//   - one card with the 일정 알림 (module calendar, tailmon_presence.c agenda_ui): the same start minute and the same title is one card, whichever
//     comes first (calrem_card_seen / calrem_card_mark, UI thread).
#include "common.h"
#include "aimon_text.h"
#include <stdio.h>
#include <stdlib.h>

#ifndef CR_SLOT
#define CR_SLOT       4                  // aimon_notes.c NT_SLOT: this poll runs on the notes worker, so it shares that thread's connection
#endif
#define CR_MAX        24                 // calFires_ answers 20 at most
#define CR_POLL_MS    60000
#define CR_RETRY_MS   30000
#define CR_GRACE_MS   60000              // an event is still announced this long after it began
#define CR_SEEN       64                 // keys kept in the file
#define CR_CARDS      24                 // cards shown here or by the 일정 알림, for the one-card rule
#define CR_TITLE      640                // 200 characters of UTF-8

typedef struct { char id[16]; char day[11]; char t[8]; long long at, start; char title[CR_TITLE]; } CalFire;

static CRITICAL_SECTION g_cs;
static BOOL g_cs_on;
static CalFire g_fires[CR_MAX];          // g_cs: the last answer
static int g_nfires;
static long long g_off;                  // g_cs: the server's clock minus this PC's (ms), from the last answer
static BOOL g_have;                      // g_cs: an answer came
static DWORD g_next;                     // worker only: when to ask again

static char g_seen[CR_SEEN][40];         // UI thread: shown keys, oldest first (the file's lines)
static int g_nseen;
static BOOL g_loaded;
typedef struct { long long minute; char title[96]; } Shown;
static Shown g_cards[CR_CARDS];          // UI thread: (start minute, title) of cards shown, a ring
static int g_ncards;
static BOOL g_card_on;                   // our card is up
static char g_card_day[11];              // its event's day, for 열기

// ---------------------------------------------------------------------------
// Pure parts (tools/calrem_test.c)

// calList's answer -> the fires; the server's `now` in *srv_now. -1: the answer has no `fires`.
static int cr_parse(const char *answer, CalFire *out, int max, long long *srv_now)
{
    const char *f = tailmon_jfind(answer, "fires"), *p, *now = tailmon_jfind(answer, "now");
    int n = 0;
    *srv_now = now ? tailmon_jnum(now) : 0;
    if (!f || *f != '[') return -1;
    for (p = f + 1; p;) {
        const char *next, *v;
        AimonBuf b = {0};
        CalFire *o = &out[n];
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t' || *p == ',') ++p;
        if (*p != '{' || n >= max) break;
        next = tailmon_jskip(p);
        if (!next) break;
        memset(o, 0, sizeof(*o));
        if ((v = tailmon_jfind(p, "id")) != NULL && tailmon_jstr(v, &b) && b.p) lstrcpynA(o->id, b.p, (int)sizeof(o->id));
        free(b.p); memset(&b, 0, sizeof(b));
        if ((v = tailmon_jfind(p, "day")) != NULL && tailmon_jstr(v, &b) && b.p) lstrcpynA(o->day, b.p, (int)sizeof(o->day));
        free(b.p); memset(&b, 0, sizeof(b));
        if ((v = tailmon_jfind(p, "t")) != NULL && tailmon_jstr(v, &b) && b.p) lstrcpynA(o->t, b.p, (int)sizeof(o->t));
        free(b.p); memset(&b, 0, sizeof(b));
        if ((v = tailmon_jfind(p, "title")) != NULL && tailmon_jstr(v, &b) && b.p) lstrcpynA(o->title, b.p, (int)sizeof(o->title));
        free(b.p);
        o->at = (v = tailmon_jfind(p, "at")) != NULL ? tailmon_jnum(v) : 0;
        o->start = (v = tailmon_jfind(p, "start")) != NULL ? tailmon_jnum(v) : 0;
        if (o->id[0] && o->day[0] && o->start > 0) ++n;
        p = next;
    }
    return n;
}

static void cr_key(const CalFire *f, char *out, size_t cch)
{
    _snprintf(out, cch - 1, "%s@%lld", f->id, f->start);
    out[cch - 1] = 0;
}

static BOOL cr_has(const char *key)
{
    int i;
    for (i = 0; i < g_nseen; ++i) if (strcmp(g_seen[i], key) == 0) return TRUE;
    return FALSE;
}

// the one-card rule: the start's minute and the title (trimmed, ASCII case folded)
static void cr_norm(const char *title, char *out, size_t cch)
{
    size_t n;
    while (*title == ' ' || *title == '\t') ++title;
    lstrcpynA(out, title, (int)cch);
    out[cch - 1] = 0;
    n = strlen(out);
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\t' || out[n - 1] == '\r' || out[n - 1] == '\n')) out[--n] = 0;
}

static BOOL cr_card_has(const char *title, long long start)
{
    char norm[96];
    int i;
    cr_norm(title, norm, sizeof(norm));
    for (i = 0; i < CR_CARDS; ++i)
        if (g_cards[i].minute == start / 60000 && g_cards[i].title[0] && _stricmp(g_cards[i].title, norm) == 0) return TRUE;
    return FALSE;
}

// The first fire to show now: its time is here, the event has not been over for a minute, and neither this key nor a card of the same
// minute and title was shown. -1: none.
static int cr_pick(const CalFire *f, int n, long long now)
{
    int i;
    char key[40];
    for (i = 0; i < n; ++i) {
        cr_key(&f[i], key, sizeof(key));
        if (f[i].at > now || now > f[i].start + CR_GRACE_MS) continue;
        if (cr_has(key) || cr_card_has(f[i].title, f[i].start)) continue;
        return i;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// The file of shown keys

static BOOL cr_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path(), *dot = wcsrchr(ini, L'.'), *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (!stem || stem + 9 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".calrem", 8);
    return TRUE;
}

static void cr_load(void)
{
    WCHAR path[APP_PATH_MAX];
    static char text[CR_SEEN * 41 + 8];
    DWORD got = 0;
    HANDLE f;
    char *p, *e;
    g_loaded = TRUE;
    g_nseen = 0;
    if (!cr_path(path, APP_PATH_MAX)) return;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, text, sizeof(text) - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    text[got] = 0;
    for (p = text; *p && g_nseen < CR_SEEN; p = e + (*e ? 1 : 0)) {
        size_t n;
        for (e = p; *e && *e != '\n'; ++e) {}
        n = (size_t)(e - p);
        if (n && p[n - 1] == '\r') --n;
        if (n > 0 && n < sizeof(g_seen[0])) {
            memcpy(g_seen[g_nseen], p, n);
            g_seen[g_nseen][n] = 0;
            ++g_nseen;
        }
        if (!*e) break;
    }
}

static void cr_save(void)
{
    WCHAR path[APP_PATH_MAX];
    static char text[CR_SEEN * 41 + 8];
    HANDLE f;
    DWORD wrote = 0;
    int i, n = 0;
    if (!cr_path(path, APP_PATH_MAX)) return;
    for (i = 0; i < g_nseen; ++i) n += _snprintf(text + n, sizeof(text) - (size_t)n - 1, "%s\n", g_seen[i]);
    f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, text, (DWORD)n, &wrote, NULL);
    CloseHandle(f);
}

static void cr_mark(const CalFire *f)
{
    char key[40];
    if (!g_loaded) cr_load();
    cr_key(f, key, sizeof(key));
    if (cr_has(key)) return;
    if (g_nseen >= CR_SEEN) { memmove(g_seen[0], g_seen[1], sizeof(g_seen[0]) * (CR_SEEN - 1)); --g_nseen; }
    lstrcpynA(g_seen[g_nseen++], key, (int)sizeof(g_seen[0]));
    cr_save();
}

// ---------------------------------------------------------------------------
// The 일정 알림 card and ours are one card

BOOL calrem_card_seen(const char *title_utf8, long long start_ms)
{
    return cr_card_has(title_utf8 ? title_utf8 : "", start_ms);
}

void calrem_card_mark(const char *title_utf8, long long start_ms)
{
    Shown *s = &g_cards[g_ncards % CR_CARDS];
    cr_norm(title_utf8 ? title_utf8 : "", s->title, sizeof(s->title));
    s->minute = start_ms / 60000;
    ++g_ncards;
    if (g_ncards >= 2 * CR_CARDS) g_ncards -= CR_CARDS;
}

// ---------------------------------------------------------------------------
// The worker side: the notes worker calls this on each pass while she is here

static long long cr_local_ms(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

void calrem_init(void)
{
    if (g_cs_on) return;
    InitializeCriticalSection(&g_cs);
    g_cs_on = TRUE;
    g_nfires = 0;
    g_have = FALSE;
    g_next = 0;
    g_card_on = FALSE;
    g_card_day[0] = 0;
}

void calrem_done(void)
{
    if (!g_cs_on) return;
    g_cs_on = FALSE;
    DeleteCriticalSection(&g_cs);
}

// Worker thread. Asks the server for the reminders about once a minute (a day's list is all it needs to answer `fires`).
void calrem_poll(void)
{
    SYSTEMTIME st;
    char args[40], why[200], *v;
    CalFire *tmp;
    long long srv = 0, local;
    int n;
    DWORD now = GetTickCount();
    if (!g_cs_on || (long)(now - g_next) < 0) return;
    if (!g_cfg.module_note || !g_cfg.module_note_cal || !aimon_signed_in()) { g_next = now + CR_POLL_MS; return; }
    GetLocalTime(&st);
    _snprintf(args, sizeof(args) - 1, "\"%04d-%02d-%02d\",\"%04d-%02d-%02d\"", st.wYear, st.wMonth, st.wDay, st.wYear, st.wMonth, st.wDay);
    args[sizeof(args) - 1] = 0;
    local = cr_local_ms();
    v = tailmon_call("calList", args, CR_SLOT, why, (int)sizeof(why));
    tmp = v ? (CalFire *)malloc(sizeof(CalFire) * CR_MAX) : NULL;
    n = tmp ? cr_parse(v, tmp, CR_MAX, &srv) : -1;
    free(v);
    if (n < 0) { free(tmp); g_next = GetTickCount() + CR_RETRY_MS; return; }
    EnterCriticalSection(&g_cs);
    memcpy(g_fires, tmp, sizeof(CalFire) * (size_t)n);
    g_nfires = n;
    g_have = TRUE;
    g_off = srv > 0 ? srv - local : 0;
    LeaveCriticalSection(&g_cs);
    free(tmp);
    g_next = GetTickCount() + CR_POLL_MS;
}

// ---------------------------------------------------------------------------
// The UI side

// Every 3 s (notes_on_timer). can_show: she is here, the 메모 module is on, no other card, no bubble, no panel.
void calrem_on_timer(BOOL can_show)
{
    CalFire pick;
    CalFire *copy;
    int n, i;
    long long now;
    SecretaryCard c;
    WCHAR title[CR_TITLE];
    if (!g_cs_on) return;
    if (g_card_on) {   // our card is up: gone once dismissed or closed by its time
        if (!secretary_note_shown()) g_card_on = FALSE;
        return;
    }
    if (!can_show || !g_cfg.module_note || !g_cfg.module_note_cal || alarm_ringing()) return;
    if (!g_loaded) cr_load();
    copy = (CalFire *)malloc(sizeof(CalFire) * CR_MAX);
    if (!copy) return;
    EnterCriticalSection(&g_cs);
    n = g_have ? g_nfires : 0;
    memcpy(copy, g_fires, sizeof(CalFire) * (size_t)n);
    now = cr_local_ms() + g_off;
    LeaveCriticalSection(&g_cs);
    i = cr_pick(copy, n, now);
    if (i < 0) { free(copy); return; }
    pick = copy[i];
    free(copy);
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_EVENT;
    if (pick.start - now <= 0) lstrcpynW(c.when, TX(T_PR_NOW), 24);
    else _snwprintf(c.when, 23, TX(T_PR_IN_MIN), (int)((pick.start - now + 59999) / 60000));
    c.when[23] = 0;
    if (MultiByteToWideChar(CP_UTF8, 0, pick.title, -1, title, CR_TITLE) <= 0) title[0] = 0;
    title[CR_TITLE - 1] = 0;
    lstrcpynW(c.title, title, 128);
    if (pick.t[0]) MultiByteToWideChar(CP_UTF8, 0, pick.t, -1, c.sub, 64);
    else lstrcpynW(c.sub, TX(T_CAL_ALLDAY), 64);
    c.sub[63] = 0;
    lstrcpynW(c.button, TX(T_AW_DL_OPEN), 16);
    secretary_card_show(&c);
    cr_mark(&pick);   // shown (or refused for another card: it is not asked again, the one-card rule covers the rest)
    calrem_card_mark(pick.title, pick.start);
    lstrcpynA(g_card_day, pick.day, (int)sizeof(g_card_day));
    g_card_on = secretary_note_shown();
}

// The card's button (secretary.c): the 메모 panel on the 달력 tab at the event's day.
void calrem_card_click(int which)
{
    char day[11];
    g_card_on = FALSE;
    if (which != 0) return;
    lstrcpynA(day, g_card_day, (int)sizeof(day));
    if (day[0]) notes_open_day(day);
}

// [modules] note or note_cal switched off: the card goes.
void calrem_config_changed(void)
{
    if (!g_cs_on) return;
    if (g_card_on && (!g_cfg.module_note || !g_cfg.module_note_cal)) {
        if (secretary_note_shown()) secretary_note_hide();
        g_card_on = FALSE;
    }
}
