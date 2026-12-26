/* Neon Pinball Dungeon — game shell: unified input (multi-touch / keys / AI),
 * fixed-timestep scheduler, screen flow (title -> play -> clear -> card ->
 * next stage / result -> endless), UI animation state, public status.
 *
 * Pure C11. No malloc/free, no stdio, no math.h. All state is static.
 */
#include "npd_game.h"
#include "npd_sim.h"
#include "npd_render.h"
#include "npd_ui.h"
#include "npd_table_art.h"
#include "npd_math.h"
#include "npd_pixels.h"
#include <string.h>

/* Globals shared with the renderer / UI (read-only there). */
npd_sim_t npd_g_sim;
npd_ui_t npd_g_ui;
int npd_g_demo = 0;

/* Internal state. */
typedef struct {
    float x, y;
    float down_x, down_y;
    uint64_t down_us;
    uint8_t down;
    uint8_t active;
    int8_t key_src;     /* -1 none, else key code driving this slot */
} npd_touch_t;

static npd_touch_t g_touch[NPD_MAX_TOUCH];
static uint16_t g_fb[NPD_W * NPD_H];
static uint64_t g_now_us;
static uint64_t g_acc_us;
static uint64_t g_last_us;
static int g_inited;
static int g_pending_ticks;
static uint8_t g_space_launch;  /* space held and currently charging plunger */
static uint8_t g_key_left, g_key_right;
static uint8_t g_pause_prev;
static npd_sim_input_t g_input;
static uint32_t g_seed_counter = 0x13579BDFu;
static int g_restart_pending;
static int g_start_pending;
static int g_confirm_card;      /* card index currently being pressed (-1) */
static int g_demo_autoplay;     /* 1 while demo mode auto-plays a run */
static float g_demo_restart_t;
static int g_drag_id;           /* touch id holding the plunger drag (-1) */
static int g_launch_touched;    /* touch that started a launch press */

/* Mode timings */
#define NPD_DEMO_CARD_TIME 2.2f
#define NPD_DEMO_RESULT_TIME 7.0f

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */
static uint32_t next_seed(void)
{
    g_seed_counter = g_seed_counter * 1664525u + 1013904223u;
    return g_seed_counter ^ 0x9E3779B9u;
}

static int in_rect(int px, int py, float x0, float y0, float x1, float y1)
{
    return (float)px >= x0 && (float)px < x1 && (float)py >= y0 && (float)py < y1;
}

static void reset_touches(void)
{
    memset(g_touch, 0, sizeof(g_touch));
    for (int i = 0; i < NPD_MAX_TOUCH; ++i) g_touch[i].key_src = -1;
    g_key_left = g_key_right = 0;
    g_space_launch = 0;
    g_pause_prev = 0;
    g_confirm_card = -1;
    g_drag_id = -1;
    g_launch_touched = 0;
}

static void on_state_enter_ui(void)
{
    npd_g_ui.page_t = 0.f;
    npd_g_ui.card_in[0] = npd_g_ui.card_in[1] = npd_g_ui.card_in[2] = 0.f;
    npd_g_ui.card_in[0] = 0.f;
    npd_g_ui.result_t = 0.f;
    npd_g_ui.pause_t = 0.f;
    npd_g_ui.press_card = -1;
    npd_g_ui.hover_card = -1;
    npd_g_ui.hover_button = 0;
    g_confirm_card = -1;
}

static void start_run_internal(uint32_t seed, int demo)
{
    npd_sim_start_run(&npd_g_sim, seed, demo);
    npd_g_demo = demo ? 1 : 0;
    g_demo_autoplay = demo ? 1 : 0;
    g_demo_restart_t = 0.f;
    reset_touches();
    on_state_enter_ui();
    g_acc_us = 0;
}

static void enter_attract(void)
{
    npd_sim_start_attract(&npd_g_sim, next_seed());
    npd_g_demo = 0;
    g_demo_autoplay = 0;
    reset_touches();
    on_state_enter_ui();
    g_acc_us = 0;
}

static void leave_to_title(void)
{
    g_restart_pending = 0;
    g_start_pending = 0;
    enter_attract();
}

