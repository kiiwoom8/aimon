// aimon_net.c - this PC's identity on the Aimon server (docs/SERVER.md) and the calls every module shares.
//
// Identity: %APPDATA%\Aimon\device (three lines: device key "ak1.<64 hex>", device id "pc:<12 hex>", account
// id, and a fourth with the Google address once signed in), written atomically (temp file + MoveFileEx).
// Google sign-in is the only way in (Kim 2026-11-30: "always login and sync with google account (no other
// method). if not logged, can't use"): loginStart, the sign-in page in the default browser, loginPoll until the
// page is done; the PC then has a key in that Google account (docs/SERVER.md). Until then the pet is not shown
// and the Aimon 계정 window asks at every start. A key the server refuses ("auth:") is dropped; an identity
// without an address (an account from before 2026-11-30) signs in and keeps that account's pet.
// The web page: webCode gives a one-time link that opens server/web.html signed in, shown in an app window.
//
// Threads: aimon_post blocks and runs on workers only; identity reads take a lock; results reach the UI
// thread as WM_APP_AIMON_DONE (lParam = malloc'd AimonResult, freed by aimon_on_done).
#include "common.h"
#include "aimon_text.h"
#include "aimon_aware.h"
#include "version.h"

#include <wininet.h>
#include <shlobj.h>
#include <shellapi.h>
#ifndef SHGFP_TYPE_CURRENT
#define SHGFP_TYPE_CURRENT 0
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AIMON_TIMEOUT_MS 30000
#define AIMON_MAX_BODY   (1 << 20)

static CRITICAL_SECTION g_id_cs;
static BOOL g_id_cs_ready;
static volatile LONG g_logging_in;
static volatile LONG g_web_opening;
static volatile LONG g_web_client;    // the worker hands the address to Aimon's own window (aimon_web.c), not to Chrome
static volatile LONG g_devices;   // devices in the account, from the last wait answer (0 = unknown)

static void wipe(void *p, size_t n)
{
    volatile char *v = (volatile char *)p;
    while (n--) *v++ = 0;
}

static void id_lock(void)
{
    if (!g_id_cs_ready) { InitializeCriticalSection(&g_id_cs); g_id_cs_ready = TRUE; }
    EnterCriticalSection(&g_id_cs);
}

static void id_unlock(void) { LeaveCriticalSection(&g_id_cs); }

static BOOL id_path(WCHAR *out, int cch, BOOL temp)
{
    WCHAR dir[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, dir))) return FALSE;
    _snwprintf(out, cch, L"%ls\\Aimon\\%ls", dir, temp ? L"device.tmp" : L"device");
    out[cch - 1] = 0;
    return TRUE;
}

static BOOL printable(const char *s)
{
    if (!*s) return FALSE;
    for (; *s; ++s)
        if ((unsigned char)*s <= ' ' || (unsigned char)*s >= 0x7F || *s == '"' || *s == '\\') return FALSE;
    return TRUE;
}

BOOL aimon_identity(AimonId *out)
{
    WCHAR path[MAX_PATH];
    HANDLE f;
    char buf[640], *line[4], *p;
    DWORD got = 0;
    int i;

    ZeroMemory(out, sizeof(*out));
    if (!id_path(path, MAX_PATH, FALSE)) return FALSE;
    id_lock();
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        ReadFile(f, buf, sizeof(buf) - 1, &got, NULL);
        CloseHandle(f);
    }
    id_unlock();
    buf[got] = 0;
    for (p = buf, i = 0; i < 4; ++i) {
        line[i] = p;
        while (*p && *p != '\r' && *p != '\n') ++p;
        while (*p == '\r' || *p == '\n') *p++ = 0;
    }
    if (strncmp(line[0], "ak1.", 4) != 0 || strlen(line[0]) >= sizeof(out->key) || !printable(line[0]) ||
        strncmp(line[1], "pc:", 3) != 0 || strlen(line[1]) >= sizeof(out->device) || !printable(line[1]) ||
        strlen(line[2]) >= sizeof(out->account) || !printable(line[2]) ||
        strlen(line[3]) >= sizeof(out->email) || (line[3][0] && (!printable(line[3]) || !strchr(line[3], '@')))) {
        wipe(buf, sizeof(buf));
        return FALSE;
    }
    strcpy(out->key, line[0]);
    strcpy(out->device, line[1]);
    strcpy(out->account, line[2]);
    strcpy(out->email, line[3]);
    wipe(buf, sizeof(buf));
    return TRUE;
}

static BOOL write_identity(const char *key, const char *device, const char *account, const char *email)
{
    WCHAR path[MAX_PATH], tmp[MAX_PATH], dir[MAX_PATH], *slash;
    HANDLE f;
    char buf[640];
    DWORD put = 0;
    int n;
    BOOL ok = FALSE;

    if (!id_path(path, MAX_PATH, FALSE) || !id_path(tmp, MAX_PATH, TRUE)) return FALSE;
    lstrcpynW(dir, path, MAX_PATH);
    if ((slash = wcsrchr(dir, L'\\')) != NULL) { *slash = 0; CreateDirectoryW(dir, NULL); }
    n = snprintf(buf, sizeof(buf), "%s\r\n%s\r\n%s\r\n%s\r\n", key, device, account, email ? email : "");
    if (n <= 0 || n >= (int)sizeof(buf)) return FALSE;
    id_lock();
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        ok = WriteFile(f, buf, (DWORD)n, &put, NULL) && put == (DWORD)n;
        FlushFileBuffers(f);
        CloseHandle(f);
        ok = ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(tmp);
    }
    id_unlock();
    wipe(buf, sizeof(buf));
    return ok;
}

