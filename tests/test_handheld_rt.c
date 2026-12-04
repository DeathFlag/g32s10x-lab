#include "ui/themes/handheld_rt/rt_core.h"
#include "ui/themes/handheld_rt/rt_scene.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void write_ppm(const char *path, int w, int h, const float *accum, uint32_t spp)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    float inv = 1.0f / (float)spp;
    int plane = w * h;
    for (int i = 0; i < plane; i++) {
        uint8_t rgb[3];
        rt_tonemap_pixel_rgb8(accum[i] * inv,
                              accum[i + plane] * inv,
                              accum[i + plane * 2] * inv,
                              rgb);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void test_geometry_edge_cases(void)
{
    rt_vec3_t c = {0.0f, 0.0f, 0.0f};
    float t = -1.0f;

    /* 1. Sphere outside hit */
    assert(rt_intersect_sphere((rt_vec3_t){0, 0, 5}, (rt_vec3_t){0, 0, -1}, c, 1.0f, 1e-4f, 100.0f, &t));
    assert(fabsf(t - 4.0f) < 1e-5f);

    /* 2. Sphere inside exit */
    assert(rt_intersect_sphere((rt_vec3_t){0, 0, 0}, (rt_vec3_t){0, 0, -1}, c, 1.0f, 1e-4f, 100.0f, &t));
    assert(fabsf(t - 1.0f) < 1e-5f);

    /* 3. Sphere tangent */
    assert(rt_intersect_sphere((rt_vec3_t){1.0f, 0, 5}, (rt_vec3_t){0, 0, -1}, c, 1.0f, 1e-4f, 100.0f, &t));
    assert(fabsf(t - 5.0f) < 1e-4f);

    /* 4. Sphere behind ray */
    assert(!rt_intersect_sphere((rt_vec3_t){0, 0, 5}, (rt_vec3_t){0, 0, 1}, c, 1.0f, 1e-4f, 100.0f, &t));

    /* 5. Plane near-parallel */
    assert(!rt_intersect_plane_y((rt_vec3_t){0, 1.0f, 0}, (rt_vec3_t){1, 1e-8f, 0}, 0.0f, 1e-4f, 100.0f, &t));
    assert(!rt_intersect_plane_y((rt_vec3_t){0, 1.0f, 0}, (rt_vec3_t){1, 0.0f, 0}, 0.0f, 1e-4f, 100.0f, &t));
    assert(rt_intersect_plane_y((rt_vec3_t){0, 2.0f, 0}, (rt_vec3_t){0, -1.0f, 0}, 0.0f, 1e-4f, 100.0f, &t));
    assert(fabsf(t - 2.0f) < 1e-5f);

    /* 6. Non-finite & degenerate inputs */
    assert(!rt_intersect_sphere((rt_vec3_t){NAN, 0, 5}, (rt_vec3_t){0, 0, -1}, c, 1.0f, 1e-4f, 100.0f, &t));
    assert(!rt_intersect_sphere((rt_vec3_t){0, 0, 5}, (rt_vec3_t){0, INFINITY, -1}, c, 1.0f, 1e-4f, 100.0f, &t));
    assert(!rt_intersect_sphere((rt_vec3_t){0, 0, 5}, (rt_vec3_t){0, 0, 0}, c, 1.0f, 1e-4f, 100.0f, &t));
    assert(!rt_intersect_plane_y((rt_vec3_t){0, NAN, 0}, (rt_vec3_t){0, -1, 0}, 0.0f, 1e-4f, 100.0f, &t));

    /* 7. Occluder behind light must NOT block shadow ray */
    rt_scene_t sc;
    rt_scene_init_reference(&sc);
    rt_prepared_scene_t ps;
    rt_scene_prepare(&sc, 96, 72, &ps);
    /* Ray from (0.48, 0.65, 2.0) toward (0.48, 0.65, 1.5): warm sphere is at z=0 (t=1.35..2.65),
     * light is at t=0.5 -> must NOT be occluded! */
    assert(!rt_occluded_any(&ps, (rt_vec3_t){0.48f, 0.65f, 2.0f}, (rt_vec3_t){0, 0, -1}, 1e-3f, 0.5f));
    /* Same ray with light at t=3.0 -> warm sphere IS between origin and light -> MUST be occluded! */
    assert(rt_occluded_any(&ps, (rt_vec3_t){0.48f, 0.65f, 2.0f}, (rt_vec3_t){0, 0, -1}, 1e-3f, 3.0f));

    /* 8. Self-intersection check: ray launched from sphere surface with normal offset must not hit itself */
    rt_vec3_t sp_top = {sc.spheres[1].center.x, sc.spheres[1].center.y + sc.spheres[1].radius, sc.spheres[1].center.z};
    rt_vec3_t n_up = {0, 1, 0};
    rt_vec3_t offset_orig = {sp_top.x + n_up.x * 1.2e-3f, sp_top.y + n_up.y * 1.2e-3f, sp_top.z + n_up.z * 1.2e-3f};
    assert(!rt_occluded_any(&ps, offset_orig, n_up, 1e-3f, 10.0f));

    /* 9. Inside-sphere normal orientation check */
    rt_hit_t hit;
    assert(rt_intersect_closest(&ps, sc.spheres[1].center, (rt_vec3_t){1, 0, 0}, 1e-4f, 10.0f, false, &hit));
    assert(hit.kind == RT_HIT_SPHERE && hit.sphere_idx == 1);
    assert(hit.normal.x < -0.99f); /* must point inward opposing (+1,0,0) */

    puts("PASS: geometry edge cases (outside/inside/tangent/behind/parallel/behind-light/self-hit/NaN)");
}

static void test_default_scene_and_reflection(void)
{
    rt_scene_t sc;
    rt_scene_init_reference(&sc);
    rt_vec3_t cp = rt_camera_position(&sc.cam);
    assert(fabsf(cp.x - 1.60f) < 1e-4f);
    assert(fabsf(cp.y - 1.95f) < 1e-4f);
    assert(fabsf(cp.z - 4.90f) < 1e-4f);

    rt_prepared_scene_t ps;
    rt_scene_prepare(&sc, 96, 72, &ps);

    rt_ray_counts_t counts = {0};
    float *acc_full = calloc(96 * 72 * 3, sizeof(float));
    uint16_t *rgb_full = calloc(96 * 72, sizeof(uint16_t));
    assert(acc_full && rgb_full);

    rt_tile_job_t job = {
        .x0 = 0, .y0 = 0, .x1 = 96, .y1 = 72,
        .sample_idx = 0, .total_samples = 1,
        .area_light_sample = false, .subpixel_jitter = false,
        .use_aie = false, .write_rgb565 = true, .fuse_preview_rgb565 = false
    };
    rt_render_tile(&ps, &job, acc_full, rgb_full, &counts, NULL, NULL, NULL);

    printf("Default 96x72: primary=%u shadow=%u reflect=%u mirror_hits_warm=%u\n",
           counts.primary_rays, counts.shadow_rays, counts.reflect_rays, counts.mirror_hits_warm);
    assert(counts.primary_rays == 96U * 72U);
    assert(counts.reflect_rays > 100U);
    assert(counts.mirror_hits_warm == 42U); /* Plan geometry checkpoint! */

    /* Verify every output pixel is finite */
    for (int i = 0; i < 96 * 72 * 3; i++) {
        assert(isfinite(acc_full[i]) && acc_full[i] >= 0.0f);
    }

    /* Remove warm sphere and verify mirror reflection pixels change significantly */
    rt_scene_t sc_no_warm = sc;
    sc_no_warm.spheres[1].enabled = false;
    rt_prepared_scene_t ps_no_warm;
    rt_scene_prepare(&sc_no_warm, 96, 72, &ps_no_warm);
    rt_ray_counts_t counts2 = {0};
    float *acc_nw = calloc(96 * 72 * 3, sizeof(float));
    uint16_t *rgb_nw = calloc(96 * 72, sizeof(uint16_t));
    rt_render_tile(&ps_no_warm, &job, acc_nw, rgb_nw, &counts2, NULL, NULL, NULL);
    assert(counts2.mirror_hits_warm == 0U);

    /* Count pixels inside mirror sphere silhouette (x < 48) where red channel dropped */
    int warm_refl_changed = 0;
    for (int y = 0; y < 72; y++) {
        for (int x = 0; x < 48; x++) {
            int idx = y * 96 + x;
            float dr = acc_full[idx] - acc_nw[idx];
            if (dr > 0.08f) {
                warm_refl_changed++;
            }
        }
    }
    printf("Mirror warm-reflection pixels removed when warm sphere disabled: %d\n", warm_refl_changed);
    assert(warm_refl_changed >= 20);

    /* Orbit camera and confirm mirror reflection count/view changes */
    rt_scene_t sc_rot = sc;
    rt_scene_orbit_camera(&sc_rot, 0.5f, 0.0f);
    rt_prepared_scene_t ps_rot;
    rt_scene_prepare(&sc_rot, 96, 72, &ps_rot);
    rt_ray_counts_t counts_rot = {0};
    rt_render_tile(&ps_rot, &job, acc_nw, rgb_nw, &counts_rot, NULL, NULL, NULL);
    int diff_pixels = 0;
    for (int i = 0; i < 96 * 72; i++) {
        if (rgb_full[i] != rgb_nw[i]) diff_pixels++;
    }
    assert(diff_pixels > 1000);

    free(acc_full); free(rgb_full); free(acc_nw); free(rgb_nw);
    puts("PASS: default scene 42-pixel mirror->warm reflection checkpoint & dynamic reflection");
}

static void test_soft_shadow_and_determinism(const char *ppm_dir)
{
    rt_scene_t sc_small, sc_large, sc_no_occ;
    rt_scene_init_reference(&sc_small);
    rt_scene_set_light_size(&sc_small, 0.18f);

    sc_large = sc_small;
    rt_scene_set_light_size(&sc_large, 1.50f);

    sc_no_occ = sc_small;
    sc_no_occ.spheres[0].enabled = false;
    sc_no_occ.spheres[1].enabled = false;

    const int W = 160, H = 120;
    rt_prepared_scene_t ps_s, ps_l, ps_n;
    rt_scene_prepare(&sc_small, W, H, &ps_s);
    rt_scene_prepare(&sc_large, W, H, &ps_l);
    rt_scene_prepare(&sc_no_occ, W, H, &ps_n);

    float *acc_s = calloc((size_t)W * H * 3, sizeof(float));
    float *acc_l = calloc((size_t)W * H * 3, sizeof(float));
    float *acc_n = calloc((size_t)W * H * 3, sizeof(float));
    uint16_t *rgb_s = calloc((size_t)W * H, sizeof(uint16_t));
    uint16_t *rgb_l = calloc((size_t)W * H, sizeof(uint16_t));
    uint16_t *rgb_tile8 = calloc((size_t)W * H, sizeof(uint16_t));
    float *acc_tile8 = calloc((size_t)W * H * 3, sizeof(float));
    assert(acc_s && acc_l && acc_n && rgb_s && rgb_l && rgb_tile8 && acc_tile8);

    rt_ray_counts_t cs = {0}, cl = {0}, cn = {0}, ct8 = {0};

    /* Render 16 spp with 16x16 tiles vs 8x8 tiles and verify bit-exact equality! */
    for (uint32_t spp = 0; spp < 16U; spp++) {
        for (int ty = 0; ty < H; ty += 16) {
            for (int tx = 0; tx < W; tx += 16) {
                rt_tile_job_t j = {
                    .x0 = tx, .y0 = ty,
                    .x1 = (tx + 16 < W) ? tx + 16 : W,
                    .y1 = (ty + 16 < H) ? ty + 16 : H,
                    .sample_idx = spp, .total_samples = spp + 1U,
                    .area_light_sample = true, .subpixel_jitter = true,
                    .use_aie = false, .write_rgb565 = (spp == 15U),
                    .fuse_preview_rgb565 = false
                };
                rt_render_tile(&ps_s, &j, acc_s, rgb_s, &cs, NULL, NULL, NULL);
                rt_render_tile(&ps_l, &j, acc_l, rgb_l, &cl, NULL, NULL, NULL);
                if (spp == 0U) {
                    rt_render_tile(&ps_n, &j, acc_n, NULL, &cn, NULL, NULL, NULL);
                }
            }
        }
        /* Also render default scene in 8x8 tiles */
        for (int ty = 0; ty < H; ty += 8) {
            for (int tx = 0; tx < W; tx += 8) {
                rt_tile_job_t j8 = {
                    .x0 = tx, .y0 = ty,
                    .x1 = (tx + 8 < W) ? tx + 8 : W,
                    .y1 = (ty + 8 < H) ? ty + 8 : H,
                    .sample_idx = spp, .total_samples = spp + 1U,
                    .area_light_sample = true, .subpixel_jitter = true,
                    .use_aie = false, .write_rgb565 = (spp == 15U),
                    .fuse_preview_rgb565 = false
                };
                rt_render_tile(&ps_s, &j8, acc_tile8, rgb_tile8, &ct8, NULL, NULL, NULL);
            }
        }

        if (ppm_dir && (spp == 0U || spp == 3U || spp == 15U)) {
            char path[256];
            snprintf(path, sizeof(path), "%s/rt_large_%uspp.ppm", ppm_dir, spp + 1U);
            write_ppm(path, W, H, acc_l, spp + 1U);
            snprintf(path, sizeof(path), "%s/rt_small_%uspp.ppm", ppm_dir, spp + 1U);
            write_ppm(path, W, H, acc_s, spp + 1U);
        }
    }

    /* Bit-exact tile-size invariance */
    assert(memcmp(rgb_s, rgb_tile8, (size_t)W * H * sizeof(uint16_t)) == 0);
    assert(cs.primary_rays == 160U * 120U * 16U);

    /* Measure floor penumbra (partial shadow pixels with luminance between 15% and 85% of unoccluded floor) */
    int penumbra_small = 0, penumbra_large = 0, dark_shadow_small = 0;
    int plane = W * H;
    for (int y = H / 2; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int idx = y * W + x;
            float lit = acc_n[idx + plane];
            if (lit < 0.15f) continue;
            float rs = (acc_s[idx + plane] / 16.0f) / lit;
            float rl = (acc_l[idx + plane] / 16.0f) / lit;
            if (rs < 0.45f) dark_shadow_small++;
            if (rs > 0.25f && rs < 0.85f) penumbra_small++;
            if (rl > 0.25f && rl < 0.85f) penumbra_large++;
        }
    }
    printf("Shadow check (160x120 16spp): dark_small=%d penumbra_small=%d penumbra_large=%d\n",
           dark_shadow_small, penumbra_small, penumbra_large);
    assert(dark_shadow_small > 200);
    assert(penumbra_large > penumbra_small);

    /* Confirm fused preview matches non-fused 1 spp bit-for-bit */
    uint16_t *rgb_fused = calloc((size_t)W * H, sizeof(uint16_t));
    uint16_t *rgb_unfused = calloc((size_t)W * H, sizeof(uint16_t));
    rt_tile_job_t jf = {0, 0, W, H, 0, 1, false, false, false, true, true};
    rt_tile_job_t ju = {0, 0, W, H, 0, 1, false, false, false, true, false};
    rt_ray_counts_t cf = {0}, cu = {0};
    rt_render_tile(&ps_s, &jf, NULL, rgb_fused, &cf, NULL, NULL, NULL);
    rt_render_tile(&ps_s, &ju, acc_tile8, rgb_unfused, &cu, NULL, NULL, NULL);
    assert(memcmp(rgb_fused, rgb_unfused, (size_t)W * H * sizeof(uint16_t)) == 0);

    free(acc_s); free(acc_l); free(acc_n);
    free(rgb_s); free(rgb_l); free(rgb_tile8); free(acc_tile8);
    free(rgb_fused); free(rgb_unfused);
    puts("PASS: soft shadow penumbra growth, tile-size determinism, fused 1spp parity");
}

