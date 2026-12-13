// tailmon_presence.c - the pet on one device at a time across this account's
// PCs and the Android phone (the Aimon app). The Aimon server (docs/SERVER.md;
// until 2026-11-30 the owner's z server) keeps the account's presence document:
//   {ver:1, owner:"pc:<12 hex>"|"android:<12 hex>"|null, kind, name, seq, at,
//    lease (server ms), reason, lastPc, lastAndroid, state, now}
// and answers claim / send / renew / presence with it; `wait` long-polls the
// account's changes (presence, and the 바로가기 document `slots`, which wakes
// zsync.c).
//
// Active when this PC is signed in with Google (aimon_net.c) and the secretary is
// enabled; otherwise she is not shown at all. Then this PC claims her when it is not
// the owner and the user comes back (first input after >= 5 min idle, session
// unlock, resume), or on start with no owner, or on 소환 (tray, bubble, web).
//
// Never on two screens (Kim 2026-11-30, docs/SERVER.md "Presence"). Fail closed:
// she shows only while this PC owns her, the presence says `clear` (the device that
// showed her before hid and released her, or its lease ran out) and a reply
// confirmed the lease less than lease - 30 s ago, counted from when that request was
// sent. The holder renews every 30 s (lease 90 s), so an offline holder hides by
// itself before the server lets anyone else show her. Losing her fades her out in place
// (secretary_presence_leave); once she is off screen this PC releases
// her (`release`) so the next holder may show her.
//
// The web page (server/web.html) mirrors the tray menu: this PC publishes it as the
// document m-<device> when it changes (and every 10 minutes), and a web command
// arrives as c-<device> through the long poll and runs as tray_remote_command.
//
// The relay (web/relay.py, docs/SERVER.md "Relay", 2026-12-03): a fast lane beside this server. Every call here takes
// 1.2-1.7 s from Korea, and a summon chains about three of them, so the devices also tell each other what they do
// through the relay, on the same host as the web page: `summon` (someone asked for her at device `to`), `gone` (the
// holder has just hidden her) and `cancel`. The holder walks off at once on a `summon`, the target shows her at once on
// the holder's `gone`, and this server's answers only confirm. This server stays the authority: the relay never makes a
// device show her without a `gone` from the device it knew as her holder (or a presence that said nobody has her), and
// a device that hid for a summon shows her again only through its own renew after TP_HOLD_MS. No secret yet, relay
// down, an old build on the other side: everything works as before, through this server alone.
//
// Threads: a command worker (claims, renews, sends, gets) with a small queue, a
// `wait` long-poll thread (aborted at shutdown by closing its WinINet handles), a relay `wait` thread and a relay send
// thread (each with its own kept-alive connection) and an input poll thread (GetLastInputInfo once a second). HTTP never
// runs on the UI thread; results come back as WM_APP_TAILMON_DONE and every secretary_presence_*
// call happens there. Every error degrades to hiding her (fail closed).
#include "common.h"
#include "aimon_text.h"
#include "version.h"

#include <wininet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>


#define TP_KEY_MAX     512
#define TP_STATE_MAX   4096
#define TP_OWNER_MAX   80
#define TP_NAME_MAX    64
#define TP_EP_MAX      80
#define TP_MAX_BODY    (1 << 20)

#define TP_CMD_TIMEOUT  20000
#define TP_WAIT_MS      25000      // `wait`'s longest wait (server WAIT_MAX)
#define TP_WAIT_TIMEOUT 35000      // HTTP timeout for a `wait` call
#define TP_TICK_MS      1000       // GetLastInputInfo poll
#define TP_RENEW_MS     30000      // holder renews her lease (90 s on the server) this often
#define TP_LEASE_MARGIN 30000      // shown only until lease - this, from the request's send time
#define TP_RENEW_SOON_MS 20000     // less confirmed time than this left: renew now, not at the next 30 s
#define TP_RENEW_RETRY_MS 5000     // a failed renew is tried again this soon (one lost renew used to walk her off)
#define TP_GET_MS       300000     // presence this often as well
#define TP_PENDING_GET_MS 5000     // owner but not clear yet: read again this often
#define TP_IDLE_CLAIM_MS (5 * 60 * 1000) // first input after this idle claims
#define TP_RETRY_MS     15000      // `wait` retry after an error (offline), from the fourth error in a row
#define TP_RETRY_FIRST_MS 2000     // the first retry; doubled to 4 and 8 s, then TP_RETRY_MS
#define TP_MENU_CHECK_MS 3000      // the tray menu is compared this often
#define TP_MENU_BEAT_MS (10 * 60 * 1000) // and published at least this often (the web's "seen")
#define TP_FORM_MS      (5 * 60 * 1000)  // re-read the active form this often (an egg hatches or a baby evolves as exp grows)
#define TP_QUEUE        16
#define TP_RELAY_WAIT_MS   25000   // the relay's longest wait
#define TP_RELAY_HTTP_MS   35000   // HTTP timeout of a relay `wait`
#define TP_RELAY_SEND_MS   6000    // HTTP timeout of a relay send
#define TP_RELAY_MAX_AGE   30000   // a relay message older than this (by the relay's clock) is ignored
#define TP_RELAY_WARM_MS   50000   // the send connection is kept warm this often (the relay closes an idle one after 5 min)
#define TP_RELAY_Q         8
#define TP_HOLD_MS         15000   // hidden for a relay `summon`: shown again only through a renew after this long
#define TP_RELAY_SEEN      32
#define TP_RELAY_MAX_MSG   512     // UTF-8 bytes of one relay message (web/relay.py MAX_MSG)


enum { TP_CMD_CLAIM = 1, TP_CMD_RENEW, TP_CMD_SEND, TP_CMD_GET, TP_CMD_SUMMON, TP_CMD_RELEASE, TP_CMD_PUT, TP_CMD_PARK,
       TP_CMD_PARCEL,     // TP_CMD_PARCEL: parcelReady (reason = the parcel id), the answer of `send` plus `delivery`
       TP_CMD_DISMISS };  // 소환 해제: she is nobody's and `away` until a 소환 (tailmon_presence_dismiss)
enum { TP_RES_GET = 1, TP_RES_CLAIM, TP_RES_RENEW, TP_RES_SEND, TP_RES_TICK, TP_RES_SLOTS, TP_RES_SUMMON,
       TP_RES_RELEASE, TP_RES_PUT, TP_RES_COMMAND, TP_RES_FORM, TP_RES_PARK, TP_RES_RELAY, TP_RES_PARCEL, TP_RES_DISMISS, TP_RES_NET };
enum { TP_RM_SUMMON = 1, TP_RM_GONE, TP_RM_CANCEL, TP_RM_UPDATE, TP_RM_APP };   // TP_RM_UPDATE: the relay's release watcher (no sender, no nonce); TP_RM_APP: a type of aimon_handoff.c (clip, notif, find ...), raw in TpResult
#define TP_APP_MAX 508   // bytes of an app message m (the relay's limit is 512)
// TP_RES_TICK carries no document; the UI thread answers it with `presence`.
// TP_RES_SLOTS: the account's 바로가기 changed on the server; zsync_kick.
// TP_RES_PUT: the menu document was stored (or not); TP_RES_COMMAND: a web command (item).
// TP_RES_FORM: the active form should be re-read from whoami (an exp or presence change may hatch or evolve it).

typedef struct {
    int  kind;
    BOOL ok;
    char why[192];
    BOOL has_owner;
    char owner[TP_OWNER_MAX];
    long long seq, lease, nowms, own_at;
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
    long long exp;          // -1: the answer had none
    BOOL has_from;          // the device that showed her before the owner (it must release her first)
    char from[TP_OWNER_MAX];
    BOOL released, clear, parked;
    BOOL away;              // 소환 해제 (the document's `away`): nobody's, and no device takes her by itself
    DWORD sent;             // GetTickCount when the request went out (the lease counts from there)
    int item;               // TP_RES_COMMAND
    int rt;                 // TP_RES_RELAY: TP_RM_*; seq = the presence seq the sender knew
    BOOL rparked;
    char rby[TP_OWNER_MAX], rto[TP_OWNER_MAX], rk[40], rre[40];   // sender, target, nonce, the summon's nonce a gone / cancel answers
    int bag;                // the document's `bag`: the files in her bag (aimon_parcel.c parcel_bag)
    char parcel[24];        // the document's `parcel`: the file the pet was handed over with ("" = none)
    long long shown;        // the lit time the command carried (a failed renew gives it back: shown_keep)
    char delivery[12];      // parcelReady's answer: moved, offline or kept
    char raw[640];          // TP_RM_APP: the relay message object (UTF-8 JSON) for aimon_handoff.c
    BOOL plast;             // TP_RES_PARCEL: the answer for the last file of a batch (it ends the delivery)
    BOOL answered;          // the server answered (a refusal included); FALSE: the request or its answer was lost
} TpResult;

typedef struct {
    int  kind;
    char reason[40];        // claim reason, or put: the document path (m-pc-<12 hex> is 17)
    long long seq;
    long long shown;        // renew / send: ms she was on a lit screen since the last report
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
    char *text;             // TP_CMD_PUT: malloc'd JSON value, freed by the worker
    BOOL carry, plast;      // TP_CMD_PARCEL: she goes with it (this PC holds her), the last file of the batch
} TpCmd;

typedef struct { HINTERNET net, con, req; } TpHandles;

static char       g_me[TP_OWNER_MAX];      // this PC's device id on the Aimon server ("pc:<12 hex>")

static char       g_key[TP_KEY_MAX];       // UI thread's copy, wiped on stop
static BOOL       g_key_present;
static BOOL       g_active;                // signed in with Google + secretary on
static volatile LONG g_net_down;
static volatile LONG g_net_failures;
static DWORD      g_net_down_at;
static BOOL       g_inited;
static BOOL       g_alarm_only;             // guard process: alarm transport without presence workers

static BOOL       g_owner;                 // this PC holds her (last reply)
static BOOL       g_clear;                 // ... and the last holder let her go
static long long  g_own_at;
static BOOL       g_valid;                 // a reply confirmed the lease ...
static DWORD      g_valid_until;           // ... until this tick (lease - margin from the request's send time)
static BOOL       g_lease_hidden;          // this PC hid at its lease deadline while still the last known owner
static BOOL       g_parked;                // this PC parked her (sleep, lock, display off): hidden, no renews
static BOOL       g_release_due;           // the presence names this PC as `from`, not released yet
static char      *g_menu_last;             // the menu JSON last stored on the server (UI thread)
static DWORD      g_menu_check, g_menu_at; // ticks: last comparison, last store
static BOOL       g_menu_pending;          // a store is under way
static BOOL       g_has_owner;             // the last doc named an owner at all
static BOOL       g_got_reply;             // a successful reply was applied
static BOOL       g_boot_pending = TRUE;   // first reply: claim if owner is null
static BOOL       g_other_known;           // the last doc named another device as owner
static DWORD      g_other_expire;          // tick when that device's lease runs out
static long long  g_seq;                   // last doc seq (for renew)

static DWORD      g_last_ok;               // tick of the last successful reply
static DWORD      g_last_get;              // tick of the last tailmonGet
// The widget's summoning feedback (aimon_widget.c): a tap starts it, her showing here ends it; a failure or no arrival
// within TP_SUMMON_MS leaves a short reason for TP_SUMMON_FAIL_MS.
#define TP_SUMMON_MS      15000
#define TP_SUMMON_FAIL_MS 2600
#define TP_SUMMON_POLL_MS 1000
static DWORD      g_sum_at;                // tick of the summon in progress, 0 = none
static DWORD      g_sum_fail_at;           // tick of the failure being shown, 0 = none
static WCHAR      g_sum_msg[40];
static DWORD      g_last_renew;            // tick of the last tailmonRenew
static BOOL       g_renew_busy;            // a renew is queued or in flight (one at a time)
static BOOL       g_get_pending;           // a tailmonGet is already queued
static DWORD      g_last_cfg_check;        // tick of the last key check on the timer
static DWORD      g_last_form;             // tick of the last active-form read (whoami; hatch and evolve move it)
static int        g_form_exp = -1;         // the exp the last form read saw: a change may hatch or evolve the pet
static DWORD      g_shown_tick;            // tick of the last on-screen count
static long long  g_shown_ms;              // ms on a lit screen not yet reported (exp)
static int        g_exp = -1;              // the pet's exp, last answer (-1 = not known)

// The fastest switch (Kim 2026-12-03: "i need the fastest switch between pc and mobile"): she follows the device in
// use. A device whose screen goes dark parks her and keeps her drawn ("remains there as if it were there even when
// screen is off"); another device in use takes a parked or free Aimon on its first input and shows her at once when
// its long poll is fresh, before the claim's answer (that answer only confirms or sends her back).
#define TP_FRESH_MS     35000      // a long poll that answered this recently knows the presence (it waits up to 25 s)
#define TP_PENDING_MS   10000      // shown ahead of a claim's answer: hidden again if none confirms her by then
#define TP_TOUCH_GAP_MS 3000       // input claims a free Aimon at most this often
static volatile LONG g_wait_ok;            // tick of the last successful `wait` answer (wait thread)
static volatile LONG g_takeable;           // the last doc: she is parked here, parked or lapsed elsewhere, or nobody's
static DWORD      g_pending_until;         // shown ahead of a claim until this tick
static long long  g_doc_now = 0;           // server time of the last applied doc: an older answer arriving late is dropped
static char       g_doc_state[TP_STATE_MAX + 1]; // the last doc's state (an arrival ahead of the claim continues from it)
static BOOL       g_doc_has_state;

// The relay (see the top). All UI thread unless noted.
static char       g_known_dev[TP_OWNER_MAX];   // the last doc: the device that may still show her (its owner, or `from` when it is this PC)
static BOOL       g_known_free;            // ... and the last doc said nobody shows her (nobody's, parked, or a lapsed lease)
static BOOL       g_prov;                  // shown on a relay `gone` ahead of the server: until a doc confirms her or g_pending_until
static long long  g_prov_base;             // the presence seq she was shown on: a long-poll doc that is not newer is stale
static char       g_prov_from[TP_OWNER_MAX]; // the device whose `gone` showed her
static DWORD      g_hold_until;            // hidden for a relay `summon` until this tick (0 = none): no arrival from a renew meanwhile
static BOOL       g_dismissing;            // a 소환 해제 is queued or on its way: no arrival until its answer (or failure)
static DWORD      g_dismiss_at;            // when it was asked for (hold_active gives up after a minute)
static BOOL       g_dismiss_check;         // it got no answer: the next presence answer says whether it went through
static char       g_took_from[TP_OWNER_MAX]; // the device this PC last took her from (the document's `from` when it became her owner)
static long long  g_took_seq;              // ... and the seq it took her at
static BOOL       g_hold_keep;             // that hold was set while hidden with a wake in flight: an answer at or below g_hold_seq (the
static long long  g_hold_seq;              // parked phone's own document, delayed) does not serve it, only authority that moved (a higher seq)
static char       g_hold_to[TP_OWNER_MAX]; // ... for this device
static char       g_seen[TP_RELAY_SEEN][TP_OWNER_MAX + 41]; // relay messages already accepted (sender/nonce), a ring
static int        g_seen_n;
static char       g_sum_k[40];             // the nonce of this PC's last relay summon (a `gone` and a `cancel` answer it)
static char       g_cancelled[4][40];      // summons of this PC that failed: a `gone` that answers one arrived too late and is ignored
static int        g_cancelled_n;
static char       g_hold_re[40];           // the summon this PC is hidden for
static char       g_relay[65];             // the account's relay channel (the bearer secret), guarded by g_key_cs; "" = not known

// Worker wake-ups and the shared key (written by the UI thread only).
static CRITICAL_SECTION g_key_cs;
static BOOL       g_shared_active;
static char       g_shared_key[TP_KEY_MAX];
static char       g_shared_cmd[TP_OWNER_MAX + 4];   // "c-pc-<12 hex>": this PC's web command document

static CRITICAL_SECTION g_cmd_cs;
static TpCmd      g_queue[TP_QUEUE];
static int        g_qhead, g_qtail, g_qcount;
static HANDLE     g_cmd_ev;                // auto-reset: a command is queued
static HANDLE     g_stop_ev;               // manual-reset: shutting down
static volatile LONG g_stopping;

static HANDLE     g_cmd_thread, g_wait_thread, g_poll_thread, g_rwait_thread, g_rsend_thread, g_ag_thread, g_link_thread;

// The relay's send queue: ready JSON bodies (they hold the secret: wiped after use).
static CRITICAL_SECTION g_rq_cs;
static char      *g_rq[TP_RELAY_Q];
static int        g_rqhead, g_rqtail, g_rqcount;
static HANDLE     g_rs_ev;                 // auto-reset: a relay message is queued

// WinINet handles that a shutdown may close from another thread to abort.
static CRITICAL_SECTION g_h_cs;
static BOOL       g_h_stop;
static TpHandles  g_ch, g_wh;
static TpHandles  g_rwh, g_rsh, g_rzh;     // relay wait connection, relay send connection, the relay thread's whoami
static TpHandles  g_azh;                   // the agenda worker's connection (일정 알림, 날씨 기분)
static TpHandles  g_czh;                   // the calendar worker's connection to the agenda service (구글 연결, tailmon_agenda_call)
#define TP_PARCEL_SLOTS 8   // 0-2 aimon_parcel.c's workers, 3 aimon_handoff.c's phone state, 4 aimon_notes.c's worker, 5 aimon_alarm.c's, 6 aimon_cal.c's, 7 aimon_clock.c's
static TpHandles  g_pzh[TP_PARCEL_SLOTS];  // tailmon_call's workers (parcels: devices, upload, inbox; handoff; notes; alarms), one connection each
static BOOL       g_pc_carry, g_pc_last;   // UI thread: what the next TP_CMD_PARCEL carries (tailmon_parcel_ready)

static void wipe(void *p, size_t n)
{
    volatile char *v = (volatile char *)p;
    while (n--) *v++ = 0;
}

// ---------------------------------------------------------------------------
// A growing UTF-8 buffer and a small JSON reader / writer (as in zsync.c)

typedef AimonBuf Buf;   // common.h: the same growing buffer (aimon_parcel.c reads answers with tailmon_jstr)