static void drop_identity(void)
{
    WCHAR path[MAX_PATH];
    if (!id_path(path, MAX_PATH, FALSE)) return;
    id_lock();
    DeleteFileW(path);
    id_unlock();
}

BOOL aimon_signed_in(void)
{
    AimonId id;
    BOOL ok = aimon_identity(&id) && id.email[0] != 0;
    wipe(&id, sizeof(id));
    return ok;
}

int aimon_device_count(void) { return (int)InterlockedCompareExchange(&g_devices, 0, 0); }
void aimon_set_device_count(int n) { InterlockedExchange(&g_devices, n); }

// ---------------------------------------------------------------------------
// JSON helpers (the same small reader as zsync.c, kept local)

static void buf_add(AimonBuf *b, const char *s, size_t n)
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

void aimon_buf_str(AimonBuf *b, const char *s) { buf_add(b, s, strlen(s)); }

void aimon_buf_json(AimonBuf *b, const char *s)
{
    char esc[8];
    buf_add(b, "\"", 1);
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { esc[0] = '\\'; esc[1] = (char)c; buf_add(b, esc, 2); }
        else if (c < 0x20) { snprintf(esc, sizeof(esc), "\\u%04x", c); aimon_buf_str(b, esc); }
        else buf_add(b, s, 1);
    }
    buf_add(b, "\"", 1);
}

static const char *jws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

// p at '"': the string's text (escapes other than \" and \\ kept as they are: ids and codes are ASCII)
static const char *jstr_ascii(const char *p, char *out, int cch)
{
    int n = 0;
    if (!p || *p != '"') return NULL;
    for (++p; *p && *p != '"'; ++p) {
        if (*p == '\\' && p[1]) ++p;
        if (n + 1 < cch) out[n++] = *p;
    }
    out[n] = 0;
    return *p == '"' ? p + 1 : NULL;
}

// The text of string member `key` of the flat object at p (no nesting before it), or FALSE.
static BOOL jget(const char *p, const char *key, char *out, int cch)
{
    char pat[64];
    const char *at;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    at = p ? strstr(p, pat) : NULL;
    if (!at) return FALSE;
    at = jws(at + strlen(pat));
    if (!at || *at != ':') return FALSE;
    at = jws(at + 1);
    return jstr_ascii(at, out, cch) != NULL;
}

// ---------------------------------------------------------------------------
// One POST to the Aimon server (blocking; workers only)

