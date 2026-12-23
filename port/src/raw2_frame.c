/**
 * The frame: shown, counted and paced at the game's D3DDevice_Swap.
 *
 * The Xbox paced the game by its display: Swap waited for the TV's vertical
 * blank. Here the frame limit is the player's ([display] fps_limit, 60 by
 * default; 0 none) and, with vsync on, the monitor's refresh. RAW2_UNCAPPED=1
 * turns the limiter off (benchmarks).
 *
 * Frame times are always measured ("frame statistics" below): once a minute,
 * and when the game ends, the log gets how the frames of that time were
 * spread and what the slow ones were spent on. RAW2_FRAME_LOG=<file> writes
 * every frame.
 */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "recomp_types.h"
#include "raw2.h"
#include "raw2_native.h"

void raw2_shot_frame(void);

static LARGE_INTEGER s_freq, s_t0;
static unsigned long s_frames;
static float s_fps;
static double s_frame_ms_avg, s_frame_ms_max;

static double now_s(void)
{
    LARGE_INTEGER q;
    if (!s_freq.QuadPart) {
        QueryPerformanceFrequency(&s_freq);
        QueryPerformanceCounter(&s_t0);
        timeBeginPeriod(1);
    }
    QueryPerformanceCounter(&q);
    return (double)(q.QuadPart - s_t0.QuadPart) / (double)s_freq.QuadPart;
}

double raw2_frame_seconds(void) { return now_s(); }

/* (testing) The clock of RAW2_SHOT_AT, _SHOT_EVERY, _SET_SCRIPT and _PROFILE: seconds since the start, or with
 * RAW2_TEST_FROM=<name> since the game first showed that screen ("in_the_ring", "main_menu": the pad script's "after"
 * names), below 0 before it. So a busy PC moves everything alike. */
static double s_test_from = -1.0;
void raw2_test_mark(const char *name)
{
    const char *e = s_test_from < 0.0 ? getenv("RAW2_TEST_FROM") : NULL;
    if (e && !_stricmp(e, name)) {
        s_test_from = now_s();
        raw2_log("gfx", "the test's clock starts at %.1f s (%s)", s_test_from, name);
    }
}

double raw2_test_seconds(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("RAW2_TEST_FROM") != NULL;
    return !on ? now_s() : s_test_from < 0.0 ? -1.0 : now_s() - s_test_from;
}
unsigned long raw2_frame_count(void) { return s_frames; }
float raw2_fps(void) { return s_fps; }

/* ── frame statistics ──────────────────────────────────────────────────
 * A frame is from one Swap to the next. Its time is split into what the port
 * can tell apart: textures and shaders made during it (the runtime counts
 * them), showing the frame (Present: with vsync, the wait for the monitor),
 * the limiter sleeping longer than it meant to, the port's own work at the
 * Swap (its text, a frame dump, the window's messages), and the rest: the
 * game's own code and its drawing. A frame is "slow" when it took more than
 * 1.25 steps of the frame limit; each slow frame is put down to its largest
 * part. */
enum { FS_GAME, FS_PRESENT, FS_TEX, FS_SHADER, FS_OVERSLEEP, FS_PORT, FS_PARTS };
static const char *const k_part[FS_PARTS] = { "game", "showing", "textures", "shaders", "limiter overslept", "port" };

#define FS_BINS 7
static const double k_bin[FS_BINS - 1] = { 1.1, 1.25, 1.5, 2.0, 3.0, 6.0 };   /* frame time over the step */
#define FS_WORST 5

typedef struct {
    unsigned n, bin[FS_BINS], slow_by[FS_PARTS];
    double sum_ms, max_ms, since;
    double cpu_sum_ms, cpu_max_ms;     /* the game thread's own working time in a frame (not waiting, not pushed aside) */
    unsigned cpu_over;                 /* frames in which that alone was more than a step */
    double proc_cpu0;                  /* the whole program's CPU seconds when this began */
    struct { double ms, at, part[FS_PARTS]; } worst[FS_WORST];
} FrameStats;

static FrameStats s_fs_minute, s_fs_all;
static double s_fs_step_ms = 1000.0 / 60.0;
static FILE *s_fs_file;
/* The frame log's lines, written by a thread of their own every two seconds: a busy disk held a write for up to 1.2 s, in
 * the middle of what was being measured. */
