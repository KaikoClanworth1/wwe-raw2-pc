/* Part of raw2_launcher.c: the pages Report a Problem, Suggest an Idea and My Reports (docs/ports.md, docs/launcher.md).
 * raw2_ports.c does the sending. Nothing goes out but by SEND, SEND ANSWER and, for the state of what was sent, opening
 * My Reports. Each call runs on a thread with its own copy of the words; the page stays, and keeps the player's text until it
 * has arrived. The secret of a receipt is never drawn, printed or logged. */
#include "raw2_ports.h"

enum { NET_SEND = 1, NET_LOOK, NET_REPLY };
#define LIST_MAX 100                            /* (what one question to the server can hold) */
#define ROWS 6

static char *u8(const WCHAR *w)                 /* free() */
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = (char *)calloc(1, (size_t)n + 1);
    if (s) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}
static WCHAR *edit_text(int e)                  /* free() */
{
    int n = GetWindowTextLengthW(s_ed[e].w);
    WCHAR *w = (WCHAR *)calloc((size_t)n + 1, sizeof *w);
    if (w) GetWindowTextW(s_ed[e].w, w, n + 1);
    return w;
}
static char *edit_u8(int e) { WCHAR *w = edit_text(e); char *s = w ? u8(w) : NULL; free(w); return s; }
static int edit_blank(int e) { WCHAR *w = edit_text(e); int b = !w || !w[wcsspn(w, L" \t\r\n")]; free(w); return b; }
static void wide(const char *s, WCHAR *o, int n) { o[0] = 0; if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, o, n)) o[n - 1] = 0; }
static void show_text(const WCHAR *t)           /* into the box that only shows; '\n' as the box wants it */
{
    WCHAR *o = (WCHAR *)malloc((2 * wcslen(t) + 1) * sizeof *o), *p = o;
    if (!o) return;
    for (; *t; t++) { if (*t == L'\n') *p++ = L'\r'; if (*t != L'\r') *p++ = *t; }
    *p = 0;
    SetWindowTextW(s_ed[E_VIEW].w, o);
    free(o);
}

/* ---- the pictures the player chose, for each of the three forms ---- */
static int form(void) { return s_page == P_IDEA ? 1 : s_page == P_ONE ? 2 : 0; }
static int pics_most(void) { return form() == 2 ? RAW2_PORTS_REPLY_IMAGES : RAW2_PORTS_IMAGES; }
static void add_picture(const WCHAR *path)
{
    pics *p = &s_pics[form()];
    const WCHAR *dot = wcsrchr(path, L'.');
    WIN32_FILE_ATTRIBUTE_DATA a;
    int i;
    for (i = 0; i < p->n; i++) if (!_wcsicmp(p->path[i], path)) return;
    if (!dot || (_wcsicmp(dot, L".png") && _wcsicmp(dot, L".jpg") && _wcsicmp(dot, L".jpeg") && _wcsicmp(dot, L".webp"))) { say(1, L"Pictures must be PNG, JPEG or WebP files."); return; }
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a)) { say(1, L"That picture could not be read."); return; }
    if (a.nFileSizeHigh || a.nFileSizeLow > 5u << 20) { say(1, L"That picture is larger than 5 MB. Choose a smaller one."); return; }
    if (p->n >= pics_most()) { say(1, pics_most() == 3 ? L"Three pictures at most. Click one to take it out." : L"Five pictures at most. Click one to take it out."); return; }
    if (wcslen(path) >= MAX_PATH) return;
    wcscpy_s(p->path[p->n++], MAX_PATH, path);
    s_msg[0] = 0;
}
static void pick_pictures(void)
{
    static WCHAR b[8 * MAX_PATH];               /* the folder, then the names, each with its 0 */
    WCHAR path[MAX_PATH], *n;
    OPENFILENAMEW o;
    memset(&o, 0, sizeof o);
    b[0] = 0;
    o.lStructSize = sizeof o;
    o.hwndOwner = s_wnd;
    o.lpstrFilter = L"Pictures (*.png, *.jpg, *.webp)\0*.png;*.jpg;*.jpeg;*.webp\0";
    o.lpstrFile = b;
    o.nMaxFile = _countof(b);
    o.lpstrTitle = L"Choose pictures to send";
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (s_hidden || !GetOpenFileNameW(&o)) return;
    n = b + wcslen(b) + 1;
    if (!*n) add_picture(b);
    else for (; *n; n += wcslen(n) + 1) if (*join(path, b, n)) add_picture(path);
}

