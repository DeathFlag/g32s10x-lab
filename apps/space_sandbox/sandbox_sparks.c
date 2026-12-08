#include "sandbox_sparks.h"
#include "sandbox_raster.h"

#include <math.h>
#include <stddef.h>

#define SB_EMBER_SECONDS 1.04f

/*
 * Spark simulation and rendering.
 *
 * See sandbox_sparks.h for why these are not bodies. The short version: they
 * exist to make an impact look like it released energy, and paying O(N^2) for
 * that would be paying physics prices for decoration.
 */

void sb_sparks_clear(sb_sparks_t *s)
{
    if (!s)
        return;
    /* Zero the whole pool, not just the life field.
     *
     * Leaving the positions behind made a cleared pool compare unequal to a
     * freshly built one: the dead slots held the previous scene's coordinates,
     * which is invisible at runtime -- dead sparks are skipped everywhere -- but
     * turns every "same seed, same scene" assertion into a mystery. A clear that
     * leaves state behind is not a clear. */
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i)
        s->spark[i] = (sb_spark_t){0};
    s->live = s->steam = s->tidal_gas = 0;
    s->tide_delay = 0.0f;
    s->wave_size = 0.0f;
    s->wave_age = 0.0f;
    s->wave_on_surface = s->nova = 0;
    s->wave_velocity = (sb_vec3_t){0};
    s->wave_origin = s->wave_normal = (sb_vec3_t){0};
    s->ember_count = 0;
    for (unsigned i = 0; i < SB_MAX_SHATTER_BURSTS; ++i)
        s->embers[i] = (sb_ember_cloud_t){0};
}

static void burst(sb_sparks_t *s, sb_rng_t *rng, sb_vec3_t origin,
                   sb_vec3_t bias_dir, float speed, float spread, unsigned count,
                   const sb_impact_event_t *event)
{
    if (!s || !rng)
        return;
    if (!(speed > 0.0f))
        return;
    if (!(spread >= 0.0f))
        spread = 0.35f;

    /* Normalise the bias once. A zero vector means an isotropic burst, which is
     * what a head-on collision should look like; a grazing one leans. */
    float bx = bias_dir.x, by = bias_dir.y, bz = bias_dir.z;
    const float blen = sqrtf(bx * bx + by * by + bz * bz);
    if (blen > 1e-6f) {
        bx /= blen;
        by /= blen;
        bz /= blen;
    } else {
        bx = by = bz = 0.0f;
    }

    /* Gather the free slots first, then consume random numbers only for the
     * sparks actually placed.
     *
     * The order matters and is not obvious. An earlier version walked the whole
     * pool and drew random numbers as it found a free slot, which made the
     * generator's stream depend on where the holes were -- so two identical
     * bursts from the same seed produced different sparks, and a captured frame
     * could not be reproduced. Collecting the slots first makes the number of
     * draws a function of `count` alone. */
    unsigned slot[SANDBOX_MAX_SPARKS];
    unsigned room = 0;
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i)
        if (!(s->spark[i].life > 0.0f))
            slot[room++] = i;

    if (count > room)
        count = room;
    if (count == 0u)
        return;

    for (unsigned k = 0; k < count; ++k) {
        sb_spark_t *sp = &s->spark[slot[k]];

        /* Direction on the unit sphere from two uniform angles. acosf gives the
         * uniform-in-solid-angle distribution; using the raw angle would clump
         * the burst at the poles, which reads as two jets rather than a spray. */
        const float u = 2.0f * sb_rng_float(rng) - 1.0f;
        const float phi = 6.2831853f * sb_rng_float(rng);
        const float r_xy = sqrtf(fmaxf(0.0f, 1.0f - u * u));
        const float dx = r_xy * cosf(phi);
        const float dy = r_xy * sinf(phi);
        const float dz = u;

        /* A spherical spray for zero bias, otherwise a cone around the
         * outgoing surface normal and the tangential collision impulse. */
        const float scatter = blen > 1e-6f ? 0.48f : 1.0f;
        const float vx = bx + dx * scatter, vy = by + dy * scatter, vz = bz + dz * scatter;
        const float v = speed * (0.62f + 1.18f * sb_rng_float(rng)) /
                        sqrtf(vx * vx + vy * vy + vz * vz);
        const float shell = spread > 0.0f ? spread : .02f;
        sp->pos = (sb_vec3_t){origin.x + dx * shell, origin.y + dy * shell, origin.z + dz * shell};
        sp->vel = (sb_vec3_t){vx * v, vy * v, vz * v};
        const float life = 1.15f + 1.65f * sb_rng_float(rng);
        sp->life = life;
        sp->life0 = life;
        /* World-space size, so a spark keeps its apparent size as the camera
         * zooms instead of turning into a dot the moment the player leans in. */
        sp->size = 0.014f + 0.026f * sb_rng_float(rng);
        sp->heat = 0.55f + 0.45f * sb_rng_float(rng);
        sp->anchor_id = 0;
        sp->steam = sp->tidal_gas = 0;
        if (event) {
            sp->vel.x += event->velocity.x;
            sp->vel.y += event->velocity.y;
            sp->vel.z += event->velocity.z;
            sp->life = sp->life0 = life * (event->atmospheric ? .45f : .36f);
            sp->heat = .2f + .8f * sp->heat;
            sp->anchor_id = event->atmospheric ? event->survivor_id : 0;
        }
    }
    s->live += count;
}

