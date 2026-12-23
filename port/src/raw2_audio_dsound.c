/* raw2_audio_dsound.c - the game's Xbox DirectSound, on the port's mixer.
 *
 * On the console the DSOUND library drives the MCPX audio chip. Here the
 * library is cut off at its API: every entry point the game calls (the flat
 * C functions, and the IDirectSoundStream methods reached through the vtable)
 * is replaced by a host function below. Nothing under them (CMcpxAPU, voices,
 * the DSP image) runs any more. See docs/audio.md for the full list and how
 * the game uses each call.
 *
 * How the replacement is linked: each function is listed in
 * port/src/manual_functions.json, so the recompiler leaves its body out and
 * the name becomes an undefined symbol; "/alternatename" then points it at the
 * host function here. Until the translated code has been regenerated with
 * that list the original body is still in raw2_recomp.lib and wins, so this
 * file links either way (and the port has no sound before the regen).
 *
 * Calling convention: everything is stdcall, `this` first. [esp] is the
 * return address, the arguments follow, the callee pops them.
 */
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "raw2.h"
#include "raw2_audio.h"

extern uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);

#define HOOK(name) \
    void raw2_ds_##name(void); \
    __pragma(comment(linker, "/alternatename:" #name "=raw2_ds_" #name)) \
    void raw2_ds_##name(void)

/* ---- guest-side objects ----------------------------------------------------
 * The game only ever holds these as opaque handles (and, for streams, calls
 * through the vtable in the first word). One 24-byte slot each
 * (the game runs within some 200 KB of its memory's end: keep this small):
 *   +0  streams: the game's own IDirectSoundStream vtable, whose entries are
 *       the functions replaced below; buffers: 8 bytes before the slot, so
 *       that its +0x18 is the slot's +16
 *   +4  magic   +8  mixer voice id   +12 reference count
 *   +16 buffers: the pitch of the format's own rate. The game's pitch
 *       function (0x000241B0) reads it straight out of the library's object,
 *       as [[buffer] + 0x18]. */
#define SLOTS            256           /* as many voices as the console has */
#define SLOT_SIZE        24
#define SLOT_PITCH       16
#define MAGIC_DEVICE     0x44565442u      /* 'BTVD' */
#define MAGIC_BUFFER     0x42565442u      /* 'BTVB' */
#define MAGIC_STREAM     0x53565442u      /* 'RAW2' */
#define STREAM_VTABLE    0x0024DB20u      /* ??_7CDirectSoundStream@DirectSound@@6BIDirectSoundStream@@@ */

#define DS_OK                 0u
#define DSERR_OUTOFMEMORY     0x8007000Eu
#define DSERR_INVALIDPARAM    0x80070057u
#define DSBSTATUS_PLAYING     0x00000001u
#define DSBSTATUS_LOOPING     0x00000004u
#define DSBPLAY_LOOPING       0x00000001u
#define DSBPLAY_FROMSTART     0x00000002u
#define DSBCAPS_CTRL3D        0x00000010u
#define HEADROOM_2D           600         /* the library lowers every voice but 3D ones by 6 dB */
#define DSSTREAMSTATUS_READY    0x00000001u
#define DSSTREAMSTATUS_PLAYING  0x00010000u
#define DSSTREAMSTATUS_PAUSED   0x00020000u
#define DSSTREAMSTATUS_STARVED  0x00040000u
#define DS3D_DEFERRED         1u

static uint32_t s_pool, s_device, s_fx_desc;
static uint8_t  s_slot_used[SLOTS];
static uint32_t s_stream_max[SLOTS];
static struct { uint32_t fn, ctx; } s_stream_cb[SLOTS];     /* a stream's packet callback */

/* Packets that are done: the mixer's thread notes them here, and the game's
 * callbacks are called from DirectSoundDoWork (as the console's library does,
 * on the thread that calls it). Packets without a callback may carry an event
 * to signal. */
#define DONE_RING 1024
static struct { uint32_t fn, ctx, pkt, status; } s_done[DONE_RING];
static volatile LONG s_done_w, s_done_r;

static void packet_note(uint32_t fn, uint32_t ctx, uint32_t pkt, uint32_t status)
{
    LONG w = s_done_w;
    if (!fn) {
        extern long __stdcall xbox_NtSetEvent(HANDLE h, LONG *prev);
        if (pkt) xbox_NtSetEvent((HANDLE)(uintptr_t)pkt, NULL);
        return;
    }
    if (w - s_done_r >= DONE_RING) return;
    s_done[w % DONE_RING].fn = fn; s_done[w % DONE_RING].ctx = ctx;
    s_done[w % DONE_RING].pkt = pkt; s_done[w % DONE_RING].status = status;
    InterlockedExchange(&s_done_w, w + 1);
}

/* Game thread. */
static void callbacks_run(void)
{
    while (s_done_r != s_done_w) {
        LONG r = s_done_r % DONE_RING;
        uint32_t fn = s_done[r].fn, ctx = s_done[r].ctx, pkt = s_done[r].pkt, st = s_done[r].status;
        uint32_t esp = g_esp, eax = g_eax, ecx = g_ecx, edx = g_edx;
        recomp_func_t f;
        InterlockedIncrement(&s_done_r);
        if (!(f = recomp_lookup(fn))) continue;
        PUSH32(g_esp, st); PUSH32(g_esp, pkt); PUSH32(g_esp, ctx); PUSH32(g_esp, 0);
        f();
        g_esp = esp; g_eax = eax; g_ecx = ecx; g_edx = edx;
    }
}
static CRITICAL_SECTION s_cs;
static int      s_ready;
static uint8_t  s_synch[SLOTS];             /* streams waiting for SynchPlayback */
static int      s_trace = -1;               /* RAW2_AUDIO_LOG: stream traffic, once a second */
static struct { uint32_t packets, bytes, starves; uint64_t at; } s_tr[SLOTS];

/* the listener as the game last set it, pushed to the mixer on commit */
static float    s_lpos[3], s_lfront[3] = { 0, 0, 1 }, s_ltop[3] = { 0, 1, 0 };
static float    s_distance = 1.0f, s_rolloff = 1.0f;

static void log_line(const char *line) { raw2_log("audio", "%s", line); }

static void dlog(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    log_line(line);
}

static void ret_stdcall(uint32_t result, uint32_t arg_bytes)
{
    g_eax = result;
    g_esp += 4 + arg_bytes;
}

static uint32_t arg(int i) { return MEM32(g_esp + 4 + 4 * (uint32_t)i); }

static float farg(int i)
{
    uint32_t v = arg(i);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static float memf(uint32_t va)
{
    uint32_t v = MEM32(va);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

/* ---- settings ---------------------------------------------------------------
 * [audio] master / music / effects / speech, 0..100 (Menu area's store). The
 * slider is squared so that the middle of the range sounds like half volume. */
static float pct_gain(const char *key)
{
    int p = raw2_setting_int("audio", key, 100);
    float g;
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    g = (float)p / 100.0f;
    return g * g;
}

static void apply_settings(const char *section, const char *key, void *user)
{
    (void)section; (void)key; (void)user;
    raw2_audio_set_master(pct_gain("master"));
    raw2_audio_set_category(RAW2_CAT_MUSIC, pct_gain("music"));
    raw2_audio_set_category(RAW2_CAT_EFFECTS, pct_gain("effects"));
    raw2_audio_set_category(RAW2_CAT_SPEECH, pct_gain("speech"));
}

static void at_exit(void) { raw2_audio_shutdown(); }

/* Start the mixer and read the volume settings. Also called by the WMA
 * self-test, which has no DirectSoundCreate. */
void raw2_audio_start(int flags)
{
    if (s_ready) return;
    InitializeCriticalSection(&s_cs);
    raw2_audio_set_log(log_line);
    { const char *e = getenv("RAW2_AUDIO_LOG"); s_trace = e && *e && *e != '0'; }
    raw2_audio_init(flags);
    apply_settings(NULL, NULL, NULL);
    raw2_setting_on_change("audio", NULL, apply_settings, NULL);
    atexit(at_exit);
    s_ready = 1;
}

/* ---- slots ----------------------------------------------------------------- */

static uint32_t slot_new(uint32_t magic, int voice)
{
    uint32_t i, va = 0;
    EnterCriticalSection(&s_cs);
    if (!s_pool) {
        s_pool = xbox_HeapAlloc(SLOTS * SLOT_SIZE + 64, 16);
        if (s_pool) {
            memset((void *)XBOX_PTR(s_pool), 0, SLOTS * SLOT_SIZE + 64);
            s_fx_desc = s_pool + SLOTS * SLOT_SIZE;      /* an empty DSEFFECTIMAGEDESC */
        }
    }
    for (i = 0; s_pool && i < SLOTS; i++) {
        if (!s_slot_used[i]) {
            s_slot_used[i] = 1;
            va = s_pool + i * SLOT_SIZE;
            MEM32(va) = magic == MAGIC_STREAM ? STREAM_VTABLE : va + SLOT_PITCH - 0x18;
            MEM32(va + SLOT_PITCH) = 0;
            MEM32(va + 4) = magic;
            MEM32(va + 8) = (uint32_t)voice;
            MEM32(va + 12) = 1;
            break;
        }
    }
    LeaveCriticalSection(&s_cs);
    return va;
}

/* The mixer voice behind a guest handle, or -1. */
static int voice_of(uint32_t va, uint32_t magic)
{
    if (!s_pool || va < s_pool || va >= s_pool + SLOTS * SLOT_SIZE || ((va - s_pool) % SLOT_SIZE))
        return -1;
    if (!s_slot_used[(va - s_pool) / SLOT_SIZE] || MEM32(va + 4) != magic)
        return -1;
    return (int)MEM32(va + 8);
}

static uint32_t slot_addref(uint32_t va)
{
    return ++MEM32(va + 12);
}

static uint32_t slot_release(uint32_t va, uint32_t magic)
{
    int v = voice_of(va, magic);
    uint32_t n;
    if (v < 0 && magic != MAGIC_DEVICE) return 0;
    if (magic == MAGIC_DEVICE && (va != s_device || !va)) return 0;
    n = MEM32(va + 12);
    if (n) n--;
    MEM32(va + 12) = n;
    if (n == 0 && magic != MAGIC_DEVICE) {       /* the device handle stays valid */
        raw2_audio_voice_free(v);
        MEM32(va + 4) = 0;
        s_slot_used[(va - s_pool) / SLOT_SIZE] = 0;
    }
    return n;
}

/* WAVEFORMATEX in game memory -> the voice's format. Returns 0 if unsupported. */
static int set_format(int v, uint32_t wfx)
{
    uint32_t tag, ch, rate, block, bits;
    if (!wfx) return 0;
    tag = MEM16(wfx); ch = MEM16(wfx + 2); rate = MEM32(wfx + 4);
    block = MEM16(wfx + 12); bits = MEM16(wfx + 14);
    if ((tag != RAW2_FMT_PCM && tag != RAW2_FMT_XBOX_ADPCM) || ch < 1 || ch > 2) {
        dlog("unsupported sound format: tag 0x%04X, %u channels, %u Hz", tag, ch, rate);
        return 0;
    }
    raw2_audio_voice_format(v, (int)tag, (int)ch, (int)rate, (int)bits, (int)block);
    return 1;
}

/* ---- the device ------------------------------------------------------------ */

/* HRESULT DirectSoundCreate(LPGUID, LPDIRECTSOUND *ppDS, LPUNKNOWN) */
HOOK(DirectSoundCreate_001D4FDE)
{
    uint32_t pp = arg(1);
    raw2_audio_start(0);
    if (!s_device) {
        s_device = slot_new(MAGIC_DEVICE, -1);
        dlog("DirectSound replaced by the port's mixer (XAudio2 output)");
    } else {
        slot_addref(s_device);
    }
    if (pp) MEM32(pp) = s_device;
    ret_stdcall(s_device ? DS_OK : DSERR_OUTOFMEMORY, 12);
}

HOOK(IDirectSound_Release_001D2B87)
{
    ret_stdcall(slot_release(arg(0), MAGIC_DEVICE), 4);
}

HOOK(DirectSoundUseFullHRTF_001D2BB3)           { ret_stdcall(DS_OK, 0); }

/* The mixer runs on its own thread; there is no work to pump. */
HOOK(DirectSoundDoWork_001D3AAE)
{
    callbacks_run();
    ret_stdcall(DS_OK, 0);
}

/* HRESULT DownloadEffectsImage(pDS, pvImage, dwSize, pImageLoc, ppImageDesc)
 * dsstdfx.bin is DSP microcode for the console's effects processor (reverb
 * sends, the 3D cross-talk filters). It is not run; see docs/audio.md. */
HOOK(IDirectSound_DownloadEffectsImage_001D3900)
{
    uint32_t pp = arg(4);
    if (pp) MEM32(pp) = s_fx_desc;
    ret_stdcall(DS_OK, 20);
}

/* HRESULT GetTime(pDS, REFERENCE_TIME *prt): the audio clock in 100 ns units. */
HOOK(IDirectSound_GetTime_001D38E4)
{
    uint32_t p = arg(1);
    uint64_t t = raw2_audio_clock() * 625u / 3u;       /* frames at 48 kHz -> 100 ns */
    if (p) { MEM32(p) = (uint32_t)t; MEM32(p + 4) = (uint32_t)(t >> 32); }
    ret_stdcall(DS_OK, 8);
}

static void listener_push(void)
{
    raw2_audio_listener(s_lpos, s_lfront, s_ltop);
    raw2_audio_listener_factors(s_distance, s_rolloff);
}

HOOK(IDirectSound_SetPosition_001D4A61)
{
    s_lpos[0] = farg(1); s_lpos[1] = farg(2); s_lpos[2] = farg(3);
    if (arg(4) != DS3D_DEFERRED) listener_push();
    ret_stdcall(DS_OK, 20);
}

HOOK(IDirectSound_SetOrientation_001D4A17)
{
    s_lfront[0] = farg(1); s_lfront[1] = farg(2); s_lfront[2] = farg(3);
    s_ltop[0] = farg(4); s_ltop[1] = farg(5); s_ltop[2] = farg(6);
    if (arg(7) != DS3D_DEFERRED) listener_push();
    ret_stdcall(DS_OK, 32);
}

HOOK(IDirectSound_SetDistanceFactor_001D49CF)
{
    s_distance = farg(1);
    if (arg(2) != DS3D_DEFERRED) listener_push();
    ret_stdcall(DS_OK, 12);
}

HOOK(IDirectSound_SetRolloffFactor_001D4A96)
{
    s_rolloff = farg(1);
    if (arg(2) != DS3D_DEFERRED) listener_push();
    ret_stdcall(DS_OK, 12);
}

/* Doppler shift, listener velocity and the I3DL2 reverb are not modelled. */
HOOK(IDirectSound_SetDopplerFactor_001D49F3)    { ret_stdcall(DS_OK, 12); }
HOOK(IDirectSound_SetI3DL2Listener_001D4ABA)    { ret_stdcall(DS_OK, 12); }

HOOK(IDirectSound_CommitDeferredSettings_001D4136)
{
    listener_push();
    ret_stdcall(DS_OK, 4);
}

/* ---- buffers --------------------------------------------------------------- */

/* 3D sources: the game sets position, minimum and maximum distance and the
 * roll-off one by one. */
static struct { float pos[3], mind, maxd, rolloff; int on; } s_3d[512];

/* What each mix bin is worth left and right on two speakers. 0 to 5 are the
 * speakers (left, right, centre, low, rear left, rear right).
 *
 * 11 to 16 are sends to the console's effects processor, and every sound
 * effect of this game goes to one of them and nowhere else: SeTable.csv's Dsp
 * column + 10. The program there (Sound/rawdsp.bin, not run here) gives each
 * a fixed place among the speakers; its parameter blocks say
 *   11 voices, crowd shouts   centre 1.0                        + echo/reverb unit
 *   12 the crowd's loops      only through a reverb, all round
 *   13 menu, cards            centre 1.0                        + echo unit
 *   14 referees               left/right 0.5, centre 1.0        + echo unit
 *   15 blows, steps, gong     left/right 0.5, centre 0.8, rear 0.2
 *   16 the crowd close by     rear left 0.6, rear right 0.5
 * and here that is folded to stereo with centre and rear at 0.707. The echo
 * and reverb units are not modelled; 12 gets a level of our own choice. */
static const float s_bin[17][2] = {
    { 1.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f },
    { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f },
    { 0.707f, 0.707f },                                      /* 11 */
    { 0.5f, 0.5f },
    { 0.707f, 0.707f },
    { 0.499f + 0.707f, 0.499f + 0.707f },
    { 0.5f + 0.8f * 0.707f + 0.2f * 0.707f, 0.5f + 0.8f * 0.707f + 0.2f * 0.707f },
    { 0.6f * 0.707f, 0.5f * 0.707f },
};

/* Where a set of mix bins puts a voice. NULL is the library's default: front
 * left and right at full. DSMIXBINS { dwCount, { dwMixBin, lVolume } * }. */
static void mixbins(int v, uint32_t mb)
{
    uint32_t n, pairs, i;
    float l = 0.0f, r = 0.0f;
    if (v < 0) return;
    if (!mb || (n = MEM32(mb) & 0xFF) == 0 || n > 8 || (pairs = MEM32(mb + 4)) == 0) {
        raw2_audio_voice_pan(v, 1.0f, 1.0f);
        return;
    }
    for (i = 0; i < n; i++) {
        uint32_t bin = MEM32(pairs + i * 8);
        int32_t mbel = (int32_t)MEM32(pairs + i * 8 + 4);
        float g = mbel <= -6400 ? 0.0f : powf(10.0f, (float)mbel / 2000.0f);
        if (s_trace > 0) dlog("ds   #%d mix bin %u at %d", v, bin, mbel);
        if (bin < 17) {
            if (g * s_bin[bin][0] > l) l = g * s_bin[bin][0];
            if (g * s_bin[bin][1] > r) r = g * s_bin[bin][1];
        }
    }
    raw2_audio_voice_pan(v, l, r);
}

/* HRESULT CreateSoundBuffer(pDS, const DSBUFFERDESC *, LPDIRECTSOUNDBUFFER *, LPUNKNOWN)
 * DSBUFFERDESC { dwSize, dwFlags, dwBufferBytes, lpwfxFormat, lpMixBins, dwInputMixBin }
 * The game always asks for 0 bytes and attaches its sample with SetBufferData. */
HOOK(IDirectSound_CreateSoundBuffer_001D4E14)
{
    uint32_t desc = arg(1), pp = arg(2), va = 0, hr = DSERR_INVALIDPARAM;
    int v;
    if (pp) MEM32(pp) = 0;
    if (desc && pp) {
        v = raw2_audio_voice_new(0);
        if (v < 0) {
            hr = DSERR_OUTOFMEMORY;
        } else if (!set_format(v, MEM32(desc + 12)) || (va = slot_new(MAGIC_BUFFER, v)) == 0) {
            raw2_audio_voice_free(v);
        } else {
            uint32_t flags = MEM32(desc + 4);
            raw2_audio_voice_headroom(v, flags & DSBCAPS_CTRL3D ? 0 : HEADROOM_2D);
            if (v < 512) { memset(&s_3d[v], 0, sizeof s_3d[v]); s_3d[v].on = (flags & DSBCAPS_CTRL3D) != 0; s_3d[v].rolloff = 1.0f; }
            MEM32(va + SLOT_PITCH) = (uint32_t)raw2_audio_rate_pitch((int)MEM32(MEM32(desc + 12) + 4));
            mixbins(v, MEM32(desc + 16));
            MEM32(pp) = va;
            hr = DS_OK;
        }
    }
    ret_stdcall(hr, 16);
}

HOOK(IDirectSoundBuffer_Release_001D2B9D)
{
    ret_stdcall(slot_release(arg(0), MAGIC_BUFFER), 4);
}

/* HRESULT SetBufferData(pBuffer, LPVOID pvData, DWORD dwBytes): the sample
 * stays in game memory and is decoded from there as it plays. (NULL, 0)
 * detaches it; the game does that before it frees a sample. */
HOOK(IDirectSoundBuffer_SetBufferData_001D4ADA)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    uint32_t data = arg(1), bytes = arg(2);
    if (s_trace && v >= 0) dlog("ds   #%d SetBufferData %08X %u bytes", v, data, bytes);
    if (v >= 0) {
        if (!data || !bytes) {
            raw2_audio_voice_data(v, NULL, 0);
        } else {
            raw2_audio_voice_data(v, (const void *)XBOX_PTR(data), bytes);
        }
    }
    ret_stdcall(DS_OK, 12);
}

/* HRESULT Play(pBuffer, dwReserved1, dwReserved2, dwFlags) */
HOOK(IDirectSoundBuffer_Play_001D39AF)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (s_trace && v >= 0)
        dlog("ds   #%d Play flags %x%s", v, arg(3), raw2_audio_voice_playing(v) ? " (already playing)" : "");
    if (v >= 0) {
        if (arg(3) & DSBPLAY_FROMSTART) raw2_audio_voice_rewind(v);
        raw2_audio_voice_play(v, (arg(3) & DSBPLAY_LOOPING) != 0);
    }
    ret_stdcall(DS_OK, 16);
}

HOOK(IDirectSoundBuffer_Stop_001D39D3)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (s_trace && v >= 0)
        dlog("ds   #%d Stop%s", v, raw2_audio_voice_playing(v) ? "" : " (not playing)");
    if (v >= 0) raw2_audio_voice_stop(v);
    ret_stdcall(DS_OK, 4);
}

HOOK(IDirectSoundBuffer_GetStatus_001D3A2F)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    uint32_t p = arg(1);
    if (p) MEM32(p) = (v >= 0 && raw2_audio_voice_playing(v)) ? DSBSTATUS_PLAYING : 0;
    ret_stdcall(DS_OK, 8);
}

