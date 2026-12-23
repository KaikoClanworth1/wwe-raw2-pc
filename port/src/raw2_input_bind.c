/* Controls: actions and bindings, and the Xbox pad made from them.
 *
 * An action is an input of the Xbox pad. Each player has three sets of bindings: keyboard and mouse, controllers,
 * and sticks of an unknown layout (by button number). Only what differs from the defaults is in the settings:
 *   [controls] p2_pad = A=B, B=A        p1_keys = A=K+MouseRight, Start=P
 * raw2_input_binding_text and capture work on the kind of device the player is using now. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "raw2.h"
#include "raw2_input_priv.h"

#define GAME_DEADZONE 13107.0f      /* the game takes 40 % off each axis by itself (0x001519F0) */

enum {
    ACT_A, ACT_B, ACT_X, ACT_Y, ACT_BLACK, ACT_WHITE, ACT_LT, ACT_RT, ACT_START, ACT_BACK,
    ACT_DUP, ACT_DDOWN, ACT_DLEFT, ACT_DRIGHT,
    ACT_LS_UP, ACT_LS_DOWN, ACT_LS_LEFT, ACT_LS_RIGHT,
    ACT_RS_UP, ACT_RS_DOWN, ACT_RS_LEFT, ACT_RS_RIGHT,
    ACT_LSTICK, ACT_RSTICK, ACT_COUNT
};

/* what a controller binding can name: a button, a trigger or half a stick axis */
enum {
    PS_NONE,
    PS_BTN,                                 /* PS_BTN + HB_x */
    PS_LT = PS_BTN + HB_COUNT, PS_RT,
    PS_LS_UP, PS_LS_DOWN, PS_LS_LEFT, PS_LS_RIGHT,
    PS_RS_UP, PS_RS_DOWN, PS_RS_LEFT, PS_RS_RIGHT,
    PS_COUNT
};
static const char *const k_ps_names[PS_COUNT] = {           /* in the settings file */
    "None", "A", "B", "X", "Y", "LB", "RB", "Start", "Back", "L3", "R3",
    "DpadUp", "DpadDown", "DpadLeft", "DpadRight",
    "Guide", "Misc", "Paddle1", "Paddle2", "Paddle3", "Paddle4", "Touchpad",
    "LT", "RT", "LS-Up", "LS-Down", "LS-Left", "LS-Right", "RS-Up", "RS-Down", "RS-Left", "RS-Right",
};

/* Keyboard: the left hand moves (WASD) and has the shoulder buttons, the right hand has the four face buttons laid
 * out as on the pad (K bottom, L right, J left, I top). Mouse: see docs/controls.md. */
#define KEY_SLOTS 3
static const struct { const char *name, *label, *keys; int pad; } k_act[ACT_COUNT] = {
    { "A",            "A button",          "K+MouseRight",           PS_BTN + HB_A },
    { "B",            "B button",          "L+Space",                PS_BTN + HB_B },
    { "X",            "X button",          "J+MouseLeft",            PS_BTN + HB_X },
    { "Y",            "Y button",          "I+MouseMiddle",          PS_BTN + HB_Y },
    { "Black",        "Black button",      "O+Mouse5",               PS_BTN + HB_RB },
    { "White",        "White button",      "U+Mouse4",               PS_BTN + HB_LB },
    { "LeftTrigger",  "Left trigger",      "Q+LShift",               PS_LT },
    { "RightTrigger", "Right trigger",     "E",                      PS_RT },
    { "Start",        "Start",             "Enter+Escape",           PS_BTN + HB_START },
    { "Back",         "Back",              "Tab",                    PS_BTN + HB_BACK },
    { "DpadUp",       "D-pad up",          "Up+WheelUp",             PS_BTN + HB_UP },
    { "DpadDown",     "D-pad down",        "Down+WheelDown",         PS_BTN + HB_DOWN },
    { "DpadLeft",     "D-pad left",        "Left",                   PS_BTN + HB_LEFT },
    { "DpadRight",    "D-pad right",       "Right",                  PS_BTN + HB_RIGHT },
    { "LeftStickUp",     "Left stick up",     "W",                   PS_LS_UP },
    { "LeftStickDown",   "Left stick down",   "S",                   PS_LS_DOWN },
    { "LeftStickLeft",   "Left stick left",   "A",                   PS_LS_LEFT },
    { "LeftStickRight",  "Left stick right",  "D",                   PS_LS_RIGHT },
    { "RightStickUp",    "Right stick up",    "Num8",                PS_RS_UP },
    { "RightStickDown",  "Right stick down",  "Num2",                PS_RS_DOWN },
    { "RightStickLeft",  "Right stick left",  "Num4",                PS_RS_LEFT },
    { "RightStickRight", "Right stick right", "Num6",                PS_RS_RIGHT },
    { "LeftStickClick",  "Left stick click",  "C",                   PS_BTN + HB_L3 },
    { "RightStickClick", "Right stick click", "V",                   PS_BTN + HB_R3 },
};

