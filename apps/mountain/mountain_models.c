#include "mountain_models.h"

#include <math.h>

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

static inline uint8_t u8_lerp(uint8_t a, uint8_t b, float t)
{
    float v = (float)a + ((float)b - (float)a) * clampf(t, 0.0f, 1.0f);
    return (uint8_t)clampf(v, 0.0f, 255.0f);
}

typedef struct {
    mtn_vec3_t pos;
    mtn_vec3_t right, up, fwd;
    float scale;
} mtn_basis_t;

static mtn_vec3_t xform(const mtn_basis_t *b, float lx, float ly, float lz)
{
    float sx = lx * b->scale;
    float sy = ly * b->scale;
    float sz = lz * b->scale;
    return (mtn_vec3_t){
        b->pos.x + b->right.x * sx + b->up.x * sy + b->fwd.x * sz,
        b->pos.y + b->right.y * sx + b->up.y * sy + b->fwd.y * sz,
        b->pos.z + b->right.z * sx + b->up.z * sy + b->fwd.z * sz
    };
}

static mtn_basis_t make_basis(mtn_vec3_t pos, mtn_vec3_t up_dir, float yaw, float scale)
{
    float ulen = sqrtf(up_dir.x * up_dir.x + up_dir.y * up_dir.y + up_dir.z * up_dir.z);
    mtn_vec3_t up = (ulen > 1e-5f) ? (mtn_vec3_t){up_dir.x / ulen, up_dir.y / ulen, up_dir.z / ulen}
                                   : (mtn_vec3_t){0.0f, 1.0f, 0.0f};
    mtn_vec3_t ref = (fabsf(up.y) < 0.95f) ? (mtn_vec3_t){0.0f, 1.0f, 0.0f} : (mtn_vec3_t){1.0f, 0.0f, 0.0f};
    mtn_vec3_t r0 = {
        ref.y * up.z - ref.z * up.y,
        ref.z * up.x - ref.x * up.z,
        ref.x * up.y - ref.y * up.x
    };
    float rlen = sqrtf(r0.x * r0.x + r0.y * r0.y + r0.z * r0.z);
    r0.x /= rlen; r0.y /= rlen; r0.z /= rlen;
    mtn_vec3_t f0 = {
        up.y * r0.z - up.z * r0.y,
        up.z * r0.x - up.x * r0.z,
        up.x * r0.y - up.y * r0.x
    };
    float cy = cosf(yaw), sy = sinf(yaw);
    mtn_basis_t b;
    b.pos = pos;
    b.up = up;
    b.right = (mtn_vec3_t){r0.x * cy + f0.x * sy, r0.y * cy + f0.y * sy, r0.z * cy + f0.z * sy};
    b.fwd   = (mtn_vec3_t){f0.x * cy - r0.x * sy, f0.y * cy - r0.y * sy, f0.z * cy - r0.z * sy};
    b.scale = scale;
    return b;
}

static inline void emit_tri(mtn_emit_tri_fn emit, void *ctx, mtn_vec3_t a, mtn_vec3_t b, mtn_vec3_t c,
                            uint8_t r, uint8_t g, uint8_t bl, uint8_t flags)
{
    mtn_tri3d_t t = {a, b, c, r, g, bl, flags};
    emit(ctx, &t);
}

static void emit_quad(mtn_emit_tri_fn emit, void *ctx,
                      mtn_vec3_t p0, mtn_vec3_t p1, mtn_vec3_t p2, mtn_vec3_t p3,
                      uint8_t r, uint8_t g, uint8_t bl, uint8_t em)
{
    emit_tri(emit, ctx, p0, p1, p2, r, g, bl, em);
    emit_tri(emit, ctx, p0, p2, p3, r, g, bl, em);
}

static void emit_box(mtn_emit_tri_fn emit, void *ctx, const mtn_basis_t *b,
                     float x0, float y0, float z0, float x1, float y1, float z1,
                     uint8_t r, uint8_t g, uint8_t bl, uint8_t em)
{
    mtn_vec3_t p000 = xform(b, x0, y0, z0);
    mtn_vec3_t p100 = xform(b, x1, y0, z0);
    mtn_vec3_t p110 = xform(b, x1, y1, z0);
    mtn_vec3_t p010 = xform(b, x0, y1, z0);
    mtn_vec3_t p001 = xform(b, x0, y0, z1);
    mtn_vec3_t p101 = xform(b, x1, y0, z1);
    mtn_vec3_t p111 = xform(b, x1, y1, z1);
    mtn_vec3_t p011 = xform(b, x0, y1, z1);

    /* The local basis is reflected. Reverse the box faces so their lit
       normals point outwards, and close the floor for low camera angles. */
    em |= MTN_CLOSED_FACE;
    emit_quad(emit, ctx, p010, p110, p111, p011, r, g, bl, em);
    emit_quad(emit, ctx, p001, p011, p111, p101, r, g, bl, em);
    emit_quad(emit, ctx, p100, p110, p010, p000, r, g, bl, em);
    emit_quad(emit, ctx, p101, p111, p110, p100, r, g, bl, em);
    emit_quad(emit, ctx, p000, p010, p011, p001, r, g, bl, em);
    emit_quad(emit, ctx, p000, p001, p101, p100, r, g, bl, em);
}

/* Precomputed unit trig for 6-sided and 8-sided sculpted prisms/frustums */
static const float k_cos6[6] = {1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f};
static const float k_sin6[6] = {0.0f, 0.866025f, 0.866025f, 0.0f, -0.866025f, -0.866025f};
static const float k_cos8[8] = {1.0f, 0.707107f, 0.0f, -0.707107f, -1.0f, -0.707107f, 0.0f, 0.707107f};
static const float k_sin8[8] = {0.0f, 0.707107f, 1.0f, 0.707107f, 0.0f, -0.707107f, -1.0f, -0.707107f};