char *aimon_post(const char *body, char *why, int cch)
{
    HINTERNET net = NULL, con = NULL, req = NULL;
    DWORD timeout = AIMON_TIMEOUT_MS, status = 0, len = sizeof(status);
    AimonBuf out = {0};
    char chunk[8192];

    char *tagged = NULL;
    why[0] = 0;
    // The language hint `l` rides in every call: the server answers in the account's language, else in this one.
    if (body[0] == '{' && body[1] != '}') {
        size_t bl = strlen(body);
        tagged = (char *)malloc(bl + 16);
        if (tagged) {
            snprintf(tagged, bl + 16, "{\"l\":\"%s\",", text_lang_code());
            strcpy(tagged + strlen(tagged), body + 1);
            body = tagged;
        }
    }
    net = InternetOpenW(L"Aimon/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) { snprintf(why, cch, "InternetOpen %lu", GetLastError()); goto done; }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    con = InternetConnectW(net, AIMON_HOST, INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    if (!con) { snprintf(why, cch, "connect %lu", GetLastError()); goto done; }
    // Apps Script answers the POST with a redirect to its result; WinINet follows it as a GET.
    req = HttpOpenRequestW(con, L"POST", AIMON_PATH, NULL, NULL, NULL,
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
        if (out.len + got > AIMON_MAX_BODY) { snprintf(why, cch, "answer too large"); break; }
        buf_add(&out, chunk, got);
    }
done:
    if (req) InternetCloseHandle(req);
    if (con) InternetCloseHandle(con);
    if (net) InternetCloseHandle(net);
    free(tagged);
    if (why[0] || out.failed || !out.p) { free(out.p); return NULL; }
    return out.p;
}

// {"ok":true,...}: TRUE; else FALSE with the server's error in why. An "auth:" error drops the identity.
BOOL aimon_ok(const char *resp, char *why, int cch)
{
    char err[200];
    const char *ok = resp ? strstr(resp, "\"ok\":") : NULL;
    if (ok && strncmp(jws(ok + 5), "true", 4) == 0) return TRUE;
    if (!jget(resp, "error", err, sizeof(err))) snprintf(err, sizeof(err), "unexpected answer");
    snprintf(why, cch, "aimon: %s", err);
    if (strncmp(err, "moved:", 6) == 0) app_log(L"aimon: this server address has moved (an old build; the update brings the new one); trying again later");
    if (strncmp(err, "auth:", 5) == 0) {
        drop_identity();
        app_log(L"aimon: the server no longer knows this PC; it registers again at the next start");
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Register, pair (workers) and their results on the UI thread

typedef struct {
    int kind;                 // AIMON_RES_*
    BOOL ok;
    char why[200];
    char url[400];            // web: the one-time page link
    char email[128];          // login, whoami: the Google address
    long long exp;            // whoami
    long long coins;          // whoami: the shop's coins (docs/SERVER.md "Shop")
    int devices;              // whoami
    char lines[2048];         // whoami: one UTF-8 line per device
    BOOL new_account;         // login: the PC moved into another account
    char form[40], line[40];  // form: the active Aimon's form and line (docs/SPECIES.md 8)
    char pet[24];             // form: the active Aimon's id (the same id at a higher stage = it evolved)
    int stage;                // form: its stage (0-2 on screen)
    int hungry;               // form: whoami's `hungry` (배고픔 is on and she has not eaten for a day; secretary_set_hungry)
} AimonResult;

static void pc_name(char *out, int cch)
{
    WCHAR w[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    if (!GetComputerNameW(w, &n) || !n || WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cch, NULL, NULL) <= 0)
        snprintf(out, cch, "PC");
}

static void post_result(AimonResult *r)
{
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_AIMON_DONE, 0, (LPARAM)r)) free(r);
}

// loginPoll answer -> identity file. TRUE when written.
static BOOL take_identity(const char *resp, char *why, int cch)
{
    char key[96], dev[64], acct[64], mail[128];
    BOOL ok = FALSE;
    if (!jget(resp, "email", mail, sizeof(mail)) || !printable(mail) || !strchr(mail, '@')) mail[0] = 0;
    if (aimon_ok(resp, why, cch) && jget(resp, "key", key, sizeof(key)) && jget(resp, "device", dev, sizeof(dev)) &&
        jget(resp, "account", acct, sizeof(acct)) && strncmp(key, "ak1.", 4) == 0 && strncmp(dev, "pc:", 3) == 0 &&
        printable(key) && printable(dev) && printable(acct))
        ok = write_identity(key, dev, acct, mail);
    else if (!why[0])
        snprintf(why, cch, "bad answer");
    wipe(key, sizeof(key));
    return ok;
}

// At start: not signed in, so the pet stays away; the account window asks for the Google sign-in.
void aimon_net_start(void)
{
    static BOOL asked;
    if (asked || aimon_signed_in()) return;
    asked = TRUE;
    app_log(L"aimon: not signed in with Google; Tailmon waits for the sign-in");
    tray_balloon(TX(T_AIMON), TX(T_N_SIGN_IN_ASK));
    aimon_pair_open();
}

// ---------------------------------------------------------------------------
// Google sign-in (tray): the page opens in the default browser; this worker waits for it (15 minutes at most)

#define LOGIN_MAX_MS (15 * 60 * 1000)

static DWORD WINAPI login_worker(LPVOID param)
{
    AimonResult *r = (AimonResult *)calloc(1, sizeof(AimonResult));
    AimonBuf body = {0};
    AimonId id;
    char *resp = NULL, name[128], nonce[80] = "", url[1024] = "";
    WCHAR wurl[1024];
    DWORD start = GetTickCount();
    BOOL have, opened = FALSE;
    (void)param;

    if (!r) { InterlockedExchange(&g_logging_in, 0); return 0; }
    r->kind = AIMON_RES_LOGIN;
    have = aimon_identity(&id);
    pc_name(name, sizeof(name));
    aimon_buf_str(&body, "{\"fn\":\"loginStart\",\"args\":[\"pc\",");
    aimon_buf_json(&body, name);
    aimon_buf_str(&body, "]");
    if (have) { aimon_buf_str(&body, ",\"t\":"); aimon_buf_json(&body, id.key); }
    aimon_buf_str(&body, "}");
    resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
    if (resp && aimon_ok(resp, r->why, sizeof(r->why)) && jget(resp, "nonce", nonce, sizeof(nonce)) &&
        // the sign-in page: the VM's login.html once the server has a Google client id (2026-12-05), else Apps Script's
        jget(resp, "url", url, sizeof(url)) && printable(nonce) &&
        (strncmp(url, AIMON_WEB_PAGE "login.html?", sizeof(AIMON_WEB_PAGE "login.html?") - 1) == 0 ||
         strncmp(url, "https://script.google.com/", 26) == 0) &&
        MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024) > 0) {
        HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        opened = (INT_PTR)ShellExecuteW(NULL, L"open", wurl, NULL, NULL, SW_SHOWNORMAL) > 32;
        if (SUCCEEDED(co)) CoUninitialize();
        if (!opened) snprintf(r->why, sizeof(r->why), "the browser did not open");
    } else if (!r->why[0]) {
        snprintf(r->why, sizeof(r->why), "bad answer");
    }
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    free(resp);
    resp = NULL;
    while (opened && GetTickCount() - start < LOGIN_MAX_MS && g_main_wnd) {
        AimonBuf poll = {0};
        char why[200];
        aimon_buf_str(&poll, "{\"fn\":\"loginPoll\",\"args\":[");
        aimon_buf_json(&poll, nonce);
        aimon_buf_str(&poll, ",20000]");
        if (have) { aimon_buf_str(&poll, ",\"t\":"); aimon_buf_json(&poll, id.key); }
        aimon_buf_str(&poll, "}");
        resp = poll.failed ? NULL : aimon_post(poll.p, why, sizeof(why));
        if (poll.p) wipe(poll.p, poll.len);
        free(poll.p);
        if (!resp) { Sleep(3000); continue; }   // offline for a moment: keep waiting
        if (strstr(resp, "\"pending\":true")) { free(resp); resp = NULL; continue; }
        if (!aimon_ok(resp, r->why, sizeof(r->why))) break;
        if (!jget(resp, "email", r->email, sizeof(r->email)) || !printable(r->email)) r->email[0] = 0;
        if (strstr(resp, "\"already\":true")) {   // this PC's account became the Google account's
            r->ok = have && write_identity(id.key, id.device, id.account, r->email);
        } else {
            r->ok = take_identity(resp, r->why, sizeof(r->why));
            r->new_account = TRUE;
        }
        break;
    }
    if (opened && !r->ok && !r->why[0]) snprintf(r->why, sizeof(r->why), "the sign-in was not finished in 15 minutes");
    if (resp) wipe(resp, strlen(resp));
    free(resp);
    wipe(&id, sizeof(id));
    wipe(nonce, sizeof(nonce));
    InterlockedExchange(&g_logging_in, 0);
    post_result(r);
    return 0;
}