static CRITICAL_SECTION s_fs_cs;
static char *s_fs_buf[2];
static size_t s_fs_len;
static int s_fs_cur;
#define FS_BUF (1u << 20)

static void fs_flush(void)
{
    char *b;
    size_t n;
    EnterCriticalSection(&s_fs_cs);
    b = s_fs_buf[s_fs_cur];
    n = s_fs_len;
    s_fs_cur ^= 1;
    s_fs_len = 0;
    LeaveCriticalSection(&s_fs_cs);
    if (n && s_fs_file) {
        fwrite(b, 1, n, s_fs_file);
        fflush(s_fs_file);
    }
}

static DWORD WINAPI fs_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        Sleep(2000);
        fs_flush();
    }
}

static void fs_line(const char *fmt, ...)
{
    va_list ap;
    int n;
    EnterCriticalSection(&s_fs_cs);
    if (s_fs_len + 256 < FS_BUF) {
        va_start(ap, fmt);
        n = vsnprintf(s_fs_buf[s_fs_cur] + s_fs_len, 256, fmt, ap);
        va_end(ap);
        if (n > 0)
            s_fs_len += (size_t)(n < 255 ? n : 255);
    }
    LeaveCriticalSection(&s_fs_cs);
}
static double s_fs_pace_cpu_ms;                 /* what the limiter itself used of the processor */
static double s_fs_present_ms, s_fs_port_ms, s_fs_pace_ms, s_fs_oversleep_ms;   /* of the Swap being done */

extern double   g_nv2a_stat_tex_ms, g_gpu_stat_shader_ms;       /* the runtime's counts since the start */
extern unsigned g_nv2a_stat_tex_n, g_gpu_stat_shader_n;

/* CPU seconds the whole program has used. */
static double proc_cpu_s(void)
{
    FILETIME c, e, k, u;
    ULARGE_INTEGER a, b;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
        return 0.0;
    a.LowPart = k.dwLowDateTime; a.HighPart = k.dwHighDateTime;
    b.LowPart = u.dwLowDateTime; b.HighPart = u.dwHighDateTime;
    return (double)(a.QuadPart + b.QuadPart) / 1e7;
}

/* Milliseconds of work the calling thread has done (its cycle count over the
 * processor's speed): unlike the clock it does not grow while the thread
 * waits or another program has the CPU, so it says what a frame costs
 * whatever else the PC is doing. */
static double thread_cpu_ms(void)
{
    static double per_ms;
    ULONG64 c = 0;
    if (per_ms == 0.0) {
        DWORD mhz = 0, n = sizeof mhz;
        HKEY h;
        if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &h)) {
            RegQueryValueExA(h, "~MHz", NULL, NULL, (BYTE *)&mhz, &n);
            RegCloseKey(h);
        }
        per_ms = mhz ? (double)mhz * 1000.0 : 3.0e6;
    }
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return (double)c / per_ms;
}

static void fs_add(FrameStats *f, double ms, double cpu_ms, const double part[FS_PARTS], double at)
{
    double ratio = ms / s_fs_step_ms;
    int b = 0, i, k;
    while (b < FS_BINS - 1 && ratio > k_bin[b])
        b++;
    if (!f->n) {
        f->since = at;
        f->proc_cpu0 = proc_cpu_s();
    }
    f->cpu_sum_ms += cpu_ms;
    if (cpu_ms > f->cpu_max_ms)
        f->cpu_max_ms = cpu_ms;
    if (cpu_ms > s_fs_step_ms)
        f->cpu_over++;
    f->n++;
    f->bin[b]++;
    f->sum_ms += ms;
    if (ms > f->max_ms)
        f->max_ms = ms;
    if (b >= 2) {
        k = 0;
        for (i = 1; i < FS_PARTS; i++)
            if (part[i] > part[k])
                k = i;
        f->slow_by[k]++;
    }
    for (i = 0; i < FS_WORST; i++)
        if (ms > f->worst[i].ms) {
            memmove(&f->worst[i + 1], &f->worst[i], (size_t)(FS_WORST - 1 - i) * sizeof f->worst[0]);
            f->worst[i].ms = ms;
            f->worst[i].at = at;
            memcpy(f->worst[i].part, part, sizeof f->worst[i].part);
            break;
        }
}

