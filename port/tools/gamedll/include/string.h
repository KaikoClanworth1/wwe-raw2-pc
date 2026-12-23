/* The port's own <string.h> for the translated game code: see math.h. */
#ifndef RAW2_GAME_STRING_H
#define RAW2_GAME_STRING_H
#include <stddef.h>
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
#endif