static void buf_add(Buf *b, const char *s, size_t n)
{
    if (b->failed) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        char *p;
        while (cap < b->len + n + 1) cap *= 2;
        p = (char *)realloc(b->p, cap);
        if (!p) { b->failed = TRUE; return; }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }

static void buf_json(Buf *b, const char *s)
{
    char esc[8];
    buf_add(b, "\"", 1);
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { esc[0] = '\\'; esc[1] = (char)c; buf_add(b, esc, 2); }
        else if (c < 0x20) { snprintf(esc, sizeof(esc), "\\u%04x", c); buf_str(b, esc); }
        else buf_add(b, s, 1);
    }
    buf_add(b, "\"", 1);
}

static void buf_num(Buf *b, long long v)
{
    char num[24], *d = num + sizeof(num) - 1;
    unsigned long long u;
    if (v < 0) { buf_add(b, "-", 1); u = (unsigned long long)(-(v + 1)) + 1ULL; }
    else u = (unsigned long long)v;
    *d = 0;
    do { *--d = (char)('0' + (int)(u % 10)); u /= 10; } while (u && d > num);
    buf_str(b, d);
}

static const char *jws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

static int hex4(const char *p)
{
    int v = 0, i;
    for (i = 0; i < 4; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

static void put_utf8(Buf *b, unsigned cp)
{
    char u[4];
    if (cp < 0x80) { u[0] = (char)cp; buf_add(b, u, 1); }
    else if (cp < 0x800) { u[0] = (char)(0xC0 | cp >> 6); u[1] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 2); }
    else if (cp < 0x10000) {
        u[0] = (char)(0xE0 | cp >> 12); u[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        u[2] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 3);
    } else {
        u[0] = (char)(0xF0 | cp >> 18); u[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        u[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); u[3] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 4);
    }
}

static const char *jstr(const char *p, Buf *out)
{
    out->len = 0;
    buf_add(out, "", 0);
    if (!p || *p != '"') return NULL;
    for (++p; *p && *p != '"'; ++p) {
        if (*p != '\\') { buf_add(out, p, 1); continue; }
        switch (*++p) {
        case '"': case '\\': case '/': buf_add(out, p, 1); break;
        case 'b': buf_add(out, "\b", 1); break;
        case 'f': buf_add(out, "\f", 1); break;
        case 'n': buf_add(out, "\n", 1); break;
        case 'r': buf_add(out, "\r", 1); break;
        case 't': buf_add(out, "\t", 1); break;
        case 'u': {
            int hi = hex4(p + 1), lo;
            if (hi < 0) return NULL;
            p += 4;
            if (hi >= 0xD800 && hi < 0xDC00 && p[1] == '\\' && p[2] == 'u' &&
                (lo = hex4(p + 3)) >= 0xDC00 && lo < 0xE000) {
                put_utf8(out, 0x10000 + ((unsigned)(hi - 0xD800) << 10) + (unsigned)(lo - 0xDC00));
                p += 6;
            } else {
                put_utf8(out, (unsigned)hi);
            }
            break;
        }
        default: return NULL;
        }
    }
    return *p == '"' && !out->failed ? p + 1 : NULL;
}

static const char *jskip(const char *p)
{
    int depth = 0;
    Buf tmp = {0};
    p = jws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') { p = jstr(p, &tmp); free(tmp.p); return p; }
    if (*p != '{' && *p != '[') {
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n' && *p != '\t') ++p;
        return p;
    }
    while (*p) {
        if (*p == '"') { p = jstr(p, &tmp); if (!p) break; continue; }
        if (*p == '{' || *p == '[') ++depth;
        else if ((*p == '}' || *p == ']') && --depth == 0) { free(tmp.p); return p + 1; }
        ++p;
    }
    free(tmp.p);
    return NULL;
}

static const char *jfind(const char *p, const char *key)
{
    Buf k = {0};
    p = jws(p);
    if (!p || *p != '{') return NULL;
    for (p = jws(p + 1); p && *p && *p != '}';) {
        p = jws(jstr(p, &k));
        if (!p || *p != ':') break;
        p = jws(p + 1);
        if (k.p && strcmp(k.p, key) == 0) { free(k.p); return p; }
        p = jws(jskip(p));
        if (p && *p == ',') p = jws(p + 1);
        else break;
    }
    free(k.p);
    return NULL;
}

static long long parse_ll(const char *p)
{
    long long v = 0;
    int neg = 0;
    if (!p) return 0;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '-') { neg = 1; ++p; }
    else if (*p == '+') ++p;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); ++p; }
    return neg ? -v : v;
}

static void parse_doc(const char *v, TpResult *r)
{
    Buf tmp = {0};
    const char *p;

    r->ok = FALSE;
    r->has_owner = FALSE;
    r->has_state = FALSE;
    r->parcel[0] = r->delivery[0] = 0;
    if (!v) return;
    if (strncmp(v, "null", 4) == 0) { r->ok = TRUE; return; }
    if (*v != '{') return;
    p = jfind(v, "owner");
    if (p) {
        if (strncmp(p, "null", 4) == 0) r->has_owner = FALSE;
        else if (jstr(p, &tmp)) {
            snprintf(r->owner, sizeof(r->owner), "%s", tmp.p);
            r->has_owner = r->owner[0] != 0;
        }
    }
    p = jfind(v, "from");
    r->has_from = FALSE;
    if (p && *p == '"' && jstr(p, &tmp) && tmp.p && tmp.p[0]) {
        snprintf(r->from, sizeof(r->from), "%s", tmp.p);
        r->has_from = TRUE;
    }
    p = jfind(v, "released");
    r->released = p && strncmp(p, "true", 4) == 0;
    p = jfind(v, "clear");
    r->clear = p && strncmp(p, "true", 4) == 0;
    p = jfind(v, "parked");
    r->parked = p && strncmp(p, "true", 4) == 0;
    p = jfind(v, "away");
    r->away = p && strncmp(p, "true", 4) == 0;
    p = jfind(v, "parcel");
    if (p && *p == '"' && jstr(p, &tmp) && tmp.p && strlen(tmp.p) < sizeof(r->parcel)) snprintf(r->parcel, sizeof(r->parcel), "%s", tmp.p);
    r->bag = (int)parse_ll(jfind(v, "bag"));
    p = jfind(v, "delivery");
    if (p && *p == '"' && jstr(p, &tmp) && tmp.p && strlen(tmp.p) < sizeof(r->delivery)) snprintf(r->delivery, sizeof(r->delivery), "%s", tmp.p);
    r->seq = parse_ll(jfind(v, "seq"));
    r->lease = parse_ll(jfind(v, "lease"));
    r->nowms = parse_ll(jfind(v, "now"));
    p = jfind(v, "ownAt");
    r->own_at = parse_ll(p ? p : jfind(v, "credAt"));
    p = jfind(v, "exp");
    r->exp = p ? parse_ll(p) : -1;
    p = jfind(v, "state");
    if (p && strncmp(p, "null", 4) != 0) {
        if (*p == '"') {
            if (jstr(p, &tmp) && tmp.len <= TP_STATE_MAX) {
                memcpy(r->state, tmp.p, tmp.len + 1);
                r->has_state = TRUE;
            }
        } else {
            const char *e = jskip(p);
            if (e) {
                int len = (int)(e - p);
                if (len > 0 && len <= TP_STATE_MAX) {
                    memcpy(r->state, p, len);
                    r->state[len] = 0;
                    r->has_state = TRUE;
                }
            }
        }
    }
    free(tmp.p);
    r->ok = TRUE;
}

// ---------------------------------------------------------------------------
// The device key and the shared copy the workers read

// This PC's Aimon key, and its device id into g_me (UI thread only).
static BOOL read_key(char *out, int cch)
{
    AimonId id;
    BOOL ok = aimon_identity(&id) && (int)strlen(id.key) < cch;
    out[0] = 0;
    if (ok) {
        strcpy(out, id.key);
        snprintf(g_me, sizeof(g_me), "%s", id.device);
    }
    wipe(&id, sizeof(id));
    return ok;
}

static void set_shared(BOOL active, const char *key)
{
    EnterCriticalSection(&g_key_cs);
    if (!active || !key || strcmp(g_shared_key, key) != 0) wipe(g_relay, sizeof(g_relay));   // another account: another channel
    if (active && key) {
        char *colon;
        snprintf(g_shared_key, sizeof(g_shared_key), "%s", key);
        snprintf(g_shared_cmd, sizeof(g_shared_cmd), "c-%s", g_me);
        if ((colon = strchr(g_shared_cmd, ':')) != NULL) *colon = '-';
        g_shared_active = TRUE;
    } else {
        wipe(g_shared_key, sizeof(g_shared_key));
        g_shared_active = FALSE;
    }
    LeaveCriticalSection(&g_key_cs);
}

// A worker's copy of the key; FALSE when inactive. Wipe it after use.
static BOOL get_shared(char *key, int cch)
{
    BOOL active;
    EnterCriticalSection(&g_key_cs);
    active = g_shared_active;
    if (active) snprintf(key, cch, "%s", g_shared_key);
    else key[0] = 0;
    LeaveCriticalSection(&g_key_cs);
    return active && key[0] != 0;
}

static BOOL stopping(void)
{
    return InterlockedCompareExchange(&g_stopping, 0, 0) != 0;
}

// ---------------------------------------------------------------------------
// Worker: one z API POST, abortable by closing the handles from stop

static BOOL h_reg(TpHandles *h, int slot, HINTERNET x)
{
    if (!x) return FALSE;
    EnterCriticalSection(&g_h_cs);
    if (g_h_stop) {
        LeaveCriticalSection(&g_h_cs);
        InternetCloseHandle(x);
        return FALSE;
    }
    if (slot == 0) h->net = x;
    else if (slot == 1) h->con = x;
    else h->req = x;
    LeaveCriticalSection(&g_h_cs);
    return TRUE;
}

static void h_unreg(TpHandles *h, int slot, HINTERNET x)
{
    BOOL close_it = FALSE;

    if (!x) return;
    EnterCriticalSection(&g_h_cs);
    if (slot == 0 && h->net == x) { h->net = NULL; close_it = TRUE; }
    else if (slot == 1 && h->con == x) { h->con = NULL; close_it = TRUE; }
    else if (slot == 2 && h->req == x) { h->req = NULL; close_it = TRUE; }
    LeaveCriticalSection(&g_h_cs);
    if (close_it) InternetCloseHandle(x);
}

// Quitting: InternetCloseHandle may wait for a call still running on the handle (a name lookup, a connect), and
// the UI thread did, more than 12 s (vim.log 2026-12-06 00:22 and 00:47, "in presence"). The handles are taken
// under the lock and closed on a thread of their own, children first; the workers' calls end as each closes.
#define TP_CLOSE_MAX 64
static DWORD WINAPI close_thread(LPVOID arg)
{
    HINTERNET *list = (HINTERNET *)arg;
    int i;
    for (i = 0; list[i]; ++i) InternetCloseHandle(list[i]);
    free(list);
    return 0;
}

static int take_locked(TpHandles *h, HINTERNET *list, int n)
{
    if (h->req && n < TP_CLOSE_MAX) list[n++] = h->req;
    if (h->con && n < TP_CLOSE_MAX) list[n++] = h->con;
    if (h->net && n < TP_CLOSE_MAX) list[n++] = h->net;
    h->net = h->con = h->req = NULL;
    return n;
}

static void post_kind(int kind);

static char *zpost(const char *body, int timeout_ms, TpHandles *h, char *why, int cch)
{
    HINTERNET net = NULL, con = NULL, req = NULL;
    DWORD timeout = (DWORD)timeout_ms, status = 0, len = sizeof(status);
    Buf out = {0};
    char chunk[8192];
    LONG net_at_start = InterlockedCompareExchange(&g_net_down, 0, 0);

    why[0] = 0;
    net = InternetOpenW(L"Aimon/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) { snprintf(why, cch, "InternetOpen %lu", GetLastError()); goto done; }
    if (!h_reg(h, 0, net)) { snprintf(why, cch, "stopping"); net = NULL; goto done; }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    con = InternetConnectW(net, AIMON_HOST, INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    if (!con) { snprintf(why, cch, "connect %lu", GetLastError()); goto done; }
    if (!h_reg(h, 1, con)) { snprintf(why, cch, "stopping"); con = NULL; goto done; }
    req = HttpOpenRequestW(con, L"POST", AIMON_PATH, NULL, NULL, NULL,
                           INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                               INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI,
                           0);
    if (!req) { snprintf(why, cch, "request %lu", GetLastError()); goto done; }
    if (!h_reg(h, 2, req)) { snprintf(why, cch, "stopping"); req = NULL; goto done; }
    if (!HttpSendRequestW(req, L"Content-Type: text/plain;charset=utf-8\r\n", (DWORD)-1,
                          (LPVOID)body, (DWORD)strlen(body))) {
        snprintf(why, cch, "send %lu", GetLastError());
        goto done;
    }
    if (!HttpQueryInfoW(req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL)) status = 0;
    if (status != 200) { snprintf(why, cch, "HTTP %lu", status); goto done; }
    for (;;) {
        DWORD got = 0;
        if (!InternetReadFile(req, chunk, sizeof(chunk), &got)) { snprintf(why, cch, "read %lu", GetLastError()); break; }
        if (got == 0) break;
        if (out.len + got > TP_MAX_BODY) { snprintf(why, cch, "answer too large"); break; }
        buf_add(&out, chunk, got);
    }
done:
    h_unreg(h, 2, req);
    h_unreg(h, 1, con);
    h_unreg(h, 0, net);
    if (why[0] || out.failed || !out.p) {
        if (!strncmp(why, "connect ", 8) || !strncmp(why, "send ", 5) ||
            !strncmp(why, "read ", 5) || !strncmp(why, "InternetOpen", 12)) {
            DWORD flags;
            BOOL notify = FALSE;
            BOOL no_link = !InternetGetConnectedState(&flags, 0);
            EnterCriticalSection(&g_h_cs);
            if (net_at_start == InterlockedCompareExchange(&g_net_down, 0, 0)) {
                if (g_net_failures < 2) ++g_net_failures;
                if (g_net_failures >= 2 || no_link) {
                    InterlockedExchange(&g_net_down, (LONG)(((DWORD)net_at_start + 2U) | 1U));
                    notify = !(net_at_start & 1);
                }
            }
            LeaveCriticalSection(&g_h_cs);
            if (notify) post_kind(TP_RES_NET);
        }
        free(out.p); return NULL;
    }
    EnterCriticalSection(&g_h_cs);
    if (net_at_start == InterlockedCompareExchange(&g_net_down, 0, 0)) {
        g_net_failures = 0;
        if (net_at_start & 1) InterlockedExchange(&g_net_down, net_at_start + 1);
    }
    LeaveCriticalSection(&g_h_cs);
    return out.p;
}

// {"ok":true,"v":...}: returns a pointer to v, or NULL (why says what the server said; an
// "auth:" answer drops the identity in aimon_ok).
static const char *zresult(const char *resp, char *why, int cch)
{
    if (!aimon_ok(resp, why, cch)) return NULL;
    return jfind(resp, "v");
}

// ---------------------------------------------------------------------------
// Command queue (UI thread pushes, the command worker pops)

static BOOL enqueue(int kind, const char *reason, long long seq);
static BOOL enqueue_text(int kind, const char *reason, char *text);

static void enqueue_get(void)
{
    enqueue(TP_CMD_GET, "", 0);
}

// Lit time the server did not get (docs/SERVER.md "Exp"): a renew, send, park or carrying parcel that failed gives its time
// back, at most 24 hours of it are kept, and it is written to a small file beside the settings (`.shown`: this device, the
// milliseconds, the time) when this PC quits, so a restart still sends it with its first renew. The server credits only what
// really passed since the last credit and at most 1 exp a minute, so keeping it can never give more than the clock did.
#define TP_SHOWN_KEEP_MS (24LL * 3600 * 1000)

static BOOL shown_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path(), *dot = wcsrchr(ini, L'.'), *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (!stem || stem + 7 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".shown", 7);
    return TRUE;
}

static void shown_save(void)
{
    WCHAR path[APP_PATH_MAX];
    char text[128];
    HANDLE f;
    DWORD wrote = 0;
    if (!shown_path(path, APP_PATH_MAX)) return;
    if (g_shown_ms < 1000 || !g_me[0]) { DeleteFileW(path); return; }
    snprintf(text, sizeof(text), "%s %lu %lu", g_me, (unsigned long)(g_shown_ms > TP_SHOWN_KEEP_MS ? TP_SHOWN_KEEP_MS : g_shown_ms),
             (unsigned long)time(NULL));
    f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, text, (DWORD)strlen(text), &wrote, NULL);
    CloseHandle(f);
}

// At start, with this PC's device id known: what a quit or a failure kept. Read once, the file goes.
static void shown_load(void)
{
    WCHAR path[APP_PATH_MAX];
    char text[128], *sp, *end;
    DWORD got = 0;
    HANDLE f;
    unsigned long ms, at;
    if (!g_me[0] || !shown_path(path, APP_PATH_MAX)) return;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, text, sizeof(text) - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    DeleteFileW(path);
    text[got] = 0;
    sp = strchr(text, ' ');
    if (!sp) return;
    *sp = 0;
    if (strcmp(text, g_me) != 0) return;   // another account or device: not ours
    ms = strtoul(sp + 1, &end, 10);
    at = strtoul(end, NULL, 10);
    if (!ms || (unsigned long)time(NULL) - at > 24UL * 3600) return;   // too old to mean anything
    g_shown_ms += ms > TP_SHOWN_KEEP_MS ? TP_SHOWN_KEEP_MS : (long long)ms;
    if (g_shown_ms > TP_SHOWN_KEEP_MS) g_shown_ms = TP_SHOWN_KEEP_MS;
}

static void shown_keep(long long ms)
{
    g_shown_ms += ms;
    if (g_shown_ms > TP_SHOWN_KEEP_MS) g_shown_ms = TP_SHOWN_KEEP_MS;
    shown_save();
}

