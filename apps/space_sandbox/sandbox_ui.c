#include "sandbox_ui.h"

#include <math.h>
#include <stdio.h>

typedef struct { int x, y, w, h; } rect_t;

typedef struct {
    rect_t top, presets, bottom, editor, ammo;
    rect_t controls[SB_UI_HIT_COUNT];
} hud_layout_t;

static const unsigned times[SB_TIME_SCALE_COUNT] = {1u, 10u, 100u, 1000u, 10000u};
static const char *const time_names[SB_TIME_SCALE_COUNT] = {"1X", "10X", "100X", "1K", "10K"};
static const uint32_t hold_delay_us = 420000u;
static const float units_to_km_s = 7.91f;

static float clamp(float x, float low, float high)
{
    return x < low ? low : (x > high ? high : x);
}

static float length2(sb_vec3_t v)
{
    return v.x * v.x + v.y * v.y + v.z * v.z;
}

static bool in_rect(rect_t r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static bool overlaps(rect_t a, rect_t b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void layout(const sb_viewport_t *vp, bool inspector_open, hud_layout_t *l)
{
    const int x = vp->x, y = vp->y, w = (int)vp->w, h = (int)vp->h;
    l->top = (rect_t){x + 8, y + 7, w - 16, 45};
    l->bottom = (rect_t){x + 8, y + h - 60, w - 16, 52};
    l->editor = (rect_t){x + 8, l->bottom.y - 201, w - 16, 194};
    const int above = inspector_open ? l->editor.y : l->bottom.y;
    l->ammo = (rect_t){x + 8, above - 58, w - 16, 51};
    l->presets = (rect_t){x + 8, y + 58, 326, 98};
    for (int i = 0; i < SB_PRESET_COUNT; ++i) {
        l->controls[SB_UI_SOLAR_BUTTON + i] =
            (rect_t){x + 15 + (i % 3) * 105, y + 64 + (i / 3) * 44, 101, 42};
    }
    l->controls[SB_UI_PRESET_MENU] = (rect_t){x + 13, y + 11, 124, 37};
    l->controls[SB_UI_VIEW] = (rect_t){x + w - 87, y + 11, 74, 37};
    l->controls[SB_UI_SAVER] = (rect_t){x + 143, y + 11, 86, 37};

    const int right = x + w - 114;
    l->controls[SB_UI_ZOOM_IN] = (rect_t){right, y + 69, 48, 37};
    l->controls[SB_UI_ZOOM_OUT] = (rect_t){right + 54, y + 69, 48, 37};
    l->controls[SB_UI_LAUNCH] = (rect_t){right, y + 112, 102, 37};
    l->controls[SB_UI_TRAIL] = (rect_t){right, y + 155, 102, 37};
    l->controls[SB_UI_HZ] = (rect_t){right, y + 198, 102, 37};
    static const int ammo_width[SB_AMMO_COUNT] = {66, 66, 76, 87, 67, 78};
    int ammo_x = l->ammo.x + 5;
    for (int i = 0; i < SB_AMMO_COUNT; ++i) {
        l->controls[SB_UI_AMMO_ROCK + i] = (rect_t){ammo_x, l->ammo.y + 5, ammo_width[i], 41};
        ammo_x += ammo_width[i] + 2;
    }

    const int bw = (l->bottom.w - 11) / 4;
    for (int i = 0; i < 4; ++i)
        l->controls[SB_UI_PAUSE + i] = (rect_t){x + 13 + i * bw, l->bottom.y + 6, bw - 3, 40};

    const int edit_y = l->editor.y + 8;
    const int chip_w = (l->editor.w - 98) / SB_UI_CHIPS;
    for (int i = 0; i < SB_UI_CHIPS; ++i)
        l->controls[SB_UI_CHIP0 + i] = (rect_t){x + 17 + i * chip_w, edit_y, chip_w - 4, 36};
    l->controls[SB_UI_STEP] = (rect_t){x + w - 89, edit_y, 70, 36};
    l->controls[SB_UI_ORBIT] = (rect_t){x + w - 263, edit_y + 42, 74, 34};
    l->controls[SB_UI_EXPLODE] = (rect_t){x + w - 185, edit_y + 42, 96, 34};
    l->controls[SB_UI_DEL] = (rect_t){x + w - 84, edit_y + 42, 66, 34};
    l->controls[SB_UI_MASS_SLIDER] = (rect_t){x + 204, edit_y + 100, w - 316, 35};
    l->controls[SB_UI_MASS_MINUS] = (rect_t){x + w - 103, edit_y + 100, 40, 35};
    l->controls[SB_UI_MASS_PLUS] = (rect_t){x + w - 57, edit_y + 100, 40, 35};
    l->controls[SB_UI_VEL_SLIDER] = (rect_t){x + 204, edit_y + 144, w - 316, 35};
    l->controls[SB_UI_VEL_MINUS] = (rect_t){x + w - 103, edit_y + 144, 40, 35};
    l->controls[SB_UI_VEL_PLUS] = (rect_t){x + w - 57, edit_y + 144, 40, 35};
}

void sb_ui_init(sb_ui_state_t *st)
{
    *st = (sb_ui_state_t){.trails_on = true, .preset = SB_PRESET_SOLAR,
        .min_distance = .37f, .distance = 5.5f};
}

unsigned sb_ui_time_scale(const sb_ui_state_t *st)
{
    return times[st->time_scale_index];
}

void sb_ui_viewport(unsigned w, unsigned h, sb_viewport_t *out)
{
    *out = (sb_viewport_t){.x = 0, .y = 0, .w = w, .h = h};
}

bool sb_ui_layout_fits(const sb_viewport_t *vp)
{
    for (int edit = 0; edit <= 1; ++edit) {
        hud_layout_t l;
        layout(vp, edit != 0, &l);
        if (overlaps(l.ammo, l.top) || overlaps(l.ammo, l.presets) ||
            overlaps(l.ammo, l.bottom) || (edit && overlaps(l.ammo, l.editor)))
            return false;
        for (int i = SB_UI_SOLAR_BUTTON; i < SB_UI_HIT_COUNT; ++i) {
            if (!edit && i > SB_UI_EDIT && i <= SB_UI_DEL)
                continue;
            const rect_t a = l.controls[i];
            if (a.w < 25 || a.h < 25 || a.x < vp->x || a.y < vp->y ||
                a.x + a.w > vp->x + (int)vp->w || a.y + a.h > vp->y + (int)vp->h)
                return false;
            for (int j = i + 1; j < SB_UI_HIT_COUNT; ++j) {
                if (!edit && j > SB_UI_EDIT && j <= SB_UI_DEL)
                    continue;
                if (overlaps(a, l.controls[j]))
                    return false;
            }
        }
    }
    return true;
}

bool sb_ui_control_center(const sb_ui_state_t *st, const sb_viewport_t *vp,
                          sb_ui_hit_t hit, int *x, int *y)
{
    if (hit < SB_UI_SOLAR_BUTTON || hit >= SB_UI_HIT_COUNT)
        return false;
    hud_layout_t l;
    layout(vp, st->inspector_open, &l);
    const rect_t r = l.controls[hit];
    *x = r.x + r.w / 2;
    *y = r.y + r.h / 2;
    return true;
}

sb_camera_t sb_ui_camera(const sb_ui_state_t *st, const sb_viewport_t *vp)
{
    return sb_camera_orbit(st->focus, st->yaw, st->pitch, st->distance, vp);
}

void sb_ui_select(sb_ui_state_t *st, const sb_world_t *world, unsigned body)
{
    if (body >= world->count)
        return;
    const sb_body_t *b = &world->bodies[body];
    st->focus_id = b->id;
    st->selected_body = body;
    st->min_distance = fmaxf(.37f, 1.55f * sb_body_render_radius(b));
    st->follow_offset = (sb_vec3_t){st->focus.x - b->pos.x, st->focus.y - b->pos.y,
                                   st->focus.z - b->pos.z};
}

void sb_ui_follow(sb_ui_state_t *st, const sb_world_t *world, float wall_dt)
{
    if (!world->count) {
        st->focus_id = 0;
        st->selected_body = 0;
        st->min_distance = .37f;
        return;
    }
    int i = sb_find_body(world, st->focus_id);
    if (i < 0) {
        unsigned heavy = 0;
        for (unsigned j = 1; j < world->count; ++j)
            if (world->bodies[j].mass > world->bodies[heavy].mass)
                heavy = j;
        sb_ui_select(st, world, heavy);
        i = (int)heavy;
    }
    st->selected_body = (unsigned)i;
    const sb_body_t *b = &world->bodies[i];
    const float f = 1.0f - clamp(wall_dt / (.132f + wall_dt), 0, 1);
    st->follow_offset.x *= f;
    st->follow_offset.y *= f;
    st->follow_offset.z *= f;
    if (length2(st->follow_offset) < 0.000004f)
        st->follow_offset = (sb_vec3_t){0};
    st->focus = (sb_vec3_t){b->pos.x + st->follow_offset.x, b->pos.y + st->follow_offset.y,
                            b->pos.z + st->follow_offset.z};
    st->min_distance = fmaxf(.37f, 1.55f * sb_body_render_radius(b));
    if (st->distance < st->min_distance)
        st->distance = st->min_distance;
}

int sb_ui_pick(const sb_ui_state_t *st, const sb_world_t *world, const sb_viewport_t *vp,
               int x, int y)
{
    if (!in_rect((rect_t){vp->x, vp->y, (int)vp->w, (int)vp->h}, x, y))
        return -1;
    sb_view_t v;
    const sb_camera_t cam = sb_ui_camera(st, vp);
    sb_view_build(&cam, &v);
    const float fx = (2.0f * (x - vp->x + .5f) / vp->w - 1.0f) * v.tan_half * v.aspect;
    const float fy = (1.0f - 2.0f * (y - vp->y + .5f) / vp->h) * v.tan_half;
    const float a = 1.0f + fx * fx + fy * fy;
    int pick = -1, nearby = -1;
    float best = 1e30f, best_nearby = 1e30f;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        float cx, cy, cz;
        sb_view_local(&v, b->pos, &cx, &cy, &cz);
        const float along = fx * cx + fy * cy + cz;
        if (along <= 0.0f)
            continue;
        const float offset = fmaxf(0.0f, cx * cx + cy * cy + cz * cz - along * along / a);
        const float radius = sb_body_render_radius(b);
        const float rr = radius * radius;
        if (offset <= rr) {
            const float t = along / a - sqrtf((rr - offset) / a);
            if (t < best) {
                best = t;
                pick = (int)i;
            }
        } else {
            const float tol = cz * v.tan_half * 19.0f / vp->h;
            if (offset < tol * tol && cz < best_nearby) {
                best_nearby = cz;
                nearby = (int)i;
            }
        }
    }
    return pick >= 0 ? pick : nearby;
}

sb_ui_hit_t sb_ui_hit(const sb_ui_state_t *st, const sb_viewport_t *vp, int x, int y)
{
    hud_layout_t l;
    layout(vp, st->inspector_open, &l);
    if (st->hud_hidden)
        return in_rect(l.controls[SB_UI_VIEW], x, y) ? SB_UI_VIEW : SB_UI_SPACE;
    if (st->launch_armed && in_rect(l.ammo, x, y)) {
        for (int i = SB_UI_AMMO_ROCK; i < SB_UI_HIT_COUNT; ++i)
            if (in_rect(l.controls[i], x, y))
                return (sb_ui_hit_t)i;
        return SB_UI_PANEL;
    }
    const int last = st->inspector_open ? SB_UI_DEL : SB_UI_EDIT;
    const int first = st->presets_open ? SB_UI_SOLAR_BUTTON : SB_UI_PRESET_MENU;
    for (int i = first; i <= last; ++i)
        if (in_rect(l.controls[i], x, y))
            return (sb_ui_hit_t)i;
    if (in_rect(l.top, x, y) || in_rect(l.bottom, x, y) ||
        (st->presets_open && in_rect(l.presets, x, y)) ||
        (st->inspector_open && in_rect(l.editor, x, y)))
        return SB_UI_PANEL;
    return SB_UI_SPACE;
}

static void update_slider(sb_ui_state_t *st, const sb_viewport_t *vp, int x)
{
    hud_layout_t l;
    layout(vp, st->inspector_open, &l);
    const rect_t r = l.controls[st->press_control];
    const float t = clamp((float)(x - r.x - 5) / (float)(r.w - 10), 0, 1);
    if (st->press_control == SB_UI_MASS_SLIDER) {
        st->mass_set_valid = true;
        st->mass_set = t;
        st->mass_step = 0;
    } else {
        st->vel_set_valid = true;
        st->vel_set = t;
        st->vel_step = 0;
    }
}

static void activate(sb_ui_state_t *st, const sb_world_t *world, const sb_viewport_t *vp, int x)
{
    const sb_ui_hit_t hit = st->press_control;
    if (hit >= SB_UI_SOLAR_BUTTON && hit <= SB_UI_EMPTY_BUTTON) {
        st->requested_preset = (sb_preset_t)(hit - SB_UI_SOLAR_BUTTON);
        st->pending_action = SB_UI_PRESET;
        st->presets_open = false;
        return;
    }
    if (hit >= SB_UI_AMMO_ROCK && hit <= SB_UI_AMMO_BHOLE) {
        st->ammo = (sb_ammo_t)(hit - SB_UI_AMMO_ROCK);
        return;
    }
    if (hit >= SB_UI_CHIP0 && hit <= SB_UI_CHIP5) {
        const unsigned i = (unsigned)(hit - SB_UI_CHIP0);
        if (i < st->chip_count)
            sb_ui_select(st, world, st->chip_body[i]);
        return;
    }
    switch (hit) {
    case SB_UI_PRESET_MENU: st->presets_open = !st->presets_open; break;
    case SB_UI_SAVER: st->pending_action = SB_UI_ENTER_SAVER; st->presets_open = false; break;
    case SB_UI_VIEW:
        st->hud_hidden = !st->hud_hidden;
        st->presets_open = false;
        break;
    case SB_UI_ZOOM_IN: st->distance = fmaxf(st->min_distance, st->distance / 1.22f); break;
    case SB_UI_ZOOM_OUT: st->distance = fminf(96.0f, st->distance * 1.22f); break;
    case SB_UI_LAUNCH: st->launch_armed = !st->launch_armed; break;
    case SB_UI_TRAIL: st->trails_on = !st->trails_on; break;
    case SB_UI_HZ: st->hz_on = !st->hz_on; break;
    case SB_UI_PAUSE: st->paused = !st->paused; break;
    case SB_UI_TIME: st->time_scale_index = (st->time_scale_index + 1) % SB_TIME_SCALE_COUNT; break;
    case SB_UI_RESET_BUTTON: st->pending_action = SB_UI_RESET; break;
    case SB_UI_EDIT: st->inspector_open = !st->inspector_open; break;
    case SB_UI_STEP: if (st->paused) st->pending_action = SB_UI_STEP_ONCE; break;
    case SB_UI_ORBIT: st->pending_action = SB_UI_CIRCULARIZE; break;
    case SB_UI_EXPLODE: st->pending_action = SB_UI_DESTROY; break;
    case SB_UI_DEL: st->pending_action = SB_UI_DELETE; break;
    case SB_UI_MASS_SLIDER:
    case SB_UI_VEL_SLIDER: update_slider(st, vp, x); break;
    case SB_UI_MASS_MINUS:
    case SB_UI_MASS_PLUS:
        st->mass_set_valid = true;
        st->mass_step = hit == SB_UI_MASS_PLUS ? 1 : -1;
        break;
    case SB_UI_VEL_MINUS:
    case SB_UI_VEL_PLUS:
        st->vel_set_valid = true;
        st->vel_step = hit == SB_UI_VEL_PLUS ? 1 : -1;
        break;
    default: break;
    }
}

static void update_launch(sb_ui_state_t *st, const sb_world_t *world, const sb_viewport_t *vp,
                          int x, int y)
{
    const int dx = x - st->start_x, dy = y - st->start_y;
    const float drag = sqrtf((float)(dx * dx + dy * dy));
    st->prediction.count = 0;
    if (drag < 7.0f || world->count >= SANDBOX_MAX_BODIES)
        return;
    const sb_camera_t cam = sb_ui_camera(st, vp);
    sb_view_t v;
    sb_view_build(&cam, &v);
    sb_view_unproject(&v, (float)(st->start_x - vp->x), (float)(st->start_y - vp->y),
                      vp->w, vp->h, st->focus, &st->launch_pos);
    sb_vec3_t moving = {0};
    const sb_ammo_profile_t *ammo = sb_ammo_profile(st->ammo);
    float strength = 0, circular = 0.6f;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *b = &world->bodies[i];
        const float r2 = fmaxf(.01f, length2((sb_vec3_t){st->launch_pos.x - b->pos.x,
            st->launch_pos.y - b->pos.y, st->launch_pos.z - b->pos.z}));
        const float field = b->mass / r2;
        if (field > strength) {
            strength = field;
            circular = sqrtf(SB_G * (b->mass + ammo->mass) / sqrtf(r2));
            moving = b->vel;
        }
    }
    const float k = fminf(2.8f, drag / 82.0f) * circular / drag;
    st->launch_vel = (sb_vec3_t){moving.x + (-dx * v.right[0] + dy * v.up[0]) * k,
        moving.y + (-dx * v.right[1] + dy * v.up[1]) * k,
        moving.z + (-dx * v.right[2] + dy * v.up[2]) * k};
    sb_predict_orbit_ammo(world, st->launch_pos, st->launch_vel, st->ammo, &st->prediction);
}

