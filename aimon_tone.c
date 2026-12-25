// aimon_tone.c: an alarm's own music (F4; docs/SERVER.md "알람"): the cache of the files, the part decoded to PCM with
// Media Foundation (a Source Reader, by hand as in recorder.c: MinGW.org has no mf headers), the WAV the ring loops
// in memory, and the preview of a part. The server holds the file under its content hash `k`; an alarm's `tone` is
// {k, n, s, e}: the file's hash and name, the part's start and end in ms.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mmsystem.h>
#include <wininet.h>
#include <wincrypt.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "common.h"

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800c
#endif
#ifndef PROV_RSA_AES
#define PROV_RSA_AES 24
#endif
#ifndef CRYPT_VERIFYCONTEXT
#define CRYPT_VERIFYCONTEXT 0xF0000000
#endif

#define TONE_MAX_BYTES (40LL * 1024 * 1024)

// ---------------------------------------------------------------------------
// The tone: validation and the cache path (pure)

BOOL tone_hex_ok(const char *k)
{
    int i;
    if (!k || strlen(k) != 64) return FALSE;
    for (i = 0; i < 64; ++i)
        if (!((k[i] >= '0' && k[i] <= '9') || (k[i] >= 'a' && k[i] <= 'f'))) return FALSE;
    return TRUE;
}

// The file's extension from its name: lowercase, one of the accepted kinds; NULL for anything else (ogg, opus, none).
const char *tone_ext(const char *name)
{
    static const char *const ok[] = {"mp3", "m4a", "aac", "wav", "flac"};
    const char *dot = name ? strrchr(name, '.') : NULL;
    char low[8];
    size_t i, n;
    if (!dot) return NULL;
    n = strlen(dot + 1);
    if (n == 0 || n >= sizeof(low)) return NULL;
    for (i = 0; i < n; ++i) low[i] = (char)((dot[1 + i] >= 'A' && dot[1 + i] <= 'Z') ? dot[1 + i] + 32 : dot[1 + i]);
    low[n] = 0;
    for (i = 0; i < sizeof(ok) / sizeof(ok[0]); ++i) if (strcmp(low, ok[i]) == 0) return ok[i];
    return NULL;
}

BOOL tone_valid(const AlarmTone *t)
{
    return t && tone_hex_ok(t->k) && tone_ext(t->n) && t->s >= 0 && t->e > t->s && t->e - t->s <= TONE_MAX_MS;
}

// <settings dir>\tones\<k>.<ext> (the folder is made when the file is stored)
BOOL tone_dir(WCHAR *out, int cch)
{
    const WCHAR *ini = config_path(), *slash = wcsrchr(ini, L'\\');
    size_t dir = slash ? (size_t)(slash - ini) : 0;
    if (!dir || dir + 8 >= (size_t)cch) return FALSE;
    memcpy(out, ini, dir * sizeof(WCHAR));
    lstrcpynW(out + dir, L"\\tones", cch - (int)dir);
    return TRUE;
}

BOOL tone_path(const AlarmTone *t, WCHAR *out, int cch)
{
    WCHAR dir[APP_PATH_MAX];
    const char *ext = t ? tone_ext(t->n) : NULL;
    if (!ext || !tone_hex_ok(t->k) || !tone_dir(dir, APP_PATH_MAX)) return FALSE;
    return _snwprintf(out, (size_t)cch, L"%ls\\%hs.%hs", dir, t->k, ext) > 0 && (out[cch - 1] = 0, TRUE);
}

// ---------------------------------------------------------------------------
// WAV (pure)

static void put32(BYTE *p, DWORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24); }

// a WAV of 16-bit PCM around `n` bytes already at wav + 44
static void wav_header(BYTE *wav, DWORD n, int rate, int ch)
{
    memcpy(wav, "RIFF", 4);
    put32(wav + 4, 36 + n);
    memcpy(wav + 8, "WAVEfmt ", 8);
    put32(wav + 16, 16);
    put32(wav + 20, 1 | (DWORD)ch << 16);
    put32(wav + 24, (DWORD)rate);
    put32(wav + 28, (DWORD)(rate * ch * 2));
    put32(wav + 32, (DWORD)(ch * 2) | 16 << 16);
    memcpy(wav + 36, "data", 4);
    put32(wav + 40, n);
}

// `dst` = `src` (a WAV from tone_decode) with every sample times `gain` (0..1), clipped. dst holds `len` bytes.
void tone_wav_scaled(const BYTE *src, DWORD len, BYTE *dst, double gain)
{
    DWORD i;
    if (len < 44) return;
    memcpy(dst, src, 44);
    for (i = 44; i + 1 < len; i += 2) {
        int v = (int)((short)(src[i] | src[i + 1] << 8) * gain);
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        dst[i] = (BYTE)v;
        dst[i + 1] = (BYTE)(v >> 8);
    }
}

// ---------------------------------------------------------------------------
// Media Foundation Source Reader, by hand

typedef struct ToneAttrsVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    void *GetItem, *GetItemType, *CompareItem, *Compare;
    HRESULT (WINAPI *GetUINT32)(void *, const GUID *, UINT32 *);
    void *GetUINT64, *GetDouble, *GetGUID, *GetStringLength, *GetString, *GetAllocatedString, *GetBlobSize, *GetBlob,
         *GetAllocatedBlob, *GetUnknown, *SetItem, *DeleteItem, *DeleteAllItems;
    HRESULT (WINAPI *SetUINT32)(void *, const GUID *, UINT32);
    void *SetUINT64, *SetDouble;
    HRESULT (WINAPI *SetGUID)(void *, const GUID *, const GUID *);
    void *SetString, *SetBlob, *SetUnknown, *LockStore, *UnlockStore, *GetCount, *GetItemByIndex, *CopyAllItems;
} ToneAttrsVtbl;
typedef struct { const ToneAttrsVtbl *v; } ToneAttrs;   // IMFAttributes, IMFMediaType

