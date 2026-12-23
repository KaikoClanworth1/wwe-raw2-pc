/**
 * Controls: the PC side of the game's pads. See docs/controls.md.
 *
 * Everything the game reads from a controller passes through ONE function,
 * raw2_input_poll(port, &pad): PC controllers (XInput, SDL), keyboard and
 * mouse, the test script (RAW2_PAD_SCRIPT), recording and playback all meet
 * there. The XAPI replacements in raw2_input_xapi.c only call it.
 */
#ifndef RAW2_INPUT_H
#define RAW2_INPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RAW2_PORTS 4

/* One Xbox pad, exactly as XINPUT_GAMEPAD lays it out on the console (18 bytes). */
#pragma pack(push, 1)
typedef struct raw2_pad {
    uint16_t buttons;       /* RAW2_BTN_* */
    uint8_t  analog[8];     /* RAW2_AN_*: A B X Y Black White LT RT, 0-255 */
    int16_t  lx, ly;        /* left stick, up/right positive */
    int16_t  rx, ry;        /* right stick */
} raw2_pad;
#pragma pack(pop)

#define RAW2_BTN_UP      0x0001
#define RAW2_BTN_DOWN    0x0002
#define RAW2_BTN_LEFT    0x0004
#define RAW2_BTN_RIGHT   0x0008
#define RAW2_BTN_START   0x0010
#define RAW2_BTN_BACK    0x0020
#define RAW2_BTN_LSTICK  0x0040
#define RAW2_BTN_RSTICK  0x0080
enum { RAW2_AN_A, RAW2_AN_B, RAW2_AN_X, RAW2_AN_Y, RAW2_AN_BLACK, RAW2_AN_WHITE, RAW2_AN_LT, RAW2_AN_RT };

/* ── the one per-poll function ───────────────────────────────────────────── */

/* The pad on `port` (0-3) right now. Returns 1 when the port has a pad, 0 when
 * it is empty (pad is then all zero). Thread-safe. */
int raw2_input_poll(int port, raw2_pad *pad);

/* Which ports have a pad (bit per port). Port 0 always does: the keyboard. */
uint32_t raw2_input_connected(void);

/* The pad as the game last read it; does not poll anything. */
void raw2_input_last(int port, raw2_pad *pad);

/* Rumble for the PC controller on `port`, 0-65535 each (left = low frequency). */
void raw2_input_rumble(int port, uint16_t left, uint16_t right);

/* Graphics calls this once per presented frame: the frame clock of scripts and
 * recordings. (Until it does, a "frame" is one poll of port 0.) */
void raw2_input_frame(void);

/* Graphics forwards WM_MOUSEWHEEL here (delta / 120 notches) so the wheel can be bound. */
void raw2_input_wheel(int notches);

int raw2_input_mouse_captured(void);            /* always 0: the mouse is never taken */

/* 1 in the menus and the pause menu, 2 at the title, 0 while wrestling. */
int raw2_input__in_menu(void);

/* Menu: 1 while the player writes a text. Keys are then only Enter (A), Escape (B), up and down; no letter is a button. */
void raw2_input_typing(int on);

/* Which button pictures suit what the player on this port (0-3) touched last. */
enum { RAW2_GLYPHS_XBOX, RAW2_GLYPHS_PS, RAW2_GLYPHS_SWITCH, RAW2_GLYPHS_KEYS, RAW2_GLYPHS_STICK };
int raw2_input_glyph_set(int port);

/* ── tests: scripted input ───────────────────────────────────────────────── */

/* A named moment for `after <name>` lines in a pad script ("menu", "level"...). */
void raw2_input_script_mark(const char *name);
/* Load a script from text (what RAW2_PAD_SCRIPT does at start). Returns the number of events. */
int raw2_input_script_load_text(const char *text);
int raw2_input_script_load_file(const char *path);
/* 1 when every scripted event has played. */
int raw2_input_script_done(void);

/* ── Logs: record and replay what the player did ─────────────────────────── */

/* Start writing every pad the game reads to `path` (see docs/controls.md for
 * the format). Returns 1 on success. Ends an earlier recording first. */
int  raw2_input_record_begin(const char *path);
void raw2_input_record_end(void);
int  raw2_input_recording(void);
/* Write what has been recorded so far to the file (it stays open). */
void raw2_input_record_flush(void);

/* Feed the game a recording instead of the player until it runs out.
 * Returns 1 when the file was loaded. */
int  raw2_input_playback(const char *path);
void raw2_input_playback_stop(void);
int  raw2_input_playback_active(void);

/* ── Menu: devices, players, bindings. Players are 1-4 here. ──────────────── */

#define RAW2_INPUT_PLAYERS_API 1     /* the functions below are here */
typedef struct raw2_input_device {
    char id[40];            /* what raw2_input_assign takes */
    char name[64];          /* for the screen: "Xbox Series X Controller", an equal second one "... (2)" */
    char kind[16];          /* keyboard, xbox, playstation, switch, other */
    int  connected;         /* 0: a player's chosen controller that is not plugged in now */
    int  player;            /* who has it, 0 nobody */
} raw2_input_device;
/* The keyboard first, then the controllers in the order they came. Returns how many. */
int         raw2_input_devices(raw2_input_device *out, int max);
/* "auto", "none", "keyboard" or a device's id; saved. A device has one player: whoever had it goes to "auto". */
void        raw2_input_assign(int player, const char *id);
const char *raw2_input_assigned(int player);
const char *raw2_input_device_name(int player);     /* what the player has now, "" nothing */

/* Actions are the Xbox pad's inputs. Text, capture, clear and reset work on the device the player touched last
 * (keyboard or controller): each player has own bindings for each. */
int         raw2_input_action_count(void);
const char *raw2_input_action_name(int a);          /* for the screen: "A button" */
const char *raw2_input_action_label(int a);         /* the same text */
void        raw2_input_binding_text(int player, int a, char *out, int n);   /* "Cross", "K / Right click", "" */
/* Waits for a key or controller input of that player; meanwhile the game sees resting pads. An input that already
 * does something else changes places with this one: raw2_input_capture_message() then says so. Saved at once. */
void        raw2_input_capture_begin(int player, int a);
int         raw2_input_capture_poll(void);          /* 0 waiting, 1 taken, -1 Escape or 8 s passed */
const char *raw2_input_capture_message(void);
void        raw2_input_capture_cancel(void);
void        raw2_input_bindings_reset(int player);
void        raw2_input_binding_clear(int player, int a);

#ifdef __cplusplus
}
#endif
#endif
