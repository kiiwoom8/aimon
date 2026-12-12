// aimon_cal.c - the 달력 tab of the notes panel on the PC (docs/SERVER.md "달력"; the phone's CalView, the web page's 달력).
//
//  One child window of the notes panel (class AimonCalPane) that covers the panel's body while the 달력 tab is on: a Sunday-first month
//  grid (dots for the day's events), the selected day's list (timed to-dos of the 할 일 list among them), a one-line add (calParse,
//  then calAdd), a row editor under the row, delete with 되돌리기 (and 이 날만 / 모두 for a repeat), and the sync row (Aimon only /
//  Google Calendar). Drawn like the panel itself (GDI+ in the bubble's palette); no dialog, no field focused on its own.
//
//  Threads: the UI thread owns every decision and the window; one worker (tailmon_call slot 6, which the quit aborts) does the calls.
//  A change is drawn at once from an overlay (an added row, an edited row, a deleted row hidden) and sent in the background with ONE
//  request id (a retry of the same call reuses it); the answer, and the list read after it, replace the overlay. A refusal or a lost
//  connection takes the change back and puts the typed text back. Unlike the notes, nothing is queued offline: the calendar needs the
//  connection (the server alone decides repeats, Google and the limits).
#include "common.h"
#include "aimon_theme.h"
#include "aimon_text.h"
#include "aimon_notes_core.h"
#include "aimon_cal.h"

#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include "aimon_draw.h"
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define CAL_SLOT      6                       // tailmon_presence.c TP_PARCEL_SLOTS (5 is aimon_alarm.c's)
#define CAL_Q         16
#define CAL_MAXITEMS  480
#define CAL_TODOS     60
#define CAL_TITLE     200
#define CAL_NOTE      2000
#define CAL_UNDO_MS   6000
#define CAL_POLL_MS   60000
#define CAL_CLASS     L"AimonCalPane"
#define WM_CAL_RES    (WM_APP + 1)            // the worker to the pane: an answer is waiting

enum { K_LIST = 1, K_PARSE, K_ADD, K_SET, K_DEL, K_SYNC, K_STATE, K_CONNECT };
enum { RS_OK = 1, RS_REFUSED, RS_NET };

typedef struct { int kind; char fn[12]; char req[48]; char *args; int tag; } Call;
typedef struct { int kind; char req[48]; int tag, status, listno; WCHAR words[200]; char *answer; } Res;

// ---------------------------------------------------------------------------
// The worker

static CRITICAL_SECTION g_cs;
static HANDLE g_ev, g_thread;
static volatile LONG g_inited, g_stop, g_open_cal, g_list_want, g_listno;
static HWND volatile g_post;                  // the pane: the worker posts WM_CAL_RES to it
static Call g_q[CAL_Q];
static int g_nq;
static Res g_res[CAL_Q];
static int g_nres;
static char g_from[11], g_to[11];             // the range the worker lists (under g_cs)
static int g_range_id;

static char *w2u_dup(const WCHAR *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = n > 0 ? (char *)malloc((size_t)n + 1) : NULL;
    if (!s) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) <= 0) s[0] = 0;
    s[n] = 0;
    return s;
}

// UTF-8 -> UTF-16 into cch units (a longer text keeps its start; half an emoji goes).
static void u2w(const char *s, WCHAR *out, int cch)
{
    int n;
    out[0] = 0;
    if (!s || cch < 2) return;
    n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cch);
    if (n <= 0) {
        n = MultiByteToWideChar(CP_UTF8, 0, s, cch - 1, out, cch - 1);   // too long: its start
        if (n <= 0) { out[0] = 0; return; }
        out[n] = 0;
        if (n > 1 && out[n - 1] >= 0xD800 && out[n - 1] <= 0xDBFF) out[n - 1] = 0;
    }
    out[cch - 1] = 0;
}

static void put_ll(AimonBuf *b, long long v)
{
    char num[24];
    int n = 0;
    unsigned long long u;
    if (v < 0) { aimon_buf_str(b, "-"); v = -v; }
    u = (unsigned long long)v;
    do { num[n++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u && n < 23);
    while (n > 0) { char c[2] = {num[--n], 0}; aimon_buf_str(b, c); }
}

static DWORD g_req_n;
// One request id per user action: 8-64 chars of A-Za-z0-9_- (the server's rule), as the notes make theirs.
static void make_req(char *out, size_t cch)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    snprintf(out, cch, "cl%08lx%08lx%04lx%04lx", (unsigned long)GetTickCount(), (unsigned long)q.LowPart,
             (unsigned long)(++g_req_n & 0xffff), (unsigned long)(GetCurrentProcessId() & 0xffff));
}

// A new event's id as the server writes them (e + 8 hex): the optimistic row has its real id, so it can be edited at once.
static void new_event_id(char *out, size_t cch)
{
    typedef BOOLEAN (WINAPI *GenRandomFn)(PVOID, ULONG);
    static GenRandomFn gen;
    static BOOL looked;
    unsigned long v = 0;
    if (!looked) {
        HMODULE adv = GetModuleHandleW(L"advapi32.dll");
        FARPROC p = adv ? GetProcAddress(adv, "SystemFunction036") : NULL;
        looked = TRUE;
        CopyMemory(&gen, &p, sizeof(gen));
    }
    if (!gen || !gen(&v, sizeof(v))) {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        v = (unsigned long)q.LowPart * 2654435761u ^ (unsigned long)GetTickCount() * 40503u ^ (unsigned long)(++g_req_n) << 20;
    }
    snprintf(out, cch, "e%08lx", v & 0xffffffffUL);
}

static void res_free(Res *r) { free(r->answer); r->answer = NULL; }

static void post_res(const Res *r)
{
    HWND post = g_post;
    BOOL kept = FALSE;
    EnterCriticalSection(&g_cs);
    if (post) {
        if (g_nres == CAL_Q) { res_free(&g_res[0]); memmove(g_res, g_res + 1, sizeof(Res) * (CAL_Q - 1)); --g_nres; }
        g_res[g_nres++] = *r;
        kept = TRUE;
    }
    LeaveCriticalSection(&g_cs);
    if (kept) PostMessageW(post, WM_CAL_RES, 0, 0);
    else free(r->answer);
}

static BOOL queue_call(int kind, const char *fn, const char *req, char *args, int tag)
{
    BOOL ok;
    if (!g_inited) { free(args); return FALSE; }
    EnterCriticalSection(&g_cs);
    ok = g_nq < CAL_Q;
    if (ok) {
        Call *c = &g_q[g_nq++];
        ZeroMemory(c, sizeof(*c));
        c->kind = kind;
        lstrcpynA(c->fn, fn ? fn : "", (int)sizeof(c->fn));
        lstrcpynA(c->req, req ? req : "", (int)sizeof(c->req));
        c->args = args;
        c->tag = tag;
    }
    LeaveCriticalSection(&g_cs);
    if (!ok) free(args);
    else SetEvent(g_ev);
    return ok;
}

// What the answer of a failed call says: the server's own words after "invalid_argument: " / "busy: ", else none.
static BOOL refusal(const char *why, WCHAR *words)
{
    const char *p;
    words[0] = 0;
    if (!strstr(why, "invalid_argument") && !strstr(why, "busy:") && !strstr(why, "not_found") && !strstr(why, "unknown")) return FALSE;
    if ((p = strstr(why, "invalid_argument: ")) != NULL) u2w(p + 18, words, 200);
    else if ((p = strstr(why, "busy: ")) != NULL) u2w(p + 6, words, 200);
    return TRUE;
}

static BOOL stopping_now(void) { return g_stop != 0; }

static void run_call(Call *c)
{
    Res r;
    char why[256], *v = NULL;
    int attempt;

    ZeroMemory(&r, sizeof(r));
    r.kind = c->kind;
    lstrcpynA(r.req, c->req, (int)sizeof(r.req));
    r.tag = c->tag;
    why[0] = 0;
    for (attempt = 0; attempt < 2 && !v; ++attempt) {
        if (!aimon_signed_in()) { lstrcpynA(why, "no key", (int)sizeof(why)); break; }
        if (c->kind == K_STATE) v = tailmon_agenda_call("/agenda/state", "", why, (int)sizeof(why));
        else if (c->kind == K_CONNECT) v = tailmon_agenda_call("/agenda/connect", ",\"write\":true", why, (int)sizeof(why));
        else v = tailmon_call(c->fn, c->args, CAL_SLOT, why, (int)sizeof(why));
        if (v || stopping_now() || refusal(why, r.words)) break;
        if (attempt == 0) WaitForSingleObject(g_ev, 1500);   // the same request id goes again (a retried one is never done twice)
        if (stopping_now()) break;
    }
    if (v) {
        r.status = RS_OK;
        r.answer = v;
    } else {
        r.status = refusal(why, r.words) ? RS_REFUSED : RS_NET;
    }
    r.listno = g_listno;
    free(c->args);
    c->args = NULL;
    post_res(&r);
    if (c->kind != K_LIST && c->kind != K_PARSE && c->kind != K_STATE && c->kind != K_CONNECT) InterlockedExchange(&g_list_want, 1);   // read what the server holds now
}

static void do_list(void)
{
    char from[11], to[11], why[256], *v;
    int id;
    AimonBuf a = {0};
    Res r;

    EnterCriticalSection(&g_cs);
    lstrcpynA(from, g_from, (int)sizeof(from));
    lstrcpynA(to, g_to, (int)sizeof(to));
    id = g_range_id;
    LeaveCriticalSection(&g_cs);
    if (!from[0]) return;
    InterlockedExchange(&g_list_want, 0);
    aimon_buf_json(&a, from);
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, to);
    ZeroMemory(&r, sizeof(r));
    r.kind = K_LIST;
    r.tag = id;
    r.listno = (int)InterlockedIncrement(&g_listno);
    v = a.failed ? NULL : tailmon_call("calList", a.p, CAL_SLOT, why, (int)sizeof(why));
    free(a.p);
    if (v) { r.status = RS_OK; r.answer = v; }
    else r.status = refusal(why, r.words) ? RS_REFUSED : RS_NET;
    post_res(&r);
}

static DWORD WINAPI cal_worker(LPVOID param)
{
    DWORD next_list = 0;
    (void)param;
    while (!g_stop) {
        Call c;
        BOOL have;
        DWORD now;

        ZeroMemory(&c, sizeof(c));

        WaitForSingleObject(g_ev, 1000);
        if (g_stop) break;
        for (;;) {
            have = FALSE;
            EnterCriticalSection(&g_cs);
            if (g_nq > 0) { c = g_q[0]; memmove(g_q, g_q + 1, sizeof(Call) * (size_t)(g_nq - 1)); --g_nq; have = TRUE; }
            LeaveCriticalSection(&g_cs);
            if (!have || g_stop) break;
            run_call(&c);
        }
        if (have) { free(c.args); }   // stopped with a call in hand
        if (g_stop) break;
        now = GetTickCount();
        if (g_open_cal && aimon_signed_in() && (g_list_want || (long)(now - next_list) >= 0)) {
            do_list();
            next_list = GetTickCount() + CAL_POLL_MS;
        }
    }
    return 0;
}

static void worker_start(void)
{
    if (g_inited) return;
    InitializeCriticalSection(&g_cs);
    g_stop = 0;
    g_nq = g_nres = 0;
    g_listno = 0;
    g_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_inited = TRUE;
    if (g_ev) g_thread = CreateThread(NULL, 0, cal_worker, NULL, 0, NULL);
}

void cal_wake(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_list_want, 1);
    if (g_ev) SetEvent(g_ev);
}

void cal_stop_begin(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_stop, 1);
    if (g_ev) SetEvent(g_ev);
}

int cal_stop(DWORD until)
{
    HANDLE *threads[1] = { &g_thread };
    static const WCHAR *const names[1] = { L"calendar" };
    int stuck, i;
    if (!g_inited) return 0;
    cal_stop_begin();
    stuck = join_threads(threads, names, 1, until, L"calendar");
    if (!stuck) {
        for (i = 0; i < g_nq; ++i) free(g_q[i].args);
        for (i = 0; i < g_nres; ++i) res_free(&g_res[i]);
        g_nq = g_nres = 0;
        if (g_ev) { CloseHandle(g_ev); g_ev = NULL; }
        DeleteCriticalSection(&g_cs);
    }
    g_inited = FALSE;
    return stuck;
}

