/**
 * Controls: the pad the game sees. docs/controls.md is the manual.
 *
 * raw2_input_poll(port, &pad) is the only way a pad state reaches the game. In order, it
 *   1. plays a recording, if one is playing (nothing else is looked at), else
 *   2. takes what the player's controller, keyboard and mouse do (raw2_input_dev.c, raw2_input_bind.c): only while
 *      the game's window has focus, and never a real device in a test run (RAW2_NO_WINDOW=1),
 *   3. lays the test script (RAW2_PAD_SCRIPT) on top,
 *   4. writes the result to the recording, if one is being made.
 */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

#include "raw2.h"
#include "raw2_input_priv.h"

/* ── lock, clock, focus ──────────────────────────────────────────────────── */

static CRITICAL_SECTION s_cs;
static INIT_ONCE s_once = INIT_ONCE_STATIC_INIT;
static void at_exit(void);

static BOOL CALLBACK init_once(PINIT_ONCE o, PVOID p, PVOID *c)
{
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_cs);
    raw2_on_quit(at_exit);
    return TRUE;
}
#define LOCK()   do { InitOnceExecuteOnce(&s_once, init_once, NULL, NULL); EnterCriticalSection(&s_cs); } while (0)
#define UNLOCK() LeaveCriticalSection(&s_cs)
void in_lock(void) { LOCK(); }
void in_unlock(void) { UNLOCK(); }

double in_now(void)
{
    static LARGE_INTEGER f, t0;
    LARGE_INTEGER t;
    if (!f.QuadPart) {
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
    }
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}

static int env_on(const char *name)
{
    const char *e = getenv(name);
    return e && *e && *e != '0';
}

int in_test_run(void)
{
    static int t = -1;
    if (t < 0)
        t = env_on("RAW2_NO_WINDOW");
    return t;
}

/* The player's devices count only while the game's window is the one the
 * player is using. A test run has no window to use: never. */
