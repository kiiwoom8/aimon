// aimon_notes_core.h - the logic of aimon_notes.c that needs no Windows call, so tools/notes_core_test.c can run it:
//  - the time typed into the 메모 window ("15:30", "30분", "2h") and the moment it means;
//  - Korea day numbers;
//  - 바로가기 추천: which foreground apps were used on how many of the last seven days, the one card a week, the apps the
//    user said never to suggest again, and the small local file that keeps it (never uploaded).
// Only C library calls here (wchar_t strings), and every function is static so the header can be included twice.
#ifndef AIMON_NOTES_CORE_H
#define AIMON_NOTES_CORE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <math.h>

// ---------------------------------------------------------------------------
// The typed time of a note

enum { NC_TIME_NONE = 0, NC_TIME_CLOCK = 1, NC_TIME_AFTER = 2 };

// "" -> NC_TIME_NONE; "15:30", "7:05" -> NC_TIME_CLOCK (minutes after midnight, the next time the clock shows it);
// "30분", "30분 뒤", "30分後", "30m", "30 min", "2시간", "2時間", "2h" -> NC_TIME_AFTER (minutes, at most 10 days). FALSE: not a time.
static inline int nc_parse_time(const wchar_t *s, int *kind, int *val)
{
    long a = 0, b = 0;
    int digits = 0;
    const wchar_t *p;

    *kind = NC_TIME_NONE;
    *val = 0;
    while (*s && iswspace(*s)) ++s;
    if (!*s) return 1;
    p = s;
    while (*p >= L'0' && *p <= L'9' && digits < 5) { a = a * 10 + (*p - L'0'); ++p; ++digits; }
    if (!digits) return 0;
    if (*p == L':' || *p == 0xFF1A) {   // a clock time (also the full-width colon)
        int minute_digits = 0;
        ++p;
        while (*p >= L'0' && *p <= L'9' && minute_digits < 3) { b = b * 10 + (*p - L'0'); ++p; ++minute_digits; }
        if (minute_digits != 2 || a > 23 || b > 59) return 0;
        while (*p && iswspace(*p)) ++p;
        if (*p) return 0;
        *kind = NC_TIME_CLOCK;
        *val = (int)(a * 60 + b);
        return 1;
    }
    while (*p && iswspace(*p)) ++p;
    {
        long mult = 0;
        if (*p == 0xBD84 || *p == 0x5206 || *p == L'm' || *p == L'M') {   // 분, 分, m, min
            mult = 1;
            if (*p == L'm' || *p == L'M') { ++p; if (*p == L'i' || *p == L'I') { ++p; if (*p == L'n' || *p == L'N') ++p; else return 0; } }
            else ++p;
        } else if (*p == 0xC2DC || *p == 0x6642 || *p == L'h' || *p == L'H') {   // 시간, 時間, h, hour(s)
            mult = 60;
            if (*p == 0xC2DC) { ++p; if (*p == 0xAC04) ++p; else return 0; }
            else if (*p == 0x6642) { ++p; if (*p == 0x9593) ++p; else return 0; }
            else { ++p; if (*p == L'o' || *p == L'O') { ++p; if ((*p == L'u' || *p == L'U') && (p[1] == L'r' || p[1] == L'R')) p += 2; else return 0; if (*p == L's' || *p == L'S') ++p; } }
        } else return 0;
        while (*p && iswspace(*p)) ++p;
        if (*p == 0xB4A4 || *p == 0xD6C4 || *p == 0x5F8C) ++p;   // 뒤, 후, 後
        while (*p && iswspace(*p)) ++p;
        if (*p || a < 1 || a * mult > 14400) return 0;
        *kind = NC_TIME_AFTER;
        *val = (int)(a * mult);
        return 1;
    }
}

// The moment (ms since 1970, UTC) the typed time means: AFTER = now + minutes; CLOCK = the next time the local clock shows
// it (the same minute right now counts as tomorrow). local_minute = this minute's minutes after local midnight.
static inline long long nc_due(int kind, int val, long long now_ms, int local_minute)
{
    long long minute_start = now_ms - (now_ms % 60000);
    int delta;
    if (kind == NC_TIME_AFTER) return now_ms + (long long)val * 60000;
    if (kind != NC_TIME_CLOCK) return 0;
    delta = val - local_minute;
    if (delta <= 0) delta += 1440;
    return minute_start + (long long)delta * 60000;
}

// ---------------------------------------------------------------------------
// Korea days (the server's days are Korea days too)

static inline int nc_day(long long utc_ms)
{
    long long t = utc_ms + 9 * 3600000LL;
    return (int)(t >= 0 ? t / 86400000LL : -((-t + 86399999LL) / 86400000LL));
}

// ---------------------------------------------------------------------------
// 바로가기 추천. Shortcuts are web addresses or Claude (config.c secretary_shortcut_valid), so only an app that has a web
// address of its own (or is Claude) can be suggested, and only those are counted: nothing about any other app is kept.

