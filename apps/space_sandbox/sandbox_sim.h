#ifndef SANDBOX_SIM_H
#define SANDBOX_SIM_H

/*
 * Space sandbox physics core.
 *
 * Portable C with no SDK dependency, so the same source builds for the board
 * and for the PC host regression. Everything here works in normalized units:
 *
 *   G = 1,  length = Earth radius,  mass = Earth mass,  time = derived
 *
 * The UI converts to real units for display. Keeping every quantity near 1
 * is what lets float32 survive: a 1 km body at 1 AU expressed in SI has a
 * position resolution of 6.7 km in float32, which is larger than the body.
 */

#include <stdint.h>

#include "sandbox_surface.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Gravity participates for at most this many bodies. Visual debris is drawn
 * without being simulated and does not count against this limit. */
enum { SANDBOX_MAX_BODIES = 64 };

#define SB_G 1.0f
#define SB_PLAY_DT 0.004f
#define SB_PLAY_STEPS_CAP 24u

/* Presentation flags carried in sb_body_t.kind.
 *
 * Physics never reads this byte, so the UI and renderer can use it as a channel
 * without any risk of perturbing the simulation. Keeping the encoding here
 * rather than in the renderer means both sides name the same thing. */
enum {
    SB_BODY_PLAIN = 0,
    SB_BODY_SELECTED = 1, /* takes the high-detail texture LOD */
};

typedef struct {
    float x, y, z;
} sb_vec3_t;

/* A pinhole camera.
 *
 * It lives here rather than in a renderer header because both render paths need
 * it and neither should have to include the other. It carries no state that
 * physics touches. */
typedef struct {
    sb_vec3_t eye;
    sb_vec3_t target;
    float fov;    /* vertical field of view, radians */
    float aspect; /* width / height */
} sb_camera_t;

typedef enum {
    SB_TYPE_AUTO = 0, SB_TYPE_STAR, SB_TYPE_EARTH, SB_TYPE_MARS,
    SB_TYPE_GAS_GIANT, SB_TYPE_RINGED, SB_TYPE_ROCK, SB_TYPE_BLACKHOLE,
    SB_TYPE_MOON, SB_TYPE_COUNT
} sb_body_type_t;

static inline int sb_type_is_gas_giant(unsigned type)
{
    return type == SB_TYPE_GAS_GIANT || type == SB_TYPE_RINGED;
}

typedef enum {
    SB_PRESET_SOLAR, SB_PRESET_IMPACT, SB_PRESET_SATURN, SB_PRESET_BHOLE,
    SB_PRESET_BINARY, SB_PRESET_EMPTY, SB_PRESET_COUNT
} sb_preset_t;

/* The light rig, in view space, shared by both render paths.
 *
 * One definition, because these were duplicated once and drifted apart: the
 * impostor path had the light behind the sphere (positive z) while the tracer
 * had it in front. Two paths that disagree about where the light is cannot be
 * cross-checked against each other, and the only visible symptom on the board
 * was that every sphere looked flat and dim.
 *
 * z is negative on purpose: the camera looks down -z, so the surface facing the
 * eye has nz < 0, and a positive z would light the hidden side.
 */
#define SB_LIGHT_X  (-0.42f)
#define SB_LIGHT_Y  0.40f
#define SB_LIGHT_Z  (-0.82f)

/* Ambient floor: the unlit limb still has to stand out against the sky, or the
 * sphere reads as a crescent cut out of the background. */
#define SB_LIGHT_AMBIENT 0.22f


typedef enum {
    SB_IMPACT_NONE, SB_IMPACT_ACCRETE, SB_IMPACT_STRIP, SB_IMPACT_DISRUPT, SB_IMPACT_TIDE,
    SB_IMPACT_SUPERNOVA, SB_IMPACT_GRAZE
} sb_impact_kind_t;

enum {
    SB_FRAGMENT_GENERIC = 1, SB_FRAGMENT_IMPACT_CHUNK, SB_FRAGMENT_IMPACT_CHIP,
    SB_FRAGMENT_HOT_GAS, SB_FRAGMENT_SHATTER
};

typedef struct {
    sb_vec3_t local_dir, mantle_offset;
    float age, duration, energy, mantle_radius, next_peel;
    uint32_t primary_id;
    uint8_t progressive;
} sb_shatter_t;

