// aimon_parcel.c - files between the devices of one Aimon account, carried by the pet (docs/SERVER.md "Parcels"; Kim
// 2026-12-04: "load up an image to nyamo then send to wanted device, then nyamo delivers that to the device with bag on
// her"). The PC's side of it:
//
//  The bag (Kim 2026-12-10: "when i let aimon bag a file, then on pc i summon the aimon still wearing the bag, then the aimon
//  put the bag down then file transfer succeeds"). The server counts the files in her bag (`presence.bag`, every presence answer:
//  parcel_bag); while there are any she wears it on whichever device shows her, so a 소환 takes it along by itself. parcel_sync is
//  the one place that puts it on and takes it off: never on a failure, only when the bag is empty.
//
//  Sending. Files dropped on her or picked from her bubble (파일 보내기) -> a worker asks whoami whether the account has another
//  device (and checks the files: 1 byte to 1 GB; the server holds a free account to 50 MB) -> she puts the bag on and stays, a
//  worker per batch: parcelSend("bag"), the bytes to the VM (WinINet, https, POST of exactly `size` bytes), parcelReady, or
//  parcelCancel when the upload failed. It goes on when she is summoned away meanwhile. The clipboard and screen modules' own
//  files (phone_only) go straight to a phone as before: the device named, parcelReady through tailmon_presence.c carries her.
//
//  Receiving. A change of the account's `parcels` document (the long poll of tailmon_presence.c), the start, her arrival with
//  the bag (after FETCH_AFTER_MS, so she is seen wearing it) and a retry after a failure wake a worker: parcelInbox, then per
//  parcel parcelGet, the bytes to <Downloads>/Aimon/<id>.part, the byte count checked, a rename to a name that never overwrites
//  anything, the id kept on disk (a restart never saves it twice), parcelGot, and only when that was taken the VM is told to
//  delete the bytes (/parcel/del with the same ticket). The last one empties the bag: it comes off, then a card beside her (or a
//  tray balloon) says the file arrived; its button shows it in Explorer. A received file is never opened or run, and carries
//  the "from the internet" mark.
//
// Threads: the UI thread owns every decision and every state below marked UI; workers (devices, upload, inbox) only call the
// server and the VM and post WM_APP_PARCEL_DONE to g_main_wnd. Their WinINet handles are registered (h_add) so that
// parcel_stop, at quit, closes them and the workers end; nothing is written to disk once it started.
#include "common.h"
#include "aimon_text.h"
#include "version.h"

#include <wininet.h>
#include <objbase.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef OFN_ENABLESIZING
#define OFN_ENABLESIZING 0x00800000
#endif

#define PC_FILES        10                      // files at a time
#define PC_DEVS         8
#define PC_MAX_BYTES    (1024ULL * 1024 * 1024) // the most any account may send (server/Plus.js: 1 GB with 아이몬 플러스); the server refuses a file over the account's own limit (50 MB) before any byte goes
#define PC_CHUNK        (64 * 1024)
#define PC_HTTP_MS      30000
#define PC_RECV_MAX     12                      // the server keeps 12 parcels
#define PC_INBOX_RETRY  (3 * 60 * 1000)         // after a failure (sooner the first times: inbox_worker)
#define FETCH_AFTER_MS  2300                    // she is seen wearing the bag this long (the teleport in, then 1.5 s) before its files come
#define PC_INBOX_BEAT   (15 * 60 * 1000)        // the long poll is the news; this only catches a missed one
#define PC_END_MS       8000                    // the bag's phase 2 may take this long to play
#define PC_CARD_WAIT_MS 30000                   // a received-file card waits this long for the card slot, then a balloon
#define PC_HANDLES      24
#define PC_LINGER_MS    8000                    // a batch is sent: the bag waits this long for the presence answer that counts it
#define PC_READY_MAX_MS (60UL * 60 * 1000)      // stop retrying parcelReady after 60 minutes (the server drops the upload then)
#define PC_GONE_MAX     12                      // the server keeps 12 parcels

// ---------------------------------------------------------------------------
// Messages between the workers and the UI thread (flat: free() releases them)

typedef struct { int n; WCHAR path[PC_FILES][MAX_PATH]; BOOL phone_only; } FileList;   // phone_only: aimon_handoff.c / aimon_snap.c send to a phone, never to a PC
typedef struct { char id[48]; char name[96]; int phone; } Dev;
typedef struct {
    FileList files;
    ULONGLONG size[PC_FILES];
    int tid;                    // a TextId to show instead of going on (0 = none)
    char why[200];              // the server's sentence, or "" (with tid 0 and no devices: no connection)
    int ndev;
    Dev dev[PC_DEVS];
} DevResult;
typedef struct { FileList files; ULONGLONG size[PC_FILES]; Dev to; BOOL bag; } SendJob;   // bag: into her bag, not to a device
typedef struct { char id[24]; BOOL last; } ReadyMsg;
typedef struct { int tid; int n; char text[200]; } FailMsg;   // n: a number the text takes
typedef struct { WCHAR path[MAX_PATH]; WCHAR name[130]; char from[96]; } RecvItem;
typedef struct { int n; BOOL bag; RecvItem it[PC_RECV_MAX]; } RecvMsg;

// ---------------------------------------------------------------------------
// State

static BOOL g_inited;                           // UI
static CRITICAL_SECTION g_cs;                   // guards g_stop and g_h
static BOOL g_stop;
static HINTERNET g_h[PC_HANDLES];
static volatile LONG g_stopping;
static HANDLE g_inbox_ev;                       // auto-reset: look at the inbox
static volatile LONG g_inbox_wake;
static HANDLE g_inbox_thread, g_who_thread, g_send_thread;   // UI

static BOOL g_busy;                             // UI: a batch is under way, from the drop to the delivery's end
static Dev g_to;                                // UI: the device this batch goes to
static BOOL g_sending;                          // UI: a batch of this PC is being uploaded
static int g_bag_n;                             // UI: the files in her bag (the last presence answer)
static DWORD g_linger;                          // UI: a batch ended; the presence answer that counts it comes by then
static BOOL g_wear;                             // UI: she wears the bag on this screen ...
static DWORD g_wear_at;                         // ... since
static volatile LONG g_fetch_ok;                // her bag's files may be fetched: she is here, wearing it
static volatile LONG g_unbag;                   // the bag was emptied: a batch still uploading ends quietly
static volatile LONG g_sent_any;                // this run bagged a file (its uploads are not a crash's leftovers)
static int g_end;                               // UI: 1 = phase 2 was asked, waiting to see it played, then phase 0
static DWORD g_end_at;
static DWORD g_moved_at;                        // UI: the last file was handed over; she should leave by now (else the bag comes off)
static char g_arr[8][24];                       // UI: parcels whose arrival with the bag was handled
static int g_arr_n;
static WCHAR g_last_path[MAX_PATH];             // UI: the last received file (the card's button, the balloon)
static struct { BOOL on; int n; WCHAR title[128], sub[64]; DWORD since; BOOL bag; } g_card;   // UI: a received-file card waiting for its turn (bag: after the bag is off)

static volatile LONG g_receiving;               // the inbox worker reads or downloads

BOOL parcel_transferring(void) { return g_inited && (g_busy || g_receiving); }

static BOOL stopping(void) { return InterlockedCompareExchange(&g_stopping, 0, 0) != 0; }

// ---------------------------------------------------------------------------
// WinINet handles a quit may close from another thread

static BOOL h_add(HINTERNET h)
{
    int i;
    if (!h) return FALSE;
    EnterCriticalSection(&g_cs);
    if (!g_stop)
        for (i = 0; i < PC_HANDLES; ++i)
            if (!g_h[i]) { g_h[i] = h; LeaveCriticalSection(&g_cs); return TRUE; }
    LeaveCriticalSection(&g_cs);
    InternetCloseHandle(h);
    return FALSE;
}

static void h_del(HINTERNET h)
{
    int i;
    BOOL mine = FALSE;
    if (!h) return;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < PC_HANDLES; ++i)
        if (g_h[i] == h) { g_h[i] = NULL; mine = TRUE; }
    LeaveCriticalSection(&g_cs);
    if (mine) InternetCloseHandle(h);
}

typedef struct { HINTERNET net, con, req; } Http;

static void http_close(Http *h)
{
    h_del(h->req);
    h_del(h->con);
    h_del(h->net);
    h->req = h->con = h->net = NULL;
}