typedef struct { const wchar_t *exe; const wchar_t *name; const wchar_t *url; const wchar_t *match; } NcApp;

static const NcApp nc_apps[] = {
    {L"slack.exe",    L"Slack",       L"https://app.slack.com/",                 L"slack.com"},
    {L"discord.exe",  L"Discord",     L"https://discord.com/app",                L"discord.com"},
    {L"spotify.exe",  L"Spotify",     L"https://open.spotify.com/",              L"spotify.com"},
    {L"notion.exe",   L"Notion",      L"https://www.notion.so/",                 L"notion.so"},
    {L"telegram.exe", L"Telegram",    L"https://web.telegram.org/",              L"telegram.org"},
    {L"ms-teams.exe", L"Teams",       L"https://teams.microsoft.com/",           L"teams.microsoft.com"},
    {L"teams.exe",    L"Teams",       L"https://teams.microsoft.com/",           L"teams.microsoft.com"},
    {L"outlook.exe",  L"Outlook",     L"https://outlook.office.com/mail/",       L"outlook.office.com"},
    {L"winword.exe",  L"Word",        L"https://www.office.com/launch/word",     L"office.com/launch/word"},
    {L"excel.exe",    L"Excel",       L"https://www.office.com/launch/excel",    L"office.com/launch/excel"},
    {L"powerpnt.exe", L"PowerPoint",  L"https://www.office.com/launch/powerpoint", L"office.com/launch/powerpoint"},
    {L"code.exe",     L"VS Code",     L"https://vscode.dev/",                    L"vscode.dev"},
    {L"figma.exe",    L"Figma",       L"https://www.figma.com/files/",           L"figma.com"},
    {L"zoom.exe",     L"Zoom",        L"https://app.zoom.us/wc",                 L"zoom.us"},
    {L"whatsapp.exe", L"WhatsApp",    L"https://web.whatsapp.com/",              L"whatsapp.com"},
    {L"chatgpt.exe",  L"ChatGPT",     L"https://chatgpt.com/",                   L"chatgpt.com"},
    {L"claude.exe",   L"Claude",      L"claude",                                 NULL},
};
#define NC_APPS ((int)(sizeof(nc_apps) / sizeof(nc_apps[0])))
#define NC_USE_MAX 600        // (day, app) records kept: a week of at most a few dozen known apps
#define NC_WINDOW 7           // days looked at
#define NC_NEED 5             // days of NC_WINDOW an app must have been used on
#define NC_GAP 7              // days between two suggestions at the most

typedef struct { int day; int app; } NcUse;
typedef struct {
    NcUse use[NC_USE_MAX];
    int n;
    unsigned never;           // bit i: never suggest nc_apps[i] again
    int last_tip;             // the day the last card was shown (0 = never)
} NcStore;

// The index of the app whose exe file name this is (case-insensitive), or -1. Two exe names may share an entry's name
// (Teams): the first of them is the one counted under, both lead to the same suggestion.
static inline int nc_app_find(const wchar_t *exe_name)
{
    int i;
    for (i = 0; i < NC_APPS; ++i)
        if (_wcsicmp(nc_apps[i].exe, exe_name) == 0) return i;
    return -1;
}

// An app counts once a day. Records older than the window are dropped here. TRUE when something was added.
static inline int nc_use_add(NcStore *s, int day, int app)
{
    int i, keep = 0;
    if (app < 0 || app >= NC_APPS) return 0;
    for (i = 0; i < s->n; ++i)
        if (s->use[i].app == app && s->use[i].day == day) return 0;
    for (i = 0; i < s->n; ++i)
        if (s->use[i].day > day - NC_WINDOW) s->use[keep++] = s->use[i];
    s->n = keep;
    if (s->n >= NC_USE_MAX) return 0;
    s->use[s->n].day = day;
    s->use[s->n].app = app;
    ++s->n;
    return 1;
}

// On how many of the last NC_WINDOW days (today and the six before) the app was used.
static inline int nc_days_used(const NcStore *s, int app, int today)
{
    int i, n = 0;
    for (i = 0; i < s->n; ++i)
        if (s->use[i].app == app && s->use[i].day <= today && s->use[i].day > today - NC_WINDOW) ++n;
    return n;
}

// Which apps the shortcuts already hold: bit i when a slot's target is the app's web address (or "claude").
static inline unsigned nc_present(const wchar_t *const *targets, int count)
{
    unsigned mask = 0;
    int i, k;
    for (i = 0; i < NC_APPS; ++i)
        for (k = 0; k < count; ++k) {
            const wchar_t *t = targets[k];
            if (!t || !t[0]) continue;
            if (!nc_apps[i].match) { if (_wcsicmp(t, nc_apps[i].url) == 0) mask |= 1u << i; }
            else {
                wchar_t low[260];
                size_t n;
                for (n = 0; t[n] && n + 1 < 260; ++n) low[n] = (wchar_t)towlower(t[n]);
                low[n] = 0;
                if (wcsstr(low, nc_apps[i].match)) mask |= 1u << i;
            }
        }
    return mask;
}

