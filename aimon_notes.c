// aimon_notes.c - 메모 and 바로가기 추천 on the PC (docs/SERVER.md "메모"; README "메모", "바로가기 추천").
//
//  메모. The bubble's 메모 opens the notes panel (the phone's NoteSheet in a desktop window: the list with check circles, reminder
//  chips, a composer; see "The 메모 panel" below). Every change is a job with a request id (kept until the server answers, so a retry
//  is never a second note) and is shown at once from the job queue (an added note is a "저장 중" row, a tick or a delete is drawn
//  before the server hears of it); the answer's view replaces the list, a refusal or a given-up retry takes the change back and
//  puts the typed text back. A worker reads the notes (while she is on this PC or the panel is open, once a minute and whenever
//  the long poll hears of a change) and, when a note's time has come, the UI thread shows a card beside her
//  with 완료 and 닫기. The device that shows the card tells the server (noteSet seen), so the phone does not show it
//  again. The time is the server's clock (every answer carries `now`), not this PC's.
//
//  바로가기 추천 (module `shortcut_tips`, default on). Every 3 seconds the foreground app's exe file name is looked up in a small
//  table of apps that have a web address of their own (aimon_notes_core.h: shortcuts are web addresses or Claude, so no other app
//  could be added); an app counts once per Korea day and nothing about any other app is kept. When such an app not among the
//  shortcuts was used on 5 of the last 7 days, one card a week at most asks "<앱>을(를) 바로가기에 넣을까요?": 넣기 saves it into the
//  first free slot as the bubble's "add this page" does (the settings file, which zsync.c puts into the account's `slots`),
//  괜찮아요 never suggests that app again. The counts live in "<settings>.apps" beside the settings file and are never uploaded.
//
// Threads: the UI thread owns every decision and the window; one worker does the calls (tailmon_call slot 3, which the quit aborts).
#include "common.h"
#include "aimon_theme.h"
#include "aimon_text.h"
#include "aimon_notes_core.h"
#include "aimon_cal.h"

#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <ole2.h>
#include <gdiplus.h>
#include "aimon_draw.h"
#include "aimon_empty.h"
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define NT_MAX        50
#define NT_JOBS       60
#define NT_POLL_MS    60000
#define NT_RETRY_MS   15000
#define NT_GIVEUP_MS  (30LL * 86400 * 1000)  // a change offline this long is given up (the connection never came back)
#define NT_LATE_MS    (12LL * 3600 * 1000)   // a note later than this when it is first seen is not announced (it was missed)
#define NT_SHOWN      24
#define NT_SLOT       4                       // tailmon_presence.c TP_PARCEL_SLOTS (3 is aimon_handoff.c's)
#define NT_TEXT       NT_MEMO                 // a 할 일 note (k 0): as long as a 메모장 note (the 200 cap went 2026-12-08)
#define NT_MEMO       10000                   // a note of either list (server NOTES_.TEXT / MEMO_TEXT): about five pages, far
                                              // past any note; the account's 200,000-byte document is the real bound
#define NT_ITEMS      (NT_MAX * 2)            // both lists, 50 each
#define NT_WIN_CLASS  L"AimonNoteWindow"
#define WM_NT_VIEW    (WM_APP + 1)            // the worker to the panel: a new list (or a failed first read)
#define WM_NT_FAIL    (WM_APP + 2)            // the worker to the panel: a change was refused or given up (g_fails)

// k: the list (0 할 일, 1 메모장); ord: its place in the user's order (the server's view already comes in that order)
// pin 0|1 and c 0..11 (the colour) come from a server that says feat >= 2 (else both stay 0); arc_at: when it went to the 보관함 (only a note
// of the 보관함 has it, the server's clock, ms)
typedef struct { char id[16]; WCHAR text[NT_MEMO + 1]; long long due; BOOL done, seen; int k, ord, pin, c; long long arc_at; } Note;
// JOB_MOVE: right after the note whose id is in text ("" = the top of its list); JOB_KIND: to the other list (JF_MEMO: to 메모장)
// JOB_PIN / JOB_COLOR / JOB_ARC (only queued while the server says feat >= 2): val = pin 0|1, the colour 0..11, archive 1 | restore 0
enum { JOB_ADD = 1, JOB_DONE, JOB_SEEN, JOB_REOPEN, JOB_SET, JOB_DEL, JOB_MOVE, JOB_KIND, JOB_PIN, JOB_COLOR, JOB_ARC };
#define JF_TEXT 1                             // JOB_SET changes the text
#define JF_DUE  2                             // JOB_SET changes the time (due 0 = none)
#define JF_MEMO 4                             // JOB_ADD: a 메모장 note; JOB_KIND: to 메모장 (else to 할 일)
#define JF_PIN  8                             // JOB_ADD: a pinned note (its colour is val)
// applied: the answer's view already holds this job's change (the panel's drawing from the queue skips it). An add names its
// note's id itself (the server takes it), so a note written offline can be ticked, changed or deleted before it reaches the
// server. made: when it was queued (this PC's clock), for the 30-day limit.
typedef struct { int op; char req[48]; char id[16]; char text[NT_MEMO * 3 + 8]; long long due, made; int flags, tries; BOOL applied; int val; } Job;
// A refused or given-up add / change, for the panel: words = the server's own words, empty = the connection message
typedef struct { char req[48]; WCHAR words[200]; BOOL gone; } NtFail;

static CRITICAL_SECTION g_cs;
static HANDLE g_ev, g_thread;
static volatile LONG g_stop, g_wake, g_want, g_fail, g_inited, g_open, g_load_fail;
#define NT_ARC        300                     // the 보관함 holds at most this many notes (the server's notesarc)
#define NT_HOLD       4                       // notes just archived, kept so an undo can show them again before the server answers
enum { NT_ARC_NONE = 0, NT_ARC_LOADING, NT_ARC_LOADED, NT_ARC_FAILED };
static volatile LONG g_feat;                  // the notes view's `feat`: 0 not known yet, 1 a server without pin / colour / archive, 2 with
static volatile LONG g_arcn;                  // the view's `arc`: how many notes the account has archived
static volatile LONG g_arc_state;             // NT_ARC_*: the worker fetches the 보관함 while it is NT_ARC_LOADING
static Note *g_arc;                           // the 보관함 (noteArc: NT_ARC + 1 slots, latest first), only while it is open; under g_cs
static int g_arc_n;
static Note g_hold[NT_HOLD];                  // the last notes archived from the list (undo); under g_cs
static int g_hold_n;
static HWND volatile g_post_wnd;              // the open panel: the worker posts WM_NT_VIEW / WM_NT_FAIL to it
static Job g_jobs[NT_JOBS];
static int g_njobs;
static NtFail g_fails[8];
static int g_nfails;
static WCHAR g_fail_text[200];                // the balloon's text for a change that failed while no panel was open
static Note g_notes[NT_ITEMS];
static int g_nnotes;
static BOOL g_loaded;
static long long g_off;                       // the server's clock minus this PC's (ms), from the last answer
static DWORD g_req_n;
static char g_acct[48];                       // the account the queue and the cached list belong to ("" = not known yet)
static volatile LONG g_offline;               // the last call for a queued change found no connection (the panel says so)
static WCHAR g_draft[NT_MEMO + 2];            // what was typed for a new note and not sent: kept for the next opening, and in the file (draft_commit); under g_cs
static char g_edraft_id[16];                  // the note whose edit was typed and not sent, and its text: kept the same way
static WCHAR g_edraft[NT_MEMO + 2];
// The draft also goes to the account (noteDraft: one draft, the one typed last, last write wins) and comes back from it, so another
// device shows it. g_synced is the text this PC last pushed or showed (in the file as dsync): the account's draft (g_rdraft, from the
// last answer) replaces the field only while the field still holds that, so text typed here is never overwritten. Under g_cs.
static WCHAR g_synced[NT_MEMO + 2];
static WCHAR g_rdraft[NT_MEMO + 2];
static BOOL g_rdraft_known;                   // an answer carried `draft` (a server without drafts never does)
static WCHAR g_push_text[NT_MEMO + 2];
static int g_push_k;
static BOOL g_push_pending;
static volatile LONG g_tab_saved;             // the panel's tab when it last closed (0 할 일, 1 메모장, 2 달력), kept in the file
static CRITICAL_SECTION g_file_cs;            // "<settings>.notes": one writer at a time

// UI thread
static char g_shown[NT_SHOWN][16];
static int g_shown_n;
static char g_card_id[16];                    // the note the card on screen is for

// ---------------------------------------------------------------------------
// Helpers

static long long local_utc_ms(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

// A number written by hand (the msvcrt of MinGW.org has no %lld).
static void put_ll(AimonBuf *b, long long v)
{
    char num[24];
    int n = 0;
    unsigned long long u = v < 0 ? 0 : (unsigned long long)v;
    do { num[n++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u && n < 23);
    while (n > 0) { char c[2] = {num[--n], 0}; aimon_buf_str(b, c); }
}

static void make_req(char *out, size_t cch)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    snprintf(out, cch, "pc%08lx%08lx%04lx%04lx", (unsigned long)GetTickCount(), (unsigned long)q.LowPart,
             (unsigned long)(++g_req_n & 0xffff), (unsigned long)(GetCurrentProcessId() & 0xffff));
}

// A new note's id, as the server writes them (n + 8 hex): from the system's random source (RtlGenRandom), else the clocks.
static void new_note_id(char *out, size_t cch)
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
    snprintf(out, cch, "n%08lx", v & 0xffffffffUL);
}

static void notes_save(void);

// UTF-8 -> UTF-16 into cch units; a longer text keeps its start (an emoji is two units, the server counts it as one).
static void u8_to_w(const char *s, WCHAR *out, int cch)
{
    int n = s ? MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0) : 0;
    out[0] = 0;
    if (n <= 0) return;
    if (n <= cch) { if (MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cch) <= 0) out[0] = 0; }
    else {
        WCHAR *all = (WCHAR *)malloc(sizeof(WCHAR) * (size_t)n);
        if (all && MultiByteToWideChar(CP_UTF8, 0, s, -1, all, n) > 0) {
            lstrcpynW(out, all, cch);
            if (cch > 1 && out[cch - 2] >= 0xD800 && out[cch - 2] <= 0xDBFF) out[cch - 2] = 0;   // half an emoji
        }
        free(all);
    }
    out[cch - 1] = 0;
}

// Memory that held the notes' text or the identity, zeroed before it is freed (the compiler may not drop these stores).
static void wipe(void *p, size_t n)
{
    volatile unsigned char *b = (volatile unsigned char *)p;
    while (n--) *b++ = 0;
}

// Queues a change; its request id goes into req (48 bytes) when given. FALSE: the queue is full. The queue is kept in
// "<settings>.notes", so a change made offline (or before a restart) goes out when the server can be reached.
static BOOL queue_job_val(int op, const char *id, const char *text, long long due, int flags, int val, char *req)
{
    Job j;
    BOOL ok;
    ZeroMemory(&j, sizeof(j));
    j.op = op;
    j.val = val;
    make_req(j.req, sizeof(j.req));
    if (id) snprintf(j.id, sizeof(j.id), "%s", id);
    else if (op == JOB_ADD) new_note_id(j.id, sizeof(j.id));
    if (text) snprintf(j.text, sizeof(j.text), "%s", text);
    j.due = due;
    j.flags = flags;
    j.made = local_utc_ms();
    EnterCriticalSection(&g_cs);
    ok = g_njobs < NT_JOBS;
    if (ok) g_jobs[g_njobs++] = j;
    LeaveCriticalSection(&g_cs);
    if (ok) notes_save();
    if (ok && req) snprintf(req, 48, "%s", j.req);
    if (g_ev) SetEvent(g_ev);
    return ok;
}

static BOOL queue_job_ex(int op, const char *id, const char *text, long long due, int flags, char *req)
{
    return queue_job_val(op, id, text, due, flags, 0, req);
}

static void queue_job(int op, const char *id, const char *text, long long due)
{
    queue_job_ex(op, id, text, due, 0, NULL);
}

static const char *skip_ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

// The items of a notes view or of a noteArc answer (the JSON array at `items`) into out, at most cap; the count. pin / c / arc are
// read when present (a server without them never sends them: 0).
static int parse_note_items(const char *items, Note *out, int cap)
{
    const char *p;
    int n = 0;
    if (!items || *items != '[') return 0;
    for (p = skip_ws(items + 1); p && *p == '{' && n < cap; p = skip_ws(p)) {
        const char *next = tailmon_jskip(p), *f;
        AimonBuf b = {0};
        if (!next) break;
        f = tailmon_jfind(p, "id");
        b.failed = FALSE;
        if (f && tailmon_jstr(f, &b) && b.p && strlen(b.p) < sizeof(out[n].id)) snprintf(out[n].id, sizeof(out[n].id), "%s", b.p);
        free(b.p);
        b.p = NULL; b.len = b.cap = 0;
        f = tailmon_jfind(p, "text");
        if (f && tailmon_jstr(f, &b) && b.p) u8_to_w(b.p, out[n].text, NT_MEMO + 1);
        free(b.p);
        out[n].due = tailmon_jnum(tailmon_jfind(p, "due"));
        out[n].k = tailmon_jnum(tailmon_jfind(p, "k")) == 1 ? 1 : 0;
        out[n].ord = (int)tailmon_jnum(tailmon_jfind(p, "ord"));
        f = tailmon_jfind(p, "done");
        out[n].done = f && tailmon_jnum(f) > 0;
        f = tailmon_jfind(p, "seen");
        out[n].seen = f && tailmon_jnum(f) > 0;
        f = tailmon_jfind(p, "pin");
        out[n].pin = f && tailmon_jnum(f) == 1 ? 1 : 0;
        f = tailmon_jfind(p, "c");
        out[n].c = f ? nc_color_clamp(tailmon_jnum(f)) : 0;
        f = tailmon_jfind(p, "arc");
        out[n].arc_at = f ? tailmon_jnum(f) : 0;
        if (out[n].id[0]) ++n;
        else ZeroMemory(&out[n], sizeof(out[n]));
        p = skip_ws(next);
        if (p && *p == ',') p = skip_ws(p + 1);
    }
    return n;
}

// The notes view (an answer's `v`, as noteAdd / noteSet / notes give it) -> the cache and the server's clock. applied: the job at
// the head of the queue made this answer; it is marked in the same step, so the panel never draws its change twice. `feat` and `arc`
// (the count of archived notes) are read too: a view without `feat` is a server that has no pin, colour or archive (feat 1).
static BOOL read_view(const char *v, BOOL applied)
{
    HWND post;
    const char *items = tailmon_jfind(v, "items"), *f;
    long long now = tailmon_jnum(tailmon_jfind(v, "now"));
    Note *fresh;
    int n;

    if (!items || *items != '[') return FALSE;
    fresh = (Note *)calloc(NT_ITEMS, sizeof(Note));
    if (!fresh) return FALSE;
    n = parse_note_items(items, fresh, NT_ITEMS);
    f = tailmon_jfind(v, "feat");
    InterlockedExchange(&g_feat, f && tailmon_jnum(f) >= 2 ? 2 : 1);
    f = tailmon_jfind(v, "arc");
    InterlockedExchange(&g_arcn, f && tailmon_jnum(f) > 0 ? (LONG)tailmon_jnum(f) : 0);
    {
        BOOL changed;
        EnterCriticalSection(&g_cs);
        changed = !g_loaded || n != g_nnotes || memcmp(g_notes, fresh, sizeof(Note) * (size_t)n) != 0;
        memcpy(g_notes, fresh, sizeof(g_notes));
        g_nnotes = n;
        g_loaded = TRUE;
        if (now > 0) g_off = now - local_utc_ms();
        if (applied && g_njobs > 0) g_jobs[0].applied = TRUE;
        LeaveCriticalSection(&g_cs);
        if (changed) notes_save();   // the list this PC shows while offline or right after a start
    }
    free(fresh);
    {
        const char *d = tailmon_jfind(v, "draft");
        if (d) {   // {k, text, at, by} or null
            AimonBuf b = {0};
            WCHAR *tmp = (WCHAR *)calloc(NT_MEMO + 2, sizeof(WCHAR));
            if (tmp) {
                if (*d == '{') {
                    const char *t = tailmon_jfind(d, "text");
                    if (t && tailmon_jstr(t, &b) && b.p) u8_to_w(b.p, tmp, NT_MEMO + 1);
                }
                EnterCriticalSection(&g_cs);
                lstrcpynW(g_rdraft, tmp, NT_MEMO + 2);
                g_rdraft_known = TRUE;
                LeaveCriticalSection(&g_cs);
                free(tmp);
            }
            free(b.p);
        }
    }
    InterlockedExchange(&g_load_fail, 0);
    post = g_post_wnd;
    if (post) PostMessageW(post, WM_NT_VIEW, 0, 0);
    return TRUE;
}

// ---------------------------------------------------------------------------
// "<settings>.notes": the queue of changes not yet answered and the last list, so notes written offline survive a restart and
// go out when the server can be reached, and the panel shows the notes with no connection. Text lines (any build reads them):
//   aimon-notes 1 / acct <account> / off <ms> / tab <0|1> / draft <utf8 hex> / dsync <utf8 hex> / edraft <note id> <utf8 hex> / note <id> <due> <done> <seen> <utf8 hex> <k> <ord>
//   job <op> <req> <id or -> <due> <flags> <made> <utf8 hex>
//   feat <1|2> / arcn <n>   (the server's `feat` and the count of archived notes, so the offline panel knows what it may show)
// (k and ord came later: a file without them reads as 할 일 in the server's order. pin and c, after ord, came with feat 2, and a job's
// val after its text: a file without them reads as not pinned, no colour, val 0. A file of this build is read by an older one too:
// it never reads a word past the ones it knows, and a JOB_PIN / JOB_COLOR / JOB_ARC line is dropped there, as an unknown op.)

static BOOL notes_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path(), *dot = wcsrchr(ini, L'.'), *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (!stem || stem + 7 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".notes", 7);
    return TRUE;
}

static void put_hex(AimonBuf *b, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    char two[3] = {0, 0, 0};
    if (!*s) { aimon_buf_str(b, "-"); return; }
    for (; *s; ++s) {
        two[0] = hex[((unsigned char)*s) >> 4];
        two[1] = hex[((unsigned char)*s) & 15];
        aimon_buf_str(b, two);
    }
}

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static void get_hex(const char *s, char *out, size_t cch)
{
    size_t n = 0;
    while (s && hexval(s[0]) >= 0 && hexval(s[1]) >= 0 && n + 1 < cch) {
        out[n++] = (char)(hexval(s[0]) * 16 + hexval(s[1]));
        s += 2;
    }
    out[n] = 0;
}

// The next space-separated word of a line (moves *p past it); "" at the end.
static void word(const char **p, char *out, size_t cch)
{
    size_t n = 0;
    while (**p == ' ') ++*p;
    while (**p && **p != ' ' && **p != '\r' && **p != '\n') { if (n + 1 < cch) out[n++] = **p; ++*p; }
    out[n] = 0;
}

static long long word_ll(const char **p)
{
    char w[24];
    long long v = 0;
    const char *s;
    word(p, w, sizeof(w));
    for (s = w; *s >= '0' && *s <= '9'; ++s) v = v * 10 + (*s - '0');
    return v;
}

static void notes_save(void)
{
    WCHAR path[APP_PATH_MAX], tmp[APP_PATH_MAX + 8];
    AimonBuf b = {0};
    Note *notes;
    Job *jobs;
    int nn, nj, i;
    char acct[48], eid[16], utf8[NT_MEMO * 3 + 8];
    long long off;
    BOOL loaded;
    HANDLE f;
    DWORD wrote = 0;

    if (!g_inited || !notes_path(path, APP_PATH_MAX)) return;
    notes = (Note *)malloc(sizeof(g_notes));
    jobs = (Job *)malloc(sizeof(g_jobs));
    if (!notes || !jobs) { free(notes); free(jobs); return; }
    EnterCriticalSection(&g_file_cs);
    EnterCriticalSection(&g_cs);
    nn = g_nnotes;
    memcpy(notes, g_notes, sizeof(Note) * (size_t)nn);
    nj = g_njobs;
    memcpy(jobs, g_jobs, sizeof(Job) * (size_t)nj);
    snprintf(acct, sizeof(acct), "%s", g_acct);
    off = g_off;
    loaded = g_loaded;
    LeaveCriticalSection(&g_cs);
    aimon_buf_str(&b, "aimon-notes 1\nacct ");
    aimon_buf_str(&b, acct[0] ? acct : "-");
    aimon_buf_str(&b, "\noff ");
    aimon_buf_str(&b, off < 0 ? "-" : "");
    put_ll(&b, off < 0 ? -off : off);
    aimon_buf_str(&b, g_tab_saved == 2 ? "\ntab 2\n" : g_tab_saved ? "\ntab 1\n" : "\ntab 0\n");
    if (g_feat) { aimon_buf_str(&b, g_feat >= 2 ? "feat 2\narcn " : "feat 1\narcn "); put_ll(&b, g_arcn); aimon_buf_str(&b, "\n"); }
    // what was typed and not sent (the new note, and an edit of a note), so a crash or a restart keeps it
    EnterCriticalSection(&g_cs);
    if (WideCharToMultiByte(CP_UTF8, 0, g_draft, -1, utf8, sizeof(utf8), NULL, NULL) <= 0) utf8[0] = 0;
    LeaveCriticalSection(&g_cs);
    if (utf8[0]) { aimon_buf_str(&b, "draft "); put_hex(&b, utf8); aimon_buf_str(&b, "\n"); }
    EnterCriticalSection(&g_cs);
    if (WideCharToMultiByte(CP_UTF8, 0, g_synced, -1, utf8, sizeof(utf8), NULL, NULL) <= 0) utf8[0] = 0;
    LeaveCriticalSection(&g_cs);
    if (utf8[0]) { aimon_buf_str(&b, "dsync "); put_hex(&b, utf8); aimon_buf_str(&b, "\n"); }
    EnterCriticalSection(&g_cs);
    if (WideCharToMultiByte(CP_UTF8, 0, g_edraft, -1, utf8, sizeof(utf8), NULL, NULL) <= 0) utf8[0] = 0;
    snprintf(eid, sizeof(eid), "%s", g_edraft_id);
    LeaveCriticalSection(&g_cs);
    if (utf8[0] && eid[0]) {
        aimon_buf_str(&b, "edraft ");
        aimon_buf_str(&b, eid);
        aimon_buf_str(&b, " ");
        put_hex(&b, utf8);
        aimon_buf_str(&b, "\n");
    }
    for (i = 0; loaded && i < nn; ++i) {
        aimon_buf_str(&b, "note ");
        aimon_buf_str(&b, notes[i].id);
        aimon_buf_str(&b, " ");
        put_ll(&b, notes[i].due);
        aimon_buf_str(&b, notes[i].done ? " 1" : " 0");
        aimon_buf_str(&b, notes[i].seen ? " 1 " : " 0 ");
        if (WideCharToMultiByte(CP_UTF8, 0, notes[i].text, -1, utf8, sizeof(utf8), NULL, NULL) <= 0) utf8[0] = 0;
        put_hex(&b, utf8);
        aimon_buf_str(&b, notes[i].k ? " 1 " : " 0 ");
        put_ll(&b, notes[i].ord);
        aimon_buf_str(&b, notes[i].pin ? " 1 " : " 0 ");
        put_ll(&b, notes[i].c);
        aimon_buf_str(&b, "\n");
    }
    if (loaded && nn == 0) aimon_buf_str(&b, "empty\n");   // a known empty list, not an unknown one
    for (i = 0; i < nj; ++i) {
        char op[4];
        if (jobs[i].applied) continue;
        snprintf(op, sizeof(op), "%d", jobs[i].op);
        aimon_buf_str(&b, "job ");
        aimon_buf_str(&b, op);
        aimon_buf_str(&b, " ");
        aimon_buf_str(&b, jobs[i].req);
        aimon_buf_str(&b, " ");
        aimon_buf_str(&b, jobs[i].id[0] ? jobs[i].id : "-");
        aimon_buf_str(&b, " ");
        put_ll(&b, jobs[i].due);
        snprintf(op, sizeof(op), "%d", jobs[i].flags & 15);
        aimon_buf_str(&b, " ");
        aimon_buf_str(&b, op);
        aimon_buf_str(&b, " ");
        put_ll(&b, jobs[i].made);
        aimon_buf_str(&b, " ");
        put_hex(&b, jobs[i].text);
        aimon_buf_str(&b, " ");
        put_ll(&b, jobs[i].val);
        aimon_buf_str(&b, "\n");
    }
    free(notes);
    free(jobs);
    if (!b.failed && b.p) {
        _snwprintf(tmp, APP_PATH_MAX + 8, L"%ls.tmp", path);
        tmp[APP_PATH_MAX + 7] = 0;
        f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            BOOL ok = WriteFile(f, b.p, (DWORD)b.len, &wrote, NULL) && wrote == (DWORD)b.len;
            CloseHandle(f);
            if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp);
        }
    }
    LeaveCriticalSection(&g_file_cs);
    if (b.p) wipe(b.p, b.len);
    free(b.p);
}

// At the start (before the worker runs): the queue and the list of the account this PC is signed in to.
static void notes_load(void)
{
    WCHAR path[APP_PATH_MAX];
    HANDLE f;
    LARGE_INTEGER size;
    char *text, *line, *next;
    DWORD got = 0;
    AimonId id;
    BOOL signed_in = aimon_identity(&id) && id.account[0], mine = FALSE, any_note = FALSE;
    static char s_hex[NT_MEMO * 6 + 16], s_utf8[NT_MEMO * 3 + 8];   // one call, at the start

    if (!notes_path(path, APP_PATH_MAX)) goto done;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) goto done;
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 || size.QuadPart > 16 * 1024 * 1024 ||   // full lists and queue: ~10 MB
        !(text = (char *)malloc((size_t)size.QuadPart + 1))) {
        CloseHandle(f);
        goto done;
    }
    if (!ReadFile(f, text, (DWORD)size.QuadPart, &got, NULL)) got = 0;
    CloseHandle(f);
    text[got] = 0;
    if (strncmp(text, "aimon-notes 1", 13) != 0) { free(text); goto done; }
    for (line = text; line && *line; line = next) {
        const char *p = line;
        char kind[8];
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        word(&p, kind, sizeof(kind));
        if (!strcmp(kind, "acct")) {
            char a[48];
            word(&p, a, sizeof(a));
            if (strcmp(a, "-") != 0) snprintf(g_acct, sizeof(g_acct), "%s", a);
            mine = !signed_in || !g_acct[0] || strcmp(g_acct, id.account) == 0;   // "-": queued before the account was known
            if (!mine) { app_log(L"notes: the file is another account's: not used"); g_acct[0] = 0; break; }
        } else if (!strcmp(kind, "off")) {
            BOOL neg;
            while (*p == ' ') ++p;
            neg = *p == '-';
            if (neg) ++p;
            g_off = word_ll(&p);
            if (neg) g_off = -g_off;
        } else if (!strcmp(kind, "tab")) {
            { long long tv = word_ll(&p); g_tab_saved = tv == 1 ? 1 : tv == 2 ? 2 : 0; }
        } else if (!strcmp(kind, "feat")) {
            g_feat = word_ll(&p) >= 2 ? 2 : 1;
        } else if (!strcmp(kind, "arcn")) {
            g_arcn = (LONG)word_ll(&p);
        } else if (!strcmp(kind, "draft")) {
            word(&p, s_hex, sizeof(s_hex));
            get_hex(s_hex, s_utf8, sizeof(s_utf8));
            u8_to_w(s_utf8, g_draft, NT_MEMO + 1);
        } else if (!strcmp(kind, "dsync")) {
            word(&p, s_hex, sizeof(s_hex));
            get_hex(s_hex, s_utf8, sizeof(s_utf8));
            u8_to_w(s_utf8, g_synced, NT_MEMO + 1);
        } else if (!strcmp(kind, "edraft")) {
            word(&p, g_edraft_id, sizeof(g_edraft_id));
            word(&p, s_hex, sizeof(s_hex));
            get_hex(s_hex, s_utf8, sizeof(s_utf8));
            u8_to_w(s_utf8, g_edraft, NT_MEMO + 1);
        } else if (!strcmp(kind, "empty")) {
            any_note = TRUE;
        } else if (!strcmp(kind, "note") && g_nnotes < NT_ITEMS) {
            Note *n = &g_notes[g_nnotes];
            char flag[4];
            ZeroMemory(n, sizeof(*n));
            word(&p, n->id, sizeof(n->id));
            n->due = word_ll(&p);
            word(&p, flag, sizeof(flag)); n->done = flag[0] == '1';
            word(&p, flag, sizeof(flag)); n->seen = flag[0] == '1';
            word(&p, s_hex, sizeof(s_hex));
            get_hex(s_hex, s_utf8, sizeof(s_utf8));
            u8_to_w(s_utf8, n->text, NT_MEMO + 1);
            n->k = word_ll(&p) == 1 ? 1 : 0;
            n->ord = (int)word_ll(&p);
            n->pin = word_ll(&p) == 1 ? 1 : 0;
            n->c = nc_color_clamp(word_ll(&p));
            if (n->id[0] == 'n') { ++g_nnotes; any_note = TRUE; }
        } else if (!strcmp(kind, "job") && g_njobs < NT_JOBS) {
            Job *j = &g_jobs[g_njobs];
            char w[48];
            ZeroMemory(j, sizeof(*j));
            word(&p, w, sizeof(w)); j->op = atoi(w);
            word(&p, j->req, sizeof(j->req));
            word(&p, j->id, sizeof(j->id));
            if (!strcmp(j->id, "-")) j->id[0] = 0;
            j->due = word_ll(&p);
            word(&p, w, sizeof(w)); j->flags = atoi(w) & 15;
            j->made = word_ll(&p);
            if (j->made <= 0) j->made = local_utc_ms();
            word(&p, s_hex, sizeof(s_hex));
            if (strcmp(s_hex, "-") != 0) get_hex(s_hex, j->text, sizeof(j->text));
            j->val = (int)word_ll(&p);
            if (j->op >= JOB_ADD && j->op <= JOB_ARC && j->req[0] && (j->op == JOB_ADD ? j->text[0] != 0 : j->id[0] != 0)) ++g_njobs;
        }
    }
    free(text);
    if (!mine) { g_nnotes = 0; g_njobs = 0; g_off = 0; }
    else {
        g_loaded = any_note;
        if (g_njobs) app_log(L"notes: %d change(s) from the last run wait to go out", g_njobs);
    }
done:
    wipe(&id, sizeof(id));
}

// The queue and the cached list belong to one account: another sign-in drops them, so nothing goes to the wrong account.
// FALSE: not signed in (everything waits).
static BOOL account_ready(void)
{
    AimonId id;
    BOOL ok = aimon_identity(&id) && id.email[0] && id.account[0], changed = FALSE;
    int dropped = 0;
    if (ok) {
        EnterCriticalSection(&g_cs);
        if (strcmp(g_acct, id.account) != 0) {
            if (g_acct[0]) {
                dropped = g_njobs;
                g_njobs = 0;
                g_nnotes = 0;
                g_loaded = FALSE;
                g_feat = 0;
                g_arcn = 0;
                g_hold_n = 0;
                free(g_arc);   // another account's archive
                g_arc = NULL;
                g_arc_n = 0;
                g_arc_state = NT_ARC_NONE;
                g_draft[0] = g_edraft[0] = g_edraft_id[0] = g_synced[0] = g_rdraft[0] = g_push_text[0] = 0;   // another account's text
                g_rdraft_known = g_push_pending = FALSE;
            }
            snprintf(g_acct, sizeof(g_acct), "%s", id.account);
            changed = TRUE;
        }
        LeaveCriticalSection(&g_cs);
    }
    wipe(&id, sizeof(id));
    if (changed) {
        HWND post = g_post_wnd;
        if (dropped) app_log(L"notes: another account signed in: %d change(s) of the last one dropped", dropped);
        notes_save();
        if (post) PostMessageW(post, WM_NT_VIEW, 0, 0);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// The worker

enum { JR_RETRY = 0, JR_OK, JR_REFUSED };

// The server took a JOB_ARC or a JOB_DEL: the 보관함 that is open follows at once (a note archived leads it, one restored or deleted
// leaves it), so it needs no new noteArc. Called before read_view drops the archived note from the list.
static void arc_answered(const Job *j)
{
    int i;
    EnterCriticalSection(&g_cs);
    if (g_arc) {
        for (i = 0; i < g_arc_n; ++i) if (strcmp(g_arc[i].id, j->id) == 0) break;
        if (i < g_arc_n && (j->op == JOB_DEL || !j->val)) {
            memmove(g_arc + i, g_arc + i + 1, sizeof(Note) * (size_t)(g_arc_n - i - 1));
            --g_arc_n;
            ZeroMemory(&g_arc[g_arc_n], sizeof(Note));
        } else if (i >= g_arc_n && j->op == JOB_ARC && j->val) {
            int at;
            for (at = 0; at < g_nnotes; ++at) if (strcmp(g_notes[at].id, j->id) == 0) break;
            if (at < g_nnotes) {
                if (g_arc_n >= NT_ARC) --g_arc_n;
                memmove(g_arc + 1, g_arc, sizeof(Note) * (size_t)g_arc_n);
                g_arc[0] = g_notes[at];
                g_arc[0].pin = 0;
                g_arc[0].due = 0;
                g_arc[0].done = FALSE;
                g_arc[0].arc_at = local_utc_ms() + g_off;
                ++g_arc_n;
            }
        }
    }
    LeaveCriticalSection(&g_cs);
}

// The worker asks the server for the 보관함 (noteArc): into its own buffer, up to NT_ARC notes, kept until notes_arc_close().
// FALSE: no answer (an older server, or no connection): the state is NT_ARC_FAILED and the panel is told.
static BOOL do_arc(void)
{
    char why[200], req[48], *v;
    AimonBuf args = {0};
    Note *fresh;
    int n = 0;
    BOOL ok = FALSE;
    HWND post;

    make_req(req, sizeof(req));
    aimon_buf_json(&args, req);
    v = args.failed ? NULL : tailmon_call("noteArc", args.p, NT_SLOT, why, sizeof(why));
    free(args.p);
    fresh = v ? (Note *)calloc(NT_ARC + 1, sizeof(Note)) : NULL;
    if (fresh) {
        const char *items = tailmon_jfind(v, "items");
        if (items && *items == '[') { n = parse_note_items(items, fresh, NT_ARC); ok = TRUE; }
    }
    EnterCriticalSection(&g_cs);
    if (g_arc_state == NT_ARC_LOADING) {   // still wanted (the panel did not close meanwhile)
        if (ok) {
            free(g_arc);
            g_arc = fresh;
            g_arc_n = n;
            fresh = NULL;
            g_arc_state = NT_ARC_LOADED;
        } else {
            g_arc_state = NT_ARC_FAILED;
        }
    }
    LeaveCriticalSection(&g_cs);
    free(fresh);
    free(v);
    post = g_post_wnd;
    if (post) PostMessageW(post, WM_NT_VIEW, 0, 0);
    return ok;
}

// One call. JR_REFUSED: the server will never take it (invalid_argument, busy, not_found); why holds its words.
static int do_job(const Job *j, char *why, int cch)
{
    AimonBuf args = {0};
    char *v = NULL;
    const char *fn = j->op == JOB_ADD ? "noteAdd" : j->op == JOB_DEL ? "noteDel" : "noteSet";

    why[0] = 0;
    aimon_buf_json(&args, j->req);
    aimon_buf_str(&args, ",");
    if (j->op == JOB_ADD) {
        aimon_buf_json(&args, j->text);
        aimon_buf_str(&args, ",");
        put_ll(&args, j->due);
        aimon_buf_str(&args, ",");
        if (j->id[0]) aimon_buf_json(&args, j->id);   // the id this PC already shows it under
        else aimon_buf_str(&args, "null");
        aimon_buf_str(&args, (j->flags & JF_MEMO) ? ",1" : ",0");   // the list
        if (g_feat >= 2 && ((j->flags & JF_PIN) || j->val)) {   // pin, c: only to a server that knows them
            aimon_buf_str(&args, (j->flags & JF_PIN) ? ",1," : ",0,");
            put_ll(&args, nc_color_clamp(j->val));
        }
    } else {
        aimon_buf_json(&args, j->id);
        if (j->op == JOB_DEL) {
        } else if (j->op == JOB_SET) {
            BOOL first = TRUE;
            aimon_buf_str(&args, ",{");
            if (j->flags & JF_TEXT) { aimon_buf_str(&args, "\"text\":"); aimon_buf_json(&args, j->text); first = FALSE; }
            if (j->flags & JF_DUE) { aimon_buf_str(&args, first ? "\"due\":" : ",\"due\":"); put_ll(&args, j->due); }
            aimon_buf_str(&args, "}");
        } else if (j->op == JOB_MOVE) {
            aimon_buf_str(&args, ",{\"after\":");
            aimon_buf_json(&args, j->text);
            aimon_buf_str(&args, "}");
        } else if (j->op == JOB_KIND) {
            aimon_buf_str(&args, (j->flags & JF_MEMO) ? ",{\"k\":1}" : ",{\"k\":0}");
        } else if (j->op == JOB_PIN) {
            aimon_buf_str(&args, j->val ? ",{\"pin\":1}" : ",{\"pin\":0}");
        } else if (j->op == JOB_COLOR) {
            aimon_buf_str(&args, ",{\"c\":");
            put_ll(&args, nc_color_clamp(j->val));
            aimon_buf_str(&args, "}");
        } else if (j->op == JOB_ARC) {
            aimon_buf_str(&args, j->val ? ",{\"arc\":1}" : ",{\"arc\":0}");
        } else {
            aimon_buf_str(&args, j->op == JOB_DONE ? ",{\"done\":1}" : j->op == JOB_REOPEN ? ",{\"done\":0}" : ",{\"seen\":1}");
        }
    }
    v = args.failed ? NULL : tailmon_call(fn, args.p, NT_SLOT, why, cch);
    free(args.p);
    if (v) {
        if (j->op == JOB_ADD && j->id[0]) {   // the server chose another id (only if ours was taken): later changes follow it
            AimonBuf got = {0};
            const char *f = tailmon_jfind(v, "id");
            if (f && tailmon_jstr(f, &got) && got.p && got.p[0] == 'n' && strlen(got.p) < sizeof(j->id) && strcmp(got.p, j->id) != 0) {
                int i;
                EnterCriticalSection(&g_cs);
                for (i = 1; i < g_njobs; ++i) {
                    if (strcmp(g_jobs[i].id, j->id) == 0) snprintf(g_jobs[i].id, sizeof(g_jobs[i].id), "%s", got.p);
                    if (g_jobs[i].op == JOB_MOVE && strcmp(g_jobs[i].text, j->id) == 0) snprintf(g_jobs[i].text, sizeof(g_jobs[i].text), "%s", got.p);
                }
                LeaveCriticalSection(&g_cs);
            }
            free(got.p);
        }
        if (j->op == JOB_ARC || j->op == JOB_DEL) arc_answered(j);   // the 보관함 on show follows (before the view drops the note)
        read_view(v, TRUE);
        free(v);
        return JR_OK;
    }
    if (strstr(why, "invalid_argument") || strstr(why, "busy:") || strstr(why, "not_found")) return JR_REFUSED;   // never retried
    return JR_RETRY;
}

// The draft goes up (the worker, between changes): a refusal or an old server ends it, a lost connection tries again.
static BOOL draft_push(void)
{
    WCHAR *text = (WCHAR *)malloc((NT_MEMO + 2) * sizeof(WCHAR));
    char *utf8 = (char *)malloc(NT_MEMO * 3 + 8), why[200], *v;
    AimonBuf args = {0};
    int k;
    BOOL sent = FALSE;

    if (!text || !utf8) { free(text); free(utf8); return FALSE; }
    EnterCriticalSection(&g_cs);
    lstrcpynW(text, g_push_text, NT_MEMO + 2);
    k = g_push_k;
    g_push_pending = FALSE;
    LeaveCriticalSection(&g_cs);
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, NT_MEMO * 3 + 8, NULL, NULL) <= 0) utf8[0] = 0;
    put_ll(&args, k);
    aimon_buf_str(&args, ",");
    aimon_buf_json(&args, utf8);
    v = args.failed ? NULL : tailmon_call("noteDraft", args.p, NT_SLOT, why, sizeof(why));
    free(args.p);
    if (v) {
        sent = TRUE;
        free(v);
    } else if (!strstr(why, "invalid_argument") && !strstr(why, "busy:") && !strstr(why, "unknown") && !strstr(why, "not_found")) {
        EnterCriticalSection(&g_cs);   // lost connection: again, unless a newer text is waiting
        if (!g_push_pending) { lstrcpynW(g_push_text, text, NT_MEMO + 2); g_push_k = k; g_push_pending = TRUE; }
        LeaveCriticalSection(&g_cs);
    }
    if (sent) {
        EnterCriticalSection(&g_cs);
        lstrcpynW(g_synced, text, NT_MEMO + 2);
        LeaveCriticalSection(&g_cs);
        notes_save();
    }
    free(text);
    free(utf8);
    return sent;
}

