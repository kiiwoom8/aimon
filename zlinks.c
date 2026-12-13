// zlinks.c - the account's shortcut list beyond the 30 numbered slots, on this PC (docs/SERVER.md "Shortcuts").
//
// The 30 numbered slots (zsync.c) are the first 30 web shortcuts, as the old builds read them. The account's list
// (`links`) has no limit and holds more: this PC's own programs (kind `pc`: an exe or a link to one, never arguments),
// the phone's apps (`app`, never shown here) and the web shortcuts past slot 30. This module keeps the ones this PC can
// show - the programs and the web shortcuts, up to ZLINK_KEEP, in the shared order (pinned, folder, ord, id; `cand_order`) -
// and the bubble lists them among the numbered slots by that order (secretary.c; the web page and the phone have all of
// them, with search and folders). The links the slots stand for are kept too: they give a slot its place in the order
// (secretary.c matches a slot to its link by text), and a drag of any row moves its link (zlinks_move).
//
// A program is added here (a file picker, then its icon: SHGetFileInfo -> a PNG of at most 12 KB, `linkIcon`) and shows on
// every PC of the account and on the web page; the phone does not list it. A program another PC added asks once before it
// runs here (HKCU ZLINK_OK, by link id): a shortcut list is a place to put a program on a PC that never saw it.
// Every call runs on a worker thread, one at a time (g_net); the UI thread only reads the list and posts the changes.
// A change made here shows at once in the bubble (the row is changed in place) and is read back after the write.
// The list is read in full only when the account's change number moved (a `links` call for one item says so).
#include "common.h"
#include "aimon_text.h"

#include <objbase.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef SEE_MASK_NOASYNC
#define SEE_MASK_NOASYNC 0x00000100
#endif
#define ZLINK_OK_KEY L"Software\\vim mouse\\Secretary\\ProgramOK"
#define ZLINK_NAME_CONV 1024     // wide(): room for the longest name the server keeps before it is cut to the row's size
#define ZL_CAND_MAX 20000        // candidates read from a very long list; the best ZLINK_MAX of them are kept
#define ZL_ICON_B64 12000        // server: ICON_B64 12288

enum { OP_SYNC = 1, OP_ADD_PROGRAM, OP_ADD_WEB, OP_PIN, OP_DELETE, OP_RESTORE, OP_USED, OP_MOVE };
enum { MSG_NONE = 0, MSG_ADDED, MSG_ADD_FAIL, MSG_RUN_FAIL, MSG_DELETE_FAIL };

typedef struct { char *p; size_t len, cap; BOOL failed; } Buf;

typedef struct {
    char id[12];
    double ord;
    int pin, uses, frank;
    char fold[12];
    BOOL pc, foreign;
    char *label, *target;
} Cand;

typedef struct {
    int op, pin;
    LONG gen;                // g_gen when it was asked: an account switch since makes its list stale
    char id[12];
    char fold[12], after[12];   // a move: the link's folder and the link it goes just after ('' = first)
    WCHAR label[ZLINK_LABEL_MAX];
    WCHAR *target;           // malloc'd: the path or the address
    ZLink back;              // a delete: the row it took out (its target malloc'd), to put back if neither the delete nor the read after it gets through
    BOOL has_back;
} Job;

typedef struct {
    BOOL ok, have_list;
    int n, msg;
    char id[12];             // an add's link id (the row shown before the answer)
    ZLink back;              // a refused delete's row (target malloc'd), put back unless a list of the server came instead
    BOOL has_back;
    LONG gen;                // the job's: zlinks_on_done drops a list of another account
    long long seq;
    ZLink *list;
    WCHAR label[ZLINK_LABEL_MAX];
    char why[160];
} Result;

static ZLink *g_list;        // UI thread
static int g_n;
static CRITICAL_SECTION g_net;
static volatile LONG g_started;
static long long g_seq = -1; // under g_net: the change number of the list as last read
static LONG g_seq_gen;       // under g_net: the generation g_seq belongs to
static volatile LONG g_gen;  // bumped when the account switches (zlinks_reset)
static volatile LONG g_unproven;   // an add was answered yes but no list has shown its row: the next read ignores the change number (the server's is unchanged when the add was a duplicate)
static volatile LONG g_pull_busy;

// ---------------------------------------------------------------------------
// A small JSON reader / writer (zsync.c has the same, for its own documents)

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

static void buf_json(Buf *b, const char *s)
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
    p = jws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') {
        for (++p; *p && *p != '"'; ++p) if (*p == '\\' && p[1]) ++p;
        return *p == '"' ? p + 1 : NULL;
    }
    if (*p != '{' && *p != '[') {
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n' && *p != '\t') ++p;
        return p;
    }
    while (*p) {
        if (*p == '"') {
            for (++p; *p && *p != '"'; ++p) if (*p == '\\' && p[1]) ++p;
            if (!*p) break;
        } else if (*p == '{' || *p == '[') ++depth;
        else if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
        ++p;
    }
    return NULL;
}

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

static long long jnum(const char *p) { return p ? _strtoi64(p, NULL, 10) : 0; }

// ---------------------------------------------------------------------------
// Ids, base64, the icon

static ULONGLONG g_rnd_state;

static unsigned rnd32(void)
{
    LARGE_INTEGER t;
    ULONGLONG z;
    QueryPerformanceCounter(&t);
    g_rnd_state += 0x9E3779B97F4A7C15ULL + (ULONGLONG)t.QuadPart + GetTickCount() + GetCurrentThreadId();
    z = g_rnd_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return (unsigned)((z ^ (z >> 31)) >> 16);
}

static void new_id(char *out)   // "l" + 8 hex, as the server's link ids
{
    snprintf(out, 12, "l%08x", rnd32());
}

