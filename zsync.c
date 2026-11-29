// zsync.c - Tailmon's shortcut slots (1-9) shared by every PC paired with z.
//
// The owner's PCs carry a z device key (%USERPROFILE%\.config\me\z-device-key,
// written by z pairing). When it is there, this module keeps the slots in the z
// database document settings/v-shortcuts ({slots: {"1": "label | target"},
// updated, by}) and merges per slot, three-way, against what this PC last
// synced (HKCU\Software\vim mouse\Secretary\Sync):
//   changed only here -> pushed; changed only in z -> saved into vim.ini;
//   changed in both  -> this PC wins; cleared on one side -> cleared everywhere.
// The first sync on a PC (no record yet) keeps every filled local slot and takes
// the rest from z. No key file, or [secretary] sync_folder = off: nothing runs.
// The network runs on a worker thread; the UI thread only formats, compares and
// saves. Runs 3 s after start, 2 s after the slots change on disk, else every
// 5 minutes.
#include "common.h"
#include "version.h"

#include <wininet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZSYNC_HOST L"script.google.com"
#define ZSYNC_PATH L"/macros/s/AKfycbxwj-mGgYm49r85I8YaZrTEPAb7qeL3ylEKBtpx0VwHN9-NIEIlEsSKuYaZrot3-G0n/exec"
#define ZSYNC_DOC "settings/v-shortcuts"
#define ZSYNC_REG L"Software\\vim mouse\\Secretary\\Sync"
#define ZSYNC_FIRST_MS 3000
#define ZSYNC_SOON_MS 2000
#define ZSYNC_PERIOD_MS (5 * 60 * 1000)
#define ZSYNC_TIMEOUT_MS 30000
#define ZSYNC_MAX_BODY (1 << 20)
#define ZSYNC_KEY_MAX 512
#define SLOT_MAX (80 * 3 + 3 + SECRETARY_TARGET_MAX * 3 + 1) // UTF-8 "label | target"

typedef struct { char s[SECRETARY_SLOTS][SLOT_MAX]; } Slots;

typedef struct {
    Slots local, base, merged;
    BOOL seeded, ok;
    char key[ZSYNC_KEY_MAX];
    char why[160];
} Job;

static BOOL g_busy, g_again, g_applying;

// SecureZeroMemory is missing from MinGW.org; volatile keeps the stores.
static void wipe(void *p, size_t n)
{
    volatile char *v = (volatile char *)p;
    while (n--) *v++ = 0;
}

// ---------------------------------------------------------------------------
// Growing UTF-8 buffer and a small JSON reader / writer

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

static void buf_json(Buf *b, const char *s)   // s as a JSON string literal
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

// p at '"': decodes into out (cleared first); returns the char after the closing quote.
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

// The value of member `key` of the object at p, or NULL.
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

// ---------------------------------------------------------------------------
// Slots on this PC

static void format_slots(Slots *out)
{
    int i;
    ZeroMemory(out, sizeof(*out));
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        const SecretaryShortcut *s = &g_cfg.secretary_shortcuts[i];
        int n;
        if (!s->target[0] || !s->label[0]) continue;
        n = WideCharToMultiByte(CP_UTF8, 0, s->label, -1, out->s[i], SLOT_MAX - 4, NULL, NULL);
        if (n <= 0) { out->s[i][0] = 0; continue; }
        strcat(out->s[i], " | ");
        n = WideCharToMultiByte(CP_UTF8, 0, s->target, -1, out->s[i] + strlen(out->s[i]),
                                (int)(SLOT_MAX - strlen(out->s[i])), NULL, NULL);
        if (n <= 0) out->s[i][0] = 0;
    }
}

static BOOL slots_equal(const Slots *a, const Slots *b)
{
    int i;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (strcmp(a->s[i], b->s[i]) != 0) return FALSE;
    return TRUE;
}

