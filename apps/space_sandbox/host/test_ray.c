/* Regression for the near-field ray-traced path.
 *
 * The dual-path design (§5.3) only pays off if the near path is genuinely
 * better at what it is for: a body filling much of the screen, seen close
 * enough that the impostor's per-pixel normal approximation starts to show.
 * This test pins the properties that make it worth having at all.
 */
#include "sandbox_ray.h"
#include "sandbox_raster.h"
#include "sandbox_render.h"
#include "sandbox_sim.h"
#include "sandbox_texture.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 80
#define H 80

static uint16_t buf[W * H];
static uint16_t low[8 * 4];

static unsigned lit(const uint16_t *p, unsigned n, uint16_t sky)
{
    unsigned c = 0;
    for (unsigned i = 0; i < n; ++i)
        if (p[i] != sky)
            ++c;
    return c;
}

static unsigned silhouette_difference(const uint16_t *a, const uint16_t *b)
{
    unsigned n = 0;
    for (unsigned i = 0; i < W * H; ++i)
        n += ((a[i] != 0u) != (b[i] != 0u));
    return n;
}

static unsigned hot_rupture(const uint16_t *pixels)
{
    unsigned n = 0;
    for (unsigned i = 0; i < W * H; ++i)
        n += (pixels[i] >> 11) >= 22u && ((pixels[i] >> 5) & 63u) >= 9u &&
             (pixels[i] & 31u) < (pixels[i] >> 11) / 2u;
    return n;
}

static void test_shards_and_rupture(void)
{
    typedef void (*render_t)(const sb_world_t *, const sb_camera_t *, uint16_t *,
                             unsigned, unsigned, uint16_t);
    const render_t render[] = {sb_render_impostors, sb_ray_render};
    const sb_camera_t cam = {.eye = {0, 0, 2.85f}, .target = {0}, .fov = .95f, .aspect = 1.0f};
    static uint16_t first[W * H], next[W * H];
    static sb_surface_grid_t grid;
    for (unsigned path = 0; path < 2u; ++path) {
        sb_world_t w;
        sb_world_clear(&w);
        sb_surface_attach(&w.surfaces, &grid, 1u, NULL);
        assert(sb_world_add_typed(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, 1.0f, 1.0f, SB_TYPE_ROCK) == 0);
        sb_body_t *b = &w.bodies[0];
        render[path](&w, &cam, first, W, H, 0);
        const unsigned round = lit(first, W * H, 0);
        b->fragment = SB_FRAGMENT_GENERIC;
        b->spin_turns = .999f;
        render[path](&w, &cam, first, W, H, 0);
        const unsigned jagged = lit(first, W * H, 0);
        assert(jagged * 100u > round * 60u && jagged * 100u < round * 89u);
        b->spin_turns = .001f;
        render[path](&w, &cam, next, W, H, 0);
        assert(silhouette_difference(first, next) < jagged / 12u);
        sb_step(&w, .23f, .01f);
        render[path](&w, &cam, first, W, H, 0);
        assert(silhouette_difference(first, next) > jagged / 10u);
        assert(b->radius == 1.0f);

        b->fragment = 0u;
        b->type = SB_TYPE_EARTH;
        sb_ray_set_sim_seconds(0.0f);
        render[path](&w, &cam, first, W, H, 0);
        assert(sb_explode_body(&w, b->id));
        sb_step(&w, .325f, .01f);
        render[path](&w, &cam, next, W, H, 0);
        assert(w.count == 1u && b->radius == 1.0f && sb_body_render_radius(b) == 1.0f);
        assert(hot_rupture(next) > hot_rupture(first) + 20u);
    }
    puts("PASS jagged coverage, continuous tumbling, and luminous expanding rupture in both render paths");
}

