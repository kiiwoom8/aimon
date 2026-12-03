// aimon_packs.c - a form's animation pack fetched from the rolling `latest` release on demand (docs/SPECIES.md 8).
//
// Nyamo's pack stays in the exe (rim.rc). Any other form's pack is downloaded once:
//   https://github.com/kiiwoom8/aimon-releases/releases/latest/download/<file>
// (AIMON_RELEASE_BASES in common.h: that host first, then kiiwoom8/aimon; 2026-12-03)
// where <file> is <form>.vtm and <form>.clips (PC; the phone takes <form>-z.vtm), plus packs.json =
// {form: {line, stage, vtm: sha256, z: sha256, clips: sha256, bytes}} written by tools/aimon_packs_manifest.py.
// The pack is cached in %APPDATA%\Aimon\packs, verified against packs.json's sha256, written to a temp file and
// renamed. A form with no pack falls back to the nearest form of its line at or below stage 2 that has one (the
// higher stage wins: damkong -> dambi), else the bundled Nyamo.
//
// Threads: aimon_packs_want runs on the UI thread (secretary_set_active_form). One worker downloads; it never
// touches windows or the core. Its result comes back as WM_APP_PACK_DONE and the UI thread hands the bytes to
// secretary_apply_pack. A failure keeps the current pet and retries on PACK_TIMER (at most every 10 minutes).
#include "common.h"
#include <wininet.h>
#include <shlobj.h>
#ifndef SHGFP_TYPE_CURRENT
#define SHGFP_TYPE_CURRENT 0
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PACKS_TIMEOUT  30000
#define PACKS_RETRY_MS (10 * 60 * 1000)   // a failed download is tried again this soon, at most
#define PACKS_RECHECK_MS (30 * 60 * 1000) // a form shown as its line's fallback looks for its own pack again this often
#define PACKS_MAX_BYTES (96u * 1024u * 1024u)
#define MANIFEST_MAX_BYTES (2u * 1024u * 1024u)

typedef struct { char form[40], line[40]; int stage; char vtm[65], clips[65]; } PackEntry;
typedef struct { char form[40], line[40]; int stage; } PackWant;

typedef struct {
    BOOL ok;
    char why[200];
    char want[40];       // the form this result answers (a newer request makes it stale)
    char form[40], line[40];
    int stage;
    void *pack;          // malloc'd VTM3 bytes (the UI thread frees after secretary_apply_pack), NULL = bundled Nyamo
    size_t pack_len;
    char *clips;         // malloc'd clip table
    size_t clips_len;
} PackResult;

static CRITICAL_SECTION g_cs;
static BOOL g_cs_ready;
static volatile LONG g_busy;
static volatile LONG g_stop;
static HANDLE g_thread;
static PackWant g_want;
static BOOL g_want_valid;
static BOOL g_again;
// The request whose result was applied last (UI thread): asking for it again fetches nothing, unless it was shown
// as its line's fallback (the release may have shipped its own pack since: looked for again after PACKS_RECHECK_MS).
static char g_done[40];
static BOOL g_done_fallback;
static DWORD g_done_at;

static void pack_lock(void) { if (!g_cs_ready) { InitializeCriticalSection(&g_cs); g_cs_ready = TRUE; } EnterCriticalSection(&g_cs); }
static void pack_unlock(void) { LeaveCriticalSection(&g_cs); }

// ---------------------------------------------------------------------------
// A small SHA-256 (no extra library; Bcrypt's one-call hash needs Windows 10)

typedef struct { unsigned int h[8]; unsigned long long len; unsigned char buf[64]; size_t used; } Sha256;

