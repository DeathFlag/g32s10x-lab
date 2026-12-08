#ifndef SANDBOX_SPARKS_H
#define SANDBOX_SPARKS_H

/*
 * Hot visual ejecta.
 *
 * Sparks are the fiery, short-lived debris of an impact. They are deliberately
 * *not* bodies, and the reason is the same one that keeps the near tracer out of
 * the far view: cost has to match what the thing contributes.
 *
 * A body participates in every gravity sum, every collision test and every merge.
 * A spark contributes none of that -- it carries no mass worth conserving, lives
 * about a second and a half, and exists to make a collision look like it released
 * energy. Putting 200 of them in the N-body loop would multiply the frame's
 * physics cost by four for something that cannot affect any body's trajectory.
 *
 * So each spark feels one acceleration, from the single dominant body, and then
 * coasts. That is not a shortcut: it is the correct physics for a particle small
 * enough that the rest of the scene is a smooth field, and it is O(1) per spark.
 *
 * Real physics is preserved where it matters. Sparks are spawned from the impact
 * with the momentum the collision actually had, they are pulled by the same G,
 * and they are drawn additively so what the player sees is where they really
 * are.
 *
 * No SDK dependency: this builds for the board and for the host regression.
 */

#include <stdint.h>

#include "sandbox_sim.h"
#include "sandbox_view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Enough to fill a collision with light, few enough that the per-frame cost is
 * noise next to one body's impostor. */
enum { SANDBOX_MAX_SPARKS = 192, SB_MAX_STEAM = 16 };

typedef struct {
    sb_vec3_t pos;
    sb_vec3_t vel;
    float life;  /* seconds remaining; <= 0 means the slot is free */
    float life0; /* seconds it started with, for the colour ramp */
    float size;  /* radius in world units, so it scales with the camera */
    float heat;  /* 0..1 initial temperature, scales brightness */
    uint32_t anchor_id;
    uint8_t steam, tidal_gas;
} sb_spark_t;

typedef struct {
    sb_vec3_t pos, velocity;
    float radius, age, heat;
} sb_ember_cloud_t;

typedef struct {
    sb_spark_t spark[SANDBOX_MAX_SPARKS];
    unsigned live, steam, tidal_gas;
    float tide_delay;
    sb_vec3_t wave_origin, wave_normal;
    float wave_age, wave_size;
    int wave_on_surface, nova;
    sb_vec3_t wave_velocity;
    sb_ember_cloud_t embers[SB_MAX_SHATTER_BURSTS];
    unsigned ember_count;
} sb_sparks_t;

void sb_sparks_clear(sb_sparks_t *s);

/*
 * Spawn a burst at `origin`, thrown outward at `speed` with `spread` of random
 * scatter. `count` is clamped to the free capacity, so a caller can ask for a
 * burst on every collision without tracking how full the pool is.
 *
 * `bias_dir` (may be zero) tilts the velocities along one direction, which is
 * how the ejecta of a grazing impact ends up trailing rather than radiating
 * evenly. `rng` is passed in so a seed still reproduces a scene exactly.
 */
void sb_sparks_burst(sb_sparks_t *s, sb_rng_t *rng, sb_vec3_t origin,
                     sb_vec3_t bias_dir, float speed, float spread,
                     unsigned count);

void sb_sparks_impact(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *impact);
void sb_sparks_shatter(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *burst);
void sb_sparks_gas_tides(sb_sparks_t *s, sb_rng_t *rng, const sb_world_t *w, float dt);

/*
 * Advance every live spark and retire the expired ones.
 *
 * `attractor` is the index of the body whose field the sparks feel, or -1 for
 * straight-line motion. Only that one body pulls: see the header comment.
 */
void sb_sparks_step(sb_sparks_t *s, const sb_world_t *w, int attractor,
                    float dt);

/*
 * Draw into a viewport sub-rectangle.
 *
 * Additive blending: a spark adds its light to whatever is underneath, so one
 * crossing the planet's limb brightens it instead of punching a hole in it. The
 * colour ramps orange -> deep red as the spark cools, and the size falls with
 * it, which is what makes a burst decay instead of just disappearing.
 *
 * A spark never renders below one pixel: a particle that vanishes between two
 * frames reads as a dropped frame rather than as cooling.
 */
void sb_sparks_render(const sb_sparks_t *s, const sb_view_t *v, uint16_t *pixels,
                      unsigned stride, const sb_viewport_t *vp);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_SPARKS_H */
