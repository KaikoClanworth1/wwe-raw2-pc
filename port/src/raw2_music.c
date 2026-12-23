/* Custom music: the player's own songs in place of the game's.
 *
 * The game's music is 90 WAV files, Sound\Bgm\<name>.wav on the disc (entrance themes em_*, the menus, the scenes of
 * Season, the logos), each named in Sound\BgmTable.csv. A song in the Music folder beside the game, named after a track
 * (em_rock.mp3, wwesong15.flac), is played in its place:
 *
 *   - at the start the song is made into what the game reads, once (again only when the song changes): Windows' own
 *     decoders (Media Foundation: MP3, M4A/AAC, WMA, FLAC, WAV, and whatever else this PC has codecs for), 48 kHz
 *     stereo Xbox ADPCM like the disc's (the game's music player takes nothing else), with a loop over the whole song like the disc's own tracks (a "smpl" chunk: menus loop);
 *   - the result goes to Music\Converted\Sound\Bgm\<name>.wav (a hidden folder), and that folder is laid over the
 *     game's folder (xbox_path_add_overlay), so the game opens it instead of its own. The game folder is never changed;
 *   - Music\Tracks.txt lists the names, made from the player's own disc (the wrestlers' names are in its table).
 *
 * Songs are converted on a thread of their own, the menus' first: a track the game opens before its song is ready is the
 * game's own that once. A song's file removed takes its converted copy with it at the next start.
 * RAW2_MUSIC_DIR=<folder> (tests) another Music folder. */
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "raw2.h"
#include "raw2_native.h"

void xbox_path_add_overlay(const wchar_t *dir);

#define OUT_RATE 48000
#define TAPS     32                         /* the resampler's windowed sinc: 16 input frames each side */
#define PHASES   256
#define HDR      60                         /* RIFF, fmt (20), fact, data: the bytes before the sound */

static WCHAR s_music[MAX_PATH], s_out[MAX_PATH];

/* The tracks that are not entrances: what each is, in the game's words (BgmTable.csv's notes, in Japanese). The title screen and main menu have none: their sound is the intro movies'. */
static const struct { const char *name, *what; } k_named[] = {
    { "wwesong15", "Exhibition menu" },          { "wwesong03", "Season main menu" },
    { "int_raw2", "Season: the RAW show (loop)" }, { "int_sm2", "Season: the SmackDown show (loop)" },
    { "wwesong06", "Season: pay-per-view menu" }, { "wwesong12", "King of the Ring menu" },
    { "wwesong14", "Royal Rumble menu" },         { "wwesong00", "Tournament menu" },
    { "wwesong04", "Create a Superstar menu" },
    { "fate", "Season scene: a feud" },           { "discord", "Season scene: falling out" },
    { "quarrel", "Season scene: an argument" },   { "interference", "Season scene: interference" },
    { "fight", "Season scene: a brawl" },         { "femalebattle", "Season scene: a women's feud" },
    { "theft", "Season scene: a theft" },         { "hardcore", "Season scene: hardcore" },
    { "title", "Season scene: about a title" },   { "present", "Season scene: a gift" },
    { "respect", "Season scene: respect" },       { "confidence", "Season scene: trust" },
    { "heel", "Season scene: a heel turn" },      { "faceturn", "Season scene: a face turn" },
    { "int_han", "RAW opening, with fireworks" }, { "int_wwe", "WWE logo movie" },
    { "wwesong10", "Ending (credits)" },          { "int_anc", "Anchor logo" },
    { "int_jak", "Jakks Pacific logo" },          { "int_thq", "THQ logo" },
};

/* ---- the track list (Tracks.txt) ---- */

#define MAX_TRACKS 128
static struct { char name[40]; char who[160]; } s_track[MAX_TRACKS];
static int s_tracks;

static int track_index(const char *name)
{
    int i;
    for (i = 0; i < s_tracks; i++)
        if (!_stricmp(s_track[i].name, name)) return i;
    return -1;
}

/* BgmTable.csv: SID,FileName,Volume,note. The entrances' notes are the wrestlers' names; a theme two wrestlers share
 * gets both. Only tracks with a file on the disc. */
