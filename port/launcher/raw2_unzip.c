/* Unpacking an update: a zip reader with its own inflate, so that nothing has to be shipped or started for it.
 * The inflate is the Buffy TVS port's launcher/unzip.c (after zlib's "puff" by Mark Adler); the zip part is new:
 * all sizes and places are 64-bit sums checked against the file, and all names are checked before any is written. */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "raw2_unzip.h"

/* ---- inflate ---------------------------------------------------------- */

typedef struct {
    const uint8_t *in;
    size_t in_len, in_pos;
    uint8_t *out;
    size_t out_len, out_pos;
    uint32_t bitbuf;
    int bitcnt;
    int error;
} Inflate;

typedef struct {
    short count[16];   /* codes of each length */
    short symbol[320]; /* symbols in canonical order */
} Huffman;

static int bits(Inflate *s, int need)
{
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) {
            s->error = 1;
            return 0;
        }
        val |= (uint32_t)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1));
}

static int stored(Inflate *s)
{
    unsigned len;
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->in_pos + 4 > s->in_len)
        return 1;
    len = s->in[s->in_pos] | (s->in[s->in_pos + 1] << 8);
    if ((s->in[s->in_pos + 2] | (s->in[s->in_pos + 3] << 8)) != (~len & 0xFFFF))
        return 1;
    s->in_pos += 4;
    if (s->in_pos + len > s->in_len || s->out_pos + len > s->out_len)
        return 1;
    memcpy(s->out + s->out_pos, s->in + s->in_pos, len);
    s->in_pos += len;
    s->out_pos += len;
    return 0;
}

static int decode(Inflate *s, const Huffman *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len <= 15; len++) {
        int count;
        code |= bits(s, 1);
        if (s->error)
            return -1;
        count = h->count[len];
        if (code - count < first)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

/* 0 if complete, < 0 if over-subscribed or incomplete (allowed for single codes). */
static int construct(Huffman *h, const short *length, int n)
{
    short offs[16];
    int symbol, len, left;
    for (len = 0; len <= 15; len++)
        h->count[len] = 0;
    for (symbol = 0; symbol < n; symbol++)
        h->count[length[symbol]]++;
    if (h->count[0] == n)
        return 0;
    left = 1;
    for (len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
            return left;
    }
    offs[1] = 0;
    for (len = 1; len < 15; len++)
        offs[len + 1] = offs[len] + h->count[len];
    for (symbol = 0; symbol < n; symbol++)
        if (length[symbol] != 0)
            h->symbol[offs[length[symbol]]++] = (short)symbol;
    return left;
}

static int codes(Inflate *s, const Huffman *lencode, const Huffman *distcode)
{
    static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                   3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                    6145, 8193, 12289, 16385, 24577};
    static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                   7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    int symbol;
    do {
        symbol = decode(s, lencode);
        if (symbol < 0)
            return 1;
        if (symbol < 256) {
            if (s->out_pos >= s->out_len)
                return 1;
            s->out[s->out_pos++] = (uint8_t)symbol;
        } else if (symbol > 256) {
            size_t len, dist;
            symbol -= 257;
            if (symbol >= 29)
                return 1;
            len = lbase[symbol] + bits(s, lext[symbol]);
            symbol = decode(s, distcode);
            if (symbol < 0 || symbol >= 30)
                return 1;
            dist = dbase[symbol] + bits(s, dext[symbol]);
            if (s->error || dist > s->out_pos || s->out_pos + len > s->out_len)
                return 1;
            while (len--) {
                s->out[s->out_pos] = s->out[s->out_pos - dist];
                s->out_pos++;
            }
        }
    } while (symbol != 256);
    return s->error;
}

static int fixed(Inflate *s)
{
    static Huffman lencode, distcode;
    static int built = 0;
    if (!built) {
        short lengths[288];
        int symbol;
        for (symbol = 0; symbol < 144; symbol++) lengths[symbol] = 8;
        for (; symbol < 256; symbol++) lengths[symbol] = 9;
        for (; symbol < 280; symbol++) lengths[symbol] = 7;
        for (; symbol < 288; symbol++) lengths[symbol] = 8;
        construct(&lencode, lengths, 288);
        for (symbol = 0; symbol < 30; symbol++) lengths[symbol] = 5;
        construct(&distcode, lengths, 30);
        built = 1;
    }
    return codes(s, &lencode, &distcode);
}

