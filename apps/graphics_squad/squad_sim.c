#include "squad_sim.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

enum {
    DEPLOY_TICKS = 70,
    ADVANCE_TICKS = 84,
    VICTORY_TICKS = 5 * SQUAD_STEP_HZ,
    DEFEAT_TICKS = 3 * SQUAD_STEP_HZ,
    FADE_TICKS = 30,
    ORDER_TICKS = 190,
};

typedef struct {
    float speed, range, keep, shot_speed, radius;
    uint16_t hp, cadence, skill_cadence;
    uint8_t damage;
} role_t;

static const role_t roles[] = {
    [SQUAD_VANGUARD] = {3.6f, 4.7f, 2.9f, 16.0f, .47f, 218, 18, 113, 17},
    [SQUAD_MARKSMAN] = {3.05f, 10.0f, 7.4f, 27.0f, .40f, 132, 24, 130, 22},
    [SQUAD_PULSE]    = {3.32f, 6.7f, 5.0f, 20.0f, .40f, 158, 22, 123, 15},
    [SQUAD_SUPPORT]  = {3.25f, 7.3f, 5.9f, 22.0f, .40f, 171, 24, 118, 11},
    [SQUAD_SCOUT]    = {2.58f,  4.1f, 2.9f, 11.2f, .42f,  67, 43, 0,    7},
    [SQUAD_SENTINEL] = {1.75f,  5.5f, 4.1f, 10.5f, .55f, 102, 46, 0,   10},
    [SQUAD_BULWARK]  = {1.22f,  7.0f, 5.3f,  9.4f, .68f, 172, 58, 0,   13},
    [SQUAD_BOSS]     = {1.03f, 12.2f, 7.7f, 12.5f, 1.12f, 925, 32, 128, 16},
};

static const float wave_z[SQUAD_WAVES] = {7.9f, 14.1f, 21.1f, 28.6f};
static const float lane[SQUAD_ALLIES] = {-.65f, -2.55f, 2.42f, .85f};
static const float rear[SQUAD_ALLIES] = {.7f, -.82f, -.75f, -1.35f};

typedef struct { uint8_t kind; float x, z; } entry_t;
typedef struct { unsigned count; entry_t actor[7]; } wave_t;

static const wave_t waves[SQUAD_WAVES] = {
    {4, {{SQUAD_SCOUT, -3.1f, -.6f}, {SQUAD_SENTINEL, -.7f, 1.4f},
         {SQUAD_SCOUT, 2.5f, -.2f}, {SQUAD_SENTINEL, 3.8f, 1.6f}}},
    {5, {{SQUAD_SCOUT, -4.7f, .2f}, {SQUAD_SENTINEL, -2.2f, 1.1f},
         {SQUAD_BULWARK, .1f, 2.0f}, {SQUAD_SENTINEL, 2.6f, 1.3f},
         {SQUAD_SCOUT, 4.7f, .2f}}},
    {7, {{SQUAD_SENTINEL, -4.9f, 1.2f}, {SQUAD_SCOUT, -3.7f, -.7f},
         {SQUAD_BULWARK, -1.9f, 2.0f}, {SQUAD_SENTINEL, .6f, .2f},
         {SQUAD_BULWARK, 2.8f, 2.3f}, {SQUAD_SCOUT, 3.7f, -.7f},
         {SQUAD_SENTINEL, 5.15f, 1.2f}}},
    {3, {{SQUAD_BOSS, 0.0f, 1.5f}, {SQUAD_SENTINEL, -3.3f, -.4f},
         {SQUAD_SENTINEL, 3.3f, -.4f}}},
};

static float clampf(float value, float low, float high)
{
    return value < low ? low : value > high ? high : value;
}

static float mix(float a, float b, float t) { return a + (b - a) * t; }

static float square(float value) { return value * value; }

static float distance2(const squad_actor_t *a, const squad_actor_t *b)
{
    return square(a->x - b->x) + square(a->z - b->z);
}

static float wrapped_angle(float angle)
{
    const float pi = 3.14159265358979323846f;
    if (angle > pi)
        angle -= 2.0f * pi;
    if (angle < -pi)
        angle += 2.0f * pi;
    return angle;
}