/* Sculpted N-sided frustum / cone (sides = 6 or 8) */
static void emit_frustum(mtn_emit_tri_fn emit, void *ctx, const mtn_basis_t *b,
                         int sides, float cx, float cz, float y0, float y1,
                         float r0, float r1, bool cap_top,
                         uint8_t r, uint8_t g, uint8_t bl, uint8_t em)
{
    const float *cs = (sides == 8) ? k_cos8 : k_cos6;
    const float *sn = (sides == 8) ? k_sin8 : k_sin6;
    mtn_vec3_t bot[8], top[8];
    for (int i = 0; i < sides; ++i) {
        bot[i] = xform(b, cx + cs[i] * r0, y0, cz + sn[i] * r0);
        if (r1 > 0.001f)
            top[i] = xform(b, cx + cs[i] * r1, y1, cz + sn[i] * r1);
    }
    if (r1 <= 0.001f) {
        mtn_vec3_t tip = xform(b, cx, y1, cz);
        for (int i = 0; i < sides; ++i) {
            int j = (i + 1) % sides;
            emit_tri(emit, ctx, bot[i], bot[j], tip, r, g, bl, em);
        }
        return;
    }
    for (int i = 0; i < sides; ++i) {
        int j = (i + 1) % sides;
        emit_quad(emit, ctx, bot[i], bot[j], top[j], top[i], r, g, bl, em);
    }
    if (cap_top) {
        mtn_vec3_t center = xform(b, cx, y1, cz);
        for (int i = 0; i < sides; ++i) {
            int j = (i + 1) % sides;
            emit_tri(emit, ctx, top[i], top[j], center, r, g, bl, em);
        }
    }
}

/* A rounded shoulder and flatter base keep clouds and foliage legible at close range. */
static void emit_ovoid6(mtn_emit_tri_fn emit, void *ctx, const mtn_basis_t *b,
                        float cx, float cy, float cz, float rx, float ry, float rz,
                        uint8_t rt, uint8_t gt, uint8_t bt,
                        uint8_t rb, uint8_t gb, uint8_t bb, uint8_t em)
{
    em |= MTN_CLOSED_FACE;
    mtn_vec3_t top = xform(b, cx, cy + ry, cz);
    mtn_vec3_t bot = xform(b, cx, cy - ry, cz);
    mtn_vec3_t ring[6], shoulder[6];
    for (int i = 0; i < 6; ++i) {
        ring[i] = xform(b, cx + k_cos6[i] * rx, cy - 0.16f * ry, cz + k_sin6[i] * rz);
        shoulder[i] =
            xform(b, cx + 0.72f * k_cos6[i] * rx, cy + 0.64f * ry, cz + 0.72f * k_sin6[i] * rz);
    }
    for (int i = 0; i < 6; ++i) {
        int j = (i + 1) % 6;
        emit_tri(emit, ctx, shoulder[i], shoulder[j], top, rt, gt, bt, em);
        emit_quad(emit, ctx, ring[i], ring[j], shoulder[j], shoulder[i], (rt * 3 + rb) / 4,
                  (gt * 3 + gb) / 4, (bt * 3 + bb) / 4, em);
        emit_tri(emit, ctx, ring[j], ring[i], bot, rb, gb, bb, em);
    }
}

static void emit_pyramid4(mtn_emit_tri_fn emit, void *ctx, const mtn_basis_t *b,
                          float y0, float y1, float rad, float sway_x,
                          uint8_t r, uint8_t g, uint8_t bl, uint8_t em)
{
    mtn_vec3_t tip = xform(b, sway_x, y1, 0.0f);
    mtn_vec3_t v0 = xform(b,  rad, y0,  0.0f);
    mtn_vec3_t v1 = xform(b,  0.0f, y0,  rad);
    mtn_vec3_t v2 = xform(b, -rad, y0,  0.0f);
    mtn_vec3_t v3 = xform(b,  0.0f, y0, -rad);
    emit_tri(emit, ctx, v0, v1, tip, r, g, bl, em);
    emit_tri(emit, ctx, v1, v2, tip, r, g, bl, em);
    emit_tri(emit, ctx, v2, v3, tip, r, g, bl, em);
    emit_tri(emit, ctx, v3, v0, tip, r, g, bl, em);
}

static void emit_octahedron(mtn_emit_tri_fn emit, void *ctx, const mtn_basis_t *b,
                            float cx, float cy, float cz, float rx, float ry, float rz,
                            uint8_t r, uint8_t g, uint8_t bl, uint8_t em)
{
    em |= MTN_CLOSED_FACE;
    mtn_vec3_t top = xform(b, cx, cy + ry, cz);
    mtn_vec3_t bot = xform(b, cx, cy - ry, cz);
    mtn_vec3_t v0 = xform(b, cx + rx, cy, cz);
    mtn_vec3_t v1 = xform(b, cx, cy, cz + rz);
    mtn_vec3_t v2 = xform(b, cx - rx, cy, cz);
    mtn_vec3_t v3 = xform(b, cx, cy, cz - rz);
    emit_tri(emit, ctx, v0, v1, top, r, g, bl, em);
    emit_tri(emit, ctx, v1, v2, top, r, g, bl, em);
    emit_tri(emit, ctx, v2, v3, top, r, g, bl, em);
    emit_tri(emit, ctx, v3, v0, top, r, g, bl, em);
    emit_tri(emit, ctx, v1, v0, bot, r, g, bl, em);
    emit_tri(emit, ctx, v2, v1, bot, r, g, bl, em);
    emit_tri(emit, ctx, v3, v2, bot, r, g, bl, em);
    emit_tri(emit, ctx, v0, v3, bot, r, g, bl, em);
}

/* =========================================================================
 * Flora, Boulders, & Volumetric Dual-Tone Low-Poly Clouds
 * ========================================================================= */