/* The last 120 frames, for the performance overlay. */
static float s_ms[120], s_cpu[120];
static int s_ms_at;

void raw2_frame_get_times(raw2_frame_times *out)
{
    int i, n = 0, c = 0;
    memset(out, 0, sizeof *out);
    out->step_ms = (float)s_fs_step_ms;
    for (i = 0; i < 120; i++) {
        float v = s_ms[(s_ms_at + i) % 120];
        out->ms[i] = v;
        if (v > 0.0f && i >= 60) {               /* (the numbers: the last second) */
            out->avg_ms += v;
            n++;
        }
        if (v > out->max_ms)
            out->max_ms = v;
        if (s_cpu[i] > 0.0f) {
            out->cpu_ms += s_cpu[i];
            c++;
        }
    }
    if (n) out->avg_ms /= (float)n;
    if (c) out->cpu_ms /= (float)c;
}

static void fs_report(const FrameStats *f, const char *what, double now)
{
    unsigned slow = 0;
    int i;
    if (!f->n)
        return;
    for (i = 2; i < FS_BINS; i++)
        slow += f->bin[i];
    raw2_log("gfx", "frames, %s (%.0f s): %u, average %.2f ms, longest %.1f ms. Against the %.2f ms step: "
             "on time %u, to 1.25x %u, to 1.5x %u, to 2x %u, to 3x %u, to 6x %u, longer %u",
             what, now - f->since, f->n, f->sum_ms / f->n, f->max_ms, s_fs_step_ms,
             f->bin[0], f->bin[1], f->bin[2], f->bin[3], f->bin[4], f->bin[5], f->bin[6]);
    raw2_log("gfx", "  the game thread's own work: %.2f ms a frame, most %.1f ms, over a step in %u frames; the program used %.2f CPUs",
             f->cpu_sum_ms / f->n, f->cpu_max_ms, f->cpu_over,
             now > f->since ? (proc_cpu_s() - f->proc_cpu0) / (now - f->since) : 0.0);
    {
        extern void xbox_HeapStats(uint32_t *used_bytes, uint32_t *blocks, uint32_t *high_water);
        extern uint32_t xbox_ContiguousUsed(void);
        uint32_t used, blocks, high;
        xbox_HeapStats(&used, &blocks, &high);
        raw2_log("gfx", "  the game's memory: %.1f MB in %u blocks (up to %.1f MB), video memory %.1f MB", used / 1048576.0, blocks,
                 high / 1048576.0, xbox_ContiguousUsed() / 1048576.0);
    }
    if (!slow)
        return;
    raw2_log("gfx", "  %u slow (over 1.25x), by the largest part: %s %u, %s %u, %s %u, %s %u, %s %u, %s %u", slow,
             k_part[0], f->slow_by[0], k_part[1], f->slow_by[1], k_part[2], f->slow_by[2],
             k_part[3], f->slow_by[3], k_part[4], f->slow_by[4], k_part[5], f->slow_by[5]);
    for (i = 0; i < FS_WORST && f->worst[i].ms > s_fs_step_ms * 1.25; i++)
        raw2_log("gfx", "  %.1f ms at %.1f s: %s %.1f, %s %.1f, %s %.1f, %s %.1f, %s %.1f, %s %.1f",
                 f->worst[i].ms, f->worst[i].at,
                 k_part[0], f->worst[i].part[0], k_part[1], f->worst[i].part[1], k_part[2], f->worst[i].part[2],
                 k_part[3], f->worst[i].part[3], k_part[4], f->worst[i].part[4], k_part[5], f->worst[i].part[5]);
}

static void fs_quit(void)
{
    double t = now_s();
    fs_report(&s_fs_minute, "since the last report", t);
    fs_report(&s_fs_all, "the whole run", t);
    if (s_fs_file)
        fs_flush();
}

