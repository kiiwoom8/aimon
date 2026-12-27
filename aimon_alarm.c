// aimon_alarm.c - 알람 on this PC (docs/SERVER.md "알람"; [modules] alarm, alarm_wake). The server works out when the account's
// alarms ring (server/Alarms.js) and hands out absolute times; this file rings them: a sound made in code, and a card beside
// her (in the screen's corner while she is elsewhere; a tray balloon without a pet) with 끄기 and 다시 알림.
//
// Threads: the UI thread decides and rings, on its own timer (every second while something rings or is about to, else at most
// 30 s ahead); one worker does the calls (tailmon_call slot 5) and writes "<settings>.alarms": the last answer and the
// 끄기 / 다시 알림 not sent yet, so alarms ring with no network and after a restart. Such an answer is applied here at once
// (apply_done), and done again on every list read while it waits.
//
// Kept: a time is rung once (g_passed); nothing rings more than 10 minutes late (up to 60: a card says it was missed); a time
// seen late is rung only after one try to hear from the server, so what was stopped elsewhere while this PC slept stays quiet.

#include "common.h"
#include "aimon_text.h"
#include "aimon_alarm_owner.h"

#include <mmsystem.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define AL_SLOT        5                  // tailmon_presence.c TP_PARCEL_SLOTS
#define AL_MAX         30
#define AL_FIRES       24
#define AL_JOBS        12
#define AL_TRAIL_MS    (10 * 60000)       // how often the program asks for the phones' alarm trails
#define AL_POLL_MS     (30 * 60000)       // the long poll says when the document changes; this is the spare
#define AL_RETRY_MS    30000              // an answer not sent
#define AL_READ_MS     60000              // a list not read
#define AL_RING_MS     180000
#define AL_TIMER_MS    60000              // a timer rings this long
#define AL_LATE_MS     (10 * 60000)       // rung up to this late, up to AL_MISSED_MS a card says it was missed
#define AL_MISSED_MS   (60 * 60000)
#define AL_HARD_LATE_MS (24LL * 60 * 60000)
#define AL_STALE_MS    20000              // a time this late asks the server first ...
#define AL_HEAR_MS     15000              // ... for at most this long
#define AL_IDLE_MS     (10 * 60000)       // dev `auto`: this PC is in use with input this recent
#define AL_JOB_KEEP    (24LL * 3600000)   // an answer offline this long is dropped
#define AL_AUTOS       3                  // as ALARMS_.AUTOS in server/Alarms.js
#define AL_RISE_MS     60000              // the sound grows from 20% to 100% over this
#define AL_STEP_MS     10000              // in steps of this
#define AL_NOTICE_LATE_MS 30000           // an upcoming notice is not shown later than this before its ring (as Alarms.NOTICE_LATE_MS)
#define AL_SAME_MS     10000              // two fires of one alarm this close are one ring (Alarms.SAME_MS)
// 잠결 끄기 방지 (an alarm's `guard`), the numbers of server/Alarms.js and Alarms.java
#define AL_PROOF_LOCK_MS  (8LL * 3600000)  // a ring this close locks the alarm: only the phone, after the sums, changes it
#define AL_CHECK_MS       (7 * 60000LL)    // a stop: it rings again this long after ...
#define AL_CHECK_ASK_MS   (2 * 60000LL)    // ... unless 깼어요, asked for this long before, is pressed
#define AL_CHECK_ACCEPT_MS 125000LL        // the server takes 깼어요 from this long before the ring
#define AL_CHECK_MAX      3                // then the last stop ends it

typedef struct {
    char id[16], dev[8];
    WCHAR label[128];
    BOOL timer, rise, has_tone;
    AlarmTone tone;                       // its own music (F4), when has_tone
    int snz, autos, rev, nf, hard, pre, days;
    int guard, chk;                       // 잠결 끄기 방지; chk 1..3: the awake check of the ring at `snooze` is ahead
    long long live, snooze, ack, fires[AL_FIRES];   // ack: the newest ring that was answered
} Alarm;
typedef struct { char req[48], id[16], act[8]; long long at, w; int mission, mins; } Job;   // mins: the 다시 알림 length picked at the ring (0 = the alarm's own)

static CRITICAL_SECTION g_cs;
static HANDLE g_ev, g_thread;
static volatile LONG g_stop, g_wake, g_inited, g_dirty;
static volatile LONG g_conf_new;          // the worker finished a 지금 끄기 / 되돌리기: g_conf says which (the UI thread shows its card)
static struct { char id[16]; long long at; int mode; } g_conf;   // under g_cs; mode 1 = turned off, 2 = turned on again, 3 = 오늘 끄기, 4 = 오늘 끄기 taken back
static volatile LONG g_skip_stale;        // a 이번만 건너뛰기 the server did not take (the ring had changed)
static volatile LONG g_tone_check;        // a new list came: the worker looks at its tones
static volatile LONG g_tries;             // reads of the list finished, whatever came of them

// under g_cs
static Alarm g_al[AL_MAX];
static int g_n, g_phone, g_armed;
static long long g_off;                   // the server's clock minus this PC's
static long long g_today_off;             // 오늘 끄기: every alarm stays silent until this time (server clock, ms); 0 = not off
static char g_acct[48], *g_raw;           // the account and the server's answer as it came
static Job g_jobs[AL_JOBS];
static int g_njobs;
static struct { char id[16]; long long at; } g_missed[64];
static int g_nmissed;

// UI thread
static struct { BOOL on; char id[16]; long long at; DWORD since; WCHAR label[128]; BOOL timer, rise, has_tone; AlarmTone tone; int snz, level, hard; BOOL guard; char tone_why[120]; TonePlayer *player;
                int snd, snd_kind, told, told_kind; BOOL vol; } g_ring;   // the trail: the last start of the sound (1 ok) and its kind (1 = the alarm's music), as they are and as written (told -1 = not yet)
static struct { char id[16]; long long at; } g_passed[64];
static int g_npassed;
static struct { char id[16]; long long at; } g_noticed[32];   // the upcoming notices shown (once per ring)
static int g_nnoticed;
static char g_pre_id[16];                 // the notice on show: its alarm, its ring, its label
static long long g_pre_at;
static WCHAR g_pre_label[128];
static DWORD g_pre_until;                 // another notice waits until this tick
static struct { char id[16]; long long at; } g_asked[8];   // the awake checks asked about already
static int g_nasked;
static int g_pre_mode;                    // 0 the upcoming notice (지금 끄기), 1 the card after it (되돌리기); 7 the awake check (깼어요)
static BOOL g_pre_once;                   // g_pre_mode 1: the alarm rings once, so 되돌리기 turns it on again
static UINT_PTR g_tick;
static BOOL g_hear;                       // a late time waits for the server ...
static LONG g_hear_tries;
static DWORD g_hear_since;
static long long g_drift;                 // this PC's clock against its tick count: a jump = somebody set the clock
static BOOL g_was_on;                     // the module, at the last look
static HANDLE g_rouse;                    // alarm_wake's timer
static long long g_rouse_at;
static BYTE *g_wav;

// The morning-after trail (aimon_alarm_trace.c)
static struct { char id[16]; long long at; BOOL phone; } g_seen[8];   // UI thread: due times seen whose fate is open (at 0 = free); phone = the trail says it is the phone's
typedef struct { char id[16]; long long at; BOOL ok, wake, phone; char dev[8]; } Armed;   // phone = a phone has the alarm too (`alone`)
static Armed g_armed_told[AL_MAX * 2];    // worker: the times the trail says are armed
static int g_narmed_told;

// Who rings: one process per Windows session. The program owns the alarms while it runs; after a quit the guard (`Aimon.exe --alarms`,
// aimon_alarm_guard.c) does, and the next program asks it to leave (alarm_owner_request) and starts its own worker once the guard let go.
// The mutex is taken and let go on the UI thread only (WaitForSingleObject / ReleaseMutex belong to one thread).
#ifndef OWNER_MUTEX
#define OWNER_MUTEX    L"Local\\Aimon.AlarmOwner"
#define OWNER_REQUEST  L"Local\\Aimon.AlarmOwnerRequest"
#endif
#define GUARD_ARG      L"--alarms"
static AlarmOwner g_owner;
static BOOL g_owner_open, g_guard, g_ending, g_own_wait;
static UINT_PTR g_own_tick;
static HANDLE g_launch;                   // the thread that starts the guard at quit
static void (*g_guard_balloon)(const WCHAR *title, const WCHAR *text);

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
    char num[24], c[2] = {0, 0};
    int n = 0;
    unsigned long long u = v < 0 ? 0 : (unsigned long long)v;
    do { num[n++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u && n < 23);
    while (n > 0) { c[0] = num[--n]; aimon_buf_str(b, c); }
}

static void wipe(void *p, size_t n)
{
    volatile char *c = (volatile char *)p;
    while (n--) *c++ = 0;
}

static const char *skip_ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
    return p;
}

static void get_str(const char *obj, const char *key, char *out, size_t cch)
{
    AimonBuf b = {0};
    const char *v = tailmon_jfind(obj, key);
    out[0] = 0;
    if (v && tailmon_jstr(v, &b) && b.p && strlen(b.p) < cch) snprintf(out, cch, "%s", b.p);
    free(b.p);
}

static int get_int(const char *obj, const char *key)
{
    const char *v = tailmon_jfind(obj, key);
    return v ? (int)tailmon_jnum(v) : 0;
}

// ---------------------------------------------------------------------------
// The list

// The server's answer -> the list. Under g_cs.
static BOOL read_view(const char *v)
{
    const char *items = tailmon_jfind(v, "items"), *p, *f;
    int n = 0;

    if (!items || *items != '[') return FALSE;
    ZeroMemory(g_al, sizeof(g_al));
    for (p = skip_ws(items + 1); p && *p == '{' && n < AL_MAX; p = skip_ws(p)) {
        const char *next = tailmon_jskip(p);
        Alarm *a = &g_al[n];
        char utf8[400], kind[8];
        if (!next) break;
        get_str(p, "id", a->id, sizeof(a->id));
        get_str(p, "dev", a->dev, sizeof(a->dev));
        get_str(p, "kind", kind, sizeof(kind));
        get_str(p, "label", utf8, sizeof(utf8));
        if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, a->label, 128) <= 0) a->label[0] = 0;
        a->timer = strcmp(kind, "timer") == 0;
        a->rise = get_int(p, "rise") != 0;
        a->has_tone = tone_parse(p, &a->tone);   // a tone that is not valid rings the default sound
        a->snz = get_int(p, "snz");
        if (a->snz < 1 || a->snz > 60) a->snz = 5;
        a->hard = get_int(p, "hard");
        a->days = get_int(p, "days");
        a->guard = !a->timer && get_int(p, "guard") == 1;
        if (a->guard) {
            a->hard = 2;   // its stop is always the sums
            a->chk = get_int(p, "chk");
            if (a->chk < 0 || a->chk > AL_CHECK_MAX) a->chk = 0;
        }
        f = tailmon_jfind(p, "ack");
        a->ack = f ? tailmon_jnum(f) : 0;
        f = tailmon_jfind(p, "pre");
        a->pre = f ? (int)tailmon_jnum(f) : 30;
        f = tailmon_jfind(p, "snooze");
        a->snooze = f ? tailmon_jnum(f) : 0;
        f = tailmon_jfind(p, "live");
        a->live = f ? tailmon_jnum(f) : 0;
        a->autos = get_int(p, "autos");
        a->rev = get_int(p, "rev");
        f = tailmon_jfind(p, "fires");
        for (f = f && *f == '[' ? skip_ws(f + 1) : NULL; f && *f >= '0' && *f <= '9' && a->nf < AL_FIRES; ) {
            a->fires[a->nf++] = tailmon_jnum(f);
            f = skip_ws(tailmon_jskip(f));
            if (f && *f == ',') f = skip_ws(f + 1);
        }
        if (a->id[0]) ++n;
        p = skip_ws(next);
        if (p && *p == ',') ++p;
    }
    g_n = n;
    g_phone = get_int(v, "phone");
    g_armed = get_int(v, "armed");
    f = tailmon_jfind(v, "off");
    g_today_off = f ? tailmon_jnum(f) : 0;
    return TRUE;
}

static Alarm *find(const char *id)
{
    int i;
    for (i = 0; i < g_n; ++i) if (strcmp(g_al[i].id, id) == 0) return &g_al[i];
    return NULL;
}

static BOOL near_ms(long long a, long long b) { return a - b <= AL_SAME_MS && b - a <= AL_SAME_MS; }

// A 잠결 끄기 방지 alarm that rings soon, snoozes or waits for its awake check: nothing done here turns it off.
static BOOL proof_locked(const Alarm *a, long long now)
{
    int i;
    if (!a->guard) return FALSE;
    if (a->live > 0 || a->snooze > 0 || a->chk > 0) return TRUE;
    for (i = 0; i < a->nf; ++i) if (a->fires[i] > now - AL_SAME_MS && a->fires[i] <= now + AL_PROOF_LOCK_MS) return TRUE;
    return FALSE;
}

// 모든 알람 끄기 pressed at `press` silences this ring. Never a 잠결 끄기 방지 ring within 8 h of the press.
static BOOL off_covers(const Alarm *a, long long at, long long press, long long until)
{
    return at >= press && at < until && !(a->guard && at - press <= AL_PROOF_LOCK_MS);
}

static void add_fire(Alarm *a, long long at)
{
    int i, k;
    if (a->nf == AL_FIRES) --a->nf;
    for (i = a->nf; i > 0 && a->fires[i - 1] > at; --i) {}
    if (i > 0 && a->fires[i - 1] == at) return;   // the server had this answer already (only its reply was lost)
    for (k = a->nf; k > i; --k) a->fires[k] = a->fires[k - 1];
    a->fires[i] = at;
    ++a->nf;
}

// The ring at `at` and, when `drop_to` is a pending ring, that one too leave the list.
static void drop_fires(Alarm *a, long long at, long long drop_to)
{
    int i, n = 0;
    for (i = 0; i < a->nf; ++i) if (a->fires[i] > at && !(drop_to && near_ms(a->fires[i], drop_to))) a->fires[n++] = a->fires[i];
    a->nf = n;
}

