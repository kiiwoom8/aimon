// replay_probe.c - do keys a low-level hook held back and sent again reach a
// window in the order they passed the hook (make replayprobe)?
// usage: replay_probe [rounds]   (default 200 per path)
// The rule the held keys of input.c rest on (keys_replay, HISTORY section 5):
// a held key sent again with one SendInput from the hook's own thread reaches
// the app before the key that is passing the hook right now, and a key that
// passes the hook later arrives later. Aimon's own hook skips injected keys,
// so it cannot be driven; this measures the same steps with a hook of its own:
//   hook path:    F13 is held; when F14 comes, the hook sends F13 again and
//                 lets F14 pass (keys_replay(KH_OTHER_KEY)). The window must
//                 get F13 before F14.
//   message path: F13 is held and sent again from a posted message, outside
//                 any hook call (keys_answer), while F14 comes at about the
//                 same moment. The window must get them in the order they
//                 passed the hook, whichever that was.
// Its own window takes the keys, so it needs the foreground. It asks for it
// only when nobody has touched the PC for IDLE_MS, and sends nothing when it
// does not get it (a locked PC, a full-screen app): it says so and exits 2.
// The keys are F13 and F14, which no app acts on, sent with SendInput for
// about two seconds; the window that was in front gets the foreground back.
// Exit 0 = every round in order, 1 = some were not.
#define _WIN32_WINNT 0x0601
#define WINVER 0x0601
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIG_DRV 0x52504431u  // the driver's keys
#define SIG_RPL 0x52504432u  // the held keys, sent again
#define WM_PROBE_ROUND  (WM_APP + 1)  // wParam = path: a round starts
#define WM_PROBE_REPLAY (WM_APP + 2)  // send the held keys again (message path)
#define WM_PROBE_END    (WM_APP + 3)  // wParam = path, lParam = 1 if all arrived
#define MAX_EV 8
#define ROUND_WAIT_MS 400
#define MAX_INCOMPLETE 5
#define IDLE_MS 30000        // the PC counts as free after this long without input

typedef struct { BYTE vk; BYTE up; } Ev;

static HHOOK s_hook;
static HWND s_wnd;
static HANDLE s_round_done;
static int s_path;               // 0 = hook path, 1 = message path
static INPUT s_held[MAX_EV];
static int s_held_n;
static Ev s_pass[MAX_EV];        // what passed the hook, in order
static int s_pass_n;
static Ev s_got[MAX_EV];         // what the window received, in order
static int s_got_n;
static int s_rounds[2], s_ok[2], s_bad[2], s_incomplete[2], s_passing_first;
static int s_shown;

static void note(Ev *log, int *n, UINT vk, BOOL up)
{
    if (*n < MAX_EV) {
        log[*n].vk = (BYTE)vk;
        log[*n].up = up ? 1 : 0;
        ++*n;
    }
}

// As keys_replay does: empty the queue first, then one SendInput.
static void replay(void)
{
    INPUT out[MAX_EV];
    int n = s_held_n;

    if (!n)
        return;
    memcpy(out, s_held, (size_t)n * sizeof(out[0]));
    s_held_n = 0;
    SendInput((UINT)n, out, sizeof(out[0]));
}

static LRESULT CALLBACK ll_proc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)lp;
        BOOL up = wp == WM_KEYUP || wp == WM_SYSKEYUP;

        if (k->dwExtraInfo == SIG_DRV && k->vkCode == VK_F13) {
            if (s_held_n < MAX_EV) {
                INPUT *in = &s_held[s_held_n++];

                ZeroMemory(in, sizeof(*in));
                in->type = INPUT_KEYBOARD;
                in->ki.wVk = (WORD)k->vkCode;
                in->ki.wScan = (WORD)k->scanCode;
                in->ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
                in->ki.dwExtraInfo = SIG_RPL;
            }
            return 1;
        }
        if (k->dwExtraInfo == SIG_DRV && k->vkCode == VK_F14) {
            if (!up && s_path == 0)
                replay();
            note(s_pass, &s_pass_n, VK_F14, up);
        } else if (k->dwExtraInfo == SIG_RPL) {
            note(s_pass, &s_pass_n, k->vkCode, up);
        }
    }
    return CallNextHookEx(s_hook, code, wp, lp);
}

