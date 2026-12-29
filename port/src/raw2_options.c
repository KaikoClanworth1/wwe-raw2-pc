/* raw2_options - the one table of PC options. See raw2_options.h. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "raw2_options.h"
#include "raw2_settings.h"

static const raw2_choice c_onoff[]   = { {0, "OFF"}, {1, "ON"} };
static const raw2_choice c_mode[]    = { {0, "WINDOW"}, {1, "BORDERLESS"}, {2, "FULL SCREEN"} };
static const raw2_choice c_picture[] = { {0, "ORIGINAL"}, {1, "WIDESCREEN"}, {2, "STRETCHED"} };
static const raw2_choice c_aa[]      = { {0, "OFF"}, {1, "FXAA"}, {2, "MSAA 2X"}, {4, "MSAA 4X"}, {8, "MSAA 8X"} };
static const raw2_choice c_scale[]   = { {50, "50%"}, {75, "75%"}, {100, "100%"}, {125, "125%"}, {150, "150%"}, {200, "200%"} };
static const raw2_choice c_aniso[]   = { {1, "NORMAL"}, {2, "2X"}, {4, "4X"}, {8, "8X"}, {16, "16X"} };
static const raw2_choice c_border[]  = { {0, "HIDDEN"}, {1, "SHOWN"} };
static const raw2_choice c_range[]   = { {1, "FULL"}, {0, "CONSOLE"} };
static const raw2_choice c_corner[]  = { {0, "TOP LEFT"}, {1, "TOP RIGHT"}, {2, "BOTTOM LEFT"}, {3, "BOTTOM RIGHT"} };
static const raw2_choice c_size[]    = { {1, "SMALL"}, {2, "MEDIUM"}, {3, "LARGE"} };

static const raw2_choice c_dead[]    = { {15, "15%"}, {25, "25%"}, {40, "40%"}, {50, "50%"}, {60, "60%"}, {70, "70%"} };

#define CH(c) c, (int)(sizeof c / sizeof c[0]), 0, 0
#define GFX RAW2_PAGE_GRAPHICS, RAW2_OPT_CHOICE
#define OVL RAW2_PAGE_OVERLAY, RAW2_OPT_CHOICE

static const raw2_option s_opt[] = {
    { GFX, "display", "mode", "DISPLAY MODE", "Window, borderless window or full screen.", 1, CH(c_mode) },
    { RAW2_PAGE_GRAPHICS, RAW2_OPT_RESOLUTION, "display", "width", "RESOLUTION",
      "Size of the picture. Desktop is your screen's own.", 0, NULL, 0, 0, 0 },
    { GFX, "display", "vsync", "VSYNC", "Show every frame whole, without tearing.", 1, CH(c_onoff) },
    { GFX, "display", "widescreen", "PICTURE", "Widescreen shows more of the arena in matches.", 1, CH(c_picture) },
    { GFX, "display", "aa", "ANTI-ALIASING", "Smoother edges. Needs a faster graphics card.", 4, CH(c_aa) },
    { GFX, "display", "render_scale", "RENDER SCALE", "Above 100% is sharper, below 100% is faster.", 100, CH(c_scale) },
    { GFX, "display", "anisotropy", "TEXTURE FILTERING", "Keep surfaces seen at an angle sharp.", 16, CH(c_aniso) },
    { RAW2_PAGE_GRAPHICS, RAW2_OPT_SLIDER, "display", "brightness", "BRIGHTNESS",
      "Brightness on this PC. 100 is the original.", 100, NULL, 0, 50, 150 },
    { GFX, "display", "border", "TV BORDER", "Black edge that a television would hide.", 0, CH(c_border) },
    { GFX, "display", "full_range", "COLOUR RANGE", "Full is right for a PC screen.", 1, CH(c_range) },
    { GFX, "game", "blood", "BLOOD", "Hard hits to the head can draw blood.", 0, CH(c_onoff) },

    { OVL, "overlay", "fps", "FPS", "Show the frames drawn each second.", 0, CH(c_onoff) },
    { OVL, "overlay", "frametime", "FRAME TIME", "Show how long each frame takes.", 0, CH(c_onoff) },
    { OVL, "overlay", "cpu", "CPU", "Show how busy the processor is.", 0, CH(c_onoff) },
    { OVL, "overlay", "gpu", "GPU", "Show how busy the graphics card is.", 0, CH(c_onoff) },
    { OVL, "overlay", "memory", "MEMORY", "Show how much memory the game is using.", 0, CH(c_onoff) },
    { OVL, "overlay", "input", "INPUT", "Show the buttons that are being pressed.", 0, CH(c_onoff) },
    { OVL, "overlay", "corner", "CORNER", "Where on the screen the overlay is shown.", 0, CH(c_corner) },
    { OVL, "overlay", "size", "SIZE", "Size of the overlay.", 2, CH(c_size) },

    { RAW2_PAGE_CONTROLS, RAW2_OPT_CHOICE, "controls", "stick_zone", "STICK DEAD ZONE",
      "Raise it if a wrestler moves by himself.", 40, CH(c_dead) },
};
#define OPTIONS ((int)(sizeof s_opt / sizeof s_opt[0]))

const raw2_option *raw2_options(int *count) { if (count) *count = OPTIONS; return s_opt; }

const raw2_option *raw2_option_at(int page, int n)
{
    int i;
    for (i = 0; i < OPTIONS; i++)
        if (s_opt[i].page == page && n-- == 0)
            return &s_opt[i];
    return NULL;
}

/* ── the screen's resolutions ────────────────────────────────────────────── */

