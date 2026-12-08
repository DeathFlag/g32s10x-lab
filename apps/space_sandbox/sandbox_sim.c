#include "sandbox_sim.h"

#include <math.h>
#include <stddef.h>

#if defined(SANDBOX_DUMP_SUITE) && SANDBOX_DUMP_SUITE
#include "sandbox_board.h"
#endif

static void finish_shatters(sb_world_t *world);

static float inertia(const sb_body_t *body)
{
    return .4f * body->mass * body->radius * body->radius;
}

static float base_spin_rate(const sb_body_t *body)
{
    return sb_body_is_shard(body)
        ? (.40f + .077f * (float)((sb_shard_seed(body->id) >> 13) & 7u)) / (.75f + body->radius)
        : .05f / (body->radius + .35f);
}

sb_vec3_t sb_body_spin_momentum(const sb_body_t *body)
{
    return body->spin_dynamic ? body->spin_momentum
        : (sb_vec3_t){0.0f, 6.2831853f * inertia(body) * base_spin_rate(body), 0.0f};
}

void sb_world_clear(sb_world_t *w)
{
    if (!w)
        return;
    w->count = 0;
    w->ejecta_limit = 0;
    w->next_id = 1;
    w->thermal_elapsed = w->drift_dt = 0.0f;
    w->contact_event_count = 0;
    w->surfaces = (sb_surface_pool_t){0};
    w->impact = (sb_impact_event_t){0};
    w->shatter_count = 0;
    w->gas_tide_active = 0;
}

float sb_radius_from_mass(float mass)
{
    if (!(mass > 0.0f) || !isfinite(mass))
        return 0.0f;
    return cbrtf(mass);
}

int sb_world_add(sb_world_t *w, sb_vec3_t pos, sb_vec3_t vel, float mass)
{
    /* Zero, negative, NaN and infinite masses are rejected rather than stored:
     * one bad body would poison every gravity sum that touches the world. */
    if (!w || w->count >= SANDBOX_MAX_BODIES)
        return -1;
    if (!(mass > 0.0f) || !isfinite(mass))
        return -1;
    if (!isfinite(pos.x) || !isfinite(pos.y) || !isfinite(pos.z))
        return -1;
    if (!isfinite(vel.x) || !isfinite(vel.y) || !isfinite(vel.z))
        return -1;

    const int index = (int)w->count;
    sb_body_t *b = &w->bodies[index];
    if (!w->next_id) w->next_id = 1;
    *b = (sb_body_t){.pos = pos, .previous_pos = pos, .vel = vel, .mass = mass,
        .radius = sb_radius_from_mass(mass), .id = w->next_id++, .temp_k = SB_REFERENCE_TEMP_K};
    w->count++;
    return index;
}

int sb_find_body(const sb_world_t *world, uint32_t id)
{
    if (world && id) {
        for (unsigned i = 0; i < world->count; ++i)
            if (world->bodies[i].id == id)
                return (int)i;
    }
    return -1;
}

sb_body_type_t sb_body_type(const sb_body_t *body)
{
    if (body->type > SB_TYPE_AUTO && body->type < SB_TYPE_COUNT)
        return (sb_body_type_t)body->type;
    if (body->fragment == SB_FRAGMENT_HOT_GAS)
        return SB_TYPE_ROCK; /* The parcel uses the neutral debris material. */
    if (body->mass > 0.30f) return SB_TYPE_EARTH;
    if (body->mass > 0.02f) return SB_TYPE_MARS;
    return SB_TYPE_ROCK;
}

void sb_gravity(const sb_world_t *w, sb_vec3_t *accel, float softening)
{
    const unsigned n = w ? w->count : 0u;
    for (unsigned i = 0; i < n; ++i)
        accel[i] = (sb_vec3_t){0, 0, 0};
    if (n < 2u)
        return; /* a lone body feels exactly nothing */

    /* Each unordered pair is evaluated once and applied to both ends.
     *
     * Newton's third law makes this free: the force on i from j is the negative
     * of the force on j from i, and both need the same r^2 and the same one
     * sqrt. Halving the pair count is the difference between 64 steps per frame
     * costing 9 ms and costing 4.5 ms at 43 bodies, which is what let the frame
     * rate off the floor.
     *
     * The result is bit-identical to the symmetric form only up to float
     * summation order, so the tests compare against a tolerance rather than
     * exact equality -- see host/test_sandbox_sim.c.
     */
    const float eps2 = softening > 0.0f ? softening * softening : 0.0f;
    for (unsigned i = 0; i < n; ++i) {
        const sb_body_t *bi = &w->bodies[i];
        for (unsigned j = i + 1u; j < n; ++j) {
            const sb_body_t *bj = &w->bodies[j];
            const float dx = bj->pos.x - bi->pos.x;
            const float dy = bj->pos.y - bi->pos.y;
            const float dz = bj->pos.z - bi->pos.z;

            /* inv = 1 / (r2 * sqrt(r2)) = 1/r^3, so inv * d is d/r^3 and
             * f = G*m*inv*d gives the acceleration contribution. One sqrt for
             * the pair, not two. */
            const float r2 = dx * dx + dy * dy + dz * dz + eps2;
            if (r2 < 1e-16f) continue;
            const float inv = 1.0f / (r2 * sqrtf(r2));

            const float fi = SB_G * bj->mass * inv;
            accel[i].x += fi * dx;
            accel[i].y += fi * dy;
            accel[i].z += fi * dz;

            const float fj = SB_G * bi->mass * inv;
            accel[j].x -= fj * dx;
            accel[j].y -= fj * dy;
            accel[j].z -= fj * dz;
        }
    }
}

void sb_gravity_local(const sb_world_t *w, unsigned origin,
                      sb_vec3_t out_accel[SANDBOX_MAX_BODIES])
{
    const unsigned n = w ? w->count : 0u;
    for (unsigned i = 0; i < n; ++i)
        out_accel[i] = (sb_vec3_t){0, 0, 0};
    if (n < 2u || origin >= n)
        return;

    const sb_vec3_t base = w->bodies[origin].pos;

    /* Convert to the local frame once per body. Doing it inside the pair loop
     * would reintroduce the large-magnitude subtraction we are here to avoid. */
    sb_vec3_t local[SANDBOX_MAX_BODIES];
    for (unsigned i = 0; i < n; ++i) {
        local[i].x = w->bodies[i].pos.x - base.x;
        local[i].y = w->bodies[i].pos.y - base.y;
        local[i].z = w->bodies[i].pos.z - base.z;
    }

    for (unsigned i = 0; i < n; ++i) {
        float ax = 0.0f, ay = 0.0f, az = 0.0f;
        for (unsigned j = 0; j < n; ++j) {
            if (j == i)
                continue;
            const float dx = local[j].x - local[i].x;
            const float dy = local[j].y - local[i].y;
            const float dz = local[j].z - local[i].z;

            float r2 = dx * dx + dy * dy + dz * dz;
            /* Coincident bodies would divide by zero. The collision pass is
             * about to merge them, so pin the distance at a tiny floor and let
             * the merge resolve it. */
            if (r2 < 1e-12f)
                r2 = 1e-12f;

            const float inv = 1.0f / (r2 * sqrtf(r2));
            const float f = SB_G * w->bodies[j].mass * inv;
            ax += f * dx;
            ay += f * dy;
            az += f * dz;
        }
        out_accel[i].x = ax;
        out_accel[i].y = ay;
        out_accel[i].z = az;
    }
}

void sb_step_motion(sb_world_t *w, float dt, float softening)
{
    if (!w || w->count == 0u || !(dt > 0.0f))
        return;

    sb_vec3_t accel[SANDBOX_MAX_BODIES];
    sb_gravity(w, accel, softening);

    /* Half kick. */
    const float half = 0.5f * dt;
    for (unsigned i = 0; i < w->count; ++i) {
        w->bodies[i].vel.x += half * accel[i].x;
        w->bodies[i].vel.y += half * accel[i].y;
        w->bodies[i].vel.z += half * accel[i].z;
    }

    /* The contact pass sweeps this exact Verlet drift. */
    w->drift_dt = dt;
    for (unsigned i = 0; i < w->count; ++i) {
        w->bodies[i].previous_pos = w->bodies[i].pos;
        w->bodies[i].pos.x += dt * w->bodies[i].vel.x;
        w->bodies[i].pos.y += dt * w->bodies[i].vel.y;
        w->bodies[i].pos.z += dt * w->bodies[i].vel.z;
    }

    /* Second half kick with the acceleration at the new position. */
    sb_gravity(w, accel, softening);
    for (unsigned i = 0; i < w->count; ++i) {
        w->bodies[i].vel.x += half * accel[i].x;
        w->bodies[i].vel.y += half * accel[i].y;
        w->bodies[i].vel.z += half * accel[i].z;
    }

}

static void step_surfaces(sb_world_t *w, float dt)
{
    sb_surface_pool_t *pool = &w->surfaces;
    if (!pool->capacity)
        return;
    pool->solid_time += dt;
    pool->air_time += dt;
    const int solids = pool->solid_time + 1e-6f >= .040f;
    const int air = pool->air_time + 1e-6f >= .128f;
    if (!solids && !air)
        return;
#if defined(SANDBOX_DUMP_SUITE) && SANDBOX_DUMP_SUITE
    const unsigned stamp = sandbox_board_us();
#endif
    for (unsigned i = 0; i < pool->capacity; ++i) {
        sb_surface_grid_t *grid = &pool->grid[i];
        if (!grid->body_id || (grid->atmospheric ? !air : !solids))
            continue;
        const int body = sb_find_body(w, grid->body_id);
        if (body < 0) {
            grid->body_id = 0;
            continue;
        }
        sb_surface_step(grid, w->bodies[body].temp_k, grid->atmospheric ? pool->air_time : pool->solid_time);
    }
#if defined(SANDBOX_DUMP_SUITE) && SANDBOX_DUMP_SUITE
    const unsigned surface_us = sandbox_board_us() - stamp;
    if (surface_us > pool->profile_peak_us)
        pool->profile_peak_us = surface_us;
#endif
    if (solids) pool->solid_time = 0.0f;
    if (air) pool->air_time = 0.0f;
}

void sb_step(sb_world_t *w, float dt, float softening)
{
    if (!w)
        return;
    w->shatter_count = 0;
    if (w->count == 0u || !(dt > 0.0f))
        return;
    sb_step_motion(w, dt, softening);

    /* Cooling is a surface state. The kicks and drift never read it. */
    float cooling = 0.0f;
    int shatter_due = 0;
    for (unsigned i = 0; i < w->count; ++i) {
        sb_body_t *b = &w->bodies[i];
        float spin_rate = base_spin_rate(b);
        if (b->spin_dynamic && !sb_body_is_shard(b)) {
            const sb_vec3_t l = b->spin_momentum;
            const float magnitude = sqrtf(l.x * l.x + l.y * l.y + l.z * l.z);
            spin_rate = copysignf(magnitude, l.y) / fmaxf(1e-12f, 6.2831853f * inertia(b));
        }
        b->spin_turns += dt * spin_rate;
        if (b->spin_turns >= 1.0f || b->spin_turns < 0.0f)
            b->spin_turns -= floorf(b->spin_turns);
        if (b->shatter.duration > 0.0f) {
            b->shatter.age += dt;
            shatter_due |= b->shatter.age + 1e-6f >= b->shatter.duration ||
                (b->shatter.progressive && b->shatter.age >= b->shatter.next_peel);
        }
        if (b->heat < 0.002f) {
            b->heat = 0.0f;
            b->incandescing = 0;
            continue;
        }
        if (cooling == 0.0f)
            cooling = expf(-dt / 0.88f);
        b->heat *= cooling;
    }

    /* Irradiation changes slowly compared with a Verlet kick. Keep its
     * fixed simulation cadence even when a frame advances multiple steps. */
    w->thermal_elapsed += dt;
    if (w->thermal_elapsed + 1e-6f >= .040f) {
        sb_thermal_step(w, w->thermal_elapsed);
        w->thermal_elapsed = 0.0f;
    }
    step_surfaces(w, dt);
    if (shatter_due)
        finish_shatters(w);
}

float sb_energy(const sb_world_t *w)
{
    if (!w)
        return 0.0f;
    const unsigned n = w->count;
    float total = 0.0f;

    for (unsigned i = 0; i < n; ++i) {
        const sb_body_t *b = &w->bodies[i];
        const float v2 = b->vel.x * b->vel.x + b->vel.y * b->vel.y +
                         b->vel.z * b->vel.z;
        total += 0.5f * b->mass * v2;
    }

    for (unsigned i = 0; i < n; ++i) {
        for (unsigned j = i + 1u; j < n; ++j) {
            const float dx = w->bodies[j].pos.x - w->bodies[i].pos.x;
            const float dy = w->bodies[j].pos.y - w->bodies[i].pos.y;
            const float dz = w->bodies[j].pos.z - w->bodies[i].pos.z;
            const float r = sqrtf(dx * dx + dy * dy + dz * dz);
            if (r > 0.0f)
                total -= SB_G * w->bodies[i].mass * w->bodies[j].mass / r;
        }
    }
    return total;
}

/* Union-find over the touching-pair graph. Small worlds, no allocation. */
static unsigned sb_find(unsigned *parent, unsigned a)
{
    while (parent[a] != a) {
        parent[a] = parent[parent[a]];
        a = parent[a];
    }
    return a;
}

