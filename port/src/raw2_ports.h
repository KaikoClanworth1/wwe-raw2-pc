/* Reports and suggestions to "Kaiko's Ports", the owner's page (docs/ports.md).
 * Plain C and Windows calls only: the launcher links it. Every call here waits for the network, so call from a
 * thread of your own. Nothing is sent except by these calls, and they are made only when the player presses a button.
 * All text is UTF-8. `folder` is the game's folder; the receipts are in <folder>\sent_reports.txt. */
#ifndef RAW2_PORTS_H
#define RAW2_PORTS_H
#ifdef __cplusplus
extern "C" {
#endif

#define RAW2_PORTS_IMAGES 5
#define RAW2_PORTS_REPLY_IMAGES 3

typedef struct {
    const char *folder;
    const char *app;                            /* "launcher" or "game"; NULL: launcher */
    int suggestion;                             /* 1: an idea. `problem` is its title, `what` the idea; no logs go with it */
    const char *problem;                        /* needed */
    const char *happens, *what, *before, *contact;      /* NULL or "" when not given */
    int logs;                                   /* 1: with the logs (no pictures, no memory, no names) */
    const char *image[RAW2_PORTS_IMAGES];       /* files the player chose: png, jpg, webp, 5 MB each */
    int images;
} raw2_ports_report;

typedef struct {
    int ok;
    int status;                                 /* HTTP status, 0: no answer */
    char code[32];                              /* the server's word for a refusal ("too_many") */
    char error[400];                            /* a sentence for the player when ok is 0, plain text */
    char id[40];                                /* of the new report */
    int seen_before;                            /* reports about the same problem before this one */
    int receipt_lost;                           /* sent, but the receipt could not be written down */
} raw2_ports_answer;

typedef struct {
    char id[40], secret[128];
    int suggestion;
    char problem[208];
    /* filled by raw2_ports_refresh; state "" before */
    char state[20], question[2100], note[2100], version[64], received[24], date[16];
    int replies;
} raw2_ports_receipt;

int raw2_ports_send(const raw2_ports_report *r, raw2_ports_answer *a);
int raw2_ports_list(const char *folder, raw2_ports_receipt *list, int max);          /* newest first; no network */
int raw2_ports_refresh(raw2_ports_receipt *list, int n, raw2_ports_answer *a);       /* at most 100 at once */
int raw2_ports_reply(const raw2_ports_receipt *r, const char *text, const char *const *image, int images, raw2_ports_answer *a);
int raw2_ports_forget(const char *folder, const char *id);                           /* off the player's own list only */
const char *raw2_ports_state_text(const raw2_ports_receipt *r, char *out, int n);    /* what to tell the player */

#ifdef __cplusplus
}
#endif
#endif
