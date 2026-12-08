#include "sandbox_saver.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#define CHAOS_ESCAPE 27.0f
#define STELLAR_ESCAPE 58.0f
#define STELLAR_ESCAPE_HARD 110.0f
#define THREE_CAMERA_RADIUS 18.0f
#define THREE_CAMERA_MAX 68.0f
#define CHAOS_ROUND_US 240000000u
#define REFILL_US 4200000u
#define FADE_US 360000u
#define YAW_PERIOD_US 125663706u
#define PITCH_PERIOD_US 28559933u

typedef struct {
    sb_vec3_t pos, vel;
    float mass;
    unsigned stars;
} barycenter_t;

static sb_vec3_t add(sb_vec3_t a, sb_vec3_t b)
{
    return (sb_vec3_t){a.x + b.x, a.y + b.y, a.z + b.z};
}

static sb_vec3_t sub(sb_vec3_t a, sb_vec3_t b)
{
    return (sb_vec3_t){a.x - b.x, a.y - b.y, a.z - b.z};
}

static sb_vec3_t mul(sb_vec3_t a, float f)
{
    return (sb_vec3_t){f * a.x, f * a.y, f * a.z};
}

static float dot(sb_vec3_t a, sb_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static int is_star(const sb_body_t *body)
{
    return body->type == SB_TYPE_STAR && !body->remnant;
}

static barycenter_t barycenter(const sb_world_t *world, const sb_body_t *core, int stars_only)
{
    barycenter_t center = {0};
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        if (stars_only && !is_star(b))
            continue;
        if (core) {
            const sb_vec3_t r = sub(b->pos, core->pos);
            if (dot(r, r) > CHAOS_ESCAPE * CHAOS_ESCAPE)
                continue;
        }
        center.mass += b->mass;
        center.pos = add(center.pos, mul(b->pos, b->mass));
        center.vel = add(center.vel, mul(b->vel, b->mass));
        center.stars += is_star(b);
    }
    if (center.mass > 0.0f) {
        const float inverse = 1.0f / center.mass;
        center.pos = mul(center.pos, inverse);
        center.vel = mul(center.vel, inverse);
    }
    return center;
}

static void center_initial_conditions(sb_world_t *world)
{
    const barycenter_t center = barycenter(world, NULL, 0);
    for (unsigned i = 0; i < world->count; ++i) {
        sb_body_t *b = &world->bodies[i];
        b->pos = sub(b->pos, center.pos);
        b->vel = sub(b->vel, center.vel);
    }
}

static float random_range(sb_saver_t *s, float lo, float hi)
{
    return lo + (hi - lo) * sb_rng_float(&s->rng);
}

static unsigned next_family(sb_saver_t *s)
{
    const unsigned all = (1u << SB_SAVER_FAMILIES) - 1u;
    unsigned *played = &s->used_families[s->mode - SB_SAVER_CHAOS];
    const bool new_cycle = *played == all;
    if (new_cycle)
        *played = 0u;
    /* A shuffle bag visits every family. Avoid repeating the last scene at
     * the bag boundary when NEXT is pressed within the same mode. */
    unsigned choices = all & ~*played;
    if (new_cycle)
        choices &= ~(1u << s->family);
    unsigned list[SB_SAVER_FAMILIES], count = 0;
    for (unsigned i = 0; i < SB_SAVER_FAMILIES; ++i) {
        if (choices & (1u << i))
            list[count++] = i;
    }
    const unsigned choice = list[sb_rng_next(&s->rng) % count];
    *played |= 1u << choice;
    return choice;
}

static int add_star(sb_world_t *world, sb_vec3_t pos, sb_vec3_t vel, float mass,
                    float radius, sb_spectrum_t spectrum)
{
    const int index = sb_world_add_typed(world, pos, vel, mass, radius, SB_TYPE_STAR);
    if (index >= 0)
        world->bodies[index].spectrum = (uint8_t)spectrum;
    return index;
}

typedef struct { sb_body_type_t type; float mass, radius; } planet_t;