typedef struct ToneSampleVtbl {
    ToneAttrsVtbl a;
    void *GetSampleFlags, *SetSampleFlags;
    HRESULT (WINAPI *GetSampleTime)(void *, LONGLONG *);
    void *SetSampleTime, *GetSampleDuration, *SetSampleDuration, *GetBufferCount, *GetBufferByIndex;
    HRESULT (WINAPI *ConvertToContiguousBuffer)(void *, void **);
    void *AddBuffer, *RemoveBufferByIndex, *RemoveAllBuffers, *GetTotalLength, *CopyToBuffer;
} ToneSampleVtbl;
typedef struct { const ToneSampleVtbl *v; } ToneSample;

typedef struct ToneBufferVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Lock)(void *, BYTE **, DWORD *, DWORD *);
    HRESULT (WINAPI *Unlock)(void *);
    void *GetCurrentLength, *SetCurrentLength, *GetMaxLength;
} ToneBufferVtbl;
typedef struct { const ToneBufferVtbl *v; } ToneBuffer;

typedef struct ToneReaderVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    void *GetStreamSelection;
    HRESULT (WINAPI *SetStreamSelection)(void *, DWORD, BOOL);
    void *GetNativeMediaType;
    HRESULT (WINAPI *GetCurrentMediaType)(void *, DWORD, void **);
    HRESULT (WINAPI *SetCurrentMediaType)(void *, DWORD, DWORD *, void *);
    HRESULT (WINAPI *SetCurrentPosition)(void *, const GUID *, const void *);
    HRESULT (WINAPI *ReadSample)(void *, DWORD, DWORD, DWORD *, DWORD *, LONGLONG *, void **);
    void *Flush, *GetServiceForStream, *GetPresentationAttribute;
} ToneReaderVtbl;
typedef struct { const ToneReaderVtbl *v; } ToneReader;

typedef HRESULT (WINAPI *ToneStartupFn)(ULONG, DWORD);
typedef HRESULT (WINAPI *ToneCreateTypeFn)(ToneAttrs **);
typedef HRESULT (WINAPI *ToneCreateReaderFn)(const WCHAR *, void *, ToneReader **);

static ToneStartupFn t_startup;
static ToneCreateTypeFn t_type;
static ToneCreateReaderFn t_reader;

static const GUID T_MAJOR = {0x48eba18e, 0xf8c9, 0x4687, {0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f}};
static const GUID T_SUBTYPE = {0xf7e34c9a, 0x42e8, 0x4714, {0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5}};
static const GUID T_AUDIO = {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID T_PCM = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID T_CHANNELS = {0x37e48bf5, 0x645e, 0x4c5b, {0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a}};
static const GUID T_RATE = {0x5faeeae7, 0x0290, 0x4c31, {0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba}};
static const GUID T_BITS = {0xf2deb57f, 0x40fa, 0x4764, {0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69}};

typedef struct { WORD vt, r1, r2, r3; LONGLONG v, pad; } ToneVariant;   // a PROPVARIANT holding a VT_I8 (the real one is 16 or 24 bytes)
static const GUID T_NULL = {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}};
#define T_FIRST_AUDIO 0xFFFFFFFDu
#define T_ALL_STREAMS 0xFFFFFFFEu
#define T_EOS 2u                  // MF_SOURCE_READERF_ENDOFSTREAM
#define T_VERSION 0x00020070

#define TREL(p) do { if (p) { ((ToneAttrs *)(void *)(p))->v->Release(p); (p) = NULL; } } while (0)

static BOOL mf_ready(void)
{
    static volatile LONG state;   // 0 = not tried, 2 = loading, 1 = loaded, -1 = missing
    HMODULE plat, rw;
    for (;;) {
        LONG st = state;
        if (st == 1 || st == -1) return st > 0;
        if (st == 0 && InterlockedCompareExchange(&state, 2, 0) == 0) break;
        Sleep(1);   // another thread is loading
    }
    plat = LoadLibraryW(L"mfplat.dll");
    rw = LoadLibraryW(L"mfreadwrite.dll");
    if (!plat || !rw) { InterlockedExchange(&state, -1); return FALSE; }
    t_startup = (ToneStartupFn)(void *)GetProcAddress(plat, "MFStartup");
    t_type = (ToneCreateTypeFn)(void *)GetProcAddress(plat, "MFCreateMediaType");
    t_reader = (ToneCreateReaderFn)(void *)GetProcAddress(rw, "MFCreateSourceReaderFromURL");
    if (!t_startup || !t_type || !t_reader || FAILED(t_startup(T_VERSION, 0))) { InterlockedExchange(&state, -1); return FALSE; }
    InterlockedExchange(&state, 1);
    return TRUE;
}

