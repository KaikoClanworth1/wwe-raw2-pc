/* Part of raw2_launcher.c: where things are and how they look. Positions are in 96-dpi pixels of a
 * 600 x 560 window; S() makes them the display's. Shapes are drawn by coverage (no jagged edges at any
 * scaling) into one picture, then Windows writes the text. */
#define C_BG    0xFF0D0E11
#define C_PANEL 0xFF17191E
#define C_EDGE  0xFF3B3F48
#define C_TEXT  0xFFE9ECF0
#define C_DIM   0xFF9BA1AC
#define C_RED   0xFFD3141D
#define C_REDHI 0xFFF23A41
#define C_REDLO 0xFF7E0B11
#define C_GOOD  0xFF6CCB74
#define C_BAD   0xFFFF6B6B

static pic s_canvas;
static HDC s_dc;
static HFONT s_f[6];
enum { F_SMALL, F_TEXT, F_BOLD, F_BTN, F_BIG, F_TITLE };
#define ONE (DT_SINGLELINE | DT_VCENTER)

static void blend(int x, int y, uint32_t c, double a)
{
    uint32_t *d, o = 0xFF000000;
    int k;
    if (a <= 0 || x < 0 || y < 0 || x >= s_canvas.w || y >= s_canvas.h) return;
    if (a > 1) a = 1;
    a *= (c >> 24) / 255.0;
    d = &s_canvas.px[y * s_canvas.w + x];
    for (k = 0; k < 24; k += 8) o |= (uint32_t)((c >> k & 255) * a + (*d >> k & 255) * (1 - a) + 0.5) << k;
    *d = o;
}
static uint32_t mix(uint32_t a, uint32_t b, double t)
{
    uint32_t o = 0;
    int k;
    for (k = 0; k < 32; k += 8) o |= (uint32_t)((a >> k & 255) * (1 - t) + (b >> k & 255) * t + 0.5) << k;
    return o;
}
/* a rounded rectangle, top colour to bottom colour; line > 0: only its edge, that wide. The display's pixels. */
static void box(double x, double y, double w, double h, double r, double line, uint32_t top, uint32_t bot)
{
    int ix, iy;
    for (iy = (int)floor(y); iy < y + h; iy++)
        for (ix = (int)floor(x); ix < x + w; ix++) {
            double qx = fabs(ix + 0.5 - x - w / 2) - w / 2 + r, qy = fabs(iy + 0.5 - y - h / 2) - h / 2 + r, d, a;
            d = fmin(fmax(qx, qy), 0) + sqrt(fmax(qx, 0) * fmax(qx, 0) + fmax(qy, 0) * fmax(qy, 0)) - r;
            a = 0.5 - d;
            if (line > 0) a = fmin(a, d + line + 0.5);
            if (a > 0) blend(ix, iy, top == bot ? top : mix(top, bot, fmin(1, fmax(0, (iy + 0.5 - y) / h))), a);
        }
}
static void stroke(double x0, double y0, double x1, double y1, double w, uint32_t c)
{
    int x, y;
    double dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy;
    for (y = (int)(fmin(y0, y1) - w); y <= fmax(y0, y1) + w; y++)
        for (x = (int)(fmin(x0, x1) - w); x <= fmax(x0, x1) + w; x++) {
            double t = ((x + 0.5 - x0) * dx + (y + 0.5 - y0) * dy) / l, ex, ey;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            ex = x + 0.5 - x0 - t * dx; ey = y + 0.5 - y0 - t * dy;
            blend(x, y, c, w / 2 + 0.5 - sqrt(ex * ex + ey * ey));
        }
}
static void rivet(double x, double y)
{
    double r = 1.7 * s_scale;
    box(x - r, y - r, 2 * r, 2 * r, r, 0, 0xFF24272C, 0xFF8A909A);
}

static void text(int font, uint32_t c, double x, double y, double w, double h, UINT fmt, const WCHAR *t)
{
    RECT r = { S(x), S(y), S(x + w), S(y + h) };
    SelectObject(s_dc, s_f[font]);
    SetTextColor(s_dc, RGB(c >> 16 & 255, c >> 8 & 255, c & 255));
    DrawTextW(s_dc, t, -1, &r, fmt | DT_NOPREFIX);
}

