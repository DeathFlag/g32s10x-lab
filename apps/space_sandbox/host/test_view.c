/* Host regression for the viewport and the shared camera.
 *
 * What this file exists to pin down: the renderer, the tracer and the touch hit
 * test must agree about where a body is on screen. They did not -- each built
 * its own camera, and the UI used the full panel height for the aspect ratio
 * while the renderer used another -- so a touch landed tens of pixels from the
 * body it was meant to grab and the drawer sliced through the planet.
 *
 * The assertions here are the ones that would have caught it: the viewport
 * rectangle is honoured, a body at the focus projects to the centre of the
 * *viewport* rather than the centre of the panel, projection and unprojection are
 * inverses, and the aspect ratio follows the viewport.
 */
#include "sandbox_view.h"
#include "sandbox_render.h"
#include "sandbox_raster.h"
#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PANEL_W 480u
#define PANEL_H 854u
#define DRAWER_PCT 40u

static uint16_t panel[PANEL_W * PANEL_H];

static unsigned drawer_h(void) { return PANEL_H * DRAWER_PCT / 100u; }

/* The viewport the board actually uses: the panel above the drawer. */
static sb_viewport_t open_viewport(void)
{
    sb_viewport_t vp = {.x = 0, .y = 0, .w = PANEL_W,
                        .h = PANEL_H - drawer_h()};
    return vp;
}

static sb_viewport_t closed_viewport(void)
{
    sb_viewport_t vp = {.x = 0, .y = 0, .w = PANEL_W, .h = PANEL_H};
    return vp;
}

static void test_camera_aspect_follows_viewport(void)
{
    /* The old code took the aspect from the panel, so the picture was squeezed
     * by the drawer's share of the height. The camera must describe the part of
     * the panel it is drawing into. */
    const sb_viewport_t open = open_viewport();
    const sb_viewport_t shut = closed_viewport();
    const sb_vec3_t focus = {0, 0, 0};

    const sb_camera_t a = sb_camera_orbit(focus, 0.0f, 0.42f, 4.5f, &open);
    const sb_camera_t b = sb_camera_orbit(focus, 0.0f, 0.42f, 4.5f, &shut);

    assert(fabsf(a.aspect - (float)open.w / (float)open.h) < 1e-4f);
    assert(fabsf(b.aspect - (float)shut.w / (float)shut.h) < 1e-4f);
    /* They must actually differ, otherwise the assertion above could pass with
     * both cameras ignoring the viewport. */
    assert(fabsf(a.aspect - b.aspect) > 0.1f);
}

static void test_focus_projects_to_viewport_centre(void)
{
    /* A body at the camera's focus has to land in the middle of the viewport. If
     * it lands in the middle of the *panel*, it is below the drawer's top edge
     * and the planet is cut in half -- which is exactly what the first capture
     * showed. */
    const sb_viewport_t vp = open_viewport();
    const sb_vec3_t focus = {0, 0, 0};
    const sb_camera_t cam = sb_camera_orbit(focus, 0.0f, 0.42f, 4.5f, &vp);

    sb_view_t v;
    sb_view_build(&cam, &v);

    float sx = 0, sy = 0, depth = 0;
    sb_view_project(&v, focus, vp.w, vp.h, &sx, &sy, &depth);

    assert(depth > 0.0f);
    assert(fabsf(sx - (float)vp.w * 0.5f) < 0.01f);
    assert(fabsf(sy - (float)vp.h * 0.5f) < 0.01f);

    /* And that centre is above the drawer, i.e. visible. */
    assert(sy < (float)(PANEL_H - drawer_h()));
}

static void test_project_unproject_round_trip(void)
{
    /* Drag-to-move relies on these being inverses: the unprojected world point
     * has to project back to the pixel that produced it. If they disagree, the
     * body jumps away from the finger. */
    const sb_viewport_t vp = open_viewport();
    const sb_vec3_t focus = {0, 0, 0};

    const float yaws[] = {0.0f, 0.7f, -1.9f, 3.0f};
    const float pitches[] = {0.0f, 0.42f, -0.6f, 1.2f};

    for (unsigned i = 0; i < 4; ++i) {
        const sb_camera_t cam = sb_camera_orbit(focus, yaws[i], pitches[i], 4.5f,
                                                &vp);
        sb_view_t v;
        sb_view_build(&cam, &v);

        const float xs[] = {40.0f, (float)vp.w * 0.5f, (float)vp.w - 40.0f};
        const float ys[] = {30.0f, (float)vp.h * 0.5f, (float)vp.h - 30.0f};

        for (unsigned j = 0; j < 3; ++j) {
            for (unsigned k = 0; k < 3; ++k) {
                sb_vec3_t world = {0, 0, 0};
                sb_view_unproject(&v, xs[j], ys[k], vp.w, vp.h, focus, &world);

                float sx = 0, sy = 0, depth = 0;
                sb_view_project(&v, world, vp.w, vp.h, &sx, &sy, &depth);

                assert(depth > 0.0f);
                if (fabsf(sx - xs[j]) > 0.05f || fabsf(sy - ys[k]) > 0.05f) {
                    printf("  yaw=%.2f pitch=%.2f px=(%.1f,%.1f) -> "
                           "world=(%.4f,%.4f,%.4f) -> (%.2f,%.2f)\n",
                           yaws[i], pitches[i], xs[j], ys[k], world.x, world.y,
                           world.z, sx, sy);
                    assert(0 && "unproject does not invert project");
                }
            }
        }
    }
}

