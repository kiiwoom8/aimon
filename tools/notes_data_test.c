// tools/notes_data_test.c - the data layer of the 메모 panel's Keep-like parts (aimon_notes.c, memo.md part A): the view's pin / c / feat /
// arc, the queue and "<settings>.notes" (an OLD file still loads), the offline rows (pin = last among the pinned, unpin = first among the
// unpinned, 보관 and its undo), the noteArc buffer, and the calls a server gets (an older server never sees pin / c / arc).
// No window, no network: the worker is not started, the server's answers are canned (tailmon_call is replaced).
// Build and run: mingw32-make notes-data-test (tools/notes_data_test.exe; it writes tools/notes_data_test.notes and deletes it).
#define tailmon_call test_call
#include "../aimon_notes.c"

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
BOOL app_has_uiaccess(void) { return FALSE; }
void app_run_note_touchpad(BOOL off) { (void)off; }
void app_quit_step(const WCHAR *step) { (void)step; }
int join_threads(HANDLE *const *threads, const WCHAR *const *names, int n, DWORD until, const WCHAR *who)
{
    (void)threads; (void)names; (void)n; (void)until; (void)who;
    return 0;
}

static int t_fail, t_checks;
static void expect(const char *what, BOOL ok)
{
    ++t_checks;
    if (!ok) { ++t_fail; printf("FAIL: %s\n", what); }
}

// ---- the server, canned
static char g_fn[32], g_args[2048];
static const char *g_answer;   // NULL: no connection
static int g_calls;

char *test_call(const char *fn, const char *args, int slot, char *why, int cch)
{
    (void)slot;
    snprintf(g_fn, sizeof(g_fn), "%s", fn);
    snprintf(g_args, sizeof(g_args), "%s", args ? args : "");
    ++g_calls;
    if (!g_answer) { snprintf(why, (size_t)cch, "offline"); return NULL; }
    why[0] = 0;
    return _strdup(g_answer);
}

// ---- helpers
static void reset(void)
{
    EnterCriticalSection(&g_cs);
    g_njobs = 0;
    g_nnotes = 0;
    g_loaded = FALSE;
    g_feat = 0;
    g_arcn = 0;
    g_hold_n = 0;
    free(g_arc);
    g_arc = NULL;
    g_arc_n = 0;
    g_arc_state = NT_ARC_NONE;
    g_tab = 0;
    g_mv = -1;
    LeaveCriticalSection(&g_cs);
}

// the ids of g_row as their last digits: "1 2 3"
static const char *order(void)
{
    static char out[256];
    int i, at = 0;
    out[0] = 0;
    for (i = 0; i < g_nrow && at < 240; ++i) {
        const char *id = g_row[i].id;
        out[at++] = id[strlen(id) - 1];
        if (g_row[i].pin) out[at++] = '^';
        out[at++] = ' ';
    }
    if (at) --at;
    out[at] = 0;
    return out;
}

static const char *FEAT_VIEW =
    "{\"now\":5000,\"seq\":1,\"feat\":2,\"arc\":2,\"items\":["
    "{\"id\":\"n0000001\",\"text\":\"one\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":1},"
    "{\"id\":\"n0000002\",\"text\":\"two\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":2},"
    "{\"id\":\"n0000003\",\"text\":\"three\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":3},"
    "{\"id\":\"n0000004\",\"text\":\"four\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":4}]}";

static void load_feat_view(void)
{
    reset();
    read_view(FEAT_VIEW, FALSE);
    rows_rebuild();
}