// The app to suggest today, or -1: used on NC_NEED of the last NC_WINDOW days, not among the shortcuts (present), not one the
// user turned down, and no card within the last NC_GAP days. The most used wins, then the first in the table. An app with a
// twin entry (Teams) is suggested once: a present twin counts as present.
static inline int nc_pick(const NcStore *s, int today, unsigned present)
{
    int i, best = -1, best_days = 0;
    if (s->last_tip && today - s->last_tip < NC_GAP) return -1;
    for (i = 0; i < NC_APPS; ++i) {
        int days, j;
        unsigned twin = 1u << i;
        for (j = 0; j < NC_APPS; ++j) if (wcscmp(nc_apps[j].url, nc_apps[i].url) == 0) twin |= 1u << j;
        if ((present & twin) || (s->never & twin)) continue;
        days = nc_days_used(s, i, today);
        if (days >= NC_NEED && days > best_days) { best = i; best_days = days; }
    }
    return best;
}

// Turning an app down covers its twin entries too.
static inline void nc_never(NcStore *s, int app)
{
    int j;
    if (app < 0 || app >= NC_APPS) return;
    for (j = 0; j < NC_APPS; ++j) if (wcscmp(nc_apps[j].url, nc_apps[app].url) == 0) s->never |= 1u << j;
}

// ---- the local file: "u <day> <exe>", "n <exe>", "t <day>" lines, ASCII
static inline int nc_store_format(const NcStore *s, char *out, size_t cap)
{
    size_t at = 0;
    int i;
    char line[96];
    out[0] = 0;
    if (s->last_tip) { snprintf(line, sizeof(line), "t %d\n", s->last_tip); if (at + strlen(line) < cap) { strcpy(out + at, line); at += strlen(line); } }
    for (i = 0; i < NC_APPS; ++i)
        if (s->never & (1u << i)) {
            char exe[64];
            size_t k;
            for (k = 0; nc_apps[i].exe[k] && k < 63; ++k) exe[k] = (char)nc_apps[i].exe[k];
            exe[k] = 0;
            snprintf(line, sizeof(line), "n %s\n", exe);
            if (at + strlen(line) < cap) { strcpy(out + at, line); at += strlen(line); }
        }
    for (i = 0; i < s->n; ++i) {
        char exe[64];
        size_t k;
        for (k = 0; nc_apps[s->use[i].app].exe[k] && k < 63; ++k) exe[k] = (char)nc_apps[s->use[i].app].exe[k];
        exe[k] = 0;
        snprintf(line, sizeof(line), "u %d %s\n", s->use[i].day, exe);
        if (at + strlen(line) >= cap) break;
        strcpy(out + at, line);
        at += strlen(line);
    }
    return (int)at;
}

static inline void nc_store_parse(NcStore *s, const char *text)
{
    const char *p = text;
    memset(s, 0, sizeof(*s));
    while (p && *p) {
        const char *end = strchr(p, '\n');
        char line[128];
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        if (len && line[len - 1] == '\r') line[len - 1] = 0;
        if (line[0] == 't' && line[1] == ' ') s->last_tip = atoi(line + 2);
        else if ((line[0] == 'n' || line[0] == 'u') && line[1] == ' ') {
            const char *name = line + 2;
            int day = 0;
            wchar_t w[64];
            size_t k;
            if (line[0] == 'u') { day = atoi(name); name = strchr(name, ' '); if (!name || day <= 0) name = NULL; else ++name; }
            if (name) {
                for (k = 0; name[k] && k < 63; ++k) w[k] = (wchar_t)(unsigned char)name[k];
                w[k] = 0;
                {
                    int app = nc_app_find(w);
                    if (app >= 0) {
                        if (line[0] == 'n') nc_never(s, app);
                        else if (s->n < NC_USE_MAX) { s->use[s->n].day = day; s->use[s->n].app = app; ++s->n; }
                    }
                }
            }
        }
        if (!end) break;
        p = end + 1;
    }
}

// ---------------------------------------------------------------------------
// The notes panel (the phone's NoteSheet / Notes.java in C): the reminder chips, the time labels, the order of the list.
// tz_ms is this PC's zone at that moment (local time minus UTC, ms); the caller reads it from Windows.

enum { NC_R_NONE = 0, NC_R_30, NC_R_60, NC_R_180, NC_R_MORNING, NC_R_PICK };

