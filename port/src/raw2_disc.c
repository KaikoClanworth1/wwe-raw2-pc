/* raw2_disc - reading the player's disc image. See raw2_disc.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "raw2_disc.h"

#define SECTOR 2048u
#define CHUNK  (4u << 20)
/* The European and the American disc: the same files, byte for byte, but for default.xbe, and that differs in its header only
 * (region, signature, dates): its code and data are the same, so one build of this port plays both (compared 17 Dec 2026).
 * default.xbe is recognised by raw2_xbe_is_ours, not by the list's checksum. */
static const uint64_t k_body = 0xD468B93C8ED40585ull;     /* FNV-1a of default.xbe from 0x1000 to its end (disc_byte) */
/* One byte of the code has two right values. The disc as it was pressed has 7D ("jge") at the end of the start's check that a real
 * disc is in the drive; the tools that make an xiso (extract-xiso and others) write EB ("jmp") there, and both images this port was
 * made from came that way. An untouched dump has 7D: it is read as EB, here and by translate.py, so both are the same game. */
#define MEDIA_CHECK 0x13F32Cu
static uint8_t disc_byte(const uint8_t *b, size_t i) { return i == MEDIA_CHECK && b[i] == 0x7D ? 0xEB : b[i]; }
static const uint64_t k_sections = 0xDB76C3D743CA8776ULL;     /* FNV-1a of its section table */
static const uint64_t k_base[] = { 0, 0xFD90, 0x30600, 0x0FD90000, 0x18300000 };   /* where the game partition starts */

typedef struct { const WCHAR *path; uint32_t size; uint64_t sum; } known_file;
static const known_file k_files[] = {
#ifndef RAW2_DISC_MAKE_LIST
#include "raw2_files.inc"
#else
    { L"", 0, 0 }
#endif
};
#define KNOWN ((int)(sizeof k_files / sizeof k_files[0]))

/* ---- checksum: four lanes of 64 bits, as fast as the disk ---- */
typedef struct { uint64_t h[4], n; } sum_t;
static void sum_start(sum_t *s) { s->h[0] = 1; s->h[1] = 2; s->h[2] = 3; s->h[3] = 4; s->n = 0; }
static void sum_add(sum_t *s, const uint8_t *p, uint32_t n)     /* n: a multiple of 32 but for the last call */
{
    uint32_t i;
    s->n += n;
    while (n) {
        uint64_t w[4] = { 0, 0, 0, 0 };
        uint32_t k = n < 32 ? n : 32;
        memcpy(w, p, k);
        for (i = 0; i < 4; i++) {
            uint64_t v = (s->h[i] ^ w[i]) * 0x9E3779B185EBCA87ull;
            s->h[i] = v ^ (v >> 29);
        }
        p += k; n -= k;
    }
}
static uint64_t sum_end(const sum_t *s)
{
    uint64_t v = s->n;
    int i;
    for (i = 0; i < 4; i++) { v = (v ^ s->h[i]) * 0xC2B2AE3D27D4EB4Full; v ^= v >> 31; }
    return v;
}

/* ---- the image ---- */
static int rd(const raw2_disc *d, uint64_t off, void *buf, uint32_t n)
{
    LARGE_INTEGER li;
    DWORD got = 0;
    li.QuadPart = (LONGLONG)(d->base + off);
    return SetFilePointerEx(d->iso, li, NULL, FILE_BEGIN) && ReadFile(d->iso, buf, n, &got, NULL) && got == n;
}

static int add(raw2_disc *d, const WCHAR *path, uint32_t sector, uint32_t size)
{
    if (d->n == d->cap) {
        int cap = d->cap ? d->cap * 2 : 256;
        raw2_disc_file *f = (raw2_disc_file *)realloc(d->files, cap * sizeof *f);
        if (!f) return 0;
        d->files = f; d->cap = cap;
    }
    wcscpy_s(d->files[d->n].path, 128, path);
    d->files[d->n].sector = sector;
    d->files[d->n].size = size;
    d->n++;
    d->total += size;
    return 1;
}

