// replay_probe.c - do keys a low-level hook held back and sent again reach a
// window before the key that came after them (make replayprobe)?
// usage: replay_probe [rounds]   (default 200 per path)
// The rule the held keys of input.c rest on (keys_replay, HISTORY section 5):
// a held key sent again with one SendInput from the hook's own thread reaches
// the app before any key that passes the hook after it was held. Aimon's own
// hook skips injected keys, so it cannot be driven; this repeats the same steps
// with a hook of its own, on a thread of its own as in Aimon (the window that
// takes the keys is on another thread, as an app is):
//   hook path:    F13 is held; when F14 comes, the hook sends F13 again and
//                 lets F14 pass (keys_replay(KH_OTHER_KEY)).
//   message path: F13 is held and sent again from a posted message, outside
//                 any hook call (the focus answer, keys_answer), while F14
//                 comes at about the same moment. If F14 reaches the hook
//                 first it sends F13 again itself, as in the hook path.
// In both the window must get F13 down, F13 up, F14 down, F14 up.
// Its own window takes the keys, so it needs the foreground. It asks for it
// only when nobody has touched the PC for IDLE_MS, and sends nothing when it
// does not get it (a locked PC, a full-screen app): it says so and exits 2.
// It stops at the first real key and when its window is no longer in front:
// a press goes out only while the window is in front, a release always
// follows its press, and held keys go out only as a press with its release.
// The keys are F13 and F14, which no app acts on, sent with SendInput for
// about two seconds; the window that was in front gets the foreground back.
// Exit 0 = every round in order, 1 = some were not, 2 = not measured (or not
// every round arrived), 3 = the probe could not set itself up.
#define _WIN32_WINNT 0x0601
#define WINVER 0x0601
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIG_DRV 0x52504431u  // the driver's keys
#define SIG_RPL 0x52504432u  // the held keys, sent again
#define TM_REPLAY (WM_APP + 2)  // to the hook thread: wParam = round, lParam = tries
#define MAX_EV 8
#define ROUND_WAIT_MS 400
#define MAX_INCOMPLETE 5
#define REPLAY_TRIES 5000    // the driver's keys may still be on their way to the hook
#define IDLE_MS 30000        // the PC counts as free after this long without input

typedef struct { BYTE vk; BYTE up; } Ev;

static CRITICAL_SECTION s_cs;    // guards the round's state below
static int s_round;              // a posted replay of an older round is dropped
static INPUT s_held[MAX_EV];
static int s_held_n;
static Ev s_pass[MAX_EV];        // what passed the hook, in order
static int s_pass_n;
static Ev s_got[MAX_EV];         // what the window received, in order
static int s_got_n;
static int s_sent_by;            // who sent the held keys again: 1 = hook, 2 = message

static HHOOK s_hook;
static HWND s_wnd;
static HANDLE s_round_done, s_hook_ready;
static DWORD s_hook_tid;
static LONG s_lost;              // 1 = the window is no longer in front, 2 = a real key came
static int s_rounds[2], s_ok[2], s_bad[2], s_incomplete[2], s_by_message;
static int s_shown;

static void note(Ev *log, int *n, UINT vk, BOOL up)
{
    if (*n < MAX_EV) {
        log[*n].vk = (BYTE)vk;
        log[*n].up = up ? 1 : 0;
        ++*n;
    }
}

// As keys_replay does: empty the queue first, then one SendInput. Only a press
// with its release goes out, and only to the probe's own window.
static void replay(int by)
{
    INPUT out[2];
    int n;

    EnterCriticalSection(&s_cs);
    n = s_held_n;
    s_held_n = 0;
    if (n == 2) {
        memcpy(out, s_held, sizeof(out));
        s_sent_by = by;
    }
    LeaveCriticalSection(&s_cs);
    if (n != 2)
        return;
    if (GetForegroundWindow() != s_wnd) {
        InterlockedCompareExchange(&s_lost, 1, 0);
        return;
    }
    SendInput(2, out, sizeof(out[0]));
}

