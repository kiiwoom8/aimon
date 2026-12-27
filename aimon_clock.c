// aimon_clock.c - the bubble's 알람 on the PC: one native window with the account's alarms and timers (docs/SERVER.md "알람"),
// edited in place and never through 아이몬 메뉴. The phone's ClockSheet is its model. Tabs 타이머, 스톱워치 and 세계 시계 come
// as their own commits; this file holds the window, the queue of changes and the 알람 tab.
//
//  Add: the 알람 추가 button opens a draft at the top of the list (hour and minute with arrows or the wheel, the seven days);
//  저장 or Enter makes it (alarmAdd {alarm}), 취소 or Esc drops it. Nothing is typed. The timer tab takes a number or words.
//  Edit: a click on a row opens it; a click on its time or name types over it; days, 강한 알람, 미리 알림 and 다시 알림 are chips
//  that change by a click; the switch turns it on or off; 삭제 hides the row for five seconds (되돌리기) and then deletes it.
//  Every change is a job with a request id, shown at once from the queue; the server's answer (the whole view) replaces the
//  list, a refusal or a given-up retry takes the change back and says why. Ring logic is aimon_alarm.c's and stays there; a
//  change here only tells it (alarm_wake) to read the list again.
//
// Threads: the UI thread owns the window and every decision; one worker (started with the first opening) does the calls
// (tailmon_call slot 7, which the quit aborts) while the window is open or a change waits.
#include "common.h"
#include "aimon_theme.h"
#include "aimon_text.h"

#include <commdlg.h>
#include <objbase.h> // COM property types for the MinGW-w64 GDI+ headers
#include <gdiplus.h>
#include "aimon_draw.h"
#include "aimon_empty.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CL_MAX        30                      // as ALARMS_.MAX in server/Alarms.js
#define CL_JOBS       24
#define CL_SLOT       7                       // tailmon_presence.c TP_PARCEL_SLOTS (5 is aimon_alarm.c's, 6 aimon_cal.c's)
#define CL_POLL_MS    15000                   // while the window is open (the long poll's wake comes as clock_wake)
#define CL_GIVEUP_MS  60000                   // a change the connection did not take in this long is taken back
#define CL_UNDO_MS    5000
#define CL_LABEL      60
#define CL_SKIPS      16                      // as the server keeps at most
#define CL_PAUSE_DAYS 92                      // the furthest day a pause or all-off may end (server/Alarms.js)
#define CL_CLASS      L"AimonClockWindow"
#define WM_CL_VIEW    (WM_APP + 1)            // the worker to the window: a new list (or a failed first read)
#define WM_CL_FAIL    (WM_APP + 2)            // the worker to the window: a change was refused or given up
#define WM_CL_WF      (WM_APP + 3)            // the peak worker to the window: a waveform is ready
#define CL_TM_UNDO    1
#define CL_TM_TICK    2                       // once a second while a timer counts down
#define CL_TM_FRAME   3                       // 30 ms while the stopwatch shows a running time
#define CL_TM_NOTE    6                       // the "rings in ..." line goes away
#define CL_TM_FLASH   7                       // and the saved row's mark

typedef struct {
    char id[16], dev[8], t[8];
    WCHAR label[CL_LABEL + 1];
    BOOL timer;
    int pending;   // 0 as the server has it, PEND_SET a change is on its way, PEND_NEW a row the server has not answered yet (nothing to edit)
    int on, days, rise, hol, snz, hard, pre;
    int guard, chk;                        // 잠결 끄기 방지 (an alarm only), and the awake check it waits for (1..3, 0 = none)
    BOOL has_tone;                         // its own music (F4)
    AlarmTone tone;
    double mins;                           // a timer's length (may be a fraction: 1.5 is 90 s)
    long long at, live;
    long long skip;                        // a repeating alarm: the first ring left out (the server sends it only while it is ahead), 0 = none
    long long skips[CL_SKIPS];             // every ring left out ahead, earliest first
    int nskips;
    long long pause;                       // off until then (0 = not paused)
    long long fires[3];                    // the server's next rings after all-off, pause and skips, earliest first (0 = no more)
    long long base[3];                     // while paused or all off: the rings it would have without them
    long long snooze;                      // a waiting 다시 알림 (0 = none)
} ClItem;
enum { PEND_SET = 1, PEND_NEW = 2 };
enum { CJ_ADD = 1, CJ_SET, CJ_DEL, CJ_SW, CJ_CITIES, CJ_STOP };   // CJ_SW: a press of the stopwatch (`mask` = SWA_*, `p.at` = the server's clock when it was pressed); CJ_STOP: no more 다시 알림 (`skip_at` = its time)
// The account's stopwatch (`clock` / `clockSet`, the same on the PC, the phone and the web page): a state, not a count. elapsed = acc + (on ? now - start : 0).
#define CL_LAPS 99
typedef struct { int on; long long start, acc; long long laps[CL_LAPS]; int nlaps; } ClSw;   // a lap is the elapsed time at its press
enum { SWA_START = 1, SWA_STOP, SWA_LAP, SWA_RESET };
enum { PM_ON = 1, PM_T = 2, PM_DAYS = 4, PM_LABEL = 8, PM_HARD = 16, PM_PRE = 32, PM_SNZ = 64, PM_TONE = 128, PM_UNSKIP = 256,
       PM_SKIP = 512, PM_PAUSE = 1024, PM_HOL = 2048, PM_GUARD = 4096 };
// PM_TONE: `p.has_tone` / `p.tone` is the whole new value (not has_tone = the default sound). PM_SKIP: leave out the ring at `skip_at`;
// PM_UNSKIP: take back the one at `skip_at` (0 = every one ahead). PM_PAUSE: `pause_to` = the first day it rings again, "" = ring again now.
#define PM_QUIET (PM_ON | PM_SKIP | PM_UNSKIP | PM_PAUSE)   // these carry the press time `w`: a press older than what it would undo is refused as stale
enum { ED_TS = 1000, ED_TE };               // g_ed_what: the tone's start / end typed over its chip
// ADD: `text` = words for the server to read; the id of a row not yet answered is its request id's. SET: the fields of `p` named in `mask`.
#define CL_CITIES 20   // as the server: up to 20 distinct IANA zones, in the user's order
typedef char ClZone[40];
// CITIES: the whole list as it will be (`zones`, `nzones`): the last one queued is what shows
typedef struct { int op, mask; char req[48], id[16]; WCHAR text[200], file[MAX_PATH]; ClItem p; long long made; ClZone zones[CL_CITIES]; int nzones;
                 long long w, skip_at; char pause_to[12]; BOOL copy; } ClJob;   // `w`: the server's clock at the press; `copy`: add every setting of `p`
typedef struct { char req[48]; WCHAR words[200], text[200]; int op, mask; BOOL stale; } ClFail;

static CRITICAL_SECTION g_cs;
static HANDLE g_ev, g_thread;
static volatile LONG g_stop, g_wake, g_inited, g_open, g_loaded;
static HWND volatile g_post_wnd;
static ClItem g_view[CL_MAX];                 // the server's list, under g_cs
static int g_nview;
static ClJob g_jobs[CL_JOBS];
static int g_njobs;
static ClFail g_fails[8];
static int g_nfails;
static char g_tz[64];
static ClSw g_sw;                             // the account's stopwatch as the server last said, under g_cs
static long long g_swrev;                     // its revision (`swrev`): a write names the one it builds on (`baseSwRev`)
static volatile LONG g_clock_loaded;
static volatile LONG g_gen;                   // bumped when the account changes: an answer or a job of an earlier one is dropped
static LONG g_wgen;                           // g_gen as the worker's current request began (worker thread only)
static ClZone g_cities[CL_CITIES];            // the account's cities as the server last said, under g_cs
static int g_ncities;
static char *(*g_call)(const char *, const char *, int, char *, int) = tailmon_call;   // tools/clock_preview.c puts a fake server here
static long long g_off;                       // the server's clock minus this PC's, ms (from the view's `now`), under g_cs
static DWORD g_req_n;
static volatile LONG g_offline;

// UI thread
static HWND g_win, g_ed_row, g_ed_new;
static WNDPROC g_edit_proc;
static BOOL g_class_ok, g_round, g_closing, g_tracking;
static UINT g_dpi = 96, g_dpi_test;             // g_dpi_test: tools/clock_preview.c forces one
static void (*g_pal_hook)(SecretaryPalette *);  // tools/clock_preview.c: its own light / dark / High Contrast
static int g_tsz;
static double g_tsc = 1.0;
static SecretaryPalette P;
static WCHAR g_face[32];
static HFONT g_hfont;
static HBRUSH g_br_field;
static int g_lh;
static GpFontFamily *gf_family;
static GpFont *f_big, *f_time, *f_row_b, *f_row, *f_small, *f_small_b, *f_chip, *f_title_s;
static GpStringFormat *sf_line, *sf_center, *sf_right, *sf_wrapc, *sf_wrap;   // sf_wrapc: centred and wrapping, for a sentence in a box; sf_wrap: left and wrapping
static GpFont *f_strike;                      // the ring left out
static HDC g_bdc;
static HBITMAP g_bbmp, g_bold;
static int g_bw, g_bh;
static UINT g_font_dpi;
static int g_font_ts = -1;

static ClItem g_rows[CL_MAX + CL_JOBS];       // what the window shows: the view with the queue applied, minus the row waiting to be deleted
static int g_nrows;
static char g_open_id[16];                    // the row opened for editing ("" none)
static char g_reveal[16];                     // a row just opened, moved or saved: the next layout() scrolls it into view
static char g_flash[16];                      // the row a save was just answered for, marked for a moment
static WCHAR g_note[96];                      // "7시간 12분 뒤에 울려요"
static char g_ans_id[16];                     // under g_cs: the row the server has just answered a save of ...
static BOOL g_ans_say;                        // ... and whether to say when it rings
static char g_gone_id[16];                    // the row hidden by 삭제 and not yet deleted (되돌리기)
// The bar with 되돌리기 after a change that leaves a ring out. `at`: the ring left out; `prev`: what the pause / all-off end was before.
enum { TK_NONE, TK_DEL, TK_SKIP, TK_PAUSE, TK_OFF, TK_ALLOFF };
static struct { int kind; char id[16]; long long at, prev; } g_toast;
static struct { BOOL on; char id[16]; long long day; int month; } g_pick;   // 날짜 고르기: whose ("" every alarm), the day marked, months on from this one
static UINT (*g_menu_pick)(HMENU);            // tools/clock_preview.c picks a menu item here instead of the screen
static BOOL g_kbd;                            // the keyboard moves a focus ring over the controls
static int g_focus_k = 0, g_focus_i, g_focus_d;
static char g_focus_id[16];                   // the row of the focused control: rows move when the list sorts
static long long g_minute;                    // the minute last drawn (time left, what is left out)
static char g_ed_id[16];                      // the row an inline edit belongs to
static int g_ed_what;                         // 0 none, PM_T or PM_LABEL
static WCHAR g_problem[200];
static int g_scroll;
enum { TAB_ALARM, TAB_TIMER, TAB_SW, TAB_WORLD, CL_TABS };
static int g_tab;
static ClSw g_swv;                            // the stopwatch as shown: the server's with the presses on their way laid on it
static BOOL g_frame_on;
static ClZone g_cshow[CL_CITIES];             // the cities as shown: the server's with the queued changes on them
static int g_ncshow;
static const int QUICK[] = {1, 3, 5, 10, 15, 30};   // the timer tab's chips, minutes (as the phone's)
#define CL_QUICKS ((int)(sizeof(QUICK) / sizeof(QUICK[0])))

// Hit list: the layout, one typed rect per control, rebuilt by layout(); paint and the mouse both read it
enum { H_NONE, H_CLOSE, H_ROW, H_TIME, H_LABEL, H_SW, H_DAY, H_HARD, H_PRE, H_SNZ, H_TONE, H_TOFF, H_TS, H_TE, H_TPLAY, H_WF, H_QUIET, H_PRESET, H_HOL, H_GUARD, H_DEL, H_UNDO, H_SEND, H_PROBLEM, H_TAB, H_QUICK, H_SWMAIN, H_SWSIDE, H_CITYDEL, H_CITYADD,
       H_ADD, H_NEWCANCEL, H_NEWSTEP, H_NEWNUM, H_NEWDAY, H_NEWPRESET, H_OFFDAY, H_HEAD, H_PICKPREV, H_PICKNEXT, H_PICKDAY, H_PICKCANCEL, H_BACK };
// H_BACK: 다시 켜기 on the shelf of rings turned off for today (i = the row, at = the ring).
// H_ADD: 알람 추가 (저장 while the draft is open); H_NEW*: the draft (H_NEWSTEP i 0 hour, 1 minute, d +1 / -1); H_QUIET: the chip on a row's quiet line (d = RL_*);
// H_PRESET / H_NEWPRESET: d = the days; H_OFFDAY: 모든 알람 끄기; H_HEAD: the headline's button (d = HA_*); H_PICKDAY: d = days from today
enum { RL_NONE, RL_SNOOZE, RL_PAUSED, RL_ALLOFF, RL_SKIPPED, RL_NEXT };   // a row's quiet line
enum { HA_NONE, HA_STOP, HA_SNZ, HA_ALLON };
typedef struct { int k, i, d; RECT r; long long at; } Hit;   // at: the ring this control names (what a press leaves out)
enum { MI_JUST = 1, MI_D_TOMORROW, MI_D_3, MI_D_7, MI_D_PICK, MI_ALWAYS, MI_RESUME, MI_UNSKIP, MI_STOP_SNOOZE, MI_ON, MI_COPY, MI_DEL, MI_ALL_ON, MI_ALL_TODAY };
#define CL_HITS 600
static Hit g_h[CL_HITS];
static int g_nh;
static struct { int W, H, head_h, tabs_y, quick_y, sw_y, list_t, list_b, content_h, scroll_max, nvis; RECT shelf, field, undo, send; BOOL undo_on; } L;
static Hit g_hover, g_press;
static BOOL g_off_seen;                       // the 오늘 끄기 bar as last drawn
static BOOL g_new_on;                         // the draft of a new alarm is open
static int g_new_min, g_new_days;             // its minute of the day and its days

#define S(v) MulDiv((v), (int)g_dpi, 96)
#define RGBA(c) RGB(((c) >> 16) & 255, ((c) >> 8) & 255, (c) & 255)
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

static RECT R(int l, int t, int r, int b) { RECT x; x.left = l; x.top = t; x.right = r; x.bottom = b; return x; }
static BOOL in_rect(const RECT *r, int x, int y) { return x >= r->left && x < r->right && y >= r->top && y < r->bottom; }
static unsigned int fadec(unsigned int c, double k) { return ((unsigned int)((double)(c >> 24) * k + 0.5) << 24) | (c & 0xffffff); }

static unsigned int over(unsigned int base, unsigned int c)
{
    unsigned int a = c >> 24, out = 0xff000000;
    int shift;
    for (shift = 0; shift <= 16; shift += 8)
        out |= (((c >> shift & 0xff) * a + (base >> shift & 0xff) * (255 - a) + 127) / 255) << shift;
    return out;
}

// ---------------------------------------------------------------------------
// Helpers

static void make_req(char *out, size_t cch)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    snprintf(out, cch, "pc%08lx%08lx%04lx%04lx", (unsigned long)GetTickCount(), (unsigned long)q.LowPart,
             (unsigned long)(++g_req_n & 0xffff), (unsigned long)(GetCurrentProcessId() & 0xffff));
}

static void u8_to_w(const char *s, WCHAR *out, int cch)
{
    out[0] = 0;
    if (!s || cch < 2) return;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cch) <= 0) {
        // too long: take what fits, never half a surrogate pair
        int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
        WCHAR *all = n > 0 ? (WCHAR *)malloc(sizeof(WCHAR) * (size_t)n) : NULL;
        if (all && MultiByteToWideChar(CP_UTF8, 0, s, -1, all, n) > 0) {
            lstrcpynW(out, all, cch);
            if (out[cch - 2] >= 0xD800 && out[cch - 2] <= 0xDBFF) out[cch - 2] = 0;
        }
        free(all);
    }
    out[cch - 1] = 0;
}