void sb_ui_hold(sb_ui_state_t *st, uint32_t now, const sb_world_t *world, const sb_viewport_t *vp)
{
    if (!st->hud_hidden && st->gesture == SB_GESTURE_TAP && st->press_blank &&
        now - st->press_time >= hold_delay_us) {
        st->gesture = SB_GESTURE_LAUNCH;
        st->interacting = true;
        update_launch(st, world, vp, st->last_x, st->last_y);
    }
}

static void update_move(sb_ui_state_t *st, const sb_viewport_t *vp, int x, int y)
{
    const sb_camera_t cam = sb_ui_camera(st, vp);
    sb_view_t view;
    sb_view_build(&cam, &view);
    sb_vec3_t from, to;
    sb_view_unproject(&view, (float)(st->start_x - vp->x), (float)(st->start_y - vp->y),
                      vp->w, vp->h, st->move_plane, &from);
    sb_view_unproject(&view, (float)(x - vp->x), (float)(y - vp->y),
                      vp->w, vp->h, st->move_plane, &to);
    st->move_target = (sb_vec3_t){st->move_plane.x + to.x - from.x,
        st->move_plane.y + to.y - from.y, st->move_plane.z + to.z - from.z};
    st->move_pending = true;
}

void sb_ui_touch(sb_ui_state_t *st, int x, int y, bool pressed, uint32_t now,
                  const sb_world_t *world, const sb_viewport_t *vp)
{
    if (!pressed) {
        if (st->gesture == SB_GESTURE_LAUNCH && st->prediction.count > 1)
            st->pending_action = SB_UI_FIRE;
        else if (st->gesture == SB_GESTURE_TAP || st->gesture == SB_GESTURE_LAUNCH) {
            const int target = sb_ui_pick(st, world, vp, st->start_x, st->start_y);
            if (target >= 0) {
                sb_ui_select(st, world, (unsigned)target);
                st->blank_tap_time = 0;
            } else if (st->gesture == SB_GESTURE_TAP && now - st->press_time < 320000u) {
                const int dx = st->start_x - st->blank_tap_x, dy = st->start_y - st->blank_tap_y;
                if (st->blank_tap_time && now - st->blank_tap_time < 300000u && dx * dx + dy * dy < 625) {
                    st->hud_hidden = !st->hud_hidden;
                    st->blank_tap_time = 0;
                } else {
                    st->blank_tap_time = now;
                    st->blank_tap_x = st->start_x;
                    st->blank_tap_y = st->start_y;
                }
            }
        }
        st->gesture = SB_GESTURE_IDLE;
        st->interacting = false;
        st->prediction.count = 0;
        return;
    }
    if (st->gesture == SB_GESTURE_IDLE) {
        st->press_control = sb_ui_hit(st, vp, x, y);
        st->start_x = st->last_x = x;
        st->start_y = st->last_y = y;
        st->press_time = now;
        if (st->press_control != SB_UI_SPACE) {
            st->gesture = SB_GESTURE_HUD;
            st->blank_tap_time = 0;
            activate(st, world, vp, x);
            return;
        }
        const int picked = sb_ui_pick(st, world, vp, x, y);
        st->press_blank = picked < 0;
        st->move_id = 0;
        if (picked >= 0 && st->inspector_open && !st->hud_hidden &&
            (unsigned)picked == st->selected_body) {
            st->move_id = world->bodies[picked].id;
            st->move_plane = world->bodies[picked].pos;
        }
        st->presets_open = false;
        st->gesture = st->launch_armed && !st->hud_hidden ? SB_GESTURE_LAUNCH : SB_GESTURE_TAP;
        st->interacting = st->gesture == SB_GESTURE_LAUNCH;
        return;
    }
    if (st->gesture == SB_GESTURE_HUD) {
        if (st->press_control == SB_UI_MASS_SLIDER || st->press_control == SB_UI_VEL_SLIDER)
            update_slider(st, vp, x);
        return;
    }

    sb_ui_hold(st, now, world, vp);
    const int dx = x - st->start_x, dy = y - st->start_y;
    if (st->gesture == SB_GESTURE_TAP && dx * dx + dy * dy >= 64) {
        st->blank_tap_time = 0;
        st->gesture = st->move_id ? SB_GESTURE_MOVE : SB_GESTURE_ROTATE;
        st->interacting = st->gesture == SB_GESTURE_MOVE;
    }
    if (st->gesture == SB_GESTURE_MOVE)
        update_move(st, vp, x, y);
    if (st->gesture == SB_GESTURE_ROTATE) {
        st->yaw += (float)(x - st->last_x) * .008f;
        st->pitch = clamp(st->pitch + (float)(y - st->last_y) * .006f, -1.43f, 1.43f);
    }
    if (st->gesture == SB_GESTURE_LAUNCH && (x != st->last_x || y != st->last_y))
        update_launch(st, world, vp, x, y);
    st->last_x = x;
    st->last_y = y;
}