static void face(squad_actor_t *actor, float dx, float dz)
{
    if (square(dx) + square(dz) > .0025f)
        actor->heading = wrapped_angle(actor->heading +
            .16f * wrapped_angle(atan2f(dx, dz) - actor->heading));
}

static void create_actor(squad_actor_t *actor, unsigned kind, float x, float z)
{
    const role_t *role = &roles[kind];
    const bool enemy = kind >= SQUAD_SCOUT;
    *actor = (squad_actor_t) {
        .x = x, .y = 0.f, .z = z,
        .heading = enemy ? 3.14159265358979323846f : 0.0f,
        .hp = role->hp, .max_hp = role->hp, .skill_wait = role->skill_cadence / 3U,
        .kind = (uint8_t)kind, .active = 1,
    };
}

static void effect(squad_sim_t *sim, unsigned kind, float x, float y, float z,
                   float radius, unsigned duration)
{
    unsigned slot = 0;
    for (unsigned i = 0; i < SQUAD_EFFECTS; ++i) {
        if (!sim->effects[i].active) {
            slot = i;
            break;
        }
        if (sim->effects[i].age > sim->effects[slot].age)
            slot = i;
    }
    sim->effects[slot] = (squad_effect_t){
        .x = x, .y = y, .z = z, .radius = radius, .active = 1,
        .kind = (uint8_t)kind, .duration = (uint16_t)duration,
    };
}

static void tick_effects(squad_sim_t *sim)
{
    for (unsigned i = 0; i < SQUAD_EFFECTS; ++i) {
        squad_effect_t *e = &sim->effects[i];
        if (e->active && ++e->age >= e->duration)
            e->active = 0;
    }
}

static void hit(squad_sim_t *sim, squad_actor_t *actor, unsigned damage)
{
    const role_t *role = &roles[actor->kind];
    actor->hit_flash = 6;
    if (damage < actor->hp) {
        actor->hp = (uint16_t)(actor->hp - damage);
        effect(sim, SQUAD_FX_HIT, actor->x, actor->y + .42f, actor->z, role->radius * .9f, 11);
        return;
    }
    actor->hp = 0;
    actor->active = 0;
    effect(sim, SQUAD_FX_BREAK, actor->x, actor->y + .2f, actor->z, role->radius * 2.4f, 33);
}

static int nearest(const squad_actor_t *from, const squad_actor_t *group, unsigned count)
{
    int selected = -1;
    float best = 0.0f;
    for (unsigned i = 0; i < count; ++i) {
        if (!group[i].active)
            continue;
        const float d = distance2(from, &group[i]);
        if (selected < 0 || d < best) {
            selected = (int)i;
            best = d;
        }
    }
    return selected;
}

static bool any_active(const squad_actor_t *group, unsigned count)
{
    for (unsigned i = 0; i < count; ++i)
        if (group[i].active)
            return true;
    return false;
}

static float center_y(const squad_actor_t *actor)
{
    return actor->y + (actor->kind == SQUAD_BOSS ? 1.02f : .70f);
}

static bool fire(squad_sim_t *sim, const squad_actor_t *actor, unsigned target_index,
                 bool enemy, unsigned damage)
{
    unsigned slot = 0;
    for (; slot < SQUAD_SHOTS; ++slot)
        if (!sim->shots[slot].active)
            break;
    if (slot == SQUAD_SHOTS)
        return false;
    const squad_actor_t *target = enemy ? &sim->allies[target_index] : &sim->enemies[target_index];
    const role_t *role = &roles[actor->kind];
    const float dx = target->x - actor->x, dz = target->z - actor->z;
    const float lead = clampf(sqrtf(square(dx) + square(dz)) / role->shot_speed * .70f, 0.0f, .37f);
    const float aim_x = dx + target->vx * lead, aim_z = dz + target->vz * lead;
    const float aim_y = center_y(target) - center_y(actor);
    const float length2 = square(aim_x) + square(aim_y) + square(aim_z);
    const float scale = role->shot_speed / sqrtf(clampf(length2, .01f, 1024.0f));
    sim->shots[slot] = (squad_shot_t){
        .x = actor->x, .y = center_y(actor), .z = actor->z,
        .vx = aim_x * scale, .vy = aim_y * scale, .vz = aim_z * scale,
        .ttl = 60, .active = 1, .enemy = enemy, .kind = actor->kind,
        .target = (uint8_t)target_index, .damage = (uint8_t)damage,
    };
    return true;
}

