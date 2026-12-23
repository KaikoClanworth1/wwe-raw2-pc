/* Part of raw2_launcher.c: building the game's code on the player's PC (docs/install-build.md).
 *
 * A download holds no code of the game. Its "WWE RAW 2.exe" is the port's own program and loads raw2_game.dll, which is
 * made here from the player's own GameData\default.xbe with what lies in the folder "build":
 *   build\kit.txt                       version=, for=<which exe: its link time>, translate=<which translation>
 *   build\translate\python.exe ...      default.xbe -> C (port/tools/gamedll/translate.py)
 *   build\llvm\bin\clang.exe, lld-link.exe, build\include, game_dll.c, raw2_game_tls.h, game_link.def, exe.lib, k32.lib
 * Work folder: build_work in the game's folder; gone when it is done. What is finished in it is kept when the build is
 * stopped, so the next try goes on there. raw2_game.txt says what the DLL was built for, and its checksum (Repair).
 * The developer's own exe has the game's code inside: code_missing() is then 0 and nothing here runs.
 *
 * Tests: RAW2_BUILD_AFFINITY=<hex> (and idle priority), RAW2_BUILD_JOBS=<n>, RAW2_BUILD_STOP_AFTER=<n files>. */
#define GAME_DLL L"raw2_game.dll"
#define GAME_REC L"raw2_game.txt"
#define KIT      L"build"
#define WORK     L"build_work"
#define BUILD_FAILED 11
#define BUILD_ROOM (450ull << 20)               /* the kit's copy, the work folder and the DLL */
enum { AT_TRANSLATED = 400, AT_COMPILED = 970, AT_ALL = 1000 };     /* where each step ends in the bar */

static HANDLE s_job;                            /* every program started here ends with the launcher, whatever happens */

static int read_key(const WCHAR *file, const char *key, char *o, int n)        /* "key=value" lines */
{
    char l[200];
    size_t k = strlen(key);
    FILE *f = NULL;
    *o = 0;
    if (_wfopen_s(&f, file, L"rb") || !f) return 0;
    while (!*o && fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == '=') { l[strcspn(l, "\r\n")] = 0; strncpy_s(o, n, l + k + 1, _TRUNCATE); }
    fclose(f);
    return *o != 0;
}

static int exe_look(const WCHAR *exe, char stamp[9])            /* its link time; 1: it wants raw2_game.dll (it says so in its imports) */
{
    static const char want[] = "raw2_game.dll";
    static WCHAR last[MAX_PATH];
    static WIN32_FILE_ATTRIBUTE_DATA seen;
    static char last_stamp[9];
    static int answer;
    WIN32_FILE_ATTRIBUTE_DATA a;
    HANDLE h;
    DWORD n, got = 0, i, at;
    char *d;
    stamp[0] = 0;
    if (!GetFileAttributesExW(exe, GetFileExInfoStandard, &a)) return 0;
    if (wcscmp(exe, last) || memcmp(&a, &seen, sizeof a)) {
        answer = 0; last_stamp[0] = 0;
        h = CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) return 0;
        n = a.nFileSizeLow;
        d = (char *)malloc((size_t)n + 1);
        if (d && ReadFile(h, d, n, &got, NULL) && got == n && n > 0x400 && (at = *(DWORD *)(d + 0x3C)) < n - 0x100) {
            sprintf_s(last_stamp, 9, "%08lX", *(DWORD *)(d + at + 8));
            for (i = 0; !answer && i + sizeof want < n; i++) if (d[i] == 'r' && !memcmp(d + i, want, sizeof want)) answer = 1;
        }
        free(d);
        CloseHandle(h);
        wcscpy_s(last, MAX_PATH, exe); seen = a;
    }
    strcpy_s(stamp, 9, last_stamp);
    return answer;
}

static int code_missing(const WCHAR *dir)       /* the game is there, but its code is still to be built, or is another version's */
{
    WCHAR p[MAX_PATH];
    char want[9], have[40];
    if (!exe_look(join(p, dir, GAME_EXE), want)) return 0;
    if (!is_file(join(p, dir, GAME_DLL))) return 1;
    return !read_key(join(p, dir, GAME_REC), "for", have, 40) || strcmp(have, want) != 0;
}

