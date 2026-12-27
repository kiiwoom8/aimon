// alarm_test.c - when aimon_alarm.c rings, with a made clock, no sound, no window and no server: on time, late, missed, left
// to the phone, stopped here and elsewhere, 다시 알림, nobody there, after a restart with no network.
//
//   mingw32-make alarm-test
//   tools\alarm_test.exe
//
// It links every module but main.c for the JSON helpers. Exit code 0 = every check passed.

#define secretary_card_show        t_card_show
#define secretary_dismiss          t_dismiss
#define secretary_note_shown       t_note_shown
#define secretary_alarm_card_hide  t_card_hide
#define secretary_pre_card_hide    t_pre_card_hide
#define secretary_pre_card_shown   t_pre_card_shown
#define tray_balloon               t_balloon
#define tray_balloon_alarm         t_balloon_alarm
#define config_path                t_config_path
#define tailmon_call               t_call
#define aimon_identity             t_identity
#define aimon_signed_in            t_signed_in
#define input_session_away         t_away
#define alarm_start                t_alarm_start
#define alarm_stop_begin           t_alarm_stop_begin
#define alarm_stop                 t_alarm_stop
#define alarm_step                 t_alarm_step
#define alarm_wake                 t_alarm_wake
#define alarm_ringing              t_alarm_ringing
#define alarm_can_open             t_alarm_can_open
#define alarm_proof_locked         t_alarm_proof_locked
#define alarm_card_click           t_alarm_card_click
#define alarm_card_snooze          t_alarm_card_snooze
#define alarm_pre_click            t_alarm_pre_click
#define alarm_off_today           t_alarm_off_today
#define alarm_off_until           t_alarm_off_until
#define alarm_off_to               t_alarm_off_to
#define clock_shown                t_clock_shown
#define clock_open                 t_clock_open
#define alarm_guard_asked          t_alarm_guard_asked
#define alarm_guard_idle           t_alarm_guard_idle
#define alarm_guard_mode           t_alarm_guard_mode
#define alarm_guard_set_balloon    t_alarm_guard_set_balloon
#define alarm_guard_started        t_alarm_guard_started
#define alarm_next_text            t_alarm_next_text
#define alarm_session_ending       t_alarm_session_ending
#define alarm_ring_show            t_ring_show
#define alarm_ring_hide            t_ring_hide
#define alarm_ring_visible         t_ring_visible
#define alarm_ring_message         t_ring_message
#define alarm_trace_volume         t_volume      // the real one reads this PC's speakers
// private names: the test never touches the running program's ownership
#define OWNER_MUTEX                L"Local\\Aimon.AlarmOwner.test"
#define OWNER_REQUEST              L"Local\\Aimon.AlarmOwnerRequest.test"
#include "common.h"
#undef INSTANCE_MUTEX
#define INSTANCE_MUTEX             L"Local\\Aimon.Instance.test"   // "a program is alive" for alarm_guard_asked
#include <mmsystem.h>

static DWORD t_tick(void);
static void t_filetime(FILETIME *ft);
static BOOL t_input(LASTINPUTINFO *lii);
static int t_sounds;
static int t_loud;                        // a looped sound plays
static BOOL t_sound_fail;                 // Windows refuses the sound
static BOOL t_sound(LPCWSTR s, HMODULE m, DWORD f) { (void)m; (void)f; t_loud = s != NULL; t_sounds += s != NULL; return !s || !t_sound_fail; }
#define GetTickCount               t_tick
#define GetSystemTimeAsFileTime    t_filetime
#define GetLastInputInfo           t_input
#undef PlaySoundW
#define PlaySoundW                 t_sound
static int t_players, t_player_rise, t_player_loop;
static DWORD t_player_len;
static BOOL t_player_fail;
static TonePlayer *t_pstart(const BYTE *wav, DWORD len, BOOL loop, BOOL rise, DWORD el) { (void)wav; (void)el; if (t_player_fail) return NULL; ++t_players; t_player_len = len; t_player_loop = loop; t_player_rise = rise; return (TonePlayer *)(void *)&t_players; }
static void t_pstop(TonePlayer *p) { if (p) --t_players; }
#define tone_player_start          t_pstart
#define tone_player_stop           t_pstop
static BOOL t_player_dead;
static BOOL t_palive(TonePlayer *p) { (void)p; return !t_player_dead; }
#define tone_player_alive          t_palive
#undef SetTimer
#define SetTimer(w, i, ms, p)      ((void)(p), t_wait = (ms), (UINT_PTR)1)
#undef KillTimer
#define KillTimer(w, i)            ((void)0)
#undef CreateThread
#define CreateThread(a, b, p, c, d, e) ((void)(p), (HANDLE)NULL)
#define SetThreadExecutionState(f) (t_es = (f))
static DWORD t_wait, t_es;
#include "../aimon_alarm.c"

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

static long long t_now = 1796967600000LL;   // the made clock: UTC ms
static int t_idle, t_is_away, t_has_pet = 1, t_balloons;
static BOOL t_card_up;
static SecretaryCard t_card;
static WCHAR t_ini[MAX_PATH];

static DWORD t_tick(void) { return (DWORD)(t_now - 1796960000000LL); }
static void t_filetime(FILETIME *ft)
{
    ULARGE_INTEGER u;
    u.QuadPart = (unsigned long long)t_now * 10000ULL + 116444736000000000ULL;
    ft->dwLowDateTime = u.LowPart;
    ft->dwHighDateTime = u.HighPart;
}
static BOOL t_input(LASTINPUTINFO *lii) { lii->dwTime = t_tick() - (DWORD)t_idle; return TRUE; }
BOOL t_away(void) { return t_is_away; }
BOOL t_signed_in(void) { return TRUE; }
BOOL t_identity(AimonId *id) { (void)id; return FALSE; }
static char t_last_done[600], t_last_set[600], t_last_off[600], t_last_trail[64];
static const char *t_trail_answer;
char *t_call(const char *fn, const char *args, int slot, char *why, int cch)
{
    (void)slot; (void)why; (void)cch;
    if (strcmp(fn, "alarmTrail") == 0) {
        snprintf(t_last_trail, sizeof(t_last_trail), "%s", args ? args : "");
        return t_trail_answer ? _strdup(t_trail_answer) : NULL;
    }
    if (strcmp(fn, "alarmDone") == 0 && args) snprintf(t_last_done, sizeof(t_last_done), "%s", args);
    if (strcmp(fn, "alarmSet") == 0 && args) snprintf(t_last_set, sizeof(t_last_set), "%s", args);
    if (strcmp(fn, "alarmOff") == 0 && args) snprintf(t_last_off, sizeof(t_last_off), "%s", args);
    return NULL;
}
static int t_clock_up, t_clock_opened, t_guard_balloons;
static void t_guard_balloon(const WCHAR *a, const WCHAR *b) { (void)a; (void)b; ++t_guard_balloons; }
BOOL t_clock_shown(void) { return t_clock_up; }
void t_clock_open(void) { ++t_clock_opened; }
const WCHAR *t_config_path(void) { return t_ini; }
void t_card_show(const SecretaryCard *c) { if (t_has_pet) { t_card = *c; t_card_up = TRUE; } }
void t_dismiss(void) {}
BOOL t_note_shown(void) { return t_card_up; }
void t_card_hide(void) { t_card_up = FALSE; }
void t_pre_card_hide(void) { if (t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE) t_card_up = FALSE; }
BOOL t_pre_card_shown(void) { return t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE; }
static int t_ring_up, t_ring_slide, t_ring_mission, t_ring_snooze, t_ring_sums;
static WCHAR t_ring_sub[64];
void t_ring_show(const AlarmRingView *v) { lstrcpynW(t_ring_sub, v->sub, 64); t_ring_up = 1; t_ring_slide = v->slide; t_ring_mission = v->mission; t_ring_snooze = v->snooze; t_ring_sums = v->sums; }
void t_ring_hide(void) { t_ring_up = 0; }
BOOL t_ring_visible(void) { return t_ring_up; }
BOOL t_ring_message(MSG *m) { (void)m; return FALSE; }
void t_balloon(const WCHAR *a, const WCHAR *b) { (void)a; (void)b; ++t_balloons; }
void t_balloon_alarm(const WCHAR *a, const WCHAR *b) { (void)a; (void)b; ++t_balloons; }

static int g_fails, g_checks;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fails; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// One alarm "a1" as the server would list it: dev, kind, rev and up to two times (0 = none); phone and armed of the account.
static void list(const char *dev, const char *kind, int rise, int rev, long long f1, long long f2, int phone, int armed)
{
    static char v[700];
    char fires[64];
    AimonBuf b = {0};
    put_ll(&b, f1);
    if (f2) { aimon_buf_str(&b, ","); put_ll(&b, f2); }
    snprintf(fires, sizeof(fires), "%s", b.p ? b.p : "");
    snprintf(v, sizeof(v), "{\"items\":[{\"id\":\"a1\",\"kind\":\"%s\",\"label\":\"\\uae30\\uc0c1\",\"on\":1,\"dev\":\"%s\",\"rise\":%d,\"snz\":5,\"autos\":0,\"rev\":%d,\"fires\":[%s]}],"
             "\"phone\":%d,\"armed\":%d,\"seq\":1}", kind, dev, rise, rev, fires, phone, armed);
    free(b.p);
    free(g_raw);
    g_raw = _strdup(v);
    g_njobs = 0;
    CHECK(read_view(v) && g_n == 1 && g_al[0].nf == (f2 ? 2 : 1) && g_al[0].fires[0] == f1);
}

// A thread that owns the alarms like a guard does (a mutex belongs to the thread that took it).
typedef struct { HANDLE th, stop, up; volatile int held; } OwnerHold;
static DWORD WINAPI owner_holder(LPVOID p)
{
    OwnerHold *h = (OwnerHold *)p;
    AlarmOwner o;
    if (alarm_owner_open(&o, OWNER_MUTEX, OWNER_REQUEST) && alarm_owner_try(&o) == 1) h->held = 1;
    SetEvent(h->up);
    WaitForSingleObject(h->stop, 5000);
    alarm_owner_close(&o);
    return 0;
}
static void owner_hold_start(OwnerHold *h)
{
    h->held = 0;
    h->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    h->up = CreateEventW(NULL, TRUE, FALSE, NULL);
    h->th = (CreateThread)(NULL, 0, owner_holder, h, 0, NULL);
    WaitForSingleObject(h->up, 5000);
}
static void owner_hold_stop(OwnerHold *h)
{
    SetEvent(h->stop);
    WaitForSingleObject(h->th, 5000);
    CloseHandle(h->th); CloseHandle(h->stop); CloseHandle(h->up);
}

static void ll_str(char *out, long long v)
{
    AimonBuf b = {0};
    put_ll(&b, v);
    strcpy(out, b.p ? b.p : "");
    free(b.p);
}

