// calrem_test.c - aimon_calrem.c with a made clock, a made server answer and no window: parsing calList's `fires`, the moment a card
// shows, once per event + start (kept across a restart), one card for the same minute + title with the 일정 알림, off with the modules,
// and 열기 going to the event's day.
//
//   mingw32-make calrem-test
//   tools\calrem_test.exe
//
// It links every module but main.c for the JSON helpers. Exit code 0 = every check passed.

#define secretary_card_show        t_card_show
#define secretary_note_shown       t_note_shown
#define secretary_note_hide        t_note_hide
#define config_path                t_config_path
#define tailmon_call               t_call
#define aimon_signed_in            t_signed_in
#define alarm_ringing              t_ringing
#define notes_open_day             t_open_day
#include "common.h"

static long long t_now;                                   // the made clock, ms since 1970
static void t_filetime(FILETIME *ft)
{
    ULARGE_INTEGER u;
    u.QuadPart = (ULONGLONG)t_now * 10000ULL + 116444736000000000ULL;
    ft->dwLowDateTime = u.LowPart;
    ft->dwHighDateTime = u.HighPart;
}
#define GetSystemTimeAsFileTime    t_filetime

static SecretaryCard t_card;
static int t_cards;
static BOOL t_shown, t_signed, t_ring;
static char t_day[16];
static int t_opens;
static const char *t_answer;
static int t_calls;
static WCHAR t_ini[MAX_PATH];

void t_card_show(const SecretaryCard *c) { t_card = *c; ++t_cards; t_shown = TRUE; }
BOOL t_note_shown(void) { return t_shown; }
void t_note_hide(void) { t_shown = FALSE; }
const WCHAR *t_config_path(void) { return t_ini; }
char *t_call(const char *fn, const char *args, int slot, char *why, int cch)
{
    (void)fn; (void)args; (void)slot; if (why && cch > 0) why[0] = 0;
    ++t_calls;
    return t_answer ? _strdup(t_answer) : NULL;
}
BOOL t_signed_in(void) { return t_signed; }
BOOL t_ringing(void) { return t_ring; }
void t_open_day(const char *day) { lstrcpynA(t_day, day, (int)sizeof(t_day)); ++t_opens; }

#include "../aimon_calrem.c"

HWND g_main_wnd;
HINSTANCE g_hinst;
Config g_cfg;
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void app_reload_config(BOOL notify) { (void)notify; }
void app_config_written(void) {}
void app_quit(void) {}
void app_quit_begin(void) {}
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who) { (void)threads; (void)names; (void)n; (void)until; (void)who; return 0; }
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }   // main.c's run record (touchpad.c tells it)
void app_quit_step(const WCHAR *what) { (void)what; }

static int fails, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

#define MIN 60000LL
#define BASE 1800000000000LL                               // a made "now": a whole minute

// one answer with the made times: an event at +10 min with its reminder at +5, one all-day-ish at +2 min
static char answer[2048];
static void make_answer(long long srv_now, long long start1, long long at1)
{
    _snprintf(answer, sizeof(answer) - 1,
              "{\"ok\":true,\"now\":%lld,\"tz\":\"Asia/Seoul\",\"fires\":["
              "{\"id\":\"e1\",\"day\":\"2026-12-11\",\"t\":\"09:30\",\"at\":%lld,\"start\":%lld,\"rem\":5,\"title\":\"치과 \\\"예약\\\"\"},"
              "{\"id\":\"e2\",\"day\":\"2026-12-11\",\"t\":\"\",\"at\":%lld,\"start\":%lld,\"rem\":0,\"title\":\"Pay rent\"}]}",
              srv_now, at1, start1, BASE - MIN, BASE + 2 * MIN);
    answer[sizeof(answer) - 1] = 0;
}

static void reset_state(void)
{
    g_nseen = 0; g_loaded = FALSE; g_ncards = 0; memset(g_cards, 0, sizeof(g_cards));
    g_card_on = FALSE; g_card_day[0] = 0; g_have = FALSE; g_nfires = 0; g_next = 0;
    t_cards = 0; t_shown = FALSE; t_opens = 0; t_day[0] = 0; t_ring = FALSE;
}

