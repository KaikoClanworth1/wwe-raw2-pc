/**
 * The game's movies, decoded beside the game instead of in it.
 *
 * The Xbox's movie library decodes on the thread that asks for the next frame: the game's own. Here its three calls
 * (create, next frame, close) are answered by host code: each movie has a thread that decodes a few frames ahead
 * (raw2_movie_xmv.c) and turns them into the renderer's pixels, and the game's thread only picks the frame that is due
 * and hands it to the renderer. WHEN a frame is due is decided exactly as the library does it, by the display's count
 * of blanks; see movie_next.
 *
 * The game's own (translated) decoder still plays what this cannot: the one movie with sound in it, and everything on a
 * Windows without the WMV decoder. [movies] game_decoder=1 (RAW2_MOVIES_GAME_DECODER=1) uses it for all.
 * RAW2_MOVIE_CHECK=1 (testing): both run, the game's is shown, and the two are compared frame by frame.
 */
#include <windows.h>
#include <emmintrin.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "recomp_types.h"
#include "raw2.h"
#include "raw2_native.h"
#include "raw2_movie.h"
#include "raw2_movie_xmv.h"

#define AHEAD   6                       /* frames decoded before they are asked for */
#define BUFFERS (AHEAD + 5)             /* + one being made, the next, the current, and the two on screen */
#define MOVIES  8

uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
BOOL xbox_translate_path(const char *xbox_path, WCHAR *host, DWORD n);
extern const uint32_t *(*g_nv2a_movie_pixels)(uint32_t address, uint32_t w, uint32_t h, uint32_t *serial);

typedef struct { uint32_t *px; int n; } Picture;

typedef struct {                        /* shared by a movie's thread and the game's; freed by the last to leave */
    SRWLOCK lock;
    CONDITION_VARIABLE room;
    LONG refs;
    WCHAR path[MAX_PATH];
    char name[64];
    raw2_xmv x;
    int loop, quit, failed, loaded;
    Picture ready[AHEAD];
    int first, count;
    uint32_t *spare[BUFFERS];
    int spares;
    double ms; unsigned made;           /* what decoding took */
} Film;

typedef struct {
    uint32_t guest;                     /* the decoder object the game holds */
    Film *f;
    uint32_t w, h, flags, period;       /* period: a blank in ms, 16.16 */
    int started, shown, ended, at_end;
    uint32_t start_vb, base, passes, cur_ms, next_ms;
    Picture cur, next;
    unsigned n_shown, n_dropped, n_late;
    struct { uint32_t address, serial; uint32_t *px; } screen[2];      /* what the game's two textures hold */
    int turn;
    uint32_t orig;                      /* check: the library's own decoder */
    unsigned c_frames, c_bad, c_other; double c_sum, c_worst; int c_last; uint32_t *c_px;
} Movie;

static Movie s_movie[MOVIES];
static uint32_t s_guest[MOVIES], s_serial;
static int s_codec = -1;

/* ── a movie's thread ───────────────────────────────────────────────────── */

