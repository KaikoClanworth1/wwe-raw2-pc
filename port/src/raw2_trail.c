/* The trail: where in the game the player is, read from the game's own memory
 * once a frame, and what led there. Crash, hang and problem reports say it:
 *   "match: Hell In A Cell, 4 way, The ROCK / The UNDERTAKER / ..., RAW, in the ring 03:12"
 *
 * Nothing of the game is hooked: a frame costs some 20 reads of memory, and
 * text is only made when something changed. Where it is in the game (found in
 * the disc's code, checked with RAW2_DUMP_AT; docs/logs.md has the list):
 *
 *   271F84  what runs: 1 match, 2 a story scene, 3 season, 4 menus, 6 the title screen's movies, 7 between
 *   39A198  the match's phase (k_phase); 3A986C the match clock, 60 a second
 *   39D960  the match as set up: [2] type, [3] participants, [8] how many, [C] arena; 39D978 + 16 n: [0] pad (4: the PC plays), [1] who, [3] side
 *   2F0F78  + 9E4 n: the name of superstar n (created ones too)
 *   39A22C  -> -> the menus: [0] mode, [1] screen; [1C] the modes' names, [2C] the screens' (from Flow.csv)
 *   39ACF8  the season: [0] 2 while its match or scene runs, [2] screen (its name: 268628 + 80 n), [20] year, [21] month, [22] show, [24] match
 *
 * Also here: files the game opened, buttons, hitches.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "raw2_log.h"
#include "raw2_native.h"
#include "xbox_print.h"

extern ptrdiff_t g_xbox_mem_offset;
extern volatile DWORD g_raw2_game_tid;
extern RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp;
extern void (*recomp_lookup(uint32_t xbox_va))(void);

/* ── the events ────────────────────────────────────────────────────────── */

#define EVENTS 400
static char s_ev[EVENTS][200];
static volatile LONG s_ev_n;

void raw2_trail(const char *event, const char *fmt, ...)
{
    char *e = s_ev[(unsigned)(InterlockedIncrement(&s_ev_n) - 1) % EVENTS], text[160];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(text, sizeof text, _TRUNCATE, fmt, ap);
    va_end(ap);
    _snprintf_s(e, sizeof s_ev[0], _TRUNCATE, "%8.2f f%-7lu %-8s %s", raw2_uptime(), raw2_frame_count(), event, text);
    raw2_log_line("trail", e + 18);
}

int raw2_trail_tail(char *buf, size_t n, int lines)
{
    LONG end = s_ev_n, i = end - lines;
    size_t k = 0;
    if (i < end - EVENTS) i = end - EVENTS;
    if (i < 0) i = 0;
    buf[0] = 0;
    for (; i < end && k + 210 < n; i++)
        k += (size_t)sprintf_s(buf + k, n - k, "  %.199s\n", s_ev[(unsigned)i % EVENTS]);
    return (int)(end < lines ? end : lines);
}

/* ── reading the game ──────────────────────────────────────────────────── */

static const uint8_t *G(uint32_t va) { return (const uint8_t *)((uintptr_t)g_xbox_mem_offset + va); }
static uint32_t R(uint32_t va) { return *(const volatile uint32_t *)G(va); }
static int good(uint32_t va) { return va >= 0x10000u && va < 0x04000000u - 0x1000u; }

/* The game writes a space as 81 8F. */
static void name_at(uint32_t va, char *out, size_t n)
{
    size_t k = 0;
    const uint8_t *s = G(va);
    int i;
    for (i = 0; s[i] && i < 60 && k + 1 < n; i++) {
        if (s[i] == 0x81 && s[i + 1] == 0x8F) { out[k++] = ' '; i++; }
        else if (s[i] == 0x81 && s[i + 1] == 0x95) { out[k++] = '&'; i++; }
        else if (s[i] >= 0x20 && s[i] < 0x7F) out[k++] = (char)s[i];
        else out[k++] = '?';
    }
    out[k] = 0;
}

