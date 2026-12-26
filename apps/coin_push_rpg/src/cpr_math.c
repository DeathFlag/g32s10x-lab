#include "cpr_math.h"
int cpr_limit(int n, int lo, int hi) { return n < lo ? lo : n > hi ? hi : n; }
float cpr_clip(float n, float lo, float hi) { return n < lo ? lo : n > hi ? hi : n; }
float cpr_root(float n) {
    if (n <= 0)
        return 0;
    float s = 1;
    while (s * s < n)
        s *= 2;
    for (int i = 0; i < 4; i++)
        s = 0.5f * (s + n / s);
    return s;
}
// Bhaskara's approximation, one turn = 360.
float cpr_sine(int degrees) {
    int d = degrees % 360;
    if (d < 0)
        d += 360;
    float sign = d >= 180 ? -1.f : 1.f;
    d %= 180;
    float u = (float)d * (180 - d);
    return sign * 4 * u / (40500 - u);
}
uint32_t cpr_rand(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}
