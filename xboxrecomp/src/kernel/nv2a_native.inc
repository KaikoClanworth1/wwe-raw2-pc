/*
 * The native renderer's draws (docs/native-renderer.md). Included by
 * nv2a_pb_d3d11.inc, whose device, texture cache, vertex-program translator
 * and combiner compiler it shares.
 *
 * The game side (port/src/buffy_native.c) hooks the D3D8 library's draw calls
 * and hands each draw here as a NativeDraw: the vertex attributes and indices
 * in guest memory, the textures' headers, and the library's own render and
 * texture-stage state arrays. Nothing here reads the pushbuffer: the vertex
 * programs and constants are kept by the game side's hooks
 * (nv2a_native_vp_load / _const), and the state comes from D3D's arrays.
 *
 * Only the game thread calls in (native mode: the pushbuffer executor draws
 * nothing, so the shared caches below have one user).
 */

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

/* The D3D8 library's render-state indices (Xbox layout, as in its encode
 * table: 0..56 the pixel-shader combiner registers, 57..91 "simple" states
 * whose values are NV2A register values, then deferred and complex ones). */
enum {
    NRS_PS_ALPHA_IN = 0, NRS_PS_FINAL0 = 8, NRS_PS_FINAL1 = 9, NRS_PS_CONST0 = 10, NRS_PS_CONST1 = 18,
    NRS_PS_ALPHA_OUT = 26, NRS_PS_RGB_IN = 34, NRS_PS_COMPARE = 42, NRS_PS_FINALCONST0 = 43,
    NRS_PS_FINALCONST1 = 44, NRS_PS_RGB_OUT = 45, NRS_PS_COMBINERS = 53, NRS_PS_DOTMAP = 55,
    NRS_PS_INPUTTEX = 56,
    NRS_ZFUNC = 57, NRS_ALPHAFUNC = 58, NRS_ALPHABLEND = 59, NRS_ALPHATEST = 60, NRS_ALPHAREF = 61,
    NRS_SRCBLEND = 62, NRS_DSTBLEND = 63, NRS_ZWRITE = 64, NRS_COLORWRITE = 67, NRS_STENCILZFAIL = 68,
    NRS_STENCILPASS = 69, NRS_STENCILFUNC = 70, NRS_STENCILREF = 71, NRS_STENCILMASK = 72,
    NRS_STENCILWRITEMASK = 73, NRS_BLENDOP = 74
};
/* The states after the "simple" ones sit at other indices in other XDKs
 * (the simple block is 57..91 from XDK 4627 on, 57..82 before): variables,
 * set by the port with nv2a_native_rs_layout() before the first draw. */
static int NRS_FOGENABLE = 92, NRS_FOGTABLEMODE = 93, NRS_FOGSTART = 94, NRS_FOGEND = 95, NRS_FOGDENSITY = 96,
           NRS_PSTEXTUREMODES = 136, NRS_FOGCOLOR = 138, NRS_ZENABLE = 143, NRS_STENCILENABLE = 144,
           NRS_STENCILFAIL = 145, NRS_FRONTFACE = 146, NRS_CULLMODE = 147, NRS_TEXTUREFACTOR = 148;

/* first_deferred: the index of D3DRS_FOGENABLE (92; 83 in XDK 4432).
 * first_complex: the index of D3DRS_PSTEXTUREMODES (136; 118 in XDK 4432). */
void nv2a_native_rs_layout(int first_deferred, int first_complex)
{
    NRS_FOGENABLE = first_deferred; NRS_FOGTABLEMODE = first_deferred + 1; NRS_FOGSTART = first_deferred + 2;
    NRS_FOGEND = first_deferred + 3; NRS_FOGDENSITY = first_deferred + 4;
    NRS_PSTEXTUREMODES = first_complex; NRS_FOGCOLOR = first_complex + 2; NRS_ZENABLE = first_complex + 7;
    NRS_STENCILENABLE = first_complex + 8; NRS_STENCILFAIL = first_complex + 9; NRS_FRONTFACE = first_complex + 10;
    NRS_CULLMODE = first_complex + 11; NRS_TEXTUREFACTOR = first_complex + 12;
}
/* Texture-stage state indices (32 DWORDs a stage). */
enum {
    NTS_ADDRESSU = 0, NTS_ADDRESSV = 1, NTS_ADDRESSW = 2, NTS_MAGFILTER = 3, NTS_MINFILTER = 4,
    NTS_MIPFILTER = 5, NTS_COLOROP = 12, NTS_COLORARG0 = 13, NTS_COLORARG1 = 14, NTS_COLORARG2 = 15,
    NTS_ALPHAOP = 16, NTS_ALPHAARG0 = 17, NTS_ALPHAARG1 = 18, NTS_ALPHAARG2 = 19, NTS_RESULTARG = 20,
    NTS_TEXCOORDINDEX = 28, NTS_BORDERCOLOR = 29
};

typedef struct {
    uint32_t va, stride, fmt;          /* fmt: NV2A array format, low byte type | size << 4 (size 0: none) */
} NativeAttr;

typedef struct {
    uint32_t res;                      /* guest texture header (Common, Data, Lock, Format, Size), 0 none */
    uint32_t palette;                  /* guest palette header for P8, or 0 */
    uint32_t data, format;             /* when data: the texels and format SwitchTexture gave (swizzled) */
    GpuTexture *srv;                   /* when set: a render target drawn natively, sampled as is */
} NativeTex;

typedef struct {
    uint32_t prim;                     /* D3DPT: 1 points .. 10 polygon */
    uint32_t count;                    /* vertices, or indices when index_va */
    uint32_t index_va;                 /* 16-bit indices, or 0 */
    NativeAttr attr[16];
    int passthrough;                   /* 1: screen-space positions (XYZRHW), no program. 2: positions through
                                        * the matrix in constant slots 188..191 (nvs_fixed) */
    uint32_t vp_start;                 /* program start slot otherwise */
    NativeTex tex[4];
    int pixel_shader;                  /* the combiner registers in rs[0..56] are live */
    const uint32_t *rs;                /* D3D__RenderState */
    const uint32_t *tss;               /* D3D__TextureState, [4][32] */
    float clip_min, clip_max;          /* the depth range D3D clips to (W- or Z-buffer units); 0, 0: unknown */
    int scratch;                       /* 1: the vertices are in memory the title reuses within a frame (a
                                        * Draw...UP call): looked at again for every draw. 2: only the
                                        * stream attribute 0 is in */
    int samples;                       /* the target's samples a pixel (1: not multisampled) */
} NativeDraw;

static uint32_t s_nvp_code[VP_SLOTS][4];     /* the program memory, as loaded */
static float    s_nconst[192][4];            /* the vertex shader constants */
static uint32_t s_nvp_gen = 1;               /* bumped on every program load */
static void nsk_record(char type, const void *data, uint32_t len);   /* (the shader key journal, below) */
static uint32_t s_nvb_pos, s_nib_pos;        /* ring positions in the shared vertex / index buffers */
static uint32_t s_ntex_regs[(NV_TEX_LAST - NV_TEX_FIRST) / 4 + 1];
static uint32_t *s_tex_src_saved;
static unsigned long long s_nstat[8];        /* draws: ok, no-vs, too-big, failed... */

/* A vertex shader's load block (the D3D library builds it when the shader is
 * created and copies it as is at LoadVertexShader): method headers with
 * their data -- program words (0x0B00..), and a shader's own constants
 * (0x1EA4 load slot, 0x0B80.. values) -- to program memory from `slot`. */
/* Returns the programs' generation: it stands still when the words loaded were there already. */
static int s_nconst_dirty = 1;               /* a constant was written since the last draw */
static float *s_nconst_mirror;               /* where the title's library keeps its copy of the constants, or NULL */
void nv2a_native_const_mirror(void *host) { s_nconst_mirror = (float *)host; }

void nv2a_native_vp_load(uint32_t slot, const uint32_t *block, uint32_t dwords)
{
    uint32_t i = 0, word = slot * 4, cslot = 0, cword = 0, diff = 0;
    while (i < dwords) {
        uint32_t h = block[i++], count = (h >> 18) & 0x7FF, method = h & 0x1FFC, k;
        if (h & 3 || !count)                    /* not a method header: stop */
            break;
        if (!(h & 0x40000000u) && method >= 0x0B00 && method + count * 4 <= 0x0B80 && i + count <= dwords) {
            if (word + count <= VP_SLOTS * 4) {
                uint32_t *d = &s_nvp_code[0][0] + word;
                for (k = 0; k < count; k++)
                    diff |= d[k] ^ block[i + k];
                memcpy(d, block + i, count * 4);
            }
            word += count;
            i += count;
            continue;
        }
        for (k = 0; k < count && i < dwords; k++, i++) {
            uint32_t m = (h & 0x40000000u) ? method : method + k * 4;
            if (m >= 0x0B00 && m < 0x0B80) {
                if (word / 4 < VP_SLOTS) {
                    diff |= s_nvp_code[word / 4][word & 3] ^ block[i];
                    s_nvp_code[word / 4][word & 3] = block[i];
                }
                word++;
            } else if (m == 0x1E9C) {
                word = block[i] * 4;            /* the block's own load address */
            } else if (m == 0x1EA4) {
                cslot = block[i];
                cword = 0;
            } else if (m >= 0x0B80 && m < 0x0C00) {
                uint32_t c = cslot + cword / 4;
                if (c < 192) {
                    memcpy(&s_nconst[c][cword & 3], &block[i], 4);
                    if (s_nconst_mirror)
                        memcpy(&s_nconst_mirror[c * 4 + (cword & 3)], &block[i], 4);
                    s_nconst_dirty = 1;
                }
                cword++;
            }
        }
    }
    if (diff)
        s_nvp_gen++;
}

/* The picture's shape when the target is wider than the title's 4:3 screen:
 * y3d scales a 3D view's height (a title given a wider field of view shows
 * more at the sides and the same above and below), x2d squeezes screen-space
 * drawing (HUD, menus, movies) back to 4:3 in the middle, x3d does the same
 * for 3D while the whole picture is to stay 4:3 (menus). 1, 1, 1: as drawn. */
static float s_nview[3] = { 1.0f, 1.0f, 1.0f };

void nv2a_native_view(float y3d, float x2d, float x3d)
{
    s_nview[0] = y3d; s_nview[1] = x2d; s_nview[2] = x3d;
}

/* The part of the target (0..1 of its width and height) that is shown: what
 * the next draws put there fills the whole target. A title that keeps its
 * picture inside a television's safe area, black around it, is shown without
 * that border. 0, 0, 1, 1: the target as drawn. */
static float s_ncrop[4] = { 0.0f, 0.0f, 1.0f, 1.0f };

void nv2a_native_crop(float x, float y, float w, float h)
{
    s_ncrop[0] = x; s_ncrop[1] = y; s_ncrop[2] = w; s_ncrop[3] = h;
}

void nv2a_native_const(uint32_t slot, const float *v, uint32_t vectors)
{
    if (slot >= 192)
        return;
    if (vectors > 192 - slot)
        vectors = 192 - slot;
    if (memcmp(s_nconst[slot], v, vectors * 16)) {
        memcpy(s_nconst[slot], v, vectors * 16);
        s_nconst_dirty = 1;
    }
}

/* The D3D library's constant pool, which SetShaderConstantMode writes to
 * slots 60..62 (programs use it for 0, 0.5, 1, 2 and -1 literals). */
void nv2a_native_const_pool(void)
{
    static const float pool[3][4] = { { 0.0f, 0.5f, 1.0f, 2.0f }, { -1.0f, 0.0f, 1.0f, 2.0f }, { 0.0f, 0.0f, -1.0f, 0.0f } };
    memcpy(s_nconst[60], pool, sizeof pool);
    s_nconst[0][3] = 1.0f;
    s_nconst_dirty = 1;
}

void nv2a_native_const_get(uint32_t slot, float out[4])
{
    if (slot < 192)
        memcpy(out, s_nconst[slot], 16);
}

/* ── vertex shaders ── */

typedef struct {
    uint32_t hash, len, start;
    uint32_t code[VP_SLOTS][4];
    GpuShader *vs;
    int uses_viewport;
    uint32_t mask;                     /* attributes read packed (see nvs_packed_inputs) */
} NVsEntry;

#define NVS_CACHE 512
static NVsEntry *s_nvs;
static uint16_t  s_nvs_index[1024];          /* by hash: entry + 1 */
static int       s_nvs_count;
static GpuShader *s_npass_vs;                /* screen-space positions */
static GpuLayout *s_nlayout;                 /* the unpacked path's: 16 float4s from slot 0 */

/* A vertex shader for building input layouts, by packed-attribute mask
 * (programs with the same mask read the same inputs; cached shaders live on). */
static struct { uint32_t mask; GpuShader *sig; } s_nvs_sigs[64];
static int s_nvs_nsig;

static GpuShader *nvs_sig(uint32_t mask)
{
    int i;
    for (i = 0; i < s_nvs_nsig; i++)
        if (s_nvs_sigs[i].mask == mask)
            return s_nvs_sigs[i].sig;
    return NULL;
}

/* A program's source with attributes in `mask` read as packed 11:11:10
 * normals (NV2A's CMP type, which D3D11 has no format for): taken in as a
 * uint and unpacked as fetch_attr does. Bits 16..31 of `mask`: attributes of
 * three signed shorts, read by the GPU as four (it has no format of three) --
 * the fourth is whatever follows, so w is set to 1. */
static void nvs_packed_inputs(const char *in, char *out, int cap, uint32_t mask)
{
    static const char vi[] = "struct VI { float4 v[16] : ATTR; };";
    static const char entry[] = "P vs(VI I) {";
    const char *p = strstr(in, vi), *q = strstr(in, entry);
    Sb b;
    int a;
    b.p = out; b.n = 0; b.cap = cap;
    out[0] = 0;
    if (!p || !q || q < p) { sb_add(&b, "%s", in); return; }
    sb_add(&b, "%.*s", (int)(p - in), in);
    sb_add(&b, "struct VI { float4 v[16]; };\n" "struct VR {");
    for (a = 0; a < 16; a++)
        sb_add(&b, (mask >> a & 1) ? " uint a%d : ATTR%d;" : " float4 a%d : ATTR%d;", a, a);
    sb_add(&b, " };\n");
    sb_add(&b, "float4 cmpn(uint t) { int x = ((int)(t << 21)) >> 21, y = ((int)((t >> 11) << 21)) >> 21, z = ((int)(t & 0xFFC00000u)) >> 22;\n"
               "  return float4(x / 1023.0, y / 1023.0, z / 511.0, 1.0); }\n");
    sb_add(&b, "%.*s", (int)(q - (p + sizeof vi - 1)), p + sizeof vi - 1);
    sb_add(&b, "P vs(VR R) { VI I;");
    for (a = 0; a < 16; a++)
        sb_add(&b, (mask >> a & 1) ? " I.v[%d] = cmpn(R.a%d);" : (mask >> (16 + a) & 1) ? " I.v[%d] = float4(R.a%d.xyz, 1.0);"
                   : " I.v[%d] = R.a%d;", a, a);
    sb_add(&b, "%s", q + sizeof entry - 1);
}

static GpuShader *nvs_compile_mask(const char *src, uint32_t mask)
{
    static char patched[70000];
    GpuShader *vs;
    if (mask) {
        nvs_packed_inputs(src, patched, sizeof patched, mask);
        src = patched;
    }
    if (!(vs = gpu_shader_create(GPU_VS, src, "vs")))
        return NULL;
    if (!nvs_sig(mask) && s_nvs_nsig < 64) {  /* the layouts for this mask are made against it */
        s_nvs_sigs[s_nvs_nsig].mask = mask;
        s_nvs_sigs[s_nvs_nsig].sig = vs;
        s_nvs_nsig++;
    }
    if (!s_nlayout && !mask) {
        GpuLayoutElement il[16];
        int a;
        for (a = 0; a < 16; a++) {
            il[a].location = (uint32_t)a;
            il[a].format = GPU_FMT_R32G32B32A32_FLOAT;
            il[a].slot = 0;
            il[a].offset = (uint32_t)(a * 16);
            il[a].per_instance = 0;
        }
        s_nlayout = gpu_layout_create(il, 16, vs);
    }
    return vs;
}

static GpuShader *nvs_compile(const char *src)
{
    return nvs_compile_mask(src, 0);
}

/* The program at `start`, translated (cached by its code and mask). */
static GpuShader *nvs_program(uint32_t start, int *uses_viewport, uint32_t mask)
{
    static char src[65536];
    static NV2AVshProgram prog;
    uint32_t hash = 2166136261u, k, len;
    NVsEntry *e;
    int i;

    static uint32_t last_start = 0xFFFFFFFFu, last_gen, last_mask;
    static GpuShader *last_vs;
    static int last_uv;
    if (start >= VP_SLOTS)
        return NULL;
    if (start == last_start && s_nvp_gen == last_gen && mask == last_mask && last_vs) {
        *uses_viewport = last_uv;
        return last_vs;
    }
    /* its length: to the instruction with the final bit (as vp_decode_program) */
    for (len = 0; start + len < VP_SLOTS; )
        if (s_nvp_code[start + len++][3] & 1)
            break;
    {
        const uint32_t *c = &s_nvp_code[start][0];
        uint64_t h = 0x9E3779B97F4A7C15ull, v;
        for (k = 0; k < len * 2; k++) {
            memcpy(&v, c + k * 2, 8);
            h = (h ^ v) * 0xFF51AFD7ED558CCDull;
            h ^= h >> 32;
        }
        hash = (uint32_t)h ^ mask * 0x9E3779B1u;
    }
    if (!s_nvs && !(s_nvs = (NVsEntry *)calloc(NVS_CACHE, sizeof(NVsEntry))))
        return NULL;
    for (k = hash & 1023; s_nvs_index[k]; k = (k + 1) & 1023) {
        e = &s_nvs[s_nvs_index[k] - 1];
        if (e->hash == hash && e->len == len && e->mask == mask && !memcmp(e->code, s_nvp_code[start], len * 16)) {
            *uses_viewport = e->uses_viewport;
            last_start = start; last_gen = s_nvp_gen; last_mask = mask; last_vs = e->vs; last_uv = e->uses_viewport;
            return e->vs;
        }
    }
    vp_decode_program((const uint32_t (*)[4])&s_nvp_code[start], (int)(VP_SLOTS - start), &prog);
    if (!prog.length || s_nvs_count >= NVS_CACHE || !vsh_generate(&prog, src, sizeof src))
        return NULL;
    e = &s_nvs[s_nvs_count];
    e->vs = nvs_compile_mask(src, mask);
    if (!e->vs)
        return NULL;
    e->hash = hash; e->len = len; e->start = start; e->mask = mask;
    memcpy(e->code, s_nvp_code[start], len * 16);
    e->uses_viewport = 0;
    for (k = 0; k < (uint32_t)prog.length; k++)
        for (i = 0; i < 3; i++)
            if (prog.insns[k].mac_src[i].reg_type == NV2A_VSH_REG_CONST && prog.insns[k].mac_src[i].reg_index == 58)
                e->uses_viewport = 1;
    *uses_viewport = e->uses_viewport;
    s_nvs_count++;
    for (k = hash & 1023; s_nvs_index[k]; k = (k + 1) & 1023) ;
    s_nvs_index[k] = (uint16_t)s_nvs_count;
    last_start = start; last_gen = s_nvp_gen; last_mask = mask; last_vs = e->vs; last_uv = e->uses_viewport;
    {
        static uint8_t rec[4 + VP_SLOTS * 16];
        memcpy(rec, &mask, 4);
        memcpy(rec + 4, s_nvp_code[start], len * 16);
        nsk_record('V', rec, 4 + len * 16);
    }
    return e->vs;
}

