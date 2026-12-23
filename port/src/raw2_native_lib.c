/**
 * Functions of the Direct3D library the game leans on most, done by the PC
 * instead of by translated code: matrices and vectors (the same arguments, the
 * same results to the last bits of a float; D3DXMatrixMultiply is in
 * raw2_boot.c), and state calls that mostly wrote a pushbuffer nobody reads.
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "recomp_types.h"
#include "raw2_native.h"

#define ARG(n) MEM32(g_esp + 4 + (n) * 4)
#define FP(va) ((float *)XBOX_PTR(va))

/* D3DXMATRIX *D3DXMatrixInverse(pOut, float *pDeterminant, pM): NULL when there is none */
void D3DXMatrixInverse_001B31BD(void)
{
    uint32_t out = ARG(0), det = ARG(1);
    double m[16], s[6], c[6], d;
    const float *f = FP(ARG(2));
    float r[16];
    int i;
    for (i = 0; i < 16; i++) m[i] = f[i];
    s[0] = m[0] * m[5] - m[4] * m[1];    s[1] = m[0] * m[6] - m[4] * m[2];    s[2] = m[0] * m[7] - m[4] * m[3];
    s[3] = m[1] * m[6] - m[5] * m[2];    s[4] = m[1] * m[7] - m[5] * m[3];    s[5] = m[2] * m[7] - m[6] * m[3];
    c[5] = m[10] * m[15] - m[14] * m[11]; c[4] = m[9] * m[15] - m[13] * m[11]; c[3] = m[9] * m[14] - m[13] * m[10];
    c[2] = m[8] * m[15] - m[12] * m[11]; c[1] = m[8] * m[14] - m[12] * m[10]; c[0] = m[8] * m[13] - m[12] * m[9];
    d = s[0] * c[5] - s[1] * c[4] + s[2] * c[3] + s[3] * c[2] - s[4] * c[1] + s[5] * c[0];
    if (det) MEMF(det) = (float)d;
    g_esp += 16;
    d = 1.0 / d;
    if (!isfinite(d) || !isfinite((float)d)) {
        g_eax = 0;
        return;
    }
    r[0]  = (float)(( m[5] * c[5] - m[6] * c[4] + m[7] * c[3]) * d);
    r[1]  = (float)((-m[1] * c[5] + m[2] * c[4] - m[3] * c[3]) * d);
    r[2]  = (float)(( m[13] * s[5] - m[14] * s[4] + m[15] * s[3]) * d);
    r[3]  = (float)((-m[9] * s[5] + m[10] * s[4] - m[11] * s[3]) * d);
    r[4]  = (float)((-m[4] * c[5] + m[6] * c[2] - m[7] * c[1]) * d);
    r[5]  = (float)(( m[0] * c[5] - m[2] * c[2] + m[3] * c[1]) * d);
    r[6]  = (float)((-m[12] * s[5] + m[14] * s[2] - m[15] * s[1]) * d);
    r[7]  = (float)(( m[8] * s[5] - m[10] * s[2] + m[11] * s[1]) * d);
    r[8]  = (float)(( m[4] * c[4] - m[5] * c[2] + m[7] * c[0]) * d);
    r[9]  = (float)((-m[0] * c[4] + m[1] * c[2] - m[3] * c[0]) * d);
    r[10] = (float)(( m[12] * s[4] - m[13] * s[2] + m[15] * s[0]) * d);
    r[11] = (float)((-m[8] * s[4] + m[9] * s[2] - m[11] * s[0]) * d);
    r[12] = (float)((-m[4] * c[3] + m[5] * c[1] - m[6] * c[0]) * d);
    r[13] = (float)(( m[0] * c[3] - m[1] * c[1] + m[2] * c[0]) * d);
    r[14] = (float)((-m[12] * s[3] + m[13] * s[1] - m[14] * s[0]) * d);
    r[15] = (float)(( m[8] * s[3] - m[9] * s[1] + m[10] * s[0]) * d);
    memcpy(FP(out), r, sizeof r);
    g_eax = out;
}

static void transform(double o[4], const float *v, const float *m)
{
    int j;
    for (j = 0; j < 4; j++)
        o[j] = (double)v[0] * m[j] + (double)v[1] * m[4 + j] + (double)v[2] * m[8 + j] + m[12 + j];
}

/* D3DXVECTOR4 *D3DXVec3Transform(pOut, pV, pM) */
void D3DXVec3Transform_001B2FCD(void)
{
    uint32_t out = ARG(0);
    float *f = FP(out);
    double o[4];
    transform(o, FP(ARG(1)), FP(ARG(2)));
    f[0] = (float)o[0]; f[1] = (float)o[1]; f[2] = (float)o[2]; f[3] = (float)o[3];
    g_eax = out;
    g_esp += 16;
}