static void advance_shots(squad_sim_t *sim)
{
    for (unsigned i = 0; i < SQUAD_SHOTS; ++i) {
        squad_shot_t *shot = &sim->shots[i];
        if (!shot->active)
            continue;
        squad_actor_t *target = shot->enemy ? &sim->allies[shot->target] : &sim->enemies[shot->target];
        const float dx = shot->vx / SQUAD_STEP_HZ, dy = shot->vy / SQUAD_STEP_HZ;
        const float dz = shot->vz / SQUAD_STEP_HZ;
        if (target->active) {
            const float rx = target->x - shot->x, ry = center_y(target) - shot->y;
            const float rz = target->z - shot->z;
            const float path2 = square(dx) + square(dy) + square(dz);
            const float t = clampf((rx * dx + ry * dy + rz * dz) /
                                   clampf(path2, .0001f, 1.0f), 0.0f, 1.0f);
            if (square(rx - t * dx) + square(ry - t * dy) + square(rz - t * dz) <
                square(roles[target->kind].radius)) {
                hit(sim, target, shot->damage);
                shot->active = 0;
                continue;
            }
        }
        shot->x += dx;
        shot->y += dy;
        shot->z += dz;
        if (!--shot->ttl)
            shot->active = 0;
    }
}

static void steer(squad_actor_t *actor, float x, float z, float speed,
                  const squad_actor_t *group, unsigned count)
{
    const float dx = x - actor->x, dz = z - actor->z;
    const float d = sqrtf(square(dx) + square(dz));
    const float response = speed / clampf(d, .68f, 64.0f);
    float vx = dx * response, vz = dz * response;
    for (unsigned i = 0; i < count; ++i) {
        const squad_actor_t *neighbor = &group[i];
        if (neighbor == actor || !neighbor->active)
            continue;
        const float sx = actor->x - neighbor->x;
        const float sz = actor->z - neighbor->z;
        const float d2 = square(sx) + square(sz);
        const float distance = roles[actor->kind].radius + roles[neighbor->kind].radius + .32f;
        if (d2 < square(distance)) {
            const float d = sqrtf(d2);
            const float separation = 2.25f * (distance - d) / clampf(d, .15f, distance);
            vx += sx * separation;
            vz += sz * separation;
        }
    }
    const float speed2 = square(vx) + square(vz);
    if (speed2 > square(speed)) {
        const float scalar = speed / sqrtf(speed2);
        vx *= scalar;
        vz *= scalar;
    }
    actor->vx = mix(actor->vx, vx, .18f);
    actor->vz = mix(actor->vz, vz, .18f);
    actor->x = clampf(actor->x + actor->vx / SQUAD_STEP_HZ, -8.5f, 8.5f);
    actor->z = clampf(actor->z + actor->vz / SQUAD_STEP_HZ, -4.0f, 31.0f);
}

static void aim_move(squad_actor_t *actor, const squad_actor_t *target, bool enemy,
                     const squad_actor_t *friends, unsigned count)
{
    const role_t *role = &roles[actor->kind];
    const float dx = target->x - actor->x, dz = target->z - actor->z;
    const float d = sqrtf(square(dx) + square(dz));
    const float gain = (d - role->keep) / clampf(d, .35f, 64.0f);
    const float x = clampf(actor->x + dx * gain, -8.35f, 8.35f);
    const float z = clampf(actor->z + dz * gain, -3.85f, 30.85f);
    /* The front unit keeps its line. Ranged units keep a little room to pivot. */
    const float flank = enemy || actor->kind == SQUAD_VANGUARD ? 0.0f :
                        actor->kind == SQUAD_MARKSMAN ? -.35f : .36f;
    steer(actor, x + flank, z, role->speed, friends, count);
    face(actor, dx, dz);
}

static void damage_nearby(squad_sim_t *sim, const squad_actor_t *center, float radius,
                          unsigned damage, unsigned stun)
{
    for (unsigned i = 0; i < SQUAD_ENEMIES; ++i) {
        squad_actor_t *actor = &sim->enemies[i];
        if (actor->active && distance2(center, actor) <= radius * radius) {
            if (actor->kind != SQUAD_BOSS)
                actor->stun = (uint16_t)stun;
            hit(sim, actor, damage);
        }
    }
}