// The Windows zone -> the IANA name the server wants (alarmTz_ takes only "Area/Place"); "" = not known (the server keeps the zone
// the first device named, else Korea's).
static void zone_name(char *out, size_t cch)
{
    typedef struct { LONG Bias; WCHAR StandardName[32]; SYSTEMTIME StandardDate; LONG StandardBias; WCHAR DaylightName[32]; SYSTEMTIME DaylightDate;
                     LONG DaylightBias; WCHAR TimeZoneKeyName[128]; BOOLEAN DynamicDaylightTimeDisabled; } Dtzi;
    typedef DWORD (WINAPI *GetFn)(Dtzi *);
    static const struct { const WCHAR *win; const char *iana; } map[] = {
        {L"Korea Standard Time", "Asia/Seoul"}, {L"Tokyo Standard Time", "Asia/Tokyo"}, {L"China Standard Time", "Asia/Shanghai"},
        {L"Taipei Standard Time", "Asia/Taipei"}, {L"Singapore Standard Time", "Asia/Singapore"}, {L"India Standard Time", "Asia/Kolkata"},
        {L"SE Asia Standard Time", "Asia/Bangkok"}, {L"Pakistan Standard Time", "Asia/Karachi"}, {L"Arab Standard Time", "Asia/Riyadh"},
        {L"Arabian Standard Time", "Asia/Dubai"}, {L"Israel Standard Time", "Asia/Jerusalem"}, {L"Turkey Standard Time", "Europe/Istanbul"},
        {L"Russian Standard Time", "Europe/Moscow"}, {L"GMT Standard Time", "Europe/London"}, {L"W. Europe Standard Time", "Europe/Berlin"},
        {L"Romance Standard Time", "Europe/Paris"}, {L"Central Europe Standard Time", "Europe/Budapest"},
        {L"Central European Standard Time", "Europe/Warsaw"}, {L"GTB Standard Time", "Europe/Bucharest"}, {L"FLE Standard Time", "Europe/Kiev"},
        {L"Egypt Standard Time", "Africa/Cairo"}, {L"South Africa Standard Time", "Africa/Johannesburg"}, {L"W. Central Africa Standard Time", "Africa/Lagos"},
        {L"Pacific Standard Time", "America/Los_Angeles"}, {L"Mountain Standard Time", "America/Denver"}, {L"US Mountain Standard Time", "America/Phoenix"},
        {L"Central Standard Time", "America/Chicago"}, {L"Eastern Standard Time", "America/New_York"}, {L"Atlantic Standard Time", "America/Halifax"},
        {L"Alaskan Standard Time", "America/Anchorage"}, {L"Hawaiian Standard Time", "Pacific/Honolulu"}, {L"Canada Central Standard Time", "America/Regina"},
        {L"E. South America Standard Time", "America/Sao_Paulo"}, {L"AUS Eastern Standard Time", "Australia/Sydney"},
        {L"E. Australia Standard Time", "Australia/Brisbane"}, {L"W. Australia Standard Time", "Australia/Perth"},
        {L"New Zealand Standard Time", "Pacific/Auckland"}
    };
    static GetFn fn;
    static BOOL looked;
    Dtzi z;
    size_t i;
    out[0] = 0;
    if (!looked) {
        HMODULE k = GetModuleHandleW(L"kernel32.dll");
        FARPROC p = k ? GetProcAddress(k, "GetDynamicTimeZoneInformation") : NULL;
        looked = TRUE;
        CopyMemory(&fn, &p, sizeof(fn));
    }
    if (!fn) return;
    ZeroMemory(&z, sizeof(z));
    fn(&z);
    for (i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
        if (lstrcmpiW(z.TimeZoneKeyName, map[i].win) == 0) { lstrcpynA(out, map[i].iana, (int)cch); return; }
}

// ---------------------------------------------------------------------------
// The model (UI thread only from here on)

typedef struct {
    char id[16];
    WCHAR title[CAL_TITLE + 8];
    WCHAR *note;                          // malloc'd for a server item and an overlay's; a view copy only points at it
    long long dayn, endn, untiln, basen;  // days since 1970-01-01 (0: none); basen: the first day of a repeat
    int minute, mins, color, rem, rep;    // minute -1: all day; rep 0 none, 1 day, 2 week, 3 month, 4 year
    BOOL ro, first, pending, todo, nn, gid;   // gid: the event is on Google too (the server's list says so); nn: the list left the note out; an edit sends the note only when it changed
    int seq;
} CItem;

enum { OV_ADD = 1, OV_SET, OV_DEL };
enum { OVS_PARSE = 1, OVS_SEND, OVS_HOLD, OVS_DONE };
typedef struct {
    int op, state, after;                 // after: the list number that was started once the call had been answered
    char req[48];
    CItem it;                             // ADD: the row; SET: the edited event (its note owned here); DEL: it.id, it.dayn
    long long delta, only;                // SET: the days the day moved; DEL: the one day of a repeat (0: all of it)
    DWORD at;
    WCHAR *typed;                         // ADD: what was typed (it comes back when the add fails)
} Ov;
#define OV_MAX 12

static const char *const REP_NAME[5] = {"", "day", "week", "month", "year"};
static const int REM_VAL[7] = {-1, 0, 5, 10, 30, 60, 1440};
static const int LEN_VAL[6] = {15, 30, 60, 90, 120, 0};
static const int SWATCH[6] = {0, 11, 6, 10, 9, 3};
// Google's colorId -> colour (the web page's CL_COLORS); 0 is the panel's accent
static const unsigned int COLOR_ARGB[12] = {0, 0xff7986cb, 0xff33b679, 0xff8e24aa, 0xffe67c73, 0xfff6bf26, 0xfff4511e, 0xff039be5, 0xff616161,
                                            0xff3f51b5, 0xff0b8043, 0xffd50000};

static HWND g_pane, g_parent;
static CalHost g_host;
static SecretaryPalette P;
static UINT g_dpi = 96;
static double g_tsc = 1.0;
static long long g_sel, g_today;
static int g_ym;                          // the month on show: y * 12 + m - 1
static CItem *g_items;                    // the server's rows of the visible weeks
static int g_nitems;
static CItem g_todo[CAL_TODOS];
static int g_ntodo;
static CItem g_view[CAL_MAXITEMS + CAL_TODOS + OV_MAX + 4];   // items + overlay + to-dos, sorted: what is drawn
static int g_nview;
static BOOL g_loaded, g_net_bad;
static char g_tz_pc[48];
static char g_tz_srv[48];
static Ov g_ov[OV_MAX];
static int g_nov;
static int g_range_cur;                   // the range id of the list the UI wants
static int g_seqn;
static WCHAR g_msg[200];                  // a refusal or "no connection" (in the bad colour) ...
static WCHAR g_und[160];                  // ... or what the one-line add understood (muted)
// sync
static char g_gmode[8], g_gstate[10];
static long long g_glast, g_gnow, g_gnow_tick;
static int g_gpending;
static int g_consent, g_consent_tries;    // 1: waiting for the browser's consent (polling /agenda/state)
static DWORD g_kept_at;                   // 구글 일정은 그대로 두었어요: shown for a while after choosing Aimon only
static char g_sync_req[48];
static double g_sw;                       // the switch's thumb: 0 Aimon only .. 1 Google (it slides)
static DWORD g_tap_at;                    // the last tap on the status line (sync now): taps within 10 s are ignored
static WCHAR g_syncn[96];                 // 일정 n개를 구글 캘린더와 동기화해요: the status line for a while after switching on
static DWORD g_syncn_at;
static BOOL g_want_n;                     // switched on: the first sync that is in names the count
static BOOL g_anim;                       // timer 4 (the thumb, the pulse) is running

static long long day_from_civil(int y, int m, int d) { return nc_days_from_civil(y, m, d); }

static long long day_of(const char *s)
{
    int y, m, d;
    if (!s || strlen(s) != 10 || s[4] != '-' || s[7] != '-') return 0;
    y = atoi(s);
    m = atoi(s + 5);
    d = atoi(s + 8);
    if (y < 1970 || y > 2200 || m < 1 || m > 12 || d < 1 || d > nc_month_len(y, m)) return 0;
    return day_from_civil(y, m, d);
}

static void key_of(long long day, char *out)   // out[11]
{
    int y, m, d;
    nc_civil(day, &y, &m, &d);
    snprintf(out, 11, "%04d-%02d-%02d", y, m, d);
}

static int minute_of(const char *t)
{
    if (!t || strlen(t) != 5 || t[2] != ':') return -1;
    return atoi(t) * 60 + atoi(t + 3);
}

static int ym_of(long long day)
{
    int y, m, d;
    nc_civil(day, &y, &m, &d);
    return y * 12 + m - 1;
}

static long long ym_first(int ym) { return day_from_civil(ym / 12, ym % 12 + 1, 1); }

static long long grid_first(int ym)   // the Sunday on or before the 1st
{
    long long f = ym_first(ym);
    return f - nc_weekday(f);
}

static int grid_rows(int ym)
{
    long long f = ym_first(ym);
    int len = nc_month_len(ym / 12, ym % 12 + 1);
    return (nc_weekday(f) + len + 6) / 7;
}

static void item_free(CItem *it) { free(it->note); it->note = NULL; }

static BOOL jstr_a(const char *obj, const char *key, char *out, int cch)
{
    AimonBuf b = {0};
    const char *f = tailmon_jfind(obj, key);
    out[0] = 0;
    if (f && tailmon_jstr(f, &b) && b.p) lstrcpynA(out, b.p, cch);
    free(b.p);
    return out[0] != 0;
}

static BOOL jstr_w(const char *obj, const char *key, WCHAR *out, int cch)
{
    AimonBuf b = {0};
    const char *f = tailmon_jfind(obj, key);
    out[0] = 0;
    if (f && tailmon_jstr(f, &b) && b.p) u2w(b.p, out, cch);
    free(b.p);
    return out[0] != 0;
}

static BOOL jtrue(const char *obj, const char *key)
{
    const char *f = tailmon_jfind(obj, key);
    return f && (strncmp(f, "true", 4) == 0 || tailmon_jnum(f) > 0);
}

static int rep_of(const char *s)
{
    int i;
    for (i = 1; i < 5; ++i) if (strcmp(s, REP_NAME[i]) == 0) return i;
    return 0;
}

// One row of calList's `items` (an object at p) -> the item. FALSE: not usable.
static BOOL item_read(const char *p, CItem *it, const char *notes)
{
    char s[24];
    WCHAR *note;
    ZeroMemory(it, sizeof(*it));
    if (!jstr_a(p, "id", it->id, (int)sizeof(it->id))) return FALSE;
    jstr_w(p, "title", it->title, CAL_TITLE + 8);
    jstr_a(p, "day", s, (int)sizeof(s));
    it->dayn = day_of(s);
    if (!it->dayn) return FALSE;
    jstr_a(p, "t", s, (int)sizeof(s));
    it->minute = minute_of(s);
    it->mins = it->minute >= 0 ? (int)tailmon_jnum(tailmon_jfind(p, "mins")) : 0;
    jstr_a(p, "endDay", s, (int)sizeof(s));
    it->endn = day_of(s);
    if (it->endn <= it->dayn) it->endn = 0;
    jstr_a(p, "rep", s, (int)sizeof(s));
    it->rep = rep_of(s);
    jstr_a(p, "until", s, (int)sizeof(s));
    it->untiln = day_of(s);
    jstr_a(p, "base", s, (int)sizeof(s));
    it->basen = day_of(s);
    if (!it->basen) it->basen = it->dayn;
    it->color = (int)tailmon_jnum(tailmon_jfind(p, "color"));
    if (it->color < 0 || it->color > 11) it->color = 0;
    it->rem = (int)tailmon_jnum(tailmon_jfind(p, "rem"));
    it->ro = jtrue(p, "ro");
    it->first = jtrue(p, "first");
    it->gid = tailmon_jnum(tailmon_jfind(p, "gid")) != 0;
    it->nn = jtrue(p, "nn");   // the answer left this note out (it was over the list's size): empty here, not "no note"
    note = (WCHAR *)calloc(CAL_NOTE + 8, sizeof(WCHAR));
    if (note) {   // the answer carries each note once, in its "notes" map by event id
        if (notes && *notes == '{' && jstr_w(notes, it->id, note, CAL_NOTE + 8)) it->note = note;
        else free(note);
    }
    return TRUE;
}

static void items_free(CItem *a, int n)
{
    int i;
    for (i = 0; i < n; ++i) item_free(&a[i]);
    free(a);
}

static int view_cmp(const void *a, const void *b)
{
    const CItem *x = (const CItem *)a, *y = (const CItem *)b;
    if (x->dayn != y->dayn) return x->dayn < y->dayn ? -1 : 1;
    if ((x->minute < 0) != (y->minute < 0)) return x->minute < 0 ? -1 : 1;
    if (x->minute != y->minute) return x->minute < y->minute ? -1 : 1;
    return x->seq - y->seq;
}

static BOOL ov_hides(const Ov *o, const CItem *it)
{
    return o->op == OV_DEL && strcmp(o->it.id, it->id) == 0 && (o->only == 0 || o->only == it->dayn);
}

// The rows drawn: the server's, with the overlay (a change not answered yet) applied, and the timed to-dos; by day, all-day first.
static void view_rebuild(void)
{
    int i, k, n = 0;
    for (i = 0; i < g_nitems && n < CAL_MAXITEMS; ++i) {
        CItem v = g_items[i];
        BOOL hide = FALSE;
        for (k = 0; k < g_nov; ++k) {
            const Ov *o = &g_ov[k];
            if (ov_hides(o, &v)) hide = TRUE;
            else if (o->op == OV_SET && strcmp(o->it.id, v.id) == 0) {
                v.dayn += o->delta;
                if (v.endn) v.endn += o->delta;
                v.basen += o->delta;
                lstrcpynW(v.title, o->it.title, CAL_TITLE + 8);
                v.note = o->it.note;
                v.minute = o->it.minute; v.mins = o->it.mins; v.color = o->it.color; v.rem = o->it.rem; v.rep = o->it.rep;
                v.untiln = o->it.untiln;
                v.pending = TRUE;
            }
        }
        if (hide) continue;
        v.seq = ++g_seqn;
        g_view[n++] = v;
    }
    for (k = 0; k < g_nov && n < CAL_MAXITEMS + OV_MAX; ++k) {
        const Ov *o = &g_ov[k];
        if (o->op != OV_ADD) continue;
        g_view[n] = o->it;
        g_view[n].pending = TRUE;
        g_view[n].seq = ++g_seqn;
        ++n;
    }
    for (i = 0; i < g_ntodo; ++i) {
        g_view[n] = g_todo[i];
        g_view[n].seq = ++g_seqn;
        ++n;
    }
    g_nview = n;
    qsort(g_view, (size_t)n, sizeof(CItem), view_cmp);
}

// The view's items on a day: a multi-day all-day event is on each of its days.
static int day_items(long long day, int *idx, int max)
{
    int i, n = 0;
    for (i = 0; i < g_nview && n < max; ++i) {
        const CItem *v = &g_view[i];
        if (v->dayn == day || (v->endn && day > v->dayn && day <= v->endn)) idx[n++] = i;
    }
    return n;
}

// The dots of a day: up to 3 colours; a to-do is hollow.
static int day_dots(long long day, unsigned int *col, BOOL *hollow)
{
    int i, n = 0;
    for (i = 0; i < g_nview && n < 3; ++i) {
        const CItem *v = &g_view[i];
        if (v->dayn == day || (v->endn && day > v->dayn && day <= v->endn)) {
            col[n] = v->todo ? 0 : COLOR_ARGB[v->color] ? COLOR_ARGB[v->color] : P.acc;
            hollow[n] = v->todo;
            ++n;
        }
    }
    return n;
}

static void set_msg(const WCHAR *text, BOOL bad)
{
    if (bad) { lstrcpynW(g_msg, text ? text : L"", 200); g_und[0] = 0; }
    else { lstrcpynW(g_und, text ? text : L"", 160); g_msg[0] = 0; }
    if (g_pane) InvalidateRect(g_pane, NULL, FALSE);
}

static void ov_free(Ov *o)
{
    item_free(&o->it);
    free(o->typed);
    o->typed = NULL;
}

static void ov_remove(int k)
{
    ov_free(&g_ov[k]);
    memmove(g_ov + k, g_ov + k + 1, sizeof(Ov) * (size_t)(g_nov - k - 1));
    --g_nov;
}

static int ov_find(const char *req)
{
    int k;
    for (k = 0; k < g_nov; ++k) if (strcmp(g_ov[k].req, req) == 0) return k;
    return -1;
}

static Ov *ov_new(int op, int state)
{
    Ov *o;
    if (g_nov >= OV_MAX) return NULL;
    o = &g_ov[g_nov++];
    ZeroMemory(o, sizeof(*o));
    o->op = op;
    o->state = state;
    o->at = GetTickCount();
    make_req(o->req, sizeof(o->req));
    return o;
}

// ---- the calls

static void request_range(void)
{
    long long first = grid_first(g_ym);
    EnterCriticalSection(&g_cs);
    key_of(first, g_from);
    key_of(first + 41, g_to);
    g_range_cur = ++g_range_id;
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_list_want, 1);
    if (g_ev) SetEvent(g_ev);
}

// calAdd's / calSet's `ev` or `patch` members of an item, as JSON text appended to b. only_diff: just what differs from `old`.
static void ev_json(AimonBuf *b, const CItem *it, const CItem *old, BOOL with_id)
{
    char key[11], *u;
    BOOL first = TRUE;
#define SEP() do { aimon_buf_str(b, first ? "" : ","); first = FALSE; } while (0)
    aimon_buf_str(b, "{");
    if (with_id) { SEP(); aimon_buf_str(b, "\"id\":"); aimon_buf_json(b, it->id); }
    if (!old || wcscmp(old->title, it->title) != 0) {
        u = w2u_dup(it->title);
        SEP(); aimon_buf_str(b, "\"title\":"); aimon_buf_json(b, u ? u : "");
        free(u);
    }
    if (!old || old->dayn != it->dayn) { key_of(it->basen ? it->basen + (it->dayn - (old ? old->dayn : it->basen)) : it->dayn, key);
        if (!old) key_of(it->dayn, key);
        SEP(); aimon_buf_str(b, "\"day\":"); aimon_buf_json(b, key); }
    if (!old || old->minute != it->minute) {
        char t[16];
        if (it->minute >= 0) snprintf(t, sizeof(t), "%02d:%02d", it->minute / 60, it->minute % 60); else t[0] = 0;
        SEP(); aimon_buf_str(b, "\"t\":"); aimon_buf_json(b, t);
    }
    if (it->minute >= 0 && (!old || old->mins != it->mins || old->minute != it->minute) && (old || it->mins > 0)) {
        SEP(); aimon_buf_str(b, "\"mins\":"); put_ll(b, it->mins);
    }
    if (!old || old->rep != it->rep) { SEP(); aimon_buf_str(b, "\"rep\":"); aimon_buf_json(b, REP_NAME[it->rep]); }
    if (!old || old->untiln != it->untiln) {
        if (it->untiln) key_of(it->untiln, key); else key[0] = 0;
        if (old || it->untiln) { SEP(); aimon_buf_str(b, "\"until\":"); aimon_buf_json(b, key); }
    }
    if (old && wcscmp(old->note ? old->note : L"", it->note ? it->note : L"") != 0) {
        u = w2u_dup(it->note ? it->note : L"");
        SEP(); aimon_buf_str(b, "\"note\":"); aimon_buf_json(b, u ? u : "");
        free(u);
    }
    if (!old || old->color != it->color) { SEP(); aimon_buf_str(b, "\"color\":"); put_ll(b, it->color); }
    if (old && old->rem != it->rem) { SEP(); aimon_buf_str(b, "\"rem\":"); put_ll(b, it->rem); }
    if (!old && g_tz_pc[0]) { SEP(); aimon_buf_str(b, "\"tz\":"); aimon_buf_json(b, g_tz_pc); }
    aimon_buf_str(b, "}");
#undef SEP
}

static void send_add(Ov *o)
{
    AimonBuf a = {0};
    aimon_buf_json(&a, o->req);
    aimon_buf_str(&a, ",");
    ev_json(&a, &o->it, NULL, TRUE);
    o->state = OVS_SEND;
    queue_call(K_ADD, "calAdd", o->req, a.failed ? NULL : a.p, 0);
    if (a.failed) free(a.p);
}

static void send_set(Ov *o, const CItem *old)
{
    AimonBuf a = {0};
    aimon_buf_json(&a, o->req);
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, o->it.id);
    aimon_buf_str(&a, ",");
    {   // the day: the series' first day moved by the same days (a repeat's occurrence is edited as the whole)
        CItem moved = o->it;
        CItem base = *old;
        moved.dayn = old->basen + o->delta;
        base.dayn = old->basen;
        ev_json(&a, &moved, &base, FALSE);
    }
    o->state = OVS_SEND;
    queue_call(K_SET, "calSet", o->req, a.failed ? NULL : a.p, 0);
    if (a.failed) free(a.p);
}

static void send_del(Ov *o)
{
    AimonBuf a = {0};
    char key[11];
    aimon_buf_json(&a, o->req);
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, o->it.id);
    if (o->only) {
        key_of(o->only, key);
        aimon_buf_str(&a, ",");
        aimon_buf_json(&a, key);
    }
    o->state = OVS_SEND;
    queue_call(K_DEL, "calDel", o->req, a.failed ? NULL : a.p, 0);
    if (a.failed) free(a.p);
}

