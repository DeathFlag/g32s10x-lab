#ifndef MOUNTAIN_RAY_WIRE_H
#define MOUNTAIN_RAY_WIRE_H
#include <stdint.h>

enum {
    RT_GRID = 64,
    RT_TILE = 32,
    RT_CELLS = RT_GRID * RT_GRID,
    RT_PIXELS = RT_TILE * RT_TILE,
    RT_BANDS = 8,
    RT_SIDES = 16,
    RT_FACETS = RT_BANDS * RT_SIDES,
    RT_AIR = -32768
};
enum { RT_STONE = 0, RT_MEADOW, RT_SNOW, RT_TREE, RT_ITEM };
enum { RT_HELLO = 0x4d520101, RT_READY, RT_JOB, RT_ABI = 0x4d520104 };
typedef struct {
    uint8_t ground[RT_CELLS];  /* Height in 1/48 world units above -0.5, plus one. Zero is sky. */
    uint8_t surface[RT_CELLS]; /* Upper five bits: cover in 1/16 units. Lower three: material. */
} mtn_ray_scene_t;
static inline int mtn_ray_height(const mtn_ray_scene_t *s, int i)
{
    return s->ground[i] ? ((int)s->ground[i] - 1) * 8 / 3 - 64 : RT_AIR;
}
typedef struct {
    uint32_t ticket;
    int16_t light[3], eye[3], ore[3], radius;
    uint8_t sky_low[3], sky_high[3], key, phase, detail, winter;
} mtn_ray_job_t;
typedef struct {
    uint8_t blocked[RT_PIXELS], ambient[RT_PIXELS], green[RT_PIXELS];
    uint16_t reflection[RT_PIXELS], ore[RT_FACETS];
    uint32_t rays, hits, refl_hits, refl_sky;
} mtn_ray_tile_t;
typedef struct {
    mtn_ray_scene_t scene;
    mtn_ray_tile_t tile;
    uint32_t cycles, done;
} mtn_ray_shared_t;
typedef struct {
    uint32_t abi, address, bytes;
} mtn_ray_hello_t;
#if !defined(__cplusplus)
_Static_assert(sizeof(mtn_ray_hello_t)==12 && sizeof(mtn_ray_job_t)==36 &&
               sizeof(mtn_ray_tile_t)==5392 && sizeof(mtn_ray_shared_t)==13592,"RT_ABI layout");
#endif
void mountain_trace_tile(const mtn_ray_scene_t *, const mtn_ray_job_t *, mtn_ray_tile_t *);
#endif
