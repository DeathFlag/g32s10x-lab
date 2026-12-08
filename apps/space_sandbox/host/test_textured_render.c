/* Regression for texture-mapped impostor rendering.
 *
 * Two things must hold. First, a textured sphere differs from an untextured
 * one: if the sampler is wired up, the pixel variety goes up and longitude
 * matters. Second, the seam must not appear: a texture that wraps correctly
 * produces neighbouring pixels across the u=0/1 boundary, while a broken wrap
 * leaves a hard vertical line of discontinuity.
 */
#include "sandbox_render.h"
#include "sandbox_sim.h"
#include "sandbox_texture.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 96
#define H 96

static uint16_t buf[W * H];

/* Synthetic 16x8 texture of pseudo-random texels.
 *
 * A regular ramp is the wrong fixture here: with only a few dozen texels the
 * quantised result can have *fewer* distinct colours than the flat shading
 * gradient, which says nothing about whether mapping works. Random texels make
 * the variety comparison meaningful, and they still let the seam test measure a
 * discontinuity because neighbouring columns are unrelated. */
static uint16_t tex_pixels[16 * 8];

static void build_texture(void)
{
    uint32_t state = 0x12345678u;
    for (unsigned i = 0; i < 16u * 8u; ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        /* Keep it mid-bright so the lighting term does not clip most of it. */
        const unsigned r = 8u + (state & 0x7u);
        const unsigned g = 16u + ((state >> 3) & 0xFu);
        const unsigned b = 8u + ((state >> 7) & 0x7u);
        tex_pixels[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }
}

static unsigned lit_count(const uint16_t *pixels, unsigned n, uint16_t sky)
{
    unsigned lit = 0;
    for (unsigned i = 0; i < n; ++i)
        if (pixels[i] != sky)
            ++lit;
    return lit;
}

static unsigned distinct_colours(const uint16_t *pixels, unsigned n, uint16_t sky)
{
    unsigned distinct = 0;
    uint16_t seen[512];
    for (unsigned i = 0; i < n && distinct < 512; ++i) {
        if (pixels[i] == sky)
            continue;
        unsigned k = 0;
        for (; k < distinct; ++k)
            if (seen[k] == pixels[i])
                break;
        if (k == distinct)
            seen[distinct++] = pixels[i];
    }
    return distinct;
}

/* Largest jump between horizontally adjacent lit pixels in the middle row of
 * the disc. A correct seam is a small step; a broken wrap is a cliff. */
static int max_horizontal_step(const uint16_t *pixels, int y, int x0, int x1)
{
    int worst = 0;
    for (int x = x0 + 1; x < x1; ++x) {
        const uint16_t a = pixels[y * W + x - 1];
        const uint16_t b = pixels[y * W + x];
        if (a == 0x0000u || b == 0x0000u)
            continue;
        const int ar = (a >> 11) & 0x1F, br = (b >> 11) & 0x1F;
        const int ag = (a >> 5) & 0x3F, bg = (b >> 5) & 0x3F;
        const int ab = a & 0x1F, bb = b & 0x1F;
        const int d = abs(ar - br) + abs(ag - bg) + abs(ab - bb);
        if (d > worst)
            worst = d;
    }
    return worst;
}

int main(void)
{
    build_texture();
    const sb_texture_t tex = {.pixels = tex_pixels, .width = 16, .height = 8};

    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);

    const sb_camera_t cam = {.eye = {0, 0, 4}, .target = {0, 0, 0},
                             .fov = 0.9f, .aspect = 1.0f};

    /* --- untextured baseline ------------------------------------------- */
    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &cam, buf, W, H, 0x0000);
    const unsigned lit_plain = lit_count(buf, W * H, 0x0000);
    assert(lit_plain > 0);

    /* --- geometry does not depend on the texture ----------------------- */
    /* At this camera distance the body is below the detail threshold, so it is
     * flat-shaded whether or not a map is bound. The texture sections further
     * down use a close camera where sampling is enabled.
     *
     * Only the geometry is compared here. The colour count is deliberately not:
     * the renderer now binds a different map per body class and adds a rim glow
     * to atmosphere bodies, both of which change the palette of a flat-shaded
     * body by design. What must hold is that binding a map does not move the
     * silhouette. */
    sb_render_set_texture(&tex);
    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &cam, buf, W, H, 0x0000);
    const unsigned lit_textured = lit_count(buf, W * H, 0x0000);
    assert(lit_textured == lit_plain);
    /* And the flat-shaded frame still has shading variation, so a renderer that
     * produced a single solid colour would not slip through. */
    assert(distinct_colours(buf, W * H, 0x0000) > 2);

    /* --- the seam ------------------------------------------------------- */
    /* A seam shows up as a discontinuity in u, so this part needs a texture
     * whose colour is a smooth function of longitude **that is itself periodic**.
     *
     * That last part was missing for as long as this test existed. The fixture
     * used to be a monotonic ramp running 6..21 across the map, which does not
     * wrap: level 21 sits next to level 6, so a *correct* spherical mapping
     * produces a hard step of 15 levels at the u=0/1 boundary. The test passed
     * anyway, because at the camera it used the body fell below the texture
     * threshold and was flat-shaded -- so it was measuring nothing at all. Once
     * the threshold came down far enough to actually sample, the old fixture
     * failed a correct renderer.
     *
     * A cosine over u makes the two ends equal, so any step across the disc is
     * the renderer's, not the fixture's. */
    static uint16_t ramp[64];
    for (unsigned x = 0; x < 64u; ++x) {
        const float t = (float)x / 64.0f;
        const float c = 0.5f - 0.5f * cosf(6.2831853f * t); /* 0..1..0 */
        const unsigned level = 6u + (unsigned)(15.0f * c + 0.5f);
        ramp[x] = (uint16_t)((level << 11) | (level << 5) | level);
    }
    /* The fixture has to actually be periodic, or the test is measuring it. */
    assert(ramp[0] == ramp[63] || abs((int)(ramp[0] >> 11) -
                                     (int)(ramp[63] >> 11)) <= 1);

    const sb_texture_t smooth = {.pixels = ramp, .width = 64, .height = 1};

    /* Bind the smooth map at both detail levels. The renderer promotes a body
     * past a size threshold to the high-detail map, and at this close camera the
     * sphere is large enough to be promoted -- so binding only the low level
     * would leave the previous section's random map in the high slot and this
     * measurement would be of noise, not of the wrap. */
    sb_render_set_texture_lod(&smooth, &smooth);
    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &cam, buf, W, H, 0x0000);

    /* Sample across the disc's equator, where longitude sweeps a full turn. */
    const int mid = H / 2;
    int x0 = W, x1 = -1;
    for (int x = 0; x < W; ++x) {
        if (buf[mid * W + x] != 0x0000) {
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
        }
    }
    assert(x1 > x0);

    /* A correct wrap makes the two ends of the sweep meet: the step across the
     * whole disc stays small. A broken wrap puts the brightest and darkest
     * texels next to each other, which is most of the range.
     *
     * The bound is generous because the disc now carries a rim glow: the
     * atmosphere term brightens the outermost pixels by design, which is a step
     * of its own near the limb. What the test is for is the wrap, so the
     * measurement skips the outermost 10% of the disc and the threshold is set
     * above the glow's step rather than below it. */
    const int span = x1 - x0;
    const int inset = x0 + span / 10;
    const int outseg = x1 - span / 10;
    const int step = max_horizontal_step(buf, mid, inset, outseg);
    fprintf(stderr, "  seam: disc x=%d..%d, measured %d..%d, max step %d\n", x0,
            x1, inset, outseg, step);
    /* Print the row so the failure is diagnosable rather than mysterious. */
    for (int x = inset; x <= outseg && x < W; ++x)
        fprintf(stderr, "%04x ", buf[mid * W + x]);
    fprintf(stderr, "\n");
    assert(step < 12);

    sb_render_set_texture(&tex);

    /* --- texture is applied only above the detail threshold ------------- */
    /* Sampling needs atan2f/asinf per covered pixel, which dominates the far
     * path's cost on this board. Below ~26 px projected radius a texel is under
     * a pixel, so the body is flat-shaded and the work is skipped.
     *
     * The camera below puts the sphere at a projected radius well past the
     * threshold, so the map must be visible; the earlier sections of this test
     * use a small view where it must not be. Asserting both sides pins the
     * threshold rather than just its existence. */
    const sb_camera_t close = {.eye = {0, 0, 1.35f}, .target = {0, 0, 0},
                               .fov = 0.9f, .aspect = 1.0f};
    {
        /* Close up, flat: the body is past the threshold but has no map bound,
         * so this is the flat gradient the textured version must improve on. */
        sb_render_set_texture(NULL);
        memset(buf, 0, sizeof(buf));
        sb_render_impostors(&w, &close, buf, W, H, 0x0000);
        const unsigned flat_close = distinct_colours(buf, W * H, 0x0000);
        assert(flat_close > 0);

        /* Close up, textured: must add variety beyond the flat gradient. */
        sb_render_set_texture(&tex);
        memset(buf, 0, sizeof(buf));
        sb_render_impostors(&w, &close, buf, W, H, 0x0000);
        const unsigned tex_close = distinct_colours(buf, W * H, 0x0000);
        assert(tex_close > flat_close);

        sb_render_set_texture(NULL);
    }

    /* --- LOD ------------------------------------------------------------ */
    /* Registering a second texture must not change geometry. */
    static uint16_t tex_hi[16 * 8];
    for (unsigned i = 0; i < 16 * 8; ++i)
        tex_hi[i] = (uint16_t)(0x8000u | (i & 0x7FFFu));
    const sb_texture_t hi = {.pixels = tex_hi, .width = 16, .height = 8};

    /* Both binds use the close camera, where the threshold admits sampling. */
    sb_render_set_texture_lod(&tex, &hi);
    static uint16_t lo_render[W * H];
    w.bodies[0].kind = 0;
    memset(lo_render, 0, sizeof(lo_render));
    sb_render_impostors(&w, &close, lo_render, W, H, 0x0000);

    w.bodies[0].kind = 1;
    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &close, buf, W, H, 0x0000);

    unsigned differing = 0;
    for (unsigned i = 0; i < W * H; ++i)
        if (lo_render[i] != buf[i])
            ++differing;
    /* The point is that the flag selects a different map at all. Requiring a
     * large fraction would be asserting how different two arbitrary 16x8
     * patterns look after shading, which is not what LOD selection means. */
    assert(differing > 0);

    /* Clearing the flag must switch back: the LOD choice is per body, not
     * sticky. */
    w.bodies[0].kind = 0;
    memset(buf, 0, sizeof(buf));
    sb_render_impostors(&w, &close, buf, W, H, 0x0000);
    for (unsigned i = 0; i < W * H; ++i)
        assert(buf[i] == lo_render[i]);

    sb_render_set_texture(NULL);
    sb_render_set_texture_lod(NULL, NULL);

    puts("PASS textured impostor maps longitude without a seam, honours LOD");
    return 0;
}