static void new_req(char *out)  // 24 hex: a request the server answers once even when sent again
{
    snprintf(out, 28, "%08x%08x%08x", rnd32(), rnd32(), rnd32());
}

static void base64(Buf *out, const BYTE *d, size_t n)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i;
    for (i = 0; i < n; i += 3) {
        unsigned v = (unsigned)d[i] << 16 | (i + 1 < n ? (unsigned)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        char c[4];
        c[0] = tab[v >> 18 & 63];
        c[1] = tab[v >> 12 & 63];
        c[2] = i + 1 < n ? tab[v >> 6 & 63] : '=';
        c[3] = i + 2 < n ? tab[v & 63] : '=';
        buf_add(out, c, 4);
    }
}

// The shell's icon of a program (an exe, a link, or an installed app's shell:AppsFolder id), as a base64 PNG for
// `linkIcon`; FALSE when there is none or it is over the server's size.
static BOOL icon_png(const WCHAR *target, Buf *out)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    SHFILEINFOW info;
    GpBitmap *src = NULL;
    GpImage *thumb = NULL;
    IStream *stream = NULL;
    BOOL ok = FALSE;
    LPITEMIDLIST pidl = NULL;

    ZeroMemory(&info, sizeof(info));
    if (_wcsnicmp(target, L"shell:", 6) == 0) {
        typedef HRESULT (WINAPI *ParseFn)(PCWSTR, void *, LPITEMIDLIST *, SFGAOF, SFGAOF *);
        ParseFn parse;
        FARPROC fn = GetProcAddress(GetModuleHandleW(L"shell32.dll"), "SHParseDisplayName");
        CopyMemory(&parse, &fn, sizeof(parse));
        if (!parse || FAILED(parse(target, NULL, &pidl, 0, NULL)) || !pidl) return FALSE;
        SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON);
        CoTaskMemFree(pidl);
    } else {
        SHGetFileInfoW(target, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON);
    }
    if (!info.hIcon) return FALSE;
    if (GdipCreateBitmapFromHICON(info.hIcon, &src) == Ok &&
        GdipGetImageThumbnail((GpImage *)src, 64, 64, &thumb, NULL, NULL) == Ok &&
        CreateStreamOnHGlobal(NULL, TRUE, &stream) == S_OK) {
        if (GdipSaveImageToStream(thumb, stream, &png, NULL) == Ok) {
            HGLOBAL mem = NULL;
            if (GetHGlobalFromStream(stream, &mem) == S_OK && mem) {
                STATSTG st;
                ZeroMemory(&st, sizeof(st));
                if (stream->lpVtbl->Stat(stream, &st, STATFLAG_NONAME) == S_OK && st.cbSize.QuadPart > 0 &&
                    st.cbSize.QuadPart < 12288) {
                    const BYTE *d = (const BYTE *)GlobalLock(mem);
                    if (d) {
                        base64(out, d, (size_t)st.cbSize.QuadPart);
                        GlobalUnlock(mem);
                        ok = !out->failed && out->len <= ZL_ICON_B64;
                    }
                }
            }
        }
    }
    if (stream) stream->lpVtbl->Release(stream);
    if (thumb) GdipDisposeImage(thumb);
    if (src) GdipDisposeImage((GpImage *)src);
    DestroyIcon(info.hIcon);
    return ok;
}

// ---------------------------------------------------------------------------
// The server

static char *call(Buf *body, char *why, int cch)
{
    char *resp;
    if (body->failed) { snprintf(why, (size_t)cch, "out of memory"); return NULL; }
    resp = aimon_post(body->p, why, cch);
    return resp;
}

// UTF-8 -> out (cch units, ends in 0). A longer text is cut (never between the halves of a surrogate pair), not dropped:
// converting straight into the short buffer fails for a name over cch - 1 units and left an empty, dead row.
static void wide(const char *s, WCHAR *out, int cch)
{
    WCHAR tmp[ZLINK_NAME_CONV];
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, tmp, ZLINK_NAME_CONV);
    if (n <= 0) { out[0] = 0; return; }
    if (n > cch) n = cch;                      // units kept, the 0 included
    if (n >= 2 && tmp[n - 2] >= 0xD800 && tmp[n - 2] <= 0xDBFF) --n;   // a high surrogate would end the text alone
    if (n < 1) n = 1;
    memcpy(out, tmp, (size_t)(n - 1) * sizeof(WCHAR));
    out[n - 1] = 0;
}

// The one order of the account's shortcuts, the same on the server, the web page, the phone and here (docs/SERVER.md
// "Shortcuts"): pinned first, then the folder's place in the tree, then `ord`, then the id (plain byte order).
static int cand_order(const void *pa, const void *pb)
{
    const Cand *a = (const Cand *)pa, *b = (const Cand *)pb;
    if (a->pin != b->pin) return b->pin - a->pin;
    if (a->frank != b->frank) return a->frank < b->frank ? -1 : 1;
    if (a->ord != b->ord) return a->ord < b->ord ? -1 : 1;
    return strcmp(a->id, b->id);
}

// The folders' places in the tree's pre-order, siblings in the order of the `folders` array (never by name, so no device's
// locale changes it): `folders` is the view's array of {id, name, p}. Fills rank[i] (1-based) for ids[i]; 0 = no folder.
#define ZL_FOLDER_MAX 300   // the server's LINKS_.FOLDERS
typedef struct { char id[12], parent[12]; int rank; } FolderRank;
static BOOL folder_known(const FolderRank *f, int n, const char *id)
{
    int i;
    for (i = 0; i < n; ++i) if (strcmp(f[i].id, id) == 0) return TRUE;
    return FALSE;
}

