/* WWE RAW 2 Launcher.exe - one small window: install the game from the player's own disc image, play it,
 * make a desktop shortcut, open the logs, report a problem, repair.   (docs/launcher.md)
 *
 * Drawn by hand (raw2_launcher_draw.inc), so that it looks like the game and scales cleanly; the only real
 * controls are the text boxes. The game's options are in the game, not here. Nothing of the game
 * is built in: the logo and the icon are read from the player's disc.
 *
 * Without a window (exit codes: raw2_disc.h, and 8 the game is running, 10 the program files are not there):
 *   --install <image> --to <folder> [--movies] [--shortcut]   progress on stdout
 *   --check <folder>                   every file of the disc by content
 *   --capture <page> <file.png> [--scale 150] [--iso <image>] [--folder <folder>]
 *                                      pages: install busy main report idea error
 *   --prepare --to <folder> [--game=<iso>]               RecompLauncher's set-up step; --play <folder>: start it and wait
 *   --steps <file> [--scale 150] [--folder <folder>]      drive the hidden window (raw2_launcher_test.inc)
 *   --version                          prints it, exit code 0 (an update tries the new launcher with this)
 * --updated <process>: started by the old launcher after an update (raw2_launcher_update.inc).
 * RAW2_NO_WINDOW=1 in the environment: never show anything, whatever is asked. */
#define COBJMACROS
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <bcrypt.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "raw2_disc.h"
#include "raw2_pics.h"
#include "raw2_version.h"
#ifdef RAW2_HAVE_MOVIECONV
#include "raw2_movieconv.h"
#endif
#ifdef RAW2_HAVE_REPORTZIP
#include "raw2_reportzip.h"
#endif

#define NAME     L"WWE RAW 2"
#define GAME_EXE L"WWE RAW 2.exe"
#define OWN_EXE  L"WWE RAW 2 Launcher.exe"
#define INI      L"raw2_launcher.ini"
#define WIN_W 600
#define WIN_H 560
#define GAME_RUNNING 8
#define NO_PROGRAM   10

/* what a player's folder gets beside the data (the first must be there) */
static const WCHAR *const k_program[] = { GAME_EXE, OWN_EXE, L"SDL3.dll", L"SDL3 license.txt", L"Licenses.txt", L"Read Me.txt" };       /* (and the folder "build": put_kit) */

enum { P_INSTALL, P_BUSY, P_MAIN, P_REPORT, P_IDEA, P_LIST, P_ONE, P_NOTE };       /* from P_REPORT on: a short bar instead of the logo */
enum { B_NONE, B_ISO, B_FOLDER, B_SHORTCUT_OPT, B_MOVIES_OPT, B_INSTALL, B_REMOVE, B_CANCEL,
       B_PLAY, B_SHORTCUT, B_LOGS, B_REPORT, B_REPAIR, B_SEND, B_BACK, B_UPDATE, B_UPD_LOOK, B_UPD_OPT,
       B_IDEA, B_REPORTS, B_SAVE, B_LOGS_OPT, B_ADDPIC, B_AGAIN, B_REPLY, B_FORGET, B_NEWER, B_OLDER,
       B_CAT0, B_OFTEN0 = B_CAT0 + 8, B_PIC0 = B_OFTEN0 + 4, B_ROW0 = B_PIC0 + 5, B_EDIT0 = B_ROW0 + 6 };
enum { E_WHAT, E_BEFORE, E_CONTACT, E_TITLE, E_IDEA, E_ANSWER, E_VIEW, E_N };
static const WCHAR *const k_cat[8] = { L"Crash or freeze", L"Picture", L"Sound", L"Controls", L"Speed", L"Saves", L"Movies", L"Something else" };
static const WCHAR *const k_often[4] = { L"Once", L"Sometimes", L"Often", L"Every time" };
static const char *const k_often_sent[4] = { "Once", "Sometimes", "Often", "Every time" };

enum { K_STEEL, K_RED, K_CHECK, K_LINK, K_CHIP, K_ROW, K_EDIT };
typedef struct { int id, kind, x, y, w, h, on, checked; const WCHAR *text; } button;

static HINSTANCE s_inst;
static HWND   s_wnd;
static struct { HWND w; int lines, most; } s_ed[E_N] = { { 0, 1, 4000 }, { 0, 1, 4000 }, { 0, 0, 200 }, { 0, 0, 200 }, { 0, 1, 4000 }, { 0, 1, 2000 }, { 0, 1, 0 } };   /* the text boxes */
static WNDPROC s_edit_old;
static int    s_hidden;                         /* nothing may appear on the screen */
static double s_scale = 1;
static int    s_page = P_INSTALL, s_hot, s_down, s_focus, s_keys, s_n, s_cat = -1, s_often = -1;
static button s_btn[40];
typedef struct { WCHAR path[5][MAX_PATH]; int n; } pics;
static pics   s_pics[3];                        /* chosen for the report, the idea, the answer */
static int    s_opt_logs = 1, s_net, s_looking, s_net_close, s_form = 3, s_sure, s_note_kind, s_note_again;      /* s_net: something is being sent */
static WCHAR  s_note_title[80], s_note_text[1000];
static WCHAR  s_own[MAX_PATH];                  /* the folder this program is in */
static WCHAR  s_iso[MAX_PATH], s_folder[MAX_PATH], s_iso_said[200];
static int    s_iso_ok, s_opt_shortcut = 1, s_opt_movies = 1, s_have_game, s_deep;
static WCHAR  s_msg[400];
static int    s_msg_kind;                       /* 0 plain, 1 wrong, 2 good */
static pic    s_logo;
static icon_set s_icons;
static WCHAR  s_version[24];                    /* what is installed */
static ITaskbarList3 *s_task;

/* the worker's side */
static CRITICAL_SECTION s_lock;
static volatile LONG s_cancel, s_working;
static uint64_t s_done, s_total;
static ULONGLONG s_since;
static WCHAR  s_what[120], s_item[128];
static int    s_step;                           /* 1: building (for RecompLauncher's bar) */
static WCHAR  s_upd_made[24];                   /* this start finished an update to that version */
static int    s_result, s_job_update, s_job_repair, s_job_build, s_close_after, s_quiet, s_stopping;
static WCHAR  s_result_msg[400];

static int S(double v) { return (int)floor(v * s_scale + 0.5); }

static void out(const WCHAR *fmt, ...)          /* stdout, as UTF-8 */
{
    WCHAR w[1500];
    char u[4500];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(w, 1500, _TRUNCATE, fmt, ap);
    va_end(ap);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL);
    fputs(u, stdout);
    fflush(stdout);
}

