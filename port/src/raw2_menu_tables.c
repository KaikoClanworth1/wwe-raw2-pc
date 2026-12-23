/**
 * The game's menu tables, with our rows in them (docs/menu.md).
 *
 * Its whole front end is described by tables in text files on the disc: Flow.csv (the screens), Function.csv (the
 * lines of each screen, what they do, their help), H_messages.csv (the help lines), S_Messages.csv (the dialogs).
 * Every table goes through one reader, sub_00159840; after it has read one of these, our rows are put among the
 * game's. From there on they are entries like any other: same frames, letters, sounds, transitions. Nothing on the
 * disc or in the game's files is changed.
 *
 * The reader's object: +0 the file's text, +8 cell pointers (row by row), +C columns, +10 rows.
 */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "raw2.h"
#include "raw2_options.h"
#include "raw2_menu_priv.h"

void malloc_0018EB2E(void);
void free_0018EA83(void);
void sub_00158670(void);

uint32_t menu_call(void (*fn)(void), uint32_t ecx, int n, ...)
{
    uint32_t esp = g_esp, arg[8];
    va_list ap;
    int i;
    va_start(ap, n);
    for (i = 0; i < n && i < 8; i++) arg[i] = va_arg(ap, uint32_t);
    va_end(ap);
    while (i-- > 0) { g_esp -= 4; MEM32(g_esp) = arg[i]; }
    g_esp -= 4; MEM32(g_esp) = 0;                          /* return address */
    g_ecx = ecx;
    fn();
    g_esp = esp;
    return g_eax;
}

void menu_text(char *out, int size, const char *s)
{
    static const struct { char c; unsigned char hi, lo; } mark[] = {
        {' ', 0x81, 0x8F}, {'.', 0x81, 0x44}, {',', 0x81, 0x43}, {'\'', 0x81, 0x66}, {'"', 0x81, 0x68}, {'!', 0x81, 0x49},
        {'?', 0x81, 0x48}, {'&', 0x81, 0x95}, {'+', 0x81, 0x7B}, {'=', 0x81, 0x81}, {'(', 0x81, 0x69}, {')', 0x81, 0x6A},
        {'@', 0x81, 0x97}, {'$', 0x81, 0x90}, {'/', 0x81, 0x5E}, {'\\', 0x81, 0x5E}, {'%', 0x81, 0x93}, {'_', 0x81, 0x51},
    };
    int n = 0, i;
    for (; *s && n < size - 2; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-') { out[n++] = (char)c; continue; }
        if (c == '[' || c == '{') c = '(';
        if (c == ']' || c == '}') c = ')';
        for (i = 0; i < (int)(sizeof mark / sizeof mark[0]) - 1 && mark[i].c != (char)c; i++) ;
        if (mark[i].c != (char)c) i = 0;
        out[n++] = (char)mark[i].hi;
        out[n++] = (char)mark[i].lo;
    }
    out[n] = 0;
}

uint32_t menu_guest_text(int slot, const char *bytes)
{
    static uint32_t s_mem;
    uint32_t p;
    if (!s_mem) s_mem = menu_call(malloc_0018EB2E, 0, 1, 16u * 256u);
    if (!s_mem) return 0;
    p = s_mem + (uint32_t)(slot & 15) * 256u;
    strncpy_s((char *)XBOX_PTR(p), 256, bytes, _TRUNCATE);
    return p;
}

/* ── our rows ────────────────────────────────────────────────────────────── */

#define COLS 32
typedef struct { int after; char *cell[COLS]; } new_row;   /* after: the game's row it follows */
static new_row *s_new;
static int s_new_n, s_new_cap, s_after;

/* one row, the cells with "|" between them, as they are (text already through menu_text) */
static void row(const char *fmt, ...)
{
    char line[1024], *p = line;
    va_list ap;
    int c;
    va_start(ap, fmt);
    vsprintf_s(line, sizeof line, fmt, ap);
    va_end(ap);
    if (s_new_n == s_new_cap) {
        s_new_cap = s_new_cap ? s_new_cap * 2 : 128;
        s_new = (new_row *)realloc(s_new, (size_t)s_new_cap * sizeof *s_new);
    }
    memset(&s_new[s_new_n], 0, sizeof *s_new);
    s_new[s_new_n].after = s_after;
    for (c = 0; c < COLS && p; c++) {
        char *e = strchr(p, '|');
        if (e) *e = 0;
        s_new[s_new_n].cell[c] = _strdup(p);
        p = e ? e + 1 : NULL;
    }
    s_new_n++;
}

static const char *T(const char *ascii)                    /* (four at a time) */
{
    static char buf[4][512];
    static int n;
    char *b = buf[n++ & 3];
    menu_text(b, 512, ascii);
    return b;
}

