// zsync.c - the pet's 바로가기 slots (1-30; nine until 2026-12-03) shared by every device of this PC's
// Aimon account (docs/SERVER.md; until 2026-11-30 through the owner's z server).
//
// The slots live in the account's document `slots` ({slots: {"1": "label |
// target"}, updated, by, v: 2}); `v: 2` tells the server this writer knows 30 slots (a value without it takes
// the stored 10-30 along, server/Code.js slotsKeep_). A put the server refuses (the document is at most 8,000
// characters) is not retried: this PC keeps its slots, logs it once and tries again only when the slots change.
// This module merges per slot, three-way, against what
// this PC last synced with that account (the registry key ZSYNC_REG, which
// also holds the account id):
//   changed only here -> pushed; changed only on the server -> saved into the
//   settings file; changed in both -> this PC wins; cleared on one side ->
//   cleared everywhere.
// The first sync with an account (no record for it: a new install, the move from
// z, or joining another device's account) keeps every filled local slot and takes
// the rest from the server, so an empty new account never clears a slot here.
// The same worker syncs the account's `pet` document: the pet switches (format_pet), and its
// `modules` document: which of Aimon's modules run and the screen recorder's settings
// ([modules] in the settings file, format_mods; the web page's 모듈 card writes it too).
// No identity yet (aimon_net.c registers it), or [secretary] sync_folder = off:
// nothing runs. The network runs on a worker thread; the UI thread only formats,
// compares and saves. Runs 3 s after start, 2 s after the slots change on disk or
// on the server (the presence long poll reports it), else every 5 minutes.
#include "common.h"
#include "aimon_text.h"
#include "version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The z-era record (Software\\vim mouse\\Secretary\\Sync) is not read: its base
// would clear every local slot against a new, empty account.
#define ZSYNC_REG L"Software\\vim mouse\\Secretary\\AimonSync"
#define ZSYNC_FIRST_MS 3000
#define ZSYNC_SOON_MS 2000   // after a change made on this PC: edits in a row go out together
#define ZSYNC_KICK_MS 300    // the server says the account's document moved: a change made on the web page reaches this PC at once
                             // (Kim 2026-12-06: "applying is slow"); a burst of changes still merges, each kick restarts the timer
#define ZSYNC_PERIOD_MS (5 * 60 * 1000)
#define ZSYNC_KEY_MAX 512
#define SLOT_MAX (80 * 3 + 3 + SECRETARY_TARGET_MAX * 3 + 1) // UTF-8 "label | target"
#define SLOTS_DOC_MAX 8000   // A.DOC_MAX of server/Code.js: one document, as JSON text (UTF-16 units)

// m: each slot's meta as config.c keeps it (use count in the low 16 bits, the pin in bit 16): the document's `meta`.
#define META_PIN 0x10000u
typedef struct { char s[SECRETARY_SLOTS][SLOT_MAX]; DWORD m[SECRETARY_SLOTS]; } Slots;

// The pet's switches every device of the account shares (document `pet`, docs/SERVER.md):
// [secretary] roam, play, smooth, react, animate (-1 = follow Windows), shift_tap.
// Merged per key, three-way, like the slots; the first sync with an account takes the
// account's values (a new device gets the owner's choices), or pushes these when it has none.
// A key added later is missing from an older base record: for that key the account's value
// wins, as on a first sync. `size` was a seventh key from 2026-12-03 until the same day's
// "set aimon's size change into the device's setting, rather than whole" (Kim): each PC keeps its
// own [secretary] size now; a base record written with it has a seventh number, which is ignored.
#define PET_KEYS 16
#define PET_UNSET (-100)
// sound, accent (0-5) and tsize (0-2, "text_size" in vim.ini) joined the bubble on 2026-12-04; they are numbers, not flags.
// A `focus` key (the 집중 length, 15 / 25 / 50, "focus_min" in vim.ini) existed from 2026-12-04 until 집중 was removed the same
// day: an account document that still has it is read without error (its key is not in this table, so it is never looked at)
// and a base record written with it is read by pet_parse_list. The server drops the key from a document it is sent.
// hidefs, dodge, aware, night, hungry (switches) and theme (text on the wire, 0..BUBBLE_THEMES-1 here) joined on 2026-12-04 after the language:
// a base record of ten numbers or fewer has them unset (the account's value wins); the server keeps what an older build leaves out.
static const char *const pet_key[PET_KEYS] = {"roam", "play", "smooth", "react", "animate", "shift_tap", "sound", "accent", "tsize", "lang",
                                              "hidefs", "dodge", "aware", "night", "hungry", "theme"};
static const WCHAR *const pet_wkey[PET_KEYS] = {L"roam", L"play", L"smooth", L"react", L"animate", L"shift_tap", L"sound", L"accent", L"text_size", L"lang",
                                                L"hide_fullscreen", L"dodge_caret", L"aware", L"night_tint", L"hungry_mood", L"theme"};
#define PK_LANG 9   // text on the wire (0..3 here)
#define PK_THEME 15 // text on the wire, the theme's id (THEME_IDS)
static const char *const THEME_IDS[BUBBLE_THEMES] = {"default", "night", "sakura", "mint", "mono"};
typedef struct { int v[PET_KEYS]; } PetSet;

// [modules] (document `modules`, docs/SERVER.md): merged per key like the pet switches. Kept here as
// numbers: the hotkey as mods << 16 | vk (0 = none), the mode as REC_MODE_*; in the document the
// hotkey and the mode are their names ("Ctrl+Alt+R", "ask"). record_folder is a path on this PC and
// stays out of it.
// `lock` (the keyboard lock module) came after the first seven keys and `weather` and `weather_line` (날씨 기분) after
// that, so a base record of seven or eight numbers is still read. The two keys of the Google Calendar card module (`calendar` and its lead time)
// sat at 8 and 9 until 2026-12-14; a base record written with them is read with those two numbers dropped. The
// weather city is a text only the web page sets: it is mirrored into [modules] weather_city here (the account's value
// wins, this PC never pushes one: server `put` keeps the stored city) and is not one of these numbers.
// The PC <-> phone tools (clip_hotkey, clip_link, notif, find, battery, snap, snap_hotkey: docs/SERVER.md "Handoff"; `clip` stopped
// being a module on 2026-12-14, always on inside 파일 보내기, so a base record written with it is read with that number dropped) and
// 바로가기 추천 (shortcut_tips) came after the first twelve; the two hotkeys are numbers like record_hotkey.
// 메모, 바로가기 and 알람 (note, shortcuts, alarm, alarm_wake) came after the first twenty-one.
// 화면 캡처 (snip_hotkey, snip_mode, snip_save) came after note_cal; the hotkey is a number like record_hotkey, the mode its name.
#define MOD_KEYS 32
// The key counts of older records: V10 had `clip` at 10; V3..V9 also had `calendar` and `calendar_lead` at 8 and 9 (with `clip` at 12).
#define MOD_KEYS_V10 33 // the last record with `clip` at 10
#define MOD_KEYS_V9 35  // the last record with calendar (8, 9) and clip (12)
#define MOD_KEYS_V8 30  // the keys of the record written before the recording's microphone
#define MOD_KEYS_V7 27  // the keys of the record written before the snipping tool
#define MOD_KEYS_V6 26  // the keys of the record written before the 달력 tab (note_cal)
#define MOD_KEYS_V5 25  // the keys of the record written before alarm_slide
#define MOD_KEYS_V4 21  // the keys of the record written before 메모, 바로가기 and 알람
#define MOD_KEYS_V3 12  // the keys of the record written before the tools and 바로가기 추천
#define MOD_KEYS_V2 8   // the keys of the record written before the weather keys (no calendar keys in it yet)
enum { MK_VIM, MK_RECORD, MK_HOTKEY, MK_MODE, MK_AUDIO, MK_FPS, MK_CURSOR, MK_LOCK, MK_WEATHER, MK_WLINE,
       MK_CLIPKEY, MK_CLIPLINK, MK_NOTIF, MK_FIND, MK_BATTERY, MK_SNAP, MK_SNAPKEY, MK_TIPS,
       MK_NOTE, MK_SHORTCUTS, MK_ALARM, MK_ALARMWAKE, MK_ALARMSLIDE, MK_NOTECAL, MK_SNIPKEY, MK_SNIPMODE, MK_SNIPSAVE,
       MK_MIC, MK_MICGAIN, MK_KBPS, MK_TRACKS, MK_MICNS };