/* ---- the calls, each on a thread ---- */
typedef struct {
    int kind, n, images;
    char *folder, *problem, *what, *before, *contact, *image[RAW2_PORTS_IMAGES];
    const char *often;
    int suggestion, logs;
    raw2_ports_receipt *list;                   /* LOOK: all; REPLY: the one */
    raw2_ports_answer a;
} net_job;
static raw2_ports_receipt s_list[LIST_MAX];
static int  s_list_n, s_list_top, s_one = -1;
static char s_one_id[40];

static void net_free(net_job *j)
{
    int i;
    free(j->folder); free(j->problem); free(j->what); free(j->before); free(j->contact);
    for (i = 0; i < j->images; i++) free(j->image[i]);
    if (j->list) { SecureZeroMemory(j->list, (size_t)j->n * sizeof *j->list); free(j->list); }
    free(j);
}
static DWORD WINAPI net_thread(LPVOID p)
{
    net_job *j = (net_job *)p;
    if (j->kind == NET_SEND) {
        raw2_ports_report r;
        int i;
        memset(&r, 0, sizeof r);
        r.folder = j->folder; r.app = "launcher"; r.suggestion = j->suggestion;
        r.problem = j->problem; r.happens = j->often; r.what = j->what; r.before = j->before; r.contact = j->contact;
        r.logs = j->logs; r.images = j->images;
        for (i = 0; i < j->images; i++) r.image[i] = j->image[i];
        raw2_ports_send(&r, &j->a);
    } else if (j->kind == NET_LOOK) raw2_ports_refresh(j->list, j->n, &j->a);
    else raw2_ports_reply(j->list, j->what, (const char *const *)j->image, j->images, &j->a);
    PostMessageW(s_wnd, WM_APP + 2, 0, (LPARAM)j);
    return 0;
}
static net_job *net_new(int kind, int f)        /* with the pictures of form f (-1: none) */
{
    net_job *j = (net_job *)calloc(1, sizeof *j);
    int i;
    if (!j) return NULL;
    j->kind = kind;
    j->folder = u8(s_folder);
    if (f >= 0) for (i = 0; i < s_pics[f].n; i++) if ((j->image[j->images] = u8(s_pics[f].path[i])) != NULL) j->images++;
    return j;
}
static void net_go(net_job *j)
{
    HANDLE h;
    if (j->kind == NET_LOOK) s_looking = 1;
    else { s_net = j->kind; s_net_close = 0; edits_locked(1); }
    h = CreateThread(NULL, 0, net_thread, j, 0, NULL);
    if (h) { CloseHandle(h); return; }
    s_net = s_looking = 0;
    edits_locked(0);
    net_free(j);
    say(1, L"Windows has no room for this just now. Please try again.");
}