void mountain_model_tree(const mtn_tree_t *tree, float season_time, float snow_cover,
                         float wind_phase, mtn_emit_tri_fn emit, void *ctx)
{
    if (tree->state == 0U || tree->scale < 0.025f) return;

    mtn_vec3_t up = {tree->nx * 0.14f, 1.0f, tree->nz * 0.14f};
    mtn_basis_t b = make_basis((mtn_vec3_t){tree->x, tree->y - 0.05f, tree->z},
                               up, (float)tree->tint * 0.06f, tree->scale);
    float sway = sinf(wind_phase * 1.8f + (float)tree->tint * 0.22f) * 0.07f;

    /* Solid 3D trunk */
    mtn_vec3_t t0 = xform(&b, -0.11f, 0.0f, 0.0f);
    mtn_vec3_t t1 = xform(&b,  0.11f, 0.0f, 0.0f);
    mtn_vec3_t t2 = xform(&b,  sway * 0.4f, 1.25f, 0.0f);
    mtn_vec3_t t3 = xform(&b,  0.0f, 0.0f, -0.11f);
    mtn_vec3_t t4 = xform(&b,  0.0f, 0.0f,  0.11f);
    emit_tri(emit, ctx, t0, t1, t2, 108, 74, 52, 0);
    emit_tri(emit, ctx, t3, t4, t2, 96, 66, 46, 0);

    if (tree->kind == 2U) {
        /* Windswept birch: a pale fork below two offset crowns. */
        uint8_t autumn = (uint8_t)(165.0f * clampf(1.0f - fabsf(season_time - 2.3f), 0.0f, 1.0f));
        uint8_t r = u8_lerp(76 + autumn, 211, snow_cover);
        uint8_t g = u8_lerp(148 + (tree->tint & 15U), 217, snow_cover);
        uint8_t bl = u8_lerp(76, 224, snow_cover);
        emit_frustum(emit, ctx, &b, 6, 0, 0, 0, 1.38f, 0.105f, 0.055f, false, 196, 183, 149, 0);
        emit_ovoid6(emit, ctx, &b, 0.21f + sway, 1.62f, 0, 0.41f, 0.73f, 0.37f, r, g, bl, r * 3 / 4,
                    g * 3 / 4, bl * 3 / 4, 0);
        emit_octahedron(emit, ctx, &b, sway - 0.24f, 1.18f, 0.16f, 0.36f, 0.44f, 0.32f, r, g, bl,
                        0);
    } else if (tree->kind == 0U) {
        uint8_t fr = (uint8_t)(34 + (tree->tint & 15U));
        uint8_t fg = (uint8_t)(98 + ((tree->tint >> 3) & 27U));
        uint8_t fb = (uint8_t)(60 + ((tree->tint >> 5) & 15U));
        float frost = clampf(snow_cover * 0.88f, 0.0f, 0.88f);
        uint8_t r1 = u8_lerp(fr, 224, frost * 0.40f);
        uint8_t g1 = u8_lerp(fg, 234, frost * 0.40f);
        uint8_t b1 = u8_lerp(fb, 246, frost * 0.40f);
        uint8_t r2 = u8_lerp(fr, 236, frost * 0.72f);
        uint8_t g2 = u8_lerp(fg, 242, frost * 0.72f);
        uint8_t b2 = u8_lerp(fb, 252, frost * 0.72f);
        uint8_t r3 = u8_lerp(fr, 246, frost * 0.95f);
        uint8_t g3 = u8_lerp(fg, 250, frost * 0.95f);
        uint8_t b3 = u8_lerp(fb, 255, frost * 0.95f);
        emit_pyramid4(emit, ctx, &b, 0.42f, 1.38f, 0.68f, sway * 0.5f, r1, g1, b1, 0);
        emit_pyramid4(emit, ctx, &b, 0.92f, 1.92f, 0.52f, sway * 0.8f, r2, g2, b2, 0);
        emit_pyramid4(emit, ctx, &b, 1.42f, 2.42f, 0.34f, sway,        r3, g3, b3, 0);
    } else {
        static const uint8_t sr[4] = {144, 66, 222, 198};
        static const uint8_t sg[4] = {200, 158, 118, 208};
        static const uint8_t sb[4] = {116, 70,  48, 220};
        int s0 = ((int)season_time) & 3;
        int s1 = (s0 + 1) & 3;
        float ft = season_time - floorf(season_time);
        uint8_t cr = u8_lerp(sr[s0], sr[s1], ft);
        uint8_t cg = u8_lerp(sg[s0], sg[s1], ft);
        uint8_t cb = u8_lerp(sb[s0], sb[s1], ft);
        if (s0 == MTN_SEASON_SPRING && (tree->tint & 3U) == 0U) {
            cr = u8_lerp(240, cr, ft);
            cg = u8_lerp(172, cg, ft);
            cb = u8_lerp(194, cb, ft);
        }
        if (s0 == MTN_SEASON_AUTUMN && (tree->tint & 1U)) {
            cr = (uint8_t)clampf((float)cr + 24.0f, 0.0f, 255.0f);
            cg = (uint8_t)clampf((float)cg - 42.0f, 0.0f, 255.0f);
        }
        float frost = clampf(snow_cover * 0.78f, 0.0f, 0.78f);
        cr = u8_lerp(cr, 234, frost);
        cg = u8_lerp(cg, 240, frost);
        cb = u8_lerp(cb, 250, frost);
        emit_octahedron(emit, ctx, &b, sway, 1.32f, 0.0f, 0.64f, 0.68f, 0.64f, cr, cg, cb, 0);
        emit_octahedron(emit, ctx, &b, sway + 0.30f, 1.08f, 0.22f, 0.42f, 0.44f, 0.42f, cr, cg, cb, 0);
    }
}

void mountain_model_rock(const mtn_rock_t *rock, float snow_cover,
                         mtn_emit_tri_fn emit, void *ctx)
{
    if (!rock->active) return;
    mtn_basis_t b = make_basis((mtn_vec3_t){rock->x, rock->y - 0.03f, rock->z},
                               (mtn_vec3_t){rock->nx, rock->ny, rock->nz},
                               rock->yaw, rock->scale);
    uint8_t base = (uint8_t)(112 + (rock->tint & 31U));
    float frost = clampf(snow_cover * 0.65f, 0.0f, 0.65f);
    uint8_t r = u8_lerp(base, 232, frost);
    uint8_t g = u8_lerp(base, 238, frost);
    uint8_t bl = u8_lerp((uint8_t)(base + 8U), 248, frost);
    emit_octahedron(emit, ctx, &b, 0.0f, 0.22f, 0.0f, 0.95f, 0.52f, 0.78f, r, g, bl, 0);
}

