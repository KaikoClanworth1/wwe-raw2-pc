/**
 * The PC pages in the game's menus (docs/menu.md): GRAPHICS, OVERLAY, CONTROLS, the buttons of each player and
 * REPORT A PROBLEM under OPTIONS, and EXIT on the main menu.
 *
 * The pages are screens of the game's own class FIX_OptGame (its GAME OPTIONS), which our rows in its tables ask
 * for (raw2_menu_tables.c). The class draws the lines, the values beside them, its pop-up list and its slider, and
 * plays the sounds; what is here only answers, for our pages, the four things the class knows about its own lines:
 * what value each shows, what A opens, what was chosen, and what a dialog's answer means.
 *
 * FIX_OptGame, as far as it is used (offsets in the page object):
 *   +5C0 the line selected  +5C8/+5CC the lines (F8 bytes each)  +123C the value plates (150 each)  +1240 their number
 *   +1244 the line A was pressed on  +1248 0 list, 1 opening, 2 a pop-up is open, 3 closing
 *   +1368 the pop-up list  +1C2C the slider (+12D8 least, +12DC most, +12E4 value)
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "raw2.h"
#include "raw2_log.h"
#include "raw2_options.h"
#include "raw2_menu_priv.h"

#define PADS        0x3A7DC8u           /* what each port pressed this frame, 324 apart: 20 A, 40 B */
#define DLG_ID      0x3A40C8u           /* the open dialog's id */
#define MENU        0x3A2F70u           /* the front end: +8 the page shown, +3C the pages */
#define DLG_STATE   0x3A4164u           /* 1 opening, 2 open, 3 closing */

void sub_00141F30(void);                /* text object: these words */
void sub_000DC5D0(void);                /* list: empty */
void sub_000DCE40(void);                /* list: add (words, red, green, blue) */
void sub_0011DCD0(void);                /* list: select (&index) */
void sub_0011DAB0(void);                /* list: 1 when A or B was pressed */
void sub_00119420(void);                /* pop-up: open */
void sub_00119470(void);                /* pop-up: close */
void sub_00119ED0(void);                /* slider: after a change of its range */
void sub_00119AC0(void);                /* slider: 1 when A or B was pressed */
void sub_000E5910(void);                /* slider: value (&value) */
void sub_000E5940(void);                /* slider: the words under its title */
void sub_00144010(void);                /* text: set (words, &flag) */
void sub_000D1590(void);                /* any page: A or B on a line, as its row in the table says */
void sub_001483E0(void);                /* dialog: the button of `mask` that was pressed, with its sound */

/* ── which page ──────────────────────────────────────────────────────────── */

enum { P_NONE, P_GFX, P_OVL, P_CTL, P_MAP1, P_MAP2, P_MAP3, P_MAP4, P_REP };

static int lines_of(uint32_t page) { return MEM32(page + 0x5C8) ? (int)((MEM32(page + 0x5CC) - MEM32(page + 0x5C8)) / 0xF8) : 0; }

/* Our pages are known by their lines' help ids (at +8C): pgNNN, poNNN, pkNNN, prNNN, ids the game does not use. The
 * buttons of player n are known by the order of the four pages, which come one after the other in the list. */
static int kind_of(uint32_t page)
{
    uint32_t ln = MEM32(page + 0x5C8), menu, list, n, i;
    const char *h;
    int seen = 0;
    if (!ln || lines_of(page) < 1) return P_NONE;
    h = (const char *)XBOX_PTR(ln + 0x8C);
    if (h[0] != 'p' || !h[1] || h[2] < '0' || h[2] > '9') return P_NONE;
    if (h[1] == 'g') return P_GFX;
    if (h[1] == 'o') return P_OVL;
    if (h[1] == 'r') return P_REP;
    if (h[1] != 'k') return P_NONE;
    if (h[4] == '0') return P_CTL;
    menu = MEM32(MENU);
    list = MEM32(menu + 0x3C);
    n = (MEM32(menu + 0x40) - list) / 4;
    for (i = 0; i < n; i++) {
        uint32_t p = MEM32(list + 4 * i), l = p ? MEM32(p + 0x5C8) : 0;
        if (p == page) return P_MAP1 + (seen > 3 ? 3 : seen);
        if (l && !strncmp((const char *)XBOX_PTR(l + 0x8C), "pk002", 5)) seen++;
    }
    return P_NONE;
}