/* HRESULT GetCurrentPosition(pBuffer, LPDWORD pdwPlay, LPDWORD pdwWrite), in bytes */
HOOK(IDirectSoundBuffer_GetCurrentPosition_001D3A67)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    uint32_t play = arg(1), write = arg(2), pos = v >= 0 ? raw2_audio_voice_cursor(v) : 0;
    if (play) MEM32(play) = pos;
    if (write) MEM32(write) = pos;
    ret_stdcall(DS_OK, 12);
}

HOOK(IDirectSoundBuffer_SetVolume_001D393F)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0) raw2_audio_voice_volume(v, (int32_t)arg(1));
    ret_stdcall(DS_OK, 8);
}

/* HRESULT SetPitch(pBuffer, LONG lPitch): 4096 to the octave, 0 = 48000 Hz.
 * The hook's name is the name scan's guess and is wrong: the wrapper at
 * 0x001D395B calls CDirectSoundVoice::SetPitch (0x001D2E9B). Taken for
 * SetHeadroom it lowered every sound effect by up to 82 dB. */
HOOK(IDirectSoundBuffer_SetHeadroom_001D395B)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0) {
        raw2_audio_voice_pitch(v, (int32_t)arg(1));
        if (s_trace && (int32_t)arg(1) != (int32_t)MEM32(arg(0) + SLOT_PITCH))
            dlog("ds   #%d pitch %d (the format's is %d)", v, (int32_t)arg(1), (int32_t)MEM32(arg(0) + SLOT_PITCH));
    }
    ret_stdcall(DS_OK, 8);
}