// The part [s_ms, e_ms) of the file as a WAV (16-bit PCM, the file's own rate, 1 or 2 channels), malloc'd; *len its size.
// NULL: `why` says what failed. A part running past the end of the file ends there.
BYTE *tone_decode(const WCHAR *file, long long s_ms, long long e_ms, DWORD *len, char *why, int cch)
{
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ToneReader *rd = NULL;
    ToneAttrs *type = NULL, *cur = NULL;
    BYTE *wav = NULL, *pcm;
    UINT32 ch = 0, rate = 0, bits = 0;
    long long sf, ef, cap, top = 0;
    ToneVariant pos;
    HRESULT hr;
    BOOL ok = FALSE;

    if (why && cch) why[0] = 0;
    if (!file || s_ms < 0 || e_ms <= s_ms || e_ms - s_ms > TONE_MAX_MS) { snprintf(why, (size_t)cch, "the part is not valid"); goto done; }
    if (!mf_ready()) { snprintf(why, (size_t)cch, "Media Foundation is missing"); goto done; }
    hr = t_reader(file, NULL, &rd);
    if (FAILED(hr) || !rd) { snprintf(why, (size_t)cch, "the file cannot be opened (0x%08lx)", (unsigned long)hr); goto done; }
    rd->v->SetStreamSelection(rd, T_ALL_STREAMS, FALSE);
    if (FAILED(rd->v->SetStreamSelection(rd, T_FIRST_AUDIO, TRUE))) { snprintf(why, (size_t)cch, "the file has no sound"); goto done; }
    if (FAILED(t_type(&type))) { snprintf(why, (size_t)cch, "Media Foundation failed"); goto done; }
    type->v->SetGUID(type, &T_MAJOR, &T_AUDIO);
    type->v->SetGUID(type, &T_SUBTYPE, &T_PCM);
    hr = rd->v->SetCurrentMediaType(rd, T_FIRST_AUDIO, NULL, type);
    if (FAILED(hr)) { snprintf(why, (size_t)cch, "the file's sound cannot be decoded (0x%08lx)", (unsigned long)hr); goto done; }
    if (FAILED(rd->v->GetCurrentMediaType(rd, T_FIRST_AUDIO, (void **)&cur)) || !cur) { snprintf(why, (size_t)cch, "Media Foundation failed"); goto done; }
    cur->v->GetUINT32(cur, &T_CHANNELS, &ch);
    cur->v->GetUINT32(cur, &T_RATE, &rate);
    cur->v->GetUINT32(cur, &T_BITS, &bits);
    if (bits != 16 || ch < 1 || ch > 2 || rate < 8000 || rate > 192000) {
        snprintf(why, (size_t)cch, "the sound format is not supported (%u ch, %u Hz, %u bit)", (unsigned)ch, (unsigned)rate, (unsigned)bits);
        goto done;
    }
    sf = s_ms * (long long)rate / 1000;
    ef = e_ms * (long long)rate / 1000;
    cap = (ef - sf) * (long long)ch * 2;
    wav = (BYTE *)calloc(1, (size_t)(44 + cap));
    if (!wav) { snprintf(why, (size_t)cch, "out of memory"); goto done; }
    pcm = wav + 44;

    ZeroMemory(&pos, sizeof(pos));
    pos.vt = 20;   // VT_I8
    pos.v = s_ms * 10000;
    if (s_ms > 0 && FAILED(rd->v->SetCurrentPosition(rd, &T_NULL, &pos))) { snprintf(why, (size_t)cch, "the file cannot seek"); goto done; }

    for (;;) {
        DWORD flags = 0, got = 0, size = 0;
        LONGLONG ts = 0;
        ToneSample *smp = NULL;
        ToneBuffer *buf = NULL;
        BYTE *data = NULL;
        long long first, skip, take;

        hr = rd->v->ReadSample(rd, T_FIRST_AUDIO, 0, &got, &flags, &ts, (void **)&smp);
        if (FAILED(hr)) { snprintf(why, (size_t)cch, "the file cannot be read (0x%08lx)", (unsigned long)hr); goto done; }
        if (smp && SUCCEEDED(smp->v->ConvertToContiguousBuffer(smp, (void **)&buf)) && buf) {
            if (SUCCEEDED(buf->v->Lock(buf, &data, NULL, &size)) && data) {
                first = ts * (long long)rate / 10000000;                 // the sample's first frame, in the file
                skip = sf > first ? sf - first : 0;                      // frames before the part
                take = (long long)size / (ch * 2) - skip;
                if (take > 0 && first + skip < ef) {
                    long long at = first + skip - sf;                    // where it lands in the part
                    if (at + take > ef - sf) take = ef - sf - at;
                    memcpy(pcm + at * ch * 2, data + skip * ch * 2, (size_t)(take * ch * 2));
                    if ((at + take) * ch * 2 > top) top = (at + take) * ch * 2;
                }
                buf->v->Unlock(buf);
            }
            TREL(buf);
        }
        if (smp) {
            LONGLONG t0 = ts;
            TREL(smp);
            if (t0 * (long long)rate / 10000000 >= ef) break;
        }
        if (flags & T_EOS) break;
    }
    if (top < (long long)ch * 2 * (rate / 20)) { snprintf(why, (size_t)cch, "the part has no sound"); goto done; }
    wav_header(wav, (DWORD)top, (int)rate, (int)ch);
    *len = (DWORD)(44 + top);
    ok = TRUE;
done:
    TREL(cur);
    TREL(type);
    TREL(rd);
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) { free(wav); return NULL; }
    return wav;
}

// ---------------------------------------------------------------------------
// The waveform (the clock window's strip): peak bars of the whole file, from one streaming decode

// Fold `frames` interleaved frames, the first being file frame `frame0` of `total`, into `nbars` peak bars (0..255).
void tone_peaks_add(BYTE *bars, int nbars, long long total, long long frame0, const short *pcm, int frames, int ch)
{
    int f, c;
    if (total <= 0 || nbars <= 0 || ch < 1) return;
    for (f = 0; f < frames; ++f) {
        long long idx = (frame0 + f) * nbars / total;
        if (idx < 0 || idx >= nbars) continue;
        for (c = 0; c < ch; ++c) {
            int v = pcm[f * ch + c];
            if (v < 0) v = -v;
            v >>= 7;
            if (v > 255) v = 255;
            if (v > bars[idx]) bars[idx] = (BYTE)v;
        }
    }
}

// The loudest bar becomes 255 (a quiet file still draws).
void tone_peaks_norm(BYTE *bars, int nbars)
{
    int i, top = 0;
    for (i = 0; i < nbars; ++i) if (bars[i] > top) top = bars[i];
    if (top <= 0 || top >= 255) return;
    for (i = 0; i < nbars; ++i) bars[i] = (BYTE)(bars[i] * 255 / top);
}

