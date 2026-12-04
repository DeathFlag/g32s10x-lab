#include "graphics3d.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { W = 71, H = 47, STRIDE = 76, PIXELS = STRIDE * H, VERTICES = 20, FACES = 32 };
static uint16_t color[2][PIXELS], depth[2][PIXELS];
static uint16_t source[4 * 4] = {
    0xf800, 0x07e0, 0x001f, 0xffff, 0x0821, 0x0fc0, 0x3f00, 0xfb00,
    0x7bef, 0xb4ac, 0xa118, 0x39e7, 0x3fc6, 0xffe5, 0xf8e3, 0xfd20
};
static const graphics3d_texture_t texture = {source, 16, 4, 4, 4};

static graphics3d_target_t target(unsigned plane)
{
    return (graphics3d_target_t){color[plane], depth[plane], PIXELS, PIXELS, W, H, STRIDE, STRIDE};
}

static void clear_planes(void)
{
    for (unsigned plane = 0; plane < 2; ++plane)
        for (unsigned i = 0; i < PIXELS; ++i) {
            color[plane][i] = 0x7bef;
            depth[plane][i] = GRAPHICS3D_DEPTH_FAR;
        }
}

static graphics3d_vertex_t projected(int x, int y, unsigned z)
{
    return (graphics3d_vertex_t){.x = x * 16, .y = y * 16, .light = 255, .z = (uint16_t)z};
}

static void compare(const graphics3d_indexed_batch_t *batch, const graphics3d_rect_t *scissor,
                    graphics3d_mode_t mode)
{
    assert(batch->triangle_count <= FACES);
    graphics3d_triangle_t expanded[FACES];
    for (size_t i = 0; i < batch->triangle_count; ++i) {
        const graphics3d_indexed_triangle_t tri = batch->triangles[i];
        expanded[i] = (graphics3d_triangle_t){
            .v = {batch->vertices[tri.vertex[0]], batch->vertices[tri.vertex[1]],
                  batch->vertices[tri.vertex[2]]},
            .texture = tri.texture_index == GRAPHICS3D_INDEXED_SOLID ?
                       NULL : &batch->textures[tri.texture_index],
            .color = tri.color,
        };
    }
    clear_planes();
    const graphics3d_target_t legacy = target(0), indexed = target(1);
    graphics3d_stats_t old, actual;
    assert(graphics3d_draw(&legacy, scissor, expanded, batch->triangle_count, mode, &old) == 0);
    assert(graphics3d_draw_indexed(&indexed, scissor, batch, mode, &actual) == 0);
    assert(!memcmp(&old, &actual, sizeof(old)));
    assert(!memcmp(color[0], color[1], sizeof(color[0])));
    assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
}

static void order_and_empty(void)
{
    const graphics3d_vertex_t vertices[] = {
        projected(1, 1, 100), projected(7, 1, 100), projected(7, 7, 100), projected(1, 7, 100)
    };
    const graphics3d_indexed_triangle_t list[] = {
        {{0, 1, 2}, GRAPHICS3D_INDEXED_SOLID, 0xf800},
        {{0, 1, 2}, GRAPHICS3D_INDEXED_SOLID, 0x001f},
        {{0, 2, 3}, GRAPHICS3D_INDEXED_SOLID, 0x07e0}
    };
    const graphics3d_indexed_batch_t batch = {
        .vertices = vertices, .vertex_count = 4, .triangles = list, .triangle_count = 3
    };
    const graphics3d_rect_t clip = {2, 2, 4, 4};
    compare(&batch, &clip, GRAPHICS3D_INCREMENTAL);
    assert(color[1][1 + STRIDE] == 0x7bef);
    assert(color[1][4 + 2 * STRIDE] == 0xf800);
    assert(color[1][2 + 4 * STRIDE] == 0x07e0);
    const graphics3d_target_t t = target(1);
    graphics3d_stats_t stats = {1, 2, 3, 4};
    const graphics3d_indexed_batch_t empty = {0};
    assert(graphics3d_draw_indexed(&t, NULL, &empty, GRAPHICS3D_REFERENCE, &stats) == 0);
    assert(!stats.submitted_triangles && !stats.rasterized_triangles &&
           !stats.covered_pixels && !stats.depth_passed_pixels);
    assert(color[1][4 + 2 * STRIDE] == 0xf800);
}