/* ---- files and folders ---- */
static int is_file(const WCHAR *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static int is_dir(const WCHAR *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static WCHAR *join(WCHAR *o, const WCHAR *a, const WCHAR *b)    /* o may be a */
{
    WCHAR t[MAX_PATH];
    size_t n = wcslen(a);
    if (n + wcslen(b) + 2 > MAX_PATH) { *o = 0; return o; }
    swprintf_s(t, MAX_PATH, n && a[n - 1] == L'\\' ? L"%s%s" : L"%s\\%s", a, b);
    wcscpy_s(o, MAX_PATH, t);
    return o;
}
static int make_folder(const WCHAR *dir)
{
    WCHAR t[MAX_PATH], *p;
    wcscpy_s(t, MAX_PATH, dir);
    if (wcslen(t) > 3)
        for (p = t + 3; *p; p++) if (*p == L'\\') { *p = 0; CreateDirectoryW(t, NULL); *p = L'\\'; }
    CreateDirectoryW(t, NULL);
    return is_dir(dir);
}
static int same_folder(const WCHAR *a, const WCHAR *b)
{
    WCHAR x[MAX_PATH], y[MAX_PATH];
    size_t n;
    if (!GetFullPathNameW(a, MAX_PATH, x, NULL) || !GetFullPathNameW(b, MAX_PATH, y, NULL)) return 0;
    if ((n = wcslen(x)) > 3 && x[n - 1] == L'\\') x[n - 1] = 0;
    if ((n = wcslen(y)) > 3 && y[n - 1] == L'\\') y[n - 1] = 0;
    return !_wcsicmp(x, y);
}
static int has_data(const WCHAR *dir) { WCHAR p[MAX_PATH]; return is_file(join(p, dir, L"GameData\\default.xbe")); }
static int installed(const WCHAR *dir) { WCHAR p[MAX_PATH]; return has_data(dir) && is_file(join(p, dir, GAME_EXE)); }
static int begun(const WCHAR *dir) { WCHAR p[MAX_PATH]; return !has_data(dir) && is_dir(join(p, dir, L"GameData")); }
static int empty_folder(const WCHAR *dir)
{
    WCHAR p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(join(p, dir, L"*"), &fd);
    int empty = 1;
    if (h == INVALID_HANDLE_VALUE) return 1;
    do if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) empty = 0; while (empty && FindNextFileW(h, &fd));
    FindClose(h);
    return empty;
}
/* raw2_launcher.ini: UTF-16, so that any path fits. In the game's folder: the disc image; beside a launcher
 * that is somewhere else (the unpacked download): where the game went. */
static void ini_put(const WCHAR *dir, const WCHAR *key, const WCHAR *value)
{
    WCHAR p[MAX_PATH];
    DWORD n;
    HANDLE h = CreateFileW(join(p, dir, INI), GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, L"\xFEFF[launcher]\r\n", 26, &n, NULL); CloseHandle(h); }
    WritePrivateProfileStringW(L"launcher", key, value, p);
}
static void ini_get(const WCHAR *dir, const WCHAR *key, WCHAR *o)
{
    WCHAR p[MAX_PATH];
    GetPrivateProfileStringW(L"launcher", key, L"", o, MAX_PATH, join(p, dir, INI));
}

static void note(const WCHAR *dir, const WCHAR *fmt, ...)       /* Logs\install.txt: what the launcher did, for a report */
{
    WCHAR p[MAX_PATH], t[700];
    char u[2100];
    SYSTEMTIME s;
    FILE *f = NULL;
    va_list ap;
    int n;
    GetLocalTime(&s);
    n = swprintf_s(t, 700, L"%04d-%02d-%02d %02d:%02d:%02d  ", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
    va_start(ap, fmt);
    _vsnwprintf_s(t + n, 700 - n, _TRUNCATE, fmt, ap);
    va_end(ap);
    make_folder(join(p, dir, L"Logs"));
    if (_wfopen_s(&f, join(p, dir, L"Logs\\install.txt"), L"ab") || !f) return;
    WideCharToMultiByte(CP_UTF8, 0, t, -1, u, sizeof u, NULL, NULL);
    fprintf(f, "%s\r\n", u);
    fclose(f);
}

static void say(int kind, const WCHAR *fmt, ...)
{
    WCHAR t[400];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(t, 400, _TRUNCATE, fmt, ap);
    va_end(ap);
    wcscpy_s(s_msg, 400, t);
    s_msg_kind = kind;
}

/* ---- the logo and the icon, from the disc ---- */
static int read_iso(void *c, uint32_t off, void *b, uint32_t n)
{
    raw2_disc *d = (raw2_disc *)c;
    return raw2_disc_read(d, raw2_disc_find(d, L"TexOther.fpk"), off, b, n);
}
static int read_file(void *c, uint32_t off, void *b, uint32_t n)
{
    DWORD got = 0;
    return SetFilePointer((HANDLE)c, (LONG)off, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER && ReadFile((HANDLE)c, b, n, &got, NULL) && got == n;
}
static void window_icon(void)
{
    UINT dpi = (UINT)(96 * s_scale + 0.5);
    if (!s_wnd || !s_icons.data[0]) return;
    PostMessageW(s_wnd, WM_SETICON, ICON_BIG, (LPARAM)icon_handle(&s_icons, GetSystemMetricsForDpi(SM_CXICON, dpi)));
    PostMessageW(s_wnd, WM_SETICON, ICON_SMALL, (LPARAM)icon_handle(&s_icons, GetSystemMetricsForDpi(SM_CXSMICON, dpi)));
}
static void take_logo(pic_read rd, void *c)
{
    pic l;
    if (s_logo.px || !pic_logo(rd, c, &l)) return;
    icon_make(&l, &s_icons);
    s_logo.w = l.w; s_logo.h = l.h;
    MemoryBarrier();
    s_logo.px = l.px;                           /* last: the window may be drawing */
    window_icon();
}
static void logo_from_folder(const WCHAR *dir)
{
    WCHAR p[MAX_PATH];
    HANDLE h = CreateFileW(join(p, dir, L"GameData\\TexOther.fpk"), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    take_logo(read_file, h);
    CloseHandle(h);
}

/* ---- the program files ---- */
static int move_patiently(const WCHAR *from, const WCHAR *to)   /* (a virus scanner may hold a new program) */
{
    int i;
    for (i = 0; i < 30; i++) {
        if (MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING)) return 1;
        if (GetLastError() != ERROR_SHARING_VIOLATION && GetLastError() != ERROR_ACCESS_DENIED) break;
        Sleep(100);
    }
    return 0;
}

static int game_running(const WCHAR *dir)
{
    WCHAR p[MAX_PATH];
    HANDLE h = CreateFileW(join(p, dir, GAME_EXE), GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); return 0; }
    return GetLastError() == ERROR_SHARING_VIOLATION;
}

/* A program file into the folder, with the disc's icon when it is a program. from == to: only the icon. */
static int put_program(const WCHAR *from, const WCHAR *to)
{
    WCHAR tmp[MAX_PATH + 8];
    const WCHAR *dot = wcsrchr(to, L'.');
    swprintf_s(tmp, MAX_PATH + 8, L"%s.new", to);
    if (!CopyFileW(from, tmp, FALSE)) return 0;
    SetFileAttributesW(tmp, FILE_ATTRIBUTE_NORMAL);
    if (dot && !_wcsicmp(dot, L".exe") && s_icons.data[0] && !icon_into_exe(tmp, &s_icons) && !CopyFileW(from, tmp, FALSE))
        return 0;                                               /* (the icon could not be written: the drawn one stays) */
    if (!move_patiently(tmp, to)) {
        DWORD e = GetLastError();
        DeleteFileW(tmp);
        SetLastError(e);
        return 0;
    }
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, to, NULL);
    return 1;
}

