/* Neon Pinball Dungeon — deterministic single-precision math helpers.
 * Pure C11, zero libm dependency (host, wasm32, and G32S107 RV32 identical). */
#ifndef NPD_MATH_H
#define NPD_MATH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NPD_PI 3.14159265358979323846f

float npd_sin(float x);
float npd_cos(float x);
float npd_sqrt(float x);
float npd_atan2(float y, float x);
float npd_floor(float x);
float npd_fmod(float x, float y);

static inline float npd_absf(float x) { return x < 0.f ? -x : x; }
static inline float npd_minf(float a, float b) { return a < b ? a : b; }
static inline float npd_maxf(float a, float b) { return a > b ? a : b; }
static inline float npd_clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float npd_lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float npd_saturate(float v) { return npd_clampf(v, 0.f, 1.f); }
static inline float npd_smooth(float t) { t = npd_saturate(t); return t * t * (3.f - 2.f * t); }
static inline int npd_clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline int npd_iround(float x) { return (int)(x >= 0.f ? x + 0.5f : x - 0.5f); }

#ifdef __cplusplus
}
#endif

#endif