static BOOL do_poll(void)
{
    char why[200], *v = tailmon_call("notes", "", NT_SLOT, why, sizeof(why));
    BOOL ok = v && read_view(v, FALSE);
    free(v);
    if (!ok) {
        HWND post = g_post_wnd;
        InterlockedExchange(&g_load_fail, 1);
        if (post) PostMessageW(post, WM_NT_VIEW, 0, 0);
    }
    return ok;
}

// A change the server refused (words from its message) or the retries gave up on (words empty). An add or a change goes to the
// open panel, which takes it back from its list and puts the text back; with no panel a balloon says it.
static void job_failed(const Job *j, const char *why, BOOL refused)
{
    HWND post = g_post_wnd;
    const char *words = NULL;
    BOOL gone = refused && strstr(why, "not_found") != NULL, panel = j->op == JOB_ADD || j->op == JOB_SET;
    WCHAR text[200];

    text[0] = 0;
    if (refused) {
        const char *p = strstr(why, "invalid_argument: ");
        if (p) words = p + 18;
        else if ((p = strstr(why, "busy: ")) != NULL) words = p + 6;
    }
    if (words && MultiByteToWideChar(CP_UTF8, 0, words, -1, text, 200) <= 0) text[0] = 0;
    text[199] = 0;
    if (refused) {   // the list may be out of date (a note gone elsewhere): read it again
        InterlockedExchange(&g_wake, 1);
        if (g_ev) SetEvent(g_ev);
    }
    if (panel && post) {
        EnterCriticalSection(&g_cs);
        if (g_nfails < 8) {
            snprintf(g_fails[g_nfails].req, sizeof(g_fails[0].req), "%s", j->req);
            lstrcpynW(g_fails[g_nfails].words, text, 200);
            g_fails[g_nfails].gone = gone;
            ++g_nfails;
        }
        LeaveCriticalSection(&g_cs);
        PostMessageW(post, WM_NT_FAIL, 0, 0);
        return;
    }
    if (post) PostMessageW(post, WM_NT_VIEW, 0, 0);   // a tick or a delete that did not hold: the list comes back as the server has it
    if (gone && !panel) return;
    EnterCriticalSection(&g_cs);
    lstrcpynW(g_fail_text, text, 200);
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_fail, 1);
}

// The panel redraws when the offline state changes (its rows and head say "연결되면 저장돼요").
static void set_offline(BOOL off)
{
    HWND post = g_post_wnd;
    if (InterlockedExchange(&g_offline, off ? 1 : 0) != (off ? 1 : 0) && post) PostMessageW(post, WM_NT_VIEW, 0, 0);
}

// A queued change waits for the connection: never given up for that (only a refusal or 30 days take it off). Tries 1, 2, 3, 4+:
// again after 5, 10, 20, 30 s; any answer from the server (a poll) sends it at once.
static DWORD WINAPI notes_worker(LPVOID param)
{
    DWORD poll_at = 0, retry_at = 0, draft_at = 0;
    BOOL polled = FALSE;
    (void)param;
    while (!g_stop) {
        DWORD now;
        Job job;
        BOOL have = FALSE;

        WaitForSingleObject(g_ev, 5000);
        if (g_stop) break;
        now = GetTickCount();
        if ((long)(now - retry_at) >= 0) {
            EnterCriticalSection(&g_cs);
            if (g_njobs) { job = g_jobs[0]; have = TRUE; }
            LeaveCriticalSection(&g_cs);
        }
        if (have && !account_ready()) {   // signed out: the queue waits, kept in the file
            retry_at = GetTickCount() + NT_RETRY_MS;
            have = FALSE;
        } else if (have) {
            EnterCriticalSection(&g_cs);   // account_ready may have dropped another account's queue
            have = g_njobs > 0 && strcmp(g_jobs[0].req, job.req) == 0;
            LeaveCriticalSection(&g_cs);
        }
        if (have) {
            char why[256];
            int res = do_job(&job, why, sizeof(why)), tries = 0;
            BOOL done = FALSE, expired = res == JR_RETRY && local_utc_ms() - job.made > NT_GIVEUP_MS;
            EnterCriticalSection(&g_cs);
            if (g_njobs > 0 && strcmp(g_jobs[0].req, job.req) == 0) {
                if (res != JR_RETRY || expired) {
                    memmove(g_jobs, g_jobs + 1, sizeof(g_jobs[0]) * (size_t)(g_njobs - 1));
                    --g_njobs;
                    done = TRUE;
                } else {
                    tries = ++g_jobs[0].tries;
                }
            }
            LeaveCriticalSection(&g_cs);
            if (res == JR_RETRY && !expired) {   // the same request id goes again
                retry_at = GetTickCount() + (tries <= 1 ? 5000 : tries == 2 ? 10000 : tries == 3 ? 20000 : 30000);
                set_offline(TRUE);
                if (tries == 1) app_log(L"notes: a change waits for the connection (%hs)", why);
            } else {
                set_offline(FALSE);
            }
            if (done) notes_save();
            if (done && res != JR_OK) job_failed(&job, why, res == JR_REFUSED);
            else if (done && g_post_wnd) PostMessageW(g_post_wnd, WM_NT_VIEW, 0, 0);   // the job left the queue: nothing to draw from it now
            if (g_njobs && res == JR_OK) SetEvent(g_ev);
            continue;
        }
        if (g_push_pending && (long)(now - draft_at) >= 0 && account_ready()) {
            BOOL ok = draft_push();
            draft_at = GetTickCount() + (ok ? 0 : NT_RETRY_MS);
            if (ok && g_push_pending) SetEvent(g_ev);
            continue;
        }
        if (g_arc_state == NT_ARC_LOADING && account_ready()) {   // the 보관함 on show: one asking each time the panel wants it
            do_arc();
            continue;
        }
        if ((g_want || g_open) && ((long)(now - poll_at) >= 0 || InterlockedExchange(&g_wake, 0) || !polled) && account_ready()) {
            polled = do_poll();
            poll_at = GetTickCount() + (polled ? NT_POLL_MS : NT_RETRY_MS);
            if (polled && g_njobs) { retry_at = GetTickCount(); SetEvent(g_ev); }   // the server answers again: the queue goes now
        }
        if (g_want && account_ready()) calrem_poll();   // the 달력 tab's reminders (aimon_calrem.c): asks about once a minute
    }
    return 0;
}

static void panel_destroy(void);
static BOOL panel_is_open(void);

void notes_start(void)
{
    if (g_inited) return;
    InitializeCriticalSection(&g_cs);
    g_stop = 0;
    g_njobs = g_nnotes = 0;
    g_loaded = FALSE;
    g_off = 0;
    g_shown_n = 0;
    ZeroMemory(g_shown, sizeof(g_shown));
    g_card_id[0] = 0;
    g_open = 0;
    g_post_wnd = NULL;
    g_load_fail = 0;
    g_nfails = 0;
    g_fail_text[0] = 0;
    g_acct[0] = 0;
    g_offline = 0;
    g_feat = g_arcn = g_arc_state = 0;
    g_arc = NULL;
    g_arc_n = g_hold_n = 0;
    InitializeCriticalSection(&g_file_cs);
    calrem_init();
    notes_load();   // changes made offline in the last run, and the last list
    g_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_inited = TRUE;
    if (g_ev) g_thread = CreateThread(NULL, 0, notes_worker, NULL, 0, NULL);
}

void notes_stop_begin(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_stop, 1);
    if (g_ev) SetEvent(g_ev);
}

int notes_stop(DWORD until)
{
    HANDLE *threads[1] = { &g_thread };
    static const WCHAR *const names[1] = { L"notes" };
    int stuck;
    if (!g_inited) return 0;
    notes_stop_begin();
    stuck = join_threads(threads, names, 1, until, L"notes");
    panel_destroy();   // a deletion waiting for its undo goes into the queue, and the queue into the file
    if (!stuck) {
        notes_save();
        free(g_arc);
        g_arc = NULL;
        g_arc_n = 0;
        if (g_ev) { CloseHandle(g_ev); g_ev = NULL; }
        DeleteCriticalSection(&g_cs);
        DeleteCriticalSection(&g_file_cs);
        calrem_done();
    }
    g_inited = FALSE;
    return stuck;
}

void notes_wake(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
}

#define NT_API static __attribute__((unused))   // the functions of this block are the window's to call: unused until it does is no warning

// ---------------------------------------------------------------------------
// The Keep-like parts of a note: pin, colour, archive (memo.md part A). The data layer of the 메모 window: nothing here draws. All of it
// waits for the server's `feat` (2 = it knows pin, c and arc; read from every answer, kept in the file): an older server never sees a
// key it does not know, and queue_pin / queue_color / queue_arc say FALSE until then. What the window calls:
//   notes_feat2()                 TRUE once the last answer said feat >= 2: show and queue pin, colour, 보관 only then
//   Note.pin, Note.c, Row.pin/c   from the answer and from the queue (the offline panel shows a pin or a colour the moment it is made)
//   queue_pin(id, on)             pin (the note goes last among the pinned) or unpin (first among the unpinned): JOB_PIN
//   queue_color(id, c)            the colour 0..11 (nc_color_fill / nc_color_ink in aimon_notes_core.h): JOB_COLOR
//   queue_arc(id, TRUE)           보관: the note leaves the list at once, the 보관함 leads with it; queue_arc(id, FALSE): 복원 from the
//                                 보관함, or the undo of a 보관 (the note is last in its list): JOB_ARC
//   queue_job_val(JOB_ADD, NULL, text, due, flags | JF_PIN, c, req)   a new note with a pin and a colour
//   queue_job(JOB_DEL, id, ...)   deletes a note of the list or of the 보관함
//   notes_arc_count()             "보관함 (n)": the archived notes, the queue's changes in it
//   notes_arc_open()              asks for the 보관함 (noteArc, up to NT_ARC notes); the panel gets WM_NT_VIEW when it is in
//   notes_arc_state()             NT_ARC_NONE / LOADING / LOADED / FAILED (a server that has no archive, or no connection)
//   notes_arc_view(&n)            the 보관함 now, latest first, the queue's changes in it: a malloc'ed array to free(), NULL (n = -1) until loaded
//   notes_arc_close()             frees the 보관함 (the 보관함 is left, the panel closes)
// rows_rebuild() draws the queue into the rows; the 보관함 is not in g_row: notes_arc_view() has it.

NT_API BOOL notes_feat2(void) { return g_feat >= 2; }

NT_API BOOL queue_pin(const char *id, BOOL on)
{
    return g_feat >= 2 && id && id[0] && queue_job_val(JOB_PIN, id, NULL, 0, 0, on ? 1 : 0, NULL);
}

NT_API BOOL queue_color(const char *id, int c)
{
    return g_feat >= 2 && id && id[0] && queue_job_val(JOB_COLOR, id, NULL, 0, 0, nc_color_clamp(c), NULL);
}

// The note as the list has it, kept for an undo: archiving it removes it from the list before the server has answered.
static void hold_note(const char *id)
{
    int i, at = -1;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nnotes; ++i) if (strcmp(g_notes[i].id, id) == 0) { at = i; break; }
    if (at >= 0) {
        int keep = g_hold_n;
        for (i = 0; i < g_hold_n; ++i) if (strcmp(g_hold[i].id, id) == 0) { keep = i; break; }
        if (keep >= NT_HOLD) keep = NT_HOLD - 1;
        memmove(g_hold + 1, g_hold, sizeof(Note) * (size_t)keep);
        g_hold[0] = g_notes[at];
        if (g_hold_n < NT_HOLD && keep == g_hold_n) ++g_hold_n;
    }
    LeaveCriticalSection(&g_cs);
}

NT_API BOOL queue_arc(const char *id, BOOL archive)
{
    if (g_feat < 2 || !id || !id[0]) return FALSE;
    if (archive) hold_note(id);
    return queue_job_val(JOB_ARC, id, NULL, 0, 0, archive ? 1 : 0, NULL);
}

// The note of this id from the 보관함 that is open, or one just archived from the list (an undo before the server answered). TRUE: *out has it.
NT_API BOOL notes_arc_find(const char *id, Note *out)
{
    int i;
    BOOL ok = FALSE;
    EnterCriticalSection(&g_cs);
    for (i = 0; g_arc && i < g_arc_n && !ok; ++i) if (strcmp(g_arc[i].id, id) == 0) { *out = g_arc[i]; ok = TRUE; }
    for (i = 0; i < g_hold_n && !ok; ++i) if (strcmp(g_hold[i].id, id) == 0) { *out = g_hold[i]; ok = TRUE; }
    LeaveCriticalSection(&g_cs);
    return ok;
}

NT_API void notes_arc_open(void)
{
    if (g_feat < 2 || !g_inited) return;
    InterlockedExchange(&g_arc_state, NT_ARC_LOADING);
    if (g_ev) SetEvent(g_ev);
}

NT_API int notes_arc_state(void) { return (int)g_arc_state; }

NT_API void notes_arc_close(void)
{
    EnterCriticalSection(&g_cs);
    free(g_arc);
    g_arc = NULL;
    g_arc_n = 0;
    g_arc_state = NT_ARC_NONE;
    LeaveCriticalSection(&g_cs);
}

// The 보관함 with the queued changes: a note being archived (JOB_ARC 1) leads it, one being restored (JOB_ARC 0) or deleted (JOB_DEL) is
// out of it. live: the list the server last gave, arc: its noteArc answer. out holds cap notes; the count.
static int arc_overlay(const Note *live, int nlive, const Job *jobs, int nj, const Note *arc, int narc, Note *out, int cap)
{
    int n = 0, i, k;
    for (i = 0; i < narc && n < cap; ++i) out[n++] = arc[i];
    for (k = 0; k < nj; ++k) {
        const Job *j = &jobs[k];
        int at = -1, src = -1, add = -1;
        if (j->applied || (j->op != JOB_ARC && j->op != JOB_DEL) || !j->id[0]) continue;
        for (i = 0; i < n; ++i) if (strcmp(out[i].id, j->id) == 0) { at = i; break; }
        if (j->op == JOB_DEL || !j->val) {   // restored or deleted: gone from the 보관함
            if (at >= 0) { memmove(out + at, out + at + 1, sizeof(Note) * (size_t)(n - at - 1)); --n; }
            continue;
        }
        if (at >= 0 || cap <= 0) continue;
        for (i = 0; i < nlive; ++i) if (strcmp(live[i].id, j->id) == 0) { src = i; break; }
        if (src < 0)   // a note written offline and archived before it was sent
            for (i = 0; i < nj; ++i) if (!jobs[i].applied && jobs[i].op == JOB_ADD && strcmp(jobs[i].id, j->id) == 0) { add = i; break; }
        if (src < 0 && add < 0) continue;
        if (n >= cap) --n;
        memmove(out + 1, out, sizeof(Note) * (size_t)n);
        if (src >= 0) out[0] = live[src];
        else {
            ZeroMemory(&out[0], sizeof(Note));
            snprintf(out[0].id, sizeof(out[0].id), "%s", jobs[add].id);
            u8_to_w(jobs[add].text, out[0].text, NT_MEMO + 1);
            out[0].k = (jobs[add].flags & JF_MEMO) ? 1 : 0;
            out[0].c = nc_color_clamp(jobs[add].val);
        }
        out[0].pin = 0;   // the server drops pin, time and tick when it archives
        out[0].due = 0;
        out[0].done = FALSE;
        out[0].arc_at = j->made + g_off;
        ++n;
    }
    return n;
}

NT_API Note *notes_arc_view(int *n)
{
    Note *out = NULL;
    EnterCriticalSection(&g_cs);
    *n = -1;
    if (g_arc) {
        int cap = g_arc_n + g_njobs + 1;
        out = (Note *)calloc((size_t)cap, sizeof(Note));
        if (out) *n = arc_overlay(g_notes, g_nnotes, g_jobs, g_njobs, g_arc, g_arc_n, out, cap);
    }
    LeaveCriticalSection(&g_cs);
    return out;
}

// How many notes the 보관함 holds: its own count (the answer's `arc`, or the open 보관함's) and the queue's changes in it.
static int arc_count_calc(const Note *live, int nlive, const Job *jobs, int nj, const Note *arc, int narc, int base)
{
    char seen[NT_JOBS][16];
    int state[NT_JOBS];   // 1 archived, 0 not (by the queue so far)
    int ns = 0, count = arc ? narc : base, i, k;
    for (k = 0; k < nj; ++k) {
        const Job *j = &jobs[k];
        BOOL in_live = FALSE, in_add = FALSE;
        int at = -1;
        if (j->applied || (j->op != JOB_ARC && j->op != JOB_DEL) || !j->id[0]) continue;
        for (i = 0; i < ns; ++i) if (strcmp(seen[i], j->id) == 0) { at = i; break; }
        for (i = 0; i < nlive; ++i) if (strcmp(live[i].id, j->id) == 0) in_live = TRUE;
        for (i = 0; i < nj; ++i) if (!jobs[i].applied && jobs[i].op == JOB_ADD && strcmp(jobs[i].id, j->id) == 0) in_add = TRUE;
        if (at < 0 && ns < NT_JOBS) {   // the first change of this note: is it in the 보관함 now?
            BOOL there = FALSE;
            if (arc) { for (i = 0; i < narc; ++i) if (strcmp(arc[i].id, j->id) == 0) there = TRUE; }
            else there = !in_live && !in_add;   // unknown: a note that is not in the list is taken to be archived
            snprintf(seen[ns], sizeof(seen[ns]), "%s", j->id);
            state[ns] = there ? 1 : 0;
            at = ns++;
        }
        if (at < 0) continue;
        if (j->op == JOB_DEL || !j->val) { if (state[at]) { --count; state[at] = 0; } }
        else if (!state[at] && (in_live || in_add)) { ++count; state[at] = 1; }
    }
    return count < 0 ? 0 : count;
}

NT_API int notes_arc_count(void)
{
    int n;
    EnterCriticalSection(&g_cs);
    n = arc_count_calc(g_notes, g_nnotes, g_jobs, g_njobs, g_arc, g_arc_n, (int)g_arcn);
    LeaveCriticalSection(&g_cs);
    return n;
}

// ---------------------------------------------------------------------------
// The local file of 바로가기 추천 ("<settings>.apps")

static NcStore g_store;
static BOOL g_store_loaded, g_store_dirty;
static DWORD g_store_saved;
static int g_tip_app = -1;                    // the app the card on screen is for
static HWND g_last_front;
static int g_last_app = -1;

static BOOL apps_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path(), *dot = wcsrchr(ini, L'.'), *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (!stem || stem + 6 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".apps", 6);
    return TRUE;
}

static void store_load(void)
{
    WCHAR path[APP_PATH_MAX];
    static char text[24 * 1024];
    DWORD got = 0;
    HANDLE f;
    g_store_loaded = TRUE;
    memset(&g_store, 0, sizeof(g_store));
    if (!apps_path(path, APP_PATH_MAX)) return;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, text, sizeof(text) - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    text[got] = 0;
    nc_store_parse(&g_store, text);
}

static void store_save(void)
{
    WCHAR path[APP_PATH_MAX];
    static char text[24 * 1024];
    HANDLE f;
    DWORD wrote = 0;
    int n;
    g_store_dirty = FALSE;
    g_store_saved = GetTickCount();
    if (!apps_path(path, APP_PATH_MAX)) return;
    n = nc_store_format(&g_store, text, sizeof(text));
    f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, text, (DWORD)n, &wrote, NULL);
    CloseHandle(f);
}

// The exe file name of a window's process, or -1 when it is not an app of the table.
static int foreground_app(HWND wnd)
{
    typedef BOOL (WINAPI *QueryImageName)(HANDLE, DWORD, LPWSTR, PDWORD);
    static QueryImageName query;
    WCHAR path[MAX_PATH];
    DWORD pid = 0, len = MAX_PATH;
    HANDLE process;
    int app = -1;

    if (!query) query = (QueryImageName)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");
    if (!query || !wnd) return -1;
    GetWindowThreadProcessId(wnd, &pid);
    if (!pid) return -1;
    process = OpenProcess(0x1000 /* PROCESS_QUERY_LIMITED_INFORMATION */, FALSE, pid);
    if (!process) return -1;
    if (query(process, 0, path, &len)) {
        const WCHAR *name = wcsrchr(path, L'\\');
        app = nc_app_find(name ? name + 1 : path);
    }
    CloseHandle(process);
    return app;
}

static int free_slot(void)
{
    int i;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (!g_cfg.secretary_shortcuts[i].target[0]) return i;
    return -1;
}

// ---------------------------------------------------------------------------
// The UI thread, every 3 seconds

static BOOL shown_before(const char *id)
{
    int i;
    for (i = 0; i < NT_SHOWN; ++i) if (strcmp(g_shown[i], id) == 0) return TRUE;
    return FALSE;
}

static void note_card(BOOL holder)
{
    Note due;
    BOOL found = FALSE;
    long long now;
    int i;

    if (g_card_id[0]) {   // the card on screen: it is gone once dismissed or closed by its time
        if (!secretary_note_shown()) g_card_id[0] = 0;
        return;
    }
    if (!holder || secretary_note_shown() || secretary_bubble_open() || panel_is_open()) return;
    ZeroMemory(&due, sizeof(due));
    now = local_utc_ms();
    EnterCriticalSection(&g_cs);
    now += g_off;
    for (i = 0; i < g_nnotes && !found; ++i) {
        const Note *n = &g_notes[i];
        if (n->due > 0 && n->due <= now && now - n->due <= NT_LATE_MS && !n->done && !n->seen && !shown_before(n->id)) {
            due = *n;
            found = TRUE;
        }
    }
    LeaveCriticalSection(&g_cs);
    if (!found) return;
    {
        SecretaryCard c;
        SYSTEMTIME st;
        FILETIME ft, lft;
        ULARGE_INTEGER u;
        ZeroMemory(&c, sizeof(c));
        c.kind = SECRETARY_CARD_NOTE;
        lstrcpynW(c.when, TX(T_NOTE_TITLE), 24);
        lstrcpynW(c.title, due.text, 128);
        u.QuadPart = (unsigned long long)due.due * 10000ULL + 116444736000000000ULL;   // the note's time, shown in this PC's zone
        ft.dwLowDateTime = u.LowPart;
        ft.dwHighDateTime = u.HighPart;
        if (FileTimeToLocalFileTime(&ft, &lft) && FileTimeToSystemTime(&lft, &st))
            _snwprintf(c.sub, 64, L"%02d:%02d", (int)st.wHour, (int)st.wMinute);
        c.sub[63] = 0;
        lstrcpynW(c.button, TX(T_NOTE_DONE), 16);
        secretary_card_show(&c);
    }
    snprintf(g_shown[g_shown_n], sizeof(g_shown[0]), "%s", due.id);
    g_shown_n = (g_shown_n + 1) % NT_SHOWN;
    snprintf(g_card_id, sizeof(g_card_id), "%s", due.id);
    queue_job(JOB_SEEN, due.id, NULL, 0);   // the phone and the web page do not show it again
}

static void tip_card(BOOL holder)
{
    int today = nc_day(local_utc_ms()), app = -1, i, count = 0;
    unsigned present;
    const WCHAR *targets[SECRETARY_SLOTS];
    SecretaryCard c;
    WCHAR title[128];

    if (g_tip_app >= 0) {   // the card on screen: gone once dismissed or closed by its time
        if (!secretary_note_shown()) g_tip_app = -1;
        return;
    }
    if (!holder || secretary_note_shown() || secretary_bubble_open() || panel_is_open() || free_slot() < 0) return;
    for (i = 0; i < SECRETARY_SLOTS; ++i) targets[count++] = g_cfg.secretary_shortcuts[i].target;
    present = nc_present(targets, count);
    app = nc_pick(&g_store, today, present);
    if (app < 0) return;
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_TIP;
    lstrcpynW(c.when, TX(T_MOD_TIPS), 24);
    _snwprintf(title, 128, TX(T_TIP_ASK), nc_apps[app].name);
    title[127] = 0;
    lstrcpynW(c.title, title, 128);
    _snwprintf(c.sub, 64, TX(T_TIP_DAYS), nc_days_used(&g_store, app, today));
    c.sub[63] = 0;
    lstrcpynW(c.button, TX(T_TIP_ADD), 16);
    lstrcpynW(c.close, TX(T_TIP_NO), 16);
    secretary_card_show(&c);
    g_tip_app = app;
    g_store.last_tip = today;   // one card a week at most, whatever the answer
    store_save();
}

static void tip_sample(void)
{
    HWND front = GetForegroundWindow();
    int app;
    if (!input_screen_on()) return;
    if (front == g_last_front && g_last_app >= 0) { app = g_last_app; }
    else { app = foreground_app(front); g_last_front = front; }
    // the same app in front on two looks in a row (3 s) counts; a window only passed through does not
    if (app >= 0 && app == g_last_app) {
        if (nc_use_add(&g_store, nc_day(local_utc_ms()), app)) g_store_dirty = TRUE;
    }
    g_last_app = app;
    if (g_store_dirty && (long)(GetTickCount() - g_store_saved) >= 60000) store_save();
}

void notes_on_timer(void)
{
    BOOL holder;
    if (!g_inited) return;
    holder = tailmon_presence_holds() && !secretary_presence_offscreen();
    if ((g_want != 0) != (holder && g_cfg.module_note)) {
        InterlockedExchange(&g_want, holder && g_cfg.module_note ? 1 : 0);
        if (g_want && g_ev) SetEvent(g_ev);   // read the notes as soon as she is here
    }
    if (InterlockedExchange(&g_fail, 0)) {
        WCHAR words[200];
        EnterCriticalSection(&g_cs);
        lstrcpynW(words, g_fail_text, 200);
        g_fail_text[0] = 0;
        LeaveCriticalSection(&g_cs);
        tray_balloon(TX(T_NOTE_TITLE), words[0] ? words : TX(T_NOTE_FAIL));
    }
    note_card(holder && g_cfg.module_note);
    calrem_on_timer(holder && g_cfg.module_note && g_cfg.module_note_cal && !secretary_note_shown() && !secretary_bubble_open() && !panel_is_open());
    if (!g_cfg.module_tips || !g_cfg.module_shortcuts) { if (g_tip_app >= 0 && !secretary_note_shown()) g_tip_app = -1; return; }
    if (!g_store_loaded) store_load();
    tip_sample();
    tip_card(holder);
}