void sb_sparks_burst(sb_sparks_t *s, sb_rng_t *rng, sb_vec3_t origin,
                     sb_vec3_t bias_dir, float speed, float spread, unsigned count)
{
    burst(s, rng, origin, bias_dir, speed, spread, count, NULL);
}

static void tidal_dust(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *event)
{
    const sb_vec3_t n = event->normal, tangent = event->ejecta;
    const sb_vec3_t up = {n.y * tangent.z - n.z * tangent.y,
        n.z * tangent.x - n.x * tangent.z, n.x * tangent.y - n.y * tangent.x};
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i) {
        sb_spark_t *sp = &s->spark[i];
        if (sp->life > 0.0f)
            continue;
        const float a = (2.0f * sb_rng_float(rng) - 1.0f) * event->radius * 3.2f;
        const float b = (2.0f * sb_rng_float(rng) - 1.0f) * event->radius * .55f;
        const float c = (2.0f * sb_rng_float(rng) - 1.0f) * event->radius * .24f;
        sp->pos = (sb_vec3_t){event->origin.x + a * tangent.x + b * n.x + c * up.x,
            event->origin.y + a * tangent.y + b * n.y + c * up.y,
            event->origin.z + a * tangent.z + b * n.z + c * up.z};
        sp->vel = (sb_vec3_t){event->velocity.x - a * n.x + c * up.x,
            event->velocity.y - a * n.y + c * up.y, event->velocity.z - a * n.z + c * up.z};
        sp->life = sp->life0 = 2.4f + 4.0f * sb_rng_float(rng);
        sp->size = .01f;
        sp->heat = .13f + .29f * sb_rng_float(rng);
        sp->anchor_id = event->primary_id;
        sp->steam = sp->tidal_gas = 0;
        ++s->live;
    }
}


static void vent_steam(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *contact)
{
    if (contact->vapor < 14u || s->steam >= SB_MAX_STEAM)
        return;
    unsigned remaining = contact->vapor > 165u ? 2u : 1u;
    const sb_vec3_t n = contact->normal, tangent = contact->ejecta;
    const sb_vec3_t across = {n.y * tangent.z - n.z * tangent.y,
        n.z * tangent.x - n.x * tangent.z, n.x * tangent.y - n.y * tangent.x};
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS && remaining && s->steam < SB_MAX_STEAM; ++i) {
        sb_spark_t *sp = &s->spark[i];
        if (sp->life > 0.0f)
            continue;
        const float edge = contact->impactor_radius * (.5f + .36f * sb_rng_float(rng));
        const float side = (sb_rng_float(rng) < .5f ? -1.0f : 1.0f);
        const float along = (.9f * sb_rng_float(rng) - .65f);
        const float up = .54f + 1.32f * sb_rng_float(rng);
        const float flare = side * (.56f + 1.20f * sb_rng_float(rng));
        const float life = .29f + .30f * sb_rng_float(rng);
        *sp = (sb_spark_t){
            .pos = {contact->origin.x + .038f * n.x + edge * side * across.x,
                    contact->origin.y + .038f * n.y + edge * side * across.y,
                    contact->origin.z + .038f * n.z + edge * side * across.z},
            .vel = {contact->velocity.x + up * n.x + along * tangent.x + flare * across.x,
                    contact->velocity.y + up * n.y + along * tangent.y + flare * across.y,
                    contact->velocity.z + up * n.z + along * tangent.z + flare * across.z},
            .life = life, .life0 = life, .heat = .64f + .36f * sb_rng_float(rng),
            .size = .037f + .23f * edge, .steam = 1
        };
        ++s->live;
        ++s->steam;
        --remaining;
    }
}

static void sparks_contact(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *event)
{
    vent_steam(s, rng, event);
    if (s->live - s->steam >= 50u)
        return;
    const sb_vec3_t n = event->normal, tangent = event->ejecta;
    if (event->kind != SB_IMPACT_GRAZE &&
        (event->contact_started || event->fragments || event->vapor > 32u ||
         (event->atmospheric && event->depth > .012f))) {
        const sb_vec3_t origin = {event->origin.x + n.x * .052f,
            event->origin.y + n.y * .052f, event->origin.z + n.z * .052f};
        const sb_vec3_t axis = {n.x + .68f * tangent.x, n.y + .68f * tangent.y, n.z + .68f * tangent.z};
        const float escape = sqrtf(2.0f * SB_G * event->survivor_mass / event->radius);
        burst(s, rng, origin, axis, escape * (event->atmospheric ? .65f : 1.07f),
              .016f + .25f * event->impactor_radius, event->contact_started ? 6u : 1u + event->fragments, event);
    }
    if (event->kind == SB_IMPACT_GRAZE || (event->depth > .023f && event->heat > .67f)) {
        const sb_vec3_t reverse = {event->velocity.x - event->impactor_velocity.x,
            event->velocity.y - event->impactor_velocity.y, event->velocity.z - event->impactor_velocity.z};
        const float speed = sqrtf(reverse.x * reverse.x + reverse.y * reverse.y + reverse.z * reverse.z);
        if (speed <= .5f)
            return;
        /* These embers inherit the incoming core's velocity and trail it
         * as they decelerate. Debris mass is handled by the contact solver. */
        sb_impact_event_t tail = *event;
        tail.velocity = event->impactor_velocity;
        const unsigned count = event->kind == SB_IMPACT_GRAZE ? 8u : 1u;
        burst(s, rng, event->impactor_pos, reverse, speed * .32f,
              .55f * event->impactor_radius, count, &tail);
    }
}

