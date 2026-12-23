/* Names for addresses, and the stacks of threads: for crash and hang reports.
 *
 * Every translated function is an ordinary function in this exe (or in raw2_game.dll), and the
 * dispatch table (recomp_lookup) knows where each one is. That table turns a
 * host address back into the game's own function without any symbol file, so a
 * player's report has names too: sub_0009BE90 is the function at 0009BE90 of
 * default.xbe, and port/tools/report_open.py adds the names we know of.
 * The port's own functions come out as "exe+0x1234"; the tool names those from
 * port/symbols/<build id>.txt.gz. With the .pdb beside the exe (a development
 * build) the names and lines are in the report already.
 */
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "raw2_log.h"
#include "xbox_print.h"

#define CODE_LO 0x00011000u
#define CODE_HI 0x00240000u
#define MAX_FN  16000

typedef void (*recomp_func_t)(void);
recomp_func_t recomp_lookup(uint32_t xbox_va);
extern volatile DWORD g_raw2_game_tid;

static struct { uint32_t va; uint64_t host; } s_by_va[MAX_FN], s_by_host[MAX_FN];
static int s_fn;
static volatile LONG s_fn_ready;
static int s_pdb;
static CRITICAL_SECTION s_dbghelp;                  /* dbghelp is single-threaded */
static uint64_t s_exe_lo, s_exe_hi;
static __declspec(thread) int t_ignore;

int raw2_faults_ignored(void) { return t_ignore; }
void raw2_faults_ignore(int on) { t_ignore = on; }

void raw2_put(raw2_text *t, const char *fmt, ...)
{
    va_list ap;
    if (t->n + 1 >= t->cap)
        return;
    va_start(ap, fmt);
    _vsnprintf_s(t->p + t->n, t->cap - t->n, _TRUNCATE, fmt, ap);
    va_end(ap);
    t->n += strlen(t->p + t->n);
}

int raw2_gamecode_has(uint64_t addr, uint64_t *base);

static int by_host(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)((const char *)a + 8), y = *(const uint64_t *)((const char *)b + 8);
    return x < y ? -1 : x > y;
}

static void build_table(void)
{
    uint32_t va;
    int n = 0;
    for (va = CODE_LO; va < CODE_HI && n < MAX_FN; va++) {
        recomp_func_t f = recomp_lookup(va);
        if (f) {
            s_by_va[n].va = va;
            s_by_va[n++].host = (uint64_t)(uintptr_t)f;
        }
    }
    memcpy(s_by_host, s_by_va, sizeof s_by_va[0] * (size_t)n);
    qsort(s_by_host, (size_t)n, sizeof s_by_host[0], by_host);
    s_fn = n;
    InterlockedExchange(&s_fn_ready, 1);
}

static DWORD WINAPI table_thread(LPVOID arg)
{
    IMAGEHLP_MODULE64 m;
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    build_table();
    EnterCriticalSection(&s_dbghelp);
    memset(&m, 0, sizeof m);
    m.SizeOfStruct = sizeof m;
    /* (asking for a symbol loads the .pdb, if there is one) */
    {
        char b[sizeof(SYMBOL_INFO) + 64];
        DWORD64 d;
        memset(b, 0, sizeof b);
        ((SYMBOL_INFO *)b)->SizeOfStruct = sizeof(SYMBOL_INFO);
        ((SYMBOL_INFO *)b)->MaxNameLen = 60;
        SymFromAddr(GetCurrentProcess(), (DWORD64)(uintptr_t)raw2_names_init, &d, (SYMBOL_INFO *)b);
    }
    s_pdb = SymGetModuleInfo64(GetCurrentProcess(), (DWORD64)(uintptr_t)raw2_names_init, &m) && m.SymType == SymPdb;
    LeaveCriticalSection(&s_dbghelp);
    raw2_log("crash", "names for reports: %d functions of the game%s", s_fn, s_pdb ? ", and the .pdb" : "");
    return 0;
}

