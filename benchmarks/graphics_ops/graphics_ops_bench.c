#include "graphics_ops_bench.h"

#include "graphics3d.h"
#include "graphics565.h"
#include "graphics565_damage.h"

#include <stdint.h>

/*
 * Host/board-shared deterministic benchmark.
 * Only public library calls are timed against independent scalar goldens.
 * No hardware, OS, allocation, or floating point is used here.
 */

#define SENTINEL UINT16_C(0xA55A)
#define RGB_SENTINEL UINT8_C(0x5A)
#define MAX_PITCH 512U
#define MAX_HEIGHT 854U
#define ARENA_PIXELS (MAX_PITCH * MAX_HEIGHT)
#define RGB_BYTES (MAX_PITCH * MAX_HEIGHT * 3U)
#define TAIL_ELEMS 64U
#define TEX_W 48U
#define TEX_H 48U
#define TEX_PITCH 64U

_Alignas(16) static uint16_t g_a[ARENA_PIXELS];
_Alignas(16) static uint16_t g_b[ARENA_PIXELS];
_Alignas(16) static uint8_t g_mask[MAX_PITCH * MAX_HEIGHT];
_Alignas(16) static uint8_t g_rgb[RGB_BYTES];
static uint16_t g_tex[TEX_PITCH * TEX_H];

static graphics565_context_t g_ctx;
static graphics3d_texture_t g_tex_desc;
static graphics3d_triangle_t g_scene_tris[8];
static graphics3d_triangle_t g_solid_small[5];
static graphics3d_triangle_t g_solid_full[6];
static graphics3d_stats_t g_parity_stats;
static uint32_t g_parity_hash;
static int g_parity_ready;

_Static_assert(sizeof(g_a) + sizeof(g_b) + sizeof(g_mask) + sizeof(g_rgb) + sizeof(g_tex) +
                   sizeof(g_scene_tris) + sizeof(g_solid_small) + sizeof(g_solid_full) <
                   6U * 1024U * 1024U,
               "static benchmark BSS limit");

typedef struct {
    int64_t dx[3], dy[3];
    int32_t x0[3], y0[3];
    uint8_t tl[3];
    uint16_t z, color;
} gold_tri_t;

static gold_tri_t g_gold[8];

static uint16_t pattern565(unsigned x, unsigned y)
{
    uint32_t v = (uint32_t)x * UINT32_C(0x9e37) ^ (uint32_t)y * UINT32_C(0x85eb) ^
                 ((uint32_t)(x + 3U) * (uint32_t)(y + 7U) * UINT32_C(0x45d9));
    v ^= v >> 7;
    return (uint16_t)(v * UINT32_C(0x1f1f) + UINT32_C(0x1234));
}

static uint8_t pattern_alpha(unsigned x, unsigned y)
{
    return (uint8_t)((((uint32_t)x * 53U + (uint32_t)y * 97U + 11U) ^
                      ((uint32_t)x * (uint32_t)y * 29U)) & 0xffU);
}

static uint32_t hash16(uint32_t h, uint16_t v)
{
    h = (h ^ (v & 0xffU)) * UINT32_C(16777619);
    h = (h ^ (v >> 8)) * UINT32_C(16777619);
    return h;
}

static uint32_t hash8(uint32_t h, uint8_t v)
{
    return (h ^ v) * UINT32_C(16777619);
}

static unsigned tail_words(unsigned used)
{
    return used + TAIL_ELEMS <= ARENA_PIXELS ? TAIL_ELEMS : 0U;
}

static unsigned tail_bytes(unsigned used)
{
    return used + TAIL_ELEMS <= RGB_BYTES ? TAIL_ELEMS : 0U;
}

static void reset_pixels(uint16_t *p, unsigned pitch, unsigned height)
{
    const unsigned used = pitch * height;
    const unsigned total = used + tail_words(used);
    for (unsigned i = 0; i < total; ++i)
        p[i] = SENTINEL;
}

static void reset_rgb(uint8_t *p, unsigned used, unsigned prefix)
{
    const unsigned total = prefix + used + tail_bytes(prefix + used);
    for (unsigned i = 0; i < total; ++i)
        p[i] = RGB_SENTINEL;
}

static void fill_source(uint16_t *p, unsigned pitch, unsigned height)
{
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < pitch; ++x)
            p[(size_t)y * pitch + x] = pattern565(x, y);
}

