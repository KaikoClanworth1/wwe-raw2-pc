/* raw2_audio.c - software mixer on one XAudio2 source voice. See raw2_audio.h.
 *
 * Why a mixer of our own rather than one XAudio2 voice per game buffer:
 *   - a muted test run must behave exactly like an audible one (cursors move,
 *     stream packets complete, the clock advances) with no device open, and
 *   - RAW2_AUDIO_DUMP must capture the final mix even when muted.
 * With the mix made here both are the same code path; XAudio2 only carries
 * the finished 48 kHz stereo signal to the device.
 *
 * The mixer thread mixes RAW2_AUDIO_PERIOD frames at a time. With a device it
 * keeps a few periods queued on the source voice and is woken by XAudio2 when
 * a buffer ends; without one it follows the performance counter.
 */
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <xaudio2.h>
#include <avrt.h>
#include <emmintrin.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raw2_audio.h"

#pragma comment(lib, "xaudio2.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

#define MAX_VOICES     384
#define MAX_PACKETS    128
#define SKIP_RESERVE   0.35         /* seconds a stream keeps queued when late sound is skipped */
#define PAN_NEAR       16.0f        /* game units (about cm): closer than this a 3D sound moves to the centre */
#define DEV_BUFFERS    8             /* ring of submit buffers */
#define DEV_QUEUE      5             /* periods kept queued: 50 ms */
#define RS_TAPS        16            /* resampler: source frames per output sample */
#define RS_PHASES      256           /* positions between two source frames */
#define RS_MAXNEW      (RAW2_AUDIO_PERIOD * 4 + RS_TAPS + 8)   /* source frames one period can need (pitch tops out at 192 kHz) */

#define PKT_PENDING    0x8000000Au
#define PKT_FLUSHED    0x80004004u

typedef struct {
    uint8_t  *data;
    uint32_t  bytes;                 /* of data (PCM) */
    uint32_t  given;                 /* bytes the game handed over (ADPCM is decoded on arrival) */
    volatile uint32_t *status, *completed;
    raw2_packet_fn fn;               /* told when the packet is done */
    uint32_t u1, u2, u3;
} Packet;

typedef struct {
    int      used, is_stream, playing, looping, paused;
    int      tag, channels, rate, bits, block;
    int      cat, volume, headroom;
    double   freq;                   /* playback rate in Hz, 0 = the format's */
    float    panl, panr;             /* a 2D voice's mix-bin gains */
    int      mode3d;
    float    pos[3], mind, maxd, rolloff;

    /* buffer */
    const uint8_t *data;
    uint32_t bytes, frames;
    uint32_t idx;                    /* next frame to fetch */
    uint32_t wraps;                  /* times a looping buffer started again */
    int32_t  cblock;                 /* decoded ADPCM block, -1 = none */
    int16_t  cache[2][64];

    /* stream */
    Packet  *q;
    int      qhead, qcount;
    uint32_t qoff;                   /* bytes consumed of the head packet */
    uint64_t played;
    uint32_t starves;                /* times the queue ran dry while playing */
    uint64_t skipped;                /* late frames dropped after running dry */
    int      fed;                    /* has had data since it last ran dry */
    int      late;                   /* ran dry a moment ago: silence is being counted */
    double   debt;                   /* source frames of silence played while dry */
    uint32_t debt_age;               /* frames played since data came back */
    uint8_t  carry[72];              /* ADPCM: the start of a block whose end is in the next packet */
    uint32_t ncarry;
    uint32_t loop_start, loop_end;   /* a buffer's loop region in frames; end 0: all of it */
    uint32_t qbytes;                 /* bytes in the queue, counting the head packet whole */

    /* resampler: the last RS_TAPS source frames, newest last; the output
     * point lies between hist[RS_TAPS/2-1] and hist[RS_TAPS/2] */
    int      primed, ended, tail;
    double   phase;
    float    hist[2][RS_TAPS];
    float    gl, gr;                 /* gains at the end of the last period */
    int      env;                    /* envelope: 0 none, else its first stage */
    uint32_t env_end[4];             /* where delay, attack, hold and decay end, in output frames */
    float    env_sustain;
    uint32_t env_t;                  /* output frames since the voice was started */
    uint32_t env_release;            /* length of the fade at the end, output frames */
    int      releasing;
    uint32_t rel_t;                  /* output frames since the fade began */
    int      gain_set;
    float    lastl, lastr;           /* its last output sample, for voice_cut */
} Voice;

static CRITICAL_SECTION s_lock;
static int      s_inited, s_offline, s_muted, s_log;
static Voice    s_voice[MAX_VOICES];
static float    s_master = 1.0f, s_cat[RAW2_CAT_COUNT] = { 1.0f, 1.0f, 1.0f };
static float    s_lpos[3], s_lfront[3] = { 0, 0, 1 }, s_ltop[3] = { 0, 1, 0 };
static float    s_distance = 1.0f, s_rolloff = 1.0f;
static volatile LONG64 s_clock;
static uint64_t s_clipped, s_underruns, s_restarts, s_stalled, s_glitches;
static float    s_peak;
static LONG64   s_mix_ticks;         /* time spent mixing (performance counter) */

static HANDLE   s_thread, s_wake;
static volatile LONG s_stop, s_audible, s_dev_error;

/* The dump is written by its own thread: a disk write can block for seconds
 * on a busy disk, and the mixer thread must never wait for one. */
#define DUMP_RING (RAW2_AUDIO_RATE * 8)          /* frames: 8 s of slack */
static FILE    *s_dump;
static uint32_t s_dump_frames;
static int16_t *s_dump_ring;
static volatile LONG64 s_dump_w, s_dump_r;       /* frames written to / taken from the ring */
static uint64_t s_dump_lost;
static HANDLE   s_dump_thread;
static volatile LONG s_dump_stop;

static IXAudio2               *s_xa;
static IXAudio2MasteringVoice *s_xmaster;
static IXAudio2SourceVoice    *s_xsrc;
static int16_t  s_devbuf[DEV_BUFFERS][RAW2_AUDIO_PERIOD * 2];
static int      s_devnext;

/* Where log lines go: the game gives raw2_log (raw2_audio_dsound.c); the
 * stand-alone test program has none and gets stderr. */
static void (*s_log_sink)(const char *line);
void raw2_audio_set_log(void (*sink)(const char *line)) { s_log_sink = sink; }

static void alog(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (s_log_sink) { s_log_sink(line); return; }
    fprintf(stderr, "[audio] %s\n", line);
    fflush(stderr);
}

static Voice *vget(int id)
{
    return (id >= 0 && id < MAX_VOICES && s_voice[id].used) ? &s_voice[id] : NULL;
}

/* ---- Xbox ADPCM ------------------------------------------------------------
 * IMA ADPCM, 4 bits per sample. Per channel: a 4-byte header (first sample,
 * step index) and 64 nibbles, which come 8 (4 bytes) at a time, the channels
 * taking turns. A block is 36 bytes per channel and yields 64 frames: the
 * header sample and 63 decoded ones. */

static const int s_ima_steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767 };
static const int s_ima_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

/* what a nibble adds and where the step index goes next, for every step index */
static int32_t s_ima_diff[89][16];
static uint8_t s_ima_next[89][16];

static void ima_init(void)
{
    int i, n;
    for (i = 0; i < 89; i++)
        for (n = 0; n < 16; n++) {
            int step = s_ima_steps[i], d = step >> 3, x = i + s_ima_index[n];
            if (n & 4) d += step;
            if (n & 2) d += step >> 1;
            if (n & 1) d += step >> 2;
            s_ima_diff[i][n] = (n & 8) ? -d : d;
            s_ima_next[i][n] = (uint8_t)(x < 0 ? 0 : x > 88 ? 88 : x);
        }
}

static __forceinline int ima_step(unsigned nib, int *pred, unsigned *idx)
{
    int p = *pred + s_ima_diff[*idx][nib];
    if (p > 32767) p = 32767;
    if (p < -32768) p = -32768;
    *idx = s_ima_next[*idx][nib];
    return *pred = p;
}

static void adpcm_decode(Voice *v, const uint8_t *p);
static void adpcm_block(Voice *v, int32_t b)
{
    adpcm_decode(v, v->data + (size_t)b * (size_t)v->block);
    v->cblock = b;
}