static void test_studio_and_display(void)
{
    rt_scene_t scene;
    rt_scene_init_default(&scene);
    rt_prepared_scene_t ps;
    rt_scene_prepare(&scene, 96, 170, &ps);
    rt_ray_counts_t count = {0};
    for (int y = 0; y < ps.height; ++y)
        for (int x = 0; x < ps.width; ++x)
            rt_trace_primary_scalar(&ps, x, y, 0, false, false, &count);
    assert(scene.studio && count.mirror_hits_warm > 100 && count.reflect_rays > 1200);
    printf("Studio 96x170: mirror=%u orange_in_mirror=%u\n", count.reflect_rays, count.mirror_hits_warm);

    /* One source pixel covers several physical pixels. Its quantized colors
     * must alternate at screen frequency even across repeated source rows. */
    float rgb[] = {0.12f, 0.18f, 0.23f};
    uint16_t phases[RT_PANEL_PHASES], out[8 * 7] = {0};
    rt_tile_job_t job = {.x1=1, .y1=1, .total_samples=1};
    rt_pack_fine_tile(rgb, phases, 1, 1, &job);
    assert(phases[0] != phases[2]);
    rt_upscale_fine_rgb565(phases, 1, 1, out, 8, 1, 1, 6, 5, 100);
    for (int y = 1; y <= 5; ++y)
        for (int x = 1; x <= 6; ++x)
            assert(out[y*8+x] == phases[(y%2)*2 + x%2]);

    /* The native 4:1, 3:1, 5:2, 5:1 and 6:1 paths must reproduce the generic source
     * indices and screen dither phases, including row reuse and an odd y. */
    const int dst_widths[] = {16, 12, 10, 20, 24};
    enum { SRC_W = 4, SRC_H = 3, STRIDE = 28, DST_H = 11 };
    _Alignas(uint32_t) uint16_t native_src[RT_PANEL_PHASES * SRC_W * SRC_H];
    for (unsigned i = 0; i < sizeof(native_src) / sizeof(native_src[0]); ++i)
        native_src[i] = (uint16_t)((i * 29327U) ^ (i >> 1));
    for (unsigned scale = 0; scale < sizeof(dst_widths) / sizeof(dst_widths[0]); ++scale) {
        _Alignas(uint32_t) uint16_t native_out[STRIDE * (DST_H + 2)] = {0};
        int dw = dst_widths[scale];
        rt_upscale_fine_rgb565(native_src, SRC_W, SRC_H, native_out, STRIDE,
                               2, 1, dw, DST_H, 100);
        for (int y = 0; y < DST_H; ++y) {
            int sy = y * SRC_H / DST_H;
            for (int x = 0; x < dw; ++x) {
                int sx = x * SRC_W / dw;
                int yp = (y + 1) & 1;
                int xp = x & 1;
                assert(native_out[(y + 1) * STRIDE + x + 2] ==
                       native_src[(yp * SRC_W * SRC_H + sy * SRC_W + sx) * 2 + xp]);
            }
            assert(native_out[(y + 1) * STRIDE + 1] == 0U);
            assert(native_out[(y + 1) * STRIDE + dw + 2] == 0U);
        }
    }

    /* At grazing incidence one pixel covers many checks along the floor.
     * Moving the camera half a period must then leave the mean unchanged. */
    rt_scene_init_reference(&scene);
    scene.spheres[0].enabled = scene.spheres[1].enabled = scene.light.visible = false;
    scene.light.power = 0.0f;
    rt_scene_prepare(&scene, 1, 1, &ps);
    ps.cam_pos = (rt_vec3_t){0.22f, 2.0f, 0.26f};
    ps.cam_minus_floor_y = 2.0f;
    ps.ray_tl = (rt_vec3_t){0.0f, -0.10f, 1.0f};
    ps.ray_du = ps.ray_dv = (rt_vec3_t){0};
    for (int far = 0; far <= 1; ++far) {
        ps.pixel_angle = far ? 0.12f : 0.00001f;
        ps.cam_pos.x = 0.22f;
        rt_vec3_t a = rt_trace_primary_scalar(&ps, 0, 0, 0, false, false, &count);
        ps.cam_pos.x += scene.floor_tile_size;
        rt_vec3_t b = rt_trace_primary_scalar(&ps, 0, 0, 0, false, false, &count);
        if (far) assert(fabsf(a.x-b.x) < 0.0001f);
        else assert(fabsf(a.x-b.x) > 0.03f);
    }
    puts("PASS: studio framing, panel-anchored RGB565 and checker footprint");
}