/* ── reports ─────────────────────────────────────────────────────────────── */

static const char *const k_problem[] = { "PICTURE", "SOUND", "CONTROLS", "CRASH OR FREEZE", "SLOW OR JERKY", "SAVED GAMES", "SOMETHING ELSE" };
#define PROBLEMS ((int)(sizeof k_problem / sizeof k_problem[0]))
static int  s_problem;
static char s_details[401];
static CRITICAL_SECTION s_text_lock;
static volatile LONG s_text_ready, s_typing, s_report_state;       /* 0 none, 1 being made, 2 made, 3 not made */
static volatile LONG s_type_done, s_type_char_at;
static char s_zip[MAX_PATH];

static DWORD WINAPI report_thread(void *unused)
{
    int ok;
    (void)unused;
    s_zip[0] = 0;
    ok = raw2_report_save(k_problem[s_problem], s_details, s_zip, sizeof s_zip);
    raw2_log("menu", "report a problem: %s \"%s\" -> %d %s", k_problem[s_problem], s_details, ok, s_zip);
    InterlockedExchange(&s_report_state, ok ? 2 : 3);
    return 0;
}

static void text_lock(void)
{
    if (InterlockedCompareExchange(&s_text_ready, 1, 0) == 0) { InitializeCriticalSection(&s_text_lock); s_text_ready = 2; }
    while (s_text_ready != 2) Sleep(0);
    EnterCriticalSection(&s_text_lock);
}

/* A character typed on the keyboard (the window's thread). */
void raw2_menu_char(unsigned ch)
{
    size_t n;
    if (!s_typing) return;
    InterlockedExchange(&s_type_char_at, (LONG)GetTickCount() | 1);
    text_lock();
    n = strlen(s_details);
    if (ch == 8) { if (n) s_details[n - 1] = 0; }
    else if (ch == 13 || ch == 27) InterlockedExchange(&s_type_done, 1);
    else if (ch >= 32 && ch < 127 && n + 1 < sizeof s_details) { s_details[n] = (char)ch; s_details[n + 1] = 0; }
    LeaveCriticalSection(&s_text_lock);
}

/* Text into lines of at most `letters`, broken between words; the last `lines` of them if there are more. */
static void wrap(const char *s, int letters, char (*part)[48], int lines)
{
    int n = 0, at = 0, len = (int)strlen(s);
    memset(part, 0, (size_t)lines * sizeof part[0]);
    while (at < len) {
        int take = len - at > letters ? letters : len - at;
        if (len - at > letters) { int k = take; while (k > 12 && s[at + k] != ' ') k--; if (k > 12) take = k; }
        if (n == lines) { memmove(part[0], part[1], (size_t)(lines - 1) * sizeof part[0]); n--; }
        strncpy_s(part[n], sizeof part[n], s + at, (size_t)take);
        n++;
        at += take;
        while (s[at] == ' ') at++;
    }
}

static void typed_lines(int cursor)
{
    char all[404], part[4][48];
    int i;
    text_lock();
    strcpy_s(all, sizeof all, s_details);
    LeaveCriticalSection(&s_text_lock);
    if (cursor) strcat_s(all, sizeof all, "_");
    wrap(all, 34, part, 4);
    for (i = 0; i < 4; i++) menu_message_line(MSG_TYPE, i, part[i]);
}

/* ── the values beside the lines ─────────────────────────────────────────── */

static void set_value(uint32_t page, int i, const char *ascii)
{
    char t[256];
    if (i < 0 || i >= (int)MEM16(page + 0x1240)) return;
    menu_text(t, sizeof t, ascii);
    menu_call(sub_00141F30, MEM32(page + 0x123C) + (uint32_t)i * 0x150u, 1, menu_guest_text(3, t));
}

static void short_text(char *out, int n, const char *s, int letters)
{
    strncpy_s(out, n, s, _TRUNCATE);
    if ((int)strlen(out) > letters) { out[letters - 1] = '.'; out[letters] = '.'; out[letters + 1] = 0; }
}

