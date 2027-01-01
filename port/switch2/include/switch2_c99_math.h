/* C99 float math declarations Newlib hides in the game's GNU89 mode.
This header is not rewritten for LP64, so long keeps its 64-bit meaning
and matches Newlib's lrintf and lroundf. */
#ifndef SWITCH2_C99_MATH_H
#define SWITCH2_C99_MATH_H

float cosf(float);
float sinf(float);
float tanf(float);
float acosf(float);
float asinf(float);
float atanf(float);
float atan2f(float, float);
float expf(float);
float exp2f(float);
float logf(float);
float log2f(float);
float log10f(float);
float powf(float, float);
float fmodf(float, float);
float hypotf(float, float);
float cbrtf(float);
float remainderf(float, float);
float copysignf(float, float);
float fminf(float, float);
float fmaxf(float, float);
float sinhf(float);
float coshf(float);
float tanhf(float);
long int lrintf(float);
long int lroundf(float);

#endif