static struct {
    volatile LONG loaded;
    int   rumble[RAW2_PORTS];
    float stick_dz;                 /* 0..0.9 of the PC stick's travel */
    int   trigger_dz;               /* 0..254 */
    int   menu_keys;
    int   key[RAW2_PORTS][ACT_COUNT][KEY_SLOTS];
    int   pad[RAW2_PORTS][2][ACT_COUNT];            /* IN_KIND_PAD, IN_KIND_STICK */
} C;

static const char *const k_set[IN_KINDS] = { "keys", "pad", "stick" };

/* ── the settings ── */

static void on_setting(const char *section, const char *key, void *user)
{
    (void)section; (void)key; (void)user;
    InterlockedExchange(&C.loaded, 0);              /* read again at the next poll */
}

static int find_act(const char *s)
{
    int a;
    for (a = 0; a < ACT_COUNT; a++)
        if (!_stricmp(s, k_act[a].name)) return a;
    return -1;
}

static int ps_code(const char *s)
{
    int i;
    for (i = 0; i < PS_COUNT; i++)
        if (!_stricmp(s, k_ps_names[i])) return i;
    return -1;
}

static void parse_keys(char *v, int *out)           /* "K+Space"; "Num+" is written NumPlus */
{
    char *tok, *ctx = NULL;
    int n = 0, c;
    memset(out, 0, KEY_SLOTS * sizeof *out);
    for (tok = strtok_s(v, "+", &ctx); tok && n < KEY_SLOTS; tok = strtok_s(NULL, "+", &ctx))
        if ((c = in_key_code(tok)) != 0)
            out[n++] = c;
}

static void defaults(int p, int kind)
{
    int a;
    for (a = 0; a < ACT_COUNT; a++)
        if (kind == IN_KIND_KEYS) {
            char b[64];
            strcpy_s(b, sizeof b, k_act[a].keys);
            parse_keys(b, C.key[p][a]);
        } else {
            C.pad[p][kind - 1][a] = k_act[a].pad;
        }
}

static void read_set(int p, int kind)
{
    char key[16], buf[1024], *tok, *ctx = NULL;
    sprintf_s(key, sizeof key, "p%d_%s", p + 1, k_set[kind]);
    strncpy_s(buf, sizeof buf, raw2_setting_str("controls", key, ""), _TRUNCATE);
    defaults(p, kind);
    for (tok = strtok_s(buf, ", ", &ctx); tok; tok = strtok_s(NULL, ", ", &ctx)) {
        char *eq = strchr(tok, '=');
        int a, v;
        if (!eq) continue;
        *eq++ = 0;
        if ((a = find_act(tok)) < 0) continue;
        if (kind == IN_KIND_KEYS) parse_keys(eq, C.key[p][a]);
        else if ((v = ps_code(eq)) >= 0) C.pad[p][kind - 1][a] = v;
    }
}

static void write_set(int p, int kind)
{
    char key[16], buf[1024] = "", one[96];
    int a, i;
    for (a = 0; a < ACT_COUNT; a++) {
        char v[80] = "";
        if (kind == IN_KIND_KEYS) {
            for (i = 0; i < KEY_SLOTS; i++)
                if (C.key[p][a][i]) {
                    if (v[0]) strcat_s(v, sizeof v, "+");
                    strcat_s(v, sizeof v, in_key_name(C.key[p][a][i]));
                }
            if (!strcmp(v, k_act[a].keys)) continue;
            if (!v[0]) strcpy_s(v, sizeof v, "None");
        } else {
            if (C.pad[p][kind - 1][a] == k_act[a].pad) continue;
            strcpy_s(v, sizeof v, k_ps_names[C.pad[p][kind - 1][a]]);
        }
        sprintf_s(one, sizeof one, "%s%s=%s", buf[0] ? ", " : "", k_act[a].name, v);
        strcat_s(buf, sizeof buf, one);
    }
    sprintf_s(key, sizeof key, "p%d_%s", p + 1, k_set[kind]);
    raw2_setting_set_str("controls", key, buf);
    InterlockedExchange(&C.loaded, 1);              /* our own change: C is right already */
}