/* What a player can be given: automatic, nothing, then the keyboard and every controller there is, by name. */
typedef struct { char id[40], name[64]; } menu_device;
#define DEVICES 18

static int devices(menu_device *out)
{
    raw2_input_device d[DEVICES - 2];
    int i, n = 2, k = raw2_input_devices(d, DEVICES - 2);
    strcpy_s(out[0].id, sizeof out[0].id, "auto"); strcpy_s(out[0].name, sizeof out[0].name, "AUTOMATIC");
    strcpy_s(out[1].id, sizeof out[1].id, "none"); strcpy_s(out[1].name, sizeof out[1].name, "NONE");
    for (i = 0; i < k; i++) {
        char *e;
        if (!d[i].connected) continue;
        strcpy_s(out[n].id, sizeof out[n].id, d[i].id);
        strcpy_s(out[n].name, sizeof out[n].name, d[i].name);
        _strupr_s(out[n].name, sizeof out[n].name);
        if ((e = strstr(out[n].name, " CONTROLLER")) != NULL) memmove(e, e + 11, strlen(e + 11) + 1);   /* (it says no more) */
        n++;
    }
    return n;
}

static void device_text(int player, char *out, int n)
{
    menu_device d[DEVICES];
    const char *id = raw2_input_assigned(player);
    int i, k = devices(d);
    for (i = 0; i < k; i++) if (!strcmp(d[i].id, id)) break;
    short_text(out, n, i < k ? d[i].name : "NOT CONNECTED", 20);
}

/* The option on a line of a page, NULL when the line is something else. On CONTROLS they come after the players' lines. */
#define CTL_OPTS 8
static const raw2_option *option_of(int kind, int i)
{
    return kind == P_GFX ? raw2_option_at(RAW2_PAGE_GRAPHICS, i) : kind == P_OVL ? raw2_option_at(RAW2_PAGE_OVERLAY, i)
         : kind == P_CTL && i >= CTL_OPTS ? raw2_option_at(RAW2_PAGE_CONTROLS, i - CTL_OPTS) : NULL;
}

/* A key named by a mark alone ("; / Right click") in words: the game's fonts lack most of them, and a lone mark says
 * little. A "/" is what stands between two names. */
static void key_words(char *s, int size)
{
    static const struct { char c; const char *word; } k[] = {
        {'+', "Plus"}, {'=', "Equals"}, {'-', "Minus"}, {';', "Semicolon"}, {'[', "Left bracket"}, {']', "Right bracket"},
        {'\\', "Backslash"}, {'`', "Backquote"}, {'\'', "Apostrophe"}, {'*', "Star"}, {',', "Comma"}, {'.', "Full stop"},
    };
    char out[256];
    int n = 0, i, j;
    for (i = 0; s[i] && n < (int)sizeof out - 16; i++) {
        if ((!i || s[i - 1] == ' ') && (!s[i + 1] || s[i + 1] == ' ')) {
            for (j = 0; j < (int)(sizeof k / sizeof k[0]) && k[j].c != s[i]; j++) ;
            if (j < (int)(sizeof k / sizeof k[0])) { n += sprintf_s(out + n, sizeof out - n, "%s", k[j].word); continue; }
        }
        out[n++] = s[i];
    }
    out[n] = 0;
    strncpy_s(s, (size_t)size, out, _TRUNCATE);
}

static void show_values(uint32_t page, int kind)
{
    char t[128];
    int i, n = lines_of(page) - 1;
    for (i = 0; i < n; i++) {
        t[0] = 0;
        const raw2_option *o = option_of(kind, i);
        if (o) raw2_option_text(o, t, sizeof t);
        else if (kind == P_CTL) {
            if (i < 4) device_text(i + 1, t, sizeof t);
            else strcpy_s(t, sizeof t, "CHANGE");
        } else if (kind >= P_MAP1 && kind <= P_MAP4) {
            char b[128];
            raw2_input_binding_text(kind - P_MAP1 + 1, i, b, sizeof b);
            key_words(b, sizeof b);
            _strupr_s(b, sizeof b);
            short_text(t, sizeof t, *b ? b : "-", 18);
        } else if (kind == P_REP) {
            if (i == 0) strcpy_s(t, sizeof t, k_problem[s_problem]);
            else if (s_details[0]) short_text(t, sizeof t, s_details, 14);
            else strcpy_s(t, sizeof t, "NONE");
        }
        set_value(page, i, t);
    }
}

