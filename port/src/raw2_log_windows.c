/* raw2_log_windows - what Windows itself wrote down about a run that was cut off (raw2_log.c: check_previous).
 *
 * A run can end with no word of its own: a crash where the port's handler never runs (a driver ending the process, a "fail
 * fast"), Windows closing it as not responding, the graphics driver restarted, the PC going off. Windows keeps a line for
 * each of these in its event logs, readable by any user: the start of the next run reads them, since the run before began,
 * and the problems log says what they say. (A report from Kaiko's Ports, 21 Dec 2026: two runs ended in Season mode with
 * nothing in the port's log.)
 *   Application 1000  Application Error   this program crashed: in which module, with which code
 *   Application 1002  Application Hang    Windows ended it as not responding
 *   System 4101       Display             the graphics driver stopped responding and was restarted
 *   System 41         Kernel-Power        the PC went off without shutting down
 */
#include <windows.h>
#include <winevt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the value of <Data Name='name'>value</Data> in an event's XML */
static void field(const WCHAR *xml, const WCHAR *name, char *out, int n)
{
    WCHAR key[64];
    const WCHAR *s, *e;
    out[0] = 0;
    swprintf_s(key, 64, L"Name='%s'>", name);
    if (!(s = wcsstr(xml, key))) {
        swprintf_s(key, 64, L"Name=\"%s\">", name);
        if (!(s = wcsstr(xml, key))) return;
    }
    s += wcslen(key);
    if (!(e = wcschr(s, L'<'))) return;
    WideCharToMultiByte(CP_UTF8, 0, s, (int)(e - s), out, n - 1, NULL, NULL);
    out[min((int)(e - s), n - 1)] = 0;
}

/* the time of the event, local, hh:mm:ss */
static void when(const WCHAR *xml, char *out, int n)
{
    const WCHAR *s = wcsstr(xml, L"SystemTime='");
    SYSTEMTIME u, l;
    out[0] = 0;
    if (!s && !(s = wcsstr(xml, L"SystemTime=\""))) return;
    memset(&u, 0, sizeof u);
    if (swscanf_s(s + 12, L"%hu-%hu-%huT%hu:%hu:%hu", &u.wYear, &u.wMonth, &u.wDay, &u.wHour, &u.wMinute, &u.wSecond) == 6
        && SystemTimeToTzSpecificLocalTime(NULL, &u, &l))
        sprintf_s(out, n, "%02u:%02u:%02u", l.wHour, l.wMinute, l.wSecond);
}

static int put(char *out, int n, int k, const char *fmt, const char *a, const char *b, const char *c, const char *d)
{
    if (k < n) k += snprintf(out + k, (size_t)(n - k), fmt, a, b, c, d);
    return k < n ? k : n;
}

/* Fills `out` with what Windows says about this program and the PC since `since` (UTC), or leaves it empty. */
void raw2_windows_says(FILETIME since, char *out, int n)
{
    static const struct { const WCHAR *log, *query; } k_q[] = {
        { L"Application", L"*[System[(EventID=1000 or EventID=1002) and TimeCreated[@SystemTime>='%s']]]" },
        { L"System", L"*[System[((EventID=4101 and Provider[@Name='Display']) or (EventID=41 and Provider[@Name='Microsoft-Windows-Kernel-Power'])) and TimeCreated[@SystemTime>='%s']]]" },
    };
    char exe[MAX_PATH], *own;
    WCHAR q[400], t[40], *xml = NULL;
    SYSTEMTIME s;
    int i, k = 0, shown = 0;
    out[0] = 0;
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    own = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    FileTimeToSystemTime(&since, &s);
    swprintf_s(t, 40, L"%04u-%02u-%02uT%02u:%02u:%02u.000Z", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
    for (i = 0; i < 2 && shown < 3; i++) {
        EVT_HANDLE r, ev[8];
        DWORD got = 0, j;
        swprintf_s(q, 400, k_q[i].query, t);
        r = EvtQuery(NULL, k_q[i].log, q, EvtQueryChannelPath | EvtQueryForwardDirection);
        if (!r) continue;
        while (shown < 3 && EvtNext(r, 8, ev, 2000, 0, &got) && got) {
            for (j = 0; j < got; j++) {
                DWORD need = 0, props = 0;
                EvtRender(NULL, ev[j], EvtRenderEventXml, 0, NULL, &need, &props);
                if (need && (xml = (WCHAR *)realloc(xml, need)) != NULL && EvtRender(NULL, ev[j], EvtRenderEventXml, need, xml, &need, &props)
                    && shown < 3) {
                    char app[100], mod[100], code[20], off[24], at[12];
                    when(xml, at, sizeof at);
                    if (wcsstr(xml, L"<EventID>1000<") || wcsstr(xml, L">1000</EventID>")) {
                        field(xml, L"AppName", app, sizeof app);
                        if (_stricmp(app, own)) { EvtClose(ev[j]); continue; }
                        field(xml, L"ModuleName", mod, sizeof mod);
                        field(xml, L"ExceptionCode", code, sizeof code);
                        field(xml, L"FaultingOffset", off, sizeof off);
                        k = put(out, n, k, "%s%s Windows: the program crashed in %s (code 0x%s", k ? "; " : "", at, mod, code);
                        k = put(out, n, k, ", at +%s)%s%s%s", off, "", "", "");
                        shown++;
                    } else if (wcsstr(xml, L">1002<")) {
                        field(xml, L"AppName", app, sizeof app);
                        if (_stricmp(app, own)) { EvtClose(ev[j]); continue; }
                        k = put(out, n, k, "%s%s Windows: it stopped responding and was closed%s%s", k ? "; " : "", at, "", "");
                        shown++;
                    } else if (wcsstr(xml, L">4101<")) {
                        k = put(out, n, k, "%s%s Windows: the graphics driver stopped responding and was restarted%s%s", k ? "; " : "", at, "", "");
                        shown++;
                    } else if (wcsstr(xml, L">41<")) {
                        k = put(out, n, k, "%s%s Windows: the PC went off without shutting down%s%s", k ? "; " : "", at, "", "");
                        shown++;
                    }
                }
                EvtClose(ev[j]);
            }
        }
        EvtClose(r);
    }
    free(xml);
}