void raw2_names_init(void)
{
    const char *b = (const char *)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
    HANDLE h;
    s_exe_lo = (uint64_t)(uintptr_t)b;
    s_exe_hi = s_exe_lo + nt->OptionalHeader.SizeOfImage;
    InitializeCriticalSection(&s_dbghelp);
    SymSetSearchPath(GetCurrentProcess(), raw2_exe_dir());
    h = CreateThread(NULL, 0, table_thread, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
}

static int lock_dbghelp(void)
{
    int i;
    for (i = 0; i < 100; i++) {
        if (TryEnterCriticalSection(&s_dbghelp))
            return 1;
        Sleep(20);
    }
    return 0;
}

void raw2_name_host(uint64_t addr, char *out, size_t n)
{
    DWORD64 base = 0;
    PRUNTIME_FUNCTION fe;
    uint64_t code_lo = 0;
    int code = raw2_gamecode_has(addr, &code_lo);       /* in raw2_game.dll (a release) */
    if (!code && (addr < s_exe_lo || addr >= s_exe_hi)) {
        /* a library of Windows or of a driver: its name, and the nearest export */
        HMODULE m = NULL;
        char path[MAX_PATH] = "?", near_[200] = "";
        const char *s;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)addr, &m);
        if (m)
            GetModuleFileNameA(m, path, MAX_PATH);
        if (m && lock_dbghelp()) {
            char b[sizeof(SYMBOL_INFO) + 200];
            SYMBOL_INFO *si = (SYMBOL_INFO *)b;
            DWORD64 d = 0;
            memset(b, 0, sizeof b);
            si->SizeOfStruct = sizeof(SYMBOL_INFO);
            si->MaxNameLen = 180;
            if (SymFromAddr(GetCurrentProcess(), addr, &d, si))
                sprintf_s(near_, sizeof near_, " (%s+0x%llX)", si->Name, (unsigned long long)d);
            LeaveCriticalSection(&s_dbghelp);
        }
        s = strrchr(path, '\\');
        if (m)
            _snprintf_s(out, n, _TRUNCATE, "%s+0x%llX%s", s ? s + 1 : path, (unsigned long long)(addr - (uint64_t)(uintptr_t)m), near_);
        else
            _snprintf_s(out, n, _TRUNCATE, "0x%llX (no module)", (unsigned long long)addr);
        return;
    }
    if (s_pdb && !code && lock_dbghelp()) {
        char b[sizeof(SYMBOL_INFO) + 300];
        SYMBOL_INFO *si = (SYMBOL_INFO *)b;
        IMAGEHLP_LINE64 ln;
        DWORD64 d = 0;
        DWORD ld = 0;
        int ok;
        memset(b, 0, sizeof b);
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 299;
        ok = SymFromAddr(GetCurrentProcess(), addr, &d, si);
        if (ok) {
            size_t k;
            _snprintf_s(out, n, _TRUNCATE, "%s+0x%llX", si->Name, (unsigned long long)d);
            memset(&ln, 0, sizeof ln);
            ln.SizeOfStruct = sizeof ln;
            k = strlen(out);
            if (strncmp(si->Name, "sub_", 4) && SymGetLineFromAddr64(GetCurrentProcess(), addr, &ld, &ln) && ln.FileName) {
                const char *f = strrchr(ln.FileName, '\\');
                f = f ? f + 1 : ln.FileName;
                if (strncmp(f, "recomp_0", 8))
                    _snprintf_s(out + k, n - k, _TRUNCATE, "  (%s:%lu)", f, (unsigned long)ln.LineNumber);
            }
        }
        LeaveCriticalSection(&s_dbghelp);
        if (ok)
            return;
    }
    if (!s_fn_ready)
        build_table();
    fe = RtlLookupFunctionEntry(addr, &base, NULL);
    if (fe) {
        uint64_t start = base + fe->BeginAddress;
        int lo = 0, hi = s_fn;
        while (hi - lo > 1) {
            int mid = (lo + hi) / 2;
            if (s_by_host[mid].host <= start) lo = mid; else hi = mid;
        }
        if (s_fn && s_by_host[lo].host == start) {
            _snprintf_s(out, n, _TRUNCATE, "sub_%08X+0x%llX", s_by_host[lo].va, (unsigned long long)(addr - start));
            return;
        }
    }
    _snprintf_s(out, n, _TRUNCATE, code ? "game+0x%llX" : "exe+0x%llX", (unsigned long long)(addr - (code ? code_lo : s_exe_lo)));
}

int raw2_name_guest(uint32_t va, char *out, size_t n)
{
    int lo = 0, hi;
    out[0] = 0;
    if (!s_fn_ready)
        build_table();
    hi = s_fn;
    if (!s_fn || va < s_by_va[0].va || va >= CODE_HI)
        return 0;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (s_by_va[mid].va <= va) lo = mid; else hi = mid;
    }
    if (s_pdb && lock_dbghelp()) {
        char b[sizeof(SYMBOL_INFO) + 200];
        SYMBOL_INFO *si = (SYMBOL_INFO *)b;
        DWORD64 d = 0;
        int ok;
        memset(b, 0, sizeof b);
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 180;
        ok = SymFromAddr(GetCurrentProcess(), s_by_va[lo].host, &d, si) && d == 0;
        if (ok)
            _snprintf_s(out, n, _TRUNCATE, "%s+0x%X", si->Name, va - s_by_va[lo].va);
        LeaveCriticalSection(&s_dbghelp);
        if (ok)
            return 1;
    }
    _snprintf_s(out, n, _TRUNCATE, "sub_%08X+0x%X", s_by_va[lo].va, va - s_by_va[lo].va);
    return 1;
}

