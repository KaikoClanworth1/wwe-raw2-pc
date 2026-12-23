/**
 * EXIT as one more metal plate of the main menu (docs/menu.md).
 *
 * The game draws eight plates around the one selected, each a picture of its own (Menu\Plate0000..0011, 256x256,
 * colours as in DXT3 and DXT5: a 512x128 plate cut in two, the halves one above the other), chosen through a table of twelve made inside
 * the drawing function sub_00174AD0. Here its texture calls are counted and the right picture of thirteen is given.
 *
 * The thirteenth picture is made on the player's PC from the twelve: the metal where no plate has a letter on it,
 * then E, X, I and T as they stand on THEATER, EXHIBITION and OPTIONS. Only their places are written down here.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "recomp_types.h"
#include "raw2.h"
#include "raw2_menu_priv.h"

#define PLATE_SLOTS 0x46FE9Cu           /* the twelve texture objects (pointers) */
#define SELECTED    0x46FE54u           /* byte: the entry in the middle */
#define OBJECT_SIZE 0x34                /* +4 state, bit 31 loaded; +1C the Direct3D texture */

void D3DDevice_CreateTexture2_001A4BB0(void);
void malloc_0018EB2E(void);

#define W 512
#define H 128

typedef struct { unsigned char r, g, b, a; } rgb;       /* a: the relief, which the light plays on */

static int      s_call = -1;            /* plates set so far in this drawing; -1 outside it */
static uint32_t s_exit;                 /* our texture object */
static int      s_tried;

/* ── DXT3 ────────────────────────────────────────────────────────────────── */

static void palette(const unsigned char *b, int p[4][3])
{
    int i, k, c[2] = { b[0] | b[1] << 8, b[2] | b[3] << 8 };
    for (i = 0; i < 2; i++) {
        int r = c[i] >> 11, g = (c[i] >> 5) & 63, bl = c[i] & 31;
        p[i][0] = r << 3 | r >> 2; p[i][1] = g << 2 | g >> 4; p[i][2] = bl << 3 | bl >> 2;
    }
    for (k = 0; k < 3; k++) { p[2][k] = (2 * p[0][k] + p[1][k]) / 3; p[3][k] = (p[0][k] + 2 * p[1][k]) / 3; }
}

/* The picture as the plate it is: the upper half of the square is its left, the lower its right. */
static void alphas(const unsigned char *b, int dxt5, int a[16])
{
    int i, k, v[8];
    unsigned long long bits = 0;
    if (!dxt5) { for (i = 0; i < 16; i++) a[i] = ((b[i / 2] >> (4 * (i & 1))) & 15) * 17; return; }
    v[0] = b[0]; v[1] = b[1];
    for (k = 2; k < 8; k++)
        v[k] = v[0] > v[1] ? ((8 - k) * v[0] + (k - 1) * v[1]) / 7 : k < 6 ? ((6 - k) * v[0] + (k - 1) * v[1]) / 5 : k == 6 ? 0 : 255;
    for (i = 0; i < 6; i++) bits |= (unsigned long long)b[2 + i] << (8 * i);
    for (i = 0; i < 16; i++) a[i] = v[(bits >> (3 * i)) & 7];
}

static void encode_alpha(const double *px, int stride, unsigned char *b, int dxt5)
{
    int i, k, lo = 255, hi = 0, a[16], v[8];
    unsigned long long bits = 0;
    for (i = 0; i < 16; i++) { a[i] = (int)(px[i * stride] + 0.5); if (a[i] < lo) lo = a[i]; if (a[i] > hi) hi = a[i]; }
    if (!dxt5) {
        memset(b, 0, 8);
        for (i = 0; i < 16; i++) b[i / 2] |= (unsigned char)(((a[i] + 8) / 17) << (4 * (i & 1)));
        return;
    }
    if (hi == lo) { if (hi < 255) hi++; else lo--; }
    v[0] = hi; v[1] = lo;
    for (k = 2; k < 8; k++) v[k] = ((8 - k) * hi + (k - 1) * lo) / 7;
    for (i = 0; i < 16; i++) {
        int best = 0;
        for (k = 1; k < 8; k++) if (abs(v[k] - a[i]) < abs(v[best] - a[i])) best = k;
        bits |= (unsigned long long)best << (3 * i);
    }
    b[0] = (unsigned char)hi; b[1] = (unsigned char)lo;
    for (i = 0; i < 6; i++) b[2 + i] = (unsigned char)(bits >> (8 * i));
}

