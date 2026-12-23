/* Part of raw2_launcher.c: tests without showing anything.
 *
 * --steps <file>: one step a line ('#': a remark). Mouse and keys go through the hidden window's own messages.
 *   iso <file> | folder <dir>                what the two dialogs and a drop do
 *   click <button> | key TAB|BACKTAB|ENTER|SPACE|ESC | type <box> <text> | fill <box> <n> | picture <file>
 *   waitnet                                  until what is being sent or looked for has an answer
 *   wait                                     until the work is done
 *   waitlook                                 until the look for updates is answered
 *   waitpct <n>                              until the work is that far
 *   close                                    the window's X
 *   sleep <ms> | scale <percent> | capture <file.png> | show
 *   expect update <version>|none | expect version <installed>
 *   expect page install|busy|main|report|idea|list|one|note | expect <box> <part>|empty | expect note <part> | expect text <part of a message> | expect button <name> on|off
 * RAW2_LAUNCHER_ROOM=<MB>: how much room the drive is said to have.
 * RAW2_LAUNCHER_DESKTOP=<folder> is where a test's shortcut goes (without it none is made). */
static const struct { int id; const char *name; } k_names[] = {
    { B_ISO, "iso" }, { B_FOLDER, "folder" }, { B_SHORTCUT_OPT, "opt_shortcut" }, { B_MOVIES_OPT, "opt_movies" }, { B_INSTALL, "install" },
    { B_REMOVE, "remove" }, { B_CANCEL, "cancel" }, { B_PLAY, "play" }, { B_SHORTCUT, "shortcut" }, { B_LOGS, "logs" },
    { B_REPORT, "report" }, { B_REPAIR, "repair" }, { B_SEND, "send" }, { B_BACK, "back" }, { B_UPDATE, "update" }, { B_UPD_LOOK, "look" }, { B_UPD_OPT, "opt_updates" }, { B_IDEA, "idea" }, { B_REPORTS, "reports" }, { B_SAVE, "save" },
    { B_LOGS_OPT, "opt_logs" }, { B_ADDPIC, "addpic" }, { B_AGAIN, "again" }, { B_REPLY, "reply" }, { B_FORGET, "forget" }, { B_NEWER, "newer" }, { B_OLDER, "older" },
    { B_OFTEN0, "often0" }, { B_OFTEN0 + 1, "often1" }, { B_OFTEN0 + 3, "often3" }, { B_PIC0, "pic0" }, { B_PIC0 + 1, "pic1" }, { B_ROW0, "row0" }, { B_ROW0 + 1, "row1" }, { B_ROW0 + 2, "row2" },
    { B_CAT0, "cat0" }, { B_CAT0 + 1, "cat1" },
    { B_CAT0 + 2, "cat2" }, { B_CAT0 + 3, "cat3" }, { B_CAT0 + 4, "cat4" }, { B_CAT0 + 5, "cat5" }, { B_CAT0 + 6, "cat6" }, { B_CAT0 + 7, "cat7" } };
static const char *const k_pages[] = { "install", "busy", "main", "report", "idea", "list", "one", "note" };
static const char *const k_edits[E_N] = { "what", "before", "contact", "title", "idea", "answer", "view" };

static button *named(const char *name)
{
    int i;
    for (i = 0; i < (int)_countof(k_names); i++) if (!strcmp(k_names[i].name, name)) return find(k_names[i].id);
    return NULL;
}

