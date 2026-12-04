// aimon_report.c - opt-in crash and performance reports to Aimon's own server (docs/SERVER.md "Operations").
//
// Sent only while the account's `reports` document says on (the web page's 설정 -> 진단 보고서, default off, asked
// once there); the server refuses a report otherwise, and this PC reads the document first so nothing is even built
// when it is off. What is sent: a crash line (the exception code and where it happened, from the run record in
// main.c) and a frame-time summary (counts of how long frames took), with the build number. No names, paths, screens
// or text. The server keeps them per device, at most a few KB, for 30 days.
//
// Threads: the UI thread only counts frames (report_frame, interlocked counters) and queues a crash line in a file
// (report_queue_crash, at start); one worker thread, started by report_start, does the network (aimon_post blocks).
#include "common.h"
#include "version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPORT_FIRST_MS   (90 * 1000)            // the first look, 90 s after start (the account is signed in by then)
#define REPORT_EVERY_MS   (6 * 3600 * 1000)      // then every 6 hours
#define REPORT_MIN_FRAMES 3000                   // under ~50 s of animation says nothing
#define REPORT_GAP_US     250000                 // a longer gap is the pet resting, not a slow frame
#define REPORT_QUEUE_MAX  2048

// Upper edges of the frame-time buckets in microseconds; the last bucket is everything up to the gap limit.
static const LONG k_edge_us[] = {8000, 12000, 17000, 20000, 25000, 34000, 50000, 100000, REPORT_GAP_US};
#define NBUCKET ((int)(sizeof(k_edge_us) / sizeof(k_edge_us[0])))

static volatile LONG g_bucket[NBUCKET];
static volatile LONG g_gaps;
static volatile LONG g_max_us;
static LONG g_window_min = 2;                    // worker only: minutes the counts cover
static LARGE_INTEGER g_last, g_freq;
static BOOL g_have_last;
static volatile LONG g_started;
static BOOL g_start_sent;                        // worker only: this run counted its session (`start`)

// The UI thread, once per painted frame while she animates.
void report_frame(void)
{
    LARGE_INTEGER now;
    LONGLONG us;
    int i;

    if (!g_started) return;
    QueryPerformanceCounter(&now);
    if (g_have_last && g_freq.QuadPart) {
        us = (now.QuadPart - g_last.QuadPart) * 1000000LL / g_freq.QuadPart;
        if (us >= REPORT_GAP_US) {
            InterlockedIncrement(&g_gaps);
        } else if (us > 0) {
            for (i = 0; i < NBUCKET - 1 && us > k_edge_us[i]; ++i) {}
            InterlockedIncrement(&g_bucket[i]);
            if (us > g_max_us) InterlockedExchange(&g_max_us, (LONG)us);
        }
    }
    g_last = now;
    g_have_last = TRUE;
}

// Settings path with its extension replaced by ".report": the crash lines waiting for the account's yes.
static BOOL queue_path(WCHAR *out, size_t cch)
{
    const WCHAR *ini = config_path();
    const WCHAR *dot = wcsrchr(ini, L'.');
    const WCHAR *slash = wcsrchr(ini, L'\\');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - ini) : wcslen(ini);

    if (stem == 0 || stem + 8 > cch) return FALSE;
    memcpy(out, ini, stem * sizeof(WCHAR));
    lstrcpynW(out + stem, L".report", 8);
    return TRUE;
}

// main.c, at start, when the last run crashed: kept in a file until the worker can ask the account (and dropped
// unsent when it says off). Plain ASCII, one line "crash\t<text>".
void report_queue_crash(const char *text)
{
    WCHAR path[APP_PATH_MAX];
    char line[320];
    HANDLE f;
    DWORD wrote = 0;
    int n, i;

    if (!text || !queue_path(path, APP_PATH_MAX)) return;
    n = _snprintf(line, sizeof(line) - 2, "crash\t%s", text);
    if (n < 0) n = (int)sizeof(line) - 2;
    for (i = 0; i < n; ++i)
        if ((unsigned char)line[i] < 0x20 && line[i] != '\t') line[i] = ' ';
    line[n++] = '\n';
    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (GetFileSize(f, NULL) < REPORT_QUEUE_MAX) WriteFile(f, line, (DWORD)n, &wrote, NULL);
    CloseHandle(f);
}

// POST {"fn":"report","args":[kind, build, text]} ; TRUE when the server stored it.
static BOOL send_report(const AimonId *id, const char *kind, const char *text, char *why, int cch)
{
    AimonBuf body = {0};
    char build[32];
    char *resp;
    BOOL ok;

    snprintf(build, sizeof(build), "%s+%ld", VIM_VERSION_RC_STR, update_build_time());   // the version alone is the same for every build
    aimon_buf_str(&body, "{\"fn\":\"report\",\"args\":[");
    aimon_buf_json(&body, kind);
    aimon_buf_str(&body, ",");
    aimon_buf_json(&body, build);
    aimon_buf_str(&body, ",");
    aimon_buf_json(&body, text);
    aimon_buf_str(&body, "],\"t\":");
    aimon_buf_json(&body, id->key);
    aimon_buf_str(&body, "}");
    resp = body.failed ? NULL : aimon_post(body.p, why, cch);
    free(body.p);
    ok = resp && aimon_ok(resp, why, cch);
    free(resp);
    return ok;
}

