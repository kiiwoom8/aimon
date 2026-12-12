// recorder.c - Aimon's screen recording module ([modules] record, README "Screen recording").
//
// record_hotkey (Ctrl+Alt+R) starts a recording or stops the running one. What it records is the
// user's choice (record_mode, or the menu it opens with record_mode = ask):
//   screen - the monitor under the pointer, with every window on it;
//   window - the window that was in front when the hotkey was pressed, alone (PrintWindow, so a
//            window over it does not show); the video keeps that window's first size;
//   aimon  - only Tailmon, on chroma green (#00FF00) for keying out in an editor, on the monitor
//            she is on: her own picture from secretary.c (recorder_pet_frame), nothing behind her.
//   audio  - sound only, an .m4a (the voice: no picture).
// The video is an H.264 MP4 at record_fps with the sound the PC plays (record_audio, WASAPI
// loopback, AAC) and the microphone (record_mic, record_mic_gain, WASAPI capture: one mixed track,
// or two with record_tracks = split), saved to record_folder (default Videos\Aimon).
// Sound is placed by recmix.h: one clock (QPC) for the first frame, every packet put where its
// device stamped it, gaps filled with zeros, a drifting device corrected one sample at a time.
//
// Media Foundation and WASAPI are declared here by hand and loaded at run time: MinGW.org has no
// headers for them, and a Windows without Media Foundation (N editions without the Media Feature
// Pack) only loses this module. Vtable orders and GUIDs are those of the Windows SDK headers.
//
// Threads: the UI thread starts and stops a recording and owns the menu and the indicator; the
// capture thread owns the sink writer (set up, video frames, finalize); the sound thread reads
// the loopback stream and writes the audio samples (the writer is shared under a lock). The pet's
// pictures arrive on the UI thread under their own lock. One recording at a time.
#include "common.h"
#include "aimon_text.h"
#include "recmix.h"

#include <objbase.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#ifndef CAPTUREBLT
#define CAPTUREBLT 0x40000000
#endif
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
#ifndef CURSOR_SHOWING
#define CURSOR_SHOWING 0x00000001
#endif
#ifndef CSIDL_MYVIDEO
#define CSIDL_MYVIDEO 0x000e
#endif
#ifndef CSIDL_FLAG_CREATE
#define CSIDL_FLAG_CREATE 0x8000
#endif

#define REC_MAX_W 3840            // larger sources are scaled down to fit (the H.264 encoder's
#define REC_MAX_H 2160            // limits are near 4096 x 2304)
#define REC_GREEN RGB(0, 255, 0)  // aimon mode's background
#define IND_CLASS L"AimonRecordIndicator"

// ---------------------------------------------------------------------------
// Media Foundation, by hand

typedef struct MfAttrsVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    void *GetItem, *GetItemType, *CompareItem, *Compare, *GetUINT32, *GetUINT64, *GetDouble, *GetGUID,
         *GetStringLength, *GetString, *GetAllocatedString, *GetBlobSize, *GetBlob, *GetAllocatedBlob,
         *GetUnknown, *SetItem, *DeleteItem, *DeleteAllItems;
    HRESULT (WINAPI *SetUINT32)(void *, const GUID *, UINT32);
    HRESULT (WINAPI *SetUINT64)(void *, const GUID *, UINT64);
    void *SetDouble;
    HRESULT (WINAPI *SetGUID)(void *, const GUID *, const GUID *);
    void *SetString, *SetBlob, *SetUnknown, *LockStore, *UnlockStore, *GetCount, *GetItemByIndex,
         *CopyAllItems;
} MfAttrsVtbl;
typedef struct { const MfAttrsVtbl *v; } MfAttrs;   // IMFAttributes, IMFMediaType

typedef struct MfSampleVtbl {
    MfAttrsVtbl a;
    void *GetSampleFlags, *SetSampleFlags, *GetSampleTime;
    HRESULT (WINAPI *SetSampleTime)(void *, LONGLONG);
    void *GetSampleDuration;
    HRESULT (WINAPI *SetSampleDuration)(void *, LONGLONG);
    void *GetBufferCount, *GetBufferByIndex, *ConvertToContiguousBuffer;
    HRESULT (WINAPI *AddBuffer)(void *, void *);
    void *RemoveBufferByIndex, *RemoveAllBuffers, *GetTotalLength, *CopyToBuffer;
} MfSampleVtbl;
typedef struct { const MfSampleVtbl *v; } MfSample;

typedef struct MfBufferVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Lock)(void *, BYTE **, DWORD *, DWORD *);
    HRESULT (WINAPI *Unlock)(void *);
    void *GetCurrentLength;
    HRESULT (WINAPI *SetCurrentLength)(void *, DWORD);
    void *GetMaxLength;
} MfBufferVtbl;
typedef struct { const MfBufferVtbl *v; } MfBuffer;

typedef struct MfWriterVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *AddStream)(void *, void *, DWORD *);
    HRESULT (WINAPI *SetInputMediaType)(void *, DWORD, void *, void *);
    HRESULT (WINAPI *BeginWriting)(void *);
    HRESULT (WINAPI *WriteSample)(void *, DWORD, void *);
    void *SendStreamTick, *PlaceMarker, *NotifyEndOfSegment, *Flush;
    HRESULT (WINAPI *Finalize)(void *);
    void *GetServiceForStream, *GetStatistics;
} MfWriterVtbl;
typedef struct { const MfWriterVtbl *v; } MfWriter;

typedef HRESULT (WINAPI *MFStartupFn)(ULONG, DWORD);
typedef HRESULT (WINAPI *MFShutdownFn)(void);
typedef HRESULT (WINAPI *MFCreateMediaTypeFn)(MfAttrs **);
typedef HRESULT (WINAPI *MFCreateAttributesFn)(MfAttrs **, UINT32);
typedef HRESULT (WINAPI *MFCreateSampleFn)(MfSample **);
typedef HRESULT (WINAPI *MFCreateMemoryBufferFn)(DWORD, MfBuffer **);
typedef HRESULT (WINAPI *MFCreateSinkWriterFromURLFn)(const WCHAR *, void *, void *, MfWriter **);

static MFStartupFn mf_startup;
static MFShutdownFn mf_shutdown;
static MFCreateMediaTypeFn mf_media_type;
static MFCreateAttributesFn mf_attributes;
static MFCreateSampleFn mf_sample;
static MFCreateMemoryBufferFn mf_buffer;
static MFCreateSinkWriterFromURLFn mf_writer;

#define MF_VERSION_70 0x00020070   // MF_SDK_VERSION 2, MF_API_VERSION 0x70 (Windows 7)

static const GUID G_MT_MAJOR_TYPE = {0x48eba18e, 0xf8c9, 0x4687, {0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f}};
static const GUID G_MT_SUBTYPE = {0xf7e34c9a, 0x42e8, 0x4714, {0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5}};
static const GUID G_MT_AVG_BITRATE = {0x20332624, 0xfb0d, 0x4d9e, {0xbd, 0x0d, 0xcb, 0xf6, 0x78, 0x6c, 0x10, 0x2e}};
static const GUID G_MT_INTERLACE_MODE = {0xe2724bb8, 0xe676, 0x4806, {0xb4, 0xb2, 0xa8, 0xd6, 0xef, 0xb4, 0x4c, 0xcd}};
static const GUID G_MT_FRAME_SIZE = {0x1652c33d, 0xd6b2, 0x4012, {0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d}};
static const GUID G_MT_FRAME_RATE = {0xc459a2e8, 0x3d2c, 0x4e44, {0xb1, 0x32, 0xfe, 0xe5, 0x15, 0x6c, 0x7b, 0xb0}};
static const GUID G_MT_PIXEL_ASPECT = {0xc6376a1e, 0x8d0a, 0x4027, {0xbe, 0x45, 0x6d, 0x9a, 0x0a, 0xd3, 0x9b, 0xb6}};
static const GUID G_MT_DEFAULT_STRIDE = {0x644b4e48, 0x1e02, 0x4516, {0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6}};
static const GUID G_MT_ALL_INDEPENDENT = {0xc9173739, 0x5e56, 0x461c, {0xb7, 0x13, 0x46, 0xfb, 0x99, 0x5c, 0xb9, 0x5f}};
static const GUID G_MT_AUDIO_CHANNELS = {0x37e48bf5, 0x645e, 0x4c5b, {0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a}};
static const GUID G_MT_AUDIO_RATE = {0x5faeeae7, 0x0290, 0x4c31, {0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba}};
static const GUID G_MT_AUDIO_BYTES = {0x1aab75c8, 0xcfef, 0x451c, {0xab, 0x95, 0xac, 0x03, 0x4b, 0x8e, 0x17, 0x31}};
static const GUID G_MT_AUDIO_ALIGN = {0x322de230, 0x9eeb, 0x43bd, {0xab, 0x7a, 0xff, 0x41, 0x22, 0x51, 0x54, 0x1d}};
static const GUID G_MT_AUDIO_BITS = {0xf2deb57f, 0x40fa, 0x4764, {0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69}};
static const GUID G_MEDIA_VIDEO = {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID G_MEDIA_AUDIO = {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID G_VIDEO_H264 = {0x34363248, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID G_VIDEO_RGB32 = {0x00000016, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID G_AUDIO_AAC = {0x00001610, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID G_AUDIO_PCM = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID G_MF_CONTAINER = {0x150ff23f, 0x4abc, 0x478b, {0xac, 0x4f, 0xe1, 0x91, 0x6f, 0xba, 0x1c, 0xa5}};
static const GUID G_CONTAINER_MPEG4 = {0xdc6cd05d, 0xb9d0, 0x40ef, {0xbd, 0x35, 0xfa, 0x62, 0x2c, 0x1a, 0xb2, 0x8a}};
static const GUID G_RW_HARDWARE = {0xa634a91c, 0x822b, 0x41b9, {0xa4, 0x94, 0x4d, 0xe4, 0x64, 0x36, 0x12, 0xb0}};

static BOOL mf_load(void)
{
    static int state;   // 0 = not tried, 1 = loaded, -1 = missing
    HMODULE plat, rw;
    if (state) return state > 0;
    state = -1;
    plat = LoadLibraryW(L"mfplat.dll");
    rw = LoadLibraryW(L"mfreadwrite.dll");
    if (!plat || !rw) return FALSE;
    mf_startup = (MFStartupFn)(void *)GetProcAddress(plat, "MFStartup");
    mf_shutdown = (MFShutdownFn)(void *)GetProcAddress(plat, "MFShutdown");
    mf_media_type = (MFCreateMediaTypeFn)(void *)GetProcAddress(plat, "MFCreateMediaType");
    mf_attributes = (MFCreateAttributesFn)(void *)GetProcAddress(plat, "MFCreateAttributes");
    mf_sample = (MFCreateSampleFn)(void *)GetProcAddress(plat, "MFCreateSample");
    mf_buffer = (MFCreateMemoryBufferFn)(void *)GetProcAddress(plat, "MFCreateMemoryBuffer");
    mf_writer = (MFCreateSinkWriterFromURLFn)(void *)GetProcAddress(rw, "MFCreateSinkWriterFromURL");
    if (!mf_startup || !mf_shutdown || !mf_media_type || !mf_attributes || !mf_sample || !mf_buffer || !mf_writer)
        return FALSE;
    state = 1;
    return TRUE;
}

#define REL(p) do { if (p) { ((MfAttrs *)(void *)(p))->v->Release(p); (p) = NULL; } } while (0)

// ---------------------------------------------------------------------------
// WASAPI loopback, by hand

typedef struct ImmEnumVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *EnumAudioEndpoints)(void *, int, DWORD, void **);
    HRESULT (WINAPI *GetDefaultAudioEndpoint)(void *, int, int, void **);
    void *GetDevice, *RegisterCb, *UnregisterCb;
} ImmEnumVtbl;
typedef struct { const ImmEnumVtbl *v; } ImmEnum;

typedef struct ImmDeviceVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Activate)(void *, const GUID *, DWORD, void *, void **);
    HRESULT (WINAPI *OpenPropertyStore)(void *, DWORD, void **);
    void *GetId, *GetState;
} ImmDeviceVtbl;
typedef struct { const ImmDeviceVtbl *v; } ImmDevice;

typedef struct ImmCollVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *GetCount)(void *, UINT *);
    HRESULT (WINAPI *Item)(void *, UINT, void **);
} ImmCollVtbl;
typedef struct { const ImmCollVtbl *v; } ImmColl;