/* At a Swap's entry: the frame that ends here. */
static void fs_frame(double t)
{
    static double last, tex0, sh0, cpu0;
    double cpu = thread_cpu_ms(), work;
    static int started;
    static double every = 60.0;                  /* RAW2_FRAME_REPORT=<seconds>: how often the log gets the report */
    double part[FS_PARTS], ms;
    if (!started) {
        const char *e = getenv("RAW2_FRAME_LOG");
        started = 1;
        raw2_on_quit(fs_quit);
        if (getenv("RAW2_FRAME_REPORT") && atof(getenv("RAW2_FRAME_REPORT")) >= 1.0)
            every = atof(getenv("RAW2_FRAME_REPORT"));
        if (e && *e && !fopen_s(&s_fs_file, e, "w") && s_fs_file)
        {
            InitializeCriticalSection(&s_fs_cs);
            s_fs_buf[0] = (char *)malloc(FS_BUF);
            s_fs_buf[1] = (char *)malloc(FS_BUF);
            if (s_fs_buf[0] && s_fs_buf[1])
                CloseHandle(CreateThread(NULL, 0, fs_thread, NULL, 0, NULL));
            else {
                fclose(s_fs_file);
                s_fs_file = NULL;
            }
        }
        if (s_fs_file)
            fs_line("seconds,frame_ms,game,showing,textures,shaders,limiter_overslept,port,limiter_ms,thread_cpu_ms,gpu_ms\n");
    }
    if (last > 0.0) {
        ms = (t - last) * 1000.0;
        work = cpu - cpu0 - s_fs_pace_cpu_ms;    /* (the limiter's spinning is not work) */
        if (work < 0.0) work = 0.0;
        part[FS_PRESENT] = s_fs_present_ms;
        part[FS_TEX] = g_nv2a_stat_tex_ms - tex0;
        part[FS_SHADER] = g_gpu_stat_shader_ms - sh0;
        part[FS_OVERSLEEP] = s_fs_oversleep_ms;
        part[FS_PORT] = s_fs_port_ms;
        part[FS_GAME] = ms - s_fs_present_ms - s_fs_pace_ms - s_fs_port_ms - part[FS_TEX] - part[FS_SHADER];
        if (part[FS_GAME] < 0.0)
            part[FS_GAME] = 0.0;
        s_ms[s_ms_at] = (float)ms;
        s_cpu[s_ms_at] = (float)work;
        s_ms_at = (s_ms_at + 1) % 120;
        fs_add(&s_fs_minute, ms, work, part, t);
        fs_add(&s_fs_all, ms, work, part, t);
        {   /* Logs: where in the game, hitches */
            extern void raw2_trail_frame(double ms, const double part_ms[6], double cpu_ms, double step_ms);
            raw2_trail_frame(ms, part, work, s_fs_step_ms);
        }
        if (s_fs_file)
            fs_line("%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f\n", t, ms, part[FS_GAME], part[FS_PRESENT],
                    part[FS_TEX], part[FS_SHADER], part[FS_OVERSLEEP], part[FS_PORT], s_fs_pace_ms, work, raw2_perf_gpu_ms());
        if (t - s_fs_minute.since >= every) {
            fs_report(&s_fs_minute, "the last minute", t);
            memset(&s_fs_minute, 0, sizeof s_fs_minute);
        }
    }
    last = t;
    cpu0 = cpu;
    tex0 = g_nv2a_stat_tex_ms;
    sh0 = g_gpu_stat_shader_ms;
}

/* ── the display's own beat ──
 * The limiter keeps time by the clock and knows nothing of the display. On one of 120 Hz a frame is there for two
 * refreshes -- unless the moments frames are ready drift onto the moments the display refreshes: then a tenth of a
 * millisecond decides between one refresh and three, for seconds on end, and that is seen as judder. So where the
 * display's rate is a multiple of the game's 60 (60, 120, 180, 240 Hz; a television's 59.94 as well), every frame is
 * shown for exactly that many refreshes and the display keeps the time. The limiter then only stops a game whose
 * frames nobody waits for (a covered window). On any other rate (144 Hz: two or three in turn) it works as before.
 *
 * Should the display be slower than it said (the window was moved to another one), a frame would take too long and the
 * game run slow: after half a second of that the limiter takes over and the display is asked again; three times, then
 * the limiter keeps the time as long as that rate is said. */
