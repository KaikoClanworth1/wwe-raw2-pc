/* The logs, in Logs\ beside the game (docs/logs.md):
 *
 *   session_<yyyymmdd-hhmmss>.txt   everything of one run; the last SESSIONS_KEPT stay
 *   problems.txt                    only what went wrong, of all runs, equal lines counted
 *
 *   [  12.345 f702] [gfx] text      seconds since the start, frame, area
 *
 * A line goes into a queue in memory; a thread of its own writes the queue
 * to the file four times a second, at once for a problem. The game never
 * waits for the disk. Every way out of the program empties the queue: the
 * crash report, ExitProcess (the TLS callback below), raw2_log_ended before
 * a TerminateProcess.
 *
 * [log] level: 0 problems only, 1 normal (default), 2 also the runtime's
 * kernel calls, files and heap, 3 everything, never thinned out. A test run
 * has 3 unless RAW2_LOG_LEVEL says otherwise, and gets every line on stderr
 * too (port/runs/<name>.err). RAW2_LOG_DIR moves the folder.
 *
 * The runtime's own messages (xbox_print.h) arrive here as whole lines and
 * are sorted by k_rules.
 */
#include <windows.h>
#include <intrin.h>
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raw2_log.h"
#include "xbox_print.h"
#undef fprintf          /* (this file writes the real stderr) */
#undef fputc

#ifndef RAW2_VERSION
#define RAW2_VERSION "dev"
#endif

#define SESSIONS_KEPT   5
#define SESSION_MAX     (24u << 20)       /* a session log stops growing here; problems still arrive */
#define PROBLEMS_MAX    (256u << 10)      /* problems.txt: cut to its newest half at a start */
#define QUEUE           (512u << 10)
#define THIN            8

static INIT_ONCE s_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_cs, s_file_cs;  /* the queue; the files (taken first) */
static HANDLE s_file = INVALID_HANDLE_VALUE, s_wake;
static LARGE_INTEGER s_t0, s_freq;
static char s_exe_dir[MAX_PATH], s_dir[MAX_PATH], s_save_dir[MAX_PATH];
static char s_session[MAX_PATH], s_problems[MAX_PATH], s_running[MAX_PATH];
static int s_tee, s_test_run, s_level = 1, s_running_mine;
static char s_queue[2][QUEUE];
static unsigned s_qn, s_q;                /* bytes in the queue being filled, and which of the two it is */
static unsigned s_written;                /* of the session file */
static volatile LONG s_lost;              /* lines that found the queue full */
static volatile LONG s_problem_count;
static char s_prev_end[800];              /* how the run before ended, if badly */

unsigned long raw2_frame_count(void);

double raw2_uptime(void)
{
    LARGE_INTEGER now;
    if (!s_freq.QuadPart)
        return 0.0;
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - s_t0.QuadPart) / (double)s_freq.QuadPart;
}

static BOOL CALLBACK init_once(PINIT_ONCE once, PVOID param, PVOID *ctx);
static void ready(void) { InitOnceExecuteOnce(&s_once, init_once, NULL, NULL); }

const char *raw2_exe_dir(void) { ready(); return s_exe_dir; }
const char *raw2_log_dir(void) { ready(); return s_dir; }
const char *raw2_log_session(void) { ready(); return s_session; }
int raw2_log_level(void) { return s_level; }
long raw2_problem_count(void) { return s_problem_count; }
const char *raw2_save_dir(void)
{
    const char *e = getenv("RAW2_SAVE_DIR");
    ready();
    return e && *e ? e : s_save_dir;
}
int raw2_is_test_run(void) { ready(); return s_test_run; }
const char *raw2_version_text(void) { return RAW2_VERSION " (built " __DATE__ " " __TIME__ ")"; }

