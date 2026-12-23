/* The port's own <intrin.h> for the translated game code: see math.h. The compiler's takes in some hundred headers for
 * processors nobody is asked to have, for every file anew. These are functions the compiler makes itself. */
#ifndef RAW2_GAME_INTRIN_H
#define RAW2_GAME_INTRIN_H
#include <emmintrin.h>
unsigned __int64 __readgsqword(unsigned long);
long _InterlockedExchangeAdd(long volatile *, long);
long _InterlockedCompareExchange(long volatile *, long, long);
long _InterlockedExchange(long volatile *, long);
unsigned char _BitScanForward(unsigned long *, unsigned long);
unsigned char _BitScanReverse(unsigned long *, unsigned long);
unsigned __int64 __rdtsc(void);
void _ReadWriteBarrier(void);
void __debugbreak(void);
#endif