/* Test scripts wait for what the game shows ("after main_menu", "after superstar_select", "after ring"):
 * the name of a screen or phase in small letters, anything else as one _ */
static void mark(const char *text)
{
    char m[48];
    size_t k = 0;
    for (; *text && k + 1 < sizeof m; text++) {
        char c = *text;
        if (c >= 'A' && c <= 'Z') c += 32;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) m[k++] = c;
        else if (k && m[k - 1] != '_') m[k++] = '_';
    }
    m[k] = 0;
    if (k) raw2_input_script_mark(m);
}

static const char *const k_type[] = { "Normal", "Hardcore", "Street Fight", "Ladder", "Table", "TLC", "Battle Royal", "Cage",
                                      "Hell In A Cell", "Royal Rumble", "Hitz" };
static const char *const k_part[] = { "1 on 1", "1 on 1 with manager", "tag", "tornado tag", "1 on 2", "1 on 3", "triple threat", "fatal 4 way",
                                      "fatal 6 way", "tag with manager", "2 on 2 on 2", "3 on 3", "3 on 3 tornado", "battle royal, 4 men",
                                      "battle royal, 6 men", "title, tag", "title", "royal rumble" };
static const char *const k_hall[] = { "RAW", "Royal Rumble", "No Way Out", "WrestleMania", "Backlash", "Judgment Day", "King of the Ring",
                                      "Vengeance", "SummerSlam", "Unforgiven", "No Mercy", "Survivor Series", "Armageddon", "SmackDown", "Hitz",
                                      "interview RAW", "interview SmackDown", "interview PPV", "backstage", "garage", "VIP room", "hallway A",
                                      "hallway B", "sky box", "empty" };
static const char *const k_phase[] = { "setting up", "loading", "starting", "in the ring", "leaving", "over", "versus screen", "loaded", "entrance",
                                       "entrance", "entrances over", "starting", "entrance" };
#define NAME(t, i, other) ((unsigned)(i) < sizeof t / sizeof t[0] ? t[i] : (other))

static struct {
    uint32_t state, phase, mode, screen;
    int in_menu;
    char menu[64], menu_mode[48], who[200], match[320];
    double phase_at;                    /* uptime */
    uint32_t clock, clock_same;         /* the match clock, and for how many frames it has stood still */
    int seen_menu;
    uint32_t setup[6];
    char season[96];                    /* "April of year 1, match 3, STAND_MAIN"; "" outside the season */
    uint32_t season_now[2];
} S;

/* "The ROCK / HHH vs ..." : sides by their number */
static void read_match(void)
{
    const uint8_t *m = G(0x39D960);
    int i, n = m[8], last = -1;
    char name[64];
    size_t k = 0;
    memcpy(S.setup, m, sizeof S.setup);
    if (n > 8) n = 8;
    S.who[0] = 0;
    for (i = 0; i < n; i++) {
        const uint8_t *c = G(0x39D978 + 16u * (uint32_t)i);
        if (c[1] < 0x80) name_at(0x2F0F78 + 0x9E4u * c[1], name, sizeof name);
        else sprintf_s(name, sizeof name, "superstar %u", c[1]);
        _snprintf_s(S.who + k, sizeof S.who - k, _TRUNCATE, "%s%s%s", last < 0 ? "" : c[3] == last ? " & " : " vs ", name,
                    c[0] < 4 ? " (player)" : "");
        k = strlen(S.who);
        last = c[3];
    }
    _snprintf_s(S.match, sizeof S.match, _TRUNCATE, "%s, %s, %s, %s", NAME(k_type, m[2], "match type ?"), NAME(k_part, m[3], "participants ?"),
                S.who, NAME(k_hall, m[0xC], "arena not chosen"));
}