static int file_sha(const WCHAR *path, char sum[65])
{
    static uint8_t b[65536];
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t d[32];
    DWORD n;
    int ok = 0, i;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) && !BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0)) {
        for (ok = 1; ok;) { if (!ReadFile(h, b, sizeof b, &n, NULL)) ok = 0; if (!n) break; if (ok && BCryptHashData(hash, b, n, 0)) ok = 0; }
        if (ok && BCryptFinishHash(hash, d, 32, 0)) ok = 0;
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(h);
    for (i = 0; ok && i < 32; i++) sprintf_s(sum + 2 * i, 65 - 2 * i, "%02x", d[i]);
    return ok;
}

static int kit_fits(const WCHAR *dir, const char *stamp)        /* the kit in this folder is the one for that exe */
{
    WCHAR p[MAX_PATH];
    char t[40];
    return read_key(join(p, dir, KIT L"\\kit.txt"), "for", t, 40) && !strcmp(t, stamp);
}

static int copy_tree(const WCHAR *from, const WCHAR *to, uint64_t *done, uint64_t total)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int ok = 1;
    CreateDirectoryW(to, NULL);
    h = FindFirstFileW(join(a, from, L"*"), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..") || !wcscmp(fd.cFileName, L"kit.txt")) continue;
        if (s_cancel || !*join(a, from, fd.cFileName) || !*join(b, to, fd.cFileName)) ok = 0;
        else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = copy_tree(a, b, done, total);
        else if ((ok = CopyFileW(a, b, FALSE)) != 0) on_progress(NULL, *done += fd.nFileSizeLow, total, fd.cFileName);
    } while (ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

/* The kit goes along into the game's folder: Repair can then build the code again without the download. kit.txt is last.
 * RecompLauncher keeps the download, so there it would only be a second copy. */
static int put_kit(const WCHAR *dir)
{
    WCHAR a[MAX_PATH], b[MAX_PATH], p[MAX_PATH];
    char want[9];
    uint64_t done = 0;
    if (same_folder(s_own, dir) || _wgetenv(L"RECOMPLAUNCHER")) return 1;
    if (!exe_look(join(p, dir, GAME_EXE), want) || kit_fits(dir, want) || !kit_fits(s_own, want)) return 1;
    phase(L"Copying the tools that build the game");
    join(a, s_own, KIT); join(b, dir, KIT);
    remove_tree(b);
    if (!copy_tree(a, b, &done, 200ull << 20)) return 0;
    join(p, a, L"kit.txt");
    join(b, b, L"kit.txt");
    return CopyFileW(p, b, FALSE);
}

static HANDLE start_tool(WCHAR *cmd, const WCHAR *cwd, HANDLE io)
{
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    const WCHAR *aff = _wgetenv(L"RAW2_BUILD_AFFINITY");
    if (!s_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION l;
        memset(&l, 0, sizeof l);
        l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        s_job = CreateJobObjectW(NULL, NULL);
        if (s_job) SetInformationJobObject(s_job, JobObjectExtendedLimitInformation, &l, sizeof l);
    }
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = io;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | (aff ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS), NULL, cwd, &si, &pi)) return NULL;
    if (s_job) AssignProcessToJobObject(s_job, pi.hProcess);
    if (aff) SetProcessAffinityMask(pi.hProcess, (DWORD_PTR)wcstoull(aff, NULL, 16));
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
static HANDLE out_file(const WCHAR *path)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    return CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, NULL);
}
static void note_file(const WCHAR *dir, const WCHAR *path, int lines)           /* a tool's words, for the report */
{
    char l[600];
    FILE *f = NULL;
    if (_wfopen_s(&f, path, L"rb") || !f) return;
    while (lines-- > 0 && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; note(dir, L"    %.500hs", l); }
    fclose(f);
}
static void stop_tools(void) { if (s_job) { TerminateJobObject(s_job, 1); CloseHandle(s_job); s_job = NULL; } }

static int build_jobs(uint64_t each)            /* as many at once as there are processors, and memory */
{
    const WCHAR *e = _wgetenv(L"RAW2_BUILD_JOBS");
    MEMORYSTATUSEX m = { sizeof m };
    SYSTEM_INFO si;
    int n;
    GetSystemInfo(&si);
    GlobalMemoryStatusEx(&m);
    n = e ? _wtoi(e) : (int)min((uint64_t)si.dwNumberOfProcessors, m.ullTotalPhys / 2 / each);
    return n < 1 ? 1 : n > 24 ? 24 : n;
}