// Worker: the peaks of the whole file -> bars[nbars], its length -> *dur_ms. FALSE: not readable (or its length unknown).
BOOL tone_peaks(const WCHAR *file, BYTE *bars, int nbars, long long *dur_ms)
{
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ToneReader *rd = NULL;
    ToneAttrs *type = NULL, *cur = NULL;
    UINT32 ch = 0, rate = 0, bits = 0;
    long long total, done_f = 0, dur = tone_duration_ms(file);
    BOOL ok = FALSE;
    memset(bars, 0, (size_t)nbars);
    if (dur <= 0 || !file || !mf_ready() || FAILED(t_reader(file, NULL, &rd)) || !rd) goto done;
    rd->v->SetStreamSelection(rd, T_ALL_STREAMS, FALSE);
    if (FAILED(rd->v->SetStreamSelection(rd, T_FIRST_AUDIO, TRUE)) || FAILED(t_type(&type))) goto done;
    type->v->SetGUID(type, &T_MAJOR, &T_AUDIO);
    type->v->SetGUID(type, &T_SUBTYPE, &T_PCM);
    if (FAILED(rd->v->SetCurrentMediaType(rd, T_FIRST_AUDIO, NULL, type))) goto done;
    if (FAILED(rd->v->GetCurrentMediaType(rd, T_FIRST_AUDIO, (void **)&cur)) || !cur) goto done;
    cur->v->GetUINT32(cur, &T_CHANNELS, &ch);
    cur->v->GetUINT32(cur, &T_RATE, &rate);
    cur->v->GetUINT32(cur, &T_BITS, &bits);
    if (bits != 16 || ch < 1 || ch > 2 || rate < 8000 || rate > 192000) goto done;
    total = dur * (long long)rate / 1000;
    for (;;) {
        DWORD flags = 0, got = 0, size = 0;
        LONGLONG ts = 0;
        ToneSample *smp = NULL;
        ToneBuffer *buf = NULL;
        BYTE *data = NULL;
        if (FAILED(rd->v->ReadSample(rd, T_FIRST_AUDIO, 0, &got, &flags, &ts, (void **)&smp))) goto done;
        if (smp && SUCCEEDED(smp->v->ConvertToContiguousBuffer(smp, (void **)&buf)) && buf) {
            if (SUCCEEDED(buf->v->Lock(buf, &data, NULL, &size)) && data) {
                long long first = ts * (long long)rate / 10000000;
                tone_peaks_add(bars, nbars, total, first, (const short *)(const void *)data, (int)(size / (ch * 2)), (int)ch);
                done_f = first + (long long)size / (ch * 2);
                buf->v->Unlock(buf);
            }
            TREL(buf);
        }
        if (smp) TREL(smp);
        if ((flags & T_EOS) || done_f >= total) break;
    }
    tone_peaks_norm(bars, nbars);
    *dur_ms = dur;
    ok = TRUE;
done:
    TREL(cur);
    TREL(type);
    TREL(rd);
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

// ---------------------------------------------------------------------------
// The file: SHA-256, the download (a worker)

BOOL tone_file_hash(const WCHAR *path, char out[65])
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    BYTE buf[65536], d[32];
    DWORD n, dl = 32;
    BOOL ok = FALSE;
    int i;
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    if (CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) && CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
        ok = TRUE;
        while (ok && ReadFile(f, buf, sizeof(buf), &n, NULL) && n) ok = CryptHashData(hash, buf, n, 0);
        ok = ok && CryptGetHashParam(hash, HP_HASHVAL, d, &dl, 0) && dl == 32;
    }
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    CloseHandle(f);
    if (!ok) return FALSE;
    for (i = 0; i < 32; ++i) snprintf(out + 2 * i, 3, "%02x", d[i]);
    return TRUE;
}

// The file of the tone is in the cache, with the hash it is named for.
BOOL tone_cached(const AlarmTone *t)
{
    WCHAR path[APP_PATH_MAX];
    char h[65];
    return tone_path(t, path, APP_PATH_MAX) && tone_file_hash(path, h) && strcmp(h, t->k) == 0;
}

// Worker: ask the server for the file's address (alarmToneGet {k} -> {"url":"https://..."}), download it into the cache,
// check its hash. TRUE = it is there. Nothing is stored for a file whose hash is not its name.
BOOL tone_fetch(const AlarmTone *t, int slot, char *why, int cch)
{
    WCHAR path[APP_PATH_MAX], part[APP_PATH_MAX + 8], dir[APP_PATH_MAX], wurl[700];
    char args[120], url[640], h[65], *ans;
    const char *u;
    HINTERNET net = NULL, req = NULL;
    HANDLE f = INVALID_HANDLE_VALUE;
    BYTE buf[32768];
    DWORD n;
    long long total = 0;
    BOOL ok = FALSE;

    if (why && cch) why[0] = 0;
    if (!tone_valid(t) || !tone_path(t, path, APP_PATH_MAX) || !tone_dir(dir, APP_PATH_MAX)) { snprintf(why, (size_t)cch, "the tone is not valid"); return FALSE; }
    if (tone_cached(t)) return TRUE;
    snprintf(args, sizeof(args), "{\"k\":\"%s\"}", t->k);
    ans = tailmon_call("alarmToneGet", args, slot, why, cch);
    if (!ans) return FALSE;
    u = tailmon_jfind(ans, "url");
    url[0] = 0;
    if (u && *u == '"') {
        size_t i = 0;
        for (++u; *u && *u != '"' && i + 1 < sizeof(url); ++u) { if (*u == '\\' && u[1]) ++u; url[i++] = *u; }
        url[i] = 0;
    }
    free(ans);
    if (strncmp(url, "https://", 8) != 0 || MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 700) <= 0) {
        snprintf(why, (size_t)cch, "the server sent no address for the file");
        return FALSE;
    }
    CreateDirectoryW(dir, NULL);
    _snwprintf(part, APP_PATH_MAX + 8, L"%ls.part", path);
    part[APP_PATH_MAX + 7] = 0;
    net = InternetOpenW(L"Aimon", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (net) req = InternetOpenUrlW(net, wurl, NULL, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_SECURE, 0);
    if (!req) { snprintf(why, (size_t)cch, "the file could not be downloaded"); goto done; }
    f = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { snprintf(why, (size_t)cch, "the cache folder is not writable"); goto done; }
    while (InternetReadFile(req, buf, sizeof(buf), &n) && n) {
        DWORD w;
        total += n;
        if (total > TONE_MAX_BYTES || !WriteFile(f, buf, n, &w, NULL) || w != n) { snprintf(why, (size_t)cch, "the file is too big or the disk is full"); goto done; }
    }
    CloseHandle(f);
    f = INVALID_HANDLE_VALUE;
    if (!tone_file_hash(part, h) || strcmp(h, t->k) != 0) { snprintf(why, (size_t)cch, "the downloaded file is not the one chosen"); goto done; }
    ok = MoveFileExW(part, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) snprintf(why, (size_t)cch, "the cache file could not be stored");
done:
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!ok) DeleteFileW(part);
    if (req) InternetCloseHandle(req);
    if (net) InternetCloseHandle(net);
    return ok;
}