// ---------------------------------------------------------------------------
// whoami for the account window: address, exp and the devices as lines

// p at '{': the end of that object (strings skipped), or NULL
static const char *obj_end(const char *p)
{
    int depth = 0, in_str = 0;
    for (; *p; ++p) {
        if (in_str) { if (*p == '\\' && p[1]) ++p; else if (*p == '"') in_str = 0; continue; }
        if (*p == '"') in_str = 1;
        else if (*p == '{') ++depth;
        else if (*p == '}' && --depth == 0) return p;
    }
    return NULL;
}

static void ago(long long ms, char *out, int cch)
{
    long long m = ms / 60000;
    if (ms < 0 || m < 1) snprintf(out, cch, TX8(T_N_JUST_NOW));
    else if (m < 60) snprintf(out, cch, TX8(T_N_MIN_AGO), (int)m);
    else if (m < 48 * 60) snprintf(out, cch, TX8(T_N_H_AGO), (int)(m / 60));
    else snprintf(out, cch, TX8(T_N_D_AGO), (int)(m / 1440));
}

static DWORD WINAPI who_worker(LPVOID param)
{
    AimonResult *r = (AimonResult *)calloc(1, sizeof(AimonResult));
    AimonBuf body = {0};
    AimonId id;
    char *resp = NULL;
    (void)param;
    if (!r) return 0;
    r->kind = AIMON_RES_WHO;
    if (!aimon_identity(&id)) {
        snprintf(r->why, sizeof(r->why), "not registered yet");
    } else {
        aimon_buf_str(&body, "{\"fn\":\"whoami\",\"args\":[],\"t\":");
        aimon_buf_json(&body, id.key);
        aimon_buf_str(&body, "}");
        resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        if (resp && aimon_ok(resp, r->why, sizeof(r->why))) {
            const char *e = strstr(resp, "\"exp\":"), *n = strstr(resp, "\"now\":"), *d = strstr(resp, "\"devices\":[");
            const char *c = strstr(resp, "\"coins\":");
            long long now = n ? _atoi64(n + 6) : 0;
            int used = 0;
            if (!jget(resp, "email", r->email, sizeof(r->email))) r->email[0] = 0;
            r->exp = e ? _atoi64(e + 6) : 0;
            r->coins = c ? _atoi64(c + 8) : 0;
            for (d = d ? strchr(d, '[') + 1 : NULL; d && (d = strchr(d, '{')) != NULL;) {
                const char *end = obj_end(d);
                char obj[512], kind[16], name[200], when[96];
                const char *s;
                size_t len;
                if (!end) break;
                len = (size_t)(end - d + 1);
                if (len >= sizeof(obj)) len = sizeof(obj) - 1;
                memcpy(obj, d, len);
                obj[len] = 0;
                d = end + 1;
                if (!jget(obj, "kind", kind, sizeof(kind))) kind[0] = 0;
                if (!jget(obj, "name", name, sizeof(name))) name[0] = 0;
                s = strstr(obj, "\"seen\":");
                ago(s ? now - _atoi64(s + 7) : -1, when, sizeof(when));
                if (g_cfg.module_battery && strcmp(kind, "pc") != 0 && (s = strstr(obj, "\"bat\":{")) != NULL && strstr(s, "\"p\":")) {
                    // 폰 배터리: the phone's battery from its menu document (whoami `bat`: {p: percent, c: 1 while charging})
                    size_t at = strlen(when);
                    int pct = (int)_atoi64(strstr(s, "\"p\":") + 4);
                    const char *c = strstr(s, "\"c\":");
                    snprintf(when + at, sizeof(when) - at, "   ");
                    at = strlen(when);
                    snprintf(when + at, sizeof(when) - at, TX8(T_HO_BAT_LINE), pct);
                    if (c && c[4] == '1') {
                        at = strlen(when);
                        snprintf(when + at, sizeof(when) - at, " %s", TX8(T_HO_BAT_CHG));
                    }
                }
                ++r->devices;
                used += snprintf(r->lines + used, sizeof(r->lines) - used, "%s   %s   %s\n",
                                 strcmp(kind, "pc") == 0 ? "PC" : TX8(T_N_PHONE), name,
                                 strstr(obj, "\"me\":true") ? TX8(T_N_THIS_DEVICE) : when);
                if (used >= (int)sizeof(r->lines) - 1) break;
            }
            r->ok = TRUE;
        }
    }
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    if (resp) wipe(resp, strlen(resp));
    free(resp);
    wipe(&id, sizeof(id));
    post_result(r);
    return 0;
}

void aimon_who_refresh(void)
{
    HANDLE th = CreateThread(NULL, 0, who_worker, NULL, 0, NULL);
    if (th) CloseHandle(th);
}

BOOL aimon_login_running(void) { return InterlockedCompareExchange(&g_logging_in, 0, 0) != 0; }

// ---------------------------------------------------------------------------
// The active Aimon's form (docs/SPECIES.md 8): whoami's `aimon` object; the UI thread asks aimon_packs.c for its pack