static void w_to_u8(const WCHAR *s, char *out, int cch)
{
    out[0] = 0;
    if (WideCharToMultiByte(CP_UTF8, 0, s, -1, out, cch, NULL, NULL) <= 0) out[0] = 0;
    out[cch - 1] = 0;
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

static double get_num(const char *obj, const char *key)
{
    const char *v = tailmon_jfind(obj, key);
    return v ? strtod(v, NULL) : 0;
}

static long long local_ms(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

// The device's zone as an IANA name, from the system's ICU (Windows 10 1903 and later); empty = the server keeps the zone it has.
static void iana_zone(char *out, size_t cch)
{
    typedef int (__cdecl *DefaultFn)(WCHAR *, int, int *);
    HMODULE icu = LoadLibraryExW(L"icuuc.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    FARPROC fn;
    DefaultFn get;
    WCHAR w[64];
    int err = 0, n;

    out[0] = 0;
    if (!icu) icu = LoadLibraryExW(L"icu.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!icu) return;
    fn = GetProcAddress(icu, "ucal_getDefaultTimeZone");
    if (fn) {
        CopyMemory(&get, &fn, sizeof(get));
        n = get(w, 63, &err);
        if (err <= 0 && n > 0 && n < 63) {
            w[n] = 0;
            w_to_u8(w, out, (int)cch);
        }
    }
    FreeLibrary(icu);
}

void clock_iana_zone(char *out, size_t cch) { iana_zone(out, cch); }

// ---------------------------------------------------------------------------
// The server's view

// The times of an item's array `key` into out[max]; how many
static int read_times(const char *p, const char *key, long long *out, int max)
{
    const char *f = tailmon_jfind(p, key);
    int k = 0;
    if (!f || *f != '[') return 0;
    for (f = skip_ws(f + 1); f && *f && *f != ']' && k < max; ) {
        out[k++] = tailmon_jnum(f);
        f = tailmon_jskip(f);
        if (f) f = skip_ws(f);
        if (f && *f == ',') f = skip_ws(f + 1);
    }
    return k;
}

static BOOL read_item(const char *p, ClItem *a)
{
    char utf8[400], kind[8];
    const char *f;
    ZeroMemory(a, sizeof(*a));
    get_str(p, "id", a->id, sizeof(a->id));
    get_str(p, "dev", a->dev, sizeof(a->dev));
    get_str(p, "t", a->t, sizeof(a->t));
    get_str(p, "kind", kind, sizeof(kind));
    get_str(p, "label", utf8, sizeof(utf8));
    u8_to_w(utf8, a->label, CL_LABEL + 1);
    a->timer = strcmp(kind, "timer") == 0;
    a->on = get_int(p, "on");
    a->days = get_int(p, "days");
    a->mins = get_num(p, "mins");
    a->rise = get_int(p, "rise");
    a->hol = get_int(p, "hol");
    a->snz = get_int(p, "snz");
    if (a->snz < 5 || a->snz > 30) a->snz = 5;
    a->hard = get_int(p, "hard");
    a->pre = get_int(p, "pre");
    a->guard = !a->timer && get_int(p, "guard") == 1;
    a->chk = a->guard ? get_int(p, "chk") : 0;
    if (a->guard) a->hard = 2;
    a->has_tone = tone_parse(p, &a->tone);
    f = tailmon_jfind(p, "at");
    a->at = f ? tailmon_jnum(f) : 0;
    f = tailmon_jfind(p, "live");
    a->live = f ? tailmon_jnum(f) : 0;
    f = tailmon_jfind(p, "skip");
    a->skip = f ? tailmon_jnum(f) : 0;
    f = tailmon_jfind(p, "pause");
    a->pause = f ? tailmon_jnum(f) : 0;
    f = tailmon_jfind(p, "snooze");
    a->snooze = f ? tailmon_jnum(f) : 0;
    read_times(p, "fires", a->fires, 3);
    read_times(p, "base", a->base, 3);
    a->nskips = read_times(p, "skips", a->skips, CL_SKIPS);
    if (!a->nskips && a->skip) a->skips[a->nskips++] = a->skip;
    return a->id[0] != 0;
}

// The server's clock against this PC's, from an answer's `now`. Under g_cs (the caller has it, or is a plain reader of one long long).
static void note_now(const char *v)
{
    const char *now = tailmon_jfind(v, "now");
    if (now && tailmon_jnum(now) > 0) g_off = tailmon_jnum(now) - local_ms();
}

static long long sw_elapsed(const ClSw *s, long long now) { return s->acc + (s->on && now > s->start ? now - s->start : 0); }

// What one press does to a stopwatch, as the server will have it; FALSE when it changes nothing (start of a running one, a lap past the 99th).
static BOOL sw_step(const ClSw *s, int act, long long w, ClSw *r)
{
    *r = *s;
    switch (act) {
    case SWA_START:
        if (s->on) return FALSE;
        r->on = 1;
        r->start = w;
        return TRUE;
    case SWA_STOP:
        if (!s->on) return FALSE;
        r->acc = s->acc + (w > s->start ? w - s->start : 0);
        r->on = 0;
        r->start = 0;
        return TRUE;
    case SWA_LAP:
        if (!s->on || s->nlaps >= CL_LAPS) return FALSE;
        r->laps[r->nlaps++] = sw_elapsed(s, w);
        return TRUE;
    case SWA_RESET:
        if (!s->on && !s->acc && !s->nlaps) return FALSE;
        ZeroMemory(r, sizeof(*r));
        return TRUE;
    default:
        return FALSE;
    }
}

// An answer of `clock` / `clockSet` {now, sw:{on,start,acc,laps}, swrev} -> g_sw. Takes the answer's memory. FALSE: it held no stopwatch.
static BOOL take_clock(char *v)
{
    const char *sw, *f;
    ClSw n;
    BOOL ok = FALSE;
    if (!v) return FALSE;
    sw = tailmon_jfind(v, "sw");
    if (sw && *sw == '{') {
        ZeroMemory(&n, sizeof(n));
        n.on = get_int(sw, "on") ? 1 : 0;
        f = tailmon_jfind(sw, "start");
        n.start = f ? tailmon_jnum(f) : 0;
        f = tailmon_jfind(sw, "acc");
        n.acc = f ? tailmon_jnum(f) : 0;
        f = tailmon_jfind(sw, "laps");
        if (f && *f == '[') {
            const char *p = skip_ws(f + 1);
            while (p && *p && *p != ']' && n.nlaps < CL_LAPS) {
                const char *next = tailmon_jskip(p);
                n.laps[n.nlaps++] = tailmon_jnum(p);
                if (!next) break;
                p = skip_ws(next);
                if (p && *p == ',') p = skip_ws(p + 1);
            }
        }
        f = tailmon_jfind(v, "swrev");
        EnterCriticalSection(&g_cs);
        if (g_wgen != g_gen) { LeaveCriticalSection(&g_cs); free(v); return FALSE; }   // asked under the account before
        g_sw = n;
        g_swrev = f ? tailmon_jnum(f) : 0;
        note_now(v);
        LeaveCriticalSection(&g_cs);
        ok = TRUE;
    }
    f = tailmon_jfind(v, "cities");
    if (f && *f == '[') {
        ClZone zs[CL_CITIES];
        int nz = 0;
        const char *p = skip_ws(f + 1);
        while (p && *p && *p != ']' && nz < CL_CITIES) {
            AimonBuf b = {0};
            const char *next = tailmon_jskip(p);
            if (tailmon_jstr(p, &b) && b.p && b.p[0]) snprintf(zs[nz++], sizeof(ClZone), "%s", b.p);
            free(b.p);
            if (!next) break;
            p = skip_ws(next);
            if (p && *p == ',') p = skip_ws(p + 1);
        }
        EnterCriticalSection(&g_cs);
        if (g_wgen != g_gen) { LeaveCriticalSection(&g_cs); free(v); return FALSE; }
        memcpy(g_cities, zs, sizeof(ClZone) * (size_t)nz);
        g_ncities = nz;
        note_now(v);
        LeaveCriticalSection(&g_cs);
        ok = TRUE;
    }
    free(v);
    if (ok) {
        HWND w = g_post_wnd;
        InterlockedExchange(&g_clock_loaded, 1);
        if (w) PostMessageW(w, WM_CL_VIEW, 0, 0);
    }
    return ok;
}

// An answer {now, seq, tz, items:[...]} -> g_view. Takes the answer's memory. FALSE: it was no list (a refusal or nothing).
static BOOL take_view(char *v)
{
    const char *items, *p;
    ClItem tmp[CL_MAX];
    int n = 0;
    BOOL ok = FALSE;

    if (!v) return FALSE;
    items = tailmon_jfind(v, "items");
    if (items && *items == '[') {
        for (p = skip_ws(items + 1); p && *p == '{' && n < CL_MAX; p = skip_ws(p)) {
            const char *next = tailmon_jskip(p);
            if (!next) break;
            if (read_item(p, &tmp[n])) ++n;
            p = skip_ws(next);
            if (p && *p == ',') ++p;
        }
        EnterCriticalSection(&g_cs);
        if (g_wgen != g_gen) { LeaveCriticalSection(&g_cs); free(v); return FALSE; }
        memcpy(g_view, tmp, sizeof(ClItem) * (size_t)n);
        g_nview = n;
        note_now(v);
        LeaveCriticalSection(&g_cs);
        ok = TRUE;
    }
    free(v);
    if (ok) {
        HWND w = g_post_wnd;
        InterlockedExchange(&g_loaded, 1);
        if (w) PostMessageW(w, WM_CL_VIEW, 0, 0);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// The queue

// A time into (or out of) a small earliest-first list padded with 0s
static void time_drop(long long *list, int max, long long at)
{
    int i, n = 0;
    for (i = 0; i < max; ++i) if (list[i] && list[i] != at) list[n++] = list[i];
    while (n < max) list[n++] = 0;
}
static void time_put(long long *list, int max, long long at)
{
    int i, k;
    time_drop(list, max, at);
    for (i = 0; i < max && list[i] && list[i] < at; ++i) { }
    if (i == max) return;
    for (k = max - 1; k > i; --k) list[k] = list[k - 1];
    list[i] = at;
}
static int time_count(const long long *list, int max) { int n = 0; while (n < max && list[n]) ++n; return n; }

static long long day_start(const char *date);   // 0:00 of "YYYY-MM-DD" on this PC, in the server's milliseconds

// What a change will look like once the server has taken it (server/Alarms.js alarmPatch_), for the moments until it answers
static void apply_patch(ClItem *a, const ClJob *j)
{
    if (j->mask & (PM_ON | PM_T | PM_DAYS)) {   // moving or switching it starts over: the server drops what was left out
        memset(a->skips, 0, sizeof(a->skips));
        a->nskips = 0;
        a->skip = 0;
        a->pause = 0;
        a->snooze = 0;
        a->chk = 0;
    }
    if (j->mask & PM_SKIP) {
        time_put(a->skips, CL_SKIPS, j->skip_at);
        time_drop(a->fires, 3, j->skip_at);
        if (!a->days) a->on = 0;   // a one-time alarm has no other ring
    }
    if (j->mask & PM_UNSKIP) {
        int i;
        for (i = 0; i < CL_SKIPS; ++i)
            if (a->skips[i] && (!j->skip_at || a->skips[i] == j->skip_at) && a->skips[i] >= a->pause) time_put(a->fires, 3, a->skips[i]);
        if (j->skip_at) time_drop(a->skips, CL_SKIPS, j->skip_at);
        else memset(a->skips, 0, sizeof(a->skips));
        if (!a->days) {
            a->on = 1;
            if (a->at > j->w) time_put(a->fires, 3, a->at);   // the server sends an off one-time alarm with no skips and no fires
        }
    }
    if (j->mask & (PM_SKIP | PM_UNSKIP)) {
        a->nskips = time_count(a->skips, CL_SKIPS);
        a->skip = a->skips[0];
    }
    if (j->mask & PM_PAUSE) {
        if (j->pause_to[0]) {
            int i;
            if (!a->base[0]) memcpy(a->base, a->fires, sizeof(a->base));
            a->pause = day_start(j->pause_to);
            for (i = 2; i >= 0; --i) if (a->fires[i] && a->fires[i] < a->pause) time_drop(a->fires, 3, a->fires[i]);
        } else {
            a->pause = 0;
            if (a->base[0]) memcpy(a->fires, a->base, sizeof(a->fires));
        }
    }
    if (j->mask & PM_HOL) a->hol = j->p.hol;
    if (j->mask & PM_ON) a->on = j->p.on;
    if (j->mask & PM_T) snprintf(a->t, sizeof(a->t), "%s", j->p.t);
    if (j->mask & PM_DAYS) a->days = j->p.days;
    if (j->mask & PM_LABEL) lstrcpynW(a->label, j->p.label, CL_LABEL + 1);
    if (j->mask & PM_HARD) { a->hard = j->p.hard; if (a->hard < 2) a->guard = 0; }
    if (j->mask & PM_GUARD) { a->guard = j->p.guard; if (a->guard) a->hard = 2; }
    if (j->mask & PM_PRE) a->pre = j->p.pre;
    if (j->mask & PM_SNZ) a->snz = j->p.snz;
    if (j->mask & PM_TONE) { a->has_tone = j->p.has_tone; a->tone = j->p.tone; }
}

// The view with the queued changes applied, minus the row 삭제 hid. UI thread.
static void rows_rebuild(void)
{
    ClJob jobs[CL_JOBS];
    int nj, i, k;
    ClSw sw, next;
    ClZone cz[CL_CITIES];
    int ncz;

    EnterCriticalSection(&g_cs);
    sw = g_sw;
    memcpy(cz, g_cities, sizeof(cz));
    ncz = g_ncities;
    memcpy(g_rows, g_view, sizeof(ClItem) * (size_t)g_nview);
    g_nrows = g_nview;
    nj = g_njobs;
    memcpy(jobs, g_jobs, sizeof(ClJob) * (size_t)nj);
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < nj && g_nrows < CL_MAX + CL_JOBS; ++i) {
        const ClJob *j = &jobs[i];
        if (j->op == CJ_SW) {
            if (sw_step(&sw, j->mask, j->p.at, &next)) sw = next;
        } else if (j->op == CJ_CITIES) {
            memcpy(cz, j->zones, sizeof(cz));
            ncz = j->nzones;
        } else if (j->op == CJ_ADD) {
            ClItem *a = &g_rows[g_nrows++];
            if (j->copy) *a = j->p;   // 복사: everything the alarm had
            else {
                ZeroMemory(a, sizeof(*a));
                lstrcpynW(a->label, j->text, CL_LABEL + 1);
                a->days = j->p.days;
                a->timer = j->p.timer;
                a->mins = j->p.mins;
            }
            snprintf(a->id, sizeof(a->id), "%s", j->id);
            snprintf(a->t, sizeof(a->t), "%s", j->p.t[0] ? j->p.t : "--:--");
            a->on = 1;
            a->pending = PEND_NEW;
        } else {
            for (k = 0; k < g_nrows; ++k) if (strcmp(g_rows[k].id, j->id) == 0) break;
            if (k == g_nrows) continue;
            if (j->op == CJ_DEL) { memmove(&g_rows[k], &g_rows[k + 1], sizeof(ClItem) * (size_t)(g_nrows - k - 1)); --g_nrows; }
            else if (j->op == CJ_STOP) { time_drop(g_rows[k].fires, 3, j->skip_at); g_rows[k].snooze = 0; g_rows[k].pending = PEND_SET; }
            else { apply_patch(&g_rows[k], j); g_rows[k].pending = PEND_SET; }
        }
    }
    if (g_gone_id[0])
        for (k = 0; k < g_nrows; ++k)
            if (strcmp(g_rows[k].id, g_gone_id) == 0) { memmove(&g_rows[k], &g_rows[k + 1], sizeof(ClItem) * (size_t)(g_nrows - k - 1)); --g_nrows; break; }
    g_swv = sw;
    memcpy(g_cshow, cz, sizeof(cz));
    g_ncshow = ncz;
}

static void queue_job(ClJob *j)
{
    make_req(j->req, sizeof(j->req));
    j->made = (long long)GetTickCount();
    EnterCriticalSection(&g_cs);
    j->w = local_ms() + g_off;
    if (g_njobs < CL_JOBS) g_jobs[g_njobs++] = *j;
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
    rows_rebuild();
}

static void flush_gone(void)
{
    ClJob j;
    if (!g_gone_id[0]) return;
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_DEL;
    snprintf(j.id, sizeof(j.id), "%s", g_gone_id);
    g_gone_id[0] = 0;
    g_toast.kind = TK_NONE;
    if (g_win) KillTimer(g_win, CL_TM_UNDO);
    queue_job(&j);   // rebuilds the rows: the queue hides it now
}

// The bar goes (its time ran out, or another one takes its place): a delete it held is sent
static void toast_end(void)
{
    flush_gone();
    g_toast.kind = TK_NONE;
    if (g_win) KillTimer(g_win, CL_TM_UNDO);
}

static void toast_show(int kind, const char *id, long long at, long long prev)
{
    g_toast.kind = kind;
    snprintf(g_toast.id, sizeof(g_toast.id), "%s", id);
    g_toast.at = at;
    g_toast.prev = prev;
    if (g_win) SetTimer(g_win, CL_TM_UNDO, CL_UNDO_MS, NULL);
}

static void set_patch_file(const char *id, int mask, const ClItem *p, const WCHAR *file)
{
    ClJob j;
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_SET;
    j.mask = mask;
    snprintf(j.id, sizeof(j.id), "%s", id);
    j.p = *p;
    if (file) lstrcpynW(j.file, file, MAX_PATH);
    queue_job(&j);
}
static void set_patch(const char *id, int mask, const ClItem *p) { set_patch_file(id, mask, p, NULL); }

// The quiet calls: leave out / take back one ring (`at`), pause until a date ("" = ring again), no more 다시 알림
static void set_quiet(const char *id, int op, int mask, long long at, const char *to)
{
    ClJob j;
    ZeroMemory(&j, sizeof(j));
    j.op = op;
    j.mask = mask;
    snprintf(j.id, sizeof(j.id), "%s", id);
    j.skip_at = at;
    if (to) snprintf(j.pause_to, sizeof(j.pause_to), "%s", to);
    queue_job(&j);
}

// ---------------------------------------------------------------------------
// The worker

static BOOL ready(void) { return aimon_signed_in() && g_cfg.module_alarm; }

static void put_ll(AimonBuf *b, long long v);

static void put_tone(AimonBuf *a, const AlarmTone *t)
{
    aimon_buf_str(a, "{\"k\":");
    aimon_buf_json(a, t->k);
    aimon_buf_str(a, ",\"n\":");
    aimon_buf_json(a, t->n);
    aimon_buf_str(a, ",\"s\":");   // by hand: %I64d fails mingw-w64's format check, %lld the msvcrt of MinGW.org
    put_ll(a, t->s);
    aimon_buf_str(a, ",\"e\":");
    put_ll(a, t->e);
    aimon_buf_str(a, "}");
}

static void put_json_item_patch(AimonBuf *a, const ClJob *j)
{
    char u8[400];
    BOOL first = TRUE;
    char num[16];
#define SEP() do { if (!first) aimon_buf_str(a, ","); first = FALSE; } while (0)
#define NUM(key, v) do { SEP(); snprintf(num, sizeof(num), "%d", (int)(v)); aimon_buf_str(a, "\"" key "\":"); aimon_buf_str(a, num); } while (0)
    aimon_buf_str(a, "{");
    if (j->mask & PM_ON) NUM("on", j->p.on);
    if (j->mask & PM_T) { SEP(); aimon_buf_str(a, "\"t\":"); aimon_buf_json(a, j->p.t); }
    if (j->mask & PM_DAYS) NUM("days", j->p.days);
    if (j->mask & PM_LABEL) { SEP(); w_to_u8(j->p.label, u8, sizeof(u8)); aimon_buf_str(a, "\"label\":"); aimon_buf_json(a, u8); }
    if (j->mask & PM_HARD) NUM("hard", j->p.hard);
    if (j->mask & PM_GUARD) NUM("guard", j->p.guard);
    if (j->mask & PM_PRE) NUM("pre", j->p.pre);
    if (j->mask & PM_SNZ) NUM("snz", j->p.snz);
    if (j->mask & (PM_SKIP | PM_UNSKIP)) {
        NUM("skipNext", (j->mask & PM_SKIP) != 0);
        if (j->skip_at) { aimon_buf_str(a, ",\"skipAt\":"); put_ll(a, j->skip_at); }
    }
    if (j->mask & PM_PAUSE) { SEP(); aimon_buf_str(a, "\"pauseTo\":"); aimon_buf_json(a, j->pause_to); }
    if (j->mask & PM_HOL) NUM("hol", j->p.hol);
    if (j->mask & PM_TONE) {
        SEP();
        if (j->p.has_tone) {
            aimon_buf_str(a, "\"tone\":");
            put_tone(a, &j->p.tone);
        } else aimon_buf_str(a, "\"tone\":null");
    }
    aimon_buf_str(a, "}");
#undef NUM
#undef SEP
}

enum { JR_RETRY = 0, JR_OK, JR_REFUSED };

// The call's arguments for a job (the worker; also checked by tools/clock_preview.c)
static void put_job_args(AimonBuf *args, const ClJob *j, const char *tz)
{
    char u8[800];
    aimon_buf_str(args, "{\"req\":");
    aimon_buf_json(args, j->req);
    if (j->op == CJ_ADD && !j->text[0] && !j->p.timer) {   // 알람 추가, or 복사
        char num[96];
        aimon_buf_str(args, ",\"alarm\":{\"kind\":\"alarm\",\"t\":");
        aimon_buf_json(args, j->p.t);
        snprintf(num, sizeof(num), ",\"days\":%d", j->p.days);
        aimon_buf_str(args, num);
        if (j->copy) {
            w_to_u8(j->p.label, u8, sizeof(u8));
            aimon_buf_str(args, ",\"label\":");
            aimon_buf_json(args, u8);
            aimon_buf_str(args, ",\"dev\":");
            aimon_buf_json(args, j->p.dev);
            snprintf(num, sizeof(num), ",\"rise\":%d,\"hol\":%d,\"snz\":%d,\"hard\":%d,\"pre\":%d", j->p.rise, j->p.hol, j->p.snz, j->p.hard, j->p.pre);
            aimon_buf_str(args, num);
            if (j->p.guard) aimon_buf_str(args, ",\"guard\":1");
            if (j->p.has_tone) {
                aimon_buf_str(args, ",\"tone\":");
                put_tone(args, &j->p.tone);
            }
        }
        aimon_buf_str(args, "}");
    } else if (j->op == CJ_ADD && !j->text[0]) {   // a quick timer: its length, no words to read
        char num[48];
        snprintf(num, sizeof(num), ",\"alarm\":{\"kind\":\"timer\",\"mins\":%.4f}", j->p.mins);
        aimon_buf_str(args, num);
    } else if (j->op == CJ_ADD) {
        w_to_u8(j->text, u8, sizeof(u8));
        aimon_buf_str(args, ",\"text\":");
        aimon_buf_json(args, u8);
    } else {
        aimon_buf_str(args, ",\"id\":");
        aimon_buf_json(args, j->id);
        if (j->op == CJ_SET) {
            aimon_buf_str(args, ",\"patch\":");
            put_json_item_patch(args, j);
        }
        if (j->op == CJ_STOP) {
            aimon_buf_str(args, ",\"act\":\"stop\",\"at\":");
            put_ll(args, j->skip_at);
        }
        if (j->op == CJ_STOP || (j->op == CJ_SET && (j->mask & PM_QUIET))) {
            aimon_buf_str(args, ",\"w\":");
            put_ll(args, j->w);
        }
    }
    if (tz[0] && j->op != CJ_DEL && j->op != CJ_STOP) {
        aimon_buf_str(args, ",\"tz\":");
        aimon_buf_json(args, tz);
    }
    aimon_buf_str(args, "}");
}

static void put_ll(AimonBuf *b, long long v)
{
    char num[24], c[2] = {0, 0};
    int n = 0;
    unsigned long long u = v < 0 ? 0 : (unsigned long long)v;
    do { num[n++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u && n < 23);
    while (n > 0) { c[0] = num[--n]; aimon_buf_str(b, c); }
}

// A stopwatch write: {req, sw:{on,start,acc,laps}, baseSwRev}
static void put_sw_args(AimonBuf *a, const char *req, const ClSw *n, long long base)
{
    int i;
    aimon_buf_str(a, "{\"req\":");
    aimon_buf_json(a, req);
    aimon_buf_str(a, n->on ? ",\"sw\":{\"on\":1,\"start\":" : ",\"sw\":{\"on\":0,\"start\":");
    put_ll(a, n->start);
    aimon_buf_str(a, ",\"acc\":");
    put_ll(a, n->acc);
    aimon_buf_str(a, ",\"laps\":[");
    for (i = 0; i < n->nlaps; ++i) {
        if (i) aimon_buf_str(a, ",");
        put_ll(a, n->laps[i]);
    }
    aimon_buf_str(a, "]},\"baseSwRev\":");
    put_ll(a, base);
    aimon_buf_str(a, "}");
}

// The cities write: {req, cities:[...]} (no baseSwRev: cities never conflict with the stopwatch)
static void put_cities_args(AimonBuf *a, const char *req, const ClJob *j)
{
    int i;
    aimon_buf_str(a, "{\"req\":");
    aimon_buf_json(a, req);
    aimon_buf_str(a, ",\"cities\":[");
    for (i = 0; i < j->nzones; ++i) {
        if (i) aimon_buf_str(a, ",");
        aimon_buf_json(a, j->zones[i]);
    }
    aimon_buf_str(a, "]}");
}

#define SW_TRIES 3

static int classify(const char *why)
{
    return strstr(why, "invalid_argument") || strstr(why, "not_found") || strstr(why, "busy") ? JR_REFUSED : JR_RETRY;
}

// A press, worked out on the server's latest stopwatch; another device that pressed first answers `stored:false` with its state, and the
// same press is worked out on that once more (a press is never dropped silently: after SW_TRIES it says so).
static int do_sw(const ClJob *j, char *why, int cch)
{
    int tries;
    why[0] = 0;
    for (tries = 0; tries < SW_TRIES; ++tries) {
        ClSw base, n;
        long long rev;
        BOOL loaded;
        AimonBuf args = {0};
        char *v;
        int stored;
        EnterCriticalSection(&g_cs);
        base = g_sw;
        rev = g_swrev;
        loaded = g_clock_loaded != 0;
        LeaveCriticalSection(&g_cs);
        if (!loaded) {
            if (!take_clock(g_call("clock", "", CL_SLOT, why, cch))) return classify(why);
            continue;
        }
        if (!sw_step(&base, j->mask, j->p.at, &n)) return JR_OK;   // nothing to change on the server's state (it runs already)
        put_sw_args(&args, j->req, &n, rev);
        if (args.failed || !args.p) { free(args.p); snprintf(why, (size_t)cch, "out of memory"); return JR_RETRY; }
        v = g_call("clockSet", args.p, CL_SLOT, why, cch);
        free(args.p);
        if (!v) return classify(why);
        stored = tailmon_jfind(v, "stored") ? (strncmp(tailmon_jfind(v, "stored"), "false", 5) != 0) : 1;
        take_clock(v);
        if (stored) return JR_OK;
    }
    {
        char u8[200];
        w_to_u8(TX(T_CL_SW_BUSY), u8, sizeof(u8));
        snprintf(why, (size_t)cch, "invalid_argument: %s", u8);
    }
    return JR_REFUSED;
}

static int do_cities(const ClJob *j, char *why, int cch)
{
    AimonBuf args = {0};
    char *v;
    why[0] = 0;
    put_cities_args(&args, j->req, j);
    if (args.failed || !args.p) { free(args.p); snprintf(why, (size_t)cch, "out of memory"); return JR_RETRY; }
    v = g_call("clockSet", args.p, CL_SLOT, why, cch);
    free(args.p);
    if (!v) return classify(why);
    take_clock(v);
    return JR_OK;
}

static int do_job(const ClJob *j, char *why, int cch, char *added)   // `added` [16]: the id the server gave a new alarm
{
    AimonBuf args = {0};
    char *v;
    char tz[64];
    const char *fn = j->op == CJ_ADD ? "alarmAdd" : j->op == CJ_DEL ? "alarmDel" : j->op == CJ_STOP ? "alarmDone" : "alarmSet";

    if (j->op == CJ_SW) return do_sw(j, why, cch);
    if (j->op == CJ_CITIES) return do_cities(j, why, cch);
    why[0] = 0;
    if (j->op == CJ_SET && (j->mask & PM_TONE) && j->p.has_tone && j->file[0]) {   // the chosen file goes up first (only when the server lacks it)
        int up = tone_upload(j->file, &j->p.tone, CL_SLOT, why, cch);
        if (up < 0) {
            char u8[200];
            w_to_u8(TX(T_CL_TONE_FAIL), u8, sizeof(u8));
            snprintf(why, (size_t)cch, "invalid_argument: %s", u8);
            return JR_REFUSED;
        }
        if (up == 0) return JR_RETRY;
    }
    EnterCriticalSection(&g_cs);
    snprintf(tz, sizeof(tz), "%s", g_tz);
    LeaveCriticalSection(&g_cs);
    put_job_args(&args, j, tz);
    if (args.failed || !args.p) { free(args.p); snprintf(why, cch, "out of memory"); return JR_RETRY; }
    v = g_call(fn, args.p, CL_SLOT, why, cch);
    free(args.p);
    if (v) {
        int stored = tailmon_jfind(v, "stored") ? (strncmp(tailmon_jfind(v, "stored"), "false", 5) != 0) : 1;
        if (!stored) {
            char reason[16];
            get_str(v, "reason", reason, sizeof(reason));
            snprintf(why, cch, strcmp(reason, "stale") == 0 ? "stale" : strcmp(reason, "guard") == 0 || strcmp(reason, "mission") == 0 ? "guard" : "invalid_argument");
        }
        if (added && stored && j->op == CJ_ADD) get_str(v, "id", added, 16);
        take_view(v);
        return stored ? JR_OK : JR_REFUSED;
    }
    return classify(why);
}

// A save the server took: its row is shown and marked, and a time, day or switched-on change says when it rings. Under g_cs.
static void note_answer(const ClJob *j, const char *added)
{
    const char *id = j->op == CJ_ADD ? added : j->id;
    if ((j->op != CJ_ADD && j->op != CJ_SET) || j->p.timer || !id[0]) return;
    snprintf(g_ans_id, sizeof(g_ans_id), "%s", id);
    g_ans_say = j->op == CJ_ADD || (j->mask & (PM_T | PM_DAYS)) || ((j->mask & PM_ON) && j->p.on);
}

// The server's words for a refusal ("invalid_argument: <text>") -> the text.
static void refusal_words(const char *why, WCHAR *out, int cch)
{
    const char *c = strstr(why, ": ");
    out[0] = 0;
    if (c && c[2]) u8_to_w(c + 2, out, cch);
}

static void post_fail(const ClJob *j, const char *why)
{
    HWND w = g_post_wnd;
    ClFail f;
    ZeroMemory(&f, sizeof(f));
    snprintf(f.req, sizeof(f.req), "%s", j->req);
    f.op = j->op;
    f.mask = j->mask;
    f.stale = strcmp(why, "stale") == 0;   // someone changed it meanwhile: the newer list is shown, nothing is sent again
    if (j->op == CJ_ADD) lstrcpynW(f.text, j->text, 200);
    refusal_words(why, f.words, 200);
    EnterCriticalSection(&g_cs);
    if (g_nfails < 8) g_fails[g_nfails++] = f;
    LeaveCriticalSection(&g_cs);
    if (w) PostMessageW(w, WM_CL_FAIL, 0, 0);
}

static DWORD WINAPI clock_worker(LPVOID param)
{
    DWORD poll_at = 0, retry_at = 0;
    int fails = 0;
    (void)param;

    while (!g_stop) {
        char why[256];
        ClJob job;
        BOOL have;
        DWORD now;
        char added[16];

        WaitForSingleObject(g_ev, 3000);
        if (g_stop) break;
        now = GetTickCount();
        if (!ready()) continue;
        EnterCriticalSection(&g_cs);
        g_wgen = g_gen;
        have = g_njobs > 0;
        if (have) job = g_jobs[0];
        LeaveCriticalSection(&g_cs);
        if (have) {
            int r;
            if ((long)(now - retry_at) < 0 && !g_wake) continue;
            InterlockedExchange(&g_wake, 0);
            added[0] = 0;
            r = do_job(&job, why, sizeof(why), added);
            if (r == JR_RETRY && (long long)(GetTickCount() - (DWORD)job.made) < CL_GIVEUP_MS) {
                InterlockedExchange(&g_offline, 1);
                retry_at = GetTickCount() + (DWORD)(++fails > 4 ? 15000 : 3000 * fails);
                continue;
            }
            fails = 0;
            InterlockedExchange(&g_offline, 0);
            if (r != JR_OK && g_wgen == g_gen) post_fail(&job, why);   // a refusal under the account before is not this one's
            EnterCriticalSection(&g_cs);
            if (g_wgen == g_gen && g_njobs && strcmp(g_jobs[0].req, job.req) == 0) memmove(g_jobs, g_jobs + 1, sizeof(ClJob) * (size_t)--g_njobs);
            if (r == JR_OK && g_wgen == g_gen) note_answer(&job, added);
            LeaveCriticalSection(&g_cs);
            if (r == JR_OK && job.op != CJ_SW && job.op != CJ_CITIES) alarm_wake();   // aimon_alarm.c reads the list again (it rings what is set)
            else InterlockedExchange(&g_wake, 1);   // refused: the list as the server has it
            {
                HWND w = g_post_wnd;
                if (w) PostMessageW(w, WM_CL_VIEW, 0, 0);
            }
            SetEvent(g_ev);
        } else if (g_open && ((long)(now - poll_at) >= 0 || InterlockedExchange(&g_wake, 0) || !g_loaded)) {
            InterlockedExchange(&g_wake, 0);
            take_clock(g_call("clock", "", CL_SLOT, why, sizeof(why)));   // the stopwatch and the cities: its own answer, a failure of it is no failure of the list
            if (take_view(g_call("alarms", "", CL_SLOT, why, sizeof(why)))) {
                InterlockedExchange(&g_offline, 0);
                poll_at = GetTickCount() + CL_POLL_MS;
            } else {
                InterlockedExchange(&g_offline, 1);
                poll_at = GetTickCount() + 5000;
                if (g_post_wnd) PostMessageW(g_post_wnd, WM_CL_VIEW, 0, 0);
            }
        }
    }
    return 0;
}

// The identity changed (signed in, or switched Google accounts): what the window holds is the last account's. Any thread.
void clock_identity_changed(void)
{
    HWND w;
    if (!g_inited) return;
    EnterCriticalSection(&g_cs);
    InterlockedIncrement(&g_gen);
    g_nview = g_njobs = g_nfails = g_ncities = 0;
    ZeroMemory(&g_sw, sizeof(g_sw));
    g_swrev = 0;
    InterlockedExchange(&g_loaded, 0);
    InterlockedExchange(&g_clock_loaded, 0);
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
    w = g_post_wnd;
    if (w) PostMessageW(w, WM_CL_VIEW, 0, 0);
}

void clock_wake(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
}

static void clock_start(void)
{
    if (g_inited) return;
    InitializeCriticalSection(&g_cs);
    g_stop = 0;
    g_nview = g_njobs = g_nfails = 0;
    g_loaded = 0;
    iana_zone(g_tz, sizeof(g_tz));
    g_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_inited = TRUE;
    if (g_ev) g_thread = CreateThread(NULL, 0, clock_worker, NULL, 0, NULL);
}

static void window_destroy(void);

void clock_stop_begin(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_stop, 1);
    if (g_ev) SetEvent(g_ev);
}

int clock_stop(DWORD until)
{
    HANDLE *threads[1] = { &g_thread };
    static const WCHAR *const names[1] = { L"clock" };
    int stuck;

    if (!g_inited) return 0;
    clock_stop_begin();
    window_destroy();
    g_inited = FALSE;
    stuck = join_threads(threads, names, 1, until, L"clock");
    if (!stuck) {
        if (g_ev) { CloseHandle(g_ev); g_ev = NULL; }
        DeleteCriticalSection(&g_cs);
    }
    return stuck;
}

BOOL clock_can_open(void) { return alarm_can_open(); }
BOOL clock_shown(void) { return g_win != NULL; }

// ---------------------------------------------------------------------------
// Fonts, palette, window style

static void fonts_free(void)
{
    GpFont **all[] = {&f_big, &f_time, &f_row_b, &f_row, &f_small, &f_small_b, &f_chip, &f_title_s, &f_strike};
    size_t i;
    for (i = 0; i < sizeof(all) / sizeof(all[0]); ++i) if (*all[i]) { GdipDeleteFont(*all[i]); *all[i] = NULL; }
    if (sf_line) GdipDeleteStringFormat(sf_line);
    if (sf_center) GdipDeleteStringFormat(sf_center);
    if (sf_right) GdipDeleteStringFormat(sf_right);
    if (sf_wrapc) GdipDeleteStringFormat(sf_wrapc);
    if (sf_wrap) GdipDeleteStringFormat(sf_wrap);
    if (gf_family) GdipDeleteFontFamily(gf_family);
    sf_line = sf_center = sf_right = sf_wrapc = sf_wrap = NULL;
    gf_family = NULL;
    g_font_dpi = 0;
    g_font_ts = -1;
}

static GpFont *mkfont(double size, int style)
{
    GpFont *f = NULL;
    GdipCreateFont(gf_family, (REAL)(size * g_tsc * (double)g_dpi / 96.0), style, UnitPixel, &f);
    return f;
}

static BOOL fonts_ensure(void)
{
    if (g_font_dpi == g_dpi && g_font_ts == g_tsz && f_small_b) return TRUE;
    fonts_free();
    if (GdipCreateFontFamilyFromName(L"Malgun Gothic", NULL, &gf_family) == Ok) lstrcpynW(g_face, L"Malgun Gothic", 32);
    else if (GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &gf_family) == Ok) lstrcpynW(g_face, L"Segoe UI", 32);
    else return FALSE;
    f_big = mkfont(AT_FS_NUM_L, FontStyleBold);
    f_time = mkfont(AT_FS_NUM_S, FontStyleBold);
    f_row_b = mkfont(AT_FS_BODY, FontStyleBold);
    f_row = mkfont(AT_FS_BODY, FontStyleRegular);
    f_small = mkfont(AT_FS_SM, FontStyleRegular);
    f_small_b = mkfont(AT_FS_SM, FontStyleBold);
    f_chip = mkfont(AT_FS_SM, FontStyleRegular);
    f_title_s = mkfont(AT_FS_TITLE_S, FontStyleBold);
    if (GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &sf_line) != Ok || GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &sf_center) != Ok) {
        fonts_free();
        return FALSE;
    }
    if (GdipCreateStringFormat(StringFormatFlagsNoWrap, 0, &sf_right) != Ok) {
        fonts_free();
        return FALSE;
    }
    if (GdipCreateStringFormat(0, 0, &sf_wrapc) != Ok || GdipCreateStringFormat(0, 0, &sf_wrap) != Ok) {
        fonts_free();
        return FALSE;
    }
    GdipSetStringFormatLineAlign(sf_wrap, StringAlignmentCenter);
    GdipSetStringFormatTrimming(sf_wrap, StringTrimmingEllipsisWord);
    f_strike = mkfont(AT_FS_SM, FontStyleStrikeout);
    GdipSetStringFormatAlign(sf_wrapc, StringAlignmentCenter);
    GdipSetStringFormatLineAlign(sf_wrapc, StringAlignmentNear);
    GdipSetStringFormatTrimming(sf_wrapc, StringTrimmingEllipsisWord);
    GdipSetStringFormatTrimming(sf_right, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatLineAlign(sf_right, StringAlignmentCenter);
    GdipSetStringFormatAlign(sf_right, StringAlignmentFar);
    GdipSetStringFormatTrimming(sf_line, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatTrimming(sf_center, StringTrimmingEllipsisCharacter);
    GdipSetStringFormatLineAlign(sf_line, StringAlignmentCenter);
    GdipSetStringFormatLineAlign(sf_center, StringAlignmentCenter);
    GdipSetStringFormatAlign(sf_center, StringAlignmentCenter);
    g_font_dpi = g_dpi;
    g_font_ts = g_tsz;
    return f_small_b && sf_line && sf_center;
}

static void pal_load(void)
{
    if (g_pal_hook) g_pal_hook(&P);
    else secretary_palette(&P);
    g_tsz = g_cfg.secretary_tsize < 0 ? 0 : g_cfg.secretary_tsize > 2 ? 2 : g_cfg.secretary_tsize;
    g_tsc = 1.0 + 0.15 * g_tsz;
}

static UINT window_dpi(HWND wnd)
{
    typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn fn;
    static BOOL looked;
    UINT d = 0;
    if (g_dpi_test) return g_dpi_test;
    if (!looked) {
        HMODULE u = GetModuleHandleW(L"user32.dll");
        looked = TRUE;
        if (u) { FARPROC p = GetProcAddress(u, "GetDpiForWindow"); CopyMemory(&fn, &p, sizeof(fn)); }
    }
    if (fn && wnd) d = fn(wnd);
    if (!d) {
        HDC dc = GetDC(NULL);
        if (dc) { d = (UINT)GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc); }
    }
    return d ? d : 96;
}

static void dwm_style(HWND wnd)
{
    typedef HRESULT (WINAPI *SetAttr)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE m = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetAttr set;
    FARPROC fn;
    g_round = FALSE;
    if (!m) m = LoadLibraryW(L"dwmapi.dll");
    if (!m) return;
    fn = GetProcAddress(m, "DwmSetWindowAttribute");
    CopyMemory(&set, &fn, sizeof(set));
    if (set) {
        DWORD pref = DWMWCP_ROUND;
        BOOL dark = P.dark;
        unsigned int edge = P.hc ? P.ink : over(P.surface, P.line);
        COLORREF border = RGBA(edge);
        g_round = SUCCEEDED(set(wnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref)));
        if (g_round) set(wnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
        set(wnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }
    FreeLibrary(m);
}

static void edit_font_make(void)
{
    LOGFONTW lf;
    TEXTMETRICW tm;
    HDC dc;
    HFONT old;
    if (g_hfont) { DeleteObject(g_hfont); g_hfont = NULL; }
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -(int)(15.0 * g_tsc * (double)g_dpi / 96.0 + 0.5);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpynW(lf.lfFaceName, g_face[0] ? g_face : L"Segoe UI", LF_FACESIZE);
    g_hfont = CreateFontIndirectW(&lf);
    g_lh = S(20);
    dc = GetDC(NULL);
    if (dc && g_hfont) {
        old = (HFONT)SelectObject(dc, g_hfont);
        if (GetTextMetricsW(dc, &tm)) g_lh = tm.tmHeight;
        SelectObject(dc, old);
    }
    if (dc) ReleaseDC(NULL, dc);
    if (g_ed_row) SendMessageW(g_ed_row, WM_SETFONT, (WPARAM)g_hfont, FALSE);
    if (g_ed_new) SendMessageW(g_ed_new, WM_SETFONT, (WPARAM)g_hfont, FALSE);
}

static void brush_make(void)
{
    if (g_br_field) DeleteObject(g_br_field);
    g_br_field = CreateSolidBrush(RGBA(P.surface2));
}

// ---------------------------------------------------------------------------
// What a row says

static const WCHAR *day_letter(int d)   // d 0 = Monday
{
    static WCHAR one[8];
    const WCHAR *s = TX(T_CL_DAYS), *p = s;
    int i;
    for (i = 0; i < d && p; ++i) { p = wcschr(p, L','); if (p) ++p; }
    if (!p) return L"?";
    for (i = 0; i < 7 && p[i] && p[i] != L','; ++i) one[i] = p[i];
    one[i] = 0;
    return one;
}

static void length_text(double mins, WCHAR *out, int cch);

static void days_plain(const ClItem *a, WCHAR *out, int cch)
{
    int d, n = 0;
    if (a->timer) { length_text(a->mins, out, cch); return; }
    if (!a->days) { lstrcpynW(out, TX(T_CL_ONCE), cch); return; }
    if (a->days == 127) { lstrcpynW(out, TX(T_CL_DAILY), cch); return; }
    if (a->days == 31) { lstrcpynW(out, TX(T_CL_WEEKDAYS), cch); return; }
    if (a->days == 96) { lstrcpynW(out, TX(T_CL_WEEKEND), cch); return; }
    out[0] = 0;
    for (d = 0; d < 7; ++d) {
        if (!(a->days >> d & 1)) continue;
        if (n++) lstrcatW(out, L" ");
        if (lstrlenW(out) + 4 < cch) lstrcatW(out, day_letter(d));
    }
}

static void days_text(const ClItem *a, WCHAR *out, int cch)
{
    days_plain(a, out, cch);
    if (!a->guard || lstrlenW(out) + lstrlenW(TX(T_AL_PROOF)) + 4 > cch) return;
    lstrcatW(out, L" \x00B7 ");
    lstrcatW(out, TX(T_AL_PROOF));
}

static long long server_now(void)
{
    long long off;
    EnterCriticalSection(&g_cs);
    off = g_off;
    LeaveCriticalSection(&g_cs);
    return local_ms() + off;
}

// A timer's length in words: 5분, 1시간, 1분 30초, 30초
// ---------------------------------------------------------------------------
// Days and times as this PC names them

// A server time as this PC names it. The server's milliseconds are UTC: g_off (how far this PC's clock is off) must not be taken
// from them, or an exact 0:00 reads as 23:59 of the day before on a PC a little behind.
static BOOL local_of(long long at, SYSTEMTIME *loc)
{
    SYSTEMTIME utc;
    FILETIME ft;
    ULARGE_INTEGER u;
    u.QuadPart = (unsigned long long)at * 10000ULL + 116444736000000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    return FileTimeToSystemTime(&ft, &utc) && SystemTimeToTzSpecificLocalTime(NULL, &utc, loc);
}

// A date as a day number (days since 1601), and back to 0:00 of it
static long long day_of(const SYSTEMTIME *loc)
{
    SYSTEMTIME d = *loc;
    FILETIME ft;
    ULARGE_INTEGER u;
    d.wHour = d.wMinute = d.wSecond = d.wMilliseconds = 0;
    if (!SystemTimeToFileTime(&d, &ft)) return 0;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)(u.QuadPart / 864000000000ULL);
}

static void day_date(long long day, SYSTEMTIME *out)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    u.QuadPart = (unsigned long long)day * 864000000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, out)) ZeroMemory(out, sizeof(*out));
}

