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

#endif
