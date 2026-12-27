// aimon_alarm_trace.c - the morning-after trail of the alarms on this PC (docs/SERVER.md "알람"): which step an alarm got to.
//
// One line per step in %LOCALAPPDATA%\Aimon\alarm-trace.log (AIMON_ALARM_TRACE = another path), written by the program, the guard
// (`--alarms`) and the me repository's tools/power.py, read by tools/alarm_trace.py:
//   <ms UTC> \t <local time> \t aimon|guard|me \t <step> \t <alarm id or -> \t <fire, server clock ms, or 0> \t <k=v ... or ->
// alarm_trace() never touches the disk: it puts the line in a queue and one thread of this file writes it, so any thread may call it,
// the keyboard hook's and one about to ring too. A line is one write in append mode, so three writers never cut into each other,
// but lines can land out of order: the reader sorts by the first field. Whatever fails is dropped: no retry, no message, no result,
// since the trail must never cost a ring. No alarm's name is written.

#include "common.h"

#include <basetyps.h>
#include <objbase.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define TRACE_MAX_BYTES (256 * 1024)     // then the file becomes ".1" (the one before it goes)

#define TRACE_LINES 64                   // waiting to be written; one more is dropped

typedef struct { long long ms, fire; char step[16], id[16], detail[96]; } TraceLine;

static volatile LONG s_guard;
static volatile LONG s_state;            // 0 = not started, 1 = starting, 2 = the writer runs, 3 = it could not start
static CRITICAL_SECTION s_cs;            // the queue only, never held over a file call
static TraceLine s_q[TRACE_LINES];
static int s_first, s_count;
static HANDLE s_work, s_idle;            // something waits / all of it is written

void alarm_trace_guard(void) { InterlockedExchange(&s_guard, 1); }

static BOOL trace_path(WCHAR *out, DWORD cch)
{
    WCHAR base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"AIMON_ALARM_TRACE", out, cch);
    if (n) return n < cch;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!n || n >= MAX_PATH || n + 32 > cch) return FALSE;
    _snwprintf(out, cch, L"%ls\\Aimon", base);
    CreateDirectoryW(out, NULL);
    _snwprintf(out, cch, L"%ls\\Aimon\\alarm-trace.log", base);
    return TRUE;
}

// What the server has of the phones' trails, beside this PC's own file. The one before it stays until the new one is whole.
BOOL alarm_trace_phone(const char *text)
{
    WCHAR path[APP_PATH_MAX], to[APP_PATH_MAX + 8], tmp[APP_PATH_MAX + 16];
    DWORD len = (DWORD)strlen(text), wrote = 0;
    BOOL ok;
    HANDLE f;
    if (!trace_path(path, APP_PATH_MAX)) return FALSE;
    _snwprintf(to, APP_PATH_MAX + 8, L"%ls.phone", path);
    to[APP_PATH_MAX + 7] = 0;
    _snwprintf(tmp, APP_PATH_MAX + 16, L"%ls.phone.tmp", path);
    tmp[APP_PATH_MAX + 15] = 0;
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ok = WriteFile(f, text, len, &wrote, NULL) && wrote == len;
    CloseHandle(f);
    if (ok) ok = MoveFileExW(tmp, to, MOVEFILE_REPLACE_EXISTING);
    if (!ok) DeleteFileW(tmp);
    return ok;
}

static void trace_rotate(const WCHAR *path)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    WCHAR old[APP_PATH_MAX + 4];
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fa) && (fa.nFileSizeHigh || fa.nFileSizeLow > TRACE_MAX_BYTES)) {
        _snwprintf(old, APP_PATH_MAX + 4, L"%ls.1", path);
        old[APP_PATH_MAX + 3] = 0;
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
    }
}

// A number by hand: MinGW.org's msvcrt has no %lld, mingw-w64 refuses %I64d.
static void num_text(long long v, char out[24])
{
    char rev[24];
    unsigned long long u = v < 0 ? 0 : (unsigned long long)v;
    int n = 0, i = 0;
    do { rev[n++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u);
    while (n) out[i++] = rev[--n];
    out[i] = 0;
}

static void local_text(long long ms, char *out, size_t cch)
{
    SYSTEMTIME utc, loc;
    FILETIME ft;
    ULARGE_INTEGER u;
    u.QuadPart = (unsigned long long)ms * 10000ULL + 116444736000000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(NULL, &utc, &loc)) { snprintf(out, cch, "-"); return; }
    snprintf(out, cch, "%04u-%02u-%02u %02u:%02u:%02u", loc.wYear % 10000u, loc.wMonth % 100u, loc.wDay % 100u,
             loc.wHour % 100u, loc.wMinute % 100u, loc.wSecond % 100u);   // % : mingw-w64 sees it fits
}