/* One block (36 bytes a channel) into v->cache. */
static void adpcm_decode(Voice *v, const uint8_t *p)
{
    int ch, nch = v->channels, i, k;

    /* The header's sample is the block's first frame and the first 63 nibbles
     * give the other 63. The 64th nibble is padding (always 0 in the game's
     * files; the step index in the next header is the one after nibble 63):
     * playing it instead of the header sample puts a wrong sample into the
     * sound 344 times a second, which is heard as a rasp on voices. */
    for (ch = 0; ch < nch; ch++) {
        const uint8_t *q = p + 4 * nch + 4 * ch;
        int16_t *o = v->cache[ch];
        int pred = (int16_t)(p[ch * 4] | (p[ch * 4 + 1] << 8));
        unsigned idx = p[ch * 4 + 2];
        if (idx > 88) idx = 88;
        *o++ = (int16_t)pred;
        for (i = 0; i < 8; i++, q += 4 * nch) {
            uint32_t w;
            memcpy(&w, q, 4);
            for (k = i == 7 ? 7 : 8; k; k--, w >>= 4) *o++ = (int16_t)ima_step(w & 15, &pred, &idx);
        }
    }
}

static uint32_t frame_bytes(const Voice *v)
{
    return (uint32_t)(v->channels * (v->bits == 8 && v->tag == RAW2_FMT_PCM ? 1 : 2));
}

static void voice_measure(Voice *v)
{
    if (!v->data || !v->channels) { v->frames = 0; return; }
    if (v->tag == RAW2_FMT_XBOX_ADPCM)
        v->frames = v->block ? v->bytes / (uint32_t)v->block * 64u : 0;
    else
        v->frames = v->bytes / frame_bytes(v);
}

/* n frames of interleaved PCM to floats, a channel each (o1 only for stereo) */
static void pcm_run(const Voice *v, const uint8_t *p, float *o0, float *o1, uint32_t n)
{
    uint32_t i = 0;
    if (v->bits == 8 && v->tag == RAW2_FMT_PCM) {
        if (v->channels > 1) for (; i < n; i++) { o0[i] = (float)((p[i * 2] - 128) * 256); o1[i] = (float)((p[i * 2 + 1] - 128) * 256); }
        else for (; i < n; i++) o0[i] = (float)((p[i] - 128) * 256);
        return;
    }
    if (v->channels > 1) {
        for (; i + 4 <= n; i += 4) {
            __m128i x = _mm_loadu_si128((const __m128i *)(p + i * 4));
            _mm_storeu_ps(o0 + i, _mm_cvtepi32_ps(_mm_srai_epi32(_mm_slli_epi32(x, 16), 16)));
            _mm_storeu_ps(o1 + i, _mm_cvtepi32_ps(_mm_srai_epi32(x, 16)));
        }
        for (; i < n; i++) { int16_t t[2]; memcpy(t, p + i * 4, 4); o0[i] = t[0]; o1[i] = t[1]; }
    } else {
        for (; i + 8 <= n; i += 8) {
            __m128i x = _mm_loadu_si128((const __m128i *)(p + i * 2));
            _mm_storeu_ps(o0 + i, _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(x, x), 16)));
            _mm_storeu_ps(o0 + i + 4, _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpackhi_epi16(x, x), 16)));
        }
        for (; i < n; i++) { int16_t t; memcpy(&t, p + i * 2, 2); o0[i] = t; }
    }
}

/* Finish the head packet of a stream. */
static void packet_done(Voice *v, uint32_t status)
{
    Packet *p = &v->q[v->qhead];
    v->qbytes -= p->bytes;
    if (p->completed) *p->completed = (status == 0) ? p->given : 0;
    if (p->status) *p->status = status;
    if (p->fn) p->fn(p->u1, p->u2, p->u3, status);
    free(p->data);
    p->data = NULL;
    v->qhead = (v->qhead + 1) % MAX_PACKETS;
    v->qcount--;
    v->qoff = 0;
}

/* Fetch up to `want` source frames, a channel each. Fewer come back when there
 * are no more: a buffer has ended (v->ended is set) or a stream has run dry. */
static uint32_t voice_fetch(Voice *v, float *o0, float *o1, uint32_t want)
{
    uint32_t got = 0, run;
    if (v->is_stream) {
        uint32_t fb = frame_bytes(v);
        while (got < want) {
            Packet *p;
            if (!v->qcount) {
                if (v->fed) { v->fed = 0; v->starves++; v->late = 1; v->debt_age = 0; }
                return got;
            }
            v->fed = 1;
            /* Sound that arrives after the stream ran dry is late by the
             * length of the gap. A movie's picture follows the audio clock,
             * which did not stop: the player then decodes faster than real
             * time to catch up and its sound piles up in the queue, trailing
             * the picture for the rest of the movie. So what is queued beyond
             * a reserve (SKIP_RESERVE) is skipped, up to the length of the
             * gap. ADPCM streams (all of this game's: music and commentary)
             * are never skipped: nothing follows their clock. */
            v->late = 0;
            if (v->tag != RAW2_FMT_PCM) v->debt = 0.0;
            if (v->debt >= 1.0) {
                uint32_t reserve = (uint32_t)(SKIP_RESERVE * (double)v->rate) * fb;
                uint32_t avail = v->qbytes - v->qoff;
                if (v->debt_age > (uint32_t)v->rate * 3u) {
                    v->debt = 0.0;               /* no backlog came: forget it */
                } else if (avail > reserve) {
                    uint32_t skip = (uint32_t)v->debt, have, can = (avail - reserve) / fb;
                    p = &v->q[v->qhead];
                    have = (p->bytes - v->qoff) / fb;
                    if (have > skip) have = skip;
                    if (have > can) have = can;
                    if (have) {
                        v->qoff += have * fb;
                        v->played += (uint64_t)have * fb;
                        v->skipped += have;
                        v->debt -= (double)have;
                        if (v->qoff + fb > p->bytes) packet_done(v, 0);
                        continue;
                    }
                }
            }
            p = &v->q[v->qhead];
            run = (p->bytes - v->qoff) / fb;
            if (run > want - got) run = want - got;
            if (run) {
                pcm_run(v, p->data + v->qoff, o0 + got, o1 + got, run);
                v->qoff += run * fb;
                v->played += (uint64_t)run * fb;
                v->debt_age += run;
                got += run;
            }
            if (v->qoff + fb > p->bytes) packet_done(v, 0);
        }
        return got;
    }
    while (got < want) {
        uint32_t end = v->looping && v->loop_end && v->loop_end <= v->frames ? v->loop_end : v->frames;
        if (v->idx >= end) {
            if (!v->looping || !v->frames) { v->ended = 1; return got; }
            v->idx = v->loop_start < end ? v->loop_start : 0;
            v->wraps++;
        }
        run = end - v->idx;
        if (run > want - got) run = want - got;
        if (v->tag == RAW2_FMT_XBOX_ADPCM) {
            int32_t b = (int32_t)(v->idx / 64);
            uint32_t at = v->idx % 64, i;
            if (run > 64 - at) run = 64 - at;
            if (b != v->cblock) adpcm_block(v, b);
            for (i = 0; i < run; i++) o0[got + i] = v->cache[0][at + i];
            if (v->channels > 1) for (i = 0; i < run; i++) o1[got + i] = v->cache[1][at + i];
        } else {
            pcm_run(v, v->data + (size_t)v->idx * frame_bytes(v), o0 + got, o1 + got, run);
        }
        v->idx += run;
        got += run;
    }
    return got;
}

static float mb_gain(int mb)
{
    if (mb <= -10000) return 0.0f;
    if (mb > 0) mb = 0;
    return powf(10.0f, (float)mb / 2000.0f);
}

static float dot3(const float a[3], const float b[3]) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }

/* The gains a voice should have now. */
static void voice_gains(const Voice *v, float *gl, float *gr)
{
    float g = mb_gain(v->volume - v->headroom) * s_master * s_cat[v->cat];
    float l = g * v->panl, r = g * v->panr;

    if (v->mode3d != 2) {
        float d[3], dist, att = 1.0f, pan = 0.0f, mind = v->mind > 0.0f ? v->mind : 1.0f;
        if (v->mode3d == 1) {
            d[0] = v->pos[0]; d[1] = v->pos[1]; d[2] = v->pos[2];
        } else {
            d[0] = v->pos[0] - s_lpos[0]; d[1] = v->pos[1] - s_lpos[1]; d[2] = v->pos[2] - s_lpos[2];
        }
        dist = sqrtf(dot3(d, d));
        /* DirectSound's distance model: full volume inside min_dist, halved
         * for each doubling beyond it (scaled by the rolloff factors), and no
         * further change past max_dist. The distance factor has no part in it
         * (0x001D6083: 1 + rolloff * (distance / min - 1), both as given). */
        if (v->maxd > mind && dist > v->maxd) dist = v->maxd;
        if (dist > mind)
            att = mind / (mind + s_rolloff * v->rolloff * (dist - mind));
        {
            float right[3], fl, tl;
            /* left-handed: right = top x front */
            right[0] = s_ltop[1] * s_lfront[2] - s_ltop[2] * s_lfront[1];
            right[1] = s_ltop[2] * s_lfront[0] - s_ltop[0] * s_lfront[2];
            right[2] = s_ltop[0] * s_lfront[1] - s_ltop[1] * s_lfront[0];
            fl = sqrtf(dot3(right, right));
            /* The direction comes from the positions as they are, not from
             * the scaled distance: the game sets the distance factor to the
             * smallest float there is (it wants no roll-off from DSOUND), and
             * a scaled distance of nothing must not mean "no direction". */
            tl = sqrtf(dot3(d, d));
            if (v->mode3d == 1) { right[0] = 1; right[1] = 0; right[2] = 0; fl = 1; }
            if (fl > 1e-6f && tl > 1e-6f) {
                pan = dot3(d, right) / (fl * tl);
                /* A source inside the listener's head (cutscene speech is
                 * put less than a unit from the camera) has no side. */
                if (tl < PAN_NEAR) pan *= tl / PAN_NEAR;
            }
        }
        if (pan < -1.0f) pan = -1.0f;
        if (pan > 1.0f) pan = 1.0f;
        /* Constant-power pan that never fully empties the far ear (a hard
         * left/right is tiring on headphones): pan runs over 80% of the arc. */
        {
            float a = (pan * 0.8f + 1.0f) * 0.78539816f;     /* 0..pi/2 */
            l = g * att * cosf(a) * 1.41421356f;
            r = g * att * sinf(a) * 1.41421356f;
        }
    }
    *gl = l; *gr = r;
}

/* The envelope's level t output frames after the start: a straight line up,
 * then 64 dB down along a curve that is straight in decibels, as far as the
 * sustain level. */
static float env_level(const Voice *v, uint32_t t)
{
    const uint32_t *e = v->env_end;
    if (t < e[0]) return 0.0f;
    if (t < e[1]) return (float)(t - e[0]) / (float)(e[1] - e[0]);
    if (t < e[2]) return 1.0f;
    if (t < e[3]) {
        float g = expf(-7.34f * (float)(t - e[2]) / (float)(e[3] - e[2]));
        return g > v->env_sustain ? g : v->env_sustain;
    }
    return v->env_sustain;
}

/* A stream had nothing for `frames` output frames. If it ran dry in the
 * middle of playing, the gap is remembered so the late sound can be skipped
 * (voice_fetch). A gap of more than 2 s is a stop, not a hitch: whatever
 * comes next is played from its start. */
static void stream_dry(Voice *v, int frames, double step)
{
    if (!v->is_stream || !v->late) return;
    v->debt += (double)frames * step;
    if (v->debt > 2.0 * (v->freq > 0 ? v->freq : (double)v->rate)) { v->debt = 0.0; v->late = 0; }
}

/* The resampler's table: for each position between two source frames, the
 * weights of the RS_TAPS frames around it (a sinc cut at the source's own
 * range, Kaiser window; each row sums to 1). */
static float s_rs[RS_PHASES + 1][RS_TAPS];

static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0;
    int k;
    for (k = 1; k < 40; k++) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

static void resampler_init(void)
{
    const double pi = 3.14159265358979323846, beta = 6.0, half = RS_TAPS / 2;
    int p, t;
    for (p = 0; p <= RS_PHASES; p++) {
        double f = (double)p / RS_PHASES, row[RS_TAPS], sum = 0.0;
        for (t = 0; t < RS_TAPS; t++) {
            double x = (double)(t - (RS_TAPS / 2 - 1)) - f;      /* frames from the output point */
            double w = x / half, s = fabs(x) < 1e-9 ? 1.0 : sin(pi * x) / (pi * x);
            w = fabs(w) >= 1.0 ? 0.0 : bessel_i0(beta * sqrt(1.0 - w * w)) / bessel_i0(beta);
            row[t] = s * w;
            sum += row[t];
        }
        for (t = 0; t < RS_TAPS; t++) s_rs[p][t] = (float)(row[t] / sum);
    }
}

static volatile LONG s_duck;         /* 1: the mix fades to silence and stays there */
static float s_duck_gain = 1.0f;

/* Where a voice is cut off in mid-wave (stopped, flushed, run dry) its last
 * level goes here and fades to nothing in about 4 ms instead of clicking. */
static float s_cut[2];

static void voice_cut(Voice *v)
{
    s_cut[0] += v->lastl; s_cut[1] += v->lastr;
    v->lastl = v->lastr = 0.0f;
}

/* The fade itself, from acc on; what is left of it goes on in the next period. */
static void cut_fade(float l, float r, float *acc, int frames)
{
    int i;
    for (i = 0; i < frames; i++) {
        acc[i * 2] += l; acc[i * 2 + 1] += r;
        l *= 0.98f; r *= 0.98f;
    }
    if (fabsf(l) >= 0.5f) s_cut[0] += l;
    if (fabsf(r) >= 0.5f) s_cut[1] += r;
}

static __forceinline float hsum(__m128 x)
{
    x = _mm_add_ps(x, _mm_movehl_ps(x, x));
    return _mm_cvtss_f32(_mm_add_ss(x, _mm_shuffle_ps(x, x, 1)));
}