/* The shader for the program loaded at `start`, made now rather than at the
 * first draw that uses it: a title loads its programs when it sets a scene
 * up, which is a better moment for a compile than the middle of play.
 * 1: there is one (made now or before). */
int nv2a_native_vp_prepare(uint32_t start)
{
    int uv;
    return start < VP_SLOTS && nvs_program(start, &uv, 0) != NULL;
}

/* Screen-space vertices (XYZRHW): pixels of the 640x480 surface to clip space. */
static GpuShader *nvs_passthrough(void)
{
    if (!s_npass_vs) {
        static char src[4096];
        sprintf_s(src, sizeof src, "%s"
            "P vs(VI I) {\n"
            "  P p; float4 v = I.v[0];\n"
            "  float w = (v.w != 0.0) ? 1.0 / v.w : 1.0;\n"
            "  p.p = float4(v.x / (vpp[1].x * 0.5) - 1.0, 1.0 - v.y / (vpp[1].y * 0.5), saturate(v.z), 1.0) * w;\n"
            "  p.p.x *= vpp[3].y;\n"
            "  p.c0 = saturate(I.v[3]); p.c1 = saturate(I.v[4]);\n"
            "  p.t0 = I.v[9]; p.t1 = I.v[10]; p.t2 = I.v[11]; p.t3 = I.v[12];\n"
            "  p.fog = float4(1, 0, 0, 1);\n"
            "  return p; }\n", s_vsh_head);
        s_npass_vs = nvs_compile(src);
    }
    return s_npass_vs;
}

/* Fixed-function transform (NativeDraw.passthrough == 2): the position
 * through the matrix the title's port put in constant slots 188..191 (its
 * four columns: world * view * projection, the viewport folded in), colours
 * and texture coordinates as they are. No lighting, no texture transforms. */
/* ... and each stage's texture matrix (D3DTSS_TEXTURETRANSFORMFLAGS): a title
 * lays a texture over the world with one -- a drifting layer of light or
 * mist multiplied over the ground, an effect's picture placed by position --
 * and without it the stage sampled the texture at the vertices' raw
 * coordinates: thousands of repeats across a wall, a different texel every
 * frame the camera moved (flashing). The port puts the four matrices, by
 * rows, in constant slots 172..187 (stage n: 172 + 4n).
 *
 * Per stage in the key: the coordinate set (2 bits), the count the flags ask
 * for (3), projected (1), how many components the vertex has (2) and the
 * generated coordinates D3DTSS_TEXCOORDINDEX's high word asks for (2). D3D
 * puts a 1 after the vertex's last component and 0 after that, multiplies
 * (row vector) by the matrix, keeps `count` components and, projected,
 * divides by the last of them.
 *
 * Generated coordinates (a shiny floor's reflection, a texture laid on by
 * the camera's view): the vertex's normal, position or reflection vector in
 * camera space instead of a coordinate set, three components. The port puts
 * world * view, by rows, in slots 168..171. */
typedef struct { uint64_t key; GpuShader *vs; } NFixVs;
static NFixVs s_nfix_vs[96];
static int s_nfix_count;

static GpuShader *nvs_fixed(const uint32_t *tss, const NativeAttr *attr)
{
    static char src[8192];
    uint64_t key = 0;
    uint32_t st;
    int any_gen = 0;
    Sb b;
    int i;
    if (nenv("BUFFY_NATIVE_NO_TEXCOORDINDEX"))   /* (testing: as it was before) */
        tss = NULL;
    for (st = 0; st < 4; st++) {
        uint32_t tci = (tss ? tss[st * 32 + NTS_TEXCOORDINDEX] : st) & 3u;
        int on = tss && attr && !nenv("BUFFY_NATIVE_NO_TEXMATRIX") && tss[st * 32 + NTS_COLOROP] > 1;
        uint32_t ttff = on ? tss[st * 32 + 21] : 0;
        uint32_t gen = on ? (tss[st * 32 + NTS_TEXCOORDINDEX] >> 16) & 3u : 0;
        uint32_t count = ttff & 0xFF, k = tci;
        if (count >= 1 && count <= 4) {
            uint32_t size = (attr[9 + tci].fmt >> 4) & 0xF;
            if (size < 1 || size > 4)
                size = 2;
            k |= count << 2 | ((ttff >> 8) & 1u) << 5 | (size - 1) << 6;
        }
        k |= gen << 8;
        key |= (uint64_t)k << (st * 10);
    }
    for (i = 0; i < s_nfix_count; i++)
        if (s_nfix_vs[i].key == key)
            return s_nfix_vs[i].vs;
    b.p = src; b.n = 0; b.cap = sizeof src;
    src[0] = 0;
    sb_add(&b, "%s"
        "P vs(VI I) {\n"
        "  P p; float4 v = float4(I.v[0].xyz, 1.0);\n"
        "  p.p = float4(dot(v, c[188]), dot(v, c[189]), dot(v, c[190]), dot(v, c[191]));\n"
        "  p.p.x *= vpp[3].z; p.p.y *= vpp[3].x;\n"
        "  p.c0 = saturate(I.v[3]); p.c1 = saturate(I.v[4]);\n", s_vsh_head);
    for (st = 0; st < 4; st++)
        if ((key >> (st * 10 + 8)) & 3)
            any_gen = 1;
    if (any_gen)                                 /* camera space: position, normal, reflection of the eye's ray */
        sb_add(&b, "  float3 cp = v.x * c[168].xyz + v.y * c[169].xyz + v.z * c[170].xyz + c[171].xyz;\n"
                   "  float3 n0 = I.v[2].xyz;\n"
                   "  float3 cn = n0.x * c[168].xyz + n0.y * c[169].xyz + n0.z * c[170].xyz;\n"
                   "  cn = dot(cn, cn) > 0.0 ? normalize(cn) : float3(0, 0, 1);\n"
                   "  float3 ce = dot(cp, cp) > 0.0 ? normalize(cp) : float3(0, 0, 1);\n"
                   "  float3 cr = ce - 2.0 * dot(ce, cn) * cn;\n");
    for (st = 0; st < 4; st++) {
        uint32_t k = (uint32_t)(key >> (st * 10)) & 0x3FF, tci = k & 3, count = (k >> 2) & 7, proj = (k >> 5) & 1;
        uint32_t size = ((k >> 6) & 3) + 1, gen = (k >> 8) & 3;
        static const char *const pad[4] = { "float4(q.x, 1, 0, 0)", "float4(q.xy, 1, 0)", "float4(q.xyz, 1)", "q" };
        static const char *const genv[4] = { "", "cn", "cp", "cr" };
        if (!count) {
            if (gen)
                sb_add(&b, "  p.t%u = float4(%s, 1);\n", st, genv[gen]);
            else
                sb_add(&b, "  p.t%u = I.v[%u];\n", st, 9 + tci);
            continue;
        }
        if (gen)
            sb_add(&b, "  { float4 q = float4(%s, 1);\n", genv[gen]);
        else
            sb_add(&b, "  { float4 q = I.v[%u]; q = %s;\n", 9 + tci, pad[size - 1]);
        sb_add(&b, "    float4 r = q.x * c[%u] + q.y * c[%u] + q.z * c[%u] + q.w * c[%u];\n",
               172 + st * 4, 173 + st * 4, 174 + st * 4, 175 + st * 4);
        if (!proj)
            sb_add(&b, "    p.t%u = float4(%s, 1); }\n", st, count == 1 ? "r.x, 0, 0" : count == 2 ? "r.xy, 0" : "r.xyz");
        else
            sb_add(&b, "    p.t%u = %s; }\n", st, count == 2 ? "float4(r.x, 0, 0, r.y)" : count == 3 ? "float4(r.xy, 0, r.z)" : "r");
    }
    sb_add(&b, "  p.fog = float4(1, 0, 0, 1);\n  return p; }\n");
    if (s_nfix_count >= (int)(sizeof s_nfix_vs / sizeof s_nfix_vs[0]))
        return s_nfix_count ? s_nfix_vs[0].vs : NULL;
    s_nfix_vs[s_nfix_count].key = key;
    s_nfix_vs[s_nfix_count].vs = nvs_compile(src);
    return s_nfix_vs[s_nfix_count++].vs;
}

/* ── pixel shaders: fixed function (texture stages) ── */

typedef struct {
    uint32_t op[4][6];                 /* per stage: colorop, arg1, arg2, alphaop, arg1, arg2 */
    uint32_t arg0[4][2];               /* colorarg0, alphaarg0 (3-argument ops) */
    uint32_t bound;                    /* bit per stage: a texture is bound; bit 4 + stage: it is a cube map */
} NFfKey;

typedef struct { NFfKey key; GpuShader *ps; } NFfEntry;
#define NFF_CACHE 256
static NFfEntry s_nff[NFF_CACHE];
static int      s_nff_count;

/* A D3DTA argument. */
static void nff_arg(Sb *b, uint32_t a, int st, int alpha)
{
    const char *base;
    char tmp[32];
    switch (a & 0xF) {
    case 0:  base = "i.c0"; break;                   /* DIFFUSE */
    case 1:  base = st ? "cur" : "i.c0"; break;      /* CURRENT (stage 0: diffuse) */
    case 2:  sprintf_s(tmp, sizeof tmp, "t%d", st); base = tmp; break;   /* TEXTURE */
    case 3:  base = "cf0[0]"; break;                 /* TFACTOR */
    case 4:  base = "i.c1"; break;                   /* SPECULAR */
    case 5:  base = "tmp"; break;                    /* TEMP */
    default: base = "float4(1,1,1,1)"; break;
    }
    if (a & 0x20)                                     /* ALPHAREPLICATE */
        sb_add(b, (a & 0x10) ? "(1.0 - %s.aaaa)" : "(%s.aaaa)", base);
    else
        sb_add(b, (a & 0x10) ? "(1.0 - %s)" : "(%s)", base);
    (void)alpha;
}

/* One D3DTOP into `dst` (a float4 of which .rgb or .a is used). */
static void nff_op(Sb *b, uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2, int st, int alpha)
{
    sb_add(b, "  { float4 A = "); nff_arg(b, a1, st, alpha);
    sb_add(b, "; float4 B = "); nff_arg(b, a2, st, alpha);
    sb_add(b, "; float4 Z = "); nff_arg(b, a0, st, alpha);
    sb_add(b, "; float4 r;\n    ");
    switch (op) {
    case 2:  sb_add(b, "r = A;"); break;                                  /* SELECTARG1 */
    case 3:  sb_add(b, "r = B;"); break;                                  /* SELECTARG2 */
    case 4:  sb_add(b, "r = A * B;"); break;                              /* MODULATE */
    case 5:  sb_add(b, "r = A * B * 2.0;"); break;                        /* MODULATE2X */
    case 6:  sb_add(b, "r = A * B * 4.0;"); break;                        /* MODULATE4X */
    case 7:  sb_add(b, "r = A + B;"); break;                              /* ADD */
    case 8:  sb_add(b, "r = A + B - 0.5;"); break;                        /* ADDSIGNED */
    case 9:  sb_add(b, "r = (A + B - 0.5) * 2.0;"); break;                /* ADDSIGNED2X */
    case 10: sb_add(b, "r = A - B;"); break;                              /* SUBTRACT */
    case 11: sb_add(b, "r = A + B - A * B;"); break;                      /* ADDSMOOTH */
    case 12: sb_add(b, "r = lerp(B, A, i.c0.a);"); break;                 /* BLENDDIFFUSEALPHA */
    case 13: sb_add(b, "r = lerp(B, A, t%d.a);", st); break;              /* BLENDTEXTUREALPHA */
    case 14: sb_add(b, "r = lerp(B, A, cf0[0].a);"); break;               /* BLENDFACTORALPHA */
    case 15: sb_add(b, "r = A + B * (1.0 - t%d.a);", st); break;          /* BLENDTEXTUREALPHAPM */
    case 16: sb_add(b, "r = lerp(B, A, cur.a);"); break;                  /* BLENDCURRENTALPHA */
    case 18: sb_add(b, "r = A + A.a * B;"); break;                        /* MODULATEALPHA_ADDCOLOR */
    case 19: sb_add(b, "r = A * B + A.a;"); break;                        /* MODULATECOLOR_ADDALPHA */
    case 20: sb_add(b, "r = A + (1.0 - A.a) * B;"); break;                /* MODULATEINVALPHA_ADDCOLOR */
    case 21: sb_add(b, "r = (1.0 - A) * B + A.a;"); break;                /* MODULATEINVCOLOR_ADDALPHA */
    case 22: sb_add(b, "r = saturate(dot(A.rgb - 0.5, B.rgb - 0.5) * 4.0).xxxx;"); break;  /* DOTPRODUCT3 */
    case 23: sb_add(b, "r = Z + A * B;"); break;                          /* MULTIPLYADD */
    case 24: sb_add(b, "r = lerp(B, A, Z);"); break;                      /* LERP */
    case 25: case 26:                                                     /* BUMPENVMAP(LUMINANCE): this stage's texture
                                                                           * shifts the next stage's coordinates (not done);
                                                                           * its own result is what came in */
        sb_add(b, st ? "r = cur;" : "r = i.c0;"); break;
    default: sb_add(b, "r = A;"); break;
    }
    sb_add(b, "\n    %s = saturate(r)%s; }\n", alpha ? "res.a" : "res.rgb", alpha ? ".a" : ".rgb");
}

static int nff_generate(const NFfKey *k, char *out, int cap)
{
    Sb b;
    int st;
    b.p = out; b.n = 0; b.cap = cap;
    out[0] = 0;
    sb_add(&b, "%s", s_psh_head);
    psh_begin(&b);
    sb_add(&b, "  float4 t0 = 0, t1 = 0, t2 = 0, t3 = 0, tmp = 0;\n");
    for (st = 0; st < 4; st++)
        if ((k->bound & (1u << st)) && (k->bound & (16u << st)))    /* a cube map: by direction (a reflection) */
            sb_add(&b, "  t%d = Q%d.Sample(S%d, i.t%d.xyz);\n", st, st, st, st);
        else if (k->bound & (1u << st))
            sb_add(&b, "  t%d = T%d.Sample(S%d, i.t%d.xy / (i.t%d.w != 0.0 ? i.t%d.w : 1.0) * texnorm[%d].xy);\n",
                   st, st, st, st, st, st, st);
    sb_add(&b, "  float4 cur = i.c0;\n");
    for (st = 0; st < 4; st++) {
        const uint32_t *o = k->op[st];
        if (o[0] <= 1)                                     /* DISABLE ends the cascade */
            break;
        sb_add(&b, "  { float4 res = cur;\n");
        nff_op(&b, o[0], k->arg0[st][0], o[1], o[2], st, 0);
        nff_op(&b, o[3] <= 1 ? 2 : o[3], k->arg0[st][1], o[3] <= 1 ? 1 : o[4], o[5], st, 1);
        sb_add(&b, "  cur = res; }\n");
    }
    sb_add(&b, "  float4 o = saturate(cur);\n");
    if (nenv("BUFFY_NATIVE_ALPHATEX") && (k->bound & 1))
        sb_add(&b, "  o.a = t0.a;\n");
    sb_add(&b, "  o.rgb = lerp(fogc.rgb, o.rgb, saturate(i.fog.x));\n");
    psh_end(&b);
    return b.n < cap - 1;
}

/* ── the other ways to make a shader (PSV_NOTEST, PSV_COVER: nv2a_pb_psh.inc) ──
 * Compiled on a thread of their own, from when the shader is first made; a
 * draw that wants one that is not there yet takes the shader for any draw,
 * which shows the same picture (edges of an alpha test apart). So neither
 * they nor a change of anti-aliasing in the middle of play costs a frame. */
typedef struct { GpuShader *volatile ps[2]; uint8_t asked[2]; } NWays;
typedef struct NWayJob { struct NWayJob *next; GpuShader *volatile *to; char src[1]; } NWayJob;
static NWayJob *s_nway_first, *s_nway_last;
static CRITICAL_SECTION s_nway_lock;
static HANDLE s_nway_sem;
static volatile LONG s_nway_todo;

static DWORD WINAPI nway_thread(LPVOID unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        NWayJob *j;
        WaitForSingleObject(s_nway_sem, INFINITE);
        EnterCriticalSection(&s_nway_lock);
        j = s_nway_first;
        if (j && !(s_nway_first = j->next))
            s_nway_last = NULL;
        LeaveCriticalSection(&s_nway_lock);
        if (!j)
            continue;
        *j->to = gpu_shader_create(GPU_PS, j->src, "ps");
        free(j);
        InterlockedDecrement(&s_nway_todo);
    }
}

static void nway_ask(GpuShader *volatile *to, int way, const char *src)
{
    const char *head = psh_way(way);
    NWayJob *j = (NWayJob *)malloc(sizeof *j + strlen(head) + strlen(src));
    if (!j || gpu_backend() != GPU_BACKEND_D3D11) {
        free(j);
        return;
    }
    if (!s_nway_sem) {
        InitializeCriticalSection(&s_nway_lock);
        s_nway_sem = CreateSemaphoreA(NULL, 0, 0x7FFFFFFF, NULL);
        CloseHandle(CreateThread(NULL, 0, nway_thread, NULL, 0, NULL));
    }
    j->next = NULL;
    j->to = to;
    strcpy(j->src, head);
    strcat(j->src, src);
    InterlockedIncrement(&s_nway_todo);
    EnterCriticalSection(&s_nway_lock);
    if (s_nway_last) s_nway_last->next = j; else s_nway_first = j;
    s_nway_last = j;
    LeaveCriticalSection(&s_nway_lock);
    ReleaseSemaphore(s_nway_sem, 1, NULL);
}

/* (an installer that makes all shaders before it ends) */
void nv2a_native_shaders_wait(void)
{
    while (s_nway_todo)
        Sleep(5);
}

static int s_nsamples_on;                    /* multisampling is on: make the COVER shaders too */

static int psh_is_4_1(void) { return gpu_max_samples() > 1; }

/* The shader of `any` for `way`: asks for it if nobody has. `gen` writes the source. */
static GpuShader *nway_get(NWays *w, GpuShader *any, int way, int (*gen)(const void *k, char *out, int cap), const void *key)
{
    static char src[32768];
    GpuShader *ps;
    if (way == PSV_ANY || !any)
        return any;
    ps = w->ps[way - 1];
    if (!ps && !w->asked[way - 1]) {
        w->asked[way - 1] = 1;
        if ((way != PSV_COVER || psh_is_4_1()) && gen(key, src, sizeof src))
            nway_ask(&w->ps[way - 1], way, src);
    }
    return ps ? ps : any;
}

static int nff_gen(const void *k, char *out, int cap) { return nff_generate((const NFfKey *)k, out, cap); }
static int nps_gen(const void *k, char *out, int cap) { return psh_generate((const PsKey *)k, out, cap); }

static uint32_t nkey_hash(const void *k, uint32_t bytes)
{
    const uint32_t *p = (const uint32_t *)k;
    uint32_t h = 2166136261u, i;
    for (i = 0; i < bytes / 4; i++)
        h = (h ^ p[i]) * 16777619u;
    return h ^ h >> 15;
}

static NWays s_nff_ways[NFF_CACHE], s_nps_ways[PS_CACHE];