// At the top (parent ""), a folder whose parent is not in the array counts as top-level, in array order with the others.
static int folder_walk(FolderRank *f, int n, const char *parent, int next, int depth)
{
    int i;
    if (depth > 64) return next;
    for (i = 0; i < n; ++i)
        if (!f[i].rank && (strcmp(f[i].parent, parent) == 0 || (!parent[0] && !folder_known(f, n, f[i].parent)))) {
            f[i].rank = next++;
            next = folder_walk(f, n, f[i].id, next, depth + 1);
        }
    return next;
}

static int read_folders(const char *folders, FolderRank *out)
{
    const char *p;
    int n = 0;
    if (!folders || *folders != '[') return 0;
    for (p = jws(folders + 1); p && *p == '{' && n < ZL_FOLDER_MAX;) {
        const char *id = jfind(p, "id"), *par = jfind(p, "p");
        Buf a = {0}, b = {0};
        if (id && jstr(id, &a) && a.len > 0 && a.len < 12) {
            ZeroMemory(&out[n], sizeof(out[n]));
            snprintf(out[n].id, sizeof(out[n].id), "%s", a.p);
            if (par && *par == '"' && jstr(par, &b) && b.len < 12) snprintf(out[n].parent, sizeof(out[n].parent), "%s", b.p);
            ++n;
        }
        free(a.p); free(b.p);
        p = jws(jskip(p));
        if (p && *p == ',') p = jws(p + 1);
        else break;
    }
    {
        int next = folder_walk(out, n, "", 1, 0), i;
        for (i = 0; i < n; ++i)   // only a loop is left: its first folder in array order is top-level
            if (!out[i].rank) {
                out[i].rank = next++;
                next = folder_walk(out, n, out[i].id, next, 1);
            }
    }
    return n;
}

static void cands_free(Cand *c, int n)
{
    int i;
    for (i = 0; i < n; ++i) { free(c[i].label); free(c[i].target); }
    free(c);
}

// The whole list, in pages (the server bounds a page by bytes); the ones this PC lists, best first. Starts again when
// the change number moves between two pages. FALSE with why set on a failed call.
static BOOL read_all_in(const char *key, const char *device, Cand **out, int *count, long long *seq, char *why, int cch, FolderRank *folders)
{
    Cand *c = NULL;
    int n = 0, tries;
    for (tries = 0; tries < 3; ++tries) {
        char after[16] = "";
        int page, folder_n = 0;
        long long first = -1;
        BOOL again = FALSE;
        cands_free(c, n);
        c = NULL;
        n = 0;
        for (page = 0; page < 400; ++page) {
            Buf body = {0}, s = {0};
            char *resp;
            const char *v, *items, *uses, *p, *next;
            long long cur;
            buf_str(&body, "{\"fn\":\"links\",\"args\":[0,0,");
            buf_json(&body, after);
            buf_str(&body, ",1500],\"t\":");
            buf_json(&body, key);
            buf_str(&body, "}");
            resp = call(&body, why, cch);
            free(body.p);
            if (!resp) { cands_free(c, n); free(s.p); return FALSE; }
            if (!aimon_ok(resp, why, cch) || !(v = jfind(resp, "v"))) {
                if (!why[0]) snprintf(why, (size_t)cch, "bad answer");
                free(resp); free(s.p); cands_free(c, n);
                return FALSE;
            }
            cur = jnum(jfind(v, "seq"));
            if (first < 0) first = cur;
            else if (cur != first) { free(resp); free(s.p); again = TRUE; break; }
            if (page == 0) folder_n = read_folders(jfind(v, "folders"), folders);
            uses = jfind(v, "uses");
            items = jfind(v, "items");
            for (p = items && *items == '[' ? jws(items + 1) : NULL; p && *p == '{';) {
                const char *kind = jfind(p, "kind"), *id = jfind(p, "id"), *pin = jfind(p, "pin");
                Buf id_b = {0}, kind_b = {0}, label_b = {0}, target_b = {0}, by_b = {0};
                BOOL pc, take = FALSE;
                if (kind && jstr(kind, &kind_b) && id && jstr(id, &id_b) && id_b.len > 0 && id_b.len < 12) {
                    pc = strcmp(kind_b.p, "pc") == 0;
                    take = pc || strcmp(kind_b.p, "web") == 0;   // the numbered slots' own links too: the bubble ranks them by it
                }
                if (take && n < ZL_CAND_MAX) {
                    const char *t = jfind(p, "target"), *l = jfind(p, "label"), *o = jfind(p, "ord"), *by = jfind(p, "by"), *u,
                               *fo = jfind(p, "fold");
                    if (t && jstr(t, &target_b) && target_b.len > 0) {
                        Cand *grown = (Cand *)realloc(c, (size_t)(n + 1) * sizeof(Cand));
                        if (grown) {
                            Cand *e;
                            c = grown;
                            e = &c[n];
                            ZeroMemory(e, sizeof(*e));
                            snprintf(e->id, sizeof(e->id), "%s", id_b.p);
                            e->pc = pc;
                            e->ord = o ? strtod(o, NULL) : 0;
                            e->pin = pin && *pin != '0' ? 1 : 0;
                            if (fo && *fo == '"') {
                                Buf fb = {0};
                                if (jstr(fo, &fb) && fb.len < sizeof(e->fold)) snprintf(e->fold, sizeof(e->fold), "%s", fb.p);
                                free(fb.p);
                            }
                            if (uses && (u = jfind(uses, id_b.p)) != NULL && *u == '[') e->uses = (int)jnum(u + 1);
                            if (l) jstr(l, &label_b);
                            if (by) jstr(by, &by_b);
                            e->foreign = pc && by_b.p && by_b.p[0] && strcmp(by_b.p, device) != 0;
                            e->label = _strdup(label_b.p && label_b.p[0] ? label_b.p : target_b.p);
                            e->target = _strdup(target_b.p);
                            if (e->label && e->target) ++n;
                            else { free(e->label); free(e->target); }
                        }
                    }
                }
                free(id_b.p); free(kind_b.p); free(label_b.p); free(target_b.p); free(by_b.p);
                p = jws(jskip(p));
                if (p && *p == ',') p = jws(p + 1);
                else break;
            }
            next = jfind(v, "next");
            after[0] = 0;
            if (next && *next == '"' && jstr(next, &s) && s.len > 0 && s.len < sizeof(after)) snprintf(after, sizeof(after), "%s", s.p);
            free(s.p);
            free(resp);
            if (!after[0]) break;
        }
        if (!again) {
            int i, j;
            for (i = 0; i < n; ++i)
                for (j = 0; c[i].fold[0] && j < folder_n; ++j)
                    if (strcmp(folders[j].id, c[i].fold) == 0) { c[i].frank = folders[j].rank; break; }
            qsort(c, (size_t)n, sizeof(Cand), cand_order);
            *out = c;
            *count = n;
            *seq = first;
            return TRUE;
        }
    }
    cands_free(c, n);
    snprintf(why, (size_t)cch, "the list kept changing");
    return FALSE;
}