static BOOL enqueue(int kind, const char *reason, long long seq)
{
    TpCmd c;

    c.text = NULL;
    c.kind = kind;
    snprintf(c.reason, sizeof(c.reason), "%s", reason ? reason : "input");
    c.seq = seq;
    c.has_state = FALSE;
    c.shown = 0;
    c.carry = c.plast = FALSE;
    if (kind == TP_CMD_PARCEL) { c.carry = g_pc_carry; c.plast = g_pc_last; }
    if (kind == TP_CMD_RENEW || kind == TP_CMD_SEND || kind == TP_CMD_PARK || kind == TP_CMD_DISMISS ||
        (kind == TP_CMD_PARCEL && c.carry))   // the server credits it as exp
        c.shown = g_shown_ms;
    if (kind == TP_CMD_CLAIM || kind == TP_CMD_RENEW || kind == TP_CMD_SEND || kind == TP_CMD_SUMMON ||
        kind == TP_CMD_PARK || kind == TP_CMD_PARCEL || kind == TP_CMD_DISMISS) {
        int n = secretary_presence_state(c.state, TP_STATE_MAX + 1);
        if (n < 0 || n > TP_STATE_MAX) n = 0;
        c.state[n] = 0;
        c.has_state = n > 0;
    }
    EnterCriticalSection(&g_cmd_cs);
    if (g_qcount >= TP_QUEUE || (kind == TP_CMD_GET && g_get_pending)) {
        LeaveCriticalSection(&g_cmd_cs);
        return FALSE;
    }
    if (kind == TP_CMD_GET) g_get_pending = TRUE;
    g_queue[g_qtail] = c;
    g_qtail = (g_qtail + 1) % TP_QUEUE;
    ++g_qcount;
    LeaveCriticalSection(&g_cmd_cs);
    if (kind == TP_CMD_RENEW || kind == TP_CMD_SEND || kind == TP_CMD_PARK || kind == TP_CMD_DISMISS ||
        (kind == TP_CMD_PARCEL && c.carry)) g_shown_ms = 0;
    if (g_cmd_ev) SetEvent(g_cmd_ev);
    return TRUE;
}

// A command with a malloc'd text (put: reason = path, text = the JSON value); FALSE (text freed) when full.
static BOOL enqueue_text(int kind, const char *reason, char *text)
{
    TpCmd c;
    ZeroMemory(&c, sizeof(c));
    c.kind = kind;
    snprintf(c.reason, sizeof(c.reason), "%s", reason);
    c.text = text;
    EnterCriticalSection(&g_cmd_cs);
    if (g_qcount >= TP_QUEUE) {
        LeaveCriticalSection(&g_cmd_cs);
        free(text);
        return FALSE;
    }
    g_queue[g_qtail] = c;
    g_qtail = (g_qtail + 1) % TP_QUEUE;
    ++g_qcount;
    LeaveCriticalSection(&g_cmd_cs);
    if (g_cmd_ev) SetEvent(g_cmd_ev);
    return TRUE;
}

static BOOL dequeue(TpCmd *out)
{
    BOOL got = FALSE;
    EnterCriticalSection(&g_cmd_cs);
    if (g_qcount > 0) {
        *out = g_queue[g_qhead];
        g_qhead = (g_qhead + 1) % TP_QUEUE;
        --g_qcount;
        if (out->kind == TP_CMD_GET) g_get_pending = FALSE;
        got = TRUE;
    }
    LeaveCriticalSection(&g_cmd_cs);
    return got;
}

static void build_body(Buf *b, const TpCmd *c, const char *key)
{
    // The server knows this device from its key: no device id or name in the arguments.
    buf_str(b, "{\"fn\":\"");
    switch (c->kind) {
    case TP_CMD_CLAIM: buf_str(b, "claim"); break;
    case TP_CMD_RENEW: buf_str(b, "renew"); break;
    case TP_CMD_SEND:  buf_str(b, "send"); break;
    case TP_CMD_SUMMON: buf_str(b, "summon"); break;
    case TP_CMD_RELEASE: buf_str(b, "release"); break;
    case TP_CMD_PARK:  buf_str(b, "park"); break;
    case TP_CMD_DISMISS: buf_str(b, "dismiss"); break;
    case TP_CMD_PUT:   buf_str(b, "put"); break;
    case TP_CMD_PARCEL: buf_str(b, "parcelReady"); break;
    default:           buf_str(b, "presence"); break;
    }
    buf_str(b, "\",\"args\":[");
    if (c->kind == TP_CMD_PUT) {
        buf_json(b, c->reason);
        buf_str(b, ",");
        buf_str(b, c->text ? c->text : "null");
    } else if (c->kind == TP_CMD_SUMMON) {
        buf_json(b, "");
    } else if (c->kind == TP_CMD_CLAIM) {
        buf_json(b, c->reason);
        buf_str(b, ",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
    } else if (c->kind == TP_CMD_RENEW) {
        buf_num(b, c->seq);
        buf_str(b, ",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
        buf_str(b, ",");
        buf_num(b, c->shown);
    } else if (c->kind == TP_CMD_PARK || c->kind == TP_CMD_DISMISS) {
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
        buf_str(b, ",");
        buf_num(b, c->shown);
    } else if (c->kind == TP_CMD_PARCEL) {
        buf_json(b, c->reason);
        buf_str(b, c->carry ? ",true," : ",false,");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
        buf_str(b, ",");
        buf_num(b, c->shown);
    } else if (c->kind == TP_CMD_SEND) {
        buf_str(b, "\"android\",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
        buf_str(b, ",");
        buf_num(b, c->shown);
    }
    buf_str(b, "],\"t\":");
    buf_json(b, key);
    buf_str(b, "}");
}

static DWORD WINAPI cmd_worker(LPVOID param)
{
    (void)param;
    while (!stopping()) {
        TpCmd c;
        char key[TP_KEY_MAX];
        Buf body = {0};
        char why[192], *resp = NULL;
        TpResult *r;
        const char *v;

        // Several enqueues can share one auto-reset event signal. Sleep only when the queue is empty.
        if (!dequeue(&c)) {
            WaitForSingleObject(g_cmd_ev, 500);
            continue;
        }
        if (!get_shared(key, sizeof(key))) { free(c.text); continue; }

        r = (TpResult *)calloc(1, sizeof(TpResult));
        if (!r) { wipe(key, sizeof(key)); free(c.text); continue; }
        r->kind = c.kind == TP_CMD_CLAIM ? TP_RES_CLAIM :
                  c.kind == TP_CMD_RENEW ? TP_RES_RENEW :
                  c.kind == TP_CMD_SEND ? TP_RES_SEND :
                  c.kind == TP_CMD_SUMMON ? TP_RES_SUMMON :
                  c.kind == TP_CMD_RELEASE ? TP_RES_RELEASE :
                  c.kind == TP_CMD_PARK ? TP_RES_PARK :
                  c.kind == TP_CMD_DISMISS ? TP_RES_DISMISS :
                  c.kind == TP_CMD_PARCEL ? TP_RES_PARCEL :
                  c.kind == TP_CMD_PUT ? TP_RES_PUT : TP_RES_GET;
        r->plast = c.plast;
        r->shown = c.shown;
        build_body(&body, &c, key);
        wipe(key, sizeof(key));
        free(c.text);
        c.text = NULL;
        r->sent = GetTickCount();
        if (body.failed || !(resp = zpost(body.p, TP_CMD_TIMEOUT, &g_ch, why, sizeof(why)))) {
            r->ok = FALSE;
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "no answer");
        } else {
            r->answered = TRUE;
            v = zresult(resp, why, sizeof(why));
            if (!v) {
                r->ok = FALSE;
                snprintf(r->why, sizeof(r->why), "%s", why);
            } else if (r->kind == TP_RES_PUT) {
                r->ok = TRUE;
            } else {
                parse_doc(v, r);
                if (!r->ok) snprintf(r->why, sizeof(r->why), "bad document");
            }
        }
        wipe(body.p, body.len);
        free(body.p);
        free(resp);
        if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r)) free(r);
        if (stopping()) break;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Long poll: `wait` on the account's changes, aborted at shutdown by closing its handles

static void post_kind(int kind);
static void post_command(int item);

// One `wait`: the account's change number since `*since` (0 = just learn it). Returns TRUE when the
// answer should make the UI thread read the presence document again; why is set only on a failure.
// A change of the `slots` or `pet` document wakes zsync.c; the device count goes to aimon_net.c.
static BOOL wait_post(long long *since, char *why, int cch)
{
    Buf body = {0};
    char key[TP_KEY_MAX], *resp = NULL;
    const char *v, *p;
    char cmd_doc[TP_OWNER_MAX + 4];
    BOOL boot = *since == 0, touched = FALSE;
    DWORD sent = GetTickCount();

    why[0] = 0;
    if (!get_shared(key, sizeof(key))) { snprintf(why, cch, "inactive"); return FALSE; }
    EnterCriticalSection(&g_key_cs);
    snprintf(cmd_doc, sizeof(cmd_doc), "%s", g_shared_cmd);
    LeaveCriticalSection(&g_key_cs);
    buf_str(&body, "{\"fn\":\"wait\",\"args\":[");
    buf_num(&body, *since);
    buf_str(&body, ",");
    buf_num(&body, boot ? 0 : TP_WAIT_MS);
    buf_str(&body, "],\"t\":");
    buf_json(&body, key);
    buf_str(&body, "}");
    wipe(key, sizeof(key));
    if (body.failed || !(resp = zpost(body.p, boot ? TP_CMD_TIMEOUT : TP_WAIT_TIMEOUT, &g_wh, why, cch))) {
        if (!why[0]) snprintf(why, cch, "no answer");
        if (body.p) wipe(body.p, body.len);
        free(body.p);
        return FALSE;
    }
    if ((v = zresult(resp, why, cch)) != NULL && *v == '{') {
        long long rseq = parse_ll(jfind(v, "seq")), n = parse_ll(jfind(v, "devices"));
        p = jfind(v, "presence");
        touched = !boot && p && *p == '{';
        InterlockedExchange(&g_wait_ok, (LONG)GetTickCount());
        if (touched) {
            // The answer carries the presence: apply it now instead of asking for it again (one round trip less on
            // every hand-over). The lease counts from this request's send time, so it errs short.
            TpResult *r = (TpResult *)calloc(1, sizeof(TpResult));
            if (r) {
                r->kind = TP_RES_GET;
                r->sent = sent;
                parse_doc(p, r);
                if (r->ok && g_main_wnd && PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r)) touched = FALSE;
                else free(r);
            }
        }
        if (n > 0) aimon_set_device_count((int)n);
        p = jfind(v, "docs");
        if (!boot && p && *p == '{') {
            if (jfind(p, "slots") || jfind(p, "pet") || jfind(p, "modules") || jfind(p, "linkmeta")) post_kind(TP_RES_SLOTS);   // linkmeta: the shortcut list moved (zlinks.c reads it from zsync_on_timer)
            // The active Aimon changed (a purchase, a switch, a hatch, an admin form): re-read its form from whoami.
            if (jfind(p, "aimons")) post_kind(TP_RES_FORM);
            // A file for this device (or one it sent was taken): the receiving worker reads its inbox.
            if (jfind(p, "parcels")) parcel_inbox_wake();
            // A phone of the account changed its menu document (its battery): aimon_handoff.c asks whoami again.
            if (strstr(p, "\"m-android-")) handoff_phones_changed();
            // A note was added, ticked or deleted on another device or on the web page: the note worker reads them again.
            if (jfind(p, "notes")) notes_wake();
            if (jfind(p, "alarms")) alarm_wake();
            // An event was added, changed or deleted (or Google's changes came in) elsewhere: the 달력 tab reads the month again.
            if (jfind(p, "cal")) cal_wake();
        }
        // A command from the web page for this PC (never on the boot read: an old one must not run again).
        if (!boot && p && *p == '{' && cmd_doc[0]) {
            const char *c = jfind(p, cmd_doc), *val = c ? jfind(c, "value") : NULL, *item = val ? jfind(val, "item") : NULL;
            if (item) post_command((int)parse_ll(item));
        }
        if (rseq > 0) *since = rseq;
        else if (boot) *since = 1;   // an empty account: count from 1, never loop on 0
    } else if (!why[0]) {
        snprintf(why, cch, "bad answer");
    }
    wipe(body.p, body.len);
    free(body.p);
    free(resp);
    return touched;
}

static void post_kind(int kind)
{
    TpResult *r = (TpResult *)calloc(1, sizeof(TpResult));
    if (!r) return;
    r->kind = kind;
    r->ok = TRUE;   // a wake-up, not a failure
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r)) free(r);
}

static void post_tick(void) { post_kind(TP_RES_TICK); }

static void post_command(int item)
{
    TpResult *r = (TpResult *)calloc(1, sizeof(TpResult));
    if (!r) return;
    r->kind = TP_RES_COMMAND;
    r->ok = TRUE;
    r->item = item;
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r)) free(r);
}

// Only the worker probes WinINet. UI work is posted through the existing tick path.
static DWORD WINAPI link_worker(LPVOID param)
{
    BOOL reported = FALSE;
    (void)param;
    while (!stopping()) {
        DWORD flags;
        if (!InternetGetConnectedState(&flags, 0)) {
            LONG old;
            EnterCriticalSection(&g_h_cs);
            old = InterlockedCompareExchange(&g_net_down, 0, 0);
            if (!(old & 1)) InterlockedExchange(&g_net_down, (LONG)(((DWORD)old + 2U) | 1U));
            LeaveCriticalSection(&g_h_cs);
            if (!reported) { post_kind(TP_RES_NET); reported = TRUE; }
        } else {
            reported = FALSE;
            if (InterlockedCompareExchange(&g_net_down, 0, 0) & 1) post_tick();
        }
        if (WaitForSingleObject(g_stop_ev, 2000) != WAIT_TIMEOUT) break;
    }
    return 0;
}

