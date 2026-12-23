/* Crash and hang reports, in Logs\crashes\:
 *
 *   crash_<yyyymmdd-hhmmss>.txt + .dmp + .png   hang_<yyyymmdd-hhmmss>.txt
 *
 * A crash. The faulting thread copies its registers and waits; a helper
 * thread that has existed since the start writes the report, so a full stack
 * or a broken heap still gets one. What matters is on disk first: the
 * reason, the registers and where in the game. Then come the stacks, then
 * the minidump, then the last picture, each of which may fail by itself.
 * Then this program starts itself with --crashed, which tells the player
 * and makes the report zip (a healthy program, not the crashed one), and
 * the game ends.
 *
 * The game never goes on after a fault in its own code. An access violation
 * leaves a function half done: what it was changing (a list, the save in
 * memory) may be broken, and a broken save is worse than a stopped game.
 * A fault inside a library of Windows may be one the library handles itself:
 * it gets a line in the log, and a report only if nobody handles it.
 *
 * A hang: no new frame for 20 s while the game is not reading files. See
 * hang_thread for what is not a hang.
 *
 * Test switches: RAW2_TEST_CRASH=1 (at the start, the game's thread),
 * =<seconds> (then, the game's thread), RAW2_TEST_CRASH_KIND=read | stack |
 * abort | helper; RAW2_TEST_HANG=<seconds>[,wait | spin]; RAW2_HANG_SECS (20, 0 off),
 * RAW2_TEST_CRASH_ZIP=1 (the zip without the message); RAW2_TEST_FAULTS=<seconds>.
 */
#include <windows.h>
#include <intrin.h>
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "raw2_log.h"
#include "xbox_print.h"

#pragma comment(lib, "dbghelp.lib")

extern RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp;
extern RECOMP_TLS uint32_t g_ebx, g_esi, g_edi, g_ebp, g_fs_base;
extern ptrdiff_t g_xbox_mem_offset;
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;
extern volatile DWORD g_raw2_game_tid;
unsigned long raw2_frame_count(void);

static const char *code_name(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_INT_OVERFLOW: return "integer divide overflow";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_IN_PAGE_ERROR: return "a page could not be read from disk";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data";
    case 0xE06D7363: return "C++ exception";
    case 0xC0000409: return "the C library stopped the program";
    default: return "exception";
    }
}

