// aimon_notes.c - 메모 and 바로가기 추천 on the PC (docs/SERVER.md "메모"; README "메모", "바로가기 추천").
//
//  메모. The bubble's 메모 opens a small window (the note, and optionally its time: "15:30" or "30분 뒤"); the note goes to the
//  account's `notes` document through the server's noteAdd with a request id (kept by the job until the server answers, so a retry
//  is never a second note). A worker reads the notes (while she is on this PC, once a minute and whenever the long poll hears
//  of a change) and, when a note's time has come, the UI thread shows a card beside her in the 일정 알림 card's place with 완료
//  and 닫기. The device that shows the card tells the server (noteSet seen), so the phone does not show it again. The time is the
//  server's clock (every answer carries `now`), not this PC's.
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
#include "aimon_text.h"
#include "aimon_notes_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define NT_MAX        50
#define NT_JOBS       12
#define NT_POLL_MS    60000
#define NT_RETRY_MS   15000
#define NT_TRIES      20
#define NT_LATE_MS    (12LL * 3600 * 1000)   // a note later than this when it is first seen is not announced (it was missed)
#define NT_SHOWN      24
#define NT_SLOT       4                       // tailmon_presence.c TP_PARCEL_SLOTS (3 is aimon_handoff.c's)
#define NT_TEXT       200
#define NT_WIN_CLASS  L"AimonNoteWindow"

typedef struct { char id[16]; WCHAR text[NT_TEXT + 1]; long long due; BOOL done, seen; } Note;
enum { JOB_ADD = 1, JOB_DONE, JOB_SEEN };
typedef struct { int op; char req[48]; char id[16]; char text[640]; long long due; int tries; } Job;

static CRITICAL_SECTION g_cs;
static HANDLE g_ev, g_thread;
static volatile LONG g_stop, g_wake, g_want, g_fail, g_inited;
static Job g_jobs[NT_JOBS];
static int g_njobs;
static Note g_notes[NT_MAX];
static int g_nnotes;
static BOOL g_loaded;
static long long g_off;                       // the server's clock minus this PC's (ms), from the last answer
static DWORD g_req_n;

// UI thread
static char g_shown[NT_SHOWN][16];
static int g_shown_n;
static char g_card_id[16];                    // the note the card on screen is for
static HWND g_win, g_ed_text, g_ed_time, g_st_err;
static WNDPROC g_edit_proc;
static HFONT g_font;
static BOOL g_class_ok;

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

static void queue_job(int op, const char *id, const char *text, long long due)
{
    Job j;
    ZeroMemory(&j, sizeof(j));
    j.op = op;
    make_req(j.req, sizeof(j.req));
    if (id) snprintf(j.id, sizeof(j.id), "%s", id);
    if (text) snprintf(j.text, sizeof(j.text), "%s", text);
    j.due = due;
    EnterCriticalSection(&g_cs);
    if (g_njobs < NT_JOBS) g_jobs[g_njobs++] = j;
    LeaveCriticalSection(&g_cs);
    if (g_ev) SetEvent(g_ev);
}

static const char *skip_ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

// The notes view (an answer's `v`, as noteAdd / noteSet / notes give it) -> the cache and the server's clock.
static BOOL read_view(const char *v)
{
    const char *items = tailmon_jfind(v, "items"), *p;
    long long now = tailmon_jnum(tailmon_jfind(v, "now"));
    Note *fresh;
    int n = 0;

    if (!items || *items != '[') return FALSE;
    fresh = (Note *)calloc(NT_MAX, sizeof(Note));
    if (!fresh) return FALSE;
    for (p = skip_ws(items + 1); p && *p == '{' && n < NT_MAX; p = skip_ws(p)) {
        const char *next = tailmon_jskip(p), *f;
        AimonBuf b = {0};
        char text[640];
        if (!next) break;
        f = tailmon_jfind(p, "id");
        b.failed = FALSE;
        if (f && tailmon_jstr(f, &b) && b.p && strlen(b.p) < sizeof(fresh[n].id)) snprintf(fresh[n].id, sizeof(fresh[n].id), "%s", b.p);
        free(b.p);
        b.p = NULL; b.len = b.cap = 0;
        f = tailmon_jfind(p, "text");
        text[0] = 0;
        if (f && tailmon_jstr(f, &b) && b.p) snprintf(text, sizeof(text), "%s", b.p);
        free(b.p);
        if (MultiByteToWideChar(CP_UTF8, 0, text, -1, fresh[n].text, NT_TEXT + 1) <= 0) fresh[n].text[0] = 0;
        fresh[n].text[NT_TEXT] = 0;
        fresh[n].due = tailmon_jnum(tailmon_jfind(p, "due"));
        f = tailmon_jfind(p, "done");
        fresh[n].done = f && tailmon_jnum(f) > 0;
        f = tailmon_jfind(p, "seen");
        fresh[n].seen = f && tailmon_jnum(f) > 0;
        if (fresh[n].id[0]) ++n;
        p = skip_ws(next);
        if (p && *p == ',') p = skip_ws(p + 1);
    }
    EnterCriticalSection(&g_cs);
    memcpy(g_notes, fresh, sizeof(g_notes));
    g_nnotes = n;
    g_loaded = TRUE;
    if (now > 0) g_off = now - local_utc_ms();
    LeaveCriticalSection(&g_cs);
    free(fresh);
    return TRUE;
}