// 잠결 끄기 방지: the stop after the sums is not the end. It rings again AL_CHECK_MS later unless 깼어요 is pressed, AL_CHECK_MAX times at most.
static void proof_stopped(Alarm *a, const Job *j)
{
    long long again, pending = a->chk > 0 ? a->snooze : 0;
    int chk = pending && near_ms(pending, j->at) ? a->chk : 0;   // the stop of another ring starts the count again

    if (pending && pending > j->at + AL_SAME_MS) return;   // a stop of an older ring, or this one once more: the check stands
    if (!pending && a->ack >= j->at) return;               // the list has this stop already
    drop_fires(a, j->at, a->snooze > 0 && j->at >= a->snooze - AL_SAME_MS ? a->snooze : 0);
    a->autos = 0;
    if (a->ack < j->at) a->ack = j->at;
    if (chk >= AL_CHECK_MAX) { a->chk = 0; a->snooze = 0; return; }
    again = (j->w > j->at ? j->w : j->at) + AL_CHECK_MS;
    a->snooze = again;
    a->chk = chk + 1;
    add_fire(a, again);
}

// What an answer to a ring does to our copy of the list, as alarmDone_ of server/Alarms.js does to the account's. Under g_cs.
static void apply_done(const Job *j)
{
    Alarm *a;
    BOOL again;
    int i, k, n = 0;

    if (strcmp(j->act, "offday") == 0 || strcmp(j->act, "offto") == 0 || strcmp(j->act, "onday") == 0) {   // 모든 알람 끄기 / 다시 켜기: no alarm of the account, not a timer, rings until j->at
        long long until = j->at;
        if (strcmp(j->act, "onday") == 0) { g_today_off = 0; return; }   // the server's on:0 ends the window at now: the rings after now are back in the answered view; until it arrives they stay dropped here
        if (strcmp(j->act, "offday") == 0 && g_today_off > until) until = g_today_off;   // 오늘 끄기 never shortens a longer window
        g_today_off = until;
        for (k = 0; k < g_n; ++k) {
            Alarm *x = &g_al[k];
            if (x->timer) continue;
            for (i = 0, n = 0; i < x->nf; ++i) if (!off_covers(x, x->fires[i], j->w, until)) x->fires[n++] = x->fires[i];
            x->nf = n;
            if (off_covers(x, x->live, j->w, until)) x->live = 0;
            if (off_covers(x, x->snooze, j->w, until)) { x->snooze = 0; x->chk = 0; }
        }
        return;
    }
    a = find(j->id);
    if (!a) return;
    if (strcmp(j->act, "skip") == 0) {   // 이번만 건너뛰기: that one ring only (the server leaves it out of the list the same way)
        if (proof_locked(a, j->w)) return;   // the server refuses it: the ring stays
        for (i = 0; i < a->nf; ++i) if (a->fires[i] != j->at) a->fires[n++] = a->fires[i];
        a->nf = n;
        return;
    }
    if (strcmp(j->act, "unskip") == 0 || strcmp(j->act, "reon") == 0) {   // 되돌리기: that ring is back in the list
        for (i = 0; i < a->nf && a->fires[i] < j->at; ++i) {}
        if ((i < a->nf && a->fires[i] == j->at) || a->nf >= AL_FIRES) return;
        for (k = a->nf; k > i; --k) a->fires[k] = a->fires[k - 1];
        a->fires[i] = j->at;
        ++a->nf;
        return;
    }
    if (strcmp(j->act, "awake") == 0) {   // 깼어요: the check ring does not come
        if (a->chk <= 0 || !near_ms(a->snooze, j->at) || j->w < a->snooze - AL_CHECK_ACCEPT_MS || j->w >= a->snooze) return;
        drop_fires(a, 0, a->snooze);
        a->snooze = 0;
        a->chk = 0;
        if (a->ack < j->at) a->ack = j->at;
        return;
    }
    if (a->hard && a->live > j->at) return;
    if (a->hard && a->live == j->at) a->live = 0;
    if (a->guard) {
        if (strcmp(j->act, "stop") == 0) proof_stopped(a, j);
        return;   // no 다시 알림 for it
    }
    drop_fires(a, j->at, 0);
    again = strcmp(j->act, "snooze") == 0;
    if (again) a->autos = 0;
    else if (strcmp(j->act, "auto") == 0 && a->autos < AL_AUTOS) { ++a->autos; again = TRUE; }
    else a->autos = 0;
    if (!again) { a->snooze = 0; return; }
    {
        long long at = (j->w > j->at ? j->w : j->at) + (j->mins > 0 ? j->mins : a->snz) * 60000LL;
        a->snooze = at;   // the upcoming notice is for the alarm's own times, not for this one
        add_fire(a, at);
    }
}

// ---------------------------------------------------------------------------
// "<settings>.alarms": the account, the clock's difference, an answer not sent yet per line, then the server's list as it came

static BOOL alarms_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path(), *dot = wcsrchr(ini, L'.'), *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (!stem || stem + 8 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".alarms", 8);
    return TRUE;
}

static void alarms_save(void)
{
    WCHAR path[APP_PATH_MAX], tmp[APP_PATH_MAX + 8];
    AimonBuf b = {0};
    HANDLE f;
    DWORD wrote = 0;
    int i;

    if (!alarms_path(path, APP_PATH_MAX)) return;
    EnterCriticalSection(&g_cs);
    aimon_buf_str(&b, "acct ");
    aimon_buf_str(&b, g_acct[0] ? g_acct : "-");
    aimon_buf_str(&b, g_off < 0 ? " -" : " +");
    put_ll(&b, g_off < 0 ? -g_off : g_off);
    aimon_buf_str(&b, "\n");
    for (i = 0; i < g_njobs; ++i) {
        const Job *j = &g_jobs[i];
        aimon_buf_str(&b, "done ");
        aimon_buf_str(&b, j->req);
        aimon_buf_str(&b, " ");
        aimon_buf_str(&b, j->id);
        aimon_buf_str(&b, " ");
        aimon_buf_str(&b, j->act);
        aimon_buf_str(&b, " ");
        put_ll(&b, j->at);
        aimon_buf_str(&b, " ");
        put_ll(&b, j->w);
        if (j->mission || j->mins) aimon_buf_str(&b, j->mission ? " 1" : " 0");
        if (j->mins) { char mb[16]; snprintf(mb, sizeof(mb), " %d", j->mins); aimon_buf_str(&b, mb); }
        aimon_buf_str(&b, "\n");
    }
    for (i = 0; i < g_nmissed; ++i) {
        aimon_buf_str(&b, "missed ");
        aimon_buf_str(&b, g_missed[i].id);
        aimon_buf_str(&b, " ");
        put_ll(&b, g_missed[i].at);
        aimon_buf_str(&b, "\n");
    }
    if (g_raw) aimon_buf_str(&b, g_raw);
    LeaveCriticalSection(&g_cs);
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
    free(b.p);
}

// The whole file -> the list and the queue.
static void alarms_parse(char *text)
{
    char *line = text, *next;
    int i;

    for (; line && *line && *line != '{'; line = next) {
        char at[24], w[24], act[8];
        int mission = 0, mins = 0;
        Job j;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        ZeroMemory(&j, sizeof(j));
        if (strncmp(line, "acct ", 5) == 0) {
            char acct[48], off[24];
            if (sscanf(line, "acct %47s %23s", acct, off) == 2 && strcmp(acct, "-") != 0) {
                snprintf(g_acct, sizeof(g_acct), "%s", acct);
                g_off = tailmon_jnum(off + 1) * (off[0] == '-' ? -1 : 1);
            }
        } else if (sscanf(line, "missed %15s %23s", j.id, at) == 2 && g_nmissed < 64) {
            snprintf(g_missed[g_nmissed].id, sizeof(g_missed[0].id), "%s", j.id);
            g_missed[g_nmissed++].at = tailmon_jnum(at);
        } else if (sscanf(line, "done %47s %15s %7s %23s %23s %d %d", j.req, j.id, act, at, w, &mission, &mins) >= 5 && g_njobs < AL_JOBS) {
            j.mission = mission == 1;
            j.mins = mins >= 1 && mins <= 60 ? mins : 0;   // a 다시 알림 length is 5, 10, 15 or 30 (1-60 accepted); anything else = the alarm's own
            snprintf(j.act, sizeof(j.act), "%s", act);
            j.at = tailmon_jnum(at);
            j.w = tailmon_jnum(w);
            g_jobs[g_njobs++] = j;
        }
    }
    if (!line || *line != '{' || !g_acct[0] || !read_view(line)) return;
    g_raw = _strdup(line);
    for (i = 0; i < g_njobs; ++i) apply_done(&g_jobs[i]);
}

// At the start, before the worker runs.
static void alarms_load(void)
{
    WCHAR path[APP_PATH_MAX];
    HANDLE f;
    LARGE_INTEGER size;
    char *text;
    DWORD got = 0;

    if (!alarms_path(path, APP_PATH_MAX)) return;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 1024 * 1024 && (text = (char *)malloc((size_t)size.QuadPart + 1)) != NULL) {
        if (ReadFile(f, text, (DWORD)size.QuadPart, &got, NULL)) {
            text[got] = 0;
            alarms_parse(text);
        }
        free(text);
    }
    CloseHandle(f);
}

// ---------------------------------------------------------------------------
// The worker

// Signed in with Google; another account (or none) drops this one's alarms.
static volatile LONG g_misses;             // reads of the identity in a row that found nobody (3 = signed out)

static BOOL account_ready(void)
{
    LONG misses;
    AimonId id;
    BOOL ok = aimon_identity(&id) && id.email[0] && id.account[0], changed;

    misses = ok ? 0 : g_misses + 1;
    InterlockedExchange(&g_misses, misses);
    if (!ok && misses < 3) { wipe(&id, sizeof(id)); return FALSE; }   // one failed read of its file is no sign-out
    EnterCriticalSection(&g_cs);
    changed = strcmp(g_acct, ok ? id.account : "") != 0;
    if (changed) {
        g_n = g_njobs = g_nmissed = 0;
        g_off = 0;
        g_today_off = 0;
        free(g_raw);
        g_raw = NULL;
        snprintf(g_acct, sizeof(g_acct), "%s", ok ? id.account : "");
    }
    LeaveCriticalSection(&g_cs);
    wipe(&id, sizeof(id));
    if (changed) { InterlockedExchange(&g_dirty, 1); InterlockedExchange(&g_wake, 1); }
    return ok;
}

// The server's list becomes ours (v is freed or kept), with the answers it does not know yet done to it.
static BOOL take_view(char *v)
{
    const char *now = v ? tailmon_jfind(v, "now") : NULL;
    BOOL ok = FALSE;
    int i;

    EnterCriticalSection(&g_cs);
    if (now && read_view(v)) {
        for (i = 0; i < g_njobs; ++i) apply_done(&g_jobs[i]);
        g_off = tailmon_jnum(now) - local_utc_ms();
        free(g_raw);
        g_raw = v;
        v = NULL;
        ok = TRUE;
    }
    LeaveCriticalSection(&g_cs);
    free(v);
    if (ok) {
        InterlockedExchange(&g_dirty, 1);
        InterlockedExchange(&g_tone_check, 1);
        if (g_main_wnd) PostMessageW(g_main_wnd, WM_APP_ALARM, 0, 0);
    }
    return ok;
}

// The local date of a server-clock time, as alarmOff's `to` takes it.
static BOOL ring_date(long long at, char *out, size_t cch)
{
    SYSTEMTIME utc, loc;
    FILETIME ft;
    ULARGE_INTEGER u;

    u.QuadPart = (unsigned long long)at * 10000ULL + 116444736000000000ULL;   // server ms are UTC: no g_off
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(NULL, &utc, &loc)) return FALSE;
    snprintf(out, cch, "%04u-%02u-%02u", loc.wYear % 10000u, loc.wMonth % 100u, loc.wDay % 100u);   // % : mingw-w64 sees it fits
    return TRUE;
}

static char *send_done(const Job *j, char *why, int cch)
{
    AimonBuf b = {0};
    char *v;
    aimon_buf_str(&b, "{\"req\":");
    aimon_buf_json(&b, j->req);
    if (strcmp(j->act, "offday") == 0 || strcmp(j->act, "offto") == 0 || strcmp(j->act, "onday") == 0) {   // 모든 알람 끄기 / 다시 켜기 for the whole account; the server counts the day in this PC's zone
        char tz[64], date[16];
        clock_iana_zone(tz, sizeof(tz));
        aimon_buf_str(&b, strcmp(j->act, "onday") == 0 ? ",\"on\":0" : ",\"on\":1");
        if (strcmp(j->act, "offto") == 0 && ring_date(j->at, date, sizeof(date))) {   // the first day they ring again
            aimon_buf_str(&b, ",\"to\":");
            aimon_buf_json(&b, date);
        }
        aimon_buf_str(&b, ",\"w\":");
        put_ll(&b, j->w);
        if (tz[0]) {
            aimon_buf_str(&b, ",\"tz\":");
            aimon_buf_json(&b, tz);
        }
        aimon_buf_str(&b, "}");
        v = b.failed ? NULL : tailmon_call("alarmOff", b.p, AL_SLOT, why, cch);
        free(b.p);
        return v;
    }
    aimon_buf_str(&b, ",\"id\":");
    aimon_buf_json(&b, j->id);
    if (strcmp(j->act, "skip") == 0) {   // not an answer to a ring: one change of the alarm, which the server refuses when that ring is no longer the next
        aimon_buf_str(&b, ",\"patch\":{\"skipNext\":1,\"skipAt\":");
        put_ll(&b, j->at);
        aimon_buf_str(&b, "},\"w\":");
        put_ll(&b, j->w);
        aimon_buf_str(&b, "}");
        v = b.failed ? NULL : tailmon_call("alarmSet", b.p, AL_SLOT, why, cch);
        free(b.p);
        return v;
    }
    if (strcmp(j->act, "unskip") == 0 || strcmp(j->act, "reon") == 0) {   // 되돌리기 of that one ring; a one-time alarm too, which the server refuses once its time went by (on:1 would set another day)
        aimon_buf_str(&b, ",\"patch\":{\"skipNext\":0,\"skipAt\":");
        put_ll(&b, j->at);
        aimon_buf_str(&b, "},\"w\":");
        put_ll(&b, j->w);
        aimon_buf_str(&b, "}");
        v = b.failed ? NULL : tailmon_call("alarmSet", b.p, AL_SLOT, why, cch);
        free(b.p);
        return v;
    }
    aimon_buf_str(&b, ",\"act\":");
    aimon_buf_json(&b, j->act);
    aimon_buf_str(&b, ",\"at\":");
    put_ll(&b, j->at);
    aimon_buf_str(&b, ",\"w\":");
    put_ll(&b, j->w);
    if (j->mission) aimon_buf_str(&b, ",\"mission\":1");   // a hard 2 alarm's stop is taken only after its sums
    if (j->mins > 0 && strcmp(j->act, "snooze") == 0) { char mb[40]; snprintf(mb, sizeof(mb), ",\"mins\":%d", j->mins); aimon_buf_str(&b, mb); }
    aimon_buf_str(&b, "}");
    v = b.failed ? NULL : tailmon_call("alarmDone", b.p, AL_SLOT, why, cch);
    free(b.p);
    return v;
}

