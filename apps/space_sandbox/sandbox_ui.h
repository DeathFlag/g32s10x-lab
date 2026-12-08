#ifndef SANDBOX_UI_H
#define SANDBOX_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "sandbox_draw.h"
#include "sandbox_orbit.h"
#include "sandbox_saver.h"
#include "sandbox_view.h"

#define SB_TIME_SCALE_COUNT 5
#define SB_UI_CHIPS 6
#define SB_UI_MASS_MIN 0.0001f
#define SB_UI_MASS_MAX 128.0f
#define SB_UI_VEL_MIN 0.0f
#define SB_UI_VEL_MAX 3.0f

typedef enum {
    SB_UI_NONE, SB_UI_PRESET, SB_UI_RESET, SB_UI_STEP_ONCE, SB_UI_FIRE,
    SB_UI_CIRCULARIZE, SB_UI_DESTROY, SB_UI_DELETE, SB_UI_ENTER_SAVER
} sb_ui_action_t;

typedef enum {
    SB_UI_SPACE, SB_UI_PANEL,
    SB_UI_SOLAR_BUTTON, SB_UI_IMPACT_BUTTON, SB_UI_SATURN_BUTTON,
    SB_UI_BHOLE_BUTTON, SB_UI_BINARY_BUTTON, SB_UI_EMPTY_BUTTON,
    SB_UI_PRESET_MENU, SB_UI_VIEW, SB_UI_SAVER,
    SB_UI_ZOOM_IN, SB_UI_ZOOM_OUT, SB_UI_LAUNCH, SB_UI_TRAIL, SB_UI_HZ,
    SB_UI_PAUSE, SB_UI_TIME, SB_UI_RESET_BUTTON, SB_UI_EDIT,
    SB_UI_CHIP0, SB_UI_CHIP1, SB_UI_CHIP2, SB_UI_CHIP3, SB_UI_CHIP4, SB_UI_CHIP5,
    SB_UI_STEP, SB_UI_MASS_SLIDER, SB_UI_MASS_MINUS, SB_UI_MASS_PLUS,
    SB_UI_VEL_SLIDER, SB_UI_VEL_MINUS, SB_UI_VEL_PLUS,
    SB_UI_ORBIT, SB_UI_EXPLODE, SB_UI_DEL,
    SB_UI_AMMO_ROCK, SB_UI_AMMO_MOON, SB_UI_AMMO_EARTH,
    SB_UI_AMMO_SATURN, SB_UI_AMMO_STAR, SB_UI_AMMO_BHOLE, SB_UI_HIT_COUNT
} sb_ui_hit_t;

typedef enum {
    SB_SAVER_BUTTON_NONE, SB_SAVER_BUTTON_CHAOS, SB_SAVER_BUTTON_3BODY,
    SB_SAVER_BUTTON_NEXT, SB_SAVER_BUTTON_EXIT
} sb_saver_button_t;

typedef struct {
    uint32_t shown_at, down_at;
    int x, y, last_x, last_y;
    sb_saver_button_t selected;
    bool shown, down, moved;
} sb_saver_controls_t;

typedef enum {
    SB_GESTURE_IDLE, SB_GESTURE_HUD, SB_GESTURE_TAP, SB_GESTURE_ROTATE, SB_GESTURE_LAUNCH, SB_GESTURE_MOVE
} sb_gesture_t;

typedef struct {
    bool inspector_open, paused, trails_on, launch_armed, presets_open, hud_hidden, hz_on;
    int time_scale_index;
    unsigned selected_body, chip_body[SB_UI_CHIPS], chip_count;
    sb_preset_t preset, requested_preset;
    sb_ui_action_t pending_action;
    sb_ammo_t ammo;

    float yaw, pitch, distance, min_distance;
    uint32_t focus_id;
    sb_vec3_t focus, follow_offset;

    sb_gesture_t gesture;
    sb_ui_hit_t press_control;
    uint32_t press_time, blank_tap_time;
    int blank_tap_x, blank_tap_y;
    bool press_blank, interacting;
    int start_x, start_y, last_x, last_y;
    sb_vec3_t launch_pos, launch_vel;
    sb_vec3_t move_plane, move_target;
    uint32_t move_id;
    bool move_pending;
    sb_prediction_t prediction;

    bool mass_set_valid, vel_set_valid;
    float mass_set, vel_set;
    int mass_step, vel_step;
} sb_ui_state_t;

void sb_ui_init(sb_ui_state_t *st);
unsigned sb_ui_time_scale(const sb_ui_state_t *st);
void sb_ui_viewport(unsigned screen_w, unsigned screen_h, sb_viewport_t *out);
bool sb_ui_layout_fits(const sb_viewport_t *vp);
bool sb_ui_saver_visible(const sb_saver_controls_t *controls, uint32_t now);
sb_saver_button_t sb_ui_saver_touch(sb_saver_controls_t *controls, const sb_viewport_t *vp,
                                    int x, int y, bool pressed, uint32_t now);
void sb_ui_saver_center(const sb_viewport_t *vp, sb_saver_button_t control, int *x, int *y);
void sb_ui_saver_render(const sb_saver_controls_t *controls, const sb_viewport_t *vp,
                         sb_canvas_t *canvas, sb_saver_mode_t mode, uint32_t now);
bool sb_ui_control_center(const sb_ui_state_t *st, const sb_viewport_t *vp,
                          sb_ui_hit_t hit, int *x, int *y);
sb_camera_t sb_ui_camera(const sb_ui_state_t *st, const sb_viewport_t *vp);
void sb_ui_select(sb_ui_state_t *st, const sb_world_t *world, unsigned body);
void sb_ui_follow(sb_ui_state_t *st, const sb_world_t *world, float wall_dt);
int sb_ui_pick(const sb_ui_state_t *st, const sb_world_t *world, const sb_viewport_t *vp,
               int x, int y);

sb_ui_hit_t sb_ui_hit(const sb_ui_state_t *st, const sb_viewport_t *vp, int x, int y);
void sb_ui_touch(sb_ui_state_t *st, int x, int y, bool pressed, uint32_t now,
                  const sb_world_t *world, const sb_viewport_t *vp);
void sb_ui_hold(sb_ui_state_t *st, uint32_t now, const sb_world_t *world, const sb_viewport_t *vp);
void sb_ui_render(const sb_ui_state_t *st, sb_canvas_t *c, const sb_viewport_t *vp,
                  const sb_world_t *world, unsigned long long sim_us, unsigned fps);

#endif