HOOK(IDirectSoundBuffer_SetMixBinVolumes_001D3993)
{
    mixbins(voice_of(arg(0), MAGIC_BUFFER), arg(1));
    ret_stdcall(DS_OK, 8);
}

HOOK(IDirectSoundStream_SetMixBinVolumes_001D3A8C)
{
    mixbins(voice_of(arg(0), MAGIC_STREAM), arg(1));
    ret_stdcall(DS_OK, 8);
}

/* HRESULT SetEG(pBuffer, LPCDSENVELOPEDESC): the volume envelope, from
 * SeTable.csv's Attack/Hold/Decay/Sustain columns. The hook's name is wrong
 * here too: the function under the wrapper (0x001D93BB) packs these times
 * into the voice's envelope registers.
 * DSENVELOPEDESC { dwEG (1 = amplitude), dwMode, dwDelay, dwAttack, dwHold,
 *                  dwDecay, dwRelease, dwSustain, lPitchScale, lFilterCutOff } */
HOOK(IDirectSoundBuffer_SetFilter_001D3977)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    uint32_t d = arg(1);
    if (v >= 0 && d && MEM32(d) == 1) {
        raw2_audio_voice_envelope(v, (int)MEM32(d + 4), (int)MEM32(d + 8), (int)MEM32(d + 12),
                                  (int)MEM32(d + 16), (int)MEM32(d + 20), (int)MEM32(d + 28), (int)MEM32(d + 24));
        if (s_trace > 0 && (MEM32(d + 4) != 3 || MEM32(d + 20) || MEM32(d + 28) != 255))
            dlog("ds   #%d envelope: start %u delay %u attack %u hold %u decay %u release %u sustain %u", v, MEM32(d + 4),
                 MEM32(d + 8), MEM32(d + 12), MEM32(d + 16), MEM32(d + 20), MEM32(d + 24), MEM32(d + 28));
    }
    ret_stdcall(DS_OK, 8);
}