static BOOL read_all(const char *key, const char *device, Cand **out, int *count, long long *seq, char *why, int cch)
{
    FolderRank *folders = (FolderRank *)calloc(ZL_FOLDER_MAX, sizeof(FolderRank));   // 7 KB: not on the stack
    BOOL ok;
    if (!folders) { snprintf(why, (size_t)cch, "out of memory"); return FALSE; }
    ok = read_all_in(key, device, out, count, seq, why, cch, folders);
    free(folders);
    return ok;
}

// The list as it is on the server now, posted to the UI thread.
static void post_result(Result *r)
{
    if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_ZSYNC_DONE, ZLINKS_DONE_WPARAM, (LPARAM)r)) {
        int i;
        for (i = 0; i < r->n; ++i) free(r->list[i].target);
        free(r->list);
        free(r);
    }
}

// another account's change number says nothing about this one's: a new generation reads the whole list
static void seq_for(LONG gen)
{
    if (g_seq_gen != gen) { g_seq = -1; g_seq_gen = gen; }
}

static void pull(const char *key, const char *device, Result *r, BOOL force, LONG gen)
{
    Cand *c = NULL;
    int n = 0, total, i;
    long long seq = 0;
    seq_for(gen);
    if (!force && g_seq >= 0) {   // one item and the change number: unchanged -> nothing to read
        Buf body = {0};
        char *resp, why[160] = "";
        const char *v;
        buf_str(&body, "{\"fn\":\"links\",\"args\":[");
        { char num[32]; snprintf(num, sizeof(num), "%.0f", (double)g_seq); buf_str(&body, num); }
        buf_str(&body, ",0,\"\",1],\"t\":");
        buf_json(&body, key);
        buf_str(&body, "}");
        resp = call(&body, why, sizeof(why));
        free(body.p);
        if (resp && aimon_ok(resp, why, sizeof(why)) && (v = jfind(resp, "v")) != NULL) {
            const char *items = jfind(v, "items");
            BOOL same = jnum(jfind(v, "seq")) == g_seq && items && *jws(items + 1) == ']';
            free(resp);
            if (same) { r->ok = TRUE; r->have_list = FALSE; r->seq = g_seq; return; }
        } else {
            free(resp);
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "no answer");
            return;
        }
    }
    if (!read_all(key, device, &c, &n, &seq, r->why, sizeof(r->why))) return;
    total = n;                    // every candidate is freed, the rows are only the first ZLINK_MAX
    if (n > ZLINK_KEEP) n = ZLINK_KEEP;
    r->list = (ZLink *)calloc((size_t)(n ? n : 1), sizeof(ZLink));
    if (!r->list) { snprintf(r->why, sizeof(r->why), "out of memory"); cands_free(c, total); return; }
    for (i = 0; i < n; ++i) {
        ZLink *z = &r->list[i];
        int len = MultiByteToWideChar(CP_UTF8, 0, c[i].target, -1, NULL, 0);
        snprintf(z->id, sizeof(z->id), "%s", c[i].id);
        wide(c[i].label, z->label, ZLINK_LABEL_MAX);
        z->target = len > 0 ? (WCHAR *)calloc((size_t)len + 1, sizeof(WCHAR)) : NULL;
        if (z->target) MultiByteToWideChar(CP_UTF8, 0, c[i].target, -1, z->target, len + 1);
        z->pin = c[i].pin;
        z->uses = c[i].uses;
        snprintf(z->fold, sizeof(z->fold), "%s", c[i].fold);
        z->frank = c[i].frank;
        z->ord = c[i].ord;
        z->pc = c[i].pc;
        z->foreign = c[i].foreign;
        if (!z->target || !z->label[0]) { free(z->target); z->target = NULL; }
    }
    r->n = n;
    r->ok = r->have_list = TRUE;
    r->seq = seq;
    g_seq = seq;
    cands_free(c, total);
}

// A change: the call, FALSE when the server said no.
static BOOL change(const char *key, const char *fn, const char *args_json, char *why, int cch)
{
    Buf body = {0};
    char *resp;
    BOOL ok;
    buf_str(&body, "{\"fn\":\"");
    buf_str(&body, fn);
    buf_str(&body, "\",\"args\":");
    buf_str(&body, args_json);
    buf_str(&body, ",\"t\":");
    buf_json(&body, key);
    buf_str(&body, "}");
    resp = call(&body, why, cch);
    free(body.p);
    if (!resp) return FALSE;
    ok = aimon_ok(resp, why, cch);
    free(resp);
    return ok;
}