/* Compare actual panel pixels from the previous default preview, motion, and the
 * 16-sample still for exactly the same camera. No external images or goldens. */
static void render_panel(const rt_scene_t *scene, int w, int h, int samples, bool motion,
                         uint16_t *panel)
{
    int n = w*h;
    rt_prepared_scene_t ps;
    rt_scene_prepare(scene,w,h,&ps);
    ps.motion = motion;
    rt_floor_cache_t *cache = motion ? malloc(sizeof(*cache)) : NULL;
    if (motion) { assert(cache); rt_prepare_floor_cache(&ps,cache); ps.floor_cache = cache; }
    bool preview = samples == 1;
    uint16_t *src = calloc((size_t)n * RT_PANEL_PHASES,sizeof(*src));
    float *acc = preview ? NULL : calloc((size_t)n * 3,sizeof(*acc));
    assert(src && (preview || acc));
    rt_ray_counts_t c = {0};
    for (int k = 0; k < samples; ++k) {
        rt_tile_job_t j = {0,0,w,h,(uint32_t)k,(uint32_t)k+1,!preview,!preview,false,preview,preview};
        rt_render_tile(&ps,&j,acc,src,&c,NULL,NULL,NULL);
        if (motion) rt_antialias_motion(&ps,&j,src,&c);
        if (!preview && k+1 == samples) rt_pack_fine_tile(acc,src,w,h,&j);
    }
    if (motion || !preview) rt_upscale_fine_rgb565(src,w,h,panel,480,0,0,480,854,100);
    else rt_upscale_rgb565(src,w,h,panel,480,0,0,480,854,100);
    free(acc); free(src); free(cache);
}