// ---------------------------------------------------------------------------
// The player: a decoded part on its own waveOut handle (never PlaySound, so a preview and a ring never share a voice). Three buffers
// of about 100 ms are refilled from a thread; the loop wraps sample-exactly and the rise gain moves smoothly inside each buffer.

#define TONE_BUFS 3
#define TONE_RISE_MS 60000   // as AL_RISE_MS

// The gain of the rise at `ms` into a ring: 20 % -> 100 % over a minute (1.0 without a rise).
double tone_rise_gain(DWORD ms, BOOL rise)
{
    if (!rise || ms >= TONE_RISE_MS) return 1.0;
    return 0.2 + 0.8 * (double)ms / TONE_RISE_MS;
}

// `frames` frames from the WAV at frame *pos into out (16-bit, the WAV's channels), the gain going g0 -> g1 across them. A loop wraps
// to the first frame after the last; without one the rest is silence. Returns the frames of sound written. The WAV is 44 + PCM.
DWORD tone_pcm_fill(const BYTE *wav, DWORD len, DWORD *pos, short *out, DWORD frames, BOOL loop, double g0, double g1)
{
    DWORD ch = wav[22] | wav[23] << 8, total, f, c, got = 0;
    if (len < 46 || ch < 1 || ch > 2) { ZeroMemory(out, frames * 2 * (ch ? ch : 1)); return 0; }
    total = (len - 44) / (2 * ch);
    for (f = 0; f < frames; ++f) {
        double g = g0 + (g1 - g0) * (double)f / (double)(frames ? frames : 1);
        if (*pos >= total && loop && total) *pos = 0;
        if (*pos >= total) { for (c = 0; c < ch; ++c) out[f * ch + c] = 0; continue; }
        for (c = 0; c < ch; ++c) {
            const BYTE *p = wav + 44 + (*pos * ch + c) * 2;
            int v = (int)((short)(p[0] | p[1] << 8) * g);
            out[f * ch + c] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        ++*pos;
        ++got;
    }
    return got;
}

struct TonePlayer {
    HWAVEOUT h;
    HANDLE ev, th;
    BYTE *wav;
    DWORD len, rate, ch, bframes, pos, base_ms, played;   // played: frames handed to the device
    BOOL loop, rise, prepared[TONE_BUFS];
    WAVEHDR hdr[TONE_BUFS];
    volatile LONG stop, done;
    BOOL failed;
};

static DWORD player_fill(TonePlayer *p, int i)
{
    double t0 = p->base_ms + (double)p->played * 1000.0 / p->rate, t1 = p->base_ms + (double)(p->played + p->bframes) * 1000.0 / p->rate;
    DWORD got = tone_pcm_fill(p->wav, p->len, &p->pos, (short *)(void *)p->hdr[i].lpData, p->bframes, p->loop,
                              tone_rise_gain((DWORD)t0, p->rise), tone_rise_gain((DWORD)t1, p->rise));
    p->played += p->bframes;
    return got;
}

static DWORD WINAPI player_thread(LPVOID param)
{
    TonePlayer *p = (TonePlayer *)param;
    int i;
    while (!p->stop) {
        BOOL live = FALSE;
        WaitForSingleObject(p->ev, 40);
        for (i = 0; i < TONE_BUFS && !p->stop; ++i) {
            if (p->hdr[i].dwFlags & WHDR_DONE) {
                if (!p->loop && p->played >= (p->len - 44) / (2 * p->ch)) { p->hdr[i].dwFlags &= ~WHDR_DONE; continue; }
                player_fill(p, i);
                p->hdr[i].dwFlags &= ~WHDR_DONE;
                if (waveOutWrite(p->h, &p->hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) { p->failed = TRUE; InterlockedExchange(&p->stop, 1); break; }
            }
            if (p->hdr[i].dwFlags & WHDR_INQUEUE) live = TRUE;
        }
        if (!live && !p->loop) break;   // a preview has played to its end
    }
    InterlockedExchange(&p->done, 1);
    return 0;
}

// Start `wav` (44-byte header + 16-bit PCM, copied) from `elapsed_ms` into the rise. NULL: no device, or not a PCM WAV.
TonePlayer *tone_player_start(const BYTE *wav, DWORD len, BOOL loop, BOOL rise, DWORD elapsed_ms)
{
    TonePlayer *p;
    WAVEFORMATEX fmt;
    int i;
    if (!wav || len < 46) return NULL;
    p = (TonePlayer *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->ch = wav[22] | wav[23] << 8;
    p->rate = (DWORD)(wav[24] | wav[25] << 8 | wav[26] << 16 | (DWORD)wav[27] << 24);
    if (p->ch < 1 || p->ch > 2 || p->rate < 4000 || p->rate > 192000 || (wav[34] | wav[35] << 8) != 16) { free(p); return NULL; }
    p->wav = (BYTE *)malloc(len);
    if (!p->wav) { free(p); return NULL; }
    memcpy(p->wav, wav, len);
    p->len = len;
    p->loop = loop;
    p->rise = rise;
    p->base_ms = elapsed_ms;
    p->bframes = p->rate / 10;
    p->ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    ZeroMemory(&fmt, sizeof(fmt));
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = (WORD)p->ch;
    fmt.nSamplesPerSec = p->rate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = (WORD)(p->ch * 2);
    fmt.nAvgBytesPerSec = p->rate * fmt.nBlockAlign;
    if (!p->ev || waveOutOpen(&p->h, WAVE_MAPPER, &fmt, (DWORD_PTR)p->ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        if (p->ev) CloseHandle(p->ev);
        free(p->wav);
        free(p);
        return NULL;
    }
    for (i = 0; i < TONE_BUFS; ++i) {
        p->hdr[i].lpData = (LPSTR)malloc(p->bframes * fmt.nBlockAlign);
        p->hdr[i].dwBufferLength = p->bframes * fmt.nBlockAlign;
        if (!p->hdr[i].lpData || waveOutPrepareHeader(p->h, &p->hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) goto fail;
        p->prepared[i] = TRUE;
    }
    for (i = 0; i < TONE_BUFS; ++i) {
        player_fill(p, i);
        if (waveOutWrite(p->h, &p->hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) goto fail;
    }
    p->th = CreateThread(NULL, 0, player_thread, p, 0, NULL);
    if (!p->th) goto fail;
    return p;
fail:
    waveOutReset(p->h);
    for (i = 0; i < TONE_BUFS; ++i) {
        if (p->prepared[i]) waveOutUnprepareHeader(p->h, &p->hdr[i], sizeof(WAVEHDR));
        free(p->hdr[i].lpData);
    }
    waveOutClose(p->h);
    CloseHandle(p->ev);
    free(p->wav);
    free(p);
    return NULL;
}

// The voice is closed and freed once its thread is gone.
static void player_free(TonePlayer *p)
{
    int i;
    CloseHandle(p->th);
    waveOutReset(p->h);
    for (i = 0; i < TONE_BUFS; ++i) {
        waveOutUnprepareHeader(p->h, &p->hdr[i], sizeof(WAVEHDR));
        free(p->hdr[i].lpData);
    }
    waveOutClose(p->h);
    CloseHandle(p->ev);
    free(p->wav);
    free(p);
}

static DWORD WINAPI player_reaper(LPVOID param)
{
    TonePlayer *p = (TonePlayer *)param;
    WaitForSingleObject(p->th, INFINITE);
    player_free(p);
    return 0;
}

// TRUE while the voice still plays (a ring's loop never ends by itself: FALSE means the device failed).
BOOL tone_player_alive(TonePlayer *p)
{
    return p && !p->done;
}

void tone_player_stop(TonePlayer *p)
{
    if (!p) return;
    InterlockedExchange(&p->stop, 1);
    SetEvent(p->ev);
    if (WaitForSingleObject(p->th, 3000) == WAIT_OBJECT_0) { player_free(p); return; }
    {   // the refiller is stuck in the driver: nothing it uses is freed until it is gone, and not on this thread
        HANDLE r = CreateThread(NULL, 0, player_reaper, p, 0, NULL);
        if (r) CloseHandle(r);   // (no thread to spare: the voice leaks, which beats freeing what the refiller reads)
    }
}

// ---------------------------------------------------------------------------
// Preview (the clock window's 미리 듣기): the part of a file decoded on its own thread, played once

typedef struct { WCHAR file[APP_PATH_MAX]; long long s, e; LONG gen; } PreviewJob;
static volatile LONG g_prev_gen;
static TonePlayer *g_prev_player;       // the preview's own voice (under g_prev_cs)
static CRITICAL_SECTION g_prev_cs;
static BOOL g_prev_cs_ready;
static BOOL g_ring_busy;                // an alarm rings: the preview does not start (under g_prev_cs)

// Once, on the UI thread, before any preview or ring worker can start: the lock and Media Foundation.
void tone_init(void)
{
    if (g_prev_cs_ready) return;
    InitializeCriticalSection(&g_prev_cs);
    g_prev_cs_ready = TRUE;
    mf_ready();
}

static void prev_lock(void) { EnterCriticalSection(&g_prev_cs); }

static DWORD WINAPI preview_thread(LPVOID param)
{
    PreviewJob *j = (PreviewJob *)param;
    char why[160];
    DWORD len = 0;
    BYTE *wav = tone_decode(j->file, j->s, j->e, &len, why, sizeof(why));
    prev_lock();
    if (wav && j->gen == g_prev_gen && !g_ring_busy) {
        tone_player_stop(g_prev_player);
        g_prev_player = tone_player_start(wav, len, FALSE, FALSE, 0);
    }
    LeaveCriticalSection(&g_prev_cs);
    free(wav);
    free(j);
    return 0;
}

void tone_preview(const WCHAR *file, long long s, long long e)
{
    tone_init();   // idempotent, UI thread
    PreviewJob *j = (PreviewJob *)calloc(1, sizeof(*j));
    HANDLE th;
    if (!j) return;
    lstrcpynW(j->file, file, APP_PATH_MAX);
    j->s = s;
    j->e = e;
    j->gen = InterlockedIncrement(&g_prev_gen);
    th = CreateThread(NULL, 0, preview_thread, j, 0, NULL);
    if (th) CloseHandle(th); else free(j);
}

void tone_preview_stop(void)
{
    tone_init();   // idempotent, UI thread
    InterlockedIncrement(&g_prev_gen);
    prev_lock();
    tone_player_stop(g_prev_player);
    g_prev_player = NULL;
    LeaveCriticalSection(&g_prev_cs);
}

// An alarm starts (on) or stops ringing: the preview gives way, and keeps away while it rings.
void tone_ring_state(BOOL on)
{
    tone_init();   // idempotent, UI thread
    prev_lock();
    InterlockedIncrement(&g_prev_gen);
    if (on) { tone_player_stop(g_prev_player); g_prev_player = NULL; }
    g_ring_busy = on;
    LeaveCriticalSection(&g_prev_cs);
}

// ---------------------------------------------------------------------------
// The item's `tone` field, the length of a file, and choosing a file (the clock window's editor)

// The `tone` of the alarm object at `obj` -> *t. FALSE: none, or not valid (the alarm rings the default sound).
BOOL tone_parse(const char *obj, AlarmTone *t)
{
    const char *f = obj ? tailmon_jfind(obj, "tone") : NULL, *g;
    ZeroMemory(t, sizeof(*t));
    if (!f || *f != '{') return FALSE;
    g = tailmon_jfind(f, "k");
    {
        AimonBuf b = {0};
        if (g && tailmon_jstr(g, &b) && b.p && strlen(b.p) < sizeof(t->k)) snprintf(t->k, sizeof(t->k), "%s", b.p);
        free(b.p);
    }
    g = tailmon_jfind(f, "n");
    {
        AimonBuf b = {0};
        if (g && tailmon_jstr(g, &b) && b.p && strlen(b.p) < sizeof(t->n)) snprintf(t->n, sizeof(t->n), "%s", b.p);
        free(b.p);
    }
    g = tailmon_jfind(f, "s");
    t->s = g ? tailmon_jnum(g) : 0;
    g = tailmon_jfind(f, "e");
    t->e = g ? tailmon_jnum(g) : 0;
    return tone_valid(t);
}

// The length of the sound in a file, ms (0: unknown).
long long tone_duration_ms(const WCHAR *file)
{
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ToneReader *rd = NULL;
    static const GUID dur = {0x6c990d33, 0xbb8e, 0x477a, {0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a}};   // MF_PD_DURATION
    typedef HRESULT (WINAPI *GetAttrFn)(void *, DWORD, const GUID *, void *);
    ToneVariant v;
    long long ms = 0;
    if (mf_ready() && SUCCEEDED(t_reader(file, NULL, &rd)) && rd) {
        void **vt = *(void ***)(void *)rd;   // IMFSourceReader's 13th method: GetPresentationAttribute
        ZeroMemory(&v, sizeof(v));
        if (SUCCEEDED(((GetAttrFn)vt[12])(rd, 0xFFFFFFFFu, &dur, &v)) && v.vt == 21) ms = v.v / 10000;   // VT_UI8, 100 ns
    }
    TREL(rd);
    if (SUCCEEDED(co)) CoUninitialize();
    return ms;
}

// A file name that is safe to keep: no path, no control characters or separators (UTF-8, up to 95 bytes).
static void safe_name(const WCHAR *path, char *out, int cch)
{
    const WCHAR *base = wcsrchr(path, L'\\');
    char u8[400], *q;
    base = base ? base + 1 : path;
    if (WideCharToMultiByte(CP_UTF8, 0, base, -1, u8, sizeof(u8), NULL, NULL) <= 0) u8[0] = 0;
    for (q = u8; *q; ++q) if ((unsigned char)*q < 32 || strchr("\"\\/:*?<>|", *q)) *q = '_';
    if (strlen(u8) >= (size_t)cch) {   // cut at a character boundary, keeping the extension
        const char *dot = strrchr(u8, '.');
        size_t ext = dot ? strlen(dot) : 0, keep;
        if (ext > 8 || ext + 1 >= (size_t)cch) ext = 0, dot = NULL;   // no extension worth keeping
        keep = (size_t)cch - 1 - ext;
        while (keep > 0 && ((unsigned char)u8[keep] & 0xC0) == 0x80) --keep;
        memmove(u8 + keep, dot ? dot : "", ext + 1);
    }
    snprintf(out, (size_t)cch, "%s", u8);
}

// A file the user chose -> its tone (the whole of it, up to 3 minutes) and the file in the cache under its hash.
// FALSE: *why is one of "kind" (not mp3 / m4a / aac / wav / flac), "size" (over 40 MB or empty), "read".
BOOL tone_adopt(const WCHAR *file, AlarmTone *t, const char **why)
{
    WCHAR dest[APP_PATH_MAX], dir[APP_PATH_MAX];
    WIN32_FILE_ATTRIBUTE_DATA fa;
    long long size, dur;
    *why = "read";
    ZeroMemory(t, sizeof(*t));
    safe_name(file, t->n, sizeof(t->n));
    if (!tone_ext(t->n)) { *why = "kind"; return FALSE; }
    if (!GetFileAttributesExW(file, GetFileExInfoStandard, &fa)) return FALSE;
    size = ((long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    if (size <= 0 || size > TONE_MAX_BYTES) { *why = "size"; return FALSE; }
    if (!tone_file_hash(file, t->k)) return FALSE;
    if (!tone_path(t, dest, APP_PATH_MAX) || !tone_dir(dir, APP_PATH_MAX)) return FALSE;
    CreateDirectoryW(dir, NULL);
    if (!tone_cached(t) && !CopyFileW(file, dest, FALSE)) return FALSE;
    dur = tone_duration_ms(dest);
    t->s = 0;
    t->e = dur > 0 ? (dur > TONE_MAX_MS ? TONE_MAX_MS : dur) : 30000;
    if (t->e < 100) t->e = 100;
    return TRUE;
}

// ---------------------------------------------------------------------------
// The upload (a worker): alarmToneBegin {k,n,size} -> {have:true} | {url,exp}, one POST of the file to url, alarmToneFinish {k,r} (r: the receipt the POST answered with)
// (오아's contract, board #103 and #121).

// POST `size` bytes of the file to `url` in one request (HTTPS). TRUE: the server answered 2xx; its answer's `r` (the receipt) -> receipt.
static BOOL post_file(const char *url, BYTE *data, DWORD size, char *receipt, int rcch, char *why, int cch)
{
    WCHAR wurl[700], host[256], path[600];
    URL_COMPONENTSW uc;
    HINTERNET net = NULL, con = NULL, req = NULL;
    DWORD code = 0, cl = sizeof(code), flags = INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE;
    BOOL ok = FALSE;
    static const WCHAR hdr[] = L"Content-Type: application/octet-stream\r\n";
    if (strncmp(url, "https://", 8) != 0 || MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 700) <= 0) { snprintf(why, (size_t)cch, "the server sent no address to upload to"); return FALSE; }
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 600;
    if (!InternetCrackUrlW(wurl, 0, 0, &uc)) { snprintf(why, (size_t)cch, "the upload address is not valid"); return FALSE; }
    net = InternetOpenW(L"Aimon", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    con = net ? InternetConnectW(net, host, uc.nPort, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0) : NULL;
    if (con) {
        WCHAR full[900];
        _snwprintf(full, 900, L"%ls%ls", path, uc.lpszExtraInfo ? uc.lpszExtraInfo : L"");
        full[899] = 0;
        req = HttpOpenRequestW(con, L"POST", full, NULL, NULL, NULL, flags, 0);
    }
    if (req && HttpSendRequestW(req, hdr, (DWORD)(sizeof(hdr) / sizeof(hdr[0]) - 1), data, size)
        && HttpQueryInfoW(req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &code, &cl, NULL)) ok = code >= 200 && code < 300;
    receipt[0] = 0;
    if (ok) {   // the answer: {"r":"..."}
        char body[1024];
        DWORD got = 0, n = 0;
        while (got < sizeof(body) - 1 && InternetReadFile(req, body + got, (DWORD)(sizeof(body) - 1) - got, &n) && n) got += n;
        body[got] = 0;
        {
            const char *g = tailmon_jfind(body, "r");
            if (g && *g == '"') {
                AimonBuf s = {0};
                if (tailmon_jstr(g, &s) && s.p && strlen(s.p) < (size_t)rcch) snprintf(receipt, (size_t)rcch, "%s", s.p);
                free(s.p);
            }
        }
        if (!receipt[0]) { snprintf(why, (size_t)cch, "the upload gave no receipt"); ok = FALSE; code = 0; goto closed; }
    }
    if (!ok) snprintf(why, (size_t)cch, code ? "the upload was refused (%lu)" : "the upload failed", code);
closed:
    if (req) InternetCloseHandle(req);
    if (con) InternetCloseHandle(con);
    if (net) InternetCloseHandle(net);
    return ok;
}

// Worker: put the tone's file on the server (alarmToneBegin {k,n,size} -> {have:true} or {url,exp}; POST the file to url in one
// request; alarmToneFinish {k}). `file` NULL = the cached copy. 1 stored, 0 try later (why), -1 refused.
int tone_upload(const WCHAR *file, const AlarmTone *t, int slot, char *why, int cch)
{
    char args[500], *ans, *u8, url[640], rc[200];
    const char *g;
    WCHAR path[APP_PATH_MAX];
    HANDLE f;
    BYTE *buf = NULL;
    LARGE_INTEGER sz;
    DWORD n = 0;
    int r = 0;
    AimonBuf a;

    if (why && cch) why[0] = 0;
    if (!tone_valid(t)) { snprintf(why, (size_t)cch, "invalid_argument"); return -1; }
    if (!file || !file[0]) { if (!tone_path(t, path, APP_PATH_MAX)) return -1; file = path; }
    f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { snprintf(why, (size_t)cch, "invalid_argument: file"); return -1; }
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > TONE_MAX_BYTES) { CloseHandle(f); snprintf(why, (size_t)cch, "invalid_argument: size"); return -1; }
    a = (AimonBuf){0};
    aimon_buf_str(&a, "{\"k\":\"");
    aimon_buf_str(&a, t->k);
    aimon_buf_str(&a, "\",\"n\":");
    aimon_buf_json(&a, t->n);
    snprintf(args, sizeof(args), ",\"size\":%ld}", (long)sz.QuadPart);   // at most TONE_MAX_BYTES (checked above): a long holds it
    aimon_buf_str(&a, args);
    u8 = a.failed ? NULL : a.p;
    ans = u8 ? tailmon_call("alarmToneBegin", u8, slot, why, cch) : NULL;
    free(a.p);
    if (!ans) { r = strstr(why, "invalid_argument") || strstr(why, "not_found") ? -1 : 0; goto done; }
    url[0] = 0;
    g = tailmon_jfind(ans, "url");
    if (g && *g == '"') {
        AimonBuf s = {0};
        if (tailmon_jstr(g, &s) && s.p && strlen(s.p) < sizeof(url)) snprintf(url, sizeof(url), "%s", s.p);
        free(s.p);
    }
    g = tailmon_jfind(ans, "have");
    if (!url[0] && !(g && strncmp(g, "true", 4) == 0)) { free(ans); snprintf(why, (size_t)cch, "the server sent no address to upload to"); goto done; }
    free(ans);
    if (url[0]) {   // not stored yet: the whole file in one POST
        buf = (BYTE *)malloc((size_t)sz.QuadPart);
        if (!buf) { snprintf(why, (size_t)cch, "out of memory"); goto done; }
        if (!ReadFile(f, buf, (DWORD)sz.QuadPart, &n, NULL) || n != (DWORD)sz.QuadPart) { snprintf(why, (size_t)cch, "read"); goto done; }
        if (!post_file(url, buf, n, rc, sizeof(rc), why, cch)) goto done;
        a = (AimonBuf){0};
        aimon_buf_str(&a, "{\"k\":\"");
        aimon_buf_str(&a, t->k);
        aimon_buf_str(&a, "\",\"r\":");
        aimon_buf_json(&a, rc);
        aimon_buf_str(&a, "}");
        ans = a.failed ? NULL : tailmon_call("alarmToneFinish", a.p, slot, why, cch);
        free(a.p);
        if (!ans) { r = strstr(why, "invalid_argument") || strstr(why, "not_found") ? -1 : 0; goto done; }
        free(ans);
    }
    r = 1;
done:
    free(buf);
    CloseHandle(f);
    return r;
}
