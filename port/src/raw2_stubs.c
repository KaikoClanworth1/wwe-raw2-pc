/* What the crash reporter and the memory figures ask of areas this port does not have (the game's heap counters): "not known". */
#include <string.h>
#include <stdint.h>
#include "raw2_log.h"

int  raw2_game_heap_stats(uint64_t *used, uint64_t *peak, uint32_t *allocs) { (void)used; (void)peak; (void)allocs; return 0; }
uint64_t raw2_guest_ram_bytes(void) { return 64ull << 20; }

/* The runtime's debugging window for a raw frame buffer and its Windows movie player: not used (the game's own
 * XMV decoder plays the movies into its own textures). */
void xbox_FramebufferWindowSet(uint32_t va, uint32_t pitch) { (void)va; (void)pitch; }
void xbox_FramebufferWindowStart(void) {}
int  xbox_VideoIsPlaying(void) { return 0; }
int  xbox_VideoPlayFile(const char *path) { (void)path; return 0; }
