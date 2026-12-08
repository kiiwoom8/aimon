// stuck.c - where a hung thread of a running Aimon is, as one line. The guard (main.c guard_run) takes it before it
// ends a run whose window took no message for a minute; the run record carries it and the next start writes it to
// vim.log (Kim 2026-12-08: "aimon crashes a lot"; the guard's line said "hung" and nothing said where).
//
// Read from outside with ReadProcessMemory, so nothing waits on a lock the stuck thread may hold (the loader's, a
// heap's). The line is the instruction the thread stopped at and the calls under it, nearest first, each as
// module!function+offset: in our exe the function comes from the exe's COFF symbol table (the file of the same build:
// its path, or that path with .old after a swap or an update renamed it; release.yml keeps the table), in a DLL from
// its nearest export (a function it does not export shows as the export before it, with a large offset). The calls
// come from a scan of the stack, not a walk (-O2 keeps no frame pointers): a value counts when it points into a loaded
// module just after a call instruction. A stale one from a finished call can slip in; the ones nearest the stack
// pointer are the surest. Past the first STUCK_DLL_CALLS calls in DLLs only our exe's are listed ("..." where DLL ones
// were left out): on 2026-12-09 a thread in CreateProcess filled all ten places with DLL calls, most of them stale
// values in CreateProcessInternalW's large frame, and the function of ours that called it was not in the line.
// tools/stuck_test.c checks it on a thread of its own.

#include "common.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define STUCK_MODS      160
#define STUCK_SECTIONS  32
#define STUCK_STACK     (32 * 1024)               // bytes read from the stack pointer up
#define STUCK_CALLS     12
#define STUCK_DLL_CALLS 4                         // calls in DLLs listed at most; our exe's always (up to STUCK_CALLS)
#define STUCK_EXPORTS   16384
#define STUCK_SYMS_MAX  (24u * 1024u * 1024u)     // symbol and string table bytes read at most
#define SYM_SIZE        18                        // one COFF symbol record

typedef struct {
    ULONG_PTR base, end;
    char      name[40];
} StuckMod;

typedef struct {
    LPVOID base;
    DWORD  size;
    LPVOID entry;
} StuckModInfo;   // psapi.h's MODULEINFO

typedef struct {
    unsigned char       *data;    // the symbol records, then the string table (its 4-byte size first)
    DWORD                count;   // symbol records
    DWORD                size;    // bytes in data
    IMAGE_SECTION_HEADER sec[STUCK_SECTIONS];
    int                  nsec;
} StuckSyms;

typedef BOOL (WINAPI *EnumModsFn)(HANDLE, HMODULE *, DWORD, LPDWORD);
typedef BOOL (WINAPI *ModInfoFn)(HANDLE, HMODULE, StuckModInfo *, DWORD);
typedef DWORD (WINAPI *ModNameFn)(HANDLE, HMODULE, LPSTR, DWORD);
typedef DWORD (WINAPI *ModFileFn)(HANDLE, HMODULE, LPWSTR, DWORD);

static BOOL peek(HANDLE proc, ULONG_PTR at, void *to, SIZE_T n)
{
    SIZE_T got = 0;

    return at && ReadProcessMemory(proc, (LPCVOID)at, to, n, &got) && got == n;
}

// The process's modules, its exe first; *exe_path gets the exe's path as it was loaded.
static int list_modules(HANDLE proc, StuckMod *mods, int max, WCHAR *exe_path, DWORD cch)
{
    HMODULE    k32 = GetModuleHandleW(L"kernel32.dll");
    EnumModsFn en = (EnumModsFn)(void *)GetProcAddress(k32, "K32EnumProcessModules");
    ModInfoFn  info = (ModInfoFn)(void *)GetProcAddress(k32, "K32GetModuleInformation");
    ModNameFn  name = (ModNameFn)(void *)GetProcAddress(k32, "K32GetModuleBaseNameA");
    ModFileFn  file = (ModFileFn)(void *)GetProcAddress(k32, "K32GetModuleFileNameExW");
    HMODULE    list[STUCK_MODS];
    DWORD      need = 0;
    int        n, i, c = 0;

    exe_path[0] = L'\0';
    if (!en || !info || !name || !en(proc, list, (DWORD)sizeof(list), &need))
        return 0;
    n = (int)(need / sizeof(HMODULE));
    if (n > STUCK_MODS)
        n = STUCK_MODS;
    for (i = 0; i < n && c < max; ++i) {
        StuckModInfo mi;

        if (!info(proc, list[i], &mi, (DWORD)sizeof(mi))) {
            if (i == 0)
                return 0;   // without the exe first, no frame could be named as ours
            continue;
        }
        mods[c].base = (ULONG_PTR)mi.base;
        mods[c].end = mods[c].base + mi.size;
        if (!name(proc, list[i], mods[c].name, (DWORD)sizeof(mods[c].name)))
            lstrcpynA(mods[c].name, "?", (int)sizeof(mods[c].name));
        if (i == 0 && file && !file(proc, list[i], exe_path, cch))
            exe_path[0] = L'\0';
        ++c;
    }
    return c;
}