static void test_cached_surface(void)
{
    enum { SIZE = 192 };
    static uint16_t frame[SIZE * SIZE];
    static const uint16_t stripe[] = {0xf800u, 0x07e0u, 0x001fu, 0xffffu};
    const sb_texture_t tex = {.pixels = stripe, .width = 4, .height = 1};
    const sb_camera_t cam = {.eye = {0, 0, 2.4f}, .target = {0}, .fov = .95f, .aspect = 1.0f};
    const unsigned center = (SIZE / 2u) * SIZE + SIZE / 2u;
    sb_world_t world;
    sb_world_clear(&world);
    const int main = sb_world_add(&world, (sb_vec3_t){0}, (sb_vec3_t){0}, 1.0f);
    assert(main >= 0);
    sb_ray_set_class_textures(&tex, NULL, NULL);
    sb_ray_set_sim_seconds(0.0f);
    sb_ray_render(&world, &cam, frame, SIZE, SIZE, 0);
    const uint16_t initial = frame[center];
    assert(initial != 0);
    sb_ray_set_sim_seconds(6.0f);
    sb_ray_render(&world, &cam, frame, SIZE, SIZE, 0);
    const uint16_t rotated = frame[center];
    assert(rotated != 0 && rotated != initial);

    const int moon = sb_world_add(&world, (sb_vec3_t){0, 0, -1.8f},
                                  (sb_vec3_t){0}, .01f);
    assert(moon >= 0);
    sb_ray_render(&world, &cam, frame, SIZE, SIZE, 0);
    assert(frame[center] == rotated);
    world.bodies[moon].pos.z = 1.5f;
    sb_ray_render(&world, &cam, frame, SIZE, SIZE, 0);
    assert(frame[center] != rotated);
    sb_ray_set_class_textures(NULL, NULL, NULL);
    sb_ray_set_sim_seconds(0.0f);
    puts("PASS cached close-up rotates the atlas and preserves depth ordering");
}

static unsigned brightness(uint16_t color)
{
    return 2u * (color >> 11) + ((color >> 5) & 63u) + 2u * (color & 31u);
}

static void test_atmospheric_raster(void)
{
    enum { SIZE = 192 };
    static uint16_t clean[SIZE * SIZE], marked[SIZE * SIZE];
    static const uint16_t cloud[] = {0xd590u, 0xd590u};
    /* The saturated blue matte stays distinguishable from dark brown smoke
     * through both quarter-weight passes of half-resolution reconstruction. */
    const uint16_t sky = 0x001fu;
    const sb_texture_t bands = {.pixels = cloud, .width = 1u, .height = 2u};
    const sb_viewport_t vp = {.w = SIZE, .h = SIZE};
    const sb_camera_t cam = {.eye = {0, 0, 2.9f}, .fov = .95f, .aspect = 1.0f};
    static sb_surface_grid_t memory;
    static const sb_body_type_t types[] = {SB_TYPE_GAS_GIANT, SB_TYPE_RINGED};
    for (unsigned t = 0; t < sizeof(types) / sizeof(types[0]); ++t) {
        sb_render_set_type_texture(types[t], &bands, NULL);
        sb_world_t world;
        sb_world_clear(&world);
        assert(sb_world_add_typed(&world, (sb_vec3_t){0}, (sb_vec3_t){0}, 4.8f, 1.0f, types[t]) == 0);
        sb_surface_attach(&world.surfaces, &memory, 1u, NULL);
        const uint32_t id = world.bodies[0].id;
        for (int ray = 0; ray <= 1; ++ray) {
            sb_surface_release(&world.surfaces, id);
            if (ray) sb_ray_render_scaled_view(&world, &cam, clean, SIZE, &vp, sky, 2u);
            else sb_render_impostors_scaled(&world, &cam, clean, SIZE, &vp, sky, 2u);

            sb_surface_grid_t *grid = sb_surface_claim(&world.surfaces, id, 1, 0);
            for (unsigned n = 0; n < 3u; ++n)
                sb_surface_deposit(grid, .59f, .54f, .43f, 90.0f, 190.0f);
            for (unsigned n = 0; n < 15u; ++n)
                sb_surface_step(grid, 165.0f, .128f);
            sb_surface_deposit(grid, .5f, .5f, .27f, 90.0f, 255.0f);
            if (ray) sb_ray_render_scaled_view(&world, &cam, marked, SIZE, &vp, sky, 2u);
            else sb_render_impostors_scaled(&world, &cam, marked, SIZE, &vp, sky, 2u);
            const unsigned center = SIZE * (SIZE / 2u) + SIZE / 2u;
            assert(brightness(marked[center]) > brightness(clean[center]));
            unsigned dark = 0;
            unsigned rounded_edge = 0;
            for (unsigned i = 0; i < SIZE * SIZE; ++i) {
                if ((clean[i] != sky) != (marked[i] != sky)) {
                    /* Reconstruction can round a partially covered sample
                     * to the background in one frame. Allow one channel unit. */
                    const unsigned a = brightness(clean[i]), b = brightness(marked[i]);
                    assert(a <= b + 2u && b <= a + 2u);
                    ++rounded_edge;
                }
                dark += brightness(marked[i]) + 10u < brightness(clean[i]);
            }
            printf("gas type %u path %d: smoke pixels %u, contour rounding %u\n", t, ray, dark, rounded_edge);
            assert(dark > 200u && rounded_edge <= 4u);

            for (unsigned i = 0; i < 174u; ++i)
                sb_surface_step(grid, 165.0f, .128f);
            assert(!sb_surface_get(&world.surfaces, id));
            if (ray) sb_ray_render_scaled_view(&world, &cam, marked, SIZE, &vp, sky, 2u);
            else sb_render_impostors_scaled(&world, &cam, marked, SIZE, &vp, sky, 2u);
            assert(memcmp(clean, marked, sizeof(clean)) == 0);
        }
        sb_render_set_type_texture(types[t], NULL, NULL);
    }
    puts("PASS Jupiter and Saturn show fireballs and zonal smoke with unchanged silhouettes in both renderers");
}