static void decode(const unsigned char *dxt, int dxt5, rgb *out)
{
    int bx, by, x, y, p[4][3], a[16];
    for (by = 0; by < 64; by++)
        for (bx = 0; bx < 64; bx++) {
            const unsigned char *b = dxt + (by * 64 + bx) * 16 + 8;
            palette(b, p);
            alphas(b - 8, dxt5, a);
            for (y = 0; y < 4; y++)
                for (x = 0; x < 4; x++) {
                    int k = (b[4 + y] >> (2 * x)) & 3, yy = by * 4 + y;
                    rgb *o = &out[(yy & 127) * W + (yy >> 7) * 256 + bx * 4 + x];
                    o->r = (unsigned char)p[k][0]; o->g = (unsigned char)p[k][1]; o->b = (unsigned char)p[k][2]; o->a = (unsigned char)a[y * 4 + x];
                }
        }
}

static int pack(const double *c)
{
    int i[3], k;
    static const int top[3] = { 31, 63, 31 };
    for (k = 0; k < 3; k++) { i[k] = (int)(c[k] * top[k] / 255.0 + 0.5); i[k] = i[k] < 0 ? 0 : i[k] > top[k] ? top[k] : i[k]; }
    return i[0] << 11 | i[1] << 5 | i[2];
}

/* The colours of one square of 4x4: the two ends of the line through them (its direction by power iteration). */
static void encode_block(const double px[16][4], unsigned char *b)
{
    double m[3] = { 0, 0, 0 }, cov[3][3] = { {0} }, d[3] = { 1, 1, 1 }, lo = 1e9, hi = -1e9, a[3], z[3];
    int i, j, k, c0, c1, p[4][3];
    unsigned bits;
    for (i = 0; i < 16; i++) for (k = 0; k < 3; k++) m[k] += px[i][k] / 16;
    for (i = 0; i < 16; i++) for (j = 0; j < 3; j++) for (k = 0; k < 3; k++) cov[j][k] += (px[i][j] - m[j]) * (px[i][k] - m[k]);
    for (i = 0; i < 8; i++) {
        double n[3], len;
        for (j = 0; j < 3; j++) n[j] = cov[j][0] * d[0] + cov[j][1] * d[1] + cov[j][2] * d[2];
        len = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len < 1e-6) break;
        for (j = 0; j < 3; j++) d[j] = n[j] / len;
    }
    for (i = 0; i < 16; i++) {
        double t = 0;
        for (k = 0; k < 3; k++) t += (px[i][k] - m[k]) * d[k];
        if (t < lo) lo = t;
        if (t > hi) hi = t;
    }
    for (k = 0; k < 3; k++) { a[k] = m[k] + hi * d[k]; z[k] = m[k] + lo * d[k]; }
    c0 = pack(a); c1 = pack(z);
    if (c0 < c1) { i = c0; c0 = c1; c1 = i; }               /* (four colours whatever their order in DXT3: kept in order all the same) */
    b[0] = (unsigned char)c0; b[1] = (unsigned char)(c0 >> 8); b[2] = (unsigned char)c1; b[3] = (unsigned char)(c1 >> 8);
    palette(b, p);
    for (j = 0; j < 4; j++) {
        bits = 0;
        for (i = 0; i < 4; i++) {
            double best = 1e18; int bi = 0;
            for (k = 0; k < 4; k++) {
                const double *q = px[j * 4 + i];
                double e = (q[0] - p[k][0]) * (q[0] - p[k][0]) + (q[1] - p[k][1]) * (q[1] - p[k][1]) + (q[2] - p[k][2]) * (q[2] - p[k][2]);
                if (e < best) { best = e; bi = k; }
            }
            bits |= (unsigned)bi << (2 * i);
        }
        b[4 + j] = (unsigned char)bits;
    }
}

/* ── the plate ───────────────────────────────────────────────────────────── */

/* x measured along the slant of the letters, which lean half a pixel a row */
static double slant(int x, int y) { return x + 0.5 * (y - 64); }
static int in_panel(int x, int y) { double u = slant(x, y); return y >= 37 && y < 92 && u >= 57 && u < 457; }

static int metal(const rgb *p)          /* grey, neither edge light nor shadow */
{
    int l = (p->r + p->g + p->b) / 3;
    return abs(p->r - p->b) < 30 && abs(p->r - p->g) < 20 && l > 72 && l < 145;
}