typedef struct { GUID fmtid; DWORD pid; } RecPropKey;
typedef struct { WORD vt, r1, r2, r3; union { LPWSTR s; BYTE pad[16]; } u; } RecPropVar;   // PROPVARIANT, big enough
typedef struct PropStoreVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    void *GetCount, *GetAt;
    HRESULT (WINAPI *GetValue)(void *, const RecPropKey *, RecPropVar *);
} PropStoreVtbl;
typedef struct { const PropStoreVtbl *v; } PropStore;

typedef struct AudioClientVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Initialize)(void *, int, DWORD, LONGLONG, LONGLONG, const WAVEFORMATEX *, const GUID *);
    void *GetBufferSize, *GetStreamLatency, *GetCurrentPadding, *IsFormatSupported;
    HRESULT (WINAPI *GetMixFormat)(void *, WAVEFORMATEX **);
    void *GetDevicePeriod;
    HRESULT (WINAPI *Start)(void *);
    HRESULT (WINAPI *Stop)(void *);
    void *Reset, *SetEventHandle;
    HRESULT (WINAPI *GetService)(void *, const GUID *, void **);
} AudioClientVtbl;
typedef struct { const AudioClientVtbl *v; } AudioClient;

typedef struct CaptureClientVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *GetBuffer)(void *, BYTE **, UINT32 *, DWORD *, UINT64 *, UINT64 *);
    HRESULT (WINAPI *ReleaseBuffer)(void *, UINT32);
    HRESULT (WINAPI *GetNextPacketSize)(void *, UINT32 *);
} CaptureClientVtbl;
typedef struct { const CaptureClientVtbl *v; } CaptureClient;

static const GUID G_CLSID_MMDEVENUM = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID G_IID_MMDEVENUM = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID G_IID_AUDIOCLIENT = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID G_IID_CAPTURECLIENT = {0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};
static const RecPropKey G_PKEY_FRIENDLY = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
#define LOOPBACK_FLAG 0x00020000      // AUDCLNT_STREAMFLAGS_LOOPBACK
#define AC_AUTOCONVERT 0x80000000u    // AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AC_SRC_QUALITY 0x08000000u    // AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define BUFFER_DISCONT 0x1            // AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY
#define BUFFER_SILENT 0x2             // AUDCLNT_BUFFERFLAGS_SILENT
#define BUFFER_TSERR 0x4              // AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR
#define MIC_DEVICE_CCH 128
#define WAVE_EXTENSIBLE 0xFFFE
#define WAVE_FLOAT 3

// ---------------------------------------------------------------------------
// The recording

typedef struct {
    // set by the UI thread before the threads start
    int mode;
    HWND window;              // REC_MODE_WINDOW
    RECT src;                 // what is captured, physical screen px (window: its frame at the start)
    RECT dup_mon;             // window mode: the monitor whose desktop image it is cut from
    int src_w, src_h;         // even
    int w, h;                 // the video: src scaled to fit REC_MAX_*, even
    int fps;
    BOOL audio, cursor;
    BOOL mic, mic_asked;      // record_mic (mic: still wanted, mic_asked: what the user had set)
    int mic_gain, kbps, tracks;
    WCHAR mic_dev[MIC_DEVICE_CCH];   // part of the microphone's name; empty: Windows' default
    WCHAR path[MAX_PATH + 64];
    HANDLE stop_event;
    // capture thread
    HANDLE thread;
    MfWriter *writer;
    CRITICAL_SECTION wlock;
    DWORD vstream, astream, mstream;   // the mix (or the system sound), and the microphone when split
    BOOL have_audio, hardware, duplication;
    BOOL have_mic, use_sys, use_mic, split;
    LONGLONG t0;              // QPC at the first frame, in 100 ns
    LONGLONG qpf;
    // sound
    AudioClient *ac;
    CaptureClient *cc;
    HANDLE audio_thread;
    int a_rate, a_ch, a_bits; // the mix format (source)
    BOOL a_float;
    int a_block;
    int rate;                 // the sound track's rate: the loopback's, or 48000 without it
    AudioClient *mac;         // the microphone
    CaptureClient *mcc;
    HANDLE audio_stop;        // set by the capture thread once r->duration is final
    char mwhy[120];           // why there is no microphone
    // result (read by the UI thread after the thread ended)
    BOOL ok, window_gone;
    LONGLONG duration;        // 100 ns
    long frames;
    char why[200];
    char awhy[120];           // why there is no sound (audio_open, on its own thread)
    HANDLE audio_opener;      // audio_open running beside the writer's set-up
} Rec;

typedef struct {
    BOOL ok, window_gone, audio, mic_failed;
    LONGLONG duration;
    long frames;
    WCHAR path[MAX_PATH + 64];
    char why[200];
} RecResult;

static Rec *g_rec;                    // UI thread
static volatile LONG g_running;
static DWORD g_started_tick;
static HWND g_indicator;
static RECT g_ind_monitor;
static HWND g_last_front;             // the window in front before the tray menu opened

// The pet's latest picture (UI thread writes, the capture thread reads)
static CRITICAL_SECTION g_pet_lock;
static LONG g_pet_lock_ready;
static volatile LONG g_pet_wanted;
static BYTE *g_pet_px;
static int g_pet_w, g_pet_h, g_pet_cap;
static POINT g_pet_at;
static BYTE g_pet_opacity;
static HWND g_pet_wnd;

static void pet_lock_init(void)
{
    if (InterlockedCompareExchange(&g_pet_lock_ready, 1, 0) == 0) {
        InitializeCriticalSection(&g_pet_lock);
        InterlockedExchange(&g_pet_lock_ready, 2);
    }
    while (InterlockedCompareExchange(&g_pet_lock_ready, 2, 2) != 2) Sleep(0);
}

void recorder_pet_frame(HWND wnd, const void *pixels, int w, int h, POINT at, BYTE opacity)
{
    size_t need;
    if (!InterlockedCompareExchange(&g_pet_wanted, 0, 0) || !pixels || w <= 0 || h <= 0) return;
    need = (size_t)w * h * 4;
    EnterCriticalSection(&g_pet_lock);
    if ((size_t)g_pet_cap < need) {
        BYTE *p = (BYTE *)realloc(g_pet_px, need);
        if (!p) { LeaveCriticalSection(&g_pet_lock); return; }
        g_pet_px = p;
        g_pet_cap = (int)need;
    }
    memcpy(g_pet_px, pixels, need);
    g_pet_w = w;
    g_pet_h = h;
    g_pet_at = at;
    g_pet_opacity = opacity;
    g_pet_wnd = wnd;
    LeaveCriticalSection(&g_pet_lock);
}

static LONGLONG qpc_100ns(const Rec *r)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (LONGLONG)((double)c.QuadPart * 10000000.0 / (double)r->qpf);
}

// ---------------------------------------------------------------------------
// Capture thread: the sink writer

static HRESULT set_video_type(MfAttrs *t, const Rec *r, BOOL input)
{
    HRESULT hr = t->v->SetGUID(t, &G_MT_MAJOR_TYPE, &G_MEDIA_VIDEO);
    if (SUCCEEDED(hr)) hr = t->v->SetGUID(t, &G_MT_SUBTYPE, input ? &G_VIDEO_RGB32 : &G_VIDEO_H264);
    if (SUCCEEDED(hr)) hr = t->v->SetUINT32(t, &G_MT_INTERLACE_MODE, 2);   // progressive
    if (SUCCEEDED(hr)) hr = t->v->SetUINT64(t, &G_MT_FRAME_SIZE, ((UINT64)(UINT32)r->w << 32) | (UINT32)r->h);
    if (SUCCEEDED(hr)) hr = t->v->SetUINT64(t, &G_MT_FRAME_RATE, ((UINT64)(UINT32)r->fps << 32) | 1);
    if (SUCCEEDED(hr)) hr = t->v->SetUINT64(t, &G_MT_PIXEL_ASPECT, ((UINT64)1 << 32) | 1);
    if (SUCCEEDED(hr) && input) {
        // top-down rows (the DIB's negative height): a positive stride says so
        hr = t->v->SetUINT32(t, &G_MT_DEFAULT_STRIDE, (UINT32)(r->w * 4));
        if (SUCCEEDED(hr)) hr = t->v->SetUINT32(t, &G_MT_ALL_INDEPENDENT, 1);
    }
    if (SUCCEEDED(hr) && !input) {
        // Screen text needs more than film: about 0.12 bit a pixel a frame, 3-40 Mbit/s.
        double bits = (double)r->w * r->h * r->fps * 0.12;
        if (bits < 3e6) bits = 3e6;
        if (bits > 40e6) bits = 40e6;
        hr = t->v->SetUINT32(t, &G_MT_AVG_BITRATE, (UINT32)bits);
    }
    return hr;
}

// The Media Foundation AAC encoder takes 96, 128, 160 or 192 kbit/s (bytes a second 12000..24000).
static UINT32 aac_bytes(int kbps)
{
    return kbps <= 96 ? 12000 : kbps <= 128 ? 16000 : kbps <= 160 ? 20000 : 24000;
}

