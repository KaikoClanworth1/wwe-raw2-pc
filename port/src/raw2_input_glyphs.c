/* Controls: button pictures for the device in the player's hands.
 *
 * The game has its button pictures on five sheets: a page of 24x24 icons that its texts and menu bars use, three
 * pages of the match display, and a page of menu pieces. When one of them is drawn, the renderer asks here
 * (raw2_input_glyph_texture). The answer is a copy of the sheet, made on the player's PC from the game's own
 * texture in memory, four times the size, with the buttons painted over: an Xbox, PlayStation or Switch controller's,
 * or the keys and mouse buttons this player has bound. Nothing of the game's files is changed or kept.
 *
 * Every picture is drawn by the code below in the manner of the originals (shiny balls with black letters, black
 * bevelled keys with white ones). Sheets are made on a thread of their own; until one is ready the one before
 * stays, so a change of device costs the game no time. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "raw2_input_priv.h"

#define SC 4                                    /* our sheets are this many times the game's */

/* ── a small canvas, straight alpha ── */

typedef struct { int w, h; float *p; } cv;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void over(cv *c, int x, int y, float r, float g, float b, float a)
{
    float *d = c->p + 4 * (y * c->w + x), oa;
    if (a <= 0.002f || x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    oa = a + d[3] * (1.0f - a);
    d[0] = (r * a + d[0] * d[3] * (1.0f - a)) / oa;
    d[1] = (g * a + d[1] * d[3] * (1.0f - a)) / oa;
    d[2] = (b * a + d[2] * d[3] * (1.0f - a)) / oa;
    d[3] = oa;
}

typedef struct { float r, g, b; } rgb;

#define EACH(X0, Y0, X1, Y1) \
    int x, y, xa = (int)floorf(X0) - 1, ya = (int)floorf(Y0) - 1, xb = (int)ceilf(X1) + 1, yb = (int)ceilf(Y1) + 1; \
    if (xa < 0) xa = 0; if (ya < 0) ya = 0; if (xb > c->w) xb = c->w; if (yb > c->h) yb = c->h; \
    for (y = ya; y < yb; y++) for (x = xa; x < xb; x++)

/* a shiny ball with a dark edge */
static void ball(cv *c, float cx, float cy, float r, rgb col, float gloss)
{
    EACH(cx - r, cy - r, cx + r, cy + r) {
        float dx = (x + 0.5f - cx) / r, dy = (y + 0.5f - cy) / r, d = sqrtf(dx * dx + dy * dy), cov = clampf((1.0f - d) * r + 0.5f, 0, 1);
        float in = 0.93f, nz, dif, sp, rim, k;
        if (cov <= 0) continue;
        if (d > in) { over(c, x, y, 0.05f, 0.05f, 0.06f, cov); continue; }
        nz = sqrtf(1.0f - d * d / (in * in) * 0.96f);
        dif = clampf(dx * -0.52f + dy * -0.58f + nz * 0.63f, 0, 1);
        sp = powf(clampf(dx * -0.33f + dy * -0.40f + nz * 0.86f, 0, 1), 26.0f) * gloss;
        rim = clampf((d - 0.72f) * 2.6f, 0, 1) * clampf((dx + dy) * 0.55f, 0, 1) * 0.45f * gloss;   /* light from behind */
        k = 0.42f + 0.80f * dif;
        over(c, x, y, clampf(col.r * k + sp * 0.75f + rim, 0, 1), clampf(col.g * k + sp * 0.75f + rim, 0, 1), clampf(col.b * k + sp * 0.75f + rim, 0, 1), cov);
    }
}

static float sd_box(float x, float y, float cx, float cy, float hx, float hy, float rad)
{
    float qx = fabsf(x - cx) - hx + rad, qy = fabsf(y - cy) - hy + rad, ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - rad;
}

/* a black key in a grey bevel */
static void key(cv *c, float cx, float cy, float hx, float hy, float bevel)
{
    EACH(cx - hx, cy - hy, cx + hx, cy + hy) {
        float fx = x + 0.5f, fy = y + 0.5f, d = sd_box(fx, fy, cx, cy, hx, hy, bevel * 0.8f), cov = clampf(0.5f - d, 0, 1);
        float u = (fx - cx) / hx, v = (fy - cy) / hy, g;
        if (cov <= 0) continue;
        if (d < -bevel) { g = 0.03f + 0.05f * clampf(-v, 0, 1); over(c, x, y, g, g, g * 1.1f, cov); continue; }
        g = fabsf(v) * hy + bevel > hy * 1.0f && fabsf(v) * hy - hy > fabsf(u) * hx - hx ? (v < 0 ? 0.74f : 0.30f) : (u < 0 ? 0.60f : 0.38f);
        if (d > -bevel * 0.25f) g *= 0.45f;
        over(c, x, y, g, g, g * 1.02f, cov);
    }
}

static void seg(cv *c, float ax, float ay, float bx, float by, float w, rgb col)
{
    float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy, h = w * 0.5f;
    EACH((ax < bx ? ax : bx) - h, (ay < by ? ay : by) - h, (ax > bx ? ax : bx) + h, (ay > by ? ay : by) + h) {
        float px = x + 0.5f - ax, py = y + 0.5f - ay, t = l > 0 ? clampf((px * dx + py * dy) / l, 0, 1) : 0;
        px -= dx * t; py -= dy * t;
        over(c, x, y, col.r, col.g, col.b, clampf(h - sqrtf(px * px + py * py) + 0.5f, 0, 1));
    }
}

static void ring(cv *c, float cx, float cy, float r, float w, rgb col)
{
    EACH(cx - r - w, cy - r - w, cx + r + w, cy + r + w)
        over(c, x, y, col.r, col.g, col.b, clampf(w * 0.5f - fabsf(sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy)) - r) + 0.5f, 0, 1));
}