void in_bind_load(void)
{
    static int registered;
    int p, k, v;
    if (InterlockedCompareExchange(&C.loaded, 1, 0))
        return;
    if (!registered) {
        registered = 1;
        raw2_setting_on_change("controls", NULL, on_setting, NULL);
    }
    /* 40 %, the console's own: the game takes 40 % off and calls what is left a push, however little (0x00151D00), so this
     * gives it the very values the Xbox pad gave. Up to 0.1.1 it was 15: a worn stick that rests a little off the middle kept
     * the wrestler moving, and half a push counted as 41 % instead of 17. (Measured in the game's memory, docs/controls.md.) */
    v = raw2_setting_int("controls", "stick_deadzone", 15);     /* the name up to 0.1.1: that version wrote its 15 into every file, so */
    v = raw2_setting_int("controls", "stick_zone", v == 15 ? 40 : v);       /* only another value there was somebody's choice */
    C.stick_dz = (float)(v < 0 ? 0 : v > 90 ? 90 : v) / 100.0f;
    v = raw2_setting_int("controls", "trigger_deadzone", 12);
    C.trigger_dz = v < 0 ? 0 : v > 90 ? 229 : v * 255 / 100;
    C.menu_keys = raw2_setting_int("controls", "keys_in_menus", 1) != 0;
    for (p = 0; p < RAW2_PORTS; p++) {
        char key[16];
        sprintf_s(key, sizeof key, "p%d_rumble", p + 1);
        v = raw2_setting_int("controls", key, 100);
        C.rumble[p] = !raw2_setting_int("controls", "rumble", 1) ? 0 : v < 0 ? 0 : v > 100 ? 100 : v;
        for (k = 0; k < IN_KINDS; k++)
            read_set(p, k);
    }
    in_dev_settings();
}

int in_bind_rumble(int port) { return C.rumble[port]; }

/* ── controller inputs ── */

static void stick_unit(int16_t x, int16_t y, float *ox, float *oy)      /* length 0..1 past the dead zone */
{
    float fx = (float)x / 32767.0f, fy = (float)y / 32767.0f;
    float m = sqrtf(fx * fx + fy * fy), n;
    if (m <= C.stick_dz || m <= 0.0001f) { *ox = *oy = 0.0f; return; }
    n = (m - C.stick_dz) / (1.0f - C.stick_dz);
    if (n > 1.0f) n = 1.0f;
    *ox = fx / m * n;
    *oy = fy / m * n;
}

static void sources(const in_host_pad *p, float *s)     /* every PS_* at once */
{
    float x, y;
    int b;
    memset(s, 0, PS_COUNT * sizeof *s);
    for (b = 0; b < HB_COUNT; b++)
        if (p->buttons >> b & 1) s[PS_BTN + b] = 1.0f;
    if (p->lt > C.trigger_dz) s[PS_LT] = (float)(p->lt - C.trigger_dz) / (float)(255 - C.trigger_dz);
    if (p->rt > C.trigger_dz) s[PS_RT] = (float)(p->rt - C.trigger_dz) / (float)(255 - C.trigger_dz);
    stick_unit(p->lx, p->ly, &x, &y);
    if (y > 0) s[PS_LS_UP] = y; else s[PS_LS_DOWN] = -y;
    if (x > 0) s[PS_LS_RIGHT] = x; else s[PS_LS_LEFT] = -x;
    stick_unit(p->rx, p->ry, &x, &y);
    if (y > 0) s[PS_RS_UP] = y; else s[PS_RS_DOWN] = -y;
    if (x > 0) s[PS_RS_RIGHT] = x; else s[PS_RS_LEFT] = -x;
}

/* The game takes its dead zone out of each axis by itself, so each axis starts just past it: the smallest push that
 * stick_deadzone lets through counts, in its true direction, and the diagonals reach the corner as the Xbox pad's gate gives. */
static int16_t axis_out(float v)
{
    float a = fabsf(v), r;
    if (a < 0.02f) return 0;
    r = GAME_DEADZONE + (a > 1.0f ? 1.0f : a) * (32767.0f - GAME_DEADZONE);
    return (int16_t)(v < 0.0f ? -r : r);
}