static int color_distance(uint16_t a, uint16_t b)
{
    return abs((a>>11)-(b>>11))*8 + abs(((a>>5)&63)-((b>>5)&63))*4 + abs((a&31)-(b&31))*8;
}

static void test_drag_quality(void)
{
    int n = 480*854;
    uint16_t *old=malloc(n*sizeof(*old)), *motion=malloc(n*sizeof(*motion)), *ref=malloc(n*sizeof(*ref));
    assert(old && motion && ref);
    rt_scene_t sc;
    for (int pose=0; pose<6; ++pose) {
        if (pose < 3) rt_scene_init_default(&sc);
        else rt_scene_init_reference(&sc);
        rt_scene_orbit_camera(&sc,(pose%3-1)*0.42f,(pose%3-1)*0.09f);
        if (pose%3==2) rt_scene_move_light(&sc,0.72f,-0.48f);
        render_panel(&sc,96,170,1,false,old);
        render_panel(&sc,160,284,1,true,motion);
        render_panel(&sc,160,284,16,false,ref);
        long long prior=0, current=0, edge_old=0, edge_motion=0; int edges=0;
        for (int y=1; y<853; ++y) for (int x=1; x<479; ++x) {
            int k=y*480+x;
            int a=color_distance(old[k],ref[k]), b=color_distance(motion[k],ref[k]);
            prior+=a; current+=b;
            if (color_distance(ref[k-1],ref[k+1])+color_distance(ref[k-480],ref[k+480]) > 95) {
                edge_old+=a; edge_motion+=b; ++edges;
            }
        }
        printf("Drag pose %d: RGB MAE %.3f -> %.3f; edge MAE %.3f -> %.3f\n",pose,
               prior/(3.*478*852),current/(3.*478*852),edge_old/(3.*edges),edge_motion/(3.*edges));
        assert(edges>50 && current < prior && edge_motion < edge_old);
    }
    free(old); free(motion); free(ref);
}