static void fonts(void)
{
    static const struct { const WCHAR *face; int px, weight; } k[6] = {
        { L"Segoe UI", 13, FW_NORMAL }, { L"Segoe UI", 15, FW_NORMAL }, { L"Segoe UI", 14, FW_SEMIBOLD },
        { L"Bahnschrift", 16, FW_SEMIBOLD }, { L"Bahnschrift", 32, FW_BOLD }, { L"Bahnschrift", 60, FW_BOLD } };
    int i, k2;
    for (i = 0; i < 6; i++) {
        HFONT old = s_f[i];
        s_f[i] = CreateFontW(-S(k[i].px), 0, 0, 0, k[i].weight, i == F_TITLE, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, k[i].face);
        for (k2 = 0; i == F_TEXT && k2 < E_N; k2++) if (s_ed[k2].w) SendMessageW(s_ed[k2].w, WM_SETFONT, (WPARAM)s_f[i], TRUE);
        if (old) DeleteObject(old);
    }
}

static void add(int id, int kind, int x, int y, int w, int h, int on, int checked, const WCHAR *t)
{
    button b = { id, kind, x, y, w, h, on, checked, t };
    if (s_n < (int)_countof(s_btn)) s_btn[s_n++] = b;
}
static button *find(int id) { int i; for (i = 0; i < s_n; i++) if (s_btn[i].id == id) return &s_btn[i]; return NULL; }

