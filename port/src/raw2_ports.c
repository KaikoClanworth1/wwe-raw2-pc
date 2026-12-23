/* Reports and suggestions to Kaiko's Ports: see raw2_ports.h and docs/ports.md. */
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "raw2_ports.h"
#include "raw2_reportzip.h"

#define BASE "https://sho-ti.me/svr"
#define PORT "wwe-raw2"                         /* not a secret: it only allows sending, and asking with a receipt */
#define ZIP_MAX (15u << 20)
#define IMAGE_MAX (5u << 20)
#define ANSWER_MAX (2u << 20)
#ifndef RAW2_VERSION
#error "RAW2_VERSION: the report must say which version it is from (CMakeLists.txt)"
#endif

/* ── text that grows ───────────────────────────────────────────────────── */

typedef struct { char *p; size_t n, cap; int bad; } Buf;

static void add(Buf *b, const void *d, size_t n)
{
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = (b->n + n + 1) * 2;
        char *q = (char *)realloc(b->p, cap);
        if (!q) { b->bad = 1; return; }
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void adds(Buf *b, const char *s) { add(b, s, strlen(s)); }
static void drop(Buf *b) { free(b->p); memset(b, 0, sizeof *b); }

/* "key": "text", cut at `cap` characters without splitting one; nothing when the text is empty */
static void field(Buf *b, const char *key, const char *s, int cap)
{
    const unsigned char *p = (const unsigned char *)s;
    char e[8];
    if (!s || !*s) return;
    adds(b, b->n > 1 && b->p[b->n - 1] != '{' ? ", \"" : "\"");
    adds(b, key);
    adds(b, "\": \"");
    for (; *p; p++) {
        if ((*p & 0xC0) != 0x80 && cap-- <= 0) break;
        if (*p == '"' || *p == '\\') { add(b, "\\", 1); add(b, p, 1); }
        else if (*p == '\n') adds(b, "\\n");
        else if (*p == '\r') continue;
        else if (*p < 32) { sprintf_s(e, sizeof e, "\\u%04x", *p); adds(b, e); }
        else add(b, p, 1);
    }
    adds(b, "\"");
}

/* ── reading JSON: only what the answers need ──────────────────────────── */

static const char *ws(const char *p) { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; return p; }

static const char *string_(const char *p, char *out, int n)     /* at the first quote -> after the last, NULL: broken */
{
    int k = 0;
    for (p++; *p && *p != '"'; ) {
        unsigned c = (unsigned char)*p++;
        char u[4];
        int len = 1, i;
        if (c == '\\') {
            c = (unsigned char)*p;
            if (!c) return NULL;
            p++;
            if (c == 'n') c = '\n';
            else if (c == 't') c = ' ';
            else if (c == 'r' || c == 'b' || c == 'f') c = ' ';
            else if (c == 'u') {
                unsigned v = 0, pass;
                for (pass = 0; pass < 2; pass++) {
                    unsigned w = 0;
                    for (i = 0; i < 4; i++) {
                        int d = p[i] >= '0' && p[i] <= '9' ? p[i] - '0' : (p[i] | 32) >= 'a' && (p[i] | 32) <= 'f' ? (p[i] | 32) - 'a' + 10 : -1;
                        if (d < 0) return NULL;
                        w = w << 4 | (unsigned)d;
                    }
                    p += 4;
                    if (pass) { v = w >= 0xDC00 && w < 0xE000 ? 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00) : '?'; break; }
                    v = w;
                    if (v < 0xD800 || v >= 0xE000) break;
                    if (v >= 0xDC00 || p[0] != '\\' || p[1] != 'u') { v = '?'; break; }
                    p += 2;
                }
                if (v == 0) v = '?';
                if (v < 0x80) u[0] = (char)v;
                else if (v < 0x800) { u[0] = (char)(0xC0 | v >> 6); u[1] = (char)(0x80 | (v & 63)); len = 2; }
                else if (v < 0x10000) { u[0] = (char)(0xE0 | v >> 12); u[1] = (char)(0x80 | (v >> 6 & 63)); u[2] = (char)(0x80 | (v & 63)); len = 3; }
                else { u[0] = (char)(0xF0 | v >> 18); u[1] = (char)(0x80 | (v >> 12 & 63)); u[2] = (char)(0x80 | (v >> 6 & 63)); u[3] = (char)(0x80 | (v & 63)); len = 4; }
                if (out && k + len < n) { memcpy(out + k, u, (size_t)len); k += len; }
                continue;
            }
        } else if (c >= 0xC0) {                                 /* whole characters only */
            len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
            for (i = 1; i < len; i++) if ((p[i - 1] & 0xC0) != 0x80) return NULL;
            if (out && k + len < n) { memcpy(out + k, p - 1, (size_t)len); k += len; }
            p += len - 1;
            continue;
        }
        if (out && k + 1 < n) out[k++] = (char)c;
    }
    if (out && n) out[k] = 0;
    return *p == '"' ? p + 1 : NULL;
}

