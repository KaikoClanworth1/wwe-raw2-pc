/* raw2_pics - see raw2_pics.h. The icon writer follows the Buffy port's (btvs_icon.inc). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "raw2_pics.h"

void pic_free(pic *p) { free(p->px); memset(p, 0, sizeof *p); }

static double cubic(double t)
{
    t = fabs(t);
    if (t < 1) return 1.5 * t * t * t - 2.5 * t * t + 1;
    if (t < 2) return -0.5 * t * t * t + 2.5 * t * t - 4 * t + 2;
    return 0;
}

/* one direction of n lines: 4 floats a pixel, colour multiplied by alpha */
static void pass(const float *s, int sn, int sstep, float *d, int dn, int dstep, int lines, int sline, int dline)
{
    double k = (double)sn / dn, wide = k > 1 ? k : 1;
    int x, l, i, c;
    for (x = 0; x < dn; x++) {
        double mid = (x + 0.5) * k - 0.5, sum = 0;
        int a = (int)ceil(mid - 2 * wide), b = (int)floor(mid + 2 * wide);
        for (i = a; i <= b; i++) sum += cubic((i - mid) / wide);
        for (l = 0; l < lines; l++) {
            float *o = d + (size_t)l * dline + (size_t)x * dstep;
            for (c = 0; c < 4; c++) o[c] = 0;
            for (i = a; i <= b; i++) {
                float w = (float)(cubic((i - mid) / wide) / sum);
                const float *p;
                if (i < 0 || i >= sn) continue;                 /* outside is transparent */
                p = s + (size_t)l * sline + (size_t)i * sstep;
                for (c = 0; c < 4; c++) o[c] += w * p[c];
            }
        }
    }
}

pic pic_resize(const pic *s, int w, int h)
{
    pic o = { NULL, w, h };
    float *a = malloc(sizeof(float) * 4 * s->w * s->h), *b = malloc(sizeof(float) * 4 * w * s->h), *d = malloc(sizeof(float) * 4 * w * h);
    int i, c;
    o.px = calloc((size_t)w * h, 4);
    if (a && b && d && o.px) {
        for (i = 0; i < s->w * s->h; i++) {
            float al = (float)(s->px[i] >> 24);
            for (c = 0; c < 3; c++) a[i * 4 + c] = ((s->px[i] >> (c * 8)) & 255) * al / 255;
            a[i * 4 + 3] = al;
        }
        pass(a, s->w, 4, b, w, 4, s->h, s->w * 4, w * 4);
        pass(b, s->h, w * 4, d, h, w * 4, w, 4, 4);
        for (i = 0; i < w * h; i++) {
            float al = d[i * 4 + 3];
            uint32_t v;
            if (al < 0.5f) continue;
            if (al > 255) al = 255;
            v = (uint32_t)(al + 0.5f) << 24;
            for (c = 0; c < 3; c++) {
                float q = d[i * 4 + c] * 255 / al;
                v |= (uint32_t)(q < 0 ? 0 : q > 255 ? 255 : q + 0.5f) << (c * 8);
            }
            o.px[i] = v;
        }
    }
    free(a); free(b); free(d);
    return o;
}

void pic_over(pic *dst, const pic *src, int x0, int y0)
{
    int x, y, c;
    for (y = 0; y < src->h; y++)
        for (x = 0; x < src->w; x++) {
            uint32_t s = src->px[y * src->w + x], *d, a = s >> 24, da, oa, o;
            if (!a || x + x0 < 0 || y + y0 < 0 || x + x0 >= dst->w || y + y0 >= dst->h) continue;
            d = &dst->px[(y + y0) * dst->w + x + x0];
            da = *d >> 24;
            oa = a * 255 + da * (255 - a);              /* x 255 */
            for (o = 0, c = 0; c < 24; c += 8)
                o |= (((s >> c & 255) * a * 255 + (*d >> c & 255) * da * (255 - a)) / oa) << c;
            *d = o | ((oa + 127) / 255) << 24;
        }
}