static void send_form(void)
{
    net_job *j;
    if (s_net) return;
    if (s_page == P_REPORT && edit_blank(E_WHAT)) { say(1, L"Write what happened first."); return; }
    if (s_page == P_IDEA && (edit_blank(E_TITLE) || edit_blank(E_IDEA))) { say(1, edit_blank(E_TITLE) ? L"Give your idea a title first." : L"Describe your idea first."); return; }
    if ((j = net_new(NET_SEND, form())) == NULL) return;
    j->suggestion = s_page == P_IDEA;
    j->contact = edit_u8(E_CONTACT);
    if (j->suggestion) { j->problem = edit_u8(E_TITLE); j->what = edit_u8(E_IDEA); }
    else {
        j->problem = u8(k_cat[s_cat]);
        j->what = edit_u8(E_WHAT); j->before = edit_u8(E_BEFORE);
        j->often = s_often < 0 ? NULL : k_often_sent[s_often];
        j->logs = s_opt_logs;
    }
    s_msg[0] = 0;
    s_form = s_page;
    net_go(j);
}
static void send_reply(void)
{
    net_job *j;
    if (s_net || s_one < 0) return;
    if (edit_blank(E_ANSWER)) { say(1, L"Write your answer first."); return; }
    if ((j = net_new(NET_REPLY, 2)) == NULL) return;
    j->what = edit_u8(E_ANSWER);
    if ((j->list = (raw2_ports_receipt *)malloc(sizeof *j->list)) == NULL) { net_free(j); return; }
    *j->list = s_list[s_one];
    j->n = 1;
    s_msg[0] = 0;
    s_form = s_page;
    net_go(j);
}
static void look_at_reports(void)               /* My Reports was opened */
{
    net_job *j;
    char *f = u8(s_folder);
    s_list_n = f ? raw2_ports_list(f, s_list, LIST_MAX) : 0;
    free(f);
    s_list_top = 0;
    s_one = -1;
    if (!s_list_n || s_looking || (j = net_new(NET_LOOK, -1)) == NULL) return;
    if ((j->list = (raw2_ports_receipt *)malloc((size_t)s_list_n * sizeof *j->list)) == NULL) { net_free(j); return; }
    memcpy(j->list, s_list, (size_t)s_list_n * sizeof *j->list);
    j->n = s_list_n;
    net_go(j);
}

/* ---- one receipt ---- */
static void state_wide(const raw2_ports_receipt *r, WCHAR *o, int n) { static char t[5000]; wide(raw2_ports_state_text(r, t, sizeof t), o, n); }
static void one_line(const raw2_ports_receipt *r, WCHAR *o, int n) { WCHAR *p; state_wide(r, o, n); for (p = o; *p; p++) if (*p < 32) *p = L' '; }
static int one_asks(void) { return s_one >= 0 && !strcmp(s_list[s_one].state, "needs_info"); }
static void show_one(int i)
{
    static WCHAR t[5000];
    s_one = i;
    s_sure = 0;
    strcpy_s(s_one_id, sizeof s_one_id, s_list[i].id);
    state_wide(&s_list[i], t, 5000);
    show_text(t);
}
static void open_one(int i)
{
    if (i < 0 || i >= s_list_n) return;
    if (strcmp(s_one_id, s_list[i].id)) { SetWindowTextW(s_ed[E_ANSWER].w, L""); s_pics[2].n = 0; }     /* (a half-written answer is for its own report) */
    show_one(i);
    s_msg[0] = 0;
    go(P_ONE);
}
static void forget_one(void)
{
    char *f;
    int ok;
    if (s_one < 0) return;
    if (!s_sure) { s_sure = 1; return; }
    f = u8(s_folder);
    ok = f && raw2_ports_forget(f, s_list[s_one].id);
    free(f);
    s_sure = 0;
    if (!ok) { say(1, L"The list could not be changed. Is sent_reports.txt open in another program?"); return; }
    memmove(&s_list[s_one], &s_list[s_one + 1], (size_t)(s_list_n - s_one - 1) * sizeof *s_list);
    s_list_n--;
    if (s_list_top >= s_list_n) s_list_top = s_list_top >= ROWS ? s_list_top - ROWS : 0;
    s_one = -1;
    go(P_LIST);
}

/* ---- what came back, on a page of its own: the server's sentence may be long ---- */
static void tell_player(const WCHAR *title, int kind, const WCHAR *t) { wcscpy_s(s_note_title, 80, title); s_note_kind = kind; wcsncpy_s(s_note_text, 1000, t, _TRUNCATE); }

