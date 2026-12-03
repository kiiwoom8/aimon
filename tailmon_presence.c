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
// Threads: a command worker (claims, renews, sends, gets) with a small queue, a
// `wait` long-poll thread (aborted at shutdown by closing its WinINet handles) and
// an input poll thread (GetLastInputInfo once a second). HTTP never runs on the UI
// thread; results come back as WM_APP_TAILMON_DONE and every secretary_presence_*
// call happens there. Every error degrades to hiding her (fail closed).
#include "common.h"
#include "version.h"

#include <wininet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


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
#define TP_RETRY_MS     15000      // `wait` retry after an error (offline)
#define TP_MENU_CHECK_MS 3000      // the tray menu is compared this often
#define TP_MENU_BEAT_MS (10 * 60 * 1000) // and published at least this often (the web's "seen")
#define TP_FORM_MS      (5 * 60 * 1000)  // re-read the active form this often (an egg hatches or a baby evolves as exp grows)
#define TP_QUEUE        16


enum { TP_CMD_CLAIM = 1, TP_CMD_RENEW, TP_CMD_SEND, TP_CMD_GET, TP_CMD_SUMMON, TP_CMD_RELEASE, TP_CMD_PUT, TP_CMD_PARK };
enum { TP_RES_GET = 1, TP_RES_CLAIM, TP_RES_RENEW, TP_RES_SEND, TP_RES_TICK, TP_RES_SLOTS, TP_RES_SUMMON,
       TP_RES_RELEASE, TP_RES_PUT, TP_RES_COMMAND, TP_RES_FORM, TP_RES_PARK };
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
    long long seq, lease, nowms;
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
    long long exp;          // -1: the answer had none
    BOOL has_from;          // the device that showed her before the owner (it must release her first)
    char from[TP_OWNER_MAX];
    BOOL released, clear, parked;
    DWORD sent;             // GetTickCount when the request went out (the lease counts from there)
    int item;               // TP_RES_COMMAND
} TpResult;

typedef struct {
    int  kind;
    char reason[40];        // claim reason, or put: the document path (m-pc-<12 hex> is 17)
    long long seq;
    long long shown;        // renew / send: ms she was on a lit screen since the last report
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
    char *text;             // TP_CMD_PUT: malloc'd JSON value, freed by the worker
} TpCmd;

typedef struct { HINTERNET net, con, req; } TpHandles;

static char       g_me[TP_OWNER_MAX];      // this PC's device id on the Aimon server ("pc:<12 hex>")

static char       g_key[TP_KEY_MAX];       // UI thread's copy, wiped on stop
static BOOL       g_key_present;
static BOOL       g_active;                // signed in with Google + secretary on
static BOOL       g_inited;

static BOOL       g_owner;                 // this PC holds her (last reply)
static BOOL       g_clear;                 // ... and the last holder let her go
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

static HANDLE     g_cmd_thread, g_wait_thread, g_poll_thread;

// WinINet handles that a shutdown may close from another thread to abort.
static CRITICAL_SECTION g_h_cs;
static BOOL       g_h_stop;
static TpHandles  g_ch, g_wh;

static void wipe(void *p, size_t n)
{
    volatile char *v = (volatile char *)p;
    while (n--) *v++ = 0;
}

// ---------------------------------------------------------------------------
// A growing UTF-8 buffer and a small JSON reader / writer (as in zsync.c)

typedef struct { char *p; size_t len, cap; BOOL failed; } Buf;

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
    r->seq = parse_ll(jfind(v, "seq"));
    r->lease = parse_ll(jfind(v, "lease"));
    r->nowms = parse_ll(jfind(v, "now"));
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

static void close_all_locked(TpHandles *h)
{
    HINTERNET a = h->net, b = h->con, c = h->req;
    h->net = h->con = h->req = NULL;
    if (a) InternetCloseHandle(a);
    if (b) InternetCloseHandle(b);
    if (c) InternetCloseHandle(c);
}