void sub_00100970_orig(void);
void sub_00100970(void)
{
    uint32_t page = g_ecx;
    int kind = kind_of(page);
    if (!kind) { sub_00100970_orig(); return; }
    show_values(page, kind);
    g_esp += 4;
}

/* ── A on a line ─────────────────────────────────────────────────────────── */

static int s_now = -1;                  /* the line whose pop-up or dialog is up */
static int s_capturing;                 /* 1 asked for, 2 under way */
static int s_pending;                   /* a dialog to open when the list is back: 1 capture */

static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void open_list(uint32_t page, int n, int cur, const char *(*text)(int, void *), void *u)
{
    uint32_t list = page + 0x1368, one = fbits(1.0f), p;
    char t[256];
    int i;
    menu_call(sub_000DC5D0, list, 0);
    for (i = 0; i < n; i++) {
        menu_text(t, sizeof t, text(i, u));
        menu_call(sub_000DCE40, list, 4, menu_guest_text(4, t), one, one, one);
    }
    p = menu_guest_text(5, "    ");
    MEM32(p) = (uint32_t)cur;
    menu_call(sub_0011DCD0, list, 1, p);
    menu_call(sub_00119420, list, 0);
    MEM32(page + 0x1248) = 1;
}

static void open_slider(uint32_t page, const char *title, int lo, int hi, int v)
{
    uint32_t s = page + 0x1C2C, p = menu_guest_text(5, "    ");
    char t[128];
    MEM32(s + 0x12DC) = (uint32_t)hi;
    menu_call(sub_00119ED0, s, 0);
    MEM32(s + 0x12D8) = (uint32_t)lo;
    menu_call(sub_00119ED0, s, 0);
    menu_text(t, sizeof t, title);
    MEM32(p) = 0;
    menu_call(sub_00144010, page + 0x30BC, 2, menu_guest_text(4, t), p);
    menu_call(sub_000E5940, s, 1, menu_guest_text(6, ""));
    MEM32(p) = (uint32_t)v;
    menu_call(sub_000E5910, s, 1, p);
    menu_call(sub_00119420, s, 0);
    MEM32(page + 0x1248) = 1;
}

static const char *option_name(int i, void *o)  { return raw2_option_choice_text((const raw2_option *)o, i); }
static const char *device_name(int i, void *d)  { return ((menu_device *)d)[i].name; }
static const char *problem_name(int i, void *u) { (void)u; return k_problem[i]; }
static const char *map_name(int i, void *u)     { (void)u; return i ? "CLEAR" : "PRESS A BUTTON"; }

void sub_00144DF0(void);                /* dialog: open (id) */
void sub_00144B40(void);                /* dialog: close */
static void dialog(const char *id)  { menu_call(sub_00144DF0, 0, 1, menu_guest_text(7, id)); }
static void dialog_close(void)      { menu_call(sub_00144B40, 0, 0); }

static menu_device s_dev[DEVICES];
static int s_devs;