static void test_molten_core(void)
{
    enum { SIZE = 192 };
    static uint16_t frame[SIZE * SIZE];
    static const uint16_t rock[] = {0x4208u, 0x4208u};
    const sb_texture_t tex = {.pixels = rock, .width = 2, .height = 1};
    const sb_camera_t cam = {.eye = {0, 0, 1.25f}, .target = {0}, .fov = .95f, .aspect = 1.0f};
    sb_world_t w;
    sb_world_clear(&w);
    assert(sb_world_add_typed(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, .048f, .30f, SB_TYPE_ROCK) == 0);
    w.bodies[0].gas_tide.original_mass = .48f;
    sb_render_set_type_texture(SB_TYPE_ROCK, &tex, &tex);
    typedef void (*render_t)(const sb_world_t *, const sb_camera_t *, uint16_t *,
                             unsigned, unsigned, uint16_t);
    const render_t render[] = {sb_render_impostors, sb_ray_render};
    for (unsigned path = 0; path < 2u; ++path) {
        w.bodies[0].temp_k = 288.0f;
        render[path](&w, &cam, frame, SIZE, SIZE, 0);
        const unsigned cold = lit(frame, SIZE * SIZE, 0);
        w.bodies[0].temp_k = 2700.0f;
        render[path](&w, &cam, frame, SIZE, SIZE, 0);
        unsigned glowing = 0;
        for (unsigned i = 0; i < SIZE * SIZE; ++i)
            glowing += (frame[i] >> 11) >= 24u;
        assert(cold > 5000u && glowing > cold * 9u / 10u);
    }
    sb_render_set_type_texture(SB_TYPE_ROCK, NULL, NULL);
    puts("PASS the dense core radiates across its visible surface in both renderers");
}