static bool heal(squad_sim_t *sim, const squad_actor_t *healer)
{
    squad_actor_t *patient = NULL;
    unsigned largest = 0;
    for (unsigned i = 0; i < SQUAD_ALLIES; ++i) {
        squad_actor_t *ally = &sim->allies[i];
        const unsigned missing = ally->max_hp - ally->hp;
        if (ally->active && missing > largest && distance2(healer, ally) < 8.5f * 8.5f) {
            patient = ally;
            largest = missing;
        }
    }
    if (!patient || largest < 24)
        return false;
    const unsigned amount = largest < 48U ? largest : 48U;
    patient->hp = (uint16_t)(patient->hp + amount);
    effect(sim, SQUAD_FX_HEAL, patient->x, .1f, patient->z, 1.06f, 27);
    return true;
}

static bool ally_skill(squad_sim_t *sim, squad_actor_t *ally, squad_actor_t *target)
{
    const float d = distance2(ally, target);
    switch (ally->kind) {
    case SQUAD_VANGUARD:
        if (d > square(3.7f))
            return false;
        effect(sim, SQUAD_FX_BURST, target->x, .07f, target->z, 1.82f, 23);
        damage_nearby(sim, target, 1.82f, 33, 14);
        return true;
    case SQUAD_MARKSMAN:
        if (d > square(10.8f))
            return false;
        effect(sim, SQUAD_FX_BURST, target->x, target->y, target->z, .87f, 20);
        hit(sim, target, 43);
        return true;
    case SQUAD_PULSE:
        if (d > square(7.1f))
            return false;
        effect(sim, SQUAD_FX_BURST, target->x, .08f, target->z, 2.65f, 28);
        damage_nearby(sim, target, 2.65f, 26, 26);
        return true;
    default:
        return heal(sim, ally);
    }
}

static void age_actor(squad_actor_t *actor)
{
    if (actor->hit_flash)
        --actor->hit_flash;
    if (actor->shot_wait)
        --actor->shot_wait;
    if (actor->cast_ticks) --actor->cast_ticks;
    if (actor->skill_wait)
        --actor->skill_wait;
    if (actor->stun)
        --actor->stun;
}

static void step_allies(squad_sim_t *sim)
{
    for (unsigned i = 0; i < SQUAD_ALLIES; ++i) {
        squad_actor_t *ally = &sim->allies[i];
        if (!ally->active)
            continue;
        age_actor(ally);
        const role_t *role = &roles[ally->kind];
        const int nearest_enemy = nearest(ally, sim->enemies, SQUAD_ENEMIES);
        squad_order_t *ord = &sim->orders[i];
        if (ord->hold) {
            --ord->hold;
            steer(ally, ord->x, ord->z, role->speed, sim->allies, SQUAD_ALLIES);
            face(ally, ally->vx, ally->vz);
        } else if (nearest_enemy >= 0) {
            aim_move(ally, &sim->enemies[nearest_enemy], false, sim->allies, SQUAD_ALLIES);
        } else {
            const unsigned upcoming = sim->phase == SQUAD_ADVANCE ? sim->wave : 0U;
            const float rally = upcoming ? wave_z[upcoming] - 5.2f : .7f;
            steer(ally, lane[i], rally + rear[i], role->speed * .88f, sim->allies, SQUAD_ALLIES);
            face(ally, ally->vx, ally->vz + .6f);
        }
        if (nearest_enemy < 0)
            continue;
        squad_actor_t *target = &sim->enemies[nearest_enemy];
        if (!ally->skill_wait && ally_skill(sim, ally, target)) {
            ally->skill_wait=role->skill_cadence;
            ally->cast_ticks=54U;
        }
        if (!ally->shot_wait && target->active && distance2(ally, target) < square(role->range) &&
            fire(sim, ally, (unsigned)nearest_enemy, false, role->damage))
            ally->shot_wait = role->cadence;
    }
}