static const planet_t terrestrial[] = {
    {SB_TYPE_ROCK, .015f, .11f}, {SB_TYPE_MOON, .070f, .23f},
    {SB_TYPE_EARTH, .71f, .50f}, {SB_TYPE_MARS, .35f, .40f},
    {SB_TYPE_RINGED, 2.25f, .76f}, {SB_TYPE_GAS_GIANT, 1.52f, .68f}
};

static void orbit(sb_saver_t *s, barycenter_t host, const planet_t *body, float range,
                  float phase, float path_speed, float radial_speed)
{
    const float inclination = random_range(s, -.26f, .26f);
    const float c = cosf(phase), q = sinf(phase);
    const float ci = cosf(inclination), si = sinf(inclination);
    const sb_vec3_t radial = {c, q * ci, q * si}, tangent = {-q, c * ci, c * si};
    const float speed = sqrtf(SB_G * (host.mass + body->mass) / range);
    const sb_vec3_t vel = mul(add(mul(tangent, path_speed), mul(radial, radial_speed)), speed);
    sb_world_add_typed(&s->world, add(host.pos, mul(radial, range)),
                      add(host.vel, vel), body->mass, body->radius, body->type);
}

static void chaos_pair(sb_saver_t *s, sb_body_type_t primary, float m0, float m1, float radius,
                       float separation)
{
    const float mass = m0 + m1, v = sqrtf(SB_G * mass / separation);
    const float f0 = m1 / mass, f1 = m0 / mass;
    const sb_vec3_t p = {-separation * f0, 0, 0}, u = {0, -v * f0, 0};
    if (primary == SB_TYPE_STAR)
        add_star(&s->world, p, u, m0, radius, SB_SPECTRUM_BLUE);
    else
        sb_world_add_typed(&s->world, p, u, m0, radius, primary);
    add_star(&s->world, (sb_vec3_t){separation * f1, 0, 0}, (sb_vec3_t){0, v * f1, 0},
             m1, .80f, SB_SPECTRUM_ORANGE);
}

static void build_chaos(sb_saver_t *s)
{
    const float mass = random_range(s, .90f, 1.10f);
    const float phase = random_range(s, 0.0f, 6.2831853f);
    switch (s->family) {
    case 0: /* Single star, several planets on distinct orbits. */
        add_star(&s->world, (sb_vec3_t){0}, (sb_vec3_t){0}, 23.0f * mass, 1.27f, SB_SPECTRUM_GOLD);
        break;
    case 1: /* Circumbinary planets. */
        chaos_pair(s, SB_TYPE_STAR, 17.0f * mass, 8.7f * mass, 1.10f, 4.9f);
        break;
    case 2: /* A giant with a dense, slightly inclined moon system. */
        sb_world_add_typed(&s->world, (sb_vec3_t){0}, (sb_vec3_t){0},
                           9.6f * mass, 1.25f, SB_TYPE_RINGED);
        break;
    default: /* Black hole, a luminous companion, and grazing worlds. */
        chaos_pair(s, SB_TYPE_BLACKHOLE, 25.0f * mass, 9.5f * mass, .72f, 5.8f);
        break;
    }
    s->core_id = s->world.bodies[0].id;
    const barycenter_t center = barycenter(&s->world, NULL, 0);
    const unsigned count = s->family == 0u ? 5u : 6u;
    for (unsigned i = 0; i < count; ++i) {
        const float angle = phase + 2.3999632f * i + random_range(s, -.30f, .30f);
        if (s->family == 2u) {
            planet_t moon = terrestrial[i % 2u];
            moon.mass *= random_range(s, .8f, 1.2f);
            const float radius = 2.9f + .83f * i;
            orbit(s, center, &moon, radius, angle, i ? 1.0f : .65f, i ? 0.0f : -.26f);
        } else {
            const planet_t *body = &terrestrial[(i + 2u) % 6u];
            const float inner = s->family == 1u ? 8.1f : (s->family == 0u ? 4.0f : 5.6f);
            const float radius = inner + 1.21f * i + random_range(s, -.15f, .15f);
            const bool graze = s->family == 3u && i % 3u == 0u;
            orbit(s, center, body, radius, angle,
                  graze ? .58f : random_range(s, .87f, 1.09f), graze ? -.25f : .0f);
        }
    }
}

