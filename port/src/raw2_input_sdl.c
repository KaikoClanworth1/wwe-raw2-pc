/* Controls: every controller, through SDL3 (Xbox, DualSense, DualShock, Switch, and old DirectInput pads and
 * sticks). SDL keeps its own drivers (XInput, GameInput, HID, DirectInput) from showing one pad twice, names each
 * one, and tells when one is plugged in or pulled out.
 *
 * SDL3.dll is loaded at run time and only the functions below are used, declared here by hand: the build needs no
 * SDL headers. Without the DLL the XInput file (raw2_input_xinput.c) takes over.
 *
 * SDL lives on its own thread: it pumps SDL, and keeps a copy of every pad. The game's thread only reads the copy.
 *
 * Two things beside that:
 *  - a watch on Windows' own list of game controllers (the list only, never their input). A controller that Windows
 *    has and SDL does not show within three seconds, while no other is in use, makes SDL start again: the same as
 *    the restart of the game that used to be needed;
 *  - test controllers (SDL's virtual joysticks, inside this process): a hidden test run switches every real driver
 *    off and plugs in made-up pads, which then take the whole way a real one takes. */
#include <stdlib.h>
#include <windows.h>
#include <string.h>
#include "raw2_input_priv.h"

#define SDL_INIT_GAMEPAD 0x00002000u            /* implies joystick */
enum { SDLB_SOUTH, SDLB_EAST, SDLB_WEST, SDLB_NORTH, SDLB_BACK, SDLB_GUIDE, SDLB_START, SDLB_LSTICK, SDLB_RSTICK,
       SDLB_LSHOULDER, SDLB_RSHOULDER, SDLB_UP, SDLB_DOWN, SDLB_LEFT, SDLB_RIGHT, SDLB_MISC1,
       SDLB_RPADDLE1, SDLB_LPADDLE1, SDLB_RPADDLE2, SDLB_LPADDLE2, SDLB_TOUCHPAD };
enum { SDLA_LX, SDLA_LY, SDLA_RX, SDLA_RY, SDLA_LT, SDLA_RT };

typedef struct SDL_Gamepad SDL_Gamepad;
typedef struct SDL_Joystick SDL_Joystick;
typedef unsigned char sbool;                    /* SDL's bool is one byte */
#define SDLCALL __cdecl

typedef struct {                                /* SDL_VirtualJoystickDesc */
    uint32_t version;
    uint16_t type, padding, vendor_id, product_id, naxes, nbuttons, nballs, nhats, ntouchpads, nsensors, padding2[2];
    uint32_t button_mask, axis_mask;
    const char *name;
    const void *touchpads, *sensors;
    void *userdata;
    void  (SDLCALL *Update)(void *);
    void  (SDLCALL *SetPlayerIndex)(void *, int);
    sbool (SDLCALL *Rumble)(void *, uint16_t, uint16_t);
    sbool (SDLCALL *RumbleTriggers)(void *, uint16_t, uint16_t);
    sbool (SDLCALL *SetLED)(void *, uint8_t, uint8_t, uint8_t);
    sbool (SDLCALL *SendEffect)(void *, const void *, int);
    sbool (SDLCALL *SetSensorsEnabled)(void *, sbool);
    void  (SDLCALL *Cleanup)(void *);
} vjoy_desc;