static void box(cv *c, float cx, float cy, float hx, float hy, float rad, rgb col)
{
    EACH(cx - hx, cy - hy, cx + hx, cy + hy)
        over(c, x, y, col.r, col.g, col.b, clampf(0.5f - sd_box(x + 0.5f, y + 0.5f, cx, cy, hx, hy, rad), 0, 1));
}

/* an arrow head: dir 0 up 1 down 2 left 3 right */
static void head(cv *c, float cx, float cy, float s, int dir, rgb col)
{
    EACH(cx - s, cy - s, cx + s, cy + s) {
        float u = x + 0.5f - cx, v = y + 0.5f - cy, a, b, d;
        a = dir == 0 ? v : dir == 1 ? -v : dir == 2 ? u : -u;       /* along: -s tip .. s base */
        b = fabsf(dir < 2 ? u : v);
        d = fmaxf(a - s * 0.6f, (b - (a + s * 0.8f) * 0.72f) * 0.81f);
        over(c, x, y, col.r, col.g, col.b, clampf(0.5f - d, 0, 1));
    }
}

/* Text, centred by what it inks, no wider than maxw; cap: height of a capital. Drawn by GDI at three times the size. */
static void text(cv *c, const WCHAR *s, float cx, float cy, float cap, float maxw, rgb col)
{
    enum { SS = 3 };
    BITMAPINFO bi;
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bm;
    HFONT f;
    HGDIOBJ ob, of;
    int fh = (int)(cap * SS / 0.70f + 0.5f), n = lstrlenW(s), W = fh * (n + 1) + 16, H = fh * 2, x, y, x0 = W, y0 = H, x1 = -1, y1 = -1;
    const uint32_t *px;
    float k = 1.0f / SS, w, h;
    if (!dc) return;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bm) { DeleteDC(dc); return; }
    ob = SelectObject(dc, bm);
    memset(bits, 0, (size_t)W * H * 4);
    f = CreateFontW(-fh, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial");
    of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    TextOutW(dc, 8, fh / 4, s, n);
    GdiFlush();
    px = (const uint32_t *)bits;
    for (y = 0; y < H; y++) for (x = 0; x < W; x++)
        if (px[y * W + x] & 0xFF00) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    if (x1 >= x0) {
        w = (x1 - x0 + 1) * k; h = (y1 - y0 + 1) * k;
        {   /* narrower first, then smaller */
            float sx = maxw > 0 && w > maxw ? maxw / w : 1.0f, sy = sx < 0.72f ? sx / 0.72f : 1.0f;
            float ox = cx - w * sx * 0.5f, oy = cy - h * sy * 0.5f;
            for (y = (int)oy - 1; y < oy + h * sy + 1; y++)
                for (x = (int)ox - 1; x < ox + w * sx + 1; x++) {
                    int i, j, sum = 0;
                    for (j = 0; j < 4; j++) for (i = 0; i < 4; i++) {
                        int u = x0 + (int)floorf((x + (i + 0.5f) / 4 - ox) / sx / k), v = y0 + (int)floorf((y + (j + 0.5f) / 4 - oy) / sy / k);
                        if (u >= x0 && u <= x1 && v >= y0 && v <= y1) sum += px[v * W + u] >> 8 & 0xFF;
                    }
                    over(c, x, y, col.r, col.g, col.b, sum / (16.0f * 255.0f));
                }
        }
    }
    SelectObject(dc, of); SelectObject(dc, ob);
    DeleteObject(f); DeleteObject(bm); DeleteDC(dc);
}

static void text8(cv *c, const char *s, float cx, float cy, float cap, float maxw, rgb col)
{
    WCHAR w[24];
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 24);
    w[23] = 0;
    text(c, w, cx, cy, cap, maxw, col);
}

/* ── the pictures ── */

static const rgb BLACK = { 0.02f, 0.02f, 0.02f }, WHITE = { 0.97f, 0.97f, 0.97f }, AMBER = { 1.0f, 0.72f, 0.10f };

static void stick_pic(cv *c, float cx, float cy, float d, const char *l, int click)
{
    static const rgb G = { 0.30f, 0.30f, 0.32f }, T = { 0.16f, 0.16f, 0.17f };
    ball(c, cx, cy, d * 0.5f, G, 0.35f);
    ball(c, cx, cy, d * 0.36f, T, 0.5f);
    ring(c, cx, cy, d * 0.36f, d * 0.03f, click ? AMBER : G);
    text8(c, l, cx, cy, d * 0.34f, d * 0.55f, WHITE);
}