int in_focused(void)
{
    DWORD pid = 0;
    HWND fg;
    if (in_test_run())
        return 0;
    fg = GetForegroundWindow();
    if (!fg)
        return 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

/* ── frames ──────────────────────────────────────────────────────────────── */

static uint32_t s_frame;
static int s_frame_external;        /* Graphics calls raw2_input_frame() */
static int s_read1;                 /* this run of the game has read a pad ... */
static double s_read1_ms;           /* ... and when the first read was. The game starts its
                                     * pad timer when it is ready to run (after a level's
                                     * load), so this is the same moment in every run. */

static void frame_count(void)
{
    s_frame++;
}

void raw2_input_frame(void)
{
    LOCK();
    s_frame_external = 1;
    frame_count();
    UNLOCK();
}

/* ── the test script ─────────────────────────────────────────────────────── */

#define SC_MAX_EV  512
#define SC_MAX_SEG 16
typedef struct {
    int seg, port, frames;          /* frames: at/dur/every count frames, not ms */
    double at, dur, every;
    raw2_pad pad;
    int has_ls, has_rs;
    int key[4], nkey;               /* "K:<key name>": keyboard keys held, through the bindings */
    int dev;                        /* "d1".."d8": on that made-up controller, through the bindings; 0 the port's pad */
    int plug, kind;                 /* 1 "plug=<xbox|ps|switch|stick>", 2 "unplug" */
    int seen;                       /* a pad read has fallen inside its time */
    double late;                    /* it began this much late (the game was not reading the pad) */
} sc_event;
typedef struct { char mark[24]; int fired; double t0; uint32_t f0; } sc_segment;

static sc_event   s_ev[SC_MAX_EV];
static sc_segment s_seg[SC_MAX_SEG];
static int s_nev, s_nseg;
static uint32_t s_script_ports;     /* ports the script gives a pad */
static int s_script_devs;           /* it has made-up controllers */
static int s_script_env_done;

/* "1.5" "1.5s" seconds, "f90" frames, a leading "+" = after the previous line */
static int parse_time(const char *t, double *val, int *frames, int *relative)
{
    char *end;
    *relative = 0; *frames = 0;
    if (*t == '+') { *relative = 1; t++; }
    if (*t == 'f' || *t == 'F') { *frames = 1; t++; }
    if (!isdigit((unsigned char)*t) && *t != '.')
        return 0;
    *val = strtod(t, &end);
    if (*end == 's' || *end == 'S')
        end++;
    if (*end)
        return 0;
    if (!*frames)
        *val *= 1000.0;
    return 1;
}

static int16_t unit16(double f)
{
    f *= 32767.0;
    return (int16_t)(f > 32767.0 ? 32767.0 : f < -32767.0 ? -32767.0 : f);
}

static int script_token(sc_event *e, char *tok)
{
    static const struct { const char *n; int kind, v; } names[] = {
        { "UP", 0, RAW2_BTN_UP }, { "DOWN", 0, RAW2_BTN_DOWN }, { "LEFT", 0, RAW2_BTN_LEFT }, { "RIGHT", 0, RAW2_BTN_RIGHT },
        { "START", 0, RAW2_BTN_START }, { "BACK", 0, RAW2_BTN_BACK }, { "L3", 0, RAW2_BTN_LSTICK }, { "R3", 0, RAW2_BTN_RSTICK },
        { "A", 1, RAW2_AN_A }, { "B", 1, RAW2_AN_B }, { "X", 1, RAW2_AN_X }, { "Y", 1, RAW2_AN_Y },
        { "BLACK", 1, RAW2_AN_BLACK }, { "WHITE", 1, RAW2_AN_WHITE }, { "LT", 1, RAW2_AN_LT }, { "RT", 1, RAW2_AN_RT },
        { "LSU", 2, 0 }, { "LSD", 2, 1 }, { "LSL", 2, 2 }, { "LSR", 2, 3 },
        { "RSU", 3, 0 }, { "RSD", 3, 1 }, { "RSL", 3, 2 }, { "RSR", 3, 3 },
    };
    char *eq = strchr(tok, '=');
    int i;
    if (eq)
        *eq++ = 0;
    if (!_stricmp(tok, "NONE"))
        return 1;
    if ((tok[0] == 'K' || tok[0] == 'k') && tok[1] == ':') {
        int code = in_key_code(tok + 2);
        if (!code || e->nkey >= 4)
            return 0;
        e->key[e->nkey++] = code;
        return 1;
    }
    if (!_stricmp(tok, "plug") || !_stricmp(tok, "unplug")) {
        e->plug = tok[0] == 'u' || tok[0] == 'U' ? 2 : 1;
        e->kind = !eq ? 0 : !_stricmp(eq, "ps") ? 1 : !_stricmp(eq, "switch") ? 2 : !_stricmp(eq, "stick") ? 3 : 0;
        return 1;
    }
    if (!_stricmp(tok, "LS") || !_stricmp(tok, "RS")) {
        double x, y;
        char *comma = eq ? strchr(eq, ',') : NULL;
        if (!comma)
            return 0;
        x = atof(eq); y = atof(comma + 1);
        if (tok[0] == 'L' || tok[0] == 'l') { e->pad.lx = unit16(x); e->pad.ly = unit16(y); e->has_ls = 1; }
        else                                { e->pad.rx = unit16(x); e->pad.ry = unit16(y); e->has_rs = 1; }
        return 1;
    }
    for (i = 0; i < (int)(sizeof names / sizeof names[0]); i++) {
        if (_stricmp(tok, names[i].n))
            continue;
        switch (names[i].kind) {
        case 0: e->pad.buttons |= (uint16_t)names[i].v; break;
        case 1: { int a = eq ? atoi(eq) : 255; e->pad.analog[names[i].v] = (uint8_t)(a < 0 ? 0 : a > 255 ? 255 : a); break; }
        case 2: e->has_ls = 1;
                if (names[i].v == 0) e->pad.ly = 32767; else if (names[i].v == 1) e->pad.ly = -32767;
                else if (names[i].v == 2) e->pad.lx = -32767; else e->pad.lx = 32767;
                break;
        default: e->has_rs = 1;
                if (names[i].v == 0) e->pad.ry = 32767; else if (names[i].v == 1) e->pad.ry = -32767;
                else if (names[i].v == 2) e->pad.rx = -32767; else e->pad.rx = 32767;
                break;
        }
        return 1;
    }
    return 0;
}

static int script_load_locked(const char *text)
{
    char *buf = _strdup(text ? text : ""), *line, *ctx = NULL;
    int port = 0, lineno = 0, prev_frames = 0;
    double hold_ms = 150.0, prev_at = 0.0;

    s_nev = 0;
    s_nseg = 1;
    s_script_ports = 0;
    memset(s_seg, 0, sizeof s_seg);
    for (line = strtok_s(buf, "\n;", &ctx); line; line = strtok_s(NULL, "\n;", &ctx)) {
        char *tok, *tctx = NULL, *hash = strchr(line, '#');
        sc_event e;
        double val;
        int frames, rel, bad = 0;
        lineno++;
        if (hash)
            *hash = 0;
        tok = strtok_s(line, " \t\r", &tctx);
        if (!tok)
            continue;
        if (!_stricmp(tok, "after")) {
            tok = strtok_s(NULL, " \t\r", &tctx);
            if (tok && s_nseg < SC_MAX_SEG) {
                strncpy_s(s_seg[s_nseg].mark, sizeof s_seg[s_nseg].mark, tok, _TRUNCATE);
                s_nseg++;
                prev_at = 0.0;
            } else IN_LOG("script line %d: after <name>", lineno);
            continue;
        }
        if (!_stricmp(tok, "port")) {
            tok = strtok_s(NULL, " \t\r", &tctx);
            port = tok ? atoi(tok) - 1 : 0;
            if (port < 0 || port >= RAW2_PORTS) { IN_LOG("script line %d: port 1-4", lineno); port = 0; }
            continue;
        }
        if (!_stricmp(tok, "hold")) {
            tok = strtok_s(NULL, " \t\r", &tctx);
            if (tok && parse_time(tok, &val, &frames, &rel) && !frames) hold_ms = val;
            else IN_LOG("script line %d: hold <seconds>", lineno);
            continue;
        }
        if (!parse_time(tok, &val, &frames, &rel)) {
            IN_LOG("script line %d: \"%s\" is not a time", lineno, tok);
            continue;
        }
        memset(&e, 0, sizeof e);
        e.seg = s_nseg - 1;
        e.port = port;
        e.frames = frames;
        e.at = rel ? (frames == prev_frames ? prev_at + val : val) : val;
        e.dur = frames ? 9.0 : hold_ms;
        while ((tok = strtok_s(NULL, " \t\r", &tctx)) != NULL) {
            if (!_stricmp(tok, "for") || !_stricmp(tok, "every")) {
                int is_for = !_stricmp(tok, "for"), f2, r2;
                tok = strtok_s(NULL, " \t\r", &tctx);
                if (!tok || !parse_time(tok, &val, &f2, &r2) || f2 != frames) { bad = 1; break; }
                if (is_for) e.dur = val; else e.every = val;
            } else if ((tok[0] == 'p' || tok[0] == 'P') && tok[1] >= '1' && tok[1] <= '4' && !tok[2]) {
                e.port = tok[1] - '1';
            } else if ((tok[0] == 'd' || tok[0] == 'D') && tok[1] >= '1' && tok[1] <= '8' && !tok[2]) {
                e.dev = tok[1] - '0';
                s_script_devs = 1;
            } else if (!script_token(&e, tok)) {
                bad = 1;
                break;
            }
        }
        if (bad) {
            IN_LOG("script line %d: cannot read \"%s\"", lineno, tok ? tok : "(end of line)");
            continue;
        }
        prev_at = e.at;
        prev_frames = frames;
        if (s_nev < SC_MAX_EV) {
            s_ev[s_nev++] = e;
            if (!e.nkey && !e.dev)
                s_script_ports |= 1u << e.port;
        }
    }
    free(buf);
    if (s_nev)
        IN_LOG("pad script: %d events in %d part(s)", s_nev, s_nseg);
    return s_nev;
}

int raw2_input_script_load_text(const char *text)
{
    int n;
    LOCK();
    s_script_env_done = 1;
    n = script_load_locked(text);
    UNLOCK();
    return n;
}

int raw2_input_script_load_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long size;
    int n;
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char *)calloc(1, (size_t)size + 1);
    fread(buf, 1, (size_t)size, f);
    fclose(f);
    n = raw2_input_script_load_text(buf);
    free(buf);
    return n;
}