static void step_enemies(squad_sim_t *sim)
{
    for (unsigned i = 0; i < SQUAD_ENEMIES; ++i) {
        squad_actor_t *actor = &sim->enemies[i];
        if (!actor->active)
            continue;
        age_actor(actor);
        if (actor->stun) {
            actor->vx *= .76f;
            actor->vz *= .76f;
            continue;
        }
        const int target_index = nearest(actor, sim->allies, SQUAD_ALLIES);
        if (target_index < 0)
            continue;
        const role_t *role = &roles[actor->kind];
        const squad_actor_t *target = &sim->allies[target_index];
        aim_move(actor, target, true, sim->enemies, SQUAD_ENEMIES);
        if (distance2(actor, target) > square(role->range))
            continue;
        if (!actor->shot_wait && fire(sim, actor, (unsigned)target_index, true, role->damage))
            actor->shot_wait = role->cadence;
        if (actor->kind == SQUAD_BOSS && !actor->skill_wait) {
            effect(sim, SQUAD_FX_BURST, actor->x, actor->y + .2f, actor->z, 2.15f, 24);
            for (unsigned k = 0; k < SQUAD_ALLIES; ++k)
                if (sim->allies[k].active && distance2(actor, &sim->allies[k]) < square(role->range))
                    (void)fire(sim, actor, k, true, 11);
            actor->skill_wait = role->skill_cadence;
        }
    }
}

static void next_wave(squad_sim_t *sim)
{
    const wave_t *wave = &waves[sim->wave - 1U];
    for (unsigned i = 0; i < wave->count; ++i) {
        const entry_t spawn = wave->actor[i];
        squad_actor_t *actor = &sim->enemies[i];
        create_actor(actor, spawn.kind, spawn.x, wave_z[sim->wave - 1U] + spawn.z);
        actor->shot_wait = 24U + (i * 7U) % 19U;
        effect(sim, SQUAD_FX_BURST, actor->x, .1f, actor->z, roles[spawn.kind].radius, 23);
    }
    sim->phase = SQUAD_FIGHT;
    sim->phase_ticks = 0;
}

static void end_wave(squad_sim_t *sim)
{
    memset(sim->shots, 0, sizeof(sim->shots));
    memset(sim->orders, 0, sizeof(sim->orders));
    sim->phase_ticks = 0;
    if (sim->wave == SQUAD_WAVES) {
        sim->phase = SQUAD_VICTORY;
        return;
    }
    sim->phase = SQUAD_ADVANCE;
    for (unsigned i = 0; i < SQUAD_ALLIES; ++i) {
        squad_actor_t *ally = &sim->allies[i];
        if (!ally->active)
            continue;
        const unsigned recovered = ally->hp + (ally->max_hp - ally->hp) / 4U;
        ally->hp = (uint16_t)recovered;
    }
}

static void compute_camera(squad_sim_t *sim, float smoothing)
{
    float team_x = 0.0f, team_z = 0.0f;
    unsigned alive = 0;
    for (unsigned i = 0; i < SQUAD_ALLIES; ++i) {
        if (!sim->allies[i].active)
            continue;
        team_x += sim->allies[i].x;
        team_z += sim->allies[i].z;
        ++alive;
    }
    if (alive) {
        team_x /= (float)alive;
        team_z /= (float)alive;
    } else {
        team_x = sim->camera.aim_x;
        team_z = sim->camera.aim_z - 3.0f;
    }

    float hostile_x = 0.0f, hostile_z = 0.0f;
    unsigned threats = 0;
    for (unsigned i = 0; i < SQUAD_ENEMIES; ++i) {
        if (!sim->enemies[i].active)
            continue;
        hostile_x += sim->enemies[i].x;
        hostile_z += sim->enemies[i].z;
        ++threats;
    }
    if (threats) {
        hostile_x /= (float)threats;
        hostile_z /= (float)threats;
    } else {
        hostile_x = team_x * .5f;
        hostile_z = team_z + 5.0f;
    }

    const bool chase = (sim->phase == SQUAD_FIGHT && sim->wave >= 2 && sim->wave <= 3) ||
                       (sim->phase == SQUAD_ADVANCE && sim->wave <= 2);
    squad_camera_t *c = &sim->camera;
    c->chase = mix(c->chase, chase ? 1.0f : 0.0f, smoothing < 1.0f ? .033f : 1.0f);
    const float low = c->chase;
    const float aim_x = mix(team_x, hostile_x, .43f);
    const float aim_z = team_z + clampf((hostile_z - team_z) * .49f, 1.7f, 5.9f);
    const float yaw = sinf((float)(sim->frame % 1100U) * .00571199f) * .52f;
    c->eye_x = mix(c->eye_x, aim_x + mix(7.8f, 1.6f, low) + yaw, smoothing);
    c->eye_y = mix(c->eye_y, mix(11.2f, 4.9f, low), smoothing);
    c->eye_z = mix(c->eye_z, mix(aim_z - 12.5f, team_z - 7.4f, low), smoothing);
    c->aim_x = mix(c->aim_x, aim_x, smoothing);
    c->aim_y = mix(c->aim_y, mix(.50f, 1.65f, low), smoothing);
    c->aim_z = mix(c->aim_z, aim_z, smoothing);
    c->focal_scale = mix(.91f, .96f, low);
}

