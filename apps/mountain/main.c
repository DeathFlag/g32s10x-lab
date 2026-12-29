#include "display.h"
#include "graphics_lab_clocks.h"
#include "mountain_render.h"
#include "mountain_rays.h"
#include "mountain_audio.h"
#include "mountain_store.h"
#include "mountain_sim.h"
#include "scene.h"
#include "squad_clocks.h"

#include "im_config.h"
#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef MOUNTAIN_IDENTITY
#define MOUNTAIN_IDENTITY "000000000000"
#endif

#define TICK_US 33333U /* 30 Hz simulation step */

static DEFINE_MUTEX(render_lock);
static mountain_sim_t sim;
static mountain_render_stats_t profile;
static uint16_t captured[LAB_SHOT_WIDTH * LAB_SHOT_HEIGHT];
static uint32_t last_us, accrued_us, errors, rendered, hardware_taps;
static unsigned ready;
static bool paused, sampling;
static int clock_result;

/* Touch gesture state */
static bool touch_down;
static bool touch_dragged, moving_sun;
static unsigned touch_start_x, touch_start_y;
static unsigned touch_prev_x, touch_prev_y;
static uint32_t last_tap_us, press_us;
static int pressed_object = -1;

uint32_t mountain_now_us(void)
{
    return lab_now_us();
}

static void identity(void)
{
    im_shell_printf("GLAB identity=1.0.0 hash=%s width=%u height=%u lcd_hz=%u app=mountain clock_profile=%u\n",
                    MOUNTAIN_IDENTITY, (unsigned)MOUNTAIN_WIDTH, (unsigned)MOUNTAIN_HEIGHT,
                    (unsigned)LAB_PANEL_HZ, (unsigned)SQUAD_CLOCK_PROFILE);
}

static int draw_frame(void)
{
    uint16_t *pixels = lab_display_back();
    if (!pixels) return -1;
    const uint32_t start = mountain_now_us();
    const int rc = mountain_render(pixels, lab_display_stride(), &sim, &profile);
    if (rc) {
        lab_display_release();
        return rc;
    }
    ++rendered;
    return lab_display_present(mountain_now_us() - start);
}

static void read_touch(void)
{
    unsigned x, y;
    bool released;
    for (unsigned i = 0; i < 16U && lab_display_touch_event(&x, &y, &released); ++i) {
        if (released) {
            if (touch_down && !touch_dragged && !moving_sun) {
                ++hardware_taps;
                uint32_t sequence = sim.note_sequence;
                bool consumed = mountain_ui_tap(&sim, touch_start_x, touch_start_y);
                if (!consumed && pressed_object >= 0) {
                    mountain_sim_play_note(&sim, sim.artefacts[pressed_object].kind % 8U);
                    consumed = true;
                }
                if (sim.note_sequence != sequence)
                    mountain_audio_note(sim.last_note);
                if (!consumed) {
                    if (sim.mode == MTN_MODE_LIVE) {
                        /* Double-tap cycles zoom; single-tap reveals minimal HUD */
                        uint32_t now = mountain_now_us();
                        if (now - last_tap_us < 380000U) {
                            mountain_sim_cycle_zoom(&sim);
                            last_tap_us = 0U;
                        } else {
                            last_tap_us = now;
                            sim.hud_visible = true;
                            sim.hud_hide_ticks = 300U;
                        }
                    }
                }
            }
            pressed_object = -1;
            moving_sun = false;
            touch_down = false;
            touch_dragged = false;
            continue;
        }

        if (!touch_down) {
            touch_down = true;
            touch_dragged = false;
            press_us = mountain_now_us();
            moving_sun = mountain_sun_drag(&sim, x, y, false);
            pressed_object = moving_sun ? -1 : mountain_pick_artefact(&sim, x, y);
            touch_start_x = x;
            touch_start_y = y;
            touch_prev_x = x;
            touch_prev_y = y;
            if (sim.mode == MTN_MODE_DRAW && y >= 150U && y <= 700U) {
                mountain_sim_draw_point(&sim, (int16_t)x, (int16_t)y, false);
            }
        } else {
            int dx = (int)x - (int)touch_prev_x;
            int dy = (int)y - (int)touch_prev_y;
            int total_dx = (int)x - (int)touch_start_x;
            int total_dy = (int)y - (int)touch_start_y;
            if (total_dx * total_dx + total_dy * total_dy > 144) {
                if (!touch_dragged && mountain_now_us() - press_us < 320000U)
                    pressed_object = -1;
                touch_dragged = true;
            }
            if (moving_sun) {
                (void)mountain_sun_drag(&sim, x, y, true);
            } else if (sim.mode == MTN_MODE_DRAW) {
                if (y >= 150U && y <= 700U) {
                    mountain_sim_draw_point(&sim, (int16_t)x, (int16_t)y, true);
                }
            } else if (touch_dragged) {
                if (pressed_object >= 0) {
                    sim.cam.idle_ticks = 0;
                    sim.cam.vel_yaw = sim.cam.vel_pitch = 0;
                    mountain_place_artefact(&sim, (unsigned)pressed_object, x, y);
                } else
                    mountain_sim_orbit(&sim, -(float)dx * 0.0085f, (float)dy * 0.0065f);
            }
            touch_prev_x = x;
            touch_prev_y = y;
        }
    }
}