static const char *skip(const char *p, int deep)                /* over one value */
{
    p = ws(p);
    if (*p == '"') return string_(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        char end = *p == '{' ? '}' : ']';
        if (deep > 20) return NULL;
        p = ws(p + 1);
        while (*p != end) {
            if (end == '}') {
                if (*p != '"' || !(p = string_(p, NULL, 0))) return NULL;
                p = ws(p);
                if (*p++ != ':') return NULL;
            }
            if (!(p = skip(p, deep + 1))) return NULL;
            p = ws(p);
            if (*p == ',') p = ws(p + 1);
            else if (*p != end) return NULL;
        }
        return p + 1;
    }
    if (!*p || strchr(",:]}", *p)) return NULL;
    while (*p && !strchr(",]} \t\r\n", *p)) p++;
    return p;
}

static const char *member(const char *obj, const char *key)     /* the value of a key of this object, NULL: none */
{
    const char *p = ws(obj ? obj : "");
    char k[40];
    if (*p != '{') return NULL;
    p = ws(p + 1);
    while (*p == '"') {
        if (!(p = string_(p, k, sizeof k))) return NULL;
        p = ws(p);
        if (*p != ':') return NULL;
        p = ws(p + 1);
        if (!strcmp(k, key)) return p;
        if (!(p = skip(p, 0))) return NULL;
        p = ws(p);
        if (*p != ',') return NULL;
        p = ws(p + 1);
    }
    return NULL;
}
static void text(const char *obj, const char *key, char *out, int n)
{
    const char *p = member(obj, key);
    out[0] = 0;
    if (p && *p == '"' && !string_(p, out, n)) out[0] = 0;
}
static int number(const char *obj, const char *key) { const char *p = member(obj, key); return p ? atoi(p) : 0; }

/* ── the network ───────────────────────────────────────────────────────── */

/* A test may send to a server on this PC and nowhere else. A hidden run without one sends nothing at all. */
static const char *base(void)
{
    const char *t = getenv("RAW2_PORTS_BASE"), *h = getenv("RAW2_NO_WINDOW");
    if (t && *t) return strncmp(t, "http://127.0.0.1:", 17) ? NULL : t;
    return h && *h && *h != '0' ? NULL : BASE;
}

static int refuse(raw2_ports_answer *a, const char *code, const char *why)
{
    a->ok = 0;
    strncpy_s(a->code, sizeof a->code, code, _TRUNCATE);
    strncpy_s(a->error, sizeof a->error, why, _TRUNCATE);
    return 0;
}