static int has_icon(const WCHAR *exe)                           /* the disc's icon is in it already */
{
    HMODULE m = LoadLibraryExW(exe, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    HRSRC r;
    int yes = 0;
    if (!m) return 0;
    r = FindResourceW(m, MAKEINTRESOURCEW(1), RT_ICON);         /* the smallest: a plain bitmap */
    if (r && SizeofResource(m, r) == s_icons.size[0]) yes = !memcmp(LockResource(LoadResource(m, r)), s_icons.data[0], s_icons.size[0]);
    FreeLibrary(m);
    return yes;
}

static const WCHAR *program_stamp(void)         /* which game program this launcher brings: its size and time */
{
    static WCHAR t[60];
    WCHAR p[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA a;
    t[0] = 0;
    if (GetFileAttributesExW(join(p, s_own, GAME_EXE), GetFileExInfoStandard, &a))
        swprintf_s(t, 60, L"%lu-%08lx%08lx", a.nFileSizeLow, a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime);
    return t;
}

static int put_programs(const WCHAR *dir)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    int i, here = same_folder(s_own, dir);
    logo_from_folder(dir);
    for (i = 0; i < (int)_countof(k_program); i++) {
        join(a, s_own, k_program[i]);
        join(b, dir, k_program[i]);
        if (here) {                                             /* unpacked where it stays: only the icon is missing */
            if (i == 0 && is_file(b) && s_icons.data[0] && !has_icon(b)) put_program(b, b);
            continue;
        }
        if (!is_file(a)) { if (!i) return NO_PROGRAM; continue; }
        if (!put_program(a, b)) {
            note(dir, L"%s could not be written (error %lu)", k_program[i], GetLastError());
            if (i == 0) return RAW2_DISC_WRITE;                 /* (the launcher there may be open: it keeps the old one) */
        }
    }
    if (!here) ini_put(dir, L"program", program_stamp());
    return 0;
}

/* ---- the desktop shortcut ---- */
static int shortcut(const WCHAR *dir)
{
    WCHAR desk[MAX_PATH] = L"", exe[MAX_PATH], lnk[MAX_PATH];
    const WCHAR *test = _wgetenv(L"RAW2_LAUNCHER_DESKTOP");
    PWSTR p = NULL;
    IShellLinkW *l = NULL;
    IPersistFile *f = NULL;
    int ok = 0;
    if (test && *test) wcscpy_s(desk, MAX_PATH, test);
    else if (s_hidden) return 0;                                /* a test never touches the desktop */
    else if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &p))) { wcsncpy_s(desk, MAX_PATH, p, _TRUNCATE); CoTaskMemFree(p); }
    if (!*desk || FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&l))) return 0;
    join(exe, dir, GAME_EXE);
    IShellLinkW_SetPath(l, exe);
    IShellLinkW_SetWorkingDirectory(l, dir);
    IShellLinkW_SetIconLocation(l, exe, 0);
    IShellLinkW_SetDescription(l, NAME);
    if (SUCCEEDED(IShellLinkW_QueryInterface(l, &IID_IPersistFile, (void **)&f))) {
        ok = SUCCEEDED(IPersistFile_Save(f, join(lnk, desk, NAME L".lnk"), TRUE));
        IPersistFile_Release(f);
    }
    IShellLinkW_Release(l);
    return ok;
}

/* ---- the folder and the image the player chose ---- */
static int below(const WCHAR *dir, const WCHAR *top) { size_t n = wcslen(top); return n > 2 && !_wcsnicmp(dir, top, n) && (!dir[n] || dir[n] == L'\\'); }

