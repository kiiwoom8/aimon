// aimon_handoff.c - everyday tools between the account's PC and phone, carried by the relay (<= 512 bytes a message, kept 60 s) or,
// for more, by parcels (docs/SERVER.md "Handoff"; README "Modules"). Each is a module, off by default, switched on the web page's
// 모듈 tab, the tray's 모듈 submenu or [modules] of the settings file:
//
//   clip     클립보드 보내기. The 클립보드 보내기 item of 파일 보내기's menu (aimon_parcel.c; no bubble item of its own) and clip_hotkey send the PC's clipboard text to the phone (relay message `clip`, text <= 400
//            bytes; longer text, or an image, as a parcel named aimon-clip-*); the phone sends the same way. A received text goes into the
//            clipboard and a card beside her says so (the first 40 characters). One single http(s) address opens in the default browser
//            (clip_link, default on) or shows a card with an 열기 button. Nothing is ever sent on every copy: only on a press.
//   notif    알림 보기. The phone's notifications (the apps chosen on the phone) arrive as `notif` messages: a card beside her for 8 s.
//   find     폰 찾기. A bubble item, shown while a phone is online (or was seen within a day): `find` rings the phone for up to 30 s.
//   battery  폰 배터리. The phone's battery from its menu document (whoami `bat`): in the account window's device list, and one card at
//            15 % or less unplugged.
//
// The cards queue: one at a time beside her, after the schedule card (tailmon_presence.c runs handoff_on_timer after it), never with the
// bubble open; a card that waits 30 s, or she is away, becomes a tray balloon. Threads: the UI thread decides; one worker asks whoami
// (slot 3 of tailmon_call: its WinINet handles close at quit) for the phones and posts WM_APP_HANDOFF. Pure helpers: aimon_handoff.h.
#include "common.h"
#include "aimon_text.h"
#include "aimon_handoff.h"

#include <objbase.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HO_PHONES      6
#define HO_SLOT        3                    // tailmon_call's connection of this file
#define HO_BEAT_MS     (3 * 60 * 1000)      // the phones are asked this often while a module needs them
#define HO_GAP_MS      5000                 // ... and never more often than this
#define HO_SEEN_MS     (24LL * 3600 * 1000) // a phone seen this recently may be asked to ring
#define HO_Q           6
#define HO_CARD_WAIT   30000
#define HO_FIND_ACK    10000
#define HO_FIND_LIFE   35000
#define HO_NOTE_MS     8000                 // SECRETARY_NOTE_MS
#define HO_BAT_LOW     15
#define HO_TEXT_BYTES  (1024 * 1024)        // a clipboard text received as a parcel: at most this

typedef struct { char id[48]; char name[96]; BOOL online; long long seen_ago; BOOL has_bat; int pct; int chg; } Phone;
typedef struct { int n; Phone p[HO_PHONES]; } PhoneList;
typedef struct { int kind; WCHAR when[24], title[128], sub[64]; int life; DWORD since; WCHAR url[HO_URL_MAX + 8]; } QCard;

static BOOL g_inited;                       // UI
static Phone g_phone[HO_PHONES];            // UI: the account's other phones as the last whoami had them
static int g_nphone;
static BOOL g_have_phones;
static QCard g_q[HO_Q];                     // UI: the cards waiting for the card slot
static int g_qn;
static WCHAR g_link[HO_URL_MAX + 8];        // UI: the address of the link card on screen
static BOOL g_find_on, g_find_acked;        // UI: a ring was asked / the phone said it rings
static DWORD g_find_since;
static char g_find_to[48];
static char g_warned[HO_PHONES][48];        // UI: phones whose low battery was told (until charged)
static HANDLE g_thread, g_ev;
static volatile LONG g_stop, g_run_at;      // g_run_at: GetTickCount of the worker's last run
static DWORD g_try_at;                      // UI: the last time a run was asked for from the timer

// ---------------------------------------------------------------------------
// Small helpers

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

