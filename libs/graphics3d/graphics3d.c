#include "graphics3d.h"

#include <stdbool.h>

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t aie_pixels_t __attribute__((may_alias, aligned(16)));
#endif

#if defined(__GNUC__)
#define RASTER_INLINE inline __attribute__((always_inline))
#define RASTER_NOINLINE __attribute__((noinline))
#define RASTER_LIKELY(x) __builtin_expect(!!(x), 1)
#define RASTER_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define RASTER_INLINE inline
#define RASTER_NOINLINE
#define RASTER_LIKELY(x) (x)
#define RASTER_UNLIKELY(x) (x)
#endif

enum {
    SAMPLE_BITS = GRAPHICS3D_SUBPIXEL_BITS,
    SAMPLE_SCALE = 1U << SAMPLE_BITS,
    SAMPLE_HALF = SAMPLE_SCALE / 2U,
    POSITION_LIMIT = 4096 * SAMPLE_SCALE,
    TEXTURE_LIMIT = GRAPHICS3D_MAX_TEXTURE_EDGE << GRAPHICS3D_TEXEL_BITS,
    ATTR_BITS = 12,
    W_EXTRA_BITS = 4,
    TILE_EDGE = 16,
    LIGHT_UNLIT = 0,
    LIGHT_UNIFORM = 1,
    LIGHT_VARYING = 2,
    /* Max Q16 truncation drift across a narrow (<=2048 px) triangle is <= 4097. */
    UV_SAFE_MARGIN = 4098,
    /* Safe 32-bit edge-eval limit across an <=8x8 box: 2*32000*(32000+128) < INT32_MAX. */
    SMALL_NARROW_LIMIT = 32000,
};

/* Maps an 8-bit horizontal coverage mask to (after << 4) | first. */
static const uint8_t span8_lut[256] = {
    0x00U, 0x10U, 0x21U, 0x20U, 0x32U, 0x30U, 0x31U, 0x30U,
    0x43U, 0x40U, 0x41U, 0x40U, 0x42U, 0x40U, 0x41U, 0x40U,
    0x54U, 0x50U, 0x51U, 0x50U, 0x52U, 0x50U, 0x51U, 0x50U,
    0x53U, 0x50U, 0x51U, 0x50U, 0x52U, 0x50U, 0x51U, 0x50U,
    0x65U, 0x60U, 0x61U, 0x60U, 0x62U, 0x60U, 0x61U, 0x60U,
    0x63U, 0x60U, 0x61U, 0x60U, 0x62U, 0x60U, 0x61U, 0x60U,
    0x64U, 0x60U, 0x61U, 0x60U, 0x62U, 0x60U, 0x61U, 0x60U,
    0x63U, 0x60U, 0x61U, 0x60U, 0x62U, 0x60U, 0x61U, 0x60U,
    0x76U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x73U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x74U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x73U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x75U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x73U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x74U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x73U, 0x70U, 0x71U, 0x70U, 0x72U, 0x70U, 0x71U, 0x70U,
    0x87U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x84U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x85U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x84U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x86U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x84U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x85U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x84U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
    0x83U, 0x80U, 0x81U, 0x80U, 0x82U, 0x80U, 0x81U, 0x80U,
};

typedef struct {
    uintptr_t first, end;
} memory_range_t;

typedef struct {
    uint32_t left, top, right, bottom;
} bounds_t;

typedef struct {
    int64_t start;
    int32_t dx, dy;
} edge_t;

typedef struct {
    uint32_t start, dx, dy; /* Unsigned modulo arithmetic outside the triangle. */
} plane_t;

typedef struct {
    const graphics3d_target_t *target;
    bounds_t bounds;
    bounds_t tri_bounds;
    const graphics3d_texture_t *texture;
    uint16_t color;
    uint8_t tex_stride_shift;
    bool cutout, reference, fast_affine, tri_narrow, coarse;
} draw_ctx_t;

typedef struct {
    uint16_t left, right;
} pixel_span_t;
enum { EDGE_ROWS = 192 };

typedef struct {
    const pixel_span_t *rows;
    bounds_t bounds;
    edge_t edge[3];
    plane_t z, u, v, light, w;
    const graphics3d_texture_t *texture;
    uint16_t color;
    bool perspective, cutout, narrow_edges, fast_uv, fast_z, coarse;
    uint8_t sample_mask, surviving_samples;
    uint8_t light_mode, const_light, tex_stride_shift;
} raster_t;

typedef struct {
    uint32_t z, u, v, light, w;
} fragment_t;

static bool address_range(const void *address, size_t count, size_t element,
                          memory_range_t *range)
{
    const uintptr_t first = (uintptr_t)address;
    if (!address || !count || count > (UINTPTR_MAX - first) / element)
        return false;
    *range = (memory_range_t){first, first + count * element};
    return true;
}

static bool overlaps(memory_range_t a, memory_range_t b)
{
    return a.first < b.end && b.first < a.end;
}

static bool disjoint(const void *address, size_t count, size_t element,
                     memory_range_t color, memory_range_t depth)
{
    memory_range_t range;
    return address_range(address, count, element, &range) &&
           !overlaps(range, color) && !overlaps(range, depth);
}

static bool plane_range(const uint16_t *pixels, size_t count, uint32_t width,
                        uint32_t height, uint32_t stride, memory_range_t *range)
{
    if (!width || !height || stride < width || (uintptr_t)pixels % _Alignof(uint16_t))
        return false;
    const uint32_t last_row = height - 1U;
    if (last_row && stride > (SIZE_MAX - width) / last_row)
        return false;
    const size_t length = (size_t)last_row * stride + width;
    return length <= count && address_range(pixels, length, sizeof(*pixels), range);
}

static bool target_bounds(const graphics3d_target_t *target, const graphics3d_rect_t *rect,
                          bounds_t *bounds, memory_range_t *color, memory_range_t *depth)
{
    if (!target || target->width > GRAPHICS3D_MAX_TARGET_EDGE ||
        target->height > GRAPHICS3D_MAX_TARGET_EDGE ||
        !plane_range(target->color, target->color_count, target->width, target->height,
                     target->color_stride, color) ||
        !plane_range(target->depth, target->depth_count, target->width, target->height,
                     target->depth_stride, depth) ||
        overlaps(*color, *depth) || !disjoint(target, 1U, sizeof(*target), *color, *depth))
        return false;
    *bounds = (bounds_t){0, 0, target->width, target->height};
    if (rect) {
        if (!disjoint(rect, 1U, sizeof(*rect), *color, *depth) ||
            rect->x > target->width || rect->y > target->height ||
            rect->width > target->width - rect->x || rect->height > target->height - rect->y)
            return false;
        *bounds = (bounds_t){rect->x, rect->y, rect->x + rect->width, rect->y + rect->height};
    }
    return true;
}

static void clear_depth_span(uint16_t *depth, uint32_t count, uint16_t value)
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (count >= 32U) {
        while ((uintptr_t)depth & 15U) {
            *depth++ = value;
            --count;
        }
        const uint32_t pair = ((uint32_t)value << 16) | value;
        const aie_pixels_t packed = (aie_pixels_t)(aie_vuint32_t){pair, pair, pair, pair};
        while (count >= 32U) {
            aie_pixels_t *block = (aie_pixels_t *)depth;
            block[0] = packed;
            block[1] = packed;
            block[2] = packed;
            block[3] = packed;
            depth += 32;
            count -= 32U;
        }
    }
#endif
#if defined(__GNUC__)
    if (count && ((uintptr_t)depth & 3U)) {
        *depth++ = value;
        --count;
    }
    const uint32_t pair = ((uint32_t)value << 16) | value;
    const uint32_t block[] = {pair, pair, pair, pair};
    while (count >= 8U) {
        __builtin_memcpy(__builtin_assume_aligned(depth, 4), block, sizeof(block));
        depth += 8;
        count -= 8U;
    }
    while (count >= 2U) {
        __builtin_memcpy(__builtin_assume_aligned(depth, 4), &pair, sizeof(pair));
        depth += 2;
        count -= 2U;
    }
#endif
    for (uint32_t x = 0; x < count; ++x)
        depth[x] = value;
}

int graphics3d_clear_depth(const graphics3d_target_t *target,
                           const graphics3d_rect_t *scissor, uint16_t value)
{
    memory_range_t color, depth;
    bounds_t bounds;
    if (!target_bounds(target, scissor, &bounds, &color, &depth))
        return GRAPHICS3D_INVALID;
    if (bounds.left == bounds.right || bounds.top == bounds.bottom)
        return GRAPHICS3D_OK;
    const uint32_t width = bounds.right - bounds.left;
    const uint32_t rows = bounds.bottom - bounds.top;
    uint16_t *row = target->depth + (size_t)bounds.top * target->depth_stride + bounds.left;
    if (width == target->depth_stride) {
        clear_depth_span(row, width * rows, value);
    } else {
        for (uint32_t y = bounds.top; y < bounds.bottom; ++y) {
            clear_depth_span(target->depth + (size_t)y * target->depth_stride + bounds.left,
                             width, value);
        }
    }
    return GRAPHICS3D_OK;
}

static bool validate_texture(const graphics3d_texture_t *tex, memory_range_t color,
                             memory_range_t depth)
{
    memory_range_t range;
    return disjoint(tex, 1U, sizeof(*tex), color, depth) &&
           tex->width <= GRAPHICS3D_MAX_TEXTURE_EDGE &&
           tex->height <= GRAPHICS3D_MAX_TEXTURE_EDGE &&
           plane_range(tex->pixels, tex->pixel_count, tex->width, tex->height, tex->stride, &range) &&
           !overlaps(range, color) && !overlaps(range, depth);
}

static RASTER_INLINE bool valid_position(const graphics3d_vertex_t *v)
{
    return (uint32_t)v->x + POSITION_LIMIT <= 2U * POSITION_LIMIT &&
           (uint32_t)v->y + POSITION_LIMIT <= 2U * POSITION_LIMIT;
}

static RASTER_INLINE bool valid_texcoord(const graphics3d_vertex_t *v, bool affine)
{
    return (v->inv_w == 0U) == affine &&
           (uint32_t)v->u + TEXTURE_LIMIT <= 2U * TEXTURE_LIMIT &&
           (uint32_t)v->v + TEXTURE_LIMIT <= 2U * TEXTURE_LIMIT;
}

static RASTER_INLINE bool validate_vertices(const graphics3d_vertex_t *a,
                                           const graphics3d_vertex_t *b,
                                           const graphics3d_vertex_t *c, bool textured)
{
    if (!valid_position(a) || !valid_position(b) || !valid_position(c))
        return false;
    const bool affine = a->inv_w == 0U;
    return !textured ||
           (valid_texcoord(a, affine) && valid_texcoord(b, affine) && valid_texcoord(c, affine));
}

static RASTER_INLINE int32_t signed_value(uint32_t value)
{
    return value <= INT32_MAX ? (int32_t)value : -1 - (int32_t)(UINT32_MAX - value);
}

static RASTER_INLINE uint32_t fixed_positive(uint32_t value, unsigned shift)
{
    return (value >> 31) ? 0U : value >> shift;
}

static uint8_t pow2_shift(uint32_t value)
{
    if (!value || (value & (value - 1U)) != 0U)
        return 0xFFU;
    uint8_t s = 0;
    while ((value >> s) > 1U)
        ++s;
    return s;
}

static RASTER_INLINE int32_t sample_bin(int32_t position)
{
    return ((position + POSITION_LIMIT + SAMPLE_HALF - 1) >> SAMPLE_BITS) -
           (POSITION_LIMIT >> SAMPLE_BITS);
}

static RASTER_INLINE int32_t min3(int32_t a, int32_t b, int32_t c)
{
    const int32_t ab = a < b ? a : b;
    return ab < c ? ab : c;
}

static RASTER_INLINE int32_t max3(int32_t a, int32_t b, int32_t c)
{
    const int32_t ab = a > b ? a : b;
    return ab > c ? ab : c;
}

static RASTER_INLINE uint16_t min3_u16(uint16_t a, uint16_t b, uint16_t c)
{
    const uint16_t ab = a < b ? a : b;
    return ab < c ? ab : c;
}

static RASTER_INLINE edge_t make_edge_delta(const graphics3d_vertex_t *a, int32_t dx, int32_t dy,
                                            int32_t x, int32_t y, bool narrow)
{
    const int32_t px = x - a->x, py = y - a->y;
    const int64_t val = narrow ? (int64_t)(dx * py - dy * px) :
                                 (int64_t)dx * py - (int64_t)dy * px;
    const bool top_left = dy < 0 || (dy == 0 && dx > 0);
    return (edge_t){val - (top_left ? 0 : 1), -dy * SAMPLE_SCALE, dx * SAMPLE_SCALE};
}

typedef struct {
    int64_t area;
    uint32_t reciprocal;
    int32_t bx, by, cx, cy;
    int32_t px, py, fx, fy;
} plane_basis_t;

static RASTER_NOINLINE plane_t make_plane_wide(const plane_basis_t *basis, int32_t va,
                                               int64_t nx, int64_t ny)
{
    const int64_t step_x = nx / basis->area;
    const int64_t step_y = ny / basis->area;
    const int64_t fraction = (step_x * basis->fx + step_y * basis->fy) / SAMPLE_SCALE;
    const uint32_t start = (uint32_t)va + (uint32_t)step_x * (uint32_t)basis->px +
                           (uint32_t)step_y * (uint32_t)basis->py + (uint32_t)fraction;
    return (plane_t){start, (uint32_t)step_x, (uint32_t)step_y};
}

static RASTER_INLINE uint32_t udiv_recip(uint32_t magnitude, uint32_t area, uint32_t reciprocal)
{
    uint32_t quotient = (uint32_t)(((uint64_t)magnitude * reciprocal) >> 32);
    quotient += magnitude - quotient * area >= area;
    return quotient;
}

/* Leaf fast path for normal 32-bit-area triangles; delegates 64-bit division to cold helper. */
static RASTER_NOINLINE plane_t make_plane(const plane_basis_t *basis, int32_t va, int32_t vb, int32_t vc)
{
    if (va == vb && va == vc)
        return (plane_t){(uint32_t)va, 0, 0};
    const int32_t ab = vb - va, ac = vc - va;
    const int64_t nx = (int64_t)ab * basis->cy - (int64_t)ac * basis->by;
    const int64_t ny = (int64_t)ac * basis->bx - (int64_t)ab * basis->cx;
    const uint32_t recip = basis->reciprocal;
    if (RASTER_UNLIKELY(!recip ||
                        nx < -(int64_t)UINT32_MAX || nx > UINT32_MAX ||
                        ny < -(int64_t)UINT32_MAX || ny > UINT32_MAX))
        return make_plane_wide(basis, va, nx, ny);

    const uint32_t area = (uint32_t)basis->area;
    const bool neg_x = nx < 0;
    const uint32_t mag_x = neg_x ? 0U - (uint32_t)nx : (uint32_t)nx;
    const uint32_t qx = udiv_recip(mag_x, area, recip);
    const int64_t step_x = neg_x ? -(int64_t)qx : (int64_t)qx;

    const bool neg_y = ny < 0;
    const uint32_t mag_y = neg_y ? 0U - (uint32_t)ny : (uint32_t)ny;
    const uint32_t qy = udiv_recip(mag_y, area, recip);
    const int64_t step_y = neg_y ? -(int64_t)qy : (int64_t)qy;

    int32_t fraction;
    if (RASTER_LIKELY(qx < (1U << 26) && qy < (1U << 26)))
        fraction = ((int32_t)step_x * basis->fx + (int32_t)step_y * basis->fy) / SAMPLE_SCALE;
    else
        fraction = (int32_t)((step_x * basis->fx + step_y * basis->fy) / SAMPLE_SCALE);

    const uint32_t start = (uint32_t)va + (uint32_t)step_x * (uint32_t)basis->px +
                           (uint32_t)step_y * (uint32_t)basis->py + (uint32_t)fraction;
    return (plane_t){start, (uint32_t)step_x, (uint32_t)step_y};
}