static void test_ball_play(void)
{
    rt_scene_t scene;
    rt_play_t p;
    rt_scene_init_default(&scene);
    rt_play_init(&p);
    assert(rt_scene_ball_count(&scene) == 2);
    for (int n=2; n<RT_MAX_SPHERES; ++n) assert(rt_play_add(&scene,&p,NULL) == n);
    assert(rt_play_add(&scene,&p,NULL) < 0);
    rt_scene_t other = scene;
    rt_play_t q = p;
    for (int i=0; i<400; ++i) {
        rt_play_advance(&scene,&p,8333);
        rt_play_advance(&scene,&p,8333);
        rt_play_advance(&other,&q,16666);
    }
    for (int i=0; i<RT_MAX_SPHERES; ++i) {
        rt_sphere_t b = scene.spheres[i];
        assert(memcmp(&b.center,&other.spheres[i].center,sizeof(b.center)) == 0);
        assert(b.center.y >= scene.floor_y+b.radius-0.0001f);
    }
    rt_scene_init_default(&scene);
    rt_play_init(&p);
    scene.spheres[0].radius = scene.spheres[1].radius = 0.65f;
    scene.spheres[0].center = (rt_vec3_t){-1.1f,0.65f,0};
    scene.spheres[1].center = (rt_vec3_t){1.1f,0.65f,0};
    p.awake = true;
    p.velocity[0].x = 2.5f;
    p.velocity[1].x = -2.0f;
    for (int i=0; i<45; ++i) rt_play_advance(&scene,&p,8333);
    assert(p.collisions && p.velocity[0].x < 0 && p.velocity[1].x > 0);
    for (int i=0; i<1000; ++i) rt_play_advance(&scene,&p,8333);
    assert(!p.awake);
    rt_scene_init_default(&scene);
    int x=0,y=0;
    for (y=200; y<700 && p.held<0; y+=4)
        for (x=25; x<450 && p.held<0; x+=4) rt_play_grab(&scene,&p,x,y);
    assert(p.held >= 0);
    int held = p.held;
    float old_y = scene.spheres[held].center.y;
    assert(rt_play_drag(&scene,&p,x+20,y-70,0.05f));
    assert(scene.spheres[held].center.y > old_y && p.velocity[held].y > 0);
    rt_play_release(&p,true);
    assert(p.held == -1 && p.awake);
    rt_scene_t before = scene;
    rt_play_saver(&scene,&p,true);
    for (int i=0; i<600; ++i) rt_play_advance(&scene,&p,16666);
    assert(scene.cam.yaw != before.cam.yaw && scene.light.center.x != before.light.center.x);
    for (int i=0; i<2; ++i)
        assert(memcmp(&scene.spheres[i].center,&before.spheres[i].center,sizeof(rt_vec3_t)) != 0);
    puts("PASS: eight spheres, fixed timestep, collision response, sleep, touch throw and saver");
}