enum { FIGURE_EIGHT, ASYMMETRIC_TRIANGLE, BINARY_INTRUDER, NESTED_HIERARCHY };

/* Initial states for the chaotic families in units of length L and mass M.
 * Velocities scale as sqrt(GM/L) before the virial calibration. */
typedef struct {
    sb_vec3_t p[3], v[3], planet_p, planet_v;
    float length, mass[3], virial;
} chaotic_triple_t;

static const chaotic_triple_t chaotic_triples[] = {
    {
        {{-.95f, -.47f, .03f}, {.92f, -.32f, -.01f}, {.17f, .94f, -.02f}},
        {{.59f, -.76f, .08f}, {.32f, .67f, -.025f}, {-.91f, .05f, -.04f}},
        {1.48257f, -.22447f, .83284f}, {-.72049f, .06144f, -.19127f},
        8.4f, {40.0f, 35.0f, 31.0f}, .49f
    },
    {
        {{-.41f, -.36f, -.02f}, {.41f, -.36f, .02f}, {.96f, 1.72f, .10f}},
        {{.10f, -.81f, .01f}, {.10f, .81f, -.01f}, {-.67f, .12f, -.06f}},
        {-1.84f, .58f, .29f}, {-.16f, -.94f, -.05f},
        8.6f, {39.0f, 35.0f, 28.0f}, .51f
    }
};

static sb_vec3_t orient(sb_vec3_t v, float c, float q)
{
    return (sb_vec3_t){c * v.x - q * v.y, q * v.x + c * v.y, v.z};
}

static sb_vec3_t jitter(sb_saver_t *s, sb_vec3_t v, float extent)
{
    return add(v, (sb_vec3_t){random_range(s, -extent, extent),
        random_range(s, -extent, extent), random_range(s, -extent, extent)});
}

static void add_three_star(sb_world_t *world, unsigned i, sb_vec3_t p, sb_vec3_t v, float mass)
{
    static const float visual_radius[] = {.64f, 1.11f, 1.35f};
    const unsigned display_pct = 220u;
    const int slot = add_star(world, p, v, mass, visual_radius[i] / (.01f * display_pct),
                              (sb_spectrum_t)(SB_SPECTRUM_BLUE + i));
    world->bodies[slot].display_radius_pct = display_pct;
}

static void build_figure_eight(sb_saver_t *s, float theta)
{
    /* Chenciner-Montgomery choreography in G = m = 1 units. Newtonian
     * similarity scaling and a common rotation preserve the stellar state. */
    static const sb_vec3_t p[] = {{-.97000436f, .24308753f, 0},
                                 {.97000436f, -.24308753f, 0}, {0, 0, 0}};
    static const sb_vec3_t v[] = {{.466203685f, .43236573f, 0},
                                 {.466203685f, .43236573f, 0}, {-.93240737f, -.86473146f, 0}};
    const float mass = 37.0f, length = 7.8f;
    const float speed = sqrtf(SB_G * mass / length);
    const float c = cosf(theta), q = sinf(theta);
    for (unsigned i = 0; i < 3u; ++i) {
        add_three_star(&s->world, i, mul(orient(p[i], c, q), length),
                       mul(orient(v[i], c, q), speed), mass);
    }
    const planet_t planet = {SB_TYPE_EARTH, .002f, .185f};
    orbit(s, (barycenter_t){.mass = 3.0f * mass}, &planet, 3.0f * length,
          theta - 1.0f, 1.0f, 0.0f);
}