#define MK_IS_HOTKEY(k) ((k) == MK_HOTKEY || (k) == MK_CLIPKEY || (k) == MK_SNAPKEY || (k) == MK_SNIPKEY)
#define MK_IS_MODE(k) ((k) == MK_MODE || (k) == MK_SNIPMODE || (k) == MK_TRACKS)   // the mode's name on the wire
static const char *const mod_key[MOD_KEYS] = {"vim", "record", "record_hotkey", "record_mode", "record_audio",
                                              "record_fps", "record_cursor", "lock",
                                              "weather", "weather_line", "clip_hotkey", "clip_link", "notif",
                                              "find", "battery", "snap", "snap_hotkey", "shortcut_tips",
                                              "note", "shortcuts", "alarm", "alarm_wake", "alarm_slide", "note_cal", "snip_hotkey", "snip_mode", "snip_save",
                                              "record_mic", "record_mic_gain", "record_audio_kbps", "record_tracks", "record_mic_ns"};
static const WCHAR *const mod_wkey[MOD_KEYS] = {L"vim", L"record", L"record_hotkey", L"record_mode",
                                                L"record_audio", L"record_fps", L"record_cursor", L"lock",
                                                L"weather", L"weather_line",
                                                L"clip_hotkey", L"clip_link", L"notif", L"find", L"battery", L"snap",
                                                L"snap_hotkey", L"shortcut_tips", L"note", L"shortcuts", L"alarm",
                                                L"alarm_wake", L"alarm_slide", L"note_cal", L"snip_hotkey", L"snip_mode", L"snip_save",
                                                L"record_mic", L"record_mic_gain", L"record_audio_kbps", L"record_tracks", L"record_mic_ns"};
typedef struct { int v[MOD_KEYS]; } ModSet;

typedef struct {
    Slots local, base, merged;
    int refused;             // 1: the slots were not put (too big, or the server said no); 2: the same slots as last time, not tried
    DWORD merged_hash;
    PetSet pet_local, pet_base, pet_merged;
    BOOL pet_seeded, pet_ok;
    ModSet mod_local, mod_base, mod_merged;
    BOOL mod_seeded, mod_ok;
    WCHAR city[48];          // the account's weather_city (UTF-16) when it has one
    BOOL city_have;
    WCHAR bubble[256];       // the account's 말풍선 구성 (`bubble` of the pet document, UTF-16) when it has one, "" included
    BOOL bubble_have;
    BOOL seeded, ok;
    BOOL retry;              // the server held a newer `slots`, `pet` or `modules` than the one this merge read: merge again, never overwrite
    char key[ZSYNC_KEY_MAX];
    char account[48];
    char why[160];
} Job;

static BOOL g_busy, g_again, g_applying, g_again_kick;
static volatile LONG g_refused;   // hash of the merged slots the server refused (0 = none): not sent again until they change

// SecureZeroMemory is missing from MinGW.org; volatile keeps the stores.
static void wipe(void *p, size_t n)
{
    volatile char *v = (volatile char *)p;
    while (n--) *v++ = 0;
}

// ---------------------------------------------------------------------------
// Growing UTF-8 buffer and a small JSON reader / writer

typedef struct { char *p; size_t len, cap; BOOL failed; } Buf;

static void buf_add(Buf *b, const char *s, size_t n)
{
    if (b->failed) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        char *p;
        while (cap < b->len + n + 1) cap *= 2;
        p = (char *)realloc(b->p, cap);
        if (!p) { b->failed = TRUE; return; }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }

static void buf_json(Buf *b, const char *s)   // s as a JSON string literal
{
    char esc[8];
    buf_add(b, "\"", 1);
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { esc[0] = '\\'; esc[1] = (char)c; buf_add(b, esc, 2); }
        else if (c < 0x20) { snprintf(esc, sizeof(esc), "\\u%04x", c); buf_str(b, esc); }
        else buf_add(b, s, 1);
    }
    buf_add(b, "\"", 1);
}

static const char *jws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

static int hex4(const char *p)
{
    int v = 0, i;
    for (i = 0; i < 4; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

static void put_utf8(Buf *b, unsigned cp)
{
    char u[4];
    if (cp < 0x80) { u[0] = (char)cp; buf_add(b, u, 1); }
    else if (cp < 0x800) { u[0] = (char)(0xC0 | cp >> 6); u[1] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 2); }
    else if (cp < 0x10000) {
        u[0] = (char)(0xE0 | cp >> 12); u[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        u[2] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 3);
    } else {
        u[0] = (char)(0xF0 | cp >> 18); u[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        u[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); u[3] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 4);
    }
}

// p at '"': decodes into out (cleared first); returns the char after the closing quote.
static const char *jstr(const char *p, Buf *out)
{
    out->len = 0;
    buf_add(out, "", 0);
    if (!p || *p != '"') return NULL;
    for (++p; *p && *p != '"'; ++p) {
        if (*p != '\\') { buf_add(out, p, 1); continue; }
        switch (*++p) {
        case '"': case '\\': case '/': buf_add(out, p, 1); break;
        case 'b': buf_add(out, "\b", 1); break;
        case 'f': buf_add(out, "\f", 1); break;
        case 'n': buf_add(out, "\n", 1); break;
        case 'r': buf_add(out, "\r", 1); break;
        case 't': buf_add(out, "\t", 1); break;
        case 'u': {
            int hi = hex4(p + 1), lo;
            if (hi < 0) return NULL;
            p += 4;
            if (hi >= 0xD800 && hi < 0xDC00 && p[1] == '\\' && p[2] == 'u' &&
                (lo = hex4(p + 3)) >= 0xDC00 && lo < 0xE000) {
                put_utf8(out, 0x10000 + ((unsigned)(hi - 0xD800) << 10) + (unsigned)(lo - 0xDC00));
                p += 6;
            } else {
                put_utf8(out, (unsigned)hi);
            }
            break;
        }
        default: return NULL;
        }
    }
    return *p == '"' && !out->failed ? p + 1 : NULL;
}

static const char *jskip(const char *p)
{
    int depth = 0;
    Buf tmp = {0};
    p = jws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') { p = jstr(p, &tmp); free(tmp.p); return p; }
    if (*p != '{' && *p != '[') {
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n' && *p != '\t') ++p;
        return p;
    }
    while (*p) {
        if (*p == '"') { p = jstr(p, &tmp); if (!p) break; continue; }
        if (*p == '{' || *p == '[') ++depth;
        else if ((*p == '}' || *p == ']') && --depth == 0) { free(tmp.p); return p + 1; }
        ++p;
    }
    free(tmp.p);
    return NULL;
}

// The value of member `key` of the object at p, or NULL.
static const char *jfind(const char *p, const char *key)
{
    Buf k = {0};
    p = jws(p);
    if (!p || *p != '{') return NULL;
    for (p = jws(p + 1); p && *p && *p != '}';) {
        p = jws(jstr(p, &k));
        if (!p || *p != ':') break;
        p = jws(p + 1);
        if (k.p && strcmp(k.p, key) == 0) { free(k.p); return p; }
        p = jws(jskip(p));
        if (p && *p == ',') p = jws(p + 1);
        else break;
    }
    free(k.p);
    return NULL;
}

// ---------------------------------------------------------------------------
// Slots on this PC

static void format_slots(Slots *out)
{
    int i;
    ZeroMemory(out, sizeof(*out));
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        const SecretaryShortcut *s = &g_cfg.secretary_shortcuts[i];
        int n;
        if (!s->target[0] || !s->label[0]) continue;
        n = WideCharToMultiByte(CP_UTF8, 0, s->label, -1, out->s[i], SLOT_MAX - 4, NULL, NULL);
        if (n <= 0) { out->s[i][0] = 0; continue; }
        strcat(out->s[i], " | ");
        n = WideCharToMultiByte(CP_UTF8, 0, s->target, -1, out->s[i] + strlen(out->s[i]),
                                (int)(SLOT_MAX - strlen(out->s[i])), NULL, NULL);
        if (n <= 0) out->s[i][0] = 0;
        else out->m[i] = (DWORD)slotmeta_uses(i) | (slotmeta_pinned(i) ? META_PIN : 0);
    }
}