void sb_sparks_impact(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *impact)
{
    if (!s || !rng || !impact || impact->shatter_pending || !(impact->radius > 0.0f))
        return;
    if (impact->continuous) {
        sparks_contact(s, rng, impact);
        return;
    }
    if (impact->atmospheric) {
        const sb_vec3_t n = impact->normal, bias = impact->ejecta;
        const float r = impact->radius;
        const sb_vec3_t origin = {impact->origin.x + n.x * r * .05f,
                                  impact->origin.y + n.y * r * .05f,
                                  impact->origin.z + n.z * r * .05f};
        const sb_vec3_t axis = {n.x + .38f * bias.x, n.y + .38f * bias.y, n.z + .38f * bias.z};
        const float escape = sqrtf(2.0f * SB_G * impact->survivor_mass / r);
        const float heat = fminf(1.0f, fmaxf(0.0f, impact->heat));
        burst(s, rng, origin, axis, escape * (.29f + .30f * heat), .040f * r,
              20u + (unsigned)(47.0f * heat), impact);
        return; /* The cloud-top wave rotates with the atmospheric scar. */
    }
    if (impact->heat < .10f)
        return;
    if (impact->kind == SB_IMPACT_TIDE) {
        tidal_dust(s, rng, impact);
        return;
    }
    if (impact->kind == SB_IMPACT_SUPERNOVA) {
        const float speed = sqrtf(2.0f * impact->energy / (impact->survivor_mass + impact->impactor_mass));
        s->nova = 1;
        s->wave_on_surface = 0;
        s->wave_origin = impact->origin;
        s->wave_velocity = impact->velocity;
        s->wave_size = impact->radius;
        s->wave_age = 0.0f;
        sb_sparks_burst(s, rng, impact->origin, (sb_vec3_t){0}, speed * .87f,
                        impact->radius * .6f, 144u);
        return;
    }
    const sb_vec3_t n = impact->normal;
    const float r = impact->radius;
    const sb_vec3_t origin = {impact->origin.x + n.x * r * .032f,
                              impact->origin.y + n.y * r * .032f,
                              impact->origin.z + n.z * r * .032f};
    const float escape = sqrtf(2.0f * SB_G * (impact->survivor_mass + impact->impactor_mass) / r);
    const int total_breakup = impact->kind == SB_IMPACT_DISRUPT;
    const unsigned count = impact->kind == SB_IMPACT_ACCRETE
        ? 10u + (unsigned)(28.0f * impact->heat) : 26u + (unsigned)(92.0f * impact->heat);
    sb_sparks_burst(s, rng, origin, total_breakup ? (sb_vec3_t){0} : impact->ejecta,
                    escape * (total_breakup ? 2.0f : 1.45f), .055f * r, count);
    if (!s->nova && (s->wave_size == 0.0f || s->wave_age > .18f || r > s->wave_size)) {
        s->wave_origin = origin;
        s->wave_normal = n;
        s->wave_age = 0.0f;
        s->wave_size = r;
        s->wave_on_surface = impact->kind != SB_IMPACT_NONE && impact->survivor_id != 0;
    }
}

void sb_sparks_shatter(sb_sparks_t *s, sb_rng_t *rng, const sb_impact_event_t *event)
{
    unsigned slot = s->ember_count;
    if (slot < SB_MAX_SHATTER_BURSTS) {
        ++s->ember_count;
    } else {
        slot = 0;
        for (unsigned i = 1; i < SB_MAX_SHATTER_BURSTS; ++i)
            if (s->embers[i].age > s->embers[slot].age)
                slot = i;
    }
    s->embers[slot] = (sb_ember_cloud_t){
        .pos = event->origin, .velocity = event->velocity, .radius = event->radius, .heat = event->heat
    };
    const float speed = 1.70f * sqrtf(2.0f * event->energy / event->impactor_mass);
    burst(s, rng, event->origin, (sb_vec3_t){0}, speed, .36f * event->radius,
          event->kind == SB_IMPACT_TIDE ? 42u : 68u, event);
    if (event->kind == SB_IMPACT_TIDE)
        tidal_dust(s, rng, event);
}