static void dpad_pic(cv *c, float cx, float cy, float d, int dir)     /* dir -1: all of it */
{
    static const rgb G = { 0.34f, 0.34f, 0.36f }, K = { 0.04f, 0.04f, 0.05f };
    float a = d * 0.46f, b = d * 0.165f, m = d * 0.30f, s = d * 0.10f;
    int i;
    ball(c, cx, cy, d * 0.5f, G, 0.25f);
    box(c, cx, cy, a, b, d * 0.04f, K); box(c, cx, cy, b, a, d * 0.04f, K);
    for (i = 0; i < 4; i++)
        head(c, cx + (i == 2 ? -m : i == 3 ? m : 0), cy + (i == 0 ? -m : i == 1 ? m : 0), s, i, dir < 0 ? WHITE : dir == i ? AMBER : G);
}

static void arrow_key(cv *c, float cx, float cy, float d, int dir)
{
    key(c, cx, cy, d * 0.45f, d * 0.45f, d * 0.08f);
    head(c, cx, cy, d * 0.24f, dir, WHITE);
}

/* which: 0 left 1 right 2 middle 3 wheel up 4 wheel down */
static void mouse_pic(cv *c, float cx, float cy, float d, int which)
{
    static const rgb G = { 0.55f, 0.55f, 0.58f };
    float hw = d * 0.33f, hh = d * 0.47f, split = cy - d * 0.02f, w = d * 0.05f;
    {
        EACH(cx - hw, cy - hh, cx + hw, cy + hh) {
            float fx = x + 0.5f, fy = y + 0.5f, e = sd_box(fx, fy, cx, cy, hw, hh, hw * 0.95f), cov = clampf(0.5f - e, 0, 1);
            float g = 0.05f + 0.10f * clampf((cy - fy) / hh, 0, 1);
            int half = fx > cx;
            if (cov <= 0) continue;
            if (e > -w) over(c, x, y, G.r, G.g, G.b, cov);
            else if (fy < split - w * 0.5f && which < 2 && half == which) over(c, x, y, AMBER.r, AMBER.g * (0.8f + 0.2f * (split - fy) / hh), AMBER.b, 1);
            else over(c, x, y, g, g, g, 1);
        }
    }
    seg(c, cx - hw + w, split, cx + hw - w, split, w * 0.8f, G);
    seg(c, cx, cy - hh + w, cx, split, w * 0.8f, G);
    if (which >= 2) {
        box(c, cx, cy - hh * 0.50f, d * 0.10f, d * 0.17f, d * 0.09f, BLACK);
        box(c, cx, cy - hh * 0.50f, d * 0.075f, d * 0.145f, d * 0.07f, AMBER);
    }
    if (which >= 3) head(c, cx, cy + hh * 0.46f, d * 0.16f, which == 3 ? 0 : 1, WHITE);
}

static void key_pic(cv *c, float cx, float cy, float d, int code)
{
    static const struct { int vk; const char *t; } sh[] = {
        { VK_BACK, "Bksp" }, { VK_ESCAPE, "Esc" }, { VK_RETURN, "Enter" }, { VK_SPACE, "Space" }, { VK_TAB, "Tab" }, { VK_LSHIFT, "Shift" }, { VK_RSHIFT, "Shift" },
        { VK_LCONTROL, "Ctrl" }, { VK_RCONTROL, "Ctrl" }, { VK_LMENU, "Alt" }, { VK_RMENU, "Alt" }, { VK_CAPITAL, "Caps" },
        { VK_PRIOR, "PgUp" }, { VK_NEXT, "PgDn" }, { VK_DELETE, "Del" }, { VK_INSERT, "Ins" }, { VK_OEM_COMMA, "," }, { VK_ADD, "+" },
        { VK_XBUTTON1, "M4" }, { VK_XBUTTON2, "M5" },
    };
    const char *t = in_key_name(code);
    int i;
    if (code >= VK_LEFT && code <= VK_DOWN) { arrow_key(c, cx, cy, d, code == VK_UP ? 0 : code == VK_DOWN ? 1 : code == VK_LEFT ? 2 : 3); return; }
    if (code == VK_LBUTTON || code == VK_RBUTTON || code == VK_MBUTTON || code == IN_KEY_WHEEL_UP || code == IN_KEY_WHEEL_DOWN) {
        mouse_pic(c, cx, cy, d, code == VK_LBUTTON ? 0 : code == VK_RBUTTON ? 1 : code == VK_MBUTTON ? 2 : code == IN_KEY_WHEEL_UP ? 3 : 4);
        return;
    }
    for (i = 0; i < (int)(sizeof sh / sizeof sh[0]); i++)
        if (sh[i].vk == code) t = sh[i].t;
    if (!strncmp(t, "Num", 3) && t[3]) t += 3;
    key(c, cx, cy, strlen(t) > 2 ? d * 0.5f : d * 0.45f, d * 0.45f, d * 0.08f);
    text8(c, t, cx, cy, strlen(t) > 2 ? d * 0.40f : d * 0.52f, strlen(t) > 2 ? d * 0.80f : d * 0.66f, WHITE);
}