static void test_saver_air_rail(void)
{
    rt_scene_t scene;
    rt_prepared_scene_t normal, saver;
    rt_play_t play;
    rt_scene_init_default(&scene);
    rt_play_init(&play);
    scene.spheres[1].enabled = false;
    rt_sphere_t *ball = &scene.spheres[0];
    ball->center.x = 1.1f;
    rt_scene_prepare(&scene,160,284,&normal);
    rt_play_saver(&scene,&play,true);
    rt_scene_prepare(&scene,160,284,&saver);
    assert(saver.saver_ramp && !saver.light_visible && !saver.studio);
    assert(normal.light_visible && normal.studio);
    assert(memcmp(&saver.light_radiance,&normal.light_radiance,sizeof(rt_vec3_t)) == 0);
    assert(saver.light_half_size == normal.light_half_size);

    for (int tick = 0; tick < 120; ++tick) {
        rt_play_advance(&scene,&play,8333);
        assert(ball->center.y == scene.floor_y+ball->radius);
        assert(play.jet_launches == 0U);
    }
    assert(ball->center.x < 1.08f && play.velocity[0].x < 0.0f);
    float peak = 0.0f;
    bool reached_uphill = false;
    for (int tick = 0; tick < 3500; ++tick) {
        float front = ball->center.x-ball->radius;
        unsigned launches = play.jet_launches;
        rt_play_advance(&scene,&play,8333);
        if (launches != play.jet_launches) {
            assert(front <= RT_SAVER_JET_X_MAX+0.0001f);
            assert(ball->center.y-ball->radius-scene.floor_y < 0.02f);
        }
        float height = ball->center.y-ball->radius-scene.floor_y;
        peak = fmaxf(peak,height);
        if (launches && height <= 0.0001f && ball->center.x > 0.6f) reached_uphill = true;
    }
    assert(reached_uphill && play.jet_launches > 2U && peak > 0.2f && peak < 0.9f);
    rt_play_saver(&scene,&play,false);
    rt_scene_prepare(&scene,160,284,&normal);
    assert(!normal.saver_ramp && normal.light_visible && normal.studio);

    rt_scene_init_default(&scene);
    rt_play_init(&play);
    while (rt_play_add(&scene,&play,NULL) >= 0) {}
    rt_play_saver(&scene,&play,true);
    unsigned returned = 0;
    int last_launch = -60;
    for (int tick = 0; tick < 12000; ++tick) {
        unsigned launches = play.jet_launches;
        rt_play_advance(&scene,&play,8333);
        if (play.jet_launches != launches) {
            assert(play.jet_launches == launches+1U && tick-last_launch >= 60);
            last_launch = tick;
        }
        for (int i = 0; i < RT_MAX_SPHERES; ++i) {
            const rt_sphere_t *sphere = &scene.spheres[i];
            if (play.jet_steps[i]) returned |= 1U << i;
            assert(sphere->center.y >= scene.floor_y+sphere->radius-0.0001f);
            assert(fabsf(sphere->center.x)+sphere->radius <= 2.6501f);
            assert(fabsf(sphere->center.z)+sphere->radius <= 2.6501f);
        }
    }
    assert(returned == (1U << RT_MAX_SPHERES)-1U && play.jet_launches > RT_MAX_SPHERES);
    assert(play.roll_impacts >= 20U);
    puts("PASS: eight balls pass through the air rail with staggered launches and rolling contacts");

    rt_scene_init_default(&scene);
    rt_play_init(&play);
    rt_play_saver(&scene,&play,true);
    rt_sphere_t *large = &scene.spheres[0], *small = &scene.spheres[1];
    large->center = (rt_vec3_t){0.40f,large->radius,-0.70f};
    small->center = (rt_vec3_t){0.40f,small->radius,0.70f};
    play.velocity[0].z = 0.75f;
    play.velocity[1].z = -0.65f;
    for (int tick = 0; tick < 36; ++tick) {
        rt_play_advance(&scene,&play,8333);
        assert(large->center.y == large->radius && small->center.y == small->radius);
    }
    assert(play.roll_impacts == 1U && play.jet_launches == 0U);
    assert(play.velocity[0].z > 0.0f && play.velocity[1].z > play.velocity[0].z);
    puts("PASS: rolling contact redirects unequal balls while both stay on the floor");
}

