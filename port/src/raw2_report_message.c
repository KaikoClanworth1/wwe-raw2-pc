/* The message after a crash: "<game> --crashed "<crash file>"", started by the crashed
 * game (raw2_report_crash.c) as a program of its own, so that nothing depends on the
 * broken one. One button makes the report zip and shows it in its folder. */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raw2_reportzip.h"

static int s_answer;
static LRESULT CALLBACK msg_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL))
        s_answer = LOWORD(wp), DestroyWindow(w);
    else if (m == WM_CLOSE)
        s_answer = IDCANCEL, DestroyWindow(w);
    else if (m == WM_DESTROY)
        PostQuitMessage(0);
    else if (m == WM_CTLCOLORSTATIC)
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    else
        return DefWindowProcA(w, m, wp, lp);
    return 0;
}

static int message(const char *text, const char *button, const char *close)
{
    WNDCLASSA wc = { 0 };
    UINT dpi = GetDpiForSystem();
    HFONT font = CreateFontA(-MulDiv(10, (int)dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    HWND w, c;
    MSG msg;
#define D(v) MulDiv(v, (int)dpi, 96)
    RECT r = { 0, 0, D(460), D(210) };
    wc.lpfnWndProc = msg_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "raw2_crashed";
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    s_answer = IDCANCEL;
    w = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "WWE RAW 2", WS_CAPTION | WS_SYSMENU,
                        (GetSystemMetrics(SM_CXSCREEN) - (r.right - r.left)) / 2, (GetSystemMetrics(SM_CYSCREEN) - (r.bottom - r.top)) / 2,
                        r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    c = CreateWindowA("STATIC", text, WS_CHILD | WS_VISIBLE, D(24), D(20), D(412), D(130), w, NULL, wc.hInstance, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, 0);
    c = CreateWindowA("BUTTON", close, WS_CHILD | WS_VISIBLE | WS_TABSTOP, D(346), D(164), D(90), D(30), w, (HMENU)(uintptr_t)IDCANCEL, wc.hInstance, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, 0);
    if (button) {
        c = CreateWindowA("BUTTON", button, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, D(176), D(164), D(160), D(30), w,
                          (HMENU)(uintptr_t)IDOK, wc.hInstance, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)font, 0);
    }
    ShowWindow(w, SW_SHOW);
    SetForegroundWindow(w);
    SetFocus(c);
#ifdef MESSAGE_TEST
    MESSAGE_TEST(w);
#endif
    while (GetMessageA(&msg, NULL, 0, 0) > 0)
        if (!IsDialogMessageA(w, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
#undef D
    return s_answer;
}

int raw2_crashed_main(const char *command_line)
{
    const char *p = strstr(command_line, "--crashed"), *q;
    const char *test = getenv("RAW2_NO_WINDOW");
    char file[MAX_PATH] = "", folder[MAX_PATH], zip[MAX_PATH], text[900], arg[MAX_PATH + 20], *s;
    int hidden = test && *test && *test != '0';
    if (!p)
        return 0;
    if ((p = strchr(p, '"')) != NULL && (q = strchr(p + 1, '"')) != NULL && q - p < MAX_PATH)
        strncpy_s(file, sizeof file, p + 1, (size_t)(q - p - 1));
    GetModuleFileNameA(NULL, folder, MAX_PATH);
    if ((s = strrchr(folder, '\\')) != NULL)
        *s = 0;
    if (hidden) {
        raw2_reportzip_make(folder, "Crash", file, zip, sizeof zip);
        return 1;
    }
    if (message("The game stopped because of an error.\n\nIt wrote down what happened. Make a report file to send, so that it can be fixed.\n\n"
                "The report has the game's logs, a description of the PC and the last picture. Your name is taken out of it, and nothing is sent by itself.",
                "Make a report file", "Close") != IDOK)
        return 1;
    if (raw2_reportzip_make(folder, "Crash", file, zip, sizeof zip)) {
        sprintf_s(arg, sizeof arg, "/select,\"%s\"", zip);
        ShellExecuteA(NULL, "open", "explorer.exe", arg, NULL, SW_SHOWNORMAL);
        sprintf_s(text, sizeof text, "The report file is ready:\n\n%s\n\nIts folder is open now. Send that file along with what you were doing.", zip);
    } else {
        sprintf_s(text, sizeof text, "The report file could not be written.\n\nThe folder with the logs is:\n%s\\Logs", folder);
    }
    message(text, NULL, "Close");
    return 1;
}