typedef enum {
    SB_SPECTRUM_DEFAULT, SB_SPECTRUM_BLUE, SB_SPECTRUM_GOLD, SB_SPECTRUM_ORANGE,
    SB_SPECTRUM_COUNT
} sb_spectrum_t;

typedef struct {
    uint32_t target;
    float age, original_mass, original_radius, delivered, coupled, yielded, ejecta_age;
} sb_contact_t;

typedef struct {
    float original_mass;
    float flow; /* Fraction of the maximum outflow during the last fixed step. */
    float ring_loss;
} sb_gas_tide_t;

typedef struct {
    sb_vec3_t pos, vel, previous_pos;
    sb_vec3_t spin_momentum;
    float mass;
    float radius;
    uint32_t id;
    float heat, spin_turns, temp_k;
    float thermal_tau; /* Effective surface heat capacity in simulation seconds. */
    float tide_time;
    uint32_t tide_primary;
    sb_gas_tide_t gas_tide;
    float tidal_mass_remainder; /* Rounding residue when accreting a light atmosphere. */
    uint8_t fragment, remnant, spin_dynamic, incandescing;
    sb_vec3_t impact_normal;
    uint8_t type; /* SB_TYPE_* */
    uint8_t kind; /* SB_BODY_* selection flag */
    uint8_t spectrum; /* SB_SPECTRUM_* for a luminous star */
    uint8_t display_radius_pct; /* Optional presentation scale for a small body. */
    sb_contact_t contact;
    sb_shatter_t shatter;
    uint32_t shatter_family;
} sb_body_t;

static inline int sb_body_is_chthonian(const sb_body_t *body)
{
    return body->type == SB_TYPE_ROCK && body->gas_tide.original_mass > 0.0f;
}

static inline float sb_gas_tide_stretch(const sb_body_t *body)
{
    return .70f * body->gas_tide.flow;
}

static inline int sb_body_is_shard(const sb_body_t *body)
{
    return body->fragment ? body->fragment != SB_FRAGMENT_HOT_GAS
                          : body->type == SB_TYPE_ROCK && body->radius <= .42f &&
                            !sb_body_is_chthonian(body);
}

static inline uint32_t sb_shard_seed(uint32_t id)
{
    const uint32_t mixed = id * 0x9e3779b9u;
    return mixed ^ (mixed >> 16);
}

/* Collision ejecta are dense on screen. Keep the contact and volume radii in
 * the integrator, and use a smaller silhouette for the rendered shards. */
static inline float sb_body_render_radius(const sb_body_t *body)
{
    float scale = body->display_radius_pct ? .01f * body->display_radius_pct : 1.0f;
    if (body->fragment == SB_FRAGMENT_IMPACT_CHUNK)
        scale = .62f;
    else if (body->fragment == SB_FRAGMENT_IMPACT_CHIP)
        scale = .28f;
    else if (body->fragment == SB_FRAGMENT_HOT_GAS)
        scale = .42f;
    else if (body->fragment == SB_FRAGMENT_SHATTER)
        scale = .80f;
    const float radius = body->shatter.mantle_radius > 0.0f ? body->shatter.mantle_radius : body->radius;
    return scale * radius;
}

typedef struct {
    sb_vec3_t origin, normal, ejecta, velocity, impactor_pos, impactor_velocity;
    float energy, binding, heat, radius, survivor_mass, impactor_mass;
    uint32_t survivor_id, primary_id, impactor_id;
    sb_impact_kind_t kind;
    unsigned fragments;
    unsigned atmospheric; /* Contact with the clouds of a surviving gas giant. */
    unsigned shatter_pending, continuous, contact_started, vapor;
    float depth, contact_age, impactor_radius;
} sb_impact_event_t;

enum { SB_MAX_SHATTER_BURSTS = 4, SB_MAX_CONTACT_EVENTS = 8 };