static int32_t weight_uv(int32_t uv, uint16_t w)
{
    return (int32_t)((int64_t)uv * w / (1U << (GRAPHICS3D_TEXEL_BITS - W_EXTRA_BITS)));
}

static RASTER_INLINE bool check_fast_uv(const graphics3d_texture_t *tex,
                                        const graphics3d_vertex_t *a,
                                        const graphics3d_vertex_t *b,
                                        const graphics3d_vertex_t *c)
{
    const int32_t u_lo = min3(a->u, b->u, c->u);
    const int32_t u_hi = max3(a->u, b->u, c->u);
    const int32_t v_lo = min3(a->v, b->v, c->v);
    const int32_t v_hi = max3(a->v, b->v, c->v);
    const int32_t u_lim = (int32_t)(tex->width << GRAPHICS3D_TEXEL_BITS) - (UV_SAFE_MARGIN + 1);
    const int32_t v_lim = (int32_t)(tex->height << GRAPHICS3D_TEXEL_BITS) - (UV_SAFE_MARGIN + 1);
    return u_lo >= UV_SAFE_MARGIN && u_hi <= u_lim &&
           v_lo >= UV_SAFE_MARGIN && v_hi <= v_lim;
}

static RASTER_NOINLINE void setup_material(raster_t *r, const plane_basis_t *basis,
                                           const graphics3d_vertex_t *a,
                                           const graphics3d_vertex_t *b,
                                           const graphics3d_vertex_t *c)
{
    if (a->light == b->light && a->light == c->light) {
        r->light = (plane_t){(uint32_t)a->light << ATTR_BITS, 0, 0};
        r->const_light = a->light;
        r->light_mode = a->light == 255U ? LIGHT_UNLIT : LIGHT_UNIFORM;
    } else {
        r->light = make_plane(basis, (int32_t)a->light << ATTR_BITS, (int32_t)b->light << ATTR_BITS,
                              (int32_t)c->light << ATTR_BITS);
        r->const_light = 0;
        r->light_mode = LIGHT_VARYING;
    }
    r->fast_uv = false;
    if (r->texture) {
        r->perspective = a->inv_w && (a->inv_w != b->inv_w || a->inv_w != c->inv_w);
        if (r->perspective) {
            r->u = r->texture->width == 1U
                       ? (plane_t){0}
                       : make_plane(basis, weight_uv(a->u, a->inv_w), weight_uv(b->u, b->inv_w),
                                    weight_uv(c->u, c->inv_w));
            r->v = r->texture->height == 1U
                       ? (plane_t){0}
                       : make_plane(basis, weight_uv(a->v, a->inv_w), weight_uv(b->v, b->inv_w),
                                    weight_uv(c->v, c->inv_w));
            r->w = make_plane(basis, (int32_t)a->inv_w << W_EXTRA_BITS,
                              (int32_t)b->inv_w << W_EXTRA_BITS, (int32_t)c->inv_w << W_EXTRA_BITS);
        } else {
            r->u = r->texture->width == 1U ? (plane_t){0} : make_plane(basis, a->u, b->u, c->u);
            r->v = r->texture->height == 1U ? (plane_t){0} : make_plane(basis, a->v, b->v, c->v);
            if (r->narrow_edges && r->tex_stride_shift != 0xFFU)
                r->fast_uv = check_fast_uv(r->texture, a, b, c);
        }
    } else {
        r->u = (plane_t){0};
        r->v = (plane_t){0};
    }
    if (!r->perspective)
        r->w = (plane_t){0};
}

static RASTER_INLINE uint32_t eval_plane(plane_t p, uint32_t x, uint32_t y)
{
    return p.start + x * p.dx + y * p.dy;
}

static int64_t eval_edge(edge_t e, uint32_t x, uint32_t y)
{
    return e.start + (int64_t)x * e.dx + (int64_t)y * e.dy;
}

static RASTER_INLINE fragment_t at(const raster_t *r, uint32_t x, uint32_t y)
{
    return (fragment_t){eval_plane(r->z, x, y), eval_plane(r->u, x, y), eval_plane(r->v, x, y),
                        eval_plane(r->light, x, y), eval_plane(r->w, x, y)};
}

/* Exact bit-for-bit SWAR RGB565 shading: packs R & B in one 32-bit multiply (2 muls vs 3). */
static RASTER_INLINE uint16_t shade565_known(uint16_t color, unsigned light)
{
    const uint32_t rb = (((uint32_t)(color & 0xf800U) << 5) | (color & 0x001fU)) * light + 0x00800080U;
    const uint32_t rb_s = rb + ((rb >> 8) & 0x001f001fU);
    const uint32_t green = ((color >> 5) & 63U) * light + 128U;
    return (uint16_t)(((rb_s >> 13) & 0xf800U) |
                      (((green + (green >> 8)) >> 8) << 5) |
                      ((rb_s >> 8) & 0x001fU));
}

static RASTER_INLINE uint16_t shade565(uint16_t color, unsigned light)
{
    if (light == 255U)
        return color;
    return shade565_known(color, light);
}

static uint16_t tint565(uint16_t color, uint16_t tint)
{
    if (tint == 0xffffU)
        return color;
    /* Exact division by 31/63 for the bounded RGB565 component products. */
    unsigned red = (color >> 11) * (tint >> 11) + 15U;
    unsigned green = ((color >> 5) & 63U) * ((tint >> 5) & 63U) + 31U;
    unsigned blue = (color & 31U) * (tint & 31U) + 15U;
    red = (red + 1U + (red >> 5)) >> 5;
    green = (green + 1U + (green >> 6)) >> 6;
    blue = (blue + 1U + (blue >> 5)) >> 5;
    return (uint16_t)((red << 11) | (green << 5) | blue);
}

static uint32_t ratio_texel(int32_t numerator, uint32_t denominator, uint32_t max)
{
    if (numerator <= 0)
        return 0U;
    const uint32_t value = (uint32_t)numerator / denominator;
    return value < max ? value : max;
}

static RASTER_INLINE uint32_t fast_ratio_texel(int32_t numerator, uint32_t denominator,
                                               uint32_t reciprocal, uint32_t max)
{
    if (numerator <= 0)
        return 0U;
    const uint32_t n = (uint32_t)numerator;
    uint32_t quotient = (uint32_t)(((uint64_t)n * reciprocal) >> 32);
    quotient += n - quotient * denominator >= denominator;
    return quotient < max ? quotient : max;
}

static RASTER_INLINE unsigned draw_pixel(const raster_t *r, fragment_t sample, uint16_t *pixel,
                                         uint16_t *depth, bool fast)
{
    const unsigned near = fixed_positive(sample.z, ATTR_BITS);
    if (near >= *depth)
        return 0;
    uint16_t color = r->color;
    if (r->texture) {
        const graphics3d_texture_t *tex = r->texture;
        uint32_t u, v;
        if (r->perspective) {
            const int32_t w = signed_value(sample.w);
            if (w <= 0)
                return 0;
            const uint32_t divisor = (uint32_t)w;
            if (fast) {
                const uint32_t reciprocal = UINT32_MAX / divisor;
                u = fast_ratio_texel(signed_value(sample.u), divisor, reciprocal, tex->width - 1U);
                v = fast_ratio_texel(signed_value(sample.v), divisor, reciprocal, tex->height - 1U);
            } else {
                u = ratio_texel(signed_value(sample.u), divisor, tex->width - 1U);
                v = ratio_texel(signed_value(sample.v), divisor, tex->height - 1U);
            }
        } else {
            const uint32_t max_u = tex->width - 1U, max_v = tex->height - 1U;
            u = fixed_positive(sample.u, GRAPHICS3D_TEXEL_BITS);
            v = fixed_positive(sample.v, GRAPHICS3D_TEXEL_BITS);
            if (u > max_u) u = max_u;
            if (v > max_v) v = max_v;
        }
        const uint16_t texel = tex->pixels[(size_t)v * tex->stride + u];
        if (r->cutout && texel == 0xf81fU)
            return 0;
        color = tint565(texel, r->color);
    }
    if (r->light_mode == LIGHT_UNIFORM) {
        color = shade565_known(color, r->const_light);
    } else if (r->light_mode == LIGHT_VARYING) {
        const uint32_t light = fixed_positive(sample.light, ATTR_BITS);
        color = shade565(color, light < 255U ? light : 255U);
    }
    *pixel = color;
    *depth = (uint16_t)near;
    return 1U;
}

static RASTER_NOINLINE void raster_reference(const graphics3d_target_t *target, const raster_t *r,
                                             uint32_t *covered, uint32_t *passed)
{
    const bounds_t b = r->bounds;
    for (uint32_t y = b.top; y < b.bottom; ++y) {
        uint16_t *color = target->color + (size_t)y * target->color_stride;
        uint16_t *depth = target->depth + (size_t)y * target->depth_stride;
        for (uint32_t x = b.left; x < b.right; ++x) {
            const uint32_t col = x - b.left, row = y - b.top;
            if (eval_edge(r->edge[0], col, row) >= 0 &&
                eval_edge(r->edge[1], col, row) >= 0 &&
                eval_edge(r->edge[2], col, row) >= 0) {
                ++*covered;
                *passed += draw_pixel(r, at(r, col, row), &color[x], &depth[x], false);
            }
        }
    }
}

static RASTER_INLINE uint32_t saturating_add(uint32_t a, uint32_t b)
{
    return a > UINT32_MAX - b ? UINT32_MAX : a + b;
}

static void edge_limits(edge_t e, int64_t start, uint32_t width, uint32_t height,
                        int64_t *low, int64_t *high)
{
    const int64_t span_x = (int64_t)e.dx * (width - 1U);
    const int64_t span_y = (int64_t)e.dy * (height - 1U);
    *low = start + (span_x < 0 ? span_x : 0) + (span_y < 0 ? span_y : 0);
    *high = start + (span_x > 0 ? span_x : 0) + (span_y > 0 ? span_y : 0);
}

static RASTER_INLINE void advance_pixel(fragment_t *s, const raster_t *r)
{
    s->z += r->z.dx;
    s->u += r->u.dx;
    s->v += r->v.dx;
    s->light += r->light.dx;
    s->w += r->w.dx;
}

static RASTER_INLINE unsigned raster_span(const raster_t *r, fragment_t s, uint16_t *color,
                                          uint16_t *depth, uint32_t width, bool full,
                                          uint32_t e0, uint32_t e1, uint32_t e2, uint32_t *covered)
{
    unsigned passed = 0, hit = 0;
    const uint32_t step0 = (uint32_t)r->edge[0].dx;
    const uint32_t step1 = (uint32_t)r->edge[1].dx;
    const uint32_t step2 = (uint32_t)r->edge[2].dx;
    for (uint32_t x = 0; x < width; ++x) {
        if (full || ((e0 | e1 | e2) >> 31) == 0U) {
            ++hit;
            passed += draw_pixel(r, s, &color[x], &depth[x], true);
        }
        advance_pixel(&s, r);
        if (!full) {
            e0 += step0;
            e1 += step1;
            e2 += step2;
        }
    }
    *covered += hit;
    return passed;
}

static void raster_tile(const graphics3d_target_t *target, const raster_t *r, uint32_t x,
                        uint32_t y, uint32_t width, uint32_t height,
                        uint32_t *covered, uint32_t *passed)
{
    const uint32_t col = x - r->bounds.left, row = y - r->bounds.top;
    int64_t origin[3];
    bool full = true, narrow = true;
    for (unsigned i = 0; i < 3U; ++i) {
        int64_t low, high;
        origin[i] = eval_edge(r->edge[i], col, row);
        edge_limits(r->edge[i], origin[i], width, height, &low, &high);
        if (high < 0)
            return;
        full &= low >= 0;
        narrow &= low >= INT32_MIN && high <= INT32_MAX;
    }

    for (uint32_t py = 0; py < height; ++py) {
        uint16_t *color = target->color + (size_t)(y + py) * target->color_stride + x;
        uint16_t *depth = target->depth + (size_t)(y + py) * target->depth_stride + x;
        fragment_t s = at(r, col, row + py);
        if (full) {
            *passed += raster_span(r, s, color, depth, width, true, 0, 0, 0, covered);
        } else if (narrow) {
            const uint32_t e0 = (uint32_t)(origin[0] + (int64_t)py * r->edge[0].dy);
            const uint32_t e1 = (uint32_t)(origin[1] + (int64_t)py * r->edge[1].dy);
            const uint32_t e2 = (uint32_t)(origin[2] + (int64_t)py * r->edge[2].dy);
            *passed += raster_span(r, s, color, depth, width, false, e0, e1, e2, covered);
        } else {
            for (uint32_t px = 0; px < width; ++px) {
                if (eval_edge(r->edge[0], col + px, row + py) >= 0 &&
                    eval_edge(r->edge[1], col + px, row + py) >= 0 &&
                    eval_edge(r->edge[2], col + px, row + py) >= 0) {
                    ++*covered;
                    *passed += draw_pixel(r, s, &color[px], &depth[px], true);
                }
                advance_pixel(&s, r);
            }
        }
    }
}

static RASTER_NOINLINE void raster_tiled(const graphics3d_target_t *target, const raster_t *r,
                                         uint32_t *covered, uint32_t *passed)
{
    const bounds_t b = r->bounds;
    for (uint32_t y = b.top; y < b.bottom; y += TILE_EDGE) {
        const uint32_t height = b.bottom - y < TILE_EDGE ? b.bottom - y : TILE_EDGE;
        for (uint32_t x = b.left; x < b.right; x += TILE_EDGE) {
            const uint32_t width = b.right - x < TILE_EDGE ? b.right - x : TILE_EDGE;
            raster_tile(target, r, x, y, width, height, covered, passed);
        }
    }
}

/* A short edge occurs once for every face sharing it. Cache its exact
 * reciprocal at compile time to advance with a multiply-high and remainder
 * rather than two signed divides at each endpoint. */
#define EDGE_INV(n) (UINT32_MAX / (16U * ((n) + 1U)))
#define EDGE_INV8(n)                                                                         \
    EDGE_INV(n), EDGE_INV((n) + 1), EDGE_INV((n) + 2), EDGE_INV((n) + 3), EDGE_INV((n) + 4), \
        EDGE_INV((n) + 5), EDGE_INV((n) + 6), EDGE_INV((n) + 7)
