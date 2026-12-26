#include "cpr_math.h"
int cpr_limit(int n, int lo, int hi) { return n < lo ? lo : n > hi ? hi : n; }
float cpr_clip(float n, float lo, float hi) { return n < lo ? lo : n > hi ? hi : n; }
float cpr_root(float n) {
    if (n <= 0)
        return 0;
#if defined(__riscv) && defined(__riscv_flen) && __riscv_flen >= 32
    float s;
    __asm__("fsqrt.s %0, %1" : "=f"(s) : "f"(n));
    return s;
#else
    float s = 1;
    while (s * s < n)
        s *= 2;
    for (int i = 0; i < 4; i++)
        s = 0.5f * (s + n / s);
    return s;
#endif
}
/* Constant-fold the original Bhaskara formula, including -0 at 180 degrees.
 * Every numerator and denominator is exactly representable in binary32. */
#define PRODUCT(d) (((d) % 180) * (180 - (d) % 180))
#define SINE(d) (((d) < 180 ? 4.f : -4.f) * PRODUCT(d) / (40500 - PRODUCT(d)))
#define TEN(d) SINE(d), SINE(d+1), SINE(d+2), SINE(d+3), SINE(d+4), \
               SINE(d+5), SINE(d+6), SINE(d+7), SINE(d+8), SINE(d+9)
static const float sine[360] = {
    TEN(0),   TEN(10),  TEN(20),  TEN(30),  TEN(40),  TEN(50),  TEN(60),  TEN(70),  TEN(80),
    TEN(90),  TEN(100), TEN(110), TEN(120), TEN(130), TEN(140), TEN(150), TEN(160), TEN(170),
    TEN(180), TEN(190), TEN(200), TEN(210), TEN(220), TEN(230), TEN(240), TEN(250), TEN(260),
    TEN(270), TEN(280), TEN(290), TEN(300), TEN(310), TEN(320), TEN(330), TEN(340), TEN(350)
};
#undef TEN
#undef SINE
#undef PRODUCT

float cpr_sine(int degrees) {
    if ((unsigned)degrees < 360u)
        return sine[degrees];
    /* For |degrees| <= 2^31 the rounded-up reciprocal adds at most
     * 1/512 to the quotient, below 1/360. RV32 needs just mulhu + shift. */
    uint32_t d = degrees < 0 ? 0u - (uint32_t)degrees : (uint32_t)degrees;
    uint32_t turns = (uint32_t)((d * ((1ULL << 40) / 360 + 1)) >> 40);
    d -= turns * 360;
    return sine[degrees < 0 && d ? 360 - d : d];
}
uint32_t cpr_rand(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}