// A card's button (secretary.c).
void notes_card_click(int kind, int which)
{
    if (kind == SECRETARY_CARD_NOTE) {
        if (which == 0 && g_card_id[0]) queue_job(JOB_DONE, g_card_id, NULL, 0);
        g_card_id[0] = 0;
    } else if (kind == SECRETARY_CARD_TIP) {
        int app = g_tip_app;
        g_tip_app = -1;
        if (app < 0) return;
        if (which == 1) {   // 괜찮아요: never this app again
            nc_never(&g_store, app);
            store_save();
        } else {
            SecretaryShortcut entry;
            WCHAR message[200];
            int slot = free_slot();
            ZeroMemory(&entry, sizeof(entry));
            lstrcpynW(entry.label, nc_apps[app].name, (int)(sizeof(entry.label) / sizeof(entry.label[0])));
            lstrcpynW(entry.target, nc_apps[app].url, SECRETARY_TARGET_MAX);
            if (slot < 0) {
                tray_balloon(TX(T_MOD_TIPS), TX(T_TIP_FULL));
            } else if (!secretary_save_setting(slot, &entry, 0)) {
                tray_balloon(TX(T_MOD_TIPS), TX(T_TIP_FULL));
            } else {
                app_config_written();
                _snwprintf(message, 200, TX(T_TIP_ADDED), entry.label, slot + 1);
                message[199] = 0;
                tray_balloon(TX(T_MOD_TIPS), message);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// The 메모 panel: the phone's NoteSheet (NoteSheet.java, Notes.java) as a desktop window, in the bubble's look (secretary_palette:
// Windows' light or dark, the accent, 말풍선 테마, High Contrast; the bubble's font and text size). One window of its own, not
// layered, so real EDIT controls work (Korean IME included): the head (title, how many are left, close), the list (check circles,
// text, time; hover shows a trash button), the 5-second undo bar, the composer (edit bar, reminder chips that wrap, a problem or
// count line, a growing text pill and the round send button). Everything but the two EDITs is drawn with GDI+ into a back buffer.
// Geometry is written in 96-dpi pixels (S(n) scales it to the window's dpi); text sizes follow g_cfg.secretary_tsize.
// The data is the worker's cache plus the queued jobs (rows_rebuild), so a change shows at once and a refusal takes it back.

#ifndef SPI_GETCLIENTAREAANIMATION
#define SPI_GETCLIENTAREAANIMATION 0x1042
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef WM_IME_STARTCOMPOSITION
#define WM_IME_STARTCOMPOSITION 0x010D
#define WM_IME_ENDCOMPOSITION 0x010E
#define WM_IME_COMPOSITION 0x010F
#endif
#ifndef WM_IME_CHAR
#define WM_IME_CHAR 0x0286
#endif
#ifndef VK_PROCESSKEY
#define VK_PROCESSKEY 0xE5
#endif
#ifndef EM_SETMARGINS
#define EM_SETMARGINS 0x00D3
#endif
#ifndef EC_LEFTMARGIN
#define EC_LEFTMARGIN 1
#define EC_RIGHTMARGIN 2
#endif

#define NP_UNDO_MS   5000
#define NP_FLASH_MS  1400
#define NP_COUNT_FROM (NT_TEXT - 100)
#define NP_KEEP      (-1)                      // the chip of an edited note's own time
#define NP_TM_UNDO   1
#define NP_TM_FLASH  2
#define NP_ROWS      (NT_ITEMS + NT_JOBS)
#define NP_TM_DRAFT  4                         // 500 ms after the last keystroke the draft is written to the file
#define NP_DRAFT_MS  500
#define NP_TM_COPY   5                         // the check on 복사 goes back to the copy icon
#define NP_COPY_MS   1500
#define NP_TM_ANIM   3                         // a drag: the others slide aside, the list scrolls at its edges, the dropped row settles

// k: its list; ord: its place there as the server last said; off: drawn this far below its place (a drag)
typedef struct { char id[16], req[48]; WCHAR text[NT_MEMO + 1]; long long due; BOOL done, pending; int dkey, k, ord; int top, h, th; double off; int pin, c; } Row;
typedef struct { char req[48]; BOOL edit; char id[16]; WCHAR text[NT_MEMO + 1]; int chip, pick_kind, pick_val; long long pick_due; BOOL pick_set; } Sent;
typedef struct { int k, i; } Hit;
enum { H_NONE = 0, H_HEAD, H_CLOSE, H_ROW, H_CHECK, H_TRASH, H_UNDO, H_ED_DEL, H_ED_CANCEL, H_CHIP, H_SEND, H_PILL, H_THUMB, H_TAB, H_ED_KIND, H_CAL_BTN,
       H_CAL_PREV, H_CAL_NEXT, H_CAL_DAY, H_PK_DATE, H_PK_HOUR, H_PK_MIN, H_PK_OK, H_DIAL, H_SHEET,
       H_MORE, H_ARC_BTN, H_MENU_SW, H_MENU_IT, H_MENU_BG, H_MENU_OUT, H_BOX, H_LAB, H_CHK, H_COPY };
enum { Z_NONE = 0, Z_LIST, Z_CHIPS };
typedef struct { int kind; WCHAR text[48]; RECT r; BOOL bold_w; } Chip;

static HWND g_win, g_ed_text, g_ed_time;
static HBRUSH g_br_field;
static HFONT g_hfont;                          // the two EDITs' font
static WNDPROC g_edit_proc;
static BOOL g_class_ok, g_round, g_closing, g_motion = TRUE;
static HWND g_focus_keep;                      // the panel's focus when another window took over, given back on its return
static UINT g_dpi = 96, g_dpi_test;            // g_dpi_test: the preview forces one
static int g_tsz;
static double g_tsc = 1.0;
static SecretaryPalette P;
static void (*g_pal_hook)(SecretaryPalette *); // tools/notes_preview.c: its own light / dark / High Contrast
static WCHAR g_face[32];
static BOOL g_field_bar;                        // the text field's scrollbar is shown
static int g_lh;                               // the field's line height (device px)

// GDI+
static GpFontFamily *gf_family, *gf_icon;
static GpFont *f_big, *f_title, *f_count, *f_row, *f_row_done, *f_small, *f_small_b, *f_chip, *f_chip_b, *f_line, *f_undo, *f_undo_b, *f_msg, *f_hint, *f_icon, *f_icon_s;
static GpStringFormat *sf_line, *sf_wrap, *sf_center;
static HDC g_mdc;                              // measuring
static HBITMAP g_mbmp;
static GpGraphics *g_mg;
static HDC g_bdc;                              // the back buffer
static HBITMAP g_bbmp, g_bold;
static int g_bw, g_bh;
static UINT g_font_dpi;
static int g_font_ts = -1;

// data
static Note g_snap[NT_ITEMS];
static Job g_jsnap[NT_JOBS];
static Row g_row[NP_ROWS];
static int g_nrow, g_open_n, g_done_at = -1;   // g_done_at: the first done row (-1 none)
static int g_waiting;                          // queued changes the server has not answered (the head's offline line)
static BOOL g_ui_loaded;
static char g_deleting[16];
static Sent g_sent[8];
static int g_sent_n;
static char g_flash_req[48], g_flash_edit[16], g_flash_id[16], g_before[NT_ITEMS][16];
static int g_nbefore;
static DWORD g_flash_t0;

// composer
static BOOL g_editing, g_time_open, g_setting;
static char g_edit_id[16];
static WCHAR g_edit_text[NT_MEMO + 1], g_new_save[NT_MEMO + 2];
static long long g_edit_due;
static int g_chip = NC_R_NONE, g_pick_kind, g_pick_val;
static long long g_pick_due;
static BOOL g_pick_set;
static WCHAR g_problem[200];
static BOOL g_eat_char, g_eat_return;

// interaction
static Hit g_hover, g_press;
static BOOL g_press_in, g_tracking, g_key_nav;
static int g_zone, g_frow, g_fchip;
static int g_scroll, g_drag_dy;
static BOOL g_thumb_drag;
static int g_tab;                              // the list on show: 0 할 일, 1 메모장 (kept while the 달력 tab is on)
static HWND g_cal_pane;                        // the 달력 tab's pane (aimon_cal.c), made while [modules] note_cal is on
static BOOL g_cal_tab;                         // the 달력 tab is on: its pane covers the body, the list and the composer are hidden
static int tab_count(void) { return g_cfg.module_note_cal && g_cal_pane ? 3 : 2; }
static int cur_tab(void) { return g_cal_tab ? 2 : g_tab; }
static int tab_label(int k) { return k == 2 ? T_NT_TAB_CAL : k ? T_NT_TAB_MEMO : T_NT_TAB_TODO; }
static int g_mv = -1, g_mv_to, g_mv_grab, g_mv_y, g_mv_y0;   // the open note being dragged to a new place (-1 none)
// 시간 선택's sheet (over the list while g_time_open), as chwisik's date and time inputs on a phone: the month (step 0), then the
// clock dial, its hours (1: 1-12 outside, 13-24 inside) and its minutes (2). The field in the chip still takes "15:30" or "30분 뒤".
static int g_pk_step, g_pk_min, g_pk_ym;      // g_pk_min: minutes after midnight; g_pk_ym: the month on show, y * 12 + m - 1
static long long g_pk_day;                    // the local day (days since 1970-01-01)
static BOOL g_pk_day_set, g_pk_touched;       // a day was picked / the dial was used: a typed "15:30" means that day, not the next 15:30
static BOOL g_dial_drag;
// 할 일's calendar view: the month on show, the day picked (its to-dos are the list), the days of that month with an open to-do
static BOOL g_cal_view, g_pick_cal;           // g_pick_cal: the chip's time is the picked day's 9:00
static int g_cal_ym;
static long long g_cal_day;
static unsigned int g_cal_dots;               // bit d-1: day d
// The Keep-like parts (memo.md part A), all of them only while the server says feat >= 2: a note's menu (pin, colour, 보관, Keep, delete),
// the 보관함 view, the bar's other lines. g_pin_n: how many open notes at the top are pinned.
enum { MA_PIN = 1, MA_ARCHIVE, MA_KEEP, MA_DELETE, MA_RESTORE, MA_COPY };
static BOOL g_arc_view;                        // the 보관함 is on show (its notes are g_row, from notes_arc_view)
static char g_arc_undo[16];                    // the note just archived: the bar offers to bring it back
static WCHAR g_info[96];                       // a line in the bar with no button (copied, copied for Keep)
static char g_copied[16];                      // the note whose 복사 shows a check for NP_COPY_MS (a cross when the clipboard refused)
static BOOL g_copied_bad;
static BOOL g_menu_on;
static char g_menu_id[16];                     // the note the menu is for
static int g_menu_f = -1;                      // the keyboard's place in the menu: 0..11 a swatch, 12.. an item; -1 none
static int g_pin_n;
static NcLabels g_labs;                        // the labels of the notes in the list on show (before the filter)
static WCHAR g_lab[NC_LABEL_LEN + 1];          // the label filter, "" = all
static int g_lab_x;                            // the label strip's scroll
static BOOL g_mv_armed, g_mv_late;             // armed: pressed on an open note (a drag starts when the pointer moves); late: a list came meanwhile

// layout (client px)
static struct {
    int W, H, head_h, list_t, list_b, content_h, scroll_max, head_x;
    RECT close, undo, undo_btn, rule, edbar, ed_del, ed_cancel, ed_kind, line, pill, field, send, thumb, tab[3];
    RECT arc_btn;
    RECT lab, chk, labc[NC_LABELS + 1];   // the label chips' strip, the composer's checklist button, the chips
    int nlab, lab_total;
    BOOL lab_on;
    RECT cal_btn, cal, sheet, pk_date, pk_hour, pk_colon, pk_min, pk_ok, body;   // cal: 할 일's month; sheet: 시간 선택 over the list
    int dial_x, dial_y, dial_r;
    BOOL undo_on, line_on;
    Chip chips[8];
    int nchips;
} L;

#define S(v) MulDiv((v), (int)g_dpi, 96)
#define RGBA(c) RGB(((c) >> 16) & 255, ((c) >> 8) & 255, (c) & 255)

static RECT R(int l, int t, int r, int b) { RECT x; x.left = l; x.top = t; x.right = r; x.bottom = b; return x; }
static BOOL in_rect(const RECT *r, int x, int y) { return x >= r->left && x < r->right && y >= r->top && y < r->bottom; }
static BOOL same_hit(Hit a, Hit b) { return a.k == b.k && a.i == b.i; }
static BOOL panel_is_open(void) { return g_win != NULL; }

static unsigned int fadec(unsigned int c, double k) { return ((unsigned int)((double)(c >> 24) * k + 0.5) << 24) | (c & 0xffffff); }

// c (with its alpha) over an opaque colour, opaque.
static unsigned int over(unsigned int base, unsigned int c)
{
    unsigned int a = c >> 24, out = 0xff000000;
    int shift;
    for (shift = 0; shift <= 16; shift += 8)
        out |= (((c >> shift & 0xff) * a + (base >> shift & 0xff) * (255 - a) + 127) / 255) << shift;
    return out;
}

static long long tz_ms_at(long long utc_ms)
{
    ULARGE_INTEGER q;
    FILETIME ft, back;
    SYSTEMTIME u, l;
    q.QuadPart = (unsigned long long)utc_ms * 10000ULL + 116444736000000000ULL;
    ft.dwLowDateTime = q.LowPart;
    ft.dwHighDateTime = q.HighPart;
    if (!FileTimeToSystemTime(&ft, &u) || !SystemTimeToTzSpecificLocalTime(NULL, &u, &l) || !SystemTimeToFileTime(&l, &back)) return 0;
    q.LowPart = back.dwLowDateTime;
    q.HighPart = back.dwHighDateTime;
    return (long long)((q.QuadPart - (unsigned long long)utc_ms * 10000ULL - 116444736000000000ULL) / 10000LL);
}

static long long server_now(void)
{
    long long off;
    EnterCriticalSection(&g_cs);
    off = g_off;
    LeaveCriticalSection(&g_cs);
    return local_utc_ms() + off;
}

static void when_label(WCHAR *out, size_t cch, long long due)
{
    long long now = local_utc_ms();
    nc_when(out, cch, due, now, tz_ms_at(due), text_lang(), TX(T_NT_TODAY), TX(T_NT_TOMORROW), TX(T_NT_YESTERDAY));
}

static long long tz_for_day(long long day, int minute)
{
    long long guess = nc_day_minute_ms(day, minute, tz_ms_at(local_utc_ms()));
    return tz_ms_at(nc_day_minute_ms(day, minute, tz_ms_at(guess)));
}

static long long today_local(void)
{
    long long now = local_utc_ms();
    return nc_local_day(now, tz_ms_at(now));
}

static long long due_day(long long due) { return nc_local_day(due, tz_ms_at(due)); }

static int day_ym(long long day)
{
    int y, m, d;
    nc_civil(day, &y, &m, &d);
    return y * 12 + m - 1;
}

static long long ym_first(int ym) { return nc_days_from_civil(ym / 12, ym % 12 + 1, 1); }

// "12월 10일 (목)", the sheet's day
static void pk_day_text(WCHAR *out, int cch)
{
    int y, m, d;
    const WCHAR *wk = TX(T_NT_WEEKDAYS);
    WCHAR w[2] = {wcslen(wk) >= 7 ? wk[nc_weekday(g_pk_day)] : L' ', 0};
    nc_civil(g_pk_day, &y, &m, &d);
    _snwprintf(out, cch, TX(T_NT_DAY), m, d, w);
    out[cch - 1] = 0;
}

// "2026년 12월", "Dec 2026"
static void month_title(WCHAR *out, int cch, int ym)
{
    if (text_lang() == 2) _snwprintf(out, cch, L"%ls %d", nc_months_en[ym % 12], ym / 12);
    else _snwprintf(out, cch, TX(T_NT_MONTH), ym / 12, ym % 12 + 1);
    out[cch - 1] = 0;
}

// ---- fonts and drawing helpers

static void fonts_free(void)
{
    GpFont **all[] = {&f_big, &f_title, &f_count, &f_row, &f_row_done, &f_small, &f_small_b, &f_chip, &f_chip_b, &f_line, &f_undo, &f_undo_b,
                      &f_msg, &f_hint, &f_icon, &f_icon_s};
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
    if (g_font_dpi == g_dpi && g_font_ts == g_tsz && f_small_b) return TRUE;
    fonts_free();
    if (GdipCreateFontFamilyFromName(L"Malgun Gothic", NULL, &gf_family) == Ok) lstrcpynW(g_face, L"Malgun Gothic", 32);
    else if (GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &gf_family) == Ok) lstrcpynW(g_face, L"Segoe UI", 32);
    else return FALSE;
    f_big = mkfont(AT_FS_DISP, FontStyleBold);
    f_title = mkfont(AT_FS_TITLE_S, FontStyleBold);
    f_count = mkfont(AT_FS_SM, FontStyleRegular);
    f_row = mkfont(AT_FS_BODY, FontStyleRegular);
    f_row_done = mkfont(AT_FS_BODY, FontStyleRegular | FontStyleStrikeout);
    f_small = mkfont(AT_FS_CAP, FontStyleRegular);
    f_small_b = mkfont(AT_FS_CAP, FontStyleBold);
    f_chip = mkfont(AT_FS_SM, FontStyleRegular);
    f_chip_b = mkfont(AT_FS_SM, FontStyleBold);
    f_line = mkfont(AT_FS_CAP, FontStyleRegular);
    f_undo = mkfont(AT_FS_SM, FontStyleRegular);
    f_undo_b = mkfont(AT_FS_SM, FontStyleBold);
    f_msg = mkfont(AT_FS_BODY, FontStyleBold);
    f_hint = mkfont(AT_FS_SM, FontStyleRegular);
    if (!f_big || !f_title || !f_count || !f_row || !f_row_done || !f_small || !f_small_b || !f_chip || !f_chip_b || !f_line || !f_undo ||
        !f_undo_b || !f_msg || !f_hint ||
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
    if (gf_icon) {
        GdipCreateFont(gf_icon, (REAL)(12.0 * g_tsc * (double)g_dpi / 96.0), FontStyleRegular, UnitPixel, &f_icon_s);
        GdipCreateFont(gf_icon, (REAL)(14.0 * g_tsc * (double)g_dpi / 96.0), FontStyleRegular, UnitPixel, &f_icon);
    }
    g_font_dpi = g_dpi;
    g_font_ts = g_tsz;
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

static double line_h(GpFont *font)
{
    REAL h = 0;
    GdipGetFontHeight(font, g_mg, &h);
    return h;
}

// The height of text wrapped to width, at most maxlines lines.
static int text_h(GpFont *font, const WCHAR *text, int width, int maxlines)
{
    RectF layout = {0, 0, (REAL)width, 10000}, box = {0, 0, 0, 0};
    double one = line_h(font), h;
    GdipMeasureString(g_mg, text, -1, font, &layout, sf_wrap, &box, NULL, NULL);
    h = box.Height;
    if (h > one * maxlines) h = one * maxlines;
    if (h < one) h = one;
    return (int)(h + 0.99);
}

static void rrpath(GpPath *path, REAL l, REAL t, REAL r, REAL b, REAL rad)
{
    REAL d = rad * 2;
    if (d > r - l) d = r - l;
    if (d > b - t) d = b - t;
    if (d < 1) { GdipAddPathRectangle(path, l, t, r - l, b - t); return; }
    GdipAddPathArc(path, l, t, d, d, 180, 90);
    GdipAddPathArc(path, r - d, t, d, d, 270, 90);
    GdipAddPathArc(path, r - d, b - d, d, d, 0, 90);
    GdipAddPathArc(path, l, b - d, d, d, 90, 90);
    GdipClosePathFigure(path);
}

static BOOL g_tracing;   // the layout check is recording (aimon_draw.h)
static void trace_cover(GpGraphics *g, const RECT *r);

void aimon_draw_fillrr(GpGraphics *g, GpSolidFill *br, const RECT *r, int rad, unsigned int col)
{
    GpPath *path;
    if (g_tracing && (col >> 24) == 255) trace_cover(g, r);
    if (!(col >> 24) || GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    rrpath(path, (REAL)r->left, (REAL)r->top, (REAL)r->right, (REAL)r->bottom, (REAL)rad);
    GdipSetSolidFillColor(br, col);
    GdipFillPath(g, (GpBrush *)br, path);
    GdipDeletePath(path);
}

// An outline with the pen inside the box.
void aimon_draw_strokerr(GpGraphics *g, const RECT *r, int rad, double width, unsigned int col)
{
    GpPath *path;
    GpPen *pen;
    REAL half = (REAL)(width / 2);
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    rrpath(path, (REAL)r->left + half, (REAL)r->top + half, (REAL)r->right - half, (REAL)r->bottom - half, (REAL)rad - half);
    if (GdipCreatePen1(col, (REAL)width, UnitPixel, &pen) == Ok) {
        GdipDrawPath(g, pen, path);
        GdipDeletePen(pen);
    }
    GdipDeletePath(path);
}

// The keyboard focus ring: inside the box, 2 px in.
static void focus_ring(GpGraphics *g, const RECT *r, int rad, unsigned int col)
{
    RECT in = *r;
    InflateRect(&in, -S(2), -S(2));
    aimon_draw_strokerr(g, &in, rad > S(2) ? rad - S(2) : 0, (double)S(2) < 2 ? 2 : S(2), col);
}

// The layout check (aimon_draw.h): what each drawn text asked for and where it lands.
typedef struct {
    WCHAR head[28];
    RECT box, ink;       // the box given; the area the text covers inside it (as measured, clipped to the box)
    int natural_w, natural_h, ui, ellipsis, wraps;
    int surface;           // the paint it belongs to: a child window (the calendar pane) paints on its own
    RECT hid[2];           // opaque fills drawn later that cover part of it (a menu card over a row): what is drawn on them does not meet it
    int nhid;
} TextTrace;
#define TRACE_MAX 600
static TextTrace g_trace[TRACE_MAX];
static int g_ntrace, g_surface;

// A rect in the graphics' own units (the calendar draws moved by a transform) as the window's pixels.
static RECT trace_device(GpGraphics *g, const RECT *r)
{
    GpPointF p[2];
    RECT d = *r;
    p[0].X = (REAL)r->left; p[0].Y = (REAL)r->top;
    p[1].X = (REAL)r->right; p[1].Y = (REAL)r->bottom;
    if (GdipTransformPoints(g, CoordinateSpaceDevice, CoordinateSpaceWorld, p, 2) == Ok) {
        d.left = (LONG)(p[0].X + 0.5f); d.top = (LONG)(p[0].Y + 0.5f); d.right = (LONG)(p[1].X + 0.5f); d.bottom = (LONG)(p[1].Y + 0.5f);
    }
    return d;
}

// An opaque fill hides what was drawn before it under it: a text wholly under it goes; one it covers across its whole width or height
// from one side loses that part (a toast over the list's last rows, 시간 선택's sheet over the notes).
static void trace_cover(GpGraphics *g, const RECT *world)
{
    RECT c = trace_device(g, world);
    int i, k = 0;
    for (i = 0; i < g_ntrace; ++i) {
        RECT *a = &g_trace[i].ink;
        if (!IsRectEmpty(a) && g_trace[i].surface == g_surface) {
            if (a->left >= c.left && a->right <= c.right) {
                if (c.top <= a->top && c.bottom > a->top) a->top = c.bottom < a->bottom ? c.bottom : a->bottom;
                else if (c.bottom >= a->bottom && c.top < a->bottom) a->bottom = c.top > a->top ? c.top : a->top;
            } else if (a->top >= c.top && a->bottom <= c.bottom) {
                if (c.left <= a->left && c.right > a->left) a->left = c.right < a->right ? c.right : a->right;
                else if (c.right >= a->right && c.left < a->right) a->right = c.left > a->left ? c.left : a->left;
            }
            else {
                RECT x;
                if (IntersectRect(&x, a, &c) && g_trace[i].nhid < 2) g_trace[i].hid[g_trace[i].nhid++] = c;
            }
            if (a->right <= a->left || a->bottom <= a->top) SetRectEmpty(a);
        }
        g_trace[k++] = g_trace[i];
    }
    g_ntrace = k;
}

static void trace_add(GpGraphics *g, GpFont *font, GpStringFormat *fmt, const WCHAR *text, const RECT *r)
{
    TextTrace *t;
    RectF lay, got = {0, 0, 0, 0};
    INT flags = 0, trim = 0, al = 0, la = 0;
    REAL fs = 0;
    int bw = r->right - r->left, bh = r->bottom - r->top, x, y, pad;
    if (g_ntrace >= TRACE_MAX || !text[0]) return;
    GdipGetStringFormatFlags(fmt, &flags);
    GdipGetStringFormatTrimming(fmt, (StringTrimming *)&trim);
    GdipGetStringFormatAlign(fmt, (StringAlignment *)&al);
    GdipGetStringFormatLineAlign(fmt, (StringAlignment *)&la);
    GdipGetFontSize(font, &fs);
    t = &g_trace[g_ntrace++];
    ZeroMemory(t, sizeof(*t));
    lstrcpynW(t->head, text, 28);
    t->box = trace_device(g, r);
    t->surface = g_surface;
    t->ui = aimon_text_is_ui(text);
    t->ellipsis = trim == StringTrimmingEllipsisCharacter || trim == StringTrimmingEllipsisWord || trim == StringTrimmingEllipsisPath;
    t->wraps = !(flags & StringFormatFlagsNoWrap);
    lay.X = 0; lay.Y = 0;
    lay.Width = t->wraps ? (REAL)bw : 100000.0f;
    lay.Height = 100000.0f;
    GdipMeasureString(g, text, -1, font, &lay, fmt, &got, NULL, NULL);
    // GDI+ pads a measured string by about a sixth of the font's size on each side; the glyphs themselves do not reach it
    pad = (int)(fs / 6.0f);
    t->natural_w = (int)(got.Width + 0.99f) - 2 * pad;
    t->natural_h = (int)(got.Height + 0.99f) - pad;   // and a sixth once above or below
    x = al == StringAlignmentNear ? t->box.left : al == StringAlignmentFar ? t->box.right - t->natural_w : t->box.left + (bw - t->natural_w) / 2;
    y = la == StringAlignmentNear ? t->box.top : la == StringAlignmentFar ? t->box.bottom - t->natural_h : t->box.top + (bh - t->natural_h) / 2;
    t->ink.left = x; t->ink.top = y; t->ink.right = x + t->natural_w; t->ink.bottom = y + t->natural_h;
    IntersectRect(&t->ink, &t->ink, &t->box);   // what is cut off is not seen (an empty rect when it all is)
    {   // nor what the window's clip (the list's edge) cuts
        GpRect clip;
        if (GdipGetClipBoundsI(g, &clip) == Ok) {
            RECT c, w;
            w.left = clip.X; w.top = clip.Y; w.right = clip.X + clip.Width; w.bottom = clip.Y + clip.Height;
            c = trace_device(g, &w);
            IntersectRect(&t->ink, &t->ink, &c);
        }
    }
}

void aimon_draw_drawtext(GpGraphics *g, GpSolidFill *br, GpFont *font, GpStringFormat *fmt, const WCHAR *text, const RECT *r, unsigned int col)
{
    RectF rect;
    rect.X = (REAL)r->left; rect.Y = (REAL)r->top; rect.Width = (REAL)(r->right - r->left); rect.Height = (REAL)(r->bottom - r->top);
    GdipSetSolidFillColor(br, col);
    GdipDrawString(g, text, -1, font, &rect, fmt, (GpBrush *)br);
    if (g_tracing) trace_add(g, font, fmt, text, r);
}

void aimon_draw_surface(void)
{
    ++g_surface;
}

void aimon_draw_trace(BOOL on)
{
    g_tracing = on;
    g_ntrace = 0;
}

static void trace_say(char *why, int cap, int *used, const char *kind, const TextTrace *a, const TextTrace *b)
{
    char x[64], y[64], line[320];
    int n;
    WideCharToMultiByte(CP_UTF8, 0, a->head, -1, x, sizeof(x), NULL, NULL);
    if (b) WideCharToMultiByte(CP_UTF8, 0, b->head, -1, y, sizeof(y), NULL, NULL);
    else y[0] = 0;
    if (b) n = snprintf(line, sizeof(line), "%s: \"%s\" (box %d,%d..%d,%d) and \"%s\" (box %d,%d..%d,%d)\n", kind, x, (int)a->box.left, (int)a->box.top, (int)a->box.right, (int)a->box.bottom,
            y, (int)b->box.left, (int)b->box.top, (int)b->box.right, (int)b->box.bottom);
    else n = snprintf(line, sizeof(line), "%s: \"%s\" needs %dx%d in a box of %dx%d at %d,%d\n", kind, x, a->natural_w, a->natural_h,
            (int)(a->box.right - a->box.left), (int)(a->box.bottom - a->box.top), (int)a->box.left, (int)a->box.top);
    if (n > 0 && why && *used + n < cap) { memcpy(why + *used, line, (size_t)n); *used += n; why[*used] = 0; }
}

int aimon_draw_trace_problems(char *why, int cap)
{
    int i, j, bad = 0, used = 0;
    if (why && cap > 0) why[0] = 0;
    for (i = 0; i < g_ntrace; ++i) {
        const TextTrace *a = &g_trace[i];
        int bw = a->box.right - a->box.left, bh = a->box.bottom - a->box.top;
        // one of our labels that does not fit its box is cut, wrapped out of it or shown with dots
        if (a->ui && (a->natural_w > bw + 1 || a->natural_h > bh + 1)) { trace_say(why, cap, &used, "label outside its box", a, NULL); ++bad; }
        for (j = i + 1; j < g_ntrace; ++j) {
            const TextTrace *b = &g_trace[j];
            RECT x, ai = a->ink, bi = b->ink;
            if (a->surface != b->surface || IsRectEmpty(&ai) || IsRectEmpty(&bi)) continue;
            if (wcscmp(a->head, b->head) == 0 && EqualRect(&a->box, &b->box)) continue;   // drawn twice (a shadow, a bold pass)
            {   // b is drawn on a card that lies over part of a
                int h, on = 0;
                for (h = 0; h < a->nhid; ++h) {
                    RECT in;
                    if (IntersectRect(&in, &bi, &a->hid[h]) && EqualRect(&in, &bi)) on = 1;
                }
                if (on) continue;
            }
            InflateRect(&ai, 0, -1);
            InflateRect(&bi, 0, -1);
            if (IntersectRect(&x, &ai, &bi) && x.right - x.left > 1 && x.bottom - x.top > 1) { trace_say(why, cap, &used, "texts meet", a, b); ++bad; }
        }
    }
    return bad;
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

static void tick(GpGraphics *g, double cx, double cy, double r, double w, unsigned int col)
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

static void cross(GpGraphics *g, double cx, double cy, double r, double w, unsigned int col)
{
    GpPen *pen = pen_make(col, w);
    if (!pen) return;
    GdipDrawLine(g, pen, (REAL)(cx - r), (REAL)(cy - r), (REAL)(cx + r), (REAL)(cy + r));
    GdipDrawLine(g, pen, (REAL)(cx + r), (REAL)(cy - r), (REAL)(cx - r), (REAL)(cy + r));
    GdipDeletePen(pen);
}

// A glyph of Segoe Fluent Icons / MDL2 centred in a box; without the font a drawn fallback (close: a cross, delete: a bin).
static void glyph(GpGraphics *g, GpSolidFill *br, WCHAR ch, const RECT *r, unsigned int col, BOOL small_icon)
{
    GpFont *font = small_icon ? f_icon_s : f_icon;
    WCHAR s[2];
    double cx = (r->left + r->right) / 2.0, cy = (r->top + r->bottom) / 2.0, u = (double)S(1);
    if (font) {
        s[0] = ch;
        s[1] = 0;
        aimon_draw_drawtext(g, br, font, sf_center, s, r, col);
        return;
    }
    if (ch == 0xE74D) {   // a bin: lid and body
        GpPen *pen = pen_make(col, 1.6 * u);
        if (!pen) return;
        GdipDrawLine(g, pen, (REAL)(cx - 6 * u), (REAL)(cy - 5 * u), (REAL)(cx + 6 * u), (REAL)(cy - 5 * u));
        GdipDrawLine(g, pen, (REAL)(cx - 4 * u), (REAL)(cy - 5 * u), (REAL)(cx - 3.5 * u), (REAL)(cy + 6 * u));
        GdipDrawLine(g, pen, (REAL)(cx + 4 * u), (REAL)(cy - 5 * u), (REAL)(cx + 3.5 * u), (REAL)(cy + 6 * u));
        GdipDrawLine(g, pen, (REAL)(cx - 3.5 * u), (REAL)(cy + 6 * u), (REAL)(cx + 3.5 * u), (REAL)(cy + 6 * u));
        GdipDeletePen(pen);
    } else if (ch == 0xE8C8 || ch == 0xE73E) {   // copy: a sheet and the edge of the one behind it; a check
        static const signed char sheets[] = {-2,-2, 6,-2,  6,-2, 6,6,  6,6, -2,6,  -2,6, -2,-2,  3,-6, -6,-6,  -6,-6, -6,3}, tick[] = {-5,0, -2,4,  -2,4, 5,-4};
        const signed char *p = ch == 0xE8C8 ? sheets : tick;
        int k, n = ch == 0xE8C8 ? (int)sizeof(sheets) : (int)sizeof(tick);
        GpPen *pen = pen_make(col, 1.6 * u);
        if (!pen) return;
        for (k = 0; k < n; k += 4) GdipDrawLine(g, pen, (REAL)(cx + p[k] * u), (REAL)(cy + p[k + 1] * u), (REAL)(cx + p[k + 2] * u), (REAL)(cy + p[k + 3] * u));
        GdipDeletePen(pen);
    } else {
        cross(g, cx, cy, 5 * u, 1.6 * u, col);
    }
}

// ---- the palette and the window's own settings

static void pal_load(void)
{
    if (g_pal_hook) g_pal_hook(&P);
    else secretary_palette(&P);
    g_tsz = g_cfg.secretary_tsize < 0 ? 0 : g_cfg.secretary_tsize > 2 ? 2 : g_cfg.secretary_tsize;
    g_tsc = 1.0 + 0.15 * g_tsz;
    {
        BOOL anim = TRUE;
        g_motion = !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0) || anim;
    }
}

static UINT window_dpi(HWND wnd)
{
    typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn fn;
    static BOOL looked;
    UINT d = 0;
    if (g_dpi_test) return g_dpi_test;
    if (!looked) {
        HMODULE u = GetModuleHandleW(L"user32.dll");
        looked = TRUE;
        if (u) fn = (GetDpiForWindowFn)(void *)GetProcAddress(u, "GetDpiForWindow");
    }
    if (fn && wnd) d = fn(wnd);
    if (!d) {
        HDC dc = GetDC(NULL);
        if (dc) { d = (UINT)GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc); }
    }
    return d ? d : 96;
}

// Rounded corners (Windows 11), the border in the theme's line colour and the dark title-bar mode for the shadow; Windows 10
// answers no to the corners, then the panel draws its own 1 px border.
static void dwm_style(HWND wnd)
{
    typedef HRESULT (WINAPI *SetAttr)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE m = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetAttr set;
    g_round = FALSE;
    if (!m) m = LoadLibraryW(L"dwmapi.dll");
    if (!m) return;
    set = (SetAttr)(void *)GetProcAddress(m, "DwmSetWindowAttribute");
    if (set) {
        DWORD pref = DWMWCP_ROUND;
        BOOL dark = P.dark;
        unsigned int edge = P.hc ? P.ink : over(P.surface, P.line);
        COLORREF border = RGBA(edge);
        g_round = SUCCEEDED(set(wnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref)));
        if (g_round) set(wnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
        set(wnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }
    FreeLibrary(m);
}

static void edit_font_make(void)
{
    LOGFONTW lf;
    TEXTMETRICW tm;
    HDC dc;
    HFONT old;
    if (g_hfont) { DeleteObject(g_hfont); g_hfont = NULL; }
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -(int)(15.0 * g_tsc * (double)g_dpi / 96.0 + 0.5);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpynW(lf.lfFaceName, g_face[0] ? g_face : L"Segoe UI", LF_FACESIZE);
    g_hfont = CreateFontIndirectW(&lf);
    g_lh = S(20);
    dc = GetDC(NULL);
    if (dc && g_hfont) {
        old = (HFONT)SelectObject(dc, g_hfont);
        if (GetTextMetricsW(dc, &tm)) g_lh = tm.tmHeight;
        SelectObject(dc, old);
    }
    if (dc) ReleaseDC(NULL, dc);
    if (g_ed_text) SendMessageW(g_ed_text, WM_SETFONT, (WPARAM)g_hfont, FALSE);
    if (g_ed_time) SendMessageW(g_ed_time, WM_SETFONT, (WPARAM)g_hfont, FALSE);
}

static void brush_make(void)
{
    if (g_br_field) DeleteObject(g_br_field);
    g_br_field = CreateSolidBrush(RGBA(P.surface2));
}

// ---------------------------------------------------------------------------
// The rows: the worker's notes with the queued changes applied

static void utf8_to_w(const char *s, WCHAR *out, int cch) { u8_to_w(s, out, cch); }

// what the list on show allows: its text, the count's start, the field's lines before it scrolls, where a row's text starts
static int text_max(void) { return g_tab ? NT_MEMO : NT_TEXT; }
static BOOL cal_on(void) { return g_cal_view && !g_tab; }
static int count_from(void) { return g_tab ? NT_MEMO - 100 : NP_COUNT_FROM; }
// The text field: one line while it is empty and one more for each line of text, up to a few lines while it waits (5, 8 for 메모장)
// and, while it has the caret, to about half the panel so a long note can be read while it is written (Kim 2026-12-09: "if sight
// is too shallow too inconvenient"; 2026-12-10: "increasing box size when text gets longer rather than initial big box").
// Past that it scrolls: the wheel and a scrollbar of its own.
// A press elsewhere takes the caret at once, but the field keeps its size until the button is up: shrinking under the pointer
// would move the chips (and a list scrolled to its end) away from the press, and the click would miss.
static BOOL g_field_hold;
static BOOL field_focused(void)
{
    return g_ed_text && ((g_field_hold && GetKeyState(VK_LBUTTON) < 0) || GetFocus() == g_ed_text);
}
static int field_lines_max(void)
{
    int base = g_tab ? 8 : 5, big;
    RECT cl;
    if (!field_focused() || !g_win || g_lh <= 0) return base;
    GetClientRect(g_win, &cl);
    big = (cl.bottom * 45 / 100) / g_lh;
    return big > base ? big : base;
}
static int field_lines_min(void) { return 1; }   // as tall as its text, never taller to start with
static int row_text_x(void) { return g_tab || g_arc_view ? S(20) : S(56); }

static Row *row_by_id(const char *id)
{
    int i;
    if (!id || !id[0]) return NULL;
    for (i = 0; i < g_nrow; ++i) if (strcmp(g_row[i].id, id) == 0) return &g_row[i];
    return NULL;
}

static int row_index(const char *id)
{
    int i;
    if (!id || !id[0]) return -1;
    for (i = 0; i < g_nrow; ++i) if (strcmp(g_row[i].id, id) == 0) return i;
    return -1;
}

static BOOL job_waiting(const char *req)
{
    int i;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_njobs; ++i)
        if (!g_jobs[i].applied && strcmp(g_jobs[i].req, req) == 0) { LeaveCriticalSection(&g_cs); return TRUE; }
    LeaveCriticalSection(&g_cs);
    return FALSE;
}

static void flash_start(const char *id)
{
    snprintf(g_flash_id, sizeof(g_flash_id), "%s", id);
    g_flash_t0 = GetTickCount();
    if (g_win) SetTimer(g_win, NP_TM_FLASH, 30, NULL);
}

static void ensure_visible(int i);

// g_row[from] to index `to` of the rows without it (the others keep their order)
static void row_move(int from, int to)
{
    static Row t;   // UI thread only
    if (from < 0 || from >= g_nrow || to < 0 || to >= g_nrow || from == to) return;
    t = g_row[from];
    if (to > from) memmove(g_row + from, g_row + from + 1, sizeof(Row) * (size_t)(to - from));
    else memmove(g_row + to + 1, g_row + to, sizeof(Row) * (size_t)(from - to));
    g_row[to] = t;
}

// A queued move, as the server makes it: right after the open note `after` of the same list ("" = its top); one not there: no move.
static void row_move_after(int from, const char *after)
{
    int m, at = -1;
    for (m = 0; m < g_nrow; ++m) {
        if (m == from || g_row[m].k != g_row[from].k || g_row[m].done) continue;
        if (!after[0] || strcmp(g_row[m].id, after) == 0) { at = m; break; }
    }
    if (at < 0) return;
    if (at > from) --at;   // its index once the moved one is out
    row_move(from, after[0] ? at + 1 : at);
}

// A to-do ticked open again: back where it was among the open ones (the server keeps its place), else last.
static void row_reopen(int from)
{
    int m, at = -1;
    for (m = 0; m < g_nrow && g_row[from].ord > 0; ++m)
        if (m != from && g_row[m].k == g_row[from].k && !g_row[m].done && g_row[m].ord > g_row[from].ord) { at = m; break; }
    if (at < 0) { row_move(from, g_nrow - 1); return; }
    if (at > from) --at;
    row_move(from, at);
}

// The rows' order is the list's order: a row pinned or unpinned goes where the server puts it (nc_pin_to: after the last open pinned row
// of its list).
static void row_pin_slots(NcSlot *sl)
{
    int i;
    for (i = 0; i < g_nrow; ++i) { sl[i].k = g_row[i].k; sl[i].open = !g_row[i].done; sl[i].pin = g_row[i].pin; }
}

static void row_pin_place(int idx)
{
    NcSlot sl[NP_ROWS];
    row_pin_slots(sl);
    row_move(idx, nc_pin_to(sl, g_nrow, idx));
}

// After a drag (JOB_MOVE) the server's pinned-first sort holds: an unpinned row is not above a pinned one, a pinned row not below an unpinned one.
static void row_clamp_pin(int idx)
{
    NcSlot sl[NP_ROWS];
    int t;
    if (idx < 0 || idx >= g_nrow || g_row[idx].done) return;
    row_pin_slots(sl);
    t = nc_pin_to(sl, g_nrow, idx);
    if (g_row[idx].pin ? idx > t : idx < t) row_move(idx, t);
}

// The open to-dos with a time, for the 달력 tab (it shows them on their day; the tick is the 할 일 list's own job).
static void cal_feed(void)
{
    CalTodo *t;
    int i, n = 0;
    if (!g_cal_pane) return;
    t = (CalTodo *)malloc(sizeof(CalTodo) * (size_t)(g_nrow > 0 ? g_nrow : 1));
    if (!t) return;
    for (i = 0; i < g_nrow; ++i) {
        const Row *r = &g_row[i];
        CalTodo *c;
        if (r->k || r->done || r->due <= 0 || !r->id[0]) continue;
        c = &t[n++];
        ZeroMemory(c, sizeof(*c));
        lstrcpynA(c->id, r->id, (int)sizeof(c->id));
        lstrcpynW(c->text, r->text, 208);
        c->day = due_day(r->due);
        c->minute = nc_local_minute(r->due, tz_ms_at(r->due));
    }
    cal_pane_todos(g_cal_pane, t, n);
    free(t);
}

static void rows_rebuild(void)
{
    int nn, nj, i, k, seq = 0;
    static Row tmp[NP_ROWS];   // UI thread only; static, so the queue's size never weighs on its stack

    if (g_mv >= 0) { g_mv_late = TRUE; return; }   // a drag holds the rows still: the drop rebuilds them

    EnterCriticalSection(&g_cs);
    nn = g_nnotes;
    memcpy(g_snap, g_notes, sizeof(Note) * (size_t)nn);
    nj = g_njobs;
    memcpy(g_jsnap, g_jobs, sizeof(Job) * (size_t)nj);
    g_ui_loaded = g_loaded;
    LeaveCriticalSection(&g_cs);

    g_nrow = 0;
    for (i = 0; i < nn && g_nrow < NP_ROWS; ++i) {
        Row *r = &g_row[g_nrow++];
        ZeroMemory(r, sizeof(*r));
        lstrcpynA(r->id, g_snap[i].id, (int)sizeof(r->id));   // not snprintf: newer GCC's format-truncation (-Werror)
        lstrcpynW(r->text, g_snap[i].text, NT_MEMO + 1);
        r->due = g_snap[i].due;
        r->done = g_snap[i].done;
        r->k = g_snap[i].k;
        r->ord = g_snap[i].ord;
        r->pin = g_snap[i].pin;
        r->c = g_snap[i].c;
    }
    g_waiting = 0;
    for (k = 0; k < nj; ++k) {
        const Job *j = &g_jsnap[k];
        Row *r;
        if (j->applied) continue;
        ++g_waiting;
        if (j->op == JOB_ADD) {
            if (g_nrow >= NP_ROWS || row_by_id(j->id)) continue;   // already in the server's list (an answer that got lost)
            r = &g_row[g_nrow++];
            ZeroMemory(r, sizeof(*r));
            snprintf(r->req, sizeof(r->req), "%s", j->req);
            snprintf(r->id, sizeof(r->id), "%s", j->id);
            utf8_to_w(j->text, r->text, NT_MEMO + 1);
            r->k = (j->flags & JF_MEMO) ? 1 : 0;
            r->due = r->k ? 0 : j->due;
            r->pending = TRUE;
            r->pin = (j->flags & JF_PIN) ? 1 : 0;
            r->c = nc_color_clamp(j->val);
            if (r->pin) row_pin_place((int)(r - g_row));   // among the pinned, last of them
            continue;   // last in its list (the server puts it there)
        }
        if (j->op == JOB_ARC && !j->val) {   // 복원 / undo: back, last in its list (the server's rule); from the list as it was or from the 보관함
            static Note s_found;
            const Note *src = NULL;
            int m;
            if (row_by_id(j->id) || g_nrow >= NP_ROWS) continue;
            for (m = 0; m < nn; ++m) if (strcmp(g_snap[m].id, j->id) == 0) { src = &g_snap[m]; break; }
            if (!src && notes_arc_find(j->id, &s_found)) src = &s_found;
            if (src) {
                r = &g_row[g_nrow++];
                ZeroMemory(r, sizeof(*r));
                lstrcpynA(r->id, src->id, (int)sizeof(r->id));
                lstrcpynW(r->text, src->text, NT_MEMO + 1);
                r->k = src->k;
                r->c = src->c;   // pin, time and tick were dropped when it was archived
            }
            continue;
        }
        r = row_by_id(j->id);
        if (!r) continue;
        if (j->op == JOB_DONE) { if (!r->k) { r->done = TRUE; r->dkey = ++seq; } }   // a 메모장 note is never ticked
        else if (j->op == JOB_REOPEN) { if (r->done) { r->done = FALSE; row_reopen((int)(r - g_row)); } }
        else if (j->op == JOB_SET) {
            if (j->flags & JF_TEXT) utf8_to_w(j->text, r->text, NT_MEMO + 1);
            if ((j->flags & JF_DUE) && !r->k) r->due = j->due;
        } else if (j->op == JOB_MOVE) {
            if (!r->done) { row_move_after((int)(r - g_row), j->text); row_clamp_pin(row_index(j->id)); }
        } else if (j->op == JOB_PIN) {
            if (!r->done) { r->pin = j->val ? 1 : 0; row_pin_place((int)(r - g_row)); }
        } else if (j->op == JOB_COLOR) {
            r->c = nc_color_clamp(j->val);
        } else if (j->op == JOB_ARC) {   // 보관: out of the list at once (JOB_ARC 0, the way back, is handled above)
            int at = (int)(r - g_row);
            memmove(g_row + at, g_row + at + 1, sizeof(Row) * (size_t)(g_nrow - at - 1));
            --g_nrow;
        } else if (j->op == JOB_KIND) {
            int to = (j->flags & JF_MEMO) ? 1 : 0;
            if (r->k != to) {   // last in the other list; a 메모장 note has no time and no tick
                r->k = to;
                r->done = FALSE;
                if (to) r->due = 0;
                row_move((int)(r - g_row), g_nrow - 1);
                if (r->pin) row_pin_place(row_index(j->id));   // a pinned note goes among the pinned of its new list
            }
        } else if (j->op == JOB_DEL) {
            int at = (int)(r - g_row);
            memmove(g_row + at, g_row + at + 1, sizeof(Row) * (size_t)(g_nrow - at - 1));
            --g_nrow;
        }
    }
    if (g_deleting[0]) {
        Row *r = row_by_id(g_deleting);
        if (r) {
            int at = (int)(r - g_row);
            memmove(g_row + at, g_row + at + 1, sizeof(Row) * (size_t)(g_nrow - at - 1));
            --g_nrow;
        }
    }
    cal_feed();
    if (g_arc_view) {   // the 보관함: its notes, the latest first, the queue's changes in them (not the list)
        int an = 0;
        Note *a = notes_arc_view(&an);
        g_nrow = 0;
        for (i = 0; a && i < an && g_nrow < NP_ROWS; ++i) {
            Row *r = &g_row[g_nrow++];
            ZeroMemory(r, sizeof(*r));
            lstrcpynA(r->id, a[i].id, (int)sizeof(r->id));
            lstrcpynW(r->text, a[i].text, NT_MEMO + 1);
            r->k = a[i].k;
            r->c = a[i].c;
        }
        free(a);
        if (g_deleting[0]) {
            Row *r = row_by_id(g_deleting);
            if (r) {
                int at = (int)(r - g_row);
                memmove(g_row + at, g_row + at + 1, sizeof(Row) * (size_t)(g_nrow - at - 1));
                --g_nrow;
            }
        }
        g_open_n = g_nrow;
        g_done_at = -1;
        g_pin_n = 0;
        g_labs.n = 0;
        if (g_frow >= g_nrow) g_frow = g_nrow - 1;
        if (g_frow < 0) g_frow = 0;
        return;
    }
    // the list on show: its open notes in the user's order (the server's, with the queue's changes), then the done ones, the
    // latest ticked first
    if (cal_on()) {   // the calendar view: its month's dots from every open to-do, the list from the picked day's
        long long first = ym_first(g_cal_ym);
        int len = nc_month_len(g_cal_ym / 12, g_cal_ym % 12 + 1), n = 0;
        g_cal_dots = 0;
        for (i = 0; i < g_nrow; ++i) {
            long long day;
            if (g_row[i].k || g_row[i].due <= 0) continue;
            day = due_day(g_row[i].due);
            if (!g_row[i].done && day >= first && day < first + len) g_cal_dots |= 1u << (int)(day - first);
            if (day == g_cal_day) g_row[n++] = g_row[i];
        }
        g_nrow = n;
    }
    g_labs.n = 0;   // the labels of the list (all its notes), then only the notes with the picked one
    if (notes_feat2() && !cal_on()) {
        int m;
        for (i = 0; i < g_nrow; ++i) if (g_row[i].k == g_tab) nc_labels_add(&g_labs, g_row[i].text);
        for (m = 0; m < g_labs.n && g_lab[0] && _wcsicmp(g_labs.w[m], g_lab) != 0; ++m) {}
        if (m >= g_labs.n) g_lab[0] = 0;   // the label is gone from every note
    } else g_lab[0] = 0;
    {
        int n = 0;
        for (i = 0; i < g_nrow; ++i)
            if (g_row[i].k == g_tab && !g_row[i].done && (!g_lab[0] || nc_has_label(g_row[i].text, g_lab))) tmp[n++] = g_row[i];
        g_open_n = n;
        for (i = 0; i < g_nrow; ++i) {   // done ones: a tick made now first, the server's order after
            int at, end = n;
            if (g_row[i].k != g_tab || !g_row[i].done || (g_lab[0] && !nc_has_label(g_row[i].text, g_lab))) continue;
            for (at = g_open_n; at < end && tmp[at].dkey >= g_row[i].dkey; ++at) {}
            memmove(tmp + at + 1, tmp + at, sizeof(Row) * (size_t)(end - at));
            tmp[at] = g_row[i];
            ++n;
        }
        memcpy(g_row, tmp, sizeof(Row) * (size_t)n);
        g_nrow = n;
        g_done_at = g_open_n > 0 && g_nrow > g_open_n ? g_open_n : -1;
        g_pin_n = 0;   // the pinned notes lead the open ones
        if (notes_feat2() && !cal_on()) while (g_pin_n < g_open_n && g_row[g_pin_n].pin) ++g_pin_n;
    }
    // a change of mine has been answered: its row glows
    if (g_flash_req[0] && !job_waiting(g_flash_req)) {
        if (g_flash_edit[0]) {
            if (row_by_id(g_flash_edit)) flash_start(g_flash_edit);
        } else {
            for (i = 0; i < g_nrow; ++i) {
                int b;
                BOOL known = g_row[i].pending;
                for (b = 0; b < g_nbefore && !known; ++b) if (strcmp(g_before[b], g_row[i].id) == 0) known = TRUE;
                if (!known) { flash_start(g_row[i].id); break; }
            }
        }
        g_flash_req[0] = 0;
        g_flash_edit[0] = 0;
        if (g_flash_id[0]) { i = row_index(g_flash_id); if (i >= 0) ensure_visible(i); }
    }
    if (g_frow >= g_nrow) g_frow = g_nrow - 1;
    if (g_frow < 0) g_frow = 0;
}

// ---------------------------------------------------------------------------
// The composer's state

static void set_field_text(const WCHAR *lf_text)
{
    WCHAR crlf[NT_MEMO * 2 + 4];
    int n = 0;
    for (; *lf_text && n < NT_MEMO * 2; ++lf_text) {
        if (*lf_text == L'\n') crlf[n++] = L'\r';
        if (*lf_text != L'\r') crlf[n++] = *lf_text;
    }
    crlf[n] = 0;
    g_setting = TRUE;
    SetWindowTextW(g_ed_text, crlf);
    g_setting = FALSE;
    if (g_win) SetTimer(g_win, NP_TM_DRAFT, NP_DRAFT_MS, NULL);   // EN_CHANGE does not always follow SetWindowText
    SendMessageW(g_ed_text, EM_SETSEL, (WPARAM)n, (LPARAM)n);
}

// The field's text with its line breaks as "\n", trimmed; the length (UTF-16 units).
static int field_text(WCHAR *out, int cch)
{
    WCHAR raw[NT_MEMO * 2 + 4];
    int n = 0, i, start = 0, end;
    raw[0] = 0;
    if (g_ed_text) GetWindowTextW(g_ed_text, raw, NT_MEMO * 2 + 3);
    for (i = 0; raw[i] && n < cch - 1; ++i) {
        if (raw[i] == L'\r') continue;
        out[n++] = raw[i];
    }
    out[n] = 0;
    end = n;
    while (end > 0 && (out[end - 1] == L' ' || out[end - 1] == L'\t' || out[end - 1] == L'\n')) --end;
    while (start < end && (out[start] == L' ' || out[start] == L'\t' || out[start] == L'\n')) ++start;
    if (start) memmove(out, out + start, (size_t)(end - start) * sizeof(WCHAR));
    out[end - start] = 0;
    return end - start;
}

static void w_to_utf8(const WCHAR *w, char *out, int cch)
{
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cch, NULL, NULL) <= 0) out[0] = 0;
    out[cch - 1] = 0;
}

static void relayout(void);
static void cal_place(void);
static void chips_build(void);
static void time_close(BOOL focus_field);
static void cal_pick_day(long long day);

static void set_problem(const WCHAR *text)
{
    lstrcpynW(g_problem, text ? text : L"", 200);
}

static BOOL do_send(void);
static char g_lost_id[16];                  // an edit refused while another was open: its text waits for that note's next edit
static WCHAR g_lost[NT_MEMO + 2];

static void stop_edit(void)
{
    if (!g_editing) return;
    g_editing = FALSE;
    g_edit_id[0] = 0;
    g_chip = NC_R_NONE;
    g_pick_set = FALSE;
    g_time_open = FALSE;
    set_problem(NULL);
    set_field_text(g_new_save);
    g_new_save[0] = 0;
    chips_build();
    relayout();
}

// Leaving an edit (another note, its row again, a tab, 보관함, 보관) saves what was changed, as 저장 does; an emptied text saves
// nothing. 취소 and Esc are the ways to drop a change. FALSE: it cannot be saved (too long), and the edit stays.
static BOOL commit_edit(void)
{
    WCHAR text[NT_MEMO + 2];
    if (!g_editing) return TRUE;
    if (field_text(text, NT_MEMO + 2) <= 0) { stop_edit(); return TRUE; }
    if (!do_send()) return FALSE;
    g_flash_req[0] = 0;   // the view stays where the user went: the saved row does not pull it back
    g_flash_edit[0] = 0;
    return TRUE;
}

static void start_edit(int i)
{
    WCHAR cur[NT_MEMO + 2];
    char id[16];
    Row *r;
    if (i < 0 || i >= g_nrow || !g_row[i].id[0] || g_arc_view) return;
    snprintf(id, sizeof(id), "%s", g_row[i].id);
    if (g_editing) {
        BOOL same = strcmp(g_edit_id, id) == 0;
        if (!commit_edit() || same) return;
        i = row_index(id);   // the save may have moved it
        if (i < 0) return;
    }
    r = &g_row[i];
    if (!g_editing) {
        field_text(cur, NT_MEMO + 2);
        lstrcpynW(g_new_save, cur, NT_MEMO + 2);
    }
    g_editing = TRUE;
    snprintf(g_edit_id, sizeof(g_edit_id), "%s", r->id);
    lstrcpynW(g_edit_text, r->text, NT_MEMO + 1);
    g_edit_due = r->due;
    g_chip = r->due > 0 ? NP_KEEP : NC_R_NONE;
    g_pick_set = FALSE;
    g_time_open = FALSE;
    set_problem(NULL);
    set_field_text(r->text);
    if (strcmp(g_lost_id, r->id) == 0) { set_field_text(g_lost); g_lost_id[0] = 0; }   // typed text a save did not deliver
    chips_build();
    relayout();
    ensure_visible(i);   // the edited note stays in view above the composer
    relayout();
    g_zone = Z_NONE;
    SetFocus(g_ed_text);
}

static void chips_build(void)
{
    int n = 0;
    WCHAR label[48];
    Chip *c;
    if (g_tab) { L.nchips = 0; g_fchip = 0; return; }   // 메모장: no time
#define ADD_CHIP(k, t) do { c = &L.chips[n++]; c->kind = (k); lstrcpynW(c->text, (t), 48); } while (0)
    if (g_editing && g_edit_due > 0) { when_label(label, 48, g_edit_due); ADD_CHIP(NP_KEEP, label); }
    ADD_CHIP(NC_R_NONE, TX(T_NT_NO_TIME));
    ADD_CHIP(NC_R_30, TX(T_NT_30));
    ADD_CHIP(NC_R_60, TX(T_NT_60));
    ADD_CHIP(NC_R_180, TX(T_NT_180));
    ADD_CHIP(NC_R_MORNING, TX(T_NT_MORNING));
    if (g_pick_set) { when_label(label, 48, g_pick_due); ADD_CHIP(NC_R_PICK, label); }
    else ADD_CHIP(NC_R_PICK, TX(T_NT_PICK));
#undef ADD_CHIP
    L.nchips = n;
    if (g_fchip >= n) g_fchip = n - 1;
}

// The moment the selected chip means for a send (0 none); *flag: whether a time goes out at all.
static long long chip_due_now(void)
{
    long long now = local_utc_ms();
    if (g_chip == NC_R_PICK && g_pick_set) {
        if (g_pick_due > now) return g_pick_due;
        return nc_due(g_pick_kind, g_pick_val, now, nc_local_minute(now, tz_ms_at(now)));
    }
    return nc_chip_due(g_chip, -1, now, tz_ms_at(now));
}

static void remember_before(void)
{
    int i;
    g_nbefore = 0;
    for (i = 0; i < g_nrow && g_nbefore < NT_ITEMS; ++i)
        if (!g_row[i].pending) lstrcpynA(g_before[g_nbefore++], g_row[i].id, (int)sizeof(g_before[0]));
}

static void flush_delete(void)
{
    char id[16];
    if (g_win) KillTimer(g_win, NP_TM_UNDO);
    if (!g_deleting[0]) return;
    snprintf(id, sizeof(id), "%s", g_deleting);
    queue_job(JOB_DEL, id, NULL, 0);   // in the queue first: the row stays gone
    g_deleting[0] = 0;
}

// The bar's line goes: a delete waiting for its 되돌리기 is sent first.
static void bar_clear(void)
{
    flush_delete();
    g_arc_undo[0] = 0;
    g_info[0] = 0;
}

static BOOL bar_on(void) { return g_deleting[0] || g_arc_undo[0] || g_info[0]; }

static void bar_timer(void) { if (g_win) SetTimer(g_win, NP_TM_UNDO, NP_UNDO_MS, NULL); }

static void do_delete(const char *id)
{
    if (!id[0]) return;
    bar_clear();
    if (g_editing && strcmp(g_edit_id, id) == 0) stop_edit();
    snprintf(g_deleting, sizeof(g_deleting), "%s", id);
    SetTimer(g_win, NP_TM_UNDO, NP_UNDO_MS, NULL);
    rows_rebuild();
    relayout();
}

static void do_undo(void)
{
    char id[16];
    if (g_arc_undo[0]) {   // 보관 taken back: the note is last in its list (the server's rule)
        KillTimer(g_win, NP_TM_UNDO);
        snprintf(id, sizeof(id), "%s", g_arc_undo);
        g_arc_undo[0] = 0;
        queue_arc(id, FALSE);
        rows_rebuild();
        flash_start(id);
        relayout();
        {
            int i = row_index(id);
            if (i >= 0) ensure_visible(i);
        }
        return;
    }
    if (!g_deleting[0]) return;
    KillTimer(g_win, NP_TM_UNDO);
    snprintf(id, sizeof(id), "%s", g_deleting);
    g_deleting[0] = 0;
    rows_rebuild();
    flash_start(id);
    relayout();
    {
        int i = row_index(id);
        if (i >= 0) ensure_visible(i);
    }
}

static void do_toggle(int i)
{
    Row *r;
    char id[16];
    if (i < 0 || i >= g_nrow || !g_row[i].id[0]) return;
    r = &g_row[i];
    if (r->k || g_arc_view) return;   // 메모장: nothing to tick
    snprintf(id, sizeof(id), "%s", r->id);
    if (!queue_job_ex(r->done ? JOB_REOPEN : JOB_DONE, id, NULL, 0, 0, NULL)) return;
    rows_rebuild();
    g_frow = row_index(id) >= 0 ? row_index(id) : g_frow;
    relayout();
}

// ---------------------------------------------------------------------------
// A note's menu (feat >= 2): its colour in twelve swatches, then pin, 보관, 복사, Keep으로 보내기 and delete (in the 보관함: 복원, 복사, Keep, delete).

static RECT row_rect(int i);

static struct {
    RECT card, name, sw[NC_COLORS], it[5];
    int nit, act[5], text[5];
    BOOL colors;
} M;

static void menu_close(void)
{
    g_menu_on = FALSE;
    g_menu_f = -1;
}

// the colour names, in the order of the colours (NC_COLORS of them)
static const TextId k_color_name[] = { T_NT_COLOR_0, T_NT_COLOR_1, T_NT_COLOR_2, T_NT_COLOR_3, T_NT_COLOR_4, T_NT_COLOR_5, T_NT_COLOR_6, T_NT_COLOR_7, T_NT_COLOR_8, T_NT_COLOR_9, T_NT_COLOR_10, T_NT_COLOR_11 };
_Static_assert(sizeof k_color_name / sizeof k_color_name[0] == NC_COLORS, "a name for every colour");

static void menu_open(int i, BOOL key)
{
    if (i < 0 || i >= g_nrow || !g_row[i].id[0] || !notes_feat2() || g_cal_tab || g_mv >= 0) return;
    snprintf(g_menu_id, sizeof(g_menu_id), "%s", g_row[i].id);
    g_menu_on = TRUE;
    g_menu_f = key ? NC_COLORS : -1;
    g_hover.k = H_NONE;
    relayout();
}

static void do_pin(const char *id)
{
    Row *r = row_by_id(id);
    char keep[16];
    if (!r || r->done || !r->id[0]) return;
    snprintf(keep, sizeof(keep), "%s", id);
    if (!queue_pin(keep, !r->pin)) return;
    rows_rebuild();
    relayout();
    {
        int i = row_index(keep);
        if (i >= 0) { flash_start(keep); ensure_visible(i); }
    }
}

static void do_color(const char *id, int c)
{
    char keep[16];
    snprintf(keep, sizeof(keep), "%s", id);
    if (!queue_color(keep, c)) return;
    rows_rebuild();
    relayout();
}

static void do_archive(const char *id)
{
    char keep[16];
    snprintf(keep, sizeof(keep), "%s", id);
    if (!keep[0]) return;
    bar_clear();
    if (g_editing && strcmp(g_edit_id, keep) == 0 && !commit_edit()) return;   // what was typed is saved first
    if (!queue_arc(keep, TRUE)) return;
    snprintf(g_arc_undo, sizeof(g_arc_undo), "%s", keep);
    bar_timer();
    rows_rebuild();
    relayout();
}

static void do_restore(const char *id)
{
    char keep[16];
    snprintf(keep, sizeof(keep), "%s", id);
    if (!queue_arc(keep, FALSE)) return;
    rows_rebuild();
    relayout();
}

// A note's text ("\n" line breaks) on the clipboard as Windows text. Another program may hold the clipboard for a moment, so it is
// asked for a few times; FALSE when it was not to be had (what was on it then stays).
static BOOL clip_text(const WCHAR *text)
{
    size_t n = 0, i;
    HGLOBAL mem;
    WCHAR *p;
    BOOL ok = FALSE;
    int tries;
    for (i = 0; text[i]; ++i) n += text[i] == L'\n' ? 2 : 1;
    mem = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(WCHAR));
    if (!mem) return FALSE;
    p = (WCHAR *)GlobalLock(mem);
    if (!p) { GlobalFree(mem); return FALSE; }
    for (i = 0; text[i]; ++i) {
        if (text[i] == L'\n') *p++ = L'\r';
        *p++ = text[i];
    }
    *p = 0;
    GlobalUnlock(mem);
    for (tries = 0; tries < 5 && !ok; ++tries) {
        if (tries) Sleep(20);
        if (!OpenClipboard(g_win)) continue;
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem) != NULL;
        CloseClipboard();
    }
    if (!ok) GlobalFree(mem);
    return ok;
}

// 복사: the note's whole text as it is stored, or what the field holds while the note is being changed (not saved, not closed). A
// running 실행 취소 keeps its bar: the check on the button says it then.
static void do_copy(const char *id)
{
    static WCHAR typed[NT_MEMO + 2];
    const Row *r = row_by_id(id);
    const WCHAR *text;
    if (!id[0] || !r) return;
    text = r->text;
    if (g_editing && strcmp(g_edit_id, id) == 0) { field_text(typed, NT_MEMO + 2); text = typed; }
    g_copied_bad = !clip_text(text);
    snprintf(g_copied, sizeof(g_copied), "%s", id);
    if (g_win) SetTimer(g_win, NP_TM_COPY, NP_COPY_MS, NULL);
    if (!g_deleting[0] && !g_arc_undo[0]) {
        lstrcpynW(g_info, TX(g_copied_bad ? T_NT_COPY_FAIL : T_NT_COPIED), 96);
        bar_timer();
    }
    relayout();
}

// The note's text on the clipboard and Keep's new-note page open: Keep has no way in from outside, so the text is pasted there.
static void do_keep(const char *id)
{
    const Row *r = row_by_id(id);
    BOOL ok;
    if (!r) return;
    ok = clip_text(r->text);
    bar_clear();
    lstrcpynW(g_info, TX(ok ? T_NT_KEEP_COPIED : T_NT_COPY_FAIL), 96);
    bar_timer();
    if (!ok) { relayout(); return; }
    ShellExecuteW(g_win, L"open", L"https://keep.new", NULL, NULL, SW_SHOWNORMAL);
    relayout();
}

static void menu_act(int act)
{
    char id[16];
    snprintf(id, sizeof(id), "%s", g_menu_id);
    menu_close();
    switch (act) {
    case MA_PIN: do_pin(id); break;
    case MA_ARCHIVE: do_archive(id); break;
    case MA_COPY: do_copy(id); break;
    case MA_KEEP: do_keep(id); break;
    case MA_DELETE: do_delete(id); break;
    case MA_RESTORE: do_restore(id); break;
    default: break;
    }
    relayout();
}

static BOOL menu_key(WPARAM vk)
{
    int f = g_menu_f, first = M.colors ? 0 : NC_COLORS, last = NC_COLORS + M.nit - 1;
    if (vk == VK_ESCAPE || vk == VK_APPS) { menu_close(); relayout(); return TRUE; }
    if (f < first) f = first;   // nothing in focus yet: the first
    switch (vk) {
    case VK_LEFT: if (f < NC_COLORS && f > 0) --f; break;
    case VK_RIGHT: if (f < NC_COLORS - 1) ++f; break;
    case VK_UP: if (f >= NC_COLORS) { if (f > NC_COLORS) --f; else if (M.colors) f = 6; } else if (f >= 6) f -= 6; break;
    case VK_DOWN: if (f >= NC_COLORS) { if (f < last) ++f; } else if (f < 6) f += 6; else f = NC_COLORS; break;
    case VK_HOME: f = first; break;
    case VK_END: f = last; break;
    case VK_RETURN: case VK_SPACE:
        if (f < NC_COLORS) { char id[16]; snprintf(id, sizeof(id), "%s", g_menu_id); menu_close(); do_color(id, f); }
        else if (f - NC_COLORS < M.nit) menu_act(M.act[f - NC_COLORS]);
        relayout();
        return TRUE;
    default: return TRUE;
    }
    g_menu_f = f;
    InvalidateRect(g_win, NULL, FALSE);
    return TRUE;
}

// Where the menu is: right-aligned under its note's button, kept between the head and the composer.
static void menu_geo(void)
{
    int idx, pad = S(10), w, h, top, bottom, x, y, ih, cell_h = S(40), cap_h, k, ytop;
    const Row *r;
    if (!g_menu_on) return;
    idx = row_index(g_menu_id);
    if (idx < 0 || g_cal_tab || !g_win) { g_menu_on = FALSE; return; }
    r = &g_row[idx];
    M.nit = 0;
    M.colors = !g_arc_view;
#define MITEM(a, t) do { M.act[M.nit] = (a); M.text[M.nit] = (t); ++M.nit; } while (0)
    if (g_arc_view) MITEM(MA_RESTORE, T_NT_RESTORE);
    else {
        if (!r->done) MITEM(MA_PIN, r->pin ? T_NT_UNPIN : T_NT_PIN);
        MITEM(MA_ARCHIVE, T_NT_ARCHIVE);
    }
    MITEM(MA_COPY, T_NT_COPY);
    MITEM(MA_KEEP, T_NT_TO_KEEP);
    MITEM(MA_DELETE, T_NT_DELETE);
#undef MITEM
    cap_h = (int)(line_h(f_small_b) + 0.99) + S(6);
    ih = (int)(line_h(f_row) + 0.99) + S(16);
    if (ih < S(36)) ih = S(36);
    w = L.W - S(20);
    if (w > S(300)) w = S(300);
    top = L.head_h + S(4);
    bottom = L.rule.top - S(4);
    h = pad * 2 + M.nit * ih + (M.colors ? 2 * cell_h + cap_h + S(4) : 0);
    if (h > bottom - top) {   // a small window: the rows get thinner before the card runs off
        int room = bottom - top - pad * 2 - (M.colors ? 2 * cell_h + cap_h + S(4) : 0);
        ih = room / M.nit;
        if (ih < S(28)) ih = S(28);
        h = pad * 2 + M.nit * ih + (M.colors ? 2 * cell_h + cap_h + S(4) : 0);
    }
    x = L.W - S(10) - w;
    y = row_rect(idx).top + S(44);
    if (y + h > bottom) y = bottom - h;
    if (y < top) y = top;
    M.card = R(x, y, x + w, y + h);
    ytop = y + pad;
    if (M.colors) {
        int cw = (w - 2 * pad) / 6, d = cw - S(6);
        if (d > S(32)) d = S(32);
        for (k = 0; k < NC_COLORS; ++k) {
            int cx = x + pad + (k % 6) * cw + cw / 2, cy = ytop + (k / 6) * cell_h + cell_h / 2;
            M.sw[k] = R(cx - d / 2, cy - d / 2, cx - d / 2 + d, cy - d / 2 + d);
        }
        M.name = R(x + pad, ytop + 2 * cell_h, x + w - pad, ytop + 2 * cell_h + cap_h);
        ytop += 2 * cell_h + cap_h + S(4);
    }
    for (k = 0; k < M.nit; ++k) M.it[k] = R(x + S(4), ytop + k * ih, x + w - S(4), ytop + (k + 1) * ih);
}

static void draw_menu(GpGraphics *g, GpSolidFill *br)
{
    int idx, k, cur;
    const Row *r;
    if (!g_menu_on) return;
    idx = row_index(g_menu_id);
    if (idx < 0) return;
    r = &g_row[idx];
    for (k = 3; k >= 1; --k) {
        RECT sh = M.card;
        InflateRect(&sh, k * S(2), k * S(2));
        OffsetRect(&sh, 0, S(3));
        aimon_draw_fillrr(g, br, &sh, S(AT_R_CARD) + k * S(2), fadec(AT_BLACK, AT_SHADOW_PANEL));
    }
    aimon_draw_fillrr(g, br, &M.card, S(AT_R_CARD), P.surface);
    aimon_draw_strokerr(g, &M.card, S(AT_R_CARD), 1, P.hc ? P.ink : P.line);
    cur = r->c;
    if (M.colors) {
        int shown = g_hover.k == H_MENU_SW ? g_hover.i : g_menu_f >= 0 && g_menu_f < NC_COLORS ? g_menu_f : cur;
        for (k = 0; k < NC_COLORS; ++k) {
            RECT s = M.sw[k];
            double cx = (s.left + s.right) / 2.0, cy = (s.top + s.bottom) / 2.0, rad = (s.right - s.left) / 2.0;
            unsigned int fill = k ? 0xff000000u | nc_color_fill(k, P.dark) : P.surface2;
            BOOL on = k == cur, focus = g_menu_f == k && g_key_nav;
            circle(g, br, cx, cy, rad, fill);
            {
                GpPen *pen = pen_make(P.hc ? P.ink : k ? P.line : P.ink3, (double)S(1));
                if (pen) {
                    GdipDrawEllipse(g, pen, (REAL)(cx - rad), (REAL)(cy - rad), (REAL)(rad * 2), (REAL)(rad * 2));
                    if (!k) GdipDrawLine(g, pen, (REAL)(cx - rad * 0.6), (REAL)(cy + rad * 0.6), (REAL)(cx + rad * 0.6), (REAL)(cy - rad * 0.6));
                    GdipDeletePen(pen);
                }
            }
            if (on) {
                GpPen *pen = pen_make(P.acc, 2.0 * (double)S(1));
                if (pen) {
                    GdipDrawEllipse(g, pen, (REAL)(cx - rad - S(2)), (REAL)(cy - rad - S(2)), (REAL)(rad * 2 + S(4)), (REAL)(rad * 2 + S(4)));
                    GdipDeletePen(pen);
                }
                if (k) tick(g, cx, cy, rad, 2.0 * (double)S(1), nc_color_ink(nc_color_fill(k, P.dark)));
            }
            if (focus) focus_ring(g, &s, (s.right - s.left) / 2 + S(2), P.acc);
        }
        aimon_draw_drawtext(g, br, f_small_b, sf_center, TX(k_color_name[shown]), &M.name, P.ink2);
    }
    for (k = 0; k < M.nit; ++k) {
        BOOL hov = g_hover.k == H_MENU_IT && g_hover.i == k, focus = g_menu_f == NC_COLORS + k && g_key_nav;
        RECT t;
        if (hov || (g_menu_f == NC_COLORS + k)) { RECT b = M.it[k]; aimon_draw_fillrr(g, br, &b, S(AT_R_CTRL_SM), P.surface2); }
        t = R(M.it[k].left + S(12), M.it[k].top, M.it[k].right - S(12), M.it[k].bottom);
        aimon_draw_drawtext(g, br, f_row, sf_line, TX(M.text[k]), &t, M.act[k] == MA_DELETE ? P.bad : P.ink);
        if (focus) focus_ring(g, &M.it[k], S(8), P.acc);
    }
}

static void remember_sent(const char *req, BOOL edit, const WCHAR *text)
{
    Sent *s;
    if (g_sent_n == 8) { memmove(g_sent, g_sent + 1, sizeof(Sent) * 7); --g_sent_n; }
    s = &g_sent[g_sent_n++];
    ZeroMemory(s, sizeof(*s));
    snprintf(s->req, sizeof(s->req), "%s", req);
    s->edit = edit;
    if (edit) snprintf(s->id, sizeof(s->id), "%s", g_edit_id);
    lstrcpynW(s->text, text, NT_MEMO + 1);
    s->chip = g_chip;
    s->pick_kind = g_pick_kind;
    s->pick_val = g_pick_val;
    s->pick_due = g_pick_due;
    s->pick_set = g_pick_set;
}

// The send button / Enter: the change goes into the queue and shows at once; the composer is free again.
// TRUE when the change went to the queue (or an edit had nothing to change): Ctrl+Enter then closes the panel.
static BOOL do_send(void)
{
    WCHAR text[NT_MEMO + 2];
    char utf8[NT_MEMO * 3 + 8], req[48];
    long long due = 0;
    int flags = 0, n = field_text(text, NT_MEMO + 2);
    BOOL ok;

    if (n <= 0) { SetFocus(g_ed_text); return FALSE; }
    if (n > text_max()) { _snwprintf(g_problem, 200, L"%d / %d", n, text_max()); relayout(); return FALSE; }
    menu_close();
    if (g_arc_view) { g_arc_view = FALSE; notes_arc_close(); }   // a new note: back to the list it goes in
    w_to_utf8(text, utf8, sizeof(utf8));
    if (g_editing) {
        WCHAR old[NT_MEMO + 2];
        lstrcpynW(old, g_edit_text, NT_MEMO + 2);
        if (wcscmp(old, text) != 0) flags |= JF_TEXT;
        if (g_chip == NP_KEEP || (g_chip == NC_R_NONE && g_edit_due == 0)) {
            // the note's own time stays: no due goes out
        } else {
            due = chip_due_now();
            flags |= JF_DUE;
        }
        if (!flags) { stop_edit(); return TRUE; }
        remember_before();
        ok = queue_job_ex(JOB_SET, g_edit_id, utf8, due, flags, req);
    } else {
        due = g_tab ? 0 : chip_due_now();
        remember_before();
        ok = queue_job_ex(JOB_ADD, NULL, utf8, due, g_tab ? JF_MEMO : 0, req);   // last in the list on show
    }
    if (!ok) { set_problem(TX(T_NOTE_FAIL)); relayout(); return FALSE; }
    if (!g_editing) {   // the account clears its draft with the add; until then the sent text counts as synced, so a draft read before is not put back
        EnterCriticalSection(&g_cs);
        lstrcpynW(g_synced, text, NT_MEMO + 2);
        LeaveCriticalSection(&g_cs);
    }
    remember_sent(req, g_editing, text);
    snprintf(g_flash_req, sizeof(g_flash_req), "%s", req);
    g_flash_edit[0] = 0;
    if (g_editing) snprintf(g_flash_edit, sizeof(g_flash_edit), "%s", g_edit_id);
    if (g_editing) {
        stop_edit();   // the field gets the new note that was being typed
        rows_rebuild();
    } else {
        set_field_text(L"");
        g_chip = NC_R_NONE;
        g_pick_set = FALSE;
        g_pick_cal = FALSE;
        if (g_time_open) time_close(FALSE);
        set_problem(NULL);
        chips_build();
        if (cal_on()) cal_pick_day(g_cal_day);   // the next to-do goes on the same day
        rows_rebuild();
        {   // the new row: into view
            int i;
            for (i = 0; i < g_nrow; ++i) if (g_row[i].pending && strcmp(g_row[i].req, req) == 0) { relayout(); ensure_visible(i); break; }
        }
    }
    relayout();
    return TRUE;
}

// A change was refused or the retries gave up: it is off the list already (the job left the queue); the typed text comes back
// unless something else is being typed, and the problem line says why.
static void on_fail(const char *req, const WCHAR *words, BOOL gone)
{
    Sent *s = NULL;
    int i;
    for (i = 0; i < g_sent_n; ++i) if (strcmp(g_sent[i].req, req) == 0) s = &g_sent[i];
    set_problem(gone ? TX(T_NT_GONE) : words[0] ? words : TX(T_NOTE_FAIL));
    if (strcmp(g_flash_req, req) == 0) { g_flash_req[0] = 0; g_flash_edit[0] = 0; }
    rows_rebuild();
    if (s) {
        WCHAR cur[NT_MEMO + 2];
        BOOL free_composer = !g_editing && field_text(cur, NT_MEMO + 2) == 0;
        if (!free_composer && s->edit && !gone) {
            snprintf(g_lost_id, sizeof(g_lost_id), "%s", s->id);
            lstrcpynW(g_lost, s->text, NT_MEMO + 2);
        }
        if (free_composer) {
            int at = s->edit && !gone ? row_index(s->id) : -1;
            WCHAR keep[200];
            lstrcpynW(keep, g_problem, 200);
            if (at >= 0) start_edit(at);
            set_field_text(s->text);
            g_chip = s->chip == NP_KEEP && at < 0 ? NC_R_NONE : s->chip;
            g_pick_kind = s->pick_kind;
            g_pick_val = s->pick_val;
            g_pick_due = s->pick_due;
            g_pick_set = s->pick_set;
            set_problem(keep);
            chips_build();
        }
    }
    relayout();
}

// ---------------------------------------------------------------------------
// Layout

static BOOL list_loading(void) { return !g_ui_loaded && !g_load_fail; }
static BOOL list_failed(void) { return !g_ui_loaded && g_load_fail; }

static int row_text_r(void) { return L.W - S(80); }   // the text ends before the row's two buttons (복사 and the menu)
static int row_text_w(void) { return row_text_r() - row_text_x(); }

// The heading above row i (a string id), -1 none: 고정됨 over the pinned notes, 기타 over the rest while some are pinned, 완료 over the done ones.
static int row_head(int i)
{
    if (g_pin_n > 0 && i == 0) return T_NT_PINNED;
    if (g_pin_n > 0 && i == g_pin_n && i < g_open_n) return T_NT_OTHERS;
    if (i == g_done_at) return T_NOTE_DONE;
    return -1;
}

// A month on screen: its title with ‹ ›, the weekday letters, the grid of days (rows of 7 from Sunday).
typedef struct { RECT title, prev, next, grid; int ym, rows, cw, ch, lead, len; long long first; } Month;
static Month g_mo_view, g_mo_pk;

static int month_rows(int ym)
{
    long long first = ym_first(ym);
    return (nc_weekday(first) + nc_month_len(ym / 12, ym % 12 + 1) + 6) / 7;
}

static void month_geo(Month *mo, RECT a, int ym, int ch)
{
    int gl;
    mo->ym = ym;
    mo->first = ym_first(ym);
    mo->lead = nc_weekday(mo->first);
    mo->len = nc_month_len(ym / 12, ym % 12 + 1);
    mo->rows = (mo->lead + mo->len + 6) / 7;
    mo->next = R(a.right - S(10) - S(36), a.top + S(2), a.right - S(10), a.top + S(38));
    mo->prev = R(mo->next.left - S(40), mo->next.top, mo->next.left - S(4), mo->next.bottom);
    mo->title = R(a.left + S(18), a.top, mo->prev.left - S(4), a.top + S(40));
    mo->cw = (a.right - a.left - S(20)) / 7;
    if (mo->cw > S(48)) mo->cw = S(48);
    gl = a.left + (a.right - a.left - 7 * mo->cw) / 2;
    mo->ch = ch;
    mo->grid = R(gl, a.top + S(40) + S(22), gl + 7 * mo->cw, a.top + S(40) + S(22) + mo->rows * ch);
}

// The day under (x, y), or -1 day before the month (none).
static long long month_day_at(const Month *mo, int x, int y)
{
    int c, r, i;
    if (!in_rect(&mo->grid, x, y)) return mo->first - 1;
    c = (x - mo->grid.left) / mo->cw;
    r = (y - mo->grid.top) / mo->ch;
    i = r * 7 + c - mo->lead;
    return i >= 0 && i < mo->len ? mo->first + i : mo->first - 1;
}

static RECT month_cell(const Month *mo, long long day)
{
    int i = (int)(day - mo->first) + mo->lead, x = mo->grid.left + (i % 7) * mo->cw, y = mo->grid.top + (i / 7) * mo->ch;
    return R(x, y, x + mo->cw, y + mo->ch);
}

// ---------------------------------------------------------------------------
// Checklist lines and #labels in a note's text (feat >= 2)

#define CHK_MAX 64
typedef struct { int line; RECT box; } ChkBox;   // a checklist line's box: its line number (among all lines) and where it is drawn

static BOOL text_rich(const WCHAR *t)
{
    int at = 0, s, e;
    for (;;) {
        int end = nc_line_end(t, at);
        if (nc_check_line(t + at, end - at, NULL, NULL, NULL)) return TRUE;
        if (!t[end]) break;
        at = end + 1;
    }
    return nc_label_span(t, 0, &s, &e) != 0;
}

static BOOL row_rich(const Row *r) { return notes_feat2() && !cal_on() && text_rich(r->text); }
static int rich_lines(void) { return g_tab ? 8 : 6; }

// "2/5 done" for a note with a checklist.
static BOOL row_prog(const Row *r, WCHAR *out, size_t cch)
{
    int d, a;
    out[0] = 0;
    if (!notes_feat2() || cal_on()) return FALSE;
    nc_check_progress(r->text, &d, &a);
    if (!a) return FALSE;
    _snwprintf(out, cch, TX(T_NT_CHECK_PROG), d, a);
    out[cch - 1] = 0;
    return TRUE;
}

typedef GpStatus (WINGDIPAPI *MeasureRangesFn)(GpGraphics *, const WCHAR *, INT, const GpFont *, const RectF *, const GpStringFormat *, INT, GpRegion **);
static MeasureRangesFn measure_ranges(void)
{
    static MeasureRangesFn fn;
    static BOOL tried;
    if (!tried) {   // the flat API's name is there, MinGW's C header does not declare it
        HMODULE m = GetModuleHandleW(L"gdiplus.dll");
        fn = m ? (MeasureRangesFn)(void *)GetProcAddress(m, "GdipMeasureCharacterRanges") : NULL;
        tried = TRUE;
    }
    return fn;
}

// A line of a note: its #labels in the accent, the rest in col.
static void rich_text(GpGraphics *g, GpSolidFill *br, GpFont *font, const WCHAR *text, const RECT *rc, unsigned int col, unsigned int acc)
{
    CharacterRange cr[8];
    GpRegion *reg[8];
    RectF lay;
    MeasureRangesFn measure = measure_ranges();
    int n = 0, from = 0, s, e, k, got = 0;
    GraphicsState st;
    while (n < 8 && nc_label_span(text, from, &s, &e)) { cr[n].First = s; cr[n].Length = e - s; ++n; from = e; }
    lay.X = (REAL)rc->left; lay.Y = (REAL)rc->top; lay.Width = (REAL)(rc->right - rc->left); lay.Height = (REAL)(rc->bottom - rc->top);
    for (k = 0; k < n && measure; ++k) {
        GpStringFormat *fmt = NULL;
        reg[k] = NULL;
        if (GdipCloneStringFormat(sf_wrap, &fmt) != Ok) break;
        if (GdipSetStringFormatMeasurableCharacterRanges(fmt, 1, &cr[k]) == Ok && GdipCreateRegion(&reg[k]) == Ok) {
            if (measure(g, text, -1, font, &lay, fmt, 1, &reg[k]) == Ok) ++got;
            else { GdipDeleteRegion(reg[k]); reg[k] = NULL; }
        }
        GdipDeleteStringFormat(fmt);
        if (!reg[k]) break;
    }
    if (!got) { aimon_draw_drawtext(g, br, font, sf_wrap, text, rc, col); return; }
    if (GdipSaveGraphics(g, &st) == Ok) {   // the text without the labels, then each label in the accent
        for (k = 0; k < got; ++k) GdipSetClipRegion(g, reg[k], CombineModeExclude);
        aimon_draw_drawtext(g, br, font, sf_wrap, text, rc, col);
        GdipRestoreGraphics(g, st);
    }
    for (k = 0; k < got; ++k) {
        if (GdipSaveGraphics(g, &st) == Ok) {
            GdipSetClipRegion(g, reg[k], CombineModeIntersect);
            aimon_draw_drawtext(g, br, font, sf_wrap, text, rc, acc);
            GdipRestoreGraphics(g, st);
        }
        GdipDeleteRegion(reg[k]);
    }
}

// A checklist box: an outline, or filled with a tick.
static void chk_box(GpGraphics *g, GpSolidFill *br, const RECT *b, BOOL ticked, BOOL hot, unsigned int line, unsigned int fillc, unsigned int tickc)
{
    double cx = (b->left + b->right) / 2.0, cy = (b->top + b->bottom) / 2.0;
    if (hot) {
        RECT halo = *b;
        InflateRect(&halo, S(5), S(5));
        aimon_draw_fillrr(g, br, &halo, S(AT_R_CTRL_SM), fadec(line, 0.14));
    }
    if (ticked) {
        aimon_draw_fillrr(g, br, b, S(AT_R_CHECK), fillc);
        tick(g, cx, cy, (double)(b->right - b->left) * 0.6, 1.8 * (double)S(1), tickc);
    } else aimon_draw_strokerr(g, b, S(AT_R_CHECK), 1.7 * (double)S(1), line);
}

// A note's text line by line, a checklist line with its box in front: drawn when g is given, and measured; the boxes' places go to boxes.
// Returns the height. At most maxlines lines' worth of height; the rest of a long note is cut (the last line gets its dots).
static int rich_walk(GpGraphics *g, GpSolidFill *br, const Row *r, int ri, int x, int y, int w, int maxlines, unsigned int ink, unsigned int mute,
                     unsigned int acc, unsigned int fill, ChkBox *boxes, int *nb, int cap)
{
    static WCHAR seg[NT_MEMO + 2];
    const WCHAR *t = r->text;
    int at = 0, line = 0, used = 0, one = (int)(line_h(f_row) + 0.99), shown = 0, bs = S(16);
    int hot = g_hover.k == H_BOX && g_hover.i / 1024 == ri ? g_hover.i % 1024 : -1;
    if (nb) *nb = 0;
    for (;;) {
        int end = nc_line_end(t, at), len = end - at, indent = 0, ticked = 0, words = 0, tx = x, tw = w, h, from = at;
        BOOL chk = nc_check_line(t + at, len, &indent, &ticked, &words);
        GpFont *font = r->done || (chk && ticked) ? f_row_done : f_row;
        if (chk) {
            tx = x + (indent > 8 ? 8 : indent) * S(6) + bs + S(8);
            tw = w - (tx - x);
            from = at + words;
            len = end - from;
        }
        if (len > NT_MEMO) len = NT_MEMO;
        memcpy(seg, t + from, (size_t)len * sizeof(WCHAR));
        seg[len] = 0;
        if (shown >= maxlines) break;
        h = text_h(font, seg, tw, 1000);
        {   // counted in lines of this text (a Korean or Japanese line is a little taller than a Latin one)
            int hl = text_h(font, seg, 100000, 1), n = (h + hl / 2) / (hl > 0 ? hl : 1);
            if (n < 1) n = 1;
            if (shown + n > maxlines) { n = maxlines - shown; h = n * hl; }
            shown += n;
        }
        if (chk) {
            RECT b = R(tx - S(8) - bs, y + used + (one - bs) / 2, tx - S(8), y + used + (one - bs) / 2 + bs);
            if (g) chk_box(g, br, &b, ticked, line == hot, mute, fill ? ink : P.acc, fill ? fill : P.acc_ink);
            if (boxes && nb && *nb < cap) { boxes[*nb].line = line; boxes[*nb].box = b; ++*nb; }
        }
        if (g && len > 0) {
            RECT rc = R(tx, y + used, tx + tw, y + used + h);
            unsigned int col = chk && ticked ? mute : ink;
            rich_text(g, br, font, seg, &rc, col, col == ink ? acc : mute);
        }
        used += h;
        ++line;
        if (!t[end]) break;
        at = end + 1;
    }
    return used < one ? one : used;
}

static void lab_chip_text(int k, WCHAR *out)
{
    if (k == 0) { lstrcpynW(out, TX(T_NT_LABEL_ALL), NC_LABEL_LEN + 2); return; }
    out[0] = L'#';
    lstrcpynW(out + 1, g_labs.w[k - 1], NC_LABEL_LEN + 1);
}

// The checklist box of a note's line ticked or unticked: the text goes to the server like an edit.
static void do_box(int ri, int line)
{
    WCHAR out[NT_MEMO + 2];
    char utf8[NT_MEMO * 3 + 8];
    Row *r;
    if (ri < 0 || ri >= g_nrow || g_arc_view || g_mv >= 0) return;
    r = &g_row[ri];
    if (!r->id[0] || (g_editing && strcmp(g_edit_id, r->id) == 0)) return;
    if (!nc_check_toggle(r->text, line, out, NT_MEMO + 2)) return;
    w_to_utf8(out, utf8, sizeof(utf8));
    if (!queue_job_ex(JOB_SET, r->id, utf8, 0, JF_TEXT, NULL)) { set_problem(TX(T_NOTE_FAIL)); relayout(); return; }
    rows_rebuild();
    relayout();
}

static void lab_pick(int k)
{
    if (k <= 0 || k > g_labs.n || (g_lab[0] && _wcsicmp(g_lab, g_labs.w[k - 1]) == 0)) g_lab[0] = 0;
    else lstrcpynW(g_lab, g_labs.w[k - 1], NC_LABEL_LEN + 1);
    g_scroll = 0;
    g_frow = 0;
    rows_rebuild();
    relayout();
    if (k > 0 && k <= L.nlab) {   // the chip picked shows whole
        const RECT *c = &L.labc[k];
        if (c->right > L.W - S(8)) g_lab_x += c->right - (L.W - S(8));
        else if (c->left < S(8)) g_lab_x += c->left - S(8);
        relayout();
    }
}

static void draw_labels(GpGraphics *g, GpSolidFill *br)
{
    int k;
    if (!L.lab_on) return;
    GdipSetClipRectI(g, 0, L.lab.top, L.W, L.lab.bottom - L.lab.top, CombineModeReplace);
    for (k = 0; k < L.nlab; ++k) {
        RECT c = L.labc[k];
        WCHAR t[NC_LABEL_LEN + 2];
        BOOL on = k == 0 ? !g_lab[0] : g_lab[0] && _wcsicmp(g_lab, g_labs.w[k - 1]) == 0;
        BOOL hov = g_hover.k == H_LAB && g_hover.i == k, prs = g_press.k == H_LAB && g_press.i == k && g_press_in;
        unsigned int bg = on ? (hov || prs ? P.acc_hover : P.acc) : (hov || prs ? P.press : P.surface2);
        if (c.right < 0 || c.left > L.W) continue;
        lab_chip_text(k, t);
        aimon_draw_fillrr(g, br, &c, S(AT_R_CHIP), bg);
        if (P.hc && !on) aimon_draw_strokerr(g, &c, S(AT_R_CHIP), 1, P.ink);
        aimon_draw_drawtext(g, br, on ? f_chip_b : f_chip, sf_center, t, &c, on ? P.acc_ink : P.ink2);
    }
    GdipResetClip(g);
}

// ---- the composer's checklist: the button and Enter

// The field's text with "\n" line breaks (not trimmed) and its selection in the same units.
static void field_lf(WCHAR *lf, int cch, int *a, int *b)
{
    WCHAR raw[NT_MEMO * 2 + 4];
    DWORD s = 0, e = 0;
    int i, n = 0;
    raw[0] = 0;
    *a = *b = 0;
    if (!g_ed_text) { lf[0] = 0; return; }
    GetWindowTextW(g_ed_text, raw, NT_MEMO * 2 + 3);
    SendMessageW(g_ed_text, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
    for (i = 0; raw[i] && n < cch - 1; ++i) {
        if ((DWORD)i == s) *a = n;
        if ((DWORD)i == e) *b = n;
        if (raw[i] == L'\r') continue;
        lf[n++] = raw[i];
    }
    if (s >= (DWORD)i) *a = n;
    if (e >= (DWORD)i) *b = n;
    lf[n] = 0;
}

static void field_put(const WCHAR *lf, int a, int b)
{
    int i, ra = a, rb = b;
    for (i = 0; lf[i] && i < b; ++i) if (lf[i] == L'\n') { if (i < a) ++ra; ++rb; }
    set_field_text(lf);
    SendMessageW(g_ed_text, EM_SETSEL, (WPARAM)ra, (LPARAM)rb);
    SetFocus(g_ed_text);
    relayout();
}

static void do_check_btn(void)
{
    static WCHAR lf[NT_MEMO * 2 + 4], out[NT_MEMO * 2 + 4];
    int a, b, na, nb;
    if (!g_ed_text) return;
    field_lf(lf, NT_MEMO * 2 + 4, &a, &b);
    if (!nc_check_button(lf, a, b, out, NT_MEMO + 2, &na, &nb)) { _snwprintf(g_problem, 200, L"%d / %d", (int)wcslen(lf), text_max()); relayout(); return; }
    field_put(out, na, nb);
}

// Enter on a checklist line goes on to the next box (an empty one ends the list); FALSE: not here, Enter sends.
static BOOL check_enter(void)
{
    static WCHAR lf[NT_MEMO * 2 + 4], mid[NT_MEMO * 2 + 4], out[NT_MEMO * 2 + 4];
    int a, b, co, len;
    if (!notes_feat2() || g_cal_tab) return FALSE;
    field_lf(lf, NT_MEMO * 2 + 4, &a, &b);
    len = (int)wcslen(lf);
    if (a > b) { int t = a; a = b; b = t; }
    if (len + 2 > NT_MEMO + 1) return FALSE;
    memcpy(mid, lf, (size_t)a * sizeof(WCHAR));
    mid[a] = L'\n';
    wcscpy(mid + a + 1, lf + b);
    if (!nc_check_enter(mid, a + 1, out, NT_MEMO + 2, &co)) return FALSE;
    field_put(out, co, co);
    return TRUE;
}

static void layout(void)
{
    RECT cl;
    int pad, y, lines, field_h, pill_h, x, rows, i, row_y;

    if (!g_win || !fonts_ensure()) return;
    GetClientRect(g_win, &cl);
    L.W = cl.right;
    L.H = cl.bottom;
    pad = S(12);
    L.head_h = S(52);
    // from the bottom: the text pill, the problem line, the chips, the edit bar, the rule
    lines = (int)SendMessageW(g_ed_text, EM_GETLINECOUNT, 0, 0);
    if (lines < field_lines_min()) lines = field_lines_min();
    if (lines > field_lines_max()) lines = field_lines_max();
    field_h = lines * g_lh;
    pill_h = field_h + S(16);
    if (pill_h < S(40)) pill_h = S(40);
    y = L.H - S(14);
    L.pill = R(pad, y - pill_h, L.W - pad - S(36) - S(8), y);
    L.send = R(L.W - pad - S(36), y - S(38), L.W - pad, y - S(2));
    {   // the button inside the pill's right end: the checklist box
        int slots = 0, bx = L.pill.right - S(8);
        SetRectEmpty(&L.chk);
        if (notes_feat2() && !g_cal_tab) { L.chk = R(bx - S(28), L.pill.bottom - S(36), bx, L.pill.bottom - S(8)); ++slots; }
        L.field = R(L.pill.left + S(16), L.pill.top + (pill_h - field_h) / 2, L.pill.right - S(14) - slots * S(32), L.pill.top + (pill_h - field_h) / 2 + field_h);
    }
    y = L.pill.top - S(8);
    {
        int n = (int)GetWindowTextLengthW(g_ed_text);
        BOOL count = n >= count_from();
        L.line_on = g_problem[0] || count;
        if (L.line_on) {
            L.line = R(pad + S(8), y - S(18), L.W - pad - S(8), y);
            y = L.line.top - S(4);
        }
    }
    // chips wrap (메모장 has none)
    x = pad;
    rows = 1;
    for (i = 0; i < L.nchips; ++i) {
        Chip *c = &L.chips[i];
        int w = (int)(text_w(f_chip_b, c->text) + 0.99) + S(26);
        if (c->kind == NC_R_PICK && g_time_open && w < S(150)) w = S(150);
        if (x + w > L.W - pad && x > pad) { x = pad; ++rows; }
        c->r = R(x, rows - 1, x + w, rows);   // the row number for now
        x += w + S(6);
    }
    if (L.nchips > 0) {
        int total = rows * S(32) + (rows - 1) * S(6);
        int top = y - total;
        for (i = 0; i < L.nchips; ++i) {
            Chip *c = &L.chips[i];
            int row = c->r.top;
            c->r = R(c->r.left, top + row * (S(32) + S(6)), c->r.right, top + row * (S(32) + S(6)) + S(32));
        }
        y = top - S(8);
    }
    if (g_editing) {
        L.edbar = R(0, y - S(30), L.W, y);
        {
            int wc = (int)(text_w(f_small_b, TX(T_NT_CANCEL)) + 0.99) + S(24), wd = (int)(text_w(f_small_b, TX(T_NT_DELETE)) + 0.99) + S(24);
            L.ed_cancel = R(L.W - pad - wc, L.edbar.top, L.W - pad, L.edbar.bottom);
            int wk = (int)(text_w(f_small_b, TX(g_tab ? T_NT_TO_TODO : T_NT_TO_MEMO)) + 0.99) + S(24);
            L.ed_del = R(L.ed_cancel.left - wd, L.edbar.top, L.ed_cancel.left, L.edbar.bottom);
            L.ed_kind = R(L.ed_del.left - wk, L.edbar.top, L.ed_del.left, L.edbar.bottom);
        }
        y = L.edbar.top;
    } else {
        SetRectEmpty(&L.edbar);
        SetRectEmpty(&L.ed_kind);
        SetRectEmpty(&L.ed_del);
        SetRectEmpty(&L.ed_cancel);
    }
    y -= S(8);
    L.rule = R(0, y, L.W, y + 1);
    L.undo_on = bar_on();
    if (L.undo_on) {
        int wb = g_info[0] ? 0 : (int)(text_w(f_undo_b, TX(T_NT_UNDO)) + 0.99) + S(28);
        L.undo = R(pad, y - S(8) - S(44), L.W - pad, y - S(8));
        L.undo_btn = wb ? R(L.undo.right - S(4) - wb, L.undo.top + S(4), L.undo.right - S(4), L.undo.bottom - S(4)) : R(L.undo.right, L.undo.top, L.undo.right, L.undo.bottom);
        L.list_b = L.undo.top - S(4);
    } else {
        SetRectEmpty(&L.undo);
        SetRectEmpty(&L.undo_btn);
        L.list_b = y;
    }
    L.list_t = L.head_h;
    L.close = R(L.W - S(10) - S(36), (L.head_h - S(36)) / 2, L.W - S(10), (L.head_h - S(36)) / 2 + S(36));
    if (!g_tab && !g_cal_tab) L.cal_btn = R(L.close.left - S(4) - S(36), L.close.top, L.close.left - S(4), L.close.bottom);
    else SetRectEmpty(&L.cal_btn);
    if (notes_feat2() && !g_cal_tab && !cal_on()) {   // the 보관함, beside the calendar button
        int right = (g_tab ? L.close.left : L.cal_btn.left) - S(4);
        L.arc_btn = R(right - S(36), L.close.top, right, L.close.bottom);
    } else SetRectEmpty(&L.arc_btn);
    if (cal_on()) {   // 할 일's month over the picked day's list; its cells shrink before the list goes under four rows' room
        int rows = month_rows(g_cal_ym), ch = (L.list_b - L.list_t - S(62) - S(8) - S(120)) / rows;
        if (ch > S(32)) ch = S(32);
        if (ch < S(24)) ch = S(24);
        month_geo(&g_mo_view, R(0, L.head_h, L.W, L.list_b), g_cal_ym, ch);
        L.cal = R(0, L.head_h, L.W, g_mo_view.grid.bottom + S(8));
        L.list_t = L.cal.bottom + 1;
    } else SetRectEmpty(&L.cal);
    L.lab_on = notes_feat2() && !g_cal_tab && !cal_on() && !g_arc_view && g_labs.n > 0;
    L.nlab = 0;
    SetRectEmpty(&L.lab);
    if (L.lab_on) {   // the label chips under the head: 모두 and one per label; they scroll sideways when they do not fit
        int x = S(12), k, max;
        L.lab = R(0, L.head_h, L.W, L.head_h + S(42));
        L.list_t = L.lab.bottom;
        L.nlab = g_labs.n + 1;
        for (k = 0; k < L.nlab; ++k) {
            WCHAR t[NC_LABEL_LEN + 2];
            int w;
            lab_chip_text(k, t);
            w = (int)(text_w(f_chip_b, t) + 0.99) + S(24);
            L.labc[k] = R(x, L.lab.top + S(7), x + w, L.lab.bottom - S(7));
            x += w + S(6);
        }
        L.lab_total = x - S(6) + S(12);
        max = L.lab_total - L.W;
        if (max < 0) max = 0;
        if (g_lab_x > max) g_lab_x = max;
        if (g_lab_x < 0) g_lab_x = 0;
        for (k = 0; k < L.nlab; ++k) OffsetRect(&L.labc[k], -g_lab_x, 0);
    }
    if (g_time_open) {   // the sheet: its head (the day, the time, OK), then the month or the dial
        int wd, wo, x;
        WCHAR t[48];
        L.sheet = R(0, L.head_h, L.W, L.rule.top);
        pk_day_text(t, 48);
        wd = (int)(text_w(f_chip_b, t) + 0.99) + S(24);
        wo = (int)(text_w(f_chip_b, TX(T_NT_OK)) + 0.99) + S(32);
        L.pk_date = R(S(12), L.sheet.top + S(10), S(12) + wd, L.sheet.top + S(46));
        L.pk_ok = R(L.W - S(12) - wo, L.pk_date.top, L.W - S(12), L.pk_date.bottom);
        x = L.pk_date.right + S(10);
        {
            int wn = (int)(text_w(f_big, L"00") + 0.99) + S(12), wc = (int)(text_w(f_big, L":") + 0.99) + S(2);
            int top = L.sheet.top + S(4), bot = L.sheet.top + S(52);
            if (x + 2 * wn + wc > L.pk_ok.left - S(8)) x = L.pk_ok.left - S(8) - 2 * wn - wc;
            L.pk_hour = R(x, top, x + wn, bot);
            L.pk_colon = R(x + wn, top, x + wn + wc, bot);
            L.pk_min = R(x + wn + wc, top, x + 2 * wn + wc, bot);
        }
        L.body = R(0, L.sheet.top + S(58), L.W, L.sheet.bottom - S(6));
        if (g_pk_step == 0) {
            int rows = month_rows(g_pk_ym), ch = (L.body.bottom - L.body.top - S(62)) / rows;
            if (ch > S(40)) ch = S(40);
            month_geo(&g_mo_pk, L.body, g_pk_ym, ch);
        } else {
            int bw = L.body.right - L.body.left, bh = L.body.bottom - L.body.top, r = (bw < bh ? bw : bh) / 2 - S(10);
            if (r > S(132)) r = S(132);
            L.dial_x = (L.body.left + L.body.right) / 2;
            L.dial_y = (L.body.top + L.body.bottom) / 2;
            L.dial_r = r;
        }
    } else SetRectEmpty(&L.sheet);
    {   // the tabs' names are the title
        int k, tx = S(10);
        for (k = 0; k < 3; ++k) {
            int w;
            if (k >= tab_count()) { SetRectEmpty(&L.tab[k]); continue; }
            w = (int)(text_w(f_title, TX(tab_label(k))) + 0.99) + S(20);
            L.tab[k] = R(tx, S(6), tx + w, L.head_h - S(6));
            tx += w + S(2);
        }
    }

    // the list's content
    row_y = S(2);
    for (i = 0; i < g_nrow; ++i) {
        Row *r = &g_row[i];
        int th = row_rich(r) ? rich_walk(NULL, NULL, r, i, row_text_x(), 0, row_text_w(), rich_lines(), 0, 0, 0, 0, NULL, NULL, 0)
                             : text_h(r->done ? f_row_done : f_row, r->text, row_text_w(), g_tab ? 6 : 4), h;
        WCHAR prog[48];
        BOOL label = r->due > 0 || r->pending || row_prog(r, prog, 48);
        if (row_head(i) >= 0) row_y += S(14) + (int)(line_h(f_small_b) + 0.99) + S(4);
        h = S(13) + th + (label ? S(5) + (int)(line_h(f_small_b) + 0.99) : 0) + S(12);
        if (h < S(52)) h = S(52);
        r->th = th;
        r->top = row_y;
        r->h = h;
        row_y += h;
    }
    L.content_h = row_y + S(8);
    L.scroll_max = L.content_h - (L.list_b - L.list_t);
    if (L.scroll_max < 0) L.scroll_max = 0;
    if (g_scroll > L.scroll_max) g_scroll = L.scroll_max;
    if (g_scroll < 0) g_scroll = 0;
    if (L.scroll_max > 0) {
        int vis = L.list_b - L.list_t, th = vis * vis / L.content_h, track;
        if (th < S(28)) th = S(28);
        track = vis - th;
        L.thumb = R(L.W - S(9), L.list_t + (L.scroll_max ? track * g_scroll / L.scroll_max : 0), L.W - S(3),
                    L.list_t + (L.scroll_max ? track * g_scroll / L.scroll_max : 0) + th);
    } else SetRectEmpty(&L.thumb);
    menu_geo();
}

static void ensure_visible(int i)
{
    int top, bottom, vis;
    if (i < 0 || i >= g_nrow || !g_win) return;
    layout();
    vis = L.list_b - L.list_t;
    top = g_row[i].top - (row_head(i) >= 0 ? S(36) : 0);
    bottom = g_row[i].top + g_row[i].h;
    if (top < g_scroll) g_scroll = top - S(8);
    else if (bottom > g_scroll + vis) g_scroll = bottom - vis + S(8);
    if (g_scroll > L.scroll_max) g_scroll = L.scroll_max;
    if (g_scroll < 0) g_scroll = 0;
}

static RECT row_rect(int i) { return R(0, L.list_t + g_row[i].top - g_scroll, L.W, L.list_t + g_row[i].top - g_scroll + g_row[i].h); }
static RECT row_check(int i) { RECT r = row_rect(i); return R(S(6), r.top + S(3), S(52), r.top + S(49)); }
static RECT row_trash(int i) { RECT r = row_rect(i); return R(L.W - S(8) - S(36), r.top + S(8), L.W - S(8), r.top + S(8) + S(36)); }
static RECT row_copy(int i) { RECT r = row_trash(i); OffsetRect(&r, -S(36), 0); return r; }
static BOOL on_row(int k) { return k == H_ROW || k == H_CHECK || k == H_TRASH || k == H_MORE || k == H_COPY; }   // the pointer keeps the row's buttons on show

static Hit hit_at(int x, int y)
{
    Hit h = {H_NONE, 0};
    int i;
    if (g_menu_on) {   // the note's menu takes every click: its swatches and items, anything else closes it
        int k;
        if (!in_rect(&M.card, x, y)) { h.k = H_MENU_OUT; return h; }
        for (k = 0; M.colors && k < NC_COLORS; ++k) {
            RECT c = M.sw[k];
            InflateRect(&c, S(3), S(3));
            if (in_rect(&c, x, y)) { h.k = H_MENU_SW; h.i = k; return h; }
        }
        for (k = 0; k < M.nit; ++k) if (in_rect(&M.it[k], x, y)) { h.k = H_MENU_IT; h.i = k; return h; }
        h.k = H_MENU_BG;
        return h;
    }
    if (in_rect(&L.close, x, y)) { h.k = H_CLOSE; return h; }
    for (i = 0; i < 3; ++i) if (in_rect(&L.tab[i], x, y)) { h.k = H_TAB; h.i = i; return h; }
    if (!g_tab && !g_cal_tab && in_rect(&L.cal_btn, x, y)) { h.k = H_CAL_BTN; return h; }
    if (in_rect(&L.arc_btn, x, y)) { h.k = H_ARC_BTN; return h; }
    if (y < L.head_h) { h.k = H_HEAD; return h; }
    if (g_cal_tab) return h;   // the body is the calendar pane's own window
    if (g_time_open && in_rect(&L.sheet, x, y)) {
        long long now_day = today_local();
        if (in_rect(&L.pk_date, x, y)) h.k = H_PK_DATE;
        else if (in_rect(&L.pk_hour, x, y)) h.k = H_PK_HOUR;
        else if (in_rect(&L.pk_min, x, y)) h.k = H_PK_MIN;
        else if (in_rect(&L.pk_ok, x, y)) h.k = H_PK_OK;
        else if (g_pk_step == 0) {
            long long day = month_day_at(&g_mo_pk, x, y);
            if (in_rect(&g_mo_pk.prev, x, y) && g_pk_ym > day_ym(now_day)) h.k = H_CAL_PREV;
            else if (in_rect(&g_mo_pk.next, x, y)) h.k = H_CAL_NEXT;
            else if (day >= g_mo_pk.first && day >= now_day) { h.k = H_CAL_DAY; h.i = (int)(day - g_mo_pk.first); }
            else h.k = H_SHEET;
        } else {
            double dx = x - L.dial_x, dy = y - L.dial_y;
            h.k = dx * dx + dy * dy <= (double)(L.dial_r + S(6)) * (L.dial_r + S(6)) ? H_DIAL : H_SHEET;
        }
        return h;
    }
    if (cal_on() && in_rect(&L.cal, x, y)) {
        long long day = month_day_at(&g_mo_view, x, y);
        if (in_rect(&g_mo_view.prev, x, y)) h.k = H_CAL_PREV;
        else if (in_rect(&g_mo_view.next, x, y)) h.k = H_CAL_NEXT;
        else if (day >= g_mo_view.first) { h.k = H_CAL_DAY; h.i = (int)(day - g_mo_view.first); }
        else h.k = H_HEAD;
        return h;
    }
    if (L.lab_on && in_rect(&L.lab, x, y)) {
        for (i = 0; i < L.nlab; ++i) if (in_rect(&L.labc[i], x, y)) { h.k = H_LAB; h.i = i; return h; }
        return h;
    }
    if (L.undo_on && in_rect(&L.undo_btn, x, y)) { h.k = H_UNDO; return h; }
    if (g_editing && in_rect(&L.ed_kind, x, y)) { h.k = H_ED_KIND; return h; }
    if (g_editing && in_rect(&L.ed_del, x, y)) { h.k = H_ED_DEL; return h; }
    if (g_editing && in_rect(&L.ed_cancel, x, y)) { h.k = H_ED_CANCEL; return h; }
    for (i = 0; i < L.nchips; ++i) if (in_rect(&L.chips[i].r, x, y)) { h.k = H_CHIP; h.i = i; return h; }
    if (in_rect(&L.send, x, y)) { h.k = H_SEND; return h; }
    if (in_rect(&L.chk, x, y)) { h.k = H_CHK; return h; }
    if (in_rect(&L.pill, x, y)) { h.k = H_PILL; return h; }
    if (y >= L.list_t && y < L.list_b) {
        if (L.scroll_max > 0 && x >= L.W - S(16)) { h.k = H_THUMB; return h; }
        for (i = 0; i < g_nrow; ++i) {
            RECT r = row_rect(i), t = row_trash(i), cp = row_copy(i);
            if (!in_rect(&r, x, y)) continue;
            if (!g_row[i].id[0]) return h;
            h.i = i;
            if (g_mv < 0 && !g_arc_view && row_rich(&g_row[i])) {   // a box of a checklist line
                ChkBox bx[CHK_MAX];
                int nb = 0, b;
                rich_walk(NULL, NULL, &g_row[i], i, row_text_x(), r.top + S(13), row_text_w(), rich_lines(), 0, 0, 0, 0, bx, &nb, CHK_MAX);
                for (b = 0; b < nb; ++b) {
                    RECT hb = bx[b].box;
                    InflateRect(&hb, S(10), S(3));
                    if (in_rect(&hb, x, y)) { h.k = H_BOX; h.i = i * 1024 + bx[b].line; return h; }
                }
            }
            if ((on_row(g_hover.k) || g_zone == Z_LIST) && (g_hover.i == i || (g_zone == Z_LIST && g_frow == i))) {
                if (in_rect(&t, x, y)) { h.k = notes_feat2() ? H_MORE : H_TRASH; return h; }
                if (in_rect(&cp, x, y)) { h.k = H_COPY; return h; }
            }
            h.k = x < S(52) && !g_tab && !g_arc_view ? H_CHECK : H_ROW;
            return h;
        }
    }
    return h;
}

// ---------------------------------------------------------------------------
// Drawing

static void when_text(const Row *r, WCHAR *out, size_t cch, unsigned int *col, BOOL *bold, long long now)
{
    out[0] = 0;
    *bold = FALSE;
    *col = P.ink3;
    if (r->pending) {   // not on the server yet: 저장 중, or with no connection 연결되면 저장돼요 (kept in "<settings>.notes")
        lstrcpynW(out, TX(g_offline ? T_NT_OFFLINE_ROW : T_NT_PENDING), (int)cch);
        if (r->due > 0) {
            WCHAR at[64];
            when_label(at, 64, r->due);
            if (wcslen(out) + wcslen(at) + 4 < cch) { wcscat(out, L" \u00B7 "); wcscat(out, at); }
        }
        return;
    }
    if (r->due <= 0) return;
    when_label(out, cch, r->due);
    if (r->done) return;
    *bold = TRUE;
    if (r->due <= now) {
        WCHAR late[96];
        nc_fmt1(late, 96, TX(T_NT_LATE), out);
        lstrcpynW(out, late, (int)cch);
        *col = P.bad;
    } else *col = P.acc;
}

// `which` >= 0: an empty state (aimon_empty.c: the art when there is room, the title and the line centred in the list);
// -1: a plain status message at the top of the list (the archive's).
static void draw_message(GpGraphics *g, GpSolidFill *br, const WCHAR *head, const WCHAR *hint, int which)
{
    if (which >= 0) {
        RECT area = R(0, L.list_t, L.W, L.list_b);
        AeStyle st = {f_title, f_count, P.ink, P.ink2, S(100) / 100.0};
        aimon_draw_empty(g, br, which, &area, &st, head, hint);
        return;
    }
    RECT a = R(S(28), L.list_t + S(26), L.W - S(28), L.list_t + S(26));
    int hh = text_h(f_msg, head, L.W - S(56), 3);
    a.bottom = a.top + hh;
    {
        GpStringFormat *fmt = NULL;
        if (GdipCreateStringFormat(StringFormatFlagsLineLimit, 0, &fmt) == Ok) {
            GdipSetStringFormatAlign(fmt, StringAlignmentCenter);
            GdipSetStringFormatTrimming(fmt, StringTrimmingEllipsisCharacter);
            aimon_draw_drawtext(g, br, f_msg, fmt, head, &a, P.ink2);
            if (hint) {
                RECT b = R(S(28), a.bottom + S(6), L.W - S(28), a.bottom + S(6) + text_h(f_hint, hint, L.W - S(56), 4));
                aimon_draw_drawtext(g, br, f_hint, fmt, hint, &b, P.ink3);
            }
            GdipDeleteStringFormat(fmt);
        }
    }
}

// Three rows of bars while the first read is on its way.
static void draw_skeleton(GpGraphics *g, GpSolidFill *br)
{
    int k;
    for (k = 0; k < 3; ++k) {
        int y = L.list_t + S(2) + k * S(56);
        RECT b1 = R(S(56), y + S(14), S(56) + (row_text_r() - S(56)) * (k == 1 ? 55 : 72) / 100, y + S(14) + S(12));
        RECT b2 = R(S(56), y + S(32), S(56) + (row_text_r() - S(56)) * 34 / 100, y + S(32) + S(10));
        GpPen *pen = pen_make(P.surface2, 2.0 * (double)S(1));
        if (pen) {
            GdipDrawEllipse(g, pen, (REAL)(S(29) - S(11)), (REAL)(y + S(26) - S(11)), (REAL)S(22), (REAL)S(22));
            GdipDeletePen(pen);
        }
        aimon_draw_fillrr(g, br, &b1, S(6), P.surface2);
        aimon_draw_fillrr(g, br, &b2, S(5), P.surface2);
    }
}

// The held row's top in the window: under the pointer, kept within the open notes.
static int mv_top(void)
{
    int top = g_mv_y - g_mv_grab, lo, hi;
    if (g_mv < 0 || g_open_n <= 0) return 0;
    lo = L.list_t + g_row[0].top - g_scroll;
    hi = L.list_t + g_row[g_open_n - 1].top + g_row[g_open_n - 1].h - g_scroll - g_row[g_mv].h;
    if (top > hi) top = hi;
    if (top < lo) top = lo;
    return top;
}

static RECT mv_rect(void) { int t = mv_top(); return R(0, t, L.W, t + g_row[g_mv].h); }

// Where the held row would land: among the others, after those whose middle is above its own.
static void mv_aim(void)
{
    int j, h, c, t = 0;
    if (g_mv < 0) return;
    h = g_row[g_mv].h;
    c = mv_top() - L.list_t + g_scroll + h / 2;
    for (j = 0; j < g_open_n; ++j) {
        int top;
        if (j == g_mv) continue;
        top = g_row[j].top - (j > g_mv ? h : 0);
        if (top + g_row[j].h / 2 < c) ++t;
    }
    g_mv_to = t;
}

// How far below its place row j is drawn while the held one would land at g_mv_to (the others make room).
static double mv_want(int j)
{
    int h, rank;
    if (g_mv < 0 || j == g_mv || j >= g_open_n) return 0;
    h = g_row[g_mv].h;
    rank = j < g_mv ? j : j - 1;
    return (double)((rank >= g_mv_to ? h : 0) - (j > g_mv ? h : 0));
}

// One row at rr: its place (moved by off), or lifted where the drag holds it.
// Three dots: the note's menu.
static void dots_icon(GpGraphics *g, GpSolidFill *br, const RECT *r, unsigned int col)
{
    double cx = (r->left + r->right) / 2.0, cy = (r->top + r->bottom) / 2.0, u = (double)S(1);
    int k;
    for (k = -1; k <= 1; ++k) circle(g, br, cx + k * 6 * u, cy, 1.8 * u, col);
}

// A pushpin: the font's, else a dot.
static void pin_icon(GpGraphics *g, GpSolidFill *br, const RECT *r, unsigned int col)
{
    if (f_icon_s) glyph(g, br, 0xE840, r, col, TRUE);
    else circle(g, br, (r->left + r->right) / 2.0, (r->top + r->bottom) / 2.0, 3.0 * (double)S(1), col);
}

// A box with a lid: the 보관함.
static void archive_icon(GpGraphics *g, const RECT *r, unsigned int col)
{
    double u = (double)S(1), cx = (r->left + r->right) / 2.0, cy = (r->top + r->bottom) / 2.0;
    RECT lid = R((int)(cx - 8 * u), (int)(cy - 7 * u), (int)(cx + 8 * u), (int)(cy - 2 * u));
    RECT body = R((int)(cx - 6.5 * u), (int)(cy - 2 * u), (int)(cx + 6.5 * u), (int)(cy + 7 * u));
    GpPen *pen = pen_make(col, 1.5 * u);
    aimon_draw_strokerr(g, &lid, S(AT_R_BAR), 1.5 * u, col);
    aimon_draw_strokerr(g, &body, S(AT_R_BAR), 1.5 * u, col);
    if (pen) {
        GdipDrawLine(g, pen, (REAL)(cx - 2.5 * u), (REAL)(cy + 1.5 * u), (REAL)(cx + 2.5 * u), (REAL)(cy + 1.5 * u));
        GdipDeletePen(pen);
    }
}

// A note's own colour as a card: the colour mixed into the surface, 12 % in light and 18 % in dark (DESIGN.md "Colour card"),
// so the ink stays the panel's ink; the full colour shows only in the picker dot.
static unsigned int note_tint(int c)
{
    return 0xff000000u | (over(P.surface, fadec(0xff000000u | nc_color_fill(c, P.dark), P.dark ? AT_TINT_DARK : AT_TINT_LIGHT)) & 0xffffff);
}

static void draw_row(GpGraphics *g, GpSolidFill *br, int i, RECT rr, long long now, double flash, BOOL lifted)
{
    Row *r = &g_row[i];
    BOOL still = g_mv < 0;
    BOOL hov = still && ((on_row(g_hover.k) && g_hover.i == i) || (g_hover.k == H_BOX && g_hover.i / 1024 == i));
    BOOL menued = g_menu_on && r->id[0] && strcmp(g_menu_id, r->id) == 0;
    unsigned int fill = notes_feat2() && !P.hc && r->c ? note_tint(r->c) : 0;   // a coloured note: its colour as a 12 % (dark 18 %) tint of the surface; the text stays ink
    unsigned int ink = P.ink, mute = P.ink3, acc = P.acc;
    BOOL prs = still && g_press.k == H_ROW && g_press.i == i && g_press_in;
    BOOL edited = g_editing && strcmp(g_edit_id, r->id) == 0 && r->id[0];
    BOOL ringed = still && g_zone == Z_LIST && g_frow == i && g_key_nav;
    BOOL show_trash = still && r->id[0] && (hov || (g_zone == Z_LIST && g_frow == i));
    BOOL copied = still && r->id[0] && strcmp(g_copied, r->id) == 0;
    double cx = S(29), cy = rr.top + S(26);
    int tx = row_text_x();
    WCHAR when[96];
    unsigned int wcol;
    BOOL wbold;
    RECT tr;
    if (row_head(i) >= 0 && !lifted) {
        RECT h = R(S(20), rr.top - S(4) - (int)(line_h(f_small_b) + 0.99), L.W - S(20), rr.top - S(4));
        h.top = h.bottom - (int)(line_h(f_small_b) + 0.99);
        aimon_draw_drawtext(g, br, f_small_b, sf_line, TX(row_head(i)), &h, P.ink3);
    }
    if (lifted) {   // held above the others: a card with a soft shadow
        RECT card = rr;
        int k;
        InflateRect(&card, -S(6), 0);
        for (k = 3; k >= 1; --k) {
            RECT sh = card;
            InflateRect(&sh, k * S(2), k * S(2));
            OffsetRect(&sh, 0, S(3));
            aimon_draw_fillrr(g, br, &sh, S(AT_R_CARD) + k * S(2), fadec(AT_BLACK, AT_SHADOW_PANEL));
        }
        aimon_draw_fillrr(g, br, &card, S(AT_R_CARD), fill ? fill : edited ? over(P.surface, P.acc_soft) : P.surface);
        aimon_draw_strokerr(g, &card, S(AT_R_CARD), 1, P.hc ? P.ink : fill ? fadec(P.ink, 0.14) : P.line);   // a coloured card's rim tints with it
    } else {
        if (fill) {   // the note's colour as a card; the hover and the edit tint it
            RECT cd = rr;
            InflateRect(&cd, -S(6), -S(2));
            aimon_draw_fillrr(g, br, &cd, S(AT_R_CTRL), fill);
            if (edited || prs || hov || menued) aimon_draw_fillrr(g, br, &cd, S(AT_R_CTRL), fadec(ink, edited || prs ? 0.16 : 0.08));
        } else if (edited) aimon_draw_fillrr(g, br, &rr, 0, P.acc_soft);
        else if (prs) aimon_draw_fillrr(g, br, &rr, 0, P.press);
        else if (hov || menued) aimon_draw_fillrr(g, br, &rr, 0, P.surface2);
        if (flash > 0 && strcmp(g_flash_id, r->id) == 0 && !r->pending) aimon_draw_fillrr(g, br, &rr, 0, fadec(P.acc_soft, flash));
        if (P.hc && (hov || edited)) aimon_draw_strokerr(g, &rr, 0, 2, P.ink);
        if (i > 0 && row_head(i) < 0 && !r->c && !g_row[i - 1].c && (g_mv < 0 || i != g_mv + 1)) {   // a rule inset from the left, none under the heading
            RECT sep = R(tx, rr.top, L.W - S(16), rr.top + 1);
            aimon_draw_fillrr(g, br, &sep, 0, P.line);
        }
    }
    // the check circle (할 일 only)
    if (r->k || g_arc_view) {
    } else if (r->done) {
        circle(g, br, cx, cy, (double)S(11), P.acc);
        tick(g, cx, cy, (double)S(11), 1.8 * (double)S(1), P.acc_ink);
    } else {
        GpPen *pen = pen_make(mute, 1.7 * (double)S(1));
        if (pen) {
            GdipDrawEllipse(g, pen, (REAL)(cx - S(11) + 0.85 * S(1)), (REAL)(cy - S(11) + 0.85 * S(1)), (REAL)(S(22) - 1.7 * S(1)), (REAL)(S(22) - 1.7 * S(1)));
            GdipDeletePen(pen);
        }
    }
    // the text and its time
    tr = R(tx, rr.top + S(13), row_text_r(), rr.top + S(13) + r->th);
    if (row_rich(r)) rich_walk(g, br, r, i, tx, tr.top, row_text_w(), rich_lines(), r->done || r->pending ? mute : ink, mute, acc, fill, NULL, NULL, 0);
    else aimon_draw_drawtext(g, br, r->done ? f_row_done : f_row, sf_wrap, r->text, &tr, r->done || r->pending ? mute : ink);
    when_text(r, when, 96, &wcol, &wbold, now);
    {   // a checklist: how far it is
        WCHAR prog[48];
        if (row_prog(r, prog, 48)) {
            if (when[0] && wcslen(when) + wcslen(prog) + 4 < 96) { wcscat(when, L" \u00B7 "); wcscat(when, prog); }
            else if (!when[0]) wcscpy(when, prog);
        }
    }
    if (fill) wcol = wcol == P.ink3 ? mute : wcol == P.acc ? acc : 0xff000000u | nc_color_accent(wcol & 0xffffff, fill & 0xffffff, ink & 0xffffff);
    if (when[0]) {
        RECT wr = R(tx, tr.bottom + S(5), row_text_r(), tr.bottom + S(5) + (int)(line_h(f_small_b) + 0.99));
        aimon_draw_drawtext(g, br, wbold ? f_small_b : f_small, sf_line, when, &wr, wcol);
    }
    if (show_trash || copied) {   // 복사; the check (or the cross) shows for its moment even when the pointer has left
        RECT t2 = row_copy(i);
        BOOL th = g_hover.k == H_COPY && g_hover.i == i, tp = g_press.k == H_COPY && g_press.i == i && g_press_in;
        if (th || tp) aimon_draw_fillrr(g, br, &t2, S(AT_R_ICONBTN), tp ? P.press : fill ? fadec(ink, 0.12) : P.surface2);
        glyph(g, br, !copied ? 0xE8C8 : g_copied_bad ? 0xE711 : 0xE73E, &t2, copied ? (g_copied_bad ? P.bad : acc) : th ? acc : fill ? ink : P.ink2, FALSE);
    }
    if (show_trash) {
        RECT t2 = row_trash(i);
        BOOL th = (g_hover.k == H_TRASH || g_hover.k == H_MORE) && g_hover.i == i;
        BOOL tp = (g_press.k == H_TRASH || g_press.k == H_MORE) && g_press.i == i && g_press_in;
        if (th || tp) aimon_draw_fillrr(g, br, &t2, S(AT_R_ICONBTN), tp ? P.press : fill ? fadec(ink, 0.12) : P.surface2);
        if (notes_feat2()) dots_icon(g, br, &t2, th ? acc : fill ? ink : P.ink2);   // the menu
        else glyph(g, br, 0xE74D, &t2, th ? P.bad : P.ink2, FALSE);
    } else if (r->pin && !r->done && !g_arc_view && notes_feat2()) {
        RECT t2 = row_trash(i);
        pin_icon(g, br, &t2, fill ? mute : P.ink3);
    }
    if (ringed) focus_ring(g, &rr, S(8), P.acc);
}

static void draw_list(GpGraphics *g, GpSolidFill *br)
{
    int i, pass;
    long long now = server_now();
    DWORD t = GetTickCount();
    double flash = 0;

    GdipSetClipRectI(g, 0, L.list_t, L.W, L.list_b - L.list_t, CombineModeReplace);
    if (g_flash_id[0]) {
        double el = (double)(DWORD)(t - g_flash_t0);
        flash = !g_motion ? (el < NP_FLASH_MS ? 1.0 : 0.0) : (el < NP_FLASH_MS ? 1.0 - el / NP_FLASH_MS : 0.0);
    }
    if (g_arc_view && g_nrow == 0) {
        int st = notes_arc_state();
        if (st == NT_ARC_FAILED) draw_message(g, br, TX(T_NT_ARC_FAIL), NULL, -1);
        else if (st == NT_ARC_LOADED) draw_message(g, br, TX(T_NT_ARC_EMPTY), TX(T_NT_ARC_EMPTY_HINT), -1);
        else draw_message(g, br, TX(T_NT_ARC_LOADING), NULL, -1);
    } else if (list_loading()) draw_skeleton(g, br);
    else if (list_failed() && g_nrow == 0) draw_message(g, br, TX(T_NT_LOAD_FAIL), NULL, AE_OFFLINE);
    else if (g_nrow == 0 && cal_on()) draw_message(g, br, TX(T_NT_CAL_EMPTY), g_cal_day > today_local() ? TX(T_NT_CAL_EMPTY_HINT) : NULL, AE_CALENDAR);
    else if (g_nrow == 0) draw_message(g, br, TX(g_tab ? T_NT_MEMO_EMPTY : T_NT_EMPTY), TX(g_tab ? T_NT_MEMO_EMPTY_HINT : T_NT_EMPTY_HINT), AE_NOTES);
    for (pass = 0; pass < 2; ++pass)   // the rows in their places, then the ones sliding (over them)
        for (i = 0; i < g_nrow; ++i) {
            RECT rr;
            BOOL sliding = g_row[i].off > 0.5 || g_row[i].off < -0.5;
            if (i == g_mv || sliding != (pass == 1)) continue;
            rr = row_rect(i);
            OffsetRect(&rr, 0, (int)(g_row[i].off + (g_row[i].off < 0 ? -0.5 : 0.5)));
            if (rr.bottom < L.list_t || rr.top > L.list_b) continue;
            draw_row(g, br, i, rr, now, flash, FALSE);
        }
    if (g_mv >= 0 && g_mv < g_nrow) draw_row(g, br, g_mv, mv_rect(), now, flash, TRUE);
    // the scroll thumb
    if (L.scroll_max > 0) {
        RECT th = L.thumb;
        aimon_draw_fillrr(g, br, &th, (th.right - th.left) / 2, fadec(P.ink3, g_thumb_drag ? 0.85 : 0.55));
    }
    GdipResetClip(g);
}

static void draw_head(GpGraphics *g, GpSolidFill *br)
{
    WCHAR count[48];
    RECT c;
    int k;
    BOOL hov = g_hover.k == H_CLOSE, prs = g_press.k == H_CLOSE && g_press_in;
    for (k = 0; k < tab_count(); ++k) {   // the tabs' names: the one on show in ink with a bar under it
        RECT t = L.tab[k];
        BOOL on = k == cur_tab(), th = g_hover.k == H_TAB && g_hover.i == k, tp = g_press.k == H_TAB && g_press.i == k && g_press_in;
        if (!on && (th || tp)) aimon_draw_fillrr(g, br, &t, S(AT_R_CTRL), tp ? P.press : P.surface2);
        aimon_draw_drawtext(g, br, f_title, sf_center, TX(tab_label(k)), &t, on ? P.ink : th ? P.ink2 : P.ink3);
        if (on) {
            RECT bar = R(t.left + S(10), t.bottom - S(3), t.right - S(10), t.bottom);
            aimon_draw_fillrr(g, br, &bar, S(AT_R_BAR), P.acc);
        }
    }
    count[0] = 0;
    if (g_offline && g_waiting > 0) lstrcpynW(count, TX(T_NT_OFFLINE), 48);   // the changes wait in "<settings>.notes"
    else if (g_ui_loaded && g_nrow > 0) {
        if (g_arc_view) _snwprintf(count, 48, L"%ls \u00B7 %d", TX(T_NT_ARC_TITLE), g_nrow);
        else if (g_tab) _snwprintf(count, 48, TX(T_NT_MEMO_COUNT), g_open_n);
        else if (g_open_n > 0) _snwprintf(count, 48, TX(T_NT_LEFT), g_open_n);
        else lstrcpynW(count, TX(T_NT_ALL_DONE), 48);
        count[47] = 0;
    }
    if (g_arc_view && !count[0]) lstrcpynW(count, TX(T_NT_ARC_TITLE), 48);
    if (count[0] && !g_cal_tab) {
        c = R(L.tab[tab_count() - 1].right + S(8), S(3), (L.arc_btn.right > L.arc_btn.left ? L.arc_btn.left : g_tab ? L.close.left : L.cal_btn.left) - S(4), L.head_h);
        aimon_draw_drawtext(g, br, f_count, sf_line, count, &c, P.ink3);
    }
    if (prs || hov) aimon_draw_fillrr(g, br, &L.close, S(AT_R_ICONBTN), prs ? P.press : P.surface2);
    glyph(g, br, 0xE711, &L.close, P.ink2, TRUE);
    if (L.arc_btn.right > L.arc_btn.left) {   // the 보관함, on (tinted) or off
        BOOL ah = g_hover.k == H_ARC_BTN, ap = g_press.k == H_ARC_BTN && g_press_in;
        if (g_arc_view || ah || ap) aimon_draw_fillrr(g, br, &L.arc_btn, S(AT_R_ICONBTN), g_arc_view ? P.acc_soft : ap ? P.press : P.surface2);
        archive_icon(g, &L.arc_btn, g_arc_view ? P.acc : P.ink2);
    }
    if (!g_tab && !g_cal_tab) {   // 할 일's calendar view, on (tinted) or off
        BOOL ch = g_hover.k == H_CAL_BTN, cp = g_press.k == H_CAL_BTN && g_press_in;
        if (g_cal_view || ch || cp) aimon_draw_fillrr(g, br, &L.cal_btn, S(AT_R_ICONBTN), g_cal_view ? P.acc_soft : cp ? P.press : P.surface2);
        glyph(g, br, 0xE787, &L.cal_btn, g_cal_view ? P.acc : P.ink2, TRUE);
    }
}

static void draw_undo(GpGraphics *g, GpSolidFill *br)
{
    RECT t;
    BOOL hov = g_hover.k == H_UNDO;
    if (!L.undo_on) return;
    aimon_draw_fillrr(g, br, &L.undo, S(AT_R_TOAST), P.ink);
    t = R(L.undo.left + S(16), L.undo.top, g_info[0] ? L.undo.right - S(16) : L.undo_btn.left, L.undo.bottom);
    aimon_draw_drawtext(g, br, f_undo, sf_line, g_info[0] ? g_info : g_arc_undo[0] ? TX(T_NT_ARCHIVED) : TX(T_NT_DELETED), &t, P.surface);
    if (g_info[0]) return;
    if (hov || (g_press.k == H_UNDO && g_press_in)) aimon_draw_fillrr(g, br, &L.undo_btn, S(AT_R_CTRL), fadec(P.surface, 0.16));
    aimon_draw_drawtext(g, br, f_undo_b, sf_center, TX(T_NT_UNDO), &L.undo_btn, P.surface);
}

static void draw_composer(GpGraphics *g, GpSolidFill *br)
{
    int i;
    WCHAR cnt[24];
    BOOL ready;
    WCHAR tx[NT_MEMO + 2];
    // the rule
    aimon_draw_fillrr(g, br, &L.rule, 0, P.line);
    if (g_editing) {
        RECT t = R(S(20), L.edbar.top, L.ed_kind.left, L.edbar.bottom);
        BOOL hd = g_hover.k == H_ED_DEL, hc = g_hover.k == H_ED_CANCEL, hk = g_hover.k == H_ED_KIND;
        aimon_draw_drawtext(g, br, f_small_b, sf_line, TX(T_NT_EDITING), &t, P.acc);
        if (hk) { RECT b = L.ed_kind; InflateRect(&b, -S(4), -S(3)); aimon_draw_fillrr(g, br, &b, S(AT_R_CTRL), P.surface2); }
        aimon_draw_drawtext(g, br, f_small_b, sf_center, TX(g_tab ? T_NT_TO_TODO : T_NT_TO_MEMO), &L.ed_kind, P.ink2);
        if (hd) { RECT b = L.ed_del; InflateRect(&b, -S(4), -S(3)); aimon_draw_fillrr(g, br, &b, S(AT_R_CTRL), P.surface2); }
        if (hc) { RECT b = L.ed_cancel; InflateRect(&b, -S(4), -S(3)); aimon_draw_fillrr(g, br, &b, S(AT_R_CTRL), P.surface2); }
        aimon_draw_drawtext(g, br, f_small_b, sf_center, TX(T_NT_DELETE), &L.ed_del, P.bad);
        aimon_draw_drawtext(g, br, f_small, sf_center, TX(T_NT_CANCEL), &L.ed_cancel, P.ink2);
    }
    // the chips
    for (i = 0; i < L.nchips; ++i) {
        Chip *c = &L.chips[i];
        BOOL on = c->kind == g_chip, hov = g_hover.k == H_CHIP && g_hover.i == i, prs = g_press.k == H_CHIP && g_press.i == i && g_press_in;
        unsigned int bg = on ? (hov || prs ? P.acc_hover : P.acc) : (prs ? P.press : hov ? P.press : P.surface2);
        if (c->kind == NC_R_PICK && g_time_open) {
            aimon_draw_fillrr(g, br, &c->r, S(AT_R_CHIP), P.surface2);
            aimon_draw_strokerr(g, &c->r, S(AT_R_CHIP), 1.5 * (double)S(1), P.acc);
            continue;
        }
        aimon_draw_fillrr(g, br, &c->r, S(AT_R_CHIP), bg);
        if (P.hc && !on) aimon_draw_strokerr(g, &c->r, S(AT_R_CHIP), 1, P.ink);
        aimon_draw_drawtext(g, br, on ? f_chip_b : f_chip, sf_center, c->text, &c->r, on ? P.acc_ink : P.ink2);
        if (g_zone == Z_CHIPS && g_fchip == i && g_key_nav) focus_ring(g, &c->r, S(16), on ? P.acc_ink : P.acc);
    }
    // the problem, or the count near the limit
    if (L.line_on) {
        int n = (int)GetWindowTextLengthW(g_ed_text);
        if (g_problem[0]) aimon_draw_drawtext(g, br, f_line, sf_line, g_problem, &L.line, P.bad);
        else {
            _snwprintf(cnt, 24, L"%d / %d", n, text_max());
            cnt[23] = 0;
            aimon_draw_drawtext(g, br, f_line, sf_line, cnt, &L.line, n >= text_max() ? P.bad : P.ink3);
        }
    }
    // the pill and the send button
    aimon_draw_fillrr(g, br, &L.pill, S(AT_R_FIELD), P.surface2);
    if (P.hc) aimon_draw_strokerr(g, &L.pill, S(AT_R_FIELD), 1, P.ink);
    if (!IsRectEmpty(&L.chk)) {   // the checklist button: a box with a tick
        BOOL hov = g_hover.k == H_CHK, prs = g_press.k == H_CHK && g_press_in;
        RECT bx;
        double cx = (L.chk.left + L.chk.right) / 2.0, cy = (L.chk.top + L.chk.bottom) / 2.0;
        if (hov || prs) aimon_draw_fillrr(g, br, &L.chk, S(AT_R_ICONBTN), prs ? P.press : P.surface);
        bx = R((int)cx - S(8), (int)cy - S(8), (int)cx + S(8), (int)cy + S(8));
        aimon_draw_strokerr(g, &bx, S(AT_R_CHECK), 1.6 * (double)S(1), hov || prs ? P.acc : P.ink2);
        tick(g, cx, cy, (double)S(9), 1.6 * (double)S(1), hov || prs ? P.acc : P.ink2);
    }
    ready = field_text(tx, NT_MEMO + 2) > 0;
    {
        BOOL hov = g_hover.k == H_SEND, prs = g_press.k == H_SEND && g_press_in;
        double cx = (L.send.left + L.send.right) / 2.0, cy = (L.send.top + L.send.bottom) / 2.0, u = (double)S(1);
        unsigned int bg = ready ? (hov || prs ? P.acc_hover : P.acc) : P.surface2, fg = ready ? P.acc_ink : P.ink3;
        GpPen *pen;
        circle(g, br, cx, cy, (L.send.right - L.send.left) / 2.0, bg);
        if (P.hc) { RECT sr = L.send; aimon_draw_strokerr(g, &sr, (sr.right - sr.left) / 2, 1, P.ink); }
        pen = pen_make(fg, 2.2 * u);
        if (pen) {
            if (g_editing) {
                tick(g, cx, cy, 9 * u, 2.2 * u, fg);
            } else {
                PointF head[3];
                GdipDrawLine(g, pen, (REAL)cx, (REAL)(cy + 7 * u), (REAL)cx, (REAL)(cy - 7 * u));
                head[0].X = (REAL)(cx - 6 * u); head[0].Y = (REAL)(cy - 1 * u);
                head[1].X = (REAL)cx; head[1].Y = (REAL)(cy - 7 * u);
                head[2].X = (REAL)(cx + 6 * u); head[2].Y = (REAL)(cy - 1 * u);
                GdipDrawLines(g, pen, head, 3);
            }
            GdipDeletePen(pen);
        }
    }
}

// A month: the picked day filled, today ringed, days before min_day faint (not pickable), a dot under days with an open to-do.
static void draw_month(GpGraphics *g, GpSolidFill *br, const Month *mo, long long sel, long long min_day, unsigned int dots)
{
    WCHAR t[48];
    const WCHAR *wk = TX(T_NT_WEEKDAYS);
    long long now_day = today_local();
    int i;
    RECT r;
    BOOL prev_on = mo->ym > day_ym(min_day) || min_day < -100000;
    month_title(t, 48, mo->ym);
    aimon_draw_drawtext(g, br, f_small_b, sf_line, t, &mo->title, P.ink);
    for (i = 0; i < 2; ++i) {
        const RECT *b = i ? &mo->next : &mo->prev;
        BOOL hov = g_hover.k == (i ? H_CAL_NEXT : H_CAL_PREV), on = i || prev_on;
        if (hov && on) aimon_draw_fillrr(g, br, b, S(AT_R_ICONBTN), P.surface2);
        glyph(g, br, i ? 0xE76C : 0xE76B, b, on ? P.ink2 : fadec(P.ink3, 0.4), TRUE);
    }
    for (i = 0; i < 7 && wcslen(wk) >= 7; ++i) {
        WCHAR c[2] = {wk[i], 0};
        r = R(mo->grid.left + i * mo->cw, mo->grid.top - S(22), mo->grid.left + (i + 1) * mo->cw, mo->grid.top - S(2));
        aimon_draw_drawtext(g, br, f_small, sf_center, c, &r, i == 0 ? fadec(P.bad, 0.8) : P.ink3);
    }
    for (i = 0; i < mo->len; ++i) {
        long long day = mo->first + i;
        BOOL is_sel = day == sel, is_today = day == now_day, off = day < min_day;
        BOOL hov = !off && g_hover.k == H_CAL_DAY && g_hover.i == i;
        unsigned int ink = off ? fadec(P.ink3, 0.45) : P.ink;
        WCHAR num[4];
        RECT c = month_cell(mo, day), pill, tr;
        int cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2, ph = c.bottom - c.top - S(2), pw = ph + S(8);
        BOOL dot = (dots & (1u << i)) != 0, tight = ph < S(30);
        if (pw > c.right - c.left - S(4)) pw = c.right - c.left - S(4);
        pill = R(cx - pw / 2, cy - ph / 2, cx - pw / 2 + pw, cy - ph / 2 + ph);
        if (is_sel) { aimon_draw_fillrr(g, br, &pill, ph / 2, P.acc); ink = P.acc_ink; }
        else if (hov) aimon_draw_fillrr(g, br, &pill, ph / 2, P.surface2);
        if (is_today && !is_sel) {
            aimon_draw_strokerr(g, &pill, ph / 2, 1.5 * (double)S(1), P.acc);
            if (!off) ink = P.acc;
        }
        _snwprintf(num, 4, L"%d", i + 1);
        num[3] = 0;
        tr = c;
        if (dot && tight) OffsetRect(&tr, 0, -S(3));   // a small cell: the number moves up for the dot under it
        aimon_draw_drawtext(g, br, is_sel || is_today ? f_chip_b : f_chip, sf_center, num, &tr, ink);
        if (dot) circle(g, br, cx, pill.bottom - (tight ? S(4) : S(6)), 1.6 * (double)S(1) + 0.5, is_sel ? P.acc_ink : P.acc);
    }
}

// 할 일's calendar view: its month above the picked day's list
static void draw_cal_view(GpGraphics *g, GpSolidFill *br)
{
    RECT line;
    if (!cal_on()) return;
    aimon_draw_fillrr(g, br, &L.cal, 0, P.surface);
    draw_month(g, br, &g_mo_view, g_cal_day, -1000000, g_cal_dots);
    line = R(S(12), L.cal.bottom, L.W - S(12), L.cal.bottom + 1);
    aimon_draw_fillrr(g, br, &line, 0, P.line);
}

// The dial: the hours 1-12 outside and 13-24 (00) inside, or the minutes with a label every 5; the hand to the value.
static void draw_dial(GpGraphics *g, GpSolidFill *br)
{
    double cx = L.dial_x, cy = L.dial_y, r = L.dial_r, ro = r - S(22), ri = r - S(56), ang, hr, hx, hy;
    int i, h = g_pk_min / 60, m = g_pk_min % 60;
    BOOL inner = g_pk_step == 1 && (h == 0 || h > 12);
    GpPen *pen;
    circle(g, br, cx, cy, r, P.surface2);
    if (P.hc) { RECT c = R((int)(cx - r), (int)(cy - r), (int)(cx + r), (int)(cy + r)); aimon_draw_strokerr(g, &c, (int)r, 1, P.ink); }
    ang = g_pk_step == 1 ? (h % 12) * 30.0 : m * 6.0;
    hr = inner ? ri : ro;
    hx = cx + hr * sin(ang * 3.14159265358979 / 180.0);
    hy = cy - hr * cos(ang * 3.14159265358979 / 180.0);
    pen = pen_make(P.acc, 2.0 * (double)S(1));
    if (pen) { GdipDrawLine(g, pen, (REAL)cx, (REAL)cy, (REAL)hx, (REAL)hy); GdipDeletePen(pen); }
    circle(g, br, cx, cy, 3.0 * (double)S(1), P.acc);
    circle(g, br, hx, hy, (double)S(17), P.acc);
    if (g_pk_step == 2 && m % 5) circle(g, br, hx, hy, 2.5 * (double)S(1), P.acc_ink);   // between two labels: a dot on the knob
    for (i = 0; i < (g_pk_step == 1 ? 24 : 12); ++i) {
        WCHAR t[4];
        int val = g_pk_step == 1 ? (i < 12 ? (i == 0 ? 12 : i) : (i == 12 ? 0 : i)) : i * 5;
        BOOL in = g_pk_step == 1 && i >= 12, on = g_pk_step == 1 ? val == h : val == m;
        double a = (i % 12) * 30.0 * 3.14159265358979 / 180.0, rr = in ? ri : ro;
        RECT c;
        c = R((int)(cx + rr * sin(a)) - S(17), (int)(cy - rr * cos(a)) - S(17), (int)(cx + rr * sin(a)) + S(17), (int)(cy - rr * cos(a)) + S(17));
        _snwprintf(t, 4, g_pk_step == 2 || (in && val == 0) ? L"%02d" : L"%d", val);
        t[3] = 0;
        aimon_draw_drawtext(g, br, in ? f_small : f_chip, sf_center, t, &c, on ? P.acc_ink : in ? P.ink2 : P.ink);
    }
}

static void draw_sheet(GpGraphics *g, GpSolidFill *br)
{
    WCHAR t[48];
    BOOL past;
    long long now_day = today_local();
    if (!g_time_open) return;
    aimon_draw_fillrr(g, br, &L.sheet, 0, P.surface);
    pk_day_text(t, 48);
    {   // the day: a button back to the month; the hours and minutes: buttons to the dial's two faces
        BOOL on = g_pk_step == 0, hov = g_hover.k == H_PK_DATE;
        aimon_draw_fillrr(g, br, &L.pk_date, S(AT_R_ICONBTN), on ? P.acc_soft : hov ? P.press : P.surface2);
        if (P.hc && on) aimon_draw_strokerr(g, &L.pk_date, S(AT_R_ICONBTN), 1.5, P.acc);
        aimon_draw_drawtext(g, br, f_chip_b, sf_center, t, &L.pk_date, on ? P.acc : P.ink);
    }
    past = nc_day_minute_ms(g_pk_day, g_pk_min, tz_for_day(g_pk_day, g_pk_min)) <= local_utc_ms();
    {
        int k;
        for (k = 0; k < 2; ++k) {
            RECT *b = k ? &L.pk_min : &L.pk_hour;
            BOOL on = g_pk_step == 1 + k, hov = g_hover.k == (k ? H_PK_MIN : H_PK_HOUR);
            _snwprintf(t, 8, L"%02d", k ? g_pk_min % 60 : g_pk_min / 60);
            t[7] = 0;
            if (on || hov) aimon_draw_fillrr(g, br, b, S(AT_R_CTRL), on ? P.acc_soft : P.surface2);
            aimon_draw_drawtext(g, br, f_big, sf_center, t, b, past && g_pk_step ? P.bad : on ? P.acc : P.ink2);
        }
        aimon_draw_drawtext(g, br, f_big, sf_center, L":", &L.pk_colon, past && g_pk_step ? P.bad : P.ink3);
    }
    {
        BOOL hov = g_hover.k == H_PK_OK, prs = g_press.k == H_PK_OK && g_press_in;
        aimon_draw_fillrr(g, br, &L.pk_ok, S(AT_R_ICONBTN), hov || prs ? P.acc_hover : P.acc);
        aimon_draw_drawtext(g, br, f_chip_b, sf_center, TX(T_NT_OK), &L.pk_ok, P.acc_ink);
    }
    if (g_pk_step == 0) draw_month(g, br, &g_mo_pk, g_pk_day, now_day, 0);
    else draw_dial(g, br);
}

static void paint(HDC dc)
{
    GpGraphics *g = NULL;
    GpSolidFill *br = NULL;
    RECT all;
    if (!g_win || !fonts_ensure()) return;
    GetClientRect(g_win, &all);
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
    GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    GdipSetTextRenderingHint(g, TextRenderingHintAntiAliasGridFit);   // grey, as the bubble: ClearType fringes on OLED panels
    GdipSetPixelOffsetMode(g, PixelOffsetModeHalf);
    GdipCreateSolidFill(P.surface, &br);
    GdipGraphicsClear(g, P.surface);
    if (!g_cal_tab) {   // the 달력 tab's pane is a window of its own over the body
        draw_list(g, br);
        draw_cal_view(g, br);
        draw_labels(g, br);
    }
    // the head over the list's overscan, the undo bar and the composer
    draw_head(g, br);
    if (!g_cal_tab) {
        draw_undo(g, br);
        draw_composer(g, br);
        draw_sheet(g, br);
        draw_menu(g, br);
    }
    if (!g_round) aimon_draw_strokerr(g, &all, 0, 1, P.hc ? P.ink : over(P.surface, P.line));
    GdipDeleteBrush((GpBrush *)br);
    GdipDeleteGraphics(g);
    BitBlt(dc, 0, 0, all.right, all.bottom, g_bdc, 0, 0, SRCCOPY);
}

// ---------------------------------------------------------------------------
// The window

static void time_close(BOOL focus_field)
{
    if (!g_time_open) return;
    g_time_open = FALSE;
    ShowWindow(g_ed_time, SW_HIDE);
    if (focus_field && g_ed_text) SetFocus(g_ed_text);
    relayout();
}

// The sheet's day and time as the chip's: a moment already past is refused with a line (not moved to tomorrow).
static void pk_confirm(void)
{
    long long due = nc_day_minute_ms(g_pk_day, g_pk_min, tz_for_day(g_pk_day, g_pk_min));
    if (due <= local_utc_ms()) {
        set_problem(TX(T_NT_PAST));
        if (g_pk_step == 0) g_pk_step = 1;
        relayout();
        return;
    }
    g_pick_kind = NC_TIME_CLOCK;
    g_pick_val = g_pk_min;
    g_pick_due = due;
    g_pick_set = TRUE;
    g_pick_cal = FALSE;
    g_chip = NC_R_PICK;
    set_problem(NULL);
    chips_build();
    time_close(TRUE);
}

// Enter in the field or 확인. Typed "30분 뒤", or "15:30" with no day picked and the dial untouched: as before (the next 15:30).
// Typed "15:30" otherwise: that time on the sheet's day. Nothing typed: the month goes on to the hours, the hours to the minutes,
// and 확인 (or Enter on the minutes) takes the sheet's moment.
static void time_confirm(BOOL ok_button)
{
    WCHAR t[48];
    int kind = NC_TIME_NONE, val = 0;
    long long now;
    GetWindowTextW(g_ed_time, t, 48);
    if (!nc_parse_time(t, &kind, &val)) {
        set_problem(TX(T_NOTE_BAD_TIME));
        relayout();
        return;
    }
    if (kind == NC_TIME_NONE) {
        if (!ok_button && g_pk_step < 2) { g_pk_step++; set_problem(NULL); relayout(); return; }
        pk_confirm();
        return;
    }
    if (kind == NC_TIME_CLOCK && (g_pk_day_set || g_pk_touched)) { g_pk_min = val; pk_confirm(); return; }
    now = local_utc_ms();
    g_pick_kind = kind;
    g_pick_val = val;
    g_pick_due = nc_due(kind, val, now, nc_local_minute(now, tz_ms_at(now)));
    g_pick_set = TRUE;
    g_pick_cal = FALSE;
    g_chip = NC_R_PICK;
    set_problem(NULL);
    chips_build();
    time_close(TRUE);
}

static void pk_set_day(long long day)
{
    long long now_day = today_local();
    if (day < now_day) day = now_day;
    g_pk_day = day;
    g_pk_ym = day_ym(day);
    set_problem(NULL);
}

// What the field's text means, shown on the sheet as it is typed ("15:30" moves the hand, "30분 뒤" the day and the hand).
static void pk_follow_text(void)
{
    WCHAR t[48];
    int kind = NC_TIME_NONE, val = 0;
    GetWindowTextW(g_ed_time, t, 48);
    if (!nc_parse_time(t, &kind, &val) || kind == NC_TIME_NONE) return;
    if (kind == NC_TIME_CLOCK) g_pk_min = val;
    else {
        long long due = local_utc_ms() + (long long)val * 60000LL, tz = tz_ms_at(due);
        pk_set_day(nc_local_day(due, tz));
        g_pk_min = nc_local_minute(due, tz);
    }
    if (g_pk_step == 0) g_pk_step = 1;
    InvalidateRect(g_win, NULL, FALSE);
}

// The dial at (x, y): an hour by the ring it is nearer (outside 1-12, inside 13-24 = 00), or the minute under it.
static void dial_set(int x, int y)
{
    double dx = x - L.dial_x, dy = y - L.dial_y, ang = atan2(dx, -dy) * 180.0 / 3.14159265358979, dist = sqrt(dx * dx + dy * dy);
    if (ang < 0) ang += 360.0;
    if (g_pk_step == 1) {
        int slot = (int)floor(ang / 30.0 + 0.5) % 12, h;
        BOOL inner = dist < L.dial_r - S(39);
        h = inner ? (slot == 0 ? 0 : slot + 12) : (slot == 0 ? 12 : slot);
        g_pk_min = h * 60 + g_pk_min % 60;
    } else if (g_pk_step == 2) {
        g_pk_min = (g_pk_min / 60) * 60 + (int)floor(ang / 6.0 + 0.5) % 60;
    }
    g_pk_touched = TRUE;
    set_problem(NULL);
    InvalidateRect(g_win, NULL, FALSE);
}

// The sheet's keys (the field keeps the focus): Up / Down a week on the month, an hour or five minutes on the dial (Shift: one);
// Left / Right a day or the same steps while nothing is typed; PgUp / PgDn a month; Home today; Tab the next face.
static BOOL pk_key(WPARAM vk, BOOL shift)
{
    BOOL empty = GetWindowTextLengthW(g_ed_time) == 0;
    int d;
    switch (vk) {
    case VK_PRIOR: case VK_NEXT: pk_set_day(nc_add_months(g_pk_day, vk == VK_NEXT ? 1 : -1)); g_pk_day_set = TRUE; relayout(); return TRUE;
    case VK_HOME: if (!empty) return FALSE; pk_set_day(today_local()); g_pk_day_set = TRUE; relayout(); return TRUE;
    case VK_UP: d = g_pk_step ? 1 : -7; break;
    case VK_DOWN: d = g_pk_step ? -1 : 7; break;
    case VK_LEFT: if (!empty) return FALSE; d = -1; break;
    case VK_RIGHT: if (!empty) return FALSE; d = 1; break;
    default: return FALSE;
    }
    if (g_pk_step == 0) { pk_set_day(g_pk_day + d); g_pk_day_set = TRUE; }
    else if (g_pk_step == 1) g_pk_min = ((g_pk_min / 60 + d + 24) % 24) * 60 + g_pk_min % 60;
    else {
        int m = g_pk_min % 60;
        if (shift) m += d;
        else m = d > 0 ? (m / 5 + 1) * 5 : ((m + 4) / 5 - 1) * 5;
        g_pk_min = (g_pk_min / 60) * 60 + (m % 60 + 60) % 60;
    }
    if (g_pk_step) g_pk_touched = TRUE;
    set_problem(NULL);
    relayout();
    return TRUE;
}

// The sheet opens on the chip's own time, the edited note's, the calendar view's picked day at 9:00, or today at the next hour.
static void time_open(void)
{
    long long now = local_utc_ms(), at = 0, now_day = today_local();
    if (g_time_open) { SetFocus(g_ed_time); return; }
    if (g_pick_set && g_pick_due > now) at = g_pick_due;
    else if (g_editing && g_edit_due > now) at = g_edit_due;
    if (at) {
        long long tz = tz_ms_at(at);
        g_pk_day = nc_local_day(at, tz);
        g_pk_min = nc_local_minute(at, tz);
    } else if (cal_on() && g_cal_day > now_day) {
        g_pk_day = g_cal_day;
        g_pk_min = 9 * 60;
    } else {
        int minute = nc_local_minute(now, tz_ms_at(now)) / 60 * 60 + 60;
        g_pk_day = now_day + minute / 1440;
        g_pk_min = minute % 1440;
    }
    g_pk_ym = day_ym(g_pk_day);
    g_pk_day_set = g_pk_day != now_day;
    g_pk_touched = FALSE;
    g_pk_step = 0;
    g_dial_drag = FALSE;
    g_time_open = TRUE;
    set_problem(NULL);
    SetWindowTextW(g_ed_time, L"");
    relayout();
    ShowWindow(g_ed_time, SW_SHOW);
    SetFocus(g_ed_time);
}

// The 보관함 on or off (its button in the head): on, the worker asks the server for it and the panel hears with WM_NT_VIEW.
static void arc_set(BOOL on)
{
    if (on == g_arc_view || !g_win || (on && !notes_feat2())) return;
    menu_close();
    if (g_time_open) time_close(FALSE);
    if (!commit_edit()) return;
    g_arc_view = on;
    if (on) notes_arc_open(); else notes_arc_close();
    g_scroll = 0;
    g_frow = 0;
    g_zone = Z_NONE;
    g_hover.k = H_NONE;
    rows_rebuild();
    relayout();
}

// 할 일's calendar view: on, it shows this month with today picked; off, a chip that came from it goes back to none.
static void cal_toggle(void)
{
    if (g_tab || !g_win) return;
    if (g_time_open) time_close(FALSE);
    menu_close();
    if (g_arc_view) { g_arc_view = FALSE; notes_arc_close(); }
    g_cal_view = !g_cal_view;
    if (g_cal_view) cal_pick_day(today_local());
    else {
        if (g_pick_cal) { g_chip = NC_R_NONE; g_pick_set = FALSE; g_pick_cal = FALSE; chips_build(); }
        g_scroll = 0;
        rows_rebuild();
        relayout();
    }
}

// A day in the calendar view: its to-dos are the list, and a new one goes in at its 9:00 (today and earlier days keep the chip
// as it is: 9:00 may be past).
static void cal_pick_day(long long day)
{
    long long now_day = today_local();
    g_cal_day = day;
    g_cal_ym = day_ym(day);
    if (!g_editing) {
        if (day > now_day) {
            g_pick_kind = NC_TIME_CLOCK;
            g_pick_val = 9 * 60;
            g_pick_due = nc_day_minute_ms(day, 9 * 60, tz_for_day(day, 9 * 60));
            g_pick_set = TRUE;
            g_pick_cal = TRUE;
            g_chip = NC_R_PICK;
        } else if (g_pick_cal) {
            g_chip = NC_R_NONE;
            g_pick_set = FALSE;
            g_pick_cal = FALSE;
        }
        chips_build();
    }
    g_scroll = 0;
    g_frow = 0;
    rows_rebuild();
    relayout();
}

// ‹ › on a month: the sheet's never shows a month before today's; the view's dots are counted again for its new month.
static void cal_month(int d)
{
    if (g_time_open) {
        int lo = day_ym(today_local());
        g_pk_ym += d;
        if (g_pk_ym < lo) g_pk_ym = lo;
        relayout();
        return;
    }
    g_cal_ym += d;
    rows_rebuild();
    relayout();
}

static void select_chip(int i)
{
    if (i < 0 || i >= L.nchips) return;
    if (L.chips[i].kind == NC_R_PICK) { time_open(); return; }
    if (g_time_open) time_close(FALSE);
    g_chip = L.chips[i].kind;
    chips_build();
    relayout();
}

// The EDITs sit where relayout puts them; the multi-line field grows with its lines.
static void place_children(void)
{
    int lines;
    if (!g_win || !g_ed_text) return;
    layout();
    if (g_cal_tab) { cal_place(); return; }
    MoveWindow(g_ed_text, L.field.left, L.field.top, L.field.right - L.field.left, L.field.bottom - L.field.top, TRUE);
    lines = (int)SendMessageW(g_ed_text, EM_GETLINECOUNT, 0, 0);
    {   // the scrollbar shows only while the text is longer than the field (it narrows the field, so count again after it)
        BOOL bar = lines > field_lines_max();
        if (bar != g_field_bar) {
            g_field_bar = bar;
            ShowScrollBar(g_ed_text, SB_VERT, bar);
            lines = (int)SendMessageW(g_ed_text, EM_GETLINECOUNT, 0, 0);
        }
    }
    if (lines <= field_lines_max()) SendMessageW(g_ed_text, EM_LINESCROLL, 0, (LPARAM)-lines);
    else if (field_focused()) SendMessageW(g_ed_text, EM_SCROLLCARET, 0, 0);
    if (g_time_open) {
        int h = g_lh + S(4), i;
        for (i = 0; i < L.nchips; ++i)
            if (L.chips[i].kind == NC_R_PICK) {
                const RECT *c = &L.chips[i].r;
                MoveWindow(g_ed_time, c->left + S(12), c->top + ((c->bottom - c->top) - h) / 2, c->right - c->left - S(24), h, TRUE);
            }
    }
}

static void relayout(void)
{
    if (!g_win) return;
    place_children();
    InvalidateRect(g_win, NULL, FALSE);
}

static void panel_close_now(void)
{
    if (g_win && !g_closing) { g_closing = TRUE; DestroyWindow(g_win); }
}

// Closed by the user (✕, her click, the hotkey): an open 달력 editor is saved first, and a refused save keeps the panel. A note's
// edit needs no save here: it is kept and comes back.
static void panel_close_user(void)
{
    if (g_cal_pane && !cal_pane_leave(g_cal_pane)) return;
    panel_close_now();
}

static void focus_row(int i, BOOL from_key)
{
    if (g_nrow == 0) return;
    if (i < 0) i = 0;
    if (i >= g_nrow) i = g_nrow - 1;
    g_zone = Z_LIST;
    g_frow = i;
    if (from_key) g_key_nav = TRUE;
    SetFocus(g_win);
    ensure_visible(i);
    relayout();
}

static void focus_chips(int i)
{
    g_zone = Z_CHIPS;
    g_key_nav = TRUE;
    g_fchip = i < 0 ? 0 : i >= L.nchips ? L.nchips - 1 : i;
    SetFocus(g_win);
    relayout();
}

static void focus_field(void)
{
    g_zone = Z_NONE;
    SetFocus(g_ed_text);
    relayout();
}

static int selected_chip_index(void)
{
    int i;
    for (i = 0; i < L.nchips; ++i) if (L.chips[i].kind == g_chip) return i;
    return 0;
}

// Shift+Tab / Tab from the field: the time chips (메모장 has none: the notes)
static void focus_tools(void)
{
    if (L.nchips > 0) focus_chips(selected_chip_index());
    else if (g_nrow > 0) focus_row(g_frow, TRUE);
    else focus_field();
}

// The 달력 tab's pane covers the body (under the head), the field and the time field are hidden while it is on.
static void cal_place(void)
{
    RECT rc;
    if (!g_cal_pane || !g_win) return;
    GetClientRect(g_win, &rc);
    ShowWindow(g_ed_text, SW_HIDE);
    ShowWindow(g_ed_time, SW_HIDE);
    cal_pane_place(g_cal_pane, 1, L.head_h, rc.right - 2, rc.bottom - L.head_h - 1);
    if (!(GetWindowLongW(g_cal_pane, GWL_STYLE) & WS_VISIBLE)) cal_pane_show(g_cal_pane, TRUE);
}

static void cal_todo_done(const char *id)
{
    char tid[16];
    lstrcpynA(tid, id, (int)sizeof(tid));
    if (!queue_job_ex(JOB_DONE, tid, NULL, 0, 0, NULL)) return;
    rows_rebuild();
    relayout();
}

static void tab_step(int dir);

static void cal_host(CalHost *h)
{
    ZeroMemory(h, sizeof(*h));
    h->pal = P;
    h->dpi = g_dpi;
    h->tsc = g_tsc;
    lstrcpynW(h->face, g_face, 32);
    h->edit_font = g_hfont;
    h->motion = g_motion;
    h->today = today_local;
    h->tab_step = tab_step;
    h->close = panel_close_now;
    h->todo_done = cal_todo_done;
}

static void cal_restyle(void)
{
    CalHost h;
    if (!g_cal_pane) return;
    cal_host(&h);
    cal_pane_style(g_cal_pane, &h);
}

// The tab to show: 할 일, 메모장, and 달력 while [modules] note_cal is on. The draft stays; an edit is saved.
static void tab_switch(int t)
{
    BOOL was_cal = g_cal_tab;
    if (t == cur_tab() || g_mv >= 0 || !g_win) return;
    if (t == 2 && !(g_cfg.module_note_cal && g_cal_pane)) return;
    if (g_time_open) time_close(FALSE);
    if (!commit_edit()) return;
    if (was_cal && g_cal_pane && !cal_pane_leave(g_cal_pane)) return;
    menu_close();
    g_lab[0] = 0;
    g_lab_x = 0;
    if (g_arc_view) { g_arc_view = FALSE; notes_arc_close(); }
    if (t == 2) {
        g_cal_tab = TRUE;
        InterlockedExchange(&g_tab_saved, 2);
        g_hover.k = H_NONE;
        g_zone = Z_NONE;
        set_problem(NULL);
        relayout();   // place_children puts the pane over the body, shows it and gives it the focus
        notes_save();
        return;
    }
    if (was_cal) {
        g_cal_tab = FALSE;
        cal_pane_show(g_cal_pane, FALSE);
        ShowWindow(g_ed_text, SW_SHOW);
    }
    g_tab = t ? 1 : 0;
    InterlockedExchange(&g_tab_saved, g_tab);
    g_scroll = 0;
    g_frow = 0;
    g_hover.k = H_NONE;
    g_chip = NC_R_NONE;
    g_pick_set = FALSE;
    g_pick_cal = FALSE;
    set_problem(NULL);
    SendMessageW(g_ed_text, EM_LIMITTEXT, (WPARAM)text_max(), 0);
    chips_build();
    rows_rebuild();
    if (g_zone == Z_CHIPS) g_zone = Z_NONE;
    relayout();
    InvalidateRect(g_ed_text, NULL, TRUE);   // its placeholder
    if (was_cal) SetFocus(g_ed_text);
    notes_save();
}

// Ctrl+Tab: the next tab round (Ctrl+Shift+Tab the one before).
static void tab_step(int dir)
{
    int n = tab_count();
    tab_switch((cur_tab() + dir + n) % n);
}

// Ctrl+PageDown / Ctrl+PageUp: the next / the previous tab, stopping at the ends.
static void tab_walk(int dir)
{
    int t = cur_tab() + dir;
    if (t < 0) t = 0;
    if (t >= tab_count()) t = tab_count() - 1;
    tab_switch(t);
}

// Alt+Up / Alt+Down on a note: one place up or down in its list.
static void move_by(int i, int d)
{
    char id[16], after[16];
    int to = i + d;
    if (i < 0 || i >= g_open_n || to < 0 || to >= g_open_n || !g_row[i].id[0]) return;
    snprintf(id, sizeof(id), "%s", g_row[i].id);
    if (d > 0) snprintf(after, sizeof(after), "%s", g_row[to].id);
    else if (to == 0) after[0] = 0;
    else snprintf(after, sizeof(after), "%s", g_row[to - 1].id);
    if (!queue_job_ex(JOB_MOVE, id, after, 0, 0, NULL)) return;
    rows_rebuild();
    if (row_index(id) >= 0) focus_row(row_index(id), TRUE);
}

// 메모장으로 / 할 일로 in the edit bar: the note goes last in the other list, with any text typed for it.
static void do_kind(void)
{
    char id[16], utf8[NT_MEMO * 3 + 8];
    WCHAR text[NT_MEMO + 2];
    int n, max = g_tab ? NT_TEXT : NT_MEMO;
    if (!g_editing || !g_edit_id[0]) return;
    snprintf(id, sizeof(id), "%s", g_edit_id);
    n = field_text(text, NT_MEMO + 2);
    if (n <= 0) lstrcpynW(text, g_edit_text, NT_MEMO + 2);
    n = (int)wcslen(text);
    if (n > max) { _snwprintf(g_problem, 200, L"%d / %d", n, max); relayout(); return; }
    if (wcscmp(text, g_edit_text) != 0) {
        w_to_utf8(text, utf8, sizeof(utf8));
        queue_job_ex(JOB_SET, id, utf8, 0, JF_TEXT, NULL);
    }
    if (!queue_job_ex(JOB_KIND, id, NULL, 0, g_tab ? 0 : JF_MEMO, NULL)) { set_problem(TX(T_NOTE_FAIL)); relayout(); return; }
    stop_edit();
    rows_rebuild();
    relayout();
}

// The drag: a note pressed and moved follows the pointer; the others slide aside; let go, it takes its new place (a queued
// move, so it works offline too). Esc or a lost capture puts it back.
static void mv_start(int i, int y)
{
    g_mv = i;
    g_mv_y = y;
    g_mv_to = i;
    g_mv_late = FALSE;
    g_press.k = H_NONE;
    g_press_in = FALSE;
    g_hover.k = H_NONE;
    if (g_zone == Z_LIST) g_frow = i;
    SetCursor(LoadCursorW(NULL, IDC_SIZENS));
    SetTimer(g_win, NP_TM_ANIM, 15, NULL);
    InvalidateRect(g_win, NULL, FALSE);
}

static void mv_drop(BOOL keep)
{
    int from = g_mv, to = g_mv_to, top, i;
    char id[16], after[16];
    if (from < 0) return;
    top = mv_top() - L.list_t + g_scroll;   // where it was let go (the list's own coordinates)
    snprintf(id, sizeof(id), "%s", g_row[from].id);
    g_mv = -1;
    g_mv_armed = FALSE;
    if (keep && to != from && from < g_open_n) {
        int above = to - 1 < from ? to - 1 : to;   // the note it lands under, among the others
        if (to == 0) after[0] = 0;
        else snprintf(after, sizeof(after), "%s", g_row[above].id);
        queue_job_ex(JOB_MOVE, id, after, 0, 0, NULL);
        rows_rebuild();
        layout();
    } else if (g_mv_late) {
        rows_rebuild();
        layout();
    }
    g_mv_late = FALSE;
    i = row_index(id);
    if (i >= 0) {   // it settles from where it was let go
        g_row[i].off = (double)(top - g_row[i].top);
        if (g_zone == Z_LIST) g_frow = i;
    }
    SetTimer(g_win, NP_TM_ANIM, 15, NULL);
    relayout();
}

// Every 15 ms while something moves: near the list's edges the held note scrolls it; the rows ease to where they belong.
static void anim_tick(void)
{
    int j;
    BOOL moving = FALSE;
    if (g_mv >= 0) {
        int edge = S(44), v = 0;
        if (g_mv_y < L.list_t + edge) v = g_mv_y - (L.list_t + edge);
        else if (g_mv_y > L.list_b - edge) v = g_mv_y - (L.list_b - edge);
        if (v && L.scroll_max > 0) {
            int step = v * S(16) / edge;
            if (step > S(16)) step = S(16);
            if (step < -S(16)) step = -S(16);
            if (step == 0) step = v > 0 ? 1 : -1;
            g_scroll += step;
            if (g_scroll < 0) g_scroll = 0;
            if (g_scroll > L.scroll_max) g_scroll = L.scroll_max;
        }
        mv_aim();
    }
    for (j = 0; j < g_nrow; ++j) {
        double want = mv_want(j), d = want - g_row[j].off;
        if (g_motion && (d > 0.5 || d < -0.5)) { g_row[j].off += d * 0.3; moving = TRUE; }
        else g_row[j].off = want;
    }
    if (g_mv < 0 && !moving) KillTimer(g_win, NP_TM_ANIM);
    layout();
    InvalidateRect(g_win, NULL, FALSE);
}

// The Esc key wherever the focus is: first out of the time field, then out of the edit, then closes.
static void escape(void)
{
    if (g_menu_on) { menu_close(); relayout(); return; }
    if (g_time_open) { time_close(TRUE); return; }
    if (g_zone != Z_NONE) { focus_field(); return; }
    if (g_editing) { stop_edit(); return; }
    panel_close_now();
}

static void activate(Hit h)
{
    switch (h.k) {
    case H_CLOSE: panel_close_user(); break;
    case H_CHECK: do_toggle(h.i); break;
    case H_TRASH: if (h.i < g_nrow) do_delete(g_row[h.i].id); break;
    case H_ROW:
        if (g_arc_view) { menu_open(h.i, FALSE); break; }
        g_zone = Z_NONE;
        start_edit(h.i);
        break;
    case H_MORE: menu_open(h.i, FALSE); break;
    case H_COPY: if (h.i < g_nrow) do_copy(g_row[h.i].id); break;
    case H_BOX: do_box(h.i / 1024, h.i % 1024); break;
    case H_LAB: lab_pick(h.i); break;
    case H_CHK: do_check_btn(); break;
    case H_ARC_BTN: arc_set(!g_arc_view); break;
    case H_MENU_SW:
        if (g_menu_on) { char id[16]; snprintf(id, sizeof(id), "%s", g_menu_id); menu_close(); do_color(id, h.i); }
        break;
    case H_MENU_IT: if (g_menu_on && h.i < M.nit) menu_act(M.act[h.i]); break;
    case H_MENU_OUT: menu_close(); relayout(); break;
    case H_UNDO: do_undo(); break;
    case H_TAB: tab_switch(h.i); break;
    case H_ED_KIND: do_kind(); break;
    case H_ED_DEL: if (g_editing) { char id[16]; snprintf(id, sizeof(id), "%s", g_edit_id); do_delete(id); } break;
    case H_ED_CANCEL: stop_edit(); break;
    case H_CHIP: select_chip(h.i); break;
    case H_SEND: do_send(); break;
    case H_CAL_BTN: cal_toggle(); break;
    case H_CAL_PREV: case H_CAL_NEXT: cal_month(h.k == H_CAL_NEXT ? 1 : -1); break;
    case H_CAL_DAY:
        if (g_time_open) { pk_set_day(g_mo_pk.first + h.i); g_pk_day_set = TRUE; g_pk_step = 1; relayout(); }
        else cal_pick_day(g_mo_view.first + h.i);
        break;
    case H_PK_DATE: case H_PK_HOUR: case H_PK_MIN: g_pk_step = h.k - H_PK_DATE; relayout(); break;
    case H_PK_OK: time_confirm(TRUE); break;
    default: break;
    }
}

static void set_hover(Hit h)
{
    if (same_hit(h, g_hover)) return;
    g_hover = h;
    InvalidateRect(g_win, NULL, FALSE);
}

// A key while the panel itself has the focus (the list, the chips, or nothing).
static BOOL panel_key(WPARAM vk)
{
    BOOL shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
    if (g_mv >= 0) {   // a drag: Esc puts the note back; nothing else
        if (vk == VK_ESCAPE) { mv_drop(FALSE); if (GetCapture() == g_win) ReleaseCapture(); }
        return TRUE;
    }
    g_key_nav = TRUE;
    if (g_menu_on) return menu_key(vk);
    if (ctrl && (vk == VK_TAB || vk == VK_PRIOR || vk == VK_NEXT)) {   // the other list
        g_eat_char = vk == VK_TAB;
        if (vk == VK_TAB) tab_step(shift ? -1 : 1);
        else tab_walk(vk == VK_NEXT ? 1 : -1);
        return TRUE;
    }
    if (g_cal_tab) {   // the pane has its own keys (and the focus); here only Esc
        if (vk == VK_ESCAPE) panel_close_now();
        else if (g_cal_pane) SetFocus(g_cal_pane);
        return TRUE;
    }
    if (ctrl && vk == 'Z' && (g_deleting[0] || g_arc_undo[0])) { do_undo(); return TRUE; }
    if (vk == VK_ESCAPE) { escape(); return TRUE; }
    if (g_zone == Z_LIST) {
        if (ctrl && vk == 'C') { if (g_frow < g_nrow) do_copy(g_row[g_frow].id); return TRUE; }
        switch (vk) {
        case VK_UP: focus_row(g_frow - 1, TRUE); return TRUE;
        case VK_DOWN: if (g_frow + 1 >= g_nrow) focus_field(); else focus_row(g_frow + 1, TRUE); return TRUE;
        case VK_HOME: focus_row(0, TRUE); return TRUE;
        case VK_END: focus_row(g_nrow - 1, TRUE); return TRUE;
        case VK_RETURN: if (g_arc_view) menu_open(g_frow, TRUE); else if (g_frow < g_nrow) { g_zone = Z_NONE; start_edit(g_frow); } return TRUE;
        case VK_APPS: menu_open(g_frow, TRUE); return TRUE;
        case VK_SPACE: g_eat_char = TRUE; do_toggle(g_frow); return TRUE;
        case VK_DELETE: if (g_frow < g_nrow && g_row[g_frow].id[0]) { do_delete(g_row[g_frow].id); focus_row(g_frow, TRUE); } return TRUE;
        case VK_TAB:   // the next note, the previous with Shift; before the first the field, after the last the time chips
            if (shift ? g_frow > 0 : g_frow + 1 < g_nrow) focus_row(g_frow + (shift ? -1 : 1), TRUE);
            else if (!shift && L.nchips > 0) focus_chips(selected_chip_index());
            else focus_field();
            return TRUE;
        default: return FALSE;
        }
    }
    if (g_zone == Z_CHIPS) {
        switch (vk) {
        case VK_LEFT: focus_chips(g_fchip - 1); return TRUE;
        case VK_RIGHT: focus_chips(g_fchip + 1); return TRUE;
        case VK_RETURN: case VK_SPACE: g_eat_char = vk == VK_SPACE; select_chip(g_fchip); if (!g_time_open) { g_zone = Z_CHIPS; relayout(); } return TRUE;
        case VK_TAB: if (shift && g_nrow > 0) focus_row(g_nrow - 1, TRUE); else focus_field(); return TRUE;   // Shift+Tab back to the last note
        case VK_UP: case VK_DOWN: focus_field(); return TRUE;
        default: return FALSE;
        }
    }
    switch (vk) {
    case VK_UP: if (g_nrow) { focus_row(g_nrow - 1, TRUE); return TRUE; } return FALSE;
    case VK_DOWN: if (g_nrow) { focus_row(0, TRUE); return TRUE; } return FALSE;
    case VK_TAB: if (shift) focus_tools(); else focus_field(); return TRUE;
    case VK_RETURN: focus_field(); return TRUE;
    case VK_PROCESSKEY: focus_field(); return FALSE;   // the IME's first key: the composition goes on in the field
    default: return FALSE;
    }
}

// The two EDITs: Enter sends (Shift+Enter breaks the line), Esc, Tab and Up reach the panel's own keys, and an empty one shows its
// placeholder (EM_SETCUEBANNER does not work for a multi-line EDIT).
static void edit_placeholder(HWND wnd, const WCHAR *text)
{
    HDC dc;
    HFONT old;
    RECT rc;
    if (GetWindowTextLengthW(wnd) > 0 || !g_hfont) return;
    dc = GetDC(wnd);
    if (!dc) return;
    GetClientRect(wnd, &rc);
    old = (HFONT)SelectObject(dc, g_hfont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGBA(P.ink3));
    HideCaret(wnd);
    DrawTextW(dc, text, -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    ShowCaret(wnd);
    SelectObject(dc, old);
    ReleaseDC(wnd, dc);
}

static LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    BOOL shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
    LRESULT r;
    if (wnd == g_ed_text) {
        switch (msg) {
        case WM_KEYDOWN:
            if (wp == VK_RETURN && !shift && !ctrl) { g_eat_return = TRUE; if (!check_enter()) do_send(); return 0; }
            // Ctrl+Enter: saved and the panel closes, one key for "write one and go" (미나미's audit; Enter keeps it open for
            // the next note, Shift+Enter breaks the line); its WM_CHAR (a line feed) is eaten
            if (wp == VK_RETURN && ctrl && !shift) { g_eat_char = TRUE; if (do_send()) panel_close_now(); return 0; }
            if (wp == VK_ESCAPE) { g_eat_char = TRUE; escape(); return 0; }
            if (wp == VK_TAB && ctrl) { g_eat_char = TRUE; tab_step(shift ? -1 : 1); return 0; }
            if (ctrl && (wp == VK_PRIOR || wp == VK_NEXT)) { tab_walk(wp == VK_NEXT ? 1 : -1); return 0; }
            // Tab: into the list, the first note; Shift+Tab the last. Not while an IME composes: Windows hands that Tab to the
            // IME as VK_PROCESSKEY, never as VK_TAB. The time chips come after the last note (Tab in the list).
            if (wp == VK_TAB) { g_eat_char = TRUE; if (g_nrow > 0) focus_row(shift ? g_nrow - 1 : 0, TRUE); else focus_tools(); return 0; }
            if (wp == VK_UP && !shift && !ctrl && SendMessageW(wnd, EM_LINEFROMCHAR, (WPARAM)-1, 0) == 0 && g_nrow) {
                focus_row(g_nrow - 1, TRUE);
                return 0;
            }
            if (ctrl && wp == 'A') { g_eat_char = TRUE; SendMessageW(wnd, EM_SETSEL, 0, (LPARAM)-1); return 0; }
            if (ctrl && wp == 'Z' && (g_deleting[0] || g_arc_undo[0])) { g_eat_char = TRUE; do_undo(); return 0; }
            break;
        case WM_CHAR:
            if (g_eat_return && wp == VK_RETURN) { g_eat_return = FALSE; return 0; }
            if (g_eat_char) { g_eat_char = FALSE; if (wp < 32 || wp == 127) return 0; }
            if (wp == VK_ESCAPE || wp == VK_TAB || wp == 1) return 0;
            break;
        case WM_MOUSEWHEEL: {   // scrolled here, not by the EDIT: three lines a notch; the list once the text fits
            static int rest;
            int lines = (int)SendMessageW(wnd, EM_GETLINECOUNT, 0, 0), step;
            UINT per = 3;
            if (lines <= field_lines_max()) return SendMessageW(g_win, msg, wp, lp);
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &per, 0);
            if (per == 0 || per > 20) per = 3;
            rest += GET_WHEEL_DELTA_WPARAM(wp);
            step = rest / WHEEL_DELTA;
            rest -= step * WHEEL_DELTA;
            if (step) SendMessageW(wnd, EM_LINESCROLL, 0, (LPARAM)(-step * (int)per));
            return 0;
        }
        case WM_PAINT:
            r = CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
            edit_placeholder(wnd, TX(g_tab ? T_NT_MEMO_HINT : T_NT_HINT));
            return r;
        default:
            break;
        }
    } else if (wnd == g_ed_time) {
        switch (msg) {
        case WM_KEYDOWN:
            if (wp == VK_RETURN) { g_eat_return = TRUE; time_confirm(FALSE); return 0; }
            if (wp == VK_ESCAPE) { g_eat_char = TRUE; time_close(TRUE); return 0; }
            if (wp == VK_TAB) { g_eat_char = TRUE; g_pk_step = (g_pk_step + (shift ? 2 : 1)) % 3; relayout(); return 0; }
            if (pk_key(wp, shift)) return 0;
            break;
        case WM_CHAR:
            if (g_eat_return && wp == VK_RETURN) { g_eat_return = FALSE; return 0; }
            if (g_eat_char) { g_eat_char = FALSE; if (wp < 32) return 0; }
            if (wp == VK_ESCAPE || wp == VK_TAB || wp == VK_RETURN) return 0;
            break;
        case WM_KILLFOCUS:
            r = CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
            if (g_time_open && !g_closing && (HWND)wp != g_win) {   // clicked elsewhere: the sheet closes, nothing is picked
                g_time_open = FALSE;
                ShowWindow(wnd, SW_HIDE);
                PostMessageW(g_win, WM_NT_VIEW, 0, 0);
            }
            return r;
        case WM_PAINT:
            r = CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
            edit_placeholder(wnd, TX(T_NT_TIME_CUE));
            return r;
        default:
            break;
        }
    }
    return CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
}

static void on_fails(void)
{
    NtFail f[8];
    int n, i;
    EnterCriticalSection(&g_cs);
    n = g_nfails;
    memcpy(f, g_fails, sizeof(NtFail) * (size_t)n);
    g_nfails = 0;
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < n; ++i) on_fail(f[i].req, f[i].words, f[i].gone);
}