static int compose(rgb *pl[12], double (*out)[4])
{
    enum { THEATER = 8, EXHIBITION = 1, OPTIONS = 10 };
    static const struct { int plate; double from, to, wide; } letter[4] = {
        { THEATER, 338, 388, 1.22 }, { EXHIBITION, 106, 153, 1.36 }, { OPTIONS, 240, 265, 1.22 }, { THEATER, 66, 121, 1.22 },
    };
    const double gap = 16;
    unsigned char *known = calloc(W * H, 1), *good = malloc(12 * W * H);
    double (*base)[4] = malloc(sizeof(double[4]) * W * H), at, total = 0;
    int x, y, i, k, dx, dy, r;
    if (!known || !good || !base) { free(known); free(good); free(base); return 0; }
    for (i = 0; i < 12; i++) {                              /* metal with metal around it */
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                int ok = y > 0 && y < H - 1 && x > 1 && x < W - 2;
                for (dy = -1; ok && dy <= 1; dy++) for (dx = -2; ok && dx <= 2; dx++) ok = metal(&pl[i][(y + dy) * W + x + dx]);
                good[i * W * H + y * W + x] = (unsigned char)ok;
            }
    }
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const rgb *o = &pl[OPTIONS][y * W + x];
            double s[4] = { 0, 0, 0, 0 };
            int n = 0;
            base[y * W + x][0] = o->r; base[y * W + x][1] = o->g; base[y * W + x][2] = o->b; base[y * W + x][3] = o->a;
            if (!in_panel(x, y)) continue;
            for (i = 0; i < 12; i++)
                if (good[i * W * H + y * W + x]) { const rgb *p = &pl[i][y * W + x]; s[0] += p->r; s[1] += p->g; s[2] += p->b; s[3] += p->a; n++; }
            if (n) { known[y * W + x] = 1; for (k = 0; k < 4; k++) base[y * W + x][k] = s[k] / n; }
        }
    for (y = 37; y < 92; y++)                               /* where every plate has a letter: what is known around it */
        for (x = 0; x < W; x++) {
            if (!in_panel(x, y) || known[y * W + x]) continue;
            for (r = 3; r <= 24; r *= 2) {
                double s[4] = { 0, 0, 0, 0 };
                int n = 0, yy, xx;
                for (yy = y - r; yy <= y + r; yy++)
                    for (xx = x - 2 * r; xx <= x + 2 * r; xx++)
                        if (yy >= 0 && yy < H && xx >= 0 && xx < W && known[yy * W + xx]) { for (k = 0; k < 4; k++) s[k] += base[yy * W + xx][k]; n++; }
                if (n >= 8) { for (k = 0; k < 4; k++) base[y * W + x][k] = s[k] / n; break; }
            }
        }
    memcpy(out, base, sizeof(double[4]) * W * H);
    for (i = 0; i < 4; i++) total += (letter[i].to - letter[i].from) * letter[i].wide;
    at = 256 - (total + 3 * gap) / 2;
    for (i = 0; i < 4; i++) {
        double wide = (letter[i].to - letter[i].from) * letter[i].wide;
        for (y = 36; y < 92; y++)
            for (x = 0; x < W; x++) {
                double u = slant(x, y) - at, sx, f, d = 0, a, p[4];
                const rgb *q;
                int xi;
                if (u < 0 || u >= wide) continue;
                sx = letter[i].from + u / letter[i].wide - 0.5 * (y - 64);
                xi = (int)floor(sx);
                f = sx - xi;
                if (xi < 0 || xi >= W - 1) continue;
                q = &pl[letter[i].plate][y * W + xi];
                p[0] = q[0].r * (1 - f) + q[1].r * f; p[1] = q[0].g * (1 - f) + q[1].g * f; p[2] = q[0].b * (1 - f) + q[1].b * f; p[3] = q[0].a * (1 - f) + q[1].a * f;
                for (k = 0; k < 3; k++) if (fabs(p[k] - base[y * W + xi][k]) > d) d = fabs(p[k] - base[y * W + xi][k]);
                a = (d - 18) / 14;                          /* what differs from the metal under it is the letter */
                a = a < 0 ? 0 : a > 1 ? 1 : a;
                for (k = 0; k < 4; k++) out[y * W + x][k] = out[y * W + x][k] * (1 - a) + p[k] * a;
            }
        at += wide + gap;
    }
    free(known); free(good); free(base);
    return 1;
}