/* RAW2_PAD_SCRIPT: a file, or the script itself with ';' between lines.
 * Called with the lock held. */
static const char *run_env(const char *name);

static void script_env_load_locked(void)
{
    const char *e;
    FILE *f;
    if (s_script_env_done)
        return;
    s_script_env_done = 1;
    e = run_env("RAW2_PAD_SCRIPT");             /* run n of the game: RAW2_PAD_SCRIPT_<n> */
    if (!e || !*e)
        return;
    f = fopen(e, "rb");
    if (f) {
        long size;
        char *buf;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        buf = (char *)calloc(1, (size_t)size + 1);
        fread(buf, 1, (size_t)size, f);
        fclose(f);
        script_load_locked(buf);
        free(buf);
    } else {
        script_load_locked(e);
    }
}

static int script_current(void)
{
    int i, cur = 0;
    for (i = 1; i < s_nseg; i++)
        if (s_seg[i].fired)
            cur = i;
    return cur;
}

/* Parts run in the order they are written: a mark only starts the part that
 * comes next, so the same name can be waited for more than once. */
void raw2_input_script_mark(const char *name)
{
    extern void raw2_test_mark(const char *name);    /* (raw2_frame.c: RAW2_TEST_FROM) */
    int i;
    raw2_test_mark(name);
    LOCK();
    script_env_load_locked();                   /* a mark can come before the first pad read */
    i = script_current() + 1;
    if (i < s_nseg && !_stricmp(s_seg[i].mark, name)) {
        s_seg[i].fired = 1;
        s_seg[i].t0 = in_now();
        s_seg[i].f0 = s_frame;
        IN_LOG("pad script: \"%s\" reached", name);
    }
    UNLOCK();
}

int raw2_input_script_done(void)
{
    int i, cur, done = 1;
    LOCK();
    cur = script_current();
    if (s_nev && (cur != s_nseg - 1 || !s_seg[cur].fired))
        done = 0;
    for (i = 0; done && i < s_nev; i++) {
        const sc_event *e = &s_ev[i];
        double rel = e->frames ? (double)(s_frame - s_seg[cur].f0) : in_now() - s_seg[cur].t0;
        if (e->seg == cur && e->every <= 0.0 && (!e->seen || rel < e->at + e->late + e->dur))
            done = 0;
    }
    UNLOCK();
    return done;
}

static void script_env_load(void)
{
    script_env_load_locked();
}

/* The clock starts at the game's first read that the script may answer. A
 * recording plays first: marks reached meanwhile still count, and the part the
 * script is in by then starts its clock when the recording ends. */
static void script_start(void)
{
    script_env_load();
    if (s_nev && !s_seg[0].fired) {
        int cur = script_current();
        s_seg[0].fired = 1;
        s_seg[cur].t0 = in_now();
        s_seg[cur].f0 = s_frame;
    }
}

/* A press whose whole time passed with no pad read (the game stalled: a load,
 * a frame dump) is not lost: it starts at the first read after and lasts as
 * long as written. */