/* ---- the logo ---- */
static void dxt3(const uint8_t *b, uint32_t *px, int stride)
{
    uint32_t c0 = b[8] | b[9] << 8, c1 = b[10] | b[11] << 8, bits = b[12] | b[13] << 8 | b[14] << 16 | (uint32_t)b[15] << 24, p[4][3];
    int i, c;
    p[0][0] = (c0 >> 11) * 255 / 31; p[0][1] = (c0 >> 5 & 63) * 255 / 63; p[0][2] = (c0 & 31) * 255 / 31;
    p[1][0] = (c1 >> 11) * 255 / 31; p[1][1] = (c1 >> 5 & 63) * 255 / 63; p[1][2] = (c1 & 31) * 255 / 31;
    for (c = 0; c < 3; c++) { p[2][c] = (2 * p[0][c] + p[1][c]) / 3; p[3][c] = (p[0][c] + 2 * p[1][c]) / 3; }
    for (i = 0; i < 16; i++) {
        uint32_t a = (b[i / 2] >> (i % 2 * 4) & 15) * 17, *q = p[bits >> (i * 2) & 3];
        px[i / 4 * stride + i % 4] = a << 24 | q[0] << 16 | q[1] << 8 | q[2];
    }
}

int pic_logo(pic_read read, void *ctx, pic *out)
{
    /* .fpk: 32-byte head (+12 folders, +16 files, +20 bytes of data), then 32 bytes a folder and 28 a file,
     * mixed; each has its name in the first 20; a file then its offset and size, counted from the end of the list. */
    uint8_t h[32], *list, *dds;
    uint32_t nd, nf, len, i, off, size;
    pic full = { NULL, 512, 256 };
    int ok = 0, x, y;
    memset(out, 0, sizeof *out);
    if (!read(ctx, 0, h, 32)) return 0;
    memcpy(&nd, h + 12, 4);
    memcpy(&nf, h + 16, 4);
    if (nd > 10000 || nf > 100000) return 0;
    len = nd * 32 + nf * 28;
    list = malloc(len);
    if (list && read(ctx, 32, list, len))
        for (i = 0; i + 28 <= len && !ok; i += 4) {
            if (memcmp(list + i, "Title0.dds\0\0", 12)) continue;
            memcpy(&off, list + i + 20, 4);
            memcpy(&size, list + i + 24, 4);
            if (size != 128 + 512 * 256 || !(dds = malloc(size))) break;
            full.px = calloc(512 * 256, 4);
            if (full.px && read(ctx, 32 + len + off, dds, size) && !memcmp(dds, "DDS ", 4) && !memcmp(dds + 84, "DXT3", 4)) {
                for (y = 0; y < 64; y++)
                    for (x = 0; x < 128; x++) dxt3(dds + 128 + (y * 128 + x) * 16, full.px + y * 4 * 512 + x * 4, 512);
                ok = 1;
            }
            free(dds);
        }
    free(list);
    if (ok) {                                           /* without the empty margin: 503 x 203 */
        out->w = 503; out->h = 203;
        out->px = malloc(503 * 203 * 4);
        for (y = 0; y < 203; y++) memcpy(out->px + y * 503, full.px + (y + 5) * 512 + 7, 503 * 4);
    }
    free(full.px);
    return ok;
}

/* ---- the icon ---- */
const int k_icon_px[ICON_N] = { 16, 20, 24, 32, 40, 48, 64, 128, 256 };

static pic ball(int n)                                  /* our own drawing: a red ball lit from the upper left */
{
    pic p = { calloc((size_t)n * n, 4), n, n };
    int x, y, i;
    for (y = 0; y < n; y++)
        for (x = 0; x < n; x++) {
            int in = 0;
            double r = 0, g = 0;
            for (i = 0; i < 16; i++) {
                double X = (x + (i % 4 + 0.5) / 4) * 2 / n - 1, Y = (y + (i / 4 + 0.5) / 4) * 2 / n - 1, q = X * X + Y * Y, l;
                if (q >= 1) continue;
                l = -0.35 * X - 0.45 * Y + 0.82 * sqrt(1 - q);
                if (l < 0) l = 0;
                r += 60 + 185 * pow(l, 1.2); g += 8 + 18 * l;
                in++;
            }
            if (in) {
                uint32_t R = (uint32_t)(r / in), G = (uint32_t)(g / in);
                p.px[y * n + x] = (uint32_t)(in * 255 / 16) << 24 | (R > 255 ? 255 : R) << 16 | G << 8 | (G + 2);
            }
        }
    return p;
}