static void make_exit(void)
{
    uint32_t obj[12], tex, data, word, t;
    rgb *pl[12] = { 0 };
    double (*pic)[4] = NULL;
    int i, bx, by, ok = 1, dxt5;
    for (i = 0; i < 12; i++) {                              /* all loaded? (they come in the background) */
        obj[i] = MEM32(PLATE_SLOTS + 4u * (uint32_t)i);
        if (!obj[i] || !(MEM32(obj[i] + 4) & 0x80000000u) || !MEM32(obj[i] + 0x1C)) return;
    }
    s_tried = 1;
    word = MEM32(MEM32(obj[10] + 0x1C) + 0xC);
    dxt5 = ((word >> 8) & 0xFF) == 0x0F;
    for (i = 0; i < 12; i++) {
        uint32_t f = MEM32(MEM32(obj[i] + 0x1C) + 0xC);
        if ((((f >> 8) & 0xFF) != 0x0E && ((f >> 8) & 0xFF) != 0x0F) || ((f >> 20) & 15) != 8 || ((f >> 24) & 15) != 8) {
            raw2_log("menu", "plate %d of the main menu is not as expected (format %08X): EXIT shows the last one's picture", i, f);
            return;
        }
    }
    for (i = 0; i < 12 && ok; i++) {
        pl[i] = malloc(sizeof(rgb) * W * H);
        if (!pl[i]) { ok = 0; break; }
        decode((const unsigned char *)XBOX_PTR(0x80000000u | MEM32(MEM32(obj[i] + 0x1C) + 4)),
               ((MEM32(MEM32(obj[i] + 0x1C) + 0xC) >> 8) & 0xFF) == 0x0F, pl[i]);
    }
    pic = malloc(sizeof(double[4]) * W * H);
    if (ok && pic && compose(pl, pic) &&
        (tex = menu_call(D3DDevice_CreateTexture2_001A4BB0, 0, 7, 256u, 256u, 1u, 1u, 0u, (word >> 8) & 0xFF, 3u)) != 0 &&
        (t = menu_call(malloc_0018EB2E, 0, 1, (uint32_t)OBJECT_SIZE)) != 0) {
        unsigned char *to;
        data = 0x80000000u | MEM32(tex + 4);
        to = (unsigned char *)XBOX_PTR(data);
        for (by = 0; by < 64; by++)
            for (bx = 0; bx < 64; bx++) {
                double px[16][4];
                int x, y;
                for (y = 0; y < 4; y++)
                    for (x = 0; x < 4; x++) {
                        int yy = by * 4 + y;
                        memcpy(px[y * 4 + x], pic[(yy & 127) * W + (yy >> 7) * 256 + bx * 4 + x], sizeof px[0]);
                    }
                encode_alpha(&px[0][3], 4, to + (by * 64 + bx) * 16, dxt5);
                encode_block(px, to + (by * 64 + bx) * 16 + 8);
            }
        memcpy((void *)XBOX_PTR(t), (void *)XBOX_PTR(obj[10]), OBJECT_SIZE);
        MEM32(t + 0x1C) = tex;
        MEM32(t + 0x24) = 0;
        s_exit = t;
        raw2_log("menu", "the EXIT plate is made (texture %08X, data %08X, like %08X)", tex, data, word);
    } else
        raw2_log("menu", "the EXIT plate could not be made");
    for (i = 0; i < 12; i++) free(pl[i]);
    free(pic);
}

/* ── while the menu is drawn ─────────────────────────────────────────────── */

void menu_plates_begin(void)
{
    if (menu_off()) return;
    if (!s_tried) make_exit();
    s_call = 0;
}
void menu_plates_end(void) { s_call = -1; }

uint32_t menu_plate_texture(uint32_t texture, uint32_t stage)
{
    static const int around[8] = { 0, 1, 2, 3, 4, -3, -2, -1 };         /* the order the function draws them in */
    int i, n;
    if (s_call < 0 || s_call >= 8 || stage != 0 || !texture) return texture;
    for (i = 0; i < 12 && MEM32(PLATE_SLOTS + 4u * (uint32_t)i) != texture; i++) ;
    if (i == 12) return texture;
    n = (MEM8(SELECTED) + around[s_call++] + MAIN_ENTRIES) % MAIN_ENTRIES;
    if (n < 12) return MEM32(PLATE_SLOTS + 4u * (uint32_t)n);
    return s_exit ? s_exit : texture;
}