void sub_001016F0_orig(void);
void sub_001016F0(void)
{
    uint32_t page = g_ecx;
    int kind = kind_of(page), i;
    if (!kind) { sub_001016F0_orig(); return; }
    s_now = i = (int)MEM32(page + 0x1244);
    MEM8(page + 0x3274) = 0xFF;
    if (kind == P_GFX || kind == P_OVL || option_of(kind, i)) {
        const raw2_option *o = option_of(kind, i);
        if (!o) dialog(MSG_DEFAULTS);
        else if (o->kind == RAW2_OPT_SLIDER) open_slider(page, o->label, o->min, o->max, raw2_option_value(o));
        else open_list(page, raw2_option_choices(o), raw2_option_index(o), option_name, (void *)o);
    } else if (kind == P_CTL) {
        if (i < 4) {
            const char *id = raw2_input_assigned(i + 1);
            int k;
            s_devs = devices(s_dev);
            for (k = 0; k < s_devs && strcmp(s_dev[k].id, id); k++) ;
            open_list(page, s_devs, k < s_devs ? k : 0, device_name, s_dev);
        } else if (i < 8) menu_call(sub_000D1590, page, 0);             /* to that player's buttons, as its row says */
        else dialog(MSG_DEFAULTS);
    } else if (kind >= P_MAP1 && kind <= P_MAP4) {
        if (i < raw2_input_action_count()) open_list(page, 2, 0, map_name, NULL);
        else dialog(MSG_DEFAULTS);
    } else if (kind == P_REP) {
        if (i == 0) open_list(page, PROBLEMS, s_problem, problem_name, NULL);
        else if (i == 1) {
            const char *auto_text = getenv("RAW2_MENU_TYPE");          /* (tests: as if it were typed) */
            s_type_done = 0;
            typed_lines(1);
            dialog(MSG_TYPE);
            s_typing = 1;
            raw2_input_typing(1);
            for (; auto_text && *auto_text; auto_text++) raw2_menu_char((unsigned char)*auto_text);
        } else {
            s_report_state = 1;
            dialog(MSG_WAIT);
            { HANDLE h = CreateThread(NULL, 0, report_thread, NULL, 0, NULL); if (h) CloseHandle(h); else s_report_state = 3; }
        }
    }
    g_esp += 4;
}

/* ── what was chosen ─────────────────────────────────────────────────────── */

void sub_00100B60_orig(void);
void sub_00100B60(void)                 /* each frame while a pop-up is open; 1 when it has been dealt with */
{
    uint32_t page = g_ecx, done = 0;
    int kind = kind_of(page), i = s_now;
    const raw2_option *o = NULL;
    if (!kind) { sub_00100B60_orig(); return; }
    o = option_of(kind, i);
    if (o && o->kind == RAW2_OPT_SLIDER) {
        uint32_t s = page + 0x1C2C;
        done = menu_call(sub_00119AC0, s, 0);
        if ((int)MEM32(s + 0x12E4) != raw2_option_value(o)) raw2_option_set_value(o, (int)MEM32(s + 0x12E4));   /* seen at once */
        if (done) menu_call(sub_00119470, s, 0);
    } else {
        uint32_t list = page + 0x1368;
        done = menu_call(sub_0011DAB0, list, 0);
        if (done) {
            int pick = (int)MEM32(list + 0x884);
            if (!MEM32(list + 0x88C)) {                     /* (1: B) */
                if (o) raw2_option_set_index(o, pick);
                else if (kind == P_CTL && pick >= 0 && pick < s_devs) raw2_input_assign(i + 1, s_dev[pick].id);
                else if (kind == P_REP) s_problem = pick < 0 || pick >= PROBLEMS ? 0 : pick;
                else if (kind >= P_MAP1 && kind <= P_MAP4) {
                    if (pick == 0) s_pending = 1;
                    else raw2_input_binding_clear(kind - P_MAP1 + 1, i);
                }
            }
            menu_call(sub_00119470, list, 0);
        }
    }
    if (done) {
        show_values(page, kind);
        MEM32(page + 0x1248) = 3;
        raw2_settings_save_soon();
    }
    g_eax = done ? 1u : 0u;
    g_esp += 4;
}

/* Opening and closing, each frame. */
void sub_001016D0_orig(void);
void sub_001016D0(void)
{
    uint32_t page = g_ecx;
    int kind = kind_of(page);
    sub_001016D0_orig();
    if (kind >= P_CTL && kind <= P_MAP4 && MEM32(page + 0x1248) == 0 && !(raw2_frame_count() & 15))
        show_values(page, kind);        /* a controller came or went, or the player took up another device */
    if (kind >= P_MAP1 && kind <= P_MAP4 && s_pending && MEM32(page + 0x1248) == 0) {
        char t[96];
        s_pending = 0;
        s_capturing = 1;
        sprintf_s(t, sizeof t, "Player %d, %s", kind - P_MAP1 + 1, raw2_input_action_name(s_now));
        menu_message_line(MSG_CAPTURE, 0, t);
        dialog(MSG_CAPTURE);
    }
}

/* ── a dialog's answer ───────────────────────────────────────────────────── */