#define EDGE_INV64(n)                                                           \
    EDGE_INV8(n), EDGE_INV8((n) + 8), EDGE_INV8((n) + 16), EDGE_INV8((n) + 24), \
        EDGE_INV8((n) + 32), EDGE_INV8((n) + 40), EDGE_INV8((n) + 48), EDGE_INV8((n) + 56)
#define EDGE_INV512(n)                                                                 \
    EDGE_INV64(n), EDGE_INV64((n) + 64), EDGE_INV64((n) + 128), EDGE_INV64((n) + 192), \
        EDGE_INV64((n) + 256), EDGE_INV64((n) + 320), EDGE_INV64((n) + 384), EDGE_INV64((n) + 448)
static const uint32_t edge_inv[2048] = {EDGE_INV512(0), EDGE_INV512(512), EDGE_INV512(1024),
                                        EDGE_INV512(1536)};
#undef EDGE_INV512
#undef EDGE_INV64
#undef EDGE_INV8
#undef EDGE_INV

static inline int edge_floor_div(int n, unsigned divisor, unsigned reciprocal, int *remainder)
{
    unsigned magnitude = n < 0 ? 0U - (unsigned)n : (unsigned)n;
    unsigned quotient = udiv_recip(magnitude, divisor, reciprocal);
    int rem = (int)(magnitude - quotient * divisor);
    int result = (int)quotient;
    if (n < 0) {
        result = -result - (rem != 0);
        if (rem)
            rem = (int)divisor - rem;
    }
    *remainder = rem;
    return result;
}
static void walk_edge(pixel_span_t *rows, const bounds_t *box, const graphics3d_vertex_t *a,
                      const graphics3d_vertex_t *b)
{
    if (a->y == b->y)
        return;
    bool left = a->y > b->y;
    if (left) {
        const graphics3d_vertex_t *swap = a;
        a = b;
        b = swap;
    }
    int y = sample_bin(a->y), end = sample_bin(b->y);
    if (y < (int)box->top)
        y = (int)box->top;
    if (end > (int)box->bottom)
        end = (int)box->bottom;
    if (y >= end)
        return;
    const int dy = b->y - a->y, dx = b->x - a->x;
    const int divisor = dy * SAMPLE_SCALE, step = dx * SAMPLE_SCALE;
    const int x0 = (int)box->left * SAMPLE_SCALE + SAMPLE_HALF, y0 = y * SAMPLE_SCALE + SAMPLE_HALF;
    int n = (a->x - x0) * dy + (y0 - a->y) * dx + divisor - 1;
    unsigned reciprocal = (unsigned)dy <= 2048 ? edge_inv[dy - 1] : UINT32_MAX / (unsigned)divisor;
    int error, drift;
    int col = edge_floor_div(n, (unsigned)divisor, reciprocal, &error);
    int advance = edge_floor_div(step, (unsigned)divisor, reciprocal, &drift);
    int width = (int)(box->right - box->left);
    pixel_span_t *out = rows + (y - (int)box->top);
    for (; y < end; ++y, ++out) {
        int v = col < 0 ? 0 : (col > width ? width : col);
        if (left)
            out->left = (uint16_t)v;
        else
            out->right = (uint16_t)v;
        col += advance;
        error += drift;
        if (error >= divisor) {
            error -= divisor;
            ++col;
        }
    }
}

typedef struct {
    const pixel_span_t *next;
    uint32_t span[3];
    uint32_t recip[3];
    uint32_t width;
} row_stepper_t;

static RASTER_INLINE bool row_limits_core(const raster_t *r, const uint32_t edges[3],
                                          row_stepper_t *st, uint32_t *first, uint32_t *after)
{
    if (st->next) {
        const pixel_span_t span = *st->next++;
        *first = span.left;
        *after = span.right;
        return span.left < span.right;
    }
    const uint32_t width = st->width;
    if (width == 1U) {
        if ((edges[0] | edges[1] | edges[2]) >> 31)
            return false;
        *first = 0U;
        *after = 1U;
        return true;
    }
    if (width <= 8U) {
        uint32_t e0 = edges[0], e1 = edges[1], e2 = edges[2];
        const uint32_t dx0 = (uint32_t)r->edge[0].dx;
        const uint32_t dx1 = (uint32_t)r->edge[1].dx;
        const uint32_t dx2 = (uint32_t)r->edge[2].dx;
        uint32_t mask = 0;
        for (uint32_t x = 0; x < width; ++x) {
            mask |= (((e0 | e1 | e2) >> 31) ^ 1U) << x;
            e0 += dx0;
            e1 += dx1;
            e2 += dx2;
        }
        const uint8_t entry = span8_lut[mask];
        if (!entry)
            return false;
        *first = entry & 0xFU;
        *after = entry >> 4;
        return true;
    }
    uint32_t lo = 0, hi = width;
    for (unsigned i = 0; i < 3U; ++i) {
        const uint32_t e0_u = edges[i];
        const uint32_t e1_u = e0_u + st->span[i];
        if (e0_u >> 31) {
            if (e1_u >> 31)
                return false;
            const uint32_t step = (uint32_t)r->edge[i].dx;
            uint32_t rec = st->recip[i];
            if (RASTER_UNLIKELY(!rec)) {
                rec = UINT32_MAX / step;
                st->recip[i] = rec;
            }
            const uint32_t cross = udiv_recip(~e0_u, step, rec) + 1U;
            if (cross > lo)
                lo = cross;
        } else if (e1_u >> 31) {
            const uint32_t abs_step = 0U - (uint32_t)r->edge[i].dx;
            uint32_t rec = st->recip[i];
            if (RASTER_UNLIKELY(!rec)) {
                rec = UINT32_MAX / abs_step;
                st->recip[i] = rec;
            }
            const uint32_t cross = udiv_recip(e0_u, abs_step, rec) + 1U;
            if (cross < hi)
                hi = cross;
        }
    }
    *first = lo;
    *after = hi;
    return lo < hi;
}

static RASTER_NOINLINE bool row_limits_step(const raster_t *r, const uint32_t edges[3],
                                            row_stepper_t *st, uint32_t *first, uint32_t *after)
{
    return row_limits_core(r, edges, st, first, after);
}

static RASTER_INLINE unsigned solid_span_scalar(uint32_t z, uint32_t step, bool fast_z,
                                                uint16_t color, uint16_t *restrict pixels,
                                                uint16_t *restrict depth, uint32_t count)
{
    unsigned written = 0;
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t near = fast_z ? (z >> ATTR_BITS) : fixed_positive(z, ATTR_BITS);
        if (near < depth[x]) {
            depth[x] = (uint16_t)near;
            pixels[x] = color;
            ++written;
        }
        z += step;
    }
    return written;
}

static RASTER_NOINLINE unsigned affine_span_general(const graphics3d_texture_t *tex,
                                                    uint32_t sz, uint32_t su, uint32_t sv, uint32_t sl,
                                                    uint32_t dz, uint32_t du, uint32_t dv, uint32_t dl,
                                                    uint8_t light_mode, unsigned const_light, bool cutout,
                                                    uint16_t *restrict pixels,
                                                    uint16_t *restrict depth, uint32_t count)
{
    const uint32_t max_x = tex->width - 1U, max_y = tex->height - 1U;
    const uint32_t stride = tex->stride;
    const uint16_t *image = tex->pixels;
    unsigned written = 0;
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t near = fixed_positive(sz, ATTR_BITS);
        if (near < depth[x]) {
            uint32_t u = fixed_positive(su, GRAPHICS3D_TEXEL_BITS);
            uint32_t v = fixed_positive(sv, GRAPHICS3D_TEXEL_BITS);
            if (u > max_x) u = max_x;
            if (v > max_y) v = max_y;
            uint16_t texel = image[(size_t)v * stride + u];
            if (!cutout || texel != 0xf81fU) {
                if (light_mode == LIGHT_UNIFORM) {
                    texel = shade565_known(texel, const_light);
                } else if (light_mode == LIGHT_VARYING) {
                    const uint32_t l = fixed_positive(sl, ATTR_BITS);
                    texel = shade565(texel, l < 255U ? l : 255U);
                }
                depth[x] = (uint16_t)near;
                pixels[x] = texel;
                ++written;
            }
        }
        sz += dz;
        su += du;
        sv += dv;
        if (light_mode == LIGHT_VARYING)
            sl += dl;
    }
    return written;
}

/* Cold fallback for small affine triangles when UV clamping or non-fast_z is needed (~0.3%). */
static RASTER_NOINLINE void raster_small_affine_clamp(const graphics3d_target_t *target,
                                                      const graphics3d_texture_t *tex,
                                                      bounds_t bnd, plane_t pz, plane_t pu,
                                                      plane_t pv, plane_t pl,
                                                      uint8_t light_mode, unsigned const_light,
                                                      const uint8_t spans[8], uint32_t start_row,
                                                      graphics3d_stats_t *totals)
{
    const uint32_t height = bnd.bottom - bnd.top;
    const uint32_t cstride = target->color_stride;
    const uint32_t dstride = target->depth_stride;
    uint16_t *crow = target->color + (size_t)(bnd.top + start_row) * cstride + bnd.left;
    uint16_t *drow = target->depth + (size_t)(bnd.top + start_row) * dstride + bnd.left;
    uint32_t row_z = pz.start + start_row * pz.dy;
    uint32_t row_u = pu.start + start_row * pu.dy;
    uint32_t row_v = pv.start + start_row * pv.dy;
    uint32_t row_l = pl.start + start_row * pl.dy;
    uint32_t pass = 0;
    for (uint32_t row = start_row; row < height; ++row) {
        const uint8_t entry = spans[row];
        if (entry) {
            const uint32_t first = entry & 0xFU;
            const uint32_t after = entry >> 4;
            pass += affine_span_general(tex,
                                        row_z + first * pz.dx, row_u + first * pu.dx,
                                        row_v + first * pv.dx, row_l + first * pl.dx,
                                        pz.dx, pu.dx, pv.dx, pl.dx,
                                        light_mode, const_light, false,
                                        crow + first, drow + first, after - first);
        }
        row_z += pz.dy;
        row_u += pu.dy;
        row_v += pv.dy;
        row_l += pl.dy;
        crow += cstride;
        drow += dstride;
    }
    totals->depth_passed_pixels = saturating_add(totals->depth_passed_pixels, pass);
}