/* Add `frames` frames of voice v to acc (interleaved float stereo). */
static void voice_mix(Voice *v, float *acc, int frames)
{
    static float src[2][RS_TAPS + RS_MAXNEW];    /* the mixer's lock is held */
    float tl, tr, gl, gr, dl, dr, a = 0.0f, b = 0.0f;
    double step, phase;
    int i, n = frames, is3d = v->mode3d != 2, stereo = v->channels > 1;
    uint32_t need, have, adv;

    voice_gains(v, &tl, &tr);
    if (v->env) {
        float e = env_level(v, v->env_t + (uint32_t)frames);
        if (!v->gain_set) { float e0 = env_level(v, v->env_t); v->gl = tl * e0; v->gr = tr * e0; v->gain_set = 1; }
        if (v->env_t < 0x7FFFFFFFu) v->env_t += (uint32_t)frames;
        tl *= e; tr *= e;
    }
    if (v->releasing) {                          /* 64 dB down, then off */
        v->rel_t += (uint32_t)frames;
        if (v->rel_t >= v->env_release) tl = tr = 0.0f;
        else { float e = expf(-7.34f * (float)v->rel_t / (float)v->env_release); tl *= e; tr *= e; }
    }
    if (!v->gain_set) { v->gl = tl; v->gr = tr; v->gain_set = 1; }
    gl = v->gl; gr = v->gr;
    dl = (tl - gl) / (float)frames;
    dr = (tr - gr) / (float)frames;
    v->gl = tl; v->gr = tr;

    step = (v->freq > 0 ? v->freq : (double)v->rate) / (double)RAW2_AUDIO_RATE;
    if (step <= 0.0) return;
    if (step > 4.0) step = 4.0;

    if (!v->primed) {
        /* Silence before the first frame; the first output sample is the
         * first source frame itself. */
        memset(v->hist, 0, sizeof v->hist);
        v->phase = (double)(RS_TAPS / 2 + 1);
        v->tail = 0;
        v->primed = 1;
    }

    /* src = the RS_TAPS frames before this period, then the ones it needs */
    phase = v->phase;
    need = (uint32_t)(phase + step * (double)(frames - 1));
    memcpy(src[0], v->hist[0], sizeof v->hist[0]);
    if (stereo) memcpy(src[1], v->hist[1], sizeof v->hist[1]);
    have = v->ended ? 0 : voice_fetch(v, src[0] + RS_TAPS, src[1] + RS_TAPS, need);
    if (have < need && v->ended) {               /* silence after the last frame */
        uint32_t pad = (uint32_t)(RS_TAPS / 2 + 1 - v->tail);
        if (pad > need - have) pad = need - have;
        memset(src[0] + RS_TAPS + have, 0, pad * sizeof(float));
        memset(src[1] + RS_TAPS + have, 0, pad * sizeof(float));
        have += pad;
        v->tail += (int)pad;
    }
    if (have < need) {                           /* as many samples as the frames allow */
        double d = ((double)have + 1.0 - phase) / step;
        n = d <= 0.0 ? 0 : (int)ceil(d);
        if (n > frames) n = frames;
        while (n > 0 && (uint32_t)(phase + step * (double)(n - 1)) > have) n--;
        while (n < frames && (uint32_t)(phase + step * (double)n) <= have) n++;
    }

    if (step == 1.0 && phase == floor(phase)) {
        /* The mix's own rate and no fraction: the frames as they are (the
         * filter's middle weight is 1 there and the others 0). */
        const float *p0 = src[0] + (uint32_t)phase + RS_TAPS / 2 - 1;
        const float *p1 = stereo ? src[1] + (uint32_t)phase + RS_TAPS / 2 - 1 : p0;
        if (is3d && stereo) {
            for (i = 0; i < n; i++) {
                a = b = (p0[i] + p1[i]) * 0.5f;
                acc[i * 2] += a * gl; acc[i * 2 + 1] += b * gr;
                gl += dl; gr += dr;
            }
        } else {
            __m128 g = _mm_setr_ps(gl, gr, gl + dl, gr + dr), d = _mm_setr_ps(dl * 2, dr * 2, dl * 2, dr * 2);
            for (i = 0; i + 4 <= n; i += 4) {
                __m128 x = _mm_loadu_ps(p0 + i), y = _mm_loadu_ps(p1 + i);
                _mm_storeu_ps(acc + i * 2, _mm_add_ps(_mm_loadu_ps(acc + i * 2), _mm_mul_ps(_mm_unpacklo_ps(x, y), g)));
                g = _mm_add_ps(g, d);
                _mm_storeu_ps(acc + i * 2 + 4, _mm_add_ps(_mm_loadu_ps(acc + i * 2 + 4), _mm_mul_ps(_mm_unpackhi_ps(x, y), g)));
                g = _mm_add_ps(g, d);
            }
            gl += dl * (float)i; gr += dr * (float)i;
            for (; i < n; i++) {
                acc[i * 2] += p0[i] * gl; acc[i * 2 + 1] += p1[i] * gr;
                gl += dl; gr += dr;
            }
            if (n) { a = p0[n - 1]; b = p1[n - 1]; }
        }
    } else {
        for (i = 0; i < n; i++) {
            double at = phase + step * (double)i;
            uint32_t w = (uint32_t)at;
            const float *p0 = src[0] + w, *k0, *k1;
            float f = (float)(at - (double)w) * (float)RS_PHASES;
            int t = (int)f;
            __m128 q, s0, s1, vf;
            /* Band-limited interpolation: straight lines between the frames of a
             * 22050 or 11025 Hz voice leave copies of it above its own range
             * (only about 20 dB down), heard as a hiss on speech. */
            if (t >= RS_PHASES) t = RS_PHASES - 1;
            vf = _mm_set1_ps(f - (float)t);
            k0 = s_rs[t]; k1 = s_rs[t + 1];
            s0 = s1 = _mm_setzero_ps();
            for (t = 0; t < RS_TAPS; t += 4) {
                q = _mm_loadu_ps(k0 + t);
                q = _mm_add_ps(q, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(k1 + t), q), vf));
                s0 = _mm_add_ps(s0, _mm_mul_ps(q, _mm_loadu_ps(p0 + t)));
                if (stereo) s1 = _mm_add_ps(s1, _mm_mul_ps(q, _mm_loadu_ps(src[1] + w + t)));
            }
            a = hsum(s0);
            b = stereo ? hsum(s1) : a;
            if (is3d && stereo) a = b = (a + b) * 0.5f;
            acc[i * 2]     += a * gl;
            acc[i * 2 + 1] += b * gr;
            gl += dl; gr += dr;
        }
    }
    if (n) { v->lastl = a * gl; v->lastr = b * gr; }

    /* keep the last frames and the place between them for the next period */
    phase += step * (double)n;
    adv = (uint32_t)phase;
    if (adv > have) adv = have;
    memcpy(v->hist[0], src[0] + adv, sizeof v->hist[0]);
    if (stereo) memcpy(v->hist[1], src[1] + adv, sizeof v->hist[1]);
    v->phase = phase - (double)adv;
    if (v->releasing && v->rel_t >= v->env_release) {
        if (s_log) alog("end  #%d @%.3f: faded out", (int)(v - s_voice), (double)s_clock / RAW2_AUDIO_RATE);
        v->playing = 0; v->releasing = 0; v->ended = 0; v->primed = 0; v->idx = 0;
        v->lastl = v->lastr = 0.0f;
        return;
    }
    if (n < frames) {
        if (v->ended) {                          /* the last frame has been heard */
            if (s_log) alog("end  #%d @%.3f: played to its end", (int)(v - s_voice), (double)s_clock / RAW2_AUDIO_RATE);
            v->playing = 0; v->releasing = 0; v->ended = 0; v->primed = 0; v->idx = 0;
            v->lastl = v->lastr = 0.0f;
        } else {                                 /* stream ran dry: hold, resume later */
            cut_fade(v->lastl, v->lastr, acc + n * 2, frames - n);
            v->lastl = v->lastr = 0.0f;
            stream_dry(v, frames - n, step);
        }
    }
}

/* ---- the WAV dump ---------------------------------------------------------- */

static void dump_header(void)
{
    uint8_t h[44];
    uint32_t data = s_dump_frames * 4u, v32;
    uint16_t v16;
    memcpy(h, "RIFF", 4);  v32 = data + 36; memcpy(h + 4, &v32, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v32 = 16; memcpy(h + 16, &v32, 4);
    v16 = 1;  memcpy(h + 20, &v16, 2);
    v16 = 2;  memcpy(h + 22, &v16, 2);
    v32 = RAW2_AUDIO_RATE; memcpy(h + 24, &v32, 4);
    v32 = RAW2_AUDIO_RATE * 4; memcpy(h + 28, &v32, 4);
    v16 = 4;  memcpy(h + 32, &v16, 2);
    v16 = 16; memcpy(h + 34, &v16, 2);
    memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
    fseek(s_dump, 0, SEEK_SET);
    fwrite(h, 1, 44, s_dump);
    fseek(s_dump, 0, SEEK_END);
    fflush(s_dump);
}

static void dump_drain(void)
{
    LONG64 r = s_dump_r, w = s_dump_w;
    while (r < w) {
        uint32_t at = (uint32_t)(r % DUMP_RING), n = DUMP_RING - at;
        if ((LONG64)n > w - r) n = (uint32_t)(w - r);
        fwrite(s_dump_ring + at * 2, 4, n, s_dump);
        s_dump_frames += n;
        r += n;
        InterlockedExchange64(&s_dump_r, r);
    }
}

static DWORD WINAPI dump_thread(LPVOID arg)
{
    int ticks = 0;
    (void)arg;
    while (!s_dump_stop) {
        Sleep(50);
        dump_drain();
        if (++ticks % 10 == 0) dump_header();
    }
    dump_drain();
    return 0;
}

/* ---- one period ------------------------------------------------------------ */

static void mix_period(int16_t *out, int frames)
{
    static float acc[RAW2_AUDIO_PERIOD * 2];
    LARGE_INTEGER t0, t1;
    int i;

    QueryPerformanceCounter(&t0);

    memset(acc, 0, sizeof(float) * 2 * (size_t)frames);
    EnterCriticalSection(&s_lock);
    if (s_cut[0] != 0.0f || s_cut[1] != 0.0f) {
        float l = s_cut[0], r = s_cut[1];
        s_cut[0] = s_cut[1] = 0.0f;
        cut_fade(l, r, acc, frames);
    }
    for (i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s_voice[i];
        if (!v->used || !v->playing || v->paused) continue;
        if (!v->is_stream && !v->data) continue;
        voice_mix(v, acc, frames);
    }
    {   /* a fade-out asked for by raw2_audio_reset_voices, one period long */
        float to = s_duck ? 0.0f : 1.0f;
        if (s_duck_gain != 1.0f || to != 1.0f) {
            float g = s_duck_gain, d = (to - g) / (float)frames;
            for (i = 0; i < frames; i++) {
                acc[i * 2] *= g; acc[i * 2 + 1] *= g;
                g += d;
            }
            s_duck_gain = to;
        }
    }
    {
        __m128 top = _mm_setzero_ps();
        const __m128 sign = _mm_set1_ps(-0.0f);
        float m[4];
        for (i = 0; i + 8 <= frames * 2; i += 8) {
            __m128 x = _mm_loadu_ps(acc + i), y = _mm_loadu_ps(acc + i + 4);
            top = _mm_max_ps(top, _mm_max_ps(_mm_andnot_ps(sign, x), _mm_andnot_ps(sign, y)));
            /* packs saturates; a float beyond 32 bits cannot come from 384 16-bit voices */
            _mm_storeu_si128((__m128i *)(out + i), _mm_packs_epi32(_mm_cvtps_epi32(x), _mm_cvtps_epi32(y)));
        }
        _mm_storeu_ps(m, top);
        for (; i < frames * 2; i++) {
            float x = acc[i];
            if (fabsf(x) > m[0]) m[0] = fabsf(x);
            out[i] = (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : lrintf(x));
        }
        for (i = 1; i < 4; i++) if (m[i] > m[0]) m[0] = m[i];
        if (m[0] / 32768.0f > s_peak) s_peak = m[0] / 32768.0f;
        if (m[0] > 32768.0f)
            for (i = 0; i < frames * 2; i++) s_clipped += acc[i] > 32767.5f || acc[i] < -32768.5f;
    }
    LeaveCriticalSection(&s_lock);
    QueryPerformanceCounter(&t1);
    s_mix_ticks += t1.QuadPart - t0.QuadPart;
    InterlockedAdd64(&s_clock, frames);
    if (s_log && s_clock % (RAW2_AUDIO_RATE * 10) < frames) {
        static LONG64 at;
        static uint64_t clipped;
        LARGE_INTEGER hz;
        FILETIME c, e, k, u;
        QueryPerformanceFrequency(&hz);
        GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u);
        alog("mixer @%.0f s: %.2f ms of work for each second of sound (last 10 s); thread total %.0f ms; peak so far %.2f, +%llu samples clipped",
             (double)s_clock / RAW2_AUDIO_RATE, (double)(s_mix_ticks - at) * 1000.0 / (double)hz.QuadPart / 10.0,
             (double)(((uint64_t)(k.dwHighDateTime + u.dwHighDateTime) << 32) + k.dwLowDateTime + u.dwLowDateTime) / 1e4,
             s_peak, (unsigned long long)(s_clipped - clipped));
        at = s_mix_ticks; clipped = s_clipped;
    }

    if (s_dump && !s_dump_ring) {                /* offline: straight to the file */
        fwrite(out, 4, (size_t)frames, s_dump);
        s_dump_frames += (uint32_t)frames;
        if (s_dump_frames % (RAW2_AUDIO_RATE / 2) < (uint32_t)frames) dump_header();
    } else if (s_dump) {
        LONG64 w = s_dump_w;
        if (w - s_dump_r + frames > DUMP_RING) {
            s_dump_lost += (uint64_t)frames;     /* the disk is more than 8 s behind */
        } else {
            uint32_t at = (uint32_t)(w % DUMP_RING), first = DUMP_RING - at;
            if (first > (uint32_t)frames) first = (uint32_t)frames;
            memcpy(s_dump_ring + at * 2, out, first * 4u);
            memcpy(s_dump_ring, out + first * 2, ((uint32_t)frames - first) * 4u);
            InterlockedExchange64(&s_dump_w, w + frames);
        }
    }
}