static void read_table(const char *game_dir)
{
    char p[MAX_PATH], line[512];
    FILE *f;
    sprintf_s(p, sizeof p, "%s\\Sound\\BgmTable.csv", game_dir);
    if (fopen_s(&f, p, "rb")) return;
    while (fgets(line, sizeof line, f) && s_tracks < MAX_TRACKS) {
        char *c1, *c2, *c3, *e, wav[MAX_PATH];
        int k;
        if (line[0] < '0' || line[0] > '9' || !(c1 = strchr(line, ',')) || !(c2 = strchr(c1 + 1, ',')) || !(c3 = strchr(c2 + 1, ',')))
            continue;
        *c2 = 0; c3++;
        for (e = c3; *e && *e != ',' && *e != '\r' && *e != '\n'; e++) ;
        *e = 0;
        if (strlen(c1 + 1) >= sizeof s_track[0].name) continue;
        sprintf_s(wav, sizeof wav, "%s\\Sound\\Bgm\\%s.wav", game_dir, c1 + 1);
        if (GetFileAttributesA(wav) == INVALID_FILE_ATTRIBUTES) continue;
        if ((k = track_index(c1 + 1)) < 0) {
            k = s_tracks++;
            strcpy_s(s_track[k].name, sizeof s_track[k].name, c1 + 1);
        }
        if (!_strnicmp(c1 + 1, "em_", 3)) {                     /* a wrestler's name, plain ASCII */
            int ok = *c3 != 0;
            for (e = c3; *e; e++) if ((unsigned char)*e < 32 || (unsigned char)*e > 126) ok = 0;
            if (ok && !strstr(s_track[k].who, c3)) {
                if (s_track[k].who[0]) strcat_s(s_track[k].who, sizeof s_track[k].who, ", ");
                strcat_s(s_track[k].who, sizeof s_track[k].who, c3);
            }
        }
    }
    fclose(f);
}

static void write_list(void)
{
    WCHAR p[MAX_PATH];
    char buf[16384];
    int n = 0, i, j, pass;
    n += sprintf_s(buf + n, sizeof buf - n,
        "Your own music, in place of the game's.\r\n\r\n"
        "Put a song in this folder named after the track it replaces, for example em_rock.mp3 for The Rock's entrance\r\n"
        "or wwesong15.flac for the Exhibition menu. MP3, M4A, WMA, FLAC and WAV play. The game makes it ready the next\r\n"
        "time it starts (a few seconds a song, once). Delete the song to have the game's own again.\r\n"
        "A created wrestler uses one of these themes too.\r\n\r\n");
    for (pass = 0; pass < 2; pass++) {
        n += sprintf_s(buf + n, sizeof buf - n, pass ? "\r\nMenus, Season and the rest:\r\n" : "Entrances:\r\n");
        for (i = 0; i < s_tracks; i++) {
            const char *what = s_track[i].who;
            int ent = !_strnicmp(s_track[i].name, "em_", 3);
            if (ent == pass) continue;
            if (!ent) for (what = "", j = 0; j < (int)(sizeof k_named / sizeof k_named[0]); j++)
                if (!_stricmp(k_named[j].name, s_track[i].name)) what = k_named[j].what;
            n += sprintf_s(buf + n, sizeof buf - n, "  %-22s %s\r\n", s_track[i].name, what);
            if (n > (int)sizeof buf - 300) break;
        }
    }
    swprintf_s(p, MAX_PATH, L"%s\\Tracks.txt", s_music);
    {   /* written only when it would say something else */
        HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            char old[16384];
            DWORD got = 0;
            BOOL same = ReadFile(h, old, sizeof old, &got, NULL) && got == (DWORD)n && !memcmp(old, buf, n);
            CloseHandle(h);
            if (same) return;
        }
        h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD put;
            WriteFile(h, buf, n, &put, NULL);
            CloseHandle(h);
        }
    }
}

/* ---- one song ---- */

/* Xbox ADPCM, as the disc's tracks (the game's music player takes nothing else: it makes its stream Xbox ADPCM, whatever
 * the file says). IMA ADPCM, per channel a 4-byte header (first sample, step index) and 64 nibbles, 8 (4 bytes) at a time
 * with the channels taking turns: 72 bytes a stereo block of 64 frames, the header's sample and 63 coded ones; the 64th
 * nibble is padding. The inverse of raw2_audio.c's adpcm_decode, with its tables: each sample takes the best of the 16. */