static unsigned int rot(unsigned int x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(Sha256 *s, const unsigned char *p)
{
    static const unsigned int k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    unsigned int w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; ++i)
        w[i] = ((unsigned int)p[i * 4] << 24) | ((unsigned int)p[i * 4 + 1] << 16) |
               ((unsigned int)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (i = 16; i < 64; ++i) {
        unsigned int s0 = rot(w[i - 15], 7) ^ rot(w[i - 15], 18) ^ (w[i - 15] >> 3);
        unsigned int s1 = rot(w[i - 2], 17) ^ rot(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; ++i) {
        unsigned int S1 = rot(e, 6) ^ rot(e, 11) ^ rot(e, 25);
        unsigned int ch = (e & f) ^ (~e & g);
        unsigned int t1 = h + S1 + ch + k[i] + w[i];
        unsigned int S0 = rot(a, 2) ^ rot(a, 13) ^ rot(a, 22);
        unsigned int maj = (a & b) ^ (a & c) ^ (b & c);
        unsigned int t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha_init(Sha256 *s)
{
    static const unsigned int iv[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                       0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h, iv, sizeof(iv));
    s->len = 0;
    s->used = 0;
}

static void sha_update(Sha256 *s, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    s->len += (unsigned long long)n * 8;
    while (n) {
        size_t take = 64 - s->used;
        if (take > n) take = n;
        memcpy(s->buf + s->used, p, take);
        s->used += take; p += take; n -= take;
        if (s->used == 64) { sha_block(s, s->buf); s->used = 0; }
    }
}

static void sha_final(Sha256 *s, unsigned char out[32])
{
    size_t i = s->used;
    s->buf[i++] = 0x80;
    if (i > 56) { while (i < 64) s->buf[i++] = 0; sha_block(s, s->buf); i = 0; }
    while (i < 56) s->buf[i++] = 0;
    for (i = 0; i < 8; ++i) s->buf[56 + i] = (unsigned char)(s->len >> (56 - 8 * i));
    sha_block(s, s->buf);
    for (i = 0; i < 8; ++i) {
        out[i * 4] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->h[i];
    }
}

static void sha_hex(const void *data, size_t n, char out[65])
{
    Sha256 s;
    unsigned char d[32];
    int i;
    sha_init(&s);
    sha_update(&s, data, n);
    sha_final(&s, d);
    for (i = 0; i < 32; ++i) sprintf(out + i * 2, "%02x", d[i]);
    out[64] = 0;
}

// common.h: the same SHA-256 for the silent update's check of the exe (update.c)
void aimon_sha256_hex(const void *data, size_t n, char out[65]) { sha_hex(data, n, out); }

static BOOL hex_equal(const char *a, const char *b)
{
    size_t i;
    if (strlen(a) != 64 || strlen(b) != 64) return FALSE;
    for (i = 0; i < 64; ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'F') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'F') y = (char)(y - 'A' + 'a');
        if (x != y) return FALSE;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// Manifest (packs.json) reader

static const char *pws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

static const char *pobj_end(const char *p)
{
    int depth = 0, in = 0;
    if (!p || *p != '{') return NULL;
    for (; *p; ++p) {
        if (in) { if (*p == '\\' && p[1]) ++p; else if (*p == '"') in = 0; continue; }
        if (*p == '"') in = 1;
        else if (*p == '{') ++depth;
        else if (*p == '}' && --depth == 0) return p;
    }
    return NULL;
}

static const char *pstr(const char *p, char *out, int cch)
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

static BOOL member_str(const char *obj, const char *key, char *out, int cch)
{
    char pat[48];
    const char *p = obj;
    const char *end = pobj_end(obj);
    if (!end) return FALSE;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    while ((p = strstr(p, pat)) != NULL && p < end) {
        const char *q = pws(p + strlen(pat));
        if (q && *q == ':') {
            q = pws(q + 1);
            if (pstr(q, out, cch)) return TRUE;
        }
        p += strlen(pat);
    }
    return FALSE;
}

static BOOL member_int(const char *obj, const char *key, int *out)
{
    char pat[48];
    const char *p = obj;
    const char *end = pobj_end(obj);
    char *stop;
    long v;
    if (!end) return FALSE;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    while ((p = strstr(p, pat)) != NULL && p < end) {
        const char *q = pws(p + strlen(pat));
        if (q && *q == ':') {
            q = pws(q + 1);
            v = strtol(q, &stop, 10);
            if (stop != q) { *out = (int)v; return TRUE; }
        }
        p += strlen(pat);
    }
    return FALSE;
}

static BOOL entry_fill(const char *obj, const char *form, PackEntry *e)
{
    ZeroMemory(e, sizeof(*e));
    snprintf(e->form, sizeof(e->form), "%s", form);
    if (!member_str(obj, "line", e->line, sizeof(e->line))) e->line[0] = 0;
    if (!member_int(obj, "stage", &e->stage)) e->stage = 2;
    if (!member_str(obj, "vtm", e->vtm, sizeof(e->vtm))) return FALSE;
    if (!member_str(obj, "clips", e->clips, sizeof(e->clips))) return FALSE;
    return e->vtm[0] && e->clips[0];
}

// The entry for `form`, or FALSE.
static BOOL manifest_find(const char *text, const char *form, PackEntry *out)
{
    const char *p = pws(text);
    if (!p || *p != '{') return FALSE;
    p = pws(p + 1);
    while (p && *p && *p != '}') {
        char key[48];
        const char *q = pstr(p, key, sizeof(key));
        if (!q) break;
        q = pws(q);
        if (*q != ':') break;
        q = pws(q + 1);
        if (*q != '{') break;
        {
            const char *e = pobj_end(q);
            if (!e) break;
            if (strcmp(key, form) == 0) return entry_fill(q, form, out);
            p = pws(e + 1);
        }
        if (*p == ',') p = pws(p + 1);
        else break;
    }
    return FALSE;
}

// The nearest form of `line` at or below stage 2 that has a pack (the higher stage wins), or FALSE.
static BOOL manifest_fallback(const char *text, const char *line, PackEntry *out)
{
    const char *p = pws(text);
    BOOL found = FALSE;
    if (!p || *p != '{' || !line || !*line) return FALSE;
    p = pws(p + 1);
    while (p && *p && *p != '}') {
        char key[48];
        PackEntry e;
        const char *q = pstr(p, key, sizeof(key));
        if (!q) break;
        q = pws(q);
        if (*q != ':') break;
        q = pws(q + 1);
        if (*q != '{') break;
        {
            const char *end = pobj_end(q);
            if (!end) break;
            if (entry_fill(q, key, &e) && e.line[0] && strcmp(e.line, line) == 0 && e.stage >= 0 && e.stage <= 2 &&
                (!found || e.stage > out->stage)) {
                *out = e;
                found = TRUE;
            }
            p = pws(end + 1);
        }
        if (*p == ',') p = pws(p + 1);
        else break;
    }
    return found;
}

// ---------------------------------------------------------------------------
// Files and HTTP

static BOOL packs_dir(WCHAR *out, int cch)
{
    WCHAR dir[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, dir))) return FALSE;
    _snwprintf(out, cch, L"%ls\\Aimon\\packs", dir);
    out[cch - 1] = 0;
    CreateDirectoryW(out, NULL);
    return TRUE;
}

static BOOL cache_path(const char *name, WCHAR *out, int cch)
{
    WCHAR dir[MAX_PATH], wname[128];
    if (!packs_dir(dir, MAX_PATH)) return FALSE;
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 128) <= 0) return FALSE;
    _snwprintf(out, cch, L"%ls\\%ls", dir, wname);
    out[cch - 1] = 0;
    return TRUE;
}

