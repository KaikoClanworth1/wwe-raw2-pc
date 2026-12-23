/**
 * Hooks on the game's own code and on the Xbox libraries' calls that are
 * neither drawing, sound nor input. RAW2_GAME_LOG=1 logs what passes.
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "raw2.h"
#include "raw2_native.h"

static int game_log(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("RAW2_GAME_LOG") != NULL;
    return on;
}

/* DWORD XLaunchNewImageA(LPCSTR path, PLAUNCH_DATA): the game starting itself
 * again (or another program on the disc). */
void XLaunchNewImageA_0014FAAC_orig(void);
void XLaunchNewImageA_0014FAAC(void)
{
    uint32_t path = MEM32(g_esp + 4);
    raw2_log("boot", "XLaunchNewImage \"%s\" data %08X, called from %08X", path ? (const char *)XBOX_PTR(path) : "(dashboard)",
             MEM32(g_esp + 8), MEM32(g_esp));
    XLaunchNewImageA_0014FAAC_orig();
}

/* D3DXMATRIX *D3DXMatrixPerspectiveFovLH(pOut, fovy, aspect, zn, zf) */
void D3DXMatrixPerspectiveFovLH_001B38C1_orig(void);
void D3DXMatrixPerspectiveFovLH_001B38C1(void)
{
    static int n;
    if (game_log() && n++ < 30)
        fprintf(stderr, "[GAME] PerspectiveFovLH from %08X: fovy %g aspect %g near %g far %g\n", MEM32(g_esp), MEMF(g_esp + 8),
                MEMF(g_esp + 12), MEMF(g_esp + 16), MEMF(g_esp + 20));
    D3DXMatrixPerspectiveFovLH_001B38C1_orig();
}

/* Drawing a frame, one function for each kind of screen: a match (or an
 * entrance, a replay), and two kinds of menu screens. */
#define SCREEN(va, match) \
    void sub_##va##_orig(void); \
    void sub_##va(void) { screen_kind(0x##va, match); sub_##va##_orig(); }
static void screen_kind(uint32_t va, int match)
{
    static uint32_t last;
    raw2_native_match(match);
    if (game_log() && va != last)
        fprintf(stderr, "[GAME] %.1f screen drawn by %08X\n", raw2_frame_seconds(), va);
    last = va;
}
SCREEN(0009BE90, 1)
SCREEN(0009BF20, 1)
SCREEN(0009C120, 1)
SCREEN(0009BFC0, 0)
SCREEN(0009C070, 0)

/* The HUD's "ITEM" marks over things in the ring. */
void sub_0015CA70_orig(void);
void sub_0015CA70(void)
{
    raw2_native_marks(1);
    sub_0015CA70_orig();
    raw2_native_marks(0);
}

/* The game camera's projection: (pOut, fovy, aspect, centre x, centre y, zn, zf).
 * The camera's own aspect is 576/448, the part of a television's picture the
 * game draws in; the view gets the shape of the frame it is shown in. */
void sub_00186D40_orig(void);
void sub_00186D40(void)
{
    float aspect = MEMF(g_esp + 12);
    if (aspect > 1.28f && aspect < 1.29f)
        MEMF(g_esp + 12) = raw2_native_scene_aspect();
    sub_00186D40_orig();
}