static WCHAR s_upd_label[60], s_pic_label[5][60];
static void add_edit(int e, int x, int y, int w, int h) { add(B_EDIT0 + e, K_EDIT, x, y, w, h, 1, 0, L""); }
static void add_pictures(int y)                 /* the button, then one chip for each; a click takes it out */
{
    const pics *p = &s_pics[form()];
    int i;
    add(B_ADDPIC, K_STEEL, 40, y, 130, 30, p->n < pics_most(), 0, L"ADD PICTURE");
    for (i = 0; i < p->n; i++) {
        const WCHAR *n = wcsrchr(p->path[i], L'\\');
        swprintf_s(s_pic_label[i], 60, L"\x00D7 %.50s", n ? n + 1 : p->path[i]);
        add(B_PIC0 + i, K_CHIP, 180 + i * 77, y + 1, 72, 28, 1, 0, s_pic_label[i]);
    }
}
static void layout(void)
{
    int i;
    s_n = 0;
    switch (s_page) {
    case P_INSTALL:
        add(B_ISO, K_STEEL, 460, 228, 100, 36, 1, 0, L"CHOOSE");
        add(B_FOLDER, K_STEEL, 460, 316, 100, 36, 1, 0, L"CHANGE");
        add(B_SHORTCUT_OPT, K_CHECK, 40, 384, 210, 24, 1, s_opt_shortcut, L"Create a desktop shortcut");
#ifdef RAW2_HAVE_MOVIECONV
        add(B_MOVIES_OPT, K_CHECK, 280, 384, 280, 24, 1, s_opt_movies, L"Smaller movies (takes longer)");
#endif
        add(B_INSTALL, K_RED, 40, 420, 520, 58, s_iso_ok || s_have_game, 0, s_have_game && code_missing(s_folder) ? L"CONTINUE" : s_have_game ? L"UPDATE" : begun(s_folder) ? L"CONTINUE" : L"INSTALL");
        if (begun(s_folder)) add(B_REMOVE, K_LINK, 40, 532, 150, 20, 1, 0, L"Remove what was copied");
        if (s_upd.newer) {
            swprintf_s(s_upd_label, 60, L"Update this program to version %s first", s_upd.version);
            add(B_UPDATE, K_LINK, 250, 532, 310, 20, 1, 0, s_upd_label);
        }
        break;
    case P_BUSY:
        add(B_CANCEL, K_STEEL, 220, 420, 160, 40, !s_stopping, 0, s_stopping ? L"STOPPING" : L"CANCEL");
        break;
    case P_MAIN:
        add(B_PLAY, K_RED, 40, 214, 520, 84, 1, 0, L"PLAY");
        add(B_REPORT, K_STEEL, 40, 312, 254, 36, 1, 0, L"REPORT A PROBLEM");
        add(B_IDEA, K_STEEL, 306, 312, 254, 36, 1, 0, L"SUGGEST AN IDEA");
        add(B_REPORTS, K_STEEL, 40, 354, 254, 36, 1, 0, L"MY REPORTS");
        add(B_LOGS, K_STEEL, 306, 354, 254, 36, 1, 0, L"OPEN LOG FOLDER");
        add(B_SHORTCUT, K_STEEL, 40, 396, 254, 36, 1, 0, L"CREATE DESKTOP SHORTCUT");
        add(B_REPAIR, K_STEEL, 306, 396, 254, 36, 1, 0, L"REPAIR");
        if (s_upd.newer) add(B_UPDATE, K_RED, 440, 448, 112, 44, 1, 0, L"UPDATE");
        if (!by_other_launcher()) {
            add(B_UPD_OPT, K_CHECK, 40, 508, 260, 20, 1, s_upd_auto, L"Look for updates when this opens");
            add(B_UPD_LOOK, K_LINK, 440, 508, 120, 20, !s_upd_asking, 0, L"Check for updates");
        }
        break;
    case P_REPORT:
        for (i = 0; i < 8; i++) add(B_CAT0 + i, K_CHIP, 40 + i % 4 * 132, 82 + i / 4 * 33, 124, 28, 1, s_cat == i, k_cat[i]);
        add_edit(E_WHAT, 40, 170, 520, 72);
        add_edit(E_BEFORE, 40, 269, 520, 52);
        for (i = 0; i < 4; i++) add(B_OFTEN0 + i, K_CHIP, 172 + i * 98, 327, 94, 28, 1, s_often == i, k_often[i]);
        add_edit(E_CONTACT, 296, 360, 264, 28);
        add_pictures(395);
        add(B_LOGS_OPT, K_CHECK, 40, 432, 300, 22, 1, s_opt_logs, L"Send the logs");
        add(B_SEND, K_RED, 40, 504, 230, 44, s_cat >= 0, 0, s_net ? L"SENDING..." : L"SEND");
        add(B_SAVE, K_STEEL, 282, 504, 170, 44, s_cat >= 0, 0, L"SAVE AS A FILE");
        add(B_BACK, K_STEEL, 464, 504, 96, 44, 1, 0, L"BACK");
        break;
    case P_IDEA:
        add_edit(E_TITLE, 40, 88, 520, 30);
        add_edit(E_IDEA, 40, 150, 520, 192);
        add_edit(E_CONTACT, 296, 360, 264, 28);
        add_pictures(395);
        add(B_SEND, K_RED, 40, 504, 412, 44, 1, 0, s_net ? L"SENDING..." : L"SEND");
        add(B_BACK, K_STEEL, 464, 504, 96, 44, 1, 0, L"BACK");
        break;
    case P_LIST:
        for (i = 0; i < ROWS && s_list_top + i < s_list_n; i++) add(B_ROW0 + i, K_ROW, 40, 72 + i * 62, 520, 56, 1, 0, L"");
        if (s_list_top) add(B_NEWER, K_LINK, 40, 448, 100, 20, 1, 0, L"Newer");
        if (s_list_top + ROWS < s_list_n) add(B_OLDER, K_LINK, 460, 448, 100, 20, 1, 0, L"Older");
        add(B_BACK, K_STEEL, 464, 504, 96, 44, 1, 0, L"BACK");
        break;
    case P_ONE:
        i = one_asks();
        add_edit(E_VIEW, 40, 118, 520, i ? 152 : 372);
        if (i) {
            add_edit(E_ANSWER, 40, 296, 520, 92);
            add_pictures(395);
            add(B_REPLY, K_RED, 40, 504, 200, 44, 1, 0, s_net ? L"SENDING..." : L"SEND ANSWER");
        }
        add(B_FORGET, K_STEEL, i ? 252 : 40, 504, 200, 44, 1, 0, s_sure ? L"REALLY REMOVE?" : L"REMOVE FROM LIST");
        add(B_BACK, K_STEEL, 464, 504, 96, 44, 1, 0, L"BACK");
        break;
    case P_NOTE:
        if (s_note_again) {
            add(B_AGAIN, K_RED, 40, 504, 230, 44, 1, 0, L"TRY AGAIN");
            if (s_form == P_REPORT) add(B_SAVE, K_STEEL, 282, 504, 170, 44, 1, 0, L"SAVE AS A FILE");
            add(B_BACK, K_STEEL, 464, 504, 96, 44, 1, 0, L"BACK");
        } else {
            add(B_BACK, K_RED, 40, 504, 230, 44, 1, 0, L"DONE");
            if (s_form != P_ONE) add(B_REPORTS, K_STEEL, 390, 504, 170, 44, 1, 0, L"MY REPORTS");
        }
        break;
    }
    if (s_net) for (i = 0; i < s_n; i++) s_btn[i].on = 0;
    if (s_focus > 0 && (!find(s_focus) || !find(s_focus)->on)) s_focus = 0;
    for (i = 0; i < E_N; i++) {                 /* (never seen while their parent is hidden) */
        button *b = find(B_EDIT0 + i);
        if (!s_ed[i].w) continue;
        if (b) {
            int h = s_ed[i].lines ? b->h - 12 : 20;
            MoveWindow(s_ed[i].w, S(b->x + 10), S(b->y + (b->h - h) / 2), S(b->w - 14), S(h), FALSE);
            if (s_ed[i].lines) ShowScrollBar(s_ed[i].w, SB_VERT, SendMessageW(s_ed[i].w, EM_GETLINECOUNT, 0, 0) * S(20) > S(h));
        }
        ShowWindow(s_ed[i].w, b ? SW_SHOWNA : SW_HIDE);
    }
}

