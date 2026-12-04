#include "scene3d.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum {
    ROTOR, STATOR, GROUP_COUNT,
    RING_SECTORS = 36, ATLAS_EDGE = 32, ATLAS_SHADES = 5,
    MAX_VERTICES = 3500, MAX_FACES = 2600, MAX_TRIANGLES = 3600
};

typedef struct { float x, y, z; } vector_t;
typedef struct { float radius, z; } ring_point_t;
typedef struct {
    vector_t pos;
    uint8_t group, uv;
    uint16_t position;
} mesh_vertex_t;
typedef struct {
    uint16_t vertex[4];
    vector_t normal;
    uint8_t count, material, mark;
} face_t;

typedef enum {
    NAVY, GUNMETAL, TITANIUM, CERAMIC, EDGE, PIN, COPPER,
    SHADOW, VENT, SOLAR, HULL,
    EMIT_CYAN, EMIT_ORANGE, EMIT_IVORY, MATERIAL_COUNT
} material_t;

typedef struct { uint8_t r, g, b; } color_t;
static const color_t palette[MATERIAL_COUNT] = {
    [NAVY] = {56, 78, 96}, [GUNMETAL] = {81, 112, 128},
    [TITANIUM] = {174, 190, 192}, [CERAMIC] = {218, 212, 180},
    [EDGE] = {201, 225, 222}, [PIN] = {52, 121, 146},
    [COPPER] = {216, 110, 48}, [SHADOW] = {38, 54, 70},
    [VENT] = {32, 45, 60}, [SOLAR] = {37, 94, 128},
    [HULL] = {155, 178, 190}, [EMIT_CYAN] = {130, 239, 255},
    [EMIT_ORANGE] = {255, 143, 56}, [EMIT_IVORY] = {255, 234, 178}
};

typedef struct {
    vector_t point;
    uint8_t group, material, intensity;
} emitter_t;

typedef struct {
    vector_t right, up, forward, eye, key;
} view_basis_t;

static mesh_vertex_t vertices[MAX_VERTICES];
static graphics3d_vertex_t projected[MAX_VERTICES];
static face_t faces[MAX_FACES];
static graphics3d_indexed_triangle_t triangles[MAX_TRIANGLES];
static emitter_t emitters[SHOWCASE_SCENE_MAX_LIGHTS];
static uint16_t depth[SHOWCASE_WIDTH * SHOWCASE_HEIGHT];
static uint16_t metal[ATLAS_SHADES][ATLAS_EDGE * ATLAS_EDGE];
static graphics3d_texture_t textures[ATLAS_SHADES];
static unsigned vertex_count, position_count, face_count, emitter_count;
static int scene_ok;

static const float tau = 6.2831853071795865f;
static const uint16_t no_vertex = UINT16_MAX;

static vector_t vec(float x, float y, float z)
{
    return (vector_t){x, y, z};
}

static vector_t add(vector_t a, vector_t b)
{
    return vec(a.x + b.x, a.y + b.y, a.z + b.z);
}

static vector_t sub(vector_t a, vector_t b)
{
    return vec(a.x - b.x, a.y - b.y, a.z - b.z);
}

static vector_t scale(vector_t v, float f)
{
    return vec(v.x * f, v.y * f, v.z * f);
}