static void stick_out(float x, float y, int16_t *ox, int16_t *oy)
{
    float m = sqrtf(x * x + y * y), hi = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
    if (m < 0.001f) { *ox = *oy = 0; return; }
    x *= m / hi; y *= m / hi;                   /* circle to square */
    *ox = axis_out(x);
    *oy = axis_out(y);
}

/* ── keys and mouse buttons ── */

static int s_script_key[16], s_script_nkey;     /* held by a test script: no focus needed */
static int s_wheel_pending, s_wheel_dir;
static double s_wheel_until;

void in_bind_script_keys(const int *code, int n)
{
    s_script_nkey = n > 16 ? 16 : n;
    memcpy(s_script_key, code, (size_t)s_script_nkey * sizeof *code);
}

void in_bind_wheel(int notches) { s_wheel_pending += notches; }

static void wheel_step(void)                    /* a notch is a short press and a short rest */
{
    double t = in_now();
    if (t < s_wheel_until)
        return;
    if (s_wheel_dir) {
        s_wheel_dir = 0;
        s_wheel_until = t + 35.0;
    } else if (s_wheel_pending) {
        s_wheel_dir = s_wheel_pending > 0 ? 1 : -1;
        s_wheel_pending = s_wheel_pending > 8 ? 8 : s_wheel_pending < -8 ? -8 : s_wheel_pending;
        s_wheel_pending -= s_wheel_dir;
        s_wheel_until = t + 50.0;
    }
}

static int key_on(int code, int hw)
{
    int i;
    if (!code) return 0;
    for (i = 0; i < s_script_nkey; i++)
        if (s_script_key[i] == code) return 1;
    if (!hw) return 0;
    if (code == IN_KEY_WHEEL_UP)   return s_wheel_dir > 0;
    if (code == IN_KEY_WHEEL_DOWN) return s_wheel_dir < 0;
    return in_key_down(code);
}

static int key_any(int hw)
{
    if (s_script_nkey) return s_script_key[0];
    if (!hw) return 0;
    if (s_wheel_dir) return s_wheel_dir > 0 ? IN_KEY_WHEEL_UP : IN_KEY_WHEEL_DOWN;
    return in_key_any_down();
}

/* In the menus a few keys mean what a PC player expects, whatever they are in a match: Enter, Space and the left
 * mouse button are A; Escape, Backspace and the right mouse button are B; the wheel moves up and down. A key that is
 * down while the game goes into a menu or out of one does nothing until it is let go. */
#define MENU_KEYS 8
static const struct { int code, act; } k_menu[MENU_KEYS] = {
    { VK_RETURN, ACT_A }, { VK_SPACE, ACT_A }, { VK_LBUTTON, ACT_A },
    { VK_ESCAPE, ACT_B }, { VK_BACK, ACT_B }, { VK_RBUTTON, ACT_B },
    { IN_KEY_WHEEL_UP, ACT_DUP }, { IN_KEY_WHEEL_DOWN, ACT_DDOWN },
};
static int s_menu_mode, s_menu_blocked[MENU_KEYS];
static int s_typing;
void raw2_input_typing(int on) { s_typing = on; }

static int key_sig(const int *list, int n) { int i, s = 0; for (i = 0; i < n; i++) s += list[i]; return s; }

static void keys_to_actions(int port, float *v, int hw)
{
    int down[MENU_KEYS], menu = 0, a, i, k;
    if (s_typing) {                             /* a text is being written: letters are letters */
        static const struct { int code, act; } k[] = { { VK_RETURN, ACT_A }, { VK_ESCAPE, ACT_B }, { VK_UP, ACT_DUP }, { VK_DOWN, ACT_DDOWN } };
        for (i = 0; i < 4; i++)
            if (key_on(k[i].code, hw)) v[k[i].act] = 1.0f;
        return;
    }
    if (C.menu_keys) menu = raw2_input__in_menu();
    if (!menu != !s_menu_mode) {
        s_menu_mode = menu;
        for (i = 0; i < MENU_KEYS; i++)
            s_menu_blocked[i] = key_on(k_menu[i].code, hw);
    }
    for (i = 0; i < MENU_KEYS; i++) {
        down[i] = key_on(k_menu[i].code, hw);
        if (!down[i]) s_menu_blocked[i] = 0;
    }
    for (a = 0; a < ACT_COUNT; a++)
        for (k = 0; k < KEY_SLOTS; k++) {
            int c = C.key[port][a][k];
            for (i = 0; i < MENU_KEYS && c; i++)
                if (c == k_menu[i].code && (menu || s_menu_blocked[i])) c = 0;
            if (key_on(c, hw)) v[a] = 1.0f;
        }
    for (i = 0; menu && i < MENU_KEYS; i++)
        if (down[i] && !s_menu_blocked[i]) {
            v[k_menu[i].act] = 1.0f;
            if (menu == 2 && k_menu[i].act == ACT_A) v[ACT_START] = 1.0f;      /* "Press START" */
        }
}

