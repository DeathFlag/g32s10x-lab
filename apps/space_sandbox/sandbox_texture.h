#ifndef SANDBOX_TEXTURE_H
#define SANDBOX_TEXTURE_H

/*
 * Equirectangular (latitude/longitude) texture sampling.
 *
 * A sphere's surface maps to a rectangle: u runs around the equator and is
 * periodic, v runs pole to pole and is not. Baking to that layout is the
 * cheapest way to get surface detail onto a body without a mesh, and it matches
 * what the Python bake tool writes out.
 *
 * No SDK dependency: the same code runs on the board and in the host tests.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint16_t *pixels; /* row-major RGB565, height rows of width texels */
    unsigned width;
    unsigned height;
} sb_texture_t;

/*
 * Nearest-neighbour sample at (u, v).
 *
 * u wraps: 1.0 is the same meridian as 0.0, and negative values wrap too.
 * v clamps to [0, 1], so a coordinate past a pole repeats the edge row instead
 * of wrapping to the other hemisphere.
 *
 * Returns 0 for a null or empty texture, and never reads outside the buffer for
 * NaN coordinates.
 */
uint16_t sb_texture_sample(const sb_texture_t *t, float u, float v);

/* Convenience: the (u, v) of a point on a sphere centred at the origin, given a
 * unit normal. Longitude comes from atan2, latitude from the y component. */
/**
 * @brief Build the lookup tables used by sb_texture_uv_from_normal.
 *
 * Optional but recommended: without it the tables are built on first use, which
 * costs one frame. Call once at startup.
 */
void sb_texture_init(void);

/**
 * @brief Convert a sphere surface normal to equirectangular texture coordinates.
 *
 * u wraps (longitude), v clamps (latitude). The implementation uses lookup
 * tables with linear interpolation instead of libm's atan2f/asinf, because those
 * two calls dominated the per-pixel cost of the far render path on this board.
 * The regression pins both coordinates to within one texel of a 512x256 map.
 */
void sb_texture_uv_from_normal(const sb_texture_t *t, float nx, float ny,
                               float nz, float *u, float *v);

/* Hot-path helpers. Initialize the tables before using either of these.
 * The surface sampler takes a valid texture, a unit normal and spin in [0, 1). */
float sb_sqrt_unit(float x);
uint16_t sb_texture_surface(const sb_texture_t *t, float nx, float ny,
                            float nz, float spin);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_TEXTURE_H */