static void glass(sb_canvas_t *c, rect_t r, int radius)
{
    sb_round_outline_alpha(c, r.x, r.y, r.w, r.h, radius, sb_rgb(2, 5, 9), 160,
                           sb_rgb(14, 28, 31), 147);
}

static void button(sb_canvas_t *c, rect_t r, const char *text, bool active, bool enabled)
{
    const uint16_t accent = sb_rgb(12, 58, 29);
    const uint16_t text_color = active ? accent : enabled ? sb_rgb(27, 57, 29) : sb_rgb(15, 30, 18);
    const uint16_t outline = active ? sb_rgb(12, 45, 29) : sb_rgb(13, 28, 31);
    sb_round_outline_alpha(c, r.x, r.y, r.w, r.h, 10, active ? sb_rgb(3, 18, 19) : sb_rgb(4, 9, 15),
                           active ? 208u : 137u, outline, active ? 230u : 148u);
    sb_text(c, r.x + (r.w - sb_text_width(text, 2)) / 2, r.y + (r.h - 14) / 2, text, 2, text_color);
}

static void slider(sb_canvas_t *c, rect_t r, float position)
{
    const int line = r.w - 16, left = r.x + 8, y = r.y + r.h / 2;
    sb_round_rect(c, left, y - 2, line, 4, 2, sb_rgb(10, 22, 26));
    const int filled = (int)(clamp(position, 0, 1) * (float)(line - 1));
    sb_round_rect(c, left, y - 2, filled, 4, 2, sb_rgb(10, 46, 28));
    sb_round_rect(c, left + filled - 4, y - 6, 9, 12, 4, sb_rgb(13, 58, 30));
}