static void *read_all(const WCHAR *path, size_t *size)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD n, got = 0;
    void *buf;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    n = GetFileSize(f, NULL);
    if (n == INVALID_FILE_SIZE || n > PACKS_MAX_BYTES) { CloseHandle(f); return NULL; }
    buf = malloc(n ? n : 1);
    if (buf && (!ReadFile(f, buf, n, &got, NULL) || got != n)) { free(buf); buf = NULL; }
    CloseHandle(f);
    if (buf) *size = n;
    return buf;
}

// Writes a temp file next to `path` and renames it (MoveFileEx, replace).
static BOOL write_atomic(const WCHAR *path, const void *data, size_t len)
{
    WCHAR tmp[MAX_PATH];
    HANDLE f;
    DWORD put = 0;
    BOOL ok;
    _snwprintf(tmp, MAX_PATH, L"%ls.part", path);
    tmp[MAX_PATH - 1] = 0;
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ok = WriteFile(f, data, (DWORD)len, &put, NULL) && put == (DWORD)len;
    FlushFileBuffers(f);
    CloseHandle(f);
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(tmp);
    return ok;
}

static BOOL http_get(const WCHAR *url, void **out, size_t *out_len, size_t max)
{
    HINTERNET net, req;
    DWORD timeout = PACKS_TIMEOUT, status = 0, len = sizeof(status), total = 0;
    BYTE *buf = NULL;
    size_t cap = 0;

    *out = NULL; *out_len = 0;
    net = InternetOpenW(L"Aimon-packs/1", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) return FALSE;
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    req = InternetOpenUrlW(net, url, NULL, 0,
                           INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE |
                               INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI | INTERNET_FLAG_SECURE,
                           0);
    if (!req) { InternetCloseHandle(net); return FALSE; }
    HttpQueryInfoW(req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL);
    if (status != 200) { InternetCloseHandle(req); InternetCloseHandle(net); return FALSE; }
    for (;;) {
        DWORD got = 0;
        BYTE chunk[65536];
        if (!InternetReadFile(req, chunk, sizeof(chunk), &got)) { free(buf); buf = NULL; break; }
        if (got == 0) break;
        if ((size_t)total + got > max) { free(buf); buf = NULL; break; }
        if ((size_t)total + got > cap) {
            size_t next = cap ? cap : 1 << 16;
            BYTE *p;
            while (next < (size_t)total + got) next *= 2;
            p = (BYTE *)realloc(buf, next);
            if (!p) { free(buf); buf = NULL; break; }
            buf = p;
            cap = next;
        }
        memcpy(buf + total, chunk, got);
        total += got;
    }
    InternetCloseHandle(req);
    InternetCloseHandle(net);
    if (!buf) return FALSE;
    *out = buf;
    *out_len = total;
    return TRUE;
}