static void write_line(const TraceLine *t)
{
    WCHAR path[APP_PATH_MAX];
    char line[256], ms[24], at[24], when[32];
    HANDLE f;
    DWORD wrote;
    int n;

    num_text(t->ms, ms);
    num_text(t->fire, at);
    local_text(t->ms, when, sizeof(when));
    n = snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%s\t%s\t%s\n", ms, when, s_guard ? "guard" : "aimon", t->step, t->id, at, t->detail);
    if (n <= 0 || n >= (int)sizeof(line) || !trace_path(path, APP_PATH_MAX)) return;
    trace_rotate(path);
    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, line, (DWORD)n, &wrote, NULL);
    CloseHandle(f);
}

static DWORD WINAPI writer_thread(LPVOID param)
{
    (void)param;
    for (;;) {
        TraceLine t;
        BOOL have;
        EnterCriticalSection(&s_cs);
        have = s_count > 0;
        if (have) {
            t = s_q[s_first];
            s_first = (s_first + 1) % TRACE_LINES;
            --s_count;
        } else SetEvent(s_idle);
        LeaveCriticalSection(&s_cs);
        if (have) write_line(&t);
        else WaitForSingleObject(s_work, INFINITE);
    }
    return 0;
}

// The writer starts with the first line and ends with the process.
static BOOL writer_ready(void)
{
    int i;
    if (InterlockedCompareExchange(&s_state, 1, 0) == 0) {
        HANDLE t = NULL;
        InitializeCriticalSection(&s_cs);
        s_work = CreateEventW(NULL, FALSE, FALSE, NULL);
        s_idle = CreateEventW(NULL, TRUE, TRUE, NULL);
        if (s_work && s_idle) t = CreateThread(NULL, 0, writer_thread, NULL, 0, NULL);
        InterlockedExchange(&s_state, t ? 2 : 3);
        if (t) CloseHandle(t);
    }
    for (i = 0; s_state == 1 && i < 20; ++i) Sleep(1);   // another thread is starting it
    return s_state == 2;
}

// `now_ms`: the caller's clock (this PC's, UTC). `fmt` NULL = no detail.
void alarm_trace(long long now_ms, const char *step, const char *id, long long fire, const char *fmt, ...)
{
    TraceLine t;
    char *c;

    ZeroMemory(&t, sizeof(t));
    t.ms = now_ms;
    t.fire = fire;
    lstrcpynA(t.step, step, sizeof(t.step));
    lstrcpynA(t.id, id && id[0] ? id : "-", sizeof(t.id));
    for (c = t.id; *c; ++c) if ((unsigned char)*c < 0x21) *c = '_';   // a field never holds the separators
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        _vsnprintf(t.detail, sizeof(t.detail) - 1, fmt, ap);
        va_end(ap);
    }
    if (!t.detail[0]) t.detail[0] = '-';
    if (!writer_ready()) return;
    EnterCriticalSection(&s_cs);
    if (s_count < TRACE_LINES) {
        s_q[(s_first + s_count++) % TRACE_LINES] = t;
        ResetEvent(s_idle);
        SetEvent(s_work);
    }
    LeaveCriticalSection(&s_cs);
}

// Waits at most `ms` for the lines so far (at quit, and in the tests). TRUE = all of them were tried.
BOOL alarm_trace_flush(DWORD ms)
{
    return s_state != 2 || WaitForSingleObject(s_idle, ms) == WAIT_OBJECT_0;
}

// The PC goes to sleep or woke (input.c on the hook's thread, the guard's window). The line of a sleep may land after the wake,
// with the time it had.
void alarm_trace_power(BOOL resume)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    if (!g_cfg.module_alarm) return;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    alarm_trace((long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL), resume ? "resume" : "suspend", NULL, 0, NULL);
}

// ---------------------------------------------------------------------------
// The default output's volume, once a ring sounds. PlaySoundW says TRUE with the speakers muted or no speakers at all, so this
// is what tells "it rang" from "it could be heard". MinGW.org has no endpointvolume.h: the interfaces by their vtables.

static const GUID AT_CLSID_MMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID AT_IID_IMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID AT_IID_IAudioEndpointVolume = {0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};