static void build_nested_hierarchy(sb_saver_t *s, float theta)
{
    const float m0 = 22.0f, m1 = 20.0f, m2 = 14.0f, inner_mass = m0 + m1;
    const float inner = 2.8f, outer = 5.5f * inner;
    const planet_t planet = {SB_TYPE_EARTH, .002f, .040f};
    const float c = cosf(theta), q = sinf(theta);
    const float inner_speed = sqrtf(SB_G * inner_mass / inner);
    const float outer_speed = sqrtf(SB_G * (inner_mass + m2 + planet.mass) / outer);

    /* Circular, coplanar stellar orbits. At e_out = 0 and q_out = 1/3,
     * Mardling-Aarseth requires a_out / a_in > 3.14. */
    const sb_vec3_t separation = {inner * c, inner * q, 0};
    const sb_vec3_t relative_velocity = {-inner_speed * q, inner_speed * c, 0};
    add_three_star(&s->world, 0u, mul(separation, -m1 / inner_mass),
                   mul(relative_velocity, -m1 / inner_mass), m0);
    add_three_star(&s->world, 1u, mul(separation, m0 / inner_mass),
                   mul(relative_velocity, m0 / inner_mass), m1);
    const barycenter_t companion = {
        .pos = {-outer * q, outer * c, 0},
        .vel = {-outer_speed * c, -outer_speed * q, 0},
        .mass = m2
    };
    add_three_star(&s->world, 2u, companion.pos, companion.vel, companion.mass);
    /* The planet orbits the outer star within its habitable zone and
     * outside its Roche limit. The inner binary contributes irradiation. */
    orbit(s, companion, &planet, 2.2f, theta + 1.2f, 1.0f, 0.0f);
}

static void build_chaotic_three(sb_saver_t *s, float theta)
{
    sb_world_t *world = &s->world;
    const chaotic_triple_t *trial = &chaotic_triples[s->family - ASYMMETRIC_TRIANGLE];
    const float c = cosf(theta), q = sinf(theta);
    const float length = trial->length * random_range(s, .986f, 1.014f);
    const float velocity = sqrtf(SB_G * trial->mass[0] / length);
    for (unsigned i = 0; i < 3u; ++i) {
        add_three_star(world, i, mul(orient(jitter(s, trial->p[i], .006f), c, q), length),
            mul(orient(jitter(s, trial->v[i], .007f), c, q), velocity),
            trial->mass[i]);
    }
    sb_world_add_typed(world,
        mul(orient(jitter(s, trial->planet_p, .012f), c, q), length),
        mul(orient(jitter(s, trial->planet_v, .012f), c, q), velocity),
        .43f, .185f, SB_TYPE_EARTH);

    center_initial_conditions(world);
    float kinetic = 0.0f;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        kinetic += .5f * b->mass * dot(b->vel, b->vel);
    }
    const float binding = kinetic - sb_energy(world);
    const float factor = sqrtf(trial->virial * binding / kinetic);
    for (unsigned i = 0; i < world->count; ++i)
        world->bodies[i].vel = mul(world->bodies[i].vel, factor);
}

static void build_three(sb_saver_t *s)
{
    const float theta = random_range(s, .54f, 1.17f);
    if (s->family == FIGURE_EIGHT) {
        build_figure_eight(s, theta);
        center_initial_conditions(&s->world);
    } else if (s->family == NESTED_HIERARCHY) {
        build_nested_hierarchy(s, theta);
        center_initial_conditions(&s->world);
    } else {
        build_chaotic_three(s, theta);
    }
    sb_body_t *planet = &s->world.bodies[3];
    s->planet_id = planet->id;
    planet->display_radius_pct = 210u;
    /* A thin radiating surface follows short periapsis passes quickly. */
    planet->thermal_tau = .10f;
    planet->temp_k = sb_equilibrium_k(&s->world, 3u);
}