/* Names this very exe: port/symbols/<id>.txt.gz has its functions. */
const char *raw2_build_id(void)
{
    static char id[24];
    if (!id[0]) {
        const char *b = (const char *)GetModuleHandleA(NULL);
        const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
        sprintf_s(id, sizeof id, "%08lX%lX", nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    }
    return id;
}

/* ── the queue ─────────────────────────────────────────────────────────── */

static void write_out(const char *p, unsigned n)
{
    DWORD w;
    if (!n)
        return;
    if (s_file != INVALID_HANDLE_VALUE && s_written < SESSION_MAX) {
        WriteFile(s_file, p, n, &w, NULL);
        s_written += n;
        if (s_written >= SESSION_MAX) {
            static const char full[] = "(this log is full: from here on only problems.txt goes on)\n";
            WriteFile(s_file, full, sizeof full - 1, &w, NULL);
        }
    }
    if (s_tee) {
        fwrite(p, 1, n, stderr);
        fflush(stderr);
    }
}

/* A thread that died, or was stopped, may hold a lock: `patient` 0 goes on without it after a moment. */
static int take(CRITICAL_SECTION *cs, int patient)
{
    int i;
    if (patient) {
        EnterCriticalSection(cs);
        return 1;
    }
    for (i = 0; i < 50; i++) {
        if (TryEnterCriticalSection(cs))
            return 1;
        Sleep(5);
    }
    return 0;
}

static void flush(int patient)
{
    int a = take(&s_file_cs, patient), b = take(&s_cs, patient);
    unsigned n = s_qn, q = s_q;
    LONG lost = InterlockedExchange(&s_lost, 0);
    s_q ^= 1;
    s_qn = 0;
    if (b)
        LeaveCriticalSection(&s_cs);
    write_out(s_queue[q], n);
    if (lost) {
        char t[80];
        sprintf_s(t, sizeof t, "(%ld lines lost: too many at once)\n", lost);
        write_out(t, (unsigned)strlen(t));
    }
    if (a)
        LeaveCriticalSection(&s_file_cs);
}

void raw2_log_flush(void) { ready(); flush(0); }

static void queue(const char *p, unsigned n, int patient)
{
    int locked = take(&s_cs, patient);
    if (s_qn + n <= QUEUE) {
        memcpy(s_queue[s_q] + s_qn, p, n);
        s_qn += n;
    } else {
        InterlockedIncrement(&s_lost);
    }
    n = s_qn;
    if (locked)
        LeaveCriticalSection(&s_cs);
    if (n > QUEUE / 2)
        SetEvent(s_wake);
}

/* ── lines ─────────────────────────────────────────────────────────────── */

static int prefix(char *line, size_t n, const char *area)
{
    int k = _snprintf_s(line, n, _TRUNCATE, "[%8.3f f%lu] [%s] ", raw2_uptime(), raw2_frame_count(), area);
    return k < 0 ? 0 : k;
}

static void put_line(const char *area, const char *text)
{
    char line[2200];
    int n = prefix(line, sizeof line - 2, area), m = (int)strlen(text);
    while (m > 0 && (text[m - 1] == '\n' || text[m - 1] == '\r'))
        m--;
    if (n + m > (int)sizeof line - 2)
        m = (int)sizeof line - 2 - n;
    memcpy(line + n, text, (size_t)m);
    line[n + m] = '\n';
    queue(line, (unsigned)(n + m + 1), 1);
}

void raw2_log_line(const char *area, const char *text)
{
    ready();
    if (s_level > 0)
        put_line(area, text);
}

/* One message said over and over (by its format): the first THIN within 10 s
 * are written, the rest counted. Not at level 3. */
static int thinned(const void *key, const char *area)
{
    static struct { const void *key; double from; unsigned n; char area[12]; } k[64];
    unsigned h = (unsigned)(((uintptr_t)key >> 3) * 2654435761u) >> 26;
    double t;
    unsigned over = 0;
    int drop;
    char was[12];
    if (s_level >= 3)
        return 0;
    t = raw2_uptime();
    EnterCriticalSection(&s_cs);
    if (k[h].key != key || t - k[h].from > 10.0) {
        if (k[h].n > THIN) {
            over = k[h].n - THIN;
            memcpy(was, k[h].area, sizeof was);
        }
        k[h].key = key;
        k[h].from = t;
        k[h].n = 0;
        strncpy_s(k[h].area, sizeof k[h].area, area, _TRUNCATE);
    }
    drop = ++k[h].n > THIN;
    LeaveCriticalSection(&s_cs);
    if (over) {
        char m[96];
        sprintf_s(m, sizeof m, "(a line like the ones above came %u more times)", over);
        put_line(was, m);
    }
    return drop;
}

void raw2_logv(const char *area, const char *fmt, va_list ap)
{
    char text[2048];
    const void *key = fmt;
    ready();
    if (s_level < 1)
        return;
    if (!strcmp(fmt, "%s")) {            /* (one format for everything an area says: its first letters tell them apart) */
        _vsnprintf_s(text, sizeof text, _TRUNCATE, fmt, ap);
        key = (const void *)(uintptr_t)(((text[0] * 31 + text[1]) * 31 + text[2]) * 8);
        if (!thinned(key, area ? area : "?"))
            put_line(area ? area : "?", text);
        return;
    }
    if (thinned(key, area ? area : "?"))
        return;
    _vsnprintf_s(text, sizeof text, _TRUNCATE, fmt, ap);
    put_line(area ? area : "?", text);
}

void raw2_log(const char *area, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    raw2_logv(area, fmt, ap);
    va_end(ap);
}

/* A long text as it is (crash reports), on disk when this returns. */
void raw2_log_block(const char *text)
{
    size_t n = strlen(text);
    ready();
    flush(0);
    while (n) {
        unsigned k = n > QUEUE / 4 ? QUEUE / 4 : (unsigned)n;
        queue(text, k, 0);
        flush(0);
        text += k;
        n -= k;
    }
}

/* ── problems ──────────────────────────────────────────────────────────── */

#define SHAPES 96
static struct shape {
    char key[160];
    unsigned all, told;             /* times it happened; of those, how many the file says */
    double last_told, wait;         /* the next count after this many seconds: 10, then twice as long each time, 10 minutes at most */
    char last[400];
} s_shape[SHAPES];
static int s_shapes;
static CRITICAL_SECTION s_shape_cs;

/* What stays of a line when its numbers are taken out: equal faults, equal shapes. */
void raw2_log_shape(const char *s, char *out, size_t n)
{
    size_t o = 0;
    while (*s && o + 1 < n) {
        int hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
        if (hex || (*s >= '0' && *s <= '9')) {
            if (hex) s += 2;
            while ((*s >= '0' && *s <= '9') || *s == '.' || (hex && ((*s | 32) >= 'a' && (*s | 32) <= 'f'))) s++;
            out[o++] = '#';
        } else {
            out[o++] = *s++;
        }
    }
    out[o] = 0;
}

static void problems_append(const char *text)
{
    static int session_named;
    HANDLE h = CreateFileA(s_problems, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD w;
    if (h == INVALID_HANDLE_VALUE)
        return;
    if (!session_named) {
        char head[400];
        const char *name = strrchr(s_session, '\\');
        session_named = 1;
        sprintf_s(head, sizeof head, "\n==== %s, version %s, build %s ====\n", name ? name + 1 : s_session, raw2_version_text(),
                  raw2_build_id());
        WriteFile(h, head, (DWORD)strlen(head), &w, NULL);
    }
    WriteFile(h, text, (DWORD)strlen(text), &w, NULL);
    CloseHandle(h);
}

/* `key_text`: what makes it the same problem again (NULL: the text without its numbers). */
static void problem(const char *kind, const char *key_text, const char *text)
{
    char key[160], line[1800], where[256];
    struct shape *p = NULL;
    int i, n, locked, first;

    n = _snprintf_s(key, sizeof key, _TRUNCATE, "%s ", kind);
    raw2_log_shape(key_text ? key_text : text, key + n, sizeof key - (size_t)n);

    InterlockedIncrement(&s_problem_count);
    locked = take(&s_shape_cs, 0);
    for (i = 0; i < s_shapes && !p; i++)
        if (!strcmp(s_shape[i].key, key))
            p = &s_shape[i];
    first = p == NULL;
    if (!p && s_shapes < SHAPES) {
        p = &s_shape[s_shapes++];
        strcpy_s(p->key, sizeof p->key, key);
    }
    if (p) {
        p->all++;
        if (first) {
            p->told = 1;
            p->last_told = raw2_uptime();
            p->wait = 10.0;
        } else {
            strncpy_s(p->last, sizeof p->last, text, _TRUNCATE);
        }
    }
    if (locked)
        LeaveCriticalSection(&s_shape_cs);
    if (!first) {                   /* counted: tell_repeats writes how often; the log has the first 20 in full */
        if (p && p->all <= 20)
            put_line(kind, text);
        return;
    }

    raw2_trail_where_text(where, sizeof where);
    n = prefix(line, sizeof line, kind);
    _snprintf_s(line + n, sizeof line - (size_t)n - 1, _TRUNCATE, "PROBLEM: %s%s%s", text, where[0] ? "  | " : "", where);
    strcat_s(line, sizeof line, "\n");
    queue(line, (unsigned)strlen(line), 0);
    locked = take(&s_file_cs, 0);
    problems_append(line);
    if (locked)
        LeaveCriticalSection(&s_file_cs);
    SetEvent(s_wake);
}

void raw2_problem(const char *kind, const char *fmt, ...)
{
    char text[1200];
    size_t n;
    va_list ap;
    ready();
    va_start(ap, fmt);
    _vsnprintf_s(text, sizeof text, _TRUNCATE, fmt, ap);
    va_end(ap);
    for (n = strlen(text); n && (text[n - 1] == '\n' || text[n - 1] == '\r'); )
        text[--n] = 0;
    problem(kind, NULL, text);
}

/* The same, counted by a key of its own: calls to different addresses, different files are different faults. */
void raw2_problem_keyed(const char *kind, const char *key, const char *fmt, ...)
{
    char text[1200];
    va_list ap;
    ready();
    va_start(ap, fmt);
    _vsnprintf_s(text, sizeof text, _TRUNCATE, fmt, ap);
    va_end(ap);
    problem(kind, key, text);
}

/* What happened again, as one line each: every one whose time has come, or (every 0, the end) all. */
static void tell_repeats(int every)
{
    int i;
    for (i = 0; i < s_shapes; i++) {
        struct shape *p = &s_shape[i];
        char line[900];
        int n, locked;
        if (p->all == p->told || (every && raw2_uptime() - p->last_told < p->wait))
            continue;
        locked = take(&s_shape_cs, 0);
        n = prefix(line, sizeof line, "again");
        _snprintf_s(line + n, sizeof line - (size_t)n - 1, _TRUNCATE, "PROBLEM: %u more times (%u in all), the last: %.*s: %s",
                    p->all - p->told, p->all, (int)strcspn(p->key, " "), p->key, p->last);
        strcat_s(line, sizeof line, "\n");
        p->told = p->all;
        p->last_told = raw2_uptime();
        p->wait = p->wait < 300.0 ? p->wait * 2 : 600.0;
        if (locked)
            LeaveCriticalSection(&s_shape_cs);
        queue(line, (unsigned)strlen(line), 0);
        locked = take(&s_file_cs, 0);
        problems_append(line);
        if (locked)
            LeaveCriticalSection(&s_file_cs);
    }
}

/* ── the runtime's lines ───────────────────────────────────────────────── */

/* First match wins. level: from which [log] level on it is written;
 * problem: it is a problem, of that kind. A '*' in the text matches anything. */
static const struct rule { const char *text, *area; int level; const char *problem; } k_rules[] = {
    { "xbox_HeapAlloc: out of memory*",          "memory", 0, "memory" },
    { "*[CONTIG] arena exhausted*",              "memory", 0, "memory" },
    { "*handle table full*",                     "kernel", 0, "kernel" },
    { "*REFUSED*",                               "memory", 0, "memory" },
    { "*shadow table full*",                     "kernel", 0, "kernel" },
    { "*DPC queue full*",                        "kernel", 0, "kernel" },
    { "*KeBugCheck*",                            "kernel", 0, "crash" },
    { "*not found in dispatch*",                 "code",   0, "call" },
    { "*not in dispatch*",                       "code",   0, "call" },
    { "*WARNING: no bridge for ordinal*",        "kernel", 0, "kernel" },
    { "*RtlRaiseException*",                     "kernel", 0, "kernel" },
    { "*RtlRaiseStatus*",                        "kernel", 0, "kernel" },
    { "*unbridged function thunk*",              "kernel", 0, "kernel" },
    { "*CreateEventW failed*",                   "kernel", 0, "kernel" },
    { "*CreateMutexW failed*",                   "kernel", 0, "kernel" },
    { "*CreateSemaphoreW failed*",               "kernel", 0, "kernel" },
    { "*MemoryLayoutInit:*failed*",              "memory", 0, "memory" },
    { "*WARNING:*",                              "kernel", 1, NULL },
    { "*[HEAP] #*",                              "heap",   2, NULL },
    { "*[HEAP] free*",                           "heap",   2, NULL },
    { "*[HEAP]*",                                "heap",   1, NULL },
    { "*[KERNEL] #*",                            "kernel", 2, NULL },
    { "*returned 0x*",                           "kernel", 2, NULL },
    { "*[KERNEL] Nt*",                           "kernel", 2, NULL },
    { "*[KERNEL] Mm*",                           "kernel", 2, NULL },
    { "*[KERNEL] Ex*",                           "kernel", 2, NULL },
    { "*[KERNEL]*no-op*",                        "kernel", 2, NULL },
    { "*[KERNEL]*",                              "kernel", 1, NULL },
    { "*[CS]*",                                  "lock",   2, NULL },
    { "*[PATH]*",                                "file",   2, NULL },
    { "*[READ]*",                                "file",   2, NULL },
    { "*[FILE]*",                                "file",   2, NULL },
    { "*[EVENT]*",                               "kernel", 2, NULL },
    { "[INPUT] player*is gone*",                 "input",  0, "controller" },
    { "[INPUT] rumble*",                         "input",  2, NULL },
    { "[INPUT]*",                                "input",  1, NULL },
    { "*token=0x*",                              "kernel", 2, NULL },
    { "*GS 0*",                                  "kernel", 2, NULL },
    { "[GPU*fail*",                              "gfx",    0, "gfx" },
    { "*shader*fail*",                           "gfx",    0, "gfx" },
    { "*exture*fail*",                           "gfx",    0, "gfx" },
    { "*DEVICE_REMOVED*",                        "gfx",    0, "gfx" },
    { "*device removed*",                        "gfx",    0, "gfx" },
    { NULL }
};

static int match(const char *pat, const char *s)
{
    for (; *pat; pat++, s++) {
        if (*pat == '*') {
            while (pat[1] == '*') pat++;
            if (!pat[1]) return 1;
            for (; *s; s++)
                if (match(pat + 1, s)) return 1;
            return 0;
        }
        if (*pat != *s) return 0;
    }
    return !*s;
}

static void lower(char *out, size_t cap, const char *in, size_t n)
{
    size_t i;
    for (i = 0; i < n && i + 1 < cap && in[i] && in[i] != ' '; i++)
        out[i] = (char)(in[i] >= 'A' && in[i] <= 'Z' ? in[i] + 32 : in[i]);
    out[i] = 0;
}

static void on_runtime_line(int level, const char *sys, const char *line)
{
    const struct rule *r;
    char area[16];
    ready();
    while (*line == ' ')
        line++;
    if (sys) {
        /* Through xbox_log: 0 error, 1 warning, 2 information, 3.. tracing. A
         * file that is not there is told by the file sink (raw2_trail.c),
         * which knows what the game looks for in vain every time. */
        lower(area, sizeof area, sys, 16);
        if (strstr(line, "NtCreateFile FAILED") || strstr(line, "Unresolved kernel ordinal"))
            level = 3;
        if (level == 0) {
            raw2_problem(area, "%s", line);
            return;
        }
        if (level <= 2 ? s_level < 2 : s_level < 3)
            return;
        put_line(area, line);
        return;
    }
    for (r = k_rules; r->text; r++)
        if (match(r->text, line))
            break;
    if (r->text && r->problem) {
        raw2_problem(r->problem, "%s", line);
        return;
    }
    if (s_level < (r->text ? r->level : 1))
        return;
    /* the "[TAG]" of a line without a rule is its area */
    strcpy_s(area, sizeof area, r->text ? r->area : "xbox");
    if (line[0] == '[') {
        const char *e = strchr(line, ']');
        if (e && e - line < 14 && line[1] >= 'A' && line[1] <= 'Z') {
            if (!r->text)
                lower(area, sizeof area, line + 1, (size_t)(e - line) - 1);
            if (!s_tee)                             /* (test scripts look for the tags) */
                for (line = e + 1; *line == ' '; line++) ;
        }
    }
    if (thinned(r->text ? (const void *)r : (const void *)(uintptr_t)(((line[0] * 31 + line[1]) * 31 + line[2]) * 8), area))
        return;
    put_line(area, line);
}

/* ── the PC ────────────────────────────────────────────────────────────── */

static void reg_str(const char *key, const char *name, char *out, DWORD n)
{
    HKEY h;
    DWORD type = 0, size = n - 1;
    out[0] = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_READ | KEY_WOW64_64KEY, &h) != ERROR_SUCCESS)
        return;
    if (RegQueryValueExA(h, name, NULL, &type, (BYTE *)out, &size) != ERROR_SUCCESS || type != REG_SZ)
        out[0] = 0;
    else
        out[size < n ? size : n - 1] = 0;
    RegCloseKey(h);
}