static void stream_pair(sb_spark_t *inner, sb_spark_t *outer, sb_rng_t *rng,
                        const sb_body_t *planet, const sb_body_t *primary)
{
    const sb_vec3_t offset = {planet->pos.x - primary->pos.x, planet->pos.y - primary->pos.y,
                              planet->pos.z - primary->pos.z};
    const float distance = sqrtf(sb_dot3(offset, offset));
    const sb_vec3_t radial = {offset.x / distance, offset.y / distance, offset.z / distance};
    const sb_vec3_t relative = {planet->vel.x - primary->vel.x, planet->vel.y - primary->vel.y,
                                planet->vel.z - primary->vel.z};
    const float vr = sb_dot3(relative, radial);
    sb_vec3_t tangent = {relative.x - vr * radial.x, relative.y - vr * radial.y,
                         relative.z - vr * radial.z};
    const float orbital_speed = sqrtf(sb_dot3(tangent, tangent));
    if (orbital_speed < 1e-5f)
        tangent = fabsf(radial.z) < .8f ? (sb_vec3_t){-radial.y, radial.x, 0}
                                         : (sb_vec3_t){0, -radial.z, radial.y};
    const float inverse = 1.0f / sqrtf(sb_dot3(tangent, tangent));
    tangent = (sb_vec3_t){tangent.x * inverse, tangent.y * inverse, tangent.z * inverse};
    const sb_vec3_t normal = {radial.y * tangent.z - radial.z * tangent.y,
        radial.z * tangent.x - radial.x * tangent.z, radial.x * tangent.y - radial.y * tangent.x};
    const float circular = sqrtf(SB_G * primary->mass / distance);
    const float orbital_time = distance / circular;
    const float radius = planet->radius;
    const float reach = radius * (1.0f + sb_gas_tide_stretch(planet));
    const float flux = sqrtf(planet->gas_tide.flow);
    for (unsigned side = 0; side < 2; ++side) {
        /* L1 falls inward. L2 leaves outward with less angular momentum,
         * so it trails the planet and turns back under the primary's gravity. */
        const float tip = side ? .98f * reach : -fminf(.98f * reach, .94f * (distance - primary->radius));
        const float smear = (sb_rng_float(rng) - .5f) * radius * .20f;
        const float height = (sb_rng_float(rng) - .5f) * radius * .19f;
        const float spread = (sb_rng_float(rng) - .5f) * circular;
        const float away = (side ? .19f : -.37f) * circular + .12f * spread;
        const float along = fminf(orbital_speed, 1.1f * circular) * (side ? .68f : .73f)
            + .12f * circular + .27f * spread;
        const float vertical = .13f * spread;
        const float life = fminf(2.10f, fmaxf(.48f, orbital_time * (side ? .94f : .76f))) *
            (.91f + .18f * sb_rng_float(rng));
        sb_spark_t *sp = side ? outer : inner;
        *sp = (sb_spark_t){
            .pos = {planet->pos.x + radial.x * tip + tangent.x * smear + normal.x * height,
                    planet->pos.y + radial.y * tip + tangent.y * smear + normal.y * height,
                    planet->pos.z + radial.z * tip + tangent.z * smear + normal.z * height},
            .vel = {primary->vel.x + radial.x * away + tangent.x * along + normal.x * vertical,
                    primary->vel.y + radial.y * away + tangent.y * along + normal.y * vertical,
                    primary->vel.z + radial.z * away + tangent.z * along + normal.z * vertical},
            .life = life, .life0 = life, .size = radius * (.07f + .09f * sb_rng_float(rng)),
            .heat = flux * (side ? .73f : 1.0f) * (.72f + .28f * sb_rng_float(rng)),
            .anchor_id = primary->id, .tidal_gas = 1
        };
    }
}

void sb_sparks_gas_tides(sb_sparks_t *s, sb_rng_t *rng, const sb_world_t *w, float dt)
{
    enum { MAX_TIDAL_GAS = 92 };
    if (!w->gas_tide_active) {
        s->tide_delay = 0.0f;
        return;
    }
    s->tide_delay -= dt;
    if (s->tide_delay > 0.0f)
        return;
    s->tide_delay += .022f * w->gas_tide_active;
    unsigned slot = 0;
    for (unsigned i = 0; i < w->count && s->tidal_gas + 2u <= MAX_TIDAL_GAS; ++i) {
        const sb_body_t *body = &w->bodies[i];
        if (body->gas_tide.flow <= 0.0f)
            continue;
        const int primary = sb_find_body(w, body->tide_primary);
        if (primary < 0)
            continue;
        while (slot < SANDBOX_MAX_SPARKS && s->spark[slot].life > 0.0f)
            ++slot;
        if (slot == SANDBOX_MAX_SPARKS)
            break;
        const unsigned inner = slot++;
        while (slot < SANDBOX_MAX_SPARKS && s->spark[slot].life > 0.0f)
            ++slot;
        if (slot >= SANDBOX_MAX_SPARKS)
            break;
        stream_pair(&s->spark[inner], &s->spark[slot++], rng, body, &w->bodies[primary]);
        s->live += 2u;
        s->tidal_gas += 2u;
    }
}

