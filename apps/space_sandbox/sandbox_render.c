#include "sandbox_render.h"
#include "sandbox_raster.h"
#include "assets/planet_crust.h"

#include <math.h>
#include <string.h>
#include <stddef.h>
#include <stdlib.h>

#include "sandbox_view.h"

/* Light direction and ambient: see the shared defines in sandbox_sim.h. They
 * used to be spelled out here and again in sandbox_ray.c, and the copies drifted.
 * The z term is negative because the camera looks down -z, so the surface facing
 * the eye has nz < 0; a positive z puts the light behind the sphere and the whole
 * visible hemisphere falls on the dark side. */
#define k_light_x SB_LIGHT_X
#define k_light_y SB_LIGHT_Y
#define k_light_z SB_LIGHT_Z
#define k_ambient SB_LIGHT_AMBIENT

/* Projected radius, in pixels, below which a body is flat-shaded.
 *
 * Texture sampling needs a longitude/latitude lookup per covered pixel, and on
 * this board that is the dominant per-pixel cost of the far path: measured at 43
 * bodies, 59 ms with sampling against 19 ms without. Below this radius a texel
 * spans less than a pixel, so the detail is invisible and the work is pure
 * waste.
 *
 * Two thresholds, not one. A body carrying the 512x256 map is worth sampling on
 * a smaller disc than one carrying the 256x128 map, because it costs the same
 * per pixel and shows four times the detail. The on-board capture is what set
 * these: at 26 px every piece of debris was a grey ball, and the picture read as
 * a marble run rather than a planet being hit.
 */
#define SB_TEXTURE_MIN_RADIUS 14.0f    /* low-detail map becomes worth sampling */
#define SB_TEXTURE_MIN_RADIUS_HI 9.0f  /* high-detail map becomes worth sampling */

/* Projected radius above which an *unselected* body is promoted to the
 * high-detail map anyway.
 *
 * The selection decides which body gets the good map, but a planet that fills a
 * third of the screen is the subject whether or not the player has tapped its
 * chip. Without this the opening shot -- a planet nobody has selected yet -- was
 * the one thing on screen still wearing the coarse map.
 *
 * 109 px is a third of an 854-tall panel's half-height, so the promotion starts
 * exactly where the map's own texel density passes one texel a pixel. */
#define SB_TEXTURE_PROMOTE_RADIUS 109.0f

/* Bound texture descriptors are owned by the caller. */
static const sb_texture_t *s_tex_hi[SB_TYPE_COUNT];
static const sb_texture_t *s_tex_lo[SB_TYPE_COUNT];

/*
 * Internal-RAM staging copies of the texture levels.
 *
 * The baked textures live in the flash-mapped PSRAM image. Sampling them per
 * pixel is a random read into that memory for every covered pixel, and on this
 * board that measured 40 ms of the 59 ms far-path frame at 43 bodies -- far more
 * than the arithmetic. Staging the maps into internal RAM once at bind time
 * turns those into fast reads.
 *
 * Six slots now that textures are per class. Before, the "class" decision was
 * made once per frame from body 0's mass, so every body in the scene wore
 * Earth's continents -- the single most visible defect in the first on-board
 * capture. Staging 256x128 costs 64 KiB a slot; the 512x256 maps are 256 KiB and
 * only the two that actually get used (the selected body's class) are staged, to
 * keep the total inside internal RAM.
 *
 * Staging is best-effort: a map that does not fit keeps its original pointer and
 * the renderer still works, just slower.
 */
#define SB_TEX_CACHE_LOW_PIXELS (256u * 128u)
#define SB_TEX_CACHE_HIGH_PIXELS (512u * 256u)

typedef struct {
    uint16_t *pixels;
    sb_texture_t view;
    unsigned capacity;
    int valid;
} tex_cache_t;

static uint16_t s_cache_lo_px[SB_TYPE_COUNT][SB_TEX_CACHE_LOW_PIXELS];
static tex_cache_t s_cache_lo[SB_TYPE_COUNT];

/* One high-detail slot, rebound when the selected body's class changes. A slot
 * per class would be 768 KiB of internal RAM, which this board does not have to
 * spare for a map that only ever shows one body. */
static uint16_t s_cache_hi_px[SB_TEX_CACHE_HIGH_PIXELS];
static tex_cache_t s_cache_hi;
static sb_body_type_t s_cache_hi_class;
static int s_cache_hi_class_set;

enum { NIGHT_W = 256, NIGHT_H = 128 };
static uint8_t s_night[NIGHT_H][NIGHT_W];
static int s_night_bound;

static void bind_night(const sb_texture_t *earth)
{
    s_night_bound = earth && earth->pixels && earth->width > 1u && earth->height > 1u;
    if (!s_night_bound)
        return;
    for (unsigned y = 0; y < NIGHT_H; ++y) {
        const unsigned lat = y * (earth->height - 1u) / (NIGHT_H - 1u);
        const uint16_t *row = earth->pixels + (size_t)lat * earth->width;
        for (unsigned x = 0; x < NIGHT_W; ++x) {
            const unsigned u = x * earth->width / NIGHT_W;
            const uint16_t texel = row[u];
            uint32_t city = (x + y * NIGHT_W + 1u) * 0x9e3779b9u;
            city = (city ^ (city >> 16)) * 0x85ebca6bu;
            const unsigned coast = sb_ocean_texel(row[(u + 2u) % earth->width]) ||
                sb_ocean_texel(row[(u + earth->width - 2u) % earth->width]);
            const unsigned region = (((x >> 3) * 29u) ^ ((y >> 3) * 17u)) & 31u;
            const unsigned land = !sb_ocean_texel(texel) && (texel >> 11) < 24u &&
                ((texel >> 5) & 63u) > 12u && y >= 16u && y < 112u;
            s_night[y][x] = land && (city >> 24) < (coast ? 88u : region * 2u)
                ? (uint8_t)(64u + (city & 127u) + coast * 56u) : 0;
        }
    }
}

unsigned sb_night_sample(unsigned u, unsigned v)
{
    if (!s_night_bound)
        return 0;
    const unsigned x = (uint16_t)u >> 8, fx = (u >> 4) & 15u;
    const unsigned row = (uint16_t)v * (NIGHT_H - 1u);
    const unsigned y = row >> 16, fy = (row >> 12) & 15u;
    const unsigned next = (x + 1u) & (NIGHT_W - 1u);
    const uint8_t *a = s_night[y], *b = s_night[y + 1u];
    const unsigned a0 = a[x], a1 = a[next], b0 = b[x], b1 = b[next];
    if (!(a0 | a1 | b0 | b1))
        return 0;
    const unsigned top = a0 * (16u - fx) + a1 * fx;
    const unsigned bottom = b0 * (16u - fx) + b1 * fx;
    return (top * (16u - fy) + bottom * fy + 128u) >> 8;
}

static void cache_bind(tex_cache_t *cache, uint16_t *storage, unsigned capacity,
                       const sb_texture_t *src)
{
    cache->pixels = storage;
    cache->capacity = capacity;
    cache->valid = 0;
    if (!src || !src->pixels || src->width == 0u || src->height == 0u)
        return;
    const size_t n = (size_t)src->width * src->height;
    if (n > capacity)
        return;
    for (size_t i = 0; i < n; ++i)
        storage[i] = src->pixels[i];
    cache->view = (sb_texture_t){.pixels = storage,
                                 .width = src->width,
                                 .height = src->height};
    cache->valid = 1;
}

void sb_render_set_type_texture(sb_body_type_t type, const sb_texture_t *low,
                                const sb_texture_t *high)
{
    if (type <= SB_TYPE_AUTO || type >= SB_TYPE_COUNT)
        return;
    s_tex_lo[type] = low ? low : high;
    s_tex_hi[type] = high;
    cache_bind(&s_cache_lo[type], s_cache_lo_px[type], SB_TEX_CACHE_LOW_PIXELS, s_tex_lo[type]);
    if (type == SB_TYPE_EARTH)
        bind_night(s_tex_lo[type]);
    if (s_cache_hi_class_set && s_cache_hi_class == type) {
        s_cache_hi.valid = 0;
        s_cache_hi_class_set = 0;
    }
}

void sb_render_set_texture(const sb_texture_t *texture)
{
    for (int type = SB_TYPE_STAR; type < SB_TYPE_COUNT; ++type)
        sb_render_set_type_texture((sb_body_type_t)type, texture, NULL);
}

void sb_render_set_texture_lod(const sb_texture_t *high, const sb_texture_t *low)
{
    for (int type = SB_TYPE_STAR; type < SB_TYPE_COUNT; ++type)
        sb_render_set_type_texture((sb_body_type_t)type, low, high ? high : low);
}

void sb_render_set_class_textures(const sb_texture_t *earth_lo,
                                  const sb_texture_t *earth_hi,
                                  const sb_texture_t *mars_lo,
                                  const sb_texture_t *mars_hi,
                                  const sb_texture_t *rock_lo,
                                  const sb_texture_t *rock_hi)
{
    sb_render_set_type_texture(SB_TYPE_EARTH, earth_lo, earth_hi ? earth_hi : earth_lo);
    sb_render_set_type_texture(SB_TYPE_MARS, mars_lo, mars_hi ? mars_hi : mars_lo);
    sb_render_set_type_texture(SB_TYPE_ROCK, rock_lo, rock_hi ? rock_hi : rock_lo);
}

unsigned sb_render_staged_classes(void)
{
    unsigned n = 0;
    for (int type = SB_TYPE_STAR; type < SB_TYPE_COUNT; ++type)
        n += s_cache_lo[type].valid != 0;
    return n + (s_cache_hi.valid ? 1u : 0u);
}

void sb_stage_high_texture(const sb_world_t *world)
{
    if (world->count == 0u)
        return;
    unsigned pick = 0;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        if (b->kind == SB_BODY_SELECTED) {
            pick = i;
            break;
        }
        if (b->mass > world->bodies[pick].mass)
            pick = i;
    }
    const sb_body_type_t body_type = sb_body_type(&world->bodies[pick]);
    const sb_body_type_t type = body_type == SB_TYPE_MOON ? SB_TYPE_ROCK : body_type;
    if (s_cache_hi_class_set && s_cache_hi_class == type)
        return;
    cache_bind(&s_cache_hi, s_cache_hi_px, SB_TEX_CACHE_HIGH_PIXELS, s_tex_hi[type]);
    s_cache_hi_class = type;
    s_cache_hi_class_set = 1;
}

