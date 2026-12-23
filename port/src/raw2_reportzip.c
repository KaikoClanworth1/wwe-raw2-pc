/* See raw2_reportzip.h. */
#include <windows.h>
#include <intrin.h>
#include <share.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raw2_reportzip.h"

#define REPORTS_KEPT 10
#define TEXT_MAX  (6u << 20)             /* of one log: its first quarter MB and its end */
#define DUMP_MAX  (48u << 20)

/* ── deflate: matches in 32 KB, fixed codes. Logs shrink to about a sixth. ── */

typedef struct { uint8_t *p; size_t n, cap; uint32_t bits; int nb; int bad; } Out;

static void put_byte(Out *o, unsigned b)
{
    if (o->n == o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 65536;
        uint8_t *q = (uint8_t *)realloc(o->p, cap);
        if (!q) { o->bad = 1; o->n = 0; return; }
        o->p = q;
        o->cap = cap;
    }
    o->p[o->n++] = (uint8_t)b;
}

static void put_bits(Out *o, uint32_t v, int n)
{
    o->bits |= v << o->nb;
    o->nb += n;
    while (o->nb >= 8) {
        put_byte(o, o->bits & 0xFF);
        o->bits >>= 8;
        o->nb -= 8;
    }
}

static void put_code(Out *o, uint32_t code, int n)          /* Huffman codes go highest bit first */
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < n; i++)
        r |= ((code >> i) & 1) << (n - 1 - i);
    put_bits(o, r, n);
}

static void symbol(Out *o, unsigned s)
{
    if (s < 144) put_code(o, 0x30 + s, 8);
    else if (s < 256) put_code(o, 0x190 + s - 144, 9);
    else if (s < 280) put_code(o, s - 256, 7);
    else put_code(o, 0xC0 + s - 280, 8);
}