static LRESULT CALLBACK ll_proc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)lp;
        BOOL up = wp == WM_KEYUP || wp == WM_SYSKEYUP;

        if (!(k->flags & LLKHF_INJECTED)) {
            InterlockedExchange(&s_lost, 2);  // someone is at the keyboard
        } else if (k->dwExtraInfo == SIG_DRV && k->vkCode == VK_F13) {
            EnterCriticalSection(&s_cs);
            if (s_held_n < MAX_EV) {
                INPUT *in = &s_held[s_held_n++];

                ZeroMemory(in, sizeof(*in));
                in->type = INPUT_KEYBOARD;
                in->ki.wVk = (WORD)k->vkCode;
                in->ki.wScan = (WORD)k->scanCode;
                in->ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
                in->ki.dwExtraInfo = SIG_RPL;
            }
            LeaveCriticalSection(&s_cs);
            return 1;
        } else if (k->dwExtraInfo == SIG_DRV && k->vkCode == VK_F14) {
            if (!up)
                replay(1);
            EnterCriticalSection(&s_cs);
            note(s_pass, &s_pass_n, VK_F14, up);
            LeaveCriticalSection(&s_cs);
        } else if (k->dwExtraInfo == SIG_RPL) {
            EnterCriticalSection(&s_cs);
            note(s_pass, &s_pass_n, k->vkCode, up);
            LeaveCriticalSection(&s_cs);
        }
    }
    return CallNextHookEx(s_hook, code, wp, lp);
}