void nv2a_gpu_set_vsync(int vsync);
void raw2_window_check(void);
static double s_td_hz;                           /* (the test display, below) */
static int s_sync_hz, s_sync_bad_hz, s_sync_trips;
static int s_sync_window, s_sync_n, s_sync_late, s_sync_now;
#define LOCK_SLACK 0.985

void raw2_frame_set_sync(int vsync, int hz)
{
    int n = (hz + 30) / 60;
    s_sync_window = vsync;
    s_sync_n = vsync == 1 && n >= 1 && n <= 4 && hz >= n * 59 && hz <= n * 60 + n / 2 + 1 ? n : 0;
    s_sync_late = 0;
    s_sync_now = -100;
    s_sync_hz = hz;
    if (hz != s_sync_bad_hz)
        s_sync_trips = 0;
    else if (s_sync_trips >= 3)
        s_sync_n = 0;
    if (s_sync_n)
        raw2_log("gfx", "frames are shown for %d refresh%s each (%d Hz)", s_sync_n, s_sync_n > 1 ? "es" : "", hz);
}

/* Before each frame is shown: 1 when the display keeps the time. */
static int sync_frame(int limit)
{
    int n = limit == 30 ? s_sync_n * 2 : s_sync_n, want;
    if (n > 4)
        n = 0;
    want = n ? n : s_sync_window;
    if (n) {
        double step = 1000.0 / limit;
        s_sync_late = s_fs_present_ms > step * 0.35 && s_ms[(s_ms_at + 119) % 120] > step * 1.25 ? s_sync_late + 1 : 0;
        if (s_sync_late > 30) {
            raw2_log("gfx", "the display is slower than it said: the frame limiter keeps the time");
            s_sync_bad_hz = s_sync_hz;
            s_sync_trips++;
            s_sync_n = 0;
            n = 0;
            want = 1;
            if (s_td_hz <= 0.0)
                raw2_window_check();
        }
    }
    if (want != s_sync_now) {
        s_sync_now = want;
        nv2a_gpu_set_vsync(want);
    }
    return n > 0;
}

/* (testing) RAW2_TEST_HZ=<real>/<said>[,<real>/<said>...]: a hidden window's frames never reach a display, so here is
 * one: it refreshes <real> times a second, says <said>, shows each frame for as many refreshes as asked, and has
 * room for one frame to wait behind it. 15 s each from the test's clock on (RAW2_TEST_FROM); the log gets how many refreshes the frames
 * stood for. */
static void wait_s(double s);
static void test_display(void)
{
    static const char *at = (const char *)-1;
    static double shown, until;
    static unsigned count[8];
    double t, T, when;
    int n, said = 0;
    if (at == (const char *)-1)
        at = getenv("RAW2_TEST_HZ");
    if (!at || raw2_test_seconds() < 0.0)
        return;
    if (raw2_test_seconds() >= until) {
        if (s_td_hz > 0.0)
            raw2_log("gfx", "test display %.2f Hz: frames stood for 1, 2, 3 ... refreshes: %u %u %u %u %u %u, longer %u", s_td_hz,
                     count[1], count[2], count[3], count[4], count[5], count[6], count[7]);
        memset(count, 0, sizeof count);
        shown = s_td_hz = 0.0;
        if (!*at || sscanf_s(at, "%lf/%d", &s_td_hz, &said) != 2) {
            at = NULL;
            return;
        }
        at = strchr(at, ',');
        at = at ? at + 1 : "";
        until = raw2_test_seconds() + 15.0;
        raw2_log("gfx", "test display: %.2f Hz, says %d", s_td_hz, said);
        raw2_frame_set_sync(1, said);
    }
    n = s_sync_now > 0 ? s_sync_now : 1;
    T = 1.0 / s_td_hz;
    while ((t = now_s()) < shown)                /* the frame before this one still waits: so do we */
        if (shown - t > 0.001) wait_s(shown - t - 0.0005);
    when = ceil(t / T) * T;
    if (when < shown + n * T - T * 0.01)
        when = shown + n * T;
    if (shown > 0.0) {
        int k = (int)((when - shown) / T + 0.5);
        count[k > 7 ? 7 : k]++;
    }
    shown = when;
}

/* ── pacing ────────────────────────────────────────────────────────────── */