// https only: the connection to the URL's host, the request opened (not sent).
static BOOL http_open(Http *h, const char *url, const WCHAR *verb, char *why, int cch)
{
    WCHAR wurl[700], host[256], path[512], extra[512], full[1100];
    URL_COMPONENTSW uc;
    DWORD timeout = PC_HTTP_MS;

    h->net = h->con = h->req = NULL;
    if (!url || strncmp(url, "https://", 8) != 0 || strlen(url) > 600 ||
        MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 700) <= 0) {
        snprintf(why, cch, "not an https address");
        return FALSE;
    }
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 512;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 512;
    if (!InternetCrackUrlW(wurl, 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS || !host[0]) {
        snprintf(why, cch, "bad address");
        return FALSE;
    }
    _snwprintf(full, 1100, L"%ls%ls", path, extra);
    full[1099] = 0;
    h->net = InternetOpenW(L"Aimon/" VIM_VERSION_STR, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!h->net) { snprintf(why, cch, "InternetOpen %lu", GetLastError()); return FALSE; }
    if (!h_add(h->net)) { h->net = NULL; snprintf(why, cch, "stopping"); return FALSE; }
    InternetSetOptionW(h->net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(h->net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(h->net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    h->con = InternetConnectW(h->net, host, uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    if (!h->con) { snprintf(why, cch, "connect %lu", GetLastError()); http_close(h); return FALSE; }
    if (!h_add(h->con)) { h->con = NULL; snprintf(why, cch, "stopping"); http_close(h); return FALSE; }
    h->req = HttpOpenRequestW(h->con, verb, full, NULL, NULL, NULL,
                              INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                  INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI,
                              0);
    if (!h->req) { snprintf(why, cch, "request %lu", GetLastError()); http_close(h); return FALSE; }
    if (!h_add(h->req)) { h->req = NULL; snprintf(why, cch, "stopping"); http_close(h); return FALSE; }
    return TRUE;
}

static DWORD http_status(Http *h)
{
    DWORD status = 0, len = sizeof(status);
    if (!HttpQueryInfoW(h->req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL)) status = 0;
    return status;
}

// The (small) answer body into out, NUL-terminated.
static void http_body(Http *h, char *out, int cch)
{
    DWORD got = 0, total = 0;
    while (total + 1 < (DWORD)cch && InternetReadFile(h->req, out + total, (DWORD)cch - 1 - total, &got) && got) total += got;
    out[total] = 0;
}

// ---------------------------------------------------------------------------
// Small helpers

static const WCHAR *base_name(const WCHAR *path)
{
    const WCHAR *b = path, *p;
    for (p = path; *p; ++p)
        if (*p == L'\\' || *p == L'/') b = p + 1;
    return b;
}

// The server's sentence out of "aimon: <code>: <sentence>"; NULL when the failure was not a server answer.
static const char *sentence(const char *why)
{
    const char *p = why, *q;
    if (!p || strncmp(p, "aimon: ", 7) != 0) return NULL;
    p += 7;
    q = strstr(p, ": ");
    if (q && q - p <= 24) p = q + 2;
    return *p ? p : NULL;
}

static BOOL valid_id(const char *s)
{
    size_t n = s ? strlen(s) : 0, i;
    if (n < 8 || n > 20) return FALSE;
    for (i = 0; i < n; ++i)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return FALSE;
    return TRUE;
}

static BOOL jstring(const char *obj, const char *key, char *out, int cch)
{
    AimonBuf b = {0};
    const char *p = tailmon_jfind(obj, key);
    BOOL ok = p && tailmon_jstr(p, &b) && b.p && (int)b.len < cch;
    if (ok) memcpy(out, b.p, b.len + 1); else out[0] = 0;
    free(b.p);
    return ok;
}

static const char *ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) ++p;
    return p;
}

static const char *mime_of(const WCHAR *name)
{
    static const struct { const WCHAR *ext; const char *mime; } table[] = {
        {L".png", "image/png"}, {L".jpg", "image/jpeg"}, {L".jpeg", "image/jpeg"}, {L".gif", "image/gif"},
        {L".webp", "image/webp"}, {L".heic", "image/heic"}, {L".pdf", "application/pdf"}, {L".txt", "text/plain"},
        {L".csv", "text/csv"}, {L".json", "application/json"}, {L".zip", "application/zip"}, {L".mp4", "video/mp4"},
        {L".mp3", "audio/mpeg"}, {L".m4a", "audio/mp4"},
    };
    const WCHAR *dot = wcsrchr(name, L'.');
    size_t i;
    if (dot)
        for (i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
            if (_wcsicmp(dot, table[i].ext) == 0) return table[i].mime;
    return "application/octet-stream";
}

// A message for the owner: the card beside her while she is shown, else the tray balloon (the one the app uses for presence).
static void say(const WCHAR *text)
{
    if (tailmon_presence_holds() && !secretary_presence_offscreen()) secretary_note_show(TX(T_B_FILE), text, SECRETARY_NOTE_MS);
    else tray_balloon(TX(T_B_FILE), text);
}

static void say_utf8(const char *text)
{
    WCHAR w[200];
    if (MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 200) <= 0) { say(TX(T_PC_UP_FAIL)); return; }
    w[199] = 0;
    say(w);
}

// Posts a result to the UI thread (a malloc'd flat struct); freed here when it cannot be posted.
static void post(WPARAM op, void *p)
{
    if (!g_main_wnd || stopping() || !PostMessageW(g_main_wnd, WM_APP_PARCEL_DONE, op, (LPARAM)p)) free(p);
}

static BOOL bag_wanted(void) { return g_bag_n > 0 || g_sending || g_linger || g_moved_at; }

static void timer_sync(void)
{
    BOOL want = g_end || g_card.on || g_moved_at || g_linger || (g_wear && (!bag_wanted() || !g_fetch_ok));
    if (!g_main_wnd) return;
    if (want) SetTimer(g_main_wnd, PARCEL_TIMER, 400, NULL);
    else KillTimer(g_main_wnd, PARCEL_TIMER);
}

// The bag she shows is the bag she carries. Idempotent: called after every change and on the presence's 3 s turn.
void parcel_sync(void)
{
    DWORD now = GetTickCount();
    BOOL want, fetch;
    if (!g_inited) return;
    want = bag_wanted();
    if (secretary_presence_hidden()) {
        g_wear = FALSE;
        g_end = 0;
    } else if (want && !g_wear) {   // filled while she is here
        secretary_parcel(1);
        g_wear = TRUE;
        g_wear_at = now;
        g_end = 0;
    } else if (want) {
        if (secretary_parcel_state() == 0) secretary_parcel(3);   // the core was made after she arrived
    } else if (g_wear && now - g_wear_at >= FETCH_AFTER_MS) {   // empty: off it comes (parcel_on_timer ends the phase)
        secretary_parcel(2);
        g_wear = FALSE;
        g_end = 1;
        g_end_at = now + PC_END_MS;
    }
    fetch = g_wear && now - g_wear_at >= FETCH_AFTER_MS && tailmon_presence_holds();
    if (InterlockedExchange(&g_fetch_ok, fetch) == 0 && fetch) parcel_inbox_wake();
    timer_sync();
}

void parcel_bag(int n)
{
    if (!g_inited) return;
    g_bag_n = n > 0 ? n : 0;
    if (g_bag_n) g_linger = 0;
    parcel_sync();
}

void parcel_arrived(void)
{
    if (!g_inited) return;
    g_wear = bag_wanted();
    g_wear_at = GetTickCount();
    g_end = 0;
    secretary_parcel(g_wear ? 3 : 0);
    parcel_sync();
}

// A batch is over, or never started.
static void batch_end(void)
{
    g_busy = g_sending = FALSE;
    g_moved_at = 0;
    parcel_sync();
}

// ---------------------------------------------------------------------------
// Sending, worker 1: the files and the account's other devices

static BOOL devices_of(const char *v, Dev *dev, int *n)
{
    const char *p = tailmon_jfind(v, "devices");
    *n = 0;
    if (!p) {
        p = strstr(v, "\"devices\":");
        if (p) p += 10;
    }
    p = ws(p);
    if (!p || *p != '[') return FALSE;
    for (p = ws(p + 1); p && *p == '{' && *n < PC_DEVS;) {
        const char *e = tailmon_jskip(p), *me = tailmon_jfind(p, "me");
        char kind[16], name[96];
        Dev *d = &dev[*n];
        if (!e) break;
        if (!(me && strncmp(me, "true", 4) == 0) && jstring(p, "device", d->id, sizeof(d->id)) && d->id[0]) {
            if (!jstring(p, "kind", kind, sizeof(kind))) kind[0] = 0;
            if (!jstring(p, "name", name, sizeof(name))) name[0] = 0;
            snprintf(d->name, sizeof(d->name), "%s", name);
            d->phone = strcmp(kind, "pc") != 0;
            ++*n;
        }
        p = ws(e);
    }
    return TRUE;
}

static DWORD WINAPI who_worker(LPVOID param)
{
    FileList *fl = (FileList *)param;
    DevResult *r = (DevResult *)calloc(1, sizeof(DevResult));
    char why[200], *v;
    int i;

    if (!r) { free(fl); return 0; }
    r->files = *fl;
    free(fl);
    for (i = 0; i < r->files.n && !r->tid; ++i) {   // every file is checked before any call
        WIN32_FILE_ATTRIBUTE_DATA a;
        ULONGLONG size;
        if (!GetFileAttributesExW(r->files.path[i], GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            r->tid = T_PC_NOT_FILE;
            break;
        }
        size = ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow;
        r->size[i] = size;
        if (size == 0) r->tid = T_PC_EMPTY;
        else if (size > PC_MAX_BYTES) r->tid = T_PC_TOO_BIG;
    }
    if (!r->tid && !stopping()) {
        v = tailmon_call("whoami", "", 0, why, sizeof(why));
        if (!v) {
            const char *s = sentence(why);
            snprintf(r->why, sizeof(r->why), "%s", s ? s : "");
            r->tid = s ? 0 : T_PR_NO_CONNECT;
        } else {
            if (!devices_of(v, r->dev, &r->ndev)) r->ndev = 0;
            free(v);
        }
    }
    post(PARCEL_OP_DEVICES, r);
    return 0;
}

// ---------------------------------------------------------------------------
// Sending, worker 2: parcelSend, the bytes to the VM, parcelCancel

static BOOL upload(const WCHAR *path, ULONGLONG size, const char *url, char *why, int cch)
{
    Http h = {0};
    HANDLE f;
    BYTE *buf = (BYTE *)malloc(PC_CHUNK);
    INTERNET_BUFFERSW ib;
    ULONGLONG sent = 0;
    BOOL ok = FALSE;
    DWORD status;
    char body[256];

    if (!buf) { snprintf(why, cch, "out of memory"); return FALSE; }
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) { snprintf(why, cch, "open %lu", GetLastError()); free(buf); return FALSE; }
    if (!http_open(&h, url, L"POST", why, cch)) goto done;
    ZeroMemory(&ib, sizeof(ib));
    ib.dwStructSize = sizeof(ib);
    ib.lpcszHeader = L"Content-Type: application/octet-stream\r\n";
    ib.dwHeadersLength = (DWORD)wcslen(ib.lpcszHeader);
    ib.dwBufferTotal = (DWORD)size;
    if (!HttpSendRequestExW(h.req, &ib, NULL, 0, 0)) { snprintf(why, cch, "send %lu", GetLastError()); goto done; }
    while (sent < size) {
        DWORD want = (DWORD)(size - sent < PC_CHUNK ? size - sent : PC_CHUNK), got = 0, off = 0;
        if (stopping()) { snprintf(why, cch, "stopping"); goto done; }
        if (!ReadFile(f, buf, want, &got, NULL) || got == 0) { snprintf(why, cch, "the file changed while it was read"); goto done; }
        while (off < got) {
            DWORD wrote = 0;
            if (!InternetWriteFile(h.req, buf + off, got - off, &wrote) || wrote == 0) {
                snprintf(why, cch, "upload %lu", GetLastError());
                goto done;
            }
            off += wrote;
        }
        sent += got;
    }
    if (!HttpEndRequestW(h.req, NULL, 0, 0)) { snprintf(why, cch, "end %lu", GetLastError()); goto done; }
    status = http_status(&h);
    http_body(&h, body, sizeof(body));
    if (status != 200 || !strstr(body, "\"ok\":true")) {
        snprintf(why, cch, "the VM answered %lu %.120s", status, body);
        goto done;
    }
    ok = TRUE;
done:
    http_close(&h);
    CloseHandle(f);
    free(buf);
    return ok;
}

static void fail(int tid, const char *text)
{
    FailMsg *m = (FailMsg *)calloc(1, sizeof(FailMsg));
    if (!m) return;
    m->tid = tid;
    if (text) snprintf(m->text, sizeof(m->text), "%s", text);
    post(PARCEL_OP_FAIL, m);
}

static DWORD WINAPI send_worker(LPVOID param)
{
    SendJob *j = (SendJob *)param;
    BOOL failed = FALSE;
    int i;

    for (i = 0; i < j->files.n && !stopping() && !(j->bag && g_unbag); ++i) {
        AimonBuf args = {0};
        char utf[600], why[200], id[40] = "", up[640] = "", *v;
        char num[32];
        const WCHAR *name = base_name(j->files.path[i]);
        BOOL got = FALSE, sent = FALSE;
        ReadyMsg *m;

        if (WideCharToMultiByte(CP_UTF8, 0, name, -1, utf, sizeof(utf), NULL, NULL) <= 0) snprintf(utf, sizeof(utf), "file");
        aimon_buf_json(&args, j->bag ? "bag" : j->to.id);
        aimon_buf_str(&args, ",");
        aimon_buf_json(&args, utf);
        snprintf(num, sizeof(num), ",%lu,", (unsigned long)j->size[i]);   // at most 1 GB, which an unsigned long holds: no 64-bit printf (two C runtimes)
        aimon_buf_str(&args, num);
        aimon_buf_json(&args, mime_of(name));
        v = args.failed ? NULL : tailmon_call("parcelSend", args.p, 1, why, sizeof(why));
        free(args.p);
        if (!v) {
            const char *s = sentence(why);
            if (!stopping()) fail(s ? 0 : T_PC_UP_FAIL, s);
            failed = TRUE;
            break;
        }
        got = jstring(v, "id", id, sizeof(id)) && valid_id(id) && jstring(v, "up", up, sizeof(up));
        free(v);
        if (!got) { if (!stopping()) fail(T_PC_UP_FAIL, NULL); failed = TRUE; break; }
        sent = upload(j->files.path[i], j->size[i], up, why, sizeof(why));
        if (!sent) {
            char arg[64], bye[160];
            if (!stopping()) {
                snprintf(arg, sizeof(arg), "\"%s\"", id);
                v = tailmon_call("parcelCancel", arg, 1, bye, sizeof(bye));
                free(v);
                fail(T_PC_UP_FAIL, NULL);
            }
            failed = TRUE;
            break;
        }
        if (j->bag) {
            char arg[64];
            DWORD started = GetTickCount(), wait = 3000, slept;
            snprintf(arg, sizeof(arg), "\"%s\",false", id);
            // the file is on the VM: until the server knows, it would be dropped in an hour, so retry up to then (unless signed out or dropped)
            for (;;) {
                v = tailmon_call("parcelReady", arg, 1, why, sizeof(why));
                if (v || stopping() || g_unbag || strstr(why, "not_found") || strstr(why, "invalid_argument") ||
                    strstr(why, "auth:") || strstr(why, "no key") || (DWORD)(GetTickCount() - started) >= PC_READY_MAX_MS)
                    break;
                for (slept = 0; slept < wait && !stopping() && !g_unbag; slept += 250) Sleep(250);
                wait = wait < 60000 ? wait * 2 : 60000;
            }
            if (!v) {   // refused, timed out, or signed out (or the bag was emptied)
                if (!g_unbag) {
                    const char *s = sentence(why);
                    failed = TRUE;
                    if (!stopping()) fail(s ? 0 : T_PC_UP_FAIL, s);
                }
                break;
            }
            free(v);
            continue;
        }
        m = (ReadyMsg *)calloc(1, sizeof(ReadyMsg));
        if (!m) { fail(T_PC_UP_FAIL, NULL); break; }
        snprintf(m->id, sizeof(m->id), "%s", id);
        m->last = i == j->files.n - 1;
        post(PARCEL_OP_READY, m);
    }
    if (j->bag && !failed) post(PARCEL_OP_BAGGED, NULL);
    free(j);
    return 0;
}

// ---------------------------------------------------------------------------
// Sending, UI thread

BOOL parcel_can_send(void)
{
    return g_inited && aimon_signed_in() && tailmon_presence_holds() && !secretary_presence_offscreen();
}

static void start_batch(const FileList *src)
{
    FileList *fl;
    if (!g_inited || !src || src->n <= 0) return;
    if (!parcel_can_send()) { tray_balloon(TX(T_B_FILE), TX(T_PC_NOT_HERE)); return; }
    if (g_busy) { say(TX(T_PC_BUSY)); return; }
    fl = (FileList *)malloc(sizeof(FileList));
    if (!fl) return;
    *fl = *src;
    g_busy = TRUE;
    if (g_who_thread) { CloseHandle(g_who_thread); g_who_thread = NULL; }   // the last one posted its answer: it is ending (or ended)
    g_who_thread = CreateThread(NULL, 0, who_worker, fl, 0, NULL);
    if (!g_who_thread) { free(fl); g_busy = FALSE; say(TX(T_PC_UP_FAIL)); }
}

// The device choice beside her: "PC  <name>" / "<phone word>  <name>". Returns the index, or -1 (Esc, a click elsewhere).
static int choose_device(const Dev *dev, int n)
{
    HMENU menu = CreatePopupMenu();
    POINT at;
    UINT cmd;
    int i;

    if (!menu) return -1;
    for (i = 0; i < n; ++i) {
        WCHAR name[96], label[220], *to = label;
        const WCHAR *kind = dev[i].phone ? TX(T_N_PHONE) : L"PC", *from;
        if (MultiByteToWideChar(CP_UTF8, 0, dev[i].name, -1, name, 96) <= 0) name[0] = 0;
        name[95] = 0;
        for (from = kind; *from && to < label + 40; ++from) *to++ = *from;
        *to++ = L' ';
        *to++ = L' ';
        for (from = name; *from && to < label + 216; ++from) {   // "&" is a mnemonic in a menu: doubled it is an ampersand
            if (*from == L'&') *to++ = L'&';
            *to++ = *from;
        }
        *to = 0;
        AppendMenuW(menu, MF_STRING, (UINT)(100 + i), label);
    }
    if (!secretary_pet_anchor(&at) && !GetCursorPos(&at)) at.x = at.y = 100;
    SetForegroundWindow(g_main_wnd);
    cmd = secretary_card_menu(menu, at, g_main_wnd);
    DestroyMenu(menu);
    return cmd >= 100 && cmd < (UINT)(100 + n) ? (int)cmd - 100 : -1;
}

static void on_devices(DevResult *r)
{
    int pick = 0;
    SendJob *j;

    if (r->tid || r->ndev == 0) {
        g_busy = FALSE;
        if (r->tid) say(TX((TextId)r->tid));
        else if (r->why[0]) say_utf8(r->why);
        else say(TX(T_PC_NO_DEVICE));
        return;
    }
    if (r->files.phone_only) {   // the clipboard and screen modules: phones only
        int i, k = 0;
        for (i = 0; i < r->ndev; ++i) if (r->dev[i].phone) r->dev[k++] = r->dev[i];
        r->ndev = k;
        if (k == 0) { g_busy = FALSE; say(TX(T_HO_NO_PHONE)); return; }
    }
    if (r->files.phone_only && r->ndev > 1) pick = choose_device(r->dev, r->ndev);
    if (pick < 0) { g_busy = FALSE; return; }
    if (r->files.phone_only && !parcel_can_send()) { g_busy = FALSE; say(TX(T_PC_NOT_HERE)); return; }   // she left meanwhile
    j = (SendJob *)calloc(1, sizeof(SendJob));
    if (!j) { g_busy = FALSE; return; }
    j->bag = !r->files.phone_only;
    j->files = r->files;
    memcpy(j->size, r->size, sizeof(j->size));
    j->to = r->dev[pick];
    g_to = j->to;
    InterlockedExchange(&g_unbag, 0);
    if (j->bag) InterlockedExchange(&g_sent_any, 1);
    g_sending = TRUE;   // she stops and puts the bag on
    parcel_sync();
    say(TX(T_PC_UPLOADING));
    if (g_send_thread) { CloseHandle(g_send_thread); g_send_thread = NULL; }
    g_send_thread = CreateThread(NULL, 0, send_worker, j, 0, NULL);
    if (!g_send_thread) { free(j); batch_end(); say(TX(T_PC_UP_FAIL)); }
}

static void on_ready(const ReadyMsg *m)
{
    if (tailmon_parcel_ready(m->id, m->last)) return;
    if (m->last) { batch_end(); say(TX(T_PC_UP_FAIL)); }
}

// The batch is in the bag (or the bag was emptied meanwhile). She stays, wearing it: the presence asked for now counts the files.
static void on_bagged(void)
{
    g_linger = g_unbag ? 0 : (GetTickCount() + PC_LINGER_MS) | 1;
    batch_end();
    tailmon_presence_refresh();
    if (!g_unbag && tailmon_presence_holds()) say(TX(T_PC_BAGGED));
}

// The answer of parcelReady for the last file (tailmon_presence.c): how it went.
void parcel_delivery(const char *how, BOOL failed, const char *why)
{
    if (!g_inited || !g_busy) return;
    if (failed) {
        const char *s = sentence(why);
        batch_end();
        if (s) say_utf8(s); else say(TX(T_PC_UP_FAIL));
    } else if (how && strcmp(how, "moved") == 0) {
        // she walks out with the bag (apply_doc made her leave: the core keeps drawing it); if she is still here after a while
        // the hand-over did not take, and the bag comes off
        g_busy = g_sending = FALSE;
        g_moved_at = (GetTickCount() + 8000) | 1;
        parcel_sync();
    } else if (how && strcmp(how, "offline") == 0) {
        WCHAR name[96], text[200];
        batch_end();
        if (MultiByteToWideChar(CP_UTF8, 0, g_to.name, -1, name, 96) <= 0) name[0] = 0;
        name[95] = 0;
        _snwprintf(text, 200, TX(T_PC_OFFLINE), name);
        text[199] = 0;
        say(text);
    } else {
        batch_end();
        say(TX(T_PC_SENT));
    }
}

static void collect(FileList *fl, const WCHAR *dir, const WCHAR *name)
{
    if (fl->n >= PC_FILES) return;
    if (dir && dir[0]) _snwprintf(fl->path[fl->n], MAX_PATH, L"%ls\\%ls", dir, name);
    else lstrcpynW(fl->path[fl->n], name, MAX_PATH);
    fl->path[fl->n][MAX_PATH - 1] = 0;
    ++fl->n;
}

static DWORD WINAPI unbag_worker(LPVOID param)
{
    char why[200], *v;
    FailMsg *m = (FailMsg *)calloc(1, sizeof(FailMsg));
    (void)param;
    if (!m) return 0;
    v = tailmon_call("parcelUnbag", "", 0, why, sizeof(why));
    if (!v) {
        const char *s = sentence(why);
        if (s) snprintf(m->text, sizeof(m->text), "%s", s); else m->tid = T_PR_NO_CONNECT;
    }
    free(v);
    post(PARCEL_OP_UNBAGGED, m);
    return 0;
}

// With files in her bag, 파일 보내기 asks: 파일 더 담기 / 클립보드 보내기 (module on) / 가방 비우기. With an empty bag and the clip module
// ready it asks 파일 고르기 / 클립보드 보내기. TRUE = go on to the file dialog.
static BOOL bag_menu(void)
{
    HMENU menu = CreatePopupMenu();
    POINT at;
    UINT cmd;
    BOOL clip = handoff_clip_ready();
    if (!menu) return TRUE;
    AppendMenuW(menu, MF_STRING, 100, TX(g_bag_n > 0 ? T_PC_MORE : T_PC_PICK));
    if (clip) AppendMenuW(menu, MF_STRING, 102, TX(T_MOD_CLIP));
    if (g_bag_n > 0) AppendMenuW(menu, MF_STRING, 101, TX(T_PC_UNBAG));
    if (!secretary_pet_anchor(&at) && !GetCursorPos(&at)) at.x = at.y = 100;
    SetForegroundWindow(g_main_wnd);
    cmd = secretary_card_menu(menu, at, g_main_wnd);
    DestroyMenu(menu);
    if (cmd == 102) { handoff_clip_send(); return FALSE; }
    if (cmd != 101) return cmd == 100;
    if (g_who_thread && WaitForSingleObject(g_who_thread, 0) == WAIT_TIMEOUT) { say(TX(T_PC_BUSY)); return FALSE; }   // its connection is in use
    InterlockedExchange(&g_unbag, 1);   // a batch still uploading ends after its file
    if (g_who_thread) CloseHandle(g_who_thread);
    g_who_thread = CreateThread(NULL, 0, unbag_worker, NULL, 0, NULL);
    return FALSE;
}

// The bubble's 파일 보내기: the file dialog (several files allowed, up to 10), then the same as a drop.
static void do_pick(void)
{
    OPENFILENAMEW ofn;
    WCHAR *buf, filter[128];
    FileList *fl;
    int len;

    if (!parcel_can_send()) { tray_balloon(TX(T_B_FILE), TX(T_PC_NOT_HERE)); return; }
    if ((g_bag_n > 0 || handoff_clip_ready()) && !bag_menu()) return;
    if (g_busy) { say(TX(T_PC_BUSY)); return; }
    buf = (WCHAR *)calloc(32768, sizeof(WCHAR));
    fl = (FileList *)calloc(1, sizeof(FileList));
    if (!buf || !fl) { free(buf); free(fl); return; }
    len = _snwprintf(filter, 100, L"%ls (*.*)", TX(T_PC_ALL_FILES));
    if (len < 0 || len > 100) len = 0;
    filter[len] = 0;
    lstrcpynW(filter + len + 1, L"*.*", 5);
    filter[len + 5] = 0;
    filter[len + 6] = 0;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main_wnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = TX(T_B_FILE);
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                OFN_NOCHANGEDIR | OFN_ENABLESIZING;
    SetForegroundWindow(g_main_wnd);
    if (GetOpenFileNameW(&ofn)) {
        if (ofn.nFileOffset > 0 && buf[ofn.nFileOffset - 1] == 0) {   // several: the folder, then the names
            const WCHAR *name = buf + ofn.nFileOffset;
            int count = 0;
            for (; *name; name += wcslen(name) + 1) ++count;
            if (count > PC_FILES) {
                tray_balloon(TX(T_B_FILE), TX(T_PC_TOO_MANY));
            } else {
                for (name = buf + ofn.nFileOffset; *name; name += wcslen(name) + 1) collect(fl, buf, name);
                start_batch(fl);
            }
        } else {
            collect(fl, NULL, buf);
            start_batch(fl);
        }
    }
    free(buf);
    free(fl);
}

void parcel_pick(void)
{
    if (g_main_wnd) PostMessageW(g_main_wnd, WM_APP_PARCEL_DONE, PARCEL_OP_PICK, 0);
}

// A file of ours (a long clipboard text, a screenshot: aimon_handoff.c, aimon_snap.c) as a parcel to a phone of the account; the same
// path as a drop (the menu asks when there are several phones). The file stays: the caller deletes it when this returns FALSE.
BOOL parcel_send_path(const WCHAR *path, BOOL phone_only)
{
    FileList *fl;
    if (!g_inited || !path || !path[0]) return FALSE;
    if (!parcel_can_send()) { tray_balloon(TX(T_B_FILE), TX(T_PC_NOT_HERE)); return FALSE; }
    if (g_busy) { say(TX(T_PC_BUSY)); return FALSE; }
    fl = (FileList *)calloc(1, sizeof(FileList));
    if (!fl) return FALSE;
    collect(fl, NULL, path);
    fl->phone_only = phone_only;
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_PARCEL_DONE, PARCEL_OP_FILES, (LPARAM)fl)) { free(fl); return FALSE; }
    return TRUE;
}