static BOOL is_true(const char *v) { return v && strncmp(v, "true", 4) == 0; }

static BOOL she_here(void) { return tailmon_presence_holds() && !secretary_presence_offscreen(); }

static BOOL wide(const char *utf8, WCHAR *out, int cch)
{
    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, cch) <= 0) { out[0] = 0; return FALSE; }
    out[cch - 1] = 0;
    return TRUE;
}

// Line ends and tabs become spaces (a card shows one line).
static void one_line(char *s)
{
    for (; *s; ++s) if ((unsigned char)*s < 0x20 || *s == 0x7f) *s = ' ';
}

// text cut to `chars` characters, "…" added when cut; UTF-8 in, wide out (cch WCHARs)
static void shorten(const char *utf8, int chars, WCHAR *out, int cch)
{
    char cut[512], flat[1024];
    int more;
    snprintf(flat, sizeof(flat), "%s", utf8);
    one_line(flat);
    more = ho_fit(flat, (size_t)chars, sizeof(cut) - 1, cut, sizeof(cut));
    wide(cut, out, cch);
    if (more) {
        size_t n = wcslen(out);
        if ((int)n + 1 < cch) { out[n] = 0x2026; out[n + 1] = 0; }
    }
}

// ---------------------------------------------------------------------------
// The cards beside her, queued

static void card_balloon(const QCard *c)
{
    WCHAR text[200];
    if (c->sub[0]) _snwprintf(text, 200, L"%ls - %ls", c->title, c->sub);
    else lstrcpynW(text, c->title, 200);
    text[199] = 0;
    tray_balloon(c->when, text);
}

static void card_pump(void)
{
    DWORD now = GetTickCount();
    while (g_qn > 0) {
        QCard *c = &g_q[0];
        BOOL show = FALSE;
        if (!she_here() || (long)(now - c->since) >= HO_CARD_WAIT) {   // she is away or the slot never came free: a balloon instead
            card_balloon(c);
        } else if (secretary_note_shown() || secretary_bubble_open()) {
            break;
        } else {
            SecretaryCard sc;
            ZeroMemory(&sc, sizeof(sc));
            sc.kind = c->kind == SECRETARY_CARD_LINK ? SECRETARY_CARD_LINK : SECRETARY_CARD_TEXT;
            sc.life_ms = c->life;
            lstrcpynW(sc.when, c->when, 24);
            lstrcpynW(sc.title, c->title, 128);
            lstrcpynW(sc.sub, c->sub, 64);
            if (c->kind == SECRETARY_CARD_LINK) {
                lstrcpynW(sc.button, TX(T_HO_OPEN), 16);
                lstrcpynW(g_link, c->url, HO_URL_MAX + 8);
            }
            secretary_card_show(&sc);
            show = TRUE;
        }
        memmove(&g_q[0], &g_q[1], sizeof(QCard) * (size_t)(g_qn - 1));
        --g_qn;
        if (show) break;
    }
}

static void card_add(int kind, const WCHAR *when, const WCHAR *title, const WCHAR *sub, int life, const WCHAR *url)
{
    QCard *c;
    if (!g_inited) return;
    if (g_qn >= HO_Q) { memmove(&g_q[0], &g_q[1], sizeof(QCard) * (HO_Q - 1)); --g_qn; }
    c = &g_q[g_qn++];
    ZeroMemory(c, sizeof(*c));
    c->kind = kind;
    lstrcpynW(c->when, when ? when : L"", 24);
    lstrcpynW(c->title, title ? title : L"", 128);
    lstrcpynW(c->sub, sub ? sub : L"", 64);
    if (url) lstrcpynW(c->url, url, HO_URL_MAX + 8);
    c->life = life > 0 ? life : HO_NOTE_MS;
    c->since = GetTickCount();
    card_pump();
}

static void say(const WCHAR *when, const WCHAR *text) { card_add(SECRETARY_CARD_TEXT, when, text, L"", HO_NOTE_MS, NULL); }