/* Flat, call-free fast path for <=8x8 untinted non-cutout narrow affine triangles (~89% of actor tris). */
static RASTER_NOINLINE void raster_small_affine(const draw_ctx_t *ctx,
                                                const graphics3d_vertex_t *a,
                                                const graphics3d_vertex_t *b,
                                                const graphics3d_vertex_t *c,
                                                graphics3d_stats_t *totals)
{
    int32_t abx = b->x - a->x, aby = b->y - a->y;
    int32_t acx = c->x - a->x, acy = c->y - a->y;
    int32_t area = abx * acy - aby * acx;
    if (!area)
        return;
    ++totals->rasterized_triangles;

    if (area < 0) {
        const graphics3d_vertex_t *tmp = b;
        b = c;
        c = tmp;
        const int32_t tx = abx, ty = aby;
        abx = acx; aby = acy;
        acx = tx; acy = ty;
        area = -area;
    }

    const bounds_t bnd = ctx->tri_bounds;
    const uint32_t width = bnd.right - bnd.left;
    const uint32_t height = bnd.bottom - bnd.top;
    const int32_t sx = (int32_t)(bnd.left << SAMPLE_BITS) + SAMPLE_HALF;
    const int32_t sy = (int32_t)(bnd.top << SAMPLE_BITS) + SAMPLE_HALF;

    /* 32-bit edges (proven overflow-free for SMALL_NARROW_LIMIT across <=8x8 box). */
    const int32_t bcx = c->x - b->x, bcy = c->y - b->y;
    const int32_t cax = -acx, cay = -acy;
    uint32_t e0 = (uint32_t)((abx * (sy - a->y) - aby * (sx - a->x)) -
                             ((aby < 0 || (aby == 0 && abx > 0)) ? 0 : 1));
    uint32_t e1 = (uint32_t)((bcx * (sy - b->y) - bcy * (sx - b->x)) -
                             ((bcy < 0 || (bcy == 0 && bcx > 0)) ? 0 : 1));
    uint32_t e2 = (uint32_t)((cax * (sy - c->y) - cay * (sx - c->x)) -
                             ((cay < 0 || (cay == 0 && cax > 0)) ? 0 : 1));
    const uint32_t dx0 = (uint32_t)(-aby * SAMPLE_SCALE), dy0 = (uint32_t)(abx * SAMPLE_SCALE);
    const uint32_t dx1 = (uint32_t)(-bcy * SAMPLE_SCALE), dy1 = (uint32_t)(bcx * SAMPLE_SCALE);
    const uint32_t dx2 = (uint32_t)(-cay * SAMPLE_SCALE), dy2 = (uint32_t)(cax * SAMPLE_SCALE);

    const graphics3d_target_t *target = ctx->target;
    const uint32_t dstride = target->depth_stride;
    uint16_t *const depth_base = target->depth + (size_t)bnd.top * dstride + bnd.left;
    const uint16_t min_z = min3_u16(a->z, b->z, c->z);
    const uint32_t safe_z = min_z > 2U ? (uint32_t)min_z - 2U : 0U;

    uint8_t spans[8];
    uint32_t cov = 0;
    bool any_near = !safe_z;
    uint32_t first_vis_row = any_near ? 0U : height;
    const uint16_t *dscan = depth_base;

    if (width == 1U) {
        for (uint32_t row = 0; row < height; ++row) {
            const uint8_t entry = ((e0 | e1 | e2) >> 31) ? 0U : 0x10U;
            spans[row] = entry;
            if (entry) {
                ++cov;
                if (!any_near && dscan[0] > safe_z) {
                    any_near = true;
                    first_vis_row = row;
                }
            }
            e0 += dy0; e1 += dy1; e2 += dy2;
            dscan += dstride;
        }
    } else {
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t t0 = e0, t1 = e1, t2 = e2;
            uint32_t mask = 0;
            for (uint32_t x = 0; x < width; ++x) {
                mask |= (((t0 | t1 | t2) >> 31) ^ 1U) << x;
                t0 += dx0; t1 += dx1; t2 += dx2;
            }
            const uint8_t entry = span8_lut[mask];
            spans[row] = entry;
            if (entry) {
                const uint32_t first = entry & 0xFU;
                const uint32_t after = entry >> 4;
                cov += after - first;
                if (!any_near) {
                    for (uint32_t px = first; px < after; ++px) {
                        if (dscan[px] > safe_z) {
                            any_near = true;
                            first_vis_row = row;
                            break;
                        }
                    }
                }
            }
            e0 += dy0; e1 += dy1; e2 += dy2;
            dscan += dstride;
        }
    }
    if (!cov)
        return;
    totals->covered_pixels = saturating_add(totals->covered_pixels, cov);
    if (!any_near)
        return;

    /* Single divu + exact Z plane. */
    const int32_t ax = sx - a->x, ay = sy - a->y;
    const plane_basis_t basis = {
        .area = area,
        .reciprocal = UINT32_MAX / (uint32_t)area,
        .bx = abx * SAMPLE_SCALE, .by = aby * SAMPLE_SCALE,
        .cx = acx * SAMPLE_SCALE, .cy = acy * SAMPLE_SCALE,
        .px = ax / SAMPLE_SCALE, .py = ay / SAMPLE_SCALE,
        .fx = ax % SAMPLE_SCALE, .fy = ay % SAMPLE_SCALE,
    };
    const plane_t pz = make_plane(&basis, (int32_t)a->z << ATTR_BITS,
                                  (int32_t)b->z << ATTR_BITS, (int32_t)c->z << ATTR_BITS);

    /* Exact-Z first-hit test before computing U/V/light planes. */
    uint32_t start_row = first_vis_row;
    uint32_t start_px = 0;
    uint32_t row_z = pz.start + start_row * pz.dy;
    uint16_t *drow = depth_base + (size_t)start_row * dstride;
    bool hit = false;
    for (; start_row < height; ++start_row) {
        const uint8_t entry = spans[start_row];
        if (entry) {
            uint32_t px = entry & 0xFU;
            const uint32_t after = entry >> 4;
            uint32_t z = row_z + px * pz.dx;
            for (; px < after; ++px, z += pz.dx) {
                const uint32_t near = safe_z ? (z >> ATTR_BITS) : fixed_positive(z, ATTR_BITS);
                if (near < drow[px]) {
                    start_px = px;
                    hit = true;
                    break;
                }
            }
            if (hit)
                break;
        }
        row_z += pz.dy;
        drow += dstride;
    }
    if (!hit)
        return;

    const plane_t pu = make_plane(&basis, a->u, b->u, c->u);
    const plane_t pv = make_plane(&basis, a->v, b->v, c->v);
    const graphics3d_texture_t *tex = ctx->texture;
    const bool unif_light = a->light == b->light && a->light == c->light;

    if (RASTER_UNLIKELY(!safe_z || !check_fast_uv(tex, a, b, c))) {
        plane_t pl = {0};
        uint8_t lmode = LIGHT_UNLIT;
        unsigned clight = a->light;
        if (!unif_light) {
            pl = make_plane(&basis, (int32_t)a->light << ATTR_BITS,
                            (int32_t)b->light << ATTR_BITS, (int32_t)c->light << ATTR_BITS);
            lmode = LIGHT_VARYING;
        } else if (clight != 255U) {
            lmode = LIGHT_UNIFORM;
        }
        raster_small_affine_clamp(target, tex, bnd, pz, pu, pv, pl, lmode, clight,
                                  spans, start_row, totals);
        return;
    }

    const uint16_t *const image = tex->pixels;
    const uint8_t shift = ctx->tex_stride_shift;
    const uint32_t cstride = target->color_stride;
    uint16_t *crow = target->color + (size_t)(bnd.top + start_row) * cstride + bnd.left;
    const uint32_t dz = pz.dx, du = pu.dx, dv = pv.dx;
    uint32_t row_u = pu.start + start_row * pu.dy;
    uint32_t row_v = pv.start + start_row * pv.dy;
    uint32_t pass = 0;

    if (unif_light) {
        const unsigned clight = a->light;
        if (clight == 255U) {
            for (uint32_t row = start_row; row < height; ++row) {
                const uint8_t entry = spans[row];
                if (entry) {
                    const uint32_t first = row == start_row ? start_px : (entry & 0xFU);
                    const uint32_t after = entry >> 4;
                    uint32_t z = row_z + first * dz;
                    uint32_t u = row_u + first * du;
                    uint32_t v = row_v + first * dv;
                    for (uint32_t px = first; px < after; ++px) {
                        const uint32_t near = z >> ATTR_BITS;
                        if (near < drow[px]) {
                            drow[px] = (uint16_t)near;
                            crow[px] = image[((size_t)(v >> GRAPHICS3D_TEXEL_BITS) << shift) |
                                             (u >> GRAPHICS3D_TEXEL_BITS)];
                            ++pass;
                        }
                        z += dz; u += du; v += dv;
                    }
                }
                row_z += pz.dy; row_u += pu.dy; row_v += pv.dy;
                crow += cstride; drow += dstride;
            }
        } else {
            for (uint32_t row = start_row; row < height; ++row) {
                const uint8_t entry = spans[row];
                if (entry) {
                    const uint32_t first = row == start_row ? start_px : (entry & 0xFU);
                    const uint32_t after = entry >> 4;
                    uint32_t z = row_z + first * dz;
                    uint32_t u = row_u + first * du;
                    uint32_t v = row_v + first * dv;
                    for (uint32_t px = first; px < after; ++px) {
                        const uint32_t near = z >> ATTR_BITS;
                        if (near < drow[px]) {
                            const uint16_t texel = image[((size_t)(v >> GRAPHICS3D_TEXEL_BITS) << shift) |
                                                         (u >> GRAPHICS3D_TEXEL_BITS)];
                            drow[px] = (uint16_t)near;
                            crow[px] = shade565_known(texel, clight);
                            ++pass;
                        }
                        z += dz; u += du; v += dv;
                    }
                }
                row_z += pz.dy; row_u += pu.dy; row_v += pv.dy;
                crow += cstride; drow += dstride;
            }
        }
    } else {
        const plane_t pl = make_plane(&basis, (int32_t)a->light << ATTR_BITS,
                                      (int32_t)b->light << ATTR_BITS, (int32_t)c->light << ATTR_BITS);
        const uint32_t dl = pl.dx;
        uint32_t row_l = pl.start + start_row * pl.dy;
        for (uint32_t row = start_row; row < height; ++row) {
            const uint8_t entry = spans[row];
            if (entry) {
                const uint32_t first = row == start_row ? start_px : (entry & 0xFU);
                const uint32_t after = entry >> 4;
                uint32_t z = row_z + first * dz;
                uint32_t u = row_u + first * du;
                uint32_t v = row_v + first * dv;
                uint32_t l = row_l + first * dl;
                for (uint32_t px = first; px < after; ++px) {
                    const uint32_t near = z >> ATTR_BITS;
                    if (near < drow[px]) {
                        const uint16_t texel = image[((size_t)(v >> GRAPHICS3D_TEXEL_BITS) << shift) |
                                                     (u >> GRAPHICS3D_TEXEL_BITS)];
                        const uint32_t lv = fixed_positive(l, ATTR_BITS);
                        drow[px] = (uint16_t)near;
                        crow[px] = shade565(texel, lv < 255U ? lv : 255U);
                        ++pass;
                    }
                    z += dz; u += du; v += dv; l += dl;
                }
            }
            row_z += pz.dy; row_u += pu.dy; row_v += pv.dy; row_l += pl.dy;
            crow += cstride; drow += dstride;
        }
    }
    totals->depth_passed_pixels = saturating_add(totals->depth_passed_pixels, pass);
}

static RASTER_NOINLINE unsigned perspective_unlit_span(const raster_t *r, fragment_t s,
                                                       uint16_t *restrict pixels,
                                                       uint16_t *restrict depth, uint32_t count)
{
    const graphics3d_texture_t *tex = r->texture;
    const uint32_t max_x = tex->width - 1U, max_y = tex->height - 1U;
    const uint32_t stride = tex->stride;
    const uint16_t *image = tex->pixels;
    const uint32_t dz = r->z.dx, du = r->u.dx, dv = r->v.dx, dw = r->w.dx;
    unsigned written = 0;
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t near = fixed_positive(s.z, ATTR_BITS);
        const uint32_t divisor = fixed_positive(s.w, 0U);
        if (near < depth[x] && divisor) {
            const uint32_t reciprocal = UINT32_MAX / divisor;
            const uint32_t u = fast_ratio_texel(signed_value(s.u), divisor, reciprocal, max_x);
            const uint32_t v = fast_ratio_texel(signed_value(s.v), divisor, reciprocal, max_y);
            depth[x] = (uint16_t)near;
            pixels[x] = image[(size_t)v * stride + u];
            ++written;
        }
        s.z += dz;
        s.u += du;
        s.v += dv;
        s.w += dw;
    }
    return written;
}

/* With at most 64 texels and W >= 8192, rounding W up by 128 changes an
 * in-range quotient by less than one. One remainder comparison therefore
 * recovers the exact perspective texel. Larger UVs still clamp to the edge. */
#define UV_RECIP(n) (33554431U / ((n) + 1U))
#define UV_RECIP8(n) UV_RECIP(n), UV_RECIP((n)+1), UV_RECIP((n)+2), UV_RECIP((n)+3), \
                     UV_RECIP((n)+4), UV_RECIP((n)+5), UV_RECIP((n)+6), UV_RECIP((n)+7)
#define UV_RECIP64(n) UV_RECIP8(n), UV_RECIP8((n)+8), UV_RECIP8((n)+16), UV_RECIP8((n)+24), \
                      UV_RECIP8((n)+32), UV_RECIP8((n)+40), UV_RECIP8((n)+48), UV_RECIP8((n)+56)
static const uint32_t small_uv_recip[1024] = {
    UV_RECIP64(0), UV_RECIP64(64), UV_RECIP64(128), UV_RECIP64(192),
    UV_RECIP64(256), UV_RECIP64(320), UV_RECIP64(384), UV_RECIP64(448),
    UV_RECIP64(512), UV_RECIP64(576), UV_RECIP64(640), UV_RECIP64(704),
    UV_RECIP64(768), UV_RECIP64(832), UV_RECIP64(896), UV_RECIP64(960)
};
#undef UV_RECIP64
#undef UV_RECIP8
#undef UV_RECIP

static RASTER_INLINE uint32_t small_uv_coord(uint32_t value, uint32_t w, uint32_t rec, uint32_t max)
{
    uint32_t n = signed_value(value) > 0 ? value : 0;
    uint32_t q = (uint32_t)(((uint64_t)n * rec) >> 32);
    q += n - q * w >= w;
    return q < max ? q : max;
}

enum { UV_BOTH, UV_ROW, UV_COLUMN, UV_AFFINE };

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
/* The two word vectors carry even and odd pixels. Clamp before narrowing
 * so out-of-range depth has exactly the scalar depth-test result. */
static RASTER_INLINE aie_vuint16_t pack_fragment8(aie_vint32_t even, aie_vint32_t odd)
{
    aie_vint32_t zero = _aie_liw(0);
    aie_vuint32_t a = _aie_satuuwh(_aie_srliw((aie_vuint32_t)_aie_maxsw(even, zero), ATTR_BITS));
    aie_vuint32_t b = _aie_satuuwh(_aie_srliw((aie_vuint32_t)_aie_maxsw(odd, zero), ATTR_BITS));
    return __builtin_shufflevector((aie_vuint16_t)a, (aie_vuint16_t)b, 0, 8, 2, 10, 4, 12, 6, 14);
}

#endif

static RASTER_INLINE uint16_t sample_material(const uint16_t *image, unsigned stride, unsigned umax,
                                              unsigned vmax, uint16_t tint, uint32_t su,
                                              uint32_t sv, uint32_t sw, uint32_t light,
                                              unsigned shape)
{
    unsigned u, v;
    if (shape == UV_AFFINE) {
        u = fixed_positive(su, GRAPHICS3D_TEXEL_BITS);
        v = fixed_positive(sv, GRAPHICS3D_TEXEL_BITS);
        if (u > umax)
            u = umax;
        if (v > vmax)
            v = vmax;
    } else {
        unsigned rec = small_uv_recip[sw >> 7];
        u = shape == UV_COLUMN ? 0 : small_uv_coord(su, sw, rec, umax);
        v = shape == UV_ROW ? 0 : small_uv_coord(sv, sw, rec, vmax);
    }
    unsigned l = fixed_positive(light, ATTR_BITS);
    return shade565(tint565(image[v * stride + u], tint), l > 255 ? 255 : l);
}

/* On a complete aligned block, depth-test eight native samples and shade
   each half once. The first and last partial blocks stay inside the span. */
static RASTER_INLINE unsigned
coarse_texture_row(const uint16_t *image, uint32_t stride, unsigned umax, unsigned vmax,
                   uint16_t tint, fragment_t s, uint32_t dz, uint32_t du, uint32_t dv, uint32_t dw,
                   uint32_t dl, unsigned shape, uint16_t *pixels, uint16_t *depth, unsigned count)
{
    unsigned written = 0;
    while (count) {
        unsigned align = (unsigned)((0U - (uintptr_t)depth) & 15U) / sizeof(*depth);
        unsigned n = count < 4 ? count : 4;
        if (align && align < n)
            n = align;
        if (!align && !((uintptr_t)pixels & 15U) && count >= 8) {
            n = 8;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
            aie_vint32_t even =
                _aie_addw(_aie_mfcpuw(signed_value(s.z)),
                          (aie_vint32_t)(aie_vuint32_t){0, 2U * dz, 4U * dz, 6U * dz});
            aie_vuint16_t near =
                pack_fragment8(even, _aie_addw(even, _aie_mfcpuw(signed_value(dz))));
            aie_vuint16_t old = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)depth, 0);
            aie_vbool16_t mask = _aie_pcltuh(near, old);
            unsigned pass = (unsigned)_aie_pcpop_b16(mask);
            if (pass) {
#endif
                uint16_t c0 =
                    sample_material(image, stride, umax, vmax, tint, s.u + 2U * du, s.v + 2U * dv,
                                    s.w + 2U * dw, s.light + 2U * dl, shape);
                uint16_t c1 =
                    sample_material(image, stride, umax, vmax, tint, s.u + 6U * du, s.v + 6U * dv,
                                    s.w + 6U * dw, s.light + 6U * dl, shape);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
                aie_vuint16_t col = __builtin_shufflevector((aie_vuint16_t)_aie_mfcpuh(c0),
                                                            (aie_vuint16_t)_aie_mfcpuh(c1), 0, 1, 2,
                                                            3, 8, 9, 10, 11);
                _aie_savh_m(mask, near, (aie_vint16_t *)depth, 0);
                _aie_savh_m(mask, col, (aie_vint16_t *)pixels, 0);
                written += pass;
            }
#else
            written += solid_span_scalar(s.z, dz, false, c0, pixels, depth, 4);
            written += solid_span_scalar(s.z + 4U * dz, dz, false, c1, pixels + 4, depth + 4, 4);
#endif
        } else {
            unsigned i = n / 2;
            uint16_t c = sample_material(image, stride, umax, vmax, tint, s.u + i * du,
                                         s.v + i * dv, s.w + i * dw, s.light + i * dl, shape);
            written += solid_span_scalar(s.z, dz, false, c, pixels, depth, n);
        }
        s.z += dz * n;
        s.u += du * n;
        s.v += dv * n;
        s.w += dw * n;
        s.light += dl * n;
        count -= n;
        pixels += n;
        depth += n;
    }
    return written;
}