static const int k_steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
    1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static const int k_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

static int nib_diff(int idx, int n)
{
    int step = k_steps[idx], d = step >> 3;
    if (n & 4) d += step;
    if (n & 2) d += step >> 1;
    if (n & 1) d += step >> 2;
    return (n & 8) ? -d : d;
}

typedef struct {
    HANDLE f;
    unsigned frames;                        /* frames put in (the last block is filled with silence) */
    short blk[2][64];
    int in_blk;
    int pred[2], idx[2];
    BYTE buf[72 * 3600];                    /* 259 KB a write */
    int used;
} wav_out;

static int put(wav_out *w, const void *p, DWORD n)
{
    DWORD put;
    return WriteFile(w->f, p, n, &put, NULL) && put == n;
}

static int flush_out(wav_out *w)
{
    int ok = !w->used || put(w, w->buf, (DWORD)w->used);
    w->used = 0;
    return ok;
}

static int block_out(wav_out *w)
{
    BYTE *o = w->buf + w->used;
    int ch, i, k;
    for (ch = 0; ch < 2; ch++) {
        int pred = w->blk[ch][0], idx = w->idx[ch];
        BYTE nib[64];
        o[ch * 4] = (BYTE)(pred & 255); o[ch * 4 + 1] = (BYTE)((pred >> 8) & 255);
        o[ch * 4 + 2] = (BYTE)idx; o[ch * 4 + 3] = 0;
        for (i = 1; i < 64; i++) {
            int want = w->blk[ch][i], best = 0, err = 1 << 30, n;
            for (n = 0; n < 16; n++) {
                int p = pred + nib_diff(idx, n), e;
                if (p > 32767) p = 32767;
                if (p < -32768) p = -32768;
                e = abs(p - want);
                if (e < err) { err = e; best = n; }
            }
            pred += nib_diff(idx, best);
            if (pred > 32767) pred = 32767;
            if (pred < -32768) pred = -32768;
            idx += k_index[best];
            if (idx < 0) idx = 0;
            if (idx > 88) idx = 88;
            nib[i - 1] = (BYTE)best;
        }
        nib[63] = 0;
        w->idx[ch] = idx;                    /* the next header's: the one after nibble 63 */
        for (i = 0; i < 8; i++) {
            DWORD word = 0;
            for (k = 0; k < 8; k++) word |= (DWORD)nib[i * 8 + k] << (4 * k);
            memcpy(o + 8 + i * 8 + ch * 4, &word, 4);
        }
    }
    w->used += 72;
    w->in_blk = 0;
    return w->used + 72 <= (int)sizeof w->buf || flush_out(w);
}

static int frame_out(wav_out *w, float l, float r)
{
    float v[2] = { l, r };
    int c;
    for (c = 0; c < 2; c++) {
        float x = v[c] * 32767.0f;
        w->blk[c][w->in_blk] = (short)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : lrintf(x));
    }
    w->frames++;
    return ++w->in_blk < 64 || block_out(w);
}

static float s_kernel[PHASES + 1][TAPS];

static void make_kernel(double ratio)          /* ratio = out / in: below 1 the cut-off moves down with it */
{
    double cut = ratio < 1.0 ? ratio * 0.95 : 0.95;
    int p, t;
    for (p = 0; p <= PHASES; p++) {
        double frac = (double)p / PHASES, sum = 0.0;
        for (t = 0; t < TAPS; t++) {
            double x = (double)(t - TAPS / 2 + 1) - frac;        /* taps at -15..16 from the frame before the point */
            double s = fabs(x) < 1e-9 ? 1.0 : sin(3.14159265358979 * cut * x) / (3.14159265358979 * cut * x);
            double win = 0.42 + 0.5 * cos(3.14159265358979 * x / (TAPS / 2)) + 0.08 * cos(2 * 3.14159265358979 * x / (TAPS / 2));
            s_kernel[p][t] = (float)(s * (fabs(x) < TAPS / 2 ? win : 0.0) * cut);
            sum += s_kernel[p][t];
        }
        for (t = 0; t < TAPS; t++) s_kernel[p][t] = (float)(s_kernel[p][t] / sum);
    }
}