// Files dropped on her. The paths are copied now; the work goes on from the main window's loop (the drag source waits for us).
BOOL parcel_drop(void *handle)
{
    HDROP drop = (HDROP)handle;
    UINT n = drop ? DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0) : 0, i;
    FileList *fl;

    if (n == 0) return FALSE;
    if (!parcel_can_send()) { tray_balloon(TX(T_B_FILE), TX(T_PC_NOT_HERE)); return FALSE; }
    if (n > PC_FILES) { tray_balloon(TX(T_B_FILE), TX(T_PC_TOO_MANY)); return FALSE; }
    fl = (FileList *)calloc(1, sizeof(FileList));
    if (!fl) return FALSE;
    for (i = 0; i < n; ++i) {
        WCHAR p[MAX_PATH];
        if (DragQueryFileW(drop, i, p, MAX_PATH)) collect(fl, NULL, p);
    }
    if (fl->n == 0 || !g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_PARCEL_DONE, PARCEL_OP_FILES, (LPARAM)fl)) { free(fl); return FALSE; }
    return TRUE;
}

// ---------------------------------------------------------------------------
// Receiving, worker

// A name the file system accepts: no separators or reserved characters, no device names, no trailing dots or spaces, at most 120
// characters with the extension kept (the server cleans it too; this is the second look).
static void clean_name(const char *utf8, WCHAR *out, int cch)
{
    WCHAR in[400], *p, *q;
    WCHAR ext[16] = L"";
    static const WCHAR *const reserved[] = {L"CON", L"PRN", L"AUX", L"NUL"};
    size_t n, i, elen = 0;
    BOOL bad = FALSE;

    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, in, 400) <= 0) in[0] = 0;
    in[399] = 0;
    for (p = q = in; *p; ++p) {   // the part after the last separator, nothing reserved
        if (*p == L'\\' || *p == L'/') { q = in; continue; }
        *q++ = (*p < 0x20 || wcschr(L"<>:\"|?*", *p)) ? L'_' : *p;
    }
    *q = 0;
    n = wcslen(in);
    while (n && (in[n - 1] == L'.' || in[n - 1] == L' ')) in[--n] = 0;
    for (p = in; *p == L' ' || *p == L'.'; ) ++p;
    if (p != in) MoveMemory(in, p, (wcslen(p) + 1) * sizeof(WCHAR));
    n = wcslen(in);
    if (n > 120) {   // keep the extension
        WCHAR *dot = wcsrchr(in, L'.');
        if (dot && dot > in && wcslen(dot) <= 12) { lstrcpynW(ext, dot, 16); elen = wcslen(ext); in[120 - elen] = 0; wcscpy(in + 120 - elen, ext); }
        else in[120] = 0;
    }
    {
        WCHAR stem[16];
        size_t k = 0;
        for (p = in; *p && *p != L'.' && k < 15; ++p) stem[k++] = *p;
        stem[k] = 0;
        while (k && stem[k - 1] == L' ') stem[--k] = 0;
        for (i = 0; i < 4; ++i) if (_wcsicmp(stem, reserved[i]) == 0) bad = TRUE;
        if (k == 4 && (_wcsnicmp(stem, L"COM", 3) == 0 || _wcsnicmp(stem, L"LPT", 3) == 0) && stem[3] >= L'1' && stem[3] <= L'9') bad = TRUE;
    }
    if (!in[0]) lstrcpynW(out, L"file", cch);
    else if (bad) _snwprintf(out, (size_t)cch, L"_%ls", in);
    else lstrcpynW(out, in, cch);
    out[cch - 1] = 0;
}