static void stamp(char *out, size_t n)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    _snprintf_s(out, n, _TRUNCATE, "%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}

static void crash_dir(char *out)
{
    sprintf_s(out, MAX_PATH, "%s\\crashes", raw2_log_dir());
    CreateDirectoryA(out, NULL);
}

static int guest_read32(uint32_t va, uint32_t *out)
{
    SIZE_T got = 0;
    return g_xbox_mem_offset
        && ReadProcessMemory(GetCurrentProcess(), (const void *)((uintptr_t)g_xbox_mem_offset + va), out, 4, &got) && got == 4;
}

static int is_guest_code(uint32_t va) { return va > g_xbox_code_lo && va < g_xbox_code_hi; }

/* What both kinds of report end with. */
static void put_game_state(raw2_text *t)
{
    static char b[16000];
    raw2_trail_state_text(b, sizeof b);
    raw2_put(t, "\nWhere in the game:\n%s", b);
    raw2_trail_tail(b, sizeof b, 60);
    raw2_put(t, "\nThe last events:\n%s", b);
}

static HANDLE s_out = INVALID_HANDLE_VALUE;
static size_t s_out_n;
static void write_so_far(raw2_text *t)
{
    DWORD w;
    if (s_out != INVALID_HANDLE_VALUE && t->n > s_out_n) {
        WriteFile(s_out, t->p + s_out_n, (DWORD)(t->n - s_out_n), &w, NULL);
        FlushFileBuffers(s_out);
        s_out_n = t->n;
    }
}

/* ── a crash ───────────────────────────────────────────────────────────── */

static struct {
    EXCEPTION_RECORD er;
    CONTEXT cx;
    EXCEPTION_POINTERS *ep;
    const char *what;               /* raw2_crash_fatal: no exception, but this */
    DWORD tid;
    HANDLE thread;
    uint32_t regs[8], fs;
    uint32_t icall[16];
    uint64_t icalls;
} C;
static volatile LONG s_crashing;
static HANDLE s_go, s_written;
static char s_text[160 * 1024];
static char s_txt_path[MAX_PATH];

/* Things that may hang on a lock the dead thread holds: on their own thread, not waited for long. */
static DWORD WINAPI quiet_thread(LPVOID arg)
{
    int i;
    (void)arg;
    for (i = 0; i < 4; i++)
        raw2_input_rumble(i, 0, 0);
    return 0;
}

static DWORD WINAPI picture_thread(LPVOID arg)
{
    extern int raw2_save_last_frame(const char *path);
    raw2_save_last_frame((const char *)arg);
    return 0;
}

static void on_own_thread(LPTHREAD_START_ROUTINE fn, void *arg, DWORD ms)
{
    HANDLE h = CreateThread(NULL, 0, fn, arg, 0, NULL);
    if (h) {
        WaitForSingleObject(h, ms);
        CloseHandle(h);
    }
}

static void write_crash(void)
{
    raw2_text t = { s_text, 0, sizeof s_text };
    char when[32], dir[MAX_PATH], name[420], dmp[MAX_PATH], png[MAX_PATH], where[300];
    HANDLE h;
    int i, shown;
    DWORD code = C.er.ExceptionCode;

    raw2_faults_ignore(1);
    on_own_thread(quiet_thread, NULL, 200);
    stamp(when, sizeof when);
    crash_dir(dir);
    sprintf_s(s_txt_path, MAX_PATH, "%s\\crash_%s.txt", dir, when);
    sprintf_s(dmp, MAX_PATH, "%s\\crash_%s.dmp", dir, when);
    sprintf_s(png, MAX_PATH, "%s\\crash_%s.png", dir, when);
    s_out = CreateFileA(s_txt_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    /* 1. the reason, on disk at once */
    raw2_name_host(C.cx.Rip, name, sizeof name);
    if (C.what)
        raw2_put(&t, "[CRASH] %s\n", C.what);
    else
        raw2_put(&t, "[CRASH] %s (0x%08lX) at %s\n", code_name(code), (unsigned long)code, name);
    raw2_put(&t, "WWE RAW 2 (Xbox, 2003) - Windows port: crash report\nVersion: %s\nBuild: %s\n", raw2_version_text(), raw2_build_id());
    raw2_put(&t, "When: %s, %.1f s after the start, frame %lu, thread %lu%s\n", when, raw2_uptime(), raw2_frame_count(),
             (unsigned long)C.tid, C.tid == g_raw2_game_tid ? " (the game's)" : "");
    if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR) && C.er.NumberParameters >= 2) {
        ULONG_PTR kind = C.er.ExceptionInformation[0], addr = C.er.ExceptionInformation[1], rel = addr - (ULONG_PTR)g_xbox_mem_offset;
        raw2_put(&t, "Fault: %s address 0x%llX", kind == 1 ? "writing" : kind == 8 ? "executing" : "reading", (unsigned long long)addr);
        if (g_xbox_mem_offset && rel <= 0xFFFFFFFFull)
            raw2_put(&t, " = the game's address 0x%08X%s", (uint32_t)rel, rel < 0x10000 ? " (a null pointer)" : "");
        raw2_put(&t, "\n");
    }
    raw2_trail_where_text(where, sizeof where);
    raw2_put(&t, "Where: %s\n", where[0] ? where : "not known");
    raw2_put(&t, "\nThe game's registers (this thread):\n  eax=%08X ecx=%08X edx=%08X ebx=%08X\n  esi=%08X edi=%08X esp=%08X ebp=%08X fs=%08X\n",
             C.regs[0], C.regs[1], C.regs[2], C.regs[3], C.regs[4], C.regs[5], C.regs[6], C.regs[7], C.fs);
    write_so_far(&t);
    raw2_problem_keyed("crash", name, "%s at %s: crashes\\crash_%s.txt", C.what ? C.what : code_name(code), name, when);
    raw2_log_flush();

    /* 2. where in the game */
    put_game_state(&t);
    write_so_far(&t);

    /* 3. the stacks */
    raw2_put(&t, "\nStack (sub_0009BE90 is the game's function at 0009BE90):\n");
    raw2_put_stack(&t, C.thread, &C.cx, 48);
    write_so_far(&t);
    raw2_put(&t, "\nThe game's own stack, return addresses from esp up (a scan: calls that are over can linger in it):\n");
    for (i = 0, shown = 0; i < 512 && shown < 32 && C.regs[6]; i++) {
        uint32_t v;
        if (!guest_read32(C.regs[6] + (uint32_t)i * 4, &v))
            break;
        if (is_guest_code(v) && raw2_name_guest(v, name, sizeof name)) {
            raw2_put(&t, "  [esp+%04X] 0x%08X  %s\n", i * 4, v, name);
            shown++;
        }
    }
    raw2_put(&t, "\nThe last calls through pointers (newest first; %llu so far):\n", (unsigned long long)C.icalls);
    for (i = 0; i < 16; i++)
        if (C.icall[i]) {
            raw2_name_guest(C.icall[i], name, sizeof name);
            raw2_put(&t, "  0x%08X  %s\n", C.icall[i], name);
        }
    raw2_put(&t, "\nThe PC's registers:\n  rax=%016llX rbx=%016llX rcx=%016llX rdx=%016llX\n"
             "  rsi=%016llX rdi=%016llX rsp=%016llX rbp=%016llX\n  r8 =%016llX r9 =%016llX r10=%016llX r11=%016llX\n"
             "  r12=%016llX r13=%016llX r14=%016llX r15=%016llX\n  rip=%016llX\n",
             C.cx.Rax, C.cx.Rbx, C.cx.Rcx, C.cx.Rdx, C.cx.Rsi, C.cx.Rdi, C.cx.Rsp, C.cx.Rbp, C.cx.R8, C.cx.R9, C.cx.R10, C.cx.R11,
             C.cx.R12, C.cx.R13, C.cx.R14, C.cx.R15, C.cx.Rip);
    write_so_far(&t);
    raw2_put(&t, "\nThe other threads:\n");
    raw2_put_threads(&t, g_raw2_game_tid);
    write_so_far(&t);
    raw2_log_block(s_text);

    /* 4. the minidump */
    h = CreateFileA(dmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei = { C.tid, C.ep, FALSE };
        BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h,
                                    (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
                                    C.ep ? &mei : NULL, NULL, NULL);
        CloseHandle(h);
        if (!ok)
            DeleteFileA(dmp);
        raw2_put(&t, "\nMinidump: %s\n", ok ? "written" : "could not be written");
    }
    raw2_put(&t, "==== end of the crash report ====\n");
    write_so_far(&t);
    CloseHandle(s_out);
    raw2_input_record_flush();

    /* 5. the last picture: the graphics card may be what is stuck */
    on_own_thread(picture_thread, png, 4000);
    raw2_log_keep(dir, "crash_*.txt", 10);
    raw2_log_keep(dir, "crash_*.png", 3);
    raw2_log_keep(dir, "crash_*.dmp", 3);
}