const sb_texture_t *sb_body_texture(const sb_body_t *body, float radius_px, int prefer_high)
{
    const sb_body_type_t body_type = sb_body_type(body);
    const sb_body_type_t type = body_type == SB_TYPE_MOON ? SB_TYPE_ROCK : body_type;
    if (type == SB_TYPE_BLACKHOLE || body->fragment == SB_FRAGMENT_HOT_GAS)
        return NULL;
    const float texture_min = body->type == SB_TYPE_AUTO ? SB_TEXTURE_MIN_RADIUS : 5.0f;
    if (body->fragment == SB_FRAGMENT_IMPACT_CHIP && body->kind != SB_BODY_SELECTED && radius_px < 14.0f)
        return NULL;
    const int detail = prefer_high ||
        (radius_px >= SB_TEXTURE_MIN_RADIUS_HI &&
         (body->kind == SB_BODY_SELECTED || radius_px >= SB_TEXTURE_PROMOTE_RADIUS));
    /* A spray can cover much of the frame with many independent rock maps.
     * Sample the staged 256×128 atlas for those fragments and reserve the
     * high-detail slot for whichever body the player is following. */
    const int high = detail && (!body->fragment || body->kind == SB_BODY_SELECTED);
    if (high && s_tex_hi[type]) {
        if (s_cache_hi.valid && s_cache_hi_class == type)
            return &s_cache_hi.view;
        return s_tex_hi[type];
    }
    if ((prefer_high || radius_px >= texture_min) && s_tex_lo[type])
        return s_cache_lo[type].valid ? &s_cache_lo[type].view : s_tex_lo[type];
    return NULL;
}

static sb_vec3_t direction_in_view(const sb_view_t *v, sb_vec3_t p)
{
    return (sb_vec3_t){
        p.x * v->right[0] + p.y * v->right[1] + p.z * v->right[2],
        p.x * v->up[0] + p.y * v->up[1] + p.z * v->up[2],
        p.x * v->fwd[0] + p.y * v->fwd[1] + p.z * v->fwd[2]
    };
}

static sb_vec3_t normalize(sb_vec3_t vec)
{
    const float len2 = sb_dot3(vec, vec);
    if (len2 < 1e-10f)
        return (sb_vec3_t){0, 0, -1};
    const float q = 1.0f / sqrtf(len2);
    return (sb_vec3_t){q * vec.x, q * vec.y, q * vec.z};
}

static void tidal_shape(sb_material_t *m, const sb_body_t *body, const sb_body_t *primary)
{
    const sb_vec3_t delta = {primary->pos.x - body->pos.x, primary->pos.y - body->pos.y,
                             primary->pos.z - body->pos.z};
    const float r2 = sb_dot3(delta, delta);
    if (!(r2 > primary->radius * primary->radius))
        return;
    const sb_vec3_t v = direction_in_view(m->view, delta);
    const float planar2 = v.x * v.x + v.y * v.y;
    if (planar2 < .01f * r2)
        return;
    float stretch = sb_gas_tide_stretch(body);
    if (!sb_type_is_gas_giant(m->type)) {
        /* Radial differential acceleration relative to surface gravity. */
        const float p = body->radius / sqrtf(r2);
        const float stress = 2.0f * p * p * p * primary->mass / body->mass;
        if (stress < .12f)
            return;
        const float dwell = body->tide_primary == primary->id ? sb_clamp01(body->tide_time / .22f) : 0.0f;
        stretch = .62f * sb_clamp01((stress - .12f) / 1.05f) + .31f * dwell;
    }
    stretch *= sqrtf(planar2 / r2);
    if (stretch < .015f)
        return;
    const float along = 1.0f / (1.0f + stretch);
    const float across = 1.0f + stretch;
    const float a = (along - across) / planar2;
    m->tide_xx = across + a * v.x * v.x;
    m->tide_xy = a * v.x * v.y;
    m->tide_yy = across + a * v.y * v.y;
    m->tide_reach = across;
}

/* Polar radii in Q7, sampled at 1/64 turn. Uneven radial slopes leave flats,
 * corners and concave notches when the outline is resampled during a roll. */
static const uint8_t shard_outlines[8][64] = {
    { 138, 131, 126, 123, 121, 120, 121, 122, 120, 119, 120, 122, 125, 129, 135, 128,
      122, 118, 115, 114, 113, 114, 116, 119, 113, 109, 106, 104, 103, 101, 100, 101,
      102, 104, 107, 112, 119, 127, 116, 107, 101, 96, 93, 90, 89, 88, 90, 93,
      97, 102, 104, 107, 111, 117, 124, 134, 129, 126, 124, 123, 123, 125, 128, 132 },
    { 138, 127, 119, 112, 108, 104, 102, 101, 101, 102, 104, 107, 111, 104, 99, 96,
      93, 92, 91, 91, 92, 94, 97, 101, 107, 114, 114, 114, 116, 119, 124, 130,
      138, 131, 126, 123, 121, 120, 120, 121, 124, 115, 108, 103, 99, 96, 95, 94,
      93, 94, 95, 97, 100, 105, 102, 100, 100, 100, 101, 104, 107, 112, 118, 127 },
    { 114, 114, 115, 117, 121, 126, 133, 126, 120, 116, 114, 112, 112, 113, 115, 119,
      124, 121, 120, 120, 121, 123, 126, 131, 138, 131, 127, 123, 121, 121, 121, 118,
      116, 115, 115, 117, 119, 123, 129, 121, 115, 111, 108, 106, 106, 106, 99, 94,
      90, 87, 85, 84, 88, 94, 102, 112, 126, 120, 116, 112, 111, 110, 110, 111 },
    { 131, 124, 119, 115, 113, 112, 111, 112, 114, 118, 122, 129, 137, 128, 121, 116,
      113, 110, 109, 109, 110, 104, 100, 97, 95, 94, 94, 98, 103, 110, 109, 109,
      111, 113, 117, 122, 129, 138, 131, 125, 121, 119, 118, 117, 118, 121, 124, 119,
      116, 114, 113, 113, 115, 117, 109, 103, 99, 96, 97, 99, 102, 107, 113, 121 },
    { 105, 105, 107, 109, 113, 118, 125, 134, 129, 126, 124, 123, 123, 125, 128, 132,
      138, 130, 124, 120, 117, 115, 115, 115, 117, 107, 100, 94, 90, 87, 89, 93,
      98, 104, 112, 109, 108, 107, 107, 109, 112, 115, 121, 128, 124, 121, 120, 120,
      121, 123, 126, 131, 138, 131, 125, 121, 119, 117, 117, 118, 113, 109, 107, 105 },
    { 136, 128, 122, 118, 115, 114, 113, 107, 103, 99, 97, 96, 96, 97, 99, 102,
      107, 113, 121, 132, 128, 126, 125, 125, 126, 128, 132, 138, 131, 125, 121, 119,
      118, 117, 118, 121, 124, 116, 110, 105, 102, 100, 100, 100, 101, 103, 107, 111,
      118, 126, 137, 129, 122, 118, 115, 113, 112, 112, 113, 116, 117, 120, 124, 129 },
    { 118, 119, 121, 125, 130, 137, 129, 123, 118, 115, 113, 113, 113, 114, 117, 116,
      117, 119, 122, 126, 132, 126, 121, 118, 116, 115, 115, 115, 117, 120, 124, 129,
      137, 128, 121, 115, 112, 109, 108, 108, 108, 110, 113, 111, 110, 110, 111, 114,
      117, 122, 129, 116, 106, 99, 93, 89, 91, 94, 98, 103, 110, 110, 112, 114 },
    { 138, 132, 127, 124, 122, 121, 122, 124, 127, 131, 119, 110, 104, 99, 95, 93,
      91, 92, 93, 96, 99, 104, 102, 101, 101, 102, 104, 107, 111, 117, 116, 115,
      116, 118, 121, 126, 132, 124, 118, 113, 110, 108, 108, 108, 109, 110, 112, 116,
      121, 127, 136, 127, 120, 115, 112, 109, 108, 108, 109, 110, 113, 117, 122, 129 },
};

void sb_prepare_shard(sb_shard_view_t *s, const sb_body_t *body, const sb_material_t *m,
                      float radius_px)
{
    const uint32_t seed = sb_shard_seed(body->id);
    const unsigned variant = (seed >> 5) & 7u;
    const float rotation = 6.283185307f * sb_body_spin(body);
    const float axis = 6.283185307f * (float)((seed >> 18) & 63u) / 64.0f;
    const float pitch = cosf(rotation + axis);
    const float roll = (seed & 1u) ? axis + rotation : axis - rotation;
    const float heat = sb_clamp01(.84f * body->heat +
        .58f * sb_clamp01((body->temp_k - 870.0f) / 1050.0f));
    *s = (sb_shard_view_t){
        .outline = shard_outlines[variant], .cosine = cosf(roll), .sine = sinf(roll),
        .inv_thickness = 1.0f / (.82f + .18f * fabsf(pitch)),
        .aa = .64f * radius_px, .heat = heat, .white = m->entry_heat,
        .ember = sb_pack565(31u, (unsigned)(19.0f + 28.0f * heat), (unsigned)(1.0f + 6.0f * heat))
    };
    static const float radial[8][2] = {
        {.924f, .383f}, {.383f, .924f}, {-.383f, .924f}, {-.924f, .383f},
        {-.924f, -.383f}, {-.383f, -.924f}, {.383f, -.924f}, {.924f, -.383f}
    };
    for (unsigned i = 0; i < 8u; ++i) {
        const float u = radial[i][0], v = radial[i][1];
        const float x = u * s->cosine - v * s->sine, y = v * s->cosine + u * s->sine;
        const float slant = (float)((i * 3u + variant) & 3u);
        const sb_vec3_t n = {.79f * x, .79f * y, -.61f};
        const sb_vec3_t top = {-.24f * y, .24f * x + .16f * pitch, -.93f};
        const float face = .19f + .77f * sb_clamp01(sb_dot3(m->light, n));
        const float core = .29f + .60f * sb_clamp01(sb_dot3(m->light, top));
        s->face[i] = sb_pack565((unsigned)(face * (15.0f + slant + 5.0f * heat)),
            (unsigned)(face * (24.0f + slant)), (unsigned)(face * (13.0f + slant)));
        s->center[i] = sb_pack565((unsigned)(core * (18.0f + slant + 4.0f * heat)),
            (unsigned)(core * (28.0f + 2.0f * slant)), (unsigned)(core * (15.0f + slant)));
    }
}