static const char *cell(uint32_t csv, uint32_t col, uint32_t rw)
{
    uint32_t cols = MEM32(csv + 0xC), p;
    if (col >= cols || rw >= MEM32(csv + 0x10)) return "";
    p = MEM32(MEM32(csv + 8) + (rw * cols + col) * 4);
    return p ? (const char *)XBOX_PTR(p) : "";
}

static int find(uint32_t csv, uint32_t col, const char *what)
{
    uint32_t r;
    for (r = 0; r < MEM32(csv + 0x10); r++)
        if (!strncmp(cell(csv, 0, r), "//", 2)) continue;
        else if (!strcmp(cell(csv, col, r), what)) return (int)r;
    return -1;
}


static void flow(uint32_t csv)
{
    int p;
    char t[64];
    if ((s_after = find(csv, 3, "OPT_SCREEN")) < 0) return;
    row("||%s|PC_GFX|PC_Gfx()", T("GRAPHICS"));
    row("||%s|PC_OVL|PC_Ovl()", T("OVERLAY"));
    row("||%s|PC_CTL|PC_Ctl()", T("CONTROLS"));
    for (p = 1; p <= 4; p++) {
        sprintf_s(t, sizeof t, "PLAYER %d BUTTONS", p);
        row("||%s|PC_MAP%d|PC_Map%d()", T(t), p, p);
    }
    row("||%s|PC_REP|PC_Rep()", T("REPORT A PROBLEM"));
}

/* a screen of the kind the game's own Game Options is, with these lines */
static int s_first;
static void begin(void) { s_first = 1; }
/* (columns: id, class, back, movie, music, words, place, unselect, data, where A goes, help, pad help, A, B) */
static void line_to(const char *id, const char *label, const char *help, const char *to)
{
    if (s_first) row("|%s|FIX_OptGame()||||%s||||%s|%s|||BACK", id, T(label), to, help);
    else         row("||||||%s||||%s|%s||%s", T(label), to, help, *to ? "ACCEPT|BACK" : "");
    s_first = 0;
}
static void line(const char *id, const char *label, const char *help) { line_to(id, label, help, ""); }

static void function(uint32_t csv)
{
    char t[96], h[16], id[16];
    int i, p, pg;
    const raw2_option *o;
    static const char *const id_of[] = { "PC_Gfx()", "PC_Ovl()" };
    static const char *const help_of[] = { "pg%03d", "po%03d" };

    if ((s_after = find(csv, 10, "SAVE&LOAD")) >= 0)
        row("||||||EXIT||||||||||||||" MSG_QUIT "|MW_KEEP|MW_KEEP");
    if ((s_after = find(csv, 10, "OPT_SCREEN")) < 0) return;
    row("||||||%s||||PC_GFX|pm000", T("GRAPHICS"));
    row("||||||%s||||PC_OVL|pm001", T("OVERLAY"));
    row("||||||%s||||PC_CTL|pm002", T("CONTROLS"));
    row("||||||%s||||PC_REP|pm003", T("REPORT A PROBLEM"));
    row("|");
    if ((i = find(csv, 1, "OPT_FIX_OptScreen()")) < 0) return;
    s_after = i - 1;
    for (pg = 0; pg < RAW2_PAGE_OPTIONS_COUNT; pg++) {
        begin();
        for (i = 0; (o = raw2_option_at(pg, i)) != NULL; i++) {
            sprintf_s(h, sizeof h, help_of[pg], i);
            line(id_of[pg], o->label, h);
        }
        line(id_of[pg], "DEFAULT SETTINGS", "op017");
        row("|");
    }
    begin();
    for (p = 1; p <= 4; p++) { sprintf_s(t, sizeof t, "PLAYER %d", p); line("PC_Ctl()", t, "pk000"); }
    for (p = 1; p <= 4; p++) {
        sprintf_s(t, sizeof t, "PLAYER %d BUTTONS", p);
        sprintf_s(id, sizeof id, "PC_MAP%d", p);
        line_to("PC_Ctl()", t, "pk001", id);
    }
    for (i = 0; (o = raw2_option_at(RAW2_PAGE_CONTROLS, i)) != NULL; i++) {
        sprintf_s(h, sizeof h, "pc%03d", i);
        line("PC_Ctl()", o->label, h);
    }
    line("PC_Ctl()", "DEFAULT SETTINGS", "op017");
    row("|");
    for (p = 1; p <= 4; p++) {
        sprintf_s(id, sizeof id, "PC_Map%d()", p);
        begin();
        for (i = 0; i < raw2_input_action_count(); i++) {
            strncpy_s(t, sizeof t, raw2_input_action_name(i), _TRUNCATE);
            _strupr_s(t, sizeof t);
            line(id, t, "pk002");
        }
        line(id, "DEFAULT SETTINGS", "op017");
        row("|");
    }
    begin();
    line("PC_Rep()", "PROBLEM", "pr000");
    line("PC_Rep()", "DETAILS", "pr001");
    line("PC_Rep()", "SAVE REPORT", "pr002");
    row("|");
}