static void parse_checks(void)
{
    reset();
    expect("old server: the view reads", read_view("{\"now\":1,\"seq\":1,\"items\":[{\"id\":\"n0000001\",\"text\":\"a\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":1}]}", FALSE));
    expect("old server: feat 1, no archive, no pin, no colour", g_feat == 1 && g_arcn == 0 && g_nnotes == 1 && g_notes[0].pin == 0 && g_notes[0].c == 0);
    expect("old server: nothing may be queued", !queue_pin("n0000001", TRUE) && !queue_color("n0000001", 3) && !queue_arc("n0000001", TRUE) && g_njobs == 0);
    expect("old server: no 보관함", (notes_arc_open(), g_arc_state == NT_ARC_NONE));
    expect("feat is not known before an answer", (reset(), g_feat == 0 && !notes_feat2()));
    expect("a view with feat 2",
           read_view("{\"now\":1,\"seq\":1,\"feat\":2,\"arc\":3,\"items\":["
                     "{\"id\":\"n0000001\",\"text\":\"a\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":1,\"pin\":1,\"c\":4},"
                     "{\"id\":\"n0000002\",\"text\":\"b\",\"due\":0,\"done\":0,\"seen\":0,\"k\":1,\"ord\":1,\"c\":99},"
                     "{\"id\":\"n0000003\",\"text\":\"c\",\"due\":0,\"done\":0,\"seen\":0,\"k\":0,\"ord\":2,\"pin\":0,\"c\":0}]}", FALSE));
    expect("feat 2, 3 archived", g_feat == 2 && g_arcn == 3 && notes_feat2());
    expect("pin and c are read", g_nnotes == 3 && g_notes[0].pin == 1 && g_notes[0].c == 4 && g_notes[1].pin == 0 && g_notes[2].pin == 0);
    expect("a c out of 0..11 is no colour", g_notes[1].c == 0 && g_notes[1].k == 1);
    expect("feat 3 is still 2", (read_view("{\"now\":1,\"feat\":3,\"items\":[]}", FALSE), g_feat == 2));
    expect("a view without feat goes back to 1 (an old server)", (read_view("{\"now\":1,\"items\":[]}", FALSE), g_feat == 1));
    expect("an item without an id is dropped, and its fields do not leak into the next",
           (read_view("{\"now\":1,\"feat\":2,\"items\":[{\"text\":\"x\",\"pin\":1,\"c\":9},{\"id\":\"n0000009\",\"text\":\"y\",\"k\":0}]}", FALSE),
            g_nnotes == 1 && g_notes[0].pin == 0 && g_notes[0].c == 0));
}

static void queue_checks(void)
{
    load_feat_view();
    expect("feat 2: pin queues", queue_pin("n0000003", TRUE) && g_njobs == 1 && g_jobs[0].op == JOB_PIN && g_jobs[0].val == 1);
    expect("colour queues, clamped", queue_color("n0000003", 5) && queue_color("n0000003", 40) && g_jobs[1].val == 5 && g_jobs[2].val == 0);
    expect("archive queues", queue_arc("n0000003", TRUE) && g_jobs[3].op == JOB_ARC && g_jobs[3].val == 1);
    expect("an empty id queues nothing", !queue_pin("", TRUE) && !queue_arc(NULL, FALSE));
    expect("the archived note is held for an undo", g_hold_n == 1 && strcmp(g_hold[0].id, "n0000003") == 0);
}