// One alarm "a1" with `pre` and `snooze` (the msvcrt has no %lld: the numbers go through put_ll).
static int t_pre_days = 127;   // list_pre's repeat days (0 = rings once)
static void list_pre(const char *dev, const char *kind, int pre, long long snooze, const char *fires)
{
    AimonBuf b = {0};
    aimon_buf_str(&b, "{\"now\":1,\"items\":[{\"id\":\"a1\",\"kind\":\"");
    aimon_buf_str(&b, kind);
    aimon_buf_str(&b, "\",\"label\":\"\\uae30\\uc0c1\",\"on\":1,\"dev\":\"");
    aimon_buf_str(&b, dev);
    aimon_buf_str(&b, "\",\"snz\":5,\"autos\":0,\"rev\":1,\"days\":");
    put_ll(&b, t_pre_days);
    aimon_buf_str(&b, ",\"pre\":");
    put_ll(&b, pre);
    aimon_buf_str(&b, ",\"snooze\":");
    put_ll(&b, snooze);
    aimon_buf_str(&b, ",\"fires\":[");
    aimon_buf_str(&b, fires);
    aimon_buf_str(&b, "]}],\"phone\":0,\"armed\":0}");
    EnterCriticalSection(&g_cs);
    CHECK(!b.failed && read_view(b.p));
    LeaveCriticalSection(&g_cs);
    free(b.p);
}

// One 잠결 끄기 방지 alarm "a1" of this PC: its check (snooze, chk), what was answered (ack), what rings unanswered (live), one more fire.
static void list_guard(long long fire, long long snooze, int chk, long long ack, long long live)
{
    AimonBuf b = {0};
    aimon_buf_str(&b, "{\"items\":[{\"id\":\"a1\",\"kind\":\"alarm\",\"label\":\"\\uae30\\uc0c1\",\"on\":1,\"dev\":\"all\",\"rise\":1,\"snz\":5,\"autos\":0,\"rev\":1,"
                      "\"days\":127,\"pre\":30,\"guard\":1,\"hard\":0,\"chk\":");
    put_ll(&b, chk);
    aimon_buf_str(&b, ",\"ack\":");
    put_ll(&b, ack);
    aimon_buf_str(&b, ",\"snooze\":");
    put_ll(&b, snooze);
    aimon_buf_str(&b, ",\"live\":");
    put_ll(&b, live);
    aimon_buf_str(&b, ",\"fires\":[");
    if (snooze) put_ll(&b, snooze);
    if (snooze && fire) aimon_buf_str(&b, ",");
    if (fire) put_ll(&b, fire);
    aimon_buf_str(&b, "]}],\"phone\":1,\"armed\":1,\"seq\":1}");
    g_njobs = 0;
    EnterCriticalSection(&g_cs);
    CHECK(!b.failed && read_view(b.p));
    LeaveCriticalSection(&g_cs);
    free(b.p);
}

// Two alarms in one view: a1 at f1, a2 at f2 (one firing each).
static void list2(long long f1, long long f2)
{
    static char v[900];
    AimonBuf b1 = {0}, b2 = {0};
    put_ll(&b1, f1);
    put_ll(&b2, f2);
    snprintf(v, sizeof(v), "{\"items\":[{\"id\":\"a1\",\"kind\":\"alarm\",\"label\":\"\\uae30\\uc0c1\",\"on\":1,\"dev\":\"all\",\"rise\":0,\"snz\":5,\"autos\":0,\"rev\":1,\"fires\":[%s]},"
             "{\"id\":\"a2\",\"kind\":\"alarm\",\"label\":\"\\uae30\\uc0c1\",\"on\":1,\"dev\":\"all\",\"rise\":0,\"snz\":5,\"autos\":0,\"rev\":1,\"fires\":[%s]}],"
             "\"phone\":1,\"armed\":1,\"seq\":1}", b1.p ? b1.p : "", b2.p ? b2.p : "");
    free(b1.p);
    free(b2.p);
    free(g_raw);
    g_raw = _strdup(v);
    g_njobs = 0;
    CHECK(read_view(v) && g_n == 2);
}

static void fresh(void)
{
    ring_end();
    ZeroMemory(g_passed, sizeof(g_passed));
    g_n = g_njobs = 0;
    t_idle = t_is_away = 0;
    t_card_up = FALSE;
    ZeroMemory(&t_card, sizeof(t_card));
    t_balloons = t_sounds = 0;
    g_hear = FALSE;
    g_off = 0;
}
static void go(long long ms) { t_now += ms; t_alarm_step(); }
static const char *last_act(void) { return g_njobs ? g_jobs[g_njobs - 1].act : ""; }

static void real_player_smoke(void);

// ---------------------------------------------------------------------------
// The morning-after trail (aimon_alarm_trace.c): every step of a ring is a line, so the step that broke is the one with no line.

static WCHAR t_trace[MAX_PATH];

void t_volume(long long now_ms, const char *id, long long fire) { alarm_trace(now_ms, "volume", id, fire, "pct=60 mute=0"); }