static void tell_the_player(void)
{
    const char *zip = getenv("RAW2_TEST_CRASH_ZIP");
    char exe[MAX_PATH], cmd[MAX_PATH * 2 + 40];
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (raw2_is_test_run() && !(zip && atoi(zip)))
        return;
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    sprintf_s(cmd, sizeof cmd, "\"%s\" --crashed \"%s\"", exe, s_txt_path);
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static DWORD WINAPI crash_thread(LPVOID arg)
{
    (void)arg;
    WaitForSingleObject(s_go, INFINITE);
    write_crash();
    tell_the_player();
    SetEvent(s_written);
    return 0;
}

static void crash(EXCEPTION_POINTERS *ep, const char *what)
{
    int i;
    if (InterlockedCompareExchange(&s_crashing, 1, 0) != 0) {
        /* the second thread to fall: the first one's report is being written, and ends the program */
        Sleep(60000);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    C.what = what;
    C.ep = ep;
    if (ep) {
        C.er = *ep->ExceptionRecord;
        C.cx = *ep->ContextRecord;
    } else {
        RtlCaptureContext(&C.cx);
        C.er.ExceptionCode = 0xC0000409u;
    }
    C.tid = GetCurrentThreadId();
    C.regs[0] = g_eax; C.regs[1] = g_ecx; C.regs[2] = g_edx; C.regs[3] = g_ebx;
    C.regs[4] = g_esi; C.regs[5] = g_edi; C.regs[6] = g_esp; C.regs[7] = g_ebp;
    C.fs = g_fs_base;
    for (i = 0; i < 16; i++)
        C.icall[i] = g_icall_trace[(g_icall_trace_idx - 1 - (uint32_t)i) & 15];
    C.icalls = g_icall_count;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &C.thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    SetEvent(s_go);
    WaitForSingleObject(s_written, 60000);
    raw2_log_ended();
    TerminateProcess(GetCurrentProcess(), C.er.ExceptionCode);
}

void raw2_crash_fatal(const char *what) { crash(NULL, what); }

/* The graphics driver stopped, was restarted, or the device was reset (gpu_d3d11.c: Present fails). The game cannot go on with it:
 * the picture would stand still. Said as it is, in the crash report (and so the problems log), which the player sees. */
static void gpu_lost(long hr, long why)
{
    static char what[300];
    const char *s = why == (long)0x887A0006 ? "the graphics card stopped responding and Windows restarted its driver"
                  : why == (long)0x887A0007 ? "the graphics driver was reset after a command it could not do"
                  : why == (long)0x887A0020 ? "the graphics driver failed inside"
                  : why == (long)0x887A0005 || hr == (long)0x887A0005 ? "the graphics driver was restarted, updated or removed"
                  : "the graphics device was lost";
    sprintf_s(what, sizeof what, "The graphics: %s (0x%08lX, 0x%08lX). Updating the graphics driver, or a lower ANTI-ALIASING in "
              "Options > Graphics, may help.", s, (unsigned long)hr, (unsigned long)why);
    raw2_crash_fatal(what);
}

static int is_fault(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_STACK_OVERFLOW
        || code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_INT_OVERFLOW || code == EXCEPTION_PRIV_INSTRUCTION
        || code == EXCEPTION_IN_PAGE_ERROR || code == EXCEPTION_DATATYPE_MISALIGNMENT;
}

int raw2_gamecode_has(uint64_t addr, uint64_t *base);

/* Every exception passes here first (main.c). */
long raw2_crash_veh(EXCEPTION_POINTERS *ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    HMODULE m = NULL;
    if (!is_fault(code) || raw2_faults_ignored() || !s_go || IsDebuggerPresent())
        return EXCEPTION_CONTINUE_SEARCH;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)(uintptr_t)ep->ContextRecord->Rip, &m);
    if (m != GetModuleHandleA(NULL) && m && !raw2_gamecode_has(ep->ContextRecord->Rip, NULL) && code != EXCEPTION_STACK_OVERFLOW) {
        static volatile LONG n;
        if (InterlockedIncrement(&n) <= 8) {
            char name[300];
            raw2_name_host(ep->ContextRecord->Rip, name, sizeof name);
            raw2_log("crash", "%s at %s: the library may handle it itself", code_name(code), name);
        }
        return EXCEPTION_CONTINUE_SEARCH;       /* unhandled: the filter below */
    }
    crash(ep, NULL);
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI unhandled_filter(EXCEPTION_POINTERS *ep)
{
    crash(ep, NULL);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* ── a hang ────────────────────────────────────────────────────────────── */

static void hang_report(const char *why)
{
    static char body[160 * 1024];
    raw2_text t = { body, 0, sizeof body };
    char dir[MAX_PATH], path[MAX_PATH], when[32], where[300], first[200] = "";
    const char *s;
    HANDLE h;
    DWORD w;

    stamp(when, sizeof when);
    crash_dir(dir);
    sprintf_s(path, MAX_PATH, "%s\\hang_%s.txt", dir, when);
    raw2_trail_where_text(where, sizeof where);
    raw2_put(&t, "[HANG] %s\nWWE RAW 2 (Xbox, 2003) - Windows port: hang report\nVersion: %s\nBuild: %s\n"
             "When: %s, %.1f s after the start, frame %lu\nWhere: %s\n", why, raw2_version_text(), raw2_build_id(), when, raw2_uptime(),
             raw2_frame_count(), where[0] ? where : "not known");
    raw2_put(&t, "\nEvery thread (each stopped for a moment to be read):\n");
    raw2_put_threads(&t, g_raw2_game_tid);
    put_game_state(&t);
    raw2_put(&t, "==== end of the hang report ====\n");
    h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, t.p, (DWORD)t.n, &w, NULL);
        CloseHandle(h);
    }
    /* the first function of the game on its stack says which hang it is */
    for (s = body; (s = strstr(s, "sub_")) != NULL; s += 4)
        if (strspn(s + 4, "0123456789ABCDEF") == 8) {
            sprintf_s(first, sizeof first, ", in %.12s", s);
            break;
        }
    raw2_problem_keyed("hang", first[0] ? first : "hang", "%s%s: crashes\\hang_%s.txt", why, first, when);
    raw2_log_block(body);
    raw2_log_keep(dir, "hang_*.txt", 6);
}