/* HRESULT StopEx(pBuffer, REFERENCE_TIME, dwFlags): now, whatever the time says
 * (the game gives 0). Flag 1 = DSBSTOPEX_ENVELOPE: the sound goes through its
 * envelope's release, and counts as playing until that is over. */
HOOK(IDirectSoundBuffer_StopEx_001D39EB)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0) { if (arg(3) & 1) raw2_audio_voice_release(v); else raw2_audio_voice_stop(v); }
    ret_stdcall(DS_OK, 16);
}

/* HRESULT SetLoopRegion(pBuffer, dwLoopStart, dwLoopLength), bytes */
HOOK(IDirectSoundBuffer_SetLoopRegion_001D3A0F)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0) raw2_audio_voice_loop(v, arg(1), arg(2));
    ret_stdcall(DS_OK, 12);
}

HOOK(IDirectSoundBuffer_SetCurrentPosition_001D3A4B)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0) raw2_audio_voice_seek(v, arg(1));
    ret_stdcall(DS_OK, 8);
}

static void push_3d(int v)
{
    if (v >= 0 && v < 512 && s_3d[v].on) {
        raw2_audio_voice_3d(v, 0, s_3d[v].pos, s_3d[v].mind, s_3d[v].maxd);
        raw2_audio_voice_rolloff(v, s_3d[v].rolloff);
    }
}

