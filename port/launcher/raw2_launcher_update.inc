/* Part of raw2_launcher.c: updates, from the port's releases on GitHub (docs/launcher.md, "Updates").
 *
 * CHECK  on a thread of its own when the window has opened (check_updates=0 in raw2_launcher.ini: never) and on
 *        "Check for updates": one GET of the list of releases, nothing about the player or the PC in it. No
 *        connection, no release, a private repository: no update, and not a word unless the player asked.
 * FETCH  only after a click on UPDATE. The address is made here, from the repository fixed below and the version;
 *        size and SHA-256 must be the release's before anything is unpacked, and every name in the zip is looked at.
 * SWAP   all in the game's folder, in raw2_update\: new\ (unpacked), old\ (what was replaced), names.txt (written
 *        before the first change, removed after the last: while it is there, the next start puts the old files back).
 *        A running program can be renamed, so the launcher replaces itself like any other file.
 * Never touched: GameData, XboxData, Logs, sent_reports.txt, *.ini and *.log (update_name_ok): a zip with such a name is refused.
 *
 * RAW2_UPDATE_TEST (the target raw2_launcher_test, never shipped: package.sh looks for it): RAW2_UPDATE_SERVER asks a
 * server on this PC instead, RAW2_UPDATE_FAIL=<n> fails at the n-th file of the swap, RAW2_UPDATE_DIE=<n> ends there. */
#include <bcrypt.h>
#include <ctype.h>
#include <io.h>
#include <winhttp.h>
#include "raw2_unzip.h"

#define UPD_REPO  L"KaikoClanworth1/wwe-raw2-pc"        /* the one place it is written */
#define UPD_API   L"https://api.github.com/repos/" UPD_REPO L"/releases?per_page=20"
#define UPD_FILES L"https://github.com/" UPD_REPO L"/releases/download/"
#define UPD_DIR   L"raw2_update"
#define UPD_BROKEN 11
#define UPD_OFFLINE 12

typedef struct {
    int status;                                 /* 0 no connection, else what the server answered */
    int manual, newer;
    WCHAR version[24], notes[320];
    uint64_t size;
    char digest[65];                            /* GitHub's own SHA-256 of the zip, "" when it gives none */
} update_info;
static update_info s_upd;                       /* the newest release, when newer */
static volatile LONG s_upd_asking;
static int s_upd_auto = 1;

/* ---- versions: three numbers, compared as numbers ---- */
static uint64_t version_key(const WCHAR *s)     /* "0.10.0" or "v0.10.0"; anything else is 0 */
{
    uint64_t k = 0;
    int i, n;
    unsigned v;
    if (*s == L'v') s++;
    for (i = 0; i < 3; i++) {
        for (n = 0, v = 0; *s >= L'0' && *s <= L'9' && n < 6; n++) v = v * 10 + (unsigned)(*s++ - L'0');
        if (!n || v > 65535 || *s != (i < 2 ? L'.' : 0)) return 0;
        s++;
        k = k << 16 | v;
    }
    return k;
}
static uint64_t file_version(const WCHAR *exe)  /* from its version information */
{
    uint64_t k = 0;
    DWORD x, n = GetFileVersionInfoSizeW(exe, &x);
    void *b = n ? malloc(n) : NULL;
    VS_FIXEDFILEINFO *v;
    UINT l;
    if (b && GetFileVersionInfoW(exe, 0, n, b) && VerQueryValueW(b, L"\\", (void **)&v, &l) && l >= sizeof *v)
        k = (uint64_t)v->dwFileVersionMS << 16 | v->dwFileVersionLS >> 16;
    free(b);
    return k;
}
static const WCHAR *key_text(uint64_t k)
{
    static WCHAR t[24];
    swprintf_s(t, 24, L"%u.%u.%u", (unsigned)(k >> 32 & 0xFFFF), (unsigned)(k >> 16 & 0xFFFF), (unsigned)(k & 0xFFFF));
    return t;
}
static uint64_t own_version(void)               /* what RAW2_VERSION says; read from the file, as for the others */
{
    static uint64_t k;
    WCHAR p[MAX_PATH];
    if (!k) { GetModuleFileNameW(NULL, p, MAX_PATH); k = file_version(p); }
    return k;
}
/* The folder an update goes to: the installed game's, or this program's own while nothing is installed. */
static const WCHAR *update_folder(void) { return installed(s_folder) ? s_folder : s_own; }
static uint64_t version_there(void)             /* the older one of the game and the launcher there */
{
    WCHAR p[MAX_PATH];
    uint64_t a = file_version(join(p, update_folder(), GAME_EXE)), b = file_version(join(p, update_folder(), OWN_EXE));
    return !a ? own_version() : b && b < a ? b : a;
}