static int folder_ok(const WCHAR *dir)          /* says why not */
{
    static const WCHAR *const env[] = { L"SystemRoot", L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432", L"ProgramData" };
    const WCHAR *e;
    int i;
    if (wcslen(dir) < 4) { say(1, L"Choose a folder, not a whole drive."); return 0; }
    if (wcslen(dir) > 140) { say(1, L"That folder's name is too long. Choose a shorter one."); return 0; }
    for (i = 0; i < (int)_countof(env); i++)
        if ((e = _wgetenv(env[i])) != NULL && below(dir, e)) {
            say(1, L"Windows protects that folder, so the game could not save there. Choose another one, for example C:\\Games.");
            return 0;
        }
    return 1;
}

static void set_folder(const WCHAR *path)
{
    WCHAR t[MAX_PATH];
    size_t n;
    if (!GetFullPathNameW(path, MAX_PATH, t, NULL)) return;
    while ((n = wcslen(t)) > 3 && t[n - 1] == L'\\') t[n - 1] = 0;
    /* a folder with other things in it gets one of its own inside; an installed or begun game is taken up as it is */
    if ((n <= 3 || !empty_folder(t)) && !has_data(t) && !begun(t) && !same_folder(t, s_own) && !(n > 9 && !_wcsicmp(t + n - 9, NAME))) join(t, t, NAME);
    if (!t[0]) return;
    wcscpy_s(s_folder, MAX_PATH, t);
    s_msg[0] = 0;
    s_have_game = has_data(t);
    if (folder_ok(t) && s_have_game) say(0, L"The game is already in this folder. Only what is missing or old is copied; your saves and settings stay.");
}

static void default_folder(void)                /* C:\Games\WWE RAW 2, or the fixed drive with the most room */
{
    WCHAR best[MAX_PATH] = L"C:\\", d[4] = L"C:\\";
    const WCHAR *sys = _wgetenv(L"SystemDrive");
    uint64_t most = 0;
    DWORD m = GetLogicalDrives();
    int i;
    if (sys && *sys) best[0] = *sys;
    if (raw2_disc_room(best) < 5ull << 30)
        for (i = 2; i < 26; i++) {
            d[0] = (WCHAR)(L'A' + i);
            if ((m >> i & 1) && GetDriveTypeW(d) == DRIVE_FIXED && raw2_disc_room(d) > most) { most = raw2_disc_room(d); best[0] = d[0]; }
        }
    wcscat_s(best, MAX_PATH, L"Games\\" NAME);
    set_folder(best);
}

static const WCHAR *sentence(int r, const raw2_disc *d, const raw2_disc_job *j, WCHAR *o, int n)
{
    switch (r) {
    case RAW2_DISC_NOT_IMAGE: swprintf_s(o, n, L"That file is not an Xbox disc image. Choose the .iso of your " NAME L" disc."); break;
    case RAW2_DISC_OTHER: swprintf_s(o, n, d && d->same_game ? L"That is " NAME L", but not the European or the American disc."
                                                              : L"That is another game's disc. Choose the .iso of " NAME L" (European or American disc)."); break;
    case RAW2_DISC_DAMAGED:
        if (j && j->name[0]) swprintf_s(o, n, L"The disc image is damaged: %s in it is not right. Make the image from your disc again.", j->name);
        else swprintf_s(o, n, L"The disc image is incomplete or damaged. Make it from your disc again.");
        break;
    case RAW2_DISC_WRITE:
        if (j && j->name[0]) swprintf_s(o, n, L"%s could not be written. Choose another folder, or close the program that is using it.", j->name);
        else swprintf_s(o, n, L"Windows does not let the launcher write to that folder. Choose another one.");
        break;
    case RAW2_DISC_FULL:
        swprintf_s(o, n, L"There is not enough room on that drive: %.1f GB more must be free. Make room, or choose a folder on another drive.",
                   j ? fmax(0.1, ceil(((double)j->need + (64 << 20) - (double)raw2_disc_room(s_folder)) / 1e8) / 10) : 1.2);
        break;
    case RAW2_DISC_CANCELLED: swprintf_s(o, n, L"Stopped. What was copied stays, so the next try goes on from there."); break;
    case GAME_RUNNING: swprintf_s(o, n, L"The game is running. Close it first."); break;
    case NO_PROGRAM: swprintf_s(o, n, L"\"" GAME_EXE L"\" is not beside the launcher. Unpack the whole download first, then start the launcher from there."); break;
    default: *o = 0;
    }
    return o;
}

static void set_iso(const WCHAR *path)
{
    raw2_disc d;
    int r = raw2_disc_open(&d, path);
    if (!GetFullPathNameW(path, MAX_PATH, s_iso, NULL)) wcscpy_s(s_iso, MAX_PATH, path);
    s_iso_ok = r == 0;
    s_msg[0] = 0;
    if (r) {
        sentence(r, &d, NULL, s_iso_said, 200);
        if (d.why[0]) {                                  /* what differs: for a report, and short on the screen (a screenshot says it) */
            const char *w = strstr(d.why, "differs:");
            size_t k = wcslen(s_iso_said);
            if (s_folder[0] && GetFileAttributesW(s_folder) != INVALID_FILE_ATTRIBUTES) note(s_folder, L"disc image %s: %hs", s_iso, d.why);   /* (no folder made for it) */
            if (w && k < 150) swprintf_s(s_iso_said + k, 200 - k, L" (%.*hs)", (int)(198 - k - 3), w);
        }
    }
    else { wcscpy_s(s_iso_said, 200, d.region == RAW2_USA ? L"This is " NAME L", the American disc." : L"This is " NAME L", the European disc."); take_logo(read_iso, &d); }
    raw2_disc_close(&d);
}

/* ---- the work: on a thread of its own ---- */
static void on_progress(void *u, uint64_t done, uint64_t total, const WCHAR *name)
{
    static int shown = -1;
    int pct = total ? (int)(done * 100 / total) : 0;
    EnterCriticalSection(&s_lock);
    s_done = done; s_total = total;
    wcsncpy_s(s_item, 128, name, _TRUNCATE);
    LeaveCriticalSection(&s_lock);
    if (s_quiet && pct != shown) {
        if (_wgetenv(L"RECOMPLAUNCHER")) out(L"progress %.2f %s\n", s_step ? 0.3 + 0.7 * pct / 100 : 0.3 * pct / 100, s_step ? name : L"Copying the game from your disc");     /* the form it reads */
        else out(L"install %d%% %s\n", pct, name);
        shown = pct;
    }
}
static void phase(const WCHAR *what)
{
    EnterCriticalSection(&s_lock);
    wcscpy_s(s_what, 120, what);
    s_item[0] = 0;
    s_done = 0; s_total = 0;
    s_since = GetTickCount64();
    LeaveCriticalSection(&s_lock);
}
#ifdef RAW2_HAVE_MOVIECONV
static void on_movie(int done, int total, const char *name, void *u)
{
    WCHAR w[128];
    if (!MultiByteToWideChar(CP_UTF8, 0, name ? name : "", -1, w, 128)) w[0] = 0;
    on_progress(u, (uint64_t)done, (uint64_t)total, w);
}
#endif

static int can_write(const WCHAR *dir)
{
    WCHAR p[MAX_PATH];
    HANDLE h;
    if (!make_folder(dir)) return 0;
    h = CreateFileW(join(p, dir, L"raw2_write_test.tmp"), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}

static void remove_tree(const WCHAR *dir);
#include "raw2_launcher_build.inc"

static int work(void)
{
    raw2_disc d;
    raw2_disc_job j;
    WCHAR data[MAX_PATH], p[MAX_PATH];
    int r = 0, have_disc = 0, fresh = !has_data(s_folder) || !is_file(join(p, s_folder, GAME_EXE)), built = 0;
    memset(&j, 0, sizeof j);
    memset(&d, 0, sizeof d);
    j.deep = s_deep; j.cancel = &s_cancel; j.progress = on_progress;
    join(data, s_folder, L"GameData");
    s_result_msg[0] = 0;
    if (game_running(s_folder)) r = GAME_RUNNING;
    else if (!same_folder(s_own, s_folder) && !s_job_repair && !is_file(join(p, s_own, GAME_EXE))) r = NO_PROGRAM;
    else if (!can_write(s_folder)) r = RAW2_DISC_WRITE;
    if (r) { sentence(r, NULL, NULL, s_result_msg, 400); return r; }
    note(s_folder, L"launcher %hs: %s into %s", RAW2_VERSION, s_job_repair ? L"repair" : L"install", s_folder);
    if (!same_folder(s_own, s_folder) && !s_job_repair) { ini_put(s_own, L"game", s_folder); if (s_iso[0]) ini_put(s_folder, L"iso", s_iso); }       /* so that a stopped install is found again */
    if (!s_job_repair && !s_job_build) ini_put(s_folder, L"shortcut", s_opt_shortcut ? L"1" : L"0");
    phase(L"Reading the disc image");
    if (s_iso[0]) {
        r = raw2_disc_open(&d, s_iso);
        have_disc = !r;
        if (r && (s_job_repair || (s_job_build && !fresh))) r = 0;                           /* (the image is gone: first see whether it is needed) */
        if (r) goto end;
        if (have_disc) take_logo(read_iso, &d);
    }
    phase(s_deep ? L"Checking the game's files" : L"Copying the game from your disc");
    r = raw2_disc_copy(have_disc ? &d : NULL, data, &j);
    if (r == RAW2_DISC_MISSING)
        swprintf_s(s_result_msg, 400, s_job_repair ? L"%d of the game's files are missing or damaged. Choose your disc image to copy them again."
                                                   : L"Choose your disc image first: %d files are still to be copied.", j.bad);
    if (r) goto end;
#ifdef RAW2_HAVE_MOVIECONV
    if (s_opt_movies && !s_job_repair) {
        char u[MAX_PATH * 3];
        int m;
        phase(L"Making the movies smaller");
        WideCharToMultiByte(CP_UTF8, 0, data, -1, u, sizeof u, NULL, NULL);
        m = raw2_movieconv_run(u, on_movie, NULL, &s_cancel);
        note(s_folder, L"movies: result %d%s", m, s_cancel ? L" (stopped)" : L"");     /* the game plays the disc's own where there is no smaller one */
    }
#endif
    phase(L"Finishing");
    r = put_programs(s_folder);
    if (r) goto end;
    if (!put_kit(s_folder)) { r = s_cancel ? RAW2_DISC_CANCELLED : raw2_disc_room(s_folder) < (300ull << 20) ? RAW2_DISC_FULL : RAW2_DISC_WRITE; j.name[0] = 0; j.need = 300ull << 20; goto end; }
    built = code_missing(s_folder);
    s_step = 1;
    r = build_work(s_folder);                   /* the game's code, from the player's own copy (raw2_launcher_build.inc) */
    s_step = 0;
    if (r) goto end;
    if (have_disc) ini_put(s_folder, L"iso", s_iso);
    if (_wgetenv(L"RECOMPLAUNCHER")) ini_put(s_folder, L"owner", L"RecompLauncher");
    if (!same_folder(s_own, s_folder)) ini_put(s_own, L"game", s_folder);
    ini_get(s_folder, L"shortcut", p);                           /* asked for when the install began */
    if (!wcscmp(p, L"1")) shortcut(s_folder);
    if (p[0]) ini_put(s_folder, L"shortcut", NULL);
    if (s_job_repair && j.bad) swprintf_s(s_result_msg, 400, L"Repaired: %d of the game's files were copied again.", j.copied);
    else if (s_upd_made[0] && built) swprintf_s(s_result_msg, 400, L"Updated to version %s. Your saves and settings are as they were.", s_upd_made);
    else if (s_job_build) wcscpy_s(s_result_msg, 400, L"The game is ready. Have fun!");
    else if (s_job_repair && built) wcscpy_s(s_result_msg, 400, L"Repaired: the game's program was built again.");
    else wcscpy_s(s_result_msg, 400, s_job_repair ? L"Everything is in order. Nothing had to be repaired." : fresh ? L"The game is installed. Have fun!" : L"The game is up to date.");
end:
    if (r && !s_result_msg[0]) {
        sentence(r, &d, &j, s_result_msg, 400);
        if (r == RAW2_DISC_OTHER && d.why[0]) {
            size_t k = wcslen(s_result_msg);
            note(s_folder, L"disc image %s: %hs", s_iso, d.why);
            swprintf_s(s_result_msg + k, 400 - k, L" (%hs)", d.why);
        }
    }
    note(s_folder, L"result %d, %d copied, %d were missing or wrong. %s", r, j.copied, j.bad, s_result_msg);
    raw2_disc_close(&d);
    return r;
}

#include "raw2_launcher_update.inc"

static DWORD WINAPI worker(LPVOID p)
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    s_result = s_job_update ? update_work() : work();
    CoUninitialize();
    InterlockedExchange(&s_working, 0);
    PostMessageW(s_wnd, WM_APP, 0, 0);
    return 0;
}

static void go(int page);
static void explorer(const WCHAR *args);
static void edits_locked(int on);
#include "raw2_launcher_ports.inc"
#include "raw2_launcher_draw.inc"

/* ---- what the buttons do ---- */
static void refresh(void) { layout(); if (s_wnd) InvalidateRect(s_wnd, NULL, FALSE); }
static void edits_locked(int on)
{
    int i;
    for (i = 0; i < E_VIEW; i++) SendMessageW(s_ed[i].w, EM_SETREADONLY, (WPARAM)on, 0);
}
static void go(int page)
{
    s_page = page;
    s_focus = 0;
    s_hot = s_down = 0;
    wcscpy_s(s_version, 24, key_text(version_there()));
    refresh();
    if (s_wnd && !s_hidden) SetFocus(page == P_IDEA ? s_ed[E_TITLE].w : s_wnd);
}

enum { JOB_INSTALL, JOB_REPAIR, JOB_UPDATE, JOB_BUILD };
static void start_work(int job)
{
    if (s_working) return;
    s_job_repair = job == JOB_REPAIR;
    s_job_update = job == JOB_UPDATE;
    s_job_build = job == JOB_BUILD;
    s_deep = s_deep || s_job_repair;
    s_cancel = 0; s_stopping = 0;
    s_msg[0] = 0;
    phase(L"Starting");
    InterlockedExchange(&s_working, 1);
    go(P_BUSY);
    SetTimer(s_wnd, 1, 100, NULL);
    CloseHandle(CreateThread(NULL, 0, worker, NULL, 0, NULL));
}

static void enter_main(void)                    /* the installed game's page; a look at the files costs nothing */
{
    raw2_disc_job j;
    WCHAR p[MAX_PATH];
    memset(&j, 0, sizeof j);
    if (raw2_disc_copy(NULL, join(p, s_folder, L"GameData"), &j) == RAW2_DISC_MISSING)
        say(1, L"%d of the game's files are missing. Choose Repair.", j.bad);
    go(P_MAIN);
}

static void work_ended(void)
{
    int r = s_result, repair = s_job_repair;
    WCHAR a[40];
    KillTimer(s_wnd, 1);
    if (s_task) ITaskbarList3_SetProgressState(s_task, s_wnd, TBPF_NOPROGRESS);
    if (s_close_after) { s_page = P_MAIN; DestroyWindow(s_wnd); return; }
    s_msg[0] = 0;
    if (s_job_update) {
        swprintf_s(a, 40, L"--updated %lu", GetCurrentProcessId());
        if (!r && start_launcher(update_folder(), a)) { s_page = P_MAIN; DestroyWindow(s_wnd); return; }
        if (!r) s_upd.newer = 0;
        if (installed(s_folder)) enter_main(); else go(P_INSTALL);
        if (r) say(r == RAW2_DISC_CANCELLED ? 0 : 1, L"%s", s_result_msg);
        else say(2, L"The update is in place. Close the launcher and start it again.");
        refresh();
        return;
    }
    s_have_game = has_data(s_folder);
    if (!r || (repair && r != RAW2_DISC_MISSING)) s_deep = 0;
    if (repair && r == RAW2_DISC_MISSING) { s_have_game = 0; s_iso[0] = 0; s_iso_ok = 0; }      /* the image is needed now */
    if (!r || (repair && r != RAW2_DISC_MISSING && installed(s_folder))) enter_main();
    else go(P_INSTALL);
    if (s_result_msg[0] && (r || !s_msg[0])) say(r == RAW2_DISC_CANCELLED ? 0 : r ? 1 : 2, L"%s", s_result_msg);
    refresh();
    if (!s_hidden && GetForegroundWindow() != s_wnd) FlashWindow(s_wnd, TRUE);
}

static void pick_iso(void)
{
    OPENFILENAMEW o;
    WCHAR b[MAX_PATH] = L"";
    memset(&o, 0, sizeof o);
    o.lStructSize = sizeof o;
    o.hwndOwner = s_wnd;
    o.lpstrFilter = L"Xbox disc image (*.iso)\0*.iso;*.xiso\0All files\0*.*\0";
    o.lpstrFile = b;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = L"Choose your " NAME L" disc image";
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!s_hidden && GetOpenFileNameW(&o)) set_iso(b);
}

