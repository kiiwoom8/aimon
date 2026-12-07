// slots_test.c - the 바로가기 slots in config.c: keys 1-30 of [secretary], the line order and clearing when a slot is
// saved, the copy in the Drive folder (format = 2, a copy from a build with nine slots leaves 10-30 alone).
//
//   mingw32-make slots-test
//   tools\slots_test.exe                 (writes tools\slots_test.ini and a scratch folder next to it)
//
// Exit code 0 = every check passed.

#include "common.h"

#include <stdio.h>

#include "config.c"

// What the rest of the program would provide.
Config    g_cfg;
HWND      g_main_wnd;
HINSTANCE g_hinst;

void app_log(const WCHAR *fmt, ...) { (void)fmt; }
void tray_balloon(const WCHAR *title, const WCHAR *text) { (void)title; (void)text; }
void tray_update(void) {}
void zsync_config_changed(void) {}
UINT dpi_for_monitor(HMONITOR mon) { (void)mon; return 96; }
HICON app_load_icon(int cx, int cy) { (void)cx; (void)cy; return NULL; }

static int g_fails, g_checks;

#define CHECK(c)                                                         \
    do {                                                                 \
        g_checks++;                                                      \
        if (!(c)) {                                                      \
            g_fails++;                                                   \
            wprintf(L"  FAIL line %d: %hs\n", __LINE__, #c);             \
        }                                                                \
    } while (0)

static void put_file(const WCHAR *path, const WCHAR *text)
{
    write_text_file(path, text);
}

static WCHAR *get_file(const WCHAR *path)
{
    WCHAR *text = NULL;
    return read_text_file(path, &text, FALSE) == READ_OK ? text : NULL;
}

static SecretaryShortcut entry(const WCHAR *label, const WCHAR *target)
{
    SecretaryShortcut e;
    ZeroMemory(&e, sizeof(e));
    wcscpy(e.label, label);
    wcscpy(e.target, target);
    return e;
}

// the numbers of the slot lines in file order, e.g. "1,2,10"
static void order_of(const WCHAR *text, WCHAR *out)
{
    const WCHAR *p;
    out[0] = 0;
    for (p = text; *p;) {
        const WCHAR *e = p;
        int n;
        while (*e && *e != L'\r' && *e != L'\n') ++e;
        n = line_slot(p, e);
        if (n) {
            WCHAR num[8];
            _snwprintf(num, 8, L"%d", n);
            if (out[0]) wcscat(out, L",");
            wcscat(out, num);
        }
        p = e;
        while (*p == L'\r' || *p == L'\n') ++p;
    }
}

static void test_keys(void)
{
    static Config c;
    int sec = SEC_SECRETARY;
    WCHAR k1[] = L"10 = Docs | https://docs.example/";
    WCHAR k2[] = L"30 = Last | claude";
    WCHAR k3[] = L"31 = Over | claude";
    WCHAR k4[] = L"01 = Zero | claude";
    WCHAR k5[] = L"9 = Nine | https://nine.example/";
    WCHAR k6[] = L"10 =";
    wprintf(L"keys\n");
    config_set_defaults(&c);
    g_warnings[0] = 0;
    process_line(&c, 1, k1, &sec);
    process_line(&c, 2, k2, &sec);
    process_line(&c, 3, k5, &sec);
    CHECK(wcscmp(c.secretary_shortcuts[9].label, L"Docs") == 0);
    CHECK(wcscmp(c.secretary_shortcuts[9].target, L"https://docs.example/") == 0);
    CHECK(wcscmp(c.secretary_shortcuts[29].target, L"claude") == 0);
    CHECK(wcscmp(c.secretary_shortcuts[8].label, L"Nine") == 0);
    CHECK(g_warnings[0] == 0);
    process_line(&c, 4, k3, &sec);
    CHECK(g_warnings[0] != 0);   // 31 is no slot
    g_warnings[0] = 0;
    process_line(&c, 5, k4, &sec);
    CHECK(g_warnings[0] != 0);   // nor is 01
    process_line(&c, 6, k6, &sec);
    CHECK(c.secretary_shortcuts[9].target[0] == 0);   // an empty value clears
    CHECK(slot_key(L"1") == 0 && slot_key(L"30") == 29 && slot_key(L"31") < 0 && slot_key(L"0") < 0 &&
          slot_key(L"9x") < 0 && slot_key(L"") < 0 && slot_key(L"100") < 0 && slot_key(L"-1") < 0);
}

static void test_save(void)
{
    const WCHAR *ini = config_path();
    WCHAR order[200];
    WCHAR *text;
    SecretaryShortcut a = entry(L"Ten", L"https://ten.example/"), b = entry(L"Five", L"https://five.example/");
    SecretaryShortcut z, two = entry(L"Two", L"https://two.example/"), t2 = entry(L"Two!", L"https://two2.example/");
    SecretaryShortcut thirty = entry(L"Thirty", L"https://thirty.example/");
    wprintf(L"saving a slot\n");
    ZeroMemory(&z, sizeof(z));
    g_sync_quiet = TRUE;   // no Drive copy here
    put_file(ini, L"[general]\r\nx = 1\r\n\r\n[secretary]\r\nroam = 1\r\n1 = One | claude\r\n3 = Three | https://three.example/\r\n\r\n[mouse]\r\nspeed = 5\r\n");
    CHECK(save_slot_line(9, &a));    // 10: after 3, in order
    text = get_file(ini); order_of(text, order);
    CHECK(wcscmp(order, L"1,3,10") == 0);
    free(text);
    CHECK(save_slot_line(1, &two));   // 2: between 1 and 3
    text = get_file(ini); order_of(text, order);
    CHECK(wcscmp(order, L"1,2,3,10") == 0);
    free(text);
    CHECK(save_slot_line(1, &t2));    // 2 again: replaced where it is
    text = get_file(ini); order_of(text, order);
    CHECK(wcscmp(order, L"1,2,3,10") == 0 && wcsstr(text, L"Two!") && !wcsstr(text, L"= Two |"));
    CHECK(wcsstr(text, L"[mouse]\r\nspeed = 5") && wcsstr(text, L"roam = 1") && wcsstr(text, L"[general]\r\nx = 1"));
    free(text);
    CHECK(save_slot_line(4, &b));     // 5: before 10
    CHECK(save_slot_line(29, &thirty));
    text = get_file(ini); order_of(text, order);
    CHECK(wcscmp(order, L"1,2,3,5,10,30") == 0);
    free(text);
    CHECK(save_slot_line(2, &z));     // clearing 3 removes its line (no "3 =" left)
    text = get_file(ini); order_of(text, order);
    CHECK(wcscmp(order, L"1,2,5,10,30") == 0 && !wcsstr(text, L"Three"));
    free(text);
    CHECK(save_slot_line(2, &z));     // clearing an empty slot is fine
    CHECK(!save_slot_line(30, &a) && !save_slot_line(-1, &a));
    {   // a value read back is what was written
        static Config c;
        BOOL created = FALSE;
        CHECK(config_load(&c, &created));
        CHECK(wcscmp(c.secretary_shortcuts[9].label, L"Ten") == 0 && wcscmp(c.secretary_shortcuts[29].label, L"Thirty") == 0 &&
              wcscmp(c.secretary_shortcuts[1].label, L"Two!") == 0 && c.secretary_shortcuts[2].target[0] == 0);
    }
    // an ini whose [secretary] header is the last line, with no end of line
    put_file(ini, L"[general]\r\nx = 1\r\n[secretary]");
    CHECK(save_slot_line(11, &a));
    text = get_file(ini); order_of(text, order);
    CHECK(wcscmp(order, L"12") == 0);
    free(text);
    // no [secretary] section: nothing to write, clearing is fine
    put_file(ini, L"[general]\r\nx = 1\r\n");
    CHECK(!save_slot_line(0, &a) && save_slot_line(0, &z));
    DeleteFileW(ini);
    g_sync_quiet = FALSE;
}

static void test_copy(void)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH], ini_dir[MAX_PATH];
    static Config c;
    SecretaryShortcut *s = (SecretaryShortcut *)calloc(SECRETARY_SLOTS, sizeof(*s));
    WCHAR *text;
    int i;
    wprintf(L"the Drive copy\n");
    GetModuleFileNameW(NULL, ini_dir, MAX_PATH);
    *wcsrchr(ini_dir, L'\\') = 0;
    _snwprintf(dir, MAX_PATH, L"%ls\\slots_test_drive", ini_dir);
    dir[MAX_PATH - 1] = 0;
    CreateDirectoryW(dir, NULL);
    config_set_defaults(&c);
    wcscpy(c.secretary_sync_folder, dir);
    _snwprintf(path, MAX_PATH, L"%ls\\vim mouse shortcuts.ini", dir);
    path[MAX_PATH - 1] = 0;
    s[0] = entry(L"One", L"claude");
    s[9] = entry(L"Ten", L"https://ten.example/");
    s[29] = entry(L"Thirty", L"https://thirty.example/");
    sync_write(path, s);
    text = get_file(path);
    CHECK(text && wcsstr(text, L"format = 2") && wcsstr(text, L"10 = Ten | https://ten.example/") &&
          wcsstr(text, L"30 = Thirty | https://thirty.example/") && wcsstr(text, L"1 = One | claude"));
    free(text);
    // a copy a build with nine slots wrote: no format line, 1-9 only; 10-30 of this PC stay
    put_file(path, L"; vim mouse (Tailmon) shortcuts\r\n1 = Old | claude\r\n2 = Two | https://two.example/\r\n");
    config_set_defaults(&c);
    wcscpy(c.secretary_sync_folder, dir);
    c.secretary_shortcuts[9] = entry(L"Ten", L"https://ten.example/");
    c.secretary_shortcuts[3] = entry(L"Gone", L"claude");   // slot 4 is not in the old copy: cleared by it
    {   // the copy is newer than the ini: sync_pull takes it
        WCHAR *ini = (WCHAR *)config_path();
        put_file(ini, L"[secretary]\r\n");
        Sleep(1100);
        put_file(path, L"; vim mouse (Tailmon) shortcuts\r\n1 = Old | claude\r\n2 = Two | https://two.example/\r\n");
        g_sync_quiet = FALSE;
        sync_pull(&c, ini);
        CHECK(wcscmp(c.secretary_shortcuts[0].label, L"Old") == 0 && wcscmp(c.secretary_shortcuts[1].label, L"Two") == 0);
        CHECK(c.secretary_shortcuts[3].target[0] == 0);
        CHECK(wcscmp(c.secretary_shortcuts[9].label, L"Ten") == 0);   // kept: the old copy cannot say
        DeleteFileW(ini);
    }
    // a format = 2 copy is the whole truth: 10 is gone with it
    {
        WCHAR *ini = (WCHAR *)config_path();
        put_file(ini, L"[secretary]\r\n");
        Sleep(1100);
        put_file(path, L"; x\r\nformat = 2\r\n1 = New | claude\r\n");
        c.secretary_shortcuts[9] = entry(L"Ten", L"https://ten.example/");
        sync_pull(&c, ini);
        CHECK(wcscmp(c.secretary_shortcuts[0].label, L"New") == 0 && c.secretary_shortcuts[9].target[0] == 0);
        DeleteFileW(ini);
    }
    (void)i;
    DeleteFileW(path);
    RemoveDirectoryW(dir);
    free(s);
}