void raw2_system_text(char *buf, size_t n)
{
    static const char *cv = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    char product[128], display[64], build[32], cpu[64] = "";
    int regs[4], i;
    MEMORYSTATUSEX ms;
    SYSTEM_INFO si;
    ULARGE_INTEGER disk_free = { 0 };
    DWORD_PTR proc_mask = 0, sys_mask = 0;
    size_t len;
    DWORD ubr = 0, sz = sizeof ubr;
    HKEY h;

    reg_str(cv, "ProductName", product, sizeof product);
    reg_str(cv, "DisplayVersion", display, sizeof display);
    reg_str(cv, "CurrentBuildNumber", build, sizeof build);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, cv, 0, KEY_READ | KEY_WOW64_64KEY, &h) == ERROR_SUCCESS) {
        RegQueryValueExA(h, "UBR", NULL, NULL, (BYTE *)&ubr, &sz);
        RegCloseKey(h);
    }
    /* Windows 11 still calls itself "Windows 10" in this key. */
    if (atoi(build) >= 22000 && !strncmp(product, "Windows 10", 10))
        product[9] = '1';

    __cpuid(regs, 0x80000000);
    if ((unsigned)regs[0] >= 0x80000004u)
        for (i = 0; i < 3; i++) {
            __cpuid(regs, 0x80000002 + i);
            memcpy(cpu + i * 16, regs, 16);
        }
    cpu[48] = 0;
    for (i = 0; cpu[i] == ' '; i++) ;
    GetSystemInfo(&si);
    GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask);
    ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    GetDiskFreeSpaceExA(s_dir, &disk_free, NULL, NULL);

    _snprintf_s(buf, n, _TRUNCATE,
                "Windows: %s %s (build %s.%lu)%s\n"
                "CPU: %s, %lu logical processors (this game may use mask %llX)\n"
                "RAM: %.1f GB, %.1f GB free (%lu %% in use); the game's drive has %.1f GB free\n",
                product[0] ? product : "Windows", display, build, (unsigned long)ubr,
                GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") ? ", under Wine" : "",
                cpu + i, (unsigned long)si.dwNumberOfProcessors, (unsigned long long)proc_mask,
                ms.ullTotalPhys / 1073741824.0, ms.ullAvailPhys / 1073741824.0, ms.dwMemoryLoad,
                disk_free.QuadPart / 1073741824.0);
    len = strlen(buf);
    raw2_gpu_text(buf + len, n - len);
}