/* ── stacks ────────────────────────────────────────────────────────────── */

static int read_mem(uint64_t at, void *out, size_t n)
{
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void *)(uintptr_t)at, out, n, &got) && got == n;
}

/* The unwinder itself, without dbghelp: nothing here takes the heap's lock,
 * which a stopped thread may hold. */
int raw2_walk(void *thread, const struct _CONTEXT *from, uint64_t *rip, int max)
{
    CONTEXT c = *from;
    int n = 0, was = t_ignore;
    (void)thread;
    t_ignore = 1;
    __try {
        while (n < max && c.Rip) {
            DWORD64 base = 0, frame = 0;
            PVOID data = NULL;
            PRUNTIME_FUNCTION fe;
            uint64_t sp = c.Rsp;
            rip[n++] = c.Rip;
            fe = RtlLookupFunctionEntry(n > 1 ? c.Rip - 1 : c.Rip, &base, NULL);
            if (fe) {
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, fe, &c, &data, &frame, NULL);
            } else {
                uint64_t ret;
                if (!read_mem(c.Rsp, &ret, 8))
                    break;
                c.Rip = ret;
                c.Rsp += 8;
            }
            if (c.Rsp <= sp)
                break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    t_ignore = was;
    return n;
}

void raw2_put_stack(raw2_text *t, void *thread, const struct _CONTEXT *from, int max)
{
    static uint64_t rip[4000];          /* (one report at a time) */
    char name[420];
    int n, i;
    n = raw2_walk(thread, from, rip, 4000);
    for (i = 0; i < n; i++) {
        if (n > max && i == max - 16) {             /* a very deep one: its end says what began it */
            raw2_put(t, "    ... %d more ...\n", n - max);
            i = n - 16;
        }
        raw2_name_host(rip[i], name, sizeof name);
        raw2_put(t, "    #%-2d %s\n", i, name);
    }
}

int raw2_thread_in(unsigned long tid, uint32_t guest_fn)
{
    recomp_func_t f = recomp_lookup(guest_fn);
    HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
    CONTEXT c;
    uint64_t rip[40];
    int n = 0, i, hit = 0;
    if (!th)
        return 0;
    memset(&c, 0, sizeof c);
    c.ContextFlags = CONTEXT_FULL;
    if (SuspendThread(th) != (DWORD)-1) {
        if (GetThreadContext(th, &c))
            n = raw2_walk(th, &c, rip, 40);
        ResumeThread(th);
    }
    CloseHandle(th);
    for (i = 0; i < n && f && !hit; i++) {
        DWORD64 base = 0;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(rip[i], &base, NULL);
        hit = fe && base + fe->BeginAddress == (uint64_t)(uintptr_t)f;
    }
    return hit;
}

/* ── every thread ──────────────────────────────────────────────────────── */

typedef LONG (NTAPI *query_thread_t)(HANDLE, int, PVOID, ULONG, PULONG);
typedef HRESULT (WINAPI *get_desc_t)(HANDLE, PWSTR *);

static const char *wait_text(DWORD tid, char *out, size_t n)
{
    static const char *const kind[] = { "", "the game's lock", "the game's object", "a file read of", "a file write of", "a file open" };
    LARGE_INTEGER now, f;
    int i;
    out[0] = 0;
    for (i = 0; i < XBOX_WAIT_SLOTS; i++) {
        const xbox_wait_slot *w = &g_xbox_waits[i];
        if (w->tid != tid || w->kind == XBOX_WAIT_NONE)
            continue;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&f);
        _snprintf_s(out, n, _TRUNCATE, ", waits %.1f s for %s", (double)(now.QuadPart - w->since) / (double)f.QuadPart, kind[w->kind]);
        if (w->kind == XBOX_WAIT_READ || w->kind == XBOX_WAIT_WRITE)
            _snprintf_s(out + strlen(out), n - strlen(out), _TRUNCATE, " %u bytes", w->id);
        else if (w->kind != XBOX_WAIT_OPEN)
            _snprintf_s(out + strlen(out), n - strlen(out), _TRUNCATE, " %08X%s", w->id, w->ms == 0xFFFFFFFFu ? "" : " (with a time limit)");
        if (w->kind == XBOX_WAIT_LOCK) {
            extern unsigned long xbox_cs_owner_of(uint32_t guest_va);
            unsigned long o = xbox_cs_owner_of(w->id);
            if (o)
                _snprintf_s(out + strlen(out), n - strlen(out), _TRUNCATE, ", held by thread %lu", o);
        }
        break;
    }
    return out;
}