// <Downloads>\Aimon, created. Downloads is the known folder (loaded dynamically: Vista and later), else %USERPROFILE%\Downloads.
static BOOL receive_dir(WCHAR *out, int cch)
{
    typedef HRESULT (WINAPI *KnownFn)(const GUID *, DWORD, HANDLE, PWSTR *);
    static const GUID downloads = {0x374DE290, 0x123F, 0x4565, {0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B}};
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    KnownFn known = shell ? (KnownFn)(void *)GetProcAddress(shell, "SHGetKnownFolderPath") : NULL;
    PWSTR p = NULL;
    WCHAR dir[MAX_PATH];

    dir[0] = 0;
    if (known && SUCCEEDED(known(&downloads, 0, NULL, &p)) && p) {
        lstrcpynW(dir, p, MAX_PATH);
        CoTaskMemFree(p);
    } else {
        DWORD n = GetEnvironmentVariableW(L"USERPROFILE", dir, MAX_PATH - 12);
        if (n == 0 || n >= MAX_PATH - 12) return FALSE;
        wcscat(dir, L"\\Downloads");
    }
    if (wcslen(dir) + 8 >= (size_t)cch) return FALSE;
    CreateDirectoryW(dir, NULL);
    _snwprintf(out, (size_t)cch, L"%ls\\Aimon", dir);
    out[cch - 1] = 0;
    if (!CreateDirectoryW(out, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    return TRUE;
}

// The bytes of one parcel into `part`; the count must equal `size`. *gone: the VM has no such file any more.
static BOOL fetch(const char *url, ULONGLONG size, const WCHAR *part, BOOL *gone, char *why, int cch)
{
    Http h = {0};
    HANDLE f = INVALID_HANDLE_VALUE;
    BYTE *buf = (BYTE *)malloc(PC_CHUNK);
    ULONGLONG total = 0;
    BOOL ok = FALSE;
    DWORD status;

    if (!buf) { snprintf(why, cch, "out of memory"); return FALSE; }
    if (stopping()) { snprintf(why, cch, "stopping"); free(buf); return FALSE; }
    if (!http_open(&h, url, L"GET", why, cch)) goto done;
    if (!HttpSendRequestW(h.req, NULL, 0, NULL, 0)) { snprintf(why, cch, "send %lu", GetLastError()); goto done; }
    status = http_status(&h);
    if (status != 200) {
        char body[256];
        http_body(&h, body, sizeof(body));
        *gone = status == 404 && strstr(body, "no such parcel");   // web/parcel.py's own word: a route or a restart says 404 too
        snprintf(why, cch, "the VM answered %lu", status);
        goto done;
    }
    if (stopping()) { snprintf(why, cch, "stopping"); goto done; }
    f = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { snprintf(why, cch, "create %lu", GetLastError()); goto done; }
    for (;;) {
        DWORD got = 0, wrote = 0;
        if (stopping()) { snprintf(why, cch, "stopping"); goto done; }   // nothing is written after quit started
        if (!InternetReadFile(h.req, buf, PC_CHUNK, &got)) { snprintf(why, cch, "read %lu", GetLastError()); goto done; }
        if (got == 0) break;
        total += got;
        if (total > size) { snprintf(why, cch, "more bytes than announced"); goto done; }
        if (!WriteFile(f, buf, got, &wrote, NULL) || wrote != got) { snprintf(why, cch, "write %lu", GetLastError()); goto done; }
    }
    if (total != size) { snprintf(why, cch, "%lu bytes of %lu", (unsigned long)total, (unsigned long)size); goto done; }
    ok = TRUE;
done:
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    http_close(&h);
    free(buf);
    if (!ok) DeleteFileW(part);
    return ok;
}

// part -> <dir>\<name>, or "name (2).ext", ...: a rename that fails when the name exists, so nothing is ever overwritten.
static BOOL place(const WCHAR *dir, const WCHAR *part, const WCHAR *name, WCHAR *final_path, WCHAR *final_name)
{
    WCHAR stem[140], ext[16] = L"", cand[MAX_PATH];
    const WCHAR *dot = wcsrchr(name, L'.');
    int n;
    size_t room;

    if (dot && dot > name && wcslen(dot) <= 12) { lstrcpynW(ext, dot, 16); lstrcpynW(stem, name, (int)(dot - name) + 1); }
    else lstrcpynW(stem, name, 140);
    room = wcslen(dir) + 1 + wcslen(ext) + 8;   // "\" + " (999)" + extension
    if (room >= MAX_PATH - 8) return FALSE;
    if (wcslen(stem) > MAX_PATH - 1 - room) stem[MAX_PATH - 1 - room] = 0;
    for (n = 1; n < 1000; ++n) {
        if (n == 1) _snwprintf(cand, MAX_PATH, L"%ls\\%ls%ls", dir, stem, ext);
        else _snwprintf(cand, MAX_PATH, L"%ls\\%ls (%d)%ls", dir, stem, n, ext);
        cand[MAX_PATH - 1] = 0;
        if (stopping()) return FALSE;
        if (MoveFileExW(part, cand, 0)) {
            lstrcpynW(final_path, cand, MAX_PATH);
            lstrcpynW(final_name, base_name(cand), 130);
            return TRUE;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS) return FALSE;
    }
    return FALSE;
}

// The "downloaded from the internet" mark, so that Windows asks before anything of it is run.
static void mark_internet(const WCHAR *path)
{
    WCHAR stream[MAX_PATH + 24];
    HANDLE f;
    static const char zone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD wrote;
    _snwprintf(stream, MAX_PATH + 24, L"%ls:Zone.Identifier", path);
    stream[MAX_PATH + 23] = 0;
    f = CreateFileW(stream, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;   // not NTFS: no mark
    WriteFile(f, zone, (DWORD)sizeof(zone) - 1, &wrote, NULL);
    CloseHandle(f);
}

// The VM deletes the bytes when the receiver posts the download's ticket to /parcel/del/<id>. Best effort (a day deletes them anyway).
static void vm_delete(const char *get_url)
{
    char url[640], why[120], body[128];
    const char *at = strstr(get_url, "/parcel/get/");
    Http h = {0};
    if (!at || strlen(get_url) >= sizeof(url)) return;
    snprintf(url, sizeof(url), "%.*s/parcel/del/%s", (int)(at - get_url), get_url, at + 12);
    if (!http_open(&h, url, L"POST", why, sizeof(why))) return;
    if (HttpSendRequestW(h.req, L"Content-Length: 0\r\n", (DWORD)-1, NULL, 0)) {
        http_status(&h);
        http_body(&h, body, sizeof(body));
    }
    http_close(&h);
}

#define PC_SEEN 32
typedef struct { char ids[PC_SEEN][24]; int n; } Seen;   // worker thread only: the parcels saved here, kept in `<settings>.parcels`

static BOOL seen_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path(), *dot = wcsrchr(ini, L'.'), *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);
    if (!stem || stem + 9 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".parcels", 9);
    return TRUE;
}

static BOOL seen_has(const Seen *s, const char *id)
{
    int i;
    for (i = 0; i < s->n && i < PC_SEEN; ++i) if (strcmp(s->ids[i], id) == 0) return TRUE;
    return FALSE;
}

static void seen_put(Seen *s, const char *id)
{
    snprintf(s->ids[s->n % PC_SEEN], sizeof(s->ids[0]), "%.23s", id);
    ++s->n;
}

static void seen_load(Seen *s)
{
    WCHAR path[MAX_PATH];
    char text[PC_SEEN * 24 + 1], *p;
    DWORD got = 0;
    HANDLE f;
    if (!seen_path(path, MAX_PATH)) return;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, text, sizeof(text) - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    text[got] = 0;
    for (p = strtok(text, "\r\n"); p; p = strtok(NULL, "\r\n")) if (valid_id(p)) seen_put(s, p);
}

static void seen_add(Seen *s, const char *id)
{
    WCHAR path[MAX_PATH];
    HANDLE f;
    DWORD wrote;
    int i;
    seen_put(s, id);
    if (!seen_path(path, MAX_PATH)) return;
    f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    for (i = s->n > PC_SEEN ? s->n - PC_SEEN : 0; i < s->n; ++i) {   // oldest first
        char line[32];
        snprintf(line, sizeof(line), "%s\n", s->ids[i % PC_SEEN]);
        WriteFile(f, line, (DWORD)strlen(line), &wrote, NULL);
    }
    CloseHandle(f);
}

// Tells the server this PC has the file (arg: the id, quoted): 1 taken, 0 the server does not want it from here any more, -1 no answer.
static int parcel_got(const char *arg)
{
    char why[200], *v;
    const char *p;
    int tries, r = -1;
    for (tries = 0; tries < 3 && r < 0 && !stopping(); ++tries) {
        v = tailmon_call("parcelGot", arg, 2, why, sizeof(why));
        if (v) {
            p = tailmon_jfind(v, "got");
            r = p && strncmp(p, "true", 4) == 0;
            free(v);
        } else if (strstr(why, "not_found") || strstr(why, "invalid_argument")) {
            r = 0;
        }
    }
    return r;
}

static void worker_note(int tid, int n)
{
    FailMsg *m = (FailMsg *)calloc(1, sizeof(FailMsg));
    if (!m) return;
    m->tid = tid;
    m->n = n;
    post(PARCEL_OP_NOTE, m);
}

// One look at the inbox (fresh: the first of this run; *asked: the server answered; *told: the owner heard of a failure). TRUE when everything in it was taken (or nothing was there).
static struct { char ids[PC_GONE_MAX][24]; int n; } g_gone;   // worker: parcels the VM said it has not; said twice, each is dropped

static BOOL gone_has(const char *id)
{
    int i;
    for (i = 0; i < g_gone.n && i < PC_GONE_MAX; ++i) if (strcmp(g_gone.ids[i], id) == 0) return TRUE;
    return FALSE;
}

static void gone_add(const char *id)
{
    if (gone_has(id)) return;
    snprintf(g_gone.ids[g_gone.n % PC_GONE_MAX], sizeof(g_gone.ids[0]), "%.23s", id);
    ++g_gone.n;
}

static BOOL inbox_pass(Seen *seen, BOOL fresh, BOOL *asked, BOOL *told)
{
    char why[200], *v;
    const char *list, *p;
    RecvMsg *msg = (RecvMsg *)calloc(1, sizeof(RecvMsg));
    BOOL all = TRUE;
    WCHAR dir[MAX_PATH];

    if (!msg) return FALSE;
    v = tailmon_call("parcelInbox", fresh ? "{\"fresh\":1}" : "", 2, why, sizeof(why));
    if (!v) { free(msg); return FALSE; }
    *asked = TRUE;
    if (fresh) {
        int dropped = (int)tailmon_jnum(tailmon_jfind(v, "dropped"));
        if (dropped > 0) worker_note(T_PC_DROPPED, dropped);
    }
    list = tailmon_jfind(v, "list");
    list = ws(list);
    if (list && *list == '[') {
        for (p = ws(list + 1); p && *p == '{' && !stopping();) {
            const char *e = tailmon_jskip(p);
            char id[40], arg[64], name[300], from[96], url[640], *g;
            ULONGLONG size;
            WCHAR part[MAX_PATH], clean[130], final_path[MAX_PATH], final_name[130], idw[40];
            const char *b = tailmon_jfind(p, "bag");
            BOOL saved = FALSE, gone = FALSE, bag = b && *b == '1';
            int taken;

            if (!e) break;
            if (!jstring(p, "id", id, sizeof(id)) || !valid_id(id)) { p = ws(e); continue; }
            if (bag && !g_fetch_ok) { p = ws(e); continue; }   // she is not here wearing it yet: parcel_sync wakes this thread
            snprintf(arg, sizeof(arg), "\"%s\"", id);
            if (seen_has(seen, id)) {   // saved before, but the server has not heard
                if (parcel_got(arg) < 0) all = FALSE;
                p = ws(e);
                continue;
            }
            if (msg->n >= PC_RECV_MAX) break;
            if (!receive_dir(dir, MAX_PATH)) { all = FALSE; break; }
            g = tailmon_call("parcelGet", arg, 2, why, sizeof(why));
            if (!g) { if (!strstr(why, "not_found")) all = FALSE; p = ws(e); continue; }
            size = (ULONGLONG)tailmon_jnum(tailmon_jfind(g, "size"));
            if (!jstring(g, "url", url, sizeof(url))) url[0] = 0;
            if (!jstring(g, "name", name, sizeof(name))) snprintf(name, sizeof(name), "file");
            if (!jstring(g, "from", from, sizeof(from))) from[0] = 0;
            free(g);
            if (size == 0 || size > PC_MAX_BYTES || !url[0]) { all = FALSE; p = ws(e); continue; }
            MultiByteToWideChar(CP_UTF8, 0, id, -1, idw, 40);
            _snwprintf(part, MAX_PATH, L"%ls\\%ls.part", dir, idw);
            part[MAX_PATH - 1] = 0;
            if (fetch(url, size, part, &gone, why, sizeof(why))) {
                clean_name(name, clean, 130);
                saved = place(dir, part, clean, final_path, final_name);
                if (!saved) DeleteFileW(part);
            }
            if (!saved && gone) {   // not on the VM any more: out of the list, or the bag would never come off
                if (!gone_has(id)) { gone_add(id); all = FALSE; }
                else if (parcel_got(arg) < 0) all = FALSE;
                else if (bag) worker_note(T_PC_GONE, 0);
                p = ws(e);
                continue;
            }
            if (!saved) {
                if (!stopping()) all = FALSE;
                if (!stopping() && bag && !*told) { *told = TRUE; worker_note(T_PC_GET_FAIL, 0); }
                p = ws(e);
                continue;
            }
            seen_add(seen, id);   // on disk first: a quit between here and the server's word never saves it again
            mark_internet(final_path);
            msg->bag |= bag;
            taken = parcel_got(arg);
            if (taken > 0) vm_delete(url);   // only now: until the server agrees, another device may still be sent for it
            else if (taken < 0) all = FALSE;
            lstrcpynW(msg->it[msg->n].path, final_path, MAX_PATH);
            lstrcpynW(msg->it[msg->n].name, final_name, 130);
            snprintf(msg->it[msg->n].from, sizeof(msg->it[0].from), "%s", from);
            ++msg->n;
            p = ws(e);
        }
    }
    free(v);
    if (msg->n > 0) post(PARCEL_OP_RECEIVED, msg);
    else free(msg);
    return all;
}

static DWORD WINAPI inbox_worker(LPVOID param)
{
    Seen *seen = (Seen *)calloc(1, sizeof(Seen));
    DWORD due = 0;
    BOOL started = FALSE, first = TRUE, told = FALSE;
    int fails = 0;
    (void)param;
    if (!seen) return 0;
    seen_load(seen);
    while (!stopping()) {
        DWORD now;
        BOOL wake;
        WaitForSingleObject(g_inbox_ev, 3000);
        if (stopping()) break;
        if (!tailmon_shared_active()) { started = FALSE; continue; }
        now = GetTickCount();
        wake = InterlockedExchange(&g_inbox_wake, 0) != 0;
        if (!started) { started = TRUE; wake = TRUE; }   // once after the start or the sign-in
        if (!wake && (long)(now - due) < 0) continue;
        {
            static const DWORD retry[] = {5000, 15000, 30000, 60000};
            BOOL asked = FALSE, ok;
            InterlockedExchange(&g_receiving, 1);
            ok = inbox_pass(seen, first && !g_sent_any, &asked, &told);
            InterlockedExchange(&g_receiving, 0);
            if (asked) first = FALSE;
            due = GetTickCount() + (ok ? PC_INBOX_BEAT : fails < 4 ? retry[fails] : PC_INBOX_RETRY);
            if (ok) told = FALSE;
            fails = ok ? 0 : fails + 1;
        }
    }
    free(seen);
    return 0;
}

void parcel_inbox_wake(void)
{
    InterlockedExchange(&g_inbox_wake, 1);
    if (g_inbox_ev) SetEvent(g_inbox_ev);
}

// ---------------------------------------------------------------------------
// Receiving, UI thread

void parcel_open_folder(void)
{
    WCHAR args[MAX_PATH + 16];
    if (!g_last_path[0]) return;
    if (GetFileAttributesW(g_last_path) != INVALID_FILE_ATTRIBUTES) {
        _snwprintf(args, MAX_PATH + 16, L"/select,\"%ls\"", g_last_path);
    } else {   // moved or deleted since: its folder
        WCHAR dir[MAX_PATH];
        WCHAR *slash;
        lstrcpynW(dir, g_last_path, MAX_PATH);
        slash = wcsrchr(dir, L'\\');
        if (slash) *slash = 0;
        _snwprintf(args, MAX_PATH + 16, L"\"%ls\"", dir);
    }
    args[MAX_PATH + 15] = 0;
    ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);   // Explorer only shows it; nothing opens the file
}