static void order_checks(void)
{
    // pin = last among the pinned; unpin = first among the unpinned
    load_feat_view();
    expect("start", strcmp(order(), "1 2 3 4") == 0);
    queue_pin("n0000003", TRUE);
    rows_rebuild();
    expect("pin: the note goes to the top", strcmp(order(), "3^ 1 2 4") == 0);
    queue_pin("n0000002", TRUE);
    rows_rebuild();
    expect("a second pin goes after the first", strcmp(order(), "3^ 2^ 1 4") == 0);
    queue_pin("n0000003", FALSE);
    rows_rebuild();
    expect("unpin: first among the unpinned", strcmp(order(), "2^ 3 1 4") == 0);
    queue_pin("n0000002", FALSE);
    rows_rebuild();
    expect("the last pin taken off: first of the list", strcmp(order(), "2 3 1 4") == 0);
    // a drag never changes pin: the sort clamps it
    load_feat_view();
    queue_pin("n0000001", TRUE);
    queue_job_ex(JOB_MOVE, "n0000004", "", 0, 0, NULL);   // 4 to the top of the list
    rows_rebuild();
    expect("an unpinned note dragged to the top stays under the pinned", strcmp(order(), "1^ 4 2 3") == 0);
    queue_job_ex(JOB_MOVE, "n0000001", "n0000003", 0, 0, NULL);   // the pinned 1 to the bottom
    rows_rebuild();
    expect("a pinned note dragged down stays above the unpinned", strcmp(order(), "1^ 4 2 3") == 0);
    // colour
    load_feat_view();
    queue_color("n0000004", 7);
    rows_rebuild();
    expect("the colour shows at once", g_row[3].c == 7 && g_row[0].c == 0);
    // a new note with a pin and a colour
    load_feat_view();
    queue_job_val(JOB_ADD, "n0000009", "fresh", 0, JF_PIN, 6, NULL);
    rows_rebuild();
    expect("a new pinned note: first of the pinned", strcmp(order(), "9^ 1 2 3 4") == 0 && g_row[0].c == 6 && g_row[0].pending);
    load_feat_view();
    queue_job_val(JOB_ADD, "n0000009", "fresh", 0, 0, 2, NULL);
    rows_rebuild();
    expect("a new coloured note: last, coloured", strcmp(order(), "1 2 3 4 9") == 0 && g_row[4].c == 2 && !g_row[4].pin);
    // pin survives a note that is done / a kind change
    load_feat_view();
    queue_pin("n0000002", TRUE);
    queue_job_ex(JOB_KIND, "n0000002", NULL, 0, JF_MEMO, NULL);
    g_tab = 1;
    rows_rebuild();
    expect("a pinned note moved to 메모장 stays pinned there", strcmp(order(), "2^") == 0);
    g_tab = 0;
}