/* Sleep for `s` seconds, closely. Sleep() works in steps of the system's
 * timer, 1 ms at best and only when Windows grants this program's request
 * for that (it does not for a window that is hidden or covered: Sleep then
 * runs up to 15 ms over, seen as "limiter overslept" in the frame
 * statistics). A high-resolution waitable timer does not depend on it;
 * Sleep is what is left on a Windows without one. */
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
static void wait_s(double s)
{
    static HANDLE timer;
    static int tried;
    LARGE_INTEGER due;
    if (!tried) {
        tried = 1;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        raw2_log("gfx", "frame limiter: %s", timer ? "high-resolution timer" : "Sleep (no high-resolution timer on this Windows)");
    }
    due.QuadPart = -(LONGLONG)(s * 1e7);
    if (timer && due.QuadPart < 0 && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) {
        WaitForSingleObject(timer, 100);
        return;
    }
    if (s >= 0.001)
        Sleep((DWORD)(s * 1000.0));
}

/* Hold the frame to the limit: sleep most of what is left, spin the rest. How
 * much is left for the spin follows how late the sleeps have been ending: a
 * tenth of a millisecond on a quiet PC, up to one on a busy one. (It was
 * always one: 6 % of a processor for nothing.) */

static void pace(void)
{
    static double margin = 0.0005;
    static double next;
    static int uncapped = -1;
    /* The game moves one fixed step a frame: its clock counts 60 of them to the second, or 30 in its
     * 30-frame mode, when the presentation interval is two and this multiplier (clDXG) is 2.0.
     * The limit is therefore the game's, not a setting: faster frames would be a faster game. */
    float mult = MEMF(0x0050B258u);
    int limit = mult >= 1.5f ? 30 : 60;
    double t = now_s(), step, meant;
    s_fs_pace_ms = s_fs_oversleep_ms = s_fs_pace_cpu_ms = 0.0;
    if (uncapped < 0)
        uncapped = getenv("RAW2_UNCAPPED") != NULL;
    if (sync_frame(limit)) {
        s_fs_step_ms = 1000.0 / limit;
        step = LOCK_SLACK / limit;
    } else
        step = 1.0 / (double)limit;
    if (uncapped || limit <= 0) {
        next = 0;
        s_fs_step_ms = 1000.0 / 60.0;
        return;
    }
    s_fs_step_ms = 1000.0 / limit;
    /* The next frame is due one step after the last one was shown. A frame
     * that is already late is shown at once, and the count goes on from
     * there: the frames after a slow one are a step long again. (They used to
     * be cut short until the lost time was made up -- a late frame, then
     * short ones: the game moves by the time each frame took, so that showed
     * as a judder.) */
    if (next == 0)
        next = t;
    next += step;
    if (t >= next) {
        next = t;
        return;
    }
    meant = next - t;
    s_fs_pace_cpu_ms = thread_cpu_ms();
    for (;;) {
        double left = next - now_s();
        if (left <= 0)
            break;
        if (left > margin + 0.0002) {
            double to = next - margin, late;
            wait_s(left - margin);
            late = now_s() - to;
            margin *= 0.99;
            if (late > margin * 0.8)
                margin = late * 1.25;
            margin = margin < 0.0001 ? 0.0001 : margin > 0.001 ? 0.001 : margin;
        } else
            YieldProcessor();
    }
    s_fs_pace_cpu_ms = thread_cpu_ms() - s_fs_pace_cpu_ms;
    s_fs_pace_ms = (now_s() - t) * 1000.0;
    s_fs_oversleep_ms = s_fs_pace_ms - meant * 1000.0;
    if (s_fs_oversleep_ms < 0.0)
        s_fs_oversleep_ms = 0.0;
}

static void stats(void)
{
    static double last, window_start, worst;
    static unsigned n;
    static int log = -1;
    double t = now_s(), dt = last > 0 ? t - last : 0;
    if (log < 0)
        log = getenv("RAW2_FPS_LOG") != NULL;
    last = t;
    if (dt > worst) worst = dt;
    n++;
    if (t - window_start >= 1.0) {
        s_fps = (float)(n / (t - window_start));
        s_frame_ms_avg = (t - window_start) * 1000.0 / n;
        s_frame_ms_max = worst * 1000.0;
        if (log)
            raw2_log("gfx", "t=%.0f fps %.1f avg %.2f ms worst %.2f ms", t, s_fps, s_frame_ms_avg, s_frame_ms_max);
        window_start = t;
        worst = 0;
        n = 0;
    }
}

