/* RAW2_PROFILE=<from>-<to> (testing): between those seconds the game's thread
 * is stopped about every millisecond and the function it was in is counted;
 * at the end the list goes to stderr, most time first. Nothing runs without it. */
#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#include "raw2.h"
double raw2_test_seconds(void);

#define PROFILE_MAX 60000
static HANDLE s_thread;
static double s_from, s_to;
static DWORD64 *s_at;
static unsigned s_n;

typedef struct { char name[96]; unsigned n; } Row;
static int by_count(const void *a, const void *b) { return (int)((const Row *)b)->n - (int)((const Row *)a)->n; }

static DWORD WINAPI profile_thread(LPVOID unused)
{
    HANDLE p = GetCurrentProcess();
    Row *rows;
    unsigned i, j, nr = 0;
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    while (raw2_test_seconds() < s_from)
        Sleep(50);
    while (raw2_test_seconds() < s_to && s_n < PROFILE_MAX) {
        CONTEXT c;
        c.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(s_thread) != (DWORD)-1) {
            if (GetThreadContext(s_thread, &c))
                s_at[s_n++] = c.Rip;
            ResumeThread(s_thread);
        }
        Sleep(1);
    }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(p, NULL, TRUE);
    rows = (Row *)calloc(8192, sizeof *rows);
    for (i = 0; i < s_n && rows; i++) {
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
        DWORD64 off;
        char name[96] = "?";
        memset(buf, 0, sizeof buf);
        si->SizeOfStruct = sizeof *si;
        si->MaxNameLen = 255;
        if (SymFromAddr(p, s_at[i], &off, si))
            strncpy_s(name, sizeof name, si->Name, _TRUNCATE);
        for (j = 0; j < nr && strcmp(rows[j].name, name); j++) ;
        if (j == nr) {
            if (nr == 8192) continue;
            strcpy_s(rows[nr++].name, sizeof rows[0].name, name);
        }
        rows[j].n++;
    }
    if (rows) {
        qsort(rows, nr, sizeof *rows, by_count);
        for (i = 0; i < nr && i < 70; i++)
            fprintf(stderr, "[PROFILE] %5.2f%% %s\n", 100.0 * rows[i].n / s_n, rows[i].name);
        fprintf(stderr, "[PROFILE] %u samples, %u functions\n", s_n, nr);
    }
    return 0;
}

void raw2_profile_start(void)          /* from the game's thread */
{
    const char *e = getenv("RAW2_PROFILE");
    if (!e || sscanf_s(e, "%lf-%lf", &s_from, &s_to) != 2)
        return;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    s_at = (DWORD64 *)calloc(PROFILE_MAX, sizeof *s_at);
    if (s_at)
        CreateThread(NULL, 0, profile_thread, NULL, 0, NULL);
}