/* ── the device each player is on ── */

/* A player's controller and, for one of them, the keyboard and mouse both play at all times. Which of the two was
 * touched last decides the button pictures and what the Controls page shows: a new button, trigger or stick push,
 * a new key or click. Something held or drifting does not count, and a change is followed by a short wait. */
static struct { int use; uint32_t buttons; int hot[4]; int keysig; double t; } U[RAW2_PORTS];   /* use: 0 unknown, 1 pad, 2 keys */
static uint32_t s_use_changes;
static int s_last_port;                         /* who touched something last: the menus' pictures are theirs */

static void use_set(int port, int use, const char *why)
{
    in_dev *d = in_dev_of(port);
    if (U[port].use == use || (U[port].use && in_now() - U[port].t < 300.0 && in_now() >= U[port].t))
        return;
    U[port].use = use;
    U[port].t = in_now();
    s_use_changes++;
    IN_LOG("player %d is on %s (%s)", port + 1, use == 1 ? (d ? d->name : "a controller") : "keyboard and mouse", why);
}

static void use_look(int port, const in_dev *d, int sig, int keys)
{
    if (!U[port].use)
        use_set(port, d ? 1 : 2, "at the start");
    if (d) {
        const in_host_pad *p = &d->pad;
        int m[4], i, on = 0;
        m[0] = (int)sqrtf((float)p->lx * p->lx + (float)p->ly * p->ly) >> 7;
        m[1] = (int)sqrtf((float)p->rx * p->rx + (float)p->ry * p->ry) >> 7;
        m[2] = p->lt; m[3] = p->rt;
        for (i = 0; i < 4; i++)
            if (!U[port].hot[i] && m[i] > 128) on = U[port].hot[i] = 1;
            else if (m[i] < 70) U[port].hot[i] = 0;
        if (p->buttons & ~U[port].buttons) on = 1;
        U[port].buttons = p->buttons;
        if (on) { s_last_port = port; use_set(port, 1, "a button"); }
    }
    if (keys) {
        if (sig && sig != U[port].keysig) { s_last_port = port; use_set(port, 2, "a key"); }
        U[port].keysig = sig;
    }
}

int in_bind_in_use_pad(int port) { return U[port].use != 2; }

void in_bind_unplugged(int port)
{
    U[port].t = -1000.0;
    U[port].use = 0;
    U[port].buttons = 0;
}

uint32_t raw2_input__device_changes(void) { return s_use_changes; }

int raw2_input_glyph_set(int port)
{
    in_dev *d;
    int r;
    in_lock();
    d = port >= 0 && port < RAW2_PORTS ? in_dev_of(port) : NULL;
    r = port < 0 || port >= RAW2_PORTS ? RAW2_GLYPHS_XBOX
      : U[port].use == 2 || (!d && port == in_dev_keyboard_port()) ? RAW2_GLYPHS_KEYS
      : !d ? RAW2_GLYPHS_XBOX : d->family == IN_FAM_PS ? RAW2_GLYPHS_PS : d->family == IN_FAM_SWITCH ? RAW2_GLYPHS_SWITCH
      : d->family == IN_FAM_GENERIC ? RAW2_GLYPHS_STICK : RAW2_GLYPHS_XBOX;
    in_unlock();
    return r;
}

/* ── the pad ── */

/* How far the sticks are off the middle a while after a controller came: a worn one shows in a player's log. */
static void log_rest(int port, const in_dev *d)
{
    static struct { const in_dev *d; double t; int said; } R[RAW2_PORTS];
    const in_host_pad *p = &d->pad;
    if (R[port].d != d) { R[port].d = d; R[port].t = in_now(); R[port].said = 0; }
    if (R[port].said || in_now() - R[port].t < 3000.0) return;
    R[port].said = 1;
    IN_LOG("player %d: sticks off the middle 3 s after it was plugged in: left %d%%, right %d%% (dead zone %d%%)", port + 1,
           (int)(sqrtf((float)p->lx * p->lx + (float)p->ly * p->ly) / 327.67f), (int)(sqrtf((float)p->rx * p->rx + (float)p->ry * p->ry) / 327.67f),
           (int)(C.stick_dz * 100.0f + 0.5f));
}

