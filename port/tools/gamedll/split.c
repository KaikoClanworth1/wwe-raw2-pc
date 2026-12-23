/* Linked into a release's exe only: the game's code is in raw2_game.dll (port/src/raw2_gamecode.c).
 * That DLL has no C library of its own and uses this exe's, through these. They are exported under names of their own, and the
 * DLL's import library gives them back the usual ones: asked to export "sin" itself, lld takes C++'s sin(float) for it, or ties
 * the name to the exporting function (sin: jmp sin; the first use never ends). kit.py checks every export's address. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
extern const int raw2_split;
const int raw2_split = 1;
#define F(name) double raw2_c_##name(double x) { return name(x); }
F(sin) F(cos) F(exp2) F(log2)
double raw2_c_atan2(double y, double x) { return atan2(y, x); }
double raw2_c_ldexp(double x, int e) { return ldexp(x, e); }
void *raw2_c_calloc(size_t n, size_t s) { return calloc(n, s); }
void *raw2_c_memcpy(void *a, const void *b, size_t n) { return memcpy(a, b, n); }
void *raw2_c_memset(void *a, int c, size_t n) { return memset(a, c, n); }
int _setjmp(void *);
extern void *const raw2_split_keep;
void *const raw2_split_keep = (void *)_setjmp;          /* (cannot be wrapped; a C name that nothing else is like: exported as it is) */
