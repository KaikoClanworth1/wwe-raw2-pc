/* The game's movies (.xmv): the container, and the decoder Windows has for what is in it. See raw2_movie_xmv.h. */
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>
#include <dmo.h>
#include "raw2_movie_xmv.h"

#pragma comment(lib, "ole32.lib")

/* ── the container ──────────────────────────────────────────────────────── */

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

void raw2_xmv_close(raw2_xmv *x)
{
    free(x->data);
    free(x->frame);
    memset(x, 0, sizeof *x);
}

static int add_frame(raw2_xmv *x, int *room, uint32_t off, uint32_t size, uint32_t ms)
{
    if (x->frames == *room) {
        int r = *room ? *room * 2 : 1024;
        void *n = realloc(x->frame, r * sizeof *x->frame);
        if (!n) return 0;
        x->frame = (raw2_xmv_frame *)n;
        *room = r;
    }
    x->frame[x->frames].offset = off;
    x->frame[x->frames].size = size;
    x->frame[x->frames++].ms = ms;
    return 1;
}

int raw2_xmv_open(raw2_xmv *x, const wchar_t *path)
{
    HANDLE f;
    LARGE_INTEGER li;
    DWORD got = 0;
    uint32_t at = 0, size, ms = 0, head;
    int room = 0, first = 1;
    memset(x, 0, sizeof *x);
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileSizeEx(f, &li) || li.QuadPart < 4096 || li.QuadPart > (64 << 20) || !(x->data = (uint8_t *)malloc((size_t)li.QuadPart))
            || !ReadFile(f, x->data, (DWORD)li.QuadPart, &got, NULL) || got != (DWORD)li.QuadPart) {
        CloseHandle(f);
        goto bad;
    }
    CloseHandle(f);
    x->size = got;
    if (memcmp(x->data + 12, "xobX", 4)) goto bad;
    x->width = rd32(x->data + 20);
    x->height = rd32(x->data + 24);
    x->audio_tracks = x->data[32] | x->data[33] << 8;
    if (!x->width || !x->height || x->width > 1920 || x->height > 1088 || (x->width & 15) || (x->height & 15) || x->audio_tracks > 16)
        goto bad;
    head = 36 + 12 * x->audio_tracks;
    for (size = rd32(x->data + 4); size; first = 0) {
        uint32_t p = at + (first ? head : 0), next, v0, end, n;
        if (size > x->size - at || p + 12 + 4 * x->audio_tracks > at + size) goto bad;
        next = rd32(x->data + p);
        x->packets++;
        v0 = rd32(x->data + p + 4);
        x->duration_ms += rd32(x->data + p + 8);
        end = p + 12 + (v0 & 0x7FFFFF);
        p += 12 + 4 * x->audio_tracks;
        n = v0 >> 23 & 0xFF;
        if (end > at + size) goto bad;
        if (v0 >> 31) {
            if (p + 4 > end) goto bad;
            if (first) x->flags = rd32(x->data + p);
            else if (x->flags != rd32(x->data + p)) goto bad;        /* (a stream never changes its switches) */
            p += 4;
        }
        while (n--) {
            uint32_t h, len;
            if (p + 4 > end) goto bad;
            h = rd32(x->data + p);
            len = (h & 0x1FFFF) * 4 + 4;
            ms += h >> 17;
            if (len > end - p - 4 || !add_frame(x, &room, p + 4, len, ms)) goto bad;
            p += 4 + len;
        }
        at += size;
        size = next;
        if (at > x->size) goto bad;
    }
    if (x->frames) return 1;
bad:
    raw2_xmv_close(x);
    return 0;
}

/* ── the decoder ────────────────────────────────────────────────────────── */

/* (amvideo.h's, which does not go with plain C) */
typedef struct { RECT rcSource, rcTarget; DWORD dwBitRate, dwBitErrorRate; LONGLONG AvgTimePerFrame; BITMAPINFOHEADER bmiHeader; } VideoInfo;