void mountain_model_cloud(const mtn_cloud_t *cloud, float darkness, float sun_r,
                          float sun_g, float sun_b, mtn_emit_tri_fn emit, void *ctx)
{
    mtn_vec3_t pos = {
        cosf(cloud->angle) * cloud->radius,
        cloud->height,
        sinf(cloud->angle) * cloud->radius
    };
    mtn_basis_t b = make_basis(pos, (mtn_vec3_t){0.0f, 1.0f, 0.0f}, -cloud->angle, cloud->scale);
    float bright = clampf(1.0f - darkness * 0.48f, 0.36f, 1.0f);
    /* Warm sunlit cloud crown + cool lavender/slate shadowed underside */
    uint8_t rt = (uint8_t)clampf(250.0f * bright * sun_r, 48.0f, 255.0f);
    uint8_t gt = (uint8_t)clampf(248.0f * bright * sun_g, 52.0f, 255.0f);
    uint8_t bt = (uint8_t)clampf(255.0f * bright * sun_b, 64.0f, 255.0f);
    uint8_t rb = (uint8_t)clampf((float)rt * 0.74f, 32.0f, 255.0f);
    uint8_t gb = (uint8_t)clampf((float)gt * 0.76f, 36.0f, 255.0f);
    uint8_t bb = (uint8_t)clampf((float)bt * 0.86f, 48.0f, 255.0f);

    emit_ovoid6(emit, ctx, &b,  0.00f,  0.10f,  0.00f, 1.05f, 0.52f, 0.74f, rt, gt, bt, rb, gb, bb, 0);
    emit_ovoid6(emit, ctx, &b, -0.82f, -0.06f,  0.12f, 0.74f, 0.38f, 0.58f, rt, gt, bt, rb, gb, bb, 0);
    emit_ovoid6(emit, ctx, &b,  0.80f, -0.04f, -0.10f, 0.78f, 0.40f, 0.60f, rt, gt, bt, rb, gb, bb, 0);
    if (cloud->puffs > 3U) {
        emit_ovoid6(emit, ctx, &b, 0.16f, 0.28f, -0.16f, 0.62f, 0.38f, 0.52f, rt, gt, bt, rb, gb, bb, 0);
    }
}

/* =========================================================================
 * High-Detail Sculpted Low-Poly Artefacts (All 14 Models Upgraded!)
 * ========================================================================= */
static void emit_wheel_x(mtn_emit_tri_fn emit, void *ctx, const mtn_basis_t *b,
                         float cx, float cy, float cz, float rad, float width)
{
    /* 6-sided tire + silver hubcap oriented along Z axle */
    mtn_vec3_t l[6], r[6];
    float z0 = cz - width * 0.5f, z1 = cz + width * 0.5f;
    for (int i = 0; i < 6; ++i) {
        float x = cx + k_cos6[i] * rad;
        float y = cy + k_sin6[i] * rad;
        l[i] = xform(b, x, y, z0);
        r[i] = xform(b, x, y, z1);
    }
    mtn_vec3_t cl = xform(b, cx, cy, z0 - 0.02f);
    mtn_vec3_t cr = xform(b, cx, cy, z1 + 0.02f);
    for (int i = 0; i < 6; ++i) {
        int j = (i + 1) % 6;
        emit_quad(emit, ctx, l[i], r[i], r[j], l[j], 36, 38, 44, 0);
        emit_tri(emit, ctx, l[j], l[i], cl, 182, 188, 198, 0);
        emit_tri(emit, ctx, r[i], r[j], cr, 182, 188, 198, 0);
    }
}

