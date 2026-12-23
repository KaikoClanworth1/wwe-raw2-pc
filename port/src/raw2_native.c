/**
 * The native renderer, game side (docs/graphics.md).
 *
 * The game draws through the Xbox Direct3D 8 library it was linked with
 * (XDK 4432), translated with the rest of the code. Nothing emulates the
 * Xbox GPU: the library runs in its own no-GPU mode (raw2_native_gpuwait.c)
 * and keeps doing what it does well -- resources, Lock/Unlock, the device
 * state. Its draw calls are hooked here; each one reads the state the library
 * holds at that moment (render states, texture stages, bound textures,
 * streams, the vertex shader) and hands the draw to the backend
 * (xboxrecomp/src/kernel/nv2a_native.inc), which draws it through the GPU
 * layer (Direct3D 11).
 *
 * Debug switches (environment): RAW2_NATIVE_LOG=1 a summary every 2 s,
 * RAW2_NATIVE_LOG=f<frame> that frame draw by draw, RAW2_D3D_DRAWS=1 also
 * runs the library's own draws (they only fill the pushbuffer).
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "recomp_types.h"
#include "gpu.h"
#include "raw2.h"
#include "raw2_native.h"

/* the backend (nv2a_native.inc, nv2a_pb_d3d11.inc) */
typedef struct { uint32_t va, stride, fmt; } NativeAttr;
typedef struct { uint32_t res, palette, data, format; GpuTexture *srv; } NativeTex;
typedef struct {
    uint32_t prim, count, index_va;
    NativeAttr attr[16];
    int passthrough;
    uint32_t vp_start;
    NativeTex tex[4];
    int pixel_shader;
    const uint32_t *rs, *tss;
    float clip_min, clip_max;
    int scratch;                       /* Draw...UP: the game reuses the memory within a frame */
    int samples;                       /* the target's samples a pixel */
} NativeDraw;
int  nv2a_native_draw(const NativeDraw *d, GpuTexture *rt, GpuTexture *ds,
                      uint32_t pw, uint32_t ph, uint32_t sw, uint32_t sh);
void nv2a_native_vp_load(uint32_t slot, const uint32_t *code, uint32_t dwords);
void nv2a_native_const(uint32_t slot, const float *v, uint32_t vectors);
void nv2a_native_const_get(uint32_t slot, float out[4]);
void nv2a_native_stats(unsigned long long out[4]);
uint32_t nv2a_native_resolve(uint32_t phys);
void nv2a_native_rs_layout(int first_deferred, int first_complex);
void nv2a_native_prewarm(void);
void nv2a_native_crop(float x, float y, float w, float h);
void nv2a_native_interp_setup(int on, GpuTexture *main);
void nv2a_native_interp_frame_end(void);
void nv2a_native_interp_clear(GpuTexture *rt, unsigned flags, const float c[4], float z, uint8_t stencil);
void nv2a_native_quality(int aniso, int samples);
void nv2a_native_const_mirror(void *host);
int  nv2a_gpu_stretch(GpuTexture *target, GpuTexture *tex);
int  nv2a_gpu_fxaa(GpuTexture *target, GpuTexture *tex);
int  nv2a_gpu_native_begin(void);
void nv2a_gpu_native_scale(float *sx, float *sy);
void nv2a_gpu_native_present(GpuTexture *tex, uint32_t w, uint32_t h, uint32_t pw, uint32_t ph);
uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);

#define GUEST_W 640
#define GUEST_H 480

static int s_up;                             /* the device is up */
static int s_log = -1;
static long s_detail_frame = -1;
static double s_detail_time;
static const char *s_detail_next;            /* ... and the ones after it */
static unsigned long s_frame;

enum { PATH_INDEXED, PATH_UP, PATH_VERTICES, PATH_CLEAR, PATH_RT, PATH_COUNT };
static const char *k_path[PATH_COUNT] = { "indexed", "up", "vertices", "clear", "rendertarget" };
static unsigned s_count[PATH_COUNT], s_verts, s_ff_skipped, s_no_target;

static int log_on(void)
{
    if (s_log < 0) {
        const char *e = getenv("RAW2_NATIVE_LOG");
        s_log = e ? 1 : 0;
        if (e && *e == 'f')
            s_detail_frame = atol(e + 1);
        if (e && *e == 't')                      /* t<seconds>[,<seconds>...]: the first frame that long after this process started */
            s_detail_time = atof(s_detail_next = e + 1);
    }
    return s_log;
}

/* ── the picture options ([display], docs/graphics.md) ─────────────────
 * Read when one has changed, applied between two frames (options_apply). */
static struct {
    int aa;                                  /* 0 off, 1 FXAA, 2 / 4 / 8 samples a pixel (no more than the card has) */
    int scale;                               /* the 3D picture's size against the frame's, per cent */
    int aniso;
    int brightness;                          /* 50 .. 150, 100 as the game has it */
    int border, full_range;
} s_opt = { 0, 100, 1, 100, 0, 1 };
static volatile LONG s_opt_dirty = 1;

static void on_option(const char *section, const char *key, void *user)
{
    (void)section; (void)key; (void)user;
    InterlockedExchange(&s_opt_dirty, 1);
}