static int build_translate(const WCHAR *dir, const WCHAR *kit, const WCHAR *work)
{
    WCHAR cmd[2600], ok[MAX_PATH], q[MAX_PATH];
    char b[512], l[200];
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr, h;
    DWORD n, i, code = 1;
    size_t k = 0;
    if (is_file(join(ok, work, L"translated.ok"))) return 0;
    swprintf_s(cmd, 2600, L"\"%s\\translate\\python.exe\" -I -B \"%s\\translate\\translate.py\" \"%s\\GameData\\default.xbe\" \"%s\\translate\\map.zip\" \"%s\" --dll \"%s\\raw2_game_tls.h\" --jobs %d",
               kit, kit, dir, kit, work, kit, build_jobs(300ull << 20));
    if (!CreatePipe(&rd, &wr, &sa, 0)) return BUILD_FAILED;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    h = start_tool(cmd, work, wr);
    CloseHandle(wr);
    if (!h) { note(dir, L"build: could not start the translator (error %lu): %s", GetLastError(), cmd); CloseHandle(rd); return BUILD_FAILED; }
    for (;;) {
        DWORD there = 0;
        if (!PeekNamedPipe(rd, NULL, 0, NULL, &there, NULL)) break;             /* (so that Cancel is heard at once) */
        if (s_cancel) { stop_tools(); break; }
        if (!there) { Sleep(50); continue; }
        if (!ReadFile(rd, b, min(there, sizeof b), &n, NULL)) break;
        for (i = 0; i < n; i++) {
            int x, of;
            if (b[i] != '\n') { if (k < sizeof l - 1) l[k++] = b[i]; continue; }
            l[k] = 0; k = 0;
            if (sscanf_s(l, "PART %d/%d", &x, &of) == 2 && of > 0) on_progress(NULL, (uint64_t)(AT_TRANSLATED * (double)x / of), AT_ALL, L"Translating your copy of the game");
        }
    }
    WaitForSingleObject(h, 10000);
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    CloseHandle(rd);
    if (s_cancel) return RAW2_DISC_CANCELLED;
    if (code) { note(dir, L"build: the translator ended with %lu", code); note_file(dir, join(q, work, L"translate.log"), 60); return BUILD_FAILED; }
    h = out_file(ok);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return 0;
}

typedef struct { WCHAR name[40]; uint32_t size; int state; } c_file;             /* 0 to do, 1 being compiled, 2 done */
static int larger(const void *a, const void *b) { uint32_t x = ((const c_file *)a)->size, y = ((const c_file *)b)->size; return x < y ? 1 : x > y ? -1 : 0; }

