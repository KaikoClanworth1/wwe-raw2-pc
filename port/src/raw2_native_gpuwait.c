/**
 * The Xbox D3D library without an Xbox GPU.
 *
 * The game draws through the native renderer (raw2_native.c); nothing
 * emulates the NV2A. The D3D library still runs -- it keeps the device state
 * the renderer reads -- in its own no-GPU mode, D3D__NullHardware (set at
 * boot, raw2_window_boot). These functions finish what that mode leaves to a
 * GPU: its time (fences), its write-combine flush and its vertical blank.
 */
#include <windows.h>
#include "recomp_types.h"
#include "raw2_native.h"

void D3D_CDevice_KickOff_001A6000_orig(void);
void D3D_BlockOnTime_001A6200_orig(void);
void D3D_FlushWCCache_001A5FD0_orig(void);
void D3DDevice_IsBusy_001A4530_orig(void);
void D3D_CDevice_Init_001A9A90_orig(void);
void D3D_InitializeHardware_001A9250_orig(void);

/* No GPU, so the GPU is never behind: its time (what device +0x34 points
 * to, which a GPU would write at each fence) is D3D's own (device +0x30).
 * D3D's null path leaves it two fences short, and a wait on those would
 * never end. */
static void null_hw_catch_up(void)
{
    uint32_t dev = MEM32(D3D_PDEVICE), t;
    if (MEM32(D3D_NULL_HARDWARE) && dev && (t = MEM32(dev + DEV_GPU_TIME_PTR)) != 0)
        MEM32(t) = MEM32(dev + DEV_TIME);
}

/* KickOff (thiscall, the device): the library takes its no-GPU path once
 * the device carries flag 0x2000 -- normally set after one real kickoff has
 * waited for the GPU to go idle. Set here before the first one, so not even
 * that one touches a GPU register: the pushbuffer is retired at once. */
void D3D_CDevice_KickOff_001A6000(void)
{
    uint32_t dev = g_ecx;
    if (MEM32(D3D_NULL_HARDWARE) && dev && !(MEM32(dev + DEV_FLAGS) & 0x2000u))
        MEM32(dev + DEV_FLAGS) |= 0x2000u;
    D3D_CDevice_KickOff_001A6000_orig();
    null_hw_catch_up();
}

/* void D3D::BlockOnTime(DWORD time, BOOL): returns at once when the GPU's
 * time has reached `time` -- with no GPU, it always has. */
void D3D_BlockOnTime_001A6200(void)
{
    null_hw_catch_up();
    D3D_BlockOnTime_001A6200_orig();
}

/* void D3D::FlushWCCache(void): sets a bit in a GPU register and spins until
 * the GPU clears it. */
void D3D_FlushWCCache_001A5FD0(void)
{
    if (MEM32(D3D_NULL_HARDWARE)) {
        g_esp += 4;
        return;
    }
    D3D_FlushWCCache_001A5FD0_orig();
}

/* BOOL D3DDevice_IsBusy(void): reads the GPU's GET pointer and status. */
void D3DDevice_IsBusy_001A4530(void)
{
    if (MEM32(D3D_NULL_HARDWARE)) {
        g_eax = 0;
        g_esp += 4;
        return;
    }
    D3DDevice_IsBusy_001A4530_orig();
}

/* The GPU's interrupt-status registers. D3D's start-up code (this XDK runs
 * CMiniport::LoadEngines even with no GPU) acknowledges them the hardware's
 * way, by writing ones; in plain memory that leaves them reading "pending"
 * for good, and the next device start (the game makes one device for the
 * logos and another for itself) then services an interrupt that never goes
 * away: ServiceGrInterrupt and HalGrLoadChannelContext call each other until
 * the stack is gone. Nothing is ever pending here, so they are zero before
 * and after every device start. */
void raw2_gpu_registers_idle(void)
{
    MEM32(0xFD000100u) = 0;      /* PMC_INTR_0 */
    MEM32(0xFD002100u) = 0;      /* PFIFO_INTR_0 */
    MEM32(0xFD400100u) = 0;      /* PGRAPH_INTR */
    MEM32(0xFD600100u) = 0;      /* PCRTC_INTR_0 */
}

void D3D_CDevice_Init_001A9A90(void)
{
    raw2_gpu_registers_idle();
    D3D_CDevice_Init_001A9A90_orig();
    raw2_gpu_registers_idle();
}

void D3D_InitializeHardware_001A9250(void)
{
    raw2_gpu_registers_idle();
    D3D_InitializeHardware_001A9250_orig();
    raw2_gpu_registers_idle();
}

/* The display's vertical blanks. The XMV decoder times a movie's frames by this count (GetDisplayFieldStatus).
 * On the console the count and the frames shown are the same clock; here the count steps with each Swap by as
 * many blanks as the frame is worth (1, or 2 in the 30-frame mode), plus whatever real time says was missed,
 * and runs on by the clock while nothing is shown. */
static double s_vb_at;
static uint32_t s_vb_base = 1;

void raw2_vblank_swap(void)                          /* game thread, at each Swap (raw2_frame.c) */
{
    double t = raw2_frame_seconds(), steps = (t - s_vb_at) * 60.0;
    uint32_t own = MEMF(0x0050B258u) >= 1.5f ? 2 : 1, n = (uint32_t)(steps + 0.5);
    s_vb_base += n > own ? n : own;
    s_vb_at = t;
}

static uint32_t vblank_count(void)
{
    double steps = (raw2_frame_seconds() - s_vb_at) * 60.0;
    return s_vb_base + (steps >= 1.5 ? (uint32_t)(steps - 0.5) : 0);
}

uint32_t g_raw2_last_blank;                          /* (testing: what the movie library last read, raw2_movie.c) */
/* void D3DDevice_GetDisplayFieldStatus(D3DFIELD_STATUS *): { Field, VBlankCount }. Field 3: progressive. */
void D3DDevice_GetDisplayFieldStatus_001A4660(void)
{
    uint32_t p = MEM32(g_esp + 4);
    MEM32(p) = 3;
    MEM32(p + 4) = g_raw2_last_blank = vblank_count();
    g_esp += 8;
}

/* The library's wait for the display to have taken a flip (Swap, Reset): there is none to wait for. */
void D3D_WaitForFlip_001A3DC0(void)
{
    g_esp += 4;
}