/* Decode src to 48 kHz stereo 16-bit with a loop over all of it: dst. Returns the song's seconds, or < 0. */
static double convert(const WCHAR *src, const WCHAR *dst, char *why, int why_len)
{
    IMFSourceReader *rd = NULL;
    IMFMediaType *mt = NULL, *got = NULL;
    UINT32 rate = 0, ch = 0;
    float *in = NULL;
    size_t in_cap = 0, in_n = 0, in_base = 0;               /* in: frames in_base.. (stereo floats) */
    double pos = 0.0, step;
    static wav_out w;                       /* (one thread: the buffer is big) */
    HRESULT hr;
    double secs = -1.0;
    int ok = 0, first = 1;
    static const BYTE hdr0[HDR] = { 0 };

    memset(&w, 0, sizeof w);
    w.f = INVALID_HANDLE_VALUE;
    w.idx[0] = w.idx[1] = 0;
    hr = MFCreateSourceReaderFromURL(src, NULL, &rd);
    if (FAILED(hr)) { sprintf_s(why, why_len, "Windows cannot read it (0x%08lX)", (unsigned long)hr); goto done; }
    IMFSourceReader_SetStreamSelection(rd, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    IMFSourceReader_SetStreamSelection(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    MFCreateMediaType(&mt);
    IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFAudioFormat_Float);
    hr = IMFSourceReader_SetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, mt);
    if (FAILED(hr)) { sprintf_s(why, why_len, "no audio Windows can decode (0x%08lX)", (unsigned long)hr); goto done; }
    if (FAILED(IMFSourceReader_GetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got))
            || FAILED(IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate))
            || FAILED(IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_NUM_CHANNELS, &ch)) || !rate || !ch || ch > 8) {
        sprintf_s(why, why_len, "an audio format it cannot tell");
        goto done;
    }
    step = (double)rate / OUT_RATE;
    make_kernel((double)OUT_RATE / rate);

    w.f = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (w.f == INVALID_HANDLE_VALUE || !put(&w, hdr0, sizeof hdr0)) { sprintf_s(why, why_len, "cannot write %S", dst); goto done; }

    for (;;) {
        DWORD flags = 0;
        IMFSample *smp = NULL;
        IMFMediaBuffer *mb = NULL;
        BYTE *data;
        DWORD len;
        int eos;
        hr = IMFSourceReader_ReadSample(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, NULL, &flags, NULL, &smp);
        if (FAILED(hr)) { sprintf_s(why, why_len, "a read failed part way (0x%08lX)", (unsigned long)hr); goto done; }
        eos = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
        if (smp && SUCCEEDED(IMFSample_ConvertToContiguousBuffer(smp, &mb)) && SUCCEEDED(IMFMediaBuffer_Lock(mb, &data, NULL, &len))) {
            size_t n = len / (4 * ch), i;
            const float *s = (const float *)data;
            if (in_n + n + TAPS > in_cap) {
                size_t cap = (in_n + n + TAPS) * 2;
                float *m = (float *)realloc(in, cap * 2 * sizeof(float));
                if (!m) { IMFMediaBuffer_Unlock(mb); IMFMediaBuffer_Release(mb); IMFSample_Release(smp); sprintf_s(why, why_len, "out of memory"); goto done; }
                in = m; in_cap = cap;
            }
            if (first) {                                     /* room before the first frame: silence */
                memset(in, 0, (TAPS / 2) * 2 * sizeof(float));
                in_n = TAPS / 2; in_base = 0; pos = TAPS / 2; first = 0;
            }
            for (i = 0; i < n; i++, s += ch) {               /* to stereo: mono to both, more than two: the front pair */
                in[(in_n + i) * 2]     = s[0];
                in[(in_n + i) * 2 + 1] = ch > 1 ? s[1] : s[0];
            }
            in_n += n;
            IMFMediaBuffer_Unlock(mb);
        }
        if (mb) IMFMediaBuffer_Release(mb);
        if (smp) IMFSample_Release(smp);
        if (eos && !first) {                                 /* silence after the last frame, for the last taps */
            size_t i;
            if (in_n + TAPS > in_cap) {
                float *m = (float *)realloc(in, (in_n + TAPS) * 2 * sizeof(float));
                if (!m) { sprintf_s(why, why_len, "out of memory"); goto done; }
                in = m; in_cap = in_n + TAPS;
            }
            for (i = 0; i < TAPS; i++) in[(in_n + i) * 2] = in[(in_n + i) * 2 + 1] = 0.0f;
        }
        {   /* every output frame whose taps are all in: in frames (pos - base) - 15 .. + 16 */
            size_t limit = in_base + (eos ? in_n : (in_n > TAPS ? in_n - TAPS / 2 : 0));   /* absolute frames */
            while (!first && (size_t)pos < limit) {
                size_t at = (size_t)pos - in_base, t;
                double frac = pos - floor(pos);
                const float *k = s_kernel[(int)(frac * PHASES + 0.5)];
                const float *x = in + (at - (TAPS / 2 - 1)) * 2;
                float l = 0.0f, r = 0.0f;
                for (t = 0; t < TAPS; t++) { l += k[t] * x[t * 2]; r += k[t] * x[t * 2 + 1]; }
                if (!frame_out(&w, l, r)) { sprintf_s(why, why_len, "cannot write %S", dst); goto done; }
                pos += step;
            }
            /* the frames no output frame needs any more go */
            if (!first && (size_t)pos - in_base > TAPS * 2 && !eos) {
                size_t drop = (size_t)pos - in_base - TAPS;
                memmove(in, in + drop * 2, (in_n - drop) * 2 * sizeof(float));
                in_n -= drop; in_base += drop;
            }
        }
        if (eos) break;
    }
    if (!w.frames) { sprintf_s(why, why_len, "no sound in it"); goto done; }
    secs = (double)w.frames / OUT_RATE;
    while (w.in_blk) if (!frame_out(&w, 0.0f, 0.0f)) { sprintf_s(why, why_len, "cannot write %S", dst); goto done; }
    if (!flush_out(&w)) { sprintf_s(why, why_len, "cannot write %S", dst); goto done; }
    {
        /* as the disc's: fmt (Xbox ADPCM, 20 bytes), fact, data, then smpl with one loop over the whole song */
        DWORD blocks = w.frames / 64, frames = blocks * 64, data_bytes = blocks * 72, smpl[15] = { 0 };   /* (whole blocks: padded above) */
        BYTE h[HDR];
        smpl[2] = 1000000000u / OUT_RATE;  smpl[3] = 60;  smpl[7] = 1;
        smpl[12] = frames - 1;                               /* loop: id 0, type 0, start 0, end, fraction 0, count 0 */
        memset(h, 0, sizeof h);
        memcpy(h, "RIFF", 4); *(DWORD *)(h + 4) = (HDR - 8) + data_bytes + 8 + 60;
        memcpy(h + 8, "WAVEfmt ", 8); *(DWORD *)(h + 16) = 20;
        *(WORD *)(h + 20) = 0x69; *(WORD *)(h + 22) = 2; *(DWORD *)(h + 24) = OUT_RATE; *(DWORD *)(h + 28) = OUT_RATE / 64 * 72;
        *(WORD *)(h + 32) = 72; *(WORD *)(h + 34) = 4; *(WORD *)(h + 36) = 2; *(WORD *)(h + 38) = 64;
        memcpy(h + 40, "fact", 4); *(DWORD *)(h + 44) = 4; *(DWORD *)(h + 48) = frames;
        memcpy(h + 52, "data", 4); *(DWORD *)(h + 56) = data_bytes;
        if (!put(&w, "smpl", 4) || !put(&w, (DWORD[]){ 60 }, 4) || !put(&w, smpl, 15 * 4)
                || SetFilePointer(w.f, 0, NULL, FILE_BEGIN) != 0 || !put(&w, h, sizeof h)) {
            sprintf_s(why, why_len, "cannot write %S", dst);
            goto done;
        }
    }
    ok = 1;