static void utf8(const WCHAR *w, char *out, int cch)
{
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cch, NULL, NULL) <= 0) out[0] = 0;
    out[cch - 1] = 0;
}

static BOOL add_one(const char *key, const char *id, const char *label, const char *kind, const char *target,
                    const WCHAR *icon_of, char *why, int cch)
{
    Buf args = {0}, png = {0};
    char req[28];
    BOOL ok;
    new_req(req);
    buf_str(&args, "[");
    buf_json(&args, req);
    buf_str(&args, ",[{\"id\":");
    buf_json(&args, id);
    buf_str(&args, ",\"label\":");
    buf_json(&args, label);
    buf_str(&args, ",\"kind\":");
    buf_json(&args, kind);
    buf_str(&args, ",\"target\":");
    buf_json(&args, target);
    buf_str(&args, "}]]");
    ok = !args.failed && change(key, "linkAdd", args.p, why, cch);
    free(args.p);
    if (ok && icon_of && icon_png(icon_of, &png)) {   // the icon is a nicety: a refused one leaves the letter avatar
        Buf ia = {0};
        char why2[160] = "";
        new_req(req);
        buf_str(&ia, "[");
        buf_json(&ia, req);
        buf_str(&ia, ",");
        buf_json(&ia, id);
        buf_str(&ia, ",");
        buf_json(&ia, png.p);
        buf_str(&ia, "]");
        if (!ia.failed) change(key, "linkIcon", ia.p, why2, sizeof(why2));
        free(ia.p);
    }
    free(png.p);
    return ok;
}