typedef struct {
    sb_body_t bodies[SANDBOX_MAX_BODIES];
    unsigned count;
    unsigned ejecta_limit; /* Zero uses the full physics pool. */
    uint32_t next_id;
    float thermal_elapsed, drift_dt;
    sb_surface_pool_t surfaces;
    sb_impact_event_t impact; /* strongest event from the last contact pass */
    sb_impact_event_t contact_events[SB_MAX_CONTACT_EVENTS];
    unsigned contact_event_count;
    sb_impact_event_t shatter_bursts[SB_MAX_SHATTER_BURSTS];
    unsigned shatter_count; /* Visual events emitted by the last fixed step. */
    unsigned gas_tide_active;
} sb_world_t;

sb_body_type_t sb_body_type(const sb_body_t *body);
const char *sb_body_name(const sb_body_t *body);

typedef enum {
    SB_AMMO_ROCK, SB_AMMO_MOON, SB_AMMO_EARTH, SB_AMMO_SATURN, SB_AMMO_STAR, SB_AMMO_BHOLE,
    SB_AMMO_COUNT
} sb_ammo_t;

#define SB_LAUNCH_MASS .003f
typedef struct {
    const char *name;
    sb_body_type_t type;
    float mass, radius;
} sb_ammo_profile_t;

const sb_ammo_profile_t *sb_ammo_profile(sb_ammo_t ammo);
int sb_world_launch(sb_world_t *w, sb_ammo_t ammo, sb_vec3_t p, sb_vec3_t v);
int sb_world_delete(sb_world_t *w, uint32_t body);
int sb_orbit_primary(const sb_world_t *w, uint32_t body);
int sb_set_circular_orbit(sb_world_t *w, uint32_t body);
int sb_explode_body(sb_world_t *w, uint32_t body);
int sb_find_body(const sb_world_t *world, uint32_t id);

/* Reset to an empty world. */
void sb_world_clear(sb_world_t *w);

/* Append a body. Returns its index, or -1 when the world is full or when the
 * mass is not a positive finite number. Radius is derived from mass. */
int sb_world_add(sb_world_t *w, sb_vec3_t pos, sb_vec3_t vel, float mass);
int sb_world_add_typed(sb_world_t *w, sb_vec3_t pos, sb_vec3_t vel, float mass,
                        float radius, sb_body_type_t type);

/* Radius for a body of this mass in normalized units, i.e. cbrt(mass) for a
 * constant-density sphere. */
float sb_radius_from_mass(float mass);

/* Acceleration on every body from every other body, written to accel[].
 *
 * softening keeps a close pair from producing an unbounded acceleration; pass
 * 0 for a pure 1/r^2 law. A lone body receives exactly zero, never a softened
 * self-interaction.
 *
 * The caller must supply accel[] with SANDBOX_MAX_BODIES entries. */
void sb_gravity(const sb_world_t *w, sb_vec3_t *accel, float softening);

/* The same gravity computed from body `origin`'s local frame.
 *
 * Identical results to sb_gravity when the world sits near the origin, but it
 * subtracts positions exactly once before doing any arithmetic. Use this when
 * two bodies are close and far from the origin: in the global frame the
 * subtraction of two nearly equal large positions throws away most of the
 * mantissa, and the computed separation can be off by more than the bodies'
 * own radii. The frame origin's own acceleration is negated to keep the pair
 * antisymmetric.
 *
 * Callers pick this path when the nearest pair is within a few dozen merge
 * radii; the main loop in Task 14 does the test. */
void sb_gravity_local(const sb_world_t *w, unsigned origin,
                      sb_vec3_t out_accel[SANDBOX_MAX_BODIES]);

/* Advance the world by one fixed step with velocity Verlet.
 *
 * Verlet is symplectic: its energy error oscillates instead of growing, which
 * is what keeps a circular orbit circular over thousands of steps. An Euler
 * step of the same size spirals outward monotonically. The step is split into
 * two half-kicks around the drift, so the drift sees the average of the old
 * and new accelerations. */
void sb_step(sb_world_t *w, float dt, float softening);
void sb_step_motion(sb_world_t *w, float dt, float softening);

/* Total energy of the world: sum of kinetic terms plus every pairwise
 * gravitational potential term. Negative for a bound system. Used by the host
 * regression to prove the integrator does not leak energy. */
float sb_energy(const sb_world_t *w);

/* Advance penetrating contacts for the last drift and return the number of
 * bodies absorbed. Compact-object and untyped aggregate merges are resolved
 * by connected component. Published events describe contact ejecta and steam. */