static inline long long nc_floor_div(long long a, long long b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// Minutes after local midnight.
static inline int nc_local_minute(long long utc_ms, long long tz_ms)
{
    long long t = utc_ms + tz_ms;
    return (int)((t - nc_floor_div(t, 86400000LL) * 86400000LL) / 60000LL);
}

// Tomorrow 9:00 on the local clock (tz_ms of now: a zone change between now and then is not looked at).
static inline long long nc_morning_due(long long now_ms, long long tz_ms)
{
    long long day = nc_floor_div(now_ms + tz_ms, 86400000LL);
    return (day + 1) * 86400000LL + 9 * 3600000LL - tz_ms;
}

// The moment a reminder chip means, 0 for none. pick = minutes after midnight (NC_R_PICK).
static inline long long nc_chip_due(int chip, int pick, long long now_ms, long long tz_ms)
{
    long long minute = now_ms - (now_ms % 60000);
    switch (chip) {
    case NC_R_30: return minute + 30 * 60000LL;
    case NC_R_60: return minute + 60 * 60000LL;
    case NC_R_180: return minute + 180 * 60000LL;
    case NC_R_MORNING: return nc_morning_due(now_ms, tz_ms);
    case NC_R_PICK: return pick < 0 || pick > 1439 ? 0 : nc_due(NC_TIME_CLOCK, pick, now_ms, nc_local_minute(now_ms, tz_ms));
    default: return 0;
    }
}

// A civil date from days since 1970-01-01.
static inline void nc_civil(long long z, int *y, int *m, int *d)
{
    long long era, doe, yoe, doy, mp, yy;
    z += 719468;
    era = nc_floor_div(z, 146097);
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    yy = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(*m <= 2 ? yy + 1 : yy);
}

// Days since 1970-01-01 from a civil date (the inverse of nc_civil; m 1-12).
static inline long long nc_days_from_civil(int y, int m, int d)
{
    long long yy = m <= 2 ? y - 1 : y, era = nc_floor_div(yy, 400), yoe = yy - era * 400;
    long long doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static inline int nc_month_len(int y, int m)
{
    static const int len[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return len[(m - 1 + 12) % 12];
}

// 0 Sunday .. 6 Saturday (1970-01-01 was a Thursday).
static inline int nc_weekday(long long day) { return (int)(day - nc_floor_div(day + 4, 7) * 7 + 4); }

// The same day of the month `months` away, kept inside that month (Jan 31 + 1 month = Feb 28 or 29).
static inline long long nc_add_months(long long day, int months)
{
    int y, m, d, len;
    long long ym;
    nc_civil(day, &y, &m, &d);
    ym = (long long)y * 12 + (m - 1) + months;
    y = (int)nc_floor_div(ym, 12);
    m = (int)(ym - (long long)y * 12) + 1;
    len = nc_month_len(y, m);
    return nc_days_from_civil(y, m, d > len ? len : d);
}

// The local day (days since 1970-01-01) a moment falls on, and the moment of a local day and minute (tz_ms: the zone then).
static inline long long nc_local_day(long long utc_ms, long long tz_ms) { return nc_floor_div(utc_ms + tz_ms, 86400000LL); }
static inline long long nc_day_minute_ms(long long day, int minute, long long tz_ms) { return day * 86400000LL + minute * 60000LL - tz_ms; }

static inline size_t nc_put_text(wchar_t *out, size_t at, size_t cch, const wchar_t *s)
{
    while (*s && at + 1 < cch) out[at++] = *s++;
    out[at] = 0;
    return at;
}

static inline size_t nc_put_int(wchar_t *out, size_t at, size_t cch, int v, int width)
{
    wchar_t num[16];
    int n = 0;
    unsigned u = v < 0 ? 0u : (unsigned)v;
    do { num[n++] = (wchar_t)(L'0' + u % 10); u /= 10; } while (u && n < 15);
    while (n < width && n < 15) num[n++] = L'0';
    while (n > 0 && at + 1 < cch) out[at++] = num[--n];
    out[at] = 0;
    return at;
}

// fmt with its first "%ls" replaced by arg ("오늘 %ls", "%ls · 지났어요").
static inline void nc_fmt1(wchar_t *out, size_t cch, const wchar_t *fmt, const wchar_t *arg)
{
    size_t at = 0;
    int done = 0;
    out[0] = 0;
    for (; *fmt && at + 1 < cch; ++fmt) {
        if (!done && fmt[0] == L'%' && fmt[1] == L'l' && fmt[2] == L's') { at = nc_put_text(out, at, cch, arg); fmt += 2; done = 1; }
        else out[at++] = *fmt;
    }
    out[at] = 0;
}

static const wchar_t *const nc_months_en[12] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};

// A time for the list and the chips: "오늘 15:30", "내일 9:00", "어제 22:10", else the date in the language's own order with the time
// ("12월 8일 9:00", "Dec 8 9:00", "12月8日 9:00"; another year adds it). lang 1 ko, 2 en, 3 ja; today / tomorrow / yesterday are
// formats with one "%ls" for the clock.
static inline void nc_when(wchar_t *out, size_t cch, long long ms, long long now_ms, long long tz_ms, int lang,
                           const wchar_t *today, const wchar_t *tomorrow, const wchar_t *yesterday)
{
    long long day = nc_floor_div(ms + tz_ms, 86400000LL), now_day = nc_floor_div(now_ms + tz_ms, 86400000LL);
    int minute = nc_local_minute(ms, tz_ms), y, m, d, ny, nm, nd;
    wchar_t hm[16], date[40];
    size_t at = 0;
    nc_put_int(hm, 0, 16, minute / 60, 1);
    at = nc_put_text(hm, wcslen(hm), 16, L":");
    nc_put_int(hm, at, 16, minute % 60, 2);
    if (day == now_day) { nc_fmt1(out, cch, today, hm); return; }
    if (day == now_day + 1) { nc_fmt1(out, cch, tomorrow, hm); return; }
    if (day == now_day - 1) { nc_fmt1(out, cch, yesterday, hm); return; }
    nc_civil(day, &y, &m, &d);
    nc_civil(now_day, &ny, &nm, &nd);
    at = 0;
    date[0] = 0;
    if (lang == 2) {
        at = nc_put_text(date, at, 40, nc_months_en[(m - 1) % 12]);
        at = nc_put_text(date, at, 40, L" ");
        at = nc_put_int(date, at, 40, d, 1);
        if (y != ny) { at = nc_put_text(date, at, 40, L", "); nc_put_int(date, at, 40, y, 1); }
    } else {
        if (y != ny) { at = nc_put_int(date, at, 40, y, 1); at = nc_put_text(date, at, 40, lang == 3 ? L"年" : L"년 "); }
        at = nc_put_int(date, at, 40, m, 1);
        at = nc_put_text(date, at, 40, lang == 3 ? L"月" : L"월 ");
        at = nc_put_int(date, at, 40, d, 1);
        nc_put_text(date, at, 40, lang == 3 ? L"日" : L"일");
    }
    at = nc_put_text(out, 0, cch, date);
    at = nc_put_text(out, at, cch, L" ");
    nc_put_text(out, at, cch, hm);
}

// The list's order: a note with no time sorts after any time (the server sorts open notes by it, then by when they were written).
static inline long long nc_due_key(long long due) { return due > 0 ? due : 0x7fffffffffffffffLL; }

// ---------------------------------------------------------------------------
// The Keep-like parts of a note (memo.md part A, the phone's NoteStyle.java in C): the twelve colours, the checklist lines and the
// #labels live in the note's `c` and its text, so the PC, the web page and the phone read them the same way. No string, no window:
// the drawing and the words are aimon_notes.c's. Colours are 0xRRGGBB.

#define NC_COLORS 12   // `c` 0..11: 0 none, 1 coral, 2 peach, 3 sand, 4 mint, 5 sage, 6 fog, 7 storm, 8 dusk, 9 blossom, 10 clay, 11 chalk

static const unsigned nc_fill_light[NC_COLORS] = {0, 0xfaafa8, 0xf39f76, 0xfff8b8, 0xe2f6d3, 0xb4ddd3, 0xd4e4ed, 0xaeccdc, 0xd3bfdb, 0xf6e2dd, 0xe9e3d4, 0xefeff1};
static const unsigned nc_fill_dark[NC_COLORS] = {0, 0x77172e, 0x692b17, 0x7c4a03, 0x264d3b, 0x0c625d, 0x256377, 0x284255, 0x472e5b, 0x6c394f, 0x4b443a, 0x232427};
#define NC_INK_ON_LIGHT 0x202124u
#define NC_INK_ON_DARK  0xe8eaedu

// `c` as the server stored it, made safe: a value outside 0..11 is 0 (no colour).
static inline int nc_color_clamp(long long c) { return c > 0 && c < NC_COLORS ? (int)c : 0; }

// The fill of colour c for a light or a dark panel (dark != 0); 0 for "none" (the panel's own colour stays).
static inline unsigned nc_color_fill(int c, int dark)
{
    c = nc_color_clamp(c);
    return c ? (dark ? nc_fill_dark : nc_fill_light)[c] : 0;
}

static inline double nc_luminance(unsigned rgb)
{
    double v[3];
    int i;
    for (i = 0; i < 3; ++i) {
        double x = ((rgb >> (16 - 8 * i)) & 255) / 255.0;
        v[i] = x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

// WCAG contrast ratio of two colours, 1..21.
static inline double nc_contrast(unsigned a, unsigned b)
{
    double x = nc_luminance(a), y = nc_luminance(b);
    return ((x > y ? x : y) + 0.05) / ((x > y ? y : x) + 0.05);
}

// The text colour on a fill: dark ink on a light fill, light ink on a dark one, whichever reads better (>= 4.5 : 1 on all 24 fills).
static inline unsigned nc_color_ink(unsigned fill)
{
    return nc_contrast(NC_INK_ON_LIGHT, fill) >= nc_contrast(NC_INK_ON_DARK, fill) ? NC_INK_ON_LIGHT : NC_INK_ON_DARK;
}

// pct % of a, the rest of b.
static inline unsigned nc_mix(unsigned a, unsigned b, int pct)
{
    unsigned r = 0;
    int sh;
    for (sh = 16; sh >= 0; sh -= 8) {
        unsigned x = (a >> sh) & 255, y = (b >> sh) & 255;
        r |= ((x * (unsigned)pct + y * (unsigned)(100 - pct)) / 100) << sh;
    }
    return r;
}

// `ink` toned down toward `fill` (a caption) as far as it still reads at 4.5 : 1.
static inline unsigned nc_color_mute(unsigned ink, unsigned fill)
{
    int pct;
    for (pct = 70; pct <= 100; pct += 5) {
        unsigned m = nc_mix(ink, fill, pct);
        if (nc_contrast(m, fill) >= 4.5) return m;
    }
    return ink;
}

// `accent` as a text colour on `fill` when it reads (4.5 : 1), else `ink`.
static inline unsigned nc_color_accent(unsigned accent, unsigned fill, unsigned ink)
{
    return nc_contrast(accent, fill) >= 4.5 ? accent : ink;
}

// ---- the checklist: a line `^\s*\[( |x|X)\] (.*)$` is a box and its words. Texts are LF-separated (the field's CRLF is made LF first).
// The `\s` of the contract is space, tab, VT, FF, CR.
static inline int nc_is_space(wchar_t ch) { return ch == L' ' || ch == L'\t' || ch == 0x0B || ch == 0x0C || ch == L'\r'; }

// The line [line, line+len): TRUE when it is a checklist line. indent = its leading blanks, ticked = [x] / [X], words = the index
// of its words (after "[ ] ").
static inline int nc_check_line(const wchar_t *line, int len, int *indent, int *ticked, int *words)
{
    int i = 0;
    while (i < len && nc_is_space(line[i])) ++i;
    if (i + 4 > len || line[i] != L'[' || line[i + 2] != L']' || line[i + 3] != L' ') return 0;
    if (line[i + 1] != L' ' && line[i + 1] != L'x' && line[i + 1] != L'X') return 0;
    if (indent) *indent = i;
    if (ticked) *ticked = line[i + 1] != L' ';
    if (words) *words = i + 4;
    return 1;
}

// The index of the '\n' that ends the line starting at `at` (the length when it is the last line).
static inline int nc_line_end(const wchar_t *text, int at)
{
    while (text[at] && text[at] != L'\n') ++at;
    return at;
}

// Ticks (or unticks) the checklist line number `index` (0-based among all lines) into out. FALSE: no such checklist line, or out
// (cch units) is too small; out then holds the text unchanged when it fits.
static inline int nc_check_toggle(const wchar_t *text, int index, wchar_t *out, size_t cch)
{
    size_t n = wcslen(text);
    int at = 0, line = 0;
    if (n + 1 > cch) { if (cch) out[0] = 0; return 0; }
    wcscpy(out, text);
    for (;;) {
        int end = nc_line_end(text, at), indent, ticked, words;
        if (line == index) {
            if (!nc_check_line(text + at, end - at, &indent, &ticked, &words)) return 0;
            out[at + indent + 1] = ticked ? L' ' : L'x';
            return 1;
        }
        if (!text[end]) return 0;
        at = end + 1;
        ++line;
    }
}

// How many checklist lines the text has, and how many of them are ticked.
static inline void nc_check_progress(const wchar_t *text, int *done, int *all)
{
    int at = 0, ticked;
    *done = *all = 0;
    for (;;) {
        int end = nc_line_end(text, at);
        if (nc_check_line(text + at, end - at, NULL, &ticked, NULL)) { ++*all; if (ticked) ++*done; }
        if (!text[end]) break;
        at = end + 1;
    }
}

// The checklist button: "[ ] " at the start of the line of the caret, or of every selected line; when all of those lines already
// are checklist lines it takes the box off (a ticked one too). sel_start / sel_end in either order. The new text goes to out,
// the new selection to *ns / *ne. FALSE: out (cch units) is too small.
static inline int nc_check_button(const wchar_t *text, int sel_start, int sel_end, wchar_t *out, size_t cch, int *ns, int *ne)
{
    int len = (int)wcslen(text), a = sel_start < sel_end ? sel_start : sel_end, b = sel_start < sel_end ? sel_end : sel_start;
    int from, to, nl, i, all_check = 1, delta = 0, first_delta = 0, first = 1, at;
    size_t w = 0;
    if (a < 0) a = 0;
    if (b > len) b = len;
    if (a > len) a = len;
    from = a;
    while (from > 0 && text[from - 1] != L'\n') --from;
    nl = b > a && b > 0 && text[b - 1] == L'\n' ? b - 1 : b;
    to = nl;
    while (to < len && text[to] != L'\n') ++to;
    for (at = from; at <= to;) {   // every line of text[from, to)
        int end = at, indent;
        while (end < to && text[end] != L'\n') ++end;
        if (!nc_check_line(text + at, end - at, &indent, NULL, NULL)) all_check = 0;
        at = end + 1;
    }
    {
        size_t lines = 1;   // the room the longest result needs: every line gets a box
        for (i = from; i < to; ++i) if (text[i] == L'\n') ++lines;
        if ((size_t)len + 4 * lines + 1 > cch) { if (cch) out[0] = 0; return 0; }
    }
    for (i = 0; i < from; ++i) out[w++] = text[i];
    for (at = from; at <= to;) {
        int end = at, indent = 0, words = 0, k, change;
        while (end < to && text[end] != L'\n') ++end;
        if (all_check) {
            nc_check_line(text + at, end - at, &indent, NULL, &words);
            change = -4;   // the box goes
            for (k = 0; k < indent; ++k) out[w++] = text[at + k];
            for (k = words; k < end - at; ++k) out[w++] = text[at + k];
        } else if (nc_check_line(text + at, end - at, NULL, NULL, NULL)) {
            change = 0;
            for (k = 0; k < end - at; ++k) out[w++] = text[at + k];
        } else {
            change = 4;
            out[w++] = L'['; out[w++] = L' '; out[w++] = L']'; out[w++] = L' ';
            for (k = 0; k < end - at; ++k) out[w++] = text[at + k];
        }
        if (first) { first_delta = change; first = 0; }
        delta += change;
        if (end < to) out[w++] = L'\n';
        at = end + 1;
    }
    for (i = to; i < len; ++i) out[w++] = text[i];
    out[w] = 0;
    {
        int s = a + first_delta, e;
        if (s < from) s = from;
        e = b + delta;
        if (e < s) e = s;
        if (s > (int)w) s = (int)w;
        if (e > (int)w) e = (int)w;
        *ns = s;
        *ne = e;
    }
    return 1;
}

// Enter was pressed: `text` already holds the new line, with the caret just after its '\n'. On a checklist line the next line gets
// "[ ] " (and the line's own indent); on an empty checklist line the list ends (its box and the new line go). TRUE and the new text in
// out with its caret in *caret_out; FALSE: nothing to do (not a checklist line, or out is too small).
static inline int nc_check_enter(const wchar_t *text, int caret, wchar_t *out, size_t cch, int *caret_out)
{
    int len = (int)wcslen(text), start, indent, words, k, text_end;
    size_t w = 0;
    if (caret < 1 || caret > len || text[caret - 1] != L'\n') return 0;
    start = caret - 1;
    while (start > 0 && text[start - 1] != L'\n') --start;
    if (!nc_check_line(text + start, caret - 1 - start, &indent, NULL, &words)) return 0;
    text_end = caret - 1 - start;
    {
        int empty = 1;
        for (k = words; k < text_end; ++k) if (text[start + k] > L' ') empty = 0;
        if (empty) {   // the list ends here
            if ((size_t)len + 1 > cch) return 0;
            for (k = 0; k < start; ++k) out[w++] = text[k];
            for (k = caret; k < len; ++k) out[w++] = text[k];
            out[w] = 0;
            *caret_out = start;
            return 1;
        }
    }
    if ((size_t)len + (size_t)indent + 4 + 1 > cch) return 0;
    for (k = 0; k < caret; ++k) out[w++] = text[k];
    for (k = 0; k < indent; ++k) out[w++] = text[start + k];
    out[w++] = L'['; out[w++] = L' '; out[w++] = L']'; out[w++] = L' ';
    for (k = caret; k < len; ++k) out[w++] = text[k];
    out[w] = 0;
    *caret_out = caret + indent + 4;
    return 1;
}

// ---- labels: `#word` in the text (`(^|\s)#([\p{L}\p{N}_-]{1,30})`, a word of digits only is none), shown in the accent; the tab's
// chips filter by them. A letter or digit is one of the scripts the three languages use (no astral letter: Java counts those too,
// they cannot be told apart from emoji by a wchar_t).
#define NC_LABEL_LEN 30
#define NC_LABELS    40

static inline int nc_is_digit(wchar_t ch) { return (ch >= L'0' && ch <= L'9') || (ch >= 0xFF10 && ch <= 0xFF19) || (ch >= 0x0660 && ch <= 0x0669); }

static inline int nc_is_letter(wchar_t ch)
{
    if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z')) return 1;
    if (ch < 0xC0) return ch == 0xAA || ch == 0xB5 || ch == 0xBA;
    if (ch >= 0xC0 && ch <= 0x24F) return ch != 0xD7 && ch != 0xF7;   // Latin-1, Latin Extended
    if (ch >= 0x370 && ch <= 0x52F) return 1;                          // Greek, Cyrillic
    if (ch >= 0x5D0 && ch <= 0x5EA) return 1;                          // Hebrew
    if (ch >= 0x620 && ch <= 0x64A) return 1;                          // Arabic
    if (ch >= 0xE01 && ch <= 0xE30) return 1;                          // Thai
    if (ch >= 0x1100 && ch <= 0x11FF) return 1;                        // Hangul Jamo
    if (ch >= 0x3041 && ch <= 0x3096) return 1;                        // Hiragana
    if (ch >= 0x30A1 && ch <= 0x30FA) return 1;                        // Katakana
    if (ch >= 0x30FC && ch <= 0x30FF) return 1;                        // the long vowel mark, Katakana
    if (ch >= 0x3130 && ch <= 0x318F) return 1;                        // Hangul compatibility Jamo
    if (ch >= 0x3400 && ch <= 0x4DBF) return 1;                        // CJK extension A
    if (ch >= 0x4E00 && ch <= 0x9FFF) return 1;                        // CJK
    if (ch >= 0xAC00 && ch <= 0xD7A3) return 1;                        // Hangul syllables
    if ((ch >= 0xFF21 && ch <= 0xFF3A) || (ch >= 0xFF41 && ch <= 0xFF5A)) return 1;   // full-width Latin
    if (ch >= 0xFF66 && ch <= 0xFF9D) return 1;                        // half-width Katakana
    return 0;
}

static inline int nc_label_char(wchar_t ch) { return nc_is_letter(ch) || nc_is_digit(ch) || ch == L'_' || ch == L'-'; }

// The next label at or after `from`: *start = the index of its '#', *end = just after its last character. FALSE: none.
static inline int nc_label_span(const wchar_t *text, int from, int *start, int *end)
{
    int i;
    for (i = from < 0 ? 0 : from; text[i]; ++i) {
        int e, n = 0, digits = 1;
        if (text[i] != L'#' || (i > 0 && !nc_is_space(text[i - 1]) && text[i - 1] != L'\n')) continue;
        for (e = i + 1; text[e] && nc_label_char(text[e]) && n < NC_LABEL_LEN; ++e, ++n)
            if (!nc_is_digit(text[e])) digits = 0;
        if (n == 0 || digits) continue;
        *start = i;
        *end = e;
        return 1;
    }
    return 0;
}

typedef struct { int n; wchar_t w[NC_LABELS][NC_LABEL_LEN + 1]; } NcLabels;

// Adds the labels of a text (as written, once each: a label is the same in any letter case) to the list; stops at NC_LABELS.
static inline void nc_labels_add(NcLabels *l, const wchar_t *text)
{
    int at = 0, s, e;
    while (nc_label_span(text, at, &s, &e)) {
        int i, have = 0, len = e - s - 1;
        for (i = 0; i < l->n; ++i)
            if ((int)wcslen(l->w[i]) == len && _wcsnicmp(l->w[i], text + s + 1, (size_t)len) == 0) have = 1;
        if (!have && l->n < NC_LABELS) {
            wmemcpy(l->w[l->n], text + s + 1, (size_t)len);
            l->w[l->n][len] = 0;
            ++l->n;
        }
        at = e;
    }
}

// TRUE when the text has this label (the word without its '#'), in any letter case.
static inline int nc_has_label(const wchar_t *text, const wchar_t *label)
{
    int at = 0, s, e;
    size_t len = wcslen(label);
    while (nc_label_span(text, at, &s, &e)) {
        if ((size_t)(e - s - 1) == len && _wcsnicmp(text + s + 1, label, len) == 0) return 1;
        at = e;
    }
    return 0;
}

// ---- the place of a note after it is pinned or unpinned (the server's rule: pin = last among the pinned, unpin = first among the
// unpinned; both are the same slot: right after the last open pinned note of its list). The list's rows, in their order, as
// {list k, open (not done), pinned}; `from` is the row that changed (its own pin does not matter).
typedef struct { int k; int open; int pin; } NcSlot;

// The index the row goes to among the rows without it (what row_move wants as `to`): just after the last other open pinned row
// of its list, else the first open row of its list, else where it is.
static inline int nc_pin_to(const NcSlot *s, int n, int from)
{
    int j, w = 0, last_pin = -1, first_open = -1, home = from;
    if (from < 0 || from >= n) return from;
    for (j = 0; j < n; ++j) {
        if (j == from) continue;
        if (s[j].k == s[from].k && s[j].open) {
            if (s[j].pin) last_pin = w;
            if (first_open < 0) first_open = w;
        }
        ++w;
    }
    if (last_pin >= 0) return last_pin + 1;
    if (first_open >= 0) return first_open;
    return home;
}

#endif