static void test_saver_scanline(void)
{
    enum { SW=17, SH=13, W=53, H=37, STRIDE=59 };
    const unsigned dither[4] = {32,160,224,96};
    uint16_t src[SW*SH*4], out[(H+2)*STRIDE] = {0};
    rt_ray_counts_t counts = {0};
    rt_prepared_scene_t ps;
    rt_scene_t scene;
    rt_scene_init_default(&scene);
    rt_scene_prepare(&scene,SW,SH,&ps);
    ps.motion = true;
    rt_tile_job_t job = {0,0,SW,SH,0,1,false,false,false,true,true};
    rt_render_tile(&ps,&job,NULL,src,&counts,NULL,NULL,NULL);
    for (int brightness=40; brightness<=100; brightness+=60) {
        rt_upscale_saver_rgb565(src,false,SW,SH,out,STRIDE,3,1,W,H,(uint8_t)brightness);
        for (int y=0; y<H; ++y) {
            for (int x=0; x<W; ++x) {
                uint32_t rgb = rt_reconstruct_pixel(src,false,SW,SH,W,H,x,y);
                unsigned rr = ((rgb>>16)*(unsigned)brightness+50)/100;
                unsigned gg = (((rgb>>8)&255U)*(unsigned)brightness+50)/100;
                unsigned bb = ((rgb&255U)*(unsigned)brightness+50)/100;
                unsigned d = dither[2*((y+1)&1)+((x+3)&1)];
                uint16_t expected = (uint16_t)((((rr*31+d)/255)<<11) |
                                               (((gg*63+d)/255)<<5) | ((bb*31+d)/255));
                assert(out[(y+1)*STRIDE+x+3] == expected);
            }
            assert(out[(y+1)*STRIDE+2] == 0U && out[(y+1)*STRIDE+W+3] == 0U);
        }
    }
    /* Verify that inversion reconstructs the color, not each dither phase. */
    for (unsigned v=0; v<256; ++v) {
        uint16_t uniform[4];
        for (int i=0; i<4; ++i) {
            unsigned a=(v*31U+dither[i])/255U, b=(v*63U+dither[i])/255U;
            uniform[i] = (uint16_t)((a<<11)|(b<<5)|a);
        }
        uint32_t inverse = rt_reconstruct_pixel(uniform,false,1,1,1,1,0,0);
        assert(abs((int)(inverse>>16)-(int)v)<=1);
        assert(abs((int)((inverse>>8)&255U)-(int)v)<=1);
        assert(abs((int)(inverse&255U)-(int)v)<=1);
    }
    puts("PASS: filtered scanline, odd origins, RGB565 dither recovery and dimming");
}