/* Every entry of a directory, sector by sector (the tree links are not needed). 0, or the fault. */
static int walk(raw2_disc *d, uint32_t sector, uint32_t size, const WCHAR *dir, int depth)
{
    uint8_t *b;
    uint32_t p = 0;
    int r = 0;
    if (!size) return 0;
    if (size > (4u << 20) || depth > 12 || !(b = (uint8_t *)malloc(size))) return RAW2_DISC_DAMAGED;
    if (!rd(d, (uint64_t)sector * SECTOR, b, size)) { free(b); return RAW2_DISC_DAMAGED; }
    while (!r && p + 14 <= size) {
        uint32_t sec, len, n = b[p + 13], i;
        WCHAR name[256], path[128];
        if ((b[p] == 0xFF && b[p + 1] == 0xFF) || !n || p + 14 + n > size) { p = (p / SECTOR + 1) * SECTOR; continue; }
        memcpy(&sec, b + p + 4, 4);
        memcpy(&len, b + p + 8, 4);
        for (i = 0; i < n; i++) {                /* a name from the image never leaves the folder */
            uint8_t c = b[p + 14 + i];
            if (c < 32 || c > 126 || strchr("\\/:*?\"<>|", c)) { free(b); return RAW2_DISC_DAMAGED; }
            name[i] = c;
        }
        name[n] = 0;
        if (!wcscmp(name, L".") || !wcscmp(name, L"..") || wcslen(dir) + n + 2 > 128) { free(b); return RAW2_DISC_DAMAGED; }
        swprintf_s(path, 128, L"%s%s%s", dir, *dir ? L"\\" : L"", name);
        if (b[p + 12] & 0x10) r = walk(d, sec, len, path, depth + 1);
        else if (d->base + (uint64_t)sec * SECTOR + len > d->iso_size) r = RAW2_DISC_DAMAGED;       /* cut short */
        else if (!add(d, path, sec, len)) r = RAW2_DISC_DAMAGED;
        p = (p + 14 + n + 3) & ~3u;
    }
    free(b);
    return r;
}

int raw2_disc_find(const raw2_disc *d, const WCHAR *path)
{
    int i;
    for (i = 0; i < d->n; i++)
        if (!_wcsicmp(d->files[i].path, path)) return i;
    return -1;
}

int raw2_disc_read(const raw2_disc *d, int f, uint32_t off, void *buf, uint32_t n)
{
    return f >= 0 && f < d->n && (uint64_t)off + n <= d->files[f].size && rd(d, (uint64_t)d->files[f].sector * SECTOR + off, buf, n);
}

int raw2_disc_open(raw2_disc *d, const WCHAR *iso)
{
    LARGE_INTEGER sz;
    uint8_t b[28], *x;
    uint32_t rs = 0, rl = 0, n;
    int i, f, r = 0;
    memset(d, 0, sizeof *d);
    d->iso = CreateFileW(iso, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (d->iso == INVALID_HANDLE_VALUE || !GetFileSizeEx(d->iso, &sz)) return RAW2_DISC_NOT_IMAGE;
    d->iso_size = (uint64_t)sz.QuadPart;
    for (i = 0; i < (int)(sizeof k_base / sizeof k_base[0]) && !rs; i++) {
        d->base = k_base[i];
        if (rd(d, 0x10000, b, sizeof b) && !memcmp(b, "MICROSOFT*XBOX*MEDIA", 20)) {
            memcpy(&rs, b + 20, 4);
            memcpy(&rl, b + 24, 4);
        }
    }
    if (!rs) return RAW2_DISC_NOT_IMAGE;
    r = walk(d, rs, rl, L"", 0);
    /* which game: looked at first, because "another game" is a better answer than "damaged" */
    f = raw2_disc_find(d, L"default.xbe");
    if (f < 0) return r ? r : RAW2_DISC_NOT_IMAGE;
    n = d->files[f].size;
    if (n > (64u << 20) || n < 0x180 || !(x = (uint8_t *)malloc(n))) return RAW2_DISC_OTHER;
    if (!raw2_disc_read(d, f, 0, x, n)) r = RAW2_DISC_DAMAGED;
    else if ((d->region = raw2_xbe_is_ours(x, n)) == 0) {
        uint32_t base, cert;                                    /* the certificate's title says which game */
        WCHAR title[41] = L"";
        memcpy(&base, x + 0x104, 4);
        memcpy(&cert, x + 0x118, 4);
        if (cert - base <= n - 100) memcpy(title, x + (cert - base) + 12, 80);
        _wcsupr_s(title, 41);
        d->same_game = wcsstr(title, L"RAW2") || wcsstr(title, L"RAW 2");     /* (ours says "WWE RAW2") */
        if (d->same_game) raw2_xbe_why(x, n, d->why, sizeof d->why);
        r = RAW2_DISC_OTHER;
    }
    free(x);
    return r;
}

void raw2_disc_close(raw2_disc *d)
{
    if (d->iso && d->iso != INVALID_HANDLE_VALUE) CloseHandle(d->iso);
    free(d->files);
    memset(d, 0, sizeof *d);
}

/* ---- the folder ---- */
static int file_size_is(const WCHAR *path, uint32_t size)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesExW(path, GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        && a.nFileSizeLow == size && !a.nFileSizeHigh;
}

/* A movie that was converted (raw2_movieconv.h) has another ending: Movie\x.xmv -> Movie\x.<other> */
static int converted(const WCHAR *path)
{
    WCHAR pat[MAX_PATH];
    const WCHAR *dot = wcsrchr(path, L'.');
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int yes = 0;
    if (!dot || _wcsicmp(dot, L".xmv") || swprintf_s(pat, MAX_PATH, L"%.*s.*", (int)(dot - path), path) < 0) return 0;
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        const WCHAR *e = wcsrchr(fd.cFileName, L'.');
        if (e && _wcsicmp(e, L".xmv") && _wcsicmp(e, L".part") && _wcsicmp(e, L".tmp") && (fd.nFileSizeLow || fd.nFileSizeHigh)) yes = 1;
    } while (!yes && FindNextFileW(h, &fd));
    FindClose(h);
    return yes;
}

