#include "sandbox_ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static const sb_viewport_t viewport = {.w = 480, .h = 854};

static void tap(sb_ui_state_t *ui, const sb_world_t *w, int x, int y, uint32_t time)
{
    sb_ui_touch(ui, x, y, true, time, w, &viewport);
    sb_ui_touch(ui, x, y, false, time + 32000u, w, &viewport);
}

static void test_hud(const sb_world_t *w)
{
    sb_ui_state_t ui;
    sb_ui_init(&ui);
    assert(sb_ui_layout_fits(&viewport));
    assert(sb_ui_hit(&ui, &viewport, 39, 27) == SB_UI_PRESET_MENU);
    assert(sb_ui_hit(&ui, &viewport, 210, 818) == SB_UI_TIME);
    assert(sb_ui_hit(&ui, &viewport, 431, 132) == SB_UI_LAUNCH);
    assert(sb_ui_hit(&ui, &viewport, 425, 817) == SB_UI_EDIT);
    assert(sb_ui_hit(&ui, &viewport, 240, 670) == SB_UI_SPACE);
    tap(&ui, w, 425, 817, 1000);
    assert(ui.inspector_open);
    assert(sb_ui_hit(&ui, &viewport, 9, 670) == SB_UI_PANEL);
    assert(sb_ui_hit(&ui, &viewport, 262, 716) == SB_UI_MASS_SLIDER);
    sb_ui_touch(&ui, 220, 716, true, 50000, w, &viewport);
    const float start = ui.mass_set;
    sb_ui_touch(&ui, 358, 716, true, 70000, w, &viewport);
    assert(ui.mass_set_valid && ui.mass_set > start && ui.mass_set > .9f);
    sb_ui_touch(&ui, 358, 716, false, 90000, w, &viewport);
    tap(&ui, w, 70, 818, 100000);
    assert(ui.paused);
    tap(&ui, w, 420, 618, 200000);
    assert(ui.pending_action == SB_UI_STEP_ONCE);
    tap(&ui, w, 209, 818, 300000);
    assert(sb_ui_time_scale(&ui) == 10u);
    tap(&ui, w, 39, 27, 400000);
    assert(ui.presets_open);
    tap(&ui, w, 39, 130, 450000);
    assert(ui.pending_action == SB_UI_PRESET && ui.requested_preset == SB_PRESET_BHOLE);
    tap(&ui, w, 428, 28, 500000);
    assert(ui.hud_hidden && sb_ui_hit(&ui, &viewport, 425, 817) == SB_UI_SPACE);
    tap(&ui, w, 428, 28, 550000);
    assert(!ui.hud_hidden);
    tap(&ui, w, 39, 27, 600000);
    tap(&ui, w, 270, 130, 650000);
    assert(ui.pending_action == SB_UI_PRESET && ui.requested_preset == SB_PRESET_EMPTY);
    puts("PASS fullscreen HUD hit targets, inspector drag, time scale and step");
}

static void test_focus(sb_world_t w)
{
    sb_ui_state_t ui;
    sb_ui_init(&ui);
    ui.distance = 8.0f;
    ui.focus = w.bodies[0].pos;
    sb_ui_select(&ui, &w, 0u);
    const sb_camera_t cam = sb_ui_camera(&ui, &viewport);
    float x, y, z;
    sb_project(&cam, w.bodies[1].pos, viewport.w, viewport.h, &x, &y, &z);
    assert(sb_ui_pick(&ui, &w, &viewport, (int)x, (int)y) == 1);
    tap(&ui, &w, (int)x, (int)y, 2000000u);
    assert(ui.focus_id == w.bodies[1].id);
    assert(fabsf(ui.focus.x - w.bodies[0].pos.x) < .01f);
    sb_ui_follow(&ui, &w, .021f);
    assert(ui.focus.x > .05f && ui.focus.x < w.bodies[1].pos.x - .2f);
    for (unsigned i = 0; i < 120; ++i)
        sb_ui_follow(&ui, &w, .02f);
    assert(fabsf(ui.focus.x - w.bodies[1].pos.x) < .001f);
    const uint32_t tracked = ui.focus_id;

    w.bodies[0].mass = 0;
    sb_prune_invalid(&w);
    sb_ui_follow(&ui, &w, .02f);
    assert(ui.focus_id == tracked && ui.selected_body == 0u);
    w.bodies[0].pos.y = -.4f;
    sb_ui_follow(&ui, &w, .02f);
    assert(fabsf(ui.focus.y - w.bodies[0].pos.y) < .001f);
    puts("PASS touch focus eases in then tracks the same ID through compaction");
}