static GpuShader *nff_get(const NFfKey *k, int way)
{
    static char src[16384];
    static uint16_t index[1024];
    static int last;
    GpuShader *ps = NULL;
    uint32_t h;
    int i;
    if (last < s_nff_count && !memcmp(&s_nff[last].key, k, sizeof *k))
        return nway_get(&s_nff_ways[last], s_nff[last].ps, way, nff_gen, &s_nff[last].key);
    for (h = nkey_hash(k, sizeof *k) & 1023; index[h]; h = (h + 1) & 1023) {
        i = index[h] - 1;
        if (!memcmp(&s_nff[i].key, k, sizeof *k)) {
            last = i;
            return nway_get(&s_nff_ways[i], s_nff[i].ps, way, nff_gen, &s_nff[i].key);
        }
    }
    strcpy(src, psh_way(PSV_ANY));
    if (!nff_generate(k, src + strlen(src), (int)(sizeof src - strlen(src))))
        return NULL;
    if (!(ps = gpu_shader_create(GPU_PS, src, "ps"))) {
        static int shown;
        if (shown++ < 3)
            fprintf(stderr, "  [NATIVE] fixed-function shader failed:\n%s\n", src);
    }
    if (s_nff_count < NFF_CACHE) {
        i = s_nff_count++;
        s_nff[i].key = *k;
        s_nff[i].ps = ps;
        index[h] = (uint16_t)(i + 1);
        nway_get(&s_nff_ways[i], ps, PSV_NOTEST, nff_gen, &s_nff[i].key);
        if (s_nsamples_on)
            nway_get(&s_nff_ways[i], ps, PSV_COVER, nff_gen, &s_nff[i].key);
    }
    if (ps)
        nsk_record('F', k, sizeof *k);
    return ps;
}

/* A register-combiner pixel shader, by its key (the shared cache in
 * nv2a_pb_psh.inc). */
static GpuShader *nps_get(const PsKey *k, int way)
{
    static char src[32768];
    static uint16_t index[1024];
    static int last;
    GpuShader *ps = NULL;
    uint32_t h;
    int i;
    if (last < s_ps_count && !memcmp(&s_ps_cache[last].key, k, sizeof *k))
        return nway_get(&s_nps_ways[last], s_ps_cache[last].ps, way, nps_gen, &s_ps_cache[last].key);
    for (h = nkey_hash(k, sizeof *k) & 1023; index[h]; h = (h + 1) & 1023) {
        i = index[h] - 1;
        if (!memcmp(&s_ps_cache[i].key, k, sizeof *k)) {
            last = i;
            return nway_get(&s_nps_ways[i], s_ps_cache[i].ps, way, nps_gen, &s_ps_cache[i].key);
        }
    }
    strcpy(src, psh_way(PSV_ANY));
    if (psh_generate(k, src + strlen(src), (int)(sizeof src - strlen(src))) && (ps = gpu_shader_create(GPU_PS, src, "ps")) != NULL) {
        if (s_ps_count < PS_CACHE) {
            i = s_ps_count++;
            s_ps_cache[i].key = *k;
            s_ps_cache[i].ps = ps;
            index[h] = (uint16_t)(i + 1);
            nway_get(&s_nps_ways[i], ps, PSV_NOTEST, nps_gen, &s_ps_cache[i].key);
            if (s_nsamples_on)
                nway_get(&s_nps_ways[i], ps, PSV_COVER, nps_gen, &s_ps_cache[i].key);
        }
        nsk_record('P', k, sizeof *k);
    }
    return ps;
}

/* The picture options the draws look at: anisotropic filtering (1 off .. 16)
 * and whether the 3D picture is multisampled now. Between frames. */
void nv2a_native_quality(int aniso, int samples)
{
    int i;
    s_tx_aniso = aniso < 1 ? 1 : aniso > 16 ? 16 : aniso;
    s_nsamples_on = samples > 1;
    if (s_nsamples_on) {
        for (i = 0; i < s_nff_count; i++)
            nway_get(&s_nff_ways[i], s_nff[i].ps, PSV_COVER, nff_gen, &s_nff[i].key);
        for (i = 0; i < s_ps_count; i++)
            nway_get(&s_nps_ways[i], s_ps_cache[i].ps, PSV_COVER, nps_gen, &s_ps_cache[i].key);
    }
}

/* ── shaders made at start-up ─────────────────────────────────────────────
 *
 * The game's shaders are the native renderer's translations of what it sets
 * up -- vertex programs, combiner and texture-stage setups -- made the first
 * time a draw needs each one. Compiling one takes milliseconds, so a new
 * effect or move hitched the frame it first appeared. Each one's key is noted
 * here (ShaderCache\shader_keys.bin, a few bytes each), and at start-up every
 * key noted in earlier runs is made again before the first frame: from the
 * compiled-shader cache beside it when the generator's output is unchanged,
 * compiled when it changed (a new version of the port). So only a shader
 * never seen on this PC is made during play. BUFFY_NO_SHADER_PREWARM=1 skips
 * it (testing). */
static FILE *s_nsk;
static int s_nsk_replaying;

static int nsk_path(char *path, size_t n)
{
    char *slash;
    GetModuleFileNameA(NULL, path, (DWORD)n);
    slash = strrchr(path, '\\');
    if (!slash)
        return 0;
    sprintf_s(slash + 1, n - (size_t)(slash + 1 - path), "ShaderCache");
    CreateDirectoryA(path, NULL);
    sprintf_s(slash + 1, n - (size_t)(slash + 1 - path), "ShaderCache\\shader_keys.bin");
    return 1;
}

/* One key: type ('V' vertex program, 'F' texture stages, 'P' combiners),
 * its length, its bytes. */
static void nsk_record(char type, const void *data, uint32_t len)
{
    uint8_t hdr[5];
    if (s_nsk_replaying || getenv("BUFFY_NO_SHADER_PREWARM"))
        return;
    if (!s_nsk) {
        char path[MAX_PATH];
        if (!nsk_path(path, sizeof path) || !(s_nsk = fopen(path, "ab")))
            return;
    }
    hdr[0] = (uint8_t)type;
    memcpy(hdr + 1, &len, 4);
    fwrite(hdr, 1, 5, s_nsk);
    fwrite(data, 1, len, s_nsk);
    fflush(s_nsk);
}

/* Makes the shaders of a list of keys (the records nsk_record writes: type,
 * length, bytes), as at start-up from this PC's own list -- or from a list a
 * title's port brings with it, so that a new installation has them before
 * the first frame. `made`: counts by kind (vertex, texture stages,
 * combiners), added to. `step`, if given, is called after each key with how
 * many of the list's keys are done and how many there are (an installer's
 * progress). Returns the number of keys that could not be made. */
unsigned nv2a_native_prewarm_keys(const uint8_t *data, size_t size, unsigned made[3],
                                  void (*step)(unsigned done, unsigned total))
{
    static uint32_t saved[VP_SLOTS][4];
    size_t pos;
    unsigned total = 0, done = 0, failed = 0;
    uint32_t len;
    if (!data || getenv("BUFFY_NO_SHADER_PREWARM"))
        return 0;
    for (pos = 0; pos + 5 <= size; pos += 5 + len, total++) {
        memcpy(&len, data + pos + 1, 4);
        if (len > size - pos - 5)
            break;
    }
    s_nsk_replaying = 1;
    memcpy(saved, s_nvp_code, sizeof saved);
    for (pos = 0; pos + 5 <= size && done < total; pos += 5 + len) {
        const uint8_t *buf = data + pos + 5;
        uint8_t type = data[pos];
        int ok = 1;
        memcpy(&len, data + pos + 1, 4);
        if (type == 'V' && len > 4 && (len - 4) % 16 == 0 && (len - 4) / 16 <= VP_SLOTS) {
            uint32_t mask;
            int uv;
            memcpy(&mask, buf, 4);
            memset(s_nvp_code, 0, sizeof s_nvp_code);
            memcpy(s_nvp_code, buf + 4, len - 4);
            s_nvp_gen++;
            if ((ok = nvs_program(0, &uv, mask) != NULL) != 0)
                made[0]++;
        } else if (type == 'F' && len == sizeof(NFfKey)) {
            NFfKey k;
            memcpy(&k, buf, sizeof k);
            if ((ok = nff_get(&k, PSV_ANY) != NULL) != 0)
                made[1]++;
        } else if (type == 'P' && len == sizeof(PsKey)) {
            PsKey k;
            memcpy(&k, buf, sizeof k);
            if ((ok = nps_get(&k, PSV_ANY) != NULL) != 0)
                made[2]++;
        }                                        /* (another version's key: not made) */
        if (!ok)
            failed++;
        done++;
        if (step)
            step(done, total);
    }
    memcpy(s_nvp_code, saved, sizeof saved);
    s_nvp_gen++;
    s_nsk_replaying = 0;
    return failed;
}

/* The vertex shaders that are the renderer's own, not a title's program:
 * screen-space vertices, and the fixed-function transform with each stage
 * taking its own texture coordinate set or stage 0 taking the second (a
 * light-map pass). Made at the first draw that needs them otherwise. */
void nv2a_native_prewarm_fixed(void)
{
    static const uint32_t own[32 * 4] = { [28] = 0, [32 + 28] = 1, [64 + 28] = 2, [96 + 28] = 3 };
    static const uint32_t second[32 * 4] = { [28] = 1, [32 + 28] = 1, [64 + 28] = 2, [96 + 28] = 3 };
    nvs_passthrough();
    nvs_fixed(own, NULL);
    nvs_fixed(second, NULL);
}

/* This PC's own list (ShaderCache\shader_keys.bin), all of it. */
unsigned nv2a_native_prewarm_file(unsigned made[3], void (*step)(unsigned done, unsigned total))
{
    char path[MAX_PATH];
    uint8_t *buf;
    long size;
    unsigned failed;
    FILE *fp;
    if (getenv("BUFFY_NO_SHADER_PREWARM") || !nsk_path(path, sizeof path) || !(fp = fopen(path, "rb")))
        return 0;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || !(buf = (uint8_t *)malloc((size_t)size)) ) {
        fclose(fp);
        return 0;
    }
    size = (long)fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    failed = nv2a_native_prewarm_keys(buf, (size_t)size, made, step);
    free(buf);
    return failed;
}

void nv2a_native_prewarm(void)
{
    unsigned n[3] = { 0, 0, 0 };
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    nv2a_native_prewarm_file(n, NULL);
    QueryPerformanceCounter(&t1);
    fprintf(stderr, "[SHADERS] made at start-up: %u vertex, %u texture-stage, %u combiner shaders in %.0f ms\n",
            n[0], n[1], n[2], (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart);
}

/* ── state ── */

/* What a draw was last given (frame interpolation records it). */
static GpuBlendState *s_nb_bs;
static GpuDepthState *s_nb_dss;
static uint32_t s_nb_sref;
static GpuRasterState *s_nb_rs;
static GpuLayout *s_nb_il;
static GpuBuffer *s_nb_vb[4];
static uint32_t s_nb_stride[4], s_nb_offs[4];

/* (testing) things switched off while the game runs, to compare the same picture with and without: 1 the title's
 * culling, 2 the alpha test at each sample. */
static int s_ntest;
void nv2a_native_test(int flags) { s_ntest = flags; }

static void nstate_apply(const uint32_t *rs)
{
    static GpuBlendState *bcache[128]; static uint32_t bkey[128][2];
    static GpuDepthState *dss[128]; static uint32_t dkey[128][4];
    static GpuRasterState *rsn[3];
    uint32_t k[4];
    int i;

    /* blend */
    k[0] = (rs[NRS_ALPHABLEND] ? 1u : 0u) | (rs[NRS_SRCBLEND] & 0xFFFF) << 1 | (rs[NRS_DSTBLEND] & 0x7FFF) << 17;
    k[1] = rs[NRS_COLORWRITE] ^ (rs[NRS_BLENDOP] << 4);
    for (i = 0; i < 128 && bcache[i] && (bkey[i][0] != k[0] || bkey[i][1] != k[1]); i++) ;
    if (i < 128 && !bcache[i]) {
        GpuBlendDesc d;
        uint32_t cm = rs[NRS_COLORWRITE];
        memset(&d, 0, sizeof d);
        d.enable = rs[NRS_ALPHABLEND] != 0;
        d.src = (GpuBlend)gpu_blend(rs[NRS_SRCBLEND]);
        d.dst = (GpuBlend)gpu_blend(rs[NRS_DSTBLEND]);
        switch (rs[NRS_BLENDOP]) {
        case 0x800A: d.op = GPU_BLENDOP_SUBTRACT; break;
        case 0x800B: d.op = GPU_BLENDOP_REV_SUBTRACT; break;
        case 0x8007: d.op = GPU_BLENDOP_MIN; break;
        case 0x8008: d.op = GPU_BLENDOP_MAX; break;
        default:     d.op = GPU_BLENDOP_ADD; break;
        }
        d.src_alpha = GPU_BLEND_ONE;
        d.dst_alpha = GPU_BLEND_ZERO;
        d.op_alpha = GPU_BLENDOP_ADD;
        d.write_mask = ((cm & 0x00010000u) ? GPU_WRITE_R : 0) | ((cm & 0x00000100u) ? GPU_WRITE_G : 0)
                     | ((cm & 0x00000001u) ? GPU_WRITE_B : 0) | ((cm & 0x01000000u) ? GPU_WRITE_A : 0);
        bcache[i] = gpu_blend_create(&d);
        bkey[i][0] = k[0]; bkey[i][1] = k[1];
    }
    if (i < 128) {
        gpu_set_blend(bcache[i]);
        s_nb_bs = bcache[i];
    }

    /* depth + stencil */
    {
        static int nd;
        uint32_t zen = rs[NRS_ZENABLE] != 0, sten = rs[NRS_STENCILENABLE] != 0;
        k[0] = zen | (rs[NRS_ZFUNC] & 7) << 1 | (rs[NRS_ZWRITE] ? 16u : 0u) | (sten ? 32u : 0u)
             | (rs[NRS_STENCILFUNC] & 7) << 6 | (rs[NRS_STENCILWRITEMASK] & 0xFF) << 9 | (rs[NRS_STENCILMASK] & 0xFF) << 17;
        k[1] = sten ? rs[NRS_STENCILFAIL] : 0; k[2] = sten ? rs[NRS_STENCILZFAIL] : 0; k[3] = sten ? rs[NRS_STENCILPASS] : 0;
        for (i = 0; i < nd && memcmp(dkey[i], k, sizeof k); i++) ;
        if (i == nd && nd < 128) {
            GpuDepthDesc d;
            memset(&d, 0, sizeof d);
            d.depth_enable = (int)zen;
            d.depth_write = rs[NRS_ZWRITE] != 0;
            d.depth_func = zen ? (GpuCmp)gpu_cmp(rs[NRS_ZFUNC]) : GPU_CMP_ALWAYS;
            d.stencil_enable = (int)sten;
            d.stencil_read_mask = (uint8_t)rs[NRS_STENCILMASK];
            d.stencil_write_mask = (uint8_t)rs[NRS_STENCILWRITEMASK];
            d.stencil_func = (GpuCmp)gpu_cmp(rs[NRS_STENCILFUNC]);
            d.stencil_fail = (GpuStencilOp)gpu_stencil_op(rs[NRS_STENCILFAIL]);
            d.stencil_depth_fail = (GpuStencilOp)gpu_stencil_op(rs[NRS_STENCILZFAIL]);
            d.stencil_pass = (GpuStencilOp)gpu_stencil_op(rs[NRS_STENCILPASS]);
            dss[nd] = gpu_depth_create(&d);
            memcpy(dkey[nd], k, sizeof k);
            nd++;
        }
        if (i < nd) {
            gpu_set_depth(dss[i], rs[NRS_STENCILREF] & 0xFF);
            s_nb_dss = dss[i];
            s_nb_sref = rs[NRS_STENCILREF] & 0xFF;
        }
    }

    /* The side of a triangle the title does not want drawn (D3DRS_CULLMODE: 0 none, 0x900 the clockwise ones,
     * 0x901 the others): half of a closed model's triangles. */
    i = rs[NRS_CULLMODE] == 0x901 ? 1 : rs[NRS_CULLMODE] == 0x900 ? 2 : 0;
    if (i && (s_ntest & 1))
        i = 0;
    if (!rsn[i]) {
        GpuRasterDesc d;
        memset(&d, 0, sizeof d);
        d.cull = i == 1 ? GPU_CULL_BACK : i == 2 ? GPU_CULL_FRONT : GPU_CULL_NONE;
        d.depth_clip = 0;
        rsn[i] = gpu_raster_create(&d);
    }
    gpu_set_raster(rsn[i]);
    s_nb_rs = rsn[i];
}

/* ── textures: the header and stage state as NV2A texture registers, for
 * the shared cache (gpu_texture / tx_sampler read them through s_tex_src) ── */

static void ntex_regs(int st, const NativeTex *t, const uint32_t *tss)
{
    uint32_t base = (st * 0x40) / 4, fmt, size;
    uint32_t *r = s_ntex_regs;
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
#define NTR(m) r[((m) - NV_TEX_FIRST) / 4 + base]
    memset(&NTR(0x1B00), 0, 0x40);
    if (!t->res && !t->data)
        return;
    if (t->data) {                                                     /* SwitchTexture's */
        fmt = t->format;
        size = 0;
        NTR(0x1B00) = t->data;
    } else {
        fmt = *(const uint32_t *)(mem + t->res + 0xC);
        size = *(const uint32_t *)(mem + t->res + 0x10);
        NTR(0x1B00) = *(const uint32_t *)(mem + t->res + 4);        /* offset */
    }
    NTR(0x1B04) = fmt;
    NTR(0x1B0C) = 0x40000000u | (0xFFFu << 18);                      /* enable, all mip levels */
    if (size) {                                                        /* linear: D3DSIZE */
        uint32_t w = (size & 0xFFF) + 1, h = ((size >> 12) & 0xFFF) + 1, pitch = ((size >> 24) + 1) * 64;
        NTR(0x1B10) = pitch << 16;
        NTR(0x1B1C) = (w << 16) | h;
    }
    if (t->palette)
        NTR(0x1B20) = *(const uint32_t *)(mem + t->palette + 4);
    {
        uint32_t au = tss[NTS_ADDRESSU], av = tss[NTS_ADDRESSV], aw = tss[NTS_ADDRESSW];
        if (!au || au > 5) au = 1;
        if (!av || av > 5) av = 1;
        if (!aw || aw > 5) aw = 1;
        NTR(0x1B08) = au | (av << 8) | (aw << 16);
    }
    {
        uint32_t mag = tss[NTS_MAGFILTER] >= 2 ? 2 : 1, min = tss[NTS_MINFILTER] >= 2 ? 2 : 1;
        uint32_t mip = tss[NTS_MIPFILTER], m;
        if (mip == 0) m = min;                                           /* no mips */
        else if (mip == 1) m = min == 2 ? 4 : 3;                         /* nearest mip */
        else m = min == 2 ? 6 : 5;                                       /* linear mip */
        NTR(0x1B14) = (m << 16) | (mag << 24);
    }
    NTR(0x1B24) = tss[NTS_BORDERCOLOR];
#undef NTR
}

/* ── the draw ── */

/* One attribute of one vertex, from guest memory, as float4 (w 1 by default).
 * The native renderer's own: the pushbuffer executor's fetch_attr looks at
 * that thread's batch state (an inline-array batch reads from its buffer
 * instead), and calling it from the game thread while the executor was in
 * such a batch failed the fetch -- a vertex fell back to (0,0,0,1): the
 * menu's transparent fade quad got an opaque corner and flashed dark, and
 * meshes stretched across the screen. */
static int ndraw_fetch(const NativeAttr *a, uint32_t index, float out[4])
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint32_t type = a->fmt & 0xF, size = (a->fmt >> 4) & 0xF, i;
    const uint8_t *p;
    out[0] = out[1] = out[2] = 0.0f;
    out[3] = 1.0f;
    if (!size || !a->stride || !a->va)
        return 0;
    p = mem + a->va + (size_t)index * a->stride;
    switch (type) {
    case 0:                                  /* D3DCOLOR: bytes B,G,R,A */
        out[0] = (float)p[2] / 255.0f;
        out[1] = (float)p[1] / 255.0f;
        out[2] = (float)p[0] / 255.0f;
        out[3] = (float)p[3] / 255.0f;
        return 1;
    case 2:                                  /* float */
        for (i = 0; i < size && i < 4; i++)
            out[i] = ((const float *)p)[i];
        return 1;
    case 4:                                  /* unsigned byte, normalised */
        for (i = 0; i < size && i < 4; i++)
            out[i] = (float)p[i] / 255.0f;
        return 1;
    case 1:                                  /* S1: signed short, normalised */
        for (i = 0; i < size && i < 4; i++)
            out[i] = (float)((const int16_t *)p)[i] / 32767.0f;
        return 1;
    case 5:                                  /* S32K: signed short, as is */
        for (i = 0; i < size && i < 4; i++)
            out[i] = (float)((const int16_t *)p)[i];
        return 1;
    case 6: {                                /* CMP: packed 11:11:10 signed normalised */
        uint32_t t = *(const uint32_t *)p;
        int32_t xx = (int32_t)(t << 21) >> 21;
        int32_t yy = (int32_t)((t >> 11) << 21) >> 21;
        int32_t zz = (int32_t)(t >> 22 << 22) >> 22;
        out[0] = (float)xx / 1023.0f;
        out[1] = (float)yy / 1023.0f;
        out[2] = (float)zz / 511.0f;
        return 1;
    }
    default:
        return 0;
    }
}