/* Every C file to an object file, the largest first. An object is written under another name and renamed when it is whole. */
static int build_compile(const WCHAR *dir, const WCHAR *kit, const WCHAR *work, const char *stamp)
{
    static c_file c[200];
    WCHAR obj[MAX_PATH], gen[MAX_PATH], p[MAX_PATH], t[MAX_PATH], o[MAX_PATH], src[MAX_PATH], cmd[3000];
    HANDLE pr[24], h;
    int of[24], n = 0, i, k, running = 0, jobs = build_jobs(700ull << 20), r = 0, left, made = 0;
    uint64_t all = 0, done = 0;
    WIN32_FIND_DATAW fd;
    const WCHAR *stop = _wgetenv(L"RAW2_BUILD_STOP_AFTER");
    CreateDirectoryW(join(obj, work, L"obj"), NULL);
    join(gen, work, L"gen");
    h = FindFirstFileW(join(p, gen, L"*.c"), &fd);
    if (h == INVALID_HANDLE_VALUE) return BUILD_FAILED;
    do if (n < 199 && wcslen(fd.cFileName) < 40) { wcscpy_s(c[n].name, 40, fd.cFileName); c[n].size = fd.nFileSizeLow; c[n++].state = 0; } while (FindNextFileW(h, &fd));
    FindClose(h);
    qsort(c, (size_t)n, sizeof c[0], larger);
    wcscpy_s(c[n].name, 40, L"game_dll.c"); c[n].size = 1; c[n++].state = 0;     /* the DLL's own few lines, from the kit */
    for (i = 0; i < n; i++) {
        swprintf_s(o, MAX_PATH, L"%s\\%s.obj", obj, c[i].name);
        all += c[i].size;
        if (is_file(o)) { c[i].state = 2; done += c[i].size; }
    }
    left = n;
    for (i = 0; i < n; i++) left -= c[i].state == 2;
    note(dir, L"build: %d of %d files to compile, %d at a time", left, n, jobs);
    while (left > 0 || running) {
        WCHAR said[80];
        DWORD w, code = 1;
        for (i = 0; i < n && running < jobs && !r; i++) {
            if (c[i].state) continue;
            swprintf_s(o, MAX_PATH, L"%s\\%s.tmp", obj, c[i].name);
            swprintf_s(t, MAX_PATH, L"%s\\%s.txt", obj, c[i].name);
            join(src, wcscmp(c[i].name, L"game_dll.c") ? gen : kit, c[i].name);
            /* the same switches as in CMakeLists.txt, raw2_recomp; no header or library of this PC is looked for */
            swprintf_s(cmd, 3000, L"\"%s\\llvm\\bin\\clang.exe\" -c -O2 -w -nostdlibinc -fwrapv -fno-strict-aliasing -msse4.1 -fno-math-errno "
                       L"-DRAW2_GAME_OWN_MEM_OFFSET -DRAW2_GAME_FOR=0x%hsu -I \"%s\\include\" -I \"%s\" \"%s\" -o \"%s\"", kit, stamp, kit, gen, src, o);
            h = out_file(t);
            pr[running] = start_tool(cmd, work, h);
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            if (!pr[running]) { note(dir, L"build: could not start the compiler (error %lu)", GetLastError()); r = BUILD_FAILED; break; }
            c[i].state = 1;
            of[running++] = i;
        }
        swprintf_s(said, 80, L"Building: %d of %d parts done", n - left, n);
        on_progress(NULL, AT_TRANSLATED + (uint64_t)((AT_COMPILED - AT_TRANSLATED) * (double)done / (double)all), AT_ALL, said);
        if (!running) break;
        w = WaitForMultipleObjects((DWORD)running, pr, FALSE, 100);
        if (s_cancel) r = RAW2_DISC_CANCELLED;
        if (r) {                                /* stopped, or one failed: the others go too */
            stop_tools();
            for (i = 0; i < running; i++) { WaitForSingleObject(pr[i], 5000); CloseHandle(pr[i]); }
            return r;
        }
        if (w >= WAIT_OBJECT_0 + (DWORD)running) continue;
        k = (int)(w - WAIT_OBJECT_0); i = of[k];
        GetExitCodeProcess(pr[k], &code);
        CloseHandle(pr[k]);
        pr[k] = pr[--running]; of[k] = of[running];
        swprintf_s(t, MAX_PATH, L"%s\\%s.tmp", obj, c[i].name);
        swprintf_s(o, MAX_PATH, L"%s\\%s.obj", obj, c[i].name);
        if (code || !move_patiently(t, o)) {
            note(dir, L"build: %s: the compiler ended with %lu (error %lu)", c[i].name, code, GetLastError());
            swprintf_s(t, MAX_PATH, L"%s\\%s.txt", obj, c[i].name);
            note_file(dir, t, 20);
            r = BUILD_FAILED;
        } else { c[i].state = 2; done += c[i].size; left--; if (stop && ++made >= _wtoi(stop)) InterlockedExchange(&s_cancel, 1); }
    }
    return r;
}

static int build_link(const WCHAR *dir, const WCHAR *kit, const WCHAR *work, const char *stamp)
{
    WCHAR p[MAX_PATH], rsp[MAX_PATH], dll[MAX_PATH], to[MAX_PATH], said[MAX_PATH], cmd[1200];
    char u[MAX_PATH * 3], sum[65] = "";
    WIN32_FIND_DATAW fd;
    FILE *f = NULL;
    HANDLE h;
    DWORD code = 1;
    on_progress(NULL, AT_COMPILED, AT_ALL, L"Putting it together");
    join(dll, work, GAME_DLL);
    if (_wfopen_s(&f, join(rsp, work, L"link.rsp"), L"wb") || !f) return RAW2_DISC_WRITE;
#define LINE(fmt, a, b) (swprintf_s(p, MAX_PATH, fmt, a, b), WideCharToMultiByte(CP_UTF8, 0, p, -1, u, sizeof u, NULL, NULL), fprintf(f, "\"%s\"\n", u))
    fputs("/nologo\n/dll\n/nodefaultlib\n/entry:DllMain\n/opt:ref\n/opt:icf\n", f);
    LINE(L"/out:%s%s", dll, L"");
    LINE(L"/def:%s%s", kit, L"\\game_link.def");
    LINE(L"%s%s", kit, L"\\exe.lib");
    LINE(L"%s%s", kit, L"\\k32.lib");
    h = FindFirstFileW(join(to, work, L"obj\\*.obj"), &fd);
    if (h != INVALID_HANDLE_VALUE) { do LINE(L"%s\\obj\\%s", work, fd.cFileName); while (FindNextFileW(h, &fd)); FindClose(h); }
#undef LINE
    fclose(f);
    swprintf_s(cmd, 1200, L"\"%s\\llvm\\bin\\lld-link.exe\" \"@%s\"", kit, rsp);
    h = out_file(join(said, work, L"link.txt"));
    {
        HANDLE pr = start_tool(cmd, work, h);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (pr) { WaitForSingleObject(pr, INFINITE); GetExitCodeProcess(pr, &code); CloseHandle(pr); }
    }
    if (code) { note(dir, L"build: the linker ended with %lu", code); note_file(dir, said, 30); return BUILD_FAILED; }
    if (!file_sha(dll, sum)) return BUILD_FAILED;
    DeleteFileW(join(p, dir, GAME_REC));
    if (!move_patiently(dll, join(to, dir, GAME_DLL))) { note(dir, L"build: the DLL could not be put in place (error %lu)", GetLastError()); return RAW2_DISC_WRITE; }
    if (_wfopen_s(&f, p, L"wb") || !f) return RAW2_DISC_WRITE;
    fprintf(f, "for=%s\r\nsha256=%s\r\n", stamp, sum);
    fclose(f);
    return 0;
}