// The delete waiting for its 되돌리기 goes now.
static void hold_flush(void)
{
    int k;
    for (k = 0; k < g_nov; ++k)
        if (g_ov[k].op == OV_DEL && g_ov[k].state == OVS_HOLD) send_del(&g_ov[k]);
    if (g_pane) KillTimer(g_pane, 2);
}

static BOOL hold_active(void)
{
    int k;
    for (k = 0; k < g_nov; ++k) if (g_ov[k].op == OV_DEL && g_ov[k].state == OVS_HOLD) return TRUE;
    return FALSE;
}

static void delete_begin(const CItem *it, long long only)
{
    Ov *o;
    hold_flush();
    o = ov_new(OV_DEL, OVS_HOLD);
    if (!o) { set_msg(TX(T_CAL_FAIL), TRUE); return; }
    lstrcpynA(o->it.id, it->id, (int)sizeof(o->it.id));
    o->only = only;
    o->it.dayn = it->dayn;
    SetTimer(g_pane, 2, CAL_UNDO_MS, NULL);
    view_rebuild();
}

static void delete_undo(void)
{
    int k;
    for (k = 0; k < g_nov; ++k)
        if (g_ov[k].op == OV_DEL && g_ov[k].state == OVS_HOLD) { ov_remove(k); break; }
    KillTimer(g_pane, 2);
    view_rebuild();
}

// ---- the one-line add

static void trim_w(WCHAR *s)
{
    size_t n = wcslen(s), a = 0;
    while (n > 0 && iswspace(s[n - 1])) s[--n] = 0;
    while (s[a] && iswspace(s[a])) ++a;
    if (a) memmove(s, s + a, (n - a + 1) * sizeof(WCHAR));
}

static void day_text(WCHAR *out, int cch, long long day)
{
    int y, m, d;
    WCHAR wd[2];
    const WCHAR *names = TX(T_NT_WEEKDAYS);
    nc_civil(day, &y, &m, &d);
    wd[0] = names[nc_weekday(day) % 7];
    wd[1] = 0;
    _snwprintf(out, (size_t)cch, TX(T_NT_DAY), m, d, wd);
    out[cch - 1] = 0;
}

static void clock_text(WCHAR *out, int minute) { _snwprintf(out, 8, L"%02d:%02d", minute / 60, minute % 60); out[7] = 0; }

static const WCHAR *rep_word(int rep)
{
    return rep == 1 ? TX(T_CAL_REP_DAY) : rep == 2 ? TX(T_CAL_REP_WEEK) : rep == 3 ? TX(T_CAL_REP_MONTH) : rep == 4 ? TX(T_CAL_REP_YEAR) : L"";
}

static HWND g_ed_add, g_ed_title, g_ed_time, g_ed_until, g_ed_note;

static void put_typed_back(const WCHAR *typed)
{
    if (!typed || !g_ed_add) return;
    if (GetWindowTextLengthW(g_ed_add) == 0) {
        SetWindowTextW(g_ed_add, typed);
        SendMessageW(g_ed_add, EM_SETSEL, 0x7fffffff, 0x7fffffff);
    }
}

static void add_submit(void)
{
    WCHAR *text = (WCHAR *)calloc(CAL_NOTE + 8, sizeof(WCHAR));
    char *u8 = NULL, base[11], title_line[1];
    AimonBuf a = {0};
    Ov *o;
    (void)title_line;
    if (!text) return;
    GetWindowTextW(g_ed_add, text, CAL_NOTE);
    trim_w(text);
    if (!text[0]) { free(text); return; }
    if (!aimon_signed_in()) { set_msg(TX(T_CAL_OFFLINE), TRUE); free(text); return; }
    o = ov_new(OV_ADD, OVS_PARSE);
    if (!o) { set_msg(TX(T_CAL_FAIL), TRUE); free(text); return; }
    new_event_id(o->it.id, sizeof(o->it.id));
    lstrcpynW(o->it.title, text, CAL_TITLE + 8);
    o->it.dayn = g_sel;
    o->it.basen = g_sel;
    o->it.minute = -1;
    o->it.rem = -1;
    o->it.pending = TRUE;
    o->typed = text;                       // kept until the add is answered
    SetWindowTextW(g_ed_add, L"");
    u8 = w2u_dup(text);
    key_of(g_sel, base);
    aimon_buf_json(&a, u8 ? u8 : "");
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, g_tz_pc);
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, base);
    free(u8);
    queue_call(K_PARSE, "calParse", o->req, a.failed ? NULL : a.p, 0);
    if (a.failed) free(a.p);
    set_msg(L"", FALSE);
    view_rebuild();
}

// ---- the sync row

static void sync_send(const char *mode)
{
    AimonBuf a = {0};
    make_req(g_sync_req, sizeof(g_sync_req));
    aimon_buf_json(&a, g_sync_req);
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, mode);
    aimon_buf_str(&a, ",");
    aimon_buf_json(&a, g_tz_pc);
    queue_call(K_SYNC, "calSync", g_sync_req, a.failed ? NULL : a.p, 0);
    if (a.failed) free(a.p);
}

static void consent_start(BOOL force_connect)
{
    if (!aimon_signed_in()) { set_msg(TX(T_CAL_OFFLINE), TRUE); return; }
    g_consent = 1;
    g_consent_tries = 0;
    if (force_connect) queue_call(K_CONNECT, "", "connect", NULL, 0);
    else queue_call(K_STATE, "", "state", NULL, 0);
    InvalidateRect(g_pane, NULL, FALSE);
}

static void consent_cancel(void)
{
    if (!g_consent) return;
    g_consent = 0;
    KillTimer(g_pane, 3);
    InvalidateRect(g_pane, NULL, FALSE);
}

static void sync_on_local(void)
{
    lstrcpynA(g_gmode, "google", (int)sizeof(g_gmode));
    lstrcpynA(g_gstate, "wait", (int)sizeof(g_gstate));
    g_want_n = TRUE;
    g_syncn_at = 0;
    g_kept_at = 0;
}

static void kept_undo(void)   // [되돌리기]: Google again, at once (the grant is still there)
{
    if (strcmp(g_gmode, "google") == 0) return;
    sync_send("google");
    sync_on_local();
    InvalidateRect(g_pane, NULL, FALSE);
}

static void sync_now(void)   // a tap on "synced ... ago" / the failure: a clean pull
{
    DWORD now = GetTickCount();
    if (strcmp(g_gmode, "google") != 0) return;
    if (g_tap_at && (long)(now - g_tap_at) < 10000) return;
    g_tap_at = now ? now : 1;
    sync_send("google");
    lstrcpynA(g_gstate, "wait", (int)sizeof(g_gstate));
    InvalidateRect(g_pane, NULL, FALSE);
}

static void choose_aimon(void)
{
    if (g_consent) consent_cancel();
    if (strcmp(g_gmode, "google") != 0) return;
    g_want_n = FALSE;
    g_syncn_at = 0;
    sync_send("aimon");
    g_kept_at = GetTickCount();
    if (!g_kept_at) g_kept_at = 1;
    lstrcpynA(g_gmode, "aimon", (int)sizeof(g_gmode));
    lstrcpynA(g_gstate, "off", (int)sizeof(g_gstate));
    InvalidateRect(g_pane, NULL, FALSE);
}

static void choose_google(void)
{
    if (strcmp(g_gmode, "google") == 0 || g_consent) return;
    consent_start(FALSE);
}

// ---- answers

static void on_list(const Res *r)
{
    const char *items, *notes, *p, *g;
    CItem *fresh;
    int n = 0, k;
    char s[24];
    long long now;

    if (r->status != RS_OK || !r->answer) {
        if (!g_net_bad) { g_net_bad = TRUE; InvalidateRect(g_pane, NULL, FALSE); }
        return;
    }
    g_net_bad = FALSE;
    for (k = g_nov - 1; k >= 0; --k)   // a change the list now holds (it was started after the change's answer) is no overlay any more
        if (g_ov[k].state == OVS_DONE && (g_ov[k].after < r->listno || (long)(GetTickCount() - g_ov[k].at) > 20000)) ov_remove(k);
    if (r->tag != g_range_cur) { view_rebuild(); return; }   // for a month no longer on show
    items = tailmon_jfind(r->answer, "items");
    if (!items || *items != '[') return;
    notes = tailmon_jfind(r->answer, "notes");
    fresh = (CItem *)calloc(CAL_MAXITEMS, sizeof(CItem));
    if (!fresh) return;
    for (p = items + 1; p;) {
        const char *next;
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t' || *p == ',') ++p;
        if (*p != '{' || n >= CAL_MAXITEMS) break;
        next = tailmon_jskip(p);
        if (!next) break;
        if (item_read(p, &fresh[n], notes)) ++n;
        p = next;
    }
    items_free(g_items, g_nitems);
    g_items = fresh;
    g_nitems = n;
    g_loaded = TRUE;
    if (jstr_a(r->answer, "tz", g_tz_srv, (int)sizeof(g_tz_srv))) {}
    now = tailmon_jnum(tailmon_jfind(r->answer, "now"));
    g = tailmon_jfind(r->answer, "g");
    if (g && *g == '{') {
        jstr_a(g, "mode", g_gmode, (int)sizeof(g_gmode));
        jstr_a(g, "state", g_gstate, (int)sizeof(g_gstate));
        g_glast = tailmon_jnum(tailmon_jfind(g, "last"));
        g_gpending = (int)tailmon_jnum(tailmon_jfind(g, "pending"));
    } else if (jstr_a(r->answer, "sync", s, (int)sizeof(s))) {
        lstrcpynA(g_gmode, s, (int)sizeof(g_gmode));
    }
    if (g_consent && strcmp(g_gmode, "google") == 0) { g_consent = 0; KillTimer(g_pane, 3); }
    if (g_want_n && strcmp(g_gmode, "google") == 0 && strcmp(g_gstate, "ok") == 0) {
        g_want_n = FALSE;
        if (g_nitems > 0) {
            _snwprintf(g_syncn, 96, TX(T_CAL_SYNCED_N), g_nitems);
            g_syncn[95] = 0;
            g_syncn_at = GetTickCount() | 1;
        }
    }
    if (now > 0) { g_gnow = now; g_gnow_tick = (long long)GetTickCount(); }
    view_rebuild();
}

static void on_result(Res *r)
{
    int k;
    switch (r->kind) {
    case K_LIST:
        on_list(r);
        break;
    case K_PARSE: {
        Ov *o;
        k = ov_find(r->req);
        if (k < 0) break;
        o = &g_ov[k];
        if (r->status == RS_NET) {   // nothing was added: the text comes back
            put_typed_back(o->typed);
            set_msg(TX(T_CAL_OFFLINE), TRUE);
            ov_remove(k);
            view_rebuild();
            break;
        }
        if (r->status == RS_OK && r->answer) {   // what was understood
            char s[24];
            WCHAR title[CAL_TITLE + 8], line[160], dt[40], tm[8];
            long long day;
            if (jstr_w(r->answer, "title", title, CAL_TITLE + 8)) lstrcpynW(o->it.title, title, CAL_TITLE + 8);
            jstr_a(r->answer, "day", s, (int)sizeof(s));
            day = day_of(s);
            if (day) { o->it.dayn = day; o->it.basen = day; }
            jstr_a(r->answer, "t", s, (int)sizeof(s));
            o->it.minute = minute_of(s);
            o->it.mins = o->it.minute >= 0 ? (int)tailmon_jnum(tailmon_jfind(r->answer, "mins")) : 0;
            o->it.rem = o->it.minute >= 0 ? 10 : -1;
            jstr_a(r->answer, "rep", s, (int)sizeof(s));
            o->it.rep = rep_of(s);
            day_text(dt, 40, o->it.dayn);
            tm[0] = 0;
            if (o->it.minute >= 0) clock_text(tm, o->it.minute);
            _snwprintf(line, 160, L"%ls%ls%ls%ls%ls%ls%ls", dt, tm[0] ? L" " : L"", tm, o->it.rep ? L" \x00b7 " : L"", rep_word(o->it.rep), L" \x00b7 ",
                       o->it.title);
            line[159] = 0;
            set_msg(line, FALSE);
        }
        // a line the parser does not read (invalid_argument) stays what it is: an all-day event on the selected day, the line its title
        send_add(o);
        view_rebuild();
        break;
    }
    case K_ADD: case K_SET: case K_DEL: {
        Ov *o;
        k = ov_find(r->req);
        if (k < 0) break;
        o = &g_ov[k];
        if (r->status == RS_OK) {
            o->state = OVS_DONE;
            o->after = r->listno;
            o->at = GetTickCount();
            free(o->typed);
            o->typed = NULL;
        } else {
            if (o->op == OV_ADD) put_typed_back(o->typed);
            set_msg(r->status == RS_REFUSED && r->words[0] ? r->words : r->status == RS_REFUSED ? TX(T_CAL_FAIL) : TX(T_CAL_OFFLINE), TRUE);
            ov_remove(k);
            if (r->status == RS_REFUSED) cal_wake();
        }
        view_rebuild();
        break;
    }
    case K_SYNC:
        if (r->status != RS_OK) set_msg(r->words[0] ? r->words : TX(T_CAL_FAIL), TRUE);
        else cal_wake();   // the list that follows brings the state
        break;
    case K_STATE: case K_CONNECT: {
        BOOL ok = r->status == RS_OK && r->answer && jtrue(r->answer, "ok");
        if (!g_consent) break;
        if (!ok) {
            if (g_consent == 1 || r->kind == K_CONNECT) { g_consent = 0; KillTimer(g_pane, 3); set_msg(TX(T_CAL_CONNECT_FAIL), TRUE); }
            break;   // while polling, one lost answer is only one more try
        }
        if (r->kind == K_STATE && jtrue(r->answer, "connected") && jtrue(r->answer, "write")) {   // the grant is there: switch on
            g_consent = 0;
            KillTimer(g_pane, 3);
            sync_send("google");
            sync_on_local();
        } else if (r->kind == K_STATE) {   // not connected (or without the write grant): the browser asks for it
            if (g_consent == 1) queue_call(K_CONNECT, "", "connect", NULL, 0);
        } else {   // connect: the address of Google's consent page
            char url[1024];
            WCHAR wurl[1024];
            jstr_a(r->answer, "url", url, (int)sizeof(url));
            if (strncmp(url, "https://", 8) == 0 && MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024) > 0) {
                ShellExecuteW(NULL, L"open", wurl, NULL, NULL, SW_SHOWNORMAL);
                g_consent = 2;
                g_consent_tries = 0;
                SetTimer(g_pane, 3, 3000, NULL);   // /agenda/state every 3 s until the grant is there
            } else {
                g_consent = 0;
                set_msg(TX(T_CAL_CONNECT_FAIL), TRUE);
            }
        }
        break;
    }
    default:
        break;
    }
    InvalidateRect(g_pane, NULL, FALSE);
}

static void drain_results(void)
{
    for (;;) {
        Res r;
        BOOL have = FALSE;
        EnterCriticalSection(&g_cs);
        if (g_nres > 0) { r = g_res[0]; memmove(g_res, g_res + 1, sizeof(Res) * (size_t)(g_nres - 1)); --g_nres; have = TRUE; }
        LeaveCriticalSection(&g_cs);
        if (!have) break;
        on_result(&r);
        res_free(&r);
    }
}

// ---------------------------------------------------------------------------
// Fonts, layout and drawing

#define S(v) MulDiv((v), (int)g_dpi, 96)
#define ST(v) ((int)(S(v) * g_tsc + 0.5))   // a text box: it grows with the text size (the panel's font scale), not the window
#define ROW_H() (S(10) + 2 * ST(20))      // a day-list row: two small lines (time / end) and the room around them
#define RGBA(c) RGB(((c) >> 16) & 255, ((c) >> 8) & 255, (c) & 255)

static GpFontFamily *gf_family, *gf_icon;
static GpFont *f_title, *f_row, *f_small, *f_small_b, *f_chip, *f_chip_b, *f_icon_s;
static GpStringFormat *sf_line, *sf_center, *sf_wrap;
static HDC g_mdc, g_bdc;
static HBITMAP g_mbmp, g_bbmp, g_bold;
static GpGraphics *g_mg;
static int g_bw, g_bh, g_lh;
static UINT g_font_dpi;
static double g_font_ts = -1;
static HBRUSH g_br_field;
static WNDPROC g_edit_old;
static BOOL g_class_ok;

static RECT R(int l, int t, int r, int b) { RECT x; x.left = l; x.top = t; x.right = r; x.bottom = b; return x; }
static BOOL in_rect(const RECT *r, int x, int y) { return x >= r->left && x < r->right && y >= r->top && y < r->bottom; }
static unsigned int fadec(unsigned int c, double k) { return ((unsigned int)((double)(c >> 24) * k + 0.5) << 24) | (c & 0xffffff); }

