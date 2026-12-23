/* raw2_movie_xmv.h - the game's movies (.xmv) read and decoded by host code. Plain C, no game needed.
 *
 * An .xmv is a chain of packets; each holds up to 255 WMV2 frames, every frame with the time since the one before in
 * milliseconds. The pictures are decoded by the WMV decoder every Windows has (wmvdecod.dll, a DMO: nothing to ship). */
#ifndef RAW2_MOVIE_XMV_H
#define RAW2_MOVIE_XMV_H
#include <stdint.h>

typedef struct {
    uint32_t offset, size;      /* the frame's bits in the file (32-bit words in the Xbox's order) */
    uint32_t ms;                /* when it is shown, from the start of the movie */
} raw2_xmv_frame;

typedef struct {
    uint8_t *data;  uint32_t size;
    uint32_t width, height, duration_ms, audio_tracks, packets;
    uint32_t flags;             /* the stream's coding switches (the packet's 4 extra bytes) */
    raw2_xmv_frame *frame;  int frames;
} raw2_xmv;

int  raw2_xmv_open(raw2_xmv *x, const wchar_t *path);       /* 1: whole file read and every frame found */
void raw2_xmv_close(raw2_xmv *x);

typedef struct raw2_wmv raw2_wmv;
raw2_wmv *raw2_wmv_open(const raw2_xmv *x);                 /* NULL: this Windows has no such decoder */
void raw2_wmv_close(raw2_wmv *d);
/* Frame n, in order (0 starts over). `i420`: the picture, width x height x 3/2 bytes. 1: there is a picture. */
int  raw2_wmv_decode(raw2_wmv *d, const raw2_xmv *x, int n, uint8_t *i420);
#endif