/* ── GPU vertex buffers: the game's vertex data uploaded once and read by the
 * input assembler in its own formats (instead of unpacking every vertex of
 * every draw on the CPU). Streams are cached by address and stride, checked
 * against a hash of their bytes at most once a frame. ── */

typedef struct {
    uint32_t va, stride, bytes;
    uint64_t hash;
    uint32_t checked;                  /* s_frame_no of the last hash check */
    DWORD last_use;
    GpuBuffer *buf;
    uint32_t changes;                  /* times its bytes were found changed */
    uint32_t recipe;                   /* repacked (nvb_repack): which way; 0: as the game has it */
    uint32_t quick;                    /* gpu_tex_quick of its bytes, when last hashed whole */
    uint32_t whole_at, looks;          /* look_whole's */
} NVbEntry;

/* Vertices Direct3D 11 cannot read in place: it wants every attribute on a
 * 4-byte boundary, and has no format of three shorts. A title that packs its
 * vertices to 30 or 34 bytes gets each stream copied into an aligned form once
 * (again only when its bytes change), not unpacked for every draw. */
typedef struct { uint32_t n, dst_stride; struct { uint16_t src, dst, size, fmt; } at[16]; } NVbRepack;
static uint8_t *s_nvb_tmp;
static uint32_t s_nvb_tmp_cap;

static uint32_t nvb_recipe_key(const NVbRepack *k)
{
    uint32_t h = 2166136261u ^ k->dst_stride, i;
    for (i = 0; i < k->n; i++)
        h = (h ^ (k->at[i].src | (uint32_t)k->at[i].dst << 10 | (uint32_t)k->at[i].fmt << 20)) * 16777619u;
    return h ? h : 1;
}

static const uint8_t *nvb_repack(const uint8_t *src, uint32_t stride, uint32_t count, const NVbRepack *k)
{
    uint32_t need = count * k->dst_stride + 16, v, i;
    uint8_t *d;
    if (need > s_nvb_tmp_cap) {
        uint8_t *t = (uint8_t *)realloc(s_nvb_tmp, need * 2);
        if (!t)
            return NULL;
        s_nvb_tmp = t; s_nvb_tmp_cap = need * 2;
    }
    for (i = 0; i < k->n; i++) {
        const uint8_t *p = src + k->at[i].src;
        uint32_t size = k->at[i].size;
        d = s_nvb_tmp + k->at[i].dst;
        if (k->at[i].fmt == 0x31)
            for (v = 0; v < count; v++, p += stride, d += k->dst_stride) {
                memcpy(d, p, 6);
                d[6] = 0xFF; d[7] = 0x7F;                  /* w = 1 */
            }
        else if (size == 12)
            for (v = 0; v < count; v++, p += stride, d += k->dst_stride) memcpy(d, p, 12);
        else if (size == 8)
            for (v = 0; v < count; v++, p += stride, d += k->dst_stride) memcpy(d, p, 8);
        else if (size == 4)
            for (v = 0; v < count; v++, p += stride, d += k->dst_stride) memcpy(d, p, 4);
        else
            for (v = 0; v < count; v++, p += stride, d += k->dst_stride) memcpy(d, p, size);
    }
    return s_nvb_tmp;
}

static uint32_t nvb_size(uint32_t fmt)
{
    uint32_t type = fmt & 0xF, size = (fmt >> 4) & 0xF;
    return type == 2 ? size * 4 : type == 1 ? size * 2 : type == 4 ? size : 4;
}

#define NVB_CACHE 1024
static NVbEntry s_nvb[NVB_CACHE];

typedef struct {
    uint32_t key[17];                  /* per attribute: slot << 24 | offset << 8 | GpuFormat; [16] mask */
    GpuLayout *il;
} NIlEntry;

#define NIL_CACHE 256
static NIlEntry s_nil[NIL_CACHE];
static int s_nil_count;
static GpuBuffer *s_ndefaults;         /* 16 float4: what an absent attribute reads */
static unsigned long long s_nvb_stat[3]; /* GPU path, CPU fallback, uploads */