HOOK(IDirectSoundBuffer_SetPosition_001D4196)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0 && v < 512) {
        s_3d[v].pos[0] = farg(1); s_3d[v].pos[1] = farg(2); s_3d[v].pos[2] = farg(3);
        push_3d(v);
    }
    ret_stdcall(DS_OK, 20);
}

HOOK(IDirectSoundBuffer_SetMinDistance_001D4172)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0 && v < 512) { s_3d[v].mind = farg(1); push_3d(v); }
    ret_stdcall(DS_OK, 12);
}

HOOK(IDirectSoundBuffer_SetMaxDistance_001D414E)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0 && v < 512) { s_3d[v].maxd = farg(1); push_3d(v); }
    ret_stdcall(DS_OK, 12);
}

/* These three are one name off: by what the functions store, 0x001D41CB is
 * SetDistanceFactor (used for Doppler and for the rear speakers only),
 * 0x001D41EF is SetDopplerFactor (the game sets 0) and 0x001D4213 is
 * SetRolloffFactor, which multiplies the listener's. */
HOOK(IDirectSoundBuffer_SetRolloffFactor_001D41CB)  { ret_stdcall(DS_OK, 12); }
HOOK(IDirectSoundBuffer_SetDistanceFactor_001D41EF) { ret_stdcall(DS_OK, 12); }
HOOK(IDirectSoundBuffer_SetDopplerFactor_001D4213)
{
    int v = voice_of(arg(0), MAGIC_BUFFER);
    if (v >= 0 && v < 512) { s_3d[v].rolloff = farg(1); push_3d(v); }
    ret_stdcall(DS_OK, 12);
}
/* Streams paused with DSSTREAMPAUSE_SYNCHPLAYBACK (2) all start here, together. */
HOOK(IDirectSound_SynchPlayback_001D3927)
{
    int i;
    for (i = 0; i < SLOTS; i++)
        if (s_synch[i]) {
            int v = voice_of(s_pool + (uint32_t)i * SLOT_SIZE, MAGIC_STREAM);
            s_synch[i] = 0;
            if (v >= 0) raw2_audio_stream_pause(v, 0);
        }
    ret_stdcall(DS_OK, 4);
}