/* four keys as one picture: up, left, down, right */
static void keys4_pic(cv *c, float cx, float cy, float d, const int *k)
{
    float s = d * 0.36f;
    key_pic(c, cx, cy - s * 0.52f, s, k[0]);
    key_pic(c, cx - s * 0.98f, cy + s * 0.50f, s, k[2]);
    key_pic(c, cx, cy + s * 0.50f, s, k[1]);
    key_pic(c, cx + s * 0.98f, cy + s * 0.50f, s, k[3]);
}

static void pad_pic(cv *c, float cx, float cy, float d, int set, int src)
{
    static const rgb xb[4] = { { 0.20f, 0.80f, 0.20f }, { 0.92f, 0.10f, 0.16f }, { 0.08f, 0.55f, 0.95f }, { 1.00f, 0.76f, 0.16f } };
    static const rgb ps[4] = { { 0.50f, 0.70f, 1.00f }, { 1.00f, 0.36f, 0.36f }, { 1.00f, 0.55f, 0.85f }, { 0.25f, 0.92f, 0.70f } };
    static const rgb dark = { 0.13f, 0.13f, 0.15f }, grey = { 0.36f, 0.36f, 0.38f };
    static const char *const sw[4] = { "B", "A", "Y", "X" };
    static const char *const sh[3][4] = { { "LB", "RB", "LT", "RT" }, { "L1", "R1", "L2", "R2" }, { "L", "R", "ZL", "ZR" } };
    float r = d * 0.5f, w = d * 0.09f, k = d * 0.17f;
    char t[4];
    int b = src - 1;                            /* HB_* (raw2_input_bind.c: PS_BTN is 1) */
    if (src <= 0) { ring(c, cx, cy, r * 0.7f, w, grey); return; }
    if (b >= HB_COUNT + 2) {                    /* half a stick */
        int dir = (b - HB_COUNT - 2) & 3;
        stick_pic(c, cx, cy, d, b >= HB_COUNT + 6 ? "R" : "L", 0);
        head(c, cx + (dir == 2 ? -r : dir == 3 ? r : 0) * 0.80f, cy + (dir == 0 ? -r : dir == 1 ? r : 0) * 0.80f, d * 0.13f, dir, AMBER);
        return;
    }
    if (b == HB_LB || b == HB_RB || b >= HB_COUNT) {
        int i = b == HB_LB ? 0 : b == HB_RB ? 1 : b == HB_COUNT ? 2 : 3;
        if (set == RAW2_GLYPHS_STICK) { t[0] = (char)('5' + i); t[1] = 0; ball(c, cx, cy, r, dark, 0.8f); text8(c, t, cx, cy, d * 0.46f, 0, WHITE); return; }
        key(c, cx, cy, d * 0.46f, d * 0.42f, d * 0.08f);
        text8(c, sh[set][i], cx, cy, d * 0.46f, d * 0.68f, WHITE);
        return;
    }
    if (b >= HB_UP && b <= HB_RIGHT) { dpad_pic(c, cx, cy, d, b - HB_UP); return; }
    if (b == HB_L3 || b == HB_R3) { stick_pic(c, cx, cy, d, b == HB_L3 ? "L" : "R", 1); return; }
    if (set == RAW2_GLYPHS_STICK) {             /* a button by its number */
        static const uint8_t num[HB_COUNT] = { 1, 2, 3, 4, 5, 6, 10, 9, 11, 12, 0, 0, 0, 0, 13, 14, 15, 16, 17, 18, 19 };
        sprintf_s(t, sizeof t, "%d", num[b]);
        ball(c, cx, cy, r, dark, 0.8f);
        text8(c, t, cx, cy, d * 0.46f, d * 0.66f, WHITE);
        return;
    }
    if (b <= HB_Y) {
        if (set == RAW2_GLYPHS_XBOX) {
            ball(c, cx, cy, r, xb[b], 1.0f);
            text8(c, b == 0 ? "A" : b == 1 ? "B" : b == 2 ? "X" : "Y", cx, cy, d * 0.50f, 0, BLACK);
        } else if (set == RAW2_GLYPHS_SWITCH) {
            ball(c, cx, cy, r, grey, 0.9f);
            text8(c, sw[b], cx, cy, d * 0.50f, 0, WHITE);
        } else {
            ball(c, cx, cy, r, dark, 0.9f);
            if (b == 0) { seg(c, cx - k, cy - k, cx + k, cy + k, w, ps[0]); seg(c, cx + k, cy - k, cx - k, cy + k, w, ps[0]); }
            else if (b == 1) ring(c, cx, cy, d * 0.21f, w, ps[1]);
            else if (b == 2) { seg(c, cx - k, cy - k, cx + k, cy - k, w, ps[2]); seg(c, cx + k, cy - k, cx + k, cy + k, w, ps[2]);
                               seg(c, cx + k, cy + k, cx - k, cy + k, w, ps[2]); seg(c, cx - k, cy + k, cx - k, cy - k, w, ps[2]); }
            else { float h = d * 0.23f, y0 = cy - h * 0.95f, y1 = cy + h * 0.62f;
                   seg(c, cx, y0, cx + h, y1, w, ps[3]); seg(c, cx + h, y1, cx - h, y1, w, ps[3]); seg(c, cx - h, y1, cx, y0, w, ps[3]); }
        }
        return;
    }
    ball(c, cx, cy, r, dark, 0.9f);
    if (set == RAW2_GLYPHS_SWITCH && (b == HB_START || b == HB_BACK)) {
        seg(c, cx - k, cy, cx + k, cy, w, WHITE);
        if (b == HB_START) seg(c, cx, cy - k, cx, cy + k, w, WHITE);
    } else if (b == HB_START) {                 /* three lines */
        int i;
        for (i = -1; i <= 1; i++) seg(c, cx - k, cy + i * d * 0.13f, cx + k, cy + i * d * 0.13f, d * 0.06f, WHITE);
    } else if (b == HB_BACK && set == RAW2_GLYPHS_PS) {
        seg(c, cx, cy + k, cx, cy - k * 0.5f, d * 0.06f, WHITE);
        seg(c, cx - k, cy + k, cx - k * 0.8f, cy - k * 0.2f, d * 0.06f, WHITE); seg(c, cx + k, cy + k, cx + k * 0.8f, cy - k * 0.2f, d * 0.06f, WHITE);
    } else if (b == HB_BACK) {                  /* two windows */
        ring(c, cx - k * 0.4f, cy - k * 0.4f, d * 0.12f, d * 0.05f, WHITE); ring(c, cx + k * 0.4f, cy + k * 0.4f, d * 0.12f, d * 0.05f, WHITE);
    } else if (b >= HB_PADDLE1 && b <= HB_PADDLE4) {
        t[0] = 'P'; t[1] = (char)('1' + b - HB_PADDLE1); t[2] = 0;
        text8(c, t, cx, cy, d * 0.40f, d * 0.7f, WHITE);
    } else
        ring(c, cx, cy, d * 0.16f, w, WHITE);
}