static int cmp_ll(const void *a, const void *b)
{
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

// Whether there is something the PC would ring with nobody at the program. Under g_cs.
static BOOL work_pending(BOOL ringing)
{
    int i;
    if (!g_cfg.module_alarm || !g_acct[0]) return FALSE;
    if (ringing || g_njobs) return TRUE;
    for (i = 0; i < g_n; ++i)
        if (strcmp(g_al[i].dev, "phone") != 0 && (g_al[i].nf > 0 || (g_al[i].hard && g_al[i].live))) return TRUE;
    return FALSE;
}

static BOOL alone(const Alarm *a);

static BOOL has_fire(const Alarm *a, long long at)
{
    int k;
    if (a->hard && a->live == at) return TRUE;
    for (k = 0; k < a->nf; ++k) if (a->fires[k] == at) return TRUE;
    return FALSE;
}

// The trail (worker): `armed` for each alarm's next time on this PC, `disarmed` for one still ahead that left the list. Written on a
// change only. ok = the Task Scheduler took the times.
static void trace_armed(BOOL ok, BOOL wake)
{
    static Armed want[AL_MAX], gone[AL_MAX * 2];
    long long now = local_utc_ms(), off;
    int i, k, n = 0, ngone = 0, keep = 0;
    BOOL on;

    EnterCriticalSection(&g_cs);
    off = g_off;
    on = g_cfg.module_alarm && g_acct[0];
    for (i = 0; i < g_narmed_told; ++i) {
        const Alarm *a = on ? find(g_armed_told[i].id) : NULL;
        if (g_armed_told[i].at <= now + off) continue;   // it came: what happened then is written by the ring
        if (a && strcmp(a->dev, "phone") != 0 && has_fire(a, g_armed_told[i].at)) g_armed_told[keep++] = g_armed_told[i];
        else gone[ngone++] = g_armed_told[i];
    }
    g_narmed_told = keep;
    for (i = 0; on && i < g_n; ++i) {
        if (strcmp(g_al[i].dev, "phone") == 0) continue;
        for (k = 0; k < g_al[i].nf && g_al[i].fires[k] <= now + off; ++k) {}
        if (k == g_al[i].nf) continue;
        lstrcpynA(want[n].id, g_al[i].id, sizeof(want[n].id));
        want[n].at = g_al[i].fires[k];
        want[n].ok = ok;
        want[n].wake = wake;
        want[n].phone = !alone(&g_al[i]);
        lstrcpynA(want[n].dev, g_al[i].dev, sizeof(want[n].dev));
        ++n;
    }
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < ngone; ++i) alarm_trace(now, "disarmed", gone[i].id, gone[i].at, "why=list");
    for (i = 0; i < n; ++i) {
        for (k = 0; k < g_narmed_told; ++k) if (g_armed_told[k].at == want[i].at && strcmp(g_armed_told[k].id, want[i].id) == 0) break;
        if (k < g_narmed_told && g_armed_told[k].ok == ok && g_armed_told[k].wake == wake &&
            g_armed_told[k].phone == want[i].phone && strcmp(g_armed_told[k].dev, want[i].dev) == 0) continue;
        if (k == g_narmed_told) {
            if (k == AL_MAX * 2) { memmove(g_armed_told, g_armed_told + 1, sizeof(g_armed_told[0]) * (size_t)--k); }
            else ++g_narmed_told;
        }
        g_armed_told[k] = want[i];
        alarm_trace(now, "armed", want[i].id, want[i].at, "task=%s wake=%d dev=%s phone=%d", ok ? "ok" : "failed", wake ? 1 : 0,
                    want[i].dev, want[i].phone ? 1 : 0);
    }
}

// The Task Scheduler backstop (aimon_alarm_sched.c) follows the list: the next times, and the sign-in trigger while any alarm is set.
static void sched_refresh(void)
{
    long long t[AL_MAX * 3], now = local_utc_ms();
    int i, k, n = 0, count;
    BOOL keep, ok, wake = g_cfg.module_alarm_wake != 0;

    EnterCriticalSection(&g_cs);
    keep = work_pending(g_ring.on);
    for (i = 0; keep && i < g_n; ++i) {
        if (strcmp(g_al[i].dev, "phone") == 0) continue;
        for (k = 0, count = 0; k < g_al[i].nf && count < 3; ++k)
            if (g_al[i].fires[k] - g_off > now + 20000) { t[n++] = g_al[i].fires[k] - g_off; ++count; }
    }
    LeaveCriticalSection(&g_cs);
    qsort(t, (size_t)n, sizeof(t[0]), cmp_ll);
    ok = alarm_sched_apply(t, keep ? n : -1, wake);
    if (!ok) app_log(L"alarm: the Task Scheduler backstop was not set");
    trace_armed(ok, wake);
}

// When the worker reads the list next. The program has the long poll of tailmon_presence.c (the server answers at once when the list
// changes), so 30 minutes is the spare. A guard has none: it reads every 8 s while an alarm rings (a 끄기 on the phone ends it here),
// every 60 s otherwise, and once more 15 s before the next ring, so an alarm changed or deleted elsewhere does not ring on.
static DWORD poll_ms(void)
{
    long long now, next = 0;
    DWORD ms = 60000;
    int i, k;
    if (!g_guard) return AL_POLL_MS;
    if (g_ring.on) return 8000;
    EnterCriticalSection(&g_cs);
    now = local_utc_ms() + g_off;
    for (i = 0; i < g_n; ++i) {
        if (strcmp(g_al[i].dev, "phone") == 0) continue;
        for (k = 0; k < g_al[i].nf; ++k)
            if (g_al[i].fires[k] > now) { if (!next || g_al[i].fires[k] < next) next = g_al[i].fires[k]; break; }
    }
    LeaveCriticalSection(&g_cs);
    if (next && next - now - 15000 < (long long)ms) ms = next - now - 15000 < 1000 ? 1000 : (DWORD)(next - now - 15000);
    return ms;
}

// ---------------------------------------------------------------------------
// The tones (F4): each alarm's own music, fetched and decoded to a WAV by the worker before it rings, so the ring only copies it

#define TONE_SLOTS 3
typedef struct { AlarmTone t; BYTE *wav; DWORD len; char why[120]; DWORD tried; BOOL fetched; } ToneSlot;
static ToneSlot g_tz[TONE_SLOTS];         // under g_cs

static BOOL same_tone(const AlarmTone *a, const AlarmTone *b)
{
    return strcmp(a->k, b->k) == 0 && a->s == b->s && a->e == b->e;
}

static ToneSlot *tone_slot(const AlarmTone *t, BOOL make)
{
    int i, free_at = -1;
    for (i = 0; i < TONE_SLOTS; ++i) if (g_tz[i].t.k[0] && same_tone(&g_tz[i].t, t)) return &g_tz[i];
    if (!make) return NULL;
    for (i = 0; i < TONE_SLOTS; ++i) if (!g_tz[i].t.k[0]) { free_at = i; break; }
    if (free_at < 0) free_at = 0;   // the oldest goes (every look moves the live ones to the front: see tones_prepare)
    free(g_tz[free_at].wav);
    ZeroMemory(&g_tz[free_at], sizeof(g_tz[free_at]));
    g_tz[free_at].t = *t;
    return &g_tz[free_at];
}

// The file of a tone is read and the part decoded into its slot. `fetch`: this is the worker, which may go to the server.
static BOOL tone_load(const AlarmTone *t, BOOL fetch, char *why, int cch)
{
    WCHAR path[APP_PATH_MAX];
    DWORD len = 0;
    BYTE *wav;
    ToneSlot *z;
    if (!tone_path(t, path, APP_PATH_MAX)) { snprintf(why, (size_t)cch, "the tone is not valid"); return FALSE; }
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        if (!fetch) { snprintf(why, (size_t)cch, "the file is not on this PC yet"); return FALSE; }
        if (!tone_fetch(t, AL_SLOT, why, cch)) return FALSE;
    }
    wav = tone_decode(path, t->s, t->e, &len, why, cch);
    if (!wav) return FALSE;
    EnterCriticalSection(&g_cs);
    z = tone_slot(t, TRUE);
    free(z->wav);
    z->wav = wav;
    z->len = len;
    z->why[0] = 0;
    LeaveCriticalSection(&g_cs);
    return TRUE;
}

// The worker fetches every file a PC ring may need, soonest first; only the first TONE_SLOTS are also decoded (the PCM is the memory).
// A failure is tried again after 5 minutes.
static struct { char k[65]; DWORD at; } g_ftry[16];   // worker only

static BOOL fetch_due(const char *k)
{
    int i, free_at = 0;
    DWORD now = GetTickCount();
    for (i = 0; i < 16; ++i) {
        if (strcmp(g_ftry[i].k, k) == 0) {
            if ((long)(now - g_ftry[i].at) < 300000) return FALSE;
            g_ftry[i].at = now | 1;
            return TRUE;
        }
        if (!g_ftry[i].k[0]) free_at = i;
    }
    snprintf(g_ftry[free_at].k, sizeof(g_ftry[free_at].k), "%.64s", k);   // a key is 64 hex digits; the bound is for the compiler
    g_ftry[free_at].at = now | 1;
    return TRUE;
}

static void tones_prepare(void)
{
    AlarmTone want[AL_MAX];
    long long key[AL_MAX];
    int n = 0, i, j;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; ++i) {
        long long k;
        if (!g_al[i].has_tone || strcmp(g_al[i].dev, "phone") == 0) continue;
        if (g_al[i].nf <= 0 && !g_al[i].snooze && !g_al[i].live) continue;   // off, or nothing to ring
        k = g_al[i].nf > 0 ? g_al[i].fires[0] : 0;
        for (j = 0; j < n; ++j) if (same_tone(&want[j], &g_al[i].tone)) break;
        if (j < n) { if (k < key[j]) key[j] = k; continue; }
        want[n] = g_al[i].tone;
        key[n++] = k;
    }
    LeaveCriticalSection(&g_cs);
    for (i = 1; i < n; ++i) {   // soonest first
        AlarmTone t = want[i];
        long long k = key[i];
        for (j = i; j > 0 && key[j - 1] > k; --j) { want[j] = want[j - 1]; key[j] = key[j - 1]; }
        want[j] = t;
        key[j] = k;
    }
    for (i = 0; i < n && !g_stop; ++i) {
        ToneSlot *z;
        char why[120];
        BOOL have, retry;
        why[0] = 0;
        if (i >= TONE_SLOTS) {   // the file only: the ring decodes it when it comes
            WCHAR path[APP_PATH_MAX];
            if (tone_path(&want[i], path, APP_PATH_MAX) && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && fetch_due(want[i].k)
                && !tone_fetch(&want[i], AL_SLOT, why, sizeof(why)))
                app_log(L"alarm: tone not fetched (%hs)", why);
            continue;
        }
        EnterCriticalSection(&g_cs);
        z = tone_slot(&want[i], FALSE);
        have = z && z->wav;
        retry = !z || (long)(GetTickCount() - z->tried) >= 300000;
        LeaveCriticalSection(&g_cs);
        if (have || !retry) continue;
        if (!tone_load(&want[i], TRUE, why, sizeof(why))) {
            EnterCriticalSection(&g_cs);
            z = tone_slot(&want[i], TRUE);
            z->tried = GetTickCount() | 1;
            snprintf(z->why, sizeof(z->why), "%s", why);
            LeaveCriticalSection(&g_cs);
            app_log(L"alarm: tone not ready (%hs)", why);
        }
    }
}

// What a finished job means for the person (worker): 1 = a 지금 끄기 the server took, 2 = a 되돌리기 it took, 0 = nothing to say. A
// quiet call the server did not take raises g_skip_stale: 1 = that ring was no longer the next, 2 = changed since it was pressed.
static int job_effect(const Job *j, const char *v)
{
    const char *stored = tailmon_jfind(v, "stored");
    BOOL stale = stored && strncmp(stored, "false", 5) == 0;
    if (strcmp(j->act, "skip") == 0) {
        if (stale) {   // 3: a 잠결 끄기 방지 alarm that rings soon is the phone's alone to change
            const char *r = tailmon_jfind(v, "reason");
            InterlockedExchange(&g_skip_stale, r && strncmp(r, "\"guard\"", 7) == 0 ? 3 : 1);
            return 0;
        }
        return 1;
    }
    if (stale && (strcmp(j->act, "offday") == 0 || strcmp(j->act, "offto") == 0 || strcmp(j->act, "onday") == 0 ||
                  strcmp(j->act, "unskip") == 0 || strcmp(j->act, "reon") == 0)) { InterlockedExchange(&g_skip_stale, 2); return 0; }
    if (strcmp(j->act, "offday") == 0 || strcmp(j->act, "offto") == 0) return 3;
    if (strcmp(j->act, "onday") == 0) return 4;
    return strcmp(j->act, "unskip") == 0 || strcmp(j->act, "reon") == 0 ? 2 : 0;
}