static RASTER_INLINE unsigned small_texture_row(const uint16_t *image, uint32_t stride,
                                                uint32_t max_u, uint32_t max_v, uint16_t tint,
                                                uint32_t dz, uint32_t du, uint32_t dv, uint32_t dw,
                                                uint32_t dl, fragment_t s, bool coarse,
                                                unsigned shape, uint16_t *restrict pixels,
                                                uint16_t *restrict depth, uint32_t count)
{
    if (coarse && count >= 4)
        return coarse_texture_row(image, stride, max_u, max_v, tint, s, dz, du, dv, dw, dl, shape,
                                  pixels, depth, count);
    uint16_t color = 0, tinted = 0;
    unsigned previous = UINT32_MAX, last_texel = UINT32_MAX, written = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t near = fixed_positive(s.z, ATTR_BITS);
        if (RASTER_LIKELY(near < depth[i])) {
            unsigned u, v;
            if (shape == UV_AFFINE) {
                u = fixed_positive(s.u, GRAPHICS3D_TEXEL_BITS);
                v = fixed_positive(s.v, GRAPHICS3D_TEXEL_BITS);
                if (u > max_u)
                    u = max_u;
                if (v > max_v)
                    v = max_v;
            } else {
                const uint32_t rec = small_uv_recip[s.w >> 7];
                u = shape == UV_COLUMN ? 0 : small_uv_coord(s.u, s.w, rec, max_u);
                v = shape == UV_ROW ? 0 : small_uv_coord(s.v, s.w, rec, max_v);
            }
            const uint16_t texel = image[(size_t)v * stride + u];
            unsigned light = fixed_positive(s.light, ATTR_BITS);
            if (light > 255U)
                light = 255U;
            const unsigned key = ((unsigned)texel << 8) | light;
            if (key != previous) {
                if (texel != last_texel) {
                    tinted = tint565(texel, tint);
                    last_texel = texel;
                }
                color = shade565(tinted, light);
                previous = key;
            }
            pixels[i] = color;
            depth[i] = (uint16_t)near;
            ++written;
        }
        s.z += dz; s.u += du; s.v += dv; s.w += dw; s.light += dl;
    }
    return written;
}

/* Whole-triangle path for the <=64x64 opaque perspective material. Keeping the
 * row bases and the descriptor in registers removes the per-short-span reload
 * that dominated the old one-row small_perspective_span() call. The W-range
 * test and the generic fallback are byte-for-byte the old conditions. */
static RASTER_NOINLINE void raster_small_perspective(const graphics3d_target_t *target,
                                                     const raster_t *r, uint32_t edges[3],
                                                     row_stepper_t *stepper, uint32_t *covered,
                                                     uint32_t *passed)
{
    const graphics3d_texture_t *tex = r->texture;
    const uint16_t *const image = tex->pixels;
    const uint32_t max_u = tex->width - 1U, max_v = tex->height - 1U;
    const uint32_t stride = tex->stride;
    const uint16_t tint = r->color;
    const bounds_t b = r->bounds;
    const uint32_t height = b.bottom - b.top;
    const uint32_t cstride = target->color_stride, dstride = target->depth_stride;
    uint16_t *crow = target->color + (size_t)b.top * cstride + b.left;
    uint16_t *drow = target->depth + (size_t)b.top * dstride + b.left;
    const uint32_t dz = r->z.dx, du = r->u.dx, dv = r->v.dx, dw = r->w.dx, dl = r->light.dx;
    const uint32_t z_dy = r->z.dy, u_dy = r->u.dy, v_dy = r->v.dy, w_dy = r->w.dy;
    const uint32_t l_dy = r->light.dy;
    const uint32_t dy0 = (uint32_t)r->edge[0].dy;
    const uint32_t dy1 = (uint32_t)r->edge[1].dy;
    const uint32_t dy2 = (uint32_t)r->edge[2].dy;
    uint32_t row_z = r->z.start, row_u = r->u.start, row_v = r->v.start;
    uint32_t row_w = r->w.start, row_l = r->light.start;
    uint32_t cov = 0, pass = 0;

    for (uint32_t row = 0; row < height; ++row) {
        uint32_t first, after;
        if (row_limits_core(r, edges, stepper, &first, &after)) {
            const uint32_t count = after - first;
            const fragment_t s = {
                row_z + first * dz, row_u + first * du, row_v + first * dv,
                row_l + first * dl, row_w + first * dw,
            };
            const int64_t last_w =
                (int64_t)signed_value(s.w) + (int64_t)signed_value(dw) * (count - 1);
            if (!r->perspective) {
                pass += small_texture_row(image, stride, max_u, max_v, tint, dz, du, dv, 0, dl, s,
                                          r->coarse, UV_AFFINE, crow + first, drow + first, count);
                cov += count;
            } else if (s.w >= 8192U && s.w < 131072U && last_w >= 8192 && last_w < 131072) {
                if (max_v == 0U)
                    pass +=
                        small_texture_row(image, stride, max_u, max_v, tint, dz, du, dv, dw, dl, s,
                                          r->coarse, UV_ROW, crow + first, drow + first, count);
                else if (max_u == 0U)
                    pass +=
                        small_texture_row(image, stride, max_u, max_v, tint, dz, du, dv, dw, dl, s,
                                          r->coarse, UV_COLUMN, crow + first, drow + first, count);
                else
                    pass +=
                        small_texture_row(image, stride, max_u, max_v, tint, dz, du, dv, dw, dl, s,
                                          r->coarse, UV_BOTH, crow + first, drow + first, count);
                cov += count;
            } else {
                pass += raster_span(r, s, crow + first, drow + first, count, true, 0, 0, 0, &cov);
            }
        }
        edges[0] += dy0;
        edges[1] += dy1;
        edges[2] += dy2;
        row_z += z_dy;
        row_u += u_dy;
        row_v += v_dy;
        row_w += w_dy;
        row_l += l_dy;
        crow += cstride;
        drow += dstride;
    }
    *covered += cov;
    *passed += pass;
}

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
static RASTER_INLINE aie_vint16_t shade_component8(aie_vint16_t component, aie_vint16_t light)
{
    aie_vint16_t p = _aie_addh(_aie_mulh(component, light), _aie_mfcpuh(128));
    return _aie_sraih(_aie_addh(p, _aie_sraih(p, 8)), 8);
}
#endif
static inline unsigned smooth_light_span(const raster_t *r, uint32_t z, uint32_t light,
                                         uint16_t *pixels, uint16_t *depth, unsigned count)
{
    unsigned written = 0;
    while (count) {
        unsigned n = count >= 4 ? 4 : count;
        unsigned v = fixed_positive(light + (n / 2) * r->light.dx, ATTR_BITS);
        uint16_t color = shade565(r->color, v > 255 ? 255 : v);
        written += solid_span_scalar(z, r->z.dx, false, color, pixels, depth, n);
        z += r->z.dx * n;
        light += r->light.dx * n;
        pixels += n;
        depth += n;
        count -= n;
    }
    return written;
}
static RASTER_NOINLINE unsigned solid_lit_span(const raster_t *r, uint32_t z, uint32_t light,
                                               const uint16_t *lit_lut, uint16_t *restrict pixels,
                                               uint16_t *restrict depth, uint32_t count)
{
    const uint32_t dz = r->z.dx, dl = r->light.dx;
    const uint16_t color = r->color;
    if (r->coarse && count >= 4 && (uint32_t)(dl + (2U << ATTR_BITS)) <= (4U << ATTR_BITS))
        return smooth_light_span(r, z, light, pixels, depth, count);
    unsigned written = 0;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (count >= 16 && (((uintptr_t)pixels ^ (uintptr_t)depth) & 15U) == 0) {
        while ((uintptr_t)depth & 15U) {
            unsigned near = fixed_positive(z, ATTR_BITS);
            if (near < *depth) {
                unsigned l = fixed_positive(light, ATTR_BITS);
                *pixels = shade565(color, l < 255U ? l : 255U);
                *depth = (uint16_t)near;
                ++written;
            }
            ++pixels;
            ++depth;
            --count;
            z += dz;
            light += dl;
        }
        aie_vint32_t vz = _aie_addw(_aie_mfcpuw(signed_value(z)),
                                    (aie_vint32_t)(aie_vuint32_t){0, 2U * dz, 4U * dz, 6U * dz});
        aie_vint32_t vl = _aie_addw(_aie_mfcpuw(signed_value(light)),
                                    (aie_vint32_t)(aie_vuint32_t){0, 2U * dl, 4U * dl, 6U * dl});
        const aie_vint32_t z1 = _aie_mfcpuw(signed_value(dz)), l1 = _aie_mfcpuw(signed_value(dl));
        const aie_vint32_t z8 = _aie_mfcpuw(signed_value(8U * dz)),
                           l8 = _aie_mfcpuw(signed_value(8U * dl));
        const aie_vint16_t red = _aie_mfcpuh(color >> 11), green = _aie_mfcpuh((color >> 5) & 63);
        const aie_vint16_t blue = _aie_mfcpuh(color & 31);
        uint32_t n = count & ~7U;
        for (uint32_t x = 0; x < n; x += 8, vz = _aie_addw(vz, z8), vl = _aie_addw(vl, l8)) {
            aie_vuint16_t incoming = pack_fragment8(vz, _aie_addw(vz, z1));
            aie_vuint16_t previous = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)(depth + x), 0);
            aie_vbool16_t mask = _aie_pcltuh(incoming, previous);
            unsigned passed = (unsigned)_aie_pcpop_b16(mask);
            if (!passed)
                continue;
            aie_vint16_t l = (aie_vint16_t)_aie_minuh(pack_fragment8(vl, _aie_addw(vl, l1)),
                                                      (aie_vuint16_t)_aie_mfcpuh(255));
            aie_vint16_t rg = _aie_addh(_aie_sllih(shade_component8(red, l), 11),
                                        _aie_sllih(shade_component8(green, l), 5));
            aie_vuint16_t rgb = (aie_vuint16_t)_aie_addh(rg, shade_component8(blue, l));
            _aie_savh_m(mask, incoming, (aie_vint16_t *)(depth + x), 0);
            _aie_savh_m(mask, rgb, (aie_vint16_t *)(pixels + x), 0);
            written += passed;
        }
        count -= n;
        pixels += n;
        depth += n;
        z += dz * n;
        light += dl * n;
    }
#endif
    if (dl == 0U) {
        uint32_t l = fixed_positive(light, ATTR_BITS);
        if (l > 255U)
            l = 255U;
        const uint16_t shaded = lit_lut ? lit_lut[l] : shade565(color, l);
        for (uint32_t x = 0; x < count; ++x) {
            const uint32_t near = fixed_positive(z, ATTR_BITS);
            if (near < depth[x]) {
                depth[x] = (uint16_t)near;
                pixels[x] = shaded;
                ++written;
            }
            z += dz;
        }
        return written;
    }
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t near = fixed_positive(z, ATTR_BITS);
        if (near < depth[x]) {
            uint32_t l = fixed_positive(light, ATTR_BITS);
            if (l > 255U)
                l = 255U;
            depth[x] = (uint16_t)near;
            pixels[x] = lit_lut ? lit_lut[l] : shade565(color, l);
            ++written;
        }
        z += dz;
        light += dl;
    }
    return written;
}

/* Solid-lit material has no texture and varying vertex light. The 256-entry
 * table is exactly shade565(color, light): 0..254 via the known formula and
 * 255 explicitly equal to the unmodified color. It is built only after 512
 * covered samples, so short triangles keep the direct path. */
static RASTER_NOINLINE void raster_solid_lit(const graphics3d_target_t *target, const raster_t *r,
                                             uint32_t edges[3], row_stepper_t *stepper,
                                             uint32_t *covered, uint32_t *passed)
{
    const bounds_t b = r->bounds;
    const uint32_t height = b.bottom - b.top;
    const uint32_t cstride = target->color_stride, dstride = target->depth_stride;
    uint16_t *crow = target->color + (size_t)b.top * cstride + b.left;
    uint16_t *drow = target->depth + (size_t)b.top * dstride + b.left;
    const uint32_t dz = r->z.dx, dl = r->light.dx;
    const uint32_t z_dy = r->z.dy, l_dy = r->light.dy;
    const uint32_t dy0 = (uint32_t)r->edge[0].dy;
    const uint32_t dy1 = (uint32_t)r->edge[1].dy;
    const uint32_t dy2 = (uint32_t)r->edge[2].dy;
    uint32_t row_z = r->z.start, row_l = r->light.start;
    uint32_t cov = 0, pass = 0, budget = 0;
    uint16_t lut[256];
    const uint16_t *lit_lut = NULL;

    for (uint32_t row = 0; row < height; ++row) {
        uint32_t first, after;
        if (row_limits_core(r, edges, stepper, &first, &after)) {
            const uint32_t count = after - first;
            if (!lit_lut && dl != 0U) {
                budget += count;
                /* Build only when enough rows remain to amortize 256 shades.
                 * count * rows_left is optimistic but bounded (<= 4M here);
                 * once it falls below 1024 the direct path is already cheaper. */
                if (budget >= 512U && count * (height - row) >= 1024U) {
                    for (unsigned i = 0; i < 255U; ++i)
                        lut[i] = shade565_known(r->color, i);
                    lut[255] = r->color;
                    lit_lut = lut;
                }
            }
            pass += solid_lit_span(r, row_z + first * dz, row_l + first * dl, lit_lut, crow + first,
                                   drow + first, count);
            cov += count;
        }
        edges[0] += dy0;
        edges[1] += dy1;
        edges[2] += dy2;
        row_z += z_dy;
        row_l += l_dy;
        crow += cstride;
        drow += dstride;
    }
    *covered += cov;
    *passed += pass;
}