static float dot(sb_vec3_t a, sb_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static sb_vec3_t normalize_or(sb_vec3_t v, sb_vec3_t fallback)
{
    const float length2 = dot(v, v);
    if (length2 < 1e-12f)
        return fallback;
    const float inv = 1.0f / sqrtf(length2);
    return (sb_vec3_t){v.x * inv, v.y * inv, v.z * inv};
}

static sb_vec3_t plus(sb_vec3_t a, sb_vec3_t b)
{
    return (sb_vec3_t){a.x + b.x, a.y + b.y, a.z + b.z};
}

static sb_vec3_t minus(sb_vec3_t a, sb_vec3_t b)
{
    return (sb_vec3_t){a.x - b.x, a.y - b.y, a.z - b.z};
}

static sb_vec3_t scale(sb_vec3_t a, float k)
{
    return (sb_vec3_t){a.x * k, a.y * k, a.z * k};
}

static sb_vec3_t cross(sb_vec3_t a, sb_vec3_t b)
{
    return (sb_vec3_t){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                       a.x * b.y - a.y * b.x};
}

static sb_vec3_t perpendicular(sb_vec3_t n)
{
    const sb_vec3_t reference = fabsf(n.z) < .9f ? (sb_vec3_t){0, 0, 1}
                                               : (sb_vec3_t){0, 1, 0};
    return normalize_or(cross(reference, n), (sb_vec3_t){1, 0, 0});
}

static float cube(float x)
{
    return x * x * x;
}

static int is_solid(const sb_body_t *body)
{
    return body->type != SB_TYPE_BLACKHOLE && body->type != SB_TYPE_STAR &&
           !sb_type_is_gas_giant(body->type) && body->fragment != SB_FRAGMENT_HOT_GAS;
}

/* Stellar inputs are in units of the compressed SOLAR preset. Irradiation
 * and Stefan–Boltzmann emission still use the inverse-square and fourth-power
 * laws in those units. Temperature is always reported in Kelvin. */
#define SB_SOLAR_MASS 24.0f
#define SB_SOLAR_RADIUS 1.46f
#define SB_SOLAR_DISTANCE 5.4f
#define SB_SOLAR_TEMP_K 5772.0f
#define SB_HZ_COLD_K 265.0f
#define SB_HZ_HOT_K 345.0f

float sb_star_luminosity(const sb_body_t *star)
{
    if (star->type != SB_TYPE_STAR || !(star->mass > 0.0f))
        return 0.0f;
    const float solar_mass = star->mass / SB_SOLAR_MASS;
    return cube(solar_mass) * sqrtf(solar_mass);
}

static float fourth(float x)
{
    const float square = x * x;
    return square * square;
}

typedef struct {
    sb_vec3_t pos;
    float radius2, radiation;
} emitter_t;

static unsigned emitters(const sb_world_t *w, emitter_t *list)
{
    unsigned n = 0;
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        const float power = sb_star_luminosity(b);
        if (power > 0.0f)
            list[n++] = (emitter_t){b->pos, b->radius * b->radius,
                power * (SB_SOLAR_DISTANCE * SB_SOLAR_DISTANCE) * fourth(SB_REFERENCE_TEMP_K)};
    }
    return n;
}

static float equilibrium(sb_vec3_t pos, const emitter_t *list, unsigned n)
{
    float t4 = fourth(SB_SPACE_TEMP_K);
    for (unsigned i = 0; i < n; ++i) {
        const sb_vec3_t d = minus(pos, list[i].pos);
        t4 += list[i].radiation / fmaxf(.00001f, fmaxf(dot(d, d), list[i].radius2));
    }
    return sqrtf(sqrtf(t4));
}

static float stellar_temperature(const sb_body_t *star)
{
    const float radius = fmaxf(.01f, star->radius / SB_SOLAR_RADIUS);
    return SB_SOLAR_TEMP_K * sqrtf(sqrtf(sb_star_luminosity(star) / (radius * radius)));
}

float sb_equilibrium_k(const sb_world_t *w, unsigned body)
{
    if (!w || body >= w->count || w->bodies[body].type == SB_TYPE_BLACKHOLE)
        return SB_SPACE_TEMP_K;
    if (w->bodies[body].type == SB_TYPE_STAR)
        return stellar_temperature(&w->bodies[body]);
    emitter_t list[SANDBOX_MAX_BODIES];
    const unsigned n = emitters(w, list);
    return equilibrium(w->bodies[body].pos, list, n);
}

void sb_thermal_step(sb_world_t *w, float dt)
{
    if (!w || !(dt > 0.0f) || !isfinite(dt))
        return;
    emitter_t list[SANDBOX_MAX_BODIES];
    const unsigned n = emitters(w, list);
    for (unsigned i = 0; i < w->count; ++i) {
        sb_body_t *b = &w->bodies[i];
        if (b->type == SB_TYPE_STAR) {
            b->temp_k = stellar_temperature(b);
        } else if (b->type == SB_TYPE_BLACKHOLE) {
            b->temp_k = SB_SPACE_TEMP_K;
        } else {
            const float target = equilibrium(b->pos, list, n);
            const float current = fmaxf(SB_SPACE_TEMP_K, b->temp_k);
            /* Factor (target^4 - current^4) and integrate the local rate
             * implicitly. The effective surface heat capacity compresses
             * climate time into play sessions while preserving equilibrium. */
            const float gain = (target + current) * (target * target + current * current);
            const float tau = b->thermal_tau > 0.0f ? b->thermal_tau : 2.4f;
            const float response = gain * dt / (4.0f * cube(SB_REFERENCE_TEMP_K) * tau);
            b->temp_k = current + (target - current) * (response / (1.0f + response));
        }
    }
}

sb_climate_t sb_climate(float temp_k)
{
    return (sb_climate_t){
        .freeze = fminf(1.0f, fmaxf(0.0f, (SB_HZ_COLD_K - temp_k) / 66.0f)),
        .dry = fminf(1.0f, fmaxf(0.0f, (temp_k - 360.0f) / 490.0f)),
        .lava = fminf(1.0f, fmaxf(0.0f, (temp_k - 900.0f) / 1300.0f)),
        .habitable = temp_k >= SB_HZ_COLD_K && temp_k <= SB_HZ_HOT_K
    };
}

int sb_habitable_zone(const sb_body_t *star, float *inner, float *outer)
{
    const float power = sb_star_luminosity(star);
    if (!(power > 0.0f))
        return 0;
    const float irradiance = power * (SB_SOLAR_DISTANCE * SB_SOLAR_DISTANCE) * fourth(SB_REFERENCE_TEMP_K);
    const float deep_space = fourth(SB_SPACE_TEMP_K);
    *inner = fmaxf(star->radius, sqrtf(irradiance / (fourth(SB_HZ_HOT_K) - deep_space)));
    *outer = sqrtf(irradiance / (fourth(SB_HZ_COLD_K) - deep_space));
    return *outer > *inner;
}

static float impact_heat_k(float energy, float mass)
{
    /* Convert reduced-unit energy to J/kg (one velocity unit is 7.91 km/s).
     * The bulk mixed layer takes 4.5% of the kinetic budget, with specific
     * heat close to silicate rock. Crater glow tracks the local deposit. */
    return .045f * (7910.0f * 7910.0f / 1100.0f) * energy / mass;
}

float sb_body_spin(const sb_body_t *body)
{
    const float offset = (body->type == SB_TYPE_ROCK || body->type == SB_TYPE_MOON)
        ? (float)((body->id * 0x9e3779b9u) >> 16) * (1.0f / 65536.0f) : 0.0f;
    const float turns = body->spin_turns + offset;
    return turns < 1.0f ? turns : turns - 1.0f;
}

sb_vec3_t sb_rotate_y(sb_vec3_t v, float turns)
{
    const float angle = 6.283185307f * turns;
    const float c = cosf(angle), s = sinf(angle);
    return (sb_vec3_t){c * v.x + s * v.z, v.y, c * v.z - s * v.x};
}

static sb_impact_event_t collision_contact(const sb_body_t *a, const sb_body_t *b)
{
    const sb_vec3_t dv = minus(b->vel, a->vel);
    const sb_vec3_t normal = normalize_or(minus(b->pos, a->pos), (sb_vec3_t){1, 0, 0});
    const sb_vec3_t tangent = normalize_or(minus(dv, scale(normal, dot(dv, normal))), (sb_vec3_t){0});
    const float total = a->mass + b->mass;
    const float energy = 0.5f * (a->mass / total) * b->mass * dot(dv, dv);
    const float binding = 0.6f * SB_G * total * total / fmaxf(a->radius + b->radius, .0001f);
    const float ratio = energy / binding;
    /* Untyped aggregate particles retain the accretion experiment's
     * inelastic contact law. Playable presets and launches assign a material. */
    const int accrete = a->type == SB_TYPE_BLACKHOLE || a->fragment == SB_FRAGMENT_HOT_GAS ||
        (a->type == SB_TYPE_AUTO && b->type == SB_TYPE_AUTO) || ratio < .25f;
    const sb_impact_kind_t kind = accrete ? SB_IMPACT_ACCRETE
                               : ratio < 1.2f ? SB_IMPACT_STRIP : SB_IMPACT_DISRUPT;
    return (sb_impact_event_t){
        .origin = plus(a->pos, scale(normal, a->radius)), .normal = normal,
        .ejecta = normalize_or(plus(normal, scale(tangent, 1.4f)), normal),
        .velocity = a->vel, .energy = energy, .binding = binding,
        .heat = fminf(1.0f, .07f + 2.0f * sqrtf(ratio)),
        .radius = a->radius, .survivor_mass = total, .impactor_mass = b->mass,
        .survivor_id = a->id, .kind = kind, .atmospheric = sb_type_is_gas_giant(a->type)
    };
}

static unsigned carve_surface(sb_world_t *world, const sb_body_t *body,
                               sb_vec3_t local_dir, float size, float cut, float heat)
{
    const sb_body_type_t type = sb_body_type(body);
    if (type == SB_TYPE_BLACKHOLE || type == SB_TYPE_STAR || body->fragment)
        return 0;
    sb_surface_grid_t *grid = sb_surface_claim(&world->surfaces, body->id,
        sb_type_is_gas_giant(type), type == SB_TYPE_EARTH);
    if (!grid)
        return 0;
    float u, v;
    sb_texture_uv_from_normal(NULL, local_dir.x, local_dir.y, local_dir.z, &u, &v);
    return sb_surface_deposit(grid, u, v, size, cut, heat);
}

static void record_surface(sb_world_t *world, const sb_body_t *body, const sb_impact_event_t *event)
{
    const float ratio = event->energy / event->binding;
    const float share = event->impactor_mass / body->mass;
    const float size = event->atmospheric
        ? fminf(.56f, .09f + .52f * sqrtf(ratio) + .16f * sqrtf(share))
        : fminf(.60f, .065f + .59f * sqrtf(ratio) + .22f * sqrtf(share));
    const sb_vec3_t local = sb_rotate_y(event->normal, sb_body_spin(body));
    carve_surface(world, body, local, size, 22.0f + 119.0f * size, 255.0f * event->heat);
}

static void remove_slot(sb_world_t *world, unsigned index)
{
    sb_surface_release(&world->surfaces, world->bodies[index].id);
    for (unsigned i = index + 1u; i < world->count; ++i)
        world->bodies[i - 1u] = world->bodies[i];
    --world->count;
}

int sb_world_delete(sb_world_t *w, uint32_t body)
{
    const int slot = sb_find_body(w, body);
    if (slot < 0)
        return 0;
    remove_slot(w, (unsigned)slot);
    return 1;
}

int sb_orbit_primary(const sb_world_t *w, uint32_t body)
{
    const int index = sb_find_body(w, body);
    if (index < 0)
        return -1;
    const sb_body_t *sel = &w->bodies[index];
    float highest = 0.0f;
    int host = -1;
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        if (b->mass <= sel->mass)
            continue;
        const sb_vec3_t r = minus(sel->pos, b->pos);
        const float d2 = dot(r, r);
        const float reach = sel->radius + b->radius;
        if (d2 <= reach * reach)
            continue;
        const float force = b->mass / d2;
        if (force > highest) {
            highest = force;
            host = (int)i;
        }
    }
    return host;
}

int sb_set_circular_orbit(sb_world_t *w, uint32_t id)
{
    const int host = sb_orbit_primary(w, id);
    if (host < 0)
        return 0;
    sb_body_t *body = &w->bodies[sb_find_body(w, id)], *primary = &w->bodies[host];
    const sb_vec3_t r = minus(body->pos, primary->pos);
    const float distance = sqrtf(dot(r, r));
    const sb_vec3_t normal = scale(r, 1.0f / distance);
    const sb_vec3_t v = minus(body->vel, primary->vel);
    const sb_vec3_t tangent = normalize_or(minus(v, scale(normal, dot(v, normal))),
                                            perpendicular(normal));
    const float total = primary->mass + body->mass;
    const sb_vec3_t relative = scale(tangent, sqrtf(SB_G * total / distance));
    const sb_vec3_t change = minus(relative, v);
    body->vel = plus(body->vel, scale(change, primary->mass / total));
    primary->vel = minus(primary->vel, scale(change, body->mass / total));
    return 1;
}

static int consolidate_light_fragments(sb_world_t *world, uint32_t protected_id)
{
    unsigned a = world->count, b = world->count;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *p = &world->bodies[i];
        if (!p->fragment || p->id == protected_id || p->shatter.duration > 0.0f)
            continue;
        if (a == world->count || p->mass < world->bodies[a].mass) {
            b = a;
            a = i;
        } else if (b == world->count || p->mass < world->bodies[b].mass) {
            b = i;
        }
    }
    if (b == world->count)
        return 0;
    const sb_body_t *light = &world->bodies[a];
    sb_body_t *keep = &world->bodies[b];
    const float total = keep->mass + light->mass;
    const float f = light->mass / total;
    const sb_vec3_t delta = minus(light->pos, keep->pos), relative = minus(light->vel, keep->vel);
    keep->spin_momentum = plus(plus(sb_body_spin_momentum(keep), sb_body_spin_momentum(light)),
        scale(cross(delta, relative), light->mass * (1.0f - f)));
    keep->spin_dynamic = 1;
    keep->pos = plus(keep->pos, scale(delta, f));
    keep->vel = plus(keep->vel, scale(minus(light->vel, keep->vel), f));
    keep->radius = cbrtf(cube(keep->radius) + cube(light->radius));
    keep->heat += (light->heat - keep->heat) * f;
    keep->temp_k += (light->temp_k - keep->temp_k) * f;
    keep->mass = total;
    keep->shatter_family = 0;
    remove_slot(world, a);
    return 1;
}

enum { SB_MAX_EJECTA = 14 };

typedef enum { EJECTA_GENERIC, EJECTA_ROCK_IMPACT, EJECTA_HOT_GAS, EJECTA_SHATTER } ejecta_kind_t;

typedef struct {
    sb_vec3_t offset, kick;
    float mass, radius;
} ejecta_piece_t;

static unsigned ejecta_capacity(sb_world_t *w, uint32_t id, unsigned wanted, int replaces)
{
    const unsigned cap = w->ejecta_limit && w->ejecta_limit < SANDBOX_MAX_BODIES
        ? w->ejecta_limit : SANDBOX_MAX_BODIES;
    const unsigned occupied = w->count - (unsigned)replaces;
    unsigned n = occupied < cap ? cap - occupied : 0u;
    while (n < wanted && consolidate_light_fragments(w, id))
        n = w->count - (unsigned)replaces < cap ? cap - w->count + (unsigned)replaces : 0u;
    return n < wanted ? n : wanted;
}