sb_material_t sb_material(const sb_world_t *world, unsigned index, const sb_view_t *view)
{
    const sb_body_t *body = &world->bodies[index];
    const sb_body_type_t type = sb_body_type(body);
    sb_material_t m = {.view = view, .light = {k_light_x, k_light_y, k_light_z},
        .heat = sb_type_is_gas_giant(type) || body->shatter.duration > 0.0f ? 0.0f : body->heat,
        .type = type,
        .spectrum = body->spectrum,
        .world_map = (body->type != SB_TYPE_AUTO), .fragment = body->fragment};
    m.entry_heat = body->incandescing ? .81f * sb_clamp01((body->heat - .28f) * 1.37f) : 0.0f;
    m.rupturing = body->shatter.duration > 0.0f;
    m.surface = sb_surface_get(&world->surfaces, body->id);
    if (m.surface) {
        m.world_map = 1;
        m.heat = 0.0f;
        if (m.surface->atmospheric)
            m.smoke_opacity = (unsigned)(38.0f *
                sb_clamp01((SB_SURFACE_AIR_LIFETIME - m.surface->air_age) / 12.0f));
    }
    if (m.type == SB_TYPE_EARTH) {
        m.climate = sb_climate(body->temp_k);
        m.dry_alpha = (unsigned)(32.0f * m.climate.dry);
        if (m.climate.lava > 0.0f) {
            m.char_alpha = 14u + (unsigned)(14.0f * m.climate.lava);
            const float spin = 6.283185307f * sb_body_spin(body);
            m.spin_cos = cosf(spin);
            m.spin_sin = sinf(spin);
        }
    }
    if (sb_body_is_chthonian(body) && !m.rupturing) {
        m.climate.lava = sb_climate(body->temp_k).lava;
        const float molten = m.climate.lava;
        m.core_emission = sb_pack565((unsigned)(24.0f * molten),
            (unsigned)(25.0f * molten * molten), (unsigned)(6.0f * molten * molten));
        m.heat = 0.0f;
        if (molten > 0.0f) {
            const float spin = 6.283185307f * sb_body_spin(body);
            m.spin_cos = cosf(spin);
            m.spin_sin = sinf(spin);
        }
    }
    float brightest = 0.0f, best_tide = 0.0f;
    const sb_body_t *tide = NULL;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *star = &world->bodies[i];
        if (i == index)
            continue;
        const int illumination = star->type == SB_TYPE_STAR;
        const int tide_source = star->id == body->tide_primary ||
            (!sb_type_is_gas_giant(type) && star->type == SB_TYPE_BLACKHOLE);
        if (!illumination && !tide_source)
            continue;
        const sb_vec3_t to_star = {star->pos.x - body->pos.x, star->pos.y - body->pos.y,
                                   star->pos.z - body->pos.z};
        const float d2 = sb_dot3(to_star, to_star);
        if (tide_source) {
            const float tidal_field = star->mass * star->mass / fmaxf(d2 * d2 * d2, 1e-8f);
            if (tidal_field > best_tide && body->type != SB_TYPE_BLACKHOLE && !body->fragment) {
                best_tide = tidal_field;
                tide = star;
            }
        }
        if (!illumination)
            continue;
        const float flux = star->radius * star->radius / fmaxf(d2, 1e-6f);
        if (d2 > 1e-8f && flux > brightest) {
            brightest = flux;
            m.light = normalize(direction_in_view(view, to_star));
            m.direct = 1;
        }
    }
    const sb_vec3_t to_eye = direction_in_view(view, (sb_vec3_t){
        view->eye.x - body->pos.x, view->eye.y - body->pos.y, view->eye.z - body->pos.z});
    const sb_vec3_t sight = normalize(to_eye);
    if (m.surface && !m.surface->atmospheric) {
        m.surface_sun = sb_world_normal(view, m.light);
        m.surface_eye = sight;
        m.eye_ratio = sb_body_render_radius(body) / sqrtf(fmaxf(sb_dot3(to_eye, to_eye), 1e-8f));
    }
    m.halfway = normalize((sb_vec3_t){m.light.x + sight.x, m.light.y + sight.y,
                                     m.light.z + sight.z});
    m.ambient = m.direct ? (m.type == SB_TYPE_EARTH ? 0.105f : 0.13f)
                         : (m.type == SB_TYPE_EARTH ? 0.18f : k_ambient);
    if (m.type == SB_TYPE_EARTH && body->display_radius_pct)
        m.ambient = .28f;  /* The small screensaver planet still reads on its night side. */
    m.ambient += .12f * body->gas_tide.flow;
    m.impact = direction_in_view(view, body->impact_normal);
    if (tide) tidal_shape(&m, body, tide);
    return m;
}

uint16_t sb_climate_albedo(const sb_material_t *m, sb_vec3_t n, uint16_t texel)
{
    if (m->climate.freeze > 0.0f) {
        const float polar = fabsf(n.x * m->view->right[1] + n.y * m->view->up[1] + n.z * m->view->fwd[1]);
        const float snow = sb_clamp01(m->climate.freeze * 1.85f + polar * .72f - .67f);
        const uint16_t ice = sb_pack565(21u + (texel >> 13), 43u + ((texel >> 7) & 15u), 29u);
        return sb_blend565(texel, ice, (unsigned)(32.0f * snow));
    }
    return m->dry_alpha ? sb_baked_albedo(m, texel) : texel;
}

static uint16_t lava_glow(float width, unsigned distance)
{
    const float flow = sb_clamp01((width + 14.0f - distance) * .048f);
    const float core = sb_clamp01((width - distance) * .085f);
    return sb_pack565((unsigned)(flow * 31.0f + core * 9.0f),
        (unsigned)(flow * 20.0f + core * 40.0f), (unsigned)(core * 24.0f));
}

void sb_lava_palette(float lava, uint16_t color[256])
{
    const float width = 6.0f + 54.0f * lava;
    for (unsigned i = 0; i < 256u; ++i)
        color[i] = lava_glow(width, i);
}

uint16_t sb_lava_emission_uv(const sb_material_t *m, unsigned u, unsigned v, uint16_t color)
{
    const unsigned x = (uint16_t)u >> 8, fx = (u >> 4) & 15u;
    const unsigned vq = (uint16_t)v * 127u;
    const unsigned y = vq >> 16, fy = (vq >> 12) & 15u;
    const unsigned next = (x + 1u) & 255u;
    const uint8_t *a = planet_crust + y * 256u, *b = a + 256u;
    const unsigned upper = a[x] * (16u - fx) + a[next] * fx;
    const unsigned lower = b[x] * (16u - fx) + b[next] * fx;
    const unsigned distance = (upper * (16u - fy) + lower * fy) >> 8;
    const uint16_t glow = m->lava_palette ? m->lava_palette[distance] :
        lava_glow(6.0f + 54.0f * m->climate.lava, distance);
    return sb_add565(sb_add565(color, m->core_emission), glow);
}

uint16_t sb_lava_emission(const sb_material_t *m, sb_vec3_t n, uint16_t color)
{
    const sb_vec3_t w = sb_world_normal(m->view, n);
    const float x = w.x * m->spin_cos + w.z * m->spin_sin;
    const float z = w.z * m->spin_cos - w.x * m->spin_sin;
    float u, v;
    sb_texture_uv_from_normal(NULL, x, w.y, z, &u, &v);
    return sb_lava_emission_uv(m, (unsigned)(u * 65536.0f), (unsigned)(v * 65535.0f), color);
}

static unsigned relief_light(const sb_material_t *m, sb_vec3_t n, int du, int dv)
{
    /* The two derivative directions are the longitude and latitude tangent
     * basis of the ellipsoid. Project light into that basis and normalize its
     * dot product using an approximation for the small height perturbation. */
    const sb_vec3_t w = sb_world_normal(m->view, n);
    const sb_vec3_t l = m->surface_sun;
    const float radial2 = 1.0f - w.y * w.y;
    const float meridian2 = radial2 > .058f ? radial2 : .058f;
    const float meridian = sb_sqrt_unit(meridian2);
    const float east = .009f * du / meridian;
    const float south = .009f * dv;
    const float lu = (w.z * l.x - w.x * l.z) / meridian;
    const float lv = (w.y * (w.x * l.x + w.z * l.z) - radial2 * l.y) / meridian;
    const float lambert = (sb_dot3(m->light, n) - east * lu - south * lv) /
        (1.0f + .44f * (east * east + south * south));
    return (unsigned)(255.0f * (m->ambient + (1.0f - m->ambient) * sb_clamp01(lambert)));
}

static unsigned scar_coverage(unsigned damage)
{
    const unsigned total = damage + 28u;
    return (32u * damage + total / 2u) / total;
}

static unsigned relief_latitude(int v)
{
    return v < 0 ? 0u : sb_channel((unsigned)v, 65535u);
}

static sb_surface_sample_t textured_relief(const sb_surface_grid_t *grid, unsigned u, unsigned v)
{
    if (grid->atmospheric)
        return sb_surface_sample(grid, u, v);
    /* The crust atlas adds sub-cell variation in body-fixed UV. */
    const unsigned x = (uint16_t)u >> 8, y = (uint16_t)v >> 9;
    const uint8_t *a = planet_crust + y * 256u;
    const uint8_t *b = planet_crust + ((y + 37u) & 127u) * 256u;
    u += (unsigned)(7 * ((int)a[x] - (int)a[(x + 23u) & 255u]));
    const int latitude = (int)v + 11 * ((int)b[(x + 51u) & 255u] - (int)b[(x + 69u) & 255u]);
    sb_surface_sample_t center = sb_surface_sample(grid, u, relief_latitude(latitude));
    if (grid->active_heat || !(center.scorch || center.elev || center.du || center.dv))
        return center;
    /* Filter the relief normals across the cooled rim. All taps still use
     * the same bilinear fields, including the wrapped longitude. */
    const sb_surface_sample_t lower = sb_surface_sample(grid, u - 564u, relief_latitude(latitude + 990));
    const sb_surface_sample_t upper = sb_surface_sample(grid, u + 564u, relief_latitude(latitude - 990));
    center.du = (2 * center.du + lower.du + upper.du) / 4;
    center.dv = (2 * center.dv + lower.dv + upper.dv) / 4;
    center.elev = (2 * center.elev + lower.elev + upper.elev) / 4;
    center.scorch = (2u * center.scorch + lower.scorch + upper.scorch + 2u) / 4u;
    center.water = (2u * center.water + lower.water + upper.water + 2u) / 4u;
    return center;
}

static uint16_t surface_fragment(const sb_material_t *m, sb_vec3_t n, sb_surface_sample_t sample,
                                 uint16_t texel, uint16_t color, unsigned *alpha)
{
    const unsigned heat = sample.heat;
    if (m->surface->atmospheric) {
        if (sample.scorch)
            color = sb_blend565(color, 0x28a2u, (sample.scorch * m->smoke_opacity) >> 8);
        const unsigned white = (heat * heat) >> 8;
        return sb_add565(color, sb_pack565((45u * heat + 41u * white) >> 8,
            (31u * heat + 107u * white) >> 8, (60u * white) >> 8));
    }

    const unsigned slope = (unsigned)(abs(sample.du) + abs(sample.dv));
    if (!(slope || sample.elev || sample.scorch || heat))
        return color;
    if (sample.elev < -18 && m->eye_ratio < .98f) {
        const float facing = sb_dot3(n, m->surface_eye) - m->eye_ratio;
        if (facing < .20f) {
            const float dent = sb_sqrt_unit(-.00031f * (float)(sample.elev + 18));
            const float cover = sb_clamp01((facing - dent + .034f) * 30.0f);
            *alpha = (unsigned)(*alpha * cover + .5f);
            if (!*alpha)
                return color;
        }
    }

    if (slope || sample.elev || sample.scorch) {
        const unsigned light = relief_light(m, n, sample.du, sample.dv);
        const unsigned land = (texel >> 5) & 63u;
        const unsigned dry = m->surface->terrestrial && sb_ocean_texel(texel) ? 255u - sample.water : 0u;
        const unsigned height = (unsigned)(sample.elev > 0 ? sample.elev : 0);
        const unsigned floor_depth = sample.elev < 0 ? (unsigned)-sample.elev : 0u;
        const unsigned shade = 255u - ((sample.scorch * 114u) >> 8) - (floor_depth >> 3) + (height >> 2);
        const unsigned bare = (shade * light) >> 8;
        const uint16_t rock = sb_pack565(((10u + (land >> 2) + (height >> 4)) * bare) >> 8,
            ((11u - ((3u * dry) >> 8) + (land >> 2) + (height >> 4)) * bare) >> 8,
            ((6u - ((2u * dry) >> 8) + (land >> 3) + (height >> 5)) * bare) >> 8);
        const unsigned damage = (unsigned)abs(sample.elev) + slope + sample.scorch + (dry >> 2);
        const unsigned opacity = scar_coverage(damage);
        color = sb_blend565(color, rock, m->surface_atlas ? opacity : sb_scar_texture_edge(opacity, texel));
    }
    if (heat) {
        const unsigned grain = (texel ^ (texel >> 7)) & 15u;
        const unsigned fissure = sb_channel(slope * 6u + grain * 6u, 255u);
        const unsigned pool = sample.elev < 0 ? sb_channel((unsigned)-sample.elev * 5u, 255u) : 0u;
        const unsigned hot = (heat * (95u + ((77u * pool + 110u * fissure) >> 8))) >> 8;
        const unsigned white = hot > 190u ? sb_channel((hot - 190u) * 3u, 255u) : 0u;
        color = sb_add565(color, sb_pack565((42u * hot) >> 8,
            (22u * hot + 32u * white) >> 8, (4u * hot + 22u * white) >> 8));
    }
    return color;
}