/* ── the sheets ── */

/* what is on them, in the sheet's own pixels; act: an action (raw2_input_bind.c's order) or one of these */
enum { A_, B_, X_, Y_, BLACK_, WHITE_, LT_, RT_, START_, BACK_, UP_, DOWN_, LEFT_, RIGHT_, LSU_, RSU_ = 18, DPAD_ = 100, LS_, RS_ };
typedef struct { short act; float cx, cy, d, cw, ch; } spot;    /* cw, ch: half of what is cleared first */
#define CELL(i, a) { a, (i) % 5 * 24 + 12.0f, (i) / 5 * 24 + 12.0f, 21.0f, 12, 12 }
static const spot k_icons[] = {
    CELL(0, A_), CELL(1, B_), CELL(2, X_), CELL(3, Y_), CELL(4, WHITE_), CELL(5, BLACK_), CELL(6, LT_), CELL(7, RT_),
    CELL(8, DPAD_), CELL(9, LS_), CELL(10, RS_), CELL(15, START_), CELL(16, BACK_), { -1 } };
static const spot k_hud0[] = { { Y_, 35.2f, 208.6f, 18.5f, 10, 10 }, { X_, 20.0f, 240.2f, 18, 10, 10 }, { A_, 34.4f, 240.2f, 18, 10, 10 }, { -1 } };
static const spot k_hud1[] = { { A_, 14.0f, 175.0f, 18, 11, 11 }, { X_, 42.5f, 175.0f, 18, 11, 11 }, { BLACK_, 70.9f, 175.0f, 18, 11, 11 },
                               { X_, 92.5f, 174.5f, 16, 8, 9.5f }, { A_, 103.8f, 174.5f, 16, 9, 9.5f }, { -1 } };
static const spot k_menu[] = { { LT_, 235.5f, 209.5f, 13.5f, 7.2f, 6.2f }, { RT_, 256.5f, 209.5f, 13.5f, 7.2f, 6.2f }, { -1 } };

static const spot k_bar[] = { { A_, 50.0f, 15.9f, 18.5f, 10, 10 }, { B_, 26.0f, 49.0f, 18.5f, 10, 10 }, { -1 } };
static const spot k_title[] = { { A_, 121.3f, 91.9f, 19.5f, 11, 12 }, { X_, 89.5f, 239.4f, 19.5f, 11, 12 }, { -1 } };

typedef struct { uint32_t sig; int fmt, w, h; const spot *s; const char *name; } sheet;     /* fmt: 0x0E DXT3, 0x0F DXT5 */
static const sheet k_sheet[] = {
    { 0x70B4A200, 0x0E, 128, 128, k_icons, "text icons" },
    { 0xA81F5CF8, 0x0F, 128, 256, k_hud0, "match display" },
    { 0xBA90B00D, 0x0F, 512, 256, k_hud1, "match display, red" },
    { 0xAAB6EA89, 0x0F, 512, 256, k_hud1, "match display, blue" },
    { 0x33F1AF17, 0x0F, 512, 256, k_hud1, "match display, plain" },
    { 0xE4FB84C4, 0x0F, 512, 512, k_menu, "menu pieces" },
    { 0x72771B5D, 0x0F, 128, 128, k_bar, "main menu bar" },
    { 0x3A41BF7B, 0x0F, 256, 256, k_title, "title" },
};
#define SHEETS ((int)(sizeof k_sheet / sizeof k_sheet[0]))

