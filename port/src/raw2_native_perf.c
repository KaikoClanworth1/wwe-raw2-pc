/**
 * The performance overlay and what it shows (docs/graphics.md).
 *
 * [overlay] fps, frametime, cpu, gpu, memory, input: what is shown, 0 / 1 each;
 * corner 0 top left, 1 top right, 2 bottom left, 3 bottom right; size 1..3.
 * F3 goes round: off, frames per second, everything (not the pad, which the
 * Overlay page turns on). It writes the same settings.
 *
 * Drawn with the port's overlay text (raw2_native_overlay.c), so it is sharp
 * at any size and in screenshots. The text is made again four times a second.
 * With everything off nothing here runs but one test of a flag a frame.
 *
 * GPU time: the GPU's clock is asked at the first and after the last thing a
 * frame draws, and between them it may stand idle, waiting for the game to
 * ask for more: that span grows with the CPU's work. So the number shown is
 * the time the GPU was busy with this program, as Windows counts it (Task
 * Manager's number, for a frame); the span is the fallback.
 */
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "gpu.h"
#include "raw2.h"
#include "raw2_native.h"

/* ── GPU time ────────────────────────────────────────────────────────── */

#define RING 8
typedef struct { GpuQuery *span, *t0, *t1; int state; } GpuFrame;      /* state 1: recording, 2: waiting for the answer */
static GpuFrame s_gf[RING];
static int s_gf_at, s_gf_rec = -1;
static int s_gpu_want;                           /* someone looks at the GPU's time */
static float s_gpu_span_ms;                      /* from a frame's first to its last command */

static void gpu_frame_begin(void)
{
    GpuFrame *f = &s_gf[s_gf_at];
    if (f->state)                                /* still not answered: skip this frame */
        return;
    if (!f->span) {
        f->span = gpu_query_create(GPU_QUERY_DISJOINT);
        f->t0 = gpu_query_create(GPU_QUERY_TIMESTAMP);
        f->t1 = gpu_query_create(GPU_QUERY_TIMESTAMP);
        if (!f->span || !f->t0 || !f->t1)
            return;
    }
    gpu_query_begin(f->span);
    gpu_query_end(f->t0);
    f->state = 1;
    s_gf_rec = s_gf_at;
    s_gf_at = (s_gf_at + 1) % RING;
}

static void gpu_frame_end(void)
{
    int i;
    if (s_gf_rec >= 0) {
        GpuFrame *f = &s_gf[s_gf_rec];
        gpu_query_end(f->t1);
        gpu_query_end(f->span);
        f->state = 2;
        s_gf_rec = -1;
    }
    for (i = 0; i < RING; i++) {
        GpuFrame *f = &s_gf[i];
        uint64_t d[2], a[2], b[2];
        if (f->state != 2 || !gpu_query_get(f->span, d) || !gpu_query_get(f->t0, a) || !gpu_query_get(f->t1, b))
            continue;
        f->state = 0;
        if (!d[1] && d[0] && b[0] >= a[0])
            s_gpu_span_ms = (float)((double)(b[0] - a[0]) * 1000.0 / (double)d[0]);
    }
}

/* The time this process's work has run on the GPU's 3D engine, in 100 ns, as
 * Windows counts it (what Task Manager shows): D3DKMTQueryStatistics. 0 when
 * it will not say. */
typedef NTSTATUS(APIENTRY *KmtQuery)(const D3DKMT_QUERYSTATISTICS *);