uint16_t sb_surface_shade(const sb_material_t *m, sb_vec3_t n, unsigned u, unsigned v,
                           uint16_t texel, uint16_t color, unsigned *alpha)
{
    return surface_fragment(m, n, textured_relief(m->surface, u, v), texel, color, alpha);
}

void sb_prepare_surface_atlas(sb_material_t *m, const sb_texture_t *tex, float spin)
{
    if (!m->surface || m->surface->atmospheric || !tex)
        return;

    const sb_vec3_t sun = sb_rotate_y(m->surface_sun, spin);
    const sb_vec3_t eye = sb_rotate_y(sb_world_normal(m->view, m->surface_eye), spin);
    static uint32_t revision;
    static const uint16_t *source;
    static sb_vec3_t last_sun, last_eye;
    static float ambient;
    static uint32_t atlas[SB_RELIEF_H][SB_RELIEF_W];
    m->surface_atlas = &atlas[0][0];
    if (revision == m->surface->revision && source == tex->pixels && ambient == m->ambient &&
        sb_dot3(last_sun, sun) > .9980f && sb_dot3(last_eye, eye) > .9970f)
        return;
    revision = m->surface->revision;
    source = tex->pixels;
    ambient = m->ambient;
    last_sun = sun;
    last_eye = eye;
    static float sine[SB_RELIEF_W], cosine[SB_RELIEF_W];
    static int initialized;
    if (!initialized) {
        for (unsigned x = 0; x < SB_RELIEF_W; ++x) {
            const float lon = 6.2831853f * ((float)x / SB_RELIEF_W - .5f);
            sine[x] = sinf(lon);
            cosine[x] = cosf(lon);
        }
        initialized = 1;
    }
    const float turn = -6.2831853f * spin;
    const float s = sinf(turn), c = cosf(turn);
    float nx[SB_RELIEF_W], nz[SB_RELIEF_W];
    for (unsigned x = 0; x < SB_RELIEF_W; ++x) {
        nx[x] = sine[x] * c + cosine[x] * s;
        nz[x] = cosine[x] * c - sine[x] * s;
    }
    sb_material_t material = *m;
    material.eye_ratio = 1.0f;
    memset(atlas, 0, sizeof(atlas));
    for (unsigned y = 0; y < SB_RELIEF_H; ++y) {
        const unsigned v = (y * 65535u + SB_RELIEF_H / 2u) / (SB_RELIEF_H - 1u);
        const float lat = 3.14159265f * (.5f - (float)y / (SB_RELIEF_H - 1u));
        const float height = sinf(lat), horizontal = cosf(lat);
        for (unsigned x = 0; x < SB_RELIEF_W; ++x) {
            const unsigned u = x * (65536u / SB_RELIEF_W);
            if (!sb_surface_visible_cell(m->surface, u, v))
                continue;
            const sb_surface_sample_t sample = textured_relief(m->surface, u, v);
            const unsigned disruption = (unsigned)(abs(sample.elev) + abs(sample.du) + abs(sample.dv)) +
                sample.scorch + sample.heat;
            if (!disruption)
                continue;
            const sb_vec3_t n = direction_in_view(m->view, (sb_vec3_t){nx[x] * horizontal, height, nz[x] * horizontal});
            /* Leave a margin beyond the limb for filtering and for
             * the small eye-angle change allowed by atlas reuse. */
            if (sb_dot3(n, m->surface_eye) < -.16f)
                continue;
            const uint16_t texel = sb_texel_uv(tex, u, v);
            const float light = sb_surface_diffuse(m, n);
            const uint16_t base = sb_pack565((unsigned)((texel >> 11) * light),
                (unsigned)(((texel >> 5) & 63u) * light), (unsigned)((texel & 31u) * light));
            unsigned alpha = 32u;
            const uint16_t color = surface_fragment(&material, n, sample, texel, base, &alpha);
            const unsigned opacity = scar_coverage(disruption);
            const unsigned dent = sample.elev < -18
                ? (unsigned)(512.0f * sb_sqrt_unit(-.00031f * (float)(sample.elev + 18))) : 0u;
            atlas[y][x] = color | (opacity << 16) | (dent << 24);
        }
    }
}

static uint16_t pack_rgb565(unsigned r, unsigned g, unsigned b)
{
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Body colour from mass, used when no map is bound or the body is too small to
 * tessellate. The ramp runs from a warm dusty orange for the debris up to a cool
 * grey-blue for the largest bodies, so a scene has internal contrast instead of
 * the uniform grey the first capture showed. */
static void body_tint(float mass, unsigned *r, unsigned *g, unsigned *b)
{
    float t = logf(mass > 1e-6f ? mass : 1e-6f) / logf(20.0f);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;

    /* Cold -> warm ramp in 0..31 / 0..63 / 0..31 space. */
    *r = (unsigned)((0.62f + 0.30f * t) * 31.0f);
    *g = (unsigned)((0.52f - 0.10f * t) * 63.0f);
    *b = (unsigned)((0.60f - 0.46f * t) * 31.0f);
}

typedef struct {
    float nx, ny, nz;
    uint16_t color, u, v;
    unsigned alpha;
} disk_pixel_t;

#if SB_HAVE_AIE
typedef union {
    aie_vfloat32_t vector;
    float lane[4];
} __attribute__((aligned(16))) sb_float4_t;
typedef union {
    aie_vuint32_t vector;
    uint32_t lane[4];
} __attribute__((aligned(16))) sb_word4_t;

static inline aie_vfloat32_t splat(float value)
{
    union { float f; int32_t i; } bits = {.f = value};
    return (aie_vfloat32_t)_aie_mfcpuw(bits.i);
}

static inline aie_vuint32_t shade_channel(aie_vuint32_t value, aie_vfloat32_t rim,
                                          aie_vfloat32_t light, float limit)
{
    const aie_vfloat32_t surface = _aie_faddw(_aie_ffsiw((aie_vint32_t)value), rim);
    return _aie_ftruncuw(_aie_fminw(splat(limit), _aie_faddw(
        _aie_fmulw(surface, light), splat(0.5f))));
}

static inline void shade4(const disk_pixel_t *s, uint16_t *out, const sb_material_t *m)
{
    const sb_float4_t x = {.lane = {s[0].nx, s[1].nx, s[2].nx, s[3].nx}};
    const sb_float4_t y = {.lane = {s[0].ny, s[1].ny, s[2].ny, s[3].ny}};
    const sb_float4_t z = {.lane = {s[0].nz, s[1].nz, s[2].nz, s[3].nz}};
    const sb_word4_t tex = {.lane = {s[0].color, s[1].color, s[2].color, s[3].color}};
    const aie_vfloat32_t zero = splat(0.0f);
    const aie_vfloat32_t facing = _aie_fmaxw(zero, _aie_fsubw(zero, z.vector));
    const aie_vfloat32_t dot = _aie_faddw(
        _aie_faddw(_aie_fmulw(x.vector, splat(m->light.x)),
                  _aie_fmulw(y.vector, splat(m->light.y))),
        _aie_fmulw(z.vector, splat(m->light.z)));
    const float ambient = m->ambient;
    const aie_vfloat32_t nl = _aie_fminw(splat(1.0f), _aie_fmaxw(dot, zero));
    const aie_vfloat32_t lit = _aie_faddw(splat(ambient),
        _aie_fmulw(nl, splat(1.0f - ambient)));
    const aie_vfloat32_t light = m->type == SB_TYPE_STAR
        ? _aie_faddw(splat(0.77f), _aie_fmulw(facing, splat(0.23f)))
        : _aie_fmulw(lit, _aie_faddw(splat(0.85f), _aie_fmulw(facing, splat(0.15f))));
    const aie_vuint32_t r = shade_channel(_aie_srliw(tex.vector, 11), zero, light, 31.0f);
    const aie_vuint32_t g = shade_channel(_aie_andw(_aie_srliw(tex.vector, 5),
        (aie_vuint32_t)_aie_mfcpuw(63)), zero, light, 63.0f);
    const aie_vuint32_t b = shade_channel(_aie_andw(tex.vector,
        (aie_vuint32_t)_aie_mfcpuw(31)), zero, light, 31.0f);
    const sb_word4_t packed = {.vector = _aie_orw(b,
        _aie_orw((aie_vuint32_t)_aie_slliw((aie_vint32_t)r, 11),
                 (aie_vuint32_t)_aie_slliw((aie_vint32_t)g, 5)))};
    for (unsigned lane = 0; lane < 4; ++lane) {
        const sb_vec3_t n = {s[lane].nx, s[lane].ny, s[lane].nz};
        out[lane] = sb_surface_finish(m, n, s[lane].color, (uint16_t)packed.lane[lane]);
    }
}

static inline void cover4(uint16_t *row, const disk_pixel_t *samples, const sb_material_t *m)
{
    uint16_t shaded[4];
    shade4(samples, shaded, m);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned alpha = samples[i].alpha;
        if (alpha && m->surface) {
            const sb_vec3_t n = {samples[i].nx, samples[i].ny, samples[i].nz};
            shaded[i] = sb_surface_pixel(m, n, samples[i].u, samples[i].v,
                                         samples[i].color, shaded[i], &alpha);
        }
        row[i] = sb_cover565(row[i], shaded[i], alpha);
    }
}
#endif