// p at the `aimon` value: reads {id, line, form, stage, level} into the result. `null` = none (the bundled Nyamo).
static void read_aimon(const char *resp, AimonResult *r)
{
    const char *p = resp ? strstr(resp, "\"aimon\":") : NULL;
    if (!p) return;
    p = jws(p + 8);
    if (strncmp(p, "null", 4) == 0) return;
    if (*p != '{') return;
    if (!jget(p, "form", r->form, sizeof(r->form))) r->form[0] = 0;
    if (!jget(p, "line", r->line, sizeof(r->line))) r->line[0] = 0;
    if (!jget(p, "id", r->pet, sizeof(r->pet))) r->pet[0] = 0;
    r->stage = (int)(strstr(p, "\"stage\":") ? _atoi64(strstr(p, "\"stage\":") + 8) : 2);
    r->hungry = strstr(p, "\"hungry\":1") != NULL;
}

static DWORD WINAPI form_worker(LPVOID param)
{
    AimonResult *r = (AimonResult *)calloc(1, sizeof(AimonResult));
    AimonBuf body = {0};
    AimonId id;
    char *resp = NULL;
    (void)param;
    if (!r) return 0;
    r->kind = AIMON_RES_FORM;
    if (!aimon_identity(&id) || !id.email[0]) {
        snprintf(r->why, sizeof(r->why), "not signed in");
    } else {
        aimon_buf_str(&body, "{\"fn\":\"whoami\",\"args\":[],\"t\":");
        aimon_buf_json(&body, id.key);
        aimon_buf_str(&body, "}");
        resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        if (resp && aimon_ok(resp, r->why, sizeof(r->why))) {
            read_aimon(resp, r);
            r->ok = TRUE;
        }
    }
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    if (resp) wipe(resp, strlen(resp));
    free(resp);
    wipe(&id, sizeof(id));
    post_result(r);
    return 0;
}

void aimon_form_refresh(void)
{
    HANDLE th = CreateThread(NULL, 0, form_worker, NULL, 0, NULL);
    if (th) CloseHandle(th);
}

// 밥 주기 (the bubble item; the web page's button does the same): the server's `feed` uses one 밥 of the stock and says in
// `text` what happened; a refusal ("밥이 없어요 ...") comes as the error text. r->why carries either, UTF-8.
static DWORD WINAPI feed_worker(LPVOID param)
{
    AimonResult *r = (AimonResult *)calloc(1, sizeof(AimonResult));
    AimonBuf body = {0};
    AimonId id;
    char *resp = NULL;
    (void)param;
    if (!r) return 0;
    r->kind = AIMON_RES_FEED;
    if (!aimon_identity(&id) || !id.email[0]) {
        snprintf(r->why, sizeof(r->why), "not signed in");
    } else {
        aimon_buf_str(&body, "{\"fn\":\"feed\",\"args\":[\"\"],\"t\":");
        aimon_buf_json(&body, id.key);
        aimon_buf_str(&body, "}");
        resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        if (resp && aimon_ok(resp, r->why, sizeof(r->why))) {
            r->why[0] = 0;
            if (!jget(resp, "text", r->why, sizeof(r->why))) snprintf(r->why, sizeof(r->why), TX8(T_N_YUM));
            r->ok = TRUE;
        }
    }
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    if (resp) wipe(resp, strlen(resp));
    free(resp);
    wipe(&id, sizeof(id));
    post_result(r);
    return 0;
}

void aimon_feed(void)
{
    HANDLE th;
    if (!aimon_signed_in()) { aimon_pair_open(); return; }
    th = CreateThread(NULL, 0, feed_worker, NULL, 0, NULL);
    if (th) CloseHandle(th);
}

// A bubble button dragged to another place (secretary.c bmove_*): the server's `bubbleMove` puts button `id` just before
// button `ref` (after it with `after`) in the account's 말풍선 구성 as stored now and answers the layout, which
// secretary_bubble_moved shows (`seq` names the move; lines carries the layout, stage the seq).
// The same worker sets a button's letter (`bubbleKey`, secretary.c bubble_key_send): `key` is the letter ('' takes it away).
typedef struct { char id[16], ref[16]; BOOL after; int seq; BOOL keyop; char key[2]; } BubbleMove;