// config_save_value: a key's line keeps its place under its comment (the touchpad's new default rewrites an old
// file this way), a duplicate goes, a commented-out copy stays, a missing key goes right after its section's header.
static void test_save_value(void)
{
    WCHAR *ini = (WCHAR *)config_path(), *t;

    put_file(ini, L"[general]\r\n; 1 = off\r\ntouchpad_off = 1\r\n; touchpad_off = 1\r\nlog = 0\r\n"
                  L"touchpad_off = 1\r\n[modules]\r\nvim = 1\r\n");
    CHECK(config_save_value(L"general", L"touchpad_off", L"0"));
    t = get_file(ini);
    CHECK(t && wcscmp(t, L"[general]\r\n; 1 = off\r\ntouchpad_off = 0\r\n; touchpad_off = 1\r\nlog = 0\r\n"
                         L"[modules]\r\nvim = 1\r\n") == 0);
    free(t);
    CHECK(config_save_value(L"modules", L"lock", L"0"));
    t = get_file(ini);
    CHECK(t && wcscmp(t, L"[general]\r\n; 1 = off\r\ntouchpad_off = 0\r\n; touchpad_off = 1\r\nlog = 0\r\n"
                         L"[modules]\r\nlock = 0\r\nvim = 1\r\n") == 0);
    free(t);
    CHECK(config_save_value(L"hints", L"hint_mode", L"grid"));
    t = get_file(ini);
    CHECK(t && wcsstr(t, L"vim = 1\r\n\r\n[hints]\r\nhint_mode = grid\r\n") != NULL);
    free(t);
    DeleteFileW(ini);
}

int main(void)
{
    config_set_defaults(&g_cfg);
    g_hinst = GetModuleHandleW(NULL);
    test_keys();
    test_save();
    test_copy();
    test_save_value();
    wprintf(L"\n%d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
