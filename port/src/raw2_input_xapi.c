/**
 * Controls: the game's XAPI input functions, answered by the PC.
 *
 * Each is replaced whole (manual_functions.json) and answers from
 * raw2_input_poll(). No USB or controller hardware is emulated. The game
 * (Anchor's engine) reads all pads once a frame in 0x00151D00.
 *
 * All are stdcall: [esp] is the return address, the arguments follow, and the
 * callee pops both.
 */
#include <windows.h>
#include <stdint.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "raw2_input_priv.h"

#define PAD_HANDLE          0x0BAD0001u     /* + port; opaque to the game */

static void ret_stdcall(uint32_t result, uint32_t arg_bytes)
{
    g_eax = result;
    g_esp += 4 + arg_bytes;
}

/* XPP_DEVICE_TYPE tables the game names (XPP section data): the gamepad's is
 * the one it opens pads with; memory units, keyboards and the rest have none here. */
#define XDEVICE_TYPE_GAMEPAD  0x00232414u
static int is_gamepad(uint32_t type) { return type == XDEVICE_TYPE_GAMEPAD; }

static int handle_port(uint32_t h)
{
    return (h >= PAD_HANDLE && h < PAD_HANDLE + RAW2_PORTS) ? (int)(h - PAD_HANDLE) : -1;
}

/* What the game was last told is plugged in, to work out changes from. */
static uint32_t s_reported;

/* VOID XInitDevices(DWORD count, PXDEVICE_PREALLOC_TYPE types) */
void XInitDevices_002332E2(void)
{
    IN_LOG("XInitDevices");
    ret_stdcall(0, 8);
}

/* DWORD XGetDevices(PXPP_DEVICE_TYPE type): the ports that have this device. */
void XGetDevices_002332E7(void)
{
    uint32_t type = MEM32(g_esp + 4), mask = 0;
    if (is_gamepad(type)) {
        mask = raw2_input_connected();
        s_reported = mask;
    }
    ret_stdcall(mask, 4);                       /* memory units, keyboards, remotes: none */
}


/* BOOL XGetDeviceChanges(PXPP_DEVICE_TYPE type, PDWORD insertions, PDWORD removals) */
void XGetDeviceChanges_00233309(void)
{
    uint32_t type = MEM32(g_esp + 4), ins = MEM32(g_esp + 8), rem = MEM32(g_esp + 12);
    uint32_t in_mask = 0, out_mask = 0;
    if (is_gamepad(type)) {
        uint32_t now = raw2_input_connected();
        in_mask = now & ~s_reported;
        out_mask = s_reported & ~now;
        s_reported = now;
        if (in_mask || out_mask)
            IN_LOG("pads now %X (in %X, out %X)", now, in_mask, out_mask);
    }
    if (ins) MEM32(ins) = in_mask;
    if (rem) MEM32(rem) = out_mask;
    ret_stdcall((in_mask || out_mask) ? 1 : 0, 12);
}

/* HANDLE XInputOpen(PXPP_DEVICE_TYPE type, DWORD port, DWORD slot, PXINPUT_POLLING_PARAMETERS) */
void XInputOpen_00238A7A(void)
{
    uint32_t type = MEM32(g_esp + 4), port = MEM32(g_esp + 8);
    /* (what the game was just told, not a second look: an open that failed here is never tried again) */
    uint32_t h = (is_gamepad(type) && port < RAW2_PORTS && (s_reported >> port & 1))
                     ? PAD_HANDLE + port : 0;
    IN_LOG("XInputOpen port %u -> %s", port + 1, h ? "open" : "no pad");
    ret_stdcall(h, 16);
}

/* VOID XInputClose(HANDLE) */
void XInputClose_00238AD0(void)
{
    int port = handle_port(MEM32(g_esp + 4));
    if (port >= 0)
        raw2_input_rumble(port, 0, 0);
    ret_stdcall(0, 4);
}

/* DWORD XInputGetState(HANDLE, PXINPUT_STATE): DWORD packet number, then the 18-byte pad. */
static uint32_t s_packet[RAW2_PORTS];
static raw2_pad s_given[RAW2_PORTS];

int raw2_native_in_match(void);          /* raw2_native.c */