static void draw_button(const button *b)
{
    double x = S(b->x), y = S(b->y), w = S(b->x + b->w) - x, h = S(b->y + b->h) - y, one = fmax(1, S(1));
    int hot = b->on && s_hot == b->id, down = hot && s_down == b->id;
    if (b->kind == K_RED) {                     /* like the logo's plate: a steel frame with rivets around the red */
        double f = S(7), m = f / 2;
        int i;
        box(x, y, w, h, S(5), 0, b->on ? 0xFFB9BEC7 : 0xFF50545C, b->on ? 0xFF5B606A : 0xFF2E3137);
        for (i = 0; i <= 6; i++) { rivet(x + m + (w - f) * i / 6, y + m); rivet(x + m + (w - f) * i / 6, y + h - m); }
        box(x + f, y + f, w - 2 * f, h - 2 * f, S(2), 0, 0xFF08080A, 0xFF08080A);
        box(x + f + one, y + f + one, w - 2 * (f + one), h - 2 * (f + one), S(1), 0,
            !b->on ? 0xFF1E2025 : down ? C_REDLO : hot ? C_REDHI : 0xFFE02029, !b->on ? 0xFF1E2025 : down ? C_REDLO : hot ? C_RED : 0xFF94090F);
    } else if (b->kind == K_STEEL) {
        box(x, y, w, h, S(4), 0, down ? 0xFF1B1D22 : hot ? 0xFF434853 : 0xFF31353D, down ? 0xFF1B1D22 : hot ? 0xFF2C3038 : 0xFF202329);
        box(x, y, w, h, S(4), one, hot ? 0xFFB0B6C0 : 0xFF565C67, hot ? 0xFF7B818C : C_EDGE);
    } else if (b->kind == K_CHIP) {
        uint32_t c = hot ? 0xFF2A2D34 : C_PANEL, e = hot ? 0xFF7B818C : C_EDGE;
        box(x, y, w, h, S(4), 0, b->checked ? 0xFFB5121A : c, b->checked ? 0xFF8A0B11 : c);
        box(x, y, w, h, S(4), one, b->checked ? C_REDHI : e, b->checked ? C_REDHI : e);
    } else if (b->kind == K_EDIT) {
        box(x, y, w, h, S(3), 0, 0xFF0B0C0F, 0xFF0B0C0F);
        box(x, y, w, h, S(3), one, s_focus == b->id ? 0xFF9BA1AC : C_EDGE, s_focus == b->id ? 0xFF9BA1AC : C_EDGE);
        return;
    } else if (b->kind == K_ROW) {
        int i = s_list_top + b->id - B_ROW0, asks = i < s_list_n && !strcmp(s_list[i].state, "needs_info");
        uint32_t c = hot ? 0xFF24272E : C_PANEL, e = asks ? C_REDHI : hot ? 0xFF7B818C : C_EDGE;
        box(x, y, w, h, S(4), 0, c, c);
        box(x, y, w, h, S(4), one, e, e);
    } else if (b->kind == K_CHECK) {
        double q = S(b->id == B_UPD_OPT ? 16 : 20), cy = y + floor((h - q) / 2);
        uint32_t e = hot ? C_TEXT : b->checked ? C_REDHI : 0xFF6A707B;
        box(x, cy, q, q, S(3), 0, b->checked ? C_RED : C_PANEL, b->checked ? 0xFF9E0C13 : C_PANEL);
        box(x, cy, q, q, S(3), one, e, e);
        if (b->checked) {
            stroke(x + q * 0.24, cy + q * 0.52, x + q * 0.43, cy + q * 0.71, 2.3 * s_scale, 0xFFFFFFFF);
            stroke(x + q * 0.43, cy + q * 0.71, x + q * 0.77, cy + q * 0.30, 2.3 * s_scale, 0xFFFFFFFF);
        }
    }
    if (s_keys && s_focus == b->id) box(x - S(5), y - S(5), w + 2 * S(5), h + 2 * S(5), S(7), fmax(1, S(2)), 0xFFFFFFFF, 0xFFFFFFFF);
}
static void button_text(const button *b)
{
    int hot = b->on && s_hot == b->id;
    if (b->kind == K_EDIT) return;
    if (b->kind == K_ROW) {
        static WCHAR t[600];
        const raw2_ports_receipt *r = &s_list[s_list_top + b->id - B_ROW0];
        wide(r->problem, t, 600);
        text(F_BOLD, C_TEXT, b->x + 12, b->y + 6, b->w - 120, 22, ONE | DT_END_ELLIPSIS, t);
        swprintf_s(t, 600, L"%.10hs", r->received);
        text(F_SMALL, C_DIM, b->x + b->w - 100, b->y + 6, 88, 22, ONE | DT_RIGHT, t);
        one_line(r, t, 600);
        text(F_SMALL, !strcmp(r->state, "needs_info") ? C_REDHI : C_DIM, b->x + 12, b->y + 29, b->w - 24, 20, ONE | DT_END_ELLIPSIS, t);
        return;
    }
    if (b->kind == K_CHIP && b->id >= B_PIC0) { text(F_SMALL, C_TEXT, b->x + 6, b->y, b->w - 12, b->h, ONE | DT_END_ELLIPSIS, b->text); return; }
    if (b->id == B_UPD_OPT) text(F_SMALL, hot ? C_TEXT : C_DIM, b->x + 24, b->y, b->w - 24, b->h, ONE, b->text);
    else if (b->id == B_UPD_LOOK) text(F_SMALL, hot ? C_TEXT : C_DIM, b->x, b->y, b->w, b->h, ONE | DT_RIGHT, b->text);
    else if (b->kind == K_CHECK) text(F_TEXT, C_TEXT, b->x + 28, b->y, b->w - 28, b->h, ONE, b->text);
    else if (b->kind == K_LINK) text(F_SMALL, hot ? C_TEXT : C_DIM, b->x, b->y, b->w, b->h, ONE | DT_CENTER, b->text);
    else text(b->id == B_PLAY ? F_BIG : b->kind == K_CHIP ? F_SMALL : F_BTN, b->on ? 0xFFFFFFFF : 0xFF777C86, b->x, b->y, b->w, b->h, ONE | DT_CENTER, b->text);
}