static uint32_t rng = UINT32_C(0x561312ba);
static uint32_t next(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static void randomized(void)
{
    graphics3d_vertex_t vertices[VERTICES];
    graphics3d_indexed_triangle_t list[FACES];
    const graphics3d_indexed_batch_t batch = {vertices, VERTICES, &texture, 1, list, FACES};
    for (unsigned frame = 0; frame < 48; ++frame) {
        for (unsigned i = 0; i < VERTICES; ++i) {
            graphics3d_vertex_t *v = &vertices[i];
            *v = projected((int)(next() % (W + 20U)) - 10,
                           (int)(next() % (H + 20U)) - 10, next());
            v->light = (uint8_t)next();
            v->u = ((int32_t)(next() % 10U) - 3) * 65536;
            v->v = ((int32_t)(next() % 10U) - 3) * 65536;
            v->inv_w = (frame & 1U) ? (uint16_t)(1U + next() % 65535U) : 0;
        }

        for (unsigned i = 0; i < FACES; ++i) {
            graphics3d_indexed_triangle_t *tri = &list[i];
            for (unsigned j = 0; j < 3; ++j)
                tri->vertex[j] = (uint16_t)(next() % VERTICES);
            tri->texture_index = i % 3U ? 0 : GRAPHICS3D_INDEXED_SOLID;
            tri->color = (uint16_t)next();
        }

        const graphics3d_rect_t clip = {frame % 7, frame % 9, W - 7, H - 9};
        const graphics3d_rect_t *scissor = frame % 3U ? &clip : NULL;
        compare(&batch, scissor, GRAPHICS3D_REFERENCE);
        compare(&batch, scissor, GRAPHICS3D_INCREMENTAL);
    }
}

static void rejection_is_atomic(void)
{
    graphics3d_vertex_t vertices[] = {
        projected(0, 0, 100), projected(8, 0, 100), projected(0, 8, 100)
    };
    graphics3d_indexed_triangle_t list[] = {
        {{0, 1, 2}, GRAPHICS3D_INDEXED_SOLID, 0xf800}, {{0, 1, 3}, 0, 0x07e0}
    };
    graphics3d_texture_t descriptor = texture;
    graphics3d_indexed_batch_t batch = {vertices, 3, &descriptor, 1, list, 2};
    const graphics3d_target_t t = target(1);
    graphics3d_stats_t sentinel = {10, 11, 12, 13}, stats = sentinel;
    clear_planes();
    assert(graphics3d_draw_indexed(&t, NULL, &batch, GRAPHICS3D_INCREMENTAL, &stats) < 0);
    list[1].vertex[2] = 2;
    list[1].texture_index = 1;
    assert(graphics3d_draw_indexed(&t, NULL, &batch, GRAPHICS3D_INCREMENTAL, &stats) < 0);
    list[1].texture_index = 0;
    vertices[2].inv_w = 3;
    assert(graphics3d_draw_indexed(&t, NULL, &batch, GRAPHICS3D_INCREMENTAL, &stats) < 0);
    vertices[2].inv_w = 0;
    descriptor.pixels = t.color;
    assert(graphics3d_draw_indexed(&t, NULL, &batch, GRAPHICS3D_INCREMENTAL, &stats) < 0);
    descriptor = texture;
    batch.vertices = (const graphics3d_vertex_t *)t.depth;
    assert(graphics3d_draw_indexed(&t, NULL, &batch, GRAPHICS3D_INCREMENTAL, &stats) < 0);
    assert(graphics3d_draw_indexed(&t, NULL, NULL, GRAPHICS3D_INCREMENTAL, &stats) < 0);
    assert(!memcmp(&stats, &sentinel, sizeof(stats)));
    assert(!memcmp(color[0], color[1], sizeof(color[0])));
    assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
}

static void shared_vertex_validation_accepts_unused_and_mixed_modes(void)
{
    graphics3d_vertex_t vertices[] = {
        projected(1, 1, 100), projected(4, 1, 110), projected(1, 4, 120),
        projected(6, 1, 100), projected(9, 1, 110), projected(6, 4, 120),
        {.x = INT32_MAX, .y = INT32_MIN, .u = INT32_MAX},
    };
    vertices[3].inv_w = 12;
    vertices[4].inv_w = 16;
    vertices[5].inv_w = 18;

    graphics3d_indexed_triangle_t faces[8];
    for (unsigned i = 0; i < 8; ++i)
        faces[i] = (graphics3d_indexed_triangle_t){{0, 1, 2}, 0, 0xffff};
    faces[7] = (graphics3d_indexed_triangle_t){{3, 4, 5}, 0, 0xffff};
    const graphics3d_indexed_batch_t batch = {vertices, 7, &texture, 1, faces, 8};
    compare(&batch, NULL, GRAPHICS3D_INCREMENTAL);

    clear_planes();
    const graphics3d_target_t t = target(1);
    faces[7].vertex[2] = 6;
    assert(graphics3d_draw_indexed(&t, NULL, &batch, GRAPHICS3D_INCREMENTAL, NULL) == GRAPHICS3D_INVALID);
    assert(!memcmp(color[0], color[1], sizeof(color[0])));
    assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
}

static void packed_mesh_offset_and_atomic_rejection(void)
{
    graphics3d_vertex_t vertices[] = {
        projected(1, 1, 10), projected(7, 1, 20), projected(7, 7, 30), projected(1, 7, 40)
    };
    uint16_t indices[] = {300, 301, 302, 300, 302, 303};
    const graphics3d_indexed_triangle_t faces[] = {
        {{0, 1, 2}, 0, 0xffff}, {{0, 2, 3}, 0, 0xffff},
    };
    const graphics3d_mesh_batch_t mesh = {
        .vertices = vertices, .vertex_count = 4, .indices = indices, .index_count = 6,
        .first_index = 300, .texture = &texture, .color = 0xffff,
    };
    const graphics3d_indexed_batch_t indexed = {vertices, 4, &texture, 1, faces, 2};
    const graphics3d_target_t expected = target(0), actual = target(1);
    const graphics3d_rect_t clip = {2, 2, 4, 4};
    graphics3d_stats_t reference, result;
    clear_planes();
    assert(graphics3d_draw_indexed(&expected, &clip, &indexed, GRAPHICS3D_INCREMENTAL,
                                   &reference) == GRAPHICS3D_OK);
    assert(graphics3d_draw_mesh(&actual, &clip, &mesh, GRAPHICS3D_INCREMENTAL,
                                &result) == GRAPHICS3D_OK);
    assert(!memcmp(&reference, &result, sizeof(result)));
    assert(!memcmp(color[0], color[1], sizeof(color[0])));
    assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));

    clear_planes();
    indices[5] = 299;
    assert(graphics3d_draw_mesh(&actual, &clip, &mesh, GRAPHICS3D_INCREMENTAL,
                                &result) == GRAPHICS3D_INVALID);
    assert(!memcmp(&reference, &result, sizeof(result)));
    assert(!memcmp(color[0], color[1], sizeof(color[0])));
    assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
}

