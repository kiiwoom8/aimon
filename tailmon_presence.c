// tailmon_presence.c - the pet on one device at a time across this account's
// PCs and the Android phone (the Aimon app). The Aimon server (docs/SERVER.md;
// until 2026-11-30 the owner's z server) keeps the account's presence document:
//   {ver:1, owner:"pc:<12 hex>"|"android:<12 hex>"|null, kind, name, seq, at,
//    lease (server ms), reason, lastPc, lastAndroid, state, now}
// and answers claim / send / renew / presence with it; `wait` long-polls the
// account's changes (presence, and the 바로가기 document `slots`, which wakes
// zsync.c).
//
// Active when this PC has an Aimon identity (aimon_net.c registers it), [secretary]
// cross_device = on (default) and the secretary is enabled. Then this PC claims
// her when it is not the owner and the user comes back (first input after >= 5 min
// idle, session unlock, resume), or on start with no owner. The holder renews every
// 60 s. Any other device owning her with a live lease hides her through
// secretary_presence_leave(); winning her back arrives her with
// secretary_presence_arrive().
//
// Threads: a command worker (claims, renews, sends, gets) with a small queue, a
// `wait` long-poll thread (aborted at shutdown by closing its WinINet handles) and
// an input poll thread (GetLastInputInfo once a second). HTTP never runs on the UI
// thread; results come back as WM_APP_TAILMON_DONE and every secretary_presence_*
// call happens there. Every error degrades to showing her (fail open).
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
#define TP_RENEW_MS     60000      // holder renews her lease this often
#define TP_GET_MS       300000     // tailmonGet this often as well
#define TP_IDLE_CLAIM_MS (5 * 60 * 1000) // first input after this idle claims
#define TP_FAIL_OPEN_MS (10 * 60 * 1000) // hidden with no success this long -> show again
#define TP_RETRY_MS     60000      // `wait` retry after an error (offline)
#define TP_QUEUE        16


enum { TP_CMD_CLAIM = 1, TP_CMD_RENEW, TP_CMD_SEND, TP_CMD_GET };
enum { TP_RES_GET = 1, TP_RES_CLAIM, TP_RES_RENEW, TP_RES_SEND, TP_RES_TICK, TP_RES_SLOTS };
// TP_RES_TICK carries no document; the UI thread answers it with `presence`.
// TP_RES_SLOTS: the account's 바로가기 changed on the server; zsync_kick.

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
} TpResult;

typedef struct {
    int  kind;
    char reason[16];
    long long seq;
    long long shown;        // renew / send: ms she was on a lit screen since the last report
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
} TpCmd;

typedef struct { HINTERNET net, con, req; } TpHandles;

static char       g_me[TP_OWNER_MAX];      // this PC's device id on the Aimon server ("pc:<12 hex>")

static char       g_key[TP_KEY_MAX];       // UI thread's copy, wiped on stop
static BOOL       g_key_present;
static BOOL       g_active;                // key + cross_device + secretary on
static BOOL       g_inited;

static BOOL       g_owner;                 // this PC holds her (last reply)
static BOOL       g_has_owner;             // the last doc named an owner at all
static BOOL       g_got_reply;             // a successful reply was applied
static BOOL       g_boot_pending = TRUE;   // first reply: claim if owner is null
static BOOL       g_other_known;           // the last doc named another device as owner
static DWORD      g_other_expire;          // tick when that device's lease runs out
static long long  g_seq;                   // last doc seq (for renew)

static DWORD      g_last_ok;               // tick of the last successful reply
static DWORD      g_last_get;              // tick of the last tailmonGet
static DWORD      g_last_renew;            // tick of the last tailmonRenew
static BOOL       g_get_pending;           // a tailmonGet is already queued
static DWORD      g_last_cfg_check;        // tick of the last key check on the timer
static DWORD      g_shown_tick;            // tick of the last on-screen count
static long long  g_shown_ms;              // ms on a lit screen not yet reported (exp)
static int        g_exp = -1;              // the pet's exp, last answer (-1 = not known)

// Worker wake-ups and the shared key (written by the UI thread only).
static CRITICAL_SECTION g_key_cs;
static BOOL       g_shared_active;
static char       g_shared_key[TP_KEY_MAX];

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
        snprintf(g_shared_key, sizeof(g_shared_key), "%s", key);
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

static void enqueue(int kind, const char *reason, long long seq);

static void enqueue_get(void)
{
    if (g_get_pending) return;
    g_get_pending = TRUE;
    enqueue(TP_CMD_GET, "", 0);
}