static void show_card(void)
{
    SecretaryCard c;
    ZeroMemory(&c, sizeof(c));
    c.kind = SECRETARY_CARD_FILE;
    lstrcpynW(c.when, TX(T_PC_ARRIVED), 24);
    lstrcpynW(c.title, g_card.title, 128);
    lstrcpynW(c.sub, g_card.sub, 64);
    lstrcpynW(c.button, TX(T_PC_SHOW), 16);
    secretary_card_show(&c);
    g_card.on = FALSE;
    timer_sync();
}

// The bag its file came in is still on her: the card waits for it to come off (not for ever: another file may be slow).
static BOOL bag_shown(void)
{
    return g_card.bag && (g_wear || g_end) && GetTickCount() - g_card.since < PC_CARD_WAIT_MS / 2;
}

static void on_received(const RecvMsg *m)
{
    WCHAR title[128], sub[64], from[64];

    if (m->n <= 0) return;
    if (m->n == 1 && handoff_parcel_received(m->it[0].path, m->it[0].name)) return;   // a clipboard text or image from the phone: into the clipboard
    lstrcpynW(g_last_path, m->it[m->n - 1].path, MAX_PATH);
    if (m->n == 1) {
        lstrcpynW(title, m->it[0].name, 128);
        if (wcslen(m->it[0].name) > 44) { title[43] = 0x2026; title[44] = 0; }
    } else {
        _snwprintf(title, 128, TX(T_PC_MANY), m->n);
        title[127] = 0;
    }
    sub[0] = 0;
    if (m->it[0].from[0] && MultiByteToWideChar(CP_UTF8, 0, m->it[0].from, -1, from, 64) > 0) {
        from[63] = 0;
        _snwprintf(sub, 64, TX(T_PC_FROM), from);
        sub[63] = 0;
    }
    if (g_card.on && m->n == 1) {   // a card still waiting and one more file: one card for all
        int total = g_card.n + 1;
        _snwprintf(g_card.title, 128, TX(T_PC_MANY), total);
        g_card.title[127] = 0;
        g_card.n = total;
        return;
    }
    if (tailmon_presence_holds() && !secretary_presence_offscreen()) {
        lstrcpynW(g_card.title, title, 128);
        lstrcpynW(g_card.sub, sub, 64);
        g_card.n = m->n;
        g_card.bag = m->bag;
        g_card.on = TRUE;
        g_card.since = GetTickCount();
        if (!bag_shown() && !secretary_note_shown() && !secretary_bubble_open()) show_card();
        else timer_sync();
    } else {
        tray_balloon_folder(TX(T_PC_ARRIVED), title);   // a click on it shows the file
    }
}