static BOOL slots_equal(const Slots *a, const Slots *b)
{
    int i;
    for (i = 0; i < SECRETARY_SLOTS; ++i)   // a pin counts (it syncs soon); the use counts ride on the next sync
        if (strcmp(a->s[i], b->s[i]) != 0 || ((a->m[i] ^ b->m[i]) & META_PIN)) return FALSE;
    return TRUE;
}

// FNV-1a over every slot and its number, never 0.
static DWORD slots_hash(const Slots *s)
{
    DWORD h = 2166136261u;
    int i;
    const char *p;
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        h = (h ^ (DWORD)(i + 1)) * 16777619u;
        for (p = s->s[i]; *p; ++p) h = (h ^ (unsigned char)*p) * 16777619u;
    }
    return h ? h : 1;
}

static void format_pet(PetSet *out)
{
    out->v[0] = g_cfg.secretary_roam ? 1 : 0;
    out->v[1] = g_cfg.secretary_play ? 1 : 0;
    out->v[2] = g_cfg.secretary_smooth ? 1 : 0;
    out->v[3] = g_cfg.secretary_react ? 1 : 0;
    out->v[4] = g_cfg.secretary_animate < 0 ? -1 : g_cfg.secretary_animate ? 1 : 0;
    out->v[5] = g_cfg.secretary_shift_tap ? 1 : 0;
    out->v[6] = g_cfg.secretary_sound ? 1 : 0;
    out->v[7] = g_cfg.secretary_accent;
    out->v[8] = g_cfg.secretary_tsize;
    out->v[PK_LANG] = g_cfg.secretary_lang;
    out->v[10] = g_cfg.secretary_hidefs ? 1 : 0;
    out->v[11] = g_cfg.secretary_dodge ? 1 : 0;
    out->v[12] = g_cfg.secretary_aware ? 1 : 0;
    out->v[13] = g_cfg.secretary_night ? 1 : 0;
    out->v[14] = g_cfg.secretary_hungry ? 1 : 0;
    out->v[PK_THEME] = g_cfg.secretary_theme;
}

static BOOL pet_equal(const PetSet *a, const PetSet *b)
{
    return memcmp(a->v, b->v, sizeof(a->v)) == 0;
}

// A JSON number or true/false -> -1/0/1, else PET_UNSET.
static int pet_value(const char *p, int key)
{
    long n;
    char *end;
    p = jws(p);
    if (!p) return PET_UNSET;
    if (key == PK_LANG) {   // lang: "" (auto), "ko", "en" or "ja" -> 0..3
        if (strncmp(p, "\"\"", 2) == 0) return 0;
        if (strncmp(p, "\"ko\"", 4) == 0) return 1;
        if (strncmp(p, "\"en\"", 4) == 0) return 2;
        if (strncmp(p, "\"ja\"", 4) == 0) return 3;
        return PET_UNSET;
    }
    if (key == PK_THEME) {   // theme: the id string -> 0..BUBBLE_THEMES-1
        int t;
        for (t = 0; t < BUBBLE_THEMES; ++t) {
            char quoted[24];
            snprintf(quoted, sizeof(quoted), "\"%s\"", THEME_IDS[t]);
            if (strncmp(p, quoted, strlen(quoted)) == 0) return t;
        }
        return PET_UNSET;
    }
    if (strncmp(p, "true", 4) == 0) return 1;
    if (strncmp(p, "false", 5) == 0) return 0;
    n = strtol(p, &end, 10);
    if (end == p) return PET_UNSET;
    if (n < 0) return key == 4 ? -1 : PET_UNSET;   // only animate has "system"
    if (key == 7) return n > 5 ? PET_UNSET : (int)n;   // accent: 0-5
    if (key == 8) return n > 2 ? PET_UNSET : (int)n;   // text size: 0-2
    return n ? 1 : 0;
}

static void format_mods(ModSet *out)
{
    out->v[MK_VIM] = g_cfg.module_vim ? 1 : 0;
    out->v[MK_RECORD] = g_cfg.module_record ? 1 : 0;
    out->v[MK_HOTKEY] = g_cfg.record_hotkey.vk ? (int)(g_cfg.record_hotkey.mods << 16 | g_cfg.record_hotkey.vk) : 0;
    out->v[MK_MODE] = g_cfg.record_mode;
    out->v[MK_AUDIO] = g_cfg.record_audio ? 1 : 0;
    out->v[MK_FPS] = g_cfg.record_fps;
    out->v[MK_CURSOR] = g_cfg.record_cursor ? 1 : 0;
    out->v[MK_LOCK] = g_cfg.module_lock ? 1 : 0;
    out->v[MK_WEATHER] = g_cfg.module_weather ? 1 : 0;
    out->v[MK_WLINE] = g_cfg.weather_line ? 1 : 0;
    out->v[MK_CLIPKEY] = g_cfg.clip_hotkey.vk ? (int)(g_cfg.clip_hotkey.mods << 16 | g_cfg.clip_hotkey.vk) : 0;
    out->v[MK_CLIPLINK] = g_cfg.clip_link ? 1 : 0;
    out->v[MK_NOTIF] = g_cfg.module_notif ? 1 : 0;
    out->v[MK_FIND] = g_cfg.module_find ? 1 : 0;
    out->v[MK_BATTERY] = g_cfg.module_battery ? 1 : 0;
    out->v[MK_SNAP] = g_cfg.module_snap ? 1 : 0;
    out->v[MK_SNAPKEY] = g_cfg.snap_hotkey.vk ? (int)(g_cfg.snap_hotkey.mods << 16 | g_cfg.snap_hotkey.vk) : 0;
    out->v[MK_TIPS] = g_cfg.module_tips ? 1 : 0;
    out->v[MK_NOTE] = g_cfg.module_note ? 1 : 0;
    out->v[MK_SHORTCUTS] = g_cfg.module_shortcuts ? 1 : 0;
    out->v[MK_ALARM] = g_cfg.module_alarm ? 1 : 0;
    out->v[MK_ALARMWAKE] = g_cfg.module_alarm_wake ? 1 : 0;
    out->v[MK_ALARMSLIDE] = g_cfg.module_alarm_slide ? 1 : 0;
    out->v[MK_NOTECAL] = g_cfg.module_note_cal ? 1 : 0;
    out->v[MK_SNIPKEY] = g_cfg.snip_hotkey.vk ? (int)(g_cfg.snip_hotkey.mods << 16 | g_cfg.snip_hotkey.vk) : 0;
    out->v[MK_SNIPMODE] = g_cfg.snip_mode;
    out->v[MK_SNIPSAVE] = g_cfg.snip_save ? 1 : 0;
    out->v[MK_MIC] = g_cfg.record_mic ? 1 : 0;
    out->v[MK_MICGAIN] = g_cfg.record_mic_gain;
    out->v[MK_KBPS] = g_cfg.record_audio_kbps;
    out->v[MK_TRACKS] = g_cfg.record_tracks;
    out->v[MK_MICNS] = g_cfg.record_mic_ns ? 1 : 0;
}

// The wire name of a string-valued key (the hotkey keys are handled apart) and its number back.
static const WCHAR *mode_name_of(int k, int v)
{
    return k == MK_SNIPMODE ? snip_mode_name(v) : k == MK_TRACKS ? record_tracks_name(v) : record_mode_name(v);
}

static int mode_parse_of(int k, const WCHAR *w)
{
    return k == MK_SNIPMODE ? snip_mode_parse(w) : k == MK_TRACKS ? record_tracks_parse(w) : record_mode_parse(w);
}

