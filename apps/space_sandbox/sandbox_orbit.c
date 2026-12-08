#include "sandbox_orbit.h"

#include <math.h>
#include <stddef.h>

/* Keep the six strongest initial fields. This bounds each prediction's cost
 * while still moving the dominant star, planets and any nearby moons. */
enum { SB_PREDICTION_BODIES = 6 };

static sb_vec3_t subtract(sb_vec3_t a, sb_vec3_t b)
{
    return (sb_vec3_t){a.x - b.x, a.y - b.y, a.z - b.z};
}

static float dot(sb_vec3_t a, sb_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static sb_vec3_t lerp(sb_vec3_t a, sb_vec3_t b, float t)
{
    return (sb_vec3_t){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                       a.z + (b.z - a.z) * t};
}

static float hit_fraction(sb_vec3_t a, sb_vec3_t b, float reach)
{
    const float c = dot(a, a) - reach * reach;
    if (c <= 0.0f)
        return 0.0f;
    const sb_vec3_t d = subtract(b, a);
    const float s = dot(d, d);
    const float u = dot(a, d);
    if (s <= 1e-12f || u >= 0.0f)
        return 2.0f;
    const float disc = u * u - s * c;
    if (disc < 0.0f)
        return 2.0f;
    return c / (-u + sqrtf(disc));
}

static unsigned sources(const sb_world_t *world, sb_vec3_t origin, unsigned *index)
{
    float field[SB_PREDICTION_BODIES];
    unsigned count = 0;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        const sb_vec3_t r = subtract(origin, b->pos);
        const float strength = b->mass / fmaxf(.0001f, dot(r, r));
        if (count == SB_PREDICTION_BODIES && strength <= field[count - 1u])
            continue;
        unsigned j = count < SB_PREDICTION_BODIES ? count++ : count - 1u;
        while (j && field[j - 1u] < strength) {
            index[j] = index[j - 1u];
            field[j] = field[j - 1u];
            --j;
        }
        index[j] = i;
        field[j] = strength;
    }
    return count;
}

static float initial_orbit(const sb_body_t *primary, sb_vec3_t p, sb_vec3_t v,
                           float mass, sb_orbit_kind_t *kind)
{
    *kind = SB_ORBIT_ESCAPE;
    if (!primary)
        return .075f;
    const sb_vec3_t r = subtract(p, primary->pos);
    const sb_vec3_t velocity = subtract(v, primary->vel);
    const float radius = sqrtf(fmaxf(dot(r, r), .0001f));
    const float mu = SB_G * (primary->mass + mass);
    const float speed2 = dot(velocity, velocity);
    const float energy = .5f * speed2 - mu / radius;
    float a = radius * 1.8f;
    if (energy < 0.0f) {
        a = -mu / (2.0f * energy);
        const float rv = dot(r, velocity);
        const float h2 = fmaxf(0.0f, radius * radius * speed2 - rv * rv);
        const float e2 = 1.0f + 2.0f * energy * h2 / (mu * mu);
        *kind = e2 < .0484f ? SB_ORBIT_CLOSED : SB_ORBIT_ELLIPTIC;
    }
    const float period = 6.2831853f * sqrtf(a / mu) * a;
    const float passage = 0.25f * radius / (sqrtf(speed2) + .05f);
    return fminf(1.25f, fmaxf(.008f, fminf(period / SB_PREDICTION_STEPS, passage)));
}

static sb_vec3_t coast(sb_vec3_t p, sb_vec3_t v, float t)
{
    return (sb_vec3_t){p.x + v.x * t, p.y + v.y * t, p.z + v.z * t};
}

static void predict(const sb_world_t *world, sb_vec3_t position, sb_vec3_t velocity,
                    float mass, float radius, sb_prediction_t *out)
{
    if (!out)
        return;
    out->count = 0;
    if (!world || !isfinite(mass) || !(mass > 0.0f))
        return;
    unsigned index[SB_PREDICTION_BODIES];
    const unsigned n = sources(world, position, index);
    int local[SANDBOX_MAX_BODIES];
    for (unsigned i = 0; i < world->count; ++i)
        local[i] = -1;
    sb_world_t track;
    sb_world_clear(&track);
    for (unsigned i = 0; i < n; ++i) {
        const sb_body_t *body = &world->bodies[index[i]];
        const int slot = sb_world_add(&track, body->pos, body->vel, body->mass);
        if (slot < 0)
            return;
        track.bodies[slot].radius = body->radius;
        local[index[i]] = slot;
    }

    const int launch = sb_world_add(&track, position, velocity, mass);
    if (launch < 0)
        return;
    out->points[out->count++] = position;
    out->dt = initial_orbit(n ? &track.bodies[0] : NULL, position, velocity, mass, &out->kind);
    const float launch_radius = radius;
    float t = 0.0f;
    for (unsigned i = 0; i < SB_PREDICTION_STEPS; ++i) {
        const sb_vec3_t previous = track.bodies[launch].pos;
        sb_vec3_t old[SB_PREDICTION_BODIES];
        for (unsigned j = 0; j < n; ++j)
            old[j] = track.bodies[j].pos;
        sb_step_motion(&track, out->dt, .01f);
        const sb_vec3_t next = track.bodies[launch].pos;
        float hit = 2.0f;
        for (unsigned j = 0; j < world->count; ++j) {
            const sb_body_t *target = &world->bodies[j];
            const int slot = local[j];
            const sb_vec3_t a = slot >= 0 ? old[slot] : coast(target->pos, target->vel, t);
            const sb_vec3_t b = slot >= 0 ? track.bodies[slot].pos
                                        : coast(target->pos, target->vel, t + out->dt);
            const float fraction = hit_fraction(subtract(previous, a), subtract(next, b),
                                                launch_radius + target->radius);
            if (fraction < hit)
                hit = fraction;
        }
        if (hit <= 1.0f) {
            out->kind = SB_ORBIT_IMPACT;
            out->points[out->count++] = lerp(previous, next, hit);
            return;
        }
        if (!isfinite(next.x) || !isfinite(next.y) || !isfinite(next.z))
            return;
        out->points[out->count++] = next;
        t += out->dt;
    }
}

void sb_predict_orbit(const sb_world_t *world, sb_vec3_t position, sb_vec3_t velocity,
                      float mass, sb_prediction_t *out)
{
    predict(world, position, velocity, mass, sb_radius_from_mass(mass), out);
}

void sb_predict_orbit_ammo(const sb_world_t *world, sb_vec3_t position, sb_vec3_t velocity,
                           sb_ammo_t ammo, sb_prediction_t *out)
{
    const sb_ammo_profile_t *profile = sb_ammo_profile(ammo);
    predict(world, position, velocity, profile->mass, profile->radius, out);
}