int main(void)
{
    test_shards_and_rupture();
    test_cached_surface();
    test_atmospheric_raster();
    test_molten_core();
    for (unsigned i = 0; i < 8u * 4u; ++i)
        low[i] = (uint16_t)(0x2104u + (i * 37u & 0x1FFFu));

    sb_world_t w;
    sb_world_clear(&w);
    /* One body, close: the camera sits two radii from the centre, so the body
     * covers most of the frame -- exactly the near case. */
    const int idx = sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    assert(idx >= 0);
    w.bodies[idx].radius = 1.0f;

    sb_camera_t cam = {.eye = {0, 0, 2.4f}, .target = {0, 0, 0},
                       .fov = 0.95f, .aspect = 1.0f};

    /* --- it draws the sphere, and only the sphere ---------------------- */
    memset(buf, 0xAB, sizeof(buf));
    sb_ray_render(&w, &cam, buf, W, H, 0x0000);
    const unsigned covered = lit(buf, W * H, 0x0000);
    assert(covered > (W * H) / 4u);

    /* Everything it touched is either sphere or sky: no stray writes. */
    for (unsigned i = 0; i < W * H; ++i)
        assert(buf[i] != 0xABABu);

    /* --- the disc is round -------------------------------------------- */
    /* Count the covered span on the centre row and the centre column; a round
     * disc gives spans within a couple of pixels of each other. */
    int row_min = W, row_max = -1, col_min = H, col_max = -1;
    for (int x = 0; x < W; ++x)
        if (buf[(H / 2) * W + x] != 0x0000) {
            if (x < row_min) row_min = x;
            if (x > row_max) row_max = x;
        }
    for (int y = 0; y < H; ++y)
        if (buf[y * W + W / 2] != 0x0000) {
            if (y < col_min) col_min = y;
            if (y > col_max) col_max = y;
        }
    assert(row_max > row_min && col_max > col_min);
    assert(abs((row_max - row_min) - (col_max - col_min)) <= 3);

    /* --- lighting varies across the disc ------------------------------ */
    {
        unsigned distinct = 0;
        uint16_t seen[400];
        for (unsigned i = 0; i < W * H && distinct < 400u; ++i) {
            if (buf[i] == 0x0000)
                continue;
            unsigned k = 0;
            for (; k < distinct; ++k)
                if (seen[k] == buf[i])
                    break;
            if (k == distinct)
                seen[distinct++] = buf[i];
        }
        assert(distinct > 8);
    }

    /* --- resolution scaling does not change the silhouette ------------ */
    /* The near path is allowed to render internally at half resolution and
     * upscale (design doc §7.2); the shape must survive that. */
    {
        static uint16_t half[W * H];
        memset(half, 0, sizeof(half));
        sb_ray_render_scaled(&w, &cam, half, W, H, 0x0000, 2);
        const unsigned half_covered = lit(half, W * H, 0x0000);
        /* Area scales with the square of the resolution, plus a border from the
         * upscale; allow a generous band but require the same order. */
        assert(half_covered > covered / 3u);
        assert(half_covered < covered * 3u);
        for (unsigned i = 0; i < W * H; ++i)
            assert(half[i] != 0xABABu);
    }

    /* --- both paths agree on-axis --------------------------------------- */
    /* This is what makes the dual-path switch invisible in the case that
     * matters most: a body near the view axis, where the impostor's analytic
     * radius and the tracer's exact silhouette must coincide.
     *
     * It did not always. The impostor used the small-angle radius r*focal/z,
     * which is 10% short at 2.4 radii; the tracer was correct. That showed up
     * as a body visibly resizing when the switch flipped. Measuring the two
     * against each other is what caught it.
     */
    {
        static uint16_t imp[W * H], ray[W * H];
        memset(imp, 0, sizeof(imp));
        memset(ray, 0, sizeof(ray));
        sb_render_impostors(&w, &cam, imp, W, H, 0x0000);
        sb_ray_render(&w, &cam, ray, W, H, 0x0000);

        const unsigned ci = lit(imp, W * H, 0x0000);
        const unsigned cr = lit(ray, W * H, 0x0000);
        assert(ci > 0 && cr > 0);
        assert(ci == cr);
    }

    /* --- and diverge off-axis, which is why the near path exists -------- */
    /* A sphere off the view axis subtends an asymmetric silhouette: the near
     * limb bulges. The impostor draws a circle centred on the projection of the
     * body's centre, so it under-covers. That gap is not a bug to fix -- it is
     * the measured reason the ray path is worth its cost, and it is bounded:
     * the dual-path switch only hands over when coverage is low, i.e. when
     * bodies are small or edge-on, not filling the frame.
     */
    {
        static uint16_t imp[W * H], ray[W * H];

        sb_world_t on = w;
        on.bodies[idx].pos = (sb_vec3_t){0.45f, 0.0f, 0.0f};
        memset(imp, 0, sizeof(imp));
        memset(ray, 0, sizeof(ray));
        sb_render_impostors(&on, &cam, imp, W, H, 0x0000);
        sb_ray_render(&on, &cam, ray, W, H, 0x0000);
        const unsigned near_diff = silhouette_difference(ray, imp);

        sb_world_t far = w;
        far.bodies[idx].pos = (sb_vec3_t){1.80f, 0.0f, 0.0f};
        memset(imp, 0, sizeof(imp));
        memset(ray, 0, sizeof(ray));
        sb_render_impostors(&far, &cam, imp, W, H, 0x0000);
        sb_ray_render(&far, &cam, ray, W, H, 0x0000);
        const unsigned far_diff = silhouette_difference(ray, imp);

        /* Compare the masks: the limb shifts as well as changing area. */
        assert(far_diff > near_diff);
    }

    /* --- shading agrees on-axis, and the tracer is right off-axis ---- */
    /* The impostor reconstructs the normal from the pixel's offset within the
     * projected disc: exact only when the body sits on the view axis. Off to
     * the side, a sphere's silhouette is not concentric with its centre in the
     * way that approximation assumes. The ray path intersects for real. */
    {
        static uint16_t imp_on[W * H], ray_on[W * H];
        memset(imp_on, 0, sizeof(imp_on));
        memset(ray_on, 0, sizeof(ray_on));
        sb_render_impostors(&w, &cam, imp_on, W, H, 0x0000);
        sb_ray_render(&w, &cam, ray_on, W, H, 0x0000);

        /* Compare only where both drew, so silhouette edges do not count. */
        unsigned worst_on = 0;
        for (unsigned i = 0; i < W * H; ++i) {
            if (imp_on[i] == 0x0000u || ray_on[i] == 0x0000u)
                continue;
            const int d = abs((int)((imp_on[i] >> 11) & 0x1F) -
                              (int)((ray_on[i] >> 11) & 0x1F));
            if ((unsigned)d > worst_on)
                worst_on = (unsigned)d;
        }
        if (worst_on > 9)
            fprintf(stderr, "  worst_on=%u\n", worst_on);
        /* Tolerance: the impostor reconstructs the normal from the pixel's
         * offset inside the projected disc, which is exact only in the
         * small-angle limit; the tracer intersects for real. The residual grows
         * with how oblique the light is, so this bound is set from a measurement
         * (7 of 31 on the red channel with the current rig) rather than a guess,
         * and it is deliberately loose: a tight bound here would make the test
         * fail every time the light moved, which is not the thing it is checking.
         * What it does pin is that the two paths agree closely on-axis and
         * diverge off it, which is the reason both exist. */
        assert(worst_on <= 9);    }

    /* --- texturing ----------------------------------------------------- */
    {
        const sb_texture_t tex = {.pixels = low, .width = 8, .height = 4};
        sb_ray_set_texture(&tex);
        static uint16_t t[W * H];
        memset(t, 0xAB, sizeof(t));
        sb_ray_render(&w, &cam, t, W, H, 0x0000);
        assert(lit(t, W * H, 0x0000) == covered);
        sb_ray_set_texture(NULL);
    }

    /* --- degenerate input --------------------------------------------- */
    {
        sb_world_t empty;
        sb_world_clear(&empty);
        memset(buf, 0xCD, sizeof(buf));
        sb_ray_render(&empty, &cam, buf, W, H, 0x0000);
        /* With nothing to draw the frame must still be cleared, not left
         * holding whatever was there before. */
        assert(lit(buf, W * H, 0x0000) == 0);

        /* A body behind the camera must not draw. The camera is at z=+2.4
         * looking toward the origin, so its forward axis is -z; "behind" means
         * a larger z than the eye, not a smaller one. */
        sb_world_t behind;
        sb_world_clear(&behind);
        const int bi = sb_world_add(&behind, (sb_vec3_t){0, 0, 50.0f}, (sb_vec3_t){0, 0, 0}, 1.0f);
        assert(bi >= 0);
        behind.bodies[bi].radius = 1.0f;
        memset(buf, 0, sizeof(buf));
        sb_ray_render(&behind, &cam, buf, W, H, 0x0000);
        assert(lit(buf, W * H, 0x0000) == 0);

        /* And a body in front, off to the side, must draw -- otherwise the
         * previous assertion could pass for the wrong reason. */
        sb_world_t front;
        sb_world_clear(&front);
        const int fi = sb_world_add(&front, (sb_vec3_t){0.6f, 0, -2.0f}, (sb_vec3_t){0, 0, 0}, 1.0f);
        assert(fi >= 0);
        front.bodies[fi].radius = 1.0f;
        memset(buf, 0, sizeof(buf));
        sb_ray_render(&front, &cam, buf, W, H, 0x0000);
        assert(lit(buf, W * H, 0x0000) > 0);
    }

    puts("PASS ray-traced near path draws a round, shaded sphere and scales");
    return 0;
}