/* D3DXVECTOR3 *D3DXVec3TransformCoord(pOut, pV, pM): divided by w unless that is 1 */
void D3DXVec3TransformCoord_001B3BB7(void)
{
    uint32_t out = ARG(0);
    float *f = FP(out), w;
    double o[4];
    transform(o, FP(ARG(1)), FP(ARG(2)));
    f[0] = (float)o[0]; f[1] = (float)o[1]; f[2] = (float)o[2];
    w = (float)o[3];
    if (fabsf(w - 1.0f) > 1.192092896e-07f) {
        double k = 1.0 / w;
        f[0] = (float)(f[0] * k); f[1] = (float)(f[1] * k); f[2] = (float)(f[2] * k);
    }
    g_eax = out;
    g_esp += 16;
}

/* D3DXMATRIX *D3DXMatrixTranspose(pOut, pM) */
void D3DXMatrixTranspose_001B3150(void)
{
    uint32_t out = ARG(0);
    float t[16], *o = FP(out);
    int i, j;
    memcpy(t, FP(ARG(1)), sizeof t);
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            o[i * 4 + j] = t[j * 4 + i];
    g_eax = out;
    g_esp += 12;
}

/* void D3DDevice_GetViewportOffsetAndScale(D3DXVECTOR4 *pOffset, D3DXVECTOR4 *pScale) */
void D3DDevice_GetViewportOffsetAndScale_001A05A0(void)
{
    uint32_t dev = MEM32(D3D_PDEVICE);
    float *off = FP(ARG(0)), *sc = FP(ARG(1));
    float x = (float)((double)MEM32(dev + DEV_VIEWPORT) * MEMF(dev + 0x518) + MEMF(dev + 0xAA8));
    float y = (float)((double)MEM32(dev + DEV_VIEWPORT + 4) * MEMF(dev + 0x51C) + MEMF(dev + 0xAAC));
    float z0 = MEMF(dev + DEV_VIEWPORT + 16), z1 = MEMF(dev + DEV_VIEWPORT + 20), zs = MEMF(dev + 0x50C);
    if ((MEM32(dev + DEV_FLAGS) & 0x8000u) && MEM32(0x001B0BC0u)) {
        x -= 0.5f;
        y -= 0.5f;
    }
    sc[0] = (float)((double)MEM32(dev + DEV_VIEWPORT + 8) * MEMF(dev + 0x518) * 0.5);
    sc[1] = (float)((double)MEM32(dev + DEV_VIEWPORT + 12) * MEMF(dev + 0x51C) * -0.5);
    sc[2] = (z1 - z0) * zs;
    sc[3] = 0.0f;
    off[0] = sc[0] + x;
    off[1] = y - sc[1];
    off[2] = z0 * zs;
    off[3] = 0.0f;
    g_esp += 12;
}

/* D3DXMATRIX *D3DXMatrixRotationX / Y / Z(pOut, float angle), D3DXMatrixTranslation(pOut, x, y, z) */
static void rotation(int a, int b)
{
    static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    uint32_t out = ARG(0);
    float *o = FP(out);
    double t = MEMF(g_esp + 8);
    float s = (float)sin(t), c = (float)cos(t);
    memcpy(o, ident, sizeof ident);
    o[a * 5] = o[b * 5] = c;
    o[a * 4 + b] = s;
    o[b * 4 + a] = -s;
    g_eax = out;
    g_esp += 12;
}
void D3DXMatrixRotationX_001B3602(void) { rotation(1, 2); }
void D3DXMatrixRotationY_001B367C(void) { rotation(2, 0); }
void D3DXMatrixRotationZ_001B36F7(void) { rotation(0, 1); }

void D3DXMatrixTranslation_001B35A6(void)
{
    static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    uint32_t out = ARG(0);
    float x = MEMF(g_esp + 8), y = MEMF(g_esp + 12), z = MEMF(g_esp + 16), *o = FP(out);
    memcpy(o, ident, sizeof ident);
    o[12] = x; o[13] = y; o[14] = z;
    g_eax = out;
    g_esp += 20;
}

/* void SetPixelShader(DWORD Handle): the library's own also writes the whole shader into the pushbuffer. */
void D3DDevice_SetPixelShader_001A3620_orig(void);
void D3DDevice_SetPixelShader_001A3620(void)
{
    uint32_t h = MEM32(g_esp + 4), dev = MEM32(D3D_PDEVICE), def, fin;
    if (!h || !dev || raw2_native_d3d_draws()) {
        D3DDevice_SetPixelShader_001A3620_orig();
        return;
    }
    def = MEM32(h + 8);                          /* its D3DPIXELSHADERDEF */
    fin = MEM32(def + 0x20) | MEM32(def + 0x24);
    MEM32(dev + DEV_PSHADER) = h;
    if (!fin && MEM32(dev + 0x370))
        MEM32(D3D_DIRTY_FLAGS) |= 0x2000;
    MEM32(dev + 0x370) = fin;
    MEM32(dev + 0x374) = MEM32(def + 0xEC) & 0x100;
    MEM32(dev + 0x378) = MEM32(def + 0xD8);
    MEM32(D3D_DIRTY_FLAGS) |= 0x4000;
    if (!(MEM32(dev + DEV_FLAGS) & 0x10)) {
        memcpy((void *)XBOX_PTR(D3D_RENDER_STATE), (const void *)XBOX_PTR(def), 0x39 * 4);
        MEM32(0x001B0B80u) = MEM32(def + 0xD8);
    }
    g_esp += 8;
}