static void help(uint32_t csv, int white)
{
    static const struct { const char *id, *text; } own[] = {
        {"pm000", "Set how the game is shown on this PC."},
        {"pm001", "Show frames a second and more while you play."},
        {"pm002", "Choose each player's controller and its buttons."},
        {"pm003", "Save a report to send when something goes wrong."},
        {"pk000", "Choose what this player uses to play."},
        {"pk001", "Change the buttons of this player."},
        {"pk002", "Choose another button for this."},
        {"pr000", "Choose what the problem is about."},
        {"pr001", "Describe it with the keyboard, or leave it empty."},
        {"pr002", "Save the report on this PC. Nothing is sent."},
    };
    static const char *const id_of[] = { "pg%03d", "po%03d", "pc%03d" };
    const char *colour = white ? "255|255|255" : "000|000|000";
    char h[16];
    int i, pg;
    const raw2_option *o;
    s_after = (int)MEM32(csv + 0x10) - 1;
    (void)colour;
#define HELP(id, text) do { row("Message|%s|Normal", id); row("Text|Type3|\x01|%s", T(text)); } while (0)
    for (i = 0; i < (int)(sizeof own / sizeof own[0]); i++) HELP(own[i].id, own[i].text);
    for (pg = 0; pg <= RAW2_PAGE_CONTROLS; pg++)
        for (i = 0; (o = raw2_option_at(pg, i)) != NULL; i++) {
            sprintf_s(h, sizeof h, id_of[pg], i);
            HELP(h, o->help);
        }
    for (i = 0; i < s_new_n; i++)                          /* (the colour holds the sign that parts our cells) */
        if (s_new[i].cell[2] && s_new[i].cell[2][0] == 1) { free(s_new[i].cell[2]); s_new[i].cell[2] = _strdup(colour); }
}

#define WHITE "\x02"
#define GOLD  "\x03"
static void dialogs(uint32_t csv)
{
    int i;
    s_after = (int)MEM32(csv + 0x10) - 1;
#define SAY(c, t) row("Text|Type%c|" c "|%s", c[0] == 2 ? '3' : '2', T(t))
#define ENTER() row("Enter")
    row("Message|" MSG_QUIT "|YesNo\x04" "Center");
    SAY(WHITE, "Are you sure"); ENTER(); SAY(WHITE, "you want to exit the game?"); ENTER();
    row("Message|" MSG_DEFAULTS "|YesNo\x04" "Center");
    SAY(WHITE, "Are you sure"); ENTER(); SAY(WHITE, "you want to reset this page to default settings?"); ENTER();
    row("Message|" MSG_CAPTURE "|Normal\x04" "Center");
    SAY(WHITE, "-"); ENTER(); ENTER(); SAY(GOLD, "Press the button you want to use."); ENTER();
    SAY(GOLD, "Press Esc or wait to keep it as it is."); ENTER();
    row("Message|" MSG_INFO "|Normal\x04" "Center");
    for (i = 0; i < 3; i++) { SAY(WHITE, "-"); ENTER(); }
    ENTER(); SAY(GOLD, "Press"); row("Icon|0|1.25"); SAY(GOLD, "to continue."); ENTER();
    row("Message|" MSG_TYPE "|Normal\x04" "Center");
    SAY(GOLD, "Type on the keyboard. Press Enter when you are done."); ENTER(); ENTER();
    for (i = 0; i < 4; i++) { SAY(WHITE, "-"); ENTER(); }
    row("Message|" MSG_WAIT "|Normal\x04" "Center");
    SAY(WHITE, "Now saving the report."); ENTER();
    row("Message|" MSG_SAVED "|Normal\x04" "Center");
    for (i = 0; i < 3; i++) { SAY(WHITE, "-"); ENTER(); }
    ENTER();
    SAY(GOLD, "Press"); row("Icon|0|1.25"); SAY(GOLD, "to continue."); ENTER();
    for (i = 0; i < s_new_n; i++) {
        char *c = s_new[i].cell[2], *bar;
        if (!c) continue;
        if (*c == 2 || *c == 3) { s_new[i].cell[2] = _strdup(*c == 2 ? "255|255|255" : "255|255|000"); free(c); }
        else if ((bar = strchr(c, 4)) != NULL) *bar = '|';
    }
}

