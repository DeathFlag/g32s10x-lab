#include "graphics3d.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum { W = 147, H = 83, STRIDE = 152, PIXELS = STRIDE * H };
static uint16_t pixels[2][PIXELS], depths[2][PIXELS];
static uint16_t tile[16 * 24];
static const graphics3d_texture_t texture = {tile, sizeof(tile) / sizeof(tile[0]), 19, 16, 24};

static graphics3d_target_t target(unsigned i)
{
    return (graphics3d_target_t){pixels[i], depths[i], PIXELS, PIXELS, W, H, STRIDE, STRIDE};
}

static graphics3d_vertex_t vertex(int32_t x, int32_t y, uint16_t z)
{
    return (graphics3d_vertex_t){.x = x * 16, .y = y * 16, .z = z, .light = 255};
}

static graphics3d_triangle_t triangle(graphics3d_vertex_t a, graphics3d_vertex_t b,
                                      graphics3d_vertex_t c, uint16_t color)
{
    return (graphics3d_triangle_t){.v = {a, b, c}, .color = color};
}

static void clear_targets(void)
{
    for (unsigned i = 0; i < 2; ++i) {
        for (unsigned k = 0; k < PIXELS; ++k) {
            pixels[i][k] = 0x7bef;
            depths[i][k] = 0xface;
        }
        graphics3d_target_t t = target(i);
        assert(graphics3d_clear_depth(&t, NULL, GRAPHICS3D_DEPTH_FAR) == GRAPHICS3D_OK);
    }
}

static void compare(const graphics3d_rect_t *scissor, const graphics3d_triangle_t *list,
                    size_t count, graphics3d_stats_t *result)
{
    graphics3d_stats_t stats[2];
    for (unsigned i = 0; i < 2; ++i) {
        graphics3d_target_t t = target(i);
        const graphics3d_mode_t mode = i ? GRAPHICS3D_INCREMENTAL : GRAPHICS3D_REFERENCE;
        assert(graphics3d_draw(&t, scissor, list, count, mode, &stats[i]) == GRAPHICS3D_OK);
    }
    assert(memcmp(&stats[0], &stats[1], sizeof(stats[0])) == 0);
    assert(memcmp(pixels[0], pixels[1], sizeof(pixels[0])) == 0);
    assert(memcmp(depths[0], depths[1], sizeof(depths[0])) == 0);
    for (unsigned y = 0; y < H; ++y) {
        for (unsigned x = W; x < STRIDE; ++x) {
            assert(pixels[0][y * STRIDE + x] == 0x7bef);
            assert(depths[0][y * STRIDE + x] == 0xface);
        }
    }
    if (result)
        *result = stats[0];
}

static void coverage_golden(void)
{
    const graphics3d_vertex_t a = vertex(1, 1, 300), b = vertex(5, 1, 300);
    const graphics3d_vertex_t c = vertex(5, 5, 300), d = vertex(1, 5, 300);
    const graphics3d_triangle_t quad[] = {triangle(a, b, c, 0xf800), triangle(d, c, a, 0x07e0)};
    graphics3d_stats_t stats;
    clear_targets();
    compare(NULL, quad, 2, &stats);
    assert(stats.submitted_triangles == 2 && stats.rasterized_triangles == 2);
    assert(stats.covered_pixels == 16 && stats.depth_passed_pixels == 16);
    for (unsigned y = 0; y < 7; ++y) {
        for (unsigned x = 0; x < 7; ++x) {
            const int filled = x >= 1 && x < 5 && y >= 1 && y < 5;
            assert(pixels[0][y * STRIDE + x] == (filled ? (x >= y ? 0xf800 : 0x07e0) : 0x7bef));
            assert(depths[0][y * STRIDE + x] == (filled ? 300 : GRAPHICS3D_DEPTH_FAR));
        }
    }

    const graphics3d_rect_t scissor = {3, 1, 3, 2};
    clear_targets();
    compare(&scissor, quad, 2, &stats);
    assert(stats.covered_pixels == 4);
    assert(pixels[0][STRIDE + 2] == 0x7bef && pixels[0][STRIDE + 3] == 0xf800);
    assert(pixels[0][3 * STRIDE + 3] == 0x7bef);

    graphics3d_triangle_t farther = quad[0], closer = quad[0];
    for (unsigned i = 0; i < 3; ++i) {
        farther.v[i].z = 400;
        closer.v[i].z = 20;
    }
    farther.color = 0xffff;
    closer.color = 0x001f;
    compare(NULL, &farther, 1, NULL);
    assert(pixels[0][STRIDE + 3] == 0xf800);
    compare(NULL, &closer, 1, NULL);
    assert(pixels[0][STRIDE + 3] == 0x001f && depths[0][STRIDE + 3] == 20);
    compare(NULL, &closer, 1, &stats);
    assert(stats.depth_passed_pixels == 0);
}