static char *zpost(const char *body, int timeout_ms, TpHandles *h, char *why, int cch)
{
    HINTERNET net = NULL, con = NULL, req = NULL;
    DWORD timeout = (DWORD)timeout_ms, status = 0, len = sizeof(status);
    Buf out = {0};
    char chunk[8192];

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
    if (why[0] || out.failed || !out.p) { free(out.p); return NULL; }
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

static BOOL enqueue(int kind, const char *reason, long long seq)
{
    TpCmd c;

    c.text = NULL;
    c.kind = kind;
    snprintf(c.reason, sizeof(c.reason), "%s", reason ? reason : "input");
    c.seq = seq;
    c.has_state = FALSE;
    c.shown = 0;
    if (kind == TP_CMD_RENEW || kind == TP_CMD_SEND || kind == TP_CMD_PARK)   // the server credits it as exp
        c.shown = g_shown_ms;
    if (kind == TP_CMD_CLAIM || kind == TP_CMD_RENEW || kind == TP_CMD_SEND || kind == TP_CMD_SUMMON ||
        kind == TP_CMD_PARK) {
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
    if (kind == TP_CMD_RENEW || kind == TP_CMD_SEND || kind == TP_CMD_PARK) g_shown_ms = 0;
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
    case TP_CMD_PUT:   buf_str(b, "put"); break;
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
    } else if (c->kind == TP_CMD_PARK) {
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
                  c.kind == TP_CMD_PUT ? TP_RES_PUT : TP_RES_GET;
        build_body(&body, &c, key);
        wipe(key, sizeof(key));
        free(c.text);
        c.text = NULL;
        r->sent = GetTickCount();
        if (body.failed || !(resp = zpost(body.p, TP_CMD_TIMEOUT, &g_ch, why, sizeof(why)))) {
            r->ok = FALSE;
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "no answer");
        } else {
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
            if (jfind(p, "slots") || jfind(p, "pet") || jfind(p, "modules")) post_kind(TP_RES_SLOTS);
            // The active Aimon changed (a purchase, a switch, a hatch, an admin form): re-read its form from whoami.
            if (jfind(p, "aimons")) post_kind(TP_RES_FORM);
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

static DWORD WINAPI wait_worker(LPVOID param)
{
    long long since = 0;
    BOOL had_error = FALSE;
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
            had_error = TRUE;
            WaitForSingleObject(g_stop_ev, TP_RETRY_MS);
            since = 0;
        } else if (touched) {
            post_tick();
        } else if (had_error) {
            had_error = FALSE;
            post_tick();   // the network came back: read the document again
        }
    }
    return 0;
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

// The reason a claim sends: "lease" once another device's lease has run out,
// else the trigger's own reason. The server still turns it into "first" when
// nobody held her before.
static const char *claim_reason(const char *fallback)
{
    if (g_other_known && (long)(GetTickCount() - g_other_expire) >= 0) return "lease";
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

// The device in use shows her at once when she is free (parked, lapsed or nobody's): fresh = the doc came just now
// or the long poll answered lately. Nobody else shows her then, so the claim's answer only confirms it; a refusal
// sends her back out (apply_doc). Parked here and still drawn: nothing to show.
static void show_ahead(BOOL fresh)
{
    DWORD now = GetTickCount();
    if (!g_active || !g_got_reply || !InterlockedCompareExchange(&g_takeable, 0, 0)) return;
    if (g_owner && g_parked && !secretary_presence_hidden()) {   // still drawn here: the claim takes the lease back
        g_pending_until = now + TP_PENDING_MS;
        return;
    }
    if (!fresh && now - (DWORD)InterlockedCompareExchange(&g_wait_ok, 0, 0) >= TP_FRESH_MS) return;
    g_pending_until = now + TP_PENDING_MS;
    if (!secretary_presence_hidden()) return;
    app_log(L"tailmon: free, showing her ahead of the claim");
    secretary_presence_arrive(g_doc_has_state ? g_doc_state : NULL, TRUE);
    tailmon_presence_menu_changed();
}

static void apply_doc(TpResult *r, const char *where)
{
    BOOL owner_me = r->has_owner && strcmp(r->owner, g_me) == 0;
    BOOL from_me = r->has_from && strcmp(r->from, g_me) == 0;
    BOOL first_claim = g_boot_pending && g_active && !r->has_owner;
    LASTINPUTINFO lii = {sizeof(lii), 0};
    BOOL in_use = GetLastInputInfo(&lii) && GetTickCount() - lii.dwTime < 60000;
    BOOL free_doc = !r->has_owner || r->parked || r->lease <= r->nowms;   // nobody shows her elsewhere
    BOOL pending = (long)(GetTickCount() - g_pending_until) < 0;

    // an answer the server wrote before the last applied one (a long poll and a claim crossing) is old news
    if (r->nowms > 0 && r->nowms < g_doc_now) return;
    if (r->nowms > 0) g_doc_now = r->nowms;
    InterlockedExchange(&g_takeable, g_active && (owner_me ? r->parked : free_doc));
    if (!owner_me) {
        g_doc_has_state = r->has_state;
        if (r->has_state) memcpy(g_doc_state, r->state, sizeof(g_doc_state));
    }
    g_got_reply = TRUE;
    if (g_boot_pending) g_boot_pending = FALSE;
    g_last_ok = GetTickCount();
    if (r->kind == TP_RES_CLAIM || r->kind == TP_RES_SEND || r->kind == TP_RES_SUMMON) g_last_renew = g_last_ok;
    if (!owner_me || r->seq != g_seq) g_lease_hidden = FALSE;
    g_seq = r->seq;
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
        if (left > 0) {
            g_valid = TRUE;
            g_valid_until = r->sent + (DWORD)(left > 0x7FFFFFFF ? 0x7FFFFFFF : left);
        }
        if (g_clear && g_valid && (long)(GetTickCount() - g_valid_until) < 0 && secretary_presence_hidden()) {
            app_log(g_lease_hidden ? L"tailmon: lease confirmed, resuming in place (%hs)"
                                   : L"tailmon: arrive from %hs", where);
            secretary_presence_arrive(r->has_state ? r->state : NULL, !g_lease_hidden);
            g_lease_hidden = FALSE;
            tailmon_presence_menu_changed();
        } else if (!g_clear && secretary_presence_hidden()) {
            app_log(L"tailmon: hers, waiting for %hs to let her go", r->has_from ? r->from : "?");
        }
        return;
    }
    if (g_owner) app_log(L"tailmon: %hs holds her now (%hs)", r->has_owner ? r->owner : "nobody", where);
    g_owner = FALSE;
    g_parked = FALSE;
    g_clear = FALSE;
    g_valid = FALSE;
    // Shown ahead of this PC's claim: a doc that still says she is free is older than the claim; keep her.
    if (!secretary_presence_hidden() && !(pending && free_doc)) {
        app_log(L"tailmon: leave");
        g_pending_until = GetTickCount();
        secretary_presence_leave(TRUE);
        tailmon_presence_menu_changed();
    }
    release_if_due();
    if (pending && free_doc) return;   // the claim is on its way
    if (!r->has_owner) {
        g_other_known = FALSE;
        g_other_expire = 0;
        // Nobody holds her: this PC takes her on start, or when it is in use.
        if (first_claim || in_use) { show_ahead(TRUE); enqueue(TP_CMD_CLAIM, "first", 0); }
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
            show_ahead(TRUE);
            enqueue(TP_CMD_CLAIM, "lease", 0);
        }
    }
}

void tailmon_presence_on_done(LPARAM lp)
{
    TpResult *r = (TpResult *)lp;

    if (!r) return;
    if (r->kind == TP_RES_RENEW) g_renew_busy = FALSE;
    if (!r->ok) {
        app_log(L"tailmon: %hs", r->why[0] ? r->why : "failed");
        // a lost renew is tried again in TP_RENEW_RETRY_MS, not at the next 30 s turn
        if (r->kind == TP_RES_RENEW) g_last_renew = GetTickCount() - TP_RENEW_MS + TP_RENEW_RETRY_MS;
        if (r->kind == TP_RES_PUT) { g_menu_pending = FALSE; free(g_menu_last); g_menu_last = NULL; }
        if (r->kind == TP_RES_RELEASE) g_release_due = TRUE;   // the next answer or offscreen tries again
        if (g_sum_at && (r->kind == TP_RES_SUMMON || r->kind == TP_RES_CLAIM)) {   // the widget says why
            summon_fail(strstr(r->why, "offline") ? L"기기가 꺼져 있어요" :
                        strstr(r->why, "auth:") || strstr(r->why, "login:") ? L"로그인이 필요해요" :
                        L"연결하지 못했어요");
        }
        free(r);
        return;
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
            tray_balloon(L"폰으로 보내기",
                         L"아직 이 아이몬을 받은 폰이 없어요.\n"
                         L"폰의 아이몬 앱에서 같은 Google 계정으로 로그인하고 펫을 켜 두면 그다음부터 보낼 수 있어요.");
        }
        apply_doc(r, "send");
        break;
    case TP_RES_SUMMON:
        apply_doc(r, "summon");
        break;
    case TP_RES_RELEASE:
        apply_doc(r, "release");
        break;
    case TP_RES_PARK:
        app_log(L"tailmon: parked for the next device");
        apply_doc(r, "park");
        break;
    case TP_RES_PUT:
        g_menu_pending = FALSE;
        break;
    case TP_RES_COMMAND:
        app_log(L"aimon: web command %d", r->item);
        if (!tray_remote_command(r->item)) app_log(L"aimon: web command %d is not in the menu now", r->item);
        tailmon_presence_menu_changed();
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
    ZeroMemory(&g_ch, sizeof(g_ch));
    ZeroMemory(&g_wh, sizeof(g_wh));
    g_stopping = 0;
    g_h_stop = FALSE;
    g_qhead = g_qtail = g_qcount = 0;
    g_cmd_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_inited = TRUE;

    if (g_cmd_ev && g_stop_ev) {
        g_cmd_thread = CreateThread(NULL, 0, cmd_worker, NULL, 0, NULL);
        g_wait_thread = CreateThread(NULL, 0, wait_worker, NULL, 0, NULL);
        g_poll_thread = CreateThread(NULL, 0, poll_worker, NULL, 0, NULL);
    }

    g_last_ok = GetTickCount();
    g_last_get = GetTickCount();
    g_last_renew = GetTickCount();
    g_last_cfg_check = GetTickCount();
    g_shown_tick = GetTickCount();
    g_shown_ms = 0;
    refresh_active();
    if (g_active) enqueue_get();
    if (g_active) refresh_form();
    if (g_main_wnd) SetTimer(g_main_wnd, TAILMON_TIMER, g_active ? 3000 : 10000, NULL);
}

void tailmon_presence_stop(void)
{
    if (!g_inited) return;
    if (g_main_wnd) KillTimer(g_main_wnd, TAILMON_TIMER);
    InterlockedExchange(&g_stopping, 1);
    if (g_stop_ev) SetEvent(g_stop_ev);
    if (g_cmd_ev) SetEvent(g_cmd_ev);
    EnterCriticalSection(&g_h_cs);
    g_h_stop = TRUE;
    close_all_locked(&g_ch);
    close_all_locked(&g_wh);
    LeaveCriticalSection(&g_h_cs);
    if (g_cmd_thread) { WaitForSingleObject(g_cmd_thread, 3000); CloseHandle(g_cmd_thread); g_cmd_thread = NULL; }
    if (g_wait_thread) { WaitForSingleObject(g_wait_thread, 3500); CloseHandle(g_wait_thread); g_wait_thread = NULL; }
    if (g_poll_thread) { WaitForSingleObject(g_poll_thread, 2000); CloseHandle(g_poll_thread); g_poll_thread = NULL; }
    set_shared(FALSE, "");
    wipe(g_key, sizeof(g_key));
    g_key_present = FALSE;
    g_active = FALSE;
    g_owner = g_clear = g_valid = g_release_due = g_menu_pending = g_lease_hidden = FALSE;
    g_renew_busy = FALSE;
    free(g_menu_last);
    g_menu_last = NULL;
    g_got_reply = FALSE;
    g_boot_pending = TRUE;
    g_other_known = FALSE;
    g_other_expire = 0;
    g_get_pending = FALSE;
    g_seq = 0;
    if (g_cmd_ev) { CloseHandle(g_cmd_ev); g_cmd_ev = NULL; }
    if (g_stop_ev) { CloseHandle(g_stop_ev); g_stop_ev = NULL; }
    DeleteCriticalSection(&g_key_cs);
    DeleteCriticalSection(&g_cmd_cs);
    DeleteCriticalSection(&g_h_cs);
    g_inited = FALSE;
    app_log(L"tailmon: stopped");
}

void tailmon_presence_config_changed(void)
{
    if (!g_inited) return;
    refresh_active();
}

void tailmon_presence_event(int ev)
{
    if (!g_inited) return;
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
            show_ahead(FALSE);
            enqueue(TP_CMD_CLAIM, claim_reason("unlock"), 0);
        }
        break;
    case TP_EV_TOUCH:
        // input while she is free: `wake` takes her only from nobody (never from a phone in use)
        if (input_session_away()) break;
        if (g_active && g_got_reply && InterlockedCompareExchange(&g_takeable, 0, 0)) {
            show_ahead(FALSE);
            enqueue(TP_CMD_CLAIM, "wake", 0);
        }
        break;
    case TP_EV_RESUME:
    case TP_EV_INPUT:
        if (input_session_away()) break;   // the display came on at the lock screen: unlock claims
        if (g_active && g_got_reply && (!g_owner || g_parked)) {
            show_ahead(FALSE);
            enqueue(TP_CMD_CLAIM, claim_reason("input"), 0);
        }
        break;
    case TP_EV_AWAY:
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
        }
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
            g_shown_ms += dt;
    }
    if (!g_active) return;
    // An egg hatches after 30 lit minutes and a baby evolves at level 5, as exp grows: re-read the form when the exp
    // the server reports changes, else on a slow beat. aimon_packs.c swaps the pet in place when the new pack is ready.
    if ((long)(now - g_last_form) >= TP_FORM_MS ||
        (g_exp >= 0 && g_form_exp >= 0 && g_exp != g_form_exp && (long)(now - g_last_form) >= 60000))
        refresh_form();
    // Renew every 30 s, and early when the confirmed time runs short (a slow or failed renew): she used to walk
    // off and back whenever one renew of the two in her 60 s window was lost (Kim 2026-12-01: "aimon frequently
    // walk ouside screen then return which is weird").
    if (g_owner && !g_parked && !g_renew_busy &&
        ((long)(now - g_last_renew) >= TP_RENEW_MS ||
         (g_valid && (long)(g_valid_until - now) < TP_RENEW_SOON_MS && (long)(now - g_last_renew) >= TP_RENEW_RETRY_MS))) {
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
        g_lease_hidden = g_owner;
        g_valid = FALSE;
        secretary_presence_leave(FALSE);
    }
    if ((long)(now - g_last_get) >= (g_owner && secretary_presence_hidden() ? TP_PENDING_GET_MS : TP_GET_MS)) {
        g_last_get = now;
        enqueue_get();
    }
    release_if_due();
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
    if (!enqueue(TP_CMD_SUMMON, "summon", 0)) summon_fail(L"소환하지 못했어요");
}

// The widget's feedback (see TP_SUMMON_MS): 1 while she is on her way, 2 with msg for a moment after a failure.
int tailmon_presence_summon_state(WCHAR *msg, int cch)
{
    DWORD now = GetTickCount();
    if (g_sum_at) {
        if (!g_inited || !secretary_presence_hidden()) g_sum_at = 0;   // she is here (shown ahead of the claim's answer too)
        else if (now - g_sum_at >= TP_SUMMON_MS) summon_fail(L"소환하지 못했어요");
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
    return g_inited && g_active && g_got_reply && (!g_owner || g_parked) && secretary_presence_offscreen();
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