static void enqueue(int kind, const char *reason, long long seq)
{
    TpCmd c;

    c.kind = kind;
    snprintf(c.reason, sizeof(c.reason), "%s", reason ? reason : "input");
    c.seq = seq;
    c.has_state = FALSE;
    c.shown = 0;
    if (kind == TP_CMD_RENEW || kind == TP_CMD_SEND) {   // the server credits it as exp
        c.shown = g_shown_ms;
        g_shown_ms = 0;
    }
    if (kind == TP_CMD_CLAIM || kind == TP_CMD_RENEW || kind == TP_CMD_SEND) {
        int n = secretary_presence_state(c.state, TP_STATE_MAX + 1);
        if (n < 0 || n > TP_STATE_MAX) n = 0;
        c.state[n] = 0;
        c.has_state = n > 0;
    }
    EnterCriticalSection(&g_cmd_cs);
    if (g_qcount >= TP_QUEUE) {
        LeaveCriticalSection(&g_cmd_cs);
        return;
    }
    g_queue[g_qtail] = c;
    g_qtail = (g_qtail + 1) % TP_QUEUE;
    ++g_qcount;
    LeaveCriticalSection(&g_cmd_cs);
    if (g_cmd_ev) SetEvent(g_cmd_ev);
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
    default:           buf_str(b, "presence"); break;
    }
    buf_str(b, "\",\"args\":[");
    if (c->kind == TP_CMD_CLAIM) {
        buf_json(b, c->reason);
        buf_str(b, ",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
    } else if (c->kind == TP_CMD_RENEW) {
        buf_num(b, c->seq);
        buf_str(b, ",");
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

        if (WaitForSingleObject(g_cmd_ev, 500) != WAIT_OBJECT_0) continue;
        if (stopping()) break;
        if (!dequeue(&c)) continue;
        if (!get_shared(key, sizeof(key))) continue;

        r = (TpResult *)calloc(1, sizeof(TpResult));
        if (!r) { wipe(key, sizeof(key)); continue; }
        r->kind = c.kind == TP_CMD_CLAIM ? TP_RES_CLAIM :
                  c.kind == TP_CMD_RENEW ? TP_RES_RENEW :
                  c.kind == TP_CMD_SEND ? TP_RES_SEND : TP_RES_GET;
        build_body(&body, &c, key);
        wipe(key, sizeof(key));
        if (body.failed || !(resp = zpost(body.p, TP_CMD_TIMEOUT, &g_ch, why, sizeof(why)))) {
            r->ok = FALSE;
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "no answer");
        } else {
            v = zresult(resp, why, sizeof(why));
            if (!v) {
                r->ok = FALSE;
                snprintf(r->why, sizeof(r->why), "%s", why);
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

// One `wait`: the account's change number since `*since` (0 = just learn it). Returns TRUE when the
// answer should make the UI thread read the presence document again; why is set only on a failure.
// A change of the `slots` document wakes zsync.c; the device count goes to aimon_net.c.
static BOOL wait_post(long long *since, char *why, int cch)
{
    Buf body = {0};
    char key[TP_KEY_MAX], *resp = NULL;
    const char *v, *p;
    BOOL boot = *since == 0, touched = FALSE;

    why[0] = 0;
    if (!get_shared(key, sizeof(key))) { snprintf(why, cch, "inactive"); return FALSE; }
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
        if (n > 0) aimon_set_device_count((int)n);
        p = jfind(v, "docs");
        if (!boot && p && *p == '{' && jfind(p, "slots")) post_kind(TP_RES_SLOTS);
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
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread: applying answers

static void refresh_active(void);

// The reason a claim sends: "lease" once another device's lease has run out,
// else the trigger's own reason. The server still turns it into "first" when
// nobody held her before.
static const char *claim_reason(const char *fallback)
{
    if (g_other_known && (long)(GetTickCount() - g_other_expire) >= 0) return "lease";
    return fallback;
}

static void apply_doc(TpResult *r, const char *where)
{
    BOOL owner_me = r->has_owner && strcmp(r->owner, g_me) == 0;
    BOOL live = r->has_owner && !owner_me && r->lease > r->nowms;
    BOOL first_claim = g_boot_pending && g_active && !r->has_owner;

    g_got_reply = TRUE;
    if (g_boot_pending) g_boot_pending = FALSE;
    g_last_ok = GetTickCount();
    if (r->kind == TP_RES_CLAIM || r->kind == TP_RES_SEND) g_last_renew = g_last_ok;
    g_seq = r->seq;
    g_has_owner = r->has_owner;
    if (r->exp >= 0) g_exp = (int)(r->exp > 2000000000 ? 2000000000 : r->exp);

    if (owner_me) {
        if (!g_owner) app_log(L"tailmon: this PC holds her (%hs)", where);
        g_owner = TRUE;
        g_other_known = FALSE;
        g_other_expire = 0;
        if (secretary_presence_hidden()) {
            app_log(L"tailmon: arrive from %hs", where);
            secretary_presence_arrive(r->has_state ? r->state : NULL);
        }
    } else if (!r->has_owner) {
        if (g_owner) app_log(L"tailmon: nobody holds her (%hs)", where);
        g_owner = FALSE;
        g_other_known = FALSE;
        g_other_expire = 0;
        if (secretary_presence_hidden()) {
            app_log(L"tailmon: arrive (no owner)");
            secretary_presence_arrive(NULL);
        }
        if (first_claim) enqueue(TP_CMD_CLAIM, "first", 0);
    } else {
        if (g_owner) app_log(L"tailmon: lost her to %hs (%hs)", r->owner, where);
        g_owner = FALSE;
        g_other_known = TRUE;
        if (live) {
            long long left = r->lease - r->nowms;
            g_other_expire = GetTickCount() + (DWORD)(left > 0 ? left : 0);
            if (!secretary_presence_hidden()) {
                app_log(L"tailmon: leave, %hs holds her", r->owner);
                secretary_presence_leave();
            }
        } else {
            LASTINPUTINFO lii = {sizeof(lii), 0};
            g_other_expire = GetTickCount();
            // An expired lease is taken only by a device in use: claim now if
            // the user touched this PC in the last minute, else the next
            // claim trigger does it. She stays hidden until the claim lands.
            if (GetLastInputInfo(&lii) && GetTickCount() - lii.dwTime < 60000) {
                app_log(L"tailmon: %hs let the lease run out, claiming", r->owner);
                enqueue(TP_CMD_CLAIM, "lease", 0);
            } else if (!secretary_presence_hidden()) {
                app_log(L"tailmon: leave, %hs holds her (lease ran out)", r->owner);
                secretary_presence_leave();
            }
        }
    }
}

void tailmon_presence_on_done(LPARAM lp)
{
    TpResult *r = (TpResult *)lp;

    if (!r) return;
    if (!r->ok) {
        app_log(L"tailmon: %hs", r->why[0] ? r->why : "failed");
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
                         L"아직 이 Aimon을 받은 폰이 없어요.\n"
                         L"폰에 Aimon 앱을 깔고 트레이 메뉴의 '기기 연결' 코드를 입력한 뒤 앱에서 켜 두면 그다음부터 보낼 수 있어요.");
        } else {
            apply_doc(r, "send");
        }
        break;
    case TP_RES_TICK:
        enqueue_get();
        break;
    case TP_RES_SLOTS:
        zsync_kick();
        break;
    default:
        apply_doc(r, "change");
        break;
    }
    free(r);
}

// ---------------------------------------------------------------------------
// UI thread: settings, start and stop

static void refresh_active(void)
{
    char key[TP_KEY_MAX];
    BOOL present = read_key(key, sizeof(key));
    BOOL want = present && g_cfg.secretary_cross_device && g_cfg.secretary_enabled;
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
        app_log(L"tailmon: %hs", want ? "on" : "off");
        if (!want && secretary_presence_hidden()) secretary_presence_arrive(NULL);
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
    g_owner = FALSE;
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
        if (g_active && g_got_reply && !g_owner)
            enqueue(TP_CMD_CLAIM, claim_reason("unlock"), 0);
        break;
    case TP_EV_RESUME:
    case TP_EV_INPUT:
        if (g_active && g_got_reply && !g_owner)
            enqueue(TP_CMD_CLAIM, claim_reason("input"), 0);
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
        if (g_active && g_owner && dt <= 10000 && !secretary_presence_hidden() && input_screen_on())
            g_shown_ms += dt;
    }
    if (!g_active) return;
    if (g_owner && (long)(now - g_last_renew) >= TP_RENEW_MS) {
        g_last_renew = now;
        enqueue(TP_CMD_RENEW, "", g_seq);
    }
    if ((long)(now - g_last_get) >= TP_GET_MS) {
        g_last_get = now;
        enqueue_get();
    }
    if (secretary_presence_hidden() && (long)(now - g_last_ok) >= TP_FAIL_OPEN_MS) {
        app_log(L"tailmon: no answer for 10 min, showing her again");
        secretary_presence_arrive(NULL);
    }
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
    return g_inited && g_active && g_owner && g_got_reply;
}

// The identity changed (registered, or this PC joined another account): read the new account's
// presence as on a fresh start.
void tailmon_presence_identity_changed(void)
{
    if (!g_inited) return;
    g_got_reply = FALSE;
    g_boot_pending = TRUE;
    g_owner = FALSE;
    g_other_known = FALSE;
    g_seq = 0;
    g_exp = -1;
    g_shown_ms = 0;
    wipe(g_key, sizeof(g_key));   // forces refresh_active to see a change
    g_key_present = FALSE;
    refresh_active();
    if (g_active) enqueue_get();
}