/* RAW2_INPUT_PROBE=1: what the game says it is doing, when it changes. */
static void probe(void)
{
    static const uint32_t at[] = { 0x39D962, 0x39A170, 0x3A41F0, 0x3A41FC, 0x3A8FF8, 0x3A8FFC, 0x3A9C44, 0x3A9194, 0x3A9191 };
    static int on = -1, was[10];
    int i;
    if (on < 0) on = getenv("RAW2_INPUT_PROBE") != NULL;
    if (!on) return;
    for (i = 0; i < 10; i++) {
        int v = i < 9 ? MEM8(at[i]) : raw2_native_in_match();
        if (v != was[i]) IN_LOG("probe %s%X: %02X -> %02X", i < 9 ? "" : "match ", i < 9 ? at[i] : 0, was[i], v);
        was[i] = v;
    }
}

void XInputGetState_00238CBA(void)
{
#define packet s_packet
#define last   s_given
    int port = handle_port(MEM32(g_esp + 4));
    uint32_t out = MEM32(g_esp + 8);
    raw2_pad g;
    int have = 0;

    memset(&g, 0, sizeof g);
    if (port == 0) probe();
    if (port >= 0)
        have = raw2_input_poll(port, &g);
    if (have && raw2_input__in_menu()) {
        /* the game's menus listen to the D-pad alone: the left stick works them too */
        int ax = g.lx < 0 ? -g.lx : g.lx, ay = g.ly < 0 ? -g.ly : g.ly;
        if (ay > 20000 && ay >= ax)
            g.buttons |= g.ly > 0 ? RAW2_BTN_UP : RAW2_BTN_DOWN;
        else if (ax > 20000)
            g.buttons |= g.lx > 0 ? RAW2_BTN_RIGHT : RAW2_BTN_LEFT;
    }
    if (out) {
        if (port >= 0 && memcmp(&g, &last[port], sizeof g)) {
            packet[port]++;
            last[port] = g;
        }
        MEM32(out) = port >= 0 ? packet[port] : 0;
        memcpy((void *)XBOX_PTR(out + 4), &g, sizeof g);
    }
    ret_stdcall(have ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED, 8);
#undef packet
#undef last
}

/* DWORD XInputSetState(HANDLE, PXINPUT_FEEDBACK).
 * XINPUT_FEEDBACK: header { DWORD status; HANDLE event; BYTE reserved[58] },
 * then XINPUT_RUMBLE { WORD left, right } at +66. The console sends it to the
 * pad in the background and returns ERROR_IO_PENDING; the game
 * (TIF_Input_Implement::SetMotorSpeed) counts exactly that as success and will
 * not send again while the header still says pending. Here it is done at once:
 * the header reads success, the result says pending. */
void XInputSetState_00238D26(void)
{
    int port = handle_port(MEM32(g_esp + 4));
    uint32_t fb = MEM32(g_esp + 8);
    if (fb) {
        if (port >= 0) {
            raw2_input_rumble(port, MEM16(fb + 66), MEM16(fb + 68));
        }
        MEM32(fb) = ERROR_SUCCESS;
    }
    ret_stdcall(port >= 0 && fb ? ERROR_IO_PENDING : ERROR_DEVICE_NOT_CONNECTED, 8);
}


/* DWORD XInputGetCapabilities(HANDLE, PXINPUT_CAPABILITIES): BYTE SubType, WORD
 * Reserved, then what the pad can report (the 18-byte pad) and its motors. */
void XInputGetCapabilities_00238ADC(void)
{
    int port = handle_port(MEM32(g_esp + 4));
    uint32_t p = MEM32(g_esp + 8);
    if (port >= 0 && p) {
        memset((void *)XBOX_PTR(p), 0xFF, 26);
        MEM8(p) = 1;                             /* XINPUT_DEVSUBTYPE_GC_GAMEPAD */
        MEM8(p + 1) = MEM8(p + 2) = MEM8(p + 3) = 0;
    }
    ret_stdcall(port >= 0 ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED, 8);
}

/* 1 in the menus, 2 in the opening movies and the title, 0 while wrestling. The title is drawn as a match is, but nobody plays in it (0x3A8FF8: the ports that
 * do); the pause menu (0x3A9194, opened by port 0x3A9191) is a menu; "Please reconnect the controller" (0x3A8FFC)
 * wants START, so Enter must be that there. */
int raw2_input__in_menu(void)
{
    if (!raw2_native_in_match())
        return 1;
    if (!MEM8(0x3A8FF8))
        return 2;
    return (MEM8(0x3A9194) & 1) && !MEM8(0x3A8FFC);
}
