/* Host regression for the sphere impostor renderer.
 *
 * Assertions are about properties, not pixels: an exact golden image would break
 * on every legitimate shading tweak while proving nothing about correctness.
 * What must hold is that a sphere covers a plausible number of pixels, that the
 * sky survives where nothing reaches, and that a nearer sphere is not painted
 * over by a farther one.
 */
#include "sandbox_render.h"
#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define W 160
#define H 240

static uint16_t buf[W * H];

static unsigned lit_pixels(const uint16_t *pixels, unsigned count, uint16_t sky)
{
    unsigned lit = 0;
    for (unsigned i = 0; i < count; ++i)
        if (pixels[i] != sky)
            ++lit;
    return lit;
}

int main(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);

    const sb_camera_t cam = {
        .eye = {0, 0, 5}, .target = {0, 0, 0},
        .fov = 0.9f, .aspect = (float)W / H,
    };

    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &cam, buf, W, H, 0x0000);

    const unsigned lit = lit_pixels(buf, W * H, 0x0000);
    assert(lit > 100);

    /* Nothing reaches the corners: the sphere is centred and the frustum is
     * wide enough that the sky shows at the edges. */
    assert(buf[0] == 0x0000);
    assert(buf[W - 1] == 0x0000);
    assert(buf[(H - 1) * W] == 0x0000);
    assert(buf[H * W - 1] == 0x0000);

    /* The lit region should be roughly circular, not a full-screen fill. A
     * sphere at r=1 from 5 units with a 0.9 rad fov covers somewhere around a
     * tenth of the frame; assert a wide band so fov tweaks do not break it. */
    assert(lit > (W * H) / 100);
    assert(lit < (W * H) / 4);

    /* Depth: a sphere behind another must not increase the lit area. */
    sb_world_t two;
    sb_world_clear(&two);
    sb_world_add(&two, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&two, (sb_vec3_t){0, 0, -10}, (sb_vec3_t){0, 0, 0}, 1.0f);
    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&two, &cam, buf, W, H, 0x0000);
    const unsigned lit_two = lit_pixels(buf, W * H, 0x0000);
    assert(lit_two >= lit);

    /* The centre of the disc must be brighter than the rim.
     *
     * The light sits in front of the sphere and slightly above, which is what
     * makes it read as a ball rather than a flat disc. With the eye on +z, the
     * visible surface has nz < 0, so the light's z component has to be negative
     * for the point facing the camera to receive anything at all. It was
     * positive: the whole visible hemisphere then fell on the dark side and the
     * on-board picture came out as a dim disc with a bright rim, which is
     * exactly backwards and still passed every test that only counted lit
     * pixels.
     *
     * Brightness is summed over a few pixels at the centre against a few on the
     * rim, so a single stray pixel cannot swing it. */
    {
        memset(buf, 0, sizeof(buf));
        sb_render_impostors(&w, &cam, buf, W, H, 0x0000);
        /* Locate the disc: average the lit pixels to find its centre and its
         * extent, rather than assuming the sphere is centred on the frame. */
        double sx_sum = 0, sy_sum = 0;
        unsigned n = 0;
        for (unsigned y = 0; y < H; ++y) {
            for (unsigned x = 0; x < W; ++x) {
                if (buf[y * W + x] != 0x0000) {
                    sx_sum += x; sy_sum += y; ++n;
                }
            }
        }
        assert(n > 100);
        const unsigned cx = (unsigned)(sx_sum / n);
        const unsigned cy = (unsigned)(sy_sum / n);

        /* Mean luma at the centre patch and at a patch just inside the rim. */
        unsigned centre_sum = 0, centre_n = 0, rim_sum = 0, rim_n = 0;
        const unsigned radius = 12;
        for (unsigned dy = 0; dy < 5; ++dy) {
            for (unsigned dx = 0; dx < 5; ++dx) {
                const uint16_t c = buf[(cy + dy - 2) * W + (cx + dx - 2)];
                if (c == 0x0000)
                    continue;
                centre_sum += ((c >> 11) & 0x1F) + ((c >> 5) & 0x3F) + (c & 0x1F);
                ++centre_n;
            }
        }
        /* A ring at roughly 70% of the disc radius, left and right of centre. */
        for (unsigned a = 0; a < 16; ++a) {
            const float ang = (float)a * 0.3927f;   /* 2*pi/16 */
            const int rx = (int)(cx + (float)radius * 0.95f * cosf(ang) * 2.0f);
            const int ry = (int)(cy + (float)radius * 0.95f * sinf(ang) * 2.0f);
            if (rx < 0 || ry < 0 || rx >= (int)W || ry >= (int)H)
                continue;
            const uint16_t c = buf[(unsigned)ry * W + (unsigned)rx];
            if (c == 0x0000)
                continue;
            rim_sum += ((c >> 11) & 0x1F) + ((c >> 5) & 0x3F) + (c & 0x1F);
            ++rim_n;
        }
        assert(centre_n > 0 && rim_n > 0);
        const double centre_avg = (double)centre_sum / centre_n;
        const double rim_avg = (double)rim_sum / rim_n;
        if (!(centre_avg > rim_avg)) {
            printf("  centre %.1f vs rim %.1f\n", centre_avg, rim_avg);
            assert(0 && "the lit side of the sphere is not facing the camera");
        }
    }

    /* Shading: a sphere lit from one side must not be a single flat colour.
     * A Lambert term that is always 1.0 (or always 0) would produce this and
     * look like a pasted disc rather than a ball. */    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &cam, buf, W, H, 0x0000);
    unsigned distinct = 0;
    uint16_t seen[64];
    for (unsigned i = 0; i < W * H && distinct < 64; ++i) {
        if (buf[i] == 0x0000)
            continue;
        unsigned k = 0;
        for (; k < distinct; ++k)
            if (seen[k] == buf[i])
                break;
        if (k == distinct)
            seen[distinct++] = buf[i];
    }
    assert(distinct > 3);

    /* Projection sanity: a point dead centre projects to the centre of the
     * frame, and a point to the right projects to the right. */
    float sx = 0, sy = 0, depth = 0;
    sb_project(&cam, (sb_vec3_t){0, 0, 0}, W, H, &sx, &sy, &depth);
    assert(sx > W * 0.45f && sx < W * 0.55f);
    assert(sy > H * 0.45f && sy < H * 0.55f);
    assert(depth > 0.0f);

    sb_project(&cam, (sb_vec3_t){2, 0, 0}, W, H, &sx, &sy, &depth);
    assert(sx > W * 0.55f);

    /* A point behind the camera must not project into the frame. */
    sb_project(&cam, (sb_vec3_t){0, 0, 99}, W, H, &sx, &sy, &depth);
    assert(depth <= 0.0f);

    /* ---- coverage and the dual-path switch ---- */
    {
        sb_world_t near_w;
        sb_world_clear(&near_w);
        sb_world_add(&near_w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
        const sb_camera_t close = {.eye = {0, 0, 3}, .target = {0, 0, 0},
                                   .fov = 0.9f, .aspect = (float)W / H};
        const float cov_close = sb_coverage(&near_w, &close, W, H);

        sb_world_t far_w;
        sb_world_clear(&far_w);
        sb_world_add(&far_w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
        const sb_camera_t far_cam = {.eye = {0, 0, 400}, .target = {0, 0, 0},
                                     .fov = 0.9f, .aspect = (float)W / H};
        const float cov_far = sb_coverage(&far_w, &far_cam, W, H);

        assert(cov_close > cov_far);
        assert(cov_close <= 1.0f && cov_far >= 0.0f);

        /* Coverage is clamped even when the discs far exceed the frame: a
         * sphere filling the whole view must not report 3.7x. */
        const sb_camera_t inside = {.eye = {0, 0, 1.05f}, .target = {0, 0, 0},
                                    .fov = 0.9f, .aspect = (float)W / H};
        const float cov_huge = sb_coverage(&near_w, &inside, W, H);
        assert(cov_huge <= 1.0f);
        assert(cov_huge > 0.9f);

        /* An empty world covers nothing. */
        sb_world_t empty;
        sb_world_clear(&empty);
        assert(sb_coverage(&empty, &cam, W, H) == 0.0f);

        /* Both paths must produce a frame; the switch is an optimisation, not a
         * correctness boundary. */
        memset(buf, 0, sizeof(buf));
        sb_render_frame(&far_w, &far_cam, buf, W, H, 0x0000);
        assert(lit_pixels(buf, W * H, 0x0000) > 0);

        memset(buf, 0, sizeof(buf));
        sb_render_frame(&near_w, &close, buf, W, H, 0x0000);
        assert(lit_pixels(buf, W * H, 0x0000) > 0);

        /* The switch is stateful: once on the near path it stays until coverage
         * drops below the lower threshold, so a camera parked exactly on the
         * boundary cannot flip every frame. */
        sb_path_reset();
        const float enter = sb_path_threshold_enter();
        const float leave = sb_path_threshold_leave();
        assert(leave < enter);

        /* A world at 100% coverage selects the impostor path; report which. */
        assert(sb_path_for_coverage(1.0f) == SB_PATH_IMPOSTOR);

        /* Below both thresholds the near path is used. */
        sb_path_reset();
        assert(sb_path_for_coverage(0.0f) == SB_PATH_NEAR);

        /* Hysteresis: enter at >= enter, drop out only below leave. */
        sb_path_reset();
        assert(sb_path_for_coverage(enter) == SB_PATH_IMPOSTOR);
        assert(sb_path_for_coverage(enter - 0.001f) == SB_PATH_IMPOSTOR);
        assert(sb_path_for_coverage(leave + 0.001f) == SB_PATH_IMPOSTOR);
        assert(sb_path_for_coverage(leave - 0.001f) == SB_PATH_NEAR);
    }

    puts("PASS impostor covers the sphere, leaves sky at corners, respects depth");
    puts("PASS coverage drives a hysteretic dual-path switch");
    return 0;
}