/* Per-source reverb sends (occlusion, obstruction) are not modelled. */

/* ---- streams ---------------------------------------------------------------
 * Used for the music and the announcer (Xbox ADPCM, up to 9 packets of 18432
 * bytes queued) and for WMA soundtracks from the console's hard disk. The
 * movies have no sound of their own: theirs is music files (int_*.wav). */

/* HRESULT DirectSoundCreateStream(const DSSTREAMDESC *, LPDIRECTSOUNDSTREAM *)
 * DSSTREAMDESC { dwFlags, dwMaxAttachedPackets, lpwfxFormat, lpfnCallback,
 *                lpvContext, lpMixBins } */
static uint32_t create_stream(uint32_t desc, uint32_t pp)
{
    uint32_t va = 0, hr = DSERR_INVALIDPARAM;
    int v;
    raw2_audio_start(0);
    if (pp) MEM32(pp) = 0;
    if (desc && pp) {
        v = raw2_audio_voice_new(1);
        if (v < 0) {
            hr = DSERR_OUTOFMEMORY;
        } else if (!set_format(v, MEM32(desc + 8)) || (va = slot_new(MAGIC_STREAM, v)) == 0) {
            raw2_audio_voice_free(v);
        } else {
            raw2_audio_voice_headroom(v, HEADROOM_2D);
            mixbins(v, MEM32(desc + 20));
            /* every music file is stereo, every announcer file mono */
            raw2_audio_voice_category(v, MEM16(MEM32(desc + 8) + 2) == 1 ? RAW2_CAT_SPEECH : RAW2_CAT_MUSIC);
            s_synch[(va - s_pool) / SLOT_SIZE] = 0;
            s_stream_max[(va - s_pool) / SLOT_SIZE] = MEM32(desc + 4) ? MEM32(desc + 4) : 1;
            s_stream_cb[(va - s_pool) / SLOT_SIZE].fn = MEM32(desc + 12);
            s_stream_cb[(va - s_pool) / SLOT_SIZE].ctx = MEM32(desc + 16);
            MEM32(pp) = va;
            hr = DS_OK;
            if (s_trace) {
                uint32_t w = MEM32(desc + 8);
                dlog("stream %08X: tag %u, %u Hz, %u ch, %u bits, %u packets max, flags %X", va,
                     MEM16(w), MEM32(w + 4), MEM16(w + 2), MEM16(w + 14), MEM32(desc + 4), MEM32(desc));
                memset(&s_tr[(va - s_pool) / SLOT_SIZE], 0, sizeof s_tr[0]);
            }
        }
    }
    return hr;
}