static void background(void)                    /* dark, a red light behind the logo, a steel bar under it */
{
    static uint32_t *keep;
    static double at;
    static int with = -1;
    int x, y, i, w = s_canvas.w, h = s_canvas.h, logo = s_page >= P_REPORT ? 2 : s_logo.px != NULL, bar = logo == 2 ? 50 : 191;
    if (keep && at == s_scale && with == logo) { memcpy(s_canvas.px, keep, (size_t)w * h * 4); return; }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            double dx = (x - w / 2.0) / s_scale / 340, dy = (y / s_scale - (logo == 2 ? 10 : 92)) / (logo == 2 ? 60 : 150), q = dx * dx + dy * dy, v = q < 1 ? (1 - q) * (1 - q) : 0;
            uint32_t n = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u;     /* a little grain, so that the shade has no steps */
            double g = y < S(bar) && v > 0 ? v * 0.62 + (((n ^ n >> 13) >> 7 & 15) - 7.5) / 1400 : 0;
            s_canvas.px[y * w + x] = mix(C_BG, 0xFFC0101A, g < 0 ? 0 : g);
        }
    box(0, S(bar), w, S(7), 0, 0, 0xFFA7ADB7, 0xFF454951);
    for (i = 0; i < 13; i++) rivet(S(24 + i * 46), S(bar) + S(7) / 2.0);
    if (logo == 1) {
        int lw = S(380);
        pic l = pic_resize(&s_logo, lw, lw * s_logo.h / s_logo.w);
        if (l.px) pic_over(&s_canvas, &l, (w - lw) / 2, S(17));
        pic_free(&l);
    }
    free(keep);
    keep = (uint32_t *)malloc((size_t)w * h * 4);
    if (keep) memcpy(keep, s_canvas.px, (size_t)w * h * 4);
    at = s_scale; with = logo;
}