#define SDL_FUNCS(F) \
    F(sbool, Init, (uint32_t)) F(void, Quit, (void)) F(sbool, SetHint, (const char *, const char *)) \
    F(const char *, GetError, (void)) F(void, PumpEvents, (void)) F(void, free, (void *)) \
    F(uint32_t *, GetJoysticks, (int *)) F(sbool, IsGamepad, (uint32_t)) \
    F(SDL_Gamepad *, OpenGamepad, (uint32_t)) F(void, CloseGamepad, (SDL_Gamepad *)) \
    F(SDL_Joystick *, GetGamepadJoystick, (SDL_Gamepad *)) \
    F(sbool, GetGamepadButton, (SDL_Gamepad *, int)) F(int16_t, GetGamepadAxis, (SDL_Gamepad *, int)) \
    F(int, GetRealGamepadTypeForID, (uint32_t)) F(const char *, GetGamepadNameForID, (uint32_t)) \
    F(SDL_Joystick *, OpenJoystick, (uint32_t)) F(void, CloseJoystick, (SDL_Joystick *)) \
    F(sbool, JoystickConnected, (SDL_Joystick *)) F(sbool, RumbleJoystick, (SDL_Joystick *, uint16_t, uint16_t, uint32_t)) \
    F(int, GetNumJoystickAxes, (SDL_Joystick *)) F(int, GetNumJoystickButtons, (SDL_Joystick *)) F(int, GetNumJoystickHats, (SDL_Joystick *)) \
    F(int16_t, GetJoystickAxis, (SDL_Joystick *, int)) F(sbool, GetJoystickButton, (SDL_Joystick *, int)) F(uint8_t, GetJoystickHat, (SDL_Joystick *, int)) \
    F(const char *, GetJoystickNameForID, (uint32_t)) F(const char *, GetJoystickPathForID, (uint32_t)) \
    F(uint16_t, GetJoystickVendorForID, (uint32_t)) F(uint16_t, GetJoystickProductForID, (uint32_t)) \
    F(const char *, GetJoystickSerial, (SDL_Joystick *)) F(int, GetJoystickTypeForID, (uint32_t)) \
    F(uint32_t, AttachVirtualJoystick, (const vjoy_desc *)) F(sbool, DetachVirtualJoystick, (uint32_t)) \
    F(sbool, SetJoystickVirtualAxis, (SDL_Joystick *, int, int16_t)) F(sbool, SetJoystickVirtualButton, (SDL_Joystick *, int, sbool)) \
    F(sbool, SetJoystickVirtualHat, (SDL_Joystick *, int, uint8_t))

static struct {
    HMODULE dll;
#define F(r, n, a) r (SDLCALL *n) a;
    SDL_FUNCS(F)
#undef F
} S;

typedef struct {
    in_sdl_dev d;
    SDL_Gamepad *gp;                            /* NULL: a joystick SDL has no layout for */
    SDL_Joystick *js;
    int naxes, nbuttons, nhats, axis_of[6];     /* js: which axis is lx ly rx ry lt rt, -1 none */
    int rest_seen;
    uint8_t ax_seen, ax_out;                    /* js, a bit an axis: it has reported; it is not a centred stick (see read_joystick) */
    uint16_t want_l, want_r, sent_l, sent_r;
    DWORD sent_at;
} sdl_dev;

static CRITICAL_SECTION s_lock;
static HANDLE        s_thread;
static volatile LONG s_quit, s_ready;
static volatile LONG s_generation;              /* goes up whenever a controller comes or goes */
static int           s_test;                    /* made-up controllers only */
static sdl_dev       s_dev[IN_SDL_MAX];

static struct { int want, kind; uint32_t id; in_host_pad pad; } s_fake[IN_SDL_MAX];

static int sdl_bind(void)
{
    char path[MAX_PATH], *slash;
    GetModuleFileNameA(NULL, path, MAX_PATH);
    slash = strrchr(path, '\\');
    if (slash) {
        strcpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - path), "SDL3.dll");
        S.dll = LoadLibraryA(path);
    }
    if (!S.dll) {
        IN_LOG("SDL: SDL3.dll is not beside the game: only Xbox controllers (XInput) and the keyboard will work");
        return 0;
    }
#define F(r, n, a) if (!(*(FARPROC *)&S.n = GetProcAddress(S.dll, "SDL_" #n))) { IN_LOG("SDL: SDL_" #n " is missing"); return 0; }
    SDL_FUNCS(F)
#undef F
    return 1;
}

static int16_t flip(int16_t v) { return v == -32768 ? 32767 : (int16_t)-v; }     /* SDL's Y is down-positive */
static uint8_t trig(int16_t v) { return v <= 0 ? 0 : (uint8_t)(v >> 7); }