static void pick_folder(void)
{
    IFileOpenDialog *d;
    IShellItem *it;
    PWSTR p = NULL;
    if (s_hidden || FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return;
    IFileOpenDialog_SetOptions(d, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IFileOpenDialog_SetTitle(d, L"Where to put " NAME);
    if (SUCCEEDED(IFileOpenDialog_Show(d, s_wnd)) && SUCCEEDED(IFileOpenDialog_GetResult(d, &it))) {
        if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &p))) { if (wcslen(p) < MAX_PATH - 20) set_folder(p); CoTaskMemFree(p); }
        IShellItem_Release(it);
    }
    IFileOpenDialog_Release(d);
}

static void explorer(const WCHAR *args)         /* (a test only says what it would open) */
{
    if (s_hidden) { out(L"would open: explorer %s\n", args); return; }
    ShellExecuteW(s_wnd, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
}

static void play(void)
{
    WCHAR exe[MAX_PATH], cmd[MAX_PATH + 4];
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 0;
    MSG m;
    ULONGLONG t;
    if (game_running(s_folder)) { say(0, L"The game is already running."); return; }
    if (code_missing(s_folder)) { start_work(JOB_BUILD); return; }
    swprintf_s(cmd, MAX_PATH + 4, L"\"%s\"", join(exe, s_folder, GAME_EXE));
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, s_folder, &si, &pi)) {
        say(1, L"Windows could not start the game (error %lu). Choose Repair, and check whether your virus scanner holds it.", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    if (s_hidden) out(L"started the game, process %lu\n", pi.dwProcessId);
    say(0, L"Starting...");
    refresh();
    for (t = GetTickCount64(); GetTickCount64() - t < 4000;) {          /* a game that ends at once is worth a word */
        if (MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, 100, QS_ALLINPUT) == WAIT_OBJECT_0) break;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) if (m.message != WM_LBUTTONUP && m.message != WM_KEYDOWN) DispatchMessageW(&m);
    }
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &code) && code) {
        note(s_folder, L"the game ended right after its start, code 0x%08lX", code);
        say(1, L"The game stopped right after its start. Choose Report a Problem and send the file it makes.");
    } else { s_msg[0] = 0; if (!s_hidden) DestroyWindow(s_wnd); }
    CloseHandle(pi.hProcess);
}

