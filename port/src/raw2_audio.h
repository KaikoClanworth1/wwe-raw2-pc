/* raw2_audio - the port's sound output (Audio area).
 *
 * A software mixer whose final mix goes to one XAudio2 source voice.
 *
 *   raw2_audio.c         the mixer and the XAudio2 device (this API; no game code)
 *   raw2_audio_dsound.c  the game's Xbox DirectSound calls, mapped onto this API
 *   raw2_wma.c           WMA music: runs the game's own decoder; self-test
 *   raw2_audio_test.c    stand-alone test program (game assets -> WAV)
 *
 * Environment:
 *   RAW2_MUTE=1            no audio device is opened at all; voices, cursors,
 *                          stream packets and the audio clock run as usual
 *   RAW2_AUDIO_DUMP=<wav>  the final mix (48 kHz, 16-bit stereo) is also
 *                          written to this file, muted or not
 *   RAW2_AUDIO_LOG=1       log every voice start
 *
 * Voices are identified by small integers; every call is thread-safe and
 * ignores an invalid id.
 */
#ifndef RAW2_AUDIO_H
#define RAW2_AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RAW2_AUDIO_RATE     48000
#define RAW2_AUDIO_PERIOD   480          /* frames mixed at a time (10 ms) */

enum { RAW2_CAT_EFFECTS = 0, RAW2_CAT_MUSIC = 1, RAW2_CAT_SPEECH = 2, RAW2_CAT_COUNT };

#define RAW2_FMT_PCM        0x0001
#define RAW2_FMT_XBOX_ADPCM 0x0069       /* 36-byte blocks of 64 samples per channel */

/* RAW2_AUDIO_OFFLINE: no thread and no device; the caller pulls the mix with
 * raw2_audio_render() (tests). Otherwise a mixer thread runs in real time. */
#define RAW2_AUDIO_OFFLINE  1
int  raw2_audio_init(int flags);                    /* 1 = running. Safe to call again. */
void raw2_audio_shutdown(void);                     /* stops the thread, closes the dump */
void raw2_audio_render(int frames);                 /* offline mode only */
int  raw2_audio_reset_voices(void);                 /* frees every voice, listener to defaults; device, clock, dump stay. Returns voices freed */
int  raw2_audio_voices_in_use(void);
void raw2_audio_set_log(void (*sink)(const char *line));   /* where "[audio]" lines go (default: stderr) */

/* The audio clock: frames mixed since init (at RAW2_AUDIO_RATE). */
uint64_t raw2_audio_clock(void);
/* 1 if sound reaches a device, 0 if muted or no device. */
int  raw2_audio_audible(void);

/* 0..1 linear gains. cat = RAW2_CAT_*. */
void raw2_audio_set_master(float gain);
void raw2_audio_set_category(int cat, float gain);

/* The 3D listener. `front` and `top` need not be normalised. */
void raw2_audio_listener(const float pos[3], const float front[3], const float top[3]);
void raw2_audio_listener_factors(float distance, float rolloff);

/* ---- voices -------------------------------------------------------------- */

int  raw2_audio_voice_new(int is_stream);           /* -1 if none free */
void raw2_audio_voice_free(int id);
/* tag = RAW2_FMT_*; bits is 8 or 16 for PCM. */
void raw2_audio_voice_format(int id, int tag, int channels, int rate, int bits, int block_align);
void raw2_audio_voice_category(int id, int cat);
void raw2_audio_voice_volume(int id, int millibels);     /* -10000..0 */
void raw2_audio_voice_headroom(int id, int millibels);   /* 0..10000 */
void raw2_audio_voice_pitch(int id, int pitch);          /* the console's: 4096 to the octave, 0 = 48000 Hz */
int  raw2_audio_rate_pitch(int hz);                      /* the pitch of a sample rate */
/* mode: 0 normal, 1 head-relative, 2 = 3D off. */
void raw2_audio_voice_3d(int id, int mode, const float pos[3], float min_dist, float max_dist);
/* The amplitude envelope of the console's voices, run from each fresh start.
 * Times in units of 512 samples at 48 kHz (10.67 ms), sustain 0..255.
 * start: 0 = no envelope, 1 = begins with the delay, 2 = attack, 3 = hold. */
void raw2_audio_voice_envelope(int id, int start, int delay, int attack, int hold, int decay, int sustain, int release);
void raw2_audio_voice_release(int id);                    /* fades out over the envelope's release time, then stops; at once if it has none */
void raw2_audio_voice_rolloff(int id, float rolloff);    /* multiplies the listener's; 1 at first */

/* Buffers: `data` is read in place while the voice plays, so it must stay
 * valid until the voice is stopped, given other data, or freed. */
void raw2_audio_voice_data(int id, const void *data, uint32_t bytes);
void raw2_audio_voice_play(int id, int looping);
void raw2_audio_voice_stop(int id);                      /* keeps the cursor */
void raw2_audio_voice_rewind(int id);
int  raw2_audio_voice_playing(int id);
uint32_t raw2_audio_voice_cursor(int id);                /* play position in bytes */

/* Streams: packets are copied. When the mixer has played a packet (or the
 * stream is flushed) *status and *completed are written, if not NULL:
 * status 0 = played, 0x80004004 = flushed; until then *status = 0x8000000A. */
int  raw2_audio_stream_submit(int id, const void *data, uint32_t bytes,
                              volatile uint32_t *status, volatile uint32_t *completed);
/* The same, and `fn` is called when the packet is done (the mixer's thread, its lock held: only note it). */
typedef void (*raw2_packet_fn)(uint32_t u1, uint32_t u2, uint32_t u3, uint32_t status);
int  raw2_audio_stream_submit_fn(int id, const void *data, uint32_t bytes,
                                 volatile uint32_t *status, volatile uint32_t *completed,
                                 raw2_packet_fn fn, uint32_t u1, uint32_t u2, uint32_t u3);
void raw2_audio_voice_loop(int id, uint32_t start, uint32_t bytes);
void raw2_audio_voice_seek(int id, uint32_t byte);
void raw2_audio_voice_pan(int id, float l, float r);
void raw2_audio_stream_flush(int id);
void raw2_audio_stream_pause(int id, int paused);
int  raw2_audio_stream_queued(int id);                   /* packets not yet played */
uint64_t raw2_audio_stream_played(int id);               /* bytes played since creation */
uint32_t raw2_audio_stream_starves(int id);              /* times it ran out of packets while playing */
/* Source frames dropped because they arrived late: after a stream runs dry
 * for up to 2 s, that much of what comes next is skipped, so it stays in step
 * with the audio clock (a movie's picture follows that clock). */
uint64_t raw2_audio_stream_skipped(int id);

/* Counters for docs/tests and the debug overlay. */
struct raw2_audio_stats {
    int      voices, playing, streams;
    uint64_t frames_mixed, frames_clipped, underruns, device_restarts;
    uint64_t stalled_frames;                             /* mixed but dropped: the device was not taking data */
    uint64_t device_glitches;                            /* XAudio2's own glitch counter */
    float    peak;                                       /* since the last call */
};
void raw2_audio_stats(struct raw2_audio_stats *out);

#ifdef __cplusplus
}
#endif
#endif