static const GUID k_clsid_wmvdec = { 0x82d353df, 0x90bd, 0x4382, { 0x8b, 0xc2, 0x3f, 0x61, 0x92, 0xb7, 0x6e, 0x34 } };
static const GUID k_iid_dmo      = { 0xd8ad0f58, 0x5494, 0x4102, { 0x97, 0xc5, 0xec, 0x79, 0x8e, 0x59, 0xbc, 0xf4 } };
static const GUID k_iid_buffer   = { 0x59eff8b9, 0x938c, 0x4a26, { 0x82, 0xf2, 0x95, 0xcb, 0x84, 0xcd, 0xc8, 0x37 } };
static const GUID k_iid_unknown  = { 0, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID k_major_video  = { 0x73646976, 0, 0x10, { 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 } };
static const GUID k_format_vih   = { 0x05589f80, 0xc356, 0x11ce, { 0xbf, 0x01, 0, 0xaa, 0, 0x55, 0x59, 0x5a } };

typedef struct { IMediaBuffer i; LONG refs; BYTE *data; DWORD len, max; } Buffer;
static HRESULT STDMETHODCALLTYPE b_qi(IMediaBuffer *t, REFIID id, void **out)
{
    if (memcmp(id, &k_iid_buffer, 16) && memcmp(id, &k_iid_unknown, 16)) { *out = NULL; return E_NOINTERFACE; }
    *out = t;
    InterlockedIncrement(&((Buffer *)t)->refs);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE b_add(IMediaBuffer *t) { return InterlockedIncrement(&((Buffer *)t)->refs); }
static ULONG STDMETHODCALLTYPE b_rel(IMediaBuffer *t) { return InterlockedDecrement(&((Buffer *)t)->refs); }     /* (part of raw2_wmv) */
static HRESULT STDMETHODCALLTYPE b_setlen(IMediaBuffer *t, DWORD n) { if (n > ((Buffer *)t)->max) return E_INVALIDARG; ((Buffer *)t)->len = n; return S_OK; }
static HRESULT STDMETHODCALLTYPE b_max(IMediaBuffer *t, DWORD *n) { *n = ((Buffer *)t)->max; return S_OK; }
static HRESULT STDMETHODCALLTYPE b_get(IMediaBuffer *t, BYTE **p, DWORD *n)
{
    if (p) *p = ((Buffer *)t)->data;
    if (n) *n = ((Buffer *)t)->len;
    return S_OK;
}
static IMediaBufferVtbl k_buffer = { b_qi, b_add, b_rel, b_setlen, b_max, b_get };

struct raw2_wmv {
    IMediaObject *dmo;
    Buffer in, out;
    uint32_t w, h;
    int at, com;
};

void raw2_wmv_close(raw2_wmv *d)
{
    if (!d) return;
    if (d->dmo) { IMediaObject_FreeStreamingResources(d->dmo); IMediaObject_Release(d->dmo); }
    if (d->com) CoUninitialize();
    free(d->in.data);
    free(d);
}

raw2_wmv *raw2_wmv_open(const raw2_xmv *x)
{
    raw2_wmv *d = (raw2_wmv *)calloc(1, sizeof *d);
    struct { VideoInfo v; BYTE extra[4]; } vih;
    DMO_MEDIA_TYPE mt;
    uint32_t f = x->flags, e, i, most = 0;
    if (!d) return NULL;
    d->com = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    d->w = x->width;
    d->h = x->height;
    d->at = -1;
    d->in.i.lpVtbl = d->out.i.lpVtbl = &k_buffer;
    for (i = 0; i < (uint32_t)x->frames; i++)
        if (x->frame[i].size > most) most = x->frame[i].size;
    d->in.max = most + 16;
    if (!(d->in.data = (BYTE *)malloc(d->in.max))) goto bad;
    if (FAILED(CoCreateInstance(&k_clsid_wmvdec, NULL, CLSCTX_INPROC_SERVER, &k_iid_dmo, (void **)&d->dmo))) goto bad;

    /* The switches, in the order WMV2's own header has them: motion vectors in half steps, deblocking, block sizes,
     * the other way of coding still frames, top-left vectors, run tables per block, slices (3 bits). */
    e = (f & 1) << 15 | (f >> 1 & 1) << 14 | (f >> 2 & 1) << 13 | (f >> 3 & 1) << 12 | (f >> 4 & 1) << 11 | (f >> 5 & 1) << 10 | (f >> 6 & 7) << 7;
    memset(&vih, 0, sizeof vih);
    vih.v.bmiHeader.biSize = sizeof(BITMAPINFOHEADER) + 4;
    vih.v.bmiHeader.biWidth = (LONG)d->w;
    vih.v.bmiHeader.biHeight = (LONG)d->h;
    vih.v.bmiHeader.biPlanes = 1;
    vih.v.bmiHeader.biBitCount = 24;
    vih.v.bmiHeader.biCompression = MAKEFOURCC('W', 'M', 'V', '2');
    vih.v.AvgTimePerFrame = 333667;
    vih.v.rcSource.right = vih.v.rcTarget.right = (LONG)d->w;
    vih.v.rcSource.bottom = vih.v.rcTarget.bottom = (LONG)d->h;
    /* 32 bits, first byte first: 5 frame rate, 11 bit rate, then the switches */
    vih.extra[0] = 30 << 3;
    vih.extra[1] = 0;
    vih.extra[2] = (BYTE)(e >> 8);
    vih.extra[3] = (BYTE)e;
    memset(&mt, 0, sizeof mt);
    mt.majortype = k_major_video;
    mt.subtype = k_major_video;
    mt.subtype.Data1 = vih.v.bmiHeader.biCompression;
    mt.formattype = k_format_vih;
    mt.cbFormat = sizeof(VideoInfo) + 4;
    mt.pbFormat = (BYTE *)&vih;
    if (FAILED(IMediaObject_SetInputType(d->dmo, 0, &mt, 0))) goto bad;
    vih.v.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vih.v.bmiHeader.biBitCount = 12;
    vih.v.bmiHeader.biCompression = MAKEFOURCC('I', '4', '2', '0');
    vih.v.bmiHeader.biSizeImage = d->w * d->h * 3 / 2;
    mt.subtype.Data1 = vih.v.bmiHeader.biCompression;
    mt.cbFormat = sizeof(VideoInfo);
    mt.bFixedSizeSamples = TRUE;
    mt.lSampleSize = vih.v.bmiHeader.biSizeImage;
    if (FAILED(IMediaObject_SetOutputType(d->dmo, 0, &mt, 0))) goto bad;
    IMediaObject_AllocateStreamingResources(d->dmo);
    return d;
bad:
    raw2_wmv_close(d);
    return NULL;
}

int raw2_wmv_decode(raw2_wmv *d, const raw2_xmv *x, int n, uint8_t *i420)
{
    const raw2_xmv_frame *f = &x->frame[n];
    DMO_OUTPUT_DATA_BUFFER o;
    DWORD status = 0;
    uint32_t i;
    HRESULT hr;
    if (n == 0) { if (d->at >= 0) IMediaObject_Flush(d->dmo); }
    else if (n != d->at + 1) return 0;
    for (i = 0; i + 4 <= f->size; i += 4) {                     /* the Xbox wrote 32-bit words, the codec reads bytes */
        uint32_t v = _byteswap_ulong(rd32(x->data + f->offset + i));
        memcpy(d->in.data + i, &v, 4);
    }
    d->in.len = f->size;
    d->at = n;
    hr = IMediaObject_ProcessInput(d->dmo, 0, &d->in.i, (n ? 0 : DMO_INPUT_DATA_BUFFERF_SYNCPOINT) | DMO_INPUT_DATA_BUFFERF_TIME, (REFERENCE_TIME)n * 10000, 0);
    if (FAILED(hr)) return 0;
    d->out.data = i420;
    d->out.len = 0;
    d->out.max = d->w * d->h * 3 / 2;
    memset(&o, 0, sizeof o);
    o.pBuffer = &d->out.i;
    hr = IMediaObject_ProcessOutput(d->dmo, 0, 1, &o, &status);
    return hr == S_OK && d->out.len == d->out.max;
}