static void archive_checks(void)
{
    Note *view;
    int n;
    // the list: 보관 takes the note out at once, the undo brings it back last in its list
    load_feat_view();
    queue_arc("n0000002", TRUE);
    rows_rebuild();
    expect("보관: the note leaves the list", strcmp(order(), "1 3 4") == 0);
    expect("보관: the count goes up", notes_arc_count() == 3);
    queue_arc("n0000002", FALSE);
    rows_rebuild();
    expect("undo: back, last in its list (the server's rule)", strcmp(order(), "1 3 4 2") == 0);
    expect("undo: the count is back", notes_arc_count() == 2);
    expect("the 보관함 is not open", (view = notes_arc_view(&n)) == NULL && n == -1);
    free(view);
    // the 보관함 from noteArc
    notes_arc_open();
    expect("asking for it", g_arc_state == NT_ARC_LOADING);
    g_answer = "{\"now\":9000,\"max\":300,\"items\":[{\"id\":\"n0000a01\",\"text\":\"old one\",\"k\":0,\"c\":3,\"at\":1,\"arc\":8000},"
               "{\"id\":\"n0000a02\",\"text\":\"older\",\"k\":1,\"c\":0,\"at\":2,\"arc\":7000}]}";
    expect("the worker's call", do_arc() && strcmp(g_fn, "noteArc") == 0 && strstr(g_args, "\"pc") == g_args + 0);
    expect("loaded: two notes, newest first", g_arc_state == NT_ARC_LOADED && g_arc_n == 2 && strcmp(g_arc[0].id, "n0000a01") == 0);
    expect("loaded: c and the time archived", g_arc[0].c == 3 && g_arc[0].arc_at == 8000 && g_arc[1].k == 1);
    expect("the count follows the loaded buffer", notes_arc_count() == 2);
    reset();   // keeps nothing of the buffer
    load_feat_view();
    g_answer = "{\"now\":9000,\"items\":[{\"id\":\"n0000a01\",\"text\":\"old one\",\"k\":0,\"c\":3,\"at\":1,\"arc\":8000},{\"id\":\"n0000a02\",\"text\":\"older\",\"k\":1,\"c\":0,\"at\":2,\"arc\":7000}]}";
    notes_arc_open();
    do_arc();
    queue_arc("n0000003", TRUE);
    view = notes_arc_view(&n);
    expect("보관함: the note being archived leads it", view && n == 3 && strcmp(view[0].id, "n0000003") == 0 && view[0].pin == 0 && wcscmp(view[0].text, L"three") == 0);
    free(view);
    expect("보관함 (n)", notes_arc_count() == 3);
    queue_arc("n0000a01", FALSE);
    view = notes_arc_view(&n);
    expect("restoring takes a note out of the 보관함", view && n == 2 && strcmp(view[1].id, "n0000a02") == 0);
    free(view);
    rows_rebuild();
    expect("restored from the 보관함: last in its list, with its colour", g_nrow == 4 && strcmp(g_row[3].id, "n0000a01") == 0 && g_row[3].c == 3 && g_row[3].pin == 0);
    queue_job_ex(JOB_DEL, "n0000a02", NULL, 0, 0, NULL);
    view = notes_arc_view(&n);
    expect("deleting a note of the 보관함", view && n == 1 && strcmp(view[0].id, "n0000003") == 0);
    free(view);
    expect("the count after the delete", notes_arc_count() == 1);
    // the server answered a job: the open 보관함 follows without asking again
    {
        Job j;
        ZeroMemory(&j, sizeof(j));
        j.op = JOB_ARC;
        j.val = 1;
        snprintf(j.id, sizeof(j.id), "n0000004");
        arc_answered(&j);
        expect("an answered 보관: it leads the 보관함 buffer", g_arc_n == 3 && strcmp(g_arc[0].id, "n0000004") == 0);
        j.val = 0;
        snprintf(j.id, sizeof(j.id), "n0000a02");
        arc_answered(&j);
        expect("an answered 복원: it leaves the buffer", g_arc_n == 2 && strcmp(g_arc[1].id, "n0000a01") == 0);
        j.op = JOB_DEL;
        snprintf(j.id, sizeof(j.id), "n0000a01");
        arc_answered(&j);
        expect("an answered delete: it leaves the buffer", g_arc_n == 1);
    }
    notes_arc_close();
    expect("closed: freed", g_arc == NULL && g_arc_n == 0 && g_arc_state == NT_ARC_NONE);
    // a 보관함 that cannot be read
    reset();
    load_feat_view();
    g_answer = NULL;
    notes_arc_open();
    expect("no connection: failed, the panel can say so", !do_arc() && g_arc_state == NT_ARC_FAILED && g_arc == NULL);
    // a note written offline and archived before it was sent
    load_feat_view();
    queue_job_val(JOB_ADD, "n0000009", "offline", 0, 0, 4, NULL);
    rows_rebuild();
    expect("an offline note is in the list", strcmp(order(), "1 2 3 4 9") == 0);
    g_arc = (Note *)calloc(NT_ARC + 1, sizeof(Note));
    g_arc_n = 0;
    g_arc_state = NT_ARC_LOADED;
    queue_arc("n0000009", TRUE);
    view = notes_arc_view(&n);
    expect("its 보관 shows in the 보관함 from its job", view && n == 1 && strcmp(view[0].id, "n0000009") == 0 && wcscmp(view[0].text, L"offline") == 0 && view[0].c == 4);
    free(view);
    expect("and in the count", notes_arc_count() == 1);
    notes_arc_close();
}