// What is in the field now becomes the draft: the new note being typed, or (while a note is edited) the new note put aside and
// the edit as far as it differs from the note. The file gets it only when it changed. Runs 500 ms after the last keystroke, and
// when the panel closes, so a crash or a restart loses at most the last half second.
static void draft_commit(void)
{
    WCHAR cur[NT_MEMO + 2], nw[NT_MEMO + 2], ed[NT_MEMO + 2];
    char eid[16];
    BOOL changed, armed = FALSE;

    if (!g_ed_text) return;
    field_text(cur, NT_MEMO + 2);
    ed[0] = eid[0] = 0;
    if (!g_editing) {
        lstrcpynW(nw, cur, NT_MEMO + 2);
    } else {
        lstrcpynW(nw, g_new_save, NT_MEMO + 2);
        if (wcscmp(cur, g_edit_text) != 0) {
            lstrcpynW(ed, cur, NT_MEMO + 2);
            snprintf(eid, sizeof(eid), "%s", g_edit_id);
        }
    }
    EnterCriticalSection(&g_cs);
    changed = wcscmp(g_draft, nw) != 0 || wcscmp(g_edraft, ed) != 0 || strcmp(g_edraft_id, eid) != 0;
    if (changed) {
        lstrcpynW(g_draft, nw, NT_MEMO + 2);
        lstrcpynW(g_edraft, ed, NT_MEMO + 2);
        snprintf(g_edraft_id, sizeof(g_edraft_id), "%s", eid);
    }
    if (wcscmp(g_synced, nw) != 0 && (!g_push_pending || wcscmp(g_push_text, nw) != 0)) {
        lstrcpynW(g_push_text, nw, NT_MEMO + 2);
        g_push_k = g_tab;
        g_push_pending = TRUE;
        armed = TRUE;
    }
    LeaveCriticalSection(&g_cs);
    if (changed) notes_save();
    if (armed && g_ev) SetEvent(g_ev);
}

