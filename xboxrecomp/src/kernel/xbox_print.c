/* See xbox_print.h. */
#define XBOX_PRINT_NO_MACRO
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbox_print.h"
#undef fprintf
#undef fputc

xbox_print_sink g_xbox_print_sink;
xbox_file_sink g_xbox_file_sink;
volatile long long g_xbox_read_bytes, g_xbox_read_ticks;

/* A line is often printed in pieces: kept per thread until its newline. */
static __declspec(thread) char t_line[1024];
static __declspec(thread) unsigned t_n;

static void feed(const char *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (p[i] != '\n' && t_n < sizeof t_line - 1) {
            if (p[i] != '\r')
                t_line[t_n++] = p[i];
            continue;
        }
        t_line[t_n] = 0;
        if (t_n)
            g_xbox_print_sink(-1, NULL, t_line);
        t_n = 0;
        if (p[i] != '\n')
            t_line[t_n++] = p[i];
    }
}

int xbox_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    if (f != stderr || !g_xbox_print_sink) {
        n = vfprintf(f, fmt, ap);
    } else {
        char buf[2048];
        n = _vsnprintf_s(buf, sizeof buf, _TRUNCATE, fmt, ap);
        feed(buf, strlen(buf));
    }
    va_end(ap);
    return n;
}

int xbox_fputc(int c, FILE *f)
{
    if (f == stderr && g_xbox_print_sink) {
        char b = (char)c;
        feed(&b, 1);
        return c;
    }
    return fputc(c, f);
}

/* ── waits ── */

xbox_wait_slot g_xbox_waits[XBOX_WAIT_SLOTS];
static __declspec(thread) xbox_wait_slot *t_slot;

void xbox_wait_begin(int kind, uint32_t id, uint32_t ms)
{
    xbox_wait_slot *s = t_slot;
    LARGE_INTEGER q;
    if (!s) {
        unsigned long me = GetCurrentThreadId();
        int i;
        for (i = 0; i < XBOX_WAIT_SLOTS - 1; i++)
            if (g_xbox_waits[i].tid == me
                    || InterlockedCompareExchange((volatile LONG *)&g_xbox_waits[i].tid, (LONG)me, 0) == 0)
                break;
        s = t_slot = &g_xbox_waits[i];          /* (the last slot is shared by what does not fit) */
    }
    QueryPerformanceCounter(&q);
    s->id = id;
    s->ms = ms;
    s->since = q.QuadPart;
    s->kind = kind;
}

void xbox_wait_end(void)
{
    if (t_slot)
        t_slot->kind = XBOX_WAIT_NONE;
}