static uint64_t nvb_hash(const uint8_t *p, uint32_t n)
{
    uint64_t h = 1469598103934665603ull, k[4] = { 1, 2, 3, 4 };
    uint32_t i, j;
    for (i = 0; i + 32 <= n; i += 32) {        /* four at a time: the CPU multiplies them side by side */
        uint64_t v[4];
        memcpy(v, p + i, 32);
        for (j = 0; j < 4; j++) {
            k[j] = (k[j] ^ v[j]) * 1099511628211ull;
            k[j] ^= k[j] >> 29;
        }
    }
    for (j = 0; j < 4; j++)
        h = (h ^ k[j]) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
    for (; i < n; i++)
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

/* The format an NV2A array format reads as, or UNKNOWN (CPU path). */
static GpuFormat nvb_format(uint32_t fmt)
{
    uint32_t type = fmt & 0xF, size = (fmt >> 4) & 0xF;
    switch (type) {
    case 2:
        return size == 1 ? GPU_FMT_R32_FLOAT : size == 2 ? GPU_FMT_R32G32_FLOAT
             : size == 3 ? GPU_FMT_R32G32B32_FLOAT : size == 4 ? GPU_FMT_R32G32B32A32_FLOAT
             : GPU_FMT_UNKNOWN;
    case 0:
        return size == 4 ? GPU_FMT_B8G8R8A8_UNORM : GPU_FMT_UNKNOWN;
    case 4:
        return size == 4 ? GPU_FMT_R8G8B8A8_UNORM : size == 2 ? GPU_FMT_R8G8_UNORM
             : size == 1 ? GPU_FMT_R8_UNORM : GPU_FMT_UNKNOWN;
    case 1:
        return size >= 3 ? GPU_FMT_R16G16B16A16_SNORM : size == 2 ? GPU_FMT_R16G16_SNORM
             : size == 1 ? GPU_FMT_R16_SNORM : GPU_FMT_UNKNOWN;
    case 6:                            /* CMP: packed 11:11:10, unpacked by the program (nvs_packed_inputs) */
        return size == 1 ? GPU_FMT_R32_UINT : GPU_FMT_UNKNOWN;
    default:
        return GPU_FMT_UNKNOWN;
    }
}

/* Can the GPU read all of `d`'s attributes as they are? *mask: the packed ones. */
static int nvb_supported(const NativeDraw *d, uint32_t *mask)
{
    int a;
    *mask = 0;
    for (a = 0; a < 16; a++) {
        const NativeAttr *at = &d->attr[a];
        if (!at->fmt || !((at->fmt >> 4) & 0xF) || !at->va)
            continue;
        if (nvb_format(at->fmt) == GPU_FMT_UNKNOWN || !at->stride)
            return 0;
        if ((at->fmt & 0xF) == 6)
            *mask |= 1u << a;
    }
    return 1;
}

/* Vertices used once (a quad or a particle the title builds for this draw,
 * cloth it moves every frame): copied into a ring, no buffer of their own. */
#define NVR_BYTES (8u << 20)
static GpuBuffer *s_nvring;
static uint32_t s_nvring_pos;

static GpuBuffer *nvb_ring(const uint8_t *p, uint32_t bytes, uint32_t *off)
{
    GpuMap how = GPU_MAP_NO_OVERWRITE;
    uint8_t *m;
    if (bytes > NVR_BYTES / 4)
        return NULL;
    if (!s_nvring && !(s_nvring = gpu_buffer_create(NVR_BYTES, GPU_BIND_VERTEX, GPU_USAGE_DYNAMIC, NULL)))
        return NULL;
    if (s_nvring_pos + bytes > NVR_BYTES) { s_nvring_pos = 0; how = GPU_MAP_DISCARD; }
    if (!(m = (uint8_t *)gpu_buffer_map(s_nvring, how)))
        return NULL;
    memcpy(m + s_nvring_pos, p, bytes);
    gpu_buffer_unmap(s_nvring);
    *off = s_nvring_pos;
    s_nvring_pos += (bytes + 15) & ~15u;
    return s_nvring;
}

static int nrec_on(void);              /* frames in between are recorded (they keep buffers of their own) */

/* Has a stream's memory changed? As for textures (tex_changed): one that never has is looked at in places,
 * and whole now and then (look_whole). */
static int nvb_changed(NVbEntry *e, const uint8_t *p, uint64_t *h)
{
    uint32_t q;
    if (!e->changes && e->bytes > 4096 && !look_whole(&e->looks, &e->whole_at, (uint32_t)(e - s_nvb))) {
        q = gpu_tex_quick(p, e->bytes);
        if (q == e->quick)
            return 0;
    }
    *h = nvb_hash(p, e->bytes);
    if (*h == e->hash) {
        e->quick = gpu_tex_quick(p, e->bytes);
        return 0;
    }
    return 1;
}

/* The buffer for `bytes` of vertex data at `va` (made or refreshed), and where in it they start. `once`: they are for
 * this draw alone. */
static GpuBuffer *nvb_stream(uint32_t va, uint32_t stride, uint32_t bytes, int scratch, const NVbRepack *rp, int once, uint32_t *off)
{
    uint32_t recipe = rp ? nvb_recipe_key(rp) : 0;
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    NVbEntry *e = NULL;
    DWORD now = GetTickCount();
    *off = 0;
    if (once && !nrec_on()) {
        const uint8_t *data = rp ? nvb_repack(mem + va, stride, bytes / stride, rp) : mem + va;
        GpuBuffer *b = data ? nvb_ring(data, rp ? bytes / stride * rp->dst_stride : bytes, off) : NULL;
        if (b)
            return b;
        *off = 0;
    }
    static uint16_t where[4096];       /* the entry an address was last found in */
    uint32_t wh = ((va >> 1) * 2654435761u ^ stride ^ recipe) >> 20;
    int i = where[wh], lru = 0;
    if (s_nvb[i].buf && s_nvb[i].va == va && s_nvb[i].stride == stride && s_nvb[i].recipe == recipe)
        e = &s_nvb[i];
    for (i = 0; !e && i < NVB_CACHE; i++) {
        if (s_nvb[i].buf && s_nvb[i].va == va && s_nvb[i].stride == stride && s_nvb[i].recipe == recipe) { e = &s_nvb[i]; break; }
        if (!s_nvb[i].buf) { lru = i; break; }
        if (s_nvb[i].last_use < s_nvb[lru].last_use) lru = i;
    }
    if (e && e->bytes >= bytes) {
        e->last_use = now;
        where[wh] = (uint16_t)(e - s_nvb);
        int every = scratch || ((e->bytes <= 4096 || e->changes >= 2) && !nenv("BUFFY_NATIVE_VB_ONCE"));
        if (e->changes >= 4 && !nrec_on()) {        /* one that is written all the time: the ring */
            const uint8_t *data = rp ? nvb_repack(mem + va, stride, bytes / stride, rp) : mem + va;
            GpuBuffer *b = data ? nvb_ring(data, rp ? bytes / stride * rp->dst_stride : bytes, off) : NULL;
            if (b)
                return b;
            *off = 0;
        }
        /* Once a frame is enough for geometry that never changes -- and wrong
         * for memory the title fills again for each draw: particles, beams,
         * flames, each a few quads built in the same small buffer several
         * times a frame. Every draw after the first then showed the first
         * one's vertices (an effect's quads at another effect's place, a
         * sprite stretched across the screen for a frame). So a small stream,
         * and one whose bytes have been seen to change, is looked at at every
         * use. BUFFY_NATIVE_VB_ONCE=1: once a frame for all, as before (testing). */
        if (e->checked != s_frame_no || every) {
            uint64_t h;
            e->checked = s_frame_no;
            if (nvb_changed(e, mem + va, &h)) {
                e->hash = h;
                e->quick = gpu_tex_quick(mem + va, e->bytes);
                {
                    const uint8_t *data = rp ? nvb_repack(mem + va, stride, e->bytes / stride, rp) : mem + va;
                    if (data)
                        gpu_buffer_update(e->buf, data);
                }
                s_nvb_stat[2]++;
                if (e->changes < 1000)
                    e->changes++;
            }
        }
        return e->buf;
    }
    if (!e)
        e = &s_nvb[lru];
    where[wh] = (uint16_t)(e - s_nvb);
    if (e->buf)
        gpu_buffer_release(e->buf);            /* (a draw recorded for interpolation keeps its own reference) */
    memset(e, 0, sizeof *e);
    /* rounded up: whatever follows in guest memory is harmless */
    {
        const uint8_t *data = rp ? nvb_repack(mem + va, stride, bytes / stride, rp) : mem + va;
        uint32_t size = rp ? bytes / stride * rp->dst_stride : bytes;
        if (!data || !(e->buf = gpu_buffer_create((size + 15) & ~15u, GPU_BIND_VERTEX, GPU_USAGE_DEFAULT, data)))
            return NULL;
    }
    e->recipe = recipe;
    e->va = va; e->stride = stride; e->bytes = bytes;
    e->hash = nvb_hash(mem + va, bytes);
    e->quick = gpu_tex_quick(mem + va, bytes);
    e->checked = s_frame_no;
    e->last_use = now;
    s_nvb_stat[2]++;
    return e->buf;
}

/* Set up the input assembler for `d`'s attributes straight from guest memory
 * (streams 0..n-1, defaults in slot 15). 0 when an attribute needs the CPU. */
static int nvb_bind(const NativeDraw *d, uint32_t vmax, uint32_t mask)
{
    GpuShader *sig = nvs_sig(mask);
    GpuBuffer *bufs[16];
    uint32_t strides[16], offs[16];
    uint32_t base[16], sstride[16], key[17];
    int nstream = 0, a, i;
    GpuLayout *il = NULL;

    if (!sig)
        return 0;
    memset(key, 0, sizeof key);
    for (a = 0; a < 16; a++) {
        const NativeAttr *at = &d->attr[a];
        GpuFormat f;
        if (!at->fmt || !((at->fmt >> 4) & 0xF) || !at->va) {
            key[a] = 0xFFFFFFFFu;              /* absent: the default */
            continue;
        }
        f = nvb_format(at->fmt);
        if (f == GPU_FMT_UNKNOWN || !at->stride) {
            static unsigned seen[256];
            if (nenv("BUFFY_NATIVE_LOG") && seen[at->fmt & 0xFF]++ == 0)
                fprintf(stderr, "[NATIVE] vertex format %02X (attribute %d, stride %u) needs the CPU\n", at->fmt, a, at->stride);
            return 0;
        }
        /* the stream: attributes with this stride within one stride of each other */
        for (i = 0; i < nstream; i++)
            if (sstride[i] == at->stride && at->va >= base[i] && at->va < base[i] + at->stride)
                break;
        if (i == nstream) {
            int j;
            if (nstream >= 14)
                return 0;
            base[i] = at->va;
            sstride[i] = at->stride;
            /* an earlier attribute of the same stream may start lower */
            for (j = 0; j < a; j++)
                if (key[j] != 0xFFFFFFFFu && d->attr[j].stride == at->stride
                        && d->attr[j].va < base[i] && at->va - d->attr[j].va < at->stride)
                    base[i] = d->attr[j].va;
            nstream++;
        }
        key[a] = (uint32_t)i << 24 | ((at->va - base[i]) & 0xFFFF) << 8 | (uint32_t)f;
    }
    /* offsets relative to their stream's base (bases may have moved down) */
    for (a = 0; a < 16; a++)
        if (key[a] != 0xFFFFFFFFu) {
            int s = (int)(key[a] >> 24);
            key[a] = (uint32_t)s << 24 | ((d->attr[a].va - base[s]) & 0xFFFF) << 8 | (key[a] & 0xFF);
            if (d->attr[a].va - base[s] >= sstride[s])
                return 0;
        }
    key[16] = mask;
    for (i = 0; i < nstream; i++) {
        NVbRepack rp;
        int odd = (sstride[i] & 3) != 0 || (base[i] & 3) != 0;
        for (a = 0; a < 16; a++)
            if (key[a] != 0xFFFFFFFFu && (int)(key[a] >> 24) == i && (((key[a] >> 8) & 3) || (d->attr[a].fmt & 0xFF) == 0x31))
                odd = 1;
        if (odd) {
            memset(&rp, 0, sizeof rp);
            for (a = 0; a < 16; a++)
                if (key[a] != 0xFFFFFFFFu && (int)(key[a] >> 24) == i) {
                    uint32_t src = (key[a] >> 8) & 0xFFFF;
                    rp.at[rp.n].src = (uint16_t)src;
                    rp.at[rp.n].dst = (uint16_t)rp.dst_stride;
                    rp.at[rp.n].fmt = (uint16_t)(d->attr[a].fmt & 0xFF);
                    rp.at[rp.n].size = (uint16_t)nvb_size(d->attr[a].fmt);
                    key[a] = (uint32_t)i << 24 | rp.dst_stride << 8 | (key[a] & 0xFF);
                    rp.dst_stride += (d->attr[a].fmt & 0xFF) == 0x31 ? 8 : (rp.at[rp.n].size + 3) & ~3u;
                    rp.n++;
                }
        }
        bufs[i] = nvb_stream(base[i], sstride[i], (vmax + 1) * sstride[i], d->scratch == 1 || (d->scratch == 2 && base[i] == d->attr[0].va),
                             odd ? &rp : NULL, !d->index_va, &offs[i]);
        if (!bufs[i])
            return 0;
        strides[i] = odd ? rp.dst_stride : sstride[i];
    }
    /* the input layout for this arrangement */
    {
        static int last;
        if (last < s_nil_count && !memcmp(s_nil[last].key, key, sizeof key))
            il = s_nil[last].il;
        for (i = 0; !il && i < s_nil_count; i++)
            if (!memcmp(s_nil[i].key, key, sizeof key)) { il = s_nil[i].il; last = i; }
    }
    if (!il) {
        GpuLayoutElement e[16];
        for (a = 0; a < 16; a++) {
            e[a].location = (uint32_t)a;
            if (key[a] == 0xFFFFFFFFu) {
                e[a].format = GPU_FMT_R32G32B32A32_FLOAT;
                e[a].slot = 15;
                e[a].offset = (uint32_t)(a * 16);
                e[a].per_instance = 1;
            } else {
                e[a].format = (GpuFormat)(key[a] & 0xFF);
                e[a].slot = key[a] >> 24;
                e[a].offset = (key[a] >> 8) & 0xFFFF;
                e[a].per_instance = 0;
            }
        }
        if (!(il = gpu_layout_create(e, 16, sig))) {
            static unsigned n;
            if (n++ < 8)
                fprintf(stderr, "[NATIVE] no input layout for these attributes: the CPU unpacks them\n");
            return 0;
        }
        if (s_nil_count < NIL_CACHE) {
            memcpy(s_nil[s_nil_count].key, key, sizeof key);
            s_nil[s_nil_count].il = il;
            s_nil_count++;
        }
    }
    if (!s_ndefaults) {
        float def[16][4];
        memset(def, 0, sizeof def);
        for (a = 0; a < 16; a++) def[a][3] = 1.0f;
        def[3][0] = def[3][1] = def[3][2] = 1.0f;          /* colours: white */
        def[4][0] = def[4][1] = def[4][2] = 1.0f;
        if (!(s_ndefaults = gpu_buffer_create(sizeof def, GPU_BIND_VERTEX, GPU_USAGE_IMMUTABLE, def)))
            return 0;
    }
    gpu_set_layout(il);
    gpu_set_vertex_buffers(0, (uint32_t)nstream, bufs, strides, offs);
    {
        uint32_t st16 = 0, of16 = 0;
        gpu_set_vertex_buffers(15, 1, &s_ndefaults, &st16, &of16);
    }
    s_nb_il = il;
    for (i = 0; i < 4; i++) {
        s_nb_vb[i] = i < nstream ? bufs[i] : NULL;
        s_nb_stride[i] = i < nstream ? strides[i] : 0;
        s_nb_offs[i] = i < nstream ? offs[i] : 0;
    }
    return 1;
}

/* The native draws' own constant buffers: dynamic, rewritten with a discard
 * whenever they change (not the emulated renderer's shared DEFAULT buffers
 * updated in place). */
static GpuBuffer *s_ncb_ps, *s_ncb_vs;
/* The native draws' own rings: unpacked vertices (GpuIn) and indices. */
static GpuBuffer *s_nvsvb, *s_nib;

static GpuBuffer *ncb_write(GpuBuffer **buf, const void *data, uint32_t bytes)
{
    void *m;
    if (!*buf && !(*buf = gpu_buffer_create(bytes, GPU_BIND_CONSTANT, GPU_USAGE_DYNAMIC, NULL)))
        return NULL;
    if (!(m = gpu_buffer_map(*buf, GPU_MAP_DISCARD)))
        return *buf;
    memcpy(m, data, bytes);
    gpu_buffer_unmap(*buf);
    return *buf;
}

/* ── frame interpolation ──────────────────────────────────────────────────
 *
 * The game's logic runs 60 steps a second; above that the display gets a
 * frame in between each pair: every draw into the main picture is recorded
 * as it happens (its pipeline state, the slices of the shared vertex/index
 * rings it used -- copied, the rings wrap -- and its constants), and at the
 * present the frame is drawn again into a picture of its own with each
 * draw's vertex-shader constants (its matrices, bones included) halfway
 * between the previous frame's matching draw and this one's. A draw matches
 * by its programs, vertex and index data and count, in order; one without a
 * match, or whose constants jumped (a camera cut, a teleport), is drawn as it
 * is. Draws into other targets (the reflection, shadows) are not replayed:
 * the replay samples what they hold. */
typedef struct {
    uint8_t kind;                  /* 0 a draw, 1 a clear */
    uint8_t has_dsv, instanced;
    /* the match key */
    uint32_t key_va, key_idx, key_n, key_prim;
    void *key_vs, *key_ps;
    /* the pipeline (buffers, textures and samplers referenced; the rest cached for good) */
    GpuLayout *il;
    GpuBuffer *vb[4];
    uint32_t stride[4], offs[4];
    GpuTopology topo;
    GpuShader *vs, *ps;
    GpuTexture *srv[8];
    GpuSampler *smp[4];
    GpuBlendState *bs;
    GpuDepthState *dss;
    uint32_t sref;
    GpuRasterState *rs;
    GpuViewport vp;
    uint32_t nidx, ib_first;
    int32_t base;
    uint32_t k_at;                 /* into the frame's constants */
    /* a clear */
    uint32_t cflags;
    float ccol[4], cz;
    uint8_t cs;
} NRec;

#define NREC_KFLOATS (VS_CONSTS * 4)
#define NREC_OK(x) (isfinite(x) && fabsf(x) < 1e10f)   /* (unused constants hold garbage) */
#define NREC_PFLOATS 128
#define NREC_VB_VERTS (256u * 1024u)       /* GpuIn each (256 bytes): 64 MB */
#define NREC_IB_IDX   (4u * 1024u * 1024u)

typedef struct {
    NRec *r;
    int n, cap;
    float *k;                       /* NREC_KFLOATS + NREC_PFLOATS a draw */
    int kn, kcap;
    GpuBuffer *ib;                  /* the index copies' buffer (s_ribs) */
} NFrame;

static NFrame s_ncur, s_nprev;
/* The presenter's job (the port's presenter thread, buffy_native.c): this
 * frame, records and all, and the last one's keys and constants -- handed
 * over at the frame's end while the game goes on to record the next. The
 * record buffers alternate, so the next frame's copies never land in what
 * the presenter still draws from. */
static NFrame s_jcur, s_jprev;
static int s_job_ok;
static int s_interp_on;
static GpuTexture *s_interp_main;
static const float *s_rec_k;        /* this draw's vertex constants (the k[] draw_one uploads) */
static GpuBuffer *s_rvbs[2], *s_ribs[2], *s_icb_vs, *s_icb_ps;
static int s_rpar;                  /* which of the two record buffers this frame copies into */
#define s_rvb s_rvbs[s_rpar]
#define s_rib s_ribs[s_rpar]
/* The frame in between's constants, every draw's at once: one buffer each
 * for the vertex and pixel shaders, written with a single map a frame and
 * bound a draw's slice at a time (Direct3D 11.1 offsets). Rewriting a small
 * buffer before each draw instead -- two maps a draw, ~2,200 in the pause
 * menu -- took 11-12 ms of the 16.7 ms frame. */
#define NREC_VS_SLOT 208                  /* constants a draw (VS_CONSTS rounded up to 16) */
#define NREC_PS_SLOT 32                   /* NREC_PFLOATS / 4, a multiple of 16 */
static GpuBuffer *s_ibig_vs, *s_ibig_ps;
static int s_ibig_cap;                    /* draws the two buffers hold */

static int ibig_reserve(int draws)
{
    if (draws <= s_ibig_cap)
        return 1;
    if (s_ibig_vs) gpu_buffer_release(s_ibig_vs);
    if (s_ibig_ps) gpu_buffer_release(s_ibig_ps);
    s_ibig_vs = s_ibig_ps = NULL;
    s_ibig_cap = 0;
    draws = (draws + 511) & ~511;
    s_ibig_vs = gpu_buffer_create((uint32_t)draws * NREC_VS_SLOT * 16u, GPU_BIND_CONSTANT, GPU_USAGE_DYNAMIC, NULL);
    s_ibig_ps = gpu_buffer_create((uint32_t)draws * NREC_PS_SLOT * 16u, GPU_BIND_CONSTANT, GPU_USAGE_DYNAMIC, NULL);
    if (!s_ibig_vs || !s_ibig_ps)
        return 0;
    s_ibig_cap = draws;
    return 1;
}
static uint32_t s_rvb_pos, s_rib_pos;
static int s_rec_full;
static GpuTexture *s_itex, *s_iztex;     /* the frame in between: colour (also sampled), depth */
static uint32_t s_iw, s_ih;
static GpuFormat s_ifmt;

/* The port: interpolation on or off, and this frame's main picture. */
void nv2a_native_interp_setup(int on, GpuTexture *main)
{
    s_interp_on = on;
    s_interp_main = main;
}

static NRec *nrec_new(NFrame *f)
{
    if (f->n == f->cap) {
        int c = f->cap ? f->cap * 2 : 1024;
        NRec *r = (NRec *)realloc(f->r, (size_t)c * sizeof(NRec));
        if (!r)
            return NULL;
        f->r = r;
        f->cap = c;
    }
    memset(&f->r[f->n], 0, sizeof(NRec));
    return &f->r[f->n++];
}

static float *nrec_consts(NFrame *f, uint32_t *at)
{
    int need = NREC_KFLOATS + NREC_PFLOATS;
    if (f->kn + need > f->kcap) {
        int c = f->kcap ? f->kcap * 2 : need * 1024;
        float *k;
        while (c < f->kn + need)
            c *= 2;
        if (!(k = (float *)realloc(f->k, (size_t)c * sizeof(float))))
            return NULL;
        f->k = k;
        f->kcap = c;
    }
    *at = (uint32_t)f->kn;
    f->kn += need;
    return f->k + *at;
}

static int nrec_on(void) { return s_interp_on; }

static int nrec_buffers(void)
{
    if (s_rvb && s_rib)
        return 1;
    if (!s_rvb)
        s_rvb = gpu_buffer_create(NREC_VB_VERTS * (uint32_t)sizeof(GpuIn), GPU_BIND_VERTEX, GPU_USAGE_DEFAULT, NULL);
    if (!s_rib)
        s_rib = gpu_buffer_create(NREC_IB_IDX * 4, GPU_BIND_INDEX, GPU_USAGE_DEFAULT, NULL);
    return s_rvb && s_rib;
}

/* What draw_one bound, for the record (the draw's own view of its pipeline). */
static GpuShader *s_nb_vs, *s_nb_ps;
static GpuTexture *s_nb_tex[8];
static GpuSampler *s_nb_smp[4];
static GpuViewport s_nb_vp;

/* From draw_one, just before its draw: record it if it goes to the main picture. */
static void nrec_draw(const NativeDraw *d, GpuTexture *rt, GpuTexture *ds, const float *pcb,
                      int gpu_vb, uint32_t vb_first, uint32_t nv, uint32_t ib_first, uint32_t nidx, GpuTopology topo)
{
    NRec *r;
    float *k;
    uint32_t at;
    int j;
    if (!s_interp_on || rt != s_interp_main || s_rec_full || !s_rec_k || !nrec_buffers())
        return;
    if ((!gpu_vb && s_rvb_pos + nv > NREC_VB_VERTS) || s_rib_pos + nidx > NREC_IB_IDX) {
        s_rec_full = 1;                               /* (a frame too big: shown without its in-between) */
        return;
    }
    if (!(r = nrec_new(&s_ncur)) || !(k = nrec_consts(&s_ncur, &at))) {
        s_rec_full = 1;
        return;
    }
    r->kind = 0;
    r->key_va = d->attr[0].va;
    r->key_idx = d->index_va;
    r->key_n = d->count;
    r->key_prim = d->prim;
    r->il = s_nb_il;
    for (j = 0; j < 4; j++) {
        r->vb[j] = s_nb_vb[j];
        r->stride[j] = s_nb_stride[j];
        r->offs[j] = s_nb_offs[j];
        if (r->vb[j]) gpu_buffer_addref(r->vb[j]);
    }
    r->topo = topo;
    r->vs = s_nb_vs;
    r->ps = s_nb_ps;
    r->key_vs = r->vs;
    r->key_ps = r->ps;
    for (j = 0; j < 8; j++)
        if ((r->srv[j] = s_nb_tex[j]) != NULL) gpu_texture_addref(r->srv[j]);
    for (j = 0; j < 4; j++)
        if ((r->smp[j] = s_nb_smp[j]) != NULL) gpu_sampler_addref(r->smp[j]);
    r->bs = s_nb_bs;
    r->dss = s_nb_dss;
    r->sref = s_nb_sref;
    r->rs = s_nb_rs;
    r->vp = s_nb_vp;
    r->has_dsv = ds != NULL;
    r->nidx = nidx;
    r->instanced = (uint8_t)gpu_vb;
    /* the ring slices, copied (the rings wrap within a frame) */
    if (!gpu_vb) {
        gpu_buffer_copy(s_rvb, s_rvb_pos * (uint32_t)sizeof(GpuIn), s_nvsvb, vb_first * (uint32_t)sizeof(GpuIn),
                        nv * (uint32_t)sizeof(GpuIn));
        if (r->vb[0])
            gpu_buffer_release(r->vb[0]);
        r->vb[0] = s_rvb;
        gpu_buffer_addref(s_rvb);
        r->offs[0] = 0;
        r->base = (int32_t)s_rvb_pos;
        s_rvb_pos += nv;
    }
    gpu_buffer_copy(s_rib, s_rib_pos * 4, s_nib, ib_first * 4, nidx * 4);
    s_ncur.ib = s_rib;
    r->ib_first = s_rib_pos;
    s_rib_pos += nidx;
    memcpy(k, s_rec_k, NREC_KFLOATS * sizeof(float));
    memcpy(k + NREC_KFLOATS, pcb, NREC_PFLOATS * sizeof(float));
    r->k_at = at;
}

/* The port's clears of the main picture. */
void nv2a_native_interp_clear(GpuTexture *rt, unsigned flags, const float c[4], float z, uint8_t stencil)
{
    NRec *r;
    if (!s_interp_on || rt != s_interp_main || s_rec_full || !(r = nrec_new(&s_ncur)))
        return;
    r->kind = 1;
    r->cflags = flags;
    memcpy(r->ccol, c, sizeof r->ccol);
    r->cz = z;
    r->cs = stencil;
}

/* A record's references: the buffers, textures and samplers it holds. */
static void nrec_unref(NRec *r)
{
    int j;
    for (j = 0; j < 4; j++) if (r->vb[j]) { gpu_buffer_release(r->vb[j]); r->vb[j] = NULL; }
    for (j = 0; j < 8; j++) if (r->srv[j]) { gpu_texture_release(r->srv[j]); r->srv[j] = NULL; }
    for (j = 0; j < 4; j++) if (r->smp[j]) { gpu_sampler_release(r->smp[j]); r->smp[j] = NULL; }
}

static void nrec_release(NFrame *f)
{
    int i;
    for (i = 0; i < f->n; i++)
        if (!f->r[i].kind)
            nrec_unref(&f->r[i]);
}

/* After the present: this frame becomes the previous one (keys and constants). */
void nv2a_native_interp_frame_end(void)
{
    NFrame t;
    nrec_release(&s_nprev);
    /* the previous frame keeps only what matching needs: its COM objects go */
    t = s_nprev;
    s_nprev = s_ncur;
    s_ncur = t;
    s_ncur.n = 0;
    s_ncur.kn = 0;
    s_ncur.ib = NULL;
    {
        int i;
        for (i = 0; i < s_nprev.n; i++) {
            NRec *r = &s_nprev.r[i];
            if (r->kind)
                continue;
            /* (the keys are compared as values from here on) */
            nrec_unref(r);
        }
    }
    s_rvb_pos = 0;
    s_rib_pos = 0;
    s_rec_full = 0;
}

static int interp_targets(GpuTexture *like)
{
    GpuTextureDesc td;
    gpu_texture_desc(like, &td);
    if (s_itex && s_iw == td.width && s_ih == td.height && s_ifmt == td.format)
        return 1;
    if (s_itex) { gpu_texture_release(s_itex); s_itex = NULL; }
    if (s_iztex) { gpu_texture_release(s_iztex); s_iztex = NULL; }
    td.mips = 1;
    td.flags = GPU_TEX_TARGET | GPU_TEX_SAMPLED;
    if (!(s_itex = gpu_texture_create(&td, NULL)))
        return 0;
    td.format = GPU_FMT_D24S8;
    td.flags = GPU_TEX_DEPTH;
    s_iztex = gpu_texture_create(&td, NULL);
    s_iw = td.width;
    s_ih = td.height;
    gpu_texture_desc(like, &td);
    s_ifmt = td.format;
    return 1;
}

/* key equality */
static int nrec_same(const NRec *a, const NRec *b)
{
    return a->kind == 0 && b->kind == 0 && a->key_va == b->key_va && a->key_idx == b->key_idx && a->key_n == b->key_n
           && a->key_prim == b->key_prim && a->key_vs == b->key_vs && a->key_ps == b->key_ps;
}

/* The frame in between (t: 0 the previous frame, 1 this one), drawn into a
 * picture of the main one's size; 0 when there is nothing to draw. */
static int interp_render_frames(NFrame *cur, NFrame *prev, float t, GpuTexture *main_tex, GpuTexture **out_tex)
{
    int i, blended = 0, drawn = 0, cuts = 0, *used;
    float *kb;
    if (!s_interp_on || s_rec_full || !cur->n || !prev->n || !main_tex || !interp_targets(main_tex))
        return 0;
    if (!(kb = (float *)malloc((NREC_KFLOATS) * sizeof(float))))
        return 0;
    if (!(used = (int *)calloc((size_t)prev->n, sizeof(int)))) {
        free(kb);
        return 0;
    }

    {
        /* the picture starts as this frame's does (its first clear follows) */
        float black[4] = { 0, 0, 0, 1 };
        gpu_clear_target(s_itex, black);
        if (s_iztex)
            gpu_clear_depth(s_iztex, GPU_CLEAR_DEPTH | GPU_CLEAR_STENCIL, 1.0f, 0);
    }
    if (ibig_reserve(cur->n)) {
        /* 1: every draw's constants, blended where the draw matches one of the
         * last frame's, into the two big buffers (one map each) */
        struct { void *pData; } mv = { NULL }, mp = { NULL };
        int pj = 0, ok = 1, still = cur->n == prev->n;   /* nothing moved (a paused game) */
        if (!(mv.pData = gpu_buffer_map(s_ibig_vs, GPU_MAP_DISCARD)))
            ok = 0;
        else if (!(mp.pData = gpu_buffer_map(s_ibig_ps, GPU_MAP_DISCARD))) {
            gpu_buffer_unmap(s_ibig_vs);
            ok = 0;
        }
        if (!ok) {
            free(kb);
            free(used);
            return 0;
        }
        for (i = 0; i < cur->n; i++) {
            NRec *r = &cur->r[i];
            const float *kc = cur->k + r->k_at;
            float *dst = (float *)mv.pData + (size_t)i * NREC_VS_SLOT * 4;
            int j, m = -1;
            if (r->kind == 1)
                continue;
            memcpy((float *)mp.pData + (size_t)i * NREC_PS_SLOT * 4, kc + NREC_KFLOATS, NREC_PFLOATS * sizeof(float));
            for (j = pj; j < prev->n; j++)
                if (!used[j] && nrec_same(r, &prev->r[j])) { m = j; break; }
            if (m < 0)
                for (j = 0; j < pj && j < prev->n; j++)
                    if (!used[j] && nrec_same(r, &prev->r[j])) { m = j; break; }
            if (m >= 0) {
                /* blended and measured in one pass; a jump (the draw moved
                 * too far to be the same motion) is drawn as it is */
                const float *kp = prev->k + prev->r[m].k_at;
                float diff = 0, mag = 0;
                used[m] = 1;
                pj = m + 1;
                if (!memcmp(kc, kp, NREC_KFLOATS * sizeof(float))) {
                    /* unchanged: nothing to blend */
                    memcpy(dst, kc, NREC_KFLOATS * sizeof(float));
                    blended++;
                    continue;
                }
                for (j = 0; j < NREC_KFLOATS; j++) {
                    float c = kc[j], p = kp[j];
                    /* (one compare: false for NaN and infinity too) */
                    if (fabsf(c) < 1e10f && fabsf(p) < 1e10f) {
                        float d = c - p;
                        diff += fabsf(d);
                        mag += fabsf(c);
                        dst[j] = p + d * t;
                    } else {
                        dst[j] = c;
                    }
                }
                if (diff != 0.0f)
                    still = 0;
                if (diff <= 0.25f * mag + 1e-6f) {
                    blended++;
                } else {
                    memcpy(dst, kc, NREC_KFLOATS * sizeof(float));
                    cuts++;
                }
            } else {
                memcpy(dst, kc, NREC_KFLOATS * sizeof(float));
                still = 0;
            }
        }
        gpu_buffer_unmap(s_ibig_vs);
        gpu_buffer_unmap(s_ibig_ps);
        if (still) {
            /* every draw where it was: the frame in between is this one (the
             * pause menu, a still screen) -- copied, not drawn again */
            gpu_texture_copy(s_itex, main_tex);
            free(kb);
            free(used);
            *out_tex = s_itex;
            return 1;
        }
        /* 2: the draws, each with its slice of the two */
        for (i = 0; i < cur->n; i++) {
            NRec *r = &cur->r[i];
            uint32_t vfirst = (uint32_t)i * NREC_VS_SLOT, pfirst = (uint32_t)i * NREC_PS_SLOT;
            if (r->kind == 1) {
                if (r->cflags & 0xF0)
                    gpu_clear_target(s_itex, r->ccol);
                if ((r->cflags & 3) && s_iztex)
                    gpu_clear_depth(s_iztex, ((r->cflags & 1) ? GPU_CLEAR_DEPTH : 0) | ((r->cflags & 2) ? GPU_CLEAR_STENCIL : 0),
                                    r->cz, r->cs);
                continue;
            }
            gpu_set_targets(s_itex, r->has_dsv ? s_iztex : NULL);
            gpu_set_viewport(&r->vp);
            gpu_set_raster(r->rs);
            gpu_set_blend(r->bs);
            gpu_set_depth(r->dss, r->sref);
            gpu_set_layout(r->il);
            gpu_set_vertex_buffers(0, 4, r->vb, r->stride, r->offs);
            gpu_set_index_buffer(cur->ib);
            gpu_set_topology(r->topo);
            gpu_set_shaders(r->vs, r->ps);
            gpu_set_cbuffer(GPU_VS, 1, s_ibig_vs, vfirst, NREC_VS_SLOT);
            gpu_set_cbuffer(GPU_PS, 0, s_ibig_ps, pfirst, NREC_PS_SLOT);
            gpu_set_textures(0, 8, r->srv);
            gpu_set_samplers(0, 4, r->smp);
            if (r->instanced)
                gpu_draw_indexed_instanced(r->nidx, 1, r->ib_first, 0);
            else
                gpu_draw_indexed(r->nidx, r->ib_first, r->base);
            drawn++;
        }
    }
    {
        GpuTexture *none[8] = { 0 };
        gpu_set_textures(0, 8, none);
        gpu_set_targets(NULL, NULL);
    }
    free(kb);
    free(used);
    if (nenv("BUFFY_INTERP_LOG")) {
        static DWORD last;
        static int frames;
        frames++;
        if (GetTickCount() - last > 2000) {
            fprintf(stderr, "[INTERP] %d draws: %d blended, %d jumped (drawn as they are), %d unmatched; %.1f game frames a second\n",
                    drawn, blended, cuts, drawn - blended - cuts, last ? frames * 1000.0 / (GetTickCount() - last) : 0.0);
            last = GetTickCount();
            frames = 0;
        }
    }
    if (cuts > drawn / 2)
        return 0;                                        /* a cut: no frame in between */
    *out_tex = s_itex;
    return drawn > 0;
}

int nv2a_native_interp_render(float t, GpuTexture *main_tex, GpuTexture **out_tex)
{
    return interp_render_frames(&s_ncur, &s_nprev, t, main_tex, out_tex);
}

/* The game thread, at its frame's end, the presenter idle (its last job
 * done): this frame becomes the presenter's job -- its textures made
 * readable, as the presenter samples them as they are -- and recording goes
 * on into the other record buffers. Instead of nv2a_native_interp_frame_end. */
void nv2a_native_interp_handoff(void)
{
    NFrame t;
    int i, j;
    nrec_release(&s_jcur);                       /* (the last job's: keys and constants kept) */
    t = s_jprev;
    s_jprev = s_jcur;
    s_jcur = s_ncur;
    s_ncur = t;
    s_ncur.n = 0;
    s_ncur.kn = 0;
    s_ncur.ib = NULL;
    s_job_ok = !s_rec_full && s_jcur.n && s_jprev.n && s_jcur.ib;
    for (i = 0; i < s_jcur.n; i++)
        if (!s_jcur.r[i].kind)
            for (j = 0; j < 8; j++)
                if (s_jcur.r[i].srv[j])
                    gpu_texture_prepare_sample(s_jcur.r[i].srv[j]);
    s_rpar ^= 1;
    s_rvb_pos = 0;
    s_rib_pos = 0;
    s_rec_full = 0;
}

/* The presenter: the job's frame in between at t (0 the last frame, 1 this). */
int nv2a_native_interp_render_job(float t, GpuTexture *main_tex, GpuTexture **out_tex)
{
    int ok;
    if (!s_job_ok)
        return 0;
    gpu_set_sample_only(1);                      /* (the game's textures: as the game left them) */
    ok = interp_render_frames(&s_jcur, &s_jprev, t, main_tex, out_tex);
    gpu_set_sample_only(0);
    return ok;
}

static int s_ntrace_gpu_vb;
static uint32_t s_ntrace_px[2];
/* non-stalling probes: the page pixel just before / after draw BUFFY_FLASHTRACE_AT, per frame */
static ID3D11Texture2D *s_nprobe[8][2];
static uint32_t s_nprobe_frame[8];

static void nprobe_copy(GpuTexture *rt, ID3D11Texture2D **dst)
{
    ID3D11Resource *res = (ID3D11Resource *)gpu_d3d11_texture(rt);
    D3D11_TEXTURE2D_DESC td;
    D3D11_BOX b;
    if (!res) return;
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &td);
    b.left = (UINT)(0.25f * (float)td.Width); b.top = (UINT)(0.45f * (float)td.Height); b.front = 0;
    b.right = b.left + 1; b.bottom = b.top + 1; b.back = 1;
    if (!*dst) {
        td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1; td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
        ID3D11Device_CreateTexture2D(s_dev, &td, NULL, dst);
    }
    if (*dst)
        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)*dst, 0, 0, 0, 0, res, 0, &b);
}

