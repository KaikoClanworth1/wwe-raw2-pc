/* Where the runtime's messages go.
 *
 * Every C file of the runtime is compiled with this header in front (see the
 * CMakeLists.txt files: /FI), so each `fprintf(stderr, ...)` in it comes to
 * xbox_fprintf. With no sink set it prints to stderr as before; a port that
 * has a log of its own gets whole lines, put together per thread, instead.
 *
 * Also here: what a thread is waiting for, and the files a title opens --
 * for that port's hang reports and crash reports.
 */
#ifndef XBOX_PRINT_H
#define XBOX_PRINT_H
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* level: XBOX_LOG_* for what came through xbox_log, -1 for a printed line.
 * `sys` is xbox_log's subsystem ("FILE") or NULL. `line` has no newline. */
typedef void (*xbox_print_sink)(int level, const char *sys, const char *line);
extern xbox_print_sink g_xbox_print_sink;

int xbox_fprintf(FILE *f, const char *fmt, ...);
int xbox_fputc(int c, FILE *f);

/* A title's file open has ended: host path, Windows error (0: opened), how long it took. */
typedef void (*xbox_file_sink)(const wchar_t *path, uint32_t error, double ms);
extern xbox_file_sink g_xbox_file_sink;
extern volatile long long g_xbox_read_bytes;       /* read by the title so far, and the time that took */
extern volatile long long g_xbox_read_ticks;       /* (QueryPerformanceCounter ticks) */

/* What each thread waits for. begin() before something that can block, end() after it. */
enum { XBOX_WAIT_NONE, XBOX_WAIT_LOCK, XBOX_WAIT_OBJECT, XBOX_WAIT_READ, XBOX_WAIT_WRITE, XBOX_WAIT_OPEN };
typedef struct {
    volatile unsigned long tid;
    volatile int kind;
    volatile uint32_t id;           /* guest address of the lock, or the title's handle */
    volatile uint32_t ms;           /* asked time-out, 0xFFFFFFFF none */
    volatile long long since;       /* QueryPerformanceCounter */
} xbox_wait_slot;
#define XBOX_WAIT_SLOTS 64
extern xbox_wait_slot g_xbox_waits[XBOX_WAIT_SLOTS];
void xbox_wait_begin(int kind, uint32_t id, uint32_t ms);
void xbox_wait_end(void);

#ifdef __cplusplus
}
#endif

#if !defined(XBOX_PRINT_NO_MACRO) && !defined(__cplusplus)
#define fprintf xbox_fprintf
#undef fputc
#define fputc xbox_fputc
#endif
#endif