// A release file (`name`, e.g. packs.json) from the first host in AIMON_RELEASE_BASES that has it.
static BOOL release_get(const WCHAR *name, void **out, size_t *out_len, size_t max)
{
    static const WCHAR *const bases[AIMON_RELEASE_HOSTS] = AIMON_RELEASE_BASES;
    WCHAR url[512];
    int i;
    for (i = 0; i < AIMON_RELEASE_HOSTS; ++i) {
        _snwprintf(url, 512, L"%ls%ls", bases[i], name);
        url[511] = 0;
        if (http_get(url, out, out_len, max)) return TRUE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Worker: resolve the form, then read or download and verify its pack

static void post_result(PackResult *r)
{
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_PACK_DONE, 0, (LPARAM)r)) {
        if (r) { free(r->pack); free(r->clips); free(r); }
    }
}

static BOOL stops(void) { return InterlockedCompareExchange(&g_stop, 0, 0) != 0; }

// Reads a cached pack file and checks it against the manifest hash.
static void *cached_verified(const char *name, const char *sha, size_t *len)
{
    WCHAR path[MAX_PATH];
    void *buf;
    char hex[65];
    if (!cache_path(name, path, MAX_PATH)) return NULL;
    buf = read_all(path, len);
    if (!buf) return NULL;
    sha_hex(buf, *len, hex);
    if (!hex_equal(hex, sha)) { free(buf); return NULL; }
    return buf;
}

// Downloads `name` from the release, verifies it against `sha`, caches it, returns the bytes.
static void *fetch_verified(const char *name, const char *sha, size_t *len, char *why, int cch)
{
    WCHAR path[MAX_PATH], wname[128];
    void *buf = NULL;
    size_t n = 0;
    char hex[65];

    buf = cached_verified(name, sha, len);
    if (buf) return buf;
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 128) <= 0) return NULL;
    if (!release_get(wname, &buf, &n, PACKS_MAX_BYTES)) {
        snprintf(why, cch, "download %s failed", name);
        return NULL;
    }
    sha_hex(buf, n, hex);
    if (!hex_equal(hex, sha)) {
        snprintf(why, cch, "%s sha256 mismatch", name);
        free(buf);
        return NULL;
    }
    if (cache_path(name, path, MAX_PATH)) write_atomic(path, buf, n);
    *len = n;
    return buf;
}