static void ejecta_sizes(ejecta_piece_t *pieces, unsigned n, float debris, float volume,
                         const float *weights)
{
    float weight = 0, emitted = 0;
    for (unsigned i = 0; i < n; ++i) {
        pieces[i].mass = weights ? weights[i] : 1.0f + .40f * (float)((i * 5u + 3u) % 7u);
        weight += pieces[i].mass;
    }
    for (unsigned i = 0; i < n; ++i) {
        const float f = pieces[i].mass / weight;
        pieces[i].mass = i + 1u == n ? debris - emitted : debris * f;
        pieces[i].radius = cbrtf(volume * (pieces[i].mass / debris));
        emitted += pieces[i].mass;
    }
}

/* Subtract the mass-weighted offsets and apply an equal and opposite recoil.
 * Removing slot or appending uses the reserved capacity from ejecta_capacity. */
static void place_ejecta(sb_world_t *w, unsigned slot, ejecta_piece_t *pieces, unsigned n,
                         float remains, float radius, float heat, float speed_scale, ejecta_kind_t kind)
{
    const sb_body_t parent = w->bodies[slot];
    sb_vec3_t offset = {0}, recoil = {0};
    for (unsigned i = 0; i < n; ++i) {
        offset = plus(offset, scale(pieces[i].offset, pieces[i].mass));
        recoil = plus(recoil, scale(pieces[i].kick, pieces[i].mass));
    }
    const sb_vec3_t mean_offset = scale(offset, 1.0f / parent.mass);
    const sb_vec3_t mean_kick = scale(recoil, 1.0f / parent.mass);
    sb_vec3_t spin = sb_body_spin_momentum(&parent);
    for (unsigned i = 0; i < n; ++i)
        spin = minus(spin, scale(cross(pieces[i].offset, pieces[i].kick), pieces[i].mass * speed_scale));
    spin = plus(spin, scale(cross(mean_offset, recoil), speed_scale));
    const sb_vec3_t center = minus(parent.pos, mean_offset);
    sb_vec3_t bulk = parent.vel;
    if (remains > 0.0f) {
        sb_body_t *core = &w->bodies[slot];
        core->pos = center;
        const sb_vec3_t recoil_core = scale(recoil, speed_scale / remains);
        core->vel = minus(parent.vel, recoil_core);
        core->spin_momentum = minus(spin, scale(cross(mean_offset, recoil_core), remains));
        core->spin_dynamic = 1;
        core->mass = remains;
        core->radius = radius;
    } else {
        bulk = minus(parent.vel, scale(mean_kick, speed_scale));
        remove_slot(w, slot);
    }
    for (unsigned i = 0; i < n; ++i) {
        const ejecta_piece_t *p = &pieces[i];
        const int f = sb_world_add(w, plus(center, p->offset),
                                   plus(bulk, scale(p->kick, speed_scale)), p->mass);
        if (f < 0)
            break;
        sb_body_t *b = &w->bodies[f];
        b->type = kind == EJECTA_HOT_GAS ? SB_TYPE_AUTO : SB_TYPE_ROCK;
        b->fragment = kind == EJECTA_HOT_GAS ? SB_FRAGMENT_HOT_GAS : kind == EJECTA_ROCK_IMPACT
            ? (i < 2u ? SB_FRAGMENT_IMPACT_CHUNK : SB_FRAGMENT_IMPACT_CHIP) : SB_FRAGMENT_GENERIC;
        if (kind == EJECTA_SHATTER) {
            b->fragment = SB_FRAGMENT_SHATTER;
            b->shatter_family = parent.id;
        }
        b->spin_momentum = remains > 0.0f ? (sb_vec3_t){0} : scale(spin, p->mass / parent.mass);
        b->spin_dynamic = 1;
        b->heat = heat * (.78f + .035f * (float)(i % 7u));
        b->radius = p->radius;
        b->temp_k = kind == EJECTA_HOT_GAS ? fmaxf(1950.0f, parent.temp_k) : parent.temp_k;
    }
}

static void begin_shatter(sb_world_t *world, sb_body_t *body, sb_vec3_t direction, float energy, uint32_t primary)
{
    if (body->shatter.duration > 0.0f) {
        body->shatter.energy = fmaxf(body->shatter.energy, energy);
        return;
    }
    body->shatter = (sb_shatter_t){
        .local_dir = sb_rotate_y(direction, sb_body_spin(body)),
        .duration = primary ? .424f : .384f, .energy = energy, .primary_id = primary
    };
    /* The ruptured area is field data on the rotating material. */
    carve_surface(world, body, body->shatter.local_dir, .68f, 103.0f, 255.0f);
}

static void release_shatter(sb_world_t *world, uint32_t id)
{
    const int index = sb_find_body(world, id);
    const uint32_t primary = world->bodies[index].shatter.primary_id;
    const unsigned available = ejecta_capacity(world, id, primary ? 8u : SB_MAX_EJECTA, 1);
    /* The parent slot always fits one shard, even if intact bodies fill the pool. */
    const unsigned n = available ? available : 1u;
    const unsigned slot = (unsigned)sb_find_body(world, id);
    sb_body_t *body = &world->bodies[slot];
    const sb_shatter_t state = body->shatter;
    body->shatter = (sb_shatter_t){0};

    const sb_vec3_t epicenter = sb_rotate_y(state.local_dir, -sb_body_spin(body));
    const int host = sb_find_body(world, primary);
    sb_vec3_t axis = epicenter, side = perpendicular(axis);
    if (host >= 0) {
        const sb_body_t *p = &world->bodies[host];
        axis = normalize_or(minus(body->pos, p->pos), epicenter);
        const sb_vec3_t v = minus(body->vel, p->vel);
        side = normalize_or(minus(v, scale(axis, dot(v, axis))), perpendicular(axis));
    }
    const sb_vec3_t rise = cross(axis, side);
    ejecta_piece_t pieces[SB_MAX_EJECTA];
    static const float weights[SB_MAX_EJECTA] = {
        4.8f, 1.4f, 3.1f, .67f, 2.15f, .45f, 3.6f, .42f, 1.8f, .89f, 2.65f, .71f, 1.35f, .82f
    };
    ejecta_sizes(pieces, n, body->mass, cube(body->radius), weights);
    const unsigned shell = n >= 6u ? n - 2u : n;
    sb_vec3_t bulk = {0};
    float kinetic = 0.0f;
    for (unsigned i = 0; i < n; ++i) {
        const float axial = i < shell ? 1.0f - 2.0f * ((float)i + .5f) / (float)shell
                                      : (i == shell ? -.54f : .62f);
        const float azimuth = 2.39996323f * (float)i;
        const float ring = sqrtf(1.0f - axial * axial);
        const float radius = n == 1u ? 0.0f : i < shell ? .78f + .052f * (float)(i % 4u)
                                                        : .28f + .14f * (float)(i - shell);
        const sb_vec3_t heading = plus(scale(axis, axial * (primary ? .78f : 1.0f)),
            plus(scale(side, ring * cosf(azimuth) * (primary ? 1.28f : 1.0f)),
                 scale(rise, ring * sinf(azimuth))));
        ejecta_piece_t *piece = &pieces[i];
        /* Homologous expansion separates every pair, including the two
         * interior pieces. Tidal debris is elongated along the orbit. */
        piece->kick = scale(heading, radius);
        piece->offset = scale(piece->kick, body->radius);
        bulk = plus(bulk, scale(piece->kick, piece->mass));
        kinetic += .5f * piece->mass * dot(piece->kick, piece->kick);
    }
    kinetic -= .5f * dot(bulk, bulk) / body->mass;
    const float heat = primary ? .82f : 1.0f;
    if (world->shatter_count < SB_MAX_SHATTER_BURSTS) {
        world->shatter_bursts[world->shatter_count++] = (sb_impact_event_t){
            .kind = primary ? SB_IMPACT_TIDE : SB_IMPACT_DISRUPT,
            .origin = body->pos, .velocity = body->vel, .normal = epicenter, .ejecta = side,
            .radius = body->radius, .heat = heat, .energy = state.energy,
            .impactor_mass = body->mass, .primary_id = primary, .fragments = n
        };
    }
    body->temp_k = primary ? fmaxf(body->temp_k, 1150.0f) :
        fminf(7000.0f, fmaxf(1750.0f, body->temp_k + impact_heat_k(state.energy / .74f, body->mass)));
    const float speed = n > 1u ? sqrtf(state.energy / fmaxf(kinetic, 1e-12f)) : 0.0f;
    place_ejecta(world, slot, pieces, n, 0.0f, 0.0f, heat, speed, EJECTA_SHATTER);
}


static void peel_shatter(sb_world_t *world, uint32_t id)
{
    const unsigned available = ejecta_capacity(world, id, 2u, 0);
    const int slot = sb_find_body(world, id);
    if (slot < 0)
        return;
    sb_body_t *body = &world->bodies[slot];
    sb_shatter_t *state = &body->shatter;
    state->next_peel += .040f;
    if (!available || state->next_peel >= state->duration)
        return;

    const sb_vec3_t normal = sb_rotate_y(state->local_dir, -sb_body_spin(body));
    const sb_vec3_t east = perpendicular(normal), north = cross(normal, east);
    const float turn = 2.399963f * state->age / .04f;
    const sb_vec3_t lip = plus(scale(east, cosf(turn)), scale(north, sinf(turn)));
    const float fraction = .115f;
    const float mass = body->mass * (1.0f - fraction);
    const float radius = body->radius * cbrtf(1.0f - fraction);
    const float launch = sqrtf(state->energy / fmaxf(body->mass, 1e-6f));
    ejecta_piece_t pieces[2];
    const float weights[] = {1.0f, .58f};
    ejecta_sizes(pieces, available, body->mass - mass, cube(body->radius) * fraction, weights);
    for (unsigned i = 0; i < available; ++i) {
        const sb_vec3_t ray = normalize_or(plus(normal, scale(lip, i == 0u ? 1.1f : -1.52f)), normal);
        pieces[i].offset = scale(ray, .90f * body->radius);
        pieces[i].kick = plus(ray, scale(lip, i == 0u ? .26f : -.32f));
    }
    place_ejecta(world, (unsigned)slot, pieces, available, mass, radius, .97f, launch, EJECTA_SHATTER);
}

static void finish_shatters(sb_world_t *world)
{
    uint32_t due[SANDBOX_MAX_BODIES];
    unsigned count = 0;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *body = &world->bodies[i];
        const sb_shatter_t *state = &body->shatter;
        if (state->duration > 0.0f &&
            (state->age + 1e-6f >= state->duration ||
             (state->progressive && state->age >= state->next_peel)))
            due[count++] = body->id;
    }
    for (unsigned i = 0; i < count; ++i) {
        const int slot = sb_find_body(world, due[i]);
        if (slot < 0)
            continue;
        const sb_shatter_t *state = &world->bodies[slot].shatter;
        if (state->age + 1e-6f >= state->duration)
            release_shatter(world, due[i]);
        else
            peel_shatter(world, due[i]);
    }
}
static void disrupt_contact(sb_world_t *w, sb_impact_event_t *e, float lead_mass,
                             float lead_volume, float volume)
{
    const int total_breakup = !e->atmospheric && e->kind == SB_IMPACT_DISRUPT;
    const float ratio = e->energy / e->binding;
    const unsigned wanted = e->atmospheric ? 3u : total_breakup
        ? SB_MAX_EJECTA : 6u + (unsigned)(8.0f * (ratio - .25f) / .95f);
    const unsigned n = ejecta_capacity(w, e->survivor_id, wanted, total_breakup);
    const int slot = sb_find_body(w, e->survivor_id);
    if (slot < 0 || n < (total_breakup ? 2u : 1u))
        return;
    sb_body_t *p = &w->bodies[slot];
    const float loss = .06f + .30f * fminf(1.0f, (ratio - .25f) / .95f);
    /* A giant keeps its bulk gas envelope. Resolve only the strongest
     * contacts into a few hot parcels and balance their recoil as for rock. */
    const float retained = 1.0f - fminf(.14f, .055f * ratio);
    const float remains = e->atmospheric ? p->mass * retained
        : total_breakup ? 0.0f : lead_mass * (1.0f - loss);
    const float core_volume = e->atmospheric ? volume * retained : lead_volume * (remains / lead_mass);
    const float radius = cbrtf(core_volume);
    const float eject_mass = p->mass - remains;
    ejecta_piece_t pieces[SB_MAX_EJECTA];
    ejecta_sizes(pieces, n, eject_mass, volume - core_volume, NULL);
    const sb_vec3_t axis = total_breakup ? e->normal : e->ejecta;
    const sb_vec3_t side = perpendicular(axis), rise = cross(axis, side);
    float kinetic = 0.0f;
    sb_vec3_t recoil = {0};
    for (unsigned i = 0; i < n; ++i) {
        ejecta_piece_t *piece = &pieces[i];
        const float t = ((float)i + .5f) / (float)n;
        const float lon = 2.39996323f * (float)i;
        const float axial = total_breakup ? 1.0f - 2.0f * t : .30f + .68f * t;
        const float r = sqrtf(fmaxf(0.0f, 1.0f - axial * axial));
        const sb_vec3_t arc = plus(scale(side, cosf(lon)), scale(rise, sinf(lon)));
        const sb_vec3_t heading = plus(scale(axis, axial), scale(arc, r));
        float separation = (total_breakup ? .76f * p->radius : radius) +
                           (1.25f + .75f * (float)(i % 3u)) * piece->radius;
        for (;;) {
            piece->offset = scale(heading, separation);
            unsigned j = 0;
            for (; j < i; ++j) {
                const sb_vec3_t d = minus(piece->offset, pieces[j].offset);
                const float clear = piece->radius + pieces[j].radius;
                if (dot(d, d) < 1.08f * clear * clear)
                    break;
            }
            if (j == i)
                break;
            separation += fmaxf(.02f, 1.3f * piece->radius);
        }
        piece->kick = scale(heading, .63f + .16f * (float)(i % 7u));
        recoil = plus(recoil, scale(piece->kick, piece->mass));
        kinetic += .5f * piece->mass * dot(piece->kick, piece->kick);
    }
    if (remains > 0.0f)
        kinetic += .5f * dot(recoil, recoil) / remains;
    else
        kinetic -= .5f * dot(recoil, recoil) / p->mass;
    const float energy = (e->atmospheric ? .16f : total_breakup ? .74f : .62f) * e->energy;
    place_ejecta(w, (unsigned)slot, pieces, n, remains, radius, e->heat,
                 sqrtf(energy / fmaxf(kinetic, 1e-12f)), e->atmospheric ? EJECTA_HOT_GAS : EJECTA_ROCK_IMPACT);
    e->fragments = n;
    e->survivor_mass = remains;
    if (total_breakup)
        e->survivor_id = 0;
}