int main(void)
{
    CalFire f[CR_MAX];
    long long srv = 0;
    int n;
    WCHAR tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(t_ini, MAX_PATH - 1, L"%lsaimon_calrem_test_%lu.ini", tmp, (unsigned long)GetCurrentProcessId());
    t_signed = TRUE;
    g_cfg.module_note = TRUE;
    g_cfg.module_note_cal = TRUE;
    t_now = BASE;
    calrem_init();
    reset_state();
    { WCHAR p[APP_PATH_MAX]; if (cr_path(p, APP_PATH_MAX)) DeleteFileW(p); }

    // --- parse
    make_answer(BASE, BASE + 10 * MIN, BASE + 5 * MIN);
    n = cr_parse(answer, f, CR_MAX, &srv);
    CHECK(n == 2);
    CHECK(srv == BASE);
    CHECK(strcmp(f[0].id, "e1") == 0 && strcmp(f[0].day, "2026-12-11") == 0 && strcmp(f[0].t, "09:30") == 0);
    CHECK(f[0].start == BASE + 10 * MIN && f[0].at == BASE + 5 * MIN);
    CHECK(strstr(f[0].title, "\"예약\"") != NULL);        // the escapes are decoded
    CHECK(f[1].t[0] == 0 && strcmp(f[1].title, "Pay rent") == 0);
    CHECK(cr_parse("{\"ok\":true,\"items\":[]}", f, CR_MAX, &srv) == -1);
    CHECK(cr_parse("{\"ok\":true,\"fires\":[]}", f, CR_MAX, &srv) == 0);
    CHECK(cr_parse(answer, f, 1, &srv) == 1);              // bounded by the caller

    // --- pick: before the reminder time, at it, until a minute after the start, then never
    n = cr_parse(answer, f, CR_MAX, &srv);
    CHECK(f[1].at < BASE);                                 // e2's reminder time already passed: it is due now
    CHECK(cr_pick(f, n, BASE) == 1);
    CHECK(cr_pick(f, n, BASE - 10 * MIN) == -1);           // nothing is due ten minutes before
    CHECK(cr_pick(f, n, BASE + 5 * MIN) == 0);             // e1's reminder time (e2 began 3 minutes ago: over)
    CHECK(cr_pick(f, n, BASE + 11 * MIN) == 0);            // 1 minute after the start: still
    CHECK(cr_pick(f, n, BASE + 11 * MIN + 1) == -1);       // later: missed, never announced

    // --- the timer: shows a card once, then not again, and not when she may not
    t_answer = answer;
    make_answer(BASE, BASE + 10 * MIN, BASE + 5 * MIN);
    g_next = 0;
    calrem_poll();
    CHECK(t_calls == 1 && g_have && g_nfires == 2);
    calrem_poll();
    CHECK(t_calls == 1);                                   // asks about once a minute
    calrem_on_timer(FALSE);
    CHECK(t_cards == 0);                                   // a bubble or panel open: no card
    t_ring = TRUE; calrem_on_timer(TRUE); CHECK(t_cards == 0); t_ring = FALSE;
    calrem_on_timer(TRUE);
    CHECK(t_cards == 1 && t_card.kind == SECRETARY_CARD_EVENT);
    CHECK(wcscmp(t_card.title, L"Pay rent") == 0);         // the due one (e2: its time is here)
    CHECK(wcscmp(t_card.when, TX(T_PR_IN_MIN)) != 0);      // e2 began 3 minutes ago... shows "now"
    CHECK(wcscmp(t_card.sub, TX(T_CAL_ALLDAY)) == 0);
    CHECK(wcscmp(t_card.button, TX(T_AW_DL_OPEN)) == 0);
    calrem_on_timer(TRUE);
    CHECK(t_cards == 1);                                   // her card is up: nothing more
    t_shown = FALSE;                                       // dismissed
    calrem_on_timer(TRUE);
    CHECK(t_cards == 1);                                   // e2 is not shown twice, e1 is not due yet

    // --- 열기 goes to the event's day
    calrem_card_click(1);
    CHECK(t_opens == 0);
    calrem_card_click(0);
    CHECK(t_opens == 1 && strcmp(t_day, "2026-12-11") == 0);

    // --- later: e1 is due; its card says in N minutes, then never again, also after a restart
    t_now = BASE + 5 * MIN;
    calrem_on_timer(TRUE);
    CHECK(t_cards == 2 && wcscmp(t_card.title, L"치과 \"예약\"") == 0);   // e2 is over (a minute past its start): only e1
    { WCHAR w[24]; _snwprintf(w, 23, TX(T_PR_IN_MIN), 5); w[23] = 0; CHECK(wcscmp(t_card.when, w) == 0); }
    CHECK(wcscmp(t_card.sub, L"09:30") == 0);
    t_shown = FALSE;
    calrem_on_timer(TRUE);
    CHECK(t_cards == 2);
    // a restart: the memory is gone, the file stays
    reset_state();
    t_cards = 0;
    calrem_poll();
    t_now = BASE + 5 * MIN;
    calrem_on_timer(TRUE);
    CHECK(t_cards == 0);                                   // e1 and e2 were shown before the restart

    // --- the file keeps 64 keys at most, oldest out
    reset_state();
    { int i; CalFire x; memset(&x, 0, sizeof(x)); strcpy(x.id, "k");
      for (i = 0; i < CR_SEEN + 5; ++i) { x.start = 1000 + i; cr_mark(&x); } }
    CHECK(g_nseen == CR_SEEN);
    g_loaded = FALSE; g_nseen = 0; cr_load();
    CHECK(g_nseen == CR_SEEN && cr_has("k@1068") && !cr_has("k@1000"));

    // --- a repeat: the same id with a new start is a new card
    { CalFire a; char key[40]; memset(&a, 0, sizeof(a)); strcpy(a.id, "rep"); a.start = 5000;
      cr_mark(&a); cr_key(&a, key, sizeof(key)); CHECK(cr_has(key));
      a.start = 5000 + 7 * 24 * 60 * MIN; cr_key(&a, key, sizeof(key)); CHECK(!cr_has(key)); }

    // --- one card with the 일정 알림: same start minute + same title, either order
    reset_state();
    t_now = BASE;
    make_answer(BASE, BASE + 10 * MIN, BASE + 5 * MIN);
    g_next = 0; calrem_poll();
    calrem_card_mark("pay RENT ", BASE + 2 * MIN + 17000);   // the agenda card came first (a different case, a space, seconds off)
    CHECK(calrem_card_seen("Pay rent", BASE + 2 * MIN));
    CHECK(!calrem_card_seen("Pay rent", BASE + 3 * MIN));    // another minute: another card
    CHECK(!calrem_card_seen("Pay rents", BASE + 2 * MIN));   // another title
    calrem_on_timer(TRUE);
    CHECK(t_cards == 0);                                     // e2 is the same card: not shown again
    reset_state();
    g_next = 0; calrem_poll();
    calrem_on_timer(TRUE);
    CHECK(t_cards == 1);                                     // ours first,
    CHECK(calrem_card_seen("Pay rent", BASE + 2 * MIN));     // so the 일정 알림 skips it

    // --- off with the modules: no card, no ask, her card goes
    reset_state();
    { WCHAR p[APP_PATH_MAX]; if (cr_path(p, APP_PATH_MAX)) DeleteFileW(p); }   // a fresh start: nothing was shown yet
    g_cfg.module_note_cal = FALSE;
    g_next = 0; t_calls = 0; calrem_poll();
    CHECK(t_calls == 0);
    calrem_on_timer(TRUE);
    CHECK(t_cards == 0);
    g_cfg.module_note_cal = TRUE;
    t_signed = FALSE; g_next = 0; calrem_poll(); CHECK(t_calls == 0); t_signed = TRUE;
    g_next = 0; calrem_poll(); calrem_on_timer(TRUE);
    CHECK(t_cards == 1 && t_shown);
    g_cfg.module_note = FALSE;
    calrem_config_changed();
    CHECK(!t_shown);
    g_cfg.module_note = TRUE;

    // --- a failed ask keeps the last answer and tries again soon
    reset_state();
    t_answer = NULL; g_next = 0; t_calls = 0; calrem_poll();
    CHECK(t_calls == 1 && !g_have);
    t_answer = "{\"ok\":false}"; g_next = 0; calrem_poll();
    CHECK(!g_have);

    { WCHAR p[APP_PATH_MAX]; if (cr_path(p, APP_PATH_MAX)) DeleteFileW(p); }
    calrem_done();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
