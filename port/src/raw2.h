/* raw2.h - what the port's areas offer each other (see docs/AREAS.md).
 * Add your area's declarations in its own block; don't rewrite others'. */
#ifndef RAW2_H
#define RAW2_H

/* ---- Menu: the settings store -------------------------------------------
 * raw2_setting_int/float/str(section, key, default), setters, change
 * callbacks, raw2_settings_save(). Saved to raw2_settings.ini beside the exe;
 * RAW2_<SECTION>_<KEY> in the environment overrides a value for a test run. */
#include "raw2_settings.h"

/* ---- Graphics ------------------------------------------------------------
 * raw2_screenshot: the next frame shown is written to `path` as a PNG (at
 * the size the game is drawn at); returns 0 only for a bad path. The file is
 * there one frame later -- raw2_screenshot_count() goes up when it is.
 * raw2_gpu_info: the graphics card and its memory, for the memory page and
 * reports; 0 if the device is not up yet (the names are still filled in).
 * raw2_fps: frames shown per second, over the last second. */
#include <stdint.h>
struct raw2_gpu_info {
    char     adapter[128];          /* "NVIDIA GeForce RTX ..." */
    char     api[32];               /* "Direct3D 11" */
    int      render_width, render_height;   /* what the game is drawn at now */
    uint64_t vram_total;            /* the card's dedicated memory, bytes */
    uint64_t vram_budget;           /* what Windows lets this game use of it now */
    uint64_t vram_used_by_game;     /* what this game uses of it now */
    uint64_t shared_total;          /* system memory the card may borrow */
    uint64_t shared_used_by_game;
};
int   raw2_screenshot(const char *path);
int   raw2_screenshot_count(void);
int   raw2_gpu_info(struct raw2_gpu_info *out);
float raw2_fps(void);
/* Brightness: the game's own setting (its Options -> Display slider, the
 * console variable "gamma"), which the renderer applies to every frame shown.
 * A slider position 0..100: 50 is the picture as the game draws it, higher is
 * brighter (75 and above are the same: the game's limit), lower darker. The
 * game keeps it in its own saved settings. raw2_brightness: -1 before the
 * game has its options. Game thread. */
int   raw2_brightness(void);
void  raw2_brightness_set(int slider);
/* raw2_quit: the way out (the menu's Exit; the window's close button calls it
 * too). Saves the settings, calls what raw2_on_quit registered (newest first,
 * up to 8), ends the process. Any thread.
 * The window also gives Menu its WM_CHAR (raw2_menu_char) and Controls the
 * mouse wheel, the cursor capture and raw2_input_frame() once a frame. */
/* Overlay: the port's own text and rectangles over the game's picture, for
 * Menu's and Logs' pages and messages. Immediate mode: ask again every frame
 * for what should be on screen (any thread). Coordinates and sizes are in the
 * game's 640x480 screen whatever the picture's real size; colours are
 * 0xAARRGGBB; `height` is the letter height. Part of the frame, so also in
 * screenshots. raw2_overlay_text_width: for centring and right-aligning. */
void  raw2_overlay_rect(float x, float y, float w, float h, uint32_t argb);
void  raw2_overlay_text(float x, float y, float height, uint32_t argb, const char *text);
float raw2_overlay_text_width(float height, const char *text);
void  raw2_quit(void);
void  raw2_on_quit(void (*fn)(void));

/* ---- Menu: the PC pages in the game's own menus (raw2_menu.c) -------------
 * raw2_menu_char: a character typed on the keyboard (the window's WM_CHAR;
 * 8 = backspace), for the Report a Problem text. Game thread or window thread.
 * raw2_menu_page_open: 1 while a PC page is on screen. */
void raw2_menu_char(unsigned ch);
int  raw2_menu_page_open(void);

/* ---- Controls: the game's pads (docs/controls.md) --------------------------
 * Logs:     raw2_input_record_begin(path) / _end(), raw2_input_playback(path)
 * Menu:     raw2_input_action_count/label, _binding_text, _capture_begin/_state,
 *           _binding_clear, _bindings_reset, _device_name
 * Graphics: raw2_input_frame() once per presented frame, raw2_input_wheel(),
 *           raw2_input_mouse_captured()
 * Tests:    RAW2_PAD_SCRIPT, raw2_input_script_mark("menu") */
#include "raw2_input.h"

#include <stddef.h>

/* ── Logs → everyone ───────────────────────────────────────────────────────
 * raw2_log: one line into Logs\\session_<date>.txt ("[  12.345 f702] [area] text"),
 * from any thread, at any time (also before main's raw2_log_init). A test run
 * also gets the line on stderr. `area` is a short lower-case word: "gfx",
 * "audio", "input", "menu", "boot", ... A trailing newline is not needed.
 *
 * raw2_trail: one event in the record of what the player did (in the log, and
 * the last ones in every report). `event` is one word; the rest is "key=value" pairs:
 *     raw2_trail("menu", "screen=%s", name);
 *     raw2_trail("setting", "%s.%s=%s", section, key, value); */
void raw2_log(const char *area, const char *fmt, ...);
void raw2_trail(const char *event, const char *fmt, ...);
/* raw2_problem: something went wrong. One line in Logs\\problems.txt with where in the
 * game it was, and in the log; the same again is only counted. `kind` is one word. */
void raw2_problem(const char *kind, const char *fmt, ...);

/* ── Logs → Menu ───────────────────────────────────────────────────────────
 * Report a Problem: makes Logs\reports\RAW2 report <date>.zip with the player's
 * words, the logs, a picture and the state of the game. Takes about a second;
 * any thread, but best not the game's (the picture is then the next frame).
 * Returns 1 and the zip's path. Nothing is sent. F8 does the same.
 * raw2_report_last_path(): the newest zip of this run ("" if none). */
int raw2_report_save(const char *category, const char *details, char *zip_path, int n);
const char *raw2_report_last_path(void);

/* Memory statistics, cheap enough to call every frame (sampled once a second
 * on a thread of its own). Sizes in bytes; 0 = not known. */
struct raw2_mem {
    /* the PC */
    uint64_t ram_total, ram_available;
    /* this game */
    uint64_t proc_working_set;          /* Task Manager, Details: "Working set (memory)" */
    uint64_t proc_private_working_set;  /* Task Manager's "Memory" column */
    uint64_t proc_commit;               /* "Commit size" */
    uint64_t proc_peak_working_set;
    /* the graphics card the game draws with */
    char gpu_name[128];
    uint64_t vram_total;                /* dedicated video memory */
    uint64_t vram_used_system;          /* in use by every program (0 if Windows won't say) */
    uint64_t vram_used;                 /* in use by this game */
    uint64_t vram_budget;               /* what Windows lets this game use right now */
    uint64_t vram_shared_used;          /* this game's use of shared (system) memory */
    /* the game's own memory: the Xbox's 64 MB as the game sees it */
    uint64_t guest_ram_total;
    int game_heap_valid;                /* 0 until the game's allocator is up */
    uint64_t game_heap_used;            /* bytes the game has allocated */
    uint64_t game_heap_peak;
    uint32_t game_heap_allocs;          /* live allocations */
};
void raw2_mem_stats(struct raw2_mem *out);
#define RAW2_HAVE_MEM_STATS 1


#endif