static HRESULT set_audio_type(MfAttrs *t, int rate, BOOL input, int kbps)
{
    HRESULT hr = t->v->SetGUID(t, &G_MT_MAJOR_TYPE, &G_MEDIA_AUDIO);
    if (SUCCEEDED(hr)) hr = t->v->SetGUID(t, &G_MT_SUBTYPE, input ? &G_AUDIO_PCM : &G_AUDIO_AAC);
    if (SUCCEEDED(hr)) hr = t->v->SetUINT32(t, &G_MT_AUDIO_BITS, 16);
    if (SUCCEEDED(hr)) hr = t->v->SetUINT32(t, &G_MT_AUDIO_RATE, (UINT32)rate);
    if (SUCCEEDED(hr)) hr = t->v->SetUINT32(t, &G_MT_AUDIO_CHANNELS, 2);
    if (SUCCEEDED(hr) && input) {
        hr = t->v->SetUINT32(t, &G_MT_AUDIO_ALIGN, 4);
        if (SUCCEEDED(hr)) hr = t->v->SetUINT32(t, &G_MT_AUDIO_BYTES, (UINT32)rate * 4);
    }
    if (SUCCEEDED(hr) && !input) hr = t->v->SetUINT32(t, &G_MT_AUDIO_BYTES, aac_bytes(kbps));
    return hr;
}

// The default output device's loopback stream; FALSE leaves the video without sound.
static BOOL audio_open(Rec *r)
{
    ImmEnum *en = NULL;
    ImmDevice *dev = NULL;
    WAVEFORMATEX *wf = NULL;
    HRESULT hr;
    int tag;

    hr = CoCreateInstance(&G_CLSID_MMDEVENUM, NULL, CLSCTX_ALL, &G_IID_MMDEVENUM, (void **)&en);
    if (FAILED(hr) || !en) { snprintf(r->awhy, sizeof(r->awhy), "no audio devices (0x%08lx)", (unsigned long)hr); return FALSE; }
    hr = en->v->GetDefaultAudioEndpoint(en, 0 /* eRender */, 0 /* eConsole */, (void **)&dev);
    en->v->Release(en);
    if (FAILED(hr) || !dev) { snprintf(r->awhy, sizeof(r->awhy), "no output device (0x%08lx)", (unsigned long)hr); return FALSE; }
    hr = dev->v->Activate(dev, &G_IID_AUDIOCLIENT, CLSCTX_ALL, NULL, (void **)&r->ac);
    dev->v->Release(dev);
    if (FAILED(hr) || !r->ac) { r->ac = NULL; return FALSE; }
    hr = r->ac->v->GetMixFormat(r->ac, &wf);
    if (FAILED(hr) || !wf) goto fail;
    tag = wf->wFormatTag;
    if (tag == WAVE_EXTENSIBLE && wf->cbSize >= 22) {
        const BYTE *sub = (const BYTE *)wf + sizeof(WAVEFORMATEX) + 6;   // SubFormat's Data1
        tag = sub[0] | sub[1] << 8;
    }
    r->a_rate = (int)wf->nSamplesPerSec;
    r->a_ch = wf->nChannels;
    r->a_bits = wf->wBitsPerSample;
    r->a_block = wf->nBlockAlign;
    r->a_float = tag == WAVE_FLOAT && r->a_bits == 32;
    if (!(r->a_float || (tag == WAVE_FORMAT_PCM && r->a_bits == 16)) || r->a_ch < 1 ||
        (r->a_rate != 44100 && r->a_rate != 48000)) {
        // The AAC encoder takes 44.1 or 48 kHz; other mixes are rare (a studio interface).
        snprintf(r->awhy, sizeof(r->awhy), "sound format %d Hz %d bit tag %d not supported", r->a_rate, r->a_bits, tag);
        goto fail;
    }
    hr = r->ac->v->Initialize(r->ac, 0 /* shared */, LOOPBACK_FLAG, 10000000 /* 1 s */, 0, wf, NULL);
    if (FAILED(hr)) goto fail;
    hr = r->ac->v->GetService(r->ac, &G_IID_CAPTURECLIENT, (void **)&r->cc);
    if (FAILED(hr) || !r->cc) { r->cc = NULL; goto fail; }
    CoTaskMemFree(wf);
    return TRUE;
fail:
    if (wf) CoTaskMemFree(wf);
    REL(r->ac);
    return FALSE;
}

// A device's name as Windows shows it ("Microphone (Realtek Audio)").
static BOOL device_name(ImmDevice *dev, WCHAR *out, int cch)
{
    PropStore *ps = NULL;
    RecPropVar pv;
    BOOL ok = FALSE;
    memset(&pv, 0, sizeof(pv));
    if (FAILED(dev->v->OpenPropertyStore(dev, 0 /* STGM_READ */, (void **)&ps)) || !ps) return FALSE;
    if (SUCCEEDED(ps->v->GetValue(ps, &G_PKEY_FRIENDLY, &pv)) && pv.vt == 31 /* VT_LPWSTR */ && pv.u.s) {
        wcsncpy(out, pv.u.s, (size_t)cch - 1);
        out[cch - 1] = 0;
        ok = TRUE;
        CoTaskMemFree(pv.u.s);
    }
    REL(ps);
    return ok;
}

static BOOL name_has(const WCHAR *name, const WCHAR *part)   // part is in name, any case
{
    size_t n = wcslen(part), i, j;
    for (i = 0; name[i]; ++i) {
        for (j = 0; j < n && name[i + j] && towlower(name[i + j]) == towlower(part[j]); ++j) {}
        if (j == n) return TRUE;
    }
    return n == 0;
}

// The capture device named like `want` (a part of its name), else Windows' default one.
static ImmDevice *mic_device(ImmEnum *en, const WCHAR *want, WCHAR *got, int cch)
{
    ImmDevice *dev = NULL;
    got[0] = 0;
    if (want && want[0]) {
        ImmColl *coll = NULL;
        if (SUCCEEDED(en->v->EnumAudioEndpoints(en, 1 /* eCapture */, 1 /* active */, (void **)&coll)) && coll) {
            UINT n = 0, i;
            coll->v->GetCount(coll, &n);
            for (i = 0; i < n && !dev; ++i) {
                ImmDevice *d = NULL;
                WCHAR name[MIC_DEVICE_CCH];
                if (FAILED(coll->v->Item(coll, i, (void **)&d)) || !d) continue;
                if (device_name(d, name, MIC_DEVICE_CCH) && name_has(name, want)) {
                    dev = d;
                    wcscpy(got, name);
                } else {
                    d->v->Release(d);
                }
            }
            REL(coll);
        }
        if (!dev) app_log(L"record: no microphone named \"%ls\"; using the default one", want);
    }
    if (!dev && SUCCEEDED(en->v->GetDefaultAudioEndpoint(en, 1 /* eCapture */, 0 /* eConsole */, (void **)&dev)) && dev)
        device_name(dev, got, cch);
    return dev;
}

// The microphone as 16-bit stereo at the sound track's rate (Windows converts: AUTOCONVERTPCM);
// FALSE leaves the recording without it and says why in mwhy.
static BOOL mic_open(Rec *r)
{
    ImmEnum *en = NULL;
    ImmDevice *dev;
    WAVEFORMATEX wf;
    WCHAR name[MIC_DEVICE_CCH];
    HRESULT hr = CoCreateInstance(&G_CLSID_MMDEVENUM, NULL, CLSCTX_ALL, &G_IID_MMDEVENUM, (void **)&en);
    if (FAILED(hr) || !en) { snprintf(r->mwhy, sizeof(r->mwhy), "no audio devices (0x%08lx)", (unsigned long)hr); return FALSE; }
    dev = mic_device(en, r->mic_dev, name, MIC_DEVICE_CCH);
    en->v->Release(en);
    if (!dev) { snprintf(r->mwhy, sizeof(r->mwhy), "no microphone"); return FALSE; }
    hr = dev->v->Activate(dev, &G_IID_AUDIOCLIENT, CLSCTX_ALL, NULL, (void **)&r->mac);
    dev->v->Release(dev);
    if (FAILED(hr) || !r->mac) {
        r->mac = NULL;
        snprintf(r->mwhy, sizeof(r->mwhy), "the microphone did not open (0x%08lx; Settings > Privacy > Microphone?)", (unsigned long)hr);
        return FALSE;
    }
    memset(&wf, 0, sizeof(wf));
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = (DWORD)r->rate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = (DWORD)r->rate * 4;
    hr = r->mac->v->Initialize(r->mac, 0 /* shared */, AC_AUTOCONVERT | AC_SRC_QUALITY, 10000000 /* 1 s */, 0, &wf, NULL);
    if (FAILED(hr)) {
        snprintf(r->mwhy, sizeof(r->mwhy), "the microphone refused 16-bit stereo at %d Hz (0x%08lx)", r->rate, (unsigned long)hr);
        goto fail;
    }
    hr = r->mac->v->GetService(r->mac, &G_IID_CAPTURECLIENT, (void **)&r->mcc);
    if (FAILED(hr) || !r->mcc) { r->mcc = NULL; snprintf(r->mwhy, sizeof(r->mwhy), "no capture service (0x%08lx)", (unsigned long)hr); goto fail; }
    app_log(L"record: microphone \"%ls\" at %d Hz", name, r->rate);
    return TRUE;
fail:
    REL(r->mac);
    return FALSE;
}

// The sound devices open on a thread of their own while the encoder starts: each takes 0.4-0.6 s.
static DWORD WINAPI audio_open_thread(LPVOID param)
{
    Rec *r = (Rec *)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    (void)hr;
    r->have_audio = r->audio ? audio_open(r) : FALSE;
    r->rate = r->have_audio ? r->a_rate : 48000;   // the microphone follows the loopback's rate
    r->have_mic = r->mic ? mic_open(r) : FALSE;
    CoUninitialize();   // the capture thread keeps the multithreaded apartment, and with it the devices
    return 0;
}

static void audio_close(Rec *r)
{
    if (r->ac) r->ac->v->Stop(r->ac);
    if (r->mac) r->mac->v->Stop(r->mac);
    REL(r->cc);
    REL(r->ac);
    REL(r->mcc);
    REL(r->mac);
}

static BOOL write_sample(Rec *r, DWORD stream, const void *data, DWORD bytes, LONGLONG at, LONGLONG dur)
{
    MfBuffer *buf = NULL;
    MfSample *s = NULL;
    BYTE *p = NULL;
    HRESULT hr = mf_buffer(bytes, &buf);
    if (SUCCEEDED(hr)) hr = buf->v->Lock(buf, &p, NULL, NULL);
    if (SUCCEEDED(hr)) {
        if (data) memcpy(p, data, bytes);
        else memset(p, 0, bytes);
        buf->v->Unlock(buf);
        hr = buf->v->SetCurrentLength(buf, bytes);
    }
    if (SUCCEEDED(hr)) hr = mf_sample(&s);
    if (SUCCEEDED(hr)) hr = s->v->AddBuffer(s, buf);
    if (SUCCEEDED(hr)) hr = s->v->SetSampleTime(s, at);
    if (SUCCEEDED(hr)) hr = s->v->SetSampleDuration(s, dur);
    if (SUCCEEDED(hr)) {
        EnterCriticalSection(&r->wlock);
        hr = r->writer->v->WriteSample(r->writer, stream, s);
        LeaveCriticalSection(&r->wlock);
    }
    REL(s);
    REL(buf);
    if (FAILED(hr) && !r->why[0]) snprintf(r->why, sizeof(r->why), "WriteSample failed (0x%08lx)", (unsigned long)hr);
    return SUCCEEDED(hr);
}