void raw2_put_threads(raw2_text *t, unsigned long first_tid)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    query_thread_t query = (query_thread_t)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    get_desc_t desc = (get_desc_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    THREADENTRY32 te;
    DWORD tids[128];
    double cpu0[128];
    int n = 0, i, pass;
    te.dwSize = sizeof te;
    if (snap == INVALID_HANDLE_VALUE)
        return;
    if (Thread32First(snap, &te))
        do {
            if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId() || n >= 128)
                continue;
            tids[n++] = te.th32ThreadID;
            if (te.th32ThreadID == first_tid) {
                tids[n - 1] = tids[0];
                tids[0] = first_tid;
            }
        } while (Thread32Next(snap, &te));
    CloseHandle(snap);

    /* twice, 300 ms apart: does it work, or wait? */
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < n; i++) {
            HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, tids[i]);
            FILETIME a, b, k, u;
            double cpu = 0;
            CONTEXT c;
            uint64_t rip[40];
            int depth = 0, j;
            char name[420], wait[200];
            void *start = NULL;
            PWSTR dn = NULL;
            if (!th)
                continue;
            if (GetThreadTimes(th, &a, &b, &k, &u))
                cpu = (double)(((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e7;
            if (pass == 0) {
                cpu0[i] = cpu;
                CloseHandle(th);
                continue;
            }
            if (query)
                query(th, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof start, NULL);
            if (desc)
                desc(th, &dn);
            memset(&c, 0, sizeof c);
            c.ContextFlags = CONTEXT_FULL;
            if (SuspendThread(th) != (DWORD)-1) {
                if (GetThreadContext(th, &c))
                    depth = raw2_walk(th, &c, rip, 40);
                ResumeThread(th);
            }
            CloseHandle(th);
            raw2_name_host((uint64_t)(uintptr_t)start, name, sizeof name);
            raw2_put(t, "  thread %lu%s: started at %s, %.2f s of CPU, %s%s\n", tids[i],
                     tids[i] == g_raw2_game_tid ? " (the game)" : "", name, cpu,
                     cpu - cpu0[i] > 0.2 ? "working hard" : cpu - cpu0[i] > 0.01 ? "working a little" : "not working",
                     wait_text(tids[i], wait, sizeof wait));
            if (dn) {
                if (dn[0])
                    raw2_put(t, "    named %S\n", dn);
                LocalFree(dn);
            }
            for (j = 0; j < depth; j++) {
                raw2_name_host(rip[j], name, sizeof name);
                raw2_put(t, "    #%-2d %s\n", j, name);
            }
        }
        if (pass == 0)
            Sleep(300);
    }
}

/* ── calls that went nowhere (recomp_manual.c) ─────────────────────────── */

/* The call is skipped and the game goes on, but a piece of it did not happen.
 * Told per address and caller, at the 1st, 10th, 100th ... time. */
void raw2_bad_call(uint32_t va, const char *what)
{
    static struct { uint32_t va, from; unsigned n; } k[64];
    static int n;
    uint32_t from = g_esp > 0x10000u && g_esp < 0x04000000u ? MEM32(g_esp) : 0;
    unsigned c, p;
    int i;
    char name[200], key[48];
    for (i = 0; i < n; i++)
        if (k[i].va == va && k[i].from == from)
            break;
    if (i == n) {
        if (n == 64)
            return;
        k[n].va = va;
        k[n++].from = from;
    }
    c = ++k[i].n;
    for (p = c; p >= 10 && p % 10 == 0; p /= 10) ;
    if (p != 1)
        return;
    if (!raw2_name_guest(from, name, sizeof name))
        strcpy_s(name, sizeof name, "?");
    sprintf_s(key, sizeof key, "%08X from %08X", va, from);
    for (i = 0; key[i]; i++)                        /* (letters, so that the address stays part of the key) */
        if (key[i] >= '0' && key[i] <= '9') key[i] += 'g' - '0';
    raw2_problem_keyed("call", key, "[ICALL] call to 0x%08X skipped (%s), from 0x%08X %s, %u time%s", va, what, from, name, c, c == 1 ? "" : "s");
    if (c == 1) {
        static char b[3000];
        raw2_text t = { b, 0, sizeof b };
        CONTEXT cx;
        uint64_t rip[12];
        int depth;
        RtlCaptureContext(&cx);
        depth = raw2_walk(GetCurrentThread(), &cx, rip, 12);
        for (i = 1; i < depth; i++) {
            raw2_name_host(rip[i], name, sizeof name);
            raw2_put(&t, "    #%-2d %s\n", i, name);
        }
        raw2_log("call", "who called:\n%.1900s", b);
    }
}
