/**
 * Boot bring-up: game functions replaced by host code because the translated
 * version cannot work as it is. Each is listed in manual_functions.json;
 * docs/graphics.md ("Boot log") says what failed without it.
 *
 * Guest calling convention: on entry [esp] is the guest return address and
 * the arguments follow it; returning pops the return address (and, for
 * stdcall, the arguments).
 */
#include <stdint.h>
#include <string.h>

#include "recomp_types.h"

/* void *memmove(void *dst, const void *src, size_t n) -- 0x0018DD10, cdecl.
 * (memcpy is the same function in this CRT.) MSVC's hand-written version
 * finishes its copies through jump tables indexed from the *end* of the
 * table (`jmp [ecx*4 + TrailUpVec]` and friends), which the lifter does not
 * see as a switch: at run time it became an indirect jump into the middle of
 * the function, "[ICALL] Failed to resolve VA 0x005804A4", and the copy's
 * tail bytes were never written. */
void memmove_0018DD10(void)
{
    uint32_t dst = MEM32(g_esp + 4), src = MEM32(g_esp + 8), n = MEM32(g_esp + 12);
    if (n)
        memmove((void *)XBOX_PTR(dst), (const void *)XBOX_PTR(src), n);
    g_eax = dst;
    g_esp += 4;
}

/* D3DXMatrixMultiply(pOut, pM1, pM2): the game's most called maths function
 * (5% of a match's time when translated from its x87 code). */
void D3DXMatrixMultiply_001B3C6C(void)
{
    uint32_t out = MEM32(g_esp + 4);
    const float *a = (const float *)XBOX_PTR(MEM32(g_esp + 8)), *b = (const float *)XBOX_PTR(MEM32(g_esp + 12));
    float r[16];
    int i, j;
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            r[i * 4 + j] = (float)((double)a[i * 4] * b[j] + (double)a[i * 4 + 1] * b[4 + j]
                                 + (double)a[i * 4 + 2] * b[8 + j] + (double)a[i * 4 + 3] * b[12 + j]);
    memcpy((void *)XBOX_PTR(out), r, sizeof r);
    g_eax = out;
    g_esp += 4 + 12;
}

/* The C runtime's 64-bit divisions (stdcall, dividend then divisor, result in edx:eax). Its shift loops
 * rotate through the carry flag (rcr), which the recompiler does not translate; the CPU divides 64 bits itself. */
static uint64_t arg64(int i) { return MEM32(g_esp + 4 + i * 8) | (uint64_t)MEM32(g_esp + 8 + i * 8) << 32; }
static void ret64(uint64_t v) { g_eax = (uint32_t)v; g_edx = (uint32_t)(v >> 32); g_esp += 4 + 16; }

void aulldiv_0018E410(void) { uint64_t a = arg64(0), b = arg64(1); ret64(b ? a / b : 0); }
void aullrem_0018F250(void) { uint64_t a = arg64(0), b = arg64(1); ret64(b ? a % b : 0); }
void alldiv_0018F470(void)
{
    int64_t a = (int64_t)arg64(0), b = (int64_t)arg64(1);
    ret64(b == 0 ? 0 : b == -1 ? 0 - (uint64_t)a : (uint64_t)(a / b));
}
/* quotient in edx:eax, remainder in ebx:ecx */
void aulldvrm_0018E370(void)
{
    uint64_t a = arg64(0), b = arg64(1), r = b ? a % b : 0;
    g_ecx = (uint32_t)r;
    g_ebx = (uint32_t)(r >> 32);
    ret64(b ? a / b : 0);
}

#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#pragma comment(lib, "dbghelp.lib")

/* The host call stack of this thread, to the log (translated functions carry
 * the game's names): for a debugging message that needs to say who called. */