/* Triangle-level affine rasterizer for >8x8 untinted affine triangles (loads material ONCE per tri). */
static RASTER_NOINLINE void raster_inc_affine(const graphics3d_target_t *target, const raster_t *r,
                                              uint32_t edges[3], row_stepper_t *stepper,
                                              uint32_t *covered, uint32_t *passed)
{
    const bounds_t b = r->bounds;
    const uint32_t height = b.bottom - b.top;
    const uint32_t cstride = target->color_stride;
    const uint32_t dstride = target->depth_stride;
    uint16_t *crow = target->color + (size_t)b.top * cstride + b.left;
    uint16_t *drow = target->depth + (size_t)b.top * dstride + b.left;
    uint32_t row_z = r->z.start, row_u = r->u.start, row_v = r->v.start, row_l = r->light.start;
    const uint32_t dz = r->z.dx, du = r->u.dx, dv = r->v.dx, dl = r->light.dx;
    const uint32_t z_dy = r->z.dy, u_dy = r->u.dy, v_dy = r->v.dy, l_dy = r->light.dy;
    const uint32_t dy0 = (uint32_t)r->edge[0].dy;
    const uint32_t dy1 = (uint32_t)r->edge[1].dy;
    const uint32_t dy2 = (uint32_t)r->edge[2].dy;
    uint32_t cov = 0, pass = 0;

    if (RASTER_UNLIKELY(!r->fast_uv || r->cutout || !r->fast_z)) {
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t first, after;
            if (row_limits_step(r, edges, stepper, &first, &after)) {
                const uint32_t count = after - first;
                pass += affine_span_general(r->texture,
                                            row_z + first * dz, row_u + first * du,
                                            row_v + first * dv, row_l + first * dl,
                                            dz, du, dv, dl,
                                            r->light_mode, r->const_light, r->cutout,
                                            crow + first, drow + first, count);
                cov += count;
            }
            edges[0] += dy0; edges[1] += dy1; edges[2] += dy2;
            row_z += z_dy; row_u += u_dy; row_v += v_dy; row_l += l_dy;
            crow += cstride; drow += dstride;
        }
        *covered += cov;
        *passed += pass;
        return;
    }

    const uint16_t *const image = r->texture->pixels;
    const uint8_t shift = r->tex_stride_shift;
    const uint8_t lmode = r->light_mode;

    if (lmode == LIGHT_UNLIT) {
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t first, after;
            if (row_limits_step(r, edges, stepper, &first, &after)) {
                cov += after - first;
                uint32_t z = row_z + first * dz;
                uint32_t u = row_u + first * du;
                uint32_t v = row_v + first * dv;
                for (uint32_t px = first; px < after; ++px) {
                    const uint32_t near = z >> ATTR_BITS;
                    if (near < drow[px]) {
                        drow[px] = (uint16_t)near;
                        crow[px] = image[((size_t)(v >> GRAPHICS3D_TEXEL_BITS) << shift) |
                                         (u >> GRAPHICS3D_TEXEL_BITS)];
                        ++pass;
                    }
                    z += dz; u += du; v += dv;
                }
            }
            edges[0] += dy0; edges[1] += dy1; edges[2] += dy2;
            row_z += z_dy; row_u += u_dy; row_v += v_dy;
            crow += cstride; drow += dstride;
        }
    } else if (lmode == LIGHT_UNIFORM) {
        const unsigned clight = r->const_light;
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t first, after;
            if (row_limits_step(r, edges, stepper, &first, &after)) {
                cov += after - first;
                uint32_t z = row_z + first * dz;
                uint32_t u = row_u + first * du;
                uint32_t v = row_v + first * dv;
                for (uint32_t px = first; px < after; ++px) {
                    const uint32_t near = z >> ATTR_BITS;
                    if (near < drow[px]) {
                        const uint16_t texel = image[((size_t)(v >> GRAPHICS3D_TEXEL_BITS) << shift) |
                                                     (u >> GRAPHICS3D_TEXEL_BITS)];
                        drow[px] = (uint16_t)near;
                        crow[px] = shade565_known(texel, clight);
                        ++pass;
                    }
                    z += dz; u += du; v += dv;
                }
            }
            edges[0] += dy0; edges[1] += dy1; edges[2] += dy2;
            row_z += z_dy; row_u += u_dy; row_v += v_dy;
            crow += cstride; drow += dstride;
        }
    } else {
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t first, after;
            if (row_limits_step(r, edges, stepper, &first, &after)) {
                cov += after - first;
                uint32_t z = row_z + first * dz;
                uint32_t u = row_u + first * du;
                uint32_t v = row_v + first * dv;
                uint32_t l = row_l + first * dl;
                for (uint32_t px = first; px < after; ++px) {
                    const uint32_t near = z >> ATTR_BITS;
                    if (near < drow[px]) {
                        const uint16_t texel = image[((size_t)(v >> GRAPHICS3D_TEXEL_BITS) << shift) |
                                                     (u >> GRAPHICS3D_TEXEL_BITS)];
                        const uint32_t lv = fixed_positive(l, ATTR_BITS);
                        drow[px] = (uint16_t)near;
                        crow[px] = shade565(texel, lv < 255U ? lv : 255U);
                        ++pass;
                    }
                    z += dz; u += du; v += dv; l += dl;
                }
            }
            edges[0] += dy0; edges[1] += dy1; edges[2] += dy2;
            row_z += z_dy; row_u += u_dy; row_v += v_dy; row_l += l_dy;
            crow += cstride; drow += dstride;
        }
    }
    *covered += cov;
    *passed += pass;
}

static RASTER_NOINLINE void raster_incremental(const graphics3d_target_t *target, const raster_t *r,
                                               uint32_t *covered, uint32_t *passed)
{
    const bounds_t b = r->bounds;
    const uint32_t width = b.right - b.left, height = b.bottom - b.top;
    uint32_t edges[3];
    for (unsigned i = 0; i < 3U; ++i) {
        if (!r->narrow_edges) {
            int64_t low, high;
            edge_limits(r->edge[i], r->edge[i].start, width, height, &low, &high);
            if (high < 0)
                return;
            if (low < INT32_MIN || high > INT32_MAX) {
                raster_tiled(target, r, covered, passed);
                return;
            }
        }
        edges[i] = (uint32_t)r->edge[i].start;
    }

    row_stepper_t stepper = {
        .next = r->rows,
        .span =
            {
                (uint32_t)r->edge[0].dx * (width - 1U),
                (uint32_t)r->edge[1].dx * (width - 1U),
                (uint32_t)r->edge[2].dx * (width - 1U),
            },
        .recip = {0U, 0U, 0U},
        .width = width,
    };

    const bool uniform_light = r->light_mode != LIGHT_VARYING;
    const bool solid = !r->texture && uniform_light;
    const bool untinted = r->texture && r->color == 0xffffU;

    if (!solid && untinted && !r->perspective) {
        raster_inc_affine(target, r, edges, &stepper, covered, passed);
        return;
    }

    const bool unlit = r->light_mode == LIGHT_UNLIT;
    const uint16_t solid_color = solid ? (unlit ? r->color : shade565_known(r->color, r->const_light)) : 0U;

    const uint32_t color_stride = target->color_stride;
    const uint32_t depth_stride = target->depth_stride;
    uint16_t *color_row = target->color + (size_t)b.top * color_stride + b.left;
    uint16_t *depth_row = target->depth + (size_t)b.top * depth_stride + b.left;
    uint32_t row_z = r->z.start;
    const uint32_t dz = r->z.dx, z_dy = r->z.dy;
    uint32_t cov = 0, pass = 0;

    if (solid) {
        const bool fast_z = r->fast_z;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
        aie_vint32_t aie_offsets = _aie_liw(0);
        aie_vint32_t aie_dz = _aie_liw(0);
        aie_vint32_t aie_step8 = _aie_liw(0);
        const aie_vint32_t aie_zero = _aie_liw(0);
        const aie_vuint16_t aie_rgb = (aie_vuint16_t)_aie_mfcpuh((int16_t)solid_color);
        if (width >= 8U) {
            const aie_vuint32_t offs = {0U, 2U * dz, 4U * dz, 6U * dz};
            aie_offsets = (aie_vint32_t)offs;
            aie_dz = _aie_mfcpuw(signed_value(dz));
            aie_step8 = _aie_mfcpuw(signed_value(8U * dz));
        }
#endif
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t first, after;
            /* Inline row_limits_core ONLY in solid (single call site, saves 27k calls in arena). */
            if (row_limits_core(r, edges, &stepper, &first, &after)) {
                uint32_t count = after - first;
                uint16_t *pixels = color_row + first;
                uint16_t *depth = depth_row + first;
                uint32_t z = row_z + first * dz;
                cov += count;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
                if (count >= 8U && !(((uintptr_t)pixels ^ (uintptr_t)depth) & 15U)) {
                    const uint32_t prefix = (0U - ((uintptr_t)depth >> 1)) & 7U;
                    if (count >= prefix + 8U) {
                        uint32_t rem = prefix;
                        while (rem--) {
                            const uint32_t near = fast_z ? (z >> ATTR_BITS) : fixed_positive(z, ATTR_BITS);
                            if (near < *depth) {
                                *depth = (uint16_t)near;
                                *pixels = solid_color;
                                ++pass;
                            }
                            ++pixels; ++depth; z += dz;
                        }
                        const uint32_t vcnt = (count - prefix) & ~7U;
                        aie_vint32_t vfirst = _aie_addw(_aie_mfcpuw(signed_value(z)), aie_offsets);
                        aie_vint32_t vsecond = _aie_addw(vfirst, aie_dz);
                        if (fast_z) {
                            for (uint32_t i = 0; i < vcnt; i += 8U) {
                                const aie_vuint32_t ca = _aie_satuuwh(_aie_srliw((aie_vuint32_t)vfirst, ATTR_BITS));
                                const aie_vuint32_t cb = _aie_satuuwh(_aie_srliw((aie_vuint32_t)vsecond, ATTR_BITS));
                                const aie_vuint16_t incoming = __builtin_shufflevector(
                                    (aie_vuint16_t)ca, (aie_vuint16_t)cb, 0, 8, 2, 10, 4, 12, 6, 14);
                                const aie_vuint16_t previous = _aie_lavh((aie_vint16_t *)(depth + i), 0);
                                const aie_vbool16_t write = _aie_pcltuh(incoming, previous);
                                const unsigned cnt = (unsigned)_aie_pcpop_b16(write);
                                if (cnt) {
                                    _aie_savh_m(write, incoming, (aie_vint16_t *)(depth + i), 0);
                                    _aie_savh_m(write, aie_rgb, (aie_vint16_t *)(pixels + i), 0);
                                    pass += cnt;
                                }
                                vfirst = _aie_addw(vfirst, aie_step8);
                                vsecond = _aie_addw(vsecond, aie_step8);
                            }
                        } else {
                            for (uint32_t i = 0; i < vcnt; i += 8U) {
                                const aie_vuint32_t ca = _aie_satuuwh(_aie_srliw((aie_vuint32_t)_aie_maxsw(vfirst, aie_zero), ATTR_BITS));
                                const aie_vuint32_t cb = _aie_satuuwh(_aie_srliw((aie_vuint32_t)_aie_maxsw(vsecond, aie_zero), ATTR_BITS));
                                const aie_vuint16_t incoming = __builtin_shufflevector(
                                    (aie_vuint16_t)ca, (aie_vuint16_t)cb, 0, 8, 2, 10, 4, 12, 6, 14);
                                const aie_vuint16_t previous = _aie_lavh((aie_vint16_t *)(depth + i), 0);
                                const aie_vbool16_t write = _aie_pcltuh(incoming, previous);
                                const unsigned cnt = (unsigned)_aie_pcpop_b16(write);
                                if (cnt) {
                                    _aie_savh_m(write, incoming, (aie_vint16_t *)(depth + i), 0);
                                    _aie_savh_m(write, aie_rgb, (aie_vint16_t *)(pixels + i), 0);
                                    pass += cnt;
                                }
                                vfirst = _aie_addw(vfirst, aie_step8);
                                vsecond = _aie_addw(vsecond, aie_step8);
                            }
                        }
                        pixels += vcnt;
                        depth += vcnt;
                        z += vcnt * dz;
                        count -= prefix + vcnt;
                    }
                }
#endif
                pass += solid_span_scalar(z, dz, fast_z, solid_color, pixels, depth, count);
            }
            edges[0] += (uint32_t)r->edge[0].dy;
            edges[1] += (uint32_t)r->edge[1].dy;
            edges[2] += (uint32_t)r->edge[2].dy;
            row_z += z_dy;
            color_row += color_stride;
            depth_row += depth_stride;
        }
    } else {
        const bool solid_lit = !r->texture;
        const bool persp_fast = untinted && unlit && !r->cutout;
        const bool small_material = r->texture && !r->cutout && !persp_fast &&
                                    r->texture->width <= 64 && r->texture->height <= 64;
        if (solid_lit) {
            raster_solid_lit(target, r, edges, &stepper, covered, passed);
            return;
        }
        if (small_material) {
            raster_small_perspective(target, r, edges, &stepper, covered, passed);
            return;
        }
        for (uint32_t row = 0; row < height; ++row) {
            uint32_t first, after;
            if (row_limits_step(r, edges, &stepper, &first, &after)) {
                const uint32_t count = after - first;
                if (persp_fast) {
                    pass += perspective_unlit_span(r, at(r, first, row), color_row + first,
                                                   depth_row + first, count);
                    cov += count;
                } else {
                    pass += raster_span(r, at(r, first, row), color_row + first,
                                        depth_row + first, count, true, 0, 0, 0, &cov);
                }
            }
            edges[0] += (uint32_t)r->edge[0].dy;
            edges[1] += (uint32_t)r->edge[1].dy;
            edges[2] += (uint32_t)r->edge[2].dy;
            row_z += z_dy;
            color_row += color_stride;
            depth_row += depth_stride;
        }
    }
    *covered += cov;
    *passed += pass;
}

static RASTER_NOINLINE void raster_micro(const graphics3d_target_t *target, const raster_t *r,
                                         uint32_t *covered, uint32_t *passed)
{
    const unsigned mask = r->sample_mask;
    *covered = (mask & 1U) + ((mask >> 1) & 1U) + ((mask >> 2) & 1U) + (mask >> 3);
    unsigned visible = r->surviving_samples;
    unsigned pass = 0;
    for (unsigned i = 0; visible; ++i, visible >>= 1) {
        if (!(visible & 1U))
            continue;
        const uint32_t col = i & 1U, row = i >> 1;
        const uint32_t x = r->bounds.left + col, y = r->bounds.top + row;
        uint16_t *color = target->color + (size_t)y * target->color_stride + x;
        uint16_t *depth = target->depth + (size_t)y * target->depth_stride + x;
        pass += draw_pixel(r, at(r, col, row), color, depth, true);
    }
    *passed = pass;
}

/* Each non-horizontal edge supplies one endpoint per row. Both endpoints
 * follow ceil((edge_x - half_pixel) / pixel), inclusive on the left and
 * exclusive on the right. Carry the division remainder down the edge. */

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
typedef struct {
    aie_vint32_t offsets, odd, step;
    aie_vuint16_t color;
} solid_z8_t;
static inline solid_z8_t solid_z8(uint32_t dz, uint16_t color)
{
    return (solid_z8_t){(aie_vint32_t)(aie_vuint32_t){0, 2U * dz, 4U * dz, 6U * dz},
                        _aie_mfcpuw(signed_value(dz)), _aie_mfcpuw(signed_value(8U * dz)),
                        (aie_vuint16_t)_aie_mfcpuh(color)};
}
/* Both complete native rows are aligned, including their final block.
 * Clip both ends with lane masks so short, unaligned spans can use AIE. */
static inline unsigned draw_flat8(uint16_t *color, uint16_t *depth, unsigned first, unsigned after,
                                  uint32_t start, uint32_t dz, const solid_z8_t *v)
{
    const aie_vuint16_t lanes = {0, 1, 2, 3, 4, 5, 6, 7};
    unsigned x = first & ~7U, written = 0;
    aie_vint32_t z = _aie_addw(v->offsets, _aie_mfcpuw(signed_value(start - (first - x) * dz)));
    for (; x < after; x += 8, z = _aie_addw(z, v->step)) {
        aie_vuint16_t near = pack_fragment8(z, _aie_addw(z, v->odd));
        aie_vuint16_t old = (aie_vuint16_t)_aie_lavh((aie_vint16_t *)(depth + x), 0);
        aie_vbool16_t mask = _aie_pcltuh(near, old);
        if (x < first)
            mask = _aie_pand_b16(mask, _aie_pcleuh((aie_vuint16_t)_aie_mfcpuh(first - x), lanes));
        if (after - x < 8)
            mask = _aie_pand_b16(mask, _aie_pcltuh(lanes, (aie_vuint16_t)_aie_mfcpuh(after - x)));
        unsigned visible = (unsigned)_aie_pcpop_b16(mask);
        if (visible) {
            _aie_savh_m(mask, near, (aie_vint16_t *)(depth + x), 0);
            _aie_savh_m(mask, v->color, (aie_vint16_t *)(color + x), 0);
            written += visible;
        }
    }
    return written;
}
#endif