// She arrived here with a file sent to this PC alone (tailmon_presence.c apply_doc): the bag comes off, and the file is fetched now.
void parcel_arrival(const char *id)
{
    int i;
    if (!g_inited || !id || !id[0]) return;
    for (i = 0; i < 8; ++i) if (strcmp(g_arr[i], id) == 0) return;
    snprintf(g_arr[g_arr_n % 8], sizeof(g_arr[0]), "%s", id);
    ++g_arr_n;
    if (!g_wear) {
        secretary_parcel(2);
        g_end = 1;
        g_end_at = GetTickCount() + PC_END_MS;
        timer_sync();
    }
    parcel_inbox_wake();
}

void parcel_on_timer(void)
{
    DWORD now = GetTickCount();
    if (!g_inited) return;
    if (g_end && (secretary_parcel_state() != 1 || (long)(now - g_end_at) >= 0)) {   // the bag is off (or there is no bag to draw)
        secretary_parcel(0);
        g_end = 0;
    }
    if (g_moved_at && (long)(now - g_moved_at) >= 0) g_moved_at = 0;   // handed over, yet still here: the bag comes off
    if (g_linger && (long)(now - g_linger) >= 0) g_linger = 0;
    parcel_sync();
    if (g_card.on) {
        if (!tailmon_presence_holds() || secretary_presence_offscreen() || (long)(now - g_card.since) >= PC_CARD_WAIT_MS) {
            g_card.on = FALSE;   // she is away or the card slot never came free: a balloon instead
            tray_balloon_folder(TX(T_PC_ARRIVED), g_card.title);
        } else if (!bag_shown() && !secretary_note_shown() && !secretary_bubble_open()) {
            show_card();
        }
    }
    timer_sync();
}