void sb_saver_start(sb_saver_t *s, sb_saver_mode_t mode)
{
    const sb_saver_mode_t previous = s->mode;
    s->mode = mode;
    if (mode == SB_SAVER_OFF)
        return;
    if (!s->rng.state)
        s->rng.state = 20261207u;
    if (previous != mode)
        s->family = SB_SAVER_FAMILIES;
    s->family = next_family(s);
    ++s->rounds;
    s->spark_rng.state = sb_rng_next(&s->rng);
    s->age_us = s->restart_at_us = s->core_id = s->planet_id = 0u;
    s->refill_at_us = REFILL_US;
    s->pending = SB_SAVER_CONTINUE;
    s->initial_yaw = random_range(s, -.21f, .20f);
    s->distance = 0.0f;

    memset(&s->world, 0, sizeof(s->world));
    sb_world_clear(&s->world);
    s->world.ejecta_limit = mode == SB_SAVER_CHAOS ? 20u : 16u;
    memset(&s->trails, 0, sizeof(s->trails));
    s->trails.saver = 1;
    sb_sparks_clear(&s->sparks);
    sb_clock_init(&s->clock, SB_PLAY_DT, SB_PLAY_STEPS_CAP);
    if (mode == SB_SAVER_CHAOS) {
        build_chaos(s);
        center_initial_conditions(&s->world);
    } else {
        build_three(s);
    }
}

static bool escaping(const sb_body_t *body, barycenter_t center, float limit)
{
    const sb_vec3_t r = sub(body->pos, center.pos);
    return dot(r, r) > limit * limit && dot(r, sub(body->vel, center.vel)) > 0.0f;
}

static bool three_escaping(const sb_body_t *body, barycenter_t system)
{
    const float rest_mass = system.mass - body->mass;
    if (!(rest_mass > 0.0f))
        return false;

    /* Removing the body's contribution moves the reference from the
     * system barycenter to the barycenter of the remaining bodies. */
    const float to_rest = system.mass / rest_mass;
    const sb_vec3_t r = mul(sub(body->pos, system.pos), to_rest);
    const float r2 = dot(r, r);
    if (r2 > STELLAR_ESCAPE_HARD * STELLAR_ESCAPE_HARD)
        return true;
    if (r2 <= STELLAR_ESCAPE * STELLAR_ESCAPE)
        return false;
    const sb_vec3_t dv = mul(sub(body->vel, system.vel), to_rest);
    return dot(r, dv) > 0.0f && .5f * dot(dv, dv) > SB_G * rest_mass / sqrtf(r2);
}

static unsigned refill(sb_saver_t *s, barycenter_t center)
{
    const unsigned proposed = 2u + sb_rng_next(&s->rng) % 3u;
    const unsigned before = s->world.count;
    const unsigned offset = sb_rng_next(&s->rng) % 4u;
    for (unsigned i = 0; i < proposed && s->world.count < SANDBOX_MAX_BODIES; ++i) {
        const unsigned kind = sb_rng_next(&s->rng) % 9u == 0u ? 4u : (offset + i) % 4u;
        orbit(s, center, &terrestrial[kind], random_range(s, 9.0f, 12.6f),
              random_range(s, 0.0f, 6.2831853f), random_range(s, .46f, .98f),
              random_range(s, -.50f, -.16f));
    }
    return s->world.count - before;
}

static void schedule(sb_saver_t *s, sb_saver_restart_t reason, uint32_t delay)
{
    if (!s->pending) {
        s->pending = reason;
        s->restart_at_us = s->age_us + delay;
    }
}