static double now_ms(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static void film_leave(Film *f)
{
    int i;
    if (InterlockedDecrement(&f->refs)) return;
    for (i = 0; i < f->spares; i++) _aligned_free(f->spare[i]);
    for (i = 0; i < f->count; i++) _aligned_free(f->ready[(f->first + i) % AHEAD].px);
    raw2_xmv_close(&f->x);
    free(f);
}

/* 4:2:0 to the renderer's pixels, as the game's way gives them: the library doubles each colour line (YUY2), the
 * renderer takes the colour of a pair for both its pixels; BT.601, 16..235. */
static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void to_bgra(const uint8_t *i420, uint32_t w, uint32_t h, uint32_t *out)      /* w: a multiple of 16 */
{
    const uint8_t *u0 = i420 + (size_t)w * h, *v0 = u0 + (size_t)w * h / 4;
    const __m128i zero = _mm_setzero_si128(), c16 = _mm_set1_epi16(16), c128 = _mm_set1_epi16(128), half = _mm_set1_epi32(128);
    const __m128i kr = _mm_set1_epi32(409 << 16 | 298), kb = _mm_set1_epi32(516 << 16 | 298), ky = _mm_set1_epi32(298);
    const __m128i kg = _mm_set1_epi32((int)((uint32_t)(-208) << 16 | (uint16_t)-100)), full = _mm_set1_epi16(255);
    uint32_t x, y;
    for (y = 0; y < h; y++, out += w) {
        const uint8_t *l = i420 + (size_t)y * w, *u = u0 + (size_t)(y / 2) * (w / 2), *v = v0 + (size_t)(y / 2) * (w / 2);
        for (x = 0; x < w; x += 8) {
            __m128i c = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(l + x)), zero), c16);
            __m128i d = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int *)(u + x / 2)), zero), c128);
            __m128i e = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int *)(v + x / 2)), zero), c128);
            __m128i r, g, b, cl, ch, gl, gh;
            d = _mm_unpacklo_epi16(d, d);
            e = _mm_unpacklo_epi16(e, e);
            r = _mm_packs_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(c, e), kr), half), 8),
                                _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(c, e), kr), half), 8));
            b = _mm_packs_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(c, d), kb), half), 8),
                                _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(c, d), kb), half), 8));
            cl = _mm_madd_epi16(_mm_unpacklo_epi16(c, zero), ky);
            ch = _mm_madd_epi16(_mm_unpackhi_epi16(c, zero), ky);
            gl = _mm_add_epi32(cl, _mm_madd_epi16(_mm_unpacklo_epi16(d, e), kg));
            gh = _mm_add_epi32(ch, _mm_madd_epi16(_mm_unpackhi_epi16(d, e), kg));
            g = _mm_packs_epi32(_mm_srai_epi32(_mm_add_epi32(gl, half), 8), _mm_srai_epi32(_mm_add_epi32(gh, half), 8));
            r = _mm_packus_epi16(r, full);                  /* r8 a8 */
            b = _mm_packus_epi16(b, _mm_setzero_si128());
            g = _mm_packus_epi16(g, _mm_setzero_si128());
            b = _mm_unpacklo_epi8(b, g);                    /* b g */
            r = _mm_unpacklo_epi8(r, _mm_srli_si128(r, 8)); /* r a */
            _mm_storeu_si128((__m128i *)(out + x), _mm_unpacklo_epi16(b, r));
            _mm_storeu_si128((__m128i *)(out + x + 4), _mm_unpackhi_epi16(b, r));
        }
    }
}

static DWORD WINAPI film_thread(LPVOID arg)
{
    Film *f = (Film *)arg;
    raw2_wmv *d = NULL;
    uint8_t *i420 = NULL;
    uint32_t w = f->x.width, h = f->x.height;
    int n = 0, ok;
    raw2_xmv x;
    ok = raw2_xmv_open(&x, f->path) && x.width == w && x.height == h && (d = raw2_wmv_open(&x)) != NULL
        && (i420 = (uint8_t *)malloc((size_t)w * h * 2)) != NULL;
    AcquireSRWLockExclusive(&f->lock);
    f->x = x;
    f->loaded = ok;
    f->failed = !ok;
    ReleaseSRWLockExclusive(&f->lock);
    if (!ok) raw2_log("movie", "%s: cannot be decoded", f->name);
    while (ok) {
        uint32_t *px = NULL;
        double t;
        AcquireSRWLockExclusive(&f->lock);
        while (!f->quit && (f->count == AHEAD || !f->spares))
            SleepConditionVariableSRW(&f->room, &f->lock, INFINITE, 0);
        if (!f->quit) px = f->spare[--f->spares];
        ReleaseSRWLockExclusive(&f->lock);
        if (!px) break;
        t = now_ms();
        raw2_wmv_decode(d, &x, n, i420);         /* (a frame that fails leaves the one before: i420 is kept) */
        to_bgra(i420, w, h, px);
        t = now_ms() - t;
        AcquireSRWLockExclusive(&f->lock);
        f->ms += t;
        f->made++;
        f->ready[(f->first + f->count) % AHEAD].px = px;
        f->ready[(f->first + f->count) % AHEAD].n = n;
        f->count++;
        ReleaseSRWLockExclusive(&f->lock);
        if (++n == x.frames) {
            if (!f->loop) break;
            n = 0;
        }
    }
    raw2_wmv_close(d);
    free(i420);
    film_leave(f);
    return 0;
}

