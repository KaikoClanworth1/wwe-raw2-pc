/* raw2_input_test.exe - the controls layer without the game and without any real device.
 *   bash port/tools/build.sh raw2_input_test && port/build/raw2_input_test.exe
 * Made-up controllers (SDL's virtual joysticks) are plugged in, pulled out and pressed by pad scripts, and what the
 * game would read is looked at. Settings go to a scratch file, so "kept after a restart" is tested too
 * (the program starts itself a second time). Exit code: the number of failures. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "raw2.h"
#include "raw2_input_priv.h"

void raw2_test_mark(const char *name) { (void)name; }      /* (the log's, in the game) */
static int s_match, s_fail, s_n;
int raw2_native_in_match(void) { return s_match; }
int raw2_input__in_menu(void) { return !s_match; }
void raw2_log(const char *area, const char *fmt, ...) { (void)area; (void)fmt; }

#define CHECK(c, ...) do { s_n++; if (!(c)) { s_fail++; printf("FAILED line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

void raw2_on_quit(void (*fn)(void)) { (void)fn; }

static raw2_pad G[4];
static uint32_t run(const char *script, int ms)         /* plays a script from its start, reading as the game does */
{
    static raw2_pad ever[4];
    DWORD t0 = GetTickCount();
    uint32_t m = 0;
    int p, a;
    raw2_input_script_load_text(script);
    memset(ever, 0, sizeof ever);
    while (GetTickCount() - t0 < (DWORD)ms) {
        m = raw2_input_connected();
        for (p = 0; p < 4; p++) {
            raw2_pad g;
            raw2_input_poll(p, &g);
            ever[p].buttons |= g.buttons;
            for (a = 0; a < 8; a++) if (g.analog[a] > ever[p].analog[a]) ever[p].analog[a] = g.analog[a];
            if (abs(g.lx) > abs(ever[p].lx)) ever[p].lx = g.lx;
            if (abs(g.ly) > abs(ever[p].ly)) ever[p].ly = g.ly;
            if (abs(g.rx) > abs(ever[p].rx)) ever[p].rx = g.rx;
        }
        Sleep(8);
    }
    memcpy(G, ever, sizeof G);
    return m;
}

static const char *text(int player, const char *action)
{
    static char b[64];
    int a;
    for (a = 0; a < raw2_input_action_count(); a++)
        if (!strcmp(raw2_input_action_name(a), action)) raw2_input_binding_text(player, a, b, sizeof b);
    return b;
}

static int act(const char *action)
{
    int a;
    for (a = 0; a < raw2_input_action_count() && strcmp(raw2_input_action_name(a), action); a++) ;
    return a;
}