void in_bind_pad(int port, raw2_pad *g, int pads, int keys)
{
    static const struct { int act; uint16_t btn; } dig[] = {
        { ACT_START, RAW2_BTN_START }, { ACT_BACK, RAW2_BTN_BACK }, { ACT_DUP, RAW2_BTN_UP }, { ACT_DDOWN, RAW2_BTN_DOWN },
        { ACT_DLEFT, RAW2_BTN_LEFT }, { ACT_DRIGHT, RAW2_BTN_RIGHT }, { ACT_LSTICK, RAW2_BTN_LSTICK }, { ACT_RSTICK, RAW2_BTN_RSTICK },
    };
    float v[ACT_COUNT], s[PS_COUNT];
    in_dev *d = pads ? in_dev_of(port) : NULL;
    int a, kb = port == in_dev_keyboard_port() && (keys || in_test_run());

    memset(v, 0, sizeof v);
    if (d) {
        const int *b = C.pad[port][d->mapped ? 0 : 1];
        sources(&d->pad, s);
        log_rest(port, d);
        for (a = 0; a < ACT_COUNT; a++)
            v[a] = s[b[a]];
    }
    if (kb) {
        if (keys) wheel_step();
        keys_to_actions(port, v, keys);
    }
    if (pads || kb)
        use_look(port, d, kb ? (s_script_nkey ? key_sig(s_script_key, s_script_nkey) : key_any(keys)) : 0, kb);
    for (a = 0; a < (int)(sizeof dig / sizeof dig[0]); a++)
        if (v[dig[a].act] >= 0.5f) g->buttons |= dig[a].btn;
    for (a = 0; a < 8; a++) {                   /* ACT_A..ACT_RT are analog[0..7] in order */
        float f = v[a] * 255.0f + 0.5f;
        g->analog[a] = (uint8_t)(f > 255.0f ? 255.0f : f);
    }
    stick_out(v[ACT_LS_RIGHT] - v[ACT_LS_LEFT], v[ACT_LS_UP] - v[ACT_LS_DOWN], &g->lx, &g->ly);
    stick_out(v[ACT_RS_RIGHT] - v[ACT_RS_LEFT], v[ACT_RS_UP] - v[ACT_RS_DOWN], &g->rx, &g->ry);
}

void in_bind_reboot(void)
{
    memset(s_menu_blocked, 0, sizeof s_menu_blocked);
    s_menu_mode = s_wheel_pending = s_wheel_dir = s_script_nkey = 0;
}

/* ── choosing a binding ── */

static struct { int on, release, port, act, armed, result; double t0; char msg[96]; } K;

static int kind_now(int port)
{
    in_dev *d = in_dev_of(port);
    if (port == in_dev_keyboard_port() && (!d || U[port].use == 2)) return IN_KIND_KEYS;
    return d && !d->mapped ? IN_KIND_STICK : IN_KIND_PAD;
}

static const char *pad_text(int family, int code)
{
    static const char *const ps[] = { "Cross", "Circle", "Square", "Triangle", "L1", "R1", "Options", "Create", "L3", "R3" };
    static const char *const sw[] = { "B", "A", "Y", "X", "L", "R", "+", "-", "L stick click", "R stick click" };
    static const char *const xb[] = { "A", "B", "X", "Y", "LB", "RB", "Menu", "View", "L stick click", "R stick click" };
    static const char *const rest[] = { "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Guide", "Extra button",
        "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4", "Touchpad" };
    static const char *const ax[] = { "L stick up", "L stick down", "L stick left", "L stick right",
        "R stick up", "R stick down", "R stick left", "R stick right" };
    static const char *const num[] = { "Button 1", "Button 2", "Button 3", "Button 4", "Button 5", "Button 6", "Button 10", "Button 9", "Button 11", "Button 12" };
    static const char *const numx[] = { "Button 13", "Button 14", "Button 15", "Button 16", "Button 17", "Button 18", "Button 19" };
    if (code <= PS_NONE || code >= PS_COUNT) return "";
    if (code >= PS_LS_UP) return ax[code - PS_LS_UP];
    if (code >= PS_LT) {
        int r = code - PS_LT;
        return family == IN_FAM_PS ? (r ? "R2" : "L2") : family == IN_FAM_SWITCH ? (r ? "ZR" : "ZL")
             : family == IN_FAM_GENERIC ? (r ? "Button 8" : "Button 7") : (r ? "RT" : "LT");
    }
    code -= PS_BTN;
    if (code < HB_UP) return (family == IN_FAM_PS ? ps : family == IN_FAM_SWITCH ? sw : family == IN_FAM_GENERIC ? num : xb)[code];
    if (family == IN_FAM_GENERIC && code >= HB_GUIDE) return numx[code - HB_GUIDE];
    return rest[code - HB_UP];
}