static uint16_t mix565(uint16_t base, uint16_t src, unsigned alpha)
{
    const unsigned inv = 32U - alpha;
    const unsigned r = (((base >> 11) & 31U) * inv + ((src >> 11) & 31U) * alpha) / 32U;
    const unsigned g = (((base >> 5) & 63U) * inv + ((src >> 5) & 63U) * alpha) / 32U;
    const unsigned b = ((base & 31U) * inv + (src & 31U) * alpha) / 32U;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static unsigned align_bytes_of(const void *ptr)
{
    const uintptr_t v = (uintptr_t)ptr;
    if (!v)
        return 0U;
    unsigned a = 1U;
    while (a < 64U && (v & a) == 0U)
        a <<= 1;
    return a;
}

typedef struct {
    const char *id, *op, *backend;
    unsigned width, height, pitch, src_pitch;
    unsigned x, y, rect_w, rect_h;
    uint32_t effective_bytes;
    const void *arg;
    void (*setup)(const void *arg);
    void (*prepare)(const void *arg);
    void (*opfn)(const void *arg);
    int (*verify)(const void *arg, uint32_t *checksum);
    const void *(*align_ptr)(const void *arg);
} bench_case_t;

typedef uint32_t (*clock_fn_t)(void *);
typedef void (*result_fn_t)(void *, const graphics_ops_result_t *);

static void emit_result(const bench_case_t *bc, const char *phase, unsigned sample,
                        uint32_t elapsed_us, uint32_t checksum, int check_ok,
                        result_fn_t emit, void *user)
{
    graphics_ops_result_t r;
    r.sample = sample;
    r.phase = phase;
    r.case_id = bc->id;
    r.op = bc->op;
    r.backend = bc->backend;
    r.width = bc->width;
    r.height = bc->height;
    r.pitch = bc->pitch;
    r.src_pitch = bc->src_pitch;
    r.x = bc->x;
    r.y = bc->y;
    r.rect_w = bc->rect_w;
    r.rect_h = bc->rect_h;
    r.align_bytes = align_bytes_of(bc->align_ptr ? bc->align_ptr(bc->arg) : NULL);
    r.effective_bytes = bc->effective_bytes;
    r.elapsed_us = elapsed_us;
    r.checksum = checksum;
    r.check_ok = check_ok;
    emit(user, &r);
}

static int bench_case(const bench_case_t *bc, uint32_t samples, clock_fn_t clock_us,
                      result_fn_t emit, void *user)
{
    int ok = 1;
    uint32_t sum = 0;
    int valid;
    if (bc->setup)
        bc->setup(bc->arg);
    bc->prepare(bc->arg);
    bc->opfn(bc->arg);
    valid = bc->verify(bc->arg, &sum);
    emit_result(bc, "verify", 0U, 0U, sum, valid, emit, user);
    ok &= valid;
    for (uint32_t s = 0; s < samples; ++s) {
        uint32_t t0, t1;
        bc->prepare(bc->arg);
        t0 = clock_us(user);
        bc->opfn(bc->arg);
        t1 = clock_us(user);
        sum = 0;
        valid = bc->verify(bc->arg, &sum);
        emit_result(bc, "timed", s, t1 - t0, sum, valid, emit, user);
        ok &= valid;
    }
    return ok;
}

/* ---------------------------------------------------------------- fill */
typedef struct {
    unsigned sw, sh, pitch, x, y, rw, rh;
    uint16_t color;
    int rc;
    graphics565_surface_t dst;
    graphics565_command_t cmd;
} fill_arg_t;

static void fill_prepare(const void *vp)
{
    fill_arg_t *a = (fill_arg_t *)vp;
    reset_pixels(g_a, a->pitch, a->sh);
    a->dst = (graphics565_surface_t){g_a, (size_t)a->pitch * a->sh, a->sw, a->sh, a->pitch};
    a->cmd = (graphics565_command_t){.op = GRAPHICS565_CLEAR, .dst = &a->dst,
                                     .rect = {a->x, a->y, a->rw, a->rh}, .color = a->color};
}

static int submit_cpu(const graphics565_command_t *cmd)
{
    uint32_t fence = 0;
    int rc = graphics565_submit(&g_ctx, cmd, 1U, GRAPHICS565_CPU, NULL, &fence);
    if (!rc) {
        unsigned guard = 0;
        do {
            rc = graphics565_poll(&g_ctx, fence);
        } while (rc == GRAPHICS565_PENDING && ++guard < 1000000U);
        if (rc == GRAPHICS565_PENDING)
            rc = GRAPHICS565_BUSY;
    }
    return rc;
}

static void fill_op(const void *vp)
{
    fill_arg_t *a = (fill_arg_t *)vp;
    a->rc = submit_cpu(&a->cmd);
}

static int fill_verify(const void *vp, uint32_t *sum)
{
    const fill_arg_t *a = (const fill_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    if (a->rc || g_ctx.stats.completed_commands != 1U)
        return 0;
    for (unsigned y = 0; y < a->sh; ++y) {
        for (unsigned x = 0; x < a->pitch; ++x) {
            const int inside = x >= a->x && x - a->x < a->rw &&
                               y >= a->y && y - a->y < a->rh;
            const uint16_t want = inside ? a->color : SENTINEL;
            const uint16_t got = g_a[(size_t)y * a->pitch + x];
            if (got != want)
                return 0;
        }
    }
    const unsigned used = a->pitch * a->sh;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_a[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i)
        h = hash16(h, g_a[i]);
    *sum = h;
    return 1;
}

static const void *fill_align(const void *vp)
{
    return ((const fill_arg_t *)vp)->dst.pixels;
}

/* ---------------------------------------------------------------- copy */
typedef struct {
    unsigned sw, sh, pitch, src_w, src_h, src_pitch, src_x, src_y;
    unsigned x, y, rw, rh;
    int rc;
    graphics565_surface_t dst, src;
    graphics565_command_t cmd;
} copy_arg_t;

static void copy_setup(const void *vp)
{
    const copy_arg_t *a = (const copy_arg_t *)vp;
    fill_source(g_b, a->src_pitch, a->src_h);
}

static void copy_prepare(const void *vp)
{
    copy_arg_t *a = (copy_arg_t *)vp;
    reset_pixels(g_a, a->pitch, a->sh);
    a->dst = (graphics565_surface_t){g_a, (size_t)a->pitch * a->sh, a->sw, a->sh, a->pitch};
    a->src = (graphics565_surface_t){g_b, (size_t)a->src_pitch * a->src_h, a->src_w,
                                     a->src_h, a->src_pitch};
    a->cmd = (graphics565_command_t){.op = GRAPHICS565_BLIT, .dst = &a->dst,
                                     .rect = {a->x, a->y, a->rw, a->rh}, .src = &a->src,
                                     .src_x = a->src_x, .src_y = a->src_y};
}

static void copy_op(const void *vp)
{
    copy_arg_t *a = (copy_arg_t *)vp;
    a->rc = submit_cpu(&a->cmd);
}

static int copy_verify(const void *vp, uint32_t *sum)
{
    const copy_arg_t *a = (const copy_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    if (a->rc || g_ctx.stats.completed_commands != 1U)
        return 0;
    for (unsigned y = 0; y < a->sh; ++y) {
        for (unsigned x = 0; x < a->pitch; ++x) {
            uint16_t want = SENTINEL;
            if (x >= a->x && x - a->x < a->rw && y >= a->y && y - a->y < a->rh) {
                const unsigned sx = a->src_x + (x - a->x);
                const unsigned sy = a->src_y + (y - a->y);
                want = pattern565(sx, sy);
            }
            if (g_a[(size_t)y * a->pitch + x] != want)
                return 0;
        }
    }
    const unsigned used = a->pitch * a->sh;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_a[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i)
        h = hash16(h, g_a[i]);
    *sum = h;
    return 1;
}

static const void *copy_align(const void *vp)
{
    return ((const copy_arg_t *)vp)->dst.pixels;
}

/* --------------------------------------------------------------- blend */
typedef struct {
    unsigned sw, sh, pitch, src_w, src_h, src_pitch, src_x, src_y;
    unsigned x, y, rw, rh, mask_x, mask_y, use_mask;
    uint8_t opacity;
    int rc;
    graphics565_surface_t dst, src;
    graphics565_alpha_t mask;
    graphics565_command_t cmd;
} blend_arg_t;

static void blend_setup(const void *vp)
{
    const blend_arg_t *a = (const blend_arg_t *)vp;
    fill_source(g_b, a->src_pitch, a->src_h);
    if (a->use_mask) {
        for (unsigned y = 0; y < a->sh; ++y)
            for (unsigned x = 0; x < a->sw; ++x)
                g_mask[(size_t)y * a->sw + x] = pattern_alpha(x, y);
    }
}

static void blend_prepare(const void *vp)
{
    blend_arg_t *a = (blend_arg_t *)vp;
    reset_pixels(g_a, a->pitch, a->sh);
    a->dst = (graphics565_surface_t){g_a, (size_t)a->pitch * a->sh, a->sw, a->sh, a->pitch};
    a->src = (graphics565_surface_t){g_b, (size_t)a->src_pitch * a->src_h, a->src_w,
                                     a->src_h, a->src_pitch};
    a->mask = (graphics565_alpha_t){g_mask, (size_t)a->sw * a->sh, a->sw, a->sh, a->sw};
    a->cmd = (graphics565_command_t){
        .op = GRAPHICS565_BLEND, .dst = &a->dst, .rect = {a->x, a->y, a->rw, a->rh},
        .src = &a->src, .src_x = a->src_x, .src_y = a->src_y, .opacity = a->opacity,
        .mask = a->use_mask ? &a->mask : NULL, .mask_x = a->mask_x, .mask_y = a->mask_y};
}

static void blend_op(const void *vp)
{
    blend_arg_t *a = (blend_arg_t *)vp;
    a->rc = submit_cpu(&a->cmd);
}

static int blend_verify(const void *vp, uint32_t *sum)
{
    const blend_arg_t *a = (const blend_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    if (a->rc || g_ctx.stats.completed_commands != 1U)
        return 0;
    for (unsigned y = 0; y < a->sh; ++y) {
        for (unsigned x = 0; x < a->pitch; ++x) {
            uint16_t want = SENTINEL;
            if (x >= a->x && x - a->x < a->rw && y >= a->y && y - a->y < a->rh) {
                const unsigned dx = x - a->x, dy = y - a->y;
                const uint16_t src = pattern565(a->src_x + dx, a->src_y + dy);
                if (!a->use_mask) {
                    if (a->opacity == 0U)
                        want = SENTINEL;
                    else if (a->opacity == 32U)
                        want = src;
                    else
                        want = mix565(SENTINEL, src, a->opacity);
                } else {
                    const unsigned alpha = pattern_alpha(a->mask_x + dx, a->mask_y + dy);
                    if (alpha == 0U) {
                        want = SENTINEL;
                    } else {
                        const unsigned v = ((unsigned)a->opacity * alpha + 127U) / 255U;
                        if (v == 32U)
                            want = src;
                        else if (v > 0U)
                            want = mix565(SENTINEL, src, v);
                    }
                }
            }
            if (g_a[(size_t)y * a->pitch + x] != want)
                return 0;
        }
    }
    const unsigned used = a->pitch * a->sh;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_a[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i)
        h = hash16(h, g_a[i]);
    *sum = h;
    return 1;
}

static const void *blend_align(const void *vp)
{
    return ((const blend_arg_t *)vp)->dst.pixels;
}

/* ------------------------------------------------------------- restore */
typedef struct {
    unsigned w, h, dst_pitch, bg_pitch, use_damage;
    size_t expected_restored;
    int rc;
    size_t restored;
    graphics565_surface_t dst, bg;
    graphics565_damage_t damage;
} restore_arg_t;

static void restore_setup(const void *vp)
{
    const restore_arg_t *a = (const restore_arg_t *)vp;
    fill_source(g_b, a->bg_pitch, a->h);
}

static void restore_prepare(const void *vp)
{
    restore_arg_t *a = (restore_arg_t *)vp;
    reset_pixels(g_a, a->dst_pitch, a->h);
    a->dst = (graphics565_surface_t){g_a, (size_t)a->dst_pitch * a->h, a->w, a->h, a->dst_pitch};
    a->bg = (graphics565_surface_t){g_b, (size_t)a->bg_pitch * a->h, a->w, a->h, a->bg_pitch};
    a->restored = 0;
    a->rc = 0;
}

static void restore_op(const void *vp)
{
    restore_arg_t *a = (restore_arg_t *)vp;
    a->restored = 0;
    a->rc = graphics565_damage_copy(&a->dst, &a->bg, a->use_damage ? &a->damage : NULL,
                                    &a->restored);
}

static int damage_contains(const graphics565_damage_t *d, unsigned x, unsigned y)
{
    for (size_t i = 0; i < d->count; ++i) {
        const graphics565_rect_t r = d->rects[i];
        if (x >= r.x && x - r.x < r.width && y >= r.y && y - r.y < r.height)
            return 1;
    }
    return 0;
}

static int restore_verify(const void *vp, uint32_t *sum)
{
    const restore_arg_t *a = (const restore_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    size_t copied_count = 0;
    if (a->rc || a->restored != a->expected_restored)
        return 0;
    for (unsigned y = 0; y < a->h; ++y) {
        for (unsigned x = 0; x < a->dst_pitch; ++x) {
            int copied = 0;
            if (x < a->w) {
                copied = !a->use_damage || damage_contains(&a->damage, x, y);
            }
            const uint16_t want = copied ? pattern565(x, y) : SENTINEL;
            if (g_a[(size_t)y * a->dst_pitch + x] != want)
                return 0;
            if (copied)
                ++copied_count;
        }
    }
    if (copied_count != a->expected_restored)
        return 0;
    const unsigned used = a->dst_pitch * a->h;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_a[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i)
        h = hash16(h, g_a[i]);
    *sum = h;
    return 1;
}

static const void *restore_align(const void *vp)
{
    return ((const restore_arg_t *)vp)->dst.pixels;
}

/* -------------------------------------------------- 3D depth clear */
typedef struct {
    unsigned sw, sh, pitch, use_scissor;
    uint16_t value;
    int rc;
    graphics3d_target_t target;
    graphics3d_rect_t scissor;
} depth_arg_t;

static void depth_prepare(const void *vp)
{
    depth_arg_t *a = (depth_arg_t *)vp;
    reset_pixels(g_a, a->pitch, a->sh);
    reset_pixels(g_b, a->pitch, a->sh);
    a->target = (graphics3d_target_t){g_a, g_b, (size_t)a->pitch * a->sh,
                                      (size_t)a->pitch * a->sh, a->sw, a->sh, a->pitch,
                                      a->pitch};
    if (a->use_scissor)
        a->scissor = (graphics3d_rect_t){a->scissor.x, a->scissor.y, a->scissor.width,
                                         a->scissor.height};
    a->rc = 0;
}

static void depth_op(const void *vp)
{
    depth_arg_t *a = (depth_arg_t *)vp;
    a->rc = graphics3d_clear_depth(&a->target, a->use_scissor ? &a->scissor : NULL, a->value);
}

static int depth_verify(const void *vp, uint32_t *sum)
{
    const depth_arg_t *a = (const depth_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    if (a->rc)
        return 0;
    for (unsigned y = 0; y < a->sh; ++y) {
        for (unsigned x = 0; x < a->pitch; ++x) {
            int inside = x < a->sw;
            if (inside && a->use_scissor) {
                inside = x >= a->scissor.x && x - a->scissor.x < a->scissor.width &&
                         y >= a->scissor.y && y - a->scissor.y < a->scissor.height;
            }
            const uint16_t want = inside ? a->value : SENTINEL;
            if (g_b[(size_t)y * a->pitch + x] != want)
                return 0;
            if (g_a[(size_t)y * a->pitch + x] != SENTINEL)
                return 0;
        }
    }
    const unsigned used = a->pitch * a->sh;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_b[used + i] != SENTINEL || g_a[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i) {
        h = hash16(h, g_a[i]);
        h = hash16(h, g_b[i]);
    }
    *sum = h;
    return 1;
}

static const void *depth_align(const void *vp)
{
    return ((const depth_arg_t *)vp)->target.depth;
}

/* ------------------------------------------- 3D solid golden scenes */
typedef struct {
    unsigned sw, sh, pitch;
    const graphics3d_triangle_t *tris;
    size_t count;
    graphics3d_mode_t mode;
    int rc;
    graphics3d_target_t target;
    graphics3d_rect_t scissor;
    graphics3d_stats_t stats;
} solid_arg_t;

static void solid_prepare(const void *vp)
{
    solid_arg_t *a = (solid_arg_t *)vp;
    reset_pixels(g_a, a->pitch, a->sh);
    reset_pixels(g_b, a->pitch, a->sh);
    for (unsigned y = 0; y < a->sh; ++y)
        for (unsigned x = 0; x < a->sw; ++x)
            g_b[(size_t)y * a->pitch + x] = GRAPHICS3D_DEPTH_FAR;
    a->target = (graphics3d_target_t){g_a, g_b, (size_t)a->pitch * a->sh,
                                      (size_t)a->pitch * a->sh, a->sw, a->sh, a->pitch,
                                      a->pitch};
    a->rc = 0;
}

static void solid_op(const void *vp)
{
    solid_arg_t *a = (solid_arg_t *)vp;
    a->rc = graphics3d_draw(&a->target, &a->scissor, a->tris, a->count, a->mode, &a->stats);
}

static void build_gold(const graphics3d_triangle_t *tris, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        const graphics3d_vertex_t *a = &tris[i].v[0];
        const graphics3d_vertex_t *b = &tris[i].v[1];
        const graphics3d_vertex_t *c = &tris[i].v[2];
        int64_t area = ((int64_t)b->x - a->x) * ((int64_t)c->y - a->y) -
                       ((int64_t)b->y - a->y) * ((int64_t)c->x - a->x);
        gold_tri_t *g = &g_gold[i];
        if (area < 0) {
            const graphics3d_vertex_t *t = b;
            b = c;
            c = t;
            area = -area;
        }
        const graphics3d_vertex_t *p0[3] = {a, b, c};
        const graphics3d_vertex_t *p1[3] = {b, c, a};
        for (unsigned e = 0; e < 3U; ++e) {
            g->dx[e] = (int64_t)p1[e]->x - p0[e]->x;
            g->dy[e] = (int64_t)p1[e]->y - p0[e]->y;
            g->x0[e] = p0[e]->x;
            g->y0[e] = p0[e]->y;
            g->tl[e] = (uint8_t)(g->dy[e] < 0 || (g->dy[e] == 0 && g->dx[e] > 0));
        }
        g->z = tris[i].v[0].z;
        g->color = tris[i].color;
        if (area == 0) {
            g->color = SENTINEL;
            g->z = SENTINEL;
        }
    }
}

static int gold_inside(const gold_tri_t *g, int32_t sx, int32_t sy)
{
    for (unsigned e = 0; e < 3U; ++e) {
        const int64_t val = g->dx[e] * ((int64_t)sy - g->y0[e]) -
                            g->dy[e] * ((int64_t)sx - g->x0[e]);
        if (!(val > 0 || (val == 0 && g->tl[e] != 0U)))
            return 0;
    }
    return 1;
}

static int solid_verify(const void *vp, uint32_t *sum)
{
    const solid_arg_t *a = (const solid_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    uint32_t covered_total = 0, passed_total = 0, rasterized = 0;
    if (a->rc || a->count > 8U)
        return 0;
    build_gold(a->tris, a->count);
    for (size_t i = 0; i < a->count; ++i) {
        const graphics3d_triangle_t *t = &a->tris[i];
        const int64_t area = ((int64_t)t->v[1].x - t->v[0].x) * ((int64_t)t->v[2].y - t->v[0].y) -
                             ((int64_t)t->v[1].y - t->v[0].y) * ((int64_t)t->v[2].x - t->v[0].x);
        if (area != 0)
            ++rasterized;
    }
    for (unsigned y = 0; y < a->sh; ++y) {
        for (unsigned x = 0; x < a->pitch; ++x) {
            uint16_t gc = SENTINEL;
            uint16_t gd = x < a->sw ? GRAPHICS3D_DEPTH_FAR : SENTINEL;
            if (x < a->sw && x >= a->scissor.x &&
                x - a->scissor.x < a->scissor.width && y >= a->scissor.y &&
                y - a->scissor.y < a->scissor.height) {
                const int32_t sx = (int32_t)(x * 16U + 8U);
                const int32_t sy = (int32_t)(y * 16U + 8U);
                for (size_t i = 0; i < a->count; ++i) {
                    if (g_gold[i].color == SENTINEL)
                        continue;
                    if (!gold_inside(&g_gold[i], sx, sy))
                        continue;
                    ++covered_total;
                    if (g_gold[i].z < gd) {
                        gd = g_gold[i].z;
                        gc = g_gold[i].color;
                        ++passed_total;
                    }
                }
            }
            if (g_a[(size_t)y * a->pitch + x] != gc ||
                g_b[(size_t)y * a->pitch + x] != gd)
                return 0;
        }
    }
    const unsigned used = a->pitch * a->sh;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_a[used + i] != SENTINEL || g_b[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i) {
        h = hash16(h, g_a[i]);
        h = hash16(h, g_b[i]);
    }
    if (a->stats.submitted_triangles != (uint32_t)a->count ||
        a->stats.rasterized_triangles != rasterized ||
        a->stats.covered_pixels != covered_total ||
        a->stats.depth_passed_pixels != passed_total)
        return 0;
    *sum = h;
    return 1;
}

static const void *solid_align(const void *vp)
{
    return ((const solid_arg_t *)vp)->target.color;
}

/* ------------------------------------ 3D textured/perspective parity */
typedef struct {
    unsigned sw, sh, pitch, is_reference;
    int rc;
    graphics3d_target_t target;
    graphics3d_rect_t scissor;
    graphics3d_stats_t stats;
} parity_arg_t;

static void parity_setup(const void *vp)
{
    (void)vp;
    for (unsigned y = 0; y < TEX_H; ++y)
        for (unsigned x = 0; x < TEX_PITCH; ++x)
            g_tex[(size_t)y * TEX_PITCH + x] = pattern565(x + 1U, y + 1U);
}

static void parity_prepare(const void *vp)
{
    parity_arg_t *a = (parity_arg_t *)vp;
    reset_pixels(g_a, a->pitch, a->sh);
    reset_pixels(g_b, a->pitch, a->sh);
    a->target = (graphics3d_target_t){g_a, g_b, (size_t)a->pitch * a->sh,
                                      (size_t)a->pitch * a->sh, a->sw, a->sh, a->pitch,
                                      a->pitch};
    a->rc = 0;
}

static void parity_op(const void *vp)
{
    parity_arg_t *a = (parity_arg_t *)vp;
    const graphics3d_mode_t mode = a->is_reference ? GRAPHICS3D_REFERENCE : GRAPHICS3D_INCREMENTAL;
    a->rc = graphics3d_draw(&a->target, &a->scissor, g_scene_tris, 8U, mode, &a->stats);
}

static int parity_verify(const void *vp, uint32_t *sum)
{
    const parity_arg_t *a = (const parity_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    if (a->rc)
        return 0;
    for (unsigned y = 0; y < a->sh; ++y) {
        for (unsigned x = 0; x < a->pitch; ++x) {
            const int inside = x < a->sw && x >= a->scissor.x &&
                               x - a->scissor.x < a->scissor.width && y >= a->scissor.y &&
                               y - a->scissor.y < a->scissor.height;
            if (!inside && (g_a[(size_t)y * a->pitch + x] != SENTINEL ||
                            g_b[(size_t)y * a->pitch + x] != SENTINEL))
                return 0;
        }
    }
    const unsigned used = a->pitch * a->sh;
    const unsigned tail = tail_words(used);
    for (unsigned i = 0; i < tail; ++i)
        if (g_a[used + i] != SENTINEL || g_b[used + i] != SENTINEL)
            return 0;
    for (unsigned i = 0; i < used + tail; ++i) {
        h = hash16(h, g_a[i]);
        h = hash16(h, g_b[i]);
    }
    if (a->is_reference) {
        g_parity_hash = h;
        g_parity_stats = a->stats;
        g_parity_ready = 1;
    } else {
        if (!g_parity_ready || h != g_parity_hash)
            return 0;
        if (a->stats.submitted_triangles != g_parity_stats.submitted_triangles ||
            a->stats.rasterized_triangles != g_parity_stats.rasterized_triangles ||
            a->stats.covered_pixels != g_parity_stats.covered_pixels ||
            a->stats.depth_passed_pixels != g_parity_stats.depth_passed_pixels)
            return 0;
    }
    *sum = h;
    return 1;
}

static const void *parity_align(const void *vp)
{
    return ((const parity_arg_t *)vp)->target.color;
}

/* ------------------------------------------------------------- rotate */
typedef struct {
    unsigned sw, sh, src_pitch, dw, dh, dst_pitch, rot, src_off, dst_off;
} rotate_arg_t;

static void rotate_setup(const void *vp)
{
    const rotate_arg_t *a = (const rotate_arg_t *)vp;
    for (unsigned y = 0; y < a->sh; ++y)
        for (unsigned x = 0; x < a->src_pitch; ++x)
            g_a[a->src_off + (size_t)y * a->src_pitch + x] = pattern565(x, y);
}

static void rotate_prepare(const void *vp)
{
    const rotate_arg_t *a = (const rotate_arg_t *)vp;
    const unsigned used = a->dst_pitch * a->dh;
    const unsigned total = a->dst_off + used + tail_words(a->dst_off + used);
    for (unsigned i = 0; i < total; ++i)
        g_b[i] = SENTINEL;
}

static void rotate_op(const void *vp)
{
    const rotate_arg_t *a = (const rotate_arg_t *)vp;
    graphics_ops_rotate_rgb565_scalar(g_b + a->dst_off, a->dst_pitch, g_a + a->src_off,
                                      a->src_pitch, a->sw, a->sh, a->rot);
}

static int rotate_verify(const void *vp, uint32_t *sum)
{
    const rotate_arg_t *a = (const rotate_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    const unsigned used = a->dst_pitch * a->dh;
    const unsigned total = a->dst_off + used + tail_words(a->dst_off + used);
    for (unsigned i = 0; i < total; ++i) {
        uint16_t want = SENTINEL;
        if (i >= a->dst_off && i < a->dst_off + used) {
            const unsigned pos = i - a->dst_off;
            const unsigned dy = pos / a->dst_pitch;
            const unsigned dx = pos % a->dst_pitch;
            if (dx < a->dw) {
                unsigned sx, sy;
                if (a->rot == 0U) {
                    sx = dx;
                    sy = dy;
                } else if (a->rot == 90U) {
                    sx = dy;
                    sy = a->sh - 1U - dx;
                } else if (a->rot == 180U) {
                    sx = a->sw - 1U - dx;
                    sy = a->sh - 1U - dy;
                } else {
                    sx = a->sw - 1U - dy;
                    sy = dx;
                }
                want = pattern565(sx, sy);
            }
        }
        if (g_b[i] != want)
            return 0;
        h = hash16(h, g_b[i]);
    }
    *sum = h;
    return 1;
}

static const void *rotate_align(const void *vp)
{
    const rotate_arg_t *a = (const rotate_arg_t *)vp;
    return g_b + a->dst_off;
}

/* ---------------------------------------------------------- conversion */
typedef struct {
    unsigned w, h, src_pitch, rgb_pitch, src_off, dst_off;
} convert_arg_t;

static void convert_setup(const void *vp)
{
    const convert_arg_t *a = (const convert_arg_t *)vp;
    for (unsigned y = 0; y < a->h; ++y)
        for (unsigned x = 0; x < a->src_pitch; ++x)
            g_a[a->src_off + (size_t)y * a->src_pitch + x] = pattern565(x, y);
}

static void convert_prepare(const void *vp)
{
    const convert_arg_t *a = (const convert_arg_t *)vp;
    reset_rgb(g_rgb, a->rgb_pitch * a->h, a->dst_off);
}

static void convert_op(const void *vp)
{
    const convert_arg_t *a = (const convert_arg_t *)vp;
    graphics_ops_rgb565_to_rgb888_scalar(g_rgb + a->dst_off, a->rgb_pitch, g_a + a->src_off,
                                         a->src_pitch, a->w, a->h);
}

static int convert_verify(const void *vp, uint32_t *sum)
{
    const convert_arg_t *a = (const convert_arg_t *)vp;
    uint32_t h = UINT32_C(2166136261);
    const unsigned used = a->rgb_pitch * a->h;
    const unsigned total = a->dst_off + used + tail_bytes(a->dst_off + used);
    for (unsigned i = 0; i < total; ++i) {
        uint8_t want = RGB_SENTINEL;
        if (i >= a->dst_off && i < a->dst_off + used) {
            const unsigned pos = i - a->dst_off;
            const unsigned dy = pos / a->rgb_pitch;
            const unsigned bx = pos % a->rgb_pitch;
            if (bx < a->w * 3U) {
                const unsigned x = bx / 3U;
                const uint16_t v = pattern565(x, dy);
                const unsigned r = (v >> 11) & 31U;
                const unsigned g = (v >> 5) & 63U;
                const unsigned b = v & 31U;
                if (bx % 3U == 0U)
                    want = (uint8_t)((r << 3) | (r >> 2));
                else if (bx % 3U == 1U)
                    want = (uint8_t)((g << 2) | (g >> 4));
                else
                    want = (uint8_t)((b << 3) | (b >> 2));
            }
        }
        if (g_rgb[i] != want)
            return 0;
        h = hash8(h, g_rgb[i]);
    }
    *sum = h;
    return 1;
}

static const void *convert_align(const void *vp)
{
    const convert_arg_t *a = (const convert_arg_t *)vp;
    return g_rgb + a->dst_off;
}

/* ---------------------------------------------- reusable scalar kernels */
void graphics_ops_rotate_rgb565_scalar(uint16_t *dst, unsigned dst_pitch, const uint16_t *src,
                                       unsigned src_pitch, unsigned width, unsigned height,
                                       unsigned rotation_degrees)
{
    if (rotation_degrees == 0U) {
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
                dst[(size_t)y * dst_pitch + x] = src[(size_t)y * src_pitch + x];
    } else if (rotation_degrees == 90U) {
        for (unsigned y = 0; y < width; ++y)
            for (unsigned x = 0; x < height; ++x)
                dst[(size_t)y * dst_pitch + x] =
                    src[(size_t)(height - 1U - x) * src_pitch + y];
    } else if (rotation_degrees == 180U) {
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
                dst[(size_t)y * dst_pitch + x] =
                    src[(size_t)(height - 1U - y) * src_pitch + (width - 1U - x)];
    } else if (rotation_degrees == 270U) {
        for (unsigned y = 0; y < width; ++y)
            for (unsigned x = 0; x < height; ++x)
                dst[(size_t)y * dst_pitch + x] =
                    src[(size_t)x * src_pitch + (width - 1U - y)];
    }
}

void graphics_ops_rgb565_to_rgb888_scalar(uint8_t *dst, unsigned dst_pitch_bytes,
                                          const uint16_t *src, unsigned src_pitch,
                                          unsigned width, unsigned height)
{
    for (unsigned y = 0; y < height; ++y) {
        const uint16_t *s = src + (size_t)y * src_pitch;
        uint8_t *d = dst + (size_t)y * dst_pitch_bytes;
        for (unsigned x = 0; x < width; ++x) {
            const uint16_t v = s[x];
            const unsigned r = (v >> 11) & 31U;
            const unsigned g = (v >> 5) & 63U;
            const unsigned b = v & 31U;
            d[3U * x] = (uint8_t)((r << 3) | (r >> 2));
            d[3U * x + 1U] = (uint8_t)((g << 2) | (g >> 4));
            d[3U * x + 2U] = (uint8_t)((b << 3) | (b >> 2));
        }
    }
}

/* ------------------------------------------------------ static scenes */
static graphics3d_vertex_t make_vertex(int x_px, int y_px, uint16_t z, uint8_t light)
{
    graphics3d_vertex_t v = {0};
    v.x = x_px * 16;
    v.y = y_px * 16;
    v.z = z;
    v.light = light;
    return v;
}

static void init_cases(void)
{
    static const int small_xy[5][3][2] = {
        {{1, 1}, {20, 2}, {4, 19}}, {{8, 0}, {31, 6}, {12, 22}}, {{0, 20}, {30, 18}, {25, 23}},
        {{5, 5}, {25, 5}, {15, 20}}, {{10, 10}, {10, 20}, {20, 15}}};
    static const uint16_t small_z[5] = {200, 100, 300, 50000, 50};
    static const uint16_t small_color[5] = {0xf800, 0x07e0, 0x001f, 0xffff, 0xffe0};
    static const int full_xy[6][3][2] = {
        {{-20, 30}, {470, 10}, {80, 800}}, {{40, -30}, {450, 100}, {300, 840}},
        {{120, 60}, {470, 300}, {60, 700}}, {{20, 200}, {400, 150}, {250, 850}},
        {{60, 100}, {420, 500}, {150, 820}}, {{0, 700}, {479, 700}, {240, 820}}};
    static const uint16_t full_z[6] = {20000, 12000, 30000, 500, 40000, 3000};
    static const uint16_t full_color[6] = {0xf800, 0x07e0, 0x001f, 0xffe0, 0x8410, 0xf81f};

    g_ctx = (graphics565_context_t){0};
    g_parity_ready = 0;
    g_parity_hash = 0;
    g_parity_stats = (graphics3d_stats_t){0};
    for (unsigned i = 0; i < TEX_H; ++i)
        for (unsigned x = 0; x < TEX_PITCH; ++x)
            g_tex[(size_t)i * TEX_PITCH + x] = pattern565(x + 1U, i + 1U);
    g_tex_desc = (graphics3d_texture_t){g_tex, TEX_PITCH * TEX_H, TEX_W, TEX_H, TEX_PITCH};

    for (unsigned i = 0; i < 5U; ++i) {
        g_solid_small[i] = (graphics3d_triangle_t){
            .v = {make_vertex(small_xy[i][0][0], small_xy[i][0][1], small_z[i], 255),
                  make_vertex(small_xy[i][1][0], small_xy[i][1][1], small_z[i], 255),
                  make_vertex(small_xy[i][2][0], small_xy[i][2][1], small_z[i], 255)},
            .texture = NULL,
            .color = small_color[i]};
    }
    for (unsigned i = 0; i < 6U; ++i) {
        g_solid_full[i] = (graphics3d_triangle_t){
            .v = {make_vertex(full_xy[i][0][0], full_xy[i][0][1], full_z[i], 255),
                  make_vertex(full_xy[i][1][0], full_xy[i][1][1], full_z[i], 255),
                  make_vertex(full_xy[i][2][0], full_xy[i][2][1], full_z[i], 255)},
            .texture = NULL,
            .color = full_color[i]};
    }

    for (unsigned i = 0; i < 8U; ++i)
        g_scene_tris[i] = (graphics3d_triangle_t){.texture = NULL, .color = 0};
    g_scene_tris[0] = (graphics3d_triangle_t){
        .v = {make_vertex(20, 30, 10000, 200), make_vertex(450, 40, 10000, 200),
              make_vertex(60, 780, 10000, 200)},
        .texture = NULL, .color = 0xf800};
    g_scene_tris[1] = (graphics3d_triangle_t){
        .v = {make_vertex(30, 100, 20000, 255), make_vertex(430, 60, 20000, 255),
              make_vertex(220, 760, 20000, 255)},
        .texture = &g_tex_desc, .color = 0xffff};
    g_scene_tris[1].v[0].u = 0; g_scene_tris[1].v[0].v = 0;
    g_scene_tris[1].v[1].u = (int32_t)TEX_W << 16; g_scene_tris[1].v[1].v = 0;
    g_scene_tris[1].v[2].u = 0; g_scene_tris[1].v[2].v = (int32_t)TEX_H << 16;
    g_scene_tris[2] = (graphics3d_triangle_t){
        .v = {make_vertex(50, 300, 15000, 180), make_vertex(400, 200, 15000, 180),
              make_vertex(300, 800, 15000, 180)},
        .texture = &g_tex_desc, .color = 0xefbf};
    g_scene_tris[2].v[0].u = 0; g_scene_tris[2].v[0].v = 0;
    g_scene_tris[2].v[1].u = (int32_t)TEX_W << 16; g_scene_tris[2].v[1].v = 0;
    g_scene_tris[2].v[2].u = (int32_t)TEX_W << 16; g_scene_tris[2].v[2].v = (int32_t)TEX_H << 16;
    g_scene_tris[3] = (graphics3d_triangle_t){
        .v = {make_vertex(60, 50, 25000, 64), make_vertex(440, 250, 25000, 190),
              make_vertex(100, 700, 25000, 255)},
        .texture = &g_tex_desc, .color = 0xf7de};
    g_scene_tris[3].v[0].u = 0; g_scene_tris[3].v[0].v = 0;
    g_scene_tris[3].v[1].u = (int32_t)TEX_W << 16; g_scene_tris[3].v[1].v = 0;
    g_scene_tris[3].v[2].u = 0; g_scene_tris[3].v[2].v = (int32_t)TEX_H << 16;
    g_scene_tris[3].v[0].inv_w = 20000; g_scene_tris[3].v[1].inv_w = 30000;
    g_scene_tris[3].v[2].inv_w = 16000;
    g_scene_tris[4] = (graphics3d_triangle_t){
        .v = {make_vertex(40, 400, 8000, 40), make_vertex(450, 500, 8000, 220),
              make_vertex(200, 830, 8000, 140)},
        .texture = &g_tex_desc, .color = 0xffff};
    g_scene_tris[4].v[0].u = 0; g_scene_tris[4].v[0].v = 0;
    g_scene_tris[4].v[1].u = (int32_t)TEX_W << 16; g_scene_tris[4].v[1].v = 0;
    g_scene_tris[4].v[2].u = 0; g_scene_tris[4].v[2].v = (int32_t)TEX_H << 16;
    g_scene_tris[4].v[0].inv_w = 12000; g_scene_tris[4].v[1].inv_w = 18000;
    g_scene_tris[4].v[2].inv_w = 9000;
    g_scene_tris[5] = (graphics3d_triangle_t){
        .v = {make_vertex(120, 120, 500, 255), make_vertex(380, 180, 500, 255),
              make_vertex(260, 500, 500, 255)},
        .texture = NULL, .color = 0x07e0};
    g_scene_tris[6] = (graphics3d_triangle_t){
        .v = {make_vertex(30, 600, 200, 40), make_vertex(430, 620, 200, 220),
              make_vertex(180, 820, 200, 140)},
        .texture = NULL, .color = 0x001f};
    g_scene_tris[7] = (graphics3d_triangle_t){
        .v = {make_vertex(80, 200, 300, 255), make_vertex(400, 200, 300, 255),
              make_vertex(240, 400, 300, 255)},
        .texture = NULL, .color = 0xffe0};
}

/* ---------------------------------------------------------- case runs */
static int run_fill_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned sw, sh, pitch, x, y, rw, rh;
        uint16_t color;
    } cases[] = {
        {"fill_small_16x16_p16", 16, 16, 16, 5, 4, 7, 6, 0x1234},
        {"fill_odd_tail_17x5_p23", 17, 5, 23, 1, 1, 13, 3, 0xabcd},
        {"fill_strip_480x6_p496", 480, 6, 496, 2, 1, 470, 3, 0xf800},
        {"fill_full_480x854_p512", 480, 854, 512, 0, 0, 480, 854, 0x07e0},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        fill_arg_t arg = {0};
        arg.sw = cases[i].sw; arg.sh = cases[i].sh; arg.pitch = cases[i].pitch;
        arg.x = cases[i].x; arg.y = cases[i].y; arg.rw = cases[i].rw; arg.rh = cases[i].rh;
        arg.color = cases[i].color;
        const bench_case_t bc = {
            cases[i].id, "fill", "library_cpu", arg.sw, arg.sh, arg.pitch, 0U,
            arg.x, arg.y, arg.rw, arg.rh, (uint32_t)arg.rw * arg.rh * 2U, &arg,
            NULL, fill_prepare, fill_op, fill_verify, fill_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_copy_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned sw, sh, pitch, src_w, src_h, src_pitch, x, y, rw, rh, src_x, src_y;
    } cases[] = {
        {"copy_small_20x18_p24_src27x22_p31", 20, 18, 24, 27, 22, 31, 3, 2, 11, 9, 5, 4},
        {"copy_strip_480x6_p488_src512", 480, 6, 488, 480, 6, 512, 4, 1, 460, 4, 8, 0},
        {"copy_full_480x854_p480_src480", 480, 854, 480, 480, 854, 480, 0, 0, 480, 854, 0, 0},
        {"copy_full_480x854_p496_src512", 480, 854, 496, 480, 854, 512, 0, 0, 480, 854, 0, 0},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        copy_arg_t arg = {0};
        arg.sw = cases[i].sw; arg.sh = cases[i].sh; arg.pitch = cases[i].pitch;
        arg.src_w = cases[i].src_w; arg.src_h = cases[i].src_h; arg.src_pitch = cases[i].src_pitch;
        arg.x = cases[i].x; arg.y = cases[i].y; arg.rw = cases[i].rw; arg.rh = cases[i].rh;
        arg.src_x = cases[i].src_x; arg.src_y = cases[i].src_y;
        const bench_case_t bc = {
            cases[i].id, "copy", "library_cpu", arg.sw, arg.sh, arg.pitch, arg.src_pitch,
            arg.x, arg.y, arg.rw, arg.rh, (uint32_t)arg.rw * arg.rh * 2U, &arg,
            copy_setup, copy_prepare, copy_op, copy_verify, copy_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_blend_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned sw, sh, pitch, src_w, src_h, src_pitch, x, y, rw, rh, src_x, src_y;
        uint8_t opacity;
        unsigned use_mask, mask_x, mask_y;
    } cases[] = {
        {"blend_small_37x20_p43_src41_op19", 37, 20, 43, 34, 20, 41, 5, 3, 29, 15, 2, 1, 19, 0, 0, 0},
        {"blend_mask_strip_256x8_p264_op23", 256, 8, 264, 256, 8, 272, 3, 2, 250, 5, 0, 0, 23, 1, 2, 1},
        {"blend_full_480x854_p488_op17", 480, 854, 488, 480, 854, 512, 0, 0, 480, 854, 0, 0, 17, 0, 0, 0},
        {"blend_mask_full_480x854_p480_op23", 480, 854, 480, 480, 854, 480, 0, 0, 480, 854, 0, 0, 23, 1, 0, 0},
        {"blend_small_zero_37x20_p43", 37, 20, 43, 34, 20, 41, 5, 3, 29, 15, 2, 1, 0, 0, 0, 0},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        blend_arg_t arg = {0};
        arg.sw = cases[i].sw; arg.sh = cases[i].sh; arg.pitch = cases[i].pitch;
        arg.src_w = cases[i].src_w; arg.src_h = cases[i].src_h; arg.src_pitch = cases[i].src_pitch;
        arg.x = cases[i].x; arg.y = cases[i].y; arg.rw = cases[i].rw; arg.rh = cases[i].rh;
        arg.src_x = cases[i].src_x; arg.src_y = cases[i].src_y;
        arg.opacity = cases[i].opacity; arg.use_mask = cases[i].use_mask;
        arg.mask_x = cases[i].mask_x; arg.mask_y = cases[i].mask_y;
        const bench_case_t bc = {
            cases[i].id, "blend", "library_cpu", arg.sw, arg.sh, arg.pitch, arg.src_pitch,
            arg.x, arg.y, arg.rw, arg.rh, (uint32_t)arg.rw * arg.rh * 2U, &arg,
            blend_setup, blend_prepare, blend_op, blend_verify, blend_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_restore_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned w, h, dst_pitch, bg_pitch, mode;
        size_t expected;
    } cases[] = {
        {"restore_small_32x20_d36_bg40_two_rects", 32, 20, 36, 40, 1, 158},
        {"restore_empty_32x20_d36_bg40", 32, 20, 36, 40, 2, 0},
        {"restore_strip_480x4_d496_bg512_one_rect", 480, 4, 496, 512, 3, 1880},
        {"restore_full_480x854_d480_bg496", 480, 854, 480, 496, 0, (size_t)480 * 854},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        restore_arg_t arg = {0};
        arg.w = cases[i].w; arg.h = cases[i].h;
        arg.dst_pitch = cases[i].dst_pitch; arg.bg_pitch = cases[i].bg_pitch;
        arg.use_damage = cases[i].mode != 0U;
        arg.expected_restored = cases[i].expected;
        arg.damage.count = 0;
        if (cases[i].mode == 1U) {
            arg.damage.count = 2U;
            arg.damage.rects[0] = (graphics565_rect_t){1, 2, 10, 5};
            arg.damage.rects[1] = (graphics565_rect_t){15, 4, 12, 9};
        } else if (cases[i].mode == 3U) {
            arg.damage.count = 1U;
            arg.damage.rects[0] = (graphics565_rect_t){3, 0, 470, 4};
        }
        const bench_case_t bc = {
            cases[i].id, "restore", "library_cpu", arg.w, arg.h, arg.dst_pitch, arg.bg_pitch,
            0U, 0U, arg.w, arg.h, (uint32_t)cases[i].expected * 2U, &arg,
            restore_setup, restore_prepare, restore_op, restore_verify, restore_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_depth_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned sw, sh, pitch, use_scissor, sx, sy, scw, sch;
        uint16_t value;
    } cases[] = {
        {"depth_clear_small_24x16_p28", 24, 16, 28, 1, 2, 1, 20, 12, 0x1234},
        {"depth_clear_full_480x854_p488", 480, 854, 488, 1, 0, 0, 480, 854, 0xbeef},
        {"depth_clear_noscissor_32x24_p36", 32, 24, 36, 0, 0, 0, 32, 24, 0x7ace},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        depth_arg_t arg = {0};
        arg.sw = cases[i].sw; arg.sh = cases[i].sh; arg.pitch = cases[i].pitch;
        arg.use_scissor = cases[i].use_scissor; arg.value = cases[i].value;
        arg.scissor = (graphics3d_rect_t){cases[i].sx, cases[i].sy, cases[i].scw, cases[i].sch};
        const unsigned rw = cases[i].use_scissor ? cases[i].scw : cases[i].sw;
        const unsigned rh = cases[i].use_scissor ? cases[i].sch : cases[i].sh;
        const bench_case_t bc = {
            cases[i].id, "depth_clear", "library_cpu", arg.sw, arg.sh, arg.pitch, 0U,
            cases[i].sx, cases[i].sy, rw, rh, (uint32_t)rw * rh * 2U, &arg,
            NULL, depth_prepare, depth_op, depth_verify, depth_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_solid_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned sw, sh, pitch, sx, sy, sw_w, sw_h, small;
        graphics3d_mode_t mode;
        const char *backend;
    } cases[] = {
        {"3d_solid_small_ref", 32, 24, 36, 2, 1, 26, 21, 1, GRAPHICS3D_REFERENCE, "library_reference"},
        {"3d_solid_small_opt", 32, 24, 36, 2, 1, 26, 21, 1, GRAPHICS3D_INCREMENTAL, "library_incremental"},
        {"3d_solid_full_ref", 480, 854, 512, 10, 15, 450, 820, 0, GRAPHICS3D_REFERENCE, "library_reference"},
        {"3d_solid_full_opt", 480, 854, 512, 10, 15, 450, 820, 0, GRAPHICS3D_INCREMENTAL, "library_incremental"},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        solid_arg_t arg = {0};
        arg.sw = cases[i].sw; arg.sh = cases[i].sh; arg.pitch = cases[i].pitch;
        arg.tris = cases[i].small ? g_solid_small : g_solid_full;
        arg.count = cases[i].small ? 5U : 6U;
        arg.mode = cases[i].mode;
        arg.scissor = (graphics3d_rect_t){cases[i].sx, cases[i].sy, cases[i].sw_w, cases[i].sw_h};
        const bench_case_t bc = {
            cases[i].id, "raster3d", cases[i].backend, arg.sw, arg.sh, arg.pitch, 0U,
            cases[i].sx, cases[i].sy, cases[i].sw_w, cases[i].sw_h,
            (uint32_t)cases[i].sw_w * cases[i].sw_h * 4U, &arg,
            NULL, solid_prepare, solid_op, solid_verify, solid_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_parity_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned is_reference;
        const char *backend;
    } cases[] = {
        {"3d_scene_ref", 1, "library_reference"},
        {"3d_scene_opt", 0, "library_incremental"},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        parity_arg_t arg = {0};
        arg.sw = 480; arg.sh = 854; arg.pitch = 512;
        arg.is_reference = cases[i].is_reference;
        arg.scissor = (graphics3d_rect_t){7, 11, 460, 820};
        const bench_case_t bc = {
            cases[i].id, "raster3d_scene", cases[i].backend, arg.sw, arg.sh, arg.pitch, 0U,
            arg.scissor.x, arg.scissor.y, arg.scissor.width, arg.scissor.height,
            (uint32_t)arg.scissor.width * arg.scissor.height * 4U, &arg,
            parity_setup, parity_prepare, parity_op, parity_verify, parity_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_rotate_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned sw, sh, src_pitch, dw, dh, dst_pitch, rot, src_off, dst_off;
    } cases[] = {
        {"rotate_small_13x7_p19_r0", 13, 7, 19, 13, 7, 16, 0, 5, 3},
        {"rotate_small_13x7_p19_r90", 13, 7, 19, 7, 13, 16, 90, 5, 3},
        {"rotate_small_13x7_p19_r180", 13, 7, 19, 13, 7, 16, 180, 5, 3},
        {"rotate_small_13x7_p19_r270", 13, 7, 19, 7, 13, 16, 270, 5, 3},
        {"rotate_strip_256x4_p263_r90", 256, 4, 263, 4, 256, 12, 90, 0, 0},
        {"rotate_strip_256x4_p263_r270", 256, 4, 263, 4, 256, 12, 270, 0, 0},
        {"rotate_full_480x854_p480_r90", 480, 854, 480, 854, 480, 864, 90, 0, 0},
        {"rotate_full_480x854_p496_r180", 480, 854, 496, 480, 854, 512, 180, 0, 0},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        rotate_arg_t arg = {0};
        arg.sw = cases[i].sw; arg.sh = cases[i].sh; arg.src_pitch = cases[i].src_pitch;
        arg.dw = cases[i].dw; arg.dh = cases[i].dh; arg.dst_pitch = cases[i].dst_pitch;
        arg.rot = cases[i].rot; arg.src_off = cases[i].src_off; arg.dst_off = cases[i].dst_off;
        const bench_case_t bc = {
            cases[i].id, "rotate_rgb565", "scalar_baseline_no_hw", arg.dw, arg.dh,
            arg.dst_pitch, arg.src_pitch, 0U, 0U, arg.dw, arg.dh,
            (uint32_t)arg.dw * arg.dh * 2U, &arg,
            rotate_setup, rotate_prepare, rotate_op, rotate_verify, rotate_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

static int run_convert_cases(uint32_t samples, clock_fn_t clock_us, result_fn_t emit, void *user)
{
    static const struct {
        const char *id;
        unsigned w, h, src_pitch, rgb_pitch, src_off, dst_off;
    } cases[] = {
        {"convert_small_13x7_p16_rgb64", 13, 7, 16, 64, 3, 5},
        {"convert_strip_257x4_p263_rgb784", 257, 4, 263, 784, 2, 7},
        {"convert_full_480x854_p496_rgb1440", 480, 854, 496, 1440, 0, 0},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        convert_arg_t arg = {0};
        arg.w = cases[i].w; arg.h = cases[i].h; arg.src_pitch = cases[i].src_pitch;
        arg.rgb_pitch = cases[i].rgb_pitch; arg.src_off = cases[i].src_off;
        arg.dst_off = cases[i].dst_off;
        const bench_case_t bc = {
            cases[i].id, "rgb565_to_rgb888", "scalar_baseline_no_hw", arg.w, arg.h,
            arg.rgb_pitch, arg.src_pitch, 0U, 0U, arg.w, arg.h,
            (uint32_t)arg.w * arg.h * 3U, &arg,
            convert_setup, convert_prepare, convert_op, convert_verify, convert_align};
        ok &= bench_case(&bc, samples, clock_us, emit, user);
    }
    return ok;
}

int graphics_ops_run(uint32_t samples, graphics_ops_clock_us_fn clock_us,
                     graphics_ops_result_fn emit, void *user)
{
    int ok = 1;
    if (!emit || (samples && !clock_us))
        return -1;
    init_cases();
    ok &= run_fill_cases(samples, clock_us, emit, user);
    ok &= run_copy_cases(samples, clock_us, emit, user);
    ok &= run_blend_cases(samples, clock_us, emit, user);
    ok &= run_restore_cases(samples, clock_us, emit, user);
    ok &= run_depth_cases(samples, clock_us, emit, user);
    ok &= run_solid_cases(samples, clock_us, emit, user);
    ok &= run_parity_cases(samples, clock_us, emit, user);
    ok &= run_rotate_cases(samples, clock_us, emit, user);
    ok &= run_convert_cases(samples, clock_us, emit, user);
    return ok ? 0 : 1;
}