void sb_sparks_step(sb_sparks_t *s, const sb_world_t *w, int attractor, float dt)
{
    if (!s || !(dt > 0.0f))
        return;

    if (s->wave_size > 0.0f) {
        s->wave_age += dt;
        if (s->nova) {
            s->wave_origin.x += dt * s->wave_velocity.x;
            s->wave_origin.y += dt * s->wave_velocity.y;
            s->wave_origin.z += dt * s->wave_velocity.z;
        }
        if (s->wave_age > (s->nova ? 1.8f : .82f)) {
            s->wave_size = 0.0f;
            s->nova = 0;
        }
    }
    for (unsigned i = 0; i < s->ember_count;) {
        sb_ember_cloud_t *cloud = &s->embers[i];
        cloud->age += dt;
        if (cloud->age >= SB_EMBER_SECONDS) {
            *cloud = s->embers[--s->ember_count];
            s->embers[s->ember_count] = (sb_ember_cloud_t){0};
        } else {
            cloud->pos.x += dt * cloud->velocity.x;
            cloud->pos.y += dt * cloud->velocity.y;
            cloud->pos.z += dt * cloud->velocity.z;
            ++i;
        }
    }
    if (!s->live)
        return;

    /* One attractor, or none. Pulling from every body would cost the per-frame
     * O(sparks x bodies) the two-tier design exists to avoid, and would not
     * change a spark's path enough to see: they are all inside one dominant
     * body's well for the whole of their short life. */
    const sb_body_t *dominant = w && attractor >= 0 && (unsigned)attractor < w->count
        ? &w->bodies[attractor] : NULL;
    const sb_body_t *anchored = NULL;
    uint32_t anchor_id = 0;

    unsigned live = 0;
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i) {
        sb_spark_t *sp = &s->spark[i];
        if (!(sp->life > 0.0f))
            continue;

        if (sp->anchor_id && sp->anchor_id != anchor_id) {
            anchor_id = sp->anchor_id;
            const int at = sb_find_body(w, anchor_id);
            anchored = at >= 0 ? &w->bodies[at] : NULL;
        }
        const sb_body_t *source = sp->anchor_id && anchored ? anchored : dominant;
        if (source && !sp->steam) {
            const float dx = sp->pos.x - source->pos.x;
            const float dy = sp->pos.y - source->pos.y;
            const float dz = sp->pos.z - source->pos.z;
            const float r2 = dx * dx + dy * dy + dz * dz;
            if (sp->tidal_gas && r2 <= source->radius * source->radius) {
                sp->life = 0.0f;
                --s->tidal_gas;
                continue;
            }
            /* Softened at small radii so a spark spawned inside the target's
             * silhouette does not get a singular kick on its first step. */
            const float soft = 0.06f;
            const float denom = r2 + soft * soft;
            const float inv = 1.0f / (denom * sqrtf(denom));
            /* The attractor's own mass, from the world: a heavier core pulls its
             * ejecta back faster, which is the visible difference between a
             * planet and a pebble eating the same impactor. */
            const float acceleration = -SB_G * source->mass * inv * dt;
            sp->vel.x += acceleration * dx;
            sp->vel.y += acceleration * dy;
            sp->vel.z += acceleration * dz;
        }
        sp->pos.x += sp->vel.x * dt;
        sp->pos.y += sp->vel.y * dt;
        sp->pos.z += sp->vel.z * dt;

        sp->life -= dt;
        if (sp->life <= 0.0f) {
            sp->life = 0.0f;
            if (sp->steam) {
                --s->steam;
                sp->steam = 0;
            }
            if (sp->tidal_gas)
                --s->tidal_gas;
            continue;
        }
        ++live;
    }
    s->live = live;
}

/* Add one channel, saturating. Additive colour on RGB565 without this wraps at
 * every channel ceiling and turns a bright spark into a dark one -- the same
 * class of bug that made the first star field magenta. */
static inline unsigned add_sat(unsigned base, unsigned add, unsigned max)
{
    const unsigned v = base + add;
    return v > max ? max : v;
}

