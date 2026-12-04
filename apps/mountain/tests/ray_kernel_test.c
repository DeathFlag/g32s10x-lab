/* Host regression for the integer kernel compiled into the V0 firmware.
 * From app/mountain: cc -std=c11 -I. tests/ray_kernel_test.c mountain_ray_kernel.c -o /tmp/ray-test
 */
#include "mountain_ray_wire.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static mtn_ray_scene_t scene;
static mtn_ray_tile_t tile;

int main(void)
{
    memset(scene.ground, 25, sizeof(scene.ground)); /* Flat ground at world height zero. */
    mtn_ray_job_t view = {.eye = {-1250, 100, 0},
                          .light = {127, 15, 0},
                          .key = 220,
                          .detail = 1,
                          .phase = 1,
                          .sky_low = {100, 160, 210},
                          .sky_high = {30, 80, 180}};
    const unsigned p = 16 * RT_TILE + 13;
    mountain_trace_tile(&scene, &view, &tile);
    assert(tile.rays == RT_PIXELS * 14 && !tile.hits && tile.refl_sky == RT_PIXELS);
    assert(!tile.blocked[p] && tile.ambient[p] == 255);

    for (int z = 0; z < RT_GRID; ++z)
        scene.surface[z * RT_GRID + 32] = 240 | RT_TREE;
    mountain_trace_tile(&scene, &view, &tile);
    assert(tile.blocked[p] == 14 && tile.ambient[p] < 255 && tile.green[p] > 0);
    assert(tile.refl_hits && tile.refl_sky);
    unsigned facing_wall = tile.reflection[p];
    view.eye[0] = 1250;
    mountain_trace_tile(&scene, &view, &tile);
    assert(tile.reflection[p] != facing_wall);
    view.light[0] = -127;
    mountain_trace_tile(&scene, &view, &tile);
    assert(tile.blocked[p] == 0);

    view.detail = 0;
    view.phase = 0;
    mountain_trace_tile(&scene, &view, &tile);
    mtn_ray_tile_t baseline = tile;
    assert(baseline.rays == RT_PIXELS * 6 && baseline.blocked[p] == 0);
    for (unsigned phase = 1; phase <= 255; ++phase) {
        view.phase = (uint8_t)phase;
        mountain_trace_tile(&scene, &view, &tile);
        assert(memcmp(&tile, &baseline, sizeof(tile)) == 0);
    }
    view.light[0] = 127;
    mountain_trace_tile(&scene, &view, &tile);
    assert(tile.blocked[p] == 14);

    memset(&scene, 0, sizeof(scene));
    mountain_trace_tile(&scene, &view, &tile);
    assert(!tile.rays);
    puts("PASS sky, soft shadow, foliage bounce, reflected terrain and camera/light reversal, stable BASE sampling at every phase");
}