static void read_gamepad(SDL_Gamepad *g, in_host_pad *p)
{
    static const struct { int sdl, hb; } map[] = {
        { SDLB_SOUTH, HB_A }, { SDLB_EAST, HB_B }, { SDLB_WEST, HB_X }, { SDLB_NORTH, HB_Y },
        { SDLB_BACK, HB_BACK }, { SDLB_GUIDE, HB_GUIDE }, { SDLB_START, HB_START },
        { SDLB_LSTICK, HB_L3 }, { SDLB_RSTICK, HB_R3 }, { SDLB_LSHOULDER, HB_LB }, { SDLB_RSHOULDER, HB_RB },
        { SDLB_UP, HB_UP }, { SDLB_DOWN, HB_DOWN }, { SDLB_LEFT, HB_LEFT }, { SDLB_RIGHT, HB_RIGHT },
        { SDLB_MISC1, HB_MISC }, { SDLB_RPADDLE1, HB_PADDLE1 }, { SDLB_LPADDLE1, HB_PADDLE2 },
        { SDLB_RPADDLE2, HB_PADDLE3 }, { SDLB_LPADDLE2, HB_PADDLE4 }, { SDLB_TOUCHPAD, HB_TOUCHPAD },
    };
    int i;
    for (i = 0; i < (int)(sizeof map / sizeof map[0]); i++)
        if (S.GetGamepadButton(g, map[i].sdl))
            p->buttons |= 1u << map[i].hb;
    p->lx = S.GetGamepadAxis(g, SDLA_LX);
    p->ly = flip(S.GetGamepadAxis(g, SDLA_LY));
    p->rx = S.GetGamepadAxis(g, SDLA_RX);
    p->ry = flip(S.GetGamepadAxis(g, SDLA_RY));
    p->lt = trig(S.GetGamepadAxis(g, SDLA_LT));
    p->rt = trig(S.GetGamepadAxis(g, SDLA_RT));
}

/* A stick or old pad without a known layout: buttons by number, in the order most DirectInput pads have them.
 * An axis that rests at its end is a trigger; the others are the sticks, in order. Axes read 0 until their first report, which
 * may come long after the start: one that then jumps far off the middle at once is no stick at rest (a trigger, a throttle)
 * and is left out until it has been near the middle, or it would be a stick held over for good. */