int main(int argc, char **argv)
{
    raw2_input_device d[16];
    uint32_t m;
    int n, i;
    char path[MAX_PATH];
    LARGE_INTEGER f, a, b;

    if (argc < 2) {
        GetTempPathA(MAX_PATH, path);
        strcat_s(path, sizeof path, "raw2_input_test.ini");
        DeleteFileA(path);
        SetEnvironmentVariableA("RAW2_SETTINGS_INI", path);
        _putenv_s("RAW2_SETTINGS_INI", path);
    }
    _putenv_s("RAW2_NO_WINDOW", "1");
    s_match = 1;

    if (argc > 1) {                             /* the second start: what was chosen is still so */
        m = run("0 d1 plug=xbox;0.1 d2 plug=ps;0.2 d3 plug=xbox;0.8 d2 B for 0.2;0.8 K:M for 0.2", 1300);
        CHECK(!strcmp(raw2_input_assigned(3), "054c:0ce6"), "player 3's choice: %s", raw2_input_assigned(3));
        CHECK(G[2].analog[RAW2_AN_A] == 255 && !G[2].analog[RAW2_AN_B], "player 3: Circle is A after the restart");
        CHECK(G[0].analog[RAW2_AN_X] == 255, "player 1: M is X after the restart");
        printf("after a restart: %d checks, %d failed\n", s_n, s_fail);
        return s_fail;
    }

    m = run("0.2 K:J for 0.2;0.3 d1 A", 700);   /* (d1 only so that SDL starts) */
    CHECK(m == 1, "nothing plugged in: player 1 alone (the keyboard), mask %X", m);
    CHECK(G[0].analog[RAW2_AN_X] == 255, "the keyboard works");
    CHECK(raw2_input_glyph_set(0) == RAW2_GLYPHS_KEYS, "pictures: keys");

    m = run("0 d1 plug=xbox;0.5 d1 A for 0.2", 900);
    CHECK(m == 1 && G[0].analog[RAW2_AN_A] == 255, "a controller plugged in later is player 1's, mask %X", m);
    CHECK(raw2_input_glyph_set(0) == RAW2_GLYPHS_XBOX, "pictures: Xbox");

    m = run("0 d2 plug=ps;0.1 d3 plug=xbox;0.2 d4 plug=stick;0.8 d2 LSR for 0.2;0.8 d3 B for 0.2;1.1 d4 A for 0.2;1.5 d4 Y for 0.2", 1900);
    CHECK(m == 0xF, "four controllers, mask %X", m);
    CHECK(G[1].lx > 30000 && !G[0].lx && !G[2].lx, "player 2's stick moves player 2 alone");
    CHECK(G[2].analog[RAW2_AN_B] == 255 && !G[1].analog[RAW2_AN_B], "player 3's B");
    CHECK(G[3].analog[RAW2_AN_Y] == 255, "the unknown stick joins when touched, as player 4");
    CHECK(raw2_input_glyph_set(1) == RAW2_GLYPHS_PS && raw2_input_glyph_set(3) == RAW2_GLYPHS_STICK, "pictures: PlayStation, numbers");
    /* a worn stick does not move anybody; a real push does, in its own direction, and all the way is all the way */
    m = run("0.1 d1 LS=0.3,0.15 for 0.3;0.1 d2 RS=-0.38,0 for 0.3", 500);
    CHECK(!G[0].lx && !G[0].ly && !G[1].rx, "a stick resting a third off the middle is no push: %d %d %d", G[0].lx, G[0].ly, G[1].rx);
    m = run("0.1 d1 LS=0.5,0 for 0.3", 500);
    CHECK(G[0].lx > 13107 && G[0].lx < 24000 && !G[0].ly, "half way is a push: %d %d", G[0].lx, G[0].ly);
    m = run("0.1 d1 LS=0.8,0.8 for 0.3", 500);
    CHECK(G[0].lx > 32000 && G[0].ly > 32000, "a full diagonal reaches the corner: %d %d", G[0].lx, G[0].ly);
    raw2_setting_set_int("controls", "stick_zone", 25);
    m = run("0.1 d1 LS=0.3,0 for 0.3", 500);
    CHECK(G[0].lx > 13107, "with the zone at 25 %% it is one: %d", G[0].lx);
    raw2_setting_set_int("controls", "stick_zone", 40);
    /* an old pad whose trigger reports for the first time later on: not a stick held over */
    m = run("0.1 d4 LS=-1,0 for 0.4", 600);
    CHECK(!G[3].lx, "an axis that jumps to its end out of nowhere is left out: %d", G[3].lx);
    m = run("0.1 d4 LS=-1,0 for 0.3", 500);
    CHECK(G[3].lx < -32000, "once it was in the middle it counts: %d", G[3].lx);
    n = raw2_input_devices(d, 16);
    CHECK(n == 5 && !strcmp(d[0].id, "keyboard") && d[0].player == 1, "five devices, the keyboard first: %d", n);
    for (i = 0; i < n; i++) printf("  %-18s %-36s %-12s player %d\n", d[i].id, d[i].name, d[i].kind, d[i].player);
    CHECK(strcmp(d[1].id, d[3].id) && strstr(d[3].name, "(2)"), "two equal controllers are told apart: %s, %s", d[1].id, d[3].id);

    m = run("0 d1 unplug;0.5 d1 plug=xbox;1.0 d1 X for 0.2", 1500);
    CHECK(m == 0xF && G[0].analog[RAW2_AN_X] == 255, "pulled out and back: the same player again");
    m = run("0 d2 unplug", 400);
    CHECK(m == 0xD, "player 2's controller gone: the port is empty, mask %X", m);
    m = run("0 d2 plug=ps", 500);
    CHECK(m == 0xF, "and back, mask %X", m);

    raw2_input_assign(3, "054c:0ce6");          /* player 3 wants the DualSense */
    m = run("0.1 d2 A for 0.2", 500);
    CHECK(G[2].analog[RAW2_AN_A] == 255 && !G[1].analog[RAW2_AN_A], "player 3 has the DualSense now");
    CHECK(m == 0xF, "player 2 was given the free one, mask %X", m);
    raw2_input_assign(2, "keyboard");
    m = run("0.1 K:J for 0.2;0.1 d1 A for 0.2", 500);
    CHECK(G[1].analog[RAW2_AN_X] == 255 && !G[0].analog[RAW2_AN_X] && G[0].analog[RAW2_AN_A] == 255, "the keyboard is player 2's, player 1 keeps the pad");
    raw2_input_assign(4, "none");
    m = run("0.1 d4 A", 300);
    CHECK(m == 7, "player 4: nothing, mask %X", m);
    raw2_input_assign(1, "keyboard");           /* and back to player 1; player 2 is automatic again */
    CHECK(!strcmp(raw2_input_assigned(2), "auto"), "player 2 goes back to auto: %s", raw2_input_assigned(2));
    raw2_input_assign(1, "auto");

    /* bindings: player 3's Circle becomes A (and Cross B); player 1's M becomes X */
    run("0 d2 A for 0.1", 400);
    CHECK(!strcmp(text(3, "A button"), "Cross"), "player 3's A: %s", text(3, "A button"));
    raw2_input_capture_begin(3, act("A button"));
    run("0.1 d2 B for 0.2", 600);
    CHECK(raw2_input_capture_poll() == 1 && !strcmp(text(3, "A button"), "Circle") && !strcmp(text(3, "B button"), "Cross"),
          "capture: %d, A is %s, %s", raw2_input_capture_poll(), text(3, "A button"), raw2_input_capture_message());
    CHECK(!G[2].analog[RAW2_AN_B], "the game does not see the press that was taken");
    run("0.1 d2 B for 0.2", 500);
    CHECK(G[2].analog[RAW2_AN_A] == 255, "Circle is A now");
    run("0 K:K for 0.1", 400);
    raw2_input_capture_begin(1, act("X button"));
    run("0.1 K:M for 0.2", 600);
    CHECK(raw2_input_capture_poll() == 1 && !strcmp(text(1, "X button"), "M"), "player 1's X: %s", text(1, "X button"));
    raw2_input_capture_begin(1, act("X button"));
    run("0.1 K:Escape for 0.2", 600);
    CHECK(raw2_input_capture_poll() == -1 && !strcmp(text(1, "X button"), "M"), "Escape leaves it");

    {                                           /* what it costs: 300 frames, 16 ms apart, four players */
        FILETIME c, e, k0, u0, k1, u1;
        double us = 0, cpu;
        QueryPerformanceFrequency(&f);
        GetProcessTimes(GetCurrentProcess(), &c, &e, &k0, &u0);
        for (i = 0; i < 300; i++) {
            raw2_pad g;
            int p;
            QueryPerformanceCounter(&a);
            raw2_input_connected();
            for (p = 0; p < 4; p++) raw2_input_poll(p, &g);
            QueryPerformanceCounter(&b);
            us += (double)(b.QuadPart - a.QuadPart) * 1e6 / (double)f.QuadPart;
            Sleep(16);
        }
        GetProcessTimes(GetCurrentProcess(), &c, &e, &k1, &u1);
        cpu = (double)(*(LONGLONG *)&k1 - *(LONGLONG *)&k0 + *(LONGLONG *)&u1 - *(LONGLONG *)&u0) / 10.0 / 300.0;
        printf("a frame: %.1f microseconds of the game's thread, %.0f of the processor in all (with SDL's thread)\n", us / 300.0, cpu);
    }
    raw2_settings_save();
    printf("%d checks, %d failed\n", s_n, s_fail);
    GetModuleFileNameA(NULL, path, MAX_PATH);
    fflush(stdout);
    {
        char cmd[MAX_PATH + 16];
        sprintf_s(cmd, sizeof cmd, "\"\"%s\" again\"", path);
        s_fail += system(cmd);
    }
    return s_fail;
}