/* ---- XAudio2 --------------------------------------------------------------- */

static void STDMETHODCALLTYPE cb_pass_start(IXAudio2VoiceCallback *t, UINT32 n) { (void)t; (void)n; }
static void STDMETHODCALLTYPE cb_pass_end(IXAudio2VoiceCallback *t) { (void)t; }
static void STDMETHODCALLTYPE cb_stream_end(IXAudio2VoiceCallback *t) { (void)t; }
static void STDMETHODCALLTYPE cb_buf_start(IXAudio2VoiceCallback *t, void *c) { (void)t; (void)c; }
static void STDMETHODCALLTYPE cb_buf_end(IXAudio2VoiceCallback *t, void *c) { (void)t; (void)c; SetEvent(s_wake); }
static void STDMETHODCALLTYPE cb_loop_end(IXAudio2VoiceCallback *t, void *c) { (void)t; (void)c; }
static void STDMETHODCALLTYPE cb_error(IXAudio2VoiceCallback *t, void *c, HRESULT hr)
{
    (void)t; (void)c; (void)hr;
    InterlockedExchange(&s_dev_error, 1);
    SetEvent(s_wake);
}
static IXAudio2VoiceCallbackVtbl s_cb_vtbl = {
    cb_pass_start, cb_pass_end, cb_stream_end, cb_buf_start, cb_buf_end, cb_loop_end, cb_error };
static IXAudio2VoiceCallback s_cb = { &s_cb_vtbl };

static void device_close(void)
{
    if (s_xsrc)    { IXAudio2SourceVoice_DestroyVoice(s_xsrc); s_xsrc = NULL; }
    if (s_xmaster) { IXAudio2MasteringVoice_DestroyVoice(s_xmaster); s_xmaster = NULL; }
    if (s_xa)      { IXAudio2_Release(s_xa); s_xa = NULL; }
    InterlockedExchange(&s_audible, 0);
}

static int device_open(void)
{
    WAVEFORMATEX wfx;
    HRESULT hr;

    hr = XAudio2Create(&s_xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr)) { s_xa = NULL; goto fail; }
    hr = IXAudio2_CreateMasteringVoice(s_xa, &s_xmaster, 2, RAW2_AUDIO_RATE, 0, NULL, NULL,
                                       AudioCategory_GameEffects);
    if (FAILED(hr)) { s_xmaster = NULL; goto fail; }
    memset(&wfx, 0, sizeof wfx);
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = RAW2_AUDIO_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = RAW2_AUDIO_RATE * 4;
    hr = IXAudio2_CreateSourceVoice(s_xa, &s_xsrc, &wfx, XAUDIO2_VOICE_NOPITCH | XAUDIO2_VOICE_NOSRC,
                                    1.0f, &s_cb, NULL, NULL);
    if (FAILED(hr)) { s_xsrc = NULL; goto fail; }
    hr = IXAudio2SourceVoice_Start(s_xsrc, 0, XAUDIO2_COMMIT_NOW);
    if (FAILED(hr)) goto fail;
    {   /* RAW2_AUDIO_DEVICE_SILENT=1 (the test program's "device" mode): the
         * device is opened but its master voice is at volume 0 */
        const char *e = getenv("RAW2_AUDIO_DEVICE_SILENT");
        if (e && *e == '1') IXAudio2MasteringVoice_SetVolume(s_xmaster, 0.0f, XAUDIO2_COMMIT_NOW);
    }
    InterlockedExchange(&s_dev_error, 0);
    InterlockedExchange(&s_audible, 1);
    return 1;
fail:
    alog("XAudio2 device not available (0x%08lX); running silent", (unsigned long)hr);
    device_close();
    return 0;
}