static BOOL image_headers(HANDLE proc, ULONG_PTR base, IMAGE_NT_HEADERS *nt, IMAGE_SECTION_HEADER *sec, int *nsec)
{
    IMAGE_DOS_HEADER dos;
    ULONG_PTR        at;
    int              n;

    if (!peek(proc, base, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE)
        return FALSE;
    at = base + (ULONG_PTR)dos.e_lfanew;
    if (!peek(proc, at, nt, sizeof(*nt)) || nt->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;
    if (!sec)
        return TRUE;
    n = nt->FileHeader.NumberOfSections;
    if (n > STUCK_SECTIONS)
        n = STUCK_SECTIONS;
    *nsec = n;
    return peek(proc, at + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader, sec,
                (SIZE_T)n * sizeof(IMAGE_SECTION_HEADER));
}

static BOOL read_at(HANDLE f, DWORD at, void *to, DWORD n)
{
    DWORD got = 0;

    return SetFilePointer(f, (LONG)at, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
           ReadFile(f, to, n, &got, NULL) && got == n;
}

// The symbol table of the exe file at path, if it is the build with this link stamp.
static BOOL file_symbols(const WCHAR *path, DWORD stamp, StuckSyms *s)
{
    HANDLE            f;
    IMAGE_DOS_HEADER  dos;
    IMAGE_FILE_HEADER fh;
    DWORD             sig = 0, strings = 0, size;
    BOOL              ok = FALSE;

    if (!path[0])
        return FALSE;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return FALSE;
    if (read_at(f, 0, &dos, sizeof(dos)) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
        read_at(f, (DWORD)dos.e_lfanew, &sig, sizeof(sig)) && sig == IMAGE_NT_SIGNATURE &&
        read_at(f, (DWORD)dos.e_lfanew + 4, &fh, sizeof(fh)) && fh.TimeDateStamp == stamp &&
        fh.PointerToSymbolTable && fh.NumberOfSymbols && fh.NumberOfSymbols < STUCK_SYMS_MAX / SYM_SIZE &&
        read_at(f, fh.PointerToSymbolTable + fh.NumberOfSymbols * SYM_SIZE, &strings, sizeof(strings)) &&
        strings >= 4 && strings < STUCK_SYMS_MAX) {
        size = fh.NumberOfSymbols * SYM_SIZE + strings;
        s->data = (unsigned char *)HeapAlloc(GetProcessHeap(), 0, size);
        if (s->data && read_at(f, fh.PointerToSymbolTable, s->data, size)) {
            s->count = fh.NumberOfSymbols;
            s->size = size;
            ok = TRUE;
        } else if (s->data) {
            HeapFree(GetProcessHeap(), 0, s->data);
            s->data = NULL;
        }
    }
    CloseHandle(f);
    return ok;
}

// The function of our exe at rva: the nearest function symbol at or before it.
static BOOL symbol_at(const StuckSyms *s, DWORD rva, char *out, int cch, DWORD *off)
{
    const unsigned char *strs = s->data + s->count * SYM_SIZE;
    DWORD                strsize = s->size - s->count * SYM_SIZE, i, best = 0, best_rva = 0;
    BOOL                 found = FALSE;
    const unsigned char *p;
    const char          *name;
    int                  max;

    for (i = 0; i < s->count; ++i) {
        DWORD value;
        SHORT secno;
        WORD  type;

        p = s->data + i * SYM_SIZE;
        memcpy(&value, p + 8, 4);
        memcpy(&secno, p + 12, 2);
        memcpy(&type, p + 14, 2);
        if ((p[16] == IMAGE_SYM_CLASS_EXTERNAL || p[16] == IMAGE_SYM_CLASS_STATIC) && (type & 0x30) == 0x20 &&
            secno > 0 && secno <= s->nsec) {
            DWORD r = s->sec[secno - 1].VirtualAddress + value;

            if (r <= rva && (!found || r > best_rva)) {
                found = TRUE;
                best = i;
                best_rva = r;
            }
        }
        i += p[17];   // its auxiliary records
    }
    if (!found)
        return FALSE;
    p = s->data + best * SYM_SIZE;
    if (p[0] || p[1] || p[2] || p[3]) {
        name = (const char *)p;
        max = 8;
    } else {
        DWORD at;

        memcpy(&at, p + 4, 4);
        if (at < 4 || at >= strsize)
            return FALSE;
        name = (const char *)strs + at;
        max = (int)(strsize - at);
    }
#ifndef _WIN64
    if (max > 1 && name[0] == '_')
        ++name, --max;
#endif
    if (max > cch - 1)
        max = cch - 1;
    lstrcpynA(out, name, max + 1);
#ifndef _WIN64
    {
        char *at = strrchr(out, '@');   // a stdcall name's "@4": not part of the function's name in the source
        if (at && at > out && at[1] >= '0' && at[1] <= '9' && strspn(at + 1, "0123456789") == strlen(at + 1))
            *at = '\0';
    }
#endif
    *off = rva - best_rva;
    return out[0] != '\0';
}

// A DLL's export nearest at or before rva.
static BOOL export_at(HANDLE proc, ULONG_PTR base, DWORD rva, char *out, int cch, DWORD *off)
{
    IMAGE_NT_HEADERS       nt;
    IMAGE_DATA_DIRECTORY   dir;
    IMAGE_EXPORT_DIRECTORY ed;
    DWORD *funcs = NULL, *names = NULL, nnames, nfuncs, i, best_rva = 0;
    WORD  *ords = NULL;
    long   best = -1;
    HANDLE heap = GetProcessHeap();

    out[0] = '\0';
    if (!image_headers(proc, base, &nt, NULL, NULL))
        return FALSE;
    dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress || !dir.Size || !peek(proc, base + dir.VirtualAddress, &ed, sizeof(ed)))
        return FALSE;
    nnames = ed.NumberOfNames < STUCK_EXPORTS ? ed.NumberOfNames : STUCK_EXPORTS;
    nfuncs = ed.NumberOfFunctions < 65536 ? ed.NumberOfFunctions : 65536;
    if (!nnames || !nfuncs)
        return FALSE;
    funcs = (DWORD *)HeapAlloc(heap, 0, nfuncs * sizeof(DWORD));
    names = (DWORD *)HeapAlloc(heap, 0, nnames * sizeof(DWORD));
    ords = (WORD *)HeapAlloc(heap, 0, nnames * sizeof(WORD));
    if (funcs && names && ords && peek(proc, base + ed.AddressOfFunctions, funcs, nfuncs * sizeof(DWORD)) &&
        peek(proc, base + ed.AddressOfNames, names, nnames * sizeof(DWORD)) &&
        peek(proc, base + ed.AddressOfNameOrdinals, ords, nnames * sizeof(WORD))) {
        for (i = 0; i < nnames; ++i) {
            DWORD f;

            if (ords[i] >= nfuncs)
                continue;
            f = funcs[ords[i]];
            if (f >= dir.VirtualAddress && f < dir.VirtualAddress + dir.Size)
                continue;   // a forwarder: a name, not code
            if (f && f <= rva && f > best_rva) {
                best = (long)i;
                best_rva = f;
            }
        }
        if (best >= 0) {
            char name[64];
            int  k;

            ZeroMemory(name, sizeof(name));
            // A name near the end of the image may not fill 64 bytes: shorter reads until one succeeds.
            for (k = (int)sizeof(name) - 1; k >= 8 && !peek(proc, base + names[best], name, (SIZE_T)k); k -= 8)
                ;
            name[sizeof(name) - 1] = '\0';
            lstrcpynA(out, name, cch);
            *off = rva - best_rva;
        }
    }
    if (funcs)
        HeapFree(heap, 0, funcs);
    if (names)
        HeapFree(heap, 0, names);
    if (ords)
        HeapFree(heap, 0, ords);
    return out[0] != '\0';
}

// A return address: the bytes before it end in a call (E8 rel32, or FF /2 in its 2- to 7-byte forms).
static BOOL after_call(HANDLE proc, ULONG_PTR at)
{
    unsigned char b[7];
    int           len;

    if (at < 8 || !peek(proc, at - 7, b, sizeof(b)))
        return FALSE;
    if (b[2] == 0xE8)
        return TRUE;
    for (len = 2; len <= 7; ++len) {
        const unsigned char *op = b + 7 - len;
        int mod, reg, rm;

        if (len == 5 || op[0] != 0xFF)
            continue;
        mod = op[1] >> 6;
        reg = (op[1] >> 3) & 7;
        rm = op[1] & 7;
        if (reg != 2)
            continue;
        if ((len == 2 && (mod == 3 || (mod == 0 && rm != 4 && rm != 5))) ||
            (len == 3 && ((mod == 1 && rm != 4) || (mod == 0 && rm == 4))) ||
            (len == 4 && mod == 1 && rm == 4) ||
            (len == 6 && ((mod == 2 && rm != 4) || (mod == 0 && rm == 5))) ||
            (len == 7 && (mod == 2 || mod == 0) && rm == 4))
            return TRUE;
    }
    return FALSE;
}

static int module_of(const StuckMod *mods, int n, ULONG_PTR at)
{
    int i;

    for (i = 0; i < n; ++i)
        if (at >= mods[i].base && at < mods[i].end)
            return i;
    return -1;
}

// "module!function+0x1a" (or "module+0x1a4b0"), appended at out + *len.
static void describe(HANDLE proc, const StuckMod *mods, int nmods, const StuckSyms *syms, ULONG_PTR at, char *out,
                     int cch, int *len)
{
    char  fn[96];
    DWORD off = 0;
    int   m = module_of(mods, nmods, at), w;

    if (m < 0)
        w = _snprintf(out + *len, (size_t)(cch - 1 - *len), "0x%lX", (unsigned long)at);
    else if ((m == 0 && syms->data && symbol_at(syms, (DWORD)(at - mods[0].base), fn, (int)sizeof(fn), &off)) ||
             (m > 0 && export_at(proc, mods[m].base, (DWORD)(at - mods[m].base), fn, (int)sizeof(fn), &off)))
        w = _snprintf(out + *len, (size_t)(cch - 1 - *len), "%s!%s+0x%lX", mods[m].name, fn, (unsigned long)off);
    else
        w = _snprintf(out + *len, (size_t)(cch - 1 - *len), "%s+0x%lX", mods[m].name,
                      (unsigned long)(at - mods[m].base));
    if (w > 0)
        *len += w;
    else
        *len = cch - 1;   // cut: the buffer is full
    out[*len] = '\0';
}

void stuck_where(HANDLE proc, DWORD tid, char *out, int cch)
{
    static ULONG_PTR stack[STUCK_STACK / sizeof(ULONG_PTR)];
    static StuckMod  mods[STUCK_MODS];
    static WCHAR     exe_path[APP_PATH_MAX + 8];
    StuckSyms        syms;
    IMAGE_NT_HEADERS nt;
    CONTEXT          ctx;
    HANDLE           t;
    ULONG_PTR        ip = 0, sp = 0, at;
    SIZE_T           have = 0;
    int              nmods, len = 0, calls = 0, dll_calls = 0, m;
    BOOL             left_out = FALSE;
    size_t           i;

    if (cch < 32)
        return;
    out[0] = '\0';
    t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!t) {
        _snprintf(out, (size_t)cch - 1, "its thread could not be opened (%lu)", (unsigned long)GetLastError());
        out[cch - 1] = '\0';
        return;
    }
    if (SuspendThread(t) != (DWORD)-1) {
        ZeroMemory(&ctx, sizeof(ctx));
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(t, &ctx)) {
#ifdef _WIN64
            ip = (ULONG_PTR)ctx.Rip;
            sp = (ULONG_PTR)ctx.Rsp;
#else
            ip = (ULONG_PTR)ctx.Eip;
            sp = (ULONG_PTR)ctx.Esp;
#endif
        }
        // The stack page by page: a read stops at the first page that is not there (the stack's top).
        for (at = sp; at && have < sizeof(stack);) {
            SIZE_T n = 4096 - (at & 4095);

            if (n > sizeof(stack) - have)
                n = sizeof(stack) - have;
            if (!peek(proc, at, (char *)stack + have, n))
                break;
            have += n;
            at += n;
        }
        ResumeThread(t);
    }
    CloseHandle(t);
    if (!ip) {
        lstrcpynA(out, "its place could not be read", cch);
        return;
    }
    nmods = list_modules(proc, mods, STUCK_MODS, exe_path, APP_PATH_MAX);
    ZeroMemory(&syms, sizeof(syms));
    if (nmods && image_headers(proc, mods[0].base, &nt, syms.sec, &syms.nsec) &&
        !file_symbols(exe_path, nt.FileHeader.TimeDateStamp, &syms) && exe_path[0]) {
        lstrcatW(exe_path, L".old");
        file_symbols(exe_path, nt.FileHeader.TimeDateStamp, &syms);
    }
    lstrcpynA(out, "at ", cch);
    len = 3;
    describe(proc, mods, nmods, &syms, ip, out, cch, &len);
    for (i = 0; i < have / sizeof(ULONG_PTR) && calls < STUCK_CALLS && len < cch - 24; ++i) {
        ULONG_PTR v = stack[i];

        m = module_of(mods, nmods, v);
        if (m < 0 || (i && stack[i - 1] == v) || !after_call(proc, v))
            continue;
        if (m > 0 && ++dll_calls > STUCK_DLL_CALLS) {   // mods[0] is our exe (list_modules)
            left_out = TRUE;
            continue;
        }
        if (left_out) {
            lstrcpynA(out + len, " < ...", cch - len);
            len += 6;
            left_out = FALSE;
        }
        lstrcpynA(out + len, " < ", cch - len);
        len += 3;
        describe(proc, mods, nmods, &syms, v - 1, out, cch, &len);   // -1: the call's own function, even a noreturn one at the end
        ++calls;
    }
    if (syms.data)
        HeapFree(GetProcessHeap(), 0, syms.data);
}