static int script_event_on(sc_event *e, int cur)
{
    double rel;
    if (e->seg != cur)
        return 0;
    rel = (e->frames ? (double)(s_frame - s_seg[cur].f0) : in_now() - s_seg[cur].t0) - e->at;
    if (rel < 0.0)
        return 0;
    if (e->every > 0.0)
        return fmod(rel, e->every) < e->dur;
    if (!e->seen) {
        e->seen = 1;
        e->late = rel >= e->dur ? rel : 0.0;
    }
    return rel - e->late < e->dur;
}

static void to_host(const sc_event *e, in_host_pad *h)     /* the script's Xbox names on a PC controller */
{
    static const uint8_t dig[8] = { HB_UP, HB_DOWN, HB_LEFT, HB_RIGHT, HB_START, HB_BACK, HB_L3, HB_R3 };
    static const uint8_t an[6] = { HB_A, HB_B, HB_X, HB_Y, HB_RB, HB_LB };
    int i;
    for (i = 0; i < 8; i++) if (e->pad.buttons >> i & 1) h->buttons |= 1u << dig[i];
    for (i = 0; i < 6; i++) if (e->pad.analog[i]) h->buttons |= 1u << an[i];
    if (e->pad.analog[RAW2_AN_LT]) h->lt = e->pad.analog[RAW2_AN_LT];
    if (e->pad.analog[RAW2_AN_RT]) h->rt = e->pad.analog[RAW2_AN_RT];
    if (e->has_ls) { h->lx = e->pad.lx; h->ly = e->pad.ly; }
    if (e->has_rs) { h->rx = e->pad.rx; h->ry = e->pad.ry; }
}

/* Once for the four ports: the keys the script holds, its made-up controllers. */
static void script_devices(void)
{
    static double last = -1000.0;
    double t = in_now();
    in_host_pad h[8];
    int i, k, cur, key[16], n = 0;
    script_start();
    if (!s_nev)
        return;
    if (t - last < 2.0 && t >= last)
        return;
    last = t;
    if (s_script_devs)
        in_dev_start_test();
    cur = script_current();
    memset(h, 0, sizeof h);
    for (i = 0; i < s_nev; i++) {
        sc_event *e = &s_ev[i];
        if ((!e->nkey && !e->dev) || !script_event_on(e, cur))
            continue;
        for (k = 0; k < e->nkey && n < 16; k++)
            key[n++] = e->key[k];
        if (e->plug)
            in_sdl_fake_plug(e->dev - 1, e->kind, e->plug == 1);
        else if (e->dev)
            to_host(e, &h[e->dev - 1]);
    }
    for (i = 0; i < 8 && in_dev_test(); i++)
        in_sdl_fake_pad(i, &h[i]);
    in_bind_script_keys(key, n);
}

static void script_apply(int port, raw2_pad *g)
{
    int i, a, cur;
    script_start();
    if (!s_nev)
        return;
    cur = script_current();
    for (i = 0; i < s_nev; i++) {
        sc_event *e = &s_ev[i];
        if (e->nkey || e->dev || e->port != port || !script_event_on(e, cur))
            continue;
        g->buttons |= e->pad.buttons;
        for (a = 0; a < 8; a++)
            if (e->pad.analog[a] > g->analog[a])
                g->analog[a] = e->pad.analog[a];
        if (e->has_ls) { g->lx = e->pad.lx; g->ly = e->pad.ly; }
        if (e->has_rs) { g->rx = e->pad.rx; g->ry = e->pad.ry; }
    }
}

/* Logs: the controllers, for a report. */
void raw2_report_controllers(char *out, size_t n)
{
    static const char *const fam[] = { "Xbox kind", "PlayStation kind", "Switch kind", "layout not known" };
    in_dev *d;
    int i;
    LOCK();
    _snprintf_s(out, n, _TRUNCATE, "  keyboard and mouse: player %d\n", in_dev_keyboard_port() + 1);
    for (i = 0; i < IN_DEV_MAX; i++)
        if ((d = in_dev_at(i)) != NULL)
            _snprintf_s(out + strlen(out), n - strlen(out), _TRUNCATE, "  %s (%s, %s, %s): %s%c\n", d->name, d->id, d->api == 1 ? "SDL" : "XInput",
                        fam[d->family], d->port < 0 ? "nobody" : "player ", d->port < 0 ? ' ' : '1' + d->port);
    UNLOCK();
}

/* ── recording ───────────────────────────────────────────────────────────── */
/* File: "RAW2INP1", u32 version (1), u32 reserved; then records.
 *   state record   tag = port | connected << 2
 *                  varint polls   this port's reads since its previous record
 *                  varint frames  frames since the previous record (any port)
 *                  varint ms      milliseconds since the previous record
 *                  u16 mask       bit 0 buttons, 1-8 analog[0..7], 9-12 lx ly rx ry
 *                  the fields the mask names (u16, u8 x n, i16 x n)
 *   end record     tag = 0xFF, varint polls x 4 (reads since each port's last
 *                  record), varint frames, varint ms
 *   first read     tag = 0xFE, varint ms since the recording began: when the
 *                  game read a pad for the first time in this run. Only in a
 *                  recording begun by then (a run recorded from its start).
 * A record is written when a port's pad differs from its previous record, so a
 * resting pad costs nothing. A file without an end record (the game died) is
 * still good: playback stops at the last record. */

