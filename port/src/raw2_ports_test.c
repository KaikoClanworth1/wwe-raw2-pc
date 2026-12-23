/* raw2_ports.c from the command line, for port/tools/ports_test.py and a private server on this PC:
 *   raw2_ports_test <folder> send|send-nologs|idea <problem> <what> [contact] [picture ...]
 *   raw2_ports_test <folder> list | reply <id> <text> [picture ...] | forget <id> */
#include <stdio.h>
#include <string.h>
#include "raw2_ports.h"
int main(int argc, char **argv)
{
    static raw2_ports_receipt l[200];
    raw2_ports_answer a = { 0 };
    char t[2400];
    int i, n, ok = 0;
    if (argc < 3) return 2;
    if ((!strncmp(argv[2], "send", 4) || !strcmp(argv[2], "idea")) && argc >= 5) {
        raw2_ports_report r = { argv[1] };
        r.suggestion = argv[2][0] == 'i';
        r.logs = !strcmp(argv[2], "send");
        r.problem = argv[3]; r.what = argv[4]; r.happens = "once"; r.before = "Played a \"match\"\nthen \\quit";
        if (argc > 5) r.contact = argv[5];
        for (i = 6; i < argc && r.images < RAW2_PORTS_IMAGES; i++) r.image[r.images++] = argv[i];
        ok = raw2_ports_send(&r, &a);
    } else if (!strcmp(argv[2], "list")) {
        n = raw2_ports_list(argv[1], l, 200);
        ok = raw2_ports_refresh(l, n, &a);
        for (i = 0; i < n; i++) printf("%s|%s|%s|%s|%s\n", l[i].id, l[i].suggestion ? "S" : "R", l[i].state, l[i].problem, raw2_ports_state_text(&l[i], t, sizeof t));
    } else if (!strcmp(argv[2], "reply") && argc >= 5) {
        n = raw2_ports_list(argv[1], l, 200);
        for (i = 0; i < n && strcmp(l[i].id, argv[3]); i++) ;
        if (i < n) ok = raw2_ports_reply(&l[i], argv[4], (const char *const *)argv + 5, argc - 5, &a);
    } else if (!strcmp(argv[2], "forget") && argc >= 4) a.ok = ok = raw2_ports_forget(argv[1], argv[3]);
    printf("=%d|%d|%s|%s|%s|%d|%d\n", ok, a.status, a.code, a.error, a.id, a.seen_before, a.receipt_lost);
    return !ok;
}