// The account's `reports` setting: 1 on, 0 off, -1 unknown (no answer).
static int reports_setting(const AimonId *id)
{
    AimonBuf body = {0};
    char why[200];
    char *resp, *v;
    int on = -1;

    aimon_buf_str(&body, "{\"fn\":\"get\",\"args\":[\"reports\"],\"t\":");
    aimon_buf_json(&body, id->key);
    aimon_buf_str(&body, "}");
    resp = body.failed ? NULL : aimon_post(body.p, why, sizeof(why));
    free(body.p);
    if (resp && aimon_ok(resp, why, sizeof(why))) {
        v = strstr(resp, "\"on\":");
        on = (v && v[5] == '1') ? 1 : 0;
    }
    free(resp);
    return on;
}

// Approximate percentile (the bucket's upper edge, in ms) of the snapshot counts.
static int percentile_ms(const LONG *counts, LONG total, int pct)
{
    LONG need = (total * pct + 99) / 100, seen = 0;
    int i;

    for (i = 0; i < NBUCKET; ++i) {
        seen += counts[i];
        if (seen >= need) return (int)(k_edge_us[i] / 1000);
    }
    return (int)(k_edge_us[NBUCKET - 1] / 1000);
}

static void send_queue_and_perf(void)
{
    AimonId id;
    WCHAR path[APP_PATH_MAX];
    char why[200], data[REPORT_QUEUE_MAX + 8], text[400];
    int on, i;
    DWORD got = 0;
    HANDLE f;
    LONG counts[NBUCKET], total = 0, over25 = 0, over50 = 0, gaps, maxus;

    if (!aimon_identity(&id) || !id.email[0]) return;   // not signed in with Google yet
    on = reports_setting(&id);
    if (on < 0) return;                                  // no answer: the queue stays for next time
    if (on == 1 && !g_start_sent && send_report(&id, "start", "", why, sizeof(why))) g_start_sent = TRUE;   // one session of this build
    if (queue_path(path, APP_PATH_MAX)) {
        f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            if (!ReadFile(f, data, REPORT_QUEUE_MAX, &got, NULL)) got = 0;
            CloseHandle(f);
            data[got] = 0;
            if (on == 1) {
                char *line = data, *end;
                BOOL all = TRUE;
                while (line && *line) {
                    end = strchr(line, '\n');
                    if (end) *end = 0;
                    if (strncmp(line, "crash\t", 6) == 0 && !send_report(&id, "crash", line + 6, why, sizeof(why))) all = FALSE;
                    line = end ? end + 1 : NULL;
                }
                if (all) DeleteFileW(path);
            } else {
                DeleteFileW(path);                       // declined: nothing is kept, nothing is sent
            }
        }
    }
    // the frame counts are taken (and reset) either way, so an "off" account does not pile them up
    for (i = 0; i < NBUCKET; ++i) {
        counts[i] = InterlockedExchange(&g_bucket[i], 0);
        total += counts[i];
        if (k_edge_us[i] > 25000) over25 += counts[i];
        if (k_edge_us[i] > 50000) over50 += counts[i];
    }
    gaps = InterlockedExchange(&g_gaps, 0);
    maxus = InterlockedExchange(&g_max_us, 0);
    if (on != 1 || total < REPORT_MIN_FRAMES) return;
    snprintf(text, sizeof(text), "frames=%ld p50<=%dms p95<=%dms p99<=%dms over25ms=%ld over50ms=%ld max=%ldms gaps=%ld window=%ldmin",
             (long)total, percentile_ms(counts, total, 50), percentile_ms(counts, total, 95), percentile_ms(counts, total, 99),
             (long)over25, (long)over50, (long)(maxus / 1000), (long)gaps, (long)g_window_min);
    send_report(&id, "perf", text, why, sizeof(why));
}

static DWORD WINAPI report_worker(LPVOID param)
{
    DWORD wait = REPORT_FIRST_MS;
    (void)param;
    for (;;) {
        Sleep(wait);
        send_queue_and_perf();
        wait = REPORT_EVERY_MS;
        g_window_min = REPORT_EVERY_MS / 60000;
    }
    return 0;
}

// After zsync_start: the counters run and the worker looks at the account's setting in 90 s and every 6 hours.
void report_start(void)
{
    HANDLE t;

    QueryPerformanceFrequency(&g_freq);
    InterlockedExchange(&g_started, 1);
    t = CreateThread(NULL, 0, report_worker, NULL, 0, NULL);
    if (t) CloseHandle(t);
}