// The server did not take an answer. What the list just read still shows as ringing rings here again (a stop without the sums of an alarm that
// asks for them since); a 깼어요 it refused is said when the check ring still comes.
static void answer_refused(const Job *j)
{
    Alarm *a;
    BOOL again = FALSE;
    size_t i;
    BOOL awake = strcmp(j->act, "awake") == 0;

    if (!awake && strcmp(j->act, "stop") != 0 && strcmp(j->act, "snooze") != 0) return;
    EnterCriticalSection(&g_cs);
    a = find(j->id);
    if (a && awake) {
        if (a->chk > 0 && near_ms(a->snooze, j->at)) { InterlockedExchange(&g_skip_stale, 2); again = TRUE; }
    } else if (a && a->live == j->at) {
        for (i = 0; i < sizeof(g_passed) / sizeof(g_passed[0]); ++i)
            if (g_passed[i].at == j->at && strcmp(g_passed[i].id, j->id) == 0) g_passed[i].id[0] = 0;
        again = TRUE;
        app_log(L"alarm: the answer was not taken, it rings again");
    }
    LeaveCriticalSection(&g_cs);
    if (again && g_main_wnd) PostMessageW(g_main_wnd, WM_APP_ALARM, 0, 0);
}

// After the list was taken: the UI thread shows what became of it.
static void conf_post(const Job *j, int mode)
{
    EnterCriticalSection(&g_cs);
    snprintf(g_conf.id, sizeof(g_conf.id), "%s", j->id);
    g_conf.at = j->at;
    g_conf.mode = mode;
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_conf_new, 1);
    if (g_main_wnd) PostMessageW(g_main_wnd, WM_APP_ALARM, 0, 0);
}

// The phones' trails for tools/alarm_trace.py: the text comes only when a phone sent something since `*at`. Nothing here is
// retried or told: the next turn asks again.
static void trail_fetch(long long *at)
{
    AimonBuf a = {0}, text = {0};
    char why[256], *v;
    const char *t;
    aimon_buf_str(&a, "{\"since\":");
    put_ll(&a, *at);
    aimon_buf_str(&a, "}");
    v = a.failed ? NULL : tailmon_call("alarmTrail", a.p, AL_SLOT, why, sizeof(why));
    free(a.p);
    t = v ? tailmon_jfind(v, "text") : NULL;
    if (t && tailmon_jstr(t, &text) && !text.failed && alarm_trace_phone(text.p ? text.p : "") && (t = tailmon_jfind(v, "at")) != NULL)
        *at = tailmon_jnum(t);
    free(text.p);
    free(v);
}

static DWORD WINAPI alarm_worker(LPVOID param)
{
    DWORD poll_at = GetTickCount(), retry_at = poll_at, trail_at = poll_at + 30000;
    long long trail_got = 0;
    int fails = 0;
    (void)param;

    while (!g_stop) {
        char why[256], *v;
        Job job;
        BOOL have, ok, refused, not_taken;
        DWORD now;
        int fx;

        ZeroMemory(&job, sizeof(job));
        WaitForSingleObject(g_ev, 5000);
        if (g_stop) break;
        if (InterlockedExchange(&g_dirty, 0)) { alarms_save(); sched_refresh(); }
        now = GetTickCount();
        if (!account_ready()) { if (InterlockedExchange(&g_wake, 0)) InterlockedIncrement(&g_tries); continue; }
        if (InterlockedExchange(&g_tone_check, 0)) tones_prepare();
        EnterCriticalSection(&g_cs);
        have = g_njobs > 0;
        if (have) job = g_jobs[0];
        LeaveCriticalSection(&g_cs);
        if (have) {
            if ((long)(now - retry_at) < 0 && !g_wake) continue;
            InterlockedExchange(&g_wake, 0);
            why[0] = 0;
            if ((strcmp(job.act, "offday") == 0 || strcmp(job.act, "offto") == 0) && local_utc_ms() + g_off >= job.at) {   // the days it was for have ended while it waited: it must not switch the next day off
                v = NULL;
                refused = TRUE;
                snprintf(why, sizeof(why), "invalid_argument: the day ended");
            } else {
                v = send_done(&job, why, sizeof(why));
                refused = !v && (strstr(why, "invalid_argument") || strstr(why, "not_found"));
            }
            fx = v ? job_effect(&job, v) : 0;
            {
                const char *stored = v ? tailmon_jfind(v, "stored") : NULL;
                not_taken = stored && strncmp(stored, "false", 5) == 0;
            }
            ok = v || refused || local_utc_ms() - job.w > AL_JOB_KEEP;
            if (ok) {
                EnterCriticalSection(&g_cs);
                if (g_njobs && strcmp(g_jobs[0].req, job.req) == 0)
                    memmove(g_jobs, g_jobs + 1, sizeof(g_jobs[0]) * (size_t)--g_njobs);
                have = g_njobs > 0;
                LeaveCriticalSection(&g_cs);
                fails = 0;
                InterlockedExchange(&g_dirty, 1);
                if (!take_view(v) && !have) InterlockedExchange(&g_wake, 1);   // refused: the list as the server has it
                else if (not_taken) answer_refused(&job);
                if (fx) conf_post(&job, fx);
                SetEvent(g_ev);
            } else {
                retry_at = now + (DWORD)(++fails > 5 ? AL_RETRY_MS : 5000 * fails);
                if (fails > 1) take_view(tailmon_call("alarms", "", AL_SLOT, why, sizeof(why)));   // refused for long: new alarms come all the same
                else app_log(L"alarm: an answer waits for the connection (%hs)", why);
            }
            InterlockedIncrement(&g_tries);
        } else if ((g_cfg.module_alarm && (long)(now - poll_at) >= 0) || InterlockedExchange(&g_wake, 0)) {
            InterlockedExchange(&g_wake, 0);
            ok = take_view(tailmon_call("alarms", "", AL_SLOT, why, sizeof(why)));
            poll_at = GetTickCount() + (ok ? poll_ms() : AL_READ_MS);
            InterlockedIncrement(&g_tries);
            if (ok) SetEvent(g_ev);   // the file
        } else if (!g_guard && g_cfg.module_alarm && !g_ring.on && (long)(now - trail_at) >= 0) {   // last: an answer or a new list goes first
            trail_fetch(&trail_got);
            trail_at = GetTickCount() + AL_TRAIL_MS;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// The sound: two seconds, looped. An alarm: four rising chimes; a timer: three double beeps.

#define RATE  22050
#define WAV_N (RATE * 2)

static void put32(BYTE *p, DWORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24); }

static void sound_make(BYTE *wav, BOOL timer, double gain)
{
    static const double chime[4] = {659.3, 784.0, 987.8, 1318.5};   // E5 G5 B5 E6
    int i, k, n = timer ? 6 : 4;

    memcpy(wav, "RIFF", 4);
    put32(wav + 4, 36 + WAV_N * 2);
    memcpy(wav + 8, "WAVEfmt ", 8);
    put32(wav + 16, 16);
    put32(wav + 20, 1 | 1 << 16);          // PCM, mono
    put32(wav + 24, RATE);
    put32(wav + 28, RATE * 2);
    put32(wav + 32, 2 | 16 << 16);         // 16 bits
    memcpy(wav + 36, "data", 4);
    put32(wav + 40, WAV_N * 2);
    for (i = 0; i < WAV_N; ++i) {
        double s = 0, t;
        int v;
        for (k = 0; k < n; ++k) {
            double from = timer ? (k / 2) * 0.5 + (k % 2) * 0.16 : k * 0.22, len = timer ? 0.11 : 0.6, hz = timer ? 1046.5 : chime[k], env;
            t = (double)i / RATE - from;
            if (t < 0 || t >= len) continue;
            env = (t < 0.008 ? t / 0.008 : 1) * exp(-t * (timer ? 8 : 6)) * (len - t < 0.02 ? (len - t) / 0.02 : 1);
            s += env * (sin(6.2831853 * hz * t) + 0.3 * sin(12.5663706 * hz * t));
        }
        v = (int)(s * gain * 0.55 * 32767);
        if (v > 32767) v = 32767;
        if (v < -32767) v = -32767;
        wav[44 + 2 * i] = (BYTE)v;
        wav[45 + 2 * i] = (BYTE)(v >> 8);
    }
}

static void sound_stop(void) { PlaySoundW(NULL, NULL, 0); }

static BOOL sound_play(BOOL timer, double gain)
{
    if (!g_wav) g_wav = (BYTE *)malloc(44 + WAV_N * 2);
    if (!g_wav) return FALSE;
    sound_stop();   // the buffer is the one playing
    sound_make(g_wav, timer, gain);
    return PlaySoundW((LPCWSTR)g_wav, NULL, SND_MEMORY | SND_ASYNC | SND_LOOP | SND_NODEFAULT);
}

// ---------------------------------------------------------------------------
// Ringing (UI thread)

static long long server_now(void)
{
    long long off;
    EnterCriticalSection(&g_cs);
    off = g_off;
    LeaveCriticalSection(&g_cs);
    return local_utc_ms() + off;
}

static void pass(const char *id, long long at)
{
    EnterCriticalSection(&g_cs);   // answer_refused (the worker) takes one out again
    snprintf(g_passed[g_npassed].id, sizeof(g_passed[0].id), "%s", id);
    g_passed[g_npassed].at = at;
    g_npassed = (g_npassed + 1) % (int)(sizeof(g_passed) / sizeof(g_passed[0]));
    LeaveCriticalSection(&g_cs);
}

static BOOL was_passed(const char *id, long long at)
{
    size_t i;
    for (i = 0; i < sizeof(g_passed) / sizeof(g_passed[0]); ++i)
        if (g_passed[i].at == at && strcmp(g_passed[i].id, id) == 0) return TRUE;
    return FALSE;
}

// Remember a missed hard fire on this device, including across restarts.
static BOOL remember_missed(const char *id, long long at)
{
    int i;
    BOOL added = FALSE;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nmissed; ++i)
        if (g_missed[i].at == at && strcmp(g_missed[i].id, id) == 0) break;
    if (i == g_nmissed) {
        if (g_nmissed == 64) { memmove(g_missed, g_missed + 1, sizeof(g_missed[0]) * 63); --g_nmissed; }
        snprintf(g_missed[g_nmissed].id, sizeof(g_missed[0].id), "%s", id);
        g_missed[g_nmissed++].at = at;
        added = TRUE;
    }
    LeaveCriticalSection(&g_cs);
    if (added) { InterlockedExchange(&g_dirty, 1); if (g_ev) SetEvent(g_ev); }
    return added;
}

// dev `auto`: a phone always rings; this PC too while it is in use, and in any case with no phone, or with one that has not
// heard of the alarm's last change yet. Under g_cs.
static BOOL alone(const Alarm *a) { return !g_phone || g_armed < a->rev; }

static BOOL rings_here(const Alarm *a)
{
    LASTINPUTINFO lii = {sizeof(lii), 0};
    if (strcmp(a->dev, "phone") == 0) return FALSE;
    if (strcmp(a->dev, "auto") != 0 || alone(a)) return TRUE;
    return !input_session_away() && GetLastInputInfo(&lii) && GetTickCount() - lii.dwTime < AL_IDLE_MS;
}

// Queues what became of a ring and does it to our copy of the list.
static void answer_mn(const char *id, long long at, const char *act, BOOL mission, int mins)
{
    static unsigned serial;
    LARGE_INTEGER q;
    Job j;

    ZeroMemory(&j, sizeof(j));
    QueryPerformanceCounter(&q);
    snprintf(j.req, sizeof(j.req), "pca%08lx%08lx%04x%04lx", (unsigned long)GetTickCount(), (unsigned long)q.LowPart, ++serial & 0xffff,
             (unsigned long)(GetCurrentProcessId() & 0xffff));
    snprintf(j.id, sizeof(j.id), "%s", id);
    snprintf(j.act, sizeof(j.act), "%s", act);
    j.at = at;
    j.w = server_now();
    j.mission = mission;
    j.mins = mins;
    EnterCriticalSection(&g_cs);
    if (g_njobs == AL_JOBS) memmove(g_jobs, g_jobs + 1, sizeof(g_jobs[0]) * (size_t)--g_njobs);
    g_jobs[g_njobs++] = j;
    apply_done(&j);
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_dirty, 1);
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
    app_log(L"alarm: %hs", act);
}

static void answer_m(const char *id, long long at, const char *act, BOOL mission) { answer_mn(id, at, act, mission, 0); }

static void answer(const char *id, long long at, const char *act) { answer_m(id, at, act, FALSE); }

// The next 0:00 of this PC's day, on the server's clock (ms): when 오늘 끄기 ends. DST makes a day 23 or 25 hours, so the local
// midnight is converted back to UTC rather than 24 h added.
static long long next_midnight(void)
{
    SYSTEMTIME utc, loc, mid;
    FILETIME ft;
    ULARGE_INTEGER u;

    u.QuadPart = (unsigned long long)server_now() * 10000ULL + 116444736000000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(NULL, &utc, &loc)) return 0;
    loc.wHour = loc.wMinute = loc.wSecond = loc.wMilliseconds = 0;
    if (!SystemTimeToFileTime(&loc, &ft)) return 0;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart += 864000000000ULL;   // the next day's date, as a wall-clock time
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, &loc) || !TzSpecificLocalTimeToSystemTime(NULL, &loc, &mid) || !SystemTimeToFileTime(&mid, &ft)) return 0;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

// 오늘 끄기 (on) / 다시 켜기 (!on) of every alarm: queued like any answer, so it survives no network and a restart.
void alarm_off_today(BOOL on)
{
    long long until;
    if (!g_inited) return;
    until = on ? next_midnight() : 0;
    if (on && !until) return;
    answer("-", until, on ? "offday" : "onday");
}

// 모든 알람 끄기 up to `until` (0:00 of the day they ring again, server clock), longer or shorter than a window already open
void alarm_off_to(long long until)
{
    if (!g_inited || until <= server_now()) return;
    answer("-", until, "offto");
}