static long long today_day(void)
{
    SYSTEMTIME st;
    return local_of(server_now(), &st) ? day_of(&st) : 0;
}

static void date_text(long long day, char *out /*[12]*/)
{
    SYSTEMTIME st;
    day_date(day, &st);
    snprintf(out, 12, "%04u-%02u-%02u", (unsigned)st.wYear % 10000u, (unsigned)st.wMonth % 100u, (unsigned)st.wDay % 100u);
}

static long long day_start(const char *date)
{
    SYSTEMTIME loc, utc;
    FILETIME ft;
    ULARGE_INTEGER u;
    int y = 0, m = 0, d = 0;
    if (sscanf(date, "%d-%d-%d", &y, &m, &d) != 3) return 0;
    ZeroMemory(&loc, sizeof(loc));
    loc.wYear = (WORD)y;
    loc.wMonth = (WORD)m;
    loc.wDay = (WORD)d;
    if (!TzSpecificLocalTimeToSystemTime(NULL, &loc, &utc) || !SystemTimeToFileTime(&utc, &ft)) return 0;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

// The k-th name of a comma-separated list
static void list_name(const WCHAR *list, int k, WCHAR *out, int cch)
{
    const WCHAR *p = list;
    int n;
    for (; k > 0 && p; --k) { p = wcschr(p, L','); if (p) ++p; }
    for (n = 0; p && p[n] && p[n] != L',' && n < cch - 1; ++n) out[n] = p[n];
    out[n] = 0;
}

// 오늘 / 내일 / 수요일 / 12/30: the day of `at`; how many days from today
static long long when_day(long long at, WCHAR *out, int cch)
{
    SYSTEMTIME st;
    long long diff;
    out[0] = 0;
    if (!local_of(at, &st)) return 0;
    diff = day_of(&st) - today_day();
    if (diff == 0) lstrcpynW(out, TX(T_CL_TODAY), cch);
    else if (diff == 1) lstrcpynW(out, TX(T_CL_TOMORROW), cch);
    else if (diff > 1 && diff < 7) list_name(TX(T_AL_WEEKDAYS), st.wDayOfWeek, out, cch);
    else _snwprintf(out, (size_t)cch, L"%d/%d", (int)st.wMonth, (int)st.wDay);
    out[cch - 1] = 0;
    return diff;
}

static void when_time(long long at, WCHAR *out, int cch)
{
    SYSTEMTIME st;
    if (local_of(at, &st)) _snwprintf(out, (size_t)cch, L"%02d:%02d", (int)st.wHour, (int)st.wMinute);
    else lstrcpynW(out, L"--:--", cch);
    out[cch - 1] = 0;
}

// `fmt` with the day and time of `at`
static void when_fmt(int text, long long at, WCHAR *out, int cch)
{
    WCHAR day[32], hm[16];
    when_day(at, day, 32);
    when_time(at, hm, 16);
    _snwprintf(out, (size_t)cch, TX(text), day, hm);
    out[cch - 1] = 0;
}

// The ring 오늘만 끄기 leaves out: the next regular one (0 = none)
static long long next_regular_ring(const ClItem *a, long long now)
{
    int k;
    for (k = 0; k < 3; ++k) if (a->fires[k] > now && a->fires[k] != a->snooze) return a->fires[k];
    return 0;
}

// The first ring once a pause or all-off ends at `end` (0 = none known)
static long long ring_after(const ClItem *a, long long end)
{
    int k;
    for (k = 0; k < 3; ++k) if (a->fires[k] && a->fires[k] >= end) return a->fires[k];
    for (k = 0; k < 3; ++k) if (a->base[k] && a->base[k] >= end) return a->base[k];   // (base is short: a long pause is past all of it)
    return 0;
}

static void problem_set(const WCHAR *s);

#define CL_PROOF_MS (8LL * 3600 * 1000)   // a 잠결 끄기 방지 alarm this close to its ring needs the phone's sums to turn off

// Locked as the server has it: on, and ringing, waiting for its awake check, or about to ring. This PC asks no sums, so it
// says where to do it instead of sending a change the server refuses.
static BOOL proof_row_locked(const ClItem *a, long long now)
{
    int k;
    if (!a->guard || !a->on) return FALSE;
    if (a->live > 0 || a->snooze > 0 || a->chk > 0) return TRUE;
    for (k = 0; k < 3; ++k) if (a->fires[k] > now - 1000 && a->fires[k] <= now + CL_PROOF_MS) return TRUE;
    return FALSE;
}

// TRUE when `a` is locked, after saying so
static BOOL proof_refuse(const ClItem *a)
{
    if (!a || !proof_row_locked(a, server_now())) return FALSE;
    problem_set(TX(T_AL_PROOF_PHONE));
    return TRUE;
}

// 오늘 끄기 (every ring before `off`) leaves this ring out: never a 잠결 끄기 방지 ring within 8 h
static BOOL all_off_covers(const ClItem *a, long long at, long long now, long long off)
{
    return off && at < off && !(a->guard && at - now <= CL_PROOF_MS);
}

// A 잠결 끄기 방지 ring that rings although 오늘 끄기 is on
static BOOL proof_through(const ClItem *a, long long at, long long now, long long off)
{
    return at > now && at < off && !all_off_covers(a, at, now, off);
}

static int row_line(const ClItem *a, long long now, long long off)
{
    if (a->timer || a->pending == PEND_NEW) return RL_NONE;
    if (a->snooze > now) return RL_SNOOZE;
    if (!a->on) return RL_NONE;
    if (a->pause > now) return RL_PAUSED;
    if (off && (a->days || a->at < off) && !proof_through(a, a->fires[0], now, off)) return RL_ALLOFF;
    if (a->days && a->nskips && a->skips[a->nskips - 1] > now) return RL_SKIPPED;
    if (a->days && next_regular_ring(a, now)) return RL_NEXT;
    return RL_NONE;
}

static BOOL row_paused(const ClItem *a) { return a->on && a->pause > server_now(); }

// 오늘만 끄기, 내일만 끄기, 수요일만 끄기: the button names the day of the ring at `at`
static void just_text(long long at, WCHAR *out, int cch)
{
    WCHAR day[32];
    long long diff = when_day(at, day, 32);
    if (diff == 0) lstrcpynW(out, TX(T_AQ_JUST_TODAY), cch);
    else if (diff == 1) lstrcpynW(out, TX(T_AQ_JUST_TOMORROW), cch);
    else _snwprintf(out, (size_t)cch, TX(T_AQ_JUST_DAY), day);
    out[cch - 1] = 0;
}

// The chip on a row's quiet line ("" = none)
static void line_chip(const ClItem *a, int line, WCHAR *out, int cch)
{
    out[0] = 0;
    if (line == RL_SNOOZE) { if (!a->hard) lstrcpynW(out, TX(T_AL_SKIP), cch); }
    else if (line == RL_PAUSED) lstrcpynW(out, TX(T_CL_OFFDAY_ON), cch);   // all off: no button on a row, it would turn every alarm on; the bar above the list has it
    else if (line == RL_SKIPPED) lstrcpynW(out, TX(T_CL_UNDO), cch);
    else if (line == RL_NEXT && !proof_row_locked(a, server_now())) just_text(next_regular_ring(a, server_now()), out, cch);
}

// The words on a row's quiet line. RL_SKIPPED: `top` = the ring left out (drawn struck through), `out` = the next one.
static void line_text(const ClItem *a, int line, WCHAR *top, WCHAR *out, int cch)
{
    long long now = server_now(), off = alarm_off_until(), at;
    WCHAR day[32], hm[16], when[64];
    top[0] = out[0] = 0;
    if (line == RL_SNOOZE) {
        when_time(a->snooze, hm, 16);
        _snwprintf(out, (size_t)cch, TX(T_AQ_SNZ_PENDING), hm);
    } else if (line == RL_PAUSED || line == RL_ALLOFF) {
        long long end = line == RL_PAUSED && a->pause > off ? a->pause : off;
        at = ring_after(a, end);
        if (at) {
            when_day(at, day, 32);
            when_time(at, hm, 16);
            _snwprintf(when, 64, L"%ls %ls", day, hm);
            when[63] = 0;
            _snwprintf(out, (size_t)cch, TX(T_AQ_PAUSED), when);
        } else {   // a one-time alarm whose day falls inside: it stays off
            when_day(end, day, 32);
            _snwprintf(out, (size_t)cch, TX(line == RL_ALLOFF ? T_AQ_OFF_BAR_DAY : T_AQ_PAUSED), day);
        }
    } else if (line == RL_SKIPPED) {
        int k;
        for (k = 0; k < a->nskips && a->skips[k] <= now; ++k) { }
        if (k < a->nskips) {
            when_day(a->skips[k], day, 32);
            when_time(a->skips[k], hm, 16);
            if (a->nskips - k > 1) _snwprintf(top, (size_t)cch, L"%ls %ls +%d", day, hm, a->nskips - k - 1);
            else _snwprintf(top, (size_t)cch, L"%ls %ls", day, hm);
            top[cch - 1] = 0;
        }
        at = next_regular_ring(a, now);
        if (at) when_fmt(T_AQ_NEXT_IS, at, out, cch);
    } else if (line == RL_NEXT) when_fmt(T_AQ_NEXT_IS, next_regular_ring(a, now), out, cch);
    out[cch - 1] = 0;
}

// The rings of this row turned off for today and still ahead, for the shelf (as server/alarms.html alMutedToday): a repeating
// alarm's left-out rings; a one-time alarm that is off while its time is still to come. Nothing is stored for it: an entry goes
// with its ring's time.
static int muted_today(const ClItem *a, long long now, long long *out /*[CL_SKIPS]*/)
{
    WCHAR day[32];
    int k, n = 0;
    if (a->timer || a->pending == PEND_NEW) return 0;
    if (!a->days) {
        if (!a->on && a->at > now && when_day(a->at, day, 32) == 0) out[n++] = a->at;
    } else if (a->on && a->pause <= now)
        for (k = 0; k < a->nskips; ++k) if (a->skips[k] > now && when_day(a->skips[k], day, 32) == 0) out[n++] = a->skips[k];
    return n;
}

// What the headline says: the next ring of all, and what its button does
typedef struct { int act, row; long long at, off; } Head;
static void head_info(Head *h)
{
    long long now = server_now(), off = alarm_off_until();
    int i, k;
    h->at = 0;
    h->row = -1;
    h->off = off;
    for (i = 0; i < g_nrows; ++i) {
        const ClItem *a = &g_rows[i];
        if (a->timer || (!a->on && a->snooze <= now) || a->pending == PEND_NEW) continue;
        for (k = 0; k < 3; ++k)
            if (a->fires[k] > now && !all_off_covers(a, a->fires[k], now, off)) {
                if (!h->at || a->fires[k] < h->at) { h->at = a->fires[k]; h->row = i; }
                break;
            }
    }
    h->act = off ? HA_ALLON : h->row < 0 || proof_row_locked(&g_rows[h->row], now) ? HA_NONE
           : g_rows[h->row].snooze != h->at ? HA_STOP : g_rows[h->row].hard ? HA_NONE : HA_SNZ;
}

// The bar with 되돌리기: what was done, and what rings next
static void toast_text(WCHAR *out, int cch)
{
    const ClItem *a = NULL;
    WCHAR day[32], hm[16], t[16];
    long long at = 0, now = server_now(), off = alarm_off_until();
    int i;
    out[0] = 0;
    for (i = 0; i < g_nrows; ++i) if (strcmp(g_rows[i].id, g_toast.id) == 0) a = &g_rows[i];
    if (a && !MultiByteToWideChar(CP_UTF8, 0, a->t, -1, t, 16)) t[0] = 0;
    switch (g_toast.kind) {
    case TK_DEL:
        lstrcpynW(out, TX(T_CL_DELETED), cch);
        break;
    case TK_SKIP:
        if (!a) break;
        if (!a->days) { lstrcpynW(out, TX(T_AL_ONCE_OFF), cch); break; }
        at = next_regular_ring(a, now);
        if (at) {
            when_day(at, day, 32);
            when_time(at, hm, 16);
            _snwprintf(out, (size_t)cch, TX(T_AQ_SKIP_BAR), t, day, hm);
        } else _snwprintf(out, (size_t)cch, TX(T_AL_OFF_DONE), t);
        break;
    case TK_PAUSE:
        if (!a) break;
        at = ring_after(a, a->pause);
        if (at) when_fmt(T_AQ_PAUSE_BAR, at, out, cch);
        else {
            when_day(a->pause, day, 32);
            _snwprintf(out, (size_t)cch, TX(T_AQ_PAUSED), day);
        }
        break;
    case TK_OFF:
        if (a) _snwprintf(out, (size_t)cch, TX(T_AL_OFF_DONE), t);
        break;
    case TK_ALLOFF:
        for (i = 0; i < g_nrows; ++i) {
            const ClItem *b = &g_rows[i];
            if (!b->timer && b->on && proof_through(b, b->fires[0], now, off) && (!at || b->fires[0] < at)) at = b->fires[0];
        }
        if (at) { when_fmt(T_AL_PROOF_RINGS, at, out, cch); break; }
        for (i = 0; i < g_nrows; ++i) {
            const ClItem *b = &g_rows[i];
            if (b->timer || !b->on) continue;
            {
                long long f = ring_after(b, off);
                if (f && (!at || f < at)) at = f;
            }
        }
        if (at) when_fmt(T_AQ_OFF_BAR, at, out, cch);
        else {
            when_day(off, day, 32);
            _snwprintf(out, (size_t)cch, TX(T_AQ_OFF_BAR_DAY), day);
        }
        break;
    default:
        break;
    }
    out[cch - 1] = 0;
}

static void length_text(double mins, WCHAR *out, int cch)
{
    long long secs = (long long)(mins * 60 + 0.5);
    WCHAR a[32], b[32];
    out[0] = 0;
    if (secs <= 0) return;
    if (secs % 3600 == 0) { _snwprintf(a, 32, TX(T_CL_HOUR_N), (int)(secs / 3600)); a[31] = 0; lstrcpynW(out, a, cch); return; }
    if (secs < 60) { _snwprintf(a, 32, TX(T_CL_SEC_N), (int)secs); a[31] = 0; lstrcpynW(out, a, cch); return; }
    _snwprintf(a, 32, TX(T_CL_MIN_N), (int)(secs / 60));
    a[31] = 0;
    if (secs % 60 == 0) { lstrcpynW(out, a, cch); return; }
    _snwprintf(b, 32, TX(T_CL_SEC_N), (int)(secs % 60));
    b[31] = 0;
    _snwprintf(out, (size_t)cch, L"%ls %ls", a, b);
    out[cch - 1] = 0;
}

// The countdown of a timer row: m:ss, h:mm:ss from an hour; its length while it is off or not answered yet; "끝났어요" at zero
static void left_text(const ClItem *a, WCHAR *out, int cch)
{
    long long ms, secs;
    if (!a->on || a->pending == PEND_NEW || a->at <= 0) { length_text(a->mins, out, cch); return; }
    ms = a->at - server_now();
    if (ms <= 0) { lstrcpynW(out, TX(T_CL_TIMER_DONE), cch); return; }
    secs = (ms + 999) / 1000;
    if (secs >= 3600) _snwprintf(out, (size_t)cch, L"%d:%02d:%02d", (int)(secs / 3600), (int)(secs / 60 % 60), (int)(secs % 60));
    else _snwprintf(out, (size_t)cch, L"%d:%02d", (int)(secs / 60), (int)(secs % 60));
    out[cch - 1] = 0;
}

// "7시간 12분 뒤에 울려요" from the server's next ring; FALSE: it will not (off, a timer, a skipped or silenced ring, none left)
static BOOL rings_text(const ClItem *a, long long now, WCHAR *out, int cch)
{
    WCHAR when[64] = L"", part[32];
    long long next = 0, until = alarm_off_until();
    long mins;
    int k, d, h;
    if (!a->on || a->timer) return FALSE;
    for (k = 0; k < 3 && !next; ++k) if (a->fires[k] > now && a->fires[k] != a->skip) next = a->fires[k];
    if (!next || (next < until && !proof_through(a, next, now, until))) return FALSE;
    mins = (long)((next - now + 59999) / 60000);
    if (mins < 1) mins = 1;
    d = (int)(mins / 1440);
    h = (int)(mins / 60 % 24);
    if (d) { _snwprintf(part, 32, TX(T_CL_DAY_N), d); part[31] = 0; wcscat(when, part); }
    if (h) { _snwprintf(part, 32, TX(T_CL_HOUR_N), h); part[31] = 0; if (when[0]) wcscat(when, L" "); wcscat(when, part); }
    if (mins % 60 && !d) { _snwprintf(part, 32, TX(T_CL_MIN_N), (int)(mins % 60)); part[31] = 0; if (when[0]) wcscat(when, L" "); wcscat(when, part); }
    _snwprintf(out, (size_t)cch, TX(T_CL_RINGS_IN), when);
    out[cch - 1] = 0;
    return TRUE;
}

static int next_pre(int v) { return v == 0 ? 15 : v == 15 ? 30 : v == 30 ? 60 : v == 60 ? 120 : 0; }
static int next_snz(int v) { return v < 10 ? 10 : v < 15 ? 15 : v < 20 ? 20 : v < 30 ? 30 : 5; }

// ---------------------------------------------------------------------------
// Layout: g_h holds every control with its rect; the rows draw from it

static void hit_add(int k, int i, int d, RECT r)
{
    if (g_nh < CL_HITS) { Hit *h = &g_h[g_nh++]; h->k = k; h->i = i; h->d = d; h->r = r; h->at = 0; }
}

// A text box's height grows with the text size setting (g_tsc scales the fonts, not the window): the label and its days line need it.
#define ST(v) ((int)(S(v) * g_tsc + 0.5))
static int row_closed_h(void) { return S(2 * AT_ROW_PAD) + ST(48); }   // an alarm row: 16 padding round a 48 px body (label and meta)
static int row_line_h(const ClItem *a) { return row_line(a, server_now(), alarm_off_until()) ? ST(40) : 0; }
static int row_open_extra(const ClItem *a) { return S(226) + S(42) + (a->timer ? 0 : S(42)) - (a->days ? 0 : S(42)) + (a->has_tone ? S(42) + S(86) : 0); }

static BOOL has_field(void) { return g_tab == TAB_TIMER || g_tab == TAB_WORLD; }   // an alarm is added by its button, the stopwatch has nothing to type

static void place_children(void)
{
    if (!g_win) return;
    if (g_ed_new && !has_field()) ShowWindow(g_ed_new, SW_HIDE);
    else if (g_ed_new) SetWindowPos(g_ed_new, NULL, L.field.left + S(14), L.field.top + (L.field.bottom - L.field.top - g_lh) / 2,
                               L.field.right - L.field.left - S(28), g_lh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ---------------------------------------------------------------------------
// The world clock's zones. Windows' own ICU (icu.dll, Windows 10 1903 on) knows every IANA zone: its offset at a moment, its name, the list.
// Without it a city's time shows "--:--" and the search offers a short list; the cities themselves are the account's and are kept all the same.

typedef void *(__cdecl *UcalOpenFn)(const WCHAR *, int, const char *, int, int *);
typedef void (__cdecl *UcalCloseFn)(void *);
typedef void (__cdecl *UcalSetFn)(void *, double, int *);
typedef int (__cdecl *UcalGetFn)(const void *, int, int *);
typedef void *(__cdecl *UcalZonesFn)(int *);
typedef const char *(__cdecl *UenumNextFn)(void *, int *, int *);
typedef void (__cdecl *UenumCloseFn)(void *);
typedef int (__cdecl *UcalNameFn)(const void *, int, const char *, WCHAR *, int, int *);
static struct {
    BOOL tried, ok;
    UcalOpenFn open;
    UcalCloseFn close;
    UcalSetFn set;
    UcalGetFn get;
    UcalZonesFn zones;
    UenumNextFn next;
    UenumCloseFn eclose;
    UcalNameFn name;
} g_icu;
static BOOL g_icu_off_test;   // tools/clock_preview.c: pretend ICU is missing

static BOOL icu_load(void)
{
    HMODULE m;
    FARPROC f[8];
    if (g_icu_off_test) return FALSE;
    if (g_icu.tried) return g_icu.ok;
    g_icu.tried = TRUE;
    m = LoadLibraryExW(L"icu.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);   // stays loaded: the window asks every second
    if (!m) return FALSE;
    f[0] = GetProcAddress(m, "ucal_open");
    f[1] = GetProcAddress(m, "ucal_close");
    f[2] = GetProcAddress(m, "ucal_setMillis");
    f[3] = GetProcAddress(m, "ucal_get");
    f[4] = GetProcAddress(m, "ucal_openTimeZones");
    f[5] = GetProcAddress(m, "uenum_next");
    f[6] = GetProcAddress(m, "uenum_close");
    f[7] = GetProcAddress(m, "ucal_getTimeZoneDisplayName");
    if (!f[0] || !f[1] || !f[2] || !f[3] || !f[4] || !f[5] || !f[6] || !f[7]) return FALSE;
    CopyMemory(&g_icu.open, &f[0], sizeof(FARPROC));
    CopyMemory(&g_icu.close, &f[1], sizeof(FARPROC));
    CopyMemory(&g_icu.set, &f[2], sizeof(FARPROC));
    CopyMemory(&g_icu.get, &f[3], sizeof(FARPROC));
    CopyMemory(&g_icu.zones, &f[4], sizeof(FARPROC));
    CopyMemory(&g_icu.next, &f[5], sizeof(FARPROC));
    CopyMemory(&g_icu.eclose, &f[6], sizeof(FARPROC));
    CopyMemory(&g_icu.name, &f[7], sizeof(FARPROC));
    g_icu.ok = TRUE;
    return TRUE;
}

static void zone_wide(const char *zone, WCHAR *w, int cch)
{
    int i;
    for (i = 0; zone[i] && i < cch - 1; ++i) w[i] = (unsigned char)zone[i];
    w[i] = 0;
}

static void *zone_cal(const char *zone, const char *locale)
{
    WCHAR w[48];
    int st = 0;
    void *c;
    if (!icu_load()) return NULL;
    zone_wide(zone, w, 48);
    c = g_icu.open(w, -1, locale, 0, &st);
    if (c && st > 0) { g_icu.close(c); return NULL; }
    return c;
}

// The UTC offset in minutes of an IANA zone at `ms`; FALSE without ICU.
static BOOL zone_offset(const char *zone, long long ms, int *offmin)
{
    int st = 0, off;
    void *c = zone_cal(zone, "en");
    if (!c) return FALSE;
    g_icu.set(c, (double)ms, &st);
    off = g_icu.get(c, 15, &st) + g_icu.get(c, 16, &st);   // UCAL_ZONE_OFFSET + UCAL_DST_OFFSET, ms
    g_icu.close(c);
    if (st > 0) return FALSE;
    *offmin = off / 60000;
    return TRUE;
}

// This PC's offset from UTC in minutes, by Windows' own zone
static int g_loff_test = 1 << 30;   // tools/clock_preview.c: this PC's offset, minutes

static int local_offset(void)
{
    if (g_loff_test != (1 << 30)) return g_loff_test;
    TIME_ZONE_INFORMATION z;
    DWORD id = GetTimeZoneInformation(&z);
    LONG bias = z.Bias + (id == TIME_ZONE_ID_DAYLIGHT ? z.DaylightBias : z.StandardBias);
    return (int)-bias;
}

static const char *const ZONE_REGIONS[] = {"Africa/", "America/", "Antarctica/", "Asia/", "Atlantic/", "Australia/", "Europe/", "Indian/", "Pacific/"};
// the search's pool without ICU
static const char *const ZONE_FALLBACK[] = {"Asia/Seoul", "Asia/Tokyo", "Asia/Shanghai", "Asia/Hong_Kong", "Asia/Singapore", "Asia/Bangkok", "Asia/Kolkata", "Asia/Dubai",
    "Europe/London", "Europe/Paris", "Europe/Berlin", "Europe/Madrid", "Europe/Rome", "Europe/Moscow", "Europe/Istanbul", "America/New_York", "America/Chicago",
    "America/Denver", "America/Los_Angeles", "America/Toronto", "America/Sao_Paulo", "America/Mexico_City", "Africa/Cairo", "Africa/Johannesburg",
    "Australia/Sydney", "Pacific/Auckland", "Pacific/Honolulu", "UTC"};
#define CL_ZONES 700
static ClZone *g_zlist;
static int g_nzlist;

// The zones a search may find: a city of a region (Asia/Tokyo) and UTC, sorted by ICU
static void zones_load(void)
{
    int st = 0, n, k;
    void *e;
    if (g_zlist) return;
    g_nzlist = 0;
    g_zlist = (ClZone *)calloc(CL_ZONES, sizeof(ClZone));
    if (!g_zlist) return;
    if (icu_load() && (e = g_icu.zones(&st)) != NULL && st <= 0) {
        const char *id;
        while (g_nzlist < CL_ZONES - 1 && (id = g_icu.next(e, &n, &st)) != NULL) {
            for (k = 0; k < (int)(sizeof(ZONE_REGIONS) / sizeof(ZONE_REGIONS[0])); ++k) {
                size_t rl = strlen(ZONE_REGIONS[k]);
                if (strncmp(id, ZONE_REGIONS[k], rl) == 0 && !strchr(id + rl, '/') && strlen(id) < sizeof(ClZone)) {
                    snprintf(g_zlist[g_nzlist++], sizeof(ClZone), "%s", id);
                    break;
                }
            }
        }
        g_icu.eclose(e);
        snprintf(g_zlist[g_nzlist++], sizeof(ClZone), "UTC");
    }
    if (!g_nzlist)
        for (k = 0; k < (int)(sizeof(ZONE_FALLBACK) / sizeof(ZONE_FALLBACK[0])); ++k) snprintf(g_zlist[g_nzlist++], sizeof(ClZone), "%s", ZONE_FALLBACK[k]);
}

// "Asia/Ho_Chi_Minh" -> "Ho Chi Minh"
static void city_name(const char *zone, WCHAR *out, int cch)
{
    const char *c = strrchr(zone, '/');
    int i;
    c = c ? c + 1 : zone;
    for (i = 0; c[i] && i < cch - 1; ++i) out[i] = c[i] == '_' ? L' ' : (unsigned char)c[i];
    out[i] = 0;
}

static void lower_w(WCHAR *s) { CharLowerBuffW(s, (DWORD)lstrlenW(s)); }

// the zone's own name in the window's language ("한국 표준시"), lower case
static void zone_own_name(const char *zone, WCHAR *out, int cch)
{
    int st = 0;
    void *c;
    out[0] = 0;
    c = zone_cal(zone, g_cfg.secretary_lang == 2 ? "en" : g_cfg.secretary_lang == 3 ? "ja" : "ko");
    if (!c) return;
    g_icu.name(c, 0, g_cfg.secretary_lang == 2 ? "en" : g_cfg.secretary_lang == 3 ? "ja" : "ko", out, cch, &st);   // UCAL_STANDARD
    g_icu.close(c);
    if (st > 0) out[0] = 0;
    out[cch - 1] = 0;
    lower_w(out);
}

#define CL_FOUND 8
static ClZone g_found[CL_FOUND];
static int g_nfound;
static BOOL g_wq_on;   // something is typed in the search field
static WCHAR g_wq_last[80];   // the words the results are for

static BOOL city_have(const char *zone)
{
    int i;
    for (i = 0; i < g_ncshow; ++i) if (strcmp(g_cshow[i], zone) == 0) return TRUE;
    return FALSE;
}

// The zones whose city, id or own name holds what was typed and that are not in the list yet; the city's start first. Reads the field.
static void world_search(void)
{
    WCHAR q[80], name[64], id[64], zn[80];
    int i, i2, nfirst = 0;
    ClZone rest[CL_FOUND];
    int nrest = 0;
    size_t len;
    g_nfound = 0;
    g_wq_on = FALSE;
    if (g_tab != TAB_WORLD || !g_ed_new) return;
    GetWindowTextW(g_ed_new, q, 80);
    lstrcpynW(g_wq_last, q, 80);
    {   // trim, lower, '_' -> ' '
        WCHAR *s = q;
        size_t n;
        while (*s == L' ' || *s == L'\t') ++s;
        n = wcslen(s);
        while (n && (s[n - 1] == L' ' || s[n - 1] == L'\t')) s[--n] = 0;
        if (s != q) memmove(q, s, (n + 1) * sizeof(WCHAR));
        for (i = 0; q[i]; ++i) if (q[i] == L'_') q[i] = L' ';
        lower_w(q);
    }
    len = wcslen(q);
    if (!len) return;
    g_wq_on = TRUE;
    zones_load();
    for (i = 0; i < g_nzlist && nfirst < CL_FOUND; ++i) {
        if (city_have(g_zlist[i])) continue;
        city_name(g_zlist[i], name, 64);
        lower_w(name);
        zone_wide(g_zlist[i], id, 64);
        for (i2 = 0; id[i2]; ++i2) if (id[i2] == L'_') id[i2] = L' ';
        lower_w(id);
        if (wcsncmp(name, q, len) == 0) { snprintf(g_found[nfirst++], sizeof(ClZone), "%s", g_zlist[i]); continue; }
        if (nrest >= CL_FOUND) continue;
        if (wcsstr(id, q)) { snprintf(rest[nrest++], sizeof(ClZone), "%s", g_zlist[i]); continue; }
        zone_own_name(g_zlist[i], zn, 80);
        if (zn[0] && wcsstr(zn, q)) snprintf(rest[nrest++], sizeof(ClZone), "%s", g_zlist[i]);
    }
    g_nfound = nfirst;
    for (i = 0; i < nrest && g_nfound < CL_FOUND; ++i) memcpy(g_found[g_nfound++], rest[i], sizeof(ClZone));
}

// a key in the field: the search runs again only when the words changed
static void world_search_changed(void)
{
    WCHAR now[80];
    if (!g_ed_new) return;
    GetWindowTextW(g_ed_new, now, 80);
    if (wcscmp(now, g_wq_last) == 0) return;
    lstrcpynW(g_wq_last, now, 80);
    world_search();
}

static long long fdiv_ll(long long a, long long b) { return a / b - ((a % b != 0 && (a < 0) != (b < 0)) ? 1 : 0); }

static BOOL g_h24 = TRUE;   // this PC's clock face (the system's 24-hour setting)

// "15:05", "오후 3:05" for UTC ms shifted by an offset
static void world_time(long long utc_ms, int offmin, WCHAR *out, int cch)
{
    long long m = fdiv_ll(utc_ms + (long long)offmin * 60000, 60000);
    int mod = (int)(m - fdiv_ll(m, 1440) * 1440), h = mod / 60, mi = mod % 60;
    if (g_h24) _snwprintf(out, (size_t)cch, L"%02d:%02d", h, mi);
    else _snwprintf(out, (size_t)cch, L"%ls %d:%02d", TX(h < 12 ? T_CL_AM : T_CL_PM), h % 12 == 0 ? 12 : h % 12, mi);
    out[cch - 1] = 0;
}

static void utc_text(int offmin, WCHAR *out, int cch)
{
    int a = offmin < 0 ? -offmin : offmin;
    if (a % 60) _snwprintf(out, (size_t)cch, L"UTC%lc%d:%02d", offmin < 0 ? L'-' : L'+', a / 60, a % 60);
    else _snwprintf(out, (size_t)cch, L"UTC%lc%d", offmin < 0 ? L'-' : L'+', a / 60);
    out[cch - 1] = 0;
}

// "오늘 · UTC+9 · 여기보다 +1시간": the day against here, the offset and the hours from here
static void world_sub(long long utc_ms, int offmin, BOOL here, WCHAR *out, int cch)
{
    int mine = local_offset(), dn;
    WCHAR u[24], hrs[24], hf[64];
    dn = (int)(fdiv_ll(utc_ms + (long long)offmin * 60000, 86400000LL) - fdiv_ll(utc_ms + (long long)mine * 60000, 86400000LL));
    utc_text(offmin, u, 24);
    _snwprintf(out, (size_t)cch, L"%ls \u00b7 %ls", TX(dn == 0 ? T_CL_TODAY : dn > 0 ? T_CL_TOMORROW : T_CL_YESTERDAY), u);
    if (!here && offmin != mine) {
        int d = offmin - mine, a = d < 0 ? -d : d;
        if (a % 60) _snwprintf(hrs, 24, L"%lc%d:%02d", d < 0 ? L'-' : L'+', a / 60, a % 60);
        else _snwprintf(hrs, 24, L"%lc%d", d < 0 ? L'-' : L'+', a / 60);
        hrs[23] = 0;
        _snwprintf(hf, 64, TX(T_CL_HOURS_FROM), hrs);
        hf[63] = 0;
        _snwprintf(out + wcslen(out), (size_t)cch - wcslen(out), L" \u00b7 %ls", hf);
    }
    out[cch - 1] = 0;
}

static int world_rows(void) { return g_wq_on ? g_nfound : 1 + g_ncshow; }
static int world_row_h(void) { return S(72); }

static void layout(void)
{
    RECT cl;
    int i, y, side, gap, bar_h = S(AT_BTN_H), top;
    if (!g_win) return;
    GetClientRect(g_win, &cl);
    L.W = cl.right;
    L.H = cl.bottom;
    L.head_h = S(56);
    L.tabs_y = S(10);   // the tabs stand in the header row, where a title would be
    L.quick_y = L.head_h;
    if (g_tab == TAB_TIMER) L.head_h += S(48);
    if (g_tab == TAB_ALARM) L.head_h += ST(56);   // the headline: the next alarm
    L.undo_on = g_toast.kind != TK_NONE;
    L.sw_y = L.head_h;
    if (g_tab == TAB_SW) L.head_h += S(148);
    if (has_field()) {
        L.field = R(S(12), L.H - S(12) - bar_h, L.W - S(12) - S(AT_BTN_H + 4), L.H - S(12));
        L.send = R(L.W - S(12) - S(AT_BTN_H), L.H - S(12) - S(AT_BTN_H), L.W - S(12), L.H - S(12));
        L.send.top = L.field.top + (bar_h - S(AT_BTN_H)) / 2;
        L.send.bottom = L.send.top + S(AT_BTN_H);
        top = L.field.top - S(8);
    } else {
        L.field = R(0, 0, 0, 0);
        L.send = R(0, 0, 0, 0);
        top = L.H - (g_tab == TAB_ALARM ? S(68) : S(8));
    }
    if (L.undo_on) { L.undo = R(S(12), top - ST(48), L.W - S(12), top); top = L.undo.top - S(4); }
    else L.undo = R(0, 0, 0, 0);
    if (g_problem[0] || g_note[0]) top -= S(26);
    L.list_t = L.head_h;
    L.list_b = top;
    g_nh = 0;
    side = S(12);
    gap = S(8);
    hit_add(H_CLOSE, 0, 0, R(L.W - S(48), S(8), L.W - S(48) + S(40), S(48)));
    {
        int t, tw = (L.W - S(8) - S(52)) / CL_TABS;
        for (t = 0; t < CL_TABS; ++t) hit_add(H_TAB, 0, t, R(S(8) + t * tw, L.tabs_y, S(8) + (t + 1) * tw, L.tabs_y + S(38)));
    }
    if (g_tab == TAB_TIMER) {
        int q, qw = (L.W - 2 * S(12) - (CL_QUICKS - 1) * S(6)) / CL_QUICKS;
        for (q = 0; q < CL_QUICKS; ++q) hit_add(H_QUICK, 0, q, R(S(12) + q * (qw + S(6)), L.quick_y + S(4), S(12) + q * (qw + S(6)) + qw, L.quick_y + S(40)));
    }
    if (g_tab == TAB_ALARM && g_pick.on) {   // 날짜 고르기 covers the list until a day is chosen
        SYSTEMTIME now_st, first;
        long long today = today_day(), d0, d;
        int m, col, cw = (L.W - 2 * S(12)) / 7, gy = S(56) + ST(96);
        day_date(today, &now_st);
        m = (int)now_st.wMonth - 1 + g_pick.month;
        first = now_st;
        first.wYear = (WORD)(now_st.wYear + m / 12);
        first.wMonth = (WORD)(m % 12 + 1);
        first.wDay = 1;
        d0 = day_of(&first);
        day_date(d0, &first);
        col = (first.wDayOfWeek + 6) % 7;   // Monday first
        hit_add(H_PICKPREV, 0, 0, R(S(12), S(56) + ST(28), S(12) + ST(44), S(56) + ST(64)));
        hit_add(H_PICKNEXT, 0, 0, R(L.W - S(12) - ST(44), S(56) + ST(28), L.W - S(12), S(56) + ST(64)));
        for (d = 0; d < 31; ++d) {
            SYSTEMTIME s;
            int cell = col + (int)d, x = S(12) + (cell % 7) * cw, y0 = gy + (cell / 7) * ST(40);
            day_date(d0 + d, &s);
            if (s.wMonth != first.wMonth) break;
            if (d0 + d > today && d0 + d <= today + CL_PAUSE_DAYS) hit_add(H_PICKDAY, 0, (int)(d0 + d - today), R(x + S(2), y0, x + cw - S(2), y0 + ST(36)));
        }
        hit_add(H_PICKCANCEL, 0, 0, R(S(12), L.H - S(12) - S(AT_BTN_H), L.W - S(12), L.H - S(12)));
        L.list_b = L.list_t;
        L.nvis = 0;
        L.content_h = L.scroll_max = g_scroll = 0;
        return;
    }
    if (g_tab == TAB_ALARM) {
        Head hd;
        head_info(&hd);
        if (hd.act != HA_NONE) {
            hit_add(H_HEAD, hd.row < 0 ? 0 : hd.row, hd.act, R(L.W - S(12) - ST(112), L.quick_y + ST(10), L.W - S(12), L.quick_y + ST(46)));
            g_h[g_nh - 1].at = hd.at;
        }
    }
    if (g_tab == TAB_SW) {
        int bw = S(132), bh = S(44), by = L.sw_y + S(88), cx = L.W / 2;
        hit_add(H_SWSIDE, 0, 0, R(cx - S(10) - bw, by, cx - S(10), by + bh));
        hit_add(H_SWMAIN, 0, 0, R(cx + S(10), by, cx + S(10) + bw, by + bh));
    }
    L.nvis = 0;
    y = L.list_t + S(4) - g_scroll;
    L.shelf = R(0, 0, 0, 0);
    if (g_tab == TAB_ALARM && !g_new_on && !alarm_off_until()) {   // 오늘 꺼 둔 알람, first in the list (all off has its own 다시 켜기 above)
        long long now = server_now(), at[CL_SKIPS];
        struct { long long at; int i, k; } ring[CL_MAX * 2];
        int j, k, n, rows = 0, top = y;
        for (i = 0; i < g_nrows; ++i) {
            n = muted_today(&g_rows[i], now, at);
            for (k = 0; k < n && rows < CL_MAX * 2; ++k, ++rows) {   // by ring time, as the phone and the web page
                for (j = rows; j > 0 && ring[j - 1].at > at[k]; --j) ring[j] = ring[j - 1];
                ring[j].at = at[k];
                ring[j].i = i;
                ring[j].k = k;
            }
        }
        for (j = 0; j < rows; ++j) {
            int ry = top + ST(32) + j * ST(44);
            hit_add(H_BACK, ring[j].i, ring[j].k, R(L.W - side - S(8) - ST(132), ry + ST(4), L.W - side - S(8), ry + ST(40)));
            g_h[g_nh - 1].at = ring[j].at;
        }
        if (rows) {
            L.shelf = R(side, top, L.W - side, top + ST(36) + rows * ST(44));
            y = L.shelf.bottom + gap;
        }
    }
    int rtop = -1, rbot = 0;   // the just-opened row, in content pixels
    if (g_tab == TAB_ALARM) {
        RECT bar = R(side, L.H - S(12) - S(AT_BTN_H), L.W - side, L.H - S(12));
        if (!g_new_on) {   // 모든 알람 끄기 beside 알람 추가
            int mid = L.W / 2;
            hit_add(H_OFFDAY, 0, 0, R(bar.left, bar.top, mid - S(4), bar.bottom));
            bar.left = mid + S(4);
        }
        if (g_new_on) {
            int mid = L.W / 2, u, d, x = side + S(14), cw = (L.W - 2 * x - 6 * S(6)) / 7;
            hit_add(H_NEWCANCEL, 0, 0, R(bar.left, bar.top, mid - S(4), bar.bottom));
            bar.left = mid + S(4);
            for (u = 0; u < 2; ++u) {
                int l = u ? mid + S(10) : mid - S(10) - S(84);
                hit_add(H_NEWSTEP, u, 1, R(l, y + S(6), l + S(84), y + S(36)));
                hit_add(H_NEWNUM, u, 0, R(l, y + S(36), l + S(84), y + S(88)));
                hit_add(H_NEWSTEP, u, -1, R(l, y + S(88), l + S(84), y + S(118)));
            }
            for (d = 0; d < 7; ++d) hit_add(H_NEWDAY, 0, d, R(x + d * (cw + S(6)), y + S(126), x + d * (cw + S(6)) + cw, y + S(162)));
            {
                static const int PRESET[] = {127, 31, 96};
                int third = (L.W - 2 * x - 2 * S(8)) / 3;
                for (d = 0; d < 3; ++d) hit_add(H_NEWPRESET, 0, PRESET[d], R(x + d * (third + S(8)), y + S(170), x + d * (third + S(8)) + third, y + S(204)));
            }
            y += S(216) + gap;
        }
        hit_add(H_ADD, 0, 0, bar);
    }
    for (i = 0; i < g_nrows; ++i) {
        const ClItem *a = &g_rows[i];
        BOOL open = !a->timer && strcmp(a->id, g_open_id) == 0;
        if (g_tab >= TAB_SW || a->timer != (g_tab == TAB_TIMER)) continue;
        ++L.nvis;
        int line = row_line(a, server_now(), alarm_off_until()), lh = row_line_h(a);
        int h = row_closed_h() + lh + (open ? row_open_extra(a) : 0);
        RECT card = R(side, y, L.W - side, y + h);
        int ty = y + S(AT_ROW_PAD);
        hit_add(H_ROW, i, 0, card);
        if (g_reveal[0] && strcmp(a->id, g_reveal) == 0) { rtop = y + g_scroll - L.list_t; rbot = rtop + h; }
        hit_add(H_TIME, i, 0, R(card.left + S(AT_ROW_PAD), ty, card.left + S(132), ty + ST(48)));
        hit_add(H_LABEL, i, 0, R(card.left + S(136), ty, card.right - (a->timer ? ST(76) + S(AT_ROW_PAD) + S(8) : S(78)), ty + ST(26)));
        if (a->timer) hit_add(H_DEL, i, 0, R(card.right - S(AT_ROW_PAD) - ST(76), ty + S(6), card.right - S(AT_ROW_PAD), ty + S(42)));   // 취소: 캔슬 in Japanese is the longest
        else hit_add(H_SW, i, 0, R(card.right - S(AT_ROW_PAD) - S(54), ty + S(6), card.right - S(AT_ROW_PAD), ty + S(42)));
        {
            WCHAR chip[64];
            line_chip(a, line, chip, 64);
            if (chip[0]) {
                hit_add(H_QUIET, i, line, R(card.right - S(AT_ROW_PAD) - ST(132), ty + ST(52), card.right - S(AT_ROW_PAD), ty + ST(88)));
                g_h[g_nh - 1].at = line == RL_NEXT ? next_regular_ring(a, server_now()) : line == RL_SNOOZE ? a->snooze : 0;
            }
        }
        if (open) {
            int x = card.left + S(14), yy = y + row_closed_h() + lh + S(4);
            if (!a->timer) {
                int d, cw = (card.right - card.left - S(28) - 6 * S(6)) / 7;
                for (d = 0; d < 7; ++d) hit_add(H_DAY, i, d, R(x + d * (cw + S(6)), yy, x + d * (cw + S(6)) + cw, yy + S(36)));
                yy += S(46);
                {
                    static const int PRESET[] = {127, 31, 96};
                    int third = (card.right - card.left - S(28) - 2 * S(8)) / 3;
                    for (d = 0; d < 3; ++d) hit_add(H_PRESET, i, PRESET[d], R(x + d * (third + S(8)), yy, x + d * (third + S(8)) + third, yy + S(34)));
                    yy += S(42);
                }
                {
                    int half = (card.right - card.left - S(28) - S(8)) / 2;
                    hit_add(H_HARD, i, 0, R(x, yy, x + half, yy + S(34)));
                    hit_add(H_PRE, i, 0, R(x + half + S(8), yy, x + 2 * half + S(8), yy + S(34)));
                    yy += S(42);
                    if (!a->timer) {
                        hit_add(H_GUARD, i, 0, R(x, yy, x + 2 * half + S(8), yy + S(34)));
                        yy += S(42);
                    }
                    if (!a->guard) hit_add(H_SNZ, i, 0, R(x, yy, x + half, yy + S(34)));
                    hit_add(H_DEL, i, 0, R(a->guard ? x : x + half + S(8), yy, x + 2 * half + S(8), yy + S(34)));
                    yy += S(42);
                    if (a->days) {
                        hit_add(H_HOL, i, 0, R(x, yy, x + 2 * half + S(8), yy + S(34)));
                        yy += S(42);
                    }
                    if (a->has_tone) {
                        int third = (2 * half + S(8) - 2 * S(8)) / 3, full = 2 * half + S(8);
                        hit_add(H_TONE, i, 0, R(x, yy, x + full - S(112) - S(8), yy + S(34)));
                        hit_add(H_TOFF, i, 0, R(x + full - S(112), yy, x + full, yy + S(34)));
                        yy += S(42);
                        hit_add(H_WF, i, 0, R(x, yy, x + full, yy + S(74)));
                        yy += S(86);
                        hit_add(H_TS, i, 0, R(x, yy, x + third, yy + S(34)));
                        hit_add(H_TE, i, 0, R(x + third + S(8), yy, x + 2 * third + S(8), yy + S(34)));
                        hit_add(H_TPLAY, i, 0, R(x + 2 * third + 2 * S(8), yy, x + full, yy + S(34)));
                    } else hit_add(H_TONE, i, 0, R(x, yy, x + 2 * half + S(8), yy + S(34)));
                }
            }
        }
        y += h + gap;
    }
    if (g_tab == TAB_WORLD) {
        int n = world_rows(), r, rh = world_row_h();
        for (r = 0; r < n; ++r) {
            int ry = y + r * (rh + S(6));
            if (g_wq_on) hit_add(H_CITYADD, r, 0, R(side, ry, L.W - side, ry + rh));
            else if (r > 0) hit_add(H_CITYDEL, r - 1, 0, R(L.W - side - S(72), ry + rh - S(36), L.W - side - S(8), ry + rh - S(4)));
        }
        L.nvis = n;
        y += n * (rh + S(6)) + (!g_wq_on && !g_ncshow ? S(60) : g_wq_on && !n ? S(44) : 0);
    }
    if (g_tab == TAB_SW) { L.nvis = g_swv.nlaps; y += g_swv.nlaps * S(44) + S(4); }   // the laps, drawn by draw_laps
    L.content_h = y + g_scroll - L.list_t;
    L.scroll_max = L.content_h - (L.list_b - L.list_t);
    if (L.scroll_max < 0) L.scroll_max = 0;
    if (g_scroll > L.scroll_max) { g_scroll = L.scroll_max; layout(); return; }
    g_reveal[0] = 0;
    if (rtop >= 0) {   // the least scroll that shows it whole; taller than the list: its top
        int view = L.list_b - L.list_t, want = g_scroll;
        if (rbot - want > view) want = rbot - view;
        if (rtop - want < 0) want = rtop;
        if (want > L.scroll_max) want = L.scroll_max;
        if (want != g_scroll) { g_scroll = want; layout(); return; }
    }
    if (L.undo_on) hit_add(H_UNDO, 0, 0, L.undo);
    if (has_field()) hit_add(H_SEND, 0, 0, L.send);
    place_children();
}

static const Hit *hit_at(int x, int y)
{
    int i;
    for (i = g_nh - 1; i >= 0; --i) {
        if (!in_rect(&g_h[i].r, x, y)) continue;
        if ((g_h[i].k == H_ROW || g_h[i].k == H_TIME || g_h[i].k == H_LABEL || g_h[i].k == H_SW) && (y < L.list_t || y >= L.list_b)) continue;
        if ((g_h[i].k >= H_DAY && g_h[i].k <= H_DEL) && (y < L.list_t || y >= L.list_b)) continue;
        if (g_h[i].k >= H_NEWSTEP && g_h[i].k <= H_NEWPRESET && (y < L.list_t || y >= L.list_b)) continue;
        if ((g_h[i].k == H_CITYDEL || g_h[i].k == H_CITYADD || g_h[i].k == H_BACK) && (y < L.list_t || y >= L.list_b)) continue;
        return &g_h[i];
    }
    return NULL;
}

// The stopwatch's digits move every 30 ms while it runs and the tab is shown; nothing ticks otherwise.
static void frame_sync(void)
{
    BOOL want = g_win && g_tab == TAB_SW && g_swv.on;
    if (want && !g_frame_on) { SetTimer(g_win, CL_TM_FRAME, 30, NULL); g_frame_on = TRUE; }
    else if (!want && g_frame_on) { if (g_win) KillTimer(g_win, CL_TM_FRAME); g_frame_on = FALSE; }
}

static void relayout(void)
{
    layout();
    frame_sync();
    if (g_win) InvalidateRect(g_win, NULL, FALSE);
}

// ---------------------------------------------------------------------------
// Paint

static void ptext(GpGraphics *g, GpSolidFill *br, GpFont *f, GpStringFormat *fmt, const WCHAR *s, RECT r, unsigned int col)
{
    aimon_draw_drawtext(g, br, f, fmt, s, &r, col);
}

static void circle(GpGraphics *g, GpSolidFill *br, double cx, double cy, double r, unsigned int col)
{
    GdipSetSolidFillColor(br, col);
    GdipFillEllipse(g, (GpBrush *)br, (REAL)(cx - r), (REAL)(cy - r), (REAL)(r * 2), (REAL)(r * 2));
}

static void draw_chip(GpGraphics *g, GpSolidFill *br, RECT r, const WCHAR *text, BOOL hot, BOOL lit, BOOL bad)
{
    unsigned int fill = bad ? P.bad_soft : lit ? P.acc_soft : P.surface;
    aimon_draw_fillrr(g, br, &r, S(AT_R_CTRL), hot ? over(fill, P.press) : fill);
    if (P.hc) aimon_draw_strokerr(g, &r, S(AT_R_CTRL), 1, P.ink);
    ptext(g, br, f_chip, sf_center, text, r, bad ? P.bad : lit ? P.acc : P.ink2);
}

static BOOL is_hot(const Hit *h) { return g_hover.k == h->k && g_hover.i == h->i && g_hover.d == h->d; }

static void draw_switch(GpGraphics *g, GpSolidFill *br, RECT r, BOOL on, BOOL hot)
{
    int w = S(46), h = S(26), x = (r.left + r.right - w) / 2, y = (r.top + r.bottom - h) / 2;
    RECT t = R(x, y, x + w, y + h);
    aimon_draw_fillrr(g, br, &t, h / 2, on ? P.acc : over(P.surface, P.line));
    if (!on && P.hc) aimon_draw_strokerr(g, &t, h / 2, 1, P.ink);
    circle(g, br, on ? x + w - h / 2.0 : x + h / 2.0, y + h / 2.0, h / 2.0 - S(3), on ? P.acc_ink : (hot ? P.ink2 : P.surface));
}

// m:ss.cc, h:mm:ss.cc from an hour
static void sw_format(long long ms, WCHAR *out, int cch)
{
    long long cs = (ms < 0 ? 0 : ms) / 10, sec = cs / 100;
    if (sec >= 3600) _snwprintf(out, (size_t)cch, L"%d:%02d:%02d.%02d", (int)(sec / 3600), (int)(sec / 60 % 60), (int)(sec % 60), (int)(cs % 100));
    else _snwprintf(out, (size_t)cch, L"%d:%02d.%02d", (int)(sec / 60), (int)(sec % 60), (int)(cs % 100));
    out[cch - 1] = 0;
}

// the left button: 랩 while it runs, 초기화 while it stands; dim when it has nothing to do
static BOOL sw_side_enabled(void) { return g_swv.on ? g_swv.nlaps < CL_LAPS : (g_swv.acc || g_swv.nlaps); }

static void draw_laps(GpGraphics *g, GpSolidFill *br)
{
    int i, n = g_swv.nlaps, y;
    long long best = -1, worst = -1;
    if (g_tab != TAB_SW || !n) return;
    if (n > 2)
        for (i = 0; i < n; ++i) {
            long long sp = g_swv.laps[i] - (i ? g_swv.laps[i - 1] : 0);
            if (best < 0 || sp < best) best = sp;
            if (worst < 0 || sp > worst) worst = sp;
        }
    y = L.list_t + S(4) - g_scroll;
    for (i = n - 1; i >= 0; --i, y += S(44)) {   // the newest on top
        long long sp = g_swv.laps[i] - (i ? g_swv.laps[i - 1] : 0);
        WCHAR buf[48], tx[48];
        RECT row = R(S(24), y, L.W - S(24), y + S(44)), tot = R(row.right - S(104), y, row.right, y + S(44)), spl = R(tot.left - S(112), y, tot.left, y + S(44)), nm = row;
        if (y + S(44) < L.list_t || y > L.list_b) continue;
        nm.right = spl.left;
        _snwprintf(buf, 48, TX(T_CL_LAP_N), i + 1);
        buf[47] = 0;
        ptext(g, br, f_row, sf_line, buf, nm, P.ink3);
        sw_format(sp, tx, 46);
        _snwprintf(buf, 48, L"+%ls", tx);
        buf[47] = 0;
        ptext(g, br, f_row, sf_right, buf, spl, sp == best ? P.acc : sp == worst ? P.bad : P.ink);
        sw_format(g_swv.laps[i], buf, 48);
        ptext(g, br, f_row, sf_right, buf, tot, P.ink2);
    }
}

static void draw_world(GpGraphics *g, GpSolidFill *br)
{
    int i, n, rh = world_row_h(), side = S(12), y;
    long long now = local_ms();
    BOOL loaded = InterlockedCompareExchange(&g_clock_loaded, 0, 0) != 0;
    if (g_tab != TAB_WORLD) return;
    if (!loaded) return;
    n = world_rows();
    y = L.list_t + S(4) - g_scroll;
    for (i = 0; i < n; ++i, y += rh + S(6)) {
        RECT card = R(side, y, L.W - side, y + rh), tx, sub, tm;
        WCHAR nm[64], sb[160], ti[32], u[24];
        const char *zone = NULL;
        int off = 0;
        BOOL here = !g_wq_on && i == 0, got;
        const Hit *hit = NULL;
        int k;
        if (card.bottom < L.list_t || card.top > L.list_b) continue;
        if (!g_wq_on && !here) zone = g_cshow[i - 1];
        else if (g_wq_on) zone = g_found[i];
        for (k = 0; k < g_nh; ++k) if ((g_h[k].k == (g_wq_on ? H_CITYADD : H_CITYDEL)) && g_h[k].i == (g_wq_on ? i : i - 1)) hit = &g_h[k];
        aimon_draw_fillrr(g, br, &card, S(AT_R_CARD), g_wq_on && hit && is_hot(hit) ? over(P.surface2, P.press) : P.surface2);
        if (P.hc) aimon_draw_strokerr(g, &card, S(AT_R_CARD), 1, P.ink);
        tm = R(card.right - S(16) - S(190), card.top + S(4), card.right - S(16), card.top + S(40));
        tx = R(card.left + S(16), card.top + S(8), tm.left, card.top + S(36));
        sub = R(card.left + S(16), card.top + S(40), card.right - (g_wq_on || here ? S(16) : S(84)), card.bottom - S(6));
        if (here) { lstrcpynW(nm, TX(T_CL_THIS_PC), 64); off = local_offset(); got = TRUE; }
        else { city_name(zone, nm, 64); got = zone_offset(zone, now, &off); }
        if (g_wq_on) {   // a result: the city and its offset, no clock
            tx.right = card.right - S(16);
            ptext(g, br, f_row_b, sf_line, nm, tx, P.ink);
            if (got) { utc_text(off, u, 24); lstrcpynW(sb, u, 160); } else sb[0] = 0;
            ptext(g, br, f_small, sf_line, sb, sub, P.ink3);
            continue;
        }
        ptext(g, br, f_row_b, sf_line, nm, tx, P.ink);
        if (got) world_sub(now, off, here, sb, 160); else sb[0] = 0;
        ptext(g, br, f_small, sf_line, sb, sub, P.ink3);
        if (got) world_time(now, off, ti, 32); else lstrcpynW(ti, L"--:--", 32);
        ptext(g, br, f_time, sf_right, ti, tm, P.ink);
        if (hit) {
            if (is_hot(hit)) aimon_draw_fillrr(g, br, &hit->r, S(AT_R_CTRL), P.press);
            ptext(g, br, f_small, sf_center, TX(T_CL_DEL), hit->r, P.ink2);
        }
    }
    {
        RECT a = R(S(24), y + S(8), L.W - S(24), y + S(40));
        if (g_wq_on && !n) ptext(g, br, f_small, sf_center, TX(T_CL_CITY_NONE), a, P.ink3);
        else if (!g_wq_on && !g_ncshow) {
            a.bottom = y + S(52);
            ptext(g, br, f_small, sf_center, TX(T_CL_WORLD_HINT), a, P.ink3);
        }
    }
}

// The tone's part: ms <-> "m:ss.d"
static BOOL g_prev_on;                        // 미리 듣기 plays (CL_TM_PREV ends it)
static DWORD g_prev_t0;                       // when it began (the play-head)
#define CL_TM_PREV 4
#define CL_TM_HEAD 5                          // 40 ms while the play-head moves

// The waveform strip: peak bars of a tone's whole file (decoded once off the UI thread, kept per file hash), two handles for the part.
#define WF_BARS 240
#define WF_SLOTS 4
typedef struct { char k[65]; BYTE bars[WF_BARS]; long long dur; volatile LONG state; DWORD at; } WfSlot;   // state: 0 not asked, 1 loading, 2 ready, 3 failed
static WfSlot g_wf[WF_SLOTS];
static struct { BOOL on; int which; char id[16]; RECT r; long long dur; AlarmTone was; } g_wfd;   // a handle being dragged (which 0 start, 1 end)

// x of a time on a strip `w` wide starting at x0, and back (the time snapped to 100 ms); both clamp to the file.
static int wf_x_of_ms(long long ms, long long dur, int x0, int w)
{
    if (dur <= 0 || w <= 0) return x0;
    if (ms < 0) ms = 0;
    if (ms > dur) ms = dur;
    return x0 + (int)(ms * w / dur);
}

static long long wf_ms_of_x(int x, long long dur, int x0, int w)
{
    long long ms;
    if (dur <= 0 || w <= 0) return 0;
    if (x < x0) x = x0;
    if (x > x0 + w) x = x0 + w;
    ms = (long long)(x - x0) * dur / w;
    ms = (ms + 50) / 100 * 100;
    return ms > dur ? dur : ms;
}

// A handle moved to `ms`: the part stays 0.1 s .. 3 min inside the file; the handle that moves pushes nothing, it stops.
static void wf_drag_to(AlarmTone *t, int which, long long ms, long long dur)
{
    if (which == 0) {
        if (ms > t->e - 100) ms = t->e - 100;
        if (t->e - ms > TONE_MAX_MS) ms = t->e - TONE_MAX_MS;
        if (ms < 0) ms = 0;
        t->s = ms;
    } else {
        if (dur > 0 && ms > dur) ms = dur;
        if (ms < t->s + 100) ms = t->s + 100;
        if (ms - t->s > TONE_MAX_MS) ms = t->s + TONE_MAX_MS;
        t->e = ms;
    }
}

static WfSlot *wf_find(const char *k, BOOL make)
{
    int i, pick = -1;
    for (i = 0; i < WF_SLOTS; ++i) if (strcmp(g_wf[i].k, k) == 0) return &g_wf[i];
    if (!make) return NULL;
    for (i = 0; i < WF_SLOTS; ++i) {
        if (g_wf[i].state == 1) continue;
        if (!g_wf[i].k[0]) { pick = i; break; }
        if (pick < 0 || (long)(g_wf[pick].at - g_wf[i].at) > 0) pick = i;
    }
    if (pick < 0) return NULL;
    ZeroMemory(&g_wf[pick], sizeof(g_wf[pick]));
    snprintf(g_wf[pick].k, sizeof(g_wf[pick].k), "%s", k);
    g_wf[pick].at = GetTickCount();
    return &g_wf[pick];
}

typedef struct { WfSlot *slot; WCHAR file[APP_PATH_MAX]; HWND wnd; } WfJob;

static DWORD WINAPI wf_thread(LPVOID param)
{
    WfJob *j = (WfJob *)param;
    BOOL ok = tone_peaks(j->file, j->slot->bars, WF_BARS, &j->slot->dur);
    j->slot->at = GetTickCount();
    InterlockedExchange(&j->slot->state, ok ? 2 : 3);
    PostMessageW(j->wnd, WM_CL_WF, 0, 0);
    free(j);
    return 0;
}

// The strip of tone `t`: its slot, the peaks asked for when the file is on this PC (a failure is tried again after 15 s).
static WfSlot *wf_want(const AlarmTone *t)
{
    WfSlot *z = wf_find(t->k, TRUE);
    WCHAR path[APP_PATH_MAX];
    if (!z) return NULL;
    if (z->state == 0 || (z->state == 3 && (long)(GetTickCount() - z->at) > 15000)) {
        if (tone_path(t, path, APP_PATH_MAX) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
            WfJob *j = (WfJob *)calloc(1, sizeof(*j));
            HANDLE th;
            if (!j) return z;
            j->slot = z;
            j->wnd = g_win;
            lstrcpynW(j->file, path, APP_PATH_MAX);
            InterlockedExchange(&z->state, 1);
            th = CreateThread(NULL, 0, wf_thread, j, 0, NULL);
            if (th) CloseHandle(th);
            else { InterlockedExchange(&z->state, 3); free(j); }
        }
    }
    return z;
}

static void tone_ms_text(long long ms, WCHAR *out, int cch)
{
    if (ms < 0) ms = 0;
    _snwprintf(out, (size_t)cch, L"%d:%02d.%d", (int)(ms / 60000), (int)(ms / 1000 % 60), (int)(ms / 100 % 10));
    out[cch - 1] = 0;
}

// "1:23.4", "83.4", "1:23" -> ms; FALSE for anything else
static BOOL tone_ms_parse(const WCHAR *s, long long *ms)
{
    long long min = 0, sec = 0, tenth = 0;
    int n = 0;
    const WCHAR *p = s;
    while (*p == L' ') ++p;
    while (*p >= L'0' && *p <= L'9' && n < 4) { sec = sec * 10 + (*p - L'0'); ++p; ++n; }
    if (!n) return FALSE;
    if (*p == L':' || *p == L'\xFF1A') {
        int k = 0;
        min = sec;
        sec = 0;
        ++p;
        while (*p >= L'0' && *p <= L'9' && k < 2) { sec = sec * 10 + (*p - L'0'); ++p; ++k; }
        if (!k || sec > 59) return FALSE;
    }
    if (*p == L'.') {
        ++p;
        if (*p >= L'0' && *p <= L'9') { tenth = *p - L'0'; ++p; }
        else return FALSE;
        while (*p >= L'0' && *p <= L'9') ++p;   // finer than a tenth is dropped
    }
    while (*p == L' ') ++p;
    if (*p) return FALSE;
    *ms = (min * 60 + sec) * 1000 + tenth * 100;
    return TRUE;
}

// The words of an open row's option chips
static void chip_text(const Hit *h, const ClItem *a, WCHAR *out, int cch)
{
    WCHAR v[64];
    out[0] = 0;
    if (h->k == H_HARD)
        _snwprintf(out, (size_t)cch, L"%ls  %ls", TX(T_CL_HARD), TX(a->hard == 2 ? T_CL_HARD2 : a->hard == 1 ? T_CL_HARD1 : T_CL_HARD0));
    else if (h->k == H_PRE) {
        if (a->pre == 120) lstrcpynW(v, TX(T_AQ_PRE_2H), 64);
        else if (a->pre) _snwprintf(v, 64, TX(T_CL_PRE_N), a->pre);
        else lstrcpynW(v, TX(T_CL_PRE_OFF), 64);
        v[63] = 0;
        _snwprintf(out, (size_t)cch, L"%ls  %ls", TX(T_CL_PRE), v);
    } else if (h->k == H_SNZ) _snwprintf(out, (size_t)cch, TX(T_CL_SNZ_N), a->snz);
    else if (h->k == H_PRESET || h->k == H_NEWPRESET) lstrcpynW(out, TX(h->d == 127 ? T_CL_DAILY : h->d == 31 ? T_CL_WEEKDAYS : T_CL_WEEKEND), cch);
    else if (h->k == H_HOL) lstrcpynW(out, TX(T_AQ_HOL), cch);
    else if (h->k == H_GUARD) lstrcpynW(out, TX(T_AL_PROOF), cch);
    out[cch - 1] = 0;
}

static void draw_rows(GpGraphics *g, GpSolidFill *br)
{
    int i;
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        const ClItem *a;
        BOOL open;
        WCHAR buf[96];
        if (h->k < H_ROW || h->k > H_DEL) continue;
        a = &g_rows[h->i];
        open = strcmp(a->id, g_open_id) == 0;
        if (h->r.bottom < L.list_t || h->r.top > L.list_b) continue;
        switch (h->k) {
        case H_ROW: {
            unsigned int fill = open || strcmp(a->id, g_flash) == 0 ? over(P.surface, P.acc_soft) : P.surface2;
            int line = row_line(a, server_now(), alarm_off_until());
            aimon_draw_fillrr(g, br, &h->r, S(AT_R_MD), is_hot(h) && !open ? over(fill, P.press) : fill);
            if (P.hc) aimon_draw_strokerr(g, &h->r, S(AT_R_MD), 1, P.ink);
            if (line) {   // what is left out, and when it rings next
                WCHAR top[96], text[96], chip[64];
                int ty = h->r.top + S(AT_ROW_PAD) + ST(52);
                RECT t = R(h->r.left + S(AT_ROW_PAD), ty, h->r.right - S(AT_ROW_PAD), ty + ST(36));
                line_chip(a, line, chip, 64);
                if (chip[0]) t.right -= ST(132) + S(8);
                line_text(a, line, top, text, 96);
                if (top[0]) {
                    RECT u = t;
                    u.bottom = t.top + ST(18);
                    ptext(g, br, f_strike, sf_line, top, u, P.ink3);
                    t.top = u.bottom;
                }
                ptext(g, br, f_small, sf_wrap, text, t, line == RL_NEXT ? P.ink2 : P.acc);
            }
            break;
        }
        case H_QUIET: {
            WCHAR chip[64];
            line_chip(a, h->d, chip, 64);
            draw_chip(g, br, h->r, chip, is_hot(h), h->d != RL_NEXT, FALSE);
            break;
        }
        case H_PRESET: case H_HOL: case H_GUARD:
            chip_text(h, a, buf, 96);
            draw_chip(g, br, h->r, buf, is_hot(h), h->k == H_HOL ? a->hol != 0 : h->k == H_GUARD ? a->guard != 0 : a->days == h->d, FALSE);
            break;
        case H_TIME:
            if (g_ed_what == PM_T && strcmp(g_ed_id, a->id) == 0) break;   // the edit field is over it
            if (a->timer) left_text(a, buf, 96);
            else if (!MultiByteToWideChar(CP_UTF8, 0, a->t, -1, buf, 8)) lstrcpynW(buf, L"--:--", 96);
            buf[95] = 0;
            ptext(g, br, f_time, sf_line, buf, h->r, a->on ? P.ink : P.ink3);
            break;
        case H_LABEL: {
            RECT up = h->r, dn = h->r;
            BOOL none = !a->label[0];
            up.bottom = up.top + (h->r.bottom - h->r.top);
            if (!(g_ed_what == PM_LABEL && strcmp(g_ed_id, a->id) == 0))
                ptext(g, br, f_row, sf_line, none ? TX(T_CL_NO_LABEL) : a->label, up, none ? P.ink3 : a->on ? P.ink : P.ink3);
            dn.top = h->r.bottom;
            dn.bottom = dn.top + ST(22);
            if (a->pending == PEND_NEW) lstrcpynW(buf, TX(T_CL_SAVING), 96);
            else days_text(a, buf, 96);
            ptext(g, br, f_small, sf_line, buf, dn, a->on ? P.ink2 : P.ink3);
            break;
        }
        case H_SW:
            draw_switch(g, br, h->r, a->on != 0 && !row_paused(a), is_hot(h));
            break;
        case H_DAY:
            circle(g, br, (h->r.left + h->r.right) / 2.0, (h->r.top + h->r.bottom) / 2.0, (h->r.bottom - h->r.top) / 2.0,
                   (a->days >> h->d & 1) ? P.acc : is_hot(h) ? over(P.surface, P.press) : P.surface);
            ptext(g, br, f_small_b, sf_center, day_letter(h->d), h->r, (a->days >> h->d & 1) ? P.acc_ink : h->d >= 5 ? P.bad : P.ink2);
            break;
        case H_HARD: case H_PRE: case H_SNZ:
            chip_text(h, a, buf, 96);
            draw_chip(g, br, h->r, buf, is_hot(h), (h->k == H_HARD && a->hard) || (h->k == H_PRE && a->pre), FALSE);
            break;
        case H_TONE: {
            WCHAR name[96], full[160];
            if (a->has_tone) u8_to_w(a->tone.n, name, 96); else lstrcpynW(name, TX(T_CL_TONE_DEFAULT), 96);
            _snwprintf(full, 160, L"%ls  %ls", TX(T_CL_TONE), name);
            full[159] = 0;
            draw_chip(g, br, h->r, full, is_hot(h), a->has_tone != 0, FALSE);
            break;
        }
        case H_TOFF:
            draw_chip(g, br, h->r, TX(T_CL_TONE_DEFAULT), is_hot(h), FALSE, FALSE);
            break;
        case H_TS: case H_TE: {
            WCHAR t[24], full[64];
            if (g_ed_what == (h->k == H_TS ? ED_TS : ED_TE) && strcmp(g_ed_id, a->id) == 0) break;   // the edit field is over it
            tone_ms_text(h->k == H_TS ? a->tone.s : a->tone.e, t, 24);
            _snwprintf(full, 64, TX(h->k == H_TS ? T_CL_TONE_FROM : T_CL_TONE_TO), t);
            full[63] = 0;
            draw_chip(g, br, h->r, full, is_hot(h), FALSE, FALSE);
            break;
        }
        case H_TPLAY:
            draw_chip(g, br, h->r, TX(g_prev_on ? T_CL_TONE_STOP : T_CL_TONE_PLAY), is_hot(h), g_prev_on, FALSE);
            break;
        case H_WF: {
            RECT r = h->r;
            WfSlot *z = a->has_tone ? wf_want(&a->tone) : NULL;
            int pad = S(8), x0 = r.left + pad, w = r.right - r.left - 2 * pad, mid = (r.top + r.bottom) / 2, i;
            aimon_draw_fillrr(g, br, &r, S(AT_R_CTRL), P.surface);
            if (z && z->state == 2 && z->dur > 0) {
                int xs = wf_x_of_ms(a->tone.s, z->dur, x0, w), xe = wf_x_of_ms(a->tone.e, z->dur, x0, w);
                GdipSetSolidFillColor(br, P.acc_soft);
                GdipFillRectangleI(g, (GpBrush *)br, xs, r.top + S(4), xe - xs, r.bottom - r.top - S(8));
                for (i = 0; i < WF_BARS; ++i) {
                    int bx = x0 + i * w / WF_BARS, bw = (i + 1) * w / WF_BARS - i * w / WF_BARS - 1, bh = S(2) + z->bars[i] * (r.bottom - r.top - S(22)) / 255;
                    if (bw < 1) bw = 1;
                    GdipSetSolidFillColor(br, bx + bw > xs && bx < xe ? P.acc : P.ink3);
                    GdipFillRectangleI(g, (GpBrush *)br, bx, mid - bh / 2, bw, bh);
                }
                if (g_prev_on) {
                    int hx = wf_x_of_ms(a->tone.s + (long long)(GetTickCount() - g_prev_t0), z->dur, x0, w);
                    if (hx > xe) hx = xe;
                    GdipSetSolidFillColor(br, P.ink);
                    GdipFillRectangleI(g, (GpBrush *)br, hx, r.top + S(4), S(2), r.bottom - r.top - S(8));
                }
                GdipSetSolidFillColor(br, P.acc);
                GdipFillRectangleI(g, (GpBrush *)br, xs - S(1), r.top + S(2), S(3), r.bottom - r.top - S(4));
                GdipFillRectangleI(g, (GpBrush *)br, xe - S(1), r.top + S(2), S(3), r.bottom - r.top - S(4));
                circle(g, br, xs, r.top + S(6), S(5), P.acc);
                circle(g, br, xe, r.bottom - S(6), S(5), P.acc);
            } else {
                GdipSetSolidFillColor(br, P.ink3);
                GdipFillRectangleI(g, (GpBrush *)br, x0, mid, w, S(2));
            }
            break;
        }
        case H_DEL:
            draw_chip(g, br, h->r, TX(a->timer ? T_CL_CANCEL : T_CL_DEL), is_hot(h), FALSE, TRUE);
            break;
        default:
            break;
        }
    }
}

// 오늘 꺼 둔 알람: one line per ring turned off for today, each with 다시 켜기 (layout() placed them)
static void draw_shelf(GpGraphics *g, GpSolidFill *br)
{
    int i;
    RECT title;
    if (g_tab != TAB_ALARM || L.shelf.bottom <= L.shelf.top) return;
    aimon_draw_fillrr(g, br, &L.shelf, S(AT_R_CARD), P.surface2);
    if (P.hc) aimon_draw_strokerr(g, &L.shelf, S(AT_R_CARD), 1, P.ink);
    title = R(L.shelf.left + S(AT_ROW_PAD), L.shelf.top + ST(6), L.shelf.right - S(AT_ROW_PAD), L.shelf.top + ST(30));
    ptext(g, br, f_small_b, sf_line, TX(T_AQ_SHELF), title, P.ink2);
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        const ClItem *a;
        WCHAR hm[16], line[128];
        RECT t;
        if (h->k != H_BACK || h->i >= g_nrows) continue;
        a = &g_rows[h->i];
        when_time(h->at, hm, 16);
        if (a->label[0]) _snwprintf(line, 128, L"%ls \u00b7 %ls", hm, a->label);
        else lstrcpynW(line, hm, 128);
        line[127] = 0;
        t = R(title.left, h->r.top, h->r.left - S(8), h->r.bottom);
        ptext(g, br, f_row, sf_line, line, t, P.ink);
        draw_chip(g, br, h->r, TX(T_CL_OFFDAY_ON), is_hot(h), TRUE, FALSE);
    }
}

// The draft of a new alarm: a card under its controls (layout() placed them)
static void draw_new(GpGraphics *g, GpSolidFill *br)
{
    int i;
    WCHAR num[16];
    if (!g_new_on || g_tab != TAB_ALARM) return;
    {
        int y = L.list_t + S(4) - g_scroll;
        RECT card = R(S(12), y, L.W - S(12), y + S(216)), colon = R(L.W / 2 - S(10), y + S(36), L.W / 2 + S(10), y + S(86));
        aimon_draw_fillrr(g, br, &card, S(AT_R_CARD), over(P.surface, P.acc_soft));
        if (P.hc) aimon_draw_strokerr(g, &card, S(AT_R_CARD), 1, P.ink);
        ptext(g, br, f_big, sf_center, L":", colon, P.ink);
    }
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        if (h->k == H_NEWNUM) {
            _snwprintf(num, 16, L"%02d", h->i ? g_new_min % 60 : g_new_min / 60);
            {
                RECT r = h->r;   // large text needs more room than the control
                r.left -= S(24);
                r.right += S(24);
                ptext(g, br, f_big, sf_center, num, r, P.ink);
            }
        } else if (h->k == H_NEWSTEP) {
            double cx = (h->r.left + h->r.right) / 2.0, cy = (h->r.top + h->r.bottom) / 2.0, u = S(8), v = S(4) * h->d;
            GpPen *pen = NULL;
            if (is_hot(h)) aimon_draw_fillrr(g, br, &h->r, S(AT_R_CTRL), P.surface);
            if (GdipCreatePen1(is_hot(h) ? P.acc : P.ink2, (REAL)(S(2) < 2 ? 2 : S(2)), UnitPixel, &pen) == Ok) {
                GdipSetPenStartCap(pen, LineCapRound);
                GdipSetPenEndCap(pen, LineCapRound);
                GdipDrawLine(g, pen, (REAL)(cx - u), (REAL)(cy + v), (REAL)cx, (REAL)(cy - v));
                GdipDrawLine(g, pen, (REAL)cx, (REAL)(cy - v), (REAL)(cx + u), (REAL)(cy + v));
                GdipDeletePen(pen);
            }
        } else if (h->k == H_NEWPRESET) {
            WCHAR name[32];
            chip_text(h, NULL, name, 32);
            draw_chip(g, br, h->r, name, is_hot(h), g_new_days == h->d, FALSE);
        } else if (h->k == H_NEWDAY) {
            BOOL on = g_new_days >> h->d & 1;
            circle(g, br, (h->r.left + h->r.right) / 2.0, (h->r.top + h->r.bottom) / 2.0, (h->r.bottom - h->r.top) / 2.0,
                   on ? P.acc : is_hot(h) ? over(P.surface, P.press) : P.surface);
            ptext(g, br, f_small_b, sf_center, day_letter(h->d), h->r, on ? P.acc_ink : h->d >= 5 ? P.bad : P.ink2);
        }
    }
}

static void draw_head(GpGraphics *g, GpSolidFill *br)
{
    RECT head = R(0, 0, L.W, L.head_h);
    const Hit *x = NULL;
    int i;
    aimon_draw_fillrr(g, br, &head, 0, P.surface);
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        if (h->k == H_CLOSE) x = h;
        if (h->k == H_TAB) {
            RECT line = R(h->r.left + S(14), h->r.bottom - S(3), h->r.right - S(14), h->r.bottom);
            BOOL on = h->d == g_tab;
            if (!on && is_hot(h)) aimon_draw_fillrr(g, br, &h->r, S(AT_R_CTRL), P.surface2);
            ptext(g, br, on ? f_row_b : f_row, sf_center, TX(h->d == TAB_TIMER ? T_CL_TAB_TIMER : h->d == TAB_SW ? T_CL_TAB_SW : h->d == TAB_WORLD ? T_CL_TAB_WORLD : T_CL_TAB_ALARM), h->r, on ? P.ink : P.ink2);
            if (on) aimon_draw_fillrr(g, br, &line, S(AT_R_BAR), P.acc);
        } else if (h->k == H_SWMAIN || h->k == H_SWSIDE) {
            BOOL is_main = h->k == H_SWMAIN, en = is_main || sw_side_enabled();
            unsigned int fill = is_main ? (is_hot(h) ? P.acc_hover : P.acc) : en && is_hot(h) ? P.press : P.surface2;
            const WCHAR *txt = is_main ? TX(g_swv.on ? T_CL_SW_STOP : T_CL_SW_START) : TX(g_swv.on ? T_CL_SW_LAP : T_CL_SW_RESET);
            aimon_draw_fillrr(g, br, &h->r, S(AT_R_FIELD), fill);
            if (P.hc) aimon_draw_strokerr(g, &h->r, S(AT_R_FIELD), 1, P.ink);
            ptext(g, br, f_row_b, sf_center, txt, h->r, is_main ? P.acc_ink : en ? P.ink : P.ink3);
        } else if (h->k == H_QUICK) {
            WCHAR q[32];
            _snwprintf(q, 32, TX(T_CL_MIN_N), QUICK[h->d]);
            q[31] = 0;
            draw_chip(g, br, h->r, q, is_hot(h), TRUE, FALSE);   // lit: unlit chips are the card colour and the header is not a card
        }
    }
    if (g_tab == TAB_ALARM && !g_pick.on) {   // the headline: the next alarm and the time left, or that all are off; its button
        Head hd;
        RECT t = R(S(16), L.quick_y + S(2), L.W - S(12), L.quick_y + ST(54));
        WCHAR line[160], left[96];
        head_info(&hd);
        for (i = 0; i < g_nh; ++i) {
            const Hit *h = &g_h[i];
            if (h->k != H_HEAD) continue;
            t.right = h->r.left - S(8);
            draw_chip(g, br, h->r, TX(h->d == HA_ALLON ? T_CL_OFFDAY_ON : h->d == HA_SNZ ? T_AL_SKIP : T_AQ_TURN_OFF), is_hot(h), TRUE, FALSE);
        }
        if (hd.act == HA_ALLON) {
            if (hd.row >= 0 && hd.at < hd.off) when_fmt(T_AL_PROOF_RINGS, hd.at, line, 160);
            else if (hd.at) when_fmt(T_AQ_OFF_BAR, hd.at, line, 160);
            else {
                WCHAR day[32];
                when_day(hd.off, day, 32);
                _snwprintf(line, 160, TX(T_AQ_OFF_BAR_DAY), day);
                line[159] = 0;
            }
            ptext(g, br, f_small_b, sf_wrap, line, t, P.acc);
        } else if (hd.row < 0) {
            ptext(g, br, f_row, sf_line, TX(T_AQ_HEAD_NONE), t, P.ink2);
        } else {
            RECT u = t;
            when_fmt(T_AQ_HEAD, hd.at, line, 160);
            u.bottom = u.top + ST(28);
            ptext(g, br, f_row_b, sf_line, line, u, P.ink);
            u.top = u.bottom;
            u.bottom = t.bottom;
            if (rings_text(&g_rows[hd.row], server_now(), left, 96)) ptext(g, br, f_small, sf_line, left, u, P.ink2);
        }
    }
    if (g_tab == TAB_SW) {
        WCHAR dig[48];
        RECT d = R(S(12), L.sw_y + S(6), L.W - S(12), L.sw_y + S(82));
        sw_format(sw_elapsed(&g_swv, server_now()), dig, 48);
        ptext(g, br, f_big, sf_center, dig, d, P.ink);
    }
    if (x) {
        double cx = (x->r.left + x->r.right) / 2.0, cy = (x->r.top + x->r.bottom) / 2.0, u = S(6);
        GpPen *pen = NULL;
        if (is_hot(x)) aimon_draw_fillrr(g, br, &x->r, S(AT_R_CTRL), P.surface2);
        if (GdipCreatePen1(P.ink2, (REAL)(S(2) < 2 ? 2 : S(2)), UnitPixel, &pen) == Ok) {
            GdipSetPenStartCap(pen, LineCapRound);
            GdipSetPenEndCap(pen, LineCapRound);
            GdipDrawLine(g, pen, (REAL)(cx - u), (REAL)(cy - u), (REAL)(cx + u), (REAL)(cy + u));
            GdipDrawLine(g, pen, (REAL)(cx - u), (REAL)(cy + u), (REAL)(cx + u), (REAL)(cy - u));
            GdipDeletePen(pen);
        }
    }
}