static double now_seconds(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

static DWORD WINAPI mixer_thread(LPVOID arg)
{
    int have_com, started = 0;
    double silent_t0 = 0, retry_at = 0, last_room = 0, perf_at = 0;
    uint64_t silent_f0 = 0;
    static int16_t scratch[RAW2_AUDIO_PERIOD * 2];
    (void)arg;

    have_com = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    if (!s_muted && device_open()) {
        /* The thread that feeds the device must not wait behind the game's
         * own threads: register it with the multimedia scheduler (it uses
         * well under 1% of a core), or at least raise it. */
        DWORD task = 0;
        if (!AvSetMmThreadCharacteristicsA("Pro Audio", &task))
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    } else {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        silent_t0 = now_seconds();
    }
    if (s_muted) alog("muted (RAW2_MUTE): no audio device opened");
    else if (s_xsrc) alog("XAudio2 output: 48000 Hz stereo, %d ms periods, %d queued",
                          RAW2_AUDIO_PERIOD * 1000 / RAW2_AUDIO_RATE, DEV_QUEUE);

    while (!s_stop) {
        if (s_xsrc) {
            XAUDIO2_VOICE_STATE st;
            UINT32 queued;
            int failed = s_dev_error;
            IXAudio2SourceVoice_GetState(s_xsrc, &st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            queued = st.BuffersQueued;
            if (started && queued == 0) s_underruns++;
            {
                /* The game's timing hangs on this clock (cursors, packet
                 * completion, movie sync), so it must not stop when the device
                 * does: an audio engine that stops taking data for a moment
                 * (seen: 0.1-2 s, queue full, under CPU load) would freeze
                 * every sound-timed thing in the game. While the queue stays
                 * full for more than 60 ms the mix goes on by the wall clock
                 * and those periods are dropped, exactly as a muted run mixes. */
                double t = now_seconds();
                const double per = (double)RAW2_AUDIO_PERIOD / RAW2_AUDIO_RATE;
                if (queued < DEV_QUEUE || last_room == 0) last_room = t;
                else if (t - last_room > 0.06) {
                    while (last_room + per <= t) {
                        mix_period(scratch, RAW2_AUDIO_PERIOD);
                        s_stalled += RAW2_AUDIO_PERIOD;
                        last_room += per;
                    }
                }
                if (t - perf_at > 1.0) {
                    XAUDIO2_PERFORMANCE_DATA pd;
                    IXAudio2_GetPerformanceData(s_xa, &pd);
                    s_glitches = pd.GlitchesSinceEngineStarted;
                    perf_at = t;
                    /* Anything a player could hear as a crackle goes to the
                     * log, at most once in 30 s, and only when it happened. */
                    {
                        static uint64_t r_under, r_glitch, r_clip, r_stall;
                        static double r_at;
                        if (t - r_at >= 30.0 && (s_underruns != r_under || s_glitches != r_glitch ||
                                                 s_clipped != r_clip || s_stalled != r_stall)) {
                            alog("device: +%llu times the queue ran empty, +%llu XAudio2 glitches, "
                                 "+%llu ms dropped (device not taking data), +%llu clipped samples "
                                 "(totals %llu / %llu / %llu ms / %llu)",
                                 (unsigned long long)(s_underruns - r_under),
                                 (unsigned long long)(s_glitches - r_glitch),
                                 (unsigned long long)((s_stalled - r_stall) * 1000 / RAW2_AUDIO_RATE),
                                 (unsigned long long)(s_clipped - r_clip),
                                 (unsigned long long)s_underruns, (unsigned long long)s_glitches,
                                 (unsigned long long)(s_stalled * 1000 / RAW2_AUDIO_RATE),
                                 (unsigned long long)s_clipped);
                            r_under = s_underruns; r_glitch = s_glitches;
                            r_clip = s_clipped; r_stall = s_stalled; r_at = t;
                        }
                    }
                }
            }
            while (!failed && queued < DEV_QUEUE) {
                XAUDIO2_BUFFER b;
                int16_t *buf = s_devbuf[s_devnext];
                s_devnext = (s_devnext + 1) % DEV_BUFFERS;
                mix_period(buf, RAW2_AUDIO_PERIOD);
                memset(&b, 0, sizeof b);
                b.AudioBytes = RAW2_AUDIO_PERIOD * 4;
                b.pAudioData = (const BYTE *)buf;
                if (FAILED(IXAudio2SourceVoice_SubmitSourceBuffer(s_xsrc, &b, NULL))) failed = 1;
                queued++;
                started = 1;
            }
            if (failed) {
                /* device removed or the engine stopped: go silent, try again later */
                alog("XAudio2 device lost; retrying");
                device_close();
                s_restarts++;
                started = 0;
                silent_t0 = now_seconds();
                silent_f0 = (uint64_t)s_clock;
                retry_at = silent_t0 + 2.0;
                continue;
            }
            WaitForSingleObject(s_wake, 20);
        } else {
            double t = now_seconds();
            uint64_t due;
            if (silent_f0 == 0 && silent_t0 == 0) silent_t0 = t;
            due = silent_f0 + (uint64_t)((t - silent_t0) * RAW2_AUDIO_RATE);
            if (due > (uint64_t)s_clock + RAW2_AUDIO_RATE * 3) {
                /* the thread was held up for seconds (debugger, suspend):
                 * don't burst. Shorter hold-ups (a starved CPU) are caught up,
                 * so the clock keeps to real time. */
                silent_t0 = t; silent_f0 = (uint64_t)s_clock; due = silent_f0;
            }
            while ((uint64_t)s_clock + RAW2_AUDIO_PERIOD <= due && !s_stop)
                mix_period(scratch, RAW2_AUDIO_PERIOD);
            if (!s_muted && retry_at != 0 && t >= retry_at) {
                if (device_open()) { started = 0; continue; }
                retry_at = t + 2.0;
            }
            WaitForSingleObject(s_wake, 5);
        }
    }
    device_close();
    if (have_com) CoUninitialize();
    return 0;
}

/* ---- public API ------------------------------------------------------------ */

int raw2_audio_init(int flags)
{
    const char *e;
    if (s_inited) return 1;
    InitializeCriticalSection(&s_lock);
    resampler_init();
    ima_init();
    s_offline = (flags & RAW2_AUDIO_OFFLINE) != 0;
    e = getenv("RAW2_MUTE");      s_muted = e && *e && *e != '0';
    e = getenv("RAW2_AUDIO_LOG"); s_log = e && *e && *e != '0';
    e = getenv("RAW2_AUDIO_DUMP");
    if (e && *e) {
        /* The game restarts itself to load a level (a new process each time):
         * restart N writes <name>_r<N>.wav, so one run's dumps do not replace
         * each other. */
        char path[MAX_PATH];
        const char *r = getenv("RAW2_RESTARTS"), *dot = strrchr(e, '.');
        if (r && *r && dot && !strpbrk(dot, "/\\"))
            snprintf(path, sizeof path, "%.*s_r%s%s", (int)(dot - e), e, r, dot);
        else
            snprintf(path, sizeof path, "%s%s%s", e, r && *r ? "_r" : "", r && *r ? r : "");
        e = path;
        s_dump = fopen(e, "wb");
        if (s_dump) { setvbuf(s_dump, NULL, _IOFBF, 1 << 16); dump_header(); }
        else alog("cannot write RAW2_AUDIO_DUMP file %s", e);
    }
    s_inited = 1;
    if (!s_offline) {
        if (s_dump) {
            s_dump_ring = (int16_t *)malloc(sizeof(int16_t) * 2 * DUMP_RING);
            s_dump_stop = 0;
            s_dump_w = s_dump_r = 0;
            if (s_dump_ring) s_dump_thread = CreateThread(NULL, 0, dump_thread, NULL, 0, NULL);
            if (!s_dump_thread) { free(s_dump_ring); s_dump_ring = NULL; }
        }
        s_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
        s_stop = 0;
        s_thread = CreateThread(NULL, 0, mixer_thread, NULL, 0, NULL);
        if (!s_thread) { alog("cannot start the mixer thread"); return 0; }
    }
    return 1;
}

void raw2_audio_shutdown(void)
{
    int i;
    if (!s_inited) return;
    if (s_thread) {
        InterlockedExchange(&s_stop, 1);
        SetEvent(s_wake);
        WaitForSingleObject(s_thread, 3000);
        CloseHandle(s_thread); s_thread = NULL;
        CloseHandle(s_wake); s_wake = NULL;
    }
    EnterCriticalSection(&s_lock);
    for (i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s_voice[i];
        if (v->used && v->is_stream) {
            while (v->qcount) packet_done(v, PKT_FLUSHED);
            free(v->q);
        }
        memset(v, 0, sizeof *v);
    }
    LeaveCriticalSection(&s_lock);
    if (s_dump_thread) {
        InterlockedExchange(&s_dump_stop, 1);
        WaitForSingleObject(s_dump_thread, 30000);
        CloseHandle(s_dump_thread); s_dump_thread = NULL;
    }
    if (s_dump) {
        if (s_dump_lost) alog("dump: %llu frames not written (disk too slow)", (unsigned long long)s_dump_lost);
        dump_header(); fclose(s_dump); s_dump = NULL;
    }
    free(s_dump_ring); s_dump_ring = NULL;
    s_inited = 0;
}

void raw2_audio_render(int frames)
{
    static int16_t scratch[RAW2_AUDIO_PERIOD * 2];
    if (!s_inited || !s_offline) return;
    while (frames > 0) {
        int n = frames < RAW2_AUDIO_PERIOD ? frames : RAW2_AUDIO_PERIOD;
        mix_period(scratch, n);
        frames -= n;
    }
}

uint64_t raw2_audio_clock(void) { return (uint64_t)s_clock; }
int raw2_audio_audible(void) { return (int)s_audible; }

static float clamp01(float g) { return g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g); }

void raw2_audio_set_master(float gain) { s_master = clamp01(gain); }
void raw2_audio_set_category(int cat, float gain)
{
    if (cat >= 0 && cat < RAW2_CAT_COUNT) s_cat[cat] = clamp01(gain);
}

#define LOCK()   do { if (!s_inited) raw2_audio_init(0); EnterCriticalSection(&s_lock); } while (0)
#define UNLOCK() LeaveCriticalSection(&s_lock)

void raw2_audio_listener(const float pos[3], const float front[3], const float top[3])
{
    LOCK();
    if (pos)   memcpy(s_lpos, pos, sizeof s_lpos);
    if (front) memcpy(s_lfront, front, sizeof s_lfront);
    if (top)   memcpy(s_ltop, top, sizeof s_ltop);
    UNLOCK();
}

void raw2_audio_listener_factors(float distance, float rolloff)
{
    LOCK();
    if (distance > 0.0f) s_distance = distance;
    if (rolloff >= 0.0f) s_rolloff = rolloff;
    UNLOCK();
}

int raw2_audio_voice_new(int is_stream)
{
    int i, id = -1;
    LOCK();
    for (i = 0; i < MAX_VOICES; i++) {
        if (!s_voice[i].used) {
            Voice *v = &s_voice[i];
            memset(v, 0, sizeof *v);
            v->used = 1;
            v->is_stream = is_stream;
            v->tag = RAW2_FMT_PCM; v->channels = 1; v->rate = 22050; v->bits = 16; v->block = 2;
            v->cat = is_stream ? RAW2_CAT_MUSIC : RAW2_CAT_EFFECTS;
            v->mode3d = 2;
            v->mind = 1.0f; v->maxd = 1e9f; v->rolloff = 1.0f;
            v->panl = v->panr = 1.0f;
            v->cblock = -1;
            if (is_stream) {
                v->q = (Packet *)calloc(MAX_PACKETS, sizeof(Packet));
                v->playing = 1;              /* a stream plays whatever it is given */
                if (!v->q) { v->used = 0; break; }
            }
            id = i;
            break;
        }
    }
    UNLOCK();
    return id;
}

void raw2_audio_voice_free(int id)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) {
        voice_cut(v);
        if (v->is_stream) {
            while (v->qcount) packet_done(v, PKT_FLUSHED);
            free(v->q);
        }
        memset(v, 0, sizeof *v);
    }
    UNLOCK();
}