static void read_menu(uint32_t M)
{
    uint32_t screens = R(M + 0x2C), modes = R(M + 0x1C);
    S.menu[0] = S.menu_mode[0] = 0;
    if (good(screens) && S.screen < 400)
        name_at(screens + S.screen * 0x4C + 0x1C, S.menu, sizeof S.menu);
    if (good(modes) && S.mode < 40)
        name_at(modes + S.mode * 0x44 + 4, S.menu_mode, sizeof S.menu_mode);
    if (!strcmp(S.menu, S.menu_mode))
        S.menu_mode[0] = 0;
}

static void match_clock(char *out, size_t n)
{
    unsigned s = S.clock / 60;
    _snprintf_s(out, n, _TRUNCATE, "%02u:%02u", s / 60, s % 60);
}

static const char *state_name(uint32_t s)
{
    switch (s) {
    case 1: return "match";
    case 2: return "story scene";
    case 3: return "season";
    case 4: return "menu";
    case 5: return "match test";
    case 6: return "intro";
    case 7: return "title screen";
    default: return "starting up";
    }
}

/* One line. Any thread: it only copies what the game's thread last read. */
void raw2_trail_where_text(char *buf, size_t n)
{
    char t[16];
    uint32_t st = S.state;
    buf[0] = 0;
    if (!raw2_frame_count())
        return;
    if (S.state == 1) {
        match_clock(t, sizeof t);
        _snprintf_s(buf, n, _TRUNCATE, "%s: %s, %s %s%s%s%s", state_name(st), S.match[0] ? S.match : "?", NAME(k_phase, S.phase, "?"),
                    S.phase == 3 ? t : "", S.phase == 3 && S.clock_same > 30 ? " (the clock stands: pause, replay or scene)" : "",
                    S.season[0] ? "; season, " : "", S.season);
    } else if (S.in_menu) {
        _snprintf_s(buf, n, _TRUNCATE, "menu: %s%s%s", S.menu_mode, S.menu_mode[0] && S.menu[0] ? ", " : "", S.menu);
    } else {
        _snprintf_s(buf, n, _TRUNCATE, "%s%s%s", state_name(S.state), S.season[0] ? ", " : "", S.season);
    }
}

/* Who won: participant n's byte 4 is 0 for the winners (the game writes it, and the reason at 39D96F, when a match is decided). */
static const char *const k_reason[] = { "pin", "submission", "time" };
static void read_result(void)
{
    char won[160] = "", name[64];
    int i, n = G(0x39D960)[8];
    for (i = 0; i < n && i < 8; i++) {
        const uint8_t *c = G(0x39D978 + 16u * (uint32_t)i);
        if (c[4] != 0 || c[1] >= 0x80) continue;
        name_at(0x2F0F78 + 0x9E4u * c[1], name, sizeof name);
        _snprintf_s(won + strlen(won), sizeof won - strlen(won), _TRUNCATE, "%s%s", won[0] ? ", " : "", name);
    }
    raw2_trail("result", "won: %s (reason %u %s, after %u s)", won[0] ? won : "nobody", G(0x39D96F)[0], NAME(k_reason, G(0x39D96F)[0], ""), R(0x39D974));
}