static void read_joystick(sdl_dev *d, in_host_pad *p)
{
    static const uint8_t order[] = { HB_A, HB_B, HB_X, HB_Y, HB_LB, HB_RB, 0xFE, 0xFF, HB_BACK, HB_START, HB_L3, HB_R3,
                                     HB_GUIDE, HB_MISC, HB_PADDLE1, HB_PADDLE2, HB_PADDLE3, HB_PADDLE4, HB_TOUCHPAD };
    int i, v[6] = { 0 };
    uint8_t hat = d->nhats ? S.GetJoystickHat(d->js, 0) : 0;
    if (d->rest_seen < 20) {                    /* (its axes read 0 until its first report) */
        int stick = 0, tr = 4;
        d->rest_seen++;
        for (i = 0; i < 6; i++) d->axis_of[i] = -1;
        for (i = 0; i < d->naxes && i < 8; i++) {
            if (S.GetJoystickAxis(d->js, i) < -30000) { if (tr < 6) d->axis_of[tr++] = i; }
            else if (stick < 4) d->axis_of[stick++] = i;
        }
        return;
    }
    for (i = 0; i < d->nbuttons && i < (int)sizeof order; i++)
        if (S.GetJoystickButton(d->js, i)) {
            if (order[i] == 0xFE) p->lt = 255;
            else if (order[i] == 0xFF) p->rt = 255;
            else p->buttons |= 1u << order[i];
        }
    for (i = 0; i < 6; i++)
        if (d->axis_of[i] >= 0)
        {
            int a = d->axis_of[i], bit = 1 << a, r = S.GetJoystickAxis(d->js, a);
            if (i < 4) {
                if (!(d->ax_seen & bit) && r) { d->ax_seen |= (uint8_t)bit; if (abs(r) > 24000) d->ax_out |= (uint8_t)bit; }
                if ((d->ax_out & bit) && abs(r) < 8000) d->ax_out &= (uint8_t)~bit;
                if (d->ax_out & bit) r = 0;
            }
            v[i] = r;
        }
    p->lx = (int16_t)v[0]; p->ly = flip((int16_t)v[1]);
    p->rx = (int16_t)v[2]; p->ry = flip((int16_t)v[3]);
    if (d->axis_of[4] >= 0 && !p->lt) p->lt = (uint8_t)((v[4] + 32768) >> 8);
    if (d->axis_of[5] >= 0 && !p->rt) p->rt = (uint8_t)((v[5] + 32768) >> 8);
    if (hat & 1) p->buttons |= 1u << HB_UP;
    if (hat & 2) p->buttons |= 1u << HB_RIGHT;
    if (hat & 4) p->buttons |= 1u << HB_DOWN;
    if (hat & 8) p->buttons |= 1u << HB_LEFT;
}

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static void open_dev(uint32_t id, sdl_dev *slot)
{
    sdl_dev n;
    const char *nm, *key, *path;
    int type = 0;
    memset(&n, 0, sizeof n);
    if (S.IsGamepad(id)) {
        n.gp = S.OpenGamepad(id);
        n.js = n.gp ? S.GetGamepadJoystick(n.gp) : NULL;
        type = S.GetRealGamepadTypeForID(id);
        nm = S.GetGamepadNameForID(id);
    } else {
        int jt = S.GetJoystickTypeForID(id);
        if (jt == 2 || jt == 9)                 /* a steering wheel, a throttle: nothing to wrestle with */
            return;
        n.js = S.OpenJoystick(id);
        nm = S.GetJoystickNameForID(id);
    }
    if (!n.js)
        return;
    n.naxes = S.GetNumJoystickAxes(n.js);
    n.nbuttons = S.GetNumJoystickButtons(n.js);
    n.nhats = S.GetNumJoystickHats(n.js);
    if (!n.gp && (n.nbuttons < 2 || n.naxes < 2)) {
        S.CloseJoystick(n.js);
        return;
    }
    n.d.handle = id;
    n.d.mapped = n.gp != NULL;
    n.d.family = type >= 4 && type <= 6 ? IN_FAM_PS : type >= 7 && type <= 10 ? IN_FAM_SWITCH : n.gp ? IN_FAM_XBOX : IN_FAM_GENERIC;
    strncpy_s(n.d.name, sizeof n.d.name, nm && *nm ? nm : "Controller", _TRUNCATE);
    /* The id it is remembered by: make, model, and its serial number or where it is plugged in. XInput gives
     * neither ("XInput#0" is only an order), so equal Xbox pads are told apart by the order they came in. */
    key = S.GetJoystickSerial(n.js);
    path = S.GetJoystickPathForID(id);
    if ((!key || !*key) && path && _strnicmp(path, "XInput", 6))
        key = path;
    if (key && *key)
        sprintf_s(n.d.id, sizeof n.d.id, "%04x:%04x:%08x", S.GetJoystickVendorForID(id), S.GetJoystickProductForID(id), hash(key));
    else
        sprintf_s(n.d.id, sizeof n.d.id, "%04x:%04x", S.GetJoystickVendorForID(id), S.GetJoystickProductForID(id));
    EnterCriticalSection(&s_lock);
    *slot = n;
    InterlockedIncrement(&s_generation);
    LeaveCriticalSection(&s_lock);
    IN_LOG("\"%s\" connected (%s, %s, %d buttons, %d axes)", n.d.name, n.d.id, n.gp ? "known layout" : "unknown layout", n.nbuttons, n.naxes);
}

static void close_dev(sdl_dev *d)
{
    sdl_dev old = *d;
    EnterCriticalSection(&s_lock);
    memset(d, 0, sizeof *d);
    InterlockedIncrement(&s_generation);
    LeaveCriticalSection(&s_lock);
    if (old.gp) S.CloseGamepad(old.gp); else S.CloseJoystick(old.js);
}