unsigned sb_resolve_collisions(sb_world_t *w);

/* Strip gas within a stellar or black hole Roche limit and start staged solid breakup. */
unsigned sb_resolve_tides(sb_world_t *w, float dt);
float sb_roche_limit(const sb_body_t *body, const sb_body_t *primary);

/* Surface rotation shared by the physics and renderer. */
float sb_body_spin(const sb_body_t *body);
sb_vec3_t sb_body_spin_momentum(const sb_body_t *body);

#define SB_SPACE_TEMP_K 60.0f
#define SB_REFERENCE_TEMP_K 288.0f

typedef struct {
    float freeze, dry, lava;
    int habitable;
} sb_climate_t;

float sb_star_luminosity(const sb_body_t *star);
float sb_equilibrium_k(const sb_world_t *world, unsigned body);
void sb_thermal_step(sb_world_t *world, float dt);
sb_climate_t sb_climate(float temp_k);
int sb_habitable_zone(const sb_body_t *star, float *inner, float *outer);
sb_vec3_t sb_rotate_y(sb_vec3_t v, float turns);

/* Drop bodies that can no longer participate: mass <= 0, or any non-finite
 * field. Merges and external edits can both produce these. */
void sb_prune_invalid(sb_world_t *w);

/* Deterministic xorshift32. The disk builder is the only user, but keeping the
 * generator here means a saved seed reproduces the same disk exactly. */
typedef struct {
    uint32_t state;
} sb_rng_t;

uint32_t sb_rng_next(sb_rng_t *r);
float sb_rng_float(sb_rng_t *r); /* [0, 1) */

/* Fill an empty world with a central core plus a disk of fragments on
 * near-circular Keplerian orbits, the shape a giant impact actually leaves
 * behind.
 *
 * core_fraction is the share of total mass in the core. size_scale scales each
 * fragment's collision radius without touching its mass, which is how the
 * filling factor is swept: a small size_scale gives a sparse disk whose bodies
 * rarely touch. The mass of every body always sums to 1. */
void sb_build_debris_disk(sb_world_t *w, sb_rng_t *rng, unsigned fragments,
                          float core_fraction, float size_scale);

/* --- impact scenario ---------------------------------------------------- */

/*
 * The opening event: an impactor hits a target and the debris evolves.
 *
 * This is the scenario the whole game is built around (design doc §6.4). Its
 * three acts come out of the physics rather than a script:
 *
 *   impact    debris leaves on eccentric orbits, spread over a wide annulus
 *   collapse  Keplerian shear makes neighbours lap each other; inelastic
 *             merges consume the disk within a couple of orbits
 *   evolution what is left orbits quietly and occasionally collides again
 *
 * Nothing here damps anything. The dispersal comes from the impact energy and
 * the collapse comes from gravity plus inelastic merging.
 */
typedef struct {
    float target_mass;     /* fraction of the unit total, 0..1 */
    float impactor_mass;   /* fraction of the unit total */
    float impact_offset;   /* impactor offset from the target centre, radii */
    float impact_speed;    /* impactor speed relative to circular at that r */
    unsigned fragments;    /* debris pieces carved out of the impactor */
    float size_scale;      /* collision radius vs mass radius */
    float spread;          /* radial spread of the debris annulus, in radii */
    float velocity_spread; /* fraction of circular speed added as scatter */
} sb_impact_params_t;

/* Fill params with the tuned default: a Mars-sized impactor at a grazing
 * angle, which produces a disk rather than a single merged lump. */
void sb_impact_defaults(sb_impact_params_t *params);

/*
 * Build the post-impact world. Mass always sums to exactly 1 (the same unit
 * total the debris-disk builder uses), so the two scenarios are comparable and
 * the impactor's mass is carved out of the target budget rather than added.
 *
 * The target stays at the origin as the heaviest body. Everything else starts
 * on a prograde orbit inside the debris annulus.
 */
void sb_build_impact(sb_world_t *w, sb_rng_t *rng, const sb_impact_params_t *params);

/* Clamp params into the ranges the builder can honour. Exposed so callers can
 * see what their input became instead of guessing. */
void sb_impact_sanitize(sb_impact_params_t *params);