HOOK(DirectSoundCreateStream_001D5025)
{
    uint32_t hr = create_stream(arg(0), arg(1));
    ret_stdcall(hr, 8);
}

/* HRESULT IDirectSound_CreateSoundStream(pDS, pdssd, ppStream, pUnkOuter) */
HOOK(IDirectSound_CreateSoundStream_001D4D39)
{
    uint32_t hr = create_stream(arg(1), arg(2));
    ret_stdcall(hr, 16);
}

HOOK(DirectSound_CDirectSoundStream_AddRef_001D3398)
{
    uint32_t va = arg(0);
    ret_stdcall(voice_of(va, MAGIC_STREAM) >= 0 ? slot_addref(va) : 0, 4);
}

HOOK(DirectSound_CDirectSoundStream_Release_001D33DF)
{
    ret_stdcall(slot_release(arg(0), MAGIC_STREAM), 4);
}

/* HRESULT GetInfo(this, XMEDIAINFO *): { dwFlags, dwInputSize, dwOutputSize, dwMaxLookahead } */
HOOK(DirectSound_CDirectSoundStream_GetInfo_001D342D)
{
    uint32_t p = arg(1);
    if (p) {
        MEM32(p) = 0x1 | 0x4;        /* fixed sample size, input completes asynchronously */
        MEM32(p + 4) = 4;
        MEM32(p + 8) = 0;
        MEM32(p + 12) = 0;
    }
    ret_stdcall(DS_OK, 8);
}

HOOK(DirectSound_CDirectSoundStream_GetStatus_001D352C)
{
    uint32_t va = arg(0), p = arg(1), st = 0;
    int v = voice_of(va, MAGIC_STREAM);
    if (v >= 0) {
        int q = raw2_audio_stream_queued(v);
        if ((uint32_t)q < s_stream_max[(va - s_pool) / SLOT_SIZE]) st |= DSSTREAMSTATUS_READY;
        if (raw2_audio_voice_playing(v)) st |= DSSTREAMSTATUS_PLAYING;
        else if (q) st |= DSSTREAMSTATUS_PAUSED;
        else st |= DSSTREAMSTATUS_STARVED;
    }
    if (p) MEM32(p) = st;
    ret_stdcall(DS_OK, 8);
}