static void nova_recoil(sb_world_t *w, unsigned index, float energy)
{
    sb_body_t *core = &w->bodies[index];
    float interception[SANDBOX_MAX_BODIES] = {0};
    float total = 0.0f;
    for (unsigned i = 0; i < w->count; ++i) {
        if (i == index)
            continue;
        const sb_body_t *b = &w->bodies[i];
        const sb_vec3_t r = minus(b->pos, core->pos);
        const float d2 = dot(r, r);
        if (d2 > 1e-7f) {
            interception[i] = fminf(.24f, b->radius * b->radius / (4.0f * d2));
            total += interception[i];
        }
    }
    const float system_momentum = sqrtf(2.0f * energy * core->mass);
    sb_vec3_t transfer = {0};
    for (unsigned i = 0; i < w->count; ++i) {
        sb_body_t *b = &w->bodies[i];
        if (interception[i] == 0.0f)
            continue;
        const sb_vec3_t r = minus(b->pos, core->pos);
        const float d2 = dot(r, r);
        const float intercept = interception[i] / fmaxf(1.0f, total);
        const float impulse = fminf(system_momentum * intercept, sqrtf(2.0f * b->mass * energy * intercept));
        const sb_vec3_t change = scale(r, impulse / sqrtf(d2));
        b->vel = plus(b->vel, scale(change, 1.0f / b->mass));
        transfer = plus(transfer, change);
    }
    core->vel = minus(core->vel, scale(transfer, 1.0f / core->mass));
}

static void supernova(sb_world_t *w, uint32_t id)
{
    const int index = sb_find_body(w, id);
    const sb_body_t source = w->bodies[index];
    const float binding = 0.6f * SB_G * source.mass * source.mass / source.radius;
    const float energy = 3.8f * binding;
    nova_recoil(w, (unsigned)index, .24f * energy);

    const unsigned n = ejecta_capacity(w, id, 12u, 0);
    const unsigned slot = (unsigned)sb_find_body(w, id);
    const float core_mass = n ? .22f * source.mass : source.mass;
    const float debris = source.mass - core_mass;
    const int black_hole = source.mass >= 12.0f;
    const float radius = source.radius * (black_hole ? .15f : .115f);
    if (n) {
        ejecta_piece_t pieces[SB_MAX_EJECTA];
        ejecta_sizes(pieces, n, debris, .50f * cube(source.radius), NULL);
        sb_vec3_t recoil = {0};
        float kinetic = 0;
        for (unsigned i = 0; i < n; ++i) {
            const float z = 1.0f - 2.0f * ((float)i + .5f) / (float)n;
            const float angle = 2.39996323f * (float)i;
            const float plane = sqrtf(1.0f - z * z);
            const sb_vec3_t radial = {plane * cosf(angle), plane * sinf(angle), z};
            ejecta_piece_t *p = &pieces[i];
            p->offset = scale(radial, source.radius * (1.5f + .14f * (float)(i % 3u)));
            p->kick = scale(radial, .60f + .13f * (float)(i % 8u));
            recoil = plus(recoil, scale(p->kick, p->mass));
            kinetic += .5f * p->mass * dot(p->kick, p->kick);
        }
        kinetic += .5f * dot(recoil, recoil) / core_mass;
        w->bodies[slot].temp_k = 5800.0f;
        place_ejecta(w, slot, pieces, n, core_mass, radius, 1.0f,
                      sqrtf(.66f * energy / kinetic), EJECTA_GENERIC);
    }

    sb_body_t *remnant = &w->bodies[slot];
    remnant->radius = radius;
    remnant->type = black_hole ? SB_TYPE_BLACKHOLE : SB_TYPE_STAR;
    remnant->remnant = 1;
    remnant->temp_k = black_hole ? SB_SPACE_TEMP_K : stellar_temperature(remnant);
    sb_surface_release(&w->surfaces, remnant->id);
    w->impact = (sb_impact_event_t){
        .kind = SB_IMPACT_SUPERNOVA, .origin = source.pos, .velocity = remnant->vel,
        .normal = {0, 0, 1}, .radius = source.radius, .energy = energy, .binding = binding,
        .heat = 1.0f, .primary_id = id, .survivor_id = id, .survivor_mass = core_mass,
        .impactor_mass = debris, .fragments = n
    };
}

int sb_explode_body(sb_world_t *w, uint32_t id)
{
    const int at = sb_find_body(w, id);
    if (at < 0 || w->bodies[at].type == SB_TYPE_BLACKHOLE ||
        w->bodies[at].remnant || w->bodies[at].shatter.duration > 0.0f ||
        !(w->bodies[at].radius > 0.0f))
        return 0;
    const sb_body_t body = w->bodies[at];
    if (body.type == SB_TYPE_STAR) {
        supernova(w, id);
        return 1;
    }
    const float binding = .6f * SB_G * body.mass * body.mass / body.radius;
    sb_impact_event_t event = {
        .kind = SB_IMPACT_DISRUPT, .origin = body.pos, .velocity = body.vel,
        .normal = {0, 0, 1}, .ejecta = {0, 1, 0}, .radius = body.radius,
        .energy = 2.7f * binding, .binding = binding, .heat = 1.0f, .survivor_id = id,
        .survivor_mass = body.mass, .impactor_mass = body.mass
    };
    if (is_solid(&body)) {
        begin_shatter(w, &w->bodies[at], event.normal, .74f * event.energy, 0);
        event.shatter_pending = 1;
        w->impact = event;
        return 1;
    }
    w->bodies[at].temp_k = fmaxf(body.temp_k, 1750.0f);
    disrupt_contact(w, &event, body.mass, cube(body.radius), cube(body.radius));
    if (!event.fragments) {
        w->bodies[at].temp_k = body.temp_k;
        return 0;
    }
    w->impact = event;
    return 1;
}

typedef struct {
    sb_impact_event_t event;
    float lead_mass, lead_volume, volume;
    sb_vec3_t lead_position;
} collision_plan_t;

static unsigned merge_contacts(sb_world_t *w, unsigned n, unsigned *parent)
{
    /* Snapshot only the resulting bodies. A group can span intervening
     * singleton slots, so its leader may still be needed while compacting. */
    sb_body_t merged[SANDBOX_MAX_BODIES];
    collision_plan_t plans[SANDBOX_MAX_BODIES / 2];
    unsigned nroots = 0, nplans = 0;
    for (unsigned r = 0; r < n; ++r) {
        if (sb_find(parent, r) != r)
            continue;
        unsigned leader = r, members = 0;
        float total = 0.0f, volume = 0.0f;
        for (unsigned i = r; i < n; ++i) {
            if (sb_find(parent, i) != r) continue;
            const sb_body_t *p = &w->bodies[i], *lead = &w->bodies[leader];
            ++members;
            total += p->mass;
            volume += cube(p->radius);
            if ((p->type == SB_TYPE_BLACKHOLE && lead->type != SB_TYPE_BLACKHOLE) ||
                (p->type == lead->type && p->mass > lead->mass) ||
                (lead->type != SB_TYPE_BLACKHOLE && p->mass > lead->mass))
                leader = i;
        }
        const sb_body_t *lead = &w->bodies[leader];
        sb_body_t body = *lead;
        if (members > 1u) {
            sb_impact_event_t event = {0};
            body.pos = body.vel = (sb_vec3_t){0};
            body.temp_k = 0.0f;
            for (unsigned i = r; i < n; ++i) {
                if (sb_find(parent, i) != r) continue;
                const sb_body_t *p = &w->bodies[i];
                const float f = p->mass / total;
                body.pos = plus(body.pos, scale(p->pos, f));
                body.vel = plus(body.vel, scale(p->vel, f));
                body.temp_k += p->temp_k * f;
                if (i != leader) {
                    const sb_impact_event_t candidate = collision_contact(lead, p);
                    if (!event.kind || candidate.energy > event.energy)
                        event = candidate;
                }
            }
            body.spin_momentum = (sb_vec3_t){0};
            for (unsigned i = r; i < n; ++i) {
                if (sb_find(parent, i) != r)
                    continue;
                const sb_body_t *p = &w->bodies[i];
                const sb_vec3_t orbit = cross(minus(p->pos, body.pos), minus(p->vel, body.vel));
                body.spin_momentum = plus(body.spin_momentum, plus(sb_body_spin_momentum(p), scale(orbit, p->mass)));
            }
            body.spin_dynamic = 1;
            event.survivor_mass = total;
            event.impactor_mass = total - lead->mass;
            body.mass = total;
            body.shatter_family = 0;
            if (body.type != SB_TYPE_EARTH && (event.kind != SB_IMPACT_DISRUPT || !is_solid(&body)))
                body.temp_k = fminf(7000.0f, body.temp_k + impact_heat_k(event.energy, total));
            body.radius = body.type == SB_TYPE_BLACKHOLE ? lead->radius * (total / lead->mass)
                                                        : cbrtf(volume);
            if (event.heat >= body.heat) {
                body.heat = event.heat;
                body.impact_normal = event.normal;
            }
            for (unsigned i = r; i < n; ++i)
                if (i != leader && sb_find(parent, i) == r)
                    sb_surface_release(&w->surfaces, w->bodies[i].id);
            if (event.atmospheric || event.kind != SB_IMPACT_DISRUPT)
                record_surface(w, &body, &event);
            plans[nplans++] = (collision_plan_t){event, lead->mass, cube(lead->radius), volume, lead->pos};
        }
        merged[nroots++] = body;
    }
    for (unsigned i = 0; i < nroots; ++i)
        w->bodies[i] = merged[i];
    w->count = nroots;
    for (unsigned i = 0; i < nplans; ++i) {
        collision_plan_t *p = &plans[i];
        sb_impact_event_t *event = &p->event;
        const int survivor = sb_find_body(w, event->survivor_id);
        if (survivor < 0)
            continue;
        sb_body_t *body = &w->bodies[survivor];
        if (event->kind == SB_IMPACT_DISRUPT && is_solid(body)) {
            begin_shatter(w, body, event->normal, .74f * event->energy, 0);
            /* The mantle keeps its original extent during failure. The
             * new mass and center already participate in gravity. */
            body->shatter.mantle_radius = cbrtf(p->lead_volume);
            body->shatter.mantle_offset = minus(p->lead_position, body->pos);
            event->shatter_pending = 1;
        } else if (body->shatter.duration == 0.0f &&
                   (event->kind == SB_IMPACT_DISRUPT || (event->kind == SB_IMPACT_STRIP && !event->atmospheric))) {
            disrupt_contact(w, event, p->lead_mass, p->lead_volume, p->volume);
        }
        if (event->atmospheric) {
            const sb_body_t *body = &w->bodies[sb_find_body(w, event->survivor_id)];
            event->origin = plus(body->pos, scale(event->normal, body->radius));
            event->radius = body->radius;
            event->velocity = body->vel;
        }
        if (!w->impact.kind || event->energy > w->impact.energy)
            w->impact = *event;
    }
    return n - nroots;
}

typedef struct {
    uint32_t target;
    sb_vec3_t patch;
    float fraction, priority;
} contact_candidate_t;

static float clamp_unit(float x)
{
    return fmaxf(0.0f, fminf(1.0f, x));
}

static int continuous_pair(const sb_body_t *a, const sb_body_t *b)
{
    const unsigned ta = a->type, tb = b->type;
    return !a->fragment && !(ta == SB_TYPE_AUTO && tb == SB_TYPE_AUTO) &&
        ta != SB_TYPE_BLACKHOLE && tb != SB_TYPE_BLACKHOLE &&
        ta != SB_TYPE_STAR && tb != SB_TYPE_STAR && b->fragment != SB_FRAGMENT_HOT_GAS;
}

static int same_ejecta(const sb_body_t *a, const sb_body_t *b)
{
    const uint32_t family = a->shatter_family;
    return family && (family == b->shatter_family || family == b->id || family == b->contact.target);
}

static contact_candidate_t contact_candidate(const sb_body_t *a, const sb_body_t *b,
                                               sb_vec3_t delta, float reach, int swept)
{
    float start = 0.0f, end = 1.0f;
    if (swept) {
        const sb_vec3_t before = minus(b->previous_pos, a->previous_pos);
        if (dot(before, before) >= reach * reach || dot(delta, delta) >= reach * reach) {
            const sb_vec3_t drift = minus(delta, before);
            const float aa = dot(drift, drift), bb = dot(drift, before);
            const float cc = dot(before, before) - reach * reach;
            const float disc = bb * bb - aa * cc;
            if (disc <= 0.0f || aa <= 1e-20f)
                return (contact_candidate_t){0};
            const float root = sqrtf(disc);
            start = fmaxf(0.0f, (-bb - root) / aa);
            end = fminf(1.0f, (-bb + root) / aa);
            if (end <= start)
                return (contact_candidate_t){0};
            delta = plus(before, scale(drift, .5f * (start + end)));
        }
    }
    const float depth = reach - sqrtf(dot(delta, delta));
    if (depth <= 0.0f)
        return (contact_candidate_t){0};

    return (contact_candidate_t){.target = a->id, .patch = delta, .fraction = end - start,
        .priority = depth / reach + (b->contact.target == a->id ? 1.0f : 0.0f)};
}

static void contact_fragments(sb_world_t *w, sb_body_t *a, sb_body_t *b,
                               sb_vec3_t n, sb_vec3_t tangent, float speed, float depth,
                               unsigned atmospheric, ejecta_piece_t pieces[3], unsigned count,
                               float debris, float volume)
{
    static const float weights[3] = {1.0f, .57f, .31f};
    ejecta_sizes(pieces, count, debris, volume, weights);
    const sb_vec3_t across = cross(n, tangent);
    const float v_escape = sqrtf(2.0f * SB_G * a->mass / a->radius);
    for (unsigned i = 0; i < count; ++i) {
        ejecta_piece_t *p = &pieces[i];
        const int side = ((a->id ^ b->id ^ w->next_id) & 1u) ? -1 : 1;
        const float off = (float)side * (i & 1u ? -1.0f : 1.0f) * (.46f + .25f * i);
        const float seam = fmaxf(.065f * a->radius, .49f * b->radius + p->radius);
        const sb_vec3_t cut = normalize_or(plus(n, scale(across, off * seam / a->radius)), n);
        p->offset = scale(cut, a->radius + p->radius + .014f + .10f * depth);
        const float eject = .56f * v_escape + speed * (.19f + .065f * i);
        const float sweep = atmospheric ? .78f : 1.18f;
        p->kick = scale(plus(cut, plus(scale(tangent, sweep), scale(across, off))), eject);
    }
}