// The time the alarms stay off until (ms, server clock), 0 = they are on.
long long alarm_off_until(void)
{
    long long until, now;
    if (!g_inited) return 0;   // the lock is made with the core: the clock window may be drawn without it (clock_preview)
    now = server_now();
    EnterCriticalSection(&g_cs);
    until = g_today_off;
    LeaveCriticalSection(&g_cs);
    return until > now ? until : 0;
}

BOOL alarm_ringing(void) { return g_ring.on; }

static int trace_late(long long at, long long now) { return now - at > 0x7fffffff ? 0x7fffffff : (int)(now - at); }

static void trace_end(const char *id, long long at, const char *act) { alarm_trace(local_utc_ms(), "end", id, at, "act=%s", act); }

// The trail (UI thread): `awake` once for a due time, when this PC first sees it, with how late that is. busy = another alarm
// rings, so this one waits.
static void seen_note(const char *id, long long at, long long now)
{
    int i, slot = -1;
    for (i = 0; i < 8; ++i) {
        if (!g_seen[i].at) { if (slot < 0) slot = i; }
        else if (g_seen[i].at == at && strcmp(g_seen[i].id, id) == 0) return;
    }
    if (slot < 0) return;
    lstrcpynA(g_seen[slot].id, id, sizeof(g_seen[slot].id));
    g_seen[slot].at = at;
    g_seen[slot].phone = FALSE;
    alarm_trace(local_utc_ms(), "awake", id, at, g_ring.on ? "late=%d busy=1" : "late=%d", trace_late(at, now));
}

// Not this PC's to ring: written at first sight, before this PC asks the server, so that neither the wait nor how late the PC came
// back reads as a miss here.
static void seen_phone(const char *id, long long at)
{
    int i;
    for (i = 0; i < 8; ++i) if (g_seen[i].at == at && !g_seen[i].phone && strcmp(g_seen[i].id, id) == 0) {
        g_seen[i].phone = TRUE;
        alarm_trace(local_utc_ms(), "phone", id, at, NULL);
    }
}

// Its fate is known: it rings, was missed or is the phone's. TRUE = the trail said it is the phone's.
static BOOL seen_done(const char *id, long long at)
{
    BOOL phone = FALSE;
    int i;
    for (i = 0; i < 8; ++i) if (g_seen[i].at == at && strcmp(g_seen[i].id, id) == 0) { phone = g_seen[i].phone; g_seen[i].at = 0; }
    return phone;
}

// Seen due, then gone before it rang: ended, changed or switched off while this PC asked the server or another alarm rang.
static void seen_gone(BOOL on)
{
    int i;
    for (i = 0; i < 8; ++i) {
        const Alarm *a;
        BOOL there;
        if (!g_seen[i].at) continue;
        EnterCriticalSection(&g_cs);
        a = on ? find(g_seen[i].id) : NULL;
        there = a && has_fire(a, g_seen[i].at) && !was_passed(a->id, g_seen[i].at);
        LeaveCriticalSection(&g_cs);
        if (there) continue;
        if (!g_seen[i].phone) trace_end(g_seen[i].id, g_seen[i].at, "dropped");
        g_seen[i].at = 0;
    }
}

static void trace_missed(const char *id, long long at)
{
    if (seen_done(id, at)) return;
    alarm_trace(local_utc_ms(), "end", id, at, "act=missed late=%d", trace_late(at, server_now()));
}

// After ring_sound(): whether it plays, once a ring and again when that changes.
static void trace_sound(void)
{
    if (g_ring.told == g_ring.snd && g_ring.told_kind == g_ring.snd_kind) return;
    g_ring.told = g_ring.snd;
    g_ring.told_kind = g_ring.snd_kind;
    alarm_trace(local_utc_ms(), "sound", g_ring.id, g_ring.at, "ok=%d kind=%s hard=%d", g_ring.snd ? 1 : 0,
                g_ring.snd_kind ? "tone" : "default", g_ring.hard ? 1 : 0);   // ok: Windows took the sound, not that anyone heard it
    if (g_ring.vol) return;
    g_ring.vol = TRUE;
    alarm_trace_volume(local_utc_ms(), g_ring.id, g_ring.at);
}

static void ring_end(void)
{
    if (!g_ring.on) { alarm_ring_hide(); return; }
    g_ring.on = FALSE;
    sound_stop();
    tone_player_stop(g_ring.player);
    g_ring.player = NULL;
    tone_ring_state(FALSE);
    SetThreadExecutionState(ES_CONTINUOUS);
    alarm_ring_hide();
    if (!g_guard) secretary_alarm_card_hide();
}

// Her card has no slide and no sums: with the slide on (the default), or for a hard 2 alarm, and always in the guard, the ring has a window.
static BOOL ring_window(void) { return g_guard || g_cfg.module_alarm_slide || g_ring.hard == 2; }

static void clock_text(long long at, WCHAR *out, int cch)
{
    SYSTEMTIME st;
    FILETIME ft, lft;
    ULARGE_INTEGER u;
    out[0] = 0;
    EnterCriticalSection(&g_cs);
    u.QuadPart = (unsigned long long)at * 10000ULL + 116444736000000000ULL;   // server ms are UTC
    LeaveCriticalSection(&g_cs);
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (FileTimeToLocalFileTime(&ft, &lft) && FileTimeToSystemTime(&lft, &st)) _snwprintf(out, (size_t)cch, L"%02d:%02d", (int)st.wHour, (int)st.wMinute);
    out[cch - 1] = 0;
}

static void card_text(SecretaryCard *c, const WCHAR *label, BOOL timer, long long at)
{
    ZeroMemory(c, sizeof(*c));
    c->kind = SECRETARY_CARD_ALARM;
    clock_text(at, c->when, 24);
    if (timer) lstrcpynW(c->when, TX(T_AL_TIMER), 24);
    lstrcpynW(c->title, label[0] ? label : timer ? TX(T_AL_TIMER) : TX(T_AL_ALARM), 128);
}

// the card's second line: when it rings again, and why the default sound rings when her own music could not
static void ring_sub(WCHAR *out, int cch)
{
    BOOL tone = g_ring.tone_why[0] && g_ring.level >= 0;   // also after the music stopped (has_tone is then off)
    out[0] = 0;
    if (g_ring.hard != 2) {   // a hard 2 alarm has no snooze and never ends itself: no 다시 알림 line
        _snwprintf(out, (size_t)cch, TX(T_AL_AGAIN_IN), g_ring.snz);
        out[cch - 1] = 0;
    }
    if (tone) {
        size_t n = wcslen(out);
        if (n) _snwprintf(out + n, (size_t)cch - n, L" \u00b7 %ls", TX(T_AL_TONE_OFF));
        else _snwprintf(out, (size_t)cch, L"%ls", TX(T_AL_TONE_OFF));
        out[cch - 1] = 0;
    }
}

// Shown again every second: another card, the bubble or she herself may have put it away. FALSE: there is no pet to show it.
static BOOL ring_card(void)
{
    SecretaryCard c;
    if (ring_window()) {
        AlarmRingView v;
        ZeroMemory(&v, sizeof(v));
        lstrcpynW(v.title, g_ring.label[0] ? g_ring.label : g_ring.timer ? TX(T_AL_TIMER) : TX(T_AL_ALARM), 128);
        clock_text(g_ring.at, v.when, 24);
        if (g_ring.timer) lstrcpynW(v.when, TX(T_AL_TIMER), 24);
        if (!g_ring.label[0] || wcscmp(v.title, v.when) == 0) v.title[0] = 0;   // no name of its own, or the big line says it: no second line
        ring_sub(v.sub, 64);
        v.snooze = g_ring.hard != 2;   // a snooze would be the way out of the sums
        v.slide = g_cfg.module_alarm_slide != 0;
        v.mission = g_ring.hard == 2;
        v.sums = g_ring.guard ? 5 : 3;   // 잠결 끄기 방지: five, as on the phone
        alarm_ring_show(&v);
        return TRUE;
    }
    card_text(&c, g_ring.label, g_ring.timer, g_ring.at);
    ring_sub(c.sub, 64);
    lstrcpynW(c.button, TX(T_AL_STOP), 24);
    lstrcpynW(c.close, TX(T_AL_AGAIN), 16);
    secretary_card_show(&c);
    return secretary_note_shown();
}

// The alarm's own music: the part's WAV (from the worker's slot, or decoded now when the file is already here) played looped on its
// own waveOut voice, the rise applied inside it. FALSE: the default sound rings, and g_ring.tone_why says why.
static BOOL sound_play_tone(void)
{
    ToneSlot *z;
    BOOL ok = FALSE, ready;
    char why[120] = "";
    EnterCriticalSection(&g_cs);
    z = tone_slot(&g_ring.tone, FALSE);
    ready = z && z->wav;
    if (z && !z->wav) snprintf(why, sizeof(why), "%s", z->why);
    LeaveCriticalSection(&g_cs);
    if (!ready) {   // the worker has not got it yet: when the file is here, decode it now
        char err[120] = "";
        if (tone_load(&g_ring.tone, FALSE, err, sizeof(err))) why[0] = 0;
        else if (!why[0]) snprintf(why, sizeof(why), "%s", err);
    }
    EnterCriticalSection(&g_cs);
    z = tone_slot(&g_ring.tone, FALSE);
    if (z && z->wav && z->len > 44) {
        sound_stop();   // the default sound of an earlier step
        g_ring.player = tone_player_start(z->wav, z->len, TRUE, g_ring.rise, GetTickCount() - g_ring.since);
        ok = g_ring.player != NULL;
        if (!ok) snprintf(why, sizeof(why), "the sound could not be played");
    }
    LeaveCriticalSection(&g_cs);
    if (ok) g_ring.tone_why[0] = 0;
    else {
        if (!g_ring.tone_why[0]) app_log(L"alarm: the default sound rings (%hs)", why[0] ? why : "the tone is not ready");
        snprintf(g_ring.tone_why, sizeof(g_ring.tone_why), "%s", why[0] ? why : "the tone is not ready");
    }
    return ok;
}

static void ring_sound(void)
{
    if (g_ring.player) {   // the music rises by itself, as long as the voice lives
        if (tone_player_alive(g_ring.player)) return;
        tone_player_stop(g_ring.player);
        g_ring.player = NULL;
        g_ring.has_tone = FALSE;   // the default sound from here on, and the card says why
        snprintf(g_ring.tone_why, sizeof(g_ring.tone_why), "the sound stopped");
        g_ring.level = -1;
        app_log(L"alarm: the music stopped, the default sound rings");
    }
    DWORD t = GetTickCount() - g_ring.since;
    int level = !g_ring.rise || t >= AL_RISE_MS ? AL_RISE_MS / AL_STEP_MS : (int)(t / AL_STEP_MS);
    if (level == g_ring.level) return;
    g_ring.level = level;
    {
        double gain = 0.2 + 0.8 * level * AL_STEP_MS / AL_RISE_MS;
        g_ring.snd_kind = g_ring.has_tone && sound_play_tone();
        g_ring.snd = g_ring.snd_kind || sound_play(g_ring.timer, gain);
    }
}

static void ring_start(const Alarm *a, long long at)
{
    tone_player_stop(g_ring.player);
    ZeroMemory(&g_ring, sizeof(g_ring));
    g_ring.on = TRUE;
    snprintf(g_ring.id, sizeof(g_ring.id), "%s", a->id);
    lstrcpynW(g_ring.label, a->label, 128);
    g_ring.at = at;
    g_ring.since = GetTickCount();
    g_ring.timer = a->timer;
    g_ring.guard = a->guard;
    g_ring.rise = a->rise && !(a->guard && a->chk > 0);   // the ring of an unanswered awake check is at full volume at once
    g_ring.snz = a->snz;
    g_ring.hard = a->hard;
    g_ring.has_tone = a->has_tone;
    g_ring.tone = a->tone;
    g_ring.level = g_ring.told = -1;
    tone_ring_state(TRUE);
    pass(a->id, at);
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);   // a PC woken for this stays up, its screen lit
    ring_sound();
    if (!ring_window()) secretary_dismiss();   // her bubble would hide the card
    if (!ring_card()) {
        WCHAR text[200];
        _snwprintf(text, 200, TX(T_AL_BALLOON), g_ring.label[0] ? g_ring.label : TX(T_AL_ALARM));
        text[199] = 0;
        tray_balloon_alarm(TX(T_MOD_ALARM), text);
    }
    seen_done(g_ring.id, at);
    trace_sound();
    app_log(L"alarm: ringing");
}

// Nobody answered it: a card, for ten minutes.
static void missed_card(const WCHAR *label, BOOL timer, long long at)
{
    SecretaryCard c;
    WCHAR hm[16];
    card_text(&c, label, timer, at);
    clock_text(at, hm, 16);
    _snwprintf(c.when, 24, L"%ls %ls", TX(T_AL_MISSED), hm);
    c.when[23] = 0;
    c.life_ms = 10 * 60000;
    if (g_guard) { if (g_guard_balloon) g_guard_balloon(c.when, c.title); return; }
    secretary_card_show(&c);
    if (!secretary_note_shown()) tray_balloon(c.when, c.title);
}

static void missed(const Alarm *a, long long at)
{
    pass(a->id, at);
    missed_card(a->label, a->timer, at);
    answer(a->id, at, "missed");
    trace_missed(a->id, at);
}

// ---------------------------------------------------------------------------
// The upcoming notice (the phone's, Alarms.upcoming): `pre` minutes before an alarm's next regular ring, a card with 이번만 건너뛰기;
// never for a timer, a ring that is a 다시 알림 time or the skipped one (the list has left that out), a device that does not ring it,
// and not later than 30 s before the ring.

static BOOL was_noticed(const char *id, long long at)
{
    size_t i;
    for (i = 0; i < sizeof(g_noticed) / sizeof(g_noticed[0]); ++i)
        if (g_noticed[i].at == at && strcmp(g_noticed[i].id, id) == 0) return TRUE;
    return FALSE;
}

static void remember_noticed(const char *id, long long at)
{
    snprintf(g_noticed[g_nnoticed].id, sizeof(g_noticed[0].id), "%s", id);
    g_noticed[g_nnoticed].at = at;
    g_nnoticed = (g_nnoticed + 1) % (int)(sizeof(g_noticed) / sizeof(g_noticed[0]));
}