static void call_checks(void)
{
    Job j;
    reset();
    g_njobs = 0;
    g_answer = "{\"now\":1,\"seq\":2,\"feat\":2,\"arc\":0,\"items\":[]}";
    g_feat = 2;
    ZeroMemory(&j, sizeof(j));
    snprintf(j.req, sizeof(j.req), "pcreq1");
    snprintf(j.id, sizeof(j.id), "n0000001");
    j.op = JOB_PIN; j.val = 1;
    expect("pin goes out", do_job(&j, (char[256]){0}, 256) == JR_OK && strcmp(g_fn, "noteSet") == 0 && strcmp(g_args, "\"pcreq1\",\"n0000001\",{\"pin\":1}") == 0);
    j.val = 0;
    do_job(&j, (char[256]){0}, 256);
    expect("unpin goes out", strcmp(g_args, "\"pcreq1\",\"n0000001\",{\"pin\":0}") == 0);
    j.op = JOB_COLOR; j.val = 5;
    do_job(&j, (char[256]){0}, 256);
    expect("colour goes out", strcmp(g_args, "\"pcreq1\",\"n0000001\",{\"c\":5}") == 0);
    j.op = JOB_ARC; j.val = 1;
    do_job(&j, (char[256]){0}, 256);
    expect("보관 goes out", strcmp(g_args, "\"pcreq1\",\"n0000001\",{\"arc\":1}") == 0);
    j.val = 0;
    do_job(&j, (char[256]){0}, 256);
    expect("복원 goes out", strcmp(g_args, "\"pcreq1\",\"n0000001\",{\"arc\":0}") == 0);
    // an add: pin and c follow the list, only to a server that knows them
    j.op = JOB_ADD; j.flags = JF_PIN | JF_MEMO; j.val = 6;
    snprintf(j.text, sizeof(j.text), "hello");
    do_job(&j, (char[256]){0}, 256);
    expect("add with pin and colour", strcmp(g_fn, "noteAdd") == 0 && strcmp(g_args, "\"pcreq1\",\"hello\",0,\"n0000001\",1,1,6") == 0);
    j.flags = JF_MEMO; j.val = 0;
    do_job(&j, (char[256]){0}, 256);
    expect("add as before when neither is set", strcmp(g_args, "\"pcreq1\",\"hello\",0,\"n0000001\",1") == 0);
    j.flags = 0; j.val = 2;
    do_job(&j, (char[256]){0}, 256);
    expect("add with a colour only", strcmp(g_args, "\"pcreq1\",\"hello\",0,\"n0000001\",0,0,2") == 0);
    g_feat = 1;
    g_answer = "{\"now\":1,\"seq\":2,\"items\":[]}";   // an old server answers without feat
    j.flags = JF_PIN; j.val = 6;
    do_job(&j, (char[256]){0}, 256);
    expect("an add for an old server carries neither", strcmp(g_args, "\"pcreq1\",\"hello\",0,\"n0000001\",0") == 0);
    // a plain job is untouched
    j.op = JOB_DONE; j.flags = 0; j.val = 0;
    do_job(&j, (char[256]){0}, 256);
    expect("a tick is as before", strcmp(g_args, "\"pcreq1\",\"n0000001\",{\"done\":1}") == 0);
    g_answer = NULL;
}

static BOOL file_text(char *out, int cap)
{
    WCHAR file[APP_PATH_MAX];
    HANDLE f;
    DWORD got = 0;
    if (!notes_path(file, APP_PATH_MAX)) return FALSE;
    f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile(f, out, (DWORD)cap - 1, &got, NULL);
    CloseHandle(f);
    out[got] = 0;
    return TRUE;
}