static void test_launch(const sb_world_t *w)
{
    sb_ui_state_t ui;
    sb_ui_init(&ui);
    ui.distance = 7.0f;
    tap(&ui, w, 415, 130, 30000);
    assert(ui.launch_armed);
    sb_ui_touch(&ui, 320, 535, true, 100000, w, &viewport);
    sb_ui_touch(&ui, 399, 535, true, 150000, w, &viewport);
    assert(ui.interacting && ui.prediction.count > 2);
    assert(ui.launch_vel.x < 0.0f && w->count == 2);
    sb_ui_touch(&ui, 399, 535, false, 185000, w, &viewport);
    assert(ui.pending_action == SB_UI_FIRE && !ui.interacting);

    sb_ui_init(&ui);
    ui.distance = 7.0f;
    sb_ui_touch(&ui, 320, 555, true, 1000000, w, &viewport);
    sb_ui_hold(&ui, 1200000, w, &viewport);
    assert(ui.gesture == SB_GESTURE_TAP);
    sb_ui_hold(&ui, 1500000, w, &viewport);
    assert(ui.gesture == SB_GESTURE_LAUNCH && ui.interacting);
    sb_ui_touch(&ui, 355, 586, true, 1510000, w, &viewport);
    assert(ui.prediction.count > 2u);
    puts("PASS LAUNCH and empty-space hold both predict before release");
}

static void test_climate_controls(const sb_world_t *w)
{
    sb_ui_state_t ui;
    sb_ui_init(&ui);
    tap(&ui, w, 421, 216, 1000);
    assert(ui.hz_on);
    tap(&ui, w, 425, 817, 50000);
    assert(ui.inspector_open);
    sb_ui_select(&ui, w, 0u);
    sb_ui_touch(&ui, 240, 427, true, 100000, w, &viewport);
    sb_ui_touch(&ui, 295, 427, true, 125000, w, &viewport);
    assert(ui.gesture == SB_GESTURE_MOVE && ui.interacting && ui.move_pending);
    assert(ui.move_id == w->bodies[0].id && ui.move_target.x > .1f);
    sb_ui_touch(&ui, 295, 427, false, 140000, w, &viewport);
    assert(!ui.interacting && ui.move_pending);
    puts("PASS HZ toggle and dragging the selected world through the orbital plane");
}