static BOOL mods_equal(const ModSet *a, const ModSet *b)
{
    return memcmp(a->v, b->v, sizeof(a->v)) == 0;
}

static void hotkey_text(int v, WCHAR *buf, int cch)
{
    Hotkey hk;
    hk.vk = (UINT)(v & 0xFFFF);
    hk.mods = (UINT)(v >> 16) & 0xF;
    format_hotkey(&hk, buf, cch);
}

// The document's value of key k -> the number kept here, or PET_UNSET for a missing or bad value.
static int mods_value(const char *p, int k)
{
    Buf str = {0};
    WCHAR w[64];
    int out = PET_UNSET;
    p = jws(p);
    if (!p) return PET_UNSET;
    if (MK_IS_HOTKEY(k) || MK_IS_MODE(k)) {
        if (*p == '"' && jstr(p, &str) && str.len < 60 &&
            MultiByteToWideChar(CP_UTF8, 0, str.p, -1, w, 64) > 0) {
            if (MK_IS_HOTKEY(k)) {
                Hotkey hk;
                if (parse_hotkey(w, &hk)) out = hk.vk ? (int)(hk.mods << 16 | hk.vk) : 0;
            } else {
                out = mode_parse_of(k, w);
                if (out < 0) out = PET_UNSET;
            }
        }
        free(str.p);
        return out;
    }
    if (k == MK_FPS) {
        char *end;
        long n = strtol(p, &end, 10);
        if (end == p) return PET_UNSET;
        return n < 10 ? 10 : n > 60 ? 60 : (int)n;
    }
    if (k == MK_MICGAIN) {   // signed: pet_value would take a negative one for unset
        char *end;
        long n = strtol(p, &end, 10);
        if (end == p) return PET_UNSET;
        return n < -12 ? -12 : n > 24 ? 24 : (int)n;
    }
    if (k == MK_KBPS) {
        char *end;
        long n = strtol(p, &end, 10);
        return end != p && (n == 96 || n == 128 || n == 192 || n == 256 || n == 320) ? (int)n : PET_UNSET;
    }
    out = pet_value(p, 0);
    return out < 0 ? PET_UNSET : out;
}

static void mods_json(Buf *b, int k, int v)
{
    char num[96];
    WCHAR w[64];
    if (MK_IS_HOTKEY(k) || MK_IS_MODE(k)) {
        if (MK_IS_HOTKEY(k)) hotkey_text(v, w, 64);
        else lstrcpynW(w, mode_name_of(k, v), 64);
        if (WideCharToMultiByte(CP_UTF8, 0, w, -1, num, sizeof(num), NULL, NULL) <= 0) strcpy(num, "none");
        buf_json(b, num);
        return;
    }
    snprintf(num, sizeof(num), "%d", v);
    buf_str(b, num);
}

// One [modules] key from the account into the settings file.
static BOOL mods_save(int k, int v)
{
    WCHAR w[64];
    if (MK_IS_HOTKEY(k)) hotkey_text(v, w, 64);
    else if (MK_IS_MODE(k)) lstrcpynW(w, mode_name_of(k, v), 64);
    else _snwprintf(w, 63, L"%d", v), w[63] = 0;
    return config_save_value(L"modules", mod_wkey[k], w);
}

// "1,1,1,1,-1,1" (the registry record) -> PetSet. A record written before a key existed
// is shorter: the keys it lacks are PET_UNSET (the account's value wins for them). One written
// while size was synced (2026-12-03) has a seventh number, the size: ignored. One written
// while 집중 existed (2026-12-04) has the focus minutes (15, 25 or 50) before the language: dropped, so
// a number above 3 in the language's place marks that layout (a language is 0-3) and the language is the next one.
static BOOL pet_parse_list(const char *s, PetSet *out)
{
    int i, n = 0, v[PET_KEYS + 1];
    char *end;
    for (i = 0; i < PET_KEYS; ++i) out->v[i] = PET_UNSET;
    for (;;) {
        long x = strtol(s, &end, 10);
        if (end == s || x < -1 || x > 60) return FALSE;   // 60: an old record's 집중 minutes (the other keys stay 0-5)
        v[n++] = (int)x;
        s = end;
        if (!*s) break;
        if (*s != ',') return FALSE;
        if (n == PET_KEYS + 1) break;   // a size record's seventh number is left unread
        ++s;
    }
    if (n < 6) return FALSE;   // at least the six keys of the first record
    if (n > PK_LANG && v[PK_LANG] > 3) {   // the focus minutes: skip them
        if (n > PK_LANG + 1) { v[PK_LANG] = v[PK_LANG + 1]; n = PK_LANG + 1; } else n = PK_LANG;
    }
    for (i = 0; i < PET_KEYS && i < n; ++i) out->v[i] = v[i];
    return TRUE;
}

// "label | target" -> entry; FALSE if it is not a valid shortcut here.
static BOOL parse_slot(const char *s, SecretaryShortcut *e)
{
    WCHAR *w = (WCHAR *)malloc(SLOT_MAX * sizeof(WCHAR)), *bar, *label, *target, *end;
    BOOL ok = FALSE;
    ZeroMemory(e, sizeof(*e));
    if (!w) return FALSE;
    if (!s[0]) { free(w); return TRUE; }   // cleared slot
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, SLOT_MAX) > 0 && (bar = wcschr(w, L'|')) != NULL) {
        *bar = 0;
        label = w; target = bar + 1;
        while (*label == L' ') ++label;
        while (*target == L' ') ++target;
        for (end = bar; end > label && end[-1] == L' ';) *--end = 0;
        for (end = target + wcslen(target); end > target && end[-1] == L' ';) *--end = 0;
        if (*label && wcslen(label) < 80 && wcslen(target) < SECRETARY_TARGET_MAX) {
            wcscpy(e->label, label);
            wcscpy(e->target, target);
            ok = secretary_shortcut_valid(e) && e->target[0];
        }
    }
    free(w);
    return ok;
}

// The last synced slots for `account`; FALSE (unseeded) when the record is for another account or none.
static BOOL read_base(Slots *base, const char *account)
{
    HKEY k;
    DWORD seeded = 0, n = sizeof(seeded), type = 0, an, pins = 0, pn = sizeof(pins);
    WCHAR name[4], *w, acct[64], want[64];
    int i;
    ZeroMemory(base, sizeof(*base));
    if (RegOpenKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, KEY_READ, &k) != ERROR_SUCCESS) return FALSE;
    RegQueryValueExW(k, L"seeded", NULL, NULL, (BYTE *)&seeded, &n);
    if (RegQueryValueExW(k, L"pins", NULL, NULL, (BYTE *)&pins, &pn) != ERROR_SUCCESS) pins = 0;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (pins & (1u << i)) base->m[i] = META_PIN;
    an = sizeof(acct) - sizeof(WCHAR);
    if (RegQueryValueExW(k, L"account", NULL, &type, (BYTE *)acct, &an) == ERROR_SUCCESS && type == REG_SZ)
        acct[an / sizeof(WCHAR)] = 0;
    else
        acct[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, account, -1, want, 64);
    want[63] = 0;
    if (!account[0] || wcscmp(acct, want) != 0) { RegCloseKey(k); return FALSE; }
    w = (WCHAR *)malloc(SLOT_MAX * sizeof(WCHAR));
    for (i = 0; w && i < SECRETARY_SLOTS; ++i) {
        DWORD type = 0, size = (SLOT_MAX - 1) * sizeof(WCHAR);
        _snwprintf(name, 4, L"%d", i + 1);
        name[3] = 0;
        if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)w, &size) == ERROR_SUCCESS && type == REG_SZ) {
            w[size / sizeof(WCHAR)] = 0;
            if (WideCharToMultiByte(CP_UTF8, 0, w, -1, base->s[i], SLOT_MAX, NULL, NULL) <= 0)
                base->s[i][0] = 0;
        }
    }
    free(w);
    RegCloseKey(k);
    return seeded == 1;
}

