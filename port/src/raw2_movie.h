/* raw2_movie.h - the game's movies (docs/movies.md) */
#ifndef RAW2_MOVIE_H
#define RAW2_MOVIE_H
#include <stdint.h>
/* The picture of the movie texture at this guest address (physical), w x h BGRA, or NULL: then the texture's own memory
 * is right. *serial changes with the picture. For the renderer (g_nv2a_movie_pixels); game thread. */
const uint32_t *raw2_movie_pixels(uint32_t address, uint32_t w, uint32_t h, uint32_t *serial);
/* Before the game runs: its disc is not copied to its "hard disk" any more, older copies go. */
void raw2_movie_boot(void);
#endif
