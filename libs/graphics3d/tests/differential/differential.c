/*
 * Deterministic host differential tests for libs/graphics3d.
 *
 * Compares the public optimized rasterizer paths (GRAPHICS3D_INCREMENTAL /
 * GRAPHICS3D_INCREMENTAL_CUTOUT) against the public reference paths
 * (GRAPHICS3D_REFERENCE / GRAPHICS3D_REFERENCE_CUTOUT) on generated legal
 * boundary inputs.  Every case uses fixed seeds, checks full-plane equality of
 * RGB565 color and uint16 depth, exact statistics, guard elements before and
 * after the planes, stride padding, non-tight target and texture strides,
 * scissor clipping, and leaves source textures untouched.
 *
 * Host-only; no hardware, no private SDK, no network.
 */
#include "graphics3d.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COLOR_GUARD 0xA5A5U
#define DEPTH_GUARD 0x5A5AU
#define TEX_GUARD 0xBEEFU

static unsigned g_failures;
static unsigned g_checks;
static unsigned g_cases;
static unsigned g_triangle_instances;
static unsigned long long g_compared_pixels;

static void fail_line(unsigned line, const char *fmt, ...)
{
    va_list ap;
    ++g_failures;
    if (g_failures <= 32U) {
        printf("FAIL line %u: ", line);
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
        printf("\n");
    }
}

#define CHECK(cond, ...)                     \
    do {                                     \
        ++g_checks;                          \
        if (!(cond)) {                       \
            fail_line(__LINE__, __VA_ARGS__); \
        }                                    \
    } while (0)

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */

static int32_t clamp_coord(int64_t v)
{
    if (v < -65536)
        return -65536;
    if (v > 65536)
        return 65536;
    return (int32_t)v;
}

static graphics3d_vertex_t mkvertex(int32_t x, int32_t y, uint16_t z, int32_t u, int32_t v,
                                    uint8_t light, uint16_t inv_w)
{
    graphics3d_vertex_t out;
    out.x = x;
    out.y = y;
    out.z = z;
    out.u = u;
    out.v = v;
    out.light = light;
    out.inv_w = inv_w;
    return out;
}

static graphics3d_triangle_t mktriangle(graphics3d_vertex_t a, graphics3d_vertex_t b,
                                        graphics3d_vertex_t c, uint16_t color,
                                        const graphics3d_texture_t *tex)
{
    graphics3d_triangle_t out;
    out.v[0] = a;
    out.v[1] = b;
    out.v[2] = c;
    out.texture = tex;
    out.color = color;
    return out;
}

/* ------------------------------------------------------------------------- */
/* Guarded target pair                                                       */

typedef struct {
    uint16_t *c_alloc[2], *d_alloc[2];
    uint16_t *c_init, *d_init;
    size_t c_len, d_len;
    uint32_t coff, doff;
    graphics3d_target_t t[2];
    uint32_t width, height, cstride, dstride;
} target_pair_t;

static void free_target_pair(target_pair_t *tp)
{
    for (unsigned i = 0; i < 2U; ++i) {
        free(tp->c_alloc[i]);
        free(tp->d_alloc[i]);
    }
    free(tp->c_init);
    free(tp->d_init);
    memset(tp, 0, sizeof(*tp));
}

static size_t plane_required(uint32_t width, uint32_t height, uint32_t stride)
{
    return (size_t)(height - 1U) * stride + width;
}

enum { PREFILL_FAR, PREFILL_RANDOM, PREFILL_SPARSE };

static int setup_target_pair(target_pair_t *tp, uint32_t width, uint32_t height, uint32_t cstride,
                             uint32_t dstride, uint32_t coff, uint32_t doff, uint32_t c_extra,
                             uint32_t d_extra, uint32_t prefill_kind, uint32_t seed)
{
    memset(tp, 0, sizeof(*tp));
    if (!width || !height || cstride < width || dstride < width ||
        prefill_kind > PREFILL_SPARSE)
        return 0;
    const size_t c_req = plane_required(width, height, cstride);
    const size_t d_req = plane_required(width, height, dstride);
    tp->c_len = (size_t)coff + c_req + c_extra;
    tp->d_len = (size_t)doff + d_req + d_extra;
    tp->coff = coff;
    tp->doff = doff;
    tp->width = width;
    tp->height = height;
    tp->cstride = cstride;
    tp->dstride = dstride;
    tp->c_init = (uint16_t *)malloc(tp->c_len * sizeof(uint16_t));
    tp->d_init = (uint16_t *)malloc(tp->d_len * sizeof(uint16_t));
    if (!tp->c_init || !tp->d_init) {
        free_target_pair(tp);
        return 0;
    }
    for (unsigned i = 0; i < 2U; ++i) {
        tp->c_alloc[i] = (uint16_t *)malloc(tp->c_len * sizeof(uint16_t));
        tp->d_alloc[i] = (uint16_t *)malloc(tp->d_len * sizeof(uint16_t));
        if (!tp->c_alloc[i] || !tp->d_alloc[i]) {
            free_target_pair(tp);
            return 0;
        }
    }
    for (size_t i = 0; i < tp->c_len; ++i)
        tp->c_init[i] = COLOR_GUARD;
    for (size_t i = 0; i < tp->d_len; ++i)
        tp->d_init[i] = DEPTH_GUARD;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t v = y * 131U + x * 17U + seed;
            uint16_t cv = 0x7befU, dv = GRAPHICS3D_DEPTH_FAR;
            if (prefill_kind == PREFILL_RANDOM) {
                cv = (uint16_t)((v * 2654435761U) >> 16);
                dv = (uint16_t)((v * 2246822519U) >> 16);
            } else if (prefill_kind == PREFILL_SPARSE) {
                cv = (uint16_t)(0xffffU - (x + y) % 3U);
                dv = (uint16_t)(50U + ((x * 13U + y * 29U) % 200U));
            }
            tp->c_init[(size_t)coff + (size_t)y * cstride + x] = cv;
            tp->d_init[(size_t)doff + (size_t)y * dstride + x] = dv;
        }
    }
    memcpy(tp->c_alloc[0], tp->c_init, tp->c_len * sizeof(uint16_t));
    memcpy(tp->c_alloc[1], tp->c_init, tp->c_len * sizeof(uint16_t));
    memcpy(tp->d_alloc[0], tp->d_init, tp->d_len * sizeof(uint16_t));
    memcpy(tp->d_alloc[1], tp->d_init, tp->d_len * sizeof(uint16_t));
    for (unsigned i = 0; i < 2U; ++i) {
        tp->t[i] = (graphics3d_target_t){
            .color = tp->c_alloc[i] + coff,
            .depth = tp->d_alloc[i] + doff,
            .color_count = c_req + c_extra,
            .depth_count = d_req + d_extra,
            .width = width,
            .height = height,
            .color_stride = cstride,
            .depth_stride = dstride,
        };
    }
    return 1;
}