/* In the original target's local inertial frame, assign the remainder of
 * r*m and v*m to the target after the projectile and all ejecta are accounted
 * for. The change in orbital angular momentum goes into its spin reservoir. */
static void exchange_contact(sb_world_t *w, unsigned at, unsigned incoming, float loss,
                              sb_vec3_t residual, const ejecta_piece_t *pieces, unsigned count,
                              int atmospheric)
{
    sb_body_t *a = &w->bodies[at], *b = &w->bodies[incoming];
    const sb_vec3_t origin = a->pos, velocity = a->vel;
    const sb_vec3_t delta = minus(b->pos, origin), rel = minus(b->vel, velocity);
    sb_vec3_t old_spin = sb_body_spin_momentum(a), b_spin = sb_body_spin_momentum(b);
    old_spin = plus(old_spin, scale(b_spin, loss / b->mass));
    float ejecta_mass = 0.0f, ejecta_volume = 0.0f;
    sb_vec3_t moment = scale(delta, loss);
    sb_vec3_t momentum = scale(rel, b->mass);
    sb_vec3_t angular = scale(cross(delta, rel), b->mass);
    const float left = b->mass - loss;
    momentum = minus(momentum, scale(residual, left));
    angular = minus(angular, scale(cross(delta, residual), left));
    for (unsigned i = 0; i < count; ++i) {
        const ejecta_piece_t *p = &pieces[i];
        ejecta_mass += p->mass;
        ejecta_volume += cube(p->radius);
        moment = minus(moment, scale(p->offset, p->mass));
        momentum = minus(momentum, scale(p->kick, p->mass));
        angular = minus(angular, scale(cross(p->offset, p->kick), p->mass));
        const int slot = sb_world_add(w, plus(origin, p->offset), plus(velocity, p->kick), p->mass);
        sb_body_t *fragment = &w->bodies[slot];
        fragment->radius = p->radius;
        fragment->fragment = atmospheric ? SB_FRAGMENT_HOT_GAS : SB_FRAGMENT_IMPACT_CHUNK;
        fragment->type = atmospheric ? SB_TYPE_AUTO : SB_TYPE_ROCK;
        fragment->heat = .96f - .052f * i;
        fragment->temp_k = atmospheric ? 2400.0f : 1470.0f;
        fragment->shatter_family = a->id;
        fragment->spin_dynamic = 1; /* Tumbling is driven by the shard renderer. */
    }

    const float volume = cube(b->radius) * (loss / b->mass);
    const float new_a = a->mass + loss - ejecta_mass;
    const sb_vec3_t shift = scale(moment, 1.0f / new_a);
    const sb_vec3_t recoil = scale(momentum, 1.0f / new_a);
    a->spin_momentum = plus(old_spin, minus(angular, cross(shift, momentum)));
    a->spin_dynamic = 1;
    a->pos = plus(origin, shift);
    a->vel = plus(velocity, recoil);
    a->mass = new_a;
    a->radius = cbrtf(fmaxf(1e-12f, cube(a->radius) + volume - ejecta_volume));

    if (left > 0.0f) {
        const float share = left / b->mass;
        b->spin_momentum = scale(b_spin, share);
        b->spin_dynamic = 1;
        b->vel = plus(velocity, residual);
        b->mass = left;
        b->radius *= cbrtf(share);
    } else {
        remove_slot(w, incoming);
    }
}

static unsigned advance_contact(sb_world_t *w, unsigned at, unsigned incoming,
                                 const contact_candidate_t *candidate, float dt)
{
    sb_body_t *a = &w->bodies[at], *b = &w->bodies[incoming];
    sb_contact_t *state = &b->contact;
    const uint32_t primary = a->id;
    if (state->target != primary)
        *state = (sb_contact_t){.target = primary, .original_mass = b->mass, .original_radius = b->radius};
    const int started = state->age == 0.0f;
    const float slice = dt * candidate->fraction;
    state->age += slice;

    const sb_vec3_t rel = minus(b->vel, a->vel);
    const float v2 = dot(rel, rel), speed = sqrtf(v2);
    const float distance = sqrtf(dot(candidate->patch, candidate->patch));
    const sb_vec3_t n = normalize_or(candidate->patch, normalize_or(scale(rel, -1.0f), (sb_vec3_t){1, 0, 0}));
    const float depth = a->radius + b->radius - distance;
    const float cap = clamp_unit(depth / (2.0f * b->radius));
    const float area = cap * (2.0f - cap);
    const float vn = dot(rel, n);
    const sb_vec3_t tangential = minus(rel, scale(n, vn));
    const float tangent2 = dot(tangential, tangential);
    const sb_vec3_t tangent = normalize_or(tangential, perpendicular(n));
    const unsigned air = sb_type_is_gas_giant(a->type);

    /* Cross-sectional load times swept path divided by the core's length
     * gives the fraction of material processed in this substep. */
    const float column = area * slice * (speed + .35f) / (.055f + b->radius);
    const float crushing = clamp_unit(depth / fmaxf(.05f, state->original_radius));
    const float drag = column * ((air ? 2.10f : .72f) + 1.12f * crushing);
    const float bound = clamp_unit(1.0f - v2 * (a->radius + b->radius) / (2.0f * SB_G * (a->mass + b->mass)));
    const float slide = column * (air ? 1.28f : .23f + .88f * bound);
    const sb_vec3_t residual = plus(scale(n, vn / (1.0f + drag)),
                                   scale(tangential, 1.0f / (1.0f + slide)));
    const float reduced = (a->mass / (a->mass + b->mass)) * b->mass;
    const float binding = .60f * SB_G * a->mass * a->mass / a->radius;
    const float deposited = .5f * reduced * fmaxf(0.0f, v2 - dot(residual, residual));
    const float radial_fraction = fabsf(vn) / (speed + 1e-6f);
    float loss = b->mass * fminf(.64f, column * (air ? 2.50f : (.46f + 3.05f * crushing) *
        (.20f + .80f * radial_fraction)));
    const float next_mass = b->mass - loss;
    const float escape2 = 2.0f * SB_G * (a->mass + next_mass) / fmaxf(distance, .35f * a->radius);
    const int buried = distance < a->radius - .10f * state->original_radius;
    const int absorbed = (buried && next_mass < .60f * state->original_mass && dot(residual, residual) < escape2) ||
                         next_mass < .045f * state->original_mass;
    if (absorbed)
        loss = b->mass;

    const float work = deposited + .5f * loss * dot(residual, residual);
    state->delivered += work;
    /* Tangential work mostly heats and shears the contact skin. Normal
     * work couples to the deep interior as the projectile buries itself. */
    state->coupled += work * (.19f + .81f * crushing * radial_fraction);
    state->ejecta_age += slice;
    const float shear = .5f * area * (tangent2 + .46f * vn * vn);
    const float cohesion = .17f + .52f * SB_G * b->mass / b->radius;
    if (shear > cohesion)
        state->yielded += loss * fminf(.70f, .18f * shear / cohesion);
    const unsigned limit = w->ejecta_limit ? w->ejecta_limit : SANDBOX_MAX_BODIES;
    unsigned count = 0;
    float shed = 0.0f, volume = 0.0f;
    ejecta_piece_t pieces[3];
    if (!b->fragment && w->count < limit && state->yielded > .023f * state->original_mass &&
        (state->ejecta_age >= .028f || absorbed) && (!air || state->delivered > 1.2f * binding)) {
        const unsigned wanted = shear > 6.0f * cohesion ? 3u : shear > 2.0f * cohesion ? 2u : 1u;
        count = limit - w->count < wanted ? limit - w->count : wanted;
        shed = fminf(state->yielded, loss + .014f * a->mass);
        volume = shed * cube(b->radius) / b->mass;
        volume = fminf(volume, .035f * cube(a->radius) + cube(b->radius) * loss / b->mass);
        contact_fragments(w, a, b, n, tangent, speed, depth, air, pieces, count, shed, volume);
        state->yielded -= shed;
        state->ejecta_age = 0.0f;
    }

    const float radius = a->radius;
    const float foot = b->radius * sqrtf(area) / radius;
    const float brush = fminf(.58f, .093f + 1.08f * foot);
    const float loading = clamp_unit(speed * .39f) * sqrtf(area);
    const float local_heat = fminf(245.0f, (10.0f + 109.0f * loading + 26.0f * crushing)
        * (slice / SB_PLAY_DT));
    const float cut = fminf(54.0f, (3.0f + 21.0f * loading + 12.0f * crushing) * (slice / SB_PLAY_DT));
    const unsigned vapor = carve_surface(w, a, sb_rotate_y(n, sb_body_spin(a)), brush, cut, local_heat);

    const float t = state->age;
    const float energy = state->coupled;
    const int breakup = !air && is_solid(a) && energy > binding;
    sb_impact_event_t event = {
        .kind = breakup ? SB_IMPACT_DISRUPT : count ? SB_IMPACT_STRIP : SB_IMPACT_ACCRETE,
        .origin = plus(a->pos, scale(n, radius)), .normal = n, .ejecta = tangent,
        .velocity = a->vel, .energy = work, .binding = binding, .radius = radius,
        .survivor_id = primary, .survivor_mass = a->mass + loss - shed,
        .impactor_id = b->id, .impactor_mass = b->mass, .fragments = count, .atmospheric = air,
        .heat = clamp_unit(.27f + speed * .14f + .37f * sqrtf(area)), .vapor = vapor,
        .continuous = 1, .contact_started = (unsigned)started,
        .depth = depth, .contact_age = t, .impactor_pos = b->pos, .impactor_velocity = b->vel, .impactor_radius = b->radius
    };
    b->heat = fmaxf(b->heat, clamp_unit(.58f + 1.3f * sqrtf(area)));
    b->impact_normal = scale(n, -1.0f);
    b->incandescing = 1;
    if (w->contact_event_count < SB_MAX_CONTACT_EVENTS)
        w->contact_events[w->contact_event_count++] = event;
    if (!w->impact.kind || event.energy > w->impact.energy)
        w->impact = event;

    exchange_contact(w, at, incoming, loss, residual, pieces, count, air);
    if (breakup) {
        const int index = sb_find_body(w, primary);
        sb_body_t *host = &w->bodies[index];
        const int fresh = host->shatter.duration == 0.0f;
        begin_shatter(w, host, n, .74f * energy, 0);
        if (fresh) {
            host->shatter.duration = .192f;
            host->shatter.progressive = 1;
            host->shatter.next_peel = .040f;
        }
    }
    return (unsigned)absorbed;
}

static void end_contact(sb_world_t *w, sb_body_t *body)
{
    const sb_contact_t ended = body->contact;
    body->contact = (sb_contact_t){0};
    const int index = sb_find_body(w, ended.target);
    if (index < 0 || body->mass >= .97f * ended.original_mass)
        return;
    const sb_body_t *target = &w->bodies[index];
    const sb_vec3_t r = minus(body->pos, target->pos), dv = minus(body->vel, target->vel);
    const float r2 = dot(r, r);
    if (dot(r, dv) <= 0.0f || r2 < 1e-8f || dot(dv, dv) <= 2.0f * SB_G * (target->mass + body->mass) / sqrtf(r2))
        return;
    const sb_impact_event_t event = {
        .kind = SB_IMPACT_GRAZE, .origin = body->pos, .impactor_pos = body->pos,
        .normal = normalize_or(r, (sb_vec3_t){0, 0, 1}), .ejecta = normalize_or(dv, (sb_vec3_t){1, 0, 0}),
        .velocity = target->vel, .energy = ended.delivered, .heat = body->heat,
        .radius = target->radius, .impactor_radius = body->radius,
        .survivor_mass = target->mass, .impactor_mass = body->mass, .survivor_id = target->id,
        .impactor_id = body->id, .impactor_velocity = body->vel, .contact_age = ended.age,
        .continuous = 1, .atmospheric = sb_type_is_gas_giant(target->type)
    };
    if (w->contact_event_count < SB_MAX_CONTACT_EVENTS)
        w->contact_events[w->contact_event_count++] = event;
    if (!w->impact.kind)
        w->impact = event;
}

unsigned sb_resolve_collisions(sb_world_t *w)
{
    if (!w)
        return 0;
    w->impact = (sb_impact_event_t){0};
    w->contact_event_count = 0;
    const float moved_dt = w->drift_dt;
    w->drift_dt = 0.0f;
    if (w->count < 2u) {
        if (w->count) w->bodies[0].contact = (sb_contact_t){0};
        return 0;
    }

    const unsigned n = w->count;
    unsigned parent[SANDBOX_MAX_BODIES];
    uint32_t ids[SANDBOX_MAX_BODIES];
    float travel[SANDBOX_MAX_BODIES];
    contact_candidate_t candidates[SANDBOX_MAX_BODIES] = {{0}};
    for (unsigned i = 0; i < n; ++i) {
        parent[i] = i;
        ids[i] = w->bodies[i].id;
        const sb_vec3_t drift = minus(w->bodies[i].pos, w->bodies[i].previous_pos);
        travel[i] = moved_dt > 0.0f ? sqrtf(dot(drift, drift)) : 0.0f;
    }
    int immediate = 0, continuous = 0;
    for (unsigned i = 0; i < n; ++i) {
        const sb_body_t *a = &w->bodies[i];
        for (unsigned j = i + 1u; j < n; ++j) {
            const sb_body_t *b = &w->bodies[j];
            const sb_vec3_t delta = minus(b->pos, a->pos);
            const float touch = a->radius + b->radius;
            const float near = touch + travel[i] + travel[j];
            const float d2 = dot(delta, delta);
            if (d2 >= near * near || !(touch > 0.0f))
                continue;

            if ((same_ejecta(a, b) || same_ejecta(b, a)) &&
                dot(delta, minus(b->vel, a->vel)) >= 0.0f)
                continue;
            const int flip = b->mass > a->mass;
            const sb_body_t *lead = flip ? b : a, *core = flip ? a : b;
            if (continuous_pair(lead, core)) {
                const contact_candidate_t c = contact_candidate(lead, core,
                    flip ? scale(delta, -1.0f) : delta, touch, moved_dt > 0.0f);
                contact_candidate_t *slot = &candidates[flip ? i : j];
                if (c.priority > slot->priority) {
                    *slot = c;
                    continuous = 1;
                }
            } else if (d2 < touch * touch) {
                /* Stellar or compact accretion and the untyped dust-disk
                 * benchmark keep the existing connected-component merge. */
                const unsigned ri = sb_find(parent, i), rj = sb_find(parent, j);
                if (ri < rj) parent[rj] = ri;
                else if (rj < ri) parent[ri] = rj;
                immediate = 1;
            }
        }
    }

    unsigned merged = immediate ? merge_contacts(w, n, parent) : 0u;
    for (unsigned i = 0; i < n; ++i) {
        if (!candidates[i].target) {
            const int incoming = immediate || continuous ? sb_find_body(w, ids[i]) : (int)i;
            if (incoming >= 0 && w->bodies[incoming].contact.target)
                end_contact(w, &w->bodies[incoming]);
            continue;
        }
        const int incoming = sb_find_body(w, ids[i]);
        const int target = sb_find_body(w, candidates[i].target);
        if (incoming < 0)
            continue;
        if (target >= 0 && continuous_pair(&w->bodies[target], &w->bodies[incoming])) {
            const float dt = moved_dt > 0.0f ? moved_dt : SB_PLAY_DT;
            merged += advance_contact(w, (unsigned)target, (unsigned)incoming, &candidates[i], dt);
        } else {
            end_contact(w, &w->bodies[incoming]);
        }
    }
    return merged;
}