/* RAW2_TEST_WIN=<seconds>: the match ends then, player 1's side the winner (tournaments, seasons in a short test). */
static void test_win(void)
{
    static double at = -1;
    static uint32_t done_for;
    uint32_t m = R(0x27C708), i, winner = 0;
    const uint8_t *me = G(0x39D978);
    void (*fn)(void);
    if (at < 0)
        at = getenv("RAW2_TEST_WIN") ? atof(getenv("RAW2_TEST_WIN")) : 0;
    if (S.clock < done_for)                     /* the next match */
        done_for = 0;
    if (at <= 0 || !good(m) || R(m + 0x740) != 1 || S.clock < at * 60 || done_for)
        return;
    done_for = S.clock;
    for (i = 0; i < 6; i++)
        if (G(0x39D978 + 16 * i)[0] == 0) me = G(0x39D978 + 16 * i), winner = i;
    for (i = 0; i < 6 && i < G(0x39D960)[8]; i++)
        if (G(0x39D978 + 16 * i)[3] == me[3]) {     /* (0: won) */
            uint32_t unit = R(m + 4 + i * 4);
            if (good(unit)) *(uint8_t *)G(unit + 0x6A) = 0;
        }
    fn = recomp_lookup(0x000A02A0u);
    if (fn) {
        uint32_t r[8] = { g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp, g_ebp };
        raw2_log("trail", "RAW2_TEST_WIN: the match is decided on purpose");
        PUSH32(g_esp, winner);
        PUSH32(g_esp, 0);
        PUSH32(g_esp, 0x000A049Au);
        g_ecx = m;
        fn();
        g_eax = r[0]; g_ecx = r[1]; g_edx = r[2]; g_ebx = r[3]; g_esi = r[4]; g_edi = r[5]; g_esp = r[6]; g_ebp = r[7];
    }
}

static void watch_game(void)
{
    uint32_t st = R(0x271F84), ph, M;
    int was_menu = S.in_menu;
    char t[16];

    if (st == 3 && !S.seen_menu)
        st = 8;                                 /* (3 is also what the variable holds while the program starts) */
    if (st && st != S.state) {                  /* (0 only for the frame in which it changes) */
        S.state = st;
        S.phase = 99;
        raw2_trail("state", "%s", state_name(st));
        mark(state_name(st));
    }
    /* the match */
    if (S.state == 1) {
        ph = R(0x39A198);
        if (memcmp(S.setup, G(0x39D960), sizeof S.setup) || (ph != S.phase && ph == 1)) {
            read_match();
            raw2_trail("match", "%s", S.match);
        }
        if (ph != S.phase) {
            match_clock(t, sizeof t);
            if (strcmp(NAME(k_phase, ph, "?"), NAME(k_phase, S.phase, "")))
                mark(NAME(k_phase, ph, "")), raw2_trail("phase", "%s%s%s", NAME(k_phase, ph, "?"), S.phase == 3 ? ", the clock says " : "", S.phase == 3 ? t : "");
            if (S.phase == 3 && ph != 3) read_result();
            S.phase = ph;
            S.phase_at = raw2_uptime();
        }
        if (ph == 3) {
            uint32_t c = R(0x3A986C);
            S.clock_same = c == S.clock ? S.clock_same + 1 : 0;
            S.clock = c;
            test_win();
        }
    }
    /* the season */
    {
        const uint8_t *s = G(0x39ACF8);
        const uint32_t now[2] = { S.state == 3 || (s[0] == 2 && S.state < 3) ? R(0x39ACF8 + 0x20) : 0, s[2] | (uint32_t)s[0x24] << 8 };
        if (!now[0]) {
            S.season[0] = 0;
            S.season_now[0] = 0;
        } else if (memcmp(now, S.season_now, sizeof now)) {
            static const char *const month[] = { "?", "January", "February", "March", "April", "May", "June", "July", "August", "September",
                                                 "October", "November", "December" };
            static const char *const show[] = { "RAW", "SmackDown", "PPV" };
            char screen[40] = "?";
            if (s[2] < 0x24) name_at(0x268628u + 0x80u * s[2], screen, sizeof screen);
            memcpy(S.season_now, now, sizeof now);
            _snprintf_s(S.season, sizeof S.season, _TRUNCATE, "%s of year %u, %s, match %u, %s", NAME(month, s[0x21], "?"), s[0x20],
                        NAME(show, s[0x22], "show ?"), s[0x24] + 1u, !strncmp(screen, "SEASON_", 7) ? screen + 7 : screen);
            if (strcmp(screen, "SEASON_OPENING_EVENT") && strcmp(screen, "SEASON_STAND_MAIN") && strcmp(screen, "SEASON_RESULT_MATCH"))
                raw2_trail("season", "%s", S.season);       /* (those come around every match: they would push the rest out) */
            mark(!strncmp(screen, "SEASON_", 7) ? screen + 7 : screen);
        }
    }
    /* the menus (the season has its own) */
    M = S.state == 4 ? R(0x39A22C) : 0;
    M = good(M) ? R(M) : 0;
    S.in_menu = good(M) && good(R(M + 0x2C));
    if (S.in_menu && (!was_menu || R(M) != S.mode || R(M + 4) != S.screen)) {
        S.mode = R(M);
        S.screen = R(M + 4);
        read_menu(M);
        S.seen_menu = 1;
        raw2_trail("menu", "%s%s%s", S.menu_mode, S.menu_mode[0] && S.menu[0] ? ", " : "", S.menu);
        mark(S.menu[0] ? S.menu : S.menu_mode);
    }
}