/* Opaque model faces carry one RGB565 colour. Keep the general material
 * setup out of these small screen-space triangles. */
static RASTER_NOINLINE void raster_flat_face(const draw_ctx_t *ctx, const graphics3d_vertex_t *a,
                                             const graphics3d_vertex_t *b,
                                             const graphics3d_vertex_t *c,
                                             graphics3d_stats_t *totals)
{
    int bx = b->x - a->x, by = b->y - a->y, cx = c->x - a->x, cy = c->y - a->y;
    int area = bx * cy - by * cx;
    if (!area)
        return;
    ++totals->rasterized_triangles;
    if (area < 0) {
        const graphics3d_vertex_t *v = b;
        b = c;
        c = v;
        int t = bx;
        bx = cx;
        cx = t;
        t = by;
        by = cy;
        cy = t;
        area = -area;
    }
    const bounds_t box = ctx->tri_bounds;
    const unsigned width = box.right - box.left, max_h = box.bottom - box.top;
    const int sx = (int)box.left * SAMPLE_SCALE + SAMPLE_HALF,
              sy = (int)box.top * SAMPLE_SCALE + SAMPLE_HALF;
    const int ax = sx - a->x, ay = sy - a->y;
    const graphics3d_target_t *target = ctx->target;
    pixel_span_t spans[EDGE_ROWS];
    unsigned height = max_h, covered = 0, passed = 0;
    if (width <= 8 && height <= 8) {
        const edge_t e[] = {make_edge_delta(a, bx, by, sx, sy, true),
                            make_edge_delta(b, cx - bx, cy - by, sx, sy, true),
                            make_edge_delta(c, -cx, -cy, sx, sy, true)};
        uint32_t r0 = (uint32_t)e[0].start, r1 = (uint32_t)e[1].start, r2 = (uint32_t)e[2].start;
        for (unsigned y = 0; y < height; ++y) {
            unsigned mask = 0;
            uint32_t u = r0, v = r1, w = r2;
            for (unsigned x = 0; x < width; ++x) {
                mask |= (((u | v | w) >> 31) ^ 1U) << x;
                u += (uint32_t)e[0].dx;
                v += (uint32_t)e[1].dx;
                w += (uint32_t)e[2].dx;
            }
            unsigned pair = span8_lut[mask];
            spans[y] = (pixel_span_t){pair & 15U, pair >> 4};
            covered += spans[y].right - spans[y].left;
            r0 += (uint32_t)e[0].dy;
            r1 += (uint32_t)e[1].dy;
            r2 += (uint32_t)e[2].dy;
        }
        if (!covered)
            return;
    } else {
        int end = sample_bin(max3(a->y, b->y, c->y));
        if (end <= (int)box.top)
            return;
        if (end < (int)box.bottom)
            height = (unsigned)end - box.top;
        walk_edge(spans, &box, a, b);
        walk_edge(spans, &box, b, c);
        walk_edge(spans, &box, c, a);
        for (unsigned y = 0; y < height; ++y)
            covered += spans[y].right - spans[y].left;
        if (!covered)
            return;
    }
    const plane_basis_t basis = {.area = area,
                                 .reciprocal = UINT32_MAX / (unsigned)area,
                                 .bx = bx * SAMPLE_SCALE,
                                 .by = by * SAMPLE_SCALE,
                                 .cx = cx * SAMPLE_SCALE,
                                 .cy = cy * SAMPLE_SCALE,
                                 .px = ax / SAMPLE_SCALE,
                                 .py = ay / SAMPLE_SCALE,
                                 .fx = ax % SAMPLE_SCALE,
                                 .fy = ay % SAMPLE_SCALE};
    plane_t z =
        make_plane(&basis, (int)a->z << ATTR_BITS, (int)b->z << ATTR_BITS, (int)c->z << ATTR_BITS);
    uint16_t color = shade565(ctx->color, a->light);
    uint16_t *cr = target->color + (size_t)box.top * target->color_stride + box.left;
    uint16_t *dr = target->depth + (size_t)box.top * target->depth_stride + box.left;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    const bool vector = width >= 8 && !(target->width & 7U) && !(target->color_stride & 7U) &&
                        !(target->depth_stride & 7U) &&
                        !(((uintptr_t)target->color | (uintptr_t)target->depth) & 15U);
    const solid_z8_t packed = solid_z8(z.dx, color);
#endif
    if (a->light != b->light || a->light != c->light) {
        raster_t r = {.color = ctx->color,
                      .coarse = ctx->coarse,
                      .z = z,
                      .light = make_plane(&basis, (int)a->light << ATTR_BITS,
                                          (int)b->light << ATTR_BITS, (int)c->light << ATTR_BITS)};
        for (unsigned y = 0; y < height; ++y) {
            unsigned x = spans[y].left, count = spans[y].right - x;
            if (count)
                passed += solid_lit_span(&r, z.start + x * z.dx, r.light.start + x * r.light.dx,
                                         NULL, cr + x, dr + x, count);
            z.start += z.dy;
            r.light.start += r.light.dy;
            cr += target->color_stride;
            dr += target->depth_stride;
        }
    } else
        for (unsigned y = 0; y < height; ++y) {
            unsigned x = spans[y].left, end = spans[y].right;
            uint32_t v = z.start + x * z.dx;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
            if (vector && end - x >= 7)
                passed += draw_flat8(cr - box.left, dr - box.left, box.left + x, box.left + end, v,
                                     z.dx, &packed);
            else
#endif
                for (; x < end; ++x, v += z.dx) {
                    unsigned near = fixed_positive(v, ATTR_BITS);
                    if (near < dr[x]) {
                        dr[x] = (uint16_t)near;
                        cr[x] = color;
                        ++passed;
                    }
                }
            z.start += z.dy;
            cr += target->color_stride;
            dr += target->depth_stride;
        }
    totals->covered_pixels = saturating_add(totals->covered_pixels, covered);
    totals->depth_passed_pixels = saturating_add(totals->depth_passed_pixels, passed);
}

/* General path for >8x8 triangles, solid arena, cutout, tinted, perspective, and reference. */
static RASTER_NOINLINE void setup_and_raster(const draw_ctx_t *ctx,
                                             const graphics3d_vertex_t *a,
                                             const graphics3d_vertex_t *b,
                                             const graphics3d_vertex_t *c,
                                             graphics3d_stats_t *totals)
{
    const bounds_t bounds = ctx->tri_bounds;
    const bool narrow = ctx->tri_narrow;
    int32_t abx = b->x - a->x, aby = b->y - a->y;
    int32_t acx = c->x - a->x, acy = c->y - a->y;
    int64_t area = narrow ? (int64_t)(abx * acy - aby * acx) :
                            (int64_t)abx * acy - (int64_t)aby * acx;
    if (!area)
        return;
    ++totals->rasterized_triangles;

    if (area < 0) {
        const graphics3d_vertex_t *tmp = b;
        b = c;
        c = tmp;
        const int32_t tx = abx, ty = aby;
        abx = acx; aby = acy;
        acx = tx; acy = ty;
        area = -area;
    }

    const int32_t x = (int32_t)(bounds.left << SAMPLE_BITS) + SAMPLE_HALF;
    const int32_t y = (int32_t)(bounds.top << SAMPLE_BITS) + SAMPLE_HALF;
    raster_t r;
    r.rows = NULL;
    r.bounds = bounds;
    r.texture = ctx->texture;
    r.color = ctx->color;
    r.tex_stride_shift = ctx->tex_stride_shift;
    r.cutout = ctx->cutout;
    r.coarse = ctx->coarse;
    r.perspective = false;
    r.narrow_edges = narrow;
    r.sample_mask = 0;
    r.edge[0] = make_edge_delta(a, abx, aby, x, y, narrow);
    r.edge[1] = make_edge_delta(b, c->x - b->x, c->y - b->y, x, y, narrow);
    r.edge[2] = make_edge_delta(c, -acx, -acy, x, y, narrow);

    const uint32_t width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const graphics3d_target_t *target = ctx->target;
    const uint16_t min_z = min3_u16(a->z, b->z, c->z);
    const uint32_t safe_z = narrow && min_z > 2U ? (uint32_t)min_z - 2U : 0U;
    r.fast_z = safe_z != 0U;

    if (!ctx->reference && width <= 2U && height <= 2U) {
        uint8_t mask = 0;
        int64_t r0 = r.edge[0].start, r1 = r.edge[1].start, r2 = r.edge[2].start;
        for (unsigned row = 0; row < height; ++row) {
            if ((r0 | r1 | r2) >= 0)
                mask |= (uint8_t)(1U << (2U * row));
            if (width > 1U && (((r0 + r.edge[0].dx) | (r1 + r.edge[1].dx) |
                                (r2 + r.edge[2].dx)) >= 0))
                mask |= (uint8_t)(2U << (2U * row));
            r0 += r.edge[0].dy;
            r1 += r.edge[1].dy;
            r2 += r.edge[2].dy;
        }
        if (!mask)
            return;
        const uint32_t cov = (mask & 1U) + ((mask >> 1) & 1U) + ((mask >> 2) & 1U) + (mask >> 3);
        const uint16_t *depth = target->depth + (size_t)bounds.top * target->depth_stride + bounds.left;
        if (safe_z) {
            bool any_near = false;
            for (unsigned i = 0, m = mask; m; ++i, m >>= 1) {
                if ((m & 1U) && depth[(size_t)(i >> 1) * target->depth_stride + (i & 1U)] > safe_z) {
                    any_near = true;
                    break;
                }
            }
            if (!any_near) {
                totals->covered_pixels = saturating_add(totals->covered_pixels, cov);
                return;
            }
        }
        r.sample_mask = mask;
    } else if (width == 1U && height == 1U && (r.edge[0].start | r.edge[1].start | r.edge[2].start) < 0) {
        return;
    }

    const int32_t ax = x - a->x, ay = y - a->y;
    const plane_basis_t basis = {
        .area = area,
        .reciprocal = area <= UINT32_MAX ? UINT32_MAX / (uint32_t)area : 0U,
        .bx = abx * SAMPLE_SCALE,
        .by = aby * SAMPLE_SCALE,
        .cx = acx * SAMPLE_SCALE,
        .cy = acy * SAMPLE_SCALE,
        .px = ax / SAMPLE_SCALE, .py = ay / SAMPLE_SCALE,
        .fx = ax % SAMPLE_SCALE, .fy = ay % SAMPLE_SCALE,
    };
    r.z = make_plane(&basis, (int32_t)a->z << ATTR_BITS, (int32_t)b->z << ATTR_BITS,
                     (int32_t)c->z << ATTR_BITS);

    if (r.sample_mask) {
        const uint16_t *depth = target->depth + (size_t)bounds.top * target->depth_stride + bounds.left;
        uint8_t surviving = 0;
        for (unsigned i = 0, m = r.sample_mask; m; ++i, m >>= 1) {
            if (!(m & 1U))
                continue;
            const unsigned cx = i & 1U, cy = i >> 1;
            const uint32_t z = r.z.start + cx * r.z.dx + cy * r.z.dy;
            if (fixed_positive(z, ATTR_BITS) < depth[(size_t)cy * target->depth_stride + cx])
                surviving |= (uint8_t)(1U << i);
        }
        if (!surviving) {
            const unsigned m = r.sample_mask;
            const uint32_t cov = (m & 1U) + ((m >> 1) & 1U) + ((m >> 2) & 1U) + (m >> 3);
            totals->covered_pixels = saturating_add(totals->covered_pixels, cov);
            return;
        }
        r.surviving_samples = surviving;
    }

    pixel_span_t rows[EDGE_ROWS];
    if (!ctx->reference && narrow && width > 8 && height >= 8 && height <= EDGE_ROWS) {
        rows[height - 1] = (pixel_span_t){0, 0};
        walk_edge(rows, &bounds, a, b);
        walk_edge(rows, &bounds, b, c);
        walk_edge(rows, &bounds, c, a);
        r.rows = rows;
    }
    setup_material(&r, &basis, a, b, c);

    uint32_t covered = 0, passed = 0;
    if (r.sample_mask)
        raster_micro(target, &r, &covered, &passed);
    else if (ctx->reference)
        raster_reference(target, &r, &covered, &passed);
    else
        raster_incremental(target, &r, &covered, &passed);
    totals->covered_pixels = saturating_add(totals->covered_pixels, covered);
    totals->depth_passed_pixels = saturating_add(totals->depth_passed_pixels, passed);
}

/* Single bbox clip + dispatch: zero redundant bbox calculation, zero stack spills on culled tris. */
static RASTER_INLINE void render_triangle_ctx(draw_ctx_t *ctx,
                                              const graphics3d_vertex_t *a,
                                              const graphics3d_vertex_t *b,
                                              const graphics3d_vertex_t *c,
                                              graphics3d_stats_t *totals)
{
    const int32_t min_x = min3(a->x, b->x, c->x), max_x = max3(a->x, b->x, c->x);
    const int32_t lo_x = sample_bin(min_x), hi_x = sample_bin(max_x + 1);
    if (lo_x == hi_x || lo_x >= (int32_t)ctx->bounds.right || hi_x <= (int32_t)ctx->bounds.left)
        return;
    const int32_t min_y = min3(a->y, b->y, c->y), max_y = max3(a->y, b->y, c->y);
    const int32_t lo_y = sample_bin(min_y), hi_y = sample_bin(max_y + 1);
    if (lo_y == hi_y || lo_y >= (int32_t)ctx->bounds.bottom || hi_y <= (int32_t)ctx->bounds.top)
        return;

    const uint32_t left = lo_x < (int32_t)ctx->bounds.left ? ctx->bounds.left : (uint32_t)lo_x;
    const uint32_t right = hi_x > (int32_t)ctx->bounds.right ? ctx->bounds.right : (uint32_t)hi_x;
    const uint32_t top = lo_y < (int32_t)ctx->bounds.top ? ctx->bounds.top : (uint32_t)lo_y;
    const uint32_t bottom = hi_y > (int32_t)ctx->bounds.bottom ? ctx->bounds.bottom : (uint32_t)hi_y;
    if (left >= right || top >= bottom)
        return;

    const int32_t span_or = (max_x - min_x) | (max_y - min_y);
    ctx->tri_bounds = (bounds_t){left, top, right, bottom};
    ctx->tri_narrow = span_or <= 32767;

    if (!ctx->reference && !ctx->cutout && !ctx->texture && span_or <= SMALL_NARROW_LIMIT &&
        bottom - top <= EDGE_ROWS) {
        raster_flat_face(ctx, a, b, c, totals);
        return;
    }
    if (ctx->fast_affine && !a->inv_w && span_or <= SMALL_NARROW_LIMIT &&
        (right - left) <= 8U && (bottom - top) <= 8U) {
        raster_small_affine(ctx, a, b, c, totals);
        return;
    }
    setup_and_raster(ctx, a, b, c, totals);
}