static void write_base(const Slots *s, const char *account)
{
    HKEY k;
    DWORD one = 1;
    WCHAR name[4], *w = (WCHAR *)malloc(SLOT_MAX * sizeof(WCHAR)), acct[64];
    int i;
    DWORD pins = 0;
    if (!w) return;
    for (i = 0; i < SECRETARY_SLOTS; ++i)
        if (s->s[i][0] && (s->m[i] & META_PIN)) pins |= 1u << i;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"pins", 0, REG_DWORD, (const BYTE *)&pins, sizeof(pins));
        for (i = 0; i < SECRETARY_SLOTS; ++i) {
            _snwprintf(name, 4, L"%d", i + 1);
            name[3] = 0;
            if (!s->s[i][0] || MultiByteToWideChar(CP_UTF8, 0, s->s[i], -1, w, SLOT_MAX) <= 0) {
                RegDeleteValueW(k, name);
                continue;
            }
            RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)w, (DWORD)((wcslen(w) + 1) * sizeof(WCHAR)));
        }
        RegSetValueExW(k, L"seeded", 0, REG_DWORD, (const BYTE *)&one, sizeof(one));
        MultiByteToWideChar(CP_UTF8, 0, account, -1, acct, 64);
        acct[63] = 0;
        RegSetValueExW(k, L"account", 0, REG_SZ, (const BYTE *)acct, (DWORD)((wcslen(acct) + 1) * sizeof(WCHAR)));
        RegCloseKey(k);
    }
    free(w);
}

// The pet switches last synced with `account`; FALSE when there is no record for it.
static BOOL read_pet_base(PetSet *base, const char *account)
{
    HKEY k;
    WCHAR acct[64], want[64], w[96];
    DWORD type = 0, an = sizeof(acct) - sizeof(WCHAR), wn = sizeof(w) - sizeof(WCHAR);
    char list[96];
    BOOL ok = FALSE;
    ZeroMemory(base, sizeof(*base));
    if (!account[0] || RegOpenKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, KEY_READ, &k) != ERROR_SUCCESS) return FALSE;
    if (RegQueryValueExW(k, L"account", NULL, &type, (BYTE *)acct, &an) == ERROR_SUCCESS && type == REG_SZ) {
        acct[an / sizeof(WCHAR)] = 0;
        MultiByteToWideChar(CP_UTF8, 0, account, -1, want, 64);
        want[63] = 0;
        if (wcscmp(acct, want) == 0 &&
            RegQueryValueExW(k, L"pet", NULL, &type, (BYTE *)w, &wn) == ERROR_SUCCESS && type == REG_SZ) {
            w[wn / sizeof(WCHAR)] = 0;
            ok = WideCharToMultiByte(CP_UTF8, 0, w, -1, list, sizeof(list), NULL, NULL) > 0 &&
                 pet_parse_list(list, base);
        }
    }
    RegCloseKey(k);
    return ok;
}

// A registry list of n numbers ("1,1,393298,0,1,30,1") -> v; FALSE if it is not one.
static BOOL parse_int_list(const char *s, int *v, int n)
{
    int i;
    char *end;
    for (i = 0; i < n; ++i) {
        long x = strtol(s, &end, 10);
        if (end == s) return FALSE;
        v[i] = (int)x;
        s = end;
        if (i + 1 < n) {
            if (*s != ',') return FALSE;
            ++s;
        }
    }
    return *s == 0;
}

// The keys from `from` on have no base (the record is older than they are).
static BOOL set_unset_from(ModSet *m, int from)
{
    int i;
    for (i = from; i < MOD_KEYS; ++i) m->v[i] = PET_UNSET;
    return TRUE;
}

// A record written before 2026-12-14 still had `calendar` / `calendar_lead` (8, 9) and/or `clip` (12 with them, 10 without):
// `old_n` numbers, those dropped, the keys newer than the record unset.
static BOOL parse_old_mods(const char *list, ModSet *m, int old_n, BOOL has_cal)
{
    int tmp[MOD_KEYS_V9], i, j = 0;
    if (!parse_int_list(list, tmp, old_n)) return FALSE;
    for (i = 0; i < old_n; ++i) {
        if (has_cal ? (i == 8 || i == 9 || i == 12) : (i == 10)) continue;
        m->v[j++] = tmp[i];
    }
    return set_unset_from(m, j);
}

// The [modules] values last synced with `account`; FALSE when there is no record for it.
static BOOL read_mods_base(ModSet *base, const char *account)
{
    HKEY k;
    WCHAR acct[64], want[64], w[256];
    DWORD type = 0, an = sizeof(acct) - sizeof(WCHAR), wn = sizeof(w) - sizeof(WCHAR);
    char list[256];
    BOOL ok = FALSE;
    ZeroMemory(base, sizeof(*base));
    if (!account[0] || RegOpenKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, KEY_READ, &k) != ERROR_SUCCESS) return FALSE;
    if (RegQueryValueExW(k, L"account", NULL, &type, (BYTE *)acct, &an) == ERROR_SUCCESS && type == REG_SZ) {
        acct[an / sizeof(WCHAR)] = 0;
        MultiByteToWideChar(CP_UTF8, 0, account, -1, want, 64);
        want[63] = 0;
        if (wcscmp(acct, want) == 0 &&
            RegQueryValueExW(k, L"modules", NULL, &type, (BYTE *)w, &wn) == ERROR_SUCCESS && type == REG_SZ) {
            w[wn / sizeof(WCHAR)] = 0;
            ok = WideCharToMultiByte(CP_UTF8, 0, w, -1, list, sizeof(list), NULL, NULL) > 0 &&
                 (parse_int_list(list, base->v, MOD_KEYS) ||
                  parse_old_mods(list, base, MOD_KEYS_V10, FALSE) ||
                  parse_old_mods(list, base, MOD_KEYS_V9, TRUE) ||
                  // written before the recording's microphone: those keys have no base, the account's value wins
                  parse_old_mods(list, base, MOD_KEYS_V8, TRUE) ||
                  // written before the snipping tool: those keys have no base, the account's value wins
                  parse_old_mods(list, base, MOD_KEYS_V7, TRUE) ||
                  // written before the 달력 tab: that key has no base, the account's value wins
                  parse_old_mods(list, base, MOD_KEYS_V6, TRUE) ||
                  // written before the slide to turn off: that key has no base, the account's value wins
                  parse_old_mods(list, base, MOD_KEYS_V5, TRUE) ||
                  // written before 메모, 바로가기 and 알람: those keys have no base, the account's value wins
                  parse_old_mods(list, base, MOD_KEYS_V4, TRUE) ||
                  // written before the PC <-> phone tools and 바로가기 추천: those keys have no base, the account's value wins
                  parse_old_mods(list, base, MOD_KEYS_V3, TRUE) ||
                  // written before the weather keys: those keys have no base, the account's value wins for them
                  (parse_int_list(list, base->v, MOD_KEYS_V2) && set_unset_from(base, MOD_KEYS_V2)) ||
                  // written before `lock` existed, too
                  (parse_int_list(list, base->v, MOD_KEYS_V2 - 1) && set_unset_from(base, MOD_KEYS_V2 - 1)));
        }
    }
    RegCloseKey(k);
    return ok;
}

static void write_mods_base(const ModSet *m)
{
    HKEY k;
    char list[256];
    WCHAR w[256];
    int i, n = 0;
    for (i = 0; i < MOD_KEYS; ++i)
        n += snprintf(list + n, sizeof(list) - (size_t)n, i ? ",%d" : "%d", m->v[i]);
    MultiByteToWideChar(CP_UTF8, 0, list, -1, w, 256);
    w[255] = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"modules", 0, REG_SZ, (const BYTE *)w, (DWORD)((wcslen(w) + 1) * sizeof(WCHAR)));
        RegCloseKey(k);
    }
}

// After write_base, which records the account the values belong to.
static void write_pet_base(const PetSet *p)
{
    HKEY k;
    char list[96];
    WCHAR w[96];
    int i, n = 0;
    for (i = 0; i < PET_KEYS; ++i)
        n += snprintf(list + n, sizeof(list) - (size_t)n, i ? ",%d" : "%d", p->v[i]);
    MultiByteToWideChar(CP_UTF8, 0, list, -1, w, 96);
    w[95] = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, ZSYNC_REG, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"pet", 0, REG_SZ, (const BYTE *)w, (DWORD)((wcslen(w) + 1) * sizeof(WCHAR)));
        RegCloseKey(k);
    }
}

