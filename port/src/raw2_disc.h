/* raw2_disc - the player's disc image: is it the right one, what is on it, and copying it out.
 *
 * Plain C and Win32, no need of the game: the launcher and the game's --install both use it. The image
 * is opened for reading only. Paths are wide, so that any folder name works.
 * Every file is checked against raw2_files.inc (name, size and checksum of the discs'
 * files: the European and the American one hold the same), so a damaged image is told from a good one and a repair knows what is wrong. */
#ifndef RAW2_DISC_H
#define RAW2_DISC_H
#include <windows.h>
#include <stdint.h>

enum {                              /* also the exit codes of --install */
    RAW2_DISC_OK = 0,
    RAW2_DISC_NOT_IMAGE = 2,        /* cannot be opened, or no Xbox disc in it */
    RAW2_DISC_OTHER = 3,            /* another game, or another release of this one */
    RAW2_DISC_WRITE = 4,            /* a file could not be written */
    RAW2_DISC_FULL = 5,             /* not enough room */
    RAW2_DISC_CANCELLED = 6,
    RAW2_DISC_DAMAGED = 7,          /* cut short, unreadable, or a file's checksum is wrong */
    RAW2_DISC_MISSING = 9           /* (check only) files are missing or wrong */
};

enum { RAW2_EUROPE = 1, RAW2_USA = 2 };

typedef struct { WCHAR path[128]; uint32_t sector, size; } raw2_disc_file;     /* path: "Movie\\Vs\\x.xmv" */
typedef struct {
    HANDLE   iso;
    uint64_t base, iso_size, total;
    int      n, cap;
    int      same_game;             /* with RAW2_DISC_OTHER: it is WWE RAW 2, but a release not known here */
    int      region;                /* RAW2_EUROPE or RAW2_USA */
    char     why[200];              /* with RAW2_DISC_OTHER and same_game: raw2_xbe_why */
    raw2_disc_file *files;
} raw2_disc;

typedef struct {
    int      deep;                  /* 1: files already there are checked by content, not only by size */
    volatile LONG *cancel;
    void   (*progress)(void *user, uint64_t done, uint64_t total, const WCHAR *name);
    void    *user;
    /* results */
    int      copied, bad;           /* files written; files that were missing or wrong */
    uint64_t need;                  /* bytes to write (known before the first is written) */
    WCHAR    name[128];             /* the file it stopped at */
} raw2_disc_job;

int  raw2_disc_open(raw2_disc *d, const WCHAR *iso);        /* OK, NOT_IMAGE, OTHER or DAMAGED; close it in every case */
void raw2_disc_close(raw2_disc *d);
int  raw2_disc_find(const raw2_disc *d, const WCHAR *path); /* index, or -1 */
int  raw2_disc_read(const raw2_disc *d, int file, uint32_t off, void *buf, uint32_t n);

/* Copy what is missing or wrong into `data` (the GameData folder, made when needed). Each file is
 * written under another name and takes its place when it is whole; default.xbe is last, so its presence
 * says the copy was finished. With d = NULL nothing is written: OK or MISSING (job->bad files). */
int  raw2_disc_copy(const raw2_disc *d, const WCHAR *data, raw2_disc_job *job);
int  raw2_disc_remove(const WCHAR *data);                   /* delete the disc's files again, and nothing else */

uint64_t raw2_disc_room(const WCHAR *dir);                  /* bytes free where this folder is or will be */
int  raw2_xbe_is_ours(const void *xbe, size_t size);        /* RAW2_EUROPE, RAW2_USA, or 0 */
void raw2_xbe_why(const void *xbe, size_t size, char *out, int len);   /* what differs, when it is 0 (numbers and names only) */
#endif