static void scan(void)
{
    int n = 0, i, k;
    uint32_t *ids;
    for (k = 0; k < IN_SDL_MAX; k++)
        if (s_dev[k].d.handle && !S.JoystickConnected(s_dev[k].js)) {
            IN_LOG("\"%s\" disconnected", s_dev[k].d.name);
            close_dev(&s_dev[k]);
        }
    ids = S.GetJoysticks(&n);
    for (i = 0; ids && i < n; i++) {
        static uint32_t refused[16];            /* not a pad, or it would not open: not asked again */
        static int nrefused;
        int free_k = -1;
        for (k = 0; k < 16 && refused[k] != ids[i]; k++)
            ;
        if (k < 16)
            continue;
        for (k = 0; k < IN_SDL_MAX && s_dev[k].d.handle != ids[i]; k++)
            if (!s_dev[k].d.handle && free_k < 0)
                free_k = k;
        if (k < IN_SDL_MAX || free_k < 0)
            continue;
        open_dev(ids[i], &s_dev[free_k]);
        if (!s_dev[free_k].d.handle)
            refused[nrefused++ & 15] = ids[i];
    }
    if (ids)
        S.free(ids);
}

/* ── the watch on Windows' list ── */

/* Windows' game controllers as one number (0: none); their input is never asked for. */
static uint32_t windows_pads(void)
{
    RAWINPUTDEVICELIST l[128];
    UINT n = 128, got, i;
    uint32_t sum = 0;
    got = GetRawInputDeviceList(l, &n, sizeof l[0]);
    if (got == (UINT)-1)
        return 0;
    for (i = 0; i < got; i++) {
        RID_DEVICE_INFO inf;
        UINT sz = sizeof inf;
        if (l[i].dwType != RIM_TYPEHID)
            continue;
        inf.cbSize = sizeof inf;
        if (GetRawInputDeviceInfoA(l[i].hDevice, RIDI_DEVICEINFO, &inf, &sz) == (UINT)-1)
            continue;
        if (inf.hid.usUsagePage == 1 && (inf.hid.usUsage == 4 || inf.hid.usUsage == 5))
            sum += ((uint32_t)(uintptr_t)l[i].hDevice * 2654435761u) | 1u;
    }
    return sum;
}

static void sdl_up(void)
{
    static const char *const real[] = { "SDL_JOYSTICK_HIDAPI", "SDL_JOYSTICK_RAWINPUT", "SDL_XINPUT_ENABLED", "SDL_JOYSTICK_WGI",
                                        "SDL_JOYSTICK_GAMEINPUT", "SDL_JOYSTICK_DIRECTINPUT", "SDL_JOYSTICK_THREAD" };
    int i;
    S.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");     /* focus is decided in raw2_input.c */
    S.SetHint("SDL_NO_SIGNAL_HANDLERS", "1");
    if (s_test)
        for (i = 0; i < (int)(sizeof real / sizeof real[0]); i++)
            S.SetHint(real[i], "0");
    else
        S.SetHint("SDL_JOYSTICK_THREAD", "1");                  /* this thread has no window to hear of new devices */
    if (S.Init(SDL_INIT_GAMEPAD))
        IN_LOG("SDL: started%s", s_test ? " with made-up controllers only" : "");
    else
        IN_LOG("SDL: init failed: %s", S.GetError());
}

static void sdl_down(void)
{
    int k;
    for (k = 0; k < IN_SDL_MAX; k++)
        if (s_dev[k].d.handle) {
            S.RumbleJoystick(s_dev[k].js, 0, 0, 0);
            close_dev(&s_dev[k]);
        }
    S.Quit();
}

static volatile LONG s_missed;                  /* Windows has a controller SDL cannot show, even after starting again */
static void watch(DWORD now)
{
    static uint32_t was;
    static DWORD looked, since;
    static int state;                           /* 0 all well, 1 waiting for SDL, 2 started again, 3 given up */
    uint32_t is;
    int k, have = 0;
    if (now - looked < 1000)
        return;
    looked = now;
    for (k = 0; k < IN_SDL_MAX; k++)
        have |= s_dev[k].d.handle != 0;
    is = windows_pads();
    if (is != was) {
        was = is;
        state = is && !have ? 1 : 0;
        since = now;
        InterlockedExchange(&s_missed, 0);
    }
    if (have || !is) {
        state = 0;
        InterlockedExchange(&s_missed, 0);
    } else if (state == 1 && now - since > 3000) {
        IN_LOG("Windows has a game controller that SDL does not show: SDL starts again");
        sdl_down();
        sdl_up();
        state = 2;
        since = GetTickCount();
    } else if (state == 2 && now - since > 3000) {
        IN_LOG("SDL still does not show it: asking XInput directly");
        InterlockedExchange(&s_missed, 1);
        state = 3;
    }
}