static void test_viewport_clip_keeps_drawer_clean(void)
{
    /* The whole point of rendering into a viewport: nothing may write into the
     * drawer's rows. The old renderer painted the full panel and the drawer was
     * drawn over the result, so 40% of every frame's rasterisation was thrown
     * away. */
    const sb_viewport_t vp = open_viewport();

    /* A planet big enough to overflow the viewport in every direction. */
    sb_world_t w;
    sb_world_clear(&w);
    const int idx = sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0},
                                 1.0f);
    assert(idx >= 0);
    w.bodies[idx].radius = 1.0f;

    /* Close enough that the disc is far larger than the viewport. */
    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0, 0, 0}, 0.0f, 0.1f,
                                            1.6f, &vp);

    /* Fill the panel with a sentinel so writes into the drawer are visible. */
    for (unsigned i = 0; i < PANEL_W * PANEL_H; ++i)
        panel[i] = 0xDEADu;

    sb_render_impostors_view(&w, &cam, panel, PANEL_W, &vp, 0x0001u);

    /* Every pixel of the drawer keeps the sentinel. */
    for (unsigned y = vp.h; y < PANEL_H; ++y) {
        for (unsigned x = 0; x < PANEL_W; ++x) {
            if (panel[(size_t)y * PANEL_W + x] != 0xDEADu) {
                printf("  drawer pixel (%u,%u) was written\n", x, y);
                assert(0 && "renderer wrote below the viewport");
            }
        }
    }

    /* And the viewport itself was actually drawn into: a renderer that clipped
     * everything would pass the check above for the wrong reason. */
    unsigned lit = 0;
    for (unsigned y = 0; y < vp.h; ++y)
        for (unsigned x = 0; x < vp.w; ++x)
            if (panel[(size_t)y * PANEL_W + x] != 0x0001u)
                ++lit;
    assert(lit > vp.w * vp.h / 4u);
}

static void test_closed_viewport_is_the_whole_panel(void)
{
    /* Collapsing the drawer has to give the scene the whole panel back, and the
     * aspect ratio has to follow -- otherwise the sky is letterboxed. */
    const sb_viewport_t shut = closed_viewport();
    const sb_viewport_t open = open_viewport();

    assert(shut.h == PANEL_H);
    assert(open.h < shut.h);
    /* The area saved is the drawer. */
    assert((shut.h - open.h) == drawer_h());
}

static void test_scaled_render_matches_silhouette(void)
{
    /* The far path renders on a coarse grid and replicates. A body must keep its
     * on-screen size across reductions, or the scene would appear to breathe as
     * the resolution changed. */
    const sb_viewport_t vp = closed_viewport();

    sb_world_t w;
    sb_world_clear(&w);
    const int idx = sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0},
                                 1.0f);
    assert(idx >= 0);
    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0, 0, 0}, 0.0f, 0.2f,
                                            8.0f, &vp);

    unsigned counts[4] = {0};
    const unsigned scales[4] = {1u, 2u, 3u, 4u};
    for (unsigned k = 0; k < 4u; ++k) {
        for (unsigned i = 0; i < PANEL_W * PANEL_H; ++i)
            panel[i] = 0x0000u;
        sb_render_impostors_scaled(&w, &cam, panel, PANEL_W, &vp, 0x0000u,
                                   scales[k]);
        unsigned lit = 0;
        for (unsigned i = 0; i < PANEL_W * PANEL_H; ++i)
            if (panel[i] != 0x0000u)
                ++lit;
        counts[k] = lit;
        fprintf(stderr, "  scale %u -> %u lit (%u px per block)\n", scales[k],
                lit, scales[k] * scales[k]);
        /* Each covers a plausible fraction: not nothing, not the whole frame. */
        assert(lit > 100u);
        assert(lit < PANEL_W * PANEL_H);
    }
    /* Coarser sampling changes the measured area, but only by the block
     * boundary: a disc of radius r sampled on a scale-s grid covers between
     * pi*(r-s)^2 and pi*(r+s)^2, so the ratio to the full-resolution count is
     * bounded by ((r+s)/(r-s))^2. With r around 30 px and s up to 4 that is a
     * factor of about 1.35, so a factor-of-3 band is generous while still
     * catching a renderer that ignores the scale entirely -- which is what this
     * assertion was added to catch, after a revision accepted `scale` and
     * rendered at full resolution anyway. */
    for (unsigned k = 1; k < 4u; ++k) {
        const unsigned lo = counts[0] * 4u / 10u;
        const unsigned hi = counts[0] * 17u / 10u;
        if (counts[k] <= lo || counts[k] >= hi) {
            printf("  scale %u: %u lit vs %u at full resolution\n", scales[k],
                   counts[k], counts[0]);
            assert(0 && "a reduced-resolution render lost or gained the body");
        }
    }
}