// This PC's Aimon key (and account); FALSE when there is none yet or the slot sync is off.
static BOOL read_key(char *out, int cch, char *account, int acch)
{
    AimonId id;
    BOOL ok;
    out[0] = 0;
    if (account) account[0] = 0;
    if (_wcsicmp(g_cfg.secretary_sync_folder, L"off") == 0) return FALSE;
    ok = aimon_identity(&id) && (int)strlen(id.key) < cch;
    if (ok) {
        strcpy(out, id.key);
        if (account) snprintf(account, acch, "%s", id.account);
    }
    wipe(&id, sizeof(id));
    return ok;
}

// ---------------------------------------------------------------------------
// Worker: Aimon server calls

// {"ok":true,"v":...}: returns a pointer to v, or NULL (why says what the server said).
static const char *zresult(const char *resp, char *why, int cch)
{
    if (!aimon_ok(resp, why, cch)) return NULL;
    return jfind(resp, "v");
}

// The `seq` of a get's answer v, the base number the put of the merged document carries: with it the server applies a
// deletion and refuses to overwrite what another device wrote after the get (`stored: false`, read and merge again).
static void base_seq_of(const char *v, char *out, int cap)
{
    const char *sq = v ? jfind(v, "seq") : NULL;
    int n = 0;
    while (sq && sq[n] >= '0' && sq[n] <= '9' && n < cap - 1) { out[n] = sq[n]; ++n; }
    out[n] = 0;
}

// A put's answer v: TRUE when the server kept the document it had (another writer came between the get and the put).
static BOOL put_stale(const char *v)
{
    const char *s = v ? jfind(v, "stored") : NULL;
    return s && strncmp(s, "false", 5) == 0;
}

// `"],"t":` closing a put's args, after its base number when the get gave one
static void put_tail(Buf *body, const char *base_seq)
{
    if (base_seq[0]) {
        buf_str(body, ",");
        buf_str(body, base_seq);
    }
    buf_str(body, "],\"t\":");
}