/* Frames stopped is not yet a hang:
 *  - the game reads files: a load, however slow the disk. Only after two
 *    minutes is it reported, as a load that takes too long;
 *  - the player holds the window's title bar or its menu: Windows keeps the
 *    window's thread until they let go;
 *  - a debugger is attached;
 *  - the PC slept, or the whole program was stopped: this thread stood still too;
 *  - the game shows an error about a save or the disk and waits for a button
 *    (sub_00189A70 draws nothing meanwhile): told as that, once;
 *  - the first frame has its own time (90 s), and a movie shows no game frames
 *    but pictures (raw2_fps). */
static DWORD WINAPI hang_thread(LPVOID arg)
{
    const char *e = getenv("RAW2_HANG_SECS");
    double limit = e && *e ? atof(e) : 20.0, still = 0, quiet = 0, last_t = raw2_uptime();
    unsigned long last = 0;
    long long read = 0;
    int reported = 0, reports = 0, asks = 0;
    double reported_at = 0;
    (void)arg;
    while (limit > 0) {
        unsigned long now;
        double t, dt;
        GUITHREADINFO gi = { sizeof gi };
        Sleep(500);
        t = raw2_uptime();
        dt = t - last_t;
        last_t = t;
        now = raw2_frame_count();
        if (now != last) {
            if (reported)
                raw2_log("crash", "the game goes on after %.0f s (frame %lu)", still + dt, now);
            last = now;
            still = quiet = 0;
            reported = asks = 0;
            continue;
        }
        if (dt > 3.0 || IsDebuggerPresent() || s_crashing)
            continue;
        if (GetGUIThreadInfo(g_raw2_game_tid, &gi) && (gi.flags & (GUI_INMOVESIZE | GUI_INMENUMODE | GUI_SYSTEMMENUMODE)))
            continue;
        still += dt;
        if ((double)(g_xbox_read_bytes - read) > 800e3 * dt || raw2_trail_file_age() < 1.5) {       /* (music alone reads less) */
            quiet = 0;
        } else {
            quiet += dt;
        }
        read = g_xbox_read_bytes;
        if (now && !asks && quiet >= 3.0) {
            asks = raw2_thread_in(g_raw2_game_tid, 0x00189A70u) ? 1 : -1;
            if (asks == 1)
                raw2_problem("save", "the game says that loading, saving or checking the hard disk failed, and waits for a button");
        }
        if (asks == 1 && !raw2_thread_in(g_raw2_game_tid, 0x00189A70u))
            asks = -1, quiet = 0;
        if (reported || reports >= 3 || asks == 1)
            continue;
        if (quiet >= (now ? limit : 90.0) || still >= 120.0) {
            char why[160];
            if (still - quiet > 5.0 && quiet < limit)
                sprintf_s(why, sizeof why, "no new picture for %.0f s, files are still being read (the last %.1f s ago)", still, quiet);
            else if (!now)
                sprintf_s(why, sizeof why, "no first picture after %.0f s", still);
            else
                sprintf_s(why, sizeof why, "no new picture for %.0f s", still);
            reported = 1;
            reports++;
            reported_at = t;
            hang_report(why);
            last_t = raw2_uptime();
        }
    }
    return 0;
}