/* After the disc's files and the programs are in place. 0: the game can be played; else s_result_msg says why not. */
static int build_work(const WCHAR *dir)
{
    WCHAR kit[MAX_PATH], work[MAX_PATH], p[MAX_PATH];
    char stamp[9], t[100], u[100], sum[65];
    ULONGLONG t0 = GetTickCount64();
    FILE *f = NULL;
    int r;
    if (!exe_look(join(p, dir, GAME_EXE), stamp)) return 0;
    if (!code_missing(dir)) {
        if (!s_deep) return 0;
        phase(L"Checking the game's program");
        if (read_key(join(p, dir, GAME_REC), "sha256", t, 100) && file_sha(join(p, dir, GAME_DLL), sum) && !strcmp(t, sum)) return 0;
        note(dir, L"repair: " GAME_DLL L" is damaged: built again");
    }
    if (kit_fits(dir, stamp)) join(kit, dir, KIT);
    else if (kit_fits(s_own, stamp)) join(kit, s_own, KIT);
    else {
        wcscpy_s(s_result_msg, 400, L"The tools that build the game are not here (the folder \"build\"). Unpack the whole download again and start the launcher in it.");
        return NO_PROGRAM;
    }
    join(work, dir, WORK);
    if (read_key(join(p, work, L"kit.txt"), "for", t, 100) && strcmp(t, stamp)) {
        /* begun or left by another version: its translation fits when the translator is the same one, the rest does not */
        remove_tree(work);
    }
    CreateDirectoryW(work, NULL);
    read_key(join(p, kit, L"kit.txt"), "translate", u, 100);
    if (_wfopen_s(&f, join(p, work, L"kit.txt"), L"wb") || !f) { wcscpy_s(s_result_msg, 400, L"Windows does not let the launcher write to the game's folder."); return RAW2_DISC_WRITE; }
    fprintf(f, "for=%s\r\ntranslate=%s\r\n", stamp, u);
    fclose(f);
    if (raw2_disc_room(dir) < (150ull << 20)) {
        wcscpy_s(s_result_msg, 400, L"There is not enough room to build the game: 150 MB must be free on the game's drive. Make room and go on from here.");
        return RAW2_DISC_FULL;
    }
    phase(L"Building the game for this PC");
    note(dir, L"build: for %hs", stamp);
    r = build_translate(dir, kit, work);
    if (!r) r = build_compile(dir, kit, work, stamp);
    if (!r && s_cancel) r = RAW2_DISC_CANCELLED;
    if (!r) r = build_link(dir, kit, work, stamp);
    stop_tools();
    if (!r) { on_progress(NULL, AT_ALL, AT_ALL, L""); remove_tree(work); note(dir, L"build: done in %llu s", (GetTickCount64() - t0) / 1000); return 0; }
    if (r == RAW2_DISC_CANCELLED) wcscpy_s(s_result_msg, 400, L"Stopped. What was built stays, so the next try goes on from there.");
    else wcscpy_s(s_result_msg, 400, L"Building the game failed. Try again: it goes on from there. If it fails again, start the launcher in the game's folder and choose Report a Problem.");
    note(dir, L"build: result %d after %llu s", r, (GetTickCount64() - t0) / 1000);
    return r;
}