#define REC_MAGIC "RAW2INP1"
static struct {
    FILE *f;
    uint32_t polls[RAW2_PORTS];     /* since the port's last record */
    int have[RAW2_PORTS], conn[RAW2_PORTS];
    raw2_pad last[RAW2_PORTS];
    uint32_t frame;
    double ms, flushed, t0;
    int unwritten;                  /* records since the last flush */
    int anchored;                   /* the first-read record is written, or there will be none */
    uint8_t *buf;                   /* what is not in the file yet: the game's thread never waits for the disk */
    uint32_t n;
} R;
#define REC_BUF 65536u
static uint8_t s_rec_buf[2][REC_BUF];
static CRITICAL_SECTION s_rec_file;     /* taken before LOCK, never inside it */
static volatile LONG s_rec_file_ready;

static void rec_file_lock(void)
{
    if (InterlockedCompareExchange(&s_rec_file_ready, 1, 0) == 0) {
        InitializeCriticalSection(&s_rec_file);
        InterlockedExchange(&s_rec_file_ready, 2);
    }
    while (s_rec_file_ready != 2) Sleep(0);
    EnterCriticalSection(&s_rec_file);
}

static void rec_put(const void *p, uint32_t n)
{
    if (R.n + n > REC_BUF) {            /* (nobody flushed for a long time) */
        fwrite(R.buf, 1, R.n, R.f);
        R.n = 0;
    }
    memcpy(R.buf + R.n, p, n);
    R.n += n;
}
static void rec_byte(int c) { uint8_t b = (uint8_t)c; rec_put(&b, 1); }

static void put_varint(uint32_t v)
{
    while (v >= 0x80) { rec_byte((int)(v & 0x7F) | 0x80); v >>= 7; }
    rec_byte((int)v);
}

static void record_poll(int port, int connected, const raw2_pad *g)
{
    double t;
    uint16_t mask = 0;
    int a;
    if (!R.f)
        return;
    R.polls[port]++;
    t = in_now();
    if (!R.anchored && s_read1) {
        rec_byte(0xFE);
        put_varint((uint32_t)(s_read1_ms > R.t0 ? s_read1_ms - R.t0 + 0.5 : 0.0));
        R.anchored = 1;
        R.unwritten = 1;
    }
    if (R.have[port] && R.conn[port] == connected && !memcmp(g, &R.last[port], sizeof *g))
        return;
    if (!R.have[port]) {
        mask = 0x1FFF;
    } else {
        if (g->buttons != R.last[port].buttons) mask |= 1;
        for (a = 0; a < 8; a++)
            if (g->analog[a] != R.last[port].analog[a]) mask |= (uint16_t)(2 << a);
        if (g->lx != R.last[port].lx) mask |= 0x0200;
        if (g->ly != R.last[port].ly) mask |= 0x0400;
        if (g->rx != R.last[port].rx) mask |= 0x0800;
        if (g->ry != R.last[port].ry) mask |= 0x1000;
    }
    rec_byte(port | (connected ? 4 : 0));
    put_varint(R.polls[port]);
    put_varint(s_frame - R.frame);
    put_varint((uint32_t)(t - R.ms + 0.5));
    rec_put(&mask, 2);
    if (mask & 1) rec_put(&g->buttons, 2);
    for (a = 0; a < 8; a++)
        if (mask & (2 << a)) rec_byte(g->analog[a]);
    if (mask & 0x0200) rec_put(&g->lx, 2);
    if (mask & 0x0400) rec_put(&g->ly, 2);
    if (mask & 0x0800) rec_put(&g->rx, 2);
    if (mask & 0x1000) rec_put(&g->ry, 2);
    R.polls[port] = 0;
    R.have[port] = 1;
    R.conn[port] = connected;
    R.last[port] = *g;
    R.frame = s_frame;
    R.ms += floor(t - R.ms + 0.5);
    R.unwritten = 1;
}

static void record_end_locked(void)
{
    int p;
    if (!R.f)
        return;
    rec_byte(0xFF);
    for (p = 0; p < RAW2_PORTS; p++)
        put_varint(R.polls[p]);
    put_varint(s_frame - R.frame);
    put_varint((uint32_t)(in_now() - R.ms + 0.5));
    fwrite(R.buf, 1, R.n, R.f);
    fclose(R.f);
    R.f = NULL;
    IN_LOG("recording ended");
}

int raw2_input_record_begin(const char *path)
{
    uint32_t hdr[2] = { 1, 0 };
    int ok;
    rec_file_lock();
    LOCK();
    record_end_locked();
    memset(&R, 0, sizeof R);
    R.buf = s_rec_buf[0];
    R.f = fopen(path, "wb");
    if (R.f) {
        rec_put(REC_MAGIC, 8);
        rec_put(hdr, 8);
        R.frame = s_frame;
        R.ms = R.flushed = R.t0 = in_now();
        R.anchored = s_read1;         /* begun in mid-game: no first read to mark */
        IN_LOG("recording to %s", path);
    } else {
        IN_LOG("cannot record to %s", path);
    }
    ok = R.f != NULL;
    UNLOCK();
    LeaveCriticalSection(&s_rec_file);
    return ok;
}

void raw2_input_record_end(void)
{
    rec_file_lock();
    LOCK();
    record_end_locked();
    UNLOCK();
    LeaveCriticalSection(&s_rec_file);
}