static DWORD WINAPI worker(LPVOID param)
{
    Job *j = (Job *)param;
    AimonId id;
    Result *r = (Result *)calloc(1, sizeof(Result));
    char key[96 + 4], target8[SECRETARY_TARGET_MAX * 3 + 4], label8[ZLINK_LABEL_MAX * 3 + 4], idj[12], args[160], why[160] = "";
    BOOL changed = FALSE;

    if (!r) { free(j->target); free(j->back.target); free(j); return 0; }
    if (j->op == OP_ADD_WEB) snprintf(r->id, sizeof(r->id), "%s", j->id);
    if (!aimon_identity(&id) || !id.email[0]) {
        snprintf(r->why, sizeof(r->why), "not signed in");
        if (j->op == OP_ADD_PROGRAM || j->op == OP_ADD_WEB) r->msg = MSG_ADD_FAIL;
        goto done;
    }
    snprintf(key, sizeof(key), "%s", id.key);
    EnterCriticalSection(&g_net);
    switch (j->op) {
    case OP_ADD_PROGRAM:
    case OP_ADD_WEB:
        utf8(j->target ? j->target : L"", target8, (int)sizeof(target8));
        utf8(j->label, label8, (int)sizeof(label8));
        if (j->id[0]) snprintf(idj, sizeof(idj), "%s", j->id); else new_id(idj);   // the row shown at once has its id already
        snprintf(r->id, sizeof(r->id), "%s", idj);
        if (!target8[0] || !add_one(key, idj, label8, j->op == OP_ADD_PROGRAM ? "pc" : "web", target8,
                                    j->op == OP_ADD_PROGRAM ? j->target : NULL, why, sizeof(why))) {
            r->msg = MSG_ADD_FAIL;
            snprintf(r->why, sizeof(r->why), "%s", why[0] ? why : "not added");
        } else {
            r->msg = MSG_ADDED;
            wcsncpy(r->label, j->label, ZLINK_LABEL_MAX - 1);
            changed = TRUE;
        }
        break;
    case OP_PIN:
        snprintf(args, sizeof(args), "[\"%08x%08x%08x\",\"%s\",{\"pin\":%d}]", rnd32(), rnd32(), rnd32(), j->id, j->pin ? 1 : 0);
        changed = change(key, "linkSet", args, why, sizeof(why));
        break;
    case OP_DELETE:
        snprintf(args, sizeof(args), "[\"%08x%08x%08x\",[\"%s\"],false]", rnd32(), rnd32(), rnd32(), j->id);
        if (!(changed = change(key, "linkDel", args, why, sizeof(why)))) r->msg = MSG_DELETE_FAIL;
        break;
    case OP_RESTORE:
        snprintf(args, sizeof(args), "[\"%08x%08x%08x\",\"%s\",{\"del\":0}]", rnd32(), rnd32(), rnd32(), j->id);
        changed = change(key, "linkSet", args, why, sizeof(why));
        break;
    case OP_USED:
        snprintf(args, sizeof(args), "[\"%s\"]", j->id);
        change(key, "linkUsed", args, why, sizeof(why));
        break;
    case OP_MOVE:   // linkMove(req, ids, fold, after): the list is read again either way, so a refused move puts the row back
        snprintf(args, sizeof(args), "[\"%08x%08x%08x\",[\"%s\"],\"%s\",\"%s\"]", rnd32(), rnd32(), rnd32(), j->id, j->fold, j->after);
        change(key, "linkMove", args, why, sizeof(why));
        changed = TRUE;
        break;
    default:
        break;
    }
    r->gen = j->gen;
    if (r->msg == MSG_DELETE_FAIL) changed = TRUE;   // read the list whatever its change number says: the row must not stay out
    if (j->op != OP_USED) pull(key, id.device, r, changed || g_unproven, j->gen);
    if (why[0] && !r->why[0]) snprintf(r->why, sizeof(r->why), "%s", why);
    LeaveCriticalSection(&g_net);
done:
    ZeroMemory(key, sizeof(key));
    if (j->op == OP_USED) free(r);   // a click's count: nobody waits for it
    else {
        if (j->has_back && r->msg == MSG_DELETE_FAIL) {   // a refused delete: the answer carries the row
            r->back = j->back;
            r->has_back = TRUE;
            j->back.target = NULL;
        }
        post_result(r);
    }
    if (j->op == OP_SYNC) InterlockedExchange(&g_pull_busy, 0);
    free(j->target);
    free(j->back.target);
    free(j);
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread

static BOOL spawn_back(int op, const char *id, const WCHAR *label, const WCHAR *target, int pin, const ZLink *back)
{
    Job *j = (Job *)calloc(1, sizeof(Job));
    HANDLE th;
    if (!j) return FALSE;
    if (back) {
        j->back = *back;
        j->back.target = _wcsdup(back->target ? back->target : L"");
        j->has_back = j->back.target != NULL;
    }
    j->op = op;
    j->pin = pin;
    j->gen = g_gen;
    if (id) snprintf(j->id, sizeof(j->id), "%s", id);
    if (label) wcsncpy(j->label, label, ZLINK_LABEL_MAX - 1);
    if (target) j->target = _wcsdup(target);
    th = CreateThread(NULL, 0, worker, j, 0, NULL);
    if (!th) { free(j->target); free(j->back.target); free(j); return FALSE; }
    CloseHandle(th);
    return TRUE;
}

static BOOL spawn(int op, const char *id, const WCHAR *label, const WCHAR *target, int pin)
{
    return spawn_back(op, id, label, target, pin, NULL);
}

void zlinks_start(void)
{
    if (InterlockedExchange(&g_started, 1)) return;
    InitializeCriticalSection(&g_net);
}

void zlinks_sync(void)
{
    if (!g_started || !aimon_signed_in()) return;
    if (InterlockedCompareExchange(&g_pull_busy, 1, 0) != 0) return;
    if (!spawn(OP_SYNC, NULL, NULL, NULL, 0)) InterlockedExchange(&g_pull_busy, 0);
}

static void free_list(ZLink *list, int n)
{
    int i;
    for (i = 0; i < n; ++i) free(list[i].target);
    free(list);
}

static int find_id(const ZLink *list, int n, const char *id)
{
    int i;
    for (i = 0; i < n; ++i) if (!strcmp(list[i].id, id)) return i;
    return -1;
}

// A list read while an add was still on its way lacks that row: the rows shown before their answer stay on the new list
// (an add's own answer settles its row first, so only the adds still in flight are carried).
static void carry_pending(Result *r)
{
    ZLink *grown;
    int i, k = 0, extra = 0;
    for (i = 0; i < g_n; ++i) if (g_list[i].pending == 1 && find_id(r->list, r->n, g_list[i].id) < 0) ++extra;
    if (!extra) return;
    grown = (ZLink *)realloc(r->list, (size_t)(r->n + extra) * sizeof(ZLink));
    if (!grown) return;               // the row comes back with the next read
    r->list = grown;
    for (i = 0; i < g_n; ++i) {
        if (g_list[i].pending != 1 || find_id(r->list, r->n, g_list[i].id) >= 0) continue;
        r->list[r->n + k] = g_list[i];
        r->list[r->n + k].target = _wcsdup(g_list[i].target ? g_list[i].target : L"");
        ++k;
    }
    r->n += k;
}

// An add's answer: the row it showed is the server's now, or goes (the balloon says why).
// The server may have taken the add for a link it already had (same address: it keeps that link's id), so only a list that
// shows the id proves the row; with no list yet it stays shown but unproven (2), and a read is asked for.
static void settle_add(const Result *r, BOOL got_list)
{
    int i;
    if (!r->id[0] || r->gen != g_gen) return;
    i = find_id(g_list, g_n, r->id);
    if (i < 0) return;
    if (r->msg == MSG_ADDED) {
        g_list[i].pending = got_list ? 0 : 2;   // a list that follows replaces the rows: this one stays only if it is in it
        if (!got_list) { InterlockedExchange(&g_unproven, 1); zlinks_sync(); }
        return;
    }
    free(g_list[i].target);
    memmove(&g_list[i], &g_list[i + 1], (size_t)(g_n - i - 1) * sizeof(ZLink));
    --g_n;
    secretary_config_changed();
}

void zlinks_on_done(LPARAM lp)
{
    Result *r = (Result *)lp;
    if (!r) return;
    if (r->msg == MSG_ADDED || r->msg == MSG_ADD_FAIL) settle_add(r, r->have_list && r->list && r->gen == g_gen);
    if (r->have_list && r->list && r->gen != g_gen) {
        // asked before an account switch: its rows are the other account's (freed below)
    } else if (r->have_list && r->list) {
        carry_pending(r);
        InterlockedExchange(&g_unproven, 0);   // every row now stands on the server's list
        free_list(g_list, g_n);
        g_list = r->list;
        g_n = r->n;
        r->list = NULL;
        r->n = 0;                     // the final free_list below must not walk a list it no longer owns
        secretary_config_changed();   // an open bubble lists the new rows
        r->has_back = FALSE;          // the server's own list says whether the row is there
    } else if (!r->ok && r->why[0]) {
        app_log(L"zlinks: %hs", r->why);
    }
    if (r->has_back && r->back.target && r->gen == g_gen && find_id(g_list, g_n, r->back.id) < 0) {
        // a refused delete and no list after it: the row it took out comes back
        ZLink *grown = (ZLink *)realloc(g_list, (size_t)(g_n + 1) * sizeof(ZLink));
        if (grown) {
            g_list = grown;
            g_list[g_n] = r->back;
            r->back.target = NULL;   // the list owns it now
            ++g_n;
            secretary_config_changed();
        }
    }
    if (r->msg == MSG_ADDED) {
        WCHAR text[200];
        _snwprintf(text, 200, TX(T_ZL_ADDED), r->label);
        text[199] = 0;
        tray_balloon(TX(T_SEC_TITLE), text);
    } else if (r->msg == MSG_ADD_FAIL) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_ZL_ADD_FAIL));
    } else if (r->msg == MSG_RUN_FAIL) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_ZL_RUN_FAIL));
    } else if (r->msg == MSG_DELETE_FAIL) {
        tray_balloon(TX(T_SEC_TITLE), TX(T_ZL_DEL_FAIL));
    }
    free_list(r->list, r->n);
    free(r->back.target);
    free(r);
}