static inline uint16_t add_rgb(uint16_t color, unsigned ar, unsigned ag, unsigned ab)
{
    const unsigned r = add_sat(color >> 11, ar, 31u);
    const unsigned g = add_sat((color >> 5) & 63u, ag, 63u);
    const unsigned b = add_sat(color & 31u, ab, 31u);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Plot one additive pixel, clipped to the viewport. */
static inline void add_pixel(uint16_t *pixels, unsigned stride,
                             const sb_viewport_t *vp, int x, int y,
                             unsigned ar, unsigned ag, unsigned ab)
{
    if (x < 0 || y < 0 || (unsigned)x >= vp->w || (unsigned)y >= vp->h)
        return;
    uint16_t *dst = &pixels[(size_t)(vp->y + y) * stride + (size_t)(vp->x + x)];
    *dst = add_rgb(*dst, ar, ag, ab);
}

static void light_segment(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                          float x, float y, float dx, float dy, float heat, int trail)
{
    const float span = fmaxf(fabsf(dx), fabsf(dy));
    if (span > 40.0f) {
        dx *= 40.0f / span;
        dy *= 40.0f / span;
    }
    const unsigned steps = (unsigned)fminf(40.0f, span) + 1u;
    const float inv = 1.0f / (float)steps;
    for (unsigned j = 0; j <= steps; ++j) {
        const float t = (float)j * inv;
        const float fade = trail ? (1.0f - t) : 1.0f;
        const float h = fade * heat;
        const float bright = h * h;
        const int ix = (int)floorf(x + dx * t + .5f), iy = (int)floorf(y + dy * t + .5f);
        const unsigned r = (unsigned)(h * 31.0f);
        const unsigned g = (unsigned)(h * 14.0f + bright * 48.0f);
        const unsigned b = (unsigned)(bright * bright * 26.0f);
        add_pixel(pixels, stride, vp, ix, iy, r, g, b);
        if (trail && j < steps / 3u && heat > .55f)
            add_pixel(pixels, stride, vp, ix + 1, iy, r / 3u, g / 3u, b / 3u);
    }
}

static void draw_shock(const sb_sparks_t *s, const sb_view_t *v, uint16_t *pixels,
                       unsigned stride, const sb_viewport_t *vp)
{
    const sb_vec3_t n = s->wave_normal;
    sb_vec3_t a = fabsf(n.z) < .8f ? (sb_vec3_t){-n.y, n.x, 0.0f}
                                   : (sb_vec3_t){0.0f, -n.z, n.y};
    const float inv = 1.0f / sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    a = (sb_vec3_t){a.x * inv, a.y * inv, a.z * inv};
    const sb_vec3_t b = {n.y * a.z - n.z * a.y, n.z * a.x - n.x * a.z,
                        n.x * a.y - n.y * a.x};
    const float progress = s->wave_age / .82f;
    const float size = s->wave_size * (.08f + 1.73f * progress);
    const float opacity = (1.0f - progress) * .70f;
    float sin_a = 0.0f, cos_a = 1.0f;
    float last_x = 0.0f, last_y = 0.0f, last_z = 0.0f;
    for (unsigned i = 0; i <= 40u; ++i) {
        const sb_vec3_t p = {
            s->wave_origin.x + (a.x * cos_a + b.x * sin_a) * size,
            s->wave_origin.y + (a.y * cos_a + b.y * sin_a) * size,
            s->wave_origin.z + (a.z * cos_a + b.z * sin_a) * size
        };
        float x, y, z;
        sb_view_project(v, p, vp->w, vp->h, &x, &y, &z);
        if (i > 0u && z > .015f && last_z > .015f &&
            fabsf(x - last_x) < 40.0f && fabsf(y - last_y) < 40.0f)
            light_segment(pixels, stride, vp, last_x, last_y, x - last_x, y - last_y, opacity, 0);
        last_x = x; last_y = y; last_z = z;
        const float next_s = sin_a * .98768834f + cos_a * .15643446f;
        cos_a = cos_a * .98768834f - sin_a * .15643446f;
        sin_a = next_s;
    }
}

static void draw_nova(const sb_sparks_t *s, const sb_view_t *v, uint16_t *pixels,
                      unsigned stride, const sb_viewport_t *vp)
{
    float cx, cy, z;
    sb_view_project(v, s->wave_origin, vp->w, vp->h, &cx, &cy, &z);
    if (z <= .10f)
        return;
    const float scale = .5f * vp->h * s->wave_size / (z * v->tan_half);
    const float age = s->wave_age, radius = scale * (1.02f + 4.9f * age);
    if (radius < 1.0f)
        return;
    const float shell = radius * (1.18f + .10f * age);
    const int y0 = (int)fmaxf(0.0f, floorf(cy - shell));
    const int y1 = (int)fminf((float)vp->h, ceilf(cy + shell));
    const float inverse = 1.0f / radius;
    const float brightness = fmaxf(0.0f, 1.0f - age / 1.8f);
    const float flash_strength = fmaxf(0.0f, 1.0f - age * 1.55f);
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = pixels + (size_t)(vp->y + y) * stride + vp->x;
        const float dy = (y + .5f - cy) * inverse;
        const float span2 = 1.39f + .24f * age - dy * dy;
        if (span2 < 0.0f)
            continue;
        const float span = radius * sqrtf(span2);
        const int x0 = (int)fmaxf(0.0f, floorf(cx - span));
        const int x1 = (int)fminf((float)vp->w, ceilf(cx + span));
        float dx = (x0 + .5f - cx) * inverse;
        for (int x = x0; x < x1; ++x, dx += inverse) {
            const float r2 = dx * dx + dy * dy;
            if (r2 < (1.0f / 2.8f) && flash_strength > 0.0f) {
                const float core = 1.0f - 2.8f * r2;
                const float flash = flash_strength * core * core * (3.0f - 2.0f * core);
                row[x] = add_rgb(row[x], (unsigned)(flash * 65.0f),
                                 (unsigned)(flash * 128.0f), (unsigned)(flash * 95.0f));
            }
            /* The rim's maximum ripple and width leave a gap outside the flash. */
            if (r2 < .60f)
                continue;
            const float waves = (dx * dx - dy * dy) * (dx + dy) * (dx - .31f * dy);
            const float phase = 5.0f + 2.6f * dx + 3.3f * dy;
            const float ripple = 1.0f - 4.0f * fabsf(phase - (float)(int)phase - .5f);
            const float jagged = .12f * ripple * (.52f + .48f * waves);
            const float rim = fmaxf(0.0f, 1.0f - 4.4f * fabsf(r2 - 1.0f - jagged)) * brightness;
            const float shock = fmaxf(0.0f, 1.0f - 18.0f * fabsf(r2 - 1.10f - .32f * jagged)) * brightness;
            if (rim == 0.0f && shock == 0.0f)
                continue;
            const float nebula = rim * rim;
            const float warm = fminf(1.0f, fmaxf(0.0f, .52f + .44f * dx - .33f * dy + .9f * jagged));
            row[x] = add_rgb(row[x],
                (unsigned)(nebula * (9.0f + 19.0f * warm) + shock * 9.0f),
                (unsigned)(nebula * (13.0f + 21.0f * warm) + shock * 38.0f),
                (unsigned)(nebula * (25.0f - 18.0f * warm) + shock * 21.0f));
        }
    }
}