// The hook's thread, as Aimon's input thread: the hook calls and the posted
// replay both run here, one at a time.
static DWORD WINAPI hook_thread(void *arg)
{
    MSG msg;

    (void)arg;
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);  // makes the queue
    s_hook = SetWindowsHookExW(WH_KEYBOARD_LL, ll_proc, GetModuleHandleW(NULL), 0);
    SetEvent(s_hook_ready);
    if (!s_hook)
        return 1;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        int held, round, sent;

        if (msg.message != TM_REPLAY)
            continue;
        EnterCriticalSection(&s_cs);
        held = s_held_n;
        round = s_round;
        sent = s_sent_by;
        LeaveCriticalSection(&s_cs);
        if ((int)msg.wParam != round || sent)
            continue;  // that round is over, or the hook already sent them
        if (held < 2 && msg.lParam < REPLAY_TRIES)
            PostThreadMessageW(GetCurrentThreadId(), TM_REPLAY, msg.wParam,
                               msg.lParam + 1);
        else
            replay(2);
    }
    UnhookWindowsHookEx(s_hook);
    s_hook = NULL;
    return 0;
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

    EnterCriticalSection(&s_cs);
    ++s_rounds[path];
    if (!complete || s_got_n != 4) {
        ++s_incomplete[path];
    } else {
        if (path == 1 && s_sent_by == 2)
            ++s_by_message;
        if (memcmp(s_got, want, sizeof(want)) == 0) {
            ++s_ok[path];
        } else {
            ++s_bad[path];
            if (s_shown < 3) {
                ++s_shown;
                printf("  round %d of the %s path is out of order (held keys sent by the %s)\n",
                       s_rounds[path], path == 0 ? "hook" : "message",
                       s_sent_by == 2 ? "message" : "hook");
                print_log("passed the hook", s_pass, s_pass_n);
                print_log("the window got ", s_got, s_got_n);
            }
        }
    }
    LeaveCriticalSection(&s_cs);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_KEYDOWN:
    case WM_KEYUP:
        if (wp == VK_F13 || wp == VK_F14) {
            EnterCriticalSection(&s_cs);
            note(s_got, &s_got_n, (UINT)wp, msg == WM_KEYUP);
            if (s_got_n == 4)
                SetEvent(s_round_done);
            LeaveCriticalSection(&s_cs);
            return 0;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void send_key(WORD vk, BOOL up)
{
    INPUT in;

    ZeroMemory(&in, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    in.ki.dwExtraInfo = SIG_DRV;
    SendInput(1, &in, sizeof(in));
}

// A press with its release. The press goes out only while the probe's window is
// in front and nobody is typing; the release then always follows.
static BOOL tap(WORD vk)
{
    if (InterlockedCompareExchange(&s_lost, 0, 0))
        return FALSE;
    if (GetForegroundWindow() != s_wnd) {
        InterlockedCompareExchange(&s_lost, 1, 0);
        return FALSE;
    }
    send_key(vk, FALSE);
    send_key(vk, TRUE);
    return TRUE;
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
    int path, r, stop = 0;

    for (path = 0; path < 2 && !stop; ++path) {
        for (r = 0; r < rounds; ++r) {
            DWORD wait;
            int round;

            if (s_incomplete[path] >= MAX_INCOMPLETE) {
                stop = 1;
                break;
            }
            EnterCriticalSection(&s_cs);
            round = ++s_round;
            s_held_n = s_pass_n = s_got_n = 0;
            s_sent_by = 0;
            ResetEvent(s_round_done);
            LeaveCriticalSection(&s_cs);

            if (!tap(VK_F13)) {
                stop = 1;
                break;
            }
            if (path == 0) {
                spin_us((r % 8) * 250);
            } else {
                PostThreadMessageW(s_hook_tid, TM_REPLAY, (WPARAM)round, 0);
                spin_us((r % 16) * 50);
            }
            if (!tap(VK_F14)) {
                stop = 1;
                break;
            }
            wait = WaitForSingleObject(s_round_done, ROUND_WAIT_MS);
            tally(path, wait == WAIT_OBJECT_0);
            if (wait != WAIT_OBJECT_0)
                Sleep(ROUND_WAIT_MS);  // what is late arrives before the next round
        }
    }
    PostMessageW(s_wnd, WM_CLOSE, 0, 0);
    return (DWORD)stop;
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

static void end_hook_thread(HANDLE th)
{
    if (!th)
        return;
    PostThreadMessageW(s_hook_tid, WM_QUIT, 0, 0);
    if (WaitForSingleObject(th, 2000) != WAIT_OBJECT_0 && s_hook)
        UnhookWindowsHookEx(s_hook);
    CloseHandle(th);
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 200;
    WNDCLASSW wc;
    HWND prev;
    HANDLE th, hook_th;
    MSG msg;
    DWORD t0, stop = 0;
    LASTINPUTINFO last;
    LONG lost;

    if (rounds < 1 || rounds > 2000)
        rounds = 200;
    last.cbSize = sizeof(last);
    if (GetLastInputInfo(&last) &&
        (DWORD)(GetTickCount() - last.dwTime) < IDLE_MS) {
        printf("not measured: the PC is in use (last input %lu ms ago); nothing was sent\n",
               (unsigned long)(DWORD)(GetTickCount() - last.dwTime));
        return 2;
    }
    InitializeCriticalSection(&s_cs);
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
    s_hook_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s_round_done || !s_hook_ready) {
        DestroyWindow(s_wnd);
        return 3;
    }
    hook_th = CreateThread(NULL, 0, hook_thread, NULL, 0, &s_hook_tid);
    if (!hook_th || WaitForSingleObject(s_hook_ready, 2000) != WAIT_OBJECT_0 ||
        !s_hook) {
        end_hook_thread(hook_th);
        DestroyWindow(s_wnd);
        return 3;
    }
    th = CreateThread(NULL, 0, driver, (void *)(INT_PTR)rounds, 0, NULL);
    if (!th) {
        end_hook_thread(hook_th);
        DestroyWindow(s_wnd);
        return 3;
    }
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    InterlockedCompareExchange(&s_lost, 1, 0);  // the window is gone: the driver stops
    if (WaitForSingleObject(th, 2 * ROUND_WAIT_MS + 2000) == WAIT_OBJECT_0)
        GetExitCodeThread(th, &stop);
    else
        stop = 1;
    CloseHandle(th);
    end_hook_thread(hook_th);
    if (prev && IsWindow(prev))
        SetForegroundWindow(prev);

    printf("hook path:    %d rounds, %d in order (F13 before F14), %d out of order, %d incomplete\n",
           s_rounds[0], s_ok[0], s_bad[0], s_incomplete[0]);
    printf("message path: %d rounds, %d in order, %d out of order, %d incomplete "
           "(the message sent the held keys in %d, the hook in the rest)\n",
           s_rounds[1], s_ok[1], s_bad[1], s_incomplete[1], s_by_message);
    lost = InterlockedCompareExchange(&s_lost, 0, 0);
    if (stop && lost == 2)
        printf("stopped early: a real key came; nothing more was sent\n");
    else if (stop)
        printf("stopped early: the window lost the foreground or keys stopped arriving\n");
    if (s_bad[0] + s_bad[1])
        return 1;
    return s_ok[0] && s_ok[1] && !stop && !s_incomplete[0] && !s_incomplete[1] ? 0 : 2;
}