void raw2_boot_host_stack(const char *tag)
{
    static volatile LONG sym;
    void *fr[32];
    USHORT i, c;
    char buf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
    if (InterlockedCompareExchange(&sym, 1, 0) == 0) {
        SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
        SymInitialize(GetCurrentProcess(), NULL, TRUE);
    }
    c = CaptureStackBackTrace(1, 32, fr, NULL);
    for (i = 0; i < c; i++) {
        DWORD64 d = 0;
        memset(buf, 0, sizeof buf);
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        if (SymFromAddr(GetCurrentProcess(), (DWORD64)(uintptr_t)fr[i], &d, si))
            fprintf(stderr, "[%s]   %s+0x%llX\n", tag, si->Name, (unsigned long long)d);
    }
    fflush(stderr);
}


/* RAW2_STACK_AT=<seconds>[,<seconds>...]: at those times after start, where
 * every thread of the game is (translated functions carry the game's addresses). */
#include <tlhelp32.h>
volatile LONG g_raw2_watch_armed, g_raw2_frame_no;
volatile LONGLONG g_raw2_frame_start;
volatile DWORD g_raw2_game_tid;         /* the thread that shows the frames (raw2_frame.c) */

void raw2_boot_all_stacks(const char *tag)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0), p = GetCurrentProcess();
    THREADENTRY32 te;
    te.dwSize = sizeof te;
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    SymInitialize(p, NULL, TRUE);
    if (snap == INVALID_HANDLE_VALUE) return;
    if (Thread32First(snap, &te)) do {
        HANDLE th;
        CONTEXT c;
        STACKFRAME64 f;
        DWORD64 rip[40];
        FILETIME a, b, kt, ut;
        int n = 0, i;
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        th = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) continue;
        if (SuspendThread(th) == (DWORD)-1) { CloseHandle(th); continue; }
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(th, &c)) {
            memset(&f, 0, sizeof f);
            f.AddrPC.Offset = c.Rip; f.AddrFrame.Offset = c.Rbp; f.AddrStack.Offset = c.Rsp;
            f.AddrPC.Mode = f.AddrFrame.Mode = f.AddrStack.Mode = AddrModeFlat;
            while (n < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, p, th, &f, &c, NULL, SymFunctionTableAccess64,
                                         SymGetModuleBase64, NULL) && f.AddrPC.Offset)
                rip[n++] = f.AddrPC.Offset;
        }
        GetThreadTimes(th, &a, &b, &kt, &ut);
        ResumeThread(th);
        fprintf(stderr, "[%s] thread %lu%s, CPU %.2f s\n", tag, te.th32ThreadID, te.th32ThreadID == g_raw2_game_tid ? " (game)" : "",
                (double)(((ULONGLONG)ut.dwHighDateTime << 32 | ut.dwLowDateTime) + ((ULONGLONG)kt.dwHighDateTime << 32 | kt.dwLowDateTime)) / 1e7);
        for (i = 0; i < n; i++) {
            char buf[sizeof(SYMBOL_INFO) + 256];
            SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
            DWORD64 d = 0;
            memset(buf, 0, sizeof buf);
            si->SizeOfStruct = sizeof(SYMBOL_INFO);
            si->MaxNameLen = 255;
            if (SymFromAddr(p, rip[i], &d, si))
                fprintf(stderr, "[%s]   %s+0x%llX\n", tag, si->Name, (unsigned long long)d);
        }
        CloseHandle(th);
    } while (Thread32Next(snap, &te));
    CloseHandle(snap);
    fflush(stderr);
}

static DWORD WINAPI stack_at_thread(LPVOID arg)
{
    const char *e = getenv("RAW2_STACK_AT");
    DWORD t0 = GetTickCount();
    (void)arg;
    while (e && *e) {
        DWORD at = (DWORD)(atof(e) * 1000.0), now = GetTickCount() - t0;
        if (at > now) Sleep(at - now);
        raw2_boot_all_stacks("STACK");
        e = strchr(e, ',');
        if (e) e++;
    }
    return 0;
}

void raw2_boot_watch_start(void)
{
    if (getenv("RAW2_STACK_AT"))
        CloseHandle(CreateThread(NULL, 0, stack_at_thread, NULL, 0, NULL));
}

int raw2_prepare_shaders_asked(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("RAW2_PREPARE_SHADERS") != NULL || strstr(GetCommandLineA(), "--prepare-shaders") != NULL;
    return on;
}