static float dot(vector_t a, vector_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static vector_t cross(vector_t a, vector_t b)
{
    return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static vector_t radial(float angle, float radius, float z)
{
    return vec(radius * cosf(angle), radius * sinf(angle), z);
}

static vector_t unit(vector_t v)
{
    const float length2 = dot(v, v);
    return length2 > 0.0f ? scale(v, 1.0f / sqrtf(length2)) : v;
}

static float range(float value, float low, float high)
{
    return fminf(fmaxf(value, low), high);
}

static uint16_t rgb(unsigned red, unsigned green, unsigned blue)
{
    return (uint16_t)(((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3));
}

static unsigned wang(unsigned n)
{
    n = (n ^ 61u) ^ (n >> 16);
    n *= 9u;
    n ^= n >> 4;
    n *= 0x27d4eb2du;
    return n ^ (n >> 15);
}

static void make_metal_atlas(void)
{
    for (unsigned k = 0; k < ATLAS_SHADES; ++k) {
        textures[k] = (graphics3d_texture_t){
            .pixels = metal[k], .pixel_count = ATLAS_EDGE * ATLAS_EDGE,
            .width = ATLAS_EDGE, .height = ATLAS_EDGE, .stride = ATLAS_EDGE,
        };
        for (unsigned y = 0; y < ATLAS_EDGE; ++y) {
            for (unsigned x = 0; x < ATLAS_EDGE; ++x) {
                const unsigned grain = wang(53u + x * 31u + y * 734u) & 7u;
                unsigned r = 136u + grain, g = 158u + grain, b = 168u + grain;
                if (x == 0u || x == 31u || y == 0u || y == 31u) {
                    r = 26u; g = 43u; b = 60u;
                } else if ((y == 3u || y == 28u) && x > 3u && x < 28u) {
                    r = 196u; g = 213u; b = 207u;
                } else if (y > 8u && y < 22u && x > 4u && x < 27u) {
                    r = 104u + grain; g = 127u + grain; b = 140u + grain;
                    if (y == 9u || y == 21u || x == 5u || x == 26u) {
                        r = 66u; g = 81u; b = 95u;
                    } else if (y >= 12u && y <= 14u && x > 8u && x < 23u) {
                        r = 30u; g = 59u; b = 76u;
                        if (y == 13u && (x & 3u) != 0u) {
                            r = 95u; g = 211u; b = 224u;
                        }
                    } else if ((y == 18u || y == 19u) && x > 18u && (x & 3u) != 0u) {
                        r = 193u; g = 135u; b = 65u;
                    }
                }
                const unsigned shade = 88u + k * 39u;
                metal[k][y * ATLAS_EDGE + x] =
                    rgb((r * shade) >> 8, (g * shade) >> 8, (b * shade) >> 8);
            }
        }
    }
}

static uint16_t vertex_id(unsigned group, vector_t p)
{
    for (unsigned i = vertex_count; i-- > 0u;) {
        const mesh_vertex_t *v = &vertices[i];
        if (v->group == group && v->pos.x == p.x && v->pos.y == p.y && v->pos.z == p.z)
            return (uint16_t)i;
    }
    if (vertex_count == MAX_VERTICES) {
        scene_ok = 0;
        return no_vertex;
    }
    vertices[vertex_count] = (mesh_vertex_t){.pos = p, .group = (uint8_t)group};
    return (uint16_t)vertex_count++;
}

static void face(unsigned group, const vector_t *points, unsigned count,
                 vector_t outside, material_t material)
{
    if (!scene_ok || face_count == MAX_FACES) {
        scene_ok = 0;
        return;
    }
    vector_t normal = unit(cross(sub(points[1], points[0]), sub(points[2], points[0])));
    if (dot(normal, normal) == 0.0f)
        return;
    if (dot(normal, outside) < 0.0f)
        normal = scale(normal, -1.0f);
    face_t *result = &faces[face_count];
    for (unsigned i = 0; i < count; ++i) {
        result->vertex[i] = vertex_id(group, points[i]);
        if (result->vertex[i] == no_vertex)
            return;
    }
    result->normal = normal;
    result->count = (uint8_t)count;
    result->material = (uint8_t)material;
    result->mark = (uint8_t)(wang(face_count) & 7u);
    ++face_count;
}

static void quad(unsigned group, vector_t a, vector_t b, vector_t c, vector_t d,
                 vector_t outside, material_t material)
{
    const vector_t points[] = {a, b, c, d};
    face(group, points, 4u, outside, material);
}

static void cap(unsigned group, float radius, float z, unsigned sectors,
                int front, material_t material)
{
    const vector_t center = vec(0.0f, 0.0f, z);
    for (unsigned i = 0; i < sectors; ++i) {
        const float a = tau * (float)i / (float)sectors;
        const float b = i + 1u < sectors ? tau * (float)(i + 1u) / (float)sectors : 0.0f;
        const vector_t points[] = {center, radial(a, radius, z), radial(b, radius, z)};
        face(group, points, 3u, vec(0.0f, 0.0f, front ? -1.0f : 1.0f), material);
    }
}

static void ring_strip(unsigned group, float a, float b, ring_point_t p, ring_point_t q,
                       float normal_r, float normal_z, material_t material)
{
    quad(group, radial(a, p.radius, p.z), radial(b, p.radius, p.z),
         radial(b, q.radius, q.z), radial(a, q.radius, q.z),
         radial(a + (b - a) * 0.5f, normal_r, normal_z), material);
}

static void ring_round(unsigned group, ring_point_t p, ring_point_t q,
                       unsigned sectors, float normal_r, float normal_z,
                       material_t material)
{
    for (unsigned i = 0; i < sectors; ++i) {
        const float a = tau * (float)i / (float)sectors;
        const float b = tau * (float)(i + 1u) / (float)sectors;
        ring_strip(group, a, b, p, q, normal_r, normal_z, material);
    }
}


/* A box's edge vectors are half widths. Supplying a negative vector is valid. */
static void box(unsigned group, vector_t center, vector_t a, vector_t b, vector_t c,
                material_t shell, material_t front, material_t back)
{
    const vector_t ac = add(center, a), nc = sub(center, a);
    const vector_t p[] = {
        sub(sub(nc, b), c), sub(sub(ac, b), c), add(sub(ac, c), b), add(sub(nc, c), b),
        add(sub(nc, b), c), add(sub(ac, b), c), add(add(ac, b), c), add(add(nc, b), c)
    };
    quad(group, p[0], p[1], p[2], p[3], scale(c, -1.0f), front);
    quad(group, p[4], p[5], p[6], p[7], c, back);
    quad(group, p[0], p[1], p[5], p[4], scale(b, -1.0f), shell);
    quad(group, p[3], p[2], p[6], p[7], b, shell);
    quad(group, p[0], p[3], p[7], p[4], scale(a, -1.0f), shell);
    quad(group, p[1], p[2], p[6], p[5], a, shell);
}

static void beam(unsigned group, vector_t from, vector_t to, float width, float depth_half,
                 material_t shell, material_t front, material_t back)
{
    const vector_t direction = sub(to, from);
    const vector_t along = scale(direction, 0.5f);
    const vector_t across = scale(unit(cross(direction, vec(0.0f, 0.0f, 1.0f))), width);
    const vector_t vertical = scale(unit(cross(across, direction)), depth_half);
    box(group, scale(add(from, to), 0.5f), along, across, vertical, shell, front, back);
}

static void radial_box(unsigned group, float angle, float radius, float z,
                       float length_half, float width_half, float depth_half,
                       material_t shell, material_t front, material_t back)
{
    const vector_t direction = radial(angle, 1.0f, 0.0f);
    box(group, radial(angle, radius, z),
        scale(direction, length_half), vec(-direction.y * width_half, direction.x * width_half, 0.0f),
        vec(0.0f, 0.0f, depth_half), shell, front, back);
}

static void emitter(unsigned group, vector_t point, material_t material, unsigned intensity)
{
    if (emitter_count < SHOWCASE_SCENE_MAX_LIGHTS) {
        emitters[emitter_count++] = (emitter_t){
            point, (uint8_t)group, (uint8_t)material, (uint8_t)intensity
        };
    }
}

static void make_rotor(void)
{
    for (unsigned i = 0; i < RING_SECTORS; ++i) {
        const float a = tau * (float)i / (float)RING_SECTORS;
        const float b = tau * (float)(i + 1u) / (float)RING_SECTORS;
        ring_strip(ROTOR, a, b, (ring_point_t){7.88f, -0.16f}, (ring_point_t){7.53f, -0.66f},
                   1.0f, -0.65f, i % 6u == 1u ? COPPER : TITANIUM);
        ring_strip(ROTOR, a, b, (ring_point_t){7.53f, -0.66f}, (ring_point_t){6.43f, -0.66f},
                   0.0f, -1.0f, i % 9u == 3u ? CERAMIC : HULL);
        ring_strip(ROTOR, a, b, (ring_point_t){6.43f, -0.66f}, (ring_point_t){6.12f, -0.36f},
                   -1.0f, -0.76f, i % 4u == 0u ? PIN : GUNMETAL);
        ring_strip(ROTOR, a, b, (ring_point_t){6.12f, -0.36f}, (ring_point_t){6.12f, 0.24f},
                   -1.0f, 0.0f, VENT);
        ring_strip(ROTOR, a, b, (ring_point_t){6.12f, 0.24f}, (ring_point_t){6.63f, 0.57f},
                   -1.0f, 0.68f, NAVY);
        ring_strip(ROTOR, a, b, (ring_point_t){6.63f, 0.57f}, (ring_point_t){7.52f, 0.57f},
                   0.0f, 1.0f, i % 6u == 1u ? COPPER : HULL);
        ring_strip(ROTOR, a, b, (ring_point_t){7.52f, 0.57f}, (ring_point_t){7.88f, 0.23f},
                   1.0f, 0.65f, GUNMETAL);
        ring_strip(ROTOR, a, b, (ring_point_t){7.88f, 0.23f}, (ring_point_t){7.88f, -0.16f},
                   1.0f, 0.0f, i % 3u == 0u ? EDGE : SHADOW);

        const float trim_a = a + (b - a) * 0.09f;
        const float trim_b = b - (b - a) * 0.09f;
        ring_strip(ROTOR, trim_a, trim_b, (ring_point_t){6.51f, -0.686f},
                   (ring_point_t){6.65f, -0.686f}, 0.0f, -1.0f,
                   (i % 9u) < 6u ? EMIT_CYAN : EMIT_ORANGE);
        if (i % 3u == 1u) {
            ring_strip(ROTOR, trim_a, trim_b, (ring_point_t){7.32f, -0.687f},
                       (ring_point_t){7.45f, -0.687f}, 0.0f, -1.0f, EMIT_ORANGE);
            radial_box(ROTOR, (a + b) * 0.5f, 7.89f, 0.07f, 0.27f, 0.28f, 0.28f,
                       SHADOW, TITANIUM, PIN);
        }
        if (i % 6u == 1u) {
            const float angle = (a + b) * 0.5f;
            emitter(ROTOR, radial(angle, 7.32f, -0.71f), EMIT_ORANGE, 144u);
        }
    }

    ring_round(ROTOR, (ring_point_t){2.4f, -0.55f}, (ring_point_t){2.97f, -0.14f},
               20u, 1.0f, -0.8f, TITANIUM);
    ring_round(ROTOR, (ring_point_t){2.97f, -0.14f}, (ring_point_t){2.97f, 0.67f},
               20u, 1.0f, 0.0f, NAVY);
    ring_round(ROTOR, (ring_point_t){2.97f, 0.67f}, (ring_point_t){2.41f, 0.88f},
               20u, 1.0f, 0.65f, GUNMETAL);

    for (unsigned i = 0; i < 6u; ++i) {
        const float a = tau * ((float)i + 0.25f) / 6.0f;
        beam(ROTOR, radial(a + 0.08f, 2.59f, -0.11f), radial(a - 0.025f, 6.32f, -0.14f),
             0.17f, 0.22f, NAVY, TITANIUM, GUNMETAL);
        beam(ROTOR, radial(a - 0.235f, 2.75f, 0.15f), radial(a - 0.16f, 6.31f, 0.07f),
             0.10f, 0.14f, GUNMETAL, NAVY, PIN);
        for (unsigned j = 0; j < 3u; ++j) {
            const float r = 3.04f + (float)j * 0.93f;
            const vector_t p = radial(a - 0.20f + 0.014f * (float)j, r, 0.05f);
            const vector_t q = radial(a + 0.05f - 0.02f * (float)j, r + 0.82f, -0.18f);
            beam(ROTOR, p, q, 0.10f, 0.10f, SHADOW, j == 1u ? COPPER : GUNMETAL, NAVY);
        }
        radial_box(ROTOR, a - 0.043f, 5.71f, -0.33f, 0.29f, 0.27f, 0.12f,
                   SHADOW, CERAMIC, TITANIUM);
        radial_box(ROTOR, a - 0.043f, 5.73f, -0.472f, 0.20f, 0.065f, 0.024f,
                   EDGE, EMIT_CYAN, PIN);
    }
}

static void make_core(void)
{
    const unsigned n = 20u;
    ring_round(STATOR, (ring_point_t){2.31f, -0.60f}, (ring_point_t){2.20f, -1.19f},
               n, 1.0f, -0.48f, HULL);
    ring_round(STATOR, (ring_point_t){2.20f, -1.19f}, (ring_point_t){1.92f, -1.86f},
               n, 1.0f, -0.82f, GUNMETAL);
    ring_round(STATOR, (ring_point_t){1.92f, -1.86f}, (ring_point_t){1.65f, -2.11f},
               n, 1.0f, -0.95f, CERAMIC);
    ring_round(STATOR, (ring_point_t){1.65f, -2.11f}, (ring_point_t){1.45f, -2.15f},
               n, 0.0f, -1.0f, EMIT_CYAN);
    ring_round(STATOR, (ring_point_t){1.45f, -2.15f}, (ring_point_t){1.13f, -2.20f},
               n, 0.0f, -1.0f, VENT);
    ring_round(STATOR, (ring_point_t){1.13f, -2.20f}, (ring_point_t){0.94f, -2.45f},
               n, 1.0f, -1.0f, COPPER);
    ring_round(STATOR, (ring_point_t){0.94f, -2.45f}, (ring_point_t){0.68f, -2.58f},
               n, 0.5f, -1.0f, EMIT_ORANGE);
    ring_round(STATOR, (ring_point_t){0.68f, -2.58f}, (ring_point_t){0.29f, -2.66f},
               n, 0.3f, -1.0f, EMIT_IVORY);
    cap(STATOR, 0.29f, -2.66f, n, 1, CERAMIC);

    ring_round(STATOR, (ring_point_t){2.31f, -0.60f}, (ring_point_t){2.41f, 0.95f},
               n, 1.0f, 0.0f, SHADOW);
    ring_round(STATOR, (ring_point_t){2.41f, 0.95f}, (ring_point_t){2.13f, 1.51f},
               n, 1.0f, 1.0f, TITANIUM);
    ring_round(STATOR, (ring_point_t){2.13f, 1.51f}, (ring_point_t){1.02f, 2.12f},
               n, 0.4f, 1.0f, HULL);
    cap(STATOR, 1.02f, 2.12f, n, 0, SHADOW);

    for (unsigned i = 0; i < 8u; ++i) {
        const float a = tau * ((float)i + 0.5f) / 8.0f;
        beam(STATOR, radial(a, 2.30f, -0.72f), radial(a, 1.63f, -2.14f),
             0.087f, 0.088f, VENT, EDGE, GUNMETAL);
    }
    emitter(STATOR, vec(0.0f, 0.0f, -2.69f), EMIT_ORANGE, 245u);
}


static void make_gantries(void)
{
    for (unsigned i = 0; i < 4u; ++i) {
        const float a = tau * ((float)i + 0.08f) / 4.0f;
        beam(STATOR, radial(a - 0.39f, 2.03f, 0.85f), radial(a - 0.15f, 8.42f, 0.97f),
             0.13f, 0.20f, VENT, NAVY, COPPER);
        beam(STATOR, radial(a + 0.23f, 2.28f, 0.82f), radial(a + 0.20f, 8.40f, 0.98f),
             0.16f, 0.17f, SHADOW, NAVY, COPPER);

        for (unsigned j = 0; j < 6u; ++j) {
            const float start = a - 0.23f + (float)j * 0.076f;
            const float end = start + 0.078f;
            const bool accent = i == 1u || i == 3u;
            ring_strip(STATOR, start, end, (ring_point_t){8.24f, 0.25f},
                       (ring_point_t){8.63f, 0.25f}, 0.0f, -1.0f, accent ? COPPER : EDGE);
            ring_strip(STATOR, start, end, (ring_point_t){8.63f, 0.25f},
                       (ring_point_t){8.83f, 0.72f}, 1.0f, -0.65f, GUNMETAL);
            ring_strip(STATOR, start, end, (ring_point_t){8.83f, 0.72f},
                       (ring_point_t){8.83f, 1.12f}, 1.0f, 0.0f, TITANIUM);
            ring_strip(STATOR, start, end, (ring_point_t){8.83f, 1.12f},
                       (ring_point_t){8.24f, 1.12f}, 0.0f, 1.0f, COPPER);
            ring_strip(STATOR, start, end, (ring_point_t){8.24f, 1.12f},
                       (ring_point_t){8.24f, 0.25f}, -1.0f, 0.0f, NAVY);
            if (j % 2u != 0u) {
                ring_strip(STATOR, start + 0.008f, end - 0.008f, (ring_point_t){8.35f, 0.217f},
                           (ring_point_t){8.52f, 0.217f}, 0.0f, -1.0f, EMIT_CYAN);
            }
        }
        radial_box(STATOR, a, 8.64f, 0.84f, 0.68f, 0.35f, 0.51f, NAVY, TITANIUM, COPPER);
        radial_box(STATOR, a, 9.01f, 0.52f, 0.40f, 0.18f, 0.32f, SHADOW, GUNMETAL, CERAMIC);
        radial_box(STATOR, a, 9.16f, 0.16f, 0.12f, 0.065f, 0.043f, PIN, EMIT_CYAN, TITANIUM);
        emitter(STATOR, radial(a, 9.16f, 0.10f), EMIT_CYAN, 173u);

        if (i == 1u || i == 2u) {
            const vector_t lead = radial(a - 0.058f, 8.19f, 1.51f);
            const vector_t tip = radial(a - 0.081f, 9.99f, 1.93f);
            beam(STATOR, lead, tip, 0.044f, 0.064f, SHADOW, EDGE, COPPER);
            beam(STATOR, radial(a - 0.16f, 8.27f, 1.25f), tip,
                 0.037f, 0.038f, NAVY, TITANIUM, COPPER);
            radial_box(STATOR, a + 0.19f, 9.04f, 0.56f, 0.46f, 0.39f, 0.06f,
                       SHADOW, SOLAR, NAVY);
            for (unsigned j = 0; j < 3u; ++j) {
                const float r = 8.76f + 0.23f * (float)j;
                radial_box(STATOR, a + 0.19f, r, 0.486f, 0.018f, 0.33f, 0.012f,
                           GUNMETAL, TITANIUM, NAVY);
            }
        }
    }
}

/* Texture seams reuse the projected position with distinct atlas coordinates. */
static uint16_t texture_corner(uint16_t position, uint8_t uv)
{
    for (unsigned i = position_count; i < vertex_count; ++i) {
        if (vertices[i].position == position && vertices[i].uv == uv)
            return (uint16_t)i;
    }
    if (vertex_count == MAX_VERTICES) {
        scene_ok = 0;
        return no_vertex;
    }
    vertices[vertex_count] = (mesh_vertex_t){.uv = uv, .position = position};
    return (uint16_t)vertex_count++;
}

static void prepare_texture_seams(void)
{
    static const uint8_t uv[] = {0U, 1U, 3U, 2U};
    position_count = vertex_count;
    for (unsigned i = 0; i < face_count && scene_ok; ++i) {
        face_t *face = &faces[i];
        if (face->material != HULL)
            continue;
        for (unsigned j = 1; j < face->count; ++j) {
            face->vertex[j] = texture_corner(face->vertex[j], uv[j]);
            if (face->vertex[j] == no_vertex)
                return;
        }
    }
}

void showcase_scene_init(void)
{
    vertex_count = face_count = emitter_count = 0;
    scene_ok = 1;
    make_metal_atlas();
    make_rotor();
    make_core();
    make_gantries();
    prepare_texture_seams();
}

static vector_t unrotate_z(vector_t v, float cosine, float sine)
{
    return vec(v.x * cosine + v.y * sine, v.y * cosine - v.x * sine, v.z);
}

static view_basis_t basis(float yaw, float tilt, float roll, float distance)
{
    const float yc = cosf(yaw), ys = sinf(yaw);
    const float tc = cosf(tilt), ts = sinf(tilt);
    const float rc = cosf(roll), rs = sinf(roll);
    view_basis_t result = {
        .right = unrotate_z(vec(yc, 0.0f, -ys), rc, rs),
        .up = unrotate_z(vec(ys * ts, tc, yc * ts), rc, rs),
        .forward = unrotate_z(vec(ys * tc, -ts, yc * tc), rc, rs),
        .key = unrotate_z(vec(0.61f, 0.56f, -0.56f), rc, rs),
    };
    result.eye = scale(result.forward, -distance);
    return result;
}

static graphics3d_vertex_t project(vector_t p, const view_basis_t *view,
                                   float cx, float cy, float focal, float distance)
{
    const float camera_z = distance + dot(view->forward, p);
    const float reciprocal = 1.0f / camera_z;
    return (graphics3d_vertex_t){
        .x = (int32_t)((cx + focal * dot(view->right, p) * reciprocal) * 16.0f),
        .y = (int32_t)((cy - focal * dot(view->up, p) * reciprocal) * 16.0f),
        .z = (uint16_t)(65000.0f - 418000.0f * reciprocal),
        .light = 255,
    };
}

static color_t material_light(const face_t *f, const view_basis_t *view)
{
    const color_t base = palette[f->material];
    if (f->material >= EMIT_CYAN)
        return base;
    const float lambert = fmaxf(0.0f, dot(f->normal, view->key));
    const float rim = 1.0f - fabsf(dot(f->normal, view->forward));
    const float specular = rim * rim * (lambert * 14.0f + 8.0f);
    const float brightness = 0.49f + 0.54f * lambert + 0.010f * (float)f->mark;
    return (color_t){
        (uint8_t)fminf(255.0f, (float)base.r * brightness + specular),
        (uint8_t)fminf(255.0f, (float)base.g * brightness + specular * 1.1f + 2.0f),
        (uint8_t)fminf(255.0f, (float)base.b * brightness + specular * 1.45f + 5.0f),
    };
}

static uint32_t collect(const view_basis_t view[GROUP_COUNT], uint32_t width,
                        uint32_t top, uint32_t bottom, graphics3d_rect_t *bound)
{
    uint32_t count = 0;
    int32_t x_min = (int32_t)width, y_min = (int32_t)bottom;
    int32_t x_max = 0, y_max = (int32_t)top;
    const int32_t width_q4 = (int32_t)width * 16, top_q4 = (int32_t)top * 16;
    const int32_t bottom_q4 = (int32_t)bottom * 16;
    for (unsigned i = 0; i < face_count; ++i) {
        const face_t *f = &faces[i];
        const mesh_vertex_t *start = &vertices[f->vertex[0]];
        const view_basis_t *camera = &view[start->group];
        if (dot(f->normal, sub(camera->eye, start->pos)) <= 0.0f)
            continue;
        int32_t left = width_q4, right = 0, upper = bottom_q4, lower = top_q4;
        for (unsigned j = 0; j < f->count; ++j) {
            const graphics3d_vertex_t *p = &projected[f->vertex[j]];
            if (p->x < left) left = p->x;
            if (p->x > right) right = p->x;
            if (p->y < upper) upper = p->y;
            if (p->y > lower) lower = p->y;
        }
        if (right <= 0 || left >= width_q4 || lower <= top_q4 || upper >= bottom_q4)
            continue;

        uint16_t texture = GRAPHICS3D_INDEXED_SOLID;
        uint16_t color;
        if (f->material == HULL) {
            const float lambert = range(dot(f->normal, camera->key), 0.0f, 0.999f);
            texture = (uint16_t)(1u + (unsigned)(lambert * 4.0f));
            color = UINT16_MAX;
        } else {
            const color_t c = material_light(f, camera);
            color = rgb(c.r, c.g, c.b);
        }
        if (count + (uint32_t)f->count - 2u > MAX_TRIANGLES)
            return 0;
        for (unsigned j = 1; j + 1u < f->count; ++j) {
            triangles[count++] = (graphics3d_indexed_triangle_t){
                .vertex = {f->vertex[0], f->vertex[j], f->vertex[j + 1u]},
                .texture_index = texture, .color = color
            };
        }
        if (left / 16 < x_min) x_min = left / 16;
        if (upper / 16 < y_min) y_min = upper / 16;
        if ((right + 15) / 16 > x_max) x_max = (right + 15) / 16;
        if ((lower + 15) / 16 > y_max) y_max = (lower + 15) / 16;
    }
    if (!count)
        return 0;
    if (x_min < 0) x_min = 0;
    if (x_max > (int32_t)width) x_max = (int32_t)width;
    if (y_min < (int32_t)top) y_min = (int32_t)top;
    if (y_max > (int32_t)bottom) y_max = (int32_t)bottom;
    *bound = (graphics3d_rect_t){
        (uint32_t)x_min, (uint32_t)y_min, (uint32_t)(x_max - x_min), (uint32_t)(y_max - y_min)
    };
    return count;
}


static void gather_lights(showcase_scene_lights_t *out, const view_basis_t view[GROUP_COUNT],
                          float cx, float cy, float focal, float distance, float time,
                          const graphics3d_rect_t *bound)
{
    out->count = 0;
    for (unsigned i = 0; i < emitter_count; ++i) {
        const emitter_t *source = &emitters[i];
        const graphics3d_vertex_t p = project(source->point, &view[source->group],
                                               cx, cy, focal, distance);
        const int32_t x = (p.x + 8) / 16, y = (p.y + 8) / 16;
        if (x < (int32_t)bound->x || x >= (int32_t)(bound->x + bound->width) ||
            y < (int32_t)bound->y || y >= (int32_t)(bound->y + bound->height))
            continue;
        const uint16_t sample = depth[(uint32_t)y * SHOWCASE_WIDTH + (uint32_t)x];
        if ((unsigned)p.z > (unsigned)sample + 72u)
            continue;
        const color_t c = palette[source->material];
        const float pulse = 0.82f + 0.18f * sinf(time * 5.0f + (float)i * 1.91f);
        out->items[out->count++] = (showcase_scene_light_t){
            .x = (int16_t)x, .y = (int16_t)y,
            .color565 = rgb(c.r, c.g, c.b), .depth = p.z,
            .intensity = (uint8_t)((float)source->intensity * pulse)
        };
    }
}

int showcase_scene_draw(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t stride,
                        uint32_t frame, int steer, graphics3d_mode_t mode,
                        showcase_scene_stats_t *stats, showcase_scene_lights_t *lights)
{
    if (!scene_ok || !pixels || !stats || !width || !height ||
        width > SHOWCASE_WIDTH || height > SHOWCASE_HEIGHT || stride < width)
        return GRAPHICS3D_INVALID;
    *stats = (showcase_scene_stats_t){0};
    if (lights)
        lights->count = 0;

    const uint32_t start = showcase_now_us();
    const float time = (float)(frame % 1920u) * (tau / 1920.0f);
    const float turn = range((float)steer * 0.0026f, -0.30f, 0.30f);
    const float yaw = 0.46f + 0.37f * sinf(time - 0.28f) + turn;
    const float tilt = 0.54f + 0.29f * cosf(time * 2.0f + 0.71f);
    const float distance = 24.1f - 2.15f * cosf(time * 2.0f - 0.82f);
    const float roll = -0.14f + 0.36f * sinf(time + 0.28f);
    const float center_x = (float)width * (0.5f + 0.032f * sinf(time * 2.0f));
    const float center_y = (float)height * (0.430f + 0.022f * sinf(time + 0.38f));
    const float focal = (float)width * 0.98f;
    const view_basis_t view[GROUP_COUNT] = {
        [ROTOR] = basis(yaw, tilt, roll + 2.0f * time + 0.17f, distance),
        [STATOR] = basis(yaw, tilt, roll - time - 0.21f, distance),
    };
    for (unsigned i = 0; i < position_count; ++i) {
        const mesh_vertex_t *v = &vertices[i];
        projected[i] = project(v->pos, &view[v->group], center_x, center_y, focal, distance);
    }
    const int32_t uv_end = (ATLAS_EDGE - 1) << GRAPHICS3D_TEXEL_BITS;
    for (unsigned i = position_count; i < vertex_count; ++i) {
        const mesh_vertex_t *v = &vertices[i];
        projected[i] = projected[v->position];
        projected[i].u = v->uv & 1U ? uv_end : 0;
        projected[i].v = v->uv & 2U ? uv_end : 0;
    }

    graphics3d_rect_t scissor;
    const uint32_t count = collect(view, width, height * 100u / SHOWCASE_HEIGHT,
                                   height * 670u / SHOWCASE_HEIGHT, &scissor);
    if (!count)
        return GRAPHICS3D_INVALID;
    const graphics3d_target_t target = {
        .color = pixels, .depth = depth,
        .color_count = (size_t)stride * height, .depth_count = SHOWCASE_WIDTH * SHOWCASE_HEIGHT,
        .width = width, .height = height, .color_stride = stride, .depth_stride = SHOWCASE_WIDTH,
    };

    const uint32_t generated = showcase_now_us();
    int rc = graphics3d_clear_depth(&target, &scissor, GRAPHICS3D_DEPTH_FAR);
    if (rc) return rc;
    const graphics3d_indexed_batch_t batch = {
        .vertices = projected, .vertex_count = vertex_count,
        .textures = textures, .texture_count = ATLAS_SHADES,
        .triangles = triangles, .triangle_count = count,
    };
    rc = graphics3d_draw_indexed(&target, &scissor, &batch, mode, &stats->raster);
    if (rc) return rc;
    const uint32_t rastered = showcase_now_us();
    stats->bounds = scissor;
    if (lights)
        gather_lights(lights, view, center_x, center_y, focal, distance, time, &scissor);
    stats->geometry_us = generated - start + showcase_now_us() - rastered;
    stats->raster_us = rastered - generated;
    return GRAPHICS3D_OK;
}