// The account switched (aimon_identity_changed): the list on show is the other account's, and so is the change number.
// The next pull reads the whole list again; an answer to a call made before this is dropped (Result.gen).
void zlinks_reset(void)
{
    if (!g_started) return;
    InterlockedIncrement(&g_gen);
    InterlockedExchange(&g_unproven, 0);
    free_list(g_list, g_n);
    g_list = NULL;
    g_n = 0;
    secretary_config_changed();
}

int zlinks_count(void) { return g_n; }

// tools/bubble_preview.c: a fixed list to draw (the strings are copied)
void zlinks_set_for_test(const ZLink *list, int n)
{
    int i;
    free_list(g_list, g_n);
    g_list = n > 0 ? (ZLink *)calloc((size_t)n, sizeof(ZLink)) : NULL;
    g_n = g_list ? n : 0;
    for (i = 0; i < g_n; ++i) {
        g_list[i] = list[i];
        g_list[i].target = _wcsdup(list[i].target);
    }
}

const ZLink *zlinks_at(int i) { return i >= 0 && i < g_n ? &g_list[i] : NULL; }

void zlinks_used(int i)
{
    if (i < 0 || i >= g_n || g_list[i].pending) return;
    ++g_list[i].uses;
    spawn(OP_USED, g_list[i].id, NULL, NULL, 0);
}

void zlinks_pin(int i, BOOL pin)
{
    if (i < 0 || i >= g_n || g_list[i].pending) return;
    g_list[i].pin = pin ? 1 : 0;   // the row moves now; the server's order is read back
    spawn(OP_PIN, g_list[i].id, NULL, NULL, pin);
}

BOOL zlinks_delete(int i, char *id, int cch)
{
    if (i < 0 || i >= g_n || g_list[i].pending) return FALSE;   // a row still on its way to the server can't be deleted yet
    snprintf(id, (size_t)cch, "%s", g_list[i].id);
    if (!spawn_back(OP_DELETE, g_list[i].id, NULL, NULL, 0, &g_list[i])) return FALSE;
    free(g_list[i].target);
    memmove(&g_list[i], &g_list[i + 1], (size_t)(g_n - i - 1) * sizeof(ZLink));
    --g_n;
    return TRUE;
}

// A row dragged (secretary.c move_row): just after link `after_id` in its folder ('' = first). The row takes `ord` here now,
// so the list shows it at once; the server's answer is read back.
BOOL zlinks_move(int i, const char *after_id, double ord)
{
    Job *j;
    HANDLE th;
    if (i < 0 || i >= g_n || !after_id || g_list[i].pending) return FALSE;
    if (!g_started) { g_list[i].ord = ord; return TRUE; }   // tools/bubble_preview.c: no account to tell
    j = (Job *)calloc(1, sizeof(Job));
    if (!j) return FALSE;
    j->op = OP_MOVE;
    j->gen = g_gen;
    snprintf(j->id, sizeof(j->id), "%s", g_list[i].id);
    snprintf(j->fold, sizeof(j->fold), "%s", g_list[i].fold);
    snprintf(j->after, sizeof(j->after), "%s", after_id);
    th = CreateThread(NULL, 0, worker, j, 0, NULL);
    if (!th) { free(j); return FALSE; }
    CloseHandle(th);
    g_list[i].ord = ord;
    return TRUE;
}

void zlinks_restore(const char *id) { spawn(OP_RESTORE, id, NULL, NULL, 0); }

// The row shows at once, under the id the server will keep (a lost answer retried under it can't add it twice); the
// answer settles it (settle_add) or takes it back. Until then it can't be pinned, dragged, counted or deleted.
void zlinks_add_web(const WCHAR *label, const WCHAR *url)
{
    char id[12];
    ZLink *grown;
    ZLink *z;
    double top = 0;
    int i;
    if (!label || !url || !url[0]) { spawn(OP_ADD_WEB, NULL, label, url, 0); return; }
    new_id(id);
    if (g_started && (grown = (ZLink *)realloc(g_list, (size_t)(g_n + 1) * sizeof(ZLink))) != NULL) {
        g_list = grown;
        for (i = 0; i < g_n; ++i) if (g_list[i].ord > top) top = g_list[i].ord;
        z = &g_list[g_n];
        ZeroMemory(z, sizeof(*z));
        snprintf(z->id, sizeof(z->id), "%s", id);
        wcsncpy(z->label, label, ZLINK_LABEL_MAX - 1);
        z->target = _wcsdup(url);
        z->ord = top + 1;
        z->pending = 1;
        if (z->target) {
            ++g_n;
            secretary_config_changed();
        } else {
            memset(z, 0, sizeof(*z));
        }
    }
    if (!spawn(OP_ADD_WEB, id, label, url, 0)) {
        i = find_id(g_list, g_n, id);
        if (i >= 0) {
            free(g_list[i].target);
            memmove(&g_list[i], &g_list[i + 1], (size_t)(g_n - i - 1) * sizeof(ZLink));
            --g_n;
            secretary_config_changed();
        }
    }
}