static DWORD WINAPI pack_worker(LPVOID param)
{
    PackWant want = *(PackWant *)param;
    PackResult *r = (PackResult *)calloc(1, sizeof(PackResult));
    void *man = NULL, *pack = NULL;
    size_t man_len = 0, pack_len = 0;
    PackEntry e;
    char why[200] = "";
    char name[80];
    BOOL found;

    free(param);
    if (!r) return 0;
    snprintf(r->want, sizeof(r->want), "%s", want.form);
    snprintf(r->form, sizeof(r->form), "%s", want.form);
    snprintf(r->line, sizeof(r->line), "%s", want.line);
    r->stage = want.stage;

    if (strcmp(want.form, "nyamo") == 0) {   // the bundled pack
        r->ok = TRUE;
        r->stage = 2;
        post_result(r);
        return 0;
    }

    // packs.json is small and changes when a line is released: fetch it, fall back to the cached copy.
    {
        WCHAR path[MAX_PATH];
        void *fresh = NULL;
        size_t fresh_len = 0;
        if (release_get(L"packs.json", &fresh, &fresh_len, MANIFEST_MAX_BYTES)) {
            man = fresh;
            man_len = fresh_len;
            if (cache_path("packs.json", path, MAX_PATH)) write_atomic(path, man, man_len);
        } else if (cache_path("packs.json", path, MAX_PATH)) {
            man = read_all(path, &man_len);
        }
    }
    if (!man) {
        snprintf(why, sizeof(why), "packs.json could not be read");
        goto fail;
    }
    if (stops()) goto fail;

    found = manifest_find((char *)man, want.form, &e);
    if (!found && manifest_fallback((char *)man, want.line, &e)) {
        app_log(L"aimon packs: %hs has no pack yet; showing %hs of its line (stage %d)",
                want.form, e.form, e.stage);
        found = TRUE;
    }
    if (!found) {
        app_log(L"aimon packs: no %hs pack and no %hs form at or below stage 2; showing Nyamo",
                want.form, want.line[0] ? want.line : "?");
        snprintf(r->form, sizeof(r->form), "nyamo");
        r->stage = 2;
        r->ok = TRUE;
        post_result(r);
        free(man);
        return 0;
    }
    if (strcmp(e.form, "nyamo") == 0) {   // the entry is the bundled one
        snprintf(r->form, sizeof(r->form), "nyamo");
        r->stage = 2;
        r->ok = TRUE;
        post_result(r);
        free(man);
        return 0;
    }
    snprintf(r->form, sizeof(r->form), "%s", e.form);
    snprintf(r->line, sizeof(r->line), "%s", e.line);
    r->stage = e.stage;

    snprintf(name, sizeof(name), "%s.vtm", e.form);
    pack = fetch_verified(name, e.vtm, &pack_len, why, sizeof(why));
    if (!pack) goto fail;
    snprintf(name, sizeof(name), "%s.clips", e.form);
    r->clips = (char *)fetch_verified(name, e.clips, &r->clips_len, why, sizeof(why));
    if (!r->clips) { free(pack); pack = NULL; goto fail; }
    if (stops()) { free(pack); free(r->clips); r->clips = NULL; goto fail; }

    r->pack = pack;
    r->pack_len = pack_len;
    r->ok = TRUE;
    free(man);
    post_result(r);
    return 0;

fail:
    free(man);
    r->ok = FALSE;
    snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "cancelled");
    post_result(r);
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread

static void kick(void)
{
    PackWant *w;
    HANDLE th;
    if (!g_want_valid || InterlockedCompareExchange(&g_busy, 0, 0)) return;
    w = (PackWant *)malloc(sizeof(*w));
    if (!w) return;
    pack_lock();
    *w = g_want;
    g_again = FALSE;
    pack_unlock();
    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) { free(w); return; }
    th = CreateThread(NULL, 0, pack_worker, w, 0, NULL);
    if (th) {
        pack_lock();
        g_thread = th;
        pack_unlock();
    } else {
        free(w);
        InterlockedExchange(&g_busy, 0);
    }
}