static uint64_t gpu_busy_100ns(void)
{
    static KmtQuery ask;
    static LUID luid;
    static int ok = -1;
    static ULONG nodes;
    D3DKMT_QUERYSTATISTICS q;
    uint64_t sum = 0;
    ULONG n;
    if (ok < 0) {
        HMODULE m = GetModuleHandleA("gdi32.dll");
        ok = 0;
        ask = m ? (KmtQuery)GetProcAddress(m, "D3DKMTQueryStatistics") : NULL;
        if (ask && raw2_gpu_luid(&luid)) {
            memset(&q, 0, sizeof q);
            q.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
            q.AdapterLuid = luid;
            if (!ask(&q)) {
                nodes = q.QueryResult.AdapterInformation.NodeCount;
                ok = nodes > 0 && nodes <= 64;
            }
        }
    }
    if (!ok)
        return 0;
    for (n = 0; n < nodes; n++) {
        memset(&q, 0, sizeof q);
        q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
        q.AdapterLuid = luid;
        q.hProcess = GetCurrentProcess();
        q.QueryProcessNode.NodeId = n;
        if (!ask(&q))
            sum += (uint64_t)q.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
    }
    return sum;
}

/* The GPU's busy time a frame over the last stretch, ms; less than 0: not known. */
static float s_gpu_ms = -1.0f, s_gpu_load;
static void gpu_sample(double now)
{
    static uint64_t busy0;
    static unsigned long f0;
    static double t0;
    uint64_t busy = gpu_busy_100ns();
    unsigned long f = raw2_frame_count();
    if (busy && t0 > 0.0 && f > f0 && busy >= busy0 && now - t0 < 5.0) {
        s_gpu_ms = (float)((double)(busy - busy0) / 1e4 / (double)(f - f0));
        s_gpu_load = (float)((double)(busy - busy0) / 1e5 / (now - t0));
    } else if (!busy)
        s_gpu_ms = s_gpu_span_ms;
    busy0 = busy;
    f0 = f;
    t0 = now;
}

float raw2_perf_gpu_ms(void) { return s_gpu_ms; }

/* Asking Windows takes its time -- the first answers about memory and the GPU took 290 ms, a frozen picture at the
 * press of F3 -- so a thread asks, four times a second, while someone looks. */
static struct raw2_mem s_mem;
static volatile LONG s_ask, s_have;              /* s_ask: until when (ms) someone wants the numbers */

static DWORD WINAPI ask_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        if ((LONG)(GetTickCount() - (DWORD)s_ask) < 0) {
            struct raw2_mem m;
            gpu_sample(raw2_frame_seconds());
            raw2_mem_stats(&m);
            s_mem = m;
            InterlockedExchange(&s_have, 1);
        }
        Sleep(250);
    }
}

static void ask(void)
{
    static int started;
    InterlockedExchange(&s_ask, (LONG)(GetTickCount() + 1000));
    if (!started) {
        HANDLE h = CreateThread(NULL, 0, ask_thread, NULL, 0, NULL);
        started = 1;
        if (h) {
            SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL);
            CloseHandle(h);
        }
    }
}

/* ── what is shown ───────────────────────────────────────────────────── */

static struct { int any, fps, frametime, cpu, gpu, memory, input, corner, size; } s_ov;
static volatile LONG s_ov_dirty = 1;

static void on_overlay(const char *section, const char *key, void *user)
{
    (void)section; (void)key; (void)user;
    InterlockedExchange(&s_ov_dirty, 1);
}

static void overlay_read(void)
{
    static int told;
    if (!told++)
        raw2_setting_on_change("overlay", NULL, on_overlay, NULL);
    s_ov.fps = raw2_setting_int("overlay", "fps", 0) != 0;
    s_ov.frametime = raw2_setting_int("overlay", "frametime", 0) != 0;
    s_ov.cpu = raw2_setting_int("overlay", "cpu", 0) != 0;
    s_ov.gpu = raw2_setting_int("overlay", "gpu", 0) != 0;
    s_ov.memory = raw2_setting_int("overlay", "memory", 0) != 0;
    s_ov.input = raw2_setting_int("overlay", "input", 0) != 0;
    s_ov.corner = raw2_setting_int("overlay", "corner", 0) & 3;
    s_ov.size = raw2_setting_int("overlay", "size", 2);
    if (s_ov.size < 1) s_ov.size = 1;
    if (s_ov.size > 3) s_ov.size = 3;
    s_ov.any = s_ov.fps || s_ov.frametime || s_ov.cpu || s_ov.gpu || s_ov.memory || s_ov.input;
}