static void restore_target_pair(target_pair_t *tp)
{
    memcpy(tp->c_alloc[0], tp->c_init, tp->c_len * sizeof(uint16_t));
    memcpy(tp->c_alloc[1], tp->c_init, tp->c_len * sizeof(uint16_t));
    memcpy(tp->d_alloc[0], tp->d_init, tp->d_len * sizeof(uint16_t));
    memcpy(tp->d_alloc[1], tp->d_init, tp->d_len * sizeof(uint16_t));
}

static bool owned_pixel(const target_pair_t *tp, size_t idx, uint32_t off, uint32_t stride,
                        uint32_t *x_out, uint32_t *y_out)
{
    if (idx < off)
        return false;
    const size_t rel = idx - off;
    const size_t y = rel / stride;
    const size_t x = rel % stride;
    if (y >= tp->height || x >= tp->width)
        return false;
    if (x_out)
        *x_out = (uint32_t)x;
    if (y_out)
        *y_out = (uint32_t)y;
    return true;
}

static bool inside_scissor(const graphics3d_rect_t *sc, uint32_t x, uint32_t y)
{
    if (!sc)
        return true;
    return x >= sc->x && x - sc->x < sc->width && y >= sc->y && y - sc->y < sc->height;
}

static int verify_planes(target_pair_t *tp, const graphics3d_stats_t *sref,
                         const graphics3d_stats_t *sinc, const graphics3d_rect_t *sc,
                         const char *tag, unsigned seed)
{
    ++g_cases;
    int ok = 1;
    if (memcmp(sref, sinc, sizeof(*sref)) != 0) {
        fail_line(__LINE__, "[%s seed=%u] stats differ ref=%u/%u/%u/%u inc=%u/%u/%u/%u", tag, seed,
                  sref->submitted_triangles, sref->rasterized_triangles, sref->covered_pixels,
                  sref->depth_passed_pixels, sinc->submitted_triangles, sinc->rasterized_triangles,
                  sinc->covered_pixels, sinc->depth_passed_pixels);
        ok = 0;
    }
    if (memcmp(tp->c_alloc[0], tp->c_alloc[1], tp->c_len * sizeof(uint16_t)) != 0) {
        for (size_t i = 0; i < tp->c_len; ++i) {
            if (tp->c_alloc[0][i] != tp->c_alloc[1][i]) {
                fail_line(__LINE__,
                          "[%s seed=%u] color mismatch c[%zu] ref=0x%04x inc=0x%04x init=0x%04x",
                          tag, seed, i, tp->c_alloc[0][i], tp->c_alloc[1][i], tp->c_init[i]);
                break;
            }
        }
        ok = 0;
    }
    if (memcmp(tp->d_alloc[0], tp->d_alloc[1], tp->d_len * sizeof(uint16_t)) != 0) {
        for (size_t i = 0; i < tp->d_len; ++i) {
            if (tp->d_alloc[0][i] != tp->d_alloc[1][i]) {
                fail_line(__LINE__,
                          "[%s seed=%u] depth mismatch d[%zu] ref=0x%04x inc=0x%04x init=0x%04x",
                          tag, seed, i, tp->d_alloc[0][i], tp->d_alloc[1][i], tp->d_init[i]);
                break;
            }
        }
        ok = 0;
    }
    for (size_t i = 0; i < tp->c_len; ++i) {
        uint32_t x, y;
        if (!owned_pixel(tp, i, tp->coff, tp->cstride, &x, &y)) {
            if (tp->c_alloc[0][i] != COLOR_GUARD || tp->c_alloc[1][i] != COLOR_GUARD) {
                fail_line(__LINE__, "[%s seed=%u] color guard corrupted c[%zu] ref=0x%04x inc=0x%04x",
                          tag, seed, i, tp->c_alloc[0][i], tp->c_alloc[1][i]);
                ok = 0;
                break;
            }
        } else if (!inside_scissor(sc, x, y)) {
            if (tp->c_alloc[0][i] != tp->c_init[i] || tp->c_alloc[1][i] != tp->c_init[i]) {
                fail_line(__LINE__,
                          "[%s seed=%u] color outside scissor at (%u,%u) ref=0x%04x inc=0x%04x init=0x%04x",
                          tag, seed, x, y, tp->c_alloc[0][i], tp->c_alloc[1][i], tp->c_init[i]);
                ok = 0;
                break;
            }
        }
    }
    for (size_t i = 0; i < tp->d_len; ++i) {
        uint32_t x, y;
        if (!owned_pixel(tp, i, tp->doff, tp->dstride, &x, &y)) {
            if (tp->d_alloc[0][i] != DEPTH_GUARD || tp->d_alloc[1][i] != DEPTH_GUARD) {
                fail_line(__LINE__, "[%s seed=%u] depth guard corrupted d[%zu] ref=0x%04x inc=0x%04x",
                          tag, seed, i, tp->d_alloc[0][i], tp->d_alloc[1][i]);
                ok = 0;
                break;
            }
        } else if (!inside_scissor(sc, x, y)) {
            if (tp->d_alloc[0][i] != tp->d_init[i] || tp->d_alloc[1][i] != tp->d_init[i]) {
                fail_line(__LINE__,
                          "[%s seed=%u] depth outside scissor at (%u,%u) ref=0x%04x inc=0x%04x init=0x%04x",
                          tag, seed, x, y, tp->d_alloc[0][i], tp->d_alloc[1][i], tp->d_init[i]);
                ok = 0;
                break;
            }
        }
    }
    g_compared_pixels += (unsigned long long)tp->width * tp->height;
    return ok;
}