static inline uint16_t shade1(disk_pixel_t *s, const sb_material_t *m)
{
    const sb_vec3_t n = {s->nx, s->ny, s->nz};
    const float k = sb_surface_diffuse(m, n);
    const uint16_t lit = pack_rgb565((unsigned)((s->color >> 11) * k + 0.5f),
        (unsigned)(((s->color >> 5) & 63u) * k + 0.5f), (unsigned)((s->color & 31u) * k + 0.5f));
    const uint16_t color = sb_surface_finish(m, n, s->color, lit);
    return sb_surface_pixel(m, n, s->u, s->v, s->color, color, &s->alpha);
}

static inline disk_pixel_t disk_sample(float dx, float dy, float distance,
                                               float tangent, float aa,
                                               const sb_texture_t *tex, float spin,
                                               uint16_t tint, const sb_material_t *m)
{
    const float rr = dx * dx + dy * dy;
    const float inside = 1.0f - rr;
    const float coverage = 0.5f + inside * aa;
    if (coverage <= 0.0f)
        return (disk_pixel_t){0};
    /* Intersect the unnormalised ray (dx*tan, dy*tan, 1) with a sphere
     * centred on the disc axis. The discriminant is r*r*(1 - dx? - dy?).
     * Eliminating t from the normal's z avoids cancellation as r/d tends to 0. */
    const float root = sb_sqrt_unit(inside);
    const float radial = rr < 1.0f ? rr : 1.0f;
    const float spread = (distance - tangent * root) / (1.0f + radial * tangent * tangent);
    disk_pixel_t s = {.nx = dx * spread, .ny = dy * spread,
        .nz = -root - radial * tangent * spread,
        .alpha = coverage >= 1.0f ? 32u : (unsigned)(coverage * 32.0f),
        .color = tint};
    if (m->surface) {
        unsigned u, v;
        sb_material_uv(m, (sb_vec3_t){s.nx, s.ny, s.nz}, spin, &u, &v);
        s.u = (uint16_t)u;
        s.v = (uint16_t)v;
        if (tex) s.color = sb_texel_uv(tex, u, v);
    } else if (tex) {
        sb_vec3_t n = {s.nx, s.ny, s.nz};
        if (m->world_map)
            n = sb_world_normal(m->view, n);
        s.color = sb_texture_surface(tex, n.x, n.y, n.z, spin);
    }
    if (m->climate.freeze > 0.0f || m->climate.dry > 0.0f)
        s.color = sb_climate_albedo(m, (sb_vec3_t){s.nx, s.ny, s.nz}, s.color);
    return s;
}

static void draw_tidal_disk(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                            float sx, float sy, float rpx, float distance, float tangent,
                            float aa, const sb_texture_t *tex, float spin, uint16_t tint,
                            const sb_material_t *m)
{
    const float inv_r = 1.0f / rpx;
    const float limit = 1.0f + .5f / aa;
    /* Solve the ellipse for each scanline using the same quadratic as the
     * pixel coverage. The principal-axis bounding box wastes most of its
     * samples on sky when a long tidal axis is diagonal. */
    const float xx = m->tide_xx, xy = m->tide_xy, yy = m->tide_yy;
    const float inv_a = 1.0f / (xx * xx + xy * xy);
    const float offset = (xx + yy) * xy * inv_a;
    const float determinant = xx * yy - xy * xy;
    const float stretch_y = determinant * determinant * inv_a;
    const float extent = rpx * sqrtf(limit / stretch_y);
    const int y0 = (int)fmaxf(0.0f, floorf(sy - extent));
    const int y1 = (int)fminf((float)vp->h, ceilf(sy + extent));
    for (int y = y0; y < y1; ++y) {
        uint16_t *row = pixels + (size_t)(vp->y + y) * stride + vp->x;
        const float dy = (sy - (float)y - 0.5f) * inv_r;
        const float remain = limit - stretch_y * dy * dy;
        if (remain <= 0.0f)
            continue;
        const float center = sx - rpx * offset * dy;
        const float span = rpx * sqrtf(remain * inv_a);
        int x = (int)fmaxf(0.0f, ceilf(center - span - .5f));
        const int end = (int)fminf((float)vp->w, floorf(center + span + .5f));
#if SB_HAVE_AIE
        for (; x + 4 <= end; x += 4) {
            disk_pixel_t samples[4];
            for (unsigned i = 0; i < 4; ++i) {
                const float dx = ((float)x + (float)i + .5f - sx) * inv_r;
                samples[i] = disk_sample(xx * dx + xy * dy, xy * dx + yy * dy,
                                         distance, tangent, aa, tex, spin, tint, m);
            }
            cover4(row + x, samples, m);
        }
#endif
        for (; x < end; ++x) {
            const float dx = ((float)x + 0.5f - sx) * inv_r;
            disk_pixel_t sample = disk_sample(xx * dx + xy * dy, xy * dx + yy * dy,
                                              distance, tangent, aa, tex, spin, tint, m);
            if (sample.alpha) {
                const uint16_t color = shade1(&sample, m);
                row[x] = sb_cover565(row[x], color, sample.alpha);
            }
        }
    }
}

static void draw_shard(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                        float sx, float sy, float rpx, const sb_body_t *body,
                        const sb_material_t *material)
{
    sb_shard_view_t shard;
    sb_prepare_shard(&shard, body, material, rpx);
    if (rpx < .95f) {
        const int x = (int)floorf(sx), y = (int)floorf(sy);
        if ((unsigned)x < vp->w && (unsigned)y < vp->h) {
            uint16_t *pixel = pixels + (size_t)(vp->y + y) * stride + vp->x + x;
            const uint16_t dot = sb_blend565(shard.center[0], shard.ember, (unsigned)(22.0f * shard.heat));
            *pixel = sb_cover565(*pixel, dot, 22u);
        }
        return;
    }
    const float bound = SB_SHARD_REACH * rpx + 1.0f, inv = 1.0f / rpx;
    const int y0 = (int)fmaxf(0.0f, floorf(sy - bound));
    const int y1 = (int)fminf((float)vp->h, ceilf(sy + bound));
    for (int y = y0; y < y1; ++y) {
        const float offset = sy - y - .5f;
        const float span = sqrtf(fmaxf(0.0f, bound * bound - offset * offset));
        const int x0 = (int)fmaxf(0.0f, floorf(sx - span));
        const int x1 = (int)fminf((float)vp->w, ceilf(sx + span));
        uint16_t *row = pixels + (size_t)(vp->y + y) * stride + vp->x;
        for (int x = x0; x < x1; ++x) {
            uint16_t color;
            const unsigned alpha = sb_shard_sample(&shard, (x + .5f - sx) * inv, offset * inv, &color);
            if (alpha)
                row[x] = sb_cover565(row[x], color, alpha);
        }
    }
}

static void draw_sphere(const sb_view_t *v, sb_vec3_t center, float radius,
                        uint16_t *pixels, unsigned stride,
                        const sb_viewport_t *vp, float mass,
                        const sb_texture_t *tex, float spin, float edge_width,
                        const sb_material_t *m, const sb_body_t *shard)
{
    float vx, vy, vz;
    sb_view_local(v, center, &vx, &vy, &vz);
    const float limb2 = vx * vx + vy * vy + vz * vz - radius * radius;
    if (!(vz > 1e-4f && limb2 > 1e-6f))
        return;
    const float focal = ((float)vp->h * 0.5f) / v->tan_half;
    const float tangent = radius / sqrtf(limb2);
    const float distance = sqrtf(1.0f + tangent * tangent);
    const float rpx = tangent * focal;
    const float sx = (vx / (vz * v->tan_half * v->aspect) + 1.0f) * (0.5f * vp->w);
    const float sy = (1.0f - vy / (vz * v->tan_half)) * (0.5f * vp->h);
    const float reach = shard ? SB_SHARD_REACH * rpx : fmaxf(1.0f, m->tide_reach) * rpx;
    if (sx + reach < -1.0f || sy + reach < -1.0f ||
        sx - reach > vp->w || sy - reach > vp->h)
        return;
    if (shard) {
        draw_shard(pixels, stride, vp, sx, sy, rpx, shard, m);
        return;
    }
    unsigned r, g, b;
    body_tint(mass, &r, &g, &b);
    const uint16_t tint = m->type == SB_TYPE_BLACKHOLE ? 0u :
        (m->type == SB_TYPE_STAR ? 0xffafu : sb_impact_debris_albedo(pack_rgb565(r, g, b), m->fragment));
    if (rpx < 0.8f) {
        const int x = (int)floorf(sx);
        const int y = (int)floorf(sy);
        if ((unsigned)x < vp->w && (unsigned)y < vp->h)
            pixels[(size_t)(vp->y + y) * stride + vp->x + x] = tint;
        return;
    }
    if (tex && (!tex->pixels || !tex->width || !tex->height))
        tex = NULL;
    const float inv_r = 1.0f / rpx;
    const float aa = rpx * (0.5f / edge_width);
    if (m->tide_reach > 1.0f) {
        draw_tidal_disk(pixels, stride, vp, sx, sy, rpx, distance, tangent, aa, tex, spin, tint, m);
        return;
    }
    const int y0 = (int)fmaxf(0.0f, floorf(sy - rpx - 1.0f));
    const int y1 = (int)fminf((float)vp->h, ceilf(sy + rpx + 1.0f));
    const float limit = 1.0f + 1.0f / (2.0f * aa);
    for (int y = y0; y < y1; ++y) {
        const float dy = (sy - (float)y - 0.5f) * inv_r;
        const float span2 = limit - dy * dy;
        if (!(span2 > 0.0f))
            continue;
        const float span = rpx * sqrtf(span2);
        int x = (int)fmaxf(0.0f, ceilf(sx - span - 0.5f));
        const int end = (int)fminf((float)vp->w, floorf(sx + span + 0.5f));
        uint16_t *row = pixels + (size_t)(vp->y + y) * stride + vp->x;
#if SB_HAVE_AIE
        for (; x + 4 <= end; x += 4) {
            disk_pixel_t samples[4];
            for (unsigned i = 0; i < 4; ++i) {
                const float dx = ((float)x + (float)i + 0.5f - sx) * inv_r;
                samples[i] = disk_sample(dx, dy, distance, tangent, aa, tex, spin, tint, m);
            }
            cover4(row + x, samples, m);
        }
#endif
        for (; x < end; ++x) {
            const float dx = ((float)x + 0.5f - sx) * inv_r;
            disk_pixel_t s = disk_sample(dx, dy, distance, tangent, aa, tex, spin, tint, m);
            if (s.alpha) {
                const uint16_t shaded = shade1(&s, m);
                row[x] = sb_cover565(row[x], shaded, s.alpha);
            }
        }
    }
}

static inline uint32_t unpack_quarter(uint16_t color)
{
    return (color | ((uint32_t)color << 16)) & 0x07e0f81fu;
}

static inline uint16_t mix_quarter_packed(uint32_t x, uint32_t y)
{
    const uint32_t mid = (x + ((y - x + 0x00401002u) >> 2)) & 0x07e0f81fu;
    return (uint16_t)(mid | (mid >> 16));
}

static inline uint16_t mix_quarter(uint16_t a, uint16_t b)
{
    return mix_quarter_packed(unpack_quarter(a), unpack_quarter(b));
}

typedef struct { unsigned first, end; } sample_span_t;