static void action(int id)
{
    WCHAR p[MAX_PATH], a[MAX_PATH + 4];
    button *b = find(id);
    if (!b || !b->on) return;
    if (id != B_FORGET) s_sure = 0;
    if (id >= B_EDIT0) return;
    if (id >= B_ROW0) { open_one(s_list_top + id - B_ROW0); return; }
    if (id >= B_PIC0) {                         /* a chosen picture is taken out again */
        pics *q = &s_pics[form()];
        int i;
        for (i = id - B_PIC0; i + 1 < q->n; i++) wcscpy_s(q->path[i], MAX_PATH, q->path[i + 1]);
        q->n--;
    } else if (id >= B_OFTEN0) s_often = s_often == id - B_OFTEN0 ? -1 : id - B_OFTEN0;
    else if (id >= B_CAT0) s_cat = id - B_CAT0;
    else switch (id) {
    case B_ISO: pick_iso(); break;
    case B_FOLDER: pick_folder(); break;
    case B_SHORTCUT_OPT: s_opt_shortcut = !s_opt_shortcut; break;
    case B_MOVIES_OPT: s_opt_movies = !s_opt_movies; break;
    case B_INSTALL: if (folder_ok(s_folder)) { start_work(JOB_INSTALL); return; } break;
    case B_REMOVE: raw2_disc_remove(join(p, s_folder, L"GameData")); say(0, L"The copied files were removed."); break;
    case B_CANCEL: InterlockedExchange(&s_cancel, 1); s_stopping = 1; break;
    case B_PLAY: play(); break;
    case B_SHORTCUT: if (shortcut(s_folder)) say(2, L"The shortcut is on your desktop."); else say(1, L"The shortcut could not be made."); break;
    case B_LOGS:
        if (!is_dir(join(p, s_folder, L"Logs"))) wcscpy_s(p, MAX_PATH, s_folder);
        swprintf_s(a, MAX_PATH + 4, L"\"%s\"", p);
        explorer(a);
        break;
    case B_REPORT: s_msg[0] = 0; go(P_REPORT); return;
    case B_REPAIR:
        if (game_running(s_folder)) { say(1, L"The game is running. Close it first."); break; }
        start_work(JOB_REPAIR);
        return;
    case B_UPDATE:
        if (game_running(update_folder())) { say(1, L"The game is running. Close it, then update."); break; }
        start_work(JOB_UPDATE);
        return;
    case B_UPD_LOOK: update_look(1); break;
    case B_UPD_OPT:
        s_upd_auto = !s_upd_auto;
        ini_put(update_folder(), L"check_updates", s_upd_auto ? L"1" : L"0");
        if (s_upd_auto) update_look(0);
        break;
    case B_IDEA: s_msg[0] = 0; go(P_IDEA); return;
    case B_REPORTS: s_msg[0] = 0; look_at_reports(); go(P_LIST); return;
    case B_SEND: send_form(); break;
    case B_REPLY: send_reply(); break;
    case B_SAVE: save_report(); break;
    case B_LOGS_OPT: s_opt_logs = !s_opt_logs; break;
    case B_ADDPIC: s_msg[0] = 0; pick_pictures(); break;
    case B_FORGET: forget_one(); break;
    case B_NEWER: s_list_top -= ROWS; break;
    case B_OLDER: s_list_top += ROWS; break;
    case B_AGAIN:                               /* with everything the player wrote, which is still there */
        go(s_form);
        if (s_form == P_ONE) send_reply(); else send_form();
        break;
    case B_BACK:
        s_msg[0] = 0;
        if (s_page == P_ONE) { s_one = -1; go(P_LIST); }
        else if (s_page == P_NOTE && s_note_again) go(s_form);
        else if (s_page == P_NOTE && s_form == P_ONE) { look_at_reports(); go(P_LIST); }
        else enter_main();
        return;
    }
    if (IsWindow(s_wnd)) refresh();
}

/* ---- the window ---- */
static int hit(int x, int y)
{
    int i;
    for (i = 0; i < s_n; i++)
        if (s_btn[i].on && s_btn[i].kind != K_EDIT && x >= S(s_btn[i].x) && x < S(s_btn[i].x + s_btn[i].w) && y >= S(s_btn[i].y) && y < S(s_btn[i].y + s_btn[i].h)) return s_btn[i].id;
    return 0;
}

/* Tab and the arrows go through the buttons and text boxes in the order of layout(). */
static int edit_of(HWND w) { int i; for (i = 0; i < E_N; i++) if (s_ed[i].w == w) return i; return -1; }
static void next_focus(int dir)
{
    int stop[40], n = 0, i, at = -1, e = s_hidden ? -1 : edit_of(GetFocus());
    for (i = 0; i < s_n; i++) if (s_btn[i].on) stop[n++] = s_btn[i].id;
    if (!n) return;
    if (e >= 0) s_focus = B_EDIT0 + e;
    for (i = 0; i < n; i++) if (stop[i] == s_focus) at = i;
    at = at < 0 ? (dir > 0 ? 0 : n - 1) : (at + dir + n) % n;
    s_focus = stop[at];
    if (!s_hidden) SetFocus(s_focus >= B_EDIT0 ? s_ed[s_focus - B_EDIT0].w : s_wnd);
    s_keys = 1;
    InvalidateRect(s_wnd, NULL, FALSE);
}

static LRESULT CALLBACK edit_wnd(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    int e = edit_of(w);
    if (m == WM_KEYDOWN && wp == VK_TAB) { next_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0; }
    if (m == WM_KEYDOWN && wp == VK_ESCAPE) { action(B_BACK); return 0; }
    if (m == WM_KEYDOWN && wp == 'A' && GetKeyState(VK_CONTROL) < 0) { SendMessageW(w, EM_SETSEL, 0, -1); return 0; }
    if (m == WM_CHAR && (wp == VK_TAB || wp == VK_ESCAPE || wp == 1 || (wp == VK_RETURN && e >= 0 && !s_ed[e].lines))) return 0;
    if (m == WM_SETFOCUS && e >= 0) { s_focus = B_EDIT0 + e; s_keys = 0; InvalidateRect(s_wnd, NULL, FALSE); }
    return CallWindowProcW(s_edit_old, w, m, wp, lp);
}