sb_saver_update_t sb_saver_update(sb_saver_t *s, uint32_t wall_us)
{
    sb_saver_update_t result = {0};
    if (s->mode == SB_SAVER_OFF)
        return result;
    if (s->mode == SB_SAVER_CHAOS && wall_us > CHAOS_ROUND_US)
        wall_us = CHAOS_ROUND_US;
    s->age_us += wall_us;
    if (s->pending) {
        if (s->age_us >= s->restart_at_us) {
            result.restarted = s->pending;
            sb_saver_start(s, s->mode);
        }
        return result;
    }

    sb_world_t *world = &s->world;
    if (s->mode == SB_SAVER_CHAOS) {
        const int slot = sb_find_body(world, s->core_id);
        if (slot < 0 || world->bodies[slot].remnant) {
            schedule(s, SB_SAVER_CORE_LOST, 700000u);
            return result;
        }
        const barycenter_t center = barycenter(world, &world->bodies[slot], 0);
        for (unsigned i = world->count; i > 0; --i) {
            const sb_body_t *b = &world->bodies[i - 1u];
            if (b->id != s->core_id && escaping(b, center, CHAOS_ESCAPE)) {
                sb_world_delete(world, b->id);
                ++result.recycled;
            }
        }
        if (s->age_us >= CHAOS_ROUND_US - FADE_US) {
            schedule(s, SB_SAVER_TIMEOUT, FADE_US);
        } else if (s->age_us >= s->refill_at_us && world->count < SB_SAVER_REFILL_THRESHOLD) {
            result.refilled = refill(s, center);
            s->refill_at_us = s->age_us + REFILL_US;
        }
    } else {
        const barycenter_t center = barycenter(world, NULL, 0);
        if (center.stars < 3u) {
            schedule(s, SB_SAVER_STARS_MERGED, 2100000u);
            return result;
        }
        for (unsigned i = 0; i < world->count; ++i) {
            if (is_star(&world->bodies[i]) && three_escaping(&world->bodies[i], center)) {
                schedule(s, SB_SAVER_STAR_ESCAPED, 1500000u);
                return result;
            }
        }
        const int planet = sb_find_body(world, s->planet_id);
        if (planet < 0 || world->bodies[planet].type != SB_TYPE_EARTH ||
            three_escaping(&world->bodies[planet], center)) {
            schedule(s, SB_SAVER_PLANET_LOST, 1800000u);
        }
    }
    return result;
}

static float frame_radius(const sb_body_t *b)
{
    float r = sb_body_render_radius(b);
    if (b->type == SB_TYPE_STAR)
        r *= 1.8f;
    else if (b->type == SB_TYPE_RINGED || b->type == SB_TYPE_BLACKHOLE)
        r *= 2.5f;
    return r;
}

static bool important(const sb_body_t *b, barycenter_t center, float limit)
{
    const sb_vec3_t r = sub(b->pos, center.pos);
    const float max = b->fragment ? limit * .57f : limit;
    return dot(r, r) <= max * max || (!b->fragment && !escaping(b, center, limit));
}

static sb_vec3_t three_camera_focus(const sb_world_t *world, sb_vec3_t fallback)
{
    sb_vec3_t focus = {0};
    float weight = 0.0f;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        if (!is_star(b))
            continue;
        float nearest2 = INFINITY;
        for (unsigned j = 0; j < world->count; ++j) {
            if (j == i || !is_star(&world->bodies[j]))
                continue;
            const sb_vec3_t r = sub(world->bodies[j].pos, b->pos);
            nearest2 = fminf(nearest2, dot(r, r));
        }
        /* Ease an isolated star out of the focus as it leaves the group. */
        const float isolation = nearest2 / (THREE_CAMERA_RADIUS * THREE_CAMERA_RADIUS);
        const float mass = b->mass / (1.0f + isolation * isolation);
        focus = add(focus, mul(b->pos, mass));
        weight += mass;
    }
    return weight > 0.0f ? mul(focus, 1.0f / weight) : fallback;
}

static float orbit_phase(uint64_t age_us, uint32_t period_us)
{
    /* Reduce the wall clock while it is still exact in integer microseconds. */
    return (float)(age_us % period_us) * (6.283185307f / (float)period_us);
}