void handoff_card_button(int kind)
{
    if (kind == SECRETARY_CARD_LINK && g_link[0]) ShellExecuteW(NULL, L"open", g_link, NULL, NULL, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------------------
// The phones of the account: whoami, in a worker

static void parse_phones(const char *v, PhoneList *l)
{
    const char *p = tailmon_jfind(v, "devices"), *nowp = tailmon_jfind(v, "now");
    long long now = nowp ? tailmon_jnum(nowp) : 0;
    p = ws(p);
    if (!p || *p != '[') return;
    for (p = ws(p + 1); p && *p == '{' && l->n < HO_PHONES;) {
        const char *e = tailmon_jskip(p), *bat;
        char kind[16];
        Phone *d = &l->p[l->n];
        if (!e) break;
        if (!is_true(tailmon_jfind(p, "me")) && jstring(p, "kind", kind, sizeof(kind)) && strcmp(kind, "pc") != 0 &&
            jstring(p, "device", d->id, sizeof(d->id)) && d->id[0]) {
            const char *seen = tailmon_jfind(p, "seen");
            if (!jstring(p, "name", d->name, sizeof(d->name))) d->name[0] = 0;
            d->online = is_true(tailmon_jfind(p, "online"));
            d->seen_ago = seen && now ? now - tailmon_jnum(seen) : -1;
            bat = tailmon_jfind(p, "bat");
            if (bat && *bat == '{' && tailmon_jfind(bat, "p")) {
                d->has_bat = TRUE;
                d->pct = (int)tailmon_jnum(tailmon_jfind(bat, "p"));
                d->chg = tailmon_jfind(bat, "c") && tailmon_jnum(tailmon_jfind(bat, "c")) != 0;
            }
            ++l->n;
        }
        p = ws(e);
    }
}

static BOOL wants_phones(void)
{
    return (g_cfg.module_find || g_cfg.module_battery || g_cfg.module_clip) && aimon_signed_in();
}

static DWORD WINAPI phones_worker(LPVOID param)
{
    (void)param;
    while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
        DWORD w = WaitForSingleObject(g_ev, HO_BEAT_MS);
        DWORD now = GetTickCount();
        PhoneList *l;
        char why[200], *v;
        if (InterlockedCompareExchange(&g_stop, 0, 0)) break;
        if (!wants_phones()) continue;
        if (w == WAIT_OBJECT_0 && g_run_at && now - (DWORD)g_run_at < HO_GAP_MS) {   // a burst of changes: one run
            DWORD gap = HO_GAP_MS - (now - (DWORD)g_run_at);    // in slices, so a quit is not held up to 5 s
            while (gap && !InterlockedCompareExchange(&g_stop, 0, 0)) { DWORD s = gap < 50 ? gap : 50; Sleep(s); gap -= s; }
        }
        if (InterlockedCompareExchange(&g_stop, 0, 0)) break;
        InterlockedExchange(&g_run_at, (LONG)(GetTickCount() | 1));
        v = tailmon_call("whoami", "", HO_SLOT, why, sizeof(why));
        if (!v) continue;
        l = (PhoneList *)calloc(1, sizeof(PhoneList));
        if (l) {
            parse_phones(v, l);
            if (!g_main_wnd || InterlockedCompareExchange(&g_stop, 0, 0) || !PostMessageW(g_main_wnd, WM_APP_HANDOFF, HO_OP_PHONES, (LPARAM)l)) free(l);
        }
        free(v);
    }
    return 0;
}

void handoff_phones_changed(void)
{
    if (g_ev && g_inited) SetEvent(g_ev);
}

static BOOL warned_has(const char *id)
{
    int i;
    for (i = 0; i < HO_PHONES; ++i) if (g_warned[i][0] && strcmp(g_warned[i], id) == 0) return TRUE;
    return FALSE;
}

static void warned_set(const char *id, BOOL on)
{
    int i, free_slot = -1;
    for (i = 0; i < HO_PHONES; ++i) {
        if (g_warned[i][0] && strcmp(g_warned[i], id) == 0) { if (!on) g_warned[i][0] = 0; return; }
        if (!g_warned[i][0] && free_slot < 0) free_slot = i;
    }
    if (on && free_slot >= 0) snprintf(g_warned[free_slot], sizeof(g_warned[0]), "%s", id);
}

static void on_phones(PhoneList *l)
{
    int i;
    g_nphone = l->n;
    memcpy(g_phone, l->p, sizeof(Phone) * (size_t)l->n);
    g_have_phones = TRUE;
    if (!g_cfg.module_battery) return;
    for (i = 0; i < g_nphone; ++i) {   // one card at 15 % or less unplugged, again only after it was charged
        const Phone *p = &g_phone[i];
        if (!p->has_bat) continue;
        if (p->chg || p->pct > HO_BAT_LOW + 5) { warned_set(p->id, FALSE); continue; }
        if (p->pct <= HO_BAT_LOW && !warned_has(p->id)) {
            WCHAR when[24], name[96];
            _snwprintf(when, 24, TX(T_HO_BAT_LOW), p->pct);
            when[23] = 0;
            wide(p->name, name, 96);
            card_add(SECRETARY_CARD_TEXT, when, name, TX(T_HO_BAT_SUB), 0, NULL);
            warned_set(p->id, TRUE);
        }
    }
}

static BOOL phone_ready(const Phone *p) { return p->online || (p->seen_ago >= 0 && p->seen_ago < HO_SEEN_MS); }

// The phones that may be asked: every phone for the clipboard, the online or recently seen ones to ring. The index of the one chosen
// (a menu beside her when several), or -1: none (the card says so) or the menu was dismissed.
static int pick_phone(BOOL ring)
{
    int idx[HO_PHONES], n = 0, i;
    HMENU menu;
    POINT at;
    UINT cmd;
    for (i = 0; i < g_nphone; ++i) if (!ring || phone_ready(&g_phone[i])) idx[n++] = i;
    if (n == 0) { say(TX(ring ? T_MOD_FIND : T_MOD_CLIP), TX(T_HO_NO_PHONE)); return -1; }
    if (n == 1) return idx[0];
    menu = CreatePopupMenu();
    if (!menu) return -1;
    for (i = 0; i < n; ++i) {
        WCHAR name[96], label[220];
        wide(g_phone[idx[i]].name, name, 96);
        _snwprintf(label, 220, L"%ls  %ls", TX(T_N_PHONE), name);
        label[219] = 0;
        AppendMenuW(menu, MF_STRING, (UINT)(100 + i), label);   // a "&" in a name is a mnemonic: rare, left
    }
    if (!secretary_pet_anchor(&at) && !GetCursorPos(&at)) at.x = at.y = 100;
    SetForegroundWindow(g_main_wnd);
    cmd = secretary_card_menu(menu, at, g_main_wnd);
    DestroyMenu(menu);
    return cmd >= 100 && cmd < (UINT)(100 + n) ? idx[cmd - 100] : -1;
}

// ---------------------------------------------------------------------------
// The clipboard

static BOOL open_clipboard(void)
{
    int tries;
    for (tries = 0; tries < 10; ++tries) {
        if (OpenClipboard(g_main_wnd)) return TRUE;
        Sleep(15);
    }
    return FALSE;
}

// The clipboard's text, malloc'd UTF-8 (NULL: none or empty).
static char *clip_get_text(void)
{
    HGLOBAL h;
    const WCHAR *w;
    char *out = NULL;
    int n;
    if (!open_clipboard()) return NULL;
    h = GetClipboardData(CF_UNICODETEXT);
    w = h ? (const WCHAR *)GlobalLock(h) : NULL;
    if (w) {
        n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
        if (n > 1 && n < 20 * 1024 * 1024) {
            out = (char *)malloc((size_t)n);
            if (out && WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL) <= 0) { free(out); out = NULL; }
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

static BOOL clip_set_text(const WCHAR *w)
{
    size_t bytes = (wcslen(w) + 1) * sizeof(WCHAR);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void *p;
    BOOL ok = FALSE;
    if (!h) return FALSE;
    p = GlobalLock(h);
    if (!p) { GlobalFree(h); return FALSE; }
    memcpy(p, w, bytes);
    GlobalUnlock(h);
    if (open_clipboard()) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, h)) ok = TRUE;
        CloseClipboard();
    }
    if (!ok) GlobalFree(h);
    return ok;
}