static void draw_bottom(GpGraphics *g, GpSolidFill *br)
{
    RECT bar = R(0, L.field.top - S(10), L.W, L.H), msg;
    BOOL empty;
    if (has_field()) aimon_draw_fillrr(g, br, &bar, 0, P.surface);
    if (g_problem[0] || g_note[0]) {
        msg = R(S(16), L.list_b + S(2), L.W - S(16), L.list_b + S(26));
        ptext(g, br, f_small, sf_line, g_problem[0] ? g_problem : g_note, msg, g_problem[0] ? P.bad : P.ink2);
    }
    if (L.undo_on) {
        RECT b = R(L.undo.right - S(100), L.undo.top + S(4), L.undo.right - S(6), L.undo.bottom - S(4)), t = L.undo;
        WCHAR said[160];
        aimon_draw_fillrr(g, br, &L.undo, S(AT_R_TOAST), P.ink);   // a toast is inverse: ink ground, surface text (DESIGN.md)
        t.left += S(14);
        t.right = b.left;
        toast_text(said, 160);
        ptext(g, br, f_small, sf_wrap, said, t, P.surface);
        if (g_hover.k == H_UNDO) aimon_draw_fillrr(g, br, &b, S(AT_R_CTRL), fadec(P.surface, 0.16));
        ptext(g, br, f_small_b, sf_center, TX(T_CL_UNDO), b, P.surface);
    }
    if (g_tab == TAB_ALARM) {
        int i;
        for (i = 0; i < g_nh; ++i) {
            const Hit *h = &g_h[i];
            if (h->k != H_ADD && h->k != H_NEWCANCEL && h->k != H_OFFDAY) continue;
            aimon_draw_fillrr(g, br, &h->r, S(AT_R_FIELD), h->k == H_ADD ? (is_hot(h) ? P.acc_hover : P.acc) : is_hot(h) ? over(P.surface2, P.press) : P.surface2);
            if (P.hc) aimon_draw_strokerr(g, &h->r, S(AT_R_FIELD), 1, P.ink);
            ptext(g, br, f_row_b, sf_center, TX(h->k == H_OFFDAY ? T_AQ_OFF_ALL : h->k == H_NEWCANCEL ? T_CL_CANCEL : g_new_on ? T_CAL_SAVE : T_CL_ADD), h->r, h->k == H_ADD ? P.acc_ink : P.ink);
        }
    }
    if (!has_field()) return;
    aimon_draw_fillrr(g, br, &L.field, S(AT_R_FIELD), P.surface2);
    if (P.hc) aimon_draw_strokerr(g, &L.field, S(AT_R_FIELD), 1, P.ink);
    empty = g_ed_new && GetWindowTextLengthW(g_ed_new) == 0;
    circle(g, br, (L.send.left + L.send.right) / 2.0, (L.send.top + L.send.bottom) / 2.0, S(21), !empty ? P.acc : P.surface2);
    {
        double cx = (L.send.left + L.send.right) / 2.0, cy = (L.send.top + L.send.bottom) / 2.0, u = S(7);
        GpPen *pen = NULL;
        if (GdipCreatePen1(!empty ? P.acc_ink : P.ink3, (REAL)(S(2) < 2 ? 2 : S(2)), UnitPixel, &pen) == Ok) {
            GdipSetPenStartCap(pen, LineCapRound);
            GdipSetPenEndCap(pen, LineCapRound);
            GdipDrawLine(g, pen, (REAL)(cx - u), (REAL)cy, (REAL)(cx + u), (REAL)cy);
            GdipDrawLine(g, pen, (REAL)cx, (REAL)(cy - u), (REAL)cx, (REAL)(cy + u));
            GdipDeletePen(pen);
        }
    }
}