static int dynamic(Inflate *s)
{
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    short lengths[320];
    Huffman lencode, distcode;
    int nlen = bits(s, 5) + 257, ndist = bits(s, 5) + 1, ncode = bits(s, 4) + 4, index, err;
    if (s->error || nlen > 286 || ndist > 30)
        return 1;
    for (index = 0; index < ncode; index++)
        lengths[order[index]] = (short)bits(s, 3);
    for (; index < 19; index++)
        lengths[order[index]] = 0;
    if (s->error || construct(&lencode, lengths, 19) != 0)
        return 1;
    index = 0;
    while (index < nlen + ndist) {
        int symbol = decode(s, &lencode), len = 0;
        if (symbol < 0)
            return 1;
        if (symbol < 16) {
            lengths[index++] = (short)symbol;
        } else {
            if (symbol == 16) {
                if (index == 0)
                    return 1;
                len = lengths[index - 1];
                symbol = 3 + bits(s, 2);
            } else if (symbol == 17) {
                symbol = 3 + bits(s, 3);
            } else {
                symbol = 11 + bits(s, 7);
            }
            if (index + symbol > nlen + ndist)
                return 1;
            while (symbol--)
                lengths[index++] = (short)len;
        }
    }
    if (s->error || lengths[256] == 0)
        return 1;
    err = construct(&lencode, lengths, nlen);
    if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1]))
        return 1;
    err = construct(&distcode, lengths + nlen, ndist);
    if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1]))
        return 1;
    return codes(s, &lencode, &distcode);
}

static int inflate_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len)
{
    Inflate s;
    int last, type, err;
    memset(&s, 0, sizeof s);
    s.in = in;
    s.in_len = in_len;
    s.out = out;
    s.out_len = out_len;
    do {
        last = bits(&s, 1);
        type = bits(&s, 2);
        if (s.error)
            return 0;
        err = type == 0 ? stored(&s) : type == 1 ? fixed(&s) : type == 2 ? dynamic(&s) : 1;
        if (err)
            return 0;
    } while (!last);
    return s.out_pos == out_len;
}

/* ---- zip ---- */
static uint32_t rd16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int raw2_unzip_safe(const WCHAR *name)
{
    static const WCHAR *const dev[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM", L"LPT", L"CONIN$", L"CONOUT$" };
    const WCHAR *p = name, *e;
    size_t n, i, l;
    if (!*p || wcslen(p) >= 120) return 0;
    for (;; p = e + 1) {
        for (e = p; *e && *e != L'\\'; e++) if (*e < 32 || wcschr(L"<>:\"/|?*", *e)) return 0;
        n = (size_t)(e - p);
        if (!n || p[n - 1] == L'.' || p[n - 1] == L' ' || p[0] == L' ') return 0;       /* (with "." and "..") */
        for (l = 0; l < n && p[l] != L'.'; l++) {}                                      /* the name before its first dot */
        while (l && p[l - 1] == L' ') l--;
        for (i = 0; i < _countof(dev); i++) {
            size_t k = wcslen(dev[i]);
            if (!_wcsnicmp(p, dev[i], k) && (l == k || ((i == 4 || i == 5) && l == 4))) return 0;
        }
        if (!*e) return 1;
    }
}

typedef struct { const uint8_t *z; uint64_t size; } zfile;
typedef struct { uint32_t method, csize, usize, loff; WCHAR name[260]; int folder; } zentry;

static int entry_at(const zfile *f, uint64_t *at, zentry *e)            /* the central directory's next one */
{
    const uint8_t *c = f->z + *at;
    uint32_t flags, nlen, k;
    char raw[256];
    int n;
    if (*at + 46 > f->size || rd32(c) != 0x02014b50) return 0;
    flags = rd16(c + 8);
    e->method = rd16(c + 10); e->csize = rd32(c + 20); e->usize = rd32(c + 24); e->loff = rd32(c + 42);
    nlen = rd16(c + 28);
    if (!nlen || nlen >= sizeof raw || *at + 46 + nlen > f->size || (flags & 1) || e->usize > 512u << 20 || (e->method != 0 && e->method != 8)) return 0;
    memcpy(raw, c + 46, nlen);
    raw[nlen] = 0;
    if (strlen(raw) != nlen) return 0;
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, -1, e->name, 260);
    if (n < 2) return 0;
    for (k = 0; e->name[k]; k++) if (e->name[k] == L'/') e->name[k] = L'\\';
    e->folder = e->name[k - 1] == L'\\';
    if (e->folder) e->name[k - 1] = 0;
    *at += 46ull + nlen + rd16(c + 30) + rd16(c + 32);
    return 1;
}