static void net_ended(net_job *j)
{
    WCHAR t[1000], e[420];
    int i, k;
    wide(j->a.error, e, 420);
    if (j->kind == NET_LOOK) {
        s_looking = 0;
        for (i = 0; i < s_list_n; i++)          /* (the list may be shorter by now) */
            for (k = 0; k < j->n; k++) if (!strcmp(s_list[i].id, j->list[k].id)) s_list[i] = j->list[k];
        if (s_page == P_LIST) { if (!j->a.ok) say(1, L"%s", e); }
        else if (s_page == P_ONE && s_one >= 0) show_one(s_one);
        net_free(j);
        return;
    }
    s_net = 0;
    edits_locked(0);
    note(s_folder, j->a.ok ? L"%s sent" : L"%s not sent: %hs, HTTP %d", j->kind == NET_REPLY ? L"answer" : j->suggestion ? L"idea" : L"report", j->a.code, j->a.status);
    if (j->a.ok) {
        if (j->kind == NET_REPLY) {
            SetWindowTextW(s_ed[E_ANSWER].w, L"");
            s_pics[2].n = 0;
            tell_player(L"Your answer was sent", 2, L"Thank you! You can see what becomes of it in My Reports.");
        } else {
            wcscpy_s(t, 1000, j->suggestion ? L"Thank you for your idea!" : L"Thank you for your report!");
            if (j->a.seen_before > 0 && !j->suggestion)
                swprintf_s(t + wcslen(t), 1000 - wcslen(t), j->a.seen_before == 1 ? L" One other report was about the same problem." : L" %d other reports were about the same problem.", j->a.seen_before);
            wcscat_s(t, 1000, j->a.receipt_lost ? L"\n\nIt has arrived, but the launcher could not write down its receipt, so the answer to it cannot be shown here. Please do not send it again."
                                                : L"\n\nLook in My Reports for the answer. If we have a question, you will find it there.");
            tell_player(j->suggestion ? L"Your idea was sent" : L"Your report was sent", j->a.receipt_lost ? 0 : 2, t);
            if (j->suggestion) { SetWindowTextW(s_ed[E_TITLE].w, L""); SetWindowTextW(s_ed[E_IDEA].w, L""); s_pics[1].n = 0; }
            else { SetWindowTextW(s_ed[E_WHAT].w, L""); SetWindowTextW(s_ed[E_BEFORE].w, L""); s_pics[0].n = 0; s_cat = s_often = -1; }
        }
    } else tell_player(j->kind == NET_REPLY ? L"Your answer was not sent" : j->suggestion ? L"Your idea was not sent" : L"Your report was not sent", 1, e);
    s_note_again = !j->a.ok;
    s_msg[0] = 0;
    net_free(j);
    go(P_NOTE);
    if (!s_hidden && GetForegroundWindow() != s_wnd) FlashWindow(s_wnd, TRUE);
}

static void save_report(void)                   /* the second way: one file, which the player sends by hand */
{
#ifdef RAW2_HAVE_REPORTZIP
    WCHAR zip[MAX_PATH], a[MAX_PATH + 20];
    char *dir = u8(s_folder), *cat = u8(k_cat[s_cat]), *what = edit_u8(E_WHAT), *before = edit_u8(E_BEFORE), *contact = edit_u8(E_CONTACT), *all, z[MAX_PATH * 3] = "";
    size_t n = 200 + (what ? strlen(what) : 0) + (before ? strlen(before) : 0) + (contact ? strlen(contact) : 0);
    int ok = 0;
    all = (char *)malloc(n);
    if (all && dir && cat && what && before && contact) {
        sprintf_s(all, n, "%s", what);
        if (*before) sprintf_s(all + strlen(all), n - strlen(all), "\r\n\r\nJust before: %s", before);
        if (s_often >= 0) sprintf_s(all + strlen(all), n - strlen(all), "\r\n\r\nHow often: %s", k_often_sent[s_often]);
        if (*contact) sprintf_s(all + strlen(all), n - strlen(all), "\r\n\r\nContact: %s", contact);
        ok = raw2_reportzip_make(dir, cat, all, z, sizeof z) && MultiByteToWideChar(CP_UTF8, 0, z, -1, zip, MAX_PATH) && is_file(zip);
    }
    free(all); free(dir); free(cat); free(what); free(before); free(contact);
    if (ok) {
        swprintf_s(a, MAX_PATH + 20, L"/select,\"%s\"", zip);
        explorer(a);
        swprintf_s(a, MAX_PATH + 20, L"%s", wcsrchr(zip, L'\\') ? wcsrchr(zip, L'\\') + 1 : zip);
        say(2, L"Saved, and marked in the folder window: %s. Nothing was sent.%s", a, s_pics[0].n ? L" Your pictures are not in it." : L"");
        return;
    }
#endif
    say(1, L"The file could not be made. Open the log folder and send the files in it.");
}