static void give_back(Film *f, uint32_t *px)
{
    if (!px) return;
    AcquireSRWLockExclusive(&f->lock);
    f->spare[f->spares++] = px;
    ReleaseSRWLockExclusive(&f->lock);
    WakeConditionVariable(&f->room);
}

/* ── the game's side ────────────────────────────────────────────────────── */

static void pstr(uint32_t v) { g_esp -= 4; MEM32(g_esp) = v; }

void D3DDevice_GetDisplayMode_001A3EF0(void);
static uint32_t blank_period(uint32_t scratch)
{
    uint32_t hz;
    pstr(scratch);
    pstr(0);                                                 /* (the return address: nobody reads it) */
    D3DDevice_GetDisplayMode_001A3EF0();
    hz = MEM32(scratch + 8);
    return hz == 60 || hz < 25 ? 0x10AEF0u : 0x3E80000u / hz;       /* the library's own two cases */
}

static Movie *movie_of(uint32_t guest)
{
    int i;
    for (i = 0; i < MOVIES; i++)
        if (s_movie[i].f && s_movie[i].guest == guest) return &s_movie[i];
    return NULL;
}

const uint32_t *raw2_movie_pixels(uint32_t address, uint32_t w, uint32_t h, uint32_t *serial)
{
    int i, j;
    for (i = 0; i < MOVIES; i++)
        for (j = 0; j < 2; j++)
            if (s_movie[i].f && s_movie[i].screen[j].px && s_movie[i].screen[j].address == address && s_movie[i].w == w && s_movie[i].h == h) {
                *serial = s_movie[i].screen[j].serial;
                return s_movie[i].screen[j].px;
            }
    return NULL;
}

/* Is there a decoder at all? Asked once, off the game's thread (the first answer loads a DLL). */
static DWORD WINAPI codec_thread(LPVOID unused)
{
    raw2_xmv x;
    raw2_wmv *d;
    (void)unused;
    memset(&x, 0, sizeof x);
    x.width = 576; x.height = 448; x.flags = 0x75;
    d = raw2_wmv_open(&x);
    if (!d) raw2_log("movie", "this Windows has no WMV decoder: the game's own plays the movies");
    raw2_wmv_close(d);
    s_codec = d != NULL;
    return 0;
}

static int codec(void)
{
    if (s_codec < 0) {
        HANDLE t = CreateThread(NULL, 0, codec_thread, NULL, 0, NULL);
        if (t) { WaitForSingleObject(t, 5000); CloseHandle(t); }
        if (s_codec < 0) s_codec = 0;
    }
    return s_codec;
}

static int check_on(void)
{
    static int on = -1;
    if (on < 0) on = getenv("RAW2_MOVIE_CHECK") != NULL;
    return on;
}