void mountain_model_artefact(const mtn_artefact_t *art, float time_s, float night_amt,
                             mtn_emit_tri_fn emit, void *ctx)
{
    if (!art->active) return;

    /* Smoothly settle falling tumble into exact surface normal orientation over final 25% of fall */
    mtn_vec3_t land_up = {art->nx * 0.60f, art->ny * 0.60f + 0.40f, art->nz * 0.60f};
    mtn_vec3_t up = land_up;
    if (art->falling) {
        float settle = clampf((art->fall_t - 0.72f) * (1.0f / 0.28f), 0.0f, 1.0f);
        mtn_vec3_t tumble = {sinf(art->yaw * 0.7f) * 0.6f, 1.0f, cosf(art->yaw * 0.5f) * 0.6f};
        up = (mtn_vec3_t){
            lerpf(tumble.x, land_up.x, settle),
            lerpf(tumble.y, land_up.y, settle),
            lerpf(tumble.z, land_up.z, settle)
        };
    }
    mtn_basis_t b = make_basis((mtn_vec3_t){art->x, art->y, art->z}, up, art->yaw, art->scale);

    switch ((mountain_artefact_kind_t)art->kind) {
        case MTN_ART_CAR: {
            /* High-detail vintage red sedan: body, sloped greenhouse, chrome bumpers, 4 wheels, lights */
            emit_box(emit, ctx, &b, -0.96f, 0.18f, -0.46f,  0.96f, 0.52f, 0.46f, 224, 58, 52, 0);
            /* Sloped cabin greenhouse (tapered roof) */
            mtn_vec3_t b00 = xform(&b, -0.56f, 0.52f, -0.40f), b10 = xform(&b,  0.46f, 0.52f, -0.40f);
            mtn_vec3_t b11 = xform(&b,  0.46f, 0.52f,  0.40f), b01 = xform(&b, -0.56f, 0.52f,  0.40f);
            mtn_vec3_t t00 = xform(&b, -0.38f, 0.90f, -0.34f), t10 = xform(&b,  0.22f, 0.90f, -0.34f);
            mtn_vec3_t t11 = xform(&b,  0.22f, 0.90f,  0.34f), t01 = xform(&b, -0.38f, 0.90f,  0.34f);
            emit_quad(emit, ctx, t00, t01, t11, t10, 232, 74, 66, 0);   /* Red roof */
            emit_quad(emit, ctx, b10, b11, t11, t10, 168, 218, 242, 0); /* Sloped windshield */
            emit_quad(emit, ctx, b01, b00, t00, t01, 154, 206, 232, 0); /* Rear glass */
            emit_quad(emit, ctx, b00, b10, t10, t00, 162, 212, 238, 0); /* Left glass */
            emit_quad(emit, ctx, b11, b01, t01, t11, 162, 212, 238, 0); /* Right glass */
            /* Chrome bumpers */
            emit_box(emit, ctx, &b,  0.94f, 0.16f, -0.48f,  1.04f, 0.28f, 0.48f, 216, 222, 232, 0);
            emit_box(emit, ctx, &b, -1.04f, 0.16f, -0.48f, -0.94f, 0.28f, 0.48f, 216, 222, 232, 0);
            /* Headlights & taillights */
            uint8_t hl_em = night_amt > 0.25f ? 1U : 0U;
            emit_box(emit, ctx, &b,  0.94f, 0.30f, -0.38f,  1.00f, 0.44f, -0.20f, 255, 244, 160, hl_em);
            emit_box(emit, ctx, &b,  0.94f, 0.30f,  0.20f,  1.00f, 0.44f,  0.38f, 255, 244, 160, hl_em);
            emit_box(emit, ctx, &b, -1.00f, 0.30f, -0.38f, -0.94f, 0.42f, -0.20f, 240, 48, 42, hl_em);
            emit_box(emit, ctx, &b, -1.00f, 0.30f,  0.20f, -0.94f, 0.42f,  0.38f, 240, 48, 42, hl_em);
            /* 4 hexagonal wheels with silver rims */
            emit_wheel_x(emit, ctx, &b,  0.58f, 0.18f, -0.46f, 0.22f, 0.14f);
            emit_wheel_x(emit, ctx, &b,  0.58f, 0.18f,  0.46f, 0.22f, 0.14f);
            emit_wheel_x(emit, ctx, &b, -0.58f, 0.18f, -0.46f, 0.22f, 0.14f);
            emit_wheel_x(emit, ctx, &b, -0.58f, 0.18f,  0.46f, 0.22f, 0.14f);
            break;
        }

        case MTN_ART_PIANO: {
            /* Concert grand piano: curved body, open angled lid + brass prop, golden strings, keys, 3 legs */
            emit_box(emit, ctx, &b, -0.68f, 0.44f, -0.20f,  0.68f, 0.78f,  0.48f, 52, 38, 38, 0);
            emit_box(emit, ctx, &b, -0.62f, 0.44f, -0.78f,  0.24f, 0.78f, -0.18f, 52, 38, 38, 0);
            /* Gleaming golden soundboard & harp */
            emit_box(emit, ctx, &b, -0.54f, 0.76f, -0.66f,  0.52f, 0.82f,  0.34f, 224, 184, 78, 0);
            /* Open angled lid hinged on left side (-X) */
            mtn_vec3_t l0 = xform(&b, -0.66f, 0.80f, -0.74f), l1 = xform(&b, -0.66f, 0.80f, 0.44f);
            mtn_vec3_t l2 = xform(&b,  0.48f, 1.38f,  0.44f), l3 = xform(&b,  0.18f, 1.32f, -0.74f);
            emit_quad(emit, ctx, l0, l1, l2, l3, 62, 46, 46, 0);
            emit_quad(emit, ctx, l1, l0, l3, l2, 74, 54, 52, 0);
            /* Brass lid prop stick */
            emit_box(emit, ctx, &b, 0.36f, 0.78f, 0.18f, 0.44f, 1.30f, 0.26f, 232, 198, 96, 0);
            /* Ivory keyboard + black sharps strip */
            emit_box(emit, ctx, &b, -0.62f, 0.42f, 0.46f, 0.62f, 0.56f, 0.76f, 248, 246, 238, 0);
            emit_box(emit, ctx, &b, -0.54f, 0.55f, 0.48f, 0.54f, 0.61f, 0.62f, 34, 34, 40, 0);
            /* 3 tapered legs + pedal lyre */
            emit_frustum(emit, ctx, &b, 6, -0.52f,  0.46f, 0.0f, 0.44f, 0.06f, 0.09f, false, 44, 34, 34, 0);
            emit_frustum(emit, ctx, &b, 6,  0.52f,  0.46f, 0.0f, 0.44f, 0.06f, 0.09f, false, 44, 34, 34, 0);
            emit_frustum(emit, ctx, &b, 6, -0.22f, -0.62f, 0.0f, 0.44f, 0.06f, 0.09f, false, 44, 34, 34, 0);
            emit_box(emit, ctx, &b, -0.14f, 0.04f, 0.24f, 0.14f, 0.12f, 0.36f, 224, 188, 86, 0);
            break;
        }

        case MTN_ART_CAMPFIRE: {
            /* Stone ring + 3 crossed logs + 3-layer dancing flame */
            for (int i = 0; i < 6; ++i) {
                emit_octahedron(emit, ctx, &b, k_cos6[i] * 0.66f, 0.08f, k_sin6[i] * 0.66f,
                                0.18f, 0.12f, 0.16f, 128, 130, 138, 0);
            }
            emit_box(emit, ctx, &b, -0.56f, 0.04f, -0.12f, 0.56f, 0.22f, 0.12f, 118, 72, 42, 0);
            emit_box(emit, ctx, &b, -0.12f, 0.06f, -0.56f, 0.12f, 0.24f, 0.56f, 102, 60, 34, 0);
            float f1 = 0.85f + 0.28f * sinf(time_s * 11.0f + art->yaw);
            float f2 = 0.88f + 0.24f * cosf(time_s * 14.0f + art->yaw);
            emit_pyramid4(emit, ctx, &b, 0.14f, 0.18f + 1.12f * f1, 0.42f, 0.10f * sinf(time_s * 9.0f), 245, 92, 22, 1);
            emit_pyramid4(emit, ctx, &b, 0.16f, 0.20f + 0.84f * f2, 0.28f, -0.08f * cosf(time_s * 12.0f), 255, 168, 36, 1);
            emit_pyramid4(emit, ctx, &b, 0.18f, 0.22f + 0.52f * f1, 0.16f, 0.05f * sinf(time_s * 16.0f), 255, 246, 170, 1);
            break;
        }

        case MTN_ART_CABIN: {
            /* Stone base, log walls, gabled overhanging red roof, stone chimney, door & framed glowing windows */
            emit_box(emit, ctx, &b, -0.72f, 0.00f, -0.58f, 0.72f, 0.14f, 0.58f, 126, 128, 136, 0);
            emit_box(emit, ctx, &b, -0.64f, 0.14f, -0.52f, 0.64f, 0.80f, 0.52f, 178, 126, 82, 0);
            /* Gabled roof with overhanging eaves */
            mtn_vec3_t rfl = xform(&b, -0.78f, 0.74f,  0.64f), rfr = xform(&b,  0.78f, 0.74f,  0.64f);
            mtn_vec3_t rbl = xform(&b, -0.78f, 0.74f, -0.64f), rbr = xform(&b,  0.78f, 0.74f, -0.64f);
            mtn_vec3_t peak_l = xform(&b, -0.78f, 1.38f, 0.0f), peak_r = xform(&b, 0.78f, 1.38f, 0.0f);
            emit_quad(emit, ctx, rfl, rfr, peak_r, peak_l, 192, 56, 48, 0); /* Front roof slope */
            emit_quad(emit, ctx, rbr, rbl, peak_l, peak_r, 174, 48, 42, 0); /* Back roof slope */
            /* Gable end triangles */
            emit_tri(emit, ctx, xform(&b, -0.64f, 0.80f,  0.52f), xform(&b, -0.64f, 0.80f, -0.52f), xform(&b, -0.64f, 1.34f, 0.0f), 162, 114, 74, 0);
            emit_tri(emit, ctx, xform(&b,  0.64f, 0.80f, -0.52f), xform(&b,  0.64f, 0.80f,  0.52f), xform(&b,  0.64f, 1.34f, 0.0f), 162, 114, 74, 0);
            /* Stone chimney + cap */
            emit_box(emit, ctx, &b, 0.24f, 0.92f, -0.34f, 0.48f, 1.56f, -0.10f, 134, 136, 144, 0);
            emit_box(emit, ctx, &b, 0.20f, 1.54f, -0.38f, 0.52f, 1.64f, -0.06f, 108, 110, 118, 0);
            /* Front door + warm glowing framed windows */
            emit_box(emit, ctx, &b, -0.46f, 0.14f, 0.48f, -0.14f, 0.62f, 0.56f, 116, 74, 44, 0);
            uint8_t em = night_amt > 0.28f ? 1U : 0U;
            uint8_t wr = em ? 255 : 162, wg = em ? 218 : 210, wb = em ? 98 : 236;
            emit_box(emit, ctx, &b,  0.04f, 0.30f, 0.48f, 0.48f, 0.64f, 0.56f, wr, wg, wb, em);
            emit_box(emit, ctx, &b, -0.34f, 0.30f, -0.56f, 0.34f, 0.64f, -0.48f, wr, wg, wb, em);
            break;
        }

        case MTN_ART_TEACUP: {
            /* 8-sided porcelain saucer, fluted tapered cup, arched handle, amber tea */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.00f, 0.10f, 0.66f, 0.78f, true, 236, 232, 224, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.10f, 0.82f, 0.40f, 0.56f, false, 246, 242, 234, 0);
            /* Gold rim stripe */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.78f, 0.84f, 0.55f, 0.57f, false, 226, 192, 92, 0);
            /* Warm tea liquid disk */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.72f, 0.76f, 0.48f, 0.50f, true, 148, 88, 44, 0);
            /* Arched handle */
            emit_box(emit, ctx, &b, 0.48f, 0.62f, -0.08f, 0.78f, 0.74f, 0.08f, 238, 234, 224, 0);
            emit_box(emit, ctx, &b, 0.68f, 0.28f, -0.08f, 0.80f, 0.64f, 0.08f, 238, 234, 224, 0);
            emit_box(emit, ctx, &b, 0.44f, 0.24f, -0.08f, 0.74f, 0.34f, 0.08f, 238, 234, 224, 0);
            break;
        }

        case MTN_ART_ROCKET: {
            /* 8-sided retro rocket ship: thruster, white/red fuselage, nose spire, 4 fins, blue porthole */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.00f, 0.24f, 0.24f, 0.18f, false, 68, 72, 82, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.22f, 0.96f, 0.34f, 0.32f, false, 238, 240, 246, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.96f, 1.32f, 0.32f, 0.20f, false, 226, 58, 50, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.32f, 1.88f, 0.20f, 0.00f, false, 226, 58, 50, 0);
            emit_frustum(emit, ctx, &b, 6, 0.0f, 0.0f, 1.82f, 2.24f, 0.03f, 0.00f, false, 220, 226, 236, 0);
            /* 4 swept aerodynamic fins */
            for (int i = 0; i < 4; ++i) {
                float ca = (i == 0) ? 1.0f : (i == 2 ? -1.0f : 0.0f);
                float sa = (i == 1) ? 1.0f : (i == 3 ? -1.0f : 0.0f);
                mtn_vec3_t f0 = xform(&b, ca * 0.28f, 0.70f, sa * 0.28f);
                mtn_vec3_t f1 = xform(&b, ca * 0.68f, 0.04f, sa * 0.68f);
                mtn_vec3_t f2 = xform(&b, ca * 0.30f, 0.18f, sa * 0.30f);
                emit_tri(emit, ctx, f0, f1, f2, 218, 52, 46, 0);
                emit_tri(emit, ctx, f0, f2, f1, 200, 44, 40, 0);
            }
            /* Glowing cyan porthole */
            emit_box(emit, ctx, &b, -0.14f, 0.66f, 0.28f, 0.14f, 0.92f, 0.38f, 118, 218, 248, night_amt > 0.3f ? 1U : 0U);
            break;
        }

        case MTN_ART_LIGHTHOUSE: {
            /* 8-sided tapered striped lighthouse + iron gallery + glass lantern + pulsing beacon + cap */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.00f, 0.22f, 0.44f, 0.40f, true, 124, 128, 138, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.22f, 0.66f, 0.36f, 0.32f, false, 246, 246, 250, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.66f, 1.06f, 0.32f, 0.28f, false, 224, 54, 48, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.06f, 1.42f, 0.28f, 0.24f, false, 246, 246, 250, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.42f, 1.52f, 0.36f, 0.36f, true, 54, 58, 68, 0);
            float pulse = 0.72f + 0.28f * sinf(time_s * 3.6f + art->yaw);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.52f, 1.84f, 0.20f, 0.20f, false,
                         (uint8_t)(255.0f * pulse), (uint8_t)(238.0f * pulse), 130, 1);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.84f, 2.18f, 0.26f, 0.00f, false, 214, 50, 46, 0);
            break;
        }

        case MTN_ART_CHAIR: {
            /* Wooden armchair: 4 legs, seat, armrests, 3-slat backrest */
            emit_box(emit, ctx, &b, -0.38f, 0.44f, -0.36f,  0.38f, 0.54f,  0.36f, 188, 134, 78, 0);
            emit_box(emit, ctx, &b, -0.36f, 0.00f, -0.34f, -0.26f, 0.44f, -0.24f, 150, 98, 54, 0);
            emit_box(emit, ctx, &b,  0.26f, 0.00f, -0.34f,  0.36f, 0.44f, -0.24f, 150, 98, 54, 0);
            emit_box(emit, ctx, &b, -0.36f, 0.00f,  0.24f, -0.26f, 0.44f,  0.34f, 150, 98, 54, 0);
            emit_box(emit, ctx, &b,  0.26f, 0.00f,  0.24f,  0.36f, 0.44f,  0.34f, 150, 98, 54, 0);
            /* Backrest posts + slats */
            emit_box(emit, ctx, &b, -0.36f, 0.54f, -0.34f, -0.26f, 1.24f, -0.24f, 166, 112, 62, 0);
            emit_box(emit, ctx, &b,  0.26f, 0.54f, -0.34f,  0.36f, 1.24f, -0.24f, 166, 112, 62, 0);
            emit_box(emit, ctx, &b, -0.34f, 0.72f, -0.32f,  0.34f, 0.84f, -0.24f, 184, 128, 74, 0);
            emit_box(emit, ctx, &b, -0.34f, 0.96f, -0.32f,  0.34f, 1.18f, -0.24f, 184, 128, 74, 0);
            /* Armrests */
            emit_box(emit, ctx, &b, -0.40f, 0.68f, -0.30f, -0.28f, 0.76f,  0.32f, 178, 122, 70, 0);
            emit_box(emit, ctx, &b,  0.28f, 0.68f, -0.30f,  0.40f, 0.76f,  0.32f, 178, 122, 70, 0);
            break;
        }

        case MTN_ART_AIRPLANE: {
            /* Vintage double-wing biplane with wing struts, tail, landing wheels & spinning propeller! */
            emit_box(emit, ctx, &b, -0.20f, 0.24f, -0.92f, 0.20f, 0.54f,  0.86f, 240, 198, 54, 0);
            emit_box(emit, ctx, &b, -0.14f, 0.30f,  0.86f, 0.14f, 0.48f,  1.02f, 212, 58, 50, 0);
            /* Lower & Upper biplane wings */
            emit_box(emit, ctx, &b, -1.16f, 0.26f, -0.16f, 1.16f, 0.34f,  0.26f, 246, 242, 228, 0);
            emit_box(emit, ctx, &b, -1.20f, 0.74f, -0.12f, 1.20f, 0.82f,  0.30f, 246, 242, 228, 0);
            /* Wing struts */
            emit_box(emit, ctx, &b, -0.78f, 0.34f,  0.02f, -0.70f, 0.74f,  0.10f, 112, 74, 46, 0);
            emit_box(emit, ctx, &b,  0.70f, 0.34f,  0.02f,  0.78f, 0.74f,  0.10f, 112, 74, 46, 0);
            /* Tail fin & stabilizer */
            emit_box(emit, ctx, &b, -0.50f, 0.44f, -0.94f, 0.50f, 0.52f, -0.70f, 220, 62, 52, 0);
            emit_box(emit, ctx, &b, -0.05f, 0.52f, -0.92f, 0.05f, 0.88f, -0.68f, 220, 62, 52, 0);
            /* Spinning nose propeller */
            float pa = time_s * 14.0f + art->yaw;
            float cp = cosf(pa) * 0.42f, sp = sinf(pa) * 0.42f;
            mtn_vec3_t hub = xform(&b, 0.0f, 0.39f, 1.05f);
            emit_tri(emit, ctx, hub, xform(&b, cp, 0.39f + sp, 1.05f), xform(&b, cp - sp * 0.18f, 0.39f + sp + cp * 0.18f, 1.05f), 64, 52, 46, 0);
            emit_tri(emit, ctx, hub, xform(&b, -cp, 0.39f - sp, 1.05f), xform(&b, -cp + sp * 0.18f, 0.39f - sp - cp * 0.18f, 1.05f), 64, 52, 46, 0);
            break;
        }

        case MTN_ART_TV: {
            /* Mid-century walnut TV on 4 legs + glowing cyan CRT + dials + silver V-antenna */
            emit_box(emit, ctx, &b, -0.58f, 0.18f, -0.40f,  0.58f, 0.94f,  0.40f, 148, 96, 58, 0);
            emit_box(emit, ctx, &b, -0.48f, 0.26f,  0.36f,  0.22f, 0.84f,  0.44f, 44, 48, 56, 0);
            emit_box(emit, ctx, &b, -0.42f, 0.32f,  0.40f,  0.16f, 0.78f,  0.46f, 118, 234, 248, 1);
            /* Tuning dials */
            emit_box(emit, ctx, &b,  0.30f, 0.64f,  0.38f,  0.46f, 0.78f,  0.46f, 212, 216, 224, 0);
            emit_box(emit, ctx, &b,  0.30f, 0.44f,  0.38f,  0.46f, 0.56f,  0.46f, 212, 216, 224, 0);
            /* 4 legs */
            emit_box(emit, ctx, &b, -0.50f, 0.00f, -0.32f, -0.40f, 0.18f, -0.22f, 112, 72, 44, 0);
            emit_box(emit, ctx, &b,  0.40f, 0.00f, -0.32f,  0.50f, 0.18f, -0.22f, 112, 72, 44, 0);
            emit_box(emit, ctx, &b, -0.50f, 0.00f,  0.22f, -0.40f, 0.18f,  0.32f, 112, 72, 44, 0);
            emit_box(emit, ctx, &b,  0.40f, 0.00f,  0.22f,  0.50f, 0.18f,  0.32f, 112, 72, 44, 0);
            /* Silver rabbit-ear V-antenna */
            emit_tri(emit, ctx, xform(&b, -0.04f, 0.94f, 0.0f), xform(&b, 0.04f, 0.94f, 0.0f), xform(&b, -0.42f, 1.46f, 0.0f), 214, 220, 230, 0);
            emit_tri(emit, ctx, xform(&b, -0.04f, 0.94f, 0.0f), xform(&b, 0.04f, 0.94f, 0.0f), xform(&b,  0.42f, 1.46f, 0.0f), 214, 220, 230, 0);
            break;
        }

        case MTN_ART_WINDMILL: {
            /* 8-sided tapered Dutch windmill + domed red cap + 4 full rotating wooden sails */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.00f, 0.34f, 0.44f, 0.40f, false, 136, 138, 146, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.34f, 1.32f, 0.38f, 0.24f, false, 234, 226, 210, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.32f, 1.72f, 0.28f, 0.00f, false, 184, 66, 54, 0);
            float a0 = time_s * 1.8f + art->yaw;
            mtn_vec3_t hub = xform(&b, 0.0f, 1.18f, 0.32f);
            for (int k = 0; k < 4; ++k) {
                float ak = a0 + (float)k * (float)(M_PI * 0.5);
                float ca = cosf(ak), sa = sinf(ak);
                mtn_vec3_t tip = xform(&b, ca * 0.92f, 1.18f + sa * 0.92f, 0.34f);
                mtn_vec3_t s1  = xform(&b, ca * 0.22f - sa * 0.18f, 1.18f + sa * 0.22f + ca * 0.18f, 0.34f);
                mtn_vec3_t s2  = xform(&b, ca * 0.92f - sa * 0.22f, 1.18f + sa * 0.92f + ca * 0.22f, 0.34f);
                emit_quad(emit, ctx, hub, tip, s2, s1, 244, 232, 200, 0);
                emit_quad(emit, ctx, tip, hub, s1, s2, 218, 204, 174, 0);
            }
            break;
        }

        case MTN_ART_TENT: {
            /* Classic A-frame alpine saffron tent + doorway + glowing lantern at night */
            mtn_vec3_t fl = xform(&b, -0.66f, 0.0f,  0.72f), fr = xform(&b,  0.66f, 0.0f,  0.72f);
            mtn_vec3_t bl = xform(&b, -0.66f, 0.0f, -0.72f), br = xform(&b,  0.66f, 0.0f, -0.72f);
            mtn_vec3_t pf = xform(&b,  0.00f, 0.96f,  0.68f), pb = xform(&b,  0.00f, 0.96f, -0.68f);
            emit_quad(emit, ctx, fl, bl, pb, pf, 242, 178, 48, 0);
            emit_quad(emit, ctx, br, fr, pf, pb, 232, 166, 42, 0);
            emit_tri(emit, ctx, bl, br, pb, 216, 150, 38, 0);
            /* Open dark tent entrance + glowing camp lantern */
            emit_tri(emit, ctx, fl, fr, pf, 64, 48, 36, 0);
            uint8_t em = night_amt > 0.25f ? 1U : 0U;
            emit_box(emit, ctx, &b, -0.10f, 0.06f, 0.56f, 0.10f, 0.28f, 0.74f, 255, 224, 112, em);
            break;
        }

        case MTN_ART_SNOWMAN: {
            /* 3 stacked 6-sided snowballs + black top hat w/ red ribbon + carrot nose + scarf + twig arms */
            emit_ovoid6(emit, ctx, &b, 0.0f, 0.34f, 0.0f, 0.44f, 0.36f, 0.44f, 246, 250, 255, 214, 224, 242, 0);
            emit_ovoid6(emit, ctx, &b, 0.0f, 0.78f, 0.0f, 0.32f, 0.28f, 0.32f, 248, 250, 255, 220, 230, 246, 0);
            emit_ovoid6(emit, ctx, &b, 0.0f, 1.14f, 0.0f, 0.22f, 0.20f, 0.22f, 250, 252, 255, 226, 234, 248, 0);
            /* Red scarf + carrot nose */
            emit_frustum(emit, ctx, &b, 6, 0.0f, 0.0f, 0.94f, 1.04f, 0.26f, 0.26f, false, 222, 54, 50, 0);
            emit_box(emit, ctx, &b, -0.05f, 1.10f, 0.20f, 0.05f, 1.18f, 0.46f, 248, 134, 34, 0);
            /* Top hat */
            emit_frustum(emit, ctx, &b, 6, 0.0f, 0.0f, 1.30f, 1.36f, 0.30f, 0.30f, true, 42, 44, 52, 0);
            emit_frustum(emit, ctx, &b, 6, 0.0f, 0.0f, 1.36f, 1.66f, 0.19f, 0.21f, true, 42, 44, 52, 0);
            /* Twig arms */
            emit_box(emit, ctx, &b, -0.68f, 0.76f, -0.03f, -0.28f, 0.82f, 0.03f, 112, 74, 46, 0);
            emit_box(emit, ctx, &b,  0.28f, 0.76f, -0.03f,  0.68f, 0.82f, 0.03f, 112, 74, 46, 0);
            break;
        }

        case MTN_ART_BALLOON:
        default: {
            /* Sculpted 8-sided 3-band teardrop hot-air balloon + glowing burner + woven basket */
            float bob = 0.12f * sinf(time_s * 2.1f + art->yaw);
            emit_box(emit, ctx, &b, -0.22f, 0.00f, -0.22f, 0.22f, 0.30f, 0.22f, 168, 114, 64, 0);
            /* Glowing burner flame */
            emit_pyramid4(emit, ctx, &b, 0.32f, 0.56f + bob * 0.5f, 0.10f, 0.0f, 255, 192, 64, 1);
            /* 8-sided multi-band teardrop envelope */
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.54f + bob, 0.96f + bob, 0.24f, 0.56f, false, 238, 82, 66, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 0.96f + bob, 1.34f + bob, 0.56f, 0.64f, false, 248, 206, 82, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.34f + bob, 1.68f + bob, 0.64f, 0.42f, false, 244, 240, 228, 0);
            emit_frustum(emit, ctx, &b, 8, 0.0f, 0.0f, 1.68f + bob, 1.88f + bob, 0.42f, 0.00f, false, 228, 72, 58, 0);
            break;
        }
    }
}