static void draw_ember(const sb_ember_cloud_t *cloud, const sb_view_t *v, uint16_t *pixels,
                       unsigned stride, const sb_viewport_t *vp)
{
    float cx, cy, z;
    sb_view_project(v, cloud->pos, vp->w, vp->h, &cx, &cy, &z);
    if (z <= .04f)
        return;
    const float t = cloud->age / SB_EMBER_SECONDS;
    const float radius = fminf(200.0f, .5f * vp->h * cloud->radius * (.67f + 1.8f * t) / (z * v->tan_half));
    if (radius < 1.0f)
        return;
    const float inv = 1.0f / radius;
    const float fade = (1.0f - t) * (1.0f - t) * cloud->heat;
    const float flash = fmaxf(0.0f, 1.0f - cloud->age / .15f);
    const int y0 = (int)fmaxf(0.0f, floorf(cy - radius));
    const int y1 = (int)fminf((float)vp->h, ceilf(cy + radius));
    for (int y = y0; y < y1; y += 2) {
        const float dy = (y + 1.0f - cy) * inv;
        const float span = radius * sqrtf(fmaxf(0.0f, 1.0f - dy * dy));
        const int x0 = (int)fmaxf(0.0f, floorf(cx - span));
        const int x1 = (int)fminf((float)vp->w, ceilf(cx + span));
        uint16_t *row = pixels + (size_t)(vp->y + y) * stride + vp->x;
        for (int x = x0; x < x1; x += 2) {
            const float dx = (x + 1.0f - cx) * inv;
            const float r2 = dx * dx + dy * dy;
            const float lobe = (dx * dx - dy * dy) * (dx + 1.3f * dy);
            const float phase = 7.0f + dx * (2.8f + dy) + 3.7f * dy + 2.2f * t;
            const float ripple = 1.0f - 3.0f * fabsf(phase - (float)(int)phase - .5f);
            const float density = fmaxf(0.0f, 1.0f - r2 * (1.11f + .48f * lobe + .31f * ripple));
            const float glow = density * density * fade;
            const float lamp = fmaxf(0.0f, 1.0f - (2.55f + 4.0f * t) * r2);
            const float white = lamp * lamp * flash;
            const unsigned r = (unsigned)(glow * 23.0f + white * 58.0f);
            const unsigned g = (unsigned)(glow * (9.0f + 12.0f * ripple) + white * 114.0f);
            const unsigned b = (unsigned)(glow * 2.6f + white * 83.0f);
            if (!(r | g | b))
                continue;
            row[x] = add_rgb(row[x], r, g, b);
            if (x + 1 < x1)
                row[x + 1] = add_rgb(row[x + 1], r, g, b);
            if (y + 1 < y1) {
                row[x + stride] = add_rgb(row[x + stride], r, g, b);
                if (x + 1 < x1)
                    row[x + stride + 1u] = add_rgb(row[x + stride + 1u], r, g, b);
            }
        }
    }
}