static void say(raw2_disc_job *j, uint64_t done, uint64_t total, const WCHAR *name)
{
    if (j->progress) j->progress(j->user, done, total, name);
}

/* Is it what the list says? default.xbe is the list's first and is looked at whole instead (raw2_xbe_is_ours): `buf`
 * holds all of it then, as it is smaller than CHUNK. */
static int sum_ok(const known_file *k, uint64_t sum, const uint8_t *buf, uint64_t n)
{
    return k == k_files ? n == k->size && raw2_xbe_is_ours(buf, (size_t)n) != 0 : sum == k->sum;
}

/* 1 the content is right, 0 not, -1 cancelled */
static int content_ok(const WCHAR *path, const known_file *k, uint8_t *buf, raw2_disc_job *j, uint64_t done, uint64_t total)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    sum_t s;
    DWORD got = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    sum_start(&s);
    while (ReadFile(f, buf, CHUNK, &got, NULL) && got) {
        sum_add(&s, buf, got);
        say(j, done + s.n, total, k->path);
        if (j->cancel && *j->cancel) { CloseHandle(f); return -1; }
    }
    CloseHandle(f);
    return s.n == k->size && sum_ok(k, sum_end(&s), buf, s.n);
}

static int make_dirs(const WCHAR *file)
{
    WCHAR t[MAX_PATH], *p;
    wcscpy_s(t, MAX_PATH, file);
    for (p = t + 3; *p; p++)
        if (*p == L'\\') { *p = 0; CreateDirectoryW(t, NULL); *p = L'\\'; }
    return 1;
}

static int write_fault(void)
{
    DWORD e = GetLastError();
    return e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL ? RAW2_DISC_FULL : RAW2_DISC_WRITE;
}

static int copy_one(const raw2_disc *d, int fi, const known_file *k, const WCHAR *path, uint8_t *buf, raw2_disc_job *j,
                    uint64_t done, uint64_t total)
{
    WCHAR part[MAX_PATH];
    uint32_t off = 0, size = d->files[fi].size;
    HANDLE f;
    sum_t s;
    int r = 0, i;
    if (swprintf_s(part, MAX_PATH, L"%s.part", path) < 0) return RAW2_DISC_WRITE;
    make_dirs(path);
    f = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return write_fault();
    sum_start(&s);
    while (!r && off < size) {
        uint32_t n = size - off < CHUNK ? size - off : CHUNK;
        DWORD put = 0;
        if (j->cancel && *j->cancel) r = RAW2_DISC_CANCELLED;
        else if (!raw2_disc_read(d, fi, off, buf, n)) r = RAW2_DISC_DAMAGED;
        else if (!WriteFile(f, buf, n, &put, NULL) || put != n) r = write_fault();
        else {
            sum_add(&s, buf, n);
            off += n;
            say(j, done + off, total, k->path);
        }
    }
    CloseHandle(f);
    if (!r && !sum_ok(k, sum_end(&s), buf, size)) r = RAW2_DISC_DAMAGED;
    for (i = 0; !r && !MoveFileExW(part, path, MOVEFILE_REPLACE_EXISTING); i++) {   /* (a virus scanner may hold it) */
        if (i == 20) r = RAW2_DISC_WRITE;
        Sleep(100);
    }
    if (r) DeleteFileW(part);
    return r;
}