// One AAC stream of the sink (the mix, or one of the two tracks); *stream is its index.
static HRESULT add_audio(Rec *r, DWORD *stream)
{
    MfAttrs *out = NULL, *in = NULL;
    HRESULT ah = mf_media_type(&out);
    if (SUCCEEDED(ah)) ah = set_audio_type(out, r->rate, FALSE, r->kbps);
    if (SUCCEEDED(ah)) ah = r->writer->v->AddStream(r->writer, out, stream);
    if (SUCCEEDED(ah)) ah = mf_media_type(&in);
    if (SUCCEEDED(ah)) ah = set_audio_type(in, r->rate, TRUE, 0);
    if (SUCCEEDED(ah)) ah = r->writer->v->SetInputMediaType(r->writer, *stream, in, NULL);
    REL(out);
    REL(in);
    return ah;
}

static BOOL writer_open(Rec *r, BOOL hardware)
{
    MfAttrs *attrs = NULL, *out = NULL, *in = NULL;
    BOOL audio_only = r->mode == REC_MODE_AUDIO;
    HRESULT hr = mf_attributes(&attrs, 3);
    DeleteFileW(r->path);
    if (SUCCEEDED(hr) && hardware && !audio_only) hr = attrs->v->SetUINT32(attrs, &G_RW_HARDWARE, 1);
    if (SUCCEEDED(hr) && audio_only) hr = attrs->v->SetGUID(attrs, &G_MF_CONTAINER, &G_CONTAINER_MPEG4);
    if (SUCCEEDED(hr)) hr = mf_writer(r->path, NULL, attrs, &r->writer);
    if (SUCCEEDED(hr) && !audio_only) {
        hr = mf_media_type(&out);
        if (SUCCEEDED(hr)) hr = set_video_type(out, r, FALSE);
        if (SUCCEEDED(hr)) hr = r->writer->v->AddStream(r->writer, out, &r->vstream);
        if (SUCCEEDED(hr)) hr = mf_media_type(&in);
        if (SUCCEEDED(hr)) hr = set_video_type(in, r, TRUE);
        if (SUCCEEDED(hr)) hr = r->writer->v->SetInputMediaType(r->writer, r->vstream, in, NULL);
        REL(out);
        REL(in);
    }
    if (r->audio_opener) {   // the sound devices: ready by now, or the video goes without them
        if (WaitForSingleObject(r->audio_opener, 5000) != WAIT_OBJECT_0) {
            snprintf(r->awhy, sizeof(r->awhy), "the sound device did not answer");
            app_log(L"record: no sound: %hs", r->awhy);
            r->audio = FALSE;   // never wait again; the late answer is closed at the end
            r->mic = FALSE;
        } else {
            CloseHandle(r->audio_opener);
            r->audio_opener = NULL;
            if (r->audio && !r->have_audio) app_log(L"record: no sound: %hs", r->awhy);
            if (r->mic && !r->have_mic) app_log(L"record: no microphone: %hs", r->mwhy);
        }
    }
    r->use_sys = r->have_audio && r->audio;
    r->use_mic = r->have_mic && r->mic;
    r->split = r->use_sys && r->use_mic && r->tracks == REC_TRACKS_SPLIT;
    if (audio_only && !r->use_sys && !r->use_mic && SUCCEEDED(hr)) {
        snprintf(r->why, sizeof(r->why), "no sound to record (%s)", r->mic ? r->mwhy : r->awhy);
        REL(r->writer);
        REL(attrs);
        return FALSE;
    }
    if (SUCCEEDED(hr) && (r->use_sys || r->use_mic)) {
        HRESULT ah = add_audio(r, &r->astream);
        if (SUCCEEDED(ah) && r->split) ah = add_audio(r, &r->mstream);
        if (FAILED(ah)) {
            // An added stream that cannot take input would fail BeginWriting: start over without it.
            app_log(L"record: audio stream 0x%08lx%ls", (unsigned long)ah, r->split ? L"; one mixed track instead" : L"");
            REL(r->writer);
            REL(attrs);
            if (r->split) {
                r->tracks = REC_TRACKS_MIX;
                return writer_open(r, hardware);
            }
            if (audio_only) {
                snprintf(r->why, sizeof(r->why), "the AAC encoder did not start (0x%08lx)", (unsigned long)ah);
                return FALSE;
            }
            audio_close(r);
            r->have_audio = r->have_mic = FALSE;
            return writer_open(r, hardware);
        }
    }
    if (SUCCEEDED(hr)) hr = r->writer->v->BeginWriting(r->writer);
    REL(attrs);
    if (FAILED(hr)) {
        REL(r->writer);
        snprintf(r->why, sizeof(r->why), audio_only ? "the sound file could not start (0x%08lx)" : "the H.264 encoder did not start (0x%08lx)",
                 (unsigned long)hr);
        return FALSE;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// Capture thread: frames

typedef struct {
    HDC dc;
    HBITMAP bmp, old;
    BYTE *px;
    int w, h;
} Dib;

static BOOL dib_make(Dib *d, int w, int h)
{
    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    d->dc = CreateCompatibleDC(NULL);
    if (!d->dc) return FALSE;
    d->bmp = CreateDIBSection(d->dc, &bi, DIB_RGB_COLORS, (void **)&d->px, NULL, 0);
    if (!d->bmp) { DeleteDC(d->dc); d->dc = NULL; return FALSE; }
    d->old = (HBITMAP)SelectObject(d->dc, d->bmp);
    d->w = w;
    d->h = h;
    return TRUE;
}

static void dib_free(Dib *d)
{
    if (d->dc) {
        SelectObject(d->dc, d->old);
        DeleteObject(d->bmp);
        DeleteDC(d->dc);
    }
    ZeroMemory(d, sizeof(*d));
}

static void fill(Dib *d, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    RECT rc = {0, 0, d->w, d->h};
    FillRect(d->dc, &rc, b);
    DeleteObject(b);
}

// The pointer, at the source rect's origin ox, oy.
static void draw_cursor(HDC dc, int ox, int oy)
{
    CURSORINFO ci;
    ICONINFO ii;
    ZeroMemory(&ci, sizeof(ci));
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return;
    ZeroMemory(&ii, sizeof(ii));
    if (!GetIconInfo(ci.hCursor, &ii)) return;
    DrawIconEx(dc, ci.ptScreenPos.x - (int)ii.xHotspot - ox, ci.ptScreenPos.y - (int)ii.yHotspot - oy,
               ci.hCursor, 0, 0, 0, NULL, DI_NORMAL);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
}

// Tailmon alone: her premultiplied picture over the green.
static void draw_pet(Dib *d, const RECT *src)
{
    int x, y, ox, oy, w, h, c;
    unsigned o;
    EnterCriticalSection(&g_pet_lock);
    if (g_pet_px && g_pet_wnd && IsWindowVisible(g_pet_wnd)) {
        ox = g_pet_at.x - src->left;
        oy = g_pet_at.y - src->top;
        w = g_pet_w;
        h = g_pet_h;
        o = g_pet_opacity;
        for (y = 0; y < h; ++y) {
            int dy = oy + y;
            const BYTE *s;
            BYTE *t;
            if (dy < 0 || dy >= d->h) continue;
            s = g_pet_px + (size_t)y * w * 4;
            t = d->px + (size_t)dy * d->w * 4;
            for (x = 0; x < w; ++x, s += 4) {
                int dx = ox + x;
                unsigned a = s[3] * o / 255, k;
                BYTE *q;
                if (dx < 0 || dx >= d->w || a == 0) continue;
                q = t + (size_t)dx * 4;
                k = 255 - a;
                for (c = 0; c < 3; ++c) {   // premultiplied: dst = src + dst * (1 - alpha)
                    unsigned v = s[c] * o / 255 + q[c] * k / 255;
                    q[c] = (BYTE)(v > 255 ? 255 : v);
                }
            }
        }
    }
    LeaveCriticalSection(&g_pet_lock);
}

typedef HRESULT (WINAPI *DwmGetAttrFn)(HWND, DWORD, void *, DWORD);

// The window's visible frame (without the invisible resize borders of Windows 10 and 11).
BOOL window_frame(HWND w, RECT *out)
{
    static DwmGetAttrFn get;
    static BOOL tried;
    if (!tried) {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        tried = TRUE;
        if (dwm) get = (DwmGetAttrFn)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute");
    }
    if (get && SUCCEEDED(get(w, 9 /* DWMWA_EXTENDED_FRAME_BOUNDS */, out, sizeof(*out))) &&
        out->right > out->left && out->bottom > out->top)
        return TRUE;
    return GetWindowRect(w, out);
}

// ---------------------------------------------------------------------------
// Capture thread: DXGI Desktop Duplication for the screen
//
// GDI's copy of the screen costs 20-25 ms a 1080p frame (DWM reads the composed desktop back),
// which caps a recording near 30 fps and makes it stutter; duplication hands over each new
// desktop image on the GPU in 1-2 ms. Declared by hand like Media Foundation. A monitor that is
// rotated, a desktop that cannot be duplicated (some remote sessions) or a lost duplication that
// does not come back falls back to GDI.

typedef void (*AnyFn)(void);                 // void (*)(void) casts to any function type cleanly
typedef struct { AnyFn *v; } Com;
#define VT(obj, i, type) ((type)((Com *)(void *)(obj))->v[i])
#define COM_RELEASE(p) do { if (p) { VT(p, 2, ULONG (WINAPI *)(void *))(p); (p) = NULL; } } while (0)

typedef struct {
    WCHAR DeviceName[32];
    RECT DesktopCoordinates;
    BOOL AttachedToDesktop;
    int Rotation;            // 0 unspecified, 1 identity
    HMONITOR Monitor;
} OutDesc;
typedef struct {
    LARGE_INTEGER LastPresentTime, LastMouseUpdateTime;
    UINT AccumulatedFrames;
    BOOL RectsCoalesced, ProtectedContentMaskedOut;
    POINT PointerPos;
    BOOL PointerVisible;
    UINT TotalMetadataBufferSize, PointerShapeBufferSize;
    BYTE spare[16];
} DupFrameInfo;
typedef struct {
    UINT Width, Height, MipLevels, ArraySize;
    int Format;
    UINT SampleCount, SampleQuality;
    int Usage;
    UINT BindFlags, CPUAccessFlags, MiscFlags;
} Tex2DDesc;
typedef struct { void *pData; UINT RowPitch, DepthPitch; } Mapped;

typedef HRESULT (WINAPI *CreateFactory1Fn)(const GUID *, void **);
typedef HRESULT (WINAPI *D3D11CreateDeviceFn)(void *, int, HMODULE, UINT, const void *, UINT, UINT, void **, void *, void **);

static const GUID G_IID_DXGIFACTORY1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
static const GUID G_IID_DXGIOUTPUT1 = {0x00cddea8, 0x939b, 0x4b83, {0xa3, 0x40, 0xa6, 0x85, 0x22, 0x66, 0x66, 0xcc}};
static const GUID G_IID_TEXTURE2D = {0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};
#define DXGI_WAIT_TIMEOUT ((HRESULT)0x887A0027L)
#define DXGI_FMT_BGRA 87

typedef struct {
    void *dev, *ctx, *dup, *staging;
    Dib clean;               // the last desktop image, without the pointer
    BOOL have;               // clean holds an image
    int fails;               // reopen attempts after a lost duplication
} Dup;

static void dup_close(Dup *d)
{
    COM_RELEASE(d->staging);
    COM_RELEASE(d->dup);
    COM_RELEASE(d->ctx);
    COM_RELEASE(d->dev);
}

// Duplication of the output showing exactly `mon`; FALSE when there is none to use.
static BOOL dup_open(Dup *d, const RECT *mon)
{
    static CreateFactory1Fn factory_fn;
    static D3D11CreateDeviceFn device_fn;
    static int loaded;
    void *factory = NULL, *adapter = NULL, *output = NULL, *output1 = NULL;
    UINT a, o;
    BOOL ok = FALSE;

    if (!loaded) {
        HMODULE dxgi = LoadLibraryW(L"dxgi.dll"), d3d = LoadLibraryW(L"d3d11.dll");
        loaded = -1;
        if (dxgi) factory_fn = (CreateFactory1Fn)(void *)GetProcAddress(dxgi, "CreateDXGIFactory1");
        if (d3d) device_fn = (D3D11CreateDeviceFn)(void *)GetProcAddress(d3d, "D3D11CreateDevice");
        if (factory_fn && device_fn) loaded = 1;
    }
    if (loaded < 0 || FAILED(factory_fn(&G_IID_DXGIFACTORY1, &factory))) return FALSE;
    // The output may hang off another adapter than the first (a laptop's two GPUs): find it.
    for (a = 0; !ok && SUCCEEDED(VT(factory, 12, HRESULT (WINAPI *)(void *, UINT, void **))(factory, a, &adapter)); ++a) {
        for (o = 0; !ok && SUCCEEDED(VT(adapter, 7, HRESULT (WINAPI *)(void *, UINT, void **))(adapter, o, &output)); ++o) {
            OutDesc od;
            HRESULT hr = E_FAIL;
            ZeroMemory(&od, sizeof(od));
            if (SUCCEEDED(VT(output, 7, HRESULT (WINAPI *)(void *, OutDesc *))(output, &od)) &&
                EqualRect(&od.DesktopCoordinates, mon) && od.Rotation <= 1 &&
                SUCCEEDED(VT(output, 0, HRESULT (WINAPI *)(void *, const GUID *, void **))(output, &G_IID_DXGIOUTPUT1, &output1)) &&
                SUCCEEDED(hr = device_fn(adapter, 0 /* D3D_DRIVER_TYPE_UNKNOWN */, NULL, 0x20 /* BGRA support */, NULL, 0, 7,
                                         &d->dev, NULL, &d->ctx))) {
                hr = VT(output1, 22, HRESULT (WINAPI *)(void *, void *, void **))(output1, d->dev, &d->dup);
                ok = SUCCEEDED(hr);
                if (!ok) app_log(L"record: screen duplication refused (0x%08lx)", (unsigned long)hr);
            } else if (od.Monitor && EqualRect(&od.DesktopCoordinates, mon)) {
                app_log(L"record: no duplication of this monitor (rotation %d, 0x%08lx)", od.Rotation, (unsigned long)hr);
            }
            COM_RELEASE(output1);
            COM_RELEASE(output);
            if (!ok) dup_close(d);
        }
        COM_RELEASE(adapter);
    }
    COM_RELEASE(factory);
    return ok;
}

// The newest desktop image into d->clean: 1 = a new one, 0 = the screen did not change, -1 = lost.
static int dup_grab(Dup *d, int w, int h)
{
    DupFrameInfo fi;
    void *res = NULL, *tex = NULL;
    Mapped mp;
    HRESULT hr;
    int y, result = -1;

    if (!d->dup) return -1;
    ZeroMemory(&fi, sizeof(fi));
    hr = VT(d->dup, 8, HRESULT (WINAPI *)(void *, UINT, DupFrameInfo *, void **))(d->dup, 0, &fi, &res);
    if (hr == DXGI_WAIT_TIMEOUT) return d->have ? 0 : -1;
    if (FAILED(hr)) return -1;   // lost (a UAC prompt, a mode change): the caller reopens
    if (fi.LastPresentTime.QuadPart == 0 && d->have) {   // only the pointer moved
        VT(d->dup, 14, HRESULT (WINAPI *)(void *))(d->dup);
        COM_RELEASE(res);
        return 0;
    }
    if (SUCCEEDED(VT(res, 0, HRESULT (WINAPI *)(void *, const GUID *, void **))(res, &G_IID_TEXTURE2D, &tex))) {
        if (!d->staging) {
            Tex2DDesc td;
            VT(tex, 10, void (WINAPI *)(void *, Tex2DDesc *))(tex, &td);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.SampleCount = 1;
            td.SampleQuality = 0;
            td.Usage = 3;                 // staging
            td.BindFlags = 0;
            td.CPUAccessFlags = 0x20000;  // read
            td.MiscFlags = 0;
            if (td.Format != DXGI_FMT_BGRA ||
                FAILED(VT(d->dev, 5, HRESULT (WINAPI *)(void *, const Tex2DDesc *, const void *, void **))(d->dev, &td, NULL, &d->staging)))
                d->staging = NULL;
        }
        if (d->staging) {
            VT(d->ctx, 47, void (WINAPI *)(void *, void *, void *))(d->ctx, d->staging, tex);
            if (SUCCEEDED(VT(d->ctx, 14, HRESULT (WINAPI *)(void *, void *, UINT, int, UINT, Mapped *))(d->ctx, d->staging, 0, 1, 0, &mp))) {
                int row = w * 4;
                if ((int)mp.RowPitch < row) row = (int)mp.RowPitch;
                for (y = 0; y < h && y < d->clean.h; ++y)
                    memcpy(d->clean.px + (size_t)y * d->clean.w * 4, (BYTE *)mp.pData + (size_t)y * mp.RowPitch, (size_t)row);
                VT(d->ctx, 15, void (WINAPI *)(void *, void *, UINT))(d->ctx, d->staging, 0);
                d->have = TRUE;
                result = 1;
            }
        }
        COM_RELEASE(tex);
    }
    VT(d->dup, 14, HRESULT (WINAPI *)(void *))(d->dup);
    COM_RELEASE(res);
    return result;
}

// One frame of the source into `cap` (source size).
static void grab(Rec *r, Dib *cap, Dib *win, HDC screen, Dup *dup)
{
    if (r->mode == REC_MODE_AIMON) {
        fill(cap, REC_GREEN);
        draw_pet(cap, &r->src);
        return;
    }
    if (r->mode == REC_MODE_WINDOW) {
        RECT wr, fr;
        int ww, wh;
        if (IsIconic(r->window)) return;   // minimised: the last frame stays
        if (!GetWindowRect(r->window, &wr) || !window_frame(r->window, &fr)) return;
        ww = wr.right - wr.left;
        wh = wr.bottom - wr.top;
        if (ww <= 0 || wh <= 0 || ww > 16384 || wh > 16384) return;
        // In front and wholly on the duplicated monitor: cut it out of the desktop image (2 ms; nothing
        // covers a window in front but topmost windows, and Tailmon is left out of the capture). Else
        // PrintWindow draws it alone, covered or not (20-40 ms a frame for a large window).
        if (dup->clean.dc && GetForegroundWindow() == r->window && fr.left >= r->dup_mon.left &&
            fr.top >= r->dup_mon.top && fr.right <= r->dup_mon.right && fr.bottom <= r->dup_mon.bottom) {
            int got = dup_grab(dup, dup->clean.w, dup->clean.h);
            if (got >= 0 && dup->have) {
                int x0 = fr.left - r->dup_mon.left, y0 = fr.top - r->dup_mon.top, y;
                int cw = fr.right - fr.left < cap->w ? fr.right - fr.left : cap->w;
                int ch = fr.bottom - fr.top < cap->h ? fr.bottom - fr.top : cap->h;
                if (cw < cap->w || ch < cap->h) fill(cap, RGB(0, 0, 0));
                for (y = 0; y < ch; ++y)
                    memcpy(cap->px + (size_t)y * cap->w * 4, dup->clean.px + ((size_t)(y0 + y) * dup->clean.w + x0) * 4,
                           (size_t)cw * 4);
                if (r->cursor) draw_cursor(cap->dc, fr.left, fr.top);
                return;
            }
            if (got < 0) {   // lost: try again next frame, PrintWindow for this one
                dup_close(dup);
                dup->have = FALSE;
                if (++dup->fails > 50 || !dup_open(dup, &r->dup_mon)) dib_free(&dup->clean);
            }
        }
        if (win->w != ww || win->h != wh) {
            dib_free(win);
            if (!dib_make(win, ww, wh)) return;
        }
        if (!PrintWindow(r->window, win->dc, PW_RENDERFULLCONTENT))
            BitBlt(win->dc, 0, 0, ww, wh, screen, wr.left, wr.top, SRCCOPY | CAPTUREBLT);
        fill(cap, RGB(0, 0, 0));
        BitBlt(cap->dc, 0, 0, cap->w, cap->h, win->dc, fr.left - wr.left, fr.top - wr.top, SRCCOPY);
        if (r->cursor) draw_cursor(cap->dc, fr.left, fr.top);
        return;
    }
    if (dup->clean.dc) {
        int got = dup_grab(dup, cap->w, cap->h);
        if (got < 0 && dup->fails < 50) {
            // Lost: open it again (the desktop may be back after a UAC prompt or a mode change).
            dup_close(dup);
            dup->have = FALSE;
            if (dup_open(dup, &r->src)) got = dup_grab(dup, cap->w, cap->h);
            if (got < 0 && ++dup->fails == 50) app_log(L"record: screen duplication lost; GDI from now on");
        }
        if (got >= 0 && dup->have) {
            memcpy(cap->px, dup->clean.px, (size_t)cap->w * cap->h * 4);
            if (r->cursor) draw_cursor(cap->dc, r->src.left, r->src.top);
            return;
        }
    }
    BitBlt(cap->dc, 0, 0, cap->w, cap->h, screen, r->src.left, r->src.top, SRCCOPY | CAPTUREBLT);
    if (r->cursor) draw_cursor(cap->dc, r->src.left, r->src.top);
}

static DWORD WINAPI audio_thread(LPVOID param);

// Starts the devices and the thread that places their sound (r->t0 is set).
static void audio_start(Rec *r)
{
    if (!r->use_sys && !r->use_mic) return;
    r->audio_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (r->use_sys && FAILED(r->ac->v->Start(r->ac))) app_log(L"record: the system sound did not start");
    if (r->use_mic && FAILED(r->mac->v->Start(r->mac))) app_log(L"record: the microphone did not start");
    if (r->audio_stop) r->audio_thread = CreateThread(NULL, 0, audio_thread, r, 0, NULL);
    if (!r->audio_thread) app_log(L"record: the sound did not start");
}

static DWORD WINAPI capture_thread(LPVOID param)
{
    Rec *r = (Rec *)param;
    Dib cap = {0}, out = {0}, win = {0};
    Dup dup;
    HDC screen = NULL;
    LARGE_INTEGER f;
    LONGLONG interval, next = 0;
    long n = 0;
    HRESULT hr;
    BOOL mf = FALSE;
    RecResult *res;

    DWORD began = GetTickCount(), grab_ms = 0;
    ZeroMemory(&dup, sizeof(dup));
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    (void)hr;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    timeBeginPeriod(1);   // the waits between frames are a few ms: 60 fps needs 1 ms timer steps
    QueryPerformanceFrequency(&f);
    r->qpf = f.QuadPart ? f.QuadPart : 1;
    InitializeCriticalSection(&r->wlock);
    if (!mf_load()) { snprintf(r->why, sizeof(r->why), "Media Foundation is not installed"); goto done; }
    if (FAILED(mf_startup(MF_VERSION_70, 0))) { snprintf(r->why, sizeof(r->why), "Media Foundation did not start"); goto done; }
    mf = TRUE;
    if (r->audio || r->mic) {
        r->audio_opener = CreateThread(NULL, 0, audio_open_thread, r, 0, NULL);
        if (!r->audio_opener) r->audio = r->mic = FALSE;
    }
    r->hardware = r->mode != REC_MODE_AUDIO;
    if (r->mode == REC_MODE_AUDIO) {
        if (!writer_open(r, FALSE)) goto done;
        r->t0 = qpc_100ns(r);
        audio_start(r);
        app_log(L"record: sound only%ls%ls", r->use_sys ? L", system sound" : L"", r->use_mic ? L", microphone" : L"");
        WaitForSingleObject(r->stop_event, INFINITE);
        r->duration = qpc_100ns(r) - r->t0;
        n = 1;
        goto finish;
    }
    if (!writer_open(r, TRUE)) {
        app_log(L"record: hardware encoder: %hs; trying the software one", r->why);
        r->why[0] = 0;
        r->hardware = FALSE;
        if (!writer_open(r, FALSE)) goto done;
    }
    if (!dib_make(&cap, r->src_w, r->src_h) ||
        ((r->w != r->src_w || r->h != r->src_h) && !dib_make(&out, r->w, r->h))) {
        snprintf(r->why, sizeof(r->why), "out of memory for a %dx%d picture", r->src_w, r->src_h);
        goto finish;
    }
    if (out.dc) {
        SetStretchBltMode(out.dc, HALFTONE);
        SetBrushOrgEx(out.dc, 0, 0, NULL);
    }
    fill(&cap, r->mode == REC_MODE_AIMON ? REC_GREEN : RGB(0, 0, 0));
    screen = GetDC(NULL);
    if (r->mode == REC_MODE_SCREEN) {
        if (dib_make(&dup.clean, r->src_w, r->src_h) && dup_open(&dup, &r->src))
            r->duplication = TRUE;
        else
            dib_free(&dup.clean);
    } else if (r->mode == REC_MODE_WINDOW) {
        monitor_rect(MonitorFromWindow(r->window, MONITOR_DEFAULTTONEAREST), &r->dup_mon);
        if (dib_make(&dup.clean, r->dup_mon.right - r->dup_mon.left, r->dup_mon.bottom - r->dup_mon.top) &&
            dup_open(&dup, &r->dup_mon))
            r->duplication = TRUE;
        else
            dib_free(&dup.clean);
    }
    interval = 10000000LL / r->fps;
    r->t0 = qpc_100ns(r);
    audio_start(r);
    app_log(L"record: first frame %lu ms after the start%ls%ls%ls%ls%ls", GetTickCount() - began,
            r->use_sys ? L", with sound" : L"", r->use_mic ? L", with microphone" : L"",
            r->split ? L" (two tracks)" : L"", r->hardware ? L", hardware encoder" : L"",
            r->duplication ? L", desktop duplication" : L"");
    for (;;) {
        LONGLONG now = qpc_100ns(r) - r->t0, wait;
        Dib *frame = out.dc ? &out : &cap;
        DWORD t = GetTickCount();
        if (r->mode == REC_MODE_WINDOW && !IsWindow(r->window)) { r->window_gone = TRUE; break; }
        grab(r, &cap, &win, screen, &dup);
        if (out.dc)
            StretchBlt(out.dc, 0, 0, out.w, out.h, cap.dc, 0, 0, cap.w, cap.h, SRCCOPY);
        GdiFlush();
        if (!write_sample(r, r->vstream, frame->px, (DWORD)frame->w * frame->h * 4, next, interval)) break;
        grab_ms += GetTickCount() - t;
        ++n;
        r->duration = next + interval;
        // The next frame is the next slot after now: a slow capture skips slots, never piles up.
        now = qpc_100ns(r) - r->t0;
        next = (now / interval + 1) * interval;
        wait = (next - now) / 10000;
        if (WaitForSingleObject(r->stop_event, (DWORD)(wait > 0 ? wait : 0)) == WAIT_OBJECT_0) break;
    }
    if (n) app_log(L"record: %ld frames in %ld ms, %lu ms each to take and hand over", n,
                   (long)(r->duration / 10000), (unsigned long)(grab_ms / (DWORD)n));
finish:
    SetEvent(r->stop_event);
    if (r->audio_stop) SetEvent(r->audio_stop);   // r->duration is final: the sound ends exactly there
    if (r->audio_thread) {
        WaitForSingleObject(r->audio_thread, 5000);
        CloseHandle(r->audio_thread);
        r->audio_thread = NULL;
    }
    if (r->audio_stop) { CloseHandle(r->audio_stop); r->audio_stop = NULL; }
    audio_close(r);
    if (r->writer) {
        hr = r->writer->v->Finalize(r->writer);
        if (FAILED(hr) && !r->why[0]) snprintf(r->why, sizeof(r->why), "the video could not be finished (0x%08lx)", (unsigned long)hr);
        r->ok = SUCCEEDED(hr) && n > 0;
        REL(r->writer);
    }
done:
    if (r->audio_opener) {
        WaitForSingleObject(r->audio_opener, 10000);
        CloseHandle(r->audio_opener);
        r->audio_opener = NULL;
    }
    if (screen) ReleaseDC(NULL, screen);
    dib_free(&cap);
    dib_free(&out);
    dib_free(&win);
    dup_close(&dup);
    dib_free(&dup.clean);
    audio_close(r);
    if (mf) mf_shutdown();
    timeEndPeriod(1);
    CoUninitialize();
    r->frames = n;
    res = (RecResult *)calloc(1, sizeof(*res));
    if (res) {
        res->ok = r->ok;
        res->window_gone = r->window_gone;
        res->audio = r->use_sys || r->use_mic;
        res->mic_failed = r->mic_asked && !r->use_mic;
        res->duration = r->duration;
        res->frames = n;
        wcscpy(res->path, r->path);
        memcpy(res->why, r->why, sizeof(res->why));
        if (!g_main_wnd || !PostMessageW(g_main_wnd, WM_APP_RECORD_DONE, 0, (LPARAM)res)) free(res);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Sound thread

#define AUDIO_CHUNK 4800   // frames per sample written (100 ms at 48 kHz)
#define AUDIO_FIFO (1 << 19)

// One AAC stream's feed: the mix of its sources (system, mic), or one source alone.
typedef struct {
    DWORD stream;
    RmFifo *sys, *mic;
    float gain;           // of the mic
    int soft;             // both sources: the soft limiter
    LONGLONG written;     // frames handed to the sink
} AudTrack;

// Hands the sink every whole chunk both sources have, as long as it stays within `limit` frames (the
// clock minus a margin, so a stop can still cut the tail); final: everything that is left.
static void track_flush(Rec *r, AudTrack *t, LONGLONG limit, BOOL final, int16_t *bs, int16_t *bm, int16_t *bo)
{
    for (;;) {
        size_t n = rm_ready(t->sys, t->mic);
        if (n > AUDIO_CHUNK) n = AUDIO_CHUNK;
        if (!n) break;
        if (!final && (n < AUDIO_CHUNK || t->written + (LONGLONG)n > limit)) break;
        if (t->sys) rm_fifo_pop(t->sys, bs, n);
        if (t->mic) rm_fifo_pop(t->mic, bm, n);
        rm_mix(bo, t->sys ? bs : NULL, t->mic ? bm : NULL, n, t->gain, t->soft);
        write_sample(r, t->stream, bo, (DWORD)n * 4, t->written * 10000000LL / r->rate, (LONGLONG)n * 10000000LL / r->rate);
        t->written += (LONGLONG)n;
    }
}

// Reads what a capture stream has, and puts each packet where its device stamped it.
static void drain(Rec *r, CaptureClient *cc, BOOL is_float, int ch, int block, RmClock *clk, RmFifo *fifo,
                  int16_t **conv, size_t *cap)
{
    UINT32 size = 0;
    while (SUCCEEDED(cc->v->GetNextPacketSize(cc, &size)) && size > 0) {
        BYTE *data = NULL;
        UINT32 frames = 0;
        DWORD flags = 0;
        UINT64 pos = 0, qpc = 0;
        int64_t at;
        if (FAILED(cc->v->GetBuffer(cc, &data, &frames, &flags, &pos, &qpc))) break;
        if (frames > *cap) {
            int16_t *p = (int16_t *)realloc(*conv, (size_t)frames * 4);
            if (!p) { cc->v->ReleaseBuffer(cc, frames); break; }
            *conv = p;
            *cap = frames;
        }
        rm_convert(*conv, data, frames, ch, block, is_float, (flags & BUFFER_SILENT) != 0);
        cc->v->ReleaseBuffer(cc, frames);
        if ((flags & BUFFER_TSERR) || qpc == 0)   // no usable stamp: the packet follows the last
            at = clk->pos;
        else
            at = ((int64_t)qpc - r->t0) * clk->rate / 10000000;
        rm_place(clk, fifo, at, *conv, frames, (flags & BUFFER_DISCONT) != 0);
    }
}

static DWORD WINAPI audio_thread(LPVOID param)
{
    Rec *r = (Rec *)param;
    RmFifo fs, fm;
    RmClock cs, cm;
    AudTrack tr[2];
    int ntr = 0, i;
    BOOL us = r->use_sys, um = r->use_mic;
    int16_t *conv = NULL, *buf = (int16_t *)malloc((size_t)AUDIO_CHUNK * 4 * 3);
    size_t conv_cap = 0;
    float gain = rm_gain_of(r->mic_gain);
    int64_t now, end;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    (void)hr;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    memset(&fs, 0, sizeof(fs));
    memset(&fm, 0, sizeof(fm));
    if (!buf || (us && !rm_fifo_init(&fs, AUDIO_FIFO)) || (um && !rm_fifo_init(&fm, AUDIO_FIFO))) {
        app_log(L"record: no memory for the sound");
        goto out;
    }
    rm_clock_init(&cs, r->rate);
    rm_clock_init(&cm, r->rate);
    memset(tr, 0, sizeof(tr));
    if (r->split) {
        tr[0].stream = r->astream; tr[0].sys = &fs; tr[0].gain = 1.0f;
        tr[1].stream = r->mstream; tr[1].mic = &fm; tr[1].gain = gain;
        ntr = 2;
    } else {
        tr[0].stream = r->astream;
        tr[0].sys = us ? &fs : NULL;
        tr[0].mic = um ? &fm : NULL;
        tr[0].gain = gain;
        tr[0].soft = us && um;
        ntr = 1;
    }
    while (WaitForSingleObject(r->audio_stop, 10) == WAIT_TIMEOUT) {
        now = (int64_t)((qpc_100ns(r) - r->t0) * r->rate / 10000000);
        if (us) drain(r, r->cc, r->a_float, r->a_ch, r->a_block, &cs, &fs, &conv, &conv_cap);
        if (um) drain(r, r->mcc, FALSE, 2, 4, &cm, &fm, &conv, &conv_cap);
        // A stream that has nothing to say (nothing playing) is kept as long as the clock.
        if (us) rm_idle(&cs, &fs, now);
        if (um) rm_idle(&cm, &fm, now);
        for (i = 0; i < ntr; ++i) track_flush(r, &tr[i], now - r->rate / 10, FALSE, buf, buf + AUDIO_CHUNK * 2, buf + AUDIO_CHUNK * 4);
    }
    // The end is the video's (or the clock's, sound only): every stream exactly that long.
    if (us) drain(r, r->cc, r->a_float, r->a_ch, r->a_block, &cs, &fs, &conv, &conv_cap);
    if (um) drain(r, r->mcc, FALSE, 2, 4, &cm, &fm, &conv, &conv_cap);
    end = (int64_t)(r->duration * r->rate / 10000000);
    if (us) rm_finish(&cs, &fs, end);
    if (um) rm_finish(&cm, &fm, end);
    for (i = 0; i < ntr; ++i) track_flush(r, &tr[i], 0, TRUE, buf, buf + AUDIO_CHUNK * 2, buf + AUDIO_CHUNK * 4);
    app_log(L"record: sound %ld ms; system +%ld/-%ld samples zeros %ld ms, microphone +%ld/-%ld samples zeros %ld ms",
            (long)(end * 1000 / r->rate), (long)cs.dups, (long)cs.drops, (long)(cs.pad_total * 1000 / r->rate),
            (long)cm.dups, (long)cm.drops, (long)(cm.pad_total * 1000 / r->rate));
out:
    rm_fifo_free(&fs);
    rm_fifo_free(&fm);
    free(buf);
    free(conv);
    CoUninitialize();
    return 0;
}

// ---------------------------------------------------------------------------
// UI thread: the indicator (a small red label, left out of every capture)

typedef BOOL (WINAPI *SetAffinityFn)(HWND, DWORD);

static void indicator_text(WCHAR *buf, int cch)
{
    DWORD s = recorder_elapsed_ms() / 1000;
    WCHAR hk[64];
    format_hotkey(&g_cfg.record_hotkey, hk, 64);
    _snwprintf(buf, (size_t)cch, TX(T_REC_STATUS), (unsigned long)(s / 60),
               (unsigned long)(s % 60), hk);
    buf[cch - 1] = 0;
}

static LRESULT CALLBACK ind_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT rc;
        WCHAR text[96];
        UINT dpi = dpi_for_monitor(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST));
        HFONT font = CreateFontW(-MulDiv(13, (int)dpi, 96), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                 CLEARTYPE_QUALITY, 0, L"Segoe UI"), old;
        HBRUSH bg = CreateSolidBrush(RGB(200, 30, 30));
        GetClientRect(w, &rc);
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        old = (HFONT)SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        indicator_text(text, 96);
        DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_LBUTTONUP:
        recorder_stop();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        SetCursor(LoadCursor(NULL, IDC_HAND));
        return TRUE;
    default:
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void indicator_place(void)
{
    UINT dpi;
    int w, h;
    MONITORINFO mi;
    HMONITOR mon;
    if (!g_indicator) return;
    mon = MonitorFromRect(&g_ind_monitor, MONITOR_DEFAULTTONEAREST);
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;
    dpi = dpi_for_monitor(mon);
    w = MulDiv(210, (int)dpi, 96);
    h = MulDiv(26, (int)dpi, 96);
    SetWindowPos(g_indicator, HWND_TOPMOST, (mi.rcWork.left + mi.rcWork.right - w) / 2, mi.rcWork.top + MulDiv(6, (int)dpi, 96),
                 w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void indicator_open(const RECT *monitor)
{
    static BOOL registered;
    SetAffinityFn affinity;
    if (!registered) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ind_proc;
        wc.hInstance = g_hinst;
        wc.lpszClassName = IND_CLASS;
        wc.hCursor = LoadCursor(NULL, IDC_HAND);
        registered = RegisterClassExW(&wc) != 0;
    }
    g_ind_monitor = *monitor;
    if (!g_indicator)
        g_indicator = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, IND_CLASS, L"Aimon REC",
                                      WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_hinst, NULL);
    if (!g_indicator) return;
    // Left out of the video (Windows 10 2004 and later); older Windows records it.
    affinity = (SetAffinityFn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowDisplayAffinity");
    if (affinity && !affinity(g_indicator, WDA_EXCLUDEFROMCAPTURE))
        app_log(L"record: the indicator cannot be left out of the video (%lu)", GetLastError());
    indicator_place();
    SetTimer(g_main_wnd, RECORD_TIMER, 500, NULL);
}

static void indicator_close(void)
{
    if (g_main_wnd) KillTimer(g_main_wnd, RECORD_TIMER);
    if (g_indicator) DestroyWindow(g_indicator);
    g_indicator = NULL;
}

void recorder_on_timer(void)
{
    if (g_indicator) {
        InvalidateRect(g_indicator, NULL, FALSE);
        SetWindowPos(g_indicator, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    tailmon_presence_menu_changed();
}

// ---------------------------------------------------------------------------
// UI thread: start, stop

// Creates every missing folder of path (a record_folder several levels deep).
static void make_dirs(const WCHAR *path)
{
    WCHAR buf[MAX_PATH];
    size_t i, n = wcslen(path);
    if (n >= MAX_PATH) return;
    wcscpy(buf, path);
    for (i = 3; i <= n; ++i) {
        if (buf[i] == L'\\' || buf[i] == L'/' || buf[i] == 0) {
            WCHAR keep = buf[i];
            buf[i] = 0;
            CreateDirectoryW(buf, NULL);
            buf[i] = keep;
        }
    }
}

static BOOL video_folder(WCHAR *out, int cch)
{
    WCHAR base[MAX_PATH];
    if (g_cfg.record_folder[0]) {
        DWORD n = ExpandEnvironmentStringsW(g_cfg.record_folder, out, (DWORD)cch);
        if (n == 0 || n > (DWORD)cch) return FALSE;
    } else {
        if (FAILED(SHGetFolderPathW(NULL, CSIDL_MYVIDEO | CSIDL_FLAG_CREATE, NULL, 0, base))) return FALSE;
        _snwprintf(out, (size_t)cch, L"%ls\\Aimon", base);
        out[cch - 1] = 0;
    }
    make_dirs(out);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

// A window worth recording: visible, top-level, not ours, not the desktop or the taskbar.
static HWND recordable(HWND w)
{
    WCHAR cls[64];
    DWORD pid = 0;
    if (!w) return NULL;
    w = GetAncestor(w, GA_ROOT);
    if (!w || !IsWindowVisible(w)) return NULL;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return NULL;
    if (GetClassNameW(w, cls, 64) &&
        (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0 ||
         wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0))
        return NULL;
    return w;
}

void monitor_rect(HMONITOR mon, RECT *out)
{
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) *out = mi.rcMonitor;
    else SetRect(out, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
}

static const WCHAR *mode_label(int mode)
{
    switch (mode) {
    case REC_MODE_WINDOW: return TX(T_REC_MODE_WINDOW);              // 창
    case REC_MODE_AIMON:  return L"Aimon";
    case REC_MODE_AUDIO:  return TX(T_REC_MODE_AUDIO);               // 음성
    default:              return TX(T_REC_MODE_SCREEN);        // 화면
    }
}

// A window recording shows the window, not Tailmon walking over it: she is left out of every capture
// while it runs (Windows 10 2004 and later; elsewhere she may show where she overlaps the window).
static void pet_affinity(BOOL exclude)
{
    SetAffinityFn affinity = (SetAffinityFn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowDisplayAffinity");
    HWND pet = FindWindowW(SECRETARY_PET_CLASS, NULL);
    if (affinity && pet && !affinity(pet, exclude ? WDA_EXCLUDEFROMCAPTURE : 0) && exclude)
        app_log(L"record: Tailmon cannot be left out of the window recording (%lu)", GetLastError());
}

void recorder_start(int mode, HWND window)
{
    Rec *r;
    WCHAR folder[MAX_PATH];
    SYSTEMTIME st;
    POINT pt;
    HWND pet;
    double f = 1.0;

    if (g_rec || !g_cfg.module_record) return;
    if (mode == REC_MODE_WINDOW && !(window = recordable(window))) {
        tray_balloon(TX(T_REC_TITLE), TX(T_REC_NO_WINDOW));   // 녹화할 창을 찾지 못해서 화면을 녹화해요.
        mode = REC_MODE_SCREEN;
    }
    if (mode == REC_MODE_AUDIO && !g_cfg.record_audio && !g_cfg.record_mic) {
        notice_post(NOTICE_VOICE_NONE);       // 음성만 honours both switches (F3, board #139): nothing to record, so it says why and does not start
        return;
    }
    r = (Rec *)calloc(1, sizeof(*r));
    if (!r) return;
    r->mode = mode;
    r->window = window;
    r->fps = g_cfg.record_fps < 10 ? 10 : g_cfg.record_fps > 60 ? 60 : g_cfg.record_fps;
    r->audio = g_cfg.record_audio != 0;
    r->mic = r->mic_asked = g_cfg.record_mic != 0;
    r->mic_gain = g_cfg.record_mic_gain;
    r->kbps = g_cfg.record_audio_kbps;
    r->tracks = g_cfg.record_tracks;
    wcsncpy(r->mic_dev, g_cfg.record_mic_device, MIC_DEVICE_CCH - 1);
    r->cursor = g_cfg.record_cursor != 0 && mode != REC_MODE_AIMON;
    GetCursorPos(&pt);
    if (mode == REC_MODE_WINDOW) {
        window_frame(window, &r->src);
    } else if (mode == REC_MODE_AIMON && (pet = FindWindowW(SECRETARY_PET_CLASS, NULL)) != NULL && IsWindowVisible(pet)) {
        monitor_rect(MonitorFromWindow(pet, MONITOR_DEFAULTTONEAREST), &r->src);
    } else {
        monitor_rect(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &r->src);
    }
    r->src_w = (r->src.right - r->src.left) & ~1;
    r->src_h = (r->src.bottom - r->src.top) & ~1;
    if (r->src_w < 32 || r->src_h < 32) {
        tray_balloon(TX(T_REC_TITLE), TX(T_REC_TOO_SMALL));
        free(r);
        return;
    }
    if (r->src_w > REC_MAX_W) f = (double)REC_MAX_W / r->src_w;
    if (r->src_h * f > REC_MAX_H) f = (double)REC_MAX_H / r->src_h;
    r->w = ((int)(r->src_w * f)) & ~1;
    r->h = ((int)(r->src_h * f)) & ~1;
    if (!video_folder(folder, MAX_PATH)) {
        tray_balloon(TX(T_REC_TITLE), TX(T_REC_NO_FOLDER));
        free(r);
        return;
    }
    GetLocalTime(&st);
    _snwprintf(r->path, MAX_PATH + 63, L"%ls\\Aimon %04u-%02u-%02u %02u.%02u.%02u %ls.%ls", folder, st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond, mode_label(mode),
               mode == REC_MODE_AUDIO ? L"m4a" : L"mp4");
    r->path[MAX_PATH + 63] = 0;
    r->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (mode == REC_MODE_AIMON) {
        pet_lock_init();
        InterlockedExchange(&g_pet_wanted, 1);
    }
    r->thread = r->stop_event ? CreateThread(NULL, 0, capture_thread, r, 0, NULL) : NULL;
    if (!r->thread) {
        InterlockedExchange(&g_pet_wanted, 0);
        if (r->stop_event) CloseHandle(r->stop_event);
        free(r);
        tray_balloon(TX(T_REC_TITLE), TX(T_REC_START_FAIL));
        return;
    }
    if (mode == REC_MODE_WINDOW) pet_affinity(TRUE);
    g_rec = r;
    InterlockedExchange(&g_running, 1);
    g_started_tick = GetTickCount();
    app_log(L"record: %ls %dx%d -> %dx%d at %d fps%ls%ls (%d kbit/s, %ls): %ls", record_mode_name(mode), r->src_w, r->src_h,
            r->w, r->h, r->fps, r->audio ? L" with sound" : L"", r->mic ? L" and microphone" : L"",
            r->kbps > 192 ? 192 : r->kbps, record_tracks_name(r->tracks), r->path);
    indicator_open(&r->src);
    tray_update();
    tailmon_presence_menu_changed();
}

void recorder_stop(void)
{
    if (g_rec) SetEvent(g_rec->stop_event);
}

BOOL recorder_running(void)
{
    return InterlockedCompareExchange(&g_running, 0, 0) != 0;
}

DWORD recorder_elapsed_ms(void)
{
    return recorder_running() ? GetTickCount() - g_started_tick : 0;
}

static void finished(void)
{
    Rec *r = g_rec;
    if (r && r->mode == REC_MODE_WINDOW) pet_affinity(FALSE);
    g_rec = NULL;
    InterlockedExchange(&g_running, 0);
    InterlockedExchange(&g_pet_wanted, 0);
    indicator_close();
    if (r) {
        if (r->thread) CloseHandle(r->thread);
        if (r->stop_event) CloseHandle(r->stop_event);
        DeleteCriticalSection(&r->wlock);
        free(r);
    }
    tray_update();
    tailmon_presence_menu_changed();
}

static WCHAR g_last_file[MAX_PATH + 64];

void recorder_on_done(LPARAM lp)
{
    RecResult *res = (RecResult *)lp;
    if (g_rec && g_rec->thread) WaitForSingleObject(g_rec->thread, 2000);
    finished();
    if (!res) return;
    if (res->ok) {
        WCHAR text[300], nosound[64];
        const WCHAR *name = wcsrchr(res->path, L'\\');
        long s = (long)(res->duration / 10000000);
        wcscpy(g_last_file, res->path);
        nosound[0] = 0;
        if (!res->audio) wcsncat(nosound, TX(T_REC_NO_SOUND), 30);
        else if (res->mic_failed) wcsncat(nosound, TX(T_REC_NO_MIC), 30);   // the microphone was asked for and is not in it
        _snwprintf(text, 299, TX(T_REC_SAVED_TEXT),
                   name ? name + 1 : res->path, s / 60, s % 60, nosound,
                   res->window_gone ? TX(T_REC_WINDOW_GONE) : L"");
        text[299] = 0;
        tray_balloon_record(TX(T_REC_SAVED), text);   // 녹화 저장됨 ... 클릭하면 폴더가 열려요.
        app_log(L"record: saved %ld frames, %ld s: %ls", res->frames, s, res->path);
    } else {
        WCHAR text[300];
        _snwprintf(text, 299, TX(T_REC_FAILED), res->why[0] ? res->why : "unknown");
        text[299] = 0;
        tray_balloon(TX(T_REC_TITLE), text);
        app_log(L"record: failed: %hs", res->why);
        DeleteFileW(res->path);
    }
    free(res);
}

void recorder_shutdown(void)
{
    if (!g_rec) return;
    SetEvent(g_rec->stop_event);
    if (WaitForSingleObject(g_rec->thread, 15000) != WAIT_OBJECT_0) {   // Finalize writes the file's index
        // Still finishing: the process ends around it; freeing its state now would pull it from under it.
        app_log(L"record: still saving at quit; the file may be cut");
        g_rec = NULL;
        InterlockedExchange(&g_running, 0);
        indicator_close();
        return;
    }
    {
        MSG m;   // its result, if it posted one
        while (PeekMessageW(&m, g_main_wnd, WM_APP_RECORD_DONE, WM_APP_RECORD_DONE, PM_REMOVE)) free((void *)m.lParam);
    }
    finished();
}

void recorder_config_changed(void)
{
    if (!g_cfg.module_record) recorder_stop();
    if (g_indicator) InvalidateRect(g_indicator, NULL, FALSE);
}

void recorder_open_folder(void)
{
    WCHAR folder[MAX_PATH], args[MAX_PATH + 80];
    if (g_last_file[0] && GetFileAttributesW(g_last_file) != INVALID_FILE_ATTRIBUTES) {
        _snwprintf(args, MAX_PATH + 79, L"/select,\"%ls\"", g_last_file);
        args[MAX_PATH + 79] = 0;
        ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
    } else if (video_folder(folder, MAX_PATH)) {
        ShellExecuteW(NULL, L"open", folder, NULL, NULL, SW_SHOWNORMAL);
    }
}

// ---------------------------------------------------------------------------
// UI thread: the hotkey and its menu

#define RM_SCREEN 1
#define RM_WINDOW 2
#define RM_AIMON  3
#define RM_FOLDER 4
#define RM_SNIP   5
#define RM_AUDIO  6

void recorder_remember_front(HWND front)
{
    HWND w = recordable(front);
    if (w) g_last_front = w;
}

HWND recorder_front(void)
{
    return g_last_front && IsWindow(g_last_front) ? g_last_front : NULL;
}

void recorder_hotkey(HWND front)
{
    HMENU m;
    POINT pt;
    WCHAR text[200], title[80];
    HWND win;
    UINT cmd;

    if (g_rec) { recorder_stop(); return; }
    if (!g_cfg.module_record) return;
    win = recordable(front);
    if (win) g_last_front = win;
    if (g_cfg.record_mode != REC_MODE_ASK) {
        recorder_start(g_cfg.record_mode, win);
        return;
    }
    m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING, RM_SCREEN, TX(T_REC_MENU_SCREEN));   // 화면 녹화 (이 모니터)
    title[0] = 0;
    if (win) GetWindowTextW(win, title, 48);
    if (wcslen(title) >= 47) wcscpy(title + 44, L"...");
    _snwprintf(text, 199, TX(T_REC_MENU_WINDOW), win ? (title[0] ? title : TX(T_NO_TITLE)) : TX(T_NONE));
    text[199] = 0;
    AppendMenuW(m, MF_STRING | (win ? 0 : MF_GRAYED), RM_WINDOW, text);
    AppendMenuW(m, MF_STRING, RM_AIMON, TX(T_REC_MENU_AIMON));   // 아이몬만 녹화 (초록 배경)
    AppendMenuW(m, MF_STRING, RM_SNIP, TX(T_SNIP_MENU));         // 캡처 (the snipping tool, snip.c)
    AppendMenuW(m, MF_STRING, RM_AUDIO, TX(T_REC_MENU_AUDIO));   // 음성만 녹음 (.m4a); keys 1-3 record, 4 captures, 5 the voice
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, RM_FOLDER, TX(T_REC_MENU_FOLDER));                  // 녹화 폴더 열기
    GetCursorPos(&pt);
    SetForegroundWindow(g_main_wnd);
    cmd = secretary_card_menu(m, pt, g_main_wnd);
    DestroyMenu(m);
    PostMessageW(g_main_wnd, WM_NULL, 0, 0);
    // Give the front back before the first frame, so a window recording starts on the window itself.
    if (win) SetForegroundWindow(win);
    switch (cmd) {
    case RM_SCREEN: recorder_start(REC_MODE_SCREEN, NULL); break;
    case RM_WINDOW: recorder_start(REC_MODE_WINDOW, win); break;
    case RM_AIMON:  recorder_start(REC_MODE_AIMON, NULL); break;
    case RM_AUDIO:  recorder_start(REC_MODE_AUDIO, NULL); break;
    case RM_FOLDER: recorder_open_folder(); break;
    case RM_SNIP:   snip_open(-1); break;
    default: break;
    }
}