/* ── made-up controllers (tests) ── */

static sbool SDLCALL fake_rumble(void *u, uint16_t l, uint16_t r)
{
    IN_LOG("test controller %d rumbles: left %u right %u", (int)(intptr_t)u + 1, l, r);
    return 1;
}

static void fakes(void)
{
    static const struct { const char *name; uint16_t vid, pid, type; } kind[] = {
        { "Xbox Series X Controller", 0x045E, 0x0B12, 1 }, { "DualSense Wireless Controller", 0x054C, 0x0CE6, 1 },
        { "Nintendo Switch Pro Controller", 0x057E, 0x2009, 1 }, { "Old USB Joystick", 0x0079, 0x1234, 4 },
    };
    int i, b;
    for (i = 0; i < IN_SDL_MAX; i++) {
        in_host_pad p;
        int want;
        sdl_dev *d = NULL;
        EnterCriticalSection(&s_lock);
        want = s_fake[i].want;
        p = s_fake[i].pad;
        LeaveCriticalSection(&s_lock);
        if (want && !s_fake[i].id) {
            int k = s_fake[i].kind & 3;
            vjoy_desc v;
            memset(&v, 0, sizeof v);
            v.version = sizeof v;
            v.type = kind[k].type;
            v.vendor_id = kind[k].vid; v.product_id = kind[k].pid;
            v.naxes = k == 3 ? 4 : 6; v.nbuttons = k == 3 ? 12 : 15; v.nhats = k == 3;
            v.name = kind[k].name;
            v.userdata = (void *)(intptr_t)i;
            v.Rumble = fake_rumble;
            s_fake[i].id = S.AttachVirtualJoystick(&v);
            IN_LOG("test controller %d plugged in: %s%s%s", i + 1, v.name, s_fake[i].id ? "" : ", but SDL says ", s_fake[i].id ? "" : S.GetError());
            scan();
        } else if (!want && s_fake[i].id) {
            IN_LOG("test controller %d pulled out", i + 1);
            S.DetachVirtualJoystick(s_fake[i].id);
            s_fake[i].id = 0;
            S.PumpEvents();
            scan();
        }
        for (b = 0; b < IN_SDL_MAX && s_fake[i].id; b++)
            if (s_dev[b].d.handle == s_fake[i].id)
                d = &s_dev[b];
        if (!d)
            continue;
        if (d->gp) {
            static const uint8_t hb[15] = { HB_A, HB_B, HB_X, HB_Y, HB_BACK, HB_GUIDE, HB_START, HB_L3, HB_R3, HB_LB, HB_RB, HB_UP, HB_DOWN, HB_LEFT, HB_RIGHT };
            for (b = 0; b < 15; b++)
                S.SetJoystickVirtualButton(d->js, b, (sbool)(p.buttons >> hb[b] & 1));
            S.SetJoystickVirtualAxis(d->js, 4, (int16_t)(p.lt * 257 - 32768));
            S.SetJoystickVirtualAxis(d->js, 5, (int16_t)(p.rt * 257 - 32768));
        } else {
            static const uint8_t hb[12] = { HB_A, HB_B, HB_X, HB_Y, HB_LB, HB_RB, 0xFE, 0xFF, HB_BACK, HB_START, HB_L3, HB_R3 };
            for (b = 0; b < 12; b++)
                S.SetJoystickVirtualButton(d->js, b, hb[b] == 0xFE ? p.lt > 128 : hb[b] == 0xFF ? p.rt > 128 : (sbool)(p.buttons >> hb[b] & 1));
            S.SetJoystickVirtualHat(d->js, 0, (uint8_t)((p.buttons >> HB_UP & 1) | (p.buttons >> HB_RIGHT & 1) << 1
                                                        | (p.buttons >> HB_DOWN & 1) << 2 | (p.buttons >> HB_LEFT & 1) << 3));
        }
        S.SetJoystickVirtualAxis(d->js, 0, p.lx); S.SetJoystickVirtualAxis(d->js, 1, flip(p.ly));
        S.SetJoystickVirtualAxis(d->js, 2, p.rx); S.SetJoystickVirtualAxis(d->js, 3, flip(p.ry));
    }
}