/* F3 (the window has the focus), or a test: off -> frames per second -> all -> off. */
void raw2_perf_cycle(void)
{
    int full = s_ov.frametime || s_ov.cpu || s_ov.gpu || s_ov.memory;
    int fps = !full, rest = !full && s_ov.fps;
    if (full && !s_ov.fps)                       /* (a choice of the player's own without the rate: off first) */
        fps = 0;
    raw2_setting_set_int("overlay", "fps", fps);
    raw2_setting_set_int("overlay", "frametime", rest);
    raw2_setting_set_int("overlay", "cpu", rest);
    raw2_setting_set_int("overlay", "gpu", rest);
    raw2_setting_set_int("overlay", "memory", rest);
    if (!fps)
        raw2_setting_set_int("overlay", "input", 0);
    raw2_settings_save_soon();
}

static void key_f3(void)
{
    static int was;
    int down = (GetAsyncKeyState(VK_F3) & 0x8000) != 0;
    if (down && !was) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid == GetCurrentProcessId())
            raw2_perf_cycle();
    }
    was = down;
}

#define W_LABEL 0xFF9AA3B8u
#define W_VALUE 0xFFF0F3F8u
#define W_GOOD  0xFF70E68Cu
#define W_WARN  0xFFFFCE54u
#define W_BAD   0xFFFF6A5Cu

#define ROWS 6
static struct { char label[12], value[64]; uint32_t colour; } s_row[ROWS];
static int s_rows;
static char s_big[16];
static uint32_t s_big_colour;
#define BARS 60
static float s_bar[BARS];                        /* frame times, ms: each bar the longest of two frames */

static void row(const char *label, uint32_t colour, const char *fmt, ...)
{
    va_list ap;
    if (s_rows >= ROWS)
        return;
    strcpy_s(s_row[s_rows].label, sizeof s_row[0].label, label);
    va_start(ap, fmt);
    vsnprintf(s_row[s_rows].value, sizeof s_row[0].value, fmt, ap);
    va_end(ap);
    s_row[s_rows++].colour = colour;
}

static uint32_t against(float v, float step) { return v <= step * 0.9f ? W_VALUE : v <= step * 1.05f ? W_WARN : W_BAD; }

static void sample(void)
{
    raw2_frame_times t;
    float step;
    raw2_frame_get_times(&t);
    step = t.step_ms;
    s_rows = 0;
    s_big[0] = 0;
    if (s_ov.fps) {
        float f = t.avg_ms > 0.0f ? 1000.0f / t.avg_ms : 0.0f;
        sprintf_s(s_big, sizeof s_big, "%d", (int)(f + 0.5f));
        s_big_colour = t.avg_ms <= step * 1.04f ? W_GOOD : t.avg_ms <= step * 1.5f ? W_WARN : W_BAD;
    }
    if (s_ov.frametime) {
        int i;
        row("Frame", t.max_ms <= step * 1.25f ? W_VALUE : W_WARN, "%.1f ms, longest %.1f", t.avg_ms, t.max_ms);
        for (i = 0; i < BARS; i++)
            s_bar[i] = t.ms[i * 2] > t.ms[i * 2 + 1] ? t.ms[i * 2] : t.ms[i * 2 + 1];
    }
    if (s_ov.cpu)
        row("CPU", against(t.cpu_ms, step), "%.1f ms a frame", t.cpu_ms);
    if (s_ov.gpu || s_ov.memory)
        ask();
    if (s_ov.gpu) {
        if (s_gpu_ms >= 0.0f && s_gpu_load > 0.0f)
            row("GPU", against(s_gpu_ms, step), "%.1f ms a frame, %d%%", s_gpu_ms, (int)(s_gpu_load + 0.5f));
        else if (s_gpu_ms >= 0.0f)
            row("GPU", against(s_gpu_ms, step), "%.1f ms a frame", s_gpu_ms);
        else
            row("GPU", W_VALUE, "-");
    }
    if (s_ov.memory) {
        struct raw2_mem m = s_mem;
        if (!s_have)
            row("Memory", W_VALUE, "-");
        else if (m.vram_used)
            row("Memory", W_VALUE, "%u MB, graphics %u MB", (unsigned)(m.proc_private_working_set >> 20), (unsigned)(m.vram_used >> 20));
        else
            row("Memory", W_VALUE, "%u MB", (unsigned)(m.proc_private_working_set >> 20));
    }
}