static const char *key_text(int code)           /* as a player reads it */
{
    static const struct { const char *n, *t; } t[] = {
        { "MouseLeft", "Left click" }, { "MouseRight", "Right click" }, { "MouseMiddle", "Middle click" }, { "Mouse4", "Mouse 4" },
        { "Mouse5", "Mouse 5" }, { "WheelUp", "Wheel up" }, { "WheelDown", "Wheel down" }, { "LShift", "Left Shift" }, { "RShift", "Right Shift" },
        { "LCtrl", "Left Ctrl" }, { "RCtrl", "Right Ctrl" }, { "LAlt", "Left Alt" }, { "RAlt", "Right Alt" }, { "Comma", "," },
        { "PageUp", "Page Up" }, { "PageDown", "Page Down" }, { "CapsLock", "Caps Lock" }, { "NumPlus", "Num +" },
    };
    const char *n = in_key_name(code);
    int i;
    for (i = 0; i < (int)(sizeof t / sizeof t[0]); i++)
        if (!strcmp(n, t[i].n)) return t[i].t;
    return n;
}

static int capture_code(int *kind, int hw)      /* what is down now: a key or a controller input; -1 Escape */
{
    in_dev *d = in_dev_of(K.port);
    float s[PS_COUNT];
    int i, c = key_any(hw);
    if (c == VK_ESCAPE) return -1;
    if (c && K.port == in_dev_keyboard_port()) { *kind = IN_KIND_KEYS; return c; }
    if (d) {
        sources(&d->pad, s);
        for (i = PS_BTN; i < PS_COUNT; i++)
            if (s[i] > 0.6f) { *kind = d->mapped ? IN_KIND_PAD : IN_KIND_STICK; return i; }
    }
    return 0;
}

static void bind(int port, int kind, int act, int code)
{
    int a, k;
    K.msg[0] = 0;
    if (kind == IN_KIND_KEYS) {
        int old[KEY_SLOTS];
        memcpy(old, C.key[port][act], sizeof old);
        for (a = 0; a < ACT_COUNT; a++)
            for (k = 0; a != act && k < KEY_SLOTS; k++)
                if (C.key[port][a][k] == code) {    /* it did something else: that gets this action's old key */
                    C.key[port][a][k] = old[0];
                    sprintf_s(K.msg, sizeof K.msg, "%s is now %s", k_act[a].label, old[0] ? key_text(old[0]) : "empty");
                }
        memset(C.key[port][act], 0, sizeof old);
        C.key[port][act][0] = code;
    } else {
        int *b = C.pad[port][kind - 1], old = b[act];
        in_dev *d = in_dev_of(port);
        for (a = 0; a < ACT_COUNT; a++)
            if (a != act && b[a] == code) {
                b[a] = old;
                sprintf_s(K.msg, sizeof K.msg, "%s is now %s", k_act[a].label, old ? pad_text(d ? d->family : 0, old) : "empty");
            }
        b[act] = code;
    }
    write_set(port, kind);
    IN_LOG("player %d, %s: %s bound%s%s", port + 1, k_set[kind], k_act[act].name, K.msg[0] ? "; " : "", K.msg);
}

/* Once a read of port 1, with the devices fresh. */
int in_bind_capture_step(void)
{
    int kind = 0, code, hw = in_focused();
    if (!K.on && !K.release)
        return 0;
    code = capture_code(&kind, hw);
    if (K.release && !K.on) {                   /* the press that was taken: the game never sees it */
        if (!code) K.release = 0;
        return 1;
    }
    if (in_now() - K.t0 > 8000.0) {
        K.on = 0; K.result = -1;
        return 0;
    }
    if (!K.armed) { K.armed = !code; return 1; }    /* first let go of what opened this */
    if (!code) return 1;
    K.on = 0; K.release = 1;
    if (code < 0) { K.result = -1; return 1; }
    bind(K.port, kind, K.act, code);
    K.result = 1;
    return 1;
}