/* Every voice freed at once, the thread, the device, the clock and the dump
 * kept: for a game that restarts inside the process. Sample data and stream
 * packets point into the game's memory, which is wiped right after, so
 * nothing may be left that reads it or writes a packet's status there. Done
 * under the lock: the mixer is either before or after it, never in between.
 * Returns how many voices were in use. */
int raw2_audio_reset_voices(void)
{
    int i, n = 0;
    /* Cutting sound off in mid-wave clicks: let the mixer fade it out first
     * (one period, then one of silence; at most 60 ms if it is held up). */
    if (s_inited && !s_offline && s_thread) {
        LONG64 c0 = s_clock;
        int waited = 0;
        InterlockedExchange(&s_duck, 1);
        while (s_clock < c0 + 2 * RAW2_AUDIO_PERIOD && waited++ < 30) Sleep(2);
    }
    LOCK();
    for (i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s_voice[i];
        if (!v->used) continue;
        n++;
        if (v->is_stream && v->q) {
            int k;
            for (k = 0; k < MAX_PACKETS; k++) free(v->q[k].data);    /* no status written back */
            free(v->q);
        }
        memset(v, 0, sizeof *v);
    }
    s_lpos[0] = s_lpos[1] = s_lpos[2] = 0.0f;
    s_lfront[0] = 0.0f; s_lfront[1] = 0.0f; s_lfront[2] = 1.0f;
    s_ltop[0] = 0.0f; s_ltop[1] = 1.0f; s_ltop[2] = 0.0f;
    s_distance = 1.0f; s_rolloff = 1.0f;
    UNLOCK();
    InterlockedExchange(&s_duck, 0);
    return n;
}

int raw2_audio_voices_in_use(void)
{
    int i, n = 0;
    LOCK();
    for (i = 0; i < MAX_VOICES; i++) n += s_voice[i].used != 0;
    UNLOCK();
    return n;
}

void raw2_audio_voice_format(int id, int tag, int channels, int rate, int bits, int block_align)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) {
        v->tag = tag;
        v->channels = channels < 1 ? 1 : (channels > 2 ? 2 : channels);
        v->rate = rate > 0 ? rate : 22050;
        v->bits = bits == 8 ? 8 : 16;
        v->block = tag == RAW2_FMT_XBOX_ADPCM ? 36 * v->channels
                 : (block_align > 0 ? block_align : (int)frame_bytes(v));
        v->cblock = -1;
        voice_measure(v);
    }
    UNLOCK();
}

void raw2_audio_voice_category(int id, int cat)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && cat >= 0 && cat < RAW2_CAT_COUNT) v->cat = cat;
    UNLOCK();
}

void raw2_audio_voice_volume(int id, int mb)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) v->volume = mb;
    UNLOCK();
}

void raw2_audio_voice_headroom(int id, int mb)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) v->headroom = mb < 0 ? 0 : mb;
    UNLOCK();
}

/* The console's pitch: 4096 to the octave, 0 = 48000 Hz. */
int raw2_audio_rate_pitch(int hz)
{
    return hz == RAW2_AUDIO_RATE || hz <= 0 ? 0 : (int)lrint(4096.0 * log2((double)hz / RAW2_AUDIO_RATE));
}

void raw2_audio_voice_pitch(int id, int pitch)
{
    Voice *v;
    if (pitch < -32767) pitch = -32767;
    if (pitch > 8191) pitch = 8191;
    LOCK();
    /* the format's own pitch means the format's own rate, without rounding */
    if ((v = vget(id)) != NULL)
        v->freq = pitch == raw2_audio_rate_pitch(v->rate) ? 0.0 : RAW2_AUDIO_RATE * exp2((double)pitch / 4096.0);
    UNLOCK();
}

void raw2_audio_voice_3d(int id, int mode, const float pos[3], float min_dist, float max_dist)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) {
        v->mode3d = (mode < 0 || mode > 2) ? 2 : mode;
        if (pos) memcpy(v->pos, pos, sizeof v->pos);
        if (min_dist > 0.0f) v->mind = min_dist;
        if (max_dist > 0.0f) v->maxd = max_dist;
    }
    UNLOCK();
}

void raw2_audio_voice_envelope(int id, int start, int delay, int attack, int hold, int decay, int sustain, int release)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) {
        uint32_t *e = v->env_end;
        e[0] = start == 1 ? (uint32_t)(delay & 0xFFF) * 512u : 0;
        e[1] = e[0] + (start == 1 || start == 2 ? (uint32_t)(attack & 0xFFF) * 512u : 0);
        e[2] = e[1] + (uint32_t)(hold & 0xFFF) * 512u;
        e[3] = e[2] + (uint32_t)(decay & 0xFFF) * 512u;
        v->env_sustain = (float)(sustain & 0xFF) / 255.0f;
        v->env = start != 0 && (e[1] || sustain < 255);      /* straight to full level is no envelope */
        v->env_t = 0;
        v->env_release = start ? (uint32_t)(release & 0xFFF) * 512u : 0;
    }
    UNLOCK();
}

void raw2_audio_voice_release(int id)
{
    Voice *v;
    int now = 0;
    LOCK();
    if ((v = vget(id)) != NULL && v->playing && !v->releasing) {
        if (!v->env_release) now = 1;
        else {
            v->releasing = 1; v->rel_t = 0;
            if (s_log) alog("release #%d: fades out over %.2f s%s", id, (double)v->env_release / RAW2_AUDIO_RATE,
                            v->looping ? "" : " (not a loop)");
            if (s_log && v->looping) alog("     #%d had started again %u times", id, v->wraps);
        }
    }
    UNLOCK();
    if (now) raw2_audio_voice_stop(id);
}

void raw2_audio_voice_rolloff(int id, float rolloff)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && rolloff >= 0.0f) v->rolloff = rolloff;
    UNLOCK();
}

void raw2_audio_voice_data(int id, const void *data, uint32_t bytes)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream) {
        v->data = (const uint8_t *)data;
        v->bytes = data ? bytes : 0;
        v->loop_start = v->loop_end = 0;
        v->cblock = -1;
        v->idx = 0; v->primed = 0; v->ended = 0;
        if (v->playing) voice_cut(v);
        if (!data) v->playing = 0;
        voice_measure(v);
    }
    UNLOCK();
}