// The height of a sentence wrapped to width.
static int wrap_h(GpGraphics *g, GpFont *f, const WCHAR *s, int width)
{
    RectF lay = {0, 0, (REAL)width, 10000}, box = {0, 0, 0, 0};
    GdipMeasureString(g, s, -1, f, &lay, sf_wrapc, &box, NULL, NULL);
    return (int)(box.Height + 0.99);
}

// A title and under it a hint, one block centred in the list's first 120 px: by their measured heights, so a long line that wraps
// pushes the other along and the two never share a pixel (the timers' two lines sat on each other, 2026-12-12).
static void draw_note(GpGraphics *g, GpSolidFill *br, const WCHAR *title, const WCHAR *hint)
{
    int x0 = S(24), w = L.W - 2 * S(24), top = L.list_t + S(40), room = S(80), th, hh = 0, gap = hint ? S(6) : 0, y;
    th = wrap_h(g, f_row, title, w);
    if (hint) hh = wrap_h(g, f_small, hint, w);
    y = top + (room - (th + gap + hh)) / 2;
    if (y < top) y = top;
    ptext(g, br, f_row, sf_wrapc, title, R(x0, y, x0 + w, y + th), P.ink3);
    if (hint) ptext(g, br, f_small, sf_wrapc, hint, R(x0, y + th + gap, x0 + w, y + th + gap + hh), P.ink3);
}