static uint32_t crc(const uint8_t *p, size_t n)
{
    static uint32_t tab[256];
    uint32_t c, i;
    int k;
    if (!tab[1])
        for (i = 0; i < 256; i++) {
            for (c = i, k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            tab[i] = c;
        }
    for (c = ~0u; n--; p++) c = tab[(c ^ *p) & 255] ^ (c >> 8);
    return ~c;
}
static void be(uint8_t *o, uint32_t v) { o[0] = (uint8_t)(v >> 24); o[1] = (uint8_t)(v >> 16); o[2] = (uint8_t)(v >> 8); o[3] = (uint8_t)v; }
static uint8_t *chunk(uint8_t *o, const char *type, const uint8_t *d, uint32_t n)
{
    be(o, n);
    memcpy(o + 4, type, 4);
    if (n) memcpy(o + 8, d, n);
    be(o + 8 + n, crc(o + 4, n + 4));
    return o + 12 + n;
}

uint8_t *pic_png(const pic *p, int alpha, uint32_t *size)
{
    int ch = alpha ? 4 : 3, row = 1 + p->w * ch, x, y;
    uint32_t raw_n = (uint32_t)row * p->h, z_n = 2 + raw_n + 5 * (raw_n / 65535 + 1) + 4, a = 1, b = 0, i, left;
    uint8_t *raw = calloc(1, raw_n), *z = malloc(z_n), *out = malloc(8 + 25 + 12 + z_n + 12), *o, *q, ih[13] = { 0 };
    const uint8_t *r;
    if (!raw || !z || !out) { free(raw); free(z); free(out); return NULL; }
    for (y = 0; y < p->h; y++)
        for (x = 0; x < p->w; x++) {
            uint32_t v = p->px[y * p->w + x];
            q = raw + y * row + 1 + x * ch;
            q[0] = (uint8_t)(v >> 16); q[1] = (uint8_t)(v >> 8); q[2] = (uint8_t)v;
            if (alpha) q[3] = (uint8_t)(v >> 24);
        }
    q = z;
    *q++ = 0x78; *q++ = 1;
    for (r = raw, left = raw_n; left;) {
        uint32_t t = left > 65535 ? 65535 : left;
        *q++ = left == t;
        *q++ = (uint8_t)t; *q++ = (uint8_t)(t >> 8); *q++ = (uint8_t)~t; *q++ = (uint8_t)(~t >> 8);
        memcpy(q, r, t);
        q += t; r += t; left -= t;
    }
    for (i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    be(q, b << 16 | a); q += 4;
    memcpy(out, "\x89PNG\r\n\x1a\n", 8);
    be(ih, (uint32_t)p->w); be(ih + 4, (uint32_t)p->h); ih[8] = 8; ih[9] = alpha ? 6 : 2;
    o = chunk(out + 8, "IHDR", ih, 13);
    o = chunk(o, "IDAT", z, (uint32_t)(q - z));
    o = chunk(o, "IEND", NULL, 0);
    *size = (uint32_t)(o - out);
    free(raw); free(z);
    return out;
}

int pic_save_png(const pic *p, const WCHAR *file)
{
    uint32_t n = 0;
    uint8_t *d = pic_png(p, 0, &n);
    FILE *f = NULL;
    int ok = d && !_wfopen_s(&f, file, L"wb") && f && fwrite(d, 1, n, f) == n;
    if (f) fclose(f);
    free(d);
    return ok;
}

static uint8_t *dib(const pic *p, uint32_t *size)       /* a bitmap as icons hold it: bottom row first, and a mask */
{
    int n = p->w, y, x, mrow = (n + 31) / 32 * 4;
    uint32_t total = 40 + n * n * 4 + mrow * n;
    uint8_t *o = calloc(1, total);
    BITMAPINFOHEADER b = { 40, n, n * 2, 1, 32 };
    if (!o) return NULL;
    b.biSizeImage = total - 40;
    memcpy(o, &b, 40);
    for (y = 0; y < n; y++) {
        memcpy(o + 40 + y * n * 4, p->px + (n - 1 - y) * n, n * 4);
        for (x = 0; x < n; x++)
            if (!(p->px[(n - 1 - y) * n + x] >> 24)) o[40 + n * n * 4 + y * mrow + x / 8] |= 0x80 >> (x & 7);
    }
    *size = total;
    return o;
}

void icon_free(icon_set *s)
{
    int i;
    for (i = 0; i < ICON_N; i++) free(s->data[i]);
    memset(s, 0, sizeof *s);
}

int icon_make(const pic *logo, icon_set *s)
{
    pic w = { NULL, 122, 100 };                         /* the W over the plate (in the 503 x 203 logo) */
    int i, y, ok = 1;
    memset(s, 0, sizeof *s);
    if (!logo->px || logo->w != 503 || !(w.px = malloc(122 * 100 * 4))) return 0;
    for (y = 0; y < 100; y++) memcpy(w.px + y * 122, logo->px + y * 503 + 202, 122 * 4);
    for (i = 0; ok && i < ICON_N; i++) {
        int n = k_icon_px[i], tiny = n < 40, lw = tiny ? (int)(n * 0.86 + 0.5) : n, lh;
        const pic *src = tiny ? &w : logo;
        pic b = ball(n), l;
        lh = (src->h * lw + src->w / 2) / src->w;
        l = pic_resize(src, lw, lh);
        if (b.px && l.px) pic_over(&b, &l, (n - lw) / 2, tiny ? (n - lh) / 2 : (int)(n * 0.47) - lh / 2);
        s->data[i] = n == 256 ? pic_png(&b, 1, &s->size[i]) : dib(&b, &s->size[i]);
        ok = b.px && l.px && s->data[i];
        pic_free(&b); pic_free(&l);
    }
    free(w.px);
    if (!ok) icon_free(s);
    return ok;
}

HICON icon_handle(const icon_set *s, int px)
{
    int i = 0;
    while (i < ICON_N - 2 && k_icon_px[i] < px) i++;
    return s->data[i] ? CreateIconFromResourceEx(s->data[i], s->size[i], TRUE, 0x30000, px, px, 0) : NULL;
}

typedef struct { WORD id[64], lang[64]; int n; WORD glang; int have; } old_icons;
static BOOL CALLBACK old_lang(HMODULE m, LPCWSTR type, LPCWSTR name, WORD lang, LONG_PTR p)
{
    old_icons *o = (old_icons *)p;
    if (type == RT_GROUP_ICON) { o->glang = lang; o->have = 1; }
    else if (IS_INTRESOURCE(name) && o->n < 64) { o->id[o->n] = (WORD)(ULONG_PTR)name; o->lang[o->n++] = lang; }
    return TRUE;
}
static BOOL CALLBACK old_name(HMODULE m, LPCWSTR type, LPWSTR name, LONG_PTR p) { EnumResourceLanguagesW(m, type, name, old_lang, p); return TRUE; }

int icon_into_exe(const WCHAR *exe, const icon_set *s)
{
    old_icons o;
    uint8_t g[6 + 14 * ICON_N] = { 0, 0, 1, 0, ICON_N, 0 };
    HMODULE m = LoadLibraryExW(exe, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    HANDLE h;
    int i, ok = 1;
    memset(&o, 0, sizeof o);
    if (!m) return 0;
    EnumResourceNamesW(m, RT_ICON, old_name, (LONG_PTR)&o);
    EnumResourceLanguagesW(m, RT_GROUP_ICON, MAKEINTRESOURCEW(1), old_lang, (LONG_PTR)&o);
    FreeLibrary(m);
    if (!o.have) o.glang = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    h = BeginUpdateResourceW(exe, FALSE);
    if (!h) return 0;
    for (i = 0; ok && i < o.n; i++) ok = UpdateResourceW(h, RT_ICON, MAKEINTRESOURCEW(o.id[i]), o.lang[i], NULL, 0);
    for (i = 0; ok && i < ICON_N; i++) {
        uint8_t *e = g + 6 + 14 * i;
        uint16_t one = 1, bpp = 32, id = (uint16_t)(i + 1);
        e[0] = e[1] = (uint8_t)k_icon_px[i];            /* (256 is written as 0) */
        memcpy(e + 4, &one, 2); memcpy(e + 6, &bpp, 2); memcpy(e + 8, &s->size[i], 4); memcpy(e + 12, &id, 2);
        ok = UpdateResourceW(h, RT_ICON, MAKEINTRESOURCEW(id), o.glang, s->data[i], s->size[i]);
    }
    if (ok) ok = UpdateResourceW(h, RT_GROUP_ICON, MAKEINTRESOURCEW(1), o.glang, g, sizeof g);
    return EndUpdateResourceW(h, !ok) && ok;
}