/* POST; the answer's text in *out (the caller frees it). Fills status, ok, code and error. */
static int post(const char *route, const wchar_t *type, const Buf *body, Buf *out, raw2_ports_answer *a)
{
    char url[300];
    wchar_t wide[300], host[200], path[200];
    const char *b = base();
    URL_COMPONENTS u = { sizeof u };
    HINTERNET s = NULL, c = NULL, r = NULL;
    DWORD status = 0, n = sizeof status, never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    int whole = 0;

    if (!b) return refuse(a, "test", "This is a test run: nothing was sent.");
    if (body->bad) return refuse(a, "memory", "There is not enough memory to send this.");
    sprintf_s(url, sizeof url, "%s%s?port=%s", b, route, PORT);
    MultiByteToWideChar(CP_UTF8, 0, url, -1, wide, 300);
    u.lpszHostName = host; u.dwHostNameLength = 200;
    u.lpszUrlPath = path; u.dwUrlPathLength = 200;
    if (WinHttpCrackUrl(wide, 0, 0, &u)
        && (s = WinHttpOpen(L"WWE-RAW-2-PC/" RAW2_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0)) != NULL
        && (c = WinHttpConnect(s, host, u.nPort, 0)) != NULL)
        r = WinHttpOpenRequest(c, L"POST", path, NULL, NULL, NULL, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (r) {
        WinHttpSetTimeouts(r, 10000, 15000, 120000, 120000);
        WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
        if (WinHttpSendRequest(r, type, (DWORD)-1, body->p, (DWORD)body->n, (DWORD)body->n, 0) && WinHttpReceiveResponse(r, NULL)) {
            char part[8192];
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &n, NULL);
            for (;;) {
                if (!WinHttpReadData(r, part, sizeof part, &n)) break;
                if (!n) { whole = 1; break; }
                add(out, part, n);
                if (out->n > ANSWER_MAX) break;
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);

    a->status = (int)status;
    if (!status) return refuse(a, "offline", "The server could not be reached. Check the internet connection and try again.");
    if (status == 200 && whole && out->p && !out->bad) {
        const char *ok = member(out->p, "ok");
        if (ok && !strncmp(ok, "true", 4)) return a->ok = 1;
    }
    if (out->p) {
        text(out->p, "code", a->code, sizeof a->code);
        text(out->p, "error", a->error, sizeof a->error);
    }
    if (!a->error[0])                           /* not from the server itself: a proxy's page, or cut short */
        return refuse(a, "answer", status == 413 ? "This is too large to send. Leave out a picture and try again."
                                  : status == 200 ? "The server's answer was not understood. It may have arrived: look at your reports before you send it again."
                                                  : "The server cannot take this now. Please try again in a few minutes.");
    return 0;
}

static void part(Buf *b, const char *edge, const char *name, const void *d, size_t n, const char *file)
{
    char h[300];
    sprintf_s(h, sizeof h, "--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\nContent-Type: application/octet-stream\r\n\r\n",
              edge, name, file);
    adds(b, h);
    add(b, d, n);
    adds(b, "\r\n");
}

static void new_edge(char *edge, int n, wchar_t *type, int tn)
{
    unsigned long long r[2] = { 0 };
    BCryptGenRandom(NULL, (PUCHAR)r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    sprintf_s(edge, (size_t)n, "----raw2%016llx%016llx", r[0], r[1]);
    swprintf_s(type, (size_t)tn, L"Content-Type: multipart/form-data; boundary=%hs", edge);
}

static int load(const char *path, size_t max, Buf *b)           /* 1 done, 0 not there, -1 too large */
{
    FILE *f;
    char d[65536];
    size_t n;
    if (fopen_s(&f, path, "rb") || !f) return 0;
    while ((n = fread(d, 1, sizeof d, f)) > 0) {
        add(b, d, n);
        if (b->n > max) { fclose(f); return -1; }
    }
    fclose(f);
    return b->n > 0 && !b->bad;
}

static int pictures(Buf *body, const char *edge, const char *const *image, int n, raw2_ports_answer *a)
{
    int i;
    for (i = 0; i < n; i++) {
        char name[16];
        Buf d = { 0 };
        const unsigned char *p;
        int r = load(image[i], IMAGE_MAX, &d);
        p = (const unsigned char *)d.p;
        if (r < 0) refuse(a, "too_large", "A picture is larger than 5 MB. Choose a smaller one.");
        else if (!r) refuse(a, "picture", "A picture could not be read.");
        else if (d.n < 12 || (memcmp(p, "\x89PNG", 4) && memcmp(p, "\xFF\xD8\xFF", 3) && (memcmp(p, "RIFF", 4) || memcmp(p + 8, "WEBP", 4)))) {
            refuse(a, "bad_picture", "Pictures must be PNG, JPEG or WebP files.");
            r = 0;
        }
        if (r == 1) {
            sprintf_s(name, sizeof name, "image%d", i);
            part(body, edge, name, d.p, d.n, name);             /* (the file's own name stays here: it may say who the player is) */
        }
        drop(&d);
        if (r != 1) return 0;
    }
    return 1;
}

/* ── the receipts: <folder>\sent_reports.txt, a line each: id, secret, R or S, what it was about ── */

static void receipts_path(char *p, const char *folder) { sprintf_s(p, MAX_PATH, "%s\\sent_reports.txt", folder); }

static int keep(const char *folder, const char *id, const char *secret, int suggestion, const char *problem)
{
    char p[MAX_PATH], t[208], *q;
    FILE *f;
    int ok;
    strncpy_s(t, sizeof t, problem, _TRUNCATE);
    for (q = t; *q; q++) if ((unsigned char)*q < 32) *q = ' ';
    receipts_path(p, folder);
    if (fopen_s(&f, p, "ab") || !f) return 0;
    ok = fprintf(f, "%s\t%s\t%c\t%s\n", id, secret, suggestion ? 'S' : 'R', t) > 0;
    return !fclose(f) && ok;
}

static int read_line(char *s, raw2_ports_receipt *r)
{
    char *a = strchr(s, '\t'), *b = a ? strchr(a + 1, '\t') : NULL, *c = b ? strchr(b + 1, '\t') : NULL;
    memset(r, 0, sizeof *r);
    if (!c) return 0;
    *a = *b = *c = 0;
    c[1 + strcspn(c + 1, "\r\n")] = 0;
    if (!*s || a - s >= (int)sizeof r->id || b - a - 1 >= (int)sizeof r->secret) return 0;
    strcpy_s(r->id, sizeof r->id, s);
    strcpy_s(r->secret, sizeof r->secret, a + 1);
    r->suggestion = b[1] == 'S';
    strncpy_s(r->problem, sizeof r->problem, c + 1, _TRUNCATE);
    return 1;
}

int raw2_ports_list(const char *folder, raw2_ports_receipt *list, int max)
{
    char p[MAX_PATH], s[800];
    FILE *f;
    int n = 0, i;
    receipts_path(p, folder);
    if (max <= 0 || fopen_s(&f, p, "rb") || !f) return 0;
    while (fgets(s, sizeof s, f)) {
        if (n == max) { memmove(list, list + 1, sizeof *list * (size_t)(max - 1)); n--; }
        n += read_line(s, &list[n]);
    }
    fclose(f);
    for (i = 0; i < n / 2; i++) { raw2_ports_receipt t = list[i]; list[i] = list[n - 1 - i]; list[n - 1 - i] = t; }
    return n;
}

int raw2_ports_forget(const char *folder, const char *id)
{
    char p[MAX_PATH], q[MAX_PATH], s[800];
    size_t k = strlen(id);
    FILE *f, *g;
    int hit = 0, ok;
    receipts_path(p, folder);
    sprintf_s(q, MAX_PATH, "%s.new", p);
    if (fopen_s(&f, p, "rb") || !f) return 0;
    if (fopen_s(&g, q, "wb") || !g) { fclose(f); return 0; }
    while (fgets(s, sizeof s, f)) {
        if (!strncmp(s, id, k) && s[k] == '\t') hit = 1;
        else fputs(s, g);
    }
    ok = !ferror(g) && !ferror(f);
    fclose(f);
    if (fclose(g)) ok = 0;
    if (!ok || !hit || !MoveFileExA(q, p, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(q); return 0; }
    return 1;
}

/* ── what it is about, in one line of ours: the server counts equal ones together ── */

static void signature(const raw2_ports_report *r, char *out, int n)
{
    char p[MAX_PATH], dir[MAX_PATH], s[1200], newest[MAX_PATH] = "";
    const char *e = getenv("RAW2_LOG_DIR");
    WIN32_FIND_DATAA fd;
    HANDLE h;
    FILE *f;
    out[0] = 0;
    if (e && *e) strcpy_s(dir, MAX_PATH, e); else sprintf_s(dir, MAX_PATH, "%s\\Logs", r->folder);
    if (strstr(r->problem, "rash") || strstr(r->problem, "stop") || strstr(r->problem, "clos")) {
        sprintf_s(p, MAX_PATH, "%s\\crashes\\crash_*.txt", dir);
        if ((h = FindFirstFileA(p, &fd)) != INVALID_HANDLE_VALUE) {
            do if (strcmp(fd.cFileName, newest) > 0) strcpy_s(newest, MAX_PATH, fd.cFileName); while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        sprintf_s(p, MAX_PATH, "%s\\crashes\\%s", dir, newest);
        if (newest[0] && !fopen_s(&f, p, "rb") && f) {
            while (!out[0] && fgets(s, sizeof s, f)) if (strstr(s, "[CRASH]")) strncpy_s(out, (size_t)n, s, _TRUNCATE);
            fclose(f);
        }
    }
    if (!out[0]) {                              /* else the last problem that is not just a slow frame */
        sprintf_s(p, MAX_PATH, "%s\\problems.txt", dir);
        if (!fopen_s(&f, p, "rb") && f) {
            while (fgets(s, sizeof s, f)) {
                char *q = strstr(s, "PROBLEM:");
                if (!strncmp(s, "====", 4)) out[0] = 0;                         /* only the newest run */
                else if (q && !strstr(s, "[hitch]") && !strstr(s, "[again]")) {
                    char *bar = strstr(q, "  | ");
                    if (bar) *bar = 0;
                    strncpy_s(out, (size_t)n, q + 9, _TRUNCATE);
                }
            }
            fclose(f);
        }
    }
    out[strcspn(out, "\r\n")] = 0;
}

static void system_version(char *out, int n)
{
    typedef LONG (WINAPI *get_t)(OSVERSIONINFOW *);
    OSVERSIONINFOW v = { sizeof v };
    get_t get = (get_t)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (get) get(&v);
    sprintf_s(out, (size_t)n, "%lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
}

/* ── the calls ─────────────────────────────────────────────────────────── */

static int blank(const char *s) { return !s || !s[strspn(s, " \t\r\n")]; }

int raw2_ports_send(const raw2_ports_report *r, raw2_ports_answer *a)
{
    static volatile LONG busy;
    char edge[60], os[40], sig[300], secret[128];
    wchar_t type[140];
    Buf js = { 0 }, body = { 0 }, out = { 0 };
    int ok = 0;

    memset(a, 0, sizeof *a);
    if (blank(r->problem)) return refuse(a, "bad_report", r->suggestion ? "Give your idea a title first." : "Choose what the problem is about first.");
    if (r->images > RAW2_PORTS_IMAGES) return refuse(a, "bad_picture", "Five pictures at most.");
    if (!base()) return refuse(a, "test", "This is a test run: nothing was sent.");
    if (InterlockedExchange(&busy, 1)) return refuse(a, "busy", "A report is being sent already.");

    system_version(os, sizeof os);
    adds(&js, "{");
    field(&js, "kind", r->suggestion ? "suggestion" : "report", 12);
    field(&js, "app", r->app ? r->app : "launcher", 24);
    field(&js, "version", RAW2_VERSION, 200);
    field(&js, "platform", "windows", 200);
    field(&js, "os", os, 200);
    field(&js, "problem", r->problem, 200);
    if (!r->suggestion) field(&js, "happens", r->happens, 200);
    if (!blank(r->what)) field(&js, "what", r->what, 4000);
    if (!r->suggestion && !blank(r->before)) field(&js, "before", r->before, 4000);
    if (!blank(r->contact)) field(&js, "contact", r->contact, 200);
    if (!r->suggestion && r->logs) { signature(r, sig, sizeof sig); field(&js, "signature", sig, 300); }
    adds(&js, "}");

    new_edge(edge, sizeof edge, type, 140);
    part(&body, edge, "report", js.p, js.n, "report.json");
    if (!r->suggestion && r->logs) {
        char zip[MAX_PATH] = "";
        Buf z = { 0 };
        int got = raw2_reportzip_make_to_send(r->folder, r->problem, r->what, zip, sizeof zip) ? load(zip, ZIP_MAX, &z) : 0;
        if (zip[0]) DeleteFileA(zip);
        if (got == 1) part(&body, edge, "zip", z.p, z.n, "logs.zip");
        drop(&z);
        if (got != 1) {
            refuse(a, "logs", got < 0 ? "The logs are too large to send. Send the report without them."
                                      : "The logs could not be read. Send the report without them.");
            goto done;
        }
    }
    if (!pictures(&body, edge, r->image, r->images, a)) goto done;
    adds(&body, "--"); adds(&body, edge); adds(&body, "--\r\n");

    ok = post("/api/reports", type, &body, &out, a);
    if (ok) {
        text(out.p, "id", a->id, sizeof a->id);
        text(out.p, "secret", secret, sizeof secret);
        a->seen_before = number(out.p, "seen_before");
        a->receipt_lost = !a->id[0] || !secret[0] || strpbrk(a->id, "\t\r\n") || strpbrk(secret, "\t\r\n")
                          || !keep(r->folder, a->id, secret, r->suggestion, r->problem);
        SecureZeroMemory(secret, sizeof secret);
    }
done:
    drop(&js); drop(&body); drop(&out);
    InterlockedExchange(&busy, 0);
    return ok;
}

int raw2_ports_refresh(raw2_ports_receipt *list, int n, raw2_ports_answer *a)
{
    Buf b = { 0 }, out = { 0 };
    const char *p;
    int i, ok;
    memset(a, 0, sizeof *a);
    if (n > 100) n = 100;
    if (n <= 0) return a->ok = 1;
    adds(&b, "{\"reports\": [");
    for (i = 0; i < n; i++) {
        adds(&b, i ? ", {" : "{");
        field(&b, "id", list[i].id, 60);
        field(&b, "secret", list[i].secret, 200);
        adds(&b, "}");
    }
    adds(&b, "]}");
    ok = post("/api/reports/status", L"Content-Type: application/json", &b, &out, a);
    if (ok && (p = member(out.p, "reports")) != NULL && *p == '[') {
        for (p = ws(p + 1); p && *p == '{'; ) {
            char id[40];
            text(p, "id", id, sizeof id);
            for (i = 0; i < n; i++)
                if (!strcmp(id, list[i].id)) {
                    text(p, "state", list[i].state, sizeof list[i].state);
                    text(p, "question", list[i].question, sizeof list[i].question);
                    text(p, "note", list[i].note, sizeof list[i].note);
                    text(p, "version", list[i].version, sizeof list[i].version);
                    text(p, "received", list[i].received, sizeof list[i].received);
                    text(p, "date", list[i].date, sizeof list[i].date);
                    list[i].replies = number(p, "replies");
                }
            if (!(p = skip(p, 0))) break;
            p = ws(p);
            p = *p == ',' ? ws(p + 1) : NULL;
        }
    }
    drop(&b); drop(&out);
    return ok;
}

int raw2_ports_reply(const raw2_ports_receipt *r, const char *words, const char *const *image, int images, raw2_ports_answer *a)
{
    char edge[60];
    wchar_t type[140];
    Buf js = { 0 }, body = { 0 }, out = { 0 };
    int ok = 0;
    memset(a, 0, sizeof *a);
    if (blank(words)) return refuse(a, "bad_report", "Write your answer first.");
    if (images > RAW2_PORTS_REPLY_IMAGES) return refuse(a, "bad_picture", "Three pictures at most.");
    adds(&js, "{");
    field(&js, "id", r->id, 60);
    field(&js, "secret", r->secret, 200);
    field(&js, "text", words, 2000);
    adds(&js, "}");
    new_edge(edge, sizeof edge, type, 140);
    part(&body, edge, "report", js.p, js.n, "report.json");
    if (pictures(&body, edge, image, images, a)) {
        adds(&body, "--"); adds(&body, edge); adds(&body, "--\r\n");
        ok = post("/api/reports/reply", type, &body, &out, a);
    }
    drop(&js); drop(&body); drop(&out);
    return ok;
}

const char *raw2_ports_state_text(const raw2_ports_receipt *r, char *out, int n)
{
    const char *s = r->state, *gap = r->note[0] ? ": " : ".";
    size_t z = (size_t)n;
#define SAY(...) _snprintf_s(out, z, _TRUNCATE, __VA_ARGS__)
    if (!*s) SAY("Sent.");
    else if (!strcmp(s, "looking")) SAY("We're looking at it.");
    else if (!strcmp(s, "needs_info")) SAY("We need more information: %s", r->question);
    else if (!strcmp(s, "replied")) SAY("Your answer was sent.");
    else if (!strcmp(s, "fixed"))
        SAY("%s%s%s%s%s", r->suggestion ? "Done" : "Fixed", r->version[0] ? " in " : "", r->version, gap, r->note);
    else if (!strcmp(s, "planned")) SAY("Planned%s%s%s%s", r->version[0] ? " for " : "", r->version, gap, r->note);
    else if (!strcmp(s, "not_planned")) SAY("Not planned%s%s", gap, r->note);
    else if (!strcmp(s, "done") || !strcmp(s, "duplicate")) SAY("Closed.");
    else if (!strcmp(s, "unknown")) SAY("This report was deleted.");
    else SAY("We have it.");
#undef SAY
    return out;
}