/* Logs, once a second on a thread of its own, and before a report copies the file: what has been recorded goes to disk. */
void raw2_input_record_flush(void)
{
    FILE *f;
    uint8_t *p;
    uint32_t n;
    rec_file_lock();
    LOCK();
    f = R.f;
    p = R.buf;
    n = R.n;
    if (f) {
        R.buf = p == s_rec_buf[0] ? s_rec_buf[1] : s_rec_buf[0];
        R.n = 0;
        R.unwritten = 0;
    }
    UNLOCK();
    if (f && n) {
        fwrite(p, 1, n, f);
        fflush(f);
    }
    LeaveCriticalSection(&s_rec_file);
}

int raw2_input_recording(void)
{
    return R.f != NULL;
}

/* ── playback ────────────────────────────────────────────────────────────── */

typedef struct { uint32_t poll, frame, ms; raw2_pad pad; uint8_t conn; } pb_rec;
enum { PB_POLL, PB_FRAME, PB_TIME, PB_GAME };
static struct {
    int active, mode;
    pb_rec *rec[RAW2_PORTS];
    int n[RAW2_PORTS], idx[RAW2_PORTS];
    uint32_t total[RAW2_PORTS];     /* reads of each port in the recording */
    int main_port;                  /* the port read most: the recording ends with it */
    uint32_t polls[RAW2_PORTS];     /* reads of each port so far */
    uint32_t end_frame, end_ms;
    uint32_t f0;
    double t0;
    uint32_t anchor;                /* PB_GAME: the recording's first frame, ms from its start */
    double frame1;                  /* PB_GAME: this run's first frame as counted from; 0 = not yet */
} P;

static int get_varint(const uint8_t **p, const uint8_t *end, uint32_t *v)
{
    int shift = 0;
    *v = 0;
    while (*p < end && shift < 35) {
        uint8_t b = *(*p)++;
        *v |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80))
            return 1;
        shift += 7;
    }
    return 0;
}

static int s_parse_anchor;          /* the recording just read: ms of its first-read record, -1 none */

/* Read a whole recording. Returns the record count, -1 when it is not one. */
static int recording_parse(const char *path, pb_rec *out[RAW2_PORTS], int n[RAW2_PORTS],
                           uint32_t total[RAW2_PORTS], uint32_t *end_frame, uint32_t *end_ms)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    const uint8_t *p, *end;
    long size;
    uint32_t polls[RAW2_PORTS] = { 0 }, frame = 0, ms = 0;
    raw2_pad last[RAW2_PORTS];
    int cap[RAW2_PORTS] = { 0 }, count = 0, port;

    memset(last, 0, sizeof last);
    for (port = 0; port < RAW2_PORTS; port++) { out[port] = NULL; n[port] = 0; total[port] = 0; }
    *end_frame = *end_ms = 0;
    s_parse_anchor = -1;
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (uint8_t *)malloc((size_t)size + 1);
    if (fread(buf, 1, (size_t)size, f) != (size_t)size || size < 16 || memcmp(buf, REC_MAGIC, 8)) {
        fclose(f);
        free(buf);
        return -1;
    }
    fclose(f);
    p = buf + 16;
    end = buf + size;
    while (p < end) {
        uint8_t tag = *p++;
        uint32_t dp, df, dm;
        uint16_t mask;
        pb_rec *r;
        int a;
        if (tag == 0xFF) {
            for (port = 0; port < RAW2_PORTS; port++)
                if (get_varint(&p, end, &dp))
                    polls[port] += dp;
            if (get_varint(&p, end, &df)) frame += df;
            if (get_varint(&p, end, &dm)) ms += dm;
            break;
        }
        if (tag == 0xFE) {
            if (!get_varint(&p, end, &dm))
                break;
            s_parse_anchor = (int)dm;
            continue;
        }
        port = tag & 3;
        if (!get_varint(&p, end, &dp) || !get_varint(&p, end, &df) || !get_varint(&p, end, &dm) || end - p < 2)
            break;
        memcpy(&mask, p, 2); p += 2;
        {
            int need = (mask & 1 ? 2 : 0), b;
            for (b = 1; b <= 8; b++) if (mask >> b & 1) need++;
            for (b = 9; b <= 12; b++) if (mask >> b & 1) need += 2;
            if (end - p < need)
                break;                          /* cut off mid-record: stop at the last whole one */
        }
        if (mask & 1) { memcpy(&last[port].buttons, p, 2); p += 2; }
        for (a = 0; a < 8; a++)
            if (mask & (2 << a)) last[port].analog[a] = *p++;
        if (mask & 0x0200) { memcpy(&last[port].lx, p, 2); p += 2; }
        if (mask & 0x0400) { memcpy(&last[port].ly, p, 2); p += 2; }
        if (mask & 0x0800) { memcpy(&last[port].rx, p, 2); p += 2; }
        if (mask & 0x1000) { memcpy(&last[port].ry, p, 2); p += 2; }
        polls[port] += dp;
        frame += df;
        ms += dm;
        if (n[port] == cap[port]) {
            cap[port] = cap[port] ? cap[port] * 2 : 256;
            out[port] = (pb_rec *)realloc(out[port], (size_t)cap[port] * sizeof(pb_rec));
        }
        r = &out[port][n[port]++];
        r->poll = polls[port];
        r->frame = frame;
        r->ms = ms;
        r->pad = last[port];
        r->conn = (uint8_t)(tag >> 2 & 1);
        count++;
    }
    for (port = 0; port < RAW2_PORTS; port++)
        total[port] = polls[port];
    *end_frame = frame;
    *end_ms = ms;
    free(buf);
    return count;
}