static uint32_t nprobe_read(ID3D11Texture2D *t)
{
    D3D11_MAPPED_SUBRESOURCE mp;
    uint32_t v = 0xDEADBEEF;
    if (t && SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)t, 0, D3D11_MAP_READ, 0, &mp))) {
        v = *(const uint32_t *)mp.pData;
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)t, 0);
    }
    return v;
}
static uint32_t s_ntrace_vb[16];               /* the last draw read the game's buffers on the GPU */

/* debug (BUFFY_FLASHTRACE): one pixel of the target, read back now */
static uint32_t ntrace_pixel(GpuTexture *rt, float u, float v)
{
    ID3D11Resource *res = (ID3D11Resource *)gpu_d3d11_texture(rt);
    ID3D11Texture2D *st = NULL;
    D3D11_TEXTURE2D_DESC td;
    D3D11_BOX b;
    uint32_t px = 0xDEADBEEF;
    if (!res) return px;
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &td);
    b.left = (UINT)(u * (float)td.Width); b.top = (UINT)(v * (float)td.Height); b.front = 0;
    b.right = b.left + 1; b.bottom = b.top + 1; b.back = 1;
    td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1; td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &st))) {
        D3D11_MAPPED_SUBRESOURCE mp;
        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)st, 0, 0, 0, 0, res, 0, &b);
        if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &mp))) {
            px = *(const uint32_t *)mp.pData;
            ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)st, 0);
        }
        ID3D11Texture2D_Release(st);
    }
    return px;
}

/* The smallest and largest of n 16-bit indices. */
static void nidx_range(const uint16_t *p, uint32_t n, uint32_t *lo, uint32_t *hi)
{
    uint32_t i = 0, a = 0xFFFF, b = 0;
#if defined(_M_X64) || defined(__SSE2__)
    if (n >= 16) {
        const __m128i flip = _mm_set1_epi16((short)0x8000);     /* (SSE2 compares signed) */
        __m128i mn = _mm_set1_epi16(0x7FFF), mx = flip;
        int16_t t[8], k;
        for (; i + 8 <= n; i += 8) {
            __m128i v = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(p + i)), flip);
            mn = _mm_min_epi16(mn, v);
            mx = _mm_max_epi16(mx, v);
        }
        _mm_storeu_si128((__m128i *)t, _mm_xor_si128(mn, flip));
        for (k = 0; k < 8; k++) if ((uint16_t)t[k] < a) a = (uint16_t)t[k];
        _mm_storeu_si128((__m128i *)t, _mm_xor_si128(mx, flip));
        for (k = 0; k < 8; k++) if ((uint16_t)t[k] > b) b = (uint16_t)t[k];
    }
#endif
    for (; i < n; i++) {
        if (p[i] < a) a = p[i];
        if (p[i] > b) b = p[i];
    }
    *lo = a;
    *hi = b;
}

/* The title's own indices, 16 bits each, in a ring; and the pattern that
 * makes two triangles of every four vertices (quads; a fan of four). */
#define NIB16_N (1u << 20)
#define NQUADS  4096u
static GpuBuffer *s_nib16, *s_nquads;
static uint32_t s_nib16_pos;

static int nib16_put(const uint16_t *idx, uint32_t n, uint32_t *first)
{
    GpuMap how = GPU_MAP_NO_OVERWRITE;
    uint16_t *m;
    if (n > NIB16_N / 4)
        return 0;
    if (!s_nib16 && !(s_nib16 = gpu_buffer_create(NIB16_N * 2, GPU_BIND_INDEX, GPU_USAGE_DYNAMIC, NULL)))
        return 0;
    if (s_nib16_pos + n > NIB16_N) { s_nib16_pos = 0; how = GPU_MAP_DISCARD; }
    if (!(m = (uint16_t *)gpu_buffer_map(s_nib16, how)))
        return 0;
    memcpy(m + s_nib16_pos, idx, (size_t)n * 2);
    gpu_buffer_unmap(s_nib16);
    *first = s_nib16_pos;
    s_nib16_pos += n;
    return 1;
}

static int nquads_ready(void)
{
    if (!s_nquads) {
        uint16_t *q = (uint16_t *)malloc(NQUADS * 12);
        uint32_t i;
        for (i = 0; q && i < NQUADS; i++) {
            uint16_t v = (uint16_t)(i * 4), *o = q + i * 6;
            o[0] = v; o[1] = v + 1; o[2] = v + 2; o[3] = v; o[4] = v + 2; o[5] = v + 3;
        }
        if (q)
            s_nquads = gpu_buffer_create(NQUADS * 12, GPU_BIND_INDEX, GPU_USAGE_IMMUTABLE, q);
        free(q);
    }
    return s_nquads != NULL;
}

/* A draw's vertices unpacked on the CPU (float4 x 16 a vertex), appended to a ring: formats the GPU cannot read. */
static int nvs_unpack(const NativeDraw *d, uint32_t vmin, uint32_t vmax, uint32_t *first)
{
    uint32_t i, nv = vmax - vmin + 1;
    GpuMap how = GPU_MAP_NO_OVERWRITE;
    GpuIn *m;
    if (nv > GPU_MAX_VERTS)
        return 0;
    if (!s_nvsvb && !(s_nvsvb = gpu_buffer_create(sizeof(GpuIn) * GPU_MAX_VERTS, GPU_BIND_VERTEX, GPU_USAGE_DYNAMIC, NULL)))
        return 0;
    if (s_nvb_pos + nv > GPU_MAX_VERTS) { s_nvb_pos = 0; how = GPU_MAP_DISCARD; }
    if (!(m = (GpuIn *)gpu_buffer_map(s_nvsvb, how)))
        return 0;
    m += s_nvb_pos;
    for (i = vmin; i <= vmax; i++, m++) {
        GpuIn g;
        int a;
        for (a = 0; a < 16; a++)
            if (!ndraw_fetch(&d->attr[a], i, g.a[a])) {
                g.a[a][0] = g.a[a][1] = g.a[a][2] = a == 3 || a == 4 ? 1.0f : 0.0f;   /* colours: white */
                g.a[a][3] = 1.0f;
            }
        *m = g;
    }
    gpu_buffer_unmap(s_nvsvb);
    *first = s_nvb_pos;
    s_nvb_pos += nv;
    return 1;
}

/* Any primitive as a list of triangles, lines or points, in the 32-bit index ring. Vertex k is idx[k] - sub, or k. */
static uint32_t nib_list(const NativeDraw *d, const uint16_t *idx, uint32_t sub, uint32_t *first, GpuTopology *topo)
{
    uint32_t i, n = d->count, nidx = 0;
    GpuMap how = GPU_MAP_NO_OVERWRITE;
    void *map;
    *topo = GPU_TOPO_TRIANGLES;
    if (!s_gi && !(s_gi = (uint32_t *)malloc(sizeof(uint32_t) * GPU_MAX_IDX))) return 0;
    if (!s_nib && !(s_nib = gpu_buffer_create(sizeof(uint32_t) * GPU_MAX_IDX, GPU_BIND_INDEX, GPU_USAGE_DYNAMIC, NULL))) return 0;
#define V(k) (idx ? (uint32_t)idx[k] - sub : (uint32_t)(k))
#define PUT(v) do { if (nidx < GPU_MAX_IDX) s_gi[nidx++] = (v); } while (0)
    switch (d->prim) {
    case 1: *topo = GPU_TOPO_POINTS; for (i = 0; i < n; i++) PUT(V(i)); break;
    case 2: *topo = GPU_TOPO_LINES; for (i = 0; i + 1 < n; i += 2) { PUT(V(i)); PUT(V(i + 1)); } break;
    case 3: case 4:
        *topo = GPU_TOPO_LINES;
        for (i = 0; i + 1 < n; i++) { PUT(V(i)); PUT(V(i + 1)); }
        if (d->prim == 3 && n > 2) { PUT(V(n - 1)); PUT(V(0)); }
        break;
    case 5: for (i = 0; i + 2 < n; i += 3) { PUT(V(i)); PUT(V(i + 1)); PUT(V(i + 2)); } break;
    case 6:
        for (i = 0; i + 2 < n; i++) {
            if (i & 1) { PUT(V(i + 1)); PUT(V(i)); PUT(V(i + 2)); }
            else       { PUT(V(i)); PUT(V(i + 1)); PUT(V(i + 2)); }
        }
        break;
    case 7: case 10: for (i = 1; i + 1 < n; i++) { PUT(V(0)); PUT(V(i)); PUT(V(i + 1)); } break;
    case 8:
        for (i = 0; i + 3 < n; i += 4) {
            PUT(V(i)); PUT(V(i + 1)); PUT(V(i + 2));
            PUT(V(i)); PUT(V(i + 2)); PUT(V(i + 3));
        }
        break;
    case 9:
        for (i = 0; i + 3 < n; i += 2) {
            PUT(V(i)); PUT(V(i + 1)); PUT(V(i + 3));
            PUT(V(i)); PUT(V(i + 3)); PUT(V(i + 2));
        }
        break;
    default: return 0;
    }
#undef V
#undef PUT
    if (!nidx) return 0;
    if (s_nib_pos + nidx > GPU_MAX_IDX) { s_nib_pos = 0; how = GPU_MAP_DISCARD; }
    if (!(map = gpu_buffer_map(s_nib, how)))
        return 0;
    memcpy((uint32_t *)map + s_nib_pos, s_gi, nidx * 4);
    gpu_buffer_unmap(s_nib);
    *first = s_nib_pos;
    s_nib_pos += nidx;
    return nidx;
}

/* Draw into `rt` / `ds` (pw x ph pixels showing the title's sw x sh).
 * 0 if it could not (counted). */
