// zlinks_test.c - zlinks.c's three fixes of 2026-12-11 without a network: a long name is cut (not an empty dead row), an account switch
// empties the list and drops a list asked before it, and a long list frees every candidate.
//
//   mingw32-make zlinks-test
//   tools\zlinks_test.exe
//
// It links every module but main.c. Exit code 0 = every check passed.

#define secretary_config_changed t_cfg_changed   // the real one starts her window
#include "common.h"
static int t_changed;
void t_cfg_changed(void) { ++t_changed; }
#include "../zlinks.c"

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

static Result *made(BOOL have, LONG gen, const WCHAR *label)
{
    Result *r = (Result *)calloc(1, sizeof(Result));
    r->ok = r->have_list = have;
    r->gen = gen;
    r->n = 1;
    r->list = (ZLink *)calloc(1, sizeof(ZLink));
    wcsncpy(r->list[0].label, label, ZLINK_LABEL_MAX - 1);
    r->list[0].target = _wcsdup(L"C:\\x.exe");
    snprintf(r->list[0].id, sizeof(r->list[0].id), "a");
    return r;
}

int main(void)
{
    WCHAR out[ZLINK_LABEL_MAX];
    char name[1200];
    int i;
    // --- wide: a name over 79 units is cut, not emptied
    for (i = 0; i < 150; ++i) memcpy(name + i * 3, "\xea\xb0\x80", 3);   // 150 x 가
    name[450] = 0;
    wide(name, out, ZLINK_LABEL_MAX);
    CHECK(wcslen(out) == ZLINK_LABEL_MAX - 1 && out[0] == 0xAC00 && out[ZLINK_LABEL_MAX - 2] == 0xAC00);
    wide("short", out, ZLINK_LABEL_MAX);
    CHECK(wcscmp(out, L"short") == 0);
    wide("", out, ZLINK_LABEL_MAX);
    CHECK(out[0] == 0);
    // 78 letters then an emoji (a surrogate pair: units 78 and 79): the cut leaves no lone half
    for (i = 0; i < 78; ++i) name[i] = 'a';
    memcpy(name + 78, "\xf0\x9f\x98\x80", 4); name[82] = 'b'; name[83] = 0;
    wide(name, out, ZLINK_LABEL_MAX);
    CHECK(wcslen(out) == 78 && out[77] == L'a');
    for (i = 0; i < 77; ++i) name[i] = 'a';
    memcpy(name + 77, "\xf0\x9f\x98\x80", 4); name[81] = 'b'; name[82] = 0;
    wide(name, out, ZLINK_LABEL_MAX);
    CHECK(wcslen(out) == 79 && out[77] == 0xD83D && out[78] == 0xDE00);   // fits whole
    // --- an account switch
    g_started = 1;
    InitializeCriticalSection(&g_net);
    zlinks_on_done((LPARAM)made(TRUE, g_gen, L"A1"));
    CHECK(zlinks_count() == 1 && wcscmp(zlinks_at(0)->label, L"A1") == 0);
    zlinks_reset();
    CHECK(zlinks_count() == 0);
    zlinks_on_done((LPARAM)made(TRUE, g_gen - 1, L"A2 late"));   // asked under the old account
    CHECK(zlinks_count() == 0);
    zlinks_on_done((LPARAM)made(TRUE, g_gen, L"B1"));
    CHECK(zlinks_count() == 1 && wcscmp(zlinks_at(0)->label, L"B1") == 0);
    // pull's change number: another generation starts over
    g_seq = 7; g_seq_gen = g_gen - 1;
    seq_for(g_gen); CHECK(g_seq == -1 && g_seq_gen == g_gen);
    g_seq = 9; seq_for(g_gen); CHECK(g_seq == 9);   // the same account keeps its change number
    {   // the folders' places in the tree (the shared order's second key): array order, children after their parent, no names
        FolderRank *f = (FolderRank *)calloc(ZL_FOLDER_MAX, sizeof(FolderRank));
        int n;
        const char *tree = "[{\"id\":\"fb\",\"name\":\"Z\",\"p\":\"\"},{\"id\":\"fa\",\"name\":\"A\",\"p\":\"fb\"},"
                           "{\"id\":\"fc\",\"name\":\"B\",\"p\":\"\"},{\"id\":\"fo\",\"name\":\"O\",\"p\":\"gone\"}]";
        n = read_folders(tree, f);
        CHECK(n == 4 && f[0].rank == 1 && f[1].rank == 2 && f[2].rank == 3);   // Z, its child A, then B: by array order, not by name
        CHECK(f[3].rank == 4);   // the orphan O is last in the array, so last among the top-level ones (Z, B, O)
        n = read_folders("[{\"id\":\"fx\",\"name\":\"X\",\"p\":\"gone\"},{\"id\":\"fa\",\"name\":\"A\",\"p\":\"\"},{\"id\":\"fy\",\"name\":\"Y\",\"p\":\"fx\"}]", f);
        CHECK(n == 3 && f[0].rank == 1 && f[1].rank == 3 && f[2].rank == 2);   // the orphan X ranks in array order, before A; its child Y follows it
        n = read_folders("[]", f);
        CHECK(n == 0);
        free(f);
    }
    {   // an add shows its row before the server answers (zlinks_add_web), then keeps it, or takes it back
        Result *r;
        char id[12];
        BOOL gone;
        int n0;
        zlinks_reset();
        t_changed = 0;
        zlinks_add_web(L"Site", L"https://example.com/");
        CHECK(zlinks_count() == 1 && zlinks_at(0)->pending && wcscmp(zlinks_at(0)->label, L"Site") == 0 && t_changed == 1);
        snprintf(id, sizeof(id), "%s", zlinks_at(0)->id);
        CHECK(id[0] == 'l' && strlen(id) == 9);
        zlinks_used(0); zlinks_pin(0, TRUE);
        CHECK(zlinks_at(0)->uses == 0 && zlinks_at(0)->pin == 0);          // not counted or pinned before its answer
        CHECK(!zlinks_delete(0, name, sizeof(name)) && zlinks_count() == 1);   // nor deleted
        CHECK(!zlinks_move(0, "", 1.0));
        // a list read before the add (it lacks the row) must not drop it
        zlinks_on_done((LPARAM)made(TRUE, g_gen, L"Other"));
        CHECK(zlinks_count() == 2 && strcmp(zlinks_at(0)->id, "a") == 0 && strcmp(zlinks_at(1)->id, id) == 0 && zlinks_at(1)->pending);
        CHECK(wcscmp(zlinks_at(1)->target, L"https://example.com/") == 0);
        // the answer: the row is the server's now
        r = (Result *)calloc(1, sizeof(Result));
        r->gen = g_gen; r->msg = MSG_ADDED; snprintf(r->id, sizeof(r->id), "%s", id);
        zlinks_on_done((LPARAM)r);
        CHECK(zlinks_count() == 2 && zlinks_at(1)->pending == 2);   // yes, but no list has shown it: still shown, still not touched
        CHECK(g_unproven == 1);   // so the next read ignores an unchanged change number (the pull's `force`)
        CHECK(!zlinks_delete(1, name, sizeof(name)));
        // the next list that holds it makes it the server's; one that does not (the server took the add for a link it
        // already had, under that link's id) takes the placeholder out and does not bring it back
        zlinks_on_done((LPARAM)made(TRUE, g_gen, L"Other"));
        CHECK(zlinks_count() == 1 && strcmp(zlinks_at(0)->id, "a") == 0 && g_unproven == 0);
        zlinks_add_web(L"Site", L"https://example.com/");
        snprintf(id, sizeof(id), "%s", zlinks_at(1)->id);
        r = (Result *)calloc(1, sizeof(Result));
        r->gen = g_gen; r->msg = MSG_ADDED; snprintf(r->id, sizeof(r->id), "%s", id);
        zlinks_on_done((LPARAM)r);
        r = made(TRUE, g_gen, L"Other");
        r->list = (ZLink *)realloc(r->list, 2 * sizeof(ZLink));
        memset(&r->list[1], 0, sizeof(ZLink));
        snprintf(r->list[1].id, sizeof(r->list[1].id), "%s", id);
        wcsncpy(r->list[1].label, L"Site", ZLINK_LABEL_MAX - 1);
        r->list[1].target = _wcsdup(L"https://example.com/");
        r->n = 2;
        zlinks_on_done((LPARAM)r);
        CHECK(zlinks_count() == 2 && zlinks_at(1)->pending == 0);
        zlinks_add_web(L"Dup", L"https://example.com/");
        CHECK(zlinks_count() == 3);
        snprintf(id, sizeof(id), "%s", zlinks_at(2)->id);
        r = (Result *)calloc(1, sizeof(Result));
        r->gen = g_gen; r->msg = MSG_ADDED; snprintf(r->id, sizeof(r->id), "%s", id);
        zlinks_on_done((LPARAM)r);
        zlinks_on_done((LPARAM)made(TRUE, g_gen, L"Other"));   // a list without the placeholder's id
        CHECK(zlinks_count() == 1);
        zlinks_on_done((LPARAM)made(TRUE, g_gen, L"Other"));
        // a refused add: the row goes
        n0 = zlinks_count();
        zlinks_add_web(L"Bad", L"https://bad.example/");
        CHECK(zlinks_count() == n0 + 1 && zlinks_at(n0)->pending);
        snprintf(id, sizeof(id), "%s", zlinks_at(n0)->id);
        t_changed = 0;
        r = (Result *)calloc(1, sizeof(Result));
        r->gen = g_gen; r->msg = MSG_ADD_FAIL; snprintf(r->id, sizeof(r->id), "%s", id);
        zlinks_on_done((LPARAM)r);
        gone = zlinks_count() == n0;
        CHECK(gone && t_changed >= 1);
        // a refused delete with no list after it: the row it took out comes back; with a list, the list decides
        zlinks_on_done((LPARAM)made(TRUE, g_gen, L"Other"));
        CHECK(zlinks_count() == 1);
        {
            ZLink row = *zlinks_at(0);
            CHECK(zlinks_delete(0, name, sizeof(name)) && zlinks_count() == 0);
            r = (Result *)calloc(1, sizeof(Result));
            r->gen = g_gen; r->msg = MSG_DELETE_FAIL; r->has_back = TRUE;
            r->back = row; r->back.target = _wcsdup(row.target);
            zlinks_on_done((LPARAM)r);
            CHECK(zlinks_count() == 1 && strcmp(zlinks_at(0)->id, "a") == 0 && wcscmp(zlinks_at(0)->target, row.target) == 0);
            zlinks_reset();
            r = (Result *)calloc(1, sizeof(Result));   // asked under the account before the switch
            r->gen = g_gen - 1; r->msg = MSG_DELETE_FAIL; r->has_back = TRUE;
            r->back = row; r->back.target = _wcsdup(row.target);
            zlinks_on_done((LPARAM)r);
            CHECK(zlinks_count() == 0);
            zlinks_on_done((LPARAM)made(TRUE, g_gen, L"Other"));
        }
        // the server's own list (the add answered, row inside) replaces the placeholder, no twin
        zlinks_add_web(L"Site2", L"https://two.example/");
        snprintf(id, sizeof(id), "%s", zlinks_at(zlinks_count() - 1)->id);
        r = made(TRUE, g_gen, L"Site2");
        r->msg = MSG_ADDED; r->gen = g_gen; snprintf(r->id, sizeof(r->id), "%s", id);
        snprintf(r->list[0].id, sizeof(r->list[0].id), "%s", id);
        zlinks_on_done((LPARAM)r);
        CHECK(zlinks_count() == 1 && strcmp(zlinks_at(0)->id, id) == 0 && !zlinks_at(0)->pending);
        // an account switch drops the placeholder with the list; its late answer touches nothing
        zlinks_add_web(L"Site3", L"https://three.example/");
        snprintf(id, sizeof(id), "%s", zlinks_at(1)->id);
        zlinks_reset();
        r = (Result *)calloc(1, sizeof(Result));
        r->gen = g_gen - 1; r->msg = MSG_ADD_FAIL; snprintf(r->id, sizeof(r->id), "%s", id);
        zlinks_on_done((LPARAM)r);
        CHECK(zlinks_count() == 0);
    }
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