static void playback_stop_locked(const char *why)
{
    int p;
    if (!P.active)
        return;
    for (p = 0; p < RAW2_PORTS; p++)
        free(P.rec[p]);
    memset(&P, 0, sizeof P);
    IN_LOG("playback %s", why);
}

int raw2_input_playback(const char *path)
{
    const char *mode = getenv("RAW2_INPUT_REPLAY_CLOCK");
    int count, p;
    LOCK();
    playback_stop_locked("replaced");
    count = recording_parse(path, P.rec, P.n, P.total, &P.end_frame, &P.end_ms);
    if (count >= 0) {
        P.active = 1;
        P.mode = mode && !_stricmp(mode, "frame") ? PB_FRAME : mode && !_stricmp(mode, "time") ? PB_TIME
               : mode && !_stricmp(mode, "poll") ? PB_POLL : PB_GAME;
        /* The game clock needs both runs caught before their first pad
         * read; anything else (a recording begun or played in mid-game) goes
         * by read count. */
        if (P.mode == PB_GAME && (s_parse_anchor < 0 || s_read1))
            P.mode = PB_POLL;
        P.anchor = s_parse_anchor > 0 ? (uint32_t)s_parse_anchor : 0;
        P.f0 = s_frame;
        P.t0 = in_now();
        IN_LOG("playback clock: %s", P.mode == PB_POLL ? "pad reads" : P.mode == PB_FRAME ? "frames" : P.mode == PB_TIME ? "time"
               : "time from the game's first pad read");
        for (p = 1; p < RAW2_PORTS; p++)
            if (P.total[p] > P.total[P.main_port])
                P.main_port = p;
        IN_LOG("playing %s: %d records, %u reads, %u frames, %.1f s", path, count, P.total[0], P.end_frame, P.end_ms / 1000.0);
    } else {
        IN_LOG("cannot play %s", path);
    }
    UNLOCK();
    return count >= 0;
}

void raw2_input_playback_stop(void)
{
    LOCK();
    playback_stop_locked("stopped");
    UNLOCK();
}

int raw2_input_playback_active(void)
{
    return P.active;
}

/* The recorded pad for this read. Returns -1 when the recording is over. */
static int playback_poll(int port, raw2_pad *g)
{
    uint32_t key;
    int over;
    P.polls[port]++;
    if (P.mode == PB_POLL) {
        key = P.polls[port];
        over = P.polls[P.main_port] > P.total[P.main_port];
    } else if (P.mode == PB_FRAME) {
        key = s_frame - P.f0;
        over = key > P.end_frame;
    } else if (P.mode == PB_TIME) {
        key = (uint32_t)(in_now() - P.t0);
        over = key > P.end_ms;
    } else {
        /* Both runs count from their own first pad read, so how long the
         * level took to load does not matter, and the recording keeps up
         * with the clock when the game stops reading the pad for a while. */
        double t = in_now();
        key = P.anchor + (uint32_t)(t > s_read1_ms ? t - s_read1_ms : 0.0);
        over = key > P.end_ms;
    }
    if (over) {
        playback_stop_locked("finished");
        return -1;
    }
    while (P.idx[port] < P.n[port]) {
        const pb_rec *r = &P.rec[port][P.idx[port]];
        if ((P.mode == PB_POLL ? r->poll : P.mode == PB_FRAME ? r->frame : r->ms) > key)
            break;
        P.idx[port]++;
    }
    if (!P.idx[port])
        return 0;
    *g = P.rec[port][P.idx[port] - 1].pad;
    return P.rec[port][P.idx[port] - 1].conn;
}

int raw2_input_dump_recording(const char *path, FILE *out)
{
    pb_rec *rec[RAW2_PORTS];
    int n[RAW2_PORTS], idx[RAW2_PORTS] = { 0 }, count, i;
    uint32_t total[RAW2_PORTS], end_frame, end_ms;
    count = recording_parse(path, rec, n, total, &end_frame, &end_ms);
    if (count < 0)
        return -1;
    for (i = 0; i < count; i++) {               /* in time order across the ports */
        int p, best = -1;
        const pb_rec *r;
        for (p = 0; p < RAW2_PORTS; p++)
            if (idx[p] < n[p] && (best < 0 || rec[p][idx[p]].ms < rec[best][idx[best]].ms))
                best = p;
        r = &rec[best][idx[best]++];
        fprintf(out, "%8.3fs f%-6u p%d read %-6u %s btn %04X  A%3u B%3u X%3u Y%3u Bk%3u Wh%3u LT%3u RT%3u  L %6d %6d  R %6d %6d\n",
                r->ms / 1000.0, r->frame, best + 1, r->poll, r->conn ? "pad" : "---", r->pad.buttons,
                r->pad.analog[0], r->pad.analog[1], r->pad.analog[2], r->pad.analog[3], r->pad.analog[4],
                r->pad.analog[5], r->pad.analog[6], r->pad.analog[7], r->pad.lx, r->pad.ly, r->pad.rx, r->pad.ry);
    }
    if (s_parse_anchor >= 0)
        fprintf(out, "first pad read of the game: %.3f s\n", s_parse_anchor / 1000.0);
    fprintf(out, "end: %.3f s, %u frames, reads %u %u %u %u\n", end_ms / 1000.0, end_frame,
            total[0], total[1], total[2], total[3]);
    for (i = 0; i < RAW2_PORTS; i++)
        free(rec[i]);
    return count;
}