static int nv2a_native_draw_one(const NativeDraw *d, GpuTexture *rt, GpuTexture *ds,
                                uint32_t pw, uint32_t ph, uint32_t sw, uint32_t sh)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    const uint16_t *idx = d->index_va ? (const uint16_t *)(mem + d->index_va) : NULL;
    uint32_t vmin = 0, vmax, n = d->count, i, bound = 0, cube = 0, mask = 0, vb_first = 0, ib_first = 0, nidx = 0;
    enum { IB_NONE, IB_16, IB_QUADS, IB_LIST } ib = IB_LIST;
    GpuTopology topo = GPU_TOPO_TRIANGLES;
    GpuShader *vs, *ps;
    GpuTexture *srv[8];
    GpuSampler *smp[4];
    GpuViewport vp;
    int uses_viewport = 0, gpu_vb, st, way;
    float cb[128];

    if (!n || !rt) return 0;

    /* vertices referenced */
    if (idx)
        nidx_range(idx, n, &vmin, &vmax);
    else
        vmax = n - 1;

    /* the vertex shader, and the inputs: the title's own vertices on the GPU, else unpacked here */
    gpu_vb = !nenv("BUFFY_NATIVE_CPUVB") && nvb_supported(d, &mask) && !(d->passthrough && mask);
    vs = d->passthrough == 2 ? nvs_fixed(d->tss, d->attr) : d->passthrough ? nvs_passthrough()
       : nvs_program(d->vp_start, &uses_viewport, gpu_vb ? mask : 0);
    if (!vs || !s_nlayout) { s_nstat[1]++; return 0; }
    if (gpu_vb && !nvb_bind(d, vmax, mask)) {
        gpu_vb = 0;
        if (mask && !d->passthrough)
            vs = nvs_program(d->vp_start, &uses_viewport, 0);     /* the plain variant after all */
    }
    s_nvb_stat[gpu_vb ? 0 : 1]++;
    s_ntrace_gpu_vb = gpu_vb;
    if (!gpu_vb && !nvs_unpack(d, vmin, vmax, &vb_first)) { s_nstat[2]++; return 0; }

    /* the indices: the title's own where the GPU draws that kind of primitive */
    if (gpu_vb && !nrec_on()) {
        if (d->prim == 5 || d->prim == 6) {
            topo = d->prim == 5 ? GPU_TOPO_TRIANGLES : GPU_TOPO_TRIANGLE_STRIP;
            nidx = d->prim == 5 ? n - n % 3 : n;
            if (nidx < 3)
                return 0;
            if (!idx)
                ib = IB_NONE;
            else if (nib16_put(idx, nidx, &ib_first))
                ib = IB_16;
        } else if (!idx && (d->prim == 8 ? n / 4 <= NQUADS : (d->prim == 7 || d->prim == 10) && n == 4) && nquads_ready()) {
            ib = IB_QUADS;
            nidx = n / 4 * 6;
            if (!nidx)
                return 0;
        }
    }
    if (ib == IB_LIST && !(nidx = nib_list(d, idx, gpu_vb ? 0 : vmin, &ib_first, &topo)))
        return 0;

    /* textures */
    memset(srv, 0, sizeof srv);
    memset(cb, 0, sizeof cb);
    s_tex_src_saved = s_tex_src;
    s_tex_src = s_ntex_regs;
    s_tx_3d = d->rs[NRS_ZENABLE] != 0;
    for (st = 0; st < 4; st++) {
        int mips = 0, cub = 0;
        float norm[2] = { 1.0f, 1.0f };
        GpuTexture *v = NULL;
        smp[st] = s_gsamp[0];
        if (d->tex[st].srv || d->tex[st].res || d->tex[st].data) {
            ntex_regs(st, &d->tex[st], d->tss + st * 32);
            if (d->tex[st].srv) {
                uint32_t size = *(const uint32_t *)(mem + d->tex[st].res + 0x10);
                v = d->tex[st].srv;                    /* rendered natively: no texels in memory */
                if (!(*(const uint32_t *)(mem + d->tex[st].res + 0xC) & 0xF0000000u) && size) {
                    /* linear: NV2A addresses it in texels */
                    norm[0] = 1.0f / (float)((size & 0xFFF) + 1);
                    norm[1] = 1.0f / (float)(((size >> 12) & 0xFFF) + 1);
                }
            } else
                v = gpu_texture(st, norm, &mips, &cub);
        }
        if (v) {
            srv[cub ? 4 + st : st] = v;
            if (cub) cube |= 1u << st;
            bound |= 1u << st;
            smp[st] = tx_sampler(st, mips);
        }
        cb[8 + st * 4] = norm[0];
        cb[9 + st * 4] = norm[1];
    }
    s_tex_src = s_tex_src_saved;

    /* the pixel shader */
    way = !d->rs[NRS_ALPHATEST] || (d->rs[NRS_ALPHAFUNC] & 7) == 7 ? PSV_NOTEST
        : d->samples > 1 && d->rs[NRS_ZENABLE] && !(s_ntest & 2) ? PSV_COVER : PSV_ANY;
    if (d->rs[NRS_ZENABLE] == 2 && !s_psh_wdepth && d->clip_max > d->clip_min && d->clip_min > 0.0f) {
        static int told;
        if (!told++)
            fprintf(stderr, "  [NATIVE] this title W-buffers: call nv2a_native_wdepth(1) at its start\n");
    }
    if (d->pixel_shader) {
        PsKey k;
        memset(&k, 0, sizeof k);
        for (i = 0; i < 8; i++) {
            k.cicw[i] = d->rs[NRS_PS_RGB_IN + i];
            k.cocw[i] = d->rs[NRS_PS_RGB_OUT + i];
            k.aicw[i] = d->rs[NRS_PS_ALPHA_IN + i];
            k.aocw[i] = d->rs[NRS_PS_ALPHA_OUT + i];
            gpu_argb(d->rs[NRS_PS_CONST0 + i], &cb[24 + i * 4]);
            gpu_argb(d->rs[NRS_PS_CONST1 + i], &cb[56 + i * 4]);
        }
        k.control = d->rs[NRS_PS_COMBINERS];
        k.fin0 = d->rs[NRS_PS_FINAL0];
        k.fin1 = d->rs[NRS_PS_FINAL1];
        k.stage_prog = d->rs[NRS_PSTEXTUREMODES] & 0xFFFFF;
        k.tex_bound = bound;
        k.tex_cube = cube;
        gpu_argb(d->rs[NRS_PS_FINALCONST0], &cb[88]);
        gpu_argb(d->rs[NRS_PS_FINALCONST1], &cb[92]);
        ps = nps_get(&k, way);                     /* the shared combiner cache, by its key */
    } else {
        NFfKey k;
        memset(&k, 0, sizeof k);
        for (st = 0; st < 4; st++) {
            const uint32_t *t = d->tss + st * 32;
            k.op[st][0] = t[NTS_COLOROP]; k.op[st][1] = t[NTS_COLORARG1]; k.op[st][2] = t[NTS_COLORARG2];
            k.op[st][3] = t[NTS_ALPHAOP]; k.op[st][4] = t[NTS_ALPHAARG1]; k.op[st][5] = t[NTS_ALPHAARG2];
            k.arg0[st][0] = t[NTS_COLORARG0]; k.arg0[st][1] = t[NTS_ALPHAARG0];
            if (t[NTS_COLOROP] <= 1) break;
            /* a later stage whose texture is missing but which takes one
             * ends the cascade (as the library's combiner setup has it) */
            if (st > 0 && !(bound & (1u << st))
                    && ((t[NTS_COLORARG1] & 0xF) == 2 || (t[NTS_COLORARG2] & 0xF) == 2 || (t[NTS_COLORARG0] & 0xF) == 2)) {
                k.op[st][0] = 1;
                break;
            }
        }
        k.bound = bound | cube << 4;
        gpu_argb(d->rs[NRS_TEXTUREFACTOR], &cb[24]);
        ps = nff_get(&k, way);
    }
    if (!ps) { s_nstat[3]++; return 0; }

    /* pixel constants: alpha test, fog colour */
    cb[0] = (float)(d->rs[NRS_ALPHAREF] & 0xFF);
    cb[1] = (float)(d->rs[NRS_ALPHAFUNC] & 7);
    cb[2] = d->rs[NRS_ALPHATEST] ? 1.0f : 0.0f;
    gpu_argb(d->rs[NRS_FOGCOLOR], &cb[4]);
    {
        static float last_cb[128];
        static int have;
        if (!have || memcmp(last_cb, cb, sizeof cb)) {
            memcpy(last_cb, cb, sizeof cb);
            have = 1;
            ncb_write(&s_ncb_ps, cb, sizeof cb);
        }
    }

    /* vertex constants and parameters (see vsh_generate's epilogue) */
    {
        static float k[VS_CONSTS][4], last_par[16];
        float par[16];
        memset(par, 0, sizeof par);
        par[0] = uses_viewport ? 1.0f : 0.0f;
        par[12] = s_nview[0]; par[13] = s_nview[1]; par[14] = s_nview[2];
        if (uses_viewport && s_nconst[58][0] != 0.0f)
            par[14] = 1.0f;                      /* (the 3D x scale is in the viewport's place and width, below) */
        /* W-buffering (D3DZB_USEW): depth is W mapped through the clip range, as on the NV2A (vsh_generate's epilogue) */
        if (d->rs[NRS_ZENABLE] == 2 && d->clip_min > 0.0f && d->clip_max > d->clip_min) {
            par[1] = 1.0f;
            par[2] = d->clip_min;
            par[3] = d->clip_max;
        }
        par[4] = (float)sw;
        par[5] = (float)sh;
        /* fog: D3D's table mode as the NV2A fog unit's, on the program's oFog
         * (fogf in vsh_generate: exp 0x800, exp2 0x801, else linear) */
        {
            uint32_t mode = d->rs[NRS_FOGTABLEMODE];
            float start, end, dens;
            memcpy(&start, &d->rs[NRS_FOGSTART], 4);
            memcpy(&end, &d->rs[NRS_FOGEND], 4);
            memcpy(&dens, &d->rs[NRS_FOGDENSITY], 4);
            par[6] = d->rs[NRS_FOGENABLE] ? 1.0f : 0.0f;
            if (mode == 0) {                                  /* vertex fog: oFog is the factor */
                par[7] = 9729.0f; par[8] = 1.0f; par[9] = 1.0f;
            } else if (mode == 1) {                           /* EXP */
                par[7] = 2048.0f; par[8] = 1.0f; par[9] = -dens * 1.442695f / 16.0f;
            } else if (mode == 2) {                           /* EXP2 */
                par[7] = 2049.0f; par[8] = 1.0f; par[9] = dens * sqrtf(1.442695f / 32.0f);
            } else {                                          /* LINEAR */
                float r = end - start;
                if (r == 0.0f) r = 1.0f;
                par[7] = 9729.0f; par[8] = 1.0f + end / r; par[9] = -1.0f / r;
            }
        }
        if (s_nconst_dirty || memcmp(last_par, par, sizeof par) || !s_ncb_vs) {
            memcpy(k, s_nconst, sizeof s_nconst);
            memcpy(k[192], par, sizeof par);
            memcpy(last_par, par, sizeof par);
            ncb_write(&s_ncb_vs, k, sizeof k);
            s_nconst_dirty = 0;
        }
        s_rec_k = &k[0][0];                          /* (for frame interpolation's record) */
    }

    nstate_apply(d->rs);
    gpu_set_targets(rt, ds);
    /* the title's viewport when the program applies one (c58 scale, c59
     * offset: the epilogue maps into it), else the whole surface */
    if (uses_viewport && s_nconst[58][0] != 0.0f) {
        float hx = fabsf(s_nconst[58][0]), hy = fabsf(s_nconst[58][1]);
        float sx = (float)pw / (float)sw, sy = (float)ph / (float)sh;
        vp.x = (s_nconst[59][0] - hx) * sx;
        vp.y = (s_nconst[59][1] - hy) * sy;
        vp.w = 2.0f * hx * sx;
        vp.h = 2.0f * hy * sy;
        /* a 3D picture narrower than the frame (nv2a_native_view's x3d: 4:3
         * in the middle of a wide frame): the title's viewport is a part of
         * that picture, so it moves and narrows with it -- scaling x inside a
         * small viewport instead left it at its place in the wide frame */
        vp.x = (float)pw * 0.5f + (vp.x - (float)pw * 0.5f) * s_nview[2];
        vp.w *= s_nview[2];
    } else {
        vp.x = 0; vp.y = 0;
        vp.w = (float)pw; vp.h = (float)ph;
    }
    if (s_ncrop[2] != 1.0f || s_ncrop[3] != 1.0f) {
        vp.x = (vp.x - s_ncrop[0] * (float)pw) / s_ncrop[2];
        vp.y = (vp.y - s_ncrop[1] * (float)ph) / s_ncrop[3];
        vp.w /= s_ncrop[2];
        vp.h /= s_ncrop[3];
    }
    vp.min_z = 0.0f; vp.max_z = 1.0f;
    gpu_set_viewport(&vp);
    if (!gpu_vb) {
        uint32_t stride = sizeof(GpuIn), offs = 0;
        gpu_set_layout(s_nlayout);
        gpu_set_vertex_buffers(0, 1, &s_nvsvb, &stride, &offs);
        s_nb_il = s_nlayout;
        s_nb_vb[0] = s_nvsvb; s_nb_stride[0] = stride; s_nb_offs[0] = 0;
        s_nb_vb[1] = s_nb_vb[2] = s_nb_vb[3] = NULL;
    }
    gpu_set_topology(topo);
    gpu_set_shaders(vs, ps);
    gpu_set_cbuffer(GPU_VS, 1, s_ncb_vs, 0, 0);
    gpu_set_cbuffer(GPU_PS, 0, s_ncb_ps, 0, 0);
    gpu_set_textures(0, 8, srv);
    gpu_set_samplers(0, 4, smp);
    if (nrec_on()) {
        s_nb_vs = vs; s_nb_ps = ps; s_nb_vp = vp;
        memcpy(s_nb_tex, srv, sizeof s_nb_tex);
        memcpy(s_nb_smp, smp, sizeof s_nb_smp);
        nrec_draw(d, rt, ds, cb, gpu_vb, vb_first, gpu_vb ? 0u : vmax - vmin + 1, ib_first, nidx, topo);
    }
    switch (ib) {
    case IB_NONE:
        gpu_draw(nidx, 0);
        break;
    case IB_16:
        gpu_set_index_buffer16(s_nib16);
        gpu_draw_indexed(nidx, ib_first, 0);
        break;
    case IB_QUADS:
        gpu_set_index_buffer16(s_nquads);
        gpu_draw_indexed(nidx, 0, 0);
        break;
    default:
        gpu_set_index_buffer(s_nib);
        if (gpu_vb)
            gpu_draw_indexed_instanced(nidx, 1, ib_first, 0);
        else
            gpu_draw_indexed(nidx, ib_first, (int32_t)vb_first);
        break;
    }
    s_nstat[0]++;
    return 1;
}

/* The title W-buffers: shaders write the depth per pixel. Before the first shader is made. */
void nv2a_native_wdepth(int on) { s_psh_wdepth = on != 0; }

/* Counts since the last call: drawn, no vertex shader, too big, no pixel shader. */
void nv2a_native_stats(unsigned long long out[4])
{
    memcpy(out, s_nstat, sizeof(unsigned long long) * 4);
    memset(s_nstat, 0, sizeof s_nstat);
    if (nenv("BUFFY_NATIVE_LOG")) {
        fprintf(stderr, "[NATIVE] vertex buffers: %llu draws on the GPU, %llu unpacked, %llu uploads\n",
                s_nvb_stat[0], s_nvb_stat[1], s_nvb_stat[2]);
        memset(s_nvb_stat, 0, sizeof s_nvb_stat);
    }
}

/* A resource's Data (a physical address) as a guest address. */
uint32_t nv2a_native_resolve(uint32_t phys)
{
    return dma_resolve(phys);
}

/* Debug: the program at `start` -- which inputs it reads, constants and
 * outputs, instruction by instruction (MAC op/dst, sources). */
void nv2a_native_dump_program(uint32_t start)
{
    static NV2AVshProgram prog;
    int k, j;
    if (start >= VP_SLOTS)
        return;
    vp_decode_program((const uint32_t (*)[4])&s_nvp_code[start], (int)(VP_SLOTS - start), &prog);
    fprintf(stderr, "  [NATIVE] program at %u: %d instructions\n", start, prog.length);
    for (k = 0; k < prog.length && k < 24; k++) {
        const NV2AVshInstruction *q = &prog.insns[k];
        fprintf(stderr, "    %2d mac %d -> t%d o%d m%X ilu %d -> t%d o%d |", k, q->mac_op, q->mac_dst.temp_reg,
                q->mac_dst.output_reg, q->mac_dst.write_mask, q->ilu_op, q->ilu_dst.temp_reg, q->ilu_dst.output_reg);
        for (j = 0; j < 3; j++)
            fprintf(stderr, " %c%d", "tvc"[q->mac_src[j].reg_type % 3], q->mac_src[j].reg_index);
        fprintf(stderr, " ilu %c%d\n", "tvc"[q->ilu_src.reg_type % 3], q->ilu_src.reg_index);
    }
}

/* ── the draw trace: every draw of the last frames, kept so a frame that
 * flashes (gpu_dark_sample) can be written out next to the frame before it
 * and compared draw by draw. ── */

typedef struct {
    uint32_t frame, seq, prim, count, index_va, vp_start, passthrough, ps, result, gpu_vb;
    uint32_t tex_res[2], tex_data[2], tex_rt[2];
    uint32_t blend, src, dst, zen, zwrite, zfunc, cull, alphatest, alpharef, colorwrite;
    uint32_t attr0_va, attr0_stride, attr0_fmt;
    uint32_t vhash, ihash, khash, rtv;
    uint32_t op0, op1;
    uint32_t g_vs, g_ps, g_srv0, g_srv1, g_smp0, g_bs, g_dss, g_rs, g_il, g_vb0, g_ib, g_dsv, g_pscb;
    float vp[4];
    uint32_t t0_hdr_data, t0_hdr_fmt, t0_hdr_size;
    float ext[4];                      /* non-indexed float positions: min x, max x, min y, max y */
    uint32_t prog_hash, prog_len, vs_obj;
    uint32_t tex0_texel[4], tex0_w, tex0_h, tex0_fmt;
    uint32_t px_before, px_after;
    uint32_t vbytes_before[16], vbytes_after[16];
    uint32_t tss0[8], tfactor, alphafunc, fog;
    uint32_t attr_va[4], attr_fmt[4], attr_stride[4];
    float c0_first[4];
    float gin_c[4][4];                 /* what was uploaded: attribute 2 of the first 4 vertices */
    float gin_p[4][4];
} NTraceRec;

#define NTRACE_FRAMES 8
#define NTRACE_DRAWS 1024
static NTraceRec s_ntrace[NTRACE_FRAMES][NTRACE_DRAWS];
static uint32_t s_ntrace_frame[NTRACE_FRAMES], s_ntrace_n[NTRACE_FRAMES];

#define NTRACE_KDRAWS 8                /* draws a frame whose constants are kept whole */
static float s_ntrace_k[NTRACE_FRAMES][NTRACE_KDRAWS][192][4];

static uint32_t ntrace_hash(const void *p, uint32_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = 1469598103934665603ull, v;
    uint32_t i;
    for (i = 0; i + 8 <= n; i += 8) {
        memcpy(&v, b + i, 8);
        h = (h ^ v) * 1099511628211ull;
    }
    return (uint32_t)(h ^ (h >> 32));
}