done:
    if (w.f != INVALID_HANDLE_VALUE) { CloseHandle(w.f); if (!ok) DeleteFileW(dst); }
    free(in);
    if (got) IMFMediaType_Release(got);
    if (mt) IMFMediaType_Release(mt);
    if (rd) IMFSourceReader_Release(rd);
    return secs;
}

/* ---- the folder ---- */

static int is_song(const WCHAR *name, WCHAR *track, int n)    /* "em_rock.mp3" -> "em_rock" when that is a track */
{
    const WCHAR *dot = wcsrchr(name, L'.');
    char a[64];
    int len = dot ? (int)(dot - name) : 0;
    if (len <= 0 || len >= n || len >= (int)sizeof a) return 0;
    wcsncpy_s(track, n, name, len);
    if (!WideCharToMultiByte(CP_UTF8, 0, track, -1, a, sizeof a, NULL, NULL)) return 0;
    return track_index(a) >= 0;
}

/* What the converted copy was made from: "<size> <time> <file name>", beside it as <track>.src. */
static void stamp_of(const WIN32_FIND_DATAW *e, WCHAR *out, int n)
{
    swprintf_s(out, n, L"%llu %llu %s", ((unsigned long long)e->nFileSizeHigh << 32) | e->nFileSizeLow,
               ((unsigned long long)e->ftLastWriteTime.dwHighDateTime << 32) | e->ftLastWriteTime.dwLowDateTime, e->cFileName);
}