static float roche_factor(const sb_body_t *body, const sb_body_t *primary, sb_body_type_t type)
{
    if (body->mass <= 0.0f || body->fragment || type == SB_TYPE_BLACKHOLE || type == SB_TYPE_STAR)
        return 0.0f;
    if (sb_type_is_gas_giant(type))
        return (primary->type == SB_TYPE_STAR || primary->type == SB_TYPE_BLACKHOLE) &&
               body->mass < primary->mass ? 2.44f : 0.0f;
    if (body->mass > primary->mass * .12f)
        return 0.0f;
    return (type == SB_TYPE_ROCK || type == SB_TYPE_MOON) ? 1.26f : 2.44f;
}

float sb_roche_limit(const sb_body_t *body, const sb_body_t *primary)
{
    const float k = roche_factor(body, primary, sb_body_type(body));
    return k > 0.0f ? k * body->radius * cbrtf(primary->mass / body->mass) : 0.0f;
}

static float envelope_compression(float mass_fraction)
{
    const float stripped = clamp_unit((1.0f - mass_fraction) / .90f);
    return 1.0f - .26f * stripped * stripped;
}

static void strip_atmosphere(sb_world_t *w, sb_body_t *body, sb_body_t *primary,
                             float overflow, float dt)
{
    sb_gas_tide_t *tide = &body->gas_tide;
    const float old_mass = body->mass;
    if (tide->original_mass == 0.0f)
        tide->original_mass = old_mass;
    tide->flow = overflow / (.22f + overflow);
    const float core_mass = .10f * tide->original_mass;
    const float new_mass = fminf(old_mass, fmaxf(core_mass,
        old_mass - (.42f * dt * tide->flow) * tide->original_mass));
    const float loss = old_mass - new_mass;
    const float share = new_mass / old_mass;

    if (loss > 0.0f) {
        /* Settle each parcel into the primary's local frame. Retain the
         * orbital angular momentum of the gas in the primary's spin. */
        const sb_vec3_t offset = minus(body->pos, primary->pos);
        const sb_vec3_t velocity = minus(body->vel, primary->vel);
        const sb_vec3_t spin = sb_body_spin_momentum(body);
        const float credit = loss + primary->tidal_mass_remainder;
        const float total = primary->mass + credit;
        primary->tidal_mass_remainder = credit - (total - primary->mass);
        const float deposit = loss / total;
        const sb_vec3_t shift = scale(offset, deposit);
        primary->spin_momentum = plus(sb_body_spin_momentum(primary),
            plus(scale(spin, 1.0f - share), scale(cross(offset, velocity), loss * (1.0f - deposit))));
        primary->spin_dynamic = body->spin_dynamic = 1;
        primary->pos = plus(primary->pos, shift);
        primary->previous_pos = plus(primary->previous_pos, shift);
        primary->vel = plus(primary->vel, scale(velocity, deposit));
        if (primary->type == SB_TYPE_BLACKHOLE)
            primary->radius *= total / primary->mass;
        primary->mass = total;
        body->spin_momentum = scale(spin, share);
        body->radius *= cbrtf(share) * (envelope_compression(new_mass / tide->original_mass) /
                                        envelope_compression(old_mass / tide->original_mass));
        body->mass = new_mass;
        if (body->type == SB_TYPE_RINGED)
            tide->ring_loss = clamp_unit(tide->ring_loss + loss / (.47f * tide->original_mass));
    }
    if (new_mass <= core_mass) {
        body->type = SB_TYPE_ROCK;
        body->temp_k = fmaxf(body->temp_k, 2700.0f);
        body->thermal_tau = fmaxf(body->thermal_tau, 520.0f);
        body->heat = 1.0f;
        body->incandescing = 0;
        body->tide_time = 0.0f;
        body->tide_primary = 0;
        tide->flow = 0.0f;
        sb_surface_release(&w->surfaces, body->id);
    } else {
        ++w->gas_tide_active;
    }
}

unsigned sb_resolve_tides(sb_world_t *w, float dt)
{
    if (!w || !(dt > 0.0f) || !isfinite(dt))
        return 0;
    w->gas_tide_active = 0;
    unsigned primaries[SANDBOX_MAX_BODIES], count = 0;
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *p = &w->bodies[i];
        if (p->type == SB_TYPE_STAR || p->type == SB_TYPE_RINGED || p->type == SB_TYPE_BLACKHOLE)
            primaries[count++] = i;
    }
    for (unsigned i = 0; i < w->count; ++i) {
        sb_body_t *b = &w->bodies[i];
        b->gas_tide.flow = 0.0f;
        if (b->fragment || b->shatter.duration > 0.0f)
            continue;
        const sb_body_type_t type = sb_body_type(b);
        float strongest = 1.0f;
        sb_body_t *primary = NULL;
        for (unsigned j = 0; j < count; ++j) {
            sb_body_t *p = &w->bodies[primaries[j]];
            const float k = roche_factor(b, p, type);
            if (k == 0.0f)
                continue;
            const sb_vec3_t d = minus(b->pos, p->pos);
            const float d2 = dot(d, d), touch = b->radius + p->radius;
            if (d2 <= touch * touch)
                continue;
            /* Compare the squared Roche criterion without a per-pair root. */
            const float band = cube(k * b->radius) * (p->mass / b->mass);
            const float distance6 = cube(d2);
            if (band * band > distance6 * strongest) {
                strongest = band * band / distance6;
                primary = p;
            }
        }
        if (!primary || b->tide_primary != primary->id)
            b->tide_time = 0;
        b->tide_primary = primary ? primary->id : 0;
        if (primary && sb_type_is_gas_giant(type)) {
            strip_atmosphere(w, b, primary, sqrtf(fminf(strongest, 64.0f)) - 1.0f, dt);
        } else if (primary && is_solid(b)) {
            b->tide_time += dt;
            if (b->tide_time >= .22f) {
                const sb_vec3_t direction = normalize_or(minus(primary->pos, b->pos),
                                                        (sb_vec3_t){0, 0, 1});
                const float energy = .78f * SB_G * b->mass * b->mass / b->radius;
                begin_shatter(w, b, direction, energy, primary->id);
            }
        }
    }
    return 0;
}

void sb_prune_invalid(sb_world_t *w)
{
    if (!w)
        return;
    unsigned out = 0;
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        const int ok = b->mass > 0.0f && isfinite(b->mass) &&
                       isfinite(b->radius) &&
                       isfinite(b->pos.x) && isfinite(b->pos.y) && isfinite(b->pos.z) &&
                       isfinite(b->vel.x) && isfinite(b->vel.y) && isfinite(b->vel.z);
        if (!ok) {
            sb_surface_release(&w->surfaces, b->id);
            continue;
        }
        if (out != i)
            w->bodies[out] = *b;
        ++out;
    }
    w->count = out;
}

uint32_t sb_rng_next(sb_rng_t *r)
{
    /* xorshift32: full period, no state beyond one word, and identical on any
     * platform, so a seed replays a scenario exactly. */
    uint32_t x = r->state ? r->state : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->state = x;
    return x;
}

float sb_rng_float(sb_rng_t *r)
{
    /* 24 bits is exactly the float mantissa; more would be rounded away. */
    return (float)(sb_rng_next(r) >> 8) * (1.0f / 16777216.0f);
}

void sb_build_debris_disk(sb_world_t *w, sb_rng_t *rng, unsigned fragments,
                          float core_fraction, float size_scale)
{
    if (!w || !rng)
        return;
    sb_world_clear(w);
    if (fragments == 0u)
        fragments = 1u;
    if (fragments > SANDBOX_MAX_BODIES - 1u)
        fragments = SANDBOX_MAX_BODIES - 1u;
    if (!(core_fraction > 0.0f) || core_fraction >= 1.0f)
        core_fraction = 0.55f;
    if (!(size_scale > 0.0f))
        size_scale = 1.0f;

    const float M_total = 1.0f;
    const float M_core = M_total * core_fraction;
    const float M_frag = M_total - M_core;

    if (sb_world_add(w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, M_core) < 0)
        return;

    const float r_in = 1.35f, r_out = 3.10f;

    /* Draw the disk in one pass into local arrays so the mass weights can be
     * normalised before any body is added. */
    float r_of[SANDBOX_MAX_BODIES];
    float w_of[SANDBOX_MAX_BODIES];
    float mass_of[SANDBOX_MAX_BODIES];
    float theta_of[SANDBOX_MAX_BODIES];
    float ecc_of[SANDBOX_MAX_BODIES];
    float weight_sum = 0.0f;

    for (unsigned i = 0; i < fragments; ++i) {
        r_of[i] = r_in + (r_out - r_in) * sb_rng_float(rng);
        const float u = (r_of[i] - r_in) / (r_out - r_in);
        /* Denser toward the inner edge, with per-fragment irregularity so the
         * disk is not a symmetric ring of identical neighbours. */
        w_of[i] = (1.0f - u) * (0.3f + 0.7f * sb_rng_float(rng)) + 1e-3f;
        weight_sum += w_of[i];
        theta_of[i] = 6.2831853f * sb_rng_float(rng);
        ecc_of[i] = (sb_rng_float(rng) - 0.5f) * 0.10f;
    }
    if (!(weight_sum > 0.0f))
        return;

    for (unsigned i = 0; i < fragments; ++i) {
        mass_of[i] = M_frag * (w_of[i] / weight_sum);
        if (!(mass_of[i] > 0.0f))
            continue;

        /* Near-circular Keplerian orbit about the core. The small eccentricity
         * is what lets neighbouring orbits cross so accretion can happen at
         * all; with perfectly circular orbits nothing ever collides. */
        const float vc = sqrtf(SB_G * M_core / r_of[i]);
        const float speed = vc * (1.0f + ecc_of[i]);
        const float ct = cosf(theta_of[i]), st = sinf(theta_of[i]);

        sb_vec3_t pos = {r_of[i] * ct, r_of[i] * st,
                         (sb_rng_float(rng) - 0.5f) * 0.10f * r_of[i]};
        sb_vec3_t vel = {-speed * st, speed * ct,
                         (sb_rng_float(rng) - 0.5f) * 0.02f * vc};

        const int idx = sb_world_add(w, pos, vel, mass_of[i]);
        if (idx < 0)
            break;
        /* Decouple collision radius from mass: this is the filling-factor knob
         * the design doc uses to sweep how sparse the disk is. */
        w->bodies[idx].radius = cbrtf(mass_of[i]) * size_scale;
    }
}

void sb_measure_accretion(const sb_world_t *initial, unsigned orbits,
                          sb_accretion_sample_t *out, unsigned out_cap)
{
    if (!initial || !out || out_cap == 0u)
        return;

    sb_world_t w = *initial;
    const float dt = 0.004f;
    const float period = 6.2831853f; /* one orbit at r = 1 */
    unsigned step_in_orbit = (unsigned)(period / dt + 0.5f);
    if (step_in_orbit == 0u)
        step_in_orbit = 1u;

    unsigned recorded = 0;
    for (unsigned o = 0; o < orbits && recorded < out_cap; ++o) {
        out[recorded].orbit = o;
        out[recorded].count = w.count;
        ++recorded;

        for (unsigned s = 0; s < step_in_orbit; ++s) {
            sb_step(&w, dt, 1e-2f);
            sb_resolve_collisions(&w);
            sb_prune_invalid(&w);
            if (w.count == 0u)
                break;
        }
    }
    for (unsigned i = recorded; i < out_cap; ++i) {
        out[i].orbit = i;
        out[i].count = w.count;
    }
}

void sb_clock_init(sb_clock_t *c, float dt, unsigned steps_cap)
{
    if (!c)
        return;
    c->accumulator = 0.0f;
    c->dt = dt > 0.0f ? dt : 0.0f;
    c->steps_cap = steps_cap;
    c->elapsed = 0.0;
}

unsigned sb_clock_advance(sb_clock_t *c, uint64_t wall_us, unsigned time_scale)
{
    if (!c || !(c->dt > 0.0f) || c->steps_cap == 0u)
        return 0;
    if (time_scale == 0u) {
        /* Paused: wall time still passes, but no simulated time accumulates. */
        c->accumulator = 0.0f;
        return 0;
    }

    const double scaled_s = (double)wall_us * 1e-6 * (double)time_scale;
    c->accumulator += (float)scaled_s;

    unsigned steps = (unsigned)(c->accumulator / c->dt);
    if (steps > c->steps_cap) {
        /* Drop the backlog instead of queueing it. Carrying the excess would
         * make every later frame try to catch up, and a frame that takes
         * longer than it advances can never do so. */
        steps = c->steps_cap;
        c->accumulator = 0.0f;
    } else {
        c->accumulator -= (float)steps * c->dt;
    }

    c->elapsed += (double)steps * (double)c->dt;
    return steps;
}

void sb_clock_step_once(sb_clock_t *c)
{
    if (c && c->dt > 0.0f)
        c->elapsed += (double)c->dt;
}

uint64_t sb_elapsed_us(const sb_clock_t *c)
{
    if (!c || c->elapsed <= 0.0)
        return 0u;
    return (uint64_t)(c->elapsed * 1e6 + 0.5);
}

/* --- impact scenario ---------------------------------------------------- */