/* ---- HTTPS ---- */
static int host_ok(const URL_COMPONENTSW *u)    /* GitHub, and where its downloads lie; also after a redirect */
{
    static const WCHAR end[] = L".githubusercontent.com";
    size_t n = wcslen(u->lpszHostName), e = _countof(end) - 1;
#ifdef RAW2_UPDATE_TEST
    if (_wgetenv(L"RAW2_UPDATE_SERVER")) return !wcscmp(u->lpszHostName, L"127.0.0.1");
#endif
    return u->nScheme == INTERNET_SCHEME_HTTPS && u->nPort == 443 &&
           (!_wcsicmp(u->lpszHostName, L"api.github.com") || !_wcsicmp(u->lpszHostName, L"github.com") || (n > e && !_wcsicmp(u->lpszHostName + n - e, end)));
}

typedef struct { HINTERNET ses, con, req; int status; } http;
static void http_close(http *h)
{
    if (h->req) WinHttpCloseHandle(h->req);
    if (h->con) WinHttpCloseHandle(h->con);
    if (h->ses) WinHttpCloseHandle(h->ses);
    h->ses = h->con = h->req = NULL;
}
static int http_open(http *h, const WCHAR *url)         /* 1: the answer is 200 and can be read */
{
    WCHAR at[2048], host[256], path[2048];
    int hop;
    memset(h, 0, sizeof *h);
    wcscpy_s(at, 2048, url);
    h->ses = WinHttpOpen(L"WWE-RAW-2-Launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h->ses) return 0;
    WinHttpSetTimeouts(h->ses, 8000, 8000, 10000, 10000);
    for (hop = 0; hop < 6; hop++) {             /* redirects are followed here, so that each address is looked at */
        URL_COMPONENTSW u;
        DWORD v = 0, n = sizeof v, off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        memset(&u, 0, sizeof u);
        u.dwStructSize = sizeof u;
        u.lpszHostName = host; u.dwHostNameLength = 256;
        u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
        if (!WinHttpCrackUrl(at, 0, 0, &u) || !host_ok(&u)) break;
        if (h->req) WinHttpCloseHandle(h->req);
        if (h->con) WinHttpCloseHandle(h->con);
        h->req = NULL;
        h->con = WinHttpConnect(h->ses, host, u.nPort, 0);
        if (h->con) h->req = WinHttpOpenRequest(h->con, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (!h->req || !WinHttpSetOption(h->req, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off) ||
            !WinHttpSendRequest(h->req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(h->req, NULL) ||
            !WinHttpQueryHeaders(h->req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &v, &n, WINHTTP_NO_HEADER_INDEX)) break;
        h->status = (int)v;
        if (v == 200) return 1;
        n = sizeof at;
        if (v < 301 || v > 308 || !WinHttpQueryHeaders(h->req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, at, &n, WINHTTP_NO_HEADER_INDEX)) break;
    }
    http_close(h);
    return 0;
}
static char *http_text(const WCHAR *url, size_t most, int *status)      /* a small answer, 0-terminated; free() */
{
    http h;
    char *b = NULL;
    size_t n = 0;
    DWORD got = 0;
    if (http_open(&h, url) && (b = (char *)malloc(most + 1)) != NULL) {
        while (n < most && WinHttpReadData(h.req, b + n, (DWORD)(most - n), &got) && got) n += got;
        if (got || n == most) { free(b); b = NULL; h.status = 0; }      /* too long, or broken off */
        else b[n] = 0;
    }
    *status = h.status;
    http_close(&h);
    return b;
}

/* ---- just enough JSON; every function gives NULL for a broken text ---- */
static const char *js_ws(const char *p) { while (p && *p && strchr(" \t\r\n", *p)) p++; return p; }
static const char *js_skip(const char *p, int deep)     /* behind one value */
{
    p = js_ws(p);
    if (!p || !*p || deep > 32) return NULL;
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
        return *p ? p + 1 : NULL;
    }
    if (*p == '{' || *p == '[') {
        char end = *p == '{' ? '}' : ']';
        p = js_ws(p + 1);
        if (*p == end) return p + 1;
        for (;;) {
            if (end == '}') { p = js_ws(js_skip(p, deep + 1)); if (!p || *p != ':') return NULL; p++; }
            p = js_ws(js_skip(p, deep + 1));
            if (!p) return NULL;
            if (*p == end) return p + 1;
            if (*p++ != ',') return NULL;
        }
    }
    while (*p && !strchr(",}] \t\r\n", *p)) p++;
    return p;
}
static const char *js_get(const char *o, const char *key)
{
    size_t n = strlen(key);
    const char *p = js_ws(o), *e;
    if (!p || *p != '{') return NULL;
    for (p = js_ws(p + 1); *p == '"'; p = js_ws(p + 1)) {
        int is = !strncmp(p + 1, key, n) && p[n + 1] == '"';
        e = js_ws(js_skip(p, 0));
        if (!e || *e != ':') return NULL;
        if (is) return js_ws(e + 1);
        p = js_ws(js_skip(e + 1, 0));
        if (!p || *p != ',') return NULL;
    }
    return NULL;
}
static const char *js_at(const char *a, int i)
{
    const char *p = js_ws(a);
    if (!p || *p != '[') return NULL;
    p = js_ws(p + 1);
    if (*p == ']') return NULL;
    while (i--) { p = js_ws(js_skip(p, 0)); if (!p || *p != ',') return NULL; p = js_ws(p + 1); }
    return p;
}
static int js_true(const char *v) { return v && !strncmp(v, "true", 4); }
static void js_str(const char *v, WCHAR *o, int n)      /* unescaped, cut to fit; "" when it is no string */
{
    int i = 0, k, d;
    o[0] = 0;
    if (!v || *v++ != '"') return;
    while (*v && *v != '"' && i < n - 1) {
        unsigned char c = (unsigned char)*v++;
        unsigned w = c;
        if (c == '\\') {
            c = (unsigned char)*v;
            if (!c) break;
            v++;
            w = c == 'n' ? '\n' : c == 'r' || c == 'b' || c == 'f' ? 0 : c == 't' ? ' ' : c;
            if (c == 'u')
                for (w = 0, k = 0; k < 4 && *v; k++, v++) {
                    d = *v >= '0' && *v <= '9' ? *v - '0' : (*v | 32) >= 'a' && (*v | 32) <= 'f' ? (*v | 32) - 'a' + 10 : 0;
                    w = w << 4 | (unsigned)d;
                }
        } else if (c >= 0x80) {
            k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            for (w = c & (0x3Fu >> k); k && (*v & 0xC0) == 0x80; k--) w = w << 6 | ((unsigned)*v++ & 0x3F);
            if (w > 0xFFFF) { if (i < n - 2) o[i++] = (WCHAR)(0xD7C0 + (w >> 10)); w = 0xDC00 | (w & 0x3FF); }
        }
        if (w) o[i++] = (WCHAR)w;
    }
    o[i] = 0;
}
static void plain_notes(const WCHAR *t, WCHAR *o, int n)        /* the release's first lines, without markup, on one */
{
    int i = 0;
    while (*t && i < n - 4) {
        const WCHAR *e = t + wcscspn(t, L"\n");
        int head = *t == L'#', first = 1;
        while (t < e && wcschr(L"#*->+ \t", *t)) t++;
        if (t < e && !head) {
            if (i) { o[i++] = L' '; o[i++] = 0x2022; o[i++] = L' '; }
            for (; t < e && i < n - 4; t++) if (*t >= 32 && *t != L'`' && *t != L'*' && !(first && *t == L' ')) { o[i++] = *t; first = 0; }
        }
        t = *e ? e + 1 : e;
    }
    o[i] = 0;
}

/* ---- the check ---- */
static void zip_name(WCHAR *o, const WCHAR *version) { swprintf_s(o, 100, L"WWE-RAW-2-PC-v%s-Windows-x64.zip", version); }

static void look(update_info *u, int early)     /* the newest release by number that has our zip */
{
    const WCHAR *url = UPD_API;
    char *b;
    const char *rel, *as, *a;
    uint64_t best = 0, k;
    int i, j;
#ifdef RAW2_UPDATE_TEST
    WCHAR t[200];
    if (_wgetenv(L"RAW2_UPDATE_SERVER")) { swprintf_s(t, 200, L"%s/releases", _wgetenv(L"RAW2_UPDATE_SERVER")); url = t; }
#endif
    b = http_text(url, 4u << 20, &u->status);
    if (!b) return;
    for (i = 0; i < 100 && (rel = js_at(b, i)) != NULL; i++) {
        WCHAR tag[40], want[100], name[100];
        static WCHAR body[4000];
        js_str(js_get(rel, "tag_name"), tag, 40);
        k = tag[0] == L'v' ? version_key(tag) : 0;
        if (k <= best || js_true(js_get(rel, "draft")) || (js_true(js_get(rel, "prerelease")) && !early)) continue;
        zip_name(want, tag + 1);
        as = js_get(rel, "assets");
        for (j = 0; j < 50 && (a = js_at(as, j)) != NULL; j++) {
            WCHAR dg[80];
            const char *size = js_get(a, "size");
            js_str(js_get(a, "name"), name, 100);
            if (wcscmp(name, want) || !size) continue;
            best = k;
            wcscpy_s(u->version, 24, tag + 1);
            u->size = _strtoui64(size, NULL, 10);
            js_str(js_get(a, "digest"), dg, 80);
            u->digest[0] = 0;
            if (!wcsncmp(dg, L"sha256:", 7) && wcslen(dg) == 71) WideCharToMultiByte(CP_UTF8, 0, dg + 7, -1, u->digest, 65, NULL, NULL);
            js_str(js_get(rel, "body"), body, 4000);
            plain_notes(body, u->notes, 320);
            break;
        }
    }
    free(b);
    u->newer = best > 0;                        /* (compared with what is installed when it is shown) */
}

static DWORD WINAPI look_thread(LPVOID p)
{
    update_info *u = (update_info *)p;
    int early = u->newer;
    u->newer = 0;
    look(u, early);
    PostMessageW(s_wnd, WM_APP + 1, 0, (LPARAM)u);
    return 0;
}
static int by_other_launcher(void)              /* RecompLauncher keeps the copies it made up to date itself */
{
    WCHAR t[MAX_PATH];
    ini_get(update_folder(), L"owner", t);
    return _wgetenv(L"RECOMPLAUNCHER") != NULL || !_wcsicmp(t, L"RecompLauncher");
}
static void update_look(int manual)
{
    WCHAR t[MAX_PATH];
    update_info *u;
    HANDLE h;
    if (by_other_launcher()) { if (manual) say(0, L"This copy is kept up to date by RecompLauncher."); return; }
    ini_get(update_folder(), L"check_updates", t);
    s_upd_auto = wcscmp(t, L"0") != 0;
    if (!manual && !s_upd_auto) return;
    if (s_upd_asking) { if (manual) { s_upd_asking = 2; say(0, L"Looking for updates..."); } return; }
    if ((u = (update_info *)calloc(1, sizeof *u)) == NULL) return;
    ini_get(update_folder(), L"prereleases", t);
    u->newer = !wcscmp(t, L"1");                /* (only until the thread has read it) */
    s_upd_asking = manual ? 2 : 1;
    if (manual) say(0, L"Looking for updates...");
    h = CreateThread(NULL, 0, look_thread, u, 0, NULL);
    if (h) CloseHandle(h); else { s_upd_asking = 0; free(u); }
}
static void update_looked(update_info *u)       /* the answer, in the window's thread */
{
    int manual = s_upd_asking == 2;
    s_upd_asking = 0;
    u->newer = u->newer && version_key(u->version) > version_there();
    if (u->newer && version_key(s_upd.version) != version_key(u->version))
        note(update_folder(), L"version %s is on GitHub, here is %s", u->version, key_text(version_there()));
    if (!s_working) {
        if (u->status == 200 || u->status == 404) s_upd = *u;
        if (manual) {
            s_msg[0] = 0;
            if (u->newer) {}
            else if (u->status == 200 || u->status == 404) say(0, L"No newer version was found. Yours is %s.", key_text(version_there()));
            else if (u->status == 403 || u->status == 429) say(1, L"GitHub answers no more questions just now. Try again in an hour.");
            else say(1, L"The launcher could not reach GitHub. Check your internet connection and try again.");
        }
    }
    free(u);
}

/* ---- the download ---- */
static int is_hex64(const char *s) { int i; for (i = 0; i < 64; i++) if (!isxdigit((unsigned char)s[i])) return 0; return 1; }

static int fetch(const WCHAR *url, const WCHAR *to, uint64_t size, char sum[65])
{
    static uint8_t b[65536];
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t d[32];
    http h;
    HANDLE f = INVALID_HANDLE_VALUE;
    uint64_t have = 0;
    DWORD got, w;
    int r = 0, i;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) || BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0)) r = UPD_BROKEN;
    else if (!http_open(&h, url)) r = UPD_OFFLINE;
    else {
        f = CreateFileW(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) r = RAW2_DISC_WRITE;
        while (!r) {
            if (s_cancel) { r = RAW2_DISC_CANCELLED; break; }
            if (!WinHttpReadData(h.req, b, sizeof b, &got)) { r = UPD_OFFLINE; break; }
            if (!got) break;
            have += got;
            if (have > size) r = UPD_BROKEN;
            else if (!WriteFile(f, b, got, &w, NULL) || w != got) r = GetLastError() == ERROR_DISK_FULL ? RAW2_DISC_FULL : RAW2_DISC_WRITE;
            else if (BCryptHashData(hash, b, got, 0)) r = UPD_BROKEN;
            on_progress(NULL, have, size, L"");
        }
        if (!r && have < size) r = UPD_OFFLINE;                 /* it broke off */
        if (f != INVALID_HANDLE_VALUE) { if (!r && !FlushFileBuffers(f)) r = RAW2_DISC_WRITE; CloseHandle(f); }
        http_close(&h);
    }
    if (hash) { if (BCryptFinishHash(hash, d, 32, 0)) r = r ? r : UPD_BROKEN; BCryptDestroyHash(hash); }
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!r) for (i = 0; i < 32; i++) sprintf_s(sum + 2 * i, 65 - 2 * i, "%02x", d[i]);
    return r;
}