static int unpack(const zfile *f, const zentry *e, const WCHAR *path, volatile LONG *cancel)
{
    uint64_t l = e->loff, d;
    uint8_t *out = NULL;
    const uint8_t *data;
    HANDLE h;
    uint32_t done = 0;
    int r = UNZIP_OK;
    if (l + 30 > f->size || rd32(f->z + l) != 0x04034b50) return UNZIP_DAMAGED;
    d = l + 30 + rd16(f->z + l + 26) + rd16(f->z + l + 28);
    if (d + e->csize > f->size) return UNZIP_DAMAGED;
    data = f->z + d;
    if (e->method == 8) {
        out = (uint8_t *)malloc(e->usize ? e->usize : 1);
        if (!out) return UNZIP_WRITE;
        if (!inflate_raw(data, e->csize, out, e->usize)) { free(out); return UNZIP_DAMAGED; }
        data = out;
    } else if (e->csize != e->usize) return UNZIP_DAMAGED;
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) r = UNZIP_WRITE;
    while (!r && done < e->usize) {
        DWORD k = e->usize - done > 1u << 20 ? 1u << 20 : e->usize - done, w = 0;
        if (cancel && *cancel) r = UNZIP_STOPPED;
        else if (!WriteFile(h, data + done, k, &w, NULL) || w != k) r = UNZIP_WRITE;
        done += k;
    }
    if (h != INVALID_HANDLE_VALUE) {
        if (!r && !FlushFileBuffers(h)) r = UNZIP_WRITE;
        CloseHandle(h);
    }
    free(out);
    return r;
}

int raw2_unzip(const WCHAR *zip, const WCHAR *to, int (*ok)(const WCHAR *), unzip_list *list,
               void (*progress)(void *, uint64_t, uint64_t, const WCHAR *), volatile LONG *cancel)
{
    HANDLE h = CreateFileW(zip, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL), map = NULL;
    LARGE_INTEGER size;
    zfile f = { NULL, 0 };
    zentry e;
    uint64_t at, start, i, done = 0;
    uint32_t count, k;
    WCHAR top[120] = L"", path[MAX_PATH * 2], *p;
    size_t tl = 0;
    int r = UNZIP_DAMAGED, pass, n;
    memset(list, 0, sizeof *list);
    if (h == INVALID_HANDLE_VALUE) return UNZIP_DAMAGED;
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 22 || size.QuadPart > 0x7FFFFFFF
        || !(map = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL)) || !(f.z = (const uint8_t *)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0))) goto end;
    f.size = (uint64_t)size.QuadPart;
    for (i = f.size - 22; rd32(f.z + i) != 0x06054b50; i--) if (!i || f.size - i > 22 + 65535) goto end;
    count = rd16(f.z + i + 10);
    start = rd32(f.z + i + 16);
    if (!count || count > 400) goto end;
    for (pass = 0; pass < 2; pass++) {                          /* first the names of all, then the files */
        if (pass && !to) break;
        for (k = 0, n = 0, at = start; k < count; k++) {
            const WCHAR *name;
            if (!entry_at(&f, &at, &e)) { r = UNZIP_DAMAGED; goto end; }
            if (!k && !pass) {                                  /* everything lies in one folder: it is left out */
                wcsncpy_s(top, 120, e.name, _TRUNCATE);
                if ((p = wcschr(top, L'\\')) != NULL) *p = 0; else if (!e.folder) top[0] = 0;
                tl = wcslen(top);
            }
            wcsncpy_s(list->bad, 120, e.name, _TRUNCATE);
            r = UNZIP_NAME;
            if (!raw2_unzip_safe(e.name)) goto end;
            name = e.name;
            if (tl) {
                if (_wcsnicmp(name, top, tl) || (name[tl] && name[tl] != L'\\')) goto end;
                if (!name[tl]) { if (e.folder) continue; goto end; }
                name += tl + 1;
            }
            if (e.folder) continue;
            if (!pass) {
                int j;
                for (j = 0; j < list->n; j++) if (!_wcsicmp(list->name[j], name)) goto end;     /* twice */
                if (list->n >= UNZIP_MAX || (ok && !ok(name))) goto end;
                wcscpy_s(list->name[list->n++], 120, name);
                list->bytes += e.usize;
                if (list->bytes > 1024ull << 20) goto end;
                continue;
            }
            if (cancel && *cancel) { r = UNZIP_STOPPED; goto end; }
            if (progress) progress(NULL, done, list->bytes, name);
            if (swprintf_s(path, MAX_PATH * 2, L"%s\\%s", to, name) < 0) goto end;
            for (p = path + wcslen(to) + 1; *p; p++) if (*p == L'\\') { *p = 0; CreateDirectoryW(path, NULL); *p = L'\\'; }
            if ((r = unpack(&f, &e, path, cancel)) != 0) goto end;
            done += e.usize;
            n++;
        }
    }
    list->bad[0] = 0;
    r = list->n ? UNZIP_OK : UNZIP_DAMAGED;
end:
    if (f.z) UnmapViewOfFile(f.z);
    if (map) CloseHandle(map);
    CloseHandle(h);
    return r;
}