void raw2_audio_voice_play(int id, int looping)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream) {
        v->looping = looping;
        v->releasing = 0;
        if (!v->playing) {
            v->playing = 1;
            v->ended = 0;
            if (!v->primed) { v->gain_set = 0; v->env_t = 0; }     /* a fresh start does not ramp */
            v->wraps = 0;
            if (s_log) {
                float gl, gr;
                voice_gains(v, &gl, &gr);
                alog("play #%d %s %d Hz %dch %.2f s vol %d %s%s gain L %.3f R %.3f", id,
                     v->tag == RAW2_FMT_XBOX_ADPCM ? "ADPCM" : "PCM", (int)(v->freq > 0 ? v->freq : v->rate),
                     v->channels, (double)v->frames / (double)((int)(v->freq > 0 ? v->freq : v->rate)), v->volume,
                     v->cat == RAW2_CAT_SPEECH ? "speech" : v->cat == RAW2_CAT_MUSIC ? "music" : "effect",
                     looping ? " loop" : "", gl, gr);
                if (v->mode3d != 2)
                    alog("     #%d 3D mode %d at %.1f %.1f %.1f, listener %.1f %.1f %.1f front %.2f %.2f %.2f, min %.0f max %.0f",
                         id, v->mode3d, v->pos[0], v->pos[1], v->pos[2], s_lpos[0], s_lpos[1], s_lpos[2],
                         s_lfront[0], s_lfront[1], s_lfront[2], v->mind, v->maxd);
            }
        }
    }
    UNLOCK();
}

void raw2_audio_voice_stop(int id)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream) {
        if (s_log && v->playing && v->looping)
            alog("stop #%d: the loop had started again %u times", id, v->wraps);
        else if (s_log && v->playing && v->frames)
            alog("stop #%d: cut off at %.2f of %.2f s", id, (double)v->idx / (double)v->rate,
                 (double)v->frames / (double)v->rate);
        if (v->playing) voice_cut(v);
        v->playing = 0; v->releasing = 0;
    }
    UNLOCK();
}

void raw2_audio_voice_rewind(int id)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream) { if (v->playing) voice_cut(v); v->idx = 0; v->primed = 0; v->ended = 0; }
    UNLOCK();
}

int raw2_audio_voice_playing(int id)
{
    Voice *v;
    int r = 0;
    LOCK();
    if ((v = vget(id)) != NULL) r = v->is_stream ? (v->qcount > 0 && !v->paused) : v->playing;
    UNLOCK();
    return r;
}

uint32_t raw2_audio_voice_cursor(int id)
{
    Voice *v;
    uint32_t r = 0;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream && v->frames) {
        /* idx is half a filter ahead of what is being heard */
        uint32_t f = v->idx > RS_TAPS / 2 ? v->idx - RS_TAPS / 2 : 0;
        if (f >= v->frames) f = v->frames - 1;
        r = v->tag == RAW2_FMT_XBOX_ADPCM ? (uint32_t)((uint64_t)f * (uint32_t)v->block / 64u)
                                          : f * frame_bytes(v);
    }
    UNLOCK();
    return r;
}

static uint32_t bytes_to_frames(const Voice *v, uint32_t b)
{
    if (v->tag == RAW2_FMT_XBOX_ADPCM)
        return v->block ? b / (uint32_t)v->block * 64u : 0;
    return b / frame_bytes(v);
}

/* A buffer's loop region, in bytes of its data; 0 bytes: all of it. */
void raw2_audio_voice_loop(int id, uint32_t start, uint32_t bytes)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream) {
        v->loop_start = bytes ? bytes_to_frames(v, start) : 0;
        v->loop_end = bytes ? bytes_to_frames(v, start + bytes) : 0;
    }
    UNLOCK();
}

void raw2_audio_voice_pan(int id, float l, float r)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL) { v->panl = l; v->panr = r; }
    UNLOCK();
}

void raw2_audio_voice_seek(int id, uint32_t byte)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && !v->is_stream) { if (v->playing) voice_cut(v); v->idx = bytes_to_frames(v, byte); v->primed = 0; v->ended = 0; }
    UNLOCK();
}

/* ADPCM packets are decoded here, as they arrive: the packets a title sends
 * need not end where a block does, so the start of a split block is kept for
 * the next one. */
static uint32_t adpcm_packet(Voice *v, const uint8_t *in, uint32_t n, int16_t *out)
{
    uint32_t block = (uint32_t)v->channels * 36u, made = 0;
    while (n) {
        const uint8_t *b = in;
        int f, c;
        if (v->ncarry || n < block) {
            uint32_t take = block - v->ncarry;
            if (take > n) take = n;
            memcpy(v->carry + v->ncarry, in, take);
            v->ncarry += take;
            in += take; n -= take;
            if (v->ncarry < block) break;
            v->ncarry = 0;
            b = v->carry;
        } else {
            in += block; n -= block;
        }
        adpcm_decode(v, b);
        for (f = 0; f < 64; f++)
            for (c = 0; c < v->channels; c++)
                out[made++] = v->cache[c][f];
    }
    return made * 2;
}

int raw2_audio_stream_submit_fn(int id, const void *data, uint32_t bytes,
                                volatile uint32_t *status, volatile uint32_t *completed,
                                raw2_packet_fn fn, uint32_t u1, uint32_t u2, uint32_t u3)
{
    Voice *v;
    int ok = 0;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream && v->qcount < MAX_PACKETS) {
        Packet *p = &v->q[(v->qhead + v->qcount) % MAX_PACKETS];
        int ad = v->tag == RAW2_FMT_XBOX_ADPCM;
        p->data = (uint8_t *)malloc(ad ? (bytes / 36u + 2u) * 128u + 256u : bytes ? bytes : 1);
        if (p->data) {
            p->given = bytes;
            if (ad)
                bytes = adpcm_packet(v, (const uint8_t *)data, bytes, (int16_t *)p->data);
            else if (bytes)
                memcpy(p->data, data, bytes);
            p->bytes = bytes;
            p->status = status;
            p->completed = completed;
            p->fn = fn; p->u1 = u1; p->u2 = u2; p->u3 = u3;
            if (status) *status = PKT_PENDING;
            if (completed) *completed = 0;
            v->qbytes += bytes;
            v->qcount++;
            ok = 1;
        }
    }
    UNLOCK();
    return ok;
}

int raw2_audio_stream_submit(int id, const void *data, uint32_t bytes,
                             volatile uint32_t *status, volatile uint32_t *completed)
{
    return raw2_audio_stream_submit_fn(id, data, bytes, status, completed, NULL, 0, 0, 0);
}

uint32_t raw2_audio_stream_starves(int id)
{
    Voice *v;
    uint32_t r = 0;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream) r = v->starves;
    UNLOCK();
    return r;
}

uint64_t raw2_audio_stream_skipped(int id)
{
    Voice *v;
    uint64_t r = 0;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream) r = v->skipped;
    UNLOCK();
    return r;
}

void raw2_audio_stream_flush(int id)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream) {
        voice_cut(v);
        v->fed = 0;                  /* running dry after a flush is not a starve */
        v->late = 0; v->debt = 0.0;
        while (v->qcount) packet_done(v, PKT_FLUSHED);
        v->ncarry = 0;
        v->primed = 0; v->ended = 0;
    }
    UNLOCK();
}

void raw2_audio_stream_pause(int id, int paused)
{
    Voice *v;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream) { if (paused && !v->paused) voice_cut(v); v->paused = paused != 0; }
    UNLOCK();
}

int raw2_audio_stream_queued(int id)
{
    Voice *v;
    int r = 0;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream) r = v->qcount;
    UNLOCK();
    return r;
}

uint64_t raw2_audio_stream_played(int id)
{
    Voice *v;
    uint64_t r = 0;
    LOCK();
    if ((v = vget(id)) != NULL && v->is_stream) r = v->played;
    UNLOCK();
    return r;
}

/* Logs: streams that ran dry while playing, and the device's own gaps. */
unsigned long long raw2_audio_dry_count(void) { return s_underruns + s_glitches; }

void raw2_audio_stats(struct raw2_audio_stats *out)
{
    int i;
    memset(out, 0, sizeof *out);
    LOCK();
    for (i = 0; i < MAX_VOICES; i++) {
        if (!s_voice[i].used) continue;
        out->voices++;
        if (s_voice[i].is_stream) out->streams++;
        if (s_voice[i].playing && !s_voice[i].paused &&
            (s_voice[i].is_stream ? s_voice[i].qcount > 0 : 1)) out->playing++;
    }
    out->frames_mixed = (uint64_t)s_clock;
    out->frames_clipped = s_clipped;
    out->underruns = s_underruns;
    out->device_restarts = s_restarts;
    out->stalled_frames = s_stalled;
    out->device_glitches = s_glitches;
    out->peak = s_peak;
    s_peak = 0.0f;
    UNLOCK();
}