// The next ring that is the alarm's own time: not a 다시 알림 (0 = none). Under g_cs.
static long long next_regular(const Alarm *a, long long now)
{
    int k;
    for (k = 0; k < a->nf; ++k) {
        long long f = a->fires[k];
        if (f <= now) continue;
        if (a->snooze > 0 && f - a->snooze <= AL_SAME_MS && a->snooze - f <= AL_SAME_MS) continue;
        return f;
    }
    return 0;
}

// TRUE: `out` / `at` are the alarm whose notice is due (the first by its time); `later` is the time of the next one not due yet (0 = none).
static BOOL notice_due(long long now, Alarm *out, long long *at, long long *later)
{
    BOOL found = FALSE;
    long long best = 0;
    int i;

    *later = 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; ++i) {
        const Alarm *a = &g_al[i];
        long long f, t;
        if (a->timer || a->pre <= 0 || !(f = next_regular(a, now)) || was_noticed(a->id, f)) continue;
        if (f - AL_NOTICE_LATE_MS <= now || !rings_here(a)) continue;
        t = f - a->pre * 60000LL;
        if (t > now) { if (!*later || t < *later) *later = t; continue; }
        if (!found || t < best) { *out = *a; *at = f; best = t; found = TRUE; }
    }
    LeaveCriticalSection(&g_cs);
    return found;
}

static void notice_card(const WCHAR *when, const WCHAR *title, int life_ms)
{
    SecretaryCard c;
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_ALARM;
    lstrcpynW(c.when, when, 24);
    lstrcpynW(c.title, title, 128);
    c.life_ms = life_ms;
    if (g_guard) { if (g_guard_balloon) g_guard_balloon(c.when, c.title); return; }
    secretary_card_show(&c);
    if (!secretary_note_shown()) tray_balloon(c.when, c.title);
}

static void day_text(long long at, WCHAR *out, int cch);

static void pre_show(const Alarm *a, long long at, long long now)
{
    SecretaryCard c;
    WCHAR hm[16], text[160];
    long long life = at - now - AL_NOTICE_LATE_MS;

    remember_noticed(a->id, at);
    clock_text(at, hm, 16);
    snprintf(g_pre_id, sizeof(g_pre_id), "%s", a->id);
    g_pre_at = at;
    g_pre_mode = 0;
    lstrcpynW(g_pre_label, a->label, 128);
    if (life < 5000) life = 5000;
    if (life > 60000) life = 60000;
    g_pre_until = GetTickCount() + (DWORD)life;
    if (!g_pre_until) g_pre_until = 1;
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_ALARM_PRE;
    c.life_ms = (int)life;
    lstrcpynW(c.when, hm, 24);
    lstrcpynW(c.title, a->label[0] ? a->label : TX(T_AL_ALARM), 128);
    {   // the sub line: what rings next if this one is used (the same alarm's next ring in its list)
        long long nx = next_regular(a, at);
        if (nx) {
            WCHAR day[24], nhm[16];
            day_text(nx, day, 24);
            clock_text(nx, nhm, 16);
            _snwprintf(c.sub, 64, TX(T_AQ_UPC_NEXT), day, nhm);
            c.sub[63] = 0;
        } else lstrcpynW(c.sub, TX(T_AQ_HEAD_NONE), 64);
    }
    if (proof_locked(a, now)) {   // only the phone changes it now: no button that skips it
        lstrcpynW(c.sub, TX(T_AL_PROOF_PHONE), 64);
    } else
    {   // the button names the day of the ring it skips: 오늘만 / 내일만 / 수요일만 끄기
        WCHAR day[24];
        day_text(at, day, 24);
        if (!day[0]) lstrcpynW(c.button, TX(T_AL_SKIP), 24);
        else if (wcscmp(day, TX(T_CL_TODAY)) == 0) lstrcpynW(c.button, TX(T_AQ_JUST_TODAY), 24);
        else if (wcscmp(day, TX(T_CL_TOMORROW)) == 0) lstrcpynW(c.button, TX(T_AQ_JUST_TOMORROW), 24);
        else _snwprintf(c.button, 24, TX(T_AQ_JUST_DAY), day);
        c.button[23] = 0;
    }
    {   // 오늘 끄기 only for a ring that is still today (a ring after 0:00 is not what it would silence)
        long long mid = next_midnight();
        if (mid && at < mid) lstrcpynW(c.button2, TX(T_AL_OFFDAY), 24);
    }
    lstrcpynW(c.close, TX(T_AL_OPEN), 16);
    _snwprintf(text, 160, L"%ls · %ls", hm, c.title);
    text[159] = 0;
    if (g_guard) { if (g_guard_balloon) g_guard_balloon(TX(T_AL_UPCOMING), text); return; }   // the guard has no buttons: the time and the name
    secretary_card_show(&c);
    if (!secretary_note_shown()) tray_balloon(TX(T_AL_UPCOMING), text);
    app_log(L"alarm: upcoming notice");
}

// FALSE: the ring the upcoming card is for is no longer in the list (skipped or switched off on another device, changed, deleted).
static BOOL pre_ring_there(void)
{
    BOOL there = FALSE;
    Alarm *a;
    int k;
    EnterCriticalSection(&g_cs);
    a = find(g_pre_id);
    for (k = 0; a && k < a->nf; ++k) if (a->fires[k] == g_pre_at) there = TRUE;
    LeaveCriticalSection(&g_cs);
    return there;
}

// The weekday words of T_AL_WEEKDAYS ("일요일,월요일,..."; Sunday first) and the word for a day: 오늘, 내일, the weekday, or M/D a week or more on.
static void day_text(long long at, WCHAR *out, int cch)
{
    SYSTEMTIME st, today;
    FILETIME ft, lft;
    ULARGE_INTEGER u;
    long long d0, d1, now = server_now();
    int k;
    out[0] = 0;
    EnterCriticalSection(&g_cs);
    u.QuadPart = (unsigned long long)at * 10000ULL + 116444736000000000ULL;
    LeaveCriticalSection(&g_cs);
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &st)) return;
    EnterCriticalSection(&g_cs);
    u.QuadPart = (unsigned long long)now * 10000ULL + 116444736000000000ULL;
    LeaveCriticalSection(&g_cs);
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &today)) return;
    {
        SYSTEMTIME a = st, b = today;
        a.wHour = a.wMinute = a.wSecond = a.wMilliseconds = 0;
        b.wHour = b.wMinute = b.wSecond = b.wMilliseconds = 0;
        SystemTimeToFileTime(&a, &ft);
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        d1 = (long long)(u.QuadPart / 864000000000ULL);
        SystemTimeToFileTime(&b, &ft);
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        d0 = (long long)(u.QuadPart / 864000000000ULL);
    }
    if (d1 == d0) lstrcpynW(out, TX(T_CL_TODAY), cch);
    else if (d1 == d0 + 1) lstrcpynW(out, TX(T_CL_TOMORROW), cch);
    else if (d1 > d0 && d1 < d0 + 7) {
        const WCHAR *p = TX(T_AL_WEEKDAYS);
        for (k = 0; k < st.wDayOfWeek && p; ++k) { p = wcschr(p, L','); if (p) ++p; }
        for (k = 0; p && p[k] && p[k] != L',' && k < cch - 1; ++k) out[k] = p[k];
        out[k] = 0;
    } else _snwprintf(out, (size_t)cch, L"%d/%d", (int)st.wMonth, (int)st.wDay);
    out[cch - 1] = 0;
}

// The first ring at or after `from` over the alarms that are not timers (0 = none): what rings next after 오늘 끄기.
static long long first_ring_from(long long from)
{
    long long best = 0, n;
    int k;
    EnterCriticalSection(&g_cs);
    for (k = 0; k < g_n; ++k) {
        if (g_al[k].timer) continue;
        n = next_regular(&g_al[k], from);
        if (n > 0 && (best == 0 || n < best)) best = n;
    }
    LeaveCriticalSection(&g_cs);
    return best;
}

// How many 잠결 끄기 방지 alarms ring between `now` and `until` in spite of 모든 알람 끄기.
static int proof_still(long long now, long long until)
{
    int i, k, n = 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; ++i) {
        if (!g_al[i].guard) continue;
        for (k = 0; k < g_al[i].nf; ++k) if (g_al[i].fires[k] > now && g_al[i].fires[k] < until) { ++n; break; }
    }
    LeaveCriticalSection(&g_cs);
    return n;
}

// After a 지금 끄기 the server took (or a 되돌리기): what happened and what comes next. The 지금 끄기 card has a 되돌리기 while the ring
// is more than 30 s ahead, and goes when that stops being so (or after a minute), so the button never does nothing.
static void conf_show(long long now)
{
    SecretaryCard c;
    Alarm a, *p;
    WCHAR hm[16];
    char id[16];
    long long at, next = 0, life;
    int mode;
    BOOL have = FALSE;

    EnterCriticalSection(&g_cs);
    snprintf(id, sizeof(id), "%s", g_conf.id);
    at = g_conf.at;
    mode = g_conf.mode;
    if (mode >= 3) have = TRUE;
    else if ((p = find(id)) != NULL) { a = *p; next = next_regular(p, at); have = TRUE; }
    LeaveCriticalSection(&g_cs);
    if (!have || g_guard) return;
    if (mode == 3) {   // 오늘 끄기: all alarms stay silent until 0:00 (at); the card names the first ring after it and goes after a minute (the all-off bar keeps 다시 켜기)
        WCHAR day[24], nhm[16];
        long long nx = first_ring_from(at - 1), life = 60000;
        ZeroMemory(&c, sizeof(c));
        c.kind = SECRETARY_CARD_ALARM_PRE;
        lstrcpynW(c.title, TX(T_AL_OFFDAY_ALL), 128);
        if (nx) {
            day_text(nx, day, 24);
            clock_text(nx, nhm, 16);
            _snwprintf(c.sub, 64, TX(T_AQ_NEXT_IS), day, nhm);
            c.sub[63] = 0;
        } else lstrcpynW(c.sub, TX(T_AQ_HEAD_NONE), 64);
        {   // a 잠결 끄기 방지 ring within 8 h is not turned off: say how many
            int still = proof_still(now, at);
            if (still) { _snwprintf(c.sub, 64, TX(T_AL_PROOF_STILL), still); c.sub[63] = 0; }
        }
        lstrcpynW(c.button, TX(T_CL_UNDO), 24);
        c.life_ms = (int)life;
        g_pre_id[0] = 0;
        g_pre_at = at;
        g_pre_mode = 2;
        g_pre_until = GetTickCount() + (DWORD)life;
        if (!g_pre_until) g_pre_until = 1;
        secretary_card_show(&c);
        if (!secretary_note_shown()) tray_balloon(c.title, c.sub);
        app_log(L"alarm: off for today, card");
        return;
    }
    if (mode == 4) {
        notice_card(TX(T_AL_OFFDAY_ON), TX(T_AL_OFFDAY_ALL_ON), 8000);
        return;
    }
    clock_text(at, hm, 16);
    if (mode == 2) {
        WCHAR when[24];
        _snwprintf(when, 24, TX(T_AL_BACK_ON), hm);
        when[23] = 0;
        notice_card(when, a.label[0] ? a.label : TX(T_AL_ALARM), 8000);
        return;
    }
    if (at <= now) return;
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_ALARM_PRE;
    _snwprintf(c.when, 24, TX(T_AL_OFF_DONE), hm);
    c.when[23] = 0;
    lstrcpynW(c.title, a.label[0] ? a.label : TX(T_AL_ALARM), 128);
    if (a.days == 0) lstrcpynW(c.sub, TX(T_AL_ONCE_OFF), 64);
    else if (next) {
        WCHAR day[24], nhm[16];
        day_text(next, day, 24);
        clock_text(next, nhm, 16);
        _snwprintf(c.sub, 64, TX(T_AL_NEXT_IS), day, nhm);
        c.sub[63] = 0;
    }
    if (at - now > 30000 + 3000) {
        lstrcpynW(c.button, TX(T_CL_UNDO), 24);
        life = at - now - 30000;
    } else life = at - now;
    if (life > 60000) life = 60000;
    if (life < 3000) life = 3000;
    c.life_ms = (int)life;
    if (c.button[0]) {
        snprintf(g_pre_id, sizeof(g_pre_id), "%s", id);
        g_pre_at = at;
        g_pre_mode = 1;
        g_pre_once = a.days == 0;
    } else g_pre_id[0] = 0;
    g_pre_until = GetTickCount() + (DWORD)life;
    if (!g_pre_until) g_pre_until = 1;
    secretary_card_show(&c);
    if (!secretary_note_shown()) { WCHAR text[160]; _snwprintf(text, 160, L"%ls %ls", c.title, c.sub); text[159] = 0; tray_balloon(c.when, text); }
    app_log(L"alarm: turned off, card");
}

