/* raw2_native.h - the Graphics area's own shared bits (raw2_native*.c,
 * raw2_frame.c, raw2_window.c, raw2_movie.c). What other areas may call is
 * declared in raw2.h. */
#ifndef RAW2_NATIVE_H
#define RAW2_NATIVE_H

#include <stdint.h>

/* The Xbox D3D8 library (XDK 5233) inside the game: its globals and the
 * fields of its device object the renderer reads. Guest addresses, read off
 * the library's own code. */
#define D3D_NULL_HARDWARE  0x001B0750u   /* KickOff */
#define D3D_DIRTY_FLAGS    0x001B0758u
#define D3D_TEXTURE_STATE  0x001B0760u   /* [4 stages][32] DWORDs */
#define D3D_RENDER_STATE   0x001B0960u   /* a DWORD a state */
#define D3D_STREAMS        0x001B2C40u   /* 16 x { stride, offset, vertex buffer } (SetStreamSource) */
#define D3D_CONST_POOL     0x001AE9A0u   /* SetShaderConstantMode's c60..c62 */
#define D3D_ATTR_REMAP     0x00278CE0u   /* attribute -> vertex shader slot, [2][16] bytes (LazySetStateVB) */
#define D3D_PDEVICE        0x001B0BF8u

#define DEV_FLAGS          0x0008u       /* 0x2000: no GPU */
#define DEV_INDEX_BASE     0x001Cu
#define DEV_TIME           0x002Cu
#define DEV_GPU_TIME_PTR   0x0030u
#define DEV_PSHADER        0x036Cu
#define DEV_VSHADER        0x037Cu
#define DEV_VP_START       0x0384u
#define DEV_VIEWPORT       0x0A90u       /* x, y, w, h, minz, maxz */
#define DEV_TEXTURES       0x0B38u
#define DEV_PALETTES       0x0B48u
#define DEV_RT             0x15B4u
#define DEV_ZS             0x15B8u
#define DEV_BACKBUFFER     0x15C0u       /* back buffers, then their depth buffer at +0x15CC */
#define DEV_SWAPS          0x2018u
#define DEV_CLIP_MIN_FF    0x17A8u       /* depth clip range sent to the GPU: fixed function */
#define DEV_CLIP_MAX_FF    0x17ACu
#define DEV_CLIP_MIN       0x17B0u       /* ... programs and screen space (CommonSetViewport) */
#define DEV_CLIP_MAX       0x17B4u

#define RS_FIRST_DEFERRED  92
#define RS_FIRST_COMPLEX   136
#define RS_ZENABLE         143

/* The Logs area's log call (raw2_log.c). Until that file is in the build,
 * raw2_window.c's fallback (stderr) is linked in its place. */
void raw2_log(const char *area, const char *fmt, ...);

/* raw2_window.c */
void raw2_window_boot(void);             /* environment for the runtime, display settings; before anything else */
int  raw2_window_hidden(void);           /* RAW2_NO_WINDOW */
void raw2_window_frame(void);            /* once a frame, game thread */

/* raw2_native.c */
void raw2_native_start(void);            /* the device comes up; game thread, after the guest memory is mapped */
void raw2_native_overlay(void);           /* this frame's overlay items onto the frame (raw2_native_overlay.c) */
void raw2_native_set_wide(float aspect_over_43);   /* widescreen: the frame's aspect over 4:3 (1: not wide) */
void raw2_native_match(int on);          /* a match's camera is in use (else a menu's) */
int raw2_native_in_match(void);
void raw2_native_marks(int on);          /* the HUD's marks over things in the ring are being drawn */
float raw2_native_scene_aspect(void);    /* the shape of the frame the 3D picture fills */
void raw2_native_present(void);          /* show the frame (from the Swap hook) */
void raw2_native_frame_size(uint32_t *w, uint32_t *h);   /* internal render size now */

int  raw2_native_d3d_draws(void);        /* (testing: RAW2_D3D_DRAWS) the library also does its own drawing into the pushbuffer */
float raw2_native_pixel_worth(void);     /* of the target drawn into now: the game's pixels a sample of it is worth */

/* raw2_frame.c */
double raw2_frame_seconds(void);         /* since the process started */
double raw2_test_seconds(void);          /* the clock of the test switches (RAW2_TEST_FROM) */
unsigned long raw2_frame_count(void);

void raw2_frame_set_sync(int vsync, int hz);   /* the window's vsync (gpu_swapchain_present) and its display's refreshes a second */

typedef struct {
    float avg_ms, max_ms;                /* a frame's time over the last two seconds */
    float cpu_ms;                        /* the game thread's own work in one, likewise */
    float step_ms;                       /* the time a frame has (the frame limit) */
    float ms[120];                       /* the last frames' times, oldest first */
} raw2_frame_times;
void raw2_frame_get_times(raw2_frame_times *out);

/* raw2_native_perf.c: the performance overlay */
void raw2_perf_cycle(void);              /* F3: off, frames per second, all */
void raw2_perf_frame(void);              /* before the overlay is laid on the frame */
void raw2_perf_gpu(int end);             /* a frame's first (0) and last (1) command for the GPU */
float raw2_perf_gpu_ms(void);            /* the GPU's time a frame; below 0: not measured */

/* raw2_window.c */
int raw2_gpu_luid(void *luid);           /* the graphics card's LUID; 0: not known */

/* raw2_native_shot.c */
int  raw2_png_write(const char *path, const uint32_t *bgra, uint32_t w, uint32_t h, uint32_t stride_px);

#endif