/* ---- the folder raw2_update and the way back ---- */
static void remove_tree(const WCHAR *dir)       /* (never through a link to somewhere else) */
{
    WCHAR p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    DWORD a = GetFileAttributesW(dir);
    if (a == INVALID_FILE_ATTRIBUTES) return;
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT) && (h = FindFirstFileW(join(p, dir, L"*"), &fd)) != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..") || !*join(p, dir, fd.cFileName)) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p);
            else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}
static HANDLE update_lock(const WCHAR *dir)     /* one launcher at a time works in raw2_update */
{
    WCHAR p[MAX_PATH];
    CreateDirectoryW(join(p, dir, UPD_DIR), NULL);
    return CreateFileW(join(p, dir, UPD_DIR L"\\lock"), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
}
static void above(const WCHAR *path) { WCHAR t[MAX_PATH], *e; wcscpy_s(t, MAX_PATH, path); if ((e = wcsrchr(t, L'\\')) != NULL) { *e = 0; make_folder(t); } }

/* One file back to how it was. The state is read from the folders, so it can be done twice or after a power cut:
 * new\x gone: x is the new one; old\x there: that was x before. */
static int put_back(const WCHAR *dir, const WCHAR *name)
{
    WCHAR at[MAX_PATH], nw[MAX_PATH], old[MAX_PATH];
    join(at, dir, name);
    join(nw, dir, UPD_DIR L"\\new"); join(nw, nw, name);
    join(old, dir, UPD_DIR L"\\old"); join(old, old, name);
    if (!is_file(nw) && is_file(at)) { above(nw); if (!move_patiently(at, nw)) return 0; }
    return !is_file(old) || move_patiently(old, at);
}
static int put_all_back(const WCHAR *dir)       /* after names.txt */
{
    WCHAR p[MAX_PATH], l[200];
    FILE *f = NULL;
    int ok = 1;
    if (_wfopen_s(&f, join(p, dir, UPD_DIR L"\\names.txt"), L"rt, ccs=UTF-16LE") || !f) return 0;
    while (fgetws(l, 200, f)) {
        l[wcscspn(l, L"\r\n")] = 0;
        if (raw2_unzip_safe(l) && !put_back(dir, l)) ok = 0;
    }
    fclose(f);
    if (ok) DeleteFileW(p);
    note(dir, ok ? L"update: the files from before are back" : L"update: not all files from before could be put back (%s)", p);
    return ok;
}
static void update_tidy(const WCHAR *dir)       /* at the start: an update that was cut off, and what a finished one left */
{
    WCHAR p[MAX_PATH], u[MAX_PATH];
    HANDLE l;
    int i, ok = 1;
    if (!dir[0] || !is_dir(join(u, dir, UPD_DIR))) return;
    l = update_lock(dir);
    if (l == INVALID_HANDLE_VALUE) return;                      /* another launcher is at it */
    if (is_file(join(p, u, L"names.txt"))) ok = put_all_back(dir);
    CloseHandle(l);
    for (i = 0; ok && i < 20 && is_dir(u); i++) { remove_tree(u); if (is_dir(u)) Sleep(50); }   /* (the old launcher may still be closing) */
}

/* ---- the update ---- */
static int update_name_ok(const WCHAR *n)       /* a program file: never the player's or the disc's */
{
    static const WCHAR *const no[] = { L"GameData", L"XboxData", L"Logs", L"Reports", L"sent_reports.txt", UPD_DIR, GAME_DLL, GAME_REC, WORK };
    const WCHAR *dot = wcsrchr(n, L'.');
    int i;
    for (i = 0; i < (int)_countof(no); i++) { size_t k = wcslen(no[i]); if (!_wcsnicmp(n, no[i], k) && (!n[k] || n[k] == L'\\')) return 0; }
    return dot && _wcsicmp(dot, L".ini") && _wcsicmp(dot, L".log") && _wcsicmp(dot, L".part") && _wcsicmp(dot, L".new");
}
static int new_one_starts(const WCHAR *exe)     /* "--version" of the new launcher: it runs on this PC, and ends with 0 */
{
    WCHAR cmd[MAX_PATH + 20];
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    swprintf_s(cmd, MAX_PATH + 20, L"\"%s\" --version", exe);
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return 0;
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0 || !GetExitCodeProcess(pi.hProcess, &code)) code = 1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}
static int swap_one(const WCHAR *dir, const WCHAR *name)
{
    WCHAR at[MAX_PATH], nw[MAX_PATH], old[MAX_PATH];
    join(at, dir, name);
    join(nw, dir, UPD_DIR L"\\new"); join(nw, nw, name);
    join(old, dir, UPD_DIR L"\\old"); join(old, old, name);
    if (!*at || !*nw || !*old) return 0;
    above(at); above(old);
    return (!is_file(at) || move_patiently(at, old)) && move_patiently(nw, at);
}