static void draw_empty(GpGraphics *g, GpSolidFill *br)
{
    BOOL loaded = InterlockedCompareExchange(&g_loaded, 0, 0) != 0;
    if (g_tab == TAB_WORLD) {
        if (!loaded) draw_note(g, br, TX(T_CL_LOADING), NULL);
        return;
    }
    if (g_tab == TAB_SW) {
        if (!loaded && !L.nvis) draw_note(g, br, TX(T_CL_LOADING), NULL);
        return;
    }
    if (L.nvis || (g_new_on && g_tab == TAB_ALARM)) return;
    if (!loaded) draw_note(g, br, TX(InterlockedCompareExchange(&g_offline, 0, 0) ? T_CL_LOAD_FAIL : T_CL_LOADING), NULL);
    else {   // the empty state (aimon_empty.c): the art when the list has room, else the words
        RECT area = R(0, L.list_t, L.W, L.list_b);
        AeStyle st = {f_title_s, f_small, P.ink, P.ink2, S(100) / 100.0};
        if (g_tab == TAB_TIMER) aimon_draw_empty(g, br, AE_ALARMS, &area, &st, TX(T_CL_TIMER_EMPTY), TX(T_CL_TIMER_EMPTY2));
        else aimon_draw_empty(g, br, AE_ALARMS, &area, &st, TX(T_CL_EMPTY), NULL);
    }
}

// 날짜 고르기: a month, Monday first; the days from tomorrow up to the furthest the server takes
static void draw_pick(GpGraphics *g, GpSolidFill *br)
{
    SYSTEMTIME s;
    long long today;
    WCHAR buf[64], name[16];
    int i, m, cw = (L.W - 2 * S(12)) / 7;
    RECT bg = R(0, S(56), L.W, L.H), r;
    if (!g_pick.on || g_tab != TAB_ALARM) return;
    today = today_day();
    day_date(today, &s);
    m = (int)s.wMonth - 1 + g_pick.month;
    aimon_draw_fillrr(g, br, &bg, 0, P.surface);
    r = R(S(12), S(56), L.W - S(12), S(56) + ST(28));
    ptext(g, br, f_row, sf_center, TX(T_AQ_D_PICK_HINT), r, P.ink2);
    _snwprintf(buf, 64, L"%04d.%02d", (int)s.wYear + m / 12, m % 12 + 1);
    buf[63] = 0;
    r = R(S(12), S(56) + ST(28), L.W - S(12), S(56) + ST(64));
    ptext(g, br, f_row_b, sf_center, buf, r, P.ink);
    for (i = 0; i < 7; ++i) {
        r = R(S(12) + i * cw, S(56) + ST(68), S(12) + (i + 1) * cw, S(56) + ST(94));
        ptext(g, br, f_small_b, sf_center, day_letter(i), r, i >= 5 ? P.bad : P.ink2);
    }
    {   // the month's days that cannot be picked (gone by, or past the 92), so the sheet reads as a calendar
        SYSTEMTIME first = s, at;
        long long d0, d;
        first.wYear = (WORD)(s.wYear + m / 12);
        first.wMonth = (WORD)(m % 12 + 1);
        first.wDay = 1;
        d0 = day_of(&first);
        day_date(d0, &first);
        for (d = 0; d < 31; ++d) {
            int cell = (first.wDayOfWeek + 6) % 7 + (int)d, x = S(12) + (cell % 7) * cw, y0 = S(56) + ST(100) + (cell / 7) * ST(40);
            day_date(d0 + d, &at);
            if (at.wMonth != first.wMonth) break;
            if (d0 + d > today && d0 + d <= today + CL_PAUSE_DAYS) continue;
            _snwprintf(name, 16, L"%d", (int)at.wDay);
            r = R(x + S(2), y0, x + cw - S(2), y0 + ST(36));
            ptext(g, br, f_small, sf_center, name, r, P.ink3);
        }
    }
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        if (h->k == H_PICKPREV || h->k == H_PICKNEXT) {
            aimon_draw_fillrr(g, br, &h->r, S(AT_R_CTRL), is_hot(h) ? P.press : P.surface2);
            if (P.hc) aimon_draw_strokerr(g, &h->r, S(AT_R_CTRL), 1, P.ink);
            ptext(g, br, f_time, sf_center, h->k == H_PICKPREV ? L"\u2039" : L"\u203A", h->r, P.ink);
        } else if (h->k == H_PICKDAY) {
            BOOL mark = today + h->d == g_pick.day;
            day_date(today + h->d, &s);
            _snwprintf(name, 16, L"%d", (int)s.wDay);
            aimon_draw_fillrr(g, br, &h->r, S(AT_R_CTRL), mark ? P.acc : is_hot(h) ? P.press : P.surface2);
            if (P.hc) aimon_draw_strokerr(g, &h->r, S(AT_R_CTRL), 1, P.ink);
            ptext(g, br, f_small, sf_center, name, h->r, mark ? P.acc_ink : P.ink);
        } else if (h->k == H_PICKCANCEL) {
            aimon_draw_fillrr(g, br, &h->r, S(AT_R_FIELD), is_hot(h) ? over(P.surface2, P.press) : P.surface2);
            ptext(g, br, f_row_b, sf_center, TX(T_CL_CANCEL), h->r, P.ink);
        }
    }
}

// The control the keyboard is on
static const Hit *focus_hit(void)
{
    int i;
    if (!g_kbd) return NULL;
    for (i = 0; i < g_nh; ++i) {
        const Hit *h = &g_h[i];
        if (h->k != g_focus_k || (h->d != g_focus_d && h->k != H_QUIET && h->k != H_HEAD)) continue;   // (their d is what they say now)
        if (g_focus_id[0] ? h->i < g_nrows && strcmp(g_rows[h->i].id, g_focus_id) == 0 : h->i == g_focus_i) return h;
    }
    return NULL;
}

static void draw_focus(GpGraphics *g)
{
    const Hit *h = focus_hit();
    RECT r;
    if (!h) return;
    r = h->r;
    InflateRect(&r, S(2), S(2));
    aimon_draw_strokerr(g, &r, S(AT_R_CTRL), S(2) < 2 ? 2 : S(2), P.hc ? P.ink : P.acc);
}

static void paint(HDC dc)
{
    GpGraphics *g = NULL;
    GpSolidFill *br = NULL;
    RECT all, clip;
    if (!g_win || !fonts_ensure()) return;
    GetClientRect(g_win, &all);
    if (!g_bdc || g_bw != all.right || g_bh != all.bottom) {
        if (g_bdc) { SelectObject(g_bdc, g_bold); DeleteObject(g_bbmp); DeleteDC(g_bdc); g_bdc = NULL; }
        g_bdc = CreateCompatibleDC(dc);
        g_bbmp = CreateCompatibleBitmap(dc, all.right > 0 ? all.right : 1, all.bottom > 0 ? all.bottom : 1);
        g_bold = (HBITMAP)SelectObject(g_bdc, g_bbmp);
        g_bw = all.right;
        g_bh = all.bottom;
    }
    if (GdipCreateFromHDC(g_bdc, &g) != Ok) return;
    aimon_draw_surface();
    GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    GdipSetTextRenderingHint(g, TextRenderingHintAntiAliasGridFit);
    GdipSetPixelOffsetMode(g, PixelOffsetModeHalf);
    GdipCreateSolidFill(P.surface, &br);
    GdipGraphicsClear(g, P.surface);
    clip = R(0, L.list_t, L.W, L.list_b);
    GdipSetClipRectI(g, clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top, CombineModeReplace);
    draw_rows(g, br);
    draw_shelf(g, br);
    draw_new(g, br);
    draw_laps(g, br);
    draw_world(g, br);
    draw_empty(g, br);
    GdipResetClip(g);
    draw_head(g, br);
    draw_bottom(g, br);
    draw_pick(g, br);
    draw_focus(g);
    if (!g_round) aimon_draw_strokerr(g, &all, 0, 1, P.hc ? P.ink : over(P.surface, P.line));
    GdipDeleteBrush((GpBrush *)br);
    GdipDeleteGraphics(g);
    BitBlt(dc, 0, 0, all.right, all.bottom, g_bdc, 0, 0, SRCCOPY);
}

// ---------------------------------------------------------------------------
// Actions

static ClItem *row_by_id(const char *id)
{
    int i;
    for (i = 0; i < g_nrows; ++i) if (strcmp(g_rows[i].id, id) == 0) return &g_rows[i];
    return NULL;
}

static void problem_set(const WCHAR *s)
{
    lstrcpynW(g_problem, s ? s : L"", 200);
    relayout();
}

// "07:30", "7:30", "0730" and "730" -> "HH:MM"; FALSE = not a time
static BOOL parse_time(const WCHAR *s, char *out)
{
    int h = -1, m = -1, n = 0;
    const WCHAR *p = s;
    while (*p == L' ') ++p;
    while (*p >= L'0' && *p <= L'9' && n < 4) { h = (h < 0 ? 0 : h) * 10 + (*p - L'0'); ++p; ++n; }
    if (n == 0) return FALSE;
    if (*p == L':' || *p == L'.' || *p == L'\xFF1A') {
        int k = 0;
        ++p;
        m = 0;
        while (*p >= L'0' && *p <= L'9' && k < 2) { m = m * 10 + (*p - L'0'); ++p; ++k; }
        if (k != 2) return FALSE;
    } else if (n == 3 || n == 4) {
        m = h % 100;
        h /= 100;
    } else {
        return FALSE;
    }
    while (*p == L' ') ++p;
    if (*p) return FALSE;
    if (h < 0 || h > 23 || m < 0 || m > 59) return FALSE;
    snprintf(out, 8, "%02u:%02u", (unsigned)h % 24u, (unsigned)m % 60u);
    return TRUE;
}

static void edit_end(BOOL commit)
{
    WCHAR text[CL_LABEL + 8];
    ClItem *a;
    int what = g_ed_what;
    char id[16];
    if (!what) return;
    snprintf(id, sizeof(id), "%s", g_ed_id);
    GetWindowTextW(g_ed_row, text, CL_LABEL + 8);
    a = row_by_id(id);
    if (commit && a) {
        ClItem p;
        ZeroMemory(&p, sizeof(p));
        if (what == ED_TS || what == ED_TE) {
            long long ms;
            AlarmTone t = a->tone;
            if (!a->has_tone) return;
            if (!tone_ms_parse(text, &ms)) { problem_set(TX(T_CL_TONE_BAD_PART)); return; }
            if (what == ED_TS) t.s = ms; else t.e = ms;
            if (!tone_valid(&t)) { problem_set(TX(T_CL_TONE_BAD_PART)); return; }
            if (t.s != a->tone.s || t.e != a->tone.e) {
                p.has_tone = TRUE;
                p.tone = t;
                set_patch(id, PM_TONE, &p);
            }
        } else if (what == PM_T) {
            if (!parse_time(text, p.t)) { problem_set(TX(T_CL_BAD_TIME)); return; }
            if (strcmp(p.t, a->t) != 0) set_patch(id, PM_T, &p);
        } else {
            lstrcpynW(p.label, text, CL_LABEL + 1);
            if (wcscmp(p.label, a->label) != 0) set_patch(id, PM_LABEL, &p);
        }
    }
    g_ed_what = 0;
    g_ed_id[0] = 0;
    g_problem[0] = 0;
    ShowWindow(g_ed_row, SW_HIDE);
    SetWindowTextW(g_ed_row, L"");
    SetFocus(g_ed_new && has_field() ? g_ed_new : g_win);
    relayout();
}

static void edit_begin(const Hit *h)
{
    ClItem *a = &g_rows[h->i];
    RECT r = h->r;
    WCHAR buf[CL_LABEL + 8];
    int what = h->k == H_TIME ? PM_T : h->k == H_TS ? ED_TS : h->k == H_TE ? ED_TE : PM_LABEL;
    if (a->pending == PEND_NEW) return;
    if (g_ed_what) edit_end(TRUE);
    a = row_by_id(g_rows[h->i].id);
    if (!a || (what == PM_T && proof_refuse(a))) return;
    snprintf(g_ed_id, sizeof(g_ed_id), "%s", a->id);
    g_ed_what = what;
    if (what == PM_T) MultiByteToWideChar(CP_UTF8, 0, a->t, -1, buf, 8);
    else if (what == ED_TS || what == ED_TE) tone_ms_text(what == ED_TS ? a->tone.s : a->tone.e, buf, 16);
    else lstrcpynW(buf, a->label, CL_LABEL + 1);
    SendMessageW(g_ed_row, EM_LIMITTEXT, what == PM_T ? 5 : what == PM_LABEL ? CL_LABEL : 10, 0);
    SetWindowTextW(g_ed_row, buf);
    if (what == ED_TS || what == ED_TE) { r.left += S(10); r.right -= S(6); r.top += (r.bottom - r.top - g_lh) / 2 - S(2); r.bottom = r.top + g_lh + S(4); }
    else if (what == PM_T) { r.top += S(8); r.bottom = r.top + g_lh + S(4); }
    else { r.top += S(2); r.bottom = r.top + g_lh + S(4); }
    SetWindowPos(g_ed_row, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_SHOWWINDOW);
    SetFocus(g_ed_row);
    SendMessageW(g_ed_row, EM_SETSEL, 0, -1);
    InvalidateRect(g_win, NULL, FALSE);
}

// A change of the city list: shown at once, sent by the worker (one write of the whole list; the last queued is what shows)
static void world_set(const ClZone *list, int n)
{
    ClJob j;
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_CITIES;
    memcpy(j.zones, list, sizeof(ClZone) * (size_t)n);
    j.nzones = n;
    queue_job(&j);
}

static void world_add(const char *zone)
{
    ClZone next[CL_CITIES];
    if (!InterlockedCompareExchange(&g_clock_loaded, 0, 0) || city_have(zone)) return;   // not read yet: a list written now could drop the others
    if (g_ncshow >= CL_CITIES) {
        _snwprintf(g_problem, 200, TX(T_CL_CITIES_FULL), CL_CITIES);
        g_problem[199] = 0;
        relayout();
        return;
    }
    memcpy(next, g_cshow, sizeof(ClZone) * (size_t)g_ncshow);
    snprintf(next[g_ncshow], sizeof(ClZone), "%s", zone);
    g_problem[0] = 0;
    if (g_ed_new) SetWindowTextW(g_ed_new, L"");
    world_set(next, g_ncshow + 1);
    world_search();
    g_scroll = 1 << 20;
    relayout();
}

static void world_remove(int i)
{
    ClZone next[CL_CITIES];
    int k, n = 0;
    if (i < 0 || i >= g_ncshow) return;
    for (k = 0; k < g_ncshow; ++k) if (k != i) memcpy(next[n++], g_cshow[k], sizeof(ClZone));
    g_problem[0] = 0;
    world_set(next, n);
    world_search();
    relayout();
}