/* ── buttons ───────────────────────────────────────────────────────────── */

#define PRESSES 40
static struct { double at; uint8_t port; char what[14]; } s_press[PRESSES];
static unsigned s_presses;

static unsigned pad_bits(const raw2_pad *p)
{
    unsigned b = p->buttons & 0xFF, i;
    for (i = 0; i < 8; i++)
        if (p->analog[i] > 60) b |= 0x100u << i;
    if (p->lx > 16000) b |= 1u << 16;
    if (p->lx < -16000) b |= 1u << 17;
    if (p->ly > 16000) b |= 1u << 18;
    if (p->ly < -16000) b |= 1u << 19;
    return b;
}

static void watch_pads(void)
{
    static const char *const name[20] = { "UP", "DOWN", "LEFT", "RIGHT", "START", "BACK", "LSTICK", "RSTICK", "A", "B", "X", "Y", "BLACK",
                                          "WHITE", "LT", "RT", "stick right", "stick left", "stick up", "stick down" };
    static unsigned last[RAW2_PORTS];
    int p, i;
    for (p = 0; p < RAW2_PORTS; p++) {
        raw2_pad g;
        unsigned b, d;
        raw2_input_last(p, &g);
        b = pad_bits(&g);
        d = b & ~last[p];
        last[p] = b;
        for (i = 0; d; i++, d >>= 1)
            if (d & 1) {
                unsigned k = s_presses++ % PRESSES;
                s_press[k].at = raw2_uptime();
                s_press[k].port = (uint8_t)p;
                strcpy_s(s_press[k].what, sizeof s_press[k].what, name[i]);
            }
    }
}

/* ── files ─────────────────────────────────────────────────────────────── */

#define FILES 24
static struct { double at; float ms; uint32_t error; char name[100]; } s_file[FILES];
static volatile LONG s_files;
static volatile LONG s_open_count;
static double s_file_at;

double raw2_trail_file_age(void) { return raw2_uptime() - s_file_at; }

/* Most of what the game asks for first is not on the disc: it tries its cache (Z:), then a loose file, then its
 * archives. A file is missed only when the disc has it, and those are few kinds. */
static int on_the_disc(const char *name)
{
    static const char *const k[] = { ".fpk", ".fdf", ".xbe", "\\caw.bin", "\\rawdsp.bin", "\\CopyList", "\\Wakeup", "\\Movie\\", "\\Sound\\" };
    int i;
    if (strstr(name, "\\XboxData\\") || strstr(name, "\\Cache\\"))
        return 0;
    for (i = 0; i < (int)(sizeof k / sizeof k[0]); i++)
        if (strstr(name, k[i]))
            return 1;
    return 0;
}