/* ── into the reader's object ────────────────────────────────────────────── */

static void insert_rows(uint32_t csv, const char *name)
{
    uint32_t cols = MEM32(csv + 0xC), rows = MEM32(csv + 0x10), old = MEM32(csv + 8);
    uint32_t cells = (rows + (uint32_t)s_new_n) * cols, bytes = cells * 4 + 4, block, text, empty, r, c, out = 0;
    int i, k;
    for (i = 0; i < s_new_n; i++)
        for (c = 0; c < COLS; c++) if (s_new[i].cell[c]) bytes += (uint32_t)strlen(s_new[i].cell[c]) + 1;
    block = menu_call(malloc_0018EB2E, 0, 1, bytes);
    if (block) {
        empty = block + cells * 4;
        MEM32(empty) = 0;
        text = empty + 4;
        for (r = 0; r < rows; r++) {
            for (c = 0; c < cols; c++) MEM32(block + 4 * out++) = MEM32(old + 4 * (r * cols + c));
            for (i = 0; i < s_new_n; i++) {
                if (s_new[i].after != (int)r) continue;
                for (c = 0; c < cols; c++) {
                    const char *s = c < COLS ? s_new[i].cell[c] : NULL;
                    if (!s || !*s) { MEM32(block + 4 * out++) = empty; continue; }
                    k = (int)strlen(s) + 1;
                    memcpy((void *)XBOX_PTR(text), s, (size_t)k);
                    MEM32(block + 4 * out++) = text;
                    text += (uint32_t)k;
                }
            }
        }
        MEM32(csv + 8) = block;
        MEM32(csv + 0x10) = out / cols;
        menu_call(free_0018EA83, 0, 1, old);
        raw2_log("menu", "%s: %d rows added to the game's %u", name, s_new_n, rows);
    }
    for (i = 0; i < s_new_n; i++)
        for (c = 0; c < COLS; c++) free(s_new[i].cell[c]);
    s_new_n = 0;
}

/* RAW2_MENU_PC=0: the game's own menus only, EXIT too. */
int menu_off(void)
{
    static int off = -1;
    if (off < 0) off = getenv("RAW2_MENU_PC") && atoi(getenv("RAW2_MENU_PC")) == 0;
    return off;
}

/* CSV::CSV(path without ".csv") */
void sub_00159840_orig(void);
void sub_00159840(void)
{
    uint32_t csv = g_ecx;
    const char *path = (const char *)XBOX_PTR(MEM32(g_esp + 4)), *name;
    char keep[64];
    for (name = path + strlen(path); name > path && name[-1] != '\\' && name[-1] != '/'; name--) ;
    strncpy_s(keep, sizeof keep, name, _TRUNCATE);
    sub_00159840_orig();
    if (menu_off() || !MEM32(csv + 8) || !MEM32(csv + 0x10)) return;
    if (!_stricmp(keep, "Flow")) flow(csv);
    else if (!_stricmp(keep, "Function")) function(csv);
    else if (!_stricmp(keep, "H_messages")) help(csv, 0);
    else if (!_stricmp(keep, "H_messages_bg")) help(csv, 1);
    else if (!_stricmp(keep, "S_Messages")) dialogs(csv);
    if (s_new_n) { uint32_t eax = g_eax; insert_rows(csv, keep); g_eax = eax; }
}

/* ── the words of a dialog ───────────────────────────────────────────────── */

#define MESSAGES 0x3A4160u              /* S_Messages as read: +10 messages, +14 their pointers */

void menu_message_line(const char *id, int n, const char *ascii)
{
    uint32_t file = MEM32(MESSAGES), count, list, i, k;
    char text[512];
    if (!file) return;
    count = MEM32(file + 0x10);
    list = MEM32(file + 0x14);
    for (i = 0; i < count; i++) {                          /* a message: its id, +14 parts, +18 their pointers */
        uint32_t m = MEM32(list + 4 * i), parts, pl;
        if (!m || strncmp((const char *)XBOX_PTR(m), id, 16)) continue;
        parts = MEM32(m + 0x14);
        pl = MEM32(m + 0x18);
        for (k = 0; k < parts; k++) {
            uint32_t e = MEM32(pl + 4 * k);
            if (!e || MEM8(e) != 1) continue;              /* 1: a text */
            if (!strcmp(id, MSG_TYPE) && k == 0) continue; /* (its first line is fixed) */
            if (n-- > 0) continue;
            menu_text(text, sizeof text, *ascii ? ascii : " ");
            menu_call(sub_00158670, e, 3, menu_guest_text(0, "Type3"), menu_guest_text(1, "255|255|255"), menu_guest_text(2, text));
            return;
        }
        return;
    }
}
