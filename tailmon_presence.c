// tailmon_presence.c - Tailmon on one device at a time across the owner's PCs
// running vim.exe and the Android phone (the z app). The z database document
// tailmon/presence decides who holds her:
//   {ver:1, owner:"pc:<COMPUTERNAME>"|"android:<12 hex>"|null, kind, name,
//    seq, at, lease (server ms), reason, lastPc, lastAndroid, state, now}
// The z server (server/Code.js, docs/TAILMON.md) answers tailmonClaim /
// tailmonSend / tailmonRenew / tailmonGet with the full document plus `now`,
// and dbWait long-polls the change feed.
//
// Active only when the z device key (%USERPROFILE%\.config\me\z-device-key)
// exists, [secretary] cross_device = on (default) and the secretary is
// enabled. Then this PC claims Tailmon when it is not the owner and the user
// comes back (first input after >= 5 min idle, session unlock, resume), or on
// start with no owner. The holder renews every 60 s. Any other device owning
// her with a live lease hides her through secretary_presence_leave(); winning
// her back arrives her with secretary_presence_arrive().
//
// Threads: a command worker (claims, renews, sends, gets) with a small queue,
// a dbWait long-poll thread (aborted at shutdown by closing its WinINet
// handles) and an input poll thread (GetLastInputInfo once a second). HTTP
// never runs on the UI thread; results come back as WM_APP_TAILMON_DONE and
// every secretary_presence_* call happens there. Until the server functions
// exist every error degrades to today's behaviour: Tailmon is shown.
#include "common.h"
#include "version.h"

#include <wininet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TP_HOST L"script.google.com"
#define TP_PATH L"/macros/s/AKfycbxwj-mGgYm49r85I8YaZrTEPAb7qeL3ylEKBtpx0VwHN9-NIEIlEsSKuYaZrot3-G0n/exec"
#define TP_DOC  "tailmon/presence"

#define TP_KEY_MAX     512
#define TP_STATE_MAX   4096
#define TP_OWNER_MAX   80
#define TP_NAME_MAX    64
#define TP_EP_MAX      80
#define TP_MAX_BODY    (1 << 20)

#define TP_CMD_TIMEOUT  20000
#define TP_WAIT_MS      25000      // dbWait's longest wait (server WAIT_MAX)
#define TP_WAIT_TIMEOUT 35000      // HTTP timeout for a dbWait call
#define TP_TICK_MS      1000       // GetLastInputInfo poll
#define TP_RENEW_MS     60000      // holder renews her lease this often
#define TP_GET_MS       300000     // tailmonGet this often as well
#define TP_IDLE_CLAIM_MS (5 * 60 * 1000) // first input after this idle claims
#define TP_FAIL_OPEN_MS (10 * 60 * 1000) // hidden with no success this long -> show again
#define TP_RETRY_MS     60000      // dbWait retry after an error (server not deployed)
#define TP_QUEUE        16

// Skip every path but tailmon/presence in dbWait/dbSync, so since=0 returns
// the current seq/epoch and at most that one document, never the whole base.
#define TP_SKIP "^(?!tailmon/presence$).*"

enum { TP_CMD_CLAIM = 1, TP_CMD_RENEW, TP_CMD_SEND, TP_CMD_GET };
enum { TP_RES_GET = 1, TP_RES_CLAIM, TP_RES_RENEW, TP_RES_SEND, TP_RES_TICK };
// TP_RES_TICK carries no document; the UI thread answers it with tailmonGet.

typedef struct {
    int  kind;
    BOOL ok;
    char why[192];
    BOOL has_owner;
    char owner[TP_OWNER_MAX];
    long long seq, lease, nowms;
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
} TpResult;

typedef struct {
    int  kind;
    char reason[16];
    long long seq;
    BOOL has_state;
    char state[TP_STATE_MAX + 1];
} TpCmd;

typedef struct { HINTERNET net, con, req; } TpHandles;

static char       g_me[TP_OWNER_MAX];      // "pc:<COMPUTERNAME uppercase>"
static char       g_pcname[TP_NAME_MAX];   // the computer name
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