static int capture(const WCHAR *file)           /* the window's picture, drawn into memory */
{
    int w = S(WIN_W), h = S(WIN_H), ok, i;
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32 } };
    HDC dc = CreateCompatibleDC(NULL);
    void *bits = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(dc, bm);
    pic p;
    paint(dc);
    for (i = 0; i < E_N; i++) {
        button *b = find(B_EDIT0 + i);
        RECT r;
        if (!b) continue;
        GetWindowRect(s_ed[i].w, &r);
        MapWindowPoints(NULL, s_wnd, (POINT *)&r, 2);
        SetViewportOrgEx(dc, r.left, r.top, NULL);
        SendMessageW(s_ed[i].w, WM_PRINT, (WPARAM)dc, PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
        SetViewportOrgEx(dc, 0, 0, NULL);
    }
    GdiFlush();
    p.px = (uint32_t *)bits; p.w = w; p.h = h;
    ok = pic_save_png(&p, file);
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
    return ok;
}

static int capture_page(const WCHAR *page, const WCHAR *file)
{
    s_msg[0] = 0;
    if (!_wcsicmp(page, L"busy")) {
        phase(L"Copying the game from your disc");
        s_total = 1622900000; s_done = s_total * 62 / 100; s_since = GetTickCount64() - 9000;
        wcscpy_s(s_item, 128, L"TexCharacter1.fpk");
        s_page = P_BUSY;
    } else if (!_wcsicmp(page, L"main")) s_page = P_MAIN;
    else if (!_wcsicmp(page, L"report")) {
        s_page = P_REPORT;
        s_cat = 1;
        s_often = 1;
        SetWindowTextW(s_ed[E_WHAT].w, L"The ring ropes flicker when the camera turns.\r\nIt began in the second match.");
        SetWindowTextW(s_ed[E_BEFORE].w, L"I changed the anti-aliasing in Options.");
    } else if (!_wcsicmp(page, L"idea")) {
        s_page = P_IDEA;
        SetWindowTextW(s_ed[E_TITLE].w, L"More arenas");
        SetWindowTextW(s_ed[E_IDEA].w, L"Let us choose the arena for every match.");
    } else {
        s_page = P_INSTALL;
        if (!_wcsicmp(page, L"error")) { WCHAR t[400]; say(1, L"%s", sentence(RAW2_DISC_FULL, NULL, NULL, t, 400)); }
    }
    layout();
    return capture(file);
}

static void pump(void) { MSG m; while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } }

static int step(char *l)
{
    WCHAR w[600];
    char *a = strchr(l, ' ');
    button *b;
    int i;
    if (a) while (*a == ' ') *a++ = 0; else a = l + strlen(l);
    MultiByteToWideChar(CP_UTF8, 0, a, -1, w, 600);
    if (!strcmp(l, "iso")) { set_iso(w); refresh(); }
    else if (!strcmp(l, "folder")) { set_folder(w); refresh(); }
    else if (!strcmp(l, "picture")) { add_picture(w); refresh(); }
    else if (!strcmp(l, "waitnet")) while (s_net || s_looking) { pump(); Sleep(5); }
    else if (!strcmp(l, "click")) {
        LPARAM at;
        if (!(b = named(a)) || !b->on) return 0;
        at = MAKELPARAM(S(b->x + b->w / 2), S(b->y + b->h / 2));
        SendMessageW(s_wnd, WM_MOUSEMOVE, 0, at);
        SendMessageW(s_wnd, WM_LBUTTONDOWN, MK_LBUTTON, at);
        SendMessageW(s_wnd, WM_LBUTTONUP, 0, at);
    } else if (!strcmp(l, "key")) {
        if (!strcmp(a, "BACKTAB")) next_focus(-1);
        else SendMessageW(s_wnd, WM_KEYDOWN, !strcmp(a, "TAB") ? VK_TAB : !strcmp(a, "ENTER") ? VK_RETURN : !strcmp(a, "SPACE") ? VK_SPACE : VK_ESCAPE, 0);
    } else if (!strcmp(l, "type")) {            /* as keys, so that the box's own limits count; "|" is Enter */
        WCHAR *t = wcschr(w, L' ');
        char *v = strchr(a, ' ');
        if (!v) return 0;
        *v = 0;
        for (i = 0; i < E_N && strcmp(k_edits[i], a); i++) {}
        if (i == E_N || !find(B_EDIT0 + i)) return 0;
        while (*++t) SendMessageW(s_ed[i].w, WM_CHAR, *t == L'|' ? VK_RETURN : *t, 0);
    } else if (!strcmp(l, "fill")) {            /* <box> <n>: n letters */
        char *v = strchr(a, ' ');
        WCHAR *t;
        int n = v ? atoi(v + 1) : 0;
        if (!v || (t = (WCHAR *)calloc((size_t)n + 1, 2)) == NULL) return 0;
        *v = 0;
        for (i = 0; i < n; i++) t[i] = i % 9 == 8 ? L' ' : (WCHAR)(L'a' + i % 26);
        for (i = 0; i < E_N && strcmp(k_edits[i], a); i++) {}
        if (i < E_N) SetWindowTextW(s_ed[i].w, t);
        free(t);
        refresh();
    }
    else if (!strcmp(l, "scale")) { s_scale = atof(a) / 100; fonts(); refresh(); }
    else if (!strcmp(l, "capture")) return capture(w);
    else if (!strcmp(l, "sleep")) Sleep((DWORD)atoi(a));
    else if (!strcmp(l, "wait")) while (s_page == P_BUSY) { pump(); Sleep(10); }
    else if (!strcmp(l, "close")) { SendMessageW(s_wnd, WM_CLOSE, 0, 0); while (s_working || s_page == P_BUSY) { pump(); Sleep(5); } }
    else if (!strcmp(l, "waitlook")) while (s_upd_asking) { pump(); Sleep(5); }
    else if (!strcmp(l, "waitpct")) while (s_page == P_BUSY && (!s_total || s_done * 100 / s_total < (uint64_t)atoi(a))) { pump(); Sleep(1); }
    else if (!strcmp(l, "show")) out(L"      page %hs, focus %d, message: %s | iso: %s (%s) | folder: %s\n", k_pages[s_page], s_focus, s_msg, s_iso, s_iso_said, s_folder);
    else if (!strcmp(l, "expect")) {
        char *v = strchr(a, ' ');
        if (!v) return 0;
        *v++ = 0;
        if (!strcmp(a, "page")) return !strcmp(v, k_pages[s_page]);
        for (i = 0; i < E_N; i++) if (!strcmp(a, k_edits[i])) { WCHAR *t = edit_text(i); int yes = !strcmp(v, "empty") ? !*t : wcsstr(t, w + (v - a)) != NULL; free(t); return yes; }
        if (!strcmp(a, "note")) return wcsstr(s_note_text, w + 5) || wcsstr(s_note_title, w + 5);
        if (!strcmp(a, "text")) return wcsstr(s_msg, w + 5) || wcsstr(s_iso_said, w + 5);
        if (!strcmp(a, "update")) return !strcmp(v, "none") ? !s_upd.newer : s_upd.newer && !wcscmp(s_upd.version, w + 7);
        if (!strcmp(a, "version")) return !wcscmp(s_version, w + 8);
        if (!strcmp(a, "button")) {
            char *on = strchr(v, ' ');
            if (!on) return 0;
            *on++ = 0;
            b = named(v);
            return (b && b->on) == !strcmp(on, "on");
        }
        return 0;
    } else return 0;
    pump();
    return 1;
}

static int run_steps(const WCHAR *file)
{
    char l[1000], keep[1000];
    FILE *f = NULL;
    int bad = 0;
    if (_wfopen_s(&f, file, L"rb") || !f) return 1;
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        if (!l[0] || l[0] == '#') continue;
        strcpy_s(keep, sizeof keep, l);
        if (step(l)) { printf("ok    %s\n", keep); fflush(stdout); }
        else { printf("FAIL  %s", keep); out(L"      (page %hs: %s)\n", k_pages[s_page], s_msg); bad++; }
    }
    fclose(f);
    while (s_working) Sleep(20);
    return bad != 0;
}