static void update_sim(void)
{
    const uint32_t now = mountain_now_us();
    const uint32_t elapsed = now - last_us;
    last_us = now;
    if (paused) return;
    accrued_us += elapsed < 1000000U ? elapsed : 1000000U;
    while (accrued_us >= TICK_US) {
        accrued_us -= TICK_US;
        mountain_sim_step(&sim);
    }
}

static void render_thread(void *arg)
{
    (void)arg;
    clock_result = squad_clocks_apply();
    const bool mpll_panel = (SQUAD_CLOCK_PROFILE >= 2 && clock_result == 0);
    if (lab_display_init_clocked(true, mpll_panel)) {
        __atomic_store_n(&ready, 2U, __ATOMIC_RELEASE);
        IM_LOGE("MOUNTAIN display init failed");
        return;
    }
    if (squad_clocks_validate_panel(mpll_panel)) {
        IM_LOGE("MOUNTAIN LCD pixel clock validation failed");
    }
    mountain_sim_init(&sim, 0x20261127U);
    bool restored = mountain_store_start(&sim);
    if (!restored)
        for (int i = 0; i < 90; ++i)
            mountain_sim_step(&sim);
    mountain_audio_start();
    uint32_t last_save = sim.frame;
    identity();
    last_us = mountain_now_us();
    __atomic_store_n(&ready, 1U, __ATOMIC_RELEASE);

    for (;;) {
        os_mutex_lock(&render_lock);
        if (!sampling)
            read_touch();
        update_sim();
        mountain_audio_environment((unsigned)(45.0f + sim.cloud_cover * 135.0f),
                                   (unsigned)(sim.rain_intensity * 255.0f), sim.sound_muted);
        if (!sampling && sim.frame - last_save >= 1800U) {
            mountain_store_request(&sim);
            last_save = sim.frame;
        }
        const int rc = draw_frame();
        if (rc) __atomic_add_fetch(&errors, 1U, __ATOMIC_RELAXED);
        os_mutex_unlock(&render_lock);
        if (rc)
            os_msleep(40U);
        else
            os_thread_yield();
    }
}

static int dump_frame(void)
{
    static const char digit[] = "0123456789abcdef";
    os_mutex_lock(&render_lock);
    const int rc = lab_display_wait_idle() ? -1 : lab_display_capture(captured);
    last_us = mountain_now_us();
    os_mutex_unlock(&render_lock);
    if (rc) return rc;
    uint32_t hash = 2166136261U;
    im_shell_printf("FRAME begin width=%u height=%u rgb=565\n", LAB_SHOT_WIDTH, LAB_SHOT_HEIGHT);
    for (unsigned y = 0; y < LAB_SHOT_HEIGHT; ++y) {
        const uint16_t *row = captured + y * LAB_SHOT_WIDTH;
        for (unsigned x = 0; x < LAB_SHOT_WIDTH;) {
            const unsigned first = x;
            const unsigned limit = x + 64U < LAB_SHOT_WIDTH ? x + 64U : LAB_SHOT_WIDTH;
            char out[64 * 6 + 1];
            unsigned next = 0;
            while (x < limit) {
                unsigned run = 1;
                const unsigned pixel = row[x];
                while (x + run < limit && row[x + run] == pixel) ++run;
                out[next++] = digit[(run >> 4) & 15U];
                out[next++] = digit[run & 15U];
                for (int shift = 12; shift >= 0; shift -= 4)
                    out[next++] = digit[(pixel >> shift) & 15U];
                for (unsigned i = 0; i < run; ++i)
                    hash = (hash ^ pixel) * 16777619U;
                x += run;
            }
            out[next] = 0;
            im_shell_printf("FRAME row=%u start=%u data=%s\n", y, first, out);
        }
    }
    im_shell_printf("FRAME end checksum=%08x\n", (unsigned)hash);
    return 0;
}