static uint32_t signature(const uint8_t *d, uint32_t bytes)     /* 256 of its words */
{
    const uint32_t *w = (const uint32_t *)d;
    uint32_t h = 2166136261u, n = bytes / 4, i;
    for (i = 0; i < 256; i++) h = (h ^ w[(uint64_t)i * n / 256]) * 16777619u;
    return h;
}

static void dxt_decode(const uint8_t *s, int fmt, int w, int h, uint8_t *out)       /* BGRA */
{
    int bx, by, i, k;
    for (by = 0; by < h; by += 4) for (bx = 0; bx < w; bx += 4, s += 16) {
        uint8_t al[16], pal[4][3];
        uint16_t c0 = (uint16_t)(s[8] | s[9] << 8), c1 = (uint16_t)(s[10] | s[11] << 8);
        uint32_t ix = (uint32_t)s[12] | (uint32_t)s[13] << 8 | (uint32_t)s[14] << 16 | (uint32_t)s[15] << 24;
        if (fmt == 0x0E) for (i = 0; i < 16; i++) al[i] = (uint8_t)((s[i / 2] >> (i & 1) * 4 & 15) * 17);
        else {
            uint8_t a[8];
            uint64_t b = 0;
            a[0] = s[0]; a[1] = s[1];
            for (i = 1; i < 7; i++) a[i + 1] = a[0] > a[1] ? (uint8_t)(((7 - i) * a[0] + i * a[1]) / 7) : i < 5 ? (uint8_t)(((5 - i) * a[0] + i * a[1]) / 5) : i == 5 ? 0 : 255;
            for (i = 0; i < 6; i++) b |= (uint64_t)s[2 + i] << i * 8;
            for (i = 0; i < 16; i++) al[i] = a[b >> i * 3 & 7];
        }
        for (k = 0; k < 3; k++) {
            int sh = k * 5 + (k == 2), m = k == 1 ? 63 : 31, p = k == 0 ? c0 & 31 : k == 1 ? c0 >> 5 & 63 : c0 >> 11, q = k == 0 ? c1 & 31 : k == 1 ? c1 >> 5 & 63 : c1 >> 11;
            (void)sh;
            p = p * 255 / m; q = q * 255 / m;
            pal[0][k] = (uint8_t)p; pal[1][k] = (uint8_t)q; pal[2][k] = (uint8_t)((2 * p + q) / 3); pal[3][k] = (uint8_t)((p + 2 * q) / 3);
        }
        for (i = 0; i < 16; i++) {
            uint8_t *o = out + 4 * ((by + i / 4) * w + bx + (i & 3));
            memcpy(o, pal[ix >> i * 2 & 3], 3);
            o[3] = al[i];
        }
    }
}

typedef struct { int set, code[24]; } look;      /* what to show: the set, and the key or input of each action */

static void draw_spot(cv *c, const spot *s, const look *l, float cx, float cy)
{
    float d = s->d * SC;
    if (l->set == RAW2_GLYPHS_KEYS) {
        if (s->act == DPAD_) keys4_pic(c, cx, cy, d * 1.06f, &l->code[UP_]);
        else if (s->act == LS_) keys4_pic(c, cx, cy, d * 1.06f, &l->code[LSU_]);
        else if (s->act == RS_) keys4_pic(c, cx, cy, d * 1.06f, &l->code[RSU_]);
        else if (l->code[s->act]) key_pic(c, cx, cy, d, l->code[s->act]);
        else key(c, cx, cy, d * 0.45f, d * 0.45f, d * 0.08f);
    } else if (s->act == DPAD_) dpad_pic(c, cx, cy, d, -1);
    else if (s->act == LS_) stick_pic(c, cx, cy, d, "L", 0);
    else if (s->act == RS_) stick_pic(c, cx, cy, d, "R", 0);
    else pad_pic(c, cx, cy, d, l->set, l->code[s->act]);
}