static int stamp_same(const WCHAR *path, const WCHAR *want)
{
    WCHAR have[MAX_PATH * 2] = { 0 };
    char raw[sizeof have];
    DWORD got = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ReadFile(h, raw, sizeof raw - 2, &got, NULL);
    CloseHandle(h);
    raw[got] = raw[got + 1] = 0;
    MultiByteToWideChar(CP_UTF8, 0, raw, -1, have, MAX_PATH * 2);
    return !wcscmp(have, want);
}

static void stamp_put(const WCHAR *path, const WCHAR *s)
{
    char raw[MAX_PATH * 4];
    DWORD put;
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, raw, sizeof raw, NULL, NULL);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        if (n > 1) WriteFile(h, raw, n - 1, &put, NULL);
        CloseHandle(h);
    }
}

static DWORD WINAPI worker(LPVOID unused)
{
    WCHAR pat[MAX_PATH], src[MAX_PATH], dst[MAX_PATH], tmp[MAX_PATH], st[MAX_PATH], bad_st[MAX_PATH], want[MAX_PATH * 2], track[64];
    WIN32_FIND_DATAW e;
    HANDLE h;
    int pass, made = 0, kept = 0, bad = 0;
    (void)unused;
    /* (not THREAD_MODE_BACKGROUND_BEGIN: on a busy hard disk its very low disk priority took minutes a song) */
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        raw2_log("music", "Windows' media decoders did not start: the game's own music plays");
        return 0;
    }
    /* the menus' and the intro's first (the game opens them a few seconds in), then the entrances */
    for (pass = 0; pass < 2; pass++) {
        swprintf_s(pat, MAX_PATH, L"%s\\*", s_music);
        if ((h = FindFirstFileW(pat, &e)) == INVALID_HANDLE_VALUE) break;
        do {
            char why[300] = "", name[MAX_PATH];
            double secs, t0;
            if (e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (!_wcsicmp(e.cFileName, L"Tracks.txt") || !_wcsicmp(e.cFileName, L"desktop.ini")) continue;
            if (!is_song(e.cFileName, track, 64)) {
                if (!pass) raw2_log("music", "%S: no track of that name (Tracks.txt has them)", e.cFileName);
                continue;
            }
            if ((_wcsnicmp(track, L"em_", 3) != 0) == pass) continue;
            WideCharToMultiByte(CP_UTF8, 0, e.cFileName, -1, name, sizeof name, NULL, NULL);
            swprintf_s(src, MAX_PATH, L"%s\\%s", s_music, e.cFileName);
            swprintf_s(dst, MAX_PATH, L"%s\\Sound\\Bgm\\%s.wav", s_out, track);
            swprintf_s(tmp, MAX_PATH, L"%s\\Sound\\Bgm\\%s.part", s_out, track);
            swprintf_s(st, MAX_PATH, L"%s\\Sound\\Bgm\\%s.src", s_out, track);
            stamp_of(&e, want, MAX_PATH * 2);
            if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES && stamp_same(st, want)) { kept++; continue; }
            swprintf_s(bad_st, MAX_PATH, L"%s\\Sound\\Bgm\\%s.bad", s_out, track);
            if (stamp_same(bad_st, want)) { bad++; continue; }               /* could not be read, and is the same file */
            t0 = raw2_frame_seconds();
            secs = convert(src, tmp, why, sizeof why);
            if (secs < 0) {
                raw2_log("music", "%s: not used, %s", name, why);
                stamp_put(bad_st, want);
                bad++;
                continue;
            }
            if (!MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING)) {     /* the game has the old one open: next time */
                raw2_log("music", "%s: made, but the old copy is in use: from the next start", name);
                DeleteFileW(tmp);
                continue;
            }
            stamp_put(st, want);
            DeleteFileW(bad_st);
            made++;
            raw2_log("music", "%s: in place of the game's %S, %d:%02d long, made ready in %.1f s", name, track,
                     (int)secs / 60, (int)secs % 60, raw2_frame_seconds() - t0);
        } while (FindNextFileW(h, &e));
        FindClose(h);
    }
    MFShutdown();
    CoUninitialize();
    if (made || kept || bad)
        raw2_log("music", "your music: %d song(s) made ready, %d as before, %d not used", made, kept, bad);
    return 0;
}