static void fonts_free(void)
{
    GpFont **all[] = {&f_title, &f_row, &f_small, &f_small_b, &f_chip, &f_chip_b, &f_icon_s};
    size_t i;
    for (i = 0; i < sizeof(all) / sizeof(all[0]); ++i) if (*all[i]) { GdipDeleteFont(*all[i]); *all[i] = NULL; }
    if (sf_line) GdipDeleteStringFormat(sf_line);
    if (sf_wrap) GdipDeleteStringFormat(sf_wrap);
    if (sf_center) GdipDeleteStringFormat(sf_center);
    if (gf_family) GdipDeleteFontFamily(gf_family);
    if (gf_icon) GdipDeleteFontFamily(gf_icon);
    sf_line = sf_wrap = sf_center = NULL;
    gf_family = gf_icon = NULL;
    g_font_dpi = 0;
    g_font_ts = -1;
}

static GpFont *mkfont(double size, int style)
{
    GpFont *f = NULL;
    GdipCreateFont(gf_family, (REAL)(size * g_tsc * (double)g_dpi / 96.0), style, UnitPixel, &f);
    return f;
}

static BOOL fonts_ensure(void)
{
    if (g_font_dpi == g_dpi && g_font_ts == g_tsc && f_small_b && g_mg) return TRUE;
    fonts_free();
    if (g_host.face[0] && GdipCreateFontFamilyFromName(g_host.face, NULL, &gf_family) == Ok) {}
    else if (GdipCreateFontFamilyFromName(L"Malgun Gothic", NULL, &gf_family) != Ok &&
             GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &gf_family) != Ok) return FALSE;
    f_title = mkfont(AT_FS_TITLE_S, FontStyleBold);
    f_row = mkfont(AT_FS_BODY, FontStyleRegular);
    f_small = mkfont(AT_FS_CAP, FontStyleRegular);
    f_small_b = mkfont(AT_FS_CAP, FontStyleBold);
    f_chip = mkfont(AT_FS_SM, FontStyleRegular);
    f_chip_b = mkfont(AT_FS_SM, FontStyleBold);
    if (!f_title || !f_row || !f_small || !f_small_b || !f_chip || !f_chip_b ||
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &sf_line) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsLineLimit, 0, &sf_wrap) != Ok ||
        GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &sf_center) != Ok) {
        fonts_free();
        return FALSE;
    }
    GdipSetStringFormatTrimming(sf_line, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatTrimming(sf_wrap, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatTrimming(sf_center, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatLineAlign(sf_line, StringAlignmentCenter);
    GdipSetStringFormatLineAlign(sf_center, StringAlignmentCenter);
    GdipSetStringFormatAlign(sf_center, StringAlignmentCenter);
    if (GdipCreateFontFamilyFromName(L"Segoe Fluent Icons", NULL, &gf_icon) != Ok &&
        GdipCreateFontFamilyFromName(L"Segoe MDL2 Assets", NULL, &gf_icon) != Ok)
        gf_icon = NULL;
    if (gf_icon) GdipCreateFont(gf_icon, (REAL)(12.0 * g_tsc * (double)g_dpi / 96.0), FontStyleRegular, UnitPixel, &f_icon_s);
    g_font_dpi = g_dpi;
    g_font_ts = g_tsc;
    if (!g_mdc) {
        HDC screen = GetDC(NULL);
        g_mdc = CreateCompatibleDC(screen);
        g_mbmp = CreateCompatibleBitmap(screen, 4, 4);
        ReleaseDC(NULL, screen);
        if (g_mdc && g_mbmp) SelectObject(g_mdc, g_mbmp);
    }
    if (g_mg) { GdipDeleteGraphics(g_mg); g_mg = NULL; }
    if (g_mdc) GdipCreateFromHDC(g_mdc, &g_mg);
    return g_mg != NULL;
}

static double text_w(GpFont *font, const WCHAR *text)
{
    RectF layout = {0, 0, 4000, 400}, box = {0, 0, 0, 0};
    GdipMeasureString(g_mg, text, -1, font, &layout, sf_center, &box, NULL, NULL);
    return box.Width;
}

static int text_h(GpFont *font, const WCHAR *text, int width)
{
    RectF layout = {0, 0, (REAL)width, 10000}, box = {0, 0, 0, 0};
    GdipMeasureString(g_mg, text, -1, font, &layout, sf_wrap, &box, NULL, NULL);
    return (int)(box.Height + 0.99);
}

static GpPen *pen_make(unsigned int col, double w)
{
    GpPen *pen = NULL;
    if (GdipCreatePen1(col, (REAL)w, UnitPixel, &pen) != Ok) return NULL;
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipSetPenLineJoin(pen, LineJoinRound);
    return pen;
}

static void circle(GpGraphics *g, GpSolidFill *br, double cx, double cy, double r, unsigned int col)
{
    GdipSetSolidFillColor(br, col);
    GdipFillEllipse(g, (GpBrush *)br, (REAL)(cx - r), (REAL)(cy - r), (REAL)(r * 2), (REAL)(r * 2));
}

static void ring(GpGraphics *g, double cx, double cy, double r, double w, unsigned int col)
{
    GpPen *pen = pen_make(col, w);
    if (!pen) return;
    GdipDrawEllipse(g, pen, (REAL)(cx - r), (REAL)(cy - r), (REAL)(r * 2), (REAL)(r * 2));
    GdipDeletePen(pen);
}

static void tickmark(GpGraphics *g, double cx, double cy, double r, double w, unsigned int col)
{
    GpPen *pen = pen_make(col, w);
    PointF p[3];
    if (!pen) return;
    p[0].X = (REAL)(cx - r * 0.5); p[0].Y = (REAL)(cy + r * 0.02);
    p[1].X = (REAL)(cx - r * 0.12); p[1].Y = (REAL)(cy + r * 0.4);
    p[2].X = (REAL)(cx + r * 0.5); p[2].Y = (REAL)(cy - r * 0.34);
    GdipDrawLines(g, pen, p, 3);
    GdipDeletePen(pen);
}

// A glyph of Segoe Fluent Icons / MDL2 centred in a box; without the font a drawn bin, chevron or cross.
static void glyph(GpGraphics *g, GpSolidFill *br, WCHAR ch, const RECT *r, unsigned int col)
{
    WCHAR s[2];
    double cx = (r->left + r->right) / 2.0, cy = (r->top + r->bottom) / 2.0, u = (double)S(1);
    GpPen *pen;
    if (f_icon_s) {
        s[0] = ch;
        s[1] = 0;
        aimon_draw_drawtext(g, br, f_icon_s, sf_center, s, r, col);
        return;
    }
    pen = pen_make(col, 1.6 * u);
    if (!pen) return;
    if (ch == 0xE74D) {
        GdipDrawLine(g, pen, (REAL)(cx - 6 * u), (REAL)(cy - 5 * u), (REAL)(cx + 6 * u), (REAL)(cy - 5 * u));
        GdipDrawLine(g, pen, (REAL)(cx - 4 * u), (REAL)(cy - 5 * u), (REAL)(cx - 3.5 * u), (REAL)(cy + 6 * u));
        GdipDrawLine(g, pen, (REAL)(cx + 4 * u), (REAL)(cy - 5 * u), (REAL)(cx + 3.5 * u), (REAL)(cy + 6 * u));
        GdipDrawLine(g, pen, (REAL)(cx - 3.5 * u), (REAL)(cy + 6 * u), (REAL)(cx + 3.5 * u), (REAL)(cy + 6 * u));
    } else {
        double d = ch == 0xE76B ? -1 : 1;   // a chevron: left or right
        GdipDrawLine(g, pen, (REAL)(cx - d * 2.5 * u), (REAL)(cy - 5 * u), (REAL)(cx + d * 2.5 * u), (REAL)cy);
        GdipDrawLine(g, pen, (REAL)(cx + d * 2.5 * u), (REAL)cy, (REAL)(cx - d * 2.5 * u), (REAL)(cy + 5 * u));
    }
    GdipDeletePen(pen);
}

static void month_title(WCHAR *out, int cch, int ym)
{
    if (text_lang() == 2) _snwprintf(out, (size_t)cch, L"%ls %d", nc_months_en[ym % 12], ym / 12);
    else _snwprintf(out, (size_t)cch, TX(T_NT_MONTH), ym / 12, ym % 12 + 1);
    out[cch - 1] = 0;
}

// ---- the regions: what the pointer and the click hints can reach

enum { H_NONE = 0, H_LABEL, H_PREV, H_NEXT, H_TODAY, H_DAY, H_ADDBOX, H_ROW, H_DEL, H_TICK, H_UNDO, H_CH_ONE, H_CH_ALL, H_CH_NO, H_SYNC_A, H_SYNC_G,
       H_RECON, H_E_DAYP, H_E_DAYN, H_E_LEN, H_E_REP, H_E_REM, H_E_COL, H_E_SAVE, H_E_CANCEL, H_E_DEL, H_THUMB, H_STATE, H_CANCEL, H_KEPT_UNDO };
typedef struct { RECT r; int k, a; BOOL lst, on, dis; WCHAR t[28]; } Reg;
#define MAXREG 220
static Reg g_reg[MAXREG];
static int g_nreg;
static struct {
    int W, H, cw, chh, rows, scroll_max, content_h;
    RECT title, grid, add, msg, list, bar, sync, seg, state, thumb, ed_box, e_title, e_time, e_until, e_note, day_head, empty, e_msg, e_why, e_g, dot;
    BOOL bar_on, empty_on, ed_timed, ed_rep, ed_ro;
} L;
static int g_scroll;
static BOOL g_scroll_edit;
static int g_edit_top;                    // the edited row's top in the list's content (where the list scrolls to when the editor opens)
static BOOL g_edit_on, g_choice_on;
static CItem g_ed, g_ed_old, g_choice;
static int g_hov_k = -1, g_hov_a, g_prs_k = -1, g_prs_a;
static BOOL g_thumb_drag, g_inside;
static int g_drag_y0, g_drag_s0;
static RECT g_last_rc[5];
static BOOL g_last_vis[5];

static Reg *reg_add(const RECT *r, int k, int a, BOOL lst)
{
    Reg *x;
    if (g_nreg >= MAXREG) return NULL;
    x = &g_reg[g_nreg++];
    x->r = *r;
    x->k = k;
    x->a = a;
    x->lst = lst;
    x->on = x->dis = FALSE;
    x->t[0] = 0;
    return x;
}

static Reg *reg_text(const RECT *r, int k, int a, BOOL lst, const WCHAR *t)
{
    Reg *x = reg_add(r, k, a, lst);
    if (x) lstrcpynW(x->t, t, 28);
    return x;
}

static RECT day_cell(int i)
{
    int c = i % 7, row = i / 7;
    return R(L.grid.left + c * L.cw, L.grid.top + row * L.chh, L.grid.left + (c + 1) * L.cw, L.grid.top + (row + 1) * L.chh);
}

static int chips_flow(int x0, int x1, int y, int k, int n, WCHAR t[][28], int sel, BOOL dis)
{
    int x = x0, h = S(28), i;
    for (i = 0; i < n; ++i) {
        int w = (int)text_w(f_chip, t[i]) + S(22);
        RECT r;
        Reg *g;
        if (x > x0 && x + w > x1) { x = x0; y += h + S(6); }
        r = R(x, y, x + w, y + h);
        g = reg_text(&r, k, i, TRUE, t[i]);
        if (g) { g->on = i == sel; g->dis = dis; }
        x += w + S(6);
    }
    return y + h;
}

static void label_add(int x, int y, int w, int h, int id)
{
    RECT r = R(x, y, x + w, y + h);
    reg_text(&r, H_LABEL, 0, TRUE, TX(id));
}

// The editor under the edited row: fills the field rectangles and the chips; *y is the row's bottom, then the editor's.
static void editor_layout(int *y)
{
    int pad = S(14), x0 = pad + S(10), lx = x0, fx = x0 + S(64), x1 = L.W - pad - S(10), yy = *y + S(6), i, fh = S(32);
    WCHAR t[8][28];
    BOOL ro = g_ed_old.ro;
    int sel;
    RECT r;
    L.ed_ro = ro;
    L.e_why = R(0, 0, 0, 0);
    if (ro) {
        int h = text_h(f_small, TX(T_CAL_RO_WHY), x1 - x0);
        L.e_why = R(x0, yy, x1, yy + h);
        yy += h + S(8);
    }
    L.e_g = R(0, 0, 0, 0);
    if (g_ed_old.gid && strcmp(g_gmode, "google") == 0) {
        L.e_g = R(x0, yy, x1, yy + S(20));
        yy += S(24);
    }
    label_add(lx, yy, fx - lx, fh, T_CAL_F_TITLE);
    L.e_title = R(fx, yy, x1, yy + fh);
    yy += fh + S(8);
    label_add(lx, yy, fx - lx, fh, T_CAL_F_DAY);
    r = R(fx, yy, fx + S(32), yy + fh);
    reg_add(&r, H_E_DAYP, 0, TRUE)->dis = ro;
    r = R(fx + S(34), yy, fx + S(34) + S(130), yy + fh);
    {
        Reg *g = reg_add(&r, H_LABEL, 1, TRUE);
        if (g) day_text(g->t, 28, g_ed.dayn);
    }
    r = R(fx + S(166), yy, fx + S(198), yy + fh);
    reg_add(&r, H_E_DAYN, 0, TRUE)->dis = ro;
    yy += fh + S(8);
    L.ed_timed = g_ed.minute >= 0;
    if (L.ed_timed) {
        label_add(lx, yy, fx - lx, fh, T_CAL_F_START);
        L.e_time = R(fx, yy, fx + S(84), yy + fh);
        yy += fh + S(8);
    } else {
        L.e_time = R(0, 0, 0, 0);
    }
    label_add(lx, yy + S(2), fx - lx, S(24), T_CAL_F_LEN);
    for (i = 0; i < 5; ++i) { _snwprintf(t[i], 28, TX(T_CAL_MIN), LEN_VAL[i]); t[i][27] = 0; }
    lstrcpynW(t[5], TX(T_CAL_ALLDAY), 28);
    sel = g_ed.minute < 0 ? 5 : -1;
    for (i = 0; i < 5 && sel < 0; ++i) if (g_ed.mins == LEN_VAL[i]) sel = i;
    yy = chips_flow(fx, x1, yy, H_E_LEN, 6, t, sel, ro) + S(8);
    label_add(lx, yy + S(2), fx - lx, S(24), T_CAL_REPEAT);
    lstrcpynW(t[0], TX(T_CAL_REP_NONE), 28);
    lstrcpynW(t[1], TX(T_CAL_REP_DAY), 28);
    lstrcpynW(t[2], TX(T_CAL_REP_WEEK), 28);
    lstrcpynW(t[3], TX(T_CAL_REP_MONTH), 28);
    lstrcpynW(t[4], TX(T_CAL_REP_YEAR), 28);
    yy = chips_flow(fx, x1, yy, H_E_REP, 5, t, g_ed.rep, ro) + S(8);
    L.ed_rep = g_ed.rep != 0;
    if (L.ed_rep) {
        label_add(lx, yy, fx - lx, fh, T_CAL_F_UNTIL);
        L.e_until = R(fx, yy, fx + S(120), yy + fh);
        yy += fh + S(8);
    } else {
        L.e_until = R(0, 0, 0, 0);
    }
    label_add(lx, yy + S(2), fx - lx, S(24), T_CAL_F_REM);
    lstrcpynW(t[0], TX(T_CAL_REP_NONE), 28);
    lstrcpynW(t[1], TX(T_CAL_REM_START), 28);
    for (i = 2; i < 6; ++i) { _snwprintf(t[i], 28, TX(T_CAL_REM_MIN), REM_VAL[i]); t[i][27] = 0; }
    lstrcpynW(t[6], TX(T_CAL_REM_DAY), 28);
    sel = -1;
    for (i = 0; i < 7; ++i) if (REM_VAL[i] == g_ed.rem) sel = i;
    yy = chips_flow(fx, x1, yy, H_E_REM, 7, t, sel, ro) + S(8);
    label_add(lx, yy, fx - lx, fh, T_CAL_F_NOTE);
    L.e_note = R(fx, yy, x1, yy + S(64));
    yy += S(72);
    label_add(lx, yy, fx - lx, S(28), T_CAL_F_COLOR);
    for (i = 0; i < 6; ++i) {
        Reg *g;
        r = R(fx + i * S(34), yy, fx + i * S(34) + S(28), yy + S(28));
        g = reg_add(&r, H_E_COL, i, TRUE);
        if (g) { g->on = g_ed.color == SWATCH[i]; g->dis = ro; }
    }
    yy += S(36);
    L.e_msg = R(0, 0, 0, 0);
    if (g_msg[0]) {
        L.e_msg = R(x0, yy, x1, yy + S(20));
        yy += S(24);
    }
    r = R(x0, yy, x0 + S(76), yy + S(34));
    reg_text(&r, H_E_DEL, 0, TRUE, TX(T_NT_DELETE));
    r = R(x1 - S(76), yy, x1, yy + S(34));
    if (ro) reg_text(&r, H_E_CANCEL, 0, TRUE, TX(T_NT_CANCEL));
    else {
        reg_text(&r, H_E_SAVE, 0, TRUE, TX(T_CAL_SAVE));
        r = R(x1 - S(76) * 2 - S(8), yy, x1 - S(76) - S(8), yy + S(34));
        reg_text(&r, H_E_CANCEL, 0, TRUE, TX(T_NT_CANCEL));
    }
    yy += S(42);
    L.ed_box = R(pad, *y, L.W - pad, yy);
    *y = yy + S(4);
}

// The status line under the switch: a dot, one sentence, and at most one button (or a tap = sync now).
typedef struct {
    const WCHAR *text;
    int dot;          // 0 grey, 1 green, 2 amber
    BOOL pulse;       // the dot breathes (connecting, first sync)
    int btn;          // 0, H_CANCEL, H_KEPT_UNDO or H_RECON
    BOOL tap;         // the whole line is "sync now"
} SyncUI;

static void sync_ui(SyncUI *u, WCHAR *buf, int cch)
{
    buf[0] = 0;
    ZeroMemory(u, sizeof(*u));
    u->text = buf;
    if (g_consent) { u->text = TX(T_CAL_CONSENT); u->pulse = TRUE; u->btn = H_CANCEL; return; }
    if (strcmp(g_gmode, "google") != 0) {
        if (g_kept_at && (long)(GetTickCount() - g_kept_at) < 8000) { u->text = TX(T_CAL_KEPT); u->btn = H_KEPT_UNDO; return; }
        u->text = TX(T_CAL_ST_OFF);
        return;
    }
    if (strcmp(g_gstate, "lapsed") == 0) { u->text = TX(T_CAL_ST_LAPSED); u->dot = 2; u->btn = H_RECON; return; }
    if (strcmp(g_gstate, "error") == 0) { u->text = TX(T_CAL_ST_ERROR); u->dot = 2; u->tap = TRUE; return; }
    if (strcmp(g_gstate, "ok") == 0) {
        long long now = g_gnow + ((long long)GetTickCount() - g_gnow_tick), m = g_glast > 0 && now > g_glast ? (now - g_glast) / 60000 : 0;
        u->dot = 1;
        u->tap = TRUE;
        if (g_syncn_at && (long)(GetTickCount() - g_syncn_at) < 8000) { u->text = g_syncn; return; }
        if (m <= 0) lstrcpynW(buf, TX(T_CAL_ST_NOW), cch);
        else _snwprintf(buf, (size_t)cch, TX(T_CAL_ST_OK), (int)m);
        buf[cch - 1] = 0;
        if (g_gpending > 0) {
            size_t n = wcslen(buf);
            _snwprintf(buf + n, (size_t)cch - n, L" \x00b7 ");
            n = wcslen(buf);
            _snwprintf(buf + n, (size_t)cch - n, TX(T_CAL_ST_PEND), g_gpending);
            buf[cch - 1] = 0;
        }
        return;
    }
    u->text = TX(T_CAL_ST_WAIT);   // "wait" and anything not known yet: the first sync
    u->pulse = TRUE;
}

static BOOL anim_wanted(void)
{
    WCHAR b[96];
    SyncUI u;
    double want = strcmp(g_gmode, "google") == 0 ? 1.0 : 0.0;
    sync_ui(&u, b, 96);
    return u.pulse || g_sw != want;
}

static BOOL layout_pass(void)
{
    int W = L.W, H = L.H, pad = S(14), y, i, n, idx[160], old_scroll = g_scroll, list_h, found = 0;
    int rows = grid_rows(g_ym);
    long long today = g_host.today ? g_host.today() : g_today;
    RECT r;
    WCHAR sbuf[96];
    SyncUI su;
    (void)today;
    g_nreg = 0;
    y = S(6);
    {   // the month: ‹ title › ... 오늘
        WCHAR t[48];
        int tw;
        month_title(t, 48, g_ym);
        tw = (int)text_w(f_title, t) + S(12);
        r = R(pad - S(6), y, pad - S(6) + S(34), y + S(36));
        reg_add(&r, H_PREV, 0, FALSE);
        L.title = R(r.right, y, r.right + tw, y + S(36));
        r = R(L.title.right, y, L.title.right + S(34), y + S(36));
        reg_add(&r, H_NEXT, 0, FALSE);
        r = R(W - pad - S(62), y + S(4), W - pad, y + S(32));
        reg_text(&r, H_TODAY, 0, FALSE, TX(T_CAL_TODAY));
    }
    y += S(40);
    // the sync row (bottom)
    L.sync = R(0, H - S(64), W, H);
    L.seg = R(pad, L.sync.top + S(4), W - pad, L.sync.top + S(32));
    {
        int mid = (L.seg.left + L.seg.right) / 2;
        BOOL gl = strcmp(g_gmode, "google") == 0;
        Reg *a, *b;
        r = R(L.seg.left, L.seg.top, mid, L.seg.bottom);
        a = reg_text(&r, H_SYNC_A, 0, FALSE, TX(T_CAL_SYNC_AIMON));
        r = R(mid, L.seg.top, L.seg.right, L.seg.bottom);
        b = reg_text(&r, H_SYNC_G, 0, FALSE, TX(T_CAL_SYNC_GOOGLE));
        if (a) a->on = !gl && !g_consent;
        if (b) b->on = gl || g_consent;
    }
    sync_ui(&su, sbuf, 96);
    {
        int top = L.seg.bottom + S(3), bot = H - S(3), right = W - pad;
        if (su.btn) {
            const WCHAR *bt = su.btn == H_CANCEL ? TX(T_NT_CANCEL) : su.btn == H_KEPT_UNDO ? TX(T_CAL_UNDO) : TX(T_CAL_RECONNECT);
            int bw = (int)text_w(f_chip, bt) + S(20) + (su.btn == H_RECON ? S(18) : 0), room = (W - 2 * pad) / 2;
            if (bw > room) bw = room;
            r = R(W - pad - bw, top, W - pad, bot);
            reg_text(&r, su.btn, 0, FALSE, bt);
            right = r.left - S(6);
        }
        L.dot = R(pad + S(2), (top + bot) / 2 - S(4), pad + S(10), (top + bot) / 2 + S(4));
        L.state = R(pad + S(16), top, right, bot);
        if (su.tap && L.state.right > L.state.left) reg_add(&L.state, H_STATE, 0, FALSE);
    }
    // the grid and the add field (not while a row is edited: its editor wants the room)
    if (!g_edit_on) {
        int fixed = y + S(24) + S(8) + S(40) + S(22) + S(64) + S(190), ch = (H - fixed) / rows;
        if (ch > S(38)) ch = S(38);
        if (ch < S(26)) ch = S(26);
        L.chh = ch;
        L.cw = (W - 2 * S(10)) / 7;
        L.grid = R(S(10), y + S(24), S(10) + 7 * L.cw, y + S(24) + rows * ch);
        for (i = 0; i < rows * 7; ++i) { r = day_cell(i); reg_add(&r, H_DAY, i, FALSE); }
        y = L.grid.bottom + S(8);
        L.add = R(pad, y, W - pad, y + S(40));
        reg_add(&L.add, H_ADDBOX, 0, FALSE);
        y += S(40);
        L.msg = R(pad, y + S(2), W - pad, y + S(20));
        y += S(22);
    } else {
        L.grid = L.add = L.msg = R(0, 0, 0, 0);
    }
    // the undo / the repeat's question
    L.bar_on = g_choice_on || hold_active();
    L.bar = R(pad, L.sync.top - S(50), W - pad, L.sync.top - S(6));
    if (L.bar_on) {
        if (g_choice_on) {
            int bw = S(74);
            r = R(L.bar.right - bw - S(4), L.bar.top + S(5), L.bar.right - S(4), L.bar.bottom - S(5));
            reg_text(&r, H_CH_NO, 0, FALSE, TX(T_NT_CANCEL));
            r = R(r.left - bw - S(4), r.top, r.left - S(4), r.bottom);
            reg_text(&r, H_CH_ALL, 0, FALSE, TX(T_CAL_DEL_ALL));
            r = R(r.left - bw - S(4), r.top, r.left - S(4), r.bottom);
            reg_text(&r, H_CH_ONE, 0, FALSE, TX(T_CAL_DEL_ONE));
        } else {
            r = R(L.bar.right - S(100), L.bar.top + S(5), L.bar.right - S(4), L.bar.bottom - S(5));
            reg_text(&r, H_UNDO, 0, FALSE, TX(T_NT_UNDO));
        }
    }
    L.list = R(0, y, W, L.bar_on ? L.bar.top - S(4) : L.sync.top);
    if (L.list.bottom < L.list.top + S(40)) L.list.bottom = L.list.top + S(40);
    list_h = L.list.bottom - L.list.top;

    // the day's list
    n = day_items(g_sel, idx, 160);
    y = L.list.top - g_scroll;
    L.day_head = R(pad, y, W - pad, y + S(30));
    y += S(32);
    L.empty_on = n == 0;
    L.empty = R(pad, y, W - pad, y + S(34));
    if (n == 0) y += S(40);
    g_edit_top = -1;
    for (i = 0; i < n; ++i) {
        const CItem *v = &g_view[idx[i]];
        RECT rr = R(pad, y, W - pad, y + ROW_H());
        reg_add(&rr, H_ROW, idx[i], TRUE);
        if (v->todo) {
            r = R(rr.right - S(40), rr.top + S(7), rr.right - S(4), rr.top + S(43));
            reg_add(&r, H_TICK, idx[i], TRUE);
        } else if (!v->pending) {
            r = R(rr.right - S(40), rr.top + S(7), rr.right - S(4), rr.top + S(43));
            reg_add(&r, H_DEL, idx[i], TRUE);
        }
        y += ROW_H();
        if (g_edit_on && !v->todo && strcmp(v->id, g_ed.id) == 0) {
            ++found;
            g_edit_top = rr.top - (L.list.top - g_scroll);
            editor_layout(&y);
        }
    }
    y += S(10);
    L.content_h = y + g_scroll - L.list.top;
    if (g_edit_on && !found) {   // the edited row is gone (deleted elsewhere, or the day changed): the editor closes
        g_edit_on = FALSE;
        return FALSE;
    }
    L.scroll_max = L.content_h > list_h ? L.content_h - list_h : 0;
    if (g_scroll_edit && g_edit_top >= 0) { g_scroll = g_edit_top - S(4); g_scroll_edit = FALSE; }
    if (g_scroll > L.scroll_max) g_scroll = L.scroll_max;
    if (g_scroll < 0) g_scroll = 0;
    L.thumb = R(0, 0, 0, 0);
    if (L.scroll_max > 0 && g_scroll == old_scroll) {
        int th = list_h * list_h / L.content_h, ty;
        if (th < S(24)) th = S(24);
        ty = L.list.top + (int)((long long)(list_h - th) * g_scroll / L.scroll_max);
        L.thumb = R(W - S(8), ty, W - S(3), ty + th);
        reg_add(&L.thumb, H_THUMB, 0, FALSE);
    }
    return g_scroll == old_scroll;
}

// A field's EDIT inside its drawn pill. want: shown at all; in_list: only while the pill is wholly inside the list's window.
static void place_fld(int slot, HWND w, const RECT *pill, BOOL multi, BOOL want, BOOL in_list)
{
    RECT e = g_last_rc[slot];
    BOOL vis = want;
    if (!w) return;
    if (want) {
        if (multi) e = R(pill->left + S(10), pill->top + S(6), pill->right - S(10), pill->bottom - S(6));
        else {
            int h = g_lh > 0 ? g_lh : S(20), top = pill->top + (pill->bottom - pill->top - h) / 2;
            e = R(pill->left + S(12), top, pill->right - S(12), top + h);
        }
        if (in_list && (pill->top < L.list.top || pill->bottom > L.list.bottom)) vis = FALSE;
    }
    if (vis == g_last_vis[slot] && (!vis || EqualRect(&e, &g_last_rc[slot]))) return;
    if (!vis && GetFocus() == w) SetFocus(g_pane);
    SetWindowPos(w, NULL, e.left, e.top, e.right - e.left, e.bottom - e.top, SWP_NOZORDER | SWP_NOACTIVATE | (vis ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    g_last_rc[slot] = e;
    g_last_vis[slot] = vis;
}

static void place_edits(void)
{
    place_fld(0, g_ed_add, &L.add, FALSE, !g_edit_on, FALSE);
    place_fld(1, g_ed_title, &L.e_title, FALSE, g_edit_on, TRUE);
    place_fld(2, g_ed_time, &L.e_time, FALSE, g_edit_on && L.ed_timed, TRUE);
    place_fld(3, g_ed_until, &L.e_until, FALSE, g_edit_on && L.ed_rep, TRUE);
    place_fld(4, g_ed_note, &L.e_note, TRUE, g_edit_on, TRUE);
}

static void layout(void)
{
    RECT cl;
    int pass;
    if (!g_pane || !fonts_ensure()) return;
    GetClientRect(g_pane, &cl);
    L.W = cl.right;
    L.H = cl.bottom;
    L.rows = grid_rows(g_ym);
    for (pass = 0; pass < 4; ++pass) if (layout_pass()) break;
    place_edits();
}

// ---- drawing

static void marks_text(WCHAR *out, int cch, const CItem *v)
{
    out[0] = 0;
    if (v->rep) { lstrcpynW(out, TX(T_CAL_REPEAT), cch); }
    if (v->ro) {
        if (out[0]) lstrcatW(out, L" \x00b7 ");
        lstrcatW(out, TX(T_CAL_RO));
    }
    if (v->todo) {
        if (out[0]) lstrcatW(out, L" \x00b7 ");
        lstrcatW(out, TX(T_CAL_TODO));
    }
}

static unsigned int item_col(const CItem *v) { return v->todo ? P.ink3 : COLOR_ARGB[v->color] ? COLOR_ARGB[v->color] : P.acc; }

static void draw_row(GpGraphics *g, GpSolidFill *br, const Reg *rg)
{
    const CItem *v = &g_view[rg->a];
    RECT rr = rg->r, t, tm;
    WCHAR time_s[8], end_s[8], marks[64];
    BOOL hov = g_hov_k == H_ROW && g_hov_a == rg->a, editing = g_edit_on && strcmp(v->id, g_ed.id) == 0 && !v->todo;
    double fade = v->pending ? 0.6 : 1.0;
    RECT bar;
    if (hov || editing) aimon_draw_fillrr(g, br, &rr, S(AT_R_CTRL), P.surface2);
    bar = R(rr.left + S(4), rr.top + S(9), rr.left + S(8), rr.bottom - S(9));
    if (v->todo) aimon_draw_strokerr(g, &bar, S(AT_R_BAR), (double)S(1), P.ink3);
    else aimon_draw_fillrr(g, br, &bar, S(AT_R_BAR), fadec(item_col(v), fade));
    time_s[0] = end_s[0] = 0;
    if (v->minute >= 0) {
        clock_text(time_s, v->minute);
        if (v->mins > 0) clock_text(end_s, (v->minute + v->mins) % 1440);
    }
    tm = R(rr.left + S(16), rr.top + S(5), rr.left + S(16) + ST(48), rr.top + S(5) + ST(20));
    aimon_draw_drawtext(g, br, f_small_b, sf_line, time_s[0] ? time_s : TX(T_CAL_ALLDAY), &tm, fadec(P.ink2, fade));
    if (end_s[0]) {
        tm = R(rr.left + S(16), rr.top + S(5) + ST(20), rr.left + S(16) + ST(48), rr.bottom - S(4));
        aimon_draw_drawtext(g, br, f_small, sf_line, end_s, &tm, P.ink3);
    }
    t = R(rr.left + S(22) + ST(48), rr.top + S(5), rr.right - S(44), rr.top + S(5) + ST(23));
    if (v->gid && strcmp(g_gmode, "google") == 0) {   // also on Google Calendar: the G, 12 px
        RECT ic = R(rr.right - S(44) - S(14), (t.top + t.bottom) / 2 - S(6), rr.right - S(44) - S(2), (t.top + t.bottom) / 2 + S(6));
        aimon_draw_icon(g, br, AI_G, &ic, 0, 0);
        t.right = ic.left - S(4);
    }
    aimon_draw_drawtext(g, br, f_row, sf_line, v->title[0] ? v->title : L" ", &t, fadec(P.ink, fade));
    marks_text(marks, 64, v);
    if (marks[0]) {
        t = R(rr.left + S(22) + ST(48), rr.top + S(4) + ST(23), rr.right - S(44), rr.bottom - S(3));
        aimon_draw_drawtext(g, br, f_small, sf_line, marks, &t, P.ink3);
    }
}

static void draw_reg_button(GpGraphics *g, GpSolidFill *br, const Reg *rg)
{
    BOOL hov = g_hov_k == rg->k && g_hov_a == rg->a, prs = g_prs_k == rg->k && g_prs_a == rg->a && g_inside;
    unsigned int bg = P.surface2, fg = P.ink2;
    GpFont *f = f_chip;
    int rad = (rg->r.bottom - rg->r.top) / 2;
    switch (rg->k) {
    case H_SYNC_A: case H_SYNC_G:
        return;   // drawn with the segmented control
    case H_E_SAVE: bg = hov || prs ? P.acc_hover : P.acc; fg = P.acc_ink; f = f_chip_b; break;
    case H_E_DEL: bg = hov || prs ? P.surface2 : 0; fg = P.bad; f = f_chip_b; break;
    case H_UNDO: case H_CH_ONE: case H_CH_ALL: case H_CH_NO: bg = hov || prs ? fadec(P.surface, 0.2) : fadec(P.surface, 0.1); fg = P.surface; f = f_chip_b; break;
    case H_E_LEN: case H_E_REP: case H_E_REM:
        if (rg->on) { bg = hov || prs ? P.acc_hover : P.acc; fg = P.acc_ink; f = f_chip_b; }
        else bg = hov || prs ? P.press : P.surface2;
        break;
    default: bg = hov || prs ? P.press : P.surface2; break;
    }
    if (rg->dis) { bg = fadec(bg, 0.5); fg = fadec(fg, 0.5); }
    if (bg) aimon_draw_fillrr(g, br, &rg->r, rad, bg);
    if (P.hc && !rg->on && rg->k != H_E_DEL && rg->k != H_UNDO && rg->k < H_CH_ONE + 4) aimon_draw_strokerr(g, &rg->r, rad, 1, P.ink);
    if (rg->k == H_RECON) {   // [G 다시 연결]
        RECT ic = R(rg->r.left + S(8), (rg->r.top + rg->r.bottom) / 2 - S(6), rg->r.left + S(20), (rg->r.top + rg->r.bottom) / 2 + S(6)), tr = rg->r;
        aimon_draw_icon(g, br, AI_G, &ic, 0, 0);
        tr.left = ic.right + S(2);
        aimon_draw_drawtext(g, br, f, sf_center, rg->t, &tr, fg);
        return;
    }
    aimon_draw_drawtext(g, br, f, sf_center, rg->t, &rg->r, fg);
}

static void draw_grid(GpGraphics *g, GpSolidFill *br)
{
    const WCHAR *wk = TX(T_NT_WEEKDAYS);
    int i, rows = L.rows;
    long long first = grid_first(g_ym), tdy = g_host.today ? g_host.today() : g_today;
    BOOL focus = GetFocus() == g_pane;
    for (i = 0; i < 7 && wcslen(wk) >= 7; ++i) {
        WCHAR c[2] = {wk[i], 0};
        RECT r = R(L.grid.left + i * L.cw, L.grid.top - S(22), L.grid.left + (i + 1) * L.cw, L.grid.top - S(2));
        aimon_draw_drawtext(g, br, f_small, sf_center, c, &r, i == 0 ? fadec(P.bad, 0.8) : P.ink3);
    }
    for (i = 0; i < rows * 7; ++i) {
        long long day = first + i;
        BOOL is_sel = day == g_sel, is_today = day == tdy, other = ym_of(day) != g_ym, hov = g_hov_k == H_DAY && g_hov_a == i;
        RECT c = day_cell(i), pill, tr;
        int cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2, ph = c.bottom - c.top - S(2), pw = ph + S(8), nd, k;
        unsigned int ink = other ? fadec(P.ink3, 0.55) : P.ink, dcol[3];
        BOOL hollow[3], tight = ph < S(32);
        WCHAR num[4];
        int y, m, d;
        if (pw > c.right - c.left - S(4)) pw = c.right - c.left - S(4);
        pill = R(cx - pw / 2, cy - ph / 2, cx - pw / 2 + pw, cy - ph / 2 + ph);
        if (is_sel) { aimon_draw_fillrr(g, br, &pill, ph / 2, P.acc); ink = P.acc_ink; }
        else if (hov) aimon_draw_fillrr(g, br, &pill, ph / 2, P.surface2);
        if (is_today && !is_sel) { aimon_draw_strokerr(g, &pill, ph / 2, 1.5 * (double)S(1), P.acc); ink = P.acc; }
        if (is_sel && focus && g_hov_k != -2) {
            RECT fr = pill;
            InflateRect(&fr, S(2), S(2));
            aimon_draw_strokerr(g, &fr, ph / 2 + S(2), (double)S(2), P.ink);
        }
        nc_civil(day, &y, &m, &d);
        _snwprintf(num, 4, L"%d", d);
        num[3] = 0;
        tr = c;
        nd = day_dots(day, dcol, hollow);
        if (nd && tight) OffsetRect(&tr, 0, -S(4));
        aimon_draw_drawtext(g, br, is_sel || is_today ? f_chip_b : f_chip, sf_center, num, &tr, ink);
        for (k = 0; k < nd; ++k) {
            double dx = cx + (k - (nd - 1) / 2.0) * S(6), dy = pill.bottom - (tight ? S(4) : S(6)), rr = 1.7 * (double)S(1);
            unsigned int col = is_sel ? P.acc_ink : dcol[k];
            if (other) col = fadec(col, 0.55);
            if (hollow[k]) ring(g, dx, dy, rr - 0.3, 1.2 * (double)S(1), col);
            else circle(g, br, dx, dy, rr, col);
        }
    }
}

static void draw_editor_frame(GpGraphics *g, GpSolidFill *br)
{
    RECT pills[4];
    int i;
    aimon_draw_fillrr(g, br, &L.ed_box, S(AT_R_MD), fadec(P.acc_soft, 0.5));
    aimon_draw_strokerr(g, &L.ed_box, S(AT_R_MD), (double)S(1), P.line);
    pills[0] = L.e_title;
    pills[1] = L.ed_timed ? L.e_time : R(0, 0, 0, 0);
    pills[2] = L.ed_rep ? L.e_until : R(0, 0, 0, 0);
    pills[3] = L.e_note;
    for (i = 0; i < 4; ++i)
        if (pills[i].right > pills[i].left) aimon_draw_fillrr(g, br, &pills[i], S(AT_R_CTRL), L.ed_ro ? fadec(P.surface2, 0.6) : P.surface2);
    if (L.e_why.right > L.e_why.left) aimon_draw_drawtext(g, br, f_small, sf_wrap, TX(T_CAL_RO_WHY), &L.e_why, P.ink2);
    if (L.e_g.right > L.e_g.left) {   // the event is on Google too: the G (as Google made it) and the words
        RECT ic = R(L.e_g.left, (L.e_g.top + L.e_g.bottom) / 2 - S(6), L.e_g.left + S(12), (L.e_g.top + L.e_g.bottom) / 2 + S(6)), tr = L.e_g;
        aimon_draw_icon(g, br, AI_G, &ic, 0, 0);
        tr.left += S(18);
        aimon_draw_drawtext(g, br, f_small, sf_line, TX(T_CAL_ALSO_G), &tr, P.ink3);
    }
    if (L.e_msg.right > L.e_msg.left) aimon_draw_drawtext(g, br, f_small, sf_line, g_msg, &L.e_msg, P.bad);
}

static void draw_list(GpGraphics *g, GpSolidFill *br)
{
    int i;
    WCHAR head[48];
    GdipSetClipRectI(g, 0, L.list.top, L.W, L.list.bottom - L.list.top, CombineModeReplace);
    day_text(head, 48, g_sel);
    aimon_draw_drawtext(g, br, f_small_b, sf_line, head, &L.day_head, P.ink2);
    if (L.empty_on)
        aimon_draw_drawtext(g, br, f_small, sf_line, !g_loaded ? (g_net_bad ? TX(T_CAL_OFFLINE) : TX(T_CAL_LOADING)) : TX(T_CAL_NONE), &L.empty, P.ink3);
    if (g_edit_on) draw_editor_frame(g, br);
    for (i = 0; i < g_nreg; ++i) {
        const Reg *rg = &g_reg[i];
        double cx, cy;
        if (!rg->lst) continue;
        if (rg->r.bottom < L.list.top || rg->r.top > L.list.bottom) continue;
        cx = (rg->r.left + rg->r.right) / 2.0;
        cy = (rg->r.top + rg->r.bottom) / 2.0;
        switch (rg->k) {
        case H_ROW: draw_row(g, br, rg); break;
        case H_DEL: {
            BOOL hov = g_hov_k == H_DEL && g_hov_a == rg->a;
            if (hov) aimon_draw_fillrr(g, br, &rg->r, S(AT_R_ICONBTN), P.surface2);
            glyph(g, br, 0xE74D, &rg->r, hov ? P.bad : P.ink3);
            break;
        }
        case H_TICK: {
            BOOL hov = g_hov_k == H_TICK && g_hov_a == rg->a;
            ring(g, cx, cy, S(10), 1.6 * (double)S(1), hov ? P.acc : P.ink3);
            if (hov) tickmark(g, cx, cy, S(10), 1.8 * (double)S(1), P.acc);
            break;
        }
        case H_LABEL:
            aimon_draw_drawtext(g, br, rg->a == 1 ? f_chip : f_small, sf_line, rg->t, &rg->r, rg->a == 1 ? (L.ed_ro ? P.ink3 : P.ink) : P.ink3);
            break;
        case H_E_DAYP: case H_E_DAYN: {
            BOOL hov = g_hov_k == rg->k && !rg->dis;
            if (hov) aimon_draw_fillrr(g, br, &rg->r, S(AT_R_CHIP), P.surface2);
            glyph(g, br, rg->k == H_E_DAYP ? 0xE76B : 0xE76C, &rg->r, rg->dis ? P.ink3 : P.ink2);
            break;
        }
        case H_E_COL: {
            unsigned int col = COLOR_ARGB[SWATCH[rg->a]] ? COLOR_ARGB[SWATCH[rg->a]] : P.acc;
            circle(g, br, cx, cy, S(11), rg->dis ? fadec(col, 0.5) : col);
            if (rg->on) ring(g, cx, cy, S(14), 2.0 * (double)S(1), P.ink);
            break;
        }
        case H_E_LEN: case H_E_REP: case H_E_REM: case H_E_SAVE: case H_E_CANCEL: case H_E_DEL:
            draw_reg_button(g, br, rg);
            break;
        default:
            break;
        }
    }
    if (L.thumb.right > L.thumb.left) aimon_draw_fillrr(g, br, &L.thumb, (L.thumb.right - L.thumb.left) / 2, fadec(P.ink3, g_thumb_drag ? 0.85 : 0.55));
    GdipResetClip(g);
}

static void draw_pane(GpGraphics *g, GpSolidFill *br)
{
    WCHAR t[48], sbuf[96];
    int i;
    // the month
    month_title(t, 48, g_ym);
    aimon_draw_drawtext(g, br, f_title, sf_center, t, &L.title, P.ink);
    for (i = 0; i < g_nreg; ++i) {
        const Reg *rg = &g_reg[i];
        BOOL hov = g_hov_k == rg->k;
        if (rg->lst) continue;
        switch (rg->k) {
        case H_PREV: case H_NEXT:
            if (hov) aimon_draw_fillrr(g, br, &rg->r, S(AT_R_ICONBTN), P.surface2);
            glyph(g, br, rg->k == H_PREV ? 0xE76B : 0xE76C, &rg->r, P.ink2);
            break;
        case H_TODAY:
            draw_reg_button(g, br, rg);
            break;
        case H_ADDBOX:
            aimon_draw_fillrr(g, br, &rg->r, S(AT_R_FIELD), P.surface2);
            if (P.hc) aimon_draw_strokerr(g, &rg->r, S(AT_R_FIELD), 1, P.ink);
            break;
        case H_UNDO: case H_CH_ONE: case H_CH_ALL: case H_CH_NO: case H_RECON: case H_CANCEL: case H_KEPT_UNDO: case H_STATE:
            break;   // after the bars
        default:
            break;
        }
    }
    if (!g_edit_on) {
        draw_grid(g, br);
        if (g_msg[0]) aimon_draw_drawtext(g, br, f_small, sf_line, g_msg, &L.msg, P.bad);
        else if (g_und[0]) aimon_draw_drawtext(g, br, f_small, sf_line, g_und, &L.msg, P.ink3);
    }
    draw_list(g, br);
    if (L.bar_on) {
        RECT tr = R(L.bar.left + S(14), L.bar.top, L.bar.right - S(100), L.bar.bottom);
        aimon_draw_fillrr(g, br, &L.bar, S(AT_R_TOAST), P.ink);
        if (g_choice_on) tr.right = L.bar.right - S(3 * 78 + 8);
        aimon_draw_drawtext(g, br, g_choice_on ? f_small : f_chip, sf_line, g_choice_on ? TX(T_CAL_DEL_ASK) : TX(T_NT_DELETED), &tr, P.surface);
        for (i = 0; i < g_nreg; ++i)
            if (g_reg[i].k == H_UNDO || g_reg[i].k == H_CH_ONE || g_reg[i].k == H_CH_ALL || g_reg[i].k == H_CH_NO) draw_reg_button(g, br, &g_reg[i]);
    }
    // the sync row: the switch (Aimon <-> Google, the thumb slides), then the status line
    {
        BOOL hl = strcmp(g_gmode, "google") == 0, mid = (L.seg.left + L.seg.right) / 2, k, ph;
        RECT th, half[2];
        unsigned int ink_on = P.acc_ink;
        const Reg *rg[2] = {NULL, NULL};
        SyncUI su;
        double pulse;
        (void)hl;
        aimon_draw_fillrr(g, br, &L.seg, (L.seg.bottom - L.seg.top) / 2, P.surface2);
        if (P.hc) aimon_draw_strokerr(g, &L.seg, (L.seg.bottom - L.seg.top) / 2, 1, P.ink);
        for (i = 0; i < g_nreg; ++i) {
            if (g_reg[i].k == H_SYNC_A) rg[0] = &g_reg[i];
            else if (g_reg[i].k == H_SYNC_G) rg[1] = &g_reg[i];
        }
        half[0] = R(L.seg.left, L.seg.top, mid, L.seg.bottom);
        half[1] = R(mid, L.seg.top, L.seg.right, L.seg.bottom);
        th = R(L.seg.left + (int)((mid - L.seg.left) * g_sw + 0.5), L.seg.top, mid + (int)((mid - L.seg.left) * g_sw + 0.5), L.seg.bottom);
        InflateRect(&th, -S(2), -S(2));
        {
            BOOL hov = (g_hov_k == H_SYNC_A && !hl) || (g_hov_k == H_SYNC_G && hl) || (g_prs_k == H_SYNC_A || g_prs_k == H_SYNC_G);
            aimon_draw_fillrr(g, br, &th, (th.bottom - th.top) / 2, hov ? P.acc_hover : P.acc);
        }
        for (k = 0; k < 2; ++k) {   // [icon] label, centred in its half
            const WCHAR *label = TX(k ? T_CAL_SYNC_GOOGLE : T_CAL_SYNC_AIMON);
            int ic = S(k ? 20 : 16), room = (half[k].right - half[k].left) - S(16) - ic - S(6), tw = (int)text_w(f_chip_b, label) + S(2), x0, cy = (L.seg.top + L.seg.bottom) / 2;
            double on = k ? g_sw : 1.0 - g_sw;
            BOOL lit = on > 0.5;
            RECT ir, tr;
            if (tw > room) tw = room < S(10) ? S(10) : room;
            x0 = (half[k].left + half[k].right) / 2 - (ic + S(6) + tw) / 2;
            ir = R(x0, cy - ic / 2, x0 + ic, cy + ic / 2);
            if (k) {   // Google's G on its own white disc, so it reads on any accent
                RECT in = ir;
                aimon_draw_fillrr(g, br, &in, ic / 2, 0xffffffffu);
                InflateRect(&in, -S(2), -S(2));
                aimon_draw_icon(g, br, AI_G, &in, 0, 0);
            } else {
                aimon_draw_icon(g, br, AI_MARK, &ir, lit ? ink_on : P.ink2, lit ? P.acc : P.surface2);
            }
            tr = R(ir.right + S(6), L.seg.top, ir.right + S(6) + tw, L.seg.bottom);
            aimon_draw_drawtext(g, br, lit ? f_chip_b : f_chip, sf_line, label, &tr, lit ? ink_on : P.ink2);
        }
        (void)rg;
        sync_ui(&su, sbuf, 96);
        ph = (int)(GetTickCount() % 1400);
        pulse = su.pulse ? 0.45 + 0.55 * (0.5 + 0.5 * sin(ph * 6.2831853 / 1400.0)) : 1.0;
        {
            unsigned int dc = su.dot == 1 ? (P.dark ? AT_OK_DARK : AT_OK_LIGHT) : su.dot == 2 ? (P.dark ? AT_WARN_DARK : AT_WARN_LIGHT) : P.ink3;
            if (P.hc) dc = P.ink;
            aimon_draw_fillrr(g, br, &L.dot, S(AT_R_CHECK), fadec(dc, pulse));
            if (su.text[0]) aimon_draw_drawtext(g, br, f_small, sf_line, su.text, &L.state, su.dot == 2 ? dc : su.dot == 1 ? P.ink2 : P.ink3);
        }
        for (i = 0; i < g_nreg; ++i)
            if (g_reg[i].k == H_RECON || g_reg[i].k == H_CANCEL || g_reg[i].k == H_KEPT_UNDO) draw_reg_button(g, br, &g_reg[i]);
    }
}

static void paint(HDC dc)
{
    GpGraphics *g = NULL;
    GpSolidFill *br = NULL;
    RECT all;
    if (!g_pane || !fonts_ensure()) return;
    layout();
    GetClientRect(g_pane, &all);
    if (!g_bdc || g_bw != all.right || g_bh != all.bottom) {
        if (g_bdc) { SelectObject(g_bdc, g_bold); DeleteObject(g_bbmp); DeleteDC(g_bdc); g_bdc = NULL; }
        g_bdc = CreateCompatibleDC(dc);
        g_bbmp = CreateCompatibleBitmap(dc, all.right > 0 ? all.right : 1, all.bottom > 0 ? all.bottom : 1);
        g_bold = (HBITMAP)SelectObject(g_bdc, g_bbmp);
        g_bw = all.right;
        g_bh = all.bottom;
    }
    if (GdipCreateFromHDC(g_bdc, &g) != Ok) return;
    aimon_draw_surface();
    if (!g_loaded) g_sw = strcmp(g_gmode, "google") == 0 ? 1.0 : 0.0;   // the first picture has no slide
    if (!g_anim && anim_wanted()) { SetTimer(g_pane, 4, 33, NULL); g_anim = TRUE; }
    GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    GdipSetTextRenderingHint(g, TextRenderingHintAntiAliasGridFit);
    GdipSetPixelOffsetMode(g, PixelOffsetModeHalf);
    GdipCreateSolidFill(P.surface, &br);
    GdipGraphicsClear(g, P.surface);
    draw_pane(g, br);
    GdipDeleteBrush((GpBrush *)br);
    GdipDeleteGraphics(g);
    BitBlt(dc, 0, 0, all.right, all.bottom, g_bdc, 0, 0, SRCCOPY);
}

// ---------------------------------------------------------------------------
// Actions

static WCHAR *wdup(const WCHAR *s)
{
    size_t n = wcslen(s);
    WCHAR *d = (WCHAR *)malloc((n + 1) * sizeof(WCHAR));
    if (d) memcpy(d, s, (n + 1) * sizeof(WCHAR));
    return d;
}

static void focus_pane(void) { if (g_pane) SetFocus(g_pane); }

static BOOL edit_has_focus(void)
{
    HWND f = GetFocus();
    return f && (f == g_ed_add || f == g_ed_title || f == g_ed_time || f == g_ed_until || f == g_ed_note);
}

static void redraw(void) { if (g_pane) InvalidateRect(g_pane, NULL, FALSE); }

static void editor_close(void)
{
    if (!g_edit_on) return;
    g_edit_on = FALSE;
    free(g_ed_old.note);
    g_ed_old.note = NULL;
    g_msg[0] = 0;
    if (edit_has_focus() && GetFocus() != g_ed_add) focus_pane();
    layout();
    redraw();
}

static void clock_field(HWND w, int minute)
{
    WCHAR t[8];
    clock_text(t, minute);
    SetWindowTextW(w, t);
}

static void editor_open(const CItem *it)
{
    WCHAR u[16];
    editor_close();
    g_ed = *it;
    g_ed.note = NULL;
    g_ed.pending = FALSE;
    if (g_ed.minute >= 0 && g_ed.mins <= 0) g_ed.mins = 60;
    g_ed_old = g_ed;
    g_ed_old.note = it->note ? wdup(it->note) : NULL;
    SetWindowTextW(g_ed_title, g_ed.title);
    clock_field(g_ed_time, g_ed.minute >= 0 ? g_ed.minute : 540);
    u[0] = 0;
    if (g_ed.untiln) {
        int y, m, d;
        nc_civil(g_ed.untiln, &y, &m, &d);
        _snwprintf(u, 16, L"%04d-%02d-%02d", y, m, d);
        u[15] = 0;
    }
    SetWindowTextW(g_ed_until, u);
    SetWindowTextW(g_ed_note, it->note ? it->note : L"");
    SendMessageW(g_ed_title, EM_SETREADONLY, g_ed.ro, 0);
    SendMessageW(g_ed_time, EM_SETREADONLY, g_ed.ro, 0);
    SendMessageW(g_ed_until, EM_SETREADONLY, g_ed.ro, 0);
    SendMessageW(g_ed_note, EM_SETREADONLY, g_ed.ro, 0);
    g_edit_on = TRUE;
    g_scroll_edit = TRUE;
    g_msg[0] = 0;
    layout();
    redraw();
}

// "9", "9:30", "09:30", "0930" -> minutes of the day
static BOOL cal_parse_clock(const WCHAR *s, int *minute)
{
    int h = 0, m = 0, n = 0;
    const WCHAR *p = s;
    while (*p == L' ') ++p;
    while (*p >= L'0' && *p <= L'9' && n < 4) { h = h * 10 + (*p - L'0'); ++p; ++n; }
    if (n == 0) return FALSE;
    if (*p == L':' || *p == L'.') {
        int k = 0;
        ++p;
        while (*p >= L'0' && *p <= L'9' && k < 2) { m = m * 10 + (*p - L'0'); ++p; ++k; }
        if (k == 0) return FALSE;
    } else if (n > 2) {
        m = h % 100;
        h /= 100;
    }
    while (*p == L' ') ++p;
    if (*p || h > 23 || m > 59) return FALSE;
    *minute = h * 60 + m;
    return TRUE;
}

// "2026-12-31", "2026.12.31", "2026/12/31"
static BOOL parse_day(const WCHAR *s, long long *day)
{
    int v[3] = {0, 0, 0}, k = 0;
    const WCHAR *p = s;
    while (*p == L' ') ++p;
    for (k = 0; k < 3; ++k) {
        int n = 0;
        while (*p >= L'0' && *p <= L'9' && n < 4) { v[k] = v[k] * 10 + (*p - L'0'); ++p; ++n; }
        if (n == 0) return FALSE;
        if (k < 2) { if (*p != L'-' && *p != L'.' && *p != L'/') return FALSE; ++p; }
    }
    while (*p == L' ') ++p;
    if (*p || v[0] < 1970 || v[0] > 2200 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > nc_month_len(v[0], v[1])) return FALSE;
    *day = day_from_civil(v[0], v[1], v[2]);
    return TRUE;
}

static void editor_save(void)
{
    CItem n = g_ed, moved, base;
    WCHAR buf[40];
    AimonBuf a = {0};
    BOOL changed;
    Ov *o;
    if (!g_edit_on || g_ed_old.ro) return;
    GetWindowTextW(g_ed_title, n.title, CAL_TITLE + 8);
    trim_w(n.title);
    if (!n.title[0]) lstrcpynW(n.title, g_ed_old.title, CAL_TITLE + 8);
    if (n.minute >= 0) {
        GetWindowTextW(g_ed_time, buf, 40);
        if (!cal_parse_clock(buf, &n.minute)) { set_msg(TX(T_NOTE_BAD_TIME), TRUE); return; }
        if (n.mins <= 0) n.mins = 60;
    } else {
        n.mins = 0;
    }
    n.untiln = 0;
    if (n.rep) {
        GetWindowTextW(g_ed_until, buf, 40);
        trim_w(buf);
        if (buf[0] && !parse_day(buf, &n.untiln)) { set_msg(TX(T_NOTE_BAD_TIME), TRUE); return; }
        if (n.untiln && n.untiln < n.dayn) { set_msg(TX(T_NOTE_BAD_TIME), TRUE); return; }
    }
    n.note = (WCHAR *)calloc(CAL_NOTE + 8, sizeof(WCHAR));
    if (!n.note) return;
    GetWindowTextW(g_ed_note, n.note, CAL_NOTE);
    moved = n;
    base = g_ed_old;
    moved.dayn = g_ed_old.basen + (n.dayn - g_ed_old.dayn);
    base.dayn = g_ed_old.basen;
    ev_json(&a, &moved, &base, FALSE);
    changed = a.p && strcmp(a.p, "{}") != 0;
    free(a.p);
    if (!changed) { free(n.note); editor_close(); return; }
    if (!aimon_signed_in()) { free(n.note); set_msg(TX(T_CAL_OFFLINE), TRUE); return; }
    o = ov_new(OV_SET, OVS_SEND);
    if (!o) { free(n.note); set_msg(TX(T_CAL_FAIL), TRUE); return; }
    o->it = n;
    o->delta = n.dayn - g_ed_old.dayn;
    send_set(o, &g_ed_old);
    editor_close();
    view_rebuild();
    redraw();
}

static void row_delete(int vi)
{
    const CItem *v;
    if (vi < 0 || vi >= g_nview) return;
    v = &g_view[vi];
    if (v->todo || v->pending) return;
    if (!aimon_signed_in()) { set_msg(TX(T_CAL_OFFLINE), TRUE); return; }
    if (g_edit_on && strcmp(v->id, g_ed.id) == 0) editor_close();
    if (v->rep) {   // a repeat: this day only, or all of it
        g_choice = *v;
        g_choice.note = NULL;
        g_choice_on = TRUE;
        hold_flush();
    } else {
        delete_begin(v, 0);
    }
    redraw();
}

static void editor_delete(void)
{
    CItem it = g_ed_old;
    it.note = NULL;
    it.dayn = g_ed.dayn;
    if (g_ed_old.pending) return;
    editor_close();
    if (it.rep) { g_choice = it; g_choice_on = TRUE; hold_flush(); }
    else delete_begin(&it, 0);
    redraw();
}

static void select_day(long long day)
{
    if (g_edit_on) editor_close();
    g_sel = day;
    if (ym_of(day) != g_ym) {
        g_ym = ym_of(day);
        request_range();
    }
    g_scroll = 0;
    g_choice_on = FALSE;
    redraw();
}

static void month_step(int dir)
{
    select_day(nc_add_months(g_sel, dir));
}

static void todo_tick(int vi)
{
    int i;
    char id[16];
    if (vi < 0 || vi >= g_nview || !g_view[vi].todo) return;
    lstrcpynA(id, g_view[vi].id, (int)sizeof(id));
    for (i = 0; i < g_ntodo; ++i)
        if (strcmp(g_todo[i].id, id) == 0) { memmove(g_todo + i, g_todo + i + 1, sizeof(CItem) * (size_t)(g_ntodo - i - 1)); --g_ntodo; break; }
    view_rebuild();
    if (g_host.todo_done) g_host.todo_done(id);
    redraw();
}

static void ed_len(int i)
{
    if (g_ed_old.ro) return;
    if (i >= 5) {   // 종일
        int m;
        WCHAR t[16];
        GetWindowTextW(g_ed_time, t, 16);
        (void)m;
        g_ed.minute = -1;
        g_ed.mins = 0;
        return;
    }
    if (g_ed.minute < 0) {
        int m = 540;
        WCHAR t[16];
        GetWindowTextW(g_ed_time, t, 16);
        if (!cal_parse_clock(t, &m)) m = 540;
        g_ed.minute = m;
        clock_field(g_ed_time, m);
    }
    g_ed.mins = LEN_VAL[i];
}

static void activate(int k, int a)
{
    switch (k) {
    case H_PREV: month_step(-1); break;
    case H_NEXT: month_step(1); break;
    case H_TODAY: select_day(g_host.today ? g_host.today() : g_today); break;
    case H_DAY: select_day(grid_first(g_ym) + a); break;
    case H_ADDBOX: if (g_ed_add) SetFocus(g_ed_add); break;
    case H_ROW:
        if (a >= 0 && a < g_nview && !g_view[a].todo && !g_view[a].pending) {
            if (g_edit_on && strcmp(g_view[a].id, g_ed.id) == 0) editor_close();
            else editor_open(&g_view[a]);
        }
        break;
    case H_DEL: row_delete(a); break;
    case H_TICK: todo_tick(a); break;
    case H_UNDO: delete_undo(); break;
    case H_CH_ONE: case H_CH_ALL:
        g_choice_on = FALSE;
        delete_begin(&g_choice, k == H_CH_ONE ? g_choice.dayn : 0);
        break;
    case H_CH_NO: g_choice_on = FALSE; break;
    case H_SYNC_A: choose_aimon(); break;
    case H_SYNC_G: choose_google(); break;
    case H_RECON: consent_start(TRUE); break;
    case H_STATE: sync_now(); break;
    case H_CANCEL: consent_cancel(); break;
    case H_KEPT_UNDO: kept_undo(); break;
    case H_E_DAYP: if (!g_ed_old.ro) { --g_ed.dayn; if (g_ed.endn) --g_ed.endn; } break;
    case H_E_DAYN: if (!g_ed_old.ro) { ++g_ed.dayn; if (g_ed.endn) ++g_ed.endn; } break;
    case H_E_LEN: ed_len(a); break;
    case H_E_REP: if (!g_ed_old.ro && a >= 0 && a < 5) g_ed.rep = a; break;
    case H_E_REM: if (!g_ed_old.ro && a >= 0 && a < 7) g_ed.rem = REM_VAL[a]; break;
    case H_E_COL: if (!g_ed_old.ro && a >= 0 && a < 6) g_ed.color = SWATCH[a]; break;
    case H_E_SAVE: editor_save(); break;
    case H_E_CANCEL: editor_close(); break;
    case H_E_DEL: editor_delete(); break;
    default: break;
    }
    redraw();
}

// ---- the pointer

static BOOL reg_hit(int x, int y, int *k, int *a)
{
    int i;
    for (i = g_nreg - 1; i >= 0; --i) {
        const Reg *rg = &g_reg[i];
        if (rg->k == H_LABEL || rg->dis) continue;
        if (!in_rect(&rg->r, x, y)) continue;
        if (rg->lst && !in_rect(&L.list, x, y)) continue;
        *k = rg->k;
        *a = rg->a;
        return TRUE;
    }
    *k = -1;
    *a = 0;
    return FALSE;
}

static void scroll_by(int dy)
{
    g_scroll += dy;
    layout();
    redraw();
}

static void on_mouse_move(int x, int y)
{
    int k, a;
    if (g_thumb_drag) {
        int track = (L.list.bottom - L.list.top) - (L.thumb.bottom - L.thumb.top);
        if (track > 0 && L.scroll_max > 0) {
            g_scroll = g_drag_s0 + (int)((long long)(y - g_drag_y0) * L.scroll_max / track);
            layout();
            redraw();
        }
        return;
    }
    reg_hit(x, y, &k, &a);
    if (k != g_hov_k || a != g_hov_a) { g_hov_k = k; g_hov_a = a; redraw(); }
    if (g_prs_k >= 0) {
        BOOL in = k == g_prs_k && a == g_prs_a;
        if (in != g_inside) { g_inside = in; redraw(); }
    }
    {
        TRACKMOUSEEVENT te;
        te.cbSize = sizeof(te);
        te.dwFlags = TME_LEAVE;
        te.hwndTrack = g_pane;
        te.dwHoverTime = 0;
        TrackMouseEvent(&te);
    }
}

static void on_lbutton_down(int x, int y)
{
    int k, a;
    reg_hit(x, y, &k, &a);
    if (k != H_ADDBOX) focus_pane();
    g_prs_k = k;
    g_prs_a = a;
    g_inside = k >= 0;
    SetCapture(g_pane);
    if (k == H_THUMB) {
        g_thumb_drag = TRUE;
        g_drag_y0 = y;
        g_drag_s0 = g_scroll;
    }
    redraw();
}

static void on_lbutton_up(int x, int y)
{
    int k, a, pk = g_prs_k, pa = g_prs_a;
    BOOL was_drag = g_thumb_drag;
    g_thumb_drag = FALSE;
    g_prs_k = -1;
    g_inside = FALSE;
    if (GetCapture() == g_pane) ReleaseCapture();
    reg_hit(x, y, &k, &a);
    if (!was_drag && pk >= 0 && k == pk && a == pa) activate(k, a);
    redraw();
}

// ---- the keyboard

static void focus_add(void)
{
    if (g_ed_add && !g_edit_on) SetFocus(g_ed_add);
}

static void pane_key(WPARAM vk)
{
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (vk == VK_TAB && ctrl) { if (g_host.tab_step) g_host.tab_step(shift ? -1 : 1); return; }
    if (ctrl && (vk == VK_PRIOR || vk == VK_NEXT)) { if (g_host.tab_step) g_host.tab_step(vk == VK_NEXT ? 1 : -1); return; }
    if (ctrl && vk == 'Z') { delete_undo(); redraw(); return; }
    if (ctrl && vk == 'G') { if (strcmp(g_gmode, "google") == 0) choose_aimon(); else choose_google(); redraw(); return; }   // the switch, by keyboard
    switch (vk) {
    case VK_LEFT: select_day(g_sel - 1); break;
    case VK_RIGHT: select_day(g_sel + 1); break;
    case VK_UP: select_day(g_sel - 7); break;
    case VK_DOWN: select_day(g_sel + 7); break;
    case VK_PRIOR: month_step(-1); break;
    case VK_NEXT: month_step(1); break;
    case VK_HOME: select_day(g_host.today ? g_host.today() : g_today); break;
    case VK_RETURN: case VK_F2:
        if (g_edit_on) { if (g_ed_title) SetFocus(g_ed_title); } else focus_add();
        break;
    case VK_TAB:
        if (g_edit_on) { if (g_ed_title) SetFocus(g_ed_title); } else focus_add();
        break;
    case VK_ESCAPE:
        if (g_choice_on) { g_choice_on = FALSE; redraw(); }
        else if (g_edit_on) editor_close();
        else if (g_host.close) g_host.close();
        break;
    case VK_PROCESSKEY:   // an IME key (Hangul): the line is typed into the add field
        focus_add();
        break;
    default: break;
    }
}

static void edit_tab(HWND w, BOOL back)
{
    HWND ring[4];
    int n = 0, i, at = -1;
    if (w == g_ed_add) { focus_pane(); return; }
    if (g_ed_title) ring[n++] = g_ed_title;
    if (L.ed_timed && g_ed_time) ring[n++] = g_ed_time;
    if (L.ed_rep && g_ed_until) ring[n++] = g_ed_until;
    if (g_ed_note) ring[n++] = g_ed_note;
    for (i = 0; i < n; ++i) if (ring[i] == w) at = i;
    if (at < 0) return;
    {
        HWND to = ring[(at + (back ? n - 1 : 1)) % n];
        if (IsWindowVisible(to)) SetFocus(to);
    }
}

static void edit_placeholder(HWND wnd, const WCHAR *text)
{
    HDC dc;
    HFONT old;
    RECT rc;
    if (GetWindowTextLengthW(wnd) > 0 || !g_host.edit_font) return;
    dc = GetDC(wnd);
    if (!dc) return;
    GetClientRect(wnd, &rc);
    old = (HFONT)SelectObject(dc, g_host.edit_font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGBA(P.ink3));
    HideCaret(wnd);
    DrawTextW(dc, text, -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    ShowCaret(wnd);
    SelectObject(dc, old);
    ReleaseDC(wnd, dc);
}

static LRESULT CALLBACK edit_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static BOOL eat;
    BOOL shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
    LRESULT r;
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_TAB && ctrl) { eat = TRUE; if (g_host.tab_step) g_host.tab_step(shift ? -1 : 1); return 0; }
        if (ctrl && (wp == VK_PRIOR || wp == VK_NEXT)) { if (g_host.tab_step) g_host.tab_step(wp == VK_NEXT ? 1 : -1); return 0; }
        if (wp == VK_ESCAPE) {
            eat = TRUE;
            if (w == g_ed_add) focus_pane();
            else editor_close();
            return 0;
        }
        if (wp == VK_RETURN) {
            if (w == g_ed_add) { eat = TRUE; add_submit(); return 0; }
            if (w == g_ed_note && !ctrl) break;   // a line break
            eat = TRUE;
            editor_save();
            return 0;
        }
        if (wp == VK_TAB) { eat = TRUE; edit_tab(w, shift); return 0; }
        if (ctrl && wp == 'A') { eat = TRUE; SendMessageW(w, EM_SETSEL, 0, (LPARAM)-1); return 0; }
        break;
    case WM_CHAR:
        if (eat) { eat = FALSE; if (wp < 32 || wp == 127) return 0; }
        if (wp == VK_ESCAPE || wp == VK_TAB) return 0;
        break;
    case WM_MOUSEWHEEL:
        return SendMessageW(g_pane, msg, wp, lp);
    case WM_PAINT:
        r = CallWindowProcW(g_edit_old, w, msg, wp, lp);
        if (w == g_ed_add) edit_placeholder(w, TX(T_CAL_ADD_HINT));
        return r;
    default:
        break;
    }
    return CallWindowProcW(g_edit_old, w, msg, wp, lp);
}

// ---- the window

static LRESULT CALLBACK pane_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        paint(dc);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_SIZE:
        layout();
        redraw();
        return 0;
    case WM_GETDLGCODE: return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    case WM_SETFOCUS: case WM_KILLFOCUS: redraw(); return 0;
    case WM_MOUSEMOVE: on_mouse_move((short)LOWORD(lp), (short)HIWORD(lp)); return 0;
    case WM_MOUSELEAVE:
        if (!g_thumb_drag && g_hov_k != -1) { g_hov_k = -1; redraw(); }
        return 0;
    case WM_LBUTTONDOWN: on_lbutton_down((short)LOWORD(lp), (short)HIWORD(lp)); return 0;
    case WM_LBUTTONUP: on_lbutton_up((short)LOWORD(lp), (short)HIWORD(lp)); return 0;
    case WM_CAPTURECHANGED:
        if ((HWND)lp != wnd) { g_thumb_drag = FALSE; g_prs_k = -1; g_inside = FALSE; redraw(); }
        return 0;
    case WM_MOUSEWHEEL: {
        static int rest;
        int step;
        rest += GET_WHEEL_DELTA_WPARAM(wp);
        step = rest / WHEEL_DELTA;
        rest -= step * WHEEL_DELTA;
        if (step) scroll_by(-step * S(48));
        return 0;
    }
    case WM_KEYDOWN: pane_key(wp); return 0;
    case WM_CHAR:
        if (wp >= 32 && wp != 127 && !g_edit_on && g_ed_add && GetKeyState(VK_CONTROL) >= 0) {   // typing starts the line
            SetFocus(g_ed_add);
            SendMessageW(g_ed_add, WM_CHAR, wp, lp);
        }
        return 0;
    case WM_TIMER:
        if (wp == 1) {
            if (g_kept_at && (long)(GetTickCount() - g_kept_at) >= 8000) g_kept_at = 0;
            redraw();
        } else if (wp == 4) {   // the thumb slides, the dot breathes
            double want = strcmp(g_gmode, "google") == 0 ? 1.0 : 0.0;
            if (g_sw < want) { g_sw += 0.16; if (g_sw > want) g_sw = want; }
            else if (g_sw > want) { g_sw -= 0.16; if (g_sw < want) g_sw = want; }
            if (!anim_wanted()) { KillTimer(wnd, 4); g_anim = FALSE; }
            redraw();
        } else if (wp == 2) {   // the 되돌리기 time is over: the delete goes
            hold_flush();
            redraw();
        } else if (wp == 3) {   // the browser's consent: is the grant there yet?
            if (g_consent != 2) KillTimer(wnd, 3);
            else if (++g_consent_tries > 40) { g_consent = 0; KillTimer(wnd, 3); set_msg(TX(T_CAL_CONNECT_FAIL), TRUE); }
            else queue_call(K_STATE, "", "state", NULL, 0);
        }
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE && (HWND)lp == g_ed_add && g_msg[0]) { g_msg[0] = 0; redraw(); }
        return 0;
    case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        BOOL ro = g_edit_on && g_ed_old.ro && (HWND)lp != g_ed_add;
        SetTextColor(dc, RGBA(ro ? P.ink3 : P.ink));
        SetBkColor(dc, RGBA(P.surface2));
        if (!g_br_field) g_br_field = CreateSolidBrush(RGBA(P.surface2));
        return (LRESULT)g_br_field;
    }
    case WM_CAL_RES:
        drain_results();
        layout();
        redraw();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static HWND make_edit(HWND parent, DWORD style, int limit)
{
    HWND w = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL * !(style & ES_MULTILINE) | style, 0, 0, 10, 10, parent, NULL,
                             GetModuleHandleW(NULL), NULL);
    WNDPROC old;
    if (!w) return NULL;
    SendMessageW(w, EM_LIMITTEXT, (WPARAM)limit, 0);
    SendMessageW(w, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    if (g_host.edit_font) SendMessageW(w, WM_SETFONT, (WPARAM)g_host.edit_font, FALSE);
    old = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    if (!g_edit_old) g_edit_old = old;
    return w;
}