/* DWORD D3DDevice_Swap(DWORD Flags) */
void D3DDevice_Swap_001A5B40(void)
{
    double t0 = now_s(), t1, t2, t3, tp, ta, tb;
    { extern volatile DWORD g_raw2_game_tid; g_raw2_game_tid = GetCurrentThreadId(); }
    fs_frame(t0);
    {   /* (testing) RAW2_TEXPACK_RELOAD_EVERY=<seconds>: the texture pack's folder read again while the
         * game runs, as Controls does when the device in use changes. */
        static double every = -1.0, next;
        if (every < 0.0) {
            const char *e = getenv("RAW2_TEXPACK_RELOAD_EVERY");
            every = e ? atof(e) : 0.0;
            next = t0 + every;
        }
        if (every > 0.0 && t0 >= next) {
            extern void nv2a_gpu_texture_pack_reload(void);
            next = t0 + every;
            nv2a_gpu_texture_pack_reload();
        }
    }
    ta = now_s();
    raw2_native_overlay();         /* Menu's and Logs' text and rectangles: part of the frame */
    tb = now_s();
    raw2_shot_frame();
    tp = now_s();
    /* The limiter waits before the frame is shown, not after: frames then
     * reach the screen a step apart however long each took to make. (Shown
     * as soon as it was made, a frame's place in time moved with the work in
     * it, and with vsync on a fast monitor that came out as frames held for
     * three, four or five refreshes in turn.) */
    pace();
    t1 = now_s();
    raw2_native_present();
    test_display();
    t2 = now_s();
    raw2_window_frame();
    t3 = now_s();
    s_fs_present_ms = (t2 - t1) * 1000.0;
    s_fs_port_ms = (tp - t0 + t3 - t2) * 1000.0;
    if (s_fs_port_ms > 25.0) {                   /* the port's own part is a fraction of a millisecond: what held it */
        static int told;
        if (told++ < 50)
            raw2_log("gfx", "the port's part of a frame took %.0f ms: counting %.0f, overlay %.0f, picture %.0f, window and pads %.0f",
                     s_fs_port_ms, (ta - t0) * 1000.0, (tb - ta) * 1000.0, (tp - tb) * 1000.0, (t3 - t2) * 1000.0);
    }
    stats();
    s_frames++;
    {   /* The library's own Swap is not run: it flips the Xbox's frame buffers and waits for its display to have
         * done so. What others read of it: the count of swaps (the return value) and that the GPU has caught up. */
        uint32_t dev = MEM32(D3D_PDEVICE);
        MEM32(dev + DEV_TIME) += 2;
        MEM32(MEM32(dev + DEV_GPU_TIME_PTR)) = MEM32(dev + DEV_TIME);
        { extern void raw2_vblank_swap(void); raw2_vblank_swap(); }
        g_eax = ++MEM32(dev + DEV_SWAPS);
        g_esp += 8;
    }
    {   /* the frame that starts now (RAW2_HITCH_LOG, raw2_boot.c); the one that ended, if it was long */
        extern volatile LONGLONG g_raw2_frame_start;
        extern volatile LONG g_raw2_frame_no;
        static int on = -1;
        static double limit, last;
        LARGE_INTEGER q;
        double t = now_s();
        if (on < 0) {
            const char *e = getenv("RAW2_HITCH_LOG");
            on = e != NULL;
            limit = e && atof(e) > 0.0 ? atof(e) : 30.0;
        }
        if (on && last > 0.0 && (t - last) * 1000.0 >= limit)
            fprintf(stderr, "[HITCH] frame %ld took %.1f ms (ended at %.2f s)\n", (long)g_raw2_frame_no, (t - last) * 1000.0, t);
        last = t;
        QueryPerformanceCounter(&q);
        g_raw2_frame_start = q.QuadPart;
        InterlockedIncrement(&g_raw2_frame_no);
    }
}