static int within(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void options_read(void)
{
    int aa = raw2_setting_int("display", "aa", 4), most = gpu_max_samples();
    s_opt.aa = aa <= 0 ? 0 : aa == 1 ? 1 : aa < 4 ? 2 : aa < 8 ? 4 : 8;
    while (s_opt.aa > 1 && s_opt.aa > most)
        s_opt.aa /= 2;                       /* (a card without multisampling: 8, 4, 2, then FXAA) */
    s_opt.scale = within(raw2_setting_int("display", "render_scale", 100), 50, 200);
    s_opt.aniso = within(raw2_setting_int("display", "anisotropy", 16), 1, 16);
    s_opt.brightness = within(raw2_setting_int("display", "brightness", 100), 50, 150);
    s_opt.border = raw2_setting_int("display", "border", 0) != 0;
    s_opt.full_range = raw2_setting_int("display", "full_range", 1) != 0;
    nv2a_native_quality(s_opt.aniso, s_opt.aa > 1 ? s_opt.aa : 1);
    if (getenv("RAW2_SET_SCRIPT")) {             /* (testing: "150 display.test=1", see nv2a_native_test) */
        void nv2a_native_test(int flags);
        nv2a_native_test(raw2_setting_int("display", "test", 0));
    }
    raw2_log("gfx", "picture: anti-aliasing %s, 3D at %d%%, anisotropic filtering %dx, brightness %d%s%s",
             s_opt.aa == 0 ? "off" : s_opt.aa == 1 ? "FXAA" : s_opt.aa == 2 ? "MSAA 2x" : s_opt.aa == 4 ? "MSAA 4x" : "MSAA 8x",
             s_opt.scale, s_opt.aniso, s_opt.brightness, s_opt.border ? ", television border" : "",
             s_opt.full_range ? "" : ", console levels");
}

/* ── targets ─────────────────────────────────────────────────────────── */

static struct { GpuTexture *tex, *z; uint32_t pw, ph; } s_fb;   /* the frame, at the output scale */

static GpuTexture *make_target(uint32_t pw, uint32_t ph, int depth, int samples)
{
    GpuTextureDesc td;
    memset(&td, 0, sizeof td);
    td.width = pw; td.height = ph; td.mips = 1;
    td.samples = (uint32_t)samples;
    td.format = depth ? GPU_FMT_D24S8 : GPU_FMT_BGRA8;
    td.flags = depth ? GPU_TEX_DEPTH : GPU_TEX_TARGET | (samples > 1 ? 0 : GPU_TEX_SAMPLED);
    return gpu_texture_create(&td, NULL);
}

static int fb_ready(void)
{
    float sx, sy;
    uint32_t pw, ph;
    GpuTexture *tex;
    if (!s_up)
        return 0;
    nv2a_gpu_native_scale(&sx, &sy);
    pw = (uint32_t)(GUEST_W * sx + 0.5f);
    ph = (uint32_t)(GUEST_H * sy + 0.5f);
    if (s_fb.tex && s_fb.pw == pw && s_fb.ph == ph)
        return 1;
    if (!(tex = make_target(pw, ph, 0, 1)))
        return s_fb.tex != NULL;                 /* (no memory for it: the size it has) */
    if (s_fb.tex) {
        nv2a_gpu_stretch(tex, s_fb.tex);         /* the game does not always draw the next frame whole */
        gpu_texture_release(s_fb.tex);
    } else {
        float black[4] = { 0, 0, 0, 1 };
        gpu_clear_target(tex, black);
    }
    if (s_fb.z) gpu_texture_release(s_fb.z);
    s_fb.tex = tex;
    if ((s_fb.z = make_target(pw, ph, 1, 1)) != NULL)
        gpu_clear_depth(s_fb.z, GPU_CLEAR_DEPTH | GPU_CLEAR_STENCIL, 1.0f, 0);
    s_fb.pw = pw;
    s_fb.ph = ph;
    raw2_log("gfx", "frame %ux%u", pw, ph);
    return 1;
}

/* The frame as it is shown: the game's frame, or -- when the game has set a
 * gamma ramp that changes something -- that frame through the ramp, in a
 * target of its own (the game's frame is left as drawn: it is not always
 * drawn again before the next Swap). Port text, frame dumps and the window
 * all take the shown frame. */
static uint8_t s_ramp[768], s_ramp_game[768];
static int s_ramp_on;

/* The game's normal ramp runs from 15 to 239 (its fades go down from there):
 * levels for a television's video signal, where black is about 16 and white
 * about 235. On a monitor that is a grey black and a dull white, so that
 * range is spread back over 0..255 ([display] full_range = 0: the ramp as the
 * game sets it). */
static void ramp_update(void)
{
    int i, same = 1, full = s_opt.full_range;
    /* The player's brightness bends the curve between black and white, which both stay where they are: the game's
     * fades, which pull this ramp down to nothing, still end in black. */
    double bend = pow(2.0, (100 - s_opt.brightness) / 62.5);
    for (i = 0; i < 768; i++) {
        double v = s_ramp_game[i];
        int o;
        if (full)
            v = (v - 15.0) * 255.0 / 224.0;
        v = v < 0.0 ? 0.0 : v > 255.0 ? 255.0 : v;
        if (s_opt.brightness != 100)
            v = 255.0 * pow(v / 255.0, bend);
        o = (int)(v + 0.5);
        if (abs(o - (i & 255)) > (full ? 2 : 0))
            same = 0;
        s_ramp[i] = (uint8_t)o;
    }
    s_ramp_on = !same;
}
static GpuTexture *s_shown;
static uint32_t s_shown_w, s_shown_h;
static int s_shown_ok;

int nv2a_gpu_gamma_ramp(GpuTexture *target, GpuTexture *src_tex, const uint8_t *ramp);

static void gamma_frame(void)
{
    static int off = -1;
    s_shown_ok = 0;
    if (off < 0)
        off = getenv("RAW2_NO_GAMMA") != NULL;       /* (testing: the game's ramp ignored, as before) */
    if (!s_ramp_on || off || !s_fb.tex)
        return;
    if (!s_shown || s_shown_w != s_fb.pw || s_shown_h != s_fb.ph) {
        if (s_shown)
            gpu_texture_release(s_shown);
        if (!(s_shown = make_target(s_fb.pw, s_fb.ph, 0, 1)))
            return;
        s_shown_w = s_fb.pw; s_shown_h = s_fb.ph;
    }
    s_shown_ok = nv2a_gpu_gamma_ramp(s_shown, s_fb.tex, s_ramp);
}

static GpuTexture *shown(void)
{
    return s_shown_ok && s_shown ? s_shown : s_fb.tex;
}

void raw2_native_frame_size(uint32_t *w, uint32_t *h)
{
    *w = s_fb.pw;
    *h = s_fb.ph;
}

GpuTexture *raw2_native_frame_texture(void)
{
    return shown();
}

/* Render-to-texture: a GPU target per guest surface the game renders into
 * (keyed by the surface's memory), sampled instead of that memory when a
 * texture over the same memory is bound.
 *
 * The 3D picture (a 512x512 target with depth-tested drawing in it: `scene`)
 * is the one the picture options are about. With anti-aliasing it is drawn
 * into a target of its own, `draw` -- multisampled, or for FXAA a plain one --
 * and goes into `tex` when the game samples it and it has been drawn on since
 * (rt_sampled): once a frame, twice with an effect that looks at the picture.
 * The HUD and the menus' text are laid over that in the frame itself. */
typedef struct {
    uint32_t data, w, h, pw, ph;
    GpuTexture *tex;                         /* what is sampled */
    GpuTexture *draw, *z;                    /* what is drawn into: `tex` itself when there is no anti-aliasing */
    int samples, fxaa, scene, dirty;
    GpuTexture *self;                        /* a copy, for a draw into this target that samples it too */
    DWORD last_use;
} NativeRT;
/* Many: the game draws some pictures once and uses them for minutes (the light on the ring's mat is two of them), and
 * makes others by the dozen meanwhile (128x128, from some twenty seconds into a match). With room for 32 the oldest went
 * first, the light with them, and the mat turned dark grey. They go when the game frees their memory (rt_drop_freed). */
#define NATIVE_RTS 256
static NativeRT s_rts[NATIVE_RTS];
static int s_rts_n;                          /* the table is in use up to here */
static int s_rts_stale;                      /* sizes or kinds may not be what the options ask for */
static uint32_t s_scene_at;                  /* the 3D picture's memory, when last seen */
static uint32_t s_backbuffer;                /* the surface object shown at Swap */
static int s_match;                          /* a match is on screen, not a menu (below) */

static void surface_size(uint32_t surf, uint32_t *w, uint32_t *h)
{
    uint32_t size = MEM32(surf + 0x10), fmt = MEM32(surf + 0xC);
    if (size) {
        *w = (size & 0xFFF) + 1;
        *h = ((size >> 12) & 0xFFF) + 1;
    } else {
        *w = 1u << ((fmt >> 20) & 0xF);
        *h = 1u << ((fmt >> 24) & 0xF);
    }
}

static void rt_release(NativeRT *r)
{
    if (r->draw && r->draw != r->tex) gpu_texture_release(r->draw);
    if (r->tex) gpu_texture_release(r->tex);
    if (r->z) gpu_texture_release(r->z);
    if (r->self) gpu_texture_release(r->self);
    memset(r, 0, sizeof *r);
}

/* What a target should be under the options as they are now. */
static void rt_want(const NativeRT *r, uint32_t *pw, uint32_t *ph, int *samples, int *fxaa)
{
    float sx, sy;
    nv2a_gpu_native_scale(&sx, &sy);
    if (r->w == 512 && r->h == 512) {
        /* the 3D picture, which the game stretches over the whole screen
         * afterwards: a pixel of it for each pixel of the frame (times the
         * player's render scale; the menus, whose text is drawn into it,
         * are never drawn smaller than the frame) */
        int scale = s_match || s_opt.scale > 100 ? s_opt.scale : 100;
        *pw = (s_fb.pw * (uint32_t)scale + 50) / 100;
        *ph = (s_fb.ph * (uint32_t)scale + 50) / 100;
        while (*pw > 16384 || *ph > 16384) { *pw /= 2; *ph /= 2; }
    } else {
        *pw = (uint32_t)(r->w * sx + 0.5f);
        *ph = (uint32_t)(r->h * sy + 0.5f);
    }
    *samples = r->scene && s_opt.aa > 1 ? s_opt.aa : 1;
    *fxaa = r->scene && s_opt.aa == 1;
}

/* Its textures, made (or made again, keeping the picture). */
static int rt_make(NativeRT *r)
{
    uint32_t pw, ph;
    int samples, fxaa;
    NativeRT n = *r;
    static const float black[4] = { 0, 0, 0, 0 };
    rt_want(r, &pw, &ph, &samples, &fxaa);
    if (r->tex && r->pw == pw && r->ph == ph && r->samples == samples && r->fxaa == fxaa)
        return 1;
    n.tex = make_target(pw, ph, 0, 1);
    n.draw = samples > 1 || fxaa ? make_target(pw, ph, 0, samples) : n.tex;
    if (n.tex && !n.draw) {                      /* no memory for the anti-aliased one: do without */
        raw2_log("gfx", "render target %08X: no memory for %d samples at %ux%u", r->data, samples, pw, ph);
        n.draw = n.tex;
        samples = 1;
    }
    n.z = NULL;                                  /* (made when something is depth-tested in it: rt_depth) */
    n.self = NULL;
    if (!n.tex)
        return r->tex != NULL;                   /* (as it was, if it was) */
    if (r->tex)
        nv2a_gpu_stretch(n.tex, r->draw != r->tex && r->samples == 1 ? r->draw : r->tex);
    else
        gpu_clear_target(n.tex, black);
    if (n.draw != n.tex) {
        if (r->tex)
            nv2a_gpu_stretch(n.draw, n.tex);
        else
            gpu_clear_target(n.draw, black);
    }
    if (r->draw && r->draw != r->tex) gpu_texture_release(r->draw);
    if (r->tex) gpu_texture_release(r->tex);
    if (r->z) gpu_texture_release(r->z);
    if (r->self) gpu_texture_release(r->self);
    n.pw = pw; n.ph = ph; n.samples = samples; n.fxaa = fxaa; n.dirty = 0;
    *r = n;
    raw2_log("gfx", "render target %08X %ux%u (drawn at %ux%u%s)", r->data, r->w, r->h, r->pw, r->ph,
             samples == 8 ? ", 8 samples" : samples == 4 ? ", 4 samples" : samples == 2 ? ", 2 samples" : fxaa ? ", FXAA" : "");
    return 1;
}

static GpuTexture *rt_depth(NativeRT *r)
{
    if (!r->z && (r->z = make_target(r->pw, r->ph, 1, r->samples)) != NULL)
        gpu_clear_depth(r->z, GPU_CLEAR_DEPTH | GPU_CLEAR_STENCIL, 1.0f, 0);
    return r->z;
}

static NativeRT *rt_for(uint32_t surf)
{
    uint32_t data = MEM32(surf + 4), w, h;
    int i, lru = 0;
    NativeRT *r;
    if (!data)
        return NULL;
    surface_size(surf, &w, &h);
    for (i = 0; i < NATIVE_RTS; i++) {
        if (i >= s_rts_n && !s_rts[lru].tex)
            break;
        if (s_rts[i].tex && s_rts[i].data == data && s_rts[i].w == w && s_rts[i].h == h) {
            s_rts[i].last_use = GetTickCount();
            return &s_rts[i];
        }
        if (s_rts[lru].tex && (!s_rts[i].tex || s_rts[i].last_use < s_rts[lru].last_use)) lru = i;
    }
    r = &s_rts[lru];
    if (r->tex)
        raw2_log("gfx", "more than %d render targets: %08X goes", NATIVE_RTS, r->data);
    rt_release(r);
    if (lru >= s_rts_n)
        s_rts_n = lru + 1;
    if (!fb_ready())
        return NULL;
    r->data = data; r->w = w; r->h = h;
    r->scene = data == s_scene_at && w == 512 && h == 512;
    r->last_use = GetTickCount();
    if (!rt_make(r)) {
        memset(r, 0, sizeof *r);
        return NULL;
    }
    return r;
}

/* Between two frames: what the options, the size of the frame or the kind of
 * screen have changed. Nothing is thrown away before its successor is there. */
static void options_apply(void)
{
    static uint32_t pw, ph;
    static int match = -1;
    int i;
    if (InterlockedExchange(&s_opt_dirty, 0)) {
        options_read();
        ramp_update();
        s_rts_stale = 1;
    }
    if (!fb_ready())
        return;
    if (pw != s_fb.pw || ph != s_fb.ph || (match != s_match && s_opt.scale < 100)) {
        pw = s_fb.pw; ph = s_fb.ph;
        s_rts_stale = 1;
    }
    match = s_match;
    if (!s_rts_stale)
        return;
    s_rts_stale = 0;
    for (i = 0; i < NATIVE_RTS; i++)
        if (s_rts[i].tex)
            rt_make(&s_rts[i]);
}

/* The game gave this memory back (after a match): a texture loaded there
 * later is not the picture once rendered there. Called on whichever thread
 * frees it; the targets go at the next frame's start, on the game's. */
static struct { uint32_t lo, hi; } s_freed[256];
static volatile LONG s_freed_n;
static void memory_freed(uint32_t lo, uint32_t hi)
{
    LONG i = InterlockedIncrement(&s_freed_n) - 1;
    if (i < 256) { s_freed[i].lo = lo; s_freed[i].hi = hi; }
}

static void rt_drop_freed(void)
{
    LONG n = s_freed_n, i;
    int k;
    if (!n)
        return;
    for (k = 0; k < NATIVE_RTS; k++) {
        uint32_t at = s_rts[k].data & 0x0FFFFFFFu;
        int gone = n > 256;                      /* (more than fit the list: all of them) */
        for (i = 0; i < n && i < 256 && !gone; i++)
            gone = at >= s_freed[i].lo && at < s_freed[i].hi;
        if (s_rts[k].tex && gone)
            rt_release(&s_rts[k]);
    }
    InterlockedExchange(&s_freed_n, 0);
}

/* The target over this memory as a texture, its picture finished; NULL: none
 * there. `into`: the target being drawn into now. */
static GpuTexture *rt_sampled(uint32_t data, const NativeRT *into)
{
    int i;
    for (i = 0; i < s_rts_n; i++) {
        NativeRT *r = &s_rts[i];
        if (r->data != data || !r->tex)
            continue;
        if (r->draw != r->tex) {
            if (r->fxaa && !s_match)             /* (a menu's text is in the picture: it stays sharp) */
                return r != into ? r->draw : r->tex;
            if (r->dirty) {
                if (r->samples > 1)
                    gpu_texture_resolve(r->tex, r->draw);
                else
                    nv2a_gpu_fxaa(r->tex, r->draw);
                r->dirty = 0;
            }
            return r->tex;
        }
        if (r != into)
            return r->tex;
        /* a draw that looks at the picture it draws into: at what was there before it */
        if (!r->self && !(r->self = make_target(r->pw, r->ph, 0, 1)))
            return NULL;
        if (r->dirty)
            gpu_texture_copy(r->self, r->tex);
        r->dirty = 0;
        return r->self;
    }
    return NULL;
}

typedef struct { GpuTexture *rt, *ds; uint32_t pw, ph, sw, sh; NativeRT *r; int samples; } NativeTarget;

/* The game's picture is 576x448 of the 640x480 screen, at 32,16: a
 * television's safe area, with a border around it that a television hides.
 * Shown without the border ([display] border = 1 keeps it). */
#define SAFE_Y 16.0f
#define SAFE_W 576.0f
#define SAFE_H 448.0f
static int border_off(void) { return !s_opt.border; }

static int target_now(NativeTarget *t)
{
    uint32_t dev = MEM32(D3D_PDEVICE), rt = dev ? MEM32(dev + DEV_RT) : 0;
    if (!fb_ready())
        return 0;
    if (!s_backbuffer)
        s_backbuffer = rt;                       /* the first target a device has is its back buffer */
    if (rt && rt != s_backbuffer) {
        NativeRT *r = rt_for(rt);
        if (!r)
            return 0;
        t->rt = r->draw; t->ds = r->z; t->pw = r->pw; t->ph = r->ph; t->sw = r->w; t->sh = r->h;
        t->r = r; t->samples = r->samples;
        return 1;
    }
    t->r = NULL; t->samples = 1;
    t->rt = s_fb.tex; t->ds = s_fb.z; t->pw = s_fb.pw; t->ph = s_fb.ph; t->sw = GUEST_W; t->sh = GUEST_H;
    return 1;
}

float raw2_native_pixel_worth(void)
{
    NativeTarget t;
    if (!s_up || !target_now(&t) || !t.pw || !t.ph)
        return 1.0f;
    return (float)(t.sw * t.sh) / ((float)t.pw * (float)t.ph * (float)(t.samples > 1 ? t.samples : 1));
}

/* ── the draw ────────────────────────────────────────────────────────── */

/* The vertex shader's attributes, as the library would program them
 * (CDevice::SetStateVB / SetStateUP). */
static uint32_t s_start_vertex;
static void native_attrs(NativeDraw *d, uint32_t dev, uint32_t up_data, uint32_t up_stride)
{
    uint32_t vs = MEM32(dev + DEV_VSHADER), flags = vs ? MEM32(vs + 4) : 0, base = d->index_va ? MEM32(dev + DEV_INDEX_BASE) : s_start_vertex;
    int a;
    memset(d->attr, 0, sizeof d->attr);
    if (!vs)
        return;
    for (a = 0; a < 16; a++) {
        uint32_t slot = MEM8(D3D_ATTR_REMAP + (flags & 0x10) + a), e = vs + slot * 16;
        uint32_t s = MEM32(e + 0x14), off = MEM32(e + 0x18), fmt = MEM32(e + 0x1C);
        if ((fmt & 0xFF) == 2 || !(fmt & 0xF0))
            continue;
        if (up_data) {
            d->attr[a].va = up_data + off;
            d->attr[a].stride = up_stride;
        } else {
            uint32_t st = D3D_STREAMS + s * 12, vb = s < 16 ? MEM32(st + 8) : 0;
            if (!vb)
                continue;
            d->attr[a].stride = MEM32(st);
            d->attr[a].va = nv2a_native_resolve(MEM32(vb + 4)) + MEM32(st + 4) + off + d->attr[a].stride * base;
        }
        d->attr[a].fmt = fmt & 0xFF;
    }
}

/* The viewport transform the library folds into c58 (scale) and c59 (offset):
 * it only writes them into the pushbuffer, so they are worked out here from
 * the same fields of its device (its D3DDevice_GetViewportOffsetAndScale).
 * One thing is left out: the half pixel (17/32) it adds to the offset, for
 * where the console's GPU has a pixel's middle. Here a pixel of the game's
 * 640x480 is several of the frame's, and half of one moved the whole picture
 * right and down by it: a black line along the left and top edges, and the 3D
 * picture, moved twice, a little blurred. */
static int s_vp_dirty = 1;

static void native_viewport_consts(uint32_t dev)
{
    float c[2][4], sx, sy, z0;
    if (!s_vp_dirty)
        return;
    s_vp_dirty = 0;
    sx = MEMF(dev + 0x518); sy = MEMF(dev + 0x51C);          /* (1, 1: no supersampling on the console) */
    z0 = MEMF(dev + DEV_VIEWPORT + 16);
    c[0][0] = (float)MEM32(dev + DEV_VIEWPORT + 8) * sx * 0.5f;
    c[0][1] = (float)MEM32(dev + DEV_VIEWPORT + 12) * sy * -0.5f;
    c[0][2] = (MEMF(dev + DEV_VIEWPORT + 20) - z0) * MEMF(dev + 0x50C);
    c[1][0] = (float)MEM32(dev + DEV_VIEWPORT) * sx + c[0][0];
    c[1][1] = (float)MEM32(dev + DEV_VIEWPORT + 4) * sy - c[0][1];
    c[1][2] = z0 * MEMF(dev + 0x50C);
    c[0][3] = c[1][3] = 0.0f;
    nv2a_native_const(58, c[0], 2);
}

/* ── RAW2_STATE_CENSUS=1: what the game asks of the fixed-function pipeline ──
 * Every distinct texture-stage set-up, blend / test set-up and deferred
 * render-state value a draw comes with is logged once, with the frame and
 * time it was first seen, and what the renderer does not do of it is marked
 * with "!!". For finding the state behind an effect that is drawn wrong:
 * run the scene, read the [CENSUS] lines of that stretch. */
static int census_on(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("RAW2_STATE_CENSUS") != NULL;
    return on;
}

static int census_seen(uint32_t *tab, int *n, int cap, const uint32_t *key, int words)
{
    int i;
    for (i = 0; i < *n; i++)
        if (!memcmp(tab + i * words, key, (size_t)words * 4))
            return 1;
    if (*n >= cap)
        return 1;
    memcpy(tab + *n * words, key, (size_t)words * 4);
    (*n)++;
    return 0;
}

static float s_tm[8][16];
static void census(const NativeDraw *d, int ff)
{
    static const char *const k_op[] = { "?", "DISABLE", "SELECTARG1", "SELECTARG2", "MODULATE", "MODULATE2X",
        "MODULATE4X", "ADD", "ADDSIGNED", "ADDSIGNED2X", "SUBTRACT", "ADDSMOOTH", "BLENDDIFFUSEALPHA",
        "BLENDTEXTUREALPHA", "BLENDFACTORALPHA", "BLENDTEXTUREALPHAPM", "BLENDCURRENTALPHA", "PREMODULATE",
        "MODULATEALPHA_ADDCOLOR", "MODULATECOLOR_ADDALPHA", "MODULATEINVALPHA_ADDCOLOR",
        "MODULATEINVCOLOR_ADDALPHA", "DOTPRODUCT3", "MULTIPLYADD", "LERP", "BUMPENVMAP", "BUMPENVMAPLUMINANCE" };
    static uint32_t s_stage[512 * 16], s_blend[256 * 10], s_def[1024 * 2];
    static int n_stage, n_blend, n_def, def_count[160];
    const uint32_t *r = d->rs;
    double t = raw2_frame_seconds();
    int st, i;

    if (!d->pixel_shader) {
        for (st = 0; st < 4; st++) {
            const uint32_t *s = d->tss + st * 32;
            uint32_t key[16];
            char bad[160] = "";
            if (s[12] <= 1)
                break;
            if (s[21] & 0xFF) {                      /* a texture matrix: what is in it, a few times */
                static int shown[4];
                static unsigned long last[4];
                if (shown[st] < 10 && s_frame >= last[st] + 20) {
                    const float *m = s_tm[2 + st];
                    last[st] = s_frame;
                    shown[st]++;
                    fprintf(stderr, "[CENSUS] f%lu %.2fs texture matrix %d (%s draw): [%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f]\n",
                            s_frame, t, st, ff ? "fixed-function" : "program", m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                            m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
                }
            }
            key[0] = (uint32_t)st | (uint32_t)ff << 8; key[1] = s[12]; key[2] = s[14]; key[3] = s[15]; key[4] = s[13];
            key[5] = s[16]; key[6] = s[18]; key[7] = s[19]; key[8] = s[17]; key[9] = s[20];
            key[10] = s[21]; key[11] = s[28]; key[12] = s[9]; key[13] = s[11]; key[14] = s[10];
            key[15] = d->tex[st].res != 0;
            if (census_seen(s_stage, &n_stage, 512, key, 16))
                continue;
            if (s[12] == 17 || s[16] == 17) strcat_s(bad, sizeof bad, " !!PREMODULATE");
            if (s[12] == 25 || s[12] == 26) strcat_s(bad, sizeof bad, " !!bump-map shift of the next stage");
            if (s[12] > 26 || s[16] > 26)   strcat_s(bad, sizeof bad, " !!unknown operation");
            if (s[20] != 1 && s[20] != 0)   strcat_s(bad, sizeof bad, " !!result to TEMP");
            if ((s[14] & 15) == 5 || (s[15] & 15) == 5 || (s[18] & 15) == 5 || (s[19] & 15) == 5)
                strcat_s(bad, sizeof bad, " (reads TEMP)");
            if (s[21] & 0xFF)               strcat_s(bad, sizeof bad, " texture matrix");
            if (s[21] & 0x100)              strcat_s(bad, sizeof bad, " projected");
            if (s[28] >> 16)                strcat_s(bad, sizeof bad, " texgen");
            if (s[9])                       strcat_s(bad, sizeof bad, " !!colour key");
            if (s[11])                      strcat_s(bad, sizeof bad, " !!alpha kill");
            if (s[10])                      strcat_s(bad, sizeof bad, " !!signed colour");
            if (!key[15] && ((s[14] & 15) == 2 || (s[15] & 15) == 2 || (s[18] & 15) == 2 || (s[19] & 15) == 2))
                strcat_s(bad, sizeof bad, " (TEXTURE with none bound)");
            fprintf(stderr, "[CENSUS] f%lu %.2fs %s stage %d: colour %s(%X,%X;%X) alpha %s(%X,%X;%X) result %X transform %X coord %X%s\n",
                    s_frame, t, ff ? "fixed-function" : "program", st, s[12] <= 26 ? k_op[s[12]] : "?", s[14], s[15], s[13],
                    s[16] <= 26 ? k_op[s[16]] : "?", s[18], s[19], s[17], s[20], s[21], s[28], bad);
        }
    }
    {
        uint32_t key[10];
        key[0] = r[59] != 0; key[1] = r[59] ? r[62] : 0; key[2] = r[59] ? r[63] : 0; key[3] = r[59] ? r[74] : 0;
        key[4] = r[60] != 0; key[5] = r[60] ? r[58] : 0; key[6] = r[57]; key[7] = r[64] != 0;
        key[8] = r[67]; key[9] = r[RS_FIRST_COMPLEX + 7];
        if (!census_seen(s_blend, &n_blend, 256, key, 10))
            fprintf(stderr, "[CENSUS] f%lu %.2fs blend %u src %X dst %X op %X | alpha test %u func %X | z enable %u func %X write %u | colour write %X%s\n",
                    s_frame, t, key[0], key[1], key[2], key[3], key[4], key[5], key[9], key[6], key[7], key[8],
                    key[0] && key[3] != 0x8006 && key[3] != 0x800A && key[3] != 0x800B && key[3] != 0x8007 && key[3] != 0x8008
                        ? " !!blend operation" : "");
    }
    /* the deferred and complex states, by index: each value once, six values an index */
    for (i = RS_FIRST_DEFERRED; i < RS_FIRST_COMPLEX + 30 && i < 160; i++) {
        uint32_t key[2];
        key[0] = (uint32_t)i; key[1] = r[i];
        if (def_count[i] < 6 && !census_seen(s_def, &n_def, 1024, key, 2)) {
            float f;
            memcpy(&f, &r[i], 4);
            def_count[i]++;
            fprintf(stderr, "[CENSUS] f%lu %.2fs render state %d (deferred+%d, complex%+d) = %08X (%g)\n", s_frame, t, i,
                    i - RS_FIRST_DEFERRED, i - RS_FIRST_COMPLEX, r[i], f);
        }
    }
}

static void log_draw(int path, const NativeDraw *d, uint32_t dev, uint32_t up_stride)
{
    uint32_t vs = MEM32(dev + DEV_VSHADER);
    const uint32_t *r = d->rs;
    int i;
    fprintf(stderr, "[NATIVE] f%lu %s prim %u n %u vs %08X flags %X start %u ps %d", s_frame, k_path[path], d->prim,
            d->count, vs, vs ? MEM32(vs + 4) : 0, d->vp_start, d->pixel_shader);
    if (up_stride)
        fprintf(stderr, " stride %u", up_stride);
    for (i = 0; i < 4; i++)
        if (d->tex[i].res) {
            uint32_t t = d->tex[i].res, w, h;
            surface_size(t, &w, &h);
            fprintf(stderr, " t%d=%08X(fmt %02X %ux%u word %08X data %08X pal %08X)", i, t, (MEM32(t + 0xC) >> 8) & 0xFF, w, h, MEM32(t + 0xC), MEM32(t + 4), d->tex[i].palette);
        }
    fprintf(stderr, " vp %u,%u %ux%u", MEM32(dev + DEV_VIEWPORT), MEM32(dev + DEV_VIEWPORT + 4), MEM32(dev + DEV_VIEWPORT + 8), MEM32(dev + DEV_VIEWPORT + 12));
    fprintf(stderr, " A");
    for (i = 0; i < 16; i++)
        if (d->attr[i].fmt)
            fprintf(stderr, " %d:%X/%u", i, d->attr[i].fmt, d->attr[i].stride);
    fprintf(stderr, " | z %u zfunc %X zw %u blend %u %X %X atest %u ref %X cop0 %u aop0 %u\n", r[RS_ZENABLE], r[57], r[64],
            r[59], r[62], r[63], r[60], r[61], d->tss[12], d->tss[16]);
    if (d->tex[0].res && ((MEM32(d->tex[0].res + 0xC) >> 8) & 0xFF) == 0x0B && d->tex[0].palette) {
        /* a palettised texture: its palette (every 16th entry) and what its texels are */
        uint32_t pal = nv2a_native_resolve(MEM32(d->tex[0].palette + 4)), tx = nv2a_native_resolve(MEM32(d->tex[0].res + 4));
        uint32_t w, h, n, lo = 255, hi = 0, k;
        unsigned long long sum = 0, lum = 0;
        surface_size(d->tex[0].res, &w, &h);
        n = w * h;
        for (k = 0; k < n; k++) {
            uint32_t ix = MEM8(tx + k), c = MEM32(pal + ix * 4);
            if (ix < lo) lo = ix;
            if (ix > hi) hi = ix;
            sum += ix;
            lum += ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255);
        }
        if (getenv("RAW2_P8_DUMP")) {                /* <folder>: palette + indices of each, for a look outside */
            char fn[MAX_PATH];
            FILE *f = NULL;
            sprintf_s(fn, sizeof fn, "%s/p8_%08X_%ux%u.bin", getenv("RAW2_P8_DUMP"), MEM32(d->tex[0].res + 4), w, h);
            if (!fopen_s(&f, fn, "wb") && f) {
                fwrite((const void *)XBOX_PTR(pal), 1, 1024, f);
                fwrite((const void *)XBOX_PTR(tx), 1, n, f);
                fclose(f);
            }
        }
        fprintf(stderr, "[NATIVE]    palette %08X (word %08X):", pal, MEM32(d->tex[0].palette + 0xC));
        for (k = 0; k < 256; k += 16)
            fprintf(stderr, " %08X", MEM32(pal + k * 4));
        fprintf(stderr, " | index %u..%u mean %.1f, mean colour %.1f of 255\n", lo, hi, (double)sum / n, (double)lum / (3.0 * n));
    }
    for (i = 0; i < 4; i++) {                    /* the texture stages, raw (D3DTSS 9..28), to the first disabled one */
        const uint32_t *t = d->tss + i * 32;
        int k;
        fprintf(stderr, "[NATIVE]    stage %d:", i);
        for (k = 9; k <= 28; k++)
            if (k >= 22 && k <= 27) fprintf(stderr, " %.2f", *(const float *)&t[k]);
            else fprintf(stderr, " %X", t[k]);
        fprintf(stderr, "\n");
        if (t[12] <= 1)
            break;
    }
    fprintf(stderr, "[NATIVE]    stencil %u func %X ref %X mask %X write %X fail %X zfail %X pass %X, cull %X front %X, colour write %X\n",
            r[RS_FIRST_COMPLEX + 8], r[70], r[71], r[72], r[73], r[RS_FIRST_COMPLEX + 9], r[68], r[69],
            r[RS_FIRST_COMPLEX + 11], r[RS_FIRST_COMPLEX + 10], r[67]);
    fprintf(stderr, "[NATIVE]    texture modes %X, factor %08X, specular %X\n", r[RS_FIRST_COMPLEX], r[RS_FIRST_COMPLEX + 12], 0u);
    {   /* the first vertices, attribute by attribute */
        int v;
        for (v = 0; v < 3 && (uint32_t)v < d->count; v++) {
            uint32_t idx = d->index_va ? MEM16(d->index_va + v * 2) : (uint32_t)v;
            fprintf(stderr, "[NATIVE]    v%u:", idx);
            for (i = 0; i < 16; i++)
                if (d->attr[i].fmt) {
                    uint32_t p = d->attr[i].va + idx * d->attr[i].stride;
                    int n = (d->attr[i].fmt >> 4) & 7, k;
                    fprintf(stderr, " a%d(", i);
                    if ((d->attr[i].fmt & 0xF) == 2)
                        for (k = 0; k < n; k++) fprintf(stderr, "%s%.3f", k ? " " : "", MEMF(p + k * 4));
                    else
                        fprintf(stderr, "%08X", MEM32(p));
                    fprintf(stderr, ")");
                }
            fprintf(stderr, "\n");
        }
    }
}

/* ── fixed-function transform ────────────────────────────────────────
 * The level's own geometry (position + two texture coordinates: texture and
 * light map) is drawn with no vertex program: Direct3D's fixed pipeline with
 * the view and projection the game gave SetTransform. The backend has a
 * vertex shader for that (NativeDraw.passthrough == 2) which takes its matrix
 * from constant slots 188..191; here the matrix is made -- world * view *
 * projection, then the viewport as a part of the target -- and put there for
 * the one draw (the game's own programs use those slots too: what was in
 * them is put back). Lighting is not done (the levels are lit by their light
 * maps); texture transforms are not applied.
 *
 * (A first version transformed the vertices here and handed the backend
 * screen-space positions: 300,000 vertices a frame, each array hashed and
 * uploaded again for every draw -- 25 frames a second in the first level.) */
static int s_tm_set[8];
static float s_ff_saved[4][4], s_ff_saved_tm[20][4];

static void mat_mul(float *o, const float *a, const float *b)
{
    int r, c;
    float t[16];
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++)
            t[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + a[r * 4 + 3] * b[12 + c];
    memcpy(o, t, sizeof t);
}

static int ff_begin(NativeDraw *d, uint32_t dev, uint32_t sw, uint32_t sh)
{
    static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    float m[16], v[16], col[4][4];
    float vx = (float)MEM32(dev + DEV_VIEWPORT), vy = (float)MEM32(dev + DEV_VIEWPORT + 4);
    float vw = (float)MEM32(dev + DEV_VIEWPORT + 8), vh = (float)MEM32(dev + DEV_VIEWPORT + 12);
    float z0 = MEMF(dev + DEV_VIEWPORT + 16), z1 = MEMF(dev + DEV_VIEWPORT + 20);
    int k;
    if ((d->attr[0].fmt & 0xFF) != 0x32 || !d->attr[0].va || !s_tm_set[0] || !s_tm_set[1] || !sw || !sh)
        return 0;
    mat_mul(m, s_tm_set[6] ? s_tm[6] : ident, s_tm[0]);
    mat_mul(m, m, s_tm[1]);
    /* the viewport inside the target, as one more matrix (row vectors):
     * x' = x * vw/sw + w * ((2 vx + vw) / sw - 1),  y likewise (y up),
     * z' = z * (z1 - z0) + w * z0 */
    memcpy(v, ident, sizeof v);
    v[0] = vw / (float)sw;  v[12] = (2.0f * vx + vw) / (float)sw - 1.0f;
    v[5] = vh / (float)sh;  v[13] = 1.0f - (2.0f * vy + vh) / (float)sh;
    v[10] = z1 - z0;        v[14] = z0;
    {   /* (w' = w: the last column of v stays 0 0 0 1, the w terms above ride on row 3 of a matrix applied to (x y z w)) */
        float t[16];
        int r;
        for (r = 0; r < 4; r++) {
            float x = m[r * 4], y = m[r * 4 + 1], z = m[r * 4 + 2], w = m[r * 4 + 3];
            t[r * 4 + 0] = x * v[0] + w * v[12];
            t[r * 4 + 1] = y * v[5] + w * v[13];
            t[r * 4 + 2] = z * v[10] + w * v[14];
            t[r * 4 + 3] = w;
        }
        memcpy(m, t, sizeof m);
    }
    for (k = 0; k < 4; k++) {                    /* column k: what the shader dots the position with */
        col[k][0] = m[k]; col[k][1] = m[4 + k]; col[k][2] = m[8 + k]; col[k][3] = m[12 + k];
        nv2a_native_const_get(188 + (uint32_t)k, s_ff_saved[k]);
    }
    nv2a_native_const(188, &col[0][0], 4);
    /* each stage's texture matrix, by rows, in 172..187 (nvs_fixed uses the ones the stage's
     * D3DTSS_TEXTURETRANSFORMFLAGS ask for) */
    for (k = 0; k < 20; k++)
        nv2a_native_const_get(168 + (uint32_t)k, s_ff_saved_tm[k]);
    for (k = 0; k < 4; k++)
        nv2a_native_const(172 + (uint32_t)k * 4, s_tm_set[2 + k] ? s_tm[2 + k] : ident, 4);
    {   /* world * view, by rows, in 168..171: for coordinates made from the vertex in camera space */
        float wv[16];
        mat_mul(wv, s_tm_set[6] ? s_tm[6] : ident, s_tm[0]);
        nv2a_native_const(168, wv, 4);
    }
    d->passthrough = 2;
    return 1;
}

static void ff_end(void)
{
    nv2a_native_const(188, &s_ff_saved[0][0], 4);
    nv2a_native_const(168, &s_ff_saved_tm[0][0], 20);
}

GpuTexture *raw2_input_glyph_texture(uint32_t res);      /* raw2_input_glyphs.c */
static int ff_off(void);
static void frame_view(const NativeDraw *d, int to_frame);

/* The texture stages a draw reads (a bit each). The game leaves textures bound
 * in stages it has switched off -- the 3D picture itself among them -- and
 * nothing need be done for those. */
static int stages_used(const NativeDraw *d)
{
    int st, used = 0;
    if (d->pixel_shader) {
        uint32_t modes = d->rs[RS_FIRST_COMPLEX];
        for (st = 0; st < 4; st++)
            if ((modes >> (5 * st)) & 31)
                used |= 1 << st;
        return used;
    }
    for (st = 0; st < 4; st++) {
        const uint32_t *t = d->tss + st * 32;
        uint32_t cop = t[12], aop = t[16];
        if (cop <= 1)
            break;
        if ((t[14] & 15) == 2 || (t[15] & 15) == 2 || ((t[13] & 15) == 2 && cop >= 23) || cop == 13 || cop == 15 || cop >= 25
                || (aop > 1 && ((t[18] & 15) == 2 || (t[19] & 15) == 2 || ((t[17] & 15) == 2 && aop >= 23) || aop == 13 || aop == 15)))
            used |= 1 << st;
    }
    return used;
}

static void native_draw(int path, uint32_t prim, uint32_t count, uint32_t index_va, uint32_t up_data, uint32_t up_stride)
{
    NativeDraw d;
    NativeTarget tg;
    uint32_t dev = MEM32(D3D_PDEVICE), vs, flags;
    int st, ff = 0, used;
    s_count[path]++;
    s_verts += count;
    if (!s_up || !dev)
        return;
    if (!target_now(&tg)) {
        s_no_target++;
        return;
    }
    vs = MEM32(dev + DEV_VSHADER);
    flags = vs ? MEM32(vs + 4) : 0;
    memset(&d, 0, sizeof d);
    d.prim = prim;
    d.count = count;
    d.index_va = index_va;
    d.passthrough = vs && (flags & 2);
    d.vp_start = MEM32(dev + DEV_VP_START);
    d.clip_min = MEMF(dev + ((flags & 0x12) ? DEV_CLIP_MIN : DEV_CLIP_MIN_FF));
    d.clip_max = MEMF(dev + ((flags & 0x12) ? DEV_CLIP_MAX : DEV_CLIP_MAX_FF));
    native_attrs(&d, dev, up_data, up_stride);
    d.scratch = up_data != 0;
    d.pixel_shader = MEM32(dev + DEV_PSHADER) != 0;
    d.rs = (const uint32_t *)XBOX_PTR(D3D_RENDER_STATE);
    d.tss = (const uint32_t *)XBOX_PTR(D3D_TEXTURE_STATE);
    d.samples = tg.samples;
    if (tg.r && !tg.ds && (d.rs[RS_ZENABLE] || d.rs[RS_FIRST_COMPLEX + 8]))
        tg.ds = rt_depth(tg.r);
    used = stages_used(&d);
    for (st = 0; st < 4; st++)
        if ((used >> st & 1) && (d.tex[st].res = MEM32(dev + DEV_TEXTURES + st * 4)) != 0) {
            d.tex[st].palette = MEM32(dev + DEV_PALETTES + st * 4);
            d.tex[st].srv = rt_sampled(MEM32(d.tex[st].res + 4), tg.r);
        }
    if (tg.r) {
        tg.r->dirty = 1;
        if (d.rs[RS_ZENABLE] && !tg.r->scene && tg.r->w == 512 && tg.r->h == 512) {
            tg.r->scene = 1;                     /* (anti-aliased from the next frame on) */
            s_scene_at = tg.r->data;
            s_rts_stale = 1;
        }
    }
    if (log_on() && (long)s_frame == s_detail_frame)
        log_draw(path, &d, dev, up_stride);
    if (census_on())
        census(&d, vs && !(flags & 0x12));
    if (vs && !(flags & 0x12)) {
        /* fixed-function transform: no program, not screen space */
        if (ff_off() || !ff_begin(&d, dev, tg.sw, tg.sh)) {
            s_ff_skipped++;
            return;
        }
        ff = 1;
    }
    {   /* (testing) RAW2_WORLD_PASS=1: the level without its light-map pass; 2: the light maps alone */
        static int pass = -1;
        static uint32_t rs2[256];
        if (pass < 0)
            pass = getenv("RAW2_WORLD_PASS") ? atoi(getenv("RAW2_WORLD_PASS")) : 0;
        if (pass && ff && d.rs[62] == 0x306) {
            if (pass == 1) { ff_end(); return; }
            memcpy(rs2, d.rs, sizeof rs2);
            rs2[59] = 0;                             /* no blending: the light map itself */
            d.rs = rs2;
        }
    }
    native_viewport_consts(dev);
    frame_view(&d, tg.rt == s_fb.tex);
    if (d.tex[0].res && !d.tex[0].srv)               /* (Controls: button pictures for the player's device) */
        d.tex[0].srv = raw2_input_glyph_texture(d.tex[0].res);
    nv2a_native_draw(&d, tg.rt, tg.ds, tg.pw, tg.ph, tg.sw, tg.sh);
    if (ff)
        ff_end();
}

static int ff_off(void)
{
    static int off = -1;
    if (off < 0)
        off = getenv("RAW2_NO_FIXED_FUNCTION") != NULL;
    return off;
}

int raw2_native_d3d_draws(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("RAW2_D3D_DRAWS") != NULL;
    return on;
}

/* ── the hooked calls (stdcall unless said) ─────────────────────────── */

void D3DDevice_DrawIndexedVertices_001A3290_orig(void);
void D3DDevice_DrawVerticesUP_001A3090_orig(void);
void D3DDevice_Clear_001A2C20_orig(void);
void D3DDevice_SetRenderTarget_001A3B20_orig(void);
void D3DDevice_LoadVertexShader_001A2770_orig(void);
void D3DDevice_SelectVertexShader_001A27D0_orig(void);
void D3DDevice_SetVertexShader_001A2AC0_orig(void);
void D3DDevice_SetShaderConstantMode_001A2850_orig(void);
void D3DDevice_SetViewport_001A4100_orig(void);
void D3D_CommonSetViewport_001A1110_orig(void);
void D3DDevice_SetTransform_001A3BD0_orig(void);
void D3DDevice_SetGammaRamp_001A3B40_orig(void);
void Direct3D_CreateDevice_001AE7B0_orig(void);

/* void DrawVertices(D3DPRIMITIVETYPE, UINT StartVertex, UINT VertexCount) */
void D3DDevice_DrawVertices_001A31F0_orig(void);
void D3DDevice_DrawVertices_001A31F0(void)
{
    s_start_vertex = MEM32(g_esp + 8);
    native_draw(PATH_VERTICES, MEM32(g_esp + 4), MEM32(g_esp + 12), 0, 0, 0);
    if (!raw2_native_d3d_draws()) {
        g_esp += 16;
        return;
    }
    D3DDevice_DrawVertices_001A31F0_orig();
}

/* void DrawIndexedVertices(D3DPRIMITIVETYPE, UINT VertexCount, CONST PVOID pIndexData) */
void D3DDevice_DrawIndexedVertices_001A3290(void)
{
    native_draw(PATH_INDEXED, MEM32(g_esp + 4), MEM32(g_esp + 8), MEM32(g_esp + 12), 0, 0);
    if (!raw2_native_d3d_draws()) {
        g_esp += 16;
        return;
    }
    D3DDevice_DrawIndexedVertices_001A3290_orig();
}

/* void DrawVerticesUP(D3DPRIMITIVETYPE, UINT VertexCount, CONST void *pData, UINT Stride) */
void D3DDevice_DrawVerticesUP_001A3090(void)
{
    native_draw(PATH_UP, MEM32(g_esp + 4), MEM32(g_esp + 8), 0, MEM32(g_esp + 12), MEM32(g_esp + 16));
    if (!raw2_native_d3d_draws()) {
        g_esp += 20;
        return;
    }
    D3DDevice_DrawVerticesUP_001A3090_orig();
}

/* HRESULT Clear(Count, pRects, Flags, Color, Z, Stencil). Flags: 0xF0 the
 * colour channels, 1 depth, 2 stencil. */
void D3DDevice_Clear_001A2C20(void)
{
    uint32_t nrects = MEM32(g_esp + 4), flags = MEM32(g_esp + 12), color = MEM32(g_esp + 16);
    float z = MEMF(g_esp + 20);
    uint8_t stencil = (uint8_t)MEM32(g_esp + 24);
    NativeTarget tg;
    s_count[PATH_CLEAR]++;
    if (log_on() && (long)s_frame == s_detail_frame)
        fprintf(stderr, "[NATIVE] f%lu clear flags %X colour %08X z %g rects %u\n", s_frame, flags, color, z, nrects);
    if (s_up && target_now(&tg)) {
        float c[4] = { ((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f,
                       (color & 255) / 255.0f, (color >> 24) / 255.0f };
        if (flags & 0xF0)
            gpu_clear_target(tg.rt, c);
        if (flags & 0xF3)
            nv2a_native_interp_clear(tg.rt, flags, c, z, stencil);
        if (tg.r)
            tg.r->dirty = 1;
        if ((flags & 3) && tg.ds)
            gpu_clear_depth(tg.ds, ((flags & 1) ? GPU_CLEAR_DEPTH : 0) | ((flags & 2) ? GPU_CLEAR_STENCIL : 0), z, stencil);
    }
    D3DDevice_Clear_001A2C20_orig();
}

/* HRESULT SetRenderTarget(pRenderTarget, pNewZStencil) */
void D3DDevice_SetRenderTarget_001A3B20(void)
{
    uint32_t sf = MEM32(g_esp + 4), z = MEM32(g_esp + 8);
    s_count[PATH_RT]++;
    s_vp_dirty = 1;
    if (log_on() && (long)s_frame == s_detail_frame)
        fprintf(stderr, "[NATIVE] f%lu target data %08X\n", s_frame, sf ? MEM32(sf + 4) : 0);
    if (log_on() && sf) {
        static int shown;
        if (shown++ < 24)
            fprintf(stderr, "[NATIVE] SetRenderTarget %08X (data %08X fmt %08X size %08X) z %08X backbuffer %08X\n", sf,
                    MEM32(sf + 4), MEM32(sf + 0xC), MEM32(sf + 0x10), z, s_backbuffer);
    }
    D3DDevice_SetRenderTarget_001A3B20_orig();
}

/* void LoadVertexShader(DWORD Handle, DWORD Address): the program block at
 * (Handle - 1) + 0x114, [+0xC] DWORDs, into program memory at Address. */
void D3DDevice_LoadVertexShader_001A2770(void)
{
    uint32_t vs = MEM32(g_esp + 4) - 1, addr = MEM32(g_esp + 8);
    if (s_up && vs) {
        int nv2a_native_vp_prepare(uint32_t start);
        extern unsigned g_gpu_stat_shader_n;
        unsigned n0 = g_gpu_stat_shader_n;
        uint32_t dev = MEM32(D3D_PDEVICE);
        nv2a_native_vp_load(addr, (const uint32_t *)XBOX_PTR(vs + 0x114), MEM32(vs + 0xC));
        /* its shader now (the game loads a program when it sets a material up), not at the first draw */
        nv2a_native_vp_prepare(addr);
        if (g_gpu_stat_shader_n != n0)
            raw2_log("gfx", "vertex program %08X (%u words) loaded at %u: its shader made now (frame %lu)",
                     vs, MEM32(vs + 0xC), addr, s_frame);
        if (dev && !raw2_native_d3d_draws()) {
            /* What the library's own does besides filling the pushbuffer: its copy of the programs (device + 0xC58,
             * from which it restores them) and of the constants (nv2a_native_const_mirror). */
            const uint32_t *b = (const uint32_t *)XBOX_PTR(vs + 0x114);
            uint8_t *to = (uint8_t *)XBOX_PTR(dev + 0xC58 + addr * 16), *end = (uint8_t *)XBOX_PTR(dev + 0xC58 + 136 * 16);
            uint32_t i = 0, n = MEM32(vs + 0xC);
            while (i < n) {
                uint32_t h = b[i++], count = (h >> 18) & 0x7FF;
                if (h & 3 || !count || i + count > n)
                    break;
                if ((h & 0x1FFC) == 0x0B00 && to + count * 4 <= end) {
                    memcpy(to, b + i, count * 4);
                    to += count * 4;
                }
                i += count;
            }
            g_esp += 12;
            return;
        }
    }
    D3DDevice_LoadVertexShader_001A2770_orig();
}

/* The clip range the library keeps for programs and screen space (CommonSetViewport, the part of it that is not a
 * pushbuffer write): 0 or the W buffer's nearest to the depth buffer's largest value. */
static void clip_range(uint32_t dev)
{
    if (MEM8(dev + 0x17B8) & 2)
        return;
    MEMF(dev + DEV_CLIP_MAX) = MEMF(dev + 0x50C);
    MEMF(dev + DEV_CLIP_MIN) = MEM32(0x001B0B9Cu) == 2 ? MEMF(dev + 0x508) * MEMF(dev + 0x500) * MEMF(dev + 0x50C) : 0.0f;
}

/* void SelectVertexShader(DWORD Handle, DWORD Address) */
void D3DDevice_SelectVertexShader_001A27D0(void)
{
    uint32_t h = MEM32(g_esp + 4), addr = MEM32(g_esp + 8), dev = MEM32(D3D_PDEVICE);
    s_vp_dirty = 1;
    if (dev && !raw2_native_d3d_draws() && (!h || (MEM32(h - 1 + 4) & 0x12))) {
        if (h) {
            MEM32(dev + 0x380) = h;
            MEM32(dev + DEV_VSHADER) = h - 1;
            MEM32(D3D_DIRTY_FLAGS) |= 0x1070;
            clip_range(dev);
        }
        MEM32(dev + DEV_VP_START) = addr;
        g_esp += 12;
        return;
    }
    D3DDevice_SelectVertexShader_001A27D0_orig();
}

void D3DDevice_SetVertexShader_001A2AC0(void)
{
    s_vp_dirty = 1;
    D3DDevice_SetVertexShader_001A2AC0_orig();
}

/* The three ways XDK 5233 sets vertex constants, all fastcall: ecx the slot
 * (0..191, already absolute), edx the data.
 *   Constant1Fast: one vector.  Constant4: four.  NotInlineFast(DWORDs): any number. */
void D3DDevice_SetVertexShaderConstant1Fast_001A24B0_orig(void);
void D3DDevice_SetVertexShaderConstant4_001A2510_orig(void);
void D3DDevice_SetVertexShaderConstantNotInlineFast_001A25C0_orig(void);

/* (The library's own write the pushbuffer, which nobody reads, and -- the first two -- its copy of the constants.) */
#define D3D_CONST_COPY 0x001AFB40u
void D3DDevice_SetVertexShaderConstant1Fast_001A24B0(void)
{
    const float *v = (const float *)XBOX_PTR(g_edx);
    nv2a_native_const(g_ecx, v, 1);
    memcpy((void *)XBOX_PTR(D3D_CONST_COPY + g_ecx * 16), v, 16);
    g_esp += 4;
}

void D3DDevice_SetVertexShaderConstant4_001A2510(void)
{
    const float *v = (const float *)XBOX_PTR(g_edx);
    nv2a_native_const(g_ecx, v, 4);
    memcpy((void *)XBOX_PTR(D3D_CONST_COPY + g_ecx * 16), v, 64);
    g_esp += 4;
}

void D3DDevice_SetVertexShaderConstantNotInlineFast_001A25C0(void)
{
    nv2a_native_const(g_ecx, (const float *)XBOX_PTR(g_edx), MEM32(g_esp + 4) / 4);
    g_esp += 8;
}

/* void SetShaderConstantMode(Mode): in the 96-constant mode the library
 * loads its own constants into c60..c62 (pushbuffer only). */
void D3DDevice_SetShaderConstantMode_001A2850(void)
{
    uint32_t mode = MEM32(g_esp + 4);
    D3DDevice_SetShaderConstantMode_001A2850_orig();
    s_vp_dirty = 1;
    if (s_up && !(mode & ~0x10u))
        nv2a_native_const(60, (const float *)XBOX_PTR(D3D_CONST_POOL), 3);
}

void D3DDevice_SetViewport_001A4100(void)
{
    s_vp_dirty = 1;
    D3DDevice_SetViewport_001A4100_orig();
}

/* (ecx = device, edx = pushbuffer position; returns the position after its
 * writes.) Called by everything that changes c58/c59. */
void D3D_CommonSetViewport_001A1110(void)
{
    uint32_t vs = MEM32(g_ecx + DEV_VSHADER);
    s_vp_dirty = 1;
    if (vs && (MEM32(vs + 4) & 0x12) && !raw2_native_d3d_draws()) {
        clip_range(g_ecx);
        g_eax = g_edx;                           /* (nothing written) */
        g_esp += 4;
        return;
    }
    D3D_CommonSetViewport_001A1110_orig();
}

/* void SetTransform(D3DTRANSFORMSTATETYPE, CONST D3DMATRIX *): kept for the
 * fixed-function draws (ff_transform). Xbox numbering: 0 view, 1 projection,
 * 2..5 texture 0..3, 6 world. */
void D3DDevice_SetTransform_001A3BD0(void)
{
    uint32_t state = MEM32(g_esp + 4), pm = MEM32(g_esp + 8);
    if (state < 8 && pm) {
        memcpy(s_tm[state], (const void *)XBOX_PTR(pm), 64);
        s_tm_set[state] = 1;
    }
    D3DDevice_SetTransform_001A3BD0_orig();
}

/* void SetGammaRamp(DWORD Flags, CONST D3DGAMMARAMP *): 256 red, 256 green,
 * 256 blue bytes. The game's own brightness setting (Options -> Display; its
 * console variable "gamma", 1.0 = no change) arrives here, from
 * TIF_Render_Implement::State_SetGamma: level i becomes 255 * (i/255)^gamma.
 * The ramp is kept and applied to each finished frame (gamma_frame). */
void D3DDevice_SetGammaRamp_001A3B40(void)
{
    uint32_t ramp = MEM32(g_esp + 8);
    if (ramp) {
        const uint8_t *r = (const uint8_t *)XBOX_PTR(ramp);
        if (!memcmp(s_ramp_game, r, sizeof s_ramp_game)) {
            D3DDevice_SetGammaRamp_001A3B40_orig();
            return;
        }
        memcpy(s_ramp_game, r, sizeof s_ramp_game);
        ramp_update();
        if (r[255] >= 239 || !r[255])            /* (not every step of a fade) */
          raw2_log("gfx", "gamma ramp%s: red %u %u %u %u %u (of 0 64 128 192 255), green[128] %u, blue[128] %u",
                 !s_ramp_on ? " (shown as drawn)" : "", r[0], r[64], r[128], r[192], r[255], r[256 + 128], r[512 + 128]);
    }
    D3DDevice_SetGammaRamp_001A3B40_orig();
}

/* HRESULT Direct3D_CreateDevice(Adapter, DeviceType, hFocusWindow, BehaviorFlags,
 *                               D3DPRESENT_PARAMETERS *, D3DDevice **) */
void Direct3D_CreateDevice_001AE7B0(void)
{
    uint32_t pp = MEM32(g_esp + 20);
    if (pp)
        raw2_log("gfx", "CreateDevice: back buffer %ux%u format %X count %u, multisample %X, depth %X, flags %X, interval %X",
                 MEM32(pp), MEM32(pp + 4), MEM32(pp + 8), MEM32(pp + 12), MEM32(pp + 16), MEM32(pp + 36),
                 MEM32(pp + 40), MEM32(pp + 48));
    { extern void raw2_gpu_registers_idle(void); raw2_gpu_registers_idle();
      Direct3D_CreateDevice_001AE7B0_orig();
      raw2_gpu_registers_idle(); }
    raw2_log("gfx", "CreateDevice -> %08X, device %08X", g_eax, MEM32(D3D_PDEVICE));
    { extern volatile LONG g_raw2_watch_armed; static int made; if (++made >= 2) g_raw2_watch_armed = 1; }   /* (RAW2_WATCH_ARM, raw2_boot.c) */
    s_backbuffer = 0;
    s_vp_dirty = 1;
}

/* HRESULT D3DDevice_Reset(D3DPRESENT_PARAMETERS *): new frame buffers */
void D3DDevice_Reset_001A3FC0_orig(void);
void D3DDevice_Reset_001A3FC0(void)
{
    extern void raw2_gpu_registers_idle(void);
    raw2_gpu_registers_idle();
    D3DDevice_Reset_001A3FC0_orig();
    raw2_gpu_registers_idle();
    s_backbuffer = 0;
    s_vp_dirty = 1;
}

/* ── start and present ─────────────────────────────────────────────── */

/* ── shaders before the first frame ──────────────────────────────────
 * A shader is made from what a draw asks for -- a vertex program, a
 * texture-stage set-up -- and compiling one takes 10 to 70 ms: in the middle
 * of play that is a slow frame. So they are made before the game starts:
 *
 * 1. the renderer's own (screen space, fixed-function transform);
 * 2. the port's list of texture-stage set-ups (raw2_native_shader_keys.h,
 *    gathered from games played: port/tools/shader_keys.py);
 * 3. this PC's own list (ShaderCache\shader_keys.bin): every shader a game
 *    on this PC ever had to make, the game's vertex programs among them.
 *
 * Each compiled shader is kept in ShaderCache\<hash>.cso, so only the first
 * time costs a compile; after that this takes some milliseconds.
 *
 * The game's vertex programs cannot be listed ahead: the game builds them
 * while it runs (TIF_Render_Implement::SetRender_VertexShader and friends),
 * and they are its code, so the port does not carry them. A program's shader
 * is made when the game loads the program (D3DDevice_LoadVertexShader) --
 * seen: all in the first frame of a level, behind the loading screen -- and
 * from then on it is in this PC's list.
 *
 * `buffy_tvs.exe --prepare-shaders` (or RAW2_PREPARE_SHADERS=1) does only
 * this and ends: for an installer. No window, no sound, the game is not
 * started. On stdout one line per shader, "shaders <done>/<total> <which>",
 * then "shaders ready: ..." ; exit code 0 all made, 2 some could not be, 1 no
 * graphics device. */
#include "raw2_native_shader_keys.h"

unsigned nv2a_native_prewarm_keys(const uint8_t *data, size_t size, unsigned made[3], void (*step)(unsigned done, unsigned total));
unsigned nv2a_native_prewarm_file(unsigned made[3], void (*step)(unsigned done, unsigned total));
void nv2a_native_prewarm_fixed(void);
int raw2_prepare_shaders_asked(void);

static const char *s_prep_which;

static void prepare_step(unsigned done, unsigned total)
{
    printf("shaders %u/%u %s\n", done, total, s_prep_which);
    fflush(stdout);
}

static void shaders_prepare(void)
{
    extern double g_gpu_stat_shader_ms;
    extern unsigned g_gpu_stat_shader_n;
    int asked = raw2_prepare_shaders_asked();
    unsigned made[3] = { 0, 0, 0 }, failed = 0, n0 = g_gpu_stat_shader_n;
    double ms0 = g_gpu_stat_shader_ms;
    nv2a_native_prewarm_fixed();
    nv2a_gpu_stretch(NULL, NULL);
    nv2a_gpu_fxaa(NULL, NULL);
    s_prep_which = "of the port's list";
    failed += nv2a_native_prewarm_keys(k_raw2_shader_keys, sizeof k_raw2_shader_keys, made, asked ? prepare_step : NULL);
    s_prep_which = "of this PC's list";
    failed += nv2a_native_prewarm_file(made, asked ? prepare_step : NULL);
    raw2_log("gfx", "shaders before the first frame: %u vertex programs, %u texture-stage, %u combiner; %u made or loaded in %.0f ms%s",
             made[0], made[1], made[2], g_gpu_stat_shader_n - n0, g_gpu_stat_shader_ms - ms0,
             failed ? "; some could not be made" : "");
    if (asked) {
        void nv2a_native_shaders_wait(void);
        nv2a_native_shaders_wait();
        printf("shaders ready: %u vertex programs, %u texture-stage, %u combiner, %u failed, %.0f ms\n",
               made[0], made[1], made[2], failed, g_gpu_stat_shader_ms - ms0);
        fflush(stdout);
        ExitProcess(failed ? 2 : 0);
    }
}

void raw2_native_start(void)
{
    if (s_up)
        return;
    MEM32(D3D_NULL_HARDWARE) = 1;            /* the D3D library's own no-GPU mode (raw2_native_gpuwait.c) */
    { extern void raw2_boot_watch_start(void); raw2_boot_watch_start(); }
    { extern void (*g_xbox_contig_freed)(uint32_t, uint32_t); g_xbox_contig_freed = memory_freed; }
    nv2a_native_rs_layout(RS_FIRST_DEFERRED, RS_FIRST_COMPLEX);
    if (!(s_up = nv2a_gpu_native_begin())) {
        raw2_log("gfx", "no Direct3D 11 device");
        if (!raw2_window_hidden())
            MessageBoxA(NULL, "No graphics device came up.\n\nThe game needs a GPU with Direct3D 11. "
                        "Updating the graphics driver usually fixes this.", "WWE RAW 2", MB_ICONERROR);
        ExitProcess(1);
    }
    raw2_log("gfx", "native renderer on %s, up to %d samples a pixel", gpu_adapter_name(), gpu_max_samples());
    nv2a_native_const_mirror((void *)XBOX_PTR(D3D_CONST_COPY));
    raw2_setting_on_change("display", NULL, on_option, NULL);
    { void raw2_window_made(void); raw2_window_made(); }
    shaders_prepare();
}

/* ── widescreen ──────────────────────────────────────────────────────
 * [display] widescreen = 1 and a frame wider than 4:3. The game draws its 3D
 * picture into a target of its own and stretches that over the screen, so
 * the 3D view is made really wider: the camera's projection gets the frame's
 * shape (raw2_game.c, sub_00186D40 -- the only place it is built, and the
 * game's own visibility tests use the same matrix), and the stretched picture
 * fills the whole frame. The HUD, the menus and the movies are drawn straight
 * to the frame for a 4:3 screen and stay 4:3 in the middle. */
static float s_wide = 1.0f;            /* the frame's aspect over 4:3; 1: not wide */

void raw2_native_set_wide(float aspect_over_43)
{
    s_wide = aspect_over_43 > 1.001f ? aspect_over_43 : 1.0f;
}

/* Wide only while a match is on: the menus are flat pictures and panels laid
 * out for 4:3, drawn into the 3D picture, and are shown at that shape. */
static int s_bars;                     /* a 4:3 movie covers this frame: black beside it */
static int s_marks;                    /* drawing the HUD's marks over things in the ring */

void raw2_native_match(int on) { s_match = on; }
int raw2_native_in_match(void) { return s_match; }
void raw2_native_marks(int on) { s_marks = on; }

/* The shape of the frame the 3D picture ends up on. */
float raw2_native_scene_aspect(void)
{
    return border_off() ? (s_match ? s_wide : 1.0f) * 4.0f / 3.0f : SAFE_W / SAFE_H;
}

/* A draw to the frame itself: is it for the whole frame? The 3D picture is,
 * and so is untextured drawing over the whole screen (fades, the dim behind
 * the pause menu). The game's 2D quads are vertex constants: four corners at
 * c96, c102, c108, c114, transformed by c121..c124, then c125..c128. */
static int frame_wide_draw(const NativeDraw *d, float *middle)
{
    float lo = 1e9f, hi = -1e9f, ylo = 1e9f, yhi = -1e9f, m[8][4], v[4], o[4], w[4];
    int i, j;
    if (d->count != 4)
        return 0;
    if (!(log_on() && (long)s_frame == s_detail_frame) && !s_marks && d->tex[0].res && !(d->tex[0].srv && s_match)
            && !(s_match && (MEM32(d->tex[0].res + 0xC) >> 8 & 0xFF) == 0x24))
        return 0;                                /* a picture: a movie, the title, the menus */
    for (j = 0; j < 8; j++)
        nv2a_native_const_get(121 + j, m[j]);
    for (i = 0; i < 4; i++) {
        nv2a_native_const_get(96 + i * 6, v);
        for (j = 0; j < 4; j++)
            w[j] = m[j][0] * v[0] + m[j][1] * v[1] + m[j][2] * v[2] + m[j][3] * v[3];
        for (j = 0; j < 4; j++)
            o[j] = m[4 + j][0] * w[0] + m[4 + j][1] * w[1] + m[4 + j][2] * w[2] + m[4 + j][3] * w[3];
        if (o[3] != 0.0f) { o[0] /= o[3]; o[1] /= o[3]; }
        if (o[0] < lo) lo = o[0];
        if (o[0] > hi) hi = o[0];
        if (o[1] < ylo) ylo = o[1];
        if (o[1] > yhi) yhi = o[1];
    }
    if (log_on() && (long)s_frame == s_detail_frame)
    {
        uint32_t sp = g_esp, e = sp + 0x400, v2;
        int k = 0;
        fprintf(stderr, "[NATIVE] f%lu quad %g..%g x %g..%g tex %08X from", s_frame, lo, hi, ylo, yhi, d->tex[0].res);
        for (; sp < e && k < 9; sp += 4)
            if ((v2 = MEM32(sp)) > 0x11010 && v2 < 0x19A000 && MEM8(v2 - 5) == 0xE8) {
                fprintf(stderr, " %08X", v2);
                k++;
            }
        fprintf(stderr, "\n");
    }
    *middle = (lo + hi) * 0.5f;
    if (s_match && d->tex[0].res && (MEM32(d->tex[0].res + 0xC) >> 8 & 0xFF) == 0x24 && lo <= -0.89f && hi >= 0.89f)
        s_bars = 1;                              /* a movie over the match: not the match at its sides */
    return lo <= -0.89f && hi >= 0.89f && (!d->tex[0].res || (d->tex[0].srv && s_match));
}

/* Which part of the game's screen the frame shows, for the next draw. */
static void frame_view(const NativeDraw *d, int to_frame)
{
    float w = SAFE_W, x = GUEST_W * 0.5f, middle = 0.0f;
    if (!to_frame || !border_off()) {
        nv2a_native_crop(0.0f, 0.0f, 1.0f, 1.0f);
        return;
    }
    if (s_wide > 1.0f) {
        /* (the 2D program's only vertex data is the corner's number) */
        int quad = (d->attr[0].fmt & 0xFF) == 0x44 && d->attr[0].stride == 4;
        if (!(quad && frame_wide_draw(d, &middle))) {
            w *= s_wide;
            if (s_marks)                         /* over its place in the wide picture, at the HUD's size */
                x += middle * (1.0f - s_wide) * GUEST_W * 0.5f;
        }
    }
    nv2a_native_crop((x - w * 0.5f) / GUEST_W, SAFE_Y / GUEST_H, w / GUEST_W, SAFE_H / GUEST_H);
}

/* A 4:3 movie over a wide match: black at its sides. */
static void side_bars(void)
{
    void nv2a_gpu_overlay_blit_at(GpuTexture *target, GpuTexture *tex, int x, int y, int w, int h);
    static GpuTexture *black;
    int w = (int)((float)s_fb.pw * (1.0f - 1.0f / s_wide) * 0.5f + 0.5f);
    if (!black) {
        static const uint32_t px = 0xFF000000u;
        GpuSubresource sub = { &px, 4 };
        GpuTextureDesc td;
        memset(&td, 0, sizeof td);
        td.width = td.height = td.mips = 1;
        td.format = GPU_FMT_BGRA8;
        td.flags = GPU_TEX_SAMPLED;
        black = gpu_texture_create(&td, &sub);
    }
    if (black && w > 0) {
        nv2a_gpu_overlay_blit_at(s_fb.tex, black, 0, 0, w, (int)s_fb.ph);
        nv2a_gpu_overlay_blit_at(s_fb.tex, black, (int)s_fb.pw - w, 0, w, (int)s_fb.ph);
    }
}

void raw2_native_overlay(void)
{
    void raw2_overlay_test(void);
    void raw2_overlay_frame(GpuTexture *frame, uint32_t pw, uint32_t ph);
    if (!s_up || !s_fb.tex)
        return;
    if (s_bars && s_wide > 1.0f)
        side_bars();
    s_bars = 0;
    gamma_frame();
    raw2_overlay_test();
    raw2_perf_frame();
    raw2_overlay_frame(shown(), s_fb.pw, s_fb.ph);
}

void raw2_native_present(void)
{
    if (!s_up || !fb_ready())
        return;
    s_vp_dirty = 1;
    rt_drop_freed();
    raw2_perf_gpu(1);
    nv2a_gpu_native_present(shown(), GUEST_W, GUEST_H, s_fb.pw, s_fb.ph);
    raw2_perf_gpu(0);
    s_shown_ok = 0;
    options_apply();
    nv2a_native_interp_frame_end();
    nv2a_native_interp_setup(0, s_fb.tex);
    if (log_on()) {
        static DWORD last;
        if (GetTickCount() - last >= 2000) {
            unsigned long long st[4];
            int i;
            last = GetTickCount();
            nv2a_native_stats(st);
            fprintf(stderr, "[NATIVE] frame %lu:", s_frame);
            for (i = 0; i < PATH_COUNT; i++)
                fprintf(stderr, " %s %u", k_path[i], s_count[i]);
            fprintf(stderr, ", %u vertices; fixed-function skipped %u, no target %u; in all: %llu drawn, "
                    "%llu no vertex shader, %llu too big, %llu no pixel shader\n", s_verts, s_ff_skipped, s_no_target,
                    st[0], st[1], st[2], st[3]);
        }
    }
    if (log_on() && (long)s_frame == s_detail_frame) {       /* the render targets as that frame left them */
        int raw2_save_texture(const char *path, GpuTexture *tex);
        int i;
        for (i = 0; i < NATIVE_RTS; i++)
            if (s_rts[i].tex) {
                char fn[200];
                sprintf_s(fn, sizeof fn, "%s\\rt_f%lu_%02d_%08X_%ux%u.png", getenv("RAW2_SHOT_DIR") ? getenv("RAW2_SHOT_DIR") : "runs", s_frame, i,
                          s_rts[i].data, s_rts[i].w, s_rts[i].h);
                raw2_save_texture(fn, rt_sampled(s_rts[i].data, NULL));
            }
    }
    memset(s_count, 0, sizeof s_count);
    s_verts = s_ff_skipped = s_no_target = 0;
    s_frame++;
    if (s_detail_time > 0.0 && raw2_frame_seconds() >= s_detail_time) {
        s_detail_frame = (long)s_frame;
        s_detail_next = s_detail_next ? strchr(s_detail_next, ',') : NULL;
        s_detail_time = s_detail_next ? atof(++s_detail_next) : 0.0;
    }
}

/* The game restarts inside the process (raw2_boot_restart.c): what is kept
 * here by the game's addresses means something else in the next run. The
 * device, the frame, the shaders and the texture and vertex caches (which
 * check contents, not addresses) stay. */
void raw2_native_reboot(void)
{
    int i, n = 0;
    for (i = 0; i < NATIVE_RTS; i++) {
        if (s_rts[i].tex) n++;
        rt_release(&s_rts[i]);
    }
    s_backbuffer = 0;
    s_ramp_on = 0;                  /* the game sets its brightness again */
    s_vp_dirty = 1;
    memset(s_tm_set, 0, sizeof s_tm_set);
    raw2_log("gfx", "restart: %d render targets released; device, shaders and caches kept", n);
}