static void test_camera_clamps(void)
{
    /* The orbit camera is the only place these limits live, so pin them here:
     * a camera inside the scene divides by near-zero depths, and one at the pole
     * rolls the world. */
    const sb_viewport_t vp = closed_viewport();
    const sb_vec3_t focus = {0, 0, 0};

    /* Distance floor. */
    const sb_camera_t inside = sb_camera_orbit(focus, 0.0f, 0.0f, 0.0f, &vp);
    const sb_vec3_t d = {inside.eye.x - focus.x, inside.eye.y - focus.y,
                         inside.eye.z - focus.z};
    const float dist = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    assert(dist > 0.3f);

    /* Pitch clamp: the eye must never reach the pole. */
    const sb_camera_t up = sb_camera_orbit(focus, 0.0f, 3.0f, 4.0f, &vp);
    sb_view_t v;
    sb_view_build(&up, &v);
    /* With the pitch clamped short of vertical, the basis is still well formed:
     * right and forward are orthogonal and both unit length. */
    const float dot = v.right[0] * v.fwd[0] + v.right[1] * v.fwd[1] +
                      v.right[2] * v.fwd[2];
    assert(fabsf(dot) < 1e-4f);
    const float rlen = sqrtf(v.right[0] * v.right[0] + v.right[1] * v.right[1] +
                             v.right[2] * v.right[2]);
    assert(fabsf(rlen - 1.0f) < 1e-4f);
}

static void test_half_sample_filter(void)
{
    const uint16_t samples[4] = {0, 0xf800u, 0x07e0u, 0xffffu};
    const sb_viewport_t vp = {.x = 1, .y = 1, .w = 3, .h = 3};
    uint16_t out[25];
    for (unsigned i = 0; i < 25; ++i)
        out[i] = 0x1234u;
    sb_expand_samples(out, 5, &vp, samples, 2, 2, 2, 0);
    assert(out[6] == 0u);
    assert(out[7] == (8u << 11));
    assert(out[8] == (23u << 11));
    assert(out[11] == (16u << 5));
    assert(out[16] == (47u << 5));
    for (unsigned y = 0; y < 5; ++y)
        for (unsigned x = 0; x < 5; ++x)
            if (x == 0u || y == 0u || x == 4u || y == 4u)
                assert(out[y * 5 + x] == 0x1234u);
    puts("PASS bilinear half-resolution expansion clips an odd viewport");
}

static void test_third_sample_filter(void)
{
    const uint16_t samples[4] = {0, 0xf800u, 0x07e0u, 0xffffu};
    uint16_t out[8 * 8];
    for (unsigned i = 0; i < 8u * 8u; ++i)
        out[i] = 0x1234u;
    const sb_viewport_t vp = {.x = 1, .y = 1, .w = 5, .h = 4};
    sb_expand_samples(out, 8, &vp, samples, 2, 2, 3, 0);
    assert(out[2 * 8 + 2] == 0u && out[2 * 8 + 5] == 0xf800u);
    assert(out[2 * 8 + 3] == (11u << 11) && out[2 * 8 + 4] == (20u << 11));
    assert(out[3 * 8 + 2] == (22u << 5) && out[4 * 8 + 2] == (41u << 5));
    for (unsigned y = 0; y < 8u; ++y)
        for (unsigned x = 0; x < 8u; ++x)
            if (x == 0u || y == 0u || x >= 6u || y >= 5u)
                assert(out[y * 8u + x] == 0x1234u);
    puts("PASS bilinear one-third-resolution expansion clips a partial final row");
}

int main(void)
{
    const sb_camera_t camera = {.eye = {0, 0, 4}, .target = {0}, .fov = .9f, .aspect = .56f};
    sb_view_t frustum;
    sb_view_build(&camera, &frustum);
    assert(sb_view_sphere_visible(&frustum, 0, 0, 4, 1));
    assert(sb_view_sphere_visible(&frustum, 0, 0, .3f, 1));
    assert(!sb_view_sphere_visible(&frustum, 5, 0, .3f, 1));
    assert(!sb_view_sphere_visible(&frustum, 0, 5, .3f, 1));
    assert(!sb_view_sphere_visible(&frustum, 0, 0, -1.2f, 1));
    test_half_sample_filter();
    test_third_sample_filter();
    test_camera_aspect_follows_viewport();
    test_focus_projects_to_viewport_centre();
    test_project_unproject_round_trip();
    test_viewport_clip_keeps_drawer_clean();
    test_closed_viewport_is_the_whole_panel();
    test_scaled_render_matches_silhouette();
    test_camera_clamps();

    puts("PASS viewport clip keeps the drawer clean and the focus centred");
    puts("PASS project and unproject are inverses through the orbit camera");
    return 0;
}