static void cutout_preserves_depth(void)
{
    uint16_t texel=0xf81f;
    const graphics3d_texture_t keyed={&texel,1,1,1,1};
    graphics3d_vertex_t v[]={projected(0,0,100),projected(8,0,100),projected(0,8,100)};
    const graphics3d_indexed_triangle_t triangle={{0,1,2},0,0xffff};
    const graphics3d_indexed_batch_t batch={v,3,&keyed,1,&triangle,1};
    const graphics3d_mode_t modes[]={GRAPHICS3D_REFERENCE_CUTOUT,GRAPHICS3D_INCREMENTAL_CUTOUT};
    for (unsigned i=0;i<2;++i) {
        clear_planes();
        graphics3d_target_t plane=target(i);
        graphics3d_stats_t count;
        texel=0xf81f;
        assert(graphics3d_draw_indexed(&plane,NULL,&batch,modes[i],&count)==0);
        assert(count.covered_pixels && !count.depth_passed_pixels);
        assert(color[i][STRIDE+1]==0x7bef && depth[i][STRIDE+1]==GRAPHICS3D_DEPTH_FAR);
        texel=0x07e0;
        assert(graphics3d_draw_indexed(&plane,NULL,&batch,modes[i],&count)==0);
        assert(count.depth_passed_pixels && color[i][STRIDE+1]==texel && depth[i][STRIDE+1]==100);
    }
}