/* The sheet four times its size (bilinear, so it looks as it did) with our pictures on it. Caller frees. */
static uint8_t *sheet_make(const sheet *sh, const uint8_t *dxt, const look *l)
{
    int W = sh->w * SC, H = sh->h * SC, x, y, k;
    uint8_t *lo = (uint8_t *)malloc((size_t)sh->w * sh->h * 4), *hi = (uint8_t *)malloc((size_t)W * H * 4);
    const spot *s;
    if (!lo || !hi) { free(lo); free(hi); return NULL; }
    dxt_decode(dxt, sh->fmt, sh->w, sh->h, lo);
    for (s = sh->s; s->act >= 0 && sh->s == k_title; s++)       /* (these glow: what is beside them goes on behind) */
        for (y = (int)(s->cy - s->ch); y < s->cy + s->ch; y++) {
            int xa = (int)(s->cx - s->cw), xb = (int)(s->cx + s->cw) + 1;
            const uint8_t *a = lo + 4 * (y * sh->w + xa), *b = lo + 4 * (y * sh->w + xb);
            if (y < 0 || y >= sh->h) continue;
            for (x = xa + 1; x < xb; x++) for (k = 0; k < 4; k++)
                lo[4 * (y * sh->w + x) + k] = (uint8_t)((a[k] * (xb - x) + b[k] * (x - xa)) / (xb - xa));
        }
    for (s = sh->s; s->act >= 0 && sh->s != k_title; s++)       /* the old buttons go */
        for (y = (int)(s->cy - s->ch); y < s->cy + s->ch; y++) for (x = (int)(s->cx - s->cw); x < s->cx + s->cw; x++)
            if (x >= 0 && y >= 0 && x < sh->w && y < sh->h) {
                uint8_t *o = lo + 4 * (y * sh->w + x);
                o[0] = o[1] = o[2] = 0;
                if (sh->s != k_menu) o[3] = 0;  /* (those two are inside a black arrow) */
            }
    for (y = 0; y < H; y++) {
        int fy = (2 * y + 1 - SC), y0 = fy < 0 ? 0 : fy / (2 * SC), ty = fy < 0 ? 0 : fy % (2 * SC), y1 = y0 + 1 < sh->h ? y0 + 1 : y0;
        const uint8_t *r0 = lo + 4 * y0 * sh->w, *r1 = lo + 4 * y1 * sh->w;
        uint8_t *o = hi + 4 * (size_t)y * W;
        for (x = 0; x < W; x++, o += 4) {
            int fx = (2 * x + 1 - SC), x0 = fx < 0 ? 0 : fx / (2 * SC), tx = fx < 0 ? 0 : fx % (2 * SC), x1 = x0 + 1 < sh->w ? x0 + 1 : x0;
            for (k = 0; k < 4; k++)
                o[k] = (uint8_t)(((r0[x0 * 4 + k] * (2 * SC - tx) + r0[x1 * 4 + k] * tx) * (2 * SC - ty) + (r1[x0 * 4 + k] * (2 * SC - tx) + r1[x1 * 4 + k] * tx) * ty) / (4 * SC * SC));
        }
    }
    /* "TO PIN" and "SPECIAL" glow: a pink edge in the colours, where the sheet is transparent */
    for (s = sh->s; s->act >= 0 && sh->s == k_hud0; s++) {
        float h = s->d * SC * 0.5f, e = 3.2f * SC, r = l->set == RAW2_GLYPHS_KEYS ? h * 0.25f : h, cx = s->cx * SC, cy = s->cy * SC;
        for (y = (int)(cy - h - e); y < cy + h + e; y++) for (x = (int)(cx - h - e); x < cx + h + e; x++) {
            static const float pink[3] = { 219, 184, 255 };
            uint8_t *o = hi + 4 * ((size_t)y * W + x);
            float g = clampf((e - sd_box(x + 0.5f, y + 0.5f, cx, cy, h, h, r)) / (e * 0.6f), 0, 1);
            if (x < 0 || y < 0 || x >= W || y >= H || o[3] > 127) continue;
            for (k = 0; k < 3; k++) if (pink[k] * g > o[k]) o[k] = (uint8_t)(pink[k] * g);
        }
    }
    for (s = sh->s; s->act >= 0; s++) {
        int n = (int)(s->d * SC * 1.2f) + 4, ox = (int)(s->cx * SC) - n / 2, oy = (int)(s->cy * SC) - n / 2;
        cv c;
        c.w = c.h = n;
        c.p = (float *)calloc((size_t)n * n * 4, sizeof(float));
        if (!c.p) break;
        draw_spot(&c, s, l, s->cx * SC - ox, s->cy * SC - oy);
        for (y = 0; y < n; y++) for (x = 0; x < n; x++) {
            const float *f = c.p + 4 * (y * n + x);
            uint8_t *o;
            float a = f[3], da, oa;
            if (a <= 0 || ox + x < 0 || oy + y < 0 || ox + x >= W || oy + y >= H) continue;
            o = hi + 4 * ((size_t)(oy + y) * W + ox + x);
            da = o[3] / 255.0f; oa = a + da * (1 - a);
            for (k = 0; k < 3; k++) o[k] = (uint8_t)((f[2 - k] * a * 255.0f + o[k] * da * (1 - a)) / oa + 0.5f);
            o[3] = (uint8_t)(oa * 255.0f + 0.5f);
        }
        free(c.p);
    }
    free(lo);
    return hi;
}

#ifndef RAW2_GLYPH_TOOL
/* ── for the renderer ── */

#include "gpu.h"
#include "recomp_types.h"

uint32_t nv2a_native_resolve(uint32_t pa);

static struct { GpuTexture *tex; look l; uint32_t used; } s_tex[SHEETS][4];      /* the last four looks of each */
static uint8_t *s_dxt[SHEETS];                  /* the game's sheet, kept from when it was first seen */
static int s_cur[SHEETS];                       /* 1 + which of s_tex was shown last */
static volatile LONG s_job;                     /* 0 free, 1 asked, 2 made */
static int s_job_sheet;
static look s_job_look;
static uint8_t *s_job_out;
static HANDLE s_job_go;