static int by_time(const void *p, const void *q)
{
    const uint32_t a = *(const uint32_t *)p, b = *(const uint32_t *)q;
    return (a > b) - (a < b);
}

static int measure_fps(unsigned ms)
{
    if (ms < 250U || ms > 30000U) return -1;
    uint32_t draws[LAB_DISPLAY_HISTORY], pans[LAB_DISPLAY_HISTORY];
    lab_display_state_t before, after;
    const uint32_t old_errors = __atomic_load_n(&errors, __ATOMIC_RELAXED);
    lab_display_measure(&before, 0, NULL, NULL, 0);
    os_msleep(ms);
    const unsigned n = lab_display_measure(&after, before.presented, draws, pans, LAB_DISPLAY_HISTORY);
    qsort(draws, n, sizeof(draws[0]), by_time);
    qsort(pans, n, sizeof(pans[0]), by_time);
    const uint32_t new_errors = after.errors - before.errors +
        __atomic_load_n(&errors, __ATOMIC_RELAXED) - old_errors;
    const unsigned p95 = n ? (n * 95U + 99U) / 100U - 1U : 0U;
    im_shell_printf("GLAB fps elapsed_us=%u submitted=%u presented=%u scans=%u draw_p50_us=%u "
                    "draw_p95_us=%u present_p50_us=%u errors=%u\n",
                    (unsigned)(after.time_us - before.time_us),
                    (unsigned)(after.submitted - before.submitted),
                    (unsigned)(after.presented - before.presented),
                    (unsigned)(after.scans - before.scans),
                    n ? (unsigned)draws[n / 2] : 0U,
                    n ? (unsigned)draws[p95] : 0U,
                    n ? (unsigned)pans[n / 2] : 0U,
                    (unsigned)new_errors);
    return new_errors ? -1 : 0;
}

/* Measure the reference scene independently of SD progress. The render worker
 * still presents to the physical LCD and the simulation is restored afterwards. */
static int benchmark(const char *scene, bool shot, bool orbit, unsigned advance)
{
    mountain_sim_t *saved = malloc(sizeof(*saved));
    if (!saved)
        return -1;
    os_mutex_lock(&render_lock);
    if (sampling) {
        os_mutex_unlock(&render_lock);
        free(saved);
        return -1;
    }
    *saved = sim;
    bool was_paused = paused;
    sampling = true;
    paused = true;
    mountain_sim_init(&sim, 0x20261127U);
    sim.sound_muted = saved->sound_muted;
    for (unsigned i = 0; i < 93; ++i)
        mountain_sim_step(&sim);
    if (strcmp(scene, "clear")) {
        if (!strcmp(scene, "storm")) {
            mountain_sim_set_weather(&sim, MTN_WEATHER_STORM);
            sim.day_time = 0.70f;
        } else if (!strcmp(scene, "night")) {
            mountain_sim_set_season(&sim, MTN_SEASON_WINTER);
            sim.day_time = 0.03f;
            sim.aurora = 0.80f;
        } else {
            mountain_sim_set_season(&sim, MTN_SEASON_WINTER);
            mountain_sim_set_weather(&sim, MTN_WEATHER_SNOW);
            sim.cam.dist = sim.cam.target_dist = 6.2f;
            for (unsigned i = 0; i < MTN_MAX_ARTEFACTS; ++i)
                mountain_sim_spawn_artefact(&sim);
        }
        for (unsigned i = 0; i < 126; ++i)
            mountain_sim_step(&sim);
    }
    for (unsigned i = 0; i < advance; ++i)
        mountain_sim_step(&sim);
    unsigned frame = sim.frame;
    accrued_us = 0;
    os_mutex_unlock(&render_lock);
    os_msleep(120);
    im_shell_printf("MTN benchmark scene=%s fixed seed=20261127 tick=%u\n", scene, frame);
    int rc = measure_fps(5000);
    if (!rc && shot)
        rc = dump_frame();
    os_mutex_lock(&render_lock);
    last_us = mountain_now_us();
    paused = false;
    os_mutex_unlock(&render_lock);
    im_shell_printf("MTN benchmark live\n");
    for (unsigned window = 0; !rc && window < (orbit ? 12U : 1U); ++window)
        rc = measure_fps(5000);
    os_mutex_lock(&render_lock);
    mountain_render_stats_t sampled = profile;
    sim = *saved;
    paused = was_paused;
    sampling = false;
    last_us = mountain_now_us();
    accrued_us = 0;
    os_mutex_unlock(&render_lock);
    free(saved);
    im_shell_printf("MTN stages sky=%u geometry=%u terrain=%u contacts=%u models=%u fx=%u ui=%u\n",
                    (unsigned)sampled.sky_us, (unsigned)sampled.geom_us,
                    (unsigned)sampled.terrain_us, (unsigned)sampled.contacts_us,
                    (unsigned)sampled.model_raster_us, (unsigned)sampled.fx_us,
                    (unsigned)sampled.ui_us);
    return rc;
}