// The card's 지금 끄기 (0) or 열기 (1); on the card after it, 되돌리기 (0).
void alarm_pre_click(int which)
{
    if (g_pre_mode == 7 && which == 0) {   // 깼어요: the check ring does not come
        char id[16];
        long long at = g_pre_at;
        BOOL taken;
        snprintf(id, sizeof(id), "%s", g_pre_id);
        g_pre_id[0] = 0;
        g_pre_mode = 0;
        g_pre_until = 0;
        secretary_pre_card_hide();
        if (id[0]) {
            answer(id, at, "awake");
            EnterCriticalSection(&g_cs);
            {
                Alarm *a = find(id);
                taken = !a || a->chk == 0;   // too late: the ring comes, and says so itself
            }
            LeaveCriticalSection(&g_cs);
            if (taken) notice_card(g_pre_label[0] ? g_pre_label : TX(T_AL_ALARM), TX(T_AL_AWAKE_DONE), 8000);
        }
        alarm_step();
        return;
    }
    if (g_pre_mode == 6) {   // the waiting 다시 알림: 지금 끄기 stops that ring (the one its card named)
        if (which == 0 && g_pre_id[0]) answer(g_pre_id, g_pre_at, "stop");
        g_pre_id[0] = 0;
        g_pre_mode = 0;
        g_pre_until = 0;
        alarm_step();
        return;
    }
    if (g_pre_mode == 5) {   // the card after 끄기: 오늘 남은 알람 N개도 끄기 (0) turns the rest of today off
        if (which == 0) alarm_off_today(TRUE);
        g_pre_mode = 0;
        g_pre_until = 0;
        alarm_step();
        return;
    }
    if (g_pre_mode == 2) {   // the card after 오늘 끄기: 되돌리기 turns the alarms on again
        if (which == 0) alarm_off_today(FALSE);
        g_pre_mode = 0;
        g_pre_until = 0;
        alarm_step();
        return;
    }
    if (which == 2) {   // 오늘 끄기 on the upcoming card
        g_pre_id[0] = 0;
        alarm_off_today(TRUE);
        return;
    }
    if (g_pre_mode == 1) {   // 되돌리기: through the same queue, so it survives no network and a restart
        if (which == 0 && g_pre_id[0] && g_pre_at - server_now() > 5000) answer(g_pre_id, g_pre_at, g_pre_once ? "reon" : "unskip");
        g_pre_id[0] = 0;
        g_pre_mode = 0;
        alarm_step();
        return;
    }
    if (which == 1) { if (!clock_shown()) clock_open(); return; }
    if (!g_pre_id[0]) return;
    answer(g_pre_id, g_pre_at, "skip");   // its card comes when the server took it (conf_show)
    g_pre_id[0] = 0;
    alarm_step();
}

// FALSE: wait a moment more, the server may know better than the list we hold.
static BOOL heard(void)
{
    if (!g_hear) {
        g_hear = TRUE;
        g_hear_tries = g_tries;
        g_hear_since = GetTickCount();
        alarm_wake();
    }
    return g_tries != g_hear_tries || GetTickCount() - g_hear_since >= AL_HEAR_MS;
}

// [modules] alarm_wake: the PC is woken for the next time it would ring with nobody at it.
static void rouse(long long at)
{
    LARGE_INTEGER due;
    if (at == g_rouse_at) return;
    g_rouse_at = at;
    if (!g_rouse && at) g_rouse = CreateWaitableTimerW(NULL, FALSE, NULL);
    if (!g_rouse) return;
    if (!at) { CancelWaitableTimer(g_rouse); return; }
    EnterCriticalSection(&g_cs);
    due.QuadPart = (at - g_off - 5000) * 10000LL + 116444736000000000LL;   // 5 s ahead, on this PC's clock
    LeaveCriticalSection(&g_cs);
    SetWaitableTimer(g_rouse, &due, 0, NULL, NULL, TRUE);
}

static VOID CALLBACK alarm_tick(HWND wnd, UINT msg, UINT_PTR id, DWORD time)
{
    (void)wnd; (void)msg; (void)id; (void)time;
    alarm_step();
}

static long long check_step(long long now);

// Everything there is to do now, and the timer for the next look.
void alarm_step(void)
{
    long long now, drift, next = 0, wake = 0;
    DWORD wait = 30000;
    BOOL on = g_cfg.module_alarm != 0;
    int i, k;

    if (!g_inited) return;
    drift = local_utc_ms() - (long long)GetTickCount();
    if (drift - g_drift > 5000 || drift - g_drift < -5000) {   // the clock was set (or the tick count went round): ask for the difference again
        if (g_drift) alarm_wake();
        g_drift = drift;
    }
    if (on != g_was_on) { InterlockedExchange(&g_dirty, 1); if (g_ev) SetEvent(g_ev); }   // the worker saves and sets the Task Scheduler backstop (removed while the module is off)
    if (on && !g_was_on) alarm_wake();   // after g_dirty: the worker's trail has the saved list first, so a time that left it meanwhile gets its `disarmed`
    g_was_on = on;
    now = server_now();

    if (g_ring.on) {   // ended elsewhere, changed, deleted, switched off; or it rang its time
        BOOL there = FALSE;
        long long was = g_ring.at;
        Alarm *a;
        EnterCriticalSection(&g_cs);
        a = find(g_ring.id);
        if (a && g_ring.hard && a->hard && a->live >= g_ring.at) {
            if (a->live > g_ring.at) { g_ring.at = a->live; pass(a->id, a->live); }
            there = TRUE;
        }
        for (i = 0; a && i < a->nf; ++i) if (a->fires[i] == g_ring.at) there = TRUE;
        LeaveCriticalSection(&g_cs);
        if (g_ring.at != was) {   // a hard alarm's next time came with nobody at the first one: the same sound is that one's now
            trace_end(g_ring.id, was, "moved");
            alarm_trace(local_utc_ms(), "awake", g_ring.id, g_ring.at, "late=%d", trace_late(g_ring.at, now));
            seen_done(g_ring.id, g_ring.at);
            g_ring.told = -1;
            g_ring.vol = FALSE;
        }
        if (!on || !there) {
            ring_end();
            trace_end(g_ring.id, g_ring.at, "elsewhere");
        } else if (!g_ring.hard && GetTickCount() - g_ring.since >= (g_ring.timer ? AL_TIMER_MS : AL_RING_MS)) {
            BOOL over;
            answer(g_ring.id, g_ring.at, "auto");
            EnterCriticalSection(&g_cs);
            a = find(g_ring.id);
            over = !a || a->autos == 0;   // apply_done: it rang for the last time
            LeaveCriticalSection(&g_cs);
            ring_end();
            trace_end(g_ring.id, g_ring.at, "auto");
            if (over) missed_card(g_ring.label, g_ring.timer, g_ring.at);
        } else {
            ring_sound();
            ring_card();
            trace_sound();
        }
    }
    while (on) {   // one due time after another
        Alarm a;
        long long at = 0, late;
        BOOL here = FALSE;

        ZeroMemory(&a, sizeof(a));
        next = wake = 0;
        EnterCriticalSection(&g_cs);
        for (i = 0; i < g_n; ++i) {
            if (!at && g_al[i].hard && g_al[i].live && g_al[i].live <= now && !was_passed(g_al[i].id, g_al[i].live)) {
                a = g_al[i]; at = a.live; here = rings_here(&a);
            }
            for (k = 0; k < g_al[i].nf; ++k) {
                long long f = g_al[i].fires[k];
                if (f <= now) {
                    if (!at && !was_passed(g_al[i].id, f)) { a = g_al[i]; at = f; here = rings_here(&a); }
                    continue;
                }
                if (!next || f < next) next = f;
                if (strcmp(g_al[i].dev, "phone") != 0 && (strcmp(g_al[i].dev, "auto") != 0 || alone(&g_al[i])) && (!wake || f < wake)) wake = f;
                break;
            }
        }
        LeaveCriticalSection(&g_cs);
        if (!at) { g_hear = FALSE; break; }
        late = now - at;
        seen_note(a.id, at, now);
        if (!here) seen_phone(a.id, at);
        if (late > AL_STALE_MS && !heard()) { wait = 1000; break; }   // an old list may show a ring as missed that was answered: ask first
        if ((a.hard && late > AL_HARD_LATE_MS) || (!a.hard && late > AL_MISSED_MS)) {   // too late even to say so, but for a hard one
            pass(a.id, at);
            if (a.hard && here && remember_missed(a.id, at)) missed_card(a.label, a.timer, at);
            trace_missed(a.id, at);
            continue;
        }
        if (!here) {
            pass(a.id, at);
            seen_done(a.id, at);
            app_log(L"alarm: left to the phone");
            continue;
        }
        if (g_ring.on) break;   // it waits for this one to end
        if (!a.hard && late > AL_LATE_MS) missed(&a, at);
        else ring_start(&a, at);
    }
    seen_gone(on);
    rouse(on && g_cfg.module_alarm_wake ? wake : 0);
    if (g_ring.on) wait = 1000;
    else if (next && next - now < (long long)wait) wait = next - now < 20 ? 20 : (DWORD)(next - now);
    {
        LONG stale = InterlockedExchange(&g_skip_stale, 0);
        if (stale && !g_ring.on) notice_card(TX(T_AL_ALARM), TX(stale == 3 ? T_AL_PROOF_PHONE : stale == 2 ? T_AL_CHANGE_STALE : T_AL_SKIP_STALE), 10000);
    }
    if (on && !g_ring.on && InterlockedExchange(&g_conf_new, 0)) conf_show(now);
    // A card that holds the queue (its minute, its wait) ends when its hold ends, when another card has taken its place or 닫기
    // closed it, and when its ring is no longer in the list (stopped on the phone or the web page, deleted or edited, all off).
    // The card on show goes too, so a click on it after its hold can never reach a state that is gone.
    if (g_pre_until) {
        DWORD left = g_pre_until - GetTickCount();
        if ((long)left <= 0 || !secretary_pre_card_shown() || ((g_pre_mode == 0 || g_pre_mode == 6 || g_pre_mode == 7) && g_pre_id[0] && !pre_ring_there())) {
            secretary_pre_card_hide();
            g_pre_until = 0;
            g_pre_mode = 0;
            g_pre_id[0] = 0;
        }
    }
    if (on && !g_ring.on) {   // 일어났어요?, ahead of any other card
        long long t = check_step(now);
        if (t && t < (long long)wait) wait = t < 20 ? 20 : (DWORD)t;
    }
    if (on && !g_ring.on) {   // the upcoming notice; one card at a time (a waiting 다시 알림, mode 6, does not hold the queue)
        Alarm a;
        long long at = 0, later = 0;
        DWORD hold = g_pre_until ? g_pre_until - GetTickCount() : 0;
        if (g_pre_until && g_pre_mode != 6) { if (hold < wait) wait = hold + 20; }
        else if (notice_due(now, &a, &at, &later)) {
            pre_show(&a, at, now);
            if (wait > 5000) wait = 5000;   // the next one, if there is, after this card
        } else if (later && later - now < (long long)wait) wait = later - now < 20 ? 20 : (DWORD)(later - now);
    }
    if (g_pre_until && g_pre_mode == 6) {   // the waiting 다시 알림 ends by itself: wake at its end
        DWORD left = g_pre_until - GetTickCount();
        if (left + 20 < wait) wait = left + 20;
    }
    g_tick = SetTimer(NULL, g_tick, wait, alarm_tick);
}

// TRUE: the alarm waits for its awake check.
static BOOL check_ahead(const char *id)
{
    Alarm *a;
    BOOL yes;
    EnterCriticalSection(&g_cs);
    a = find(id);
    yes = a && a->chk > 0;
    LeaveCriticalSection(&g_cs);
    return yes;
}

// 일어났어요? AL_CHECK_ASK_MS before the ring of a 잠결 끄기 방지 alarm that was stopped: on every device, whichever rings it. Once per check.
// Returns how long until the next question (0 = none ahead).
static long long check_step(long long now)
{
    SecretaryCard c;
    Alarm a;
    long long again = 0, later = 0, life;
    WCHAR hm[16], text[200];
    int i, k;
    size_t n;

    ZeroMemory(&a, sizeof(a));
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; ++i) {
        const Alarm *x = &g_al[i];
        long long ask = x->snooze - AL_CHECK_ASK_MS;
        BOOL asked = FALSE, there = FALSE;
        if (x->chk <= 0 || x->snooze <= now) continue;
        for (k = 0; k < x->nf; ++k) if (x->fires[k] == x->snooze) there = TRUE;
        for (n = 0; n < sizeof(g_asked) / sizeof(g_asked[0]); ++n)
            if (g_asked[n].at == x->snooze && strcmp(g_asked[n].id, x->id) == 0) asked = TRUE;
        if (!there || asked) continue;
        if (ask > now) { if (!later || ask - now < later) later = ask - now; continue; }
        if (!again || x->snooze < again) { a = *x; again = x->snooze; }
    }
    LeaveCriticalSection(&g_cs);
    if (!again) return later;
    snprintf(g_asked[g_nasked].id, sizeof(g_asked[0].id), "%s", a.id);
    g_asked[g_nasked].at = again;
    g_nasked = (g_nasked + 1) % (int)(sizeof(g_asked) / sizeof(g_asked[0]));

    life = again - now;
    if (life < 3000) life = 3000;
    clock_text(again, hm, 16);
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_ALARM_PRE;
    c.life_ms = (int)life;
    lstrcpynW(c.when, a.label[0] ? a.label : TX(T_AL_ALARM), 24);
    lstrcpynW(c.title, TX(T_AL_CHECK_TITLE), 128);
    _snwprintf(c.sub, 64, TX(T_AQ_SNZ_PENDING), hm);
    c.sub[63] = 0;
    lstrcpynW(c.button, TX(T_AL_AWAKE), 24);
    lstrcpynW(c.close, TX(T_AL_OPEN), 16);
    snprintf(g_pre_id, sizeof(g_pre_id), "%s", a.id);
    g_pre_at = again;
    g_pre_mode = 7;
    lstrcpynW(g_pre_label, a.label, 128);
    g_pre_until = GetTickCount() + (DWORD)life;
    if (!g_pre_until) g_pre_until = 1;
    _snwprintf(text, 200, L"%ls · %ls", c.sub, c.when);
    text[199] = 0;
    app_log(L"alarm: awake check");
    if (g_guard) { if (g_guard_balloon) g_guard_balloon(c.title, text); g_pre_until = 0; g_pre_mode = 0; return later; }   // the guard has no buttons: the phone or the program answers
    secretary_card_show(&c);
    if (!secretary_note_shown()) tray_balloon(c.title, text);
    return later;
}