static BOOL clip_has_text(void) { return IsClipboardFormatAvailable(CF_UNICODETEXT); }
static BOOL clip_has_image(void) { return IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_DIB); }

static void temp_name(const WCHAR *prefix, const WCHAR *ext, WCHAR *out, int cch)
{
    WCHAR dir[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, dir);
    if (n == 0 || n >= MAX_PATH) lstrcpynW(dir, L".\\", MAX_PATH);
    _snwprintf(out, cch, L"%ls%ls%08lx%ls", dir, prefix, (unsigned long)GetTickCount(), ext);
    out[cch - 1] = 0;
}

// A text that does not go by the relay (too long, or full of escapes) goes to the phone as a file (parcel), named aimon-clip-*.txt.
static void send_text_parcel(const char *utf8)
{
    WCHAR path[MAX_PATH];
    HANDLE f;
    DWORD wrote = 0;
    size_t n = strlen(utf8);
    if (n > 40u * 1024 * 1024) { say(TX(T_MOD_CLIP), TX(T_PC_TOO_BIG)); return; }
    temp_name(L"aimon-clip-", L".txt", path, MAX_PATH);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (f == INVALID_HANDLE_VALUE) { say(TX(T_MOD_CLIP), TX(T_HO_SEND_FAIL)); return; }
    if (!WriteFile(f, utf8, (DWORD)n, &wrote, NULL) || wrote != (DWORD)n) {
        CloseHandle(f);
        DeleteFileW(path);
        say(TX(T_MOD_CLIP), TX(T_HO_SEND_FAIL));
        return;
    }
    CloseHandle(f);
    if (!parcel_send_path(path, TRUE)) DeleteFileW(path);
}

