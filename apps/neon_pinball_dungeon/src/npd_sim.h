/* Neon Pinball Dungeon — simulation API (physics, roguelike, boss, FX pools).
 * Pure C11. 60 Hz tick x 8 substeps = 480 Hz rigid-body integration. */
#ifndef NPD_SIM_H
#define NPD_SIM_H

#include "npd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NPD_TICK_DT (1.0f / 60.0f)
#define NPD_SUBSTEPS 8

/* Stage names (UTF-8, also referenced by HUD renderer). */
const char *npd_stage_name(int stage);
const char *npd_stage_subtitle(int stage);
const char *npd_mod_name(int mod);
const char *npd_mod_desc(int mod, int level);
const char *npd_mod_tag(int mod);

/* Lifecycle */
void npd_sim_reset(npd_sim_t *s, uint32_t seed);
void npd_sim_start_attract(npd_sim_t *s, uint32_t seed);
void npd_sim_start_run(npd_sim_t *s, uint32_t seed, int demo);
void npd_sim_start_stage(npd_sim_t *s, int stage);
void npd_sim_choose_card(npd_sim_t *s, int card_index);
void npd_sim_next_loop(npd_sim_t *s);
int npd_sim_progress(const npd_sim_t *s);
int npd_sim_choose_best_card(const npd_sim_t *s);

/* Deterministic RNG (xorshift32) */
uint32_t npd_sim_rand(npd_sim_t *s);
float npd_sim_randf(npd_sim_t *s); /* [0,1) */

/* One fixed 60 Hz game tick. dt = 1/60. `in` may be NULL (no input). */
void npd_sim_tick(npd_sim_t *s, const npd_sim_input_t *in);

/* Read-only queries */
int npd_sim_active_balls(const npd_sim_t *s);
int npd_sim_core_enemies_alive(const npd_sim_t *s);
int npd_sim_total_enemies_alive(const npd_sim_t *s);
const npd_enemy_t *npd_sim_boss_core(const npd_sim_t *s);
const npd_enemy_t *npd_sim_boss_shoulder(const npd_sim_t *s, int which);

/* Deterministic AI that produces a sim input for a tick (used by demo mode
 * and by the headless showcase / tests). */
void npd_sim_ai_input(npd_sim_t *s, npd_sim_input_t *io);

/* Self-test hooks ---------------------------------------------------- */
/* Directly apply an impulse to a flipper (test helper). */
void npd_sim_test_flip_set(npd_sim_t *s, int which, float angle);
/* Find an active enemy index by kind (or -1). */
int npd_sim_find_enemy(const npd_sim_t *s, int kind);
/* Directly damage an enemy via the standard damage pipeline (test helper). */
void npd_sim_test_hit(npd_sim_t *s, int enemy_index, float px, float py,
                      float dir_x, float dir_y, float speed, float base_dmg,
                      int ball_id, int crit_force);

#ifdef __cplusplus
}
#endif

#endif /* NPD_SIM_H */