static sample_span_t expand_row(uint16_t *row, const uint16_t *source, unsigned width,
                               uint16_t sky)
{
    const unsigned count = (width + 1u) / 2u;
    const uint32_t sky_pair = (uint32_t)sky * 0x10001u;
    unsigned lo = 0, hi = count;
#if defined(__GNUC__) || defined(__clang__)
    typedef uint32_t word_alias_t __attribute__((may_alias));
    if (((uintptr_t)source & 3u) == 0u) {
        const word_alias_t *pairs = (const word_alias_t *)source;
        while (lo + 2u <= hi && pairs[lo >> 1] == sky_pair)
            lo += 2u;
    }
#else
    (void)sky_pair;
#endif
    while (lo < hi && source[lo] == sky)
        ++lo;
    if (lo == hi) {
        sb_fill565(row, width, sky);
        return (sample_span_t){width, 0};
    }
    while (hi > lo + 1u && source[hi - 1u] == sky)
        --hi;
    const unsigned start = lo ? lo - 1u : 0u;
    const unsigned stop = hi < count ? hi + 1u : hi;
    unsigned x = start * 2u;
    const unsigned end = stop * 2u < width ? stop * 2u : width;
    sb_fill565(row, x, sky);
    uint32_t left = unpack_quarter(source[start ? start - 1u : start]);
    uint32_t middle = unpack_quarter(source[start]);
    for (unsigned c = start; c < stop; ++c) {
        const uint32_t right = c + 1u < count ? unpack_quarter(source[c + 1u]) : middle;
        row[x++] = mix_quarter_packed(middle, left);
        if (x < end)
            row[x++] = mix_quarter_packed(middle, right);
        left = middle;
        middle = right;
    }
    sb_fill565(row + end, width - end, sky);
    return (sample_span_t){start * 2u, end};
}

#if SB_HAVE_AIE
static inline void quarter8(aie_vint16_t a, aie_vint16_t b, aie_vint16_t rounding,
                             aie_vuint16_t *upper, aie_vuint16_t *lower)
{
    const aie_vint16_t common = _aie_addh(_aie_addh(a, b), rounding);
    *upper = _aie_srlih((aie_vuint16_t)_aie_addh(_aie_sllih(a, 1), common), 2);
    *lower = _aie_srlih((aie_vuint16_t)_aie_addh(_aie_sllih(b, 1), common), 2);
}

static inline aie_vint16_t red_blue8(aie_vuint16_t v)
{
    /* Five blue bits and five red bits in one lane. The gap also fits the
     * largest weighted blue sum (126), so the channel arithmetic is exact. */
    const aie_vuint16_t blue = (aie_vuint16_t)_aie_lih(31);
    const aie_vuint16_t red = (aie_vuint16_t)_aie_mfcpuh((int16_t)0xf800u);
    return (aie_vint16_t)_aie_orh(_aie_andh(v, blue), _aie_srlih(_aie_andh(v, red), 3));
}

static inline aie_vuint16_t pack_quarters8(aie_vuint16_t rb, aie_vuint16_t green)
{
    const aie_vuint16_t red = _aie_andh(rb, (aie_vuint16_t)_aie_mfcpuh(0x1f00));
    const aie_vuint16_t blue = _aie_andh(rb, (aie_vuint16_t)_aie_lih(31));
    return _aie_orh(blue, _aie_orh((aie_vuint16_t)_aie_sllih((aie_vint16_t)red, 3),
                                    (aie_vuint16_t)_aie_sllih((aie_vint16_t)green, 5)));
}
#endif

static void mix_rows(uint16_t *upper, uint16_t *lower, const uint16_t *a, const uint16_t *b,
                     unsigned first, unsigned end)
{
    unsigned x = first;
#if SB_HAVE_AIE
    if (!(((uintptr_t)(upper + first) | (uintptr_t)(lower + first)) & 15u)) {
        for (; x + 8u <= end; x += 8u) {
            const sb_rgb8_t va = *(const sb_rgb8_t *)(a + x);
            const sb_rgb8_t vb = *(const sb_rgb8_t *)(b + x);
            const aie_vuint16_t greens = (aie_vuint16_t)_aie_lih(63);
            aie_vuint16_t up_rb, low_rb, up_g, low_g;
            quarter8(red_blue8(va), red_blue8(vb), _aie_mfcpuh(0x0202), &up_rb, &low_rb);
            quarter8((aie_vint16_t)_aie_andh(_aie_srlih(va, 5), greens),
                     (aie_vint16_t)_aie_andh(_aie_srlih(vb, 5), greens), _aie_lih(2), &up_g, &low_g);
            *(sb_rgb8_t *)(upper + x) = pack_quarters8(up_rb, up_g);
            *(sb_rgb8_t *)(lower + x) = pack_quarters8(low_rb, low_g);
        }
    }
#endif
    for (; x < end; ++x) {
        upper[x] = mix_quarter(a[x], b[x]);
        lower[x] = mix_quarter(b[x], a[x]);
    }
}

uint16_t *sb_sample_storage(void)
{
    static _Alignas(16) uint16_t samples[SB_RENDER_SCRATCH];
    return samples;
}

/* Reconstruct the 1/3 impact grid with three equally spaced display samples
 * between coarse pixel centers. Mix the two outside rows in RGB565. */
static void expand_thirds(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                           const uint16_t *samples, unsigned tw, unsigned th, uint16_t sky)
{
    static _Alignas(16) uint16_t lines[2][512];
    const size_t bytes = vp->w * sizeof(uint16_t);
    uint16_t *dst = pixels + (size_t)vp->y * stride + vp->x;
    unsigned previous_left = vp->w, previous_right = 0u;
    for (unsigned y = 0; y < th; ++y) {
        uint16_t *current = lines[y & 1u], *previous = lines[(y ^ 1u) & 1u];
        const uint16_t *sample = samples + (size_t)y * tw;
        const unsigned center = 3u * y + 1u;
        unsigned first = 0, last = tw;
        while (first < tw && sample[first] == sky)
            ++first;
        while (last > first && sample[last - 1u] == sky)
            --last;
        const unsigned left = first == last ? vp->w : first ? first * 3u - 1u : 0u;
        const unsigned end = last * 3u + 1u;
        const unsigned right = first < last ? (end < vp->w ? end : vp->w) : 0u;
        sb_fill565(current, left, sky);
        if (first < last) {
            if (first)
                current[left] = sb_blend565(sky, sample[first], 11u);
            for (unsigned i = first; i < last; ++i) {
                const uint16_t color = sample[i];
                const unsigned x = i * 3u;
                current[x] = i ? sb_blend565(color, sample[i - 1u], 11u) : color;
                if (x + 1u < right)
                    current[x + 1u] = color;
                if (x + 2u < right)
                    current[x + 2u] = i + 1u < tw ? sb_blend565(color, sample[i + 1u], 11u) : color;
            }
            if (last * 3u < right)
                current[last * 3u] = sb_blend565(sky, sample[last - 1u], 11u);
            sb_fill565(current + right, vp->w - right, sky);
        }
        if (!y) {
            memcpy(dst, current, bytes);
        } else {
            uint16_t *upper = dst + (size_t)(center - 2u) * stride;
            uint16_t *lower = upper + stride;
            const unsigned from = left < previous_left ? left : previous_left;
            const unsigned to = right > previous_right ? right : previous_right;
            sb_fill565(upper, from, sky);
            sb_fill565(lower, from, sky);
            for (unsigned x = from; x < to; ++x) {
                upper[x] = sb_blend565(previous[x], current[x], 11u);
                lower[x] = sb_blend565(current[x], previous[x], 11u);
            }
            if (to) {
                sb_fill565(upper + to, vp->w - to, sky);
                sb_fill565(lower + to, vp->w - to, sky);
            }
        }
        previous_left = left;
        previous_right = right;
        if (center < vp->h)
            memcpy(dst + (size_t)center * stride, current, bytes);
        if (y + 1u == th && center + 1u < vp->h)
            memcpy(dst + (size_t)(center + 1u) * stride, current, bytes);
    }
}

void sb_expand_samples(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                       const uint16_t *samples, unsigned tw, unsigned th,
                       unsigned scale, uint16_t sky)
{
    uint16_t *dst = pixels + (size_t)vp->y * stride + vp->x;
    if (scale == 3u && vp->w <= 512u) {
        expand_thirds(pixels, stride, vp, samples, tw, th, sky);
        return;
    }
    if (scale == 2u && vp->w <= 512u) {
        /* Pixel centers are at ?1/4 coarse texel. Cache the horizontal
         * filter and write uniform sky outside the union of its two spans. */
        static _Alignas(16) uint16_t lines[2][512];
        sample_span_t prev_span = expand_row(lines[0], samples, vp->w, sky);
        memcpy(dst, lines[0], vp->w * sizeof(uint16_t));
        for (unsigned y = 1u; y < th; ++y) {
            uint16_t *current = lines[y & 1u], *previous = lines[(y - 1u) & 1u];
            const sample_span_t curr_span = expand_row(current, samples + (size_t)y * tw, vp->w, sky);
            const unsigned first = prev_span.first < curr_span.first ? prev_span.first : curr_span.first;
            const unsigned end = prev_span.end > curr_span.end ? prev_span.end : curr_span.end;
            uint16_t *upper = dst + (size_t)(y * 2u - 1u) * stride, *lower = upper + stride;
            if (!end) {
                sb_fill565(upper, vp->w, sky);
                sb_fill565(lower, vp->w, sky);
            } else {
                const unsigned start = first & ~7u;
                sb_fill565(upper, start, sky);
                sb_fill565(lower, start, sky);
                mix_rows(upper, lower, previous, current, start, end);
                sb_fill565(upper + end, vp->w - end, sky);
                sb_fill565(lower + end, vp->w - end, sky);
            }
            prev_span = curr_span;
        }
        if ((vp->h & 1u) == 0u)
            memcpy(dst + (size_t)(vp->h - 1u) * stride, lines[(th - 1u) & 1u],
                   vp->w * sizeof(uint16_t));
        return;
    }
    /* Retain the generic reduced-resolution API for host callers. */
    for (unsigned y = 0; y < vp->h; ++y) {
        const uint16_t *src = samples + (size_t)(y / scale) * tw;
        for (unsigned x = 0; x < vp->w; x += scale) {
            const unsigned span = scale < vp->w - x ? scale : vp->w - x;
            sb_fill565(dst + x, span, *src++);
        }
        dst += stride;
    }
}

/* Painter's order: farthest first, so a nearer body wins. SANDBOX_MAX_BODIES is
 * small enough that an insertion sort of indices costs nothing next to the pixel
 * work. */
static unsigned depth_order(const sb_view_t *v, const sb_world_t *world,
                            unsigned *order, float *depth)
{
    unsigned n = 0;
    for (unsigned i = 0; i < world->count && n < SANDBOX_MAX_BODIES; ++i) {
        float vz = 0.0f;
        sb_view_local(v, world->bodies[i].pos, NULL, NULL, &vz);
        depth[n] = vz;
        order[n] = i;
        ++n;
    }
    for (unsigned i = 1; i < n; ++i) {
        const unsigned key = order[i];
        const float key_depth = depth[i];
        unsigned j = i;
        while (j > 0u && depth[j - 1u] < key_depth) {
            order[j] = order[j - 1u];
            depth[j] = depth[j - 1u];
            --j;
        }
        order[j] = key;
        depth[j] = key_depth;
    }
    return n;
}