static DWORD WINAPI zsync_worker(LPVOID param)
{
    Job *j = (Job *)param;
    Slots *remote = (Slots *)calloc(1, sizeof(Slots));
    Buf body = {0}, val = {0}, ops = {0};
    char *resp = NULL, name[4], num[32], host[MAX_COMPUTERNAME_LENGTH + 1] = "PC";
    const char *v, *slots;
    char base_seq[24] = "";   // the `seq` of the document a merge read: its put carries it (a slots put without it deletes nothing, server/Links.js)
    BOOL have_doc = FALSE, differ = FALSE;
    DWORD hn = sizeof(host);
    int i;

    if (!remote) { snprintf(j->why, sizeof(j->why), "out of memory"); goto done; }
    GetComputerNameA(host, &hn);
    buf_str(&body, "{\"fn\":\"get\",\"args\":[\"slots\"],\"t\":");
    buf_json(&body, j->key);
    buf_str(&body, "}");
    if (body.failed || !(resp = aimon_post(body.p, j->why, sizeof(j->why)))) goto done;
    if (!(v = zresult(resp, j->why, sizeof(j->why)))) goto done;
    base_seq_of(v, base_seq, sizeof(base_seq));
    v = jfind(v, "value");
    if (v && *v == '{') {
        have_doc = TRUE;
        if ((slots = jfind(v, "slots")) != NULL)
            for (i = 0; i < SECRETARY_SLOTS; ++i) {
                const char *s;
                snprintf(name, sizeof(name), "%d", i + 1);
                if ((s = jfind(slots, name)) != NULL && *s == '"' && jstr(s, &val) && val.len < SLOT_MAX)
                    strcpy(remote->s[i], val.p);
            }
        if ((slots = jfind(v, "meta")) != NULL && *slots == '{')   // {"3": [pin, uses]}
            for (i = 0; i < SECRETARY_SLOTS; ++i) {
                const char *s;
                snprintf(name, sizeof(name), "%d", i + 1);
                if (remote->s[i][0] && (s = jfind(slots, name)) != NULL && *s == '[') {
                    char *end;
                    long pin = strtol(s + 1, &end, 10), uses = *end == ',' ? strtol(end + 1, &end, 10) : 0;
                    remote->m[i] = (DWORD)(uses < 0 ? 0 : uses > 9999 ? 9999 : uses) | (pin ? META_PIN : 0);
                }
            }
    }
    for (i = 0; i < SECRETARY_SLOTS; ++i) {
        const char *lo = j->local.s[i], *re = remote->s[i], *ba = j->base.s[i];
        const char *m = j->seeded ? (strcmp(lo, ba) != 0 ? lo : re) : (lo[0] ? lo : re);
        DWORD lm = j->local.m[i], rm = remote->m[i], bm = j->base.m[i], mm;
        strcpy(j->merged.s[i], m);
        if (strcmp(m, re) != 0) differ = TRUE;
        // the meta follows the slot's content: the same shortcut on both sides merges (use counts only grow, a pin
        // changed here since the last sync wins), else it is the winner's own
        if (!m[0]) mm = 0;
        else if (strcmp(m, lo) == 0 && strcmp(m, re) == 0) {
            DWORD pin = j->seeded ? (((lm ^ bm) & META_PIN) ? (lm & META_PIN) : (rm & META_PIN)) : ((lm | rm) & META_PIN);
            mm = ((lm & 0xFFFF) > (rm & 0xFFFF) ? (lm & 0xFFFF) : (rm & 0xFFFF)) | pin;
        } else mm = strcmp(m, lo) == 0 ? lm : rm;
        j->merged.m[i] = mm;
        if (m[0] && mm != rm) differ = TRUE;
    }
    if (differ || !have_doc) {
        buf_str(&ops, "{\"slots\":{");
        for (i = 0, differ = FALSE; i < SECRETARY_SLOTS; ++i) {
            if (!j->merged.s[i][0]) continue;
            if (differ) buf_str(&ops, ",");
            snprintf(name, sizeof(name), "%d", i + 1);
            buf_json(&ops, name);
            buf_str(&ops, ":");
            buf_json(&ops, j->merged.s[i]);
            differ = TRUE;
        }
        {
            FILETIME ft;
            ULONGLONG t;
            char *d = num + sizeof(num) - 1;
            GetSystemTimeAsFileTime(&ft);
            t = (((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL) / 10000;
            *d = 0;   // decimal by hand: %llu differs between the two C runtimes
            do { *--d = (char)('0' + (int)(t % 10)); t /= 10; } while (t && d > num);
            memmove(num, d, strlen(d) + 1);
        }
        buf_str(&ops, "},\"meta\":{");
        for (i = 0, differ = FALSE; i < SECRETARY_SLOTS; ++i) {
            char pair[24];
            if (!j->merged.s[i][0] || !j->merged.m[i]) continue;
            snprintf(pair, sizeof(pair), "\"%d\":[%d,%d]", i + 1, (j->merged.m[i] & META_PIN) ? 1 : 0, (int)(j->merged.m[i] & 0xFFFF));
            if (differ) buf_str(&ops, ",");
            buf_str(&ops, pair);
            differ = TRUE;
        }
        buf_str(&ops, "},\"updated\":");
        buf_str(&ops, num);
        buf_str(&ops, ",\"by\":");
        buf_json(&ops, host);
        buf_str(&ops, ",\"v\":3}");
        if (ops.failed) { snprintf(j->why, sizeof(j->why), "out of memory"); goto done; }
        j->merged_hash = slots_hash(&j->merged);
        if ((DWORD)g_refused == j->merged_hash) {
            j->refused = 2;   // the server refused exactly these slots: not again until they change
        } else {
            int units = MultiByteToWideChar(CP_UTF8, 0, ops.p, -1, NULL, 0) - 1;   // the server counts UTF-16 units
            if (units > SLOTS_DOC_MAX) {
                j->refused = 1;
                snprintf(j->why, sizeof(j->why), "the shortcuts take %d of %d characters", units, SLOTS_DOC_MAX);
            }
        }
        if (!j->refused) {
            body.len = 0;
            buf_str(&body, "{\"fn\":\"put\",\"args\":[\"slots\",");
            buf_str(&body, ops.p);
            put_tail(&body, base_seq);
            buf_json(&body, j->key);
            buf_str(&body, "}");
            free(resp);
            resp = NULL;
            if (body.failed || !(resp = aimon_post(body.p, j->why, sizeof(j->why)))) goto done;
            // the server said no because of the document itself (too big, bad slot): keep ours, say so once
            if (!(v = zresult(resp, j->why, sizeof(j->why)))) {
                if (!strstr(j->why, "invalid_argument")) goto done;
                j->refused = 1;
            } else if (put_stale(v)) {
                // another device (or the web page) wrote `slots` after the get: nothing of this merge is kept, read again
                j->retry = TRUE;
                snprintf(j->why, sizeof(j->why), "the shortcuts changed on the account meanwhile, merging again");
                goto done;
            }
        }
    }
    j->ok = TRUE;

    // The pet's switches (document `pet`): the slots above are already safe if this fails.
    {
        PetSet remote_pet;
        BOOL have_pet = FALSE, pet_differ = FALSE;
        body.len = 0;
        buf_str(&body, "{\"fn\":\"get\",\"args\":[\"pet\"],\"t\":");
        buf_json(&body, j->key);
        buf_str(&body, "}");
        free(resp);
        resp = NULL;
        if (body.failed || !(resp = aimon_post(body.p, j->why, sizeof(j->why)))) goto done;
        if (!(v = zresult(resp, j->why, sizeof(j->why)))) goto done;
        base_seq_of(v, base_seq, sizeof(base_seq));
        v = jfind(v, "value");
        {   // 말풍선 구성: a text only the web page sets, mirrored into [secretary] bubble and never pushed (the server keeps
            // it when this PC's put leaves it out); "" (the default again) is mirrored too
            const char *f = v && *v == '{' ? jfind(v, "bubble") : NULL;
            Buf bb = {0};
            j->bubble[0] = 0;
            j->bubble_have = FALSE;
            if (f && *f == '"' && jstr(f, &bb) && bb.p && bb.len < 250 &&
                MultiByteToWideChar(CP_UTF8, 0, bb.p, -1, j->bubble, 256) > 0) {
                j->bubble[255] = 0;
                j->bubble_have = TRUE;
            }
            free(bb.p);
        }
        for (i = 0; i < PET_KEYS; ++i) {
            const char *f = v && *v == '{' ? jfind(v, pet_key[i]) : NULL;
            remote_pet.v[i] = f ? pet_value(f, i) : PET_UNSET;
            if (remote_pet.v[i] != PET_UNSET) have_pet = TRUE;
        }
        for (i = 0; i < PET_KEYS; ++i) {
            int lo = j->pet_local.v[i], re = remote_pet.v[i];
            BOOL seeded = j->pet_seeded && j->pet_base.v[i] != PET_UNSET;
            int m = re == PET_UNSET ? lo : seeded && lo != j->pet_base.v[i] ? lo : re;
            j->pet_merged.v[i] = m;
            if (m != re) pet_differ = TRUE;
        }
        if (pet_differ || !have_pet) {
            ops.len = 0;
            buf_str(&ops, "{");
            for (i = 0; i < PET_KEYS; ++i) {
                buf_json(&ops, pet_key[i]);
                if (i == PK_LANG) {   // lang is text on the wire
                    static const char *const code[4] = {":\"\",", ":\"ko\",", ":\"en\",", ":\"ja\","};
                    int lv = j->pet_merged.v[i];
                    buf_str(&ops, code[lv < 0 || lv > 3 ? 0 : lv]);
                    continue;
                }
                if (i == PK_THEME) {   // theme is text on the wire too
                    int tv = j->pet_merged.v[i];
                    snprintf(num, sizeof(num), ":\"%s\",", THEME_IDS[tv < 0 || tv >= BUBBLE_THEMES ? 0 : tv]);
                    buf_str(&ops, num);
                    continue;
                }
                snprintf(num, sizeof(num), ":%d,", j->pet_merged.v[i]);
                buf_str(&ops, num);
            }
            buf_str(&ops, "\"by\":");
            buf_json(&ops, host);
            buf_str(&ops, "}");
            body.len = 0;
            buf_str(&body, "{\"fn\":\"put\",\"args\":[\"pet\",");
            if (!ops.failed) buf_str(&body, ops.p);
            put_tail(&body, base_seq);
            buf_json(&body, j->key);
            buf_str(&body, "}");
            free(resp);
            resp = NULL;
            if (ops.failed || body.failed || !(resp = aimon_post(body.p, j->why, sizeof(j->why)))) goto done;
            if (!(v = zresult(resp, j->why, sizeof(j->why)))) goto done;
            if (put_stale(v)) { j->retry = TRUE; goto done; }   // a switch changed elsewhere after the get: merge again, never overwrite it
        }
        j->pet_ok = TRUE;
    }

    // The modules (document `modules`): the same merge, key by key.
    {
        ModSet remote_mod;
        BOOL have_mod = FALSE, mod_differ = FALSE;
        body.len = 0;
        buf_str(&body, "{\"fn\":\"get\",\"args\":[\"modules\"],\"t\":");
        buf_json(&body, j->key);
        buf_str(&body, "}");
        free(resp);
        resp = NULL;
        if (body.failed || !(resp = aimon_post(body.p, j->why, sizeof(j->why)))) goto done;
        if (!(v = zresult(resp, j->why, sizeof(j->why)))) goto done;
        base_seq_of(v, base_seq, sizeof(base_seq));
        v = jfind(v, "value");
        {   // the city the web page set (a text: mirrored into the settings file, never pushed)
            const char *f = v && *v == '{' ? jfind(v, "weather_city") : NULL;
            Buf cb = {0};
            j->city[0] = 0;
            j->city_have = FALSE;
            if (f && *f == '"' && jstr(f, &cb) && cb.p && cb.len < 120 &&
                MultiByteToWideChar(CP_UTF8, 0, cb.p, -1, j->city, 48) > 0) {
                j->city[47] = 0;
                j->city_have = TRUE;
            }
            free(cb.p);
        }
        for (i = 0; i < MOD_KEYS; ++i) {
            const char *f = v && *v == '{' ? jfind(v, mod_key[i]) : NULL;
            remote_mod.v[i] = f ? mods_value(f, i) : PET_UNSET;
            if (remote_mod.v[i] != PET_UNSET) have_mod = TRUE;
        }
        for (i = 0; i < MOD_KEYS; ++i) {
            int lo = j->mod_local.v[i], re = remote_mod.v[i];
            int m = re == PET_UNSET ? lo
                  : j->mod_seeded && j->mod_base.v[i] != PET_UNSET && lo != j->mod_base.v[i] ? lo : re;
            j->mod_merged.v[i] = m;
            if (m != re) mod_differ = TRUE;
        }
        if (mod_differ || !have_mod) {
            ops.len = 0;
            buf_str(&ops, "{");
            for (i = 0; i < MOD_KEYS; ++i) {
                buf_json(&ops, mod_key[i]);
                buf_str(&ops, ":");
                mods_json(&ops, i, j->mod_merged.v[i]);
                buf_str(&ops, ",");
            }
            buf_str(&ops, "\"by\":");
            buf_json(&ops, host);
            buf_str(&ops, "}");
            body.len = 0;
            buf_str(&body, "{\"fn\":\"put\",\"args\":[\"modules\",");
            if (!ops.failed) buf_str(&body, ops.p);
            put_tail(&body, base_seq);
            buf_json(&body, j->key);
            buf_str(&body, "}");
            free(resp);
            resp = NULL;
            if (ops.failed || body.failed || !(resp = aimon_post(body.p, j->why, sizeof(j->why)))) goto done;
            if (!(v = zresult(resp, j->why, sizeof(j->why)))) goto done;
            if (put_stale(v)) { j->retry = TRUE; goto done; }
        }
        j->mod_ok = TRUE;
    }
done:
    wipe(j->key, sizeof(j->key));
    if (body.p) wipe(body.p, body.len);
    free(body.p); free(val.p); free(ops.p); free(resp); free(remote);
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_ZSYNC_DONE, 0, (LPARAM)j)) free(j);
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread

static void schedule(UINT ms)
{
    if (g_main_wnd) SetTimer(g_main_wnd, ZSYNC_TIMER, ms, NULL);
}

void zsync_start(void)
{
    char key[ZSYNC_KEY_MAX];
    if (read_key(key, sizeof(key), NULL, 0)) schedule(ZSYNC_FIRST_MS);
    wipe(key, sizeof(key));
}

// The slots changed on the server (the presence long poll saw the document move): sync soon.
void zsync_kick(void)
{
    if (g_busy) g_again = g_again_kick = TRUE;
    else schedule(ZSYNC_KICK_MS);
}

// This PC moved to another account: forget what it last synced, so the next sync seeds again.
void zsync_reset_base(void)
{
    RegDeleteKeyW(HKEY_CURRENT_USER, ZSYNC_REG);
}

void zsync_on_timer(void)
{
    Job *j;
    HANDLE th;

    schedule(ZSYNC_PERIOD_MS);
    zlinks_sync();   // the account's programs and the shortcuts past slot 30 (zlinks.c): its own worker, one call when nothing moved
    if (g_busy) { g_again = TRUE; return; }
    j = (Job *)calloc(1, sizeof(Job));
    if (!j) return;
    if (!read_key(j->key, sizeof(j->key), j->account, sizeof(j->account))) { free(j); return; }
    format_slots(&j->local);
    j->seeded = read_base(&j->base, j->account);
    format_pet(&j->pet_local);
    j->pet_seeded = j->seeded && read_pet_base(&j->pet_base, j->account);
    format_mods(&j->mod_local);
    j->mod_seeded = j->seeded && read_mods_base(&j->mod_base, j->account);
    g_busy = TRUE;
    g_again = g_again_kick = FALSE;
    th = CreateThread(NULL, 0, zsync_worker, j, 0, NULL);
    if (!th) { g_busy = FALSE; wipe(j->key, sizeof(j->key)); free(j); return; }
    CloseHandle(th);
}

void zsync_config_changed(void)
{
    Slots *now, *base;
    BOOL seeded;
    char key[ZSYNC_KEY_MAX], account[48];

    if (g_applying || !read_key(key, sizeof(key), account, sizeof(account))) return;
    wipe(key, sizeof(key));
    now = (Slots *)malloc(sizeof(Slots));
    base = (Slots *)malloc(sizeof(Slots));
    if (now && base) {
        PetSet pet_now, pet_base;
        ModSet mod_now, mod_base;
        format_slots(now);
        format_pet(&pet_now);
        format_mods(&mod_now);
        seeded = read_base(base, account);
        if (!seeded || !slots_equal(now, base) ||
            !read_pet_base(&pet_base, account) || !pet_equal(&pet_now, &pet_base) ||
            !read_mods_base(&mod_base, account) || !mods_equal(&mod_now, &mod_base)) {
            if (g_busy) g_again = TRUE;
            else schedule(ZSYNC_SOON_MS);
        }
    }
    free(now);
    free(base);
}

void zsync_on_done(LPARAM lp)
{
    Job *j = (Job *)lp;
    Slots *now = (Slots *)malloc(sizeof(Slots));
    int i, saved = 0, pins = 0;

    g_busy = FALSE;
    if (!j) { free(now); return; }
    if (!j->ok) {
        if (j->retry) g_again = TRUE;
        else app_log(L"zsync: %hs", j->why);
    } else if (now) {
        PetSet pet_now;
        ModSet mod_now;
        format_slots(now);
        format_pet(&pet_now);
        format_mods(&mod_now);
        if (!slots_equal(now, &j->local) || !pet_equal(&pet_now, &j->pet_local) ||
            !mods_equal(&mod_now, &j->mod_local)) {
            g_again = TRUE;   // edited while the worker ran: merge again with the new slots
        } else {
            if (j->refused) {   // not stored: this PC keeps its slots and the base stays; once per set of slots
                if ((DWORD)g_refused != j->merged_hash) {
                    app_log(L"zsync: shortcuts not saved to the Aimon account: %hs", j->why);
                    tray_balloon(TX(T_AIMON),
                                 TX(T_Z_SLOTS_TOO_LONG));
                    InterlockedExchange(&g_refused, (LONG)j->merged_hash);
                }
            } else {
                InterlockedExchange(&g_refused, 0);
                g_applying = TRUE;
                for (i = 0; i < SECRETARY_SLOTS; ++i) {
                    SecretaryShortcut e;
                    if (strcmp(j->merged.s[i], now->s[i]) == 0) continue;
                    if (parse_slot(j->merged.s[i], &e) && secretary_save_setting(i, &e, 0)) ++saved;
                }
                g_applying = FALSE;
                for (i = 0; i < SECRETARY_SLOTS; ++i) {   // the meta; counts used while the worker ran are kept
                    int uses = (int)(j->merged.m[i] & 0xFFFF);
                    BOOL pin = (j->merged.m[i] & META_PIN) != 0;
                    if (strcmp(j->merged.s[i], j->local.s[i]) == 0 && slotmeta_uses(i) > uses) uses = slotmeta_uses(i);
                    if (slotmeta_pinned(i) != pin) ++pins;
                    slotmeta_set(i, pin, j->merged.s[i][0] ? uses : 0);
                }
                if (pins) secretary_config_changed();   // the pins are the list's first key and arrived after the slots' reload (or alone): an open bubble sorts again
                write_base(&j->merged, j->account);
                if (saved) app_log(L"zsync: %d shortcut slot(s) from the Aimon account", saved);
            }
            if (j->retry) g_again = TRUE;   // pet or modules changed on the account meanwhile: what this merge got stays, the rest next time
            if (j->pet_ok) {
                int changed = 0;
                write_pet_base(&j->pet_merged);
                g_applying = TRUE;
                for (i = 0; i < PET_KEYS; ++i)
                    if (j->pet_merged.v[i] != pet_now.v[i] && (i == PK_LANG ? secretary_save_lang(j->pet_merged.v[i]) : secretary_save_flag(pet_wkey[i], j->pet_merged.v[i])))
                        ++changed;
                if (j->bubble_have && wcscmp(j->bubble, g_cfg.secretary_bubble) != 0 &&
                    config_save_value(L"secretary", L"bubble", j->bubble))
                    ++changed;
                if (changed) {
                    app_log(L"zsync: %d pet setting(s) from the Aimon account", changed);
                    app_config_written();   // reloads; zsync_config_changed sees g_applying
                }
                g_applying = FALSE;
            } else if (!j->retry) {
                app_log(L"zsync: pet settings: %hs", j->why);
            }
            if (j->mod_ok) {
                int changed = 0;
                write_mods_base(&j->mod_merged);
                g_applying = TRUE;
                for (i = 0; i < MOD_KEYS; ++i)
                    if (j->mod_merged.v[i] != mod_now.v[i] && mods_save(i, j->mod_merged.v[i]))
                        ++changed;
                if (j->city_have && wcscmp(j->city, g_cfg.weather_city) != 0 &&
                    config_save_value(L"modules", L"weather_city", j->city))
                    ++changed;
                if (changed) {
                    app_log(L"zsync: %d module setting(s) from the Aimon account", changed);
                    app_config_written();
                }
                g_applying = FALSE;
            } else if (j->pet_ok && !j->retry) {
                app_log(L"zsync: module settings: %hs", j->why);
            }
        }
    }
    free(now);
    free(j);
    if (g_again) {
        g_again = FALSE;
        schedule(g_again_kick ? ZSYNC_KICK_MS : ZSYNC_SOON_MS);
        g_again_kick = FALSE;
    }
}