static BOOL read_key(char *out, int cch)
{
    WCHAR home[MAX_PATH], path[MAX_PATH];
    HANDLE f;
    DWORD got = 0;
    char *p, *e;

    out[0] = 0;
    if (GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH) == 0) return FALSE;
    _snwprintf(path, MAX_PATH, L"%ls\\.config\\me\\z-device-key", home);
    path[MAX_PATH - 1] = 0;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile(f, out, (DWORD)cch - 1, &got, NULL);
    CloseHandle(f);
    out[got] = 0;
    for (p = out; *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || (unsigned char)*p == 0xEF ||
                  (unsigned char)*p == 0xBB || (unsigned char)*p == 0xBF; ++p) {}
    memmove(out, p, strlen(p) + 1);
    for (e = out + strlen(out); e > out && (unsigned char)e[-1] <= ' ';) *--e = 0;
    for (p = out; *p; ++p)
        if ((unsigned char)*p <= ' ' || (unsigned char)*p >= 0x7F || *p == '"' || *p == '\\') return FALSE;
    return out[0] != 0;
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
    net = InternetOpenW(L"vim-mouse/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) { snprintf(why, cch, "InternetOpen %lu", GetLastError()); goto done; }
    if (!h_reg(h, 0, net)) { snprintf(why, cch, "stopping"); net = NULL; goto done; }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    con = InternetConnectW(net, TP_HOST, INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    if (!con) { snprintf(why, cch, "connect %lu", GetLastError()); goto done; }
    if (!h_reg(h, 1, con)) { snprintf(why, cch, "stopping"); con = NULL; goto done; }
    req = HttpOpenRequestW(con, L"POST", TP_PATH, NULL, NULL, NULL,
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

// {"ok":true,"v":...}: returns a pointer to v, or NULL (why says what z said).
static const char *zresult(const char *resp, char *why, int cch)
{
    const char *ok = jfind(resp, "ok");
    if (ok && strncmp(ok, "true", 4) == 0) return jfind(resp, "v");
    {
        Buf e = {0};
        const char *err = jfind(resp, "error");
        snprintf(why, cch, "z: %.150s", err && jstr(err, &e) ? e.p : "unexpected answer");
        free(e.p);
    }
    return NULL;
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
    buf_str(b, "{\"fn\":\"");
    switch (c->kind) {
    case TP_CMD_CLAIM: buf_str(b, "tailmonClaim"); break;
    case TP_CMD_RENEW: buf_str(b, "tailmonRenew"); break;
    case TP_CMD_SEND:  buf_str(b, "tailmonSend"); break;
    default:           buf_str(b, "tailmonGet"); break;
    }
    buf_str(b, "\",\"args\":[");
    if (c->kind == TP_CMD_CLAIM) {
        buf_json(b, g_me);
        buf_str(b, ",\"pc\",");
        buf_json(b, g_pcname);
        buf_str(b, ",");
        buf_json(b, c->reason);
        buf_str(b, ",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
    } else if (c->kind == TP_CMD_RENEW) {
        buf_json(b, g_me);
        buf_str(b, ",");
        buf_num(b, c->seq);
        buf_str(b, ",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
    } else if (c->kind == TP_CMD_SEND) {
        buf_json(b, g_me);
        buf_str(b, ",\"android\",");
        if (c->has_state) buf_json(b, c->state); else buf_json(b, "");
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
// Long poll: dbWait since/epoch, aborted at shutdown by closing its handles

// One dbWait. The skip pattern leaves every path out but tailmon/presence, so
// even the bootstrap full sync (since 0) carries only that one small document,
// never the whole database. Returns TRUE when this answer should make the UI
// thread read the document again; why is set only on a failure.
static BOOL wait_post(long long *since, char *ep, int epcch, char *why, int cch)
{
    Buf body = {0};
    char key[TP_KEY_MAX], *resp = NULL;
    const char *v;
    BOOL boot = !ep[0];

    why[0] = 0;
    if (!get_shared(key, sizeof(key))) { snprintf(why, cch, "inactive"); return FALSE; }
    buf_str(&body, "{\"fn\":\"dbWait\",\"args\":[");
    buf_num(&body, *since);
    buf_str(&body, ",");
    buf_json(&body, TP_SKIP);
    buf_str(&body, ",");
    buf_json(&body, ep);
    buf_str(&body, ",");
    buf_num(&body, boot ? 0 : TP_WAIT_MS);
    buf_str(&body, "],\"t\":");
    buf_json(&body, key);
    buf_str(&body, "}");
    wipe(key, sizeof(key));
    if (body.failed || !(resp = zpost(body.p, boot ? TP_CMD_TIMEOUT : TP_WAIT_TIMEOUT,
                                      &g_wh, why, cch))) {
        if (!why[0]) snprintf(why, cch, "no answer");
        free(body.p);
        return FALSE;
    }
    v = zresult(resp, why, cch);
    if (v) {
        // dbWait answers like dbGet: v is a JSON *string* holding the answer.
        Buf ub = {0};
        const char *p = v;
        if (*p == '"' && !jstr(p, &ub)) {
            snprintf(why, cch, "bad answer");
        } else {
            long long rseq, before = *since;
            BOOL rewritten = FALSE, touched = FALSE;
            const char *root;
            if (*p == '"') p = ub.p;
            root = p;
            rseq = parse_ll(jfind(root, "seq"));
            p = jfind(root, "epoch");
            if (p && *p == '"') {
                Buf e = {0};
                if (jstr(p, &e)) {
                    if (ep[0] && strcmp(ep, e.p) != 0) rewritten = TRUE;
                    snprintf(ep, epcch, "%s", e.p);
                }
                free(e.p);
            }
            *since = rseq > 0 ? rseq : *since;
            // Any move of the feed past `since` reads the document again: the
            // shape of `docs` is the server's business, one tailmonGet is cheap.
            p = jfind(root, "docs");
            if ((p && *p == '[' && strstr(p, TP_DOC) != NULL) || rseq > before) touched = TRUE;
            free(ub.p);
            free(body.p);
            free(resp);
            if (boot) return FALSE;   // start already asks for the document
            return rewritten || touched;
        }
        free(ub.p);
    }
    free(body.p);
    free(resp);
    return FALSE;
}

static void post_tick(void)
{
    TpResult *r = (TpResult *)calloc(1, sizeof(TpResult));
    if (!r) return;
    r->kind = TP_RES_TICK;
    r->ok = TRUE;   // a wake-up, not a failure: the UI thread reads the document
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_TAILMON_DONE, 0, (LPARAM)r)) free(r);
}

static DWORD WINAPI wait_worker(LPVOID param)
{
    long long since = 0;
    char ep[TP_EP_MAX];
    BOOL had_error = FALSE;
    (void)param;
    ep[0] = 0;

    while (!stopping()) {
        char why[192], key[TP_KEY_MAX];
        BOOL active, touched;

        active = get_shared(key, sizeof(key));
        wipe(key, sizeof(key));
        if (!active) {
            WaitForSingleObject(g_stop_ev, 5000);
            since = 0;
            ep[0] = 0;
            had_error = FALSE;
            continue;
        }
        touched = wait_post(&since, ep, sizeof(ep), why, sizeof(why));
        if (stopping()) break;
        if (why[0]) {
            had_error = TRUE;
            WaitForSingleObject(g_stop_ev, TP_RETRY_MS);
            since = 0;
            ep[0] = 0;
        } else if (touched) {
            post_tick();
        } else if (had_error) {
            had_error = FALSE;
            post_tick();   // the network came back: read the document again
        } else if (ep[0] && since == 0) {
            WaitForSingleObject(g_stop_ev, 5000);   // empty database: no full-sync loop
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
            tray_balloon(L"\ud3f0\uc73c\ub85c \ubcf4\ub0b4\uae30",
                         L"\uc544\uc9c1 Tailmon\uc744 \ubc1b\uc740 \ud3f0\uc774 \uc5c6\uc5b4\uc694.\n"
                         L"\ud734\ub300\ud3f0\uc5d0\uc11c Tailmon\uc744 \ud55c \ubc88 \ucf1c \ub450\uba74 \uadf8\ub2e4\uc74c\ubd80\ud130 \ubcf4\ub0bc \uc218 \uc788\uc2b5\ub2c8\ub2e4.");
        } else {
            apply_doc(r, "send");
        }
        break;
    case TP_RES_TICK:
        enqueue_get();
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
    DWORD n = sizeof(g_pcname);
    int i;

    if (g_inited) return;
    g_me[0] = 0;
    g_pcname[0] = 0;
    if (GetComputerNameA(g_pcname, &n)) g_pcname[n] = 0;
    if (g_pcname[0]) {
        snprintf(g_me, sizeof(g_me), "pc:%s", g_pcname);
        for (i = 3; g_me[i]; ++i)
            if (g_me[i] >= 'a' && g_me[i] <= 'z') g_me[i] = (char)(g_me[i] - 'a' + 'A');
    } else {
        snprintf(g_me, sizeof(g_me), "pc:PC");
        snprintf(g_pcname, sizeof(g_pcname), "PC");
    }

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
        refresh_active();   // the key file may have appeared (z pairing)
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

BOOL tailmon_presence_can_send(void)
{
    return g_inited && g_active && g_owner && g_got_reply;
}