/* Simulated seconds, set once per frame by the caller.
 *
 * The renderer needs a clock for the surface spin, and it must be the *simulated*
 * clock: deriving the phase from a frame counter would make the planet stop
 * turning whenever the physics is paused, and would make two captures of the same
 * simulation state disagree. Passed in rather than read, so the renderer stays a
 * pure function of its inputs and the host regression can pose an exact frame. */
static float s_sim_seconds;

void sb_render_set_sim_seconds(float seconds)
{
    if (isfinite(seconds) && seconds >= 0.0f)
        s_sim_seconds = seconds;
}

void sb_render_impostors_view(const sb_world_t *world, const sb_camera_t *cam,
                              uint16_t *pixels, unsigned stride,
                              const sb_viewport_t *vp, uint16_t sky)
{
    sb_render_impostors_scaled(world, cam, pixels, stride, vp, sky, 1u);
}

static void render_impostors(const sb_world_t *world, const sb_camera_t *cam,
                              uint16_t *pixels, unsigned stride,
                              const sb_viewport_t *vp, uint16_t sky,
                              unsigned scale, int saver, unsigned opacity)
{
    if (!pixels || !vp || vp->w == 0u || vp->h == 0u)
        return;
    if (scale == 0u)
        scale = 1u;

    if (!world || !cam || world->count == 0u) {
        sb_clear_view(pixels, stride, vp, sky);
        return;
    }

    const unsigned tw = (vp->w - 1u) / scale + 1u;
    const unsigned th = (vp->h - 1u) / scale + 1u;
    uint16_t *scratch = sb_sample_storage();
    sb_viewport_t sample_view = *vp;
    uint16_t *target = pixels;
    unsigned target_stride = stride;
    if (scale > 1u && (size_t)tw * th <= SB_RENDER_SCRATCH) {
        sample_view = (sb_viewport_t){.w = tw, .h = th};
        target = scratch;
        target_stride = tw;
    } else {
        scale = 1u;
    }
    sb_clear_view(target, target_stride, &sample_view, sky);

    sb_view_t v;
    sb_view_build(cam, &v);
    if (!saver)
        sb_draw_hz(world, &v, target, target_stride, &sample_view);
    sb_texture_init();
    if (!saver)
        sb_stage_high_texture(world);
    unsigned order[SANDBOX_MAX_BODIES];
    float depth[SANDBOX_MAX_BODIES];
    const unsigned n = depth_order(&v, world, order, depth);
    const float focal = (0.5f * vp->h) / v.tan_half;
    for (unsigned k = 0; k < n; ++k) {
        const unsigned idx = order[k];
        const sb_body_t *b = &world->bodies[idx];
        const sb_vec3_t center = sb_render_center(b);
        const float radius = sb_body_render_radius(b);
        if (!(radius > 0.0f))
            continue;
        const float x = center.x - v.eye.x, y = center.y - v.eye.y, z = center.z - v.eye.z;
        const float depth_z = x * v.fwd[0] + y * v.fwd[1] + z * v.fwd[2];
        const float rpx = depth_z > 1e-4f ? radius * focal / depth_z : 0.0f;
        const sb_body_t *shard = sb_body_is_shard(b) && b->shatter.duration == 0.0f ? b : NULL;
        const sb_texture_t *tex = shard ? NULL : sb_body_texture(b, rpx, 0);
        sb_material_t material = sb_material(world, idx, &v);
        if (rpx < 8.0f) material.surface = NULL;
        const float spin = sb_surface_spin(b, s_sim_seconds, material.world_map);
        if (material.surface && rpx > 120.0f) sb_prepare_surface_atlas(&material, tex, spin);
        draw_sphere(&v, center, radius, target, target_stride, &sample_view, b->mass,
                    tex, spin, 1.0f / (float)scale, &material, shard);
    }
    sb_render_effects(world, &v, target, target_stride, &sample_view, !saver);
    if (opacity < 32u) {
        for (unsigned y = 0; y < sample_view.h; ++y) {
            uint16_t *row = target + (size_t)(sample_view.y + (int)y) * target_stride + sample_view.x;
            for (unsigned x = 0; x < sample_view.w; ++x) {
                if (row[x] != sky)
                    row[x] = sb_blend565(sky, row[x], opacity);
            }
        }
    }
    if (scale > 1u)
        sb_expand_samples(pixels, stride, vp, scratch, tw, th, scale, sky);
}

void sb_render_impostors_scaled(const sb_world_t *world, const sb_camera_t *cam,
                                uint16_t *pixels, unsigned stride,
                                const sb_viewport_t *vp, uint16_t sky, unsigned scale)
{
    render_impostors(world, cam, pixels, stride, vp, sky, scale, 0, 32u);
}

void sb_render_saver(const sb_world_t *world, const sb_camera_t *cam,
                       uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                       uint16_t sky, unsigned opacity)
{
    render_impostors(world, cam, pixels, stride, vp, sky, 2u, 1, opacity);
}

void sb_render_impostors(const sb_world_t *world, const sb_camera_t *cam,
                         uint16_t *pixels, unsigned w_px, unsigned h_px,
                         uint16_t sky)
{
    const sb_viewport_t vp = {.x = 0, .y = 0, .w = w_px, .h = h_px};
    sb_render_impostors_scaled(world, cam, pixels, w_px, &vp, sky, 1u);
}

float sb_coverage(const sb_world_t *world, const sb_camera_t *cam,
                  unsigned w_px, unsigned h_px)
{
    if (!world || !cam || w_px == 0u || h_px == 0u || world->count == 0u)
        return 0.0f;

    sb_view_t v;
    sb_view_build(cam, &v);

    const float focal = ((float)h_px * 0.5f) / v.tan_half;
    const float frame_area = (float)w_px * (float)h_px;

    /* Sum the disc areas rather than rasterising: two overlapping discs count
     * twice, which is why the result is clamped. For a coverage decision that
     * over-estimate is the safe direction -- it favours the detailed path. */
    float covered = 0.0f;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        const float radius = sb_body_render_radius(b);
        if (!(radius > 0.0f))
            continue;
        float x, y, z;
        sb_view_local(&v, b->pos, &x, &y, &z);
        if (!sb_view_sphere_visible(&v, x, y, z, radius))
            continue;
        if (z <= radius)
            return 1.0f;
        const float rpx = radius * focal / z;
        if (!(rpx > 0.0f))
            continue;
        covered += 3.14159265f * rpx * rpx;
        if (covered >= frame_area)
            return 1.0f;
    }

    const float ratio = covered / frame_area;
    return ratio > 1.0f ? 1.0f : ratio;
}

/* Enter high, leave low. A single threshold would let a camera sitting on it
 * flip path every frame, which reads as shimmer. */
static const float k_enter_coverage = 0.22f;
static const float k_leave_coverage = 0.18f;

static int s_on_impostor_path = 0;

float sb_path_threshold_enter(void) { return k_enter_coverage; }
float sb_path_threshold_leave(void) { return k_leave_coverage; }

void sb_path_reset(void) { s_on_impostor_path = 0; }

sb_path_t sb_path_for_coverage(float coverage)
{
    if (s_on_impostor_path) {
        /* Already detailed: only fall back once coverage is clearly lower. */
        if (coverage < k_leave_coverage)
            s_on_impostor_path = 0;
    } else {
        if (coverage >= k_enter_coverage)
            s_on_impostor_path = 1;
    }
    return s_on_impostor_path ? SB_PATH_IMPOSTOR : SB_PATH_NEAR;
}

/* Per-pixel sphere hit for the near path.
 *
 * Walks each body's screen-space disc and, for pixels inside it, reconstructs
 * the sphere normal and shades it. This is the same geometry the impostor path
 * uses; the difference is that here it is the only cost, so it can afford a few
 * more terms when the frame is dominated by one body. It exists as a separate
 * routine so the two paths can diverge later without touching the cheap path.
 */
void sb_render_frame(const sb_world_t *world, const sb_camera_t *cam,
                     uint16_t *pixels, unsigned w_px, unsigned h_px,
                     uint16_t sky)
{
    const sb_viewport_t vp = {.x = 0, .y = 0, .w = w_px, .h = h_px};
    sb_render_frame_view(world, cam, pixels, w_px, &vp, sky);
}

void sb_render_frame_view(const sb_world_t *world, const sb_camera_t *cam,
                          uint16_t *pixels, unsigned stride,
                          const sb_viewport_t *vp, uint16_t sky)
{
    if (!pixels || !vp || vp->w == 0u || vp->h == 0u)
        return;

    const float coverage = sb_coverage(world, cam, vp->w, vp->h);
    const sb_path_t path = sb_path_for_coverage(coverage);

    /* Both paths now go through the same impostor kernel: the near path's extra
     * detail is the bounding-box culling and the higher internal resolution it
     * can then afford, both of which live in sandbox_ray.c. Keeping this entry
     * point as a path *selector* rather than a second renderer is what stops the
     * two from drifting again. */
    const unsigned scale = (path == SB_PATH_IMPOSTOR) ? 1u : 2u;
    sb_render_impostors_scaled(world, cam, pixels, stride, vp, sky, scale);
}

/* Orbit history stays in world coordinates across camera changes. */
#define SB_TRAIL_MIN_INTERVAL 0.02f
#define SB_TRAIL_INTERVAL 0.08f

void sb_trails_clear(sb_trails_t *t)
{
    if (!t)
        return;
    t->since_sample = 0.0f;
    t->saver = 0;
    for (unsigned i = 0; i < SANDBOX_MAX_BODIES; ++i) {
        t->trail[i].count = t->trail[i].head = 0;
        t->trail[i].body_id = t->trail[i].anchor_id = 0;
        t->trail[i].sample_age = 0.0f;
    }
}

/* A close moon's true path around its parent is easier to read in the
 * parent's frame. Moving a past position with its parent removes the
 * cycloid that appears when two separate orbits are projected together. */
static uint32_t trail_anchor(const sb_world_t *world, unsigned index)
{
    const sb_body_t *b = &world->bodies[index];
    if (sb_body_type(b) != SB_TYPE_ROCK && sb_body_type(b) != SB_TYPE_MOON)
        return 0;
    float strongest = 0.0f;
    const sb_body_t *anchor = NULL;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *p = &world->bodies[i];
        if (p->mass < 12.0f * b->mass)
            continue;
        const sb_vec3_t d = {b->pos.x - p->pos.x, b->pos.y - p->pos.y, b->pos.z - p->pos.z};
        const float r2 = sb_dot3(d, d);
        const float pull = p->mass / fmaxf(r2, 1e-6f);
        if (pull > strongest) {
            strongest = pull;
            anchor = p;
        }
    }
    return anchor && (anchor->type == SB_TYPE_EARTH || anchor->type == SB_TYPE_MARS)
        ? anchor->id : 0;
}