static void inspector(const sb_ui_state_t *st, sb_canvas_t *c, const hud_layout_t *l,
                      const sb_world_t *world)
{
    glass(c, l->editor, 14);
    char label[24];
    for (unsigned i = 0; i < SB_UI_CHIPS; ++i) {
        const bool present = i < st->chip_count;
        const bool selected = present && st->chip_body[i] == st->selected_body;
        snprintf(label, sizeof(label), "#%u", i);
        button(c, l->controls[SB_UI_CHIP0 + i], label, selected, present);
    }
    button(c, l->controls[SB_UI_STEP], "STEP", false, st->paused);
    const sb_body_t empty = {0};
    const sb_body_t *b = st->selected_body < world->count ? &world->bodies[st->selected_body] : &empty;
    const float mass = b->mass;
    const float speed = sqrtf(length2(b->vel)) * units_to_km_s;
    const unsigned m = (unsigned)fminf(128000.0f, mass * 1000.0f + .5f);
    const unsigned v = (unsigned)fminf(9999.0f, speed * 10.0f + .5f);
    const uint16_t text = sb_rgb(25, 54, 28);
    const bool selected = b->mass > 0.0f;
    if (selected) {
        const unsigned temp = (unsigned)fminf(999999.0f, fmaxf(0.0f, b->temp_k + .5f));
        sb_text(c, l->editor.x + 13, l->editor.y + 49, sb_body_name(b), 2, text);
        snprintf(label, sizeof(label), "TEMP %uK", temp);
        sb_text(c, l->editor.x + 13, l->editor.y + 70, label, 2, sb_rgb(16, 47, 27));
    }
    button(c, l->controls[SB_UI_ORBIT], "ORBIT", false, selected && sb_orbit_primary(world, b->id) >= 0);
    button(c, l->controls[SB_UI_EXPLODE], "EXPLODE", false,
           selected && b->type != SB_TYPE_BLACKHOLE && !b->remnant);
    button(c, l->controls[SB_UI_DEL], "DEL", false, selected);
    const rect_t ms = l->controls[SB_UI_MASS_SLIDER], vs = l->controls[SB_UI_VEL_SLIDER];
    if (m < 1000u)
        snprintf(label, sizeof(label), "MASS 0.%03uE", m);
    else
        snprintf(label, sizeof(label), "MASS %u.%02uE", m / 1000u, (m % 1000u) / 10u);
    sb_text(c, l->editor.x + 13, ms.y + 11, label, 2, text);
    snprintf(label, sizeof(label), "VEL %u.%u KM/S", v / 10u, v % 10u);
    sb_text(c, l->editor.x + 13, vs.y + 11, label, 2, text);
    slider(c, ms, logf(fmaxf(SB_UI_MASS_MIN, mass) / SB_UI_MASS_MIN) /
                  logf(SB_UI_MASS_MAX / SB_UI_MASS_MIN));
    slider(c, vs, speed / (3.0f * units_to_km_s));
    button(c, l->controls[SB_UI_MASS_MINUS], "-", false, true);
    button(c, l->controls[SB_UI_MASS_PLUS], "+", false, true);
    button(c, l->controls[SB_UI_VEL_MINUS], "-", false, true);
    button(c, l->controls[SB_UI_VEL_PLUS], "+", false, true);
}