static void edit_metrics(void)
{
    TEXTMETRICW tm;
    HDC dc;
    HFONT old;
    HWND all[5];
    int i;
    g_lh = S(20);
    if (g_host.edit_font) {
        dc = GetDC(NULL);
        if (dc) {
            old = (HFONT)SelectObject(dc, g_host.edit_font);
            if (GetTextMetricsW(dc, &tm)) g_lh = tm.tmHeight;
            SelectObject(dc, old);
            ReleaseDC(NULL, dc);
        }
    }
    all[0] = g_ed_add; all[1] = g_ed_title; all[2] = g_ed_time; all[3] = g_ed_until; all[4] = g_ed_note;
    for (i = 0; i < 5; ++i) if (all[i]) SendMessageW(all[i], WM_SETFONT, (WPARAM)g_host.edit_font, FALSE);
}

// ---------------------------------------------------------------------------
// The public side

HWND cal_pane_create(HWND parent, const CalHost *host)
{
    WNDCLASSW wc;
    HINSTANCE inst = GetModuleHandleW(NULL);
    int i;
    if (g_pane || !parent || !host) return NULL;
    worker_start();
    if (!g_inited) return NULL;
    if (!g_class_ok) {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = pane_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = CAL_CLASS;
        if (!RegisterClassW(&wc)) return NULL;
        g_class_ok = TRUE;
    }
    g_host = *host;
    P = host->pal;
    g_dpi = host->dpi ? host->dpi : 96;
    g_tsc = host->tsc > 0 ? host->tsc : 1.0;
    g_parent = parent;
    g_pane = CreateWindowExW(0, CAL_CLASS, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent, NULL, inst, NULL);
    if (!g_pane) return NULL;
    g_ed_add = make_edit(g_pane, 0, CAL_TITLE);
    g_ed_title = make_edit(g_pane, 0, CAL_TITLE);
    g_ed_time = make_edit(g_pane, 0, 5);
    g_ed_until = make_edit(g_pane, 0, 10);
    g_ed_note = make_edit(g_pane, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, CAL_NOTE);
    edit_metrics();
    for (i = 0; i < 5; ++i) { g_last_vis[i] = FALSE; SetRectEmpty(&g_last_rc[i]); }
    g_today = host->today ? host->today() : 0;
    g_sel = g_today;
    g_ym = ym_of(g_sel);
    g_scroll = 0;
    g_edit_on = g_choice_on = FALSE;
    g_msg[0] = g_und[0] = 0;
    zone_name(g_tz_pc, sizeof(g_tz_pc));
    g_post = g_pane;
    g_anim = FALSE;
    SetTimer(g_pane, 1, 30000, NULL);
    return g_pane;
}