/* Snapshot of input while a pointer/key began. */
static void touch_sync_points(void)
{
    for (int i = 0; i < NPD_MAX_TOUCH; ++i) {
        npd_g_ui.touch_a[i] = g_touch[i].active ? 1.f : 0.f;
        npd_g_ui.touch_x[i] = g_touch[i].x;
        npd_g_ui.touch_y[i] = g_touch[i].y;
    }
}

static int touch_slot_for_id(int id)
{
    /* keep the raw id when it fits so tests / hosts can reason about slots */
    if (id >= 0 && id < NPD_MAX_TOUCH) return id;
    /* otherwise find any free slot, else reuse id % NPD_MAX_TOUCH */
    int base = (id & 0x7FFFFFFF) % NPD_MAX_TOUCH;
    for (int k = 0; k < NPD_MAX_TOUCH; ++k) {
        int s = (base + k) % NPD_MAX_TOUCH;
        if (!g_touch[s].active) return s;
    }
    return base;
}

/* ------------------------------------------------------------------ */
/* Init / lifecycle                                                    */
/* ------------------------------------------------------------------ */
void npd_game_init(uint64_t now_us)
{
    memset(&npd_g_sim, 0, sizeof(npd_g_sim));
    memset(&npd_g_ui, 0, sizeof(npd_g_ui));
    memset(&g_input, 0, sizeof(g_input));
    g_now_us = now_us;
    g_last_us = now_us;
    g_acc_us = 0;
    g_pending_ticks = 0;
    g_inited = 1;
    g_restart_pending = 0;
    g_start_pending = 0;
    g_seed_counter = 0x13579BDFu;
    enter_attract();
    (void)npd_table_art_load_stage(npd_g_sim.stage);
}

void npd_game_start_seed(uint32_t seed)
{
    start_run_internal(seed ? seed : next_seed(), 0);
}

void npd_game_start(void)
{
    start_run_internal(next_seed(), 0);
}

void npd_game_restart(void)
{
    start_run_internal(next_seed(), npd_g_sim.demo);
}

void npd_game_to_title(void)
{
    leave_to_title();
}

void npd_game_set_demo(int on)
{
    if (on) {
        npd_g_demo = 1;
        if (npd_g_sim.state == NPD_ST_TITLE) {
            start_run_internal(next_seed(), 1);
        } else {
            npd_g_sim.demo = 1;
            g_demo_autoplay = 1;
            g_demo_restart_t = 0.f;
        }
    } else {
        npd_g_demo = 0;
        g_demo_autoplay = 0;
        npd_g_sim.demo = 0;
    }
}

void npd_game_pause(int on)
{
    if (on) {
        if (npd_g_sim.state == NPD_ST_PLAY) {
            npd_g_sim.state = NPD_ST_PAUSE;
            npd_g_sim.state_t = 0.f;
            npd_g_ui.pause_t = 0.f;
        }
    } else if (npd_g_sim.state == NPD_ST_PAUSE) {
        npd_g_sim.state = NPD_ST_PLAY;
        npd_g_sim.state_t = 0.f;
        npd_g_ui.pause_t = 0.f;
    }
}

void npd_game_select_card(int index)
{
    if (npd_g_sim.state == NPD_ST_CARD && index >= 0 && index < 3) {
        npd_sim_choose_card(&npd_g_sim, index);
        on_state_enter_ui();
        g_acc_us = 0;
    }
}