BOOL handoff_clip_ready(void)
{
    return g_inited && g_cfg.module_clip && aimon_signed_in();
}

// The 파일 보내기 menu item and clip_hotkey: the PC's clipboard text (else its image) to the phone. Only on this press.
void handoff_clip_send(void)
{
    char *text;
    if (!handoff_clip_ready()) return;
    if (clip_has_text() && (text = clip_get_text()) != NULL) {
        BOOL blank = TRUE;
        const char *p;
        int i;
        char fields[HO_MSG_MAX + 16];
        size_t len;
        for (p = text; *p; ++p) if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') { blank = FALSE; break; }
        if (blank) { free(text); say(TX(T_MOD_CLIP), TX(T_HO_EMPTY)); return; }
        i = pick_phone(FALSE);
        if (i < 0) { free(text); return; }
        snprintf(fields, sizeof(fields), "\"t\":\"clip\",\"x\":");
        len = strlen(fields);
        if (strlen(text) <= HO_CLIP_MAX && ho_json_put(fields, sizeof(fields), &len, text) && tailmon_relay_app(g_phone[i].id, fields)) {
            say(TX(T_MOD_CLIP), TX(T_HO_CLIP_SENT));
        } else {
            send_text_parcel(text);   // too long (or too many escapes) for the relay: a file
        }
        free(text);
        return;
    }
    if (open_clipboard()) {   // an image?
        BOOL img = clip_has_image();
        CloseClipboard();
        if (img) {
            WCHAR path[MAX_PATH];
            temp_name(L"aimon-clip-", L".png", path, MAX_PATH);
            if (snap_clipboard_png(path)) { if (!parcel_send_path(path, TRUE)) DeleteFileW(path); }
            else say(TX(T_MOD_CLIP), TX(T_HO_SEND_FAIL));
            return;
        }
    }
    say(TX(T_MOD_CLIP), TX(T_HO_EMPTY));
}