static void print_log(const char *name, const Ev *log, int n)
{
    int i;

    printf("    %s:", name);
    for (i = 0; i < n; ++i)
        printf(" F%d%s", log[i].vk == VK_F13 ? 13 : 14, log[i].up ? "up" : "down");
    printf("\n");
}

static void tally(int path, BOOL complete)
{
    static const Ev want[4] = {{VK_F13, 0}, {VK_F13, 1}, {VK_F14, 0}, {VK_F14, 1}};
    BOOL ok;

    ++s_rounds[path];
    if (!complete || s_got_n != 4) {
        ++s_incomplete[path];
        return;
    }
    if (path == 0) {
        ok = memcmp(s_got, want, sizeof(want)) == 0;
    } else {
        ok = s_pass_n == 4 && memcmp(s_got, s_pass, 4 * sizeof(Ev)) == 0;
        if (s_pass_n && s_pass[0].vk == VK_F14)
            ++s_passing_first;
    }
    if (ok) {
        ++s_ok[path];
    } else {
        ++s_bad[path];
        if (s_shown < 3) {
            ++s_shown;
            printf("  round %d of the %s path differs\n", s_rounds[path],
                   path == 0 ? "hook" : "message");
            print_log("passed the hook", s_pass, s_pass_n);
            print_log("the window got ", s_got, s_got_n);
        }
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_KEYDOWN:
    case WM_KEYUP:
        if (wp == VK_F13 || wp == VK_F14) {
            note(s_got, &s_got_n, (UINT)wp, msg == WM_KEYUP);
            if (s_got_n == 4)
                SetEvent(s_round_done);
            return 0;
        }
        break;
    case WM_PROBE_ROUND:
        s_path = (int)wp;
        s_held_n = s_pass_n = s_got_n = 0;
        ResetEvent(s_round_done);
        return 0;
    case WM_PROBE_REPLAY:
        // The driver's keys may still be on their way to the hook.
        if (s_held_n < 2 && wp < 5000)
            PostMessageW(hwnd, WM_PROBE_REPLAY, wp + 1, 0);
        else
            replay();
        return 0;
    case WM_PROBE_END:
        tally((int)wp, lp != 0);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void key(WORD vk, BOOL up)
{
    INPUT in;

    ZeroMemory(&in, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    in.ki.dwExtraInfo = SIG_DRV;
    SendInput(1, &in, sizeof(in));
}

// A short busy wait: Sleep is too coarse to move the two sends against each other.
static void spin_us(int us)
{
    LARGE_INTEGER f, a, b;

    if (us <= 0)
        return;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    do {
        QueryPerformanceCounter(&b);
    } while ((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart < us);
}

static DWORD WINAPI driver(void *arg)
{
    int rounds = (int)(INT_PTR)arg;
    int path, r, lost = 0;

    for (path = 0; path < 2 && !lost; ++path) {
        for (r = 0; r < rounds; ++r) {
            DWORD wait;

            if (GetForegroundWindow() != s_wnd ||
                s_incomplete[path] >= MAX_INCOMPLETE) {
                lost = 1;
                break;
            }
            SendMessageW(s_wnd, WM_PROBE_ROUND, (WPARAM)path, 0);
            key(VK_F13, FALSE);
            key(VK_F13, TRUE);
            if (path == 0) {
                spin_us((r % 8) * 250);
                key(VK_F14, FALSE);
                key(VK_F14, TRUE);
            } else if (r & 1) {
                // The passing key first, the replay right behind it.
                key(VK_F14, FALSE);
                PostMessageW(s_wnd, WM_PROBE_REPLAY, 0, 0);
                spin_us((r % 8) * 50);
                key(VK_F14, TRUE);
            } else {
                PostMessageW(s_wnd, WM_PROBE_REPLAY, 0, 0);
                spin_us((r % 16) * 50);
                key(VK_F14, FALSE);
                key(VK_F14, TRUE);
            }
            wait = WaitForSingleObject(s_round_done, ROUND_WAIT_MS);
            SendMessageW(s_wnd, WM_PROBE_END, (WPARAM)path,
                         wait == WAIT_OBJECT_0);
        }
    }
    PostMessageW(s_wnd, WM_CLOSE, 0, 0);
    return (DWORD)lost;
}

// Windows keeps a background program from taking the foreground; joining the
// input of the thread that has it, for this one call, lifts that.
static void take_foreground(HWND wnd)
{
    HWND fg = GetForegroundWindow();
    DWORD me = GetCurrentThreadId();
    DWORD other = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    BOOL joined = other && other != me && AttachThreadInput(me, other, TRUE);

    SetForegroundWindow(wnd);
    if (joined)
        AttachThreadInput(me, other, FALSE);
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 200;
    WNDCLASSW wc;
    HWND prev;
    HANDLE th;
    MSG msg;
    DWORD t0, lost = 0;
    LASTINPUTINFO last;
    int bad;

    if (rounds < 1 || rounds > 2000)
        rounds = 200;
    last.cbSize = sizeof(last);
    if (GetLastInputInfo(&last) &&
        (DWORD)(GetTickCount() - last.dwTime) < IDLE_MS) {
        printf("not measured: the PC is in use (last input %lu ms ago); nothing was sent\n",
               (unsigned long)(DWORD)(GetTickCount() - last.dwTime));
        return 2;
    }
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"AimonReplayProbe";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    if (!RegisterClassW(&wc))
        return 3;
    prev = GetForegroundWindow();
    s_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName,
                            L"Aimon replay probe (closes by itself)",
                            WS_POPUP | WS_CAPTION, 40, 40, 380, 80,
                            NULL, NULL, wc.hInstance, NULL);
    if (!s_wnd)
        return 3;
    ShowWindow(s_wnd, SW_SHOWNORMAL);
    take_foreground(s_wnd);
    t0 = GetTickCount();
    while ((DWORD)(GetTickCount() - t0) < 300) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
    if (GetForegroundWindow() != s_wnd) {
        printf("not measured: the probe's window did not get the foreground "
               "(the PC is locked, or the window in front keeps it); nothing was sent\n");
        DestroyWindow(s_wnd);
        return 2;
    }
    SetFocus(s_wnd);
    s_round_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hook = SetWindowsHookExW(WH_KEYBOARD_LL, ll_proc, wc.hInstance, 0);
    if (!s_round_done || !s_hook) {
        DestroyWindow(s_wnd);
        return 3;
    }
    th = CreateThread(NULL, 0, driver, (void *)(INT_PTR)rounds, 0, NULL);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (th) {
        WaitForSingleObject(th, 2000);
        GetExitCodeThread(th, &lost);
        CloseHandle(th);
    }
    UnhookWindowsHookEx(s_hook);
    if (prev && IsWindow(prev))
        SetForegroundWindow(prev);

    printf("hook path:    %d rounds, %d in order (F13 before F14), %d out of order, %d incomplete\n",
           s_rounds[0], s_ok[0], s_bad[0], s_incomplete[0]);
    printf("message path: %d rounds, %d in the order they passed the hook, %d not, %d incomplete "
           "(the passing key was first through the hook in %d)\n",
           s_rounds[1], s_ok[1], s_bad[1], s_incomplete[1], s_passing_first);
    if (lost)
        printf("stopped early: the window lost the foreground or keys stopped arriving\n");
    bad = s_bad[0] + s_bad[1];
    if (bad)
        return 1;
    return s_ok[0] && s_ok[1] && !lost ? 0 : 2;
}