void npd_game_continue_loop(void)
{
    if (npd_g_sim.state == NPD_ST_RESULT && npd_g_sim.win) {
        npd_sim_next_loop(&npd_g_sim);
        on_state_enter_ui();
        g_acc_us = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Button actions                                                      */
/* ------------------------------------------------------------------ */
static void activate_button(int id)
{
    switch (id) {
    case 1: /* 开始挑战 */
        start_run_internal(next_seed(), 0);
        break;
    case 2: /* 自动演示 */
        start_run_internal(next_seed(), 1);
        break;
    case 3: /* HUD pause */
        npd_game_pause(1);
        break;
    case 4: /* pause resume */
        npd_game_pause(0);
        break;
    case 5: /* pause restart */
        npd_game_restart();
        break;
    case 6: /* result restart */
        npd_game_restart();
        break;
    case 7: /* result / pause back to title */
        g_restart_pending = 0;
        enter_attract();
        break;
    case 8: /* result endless loop */
        npd_game_continue_loop();
        break;
    default:
        if (id >= 16 && id <= 18) npd_game_select_card(id - 16);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Touch input                                                         */
/* ------------------------------------------------------------------ */
void npd_game_hover(int x, int y)
{
    const int id = npd_ui_hit_test(&npd_g_sim, x, y);
    if (id >= 16) {
        npd_g_ui.hover_card = id - 16;
        npd_g_ui.hover_button = 0;
    } else {
        npd_g_ui.hover_card = -1;
        npd_g_ui.hover_button = id;
    }
}

void npd_game_touch_ex(uint64_t now_us, int id, int x, int y, int down)
{
    (void)now_us;
    if (id < 0) id = 0;
    const int slot = touch_slot_for_id(id);
    npd_touch_t *t = &g_touch[slot];

    if (down) {
        const int was_active = t->active;
        t->active = 1;
        t->down = 1;
        t->key_src = -1;
        t->x = (float)x;
        t->y = (float)y;
        if (!was_active) {
            t->down_x = (float)x;
            t->down_y = (float)y;
            t->down_us = now_us;
            /* page buttons (title / card / pause / result) */
            const int hit = npd_ui_hit_test(&npd_g_sim, x, y);
            if (hit != 0) {
                if (hit >= 16 && hit <= 18) {
                    g_confirm_card = hit - 16;
                } else {
                    npd_g_ui.hover_button = hit;
                    activate_button(hit);
                    if (g_touch[slot].active == 0) { touch_sync_points(); return; } /* page changed & reset */
                }
            } else if (npd_g_sim.state == NPD_ST_PLAY) {
                /* right-bottom corner on the plunger lane starts a drag launch */
                if (x >= 425 && y >= 690 && y <= 854) {
                    g_drag_id = id;
                    g_launch_touched = slot + 1;
                }
            }
        } else if (g_launch_touched == slot + 1) {
            /* update drag position */
        }
    } else {
        /* pointer up */
        if (g_launch_touched == slot + 1) {
            /* release a drag-plunger launch */
            g_drag_id = -1;
            g_launch_touched = 0;
            g_space_launch = 0;
            npd_g_sim.launch_release_req = 1;
        }
        if (g_confirm_card >= 0 && g_confirm_card < 3) {
            const int hit = npd_ui_hit_test(&npd_g_sim, x, y);
            if (hit == 16 + g_confirm_card) npd_game_select_card(g_confirm_card);
        }
        t->active = 0;
        t->down = 0;
        t->key_src = -1;
        g_confirm_card = -1;
    }
    touch_sync_points();
}

/* ------------------------------------------------------------------ */
/* Keyboard input                                                      */
/* ------------------------------------------------------------------ */
static void key_repeat_press(int key)
{
    /* Keys are edge-driven; repeated key-down events are ignored by the
     * key flags below, but we re-handle navigation/pause for convenience. */
    (void)key;
}

void npd_game_key(int key, int down)
{
    if (key >= 'a' && key <= 'z') key = key - 'a' + 'A';
    if (down) {
        switch (key) {
        case NPD_KEY_LEFT: case NPD_KEY_A:
            g_key_left = 1;
            break;
        case NPD_KEY_RIGHT: case NPD_KEY_D:
            g_key_right = 1;
            break;
        case NPD_KEY_SPACE: {
            key_repeat_press(key);
            if (npd_g_sim.state == NPD_ST_PLAY) {
                int has_held = 0;
                for (int i = 0; i < NPD_MAX_BALLS; ++i)
                    if (npd_g_sim.balls[i].active && npd_g_sim.balls[i].held) has_held = 1;
                if (has_held) {
                    g_space_launch = 1;
                } else {
                    /* nudge */
                    if (npd_g_sim.nudge_cd <= 0.f) {
                        npd_sim_input_t io;
                        memset(&io, 0, sizeof(io));
                        io.nudge = 1;
                        io.nudge_dir = 0.f;
                        npd_g_sim.nudge_cd = 1.1f;
                        npd_g_sim.shake = npd_maxf(npd_g_sim.shake, 5.f);
                        for (int i = 0; i < NPD_MAX_BALLS; ++i)
                            if (npd_g_sim.balls[i].active && !npd_g_sim.balls[i].held)
                                npd_g_sim.balls[i].vy -= 70.f;
                    }
                }
            }
            break;
        }
        case NPD_KEY_PAUSE: {
            if (npd_g_sim.state == NPD_ST_PLAY) npd_game_pause(1);
            else if (npd_g_sim.state == NPD_ST_PAUSE) npd_game_pause(0);
            break;
        }
        case NPD_KEY_ESC: {
            if (npd_g_sim.state == NPD_ST_PAUSE) npd_game_pause(0);
            else if (npd_g_sim.state == NPD_ST_PLAY) npd_game_pause(1);
            break;
        }
        case NPD_KEY_RESTART: {
            if (npd_g_sim.state == NPD_ST_PAUSE || npd_g_sim.state == NPD_ST_RESULT ||
                npd_g_sim.state == NPD_ST_PLAY)
                npd_game_restart();
            break;
        }
        case NPD_KEY_DEMO: {
            if (npd_g_sim.state == NPD_ST_TITLE) {
                start_run_internal(next_seed(), 1);
            } else {
                const int new_demo = npd_g_sim.demo ? 0 : 1;
                npd_game_set_demo(new_demo);
            }
            break;
        }
        case NPD_KEY_1: case NPD_KEY_2: case NPD_KEY_3: {
            const int idx = key - '1';
            if (npd_g_sim.state == NPD_ST_CARD) npd_game_select_card(idx);
            else if (npd_g_sim.state == NPD_ST_TITLE) {
                if (key == NPD_KEY_1) activate_button(1);
                else if (key == NPD_KEY_2) activate_button(2);
            }
            break;
        }
        case NPD_KEY_ENTER:
            if (npd_g_sim.state == NPD_ST_TITLE) activate_button(1);
            else if (npd_g_sim.state == NPD_ST_RESULT) activate_button(6);
            else if (npd_g_sim.state == NPD_ST_PAUSE) activate_button(4);
            break;
        default: break;
        }
    } else {
        switch (key) {
        case NPD_KEY_LEFT: case NPD_KEY_A: g_key_left = 0; break;
        case NPD_KEY_RIGHT: case NPD_KEY_D: g_key_right = 0; break;
        case NPD_KEY_SPACE:
            if (g_space_launch) {
                g_space_launch = 0;
                if (npd_g_sim.state == NPD_ST_PLAY) npd_g_sim.launch_release_req = 1;
            }
            break;
        default: break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Per-tick input composition                                          */
/* ------------------------------------------------------------------ */
static npd_sim_input_t build_input(void)
{
    npd_sim_input_t io;
    memset(&io, 0, sizeof(io));
    io.launch_charge = -1.f; /* means "no explicit charge from host" */

    if (npd_g_sim.state != NPD_ST_PLAY) return io;

    /* ---- direct touches ---- */
    int have_held_ball = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i)
        if (npd_g_sim.balls[i].active && npd_g_sim.balls[i].held) have_held_ball = 1;

    const int drag_slot = (g_drag_id >= 0) ? touch_slot_for_id(g_drag_id) : -1;
    int drag_active = 0;
    float drag_charge = 0.f;

    for (int i = 0; i < NPD_MAX_TOUCH; ++i) {
        npd_touch_t *t = &g_touch[i];
        if (!t->active || !t->down) continue;
        if (i == drag_slot) {
            drag_active = 1;
            /* pull down from the press point: 0..110 px maps to charge 0..1 */
            float dy = t->y - t->down_y;
            drag_charge = npd_clampf(dy / 110.f, 0.f, 1.f);
            continue;
        }
        if (i + 1 == g_launch_touched) { drag_active = 1; continue; }
        if (t->key_src >= 0) continue;
        /* In play: left half holds left flipper, right half holds right */
        if (t->x < 240.f) io.left = 1; else io.right = 1;
    }
    if (g_key_left) io.left = 1;
    if (g_key_right) io.right = 1;

    /* ---- plunger handling ---- */
    if (have_held_ball) {
        if (drag_active) {
            io.launch = 1;
            io.launch_charge = (float)((int)(drag_charge * 100.f)) / 100.f;
            if (io.launch_charge < 0.06f) io.launch_charge = 0.06f;
        } else if (g_space_launch) {
            io.launch = 1;
            io.launch_charge = -1.f; /* auto-ramp in sim */
        } else if (npd_g_sim.launch_release_req) {
            io.launch = 0;
        }
        npd_g_sim.launch_release_req = 0;
    } else {
        npd_g_sim.launch_release_req = 0;
    }

    /* Demo / AI input is injected inside npd_sim_tick() when s->demo is set. */
    return io;
}

/* ------------------------------------------------------------------ */
/* UI animation updates                                                */
/* ------------------------------------------------------------------ */
static void update_ui(float dt)
{
    npd_g_ui.time += dt;
    npd_g_ui.page_t += dt;
    npd_g_ui.button_pulse += dt;
    for (int i = 0; i < NPD_MAX_TOUCH; ++i)
        npd_g_ui.touch_a[i] = npd_maxf(0.f, npd_g_ui.touch_a[i] - dt * 2.5f);
    for (int i = 0; i < 3; ++i) {
        const float target = (npd_g_ui.hover_card == i) ? 1.f : 0.f;
        npd_g_ui.hover[i] += (target - npd_g_ui.hover[i]) * npd_minf(1.f, dt * 12.f);
        if (npd_g_sim.state == NPD_ST_CARD) {
            npd_g_ui.card_in[i] = npd_minf(1.f, npd_g_ui.card_in[i] + dt * 4.2f);
        } else {
            npd_g_ui.card_in[i] = 0.f;
        }
    }
    const float fgl = (npd_g_sim.flip[0].pressed || g_key_left) ? 1.f : 0.f;
    const float fgr = (npd_g_sim.flip[1].pressed || g_key_right) ? 1.f : 0.f;
    npd_g_ui.flip_glow[0] += (fgl - npd_g_ui.flip_glow[0]) * npd_minf(1.f, dt * 14.f);
    npd_g_ui.flip_glow[1] += (fgr - npd_g_ui.flip_glow[1]) * npd_minf(1.f, dt * 14.f);
    if (npd_g_sim.state == NPD_ST_CLEAR) {
        npd_g_ui.clear_glow = npd_minf(1.f, npd_g_ui.clear_glow + dt * 3.f);
    } else {
        npd_g_ui.clear_glow = 0.f;
    }
    if (npd_g_sim.state == NPD_ST_RESULT) npd_g_ui.result_t += dt;
    if (npd_g_sim.state == NPD_ST_PAUSE) npd_g_ui.pause_t += dt;
    if (npd_g_ui.flash_alpha > 0.f) npd_g_ui.flash_alpha = npd_maxf(0.f, npd_g_ui.flash_alpha - dt * 2.2f);
}

/* ------------------------------------------------------------------ */
/* One fixed 60 Hz game tick                                           */
/* ------------------------------------------------------------------ */
static void game_tick_fixed(void)
{
    const float dt = 1.f / 60.f;
    npd_sim_t *s = &npd_g_sim;
    const uint8_t prev_state = s->state;

    if (s->state == NPD_ST_PAUSE) {
        update_ui(dt);
        return; /* simulation frozen */
    }
    if (s->state == NPD_ST_TITLE) {
        /* live attract gameplay runs behind the title overlay */
        npd_sim_input_t io;
        memset(&io, 0, sizeof(io));
        npd_sim_tick(s, &io);
        update_ui(dt);
        return;
    }
    if (s->state == NPD_ST_CARD) {
        npd_sim_input_t io;
        memset(&io, 0, sizeof(io));
        npd_sim_tick(s, &io);
        update_ui(dt);
        /* demo autoplay: pick a card after a short beat */
        if (g_demo_autoplay && s->state == NPD_ST_CARD && npd_g_ui.page_t > NPD_DEMO_CARD_TIME) {
            const int pick = npd_sim_choose_best_card(s);
            npd_game_select_card(pick);
            g_demo_restart_t = 0.f;
        }
        return;
    }
    if (s->state == NPD_ST_RESULT) {
        npd_sim_input_t io;
        memset(&io, 0, sizeof(io));
        npd_sim_tick(s, &io);
        update_ui(dt);
        if (g_demo_autoplay && npd_g_ui.result_t > NPD_DEMO_RESULT_TIME) {
            /* demo keeps cycling through fresh runs */
            start_run_internal(next_seed(), 1);
        }
        return;
    }

    /* PLAY or CLEAR */
    const npd_sim_input_t io = build_input();
    npd_sim_tick(s, &io);
    update_ui(dt);

    if (prev_state != s->state && (s->state == NPD_ST_CLEAR || s->state == NPD_ST_CARD ||
                                   s->state == NPD_ST_RESULT)) {
        on_state_enter_ui();
    }
}

/* deterministic single step used by headless tools / tests */
void npd_game_advance_frame(void)
{
    if (!g_inited) npd_game_init(0);
    game_tick_fixed();
}

/* ------------------------------------------------------------------ */
/* Tick with real-time accumulator                                     */
/* ------------------------------------------------------------------ */
void npd_game_tick(uint64_t now_us)
{
    if (!g_inited) { npd_game_init(now_us); return; }
    if (now_us < g_last_us) { g_last_us = now_us; g_acc_us = 0; }
    uint64_t delta = now_us - g_last_us;
    g_last_us = now_us;
    g_now_us = now_us;
    if (delta > 250000u) delta = 250000u; /* clamp stalls (device sleep / browser tab) */
    g_acc_us += delta;
    const uint64_t step_us = 16667u;
    int guard = 0;
    while (g_acc_us >= step_us && guard < 8) {
        game_tick_fixed();
        g_acc_us -= step_us;
        guard++;
    }
    if (guard >= 8) g_acc_us = 0;
    touch_sync_points();
}

/* ------------------------------------------------------------------ */
/* Render & status                                                     */
/* ------------------------------------------------------------------ */
void npd_game_render(uint16_t *fb, uint32_t stride)
{
    if (!g_inited) npd_game_init(0);
    npd_render_frame(fb, stride);
}

const uint16_t *npd_game_fb(void)
{
    return g_fb;
}

npd_sim_t *npd_game_sim(void)
{
    return &npd_g_sim;
}

npd_ui_t *npd_game_ui(void)
{
    return &npd_g_ui;
}

int npd_game_demo_flag(void)
{
    return npd_g_demo;
}

void npd_game_status(npd_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    const npd_sim_t *s = &npd_g_sim;
    out->state = (int32_t)s->state;
    out->stage = (int32_t)s->stage;
    out->loop = (int32_t)s->loop;
    out->score = (int32_t)s->score;
    out->combo = (int32_t)s->combo;
    out->max_combo = (int32_t)s->max_combo;
    out->mult_x10 = (int32_t)(s->mult * 10.f + 0.5f);
    out->lives = (int32_t)s->lives;
    out->kills = (int32_t)s->kills;
    int32_t mask = 0;
    for (int i = 0; i < NPD_MOD_COUNT; ++i) if (s->mods[i] > 0) mask |= (1 << i);
    out->mods_mask = mask;
    out->demo = npd_g_demo;
    out->win = (int32_t)s->win;
    for (int i = 0; i < 3; ++i) out->cards[i] = (int32_t)s->cards[i];
    out->card_count = (int32_t)s->card_count;
    out->shield_charges = (int32_t)s->shield_charges;
    out->cannon_charge = (int32_t)s->cannon_charge;
    const npd_enemy_t *core = npd_sim_boss_core(s);
    out->boss_core_hp = core ? (int32_t)(core->hp + 0.5f) : 0;
    out->boss_core_max = core ? (int32_t)(core->max_hp + 0.5f) : 0;
    out->enemies_alive = (int32_t)npd_sim_core_enemies_alive(s);
    out->balls_active = (int32_t)npd_sim_active_balls(s);
    out->auto_shield = (int32_t)s->auto_shield;
    out->stage_progress = (int32_t)npd_sim_progress(s);
    out->frame = (int32_t)s->frame;
}