/* --- opening collision --------------------------------------------------
 *
 * The scene the game boots into: a planet at the origin and a Mars-sized body
 * already in flight toward it.
 *
 * The earlier builder started *after* the collision -- it carved the impactor
 * into a ring of debris and let the ring collapse. That is the state the physics
 * reaches a second after the event, and it is the least interesting second of the
 * whole simulation: nothing is approaching, nothing is about to happen, and the
 * player's first impression is a static scatter of dots. The opening is now the
 * approach, the collision, and the dispersal, in that order, out of the same
 * integrator.
 *
 * The two bodies close under their own gravity, so the time to impact comes from
 * the physics rather than from a script: with the default separation and a
 * grazing trajectory it is about two seconds at 1x.
 */
typedef struct {
    float target_mass;   /* fraction of the unit total */
    float impactor_mass; /* fraction of the unit total */

    /* Geometry at t=0. `gap` is the impactor's centre distance from the target
     * in target radii, and `impact_parameter` is how far off the line of centres
     * the trajectory passes -- 0 is head-on, 1 grazes the surface. Small values
     * give a crater, mid values a disk, large values a grazing hit-and-run. */
    float gap;
    float impact_parameter;

    /* Inward approach relative to the low-energy scene's .95 setting. */
    float closing_speed;

    /* Spinner: the target's own spin, to give the planet something to do while
     * the impactor falls in. Stored as a velocity on the equator. */
    float spin;
} sb_impact_scene_t;

void sb_impact_scene_defaults(sb_impact_scene_t *scene);

/* Build the pre-collision scene. Mass sums to 1, the target sits at the origin,
 * and the impactor is inbound. */
void sb_build_impact_scene(sb_world_t *w, sb_rng_t *rng,
                           const sb_impact_scene_t *scene);

/* When the two heaviest bodies will first touch, in simulated seconds, or a
 * negative value if they are not closing. Used to time the spark burst and to
 * report the impact moment without hard-coding a delay. */
float sb_impact_time_estimate(const sb_world_t *w);

/* Two-body system: a heavy primary with a lighter companion on a round orbit.
 * The other preset, and the cleanest way to see the trails do their job. */
void sb_build_binary(sb_world_t *w, float primary_mass, float companion_mass,
                     float separation, float eccentricity);

/* Playable, scale-compressed preset systems, in the same gravity units. */
void sb_build_preset(sb_world_t *w, sb_rng_t *rng, sb_preset_t preset);
const char *sb_preset_name(sb_preset_t preset);

/* One row of the collapse trace: how many gravitationally bound bodies were
 * left after N completed orbits. */
typedef struct {
    unsigned orbit;
    unsigned count;
} sb_accretion_sample_t;

/* Advance a copy of the world orbit by orbit, recording the body count at the
 * start of each orbit. Stops early when out[] is full. */
void sb_measure_accretion(const sb_world_t *initial, unsigned orbits,
                          sb_accretion_sample_t *out, unsigned out_cap);

/* Fixed-step wall clock.
 *
 * The physics step never changes size. Time acceleration multiplies how many
 * steps run per frame, never the size of a step: a bigger dt trades accuracy
 * for speed and lets orbits drift, which the design treats as a failure.
 *
 * steps_cap bounds one advance. Without it a stalled frame (or a huge time
 * scale) would queue hundreds of steps, the frame would take longer, the next
 * frame would queue even more, and the loop would never catch up. Excess time
 * is discarded rather than carried. */
typedef struct {
    float accumulator; /* seconds of simulated time not yet stepped */
    float dt;          /* fixed step size, seconds */
    unsigned steps_cap;
    double elapsed;    /* total simulated time, seconds */
} sb_clock_t;

void sb_clock_init(sb_clock_t *c, float dt, unsigned steps_cap);

/* Feed one frame of wall time and the current time scale; returns how many
 * fixed steps to run this frame. */
unsigned sb_clock_advance(sb_clock_t *c, uint64_t wall_us, unsigned time_scale);

/* Total simulated time in microseconds, for the UI readout. */
void sb_clock_step_once(sb_clock_t *c);
uint64_t sb_elapsed_us(const sb_clock_t *c);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_SIM_H */
