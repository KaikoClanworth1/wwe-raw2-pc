/**
 * Overlay: text and rectangles drawn by the port over the game's picture
 * (raw2.h: raw2_overlay_rect, raw2_overlay_text, raw2_overlay_text_width).
 * For Menu's and Logs' own pages and messages.
 *
 * Immediate mode: what is to be on screen is asked for again every frame
 * (from any thread, at any time before the frame is shown); a frame nobody
 * drew on costs nothing. Coordinates are the game's own 640x480 screen,
 * whatever size the picture is drawn at; the overlay is part of the frame,
 * so it is in screenshots and frame dumps too.
 *
 * The items are painted with GDI, at the frame's own size so that text is
 * sharp at any resolution, into a canvas just large enough for them,
 * premultiplied, and laid over the frame by the GPU just before it is shown.
 * The canvas is painted again only when the items differ from the last
 * frame's.
 */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <math.h>

#include "gpu.h"
#include "raw2.h"
#include "raw2_native.h"

void nv2a_gpu_overlay_blit_at(GpuTexture *target, GpuTexture *tex, int x, int y, int w, int h);   /* nv2a_overlay.inc */

#define OV_ITEMS 512
#define OV_TEXT  160

typedef struct {
    int kind;                          /* 0 rectangle, 1 text */
    float x, y, w, h;                  /* 640x480 units; text: h is the letter height */
    uint32_t argb;
    char text[OV_TEXT];
} OvItem;

static CRITICAL_SECTION s_cs;
static volatile LONG s_cs_ready;
static OvItem s_items[OV_ITEMS];
static int s_count;
static uint64_t s_painted_hash;
static int s_painted_any;

static HDC s_dc;
static HBITMAP s_bmp;
static uint32_t *s_scratch;            /* GDI's surface: text in white on black */
static uint32_t *s_canvas;             /* premultiplied BGRA */
static int s_cw, s_ch;                 /* the canvas, pixels */
static int s_x0, s_y0;                 /* ... and where in the frame it goes */
static int s_fw, s_fh;                 /* the frame */
static GpuTexture *s_tex;

static void lock(void)
{
    if (InterlockedCompareExchange(&s_cs_ready, 1, 0) == 0) {
        InitializeCriticalSection(&s_cs);
        InterlockedExchange(&s_cs_ready, 2);
    }
    while (s_cs_ready != 2)
        Sleep(0);
    EnterCriticalSection(&s_cs);
}

void raw2_overlay_rect(float x, float y, float w, float h, uint32_t argb)
{
    lock();
    if (s_count < OV_ITEMS) {
        OvItem *it = &s_items[s_count++];
        memset(it, 0, sizeof *it);
        it->x = x; it->y = y; it->w = w; it->h = h; it->argb = argb;
    }
    LeaveCriticalSection(&s_cs);
}

void raw2_overlay_text(float x, float y, float height, uint32_t argb, const char *text)
{
    if (!text || !*text)
        return;
    lock();
    if (s_count < OV_ITEMS) {
        OvItem *it = &s_items[s_count++];
        memset(it, 0, sizeof *it);
        it->kind = 1;
        it->x = x; it->y = y; it->h = height; it->argb = argb;
        strncpy_s(it->text, sizeof it->text, text, _TRUNCATE);
    }
    LeaveCriticalSection(&s_cs);
}