void in_sdl_fake_plug(int i, int kind, int on)
{
    if (i < 0 || i >= IN_SDL_MAX || !s_thread)
        return;
    EnterCriticalSection(&s_lock);
    if (on) s_fake[i].kind = kind;
    s_fake[i].want = on;
    LeaveCriticalSection(&s_lock);
}

void in_sdl_fake_pad(int i, const in_host_pad *p)
{
    if (i < 0 || i >= IN_SDL_MAX || !s_thread)
        return;
    EnterCriticalSection(&s_lock);
    s_fake[i].pad = *p;
    LeaveCriticalSection(&s_lock);
}

/* ── the thread ── */

static DWORD WINAPI sdl_thread(void *arg)
{
    DWORD last_scan = 0;
    int k;
    (void)arg;
    sdl_up();
    while (!s_quit) {
        DWORD now = GetTickCount();
        S.PumpEvents();
        if (s_test)
            fakes();
        else
            watch(now);
        if (!last_scan || now - last_scan >= 250) {
            last_scan = now | 1;
            scan();
            InterlockedExchange(&s_ready, 1);
        }
        for (k = 0; k < IN_SDL_MAX; k++) {
            sdl_dev *d = &s_dev[k];
            in_host_pad p;
            uint16_t l, r;
            if (!d->d.handle)
                continue;
            memset(&p, 0, sizeof p);
            if (d->gp) read_gamepad(d->gp, &p); else read_joystick(d, &p);
            EnterCriticalSection(&s_lock);
            d->d.pad = p;
            l = d->want_l; r = d->want_r;
            LeaveCriticalSection(&s_lock);
            /* SDL's rumble has a duration: renewed while it is on */
            if (l != d->sent_l || r != d->sent_r || ((l || r) && now - d->sent_at > 400)) {
                S.RumbleJoystick(d->js, l, r, (l || r) ? 1000 : 0);
                d->sent_l = l; d->sent_r = r; d->sent_at = now;
            }
        }
        Sleep(2);
    }
    sdl_down();
    return 0;
}

int in_sdl_start(int test)
{
    if (s_thread)
        return 1;
    if (!sdl_bind())
        return 0;
    s_test = test;
    InitializeCriticalSection(&s_lock);
    s_quit = 0;
    s_thread = CreateThread(NULL, 0, sdl_thread, NULL, 0, NULL);
    return s_thread != NULL;
}

int in_sdl_ready(void) { return s_ready != 0; }
int in_sdl_missed(void) { return s_missed != 0; }

int in_sdl_snapshot(in_sdl_dev *out, int max)
{
    int k, n = 0;
    if (!s_thread)
        return 0;
    EnterCriticalSection(&s_lock);
    for (k = 0; k < IN_SDL_MAX && n < max; k++)
        if (s_dev[k].d.handle)
            out[n++] = s_dev[k].d;
    LeaveCriticalSection(&s_lock);
    return n;
}

void in_sdl_rumble(uint32_t handle, uint16_t left, uint16_t right)
{
    int k;
    if (!s_thread)
        return;
    EnterCriticalSection(&s_lock);
    for (k = 0; k < IN_SDL_MAX; k++)
        if (s_dev[k].d.handle == handle) {
            s_dev[k].want_l = left;
            s_dev[k].want_r = right;
        }
    LeaveCriticalSection(&s_lock);
}

void in_sdl_stop(void)
{
    if (!s_thread)
        return;
    InterlockedExchange(&s_quit, 1);
    WaitForSingleObject(s_thread, 2000);
    CloseHandle(s_thread);
    s_thread = NULL;
}