static void test_saver_against_panel_reference(void)
{
    enum { W=480, H=854, SW=192, SH=342 };
    uint16_t *src=malloc(SW*SH*4*sizeof(*src)), *base=malloc(W*H*sizeof(*base));
    uint16_t *smooth=malloc(W*H*sizeof(*smooth)), *ref=malloc(W*H*sizeof(*ref));
    uint16_t *detail=malloc(W*H*sizeof(*detail));
    assert(src && base && smooth && ref && detail);
    rt_scene_t scene;
    rt_play_t play;
    rt_scene_init_default(&scene);
    rt_play_init(&play);
    rt_play_saver(&scene,&play,true);
    long long sum_base=0, sum_smooth=0, sum_detail=0, edge_base=0, edge_smooth=0, edge_detail=0, edge_pixels=0;
    for (int pose=0; pose<3; ++pose) {
        if (pose>0) {
            for (int i=0; i<(pose==1 ? 2 : 4); ++i) rt_play_add(&scene,&play,NULL);
            for (int step=0; step<170; ++step) rt_play_advance(&scene,&play,8333);
        }
        rt_prepared_scene_t ps;
        rt_scene_prepare(&scene,SW,SH,&ps);
        ps.motion=true;
        rt_ray_counts_t c={0};
        rt_tile_job_t job={0,0,SW,SH,0,1,false,false,false,true,true};
        rt_render_tile(&ps,&job,NULL,src,&c,NULL,NULL,NULL);
        rt_antialias_motion(&ps,&job,src,&c);
        rt_upscale_fine_rgb565(src,SW,SH,base,W,0,0,W,H,100);
        rt_upscale_saver_rgb565(src,false,SW,SH,smooth,W,0,0,W,H,100);
        rt_antialias_saver_details(&ps,&job,src,&c);
        rt_upscale_saver_rgb565(src,false,SW,SH,detail,W,0,0,W,H,100);
        render_panel(&scene,W,H,8,false,ref);
        for (int y=1; y<H-1; ++y) for (int x=1; x<W-1; ++x) {
            int k=y*W+x;
            int a=color_distance(ref[k],base[k]), b=color_distance(ref[k],smooth[k]);
            sum_base+=a;
            sum_smooth+=b;
            int d=color_distance(ref[k],detail[k]);
            sum_detail+=d;
            if (color_distance(ref[k-1],ref[k+1])+color_distance(ref[k-W],ref[k+W])>100) {
                edge_base+=a;
                edge_smooth+=b;
                edge_detail+=d;
                ++edge_pixels;
            }
        }
        ps.saver_rgb=true;
        rt_render_tile(&ps,&job,NULL,src,&c,NULL,NULL,NULL);
        rt_antialias_motion(&ps,&job,src,&c);
        rt_antialias_saver_details(&ps,&job,src,&c);
        rt_upscale_saver_rgb565(src,true,SW,SH,smooth,W,0,0,W,H,100);
        assert(memcmp(detail,smooth,W*H*sizeof(*detail)) == 0);
    }
    double all = 9.0*(W-2)*(H-2), edges = 3.0*edge_pixels;
    printf("Saver vs panel reference: mean RGB error %.3f -> %.3f -> %.3f; edges %.3f -> %.3f -> %.3f\n",
           sum_base/all,sum_smooth/all,sum_detail/all,edge_base/edges,edge_smooth/edges,edge_detail/edges);
    assert(edge_pixels>500 && edge_detail<edge_smooth && edge_smooth<edge_base);
    /* An extra 4-ray coverage estimate can move a transition by a
     * fraction of a panel pixel. Bound its full-frame cost while requiring
     * it to improve the high-contrast edges for which it is used. */
    assert(sum_detail*100 <= sum_smooth*101 && sum_detail<sum_base);
    free(src); free(base); free(smooth); free(ref); free(detail);
}

int main(int argc, char **argv)
{
    const char *ppm_dir = (argc >= 2) ? argv[1] : NULL;
    rt_core_init();
    test_ball_play();
    test_saver_air_rail();
    test_saver_scanline();
    test_saver_against_panel_reference();
    test_drag_quality();
    test_geometry_edge_cases();
    test_studio_and_display();
    test_default_scene_and_reflection();
    test_soft_shadow_and_determinism(ppm_dir);
    puts("ALL HANDHELD_RT HOST TESTS PASSED");
    return 0;
}