// A server from before `bubbleKey` answers "not_found": the letter is then saved the way the web editor saves a layout, through
// the account's `pet` document with `put` and `baseSeq` (the server refuses it when another device wrote the document since,
// and this tries again on the new one, three times). Reads the layout as stored now, gives the button its letter
// (secretary_bubble_key_text, as bubbleKey would), writes it back with the other members as they were. The answer is the
// layout, as bubbleKey's is. An account with no `pet` document yet (value null, seq 0) gets a new one holding the layout. Nothing
// here runs once the server has `bubbleKey`.
static BOOL bubble_key_by_put(const BubbleMove *m, const char *devkey, AimonResult *r)
{
    int attempt;
    for (attempt = 0; attempt < 3; ++attempt) {
        AimonBuf body = {0};
        char *resp = NULL, *resp2 = NULL, *obj = NULL;
        char cur[260] = "", next[260];
        const char *seq, *val;
        BOOL done = FALSE, retry = FALSE;
        size_t cap = 9400;
        r->why[0] = 0;
        aimon_buf_str(&body, "{\"fn\":\"get\",\"args\":[\"pet\"],\"t\":");
        aimon_buf_json(&body, devkey);
        aimon_buf_str(&body, "}");
        resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        if (body.p) wipe(body.p, body.len);   // it holds the device key
        free(body.p);
        body.p = NULL; body.len = body.cap = 0;
        if (!resp || !aimon_ok(resp, r->why, sizeof(r->why))) { free(resp); return FALSE; }
        seq = strstr(resp, "\"seq\":");
        val = strstr(resp, "\"value\":");
        val = val ? jws(val + 8) : NULL;
        if (val && strncmp(val, "null", 4) == 0) val = "{}";   // an account whose pet document is not written yet (seq 0): the layout goes in a new one
        obj = (char *)malloc(cap * 2);
        if (!seq || !val || *val != '{' || !obj) { snprintf(r->why, sizeof(r->why), "pet document unreadable"); goto out; }
        jget(val, "bubble", cur, sizeof(cur));
        if (!secretary_bubble_key_text(cur, m->id, m->key[0], next, sizeof(next))) { snprintf(r->why, sizeof(r->why), "bad bubble key"); goto out; }
        if (!strcmp(next, cur) || !secretary_pet_with_bubble(val, next, obj, (int)cap)) {
            if (strcmp(next, cur)) snprintf(r->why, sizeof(r->why), "pet document too big");
            else { snprintf(r->lines, sizeof(r->lines), "%s", cur); done = TRUE; }   // nothing to change
            goto out;
        }
        aimon_buf_str(&body, "{\"fn\":\"put\",\"args\":[\"pet\",");
        aimon_buf_str(&body, obj);
        aimon_buf_str(&body, ",");
        { char num[32]; snprintf(num, sizeof(num), "%ld", strtol(jws(seq + 6), NULL, 10)); aimon_buf_str(&body, num); }
        aimon_buf_str(&body, "],\"t\":");
        aimon_buf_json(&body, devkey);
        aimon_buf_str(&body, "}");
        resp2 = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        if (resp2 && aimon_ok(resp2, r->why, sizeof(r->why))) {
            if (strstr(resp2, "\"stored\":true") && jget(resp2, "bubble", r->lines, sizeof(r->lines))) done = TRUE;
            else if (strstr(resp2, "\"stored\":false")) retry = TRUE;   // another device wrote it first: read it again
            else snprintf(r->why, sizeof(r->why), "unexpected answer");
        }
out:
        if (body.p) wipe(body.p, body.len);
        free(body.p);
        free(obj);
        free(resp2);
        free(resp);
        if (done) return TRUE;
        if (!retry) return FALSE;
    }
    snprintf(r->why, sizeof(r->why), "pet document kept changing");
    return FALSE;
}

static DWORD WINAPI bubble_move_worker(LPVOID param)
{
    BubbleMove *m = (BubbleMove *)param;
    AimonResult *r = (AimonResult *)calloc(1, sizeof(AimonResult));
    AimonBuf body = {0};
    AimonId id;
    char *resp = NULL;
    if (!r) { free(m); return 0; }
    r->kind = AIMON_RES_BUBBLE;
    r->stage = m->seq;
    if (!aimon_identity(&id) || !id.email[0]) {
        snprintf(r->why, sizeof(r->why), "not signed in");
    } else {
        aimon_buf_str(&body, m->keyop ? "{\"fn\":\"bubbleKey\",\"args\":[" : "{\"fn\":\"bubbleMove\",\"args\":[");
        aimon_buf_json(&body, m->id);
        aimon_buf_str(&body, ",");
        aimon_buf_json(&body, m->keyop ? m->key : m->ref);
        if (m->keyop) aimon_buf_str(&body, "],\"t\":");
        else aimon_buf_str(&body, m->after ? ",true],\"t\":" : ",false],\"t\":");
        aimon_buf_json(&body, id.key);
        aimon_buf_str(&body, "}");
        resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        if (resp && aimon_ok(resp, r->why, sizeof(r->why)) && jget(resp, "bubble", r->lines, sizeof(r->lines))) r->ok = TRUE;
        else if (m->keyop && strstr(r->why, "not_found")) r->ok = bubble_key_by_put(m, id.key, r);   // the server has no bubbleKey yet
    }
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    if (resp) wipe(resp, strlen(resp));
    free(resp);
    wipe(&id, sizeof(id));
    free(m);
    post_result(r);
    return 0;
}

BOOL aimon_bubble_move(const char *id, const char *ref, BOOL after, int seq)
{
    BubbleMove *m = (BubbleMove *)calloc(1, sizeof(BubbleMove));
    HANDLE th;
    if (!m) return FALSE;
    snprintf(m->id, sizeof(m->id), "%s", id);
    snprintf(m->ref, sizeof(m->ref), "%s", ref);
    m->after = after;
    m->seq = seq;
    th = CreateThread(NULL, 0, bubble_move_worker, m, 0, NULL);
    if (!th) { free(m); return FALSE; }
    CloseHandle(th);
    return TRUE;
}

// Button `id` ("web" = 아이몬 메뉴) gets the letter `key` ('\0' takes its letter away) in the account's layout: the server's `bubbleKey`;
// its answer comes to secretary_bubble_moved like a move's.
BOOL aimon_bubble_key(const char *id, char key, int seq)
{
    BubbleMove *m = (BubbleMove *)calloc(1, sizeof(BubbleMove));
    HANDLE th;
    if (!m) return FALSE;
    snprintf(m->id, sizeof(m->id), "%s", id);
    m->keyop = TRUE;
    m->key[0] = key;
    m->seq = seq;
    th = CreateThread(NULL, 0, bubble_move_worker, m, 0, NULL);
    if (!th) { free(m); return FALSE; }
    CloseHandle(th);
    return TRUE;
}

void aimon_login_start(void)
{
    HANDLE th;
    if (InterlockedCompareExchange(&g_logging_in, 1, 0) != 0) return;
    th = CreateThread(NULL, 0, login_worker, NULL, 0, NULL);
    if (th) CloseHandle(th);
    else InterlockedExchange(&g_logging_in, 0);
}

// ---------------------------------------------------------------------------
// The web page (tray, bubble, account window): a one-time signed-in link in an app window