static void texture_golden(void)
{
    static const uint16_t texels[] = {0x0000, 0xf800, 0x07e0, 0x001f, 0xdead};
    const graphics3d_texture_t tex = {texels, 5, 4, 1, 5};
    graphics3d_triangle_t tri = triangle(vertex(0, 0, 300), vertex(4, 0, 300), vertex(0, 4, 300), 0xffff);
    tri.texture = &tex;
    tri.v[1].u = 4 << 16;
    clear_targets();
    compare(NULL, &tri, 1, NULL);
    assert(pixels[0][1] == 0xf800); /* At x=1.5, affine samples texel 1. */
    for (unsigned i = 0; i < 3; ++i)
        tri.v[i].inv_w = (i == 1) ? 32000 : 16000;
    clear_targets();
    compare(NULL, &tri, 1, NULL);
    assert(pixels[0][1] == 0x07e0); /* (1.5 * 2) / (1 + 1.5 / 4) samples texel 2. */
    tri.color = 0x001f;
    clear_targets();
    compare(NULL, &tri, 1, NULL);
    assert(pixels[0][1] == 0x0000); /* Green texture multiplied by blue tint. */
    tri.texture = NULL;
    tri.color = 0xffff;
    for (unsigned i = 0; i < 3; ++i)
        tri.v[i].light = 128;
    clear_targets();
    compare(NULL, &tri, 1, NULL);
    assert(pixels[0][1] == 0x8410);
}

static uint32_t rng = 0xc8214b21U;