int raw2_input_action_count(void) { return ACT_COUNT; }
const char *raw2_input_action_name(int a) { return a >= 0 && a < ACT_COUNT ? k_act[a].label : ""; }
const char *raw2_input_action_label(int a) { return raw2_input_action_name(a); }

void raw2_input_binding_text(int player, int a, char *out, int n)
{
    int p = player - 1, k, kind;
    if (n <= 0) return;
    out[0] = 0;
    if (p < 0 || p >= RAW2_PORTS || a < 0 || a >= ACT_COUNT) return;
    in_lock();
    in_bind_load();
    in_dev_refresh();
    kind = kind_now(p);
    if (kind == IN_KIND_KEYS) {
        for (k = 0; k < KEY_SLOTS; k++)
            if (C.key[p][a][k]) {
                if (out[0]) strncat_s(out, (size_t)n, " / ", _TRUNCATE);
                strncat_s(out, (size_t)n, key_text(C.key[p][a][k]), _TRUNCATE);
            }
    } else {
        in_dev *d = in_dev_of(p);
        strncpy_s(out, (size_t)n, pad_text(d ? d->family : IN_FAM_XBOX, C.pad[p][kind - 1][a]), _TRUNCATE);
    }
    in_unlock();
}

void raw2_input_capture_begin(int player, int a)
{
    if (player < 1 || player > RAW2_PORTS || a < 0 || a >= ACT_COUNT) return;
    in_lock();
    in_bind_load();
    memset(&K, 0, sizeof K);
    K.port = player - 1; K.act = a; K.t0 = in_now(); K.on = 1;
    s_wheel_pending = 0;
    in_unlock();
}

int raw2_input_capture_poll(void)
{
    int r;
    in_lock();
    if (K.on && in_now() - K.t0 > 8500.0) { K.on = 0; K.result = -1; }
    r = K.on ? 0 : K.result;
    in_unlock();
    return r;
}

const char *raw2_input_capture_message(void) { return K.msg; }

void raw2_input_capture_cancel(void)
{
    in_lock();
    if (K.on) { K.on = 0; K.result = -1; }
    in_unlock();
}

void raw2_input_binding_clear(int player, int a)
{
    int p = player - 1, kind;
    if (p < 0 || p >= RAW2_PORTS || a < 0 || a >= ACT_COUNT) return;
    in_lock();
    in_bind_load();
    kind = kind_now(p);
    if (kind == IN_KIND_KEYS) memset(C.key[p][a], 0, sizeof C.key[p][a]);
    else C.pad[p][kind - 1][a] = PS_NONE;
    write_set(p, kind);
    in_unlock();
    raw2_settings_save();
}

void raw2_input_bindings_reset(int player)      /* of the device the player is on */
{
    int p = player - 1, kind;
    if (p < 0 || p >= RAW2_PORTS) return;
    in_lock();
    in_bind_load();
    kind = kind_now(p);
    defaults(p, kind);
    write_set(p, kind);
    in_unlock();
    raw2_settings_save();
    IN_LOG("player %d, %s: defaults", player, k_set[kind]);
}

/* For the button pictures: the set that suits a player, and what each action is on (a key,
 * or 1 + HB_* and on as in k_ps_names). In the menus the menu keys are shown. */
int raw2_input__look(int port, int *code, int n)         /* port -1: whoever touched something last */
{
    int a, p, kind, set;
    in_lock();
    in_bind_load();
    p = port < 0 || port >= RAW2_PORTS ? s_last_port : port;
    set = raw2_input_glyph_set(p);
    kind = set == RAW2_GLYPHS_KEYS ? IN_KIND_KEYS : set == RAW2_GLYPHS_STICK ? IN_KIND_STICK : IN_KIND_PAD;
    for (a = 0; a < n && a < ACT_COUNT; a++)
        code[a] = kind == IN_KIND_KEYS ? C.key[p][a][0] : C.pad[p][kind - 1][a];
    if (kind == IN_KIND_KEYS && C.menu_keys && raw2_input__in_menu()) {
        code[ACT_A] = VK_RETURN;
        code[ACT_B] = VK_ESCAPE;
    }
    in_unlock();
    return set;
}