void cal_pane_style(HWND pane, const CalHost *host)
{
    if (!pane || pane != g_pane || !host) return;
    g_host = *host;
    P = host->pal;
    g_dpi = host->dpi ? host->dpi : 96;
    g_tsc = host->tsc > 0 ? host->tsc : 1.0;
    if (g_br_field) { DeleteObject(g_br_field); g_br_field = NULL; }
    edit_metrics();
    g_last_vis[0] = g_last_vis[1] = g_last_vis[2] = g_last_vis[3] = g_last_vis[4] = FALSE;
    layout();
    redraw();
}

void cal_pane_place(HWND pane, int x, int y, int w, int h)
{
    if (pane && pane == g_pane) MoveWindow(pane, x, y, w, h, TRUE);
}

void cal_pane_show(HWND pane, BOOL on)
{
    if (!pane || pane != g_pane) return;
    if (on) {
        g_today = g_host.today ? g_host.today() : g_today;
        if (g_open_cal == 0) { g_sel = g_sel ? g_sel : g_today; }
        InterlockedExchange(&g_open_cal, 1);
        ShowWindow(pane, SW_SHOW);
        request_range();
        view_rebuild();
        layout();
        SetFocus(pane);
        redraw();
    } else {
        if (g_edit_on) editor_close();
        InterlockedExchange(&g_open_cal, 0);
        if (edit_has_focus()) SetFocus(g_parent);
        ShowWindow(pane, SW_HIDE);
    }
}