/* The decoder object for a file, or 0: the game's own library has to play it. */
static uint32_t movie_open(const char *name, uint32_t flags)
{
    WCHAR host[MAX_PATH];
    uint8_t head[64];
    DWORD got = 0;
    HANDLE file, t;
    Movie *m;
    Film *f;
    int i;
    const char *leaf = strrchr(name, '\\');
    if (raw2_setting_int("movies", "game_decoder", 0)) return 0;
    for (i = 0; i < MOVIES && s_movie[i].f; i++) ;
    if (i == MOVIES || !codec() || !xbox_translate_path(name, host, MAX_PATH)) return 0;
    file = CreateFileW(host, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    ReadFile(file, head, sizeof head, &got, NULL);
    CloseHandle(file);
    if (got != sizeof head || memcmp(head + 12, "xobX", 4) || *(uint16_t *)(head + 32)) return 0;     /* (sound in it: the library) */
    m = &s_movie[i];
    memset(m, 0, sizeof *m);
    m->w = *(uint32_t *)(head + 20);
    m->h = *(uint32_t *)(head + 24);
    if (!m->w || !m->h || m->w > 1920 || m->h > 1088 || ((m->w | m->h) & 15)) return 0;
    if (!s_guest[i] && !(s_guest[i] = xbox_HeapAlloc(0x200, 16))) return 0;
    if (!(f = (Film *)calloc(1, sizeof *f))) return 0;
    InitializeSRWLock(&f->lock);
    InitializeConditionVariable(&f->room);
    f->refs = 2;
    f->x.width = m->w;
    f->x.height = m->h;
    f->loop = (flags & 2) != 0;
    wcscpy_s(f->path, MAX_PATH, host);
    strncpy_s(f->name, sizeof f->name, leaf ? leaf + 1 : name, _TRUNCATE);
    for (i = 0; i < BUFFERS; i++)
        if ((f->spare[f->spares] = (uint32_t *)_aligned_malloc((size_t)m->w * m->h * 4, 64)) != NULL) f->spares++;
    i = (int)(m - s_movie);
    t = f->spares == BUFFERS ? CreateThread(NULL, 0, film_thread, f, 0, NULL) : NULL;
    if (!t) { f->refs = 1; film_leave(f); return 0; }
    CloseHandle(t);
    m->f = f;
    m->flags = flags;
    m->guest = s_guest[i];
    m->shown = 1;
    m->period = blank_period(m->guest + 0x180);
    memset((void *)XBOX_PTR(m->guest), 0, 0x200);
    MEM32(m->guest + 0x18) = flags;
    MEM32(m->guest + 0x40) = m->w;                           /* (GetVideoDescriptor reads these) */
    MEM32(m->guest + 0x44) = m->h;
    MEM32(m->guest + 0x130) = 0xFFFFFFFFu;                   /* no sound stream */
    g_nv2a_movie_pixels = raw2_movie_pixels;
    return m->guest;
}

static void movie_close(Movie *m)
{
    Film *f = m->f;
    int j;
    if (!f) return;
    raw2_log("movie", "%s closed: %u frames shown, %u skipped, %u times not ready; decoding %.2f ms a frame, off the game's thread",
             f->name, m->n_shown, m->n_dropped, m->n_late, f->made ? f->ms / f->made : 0.0);
    if (check_on())
        raw2_log("movie", "CHECK %s: %u frames compared, %u differ, worst mean square %.3f, average %.3f, %u shown at another blank",
                 f->name, m->c_frames, m->c_bad, m->c_worst, m->c_frames ? m->c_sum / m->c_frames : 0.0, m->c_other);
    AcquireSRWLockExclusive(&f->lock);
    f->quit = 1;
    if (m->cur.px) f->spare[f->spares++] = m->cur.px;
    if (m->next.px) f->spare[f->spares++] = m->next.px;
    for (j = 0; j < 2; j++)
        if (m->screen[j].px) f->spare[f->spares++] = m->screen[j].px;
    ReleaseSRWLockExclusive(&f->lock);
    WakeAllConditionVariable(&f->room);
    m->f = NULL;
    film_leave(f);
}

/* The next decoded frame becomes m->next, with the time it is due. A loop's first frame is due together with the last one
 * of the pass before (which is therefore not seen), as on the Xbox. Only where the library meets the movie's end in the
 * packet it has just begun with -- all in one packet, first pass; or no loop -- is the last frame held to the movie's
 * stated length. */
static int take(Movie *m)
{
    Film *f = m->f;
    Picture p = { NULL, 0 };
    int last = 0;
    AcquireSRWLockExclusive(&f->lock);
    if (f->count) {
        p = f->ready[f->first];
        f->first = (f->first + 1) % AHEAD;
        f->count--;
        last = p.n == f->x.frames - 1;
    }
    ReleaseSRWLockExclusive(&f->lock);
    WakeConditionVariable(&f->room);
    if (!p.px) {
        if (f->failed) m->ended = 1;
        else m->n_late++;
        return 0;
    }
    m->next = p;
    m->next_ms = m->base + f->x.frame[p.n].ms;
    if (last) {
        if (p.n && (!f->loop || (f->x.packets == 1 && !m->passes)) && m->next_ms < f->x.duration_ms) m->next_ms = f->x.duration_ms;
        m->at_end = 1;
        m->base = m->next_ms;
        m->passes++;
    }
    return 1;
}

static uint32_t due(const Movie *m, uint32_t ms)
{
    return (uint32_t)(((uint64_t)ms * 65536 + 65535) / m->period);
}

/* XMVDecoder_GetNextFrame's own steps: 0 nothing new, 1 m->cur is to be shown now, 2 the movie is over. The clock starts
 * with the first call that has a frame. A frame is shown at the first call at or after its time; one whose follower is
 * due as well is skipped (one a call). */
static int movie_next(Movie *m, uint32_t vb)
{
    uint32_t v = vb - m->start_vb;
    if (m->ended) return 2;
    m->at_end = 0;
    for (;;) {
        if (!m->next.px && !m->at_end) take(m);
        if (m->next.px) {
            if (!m->shown && m->started && due(m, m->next_ms) <= v) { m->shown = 1; m->n_dropped++; }
            if (m->shown) {
                give_back(m->f, m->cur.px);
                m->cur = m->next;
                m->cur_ms = m->next_ms;
                m->next.px = NULL;
                m->shown = 0;
            }
        }
        if (m->shown || !m->cur.px || (m->started && due(m, m->cur_ms) <= v)) break;
        if (m->next.px || m->at_end) break;
        if (!take(m)) break;
    }
    if (m->at_end && !m->f->loop) m->ended = 1;
    if (!m->started) {
        if (!m->cur.px) return m->ended ? 2 : 0;
        m->started = 1;
        m->start_vb = vb;
        return 0;
    }
    if (m->shown || !m->cur.px || due(m, m->cur_ms) > v) return 0;
    m->shown = 1;
    m->n_shown++;
    return 1;
}

static void show(Movie *m, uint32_t surf)
{
    uint32_t address = MEM32(surf + 4) & 0x0FFFFFFFu, fmt = MEM32(surf + 12) >> 8 & 0xFF, y;
    int j = m->screen[0].address == address ? 0 : m->screen[1].address == address ? 1 : (m->turn ^= 1);
    if (fmt != 0x24) {                                       /* (the game has its movies in YUY2 textures; the library can do these too) */
        uint32_t size = MEM32(surf + 16), pitch = ((size >> 24) + 1) * 64;
        for (y = 0; y < m->h; y++)
            memcpy((uint8_t *)XBOX_PTR(address | 0x80000000u) + (size_t)y * pitch, m->cur.px + (size_t)y * m->w, m->w * 4);
        return;
    }
    give_back(m->f, m->screen[j].px);
    m->screen[j].address = address;
    m->screen[j].serial = ++s_serial;
    m->screen[j].px = m->cur.px;
    m->cur.px = NULL;
}

/* RAW2_MOVIE_CHECK: the library's picture (YUY2 in the game's texture) against ours, shown frame by shown frame. */
static void compare(Movie *m, uint32_t surf)
{
    const uint8_t *s = (const uint8_t *)XBOX_PTR((MEM32(surf + 4) & 0x0FFFFFFFu) | 0x80000000u);
    uint32_t pitch = ((MEM32(surf + 16) >> 24) + 1) * 64, x, y;
    double sum = 0;
    if (!m->c_px || (MEM32(surf + 12) >> 8 & 0xFF) != 0x24) return;
    for (y = 0; y < m->h; y++)
        for (x = 0; x < m->w; x++) {
            const uint8_t *p = s + (size_t)y * pitch + (x & ~1u) * 2;
            int c = (p[(x & 1) * 2] - 16) * 298, d = p[1] - 128, e = p[3] - 128;
            uint32_t q = m->c_px[(size_t)y * m->w + x];
            int r = clamp8((c + 409 * e + 128) >> 8) - (int)(q >> 16 & 255), g = clamp8((c - 100 * d - 208 * e + 128) >> 8) - (int)(q >> 8 & 255),
                b = clamp8((c + 516 * d + 128) >> 8) - (int)(q & 255);
            sum += r * r + g * g + b * b;
        }
    sum /= (double)m->w * m->h * 3;
    m->c_frames++;
    m->c_sum += sum;
    if (sum > m->c_worst) m->c_worst = sum;
    if (sum > 20.0) {
        if (m->c_bad++ < 5) raw2_log("movie", "CHECK %s: shown frame %u (ours %d) differs, mean square %.1f", m->f->name, m->c_frames, m->c_last, sum);
    }
}

extern uint32_t g_raw2_last_blank;
void D3DDevice_GetDisplayFieldStatus_001A4660(void);
static uint32_t blanks(uint32_t scratch)
{
    pstr(scratch);
    pstr(0);
    D3DDevice_GetDisplayFieldStatus_001A4660();
    return MEM32(scratch + 4);
}

/* ── the library's calls ────────────────────────────────────────────────── */

/* HRESULT XMVDecoder_CreateDecoderForFile(DWORD flags, LPCSTR file, XMVDecoder **) */
void XMVDecoder_CreateDecoderForFile_0020A58D_orig(void);
void XMVDecoder_CreateDecoderForFile_0020A58D(void)
{
    uint32_t flags = MEM32(g_esp + 4), name = MEM32(g_esp + 8), out = MEM32(g_esp + 12), d = 0;
    if (name) d = movie_open((const char *)XBOX_PTR(name), flags);
    raw2_log("movie", "open %s%s%s", name ? (const char *)XBOX_PTR(name) : "?", flags & 2 ? " (loops)" : "", d ? "" : ", with the game's own decoder");
    if (d && !check_on()) {
        MEM32(out) = d;
        g_eax = 0;
        g_esp += 16;
        return;
    }
    XMVDecoder_CreateDecoderForFile_0020A58D_orig();
    if (g_eax) raw2_log("movie", "  -> %08X", g_eax);
    if (d) {
        if (g_eax) movie_close(movie_of(d));
        else movie_of(d)->guest = movie_of(d)->orig = MEM32(out);
    }
}

/* HRESULT XMVDecoder_GetNextFrame(decoder, D3DSurface *, XMVRESULT *, DWORD *time) */
void XMVDecoder_GetNextFrame_0020ADF1_orig(void);
void XMVDecoder_GetNextFrame_0020ADF1(void)
{
    Movie *m = movie_of(MEM32(g_esp + 4));
    uint32_t surf = MEM32(g_esp + 8), res = MEM32(g_esp + 12), time = MEM32(g_esp + 16), r, vb;
    if (!m) {
        XMVDecoder_GetNextFrame_0020ADF1_orig();
        return;
    }
    vb = blanks(s_guest[m - s_movie] + 0x180);
    if (m->orig) {
        uint32_t theirs;
        XMVDecoder_GetNextFrame_0020ADF1_orig();
        theirs = MEM32(res);
        vb = g_raw2_last_blank;                              /* the same reading of the clock: theirs is made after its decoding */
        /* (ours starts with theirs, which waits for its first reading from the disc) */
        r = !m->started && !(MEM32(m->orig + 0xB0) | MEM32(m->orig + 0xB4)) ? 0 : movie_next(m, vb);
        if (m->started && !m->n_shown) m->start_vb = MEM32(m->orig + 0xB8);
        if (r == 1) {
            m->c_last = m->cur.n;
            if (!m->c_px) m->c_px = (uint32_t *)malloc((size_t)m->w * m->h * 4);
            if (m->c_px) memcpy(m->c_px, m->cur.px, (size_t)m->w * m->h * 4);
        }
        if (theirs != r) m->c_other++;
        {
            static int log = -1; static unsigned n;
            if (log < 0) log = getenv("RAW2_MOVIE_CHECK")[0] == '2';
            if (log && (theirs == 1 || r == 1) && n++ < 1500)
                fprintf(stderr, "[MV] %s blank %u  theirs %u at %u (next %d, left %u, start %u)  ours %u at %u frame %d start %u\n", m->f->name, vb, theirs,
                        MEM32(m->orig + 0xE4), (int)MEM32(m->orig + 0xF8), MEM32(m->orig + 0x3C), MEM32(m->orig + 0xB8), r, m->cur_ms, m->cur.n, m->start_vb);
        }
        if (theirs == 1 && r == 1) compare(m, surf);             /* (both chose a frame at this blank) */
        return;
    }
    r = (uint32_t)movie_next(m, vb);
    if (r == 1 && surf) {
        if (time) MEM32(time) = m->cur_ms;
        show(m, surf);
    }
    MEM32(res) = r;
    g_eax = 0;
    g_esp += 20;
}

/* void XMVDecoder_CloseDecoder(decoder) */
void XMVDecoder_CloseDecoder_0020AAD1_orig(void);
void XMVDecoder_CloseDecoder_0020AAD1(void)
{
    Movie *m = movie_of(MEM32(g_esp + 4));
    int own = m && !m->orig;
    if (m) { free(m->c_px); m->c_px = NULL; movie_close(m); }
    if (!own) { XMVDecoder_CloseDecoder_0020AAD1_orig(); return; }
    g_esp += 8;
}

/* ── no second copy of the disc ─────────────────────────────────────────── */

/* The game has just made the copy's file, empty, to see whether it can: gone again, or it would hide the real one. */
static int no_empty_copy(const char *to)
{
    extern __declspec(thread) int g_xbox_path_for_write;     /* kernel_path.c: the cache folder itself, not what stands in for it */
    WCHAR host[MAX_PATH];
    BOOL ok;
    g_xbox_path_for_write = 1;
    ok = xbox_translate_path(to, host, MAX_PATH);
    g_xbox_path_for_write = 0;
    return ok && (DeleteFileW(host) || GetFileAttributesW(host) == INVALID_FILE_ATTRIBUTES);
}

/* BOOL CopyFileA(from, to, fail if there). At its start, and as movies are first shown, the game copies files from the
 * disc to the console's faster hard disk (Z:). Here both are the same disk, so the copy (200 MB) is only said to be made:
 * a Z: file that is not there is read from the game's folder (xbox_path_set_cache_from_disc). */
void xbox_path_set_cache_from_disc(int on);

static void drop_copies(const WCHAR *copy, const WCHAR *game, unsigned *files, uint64_t *bytes)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    WIN32_FIND_DATAW e;
    WIN32_FILE_ATTRIBUTE_DATA g;
    HANDLE h;
    if (swprintf_s(a, MAX_PATH, L"%s\\*", copy) < 0 || (h = FindFirstFileW(a, &e)) == INVALID_HANDLE_VALUE) return;
    do {
        if (e.cFileName[0] == L'.' || swprintf_s(a, MAX_PATH, L"%s\\%s", copy, e.cFileName) < 0 || swprintf_s(b, MAX_PATH, L"%s\\%s", game, e.cFileName) < 0) continue;
        if (e.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { drop_copies(a, b, files, bytes); continue; }
        if (GetFileAttributesExW(b, GetFileExInfoStandard, &g) && !g.nFileSizeHigh && !e.nFileSizeHigh && e.nFileSizeLow <= g.nFileSizeLow && DeleteFileW(a)) {
            ++*files;
            *bytes += e.nFileSizeLow;
        }
    } while (FindNextFileW(h, &e));
    FindClose(h);
}

/* At the start, before the game runs: the copies an older version of this program let the game make are deleted (only a
 * file of the cache folder that the game's folder has too, under the same path; a shorter one is a copy that was
 * interrupted, and would hide the whole one). */
void raw2_movie_boot(void)
{
    WCHAR copy[MAX_PATH], game[MAX_PATH];
    unsigned files = 0;
    uint64_t bytes = 0;
    if (getenv("RAW2_DISC_COPIES")) return;                  /* (testing: copy as the console did) */
    if (xbox_translate_path("Z:\\Movie", copy, MAX_PATH) && xbox_translate_path("D:\\Movie", game, MAX_PATH)) {
        WCHAR *c = wcsrchr(copy, L'\\'), *g = wcsrchr(game, L'\\');
        if (c && g && _wcsicmp(copy, game)) { *c = *g = 0; drop_copies(copy, game, &files, &bytes); }
    }
    if (files) raw2_log("movie", "%u files the game had copied from its own folder deleted: %.0f MB", files, bytes / 1048576.0);
    xbox_path_set_cache_from_disc(1);
}

void CopyFileA_00149928_orig(void);
void CopyFileA_00149928(void)
{
    uint32_t a = MEM32(g_esp + 4), b = MEM32(g_esp + 8);
    const char *from = a ? (const char *)XBOX_PTR(a) : "", *to = b ? (const char *)XBOX_PTR(b) : "";
    WCHAR host[MAX_PATH];
    if (!getenv("RAW2_DISC_COPIES") && (from[0] | 32) == 'd' && (to[0] | 32) == 'z' && from[1] == ':' && to[1] == ':' && !_stricmp(from + 2, to + 2)
            && xbox_translate_path(from, host, MAX_PATH) && GetFileAttributesW(host) != INVALID_FILE_ATTRIBUTES && no_empty_copy(to)) {
        raw2_log("movie", "%s: read from the game's folder, not copied", from);
        g_eax = 1;
        g_esp += 16;
        return;
    }
    raw2_log("movie", "copy %s -> %s", from, to);
    CopyFileA_00149928_orig();
}
