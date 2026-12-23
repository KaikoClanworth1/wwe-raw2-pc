/* The Logs area's own API (docs/logs.md). What other areas need is in raw2.h. */
#ifndef RAW2_LOG_H
#define RAW2_LOG_H

#include <stdarg.h>
#include <stdio.h>
#include "raw2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── raw2_log.c ── */
void raw2_log_init(void);                 /* first thing in WinMain (raw2_log() also does it) */
void raw2_logv(const char *area, const char *fmt, va_list ap);
void raw2_log_line(const char *area, const char *text);      /* never thinned out */
void raw2_log_block(const char *text);    /* several lines as they are, on disk when it returns */
void raw2_log_flush(void);                /* what is queued goes to disk now (any thread, also a dying one) */
void raw2_log_ended(void);                /* before a TerminateProcess of our own: counts, flushes, "ended well" */
int  raw2_log_level(void);
void raw2_log_shape(const char *line, char *out, size_t n);          /* the line without its numbers */
void raw2_log_keep(const char *dir, const char *pattern, int keep);  /* only the newest files stay */
void raw2_problem_keyed(const char *kind, const char *key, const char *fmt, ...);
long raw2_problem_count(void);
unsigned long raw2_frame_count(void);      /* raw2_frame.c */
double raw2_uptime(void);                 /* seconds since the log began */
const char *raw2_exe_dir(void);           /* no trailing slash */
const char *raw2_log_dir(void);           /* <exe>\Logs, or RAW2_LOG_DIR */
const char *raw2_log_session(void);       /* path of this run's log */
const char *raw2_save_dir(void);          /* where the Xbox's save drives live (RAW2_SAVE_DIR or <exe>\XboxData) */
int raw2_restarts(void);
int raw2_is_test_run(void);               /* RAW2_NO_WINDOW: no windows, no sounds, no real input */
const char *raw2_version_text(void);      /* "0.1.0 (built ...)" */
const char *raw2_build_id(void);          /* names this very exe (its time stamp and size) */
void raw2_system_text(char *buf, size_t n);   /* Windows, CPU, RAM, GPUs: several lines */
#define RAW2_PROBLEMS_FILE "problems.txt"

/* ── raw2_trail.c: where in the game ── */
void raw2_trail_frame(double frame_ms, const double part_ms[6], double cpu_ms, double step_ms);  /* once a frame, game thread */
int  raw2_trail_tail(char *buf, size_t n, int lines);      /* the last events, oldest first */
void raw2_trail_where_text(char *buf, size_t n);           /* "match: Hell in a Cell, The Rock vs Undertaker, RAW, 03:12" */
void raw2_trail_state_text(char *buf, size_t n);           /* the same in several lines, with files, buttons, memory */
void raw2_trail_start(void);                               /* the file sink; RAW2_DUMP_AT */
double raw2_trail_file_age(void);                          /* seconds since the game last opened a file */

/* ── raw2_mem.c ── */
void raw2_mem_stats_now(struct raw2_mem *out);          /* sampled on the spot (reports, crashes) */
void raw2_mem_text(const struct raw2_mem *m, char *buf, size_t n);
void raw2_gpu_text(char *buf, size_t n);                /* every adapter: name, driver, memory */

/* ── raw2_report_stack.c: names and stacks ── */
typedef struct { char *p; size_t n, cap; } raw2_text;
void raw2_put(raw2_text *t, const char *fmt, ...);
void raw2_names_init(void);                                /* the table of the game's functions, from the exe itself */
void raw2_name_host(uint64_t addr, char *out, size_t n);   /* "sub_0009BE90+0x12" for translated code, else "exe+0x1234" */
int  raw2_name_guest(uint32_t va, char *out, size_t n);    /* 0 when it is not in a known function */
struct _CONTEXT;
int  raw2_walk(void *thread, const struct _CONTEXT *from, uint64_t *rip, int max);
void raw2_put_stack(raw2_text *t, void *thread, const struct _CONTEXT *from, int max);
void raw2_put_threads(raw2_text *t, unsigned long first_tid);   /* all threads: CPU time, wait, stack */
int  raw2_thread_in(unsigned long tid, uint32_t guest_fn);   /* 1: that function of the game is on the thread's stack now */
int  raw2_faults_ignored(void);                            /* this thread is reading what may be unreadable */
void raw2_faults_ignore(int on);

/* ── raw2_report_crash.c ── */
void raw2_crash_init(void);                                /* handlers, hang watch, test switches */
struct _EXCEPTION_POINTERS;
long raw2_crash_veh(struct _EXCEPTION_POINTERS *ep);       /* main.c's vectored handler */
void raw2_crash_fatal(const char *what);                   /* abort(), an invalid C library call: report and end */
void raw2_crash_test_now(void);                            /* RAW2_TEST_CRASH=1: from main, on the game thread */
int  raw2_crashed_main(const char *command_line);          /* "--crashed <file>": the message; 1: that was it, leave */

/* ── raw2_report.c ── */
void raw2_report_init(void);                               /* F8, RAW2_TEST_REPORT_AT, the input recording */
int  raw2_report_write_state(const char *path);            /* state.txt: everything known of this moment */

#ifdef __cplusplus
}
#endif
#endif /* RAW2_LOG_H */
