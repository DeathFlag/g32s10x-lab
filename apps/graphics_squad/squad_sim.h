#ifndef GRAPHICS_SQUAD_SIM_H
#define GRAPHICS_SQUAD_SIM_H

#include <stdbool.h>
#include <stdint.h>

enum {
    SQUAD_STEP_HZ = 50,
    SQUAD_ALLIES = 4,
    SQUAD_ENEMIES = 12,
    SQUAD_SHOTS = 40,
    SQUAD_EFFECTS = 24,
    SQUAD_WAVES = 4,
};

typedef enum {
    SQUAD_VANGUARD, SQUAD_MARKSMAN, SQUAD_PULSE, SQUAD_SUPPORT,
    SQUAD_SCOUT, SQUAD_SENTINEL, SQUAD_BULWARK, SQUAD_BOSS,
} squad_actor_kind_t;

typedef enum {
    SQUAD_DEPLOY, SQUAD_FIGHT, SQUAD_ADVANCE, SQUAD_VICTORY, SQUAD_DEFEAT,
} squad_phase_t;

typedef enum {
    SQUAD_FX_HIT, SQUAD_FX_BREAK, SQUAD_FX_BURST, SQUAD_FX_HEAL, SQUAD_FX_ORDER,
} squad_effect_kind_t;

typedef struct {
    float x, y, z;
    float vx, vz;
    float heading;      /* Radians from +z toward +x. */
    uint16_t hp, max_hp;
    uint16_t shot_wait, skill_wait, stun, cast_ticks;
    uint8_t kind, active, hit_flash;
} squad_actor_t;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    uint16_t ttl;
    uint8_t active, enemy, kind, target, damage;
} squad_shot_t;

typedef struct {
    float x, y, z, radius;
    uint8_t active, kind;
    uint16_t age, duration;
} squad_effect_t;

typedef struct {
    float eye_x, eye_y, eye_z;
    float aim_x, aim_y, aim_z;
    float focal_scale;  /* Multiply by viewport width to obtain focal length. */
    float chase;        /* 0 for high oblique, 1 for behind-the-squad. */
} squad_camera_t;

typedef struct {
    float x, z;
    uint16_t hold;
} squad_order_t;

typedef struct {
    squad_actor_t allies[SQUAD_ALLIES];
    squad_actor_t enemies[SQUAD_ENEMIES];
    squad_shot_t shots[SQUAD_SHOTS];
    squad_effect_t effects[SQUAD_EFFECTS];
    squad_order_t orders[SQUAD_ALLIES];
    squad_camera_t camera;
    uint32_t frame, cycle;
    uint16_t phase_ticks;
    uint8_t wave;       /* 1 to SQUAD_WAVES. */
    uint8_t phase;      /* squad_phase_t */
    uint8_t selected;   /* Allied actor index, 0 to SQUAD_ALLIES - 1. */
    uint8_t fade;       /* 0 clear to 255 black. */
} squad_sim_t;

void squad_sim_init(squad_sim_t *sim);
void squad_sim_step(squad_sim_t *sim);
bool squad_sim_command(squad_sim_t *sim, unsigned ally, float x, float z);

#endif