static void on_file(const wchar_t *path, uint32_t error, double ms)
{
    char full[MAX_PATH], *s;
    int i, cuts = 0;
    LONG k;
    if (!path || !WideCharToMultiByte(CP_UTF8, 0, path, -1, full, sizeof full, NULL, NULL))
        return;
    s_file_at = raw2_uptime();
    InterlockedIncrement(&s_open_count);
    for (s = full + strlen(full); s > full && cuts < 4; s--)    /* the last folders are enough */
        if (s[-1] == '\\' && ++cuts == 4)
            break;
    k = (InterlockedIncrement(&s_files) - 1) % FILES;
    s_file[k].at = s_file_at;
    s_file[k].ms = (float)ms;
    s_file[k].error = error;
    strncpy_s(s_file[k].name, sizeof s_file[k].name, s, _TRUNCATE);
    if (error && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
        raw2_problem_keyed("file", s, "a file could not be opened (Windows error %u): %s", error, s);
    } else if (error && on_the_disc(full)) {
        raw2_problem_keyed("file", s, "one of the disc's files is not there: %s", s);
    } else if (error) {
        if (raw2_log_level() >= 2) raw2_log("file", "not there: %s", s);
    } else if (raw2_log_level() >= 2) {
        raw2_log("file", "open %s (%.1f ms)", s, ms);
    }
    if (ms > 1000.0)
        raw2_problem_keyed("disk", "slow open", "opening %s took %.1f s", s, ms / 1000.0);
    (void)i;
}

/* ── hitches ───────────────────────────────────────────────────────────── */

/* What the game's thread was doing in a long frame: looked at once, 80 ms into it. */
static struct { volatile LONG frame; char stack[700]; } s_look;     /* (named on the looking thread: names take time) */
static volatile LONGLONG s_frame_began;
static volatile LONG s_look_on;

static DWORD WINAPI look_thread(LPVOID arg)
{
    LARGE_INTEGER f, q;
    LONG done = -1;
    (void)arg;
    QueryPerformanceFrequency(&f);
    for (;;) {
        Sleep(30);
        {
            LONG fr = (LONG)raw2_frame_count();
            LONGLONG b = s_frame_began;
            HANDLE th;
            CONTEXT c;
            uint64_t rip[6];
            char one[120], text[700] = "";
            int n = 0, i;
            QueryPerformanceCounter(&q);
            if (!b || fr == done || (q.QuadPart - b) * 1000 / f.QuadPart < 80)
                continue;
            done = fr;
            th = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, g_raw2_game_tid);
            if (!th)
                continue;
            memset(&c, 0, sizeof c);
            c.ContextFlags = CONTEXT_FULL;
            if (SuspendThread(th) != (DWORD)-1) {
                if (GetThreadContext(th, &c))
                    n = raw2_walk(th, &c, rip, 6);
                ResumeThread(th);
            }
            CloseHandle(th);
            for (i = 0; i < n; i++) {
                raw2_name_host(rip[i], one, sizeof one);
                _snprintf_s(text + strlen(text), sizeof text - strlen(text), _TRUNCATE, "%s%s", i ? " < " : "; seen in ", one);
            }
            memcpy(s_look.stack, text, sizeof text);
            s_look.frame = fr;
        }
    }
}

/* A frame that took over 50 ms and over 2.5 times the usual one, outside of
 * loading (files read in it for most of its time, or the first frames of a
 * phase): the player saw the picture stand still. */