static double fit_scale(HWND w, int dpi)        /* the display's scaling, or less when the window would not fit */
{
    MONITORINFO mi = { sizeof mi };
    double s = dpi / 96.0, most;
    if (s_hidden || !GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi)) return s;
    most = fmin((mi.rcWork.bottom - mi.rcWork.top) / (WIN_H + 40.0), (mi.rcWork.right - mi.rcWork.left) / (WIN_W + 20.0));
    return s > most ? most : s;
}

static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint(BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:                     /* (a box that cannot be written in just now) */
    case WM_CTLCOLOREDIT: {
        static HBRUSH b;
        if (!b) b = CreateSolidBrush(RGB(0x0B, 0x0C, 0x0F));
        SetTextColor((HDC)wp, RGB(0xE9, 0xEC, 0xF0));
        SetBkColor((HDC)wp, RGB(0x0B, 0x0C, 0x0F));
        return (LRESULT)b;
    }
    case WM_MOUSEMOVE: {
        int h = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, w };
        if (!s_hidden) TrackMouseEvent(&t);
        if (h != s_hot) { s_hot = h; InvalidateRect(w, NULL, FALSE); }
        return 0;
    }
    case WM_MOUSELEAVE: if (s_hot) { s_hot = 0; InvalidateRect(w, NULL, FALSE); } return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && (HWND)wp == w) { SetCursor(LoadCursorW(NULL, s_hot ? IDC_HAND : IDC_ARROW)); return TRUE; }
        break;
    case WM_LBUTTONDOWN:
        s_keys = 0;
        s_hot = s_down = s_focus = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (!s_hidden) { SetFocus(w); SetCapture(w); }
        InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        int d = s_down;
        s_down = 0;
        if (!s_hidden) ReleaseCapture();
        InvalidateRect(w, NULL, FALSE);
        if (d && d == hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) action(d);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_TAB) next_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
        else if (wp == VK_DOWN || wp == VK_RIGHT) next_focus(1);
        else if (wp == VK_UP || wp == VK_LEFT) next_focus(-1);
        else if (wp == VK_RETURN || wp == VK_SPACE) {
            if (s_focus > 0) action(s_focus);
            else if (wp == VK_RETURN) action(s_page == P_MAIN ? B_PLAY : s_page == P_INSTALL ? B_INSTALL : 0);
        } else if (wp == VK_ESCAPE) action(s_page >= P_REPORT ? B_BACK : s_page == P_BUSY ? B_CANCEL : 0);
        return 0;
    case WM_DROPFILES: {
        WCHAR p[MAX_PATH];
        UINT i;
        if (find(B_ADDPIC) && !s_net) { for (i = 0; i < 5 && DragQueryFileW((HDROP)wp, i, p, MAX_PATH); i++) add_picture(p); refresh(); }
        if (s_page == P_INSTALL && DragQueryFileW((HDROP)wp, 0, p, MAX_PATH)) { if (is_dir(p)) set_folder(p); else set_iso(p); refresh(); }
        DragFinish((HDROP)wp);
        return 0;
    }
    case WM_TIMER:
        if (s_task && s_total) ITaskbarList3_SetProgressValue(s_task, w, s_done, s_total);
        InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_APP: work_ended(); return 0;
    case WM_APP + 2: net_ended((net_job *)lp); refresh(); return 0;
    case WM_MOUSEWHEEL:
        if (s_page == P_LIST) action((short)HIWORD(wp) > 0 ? B_NEWER : B_OLDER);
        return 0;
    case WM_APP + 1: update_looked((update_info *)lp); refresh(); return 0;
    case WM_DPICHANGED: {
        RECT r = { 0, 0 }, *at = (RECT *)lp;
        s_scale = fit_scale(w, HIWORD(wp));
        fonts();
        r.right = S(WIN_W); r.bottom = S(WIN_H);
        AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(w, GWL_STYLE), FALSE, 0, HIWORD(wp));
        SetWindowPos(w, NULL, at->left, at->top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        window_icon();
        refresh();
        return 0;
    }
    case WM_CLOSE:
        if (s_working) { s_close_after = 1; action(B_CANCEL); return 0; }      /* the file being written is tidied away first */
        if (s_net && !s_net_close) { s_net_close = 1; say(0, L"It is still being sent. Close the window once more to give up."); refresh(); return 0; }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void make_window(double scale)           /* not shown yet */
{
    WNDCLASSEXW c = { sizeof c };
    RECT r = { 0, 0 };
    POINT pt = { 0, 0 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    BOOL dark = TRUE;
    MONITORINFO mi = { sizeof mi };
    int dpi, i;
    c.lpfnWndProc = wndproc;
    c.hInstance = s_inst;
    c.hIcon = LoadIconW(s_inst, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.lpszClassName = L"Raw2Launcher";
    RegisterClassExW(&c);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    s_wnd = CreateWindowExW(0, c.lpszClassName, NAME, style, mi.rcWork.left, mi.rcWork.top, 100, 100, NULL, NULL, s_inst, NULL);
    dpi = (int)GetDpiForWindow(s_wnd);
    s_scale = scale > 0 ? scale : fit_scale(s_wnd, dpi);
    for (i = 0; i < E_N; i++) {
        s_ed[i].w = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | (s_ed[i].lines ? ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL : ES_AUTOHSCROLL) | (i == E_VIEW ? ES_READONLY : 0),
                                    0, 0, 10, 10, s_wnd, NULL, s_inst, NULL);
        if (s_ed[i].lines) SetWindowTheme(s_ed[i].w, L"DarkMode_Explorer", NULL);      /* (its scroll bar) */
        SendMessageW(s_ed[i].w, EM_SETLIMITTEXT, (WPARAM)s_ed[i].most, 0);
        s_edit_old = (WNDPROC)SetWindowLongPtrW(s_ed[i].w, GWLP_WNDPROC, (LONG_PTR)edit_wnd);
    }
    fonts();
    r.right = S(WIN_W); r.bottom = S(WIN_H);
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, (UINT)dpi);
    SetWindowPos(s_wnd, NULL, (mi.rcWork.left + mi.rcWork.right - r.right + r.left) / 2, (mi.rcWork.top + mi.rcWork.bottom - r.bottom + r.top) / 2,
                 r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    DwmSetWindowAttribute(s_wnd, 20 /* dark title bar */, &dark, sizeof dark);
    DragAcceptFiles(s_wnd, TRUE);
    if (!s_hidden && FAILED(CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&s_task))) s_task = NULL;
}