static int run_draw_case(target_pair_t *tp, const graphics3d_rect_t *sc,
                         const graphics3d_triangle_t *tris, size_t count, bool cutout,
                         const char *tag, unsigned seed)
{
    graphics3d_stats_t sr, si;
    const graphics3d_mode_t mref = cutout ? GRAPHICS3D_REFERENCE_CUTOUT : GRAPHICS3D_REFERENCE;
    const graphics3d_mode_t minc = cutout ? GRAPHICS3D_INCREMENTAL_CUTOUT : GRAPHICS3D_INCREMENTAL;
    restore_target_pair(tp);
    const int r0 = graphics3d_draw(&tp->t[0], sc, tris, count, mref, &sr);
    const int r1 = graphics3d_draw(&tp->t[1], sc, tris, count, minc, &si);
    ++g_checks;
    if (r0 != GRAPHICS3D_OK || r1 != GRAPHICS3D_OK) {
        fail_line(__LINE__, "[%s seed=%u] draw status ref=%d inc=%d", tag, seed, r0, r1);
        return 0;
    }
    g_triangle_instances += (unsigned)count;
    return verify_planes(tp, &sr, &si, sc, tag, seed);
}

/* ------------------------------------------------------------------------- */
/* Guarded textures                                                          */

typedef struct {
    uint16_t *raw;
    size_t raw_len;
    graphics3d_texture_t desc;
    uint32_t hash_before;
} tex_t;

static uint32_t hash_words(const uint16_t *p, size_t n)
{
    uint32_t h = 2166136261U;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619U;
    }
    return h;
}

static int make_tex(tex_t *t, uint32_t w, uint32_t h, uint32_t stride, uint32_t offset,
                    uint32_t seed, int keyed)
{
    memset(t, 0, sizeof(*t));
    if (w == 0U || h == 0U || stride < w)
        return 0;
    const size_t len = (size_t)(h - 1U) * stride + w;
    const size_t total = (size_t)offset + len;
    uint16_t *raw = (uint16_t *)malloc(total * sizeof(uint16_t));
    if (!raw)
        return 0;
    for (size_t i = 0; i < total; ++i)
        raw[i] = TEX_GUARD;
    uint16_t *pixels = raw + offset;
    uint32_t s = seed * 2654435761U + 0x12345U;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            uint16_t value = (uint16_t)s;
            if (x == 0U && y == 0U && (seed & 1U))
                value = 0xffffU;
            if (keyed) {
                const uint32_t m = x + 2U * y + seed;
                if (m % 5U == 0U)
                    value = 0xf81fU;
                else if (m % 5U == 1U)
                    value = 0x07e0U;
            }
            pixels[(size_t)y * stride + x] = value;
        }
    }
    t->raw = raw;
    t->raw_len = total;
    t->desc = (graphics3d_texture_t){pixels, len, w, h, stride};
    t->hash_before = hash_words(raw, total);
    return 1;
}

static void free_tex(tex_t *t)
{
    free(t->raw);
    memset(t, 0, sizeof(*t));
}