// The account's draft, as the last answer said, into the field: only while the field is empty or still holds what was last synced
// (nothing typed here is lost); text typed since goes up with the next pause.
static void draft_pull(void)
{
    WCHAR *remote = (WCHAR *)malloc((NT_MEMO + 2) * sizeof(WCHAR)), *sy = (WCHAR *)malloc((NT_MEMO + 2) * sizeof(WCHAR));
    WCHAR cur[NT_MEMO + 2];
    BOOL known;

    if (!remote || !sy) { free(remote); free(sy); return; }
    EnterCriticalSection(&g_cs);
    known = g_rdraft_known;
    lstrcpynW(remote, g_rdraft, NT_MEMO + 2);
    lstrcpynW(sy, g_synced, NT_MEMO + 2);
    LeaveCriticalSection(&g_cs);
    if (known && g_ed_text && !g_closing && wcscmp(remote, sy) != 0) {
        const WCHAR *mine = g_editing ? g_new_save : (field_text(cur, NT_MEMO + 2), cur);
        if (!mine[0] || wcscmp(mine, sy) == 0) {
            if (g_editing) lstrcpynW(g_new_save, remote, NT_MEMO + 2);
            else set_field_text(remote);
            EnterCriticalSection(&g_cs);
            lstrcpynW(g_synced, remote, NT_MEMO + 2);
            lstrcpynW(g_draft, remote, NT_MEMO + 2);
            LeaveCriticalSection(&g_cs);
            notes_save();
        }
    }
    free(remote);
    free(sy);
}