static BOOL app_path(const WCHAR *exe, WCHAR *out, DWORD cch)
{
    WCHAR key[160];
    HKEY roots[2] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    int i;
    _snwprintf(key, 160, L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\%ls", exe);
    key[159] = 0;
    for (i = 0; i < 2; ++i) {
        DWORD size = cch * sizeof(WCHAR), type = 0;
        HKEY k;
        if (RegOpenKeyExW(roots[i], key, 0, KEY_READ, &k) != ERROR_SUCCESS) continue;
        if (RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)out, &size) == ERROR_SUCCESS && type == REG_SZ && size > 4) {
            out[cch - 1] = 0;
            RegCloseKey(k);
            if (out[0] == L'"') { memmove(out, out + 1, (wcslen(out) + 1) * sizeof(WCHAR)); if (wcschr(out, L'"')) *wcschr(out, L'"') = 0; }
            if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return TRUE;
        } else {
            RegCloseKey(k);
        }
    }
    return FALSE;
}

// Chrome (the owner's browser, signed in to Google) or Edge as an app window without tabs or an address bar;
// the default browser when neither is there.
static BOOL open_app_window(const char *url)
{
    WCHAR wurl[420], exe[MAX_PATH], args[460];
    HRESULT co;
    BOOL ok = FALSE;
    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 420) <= 0) return FALSE;
    co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (app_path(L"chrome.exe", exe, MAX_PATH) || app_path(L"msedge.exe", exe, MAX_PATH)) {
        _snwprintf(args, 460, L"--app=\"%ls\" --window-size=760,900", wurl);
        args[459] = 0;
        ok = (INT_PTR)ShellExecuteW(NULL, L"open", exe, args, NULL, SW_SHOWNORMAL) > 32;
    }
    if (!ok) ok = (INT_PTR)ShellExecuteW(NULL, L"open", wurl, NULL, NULL, SW_SHOWNORMAL) > 32;
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

// param: NULL, or a part of the page to open at (a string literal: "shop")
static DWORD WINAPI web_worker(LPVOID param)
{
    AimonResult *r = (AimonResult *)calloc(1, sizeof(AimonResult));
    AimonBuf body = {0};
    AimonId id;
    char *resp = NULL;
    const char *page = (const char *)param;
    if (!r) { InterlockedExchange(&g_web_opening, 0); return 0; }
    r->kind = AIMON_RES_WEB;
    if (!aimon_identity(&id) || !id.email[0]) {
        snprintf(r->why, sizeof(r->why), "not signed in");
    } else {
        // Aimon's window first: Windows may still be checking a build it has not seen (aimon_web.c web_start_thread, a
        // minute or two), and the one-time code lasts 2 minutes (server WEB_CODE_TTL), so it is asked for once the
        // window's process runs. A start that takes longer than a moment says why nothing shows yet.
        if (g_web_client && !web_client_wait_start(3000)) {
            AimonResult *wait = (AimonResult *)calloc(1, sizeof(AimonResult));
            if (wait) {
                wait->kind = AIMON_RES_WEB_WAIT;
                post_result(wait);
            }
            web_client_wait_start(WEB_START_WAIT_MS);
        }
        aimon_buf_str(&body, "{\"fn\":\"webCode\",\"args\":[],\"t\":");
        aimon_buf_json(&body, id.key);
        aimon_buf_str(&body, "}");
        resp = body.failed ? NULL : aimon_post(body.p, r->why, sizeof(r->why));
        // `web` = the page on its own host (the Oracle VM, since 2026-12-03); `url` = the old Apps Script page
        if (resp && aimon_ok(resp, r->why, sizeof(r->why)) &&
            ((jget(resp, "web", r->url, sizeof(r->url)) &&
              strncmp(r->url, AIMON_WEB_PAGE, sizeof(AIMON_WEB_PAGE) - 1) == 0) ||
             (jget(resp, "url", r->url, sizeof(r->url)) &&
              strncmp(r->url, "https://script.google.com/", 26) == 0))) {
            if (page && strlen(r->url) + strlen(page) + 4 < sizeof(r->url)) {   // web.html reads #c=<code>&p=<page>
                strcat(r->url, "&p=");
                strcat(r->url, page);
            }
            r->ok = (g_web_client && web_client_deliver(r->url, 10000)) || open_app_window(r->url);
        }
        else if (!r->why[0])
            snprintf(r->why, sizeof(r->why), "bad answer");
        if (!r->ok && g_web_client) {   // no code (offline, the server): Aimon's window shows the page with the session it keeps
            char bare[160];
            snprintf(bare, sizeof(bare), "%s%s%s", AIMON_WEB_PAGE, page ? "#p=" : "", page ? page : "");
            if (web_client_deliver(bare, 10000)) {
                app_log(L"aimon: web page without a new code (%hs)", r->why);
                r->ok = TRUE;
            }
        }
        if (resp && !r->ok && !r->why[0]) snprintf(r->why, sizeof(r->why), "the browser did not open");
    }
    wipe(r->url, sizeof(r->url));
    if (body.p) wipe(body.p, body.len);
    free(body.p);
    if (resp) wipe(resp, strlen(resp));
    free(resp);
    wipe(&id, sizeof(id));
    InterlockedExchange(&g_web_opening, 0);
    post_result(r);
    return 0;
}