sb_camera_t sb_saver_camera(sb_saver_t *s, const sb_viewport_t *vp, float wall_dt)
{
    const bool three = s->mode == SB_SAVER_3BODY;
    const float yaw = s->initial_yaw + orbit_phase(s->age_us, YAW_PERIOD_US);
    const float pitch = .16f + .14f * sinf(orbit_phase(s->age_us, PITCH_PERIOD_US));
    const int slot = sb_find_body(&s->world, s->core_id);
    const barycenter_t center = barycenter(&s->world,
        slot >= 0 ? &s->world.bodies[slot] : NULL, three);
    const sb_vec3_t target = three && center.stars >= 3u
        ? three_camera_focus(&s->world, center.pos) : center.pos;
    if (center.mass > 0.0f) {
        const float follow = s->distance > 0.0f ? wall_dt / (.48f + wall_dt) : 1.0f;
        s->focus = add(s->focus, mul(sub(target, s->focus), follow));
    }
    sb_camera_t basis = sb_camera_orbit(s->focus, yaw, pitch, 1.0f, vp);
    sb_view_t view;
    sb_view_build(&basis, &view);
    const float tx = .83f * view.tan_half * view.aspect, ty = .84f * view.tan_half;
    const float expand_x = sqrtf(1.0f + tx * tx), expand_y = sqrtf(1.0f + ty * ty);
    const float minimum = three ? 21.5f : 23.0f;
    float fit = minimum;
    for (unsigned i = 0; i < s->world.count; ++i) {
        const sb_body_t *b = &s->world.bodies[i];
        if (!three && !important(b, center, CHAOS_ESCAPE))
            continue;
        float x, y, z;
        sb_view_local(&view, b->pos, &x, &y, &z);
        z -= 1.0f;
        const float r = frame_radius(b);
        const float span_x = (fabsf(x) + r * expand_x) / tx;
        const float span_y = (fabsf(y) + r * expand_y) / ty;
        /* Keep the main discs at a comfortable apparent size when a star
         * swings toward the eye. This also bounds the corona pixel cost. */
        float body_fit = fmaxf(fmaxf(span_x, span_y), 16.0f * sb_body_render_radius(b)) - z;
        if (three) {
            /* Fade out distant orbits in the fit while following the core. */
            const sb_vec3_t offset = sub(b->pos, target);
            const float core2 = THREE_CAMERA_RADIUS * THREE_CAMERA_RADIUS;
            const float fade = (4.0f * core2 - dot(offset, offset)) / (3.0f * core2);
            const float t = fminf(1.0f, fmaxf(0.0f, fade));
            body_fit = minimum + t * t * (3.0f - 2.0f * t) * (body_fit - minimum);
        }
        fit = fmaxf(fit, body_fit);
    }
    const float desired = three ? fminf(fit * 1.10f, THREE_CAMERA_MAX) : fit * 1.10f;
    if (!(s->distance > 0.0f)) {
        s->distance = three ? fminf(desired * 1.08f, THREE_CAMERA_MAX) : desired * 1.08f;
    } else {
        const bool zoom_out = (three ? desired : fit) > s->distance;
        const float settle = wall_dt / ((zoom_out ? .24f : 1.25f) + wall_dt);
        s->distance += (desired - s->distance) * settle;
        if (!three)
            s->distance = fmaxf(s->distance, .93f * fit);
    }
    return sb_camera_orbit(s->focus, yaw, pitch, s->distance, vp);
}

unsigned sb_saver_opacity(const sb_saver_t *s)
{
    uint64_t fade = s->age_us;
    if (s->pending && s->restart_at_us > s->age_us &&
        s->restart_at_us - s->age_us < fade)
        fade = s->restart_at_us - s->age_us;
    return fade >= FADE_US ? 32u : (unsigned)((fade * 32u) / FADE_US);
}

const char *sb_saver_name(sb_saver_mode_t mode)
{
    return mode == SB_SAVER_3BODY ? "3BODY" : (mode == SB_SAVER_CHAOS ? "CHAOS" : "OFF");
}

const char *sb_saver_family(const sb_saver_t *s)
{
    static const char *const names[2][SB_SAVER_FAMILIES] = {
        {"solar_system", "circumbinary", "moon_swarm", "black_hole"},
        {[FIGURE_EIGHT] = "figure_eight", [ASYMMETRIC_TRIANGLE] = "asymmetric_triangle",
         [BINARY_INTRUDER] = "binary_intruder", [NESTED_HIERARCHY] = "nested_hierarchy"}
    };
    return s->mode == SB_SAVER_OFF ? "none" : names[s->mode - SB_SAVER_CHAOS][s->family];
}

const char *sb_saver_restart_name(sb_saver_restart_t reason)
{
    static const char *const names[] = {
        "continue", "timeout", "core_lost", "stars_merged", "star_escaped", "planet_lost"
    };
    return names[reason];
}