uint64_t raw2_disc_room(const WCHAR *dir)
{
    WCHAR t[MAX_PATH], *p;
    ULARGE_INTEGER a;
    const WCHAR *test = _wgetenv(L"RAW2_LAUNCHER_ROOM");        /* (a full drive, for tests: megabytes) */
    if (test && *test) return (uint64_t)_wtoi(test) << 20;
    wcscpy_s(t, MAX_PATH, dir);
    while (GetFileAttributesW(t) == INVALID_FILE_ATTRIBUTES && (p = wcsrchr(t, L'\\')) != NULL) {
        if (p - t < 3) { p[1] = 0; break; }
        *p = 0;
    }
    return GetDiskFreeSpaceExW(t, &a, NULL, NULL) ? a.QuadPart : 0;
}

int raw2_disc_copy(const raw2_disc *d, const WCHAR *data, raw2_disc_job *j)
{
    uint8_t *buf = (uint8_t *)malloc(CHUNK), *want = (uint8_t *)calloc(1, KNOWN);
    uint64_t done = 0, total = 0;
    WCHAR path[MAX_PATH];
    int i, r = 0;
    j->copied = j->bad = 0; j->need = 0; j->name[0] = 0;
    if (!buf || !want || wcslen(data) > 180) { free(buf); free(want); return RAW2_DISC_WRITE; }
    for (i = 0; i < KNOWN; i++) total += k_files[i].size;
    /* what is there already */
    for (i = 0; !r && i < KNOWN; i++) {
        int ok;
        swprintf_s(path, MAX_PATH, L"%s\\%s", data, k_files[i].path);
        ok = file_size_is(path, k_files[i].size);
        if (ok && j->deep) ok = content_ok(path, &k_files[i], buf, j, done, total);
        if (!ok && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && converted(path)) ok = 1;
        if (ok < 0 || (j->cancel && *j->cancel)) { r = RAW2_DISC_CANCELLED; break; }
        if (j->deep) done += k_files[i].size;
        if (ok) continue;
        want[i] = 1;
        j->bad++;
        j->need += k_files[i].size;
        if (!j->name[0]) wcscpy_s(j->name, 128, k_files[i].path);
    }
    if (!r && !d) r = j->bad ? RAW2_DISC_MISSING : RAW2_DISC_OK;
    else if (!r && j->bad) {
        if (raw2_disc_room(data) < j->need + (64u << 20)) r = RAW2_DISC_FULL;
        for (done = 0, i = 1; !r && i <= KNOWN; i++) {          /* default.xbe is the list's first: copied last */
            const known_file *k = &k_files[i % KNOWN];
            int fi;
            if (!want[i % KNOWN]) continue;
            wcscpy_s(j->name, 128, k->path);
            swprintf_s(path, MAX_PATH, L"%s\\%s", data, k->path);
            fi = raw2_disc_find(d, k->path);
            if (fi < 0 || d->files[fi].size != k->size) { r = RAW2_DISC_DAMAGED; break; }
            r = copy_one(d, fi, k, path, buf, j, done, j->need);
            done += k->size;
            if (!r) j->copied++;
        }
    }
    free(buf);
    free(want);
    return r;
}

int raw2_disc_remove(const WCHAR *data)
{
    WCHAR path[MAX_PATH], *s;
    int i, n = 0;
    if (wcslen(data) > 180) return 0;
    for (i = 0; i < KNOWN; i++) {
        swprintf_s(path, MAX_PATH, L"%s\\%s", data, k_files[i].path);
        if (DeleteFileW(path)) n++;
    }
    for (i = KNOWN - 1; i >= 0; i--) {                          /* folders, when they are empty now */
        swprintf_s(path, MAX_PATH, L"%s\\%s", data, k_files[i].path);
        while ((s = wcsrchr(path, L'\\')) != NULL && s > path + wcslen(data)) { *s = 0; RemoveDirectoryW(path); }
    }
    RemoveDirectoryW(data);
    return n;
}