static void field(double x, double y, double w, double h)       /* something to read or write in */
{
    box(S(x), S(y), S(w), S(h), S(3), 0, 0xFF0B0C0F, 0xFF0B0C0F);
    box(S(x), S(y), S(w), S(h), S(3), fmax(1, S(1)), C_EDGE, C_EDGE);
}

static void time_left(WCHAR *o, int n, uint64_t done, uint64_t total)
{
    double t = (GetTickCount64() - s_since) / 1000.0, left;
    *o = 0;
    if (!total || !done || t < 1.5) return;
    left = t * (double)(total - done) / (double)done;
    if (left < 4) swprintf_s(o, n, L"A few seconds left");
    else if (left < 55) swprintf_s(o, n, L"About %d seconds left", (int)ceil(left / 5) * 5);
    else if (left < 90) swprintf_s(o, n, L"About a minute left");
    else swprintf_s(o, n, L"About %d minutes left", (int)(left / 60 + 0.7));
}

static void form_text(const WCHAR *what_goes)   /* what both forms have: the contact, and below what will go out, or the message */
{
    text(F_BOLD, C_TEXT, 40, 363, 254, 22, ONE, L"How can we reach you? (optional)");
    text(F_SMALL, s_msg[0] ? s_msg_kind == 1 ? C_BAD : s_msg_kind == 2 ? C_GOOD : C_TEXT : C_DIM, 40, 458, 520, 42, DT_WORDBREAK | DT_END_ELLIPSIS,
         s_msg[0] ? s_msg : s_net ? L"Sending... This can take a minute." : what_goes);
}