static void test_ammo(void)
{
    sb_ui_state_t ui;
    sb_world_t w;
    sb_rng_t rng = {1u};
    sb_build_preset(&w, &rng, SB_PRESET_EMPTY);
    assert(w.count == 0u);
    sb_ui_init(&ui);
    tap(&ui, &w, 187, 439, 50000u);
    tap(&ui, &w, 187, 439, 130000u);
    assert(ui.hud_hidden);
    tap(&ui, &w, 187, 439, 210000u);
    tap(&ui, &w, 187, 439, 280000u);
    assert(!ui.hud_hidden);
    tap(&ui, &w, 425, 130, 400000u);
    for (int i = 0; i < SB_AMMO_COUNT; ++i) {
        int x, y;
        const sb_ui_hit_t hit = (sb_ui_hit_t)(SB_UI_AMMO_ROCK + i);
        assert(sb_ui_control_center(&ui, &viewport, hit, &x, &y));
        assert(y > 726 && y < 794);
        tap(&ui, &w, x, y, 500000u + (unsigned)i * 60000u);
        assert((int)ui.ammo == i);
        const sb_ammo_profile_t *p = sb_ammo_profile(ui.ammo);
        const int slot = sb_world_launch(&w, ui.ammo, (sb_vec3_t){i * 8.0f, 0, 0}, (sb_vec3_t){0});
        assert(slot == i && w.bodies[slot].mass == p->mass && w.bodies[slot].radius == p->radius);
        assert(sb_body_type(&w.bodies[slot]) == p->type);
    }
    tap(&ui, &w, 423, 818, 900000u);
    assert(ui.inspector_open && ui.launch_armed);
    for (int i = 0; i < SB_AMMO_COUNT; ++i) {
        int x, y;
        const sb_ui_hit_t hit = (sb_ui_hit_t)(SB_UI_AMMO_ROCK + i);
        assert(sb_ui_control_center(&ui, &viewport, hit, &x, &y));
        assert(y > 535 && y < 593 && sb_ui_hit(&ui, &viewport, x, y) == hit);
    }
    assert(sb_ui_hit(&ui, &viewport, 240, 427) == SB_UI_SPACE);
    puts("PASS EMPTY, double-tap VIEW restoration, and all six ammo hit targets and profiles");
}

static void test_saver_controls(const sb_world_t *world)
{
    sb_ui_state_t ui;
    sb_ui_init(&ui);
    tap(&ui, world, 182, 29, 1000u);
    assert(ui.pending_action == SB_UI_ENTER_SAVER);

    sb_saver_controls_t controls = {0};
    int x, y;
    sb_ui_saver_center(&viewport, SB_SAVER_BUTTON_EXIT, &x, &y);
    assert(!sb_ui_saver_visible(&controls, 1500u));
    sb_ui_saver_touch(&controls, &viewport, x, y, true, 2000u);
    assert(sb_ui_saver_touch(&controls, &viewport, -1, -1, false, 40000u) == SB_SAVER_BUTTON_NONE);
    assert(sb_ui_saver_visible(&controls, 40000u));

    for (int i = SB_SAVER_BUTTON_CHAOS; i <= SB_SAVER_BUTTON_EXIT; ++i) {
        const sb_saver_button_t hit = (sb_saver_button_t)i;
        const uint32_t at = 80000u + 40000u * i;
        sb_ui_saver_center(&viewport, hit, &x, &y);
        sb_ui_saver_touch(&controls, &viewport, x, y, true, at);
        assert(sb_ui_saver_touch(&controls, &viewport, -1, -1, false, at + 20000u) == hit);
    }
    assert(!sb_ui_saver_visible(&controls, controls.shown_at + 3000000u));
    sb_ui_saver_touch(&controls, &viewport, 250, 430, true, 4000000u);
    sb_ui_saver_touch(&controls, &viewport, x, y, true, 4020000u);
    assert(sb_ui_saver_touch(&controls, &viewport, x, y, false, 4040000u) == SB_SAVER_BUTTON_NONE);
    assert(!sb_ui_saver_visible(&controls, 4040000u));

    sb_ui_saver_touch(&controls, &viewport, 250, 430, true, UINT32_MAX - 12000u);
    sb_ui_saver_touch(&controls, &viewport, 250, 430, false, 12000u);
    assert(sb_ui_saver_visible(&controls, 13000u));
    puts("PASS saver entry, wake-only first tap, four actions, drag rejection and timeout");
}

int main(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, .65f);
    sb_world_add(&w, (sb_vec3_t){1.45f, 0, .10f}, (sb_vec3_t){0}, .02f);
    test_hud(&w);
    test_focus(w);
    test_launch(&w);
    test_climate_controls(&w);
    test_ammo();
    test_saver_controls(&w);
    return 0;
}