/* HRESULT Process(this, const XMEDIAPACKET *pInput, const XMEDIAPACKET *pOutput)
 * XMEDIAPACKET { pvBuffer, dwMaxSize, pdwCompletedSize, pdwStatus,
 *                hCompletionEvent / pContext, prtTimestamp }
 * The data is copied, so the game may reuse the buffer once the status it
 * polls leaves "pending"; that happens when the mixer has played the packet. */
HOOK(DirectSound_CDirectSoundStream_Process_001D357D)
{
    int v = voice_of(arg(0), MAGIC_STREAM);
    uint32_t in = arg(1), hr = DS_OK;
    if (v >= 0 && in) {
        uint32_t data = MEM32(in), size = MEM32(in + 4), done = MEM32(in + 8), status = MEM32(in + 12);
        if (!data ||
            !raw2_audio_stream_submit_fn(v, (const void *)XBOX_PTR(data), size,
                                         status ? (volatile uint32_t *)XBOX_PTR(status) : NULL,
                                         done ? (volatile uint32_t *)XBOX_PTR(done) : NULL, packet_note,
                                         s_stream_cb[(arg(0) - s_pool) / SLOT_SIZE].fn,
                                         s_stream_cb[(arg(0) - s_pool) / SLOT_SIZE].ctx, MEM32(in + 16))) {
            if (status) MEM32(status) = 0x80004005u;
            hr = 0x80004005u;
            if (s_trace > 0) dlog("stream %08X: packet of %u bytes refused (%d queued)", arg(0), size,
                                  raw2_audio_stream_queued(v));
        } else if (s_trace > 0) {
            uint32_t i = (arg(0) - s_pool) / SLOT_SIZE;
            uint64_t now = raw2_audio_clock();
            s_tr[i].packets++; s_tr[i].bytes += size;
            if (now - s_tr[i].at >= RAW2_AUDIO_RATE) {
                uint32_t st = raw2_audio_stream_starves(v);
                dlog("stream %08X at %.1f s: %u packets, %u bytes in; %d queued; ran dry %u times; %llu late frames dropped so far",
                     arg(0), (double)now / RAW2_AUDIO_RATE, s_tr[i].packets, s_tr[i].bytes,
                     raw2_audio_stream_queued(v), st - s_tr[i].starves,
                     (unsigned long long)raw2_audio_stream_skipped(v));
                s_tr[i].packets = s_tr[i].bytes = 0; s_tr[i].starves = st; s_tr[i].at = now;
            }
        }
    }
    ret_stdcall(hr, 12);
}

HOOK(DirectSound_CDirectSoundStream_Discontinuity_001D3494) { ret_stdcall(DS_OK, 4); }

HOOK(DirectSound_CDirectSoundStream_Flush_001D34E1)
{
    int v = voice_of(arg(0), MAGIC_STREAM);
    if (v >= 0 && s_trace > 0) dlog("stream %08X: flush (%d queued)", arg(0), raw2_audio_stream_queued(v));
    if (v >= 0) raw2_audio_stream_flush(v);
    ret_stdcall(DS_OK, 4);
}

/* HRESULT FlushEx(pStream, REFERENCE_TIME, dwFlags) */
HOOK(IDirectSoundStream_FlushEx_001D3A96)
{
    int v = voice_of(arg(0), MAGIC_STREAM);
    if (v >= 0) raw2_audio_stream_flush(v);
    ret_stdcall(DS_OK, 16);
}

HOOK(IDirectSoundStream_SetVolume_001D3A87)
{
    int v = voice_of(arg(0), MAGIC_STREAM);
    static int32_t last = 1;
    if (v >= 0 && s_trace > 0 && (int32_t)arg(1) != last) {
        last = (int32_t)arg(1);
        dlog("stream %08X: volume %d", arg(0), last);
    }
    if (v >= 0) raw2_audio_voice_volume(v, (int32_t)arg(1));
    ret_stdcall(DS_OK, 8);
}

/* HRESULT Pause(pStream, DWORD dwPause): 0 resume, 1 pause */
HOOK(IDirectSoundStream_Pause_001D3A91)
{
    int v = voice_of(arg(0), MAGIC_STREAM);
    if (v >= 0 && s_trace > 0) dlog("stream %08X: pause %u", arg(0), arg(1));
    if (v >= 0) { raw2_audio_stream_pause(v, arg(1) != 0); s_synch[(arg(0) - s_pool) / SLOT_SIZE] = arg(1) == 2; }
    ret_stdcall(DS_OK, 8);
}