void parcel_on_done(WPARAM op, LPARAM lp)
{
    void *p = (void *)lp;
    if (!g_inited) { free(p); return; }
    switch (op) {
    case PARCEL_OP_PICK:
        do_pick();
        break;
    case PARCEL_OP_FILES:
        if (p) start_batch((FileList *)p);
        break;
    case PARCEL_OP_DEVICES:
        if (p) on_devices((DevResult *)p);
        break;
    case PARCEL_OP_READY:
        if (p) on_ready((ReadyMsg *)p);
        break;
    case PARCEL_OP_FAIL:
        if (p) {
            FailMsg *m = (FailMsg *)p;
            batch_end();
            if (m->tid) say(TX((TextId)m->tid));
            else if (m->text[0]) say_utf8(m->text);
            else say(TX(T_PC_UP_FAIL));
        }
        break;
    case PARCEL_OP_RECEIVED:
        if (p) on_received((RecvMsg *)p);
        break;
    case PARCEL_OP_BAGGED:
        on_bagged();
        break;
    case PARCEL_OP_UNBAGGED:
        if (p) {
            FailMsg *m = (FailMsg *)p;
            if (m->tid) say(TX((TextId)m->tid));
            else if (m->text[0]) say_utf8(m->text);
            else { g_bag_n = 0; parcel_sync(); say(TX(T_PC_UNBAGGED)); }
            tailmon_presence_refresh();
        }
        break;
    case PARCEL_OP_NOTE:
        if (p) {
            FailMsg *m = (FailMsg *)p;
            WCHAR text[200];
            _snwprintf(text, 200, TX((TextId)m->tid), m->n);   // a text without a number ignores it
            text[199] = 0;
            say(text);
        }
        break;
    default:
        break;
    }
    free(p);
}