static int panel_cmd(bool check)
{
    if (check) {
        lab_display_probe_t p = {0};
        const int rc = lab_display_probe(&p);
        im_shell_printf("GLAB screen op=check host_power=%u video=%u hline=%u phy=%08x "
                        "int0=%08x int1=%08x rc=%d\n",
                        (unsigned)p.host_power, (unsigned)p.video_mode, (unsigned)p.hline,
                        (unsigned)p.phy, (unsigned)p.int0, (unsigned)p.int1, rc);
        return rc;
    }
    lab_display_state_t state;
    lab_display_measure(&state, 0, NULL, NULL, 0);
    im_shell_printf("GLAB panel hz=%u scans=%u submitted=%u presented=%u errors=%u time_us=%u "
                    "buffers=%u mode=%s\n",
                    (unsigned)LAB_PANEL_HZ,
                    (unsigned)state.scans, (unsigned)state.submitted, (unsigned)state.presented,
                    (unsigned)(state.errors + errors), (unsigned)state.time_us,
                    state.buffers, state.asynchronous ? "async" : "sync");
    return 0;
}

static unsigned parse_u(const char *arg, unsigned max)
{
    char *end;
    const unsigned long num = strtoul(arg, &end, 10);
    return *arg && !*end && num <= max ? (unsigned)num : max + 1U;
}

