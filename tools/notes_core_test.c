// Test of aimon_notes_core.h (the pure logic of aimon_notes.c: the typed note time, Korea days, 바로가기 추천):
//     gcc -Wall -Wextra -O2 -std=gnu11 -I. -o tools/notes_core_test tools/notes_core_test.c && tools/notes_core_test
// No Windows call is made, so it also runs on Linux (`_wcsicmp` is mapped to wcscasecmp there).
#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include <stdio.h>
#ifndef _WIN32
#include <wchar.h>
#define _wcsicmp wcscasecmp
#endif
#include "../aimon_notes_core.h"

static int fails, checks;
#define CHECK(c, msg) do { ++checks; if (!(c)) { ++fails; printf("FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)

static void time_case(const wchar_t *s, int want_ok, int want_kind, int want_val, const char *name)
{
    int kind = -1, val = -1, ok = nc_parse_time(s, &kind, &val);
    CHECK(ok == want_ok, name);
    if (want_ok) { CHECK(kind == want_kind && val == want_val, name); }
}

int main(void)
{
    NcStore st, back;
    char text[4096];
    unsigned present;
    const wchar_t *targets[3];
    int day, i;

    // ---- the typed time
    time_case(L"", 1, NC_TIME_NONE, 0, "empty = no time");
    time_case(L"   ", 1, NC_TIME_NONE, 0, "blank = no time");
    time_case(L"15:30", 1, NC_TIME_CLOCK, 15 * 60 + 30, "15:30");
    time_case(L"7:05", 1, NC_TIME_CLOCK, 7 * 60 + 5, "7:05");
    time_case(L"0:00", 1, NC_TIME_CLOCK, 0, "midnight");
    time_case(L"23:59", 1, NC_TIME_CLOCK, 23 * 60 + 59, "23:59");
    time_case(L"24:00", 0, 0, 0, "24:00 is not a time");
    time_case(L"12:60", 0, 0, 0, "12:60 is not a time");
    time_case(L"12:5", 0, 0, 0, "one minute digit");
    time_case(L"12:30 pm", 0, 0, 0, "trailing text");
    time_case(L"30분", 1, NC_TIME_AFTER, 30, "30분");
    time_case(L"30분 뒤", 1, NC_TIME_AFTER, 30, "30분 뒤");
    time_case(L"30분뒤", 1, NC_TIME_AFTER, 30, "30분뒤");
    time_case(L"10 분 후", 1, NC_TIME_AFTER, 10, "10 분 후");
    time_case(L"2시간", 1, NC_TIME_AFTER, 120, "2시간");
    time_case(L"2시간 뒤", 1, NC_TIME_AFTER, 120, "2시간 뒤");
    time_case(L"30分後", 1, NC_TIME_AFTER, 30, "30分後");
    time_case(L"30分", 1, NC_TIME_AFTER, 30, "30分");
    time_case(L"2時間後", 1, NC_TIME_AFTER, 120, "2時間後");
    time_case(L"2時", 0, 0, 0, "時 without 間");
    time_case(L"45m", 1, NC_TIME_AFTER, 45, "45m");
    time_case(L"45 min", 1, NC_TIME_AFTER, 45, "45 min");
    time_case(L"3h", 1, NC_TIME_AFTER, 180, "3h");
    time_case(L"3 hours", 1, NC_TIME_AFTER, 180, "3 hours");
    time_case(L"1 hour", 1, NC_TIME_AFTER, 60, "1 hour");
    time_case(L"0분", 0, 0, 0, "0분 is nothing");
    time_case(L"99999분", 0, 0, 0, "too long");
    time_case(L"내일", 0, 0, 0, "words");
    time_case(L"15", 0, 0, 0, "a bare number");
    time_case(L"15:30분", 0, 0, 0, "mixed");
    time_case(L"3x", 0, 0, 0, "unknown unit");
    time_case(L"3hx", 0, 0, 0, "h then junk");

    // ---- the moment: 2026-12-04 15:30:20 KST = 06:30:20 UTC
    {
        long long now = 1796365820000LL;   // 2026-12-04T06:30:20Z
        long long minute = now - (now % 60000);
        CHECK(nc_due(NC_TIME_AFTER, 30, now, 15 * 60 + 30) == now + 30 * 60000LL, "30 minutes after now");
        CHECK(nc_due(NC_TIME_CLOCK, 16 * 60, now, 15 * 60 + 30) == minute + 30 * 60000LL, "16:00 is 30 minutes ahead");
        CHECK(nc_due(NC_TIME_CLOCK, 15 * 60, now, 15 * 60 + 30) == minute + (23 * 60 + 30) * 60000LL, "15:00 has passed: tomorrow");
        CHECK(nc_due(NC_TIME_CLOCK, 15 * 60 + 30, now, 15 * 60 + 30) == minute + 1440 * 60000LL, "the same minute: tomorrow");
        CHECK(nc_due(NC_TIME_NONE, 0, now, 0) == 0, "no time is 0");
        CHECK(nc_day(now) == 20791, "the Korea day number of 2026-12-04 (20791 days since 1970)");
        CHECK(nc_day(now) == nc_day(now - 6 * 3600000LL), "00:30 KST is still the same day number as 15:30 KST");
        {
            long long start = 20791LL * 86400000LL - 9 * 3600000LL;   // 00:00 KST of that day
            CHECK(nc_day(start) == 20791 && nc_day(start - 1) == 20790, "the day turns at 00:00 KST (15:00 UTC)");
        }
    }

    // ---- the apps
    CHECK(nc_app_find(L"Slack.EXE") >= 0, "case-insensitive exe names");
    CHECK(nc_app_find(L"chrome.exe") < 0 && nc_app_find(L"explorer.exe") < 0, "an app with no web address is not counted");
    CHECK(NC_APPS <= 32, "the never mask holds 32 apps");

    // ---- counting: 5 of the last 7 days
    memset(&st, 0, sizeof(st));
    day = 20791;
    {
        int slack = nc_app_find(L"slack.exe"), spotify = nc_app_find(L"spotify.exe");
        for (i = 0; i < 4; ++i) CHECK(nc_use_add(&st, day - i, slack) == 1, "a day is added");
        CHECK(nc_use_add(&st, day, slack) == 0, "the same day is counted once");
        CHECK(nc_days_used(&st, slack, day) == 4, "4 days");
        CHECK(nc_pick(&st, day, 0) == -1, "4 days are not enough");
        nc_use_add(&st, day - 6, slack);
        CHECK(nc_days_used(&st, slack, day) == 5, "5 days among the last 7");
        CHECK(nc_pick(&st, day, 0) == slack, "5 of 7: suggested");
        CHECK(nc_pick(&st, day, 1u << slack) == -1, "already among the shortcuts: not suggested");
        // days outside the window do not count
        memset(&st, 0, sizeof(st));
        for (i = 0; i < 5; ++i) nc_use_add(&st, day - 2 * i, slack);   // days 0, 2, 4, 6, 8: the last is outside
        CHECK(nc_days_used(&st, slack, day) == 4, "day-8 is outside the window");
        CHECK(nc_pick(&st, day, 0) == -1, "4 inside the window");
        // the most used wins
        memset(&st, 0, sizeof(st));
        for (i = 0; i < 5; ++i) nc_use_add(&st, day - i, slack);
        for (i = 0; i < 7; ++i) nc_use_add(&st, day - i, spotify);
        CHECK(nc_pick(&st, day, 0) == spotify, "the most used app first");
        // one card a week at most
        st.last_tip = day - 3;
        CHECK(nc_pick(&st, day, 0) == -1, "a card three days ago: none");
        st.last_tip = day - 6;
        CHECK(nc_pick(&st, day, 0) == -1, "a card six days ago: none");
        st.last_tip = day - 7;
        CHECK(nc_pick(&st, day, 0) == spotify, "a card seven days ago: again");
        // never again
        nc_never(&st, spotify);
        CHECK(nc_pick(&st, day, 0) == slack, "turned down: the next one");
        nc_never(&st, slack);
        CHECK(nc_pick(&st, day, 0) == -1, "both turned down");
        // twins: Teams has two exe names and one suggestion
        memset(&st, 0, sizeof(st));
        for (i = 0; i < 5; ++i) nc_use_add(&st, day - i, nc_app_find(L"ms-teams.exe"));
        CHECK(nc_pick(&st, day, 0) == nc_app_find(L"ms-teams.exe"), "Teams");
        nc_never(&st, nc_app_find(L"teams.exe"));
        CHECK(nc_pick(&st, day, 0) == -1, "turning one Teams entry down turns both down");
    }

    // ---- what the shortcuts already hold
    targets[0] = L"https://App.Slack.com/client/T0/C0";
    targets[1] = L"CLAUDE";
    targets[2] = L"https://example.com/";
    present = nc_present(targets, 3);
    CHECK(present & (1u << nc_app_find(L"slack.exe")), "a Slack address is present");
    CHECK(present & (1u << nc_app_find(L"claude.exe")), "the Claude target is present");
    CHECK(!(present & (1u << nc_app_find(L"discord.exe"))), "Discord is not");
    targets[0] = L"https://notclaude.example/";
    CHECK(!(nc_present(targets, 1) & (1u << nc_app_find(L"claude.exe"))), "Claude means the target claude, not a host containing it");

    // ---- the file
    memset(&st, 0, sizeof(st));
    for (i = 0; i < 5; ++i) nc_use_add(&st, day - i, nc_app_find(L"zoom.exe"));
    nc_use_add(&st, day, nc_app_find(L"figma.exe"));
    nc_never(&st, nc_app_find(L"discord.exe"));
    st.last_tip = day - 2;
    nc_store_format(&st, text, sizeof(text));
    nc_store_parse(&back, text);
    CHECK(back.n == st.n && back.never == st.never && back.last_tip == st.last_tip, "the file round-trips");
    CHECK(nc_days_used(&back, nc_app_find(L"zoom.exe"), day) == 5, "and the counts");
    nc_store_parse(&back, "u 20791 unknown.exe\nu x slack.exe\nn nothing.exe\nt 5\r\nu 20790 slack.exe\r\n\n garbage\n");
    CHECK(back.n == 1 && back.never == 0 && back.last_tip == 5, "unknown lines are ignored");
    // many records stay within the cap
    memset(&st, 0, sizeof(st));
    for (i = 0; i < 1000; ++i) nc_use_add(&st, day - (i % 3), i % NC_APPS);
    CHECK(st.n <= NC_USE_MAX, "the record count is capped");
    // old records go when a new day comes
    memset(&st, 0, sizeof(st));
    nc_use_add(&st, day - 20, 0);
    nc_use_add(&st, day, 1);
    CHECK(st.n == 1 && st.use[0].app == 1, "an old record is dropped");

    // ---- the notes panel: chips, labels, order (KST = +9 h)
    {
        const long long kst = 9 * 3600000LL;
        long long now = 20000LL * 86400000LL + 1 * 3600000LL + 30 * 60000LL + 12345;   // day 20000 10:30:12 KST (01:30 UTC)
        wchar_t out[64];
        int y, m, d;
        nc_civil(0, &y, &m, &d);
        CHECK(y == 1970 && m == 1 && d == 1, "civil 0");
        nc_civil(20000, &y, &m, &d);
        CHECK(y == 2024 && m == 10 && d == 4, "civil 20000 = 2024-10-04");
        nc_civil(-1, &y, &m, &d);
        CHECK(y == 1969 && m == 12 && d == 31, "civil -1");
        CHECK(nc_local_minute(now, kst) == 10 * 60 + 30, "local minute");
        CHECK(nc_local_minute(now, -5 * 3600000LL) == 20 * 60 + 30, "local minute west of UTC wraps to the day before");
        CHECK(nc_chip_due(NC_R_NONE, -1, now, kst) == 0, "no reminder");
        CHECK(nc_chip_due(NC_R_30, -1, now, kst) == now - now % 60000 + 30 * 60000, "30 min from the minute");
        CHECK(nc_chip_due(NC_R_180, -1, now, kst) == now - now % 60000 + 180 * 60000, "3 h");
        CHECK(nc_chip_due(NC_R_MORNING, -1, now, kst) == (20001LL * 86400000LL) + 9 * 3600000LL - kst, "tomorrow 9:00 local");
        CHECK(nc_local_minute(nc_chip_due(NC_R_MORNING, -1, now, kst), kst) == 540, "and it reads 9:00 there");
        CHECK(nc_chip_due(NC_R_MORNING, -1, 20000LL * 86400000LL + 20 * 3600000LL, kst) == 20002LL * 86400000LL + 9 * 3600000LL - kst,
              "after 15:00 UTC the local day is already the next one");
        CHECK(nc_chip_due(NC_R_PICK, 15 * 60 + 30, now, kst) == now - now % 60000 + 300 * 60000, "15:30 today");
        CHECK(nc_chip_due(NC_R_PICK, 10 * 60 + 30, now, kst) == now - now % 60000 + 1440 * 60000, "the minute now = tomorrow");
        CHECK(nc_chip_due(NC_R_PICK, -1, now, kst) == 0, "no pick");
        nc_when(out, 64, now + 300 * 60000, now, kst, 1, L"오늘 %ls", L"내일 %ls", L"어제 %ls");
        CHECK(wcscmp(out, L"오늘 15:30") == 0, "today label");
        nc_when(out, 64, nc_morning_due(now, kst), now, kst, 1, L"오늘 %ls", L"내일 %ls", L"어제 %ls");
        CHECK(wcscmp(out, L"내일 9:00") == 0, "tomorrow label");
        nc_when(out, 64, now - 12 * 3600000LL, now, kst, 1, L"오늘 %ls", L"내일 %ls", L"어제 %ls");
        CHECK(wcscmp(out, L"어제 22:30") == 0, "yesterday label");
        nc_when(out, 64, now + 3 * 86400000LL, now, kst, 1, L"오늘 %ls", L"내일 %ls", L"어제 %ls");
        CHECK(wcscmp(out, L"10월 7일 10:30") == 0, "a date in Korean");
        nc_when(out, 64, now + 3 * 86400000LL, now, kst, 2, L"Today %ls", L"Tomorrow %ls", L"Yesterday %ls");
        CHECK(wcscmp(out, L"Oct 7 10:30") == 0, "a date in English");
        nc_when(out, 64, now + 3 * 86400000LL, now, kst, 3, L"x%ls", L"x%ls", L"x%ls");
        CHECK(wcscmp(out, L"10月7日 10:30") == 0, "a date in Japanese");
        nc_when(out, 64, now + 400 * 86400000LL, now, kst, 2, L"x%ls", L"x%ls", L"x%ls");
        CHECK(wcscmp(out, L"Nov 8, 2025 10:30") == 0, "another year adds it");
        nc_fmt1(out, 64, L"%ls · overdue", L"Today 9:00");
        CHECK(wcscmp(out, L"Today 9:00 · overdue") == 0, "the overdue format");
        CHECK(nc_due_key(0) > nc_due_key(5) && nc_due_key(5) == 5, "no time sorts last");
    }

    // ---- the calendar's dates (aimon_notes.c's picker and 할 일 달력)
    {
        int y, m, d;
        long long day = nc_days_from_civil(2026, 12, 9);
        nc_civil(day, &y, &m, &d);
        CHECK(y == 2026 && m == 12 && d == 9, "civil round trip");
        CHECK(nc_days_from_civil(1970, 1, 1) == 0, "epoch is day 0");
        CHECK(nc_days_from_civil(1969, 12, 31) == -1, "the day before the epoch");
        CHECK(nc_weekday(0) == 4, "1970-01-01 was a Thursday");
        CHECK(nc_weekday(day) == 3, "2026-12-09 is a Wednesday");
        CHECK(nc_weekday(-1) == 3, "1969-12-31 was a Wednesday");
        CHECK(nc_month_len(2028, 2) == 29 && nc_month_len(2026, 2) == 28 && nc_month_len(2100, 2) == 28 && nc_month_len(2000, 2) == 29, "February");
        nc_civil(nc_add_months(nc_days_from_civil(2027, 1, 31), 1), &y, &m, &d);
        CHECK(y == 2027 && m == 2 && d == 28, "Jan 31 + 1 month = Feb 28");
        nc_civil(nc_add_months(nc_days_from_civil(2026, 12, 15), 1), &y, &m, &d);
        CHECK(y == 2027 && m == 1 && d == 15, "December to January turns the year");
        nc_civil(nc_add_months(nc_days_from_civil(2027, 1, 15), -1), &y, &m, &d);
        CHECK(y == 2026 && m == 12 && d == 15, "January back to December");
        // Korea (UTC+9): 2026-12-10 08:30 local is 2026-12-09 23:30 UTC, and its local day is the 10th
        {
            long long kst = 9 * 3600000LL, at = nc_day_minute_ms(nc_days_from_civil(2026, 12, 10), 8 * 60 + 30, kst);
            CHECK(nc_local_day(at, kst) == nc_days_from_civil(2026, 12, 10), "a to-do before 9:00 is on its own local day");
            CHECK(nc_local_day(at, 0) == nc_days_from_civil(2026, 12, 9), "the same moment is the 9th in UTC");
            CHECK(nc_local_minute(at, kst) == 8 * 60 + 30, "the local minute comes back");
        }
    }

    printf("notes core test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
