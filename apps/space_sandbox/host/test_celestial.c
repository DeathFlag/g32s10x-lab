#include "sandbox_raster.h"
#include "sandbox_sparks.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { SIZE = 160 };
static const uint16_t sky = 0x0842u;
static uint16_t frame[SIZE * SIZE], other[SIZE * SIZE];
static const sb_viewport_t vp = {.w = SIZE, .h = SIZE};

static int body(sb_world_t *w, sb_body_type_t type, sb_vec3_t pos, float mass, float radius)
{
    const int i = sb_world_add(w, pos, (sb_vec3_t){0}, mass);
    assert(i >= 0);
    w->bodies[i].type = type;
    w->bodies[i].radius = radius;
    return i;
}

static unsigned brightness(uint16_t c)
{
    return 2u * (c >> 11) + ((c >> 5) & 63u) + 2u * (c & 31u);
}

static void test_star_direction(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    body(&w, SB_TYPE_EARTH, (sb_vec3_t){0}, 1.0f, 1.0f);
    body(&w, SB_TYPE_STAR, (sb_vec3_t){8, 0, 0}, 10.0f, .3f);
    const sb_camera_t cam = {.eye = {0, 0, 4}, .target = {0}, .fov = .95f, .aspect = 1};
    sb_render_impostors_view(&w, &cam, frame, SIZE, &vp, sky);
    const unsigned l = SIZE * 80 + 57, r = SIZE * 80 + 103;
    assert(brightness(frame[r]) > brightness(frame[l]) + 15u);
    w.bodies[1].pos.x = -8;
    sb_render_impostors_view(&w, &cam, frame, SIZE, &vp, sky);
    assert(brightness(frame[l]) > brightness(frame[r]) + 15u);
    puts("PASS moving a real star reverses day and night");
}

static void test_effects(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    body(&w, SB_TYPE_RINGED, (sb_vec3_t){0}, 2.0f, 1.0f);
    body(&w, SB_TYPE_STAR, (sb_vec3_t){9, 3, 0}, 10.0f, .3f);
    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0}, 0, .24f, 6.6f, &vp);
    sb_view_t view;
    sb_view_build(&cam, &view);
    sb_clear_view(frame, SIZE, &vp, sky);
    sb_clear_view(other, SIZE, &vp, sky);
    sb_render_effects(&w, &view, frame, SIZE, &vp, 1);
    w.bodies[1].pos.x = -9;
    sb_render_effects(&w, &view, other, SIZE, &vp, 1);
    const unsigned center = SIZE * (SIZE / 2) + SIZE / 2;
    assert(frame[center] == sky);
    unsigned changed = 0, inside = 0, outside = 0;
    for (unsigned y = 0; y < SIZE; ++y) {
        for (unsigned x = 0; x < SIZE; ++x) {
            const int dx = (int)x - SIZE / 2, dy = (int)y - SIZE / 2;
            const unsigned at = SIZE * y + x;
            if (frame[at] != other[at])
                ++changed;
            if (frame[at] != sky) {
                assert((frame[at] & 31u) <= (frame[at] >> 11) + 1u);
                if (dx * dx + dy * dy < 21 * 21) ++inside;
                if (dx * dx + dy * dy > 28 * 28) ++outside;
            }
        }
    }
    assert(changed > 30u && inside > 10u && outside > 280u);
    w.count = 1;
    w.bodies[0].type = SB_TYPE_BLACKHOLE;
    sb_render_impostors_view(&w, &cam, frame, SIZE, &vp, sky);
    assert(frame[center] == 0);
    assert(brightness(frame[center - 27u * SIZE]) > brightness(sky) + 20u);
    w.bodies[0].type = SB_TYPE_STAR;
    sb_render_impostors_view(&w, &cam, frame, SIZE, &vp, sky);
    assert(brightness(frame[center]) > brightness(sky) + 50u);
    assert(brightness(frame[center - 34u * SIZE]) > brightness(sky));
    puts("PASS emitting star, ring depth and shadow, black horizon and lens light");
}

static void test_scaled_corona(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    const int i = body(&w, SB_TYPE_STAR, (sb_vec3_t){0}, 22.0f, .50f);
    sb_body_t *star = &w.bodies[i];
    star->spectrum = SB_SPECTRUM_GOLD;
    star->display_radius_pct = 220u;

    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0}, 0, 0, 6.6f, &vp);
    sb_view_t view;
    sb_view_build(&cam, &view);
    sb_clear_view(frame, SIZE, &vp, sky);
    sb_render_effects(&w, &view, frame, SIZE, &vp, 1);

    /* A star with the same visible radius should produce the same halo. */
    star->radius = sb_body_render_radius(star);
    star->display_radius_pct = 0u;
    sb_clear_view(other, SIZE, &vp, sky);
    sb_render_effects(&w, &view, other, SIZE, &vp, 1);
    const unsigned halo_pixel = SIZE * (SIZE / 2) + SIZE / 2 + 42u;
    assert(other[halo_pixel] != sky);
    assert(memcmp(frame, other, sizeof(frame)) == 0);
    puts("PASS reduced collision radius leaves the full stellar corona visible");
}