// For the tools (tools/notes_preview.c): a canned calList answer is read as if the worker had brought it, and the connect / "kept" state is set.
void cal_pane_feed(HWND pane, const char *answer, int consent, int kept)
{
    Res r;
    if (!pane || pane != g_pane) return;
    g_consent = consent;
    g_kept_at = kept ? (GetTickCount() | 1) : 0;
    if (answer) {
        ZeroMemory(&r, sizeof(r));
        r.kind = K_LIST;
        r.status = RS_OK;
        r.tag = g_range_cur;
        r.answer = (char *)answer;
        on_list(&r);
    }
    g_sw = strcmp(g_gmode, "google") == 0 ? 1.0 : 0.0;
    layout();
    InvalidateRect(g_pane, NULL, FALSE);
}

void cal_pane_goto(HWND pane, const char *day)
{
    long long n;
    if (!pane || pane != g_pane || !(n = day_of(day))) return;
    select_day(n);
}

void cal_pane_todos(HWND pane, const CalTodo *todos, int n)
{
    int i;
    if (!pane || pane != g_pane) return;
    g_ntodo = 0;
    for (i = 0; i < n && g_ntodo < CAL_TODOS; ++i) {
        CItem *t = &g_todo[g_ntodo++];
        ZeroMemory(t, sizeof(*t));
        lstrcpynA(t->id, todos[i].id, (int)sizeof(t->id));
        lstrcpynW(t->title, todos[i].text, CAL_TITLE + 8);
        t->dayn = todos[i].day;
        t->basen = todos[i].day;
        t->minute = todos[i].minute;
        t->rem = -1;
        t->ro = FALSE;
        t->todo = TRUE;
    }
    view_rebuild();
    redraw();
}