/* Is it a program this port's code fits? RAW2_EUROPE, RAW2_USA, or 0.
 * Only what the code is made from is compared: everything after the header (the sections: code, data, pictures) and the
 * header's fields the loader and the translator read. The rest of the header (signature, dates, the certificate with its
 * region and version, library names) differs between printings of the disc: the European and the American program
 * differ there only, and a raw dump of an American disc came with a header neither of them has (GitHub issue 1). */
int raw2_xbe_is_ours(const void *p, size_t n)
{
    static const struct { uint32_t at, value; } k_fields[] = {
        { 0x104, 0x00010000 },  /* base */            { 0x118, 0x00010180 },  /* certificate */
        { 0x11C, 14 },          /* sections */        { 0x120, 0x0001036C },  /* section table */
        { 0x128, 0xA8E8E8F6 },  /* entry point */     { 0x12C, 0x0024D684 },  /* TLS */
        { 0x158, 0x5B4EDB16 },  /* kernel imports */
    };
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = 1469598103934665603ull;
    uint32_t v, region, version;
    size_t i;
    if (n != 2596864 || memcmp(b, "XBEH", 4)) return 0;
    for (i = 0; i < sizeof k_fields / sizeof k_fields[0]; i++) {
        memcpy(&v, b + k_fields[i].at, 4);
        if (v != k_fields[i].value) return 0;
    }
    for (i = 0x36C; i < 0x36C + 14 * 56; i++) h = (h ^ b[i]) * 1099511628211ull;     /* the section table */
    if (h != k_sections) return 0;
    h = 1469598103934665603ull;
    for (i = 0x1000; i < n; i++) h = (h ^ disc_byte(b, i)) * 1099511628211ull;
    if (h != k_body) return 0;
    memcpy(&v, b + 0x180 + 8, 4);                                       /* the certificate's title id */
    memcpy(&region, b + 0x180 + 0xA0, 4);
    memcpy(&version, b + 0x180 + 0xAC, 4);
    if (v != 0x5451000D) return 0;
    if ((region & 1) && (region & 4)) return version == 1 ? RAW2_USA : RAW2_EUROPE;    /* (a tool opened it to all regions: the American disc is version 1, the European 2) */
    return region & 1 ? RAW2_USA : RAW2_EUROPE;                         /* (1 North America, 4 Europe) */
}

/* Why raw2_xbe_is_ours said no, in a short line for the launcher's message and Logs\install.txt: sizes, header fields and which
 * sections differ, by name. Numbers and names only, nothing of the game. ("text data": the code and the data differ -- another
 * build of the game, which this port's code does not fit as it is.) */