// A clipboard text arrived (from the relay or a parcel): into the clipboard, then a card. One single http(s) address opens (clip_link)
// or shows a card with 열기. `from` = the sender's name or "".
static void clip_arrived(const char *utf8, const char *from)
{
    WCHAR when[24], title[128], sub[64], name[96];
    const char *start;
    size_t n;
    if (!utf8[0]) return;
    {   // the whole text (a parcel's up to 1 MB) into the clipboard
        int cch = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
        WCHAR *all = cch > 1 ? (WCHAR *)malloc((size_t)cch * sizeof(WCHAR)) : NULL;
        if (!all || MultiByteToWideChar(CP_UTF8, 0, utf8, -1, all, cch) <= 0 || !clip_set_text(all)) {
            free(all);
            say(TX(T_MOD_CLIP), TX(T_HO_SEND_FAIL));
            return;
        }
        free(all);
    }
    sub[0] = 0;
    if (from && from[0] && wide(from, name, 96)) { _snwprintf(sub, 64, TX(T_PC_FROM), name); sub[63] = 0; }
    if (ho_is_url(utf8)) {
        n = ho_url_span(utf8, &start);
        {
            char url[HO_URL_MAX + 8];
            memcpy(url, start, n);
            url[n] = 0;
            if (n > HO_CLIP_MAX || !wide(url, g_link, HO_URL_MAX + 8)) g_link[0] = 0;
            shorten(url, 40, title, 128);
            if (g_cfg.clip_link && g_link[0]) {
                ShellExecuteW(NULL, L"open", g_link, NULL, NULL, SW_SHOWNORMAL);
                card_add(SECRETARY_CARD_TEXT, TX(T_HO_LINK_OPENED), title, sub, 0, NULL);
            } else {
                WCHAR big[HO_URL_MAX + 8];
                wide(url, big, HO_URL_MAX + 8);
                card_add(SECRETARY_CARD_LINK, TX(T_HO_CLIP_IN), title, sub, 20000, big);
            }
        }
        return;
    }
    lstrcpynW(when, TX(T_HO_CLIP_IN), 24);
    shorten(utf8, 40, title, 128);
    card_add(SECRETARY_CARD_TEXT, when, title, sub, 0, NULL);
}

static const char *phone_name(const char *id)
{
    int i;
    for (i = 0; i < g_nphone; ++i) if (strcmp(g_phone[i].id, id) == 0) return g_phone[i].name;
    return "";
}