/* ── the one function ────────────────────────────────────────────────────── */

static raw2_pad s_last[RAW2_PORTS];
static int s_last_conn[RAW2_PORTS];
static int s_was_focused;

static void log_change(int port, int conn, const raw2_pad *g)
{
    static int on = -1;
    if (on < 0)
        on = env_on("RAW2_INPUT_LOG");
    if (on && (conn != s_last_conn[port] || memcmp(g, &s_last[port], sizeof *g)))
        IN_LOG("t %.3f f%u p%d %s btn %04X an %u %u %u %u %u %u %u %u L %d %d R %d %d", in_now() / 1000.0, s_frame, port + 1,
               conn ? "pad" : "---", g->buttons, g->analog[0], g->analog[1], g->analog[2], g->analog[3], g->analog[4],
               g->analog[5], g->analog[6], g->analog[7], g->lx, g->ly, g->rx, g->ry);
}

static const char *run_env(const char *name)
{
    const char *r = getenv("RAW2_RESTARTS");
    char full[64];
    if (!r || !*r || !strcmp(r, "0"))
        return getenv(name);
    sprintf_s(full, sizeof full, "%s_%s", name, r);
    return getenv(full);
}

static int s_env_done;

static void env_start(void)
{
    const char *e;
    if (s_env_done)
        return;
    s_env_done = 1;
    /* Like pad scripts, these are for one run of the game: the game restarts
     * itself for a level, and that run (RAW2_RESTARTS = n) reads
     * RAW2_INPUT_PLAYBACK_<n> / RAW2_INPUT_RECORD_<n>. */
    if ((e = run_env("RAW2_INPUT_PLAYBACK")) != NULL && *e)
        raw2_input_playback(e);
    if ((e = run_env("RAW2_INPUT_RECORD")) != NULL && *e)
        raw2_input_record_begin(e);
}

int raw2_input_poll(int port, raw2_pad *g)
{
    int conn, f;
    memset(g, 0, sizeof *g);
    if (port < 0 || port >= RAW2_PORTS)
        return 0;
    LOCK();
    env_start();
    if (!s_read1) {
        s_read1 = 1;
        s_read1_ms = in_now();
    }
    if (port == 0 && !s_frame_external)
        frame_count();                          /* nobody counts frames: one read of port 1 is one */

    conn = -2;
    if (P.active)
        conn = playback_poll(port, g);
    if (conn < 0) {                             /* no recording playing (or it just ended) */
        static int resting;                     /* a binding is being chosen: the game sees a resting pad */
        memset(g, 0, sizeof *g);
        in_bind_load();
        f = in_focused();
        script_devices();
        in_dev_refresh();
        if (port == 0)
            resting = in_bind_capture_step();
        if (f || in_test_run())
            in_bind_pad(port, g, f || in_dev_test(), f);
        if (resting)
            memset(g, 0, sizeof *g);
        if (port == 0)
            in_dev_rumble_apply(f || in_dev_test());
        script_apply(port, g);
        conn = (in_dev_mask() | s_script_ports) >> port & 1;
        if (!conn)
            memset(g, 0, sizeof *g);
    }
    record_poll(port, conn, g);
    log_change(port, conn, g);
    s_last[port] = *g;
    s_last_conn[port] = conn;
    UNLOCK();
    return conn;
}

uint32_t raw2_input_connected(void)
{
    uint32_t m = 0;
    int p;
    LOCK();
    if (P.active) {
        for (m = 1, p = 1; p < RAW2_PORTS; p++)
            if (P.idx[p] ? P.rec[p][P.idx[p] - 1].conn : (P.n[p] && P.rec[p][0].conn && P.rec[p][0].poll <= 1))
                m |= 1u << p;
    } else {
        in_bind_load();
        script_env_load_locked();               /* so the script's ports count from the start */
        in_dev_refresh();
        m = in_dev_mask() | s_script_ports;
    }
    UNLOCK();
    return m;
}

void raw2_input_last(int port, raw2_pad *g)
{
    memset(g, 0, sizeof *g);
    if (port < 0 || port >= RAW2_PORTS)
        return;
    LOCK();
    *g = s_last[port];
    UNLOCK();
}

void raw2_input_wheel(int notches)
{
    LOCK();
    in_bind_wheel(notches);
    UNLOCK();
}

int raw2_input_mouse_captured(void) { return 0; }       /* nothing in this game is aimed with the mouse */

static void at_exit(void)                       /* (on the way out: raw2_quit) */
{
    EnterCriticalSection(&s_cs);
    in_dev_rumble_stop();
    record_end_locked();
    LeaveCriticalSection(&s_cs);
    in_sdl_stop();
}