void aimon_packs_start(void)
{
    pack_lock();   // creates the critical section on first use
    g_stop = 0;
    g_busy = 0;
    g_want_valid = FALSE;
    g_again = FALSE;
    g_thread = NULL;
    pack_unlock();
    InterlockedExchange(&g_stop, 0);
    InterlockedExchange(&g_busy, 0);
}

void aimon_packs_stop(void)
{
    HANDLE th;
    InterlockedExchange(&g_stop, 1);
    pack_lock();
    th = g_thread;
    g_thread = NULL;
    pack_unlock();
    if (th) {
        WaitForSingleObject(th, 3000);
        CloseHandle(th);
    }
    if (g_main_wnd) KillTimer(g_main_wnd, PACK_TIMER);
}

// The account's active form (secretary_set_active_form, on every whoami read). Only the latest request counts: a
// download still running for an older one is dropped when it ends (Kim 2026-12-03: "switching aimon doesn't update
// to the selected aimon"; switching back to Nyamo while another form downloaded put that form on screen after it).
void aimon_packs_want(const char *form, const char *line, int stage)
{
    BOOL same;
    if (!form || !*form) return;
    pack_lock();
    same = g_want_valid && strcmp(g_want.form, form) == 0;
    pack_unlock();
    if (same && (InterlockedCompareExchange(&g_busy, 0, 0) ||
                 (strcmp(g_done, form) == 0 && (!g_done_fallback || GetTickCount() - g_done_at < PACKS_RECHECK_MS))))
        return;   // asked already: running, or shown (its own pack, or a fallback looked for recently)
    if (strcmp(form, "nyamo") == 0) {   // bundled: no download
        pack_lock();
        snprintf(g_want.form, sizeof(g_want.form), "nyamo");
        snprintf(g_want.line, sizeof(g_want.line), "nyamo");
        g_want.stage = 2;
        g_want_valid = TRUE;
        g_again = FALSE;
        pack_unlock();
        if (g_main_wnd) KillTimer(g_main_wnd, PACK_TIMER);
        secretary_apply_pack("nyamo", NULL, 0, NULL, 0);
        snprintf(g_done, sizeof(g_done), "nyamo");
        g_done_fallback = FALSE;
        g_done_at = GetTickCount();
        return;
    }
    pack_lock();
    snprintf(g_want.form, sizeof(g_want.form), "%s", form);
    snprintf(g_want.line, sizeof(g_want.line), "%s", line ? line : "");
    g_want.stage = stage;
    g_want_valid = TRUE;
    pack_unlock();
    if (InterlockedCompareExchange(&g_busy, 0, 0)) { g_again = TRUE; return; }
    kick();
}

void aimon_packs_on_done(LPARAM lp)
{
    PackResult *r = (PackResult *)lp;
    BOOL stale;
    if (!r) return;
    pack_lock();
    g_thread = NULL;
    pack_unlock();
    InterlockedExchange(&g_busy, 0);
    pack_lock();
    stale = !g_want_valid || strcmp(r->want, g_want.form) != 0;
    pack_unlock();
    if (stale) {
        app_log(L"aimon packs: %hs is no longer the active form; dropped", r->want);
    } else if (r->ok) {
        secretary_apply_pack(r->form, r->pack, r->pack_len, r->clips, r->clips_len);
        snprintf(g_done, sizeof(g_done), "%s", r->want);
        g_done_fallback = strcmp(r->want, r->form) != 0;
        g_done_at = GetTickCount();
    } else {
        app_log(L"aimon packs: %hs; keeping the current pet", r->why);
        if (g_main_wnd) SetTimer(g_main_wnd, PACK_TIMER, PACKS_RETRY_MS, NULL);
    }
    free(r->pack);
    free(r->clips);
    free(r);
    if (g_again) { g_again = FALSE; kick(); }
}

void aimon_packs_on_timer(void)
{
    if (g_main_wnd) KillTimer(g_main_wnd, PACK_TIMER);
    if (g_want_valid) kick();
}