void raw2_xbe_why(const void *p, size_t n, char *out, int len)
{
    static const struct { const char *name; uint64_t fnv; } k_sec[] = {
        { ".text", 0x40F85E0233E3E263ULL }, { "D3D", 0xFA1464EDA67B862EULL }, { "D3DX", 0x30442AD16329D510ULL },
        { "XGRPH", 0x44BE8BA634E5FC08ULL }, { "DSOUND", 0x21F066B10AB27F40ULL }, { "WMADEC", 0x18F848D7798597D7ULL },
        { "XMV", 0x1E6DA7D8BE5B276BULL }, { "XPP", 0x452EFBA7860A84B7ULL }, { ".rdata", 0xF70019B83E09F105ULL },
        { ".data", 0xD416906B50A68CC6ULL }, { "DOLBY", 0xD60B23E50661C499ULL }, { "$$XTIMAGE", 0x35845B7F24A5D5F0ULL },
        { "$$XSIMAGE", 0x37382F5C8C6184A4ULL }, { ".XTLID", 0x366AC25B2F23FAD2ULL },
    };
    static const struct { uint32_t at, value; const char *name; } k_f[] = {
        { 0x104, 0x00010000, "base" }, { 0x118, 0x00010180, "cert" }, { 0x11C, 14, "nsec" }, { 0x120, 0x0001036C, "sectab" },
        { 0x128, 0xA8E8E8F6, "entry" }, { 0x12C, 0x0024D684, "tls" }, { 0x158, 0x5B4EDB16, "thunk" },
    };
    const uint8_t *b = (const uint8_t *)p;
    uint32_t base = 0, cert = 0, nsec = 0, tab = 0, v = 0, tid = 0, reg = 0, ver = 0;
    int k = 0, i, other = 0;
    size_t j;
#define PUT(...) do { if (k < len) k += snprintf(out + k, (size_t)(len - k), __VA_ARGS__); } while (0)
    out[0] = 0;
    if (n < 0x200 || memcmp(b, "XBEH", 4)) { PUT("not an xbe, %u bytes", (unsigned)n); return; }
    memcpy(&base, b + 0x104, 4); memcpy(&cert, b + 0x118, 4); memcpy(&nsec, b + 0x11C, 4); memcpy(&tab, b + 0x120, 4);
    if (cert - base + 0xB0 <= n) { memcpy(&tid, b + cert - base + 8, 4); memcpy(&reg, b + cert - base + 0xA0, 4); memcpy(&ver, b + cert - base + 0xAC, 4); }
    PUT("size %u%s, title %08X, region %X, version %u;", (unsigned)n, n == 2596864 ? "" : " (2596864)", tid, reg, ver);
    for (i = 0; i < (int)(sizeof k_f / sizeof k_f[0]); i++) {
        memcpy(&v, b + k_f[i].at, 4);
        if (v != k_f[i].value) PUT(" %s %X;", k_f[i].name, v);
    }
    PUT(" differs:");
    for (i = 0; i < (int)nsec && i < 32 && tab - base + (uint32_t)(i + 1) * 56 <= n; i++) {
        const uint8_t *e = b + tab - base + i * 56;
        uint32_t raw, rsz, na;
        char name[16] = "";
        uint64_t h = 1469598103934665603ull;
        int s, known = 0;
        memcpy(&raw, e + 12, 4); memcpy(&rsz, e + 16, 4); memcpy(&na, e + 20, 4);
        if (na - base < n) for (j = 0; j < sizeof name - 1 && na - base + j < n && b[na - base + j] >= 0x20 && b[na - base + j] < 0x7F; j++) name[j] = (char)b[na - base + j];
        if ((uint64_t)raw + rsz > n) { PUT(" %s(cut)", name); continue; }
        for (j = raw; j < (size_t)raw + rsz; j++) h = (h ^ disc_byte(b, j)) * 1099511628211ull;
        for (s = 0; s < (int)(sizeof k_sec / sizeof k_sec[0]); s++)
            if (!strcmp(name, k_sec[s].name)) { known = 1; if (h != k_sec[s].fnv) PUT(" %s", name); }
        if (!known) { PUT(" +%s", name); other++; }
    }
    if (nsec != 14 && !other) PUT(" (%u sections)", nsec);
#undef PUT
}

#ifdef RAW2_DISC_MAKE_LIST      /* port/tools/make_files.sh: raw2_files.inc from the owner's image */
int wmain(int argc, WCHAR **argv)
{
    raw2_disc d;
    uint8_t *buf = (uint8_t *)malloc(CHUNK);
    int r = raw2_disc_open(&d, argv[1]), i, x, k;
    if (r) { fprintf(stderr, "not the right image (%d)\n", r); return r; }
    x = raw2_disc_find(&d, L"default.xbe");
    printf("/* made by port/tools/make_files.sh: the European disc's files (path, size, checksum); default.xbe is first (the American one: raw2_disc.c) */\n");
    for (k = -1; k < d.n; k++) {
        uint32_t off = 0, n;
        sum_t s;
        if (k == x) continue;
        i = k < 0 ? x : k;
        sum_start(&s);
        for (; off < d.files[i].size; off += n) {
            n = d.files[i].size - off < CHUNK ? d.files[i].size - off : CHUNK;
            if (!raw2_disc_read(&d, i, off, buf, n)) return 1;
            sum_add(&s, buf, n);
        }
        printf("{ L\"");
        for (r = 0; d.files[i].path[r]; r++) printf(d.files[i].path[r] == '\\' ? "\\\\" : "%c", (char)d.files[i].path[r]);
        printf("\", %u, 0x%016llXull },\n", d.files[i].size, (unsigned long long)sum_end(&s));
    }
    raw2_disc_close(&d);
    return 0;
}
#endif