// The steps written for one due time, "armed,awake,..." in the order written; `detail`: only the step `only` with it counts.
static const char *trail(long long fire, const char *only, const char *detail)
{
    static char out[600], buf[16384];
    char want[24];
    DWORD n = 0;
    HANDLE f;
    char *line, *end;

    CHECK(alarm_trace_flush(5000));
    out[0] = 0;
    f = CreateFileW(t_trace, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return out;
    ReadFile(f, buf, sizeof(buf) - 1, &n, NULL);
    CloseHandle(f);
    buf[n] = 0;
    ll_str(want, fire);
    for (line = buf; (end = strchr(line, '\n')) != NULL; line = end + 1) {
        char *field[7], *p = line;
        int k;
        *end = 0;
        for (k = 0; k < 7; ++k) {
            field[k] = p;
            p = p ? strchr(p, '\t') : NULL;
            if (p) *p++ = 0;
        }
        CHECK(field[6] != NULL && p == NULL);   // seven fields
        if (!field[6] || strcmp(field[5], want) != 0) continue;
        if (only && (strcmp(field[3], only) != 0 || !strstr(field[6], detail))) continue;
        if (strlen(out) + strlen(field[3]) + 2 >= sizeof(out)) break;
        if (out[0]) strcat(out, ",");
        strcat(out, field[3]);
    }
    return out;
}
#define SAID(fire, step, detail) (trail(fire, step, detail)[0] != 0)

static void trail_fresh(void)
{
    fresh();
    CHECK(alarm_trace_flush(5000));
    DeleteFileW(t_trace);
    g_hear = FALSE;
    g_narmed_told = 0;
    ZeroMemory(g_seen, sizeof(g_seen));
    strcpy(g_acct, "test");
    t_sound_fail = FALSE;
}

// The phones' trails: what the server has goes beside this PC's file, and the one before it stays when nothing (whole) came.
static BOOL phone_file_is(const char *want)
{
    WCHAR p[MAX_PATH + 8];
    char buf[256];
    DWORD n = 0;
    HANDLE f;
    wsprintfW(p, L"%ls.phone", t_trace);
    f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return want == NULL;
    ReadFile(f, buf, sizeof(buf) - 1, &n, NULL);
    CloseHandle(f);
    buf[n] = 0;
    return want && strcmp(buf, want) == 0;
}

static void phone_trail_tests(void)
{
    WCHAR p[MAX_PATH + 8];
    long long at = 0;
    wsprintfW(p, L"%ls.phone", t_trace);
    DeleteFileW(p);
    t_trail_answer = NULL;   // no network
    trail_fetch(&at);
    CHECK(at == 0 && phone_file_is(NULL) && strcmp(t_last_trail, "{\"since\":0}") == 0);
    t_trail_answer = "{\"at\":1796967600000,\"text\":\"1\\tx\\tphone\\n\"}";
    trail_fetch(&at);
    CHECK(at == 1796967600000LL && phone_file_is("1\tx\tphone\n"));
    t_trail_answer = "{\"at\":1796967600000}";   // nothing newer
    trail_fetch(&at);
    CHECK(strcmp(t_last_trail, "{\"since\":1796967600000}") == 0 && at == 1796967600000LL && phone_file_is("1\tx\tphone\n"));
    t_trail_answer = NULL;
    trail_fetch(&at);
    CHECK(at == 1796967600000LL && phone_file_is("1\tx\tphone\n"));
    DeleteFileW(p);
    CreateDirectoryW(p, NULL);   // it cannot be written: asked for again next time
    t_trail_answer = "{\"at\":1796967600009,\"text\":\"2\\n\"}";
    trail_fetch(&at);
    CHECK(at == 1796967600000LL);
    RemoveDirectoryW(p);
    t_trail_answer = NULL;
}

static void trail_tests(void)
{
    long long at, later;
    WCHAR old[MAX_PATH + 4];

    // a normal ring: each step, once
    trail_fresh();
    at = t_now + 25000;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    trace_armed(TRUE, TRUE);
    trace_armed(TRUE, TRUE);   // no change, no line
    go(25000);
    go(1000);
    t_alarm_card_click(0);
    CHECK(strcmp(trail(at, NULL, ""), "armed,awake,sound,volume,end") == 0);
    CHECK(SAID(at, "armed", "task=ok wake=1") && SAID(at, "awake", "late=0") && SAID(at, "sound", "ok=1") && SAID(at, "end", "act=stop"));

    // the Windows task could not be set; then the alarm leaves the list before its time
    trail_fresh();
    at = t_now + 3600000;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    trace_armed(FALSE, FALSE);
    list("auto", "alarm", 0, 2, at + 86400000LL, 0, 1, 1);
    trace_armed(TRUE, FALSE);
    CHECK(strcmp(trail(at, NULL, ""), "armed,disarmed") == 0 && SAID(at, "armed", "task=failed wake=0"));

    // never woken: armed is all there is
    trail_fresh();
    at = t_now + 3600000;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    trace_armed(TRUE, TRUE);
    CHECK(strcmp(trail(at, NULL, ""), "armed") == 0);

    // Windows refused the sound
    trail_fresh();
    t_sound_fail = TRUE;
    at = t_now;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    CHECK(SAID(at, "sound", "ok=0") && !SAID(at, "sound", "ok=1"));
    t_alarm_card_click(0);
    t_sound_fail = FALSE;

    // 다시 알림, nobody there, and stopped on another device
    trail_fresh();
    at = t_now;
    list("all", "alarm", 0, 1, at, at + 86400000LL, 1, 1);
    go(0);
    t_alarm_card_click(1);
    CHECK(SAID(at, "end", "act=snooze"));
    trail_fresh();
    at = t_now;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    go(180000);
    CHECK(SAID(at, "end", "act=auto"));
    trail_fresh();
    at = t_now;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    go(0);
    list("auto", "alarm", 0, 1, at + 86400000LL, 0, 1, 1);
    go(1000);
    CHECK(SAID(at, "end", "act=elsewhere"));

    // the phone's
    trail_fresh();
    at = t_now;
    list("phone", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    CHECK(strcmp(trail(at, NULL, ""), "awake,phone") == 0);

    // the phone's alarm, this PC back late: never a miss or a drop here
    trail_fresh();
    at = t_now - 2 * 3600000LL;
    list("phone", "alarm", 0, 1, at, 0, 0, 0);
    g_hear = TRUE; g_hear_tries = g_tries - 1; g_hear_since = GetTickCount();   // the server has been heard
    go(0);
    CHECK(strcmp(trail(at, NULL, ""), "awake,phone") == 0);
    trail_fresh();
    at = t_now - 5 * 60000LL;
    list("phone", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    list("phone", "alarm", 0, 2, at + 86400000LL, 0, 0, 0);   // the phone answered it
    go(1000);
    CHECK(strcmp(trail(at, NULL, ""), "awake,phone") == 0);

    // armed says where it may ring: a change of that alone is a new line
    trail_fresh();
    at = t_now + 3600000;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    trace_armed(TRUE, TRUE);
    CHECK(SAID(at, "armed", "dev=auto phone=1"));
    list("auto", "alarm", 0, 1, at, 0, 0, 0);
    trace_armed(TRUE, TRUE);
    CHECK(SAID(at, "armed", "dev=auto phone=0") && strcmp(trail(at, NULL, ""), "armed,armed") == 0);
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    trace_armed(TRUE, TRUE);
    CHECK(SAID(at, "armed", "dev=pc phone=0") && strcmp(trail(at, NULL, ""), "armed,armed,armed") == 0);

    // the PC came back too late: over an hour (no card), and 20 minutes (a card says missed)
    trail_fresh();
    at = t_now - 2 * 3600000LL;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    g_hear = TRUE; g_hear_tries = g_tries - 1; g_hear_since = GetTickCount();   // the server has been heard
    go(0);
    CHECK(strcmp(trail(at, NULL, ""), "awake,end") == 0 && SAID(at, "awake", "late=7200000") && SAID(at, "end", "act=missed late=7200000"));
    trail_fresh();
    at = t_now - 20 * 60000LL;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    g_hear = TRUE; g_hear_tries = g_tries - 1; g_hear_since = GetTickCount();   // the server has been heard
    go(0);
    CHECK(strcmp(trail(at, NULL, ""), "awake,end") == 0 && SAID(at, "end", "act=missed late=1200000"));

    // seen due, then gone from the list while this PC still asked the server
    trail_fresh();
    at = t_now - 30000;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    go(1000);
    CHECK(!t_alarm_ringing() && strcmp(trail(at, NULL, ""), "awake") == 0);   // once
    list("pc", "alarm", 0, 2, at + 86400000LL, 0, 0, 0);
    go(1000);
    CHECK(strcmp(trail(at, NULL, ""), "awake,end") == 0 && SAID(at, "end", "act=dropped"));

    // due while another rings
    trail_fresh();
    at = t_now + 1000;
    later = at + 1000;
    list2(at, later);
    go(1000);
    go(1000);
    CHECK(SAID(later, "awake", "busy=1") && !SAID(later, "sound", "ok=") && !SAID(at, "awake", "busy=1"));
    t_alarm_card_click(0);
    CHECK(SAID(later, "sound", "ok=1"));
    t_alarm_card_click(0);
    CHECK(strcmp(trail(later, NULL, ""), "awake,sound,volume,end") == 0);

    // a hard alarm moves to its newer time while it rings
    trail_fresh();
    at = t_now;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    g_al[0].hard = 1; g_al[0].live = at;
    go(0);
    go(61 * 60000);
    later = t_now;
    g_al[0].live = later;
    g_al[0].nf = 0;
    go(1000);
    CHECK(SAID(at, "sound", "hard=1") && SAID(at, "end", "act=moved") && SAID(later, "sound", "ok=1"));
    t_alarm_card_click(0);
    CHECK(SAID(later, "end", "act=stop"));

    // a trail that cannot be written costs no ring
    trail_fresh();
    {
        WCHAR dir[MAX_PATH];
        GetTempPathW(MAX_PATH, dir);
        SetEnvironmentVariableW(L"AIMON_ALARM_TRACE", dir);   // a folder: no file opens there
        at = t_now;
        list("pc", "alarm", 0, 1, at, 0, 0, 0);
        go(0);
        CHECK(t_alarm_ringing() && t_loud);
        t_alarm_card_click(0);
        CHECK(!t_alarm_ringing() && alarm_trace_flush(5000));
        SetEnvironmentVariableW(L"AIMON_ALARM_TRACE", t_trace);
    }

    // over 256 KB the file becomes .1
    trail_fresh();
    {
        static char fill[300 * 1024];
        DWORD n;
        HANDLE f = CreateFileW(t_trace, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        memset(fill, 'x', sizeof(fill));
        WriteFile(f, fill, sizeof(fill), &n, NULL);
        CloseHandle(f);
        lstrcpyW(old, t_trace);
        lstrcatW(old, L".1");
        DeleteFileW(old);
        alarm_trace(t_now, "suspend", NULL, 0, NULL);
        CHECK(SAID(0, "suspend", "-") && GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES);
        DeleteFileW(old);
    }

    // Aimon quits while it rings (last: the engine is gone after it)
    trail_fresh();
    at = t_now;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    t_alarm_stop(GetTickCount() + 2000);
    CHECK(SAID(at, "end", "act=quit"));
    DeleteFileW(t_trace);
}


int main(void)
{
    long long at;
    int i;

    GetTempPathW(MAX_PATH - 40, t_trace);
    lstrcatW(t_trace, L"aimon_alarm_test_trace.log");
    SetEnvironmentVariableW(L"AIMON_ALARM_TRACE", t_trace);   // first: never the real trail
    tone_init();
    GetTempPathW(MAX_PATH - 32, t_ini);
    lstrcatW(t_ini, L"aimon_alarm_test.ini");
    g_cfg.module_alarm = 1;
    g_cfg.secretary_lang = 1;
    t_alarm_start();

    // on time: the timer ends on it; sound, card, the PC stays awake
    fresh();
    at = t_now + 25000;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    go(0);
    CHECK(!t_alarm_ringing() && t_wait == 25000);
    go(24999);
    CHECK(!t_alarm_ringing());
    go(1);
    CHECK(t_alarm_ringing() && t_loud && t_card_up && t_wait == 1000 && (t_es & ES_SYSTEM_REQUIRED));
    CHECK(wcscmp(t_card.title, L"\xae30\xc0c1") == 0 && t_card.button[0] && t_card.close[0] && wcslen(t_card.when) == 5);
    t_card_up = FALSE;             // another thing put the card away: it is back in a second
    go(1000);
    CHECK(t_card_up && t_sounds == 1);
    // 끄기
    t_alarm_card_click(0);
    CHECK(!t_alarm_ringing() && !t_loud && strcmp(last_act(), "stop") == 0 && g_jobs[0].at == at && t_es == ES_CONTINUOUS);
    CHECK(t_card_up && t_card.button[0] == 0 && t_card.when[0] == 0 && wcslen(t_card.title) > 0);   // 21: the card says what rings next; no other alarm today, so no button
    go(60000);
    CHECK(!t_alarm_ringing() && g_njobs == 1);

    // 19: the ring window's 10-minute chip is a snooze of 10 minutes
    fresh();
    at = t_now + 1000;
    list("all", "alarm", 0, 1, at, at + 86400000LL, 1, 1);
    go(1000);
    // no network in the test: the answer is only queued, and the snooze and its card come from the local g_al
    t_alarm_card_snooze(10);
    CHECK(!t_alarm_ringing() && strcmp(last_act(), "snooze") == 0 && g_jobs[g_njobs - 1].mins == 10 && g_al[0].fires[0] == t_now + 600000 && g_al[0].nf == 2);
    {   // 17: while 다시 알림 waits, its card says when it rings again; 지금 끄기 stops that ring and keeps the later ones
        WCHAR hm[16], want[128];
        clock_text(t_now + 600000, hm, 16);
        _snwprintf(want, 128, text_in(1, T_AQ_SNZ_PENDING), hm);
        CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && wcscmp(t_card.title, want) == 0 && t_card.button[0] && t_card.sub[0] == 0 &&
              g_pre_mode == 6 && g_pre_at == t_now + 600000 && t_card.life_ms == 600000);
        t_alarm_pre_click(0);
        CHECK(strcmp(last_act(), "stop") == 0 && g_jobs[g_njobs - 1].at == t_now + 600000 && g_jobs[g_njobs - 1].w > 0 && g_pre_mode == 0);
        CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == at + 86400000LL);
    }
    // 20: after 끄기 with another alarm still ringing today, the card's button turns the rest of today off
    {
        long long m = next_midnight();
        fresh();
        t_now = m - 6 * 3600000LL;
        at = t_now + 1000;
        list2(at, t_now + 3600000LL);
        go(1000);
        CHECK(t_alarm_ringing());
        t_alarm_card_click(0);
        CHECK(!t_alarm_ringing() && strcmp(last_act(), "stop") == 0 && t_card_up && t_card.button[0] != 0 && wcslen(t_card.sub) > 0);
        CHECK(wcslen(t_card.button) < 16 && t_card.button[15] == 0 && t_card.sub[63] == 0);
        t_alarm_pre_click(0);
        CHECK(strcmp(last_act(), "offday") == 0);
    }
    // 다시 알림: five minutes later, with no server
    fresh();
    at = t_now + 1000;
    list("all", "alarm", 0, 1, at, at + 86400000LL, 1, 1);
    go(1000);
    go(2000);
    t_alarm_card_click(1);
    CHECK(!t_alarm_ringing() && strcmp(last_act(), "snooze") == 0 && g_al[0].fires[0] == t_now + 300000 && g_al[0].nf == 2);
    go(299999);
    CHECK(!t_alarm_ringing());
    go(1);
    CHECK(t_alarm_ringing());

    // nobody there: 3 minutes, again 5 minutes later, three times, then quiet
    fresh();
    at = t_now + 1000;
    list("pc", "alarm", 1, 1, at, 0, 0, 0);
    go(1000);
    for (i = 0; i < 4; ++i) {
        int k;
        CHECK(t_alarm_ringing());
        for (k = 0; k < 179; ++k) go(1000);
        CHECK(t_alarm_ringing());
        go(1000);
        CHECK(!t_alarm_ringing() && strcmp(last_act(), "auto") == 0);
        CHECK(t_card_up == (i == 3));   // given up: a card says it was missed
        go(300000);
    }
    CHECK(!t_alarm_ringing() && g_al[0].nf == 0 && !t_card.button[0] && t_card.life_ms == 600000);
    CHECK(t_sounds == 4 * 7);       // seven steps of loudness each time
    // a timer: one minute
    fresh();
    list("pc", "timer", 0, 1, t_now, 0, 0, 0);
    go(0);
    CHECK(t_alarm_ringing() && t_sounds == 1);
    for (i = 0; i < 60; ++i) go(1000);
    CHECK(!t_alarm_ringing());

    // stopped on another device: the time is gone from the list
    fresh();
    at = t_now;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    go(0);
    CHECK(t_alarm_ringing());
    list("auto", "alarm", 0, 1, at + 86400000LL, 0, 1, 1);
    go(1000);
    CHECK(!t_alarm_ringing() && !t_card_up && g_njobs == 0);
    // Hard alarm continues past the normal auto-snooze limit and a later live fire takes over.
    fresh();
    at = t_now;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    g_al[0].hard = 1; g_al[0].live = at;
    go(0);
    CHECK(t_alarm_ringing());
    go(61 * 60000);
    CHECK(t_alarm_ringing() && g_njobs == 0 && g_ring.at == at);
    g_al[0].live = t_now;
    g_al[0].nf = 0;
    go(1000);
    CHECK(t_alarm_ringing() && g_ring.at == t_now - 1000 && g_njobs == 0);
    t_alarm_card_click(0);
    CHECK(!t_alarm_ringing() && strcmp(last_act(), "stop") == 0);

    // A hard alarm assigned to the phone must not show a missed card on the PC.
    fresh();
    at = t_now - 25LL * 3600000;
    list("phone", "alarm", 0, 1, at, 0, 1, 1);
    g_al[0].hard = 1; g_al[0].live = at; g_al[0].nf = 0;
    go(0);
    CHECK(!t_alarm_ringing() && !t_card_up && g_njobs == 0);

    // the module switched off while it rings
    fresh();
    list("auto", "alarm", 0, 1, t_now, 0, 1, 1);
    go(0);
    g_cfg.module_alarm = 0;
    go(1000);
    CHECK(!t_alarm_ringing() && g_njobs == 0);
    go(1000);
    CHECK(!t_alarm_ringing());
    g_cfg.module_alarm = 1;

    // where: a phone's is never ours; auto is the phone's while nobody is at this PC, but ours with no phone or an old one
    fresh(); list("phone", "alarm", 0, 1, t_now, 0, 0, 0); go(0); CHECK(!t_alarm_ringing());
    fresh(); t_idle = 11 * 60000; list("auto", "alarm", 0, 1, t_now, 0, 1, 1); go(0); CHECK(!t_alarm_ringing() && g_njobs == 0);
    t_idle = 0; go(1000); CHECK(!t_alarm_ringing());   // once left to the phone it stays there
    fresh(); t_idle = 9 * 60000; list("auto", "alarm", 0, 1, t_now, 0, 1, 1); go(0); CHECK(t_alarm_ringing());
    fresh(); t_is_away = 1; list("auto", "alarm", 0, 1, t_now, 0, 1, 1); go(0); CHECK(!t_alarm_ringing());
    fresh(); t_is_away = 1; list("auto", "alarm", 0, 1, t_now, 0, 0, 0); go(0); CHECK(t_alarm_ringing());
    fresh(); t_is_away = 1; list("auto", "alarm", 0, 5, t_now, 0, 1, 4); go(0); CHECK(t_alarm_ringing());
    fresh(); t_is_away = 1; list("pc", "alarm", 0, 1, t_now, 0, 1, 1); go(0); CHECK(t_alarm_ringing());

    // A late auto fire must refresh phone ownership before passing the fire.
    fresh();
    t_is_away = 1;
    at = t_now - 30000;
    list("auto", "alarm", 0, 1, at, 0, 1, 1);
    go(0);
    CHECK(!t_alarm_ringing() && g_hear);
    list("auto", "alarm", 0, 1, at, 0, 0, 0);
    InterlockedIncrement(&g_tries);
    go(1000);
    CHECK(t_alarm_ringing());

    // seen late: first one try to hear from the server, then rung
    fresh();
    list("pc", "alarm", 0, 1, t_now - 9 * 60000, 0, 1, 1);
    go(0);
    CHECK(!t_alarm_ringing() && t_wait == 1000);
    InterlockedIncrement(&g_tries);
    go(1000);
    CHECK(t_alarm_ringing());
    fresh();
    list("pc", "alarm", 0, 1, t_now - 9 * 60000, 0, 1, 1);
    go(0);
    go(14000);
    CHECK(!t_alarm_ringing());
    go(1000);
    CHECK(t_alarm_ringing());       // no answer in 15 s
    // 10 to 60 minutes late: a card only; later nothing
    fresh();
    list("pc", "alarm", 0, 1, t_now - 30 * 60000, 0, 1, 1);
    go(0);
    InterlockedIncrement(&g_tries);
    go(1000);
    CHECK(!t_alarm_ringing() && t_card_up && !t_card.button[0] && t_card.life_ms == 600000 && strcmp(last_act(), "missed") == 0);
    fresh();
    list("pc", "alarm", 0, 1, t_now - 61 * 60000, 0, 1, 1);
    go(0);
    CHECK(!t_alarm_ringing() && !t_card_up && g_njobs == 0);

    // the server's clock, not this PC's
    fresh();
    g_off = 90000;
    list("pc", "alarm", 0, 1, t_now + 90000, 0, 1, 1);
    go(0);
    CHECK(t_alarm_ringing());
    // no pet: a balloon, once
    fresh();
    t_has_pet = 0;
    list("pc", "alarm", 0, 1, t_now, 0, 1, 1);
    go(0);
    go(1000);
    CHECK(t_alarm_ringing() && t_balloons == 1);
    t_has_pet = 1;

    // a restart with no network: the list, and the answer not sent yet, are in the file
    fresh();
    at = t_now + 5000;
    snprintf(g_acct, sizeof(g_acct), "acct1");
    g_off = -1234;
    list("pc", "alarm", 0, 1, at, at + 600000, 1, 1);
    go(6300);
    CHECK(t_alarm_ringing());
    t_alarm_card_click(0);
    CHECK(g_njobs == 1 && g_al[0].nf == 1);
    alarms_save();
    g_n = g_njobs = 0;
    g_off = 0;
    g_acct[0] = 0;
    free(g_raw);
    g_raw = NULL;
    ZeroMemory(g_passed, sizeof(g_passed));
    alarms_load();
    CHECK(strcmp(g_acct, "acct1") == 0 && g_off == -1234 && g_n == 1 && g_njobs == 1 && strcmp(g_jobs[0].act, "stop") == 0 && g_jobs[0].at == at);
    CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == at + 600000);
    go(0);
    CHECK(!t_alarm_ringing());
    // ... and a list read while an answer waits does not bring the stopped time back
    {
        char v[300];
        AimonBuf b = {0};
        put_ll(&b, at);
        aimon_buf_str(&b, ",");
        put_ll(&b, at + 600000);
        snprintf(v, sizeof(v), "{\"now\":1,\"items\":[{\"id\":\"a1\",\"dev\":\"pc\",\"snz\":5,\"fires\":[%s]}]}", b.p ? b.p : "");
        CHECK(take_view(_strdup(v)) && g_n == 1 && g_al[0].nf == 1 && g_al[0].fires[0] == at + 600000);
        // a 다시 알림 the server has already (only its reply was lost) rings once
        lstrcpynA(g_jobs[0].act, "snooze", 8);
        g_jobs[0].w = at + 300000;
        CHECK(take_view(_strdup(v)) && g_al[0].nf == 1);
        g_jobs[0].w = at + 200000;
        CHECK(take_view(_strdup(v)) && g_al[0].nf == 2 && g_al[0].fires[0] == at + 500000 && g_al[0].fires[1] == at + 600000);
        free(b.p);
    }
    g_njobs = 0;
    CHECK(take_view(_strdup("{\"now\":1,\"items\":[],\"phone\":1,\"armed\":2}")) && g_n == 0 && g_armed == 2);

    // A missed hard fire is stored on this device and is not shown twice after a restart.
    CHECK(remember_missed("a1", at));
    alarms_save();
    g_nmissed = 0;
    alarms_load();
    CHECK(!remember_missed("a1", at));

    // three reads of a signed-out identity drop the account's alarms, one does not
    list("pc", "alarm", 0, 1, t_now + 1000000, 0, 1, 1);
    CHECK(!account_ready() && g_n == 1);
    CHECK(!account_ready() && g_n == 1);
    CHECK(!account_ready() && g_n == 0 && !g_acct[0] && g_nmissed == 0);
    g_tries = 0;
    CHECK(t_alarm_guard_idle());   // nobody signed in: a guard has nothing to ring even though no list was ever read


    // The ring window: the slide setting, and a hard 2 alarm always has one (its sums need it); the pet card is the old way.
    fresh();
    t_ring_up = 0;
    g_cfg.module_alarm_slide = 0;
    at = t_now;
    list("pc", "alarm", 0, 1, at, 0, 0, 0);
    go(0);
    CHECK(t_alarm_ringing() && t_card_up && !t_ring_up);
    t_alarm_card_click(0);
    CHECK(!t_alarm_ringing() && strcmp(last_act(), "stop") == 0 && g_jobs[g_njobs - 1].mission == 0);
    fresh();
    g_cfg.module_alarm_slide = 1;
    list("pc", "alarm", 0, 1, at = t_now, 0, 0, 0);
    go(0);
    CHECK(t_alarm_ringing() && t_ring_up && t_ring_slide && t_ring_snooze && !t_card_up);
    t_alarm_card_click(1);
    CHECK(!t_alarm_ringing() && !t_ring_up && strcmp(last_act(), "snooze") == 0);
    fresh();
    g_cfg.module_alarm_slide = 0;
    list("pc", "alarm", 0, 1, at = t_now, 0, 0, 0);
    g_al[0].hard = 2; g_al[0].live = at;
    go(0);
    CHECK(t_alarm_ringing() && t_ring_up && t_ring_mission && !t_ring_snooze && !t_card_up);
    t_alarm_card_click(2);   // the sums were solved
    CHECK(!t_alarm_ringing() && !t_ring_up && strcmp(last_act(), "stop") == 0 && g_jobs[g_njobs - 1].mission == 1);
    {   // the mission flag is sent, kept in the saved file and read back
        char why[64];
        char *r;
        t_last_done[0] = 0;
        r = send_done(&g_jobs[g_njobs - 1], why, sizeof(why));
        free(r);
        CHECK(strstr(t_last_done, "\"mission\":1") && strstr(t_last_done, "\"act\":\"stop\""));
        alarms_save();
        g_njobs = 0;
        alarms_load();
        CHECK(g_njobs >= 1 && g_jobs[g_njobs - 1].mission == 1 && strcmp(g_jobs[g_njobs - 1].act, "stop") == 0);
    }
    g_cfg.module_alarm_slide = 1;
    fresh();

    // An alarm that rings when Aimon quits is handed to the guard even when the list holds nothing else for it.
    fresh();
    list("pc", "alarm", 0, 1, at = t_now, 0, 0, 0);
    go(0);
    CHECK(t_alarm_ringing());
    snprintf(g_acct, sizeof(g_acct), "acct1");
    EnterCriticalSection(&g_cs);
    CHECK(work_pending(FALSE));   // its fire is still in the list (the guard rings it again, up to 10 minutes late)
    g_al[0].nf = 0;
    CHECK(!work_pending(FALSE) && work_pending(TRUE));
    LeaveCriticalSection(&g_cs);
    t_alarm_card_click(0);
    // ... and a ring the program had going is rung again by a program that starts a few seconds later
    fresh();
    list("pc", "alarm", 0, 1, at = t_now, 0, 0, 0);
    go(10000);
    CHECK(t_alarm_ringing() && g_ring.at == at);
    g_acct[0] = 0;
    t_alarm_card_click(0);

    // How often the guard reads the list: the program has the long poll, the guard 8 s while it rings, 60 s, and 15 s before a ring.
    fresh();
    list("pc", "alarm", 0, 1, t_now + 600000, 0, 0, 0);
    CHECK(poll_ms() == AL_POLL_MS);
    g_guard = TRUE;
    CHECK(poll_ms() == 60000);
    g_al[0].fires[0] = t_now + 40000;
    CHECK(poll_ms() == 25000);
    g_al[0].fires[0] = t_now + 5000;
    CHECK(poll_ms() == 1000);
    g_al[0].fires[0] = t_now;
    go(0);
    CHECK(t_alarm_ringing() && poll_ms() == 8000);
    t_alarm_card_click(0);
    g_guard = FALSE;
    // the module switched off or on is told to the worker (it saves, and the Task Scheduler backstop follows)
    fresh();
    g_dirty = 0;
    g_cfg.module_alarm = 0;
    t_alarm_step();
    CHECK(g_dirty == 1);
    g_dirty = 0;
    g_cfg.module_alarm = 1;
    t_alarm_step();
    CHECK(g_dirty == 1);

    {   // ownership: a guard in another thread holds the alarms; the program asks, waits and takes them once it lets go
        OwnerHold h;
        AlarmOwner mine;
        alarm_owner_close(&g_owner);   // the setup's t_alarm_start took them on this thread
        g_inited = FALSE;
        g_owner_open = FALSE;
        g_own_wait = FALSE;
        g_guard = FALSE;
        owner_hold_start(&h);
        CHECK(h.held);
        t_alarm_start();
        CHECK(!g_inited && g_own_wait && alarm_owner_open(&mine, OWNER_MUTEX, OWNER_REQUEST) && alarm_owner_requested(&mine));
        own_retry(NULL, 0, 0, 0);
        CHECK(!g_inited && g_own_wait);
        owner_hold_stop(&h);
        own_retry(NULL, 0, 0, 0);
        CHECK(g_inited && !g_own_wait);
        alarm_owner_close(&mine);
        // a stale request with no program alive is not a request; with one it is
        g_guard = TRUE;
        alarm_owner_request(&g_owner);
        CHECK(!t_alarm_guard_asked());
        {
            HANDLE inst = CreateMutexW(NULL, FALSE, INSTANCE_MUTEX);
            alarm_owner_request(&g_owner);
            CHECK(t_alarm_guard_asked());
            alarm_owner_request(&g_owner);
            CloseHandle(inst);
            CHECK(!t_alarm_guard_asked());
        }
        alarm_owner_clear_request(&g_owner);
        g_guard = FALSE;
        alarm_owner_close(&g_owner);
        g_owner_open = FALSE;
        // a guard that cannot start while the program holds the alarms
        g_inited = FALSE;
        g_own_wait = FALSE;
        owner_hold_start(&h);
        g_guard = TRUE;
        t_alarm_start();
        CHECK(!g_inited && !g_own_wait);
        owner_hold_stop(&h);
        g_guard = FALSE;
        g_owner_open = FALSE;
        t_alarm_start();   // leave the alarms started for the rest of the file
        CHECK(g_inited);
    }

    {   // the upcoming notice: pre minutes before the next regular ring, once, with a button that skips that ring
        long long fire, snz;
        char why[64];
        g_cfg.module_alarm_slide = 1;
        fresh();
        ZeroMemory(g_noticed, sizeof(g_noticed));
        g_pre_until = 0;
        fire = t_now + 30 * 60000LL;
        #define LIST_PRE(dev, kind, pre, snooze, fires) list_pre(dev, kind, pre, snooze, fires)
        {
            char fl[64];
            ll_str(fl, fire);
            LIST_PRE("pc", "alarm", 15, 0, fl);
            CHECK(g_al[0].pre == 15 && g_al[0].snooze == 0);
            go(0);
            CHECK(!t_card_up && t_wait == 30000);                      // 30 minutes out, notice at 15
            go(14 * 60000LL);
            CHECK(!t_card_up);
            go(60000);                                                 // 15 minutes before
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && t_card.button[0] && t_card.close[0] && wcslen(t_card.when) == 5 &&
                  wcscmp(t_card.title, L"\xae30\xc0c1") == 0 && wcscmp(t_card.sub, text_in(1, T_AQ_HEAD_NONE)) == 0 &&
                  wcscmp(t_card.button, text_in(1, T_AQ_JUST_TODAY)) == 0);   // the ring is today: 오늘만 끄기; nothing rings after it
            CHECK(t_card.life_ms == 60000 && !t_alarm_ringing());
            go(2000);
            CHECK(t_card_up);                                          // still on show: the click below is the one
            // skip this once: that ring leaves the list, the answer is a change of the alarm
            t_card_up = FALSE;                                         // the click hides the card first, as secretary.c does
            t_alarm_pre_click(0);
            CHECK(strcmp(last_act(), "skip") == 0 && g_jobs[g_njobs - 1].at == fire && g_al[0].nf == 0);
            CHECK(!t_card_up);                                         // her card waits for the server's answer
            go(2000);
            CHECK(!t_card_up);                                         // once per ring: no notice comes back
            {
                Job sj = g_jobs[g_njobs - 1];
                CHECK(job_effect(&sj, "{\"stored\":true}") == 1 && !g_skip_stale);
                CHECK(job_effect(&sj, "{\"stored\":false}") == 0 && g_skip_stale == 1);
                InterlockedExchange(&g_skip_stale, 0);
                conf_post(&sj, job_effect(&sj, "{}"));
                go(0);
                CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && t_card.button[0] && !t_card.close[0] && wcslen(t_card.when) > 5);
                CHECK(wcscmp(t_card.title, L"\xae30\xc0c1") == 0 && !t_card.sub[0] && t_card.life_ms == 60000);   // no ring after it in this list
                // 되돌리기: through the same queue; the ring is back in the list
                t_alarm_pre_click(0);
                CHECK(strcmp(last_act(), "unskip") == 0 && g_jobs[g_njobs - 1].at == fire && g_al[0].nf == 1 && g_al[0].fires[0] == fire && g_pre_mode == 0);
                t_last_set[0] = 0;
                sj = g_jobs[g_njobs - 1];
                free(send_done(&sj, why, sizeof(why)));
                CHECK(strstr(t_last_set, "\"patch\":{\"skipNext\":0,\"skipAt\":") && strstr(t_last_set, "},\"w\":"));   // that ring only, with the press time
                CHECK(job_effect(&sj, "{}") == 2);
                conf_post(&sj, 2);
                go(0);
                CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM && !t_card.button[0] && wcsstr(t_card.when, L"\xb2e4\xc2dc") != NULL);
            }
            g_njobs = 1;   // the skip job is the one checked next
            t_last_set[0] = 0;
            free(send_done(&g_jobs[g_njobs - 1], why, sizeof(why)));
            CHECK(strstr(t_last_set, "\"skipNext\":1") && strstr(t_last_set, "\"skipAt\":") && !strstr(t_last_set, "\"act\""));
            strcpy(why, "\"skipAt\":");
            ll_str(why + strlen(why), fire);
            CHECK(strstr(t_last_set, why) != NULL);
            // 열기 opens the clock window once, and never closes it
            t_clock_up = 0; t_clock_opened = 0;
            t_alarm_pre_click(1);
            t_clock_up = 1;
            t_alarm_pre_click(1);
            CHECK(t_clock_opened == 1);
            t_clock_up = 0;
            // the server refused (the ring had changed): a card says so
            InterlockedExchange(&g_skip_stale, 1);
            t_card_up = FALSE;
            go(0);
            CHECK(t_card_up && wcscmp(t_card.title, text_in(1, T_AL_SKIP_STALE)) == 0);
            // a repeating alarm: the card names the next ring (the first after the skipped one, from the list the server answered)
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            g_pre_mode = 0;
            ll_str(fl, fire);
            strcat(fl, ",");
            ll_str(fl + strlen(fl), fire + 24 * 3600000LL);
            LIST_PRE("pc", "alarm", 30, 0, fl);
            go(0);
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && g_pre_mode == 0);
            t_alarm_pre_click(0);
            {
                Job sj = g_jobs[g_njobs - 1];
                LIST_PRE("pc", "alarm", 30, 0, fl + strlen(fl) - 13);   // the server's answer: only the later ring
                g_njobs = 0;
                conf_post(&sj, 1);
                go(0);
                CHECK(t_card_up && t_card.button[0] && g_pre_mode == 1 && wcsstr(t_card.sub, text_in(1, T_CL_TOMORROW)) != NULL && wcsstr(t_card.sub, L"\xb2e4\xc74c") != NULL);
            }
            // a one-time alarm: it stays off, and 되돌리기 turns it on again
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            g_pre_mode = 0;
            t_pre_days = 0;
            ll_str(fl, fire);
            LIST_PRE("pc", "alarm", 30, 0, fl);
            go(0);
            CHECK(t_card_up && g_pre_mode == 0);
            t_alarm_pre_click(0);
            {
                Job sj = g_jobs[g_njobs - 1];
                g_njobs = 0;
                conf_post(&sj, 1);
                go(0);
                CHECK(t_card_up && t_card.button[0] && wcscmp(t_card.sub, text_in(1, T_AL_ONCE_OFF)) == 0);
                t_alarm_pre_click(0);
                CHECK(strcmp(last_act(), "reon") == 0);
                t_last_set[0] = 0;
                sj = g_jobs[g_njobs - 1];
                free(send_done(&sj, why, sizeof(why)));
                CHECK(strstr(t_last_set, "\"patch\":{\"skipNext\":0,\"skipAt\":") && !strstr(t_last_set, "\"on\":1"));   // never on:1, which would set another day
            }
            t_pre_days = 127;
            // the ring was turned off on another device: the notice that was open closes at the next list
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            g_pre_mode = 0;
            ll_str(fl, fire);
            LIST_PRE("pc", "alarm", 30, 0, fl);
            go(0);
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE);
            LIST_PRE("pc", "alarm", 30, 0, "");
            go(1000);
            CHECK(!t_card_up && !g_pre_until);
            // the answer keeps a 다시 알림 time before it
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            snz = t_now + 10 * 60000LL;
            ll_str(fl, snz);
            strcat(fl, ",");
            ll_str(fl + strlen(fl), fire);
            LIST_PRE("pc", "alarm", 30, snz + 3000, fl);
            EnterCriticalSection(&g_cs);
            CHECK(next_regular(&g_al[0], t_now) == fire);              // the 다시 알림 is not the alarm's own time
            LeaveCriticalSection(&g_cs);
            go(0);
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE);   // its notice is for the regular ring, due now (30 min before)
            t_alarm_pre_click(0);
            CHECK(g_njobs && g_jobs[g_njobs - 1].at == fire && g_al[0].nf == 1 && g_al[0].fires[0] == snz);   // only the skipped ring left
            // nothing for a timer, for pre 0, for the phone's alarm, or a ring less than 30 s away
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            ll_str(fl, fire);
            LIST_PRE("pc", "timer", 30, 0, fl);
            go(0);
            CHECK(!t_card_up);
            LIST_PRE("pc", "alarm", 0, 0, fl);
            go(0);
            CHECK(!t_card_up);
            LIST_PRE("phone", "alarm", 30, 0, fl);
            go(0);
            CHECK(!t_card_up);
            ll_str(fl, t_now + 20000);
            LIST_PRE("pc", "alarm", 30, 0, fl);
            go(0);
            CHECK(!t_card_up);                                         // the ring is here
            // made inside its window (10 minutes before, pre 30): at once, the card stays until the ring is 30 s away
            ll_str(fl, t_now + 10 * 60000LL);
            LIST_PRE("pc", "alarm", 30, 0, fl);
            go(0);
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && t_card.life_ms == 60000);
            // no pet: a balloon
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            t_has_pet = 0;
            LIST_PRE("pc", "alarm", 30, 0, fl);
            go(0);
            CHECK(t_balloons == 1);
            t_has_pet = 1;
            // the guard shows the time and the name in its own balloon, without buttons
            fresh();
            ZeroMemory(g_noticed, sizeof(g_noticed));
            g_pre_until = 0;
            g_guard = TRUE;
            LIST_PRE("pc", "alarm", 30, 0, fl);
            t_guard_balloons = 0;
            g_guard_balloon = t_guard_balloon;
            go(0);
            CHECK(t_guard_balloons == 1 && !t_card_up);
            g_guard = FALSE;
            g_guard_balloon = NULL;
        }
        #undef LIST_PRE
        fresh();
        g_n = 0;
    }

    {   // 오늘 끄기: every alarm silent until the next 0:00; the notice has the button only for a ring before it
        long long mid, fire, tom;
        char fl[96], tmp[40], why[96];
        SYSTEMTIME ut, lt;
        FILETIME ft;
        ULARGE_INTEGER uu;
        Job oj;

        g_cfg.module_alarm_slide = 1;
        fresh();
        ZeroMemory(g_noticed, sizeof(g_noticed));
        g_pre_until = 0;
        g_today_off = 0;
        mid = next_midnight();
        CHECK(mid > t_now && mid - t_now <= 25 * 3600000LL);
        uu.QuadPart = (unsigned long long)mid * 10000ULL + 116444736000000000ULL;   // it is a local 0:00
        ft.dwLowDateTime = uu.LowPart;
        ft.dwHighDateTime = uu.HighPart;
        CHECK(FileTimeToSystemTime(&ft, &ut) && SystemTimeToTzSpecificLocalTime(NULL, &ut, &lt) && lt.wHour == 0 && lt.wMinute == 0);
        t_now = mid - 6 * 3600000LL;                               // about 18:00 local
        mid = next_midnight();
        CHECK(mid > t_now && mid - t_now <= 7 * 3600000LL);
        fire = t_now + 30 * 60000LL;
        tom = fire + 24 * 3600000LL;                               // tomorrow's ring, after 0:00
        ll_str(fl, fire);
        strcat(fl, ",");
        ll_str(fl + strlen(fl), tom);
        list_pre("pc", "alarm", 15, 0, fl);
        go(0);
        go(14 * 60000LL);
        go(60000);
        CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && t_card.button[0] && t_card.button2[0] &&
              wcscmp(t_card.button2, text_in(1, T_AL_OFFDAY)) == 0);
        CHECK(t_alarm_off_until() == 0);
        // 오늘 끄기: one queued job; today's rings leave the list, tomorrow's stay; the alarms are off until 0:00
        t_card_up = FALSE;
        t_alarm_pre_click(2);
        CHECK(g_njobs == 1 && strcmp(last_act(), "offday") == 0 && g_jobs[0].at == mid && g_jobs[0].w == t_now);
        CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == tom);
        CHECK(t_alarm_off_until() == mid);
        // it survives a restart: the file keeps the job and the list, and the load applies the job again
        snprintf(g_acct, sizeof(g_acct), "acct1");
        free(g_raw);
        g_raw = _strdup("{\"now\":1,\"items\":[],\"phone\":0,\"armed\":0}");
        alarms_save();
        oj = g_jobs[0];
        g_n = g_njobs = 0;
        g_today_off = 0;
        g_acct[0] = 0;
        alarms_load();
        CHECK(g_njobs == 1 && strcmp(g_jobs[0].act, "offday") == 0 && g_jobs[0].at == oj.at && g_jobs[0].w == oj.w && t_alarm_off_until() == mid);
        // what goes to the server: the account call, no alarm id and no answer act
        t_last_off[0] = 0;
        free(send_done(&oj, why, sizeof(why)));
        CHECK(strstr(t_last_off, "\"req\":\"pca") && strstr(t_last_off, "\"on\":1") && !strstr(t_last_off, "\"id\"") && !strstr(t_last_off, "\"act\""));
        CHECK(job_effect(&oj, "{}") == 3);
        // the server's view has the window end: parsed, and a timer is not touched by it
        {
            char v[400];
            strcpy(v, "{\"now\":1,\"items\":[{\"id\":\"a1\",\"kind\":\"alarm\",\"label\":\"x\",\"on\":1,\"dev\":\"pc\",\"snz\":5,\"rev\":1,\"fires\":[]},"
                       "{\"id\":\"t1\",\"kind\":\"timer\",\"label\":\"t\",\"on\":1,\"dev\":\"pc\",\"rev\":1,\"fires\":[");
            ll_str(tmp, t_now + 600000LL);
            strcat(v, tmp);
            strcat(v, "]}],\"phone\":0,\"armed\":0,\"off\":");
            ll_str(tmp, mid);
            strcat(v, tmp);
            strcat(v, "}");
            g_njobs = 0;
            g_today_off = 0;
            CHECK(read_view(v) && g_today_off == mid && t_alarm_off_until() == mid);
            CHECK(g_n == 2 && g_al[1].nf == 1);
            // an offday job applied over a view that does not have it yet drops only the alarm's rings, never a timer's
            g_today_off = 0;
            apply_done(&oj);
            CHECK(g_al[1].nf == 1 && g_today_off == mid);
        }
        // an answer with an old view (off 0) after a 다시 켜기: stays on
        g_today_off = 0;
        CHECK(t_alarm_off_until() == 0);
        // the day ends by itself, with no write
        g_today_off = mid;
        t_now = mid;
        CHECK(t_alarm_off_until() == 0);
        // 날짜까지 (offto): `to` is the first day they ring again, with the press time; a stale refusal is said
        {
            Job tj;
            char wy[160];
            g_today_off = 0;
            g_njobs = 0;
            t_alarm_off_to(mid + 2 * 86400000LL);
            CHECK(g_njobs == 1 && strcmp(last_act(), "offto") == 0 && g_today_off == mid + 2 * 86400000LL);
            tj = g_jobs[0];
            t_last_off[0] = 0;
            free(send_done(&tj, wy, sizeof(wy)));
            CHECK(strstr(t_last_off, "\"on\":1") && strstr(t_last_off, "\"to\":\"") && strstr(t_last_off, "\"w\":"));
            CHECK(job_effect(&tj, "{\"stored\":false,\"reason\":\"stale\"}") == 0 && g_skip_stale == 2);
            {   // the same date whatever this PC's clock is off by (the server's ms are UTC)
                static const long long OFF[] = {80, 2000, -2000};
                long long keep = g_off;
                char want[64] = "";
                const char *p = strstr(t_last_off, "\"to\":\"");
                int k;
                if (p) snprintf(want, sizeof(want), "%.17s", p);
                for (k = 0; k < 3; ++k) {
                    g_off = OFF[k];
                    t_last_off[0] = 0;
                    free(send_done(&tj, wy, sizeof(wy)));
                    CHECK(want[0] && strstr(t_last_off, want));
                }
                g_off = keep;
            }
            g_skip_stale = 0;
            g_njobs = 0;
            g_today_off = 0;
        }
        // the answer card, then 되돌리기 through the same queue
        t_now = mid - 6 * 3600000LL;
        fresh();
        {   // today's ring (dropped by the off) and one tomorrow: the answer names tomorrow's
            char tmp2[40];
            ll_str(fl, t_now + 3 * 3600000LL);
            strcat(fl, ",");
            ll_str(tmp2, mid + 7 * 3600000LL);
            strcat(fl, tmp2);
        }
        list_pre("pc", "alarm", 15, 0, fl);
        g_njobs = 0;
        t_alarm_off_today(TRUE);
        CHECK(g_njobs == 1 && t_alarm_off_until() == mid && g_al[0].nf == 1 && g_al[0].fires[0] == mid + 7 * 3600000LL);
        oj = g_jobs[0];
        t_card_up = FALSE;
        conf_post(&oj, 3);
        go(0);
        {
            WCHAR hm2[16], want_next[64];
            clock_text(mid + 7 * 3600000LL, hm2, 16);
            _snwprintf(want_next, 64, text_in(1, T_AQ_NEXT_IS), text_in(1, T_CL_TOMORROW), hm2);
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && wcscmp(t_card.title, text_in(1, T_AL_OFFDAY_ALL)) == 0 &&
                  wcscmp(t_card.sub, want_next) == 0 && t_card.button[0] && !t_card.button2[0] && g_pre_mode == 2 && t_card.when[0] == 0 && t_card.life_ms == 60000);
        }
        t_alarm_pre_click(0);
        CHECK(g_njobs == 2 && strcmp(last_act(), "onday") == 0 && t_alarm_off_until() == 0 && g_pre_mode == 0);
        oj = g_jobs[g_njobs - 1];
        t_last_off[0] = 0;
        free(send_done(&oj, why, sizeof(why)));
        CHECK(strstr(t_last_off, "\"on\":0") && !strstr(t_last_off, "\"id\""));
        CHECK(job_effect(&oj, "{}") == 4);
        t_card_up = FALSE;
        conf_post(&oj, 4);
        go(0);
        CHECK(t_card_up && wcscmp(t_card.when, text_in(1, T_AL_OFFDAY_ON)) == 0);
        // a ring after 0:00 gets 지금 끄기 only
        fresh();
        ZeroMemory(g_noticed, sizeof(g_noticed));
        g_pre_until = 0;
        g_today_off = 0;
        t_now = mid - 6 * 3600000LL;
        ll_str(fl, mid + 30 * 60000LL);                            // 0:30, the notice (2 h before) comes at 22:30
        list_pre("pc", "alarm", 120, 0, fl);
        t_card_up = FALSE;
        go(0);
        go(mid + 30 * 60000LL - 130 * 60000LL - t_now);
        go(10 * 60000LL);
        CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && t_card.button[0] && !t_card.button2[0] && t_now < mid &&
              wcscmp(t_card.button, text_in(1, T_AQ_JUST_TOMORROW)) == 0 && wcscmp(t_card.sub, text_in(1, T_AQ_HEAD_NONE)) == 0);
        g_njobs = 0;
        g_today_off = 0;
        fresh();
        g_n = 0;
    }

    {   // a waiting 다시 알림 holds nothing: another alarm's notice comes inside its 30 min snooze
        long long a2 = t_now + 45 * 60000LL;
        fresh();
        at = t_now + 1000;
        list2(at, a2);
        go(1000);
        CHECK(t_alarm_ringing());
        t_alarm_card_snooze(30);
        CHECK(g_pre_mode == 6 && t_card_up);
        go(15 * 60000LL);   // a2 rings at 45 min: its notice (30 min before) is due now, inside the snooze
        CHECK(g_pre_mode == 0 && strcmp(g_pre_id, "a2") == 0 && t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE);
    }
    {   // a card that takes the place of the upcoming notice ends its hold: the next look drops it
        SecretaryCard o;
        long long f = t_now + 31 * 60000LL;
        fresh();
        list("all", "alarm", 0, 1, f, 0, 1, 1);
        go(61000);
        CHECK(g_pre_mode == 0 && t_card_up && g_pre_until != 0);
        memset(&o, 0, sizeof o);
        o.kind = SECRETARY_CARD_ALARM;
        t_card_show(&o);
        go(0);
        CHECK(g_pre_until == 0 && g_pre_mode == 0 && g_pre_id[0] == 0 && t_card.kind == SECRETARY_CARD_ALARM);
    }
    {   // a snooze stopped on the phone or the web page: its card goes at the next look
        fresh();
        at = t_now + 1000;
        list("all", "alarm", 0, 1, at, at + 86400000LL, 1, 1);
        go(1000);
        t_alarm_card_snooze(10);
        CHECK(g_pre_mode == 6 && t_card_up);
        list("all", "alarm", 0, 2, at + 86400000LL, 0, 1, 1);   // the snooze is no longer in the list
        go(1000);
        CHECK(!t_card_up && g_pre_mode == 0 && g_pre_until == 0);
    }
    {   // 되돌리기 after its minute ran out: the card is gone and nothing is sent
        long long f = t_now + 31 * 60000LL;
        int n;
        fresh();
        list("all", "alarm", 0, 1, f, 0, 1, 1);
        go(61000);   // the notice (30 min before) is due
        CHECK(g_pre_mode == 0 && t_card_up);
        t_alarm_pre_click(0);   // 지금 끄기: skip
        CHECK(strcmp(last_act(), "skip") == 0);
        {
            Job sj = g_jobs[g_njobs - 1];
            conf_post(&sj, job_effect(&sj, "{}"));
        }
        go(0);
        CHECK(t_card_up && g_pre_mode == 1);
        go(61000);   // its minute ran out: the card goes with the hold
        CHECK(!t_card_up && g_pre_mode == 0 && g_pre_id[0] == 0);
        n = g_njobs;
        t_alarm_pre_click(0);
        CHECK(g_njobs == n);   // no 'skip' is queued by a late click
    }

    {   // the ring's second line: a hard 2 alarm has no 다시 알림 line; its tone note stays when the music could not play
        WCHAR sub[64];
        g_ring.snz = 5;
        g_ring.hard = 2;
        g_ring.tone_why[0] = 0;
        ring_sub(sub, 64);
        CHECK(sub[0] == 0);
        strcpy(g_ring.tone_why, "no file");
        g_ring.level = 0;
        ring_sub(sub, 64);
        CHECK(wcscmp(sub, text_in(1, T_AL_TONE_OFF)) == 0);
        g_ring.hard = 1;
        ring_sub(sub, 64);
        CHECK(wcsstr(sub, L"5") != NULL && wcsstr(sub, text_in(1, T_AL_TONE_OFF)) != NULL);
        g_ring.tone_why[0] = 0;
        ring_sub(sub, 64);
        CHECK(wcsstr(sub, L"5") != NULL && wcsstr(sub, text_in(1, T_AL_TONE_OFF)) == NULL);
        g_ring.hard = 0;
    }

    {   // F4: an alarm's own music: the tone field, the file kinds, the part decoded, the ring with it, the fallback
        static const char HEX[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        char v[700], why[160];
        AlarmTone t;
        WCHAR wav_path[MAX_PATH], flac_path[MAX_PATH], tmp[MAX_PATH];
        BYTE *pcm, *d;
        DWORD len = 0, n;
        HANDLE f;
        int frames;

        // the field as the server lists it; an invalid one rings the default
        snprintf(v, sizeof(v), "{\"now\":1,\"items\":[{\"id\":\"a1\",\"kind\":\"alarm\",\"label\":\"x\",\"on\":1,\"dev\":\"auto\",\"rev\":1,\"fires\":[1],"
                 "\"tone\":{\"k\":\"%s\",\"n\":\"Wake up.MP3\",\"s\":500,\"e\":1500}},"
                 "{\"id\":\"a2\",\"kind\":\"alarm\",\"on\":1,\"dev\":\"auto\",\"rev\":1,\"fires\":[1],\"tone\":{\"k\":\"%s\",\"n\":\"a.ogg\",\"s\":0,\"e\":900}},"
                 "{\"id\":\"a3\",\"kind\":\"alarm\",\"on\":1,\"dev\":\"auto\",\"rev\":1,\"fires\":[1],\"tone\":{\"k\":\"%s\",\"n\":\"a.wav\",\"s\":0,\"e\":200000}},"
                 "{\"id\":\"a4\",\"kind\":\"alarm\",\"on\":1,\"dev\":\"auto\",\"rev\":1,\"fires\":[1]}]}", HEX, HEX, HEX);
        CHECK(read_view(v) && g_n == 4);
        CHECK(g_al[0].has_tone && strcmp(g_al[0].tone.k, HEX) == 0 && strcmp(g_al[0].tone.n, "Wake up.MP3") == 0 && g_al[0].tone.s == 500 && g_al[0].tone.e == 1500);
        CHECK(!g_al[1].has_tone && !g_al[2].has_tone && !g_al[3].has_tone);   // ogg, over 3 minutes, absent
        CHECK(tone_ext("a.FLAC") && strcmp(tone_ext("a.FLAC"), "flac") == 0 && tone_ext("a.m4a") && tone_ext("a.aac") && tone_ext("a.wav"));
        CHECK(!tone_ext("a.opus") && !tone_ext("a.ogg") && !tone_ext("noext") && !tone_ext("a."));
        CHECK(tone_hex_ok(HEX) && !tone_hex_ok("ABC") && !tone_hex_ok("zz23456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
        memcpy(&t, &g_al[0].tone, sizeof(t));
        CHECK(tone_valid(&t));
        t.e = t.s;
        CHECK(!tone_valid(&t));
        t.e = t.s + TONE_MAX_MS;
        CHECK(tone_valid(&t));
        t.e++;
        CHECK(!tone_valid(&t));
        CHECK(tone_path(&g_al[0].tone, tmp, MAX_PATH) && wcsstr(tmp, L"\\tones\\") && wcsstr(tmp, L".mp3"));

        // a generated WAV: 2 s, 22050 Hz, mono, sample i = (i % 100) * 100; the part 0.5 s..1.5 s
        GetTempPathW(MAX_PATH - 40, wav_path);
        lstrcatW(wav_path, L"aimon_tone_test.wav");
        n = 22050 * 2;
        d = (BYTE *)calloc(1, 44 + n * 2);
        if (d) {
            DWORD k;
            memcpy(d, "RIFF", 4); put32(d + 4, 36 + n * 2); memcpy(d + 8, "WAVEfmt ", 8); put32(d + 16, 16);
            put32(d + 20, 1 | 1 << 16); put32(d + 24, 22050); put32(d + 28, 22050 * 2); put32(d + 32, 2 | 16 << 16);
            memcpy(d + 36, "data", 4); put32(d + 40, n * 2);
            for (k = 0; k < n; ++k) { short sv = (short)((k % 100) * 100); d[44 + 2 * k] = (BYTE)sv; d[45 + 2 * k] = (BYTE)(sv >> 8); }
            f = CreateFileW(wav_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, d, 44 + n * 2, &w, NULL); CloseHandle(f); }
            free(d);
        }
        pcm = tone_decode(wav_path, 500, 1500, &len, why, sizeof(why));
        printf("tone wav part: %lu bytes (%s)\n", (unsigned long)len, pcm ? "ok" : why);
        CHECK(pcm != NULL);
        if (pcm) {
            frames = (int)(len - 44) / 2;
            CHECK(memcmp(pcm, "RIFF", 4) == 0 && abs(frames - 22050) <= 2);
            CHECK((short)(pcm[44] | pcm[45] << 8) == (short)((11025 % 100) * 100));   // the part starts at 0.5 s to the frame
            CHECK((short)(pcm[44 + 2 * 99] | pcm[45 + 2 * 99] << 8) == (short)(((11025 + 99) % 100) * 100));
            free(pcm);
        }
        // past the end of the file: the part ends where the file does; a part with no sound, a missing file, a broken file say why
        pcm = tone_decode(wav_path, 1500, 5000, &len, why, sizeof(why));
        CHECK(pcm && abs((int)(len - 44) / 2 - 11025) <= 2);
        free(pcm);
        pcm = tone_decode(wav_path, 3000, 4000, &len, why, sizeof(why));
        CHECK(!pcm && why[0]);
        pcm = tone_decode(L"C:\\no\\such\\file.mp3", 0, 1000, &len, why, sizeof(why));
        CHECK(!pcm && why[0]);
        DeleteFileW(wav_path);

        // the committed FLAC (tools/make_tone_fixture.py): 1 s, 8000 Hz, sample i = (i % 50) * 200 - 5000; the part 0.25 s..0.75 s
        lstrcpyW(flac_path, L"tools\\tone_test.flac");
        pcm = tone_decode(flac_path, 250, 750, &len, why, sizeof(why));
        printf("tone flac part: %lu bytes (%s)\n", (unsigned long)len, pcm ? "ok" : why);
        CHECK(pcm != NULL);
        if (pcm) {
            CHECK(abs((int)(len - 44) / 2 - 4000) <= 2);
            CHECK((short)(pcm[44] | pcm[45] << 8) == (short)((2000 % 50) * 200 - 5000));
            CHECK((short)(pcm[44 + 2 * 60] | pcm[45 + 2 * 60] << 8) == (short)(((2000 + 60) % 50) * 200 - 5000));
            // scaled: half the samples
            d = (BYTE *)malloc(len);
            if (d) {
                tone_wav_scaled(pcm, len, d, 0.5);
                CHECK(memcmp(d, pcm, 44) == 0 && (short)(d[44 + 2 * 49] | d[45 + 2 * 49] << 8) == (short)(((short)(pcm[44 + 2 * 49] | pcm[45 + 2 * 49] << 8)) / 2));
                free(d);
            }
        }

        // the rise gain and the loop seam of the player's fill
        CHECK(tone_rise_gain(0, TRUE) > 0.199 && tone_rise_gain(0, TRUE) < 0.201 && tone_rise_gain(60000, TRUE) == 1.0 && tone_rise_gain(0, FALSE) == 1.0);
        CHECK(tone_rise_gain(30000, TRUE) > 0.599 && tone_rise_gain(30000, TRUE) < 0.601);
        {
            BYTE w[44 + 10 * 2];
            short o[25];
            DWORD pos = 0, got, i2;
            memset(w, 0, sizeof(w));
            memcpy(w, "RIFF", 4);
            w[22] = 1; w[24] = 0x40; w[25] = 0x1f; w[34] = 16;   // 1 channel, 8000 Hz, 16 bit
            for (i2 = 0; i2 < 10; ++i2) { short v = (short)(1000 * (i2 + 1)); w[44 + 2 * i2] = (BYTE)v; w[45 + 2 * i2] = (BYTE)(v >> 8); }
            got = tone_pcm_fill(w, sizeof(w), &pos, o, 25, TRUE, 1.0, 1.0);
            CHECK(got == 25 && o[0] == 1000 && o[9] == 10000 && o[10] == 1000 && o[11] == 2000 && o[24] == 5000 && pos == 5);   // the sample after the last is the first
            pos = 0;
            got = tone_pcm_fill(w, sizeof(w), &pos, o, 25, FALSE, 1.0, 1.0);
            CHECK(got == 10 && o[9] == 10000 && o[10] == 0 && o[24] == 0);   // no loop: silence after the end
            pos = 0;
            tone_pcm_fill(w, sizeof(w), &pos, o, 10, TRUE, 0.2, 1.0);
            CHECK(o[0] == 200 && o[9] > 8000 && o[9] < 10000 && o[5] > o[4] * 1 && o[5] > 3000 && o[5] < 6000);   // the gain moves inside the buffer
        }

        // the ring: the part loops with the rise inside the player
        fresh();
        list("auto", "alarm", 1, 1, t_now + 25000, 0, 1, 1);
        g_al[0].has_tone = TRUE;
        memcpy(&g_al[0].tone, &t, sizeof(t));
        g_al[0].tone.s = 250;
        g_al[0].tone.e = 750;
        ZeroMemory(g_tz, sizeof(g_tz));
        if (pcm) {
            ToneSlot *z = tone_slot(&g_al[0].tone, TRUE);
            z->wav = pcm;   // handed over
            z->len = len;
            pcm = NULL;
        }
        go(25000);
        CHECK(t_alarm_ringing() && g_ring.has_tone && !g_ring.tone_why[0] && t_players == 1 && t_player_loop && t_player_rise && t_player_len > 44);
        {   // the voice dies mid-ring: the default sound takes over and says why
            int before = t_sounds;
            t_player_dead = TRUE;
            go(1000);
            CHECK(t_players == 0 && !g_ring.has_tone && g_ring.tone_why[0] && t_sounds > before && (wcsstr(t_card.sub, TX(T_AL_TONE_OFF)) || wcsstr(t_ring_sub, TX(T_AL_TONE_OFF))));
            t_player_dead = FALSE;
        }
        t_alarm_card_click(0);
        // a tone whose file is not on this PC: the default sound rings and the card says so
        free(g_tz[0].wav);
        ZeroMemory(g_tz, sizeof(g_tz));
        fresh();
        list("auto", "alarm", 0, 1, t_now + 25000, 0, 1, 1);
        g_al[0].has_tone = TRUE;
        memcpy(&g_al[0].tone, &t, sizeof(t));
        go(25000);
        CHECK(t_alarm_ringing() && t_loud && g_ring.tone_why[0] && (wcsstr(t_card.sub, TX(T_AL_TONE_OFF)) || wcsstr(t_ring_sub, TX(T_AL_TONE_OFF))));
        t_alarm_card_click(0);
        fresh();
        g_n = 0;
    }

    {   // 잠결 끄기 방지: the sums are the only stop, the awake check follows, and nothing done here turns it off
        long long f, sn, later;
        int round;
        g_cfg.module_alarm = 1;
        fresh();
        ZeroMemory(g_asked, sizeof(g_asked));
        later = t_now + 24 * 3600000LL;
        f = t_now + 1000;
        list_guard(f, 0, 0, 0, 0);
        CHECK(g_al[0].guard == 1 && g_al[0].hard == 2 && g_al[0].chk == 0);
        go(1000);
        CHECK(t_alarm_ringing() && t_ring_up && t_ring_mission && !t_ring_snooze && g_ring.rise);
        CHECK(t_ring_sums == 5);   // five sums, as on the phone
        t_alarm_card_click(0);   // a balloon click: not the sums
        t_alarm_card_snooze(5);
        CHECK(t_alarm_ringing() && !g_njobs);

        for (round = 1; round <= 3; ++round) {
            char why[64];
            t_alarm_card_click(2);
            sn = t_now + 7 * 60000;
            CHECK(!t_alarm_ringing() && strcmp(last_act(), "stop") == 0 && g_al[0].chk == round && g_al[0].snooze == sn);
            CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == sn);
            t_last_done[0] = 0;
            free(send_done(&g_jobs[g_njobs - 1], why, sizeof(why)));
            CHECK(strstr(t_last_done, "\"mission\":1"));
            CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && !t_card.button[0] && g_pre_mode == 6);
            g_njobs = 0;
            go(5 * 60000);   // two minutes before the check ring
            CHECK(t_card_up && g_pre_mode == 7 && wcscmp(t_card.title, TX(T_AL_CHECK_TITLE)) == 0 && wcscmp(t_card.button, TX(T_AL_AWAKE)) == 0);
            t_card_up = FALSE;
            go(1000);
            CHECK(!t_card_up);   // asked once per check
            go(2 * 60000 - 1000);
            CHECK(t_alarm_ringing() && g_ring.at == sn && !g_ring.rise && t_ring_mission);
        }
        t_alarm_card_click(2);
        CHECK(!t_alarm_ringing() && g_al[0].chk == 0 && g_al[0].snooze == 0 && g_al[0].nf == 0);   // three checks, then the stop is the end

        fresh();   // 깼어요 in time: no ring, and the call says which ring it was for
        ZeroMemory(g_asked, sizeof(g_asked));
        sn = t_now + 100000;
        list_guard(later, sn, 1, sn - 8 * 60000, 0);
        go(0);
        CHECK(t_card_up && g_pre_mode == 7);
        t_alarm_pre_click(0);
        CHECK(strcmp(last_act(), "awake") == 0 && g_jobs[g_njobs - 1].at == sn && g_al[0].chk == 0 && g_al[0].snooze == 0);
        CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == later);
        CHECK(t_card_up && wcscmp(t_card.title, TX(T_AL_AWAKE_DONE)) == 0);
        {
            char why[64], num[24];
            t_last_done[0] = 0;
            free(send_done(&g_jobs[g_njobs - 1], why, sizeof(why)));
            ll_str(num, sn);
            CHECK(strstr(t_last_done, "\"act\":\"awake\"") && strstr(t_last_done, num) && !strstr(t_last_done, "mission"));
        }
        go(100000);
        CHECK(!t_alarm_ringing());

        fresh();   // too early or too late, 깼어요 changes nothing
        sn = t_now + 5 * 60000;
        list_guard(later, sn, 1, 0, 0);
        answer("a1", sn, "awake");
        CHECK(g_al[0].chk == 1 && g_al[0].snooze == sn);

        fresh();   // the answered list again: the stop sent once more changes nothing
        f = t_now - 5000;
        list_guard(later, f + 7 * 60000, 1, f, 0);
        answer_mn("a1", f, "stop", TRUE, 0);
        CHECK(g_al[0].chk == 1 && g_al[0].snooze == f + 7 * 60000);
        list_guard(later, 0, 0, f, 0);
        answer_mn("a1", f, "stop", TRUE, 0);
        CHECK(g_al[0].chk == 0 && g_al[0].snooze == 0);

        fresh();   // 오늘 끄기 and 이번만 건너뛰기 leave a ring within 8 h; one further off is theirs
        f = t_now + 2 * 3600000LL;
        later = t_now + 9 * 3600000LL;
        list_guard(f, 0, 0, 0, 0);
        g_al[0].fires[g_al[0].nf++] = later;
        CHECK(t_alarm_proof_locked());
        t_alarm_off_to(t_now + 24 * 3600000LL);
        CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == f);
        list_guard(f, 0, 0, 0, 0);
        answer("a1", f, "skip");
        CHECK(g_al[0].nf == 1 && g_al[0].fires[0] == f);
        list_guard(later, 0, 0, 0, 0);
        CHECK(!t_alarm_proof_locked());
        answer("a1", later, "skip");
        CHECK(g_al[0].nf == 0);
        g_today_off = 0;

        fresh();   // the upcoming card has no button that skips it
        t_card_up = FALSE;
        f = t_now + 20 * 60000;
        list_guard(f, 0, 0, 0, 0);
        go(0);
        CHECK(t_card_up && t_card.kind == SECRETARY_CARD_ALARM_PRE && !t_card.button[0] && wcsstr(t_card.sub, TX(T_AL_PROOF_PHONE)));

        fresh();   // a stop the server did not take: the ring it still shows rings here again
        f = t_now;
        list_guard(later, 0, 0, 0, f);
        go(0);
        CHECK(t_alarm_ringing());
        t_alarm_card_click(2);
        CHECK(!t_alarm_ringing());
        list_guard(later, 0, 0, 0, f);
        {
            Job j;
            ZeroMemory(&j, sizeof(j));
            snprintf(j.id, sizeof(j.id), "a1");
            snprintf(j.act, sizeof(j.act), "stop");
            j.at = f;
            answer_refused(&j);
        }
        go(1000);
        CHECK(t_alarm_ringing() && g_ring.at == f);
        t_alarm_card_click(2);
        fresh();
        ZeroMemory(g_asked, sizeof(g_asked));
    }

    {   // the sound file: a header, and nothing clipped
        BYTE *w = (BYTE *)malloc(44 + WAV_N * 2);
        int k, peak = 0;
        for (k = 0; w && k < 2; ++k) {
            sound_make(w, k, 1.0);
            CHECK(memcmp(w, "RIFF", 4) == 0 && memcmp(w + 36, "data", 4) == 0);
            for (i = 0, peak = 0; i < WAV_N; ++i) { int s = (short)(w[44 + 2 * i] | w[45 + 2 * i] << 8); if (s < 0) s = -s; if (s > peak) peak = s; }
            printf("sound %d: peak %d of 32767\n", k, peak);
            CHECK(peak > 8000 && peak < 32767);
        }
        free(w);
    }
    trail_tests();
    phone_trail_tests();
    {
        WCHAR path[APP_PATH_MAX];
        if (alarms_path(path, APP_PATH_MAX)) DeleteFileW(path);
    }
    real_player_smoke();
    printf("alarm test: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}

#undef tone_player_start
#undef tone_player_stop
#undef tone_player_alive
// The real player on the real default device (a machine without one only prints that: no check counted either way).
static void real_player_smoke(void)
{
    BYTE w[44 + 8000 * 2];
    int i;
    TonePlayer *p;
    memset(w, 0, sizeof(w));
    memcpy(w, "RIFF", 4);
    w[22] = 1; w[24] = 0x40; w[25] = 0x1f; w[34] = 16;
    for (i = 0; i < 8000; ++i) { short v = (short)((i % 50) * 100 - 2500); w[44 + 2 * i] = (BYTE)v; w[45 + 2 * i] = (BYTE)(v >> 8); }
    p = tone_player_start(w, sizeof(w), TRUE, TRUE, 0);
    printf("real waveOut player: %s\n", p ? "opened, loops" : "no device");
    if (p) { Sleep(350); tone_player_stop(p); printf("real waveOut player: stopped\n"); }
}
