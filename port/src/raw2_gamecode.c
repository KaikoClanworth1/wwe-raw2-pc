/* Where the translated game code is (docs/install-build.md).
 *
 * In the developer's build it is inside this exe. In a release it is not: the launcher builds raw2_game.dll from the
 * player's own default.xbe, with the compiler that comes with the download, and this exe loads it on first use
 * (delay load). The DLL reads this exe's thread-local registers at fixed places, so it fits one exact exe only:
 * it says which (raw2_game_for), and it is checked here before any of it runs. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "raw2_log.h"

extern const int raw2_split;                            /* 1 in a release (port/tools/gamedll/split.c) */
const int raw2_split_none = 0;
#pragma comment(linker, "/alternatename:raw2_split=raw2_split_none")

static uint64_t s_lo, s_hi;

/* The exe's link time: the icon the launcher puts in later does not change it. */
static unsigned long exe_stamp(void)
{
    const char *b = (const char *)GetModuleHandleW(NULL);
    return ((const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew))->FileHeader.TimeDateStamp;
}

/* 1: the game's code is here and fits. 0: not; `why` says it in a few words for the log. */
int raw2_gamecode_ready(char *why, int n)
{
    WCHAR p[MAX_PATH], *e;
    const char *b;
    const unsigned *made_for;
    HMODULE m;
    if (!raw2_split) return 1;
    GetModuleFileNameW(NULL, p, MAX_PATH);
    if ((e = wcsrchr(p, L'\\')) != NULL) e[1] = 0;
    if (wcslen(p) + 16 > MAX_PATH) { sprintf_s(why, (size_t)n, "the folder's name is too long"); return 0; }
    wcscat_s(p, MAX_PATH, L"raw2_game.dll");            /* from this folder and nowhere else; the delay load then finds it loaded */
    m = LoadLibraryExW(p, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) { sprintf_s(why, (size_t)n, "raw2_game.dll did not load (error %lu)", GetLastError()); return 0; }
    made_for = (const unsigned *)GetProcAddress(m, "raw2_game_for");
    if (!made_for || *made_for != exe_stamp()) {
        sprintf_s(why, (size_t)n, "raw2_game.dll was built for another version (%08X, this is %08lX)", made_for ? *made_for : 0, exe_stamp());
        return 0;
    }
    b = (const char *)m;
    s_lo = (uint64_t)(uintptr_t)b;
    s_hi = s_lo + ((const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew))->OptionalHeader.SizeOfImage;
    return 1;
}

/* Is this address in the game's code, when that is a DLL of its own? (crash reports) */
int raw2_gamecode_has(uint64_t addr, uint64_t *base)
{
    if (base) *base = s_lo;
    return addr >= s_lo && addr < s_hi;
}