static uint32_t pressed(void)
{
    uint32_t b = 0;
    int i;
    for (i = 0; i < 4; i++) b |= MEM32(PADS + 0x324u * (uint32_t)i);
    return b;
}

/* Where the report is: its folder, from the game's folder on (else the end of it), and its name. */
static void saved_dialog(void)
{
    char path[MAX_PATH], dir[MAX_PATH], part[48], *s = path, *name, *e;
    int ok = s_report_state == 2 && s_zip[0];
    menu_message_line(MSG_SAVED, 0, ok ? "The report has been saved in" : "The report could not be saved.");
    part[0] = 0;
    name = path;
    if (ok) {
        strcpy_s(path, sizeof path, s_zip);
        GetModuleFileNameA(NULL, dir, MAX_PATH);
        if ((e = strrchr(dir, '\\')) != NULL) { e[1] = 0; if (!_strnicmp(path, dir, strlen(dir))) s = path + strlen(dir); }
        name = s;
        if ((e = strrchr(s, '\\')) != NULL) { *e = 0; name = e + 1; } else s = "";
        strncpy_s(part, sizeof part, strlen(s) > 36 ? s + strlen(s) - 36 : s, _TRUNCATE);
    } else path[0] = 0;
    menu_message_line(MSG_SAVED, 1, part);
    strncpy_s(part, sizeof part, name, _TRUNCATE);
    menu_message_line(MSG_SAVED, 2, part);
    dialog(MSG_SAVED);
}

void sub_00100AE0_orig(void);
void sub_00100AE0(void)                 /* each frame while a dialog is open */
{
    uint32_t page = g_ecx;
    int kind = kind_of(page);
    const char *id = (const char *)XBOX_PTR(DLG_ID);
    if (!kind) { sub_00100AE0_orig(); return; }
    if (!strcmp(id, MSG_DEFAULTS)) {
        uint32_t b = menu_call(sub_001483E0, 0, 1, 0x60u);
        if (b == 0x20) {
            if (kind == P_GFX || kind == P_OVL) raw2_options_defaults(kind == P_GFX ? RAW2_PAGE_GRAPHICS : RAW2_PAGE_OVERLAY);
            else if (kind == P_CTL) { int p; for (p = 1; p <= 4; p++) raw2_input_assign(p, "auto"); raw2_options_defaults(RAW2_PAGE_CONTROLS); }
            else if (kind >= P_MAP1 && kind <= P_MAP4) raw2_input_bindings_reset(kind - P_MAP1 + 1);
            raw2_settings_save_soon();
            show_values(page, kind);
        }
        if (b == 0x20 || b == 0x40) dialog_close();
    } else if (!strcmp(id, MSG_CAPTURE)) {
        if (s_capturing == 1) { raw2_input_capture_begin(kind - P_MAP1 + 1, s_now); s_capturing = 2; }
        else if (s_capturing == 2) {
            int got = raw2_input_capture_poll();
            if (got) {
                const char *also = got > 0 ? raw2_input_capture_message() : "";
                char part[3][48], said[192];
                s_capturing = 0;
                raw2_settings_save_soon();
                show_values(page, kind);
                if (also && *also) {                        /* (it has changed places with another) */
                    strncpy_s(said, sizeof said, also, _TRUNCATE);
                    key_words(said, sizeof said);
                    wrap(said, 34, part, 3);
                    for (int i = 0; i < 3; i++) menu_message_line(MSG_INFO, i, part[i]);
                    dialog(MSG_INFO);
                } else dialog_close();
            }
        }
    } else if (!strcmp(id, MSG_TYPE)) {
        static LONG shown;
        static DWORD press_at;
        LONG at = s_type_char_at;
        DWORD now = GetTickCount();
        if (at != shown) { shown = at; typed_lines(1); }
        /* A or B closes it too; on the keyboard those are letters, so a press that a character goes with is not one */
        if ((pressed() & 0x60) && !press_at) press_at = now | 1;
        if (press_at && at && now - (DWORD)at < 400) press_at = 0;
        if (s_type_done || (press_at && now - press_at > 250)) {
            s_typing = 0;
            raw2_input_typing(0);
            press_at = 0;
            show_values(page, kind);
            dialog_close();
        }
    } else if (!strcmp(id, MSG_WAIT)) {
        if (s_report_state > 1) { saved_dialog(); s_report_state = 0; }
    } else if (menu_call(sub_001483E0, 0, 1, 0x20u) == 0x20)
        dialog_close();
    g_esp += 4;
}