static int tex_unchanged(const tex_t *t, const char *tag)
{
    const uint32_t h = hash_words(t->raw, t->raw_len);
    if (h != t->hash_before) {
        fail_line(__LINE__, "[%s] source texture mutated", tag);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Golden basics                                                             */

static int golden_basics(void)
{
    target_pair_t tp;
    int ok = 1;
    if (!setup_target_pair(&tp, 32, 24, 32, 32, 0, 0, 0, 0, PREFILL_FAR, 0x11U)) {
        fail_line(__LINE__, "alloc failed");
        return 0;
    }
    const graphics3d_vertex_t a = mkvertex(16, 16, 300, 0, 0, 255, 0);
    const graphics3d_vertex_t b = mkvertex(80, 16, 300, 0, 0, 255, 0);
    const graphics3d_vertex_t c = mkvertex(80, 80, 300, 0, 0, 255, 0);
    const graphics3d_vertex_t d = mkvertex(16, 80, 300, 0, 0, 255, 0);
    graphics3d_triangle_t tris[2] = {
        mktriangle(a, b, c, 0xf800, NULL),
        mktriangle(d, c, a, 0x07e0, NULL),
    };
    ok &= run_draw_case(&tp, NULL, tris, 2, false, "golden_quad", 1);
    for (uint32_t y = 0; y < 8U && ok; ++y) {
        for (uint32_t x = 0; x < 8U; ++x) {
            const bool inside = x >= 1U && x < 5U && y >= 1U && y < 5U;
            const size_t idx = tp.coff + (size_t)y * tp.cstride + x;
            const uint16_t expect = inside ? (x >= y ? 0xf800U : 0x07e0U) : 0x7befU;
            const uint16_t dexpect = inside ? 300U : GRAPHICS3D_DEPTH_FAR;
            if (tp.c_alloc[0][idx] != expect || tp.d_alloc[0][idx] != dexpect) {
                fail_line(__LINE__, "golden quad mismatch (%u,%u) c=0x%04x d=0x%04x", x, y,
                          tp.c_alloc[0][idx], tp.d_alloc[0][idx]);
                ok = 0;
                break;
            }
        }
    }
    CHECK(ok, "golden quad pixel or differential failure");

    const graphics3d_rect_t sc = {3, 1, 3, 2};
    restore_target_pair(&tp);
    graphics3d_stats_t s0, s1;
    int r0 = graphics3d_draw(&tp.t[0], &sc, tris, 2, GRAPHICS3D_REFERENCE, &s0);
    int r1 = graphics3d_draw(&tp.t[1], &sc, tris, 2, GRAPHICS3D_INCREMENTAL, &s1);
    CHECK(r0 == 0 && r1 == 0, "scissor draw status %d/%d", r0, r1);
    CHECK(s0.covered_pixels == 4U && s1.covered_pixels == 4U, "scissor coverage %u/%u",
          s0.covered_pixels, s1.covered_pixels);
    verify_planes(&tp, &s0, &s1, &sc, "golden_scissor", 2);
    CHECK(tp.c_alloc[0][tp.coff + 1U * tp.cstride + 2U] == 0x7befU, "scissor left bound changed");
    CHECK(tp.c_alloc[0][tp.coff + 1U * tp.cstride + 3U] == 0xf800U, "scissor inside wrong");

    graphics3d_triangle_t far_t = mktriangle(a, b, c, 0xffff, NULL);
    for (unsigned i = 0; i < 3U; ++i)
        far_t.v[i].z = 400;
    graphics3d_triangle_t near_t = mktriangle(a, b, c, 0x001f, NULL);
    for (unsigned i = 0; i < 3U; ++i)
        near_t.v[i].z = 20;
    restore_target_pair(&tp);
    r0 = graphics3d_draw(&tp.t[0], NULL, &far_t, 1, GRAPHICS3D_REFERENCE, &s0);
    r1 = graphics3d_draw(&tp.t[1], NULL, &far_t, 1, GRAPHICS3D_INCREMENTAL, &s1);
    CHECK(r0 == 0 && r1 == 0, "far draw status");
    verify_planes(&tp, &s0, &s1, NULL, "golden_far", 3);
    restore_target_pair(&tp);
    r0 = graphics3d_draw(&tp.t[0], NULL, &near_t, 1, GRAPHICS3D_REFERENCE, &s0);
    r1 = graphics3d_draw(&tp.t[1], NULL, &near_t, 1, GRAPHICS3D_INCREMENTAL, &s1);
    CHECK(r0 == 0 && r1 == 0, "near draw status");
    verify_planes(&tp, &s0, &s1, NULL, "golden_near", 4);
    CHECK(tp.c_alloc[0][tp.coff + 1U * tp.cstride + 3U] == 0x001fU, "near did not overwrite far");
    CHECK(tp.d_alloc[0][tp.doff + 1U * tp.dstride + 3U] == 20U, "near depth wrong");
    r0 = graphics3d_draw(&tp.t[0], NULL, &near_t, 1, GRAPHICS3D_REFERENCE, &s0);
    CHECK(r0 == 0 && s0.depth_passed_pixels == 0U, "equal depth passed=%u",
          s0.depth_passed_pixels);

    uint16_t texels[5] = {0x0000, 0xf800, 0x07e0, 0x001f, 0xdead};
    const graphics3d_texture_t tex = {texels, 5, 4, 1, 5};
    graphics3d_vertex_t ta = mkvertex(0, 0, 300, 0, 0, 255, 0);
    graphics3d_vertex_t tb = mkvertex(64, 0, 300, 4 << 16, 0, 255, 0);
    graphics3d_vertex_t tc = mkvertex(0, 64, 300, 0, 0, 255, 0);
    graphics3d_triangle_t tt = mktriangle(ta, tb, tc, 0xffff, &tex);
    ok = run_draw_case(&tp, NULL, &tt, 1, false, "golden_affine_tex", 5);
    CHECK(tp.c_alloc[0][tp.coff + 1U] == 0xf800U, "golden affine texel mismatch 0x%04x",
          tp.c_alloc[0][tp.coff + 1U]);
    graphics3d_vertex_t pa = mkvertex(0, 0, 300, 0, 0, 255, 16000);
    graphics3d_vertex_t pb = mkvertex(64, 0, 300, 4 << 16, 0, 255, 32000);
    graphics3d_vertex_t pc = mkvertex(0, 64, 300, 0, 0, 255, 16000);
    graphics3d_triangle_t pt = mktriangle(pa, pb, pc, 0xffff, &tex);
    ok = run_draw_case(&tp, NULL, &pt, 1, false, "golden_persp_tex", 6) && ok;
    CHECK(tp.c_alloc[0][tp.coff + 1U] == 0x07e0U, "golden perspective texel mismatch 0x%04x",
          tp.c_alloc[0][tp.coff + 1U]);

    uint16_t key_texel = 0xf81f;
    const graphics3d_texture_t keyed = {&key_texel, 1, 1, 1, 1};
    graphics3d_triangle_t kt = mktriangle(ta, tb, tc, 0xffff, &keyed);
    ok = run_draw_case(&tp, NULL, &kt, 1, true, "golden_cutout", 7) && ok;
    CHECK(tp.c_alloc[0][tp.coff + 1U] == 0x7befU &&
              tp.d_alloc[0][tp.doff + 1U] == GRAPHICS3D_DEPTH_FAR,
          "cutout changed color/depth");
    key_texel = 0x07e0;
    ok = run_draw_case(&tp, NULL, &kt, 1, true, "golden_cutout_opaque", 8) && ok;
    CHECK(tp.c_alloc[0][tp.coff + 1U] == 0x07e0U &&
              tp.d_alloc[0][tp.doff + 1U] == 300U, "opaque cutout wrong");

    free_target_pair(&tp);
    return ok;
}

/* ------------------------------------------------------------------------- */
/* Targeted thin / degenerate / clip / vertex-boundary sweep                 */

static void sweep_case(target_pair_t *tp, const graphics3d_rect_t *sc, const tex_t *tex,
                       graphics3d_vertex_t v0, graphics3d_vertex_t v1, graphics3d_vertex_t v2,
                       uint16_t color, uint8_t light_override, bool use_light, bool cutout,
                       bool flip, const char *tag, unsigned seed, unsigned *variants)
{
    if (use_light) {
        v0.light = light_override;
        v1.light = light_override;
        v2.light = light_override;
    }
    if (flip) {
        graphics3d_vertex_t tmp = v1;
        v1 = v2;
        v2 = tmp;
    }
    graphics3d_triangle_t tri = mktriangle(v0, v1, v2, color, tex ? &tex->desc : NULL);
    run_draw_case(tp, sc, &tri, 1, cutout, tag, seed);
    ++*variants;
}

static int add_targeted(target_pair_t *tp, const tex_t *tex, unsigned *variants)
{
    const int32_t W4 = (int32_t)tp->width * 16, H4 = (int32_t)tp->height * 16;
    const int32_t x_vals[] = {-(int32_t)(4096 * 16), -65536 + 1, -32768, -16, -8, -1, 0, 1,
                              7, 8, 9, 15, 16, 17, 64, 128, 136, W4 - 16, W4 - 8,
                              W4 - 1, W4, W4 + 1, 32767, 65520, 65535, 65536};
    const int32_t y_vals[] = {-(int32_t)(4096 * 16), -32768, -16, -8, -1, 0, 1, 7, 8, 9, 15, 16,
                              64, 127, 191, 192, 193, H4 - 16, H4 - 8, H4 - 1, H4, 32767, 65536};
    const graphics3d_rect_t scissors[] = {
        {0, 0, tp->width, tp->height},
        {1, 1, tp->width > 2 ? tp->width - 2 : 1U, tp->height > 2 ? tp->height - 2 : 1U},
        {0, 0, 1, 1},
        {tp->width - 1, tp->height - 1, 1, 1},
        {tp->width / 2, tp->height / 2, 1, 1},
        {0, 0, 0, tp->height},
        {0, 0, tp->width, 0},
        {3, 2, tp->width > 3 ? tp->width - 4 : 1U, tp->height > 3 ? tp->height - 3 : 1U},
    };
    const unsigned nsc = (unsigned)(sizeof(scissors) / sizeof(scissors[0]));
    const unsigned nx = (unsigned)(sizeof(x_vals) / sizeof(x_vals[0]));
    const unsigned ny = (unsigned)(sizeof(y_vals) / sizeof(y_vals[0]));
    const uint16_t colors[] = {0xffffU, 0xf800U, 0x07e0U, 0x001fU, 0x1234U, 0xffffU};
    const uint8_t lights[] = {255U, 0U, 1U, 127U, 128U, 254U};

    /* 1. Thin slivers: every y boundary with tiny vertical extents, both windings. */
    for (unsigned i = 0; i < ny; ++i) {
        for (unsigned flip = 0; flip < 2U; ++flip) {
            const int32_t y0 = y_vals[i];
            const int32_t x0 = x_vals[(i * 7U + flip) % nx];
            const int32_t dy = (int32_t)(1U + (i % 5U));
            const int32_t w = (int32_t)(3U + (i % 4U) * 16U);
            graphics3d_vertex_t v0 = mkvertex(clamp_coord(x0), clamp_coord(y0),
                                              (uint16_t)(100U + i * 97U), 0, 0,
                                              lights[i % 6U], 0);
            graphics3d_vertex_t v1 = mkvertex(clamp_coord((int64_t)x0 + (int64_t)w * 16),
                                              clamp_coord((int64_t)y0 + dy), (uint16_t)(400U + i),
                                              (i & 1U) ? 0 : (tex ? (int32_t)tex->desc.width * 65536 : 0),
                                              0, lights[(i + 1U) % 6U], 0);
            graphics3d_vertex_t v2 = mkvertex(clamp_coord((int64_t)x0 - (int64_t)w * 8),
                                              clamp_coord((int64_t)y0 + (int64_t)dy * 2),
                                              (uint16_t)(5000U + i), 0,
                                              (i & 1U) ? 0 : (tex ? (int32_t)tex->desc.height * 65536 : 0),
                                              lights[(i + 2U) % 6U], 0);
            sweep_case(tp, (i & 1U) ? &scissors[i % nsc] : NULL, (i % 3U) ? tex : NULL, v0, v1, v2,
                       colors[i % 6U], lights[(i + 3U) % 6U], (i % 4U) == 0U, false, flip != 0U,
                       "thin_sliver", 0x100U + i * 2U + flip, variants);
        }
    }

    /* 2. Long slivers spanning the viewport with narrow width and near-vertical slopes. */
    for (unsigned i = 0; i < 24U; ++i) {
        const int32_t x = x_vals[(i * 3U) % nx];
        const int32_t y0 = (i & 1U) ? -32768 : y_vals[(i * 5U) % ny];
        const int32_t y1 = (i & 1U) ? 65536 : y0 + (int32_t)(i * 19U) + 1;
        const int32_t slope = (int32_t)(i * 213U) - 2000;
        graphics3d_vertex_t v0 = mkvertex(clamp_coord(x), clamp_coord(y0),
                                          (uint16_t)(200U + i * 31U), 0, 0,
                                          lights[i % 6U], (i & 2U) ? 0 : (uint16_t)(100U + i * 7U));
        graphics3d_vertex_t v1 = mkvertex(clamp_coord((int64_t)x + slope), clamp_coord(y1),
                                          (uint16_t)(3000U + i * 311U), 0, 0,
                                          lights[(i + 1U) % 6U],
                                          (i & 2U) ? 0 : (uint16_t)(9000U + i * 13U));
        graphics3d_vertex_t v2 = mkvertex(clamp_coord((int64_t)x + slope + 1 + (int64_t)(i % 9U)),
                                          clamp_coord((int64_t)y1 - 1),
                                          (uint16_t)(60000U - i * 17U), 0, 0,
                                          lights[(i + 2U) % 6U],
                                          (i & 2U) ? 0 : (uint16_t)(500U + i * 11U));
        if (tex) {
            v0.u = -(int32_t)(i % 5U) * 65536; v0.v = (int32_t)(i % 3U) * 65536;
            v1.u = ((int32_t)tex->desc.width + (int32_t)i) * 65536;
            v1.v = -((int32_t)(i % 4U)) * 65536;
            v2.u = ((int32_t)(i % 7U) - 2) * 65536;
            v2.v = ((int32_t)tex->desc.height + 1) * 65536;
        }
        if (i % 6U == 5U) {
            v0.light = 77; v1.light = 77; v2.light = 77;
        }
        sweep_case(tp, (i % 3U) == 0U ? &scissors[(i / 3U) % nsc] : NULL, tex, v0, v1, v2,
                   colors[i % 6U], lights[i % 6U], false, (i % 7U) == 0U, (i & 1U) != 0U,
                   "long_sliver", 0x400U + i, variants);
    }

    /* 3. Degenerate cases: duplicate vertices, collinear, outside, all corners. */
    {
        const graphics3d_vertex_t p0 = mkvertex(32, 32, 100, 0, 0, 255, 0);
        const graphics3d_vertex_t p1 = mkvertex(96, 32, 100, 0, 0, 255, 0);
        const graphics3d_vertex_t p2 = mkvertex(64, 32, 100, 0, 0, 255, 0);
        const graphics3d_vertex_t q0 = mkvertex(160, 48, 50, 0, 0, 200, 0);
        const graphics3d_vertex_t q1 = mkvertex(160, 96, 50, 0, 0, 200, 0);
        const graphics3d_vertex_t q2 = mkvertex(160, 144, 50, 0, 0, 200, 0);
        const graphics3d_vertex_t r0 = mkvertex(65536, 65536, 10, 0, 0, 10, 0);
        const graphics3d_vertex_t r1 = mkvertex(65535, 65535, 10, 0, 0, 10, 0);
        const graphics3d_vertex_t r2 = mkvertex(65520, 65520, 10, 0, 0, 10, 0);
        graphics3d_triangle_t deg[8] = {
            mktriangle(p0, p0, p0, 0xff00U, NULL),
            mktriangle(p0, p0, p1, 0x00ffU, NULL),
            mktriangle(p0, p1, p1, 0x0ff0U, NULL),
            mktriangle(p0, p1, p2, 0xf00fU, NULL),
            mktriangle(q0, q1, q2, 0x0f0fU, NULL),
            mktriangle(r0, r1, r2, 0x1234U, NULL),
            mktriangle(mkvertex(-1000, -1000, 10, 0, 0, 128, 0),
                       mkvertex(-2000, -2000, 10, 0, 0, 128, 0),
                       mkvertex(-4000, -4000, 10, 0, 0, 128, 0), 0xabcdU, NULL),
            mktriangle(mkvertex(0, 0, 0, 0, 0, 0, 0), mkvertex(65536, 0, 0, 0, 0, 0, 0),
                       mkvertex(32768, 0, 0, 0, 0, 0, 0), 0x1111U, NULL),
        };
        if (tex) {
            for (unsigned k = 0; k < 3U; ++k) {
                deg[4].v[k].u = (int32_t)(k * 2U) * 65536;
                deg[4].v[k].v = (int32_t)(k * 1U) * 65536;
            }
            deg[4].texture = &tex->desc;
            deg[4].color = 0xffffU;
        }
        graphics3d_stats_t sr, si;
        restore_target_pair(tp);
        const int a = graphics3d_draw(&tp->t[0], NULL, deg, 8, GRAPHICS3D_REFERENCE, &sr);
        const int b = graphics3d_draw(&tp->t[1], NULL, deg, 8, GRAPHICS3D_INCREMENTAL, &si);
        CHECK(a == 0 && b == 0, "degenerate status %d/%d", a, b);
        if (a == 0 && b == 0) {
            g_triangle_instances += 8U;
            verify_planes(tp, &sr, &si, NULL, "degenerate", 0xdeadu);
            CHECK(sr.submitted_triangles == 8U, "degenerate submitted=%u",
                  sr.submitted_triangles);
        }
        *variants += 8U;
    }

    /* 4. All vertex coordinate boundary extremes as tiny triangles in each 8x8 corner. */
    {
        const graphics3d_rect_t tiny = {0, 0, 8, 8};
        const int32_t coords[] = {-65536, -65535, -32768, -1, 0, 1, 32767, 32768, 65535, 65536};
        for (unsigned i = 0; i < sizeof(coords) / sizeof(coords[0]); ++i) {
            for (unsigned j = 0; j < sizeof(coords) / sizeof(coords[0]); ++j) {
                if (((i * 5U + j * 3U) & 1U) != 0U)
                    continue;
                const int32_t x = coords[i], y = coords[j];
                graphics3d_vertex_t v0 = mkvertex(x, y, (uint16_t)(i * 1000U + j), 0, 0, 255, 0);
                graphics3d_vertex_t v1 = mkvertex(x > 0 ? x - 32 : x + 32, y, (uint16_t)(i * 77U + 1),
                                                  0, 0, 128, 0);
                graphics3d_vertex_t v2 = mkvertex(x, y > 0 ? y - 32 : y + 32, (uint16_t)(j * 99U + 7),
                                                  0, 0, 64, 0);
                sweep_case(tp, &tiny, NULL, v0, v1, v2, colors[(i + j) % 6U], 0, false, false,
                           (i ^ j) & 1U, "extreme_corner", 0x700U + i * 16U + j, variants);
            }
        }
    }

    /* 5. Target-sized and larger-than-target triangles through both raster paths. */
    {
        const graphics3d_rect_t clip = {2, 1, tp->width - 4, tp->height - 2};
        graphics3d_vertex_t ws[3] = {mkvertex(-16, -16, 100, 0, 0, 255, 0),
                                     mkvertex((int32_t)tp->width * 16 + 16, 0, 20000,
                                              tex ? (int32_t)tex->desc.width * 65536 : 0, 0,
                                              128, 0),
                                     mkvertex(0, (int32_t)tp->height * 16 + 16, 60000, 0,
                                              tex ? (int32_t)tex->desc.height * 65536 : 0, 0, 0)};
        sweep_case(tp, NULL, tex, ws[0], ws[1], ws[2], 0xffffU, 0, false, false, false,
                   "full_target", 0x800U, variants);
        sweep_case(tp, &clip, tex, ws[0], ws[1], ws[2], 0xf800U, 0, false, false, true,
                   "full_target_clip", 0x801U, variants);
        sweep_case(tp, &clip, NULL, ws[0], ws[1], ws[2], 0x07e0U, 200, true, false, false,
                   "full_target_solid_lit", 0x802U, variants);
        ws[0].z = 0; ws[1].z = 65535; ws[2].z = 32768;
        sweep_case(tp, NULL, tex, ws[0], ws[1], ws[2], 0x1234U, 0, false, true, true,
                   "full_target_cutout", 0x803U, variants);
        /* perspective full target */
        ws[0].inv_w = 1; ws[1].inv_w = 65535; ws[2].inv_w = 32767;
        ws[0].u = -1 * 65536; ws[0].v = -1 * 65536;
        ws[1].u = (int32_t)(tex ? tex->desc.width + 1U : 3U) * 65536;
        ws[1].v = 2 * 65536;
        ws[2].u = 1 * 65536;
        ws[2].v = (int32_t)(tex ? tex->desc.height + 1U : 3U) * 65536;
        sweep_case(tp, NULL, tex, ws[0], ws[1], ws[2], 0xffffU, 0, false, false, false,
                   "full_target_persp", 0x804U, variants);
        sweep_case(tp, &clip, tex, ws[0], ws[1], ws[2], 0xb6d5U, 0, false, true, true,
                   "full_target_persp_cutout", 0x805U, variants);
        /* non-narrow span > 32767 with tiny bbox portion */
        const graphics3d_vertex_t n0 = mkvertex(-65536, -65536, 300, 0, 0, 255, 0);
        const graphics3d_vertex_t n1 = mkvertex(65536, 65500, 400, 0, 0, 140, 0);
        const graphics3d_vertex_t n2 = mkvertex(65500, 65536, 500, 0, 0, 30, 0);
        sweep_case(tp, NULL, NULL, n0, n1, n2, 0x4444U, 0, false, false, false,
                   "non_narrow_far", 0x806U, variants);
        /* narrow span exactly <=32767 in both axes, >8x8 */
        const graphics3d_vertex_t m0 = mkvertex(-16000, -16000, 300, 0, 0, 255, 0);
        const graphics3d_vertex_t m1 = mkvertex(16000, 0, 400, 0, 0, 200, 0);
        const graphics3d_vertex_t m2 = mkvertex(0, 16000, 500, 0, 0, 100, 0);
        sweep_case(tp, NULL, NULL, m0, m1, m2, 0x8888U, 0, false, false, false,
                   "narrow_wide", 0x807U, variants);
        /* height > EDGE_ROWS = 192 to hit non-walk_edge path */
        target_pair_t tall;
        if (!setup_target_pair(&tall, 24, 205, 27, 25, 1, 2, 2, 3, PREFILL_FAR, 0x900U)) {
            fail_line(__LINE__, "tall target alloc failed");
            return 0;
        }
        {
            const graphics3d_rect_t tclip = {1, 1, 22, 203};
            const graphics3d_vertex_t t0 = mkvertex(-16, -16, 100, 0, 0, 255, 0);
            const graphics3d_vertex_t t1 = mkvertex(24 * 16 + 16, 0, 3000, 0, 0, 180, 0);
            const graphics3d_vertex_t t2 = mkvertex(0, 205 * 16 + 16, 50000, 0, 0, 60, 0);
            if (tex) {
                graphics3d_vertex_t q0 = t0, q1 = t1, q2 = t2;
                q0.u = 0; q0.v = 0;
                q1.u = (int32_t)tex->desc.width * 65536; q1.v = 0;
                q2.u = 0; q2.v = (int32_t)tex->desc.height * 65536;
                sweep_case(&tall, NULL, tex, q0, q1, q2, 0xffffU, 0, false, false, false,
                           "tall_textured", 0x901U, variants);
                q0.inv_w = 100; q1.inv_w = 4000; q2.inv_w = 200;
                sweep_case(&tall, &tclip, tex, q0, q1, q2, 0xa5a5U, 0, false, false, false,
                           "tall_textured_persp", 0x902U, variants);
            }
            sweep_case(&tall, &tclip, NULL, t0, t1, t2, 0x0f0fU, 0, false, false, true,
                       "tall_solid", 0x903U, variants);
            sweep_case(&tall, NULL, NULL, t0, t1, t2, 0xf0f0U, 0, false, false, false,
                       "tall_solid_unclipped", 0x904U, variants);
            free_target_pair(&tall);
        }
    }
    return 1;
}

static int small_fast_paths(void)
{
    target_pair_t tp;
    if (!setup_target_pair(&tp, 48, 40, 64, 48, 0, 0, 0, 0, PREFILL_FAR, 0x3300U)) {
        fail_line(__LINE__, "small fast path alloc failed");
        return 0;
    }
    tex_t tex;
    if (!make_tex(&tex, 8, 8, 8, 0, 0x51U, 0)) {
        fail_line(__LINE__, "small fast path texture alloc failed");
        free_target_pair(&tp);
        return 0;
    }
    const int32_t xs[] = {0, 16, 48, 64, 96, 128, 160, 192};
    const int32_t ys[] = {0, 16, 48, 64, 96, 128, 160};
    const uint8_t lights[] = {255U, 128U, 0U, 254U, 27U};
    unsigned seed = 0x3400U;
    for (unsigned i = 0; i < 8U; ++i) {
        for (unsigned j = 0; j < 7U; ++j) {
            for (unsigned p = 0; p < 4U; ++p) {
                const int32_t x = xs[i], y = ys[j];
                const bool interior = (p & 1U) != 0U;
                const int32_t u0 = interior ? 65536 : 0;
                const int32_t u1 = interior ? 6 * 65536 : (int32_t)8 * 65536;
                const int32_t tv2 = interior ? 6 * 65536 : (int32_t)8 * 65536;
                graphics3d_vertex_t v0 = mkvertex(x, y, (uint16_t)(100U + i * 13U + j),
                                                  u0, u0, lights[(i + j) % 5U], 0);
                graphics3d_vertex_t v1 = mkvertex(x + 64, y + 16,
                                                  (uint16_t)(200U + i * 17U + j),
                                                  u1, interior ? 65536 : 0,
                                                  lights[(i + j + 1U) % 5U], 0);
                graphics3d_vertex_t v2 = mkvertex(x + 16, y + 80,
                                                  (uint16_t)(300U + i * 19U + j),
                                                  65536, tv2,
                                                  lights[(i + j + 2U) % 5U], 0);
                if (p >= 2U) {
                    v0.inv_w = 1000; v1.inv_w = 4000; v2.inv_w = 2000;
                }
                if ((i + j) % 4U == 0U) {
                    v0.light = v1.light = v2.light = 255U;
                } else if ((i + j) % 4U == 1U) {
                    v0.light = v1.light = v2.light = 128U;
                }
                graphics3d_triangle_t tri = mktriangle(v0, v1, v2, 0xffffU, &tex.desc);
                const graphics3d_rect_t sc = {4, 3, 30, 24};
                const graphics3d_rect_t *scp = (i & 1U) ? &sc : NULL;
                run_draw_case(&tp, scp, &tri, 1, false, "small_fast", seed++);
            }
        }
    }
    CHECK(tex_unchanged(&tex, "small_fast_paths"), "texture mutated");
    free_tex(&tex);
    free_target_pair(&tp);
    return 1;
}

static int targeted_geometry(void)
{
    struct {
        uint32_t w, h, cs, ds, coff, doff, prefill;
    } configs[] = {
        {96, 64, 103, 97, 1, 2, PREFILL_FAR},
        {48, 40, 64, 48, 0, 0, PREFILL_RANDOM},
        {33, 17, 33, 33, 3, 1, PREFILL_SPARSE},
    };
    struct {
        uint32_t w, h, stride, offset;
        int keyed;
    } textures[] = {
        {5, 4, 7, 1, 0},    /* non-pow2 stride, odd offset guard */
        {8, 8, 8, 0, 0},    /* pow2 texture stride */
        {1, 32, 7, 1, 0},   /* 1-wide, non-tight stride */
        {32, 1, 40, 2, 0},  /* 1-tall, non-tight stride */
        {16, 16, 17, 0, 1}, /* keyed 0xf81f pattern */
    };
    for (unsigned c = 0; c < sizeof(configs) / sizeof(configs[0]); ++c) {
        target_pair_t tp;
        if (!setup_target_pair(&tp, configs[c].w, configs[c].h, configs[c].cs, configs[c].ds,
                               configs[c].coff, configs[c].doff, 3, 4, configs[c].prefill,
                               0x2000U + c)) {
            fail_line(__LINE__, "alloc failed config %u", c);
            return 0;
        }
        for (unsigned t = 0; t < sizeof(textures) / sizeof(textures[0]); ++t) {
            tex_t tex;
            if (!make_tex(&tex, textures[t].w, textures[t].h, textures[t].stride,
                          textures[t].offset, 0x31U + c, textures[t].keyed)) {
                fail_line(__LINE__, "texture alloc failed config %u tex %u", c, t);
                free_target_pair(&tp);
                return 0;
            }
            unsigned variants = 0;
            if (!add_targeted(&tp, &tex, &variants)) {
                free_tex(&tex);
                free_target_pair(&tp);
                return 0;
            }
            CHECK(variants > 0U, "no variants config %u tex %u", c, t);
            CHECK(tex_unchanged(&tex, "targeted_geometry"), "texture mutated");
            free_tex(&tex);
        }
        free_target_pair(&tp);
    }
    return g_failures == 0;
}

int main(void)
{
    printf("== graphics3d differential host test ==\n");
    golden_basics();
    small_fast_paths();
    targeted_geometry();
    printf("checked=%u cases=%u triangles=%u compared_pixels=%llu failures=%u\n", g_checks,
           g_cases, g_triangle_instances, g_compared_pixels, g_failures);
    if (g_failures) {
        printf("FAIL differential (%u failures)\n", g_failures);
        return 1;
    }
    printf("PASS differential\n");
    return 0;
}