static void coarse_material_preserves_coverage(void)
{
    graphics3d_vertex_t v[] = {projected(-1, 1, 410), projected(64, 3, 92), projected(3, 44, 305)};
    v[0].light = 64;
    v[1].u = 3 * 65536;
    v[1].light = 177;
    v[2].v = 3 * 65536;
    graphics3d_indexed_triangle_t faces[] = {{{0, 1, 2}, 0, 0xefe7}, {{0, 1, 2}, 0, 0xf800}};
    const graphics3d_indexed_batch_t batch = {v, 3, &texture, 1, faces, 2};
    const graphics3d_rect_t clip = {3, 2, 49, 37};
    const graphics3d_target_t exact = target(0), lod = target(1);
    const uint8_t fine[] = {0, 0}, coarse[] = {1, 0};
    graphics3d_stats_t expected, actual;
    for (unsigned run = 0; run < 3; ++run) {
        if (run == 1) {
            v[0].inv_w = 1200;
            v[1].inv_w = 2300;
            v[2].inv_w = 3500;
        }
        if (run == 2)
            faces[0].texture_index = faces[1].texture_index = GRAPHICS3D_INDEXED_SOLID;
        clear_planes();
        assert(graphics3d_draw_indexed(&exact, &clip, &batch, GRAPHICS3D_INCREMENTAL, &expected) == 0);
        assert(graphics3d_draw_indexed_lod(&lod, &clip, &batch, fine, 2, &actual) == 0);
        assert(!memcmp(&actual, &expected, sizeof(actual)));
        assert(!memcmp(color[0], color[1], sizeof(color[0])));
        assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
        clear_planes();
        assert(graphics3d_draw_indexed(&exact, &clip, &batch, GRAPHICS3D_INCREMENTAL, &expected) == 0);
        assert(graphics3d_draw_indexed_lod(&lod, &clip, &batch, coarse, 2, &actual) == 0);
        assert(!memcmp(&actual, &expected, sizeof(actual)));
        assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
        assert(memcmp(color[0], color[1], sizeof(color[0])));
    }
    clear_planes();
    assert(graphics3d_draw_indexed_lod(&lod, &clip, &batch, coarse, 1, &actual) == GRAPHICS3D_INVALID);
    assert(graphics3d_draw_indexed_lod(&lod, &clip, &batch, NULL, 2, &actual) == GRAPHICS3D_INVALID);
    assert(graphics3d_draw_indexed_lod(&lod, &clip, &batch, (const uint8_t *)color[1], 2,
                                      &actual) == GRAPHICS3D_INVALID);
    assert(!memcmp(color[0], color[1], sizeof(color[0])));
    assert(!memcmp(depth[0], depth[1], sizeof(depth[0])));
    assert(graphics3d_draw_indexed_lod(&lod, &clip, &batch, NULL, 0, &actual) == 0);
}

int main(void)
{
    cutout_preserves_depth();
    packed_mesh_offset_and_atomic_rejection();
    coarse_material_preserves_coverage();
    order_and_empty();
    randomized();
    rejection_is_atomic();
    shared_vertex_validation_accepts_unused_and_mixed_modes();
    printf("PASS indexed order, texture and depth parity (3072 indexed triangle submissions), validation\n");
    return 0;
}