static void paint(HDC to)
{
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), S(WIN_W), -S(WIN_H), 1, 32 } };
    HDC dc = CreateCompatibleDC(to);
    void *bits = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old;
    WCHAR t[300], u[100], item[128];
    double f = 0;
    uint64_t done, total;
    int i;
    if (!bm) { DeleteDC(dc); return; }
    old = SelectObject(dc, bm);
    s_canvas.px = (uint32_t *)bits; s_canvas.w = S(WIN_W); s_canvas.h = S(WIN_H);
    s_dc = dc;
    SetBkMode(dc, TRANSPARENT);
    EnterCriticalSection(&s_lock);
    done = s_done; total = s_total;
    wcscpy_s(item, 128, s_item);
    LeaveCriticalSection(&s_lock);
    if (total) f = fmin(1, (double)done / (double)total);

    background();
    if (s_page == P_INSTALL) { field(40, 228, 410, 36); field(40, 316, 410, 36); }
    if (s_page == P_MAIN && s_upd.newer) {
        box(S(40), S(440), S(520), S(60), S(4), 0, 0xFF1D1114, 0xFF1D1114);
        box(S(40), S(440), S(520), S(60), S(4), fmax(1, S(1)), 0xFF7E2329, 0xFF7E2329);
    }
    if (s_page == P_BUSY) {
        double x = S(40), y = S(318), w = S(520), h = S(28), q = S(4), fw = floor((w - 2 * q) * f);
        box(x, y, w, h, S(5), 0, 0xFFA7ADB7, 0xFF50555E);
        box(x + q, y + q, w - 2 * q, h - 2 * q, S(2), 0, 0xFF050506, 0xFF131519);
        if (fw >= 2) {
            box(x + q, y + q, fw, h - 2 * q, S(2), 0, C_REDHI, 0xFF9E0C13);
            box(x + q, y + q, fw, (h - 2 * q) / 2, S(2), 0, 0x38FFFFFF, 0x08FFFFFF);
        }
    }
    for (i = 0; i < s_n; i++) draw_button(&s_btn[i]);

    if (s_page >= P_REPORT)
        text(F_BIG, 0xFFF1F3F6, 40, 4, 520, 44, ONE, s_page == P_REPORT ? L"REPORT A PROBLEM" : s_page == P_IDEA ? L"SUGGEST AN IDEA" : s_page == P_NOTE && s_form == P_IDEA ? L"SUGGEST AN IDEA" : s_page == P_NOTE && s_form == P_REPORT ? L"REPORT A PROBLEM" : L"MY REPORTS");
    else if (!s_logo.px) {                           /* no disc yet: the port's own lettering */
        text(F_TITLE, 0xFF000000, 3, 49, WIN_W, 80, ONE | DT_CENTER, NAME);
        text(F_TITLE, 0xFFF1F3F6, 0, 46, WIN_W, 80, ONE | DT_CENTER, NAME);
    }
    switch (s_page) {
    case P_INSTALL:
        text(F_BOLD, C_TEXT, 40, 204, 400, 22, ONE, L"Your disc image (.iso)");
        text(F_TEXT, s_iso[0] ? C_TEXT : C_DIM, 52, 228, 388, 36, ONE | DT_PATH_ELLIPSIS, s_iso[0] ? s_iso : L"Choose it, or drop it here");
        text(F_SMALL, !s_iso[0] ? C_DIM : s_iso_ok ? C_GOOD : C_BAD, 40, 265, 520, 20, ONE | DT_END_ELLIPSIS,
             s_iso[0] ? s_iso_said : s_have_game ? L"Not needed: the game's files are there." : L"Your own copy, European or American. It is only read, never changed.");
        text(F_BOLD, C_TEXT, 40, 292, 400, 22, ONE, L"Where to put the game");
        text(F_TEXT, C_TEXT, 52, 316, 388, 36, ONE | DT_PATH_ELLIPSIS, s_folder);
        swprintf_s(t, 300, L"Needs 2.1 GB. This drive has %.0f GB free.", floor((double)raw2_disc_room(s_folder) / 1e9));
        text(F_SMALL, raw2_disc_room(s_folder) < 2150000000ull && !s_have_game ? C_BAD : C_DIM, 40, 353, 520, 20, ONE, t);
        break;
    case P_BUSY:
        EnterCriticalSection(&s_lock);
        wcscpy_s(t, 300, s_what);
        LeaveCriticalSection(&s_lock);
        text(F_BTN, C_TEXT, 40, 280, 400, 30, ONE, t);
        text(F_SMALL, C_DIM, 40, 352, 310, 22, ONE | DT_END_ELLIPSIS, item);
        if (total) {
            swprintf_s(t, 300, L"%d %%", (int)(f * 100));
            text(F_BIG, 0xFFFFFFFF, 440, 270, 120, 42, ONE | DT_RIGHT, t);
            time_left(u, 100, done, total);
            text(F_SMALL, C_TEXT, 360, 352, 200, 22, ONE | DT_RIGHT, u);
            if (total > 1000000) {              /* bytes, not movies */
                swprintf_s(t, 300, total >= 1000000000 ? L"%.2f of %.2f GB" : L"%.0f of %.0f MB", done / (total >= 1000000000 ? 1e9 : 1e6), total / (total >= 1000000000 ? 1e9 : 1e6));
                text(F_SMALL, C_DIM, 40, 374, 310, 22, ONE, t);
            }
        }
        break;
    case P_MAIN:
        text(F_SMALL, 0xFF777C86, 40, 532, 400, 20, ONE | DT_PATH_ELLIPSIS, s_folder);
        if (s_upd.newer && !s_msg[0]) {
            swprintf_s(t, 300, L"Version %s is out", s_upd.version);
            text(F_BOLD, C_TEXT, 52, 444, 376, 18, ONE, t);
            text(F_SMALL, C_DIM, 52, 461, 376, 38, DT_WORDBREAK | DT_END_ELLIPSIS, s_upd.notes);
        }
        swprintf_s(t, 300, L"Version %s", s_version);
        text(F_SMALL, 0xFF777C86, 440, 532, 120, 20, ONE | DT_RIGHT, t);
        break;
    case P_REPORT:
        text(F_BOLD, C_TEXT, 40, 59, 520, 22, ONE, L"What is the problem with?");
        text(F_BOLD, C_TEXT, 40, 147, 520, 22, ONE, L"What happened?");
        text(F_BOLD, C_TEXT, 40, 246, 520, 22, ONE, L"What did you do just before? (optional)");
        text(F_BOLD, C_TEXT, 40, 330, 130, 22, ONE, L"How often?");
        form_text(s_opt_logs ? L"Sent when you press SEND, not before: your words, pictures, this PC's description, the settings and the newest logs (with the game's folder path). Never your saves."
                             : L"SEND sends only your words, your pictures and the versions of the game and of Windows. Nothing is sent before you press SEND.");
        break;
    case P_IDEA:
        text(F_BOLD, C_TEXT, 40, 64, 520, 22, ONE, L"Your idea in a few words");
        text(F_BOLD, C_TEXT, 40, 126, 520, 22, ONE, L"What should it do?");
        form_text(L"SEND sends only your words, your pictures and the versions of the game and of Windows. Nothing is sent before you press SEND.");
        break;
    case P_LIST:
        if (!s_list_n) text(F_TEXT, C_DIM, 40, 200, 520, 60, DT_CENTER | DT_WORDBREAK, L"Nothing yet. What you send with Report a Problem and Suggest an Idea is listed here, with our answers.");
        if (s_list_n > ROWS) {
            swprintf_s(t, 300, L"%d to %d of %d", s_list_top + 1, s_list_top + ROWS < s_list_n ? s_list_top + ROWS : s_list_n, s_list_n);
            text(F_SMALL, C_DIM, 200, 448, 200, 20, ONE | DT_CENTER, t);
        }
        if (s_looking && !s_msg[0]) text(F_SMALL, C_DIM, 40, 504, 400, 44, ONE, L"Looking for answers...");
        if (s_msg[0]) text(F_SMALL, s_msg_kind == 1 ? C_BAD : C_TEXT, 40, 474, 412, 74, DT_WORDBREAK | DT_END_ELLIPSIS, s_msg);
        break;
    case P_ONE:
        if (s_one < 0) break;
        wide(s_list[s_one].problem, t, 300);
        text(F_BOLD, C_TEXT, 40, 66, 520, 22, ONE | DT_END_ELLIPSIS, t);
        swprintf_s(t, 300, L"%s%s%.10hs", s_list[s_one].suggestion ? L"Your idea" : L"Your report", s_list[s_one].received[0] ? L", sent " : L"", s_list[s_one].received);
        text(F_SMALL, C_DIM, 40, 90, 520, 20, ONE, t);
        if (one_asks()) {
            text(F_BOLD, C_TEXT, 40, 274, 520, 22, ONE, L"Your answer");
            text(F_SMALL, s_msg[0] && s_msg_kind == 1 ? C_BAD : C_DIM, 40, 440, 520, 54, DT_WORDBREAK | DT_END_ELLIPSIS,
                 s_msg[0] ? s_msg : s_net ? L"Sending... This can take a minute." : L"SEND ANSWER sends your words and the pictures you chose, nothing else.");
        } else if (s_msg[0]) text(F_SMALL, C_BAD, 40, 484, 520, 20, ONE | DT_END_ELLIPSIS, s_msg);
        break;
    case P_NOTE:
        text(F_BTN, s_note_kind == 1 ? C_BAD : s_note_kind == 2 ? C_GOOD : C_TEXT, 40, 90, 520, 30, ONE, s_note_title);
        text(F_TEXT, C_TEXT, 40, 130, 520, 280, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL, s_note_text);
        text(F_SMALL, s_msg[0] && s_msg_kind == 1 ? C_BAD : s_msg[0] ? C_GOOD : C_DIM, 40, 440, 520, 54, DT_WORDBREAK | DT_END_ELLIPSIS,
             s_msg[0] ? s_msg : s_note_again ? L"What you wrote is still there: try again, or go back to change it." : L"");
        break;
    }
    for (i = 0; i < s_n; i++) button_text(&s_btn[i]);
    if (s_msg[0] && s_page == P_MAIN && s_upd.newer)        /* beside UPDATE */
        text(F_SMALL, s_msg_kind == 1 ? C_BAD : s_msg_kind == 2 ? C_GOOD : C_TEXT, 52, 444, 376, 54, DT_WORDBREAK | DT_END_ELLIPSIS, s_msg);
    else if (s_msg[0] && s_page != P_BUSY && s_page < P_REPORT)
        text(F_TEXT, s_msg_kind == 1 ? C_BAD : s_msg_kind == 2 ? C_GOOD : C_TEXT, 40, s_page == P_MAIN ? 446 : 486, 520, 46,
             DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS, s_msg);
    GdiFlush();
    BitBlt(to, 0, 0, S(WIN_W), S(WIN_H), dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
    s_canvas.px = NULL;
}