static uint32_t next(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static void stress(void)
{
    for (unsigned i = 0; i < sizeof(tile) / sizeof(tile[0]); ++i)
        tile[i] = (uint16_t)next();
    for (unsigned frame = 0; frame < 72; ++frame) {
        graphics3d_triangle_t list[12];
        for (unsigned i = 0; i < 12; ++i) {
            graphics3d_triangle_t *t = &list[i];
            t->texture = (i % 4 == 0) ? NULL : &texture;
            t->color = (i % 2 == 0) ? 0xffff : (uint16_t)next();
            for (unsigned k = 0; k < 3; ++k) {
                graphics3d_vertex_t *v = &t->v[k];
                const int32_t range = frame % 6 == 0 ? 131073 : 2700;
                v->x = (int32_t)(next() % (uint32_t)range) - range / 2 + (range == 2700 ? W * 8 : 0);
                v->y = (int32_t)(next() % (uint32_t)range) - range / 2 + (range == 2700 ? H * 8 : 0);
                v->z = (uint16_t)next();
                v->light = (uint8_t)next();
                v->u = ((int32_t)(next() % 48U) - 7) * 65536;
                v->v = ((int32_t)(next() % 40U) - 9) * 65536;
                v->inv_w = (i % 3 == 0) ? 0 : (uint16_t)(1U + next() % 65535U);
            }
        }
        const graphics3d_rect_t scissor = {frame % 10U, frame % 12U, W - 11, H - 13};
        clear_targets();
        compare((frame % 3) ? &scissor : NULL, list, 12, NULL);
        for (unsigned i = 0; i < 12; ++i) {
            list[i].color = UINT16_MAX;
            for (unsigned k = 0; k < 3; ++k)
                list[i].v[k].light = UINT8_MAX;
        }
        clear_targets();
        compare((frame % 3) ? &scissor : NULL, list, 12, NULL);
    }
}

static void long_spans(void)
{
    const graphics3d_rect_t clip={5, 2, W-11, H-9};
    graphics3d_triangle_t list[]={
        triangle(vertex(-57, 81, 30000), vertex(150, 39, 40000), vertex(103, 1, 0x7123), 0xffff),
        triangle(vertex(-80, 67, 28000), vertex(124, 7, 20000), vertex(145, 48, 0x2555), 0x67cb)
    };
    list[0].texture=&texture;
    list[0].v[0].u=-(11<<16);
    list[0].v[0].v=-(1<<16);
    list[0].v[1].u=48<<16;
    list[0].v[1].v=-65536;
    list[0].v[2].u=15<<16;
    list[0].v[2].v=84<<16;
    for(unsigned i=0;i<3;++i){
        list[0].v[i].inv_w=15582; /* Equal W selects the affine specialization. */
        list[1].v[i].light=167; /* Uniform light selects the solid specialization. */
    }
    clear_targets();
    graphics3d_stats_t result;
    compare(&clip, list, 2, &result);
    assert(result.covered_pixels > 4000 && result.depth_passed_pixels > 3000);
}

static void perspective_spans_and_depth_clear(void)
{
    const graphics3d_rect_t clip = {3, 5, W - 7, H - 9};
    graphics3d_triangle_t triangles[] = {
        triangle(vertex(-10, 82, 30000), vertex(176, 15, 300), vertex(73, -13, 3535), 0xffff),
        triangle(vertex(4, 91, 210), vertex(196, 33, 40000), vertex(80, 3, 50), 0xffff)
    };
    const uint16_t weights[][3] = {{1, 65535, 367}, {25000, 62505, 22017}, {3, 41, 1}};
    for (unsigned test = 0; test < sizeof(weights) / sizeof(weights[0]); ++test) {
        for (unsigned i = 0; i < 2; ++i) {
            triangles[i].texture = &texture;
            for (unsigned j = 0; j < 3; ++j) {
                graphics3d_vertex_t *v = &triangles[i].v[j];
                v->inv_w = weights[test][(j + i) % 3];
                v->u = ((int)j * 512 - 1024) * 65536;
                v->v = (1024 - (int)j * 1000) * 65536;
            }
        }
        clear_targets();
        graphics3d_stats_t result;
        compare(&clip, triangles, 2, &result);
        assert(result.covered_pixels > 3000 && result.depth_passed_pixels > 2500);
    }

    _Alignas(8) uint16_t padded[56], colors[48];
    graphics3d_target_t t = {
        .color = colors, .color_count = 48, .depth = padded + 1, .depth_count = 55,
        .width = 11, .height = 4, .color_stride = 12, .depth_stride = 13
    };
    const graphics3d_rect_t rect = {0, 1, 9, 3};
    for (unsigned i = 0; i < 56; ++i)
        padded[i] = UINT16_MAX;
    assert(graphics3d_clear_depth(&t, &rect, 0x9933) == GRAPHICS3D_OK);
    for (unsigned i = 0; i < 56; ++i) {
        const bool inside = i > 0 && (i - 1U) / 13U >= 1U &&
                            (i - 1U) / 13U <= 3U && (i - 1U) % 13U < 9U;
        assert(padded[i] == (inside ? 0x9933 : UINT16_MAX));
    }
}

/* Compare the optimized small-texture spans with the independent reference,
 * including both reciprocal-table limits, clamped UVs and strided strips. */
static void small_perspective_textures(void)
{
    enum { pitch = 67, size = 64 * pitch };
    static uint16_t image[size];
    const graphics3d_texture_t textures[] = {
        {image, size, 64, 64, pitch},
        {image + 1, size - 1, 1, 64, pitch},
        {image + pitch, size - pitch, 64, 1, pitch}
    };
    const uint16_t weights[][3] = {
        {511, 512, 514}, {512, 513, 515}, {2400, 4100, 3200},
        {8100, 8190, 8191}, {8120, 8192, 8208}
    };
    const graphics3d_rect_t clip = {4, 3, 128, 64};
    for (unsigned i = 0; i < size; ++i)
        image[i] = (uint16_t)(i * 7919U + i / pitch);

    for (unsigned t = 0; t < sizeof(textures) / sizeof(textures[0]); ++t) {
        for (unsigned k = 0; k < sizeof(weights) / sizeof(weights[0]); ++k) {
            graphics3d_triangle_t tri = triangle(vertex(-12, 2, 220), vertex(145, 5, 480),
                                                 vertex(80, 82, 350), 0xb6d5);
            const int uv[3][2] = {{-9, 75}, {70, 55}, {28, -14}};
            tri.texture = &textures[t];
            for (unsigned j = 0; j < 3; ++j) {
                tri.v[j].inv_w = weights[k][j];
                tri.v[j].u = uv[j][0] * 65536;
                tri.v[j].v = uv[j][1] * 65536;
                tri.v[j].light = (uint8_t)(45 + 101 * j);
            }
            clear_targets();
            graphics3d_stats_t stats;
            compare(&clip, &tri, 1, &stats);
            assert(stats.depth_passed_pixels > 3000);
        }
    }
}

static void reject_bad_commands(void)
{
    graphics3d_target_t t = target(0);
    graphics3d_triangle_t list[] = {
        triangle(vertex(0, 0, 1), vertex(4, 0, 1), vertex(0, 4, 1), 0xf800),
        triangle(vertex(0, 0, 2), vertex(4, 0, 2), vertex(0, 4, 2), 0x07e0)
    };
    clear_targets();
    graphics3d_texture_t bad = texture;
    bad.pixels = t.color;
    list[1].texture = &bad;
    assert(graphics3d_draw(&t, NULL, list, 2, GRAPHICS3D_INCREMENTAL, NULL) == GRAPHICS3D_INVALID);
    assert(pixels[0][0] == 0x7bef && depths[0][0] == GRAPHICS3D_DEPTH_FAR);
    list[1].texture = &texture;
    list[1].v[0].inv_w = 1;
    assert(graphics3d_draw(&t, NULL, list, 2, GRAPHICS3D_INCREMENTAL, NULL) == GRAPHICS3D_INVALID);
    list[1].v[0].inv_w = 0;
    list[1].v[1].x = INT32_MAX;
    assert(graphics3d_draw(&t, NULL, list, 2, GRAPHICS3D_INCREMENTAL, NULL) == GRAPHICS3D_INVALID);
    t.depth = t.color;
    assert(graphics3d_clear_depth(&t, NULL, 5) == GRAPHICS3D_INVALID);
    assert(pixels[0][0] == 0x7bef && depths[0][0] == GRAPHICS3D_DEPTH_FAR);
    t = target(0);
    const graphics3d_rect_t rect = {1, 2, 3, 4};
    assert(graphics3d_clear_depth(&t, &rect, 7) == GRAPHICS3D_OK);
    assert(depths[0][2 * STRIDE + 1] == 7 && depths[0][2 * STRIDE + 4] == GRAPHICS3D_DEPTH_FAR);
}

int main(void)
{
    coverage_golden();
    texture_golden();
    stress();
    long_spans();
    perspective_spans_and_depth_clear();
    small_perspective_textures();
    reject_bad_commands();
    puts("PASS graphics3d top-left, depth, scissor, affine/perspective goldens, 1728 randomized triangle instances, clipped depth clears, and validation");
    return 0;
}