static void watch_hitch(double ms, const double part[6], double cpu_ms, double step_ms)
{
    static const char *const name[6] = { "the game", "showing the picture", "textures", "shaders", "the frame limiter", "the port" };
    static double usual = 16.7;
    static long long read0, ticks0;
    static LONG opens0;
    static LARGE_INTEGER f;
    long long rb = g_xbox_read_bytes, rt = g_xbox_read_ticks;
    LONG op = s_open_count;
    double read_mb, read_ms;
    int i, k = 0, loading;
    if (!f.QuadPart)
        QueryPerformanceFrequency(&f);
    read_mb = (double)(rb - read0) / 1048576.0;
    read_ms = (double)(rt - ticks0) * 1000.0 / (double)f.QuadPart;
    if (raw2_frame_count() > 300 && ms > 50.0 && ms > 2.5 * usual) {
        const char *stack = s_look.frame == (LONG)raw2_frame_count() ? s_look.stack : "";
        for (i = 1; i < 6; i++)
            if (part[i] > part[k]) k = i;
        loading = raw2_uptime() - S.phase_at < 1.0 || read_mb > 2.0 || op - opens0 > 3
               || S.state == 2 || (S.state == 1 && S.phase != 3) || S.state >= 6 || !S.state;
        if (loading)
            raw2_log("hitch", "a load: %.0f ms (%s %.0f; %.1f MB read in %.0f ms, %ld files opened)", ms, name[k], part[k], read_mb, read_ms,
                     op - opens0);
        else
            raw2_problem_keyed("hitch", cpu_ms < ms * 0.3 && k == 0 && read_ms < ms * 0.3 ? "busy" : name[k], "a frame took %.0f ms (usual %.1f): %s %.0f ms; textures %.0f, shaders %.0f, showing %.0f; "
                               "%.1f MB read in %.0f ms, %ld files opened; the game's thread worked %.0f ms of it%s%s", ms, usual, name[k], part[k],
                               part[2], part[3], part[1], read_mb, read_ms, op - opens0, cpu_ms,
                               cpu_ms < ms * 0.3 && k == 0 && read_ms < ms * 0.3 ? " (it waited, or the PC was busy with something else)" : "", stack);
    } else if (ms < 200.0) {
        usual = usual * 0.98 + ms * 0.02;
    }
    (void)step_ms;
    read0 = rb;
    ticks0 = rt;
    opens0 = op;
}

/* ── sound, once a second ──────────────────────────────────────────────── */

static void watch_sound(void)
{
    extern unsigned long long raw2_audio_dry_count(void);
    static unsigned long long last;
    unsigned long long n = raw2_audio_dry_count();
    if (n > last + 2 && S.state == 1 && S.phase == 3)
        raw2_problem_keyed("audio", "dry", "sound ran dry %llu times in a second (the stream was not fed in time)", n - last);
    last = n;
}

/* ── once a frame ──────────────────────────────────────────────────────── */

void raw2_trail_frame(double ms, const double part_ms[6], double cpu_ms, double step_ms)
{
    extern void raw2_crash_test_frame(void);
    LARGE_INTEGER q, q0;
    static long long cost;
    static unsigned n;
    QueryPerformanceCounter(&q0);
    watch_game();
    watch_pads();
    watch_hitch(ms, part_ms, cpu_ms, step_ms);
    if (raw2_frame_count() % 60 == 0)
        watch_sound();
    QueryPerformanceCounter(&q);
    s_frame_began = q.QuadPart;
    cost += q.QuadPart - q0.QuadPart;
    if (++n == 3600) {              /* what all this costs the game's thread, once a minute */
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        if (raw2_log_level() >= 2)
            raw2_log("log", "the trail cost %.2f microseconds a frame", (double)cost * 1e6 / (double)f.QuadPart / n);
        cost = 0;
        n = 0;
    }
    raw2_crash_test_frame();
}