/* Converted copies whose song is gone, or that were left half made. */
static void drop_stale(void)
{
    WCHAR pat[MAX_PATH], p[MAX_PATH], track[64], q[MAX_PATH];
    WIN32_FIND_DATAW e, s;
    HANDLE h, k;
    swprintf_s(pat, MAX_PATH, L"%s\\Sound\\Bgm\\*", s_out);
    if ((h = FindFirstFileW(pat, &e)) == INVALID_HANDLE_VALUE) return;
    do {
        const WCHAR *dot = wcsrchr(e.cFileName, L'.');
        int len = dot ? (int)(dot - e.cFileName) : 0, gone;
        if ((e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || len <= 0 || len >= 64) continue;
        swprintf_s(p, MAX_PATH, L"%s\\Sound\\Bgm\\%s", s_out, e.cFileName);
        if (!_wcsicmp(dot, L".part")) { DeleteFileW(p); continue; }
        wcsncpy_s(track, 64, e.cFileName, len);
        swprintf_s(q, MAX_PATH, L"%s\\%s.*", s_music, track);
        gone = 1;
        if ((k = FindFirstFileW(q, &s)) != INVALID_HANDLE_VALUE) {
            do if (!(s.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) gone = 0; while (gone && FindNextFileW(k, &s));
            FindClose(k);
        }
        if (gone && DeleteFileW(p) && !_wcsicmp(dot, L".wav"))
            raw2_log("music", "%S: your song for it is gone, the game's own plays", track);
    } while (FindNextFileW(h, &e));
    FindClose(h);
}

/* After xbox_path_init, before the game runs. */
void raw2_music_boot(const char *game_dir)
{
    const char *env = getenv("RAW2_MUSIC_DIR");
    WCHAR exe[MAX_PATH], *slash, p[MAX_PATH];
    HANDLE t;
    if (env && *env) MultiByteToWideChar(CP_UTF8, 0, env, -1, s_music, MAX_PATH);
    else {
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        if ((slash = wcsrchr(exe, L'\\')) != NULL) *slash = 0;
        swprintf_s(s_music, MAX_PATH, L"%s\\Music", exe);
    }
    read_table(game_dir);
    if (!s_tracks) return;                                     /* no table: not this game's folder */
    CreateDirectoryW(s_music, NULL);
    write_list();
    swprintf_s(s_out, MAX_PATH, L"%s\\Converted", s_music);
    CreateDirectoryW(s_out, NULL);
    SetFileAttributesW(s_out, FILE_ATTRIBUTE_HIDDEN);
    swprintf_s(p, MAX_PATH, L"%s\\Sound", s_out); CreateDirectoryW(p, NULL);
    swprintf_s(p, MAX_PATH, L"%s\\Sound\\Bgm", s_out); CreateDirectoryW(p, NULL);
    drop_stale();
    xbox_path_add_overlay(s_out);
    if ((t = CreateThread(NULL, 0, worker, NULL, 0, NULL)) != NULL) {
        SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
        CloseHandle(t);
    }
}