static void file_checks(void)
{
    static char text[1 << 16];
    WCHAR file[APP_PATH_MAX];
    HANDLE f;
    DWORD wrote;
    static const char old_file[] =
        "aimon-notes 1\nacct -\noff 0\ntab 1\n"
        "note n0000001 0 0 0 6f6c64 0 1\n"          // "old": a line written before pin and c
        "note n0000002 900 0 1 6e6577 1 2\n"
        "job 5 pcabc n0000001 0 1 12345 7465787421\n";   // JOB_SET, JF_TEXT, "text!"
    reset();
    load_feat_view();
    queue_pin("n0000003", TRUE);
    queue_color("n0000004", 9);
    queue_job_val(JOB_ADD, "n0000009", "fresh", 0, JF_PIN, 6, NULL);
    notes_save();
    expect("the file is there", file_text(text, sizeof(text)));
    expect("it says feat and the archive count", strstr(text, "\nfeat 2\narcn 2\n") != NULL);
    expect("a job ends with its val (a new op, JF_PIN)", strstr(text, "\njob 9 ") != NULL && strstr(text, "\njob 10 ") != NULL && strstr(text, " 8 ") != NULL);
    // read it back
    EnterCriticalSection(&g_cs);
    g_njobs = 0; g_nnotes = 0; g_loaded = FALSE; g_feat = 0; g_arcn = 0;
    LeaveCriticalSection(&g_cs);
    notes_load();
    expect("load: feat and the count", g_feat == 2 && g_arcn == 2);
    expect("load: the notes", g_nnotes == 4 && g_loaded && wcscmp(g_notes[0].text, L"one") == 0);
    expect("load: the jobs with their val", g_njobs == 3 && g_jobs[0].op == JOB_PIN && g_jobs[0].val == 1 && g_jobs[1].op == JOB_COLOR && g_jobs[1].val == 9
           && g_jobs[2].op == JOB_ADD && (g_jobs[2].flags & JF_PIN) && g_jobs[2].val == 6 && strcmp(g_jobs[2].text, "fresh") == 0);
    // the pin and the colour of a note come back
    reset();
    read_view("{\"now\":1,\"feat\":2,\"arc\":1,\"items\":[{\"id\":\"n0000001\",\"text\":\"a\",\"k\":0,\"ord\":1,\"pin\":1,\"c\":4},{\"id\":\"n0000002\",\"text\":\"b\",\"k\":1,\"ord\":1,\"c\":11}]}", FALSE);
    notes_save();
    EnterCriticalSection(&g_cs);
    g_nnotes = 0; g_loaded = FALSE; g_feat = 0;
    LeaveCriticalSection(&g_cs);
    notes_load();
    expect("load: pin and c of the notes", g_nnotes == 2 && g_notes[0].pin == 1 && g_notes[0].c == 4 && g_notes[1].pin == 0 && g_notes[1].c == 11 && g_notes[1].k == 1);
    // an OLD file (before pin, c, feat, val) still loads
    reset();
    notes_path(file, APP_PATH_MAX);
    f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    WriteFile(f, old_file, (DWORD)strlen(old_file), &wrote, NULL);
    CloseHandle(f);
    notes_load();
    expect("an old file: the notes load, not pinned, no colour", g_nnotes == 2 && g_notes[0].pin == 0 && g_notes[0].c == 0 && g_notes[1].k == 1 && g_notes[1].done == FALSE);
    expect("an old file: feat is not known until an answer", g_feat == 0 && g_arcn == 0);
    expect("an old file: the queue loads, val 0", g_njobs == 1 && g_jobs[0].op == JOB_SET && g_jobs[0].val == 0 && strcmp(g_jobs[0].text, "text!") == 0 && g_jobs[0].flags == JF_TEXT);
    expect("an old file: the 메모장 tab", g_tab_saved == 1);
    // a job of an op this build does not know is dropped
    reset();
    f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    {
        static const char odd[] = "aimon-notes 1\nacct -\noff 0\njob 99 pcabc n0000001 0 0 1 2d\n";
        WriteFile(f, odd, (DWORD)strlen(odd), &wrote, NULL);
    }
    CloseHandle(f);
    notes_load();
    expect("an unknown op is dropped", g_njobs == 0);
}

int main(void)
{
    WCHAR file[APP_PATH_MAX];
    g_cfg.secretary_lang = 2;
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_file_cs);
    g_inited = TRUE;
    parse_checks();
    queue_checks();
    order_checks();
    archive_checks();
    call_checks();
    file_checks();
    if (notes_path(file, APP_PATH_MAX)) DeleteFileW(file);
    printf("notes data test: %d checks, %d failed\n", t_checks, t_fail);
    return t_fail ? 1 : 0;
}