void sb_impact_defaults(sb_impact_params_t *params)
{
    if (!params)
        return;
    /* A Mars-sized body (about a tenth of an Earth mass) striking at a grazing
     * angle: the classic Moon-forming geometry, and the one that reliably makes
     * a disk instead of a single merged lump. */
    params->target_mass = 0.90f;
    params->impactor_mass = 0.10f;
    params->impact_offset = 0.9f;
    params->impact_speed = 1.35f;   /* relative to circular at that radius */
    params->fragments = 48u;
    params->size_scale = 0.30f;
    params->spread = 1.4f;
    params->velocity_spread = 0.18f;
}

void sb_impact_sanitize(sb_impact_params_t *params)
{
    if (!params)
        return;

    /* Masses must leave room for both bodies and sum to less than the unit
     * total, or the debris budget goes negative. */
    if (!(params->impactor_mass > 1e-6f))
        params->impactor_mass = 0.10f;
    if (!(params->target_mass > 1e-6f))
        params->target_mass = 0.90f;
    if (params->target_mass + params->impactor_mass > 1.0f) {
        const float scale = 1.0f / (params->target_mass + params->impactor_mass);
        params->target_mass *= scale;
        params->impactor_mass *= scale;
    }

    if (!(params->impact_offset >= 0.0f) || params->impact_offset > 20.0f)
        params->impact_offset = 0.9f;
    if (!(params->impact_speed > 0.0f) || params->impact_speed > 10.0f)
        params->impact_speed = 1.35f;
    if (params->fragments < 4u)
        params->fragments = 4u;
    if (params->fragments > SANDBOX_MAX_BODIES - 1u)
        params->fragments = SANDBOX_MAX_BODIES - 1u;
    if (!(params->size_scale > 0.0f) || params->size_scale > 4.0f)
        params->size_scale = 0.30f;
    if (!(params->spread > 0.0f) || params->spread > 8.0f)
        params->spread = 1.4f;
    if (!(params->velocity_spread >= 0.0f) || params->velocity_spread > 1.0f)
        params->velocity_spread = 0.18f;
}

void sb_build_impact(sb_world_t *w, sb_rng_t *rng, const sb_impact_params_t *params_in)
{
    if (!w || !rng)
        return;

    sb_impact_params_t params = params_in ? *params_in : (sb_impact_params_t){0};
    sb_impact_sanitize(&params);
    sb_world_clear(w);

    /* The target sits at the origin and stays the anchor: the camera and the
     * local-frame precision path both assume a dominant central mass. */
    if (sb_world_add(w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0},
                     params.target_mass) < 0)
        return;

    const float M = params.target_mass + params.impactor_mass;
    const float debris_mass = params.impactor_mass;
    const unsigned n = params.fragments;

    /* Debris lands in an annulus starting just outside the target, because
     * material that ends up inside it merges on the first step and contributes
     * nothing to the collapse we are trying to show. */
    const float r_in = 1.25f + params.impact_offset * 0.35f;
    const float r_out = r_in + params.spread;

    /* One pass to draw positions and weights, then normalise the weights so the
     * debris mass is exactly the impactor's -- merging conserves mass, so the
     * total must satisfy the caller's budget from the first frame. */
    float radius[SANDBOX_MAX_BODIES];
    float weight[SANDBOX_MAX_BODIES];
    float theta[SANDBOX_MAX_BODIES];
    float ecc[SANDBOX_MAX_BODIES];
    float weight_sum = 0.0f;

    for (unsigned i = 0; i < n; ++i) {
        const float u = sb_rng_float(rng);
        radius[i] = r_in + (r_out - r_in) * u;
        /* Denser toward the inner edge; that is where the shear is fastest and
         * the collapse actually starts. */
        weight[i] = (1.0f - u) * (0.35f + 0.65f * sb_rng_float(rng)) + 5e-3f;
        weight_sum += weight[i];
        theta[i] = 6.2831853f * sb_rng_float(rng);
        /* A wide eccentricity spread is what makes neighbours lap each other.
         * A perfectly circular disk would never collide at all. */
        ecc[i] = (sb_rng_float(rng) - 0.5f) * 2.0f * params.velocity_spread;
    }
    if (!(weight_sum > 0.0f))
        return;

    for (unsigned i = 0; i < n; ++i) {
        const float m = debris_mass * (weight[i] / weight_sum);
        if (!(m > 0.0f))
            continue;

        /* Circular speed about the target, then scaled by the impact energy.
         * speed > 1 on the outer edge would unbind the debris entirely, so the
         * per-fragment factor stays below escape. */
        const float vc = sqrtf(SB_G * M / radius[i]);
        const float speed = vc * (1.0f + ecc[i]);

        const float ct = cosf(theta[i]);
        const float st = sinf(theta[i]);

        /* A modest inclination keeps the disk three-dimensional: a perfectly
         * flat disk reads as a line from edge-on angles. */
        const float z = (sb_rng_float(rng) - 0.5f) * 0.16f * radius[i];

        const sb_vec3_t pos = {radius[i] * ct, radius[i] * st, z};
        /* Prograde: perpendicular to the radius, in the xy plane. */
        const sb_vec3_t vel = {-speed * st, speed * ct,
                               (sb_rng_float(rng) - 0.5f) * 0.06f * vc};

        const int idx = sb_world_add(w, pos, vel, m);
        if (idx < 0)
            break;
        /* Radius decoupled from mass, same knob the disk builder uses. */
        w->bodies[idx].radius = cbrtf(m) * params.size_scale;
    }
}

/* --- opening collision -------------------------------------------------- */

void sb_impact_scene_defaults(sb_impact_scene_t *scene)
{
    if (!scene)
        return;
    /* The Moon-forming geometry: a Mars-sized body (about a tenth of an Earth
     * mass) arriving on a grazing trajectory. Head-on mergers make one bigger
     * lump and are over in a flash; a grazing hit throws material into orbit,
     * which is the part worth watching. */
    scene->target_mass = 0.90f;
    scene->impactor_mass = 0.10f;

    /* Start close enough that the approach is visible but far enough that there
     * is a real approach to see. The pair closes in a little over two seconds of
     * simulated time at 1x, which is the window the opening needs: long enough
     * that the player registers something falling, short enough that nobody is
     * waiting for the game to start.
     *
     * These were tuned by measuring, not by guessing. The numbers matter more
     * than they look: the axial and transverse speeds are what decide whether the
     * impactor hits at all, and an earlier combination produced a clean miss with
     * a periapsis of 2.6 radii from a starting offset of less than one. The
     * scene now falls in on a bound arc that meets the surface. */
    scene->gap = 2.44f;
    scene->impact_parameter = 0.68f;
    scene->closing_speed = 0.95f;
    scene->spin = 0.06f;
}

void sb_build_impact_scene(sb_world_t *w, sb_rng_t *rng,
                           const sb_impact_scene_t *scene_in)
{
    if (!w || !rng)
        return;

    sb_impact_scene_t scene =
        scene_in ? *scene_in : (sb_impact_scene_t){0};
    if (!(scene.target_mass > 0.0f))
        scene.target_mass = 0.90f;
    if (!(scene.impactor_mass > 0.0f))
        scene.impactor_mass = 0.10f;
    if (!(scene.gap > 1.5f))
        scene.gap = 6.0f;
    if (!(scene.impact_parameter >= 0.0f) || scene.impact_parameter > 4.0f)
        scene.impact_parameter = 0.82f;
    if (!(scene.closing_speed > 0.0f) || scene.closing_speed > 8.0f)
        scene.closing_speed = 0.55f;
    if (!(scene.spin >= 0.0f) || scene.spin > 1.0f)
        scene.spin = 0.06f;

    /* Masses share the unit total; the pair together is the whole budget, which
     * keeps this scene comparable with the debris-disk builder. */
    const float total = scene.target_mass + scene.impactor_mass;
    if (total > 1.0f) {
        const float k = 1.0f / total;
        scene.target_mass *= k;
        scene.impactor_mass *= k;
    }

    sb_world_clear(w);

    const int target = sb_world_add(w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0},
                                    scene.target_mass);
    if (target < 0)
        return;

    /* The target's own spin, as a surface velocity on the equator. It is small
     * enough not to unbind anything at the surface: the escape speed from a unit
     * radius is ~1.34, and the spin stays two orders below that. */
    w->bodies[target].vel = (sb_vec3_t){0.0f, 0.0f, scene.spin};
    w->bodies[target].type = SB_TYPE_EARTH;
    /* Its ocean carries heat through the brief opening encounter. */
    w->bodies[target].thermal_tau = 28.0f;

    const float rt = w->bodies[target].radius;

    /* Impactor placed on the -x side, offset in +y by the impact parameter, so
     * the trajectory passes the target rather than through its centre. */
    const float gap = scene.gap * rt;
    const float b = scene.impact_parameter * rt;

    const float impactor_x = -sqrtf(fmaxf(0.0f, gap * gap - b * b));
    const float impactor_y = b;

    /* Both bodies start at the centre of mass, which for a two-body system means
     * the target must carry the reaction velocity. Without this the pair drifts
     * across the screen as it closes, and the camera -- focused on the heaviest
     * body -- would slide with it. Keeping the barycentre at the origin is what
     * makes the collision happen where the camera is looking. */
    const float m_total = scene.target_mass + scene.impactor_mass;
    const float mu = SB_G * m_total;

    /* Decompose the closing velocity about the line of centres.
     *
     * The impactor sits at (-x, +y) and the target at the origin, so the unit
     * vector *toward the target* is (-nx, -ny). The axial component has to point
     * that way -- the first version multiplied by (+nx, +ny) instead, which sent
     * the impactor away from the planet.
     *
     * The transverse component is what gives the encounter its angular momentum.
     * Getting its magnitude right is the difference between a grazing hit and a
     * clean miss, and that is not obvious from the parameters: an orbit's
     * periapsis depends on the angular momentum and the energy together, and a
     * body that is plainly aimed at a planet can still swing past it. The first
     * tuning pass produced exactly that -- an impact parameter well inside the
     * two radii, and a periapsis of 2.6 radii, because the transverse speed was
     * too close to circular.
     *
     * The velocities are therefore expressed against the *circular* speed at this
     * separation, which is the scale that makes the outcome legible:
     *
     *   transverse -> 1   the impactor orbits instead of falling
     *   transverse near 0 it falls straight in
     *
     * The chosen fraction is low enough that the computed periapsis lands inside
     * the two radii and the collision is inevitable. */
    const float v_circ = sqrtf(mu / gap);
    const float approach = scene.closing_speed / .95f;
    const float v_axial = 0.55f * v_circ * approach;
    const float v_trans = 0.46f * v_circ * (.80f + .20f * approach);

    const float nx = impactor_x / gap;
    const float ny = impactor_y / gap;

    const float vix = -v_axial * nx + v_trans * ny;
    const float viy = -v_axial * ny - v_trans * nx;

    /* Each body gets the share that keeps the barycentre stationary. */
    const float fi = scene.target_mass / m_total;
    const float ft = scene.impactor_mass / m_total;

    const int impactor = sb_world_add(
        w, (sb_vec3_t){impactor_x, impactor_y, 0.0f},
        (sb_vec3_t){vix * fi, viy * fi, 0.0f}, scene.impactor_mass);
    if (impactor < 0)
        return;

    w->bodies[impactor].type = SB_TYPE_MARS;
    w->bodies[target].vel.x += -vix * ft;
    w->bodies[target].vel.y += -viy * ft;

    /* A few small satellites already in orbit, so the scene has more than two
     * things in it before the collision and the trails have something to draw.
     * They are part of the target's mass budget, carved out of it. */
    unsigned made = 0;
    const unsigned wanted = 5u;
    for (unsigned i = 0; i < wanted; ++i) {
        const float r = 1.9f + 0.55f * (float)i +
                        0.35f * sb_rng_float(rng);
        const float theta = 6.2831853f * sb_rng_float(rng);
        const float m = scene.target_mass * 0.006f;
        const float vc = sqrtf(SB_G * scene.target_mass / r);
        const float ct = cosf(theta), st = sinf(theta);
        const int idx = sb_world_add(
            w, (sb_vec3_t){r * ct, r * st, (sb_rng_float(rng) - 0.5f) * 0.14f},
            (sb_vec3_t){-vc * st, vc * ct, 0.0f}, m);
        if (idx < 0)
            break;
        w->bodies[idx].type = SB_TYPE_ROCK;
        ++made;
    }
    /* Take the satellites' mass back out of the target so the total stays 1. */
    if (made > 0u)
        w->bodies[target].mass -= scene.target_mass * 0.006f * (float)made;
    w->bodies[target].radius = sb_radius_from_mass(w->bodies[target].mass);
}

