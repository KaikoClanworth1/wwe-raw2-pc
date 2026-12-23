/* raw2_console - the C
 * runtime's silent ways to end the process (Extras area).
 *
 * raw2_console_init() is the first thing WinMain does.
 *
 * 1. The C runtime ends the process with exit code 0xC0000409 and no message
 *    when a library function is handed something invalid, and when abort()
 *    is called. Neither passes through the crash handler (no exception is
 *    raised), so a run that ended that way left nothing behind. Both now
 *    write what happened and the call stack to the log first.
 *    (Where stdout and stderr go: raw2_log.c.)
 */
#include <windows.h>
#include <dbghelp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <io.h>

#include "raw2_log.h"

static void on_invalid_parameter(const wchar_t *expr, const wchar_t *func, const wchar_t *file,
                                 unsigned int line, uintptr_t reserved)
{
    (void)expr; (void)func; (void)file; (void)line; (void)reserved;   /* all NULL in a release build */
    raw2_crash_fatal("the C runtime was given an invalid argument");
}

static void on_abort(int sig)
{
    (void)sig;
    raw2_crash_fatal("abort() was called");
}

void raw2_console_init(void)
{
    _set_invalid_parameter_handler(on_invalid_parameter);
    signal(SIGABRT, on_abort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}
