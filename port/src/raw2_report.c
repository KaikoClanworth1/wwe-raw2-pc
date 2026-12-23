/* A report made while the game runs: F8, or raw2_report_save from the menu.
 *
 * What only the running game knows is put into Logs\now\ (state.txt,
 * threads.txt, picture.png), then raw2_reportzip_make packs it with the rest.
 * F8 is read on a thread of its own, so a report can be made of a game that
 * stands still. The input is always recorded (Logs\input_<when>.rec, a few
 * KB a minute): port/tools/report_open.py says how to play it back.
 *
 * Tests: RAW2_TEST_REPORT_AT=<seconds>.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raw2_log.h"
#include "raw2_reportzip.h"

extern volatile DWORD g_raw2_game_tid;
extern void nv2a_gpu_toast(const char *text, int ms);
extern HWND nv2a_gpu_window(void);

static int write_text(const char *path, const char *text, size_t n)
{
    FILE *f;
    if (fopen_s(&f, path, "wb") || !f)
        return 0;
    fwrite(text, 1, n, f);
    fclose(f);
    return 1;
}

int raw2_report_write_state(const char *path)
{
    static char b[200 * 1024], part[16000];
    raw2_text t = { b, 0, sizeof b };
    raw2_put(&t, "Version: %s\nBuild: %s\n%.1f s after the start, frame %lu, %.1f pictures a second, %ld problems so far\n\nWhere in the game:\n",
             raw2_version_text(), raw2_build_id(), raw2_uptime(), raw2_frame_count(), raw2_fps(), raw2_problem_count());
    raw2_trail_state_text(part, sizeof part);
    raw2_put(&t, "%s", part);
    raw2_trail_tail(part, sizeof part, 60);
    raw2_put(&t, "\nThe last events:\n%s", part);
    raw2_system_text(part, sizeof part);
    raw2_put(&t, "\nThe PC:\n%s", part);
    raw2_put(&t, "\nControllers:\n");
    {
        extern void raw2_report_controllers(char *out, size_t n);
        raw2_report_controllers(part, sizeof part);
        raw2_put(&t, "%s", part);
    }
    raw2_put(&t, "\nThe threads now:\n");
    raw2_put_threads(&t, g_raw2_game_tid);
    return write_text(path, b, t.n);
}

static char s_last[MAX_PATH];
const char *raw2_report_last_path(void) { return s_last; }

/* Any thread. On the game's own there is no next frame to wait for: the last finished one is taken. */
int raw2_report_save(const char *category, const char *details, char *zip_path, int n)
{
    static volatile LONG busy;
    extern int raw2_save_last_frame(const char *path);
    char dir[MAX_PATH], path[MAX_PATH], zip[MAX_PATH];
    double t0 = raw2_uptime();
    int ok, i, before = raw2_screenshot_count();
    if (zip_path && n)
        zip_path[0] = 0;
    if (InterlockedExchange(&busy, 1))
        return 0;
    sprintf_s(dir, MAX_PATH, "%s\\now", raw2_log_dir());
    CreateDirectoryA(dir, NULL);
    sprintf_s(path, MAX_PATH, "%s\\picture.png", dir);
    DeleteFileA(path);
    if (GetCurrentThreadId() == g_raw2_game_tid) {
        raw2_save_last_frame(path);
    } else if (raw2_screenshot(path)) {
        for (i = 0; i < 60 && raw2_screenshot_count() == before; i++)
            Sleep(25);              /* (a game that stands still shows no next frame: no picture) */
    }
    sprintf_s(path, MAX_PATH, "%s\\state.txt", dir);
    raw2_report_write_state(path);
    raw2_input_record_flush();
    raw2_trail("report", "%s: %.80s", category ? category : "", details ? details : "");
    raw2_log_flush();
    ok = raw2_reportzip_make(raw2_exe_dir(), category, details, zip, sizeof zip);
    sprintf_s(path, MAX_PATH, "%s\\picture.png", dir);
    DeleteFileA(path);
    sprintf_s(path, MAX_PATH, "%s\\state.txt", dir);
    DeleteFileA(path);
    RemoveDirectoryA(dir);
    if (ok) {
        strcpy_s(s_last, sizeof s_last, zip);
        if (zip_path)
            strcpy_s(zip_path, (rsize_t)n, zip);
        raw2_log("report", "saved in %.1f s: %s", raw2_uptime() - t0, zip);
    } else {
        raw2_problem("report", "the report could not be written");
    }
    InterlockedExchange(&busy, 0);
    return ok;
}

static DWORD WINAPI key_thread(LPVOID arg)
{
    const char *at = getenv("RAW2_TEST_REPORT_AT");
    double when = at ? atof(at) : 0;
    int was = 0, beat = 0;
    (void)arg;
    for (;;) {
        Sleep(40);
        if (++beat % 25 == 0)
            raw2_input_record_flush();
        if (when > 0 && raw2_uptime() >= when) {
            when = 0;
            raw2_report_save("Test", "RAW2_TEST_REPORT_AT", NULL, 0);
        }
        if (!raw2_is_test_run() && GetForegroundWindow() && GetForegroundWindow() == nv2a_gpu_window()) {
            int down = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
            if (down && !was) {
                char zip[MAX_PATH];
                nv2a_gpu_toast("Making a report...", 8000);
                if (raw2_report_save("F8", "", zip, sizeof zip))
                    nv2a_gpu_toast("Report saved in Logs\\reports", 4000);
                else
                    nv2a_gpu_toast("The report could not be saved", 4000);
            }
            was = down;
        }
    }
}

void raw2_report_init(void)
{
    char path[MAX_PATH];
    const char *s = strrchr(raw2_log_session(), '\\');
    HANDLE h = CreateThread(NULL, 0, key_thread, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
    if (s && raw2_setting_int("log", "input", 1) && !getenv("RAW2_INPUT_RECORD")) {
        sprintf_s(path, MAX_PATH, "%s\\input_%.15s.rec", raw2_log_dir(), s + 9);      /* (after "\session_") */
        raw2_log_keep(raw2_log_dir(), "input_*.rec", 3);
        raw2_input_record_begin(path);
    }
}