static void test_tidal_shape(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    body(&w, SB_TYPE_MARS, (sb_vec3_t){0}, .03f, .19f);
    body(&w, SB_TYPE_BLACKHOLE, (sb_vec3_t){1.48f, 0, 0}, 14.0f, .68f);
    const sb_camera_t cam = {.eye = {0, 0, 4}, .target = {0}, .fov = .95f, .aspect = 1};
    sb_view_t v;
    sb_view_build(&cam, &v);
    const sb_material_t m = sb_material(&w, 0, &v);
    assert(m.tide_reach > 1.25f && m.tide_xx < .8f && m.tide_yy > 1.25f);
    assert(fabsf(m.tide_xx * m.tide_yy - m.tide_xy * m.tide_xy - 1.0f) < 1e-5f);
    w.bodies[1].pos.x = 12.0f;
    assert(sb_material(&w, 0, &v).tide_reach == 0.0f);
    puts("PASS the tidal ellipse tracks the black hole and fades with distance");
}

static void test_presets_and_heat(void)
{
    sb_world_t w;
    sb_rng_t rng = {20261207u};
    sb_build_preset(&w, &rng, SB_PRESET_SOLAR);
    assert(w.count == 7u && sb_body_type(&w.bodies[0]) == SB_TYPE_STAR);
    for (unsigned i = 0; i < 8000u; ++i) {
        sb_step(&w, .004f, .01f);
        assert(sb_resolve_collisions(&w) == 0);
    }
    const sb_vec3_t moon = w.bodies[2].pos, earth = w.bodies[1].pos;
    const float dx = moon.x - earth.x, dy = moon.y - earth.y, dz = moon.z - earth.z;
    assert(dx * dx + dy * dy + dz * dz < 1.2f);

    rng.state = 20261207u;
    sb_build_preset(&w, &rng, SB_PRESET_IMPACT);
    const uint32_t impactor = w.bodies[1].id;
    unsigned step = 0;
    for (; step < 510u; ++step) {
        sb_step(&w, .004f, .01f);
        sb_resolve_collisions(&w);
        if (w.impact.survivor_mass > .5f)
            break;
    }
    const int at = sb_find_body(&w, impactor);
    assert(step >= 235u && step <= 500u && at >= 0 && w.bodies[at].heat > .55f);
    assert(w.impact.continuous && w.impact.contact_started && w.impact.impactor_id == impactor);
    assert(fabsf(sb_dot3(w.impact.normal, w.impact.normal) - 1.0f) < 1e-5f);
    assert(fabsf(sb_dot3(w.impact.normal, w.impact.ejecta)) < 1e-4f);
    sb_sparks_t sparks;
    sb_sparks_clear(&sparks);
    sb_sparks_impact(&sparks, &rng, &w.impact);
    assert(sparks.live >= 6u);
    const float heat = w.bodies[at].heat;
    /* Isolate the heated core from its former contact surface for cooling. */
    w.bodies[0] = w.bodies[at];
    w.count = 1u;
    for (unsigned i = 0; i < 250u; ++i)
        sb_step(&w, .004f, .01f);
    assert(fabsf(w.bodies[0].heat / heat - expf(-1.0f / .88f)) < .005f);
    puts("PASS stable solar orbits, opening contact, ejecta cone and exponential cooling");
}

int main(void)
{
    test_star_direction();
    test_effects();
    test_scaled_corona();
    test_tidal_shape();
    test_presets_and_heat();

    sb_world_t binary;
    sb_rng_t rng = {20261207u};
    sb_build_preset(&binary, &rng, SB_PRESET_BINARY);
    float closest[2] = {1000.0f, 1000.0f};
    for (unsigned i = 0; i < 4000u; ++i) {
        sb_step(&binary, .004f, .01f);
        assert(sb_resolve_collisions(&binary) == 0u);
        assert(sb_resolve_tides(&binary, .004f) == 0u);
        for (unsigned j = 0; j < 2; ++j) {
            const sb_vec3_t a = binary.bodies[2].pos, b = binary.bodies[j].pos;
            const sb_vec3_t r = {a.x - b.x, a.y - b.y, a.z - b.z};
            closest[j] = fminf(closest[j], sb_dot3(r, r));
        }
    }
    assert(closest[0] < 8.0f && closest[1] < 8.0f);
    puts("PASS binary planet passes both stars without merging in the opening orbits");
    return 0;
}