static void trajectory(const sb_ui_state_t *st, sb_canvas_t *c, const sb_viewport_t *vp,
                       const hud_layout_t *l)
{
    if (st->gesture != SB_GESTURE_LAUNCH)
        return;
    static const uint16_t color[] = {0x67afu, 0x56feu, 0xfd25u, 0xb3ffu};
    const unsigned count = st->prediction.count;
    const uint16_t ink = count ? color[st->prediction.kind] : color[SB_ORBIT_ELLIPTIC];
    sb_hline(c, st->start_x - 5, st->start_y, 11, ink);
    sb_vline(c, st->start_x, st->start_y - 5, 11, ink);
    if (count < 2)
        return;
    sb_view_t view;
    const sb_camera_t cam = sb_ui_camera(st, vp);
    sb_view_build(&cam, &view);
    float px = 0, py = 0, pz = 0;
    unsigned phase = 0;
    for (unsigned i = 0; i < count; ++i) {
        float x, y, z;
        sb_view_project(&view, st->prediction.points[i], vp->w, vp->h, &x, &y, &z);
        x += vp->x;
        y += vp->y;
        if (z > .03f && pz > .03f) {
            const float dx = x - px, dy = y - py;
            const float span = fmaxf(fabsf(dx), fabsf(dy));
            if (span > .5f && span < 290.0f) {
                const unsigned n = (unsigned)ceilf(span);
                const float k = 1.0f / (float)n;
                for (unsigned j = 1; j <= n; ++j) {
                    const float t = j * k;
                    const int sx = (int)(px + dx * t + .5f), sy = (int)(py + dy * t + .5f);
                    if ((phase++ & 7u) < 4u)
                        sb_rect_alpha(c, sx, sy, 2, 2, ink, 217);
                }
            }
        }
        px = x; py = y; pz = z;
    }
    char label[28];
    const unsigned v = (unsigned)fminf(9999.0f, 10.0f * units_to_km_s * sqrtf(length2(st->launch_vel)) + .5f);
    snprintf(label, sizeof(label), "V %u.%u KM/S", v / 10u, v % 10u);
    const int y = st->launch_armed ? l->ammo.y : (st->inspector_open ? l->editor.y : l->bottom.y);
    button(c, (rect_t){vp->x + 12, y - 39, 176, 32}, label, false, true);
}

