#include "mountain_sim.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static inline float dist2_3d(float ax, float ay, float az, float bx, float by, float bz)
{
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

static uint32_t rng_next(uint32_t *state)
{
    uint32_t x = *state;
    if (x == 0U) x = 0x6d2b79f5U;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static float rng_f(uint32_t *state)
{
    return (float)(rng_next(state) & 0x00ffffffU) * (1.0f / 16777216.0f);
}

static float rng_range(uint32_t *state, float lo, float hi)
{
    return lo + (hi - lo) * rng_f(state);
}

static float hash2d(int ix, int iz, uint32_t seed)
{
    uint32_t h = (uint32_t)ix * 374761393U + (uint32_t)iz * 668265263U + seed * 1442695041U;
    h = (h ^ (h >> 13)) * 1274126177U;
    h ^= h >> 16;
    return (float)(h & 0xffffU) * (1.0f / 65535.0f);
}

static float value_noise(float x, float z, uint32_t seed)
{
    int ix = (int)floorf(x);
    int iz = (int)floorf(z);
    float fx = x - (float)ix;
    float fz = z - (float)iz;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fz = fz * fz * (3.0f - 2.0f * fz);
    float a = hash2d(ix, iz, seed);
    float b = hash2d(ix + 1, iz, seed);
    float c = hash2d(ix, iz + 1, seed);
    float d = hash2d(ix + 1, iz + 1, seed);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fz);
}

static float ridged_fbm(float x, float z, uint32_t seed)
{
    float sum = 0.0f;
    float amp = 0.56f;
    float freq = 1.0f;
    for (int i = 0; i < 4; ++i) {
        float n = value_noise(x * freq, z * freq, seed + (uint32_t)i * 97U);
        float ridge = 1.0f - fabsf(n * 2.0f - 1.0f);
        sum += ridge * ridge * amp;
        freq *= 2.05f;
        amp *= 0.47f;
    }
    return sum;
}

static mtn_vec3_t v3_sub(mtn_vec3_t a, mtn_vec3_t b)
{
    return (mtn_vec3_t){a.x - b.x, a.y - b.y, a.z - b.z};
}

static mtn_vec3_t v3_cross(mtn_vec3_t a, mtn_vec3_t b)
{
    return (mtn_vec3_t){
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

static float v3_dot(mtn_vec3_t a, mtn_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static mtn_vec3_t v3_norm(mtn_vec3_t v)
{
    float len = sqrtf(v3_dot(v, v));
    if (len < 1e-6f) return (mtn_vec3_t){0.0f, 1.0f, 0.0f};
    float inv = 1.0f / len;
    return (mtn_vec3_t){v.x * inv, v.y * inv, v.z * inv};
}

/* Curated authentic existential Mountain thoughts */
static const char *const k_general_thoughts[] = {
    "THE WIND FEELS OLD TODAY",
    "I AM FLOATING IN NOTHING",
    "TIME MOVES LIKE MOSS",
    "EVERYTHING FALLS HERE EVENTUALLY",
    "STARS NEVER SLEEP",
    "I WONDER WHAT LIES BELOW",
    "SILENCE HAS A HEAVY WEIGHT",
    "MY STONES REMEMBER THE SUN",
    "IS ANYONE WATCHING ME",
    "THE VOID IS SO QUIET",
    "ROOTS HOLD NOTHING YET I STAY",
    "A SINGLE CLOUD PASSED BY",
    "I AM BECOMING OLDER",
    "THE SKY NEVER ENDS",
    "EVEN ROCKS CAN DREAM",
    "WHAT IS A SHADOW MADE OF",
    "DRIFTING FOREVER IN PEACE",
    "I HEAR DISTANT HUMMING",
    "LIGHT TOUCHES MY PEAK FIRST",
    "THE UNIVERSE FEELS SMALL TONIGHT",
    "I AM A MOUNTAIN",
    "MY TREES WHISPER IN THE DARK",
    "NOTHING IS LOST IN SPACE",
    "GRAVITY IS A GENTLE PROMISE"
};

static const char *const k_weather_thoughts[] = {
    "CLEAR SKIES WARM MY SLOPES",
    "SOFT CLOUDS REST ON MY SHOULDERS",
    "THE RAIN WASHES AWAY THE DUST",
    "SNOW IS JUST QUIET RAIN",
    "THUNDER SHAKES MY BONES",
    "MIST WRAPS ME LIKE A SECRET"
};

static const char *const k_artefact_thoughts[MTN_ART_COUNT] = {
    "WHO SENT THIS LITTLE CAR",
    "A PIANO RESTS ON MY SHOULDER",
    "FIRE FEELS STRANGE ON STONE",
    "THE LITTLE HOUSE IS WARM",
    "A GIANT CUP FROM THE STARS",
    "A ROCKET CAME HOME TO REST",
    "A TINY LIGHT FOR THE VOID",
    "SOMEONE LEFT A CHAIR FOR ME",
    "A WINGED VISITOR HAS LANDED",
    "STATIC GLOWS IN THE NIGHT",
    "THE WIND TURNS ITS BLADES",
    "A BRIGHT BALLOON DRIFTED DOWN",
    "A QUIET CAMP IN THE CLOUDS",
    "A FROZEN FRIEND APPEARED"
};

static const char *const k_piano_thoughts[] = {
    "A SWEET SOUND ECHOES THROUGH ME",
    "THAT MELODY FEELS FAMILIAR",
    "THE AIR VIBRATES WITH MUSIC",
    "SING TO THE SILENT STARS"
};

static const char *const k_draw_prompts[3] = {
    "DRAW: FEAR",
    "DRAW: HOME",
    "DRAW: FUTURE"
};

const char *mountain_season_name(mountain_season_t s)
{
    static const char *const names[4] = {"SPRING", "SUMMER", "AUTUMN", "WINTER"};
    return names[(unsigned)s & 3U];
}

const char *mountain_weather_name(mountain_weather_t w)
{
    static const char *const names[MTN_WEATHER_COUNT] = {
        "CLEAR", "CLOUDY", "RAIN", "SNOW", "STORM", "FOG"
    };
    return names[(unsigned)w < MTN_WEATHER_COUNT ? (unsigned)w : 0U];
}

const char *mountain_draw_prompt(uint8_t step)
{
    return k_draw_prompts[step < 3U ? step : 2U];
}

static void show_thought(mountain_sim_t *sim, const char *text)
{
    sim->thought_text = text;
    sim->thought_timer = 7.5f;
    sim->thought_cooldown = 12.0f;
}

static void add_face(mountain_sim_t *sim, uint16_t a, uint16_t b, uint16_t c,
                     uint8_t is_under, uint32_t *rng)
{
    if (sim->face_count >= MTN_TOTAL_TRIS) return;
    mtn_vec3_t va = sim->verts[a];
    mtn_vec3_t vb = sim->verts[b];
    mtn_vec3_t vc = sim->verts[c];
    mtn_vec3_t n = v3_norm(v3_cross(v3_sub(vb, va), v3_sub(vc, va)));

    /* Closed solid interior reference at (0, 0.12, 0) guarantees outward normal */
    mtn_vec3_t center = {
        (va.x + vb.x + vc.x) * (1.0f / 3.0f),
        (va.y + vb.y + vc.y) * (1.0f / 3.0f),
        (va.z + vb.z + vc.z) * (1.0f / 3.0f)
    };
    mtn_vec3_t outward = {center.x, center.y - 0.12f, center.z};
    if (is_under ? v3_dot(n, outward) < 0.0f : n.y < 0.0f) {
        uint16_t tmp = b;
        b = c;
        c = tmp;
        n.x = -n.x;
        n.y = -n.y;
        n.z = -n.z;
    }

    mtn_face_t *f = &sim->faces[sim->face_count++];
    f->v[0] = a;
    f->v[1] = b;
    f->v[2] = c;
    f->normal = n;
    f->avg_y = center.y;
    f->slope = clampf(1.0f - n.y, 0.0f, 1.0f);
    f->is_under = is_under;
    f->noise = (uint8_t)(rng_next(rng) & 0xffU);
    f->ao = 255U;
}

static void build_mountain_mesh(mountain_sim_t *sim)
{
    uint32_t rng = sim->seed ^ 0xa511e9b3U;
    sim->vert_count = 0;
    sim->face_count = 0;

    float ridge_count = (float)(3 + (rng_next(&rng) % 3));
    float ridge_phase = rng_range(&rng, 0.0f, (float)(2.0 * M_PI));
    float peak_off_x = rng_range(&rng, -0.18f, 0.18f);
    float peak_off_z = rng_range(&rng, -0.18f, 0.18f);
    float sub_angle = rng_range(&rng, 0.0f, (float)(2.0 * M_PI));
    float sub_x = cosf(sub_angle) * 0.94f;
    float sub_z = sinf(sub_angle) * 0.94f;
    float sub_h = rng_range(&rng, 0.68f, 1.08f);
    float peak_h = rng_range(&rng, 2.58f, 2.96f);
    float base_radius = 2.68f;
    unsigned region = (sim->seed ^ (sim->seed >> 16)) % 3U;
    float spine_x = cosf(sub_angle), spine_z = sinf(sub_angle);
    float relief = region == 0U ? 0.84f : (region == 1U ? 1.10f : 0.97f);
    peak_h *= relief;

    sim->verts[0] = (mtn_vec3_t){peak_off_x, peak_h, peak_off_z};
    sim->peak_height = peak_h;

    for (uint32_t r = 1; r <= MTN_TOP_RINGS; ++r) {
        float rf = (float)r / (float)MTN_TOP_RINGS;
        for (uint32_t s = 0; s < MTN_SEGMENTS; ++s) {
            float ang = (float)s * (float)(2.0 * M_PI) / (float)MTN_SEGMENTS;
            float rim_jagged = 0.84f + 0.18f * sinf(ang * ridge_count + ridge_phase)
                             + 0.12f * cosf(ang * (ridge_count + 2.0f) - ridge_phase * 0.7f)
                             + 0.11f * (value_noise(cosf(ang) * 2.2f, sinf(ang) * 2.2f, sim->seed + 19U) - 0.5f);
            float rad = base_radius * powf(rf, 1.04f) * rim_jagged;
            float cx = peak_off_x * (1.0f - rf) + cosf(ang) * rad;
            float cz = peak_off_z * (1.0f - rf) + sinf(ang) * rad;

            float profile = powf(1.0f - rf, 1.48f) * peak_h;
            float terrace = 0.15f * expf(-((rf - 0.62f) * (rf - 0.62f)) * 28.0f);
            float ridge = 0.5f + 0.5f * cosf(ang * ridge_count + ridge_phase);
            float ridge_boost = powf(ridge, 2.5f) * 0.48f * sinf(rf * (float)M_PI);

            float dx = cx - sub_x;
            float dz = cz - sub_z;
            float sub_peak = sub_h * expf(-(dx * dx + dz * dz) * 2.3f) * (1.0f - rf * 0.62f);

            float fbm = ridged_fbm(cx * 0.88f + 3.1f, cz * 0.88f - 1.7f, sim->seed);
            float detail = (fbm - 0.36f) * 0.78f * sinf(rf * (float)M_PI);

            float jitter = rng_range(&rng, -0.040f, 0.040f) * (1.0f - 0.5f * rf);
            float cy = profile + terrace + ridge_boost + sub_peak + detail + jitter;

            float axial = cx * spine_x + cz * spine_z;
            float across = cz * spine_x - cx * spine_z;
            float envelope = sinf(rf * (float)M_PI);
            if (region == 0U) {
                /* A long crest with a sheltered shelf on the lee slope. */
                cy +=
                    envelope * (0.62f * expf(-across * across * 3.0f) + 0.16f * cosf(axial * 3.5f));
            } else if (region == 1U) {
                /* Two opposing cirques beneath a split summit. */
                cy += envelope * 0.92f * expf(-across * across * 2.5f) *
                      (1.0f - expf(-axial * axial * 4.0f));
            } else {
                /* Eroded volcanic shoulders on a broad, terraced island. */
                cy += envelope * (0.27f * sinf(2.0f * ang + ridge_phase) +
                                  0.29f * expf(-24.0f * (rf - 0.56f) * (rf - 0.56f)));
            }
            if (r == MTN_TOP_RINGS) {
                cy = rng_range(&rng, -0.14f, 0.05f) + (fbm - 0.45f) * 0.18f;
            } else if (cy < -0.10f) {
                cy = -0.10f;
            }

            uint32_t idx = 1U + (r - 1U) * MTN_SEGMENTS + s;
            sim->verts[idx] = (mtn_vec3_t){cx, cy, cz};
            if (cy > sim->peak_height) sim->peak_height = cy;
        }
    }

    /* Jagged floating underside rock root */
    uint32_t bot_base = MTN_TOP_VERTS;
    float root_depth = rng_range(&rng, 2.08f, 2.48f);
    float root_off_x = rng_range(&rng, -0.22f, 0.22f);
    float root_off_z = rng_range(&rng, -0.22f, 0.22f);

    for (uint32_t r = 0; r < MTN_BOT_RINGS; ++r) {
        float t = (float)(r + 1U) / (float)(MTN_BOT_RINGS + 1U);
        float shrink = powf(1.0f - t, 0.82f);
        for (uint32_t s = 0; s < MTN_SEGMENTS; ++s) {
            uint32_t rim_idx = 1U + (MTN_TOP_RINGS - 1U) * MTN_SEGMENTS + s;
            mtn_vec3_t rim = sim->verts[rim_idx];
            float j = rng_range(&rng, 0.90f, 1.09f);
            float x = lerpf(rim.x * shrink * j, root_off_x, t * 0.32f);
            float z = lerpf(rim.z * shrink * j, root_off_z, t * 0.32f);
            float y = rim.y - root_depth * powf(t, 1.08f) + rng_range(&rng, -0.10f, 0.10f);
            sim->verts[bot_base + r * MTN_SEGMENTS + s] = (mtn_vec3_t){x, y, z};
        }
    }
    uint32_t bot_tip = bot_base + MTN_BOT_RINGS * MTN_SEGMENTS;
    sim->verts[bot_tip] = (mtn_vec3_t){root_off_x, -root_depth - 0.18f, root_off_z};
    sim->vert_count = (uint16_t)(bot_tip + 1U);

    for (uint32_t s = 0; s < MTN_SEGMENTS; ++s) {
        uint32_t s1 = (s + 1U) % MTN_SEGMENTS;
        add_face(sim, 0U, (uint16_t)(1U + s), (uint16_t)(1U + s1), 0U, &rng);
    }
    for (uint32_t r = 1; r < MTN_TOP_RINGS; ++r) {
        uint32_t row0 = 1U + (r - 1U) * MTN_SEGMENTS;
        uint32_t row1 = 1U + r * MTN_SEGMENTS;
        for (uint32_t s = 0; s < MTN_SEGMENTS; ++s) {
            uint32_t s1 = (s + 1U) % MTN_SEGMENTS;
            uint16_t a = (uint16_t)(row0 + s);
            uint16_t b = (uint16_t)(row0 + s1);
            uint16_t c = (uint16_t)(row1 + s);
            uint16_t d = (uint16_t)(row1 + s1);
            if (((r + s) & 1U) == 0U) {
                add_face(sim, a, c, d, 0U, &rng);
                add_face(sim, a, d, b, 0U, &rng);
            } else {
                add_face(sim, a, c, b, 0U, &rng);
                add_face(sim, b, c, d, 0U, &rng);
            }
        }
    }
    uint32_t rim_row = 1U + (MTN_TOP_RINGS - 1U) * MTN_SEGMENTS;
    for (uint32_t r = 0; r < MTN_BOT_RINGS; ++r) {
        uint32_t row0 = (r == 0U) ? rim_row : (bot_base + (r - 1U) * MTN_SEGMENTS);
        uint32_t row1 = bot_base + r * MTN_SEGMENTS;
        for (uint32_t s = 0; s < MTN_SEGMENTS; ++s) {
            uint32_t s1 = (s + 1U) % MTN_SEGMENTS;
            uint16_t a = (uint16_t)(row0 + s);
            uint16_t b = (uint16_t)(row0 + s1);
            uint16_t c = (uint16_t)(row1 + s);
            uint16_t d = (uint16_t)(row1 + s1);
            add_face(sim, a, b, d, 1U, &rng);
            add_face(sim, a, d, c, 1U, &rng);
        }
    }
    uint32_t last_bot = bot_base + (MTN_BOT_RINGS - 1U) * MTN_SEGMENTS;
    for (uint32_t s = 0; s < MTN_SEGMENTS; ++s) {
        uint32_t s1 = (s + 1U) % MTN_SEGMENTS;
        add_face(sim, (uint16_t)(last_bot + s), (uint16_t)(last_bot + s1), (uint16_t)bot_tip, 1U, &rng);
    }

    /* Average the incident upper faces for soil and snow. Keep the actual
       triangle normals for silhouette culling, contact and cliff faces. */
    mtn_vec3_t *vertex_normal = sim->top_normals;
    memset(vertex_normal, 0, sizeof(sim->top_normals));
    for (unsigned i = 0; i < sim->face_count; ++i) {
        const mtn_face_t *f = &sim->faces[i];
        if (f->is_under)
            continue;
        for (unsigned j = 0; j < 3; ++j) {
            mtn_vec3_t *n = &vertex_normal[f->v[j]];
            n->x += f->normal.x;
            n->y += f->normal.y;
            n->z += f->normal.z;
        }
    }
    for (unsigned i = 0; i < MTN_TOP_VERTS; ++i)
        vertex_normal[i] = v3_norm(vertex_normal[i]);

    /* Bake sculptural Ambient Occlusion per face */
    for (uint32_t i = 0; i < sim->face_count; ++i) {
        mtn_face_t *f = &sim->faces[i];
        mtn_vec3_t va = sim->verts[f->v[0]];
        mtn_vec3_t vb = sim->verts[f->v[1]];
        mtn_vec3_t vc = sim->verts[f->v[2]];
        float cx = (va.x + vb.x + vc.x) * (1.0f / 3.0f);
        float cz = (va.z + vb.z + vc.z) * (1.0f / 3.0f);
        f->light_normal = f->normal;
        if (!f->is_under) {
            mtn_vec3_t n = f->normal;
            float blend = 0.80f * clampf(1.15f - f->slope, 0.0f, 1.0f);
            n.x *= 1 - blend;
            n.y *= 1 - blend;
            n.z *= 1 - blend;
            for (unsigned j = 0; j < 3; ++j) {
                mtn_vec3_t v = vertex_normal[f->v[j]];
                n.x += v.x * (blend / 3);
                n.y += v.y * (blend / 3);
                n.z += v.z * (blend / 3);
            }
            f->light_normal = v3_norm(n);
        }
        unsigned gx = (unsigned)clampf(32 + cx * 8, 0, 63),
                 gz = (unsigned)clampf(32 + cz * 8, 0, 63);
        f->ground_cell = (uint16_t)(gz * 64 + gx);
        float rad = sqrtf(cx * cx + cz * cz);
        float ao;
        if (f->is_under) {
            float d = clampf(-f->avg_y * 0.38f, 0.0f, 1.0f);
            ao = lerpf(0.86f, 0.68f, d);
        } else {
            float expected_y = powf(clampf(1.0f - rad / base_radius, 0.0f, 1.0f), 1.45f) * peak_h;
            float delta = clampf((f->avg_y - expected_y) * 0.9f, -0.35f, 0.25f);
            ao = clampf(0.88f + delta * 0.45f, 0.72f, 1.0f);
        }
        float bedding =
            8.0f * (f->avg_y + 0.15f * cx - 0.08f * cz) + 0.85f * sinf(2.0f * cz + 0.7f * cx);
        f->stratum = (int8_t)(19.0f * sinf(bedding) + 6.0f * sinf(2.3f * bedding));
        f->ao = (uint8_t)(ao * 255.0f);
    }
}

/* Collision-aware surface picker: prevents trees/rocks/artefacts from overlapping! */
static bool pick_surface_spot(mountain_sim_t *sim, float min_y, float max_y, float max_slope,
                              float min_art_dist, float min_tree_dist,
                              mtn_vec3_t *out_pos, mtn_vec3_t *out_norm)
{
    const float art_d2 = min_art_dist * min_art_dist;
    const float tree_d2 = min_tree_dist * min_tree_dist;
    for (int tries = 0; tries < 160; ++tries) {
        uint32_t fi = rng_next(&sim->rng) % sim->face_count;
        const mtn_face_t *f = &sim->faces[fi];
        if (f->is_under) continue;
        if (f->avg_y < min_y || f->avg_y > max_y) continue;
        if (f->slope > max_slope) continue;
        mtn_vec3_t a = sim->verts[f->v[0]];
        mtn_vec3_t b = sim->verts[f->v[1]];
        mtn_vec3_t c = sim->verts[f->v[2]];
        float u = rng_range(&sim->rng, 0.22f, 0.56f);
        float v = rng_range(&sim->rng, 0.22f, 0.78f - u);
        float w = 1.0f - u - v;
        float px = a.x * u + b.x * v + c.x * w;
        float py = a.y * u + b.y * v + c.y * w;
        float pz = a.z * u + b.z * v + c.z * w;

        bool blocked = false;
        if (art_d2 > 0.0f) {
            for (uint32_t i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
                if (!sim->artefacts[i].active) continue;
                if (dist2_3d(px, py, pz, sim->artefacts[i].tx, sim->artefacts[i].ty, sim->artefacts[i].tz) < art_d2) {
                    blocked = true;
                    break;
                }
            }
        }
        if (blocked) continue;

        if (tree_d2 > 0.0f) {
            for (uint32_t i = 0; i < MTN_MAX_TREES; ++i) {
                if (sim->trees[i].state == 0U) continue;
                if (dist2_3d(px, py, pz, sim->trees[i].x, sim->trees[i].y, sim->trees[i].z) < tree_d2) {
                    blocked = true;
                    break;
                }
            }
        }
        if (blocked) continue;

        out_pos->x = px;
        out_pos->y = py;
        out_pos->z = pz;
        *out_norm = f->normal;
        return true;
    }
    return false;
}

static void populate_trees_and_rocks(mountain_sim_t *sim)
{
    memset(sim->trees, 0, sizeof(sim->trees));
    for (uint32_t i = 0; i < MTN_MAX_TREES; ++i) {
        mtn_vec3_t pos, norm;
        if (!pick_surface_spot(sim, 0.08f, sim->peak_height * 0.66f, 0.44f, 0.48f, 0.22f, &pos, &norm))
            continue;
        mtn_tree_t *t = &sim->trees[i];
        t->x = pos.x; t->y = pos.y; t->z = pos.z;
        t->nx = norm.x; t->ny = norm.y; t->nz = norm.z;
        t->max_scale = rng_range(&sim->rng, 0.11f, 0.22f);
        t->scale = t->max_scale * rng_range(&sim->rng, 0.45f, 1.0f);
        t->age = rng_range(&sim->rng, 0.0f, 40.0f);
        t->lifespan = rng_range(&sim->rng, 55.0f, 130.0f);
        float h_norm = pos.y / sim->peak_height;
        t->kind = (h_norm > 0.30f || (rng_next(&sim->rng) % 3U) == 0U) ? 0U : 1U;
        if (h_norm < 0.30f && norm.z > -0.2f && (i % 3U) == 0U)
            t->kind = 2U;
        t->state = (t->scale < t->max_scale * 0.9f) ? 1U : 2U;
        t->tint = (uint8_t)(rng_next(&sim->rng) & 0xffU);
    }

    memset(sim->rocks, 0, sizeof(sim->rocks));
    for (uint32_t i = 0; i < MTN_MAX_ROCKS; ++i) {
        mtn_vec3_t pos, norm;
        if (!pick_surface_spot(sim, 0.05f, sim->peak_height * 0.80f, 0.52f, 0.42f, 0.20f, &pos, &norm))
            continue;
        mtn_rock_t *rk = &sim->rocks[i];
        rk->x = pos.x; rk->y = pos.y; rk->z = pos.z;
        rk->nx = norm.x; rk->ny = norm.y; rk->nz = norm.z;
        rk->scale = rng_range(&sim->rng, 0.07f, 0.14f);
        rk->yaw = rng_range(&sim->rng, 0.0f, (float)(2.0 * M_PI));
        rk->tint = (uint8_t)(rng_next(&sim->rng) & 0xffU);
        rk->active = 1U;
    }
}

static void populate_clouds(mountain_sim_t *sim)
{
    for (uint32_t i = 0; i < MTN_MAX_CLOUDS; ++i) {
        sim->clouds[i].angle = (float)i * (float)(2.0 * M_PI) / (float)MTN_MAX_CLOUDS
                             + rng_range(&sim->rng, -0.25f, 0.25f);
        sim->clouds[i].radius = rng_range(&sim->rng, 2.85f, 3.65f);
        sim->clouds[i].height = rng_range(&sim->rng, 1.35f, 2.85f);
        sim->clouds[i].speed = rng_range(&sim->rng, 0.040f, 0.085f) * ((i & 1U) ? 1.0f : 0.78f);
        sim->clouds[i].scale = rng_range(&sim->rng, 0.27f, 0.42f);
        sim->clouds[i].puffs = (uint8_t)(3U + (rng_next(&sim->rng) % 2U));
    }
}

static void populate_stars(mountain_sim_t *sim)
{
    for (uint32_t i = 0; i < MTN_MAX_STARS; ++i) {
        sim->stars[i].x = (int16_t)(rng_next(&sim->rng) % (MOUNTAIN_WIDTH * 2U));
        sim->stars[i].y = (int16_t)(rng_next(&sim->rng) % MOUNTAIN_HEIGHT);
        sim->stars[i].bright = (uint8_t)(85U + (rng_next(&sim->rng) % 170U));
        sim->stars[i].phase = (uint8_t)(rng_next(&sim->rng) & 0xffU);
        sim->stars[i].tint = (uint8_t)(rng_next(&sim->rng) % 4U);
    }
}

/* Clear any tree directly under a newly landed artefact so nothing clips through it */
static void clear_trees_near(mountain_sim_t *sim, float x, float y, float z, float radius)
{
    float r2 = radius * radius;
    for (uint32_t i = 0; i < MTN_MAX_TREES; ++i) {
        if (sim->trees[i].state == 0U) continue;
        if (dist2_3d(x, y, z, sim->trees[i].x, sim->trees[i].y, sim->trees[i].z) < r2) {
            sim->trees[i].state = 3U; /* gently wither away */
            sim->trees[i].scale = 0.01f;
        }
    }
}

static void spawn_artefact_internal(mountain_sim_t *sim, bool instant_embed, int forced_kind)
{
    int slot = -1;
    for (uint32_t i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        if (!sim->artefacts[i].active) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        slot = (int)(sim->artefacts_landed % MTN_MAX_ARTEFACTS);
    }

    mtn_vec3_t pos, norm;
    if (!pick_surface_spot(sim, 0.14f, sim->peak_height * 0.72f, 0.42f, 0.68f, 0.0f, &pos, &norm))
        return;

    mtn_artefact_t *a = &sim->artefacts[slot];
    a->active = 1U;
    if (forced_kind >= 0 && forced_kind < MTN_ART_COUNT) {
        a->kind = (uint8_t)forced_kind;
    } else {
        a->kind = (uint8_t)(rng_next(&sim->rng) % MTN_ART_COUNT);
    }

    /* Exact landing point slightly sunk along -normal so artefacts embed solidly into slopes */
    a->tx = pos.x - norm.x * 0.045f;
    a->ty = pos.y - norm.y * 0.045f;
    a->tz = pos.z - norm.z * 0.045f;
    a->nx = norm.x;
    a->ny = norm.y;
    a->nz = norm.z;
    a->target_yaw = rng_range(&sim->rng, 0.0f, (float)(2.0 * M_PI));
    a->spin = rng_range(&sim->rng, 1.4f, 2.8f);
    a->scale = rng_range(&sim->rng, 0.22f, 0.28f);

    /* Approach strictly from outward sky side of landing slope: NEVER clips through peak or teleports! */
    float out_r = sqrtf(pos.x * pos.x + pos.z * pos.z);
    float ox = (out_r > 0.1f) ? (pos.x / out_r) : norm.x;
    float oz = (out_r > 0.1f) ? (pos.z / out_r) : norm.z;
    a->sx = a->tx + ox * 1.45f + norm.x * 0.65f;
    a->sy = sim->peak_height + 4.3f;
    a->sz = a->tz + oz * 1.45f + norm.z * 0.65f;

    if (instant_embed) {
        a->falling = 0U;
        a->fall_t = 1.0f;
        a->x = a->tx;
        a->y = a->ty;
        a->z = a->tz;
        a->vx = a->vy = a->vz = 0.0f;
        a->yaw = a->target_yaw;
        sim->artefacts_landed++;
        clear_trees_near(sim, a->tx, a->ty, a->tz, 0.42f);
    } else {
        a->falling = 1U;
        a->fall_t = 0.0f;
        a->x = a->sx;
        a->y = a->sy;
        a->z = a->sz;
        a->vx = (a->tx - a->sx) * 0.25f;
        a->vy = -1.2f;
        a->vz = (a->tz - a->sz) * 0.25f;
        a->yaw = a->target_yaw - a->spin * 3.5f;
    }
}

void mountain_sim_generate(mountain_sim_t *sim, uint32_t seed)
{
    sim->seed = seed ? seed : 0x51a7c0deU;
    sim->rng = sim->seed ^ 0x9e3779b9U;
    sim->mode = MTN_MODE_LIVE;
    sim->birth_t = 0.0f;
    sim->age_years = 0.0f;

    build_mountain_mesh(sim);
    populate_clouds(sim);
    populate_stars(sim);

    memset(sim->trees, 0, sizeof(sim->trees));
    memset(sim->rocks, 0, sizeof(sim->rocks));
    memset(sim->artefacts, 0, sizeof(sim->artefacts));
    memset(sim->particles, 0, sizeof(sim->particles));
    memset(sim->meteors, 0, sizeof(sim->meteors));
    memset(sim->ripples, 0, sizeof(sim->ripples));
    sim->artefacts_landed = 0;

    /* Pre-seed 5 iconic artefacts FIRST, then populate trees around them so zero overlap ever! */
    spawn_artefact_internal(sim, true, MTN_ART_CABIN);
    spawn_artefact_internal(sim, true, MTN_ART_LIGHTHOUSE);
    spawn_artefact_internal(sim, true, MTN_ART_CAMPFIRE);
    spawn_artefact_internal(sim, true, MTN_ART_CAR);
    spawn_artefact_internal(sim, true, MTN_ART_BALLOON);
    populate_trees_and_rocks(sim);
    sim->artefact_timer = 16.0f;

    sim->day_time = 0.37f;
    sim->season_time = 0.35f;
    sim->weather = MTN_WEATHER_CLEAR;
    sim->weather_timer = 24.0f;
    sim->snow_cover = 0.28f;
    sim->cloud_cover = 0.34f;
    sim->rain_intensity = 0.0f;
    sim->snow_intensity = 0.0f;
    sim->fog_intensity = 0.0f;
    sim->lightning = 0.0f;
    sim->bolt_seed = sim->seed;
    sim->aurora = 0.0f;
    sim->blood_moon = 0.0f;
    sim->blood_timer = 0.0f;

    sim->flock_phase = (float)(seed & 255U) * (6.2831853f / 256.0f);
    sim->flock_lift = 0.0f;
    sim->cam.yaw = 0.55f;
    sim->cam.pitch = 0.32f;
    sim->cam.zoom_preset = 0U;
    sim->cam.dist = 8.7f;
    sim->cam.target_dist = 8.7f;
    sim->cam.vel_yaw = 0.0f;
    sim->cam.vel_pitch = 0.0f;
    sim->cam.idle_ticks = 0U;

    show_thought(sim, "A NEW MOUNTAIN IS BORN");
}

void mountain_sim_init(mountain_sim_t *sim, uint32_t seed)
{
    memset(sim, 0, sizeof(*sim));
    sim->speed_idx = 0U;
    sim->hud_visible = false;
    sim->piano_visible = false;
    mountain_sim_generate(sim, seed);
}

static void spawn_landing_sparks(mountain_sim_t *sim, float x, float y, float z)
{
    int spawned = 0;
    for (uint32_t i = 0; i < MTN_MAX_PARTICLES && spawned < 16; ++i) {
        if (sim->particles[i].life == 0U) {
            mtn_particle_t *p = &sim->particles[i];
            p->kind = 4U;
            p->x = x;
            p->y = y + 0.08f;
            p->z = z;
            p->vx = rng_range(&sim->rng, -0.95f, 0.95f);
            p->vy = rng_range(&sim->rng, 0.65f, 1.85f);
            p->vz = rng_range(&sim->rng, -0.95f, 0.95f);
            p->life = (uint8_t)(28U + (rng_next(&sim->rng) % 24U));
            p->seed = (uint8_t)(rng_next(&sim->rng) & 0xffU);
            spawned++;
        }
    }
}

static void update_weather_targets(mountain_sim_t *sim, float dt)
{
    sim->weather_timer -= dt;
    if (sim->weather_timer <= 0.0f) {
        mountain_season_t season = (mountain_season_t)((int)sim->season_time & 3);
        uint32_t r = rng_next(&sim->rng) % 100U;
        mountain_weather_t next = MTN_WEATHER_CLEAR;
        if (season == MTN_SEASON_WINTER) {
            if (r < 44U) next = MTN_WEATHER_SNOW;
            else if (r < 70U) next = MTN_WEATHER_CLEAR;
            else if (r < 86U) next = MTN_WEATHER_CLOUDY;
            else next = MTN_WEATHER_FOG;
        } else if (season == MTN_SEASON_AUTUMN) {
            if (r < 28U) next = MTN_WEATHER_FOG;
            else if (r < 55U) next = MTN_WEATHER_RAIN;
            else if (r < 78U) next = MTN_WEATHER_CLOUDY;
            else next = MTN_WEATHER_CLEAR;
        } else if (season == MTN_SEASON_SUMMER) {
            if (r < 42U) next = MTN_WEATHER_CLEAR;
            else if (r < 64U) next = MTN_WEATHER_CLOUDY;
            else if (r < 84U) next = MTN_WEATHER_STORM;
            else next = MTN_WEATHER_RAIN;
        } else {
            if (r < 40U) next = MTN_WEATHER_CLEAR;
            else if (r < 66U) next = MTN_WEATHER_RAIN;
            else if (r < 86U) next = MTN_WEATHER_CLOUDY;
            else next = MTN_WEATHER_FOG;
        }
        sim->weather = next;
        sim->weather_timer = rng_range(&sim->rng, 20.0f, 38.0f);
        if (sim->thought_cooldown <= 0.0f) {
            show_thought(sim, k_weather_thoughts[(unsigned)next]);
        }
    }

    float t_cloud = 0.28f, t_rain = 0.0f, t_snow = 0.0f, t_fog = 0.0f;
    switch (sim->weather) {
        case MTN_WEATHER_CLEAR:  t_cloud = 0.28f; break;
        case MTN_WEATHER_CLOUDY: t_cloud = 0.85f; break;
        case MTN_WEATHER_RAIN:   t_cloud = 0.90f; t_rain = 0.85f; t_fog = 0.26f; break;
        case MTN_WEATHER_SNOW:   t_cloud = 0.82f; t_snow = 0.95f; t_fog = 0.22f; break;
        case MTN_WEATHER_STORM:  t_cloud = 1.00f; t_rain = 1.00f; t_fog = 0.36f; break;
        case MTN_WEATHER_FOG:    t_cloud = 0.65f; t_fog = 0.88f; break;
        default: break;
    }

    float rate = clampf(dt * 0.48f, 0.0f, 1.0f);
    sim->cloud_cover = lerpf(sim->cloud_cover, t_cloud, rate);
    sim->rain_intensity = lerpf(sim->rain_intensity, t_rain, rate);
    sim->snow_intensity = lerpf(sim->snow_intensity, t_snow, rate);
    sim->fog_intensity = lerpf(sim->fog_intensity, t_fog, rate);

    float winter_w = 0.5f - 0.5f * cosf((sim->season_time - 1.0f) * (float)(M_PI * 0.5));
    float target_snow = clampf(winter_w * 0.86f + sim->snow_intensity * 0.44f - sim->rain_intensity * 0.28f,
                               0.10f, 1.0f);
    sim->snow_cover = lerpf(sim->snow_cover, target_snow, clampf(dt * 0.08f, 0.0f, 1.0f));

    if (sim->lightning > 0.0f) {
        sim->lightning = clampf(sim->lightning - dt * 3.4f, 0.0f, 1.0f);
    } else if (sim->weather == MTN_WEATHER_STORM && (rng_next(&sim->rng) % 185U) == 0U) {
        sim->lightning = 1.0f;
        sim->bolt_seed = rng_next(&sim->rng);
    }

    /* Blood Moon smoothly dissolves BEFORE sunrise so it never lingers awkwardly in daytime! */
    float sun_elev = sinf((sim->day_time - 0.25f) * (float)(2.0 * M_PI));
    float night_mask = clampf((-sun_elev + 0.02f) * 4.5f, 0.0f, 1.0f);
    if (sim->blood_timer > 0.0f) {
        sim->blood_timer -= dt;
        if (sun_elev > 0.05f) sim->blood_timer = 0.0f;
        sim->blood_moon = lerpf(sim->blood_moon, night_mask, clampf(dt * 1.1f, 0.0f, 1.0f));
    } else {
        sim->blood_moon = lerpf(sim->blood_moon, 0.0f, clampf(dt * 0.9f, 0.0f, 1.0f));
        if (sim->blood_moon < 0.004f) sim->blood_moon = 0.0f;
    }

    float target_aurora = (sun_elev < -0.20f && sim->rain_intensity < 0.2f && winter_w > 0.42f && sim->blood_moon < 0.2f)
                          ? clampf((-sun_elev - 0.20f) * 1.45f, 0.0f, 0.92f)
                          : 0.0f;
    sim->aurora = lerpf(sim->aurora, target_aurora, clampf(dt * 0.35f, 0.0f, 1.0f));
}

static void update_particles(mountain_sim_t *sim, float dt)
{
    int season = (int)sim->season_time & 3;
    float sun_elev = sinf((sim->day_time - 0.25f) * (float)(2.0 * M_PI));
    bool warm_night = (sun_elev < -0.1f) && (season == MTN_SEASON_SUMMER || season == MTN_SEASON_SPRING)
                      && (sim->rain_intensity < 0.2f);

    /* Subtle campfire embers, cabin chimney smoke, and teacup steam */
    if ((sim->frame & 7U) == 0U) {
        for (uint32_t a = 0; a < MTN_MAX_ARTEFACTS; ++a) {
            const mtn_artefact_t *art = &sim->artefacts[a];
            if (!art->active || art->falling) continue;
            if (art->kind != MTN_ART_CAMPFIRE && art->kind != MTN_ART_CABIN && art->kind != MTN_ART_TEACUP)
                continue;
            for (uint32_t i = 0; i < MTN_MAX_PARTICLES; ++i) {
                if (sim->particles[i].life == 0U) {
                    mtn_particle_t *p = &sim->particles[i];
                    p->kind = (art->kind == MTN_ART_CAMPFIRE) ? 4U : 5U;
                    p->x = art->x + rng_range(&sim->rng, -0.04f, 0.04f);
                    p->y = art->y + (art->kind == MTN_ART_CABIN ? 0.36f : 0.22f);
                    p->z = art->z + rng_range(&sim->rng, -0.04f, 0.04f);
                    p->vx = 0.08f + rng_range(&sim->rng, -0.04f, 0.04f);
                    p->vy = rng_range(&sim->rng, 0.26f, 0.44f);
                    p->vz = rng_range(&sim->rng, -0.04f, 0.04f);
                    p->life = (uint8_t)(34U + (rng_next(&sim->rng) % 24U));
                    p->seed = (uint8_t)(rng_next(&sim->rng) & 0xffU);
                    break;
                }
            }
        }
    }

    for (uint32_t i = 0; i < MTN_MAX_PARTICLES; ++i) {
        mtn_particle_t *p = &sim->particles[i];
        if (p->life > 0U) {
            p->x += p->vx * dt;
            p->y += p->vy * dt;
            p->z += p->vz * dt;
            if (p->kind == 1U || p->kind == 2U) {
                p->x += sinf(sim->wind_phase * 2.2f + (float)p->seed * 0.25f) * 0.35f * dt;
                p->z += cosf(sim->wind_phase * 1.7f + (float)p->seed * 0.19f) * 0.30f * dt;
            } else if (p->kind == 3U) {
                p->y += sinf(sim->wind_phase * 3.5f + (float)p->seed) * 0.25f * dt;
            } else if (p->kind == 4U && p->vy > -1.0f) {
                p->vy -= 0.9f * dt;
            }
            if (p->y < -2.6f || p->life <= 1U) {
                p->life = 0U;
            } else {
                p->life--;
            }
            continue;
        }

        float roll = rng_f(&sim->rng);
        if (sim->rain_intensity > 0.12f && roll < sim->rain_intensity * 0.90f) {
            p->kind = 0U;
            p->x = rng_range(&sim->rng, -3.6f, 3.6f);
            p->y = rng_range(&sim->rng, 2.2f, 4.8f);
            p->z = rng_range(&sim->rng, -3.6f, 3.6f);
            p->vx = 0.55f;
            p->vy = -5.8f;
            p->vz = 0.15f;
            p->life = (uint8_t)(38U + (rng_next(&sim->rng) % 45U));
            p->seed = (uint8_t)(rng_next(&sim->rng) & 0xffU);
        } else if (sim->snow_intensity > 0.12f && roll < sim->snow_intensity * 0.78f) {
            p->kind = 1U;
            p->x = rng_range(&sim->rng, -3.6f, 3.6f);
            p->y = rng_range(&sim->rng, 2.0f, 4.7f);
            p->z = rng_range(&sim->rng, -3.6f, 3.6f);
            p->vx = 0.22f;
            p->vy = -0.82f;
            p->vz = 0.10f;
            p->life = (uint8_t)(110U + (rng_next(&sim->rng) % 90U));
            p->seed = (uint8_t)(rng_next(&sim->rng) & 0xffU);
        } else if (season == MTN_SEASON_AUTUMN && roll < 0.08f) {
            p->kind = 2U;
            p->x = rng_range(&sim->rng, -2.5f, 2.5f);
            p->y = rng_range(&sim->rng, 0.8f, 2.7f);
            p->z = rng_range(&sim->rng, -2.5f, 2.5f);
            p->vx = 0.45f;
            p->vy = -0.45f;
            p->vz = 0.20f;
            p->life = (uint8_t)(90U + (rng_next(&sim->rng) % 70U));
            p->seed = (uint8_t)(rng_next(&sim->rng) & 0xffU);
        } else if (warm_night && roll < 0.06f) {
            p->kind = 3U;
            p->x = rng_range(&sim->rng, -2.2f, 2.2f);
            p->y = rng_range(&sim->rng, 0.2f, 1.8f);
            p->z = rng_range(&sim->rng, -2.2f, 2.2f);
            p->vx = rng_range(&sim->rng, -0.18f, 0.18f);
            p->vy = rng_range(&sim->rng, -0.05f, 0.12f);
            p->vz = rng_range(&sim->rng, -0.18f, 0.18f);
            p->life = (uint8_t)(80U + (rng_next(&sim->rng) % 80U));
            p->seed = (uint8_t)(rng_next(&sim->rng) & 0xffU);
        }
    }

    uint32_t meteor_mod = (sim->blood_moon > 0.3f) ? 34U : 280U;
    for (uint32_t i = 0; i < MTN_MAX_METEORS; ++i) {
        mtn_meteor_t *m = &sim->meteors[i];
        if (m->active) {
            m->x += m->vx * dt;
            m->y += m->vy * dt;
            m->life -= dt;
            if (m->life <= 0.0f) m->active = 0U;
        } else if ((sun_elev < -0.12f || sim->blood_moon > 0.3f) && (rng_next(&sim->rng) % meteor_mod) == 0U) {
            m->active = 1U;
            m->x = rng_range(&sim->rng, 36.0f, (float)MOUNTAIN_WIDTH - 36.0f);
            m->y = rng_range(&sim->rng, 22.0f, 240.0f);
            float dir = (rng_next(&sim->rng) & 1U) ? 1.0f : -1.0f;
            m->vx = dir * rng_range(&sim->rng, 240.0f, 400.0f);
            m->vy = rng_range(&sim->rng, 100.0f, 210.0f);
            m->max_life = rng_range(&sim->rng, 0.48f, 0.88f);
            m->life = m->max_life;
        }
    }
}

void mountain_sim_step(mountain_sim_t *sim)
{
    sim->frame++;
    const float real_dt = 1.0f / 30.0f;
    static const float k_speeds[] = {1.0f, 8.0f, 28.0f, 0.25f};
    const float time_scale = k_speeds[sim->speed_idx < 4U ? sim->speed_idx : 0U];
    const float sim_dt = real_dt * time_scale;
    const float env_dt = time_scale < 1.0f ? sim_dt : real_dt;

    if (sim->hud_visible) {
        if (sim->hud_hide_ticks > 0U) sim->hud_hide_ticks--;
        if (sim->hud_hide_ticks == 0U) sim->hud_visible = false;
    }

    if (sim->last_note_flash > 0.0f) {
        sim->last_note_flash = clampf(sim->last_note_flash - real_dt * 2.5f, 0.0f, 1.0f);
    }

    for (uint32_t i = 0; i < MTN_MAX_RIPPLES; ++i) {
        if (sim->ripples[i].active) {
            sim->ripples[i].radius += 115.0f * real_dt;
            sim->ripples[i].alpha -= 0.72f * real_dt;
            if (sim->ripples[i].alpha <= 0.0f) sim->ripples[i].active = 0U;
        }
    }

    if (sim->mode == MTN_MODE_DRAW) {
        return;
    }

    if (sim->birth_t < 1.0f) {
        sim->birth_t = clampf(sim->birth_t + real_dt * 0.45f, 0.0f, 1.0f);
    }

    sim->day_time = fmodf(sim->day_time + sim_dt * (1.0f / 90.0f), 1.0f);
    sim->season_time = fmodf(sim->season_time + sim_dt * (1.0f / 90.0f), 4.0f);
    sim->age_years += sim_dt * 0.04f;
    sim->flock_phase =
        fmodf(sim->flock_phase + env_dt * (0.29f + 0.23f * sim->flock_lift), 6.2831853f);
    sim->flock_lift = clampf(sim->flock_lift - real_dt * 0.24f, 0.0f, 1.0f);
    sim->wind_phase += env_dt * (1.0f + sim->rain_intensity * 1.5f);

    sim->cam.yaw += sim->cam.vel_yaw;
    sim->cam.pitch = clampf(sim->cam.pitch + sim->cam.vel_pitch, -0.58f, 1.02f);
    sim->cam.vel_yaw *= 0.90f;
    sim->cam.vel_pitch *= 0.88f;
    sim->cam.dist = lerpf(sim->cam.dist, sim->cam.target_dist, 0.10f);

    sim->cam.idle_ticks++;
    if (!sim->camera_hold && sim->cam.idle_ticks > 90U) {
        sim->cam.yaw += 0.0040f;
        float target_pitch = 0.28f + 0.14f * sinf(sim->frame * 0.0020f);
        sim->cam.pitch = lerpf(sim->cam.pitch, target_pitch, 0.008f);
    }

    update_weather_targets(
        sim, env_dt * (time_scale > 1.0f ? 1.0f + (time_scale - 1.0f) * 0.35f : 1.0f));

    for (uint32_t i = 0; i < MTN_MAX_CLOUDS; ++i) {
        sim->clouds[i].angle += sim->clouds[i].speed * env_dt * (1.0f + sim->rain_intensity * 0.8f);
    }

    for (uint32_t i = 0; i < MTN_MAX_TREES; ++i) {
        mtn_tree_t *t = &sim->trees[i];
        if (t->state == 0U) continue;
        t->age += sim_dt * 0.35f;
        if (t->state == 1U) {
            t->scale += sim_dt * 0.025f;
            if (t->scale >= t->max_scale) {
                t->scale = t->max_scale;
                t->state = 2U;
            }
        } else if (t->state == 2U && t->age > t->lifespan) {
            t->state = 3U;
        } else if (t->state == 3U) {
            t->scale -= sim_dt * 0.020f;
            if (t->scale <= 0.01f) {
                mtn_vec3_t pos, norm;
                if (pick_surface_spot(sim, 0.08f, sim->peak_height * 0.66f, 0.44f, 0.48f, 0.22f, &pos, &norm)) {
                    t->x = pos.x; t->y = pos.y; t->z = pos.z;
                    t->nx = norm.x; t->ny = norm.y; t->nz = norm.z;
                    t->scale = 0.02f;
                    t->age = 0.0f;
                    t->state = 1U;
                    t->tint = (uint8_t)(rng_next(&sim->rng) & 0xffU);
                }
            }
        }
    }

    /* Exact deterministic non-teleporting falling artefact trajectory */
    sim->artefact_timer -= env_dt * (time_scale > 1.0f ? 1.0f + (time_scale - 1.0f) * 0.25f : 1.0f);
    if (sim->artefact_timer <= 0.0f) {
        spawn_artefact_internal(sim, false, -1);
        sim->artefact_timer = rng_range(&sim->rng, 22.0f, 44.0f);
    }
    for (uint32_t i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        mtn_artefact_t *a = &sim->artefacts[i];
        if (!a->active || !a->falling) continue;
        float prev_x = a->x, prev_y = a->y, prev_z = a->z;
        a->fall_t += env_dt * 0.28f;
        if (a->fall_t >= 1.0f) {
            a->fall_t = 1.0f;
            a->falling = 0U;
            a->x = a->tx;
            a->y = a->ty;
            a->z = a->tz;
            a->vx = a->vy = a->vz = 0.0f;
            a->yaw = a->target_yaw;
            sim->artefacts_landed++;
            clear_trees_near(sim, a->tx, a->ty, a->tz, 0.42f);
            spawn_landing_sparks(sim, a->tx, a->ty, a->tz);
            show_thought(sim, k_artefact_thoughts[a->kind < MTN_ART_COUNT ? a->kind : 0U]);
        } else {
            /* Exact parametric arc arriving smoothly at (tx, ty, tz) with zero jump! */
            float t = a->fall_t;
            float yt = powf(t, 1.55f);
            a->x = lerpf(a->sx, a->tx, t);
            a->z = lerpf(a->sz, a->tz, t);
            a->y = lerpf(a->sy, a->ty, yt);
            /* Smoothly settle yaw into exact target_yaw at touchdown */
            float rem = 1.0f - t;
            a->yaw = a->target_yaw - a->spin * 3.5f * (rem * rem);
            /* Record instantaneous velocity for aligned cosmic entry trail */
            a->vx = (a->x - prev_x) / real_dt;
            a->vy = (a->y - prev_y) / real_dt;
            a->vz = (a->z - prev_z) / real_dt;
        }
    }

    update_particles(sim, env_dt);

    if (sim->thought_timer > 0.0f) {
        sim->thought_timer -= real_dt;
        if (sim->thought_timer > 6.2f) {
            sim->thought_alpha = clampf((7.5f - sim->thought_timer) / 1.3f, 0.0f, 1.0f);
        } else if (sim->thought_timer < 1.5f) {
            sim->thought_alpha = clampf(sim->thought_timer / 1.5f, 0.0f, 1.0f);
        } else {
            sim->thought_alpha = 1.0f;
        }
    } else {
        sim->thought_alpha = 0.0f;
        sim->thought_cooldown -= real_dt;
        if (sim->thought_cooldown <= 0.0f) {
            uint32_t idx = rng_next(&sim->rng) % (sizeof(k_general_thoughts) / sizeof(k_general_thoughts[0]));
            show_thought(sim, k_general_thoughts[idx]);
        }
    }
}

void mountain_sim_orbit(mountain_sim_t *sim, float dyaw, float dpitch)
{
    sim->cam.yaw += dyaw;
    sim->cam.pitch = clampf(sim->cam.pitch + dpitch, -0.58f, 1.02f);
    sim->cam.vel_yaw = dyaw * 0.55f;
    sim->cam.vel_pitch = dpitch * 0.45f;
    sim->cam.idle_ticks = 0U;
}

void mountain_sim_cycle_zoom(mountain_sim_t *sim)
{
    static const float k_dists[3] = {8.7f, 6.2f, 11.4f};
    sim->cam.zoom_preset = (uint8_t)((sim->cam.zoom_preset + 1U) % 3U);
    sim->cam.target_dist = k_dists[sim->cam.zoom_preset];
    sim->cam.idle_ticks = 0U;
}

void mountain_sim_cycle_speed(mountain_sim_t *sim)
{
    sim->speed_idx = (uint8_t)((sim->speed_idx + 1U) % 4U);
}

void mountain_sim_set_weather(mountain_sim_t *sim, mountain_weather_t w)
{
    if ((unsigned)w >= MTN_WEATHER_COUNT) return;
    sim->weather = w;
    sim->weather_timer = 28.0f;
    show_thought(sim, k_weather_thoughts[(unsigned)w]);
}

void mountain_sim_cycle_weather(mountain_sim_t *sim)
{
    mountain_sim_set_weather(sim, (mountain_weather_t)(((unsigned)sim->weather + 1U) % MTN_WEATHER_COUNT));
}

void mountain_sim_set_season(mountain_sim_t *sim, mountain_season_t s)
{
    sim->season_time = (float)((unsigned)s & 3U) + 0.35f;
}

void mountain_sim_spawn_artefact(mountain_sim_t *sim)
{
    spawn_artefact_internal(sim, false, -1);
}

void mountain_sim_trigger_blood_moon(mountain_sim_t *sim)
{
    sim->day_time = 0.02f;
    sim->blood_timer = 24.0f;
    sim->weather = MTN_WEATHER_CLEAR;
    show_thought(sim, "A CRIMSON MOON RISES");
}

void mountain_sim_play_note(mountain_sim_t *sim, uint8_t note_idx)
{
    note_idx &= 7U;
    ++sim->note_sequence;
    sim->last_note = note_idx;
    sim->last_note_flash = 1.0f;

    for (uint32_t i = 0; i < MTN_MAX_RIPPLES; ++i) {
        if (!sim->ripples[i].active) {
            sim->ripples[i].active = 1U;
            sim->ripples[i].x = 45.0f + (float)note_idx * 55.0f;
            sim->ripples[i].y = (float)(MOUNTAIN_HEIGHT / 2U) - 30.0f + rng_range(&sim->rng, -50.0f, 50.0f);
            sim->ripples[i].radius = 12.0f;
            sim->ripples[i].alpha = 1.0f;
            sim->ripples[i].note = note_idx;
            break;
        }
    }

    if (sim->note_hist_len < 4U) {
        sim->note_history[sim->note_hist_len++] = note_idx;
    } else {
        sim->note_history[0] = sim->note_history[1];
        sim->note_history[1] = sim->note_history[2];
        sim->note_history[2] = sim->note_history[3];
        sim->note_history[3] = note_idx;
    }

    if (sim->note_hist_len == 4U) {
        const uint8_t *h = sim->note_history;
        if (h[0] == 0 && h[1] == 2 && h[2] == 4 && h[3] == 7) {
            mountain_sim_set_weather(sim, MTN_WEATHER_SNOW);
            sim->discoveries |= 1U << 0;
            show_thought(sim, "YOUR SONG CALLED THE SNOW");
            sim->note_hist_len = 0U;
            return;
        }
        if (h[0] == 7 && h[1] == 5 && h[2] == 3 && h[3] == 0) {
            mountain_sim_set_weather(sim, MTN_WEATHER_RAIN);
            sim->discoveries |= 1U << 1;
            show_thought(sim, "YOUR SONG CALLED THE RAIN");
            sim->note_hist_len = 0U;
            return;
        }
        if (h[0] == 4 && h[1] == 3 && h[2] == 2 && h[3] == 1) {
            sim->discoveries |= 1U << 2;
            mountain_sim_trigger_blood_moon(sim);
            sim->note_hist_len = 0U;
            return;
        }
        if (h[0] == 2 && h[1] == 4 && h[2] == 2 && h[3] == 5) {
            mountain_sim_spawn_artefact(sim);
            sim->discoveries |= 1U << 3;
            show_thought(sim, "SOMETHING HEARD YOUR SONG");
            sim->note_hist_len = 0U;
            return;
        }
    }

    if (sim->thought_cooldown <= 4.0f) {
        show_thought(sim, k_piano_thoughts[note_idx & 3U]);
    }
}

void mountain_sim_enter_draw(mountain_sim_t *sim)
{
    sim->mode = MTN_MODE_DRAW;
    sim->draw_step = 0U;
    sim->draw_hash = sim->seed ^ (sim->frame * 2654435761U);
    sim->draw_pt_count = 0U;
    sim->hud_visible = false;
}

void mountain_sim_draw_point(mountain_sim_t *sim, int16_t x, int16_t y, bool pen_down)
{
    if (sim->mode != MTN_MODE_DRAW) return;
    if (sim->draw_pt_count >= MTN_DRAW_MAX_PTS) return;
    if (pen_down && sim->draw_pt_count > 0U) {
        int dx = x - sim->draw_pts[sim->draw_pt_count - 1U].x;
        int dy = y - sim->draw_pts[sim->draw_pt_count - 1U].y;
        if (dx * dx + dy * dy < 36) return;
    }
    sim->draw_pts[sim->draw_pt_count++] = (mtn_draw_pt_t){x, y, pen_down ? 1U : 0U};
    sim->draw_hash = (sim->draw_hash ^ ((uint32_t)(uint16_t)x * 73856093U) ^ ((uint32_t)(uint16_t)y * 19349663U)) * 16777619U;
}

void mountain_sim_draw_next(mountain_sim_t *sim)
{
    if (sim->mode != MTN_MODE_DRAW) return;
    sim->draw_step++;
    sim->draw_pt_count = 0U;
    if (sim->draw_step >= 3U) {
        mountain_sim_generate(sim, sim->draw_hash ^ 0x13579bdfU);
    }
}

void mountain_sim_draw_skip(mountain_sim_t *sim)
{
    if (sim->mode != MTN_MODE_DRAW) return;
    mountain_sim_generate(sim, sim->draw_hash ^ (sim->frame * 0x9e3779b9U));
}