// While 다시 알림 waits (its answer is taken and the ring is in the list): the card says when it rings again; 지금 끄기 stops that ring
// (alarm_pre_click mode 6). Not for a timer (as after_stop_card), not in the guard. A hard alarm gets the text only (it never ends itself).
static void snooze_card(const char *id)
{
    SecretaryCard c;
    Alarm *a;
    long long now = server_now(), again = 0, life;
    WCHAR hm[16], label[128];
    int k, hard = 0, chk = 0;

    if (g_guard) return;
    label[0] = 0;
    EnterCriticalSection(&g_cs);
    a = find(id);
    if (a) {
        for (k = 0; k < a->nf; ++k) if (a->snooze > 0 && a->fires[k] == a->snooze) again = a->snooze;   // the snooze is in the list, not a left-over
        hard = a->hard;
        chk = a->chk;
        lstrcpynW(label, a->label[0] ? a->label : TX(T_AL_ALARM), 128);
    }
    LeaveCriticalSection(&g_cs);
    if (!a || again <= now) return;
    life = again - now;
    if (life > 3600000LL) life = 3600000LL;
    if (life < 3000) life = 3000;
    clock_text(again, hm, 16);
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_ALARM_PRE;
    c.life_ms = (int)life;
    lstrcpynW(c.when, label, 24);
    _snwprintf(c.title, 128, TX(T_AQ_SNZ_PENDING), hm);
    c.title[127] = 0;
    if (!hard) lstrcpynW(c.button, TX(T_AL_SKIP), 24);
    if (chk > 0) {   // 잠결 끄기 방지: the awake check comes first
        WCHAR ask[16];
        clock_text(again - AL_CHECK_ASK_MS, ask, 16);
        _snwprintf(c.sub, 64, TX(T_AL_CHECK_SOON), ask);
        c.sub[63] = 0;
    }
    snprintf(g_pre_id, sizeof(g_pre_id), "%s", id);
    g_pre_at = again;
    g_pre_mode = 6;
    g_pre_until = GetTickCount() + (DWORD)life;
    if (!g_pre_until) g_pre_until = 1;
    secretary_card_show(&c);
    if (!secretary_note_shown()) tray_balloon(c.title, c.when);
    app_log(L"alarm: snoozed, card");
}

// After 끄기 (the user's, not a timeout or a snooze): the card says what rings next; with other alarms still ringing today its button
// turns them all off (mode 5, alarm_pre_click 0 = the call of 오늘 끄기). Not in the guard (it has no cards), not for a timer.
static void after_stop_card(const char *stopped)
{
    SecretaryCard c;
    long long now = server_now(), mid = next_midnight(), next = 0, n;
    WCHAR day[24], hm[16], text[96], sub[64];
    int k, rest = 0;
    BOOL off;

    if (g_guard) return;
    EnterCriticalSection(&g_cs);
    off = g_today_off > now;
    for (k = 0; k < g_n; ++k) {
        Alarm *a = &g_al[k];
        if (a->timer) continue;
        n = next_regular(a, now);
        if (n > 0 && (next == 0 || n < next)) next = n;
        if (n > 0 && n < mid && !off && strcmp(a->id, stopped) != 0 && !(a->guard && n - now <= AL_PROOF_LOCK_MS)) ++rest;
    }
    LeaveCriticalSection(&g_cs);
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_ALARM_PRE;
    c.life_ms = 12000;
    if (next) {
        day_text(next, day, 24);
        clock_text(next, hm, 16);
        _snwprintf(text, 96, TX(T_AQ_NEXT_IS), day, hm);
        text[95] = 0;
        lstrcpynW(c.title, text, 128);   // the title has the time: no when line
    } else lstrcpynW(c.title, TX(T_AQ_HEAD_NONE), 128);
    // one button, short: 끄기 turns off the rest of today; the line under the title says how many
    if (rest > 0 && !off) {
        lstrcpynW(c.button, TX(T_AL_SKIP), 24);   // 지금 끄기: turns off the rest of today
        _snwprintf(sub, 64, TX(T_AQ_REST_OFF), rest);
        sub[63] = 0;
        lstrcpynW(c.sub, sub, 64);
    }
    g_pre_id[0] = 0;
    g_pre_mode = 5;
    g_pre_until = GetTickCount() + 12000;
    if (!g_pre_until) g_pre_until = 1;
    secretary_card_show(&c);
    if (!secretary_note_shown()) tray_balloon(c.title, c.when);
    app_log(L"alarm: after stop");
}

// One answer of the ring: which 0 끄기, 1 다시 알림 (`mins` the length picked, 0 = the alarm's own), 2 끄기 after the sums.
static void ring_answer(int which, int mins)
{
    char id[16];
    BOOL timer;
    if (mins < 1 || mins > 60) mins = 0;
    if (!g_ring.on) { alarm_ring_hide(); return; }
    if (g_ring.hard == 2 && which != 2) return;   // only the sums end it (a balloon click is no 끄기: the server would refuse it)
    snprintf(id, sizeof(id), "%s", g_ring.id);
    timer = g_ring.timer;
    answer_mn(g_ring.id, g_ring.at, which == 1 ? "snooze" : "stop", which == 2, which == 1 ? mins : 0);
    ring_end();
    trace_end(id, g_ring.at, which == 1 ? "snooze" : "stop");
    if (which == 1 || check_ahead(id)) { if (!timer) snooze_card(id); }   // it rings again: the card says when
    else if (!timer) after_stop_card(id);
    alarm_step();
}

// The card's 끄기 (0) or 다시 알림 (1); the tray balloon's click (0).
void alarm_card_click(int which) { ring_answer(which, 0); }
void alarm_card_snooze(int mins) { ring_answer(1, mins); }   // the ring window's chips: 5, 10, 15 or 30 minutes

// ---------------------------------------------------------------------------

BOOL alarm_can_open(void) { return g_inited && g_cfg.module_alarm && aimon_signed_in(); }

// UI thread: a 잠결 끄기 방지 alarm rings, waits or comes within 8 h, so the 알람 module stays on (the server refuses it too).
BOOL alarm_proof_locked(void)
{
    long long now;
    BOOL locked = FALSE;
    int i;
    if (!g_inited) return FALSE;
    now = server_now();
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; ++i) if (proof_locked(&g_al[i], now)) locked = TRUE;
    LeaveCriticalSection(&g_cs);
    return locked;
}

void alarm_wake(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
    clock_wake();   // the PC's 알람 window (aimon_clock.c), when open, reads the list again too
}

static void core_start(void)
{
    if (g_owner_open) alarm_owner_clear_request(&g_owner);   // a request left from before is no request: the program asks again every 250 ms
    InitializeCriticalSection(&g_cs);
    g_stop = 0;
    g_n = g_njobs = g_nmissed = 0;
    g_acct[0] = 0;
    g_drift = 0;
    g_misses = 0;
    g_hear = g_was_on = FALSE;
    g_narmed_told = 0;
    ZeroMemory(g_seen, sizeof(g_seen));
    alarms_load();
    g_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_inited = TRUE;
    if (g_ev) g_thread = CreateThread(NULL, 0, alarm_worker, NULL, 0, NULL);
    alarm_step();
}

// UI thread, every 250 ms while the guard still holds the alarms: ask it to leave, take them once it did.
static VOID CALLBACK own_retry(HWND wnd, UINT msg, UINT_PTR id, DWORD time)
{
    int r;
    (void)wnd; (void)msg; (void)id; (void)time;
    if (g_inited) return;
    r = alarm_owner_try(&g_owner);
    if (r == 0) { alarm_owner_request(&g_owner); return; }
    if (g_own_tick) { KillTimer(NULL, g_own_tick); g_own_tick = 0; }
    g_own_wait = FALSE;
    app_log(L"alarm: the alarms are ours%ls", r < 0 ? L" (the ownership could not be checked)" : L"");
    core_start();
}

// The alarm worker starts once this process owns the alarms. The first look is at once and never waits; a guard that holds them is
// asked to leave (it does within a second) and the retry runs on the timer, so the program never stands still for it.
void alarm_start(void)
{
    int r;
    tone_init();
    if (g_inited || g_own_wait) return;
    if (!g_owner_open) {
        g_owner_open = alarm_owner_open(&g_owner, OWNER_MUTEX, OWNER_REQUEST);
        if (!g_owner_open) app_log(L"alarm: the ownership names could not be opened");
    }
    r = g_owner_open ? alarm_owner_try(&g_owner) : -1;
    if (r == 0) {
        if (g_guard) return;   // another guard or the program has them: the guard's own loop asks again, or leaves
        alarm_owner_request(&g_owner);
        g_own_wait = TRUE;
        g_own_tick = SetTimer(NULL, 0, 250, own_retry);
        app_log(L"alarm: the guard holds the alarms; asked it to hand them over");
        return;
    }
    if (r < 0 && g_guard) return;   // a guard that cannot tell who rings would ring twice
    core_start();
}

void alarm_guard_mode(void) { g_guard = TRUE; alarm_trace_guard(); }
void alarm_guard_set_balloon(void (*fn)(const WCHAR *title, const WCHAR *text)) { g_guard_balloon = fn; }

// The next time anything rings on this PC, as the guard's tray icon says it.
BOOL alarm_next_text(WCHAR *out, int cch)
{
    long long best = 0, now = server_now();
    SYSTEMTIME st, today;
    FILETIME ft, lft;
    ULARGE_INTEGER u;
    int i, k;
    out[0] = 0;
    if (!g_inited) return FALSE;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; ++i) {
        if (strcmp(g_al[i].dev, "phone") == 0) continue;
        for (k = 0; k < g_al[i].nf; ++k)
            if (g_al[i].fires[k] > now) { if (!best || g_al[i].fires[k] < best) best = g_al[i].fires[k]; break; }
    }
    u.QuadPart = (unsigned long long)best * 10000ULL + 116444736000000000ULL;
    LeaveCriticalSection(&g_cs);
    if (!best) return FALSE;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    GetLocalTime(&today);
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &st)) return FALSE;
    if (st.wYear == today.wYear && st.wMonth == today.wMonth && st.wDay == today.wDay) _snwprintf(out, (size_t)cch, L"%02d:%02d", (int)st.wHour, (int)st.wMinute);
    else _snwprintf(out, (size_t)cch, L"%d/%d %02d:%02d", (int)st.wMonth, (int)st.wDay, (int)st.wHour, (int)st.wMinute);
    out[cch - 1] = 0;
    return TRUE;
}
void alarm_session_ending(void) { g_ending = TRUE; }
BOOL alarm_guard_started(void) { return g_inited; }

// The program asked for the alarms (the event is set) and is really there; false for the leftover of one that has gone (aimon_alarm_owner.h).
BOOL alarm_guard_asked(void)
{
    HANDLE m;
    if (!g_owner_open || !alarm_owner_requested(&g_owner)) return FALSE;
    m = OpenMutexW(SYNCHRONIZE, FALSE, INSTANCE_MUTEX);
    if (!m) return FALSE;
    CloseHandle(m);
    return TRUE;
}

// A guard has nothing to ring: the module is off or nobody is signed in. Only once the list was asked for. A guard stays while the
// module is on, so an alarm made later on the phone still rings.
BOOL alarm_guard_idle(void)
{
    BOOL idle;
    if (!g_inited) return TRUE;
    if (!g_cfg.module_alarm) return TRUE;
    if (g_ring.on || (g_tries < 1 && g_misses < 3)) return FALSE;   // nothing asked yet, and the identity not yet found missing
    EnterCriticalSection(&g_cs);
    idle = !g_acct[0];
    LeaveCriticalSection(&g_cs);
    return idle;
}

// At quit: the guard is started on a thread of its own (never CreateProcess on the UI thread: Windows may look at the file first) and
// the program waits a moment for that call, not for the guard. The guard waits for the mutex, which is let go right after.
static DWORD WINAPI launch_guard(LPVOID param)
{
    WCHAR exe[MAX_PATH * 2], cmd[MAX_PATH * 2 + 40];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    (void)param;
    if (!alarm_exe_path(exe, MAX_PATH * 2)) return 1;
    _snwprintf(cmd, MAX_PATH * 2 + 39, L"\"%ls\" " GUARD_ARG L" --handoff", exe);
    cmd[MAX_PATH * 2 + 38] = 0;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_BREAKAWAY_FROM_JOB | CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &pi) ||
        CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 0;
    }
    return 2;
}

void alarm_stop_begin(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_stop, 1);
    if (g_ev) SetEvent(g_ev);
}

int alarm_stop(DWORD until)
{
    HANDLE *threads[1] = { &g_thread };
    static const WCHAR *const names[1] = { L"alarm" };
    BOOL hand_over = FALSE, was_ringing = g_ring.on;   // a ring that is going when the program quits goes on in the guard
    int stuck;

    if (g_own_tick) { KillTimer(NULL, g_own_tick); g_own_tick = 0; }
    g_own_wait = FALSE;
    if (!g_inited) {
        if (g_owner_open) { alarm_owner_close(&g_owner); g_owner_open = FALSE; }
        return 0;
    }
    alarm_stop_begin();
    if (g_tick) { KillTimer(NULL, g_tick); g_tick = 0; }
    ring_end();
    if (was_ringing) trace_end(g_ring.id, g_ring.at, "quit");
    if (g_rouse) { CancelWaitableTimer(g_rouse); CloseHandle(g_rouse); g_rouse = NULL; g_rouse_at = 0; }
    g_inited = FALSE;
    stuck = join_threads(threads, names, 1, until, L"alarm");
    if (!stuck) alarms_save();
    if (!g_guard && !g_ending) {   // the guard rings on for the program that quits (not for a guard's own quit, not at sign-out); also when the worker did not join: it waits 15 s for the mutex
        BOOL need;
        EnterCriticalSection(&g_cs);
        need = work_pending(was_ringing);
        LeaveCriticalSection(&g_cs);
        if (need) {
            g_launch = CreateThread(NULL, 0, launch_guard, NULL, 0, NULL);
            hand_over = g_launch != NULL;
        }
    }
    if (!stuck) {
        free(g_raw);
        g_raw = NULL;
        if (g_ev) { CloseHandle(g_ev); g_ev = NULL; }
        DeleteCriticalSection(&g_cs);
    }
    if (hand_over) {
        if (WaitForSingleObject(g_launch, 2500) != WAIT_OBJECT_0) app_log(L"alarm: the guard was still being started at quit");
        CloseHandle(g_launch);
        g_launch = NULL;
    }
    // Only now: the saved list is what the guard reads once it has the mutex. A worker that did not join keeps the mutex (this process
    // ends and Windows lets go of it: the guard takes it over abandoned, from the list as last saved).
    if (!stuck && g_owner_open) { alarm_owner_close(&g_owner); g_owner_open = FALSE; }
    alarm_trace_flush(500);   // last, and bounded: the guard already has the alarms
    return stuck;
}