static DWORD WINAPI maker(void *u)
{
    (void)u;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        WaitForSingleObject(s_job_go, INFINITE);
        if (s_job == 1) {
            s_job_out = sheet_make(&k_sheet[s_job_sheet], s_dxt[s_job_sheet], &s_job_look);
            InterlockedExchange(&s_job, 2);
        }
    }
}

static uint32_t s_tick;

static void take_job(void)                      /* game thread: a finished sheet becomes a texture */
{
    GpuTextureDesc td;
    GpuSubresource in;
    int i, b = 0, n = s_job_sheet;
    if (s_job != 2) return;
    for (i = 1; i < 4; i++)
        if (s_tex[n][i].used < s_tex[n][b].used) b = i;
    if (s_job_out) {
        if (s_tex[n][b].tex) gpu_texture_release(s_tex[n][b].tex);
        memset(&td, 0, sizeof td);
        td.width = (uint32_t)k_sheet[n].w * SC; td.height = (uint32_t)k_sheet[n].h * SC; td.mips = 1;
        td.format = GPU_FMT_BGRA8; td.flags = GPU_TEX_SAMPLED;
        in.data = s_job_out; in.pitch = td.width * 4;
        s_tex[n][b].tex = gpu_texture_create(&td, &in);
        s_tex[n][b].l = s_job_look;
        s_tex[n][b].used = ++s_tick;
        s_cur[n] = b + 1;
        free(s_job_out);
        s_job_out = NULL;
    }
    InterlockedExchange(&s_job, 0);
}

/* "Y TO PIN", "X A SPECIAL", "TAP ANY BUTTON" stand in each wrestler's own panel (drawn by 0x0015B3B0: esi goes over the
 * six panels at 0x3A9880, 0xA0 each; +2 is the player, 4 the computer). Everything else is for who pressed last. */
static int whose(int n)
{
    uint32_t from = MEM32(g_esp);
    if (k_sheet[n].s == k_hud0 && from > 0x0015B3B0 && from < 0x0015BB96 && g_esi < 0x3C0 && MEM8(0x3A9882 + g_esi) < RAW2_PORTS)
        return MEM8(0x3A9882 + g_esi);
    return -1;
}

GpuTexture *raw2_input_glyph_texture(uint32_t res)
{
    static int on = -1;
    uint32_t f = MEM32(res + 0xC), data;
    int fmt = f >> 8 & 0xFF, lw = f >> 20 & 15, lh = f >> 24 & 15, i, n;
    const uint8_t *d;
    look l;
    if (!((fmt == 0x0E && lw == 7 && lh == 7) || (fmt == 0x0F && ((lw == 7 && (lh == 7 || lh == 8)) || (lw == 8 && lh == 8) || (lw == 9 && (lh == 8 || lh == 9))))))
        return NULL;
    if (on < 0) on = !getenv("RAW2_INPUT_OLD_PICTURES");
    if (!on) return NULL;
    data = nv2a_native_resolve(MEM32(res + 4));
    if (!data) return NULL;
    d = (const uint8_t *)XBOX_PTR(data);
    {
        uint32_t sig = signature(d, 1u << (lw + lh));
        for (n = 0; n < SHEETS && k_sheet[n].sig != sig; n++) ;
    }
    if (n == SHEETS) {
        static uint32_t seen_[64]; static int ns, probe = -1;       /* RAW2_INPUT_PROBE: what else looks like one */
        for (i = 0; i < ns && seen_[i] != res; i++) ;
        if (probe < 0) probe = getenv("RAW2_INPUT_PROBE") != NULL;   /* (asked once: this is every draw of a match) */
        if (i == ns && ns < 64 && probe) {
            seen_[ns++] = res;
            IN_LOG("sheet? res %08X data %08X format %08X size %dx%d signature %08X first %08X %08X", res, data, f, 1 << lw, 1 << lh,
                   signature(d, 1u << (lw + lh)), MEM32(data), MEM32(data + 8192));
        }
        return NULL;
    }
    if (!s_dxt[n]) {
        size_t bytes = (size_t)k_sheet[n].w * k_sheet[n].h;
        if (!(s_dxt[n] = (uint8_t *)malloc(bytes))) return NULL;
        memcpy(s_dxt[n], d, bytes);
        IN_LOG("button pictures: the game draws its sheet \"%s\"", k_sheet[n].name);
    }
    take_job();
    memset(&l, 0, sizeof l);
    l.set = raw2_input__look(whose(n), l.code, 24);
    for (i = 0; i < 4; i++)
        if (s_tex[n][i].tex && !memcmp(&s_tex[n][i].l, &l, sizeof l)) {
            s_tex[n][i].used = ++s_tick;
            s_cur[n] = i + 1;
            return s_tex[n][i].tex;
        }
    if (!s_job) {
        if (!s_job_go) {
            s_job_go = CreateEventA(NULL, FALSE, FALSE, NULL);
            CloseHandle(CreateThread(NULL, 0, maker, NULL, 0, NULL));
        }
        s_job_sheet = n;
        s_job_look = l;
        InterlockedExchange(&s_job, 1);
        SetEvent(s_job_go);
    }
    return s_cur[n] ? s_tex[n][s_cur[n] - 1].tex : NULL;
}
#endif