static void add_words(void)
{
    WCHAR text[200];
    ClJob j;
    if (g_tab == TAB_WORLD) {   // the key takes the first result
        world_search();
        if (g_nfound) world_add(g_found[0]);
        else if (g_wq_on) { problem_set(TX(T_CL_CITY_NONE)); }
        return;
    }
    GetWindowTextW(g_ed_new, text, 200);
    {   // trim
        WCHAR *s = text;
        size_t n;
        while (*s == L' ' || *s == L'\t') ++s;
        n = wcslen(s);
        while (n && (s[n - 1] == L' ' || s[n - 1] == L'\t' || s[n - 1] == L'\r' || s[n - 1] == L'\n')) s[--n] = 0;
        if (!n) return;
        if (s != text) memmove(text, s, (n + 1) * sizeof(WCHAR));
    }
    if (g_nrows >= CL_MAX) { problem_set(TX(T_CL_FULL)); return; }
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_ADD;
    j.p.timer = g_tab == TAB_TIMER;   // where the saving row shows until the server says what the words were
    if (g_tab == TAB_TIMER) {   // "20" and "7.5" are minutes; anything else is words for the server to read ("20분 라면")
        WCHAR *end = NULL, copy[200];
        double v;
        BOOL plain = TRUE;
        int k;
        lstrcpynW(copy, text, 200);
        for (k = 0; copy[k]; ++k) {
            if (copy[k] == L',') copy[k] = L'.';
            else if (!(copy[k] >= L'0' && copy[k] <= L'9') && copy[k] != L'.') plain = FALSE;
        }
        v = plain ? wcstod(copy, &end) : 0;
        if (plain && end && !*end && v >= 1.0 / 12 && v <= 7 * 1440) j.p.mins = v;
    }
    if (!j.p.mins) lstrcpynW(j.text, text, 200);
    snprintf(j.id, sizeof(j.id), "n%02x%02x%02x", (unsigned)(GetTickCount() & 255), (unsigned)(g_req_n & 255), (unsigned)(GetCurrentProcessId() & 255));
    g_problem[0] = 0;
    SetWindowTextW(g_ed_new, L"");
    flush_gone();
    queue_job(&j);
    g_scroll = 1 << 20;   // to the end, where the new row is (layout clamps it)
    relayout();
}

static void on_fails(void)
{
    ClFail f[8];
    int n, i;
    EnterCriticalSection(&g_cs);
    n = g_nfails;
    memcpy(f, g_fails, sizeof(ClFail) * (size_t)n);
    g_nfails = 0;
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < n; ++i) {
        lstrcpynW(g_problem, f[i].words[0] ? f[i].words
                             : f[i].stale ? TX(f[i].op == CJ_STOP || (f[i].mask & PM_SKIP) ? T_AL_SKIP_STALE : T_AL_CHANGE_STALE)
                             : TX(T_CL_FAIL), 200);
        if (f[i].op == CJ_ADD && g_ed_new && GetWindowTextLengthW(g_ed_new) == 0) {   // the typed words come back
            SetWindowTextW(g_ed_new, f[i].text);
            SendMessageW(g_ed_new, EM_SETSEL, 0x7fffffff, 0x7fffffff);
        }
    }
    rows_rebuild();
    relayout();
}

// A press of the stopwatch: shown at once, sent by the worker (do_sw)
static void sw_press(int act)
{
    ClJob j;
    ClSw tmp;
    int n;
    long long now;
    if (!InterlockedCompareExchange(&g_clock_loaded, 0, 0)) return;   // no answer read yet: nothing to press on
    if (act == SWA_LAP && g_swv.on && g_swv.nlaps >= CL_LAPS) {
        _snwprintf(g_problem, 200, TX(T_CL_LAPS_FULL), CL_LAPS);
        g_problem[199] = 0;
        relayout();
        return;
    }
    now = server_now();
    if (!sw_step(&g_swv, act, now, &tmp)) return;   // nothing to change (a reset of a reset stopwatch)
    EnterCriticalSection(&g_cs);
    n = g_njobs;
    LeaveCriticalSection(&g_cs);
    if (n >= CL_JOBS - 1) { problem_set(TX(T_CL_SW_BUSY)); return; }   // never dropped silently
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_SW;
    j.mask = act;
    j.p.at = now;
    g_problem[0] = 0;
    queue_job(&j);
    relayout();
}

static void tab_set(int tab)
{
    if (tab < 0 || tab >= CL_TABS || tab == g_tab) return;
    if (g_ed_what) edit_end(TRUE);
    if (g_ed_new && (tab == TAB_WORLD || g_tab == TAB_WORLD)) SetWindowTextW(g_ed_new, L"");   // a search is not words for an alarm
    g_tab = tab;
    g_new_on = FALSE;
    g_pick.on = FALSE;
    g_open_id[0] = 0;
    g_problem[0] = 0;
    g_scroll = 0;
    world_search();
    if (g_ed_new) InvalidateRect(g_ed_new, NULL, TRUE);
    relayout();
    if (g_win && !has_field()) SetFocus(g_win);
    else if (g_ed_new) SetFocus(g_ed_new);
}

static void quick_timer(int minutes)
{
    ClJob j;
    if (g_nrows >= CL_MAX) { problem_set(TX(T_CL_FULL)); return; }
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_ADD;
    j.p.timer = TRUE;
    j.p.mins = minutes;
    snprintf(j.id, sizeof(j.id), "n%02x%02x%02x", (unsigned)(GetTickCount() & 255), (unsigned)(g_req_n & 255), (unsigned)(GetCurrentProcessId() & 255));
    g_problem[0] = 0;
    flush_gone();
    queue_job(&j);
    g_scroll = 0;
    relayout();
}

// 알람 추가: the draft opens at the next full hour, once
static void new_open(void)
{
    SYSTEMTIME st;
    if (g_nrows >= CL_MAX) { problem_set(TX(T_CL_FULL)); return; }
    GetLocalTime(&st);
    g_new_min = (st.wHour + 1) % 24 * 60;
    g_new_days = 0;
    g_new_on = TRUE;
    g_open_id[0] = 0;
    g_problem[0] = 0;
    g_scroll = 0;
    relayout();
}

// A new list: the opened row stays in view when the sort moved it; an answered save shows its row, marks it and says when it rings
static void on_view(void)
{
    const ClItem *a = g_open_id[0] ? row_by_id(g_open_id) : NULL;
    int was = a ? (int)(a - g_rows) : -1;
    char id[16];
    BOOL say;
    rows_rebuild();
    a = g_open_id[0] ? row_by_id(g_open_id) : NULL;
    if (g_open_id[0] && !a) g_open_id[0] = 0;
    if (a && was >= 0 && (int)(a - g_rows) != was) snprintf(g_reveal, sizeof(g_reveal), "%s", g_open_id);
    EnterCriticalSection(&g_cs);
    snprintf(id, sizeof(id), "%s", g_ans_id);
    say = g_ans_say;
    g_ans_id[0] = 0;
    LeaveCriticalSection(&g_cs);
    a = id[0] ? row_by_id(id) : NULL;
    if (a) {
        snprintf(g_reveal, sizeof(g_reveal), "%s", id);
        snprintf(g_flash, sizeof(g_flash), "%s", id);
        SetTimer(g_win, CL_TM_FLASH, 1200, NULL);
        if (say && alarm_off_until() && !proof_through(a, a->fires[0], server_now(), alarm_off_until())) {   // added or switched on while all alarms are off: it stays silent, and says so
            WCHAR day[32];
            when_day(alarm_off_until(), day, 32);
            _snwprintf(g_note, 96, TX(T_AQ_OFF_BAR_DAY), day);
            g_note[95] = 0;
            g_problem[0] = 0;
            SetTimer(g_win, CL_TM_NOTE, 4000, NULL);
        } else if (say && rings_text(a, server_now(), g_note, 96) && (g_problem[0] = 0, TRUE)) SetTimer(g_win, CL_TM_NOTE, 4000, NULL);
    }
    relayout();
}

static void new_step(int unit, int by)   // the hour and the minute turn on their own: 59 + 1 is 0 of the same hour
{
    int h = g_new_min / 60, m = g_new_min % 60;
    if (unit) m = (m + by + 60) % 60;
    else h = (h + by + 24) % 24;
    g_new_min = h * 60 + m;
    InvalidateRect(g_win, NULL, FALSE);
}

static void new_save(void)
{
    ClJob j;
    if (g_nrows >= CL_MAX) { problem_set(TX(T_CL_FULL)); return; }
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_ADD;
    snprintf(j.p.t, sizeof(j.p.t), "%02u:%02u", (unsigned)g_new_min / 60u % 24u, (unsigned)g_new_min % 60u);
    j.p.days = g_new_days;
    snprintf(j.id, sizeof(j.id), "n%02x%02x%02x", (unsigned)(GetTickCount() & 255), (unsigned)(g_req_n & 255), (unsigned)(GetCurrentProcessId() & 255));
    g_new_on = FALSE;
    g_problem[0] = 0;
    flush_gone();
    queue_job(&j);
    relayout();   // the list stays: the answer shows the new row where it sorts (note_answer)
}

static void new_cancel(void)
{
    g_new_on = FALSE;
    g_problem[0] = 0;
    relayout();
}

// ---------------------------------------------------------------------------
// Leaving rings out, from any control. Each ends with the bar that takes it back.

static void say_note(const WCHAR *fmt, const char *arg)
{
    WCHAR t[16];
    if (!MultiByteToWideChar(CP_UTF8, 0, arg, -1, t, 16)) t[0] = 0;
    _snwprintf(g_note, 96, fmt, t);
    g_note[95] = 0;
    g_problem[0] = 0;
    if (g_win) SetTimer(g_win, CL_TM_NOTE, 4000, NULL);
}

// The ring at `at` alone: a waiting 다시 알림 ends, a regular ring is left out
static void turn_off_ring(const char *id, long long at)
{
    const ClItem *a = row_by_id(id);
    char t[8];
    if (!a || !at || a->pending == PEND_NEW || proof_refuse(a)) return;
    if (a->snooze == at) {
        if (a->hard) return;
        snprintf(t, sizeof(t), "%s", a->t);
        toast_end();
        set_quiet(id, CJ_STOP, 0, at, NULL);
        say_note(TX(T_AL_OFF_DONE), t);
        return;
    }
    toast_end();
    set_quiet(id, CJ_SET, PM_SKIP, at, NULL);
    toast_show(TK_SKIP, id, at, 0);
}

static void set_on(const char *id, BOOL on)
{
    ClItem p;
    if (!on && proof_refuse(row_by_id(id))) return;
    ZeroMemory(&p, sizeof(p));
    p.on = on;
    toast_end();
    set_patch(id, PM_ON, &p);
    if (!on) toast_show(TK_OFF, id, 0, 0);
}

// 다시 켜기 of a pause
static void resume_alarm(const char *id)
{
    toast_end();
    set_quiet(id, CJ_SET, PM_PAUSE, 0, "");
}

// Off until `date`, the first day it rings again
static void pause_to(const char *id, const char *date)
{
    const ClItem *a = row_by_id(id);
    long long prev;
    if (!a || a->pending == PEND_NEW || proof_refuse(a)) return;
    prev = a->pause > server_now() ? a->pause : 0;
    toast_end();
    set_quiet(id, CJ_SET, PM_PAUSE, 0, date);
    toast_show(TK_PAUSE, id, 0, prev);
}

// 모든 알람 끄기: 0 back on, -1 today (오늘 끄기), else the first moment they ring again
static void all_off(long long until)
{
    long long prev = alarm_off_until();
    toast_end();
    if (until == -1) alarm_off_today(TRUE);
    else if (until) alarm_off_to(until);
    else alarm_off_today(FALSE);
    g_off_seen = alarm_off_until() != 0;
    if (until) toast_show(TK_ALLOFF, "", 0, prev);
    relayout();
}

// 되돌리기 on the bar
static void undo_toast(void)
{
    int kind = g_toast.kind;
    long long at = g_toast.at, prev = g_toast.prev;
    char id[16], date[12] = "";
    SYSTEMTIME st;
    snprintf(id, sizeof(id), "%s", g_toast.id);
    g_toast.kind = TK_NONE;
    if (g_win) KillTimer(g_win, CL_TM_UNDO);
    switch (kind) {
    case TK_DEL:
        g_gone_id[0] = 0;
        rows_rebuild();
        break;
    case TK_SKIP:
        set_quiet(id, CJ_SET, PM_UNSKIP, at, NULL);
        break;
    case TK_PAUSE:
        if (prev && local_of(prev, &st)) date_text(day_of(&st), date);
        set_quiet(id, CJ_SET, PM_PAUSE, 0, date);
        break;
    case TK_OFF: {
        ClItem p;
        ZeroMemory(&p, sizeof(p));
        p.on = 1;
        set_patch(id, PM_ON, &p);
        break;
    }
    case TK_ALLOFF:
        if (prev) alarm_off_to(prev);
        else alarm_off_today(FALSE);
        g_off_seen = alarm_off_until() != 0;
        break;
    default:
        break;
    }
}

// 삭제: the row goes at once, the call waits until the bar does
static void delete_row(const char *id)
{
    if (proof_refuse(row_by_id(id))) return;
    toast_end();
    snprintf(g_gone_id, sizeof(g_gone_id), "%s", id);
    if (strcmp(g_open_id, id) == 0) g_open_id[0] = 0;
    toast_show(TK_DEL, id, 0, 0);
    rows_rebuild();
}

// 복사: a new alarm with everything this one has
static void copy_alarm(const char *id)
{
    const ClItem *a = row_by_id(id);
    ClJob j;
    if (!a) return;
    if (g_nrows >= CL_MAX) { problem_set(TX(T_CL_FULL)); return; }
    ZeroMemory(&j, sizeof(j));
    j.op = CJ_ADD;
    j.copy = TRUE;
    j.p = *a;
    j.p.pending = 0;
    j.p.skip = j.p.pause = j.p.snooze = 0;
    j.p.nskips = 0;
    ZeroMemory(j.p.skips, sizeof(j.p.skips));
    ZeroMemory(j.p.fires, sizeof(j.p.fires));
    ZeroMemory(j.p.base, sizeof(j.p.base));
    snprintf(j.id, sizeof(j.id), "n%02x%02x%02x", (unsigned)(GetTickCount() & 255), (unsigned)(g_req_n & 255), (unsigned)(GetCurrentProcessId() & 255));
    toast_end();
    queue_job(&j);
}

// ---------------------------------------------------------------------------
// 날짜 고르기

// Months from this one to the month of `day`
static int month_shift(long long day)
{
    SYSTEMTIME a, b;
    day_date(today_day(), &a);
    day_date(day, &b);
    return (b.wYear - a.wYear) * 12 + (b.wMonth - a.wMonth);
}

static void pick_open(const char *id)
{
    if (g_ed_what) edit_end(TRUE);
    g_pick.on = TRUE;
    snprintf(g_pick.id, sizeof(g_pick.id), "%s", id);
    g_pick.day = today_day() + 1;
    g_pick.month = month_shift(g_pick.day);
    g_focus_k = H_PICKDAY;
    g_focus_i = 0;
    g_focus_d = 1;
    g_focus_id[0] = 0;
    relayout();
}

static void pick_close(void)
{
    g_pick.on = FALSE;
    relayout();
}

static void pick_apply(long long day)
{
    char id[16], date[12];
    snprintf(id, sizeof(id), "%s", g_pick.id);
    date_text(day, date);
    g_pick.on = FALSE;
    if (id[0]) pause_to(id, date);
    else all_off(day_start(date));
    relayout();
}

static void pick_month(int by)
{
    int m = g_pick.month + by, lo = month_shift(today_day() + 1), hi = month_shift(today_day() + CL_PAUSE_DAYS);
    g_pick.month = m < lo ? lo : m > hi ? hi : m;
    relayout();
}

// ---------------------------------------------------------------------------
// Menus

static UINT menu_run(HMENU m, const RECT *at)
{
    POINT pt;
    BOOL point = at->left == at->right;   // a right click opens at the pointer, a button under its right edge
    if (g_menu_pick) return g_menu_pick(m);
    pt.x = at->right;
    pt.y = at->bottom;
    ClientToScreen(g_win, &pt);
    return (UINT)TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | (point ? TPM_LEFTALIGN : TPM_RIGHTALIGN) | TPM_TOPALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_win, NULL);
}

static void days_items(HMENU m)
{
    AppendMenuW(m, MF_STRING, MI_D_TOMORROW, TX(T_AQ_D_TOMORROW));
    AppendMenuW(m, MF_STRING, MI_D_3, TX(T_AQ_D_3));
    AppendMenuW(m, MF_STRING, MI_D_7, TX(T_AQ_D_7));
    AppendMenuW(m, MF_STRING, MI_D_PICK, TX(T_AQ_D_PICK));
}

// A days_items choice for alarm `id` ("" = every alarm)
static void quiet_days(const char *id, UINT cmd)
{
    char date[12];
    if (cmd == MI_D_PICK) { pick_open(id); return; }
    date_text(today_day() + (cmd == MI_D_TOMORROW ? 2 : cmd == MI_D_3 ? 3 : 7), date);
    if (id[0]) pause_to(id, date);
    else all_off(day_start(date));
}

// by_switch: the questions a repeating alarm's switch asks; else every choice the row has, 복사 and 삭제 (as the phone's two menus)
static void alarm_menu(const char *row_id, RECT anchor, BOOL by_switch)
{
    const ClItem *row = row_by_id(row_id);
    long long now = server_now(), off = alarm_off_until(), at = 0;
    HWND win = g_win;
    HMENU m, sub;
    ClItem a;
    char id[16];
    BOOL paused, skipped;
    UINT cmd;
    if (!row || row->timer || row->pending == PEND_NEW) return;
    a = *row;
    snprintf(id, sizeof(id), "%s", a.id);
    m = CreatePopupMenu();
    if (!m) return;
    paused = a.on && a.pause > now;
    skipped = a.on && a.days && a.nskips && a.skips[a.nskips - 1] > now;
    if (by_switch) {
        AppendMenuW(m, MF_STRING | MF_GRAYED, 0, TX(T_AQ_ASK));
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    }
    if (a.on && a.days && !paused && !skipped && !off && (at = next_regular_ring(&a, now)) != 0) {
        WCHAR words[64];
        just_text(at, words, 64);
        AppendMenuW(m, MF_STRING, MI_JUST, words);
    }
    if (!by_switch && a.snooze > now && !a.hard) AppendMenuW(m, MF_STRING, MI_STOP_SNOOZE, TX(T_AL_SKIP));
    if (!by_switch && skipped) AppendMenuW(m, MF_STRING, MI_UNSKIP, TX(T_CL_UNDO));
    if (a.on && a.days && (sub = CreatePopupMenu()) != NULL) {
        days_items(sub);
        AppendMenuW(m, MF_POPUP | MF_STRING, (UINT_PTR)sub, TX(T_AQ_ASK_DAYS));
    }
    if (!by_switch && paused) AppendMenuW(m, MF_STRING, MI_RESUME, TX(T_CL_OFFDAY_ON));
    if (a.on) AppendMenuW(m, MF_STRING, MI_ALWAYS, TX(a.days ? T_AQ_ASK_ALWAYS : T_AQ_TURN_OFF));
    else AppendMenuW(m, MF_STRING, MI_ON, TX(T_CL_OFFDAY_ON));
    if (!by_switch) {
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, MI_COPY, TX(T_AQ_COPY));
        AppendMenuW(m, MF_STRING, MI_DEL, TX(T_CL_DEL));
    }
    cmd = menu_run(m, &anchor);
    DestroyMenu(m);
    if (g_win != win || !row_by_id(id)) return;   // closed or deleted while the menu was up
    switch (cmd) {
    case MI_JUST: turn_off_ring(id, at); break;
    case MI_STOP_SNOOZE: turn_off_ring(id, a.snooze); break;
    case MI_UNSKIP: toast_end(); set_quiet(id, CJ_SET, PM_UNSKIP, 0, NULL); break;
    case MI_D_TOMORROW: case MI_D_3: case MI_D_7: case MI_D_PICK: quiet_days(id, cmd); break;
    case MI_RESUME: resume_alarm(id); break;
    case MI_ALWAYS: set_on(id, FALSE); break;
    case MI_ON: set_on(id, TRUE); break;
    case MI_COPY: copy_alarm(id); break;
    case MI_DEL: delete_row(id); break;
    default: break;
    }
}

static void alloff_menu(RECT anchor)
{
    HWND win = g_win;
    HMENU m = CreatePopupMenu();
    UINT cmd;
    if (!m) return;
    if (alarm_off_until()) {
        AppendMenuW(m, MF_STRING, MI_ALL_ON, TX(T_CL_OFFDAY_ON));
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(m, MF_STRING, MI_ALL_TODAY, TX(T_AL_OFFDAY));
    days_items(m);
    cmd = menu_run(m, &anchor);
    DestroyMenu(m);
    if (g_win != win) return;
    if (cmd == MI_ALL_ON) all_off(0);
    else if (cmd == MI_ALL_TODAY) all_off(-1);
    else if (cmd >= MI_D_TOMORROW && cmd <= MI_D_PICK) quiet_days("", cmd);
}

// ---------------------------------------------------------------------------
// Keyboard: Tab and the arrows move a ring over the controls, Enter or Space presses; the window's title says what it is on

static BOOL row_hit(int k) { return k >= H_ROW && k <= H_DEL; }
static BOOL of_row(int k) { return row_hit(k) || k == H_BACK; }   // a control of one row: its focus follows the row's id

static void focus_words(const Hit *h, WCHAR *out, int cch)
{
    const ClItem *a = of_row(h->k) && h->i < g_nrows ? &g_rows[h->i] : NULL;
    WCHAR w[200] = L"", t[16] = L"";
    switch (h->k) {
    case H_CLOSE: lstrcpynW(w, TX(T_CLOSE), 200); break;
    case H_TAB: lstrcpynW(w, TX(h->d == TAB_TIMER ? T_CL_TAB_TIMER : h->d == TAB_SW ? T_CL_TAB_SW : h->d == TAB_WORLD ? T_CL_TAB_WORLD : T_CL_TAB_ALARM), 200); break;
    case H_ROW: days_text(a, w, 200); break;
    case H_TIME: case H_LABEL: break;
    case H_SW: lstrcpynW(w, TX(a->on && !row_paused(a) ? T_AQ_TURN_OFF : T_CL_OFFDAY_ON), 200); break;
    case H_QUIET: line_chip(a, h->d, w, 200); break;
    case H_BACK: lstrcpynW(w, TX(T_CL_OFFDAY_ON), 200); break;
    case H_DAY: case H_NEWDAY: lstrcpynW(w, day_letter(h->d), 200); break;
    case H_HARD: case H_PRE: case H_SNZ: case H_PRESET: case H_HOL: case H_GUARD: case H_NEWPRESET: chip_text(h, a, w, 200); break;
    case H_DEL: lstrcpynW(w, TX(T_CL_DEL), 200); break;
    case H_TONE: case H_TOFF: case H_TS: case H_TE: lstrcpynW(w, TX(T_CL_TONE), 200); break;
    case H_TPLAY: lstrcpynW(w, TX(T_CL_TONE_PLAY), 200); break;
    case H_UNDO: {
        WCHAR said[160];
        toast_text(said, 160);
        _snwprintf(w, 200, L"%ls %ls", said, TX(T_CL_UNDO));
        break;
    }
    case H_ADD: lstrcpynW(w, TX(g_new_on ? T_CAL_SAVE : T_CL_ADD), 200); break;
    case H_NEWCANCEL: case H_PICKCANCEL: lstrcpynW(w, TX(T_CL_CANCEL), 200); break;
    case H_NEWSTEP: _snwprintf(w, 200, L"%02d:%02d %ls%d", g_new_min / 60, g_new_min % 60, h->d > 0 ? L"+" : L"-", h->i ? 5 : 1); break;
    case H_OFFDAY: lstrcpynW(w, TX(T_AQ_OFF_ALL), 200); break;
    case H_HEAD: lstrcpynW(w, TX(h->d == HA_ALLON ? T_CL_OFFDAY_ON : h->d == HA_SNZ ? T_AL_SKIP : T_AQ_TURN_OFF), 200); break;
    case H_PICKPREV: lstrcpynW(w, L"\u2039", 200); break;
    case H_PICKNEXT: lstrcpynW(w, L"\u203A", 200); break;
    case H_PICKDAY: {
        SYSTEMTIME st;
        day_date(today_day() + h->d, &st);
        _snwprintf(w, 200, L"%d/%d", (int)st.wMonth, (int)st.wDay);
        break;
    }
    case H_QUICK: if (h->d >= 0 && h->d < CL_QUICKS) _snwprintf(w, 200, TX(T_CL_MIN_N), QUICK[h->d]); break;
    case H_SWMAIN: lstrcpynW(w, TX(g_swv.on ? T_CL_SW_STOP : T_CL_SW_START), 200); break;
    case H_SWSIDE: lstrcpynW(w, TX(g_swv.on ? T_CL_SW_LAP : T_CL_SW_RESET), 200); break;
    default: break;
    }
    w[199] = 0;
    if (a) {   // a row's control: the time and name first
        if (!MultiByteToWideChar(CP_UTF8, 0, a->t, -1, t, 16)) t[0] = 0;
        _snwprintf(out, (size_t)cch, L"%ls %ls, %ls", a->timer ? L"" : t, a->label, w);
    } else lstrcpynW(out, w, cch);
    out[cch - 1] = 0;
}

static void focus_say(const Hit *h)
{
    WCHAR s[256];
    if (!g_win) return;
    if (h) focus_words(h, s, 256);
    else lstrcpynW(s, TX(T_MOD_ALARM), 256);
    SetWindowTextW(g_win, s);
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, g_win, OBJID_CLIENT, CHILDID_SELF);
    NotifyWinEvent(EVENT_OBJECT_FOCUS, g_win, OBJID_CLIENT, CHILDID_SELF);
}

// The ring goes to `h`, scrolled into view
static void focus_set(const Hit *h)
{
    g_kbd = TRUE;
    g_focus_k = h->k;
    g_focus_i = h->i;
    g_focus_d = h->d;
    snprintf(g_focus_id, sizeof(g_focus_id), "%s", of_row(h->k) && h->i < g_nrows ? g_rows[h->i].id : "");
    focus_say(h);
    if (of_row(h->k) || (h->k >= H_NEWSTEP && h->k <= H_NEWPRESET) || h->k == H_CITYDEL || h->k == H_CITYADD) {
        if (h->r.top < L.list_t) g_scroll -= L.list_t - h->r.top + S(4);
        else if (h->r.bottom > L.list_b) g_scroll += h->r.bottom - L.list_b + S(4);
        if (g_scroll < 0) g_scroll = 0;
    }
    relayout();
}

static void focus_move(int by)
{
    const Hit *f = focus_hit();
    int i = f ? (int)(f - g_h) : by > 0 ? -1 : g_nh, k;
    for (k = 0; k < g_nh; ++k) {
        i = (i + by + g_nh) % g_nh;
        if (g_h[i].k != H_WF && g_h[i].k != H_PROBLEM && g_h[i].k != H_NEWNUM && g_h[i].k != H_NONE) {
            Hit h = g_h[i];
            focus_set(&h);
            return;
        }
    }
}

static void focus_clear(void)
{
    if (!g_kbd) return;
    g_kbd = FALSE;
    focus_say(NULL);
    InvalidateRect(g_win, NULL, FALSE);
}

