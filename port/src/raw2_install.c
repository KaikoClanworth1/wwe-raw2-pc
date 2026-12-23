/**
 * No game files yet, or the game's code not built: the launcher gets them from the player's own disc image (port/launcher).
 *
 *   "WWE RAW 2.exe" --install <image.iso>    the same without it, into GameData beside this program:
 *                                            progress on stdout; exit codes in raw2_disc.h
 */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>

#include "raw2.h"
#include "raw2_disc.h"

static void on_progress(void *user, uint64_t done, uint64_t total, const WCHAR *name)
{
    int pct = total ? (int)(done * 100 / total) : 0, *shown = (int *)user;
    if (pct != *shown) { printf("install %d%% %ls\n", pct, name); fflush(stdout); *shown = pct; }
}

/* Before anything else (main.c). 1: the game's files are there; 0: end the program with *code. */
int raw2_install_check(const char *game_dir, int *code)
{
    WCHAR dir[MAX_PATH], exe[MAX_PATH], *e;
    int n = 0, i;
    WCHAR **v = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!MultiByteToWideChar(CP_ACP, 0, game_dir, -1, dir, MAX_PATH - 20)) dir[0] = 0;
    for (i = 1; i + 1 < n; i++)
        if (!wcscmp(v[i], L"--install")) {
            raw2_disc d;
            raw2_disc_job j;
            int shown = -1, r = raw2_disc_open(&d, v[i + 1]);
            memset(&j, 0, sizeof j);
            j.progress = on_progress; j.user = &shown;
            if (!r) r = raw2_disc_copy(&d, dir, &j);
            raw2_disc_close(&d);
            printf("install %s (%d): %d files written\n", r ? "failed" : "done", r, j.copied);
            fflush(stdout);
            *code = r;
            return 0;
        }
    LocalFree(v);
    wcscpy_s(exe, MAX_PATH, dir);
    wcscat_s(exe, MAX_PATH, L"\\default.xbe");
    *code = 1;
    if (GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) {
        int raw2_gamecode_ready(char *why, int n);
        char why[200] = "";
        if (raw2_gamecode_ready(why, sizeof why)) return 1;
        raw2_log("boot", "PROBLEM: %s: the launcher builds it", why);
    } else raw2_log("boot", "no game files in %s: the launcher installs them", game_dir);
    if (getenv("RAW2_NO_WINDOW")) return 0;             /* a test run never asks */
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    if ((e = wcsrchr(exe, L'\\')) != NULL) e[1] = 0;
    wcscat_s(exe, MAX_PATH, L"WWE RAW 2 Launcher.exe");
    if ((INT_PTR)ShellExecuteW(NULL, L"open", exe, NULL, NULL, SW_SHOWNORMAL) <= 32)
        MessageBoxW(NULL, L"The game is not ready yet. Start \"WWE RAW 2 Launcher.exe\": it finishes the installation.\n\n"
                    L"If it is missing, unpack the whole download again.", L"WWE RAW 2", MB_ICONINFORMATION);
    return 0;
}
