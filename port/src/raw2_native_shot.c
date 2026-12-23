/**
 * Screenshots: the frame the renderer shows, as a PNG.
 *
 * raw2_screenshot(path) asks for the next frame shown to be written to
 * `path` (the Report a Problem package, a player's F12, test runs).
 * RAW2_SHOT_AT=<seconds[,seconds...]> writes shot_<seconds>.png into
 * RAW2_SHOT_DIR (default: the current folder's runs\) at those times after
 * start -- how test runs look at the picture, the window being hidden.
 * RAW2_SHOT_EVERY=<seconds> writes one that often.
 */
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "raw2.h"
#include "raw2_native.h"

GpuTexture *raw2_native_frame_texture(void);

/* ── PNG (no compression library here: zlib "stored" blocks) ─────────── */

static uint32_t s_crc_tab[256];

static uint32_t crc_update(uint32_t c, const uint8_t *p, size_t n)
{
    size_t i;
    if (!s_crc_tab[1]) {
        uint32_t k, j;
        for (k = 0; k < 256; k++) {
            uint32_t v = k;
            for (j = 0; j < 8; j++)
                v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            s_crc_tab[k] = v;
        }
    }
    for (i = 0; i < n; i++)
        c = s_crc_tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t n)
{
    uint8_t h[8], c[4];
    uint32_t crc;
    put_be32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n)
        fwrite(data, 1, n, f);
    crc = crc_update(0xFFFFFFFFu, h + 4, 4);
    crc = crc_update(crc, data, n) ^ 0xFFFFFFFFu;
    put_be32(c, crc);
    fwrite(c, 1, 4, f);
}

/* `bgra`: rows of w pixels (B, G, R, A in memory), stride_px pixels apart.
 * Written as 24-bit RGB. 1 on success. */
int raw2_png_write(const char *path, const uint32_t *bgra, uint32_t w, uint32_t h, uint32_t stride_px)
{
    size_t row = 1 + (size_t)w * 3, raw = row * h, blocks = (raw + 65534) / 65535, zn = 2 + raw + blocks * 5 + 4, o = 0, i;
    uint8_t *z = (uint8_t *)malloc(zn), *img = (uint8_t *)malloc(raw), ihdr[13];
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    uint32_t x, y, a = 1, b = 0;
    FILE *f;
    if (!z || !img || !(f = fopen(path, "wb"))) {
        free(z); free(img);
        return 0;
    }
    for (y = 0; y < h; y++) {
        uint8_t *d = img + row * y;
        const uint32_t *s = bgra + (size_t)y * stride_px;
        *d++ = 0;
        for (x = 0; x < w; x++) {
            uint32_t p = s[x];
            *d++ = (uint8_t)(p >> 16); *d++ = (uint8_t)(p >> 8); *d++ = (uint8_t)p;
        }
    }
    z[o++] = 0x78; z[o++] = 0x01;
    for (i = 0; i < raw; i += 65535) {
        size_t n = raw - i < 65535 ? raw - i : 65535;
        z[o++] = (uint8_t)(i + n >= raw);
        z[o++] = (uint8_t)n; z[o++] = (uint8_t)(n >> 8);
        z[o++] = (uint8_t)~n; z[o++] = (uint8_t)(~n >> 8);
        memcpy(z + o, img + i, n);
        o += n;
    }
    for (i = 0; i < raw; i++) {                      /* adler-32 */
        a += img[i]; if (a >= 65521) a -= 65521;
        b += a; if (b >= 65521) b -= 65521;
    }
    put_be32(z + o, (b << 16) | a);
    o += 4;
    fwrite(sig, 1, 8, f);
    put_be32(ihdr, w); put_be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (uint32_t)o);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(z); free(img);
    return 1;
}

/* ── requests ────────────────────────────────────────────────────────── */

static CRITICAL_SECTION s_lock;
static volatile LONG s_lock_ready;
static char s_want[MAX_PATH];
static volatile LONG s_done;                  /* shots written so far */

static void lock(void)
{
    if (InterlockedCompareExchange(&s_lock_ready, 1, 0) == 0) {
        InitializeCriticalSection(&s_lock);
        InterlockedExchange(&s_lock_ready, 2);
    }
    while (s_lock_ready != 2)
        Sleep(0);
    EnterCriticalSection(&s_lock);
}

int raw2_screenshot(const char *path)
{
    if (!path || !*path || strlen(path) >= MAX_PATH)
        return 0;
    lock();
    strcpy_s(s_want, sizeof s_want, path);
    LeaveCriticalSection(&s_lock);
    return 1;
}

int raw2_screenshot_count(void)
{
    return (int)s_done;
}

/* The picture is read back on the game's thread and written on one of its own: a busy disk held the game for 1.4 s. */
typedef struct { uint32_t *px, w, h; char path[MAX_PATH]; } ShotJob;
static volatile LONG s_writing;