float sb_impact_time_estimate(const sb_world_t *w)
{
    if (!w || w->count < 2u)
        return -1.0f;

    /* The two heaviest bodies are the pair that matters; anything else is debris
     * by comparison and cannot change when the big two meet. */
    unsigned a = 0;
    for (unsigned i = 1; i < w->count; ++i)
        if (w->bodies[i].mass > w->bodies[a].mass)
            a = i;
    unsigned b = (a == 0u) ? 1u : 0u;
    for (unsigned i = 0; i < w->count; ++i) {
        if (i == a)
            continue;
        if (w->bodies[i].mass > w->bodies[b].mass)
            b = i;
    }

    const sb_body_t *ba = &w->bodies[a];
    const sb_body_t *bb = &w->bodies[b];

    /* Work in the pair's relative coordinates. Only the relative motion decides
     * when they touch, and in relative coordinates the two-body problem is one
     * body of reduced mass in a fixed field -- which is exact, not an
     * approximation. */
    float rx = bb->pos.x - ba->pos.x;
    float ry = bb->pos.y - ba->pos.y;
    float rz = bb->pos.z - ba->pos.z;
    float vx = bb->vel.x - ba->vel.x;
    float vy = bb->vel.y - ba->vel.y;
    float vz = bb->vel.z - ba->vel.z;

    float r = sqrtf(rx * rx + ry * ry + rz * rz);
    const float reach = ba->radius + bb->radius;
    if (!(r > reach))
        return 0.0f;

    const float closing0 = -(rx * vx + ry * vy + rz * vz) / r;
    if (!(closing0 > 1e-5f))
        return -1.0f; /* separating: no meeting from this geometry */

    /*
     * Propagate rather than approximate.
     *
     * The straight-line answer, even with a constant-acceleration correction,
     * was wrong by a factor of four on the default scene -- 5.6 s reported
     * against 1.5 s actual. The reason is that a grazing encounter is a curved
     * approach: the impactor swings in on an arc, and neither the radial speed
     * nor a constant pull describes that. Rather than adding terms to an
     * approximation that was already three terms deep, this integrates the exact
     * relative two-body motion with the same symplectic step the simulation
     * uses. It is called once per scene change, so the cost is irrelevant and
     * the answer is the one the integrator will actually produce.
     *
     * The step is coarser than the simulation's, which is fine: this only has to
     * be accurate enough to schedule a spark burst and report the moment, and
     * the collision itself is detected from the merge.
     */
    const float mu = SB_G * (ba->mass + bb->mass);
    const float dt = 0.01f;
    const unsigned max_steps = 200000u; /* 2000 time units: generous, bounded */

    for (unsigned s = 0; s < max_steps; ++s) {
        /* Velocity Verlet on the relative state: acceleration depends only on
         * the separation, so this is two half-kicks around a drift. */
        const float r2 = rx * rx + ry * ry + rz * rz;
        if (!(r2 > 1e-12f))
            return (float)s * dt;
        const float inv = 1.0f / (r2 * sqrtf(r2));
        const float ax0 = -mu * inv * rx;
        const float ay0 = -mu * inv * ry;
        const float az0 = -mu * inv * rz;

        vx += 0.5f * dt * ax0;
        vy += 0.5f * dt * ay0;
        vz += 0.5f * dt * az0;

        rx += dt * vx;
        ry += dt * vy;
        rz += dt * vz;

        const float r2b = rx * rx + ry * ry + rz * rz;
        if (!(r2b > 1e-12f))
            return (float)(s + 1u) * dt;
        const float invb = 1.0f / (r2b * sqrtf(r2b));
        const float ax1 = -mu * invb * rx;
        const float ay1 = -mu * invb * ry;
        const float az1 = -mu * invb * rz;

        vx += 0.5f * dt * ax1;
        vy += 0.5f * dt * ay1;
        vz += 0.5f * dt * az1;

        r = sqrtf(r2b);
        if (r <= reach)
            return (float)(s + 1u) * dt;

        /* If the pair is now separating and still further apart than it started,
         * it is on an unbound trajectory that misses. Report that rather than
         * grinding through the whole budget. */
        const float closing = -(rx * vx + ry * vy + rz * vz) / r;
        if (s > 50u && closing < 0.0f && r > (ba->radius + bb->radius) * 3.0f)
            return -1.0f;
    }
    return -1.0f;
}

void sb_build_binary(sb_world_t *w, float primary_mass, float companion_mass,
                     float separation, float eccentricity)
{
    if (!w)
        return;
    if (!(primary_mass > 0.0f))
        primary_mass = 0.9f;
    if (!(companion_mass > 0.0f))
        companion_mass = 0.1f;
    if (!(separation > 0.5f))
        separation = 2.4f;
    if (!(eccentricity >= 0.0f) || eccentricity > 0.85f)
        eccentricity = 0.15f;

    sb_world_clear(w);

    const float total = primary_mass + companion_mass;
    const float mu = SB_G * total;

    /* Circular speed at this separation, then the eccentricity correction: for a
     * body at periapsis of an orbit with eccentricity e, the speed is
     * v_circ * sqrt((1+e)/(1-e)). Placing the companion at periapsis is what
     * makes the orbit visibly elliptical from the first frame instead of
     * circular for half a period before the shape shows. */
    const float vc = sqrtf(mu / separation);
    const float v = vc * sqrtf((1.0f + eccentricity) / (1.0f - eccentricity));

    const int primary = sb_world_add(w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0},
                                     primary_mass);
    if (primary < 0)
        return;

    const int companion = sb_world_add(w, (sb_vec3_t){separation, 0, 0},
                                       (sb_vec3_t){0, v, 0}, companion_mass);
    if (companion < 0)
        return;

    /* Barycentre fix. The relative speed v is distributed so the pair's total
     * momentum is zero: each body takes the share proportional to the *other*
     * body's mass, so M_p*(-v*ft) + M_c*(v*fp) = 0 exactly. Without this the
     * pair drifts and the camera -- which follows the heaviest body -- slides
     * off the scene with it. */
    const float ft = companion_mass / total;
    const float fp = primary_mass / total;
    w->bodies[primary].vel.y = -v * ft;
    w->bodies[companion].vel.y = v * fp;

    /* A couple of satellites around the primary, so the trails show two
     * different periods at once. Their mass comes out of the primary, and their
     * momentum has to come out of the whole system -- adding them afterwards
     * without correcting left the pair with a net drift, which the regression
     * caught as a non-zero total momentum. */
    float satellite_mass = 0.0f;
    float satellite_px = 0.0f, satellite_py = 0.0f, satellite_pz = 0.0f;
    unsigned satellites = 0u;
    for (unsigned i = 0; i < 3u; ++i) {
        const float r = 1.15f + 0.42f * (float)i;
        const float vc2 = sqrtf(SB_G * primary_mass / r);
        const float m = primary_mass * 0.004f;
        const int idx = sb_world_add(w, (sb_vec3_t){-r, 0.0f, 0.0f},
                                     (sb_vec3_t){0.0f, -vc2, 0.0f}, m);
        if (idx < 0)
            break;
        satellite_mass += m;
        satellite_py -= m * vc2;
        ++satellites;
    }

    /* Take the satellites' share out of the primary body and off the system's
     * momentum, so both totals stay exact. */
    if (satellites > 0u) {
        w->bodies[primary].mass -= satellite_mass;
        const float remaining = primary_mass - satellite_mass + companion_mass;
        if (remaining > 1e-6f) {
            w->bodies[primary].vel.x -= satellite_px / remaining;
            w->bodies[primary].vel.y -= satellite_py / remaining;
            w->bodies[primary].vel.z -= satellite_pz / remaining;
        }
        w->bodies[primary].radius = sb_radius_from_mass(w->bodies[primary].mass);
    }
}

int sb_world_add_typed(sb_world_t *w, sb_vec3_t pos, sb_vec3_t vel,
                          float mass, float radius, sb_body_type_t type)
{
    const int index = sb_world_add(w, pos, vel, mass);
    if (index < 0)
        return index;
    w->bodies[index].radius = radius;
    w->bodies[index].type = (uint8_t)type;
    if (type == SB_TYPE_STAR)
        w->bodies[index].temp_k = stellar_temperature(&w->bodies[index]);
    else if (type == SB_TYPE_BLACKHOLE)
        w->bodies[index].temp_k = SB_SPACE_TEMP_K;
    return index;
}

static const sb_ammo_profile_t ammo_profiles[SB_AMMO_COUNT] = {
    {"ROCK", SB_TYPE_ROCK, SB_LAUNCH_MASS, .144225f},
    {"MOON", SB_TYPE_MOON, .0123f, .15f},
    {"EARTH", SB_TYPE_EARTH, 1.0f, .43f},
    {"SATURN", SB_TYPE_RINGED, 4.8f, 1.0f},
    {"STAR", SB_TYPE_STAR, SB_SOLAR_MASS, SB_SOLAR_RADIUS},
    {"BHOLE", SB_TYPE_BLACKHOLE, 14.0f, .68f},
};

const sb_ammo_profile_t *sb_ammo_profile(sb_ammo_t ammo)
{
    return &ammo_profiles[(unsigned)ammo < SB_AMMO_COUNT ? ammo : SB_AMMO_ROCK];
}

const char *sb_body_name(const sb_body_t *body)
{
    static const char *const names[SB_TYPE_COUNT] = {
        "BODY", "STAR", "EARTH", "MARS", "JUPITER", "SATURN", "ROCK", "BHOLE", "MOON"
    };
    if (body->fragment == SB_FRAGMENT_HOT_GAS)
        return "HOT GAS";
    if (body->fragment)
        return "DEBRIS";
    if (sb_body_is_chthonian(body))
        return "CORE";
    if (body->remnant && body->type != SB_TYPE_BLACKHOLE)
        return "REMNANT";
    return names[sb_body_type(body)];
}

int sb_world_launch(sb_world_t *w, sb_ammo_t ammo, sb_vec3_t p, sb_vec3_t v)
{
    const sb_ammo_profile_t *profile = sb_ammo_profile(ammo);
    const int index = sb_world_add(w, p, v, profile->mass);
    if (index >= 0) {
        sb_body_t *b = &w->bodies[index];
        b->type = (uint8_t)profile->type;
        b->radius = profile->radius;
        if (b->type == SB_TYPE_STAR || b->type == SB_TYPE_BLACKHOLE)
            b->temp_k = sb_equilibrium_k(w, (unsigned)index);
    }
    return index;
}

static unsigned satellite(sb_world_t *w, unsigned primary, float distance,
                          float phase, float inclination, float speed_factor,
                          float mass, float radius, sb_body_type_t type)
{
    const sb_body_t p = w->bodies[primary];
    const float c = cosf(phase), s = sinf(phase);
    const float ci = cosf(inclination), si = sinf(inclination);
    const float speed = speed_factor * sqrtf(SB_G * (p.mass + mass) / distance);
    return sb_world_add_typed(w, (sb_vec3_t){p.pos.x + c * distance, p.pos.y + s * ci * distance,
                                   p.pos.z + s * si * distance},
                        (sb_vec3_t){p.vel.x - s * speed, p.vel.y + c * ci * speed,
                                   p.vel.z + c * si * speed}, mass, radius, type);
}

static void center_momentum(sb_world_t *w)
{
    float m = 0.0f;
    sb_vec3_t v = {0};
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        m += b->mass;
        v.x += b->mass * b->vel.x;
        v.y += b->mass * b->vel.y;
        v.z += b->mass * b->vel.z;
    }
    for (unsigned i = 0; i < w->count; ++i) {
        w->bodies[i].vel.x -= v.x / m;
        w->bodies[i].vel.y -= v.y / m;
        w->bodies[i].vel.z -= v.z / m;
    }
}

void sb_build_preset(sb_world_t *w, sb_rng_t *rng, sb_preset_t preset)
{
    if (!w)
        return;
    sb_world_clear(w);
    switch (preset) {
    case SB_PRESET_SOLAR: {
        sb_world_add_typed(w, (sb_vec3_t){0}, (sb_vec3_t){0}, 24.0f, 1.46f, SB_TYPE_STAR);
        const unsigned earth = satellite(w, 0, 5.4f, 2.79f, .31f, 1.0f, .97f, .43f, SB_TYPE_EARTH);
        satellite(w, earth, .63f, .16f, .15f, -1.0f, .009f, .095f, SB_TYPE_MOON);
        satellite(w, 0, 8.65f, 1.31f, .04f, 1.0f, .068f, .31f, SB_TYPE_MARS);
        satellite(w, 0, 13.0f, -1.65f, -.06f, .99f, .35f, 1.00f, SB_TYPE_RINGED);
        satellite(w, 0, 3.15f, -.24f, .08f, 1.0f, .035f, .18f, SB_TYPE_ROCK);
        satellite(w, 0, 10.7f, .42f, -.04f, 1.0f, .48f, .86f, SB_TYPE_GAS_GIANT);
        break;
    }
    case SB_PRESET_SATURN:
        sb_world_add_typed(w, (sb_vec3_t){0}, (sb_vec3_t){0}, 4.8f, 1.0f, SB_TYPE_RINGED);
        satellite(w, 0, 3.67f, .48f, .04f, 1.0f, .018f, .17f, SB_TYPE_ROCK);
        satellite(w, 0, 4.42f, .74f, .12f, 1.0f, .047f, .26f, SB_TYPE_ROCK);
        satellite(w, 0, 4.76f, -1.94f, -.20f, .99f, .026f, .22f, SB_TYPE_ROCK);
        satellite(w, 0, 5.75f, -1.91f, .08f, 1.0f, .034f, .24f, SB_TYPE_ROCK);
        satellite(w, 0, 2.37f, 2.65f, -.12f, 1.0f, .012f, .32f, SB_TYPE_ROCK);
        break;
    case SB_PRESET_BHOLE:
        sb_world_add_typed(w, (sb_vec3_t){0}, (sb_vec3_t){0}, 14.0f, .68f, SB_TYPE_BLACKHOLE);
        satellite(w, 0, 5.87f, 2.55f, .58f, .99f, .22f, .25f, SB_TYPE_STAR);
        satellite(w, 0, 4.24f, -.64f, -.45f, 1.0f, .029f, .20f, SB_TYPE_MARS);
        satellite(w, 0, 4.85f, .94f, .36f, .94f, .081f, .27f, SB_TYPE_GAS_GIANT);
        satellite(w, 0, 3.82f, -1.83f, .52f, 1.16f, .075f, .19f, SB_TYPE_STAR);
        satellite(w, 0, 3.26f, -2.05f, -.27f, .98f, .014f, .16f, SB_TYPE_EARTH);
        break;
    case SB_PRESET_BINARY:
        sb_world_add_typed(w, (sb_vec3_t){-1.575f, 0, 0}, (sb_vec3_t){0, -.680f, 0},
                  4.4f, .87f, SB_TYPE_STAR);
        sb_world_add_typed(w, (sb_vec3_t){1.925f, 0, 0}, (sb_vec3_t){0, .831f, 0},
                  3.6f, .66f, SB_TYPE_STAR);
        /* A dense terrestrial planet survives the inclined passage close to
         * both stars. Its closest approach stays outside the fluid Roche limit. */
        sb_world_add_typed(w, (sb_vec3_t){-.9494f, 1.9968f, 1.5024f},
                  (sb_vec3_t){.6271f, -.3700f, -.9399f}, .10f, .15f, SB_TYPE_EARTH);
        sb_world_add_typed(w, (sb_vec3_t){0, 8.10f, .25f}, (sb_vec3_t){-.99f, 0, .025f},
                  .075f, .35f, SB_TYPE_GAS_GIANT);
        break;
    case SB_PRESET_EMPTY:
        break;
    case SB_PRESET_IMPACT:
    default: {
        sb_impact_scene_t scene;
        sb_impact_scene_defaults(&scene);
        scene.gap = 4.7f;
        scene.closing_speed = 7.6f;
        sb_build_impact_scene(w, rng, &scene);
        break;
    }
    }
    if (w->count)
        center_momentum(w);
}

const char *sb_preset_name(sb_preset_t preset)
{
    static const char *const names[SB_PRESET_COUNT] = {
        "SOLAR", "IMPACT", "SATURN", "BHOLE", "BINARY", "EMPTY"
    };
    return (unsigned)preset < SB_PRESET_COUNT ? names[preset] : names[SB_PRESET_IMPACT];
}