/* A resource the device lets go of: one reference less (they count in steps of 0x80000). 0, and nothing done, when it
 * was the last one: then the library's own function has to destroy it. */
static int let_go(uint32_t res)
{
    uint32_t c = res ? MEM32(res) - 0x80000u : 0;
    if (!res)
        return 1;
    if (!(c & 0x78FFFFu))
        return 0;
    MEM32(res) = c;
    return 1;
}

/* HRESULT SetTexture(DWORD Stage, D3DBaseTexture *) */
void D3DDevice_SetTexture_001A4260_orig(void);
void D3DDevice_SetTexture_001A4260(void)
{
    uint32_t st = MEM32(g_esp + 4), tex = MEM32(g_esp + 8), dev = MEM32(D3D_PDEVICE), old, kind;
    if (!dev || st > 3 || raw2_native_d3d_draws()) {
        D3DDevice_SetTexture_001A4260_orig();
        return;
    }
    old = MEM32(dev + DEV_TEXTURES + st * 4);
    if (old) {
        if (!let_go(old)) {
            D3DDevice_SetTexture_001A4260_orig();
            return;
        }
        MEM32(old + 8) = MEM32(dev + DEV_TIME);
    }
    MEM32(dev + DEV_TEXTURES + st * 4) = tex;
    if (!tex) {
        MEM32(dev + 0xC + st * 4) = 0x80000000u;
        MEM32(D3D_DIRTY_FLAGS) |= 0x4800;
    } else {
        MEM32(tex) += 0x80000u;
        kind = MEM32(tex + 0xC) & 0x20F4u;       /* what the library's combiner set-up asks of a texture's format */
        if (MEM32(dev + 0xC + st * 4) != kind) {
            if (kind & 0x2000u) {
                uint32_t f = MEM32(tex + 0xC) & 0xFF00u;
                kind &= ~0x2000u;
                if (f >= 0x2A00u && f <= 0x3100u)
                    kind |= 0x40000000u;
            }
            MEM32(dev + 0xC + st * 4) = kind;
            MEM32(D3D_DIRTY_FLAGS) |= old ? 0x4000 : 0x4800;
        }
    }
    g_esp += 12;
}

/* HRESULT SetIndices(D3DIndexBuffer *, UINT BaseVertexIndex) */
void D3DDevice_SetIndices_001A44A0_orig(void);
void D3DDevice_SetIndices_001A44A0(void)
{
    uint32_t ib = MEM32(g_esp + 4), dev = MEM32(D3D_PDEVICE);
    if (!dev || (ib == MEM32(dev + 0x388) ? 0 : !let_go(MEM32(dev + 0x388)))) {
        D3DDevice_SetIndices_001A44A0_orig();
        return;
    }
    if (ib && ib != MEM32(dev + 0x388))
        MEM32(ib) += 0x80000u;
    MEM32(0x001B0754u) = ib ? MEM32(ib + 4) : 0;
    MEM32(dev + 0x388) = ib;
    MEM32(dev + DEV_INDEX_BASE) = MEM32(g_esp + 8);
    g_esp += 12;
}

/* HRESULT SetStreamSource(UINT Stream, D3DVertexBuffer *, UINT Stride) */
void D3DDevice_SetStreamSource_001A26E0_orig(void);
void D3DDevice_SetStreamSource_001A26E0(void)
{
    uint32_t n = MEM32(g_esp + 4), vb = MEM32(g_esp + 8), stride = MEM32(g_esp + 12), dev = MEM32(D3D_PDEVICE);
    uint32_t at = D3D_STREAMS + n * 12, old = n < 16 ? MEM32(at + 8) : 0;
    if (!dev || n > 15 || (old && old != vb && !let_go(old))) {
        D3DDevice_SetStreamSource_001A26E0_orig();
        return;
    }
    if (old)
        MEM32(old + 8) = MEM32(dev + DEV_TIME);
    if (vb && vb != old)
        MEM32(vb) += 0x80000u;
    MEM32(D3D_DIRTY_FLAGS) |= MEM32(at) == stride ? 0x40 : 0x70;
    MEM32(at) = stride;
    MEM32(at + 8) = vb;
    g_esp += 16;
}
