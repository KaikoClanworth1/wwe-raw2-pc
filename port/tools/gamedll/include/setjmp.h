/* The port's own <setjmp.h> for the translated game code: see math.h. Size and alignment are those of the
 * x64 Windows jmp_buf. _setjmp is the exe's (its longjmp goes with it); the compiler knows the name and passes
 * the frame, as with Microsoft's header. */
#ifndef RAW2_GAME_SETJMP_H
#define RAW2_GAME_SETJMP_H
typedef struct { unsigned long long part[2]; } __attribute__((aligned(16))) raw2_setjmp_float128;
typedef raw2_setjmp_float128 jmp_buf[16];
int _setjmp(jmp_buf);
#define setjmp _setjmp
#endif