#define RES_MAX 10
static struct { int w, h; char text[24]; } s_res[RES_MAX];
static int s_res_n;

static int res_cmp(const void *a, const void *b)
{
    const int *x = a, *y = b;
    return x[0] != y[0] ? x[0] - y[0] : x[1] - y[1];
}

/* "DESKTOP", then the nine largest sizes the screen offers, and the one in the file if it is another. */
static void res_list(void)
{
    static int size[256][2];
    DEVMODEA m;
    int i, j, n = 0, w = raw2_setting_int("display", "width", 0), h = raw2_setting_int("display", "height", 0);
    if (s_res_n) return;
    memset(&m, 0, sizeof m);
    m.dmSize = sizeof m;
    for (i = 0; EnumDisplaySettingsA(NULL, i, &m) && n < 255; i++) {
        if (m.dmPelsWidth < 640 || m.dmPelsHeight < 480 || m.dmPelsWidth <= m.dmPelsHeight) continue;
        for (j = 0; j < n; j++) if (size[j][0] == (int)m.dmPelsWidth && size[j][1] == (int)m.dmPelsHeight) break;
        if (j == n) { size[n][0] = (int)m.dmPelsWidth; size[n++][1] = (int)m.dmPelsHeight; }
    }
    if (w > 0 && h > 0) {
        for (j = 0; j < n; j++) if (size[j][0] == w && size[j][1] == h) break;
        if (j == n) { size[n][0] = w; size[n++][1] = h; }
    }
    qsort(size, n, sizeof size[0], res_cmp);
    /* (a screen offers thirty sizes: keep the common shapes first when there are too many) */
    while (n > RES_MAX - 1) {
        static const int keep[][2] = { {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}, {640, 480}, {1024, 768} };
        int drop = -1, pass;
        for (pass = 0; pass < 2 && drop < 0; pass++)
            for (i = 0; i < n - 1; i++) {
                for (j = 0; j < (int)(sizeof keep / sizeof keep[0]); j++)
                    if (size[i][0] == keep[j][0] && size[i][1] == keep[j][1]) break;
                if ((pass || j == (int)(sizeof keep / sizeof keep[0])) && !(size[i][0] == w && size[i][1] == h)) { drop = i; break; }
            }
        if (drop < 0) drop = 0;
        memmove(size[drop], size[drop + 1], (n - 1 - drop) * sizeof size[0]);
        n--;
    }
    strcpy_s(s_res[0].text, sizeof s_res[0].text, "DESKTOP");
    for (i = 0; i < n; i++) {
        s_res[i + 1].w = size[i][0];
        s_res[i + 1].h = size[i][1];
        sprintf_s(s_res[i + 1].text, sizeof s_res[0].text, "%d x %d", size[i][0], size[i][1]);
    }
    s_res_n = n + 1;
}

/* ── values ──────────────────────────────────────────────────────────────── */

int raw2_option_choices(const raw2_option *o)
{
    if (o->kind == RAW2_OPT_RESOLUTION) { res_list(); return s_res_n; }
    return o->choices;
}

const char *raw2_option_choice_text(const raw2_option *o, int i)
{
    if (i < 0 || i >= raw2_option_choices(o)) return "";
    return o->kind == RAW2_OPT_RESOLUTION ? s_res[i].text : o->choice[i].text;
}

int raw2_option_value(const raw2_option *o)
{
    int v = raw2_setting_int(o->section, o->key, o->def);
    if (o->kind == RAW2_OPT_SLIDER) v = v < o->min ? o->min : v > o->max ? o->max : v;
    return v;
}

void raw2_option_set_value(const raw2_option *o, int v) { raw2_setting_set_int(o->section, o->key, v); }

int raw2_option_index(const raw2_option *o)
{
    int i, best = 0, v;
    if (o->kind == RAW2_OPT_RESOLUTION) {
        int w = raw2_setting_int("display", "width", 0), h = raw2_setting_int("display", "height", 0);
        res_list();
        for (i = 0; i < s_res_n; i++) if (s_res[i].w == w && s_res[i].h == h) return i;
        return 0;
    }
    v = raw2_option_value(o);
    for (i = 1; i < o->choices; i++)
        if (abs(o->choice[i].value - v) < abs(o->choice[best].value - v)) best = i;
    return best;
}

void raw2_option_set_index(const raw2_option *o, int i)
{
    if (i < 0 || i >= raw2_option_choices(o)) return;
    if (o->kind == RAW2_OPT_RESOLUTION) {
        raw2_setting_set_int("display", "width", s_res[i].w);
        raw2_setting_set_int("display", "height", s_res[i].h);
    } else
        raw2_option_set_value(o, o->choice[i].value);
}

void raw2_option_text(const raw2_option *o, char *out, int n)
{
    if (o->kind == RAW2_OPT_SLIDER) sprintf_s(out, n, "%d", raw2_option_value(o));
    else strcpy_s(out, n, raw2_option_choice_text(o, raw2_option_index(o)));
}

void raw2_options_defaults(int page)
{
    int i;
    for (i = 0; i < OPTIONS; i++) {
        if (s_opt[i].page != page) continue;
        if (s_opt[i].kind == RAW2_OPT_RESOLUTION) raw2_option_set_index(&s_opt[i], 0);
        else raw2_option_set_value(&s_opt[i], s_opt[i].def);
    }
    raw2_settings_save_soon();
}