static void activate(const Hit *h)
{
    ClItem *a = (h->k >= H_ROW && h->k <= H_DEL && h->i < g_nrows) ? &g_rows[h->i] : NULL;
    ClItem p;
    char id[16];
    ZeroMemory(&p, sizeof(p));
    if (a) snprintf(id, sizeof(id), "%s", a->id);
    switch (h->k) {
    case H_CLOSE:
        window_destroy();
        return;
    case H_TAB:
        tab_set(h->d);
        return;
    case H_SWMAIN:
        sw_press(g_swv.on ? SWA_STOP : SWA_START);
        return;
    case H_SWSIDE:
        sw_press(g_swv.on ? SWA_LAP : SWA_RESET);
        return;
    case H_CITYADD:
        if (h->i >= 0 && h->i < g_nfound) world_add(g_found[h->i]);
        return;
    case H_CITYDEL:
        world_remove(h->i);
        return;
    case H_QUICK:
        if (h->d >= 0 && h->d < CL_QUICKS) quick_timer(QUICK[h->d]);
        return;
    case H_ROW:
        if (g_ed_what) edit_end(TRUE);
        if (a->timer) return;   // a timer has nothing to open
        if (strcmp(g_open_id, a->id) == 0) g_open_id[0] = 0;
        else { snprintf(g_open_id, sizeof(g_open_id), "%s", a->id); snprintf(g_reveal, sizeof(g_reveal), "%s", a->id); }
        g_problem[0] = 0;
        break;
    case H_TIME: case H_LABEL:
        if (a->timer && h->k == H_TIME) return;
        if (!a->timer && strcmp(g_open_id, a->id) != 0) snprintf(g_reveal, sizeof(g_reveal), "%s", a->id);
        if (!a->timer) snprintf(g_open_id, sizeof(g_open_id), "%s", a->id);
        layout();
        {   // the rects moved with the row opening: take the same control again
            int i;
            for (i = 0; i < g_nh; ++i) if (g_h[i].k == h->k && g_rows[g_h[i].i].id[0] && strcmp(g_rows[g_h[i].i].id, id) == 0) { edit_begin(&g_h[i]); break; }
        }
        return;
    case H_SW:
        if (a->pending == PEND_NEW) return;
        if (row_paused(a)) resume_alarm(id);
        else if (a->on && a->days) { alarm_menu(id, h->r, TRUE); if (!g_win) return; }
        else set_on(id, !a->on);
        break;
    case H_QUIET:
        if (a->pending == PEND_NEW) return;
        if (h->d == RL_PAUSED) resume_alarm(id);
        else if (h->d == RL_SKIPPED) { toast_end(); set_quiet(id, CJ_SET, PM_UNSKIP, 0, NULL); }
        else turn_off_ring(id, h->at);
        break;
    case H_PRESET:
        if (a->pending == PEND_NEW || a->days == h->d || proof_refuse(a)) return;
        p.days = h->d;
        set_patch(id, PM_DAYS, &p);
        break;
    case H_HOL:
        if (a->pending == PEND_NEW || proof_refuse(a)) return;
        p.hol = !a->hol;
        set_patch(id, PM_HOL, &p);
        break;
    case H_DAY:
        if (a->pending == PEND_NEW || proof_refuse(a)) return;
        p.days = a->days ^ (1 << h->d);
        set_patch(id, PM_DAYS, &p);
        break;
    case H_HARD:
        if (a->pending == PEND_NEW || proof_refuse(a)) return;
        p.hard = (a->hard + 1) % 3;
        if (a->guard && p.hard < 2) say_note(TX(T_AL_PROOF_OFF), "");   // fewer sums than five is not sleep-proof
        set_patch(id, PM_HARD, &p);
        break;
    case H_GUARD:
        if (a->pending == PEND_NEW || (a->guard && proof_refuse(a))) return;
        p.guard = !a->guard;
        set_patch(id, PM_GUARD, &p);
        break;
    case H_PRE:
        if (a->pending == PEND_NEW) return;
        p.pre = next_pre(a->pre);
        set_patch(id, PM_PRE, &p);
        break;
    case H_SNZ:
        if (a->pending == PEND_NEW) return;
        p.snz = next_snz(a->snz);
        set_patch(id, PM_SNZ, &p);
        break;
    case H_TONE: {   // choose a music file: it is checked, copied into the cache, and goes up with the change
        WCHAR file[MAX_PATH] = L"";
        OPENFILENAMEW o;
        AlarmTone t;
        const char *why;
        if (a->pending == PEND_NEW) return;
        ZeroMemory(&o, sizeof(o));
        o.lStructSize = sizeof(o);
        o.hwndOwner = g_win;
        o.lpstrFilter = L"mp3, m4a, aac, wav, flac\0*.mp3;*.m4a;*.aac;*.wav;*.flac\0\0";
        o.lpstrFile = file;
        o.nMaxFile = MAX_PATH;
        o.lpstrTitle = TX(T_CL_TONE_PICK);
        o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_HIDEREADONLY;
        if (g_ed_what) edit_end(TRUE);
        if (!GetOpenFileNameW(&o)) return;
        if (!g_win || !row_by_id(id)) return;
        if (!tone_adopt(file, &t, &why)) {
            problem_set(TX(strcmp(why, "kind") == 0 ? T_CL_TONE_BAD_KIND : strcmp(why, "size") == 0 ? T_CL_TONE_BAD_SIZE : T_CL_TONE_BAD_READ));
            return;
        }
        tone_preview_stop();
        g_prev_on = FALSE;
        g_problem[0] = 0;
        p.has_tone = TRUE;
        p.tone = t;
        set_patch_file(id, PM_TONE, &p, file);
        if (strcmp(g_open_id, id) == 0) snprintf(g_reveal, sizeof(g_reveal), "%s", id);   // the waveform grows below the fold
        break;
    }
    case H_TOFF:
        if (a->pending == PEND_NEW) return;
        tone_preview_stop();
        g_prev_on = FALSE;
        p.has_tone = FALSE;
        set_patch(id, PM_TONE, &p);
        break;
    case H_TS: case H_TE:
        if (a->pending != PEND_NEW) edit_begin(h);
        return;
    case H_TPLAY:
        if (g_prev_on) {
            tone_preview_stop();
            g_prev_on = FALSE;
            KillTimer(g_win, CL_TM_PREV);
        } else if (a->has_tone) {
            WCHAR path[APP_PATH_MAX];
            if (!tone_path(&a->tone, path, APP_PATH_MAX) || !tone_cached(&a->tone)) { problem_set(TX(T_CL_TONE_NOFILE)); return; }
            if (g_ed_what) edit_end(TRUE);
            tone_preview(path, a->tone.s, a->tone.e);
            g_prev_on = TRUE;
            g_prev_t0 = GetTickCount();
            SetTimer(g_win, CL_TM_HEAD, 40, NULL);
            SetTimer(g_win, CL_TM_PREV, (UINT)(a->tone.e - a->tone.s) + 400, NULL);
        }
        break;
    case H_DEL:
        if (a->pending == PEND_NEW) return;
        delete_row(id);
        break;
    case H_OFFDAY:
        alloff_menu(h->r);
        if (!g_win) return;
        break;
    case H_BACK:
        if (h->i >= g_nrows) return;
        snprintf(id, sizeof(id), "%s", g_rows[h->i].id);
        toast_end();
        set_quiet(id, CJ_SET, PM_UNSKIP, h->at, NULL);
        break;
    case H_HEAD:
        if (h->d == HA_ALLON) all_off(0);
        else if (h->i < g_nrows) {
            snprintf(id, sizeof(id), "%s", g_rows[h->i].id);
            turn_off_ring(id, h->at);
        }
        break;
    case H_UNDO:
        undo_toast();
        break;
    case H_NEWPRESET:
        g_new_days = h->d;
        break;
    case H_PICKPREV: case H_PICKNEXT:
        pick_month(h->k == H_PICKNEXT ? 1 : -1);
        return;
    case H_PICKDAY:
        pick_apply(today_day() + h->d);
        return;
    case H_PICKCANCEL:
        pick_close();
        return;
    case H_SEND:
        add_words();
        return;
    case H_ADD:
        if (g_new_on) new_save();
        else new_open();
        return;
    case H_NEWCANCEL:
        new_cancel();
        return;
    case H_NEWSTEP:
        new_step(h->i, h->d * (h->i ? 5 : 1));
        return;
    case H_NEWDAY:
        g_new_days ^= 1 << h->d;
        break;
    default:
        return;
    }
    relayout();
}

// ---------------------------------------------------------------------------
// The window

static void edit_placeholder(HWND wnd, const WCHAR *text)
{
    HDC dc;
    HFONT old;
    RECT rc;
    if (GetWindowTextLengthW(wnd) > 0 || !g_hfont) return;
    dc = GetDC(wnd);
    if (!dc) return;
    GetClientRect(wnd, &rc);
    old = (HFONT)SelectObject(dc, g_hfont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGBA(P.ink3));
    HideCaret(wnd);
    DrawTextW(dc, text, -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    ShowCaret(wnd);
    SelectObject(dc, old);
    ReleaseDC(wnd, dc);
}

// Esc goes back one step: the new-alarm card, the opened row, then the window
static void escape_key(void)
{
    if (g_pick.on && g_tab == TAB_ALARM) pick_close();
    else if (g_new_on) new_cancel();
    else if (g_tab == TAB_ALARM && g_open_id[0]) { g_open_id[0] = 0; g_problem[0] = 0; relayout(); }
    else window_destroy();
}

static LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) {
        if (wnd == g_ed_new) add_words();
        else edit_end(TRUE);
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_TAB && (GetKeyState(VK_CONTROL) & 0x8000)) {
        tab_set((g_tab + ((GetKeyState(VK_SHIFT) & 0x8000) ? CL_TABS - 1 : 1)) % CL_TABS);
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        if (wnd == g_ed_row) edit_end(FALSE);
        else escape_key();
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_TAB) {   // out of the field, on to the controls
        int by = (GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
        if (wnd == g_ed_row) edit_end(TRUE);
        SetFocus(g_win);
        focus_move(by);
        return 0;
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;
    if (msg == WM_KILLFOCUS && wnd == g_ed_row && g_ed_what && !g_closing && (HWND)wp != g_win) edit_end(TRUE);
    if (msg == WM_PAINT && wnd == g_ed_new) {
        LRESULT r = CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
        edit_placeholder(wnd, TX(g_tab == TAB_TIMER ? T_CL_TIMER_HINT : T_CL_CITY_HINT));
        return r;
    }
    if (msg == WM_CHAR || msg == WM_KEYUP || msg == WM_PASTE || msg == WM_CUT) {
        LRESULT r = CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
        if (wnd == g_ed_new && g_win) {
            if (g_tab == TAB_WORLD) { world_search_changed(); relayout(); }
            else InvalidateRect(g_win, NULL, FALSE);
        }
        return r;
    }
    return CallWindowProcW(g_edit_proc, wnd, msg, wp, lp);
}

static HWND make_edit(DWORD style, int id, int limit)
{
    HWND w = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | style, 0, 0, 10, 10, g_win, (HMENU)(UINT_PTR)id, GetModuleHandleW(NULL), NULL);
    WNDPROC old;
    if (!w) return NULL;
    SendMessageW(w, EM_LIMITTEXT, (WPARAM)limit, 0);
    SendMessageW(w, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    if (g_hfont) SendMessageW(w, WM_SETFONT, (WPARAM)g_hfont, FALSE);
    old = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    if (!g_edit_proc) g_edit_proc = old;
    return w;
}

static void set_hover(const Hit *h)
{
    Hit n;
    if (h) n = *h; else { ZeroMemory(&n, sizeof(n)); n.k = H_NONE; }
    if (n.k == g_hover.k && n.i == g_hover.i && n.d == g_hover.d) return;
    g_hover = n;
    if (g_win) InvalidateRect(g_win, NULL, FALSE);
}

static LRESULT CALLBACK win_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        paint(dc);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint((HDC)wp);
        return 0;
    case WM_SIZE:
        if (wnd == g_win && g_ed_new) relayout();
        return 0;
    case WM_NCHITTEST: {
        POINT pt;
        LRESULT def = DefWindowProcW(wnd, msg, wp, lp);
        pt.x = (short)LOWORD(lp);
        pt.y = (short)HIWORD(lp);
        if (def == HTCLIENT && wnd == g_win) {
            ScreenToClient(wnd, &pt);
            if (pt.y < L.head_h && !(pt.x >= L.W - S(48)) && !hit_at(pt.x, pt.y)) return HTCAPTION;   // the tabs, chips and stopwatch buttons sit in the header: a press there is a click
        }
        return def;
    }
    case WM_MOUSEMOVE: {
        const Hit *h = hit_at((short)LOWORD(lp), (short)HIWORD(lp));
        if (g_wfd.on && (wp & MK_LBUTTON)) {
            ClItem *a = row_by_id(g_wfd.id);
            if (a && a->has_tone) {
                int pad = S(8), x0 = g_wfd.r.left + pad, w = g_wfd.r.right - g_wfd.r.left - 2 * pad;
                wf_drag_to(&a->tone, g_wfd.which, wf_ms_of_x((short)LOWORD(lp), g_wfd.dur, x0, w), g_wfd.dur);
                InvalidateRect(wnd, NULL, FALSE);
            }
            return 0;
        }
        if (!g_tracking) {
            TRACKMOUSEEVENT te = {sizeof(te), TME_LEAVE, wnd, 0};
            TrackMouseEvent(&te);
            g_tracking = TRUE;
        }
        set_hover(h);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = FALSE;
        set_hover(NULL);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(wnd, &pt);
            SetCursor(LoadCursorW(NULL, (LPCWSTR)(hit_at(pt.x, pt.y) && hit_at(pt.x, pt.y)->k != H_ROW && hit_at(pt.x, pt.y)->k != H_NEWNUM ? IDC_HAND : IDC_ARROW)));
            return TRUE;
        }
        break;
    case WM_CONTEXTMENU: {   // a right click on a row, the menu key or Shift+F10: everything the row can do
        const Hit *h = NULL;
        RECT at;
        if (wnd != g_win || g_tab != TAB_ALARM || g_pick.on) break;
        if ((DWORD)lp == 0xFFFFFFFFu) {
            h = focus_hit();
            if (h) at = h->r;
        } else {
            POINT pt;
            pt.x = (short)LOWORD(lp);
            pt.y = (short)HIWORD(lp);
            ScreenToClient(wnd, &pt);
            h = hit_at(pt.x, pt.y);
            at = R(pt.x, pt.y, pt.x, pt.y);
        }
        if (h && row_hit(h->k) && h->i < g_nrows) {
            char id[16];
            snprintf(id, sizeof(id), "%s", g_rows[h->i].id);
            if (g_ed_what) edit_end(TRUE);
            alarm_menu(id, at, FALSE);
            if (g_win) relayout();
        } else if (h && h->k == H_OFFDAY) alloff_menu(at);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const Hit *h = hit_at((short)LOWORD(lp), (short)HIWORD(lp));
        focus_clear();
        if (g_ed_what && !(h && (h->k == H_TIME || h->k == H_LABEL))) edit_end(TRUE);
        if (h) g_press = *h; else g_press.k = H_NONE;
        if (h && h->k == H_WF && h->i >= 0 && h->i < g_nrows) {   // the strip: the nearer handle follows the pointer
            ClItem *a = &g_rows[h->i];
            WfSlot *z = a->has_tone ? wf_find(a->tone.k, FALSE) : NULL;
            if (z && z->state == 2 && z->dur > 0 && a->pending != PEND_NEW) {
                int pad = S(8), x0 = h->r.left + pad, w = h->r.right - h->r.left - 2 * pad, x = (short)LOWORD(lp);
                int xs = wf_x_of_ms(a->tone.s, z->dur, x0, w), xe = wf_x_of_ms(a->tone.e, z->dur, x0, w);
                g_press.k = H_NONE;
                g_wfd.on = TRUE;
                g_wfd.which = abs(x - xs) <= abs(x - xe) ? 0 : 1;
                snprintf(g_wfd.id, sizeof(g_wfd.id), "%s", a->id);
                g_wfd.r = h->r;
                g_wfd.dur = z->dur;
                g_wfd.was = a->tone;
                wf_drag_to(&a->tone, g_wfd.which, wf_ms_of_x(x, z->dur, x0, w), z->dur);
                InvalidateRect(wnd, NULL, FALSE);
            }
        }
        SetCapture(wnd);
        return 0;
    }
    case WM_LBUTTONUP: {
        const Hit *h = hit_at((short)LOWORD(lp), (short)HIWORD(lp));
        Hit p = g_press;
        if (g_wfd.on) {   // a handle let go: the part goes up with the change (the typed fields already follow it)
            ClItem *a = row_by_id(g_wfd.id);
            g_wfd.on = FALSE;
            if (GetCapture() == wnd) ReleaseCapture();
            if (a && a->has_tone && (a->tone.s != g_wfd.was.s || a->tone.e != g_wfd.was.e)) {
                ClItem q;
                ZeroMemory(&q, sizeof(q));
                q.has_tone = TRUE;
                q.tone = a->tone;
                a->tone = g_wfd.was;   // set_patch compares with what the row held
                tone_preview_stop();
                g_prev_on = FALSE;
                set_patch(g_wfd.id, PM_TONE, &q);
            }
            InvalidateRect(wnd, NULL, FALSE);
            return 0;
        }
        g_press.k = H_NONE;
        if (GetCapture() == wnd) ReleaseCapture();
        if (h && p.k != H_NONE && h->k == p.k && h->i == p.i && h->d == p.d) { Hit c = *h; activate(&c); }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int step = S(48) * (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1);
        if (g_new_on) {   // over the draft's digits the wheel turns them
            POINT pt;
            const Hit *over_it;
            pt.x = (short)LOWORD(lp);
            pt.y = (short)HIWORD(lp);
            ScreenToClient(wnd, &pt);
            over_it = hit_at(pt.x, pt.y);
            if (over_it && (over_it->k == H_NEWNUM || over_it->k == H_NEWSTEP)) { new_step(over_it->i, step < 0 ? 1 : -1); return 0; }
        }
        if (g_ed_what) edit_end(TRUE);
        g_scroll += step;
        if (g_scroll < 0) g_scroll = 0;
        relayout();
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { escape_key(); return 0; }
        if (wp == VK_TAB && (GetKeyState(VK_CONTROL) & 0x8000)) { tab_set((g_tab + ((GetKeyState(VK_SHIFT) & 0x8000) ? CL_TABS - 1 : 1)) % CL_TABS); return 0; }
        if (wp == VK_TAB) { focus_move((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1); return 0; }
        if (g_tab == TAB_ALARM && g_pick.on) {   // the arrows walk the days, Page Up / Down the months
            if (wp == VK_PRIOR || wp == VK_NEXT) { pick_month(wp == VK_NEXT ? 1 : -1); return 0; }
            if (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN) {
                long long today = today_day(), day = g_pick.day + (wp == VK_LEFT ? -1 : wp == VK_RIGHT ? 1 : wp == VK_UP ? -7 : 7);
                g_pick.day = day <= today ? today + 1 : day > today + CL_PAUSE_DAYS ? today + CL_PAUSE_DAYS : day;
                g_pick.month = month_shift(g_pick.day);
                g_kbd = TRUE;
                g_focus_k = H_PICKDAY;
                g_focus_i = 0;
                g_focus_d = (int)(g_pick.day - today);
                g_focus_id[0] = 0;
                relayout();
                focus_say(focus_hit());
                return 0;
            }
            if (wp == VK_RETURN && !focus_hit()) { if (!(lp & (1L << 30))) pick_apply(g_pick.day); return 0; }
        }
        if (g_kbd && (wp == VK_UP || wp == VK_DOWN || wp == VK_LEFT || wp == VK_RIGHT)) { focus_move(wp == VK_UP || wp == VK_LEFT ? -1 : 1); return 0; }
        if (!g_kbd && g_tab == TAB_ALARM && (wp == VK_UP || wp == VK_DOWN)) { focus_move(wp == VK_UP ? -1 : 1); return 0; }
        if ((wp == VK_RETURN || wp == VK_SPACE) && focus_hit()) {
            if (!(lp & (1L << 30))) {   // not while the key repeats
                Hit c = *focus_hit();
                activate(&c);
                if (g_win) focus_say(focus_hit());
            }
            return 0;
        }
        if (wp == VK_RETURN && g_tab == TAB_ALARM && !(lp & (1L << 30)) && (g_new_on || !g_kbd)) { if (g_new_on) new_save(); else new_open(); return 0; }   // not while the key repeats
        if (g_tab == TAB_SW) {   // Space starts / stops, L laps, R resets
            if (wp == VK_SPACE) { sw_press(g_swv.on ? SWA_STOP : SWA_START); return 0; }
            if (wp == 'L' && g_swv.on) { sw_press(SWA_LAP); return 0; }
            if (wp == 'R' && !g_swv.on) { sw_press(SWA_RESET); return 0; }
        }
        break;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, RGBA(P.ink));
        SetBkColor(dc, RGBA(P.surface2));
        return (LRESULT)g_br_field;
    }
    case WM_TIMER:
        if (wp == CL_TM_UNDO) { toast_end(); relayout(); }
        else if (wp == CL_TM_NOTE) { KillTimer(wnd, CL_TM_NOTE); g_note[0] = 0; relayout(); }
        else if (wp == CL_TM_FLASH) { KillTimer(wnd, CL_TM_FLASH); g_flash[0] = 0; InvalidateRect(wnd, NULL, FALSE); }
        else if (wp == CL_TM_HEAD) { if (!g_prev_on) KillTimer(wnd, CL_TM_HEAD); InvalidateRect(wnd, NULL, FALSE); }
        else if (wp == CL_TM_PREV) { KillTimer(wnd, CL_TM_PREV); g_prev_on = FALSE; InvalidateRect(wnd, NULL, FALSE); }
        else if (wp == CL_TM_FRAME && wnd == g_win) {
            RECT d = R(0, L.sw_y, L.W, L.sw_y + S(88));
            InvalidateRect(wnd, &d, FALSE);
        }
        else if (wp == CL_TM_TICK && g_tab == TAB_ALARM && wnd == g_win) {   // another device turned them off or on, or a minute passed (time left, what is left out)
            BOOL off = alarm_off_until() != 0;
            long long minute = server_now() / 60000;
            if ((off != g_off_seen || minute != g_minute) && !g_ed_what) { g_off_seen = off; g_minute = minute; relayout(); }
        }
        else if (wp == CL_TM_TICK && ((g_tab == TAB_TIMER && L.nvis) || (g_tab == TAB_WORLD && !g_wq_on)) && wnd == g_win) {
            RECT list = R(0, L.list_t, L.W, L.list_b);
            InvalidateRect(wnd, &list, FALSE);
        }
        return 0;
    case WM_CL_VIEW:
        if (wnd == g_win) on_view();
        return 0;
    case WM_CL_FAIL:
        if (wnd == g_win) on_fails();
        return 0;
    case WM_CL_WF:
        if (wnd == g_win) InvalidateRect(wnd, NULL, FALSE);
        return 0;
    case WM_ACTIVATE:
        if (wnd != g_win) break;
        secretary_dialog_state(SECRETARY_DIALOG_CLOCK, wnd, TRUE);
        if (LOWORD(wp) != WA_INACTIVE && !HIWORD(wp) && !g_closing && g_ed_new && !g_ed_what) SetFocus(has_field() ? g_ed_new : wnd);
        return 0;
    case WM_SETTINGCHANGE: case WM_SYSCOLORCHANGE: case WM_THEMECHANGED:
        if (wnd == g_win) {
            pal_load();
            brush_make();
            dwm_style(wnd);
            InvalidateRect(wnd, NULL, FALSE);
        }
        break;
    case WM_DPICHANGED:
        if (wnd == g_win) {
            const RECT *to = (const RECT *)lp;
            g_dpi = g_dpi_test ? g_dpi_test : HIWORD(wp);
            fonts_ensure();
            edit_font_make();
            SetWindowPos(wnd, NULL, to->left, to->top, to->right - to->left, to->bottom - to->top, SWP_NOZORDER | SWP_NOACTIVATE);
            relayout();
        }
        return 0;
    case WM_CLOSE:
        window_destroy();
        return 0;
    case WM_DESTROY:
        if (wnd == g_win) {
            g_closing = TRUE;
            KillTimer(wnd, CL_TM_UNDO);
            KillTimer(wnd, CL_TM_TICK);
            KillTimer(wnd, CL_TM_FRAME);
            g_frame_on = FALSE;
            flush_gone();   // a delete asked for is kept past the closing
            g_toast.kind = TK_NONE;
            g_pick.on = FALSE;
            g_kbd = FALSE;
            secretary_dialog_state(SECRETARY_DIALOG_CLOCK, NULL, FALSE);
            g_post_wnd = NULL;
            InterlockedExchange(&g_open, 0);
            if (g_hfont) { DeleteObject(g_hfont); g_hfont = NULL; }
            if (g_br_field) { DeleteObject(g_br_field); g_br_field = NULL; }
            if (g_bdc) { SelectObject(g_bdc, g_bold); DeleteObject(g_bbmp); DeleteDC(g_bdc); g_bdc = NULL; g_bbmp = NULL; }
            g_win = g_ed_row = g_ed_new = NULL;
            g_ed_what = 0;
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static void window_destroy(void)
{
    if (g_prev_on) { tone_preview_stop(); g_prev_on = FALSE; }
    if (g_win) { g_closing = TRUE; DestroyWindow(g_win); }
}

static void window_open(void)
{
    RECT work, pet;
    POINT at, cur;
    HMONITOR mon;
    MONITORINFO mi;
    int w, h, x, y, gap;
    BOOL beside;

    if (g_win) { window_destroy(); return; }
    g_wq_on = FALSE;
    g_nfound = 0;
    g_wq_last[0] = 0;
    {   // the clock face: this PC's 24-hour setting
        WCHAR it[4] = L"1";
        GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_ITIME, it, 4);
        g_h24 = it[0] != L'0';
    }
    if (!g_class_ok) {
        WNDCLASSW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = win_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = CL_CLASS;
        if (!RegisterClassW(&wc)) return;
        g_class_ok = TRUE;
    }
    clock_start();
    pal_load();
    GetCursorPos(&cur);
    beside = secretary_pet_bounds(&pet) && secretary_pet_anchor(&at);
    mon = MonitorFromPoint(beside ? at : cur, MONITOR_DEFAULTTONEAREST);
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    work = mi.rcWork;
    g_dpi = g_dpi_test ? g_dpi_test : dpi_for_monitor(mon);
    if (!g_dpi) g_dpi = 96;
    w = S(380 + MulDiv(380, 15 * g_tsz, 100));
    h = S(520 + MulDiv(520, 8 * g_tsz, 100));
    if (w > work.right - work.left) w = work.right - work.left;
    if (h > work.bottom - work.top) h = work.bottom - work.top;
    gap = S(12);
    if (beside) {
        x = pet.right + gap;
        if (x + w > work.right) x = pet.left - gap - w;
        y = at.y - h / 2;
    } else {
        x = work.left + (work.right - work.left - w) / 2;
        y = work.top + (work.bottom - work.top - h) / 2;
    }
    if (x + w > work.right) x = work.right - w;
    if (x < work.left) x = work.left;
    if (y + h > work.bottom) y = work.bottom - h;
    if (y < work.top) y = work.top;
    g_closing = FALSE;
    g_win = CreateWindowExW(WS_EX_TOOLWINDOW, CL_CLASS, TX(T_MOD_ALARM), WS_POPUP | WS_CLIPCHILDREN, x, y, w, h, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_win) return;
    {
        UINT real = window_dpi(g_win);
        if (real != g_dpi) {
            g_dpi = real;
            w = S(380 + MulDiv(380, 15 * g_tsz, 100));
            h = S(520 + MulDiv(520, 8 * g_tsz, 100));
            SetWindowPos(g_win, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    fonts_ensure();
    edit_font_make();
    brush_make();
    g_ed_new = make_edit(WS_VISIBLE | ES_AUTOHSCROLL, 101, 190);
    g_ed_row = make_edit(ES_AUTOHSCROLL, 102, CL_LABEL);
    if (!g_ed_new || !g_ed_row) { DestroyWindow(g_win); return; }
    dwm_style(g_win);
    g_open_id[0] = g_gone_id[0] = g_ed_id[0] = 0;
    g_ed_what = 0;
    g_problem[0] = g_note[0] = 0;
    g_flash[0] = g_reveal[0] = 0;
    g_ans_id[0] = 0;
    g_scroll = 0;
    g_tab = TAB_ALARM;
    g_new_on = FALSE;
    SetTimer(g_win, CL_TM_TICK, 1000, NULL);
    g_hover.k = g_press.k = H_NONE;
    g_post_wnd = g_win;
    InterlockedExchange(&g_open, 1);
    InterlockedExchange(&g_wake, 1);
    if (g_ev) SetEvent(g_ev);
    rows_rebuild();
    layout();
    ShowWindow(g_win, SW_SHOW);
    secretary_dialog_state(SECRETARY_DIALOG_CLOCK, g_win, TRUE);
    SetForegroundWindow(g_win);
    SetFocus(g_win);   // the alarm tab has nothing to type
    UpdateWindow(g_win);
}

void clock_open(void)
{
    if (!clock_can_open()) return;
    window_open();
}