int cal_pane_targets(HWND pane, const RECT *monitor, ClickTarget *out, int room)
{
    int i, n = 0;
    if (!pane || pane != g_pane || !IsWindowVisible(pane)) return 0;
    for (i = 0; i < g_nreg && n < room; ++i) {
        const Reg *rg = &g_reg[i];
        RECT rc = rg->r, scr;
        POINT a, b;
        if (rg->k == H_LABEL || rg->k == H_THUMB || rg->dis) continue;
        if (rg->lst && !IntersectRect(&rc, &rc, &L.list)) continue;
        a.x = rc.left; a.y = rc.top;
        b.x = rc.right; b.y = rc.bottom;
        ClientToScreen(pane, &a);
        ClientToScreen(pane, &b);
        scr = R(a.x, a.y, b.x, b.y);
        if (!IntersectRect(&scr, &scr, monitor) || scr.right - scr.left < 2 || scr.bottom - scr.top < 2) continue;
        out[n].rc = scr;
        out[n].click.x = (scr.left + scr.right) / 2;
        out[n].click.y = (scr.top + scr.bottom) / 2;
        ++n;
    }
    return n;
}

void cal_pane_destroy(HWND pane)
{
    int i;
    if (!pane || pane != g_pane) return;
    hold_flush();                          // a delete waiting for its 되돌리기 is not lost with the panel
    KillTimer(pane, 1);
    KillTimer(pane, 2);
    KillTimer(pane, 3);
    InterlockedExchange(&g_open_cal, 0);
    EnterCriticalSection(&g_cs);
    g_post = NULL;
    for (i = 0; i < g_nres; ++i) res_free(&g_res[i]);
    g_nres = 0;
    LeaveCriticalSection(&g_cs);
    DestroyWindow(pane);
    g_pane = NULL;
    g_ed_add = g_ed_title = g_ed_time = g_ed_until = g_ed_note = NULL;
    g_edit_old = NULL;
    for (i = 0; i < g_nov; ++i) ov_free(&g_ov[i]);
    g_nov = 0;
    items_free(g_items, g_nitems);
    g_items = NULL;
    g_nitems = g_ntodo = g_nview = 0;
    free(g_ed_old.note);
    g_ed_old.note = NULL;
    g_edit_on = g_choice_on = g_loaded = g_net_bad = FALSE;
    g_consent = 0;
    g_msg[0] = g_und[0] = 0;
    g_hov_k = g_prs_k = -1;
    if (g_bdc) { SelectObject(g_bdc, g_bold); DeleteObject(g_bbmp); DeleteDC(g_bdc); g_bdc = NULL; g_bbmp = NULL; }
    if (g_br_field) { DeleteObject(g_br_field); g_br_field = NULL; }
    if (g_mg) { GdipDeleteGraphics(g_mg); g_mg = NULL; }
    if (g_mdc) { DeleteDC(g_mdc); g_mdc = NULL; }
    if (g_mbmp) { DeleteObject(g_mbmp); g_mbmp = NULL; }
    fonts_free();
    g_bw = g_bh = 0;
}