// "label | target" -> entry; FALSE if it is not a valid shortcut here.
static BOOL parse_slot(const char *s, SecretaryShortcut *e)
{
    WCHAR *w = (WCHAR *)malloc(SLOT_MAX * sizeof(WCHAR)), *bar, *label, *target, *end;
    BOOL ok = FALSE;
    ZeroMemory(e, sizeof(*e));
    if (!w) return FALSE;
    if (!s[0]) { free(w); return TRUE; }   // cleared slot
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, SLOT_MAX) > 0 && (bar = wcschr(w, L'|')) != NULL) {
        *bar = 0;
        label = w; target = bar + 1;
        while (*label == L' ') ++label;
        while (*target == L' ') ++target;
        for (end = bar; end > label && end[-1] == L' ';) *--end = 0;
        for (end = target + wcslen(target); end > target && end[-1] == L' ';) *--end = 0;
        if (*label && wcslen(label) < 80 && wcslen(target) < SECRETARY_TARGET_MAX) {
            wcscpy(e->label, label);
            wcscpy(e->target, target);
            ok = secretary_shortcut_valid(e) && e->target[0];
        }
    }
    free(w);
    return ok;
}

static BOOL read_base(Slots *base)
{
    HKEY k;
    DWORD seeded = 0, n = sizeof(seeded);
    WCHAR name[2] = L"1", *w;
    int i;
    ZeroMemory(base, sizeof(*base));
    if (RegOpenKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, KEY_READ, &k) != ERROR_SUCCESS) return FALSE;
    RegQueryValueExW(k, L"seeded", NULL, NULL, (BYTE *)&seeded, &n);
    w = (WCHAR *)malloc(SLOT_MAX * sizeof(WCHAR));
    for (i = 0; w && i < SECRETARY_SLOTS; ++i) {
        DWORD type = 0, size = (SLOT_MAX - 1) * sizeof(WCHAR);
        name[0] = (WCHAR)(L'1' + i);
        if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)w, &size) == ERROR_SUCCESS && type == REG_SZ) {
            w[size / sizeof(WCHAR)] = 0;
            if (WideCharToMultiByte(CP_UTF8, 0, w, -1, base->s[i], SLOT_MAX, NULL, NULL) <= 0)
                base->s[i][0] = 0;
        }
    }
    free(w);
    RegCloseKey(k);
    return seeded == 1;
}

static void write_base(const Slots *s)
{
    HKEY k;
    DWORD one = 1;
    WCHAR name[2] = L"1", *w = (WCHAR *)malloc(SLOT_MAX * sizeof(WCHAR));
    int i;
    if (!w) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        for (i = 0; i < SECRETARY_SLOTS; ++i) {
            name[0] = (WCHAR)(L'1' + i);
            if (!s->s[i][0] || MultiByteToWideChar(CP_UTF8, 0, s->s[i], -1, w, SLOT_MAX) <= 0) {
                RegDeleteValueW(k, name);
                continue;
            }
            RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)w, (DWORD)((wcslen(w) + 1) * sizeof(WCHAR)));
        }
        RegSetValueExW(k, L"seeded", 0, REG_DWORD, (const BYTE *)&one, sizeof(one));
        RegCloseKey(k);
    }
    free(w);
}