static void reset(squad_sim_t *sim, uint32_t cycle)
{
    memset(sim, 0, sizeof(*sim));
    sim->cycle = cycle;
    sim->wave = 1;
    sim->phase = SQUAD_DEPLOY;
    sim->fade = 255;
    for (unsigned i = 0; i < SQUAD_ALLIES; ++i)
        create_actor(&sim->allies[i], i, lane[i], rear[i]);
    compute_camera(sim, 1.0f);
}

void squad_sim_init(squad_sim_t *sim)
{
    reset(sim, 0);
}

void squad_sim_step(squad_sim_t *sim)
{
    ++sim->frame;
    ++sim->phase_ticks;
    tick_effects(sim);
    switch (sim->phase) {
    case SQUAD_DEPLOY:
        if (sim->phase_ticks <= FADE_TICKS)
            sim->fade = (uint8_t)((FADE_TICKS - sim->phase_ticks) * 255U / FADE_TICKS);
        step_allies(sim);
        if (sim->phase_ticks >= DEPLOY_TICKS)
            next_wave(sim);
        break;
    case SQUAD_FIGHT:
        step_allies(sim);
        step_enemies(sim);
        advance_shots(sim);
        if (!sim->allies[sim->selected].active) {
            for (unsigned i = 0; i < SQUAD_ALLIES; ++i)
                if (sim->allies[i].active) {
                    sim->selected = (uint8_t)i;
                    break;
                }
        }
        if (!any_active(sim->allies, SQUAD_ALLIES)) {
            sim->phase = SQUAD_DEFEAT;
            sim->phase_ticks = 0;
            memset(sim->shots, 0, sizeof(sim->shots));
        } else if (!any_active(sim->enemies, SQUAD_ENEMIES))
            end_wave(sim);
        break;
    case SQUAD_ADVANCE:
        step_allies(sim);
        if (sim->phase_ticks >= ADVANCE_TICKS) {
            ++sim->wave;
            next_wave(sim);
        }
        break;
    default: {
        const unsigned hold = sim->phase == SQUAD_VICTORY ? VICTORY_TICKS : DEFEAT_TICKS;
        if (sim->phase_ticks >= hold + FADE_TICKS) {
            reset(sim, sim->cycle + 1U);
            return;
        }
        if (sim->phase_ticks >= hold)
            sim->fade = (uint8_t)((sim->phase_ticks - hold) * 255U / FADE_TICKS);
        break;
    }}
    compute_camera(sim, .062f);
}

bool squad_sim_command(squad_sim_t *sim, unsigned ally, float x, float z)
{
    if (ally >= SQUAD_ALLIES || !sim->allies[ally].active || !isfinite(x) || !isfinite(z) ||
        sim->phase == SQUAD_VICTORY || sim->phase == SQUAD_DEFEAT)
        return false;
    x = clampf(x, -8.3f, 8.3f);
    z = clampf(z, -3.7f, 30.7f);
    squad_order_t *order = &sim->orders[ally];
    if (!order->hold || square(x - order->x) + square(z - order->z) > .55f * .55f)
        effect(sim, SQUAD_FX_ORDER, x, .025f, z, .73f, 34);
    *order = (squad_order_t){.x = x, .z = z, .hold = ORDER_TICKS};
    sim->selected = (uint8_t)ally;
    return true;
}