/* The first player's pad, as the game last read it: two sticks and the buttons held. */
static float draw_input(float x, float y, float k, int draw)
{
    static const struct { uint16_t b; const char *t; } btn[] = { { RAW2_BTN_UP, "Up" }, { RAW2_BTN_DOWN, "Down" }, { RAW2_BTN_LEFT, "Left" },
        { RAW2_BTN_RIGHT, "Right" }, { RAW2_BTN_START, "Start" }, { RAW2_BTN_BACK, "Back" }, { RAW2_BTN_LSTICK, "LS" }, { RAW2_BTN_RSTICK, "RS" } };
    static const char *const an[8] = { "A", "B", "X", "Y", "Black", "White", "LT", "RT" };
    raw2_pad p;
    char t[96] = "";
    int i, s;
    float box = 22.0f * k;
    if (!draw)
        return box + 4.0f * k;
    raw2_input_last(0, &p);
    for (s = 0; s < 2; s++) {
        float bx = x + s * (box + 4.0f * k), sx = (float)(s ? p.rx : p.lx) / 32768.0f, sy = (float)(s ? p.ry : p.ly) / 32768.0f, dot = 4.0f * k;
        raw2_overlay_rect(bx, y, box, box, 0x50FFFFFFu);
        raw2_overlay_rect(bx + (box - dot) * (0.5f + sx * 0.5f), y + (box - dot) * (0.5f - sy * 0.5f), dot, dot, 0xFFFFFFFFu);
    }
    for (i = 0; i < 8; i++)
        if (p.analog[i] > 30) { strcat_s(t, sizeof t, an[i]); strcat_s(t, sizeof t, "  "); }
    for (i = 0; i < 8; i++)
        if (p.buttons & btn[i].b) { strcat_s(t, sizeof t, btn[i].t); strcat_s(t, sizeof t, "  "); }
    raw2_overlay_text(x + 2.0f * (box + 4.0f * k) + 2.0f * k, y + 6.0f * k, 9.0f * k, W_VALUE, t);
    return box + 4.0f * k;
}