static BOOL read_key(char *out, int cch)
{
    WCHAR home[MAX_PATH], path[MAX_PATH];
    HANDLE f;
    DWORD got = 0;
    char *p, *e;
    out[0] = 0;
    if (_wcsicmp(g_cfg.secretary_sync_folder, L"off") == 0) return FALSE;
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

// ---------------------------------------------------------------------------
// Worker: z API calls

static char *zpost(const char *body, char *why, int cch)
{
    HINTERNET net = NULL, con = NULL, req = NULL;
    DWORD timeout = ZSYNC_TIMEOUT_MS, status = 0, len = sizeof(status);
    Buf out = {0};
    char chunk[8192];

    net = InternetOpenW(L"vim-mouse/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) { snprintf(why, cch, "InternetOpen %lu", GetLastError()); goto done; }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    con = InternetConnectW(net, ZSYNC_HOST, INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    if (!con) { snprintf(why, cch, "connect %lu", GetLastError()); goto done; }
    // Apps Script answers the POST with a redirect to its result; WinINet follows it as a GET.
    req = HttpOpenRequestW(con, L"POST", ZSYNC_PATH, NULL, NULL, NULL,
                           INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                               INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI,
                           0);
    if (!req) { snprintf(why, cch, "request %lu", GetLastError()); goto done; }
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
        if (out.len + got > ZSYNC_MAX_BODY) { snprintf(why, cch, "answer too large"); break; }
        buf_add(&out, chunk, got);
    }
done:
    if (req) InternetCloseHandle(req);
    if (con) InternetCloseHandle(con);
    if (net) InternetCloseHandle(net);
    if (why[0] || out.failed) { free(out.p); return NULL; }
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
        snprintf(why, cch, "z: %.140s", err && jstr(err, &e) ? e.p : "unexpected answer");
        free(e.p);
    }
    return NULL;
}

static DWORD WINAPI zsync_worker(LPVOID param)
{
    Job *j = (Job *)param;
    Slots *remote = (Slots *)calloc(1, sizeof(Slots));
    Buf body = {0}, doc = {0}, val = {0}, ops = {0};
    char *resp = NULL, name[2] = "1", num[32], host[MAX_COMPUTERNAME_LENGTH + 1] = "PC";
    const char *v, *slots;
    BOOL have_doc = FALSE, differ = FALSE;
    DWORD hn = sizeof(host);
    int i;

    if (!remote) { snprintf(j->why, sizeof(j->why), "out of memory"); goto done; }
    buf_str(&body, "{\"fn\":\"dbGet\",\"args\":[\"" ZSYNC_DOC "\"],\"t\":");
    buf_json(&body, j->key);
    buf_str(&body, "}");
    if (body.failed || !(resp = zpost(body.p, j->why, sizeof(j->why)))) goto done;
    if (!(v = zresult(resp, j->why, sizeof(j->why)))) goto done;
    if (*v == '"') {
        if (!jstr(v, &doc)) { snprintf(j->why, sizeof(j->why), "bad document"); goto done; }
        have_doc = TRUE;
        if ((slots = jfind(doc.p, "slots")) != NULL)
            for (i = 0; i < SECRETARY_SLOTS; ++i) {
                const char *s;
                name[0] = (char)('1' + i);
                if ((s = jfind(slots, name)) != NULL && *s == '"' && jstr(s, &val) && val.len < SLOT_MAX)
                    strcpy(remote->s[i], val.p);
            }
    }
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        const char *lo = j->local.s[i], *re = remote->s[i], *ba = j->base.s[i];
        const char *m = j->seeded ? (strcmp(lo, ba) != 0 ? lo : re) : (lo[0] ? lo : re);
        strcpy(j->merged.s[i], m);
        if (strcmp(m, re) != 0) differ = TRUE;
    }
    if (differ || !have_doc) {
        GetComputerNameA(host, &hn);
        buf_str(&ops, "[{\"op\":\"set\",\"path\":\"" ZSYNC_DOC "\",\"data\":{\"slots\":{");
        for (i = 0, differ = FALSE; i < SECRETARY_SLOTS; ++i) {
            if (!j->merged.s[i][0]) continue;
            if (differ) buf_str(&ops, ",");
            name[0] = (char)('1' + i);
            buf_json(&ops, name);
            buf_str(&ops, ":");
            buf_json(&ops, j->merged.s[i]);
            differ = TRUE;
        }
        {
            FILETIME ft;
            ULONGLONG t;
            char *d = num + sizeof(num) - 1;
            GetSystemTimeAsFileTime(&ft);
            t = (((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL) / 10000;
            *d = 0;   // decimal by hand: %llu differs between the two C runtimes
            do { *--d = (char)('0' + (int)(t % 10)); t /= 10; } while (t && d > num);
            memmove(num, d, strlen(d) + 1);
        }
        buf_str(&ops, "},\"updated\":");
        buf_str(&ops, num);
        buf_str(&ops, ",\"by\":");
        buf_json(&ops, host);
        buf_str(&ops, "}}]");
        body.len = 0;
        buf_str(&body, "{\"fn\":\"dbWrite\",\"args\":[");
        if (!ops.failed) buf_json(&body, ops.p);
        buf_str(&body, "],\"t\":");
        buf_json(&body, j->key);
        buf_str(&body, "}");
        free(resp);
        if (ops.failed || body.failed || !(resp = zpost(body.p, j->why, sizeof(j->why)))) goto done;
        if (!zresult(resp, j->why, sizeof(j->why))) goto done;
    }
    j->ok = TRUE;
done:
    wipe(j->key, sizeof(j->key));
    if (body.p) wipe(body.p, body.len);
    free(body.p); free(doc.p); free(val.p); free(ops.p); free(resp); free(remote);
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_ZSYNC_DONE, 0, (LPARAM)j)) free(j);
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread

static void schedule(UINT ms)
{
    if (g_main_wnd) SetTimer(g_main_wnd, ZSYNC_TIMER, ms, NULL);
}

void zsync_start(void)
{
    char key[ZSYNC_KEY_MAX];
    if (read_key(key, sizeof(key))) schedule(ZSYNC_FIRST_MS);
    wipe(key, sizeof(key));
}

void zsync_on_timer(void)
{
    Job *j;
    HANDLE th;

    schedule(ZSYNC_PERIOD_MS);
    if (g_busy) { g_again = TRUE; return; }
    j = (Job *)calloc(1, sizeof(Job));
    if (!j) return;
    if (!read_key(j->key, sizeof(j->key))) { free(j); return; }
    format_slots(&j->local);
    j->seeded = read_base(&j->base);
    g_busy = TRUE;
    g_again = FALSE;
    th = CreateThread(NULL, 0, zsync_worker, j, 0, NULL);
    if (!th) { g_busy = FALSE; wipe(j->key, sizeof(j->key)); free(j); return; }
    CloseHandle(th);
}

void zsync_config_changed(void)
{
    Slots *now, *base;
    BOOL seeded;
    char key[ZSYNC_KEY_MAX];

    if (g_applying || !read_key(key, sizeof(key))) return;
    wipe(key, sizeof(key));
    now = (Slots *)malloc(sizeof(Slots));
    base = (Slots *)malloc(sizeof(Slots));
    if (now && base) {
        format_slots(now);
        seeded = read_base(base);
        if (!seeded || !slots_equal(now, base)) {
            if (g_busy) g_again = TRUE;
            else schedule(ZSYNC_SOON_MS);
        }
    }
    free(now);
    free(base);
}

void zsync_on_done(LPARAM lp)
{
    Job *j = (Job *)lp;
    Slots *now = (Slots *)malloc(sizeof(Slots));
    int i, saved = 0;

    g_busy = FALSE;
    if (!j) { free(now); return; }
    if (!j->ok) {
        app_log(L"zsync: %hs", j->why);
    } else if (now) {
        format_slots(now);
        if (!slots_equal(now, &j->local)) {
            g_again = TRUE;   // edited while the worker ran: merge again with the new slots
        } else {
            g_applying = TRUE;
            for (i = 0; i < SECRETARY_SLOTS; ++i) {
                SecretaryShortcut e;
                if (strcmp(j->merged.s[i], now->s[i]) == 0) continue;
                if (parse_slot(j->merged.s[i], &e) && secretary_save_setting(i, &e, 0)) ++saved;
            }
            g_applying = FALSE;
            write_base(&j->merged);
            if (saved) app_log(L"zsync: %d shortcut slot(s) from z", saved);
        }
    }
    free(now);
    free(j);
    if (g_again) { g_again = FALSE; schedule(ZSYNC_SOON_MS); }
}