/* ── opening a page ──────────────────────────────────────────────────────── */

static int s_page_open;
int raw2_menu_page_open(void) { return s_page_open; }

void sub_00101380_orig(void);
void sub_00101380(void)
{
    s_page_open = kind_of(g_ecx) != 0;
    s_pending = s_capturing = 0;
    sub_00101380_orig();
}
void sub_00100B30_orig(void);           /* B: back (the game's own page puts its settings back here) */
void sub_00100B30(void) { s_page_open = 0; raw2_settings_save_soon(); sub_00100B30_orig(); }

/* Going on to another screen from one of ours and coming back (virtual functions +10 and +1C of the class). The
 * class leaves the chosen line standing at the top, for a pop-up over its own page; our next page is drawn there.
 * Only the rest of what they do: the switch at +110 that every opening and leaving of these pages turns over. */
void sub_00101290(void);
void sub_00101450(void);
static void turn_over(void)
{
    uint32_t o = MEM32(0x2F0D20u);
    MEM32(o + 0x110) = !MEM32(o + 0x110);
    g_esp += 4;
}
static void page_onward(void)   { if (kind_of(g_ecx)) turn_over(); else sub_00101290(); }
static void page_come_back(void) { if (kind_of(g_ecx)) { s_page_open = 1; show_values(g_ecx, kind_of(g_ecx)); turn_over(); } else sub_00101450(); }
/* The front end draws its texts, then asks the page shown to draw its own (method +58): the main menu has nothing
 * there, the empty method many classes share. Its call is known by the address it returns to. */
#define EMPTY_METHOD 0x000D3700u
#define PAGE_DRAWN   0x000CD48Cu
#define MAIN_CLASS   0x00249230u
void (*raw2_menu_lookup(uint32_t va))(void)
{
    if (va == EMPTY_METHOD && MEM32(g_esp) == PAGE_DRAWN && MEM32(g_ecx) == MAIN_CLASS) return menu_credit_draw;
    return va == 0x00101290u ? page_onward : va == 0x00101450u ? page_come_back : NULL;
}

/* ── the main menu ───────────────────────────────────────────────────────── */

void sub_000F9D50_orig(void);           /* reached from another screen */
void sub_000F9D50(void) { sub_000F9D50_orig(); raw2_input_script_mark("menu"); }
void sub_000F9E90_orig(void);           /* reached by B */
void sub_000F9E90(void) { sub_000F9E90_orig(); raw2_input_script_mark("menu"); }

/* A line's dialog, answered (ecx: the line; +AC the dialog's id). */
void sub_00107600_orig(void);
void sub_00107600(void)
{
    uint32_t line = g_ecx;
    int i, yes = 0, ours = !strcmp((const char *)XBOX_PTR(line + 0xAC), MSG_QUIT) && MEM32(DLG_STATE) == 2;
    for (i = 0; ours && i < 4; i++) {
        uint32_t b = MEM32(PADS + 0x324u * (uint32_t)i);
        if (b & 0x60) { yes = (b & 0x20) != 0; break; }
    }
    sub_00107600_orig();
    if (!ours || g_eax != 1) return;
    if (yes) {
        raw2_log("menu", "EXIT");
        raw2_quit();
    } else {                            /* No: the plates had begun to leave (as for any line); they come in again */
        uint32_t menu = MEM32(MENU), page = MEM32(MEM32(menu + 0x3C) + 4 * MEM32(menu + 8));
        MEM32(page + 0x1250) = 0;
    }
}

void sub_00174AD0_orig(void);           /* the main menu drawn */
void sub_00174AD0(void) { menu_plates_begin(); sub_00174AD0_orig(); menu_plates_end(); }
void sub_00178BA0_orig(void);           /* texture object (ecx) onto a stage */
void sub_00178BA0(void) { g_ecx = menu_plate_texture(g_ecx, MEM32(g_esp + 4)); sub_00178BA0_orig(); }