// ---------------------------------------------------------------------------
// Start and stop (tailmon_presence_start / tailmon_presence_stop)

void parcel_start(void)
{
    if (g_inited) return;
    InitializeCriticalSection(&g_cs);
    g_stop = FALSE;
    g_stopping = 0;
    ZeroMemory(g_h, sizeof(g_h));
    g_busy = g_sending = g_wear = FALSE;
    g_bag_n = 0;
    g_linger = 0;
    g_fetch_ok = g_unbag = 0;
    g_end = 0;
    g_moved_at = 0;
    g_card.on = FALSE;
    g_arr_n = 0;
    ZeroMemory(g_arr, sizeof(g_arr));
    ZeroMemory(&g_gone, sizeof(g_gone));
    g_inbox_wake = 0;
    g_inbox_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_inited = TRUE;
    if (g_inbox_ev) g_inbox_thread = CreateThread(NULL, 0, inbox_worker, NULL, 0, NULL);
}

// The handles close on a thread of their own, as tailmon_presence_stop's: InternetCloseHandle may wait for a call
// still running on one, and the UI thread must not.
static DWORD WINAPI parcel_close_thread(LPVOID arg)
{
    HINTERNET *list = (HINTERNET *)arg;
    int i;
    for (i = 0; i < PC_HANDLES && list[i]; ++i) InternetCloseHandle(list[i]);   // the workers' calls end here
    free(list);
    return 0;
}

void parcel_stop_begin(void)
{
    int i, n = 0;
    HINTERNET *list;
    HANDLE closer = NULL;
    if (!g_inited) return;
    InterlockedExchange(&g_stopping, 1);
    if (g_inbox_ev) SetEvent(g_inbox_ev);
    list = (HINTERNET *)calloc(PC_HANDLES + 1, sizeof(HINTERNET));
    EnterCriticalSection(&g_cs);
    g_stop = TRUE;
    for (i = 0; i < PC_HANDLES; ++i)
        if (g_h[i]) {
            if (list) list[n++] = g_h[i];
            else InternetCloseHandle(g_h[i]);
            g_h[i] = NULL;
        }
    LeaveCriticalSection(&g_cs);
    if (!list) return;
    if (n) closer = CreateThread(NULL, 0, parcel_close_thread, list, 0, NULL);
    if (closer) { CloseHandle(closer); return; }
    for (i = 0; i < n; ++i) InternetCloseHandle(list[i]);
    free(list);
}

int parcel_stop(DWORD until)
{
    HANDLE *threads[3];
    static const WCHAR *const names[3] = { L"inbox", L"devices", L"upload" };
    int stuck;
    if (!g_inited) return 0;
    parcel_stop_begin();
    threads[0] = &g_inbox_thread;
    threads[1] = &g_who_thread;
    threads[2] = &g_send_thread;
    stuck = join_threads(threads, names, 3, until, L"parcel");
    if (!stuck && g_inbox_ev) { CloseHandle(g_inbox_ev); g_inbox_ev = NULL; }
    if (g_wear || g_end) secretary_parcel(0);
    g_sending = g_wear = FALSE;
    g_bag_n = 0;
    g_linger = 0;
    g_end = 0;
    g_moved_at = 0;
    g_card.on = FALSE;
    g_busy = FALSE;
    if (g_main_wnd) KillTimer(g_main_wnd, PARCEL_TIMER);
    if (!stuck) DeleteCriticalSection(&g_cs);
    g_inited = FALSE;
    return stuck;
}
