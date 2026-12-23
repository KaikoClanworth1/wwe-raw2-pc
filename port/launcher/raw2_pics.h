/* raw2_pics - pictures for the launcher: the RAW 2 logo from the player's own disc, resampling, the
 * icon made of it, PNG files. Nothing of the disc is built in. Pixels are 0xAARRGGBB, top row first. */
#ifndef RAW2_PICS_H
#define RAW2_PICS_H
#include <windows.h>
#include <stdint.h>

typedef struct { uint32_t *px; int w, h; } pic;
void pic_free(pic *p);
/* any size to any size (Catmull-Rom, widened when shrinking; transparent pixels carry no colour) */
pic  pic_resize(const pic *s, int w, int h);
void pic_over(pic *dst, const pic *src, int x, int y);          /* src over dst */

/* The game's logo: Title0.dds, 512 x 256 with transparency, in TexOther.fpk. read: that file's bytes. */
typedef int (*pic_read)(void *ctx, uint32_t off, void *buf, uint32_t n);
int  pic_logo(pic_read read, void *ctx, pic *out);

/* The icon: the logo on the red ball (as on the Xbox dashboard) from 40 px up, the W alone below. */
#define ICON_N 9
extern const int k_icon_px[ICON_N];                             /* 16 .. 256 */
typedef struct { uint8_t *data[ICON_N]; uint32_t size[ICON_N]; } icon_set;
int  icon_make(const pic *logo, icon_set *s);
void icon_free(icon_set *s);
HICON icon_handle(const icon_set *s, int px);                   /* for a window */
int  icon_into_exe(const WCHAR *exe, const icon_set *s);        /* icon group 1 of a program that is not running */

uint8_t *pic_png(const pic *p, int alpha, uint32_t *size);      /* stored, not packed; free() it */
int  pic_save_png(const pic *p, const WCHAR *file);
#endif