typedef struct AtEnumerator AtEnumerator;
typedef struct AtDevice AtDevice;
typedef struct AtVolume AtVolume;
struct AtEnumerator {
    const struct {
        HRESULT (WINAPI *QueryInterface)(AtEnumerator *, REFIID, void **);
        ULONG (WINAPI *AddRef)(AtEnumerator *);
        ULONG (WINAPI *Release)(AtEnumerator *);
        HRESULT (WINAPI *EnumAudioEndpoints)(AtEnumerator *, int, DWORD, void **);
        HRESULT (WINAPI *GetDefaultAudioEndpoint)(AtEnumerator *, int flow, int role, AtDevice **device);
    } *v;
};
struct AtDevice {
    const struct {
        HRESULT (WINAPI *QueryInterface)(AtDevice *, REFIID, void **);
        ULONG (WINAPI *AddRef)(AtDevice *);
        ULONG (WINAPI *Release)(AtDevice *);
        HRESULT (WINAPI *Activate)(AtDevice *, REFIID, DWORD, void *, void **);
    } *v;
};
struct AtVolume {
    const struct {
        HRESULT (WINAPI *QueryInterface)(AtVolume *, REFIID, void **);
        ULONG (WINAPI *AddRef)(AtVolume *);
        ULONG (WINAPI *Release)(AtVolume *);
        HRESULT (WINAPI *RegisterControlChangeNotify)(AtVolume *, void *);
        HRESULT (WINAPI *UnregisterControlChangeNotify)(AtVolume *, void *);
        HRESULT (WINAPI *GetChannelCount)(AtVolume *, UINT *);
        HRESULT (WINAPI *SetMasterVolumeLevel)(AtVolume *, float, const GUID *);
        HRESULT (WINAPI *SetMasterVolumeLevelScalar)(AtVolume *, float, const GUID *);
        HRESULT (WINAPI *GetMasterVolumeLevel)(AtVolume *, float *);
        HRESULT (WINAPI *GetMasterVolumeLevelScalar)(AtVolume *, float *);
        HRESULT (WINAPI *SetChannelVolumeLevel)(AtVolume *, UINT, float, const GUID *);
        HRESULT (WINAPI *SetChannelVolumeLevelScalar)(AtVolume *, UINT, float, const GUID *);
        HRESULT (WINAPI *GetChannelVolumeLevel)(AtVolume *, UINT, float *);
        HRESULT (WINAPI *GetChannelVolumeLevelScalar)(AtVolume *, UINT, float *);
        HRESULT (WINAPI *SetMute)(AtVolume *, BOOL, const GUID *);
        HRESULT (WINAPI *GetMute)(AtVolume *, BOOL *);
    } *v;
};

static HRESULT volume_read(int *pct, BOOL *mute)
{
    AtEnumerator *en = NULL;
    AtDevice *dev = NULL;
    AtVolume *vol = NULL;
    float level = 0;
    HRESULT hr = CoCreateInstance(&AT_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &AT_IID_IMMDeviceEnumerator, (void **)&en);
    if (FAILED(hr) || !en) return FAILED(hr) ? hr : E_FAIL;
    hr = en->v->GetDefaultAudioEndpoint(en, 0 /* eRender */, 0 /* eConsole, what PlaySoundW uses */, &dev);
    if (SUCCEEDED(hr) && dev) {
        hr = dev->v->Activate(dev, &AT_IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&vol);
        if (SUCCEEDED(hr) && vol) {
            hr = vol->v->GetMasterVolumeLevelScalar(vol, &level);
            if (SUCCEEDED(hr)) hr = vol->v->GetMute(vol, mute);
            vol->v->Release(vol);
        }
        dev->v->Release(dev);
    }
    en->v->Release(en);
    *pct = (int)(level * 100 + 0.5f);
    return hr;
}

typedef struct { long long now, fire; char id[16]; } VolumeJob;

static DWORD WINAPI volume_thread(LPVOID param)
{
    VolumeJob *j = (VolumeJob *)param;
    int pct = 0;
    BOOL mute = FALSE;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        hr = volume_read(&pct, &mute);
        CoUninitialize();
    }
    if (SUCCEEDED(hr)) alarm_trace(j->now, "volume", j->id, j->fire, "pct=%d mute=%d", pct, mute ? 1 : 0);
    else alarm_trace(j->now, "volume", j->id, j->fire, "err=%08lx", (unsigned long)hr);   // 80070490 = no output device
    free(j);
    return 0;
}

// The ring goes on while a thread asks: an audio service that hangs holds up nothing but this line.
void alarm_trace_volume(long long now_ms, const char *id, long long fire)
{
    HANDLE t;
    VolumeJob *j = (VolumeJob *)malloc(sizeof(*j));
    if (!j) return;
    j->now = now_ms;
    j->fire = fire;
    lstrcpynA(j->id, id, sizeof(j->id));
    t = CreateThread(NULL, 0, volume_thread, j, 0, NULL);
    if (t) CloseHandle(t); else free(j);
}