// ---------------------------------------------------------------------------
// The worker

static BOOL do_job(const Job *j)
{
    AimonBuf args = {0};
    char why[200], *v = NULL;
    const char *fn = j->op == JOB_ADD ? "noteAdd" : "noteSet";
    BOOL ok;

    aimon_buf_json(&args, j->req);
    aimon_buf_str(&args, ",");
    if (j->op == JOB_ADD) {
        aimon_buf_json(&args, j->text);
        aimon_buf_str(&args, ",");
        put_ll(&args, j->due);
    } else {
        aimon_buf_json(&args, j->id);
        aimon_buf_str(&args, j->op == JOB_DONE ? ",{\"done\":1}" : ",{\"seen\":1}");
    }
    v = args.failed ? NULL : tailmon_call(fn, args.p, NT_SLOT, why, sizeof(why));
    free(args.p);
    ok = v != NULL;
    if (ok) read_view(v);
    else if (strstr(why, "invalid_argument") || strstr(why, "not_found")) ok = TRUE;   // refused for good (a note gone meanwhile): never retried
    free(v);
    return ok;
}

static BOOL do_poll(void)
{
    char why[200], *v = tailmon_call("notes", "", NT_SLOT, why, sizeof(why));
    BOOL ok = v && read_view(v);
    free(v);
    return ok;
}

static DWORD WINAPI notes_worker(LPVOID param)
{
    DWORD poll_at = 0, retry_at = 0;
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
        if (have) {
            BOOL ok = do_job(&job);
            EnterCriticalSection(&g_cs);
            if (ok || ++g_jobs[0].tries >= NT_TRIES) {
                if (!ok) InterlockedExchange(&g_fail, 1);
                memmove(g_jobs, g_jobs + 1, sizeof(g_jobs[0]) * (size_t)(g_njobs - 1));
                --g_njobs;
            } else {
                retry_at = GetTickCount() + NT_RETRY_MS;   // the same request id goes again
            }
            LeaveCriticalSection(&g_cs);
            if (g_njobs && ok) SetEvent(g_ev);
            continue;
        }
        if (g_want && ((long)(now - poll_at) >= 0 || InterlockedExchange(&g_wake, 0) || !polled)) {
            polled = do_poll();
            poll_at = GetTickCount() + (polled ? NT_POLL_MS : NT_RETRY_MS);
        }
    }
    return 0;
}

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
    g_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_inited = TRUE;
    if (g_ev) g_thread = CreateThread(NULL, 0, notes_worker, NULL, 0, NULL);
}

void notes_stop(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_stop, 1);
    if (g_ev) SetEvent(g_ev);
    if (g_thread) { WaitForSingleObject(g_thread, 3000); CloseHandle(g_thread); g_thread = NULL; }
    if (g_win) { DestroyWindow(g_win); g_win = NULL; }
    if (g_ev) { CloseHandle(g_ev); g_ev = NULL; }
    DeleteCriticalSection(&g_cs);
    g_inited = FALSE;
}

void notes_wake(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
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
    if (!holder || secretary_note_shown() || secretary_bubble_open() || g_win) return;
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
    if (!holder || secretary_note_shown() || secretary_bubble_open() || g_win || free_slot() < 0) return;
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
    if ((g_want != 0) != holder) {
        InterlockedExchange(&g_want, holder ? 1 : 0);
        if (holder && g_ev) SetEvent(g_ev);   // read the notes as soon as she is here
    }
    if (InterlockedExchange(&g_fail, 0)) tray_balloon(TX(T_NOTE_TITLE), TX(T_NOTE_FAIL));
    note_card(holder);
    if (!g_cfg.module_tips) { if (g_tip_app >= 0 && !secretary_note_shown()) g_tip_app = -1; return; }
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
// The 메모 window: the note and its time

BOOL notes_can_open(void) { return g_inited && aimon_signed_in(); }

static void win_close(void)
{
    if (g_win) DestroyWindow(g_win);
}

static void win_submit(void)
{
    WCHAR text[NT_TEXT + 8], when[40];
    char utf8[640];
    int kind = NC_TIME_NONE, val = 0;
    long long due = 0;
    SYSTEMTIME local;
    size_t len;

    GetWindowTextW(g_ed_text, text, NT_TEXT + 1);
    GetWindowTextW(g_ed_time, when, 40);
    for (len = wcslen(text); len && (text[len - 1] == L' ' || text[len - 1] == L'\t'); ) text[--len] = 0;
    for (len = 0; text[len] == L' ' || text[len] == L'\t'; ++len) {}
    if (len) memmove(text, text + len, (wcslen(text + len) + 1) * sizeof(WCHAR));
    if (!text[0]) { SetFocus(g_ed_text); return; }
    if (!nc_parse_time(when, &kind, &val)) {
        SetWindowTextW(g_st_err, TX(T_NOTE_BAD_TIME));
        SetFocus(g_ed_time);
        return;
    }
    GetLocalTime(&local);
    due = nc_due(kind, val, local_utc_ms(), (int)local.wHour * 60 + (int)local.wMinute);
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8), NULL, NULL) <= 0) return;
    queue_job(JOB_ADD, NULL, utf8, due);
    win_close();
    tray_balloon(TX(T_NOTE_TITLE), TX(T_NOTE_ADDED));
}

static LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { win_submit(); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { win_close(); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_TAB) { SetFocus(wnd == g_ed_text ? g_ed_time : g_ed_text); return 0; }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;   // no beep
    return CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
}

static LRESULT CALLBACK win_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) { win_submit(); return 0; }
        if (LOWORD(wp) == IDCANCEL) { win_close(); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(wnd);
        return 0;
    case WM_DESTROY:
        if (wnd == g_win) { g_win = g_ed_text = g_ed_time = g_st_err = NULL; }
        if (g_font) { DeleteObject(g_font); g_font = NULL; }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static int scale(int v, UINT dpi) { return MulDiv(v, (int)dpi, 96); }

void notes_open(void)
{
    UINT dpi = 96;
    HDC dc;
    NONCLIENTMETRICSW ncm;
    RECT rc, work;
    int w, h, x, y;
    HWND ok, cancel, label1, label2;

    if (!g_inited || !aimon_signed_in()) return;
    if (g_win) { SetForegroundWindow(g_win); SetFocus(g_ed_text); return; }
    if (!g_class_ok) {
        WNDCLASSW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = win_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = NT_WIN_CLASS;
        if (!RegisterClassW(&wc)) return;
        g_class_ok = TRUE;
    }
    dc = GetDC(NULL);
    if (dc) { dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc); }
    if (!dpi) dpi = 96;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    g_font = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) ? CreateFontIndirectW(&ncm.lfMessageFont) : NULL;
    rc.left = 0; rc.top = 0; rc.right = scale(360, dpi); rc.bottom = scale(186, dpi);
    AdjustWindowRectEx(&rc, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    x = work.left + (work.right - work.left - w) / 2;
    y = work.top + (work.bottom - work.top - h) / 3;
    g_win = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, NT_WIN_CLASS, TX(T_NOTE_TITLE), WS_POPUP | WS_CAPTION | WS_SYSMENU,
                            x, y, w, h, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_win) return;
#define CHILD(var, cls, text, style, cx, cy, cw, ch, id) \
    var = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | (style), scale(cx, dpi), scale(cy, dpi), scale(cw, dpi), scale(ch, dpi), g_win, (HMENU)(UINT_PTR)(id), GetModuleHandleW(NULL), NULL)
    CHILD(label1, L"STATIC", TX(T_NOTE_TEXT_LABEL), 0, 12, 10, 336, 18, 0);
    CHILD(g_ed_text, L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 12, 30, 336, 24, 101);
    CHILD(label2, L"STATIC", TX(T_NOTE_TIME_LABEL), 0, 12, 64, 336, 18, 0);
    CHILD(g_ed_time, L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 12, 84, 336, 24, 102);
    CHILD(g_st_err, L"STATIC", L"", 0, 12, 112, 336, 18, 103);
    CHILD(ok, L"BUTTON", TX(T_NOTE_ADD), WS_TABSTOP | BS_DEFPUSHBUTTON, 168, 142, 84, 28, IDOK);
    CHILD(cancel, L"BUTTON", TX(T_CLOSE), WS_TABSTOP | BS_PUSHBUTTON, 262, 142, 84, 28, IDCANCEL);
#undef CHILD
    if (g_font) {
        HWND all[] = {label1, g_ed_text, label2, g_ed_time, g_st_err, ok, cancel};
        int i;
        for (i = 0; i < (int)(sizeof(all) / sizeof(all[0])); ++i) SendMessageW(all[i], WM_SETFONT, (WPARAM)g_font, TRUE);
    }
    SendMessageW(g_ed_text, EM_LIMITTEXT, NT_TEXT, 0);
    SendMessageW(g_ed_time, EM_LIMITTEXT, 24, 0);
    g_edit_proc = (WNDPROC)SetWindowLongPtrW(g_ed_text, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    SetWindowLongPtrW(g_ed_time, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    ShowWindow(g_win, SW_SHOW);
    SetForegroundWindow(g_win);
    SetFocus(g_ed_text);
}