static void free_back(void)
{
    if (g_bdc) { SelectObject(g_bdc, g_bold); DeleteObject(g_bbmp); DeleteDC(g_bdc); g_bdc = NULL; g_bbmp = NULL; }
    g_bw = g_bh = 0;
}

static LRESULT CALLBACK win_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        paint(dc);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint((HDC)wp);
        return 0;
    case WM_SIZE:
        if (wnd == g_win && g_ed_text) relayout();
        return 0;
    case WM_NCHITTEST: {
        POINT pt;
        LRESULT def = DefWindowProcW(wnd, msg, wp, lp);
        pt.x = (short)LOWORD(lp);
        pt.y = (short)HIWORD(lp);
        if (def == HTCLIENT && wnd == g_win) {
            ScreenToClient(wnd, &pt);
            if (pt.y < L.head_h && !in_rect(&L.close, pt.x, pt.y) && !in_rect(&L.tab[0], pt.x, pt.y) && !in_rect(&L.tab[1], pt.x, pt.y) &&
                !in_rect(&L.tab[2], pt.x, pt.y) && !in_rect(&L.cal_btn, pt.x, pt.y) && !in_rect(&L.arc_btn, pt.x, pt.y))
                return HTCAPTION;
        }
        return def;
    }
    case WM_NCMOUSEMOVE: {
        Hit none = {H_NONE, 0};
        set_hover(none);
        break;
    }
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        Hit h = hit_at(x, y);
        if (!g_tracking) {
            TRACKMOUSEEVENT te = {sizeof(te), TME_LEAVE, wnd, 0};
            TrackMouseEvent(&te);
            g_tracking = TRUE;
        }
        g_key_nav = FALSE;
        if (g_dial_drag) { dial_set(x, y); return 0; }
        if (g_thumb_drag) {
            int vis = L.list_b - L.list_t, th = L.thumb.bottom - L.thumb.top, track = vis - th;
            if (track > 0) g_scroll = (y - g_drag_dy - L.list_t) * L.scroll_max / track;
            relayout();
            return 0;
        }
        if (g_mv >= 0) { g_mv_y = y; mv_aim(); InvalidateRect(wnd, NULL, FALSE); return 0; }
        if (g_mv_armed && GetCapture() == wnd && g_press.k == H_ROW && (y - g_mv_y0 > S(6) || g_mv_y0 - y > S(6))) {
            mv_start(g_press.i, y);
            return 0;
        }
        if (GetCapture() == wnd && g_press.k) {
            BOOL in = same_hit(h, g_press);
            if (in != g_press_in) { g_press_in = in; InvalidateRect(wnd, NULL, FALSE); }
        }
        if (h.k == H_HEAD) h.k = H_NONE;
        set_hover(h);
        return 0;
    }
    case WM_MOUSELEAVE: {
        Hit none = {H_NONE, 0};
        g_tracking = FALSE;
        if (GetCapture() != wnd) set_hover(none);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        Hit h = hit_at(x, y);
        g_key_nav = FALSE;
        if (h.k == H_PILL) { g_zone = Z_NONE; SetFocus(g_ed_text); relayout(); return 0; }
        if (g_time_open && h.k >= H_CAL_PREV && h.k <= H_SHEET) {   // the sheet: the field keeps the focus (typing goes on)
            if (GetFocus() != g_ed_time) SetFocus(g_ed_time);
            if (h.k == H_DIAL) { g_dial_drag = TRUE; dial_set(x, y); SetCapture(wnd); return 0; }
            g_press = h;
            g_press_in = h.k != H_SHEET;
            if (g_press_in) SetCapture(wnd);
            relayout();
            return 0;
        }
        if (g_time_open && (h.k == H_NONE || h.k == H_HEAD)) time_close(FALSE);   // a click beside the sheet ends it
        if (h.k != H_CHIP || L.chips[h.i].kind != NC_R_PICK) {
            if (GetFocus() == g_ed_text) g_field_hold = TRUE;
            if (GetFocus() != g_win) SetFocus(g_win);
        }
        g_zone = Z_NONE;
        if (h.k == H_THUMB) {
            if (!in_rect(&L.thumb, x, y)) {   // a click in the track: the thumb jumps there
                int vis = L.list_b - L.list_t, th = L.thumb.bottom - L.thumb.top, track = vis - th;
                if (track > 0) g_scroll = (y - th / 2 - L.list_t) * L.scroll_max / track;
            }
            g_thumb_drag = TRUE;
            relayout();
            g_drag_dy = y - L.thumb.top;
            SetCapture(wnd);
            return 0;
        }
        g_press = h;
        g_press_in = h.k != H_NONE && h.k != H_HEAD;
        g_mv_armed = h.k == H_ROW && !g_arc_view && h.i < g_open_n && g_open_n > 1 && g_row[h.i].id[0];   // an open note: it can be dragged
        if (g_mv_armed) { RECT rr = row_rect(h.i); g_mv_grab = y - rr.top; g_mv_y0 = y; }
        if (g_press_in || g_field_hold) SetCapture(wnd);   // the hold ends on the button-up, wherever it is
        relayout();
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        Hit h = hit_at(x, y), was = g_press;
        BOOL fire = g_press_in && same_hit(h, was);
        if (g_field_hold) { g_field_hold = FALSE; PostMessageW(wnd, WM_NT_VIEW, 0, 0); }   // the field is back to its size
        if (g_dial_drag) {   // the hour set: on to the minutes (as a phone's clock does)
            g_dial_drag = FALSE;
            if (GetCapture() == wnd) ReleaseCapture();
            if (g_pk_step == 1) g_pk_step = 2;
            relayout();
            return 0;
        }
        g_mv_armed = FALSE;
        if (g_mv >= 0) {   // the drop (before the capture goes: its message would put the note back)
            g_mv_y = y;
            mv_aim();
            mv_drop(TRUE);
            if (GetCapture() == wnd) ReleaseCapture();
            return 0;
        }
        if (GetCapture() == wnd) ReleaseCapture();
        g_thumb_drag = FALSE;
        g_press.k = H_NONE;
        g_press_in = FALSE;
        if (fire) activate(was);
        else relayout();
        return 0;
    }
    case WM_RBUTTONUP: {   // a note's menu, as its button
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        Hit h = hit_at(x, y);
        if (wnd != g_win || g_mv >= 0) break;
        if (h.k == H_MENU_OUT) { menu_close(); relayout(); return 0; }
        if (notes_feat2() && (on_row(h.k) || h.k == H_BOX)) { g_frow = h.k == H_BOX ? h.i / 1024 : h.i; g_zone = Z_NONE; menu_open(g_frow, FALSE); return 0; }
        break;
    }
    case WM_CAPTURECHANGED:
        g_dial_drag = FALSE;
        if (g_field_hold) { g_field_hold = FALSE; PostMessageW(wnd, WM_NT_VIEW, 0, 0); }
        g_thumb_drag = FALSE;
        g_mv_armed = FALSE;
        if (g_mv >= 0) mv_drop(FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (g_menu_on) { menu_close(); relayout(); }
        if (L.lab_on && wnd == g_win) {   // over the label chips: they scroll sideways
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(wnd, &pt);
            if (in_rect(&L.lab, pt.x, pt.y)) {
                g_lab_x -= delta * S(54) / 120;
                relayout();
                set_hover(hit_at(pt.x, pt.y));
                return 0;
            }
        }
        if (g_ed_text && wnd == g_win) {   // over the text field (focused or not): the field scrolls, if it has more lines
            POINT pt;
            RECT fr;
            GetCursorPos(&pt);
            GetWindowRect(g_ed_text, &fr);
            if (PtInRect(&fr, pt) && SendMessageW(g_ed_text, EM_GETLINECOUNT, 0, 0) > field_lines_max())
                return SendMessageW(g_ed_text, msg, wp, lp);
        }
        if (L.scroll_max > 0) {
            g_scroll -= delta * S(54) / 120;
            if (g_scroll < 0) g_scroll = 0;
            if (g_scroll > L.scroll_max) g_scroll = L.scroll_max;
            relayout();
            {   // the highlight follows the row that is now under the pointer
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(wnd, &pt);
                set_hover(hit_at(pt.x, pt.y));
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (panel_key(wp)) return 0;
        break;
    case WM_SYSKEYDOWN:   // Alt+Up / Alt+Down: the note in focus one place up or down
        if ((wp == VK_UP || wp == VK_DOWN) && g_zone == Z_LIST && g_mv < 0) { move_by(g_frow, wp == VK_UP ? -1 : 1); return 0; }
        break;
    case WM_CHAR:
        if (g_eat_char) { g_eat_char = FALSE; return 0; }
        if (wp >= 32 && wp != 127 && g_ed_text && !g_cal_tab) {   // the first printable key: the field takes it
            focus_field();
            SendMessageW(g_ed_text, WM_CHAR, wp, lp);
            return 0;
        }
        return 0;
    case WM_IME_STARTCOMPOSITION: case WM_IME_COMPOSITION: case WM_IME_ENDCOMPOSITION: case WM_IME_CHAR:
        if (wnd == g_win && g_ed_text && !g_cal_tab && GetFocus() != g_ed_text && GetFocus() != g_ed_time) {
            focus_field();
            return SendMessageW(g_ed_text, msg, wp, lp);
        }
        break;
    case WM_COMMAND:
        if ((HWND)lp == g_ed_text && HIWORD(wp) == EN_CHANGE) {
            if (!g_setting) set_problem(NULL);
            SetTimer(g_win, NP_TM_DRAFT, NP_DRAFT_MS, NULL);
            relayout();
        } else if ((HWND)lp == g_ed_text && HIWORD(wp) == EN_SETFOCUS) {
            g_zone = Z_NONE;
            g_field_hold = FALSE;
            relayout();   // the field spreads
        } else if ((HWND)lp == g_ed_text && HIWORD(wp) == EN_KILLFOCUS) {
            if (!g_closing) relayout();   // and is back to its size
        } else if ((HWND)lp == g_ed_time && HIWORD(wp) == EN_CHANGE) {
            if (g_problem[0]) { set_problem(NULL); relayout(); }
            if (g_time_open) pk_follow_text();
        }
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, RGBA(P.ink));
        SetBkColor(dc, RGBA(P.surface2));
        return (LRESULT)g_br_field;
    }
    case WM_TIMER:
        if (wp == NP_TM_DRAFT) { KillTimer(wnd, NP_TM_DRAFT); draft_commit(); }
        else if (wp == NP_TM_UNDO) { bar_clear(); rows_rebuild(); relayout(); }
        else if (wp == NP_TM_COPY) { KillTimer(wnd, NP_TM_COPY); g_copied[0] = 0; InvalidateRect(wnd, NULL, FALSE); }
        else if (wp == NP_TM_FLASH) {
            if ((DWORD)(GetTickCount() - g_flash_t0) >= NP_FLASH_MS) { KillTimer(wnd, NP_TM_FLASH); g_flash_id[0] = 0; }
            InvalidateRect(wnd, NULL, FALSE);
        } else if (wp == NP_TM_ANIM) anim_tick();
        return 0;
    case WM_NT_VIEW:
        draft_pull();
        rows_rebuild();
        relayout();
        return 0;
    case WM_NT_FAIL:
        if (g_mv >= 0) { mv_drop(FALSE); if (GetCapture() == wnd) ReleaseCapture(); }
        on_fails();
        return 0;
    case WM_ACTIVATE:
        if (wnd != g_win) break;
        // A click elsewhere keeps the panel open and above other windows, the typed text and the caret with it (Kim
        // 2026-12-08: "don't let the ui disappears when i click outside of the note ui"); Esc, its x or a second 메모 close it.
        secretary_dialog_state(SECRETARY_DIALOG_NOTES, wnd, TRUE);
        if (LOWORD(wp) == WA_INACTIVE) {
            HWND f = GetFocus();
            g_focus_keep = f && (f == wnd || IsChild(wnd, f)) ? f : NULL;
        } else if (!HIWORD(wp) && !g_closing) {
            HWND f = g_focus_keep && IsWindow(g_focus_keep) && IsWindowVisible(g_focus_keep) ? g_focus_keep : g_cal_tab && g_cal_pane ? g_cal_pane : g_ed_text;
            if (f) SetFocus(f);   // a click on a row or a chip moves it on from here
        }
        return 0;
    case WM_SETTINGCHANGE: case WM_SYSCOLORCHANGE: case WM_THEMECHANGED:
        if (wnd == g_win) {
            pal_load();
            brush_make();
            dwm_style(wnd);
            cal_restyle();
            InvalidateRect(wnd, NULL, FALSE);
        }
        break;
    case WM_DPICHANGED:
        if (wnd == g_win) {
            const RECT *to = (const RECT *)lp;
            g_dpi = g_dpi_test ? g_dpi_test : HIWORD(wp);
            fonts_ensure();
            edit_font_make();
            SetWindowPos(wnd, NULL, to->left, to->top, to->right - to->left, to->bottom - to->top, SWP_NOZORDER | SWP_NOACTIVATE);
            cal_restyle();
            relayout();
        }
        return 0;
    case WM_CLOSE:
        panel_close_user();
        return 0;
    case WM_DESTROY:
        if (wnd == g_win) {
            g_closing = TRUE;
            KillTimer(wnd, NP_TM_DRAFT);
            draft_commit();
            flush_delete();
            secretary_dialog_state(SECRETARY_DIALOG_NOTES, NULL, FALSE);
            g_post_wnd = NULL;
            InterlockedExchange(&g_open, 0);
            notes_arc_close();   // the 보관함 is only there while the panel is
            KillTimer(wnd, NP_TM_UNDO);
            KillTimer(wnd, NP_TM_FLASH);
            KillTimer(wnd, NP_TM_ANIM);
            KillTimer(wnd, NP_TM_COPY);
            g_copied[0] = 0;
            g_mv = -1;
            g_mv_armed = FALSE;
            if (g_hfont) { DeleteObject(g_hfont); g_hfont = NULL; }
            if (g_br_field) { DeleteObject(g_br_field); g_br_field = NULL; }
            free_back();
            if (g_cal_pane) { cal_pane_destroy(g_cal_pane); g_cal_pane = NULL; }   // a delete waiting for its 되돌리기 is sent now
            g_cal_tab = FALSE;
            g_win = g_ed_text = g_ed_time = g_focus_keep = NULL;
            g_editing = g_time_open = FALSE;
            g_deleting[0] = g_arc_undo[0] = g_info[0] = 0;
            g_menu_on = g_arc_view = FALSE;
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

BOOL notes_can_open(void) { return g_inited && g_cfg.module_note && aimon_signed_in(); }

static void panel_destroy(void)
{
    if (g_win) { g_closing = TRUE; DestroyWindow(g_win); }
}

// The field's scrollbar follows the panel: dark on a dark panel (uxtheme's DarkMode_Explorer, Windows 10 1809 and later; by
// name, so an older Windows keeps the light one).
static void field_bar_theme(void)
{
    typedef HRESULT (WINAPI *SetThemeFn)(HWND, LPCWSTR, LPCWSTR);
    HMODULE theme;
    FARPROC fn;
    SetThemeFn set_theme;
    if (!g_ed_text || !P.dark) return;
    theme = GetModuleHandleW(L"uxtheme.dll");
    if (!theme) theme = LoadLibraryW(L"uxtheme.dll");
    if (!theme) return;
    fn = GetProcAddress(theme, "SetWindowTheme");
    CopyMemory(&set_theme, &fn, sizeof(set_theme));
    if (set_theme) set_theme(g_ed_text, L"DarkMode_Explorer", NULL);
}

static HWND make_edit(DWORD style, int id)
{
    HWND w = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | style, 0, 0, 10, 10, g_win, (HMENU)(UINT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (!w) return NULL;
    SendMessageW(w, EM_LIMITTEXT, (WPARAM)(id == 101 ? text_max() : 24), 0);
    SendMessageW(w, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    if (g_hfont) SendMessageW(w, WM_SETFONT, (WPARAM)g_hfont, FALSE);
    {
        WNDPROC old = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)edit_proc);
        if (!g_edit_proc) g_edit_proc = old;
    }
    return w;
}

// Opens the panel beside her (or in the middle of the screen the pointer is on); a second call closes it.
static void panel_open(void)
{
    RECT work, pet;
    POINT at, cur;
    HMONITOR mon;
    MONITORINFO mi;
    int w, h, x, y, gap;

    if (g_win) { panel_close_user(); return; }
    if (!g_class_ok) {
        WNDCLASSW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = win_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = NT_WIN_CLASS;
        if (!RegisterClassW(&wc)) return;
        g_class_ok = TRUE;
    }
    pal_load();
    GetCursorPos(&cur);
    {   // the monitor and the room: beside her, else under the pointer
        BOOL beside = secretary_pet_bounds(&pet) && secretary_pet_anchor(&at);
        mon = MonitorFromPoint(beside ? at : cur, MONITOR_DEFAULTTONEAREST);
        ZeroMemory(&mi, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(mon, &mi)) { SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0); }
        work = mi.rcWork;
        g_dpi = g_dpi_test ? g_dpi_test : dpi_for_monitor(mon);
        if (!g_dpi) g_dpi = 96;
        w = S(380 + MulDiv(380, 15 * g_tsz, 100));
        h = S(520 + MulDiv(520, 8 * g_tsz, 100));
        if (w > work.right - work.left) w = work.right - work.left;
        if (h > work.bottom - work.top) h = work.bottom - work.top;
        gap = S(12);
        if (beside) {
            x = pet.right + gap;
            if (x + w > work.right) x = pet.left - gap - w;
            y = at.y - h / 2;
        } else {
            x = work.left + (work.right - work.left - w) / 2;
            y = work.top + (work.bottom - work.top - h) / 2;
        }
        if (x + w > work.right) x = work.right - w;
        if (x < work.left) x = work.left;
        if (y + h > work.bottom) y = work.bottom - h;
        if (y < work.top) y = work.top;
    }
    g_closing = FALSE;
    g_win = CreateWindowExW(WS_EX_TOOLWINDOW, NT_WIN_CLASS, TX(T_NOTE_TITLE), WS_POPUP | WS_CLIPCHILDREN, x, y, w, h, NULL, NULL,
                            GetModuleHandleW(NULL), NULL);
    if (!g_win) return;
    if (!g_dpi_test) {
        UINT real = window_dpi(g_win);
        if (real != g_dpi) {   // the monitor said otherwise: the window's own dpi rules
            g_dpi = real;
            w = S(380 + MulDiv(380, 15 * g_tsz, 100));
            h = S(520 + MulDiv(520, 8 * g_tsz, 100));
            SetWindowPos(g_win, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    fonts_ensure();
    edit_font_make();
    brush_make();
    {   // the tab shown when it last closed (a saved 달력 with the module off is 할 일)
        LONG s = g_tab_saved;
        if (s == 2 && !g_cfg.module_note_cal) { s = 0; InterlockedExchange(&g_tab_saved, 0); }
        g_tab = s == 1 ? 1 : 0;
        g_cal_tab = s == 2;
        g_cal_pane = NULL;
    }
    g_mv = -1;
    g_mv_armed = FALSE;
    g_ed_text = make_edit(WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL, 101);
    g_field_bar = TRUE;   // place_children hides it until the text needs it
    field_bar_theme();
    g_ed_time = make_edit(ES_AUTOHSCROLL, 102);
    if (!g_ed_text || !g_ed_time) { DestroyWindow(g_win); return; }
    if (g_cfg.module_note_cal) {
        CalHost ch;
        cal_host(&ch);
        g_cal_pane = cal_pane_create(g_win, &ch);
    }
    if (!g_cal_pane) g_cal_tab = FALSE;
    dwm_style(g_win);
    // fresh state; a draft not sent last time comes back
    g_editing = g_time_open = FALSE;
    g_chip = NC_R_NONE;
    g_pick_set = FALSE;
    g_pick_cal = FALSE;
    g_cal_view = FALSE;
    g_menu_on = g_arc_view = FALSE;
    g_arc_undo[0] = g_info[0] = 0;
    g_dial_drag = FALSE;
    g_problem[0] = 0;
    g_deleting[0] = 0;
    g_flash_id[0] = g_flash_req[0] = g_flash_edit[0] = 0;
    g_zone = Z_NONE;
    g_key_nav = FALSE;
    g_scroll = 0;
    g_frow = 0;
    g_hover.k = g_press.k = H_NONE;
    set_field_text(g_draft);
    chips_build();
    rows_rebuild();
    if (g_edraft_id[0]) {   // an edit that was typed and not sent comes back as it was
        int ri = row_index(g_edraft_id);
        if (ri >= 0) { start_edit(ri); set_field_text(g_edraft); }
        else if (!g_draft[0]) set_field_text(g_edraft);   // the note is gone: its text is a new note's
        if (ri < 0) { g_edraft_id[0] = 0; g_edraft[0] = 0; }
    }
    layout();
    place_children();
    g_post_wnd = g_win;
    InterlockedExchange(&g_open, 1);
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
    ShowWindow(g_win, SW_SHOW);
    secretary_dialog_state(SECRETARY_DIALOG_NOTES, g_win, TRUE);
    SetForegroundWindow(g_win);
    // the caret waits in the text field at the end of any draft (Kim 2026-12-07: focused on the input initially); Up from its
    // first line still reaches the notes
    if (g_cal_tab && g_cal_pane) SetFocus(g_cal_pane);
    else SetFocus(g_ed_text);
    {
        int len = GetWindowTextLengthW(g_ed_text);
        SendMessageW(g_ed_text, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    }
    UpdateWindow(g_win);
}

void notes_open(void)
{
    if (!notes_can_open()) return;
    panel_open();
}

// A reminder card's 열기 (aimon_calrem.c): the panel (opened if it is not) on the 달력 tab at the event's day.
void notes_open_day(const char *day)
{
    if (!notes_can_open() || !g_cfg.module_note_cal) return;
    if (!panel_is_open()) panel_open();
    if (!g_win || g_closing || !g_cal_pane) return;
    tab_switch(2);
    cal_pane_goto(g_cal_pane, day);
}

// The 메모 or 바로가기 module was switched off ([modules] note, shortcuts): what it shows closes. Nothing is written but the
// half-typed text, which the closing panel keeps as a draft as it always does.
void notes_config_changed(void)
{
    if (!g_inited) return;
    calrem_config_changed();
    if (!g_cfg.module_note) {
        panel_close_now();
        if (g_card_id[0]) {
            if (secretary_note_shown()) secretary_note_hide();
            g_card_id[0] = 0;
        }
    }
    if (g_win && !g_closing) {   // the 달력 tab follows [modules] note_cal while the panel is open
        if (!g_cfg.module_note_cal && g_cal_pane) {
            if (g_cal_tab) tab_switch(0);
            cal_pane_destroy(g_cal_pane);
            g_cal_pane = NULL;
            relayout();
        } else if (g_cfg.module_note_cal && !g_cal_pane) {
            CalHost ch;
            cal_host(&ch);
            g_cal_pane = cal_pane_create(g_win, &ch);
            relayout();
        }
    }
    if (!g_cfg.module_shortcuts && g_tip_app >= 0) {
        if (secretary_note_shown()) secretary_note_hide();
        g_tip_app = -1;
    }
}

// ---------------------------------------------------------------------------
// Click hints (Vim's own process is skipped by UI Automation, so the panel lists its targets itself)

static void target_add(const RECT *monitor, ClickTarget *out, int room, int *n, RECT client, const RECT *clip)
{
    RECT scr;
    POINT a, b;
    if (*n >= room) return;
    if (clip && !IntersectRect(&client, &client, clip)) return;
    a.x = client.left; a.y = client.top;
    b.x = client.right; b.y = client.bottom;
    ClientToScreen(g_win, &a);
    ClientToScreen(g_win, &b);
    scr = R(a.x, a.y, b.x, b.y);
    if (!IntersectRect(&scr, &scr, monitor) || scr.right - scr.left < 2 || scr.bottom - scr.top < 2) return;
    out[*n].rc = scr;
    out[*n].click.x = (scr.left + scr.right) / 2;
    out[*n].click.y = (scr.top + scr.bottom) / 2;
    ++*n;
}

int notes_targets(const RECT *monitor, ClickTarget *out, int room)
{
    int n = 0, i;
    RECT list;
    if (!g_win || !IsWindowVisible(g_win) || IsIconic(g_win)) return 0;
    list = R(0, L.list_t, L.W, L.list_b);
    target_add(monitor, out, room, &n, L.close, NULL);
    for (i = 0; i < tab_count(); ++i) if (i != cur_tab()) target_add(monitor, out, room, &n, L.tab[i], NULL);
    if (g_cal_tab) return n + cal_pane_targets(g_cal_pane, monitor, out + n, room - n);
    for (i = 0; i < g_nrow; ++i) {
        RECT rr, ck, body;
        if (!g_row[i].id[0]) continue;
        rr = row_rect(i);
        ck = row_check(i);
        body = R(g_tab ? S(8) : S(52), rr.top, L.W - S(16), rr.bottom);
        if (!g_tab) target_add(monitor, out, room, &n, ck, &list);
        target_add(monitor, out, room, &n, body, &list);
    }
    for (i = 0; i < L.nchips; ++i)
        if (!(g_time_open && L.chips[i].kind == NC_R_PICK)) target_add(monitor, out, room, &n, L.chips[i].r, NULL);
    target_add(monitor, out, room, &n, L.send, NULL);
    if (!g_tab) target_add(monitor, out, room, &n, L.cal_btn, NULL);
    if (g_time_open || cal_on()) {   // the month's days and arrows, or the sheet's head
        const Month *mo = g_time_open ? &g_mo_pk : &g_mo_view;
        if (g_time_open) {
            target_add(monitor, out, room, &n, L.pk_date, NULL);
            target_add(monitor, out, room, &n, L.pk_hour, NULL);
            target_add(monitor, out, room, &n, L.pk_min, NULL);
            target_add(monitor, out, room, &n, L.pk_ok, NULL);
        }
        if (!g_time_open || g_pk_step == 0) {
            long long d, lo = g_time_open ? today_local() : mo->first;
            target_add(monitor, out, room, &n, mo->prev, NULL);
            target_add(monitor, out, room, &n, mo->next, NULL);
            for (d = mo->first; d < mo->first + mo->len; ++d) if (d >= lo) target_add(monitor, out, room, &n, month_cell(mo, d), NULL);
        }
    }
    if (L.undo_on) target_add(monitor, out, room, &n, L.undo_btn, NULL);
    if (g_editing) {
        target_add(monitor, out, room, &n, L.ed_kind, NULL);
        target_add(monitor, out, room, &n, L.ed_del, NULL);
        target_add(monitor, out, room, &n, L.ed_cancel, NULL);
    }
    return n;
}