// Without Aimon's own window (no WebView2 runtime): the page stays one app window of Chrome or Edge, raised instead of a
// second one opening (a part of the page asked for closes it first, so the new one opens there). Chrome and Edge title an
// untitled page by its address.
static BOOL CALLBACK web_window_find(HWND h, LPARAM lp)
{
    WCHAR cls[64], title[200];
    if (!IsWindowVisible(h)) return TRUE;
    if (!GetClassNameW(h, cls, 64) || wcscmp(cls, L"Chrome_WidgetWin_1") != 0) return TRUE;
    if (GetWindowTextW(h, title, 200) <= 0) return TRUE;
    if (wcsstr(title, L"aimon-132-145-120-208.sslip.io")) {
        *(HWND *)lp = h;
        return FALSE;
    }
    return TRUE;
}

// TRUE when an existing window took the request (raised); FALSE: open a new one
static BOOL web_window_reuse(const char *page)
{
    HWND h = NULL;
    EnumWindows(web_window_find, (LPARAM)&h);
    if (!h) return FALSE;
    if (page) { PostMessageW(h, WM_CLOSE, 0, 0); return FALSE; }
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    SetForegroundWindow(h);
    return TRUE;
}

void aimon_web_open(void) { aimon_web_open_at(NULL); }

static void web_fetch(const char *page, BOOL client)
{
    HANDLE th;
    if (InterlockedCompareExchange(&g_web_opening, 1, 0) != 0) return;
    InterlockedExchange(&g_web_client, client);
    th = CreateThread(NULL, 0, web_worker, (LPVOID)page, 0, NULL);
    if (th) CloseHandle(th);
    else InterlockedExchange(&g_web_opening, 0);
}

// Aimon's own window (aimon_web.c) when the WebView2 runtime is there: the one window raised as it was left, or started at
// once while the server makes the one-time code; a part of the page asked for goes there with a fresh code.
void aimon_web_open_at(const char *page)
{
    BOOL client;
    if (!aimon_signed_in()) { aimon_pair_open(); return; }
    client = web_client_usable();
    if (client) {
        if (web_client_show() && !page) return;
        if (!web_client_start()) client = FALSE;
    }
    if (!client && web_window_reuse(page)) return;
    web_fetch(page, client);
}

void aimon_web_sign_in_again(void)
{
    if (aimon_signed_in() && web_client_window()) web_fetch(NULL, TRUE);
}

void aimon_on_done(LPARAM lp)
{
    AimonResult *r = (AimonResult *)lp;
    if (!r) return;
    switch (r->kind) {
    case AIMON_RES_WEB:
        if (!r->ok) {
            WCHAR text[260];
            app_log(L"aimon: web page: %hs", r->why);
            _snwprintf(text, 260, TX(T_N_WEB_FAIL), r->why);
            text[259] = 0;
            tray_balloon(TX(T_AIMON), text);
        }
        break;
    case AIMON_RES_WEB_WAIT:   // web_worker: the window's process is still in Windows' check
        tray_balloon(TX(T_AIMON), TX(T_N_WEB_WAIT));
        break;
    case AIMON_RES_LOGIN: {
        WCHAR text[300];
        if (r->ok) {
            app_log(L"aimon: signed in as %hs", r->email);
            _snwprintf(text, 300, TX(T_N_LOGIN_OK),
                       r->email[0] ? r->email : "Google");
            aimon_identity_changed(r->new_account);
        } else {
            app_log(L"aimon: sign-in failed: %hs", r->why);
            _snwprintf(text, 300, TX(T_N_LOGIN_FAIL), r->why);
        }
        text[299] = 0;
        tray_balloon(TX(T_AIMON), text);
        aimon_pair_logged_in(r->ok, text);
        break;
    }
    case AIMON_RES_WHO:
        aimon_pair_show_account(r->ok, r->email, r->exp, r->coins, r->devices, r->lines, r->why);
        break;
    case AIMON_RES_FEED: {
        WCHAR text[300];
        const char *msg = r->why;
        const char *sep;
        if (!r->ok) {   // "aimon: invalid_argument: 밥이 없어요..." -> the part a person reads
            sep = strstr(msg, ": ");
            if (sep) { sep = strstr(sep + 2, ": "); if (sep) msg = sep + 2; }
        }
        if (MultiByteToWideChar(CP_UTF8, 0, msg, -1, text, 300) <= 0) wcscpy(text, TX(T_N_FEED_FAIL));
        text[299] = 0;
        tray_balloon(TX(T_AIMON), text);
        aimon_form_refresh();   // a meal can bring her back at once
        break;
    }
    case AIMON_RES_BUBBLE: {
        WCHAR layout[256] = L"";
        if (!r->ok) app_log(L"aimon: bubble move: %hs", r->why);
        else if (MultiByteToWideChar(CP_UTF8, 0, r->lines, -1, layout, 256) <= 0) layout[0] = 0;
        layout[255] = 0;
        secretary_bubble_moved(r->stage, r->ok, layout);
        break;
    }
    case AIMON_RES_FORM:
        if (r->ok) {
            if (r->form[0]) secretary_set_active_form(r->form, r->line, r->stage, r->pet);
            else secretary_set_active_form("nyamo", "nyamo", 2, "");   // no active pet: the bundled Nyamo
            secretary_set_hungry(r->hungry);
        } else if (r->why[0] && strcmp(r->why, "not signed in") != 0) {
            app_log(L"aimon: the active form: %hs", r->why);
        }
        break;
    default:
        break;
    }
    free(r);
}

// The identity changed (signed in, or switched Google accounts): the modules that use it start over.
void aimon_identity_changed(BOOL new_account)
{
    web_client_stale(TRUE);   // the 아이몬 메뉴 window shows the last sign-in's page: it goes
    if (new_account) { zsync_reset_base(); zlinks_reset(); }   // the slots and the list of the new account are unknown here
    tailmon_presence_identity_changed();
    clock_identity_changed();
    zsync_config_changed();
    zsync_start();
}