/* Several lines for a report. Any thread, also after a crash. */
void raw2_trail_state_text(char *buf, size_t n)
{
    raw2_text t = { buf, 0, n };
    char line[700];
    struct raw2_mem m;
    extern void xbox_HeapStats(uint32_t *used, uint32_t *blocks, uint32_t *high);
    extern uint32_t xbox_ContiguousUsed(void);
    uint32_t used, blocks, high;
    unsigned i;
    LONG k;
    buf[0] = 0;
    raw2_trail_where_text(line, sizeof line);
    raw2_put(&t, "  %s\n", line[0] ? line : "before the first picture");
    if (S.state == 1) {
        const uint8_t *b = (const uint8_t *)S.setup;
        raw2_put(&t, "  match set-up:");
        for (i = 0; i < sizeof S.setup; i++)
            raw2_put(&t, " %02X", b[i]);
        raw2_put(&t, "\n");
    }
    raw2_put(&t, "  what runs %u, phase %u (for %.0f s), menu mode %u screen %u\n", S.state, S.phase, raw2_uptime() - S.phase_at, S.mode, S.screen);
    xbox_HeapStats(&used, &blocks, &high);
    raw2_put(&t, "  the game's memory: %.1f MB in %u blocks (at most %.1f), its video memory %.1f MB\n", used / 1048576.0, blocks, high / 1048576.0,
             xbox_ContiguousUsed() / 1048576.0);
    raw2_mem_stats_now(&m);
    raw2_mem_text(&m, line, sizeof line);
    {
        char *p = line, *e;
        for (; *p && (e = strchr(p, '\n')) != NULL; p = e + 1) {
            *e = 0;
            if (strncmp(p, "Game heaps", 10))
                raw2_put(&t, "  %s\n", p);
        }
    }
    raw2_put(&t, "  last buttons (seconds ago):");
    for (i = s_presses > 24 ? s_presses - 24 : 0; i < s_presses; i++)
        raw2_put(&t, " %s%s(%.1f)", s_press[i % PRESSES].port ? (const char *[]) { "", "P2:", "P3:", "P4:" }[s_press[i % PRESSES].port & 3] : "",
                 s_press[i % PRESSES].what, raw2_uptime() - s_press[i % PRESSES].at);
    raw2_put(&t, "\n  last files:\n");
    for (k = s_files > 12 ? s_files - 12 : 0; k < s_files; k++) {
        const int j = k % FILES;
        raw2_put(&t, "    %.1f s ago%s %s\n", raw2_uptime() - s_file[j].at, s_file[j].error ? " NOT OPENED" : "", s_file[j].name);
    }
}

/* ── RAW2_DUMP_AT=<s>[,<s>...]: the game's 64 MB as they are then (finding things) ── */

static DWORD WINAPI dump_thread(LPVOID arg)
{
    const char *e = getenv("RAW2_DUMP_AT"), *d = getenv("RAW2_SHOT_DIR");
    static char b[65536];
    (void)arg;
    raw2_faults_ignore(1);
    for (; e && *e; e = strchr(e, ',') ? strchr(e, ',') + 1 : NULL) {
        char p[MAX_PATH];
        FILE *f;
        uint32_t va, k;
        while (raw2_uptime() < atof(e))
            Sleep(10);
        sprintf_s(p, MAX_PATH, "%s_dump_%g.bin", d ? d : "game", atof(e));
        if (fopen_s(&f, p, "wb") || !f)
            continue;
        for (va = 0; va < 0x04000000u; va += sizeof b)
            for (k = 0; k < sizeof b; k += 4096) {
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), G(va + k), b, 4096, &got) || got != 4096)
                    memset(b, 0, 4096);
                fwrite(b, 1, 4096, f);
            }
        fclose(f);
        raw2_log("log", "the game's memory written to %s", p);
    }
    return 0;
}

static void on_setting(const char *section, const char *key, void *user)
{
    (void)user;
    raw2_trail("setting", "%s.%s = %s", section ? section : "", key ? key : "", section && key ? raw2_setting_str(section, key, "") : "");
}

void raw2_trail_start(void)
{
    HANDLE h;
    S.phase = 99;
    g_xbox_file_sink = on_file;
    raw2_setting_on_change(NULL, NULL, on_setting, NULL);
    if (!InterlockedExchange(&s_look_on, 1) && (h = CreateThread(NULL, 0, look_thread, NULL, 0, NULL)) != NULL)
        CloseHandle(h);
    if (getenv("RAW2_DUMP_AT") && (h = CreateThread(NULL, 0, dump_thread, NULL, 0, NULL)) != NULL)
        CloseHandle(h);
}