static DWORD WINAPI shot_write(LPVOID arg)
{
    ShotJob *j = (ShotJob *)arg;
    char dir[MAX_PATH], full[MAX_PATH], *sl;
    int ok;
    strcpy_s(dir, sizeof dir, j->path);               /* the folder, if it is not there yet */
    for (sl = dir; *sl; sl++)
        if (*sl == '/') *sl = '\\';
    if ((sl = strrchr(dir, '\\')) != NULL) {
        *sl = 0;
        if (_fullpath(full, dir, MAX_PATH))
            SHCreateDirectoryExA(NULL, full, NULL);
    }
    ok = raw2_png_write(j->path, j->px, j->w, j->h, j->w);
    raw2_log("gfx", "screenshot %s: %s (%ux%u)", j->path, ok ? "written" : "cannot write the file", j->w, j->h);
    free(j->px);
    free(j);
    if (ok)
        InterlockedIncrement(&s_done);
    InterlockedDecrement(&s_writing);
    return ok;
}

static void shots_finish(void)                        /* (the game ends: what is being written, up to 5 s) */
{
    int i;
    for (i = 0; i < 500 && s_writing; i++)
        Sleep(10);
}

int raw2_save_texture(const char *path, GpuTexture *tex)
{
    static int hooked;
    GpuTexture *st;
    GpuTextureDesc td;
    ShotJob *j;
    HANDLE h;
    if (!tex || strlen(path) >= MAX_PATH)
        return 0;
    gpu_texture_desc(tex, &td);
    td.mips = 1;
    td.flags = GPU_TEX_READBACK;
    if (!(j = (ShotJob *)calloc(1, sizeof *j)) || !(st = gpu_texture_create(&td, NULL)))
        return (free(j), 0);
    gpu_texture_copy(st, tex);
    j->w = td.width;
    j->h = td.height;
    strcpy_s(j->path, sizeof j->path, path);
    j->px = (uint32_t *)malloc((size_t)td.width * td.height * 4);
    if (!j->px || !gpu_texture_read(st, j->px, 0)) {
        raw2_log("gfx", "screenshot %s: cannot read the frame back (%ux%u)", path, td.width, td.height);
        gpu_texture_release(st);
        free(j->px);
        free(j);
        return 0;
    }
    gpu_texture_release(st);
    if (!hooked) {
        hooked = 1;
        crc_update(0, NULL, 0);                       /* (its table, before several threads look at it) */
        raw2_on_quit(shots_finish);
    }
    if (InterlockedIncrement(&s_writing) <= 6 && (h = CreateThread(NULL, 0, shot_write, j, 0, NULL)) != NULL) {
        CloseHandle(h);
        return 1;
    }
    return (int)shot_write(j);                        /* (many at once, each 15 MB at 1440p: one after the other) */
}

static int save_frame(const char *path) { return raw2_save_texture(path, raw2_native_frame_texture()); }
/* Logs: the last finished frame, at once (the game's thread, or after a crash). */
int raw2_save_last_frame(const char *path) { return save_frame(path); }

/* Once a frame, game thread, after the frame is complete (raw2_frame.c). */
void raw2_shot_frame(void)
{
    static double at[64];
    static int n = -1, next;
    static double every, every_next;
    static int frames;
    char path[MAX_PATH];
    double now = raw2_test_seconds();
    const char *dir;
    if (n < 0) {
        const char *e = getenv("RAW2_SHOT_AT");
        n = 0;
        while (e && *e && n < 64) {
            at[n++] = atof(e);
            e = strchr(e, ',');
            if (e) e++;
        }
        e = getenv("RAW2_SHOT_EVERY");
        every = e ? atof(e) : 0.0;
        every_next = every;
        frames = getenv("RAW2_SHOT_FRAMES") != NULL;
    }
    if (n == 0 && every <= 0.0 && !s_want[0] && !frames)
        return;                                       /* (a player's game: nothing to look for) */
    dir = getenv("RAW2_SHOT_DIR");
    if (!dir || !*dir)
        dir = "runs";
    while (next < n && now >= at[next]) {
        sprintf_s(path, sizeof path, "%s\\shot_%g.png", dir, at[next]);
        next++;
        if (next >= n || now < at[next])              /* (several due at once: the last one) */
            save_frame(path);
    }
    if (every > 0.0 && now >= every_next) {
        sprintf_s(path, sizeof path, "%s\\shot_%04d.png", dir, (int)(every_next + 0.5));
        every_next += every;
        save_frame(path);
    }
    {   /* RAW2_SHOT_FRAMES=<from>-<to> (seconds): every frame shown in that time, as
         * shot_f<frame>_<seconds>.png -- for what lasts one frame (a flash). */
        static double from = -1.0, to;
        static unsigned long frame;
        frame++;
        if (from < 0.0) {
            const char *e = getenv("RAW2_SHOT_FRAMES"), *dash = e ? strchr(e, '-') : NULL;
            from = e ? atof(e) : 0.0;
            to = dash ? atof(dash + 1) : 0.0;
        }
        if (to > 0.0 && now >= from && now <= to) {
            sprintf_s(path, sizeof path, "%s\\shot_f%06lu_%07.2f.png", dir, frame, now);
            save_frame(path);
        }
    }
    if (s_want[0]) {
        lock();
        strcpy_s(path, sizeof path, s_want);
        s_want[0] = 0;
        LeaveCriticalSection(&s_lock);
        save_frame(path);
    }
}