static int shell_handler(int argc, char **argv, void *context)
{
    (void)context;
    const char *sub = argc > 1 ? argv[1] : "identity";
    if (!strcmp(sub, "identity")) { identity(); return 0; }
    if (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) != 1U) {
        im_shell_printf("GLAB unavailable display=%u clock_rc=%d\n", ready, clock_result);
        return -1;
    }
    if (!strcmp(sub, "bench")) {
        bool shot = argc > 2 && !strcmp(argv[argc - 1], "shot");
        bool orbit = argc > 2 && !strcmp(argv[argc - 1], "orbit");
        const char *scene =
            argc > 2 && strcmp(argv[2], "shot") && strcmp(argv[2], "orbit") ? argv[2] : "clear";
        if (strcmp(scene, "clear") && strcmp(scene, "storm") && strcmp(scene, "night") && strcmp(scene, "snow"))
            return -1;
        unsigned advance = argc > 3 && !shot && !orbit ? parse_u(argv[3], 3600U) : 0;
        if (advance > 3600U)
            return -1;
        return benchmark(scene, shot, orbit, advance);
    }
    if (!strcmp(sub, "fps")) return measure_fps(argc == 3 ? parse_u(argv[2], 30000U) : 3000U);
    if (!strcmp(sub, "shot")) return dump_frame();
    if (!strcmp(sub, "panel")) return panel_cmd(argc == 3 && !strcmp(argv[2], "check"));

    int rc = 0;
    os_mutex_lock(&render_lock);
    if (!strcmp(sub, "status")) {
        int s = ((int)sim.season_time) & 3;
        im_shell_printf("MTN frame=%u mode=%u season=%s weather=%s day_q8=%u snow_q8=%u "
                        "artefacts=%u rendered=%u taps=%u clock_rc=%d\n",
                        (unsigned)sim.frame, (unsigned)sim.mode,
                        mountain_season_name((mountain_season_t)s),
                        mountain_weather_name(sim.weather),
                        (unsigned)(sim.day_time * 255.0f),
                        (unsigned)(sim.snow_cover * 255.0f),
                        (unsigned)sim.artefacts_landed, (unsigned)rendered,
                        (unsigned)hardware_taps, clock_result);
        im_shell_printf("MTN render sky_us=%u geom_us=%u raster_us=%u fx_us=%u ui_us=%u "
                        "tris=%u pixels=%u\n",
                        (unsigned)profile.sky_us, (unsigned)profile.geom_us,
                        (unsigned)profile.raster_us, (unsigned)profile.fx_us,
                        (unsigned)profile.ui_us,
                        (unsigned)profile.raster.rasterized_triangles,
                        (unsigned)profile.raster.depth_passed_pixels);
        im_shell_printf("MTN world seed=%08x melodies=%x muted=%u\n", (unsigned)sim.seed,
                        (unsigned)sim.discoveries, sim.sound_muted);
        mountain_store_status();
        mountain_audio_status();
    } else if (!strcmp(sub, "rays")) {
        if (argc == 3) {
            if (!strcmp(argv[2], "off"))
                mountain_rays_set(0);
            else if (!strcmp(argv[2], "base"))
                mountain_rays_set(1);
            else if (!strcmp(argv[2], "high"))
                mountain_rays_set(2);
            else
                rc = -1;
        }
        const mtn_ray_stats_t *rt = mountain_rays_stats();
        im_shell_printf("MTN rays mode=%u submitted=%u v0=%u tnpu=%u applied=%u errors=%u "
                        "cycles=%u v0_latency_us=%u filter_latency_us=%u phases=%x retries=%u\n",
                        mountain_rays_quality(), rt->submitted, rt->v0, rt->tnpu, rt->applied,
                        rt->failures, rt->cycles, rt->v0_us, rt->filter_us, rt->phase_mask,
                        rt->retries);
        im_shell_printf("MTN v1 tiles=%u filters=%u trace_us=%u\n",
                        rt->cpu_tiles,rt->cpu_filters,rt->cpu_us);
        im_shell_printf("MTN paths traced=%u hits=%u reflect_hit=%u reflect_sky=%u filtered=%u\n",
                        rt->rays, rt->hits, rt->refl_hits, rt->refl_sky, rt->filtered_cells);
    } else if (!strcmp(sub, "save")) {
        rc = mountain_store_request(&sim) ? 0 : -1;
        mountain_store_status();
    } else if (!strcmp(sub, "note") && argc == 3) {
        unsigned note = parse_u(argv[2], 7);
        if (note > 7)
            rc = -1;
        else {
            mountain_sim_play_note(&sim, (uint8_t)note);
            mountain_audio_note((uint8_t)note);
        }
    } else if (!strcmp(sub, "pause")) {
        paused = true;
    } else if (!strcmp(sub, "resume")) {
        if (paused) last_us = mountain_now_us();
        paused = false;
    } else if (!strcmp(sub, "weather") && argc == 3) {
        unsigned w = parse_u(argv[2], MTN_WEATHER_COUNT - 1U);
        if (w < MTN_WEATHER_COUNT) mountain_sim_set_weather(&sim, (mountain_weather_t)w);
        else rc = -1;
    } else if (!strcmp(sub, "season") && argc == 3) {
        unsigned s = parse_u(argv[2], 3U);
        if (s < 4U) mountain_sim_set_season(&sim, (mountain_season_t)s);
        else rc = -1;
    } else if (!strcmp(sub, "drop")) {
        mountain_sim_spawn_artefact(&sim);
    } else if (!strcmp(sub, "blood")) {
        mountain_sim_trigger_blood_moon(&sim);
    } else if (!strcmp(sub, "draw")) {
        mountain_sim_enter_draw(&sim);
    } else if (!strcmp(sub, "clock")) {
        squad_clock_status_t clk = {0};
        rc = squad_clocks_read(&clk);
        im_shell_printf(
            "GLAB clock active=%s v1_hz=%u v0_hz=%u psram_hz=%u lcd_hz=%u lcd_mpll=%u rc=%d\n",
            clk.name, (unsigned)clk.v1_hz, (unsigned)clk.v0_hz, (unsigned)clk.psram_hz,
            (unsigned)clk.lcd_hz, clk.lcd_mpll, rc);
    } else {
        im_shell_printf("mountain [identity|status|fps ms|bench [clear/storm/night/snow] "
                        "[shot/orbit/ticks]|rays [off/base/high]|panel check|shot|save|note "
                        "0-7|weather 0-5|season 0-3|drop|draw|pause|resume|clock]\n");
        rc = -1;
    }
    os_mutex_unlock(&render_lock);
    return rc;
}

static const im_shell_command_t mtn_cmd = {
    .name = "mountain",
    .usage = "mountain [status|fps|shot|weather|season|drop|draw|pause|resume]",
    .help = "Mountain floating 3D simulator",
    .handler = shell_handler,
    .user_ctx = NULL
};

static const im_shell_command_t glab_cmd = {
    .name = "graphics_lab",
    .usage = "graphics_lab [identity|panel|fps|shot]",
    .help = "Display diagnostics compatibility",
    .handler = shell_handler,
    .user_ctx = NULL
};

error_code_t im_shell_custom_commands_register(void)
{
    const error_code_t rc = im_shell_register_command(&mtn_cmd);
    return rc == IM_OK ? im_shell_register_command(&glab_cmd) : rc;
}

int main(void)
{
    os_mutex_init(&render_lock);
    IM_LOGI("mountain: boot hash=%s", MOUNTAIN_IDENTITY);
    return os_thread_create("mountain", 24576, render_thread, NULL) ? 0 : -1;
}
