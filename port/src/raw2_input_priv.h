/* Controls, between its own files only:
 *   raw2_input.c         the pad the game reads; test scripts; recording and playback
 *   raw2_input_dev.c     the controllers, which player has which, rumble
 *   raw2_input_bind.c    actions, bindings, capture, PC inputs -> Xbox pad, the device in use
 *   raw2_input_sdl.c, raw2_input_xinput.c, raw2_input_kbm.c   the devices themselves
 *   raw2_input_xapi.c    the game's own XAPI calls */
#ifndef RAW2_INPUT_PRIV_H
#define RAW2_INPUT_PRIV_H

#include <stdint.h>
#include <stdio.h>
#include "raw2_input.h"

#define IN_LOG(...) do { fprintf(stderr, "[INPUT] " __VA_ARGS__); fputc('\n', stderr); fflush(stderr); } while (0)

/* A PC controller, whatever API it came from. Sticks: right / up positive. */
typedef struct in_host_pad {
    uint32_t buttons;           /* 1 << HB_* */
    int16_t  lx, ly, rx, ry;
    uint8_t  lt, rt;
} in_host_pad;

enum {
    HB_A, HB_B, HB_X, HB_Y, HB_LB, HB_RB, HB_START, HB_BACK, HB_L3, HB_R3,
    HB_UP, HB_DOWN, HB_LEFT, HB_RIGHT,
    HB_GUIDE, HB_MISC, HB_PADDLE1, HB_PADDLE2, HB_PADDLE3, HB_PADDLE4, HB_TOUCHPAD,
    HB_COUNT
};

/* ── raw2_input.c ── */
void   in_lock(void);
void   in_unlock(void);
double in_now(void);                        /* milliseconds */
int    in_focused(void);                    /* the player is using the game's window */
int    in_test_run(void);                   /* hidden: no real device is ever asked */

/* ── SDL (raw2_input_sdl.c) ── */
#define IN_SDL_MAX 12
enum { IN_FAM_XBOX, IN_FAM_PS, IN_FAM_SWITCH, IN_FAM_GENERIC };
typedef struct in_sdl_dev {
    uint32_t    handle;         /* SDL's id for this connection; 0 = unused */
    int         family;         /* IN_FAM_*: which pictures */
    int         mapped;         /* SDL knows where its buttons are */
    in_host_pad pad;
    char        name[64];
    char        id[32];         /* the id it is remembered by */
} in_sdl_dev;
int  in_sdl_start(int test);                            /* 1 when SDL3.dll was found; test: made-up controllers only */
int  in_sdl_ready(void);                                /* it has looked once */
int  in_sdl_missed(void);                               /* Windows has a controller SDL cannot show */
int  in_sdl_snapshot(in_sdl_dev *out, int max);
void in_sdl_rumble(uint32_t handle, uint16_t left, uint16_t right);
void in_sdl_stop(void);
void in_sdl_fake_plug(int i, int kind, int on);         /* kind: 0 Xbox, 1 PlayStation, 2 Switch, 3 an unknown stick */
void in_sdl_fake_pad(int i, const in_host_pad *pad);

/* ── XInput, when SDL is not there (raw2_input_xinput.c) ── */
int  in_xi_read(int slot, in_host_pad *out);            /* 1 when slot 0-3 has a pad */
void in_xi_rumble(int slot, uint16_t left, uint16_t right);

/* ── the controllers and the players (raw2_input_dev.c); all under the lock ── */
#define IN_DEV_MAX (IN_SDL_MAX + 4)
typedef struct in_dev {
    int         api;            /* 0 unused, 1 SDL, 2 XInput */
    uint32_t    handle;
    int         family, mapped;
    int         port;           /* 0-3, -1: nobody's */
    int         touched;        /* a button has been pressed on it */
    uint32_t    order;
    in_host_pad pad;
    char        name[64], id[40];
    uint16_t    sent_l, sent_r;
} in_dev;
void    in_dev_refresh(void);
uint32_t in_dev_mask(void);                             /* the ports the game finds a pad on */
in_dev *in_dev_of(int port);
in_dev *in_dev_at(int i);                               /* 0..IN_DEV_MAX-1, NULL when unused */
int     in_dev_keyboard_port(void);                     /* 0-3 */
int     in_dev_test(void);                              /* made-up controllers are in use */
void    in_dev_start_test(void);
void    in_dev_settings(void);                          /* read pN_device again */
void    in_dev_rumble_apply(int on);
void    in_dev_rumble_stop(void);

/* ── bindings (raw2_input_bind.c); all under the lock ── */
enum { IN_KIND_KEYS, IN_KIND_PAD, IN_KIND_STICK, IN_KINDS };
void in_bind_load(void);                                /* the settings, when changed */
void in_bind_pad(int port, raw2_pad *g, int pads, int keys);    /* what the player's devices do now */
void in_bind_script_keys(const int *code, int n);       /* keys a test script holds */
int  in_bind_capture_step(void);                        /* 1: the game must see a resting pad */
void in_bind_wheel(int notches);
void in_bind_reboot(void);
int  in_bind_rumble(int port);                          /* 0..100 */
int  in_bind_in_use_pad(int port);                      /* the player's last touch was on a controller */
void in_bind_unplugged(int port);
int  raw2_input__look(int port, int *code, int n);                /* which button pictures: RAW2_GLYPHS_*, and what each action is on */

/* ── keyboard and mouse (raw2_input_kbm.c) ── */
#define IN_KEY_WHEEL_UP    0x1001
#define IN_KEY_WHEEL_DOWN  0x1002
int         in_key_code(const char *name);              /* 0 when unknown */
const char *in_key_name(int code);                      /* "" when unknown */
int         in_key_down(int code);
int         in_key_any_down(void);                      /* the first key or mouse button down, 0 if none */

#endif