static void log_header(void)
{
    char sys[2048], exe[MAX_PATH], line[512];
    SYSTEMTIME t;
    LPCH env, e;
    FILE *f;

    GetLocalTime(&t);
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    raw2_log("log", "WWE RAW 2 (Xbox, 2003) - Windows port %s, build %s", raw2_version_text(), raw2_build_id());
    raw2_log("log", "started %04u-%02u-%02u %02u:%02u:%02u, pid %lu%s, log level %d", t.wYear, t.wMonth, t.wDay, t.wHour,
             t.wMinute, t.wSecond, (unsigned long)GetCurrentProcessId(), s_test_run ? ", test run" : "", s_level);
    raw2_log("log", "exe: %s", exe);
    raw2_system_text(sys, sizeof sys);
    {
        char *p = sys, *nl;
        while (*p && (nl = strchr(p, '\n')) != NULL) {
            *nl = 0;
            raw2_log("log", "%s", p);
            p = nl + 1;
        }
    }
    env = GetEnvironmentStringsA();
    for (e = env; e && *e; e += strlen(e) + 1)
        if (!strncmp(e, "RAW2_", 5) || !strncmp(e, "RECOMP_", 7))
            raw2_log("log", "env %s", e);
    if (env)
        FreeEnvironmentStringsA(env);
    /* The settings as they are on disk now (later changes are trail events). */
    if (fopen_s(&f, raw2_settings_path(), "r") == 0 && f) {
        raw2_log("log", "settings: %s", raw2_settings_path());
        while (fgets(line, sizeof line, f)) {
            char *c;
            line[strcspn(line, "\r\n")] = 0;
            for (c = line; *c == ' '; c++) ;
            if (*c && *c != ';' && *c != '#' && s_level)
                put_line("log", line);
        }
        fclose(f);
    } else {
        raw2_log("log", "settings: none saved yet (defaults)");
    }
    if (s_prev_end[0])
        raw2_problem("ended", "%s", s_prev_end);
}