void sb_trails_sample(sb_trails_t *t, const sb_world_t *world, float dt)
{
    if (!t || !world || !(dt > 0.0f))
        return;
    t->since_sample += dt;
    if (t->since_sample + 1e-6f < (t->saver ? .12f : SB_TRAIL_MIN_INTERVAL))
        return;
    const float interval = t->since_sample;
    t->since_sample = 0.0f;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *body = &world->bodies[i];
        sb_trail_t *tr = &t->trail[i];
        if (t->saver && body->fragment) {
            tr->count = 0;
            tr->body_id = 0;
            continue;
        }
        int parent = sb_find_body(world, tr->anchor_id);
        if (body->id != tr->body_id || (tr->anchor_id && parent < 0)) {
            tr->head = tr->count = 0;
            tr->body_id = body->id;
            tr->anchor_id = trail_anchor(world, i);
            parent = sb_find_body(world, tr->anchor_id);
        }
        sb_vec3_t pos = body->pos, vel = body->vel;
        if (parent >= 0) {
            const sb_body_t *anchor = &world->bodies[parent];
            pos = (sb_vec3_t){pos.x - anchor->pos.x, pos.y - anchor->pos.y, pos.z - anchor->pos.z};
            vel = (sb_vec3_t){vel.x - anchor->vel.x, vel.y - anchor->vel.y, vel.z - anchor->vel.z};
        }
        tr->sample_age += interval;
        if (!t->saver && tr->count && tr->sample_age + 1e-6f < SB_TRAIL_INTERVAL) {
            const sb_vec3_t prev = tr->sample_velocity;
            const float projection = sb_dot3(prev, vel);
            const float both = sb_dot3(prev, prev) * sb_dot3(vel, vel);
            /* Sample a turn of about three degrees without an acos or a sqrt. */
            if (projection >= 0.0f && projection * projection >= 0.9973f * both)
                continue;
        }
        tr->sample_age = 0.0f;
        tr->sample_velocity = vel;
        tr->point[tr->head] = pos;
        tr->head = (uint8_t)((tr->head + 1u) % SB_TRAIL_POINTS);
        if (tr->count < SB_TRAIL_POINTS)
            ++tr->count;
    }
}

typedef struct {
    float x, y, radius2, front;
} trail_mask_t;

static unsigned trail_masks(const sb_view_t *v, const sb_world_t *world,
                            const sb_viewport_t *vp, trail_mask_t *masks)
{
    const float f = (float)vp->h * .5f / v->tan_half;
    unsigned count = 0;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        const float radius = sb_body_render_radius(b);
        float vx, vy, vz;
        sb_view_local(v, b->pos, &vx, &vy, &vz);
        if (!sb_view_sphere_visible(v, vx, vy, vz, radius) || vz <= radius)
            continue;
        const float limb2 = vx * vx + vy * vy + vz * vz - radius * radius;
        const float r = f * radius / sqrtf(limb2);
        if (r < 3.0f)
            continue;
        float px, py, depth;
        sb_view_project(v, b->pos, vp->w, vp->h, &px, &py, &depth);
        const float front = b->type == SB_TYPE_BLACKHOLE ? 0.0f : depth - radius;
        masks[count++] = (trail_mask_t){px, py, r * r, front};
    }
    return count;
}

static inline void trail_pixel(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                               int x, int y, uint16_t color, unsigned alpha,
                               const trail_mask_t *masks, unsigned n, float depth)
{
    if ((unsigned)x >= vp->w || (unsigned)y >= vp->h || alpha == 0u)
        return;
    for (unsigned i = 0; i < n; ++i) {
        const float dx = x - masks[i].x, dy = y - masks[i].y;
        if (depth > masks[i].front && dx * dx + dy * dy < masks[i].radius2)
            return;
    }
    uint16_t *target = pixels + (size_t)(vp->y + y) * stride + vp->x + x;
    *target = sb_blend565(*target, color, alpha);
}

static int clip_edge(float direction, float margin, float *start, float *stop)
{
    if (direction == 0.0f)
        return margin >= 0.0f;
    const float t = margin / direction;
    if (direction < 0.0f) {
        if (t > *stop) return 0;
        if (t > *start) *start = t;
    } else {
        if (t < *start) return 0;
        if (t < *stop) *stop = t;
    }
    return 1;
}

static void trail_line(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                       float x0, float y0, float x1, float y1, uint16_t color,
                       unsigned alpha, const trail_mask_t *masks, unsigned n, float depth)
{
    float dx = x1 - x0, dy = y1 - y0;
    if (x0 < 0 || x1 >= vp->w || x1 < 0 || x0 >= vp->w ||
        y0 < 0 || y1 >= vp->h || y1 < 0 || y0 >= vp->h) {
        float a = 0.0f, b = 1.0f;
        if (!clip_edge(-dx, x0, &a, &b) || !clip_edge(dx, (float)vp->w - 1.0f - x0, &a, &b) ||
            !clip_edge(-dy, y0, &a, &b) || !clip_edge(dy, (float)vp->h - 1.0f - y0, &a, &b))
            return;
        x0 += a * dx;
        y0 += a * dy;
        x1 = x0 + (b - a) * dx;
        y1 = y0 + (b - a) * dy;
        dx = x1 - x0;
        dy = y1 - y0;
    }
    const float xmin = fminf(x0, x1) - 1.0f, xmax = fmaxf(x0, x1) + 1.0f;
    const float ymin = fminf(y0, y1) - 1.0f, ymax = fmaxf(y0, y1) + 1.0f;
    trail_mask_t nearby[SANDBOX_MAX_BODIES];
    unsigned near_count = 0u;
    for (unsigned i = 0; i < n; ++i) {
        if (depth <= masks[i].front)
            continue;
        const float mx = fmaxf(xmin - masks[i].x, fmaxf(0.0f, masks[i].x - xmax));
        const float my = fmaxf(ymin - masks[i].y, fmaxf(0.0f, masks[i].y - ymax));
        if (mx * mx + my * my < masks[i].radius2)
            nearby[near_count++] = masks[i];
    }
    const int vertical = fabsf(dy) > fabsf(dx);
    float from = vertical ? y0 : x0, to = vertical ? y1 : x1;
    float m0 = vertical ? x0 : y0, m1 = vertical ? x1 : y1;
    if (to < from) {
        const float saved = from, minor = m0;
        from = to; to = saved;
        m0 = m1; m1 = minor;
    }
    const float span = to - from;
    if (span < .12f)
        return;
    const float slope = (m1 - m0) / span;
    const int start = (int)ceilf(from), end = (int)ceilf(to);
    for (int j = start; j < end; ++j) {
        const float v = m0 + ((float)j - from) * slope;
        const int m = (int)floorf(v);
        const unsigned second = (unsigned)((v - (float)m) * alpha);
        if (vertical) {
            trail_pixel(pixels, stride, vp, m, j, color, alpha - second, nearby, near_count, depth);
            trail_pixel(pixels, stride, vp, m + 1, j, color, second, nearby, near_count, depth);
        } else {
            trail_pixel(pixels, stride, vp, j, m, color, alpha - second, nearby, near_count, depth);
            trail_pixel(pixels, stride, vp, j, m + 1, color, second, nearby, near_count, depth);
        }
    }
}

void sb_trails_render(const sb_trails_t *t, const sb_world_t *world,
                      const sb_view_t *v, uint16_t *pixels, unsigned stride,
                      const sb_viewport_t *vp)
{
    if (!t || !world || !v || !pixels || !vp || !vp->w || !vp->h)
        return;
    static const uint16_t colors[SB_TYPE_COUNT] = {
        0x8d3cu, 0xff38u, 0x54dfu, 0xfd27u, 0xe67bu, 0xf6c8u, 0x9d9du, 0xb25fu, 0xaebfu
    };
    trail_mask_t masks[SANDBOX_MAX_BODIES];
    const unsigned mask_count = trail_masks(v, world, vp, masks);
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *body = &world->bodies[i];
        const sb_trail_t *tr = &t->trail[i];
        if (tr->count < 3u || body->id != tr->body_id || body->type == SB_TYPE_BLACKHOLE)
            continue;
        static const uint16_t spectra[SB_SPECTRUM_COUNT] = {0xff38u, 0x8e7fu, 0xfe6bu, 0xfc08u};
        const uint16_t color = body->type == SB_TYPE_STAR && body->spectrum < SB_SPECTRUM_COUNT
            ? spectra[body->spectrum] : colors[sb_body_type(body)];
        const int parent = sb_find_body(world, tr->anchor_id);
        if (tr->anchor_id && parent < 0)
            continue;
        const sb_vec3_t origin = parent >= 0 ? world->bodies[parent].pos : (sb_vec3_t){0};
        /* The orbit histories of intact bodies stay long. Ejecta have
         * short streaks so a dense moving cluster doesn't fill the viewport. */
        const unsigned count = body->fragment && tr->count > 14u ? 14u : tr->count;
        const unsigned first = (tr->head + SB_TRAIL_POINTS - count) % SB_TRAIL_POINTS;
        float px = 0, py = 0, pz = 0, start_x = 0, start_y = 0;
        int continuing = 0;
        const float advance = 1.0f / (float)count;
        for (unsigned k = 0; k <= count; ++k) {
            float x, y, z;
            sb_vec3_t point = k == count ? body->pos
                : tr->point[(first + k) % SB_TRAIL_POINTS];
            if (k < count) {
                point.x += origin.x;
                point.y += origin.y;
                point.z += origin.z;
            }
            sb_view_project(v, point, vp->w, vp->h, &x, &y, &z);
            const float strength = (float)k * advance;
            if (z > .025f && pz > .025f) {
                const unsigned alpha = t->saver ? 2u + (unsigned)(27.0f * strength)
                    : 3u + (unsigned)(26.0f * strength * strength);
                const float depth = pz < z ? pz : z;
                const float end_x = .5f * (px + x), end_y = .5f * (py + y);
                if (!continuing) {
                    start_x = px;
                    start_y = py;
                }
                /* A quadratic joins the half-segments at a real sample. The
                 * two chords only differ from one line at visible turns. */
                const float qx = .25f * (start_x + 2.0f * px + end_x);
                const float qy = .25f * (start_y + 2.0f * py + end_y);
                if (fabsf(qx - .5f * (start_x + end_x)) +
                    fabsf(qy - .5f * (start_y + end_y)) > .55f && continuing) {
                    trail_line(pixels, stride, vp, start_x, start_y, qx, qy, color,
                               alpha, masks, mask_count, depth);
                    start_x = qx;
                    start_y = qy;
                }
                trail_line(pixels, stride, vp, start_x, start_y, end_x, end_y, color,
                           alpha, masks, mask_count, depth);
                if (k == count)
                    trail_line(pixels, stride, vp, end_x, end_y, x, y, color,
                               alpha, masks, mask_count, depth);
                start_x = end_x;
                start_y = end_y;
                continuing = 1;
            } else {
                continuing = 0;
            }
            px = x; py = y; pz = z;
        }
    }
}
