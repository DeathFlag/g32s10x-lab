#ifndef SANDBOX_SAVER_H
#define SANDBOX_SAVER_H

#include "sandbox_render.h"
#include "sandbox_sparks.h"

typedef enum {
    SB_SAVER_OFF, SB_SAVER_CHAOS, SB_SAVER_3BODY
} sb_saver_mode_t;

typedef enum {
    SB_SAVER_CONTINUE, SB_SAVER_TIMEOUT, SB_SAVER_CORE_LOST, SB_SAVER_STARS_MERGED,
    SB_SAVER_STAR_ESCAPED, SB_SAVER_PLANET_LOST
} sb_saver_restart_t;

enum { SB_SAVER_FAMILIES = 4, SB_SAVER_REFILL_THRESHOLD = 7 };

typedef struct {
    sb_world_t world;
    sb_clock_t clock;
    sb_trails_t trails;
    sb_sparks_t sparks;
    sb_rng_t rng, spark_rng;
    sb_saver_mode_t mode;
    unsigned family, rounds, used_families[2];
    uint32_t core_id, planet_id;
    uint64_t age_us, refill_at_us, restart_at_us;
    sb_saver_restart_t pending;
    sb_vec3_t focus;
    float distance, initial_yaw;
} sb_saver_t;

typedef struct {
    unsigned refilled, recycled;
    sb_saver_restart_t restarted;
} sb_saver_update_t;

void sb_saver_start(sb_saver_t *saver, sb_saver_mode_t mode);
sb_saver_update_t sb_saver_update(sb_saver_t *saver, uint32_t wall_us);
sb_camera_t sb_saver_camera(sb_saver_t *saver, const sb_viewport_t *vp, float wall_dt);
unsigned sb_saver_opacity(const sb_saver_t *saver); /* Q5 scene blend */
const char *sb_saver_name(sb_saver_mode_t mode);
const char *sb_saver_family(const sb_saver_t *saver);
const char *sb_saver_restart_name(sb_saver_restart_t reason);

#endif