static void match_(Out *o, unsigned len, unsigned dist)
{
    static const uint16_t lb[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t le[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const uint16_t db[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                     6145, 8193, 12289, 16385, 24577 };
    int i = 28, d = 29;
    while (lb[i] > len) i--;
    symbol(o, 257u + (unsigned)i);
    if (le[i]) put_bits(o, len - lb[i], le[i]);
    while (db[d] > dist) d--;
    put_code(o, (uint32_t)d, 5);
    if (d >= 4) put_bits(o, dist - db[d], d / 2 - 1);
}

static int deflate_(const uint8_t *p, size_t n, Out *o)
{
    enum { H = 1 << 15, W = 32768 };
    int32_t *head = (int32_t *)malloc(H * sizeof *head), *prev = (int32_t *)malloc(W * sizeof *prev);
    size_t i = 0;
    if (!head || !prev) { free(head); free(prev); return 0; }
    memset(head, 0xFF, H * sizeof *head);
    put_bits(o, 1, 1);                                      /* the last block; */
    put_bits(o, 1, 2);                                      /* fixed codes */
#define HASH(q) ((((uint32_t)(q)[0] | (uint32_t)(q)[1] << 8 | (uint32_t)(q)[2] << 16) * 2654435761u) >> 17)
    while (i < n && !o->bad) {
        unsigned best = 0, dist = 0, step;
        if (i + 3 <= n) {
            int32_t c = head[HASH(p + i)];
            int tries = 24;
            size_t max = n - i < 258 ? n - i : 258;
            while (c >= 0 && i - (size_t)c <= W - 1 && tries--) {
                unsigned l = 0;
                if (p[c + best] == p[i + best]) {
                    while (l < max && p[c + l] == p[i + l]) l++;
                    if (l > best) {
                        best = l;
                        dist = (unsigned)(i - (size_t)c);
                        if (l == max) break;
                    }
                }
                c = prev[c & (W - 1)];
            }
        }
        if (best >= 4 || (best == 3 && dist < 4096)) { match_(o, best, dist); step = best; }
        else { symbol(o, p[i]); step = 1; }
        while (step--) {
            if (i + 3 <= n) {
                uint32_t h = HASH(p + i);
                prev[i & (W - 1)] = head[h];
                head[h] = (int32_t)i;
            }
            i++;
        }
    }
    symbol(o, 256);
    if (o->nb) put_bits(o, 0, 8 - o->nb);
    free(head);
    free(prev);
    return !o->bad;
}

/* ── zip ── */

typedef struct { FILE *f; Out central; int count; WORD time, date; } Zip;

static uint32_t crc32_(const uint8_t *p, size_t n)
{
    static uint32_t t[256];
    uint32_t c, k, j;
    if (!t[1])
        for (k = 0; k < 256; k++) {
            for (c = k, j = 0; j < 8; j++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[k] = c;
        }
    for (c = ~0u; n--; p++) c = t[(c ^ *p) & 0xFF] ^ (c >> 8);
    return ~c;
}

static void w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t *p, uint32_t v) { w16(p, v & 0xFFFF); w16(p + 2, v >> 16); }

static void zip_add(Zip *z, const char *name, const uint8_t *data, size_t n)
{
    uint8_t h[30] = { 0 }, c[46] = { 0 };
    Out o = { 0 };
    size_t len = strlen(name), i;
    long at = ftell(z->f);
    int packed = deflate_(data, n, &o) && o.n < n;
    w32(h, 0x04034B50u);
    w16(h + 4, 20);
    w16(h + 6, 0x800);                                      /* names are UTF-8 */
    w16(h + 8, packed ? 8 : 0);
    w16(h + 10, z->time);
    w16(h + 12, z->date);
    w32(h + 14, crc32_(data, n));
    w32(h + 18, (uint32_t)(packed ? o.n : n));
    w32(h + 22, (uint32_t)n);
    w16(h + 26, (unsigned)len);
    fwrite(h, 1, 30, z->f);
    fwrite(name, 1, len, z->f);
    fwrite(packed ? o.p : data, 1, packed ? o.n : n, z->f);
    free(o.p);
    w32(c, 0x02014B50u);
    w16(c + 4, 20);
    memcpy(c + 6, h + 4, 26);
    w32(c + 42, (uint32_t)at);
    for (i = 0; i < 46; i++) put_byte(&z->central, c[i]);
    for (i = 0; i < len; i++) put_byte(&z->central, (uint8_t)name[i]);
    z->count++;
}

/* ── the player's name ─────────────────────────────────────────────────── */

static struct { wchar_t w[64]; char a[130], u[130]; int anywhere; } s_name[6];
static int s_names;

static void add_name(const wchar_t *w, int anywhere)
{
    int i;
    if (wcslen(w) < 2 || wcslen(w) > 60 || s_names == 6)
        return;
    for (i = 0; i < s_names; i++)
        if (!_wcsicmp(s_name[i].w, w)) return;
    wcscpy_s(s_name[s_names].w, 64, w);
    WideCharToMultiByte(CP_ACP, 0, w, -1, s_name[s_names].a, 130, NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s_name[s_names].u, 130, NULL, NULL);
    s_name[s_names++].anywhere = anywhere && wcslen(w) >= 4;
}

static void find_names(void)
{
    wchar_t b[MAX_PATH], s[MAX_PATH], *p;
    DWORD n = MAX_PATH;
    s_names = 0;
    if (GetUserNameW(b, &n)) add_name(b, 0);
    if (GetEnvironmentVariableW(L"USERPROFILE", b, MAX_PATH)) {
        if ((p = wcsrchr(b, L'\\')) != NULL) add_name(p + 1, 0);
        if (GetShortPathNameW(b, s, MAX_PATH) && (p = wcsrchr(s, L'\\')) != NULL) add_name(p + 1, 0);
    }
    n = MAX_PATH;
    if (GetComputerNameW(b, &n)) add_name(b, 1);
}

static int alnum(unsigned c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c >= 0x80; }
static unsigned low(unsigned c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* A name counts where it is a folder or a value (after \ / =), so that a player called "Game" does not lose
 * every "game" in the logs. Replaced letter for letter: a minidump stays readable. */
static void scrub(uint8_t *p, size_t n)
{
    int k, step;
    for (k = 0; k < s_names; k++)
        for (step = 1; step <= 2; step++) {
            int form;
            for (form = 0; form < (step == 1 ? 2 : 1); form++) {
                const char *a = form ? s_name[k].u : s_name[k].a;
                const wchar_t *w = s_name[k].w;
                size_t len = step == 1 ? strlen(a) : wcslen(w), i, j;
                unsigned first = low(step == 1 ? (uint8_t)a[0] : w[0] & 0xFF);
                if (form && !strcmp(s_name[k].a, s_name[k].u)) continue;
                for (i = 0; i + len * (size_t)step <= n; i++) {
                    unsigned before, after;
                    if (low(p[i]) != first) continue;
                    for (j = 1; j < len; j++)
                        if (step == 1 ? low(p[i + j]) != low((uint8_t)a[j])
                                      : low(p[i + j * 2]) != low(w[j] & 0xFF) || p[i + j * 2 + 1] != w[j] >> 8) break;
                    if (j < len || (step == 2 && p[i + 1] != w[0] >> 8)) continue;
                    before = i >= (size_t)step ? p[i - (size_t)step] : 0;
                    after = i + len * (size_t)step < n ? p[i + len * (size_t)step] : 0;
                    if (alnum(after) || (s_name[k].anywhere ? alnum(before) : before != '\\' && before != '/' && before != '=')) continue;
                    for (j = 0; j < len; j++)
                        p[i + j * (size_t)step] = 'x';
                }
            }
        }
}

/* ── collecting ────────────────────────────────────────────────────────── */

static uint8_t *load(const char *path, size_t max, size_t *n)
{
    FILE *f = _fsopen(path, "rb", _SH_DENYNO);              /* the game may be writing it */
    uint8_t *b = NULL;
    long size;
    *n = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size >= 0 && (b = (uint8_t *)malloc((size < (long)max ? (size_t)size : max) + 64)) != NULL) {
        if ((size_t)size <= max) {
            *n = fread(b, 1, (size_t)size, f);
        } else {
            size_t head = 256u << 10;
            *n = fread(b, 1, head, f);
            *n += (size_t)sprintf_s((char *)b + *n, 64, "\n... %ld bytes left out ...\n", size - (long)max);
            fseek(f, -(long)(max - head), SEEK_END);
            *n += fread(b + *n, 1, max - head, f);
        }
    }
    fclose(f);
    return b;
}

static int add_file(Zip *z, const char *path, const char *name, size_t max)
{
    size_t n;
    uint8_t *b = load(path, max, &n);
    if (!b) return 0;
    scrub(b, n);
    zip_add(z, name, b, n);
    free(b);
    return 1;
}

static int newest_first(const void *a, const void *b) { return strcmp((const char *)b, (const char *)a); }

/* The newest `keep` files of a pattern, by name (the names carry the date). With z NULL: the others are deleted. */
static int add_newest(Zip *z, const char *dir, const char *pattern, const char *sub, int keep, size_t max)
{
    static char name[300][100];
    char p[MAX_PATH], in[140];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int n = 0, i;
    sprintf_s(p, MAX_PATH, "%s\\%s", dir, pattern);
    h = FindFirstFileA(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do
        if (n < 300 && strlen(fd.cFileName) < 100 && !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            strcpy_s(name[n++], 100, fd.cFileName);
    while (FindNextFileA(h, &fd));
    FindClose(h);
    qsort(name, (size_t)n, 100, newest_first);
    for (i = z ? 0 : keep; i < (z && n > keep ? keep : n); i++) {
        sprintf_s(p, MAX_PATH, "%s\\%s", dir, name[i]);
        sprintf_s(in, sizeof in, "%s%s", sub, name[i]);
        if (!z) DeleteFileA(p);
        else if (strstr(pattern, ".dmp") && fd.nFileSizeHigh) continue;
        else add_file(z, p, in, max);
    }
    return n;
}

typedef struct { char *p; size_t n, cap; } Text;
static void put(Text *t, const char *fmt, ...)
{
    va_list ap;
    if (t->n + 2048 > t->cap) {
        char *q = (char *)realloc(t->p, t->cap + 65536);
        if (!q) return;
        t->p = q;
        t->cap += 65536;
    }
    va_start(ap, fmt);
    _vsnprintf_s(t->p + t->n, t->cap - t->n, _TRUNCATE, fmt, ap);
    va_end(ap);
    t->n += strlen(t->p + t->n);
}
static void add_text(Zip *z, const char *name, Text *t)
{
    if (t->p) {
        scrub((uint8_t *)t->p, t->n);
        zip_add(z, name, (const uint8_t *)t->p, t->n);
    }
    free(t->p);
    memset(t, 0, sizeof *t);
}

static void reg(HKEY root, const char *key, const char *value, char *out, DWORD n)
{
    DWORD type = 0, size = n - 1;
    HKEY h;
    out[0] = 0;
    if (RegOpenKeyExA(root, key, 0, KEY_READ | KEY_WOW64_64KEY, &h)) return;
    if (RegQueryValueExA(h, value, NULL, &type, (BYTE *)out, &size) || type != REG_SZ) out[0] = 0;
    else out[size] = 0;
    RegCloseKey(h);
}

static void pc(Text *t, const char *folder)
{
    static const char *cv = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    char a[200], b[100], c[100], key[200];
    MEMORYSTATUSEX m = { sizeof m };
    ULARGE_INTEGER fr = { 0 }, to = { 0 };
    SYSTEM_INFO si;
    DISPLAY_DEVICEA dd = { sizeof dd };
    DEVMODEA dm = { 0 };
    int i;
    reg(HKEY_LOCAL_MACHINE, cv, "ProductName", a, sizeof a);
    reg(HKEY_LOCAL_MACHINE, cv, "DisplayVersion", b, sizeof b);
    reg(HKEY_LOCAL_MACHINE, cv, "CurrentBuildNumber", c, sizeof c);
    if (atoi(c) >= 22000 && !strncmp(a, "Windows 10", 10)) a[9] = '1';
    put(t, "Windows: %s %s (build %s)\n", a, b, c);
    reg(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString", a, sizeof a);
    GetSystemInfo(&si);
    put(t, "Processor: %s, %lu threads\n", a, si.dwNumberOfProcessors);
    GlobalMemoryStatusEx(&m);
    put(t, "Memory: %.1f GB, %lu %% in use; page file %.1f of %.1f GB free\n", m.ullTotalPhys / 1073741824.0, m.dwMemoryLoad,
        m.ullAvailPageFile / 1073741824.0, m.ullTotalPageFile / 1073741824.0);
    for (i = 0; i < 8; i++) {
        sprintf_s(key, sizeof key, "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}\\%04d", i);
        reg(HKEY_LOCAL_MACHINE, key, "DriverDesc", a, sizeof a);
        reg(HKEY_LOCAL_MACHINE, key, "DriverVersion", b, sizeof b);
        reg(HKEY_LOCAL_MACHINE, key, "DriverDate", c, sizeof c);
        if (a[0]) put(t, "Graphics: %s, driver %s of %s\n", a, b, c);
    }
    for (i = 0; EnumDisplayDevicesA(NULL, (DWORD)i, &dd, 0); i++) {
        dm.dmSize = sizeof dm;
        if ((dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && EnumDisplaySettingsA(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
            put(t, "Screen: %lux%lu at %lu Hz%s, on %s\n", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency,
                dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE ? " (main)" : "", dd.DeviceString);
    }
    GetDiskFreeSpaceExA(folder, &fr, &to, NULL);
    put(t, "The game's drive: %.1f of %.1f GB free\n", fr.QuadPart / 1073741824.0, to.QuadPart / 1073741824.0);
}

/* The disc's files as installed: report_open.py compares them with the disc. */
static void files(Text *t, const char *dir, const char *rel, int *n, unsigned long long *bytes)
{
    char p[MAX_PATH], r[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    sprintf_s(p, MAX_PATH, "%s\\*", dir);
    h = FindFirstFileA(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == '.' || *n > 4000) continue;
        if (_snprintf_s(p, MAX_PATH, _TRUNCATE, "%s\\%s", dir, fd.cFileName) < 0) continue;
        _snprintf_s(r, MAX_PATH, _TRUNCATE, "%s%s", rel, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            strcat_s(r, MAX_PATH, "/");
            files(t, p, r, n, bytes);
        } else {
            unsigned long long s = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            put(t, "%llu %s\n", s, r);
            *bytes += s;
            ++*n;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void own_file(Text *t, const char *folder, const char *name)
{
    char p[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA d;
    SYSTEMTIME s;
    sprintf_s(p, MAX_PATH, "%s\\%s", folder, name);
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &d)) {
        put(t, "missing: %s\n", name);
        return;
    }
    FileTimeToSystemTime(&d.ftLastWriteTime, &s);
    put(t, "there: %s, %lu bytes, %04u-%02u-%02u %02u:%02u UTC\n", name, d.nFileSizeLow, s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute);
}

/* `sending`: for the owner's server (raw2_ports.c), which must not get anything made from the game's files: no pictures of the
 * game and no minidumps (they hold pieces of its memory), and shorter logs so that it stays under the server's 15 MB. */
static int make(const char *folder, const char *category, const char *details, char *zip_path, int n, int sending)
{
    const size_t text_max = sending ? 2u << 20 : TEXT_MAX;
    static volatile LONG busy;
    char logs[MAX_PATH], dir[MAX_PATH], path[MAX_PATH], zip[MAX_PATH];
    const char *e = getenv("RAW2_LOG_DIR");
    uint8_t end[22] = { 0 };
    SYSTEMTIME s;
    Zip z = { 0 };
    Text t = { 0 };
    int count = 0, ok, i;
    unsigned long long bytes = 0;
    long at;

    if (zip_path && n) zip_path[0] = 0;
    if (InterlockedExchange(&busy, 1)) return 0;
    if (e && *e) strcpy_s(logs, MAX_PATH, e);
    else sprintf_s(logs, MAX_PATH, "%s\\Logs", folder);
    CreateDirectoryA(logs, NULL);
    sprintf_s(dir, MAX_PATH, "%s\\reports", logs);
    CreateDirectoryA(dir, NULL);
    GetLocalTime(&s);
    sprintf_s(zip, MAX_PATH, sending ? "%s\\sending %04u%02u%02u-%02u%02u%02u.zip" : "%s\\RAW2 report %04u%02u%02u-%02u%02u%02u.zip", dir, s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
    if (fopen_s(&z.f, zip, "wb") || !z.f) {
        InterlockedExchange(&busy, 0);
        return 0;
    }
    z.time = (WORD)(s.wHour << 11 | s.wMinute << 5 | s.wSecond / 2);
    z.date = (WORD)((s.wYear - 1980) << 9 | s.wMonth << 5 | s.wDay);
    find_names();

    put(&t, "WWE RAW 2 - Windows port: report\nformat 1\nmade: %04u-%02u-%02u %02u:%02u:%02u\ncategory: %.60s\n\nwhat the player says:\n%.1900s\n",
        s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond, category ? category : "", details ? details : "");
    add_text(&z, "report.txt", &t);
    pc(&t, folder);
    add_text(&z, "pc.txt", &t);

    /* what the running game left for this report (raw2_report.c) */
    sprintf_s(path, MAX_PATH, "%s\\now", logs);
    if (sending) add_newest(&z, path, "*.txt", "", 8, text_max);
    else add_newest(&z, path, "*.*", "", 8, DUMP_MAX);

    sprintf_s(path, MAX_PATH, "%s\\problems.txt", logs);
    add_file(&z, path, "problems.txt", text_max);
    sprintf_s(path, MAX_PATH, "%s\\install.txt", logs);                 /* (what the launcher did) */
    add_file(&z, path, "install.txt", text_max);
    add_newest(&z, logs, "session_*.txt", "", 3, text_max);
    add_newest(&z, logs, "input_*.rec", "", sending ? 1 : 2, sending ? 1u << 20 : DUMP_MAX);
    sprintf_s(path, MAX_PATH, "%s\\crashes", logs);
    add_newest(&z, path, "crash_*.txt", "crashes/", 3, text_max);
    if (!sending) add_newest(&z, path, "crash_*.png", "crashes/", 1, DUMP_MAX);
    if (!sending) add_newest(&z, path, "crash_*.dmp", "crashes/", 1, DUMP_MAX);
    add_newest(&z, path, "hang_*.txt", "crashes/", 3, text_max);
    e = getenv("RAW2_SETTINGS_INI");
    if (e && *e) strcpy_s(path, MAX_PATH, e);
    else sprintf_s(path, MAX_PATH, "%s\\raw2_settings.ini", folder);
    add_file(&z, path, "settings.ini", text_max);

    own_file(&t, folder, "WWE RAW 2.exe");
    own_file(&t, folder, "WWE RAW 2 Launcher.exe");
    own_file(&t, folder, "SDL3.dll");
    put(&t, "\nthe game's files (size, name):\n");
    e = getenv("RAW2_GAME_DIR");
    if (e && *e) strcpy_s(path, MAX_PATH, e);
    else sprintf_s(path, MAX_PATH, "%s\\GameData", folder);
    files(&t, path, "", &count, &bytes);
    put(&t, "\nin all %d files, %llu bytes\n", count, bytes);
    add_text(&z, "files.txt", &t);

    at = ftell(z.f);
    fwrite(z.central.p, 1, z.central.n, z.f);
    w32(end, 0x06054B50u);
    w16(end + 8, (unsigned)z.count);
    w16(end + 10, (unsigned)z.count);
    w32(end + 12, (uint32_t)z.central.n);
    w32(end + 16, (uint32_t)at);
    fwrite(end, 1, 22, z.f);
    ok = !ferror(z.f) && !z.central.bad;
    if (fclose(z.f)) ok = 0;
    free(z.central.p);
    if (!ok) DeleteFileA(zip);
    else if (zip_path) strcpy_s(zip_path, (rsize_t)n, zip);
    add_newest(NULL, dir, "RAW2 report *.zip", "", REPORTS_KEPT, 0);
    (void)i;
    InterlockedExchange(&busy, 0);
    return ok;
}

int raw2_reportzip_make(const char *folder, const char *category, const char *details, char *zip_path, int n)
{
    return make(folder, category, details, zip_path, n, 0);
}

int raw2_reportzip_make_to_send(const char *folder, const char *category, const char *details, char *zip_path, int n)
{
    return make(folder, category, details, zip_path, n, 1);
}
