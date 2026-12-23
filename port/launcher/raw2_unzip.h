/* Unpacking an update (raw2_unzip.c). Nothing is written before every name and place in the zip has been looked at. */
#ifndef RAW2_UNZIP_H
#define RAW2_UNZIP_H
#include <windows.h>
#include <stdint.h>
enum { UNZIP_OK, UNZIP_DAMAGED, UNZIP_NAME, UNZIP_WRITE, UNZIP_STOPPED };
#define UNZIP_MAX 200
typedef struct {
    int n;                                      /* the files, without the zip's one top folder, with '\' */
    WCHAR name[UNZIP_MAX][120];
    uint64_t bytes;                             /* unpacked */
    WCHAR bad[120];                             /* the name that was refused */
} unzip_list;
/* A relative path that can only be below the folder it is put in: plain parts, no drive, "..", stream or device name. */
int raw2_unzip_safe(const WCHAR *name);
/* to == NULL: only look. ok(name): may this file come (after raw2_unzip_safe)? progress may be NULL. */
int raw2_unzip(const WCHAR *zip, const WCHAR *to, int (*ok)(const WCHAR *name), unzip_list *list,
               void (*progress)(void *u, uint64_t done, uint64_t total, const WCHAR *name), volatile LONG *cancel);
#endif