static bool draw_bounds(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                        graphics3d_mode_t mode, graphics3d_stats_t *stats, bounds_t *bounds,
                        memory_range_t *color, memory_range_t *depth)
{
    return (mode == GRAPHICS3D_REFERENCE || mode == GRAPHICS3D_INCREMENTAL ||
            mode == GRAPHICS3D_INCREMENTAL_CUTOUT || mode == GRAPHICS3D_REFERENCE_CUTOUT) &&
           target_bounds(target, scissor, bounds, color, depth) &&
           (!stats || disjoint(stats, 1U, sizeof(*stats), *color, *depth));
}

int graphics3d_draw(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                    const graphics3d_triangle_t *triangles, size_t count,
                    graphics3d_mode_t mode, graphics3d_stats_t *stats)
{
    memory_range_t color, depth;
    bounds_t bounds;
    if (count > UINT32_MAX || !draw_bounds(target, scissor, mode, stats, &bounds, &color, &depth) ||
        (count && !disjoint(triangles, count, sizeof(*triangles), color, depth)))
        return GRAPHICS3D_INVALID;

    for (size_t i = 0; i < count; ++i) {
        const graphics3d_triangle_t *tri = &triangles[i];
        if ((tri->texture && !validate_texture(tri->texture, color, depth)) ||
            !validate_vertices(&tri->v[0], &tri->v[1], &tri->v[2], tri->texture != NULL))
            return GRAPHICS3D_INVALID;
    }
    const bool cutout = mode == GRAPHICS3D_INCREMENTAL_CUTOUT || mode == GRAPHICS3D_REFERENCE_CUTOUT;
    const bool reference = mode == GRAPHICS3D_REFERENCE || mode == GRAPHICS3D_REFERENCE_CUTOUT;
    draw_ctx_t ctx = {
        .target = target,
        .bounds = bounds,
        .tex_stride_shift = 0xFFU,
        .cutout = cutout,
        .reference = reference,
    };
    graphics3d_stats_t totals = {.submitted_triangles = (uint32_t)count};
    for (size_t i = 0; i < count; ++i) {
        const graphics3d_triangle_t *tri = &triangles[i];
        ctx.texture = tri->texture;
        ctx.tex_stride_shift = tri->texture ? pow2_shift(tri->texture->stride) : 0xFFU;
        ctx.color = tri->color;
        ctx.fast_affine = !reference && !cutout && tri->texture &&
                          tri->color == 0xffffU && ctx.tex_stride_shift != 0xFFU;
        render_triangle_ctx(&ctx, &tri->v[0], &tri->v[1], &tri->v[2], &totals);
    }
    if (stats)
        *stats = totals;
    return GRAPHICS3D_OK;
}

static bool validate_shared_vertices(const graphics3d_vertex_t *vertices, size_t count,
                                     bool textured)
{
    const bool affine = vertices[0].inv_w == 0U;
    if (textured && affine) {
        uint32_t bad = 0;
        for (size_t i = 0; i < count; ++i) {
            const graphics3d_vertex_t *v = &vertices[i];
            bad |= ((uint32_t)v->x + POSITION_LIMIT > 2U * POSITION_LIMIT) |
                   ((uint32_t)v->y + POSITION_LIMIT > 2U * POSITION_LIMIT) |
                   ((uint32_t)v->u + TEXTURE_LIMIT > 2U * TEXTURE_LIMIT) |
                   ((uint32_t)v->v + TEXTURE_LIMIT > 2U * TEXTURE_LIMIT) |
                   v->inv_w;
        }
        return bad == 0U;
    }
    for (size_t i = 0; i < count; ++i)
        if (!valid_position(&vertices[i]) || (textured && !valid_texcoord(&vertices[i], affine)))
            return false;
    return true;
}

static bool validate_indexed(const graphics3d_indexed_batch_t *batch, memory_range_t color,
                             memory_range_t depth)
{
    if ((uintptr_t)batch % _Alignof(graphics3d_indexed_batch_t) ||
        !disjoint(batch, 1U, sizeof(*batch), color, depth) ||
        batch->triangle_count > UINT32_MAX || batch->vertex_count > (uint32_t)UINT16_MAX + 1U ||
        batch->texture_count > UINT16_MAX)
        return false;

    if (batch->texture_count &&
        ((uintptr_t)batch->textures % _Alignof(graphics3d_texture_t) ||
         !disjoint(batch->textures, batch->texture_count, sizeof(*batch->textures), color, depth)))
        return false;
    for (size_t i = 0; i < batch->texture_count; ++i) {
        if (!validate_texture(&batch->textures[i], color, depth))
            return false;
    }
    if (!batch->triangle_count)
        return true;

    if ((uintptr_t)batch->vertices % _Alignof(graphics3d_vertex_t) ||
        (uintptr_t)batch->triangles % _Alignof(graphics3d_indexed_triangle_t) ||
        !disjoint(batch->vertices, batch->vertex_count, sizeof(*batch->vertices), color, depth) ||
        !disjoint(batch->triangles, batch->triangle_count, sizeof(*batch->triangles), color, depth))
        return false;

    const bool all_vertices_valid = batch->triangle_count > batch->vertex_count / 3U &&
        validate_shared_vertices(batch->vertices, batch->vertex_count, batch->texture_count != 0U);
    for (size_t i = 0; i < batch->triangle_count; ++i) {
        const graphics3d_indexed_triangle_t *tri = &batch->triangles[i];
        const bool textured = tri->texture_index != GRAPHICS3D_INDEXED_SOLID;
        if (tri->vertex[0] >= batch->vertex_count || tri->vertex[1] >= batch->vertex_count ||
            tri->vertex[2] >= batch->vertex_count ||
            (textured && tri->texture_index >= batch->texture_count))
            return false;
        if (!all_vertices_valid &&
            !validate_vertices(&batch->vertices[tri->vertex[0]], &batch->vertices[tri->vertex[1]],
                               &batch->vertices[tri->vertex[2]], textured))
            return false;
    }
    return true;
}

static int draw_indexed(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                        const graphics3d_indexed_batch_t *batch, graphics3d_mode_t mode,
                        graphics3d_stats_t *stats, const uint8_t *coarse, size_t count)
{
    memory_range_t color, depth;
    bounds_t bounds;
    if (!draw_bounds(target, scissor, mode, stats, &bounds, &color, &depth) ||
        !validate_indexed(batch, color, depth))
        return GRAPHICS3D_INVALID;

    if (coarse &&
        (count < batch->triangle_count ||
         (batch->triangle_count && !disjoint(coarse, batch->triangle_count, 1, color, depth))))
        return GRAPHICS3D_INVALID;
    const bool cutout = mode == GRAPHICS3D_INCREMENTAL_CUTOUT || mode == GRAPHICS3D_REFERENCE_CUTOUT;
    const bool reference = mode == GRAPHICS3D_REFERENCE || mode == GRAPHICS3D_REFERENCE_CUTOUT;
    draw_ctx_t ctx = {
        .target = target,
        .bounds = bounds,
        .tex_stride_shift = 0xFFU,
        .cutout = cutout,
        .reference = reference,
    };
    graphics3d_stats_t totals = {.submitted_triangles = (uint32_t)batch->triangle_count};
    for (size_t i = 0; i < batch->triangle_count; ++i) {
        const graphics3d_indexed_triangle_t *tri = &batch->triangles[i];
        const graphics3d_texture_t *tex = tri->texture_index == GRAPHICS3D_INDEXED_SOLID ?
            NULL : &batch->textures[tri->texture_index];
        ctx.coarse = coarse && coarse[i];
        ctx.texture = tex;
        ctx.tex_stride_shift = tex ? pow2_shift(tex->stride) : 0xFFU;
        ctx.color = tri->color;
        ctx.fast_affine = !reference && !cutout && tex &&
                          tri->color == 0xffffU && ctx.tex_stride_shift != 0xFFU;
        render_triangle_ctx(&ctx, &batch->vertices[tri->vertex[0]],
                            &batch->vertices[tri->vertex[1]], &batch->vertices[tri->vertex[2]],
                            &totals);
    }
    if (stats)
        *stats = totals;
    return GRAPHICS3D_OK;
}

int graphics3d_draw_indexed(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                            const graphics3d_indexed_batch_t *batch, graphics3d_mode_t mode,
                            graphics3d_stats_t *stats)
{
    return draw_indexed(target, scissor, batch, mode, stats, NULL, 0);
}

int graphics3d_draw_indexed_lod(const graphics3d_target_t *target, const graphics3d_rect_t *scissor,
                                const graphics3d_indexed_batch_t *batch, const uint8_t *coarse,
                                size_t coarse_count, graphics3d_stats_t *stats)
{
    if (!coarse && coarse_count)
        return GRAPHICS3D_INVALID;
    return draw_indexed(target, scissor, batch, GRAPHICS3D_INCREMENTAL, stats, coarse,
                        coarse_count);
}

static bool validate_mesh_indices_range(const uint16_t *indices, size_t index_count,
                                        uint32_t first, uint32_t count)
{
    size_t i = 0;
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (index_count >= 16U) {
        while (i < index_count && ((uintptr_t)(indices + i) & 15U)) {
            if ((uint32_t)indices[i] - first >= count)
                return false;
            ++i;
        }
        if (index_count - i >= 8U) {
            aie_vuint16_t vmin = *(const aie_pixels_t *)(indices + i);
            aie_vuint16_t vmax = vmin;
            i += 8U;
            while (index_count - i >= 16U) {
                const aie_pixels_t *p = (const aie_pixels_t *)(indices + i);
                const aie_vuint16_t v0 = p[0];
                const aie_vuint16_t v1 = p[1];
                vmin = _aie_minuh(vmin, _aie_minuh(v0, v1));
                vmax = _aie_maxuh(vmax, _aie_maxuh(v0, v1));
                i += 16U;
            }
            while (index_count - i >= 8U) {
                const aie_vuint16_t v0 = *(const aie_pixels_t *)(indices + i);
                vmin = _aie_minuh(vmin, v0);
                vmax = _aie_maxuh(vmax, v0);
                i += 8U;
            }
            _Alignas(16) uint16_t lo_lanes[8], hi_lanes[8];
            *(aie_pixels_t *)lo_lanes = vmin;
            *(aie_pixels_t *)hi_lanes = vmax;
            uint32_t min_v = UINT16_MAX, max_v = 0U;
            for (unsigned lane = 0; lane < 8U; ++lane) {
                if (lo_lanes[lane] < min_v) min_v = lo_lanes[lane];
                if (hi_lanes[lane] > max_v) max_v = hi_lanes[lane];
            }
            if (min_v < first || max_v >= first + count)
                return false;
        }
    }
#endif
    for (; i < index_count; ++i) {
        if ((uint32_t)indices[i] - first >= count)
            return false;
    }
    return true;
}

static bool validate_mesh(const graphics3d_mesh_batch_t *mesh, memory_range_t color,
                          memory_range_t depth)
{
    const uint32_t vertex_limit = (uint32_t)UINT16_MAX + 1U;
    if ((uintptr_t)mesh % _Alignof(graphics3d_mesh_batch_t) ||
        !disjoint(mesh, 1U, sizeof(*mesh), color, depth) ||
        mesh->index_count % 3U || mesh->index_count / 3U > UINT32_MAX ||
        mesh->first_index > vertex_limit || mesh->vertex_count > vertex_limit - mesh->first_index)
        return false;
    if (mesh->texture &&
        ((uintptr_t)mesh->texture % _Alignof(graphics3d_texture_t) ||
         !validate_texture(mesh->texture, color, depth)))
        return false;
    if (!mesh->index_count)
        return true;

    if ((uintptr_t)mesh->vertices % _Alignof(graphics3d_vertex_t) ||
        (uintptr_t)mesh->indices % _Alignof(uint16_t) ||
        !disjoint(mesh->vertices, mesh->vertex_count, sizeof(*mesh->vertices), color, depth) ||
        !disjoint(mesh->indices, mesh->index_count, sizeof(*mesh->indices), color, depth))
        return false;

    const bool textured = mesh->texture != NULL;
    const bool all_vertices_valid = mesh->index_count >= mesh->vertex_count &&
        validate_shared_vertices(mesh->vertices, mesh->vertex_count, textured);
    const uint32_t first = mesh->first_index;
    const uint32_t count = (uint32_t)mesh->vertex_count;
    if (all_vertices_valid)
        return validate_mesh_indices_range(mesh->indices, mesh->index_count, first, count);
    for (size_t i = 0; i < mesh->index_count; i += 3U) {
        const uint32_t a = (uint32_t)mesh->indices[i] - first;
        const uint32_t b = (uint32_t)mesh->indices[i + 1U] - first;
        const uint32_t c = (uint32_t)mesh->indices[i + 2U] - first;
        if (a >= count || b >= count || c >= count)
            return false;
        if (!validate_vertices(&mesh->vertices[a], &mesh->vertices[b], &mesh->vertices[c], textured))
            return false;
    }
    return true;
}

int graphics3d_draw_mesh(const graphics3d_target_t *target,
                         const graphics3d_rect_t *scissor,
                         const graphics3d_mesh_batch_t *mesh,
                         graphics3d_mode_t mode, graphics3d_stats_t *stats)
{
    memory_range_t color, depth;
    bounds_t bounds;
    if (!draw_bounds(target, scissor, mode, stats, &bounds, &color, &depth) ||
        !validate_mesh(mesh, color, depth))
        return GRAPHICS3D_INVALID;

    const bool cutout = mode == GRAPHICS3D_INCREMENTAL_CUTOUT || mode == GRAPHICS3D_REFERENCE_CUTOUT;
    const bool reference = mode == GRAPHICS3D_REFERENCE || mode == GRAPHICS3D_REFERENCE_CUTOUT;
    const uint8_t shift = mesh->texture ? pow2_shift(mesh->texture->stride) : 0xFFU;
    draw_ctx_t ctx = {
        .target = target,
        .bounds = bounds,
        .texture = mesh->texture,
        .color = mesh->color,
        .tex_stride_shift = shift,
        .cutout = cutout,
        .reference = reference,
        .fast_affine = !reference && !cutout && mesh->texture &&
                       mesh->color == 0xffffU && shift != 0xFFU,
    };
    graphics3d_stats_t totals = {.submitted_triangles = (uint32_t)(mesh->index_count / 3U)};
    const uint32_t first = mesh->first_index;
    const graphics3d_vertex_t *vertices = mesh->vertices;
    const uint16_t *indices = mesh->indices;
    for (size_t i = 0; i < mesh->index_count; i += 3U) {
        render_triangle_ctx(&ctx, &vertices[indices[i] - first],
                            &vertices[indices[i + 1U] - first], &vertices[indices[i + 2U] - first],
                            &totals);
    }
    if (stats)
        *stats = totals;
    return GRAPHICS3D_OK;
}