static DWORD WINAPI wait_worker(LPVOID param)
{
    long long since = 0;
    BOOL had_error = FALSE;
    int fails = 0;
    (void)param;

    while (!stopping()) {
        char why[192], key[TP_KEY_MAX];
        BOOL active, touched;

        active = get_shared(key, sizeof(key));
        wipe(key, sizeof(key));
        if (!active) {
            WaitForSingleObject(g_stop_ev, 5000);
            since = 0;
            had_error = FALSE;
            continue;
        }
        touched = wait_post(&since, why, sizeof(why));
        if (stopping()) break;
        if (why[0]) {
            // Retry a confirmed link loss every 3 s; other failures keep the normal backoff.
            DWORD retry = (InterlockedCompareExchange(&g_net_down, 0, 0) & 1) ? 3000 :
                          fails < 3 ? (DWORD)TP_RETRY_FIRST_MS << fails : TP_RETRY_MS;
            ++fails;
            had_error = TRUE;
            WaitForSingleObject(g_stop_ev, retry);
            since = 0;
        } else if (touched) {
            fails = 0;
            post_tick();
        } else if (had_error) {
            fails = 0;
            had_error = FALSE;
            post_tick();   // the network came back: read the document again
        } else {
            fails = 0;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// The relay: kept-alive HTTPS connections to /relay/ on the web page's host (web/relay.py). Two connections: the long
// `wait` (one thread) and the sends (another), so a send never queues behind a poll. Both are aborted at shutdown
// like the others; every failure is quiet and means only "no fast lane now".

static void rdrop(TpHandles *h)
{
    HINTERNET net, con;
    EnterCriticalSection(&g_h_cs);
    net = h->net;
    con = h->con;
    h->net = h->con = NULL;
    LeaveCriticalSection(&g_h_cs);
    if (con) InternetCloseHandle(con);
    if (net) InternetCloseHandle(net);
}

static BOOL rconnect(TpHandles *h, int timeout_ms, HINTERNET *pcon, char *why, int cch)
{
    DWORD timeout = (DWORD)timeout_ms;
    HINTERNET net = InternetOpenW(L"Aimon/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0), con;

    if (!net) { snprintf(why, cch, "InternetOpen %lu", GetLastError()); return FALSE; }
    if (!h_reg(h, 0, net)) { snprintf(why, cch, "stopping"); return FALSE; }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    con = InternetConnectW(net, AIMON_WEB_HOST, INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    if (!con) {
        snprintf(why, cch, "connect %lu", GetLastError());
        h_unreg(h, 0, net);
        return FALSE;
    }
    if (!h_reg(h, 1, con)) { snprintf(why, cch, "stopping"); h_unreg(h, 0, net); return FALSE; }
    *pcon = con;
    return TRUE;
}

// One POST to the relay on the connection `h` keeps (opened on first use, kept for the next call: no new TLS handshake).
// A reused connection the other side closed meanwhile is opened again once at once. Returns the malloc'd answer or NULL.
static char *rpost(TpHandles *h, int timeout_ms, const WCHAR *path, const char *body, char *why, int cch)
{
    int attempt;

    for (attempt = 0; attempt < 2; ++attempt) {
        HINTERNET con = NULL, req = NULL;
        DWORD status = 0, len = sizeof(status);
        BOOL reused;
        Buf out = {0};
        char chunk[4096];

        why[0] = 0;
        EnterCriticalSection(&g_h_cs);
        con = h->net ? h->con : NULL;
        LeaveCriticalSection(&g_h_cs);
        reused = con != NULL;
        if (!reused) {
            rdrop(h);
            if (!rconnect(h, timeout_ms, &con, why, cch)) return NULL;
        }
        req = HttpOpenRequestW(con, L"POST", path, NULL, NULL, NULL,
                               INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                   INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI |
                                   INTERNET_FLAG_KEEP_CONNECTION,
                               0);
        if (!req) {
            snprintf(why, cch, "request %lu", GetLastError());
        } else if (!h_reg(h, 2, req)) {
            snprintf(why, cch, "stopping");
            req = NULL;
        } else if (!HttpSendRequestW(req, L"Content-Type: text/plain;charset=utf-8\r\n", (DWORD)-1,
                                     (LPVOID)body, (DWORD)strlen(body))) {
            snprintf(why, cch, "send %lu", GetLastError());
        } else {
            if (!HttpQueryInfoW(req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL)) status = 0;
            if (status != 200) {
                snprintf(why, cch, "HTTP %lu", status);
            } else {
                for (;;) {
                    DWORD got = 0;
                    if (!InternetReadFile(req, chunk, sizeof(chunk), &got)) { snprintf(why, cch, "read %lu", GetLastError()); break; }
                    if (got == 0) break;
                    if (out.len + got > 65536) { snprintf(why, cch, "answer too large"); break; }
                    buf_add(&out, chunk, got);
                }
            }
        }
        h_unreg(h, 2, req);
        if (!why[0] && !out.failed && out.p) return out.p;
        free(out.p);
        rdrop(h);   // whatever went wrong, the next call starts a fresh connection
        if (!reused || stopping()) return NULL;
        // the kept connection was stale: once more on a new one
    }
    return NULL;
}

static BOOL relay_secret_get(char *out)   // out[65]
{
    BOOL ok;
    EnterCriticalSection(&g_key_cs);
    ok = g_shared_active && g_relay[0] != 0;
    snprintf(out, 65, "%s", ok ? g_relay : "");
    LeaveCriticalSection(&g_key_cs);
    return ok;
}

static BOOL is_hex64(const char *s)
{
    int i;
    if (!s || strlen(s) != 64) return FALSE;
    for (i = 0; i < 64; ++i)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return FALSE;
    return TRUE;
}

// The channel comes from `whoami` (`relay`). FALSE: not now (offline, an old server without it).
static BOOL relay_fetch_secret(void)
{
    char key[TP_KEY_MAX], why[192], chan[65], *resp;   // chan: 64 hex (is_hex64) and the end
    Buf body = {0}, tmp = {0};
    const char *v, *p;
    BOOL ok = FALSE;

    if (!get_shared(key, sizeof(key))) { wipe(key, sizeof(key)); return FALSE; }
    buf_str(&body, "{\"fn\":\"whoami\",\"args\":[],\"t\":");
    buf_json(&body, key);
    buf_str(&body, "}");
    wipe(key, sizeof(key));
    resp = body.failed ? NULL : zpost(body.p, TP_CMD_TIMEOUT, &g_rzh, why, sizeof(why));
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    if (!resp) return FALSE;
    v = zresult(resp, why, sizeof(why));
    p = v ? jfind(v, "relay") : NULL;
    if (p && *p == '"' && jstr(p, &tmp) && tmp.p && is_hex64(tmp.p)) {
        snprintf(chan, sizeof(chan), "%s", tmp.p);
        EnterCriticalSection(&g_key_cs);
        if (g_shared_active) { snprintf(g_relay, sizeof(g_relay), "%s", chan); ok = TRUE; }
        LeaveCriticalSection(&g_key_cs);
        wipe(chan, sizeof(chan));
    }
    wipe(resp, strlen(resp));
    free(resp);
    if (tmp.p) wipe(tmp.p, tmp.len);
    free(tmp.p);
    return ok;
}

static BOOL jget_str(const char *obj, const char *key, char *out, int cch)
{
    Buf tmp = {0};
    const char *p = jfind(obj, key);
    BOOL ok = FALSE;
    out[0] = 0;
    if (p && *p == '"' && jstr(p, &tmp) && tmp.p) { snprintf(out, cch, "%s", tmp.p); ok = TRUE; }
    free(tmp.p);
    return ok;
}

// One relay answer's messages go to the UI thread, one result each. Returns the answer's `last` (-1: bad answer).
static long long relay_read(const char *resp)
{
    const char *p = jfind(resp, "msgs"), *ok = jfind(resp, "ok");
    long long last = parse_ll(jfind(resp, "last")), now = parse_ll(jfind(resp, "now"));

    if (!ok || strncmp(ok, "true", 4) != 0 || !jfind(resp, "last")) return -1;
    if (!p || *p != '[') return last;
    for (p = jws(p + 1); p && *p == '{'; p = jws(p)) {
        const char *next = jskip(p);
        char t[16], os[8];
        TpResult *r;
        long long at = parse_ll(jfind(p, "at"));

        if (!next) break;
        // {"t":"update","os":"pc"}: the release watcher (web/relay.py): a new PC build is out, look now. Older builds
        // do not know the type and drop it (rt 0 below); other OSes' news is not ours.
        if (jget_str(p, "t", t, sizeof(t)) && strcmp(t, "update") == 0 && jget_str(p, "os", os, sizeof(os)) &&
            strcmp(os, "pc") == 0 && (!now || !at || now - at <= TP_RELAY_MAX_AGE) &&
            (r = (TpResult *)calloc(1, sizeof(TpResult))) != NULL) {
            r->kind = TP_RES_RELAY;
            r->ok = TRUE;
            r->rt = TP_RM_UPDATE;
            if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r)) free(r);
            p = jws(next);
            if (p && *p == ',') p = jws(p + 1);
            continue;
        }
        if (jget_str(p, "t", t, sizeof(t)) && (!now || !at || now - at <= TP_RELAY_MAX_AGE) &&
            (r = (TpResult *)calloc(1, sizeof(TpResult))) != NULL) {
            const char *pk = jfind(p, "parked");
            r->kind = TP_RES_RELAY;
            r->ok = TRUE;
            r->rt = strcmp(t, "summon") == 0 ? TP_RM_SUMMON : strcmp(t, "gone") == 0 ? TP_RM_GONE :
                    strcmp(t, "cancel") == 0 ? TP_RM_CANCEL : handoff_is_type(t) ? TP_RM_APP : 0;
            if (r->rt == TP_RM_APP) {   // the whole object goes on to aimon_handoff.c
                size_t n = (size_t)(next - p);
                if (n < sizeof(r->raw)) { memcpy(r->raw, p, n); r->raw[n] = 0; } else r->rt = 0;
            }
            jget_str(p, "by", r->rby, sizeof(r->rby));
            jget_str(p, "to", r->rto, sizeof(r->rto));
            jget_str(p, "k", r->rk, sizeof(r->rk));
            jget_str(p, "re", r->rre, sizeof(r->rre));
            r->seq = parse_ll(jfind(p, "seq"));
            r->rparked = pk && strncmp(pk, "true", 4) == 0;
            if (r->rt == TP_RM_GONE) {   // the holder's own state (the whole message <= TP_RELAY_MAX_MSG): she arrives where it left her
                const char *st = jfind(p, "state");
                const char *se = st && *st == '{' ? jskip(st) : NULL;
                if (se && se - st > 1 && se - st <= TP_STATE_MAX) {
                    memcpy(r->state, st, (size_t)(se - st));
                    r->state[se - st] = 0;
                    r->has_state = TRUE;
                }
            }
            if (r->rt == 0 || !r->rby[0] || !r->rk[0] || !g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r))
                free(r);
        }
        p = jws(next);
        if (p && *p == ',') p = jws(p + 1);
    }
    return last;
}

// The relay's long poll. `after` -1 asks only for the channel's latest id; then each answer carries what came after the
// last one seen. Reconnects with a growing pause (1, 2, 4 ... 30 s) while the relay or the network fails.
static DWORD WINAPI relay_wait_worker(LPVOID param)
{
    long long after = -1;
    DWORD backoff = 1000;
    (void)param;

    while (!stopping()) {
        char key[TP_KEY_MAX], chan[65], now_chan[65], why[192], *resp;
        Buf body = {0};
        long long last;
        BOOL fail = FALSE, same;

        if (!get_shared(key, sizeof(key))) {
            wipe(key, sizeof(key));
            WaitForSingleObject(g_stop_ev, 3000);
            after = -1;
            continue;
        }
        wipe(key, sizeof(key));
        if (!relay_secret_get(chan)) {
            if (relay_fetch_secret()) { backoff = 1000; }
            else {
                if (stopping()) break;
                WaitForSingleObject(g_stop_ev, backoff);
                backoff = backoff >= 30000 ? 30000 : backoff * 2;
            }
            after = -1;
            continue;
        }
        buf_str(&body, "{\"ch\":");
        buf_json(&body, chan);
        buf_str(&body, ",\"after\":");
        buf_num(&body, after);
        buf_str(&body, ",\"ms\":");
        buf_num(&body, after < 0 ? 0 : TP_RELAY_WAIT_MS);
        buf_str(&body, "}");
        resp = body.failed ? NULL : rpost(&g_rwh, TP_RELAY_HTTP_MS, L"/relay/wait", body.p, why, sizeof(why));
        if (body.p) wipe(body.p, body.len);
        free(body.p);
        if (stopping()) { free(resp); break; }
        same = relay_secret_get(now_chan) && strcmp(now_chan, chan) == 0;
        if (resp && !same) {
            after = -1;   // the account changed under the poll: its answer is not ours
        } else if (resp && (last = relay_read(resp)) >= 0) {
            after = last;
            backoff = 1000;
        } else {
            fail = TRUE;
        }
        wipe(chan, sizeof(chan));
        wipe(now_chan, sizeof(now_chan));
        free(resp);
        if (fail) {
            after = -1;
            WaitForSingleObject(g_stop_ev, backoff);
            backoff = backoff >= 30000 ? 30000 : backoff * 2;
        }
    }
    return 0;
}

// Sends: bodies queued by the UI thread, posted here. The connection is opened before the first message is needed and
// asked a harmless `wait` (after -1) now and then, so a summon never pays for a TLS handshake. A failed send is not
// retried (the message would be stale): the server's own answers carry the summon anyway.
static DWORD WINAPI relay_send_worker(LPVOID param)
{
    DWORD gap = 1500;   // until the next warm-up: 1.5 s at first, 50 s while it works, longer while it fails
    (void)param;

    while (!stopping()) {
        char *body = NULL, chan[65], why[192], *resp;

        EnterCriticalSection(&g_rq_cs);
        if (g_rqcount > 0) {
            body = g_rq[g_rqhead];
            g_rq[g_rqhead] = NULL;
            g_rqhead = (g_rqhead + 1) % TP_RELAY_Q;
            --g_rqcount;
        }
        LeaveCriticalSection(&g_rq_cs);
        if (!body) {
            Buf warm = {0};
            if (WaitForSingleObject(g_rs_ev, gap) != WAIT_TIMEOUT || stopping()) continue;
            if (!relay_secret_get(chan)) { gap = 1500; continue; }
            buf_str(&warm, "{\"ch\":");
            buf_json(&warm, chan);
            buf_str(&warm, ",\"after\":-1}");
            wipe(chan, sizeof(chan));
            resp = warm.failed ? NULL : rpost(&g_rsh, TP_RELAY_SEND_MS, L"/relay/wait", warm.p, why, sizeof(why));
            if (warm.p) wipe(warm.p, warm.len);
            free(warm.p);
            gap = resp ? TP_RELAY_WARM_MS : gap >= 30000 ? 30000 : gap * 2;
            free(resp);
            continue;
        }
        resp = rpost(&g_rsh, TP_RELAY_SEND_MS, L"/relay/send", body, why, sizeof(why));
        wipe(body, strlen(body));
        free(body);
        if (resp) gap = TP_RELAY_WARM_MS;
        free(resp);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// 일정 알림 and 날씨 기분 (modules, off by default; docs/SERVER.md "Modules"): web/agenda.py on the web page's host
// answers `/agenda/events` (the next Google Calendar events of the account) and `/agenda/weather` (the city typed on the
// web page), with the relay channel as its bearer. One worker thread asks, only while this PC holds her (the card and the
// mood matter where she is) and the module is on; the UI thread (the 3 s timer) feeds it the module state and takes what
// it found: a card 5/10/15/30 minutes before an event (once per event: the service keeps an acknowledgement per account,
// so the phone does not show it again), and the weather's mood for the core and the bubble's header.
#define TP_AG_EVENTS_MS  180000   // events are asked this often (the service reuses its answer for 2 minutes)
#define TP_AG_WEATHER_MS 3600000  // the weather this often (the service caches it for an hour)
#define TP_AG_RETRY_MS   60000    // after a failure
#define TP_AG_HTTP_MS    15000
#define TP_AG_MAX        5
#define TP_AG_SHOWN      24       // event keys already shown here, a ring
#define TP_AG_LATE_MS    60000    // an event is still announced this long after it began

typedef struct { char id[96]; char title[256]; long long start; BOOL seen; } AgEvent;

static CRITICAL_SECTION g_ag_cs;
static HANDLE g_ag_ev;                // auto-reset: the module state changed or an acknowledgement is waiting
static struct {
    // UI -> worker
    BOOL want_cal, want_weather, holder;
    char city[160];                   // UTF-8
    char ack[200];                    // an event key shown here, to tell the service (cleared once sent)
    // worker -> UI
    AgEvent ev[TP_AG_MAX];
    int nev;
    long long srv_now;                // the service's clock at the answer ...
    DWORD srv_tick;                   // ... and this PC's tick then
    char mood[8], text[160];          // the weather: "rain", "clear" or "", and the header line ("서울 · 맑음 12°")
    BOOL weather_ok;
    LONG weather_gen;
} g_ag;
static char g_ag_shown[TP_AG_SHOWN][200];   // UI thread
static int g_ag_shown_n;
static char g_ag_card[200];                 // the event key the card on screen is for ("" = none)
static long long g_ag_card_start;
static LONG g_ag_gen_seen;

static void agenda_post(const char *path_a, const char *body, char *why, int cch, char **out)
{
    WCHAR path[48];
    MultiByteToWideChar(CP_ACP, 0, path_a, -1, path, 48);
    *out = rpost(&g_azh, TP_AG_HTTP_MS, path, body, why, cch);
}

// One call of the 달력 tab's worker to the agenda service (`/agenda/state`, `/agenda/connect`): {"l", "ch"} + `extra`.
char *tailmon_agenda_call(const char *path_a, const char *extra, char *why, int cch)
{
    char chan[65], *resp = NULL;
    WCHAR path[48];
    Buf body = {0};

    why[0] = 0;
    if (!g_inited || stopping()) { snprintf(why, cch, "stopping"); return NULL; }
    if (!relay_secret_get(chan)) { snprintf(why, cch, "no channel"); return NULL; }
    buf_str(&body, "{\"l\":\"");
    buf_str(&body, text_lang_code());
    buf_str(&body, "\",\"ch\":");
    buf_json(&body, chan);
    if (extra) buf_str(&body, extra);
    buf_str(&body, "}");
    wipe(chan, sizeof(chan));
    MultiByteToWideChar(CP_ACP, 0, path_a, -1, path, 48);
    if (!body.failed) resp = rpost(&g_czh, TP_AG_HTTP_MS, path, body.p, why, cch);
    else snprintf(why, cch, "out of memory");
    free(body.p);
    return resp;
}

// The events answer -> g_ag.ev. FALSE: not usable (no channel connected to Google, an error, a bad answer).
static BOOL agenda_read_events(const char *resp)
{
    const char *p = jfind(resp, "events"), *ok = jfind(resp, "ok");
    long long now = parse_ll(jfind(resp, "now"));
    AgEvent ev[TP_AG_MAX];
    int n = 0;

    if (!ok || strncmp(ok, "true", 4) != 0 || !p || *p != '[' || !now) return FALSE;
    for (p = jws(p + 1); p && *p == '{' && n < TP_AG_MAX; p = jws(p)) {
        const char *next = jskip(p), *sn;
        if (!next) break;
        ZeroMemory(&ev[n], sizeof(ev[n]));
        jget_str(p, "id", ev[n].id, sizeof(ev[n].id));
        jget_str(p, "title", ev[n].title, sizeof(ev[n].title));
        ev[n].start = parse_ll(jfind(p, "start"));
        sn = jfind(p, "seen");
        ev[n].seen = sn && strncmp(sn, "true", 4) == 0;
        if (ev[n].start > 0) ++n;
        p = jws(next);
        if (p && *p == ',') p = jws(p + 1);
    }
    EnterCriticalSection(&g_ag_cs);
    memcpy(g_ag.ev, ev, sizeof(ev[0]) * (size_t)n);
    g_ag.nev = n;
    g_ag.srv_now = now;
    g_ag.srv_tick = GetTickCount();
    LeaveCriticalSection(&g_ag_cs);
    return TRUE;
}

static BOOL agenda_read_weather(const char *resp)
{
    const char *ok = jfind(resp, "ok");
    char name[64], text[64], mood[8];

    if (!ok || strncmp(ok, "true", 4) != 0 || !jget_str(resp, "text", text, sizeof(text))) return FALSE;
    jget_str(resp, "name", name, sizeof(name));
    jget_str(resp, "mood", mood, sizeof(mood));
    EnterCriticalSection(&g_ag_cs);
    snprintf(g_ag.mood, sizeof(g_ag.mood), "%s", mood);
    snprintf(g_ag.text, sizeof(g_ag.text), "%s%s%s", name, name[0] ? " \xC2\xB7 " : "", text);
    g_ag.weather_ok = TRUE;
    ++g_ag.weather_gen;
    LeaveCriticalSection(&g_ag_cs);
    return TRUE;
}

static DWORD WINAPI agenda_worker(LPVOID param)
{
    DWORD cal_due = 0, weather_due = 0;
    char last_city[160] = "";
    BOOL cal_was = FALSE, weather_was = FALSE, cal_logged = FALSE;
    (void)param;

    while (!stopping()) {
        BOOL want_cal, want_weather, holder;
        char city[160], ack[200], chan[65], why[192], *resp;
        DWORD now;
        Buf body = {0};

        if (WaitForSingleObject(g_ag_ev, 10000) == WAIT_FAILED) break;
        if (stopping()) break;
        EnterCriticalSection(&g_ag_cs);
        want_cal = g_ag.want_cal;
        want_weather = g_ag.want_weather && g_ag.city[0];
        holder = g_ag.holder;
        snprintf(city, sizeof(city), "%s", g_ag.city);
        snprintf(ack, sizeof(ack), "%s", g_ag.ack);
        LeaveCriticalSection(&g_ag_cs);
        now = GetTickCount();
        if (!want_cal || !holder) cal_was = FALSE;
        if (!want_weather || !holder) { weather_was = FALSE; last_city[0] = 0; }
        if (!(want_cal && holder) && !(want_weather && holder)) continue;
        if (!relay_secret_get(chan)) continue;   // the relay thread fetches the channel; asked again in 10 s

        if (want_cal && holder) {
            if (!cal_was) { cal_was = TRUE; cal_due = now; }   // she just arrived or it was just switched on
            if (ack[0] || (long)(now - cal_due) >= 0) {
                body.len = 0;
                buf_str(&body, "{\"l\":\"");
                buf_str(&body, text_lang_code());
                buf_str(&body, "\",\"ch\":");
                buf_json(&body, chan);
                if (ack[0]) { buf_str(&body, ",\"ack\":"); buf_json(&body, ack); }
                buf_str(&body, "}");
                agenda_post("/agenda/events", body.failed ? "" : body.p, why, sizeof(why), &resp);
                if (resp && agenda_read_events(resp)) {
                    cal_due = now + TP_AG_EVENTS_MS;
                    cal_logged = FALSE;
                    EnterCriticalSection(&g_ag_cs);
                    if (ack[0] && strcmp(g_ag.ack, ack) == 0) g_ag.ack[0] = 0;
                    LeaveCriticalSection(&g_ag_cs);
                } else {
                    cal_due = now + TP_AG_RETRY_MS;
                    if (!cal_logged && why[0]) { app_log(L"agenda: events: %hs", why); cal_logged = TRUE; }   // once, not every minute
                }
                free(resp);
            }
        }
        if (want_weather && holder) {
            if (!weather_was || strcmp(city, last_city) != 0) { weather_was = TRUE; weather_due = now; }
            if ((long)(now - weather_due) >= 0) {
                snprintf(last_city, sizeof(last_city), "%s", city);
                body.len = 0;
                buf_str(&body, "{\"l\":\"");
                buf_str(&body, text_lang_code());
                buf_str(&body, "\",\"ch\":");
                buf_json(&body, chan);
                buf_str(&body, ",\"city\":");
                buf_json(&body, city);
                buf_str(&body, "}");
                agenda_post("/agenda/weather", body.failed ? "" : body.p, why, sizeof(why), &resp);
                if (resp && agenda_read_weather(resp)) weather_due = now + TP_AG_WEATHER_MS;
                else weather_due = now + TP_AG_RETRY_MS;
                free(resp);
            }
        }
        if (body.p) wipe(body.p, body.len);
        free(body.p);
        wipe(chan, sizeof(chan));
    }
    return 0;
}

// The service's name of an event: "<id>@<start ms>" (the msvcrt of MinGW.org has no %lld, so the number is written by hand).
static void agenda_key(char *out, size_t cch, const char *id, long long start)
{
    char num[24];
    int n = 0;
    size_t at;
    unsigned long long v = start > 0 ? (unsigned long long)start : 0;
    do { num[n++] = (char)('0' + (int)(v % 10)); v /= 10; } while (v && n < 23);
    snprintf(out, cch, "%s@", id);
    for (at = strlen(out); n > 0 && at + 1 < cch; ) out[at++] = num[--n];
    out[at] = 0;
}

static BOOL agenda_shown_before(const char *key)
{
    int i;
    for (i = 0; i < TP_AG_SHOWN; ++i)
        if (strcmp(g_ag_shown[i], key) == 0) return TRUE;
    return FALSE;
}

// "10분 뒤" (rounded up to a whole minute), or "지금" once it has begun.
static void agenda_when(long long left_ms, int lead, WCHAR *out, int cch)
{
    if (left_ms <= 0) { lstrcpynW(out, TX(T_PR_NOW), cch); return; }
    {
        long long m = (left_ms + 59999) / 60000;
        if (m > lead) m = lead;
        _snwprintf(out, (size_t)cch - 1, TX(T_PR_IN_MIN), (int)m);   // N분 뒤
        out[cch - 1] = 0;
    }
}

// UI thread, every 3 s: hands the worker the module state and applies what it found.
static void agenda_ui(void)
{
    BOOL holder = g_active && g_owner && !g_parked && !secretary_presence_hidden();
    BOOL want_cal = g_active && g_cfg.module_calendar, want_weather = g_active && g_cfg.module_weather;
    char city[160] = "";
    LONG gen;
    BOOL wake = FALSE;

    if (!g_ag_ev) return;
    if (g_cfg.weather_city[0])
        WideCharToMultiByte(CP_UTF8, 0, g_cfg.weather_city, -1, city, sizeof(city), NULL, NULL);
    EnterCriticalSection(&g_ag_cs);
    if (g_ag.want_cal != want_cal || g_ag.want_weather != want_weather || g_ag.holder != holder ||
        strcmp(g_ag.city, city) != 0)
        wake = TRUE;
    g_ag.want_cal = want_cal;
    g_ag.want_weather = want_weather;
    g_ag.holder = holder;
    snprintf(g_ag.city, sizeof(g_ag.city), "%s", city);
    gen = g_ag.weather_gen;
    LeaveCriticalSection(&g_ag_cs);
    if (wake) SetEvent(g_ag_ev);

    // the weather: the core's mood and the bubble's header line
    if (!want_weather || !g_cfg.weather_city[0]) {
        if (g_ag_gen_seen != -1) { secretary_set_weather("", NULL); g_ag_gen_seen = -1; }
    } else if (gen != g_ag_gen_seen) {
        char mood[8], text[160];
        WCHAR line[96];
        EnterCriticalSection(&g_ag_cs);
        snprintf(mood, sizeof(mood), "%s", g_ag.mood);
        snprintf(text, sizeof(text), "%s", g_ag.text);
        LeaveCriticalSection(&g_ag_cs);
        line[0] = 0;
        if (g_cfg.weather_line && MultiByteToWideChar(CP_UTF8, 0, text, -1, line, 96) <= 0) line[0] = 0;
        line[95] = 0;
        secretary_set_weather(mood, line);
        g_ag_gen_seen = gen;
    }

    // the schedule card
    if (!want_cal || !holder) {
        if (g_ag_card[0] && !want_cal) { secretary_note_hide(); g_ag_card[0] = 0; }
        return;
    }
    {
        long long now_srv, left;
        AgEvent ev[TP_AG_MAX];
        int n, i, lead = g_cfg.calendar_lead;
        DWORD tick;
        WCHAR when[24], title[128];

        EnterCriticalSection(&g_ag_cs);
        n = g_ag.nev;
        memcpy(ev, g_ag.ev, sizeof(ev[0]) * (size_t)n);
        now_srv = g_ag.srv_now;
        tick = g_ag.srv_tick;
        LeaveCriticalSection(&g_ag_cs);
        if (!now_srv) return;   // nothing read yet
        now_srv += (long long)(DWORD)(GetTickCount() - tick);
        if (g_ag_card[0]) {   // the card on screen: its minutes count down; it goes when the event is long past or dismissed
            left = g_ag_card_start - now_srv;
            if (!secretary_note_shown()) {
                g_ag_card[0] = 0;   // dismissed
            } else if (left < -5 * 60000LL) {
                secretary_note_hide();
                g_ag_card[0] = 0;
            } else {
                for (i = 0; i < n; ++i) {
                    char key[200];
                    agenda_key(key, sizeof(key), ev[i].id, ev[i].start);
                    if (strcmp(key, g_ag_card) == 0) {
                        agenda_when(left, lead, when, 24);
                        MultiByteToWideChar(CP_UTF8, 0, ev[i].title, -1, title, 128);
                        title[127] = 0;
                        secretary_note_show(when, title, SECRETARY_NOTE_ACTION_MS);   // same text: no redraw
                        break;
                    }
                }
            }
            return;
        }
        if (alarm_ringing()) return;   // its card comes when the alarm's is gone
        for (i = 0; i < n; ++i) {
            char key[200];
            agenda_key(key, sizeof(key), ev[i].id, ev[i].start);
            left = ev[i].start - now_srv;
            if (ev[i].seen || agenda_shown_before(key) || left > (long long)lead * 60000 || left < -TP_AG_LATE_MS) continue;
            if (calrem_card_seen(ev[i].title, ev[i].start)) continue;   // the 달력 tab's reminder card for this event was shown (aimon_calrem.c)
            agenda_when(left, lead, when, 24);
            if (MultiByteToWideChar(CP_UTF8, 0, ev[i].title, -1, title, 128) <= 0) title[0] = 0;
            title[127] = 0;
            snprintf(g_ag_shown[g_ag_shown_n], sizeof(g_ag_shown[0]), "%s", key);
            g_ag_shown_n = (g_ag_shown_n + 1) % TP_AG_SHOWN;
            snprintf(g_ag_card, sizeof(g_ag_card), "%s", key);
            g_ag_card_start = ev[i].start;
            calrem_card_mark(ev[i].title, ev[i].start);
            secretary_note_show(when, title, SECRETARY_NOTE_ACTION_MS);
            EnterCriticalSection(&g_ag_cs);
            snprintf(g_ag.ack, sizeof(g_ag.ack), "%s", key);
            LeaveCriticalSection(&g_ag_cs);
            SetEvent(g_ag_ev);
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Input poll: the first real input after >= 5 minutes idle

static DWORD WINAPI poll_worker(LPVOID param)
{
    BOOL long_idle = FALSE;
    DWORD last_touch = 0;
    (void)param;

    while (!stopping()) {
        LASTINPUTINFO lii;
        DWORD idle;
        char key[TP_KEY_MAX];

        if (WaitForSingleObject(g_stop_ev, TP_TICK_MS) != WAIT_TIMEOUT) break;
        if (!get_shared(key, sizeof(key))) { wipe(key, sizeof(key)); long_idle = FALSE; continue; }
        wipe(key, sizeof(key));
        ZeroMemory(&lii, sizeof(lii));
        lii.cbSize = sizeof(lii);
        if (!GetLastInputInfo(&lii)) continue;
        idle = (DWORD)(GetTickCount() - lii.dwTime);
        if (idle >= TP_IDLE_CLAIM_MS) {
            long_idle = TRUE;
        } else if (idle < 2000 && long_idle) {
            long_idle = FALSE;
            if (g_main_wnd) PostMessageW(g_main_wnd, WM_APP_TAILMON_EVENT, TP_EV_INPUT, 0);
        } else if (idle < 2000 && InterlockedCompareExchange(&g_takeable, 0, 0) &&
                   GetTickCount() - last_touch >= TP_TOUCH_GAP_MS) {
            // in use while she is parked (here or on a dark phone) or nobody's: take her now (`wake`)
            last_touch = GetTickCount();
            if (g_main_wnd) PostMessageW(g_main_wnd, WM_APP_TAILMON_EVENT, TP_EV_TOUCH, 0);
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread: applying answers

static void refresh_active(void);

static void summon_fail(const WCHAR *msg)
{
    g_sum_at = 0;
    g_sum_fail_at = GetTickCount() | 1;   // never 0 (= none)
    lstrcpynW(g_sum_msg, msg, (int)(sizeof(g_sum_msg) / sizeof(g_sum_msg[0])));
    app_log(L"tailmon: summon failed: %ls", msg);
}

// The reason a claim sends: "wake" once another device's lease has run out (by this PC's reading of a document that may be
// stale), else the trigger's own reason. A `wake` takes her only from nobody, a parked holder or a lapsed lease, so a claim
// sent on an old document cannot take a lease the other device renewed meanwhile (a phone whose unlock claim landed first:
// "lease" was last caller wins and stole her back). The server still turns it into "first" when nobody held her before.
static const char *claim_reason(const char *fallback)
{
    if (g_other_known && (long)(GetTickCount() - g_other_expire) >= 0) return "wake";
    return fallback;
}

// Released once she is leaving this screen and the presence still waits for this PC. Sent when the teleport out
// starts, not when it ends: the effect is over (360 ms) long before the release's round trip and the next holder's
// long poll let her show there, and the hand-over is that much faster.
static void release_if_due(void)
{
    if (g_release_due && secretary_presence_hidden() && enqueue(TP_CMD_RELEASE, "", 0)) {
        g_release_due = FALSE;
        app_log(L"tailmon: off screen, releasing her to the next holder");
    }
}

// ---------------------------------------------------------------------------
// The relay, UI thread (see the top of this file)

static const char *const RELAY_T[] = {"", "summon", "gone", "cancel"};

static void relay_nonce(char *out, int cch)
{
    static LONG ctr;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    snprintf(out, cch, "%08lx%08lx%04lx", (unsigned long)q.LowPart, (unsigned long)GetTickCount(),
             (unsigned long)InterlockedIncrement(&ctr) & 0xFFFFul);
}

// Queues one message for the relay: {t, to?, by = this PC, k = a nonce (also given back in kout), seq = the presence seq this
// PC knows, re? = the nonce of the summon a `gone` / `cancel` answers, parked?, state? = a `gone`'s core state JSON object,
// left out when the whole message would pass the relay's 512 bytes}.
// Dropped quietly without a channel secret (not known yet, an old server) or a full queue.
static void relay_send(int type, const char *to, BOOL parked, const char *re, const char *state, char *kout)
{
    char chan[65], k[40];
    Buf b = {0};
    BOOL queued = FALSE;
    size_t mstart;

    if (kout) kout[0] = 0;
    if (!g_inited || !g_active || type < TP_RM_SUMMON || type > TP_RM_CANCEL || !relay_secret_get(chan)) return;
    relay_nonce(k, sizeof(k));
    if (kout) snprintf(kout, 40, "%s", k);
    buf_str(&b, "{\"ch\":");
    buf_json(&b, chan);
    buf_str(&b, ",\"m\":");
    mstart = b.len;
    buf_str(&b, "{\"t\":");
    buf_json(&b, RELAY_T[type]);
    if (to && to[0]) { buf_str(&b, ",\"to\":"); buf_json(&b, to); }
    buf_str(&b, ",\"by\":");
    buf_json(&b, g_me);
    buf_str(&b, ",\"k\":");
    buf_json(&b, k);
    buf_str(&b, ",\"seq\":");
    buf_num(&b, g_seq);
    if (re && re[0]) { buf_str(&b, ",\"re\":"); buf_json(&b, re); }
    if (parked) buf_str(&b, ",\"parked\":true");
    // her state rides on a `gone`, so nothing since the last renew is lost; whole-message limit of web/relay.py MAX_MSG
    if (state && state[0] == '{' && !b.failed && b.len - mstart + 9 + strlen(state) + 1 <= TP_RELAY_MAX_MSG) {
        buf_str(&b, ",\"state\":");
        buf_str(&b, state);
    }
    buf_str(&b, "}}");
    wipe(chan, sizeof(chan));
    if (!b.failed && b.p) {
        EnterCriticalSection(&g_rq_cs);
        if (g_rqcount < TP_RELAY_Q) {
            g_rq[g_rqtail] = b.p;
            g_rqtail = (g_rqtail + 1) % TP_RELAY_Q;
            ++g_rqcount;
            queued = TRUE;
        }
        LeaveCriticalSection(&g_rq_cs);
    }
    if (queued) { if (g_rs_ev) SetEvent(g_rs_ev); }
    else if (b.p) { wipe(b.p, b.len); free(b.p); }
}

// An app message (aimon_handoff.c): m = {fields..., to?, by = this PC, k = a nonce}. `fields` are JSON members without the braces
// (`"t":"clip","x":"..."`); at most TP_APP_MAX bytes in all. FALSE: no channel, not signed in, a full queue or too long (the caller
// sends a parcel instead). Queued like relay_send: the send worker posts it; a failed send is not retried.
BOOL tailmon_relay_app(const char *to, const char *fields)
{
    char chan[65], k[40];
    Buf b = {0}, m = {0};
    BOOL queued = FALSE;

    if (!g_inited || !g_active || !fields || !fields[0] || !relay_secret_get(chan)) return FALSE;
    relay_nonce(k, sizeof(k));
    buf_str(&m, "{");
    buf_str(&m, fields);
    if (to && to[0]) { buf_str(&m, ",\"to\":"); buf_json(&m, to); }
    buf_str(&m, ",\"by\":");
    buf_json(&m, g_me);
    buf_str(&m, ",\"k\":");
    buf_json(&m, k);
    buf_str(&m, "}");
    if (m.failed || !m.p || m.len > TP_APP_MAX) {
        wipe(chan, sizeof(chan));
        if (m.p) free(m.p);
        return FALSE;
    }
    buf_str(&b, "{\"ch\":");
    buf_json(&b, chan);
    buf_str(&b, ",\"m\":");
    buf_str(&b, m.p);
    buf_str(&b, "}");
    free(m.p);
    wipe(chan, sizeof(chan));
    if (!b.failed && b.p) {
        EnterCriticalSection(&g_rq_cs);
        if (g_rqcount < TP_RELAY_Q) {
            g_rq[g_rqtail] = b.p;
            g_rqtail = (g_rqtail + 1) % TP_RELAY_Q;
            ++g_rqcount;
            queued = TRUE;
        }
        LeaveCriticalSection(&g_rq_cs);
    }
    if (queued) { if (g_rs_ev) SetEvent(g_rs_ev); }
    else if (b.p) { wipe(b.p, b.len); free(b.p); }
    return queued;
}

// Hidden for a relay `summon` and waiting for this server to move her: no arrival from a renew until TP_HOLD_MS is over.
static BOOL hold_active(void)
{
    // the hold's 15 s can run out while the dismiss still waits in the queue (미나미's review); a minute at most, so a
    // dismiss whose result never comes back (dropped with the key) cannot keep her hidden for good
    if (g_dismissing && GetTickCount() - g_dismiss_at < 60000) return TRUE;
    g_dismissing = FALSE;
    if (!g_hold_until) return FALSE;
    if ((long)(GetTickCount() - g_hold_until) >= 0) { g_hold_until = 0; return FALSE; }
    return TRUE;
}

// A relay message is accepted once: its sender and nonce go into a ring of the last TP_RELAY_SEEN.
static BOOL relay_seen_add(const TpResult *r)
{
    char id[TP_OWNER_MAX + 41];   // rby, "/" and rk whole (newer GCC checks the sizes: -Werror=format-truncation)
    int i;
    snprintf(id, sizeof(id), "%s/%s", r->rby, r->rk);
    for (i = 0; i < TP_RELAY_SEEN; ++i)
        if (strcmp(g_seen[i], id) == 0) return FALSE;
    snprintf(g_seen[g_seen_n], sizeof(g_seen[0]), "%s", id);
    g_seen_n = (g_seen_n + 1) % TP_RELAY_SEEN;
    return TRUE;
}

// A summon of this PC that failed at the server: its `gone`, if it is still on its way, must not show her.
static BOOL summon_cancelled(const char *re)
{
    int i;
    for (i = 0; re && re[0] && i < 4; ++i)
        if (strcmp(g_cancelled[i], re) == 0) return TRUE;
    return FALSE;
}

static void relay_cancel_own(void)
{
    if (g_sum_k[0]) {
        snprintf(g_cancelled[g_cancelled_n], sizeof(g_cancelled[0]), "%s", g_sum_k);
        g_cancelled_n = (g_cancelled_n + 1) % 4;
    }
    relay_send(TP_RM_CANCEL, g_me, FALSE, g_sum_k, NULL, NULL);
}

static void relay_on_msg(const TpResult *r)
{
    BOOL from_known, free_known;
    LASTINPUTINFO lii = {sizeof(lii), 0};
    char state[TP_RELAY_MAX_MSG];
    int sn;
    BOOL holding_for, pend, was_hidden;

    if (r->rt == TP_RM_UPDATE) { update_relay_hint(); return; }   // a new PC build is out (not presence: no sender, nothing to accept once)
    if (!g_active || !g_got_reply || !r->rby[0] || strcmp(r->rby, g_me) == 0) return;
    if (!relay_seen_add(r)) return;
    switch (r->rt) {
    case TP_RM_SUMMON:
        // She is shown here and someone asked for her at another device of the account: walk off now, tell the target,
        // and stay hidden until this server moves her (its answer reaches this PC's long poll) or TP_HOLD_MS is over.
        // Also a PC that shows her ahead of its own claim (a phone parked her, this PC in use took her at once: g_prov or a
        // claim pending) and is not her owner yet: the phone turning on asks for her back, and she must not stay on two screens.
        // Hidden with its wake still in flight (a parked holder, no drawing ahead): the summon sets the hold at once, so the
        // granted wake answer cannot draw her, and says gone (true: she is not on this screen), no leave and no state.
        pend = (long)(GetTickCount() - g_pending_until) < 0;
        if (!r->rto[0] || strcmp(r->rto, g_me) == 0 ||
            (secretary_presence_hidden() ? !(pend && !g_hold_until) : !(g_owner || g_prov || pend)) ||
            r->seq < g_seq - (g_owner ? (g_took_from[0] && strcmp(g_took_from, r->rby) == 0 && g_took_seq == g_seq ? 1 : 0) : 1)) break;
        app_log(L"tailmon: %hs asked for her at %hs, leaving now", r->rby, r->rto);
        was_hidden = secretary_presence_hidden();
        sn = was_hidden ? 0 : secretary_presence_state(state, (int)sizeof(state) - 1);   // before she leaves: what she is doing now
        if (sn <= 0 || sn >= (int)sizeof(state)) sn = 0;   // none, or too long for the relay: the target uses the server's copy
        state[sn] = 0;
        g_hold_until = (GetTickCount() + TP_HOLD_MS) | 1;
        g_hold_keep = was_hidden;
        g_hold_seq = g_seq;
        snprintf(g_hold_to, sizeof(g_hold_to), "%s", r->rto);
        snprintf(g_hold_re, sizeof(g_hold_re), "%s", r->rk);
        g_pending_until = GetTickCount();
        g_prov = FALSE;
        if (!was_hidden) {
            secretary_presence_leave(TRUE);
            tailmon_presence_menu_changed();
        }
        relay_send(TP_RM_GONE, r->rto, FALSE, r->rk, state, NULL);
        break;
    case TP_RM_GONE:
        // Only the device last known as her holder (or anyone when she was nobody's) may say she is gone, and not
        // about a presence older than the one this PC knows (one older when this PC is already named: the summon
        // that named it made the next seq).
        from_known = g_known_dev[0] && strcmp(g_known_dev, r->rby) == 0;
        free_known = !g_owner && g_known_free;
        // hidden for this very device's summon (g_hold_to) and it goes dark again within the hold (phone on, then off):
        // she is takeable now, not after the 15 s; the server may not have moved her to it yet (g_owner still TRUE)
        holding_for = r->rparked && g_hold_until && g_hold_to[0] && strcmp(g_hold_to, r->rby) == 0;
        if (!secretary_presence_hidden() || r->seq < g_seq - (g_owner ? 1 : 0) || !(from_known || free_known || holding_for)) break;
        if (r->rparked) {
            // a holder went dark (sleep, lock, display off, phone screen off): a PC in use takes her at once, as it
            // does for a parked holder it learns of from the server (the `wake` claim confirms or sends her back; it is
            // refused while that device holds a live lease, so a later screen-on there wins)
            if ((g_owner && !holding_for) || input_session_away() || !GetLastInputInfo(&lii) || GetTickCount() - lii.dwTime >= 60000) break;
            InterlockedExchange(&g_takeable, 1);
            if (holding_for) {
                // The park may be older than a newer screen-on there (same seq, no filter rejects it): no provisional
                // redraw, only the authoritative `wake`; the hold ends so its answer may show her (refused: the phone's)
                g_hold_until = 0;
                enqueue(TP_CMD_CLAIM, "wake", 0);
            } else {
                // a parked holder: wake only, no drawing ahead (P7); a summon meanwhile finds her pending (P8)
                g_pending_until = GetTickCount() + TP_PENDING_MS;
                enqueue(TP_CMD_CLAIM, "wake", 0);
            }
            if (holding_for) g_pending_until = GetTickCount() + TP_PENDING_MS;
        } else if (r->rto[0] && strcmp(r->rto, g_me) == 0 && g_sum_k[0] &&
                   strcmp(r->rre, g_sum_k) == 0 && !summon_cancelled(r->rre)) {
            enqueue_get();   // the server must confirm the holder's release before arrival
        }
        break;
    case TP_RM_APP:
        // clip, notif, find ...: for this PC (`to`, or nobody in particular), acted on by aimon_handoff.c
        if (!r->rto[0] || strcmp(r->rto, g_me) == 0) handoff_relay_msg(r->raw);
        break;
    case TP_RM_CANCEL:
        // the summon failed at the server: shown again through the normal path, a renew that confirms her
        if (g_hold_until && (r->rre[0] ? strcmp(r->rre, g_hold_re) == 0 : strcmp(r->rto, g_hold_to) == 0)) {
            g_hold_until = 0;
            app_log(L"tailmon: the summon was cancelled, confirming her here");
            if (g_owner && !g_parked && !g_renew_busy && enqueue(TP_CMD_RENEW, "", g_seq)) {
                g_renew_busy = TRUE;
                g_last_renew = GetTickCount();
            }
        }
        break;
    default:
        break;
    }
}

static void apply_doc(TpResult *r, const char *where)
{
    BOOL owner_me = r->has_owner && strcmp(r->owner, g_me) == 0;
    BOOL from_me = r->has_from && strcmp(r->from, g_me) == 0;
    BOOL first_claim = g_boot_pending && g_active && !r->has_owner;
    LASTINPUTINFO lii = {sizeof(lii), 0};
    BOOL in_use = GetLastInputInfo(&lii) && GetTickCount() - lii.dwTime < 60000;
    // nobody shows her elsewhere and this PC may take her: never while she is sent away (소환 해제, `away`): then only a
    // 소환 brings her, so she is not takeable, not shown ahead of a claim and not kept on a claim's word
    BOOL free_doc = !r->away && (!r->has_owner || r->parked || r->lease <= r->nowms);
    BOOL pending = (long)(GetTickCount() - g_pending_until) < 0;
    char prev_dev[TP_OWNER_MAX];

    // an answer the server wrote before the last applied one (a long poll and a claim crossing) is old news, and so is one
    // of the same millisecond with a lower seq (a renew answered in the dismiss's millisecond came back after it)
    if (r->nowms > 0 && (r->nowms < g_doc_now || (r->nowms == g_doc_now && r->seq < g_seq))) return;
    // shown on a relay word ahead of the server: a long-poll answer that is not newer than the presence she was shown
    // on and still names the holder is older than the summon, not a refusal
    if (g_prov && (long)(GetTickCount() - g_pending_until) >= 0) g_prov = FALSE;
    if (g_prov && r->kind == TP_RES_GET && !owner_me && (r->seq < g_prov_base || (r->seq == g_prov_base && !free_doc))) return;
    if (r->nowms > 0) g_doc_now = r->nowms;
    parcel_bag(r->bag);   // before she may arrive below: the teleport in shows the bag
    InterlockedExchange(&g_takeable, g_active && (owner_me ? r->parked : free_doc));
    if (!owner_me) {
        g_doc_has_state = r->has_state;
        if (r->has_state) memcpy(g_doc_state, r->state, sizeof(g_doc_state));
    }
    g_got_reply = TRUE;
    snprintf(prev_dev, sizeof(prev_dev), "%s", g_prov && g_prov_from[0] ? g_prov_from : g_known_dev);   // who held her before this answer
    if (owner_me) {   // the device that may still show her: from while she is not clear, else the owner (the relay's `gone` is believed from it)
        snprintf(g_known_dev, sizeof(g_known_dev), "%s", r->has_from && !r->clear ? r->from : "");
        g_known_free = FALSE;
    } else {
        snprintf(g_known_dev, sizeof(g_known_dev), "%s", r->has_owner ? r->owner : "");
        g_known_free = free_doc;
    }
    if (g_boot_pending) g_boot_pending = FALSE;
    g_last_ok = GetTickCount();
    if (r->kind == TP_RES_CLAIM || r->kind == TP_RES_SEND || r->kind == TP_RES_SUMMON) g_last_renew = g_last_ok;
    if (!owner_me || r->seq != g_seq) g_lease_hidden = FALSE;
    if (owner_me && r->seq != g_seq) {   // this PC just took her: from whom, at which seq (a summon from that device made just before it may still arrive)
        g_took_seq = r->seq;
        // the document drops `from` for a parked or lapsed holder (a wake claim): then the device this PC knew as her holder
        // (or showed her on the word of) is the one; only a step of one seq counts (S -> S+1, nothing in between unseen)
        snprintf(g_took_from, sizeof(g_took_from), "%s", r->has_from ? r->from : r->seq == g_seq + 1 ? prev_dev : "");
    }
    g_seq = r->seq;
    g_own_at = owner_me ? r->own_at : 0;
    g_has_owner = r->has_owner;
    if (r->exp >= 0) g_exp = (int)(r->exp > 2000000000 ? 2000000000 : r->exp);
    g_release_due = from_me && !r->released && !owner_me;
    if (!g_active) return;

    if (owner_me && (r->parked || g_parked)) {
        // Parked here (sleep, lock, display off): hidden, no renews, until a claim from this PC takes her again. A
        // claim answer that is no longer parked ends it; an older answer still in flight does not show her.
        g_owner = TRUE;
        g_other_known = FALSE;
        g_other_expire = 0;
        if (r->parked || r->kind != TP_RES_CLAIM) {
            // Parked here: she stays drawn (the screen is dark or locked) and no exp counts, until a claim from this PC
            // takes the lease back or another device takes her (she teleports out then).
            g_parked = TRUE;
            g_valid = FALSE;
            g_lease_hidden = FALSE;
            return;
        }
        g_parked = FALSE;
    }
    if (owner_me) {
        long long left = r->lease - r->nowms - TP_LEASE_MARGIN;
        if (!g_owner) app_log(L"tailmon: this PC holds her (%hs)", where);
        g_owner = TRUE;
        g_other_known = FALSE;
        g_other_expire = 0;
        g_clear = r->clear;
        if (g_prov && r->seq > g_prov_base) {
            if (r->clear) {
                g_prov = FALSE;   // confirmed: the holder released her
            } else if (!secretary_presence_hidden() && r->has_from && strcmp(r->from, g_prov_from) != 0) {
                // she was shown on the word of one device while this server waits for another to let her go
                app_log(L"tailmon: shown on %hs's word, but the server waits for %hs: hiding", g_prov_from, r->from);
                g_prov = FALSE;
                g_pending_until = GetTickCount();
                secretary_presence_leave(TRUE);
                tailmon_presence_menu_changed();
                return;
            }
        }
        if (left > 0) {
            g_valid = TRUE;
            g_valid_until = r->sent + (DWORD)(left > 0x7FFFFFFF ? 0x7FFFFFFF : left);
        }
        if (g_clear && g_valid && r->own_at <= 0 && !g_renew_busy && !g_parked) {
            g_renew_busy = enqueue(TP_CMD_RENEW, "", g_seq);
            if (g_renew_busy) g_last_renew = GetTickCount();
        }
        if (!(InterlockedCompareExchange(&g_net_down, 0, 0) & 1) && r->own_at > 0 &&
            g_clear && g_valid && (long)(GetTickCount() - g_valid_until) < 0 && secretary_presence_hidden() && !hold_active()) {
            app_log(g_lease_hidden ? L"tailmon: lease confirmed, resuming in place (%hs)"
                                   : L"tailmon: arrive from %hs", where);
            BOOL teleport = !g_lease_hidden;
            secretary_presence_arrive(r->has_state ? r->state : NULL, teleport);
            // handed over with a file sent to this PC alone (an aimon_snap.c / aimon_handoff.c file): the bag off, and it is read now
            if (teleport && r->parcel[0] && !secretary_presence_hidden()) parcel_arrival(r->parcel);
            g_lease_hidden = FALSE;
            tailmon_presence_menu_changed();
        } else if (!g_clear && secretary_presence_hidden()) {
            app_log(L"tailmon: hers, waiting for %hs to let her go", r->has_from ? r->from : "?");
        }
        return;
    }
    if (g_owner) app_log(L"tailmon: %hs holds her now (%hs)", r->has_owner ? r->owner : "nobody", where);
    g_owner = FALSE;
    // the server moved her: the hold is served. A hold set while a wake was in flight (g_hold_keep) guards against that wake being
    // granted, which only a free document allows: it is served by a document of a live holder past the hold's seq, never by an older
    // one or a free one (the phone's parked `gone` beats its own document S here: g_hold_seq can still be S-1)
    if (!(g_hold_keep && (r->seq <= g_hold_seq || free_doc))) g_hold_until = 0;
    g_parked = FALSE;
    g_clear = FALSE;
    g_valid = FALSE;
    // Shown ahead of this PC's claim: a doc that still says she is free is older than the claim; keep her.
    if (!secretary_presence_hidden() && !(pending && free_doc)) {
        app_log(L"tailmon: leave");
        g_prov = FALSE;
        g_pending_until = GetTickCount();
        secretary_presence_leave(TRUE);
        tailmon_presence_menu_changed();
    }
    release_if_due();
    if (pending && free_doc) return;   // the claim is on its way
    if (!r->has_owner) {
        g_other_known = FALSE;
        g_other_expire = 0;
        // Nobody holds her: this PC takes her on start, or when it is in use. Sent away (소환 해제): she stays away, on a
        // start too, until the summon icon (or 소환 anywhere) asks for her; the server refuses every claim meanwhile.
        if (!r->away && (first_claim || in_use)) { enqueue(TP_CMD_CLAIM, "wake", 0); }   // `wake`: nobody's now, and only if still so
        return;
    }
    g_other_known = TRUE;
    if (r->lease > r->nowms) {
        long long left = r->lease - r->nowms;
        g_other_expire = GetTickCount() + (DWORD)(left > 0 ? left : 0);
    } else {
        g_other_expire = GetTickCount();
        // An expired lease is taken only by a device in use; else the next claim trigger does it.
        if (in_use) {
            app_log(L"tailmon: %hs %hs, claiming", r->owner, r->parked ? "parked her" : "let the lease run out");
            enqueue(TP_CMD_CLAIM, "wake", 0);   // not "lease": last caller wins, and this document may be older than the other device's claim
        }
    }
}

// ---------------------------------------------------------------------------
// For aimon_parcel.c: calls on the workers' own connections, the JSON reader, parcelReady

BOOL tailmon_presence_holds(void)
{
    return g_active && g_owner && !g_parked && !secretary_presence_hidden();
}

BOOL tailmon_shared_active(void)
{
    BOOL active;
    EnterCriticalSection(&g_key_cs);
    active = g_shared_active;
    LeaveCriticalSection(&g_key_cs);
    return active;
}

const char *tailmon_jfind(const char *obj, const char *key) { return jfind(obj, key); }
const char *tailmon_jskip(const char *value) { return jskip(value); }
const char *tailmon_jstr(const char *value, AimonBuf *out) { return jstr(value, out); }
long long tailmon_jnum(const char *value) { return parse_ll(value); }

// Guard process only. The caller stops and joins the alarm worker before transport_stop.
BOOL tailmon_alarm_transport_start(void)
{
    if (g_inited || g_alarm_only) return FALSE;
    InitializeCriticalSection(&g_h_cs);
    ZeroMemory(g_pzh, sizeof(g_pzh));
    g_h_stop = FALSE;
    g_stopping = 0;
    g_alarm_only = TRUE;
    return TRUE;
}

typedef struct { HANDLE ready; HINTERNET list[TP_CLOSE_MAX + 1]; } AlarmClose;
static DWORD WINAPI alarm_close_thread(LPVOID arg)
{
    AlarmClose *c = (AlarmClose *)arg;
    int i;
    WaitForSingleObject(c->ready, INFINITE);
    CloseHandle(c->ready);
    for (i = 0; c->list[i]; ++i) InternetCloseHandle(c->list[i]);
    free(c);
    return 0;
}

// Abort a guard call on a closer thread before joining its alarm worker; WinINet close can block.
void tailmon_alarm_transport_stop_begin(void)
{
    AlarmClose *c;
    HANDLE closer;
    int i, n = 0;
    if (!g_alarm_only) return;
    InterlockedExchange(&g_stopping, 1);
    EnterCriticalSection(&g_h_cs);
    g_h_stop = TRUE;
    LeaveCriticalSection(&g_h_cs);
    c = (AlarmClose *)calloc(1, sizeof(*c));
    if (!c) return;  // the worker keeps its handles and timeouts
    c->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!c->ready) { free(c); return; }
    closer = CreateThread(NULL, 0, alarm_close_thread, c, 0, NULL);
    if (!closer) { CloseHandle(c->ready); free(c); return; }
    CloseHandle(closer);
    EnterCriticalSection(&g_h_cs);
    for (i = 0; i < TP_PARCEL_SLOTS; ++i) n = take_locked(&g_pzh[i], c->list, n);
    LeaveCriticalSection(&g_h_cs);
    SetEvent(c->ready);
}

void tailmon_alarm_transport_stop(void)
{
    if (!g_alarm_only) return;
    g_alarm_only = FALSE;
    DeleteCriticalSection(&g_h_cs);
}

char *tailmon_call(const char *fn, const char *args_json, int slot, char *why, int cch)
{
    char key[TP_KEY_MAX], *resp, *out = NULL;
    const char *v, *e;
    Buf body = {0};

    why[0] = 0;
    if ((!g_inited && !g_alarm_only) || stopping() || slot < 0 || slot >= TP_PARCEL_SLOTS) { snprintf(why, cch, "stopping"); return NULL; }
    if (g_alarm_only) {
        AimonId id;
        BOOL have = aimon_identity(&id) && id.email[0] && id.account[0] && strlen(id.key) < sizeof(key);
        if (have) snprintf(key, sizeof(key), "%s", id.key); else key[0] = 0;
        wipe(&id, sizeof(id));
        if (!have) { wipe(key, sizeof(key)); snprintf(why, cch, "no key"); return NULL; }
    } else if (!get_shared(key, sizeof(key))) { wipe(key, sizeof(key)); snprintf(why, cch, "no key"); return NULL; }
    buf_str(&body, "{\"l\":\"");
    buf_str(&body, text_lang_code());
    buf_str(&body, "\",\"fn\":");
    buf_json(&body, fn);
    buf_str(&body, ",\"args\":[");
    buf_str(&body, args_json ? args_json : "");
    buf_str(&body, "],\"t\":");
    buf_json(&body, key);
    buf_str(&body, "}");
    wipe(key, sizeof(key));
    if (body.failed) { if (body.p) wipe(body.p, body.len); free(body.p); snprintf(why, cch, "out of memory"); return NULL; }
    resp = zpost(body.p, TP_CMD_TIMEOUT, &g_pzh[slot], why, cch);
    wipe(body.p, body.len);
    free(body.p);
    if (!resp) { if (!why[0]) snprintf(why, cch, "no answer"); return NULL; }
    v = zresult(resp, why, cch);
    if (v && (e = jskip(v)) != NULL && e > v) {
        out = (char *)malloc((size_t)(e - v) + 1);
        if (out) { memcpy(out, v, (size_t)(e - v)); out[e - v] = 0; }
        else snprintf(why, cch, "out of memory");
    } else if (!why[0]) {
        snprintf(why, cch, "bad answer");
    }
    free(resp);
    return out;
}

void tailmon_presence_refresh(void)
{
    if (g_active) enqueue_get();
}

// parcelReady for an uploaded file; only the last file of a batch carries her, and only while this PC still holds her.
BOOL tailmon_parcel_ready(const char *id, BOOL last)
{
    BOOL ok;
    if (!g_active || !id || strlen(id) >= sizeof(((TpCmd *)0)->reason)) return FALSE;
    g_pc_last = last;
    g_pc_carry = last && tailmon_presence_holds();
    ok = enqueue(TP_CMD_PARCEL, id, 0);
    g_pc_last = g_pc_carry = FALSE;
    return ok;
}

// The server call a result answers, for the log.
static const char *res_name(int kind)
{
    switch (kind) {
    case TP_RES_CLAIM: return "claim";
    case TP_RES_RENEW: return "renew";
    case TP_RES_SEND: return "send";
    case TP_RES_SUMMON: return "summon";
    case TP_RES_RELEASE: return "release";
    case TP_RES_PARK: return "park";
    case TP_RES_DISMISS: return "dismiss";
    case TP_RES_PUT: return "put";
    case TP_RES_PARCEL: return "parcelReady";
    case TP_RES_GET: return "presence";
    default: return "call";
    }
}

// The server did not take the 소환 해제 (offline, signed out): she is still this PC's, so she comes back at once and says so.
static void dismiss_failed(BOOL answered)
{
    if (!answered) {   // lost on the way, maybe after the server took it: she stays hidden until a presence answer says
        app_log(L"tailmon: the dismiss got no answer, asking the server whether it went through");
        g_dismiss_check = TRUE;
        g_hold_until = (GetTickCount() + TP_HOLD_MS) | 1;
        g_hold_keep = FALSE;
        enqueue_get();
        return;
    }
    g_hold_until = 0;
    tray_balloon(TX(T_SEC_TITLE), TX(T_PR_DISMISS_FAIL));
    if (g_active && g_owner && !g_parked && g_clear && g_valid && g_own_at > 0 &&
        !(InterlockedCompareExchange(&g_net_down, 0, 0) & 1) && (long)(GetTickCount() - g_valid_until) < 0 &&
        secretary_presence_hidden()) {
        app_log(L"tailmon: the dismiss did not reach the server, showing her again");
        secretary_presence_arrive(NULL, TRUE);
        tailmon_presence_menu_changed();
    } else {
        enqueue_get();   // the lease ran short meanwhile: the next answer that confirms her shows her
    }
}

void tailmon_presence_on_done(LPARAM lp)
{
    TpResult *r = (TpResult *)lp;

    if (!r) return;
    if (r->kind == TP_RES_RENEW) g_renew_busy = FALSE;
    if (!r->ok) {
        app_log(L"tailmon: %hs failed: %hs", res_name(r->kind), r->why[0] ? r->why : "no reason");
        if (r->shown > 0) shown_keep(r->shown);   // the server did not take it: it is sent with the next renew
        // a lost renew is tried again in TP_RENEW_RETRY_MS, not at the next 30 s turn
        if (r->kind == TP_RES_RENEW) g_last_renew = GetTickCount() - TP_RENEW_MS + TP_RENEW_RETRY_MS;
        if (r->kind == TP_RES_PUT) { g_menu_pending = FALSE; free(g_menu_last); g_menu_last = NULL; }
        if (r->kind == TP_RES_PARCEL && r->plast) parcel_delivery("", TRUE, r->why);
        if (r->kind == TP_RES_RELEASE) g_release_due = TRUE;   // the next answer or offscreen tries again
        if (r->kind == TP_RES_DISMISS) { g_dismissing = FALSE; dismiss_failed(r->answered); }
        if (r->kind == TP_RES_SUMMON) {
            // the server refused (or never answered) the summon the relay already announced: tell the others and take
            // back what was shown ahead of it, unless a presence has named this PC meanwhile
            relay_cancel_own();
            if (g_prov && !g_owner && !secretary_presence_hidden()) {
                app_log(L"tailmon: the summon failed, hiding what was shown ahead");
                g_prov = FALSE;
                g_pending_until = GetTickCount();
                secretary_presence_leave(TRUE);
                tailmon_presence_menu_changed();
            }
        }
        if (g_sum_at && (r->kind == TP_RES_SUMMON || r->kind == TP_RES_CLAIM)) {   // the widget says why
            summon_fail(strstr(r->why, "offline") ? TX(T_PR_OFFLINE) :
                        strstr(r->why, "moved:") ? TX(T_PR_MOVED) :   // Apps Script is frozen for the move to the VM: no sign-out, the next call retries
                        strstr(r->why, "auth:") || strstr(r->why, "login:") ? TX(T_PR_NEED_LOGIN) :
                        TX(T_PR_NO_CONNECT));
        }
        free(r);
        return;
    }
    if (g_dismiss_check && (r->kind == TP_RES_GET || r->kind == TP_RES_RENEW || r->kind == TP_RES_CLAIM)) {
        // a dismiss that got no answer (dismiss_failed): this answer says whether the server took it
        g_dismiss_check = FALSE;
        if (!r->away && r->has_owner && strcmp(r->owner, g_me) == 0) {   // it did not: she comes back (apply_doc below)
            app_log(L"tailmon: the dismiss did not reach the server, showing her again");
            g_hold_until = 0;
            tray_balloon(TX(T_SEC_TITLE), TX(T_PR_DISMISS_FAIL));
        }
    }
    switch (r->kind) {
    case TP_RES_CLAIM:
        apply_doc(r, "claim");
        break;
    case TP_RES_RENEW:
        apply_doc(r, "renew");
        break;
    case TP_RES_SEND:
        if (r->has_owner && strcmp(r->owner, g_me) == 0) {
            app_log(L"tailmon: no phone to send her to");
            tray_balloon(TX(T_PR_SEND_TITLE),
                         TX(T_PR_NO_PHONE));
        }
        apply_doc(r, "send");
        break;
    case TP_RES_SUMMON:
        apply_doc(r, "summon");
        break;
    case TP_RES_PARCEL:
        // moved: she is the receiver's now, apply_doc walks her out (the core keeps the bag through the leave); offline and
        // kept leave the presence as it was
        apply_doc(r, "parcel");
        if (r->plast) parcel_delivery(r->delivery, FALSE, "");
        break;
    case TP_RES_RELEASE:
        apply_doc(r, "release");
        break;
    case TP_RES_PARK:
        app_log(L"tailmon: parked for the next device");
        apply_doc(r, "park");
        break;
    case TP_RES_DISMISS:
        g_dismissing = FALSE;
        // still this PC's (an answer older than the request cannot be; a server from before `dismiss` errors): show her again
        if (r->has_owner && strcmp(r->owner, g_me) == 0) g_hold_until = 0;
        else app_log(L"tailmon: dismissed (sent away): the summon icon brings her back");
        apply_doc(r, "dismiss");
        break;
    case TP_RES_PUT:
        g_menu_pending = FALSE;
        break;
    case TP_RES_RELAY:
        relay_on_msg(r);
        break;
    case TP_RES_COMMAND:
        app_log(L"aimon: web command %d", r->item);
        if (!tray_remote_command(r->item)) app_log(L"aimon: web command %d is not in the menu now", r->item);
        tailmon_presence_menu_changed();
        break;
    case TP_RES_NET:
        tailmon_presence_on_timer();   // start the offline grace on the UI thread
        break;
    case TP_RES_TICK:
        enqueue_get();
        break;
    case TP_RES_SLOTS:
        zsync_kick();
        break;
    case TP_RES_FORM:
        aimon_form_refresh();
        break;
    default:
        apply_doc(r, "change");
        break;
    }
    free(r);
}

// ---------------------------------------------------------------------------
// UI thread: settings, start and stop

// Asks whoami for the active Aimon's form (docs/SPECIES.md 8); aimon_packs.c then fetches that form's pack. An egg
// hatches and a baby evolves as exp grows, so the timer re-reads it; throttled so a fast answer does not loop.
static void refresh_form(void)
{
    if (!g_active) return;
    g_last_form = GetTickCount();
    g_form_exp = g_exp;   // the exp this read sees; a later change may hatch or evolve the pet
    aimon_form_refresh();
}

static void refresh_active(void)
{
    char key[TP_KEY_MAX];
    BOOL present = read_key(key, sizeof(key)) && aimon_signed_in();
    BOOL want = present && g_cfg.secretary_enabled;   // cross_device is retired: always one device at a time
    BOOL changed;

    changed = (want != g_active) || (present != g_key_present) ||
              (present && strcmp(key, g_key) != 0);

    wipe(g_key, sizeof(g_key));
    if (present) snprintf(g_key, sizeof(g_key), "%s", key);
    g_key_present = present;
    g_active = want;
    set_shared(want, want ? key : "");
    wipe(key, sizeof(key));

    if (changed) {
        app_log(L"tailmon: %hs", want ? "on" : present ? "off" : "off (not signed in with Google)");
        g_owner = g_clear = g_valid = g_lease_hidden = FALSE;
        g_prov = FALSE;
        g_hold_until = 0;
        g_dismissing = g_dismiss_check = FALSE;   // a queued dismiss went with the key (cmd_worker drops it)
        free(g_menu_last);
        g_menu_last = NULL;
        if (!want) secretary_presence_leave(FALSE);   // not signed in: she is not shown at all
        if (want) {
            if (!g_got_reply) enqueue_get();
            else if (!g_owner) enqueue(TP_CMD_CLAIM, claim_reason("first"), 0);
        }
    }
}

void tailmon_presence_start(void)
{
    if (g_inited) return;
    g_me[0] = 0;

    InitializeCriticalSection(&g_key_cs);
    InitializeCriticalSection(&g_cmd_cs);
    InitializeCriticalSection(&g_h_cs);
    InitializeCriticalSection(&g_rq_cs);
    ZeroMemory(&g_ch, sizeof(g_ch));
    ZeroMemory(&g_wh, sizeof(g_wh));
    ZeroMemory(&g_rwh, sizeof(g_rwh));
    ZeroMemory(&g_rsh, sizeof(g_rsh));
    ZeroMemory(&g_rzh, sizeof(g_rzh));
    ZeroMemory(&g_azh, sizeof(g_azh));
    ZeroMemory(&g_czh, sizeof(g_czh));
    InitializeCriticalSection(&g_ag_cs);
    ZeroMemory(&g_ag, sizeof(g_ag));
    ZeroMemory(g_ag_shown, sizeof(g_ag_shown));
    g_ag_shown_n = 0;
    g_ag_card[0] = 0;
    g_ag_gen_seen = 0;
    g_ag_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_rqhead = g_rqtail = g_rqcount = 0;
    g_rs_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_prov = FALSE;
    g_hold_until = 0;
    g_known_dev[0] = 0;
    g_known_free = FALSE;
    g_sum_k[0] = 0;
    g_cancelled_n = 0;
    ZeroMemory(g_cancelled, sizeof(g_cancelled));
    g_seen_n = 0;
    ZeroMemory(g_seen, sizeof(g_seen));
    g_stopping = 0;
    g_h_stop = FALSE;
    g_qhead = g_qtail = g_qcount = 0;
    g_cmd_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_inited = TRUE;

    if (g_cmd_ev && g_stop_ev) {
        g_cmd_thread = CreateThread(NULL, 0, cmd_worker, NULL, 0, NULL);
        g_wait_thread = CreateThread(NULL, 0, wait_worker, NULL, 0, NULL);
        g_link_thread = CreateThread(NULL, 0, link_worker, NULL, 0, NULL);
        g_poll_thread = CreateThread(NULL, 0, poll_worker, NULL, 0, NULL);
        if (g_rs_ev) {
            g_rwait_thread = CreateThread(NULL, 0, relay_wait_worker, NULL, 0, NULL);
            g_rsend_thread = CreateThread(NULL, 0, relay_send_worker, NULL, 0, NULL);
        }
        if (g_ag_ev) g_ag_thread = CreateThread(NULL, 0, agenda_worker, NULL, 0, NULL);
    }
    parcel_start();
    handoff_start();

    g_last_ok = GetTickCount();
    g_last_get = GetTickCount();
    g_last_renew = GetTickCount();
    g_last_cfg_check = GetTickCount();
    g_shown_tick = GetTickCount();
    g_shown_ms = 0;
    refresh_active();
    shown_load();   // lit time a failed renew or the last quit kept (g_me is known now)
    if (g_active) enqueue_get();
    if (g_active) refresh_form();
    if (g_main_wnd) SetTimer(g_main_wnd, TAILMON_TIMER, g_active ? 3000 : 10000, NULL);
    notes_start();
    alarm_start();
}

#define TP_JOIN_MS 3500   // how long quitting waits for the network workers, all together

void tailmon_presence_stop(void)
{
    DWORD until;
    int stuck;

    if (!g_inited) return;
    if (g_main_wnd) KillTimer(g_main_wnd, TAILMON_TIMER);
    InterlockedExchange(&g_stopping, 1);
    if (g_stop_ev) SetEvent(g_stop_ev);
    if (g_cmd_ev) SetEvent(g_cmd_ev);
    if (g_rs_ev) SetEvent(g_rs_ev);
    if (g_ag_ev) SetEvent(g_ag_ev);
    app_quit_step(L"presence: connections");
    {
        HINTERNET *list = (HINTERNET *)calloc(TP_CLOSE_MAX + 1, sizeof(HINTERNET));
        HINTERNET local[TP_CLOSE_MAX + 1];
        HINTERNET *use = list ? list : local;
        HANDLE closer = NULL;
        int i, n = 0;

        ZeroMemory(local, sizeof(local));
        EnterCriticalSection(&g_h_cs);
        g_h_stop = TRUE;
        n = take_locked(&g_ch, use, n);
        n = take_locked(&g_wh, use, n);
        n = take_locked(&g_rwh, use, n);
        n = take_locked(&g_rsh, use, n);
        n = take_locked(&g_rzh, use, n);
        n = take_locked(&g_azh, use, n);
        n = take_locked(&g_czh, use, n);
        for (i = 0; i < TP_PARCEL_SLOTS; ++i) n = take_locked(&g_pzh[i], use, n);
        LeaveCriticalSection(&g_h_cs);
        if (list) closer = CreateThread(NULL, 0, close_thread, list, 0, NULL);
        if (closer) CloseHandle(closer);
        else {
            for (i = 0; i < n; ++i) InternetCloseHandle(use[i]);
            free(list);
        }
    }
    // Every worker is told to stop before any is waited for, and all the waits share one deadline. Joined one
    // after another with their own timeouts (up to 31 s in all), a thread that did not take the stop (one still
    // in InternetOpen, which no closed handle aborts, or in a sleep) held the quit until the guard ended the run
    // as hung (vim.log 2026-12-05 05:43, 2026-12-06 00:08). A thread still running then is named in vim.log.
    app_quit_step(L"presence: telling the workers");
    parcel_stop_begin();
    handoff_stop_begin();
    notes_stop_begin();
    cal_stop_begin();
    alarm_stop_begin();
    clock_stop_begin();
    until = GetTickCount() + TP_JOIN_MS;
    app_quit_step(L"presence: workers");
    {
        HANDLE *threads[7];
        static const WCHAR *const names[7] = { L"command", L"wait", L"poll", L"relay wait", L"relay send", L"agenda", L"link" };
        threads[0] = &g_cmd_thread;
        threads[1] = &g_wait_thread;
        threads[2] = &g_poll_thread;
        threads[3] = &g_rwait_thread;
        threads[4] = &g_rsend_thread;
        threads[5] = &g_ag_thread;
        threads[6] = &g_link_thread;
        stuck = join_threads(threads, names, 7, until, L"tailmon");
    }
    if (!stuck && g_ag_ev) { CloseHandle(g_ag_ev); g_ag_ev = NULL; }
    app_quit_step(L"presence: parcel");
    stuck += parcel_stop(until);   // after the handles above are closed (its calls on g_pzh end with them): joins its threads
    app_quit_step(L"presence: handoff");
    stuck += handoff_stop(until);  // likewise (its phone-state call is on g_pzh[3]); aimon_snap.c's wait ends with it
    app_quit_step(L"presence: notes");
    stuck += notes_stop(until);    // its worker joins too; then the lit time not yet sent is written for the next start
    app_quit_step(L"presence: calendar");
    stuck += cal_stop(until);      // after the panel (the 달력 tab's pane) is gone
    app_quit_step(L"presence: alarm");
    stuck += alarm_stop(until);
    stuck += clock_stop(until);
    app_quit_step(L"presence: saving");
    shown_save();
    secretary_note_hide();
    secretary_set_weather("", NULL);
    g_ag_card[0] = 0;
    // A worker still running may read the queue, the last menu and the locks: they are wiped but kept then.
    for (g_rqhead = 0; g_rqhead < TP_RELAY_Q; ++g_rqhead)
        if (g_rq[g_rqhead]) {
            wipe(g_rq[g_rqhead], strlen(g_rq[g_rqhead]));
            if (!stuck) { free(g_rq[g_rqhead]); g_rq[g_rqhead] = NULL; }
        }
    g_rqhead = g_rqtail = g_rqcount = 0;
    g_prov = FALSE;
    g_hold_until = 0;
    g_dismissing = g_dismiss_check = FALSE;
    set_shared(FALSE, "");
    wipe(g_key, sizeof(g_key));
    g_key_present = FALSE;
    g_active = FALSE;
    g_owner = g_clear = g_valid = g_release_due = g_menu_pending = g_lease_hidden = FALSE;
    g_renew_busy = FALSE;
    if (!stuck) { free(g_menu_last); g_menu_last = NULL; }
    g_got_reply = FALSE;
    g_boot_pending = TRUE;
    g_other_known = FALSE;
    g_other_expire = 0;
    g_get_pending = FALSE;
    g_seq = 0;
    if (!stuck) {
        if (g_cmd_ev) { CloseHandle(g_cmd_ev); g_cmd_ev = NULL; }
        if (g_stop_ev) { CloseHandle(g_stop_ev); g_stop_ev = NULL; }
        if (g_rs_ev) { CloseHandle(g_rs_ev); g_rs_ev = NULL; }
        DeleteCriticalSection(&g_key_cs);
        DeleteCriticalSection(&g_cmd_cs);
        DeleteCriticalSection(&g_h_cs);
        DeleteCriticalSection(&g_rq_cs);
    }
    g_inited = FALSE;
    app_log(L"tailmon: stopped");
}

void tailmon_presence_config_changed(void)
{
    if (!g_inited) return;
    refresh_active();
    handoff_config_changed();
}

// Parked here and still drawn, but this PC no longer hears the account (it slept, standby froze it, the network is
// gone): another device may have taken her meanwhile, and she showed on two screens at the next screen on until an
// answer came (Kim 2026-12-04: the laptop opened with her asleep on it while she was on the phone, "strictly take only
// 1 aimon on one device"). She vanishes in the dark or on the wake; the claim's answer brings her back (teleporting in)
// only when nobody took her. A PC that keeps hearing (display off or locked, online) keeps her drawn, as before.
static BOOL parked_unheard(void)
{
    return g_active && g_owner && g_parked && !secretary_presence_hidden() &&
           GetTickCount() - (DWORD)InterlockedCompareExchange(&g_wait_ok, 0, 0) >= TP_FRESH_MS;
}

static void hide_parked(const wchar_t *why)
{
    app_log(L"tailmon: parked here and %ls: hidden until an answer confirms her", why);
    g_pending_until = GetTickCount();
    g_lease_hidden = FALSE;   // back on the claim's answer with the teleport, not a pop in place
    secretary_presence_leave(FALSE);
    tailmon_presence_menu_changed();
}

void tailmon_presence_event(int ev)
{
    if (!g_inited) return;
    if (ev != TP_EV_AWAY && ev != TP_EV_SUSPEND && g_parked &&
        !secretary_presence_hidden() && !input_session_away() && input_screen_on())
        hide_parked(L"waking; waiting for a fresh claim");
    else if (ev != TP_EV_AWAY && ev != TP_EV_SUSPEND && parked_unheard())
        hide_parked(L"waking without word from the account");
    switch (ev) {
    case TP_EV_ON:
        refresh_active();
        if (g_active && g_got_reply && (!g_has_owner || !g_owner))
            enqueue(TP_CMD_CLAIM, claim_reason("first"), 0);
        break;
    case TP_EV_OFF:
        break;
    case TP_EV_UNLOCK:
        if (g_active && g_got_reply && (!g_owner || g_parked)) {
            enqueue(TP_CMD_CLAIM, claim_reason("unlock"), 0);
        }
        break;
    case TP_EV_TOUCH:
        // input while she is free: `wake` takes her only from nobody (never from a phone in use)
        if (input_session_away()) break;
        if (g_active && g_got_reply && InterlockedCompareExchange(&g_takeable, 0, 0)) {
            enqueue(TP_CMD_CLAIM, "wake", 0);
        }
        break;
    case TP_EV_RESUME:
        alarm_wake();   // what was stopped elsewhere meanwhile
        alarm_step();
        // fall through
    case TP_EV_INPUT:
        if (input_session_away()) break;   // the display came on at the lock screen: unlock claims
        if (g_active && g_got_reply && (!g_owner || g_parked)) {
            enqueue(TP_CMD_CLAIM, claim_reason("input"), 0);
        }
        break;
    case TP_EV_AWAY:
    case TP_EV_SUSPEND:
        // Going to sleep, locked or the display went off: park her (give up the lease), so a phone that
        // wakes takes her at once (Kim 2026-12-02: "as soon as the pc goes sleep and i turn on the mobile screen,
        // aimon transfers to the mobile"). A claim from this PC (unlock, resume, input, summon) takes her back.
        if (g_active && g_owner && !g_parked) {
            // She stays drawn (Kim 2026-12-03: "remains there as if it were there even when screen is off"); the
            // server counts her as gone, so a phone in use takes her at once. No exp while parked.
            app_log(L"tailmon: away, parking her (she stays drawn)");
            g_parked = TRUE;
            g_valid = FALSE;
            g_lease_hidden = FALSE;
            g_pending_until = GetTickCount();
            if (!enqueue(TP_CMD_PARK, "", 0)) g_parked = FALSE;
            else relay_send(TP_RM_GONE, "", TRUE, NULL, NULL, NULL);   // best effort: a device in use takes her before this server's answer
        }
        // asleep, this PC cannot hear another device take her: she is not left drawn for the wake (parked_unheard)
        if (ev == TP_EV_SUSPEND && g_active && g_owner && g_parked && !secretary_presence_hidden())
            hide_parked(L"the PC goes to sleep");
        break;
    default:
        break;
    }
}

void tailmon_presence_on_timer(void)
{
    DWORD now;
    if (!g_inited) return;
    if (g_main_wnd) SetTimer(g_main_wnd, TAILMON_TIMER, 3000, NULL);
    now = GetTickCount();
    if ((long)(now - g_last_cfg_check) >= 30000) {
        g_last_cfg_check = now;
        refresh_active();   // the identity may have appeared (registered) or changed
    }
    {
        // Exp: the time she is on this PC's lit screen (the timer runs every 3 s; a longer gap was a sleep).
        DWORD dt = now - g_shown_tick;
        g_shown_tick = now;
        if (g_active && g_owner && !g_parked && dt <= 10000 && !secretary_presence_hidden() && input_screen_on())
            if (g_shown_ms + dt <= TP_SHOWN_KEEP_MS) g_shown_ms += dt;   // at most a day is kept
    }
    if (!g_active) { if (g_ag_card[0]) { secretary_note_hide(); g_ag_card[0] = 0; } return; }
    if (InterlockedCompareExchange(&g_net_down, 0, 0) & 1) {
        if (!g_net_down_at) g_net_down_at = now ? now : 1;
        if (g_sum_at) summon_fail(TX(T_PR_NO_NET));
        if (!secretary_presence_hidden() && (g_parked || (DWORD)(now - g_net_down_at) >= 3000)) {
            g_prov = FALSE;
            g_pending_until = now;
            g_valid = FALSE;
            g_lease_hidden = FALSE;
            secretary_presence_leave(!g_parked);
            tailmon_presence_menu_changed();
        }
    } else g_net_down_at = 0;
    parcel_sync();      // aimon_parcel.c: her bag
    notes_on_timer();   // aimon_notes.c: a note whose time came, a shortcut tip
    if (parked_unheard()) hide_parked(L"no word from the account for 35 s");   // in the dark, before any wake
    agenda_ui();
    handoff_on_timer();   // after the schedule card: it has the card slot first
    // An egg hatches after 30 lit minutes and a baby evolves at level 5, as exp grows: re-read the form when the exp
    // the server reports changes, else on a slow beat. aimon_packs.c swaps the pet in place when the new pack is ready.
    if ((long)(now - g_last_form) >= TP_FORM_MS ||
        (g_exp >= 0 && g_form_exp >= 0 && g_exp != g_form_exp && (long)(now - g_last_form) >= 60000))
        refresh_form();
    // Renew every 30 s, and early when the confirmed time runs short (a slow or failed renew): she used to walk
    // off and back whenever one renew of the two in her 60 s window was lost (Kim 2026-12-01: "aimon frequently
    // walk ouside screen then return which is weird").
    // Hers but hidden for want of a confirmed lease (a start after the last run's lease ran short, a renew lost): ask
    // now, every TP_RENEW_RETRY_MS, not at the next 30 s turn; she used to come back only half a minute after a restart.
    if (g_owner && !g_parked && !g_renew_busy &&
        ((long)(now - g_last_renew) >= TP_RENEW_MS ||
         (g_valid && (long)(g_valid_until - now) < TP_RENEW_SOON_MS && (long)(now - g_last_renew) >= TP_RENEW_RETRY_MS) ||
         (secretary_presence_hidden() && !hold_active() && (!g_valid || g_own_at <= 0 || (long)(now - g_valid_until) >= 0) &&
          (long)(now - g_last_renew) >= TP_RENEW_RETRY_MS))) {
        g_renew_busy = enqueue(TP_CMD_RENEW, "", g_seq);
        if (g_renew_busy) g_last_renew = now;
    }
    // Fail closed: no confirmed lease, no pet (an offline holder hides before anyone else may show her).
    // Spared: parked here while the screen is dark or locked (back on screen, the claim gets TP_PENDING_MS to
    // confirm her), and shown ahead of a claim (TP_PENDING_MS).
    if (!secretary_presence_hidden() && (long)(now - g_pending_until) >= 0 &&
        !(g_owner && g_parked && (input_session_away() || !input_screen_on())) &&
        (!g_owner || !g_valid || (long)(now - g_valid_until) >= 0)) {
        app_log(L"tailmon: no confirmed lease, hiding in place");
        g_prov = FALSE;
        g_lease_hidden = g_owner;
        g_valid = FALSE;
        secretary_presence_leave(FALSE);
    }
    if ((long)(now - g_last_get) >= (g_owner && secretary_presence_hidden() ? TP_PENDING_GET_MS : TP_GET_MS)) {
        g_last_get = now;
        enqueue_get();
    }
    release_if_due();
    if (g_hold_until && !hold_active()) enqueue_get();   // hidden for a summon that never came: a renew-confirmed own seq shows her again
    if ((long)(now - g_menu_check) >= TP_MENU_CHECK_MS && !g_menu_pending) {
        AimonBuf menu = {0};
        g_menu_check = now;
        tray_menu_json(&menu);
        if (!menu.failed && menu.p &&
            (!g_menu_last || strcmp(menu.p, g_menu_last) != 0 || (long)(now - g_menu_at) >= TP_MENU_BEAT_MS)) {
            char path[TP_OWNER_MAX + 4], *colon, *copy = _strdup(menu.p);
            snprintf(path, sizeof(path), "m-%s", g_me);
            if ((colon = strchr(path, ':')) != NULL) *colon = '-';
            if (copy && strlen(path) <= 32 && enqueue_text(TP_CMD_PUT, path, copy)) {
                free(g_menu_last);
                g_menu_last = _strdup(menu.p);
                g_menu_at = now;
                g_menu_pending = TRUE;
            }
        }
        free(menu.p);
    }
}

void tailmon_presence_offscreen(void)
{
    if (!g_inited) return;
    release_if_due();
}

void tailmon_presence_menu_changed(void)
{
    g_menu_check = GetTickCount() - TP_MENU_CHECK_MS;   // compare on the next timer tick
}

void tailmon_presence_summon(void)
{
    if (!g_inited || !tailmon_presence_can_summon()) return;
    if (InterlockedCompareExchange(&g_net_down, 0, 0) & 1) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_PR_NO_NET_TAP));
        enqueue_get();
        return;
    }
    if (g_sum_at && tailmon_presence_summon_state(NULL, 0) == 1) return;   // on her way: a second tap does nothing
    // Already hers and shown: the server has nothing to change, so a summon used to do nothing while she stood
    // off every monitor (Kim 2026-12-02: "aimon goes off screen and never return even when i click 소환").
    if (g_parked) {   // parked here: the server has nothing to hand over, so take the lease back
        app_log(L"tailmon: summoned while parked here, claiming");
        enqueue(TP_CMD_CLAIM, "summon", 0);
        return;
    }
    if (g_owner && !secretary_presence_hidden()) {
        app_log(L"tailmon: summoned while already here, bringing her on screen");
        secretary_presence_recall();
        return;
    }
    app_log(L"tailmon: summoned to this PC");
    g_sum_fail_at = 0;
    g_sum_at = GetTickCount() | 1;
    g_hold_until = 0;   // asked for again after being hidden for another's summon: this PC wants her now
    // the relay and this server in parallel: the holder hears the relay in ~0.1 s and walks off at once; this server's
    // answer (and the holder's release through it) only confirms
    relay_send(TP_RM_SUMMON, g_me, FALSE, NULL, NULL, g_sum_k);
    if (!enqueue(TP_CMD_SUMMON, "summon", 0)) {
        relay_cancel_own();
        summon_fail(TX(T_PR_SUMMON_FAIL));
    }
}

// 소환 해제 (Kim 2026-12-08: "add option for desummoning aimon. when desummon, summoning icon appears just like when aimon
// move to another device"): the bubble's button. She teleports out at once and the server is told she is nobody's and
// away (`dismiss`), so no device takes her by itself: not this PC on its next key, not a phone whose screen turns on.
// Every device shows its summon icon; a 소환 on any of them brings her there. Until the answer she is hidden as for a
// relay summon (g_hold_until): a renew that was in flight does not pop her back in, and a call that failed shows her again.
BOOL tailmon_presence_can_dismiss(void)
{
    return g_inited && tailmon_presence_holds();
}

void tailmon_presence_dismiss(void)
{
    if (!tailmon_presence_can_dismiss()) return;
    if (!enqueue(TP_CMD_DISMISS, "", 0)) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_PR_DISMISS_FAIL));
        return;
    }
    app_log(L"tailmon: dismiss, sending her away");
    g_dismissing = TRUE;
    g_dismiss_at = GetTickCount();
    g_hold_until = (GetTickCount() + TP_HOLD_MS) | 1;
    g_hold_keep = FALSE;
    snprintf(g_hold_to, sizeof(g_hold_to), "(dismiss)");   // no relay `cancel` is about this hold
    snprintf(g_hold_re, sizeof(g_hold_re), "(dismiss)");
    g_prov = FALSE;
    g_pending_until = GetTickCount();
    secretary_presence_leave(TRUE);
    tailmon_presence_menu_changed();
}

// The widget's feedback (see TP_SUMMON_MS): 1 while she is on her way, 2 with msg for a moment after a failure.
int tailmon_presence_summon_state(WCHAR *msg, int cch)
{
    DWORD now = GetTickCount();
    if (g_inited && g_active && (InterlockedCompareExchange(&g_net_down, 0, 0) & 1) && secretary_presence_offscreen()) {
        if (msg && cch > 0) lstrcpynW(msg, TX(T_PR_NO_NET), cch);
        return 3;
    }
    if (g_sum_at) {
        if (!g_inited || !secretary_presence_hidden()) g_sum_at = 0;   // she is here (shown ahead of the claim's answer too)
        else if (now - g_sum_at >= TP_SUMMON_MS) summon_fail(TX(T_PR_SUMMON_FAIL));
        else return 1;
    }
    if (g_sum_fail_at && now - g_sum_fail_at < TP_SUMMON_FAIL_MS) {
        if (msg && cch > 0) lstrcpynW(msg, g_sum_msg, cch);
        return 2;
    }
    g_sum_fail_at = 0;
    return 0;
}

// While summoning the hand-over also asks for the presence about once a second, so a long poll that is between two
// calls cannot hold her up; the long poll itself answers within ~0.2 s of the other device's release.
void tailmon_presence_summon_poll(void)
{
    DWORD now = GetTickCount();
    if (!g_sum_at || !g_inited || (long)(now - g_last_get) < TP_SUMMON_POLL_MS) return;
    g_last_get = now;
    enqueue_get();
}

BOOL tailmon_presence_can_summon(void)
{
    return g_inited && g_active;
}

// The summon widget (aimon_widget.c): she is on another device, parked, or with nobody, and nothing of her is on
// this PC's screen. False until the server answered (no flash of the widget at start) and while she is coming here.
BOOL tailmon_presence_elsewhere(void)
{
    return g_inited && g_active && secretary_presence_offscreen() &&
           ((InterlockedCompareExchange(&g_net_down, 0, 0) & 1) || (g_got_reply && (!g_owner || g_parked)));
}

void tailmon_presence_send(void)
{
    if (!g_inited || !tailmon_presence_can_send()) return;
    enqueue(TP_CMD_SEND, "send", 0);
}

int tailmon_presence_exp(void)
{
    return g_inited ? g_exp : -1;
}

BOOL tailmon_presence_can_send(void)
{
    return g_inited && g_active && g_owner && g_got_reply && !secretary_presence_hidden();
}

// The identity changed (registered, or this PC joined another account): read the new account's
// presence as on a fresh start.
void tailmon_presence_identity_changed(void)
{
    if (!g_inited) return;
    g_got_reply = FALSE;
    g_boot_pending = TRUE;
    g_owner = g_clear = g_valid = g_release_due = g_lease_hidden = FALSE;
    g_prov = FALSE;
    g_hold_until = 0;
    g_dismissing = g_dismiss_check = FALSE;
    g_known_dev[0] = 0;
    g_other_known = FALSE;
    g_seq = 0;
    g_exp = -1;
    free(g_menu_last);
    g_menu_last = NULL;
    g_shown_ms = 0;
    wipe(g_key, sizeof(g_key));   // forces refresh_active to see a change
    g_key_present = FALSE;
    refresh_active();
    if (g_active) enqueue_get();
    if (g_active) refresh_form();
}