/* ── start, and the test switches ──────────────────────────────────────── */

static int overflow(int n)
{
    volatile char big[4096];
    big[0] = (char)n;
    return n > 0x7FFFFFF0 ? 0 : overflow(n + 1) + big[0];
}

static void crash_now(void)
{
    const char *k = getenv("RAW2_TEST_CRASH_KIND");
    raw2_log("crash", "RAW2_TEST_CRASH: crashing on purpose (%s)", k ? k : "write");
    if (k && !strcmp(k, "stack")) overflow(1);
    if (k && !strcmp(k, "abort")) abort();
    if (k && !strcmp(k, "fastfail"))           /* past every handler, as when a driver ends the program: only Windows' own log has it */
        __fastfail(7);                          /* (not when started from Git Bash: its error mode, which children keep, stops that log) */
    if (k && !strcmp(k, "read")) g_eax = *(volatile uint32_t *)((uintptr_t)g_xbox_mem_offset + 0xBAD00010u);
    *(volatile uint32_t *)(uintptr_t)(g_xbox_mem_offset ? g_xbox_mem_offset + 0xBAD00010ull : 0x10) = 1;
    *(volatile int *)(uintptr_t)0x10 = 1;
}

static DWORD WINAPI test_thread(LPVOID arg) { Sleep((DWORD)(uintptr_t)arg); crash_now(); return 0; }