static HFONT font_for(int px)
{
    static HFONT f[8];
    static int fpx[8];
    int i;
    if (px < 6) px = 6;
    for (i = 0; i < 8 && f[i]; i++)
        if (fpx[i] == px)
            return f[i];
    if (i == 8) {                                  /* (the sizes changed: start over) */
        for (i = 0; i < 8; i++) { DeleteObject(f[i]); f[i] = NULL; }
        i = 0;
    }
    fpx[i] = px;
    f[i] = CreateFontA(-px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    return f[i];
}

/* The width `text` takes at that letter height, in 640x480 units. */
float raw2_overlay_text_width(float height, const char *text)
{
    static HDC dc;
    SIZE sz = { 0, 0 };
    float w = 0.0f;
    int px = (int)(height * 2.25f + 0.5f);          /* measured at 1080 lines */
    if (!text || !*text)
        return 0.0f;
    lock();
    if (!dc)
        dc = CreateCompatibleDC(NULL);
    if (dc) {
        SelectObject(dc, font_for(px));
        if (GetTextExtentPoint32A(dc, text, (int)strlen(text), &sz))
            w = (float)sz.cx / 2.25f;
    }
    LeaveCriticalSection(&s_cs);
    return w;
}

static int canvas(int w, int h)
{
    BITMAPINFO bi;
    if (s_dc && s_bmp && s_cw == w && s_ch == h)
        return 1;
    if (s_bmp) { DeleteObject(s_bmp); s_bmp = NULL; }
    free(s_canvas); s_canvas = NULL;
    if (s_tex) { gpu_texture_release(s_tex); s_tex = NULL; }
    if (!s_dc && !(s_dc = CreateCompatibleDC(NULL)))
        return 0;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    s_bmp = CreateDIBSection(s_dc, &bi, DIB_RGB_COLORS, (void **)&s_scratch, NULL, 0);
    s_canvas = (uint32_t *)malloc((size_t)w * h * 4);
    if (!s_bmp || !s_canvas)
        return 0;
    SelectObject(s_dc, s_bmp);
    SetBkMode(s_dc, TRANSPARENT);
    SetTextColor(s_dc, RGB(255, 255, 255));
    s_cw = w; s_ch = h;
    s_painted_any = 0;
    return 1;
}

/* `cov` (0..255) of colour argb over the canvas pixel, premultiplied. */
static void over(uint32_t *px, uint32_t argb, uint32_t cov)
{
    uint32_t a = ((argb >> 24) & 255) * cov / 255, ia = 255 - a;
    uint32_t r = ((argb >> 16) & 255) * a / 255, g = ((argb >> 8) & 255) * a / 255, b = (argb & 255) * a / 255;
    uint32_t d = *px;
    uint32_t da = (d >> 24) * ia / 255 + a, dr = ((d >> 16) & 255) * ia / 255 + r;
    uint32_t dg = ((d >> 8) & 255) * ia / 255 + g, db = (d & 255) * ia / 255 + b;
    *px = (da << 24) | (dr << 16) | (dg << 8) | db;
}

/* An item's place in the frame, pixels. A frame wider than 4:3: the 640x480
 * screen is its middle (x below 0 and above 640 are the sides). */
static void place(const OvItem *it, RECT *r)
{
    float s = (float)s_fh / 480.0f, ox = ((float)s_fw / s - 640.0f) * 0.5f;
    if (ox < 0.0f) ox = 0.0f;
    r->left = (LONG)floorf((it->x + ox) * s + 0.5f);
    r->top = (LONG)floorf(it->y * s + 0.5f);
    if (it->kind == 0) {
        r->right = (LONG)floorf((it->x + ox + it->w) * s + 0.5f);
        r->bottom = (LONG)floorf((it->y + it->h) * s + 0.5f);
    } else {
        SIZE sz = { 0, 0 };
        if (!s_dc)
            s_dc = CreateCompatibleDC(NULL);
        SelectObject(s_dc, font_for((int)(it->h * s + 0.5f)));
        GetTextExtentPoint32A(s_dc, it->text, (int)strlen(it->text), &sz);
        r->right = r->left + sz.cx + 2;
        r->bottom = r->top + sz.cy + 2;
    }
}

static void paint(const OvItem *items, const RECT *at, int n)
{
    float s = (float)s_fh / 480.0f;
    int i, x, y;
    memset(s_canvas, 0, (size_t)s_cw * s_ch * 4);
    for (i = 0; i < n; i++) {
        const OvItem *it = &items[i];
        RECT r = at[i], full;
        OffsetRect(&r, -s_x0, -s_y0);
        full = r;
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > s_cw) r.right = s_cw;
        if (r.bottom > s_ch) r.bottom = s_ch;
        if (r.right <= r.left || r.bottom <= r.top)
            continue;
        if (it->kind == 0) {
            for (y = r.top; y < r.bottom; y++)
                for (x = r.left; x < r.right; x++)
                    over(&s_canvas[y * s_cw + x], it->argb, 255);
            continue;
        }
        for (y = r.top; y < r.bottom; y++)
            memset(&s_scratch[y * s_cw + r.left], 0, (size_t)(r.right - r.left) * 4);
        SelectObject(s_dc, font_for((int)(it->h * s + 0.5f)));
        TextOutA(s_dc, full.left, full.top, it->text, (int)strlen(it->text));
        GdiFlush();
        for (y = r.top; y < r.bottom; y++)
            for (x = r.left; x < r.right; x++) {
                uint32_t p = s_scratch[y * s_cw + x], c = (p >> 8) & 255;       /* white on black: any channel is the coverage */
                if (c)
                    over(&s_canvas[y * s_cw + x], it->argb, c);
            }
    }
}