static void draw_steam(const sb_spark_t *sp, const sb_view_t *v, uint16_t *pixels,
                       unsigned stride, const sb_viewport_t *vp, float x, float y, float z)
{
    const float life = sp->life / sp->life0;
    const float size = sp->size * (1.0f + 3.8f * (1.0f - life));
    const float r = fminf(26.0f, .5f * (float)vp->h * size / (z * v->tan_half));
    if (r < 1.0f)
        return;
    const float opacity = sp->heat * life * (.4f + .60f * life);
    const uint16_t white = sb_pack565(27u + (unsigned)(3.0f * life),
        52u + (unsigned)(9.0f * life), 28u + (unsigned)(3.0f * life));
    const int x0 = (int)fmaxf(0.0f, floorf(x - r));
    const int x1 = (int)fminf((float)vp->w, ceilf(x + r));
    const int y0 = (int)fmaxf(0.0f, floorf(y - r));
    const int y1 = (int)fminf((float)vp->h, ceilf(y + r));
    const float inv = 1.0f / r;
    for (int py = y0; py < y1; ++py) {
        uint16_t *row = pixels + (size_t)(vp->y + py) * stride + vp->x;
        const float dy = ((float)py + .5f - y) * inv;
        const float base = 1.0f - dy * dy;
        float dx = ((float)x0 + .5f - x) * inv;
        for (int px = x0; px < x1; ++px, dx += inv) {
            const float plume = base - dx * dx;
            if (plume > 0.0f)
                row[px] = sb_blend565(row[px], white, (unsigned)(32.0f * opacity * plume * plume));
        }
    }
}

static void draw_tidal_gas(const sb_spark_t *sp, const sb_view_t *v, uint16_t *pixels,
                          unsigned stride, const sb_viewport_t *vp, float x, float y, float z)
{
    const float life = sp->life / sp->life0;
    const float heat = sp->heat * fminf(1.0f, 4.0f * life) * (.42f + .58f * life);
    const float radius = fminf(14.0f, .5f * vp->h * sp->size * (1.90f - .90f * life) /
                                     (z * v->tan_half));
    if (radius >= 1.0f) {
        const int x0 = (int)fmaxf(0.0f, floorf(x - radius));
        const int x1 = (int)fminf((float)vp->w, ceilf(x + radius));
        const int y0 = (int)fmaxf(0.0f, floorf(y - radius));
        const int y1 = (int)fminf((float)vp->h, ceilf(y + radius));
        const float inverse = 1.0f / radius;
        const uint16_t peak = sb_pack565((unsigned)(23.0f * heat), (unsigned)(31.0f * heat),
                                          (unsigned)(12.0f * heat));
        for (int py = y0; py < y1; ++py) {
            uint16_t *row = pixels + (size_t)(vp->y + py) * stride + vp->x;
            const float dy = (py + .5f - y) * inverse;
            const float span = 1.0f - dy * dy;
            float dx = (x0 + .5f - x) * inverse;
            for (int px = x0; px < x1; ++px, dx += inverse) {
                const float density = span - dx * dx;
                if (density <= 0.0f)
                    continue;
                const unsigned glow = (unsigned)(32.0f * density * density);
                row[px] = sb_add565(row[px], sb_blend565(0, peak, glow));
            }
        }
    }
    const float trail = .021f + life * .028f;
    const sb_vec3_t back = {sp->pos.x - trail * sp->vel.x, sp->pos.y - trail * sp->vel.y,
                            sp->pos.z - trail * sp->vel.z};
    float tx, ty, tz;
    sb_view_project(v, back, vp->w, vp->h, &tx, &ty, &tz);
    if (tz > .015f && heat > .07f)
        light_segment(pixels, stride, vp, x, y, tx - x, ty - y, .60f * heat, 1);
}

void sb_sparks_render(const sb_sparks_t *s, const sb_view_t *v, uint16_t *pixels,
                      unsigned stride, const sb_viewport_t *vp)
{
    if (!s || !v || !pixels || !vp || vp->w == 0u || vp->h == 0u)
        return;
    if (s->wave_size > 0.0f && !s->wave_on_surface) {
        if (s->nova)
            draw_nova(s, v, pixels, stride, vp);
        else
            draw_shock(s, v, pixels, stride, vp);
    }
    for (unsigned i = 0; i < s->ember_count; ++i)
        draw_ember(&s->embers[i], v, pixels, stride, vp);
    if (!s->live)
        return;
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i) {
        const sb_spark_t *sp = &s->spark[i];
        if (!(sp->life > 0.0f))
            continue;
        float x, y, z, tail_x, tail_y, tail_z;
        sb_view_project(v, sp->pos, vp->w, vp->h, &x, &y, &z);
        if (!(z > 0.015f) || x < -40.0f || y < -40.0f || x > vp->w + 40.0f || y > vp->h + 40.0f)
            continue;
        if (sp->steam) {
            draw_steam(sp, v, pixels, stride, vp, x, y, z);
            continue;
        }
        if (sp->tidal_gas) {
            draw_tidal_gas(sp, v, pixels, stride, vp, x, y, z);
            continue;
        }
        const float t = sp->life / sp->life0;
        const float span = .035f + .115f * t;
        const sb_vec3_t behind = {sp->pos.x - span * sp->vel.x,
            sp->pos.y - span * sp->vel.y, sp->pos.z - span * sp->vel.z};
        sb_view_project(v, behind, vp->w, vp->h, &tail_x, &tail_y, &tail_z);
        if (tail_z <= 0.015f) {
            tail_x = x;
            tail_y = y;
        }
        const float heat = t * (0.42f + .58f * t) * sp->heat;
        if (heat > .045f)
            light_segment(pixels, stride, vp, x, y, tail_x - x, tail_y - y, heat, 1);
    }
}