/* RAW2_TEST_FAULTS=<seconds>: one of each kind of problem, a frame apart, through the code that tells of the real ones. */
static void one_of_each(void)
{
    extern uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
    extern void recomp_icall_fail_log(uint32_t va), recomp_icall_not_code_log(uint32_t va);
    static int step;
    switch (step++) {
    case 0: raw2_log("crash", "RAW2_TEST_FAULTS: one of each problem, on purpose"); break;
    case 1: recomp_icall_fail_log(0x00045B41u); break;
    case 2: recomp_icall_not_code_log(0); break;
    case 3: xbox_HeapAlloc(60u << 20, 16); break;
    case 4: g_xbox_file_sink(L"X:\\GameData\\Movie\\Menu\\test.xmv", ERROR_FILE_NOT_FOUND, 0.1); break;
    case 5: g_xbox_file_sink(L"X:\\GameData\\Scene.fpk", ERROR_SHARING_VIOLATION, 2500.0); break;
    case 6: fprintf(stderr, "  [GPU] ps_5_0 shader failed: test\n"); break;
    case 7: fprintf(stderr, "[GPU] Present fails 0x%08X, device removed reason 0x%08X\n", 0x887A0005u, 0x887A0006u); break;
    case 8: fprintf(stderr, "[INPUT] player %d: %s is gone\n", 1, "test pad"); break;
    case 9: { double e = raw2_uptime() + 0.3; while (raw2_uptime() < e) Sleep(10); } break;
    default: break;
    }
}

/* Once a frame, the game's thread (raw2_trail_frame). */
void raw2_crash_test_frame(void)
{
    static double crash_at = -1, hang_at, faults_at;
    static char how[16];
    if (crash_at < 0) {
        const char *c = getenv("RAW2_TEST_CRASH"), *h = getenv("RAW2_TEST_HANG"), *k = getenv("RAW2_TEST_CRASH_KIND");
        crash_at = c && atof(c) > 1 && !(k && !strcmp(k, "helper")) ? atof(c) : 0;
        hang_at = h ? atof(h) : 0;
        faults_at = getenv("RAW2_TEST_FAULTS") ? atof(getenv("RAW2_TEST_FAULTS")) : 0;
        if (h && strchr(h, ','))
            strcpy_s(how, sizeof how, strchr(h, ',') + 1);
    }
    if (faults_at > 0 && raw2_uptime() >= faults_at)
        one_of_each();
    if (crash_at > 0 && raw2_uptime() >= crash_at)
        crash_now();
    if (hang_at > 0 && raw2_uptime() >= hang_at) {
        double end = raw2_uptime() + 30.0;
        hang_at = 0;
        raw2_log("crash", "RAW2_TEST_HANG: standing still for 30 s on purpose (%s)", how[0] ? how : "wait");
        while (raw2_uptime() < end)
            if (strcmp(how, "spin"))
                Sleep(100);
    }
}

void raw2_crash_test_now(void)
{
    const char *e = getenv("RAW2_TEST_CRASH");
    if (e && atoi(e) == 1)
        crash_now();
}

void raw2_crash_init(void)
{
    static int done;
    HANDLE h;
    const char *e = getenv("RAW2_TEST_CRASH"), *k = getenv("RAW2_TEST_CRASH_KIND");
    ULONG reserve = 64 * 1024;
    if (done)
        return;
    done = 1;
    raw2_names_init();
    s_written = CreateEventA(NULL, TRUE, FALSE, NULL);
    h = CreateThread(NULL, 1 << 20, crash_thread, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
    SetThreadStackGuarantee(&reserve);
    s_go = CreateEventA(NULL, TRUE, FALSE, NULL);
    SetUnhandledExceptionFilter(unhandled_filter);
    {
        extern void (*gpu_on_device_lost)(long hr, long why);
        gpu_on_device_lost = gpu_lost;
    }
    h = CreateThread(NULL, 0, hang_thread, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
    if (e && atof(e) > 1 && k && !strcmp(k, "helper"))
        CloseHandle(CreateThread(NULL, 0, test_thread, (LPVOID)(uintptr_t)(atof(e) * 1000.0), 0, NULL));
}