/* ── start and end ─────────────────────────────────────────────────────── */

static int by_name(const void *a, const void *b) { return strcmp((const char *)b, (const char *)a); }

/* Only the newest `keep` files of a kind stay. The names carry the date. */
void raw2_log_keep(const char *dir, const char *pattern, int keep)
{
    static char name[256][80];
    char p[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int n = 0, i;
    sprintf_s(p, MAX_PATH, "%s\\%s", dir, pattern);
    h = FindFirstFileA(p, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
        if (n < 256 && strlen(fd.cFileName) < 80)
            strcpy_s(name[n++], 80, fd.cFileName);
    while (FindNextFileA(h, &fd));
    FindClose(h);
    qsort(name, (size_t)n, 80, by_name);
    for (i = keep; i < n; i++) {
        sprintf_s(p, MAX_PATH, "%s\\%s", dir, name[i]);
        DeleteFileA(p);
    }
}

static void trim_problems(void)
{
    FILE *f;
    long n;
    char *b, *from;
    size_t got;
    if (fopen_s(&f, s_problems, "rb") || !f)
        return;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    b = n > (long)PROBLEMS_MAX ? (char *)malloc(PROBLEMS_MAX / 2 + 1) : NULL;
    if (!b) {
        fclose(f);
        return;
    }
    fseek(f, n - (long)(PROBLEMS_MAX / 2), SEEK_SET);
    got = fread(b, 1, PROBLEMS_MAX / 2, f);
    b[got] = 0;
    fclose(f);
    from = strstr(b, "\n====");
    if (!from) from = strchr(b, '\n');
    if (!from) from = b;
    if (!fopen_s(&f, s_problems, "wb") && f) {
        fwrite(from, 1, got - (size_t)(from - b), f);
        fclose(f);
    }
    free(b);
}

/* Logs\running.txt is there while the game runs. Found at a start, with that
 * process gone, it says that the run before was cut off. */
static void check_previous(void)
{
    FILE *f;
    char name[100] = "";
    unsigned long pid = 0;
    WIN32_FILE_ATTRIBUTE_DATA started;               /* (when the run before began: running.txt is written then) */
    int have_start = GetFileAttributesExA(s_running, GetFileExInfoStandard, &started);
    if (!fopen_s(&f, s_running, "r") && f) {
        HANDLE p;
        (void)fscanf_s(f, "%lu %99s", &pid, name, (unsigned)sizeof name);
        fclose(f);
        p = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : NULL;
        if (p) {
            char exe[MAX_PATH] = "", own[MAX_PATH];
            DWORD n = MAX_PATH, code = 0;
            GetModuleFileNameA(NULL, own, MAX_PATH);
            GetExitCodeProcess(p, &code);
            QueryFullProcessImageNameA(p, 0, exe, &n);
            CloseHandle(p);
            if (code == STILL_ACTIVE && !_stricmp(exe, own))
                return;                         /* a second game beside this one */
        }
        char says[500] = "";
        void raw2_windows_says(FILETIME since, char *out, int n);
        if (have_start) raw2_windows_says(started.ftLastWriteTime, says, sizeof says);   /* (raw2_log_windows.c) */
        if (says[0]) sprintf_s(s_prev_end, sizeof s_prev_end, "the run before (%s) was cut off. %s", name, says);
        else sprintf_s(s_prev_end, sizeof s_prev_end, "the run before (%s) was cut off: closed by force, or the PC went off", name);
    }
    if (!fopen_s(&f, s_running, "w") && f) {
        const char *s = strrchr(s_session, '\\');
        fprintf(f, "%lu %s\n", (unsigned long)GetCurrentProcessId(), s ? s + 1 : s_session);
        fclose(f);
        s_running_mine = 1;
    }
}

/* The program ends as it should, or by a crash that has its own report.
 * (Windows calls only: it can run after the C library has ended.) */
void raw2_log_ended(void)
{
    static volatile LONG done;
    if (!s_session[0])
        return;
    if (InterlockedExchange(&done, 1) == 0) {
        char line[80];
        tell_repeats(0);
        if (s_running_mine)
            DeleteFileA(s_running);
        sprintf_s(line, sizeof line, "the end; problems in this run: %ld", (long)s_problem_count);
        put_line("log", line);
    }
    flush(0);
}

static DWORD WINAPI writer(LPVOID arg)
{
    int i = 0;
    (void)arg;
    for (;;) {
        WaitForSingleObject(s_wake, 250);
        if (++i % 8 == 0)
            tell_repeats(1);
        flush(1);
    }
}

/* ExitProcess, from wherever it is called: the other threads are gone, the queue is not written yet. */
static void NTAPI on_tls(PVOID module, DWORD reason, PVOID reserved)
{
    (void)module; (void)reserved;
    if (reason == DLL_PROCESS_DETACH)
        raw2_log_ended();
}
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:raw2_log_tls")
#pragma section(".CRT$XLY", long, read)
__declspec(allocate(".CRT$XLY")) extern const PIMAGE_TLS_CALLBACK raw2_log_tls = on_tls;

static BOOL CALLBACK init_once(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    char *slash;
    const char *e;
    SYSTEMTIME t;
    HANDLE herr, h;
    int i;
    (void)once; (void)param; (void)ctx;

    InitializeCriticalSection(&s_cs);
    InitializeCriticalSection(&s_file_cs);
    InitializeCriticalSection(&s_shape_cs);
    QueryPerformanceFrequency(&s_freq);
    QueryPerformanceCounter(&s_t0);
    s_wake = CreateEventA(NULL, FALSE, FALSE, NULL);

    GetModuleFileNameA(NULL, s_exe_dir, MAX_PATH);
    slash = strrchr(s_exe_dir, '\\');
    if (slash)
        *slash = 0;
    sprintf_s(s_save_dir, MAX_PATH, "%s\\XboxData", s_exe_dir);
    e = getenv("RAW2_LOG_DIR");
    if (e && *e) {
        strcpy_s(s_dir, MAX_PATH, e);
    } else {
        /* (until 0.1.0 the logs lay beside the exe) */
        static const char *const old[] = { "raw2_log.txt", "raw2_log_previous.txt", "raw2_console.txt", "xbox_kernel.log" };
        sprintf_s(s_dir, MAX_PATH, "%s\\Logs", s_exe_dir);
        for (i = 0; i < 4; i++) {
            char a[MAX_PATH];
            sprintf_s(a, MAX_PATH, "%s\\%s", s_exe_dir, old[i]);
            DeleteFileA(a);
        }
    }
    CreateDirectoryA(s_dir, NULL);
    e = getenv("RAW2_NO_WINDOW");
    s_test_run = e && *e && *e != '0';
    if (s_test_run)
        s_level = 3;

    GetLocalTime(&t);
    for (i = 0; i < 10 && s_file == INVALID_HANDLE_VALUE; i++) {
        sprintf_s(s_session, MAX_PATH, i ? "%s\\session_%04u%02u%02u-%02u%02u%02u_%d.txt" : "%s\\session_%04u%02u%02u-%02u%02u%02u.txt",
                  s_dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, i);
        s_file = CreateFileA(s_session, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    }
    sprintf_s(s_problems, MAX_PATH, "%s\\" RAW2_PROBLEMS_FILE, s_dir);
    sprintf_s(s_running, MAX_PATH, "%s\\running.txt", s_dir);
    raw2_log_keep(s_dir, "session_*.txt", SESSIONS_KEPT);
    trim_problems();
    check_previous();

    /* stderr: a test run's is a file and gets a copy of every line. A
     * player's program has none: what still prints there (a library, the C
     * runtime) goes to the end of the session log. */
    herr = GetStdHandle(STD_ERROR_HANDLE);
    if (herr && herr != INVALID_HANDLE_VALUE && GetFileType(herr) != FILE_TYPE_UNKNOWN && _fileno(stderr) >= 0) {
        s_tee = s_test_run;
    } else {
        FILE *f;
        if (freopen_s(&f, s_session, "a", stderr) == 0)
            setvbuf(stderr, NULL, _IONBF, 0);
        if (freopen_s(&f, s_session, "a", stdout) == 0)
            setvbuf(stdout, NULL, _IONBF, 0);
    }
    g_xbox_print_sink = on_runtime_line;
    atexit(raw2_log_ended);
    h = CreateThread(NULL, 256 * 1024, writer, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
    return TRUE;
}

static void on_level_changed(const char *section, const char *key, void *user)
{
    (void)section; (void)key; (void)user;
    s_level = raw2_setting_int("log", "level", 1);
}

void raw2_log_init(void)
{
    static volatile LONG header;
    const char *e = getenv("RAW2_LOG_LEVEL");
    ready();
    if (InterlockedCompareExchange(&header, 1, 0) != 0)
        return;
    if (e && *e) {
        s_level = atoi(e);
    } else if (!s_test_run) {
        s_level = raw2_setting_int("log", "level", 1);
        raw2_setting_on_change("log", "level", on_level_changed, NULL);
    }
    log_header();
}

int raw2_restarts(void)
{
    const char *e = getenv("RAW2_RESTARTS");
    return e ? atoi(e) : 0;
}