void sb_ui_render(const sb_ui_state_t *st, sb_canvas_t *c, const sb_viewport_t *vp,
                  const sb_world_t *world, unsigned long long sim_us, unsigned fps)
{
    if (st->hud_hidden)
        return;
    hud_layout_t l;
    layout(vp, st->inspector_open, &l);
    trajectory(st, c, vp, &l);
    glass(c, l.top, 13);
    button(c, l.controls[SB_UI_PRESET_MENU], sb_preset_name(st->preset), st->presets_open, true);
    const rect_t menu = l.controls[SB_UI_PRESET_MENU];
    const int arrow_x = menu.x + menu.w - 16, arrow_y = menu.y + menu.h / 2 - 1;
    sb_hline(c, arrow_x, arrow_y, 7, sb_rgb(12, 45, 29));
    sb_hline(c, arrow_x + 1, arrow_y + 1, 5, sb_rgb(12, 45, 29));
    sb_hline(c, arrow_x + 2, arrow_y + 2, 3, sb_rgb(12, 45, 29));
    button(c, l.controls[SB_UI_VIEW], "VIEW", false, true);
    button(c, l.controls[SB_UI_SAVER], "SAVER", false, true);
    char label[24];
    const int status_end = l.controls[SB_UI_VIEW].x - 17;
    const uint16_t text = sb_rgb(22, 48, 28);
    if (fps)
        snprintf(label, sizeof(label), "%uFPS", fps > 99u ? 99u : fps);
    else
        snprintf(label, sizeof(label), "--FPS");
    sb_text_right(c, status_end, l.top.y + 6, label, 2, text, 0);
    const unsigned time = (unsigned)(sim_us / 1000000ull);
    snprintf(label, sizeof(label), "%02u:%02u", (time / 60u) % 100u, time % 60u);
    sb_text_right(c, status_end, l.top.y + 24, label, 2, text, 0);
    if (st->presets_open) {
        glass(c, l.presets, 13);
        for (int i = 0; i < SB_PRESET_COUNT; ++i)
            button(c, l.controls[SB_UI_SOLAR_BUTTON + i], sb_preset_name((sb_preset_t)i),
                   (int)st->preset == i, true);
    }

    button(c, l.controls[SB_UI_ZOOM_IN], "+", false, st->distance > st->min_distance + .01f);
    button(c, l.controls[SB_UI_ZOOM_OUT], "-", false, st->distance < 95.9f);
    button(c, l.controls[SB_UI_LAUNCH], "LAUNCH", st->launch_armed || st->gesture == SB_GESTURE_LAUNCH, true);
    button(c, l.controls[SB_UI_TRAIL], "TRAIL", st->trails_on, true);
    button(c, l.controls[SB_UI_HZ], "HZ", st->hz_on, true);
    if (st->launch_armed) {
        glass(c, l.ammo, 13);
        for (int i = 0; i < SB_AMMO_COUNT; ++i)
            button(c, l.controls[SB_UI_AMMO_ROCK + i], sb_ammo_profile((sb_ammo_t)i)->name,
                   (int)st->ammo == i, world->count < SANDBOX_MAX_BODIES);
    }

    if (st->inspector_open)
        inspector(st, c, &l, world);
    glass(c, l.bottom, 13);
    button(c, l.controls[SB_UI_PAUSE], st->paused ? "RUN" : "PAUSE", st->paused, true);
    button(c, l.controls[SB_UI_TIME], time_names[st->time_scale_index], st->time_scale_index != 0, true);
    button(c, l.controls[SB_UI_RESET_BUTTON], "RESET", false, true);
    button(c, l.controls[SB_UI_EDIT], "EDIT", st->inspector_open, true);
}