// A file named aimon-clip-* from the phone (aimon_parcel.c, once it is saved): a text goes into the clipboard, a PNG as a bitmap. The
// file is deleted. FALSE: not ours (module off, another name, too big): the file card shows as for any file.
BOOL handoff_parcel_received(const WCHAR *path, const WCHAR *name)
{
    const WCHAR *dot;
    if (!g_inited || !g_cfg.module_clip || _wcsnicmp(name, L"aimon-clip-", 11) != 0) return FALSE;
    dot = wcsrchr(name, L'.');
    if (!dot) return FALSE;
    if (_wcsicmp(dot, L".txt") == 0) {
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD size, got = 0;
        char *buf;
        BOOL ok = FALSE;
        if (f == INVALID_HANDLE_VALUE) return FALSE;
        size = GetFileSize(f, NULL);
        if (size == 0 || size > HO_TEXT_BYTES || (buf = (char *)malloc((size_t)size + 1)) == NULL) { CloseHandle(f); return FALSE; }
        if (ReadFile(f, buf, size, &got, NULL) && got == size) {
            char *t = buf;
            buf[size] = 0;
            if (size >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) t += 3;
            clip_arrived(t, "");
            ok = TRUE;
        }
        CloseHandle(f);
        free(buf);
        if (ok) DeleteFileW(path);
        return ok;
    }
    if (_wcsicmp(dot, L".png") == 0 && snap_png_to_clipboard(path)) {
        say(TX(T_HO_CLIP_IN), TX(T_HO_IMAGE));
        DeleteFileW(path);
        return TRUE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Find my phone

BOOL handoff_find_ready(void)
{
    int i;
    if (!g_inited || !g_cfg.module_find || !aimon_signed_in()) return FALSE;
    if (g_find_on) return TRUE;   // the item stays to stop it
    for (i = 0; i < g_nphone; ++i) if (phone_ready(&g_phone[i])) return TRUE;
    return FALSE;
}

BOOL handoff_find_active(void) { return g_find_on; }

void handoff_find_toggle(void)
{
    char fields[64];
    int i;
    if (!g_inited || !g_cfg.module_find) return;
    if (g_find_on) {   // stop
        snprintf(fields, sizeof(fields), "\"t\":\"find\",\"on\":0");
        tailmon_relay_app(g_find_to, fields);
        g_find_on = FALSE;
        return;
    }
    i = pick_phone(TRUE);
    if (i < 0) return;
    snprintf(fields, sizeof(fields), "\"t\":\"find\",\"on\":1");
    if (!tailmon_relay_app(g_phone[i].id, fields)) { say(TX(T_MOD_FIND), TX(T_HO_SEND_FAIL)); return; }
    snprintf(g_find_to, sizeof(g_find_to), "%s", g_phone[i].id);
    g_find_on = TRUE;
    g_find_acked = FALSE;
    g_find_since = GetTickCount();
    say(TX(T_MOD_FIND), TX(T_HO_FINDING));
}

// ---------------------------------------------------------------------------
// Relay messages for this PC

BOOL handoff_is_type(const char *t)
{
    return strcmp(t, "clip") == 0 || strcmp(t, "notif") == 0 || strcmp(t, "find") == 0 || strcmp(t, "finding") == 0 ||
           strcmp(t, "found") == 0;
}

void handoff_relay_msg(const char *json)
{
    char t[16], by[48], text[560];
    if (!g_inited || !json || !jstring(json, "t", t, sizeof(t))) return;
    jstring(json, "by", by, sizeof(by));
    if (strcmp(t, "clip") == 0) {
        if (!g_cfg.module_clip || !jstring(json, "x", text, sizeof(text))) return;
        clip_arrived(text, phone_name(by));
    } else if (strcmp(t, "notif") == 0) {
        char app[160], head[320], body[640];
        WCHAR when[24], title[128], sub[64];
        if (!g_cfg.module_notif) return;
        if (!jstring(json, "a", app, sizeof(app))) app[0] = 0;
        if (!jstring(json, "h", head, sizeof(head))) head[0] = 0;
        if (!jstring(json, "x", body, sizeof(body))) body[0] = 0;
        if (!head[0] && !body[0]) return;
        shorten(app[0] ? app : TX8(T_HO_NOTIF), HO_APP_MAX - 1, when, 24);
        shorten(head[0] ? head : body, HO_TITLE_MAX, title, 128);
        shorten(head[0] ? body : "", 60, sub, 64);
        card_add(SECRETARY_CARD_TEXT, when, title, sub, HO_NOTE_MS, NULL);
    } else if (strcmp(t, "finding") == 0) {   // the phone rings (or stopped by itself)
        const char *o = tailmon_jfind(json, "on");
        if (!g_find_on) return;
        if (o && tailmon_jnum(o) == 0) { g_find_on = FALSE; return; }
        g_find_acked = TRUE;
    } else if (strcmp(t, "found") == 0) {     // someone stopped the alarm on the phone
        if (!g_find_on) return;
        g_find_on = FALSE;
        say(TX(T_MOD_FIND), TX(T_HO_FOUND));
    }
}

// ---------------------------------------------------------------------------
// Timer, messages, start and stop

void handoff_on_timer(void)
{
    DWORD now = GetTickCount();
    if (!g_inited) return;
    if (g_find_on) {
        if (!g_find_acked && now - g_find_since >= HO_FIND_ACK) { g_find_on = FALSE; say(TX(T_MOD_FIND), TX(T_HO_NO_ANSWER)); }
        else if (now - g_find_since >= HO_FIND_LIFE) g_find_on = FALSE;
    }
    if (g_qn > 0) card_pump();
    if (!g_have_phones && wants_phones() && now - g_try_at >= 20000) { g_try_at = now; handoff_phones_changed(); }
}

void handoff_on_msg(WPARAM op, LPARAM lp)
{
    void *p = (void *)lp;
    switch (op) {
    case HO_OP_PHONES:
        if (g_inited && p) on_phones((PhoneList *)p);
        break;
    case HO_OP_CLIP_KEY:
        handoff_clip_send();
        break;
    case HO_OP_SNAP_KEY:
        snap_hotkey();
        break;
    default:
        snap_on_msg(op, lp);
        return;   // the snap module frees what it posted
    }
    free(p);
}

void handoff_config_changed(void)
{
    if (!g_inited) return;
    if (!g_cfg.module_find && g_find_on) g_find_on = FALSE;
    if (!g_cfg.module_snap) snap_stop();
    if (wants_phones()) handoff_phones_changed();
    if (!g_cfg.module_clip && !g_cfg.module_notif && !g_cfg.module_battery) { g_qn = 0; }
}

// Temp files this program left (a clipboard text or a screenshot that was not sent) go after a day.
static void sweep_temp(void)
{
    static const WCHAR *const pat[] = {L"aimon-clip-*", L"aimon-snap-*"};
    WCHAR dir[MAX_PATH], mask[MAX_PATH + 32], file[MAX_PATH + 64];
    WIN32_FIND_DATAW fd;
    FILETIME now;
    ULONGLONG t;
    size_t i;
    DWORD n = GetTempPathW(MAX_PATH, dir);
    if (n == 0 || n >= MAX_PATH) return;
    GetSystemTimeAsFileTime(&now);
    t = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    for (i = 0; i < sizeof(pat) / sizeof(pat[0]); ++i) {
        HANDLE h;
        _snwprintf(mask, MAX_PATH + 32, L"%ls%ls", dir, pat[i]);
        mask[MAX_PATH + 31] = 0;
        h = FindFirstFileW(mask, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            ULONGLONG w = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && t > w && t - w > 864000000000ULL) {   // a day in 100 ns
                _snwprintf(file, MAX_PATH + 64, L"%ls%ls", dir, fd.cFileName);
                file[MAX_PATH + 63] = 0;
                DeleteFileW(file);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

void handoff_start(void)
{
    if (g_inited) return;
    InterlockedExchange(&g_stop, 0);
    InterlockedExchange(&g_run_at, 0);
    g_nphone = g_qn = 0;
    g_have_phones = FALSE;
    g_find_on = FALSE;
    g_link[0] = 0;
    ZeroMemory(g_warned, sizeof(g_warned));
    g_ev = CreateEventW(NULL, FALSE, TRUE, NULL);   // signalled: the first run at once
    g_inited = TRUE;
    if (g_ev) g_thread = CreateThread(NULL, 0, phones_worker, NULL, 0, NULL);
    sweep_temp();
}

void handoff_stop_begin(void)
{
    if (!g_inited) return;
    InterlockedExchange(&g_stop, 1);
    if (g_ev) SetEvent(g_ev);
}

int handoff_stop(DWORD until)
{
    HANDLE *threads[1] = { &g_thread };
    static const WCHAR *const names[1] = { L"phones" };
    int stuck;
    if (!g_inited) return 0;
    handoff_stop_begin();
    snap_stop();
    stuck = join_threads(threads, names, 1, until, L"handoff");
    if (!stuck && g_ev) { CloseHandle(g_ev); g_ev = NULL; }
    g_qn = 0;
    g_find_on = FALSE;
    g_inited = FALSE;
    return stuck;
}