/* Once a frame, game thread, before the frame is shown and dumped: this
 * frame's items over `frame` (pw x ph pixels), and the list emptied. */
void raw2_overlay_frame(GpuTexture *frame, uint32_t pw, uint32_t ph)
{
    static OvItem items[OV_ITEMS];
    uint64_t h = 1469598103934665603ull;
    static RECT at[OV_ITEMS];
    RECT all = { 0, 0, 0, 0 }, frame_r = { 0, 0, 0, 0 };
    int n, i;
    lock();
    n = s_count;
    if (n)
        memcpy(items, s_items, (size_t)n * sizeof items[0]);
    s_count = 0;
    LeaveCriticalSection(&s_cs);
    if (!n || !frame || !pw || !ph)
        return;
    for (i = 0; i < n; i++) {                      /* (a text's bytes after its end are zero) */
        const uint8_t *p = (const uint8_t *)&items[i];
        size_t k, bytes = offsetof(OvItem, text) + strlen(items[i].text);
        for (k = 0; k < bytes; k++)
            h = (h ^ p[k]) * 1099511628211ull;
    }
    h = (h ^ pw) * 1099511628211ull;
    h = (h ^ ph) * 1099511628211ull;
    if (!s_painted_any || h != s_painted_hash || !s_tex) {
        int w, hh;
        lock();                                    /* (the fonts are shared with raw2_overlay_text_width) */
        s_fw = (int)pw; s_fh = (int)ph;
        for (i = 0; i < n; i++) {
            place(&items[i], &at[i]);
            if (!IsRectEmpty(&at[i]))
                UnionRect(&all, &all, &at[i]);
        }
        frame_r.right = s_fw; frame_r.bottom = s_fh;
        if (!IntersectRect(&all, &all, &frame_r)) {
            LeaveCriticalSection(&s_cs);
            return;
        }
        s_x0 = all.left; s_y0 = all.top;
        w = (all.right - all.left + 63) & ~63;     /* (in steps: not a new canvas for every changed number) */
        hh = (all.bottom - all.top + 31) & ~31;
        if (s_dc && s_cw >= w && s_ch >= hh && s_cw <= w + 128 && s_ch <= hh + 64) { w = s_cw; hh = s_ch; }
        if (!canvas(w, hh)) {
            LeaveCriticalSection(&s_cs);
            return;
        }
        paint(items, at, n);
        LeaveCriticalSection(&s_cs);
        if (!s_tex) {
            GpuTextureDesc td;
            memset(&td, 0, sizeof td);
            td.width = (uint32_t)s_cw; td.height = (uint32_t)s_ch; td.mips = 1;
            td.format = GPU_FMT_BGRA8;
            td.flags = GPU_TEX_SAMPLED;
            if (!(s_tex = gpu_texture_create(&td, NULL)))
                return;
        }
        gpu_texture_update(s_tex, 0, 0, s_canvas, (uint32_t)s_cw * 4);
        s_painted_hash = h;
        s_painted_any = 1;
    }
    nv2a_gpu_overlay_blit_at(frame, s_tex, s_x0, s_y0, s_cw, s_ch);
}

/* RAW2_OVERLAY_TEST=1: a panel with text every frame, to see the overlay in
 * a frame dump without Menu or Logs. */
void raw2_overlay_test(void)
{
    static int on = -1;
    char line[96];
    if (on < 0)
        on = getenv("RAW2_OVERLAY_TEST") != NULL;
    if (!on)
        return;
    raw2_overlay_rect(20, 20, 300, 78, 0xC0101420u);
    raw2_overlay_rect(20, 20, 300, 2, 0xFFB090FFu);
    raw2_overlay_text(30, 28, 18, 0xFFFFFFFFu, "Overlay test");
    wsprintfA(line, "%d fps  -  text and rectangles over the frame", (int)(raw2_fps() + 0.5f));
    raw2_overlay_text(30, 54, 12, 0xFFC8C8E8u, line);
    raw2_overlay_text(30, 72, 10, 0xFF80E0A0u, "ABCDEFGHIJKLM nopqrstuvwxyz 0123456789");
}