static void first_page(void)
{
    WCHAR g[MAX_PATH], o[MAX_PATH], e[MAX_PATH];
    update_tidy(s_own);
    if (installed(s_own)) wcscpy_s(g, MAX_PATH, s_own);
    else ini_get(s_own, L"game", g);
    if (g[0] && installed(g)) {
        wcscpy_s(s_folder, MAX_PATH, g);
        ini_get(g, L"iso", s_iso);
        logo_from_folder(g);
        join(e, g, GAME_EXE);
        /* a newer program unpacked over this one has the drawn icon again */
        if (same_folder(g, s_own) && s_icons.data[0] && !has_icon(e) && !game_running(g)) put_program(e, e);
        ini_get(g, L"program", o);
        if (!same_folder(g, s_own) && program_stamp()[0] && wcscmp(o, program_stamp()) && own_version() >= file_version(e)) {     /* this download is another version */
            s_iso[0] = 0;
            set_folder(g);
            say(0, L"The game is installed in this folder. Update it with this version? Your saves and settings stay.");
            go(P_INSTALL);
            return;
        }
        enter_main();
        if (code_missing(g)) { start_work(JOB_BUILD); return; }      /* after an update, or an install that was stopped there */
        if (s_upd_made[0] && !s_msg[0]) say(2, L"Updated to version %s. Your saves and settings are as they were.", s_upd_made);
        return;
    }
    s_iso[0] = 0;
    ini_get(s_own, L"iso", o);
    if (o[0] || begun(s_own)) {                 /* an installed folder whose game files are gone */
        set_folder(s_own);
        if (o[0] && is_file(o)) set_iso(o);
        say(1, L"The game's files are not all here. Install them again from your disc image; your saves stay.");
    } else if (g[0] && begun(g)) {
        set_folder(g);
        ini_get(g, L"iso", o);
        if (o[0] && is_file(o)) set_iso(o);
        say(0, L"The installation was stopped. Press CONTINUE to go on from there.");
    }
    else default_folder();
    go(P_INSTALL);
}

#include "raw2_launcher_test.inc"

static const WCHAR *arg(int n, WCHAR **v, const WCHAR *name)
{
    int i;
    for (i = 1; i < n; i++) if (!_wcsicmp(v[i], name)) return i + 1 < n ? v[i + 1] : L"";
    return NULL;
}

static int same_version(const WCHAR *dir)       /* that folder has this launcher's game, whole and built */
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    raw2_disc_job j;
    memset(&j, 0, sizeof j);
    ini_get(dir, L"program", t);
    return installed(dir) && program_stamp()[0] && !wcscmp(t, program_stamp()) && !code_missing(dir) && !raw2_disc_copy(NULL, join(p, dir, L"GameData"), &j);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR line, int show)
{
    int n = 0, r = 0, i;
    WCHAR **v = CommandLineToArgvW(GetCommandLineW(), &n), *e;
    const WCHAR *a, *b, *cap = arg(n, v, L"--capture"), *steps = arg(n, v, L"--steps"), *sc = arg(n, v, L"--scale");
    MSG m;
    s_inst = inst;
    InitializeCriticalSection(&s_lock);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    s_hidden = cap || steps || _wgetenv(L"RAW2_NO_WINDOW") != NULL;
    GetModuleFileNameW(NULL, s_own, MAX_PATH);
    if ((e = wcsrchr(s_own, L'\\')) != NULL) *e = 0;
    if (arg(n, v, L"--version")) { out(L"%hs\n", RAW2_VERSION); return 0; }
    if ((a = arg(n, v, L"--check")) != NULL) {
        raw2_disc_job j;
        WCHAR p[MAX_PATH];
        memset(&j, 0, sizeof j);
        j.deep = 1;
        r = raw2_disc_copy(NULL, join(p, a, L"GameData"), &j);
        out(L"%d files missing or wrong%s%s\n", j.bad, j.bad ? L", the first: " : L"", j.name);
        if (code_missing(a)) { out(L"the game's code is not built\n"); r = r ? r : BUILD_FAILED; }
        return r;
    }
    if (n > 1 && !wcscmp(v[1], L"--prepare") && (b = arg(n, v, L"--to")) != NULL) {     /* RecompLauncher (recomplauncher.json): [--game=<iso>], not given when it was used before */
        s_quiet = 1; s_job_build = 1;
        for (i = 2; i < n; i++) if (!wcsncmp(v[i], L"--game=", 7) && v[i][7]) GetFullPathNameW(v[i] + 7, MAX_PATH, s_iso, NULL);
        GetFullPathNameW(b, MAX_PATH, s_folder, NULL);
        if (same_version(s_folder)) { out(L"progress 1 Already built\n"); return 0; }
        r = folder_ok(s_folder) ? work() : RAW2_DISC_WRITE;
        if (r == RAW2_DISC_NOT_IMAGE || r == RAW2_DISC_OTHER || r == RAW2_DISC_DAMAGED) out(L"wrong-input game %s\n", s_result_msg);
        out(L"%s\n", s_result_msg[0] ? s_result_msg : s_msg);
        return r;
    }
    if (n > 2 && !wcscmp(v[1], L"--play")) {                    /* the same: start the game in that folder, end when it ends */
        WCHAR exe[MAX_PATH], cmd[MAX_PATH + 4];
        STARTUPINFOW si = { sizeof si };
        PROCESS_INFORMATION pi;
        DWORD code = 1;
        GetFullPathNameW(v[2], MAX_PATH, s_folder, NULL);
        swprintf_s(cmd, MAX_PATH + 4, L"\"%s\"", join(exe, s_folder, GAME_EXE));
        if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, s_folder, &si, &pi)) return 1;
        AllowSetForegroundWindow(pi.dwProcessId);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        return (int)code;
    }
    if ((a = arg(n, v, L"--install")) != NULL && (b = arg(n, v, L"--to")) != NULL) {
        int lnk = arg(n, v, L"--shortcut") != NULL;
        s_quiet = 1;
        s_opt_movies = arg(n, v, L"--movies") != NULL;
        s_opt_shortcut = lnk;
        GetFullPathNameW(a, MAX_PATH, s_iso, NULL);
        GetFullPathNameW(b, MAX_PATH, s_folder, NULL);
        r = folder_ok(s_folder) ? work() : RAW2_DISC_WRITE;
        out(L"install %s (%d): %s\n", r ? L"failed" : L"done", r, s_result_msg[0] ? s_result_msg : s_msg);
        return r;
    }
    if ((a = arg(n, v, L"--updated")) != NULL) { after_update(a); update_tidy(s_own); }
    else if (!cap && (!s_hidden || steps) && hand_over()) return 0;
    if (s_hidden && !cap && !steps) return 0;                   /* (a test that came here by way of the game) */
    make_window(s_hidden ? (sc ? _wtof(sc) / 100 : 1) : 0);
    if (cap || steps) {
        a = arg(n, v, L"--folder");
        if (!a) first_page();
        else {
            set_folder(a);
            ini_get(s_folder, L"iso", s_iso);
            logo_from_folder(s_folder);
            if (installed(s_folder)) { s_msg[0] = 0; enter_main(); } else { s_iso[0] = 0; go(P_INSTALL); }
        }
        if ((b = arg(n, v, L"--iso")) != NULL) set_iso(b);
        update_look(0);
        refresh();
        if (steps) return run_steps(steps);
        for (i = 1; i < n - 2 && _wcsicmp(v[i], L"--capture"); i++) {}
        return i < n - 2 && capture_page(cap, v[i + 2]) ? 0 : 1;
    }
    first_page();
    ShowWindow(s_wnd, show == SW_HIDE ? SW_SHOWNORMAL : show);
    update_look(0);
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