static int update_work(void)                    /* on the worker's thread; the result's sentence in s_result_msg */
{
    static unzip_list list;
    const WCHAR *dir = update_folder();
    update_info u = s_upd;
    WCHAR d[MAX_PATH], p[MAX_PATH], zip[100], url[400], base[200] = UPD_FILES;
    char sum[65] = "", *t;
    uint64_t need = 0;
    FILE *f = NULL;
    HANDLE l;
    int r = 0, i, st, swapped = 0;
    s_result_msg[0] = 0;
    if (game_running(dir)) { wcscpy_s(s_result_msg, 400, L"The game is running. Close it first."); return GAME_RUNNING; }
    if (!can_write(dir)) { wcscpy_s(s_result_msg, 400, L"Windows does not let the launcher write to the game's folder."); return RAW2_DISC_WRITE; }
    update_tidy(dir);
    l = update_lock(dir);
    if (l == INVALID_HANDLE_VALUE || is_file(join(p, dir, UPD_DIR L"\\names.txt"))) {
        if (l != INVALID_HANDLE_VALUE) CloseHandle(l);
        wcscpy_s(s_result_msg, 400, L"Another launcher is working in the game's folder. Close it and try again.");
        return RAW2_DISC_WRITE;
    }
    join(d, dir, UPD_DIR);
    note(dir, L"update: from %s to %s", key_text(version_there()), u.version);
#ifdef RAW2_UPDATE_TEST
    if (_wgetenv(L"RAW2_UPDATE_SERVER")) swprintf_s(base, 200, L"%s/download/", _wgetenv(L"RAW2_UPDATE_SERVER"));
#endif
    zip_name(zip, u.version);

    /* the checksum first: GitHub's own, and the release's file; where both are there they must say the same */
    swprintf_s(p, MAX_PATH, L"Downloading version %s", u.version);
    phase(p);
    swprintf_s(url, 400, L"%sv%s/%s.sha256", base, u.version, zip);
    t = http_text(url, 1000, &st);
    if (t && strlen(t) >= 64 && is_hex64(t)) { memcpy(sum, t, 64); _strlwr_s(sum, 65); }
    free(t);
    if (u.digest[0] && is_hex64(u.digest)) {
        _strlwr_s(u.digest, 65);
        if (!sum[0]) strcpy_s(sum, 65, u.digest);
        else if (strcmp(sum, u.digest)) r = UPD_BROKEN;
    }
    if (!r && !sum[0]) r = st == 200 || st == 404 ? UPD_BROKEN : UPD_OFFLINE;
    if (!r && (!u.size || u.size > 1024ull << 20)) r = UPD_BROKEN;
    need = u.size * 5 + (32 << 20);             /* a first guess; looked at again when the zip is here */
    if (!r && raw2_disc_room(dir) < need) r = RAW2_DISC_FULL;
    if (!r && s_cancel) r = RAW2_DISC_CANCELLED;
    if (!r) {
        char got[65] = "";
        swprintf_s(url, 400, L"%sv%s/%s", base, u.version, zip);
        r = fetch(url, join(p, d, L"download.part"), u.size, got);
        if (!r && strcmp(got, sum)) { r = UPD_BROKEN; note(dir, L"update: the checksum is %hs, it should be %hs", got, sum); }
    }
    if (!r) {
        WCHAR nw[MAX_PATH];
        phase(L"Unpacking the new version");
        r = raw2_unzip(p, NULL, update_name_ok, &list, NULL, &s_cancel);
        need = list.bytes * 2 + (32 << 20);     /* (an icon is written into a copy) */
        if (!r && raw2_disc_room(dir) < need) r = RAW2_DISC_FULL;
        else {
            if (!r) { make_folder(join(nw, d, L"new")); r = raw2_unzip(p, nw, update_name_ok, &list, on_progress, &s_cancel); }
            if (r) note(dir, L"update: unpacking: %d %s", r, list.bad);
            r = r == UNZIP_STOPPED ? RAW2_DISC_CANCELLED : r == UNZIP_WRITE ? RAW2_DISC_WRITE : r ? UPD_BROKEN : 0;
        }
        if (!r) {                               /* it is what it says, it runs here, and it looks like the player's */
            WCHAR g[MAX_PATH], o2[MAX_PATH];
            uint64_t k = version_key(u.version);
            phase(L"Getting the new version ready");
            join(g, nw, GAME_EXE); join(o2, nw, OWN_EXE);
            if (file_version(g) != k || file_version(o2) != k) { r = UPD_BROKEN; note(dir, L"update: the programs in it are not version %s", u.version); }
            else if (!new_one_starts(o2)) { r = NO_PROGRAM; note(dir, L"update: the new launcher does not start (error %lu)", GetLastError()); }
            else {
                logo_from_folder(dir);
                if (s_icons.data[0]) { put_program(g, g); put_program(o2, o2); }
            }
        }
    }
    if (!r && s_cancel) r = RAW2_DISC_CANCELLED;
    if (!r && game_running(dir)) r = GAME_RUNNING;
    if (!r) {                                   /* from here on it is quick and cannot be stopped, only undone */
        phase(L"Putting the new version in place");
        if (_wfopen_s(&f, join(p, d, L"names.txt"), L"wt, ccs=UTF-16LE") || !f) r = RAW2_DISC_WRITE;
        else {
            for (i = 0; i < list.n; i++) fwprintf(f, L"%s\n", list.name[i]);
            if (fflush(f) || ferror(f) || !FlushFileBuffers((HANDLE)_get_osfhandle(_fileno(f)))) r = RAW2_DISC_WRITE;
            fclose(f);
        }
        for (st = 0; !r && st < 2; st++)        /* the launcher last: it is what can put things right */
            for (i = 0; !r && i < list.n; i++) {
                if ((_wcsicmp(list.name[i], OWN_EXE) == 0) != st) continue;
                swapped++;
#ifdef RAW2_UPDATE_TEST
                if (_wgetenv(L"RAW2_UPDATE_DIE") && _wtoi(_wgetenv(L"RAW2_UPDATE_DIE")) == swapped) ExitProcess(99);
                if (_wgetenv(L"RAW2_UPDATE_FAIL") && _wtoi(_wgetenv(L"RAW2_UPDATE_FAIL")) == swapped) { SetLastError(ERROR_ACCESS_DENIED); r = RAW2_DISC_WRITE; }
                if (r) break;
#endif
                if (!swap_one(dir, list.name[i])) { r = RAW2_DISC_WRITE; note(dir, L"update: %s could not be replaced (error %lu)", list.name[i], GetLastError()); }
            }
        if (!r && !DeleteFileW(p)) r = RAW2_DISC_WRITE;         /* done: from now on the new files are the right ones */
        if (r && is_file(p) && !put_all_back(dir)) {
            CloseHandle(l);
            wcscpy_s(s_result_msg, 400, L"The update failed, and not every old file could be put back. Close other programs and start the launcher again: it tries once more.");
            return r;
        }
    }
    CloseHandle(l);
    if (!r) {
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, dir, NULL);
        note(dir, L"update: %d files, now version %s", list.n, u.version);
        return 0;
    }
    update_tidy(dir);
    switch (r) {
    case RAW2_DISC_CANCELLED: wcscpy_s(s_result_msg, 400, L"The update was stopped. Nothing was changed."); break;
    case GAME_RUNNING: wcscpy_s(s_result_msg, 400, L"The game is running. Close it, then update."); break;
    case RAW2_DISC_FULL: swprintf_s(s_result_msg, 400, L"There is not enough room for the update: %.0f MB must be free on the game's drive. Nothing was changed.", ceil(need / 1e6)); break;
    case UPD_OFFLINE: wcscpy_s(s_result_msg, 400, L"The download broke off. Check your internet connection and try again. Nothing was changed."); break;
    case UPD_BROKEN: wcscpy_s(s_result_msg, 400, L"The download is not what the release says it should be, so it was thrown away. Nothing was changed."); break;
    case NO_PROGRAM: wcscpy_s(s_result_msg, 400, L"The new version does not start on this PC. Perhaps your virus scanner holds it. The old one stays."); break;
    default: wcscpy_s(s_result_msg, 400, L"The new files could not be put in place. Close other programs and try again. The old version is still there.");
    }
    note(dir, L"update: result %d. %s", r, s_result_msg);
    return r;
}

static int start_launcher(const WCHAR *dir, const WCHAR *args)  /* the one in the game's folder takes over from this one */
{
    WCHAR exe[MAX_PATH], cmd[MAX_PATH + 60];
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    swprintf_s(cmd, MAX_PATH + 60, L"\"%s\" %s", join(exe, dir, OWN_EXE), args);
    if (s_hidden) { _wputenv(L"RAW2_NO_WINDOW=1"); out(L"starting: %s\n", cmd); }       /* (it tidies up and ends) */
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) return 0;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}
static void after_update(const WCHAR *pid)      /* --updated <process>: the old launcher ends, its files go */
{
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(pid));
    if (h) { WaitForSingleObject(h, 10000); CloseHandle(h); }
    wcscpy_s(s_upd_made, 24, key_text(own_version()));
}
static int hand_over(void)                      /* a download's launcher that is older than the updated one of the game */
{
    WCHAR g[MAX_PATH], p[MAX_PATH];
    ini_get(s_own, L"game", g);
    if (!g[0] || same_folder(g, s_own)) return 0;
    update_tidy(g);
    return installed(g) && file_version(join(p, g, OWN_EXE)) > own_version() && start_launcher(g, L"");
}