static rect_t saver_panel(const sb_viewport_t *vp)
{
    const int width = vp->w > 414u ? 390 : (int)vp->w - 24;
    return (rect_t){vp->x + ((int)vp->w - width) / 2, vp->y + (int)vp->h - 66, width, 49};
}

static rect_t saver_button(rect_t panel, sb_saver_button_t control)
{
    const int size = (panel.w - 12) / 4;
    return (rect_t){panel.x + 6 + (control - SB_SAVER_BUTTON_CHAOS) * size,
                    panel.y + 6, size - 3, 37};
}

static sb_saver_button_t saver_hit(const sb_viewport_t *vp, int x, int y)
{
    const rect_t panel = saver_panel(vp);
    for (int i = SB_SAVER_BUTTON_CHAOS; i <= SB_SAVER_BUTTON_EXIT; ++i) {
        if (in_rect(saver_button(panel, (sb_saver_button_t)i), x, y))
            return (sb_saver_button_t)i;
    }
    return SB_SAVER_BUTTON_NONE;
}

bool sb_ui_saver_visible(const sb_saver_controls_t *controls, uint32_t now)
{
    return controls->shown && now - controls->shown_at < 3000000u;
}

sb_saver_button_t sb_ui_saver_touch(sb_saver_controls_t *controls, const sb_viewport_t *vp,
                                    int x, int y, bool pressed, uint32_t now)
{
    if (pressed) {
        controls->last_x = x;
        controls->last_y = y;
        if (!controls->down) {
            controls->down = true;
            controls->moved = false;
            controls->x = x;
            controls->y = y;
            controls->down_at = now;
            controls->selected = sb_ui_saver_visible(controls, now)
                ? saver_hit(vp, x, y) : SB_SAVER_BUTTON_NONE;
        } else {
            const int dx = x - controls->x, dy = y - controls->y;
            controls->moved |= dx * dx + dy * dy > 144;
        }
        return SB_SAVER_BUTTON_NONE;
    }
    if (!controls->down)
        return SB_SAVER_BUTTON_NONE;
    controls->down = false;
    /* GT9xx signals all fingers up with a negative-coordinate marker. */
    if (x < 0 && y < 0) {
        x = controls->last_x;
        y = controls->last_y;
    }
    const int dx = x - controls->x, dy = y - controls->y;
    if (controls->moved || dx * dx + dy * dy > 144 || now - controls->down_at > 340000u)
        return SB_SAVER_BUTTON_NONE;
    const bool visible = sb_ui_saver_visible(controls, now);
    controls->shown = true;
    controls->shown_at = now;
    return visible && controls->selected == saver_hit(vp, x, y)
        ? controls->selected : SB_SAVER_BUTTON_NONE;
}

void sb_ui_saver_center(const sb_viewport_t *vp, sb_saver_button_t control, int *x, int *y)
{
    const rect_t r = saver_button(saver_panel(vp), control);
    *x = r.x + r.w / 2;
    *y = r.y + r.h / 2;
}

void sb_ui_saver_render(const sb_saver_controls_t *controls, const sb_viewport_t *vp,
                         sb_canvas_t *canvas, sb_saver_mode_t mode, uint32_t now)
{
    if (!sb_ui_saver_visible(controls, now))
        return;
    const rect_t panel = saver_panel(vp);
    static const char *const names[] = {"CHAOS", "3BODY", "NEXT", "EXIT"};
    glass(canvas, panel, 12);
    const sb_saver_button_t active = mode == SB_SAVER_3BODY ? SB_SAVER_BUTTON_3BODY : SB_SAVER_BUTTON_CHAOS;
    for (int i = SB_SAVER_BUTTON_CHAOS; i <= SB_SAVER_BUTTON_EXIT; ++i)
        button(canvas, saver_button(panel, (sb_saver_button_t)i), names[i - SB_SAVER_BUTTON_CHAOS],
               i == (int)active, true);
}