static void draw(void)
{
    static const float scale[3] = { 0.8f, 1.0f, 1.35f };
    float k = scale[s_ov.size - 1], pad = 6.0f * k, line = 13.0f * k, letter = 9.5f * k, big = 20.0f * k;
    float w = 0.0f, h = pad * 2.0f, x, y, left, lw = 0.0f, bars = 0.0f;
    uint32_t pw, ph;
    int i;
    raw2_native_frame_size(&pw, &ph);
    if (!ph)
        return;
    left = -((float)pw / (float)ph * 480.0f - 640.0f) * 0.5f;     /* the frame's left edge, in the overlay's units */
    for (i = 0; i < s_rows; i++) {
        float a = raw2_overlay_text_width(letter, s_row[i].label);
        if (a > lw) lw = a;
    }
    if (s_rows) lw += 6.0f * k;
    if (s_rows) w = lw + 118.0f * k;             /* (a fixed width: numbers change, the panel does not) */
    if (s_big[0]) {
        if (!s_rows && !s_ov.input)
            w = raw2_overlay_text_width(big, s_big) + 4.0f * k + raw2_overlay_text_width(letter, "FPS");
        h += big * 1.2f;
    }
    if (s_ov.frametime) { bars = 20.0f * k; h += bars + 4.0f * k; }
    if (s_ov.input) { h += draw_input(0, 0, k, 0); if (w < 150.0f * k) w = 150.0f * k; }
    h += s_rows * line;
    w += pad * 2.0f;
    x = (s_ov.corner & 1) ? 640.0f - left - w - 8.0f : left + 8.0f;
    y = (s_ov.corner & 2) ? 480.0f - h - 8.0f : 8.0f;
    raw2_overlay_rect(x, y, w, h, 0xB0101218u);
    x += pad;
    y += pad;
    w -= pad * 2.0f;
    if (s_big[0]) {
        float bw = raw2_overlay_text_width(big, s_big);
        raw2_overlay_text(x, y - 3.0f * k, big, s_big_colour, s_big);
        raw2_overlay_text(x + bw + 4.0f * k, y + 8.0f * k, letter, W_LABEL, "FPS");
        y += big * 1.2f;
    }
    if (s_ov.frametime) {
        /* the last two seconds; the line: the time a frame has */
        raw2_frame_times t;
        float top, bw = w / BARS, step;
        raw2_frame_get_times(&t);
        step = t.step_ms;
        top = step * 2.0f;
        raw2_overlay_rect(x, y, w, bars, 0x60000000u);
        for (i = 0; i < BARS; i++) {
            float v = s_bar[i], bh = (v > top ? top : v) / top * bars;
            if (v > 0.0f)
                raw2_overlay_rect(x + i * bw, y + bars - bh, bw * 0.75f, bh, v <= step * 1.25f ? 0xFF58B070u : v <= step * 1.8f ? W_WARN : W_BAD);
        }
        raw2_overlay_rect(x, y + bars * 0.5f, w, 0.5f * k, 0xA0FFFFFFu);
        y += bars + 4.0f * k;
    }
    for (i = 0; i < s_rows; i++, y += line) {
        raw2_overlay_text(x, y, letter, W_LABEL, s_row[i].label);
        raw2_overlay_text(x + lw, y, letter, s_row[i].colour, s_row[i].value);
    }
    if (s_ov.input)
        draw_input(x, y + 2.0f * k, k, 1);
}

/* ── once a frame ────────────────────────────────────────────────────── */

/* Before the frame's overlay is laid on: what is to be in it. */
void raw2_perf_frame(void)
{
    static double next;
    double now;
    if (InterlockedExchange(&s_ov_dirty, 0)) {
        overlay_read();
        next = 0.0;
    }
    if (!raw2_window_hidden())
        key_f3();
    if (!s_ov.any)
        return;
    now = raw2_frame_seconds();
    if (now >= next) {
        next = now + 0.25;
        sample();
    }
    draw();
}

/* Around a frame's drawing: `end` after its last command, before it is shown; else after the last one was shown. */
void raw2_perf_gpu(int end)
{
    static int env = -1;
    if (env < 0)
        env = getenv("RAW2_GPU_TIMES") != NULL;
    s_gpu_want = s_ov.gpu || env;
    if (env && end)
        ask();
    if (end) {
        if (s_gpu_want || s_gf_rec >= 0)
            gpu_frame_end();
        if (env) {                               /* (testing) a line every two seconds */
            static double next;
            double now = raw2_frame_seconds();
            if (now >= next) {
                next = now + 2.0;
                {
                    struct raw2_mem m = s_mem;
                    fprintf(stderr, "[GPUTIME] %.1f busy %.2f ms a frame, load %.0f%%, span %.2f ms; program %.0f MB, graphics memory %.0f MB\n",
                            now, s_gpu_ms, s_gpu_load, s_gpu_span_ms, m.proc_commit / 1048576.0, m.vram_used / 1048576.0);
                }
            }
        }
    } else if (s_gpu_want)
        gpu_frame_begin();
}