int nv2a_native_draw(const NativeDraw *d, GpuTexture *rt, GpuTexture *ds,
                     uint32_t pw, uint32_t ph, uint32_t sw, uint32_t sh)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    unsigned slot = s_frame_no % NTRACE_FRAMES;
    NTraceRec *t;
    int res;
    if ((!nenv("BUFFY_FLASHTRACE") && !nenv("BUFFY_NATIVE_SKIPDRAW")) || gpu_backend() != GPU_BACKEND_D3D11)
        return nv2a_native_draw_one(d, rt, ds, pw, ph, sw, sh);   /* no tracing (it reads Direct3D back): the plain draw */
    s_ntrace_gpu_vb = 0;
    if (!d->index_va && d->count <= 4 && d->attr[0].va)
        memcpy(s_ntrace_vb, mem + d->attr[0].va, 64);
    {
        /* test: BUFFY_NATIVE_SKIPDRAW=n,m,... skips those draws of each frame */
        static uint64_t skip;
        static int parsed;
        uint32_t at = s_ntrace_frame[slot] == s_frame_no ? s_ntrace_n[slot] : 0;
        if (!parsed) {
            const char *e = nenv("BUFFY_NATIVE_SKIPDRAW");
            parsed = 1;
            while (e && *e) {
                int v = atoi(e);
                if (v >= 0 && v < 64) skip |= 1ull << v;
                e = strchr(e, ',');
                if (e) e++;
            }
        }
        if (at < 64 && (skip >> at) & 1)
            res = 0;
        else if (nenv("BUFFY_FLASHTRACE_AT") && at == (uint32_t)atoi(nenv("BUFFY_FLASHTRACE_AT"))) {
            unsigned k = s_frame_no % 8;
            nprobe_copy(rt, &s_nprobe[k][0]);
            res = nv2a_native_draw_one(d, rt, ds, pw, ph, sw, sh);
            nprobe_copy(rt, &s_nprobe[k][1]);
            s_nprobe_frame[k] = s_frame_no;
        } else if (at < 24 && nenv("BUFFY_FLASHTRACE_PIXELS")) {
            /* the frame's first draws: the left page pixel around each one */
            s_ntrace_px[0] = ntrace_pixel(rt, 0.25f, 0.45f);
            res = nv2a_native_draw_one(d, rt, ds, pw, ph, sw, sh);
            s_ntrace_px[1] = ntrace_pixel(rt, 0.25f, 0.45f);
        } else
            res = nv2a_native_draw_one(d, rt, ds, pw, ph, sw, sh);
    }
    if (s_ntrace_frame[slot] != s_frame_no) {
        s_ntrace_frame[slot] = s_frame_no;
        s_ntrace_n[slot] = 0;
    }
    if (s_ntrace_n[slot] >= NTRACE_DRAWS)
        return res;
    t = &s_ntrace[slot][s_ntrace_n[slot]];
    memset(t, 0, sizeof *t);
    t->frame = s_frame_no;
    t->seq = s_ntrace_n[slot]++;
    t->prim = d->prim; t->count = d->count; t->index_va = d->index_va;
    t->px_before = s_ntrace_px[0]; t->px_after = s_ntrace_px[1];
    memcpy(t->tss0, d->tss + 12, sizeof t->tss0);
    {
        int a;
        for (a = 0; a < 4; a++) {
            t->attr_va[a] = d->attr[a].va; t->attr_fmt[a] = d->attr[a].fmt; t->attr_stride[a] = d->attr[a].stride;
        }
        if (d->attr[2].fmt)
            ndraw_fetch(&d->attr[2], 0, t->c0_first);
        if (!d->index_va && d->count <= 4 && s_gin && !s_ntrace_gpu_vb) {
            uint32_t v;
            for (v = 0; v < d->count; v++) {
                memcpy(t->gin_c[v], s_gin[v].a[2], 16);
                memcpy(t->gin_p[v], s_gin[v].a[0], 16);
            }
        }
    }          /* COLOROP .. RESULTARG of stage 0 */
    t->tfactor = d->rs[NRS_TEXTUREFACTOR]; t->alphafunc = d->rs[NRS_ALPHAFUNC]; t->fog = d->rs[NRS_FOGENABLE];
    if (!d->index_va && d->count <= 4 && d->attr[0].va) {
        memcpy(t->vbytes_before, s_ntrace_vb, 64);
        memcpy(t->vbytes_after, mem + d->attr[0].va, 64);
    }
    s_ntrace_px[0] = s_ntrace_px[1] = 0;
    t->vp_start = d->vp_start; t->passthrough = (uint32_t)d->passthrough; t->ps = (uint32_t)d->pixel_shader;
    t->result = (uint32_t)res; t->gpu_vb = (uint32_t)s_ntrace_gpu_vb;
    t->tex_res[0] = d->tex[0].res; t->tex_res[1] = d->tex[1].res;
    t->tex_data[0] = d->tex[0].data; t->tex_data[1] = d->tex[1].data;
    if (d->tex[0].res && nenv("BUFFY_NATIVE_TEXWATCH")) {
        /* debug: a small texture's bytes, logged whenever they change */
        uint32_t data = *(const uint32_t *)(mem + d->tex[0].res + 4), fmtw = *(const uint32_t *)(mem + d->tex[0].res + 0xC);
        if ((data & 0x0FFFFFFF) == (uint32_t)strtoul(nenv("BUFFY_NATIVE_TEXWATCH"), NULL, 16)) {
            static uint32_t last_h, n;
            const uint32_t *px = (const uint32_t *)(mem + (data & 0x0FFFFFFF));
            uint32_t h = ntrace_hash(px, 128);
            if (h != last_h && n++ < 200)
                fprintf(stderr, "[TEXWATCH] frame %u draw %u: fmt %08X %08X %08X %08X %08X ... %08X\n", s_frame_no,
                        s_ntrace_n[slot], fmtw, px[0], px[1], px[2], px[3], px[31]);
            last_h = h;
        }
    }
    if (d->tex[0].res) {
        t->t0_hdr_data = *(const uint32_t *)(mem + d->tex[0].res + 4);
        t->t0_hdr_fmt = *(const uint32_t *)(mem + d->tex[0].res + 0xC);
        t->t0_hdr_size = *(const uint32_t *)(mem + d->tex[0].res + 0x10);
    }
    t->tex_rt[0] = d->tex[0].srv != NULL; t->tex_rt[1] = d->tex[1].srv != NULL;
    t->blend = d->rs[59]; t->src = d->rs[62]; t->dst = d->rs[63];
    t->zen = d->rs[NRS_ZENABLE]; t->zwrite = d->rs[64]; t->zfunc = d->rs[57]; t->cull = d->rs[NRS_CULLMODE];
    t->alphatest = d->rs[60]; t->alpharef = d->rs[61]; t->colorwrite = d->rs[67];
    t->attr0_va = d->attr[0].va; t->attr0_stride = d->attr[0].stride; t->attr0_fmt = d->attr[0].fmt;
    if (d->attr[0].va && d->attr[0].stride) {
        uint32_t bytes = d->attr[0].stride * (d->index_va ? 64u : d->count);
        if (bytes > 1024) bytes = 1024;
        t->vhash = ntrace_hash(mem + d->attr[0].va, bytes);
    }
    if (!d->index_va && d->attr[0].va && d->attr[0].stride && (d->attr[0].fmt & 0xF) == 2 && ((d->attr[0].fmt >> 4) & 0xF) >= 2
            && d->count <= 4096) {
        uint32_t v;
        t->ext[0] = t->ext[2] = 1e30f; t->ext[1] = t->ext[3] = -1e30f;
        for (v = 0; v < d->count; v++) {
            const float *pp = (const float *)(mem + d->attr[0].va + v * d->attr[0].stride);
            if (pp[0] < t->ext[0]) t->ext[0] = pp[0];
            if (pp[0] > t->ext[1]) t->ext[1] = pp[0];
            if (pp[1] < t->ext[2]) t->ext[2] = pp[1];
            if (pp[1] > t->ext[3]) t->ext[3] = pp[1];
        }
    }
    if (d->index_va)
        t->ihash = ntrace_hash(mem + d->index_va, (d->count > 256 ? 256 : d->count) * 2);
    t->khash = ntrace_hash(s_nconst, sizeof s_nconst);
    if (d->vp_start < VP_SLOTS && !d->passthrough) {
        /* the program as it runs: up to its final instruction */
        uint32_t n = 0;
        while (d->vp_start + n < VP_SLOTS && n < 136) {
            n++;
            if (s_nvp_code[d->vp_start + n - 1][3] & 1)
                break;
        }
        t->prog_len = n;
        t->prog_hash = ntrace_hash(s_nvp_code[d->vp_start], n * 16);
    }
    if (t->seq < NTRACE_KDRAWS)
        memcpy(s_ntrace_k[slot][t->seq], s_nconst, sizeof s_nconst);
    t->rtv = (uint32_t)(uintptr_t)rt;
    t->op0 = d->tss[NTS_COLOROP] | d->tss[NTS_COLORARG1] << 8 | d->tss[NTS_COLORARG2] << 16 | d->tss[NTS_ALPHAOP] << 24;
    if (res) {
        /* what the GPU was actually given for this draw */
        ID3D11VertexShader *gvs = NULL; ID3D11PixelShader *gps = NULL;
        ID3D11ShaderResourceView *gsrv[2] = { NULL, NULL }; ID3D11SamplerState *gsmp = NULL;
        ID3D11BlendState *gbs = NULL; ID3D11DepthStencilState *gdss = NULL; ID3D11RasterizerState *grs = NULL;
        ID3D11InputLayout *gil = NULL; ID3D11Buffer *gvb = NULL, *gib = NULL, *gcb = NULL;
        ID3D11RenderTargetView *grtv = NULL; ID3D11DepthStencilView *gdsv = NULL;
        D3D11_VIEWPORT gvp; UINT nvp = 1, st = 0, of = 0, sref = 0; DXGI_FORMAT ifmt; float bf[4];
        ID3D11DeviceContext_VSGetShader(s_ctx, &gvs, NULL, NULL);
        ID3D11DeviceContext_PSGetShader(s_ctx, &gps, NULL, NULL);
        ID3D11DeviceContext_PSGetShaderResources(s_ctx, 0, 2, gsrv);
        ID3D11DeviceContext_PSGetSamplers(s_ctx, 0, 1, &gsmp);
        ID3D11DeviceContext_OMGetBlendState(s_ctx, &gbs, bf, &sref);
        ID3D11DeviceContext_OMGetDepthStencilState(s_ctx, &gdss, &sref);
        ID3D11DeviceContext_RSGetState(s_ctx, &grs);
        ID3D11DeviceContext_IAGetInputLayout(s_ctx, &gil);
        ID3D11DeviceContext_IAGetVertexBuffers(s_ctx, 0, 1, &gvb, &st, &of);
        ID3D11DeviceContext_IAGetIndexBuffer(s_ctx, &gib, &ifmt, &of);
        ID3D11DeviceContext_PSGetConstantBuffers(s_ctx, 0, 1, &gcb);
        ID3D11DeviceContext_OMGetRenderTargets(s_ctx, 1, &grtv, &gdsv);
        ID3D11DeviceContext_RSGetViewports(s_ctx, &nvp, &gvp);
        if (gsrv[0] && d->count <= 8 && !d->index_va) {
            /* small screen quads: what their texture holds on the GPU now */
            ID3D11Resource *res = NULL;
            ID3D11ShaderResourceView_GetResource(gsrv[0], &res);
            if (res) {
                D3D11_TEXTURE2D_DESC td;
                ID3D11Texture2D *st = NULL;
                ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &td);
                t->tex0_w = td.Width; t->tex0_h = td.Height; t->tex0_fmt = td.Format;
                if (td.Width <= 64 && td.Height <= 64 && td.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
                    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    td.MiscFlags = 0; td.MipLevels = 1; td.ArraySize = 1;
                    if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &st))) {
                        D3D11_MAPPED_SUBRESOURCE mp;
                        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)st, 0, 0, 0, 0, res, 0, NULL);
                        if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &mp))) {
                            const uint32_t *px = (const uint32_t *)mp.pData;
                            t->tex0_texel[0] = px[0]; t->tex0_texel[1] = px[1];
                            t->tex0_texel[2] = px[td.Width - 1];
                            t->tex0_texel[3] = ((const uint32_t *)((const uint8_t *)mp.pData + mp.RowPitch * (td.Height - 1)))[0];
                            ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)st, 0);
                        }
                        ID3D11Texture2D_Release(st);
                    }
                }
                ID3D11Resource_Release(res);
            }
        }
        t->g_vs = (uint32_t)(uintptr_t)gvs; t->g_ps = (uint32_t)(uintptr_t)gps;
        t->g_srv0 = (uint32_t)(uintptr_t)gsrv[0]; t->g_srv1 = (uint32_t)(uintptr_t)gsrv[1];
        t->g_smp0 = (uint32_t)(uintptr_t)gsmp; t->g_bs = (uint32_t)(uintptr_t)gbs;
        t->g_dss = (uint32_t)(uintptr_t)gdss; t->g_rs = (uint32_t)(uintptr_t)grs;
        t->g_il = (uint32_t)(uintptr_t)gil; t->g_vb0 = (uint32_t)(uintptr_t)gvb; t->g_ib = (uint32_t)(uintptr_t)gib;
        t->g_dsv = (uint32_t)(uintptr_t)gdsv; t->g_pscb = (uint32_t)(uintptr_t)gcb;
        t->vp[0] = gvp.TopLeftX; t->vp[1] = gvp.TopLeftY; t->vp[2] = gvp.Width; t->vp[3] = gvp.Height;
        if (gvs) ID3D11VertexShader_Release(gvs);
        if (gps) ID3D11PixelShader_Release(gps);
        if (gsrv[0]) ID3D11ShaderResourceView_Release(gsrv[0]);
        if (gsrv[1]) ID3D11ShaderResourceView_Release(gsrv[1]);
        if (gsmp) ID3D11SamplerState_Release(gsmp);
        if (gbs) ID3D11BlendState_Release(gbs);
        if (gdss) ID3D11DepthStencilState_Release(gdss);
        if (grs) ID3D11RasterizerState_Release(grs);
        if (gil) ID3D11InputLayout_Release(gil);
        if (gvb) ID3D11Buffer_Release(gvb);
        if (gib) ID3D11Buffer_Release(gib);
        if (gcb) ID3D11Buffer_Release(gcb);
        if (grtv) ID3D11RenderTargetView_Release(grtv);
        if (gdsv) ID3D11DepthStencilView_Release(gdsv);
    }
    t->op1 = d->tss[32 + NTS_COLOROP] | d->tss[32 + NTS_COLORARG1] << 8 | d->tss[32 + NTS_COLORARG2] << 16
           | d->tss[32 + NTS_ALPHAOP] << 24;
    return res;
}

/* Write frame `f`'s draws and frame f-1's to the log (once per flash, a few
 * flashes a run). */
static void nv2a_native_dump_frames(uint32_t f, const char *why)
{
    static int dumps;
    uint32_t k;
    if (dumps >= 6)
        return;
    dumps++;
    for (k = 0; k < 2; k++) {
        uint32_t fr = f - 1 + k, pk = fr % 8;
        if (s_nprobe_frame[pk] == fr && s_nprobe[pk][0])
            fprintf(stderr, "[TRACEPROBE] frame %u draw %s: page pixel before %08X after %08X\n", fr,
                    nenv("BUFFY_FLASHTRACE_AT"), nprobe_read(s_nprobe[pk][0]), nprobe_read(s_nprobe[pk][1]));
    }
    for (k = 0; k < 2; k++) {
        uint32_t fr = f - 1 + k, slot = fr % NTRACE_FRAMES, i;
        if (s_ntrace_frame[slot] != fr) {
            fprintf(stderr, "[TRACE] frame %u (%s): no longer kept\n", fr, k ? why : "the frame before");
            continue;
        }
        fprintf(stderr, "[TRACE] frame %u (%s): %u draws\n", fr, k ? why : "the frame before", s_ntrace_n[slot]);
        for (i = 0; i < s_ntrace_n[slot]; i++) {
            const NTraceRec *t = &s_ntrace[slot][i];
            if (t->result >= 0x100) {
                fprintf(stderr, "[TRACE] %u #%u %s %08X %08X %u\n", fr, t->seq,
                        t->result == 0x101 ? "CLEAR flags/colour/rects" : "RENDERTARGET", t->count, t->index_va, t->vp_start);
                continue;
            }
            fprintf(stderr, "[TRACE] %u #%u %s p%u n%u ix%08X vp%u pt%u ps%u gvb%u | t0 %08X/%08X%s t1 %08X/%08X%s"
                            " | bl%u %X>%X z%u/%u/%X cull%X at%u/%02X cw%X | a0 %08X s%u f%02X | vh %08X ih %08X kh %08X rt %08X"
                            " | op %08X %08X\n",
                    fr, t->seq, t->result ? "ok" : "SKIP", t->prim, t->count, t->index_va, t->vp_start, t->passthrough,
                    t->ps, t->gpu_vb, t->tex_res[0], t->tex_data[0], t->tex_rt[0] ? "(rt)" : "",
                    t->tex_res[1], t->tex_data[1], t->tex_rt[1] ? "(rt)" : "",
                    t->blend, t->src, t->dst, t->zen, t->zwrite, t->zfunc, t->cull, t->alphatest, t->alpharef,
                    t->colorwrite, t->attr0_va, t->attr0_stride, t->attr0_fmt, t->vhash, t->ihash, t->khash, t->rtv,
                    t->op0, t->op1);
            if (t->tex_res[0])
                fprintf(stderr, "[TRACET] %u #%u t0 data %08X format %08X size %08X\n", fr, t->seq,
                        t->t0_hdr_data, t->t0_hdr_fmt, t->t0_hdr_size);
            if (t->tex0_w)
                fprintf(stderr, "[TRACEQ] %u #%u tex %ux%u fmt %u texels %08X %08X %08X %08X\n", fr, t->seq, t->tex0_w,
                        t->tex0_h, t->tex0_fmt, t->tex0_texel[0], t->tex0_texel[1], t->tex0_texel[2], t->tex0_texel[3]);
            if (t->vbytes_before[1] || t->vbytes_after[1] || t->vbytes_before[4] || t->vbytes_after[4]) {
                uint32_t w;
                fprintf(stderr, "[TRACEV] %u #%u before", fr, t->seq);
                for (w = 0; w < 16; w++) fprintf(stderr, " %08X", t->vbytes_before[w]);
                fprintf(stderr, " after");
                for (w = 0; w < 16; w++) fprintf(stderr, " %08X", t->vbytes_after[w]);
                fputc(10, stderr);
            }
            fprintf(stderr, "[TRACEA] %u #%u a0 %08X/%u/%02X a1 %08X/%u/%02X a2 %08X/%u/%02X a3 %08X/%u/%02X v2[0] %g %g %g %g\n",
                    fr, t->seq, t->attr_va[0], t->attr_stride[0], t->attr_fmt[0], t->attr_va[1], t->attr_stride[1], t->attr_fmt[1],
                    t->attr_va[2], t->attr_stride[2], t->attr_fmt[2], t->attr_va[3], t->attr_stride[3], t->attr_fmt[3],
                    t->c0_first[0], t->c0_first[1], t->c0_first[2], t->c0_first[3]);
            if (t->gin_p[1][0] || t->gin_p[2][0])
                fprintf(stderr, "[TRACEU] %u #%u uploaded colour a %g %g %g %g | pos %g,%g,%g,%g %g,%g,%g,%g\n", fr, t->seq,
                        t->gin_c[0][3], t->gin_c[1][3], t->gin_c[2][3], t->gin_c[3][3],
                        t->gin_p[0][0], t->gin_p[0][1], t->gin_p[0][2], t->gin_p[0][3], t->gin_p[2][0], t->gin_p[2][1], t->gin_p[2][2], t->gin_p[2][3]);
            fprintf(stderr, "[TRACES] %u #%u tss0 %X %X %X %X / %X %X %X %X tfactor %08X afunc %X fog %u\n", fr, t->seq,
                    t->tss0[0], t->tss0[1], t->tss0[2], t->tss0[3], t->tss0[4], t->tss0[5], t->tss0[6], t->tss0[7],
                    t->tfactor, t->alphafunc, t->fog);
            if (t->px_before || t->px_after)
                fprintf(stderr, "[TRACEPX] %u #%u page pixel %08X -> %08X\n", fr, t->seq, t->px_before, t->px_after);
            fprintf(stderr, "[TRACEP] %u #%u program %u insns hash %08X\n", fr, t->seq, t->prog_len, t->prog_hash);
            if (t->ext[1] > t->ext[0])
                fprintf(stderr, "[TRACEX] %u #%u x %g..%g y %g..%g\n", fr, t->seq, t->ext[0], t->ext[1], t->ext[2], t->ext[3]);
            fprintf(stderr, "[TRACEG] %u #%u vs %08X ps %08X srv %08X %08X smp %08X bs %08X dss %08X rs %08X il %08X vb %08X ib %08X dsv %08X cb %08X vp %g %g %g %g\n",
                    fr, t->seq, t->g_vs, t->g_ps, t->g_srv0, t->g_srv1, t->g_smp0, t->g_bs, t->g_dss, t->g_rs,
                    t->g_il, t->g_vb0, t->g_ib, t->g_dsv, t->g_pscb, t->vp[0], t->vp[1], t->vp[2], t->vp[3]);
        }
    }
    {
        /* the constants of the first draws: every register that moved from
         * the frame before, with both values */
        uint32_t s0 = (f - 1) % NTRACE_FRAMES, s1 = f % NTRACE_FRAMES, i, c;
        if (s_ntrace_frame[s0] == f - 1 && s_ntrace_frame[s1] == f)
            for (i = 0; i < NTRACE_KDRAWS && i < s_ntrace_n[s0] && i < s_ntrace_n[s1]; i++)
                for (c = 0; c < 192; c++) {
                    const float *a = s_ntrace_k[s0][i][c], *b = s_ntrace_k[s1][i][c];
                    if (memcmp(a, b, 16))
                        fprintf(stderr, "[TRACEK] %u #%u c%u: %g %g %g %g -> %g %g %g %g\n", f, i, c,
                                a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
                }
    }
    fflush(stderr);
}

/* A non-draw event in the trace (a clear, a render-target switch): kind 1
 * clear (a flags, b colour, c rects), 2 render target (a surface). */
void nv2a_native_trace_note(uint32_t kind, uint32_t a, uint32_t b, uint32_t c)
{
    unsigned slot = s_frame_no % NTRACE_FRAMES;
    NTraceRec *t;
    if (!nenv("BUFFY_FLASHTRACE"))
        return;
    if (s_ntrace_frame[slot] != s_frame_no) {
        s_ntrace_frame[slot] = s_frame_no;
        s_ntrace_n[slot] = 0;
    }
    if (s_ntrace_n[slot] >= NTRACE_DRAWS)
        return;
    t = &s_ntrace[slot][s_ntrace_n[slot]];
    memset(t, 0, sizeof *t);
    t->frame = s_frame_no;
    t->seq = s_ntrace_n[slot]++;
    t->result = 0x100 + kind;
    t->count = a; t->index_va = b; t->vp_start = c;
}