// ---- running a program

typedef struct { char id[12]; WCHAR label[ZLINK_LABEL_MAX]; WCHAR *target; BOOL foreign; } RunJob;

static BOOL program_target_ok(const WCHAR *t)   // as the server takes it: a drive path or an installed app's shell id, never arguments
{
    if (!t) return FALSE;
    if (_wcsnicmp(t, L"shell:AppsFolder\\", 17) == 0) return wcslen(t) > 17;
    return ((t[0] >= L'A' && t[0] <= L'Z') || (t[0] >= L'a' && t[0] <= L'z')) && t[1] == L':' && t[2] == L'\\' && t[3] != 0;
}

static BOOL approved(const char *id)
{
    HKEY k;
    DWORD v = 0, n = sizeof(v), type = 0;
    BOOL yes = FALSE;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, ZLINK_OK_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        yes = RegQueryValueExA(k, id, NULL, &type, (BYTE *)&v, &n) == ERROR_SUCCESS && type == REG_DWORD && v == 1;
        RegCloseKey(k);
    }
    return yes;
}

static void approve(const char *id)
{
    HKEY k;
    DWORD one = 1;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, ZLINK_OK_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExA(k, id, 0, REG_DWORD, (const BYTE *)&one, sizeof(one));
        RegCloseKey(k);
    }
}

static void post_message_only(int msg)
{
    Result *r = (Result *)calloc(1, sizeof(Result));
    if (!r) return;
    r->ok = TRUE;
    r->msg = msg;
    post_result(r);
}

static DWORD WINAPI run_thread(LPVOID param)
{
    RunJob *j = (RunJob *)param;
    BOOL go = program_target_ok(j->target), asked_no = FALSE;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (go && j->foreign && !approved(j->id)) {   // another PC put this program here: the first run asks
        WCHAR text[SECRETARY_TARGET_MAX + 400];
        _snwprintf(text, sizeof(text) / sizeof(text[0]), TX(T_ZL_ASK), j->label, j->target);
        text[sizeof(text) / sizeof(text[0]) - 1] = 0;
        if (MessageBoxW(NULL, text, TX(T_SEC_TITLE), MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) == IDYES) approve(j->id);
        else asked_no = TRUE;
    }
    if (asked_no) {
        // declined: nothing starts, nothing to report
    } else if (go) {
        SHELLEXECUTEINFOW sei;
        WCHAR dir[MAX_PATH];
        ZeroMemory(&sei, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"open";
        sei.lpFile = j->target;
        sei.nShow = SW_SHOWNORMAL;
        if (j->target[1] == L':') {   // a program starts in its own folder
            WCHAR *slash;
            wcsncpy(dir, j->target, MAX_PATH - 1);
            dir[MAX_PATH - 1] = 0;
            slash = wcsrchr(dir, L'\\');
            if (slash) *slash = 0;
            sei.lpDirectory = dir;
        }
        if (!ShellExecuteExW(&sei)) post_message_only(MSG_RUN_FAIL);
    } else {
        post_message_only(MSG_RUN_FAIL);
    }
    CoUninitialize();
    free(j->target);
    free(j);
    return 0;
}

BOOL zlinks_run(int i)
{
    const ZLink *z = zlinks_at(i);
    RunJob *j;
    HANDLE th;
    if (!z || !z->pc || !z->target) return FALSE;
    j = (RunJob *)calloc(1, sizeof(RunJob));
    if (!j) return TRUE;
    snprintf(j->id, sizeof(j->id), "%s", z->id);
    wcsncpy(j->label, z->label, ZLINK_LABEL_MAX - 1);
    j->target = _wcsdup(z->target);
    j->foreign = z->foreign;
    th = CreateThread(NULL, 0, run_thread, j, 0, NULL);   // never on the UI thread: Windows may check a program it has not seen
    if (!th) { free(j->target); free(j); return TRUE; }
    CloseHandle(th);
    return TRUE;
}

// ---- adding a program

static DWORD WINAPI pick_thread(LPVOID param)
{
    OPENFILENAMEW ofn;
    WCHAR file[MAX_PATH * 2] = L"", filter[160], label[ZLINK_LABEL_MAX];
    const WCHAR *text = TX(T_ZL_FILTER), *name, *dot;
    int n;
    (void)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    n = _snwprintf(filter, 100, L"%ls", text);
    filter[n] = 0;
    wcscpy(filter + n + 1, L"*.exe;*.lnk");
    filter[n + 1 + 11 + 1] = 0;   // the list ends with two NULs
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = TX(T_ZL_ADD_PROGRAM);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) {
        name = wcsrchr(file, L'\\');
        name = name ? name + 1 : file;
        wcsncpy(label, name, ZLINK_LABEL_MAX - 1);
        label[ZLINK_LABEL_MAX - 1] = 0;
        dot = wcsrchr(label, L'.');
        if (dot && dot != label) label[dot - label] = 0;
        if (file[1] == L':') spawn(OP_ADD_PROGRAM, NULL, label, file, 0);   // a network path (\\server\...) is not taken
        else post_message_only(MSG_ADD_FAIL);
    }
    CoUninitialize();
    return 0;
}

void zlinks_add_program(void)
{
    HANDLE th = CreateThread(NULL, 0, pick_thread, NULL, 0, NULL);   // a dialog never runs on the UI thread
    if (th) CloseHandle(th);
}
