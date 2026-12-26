/* Neon Pinball Dungeon — simulation: 480 Hz rigid-body pinball + roguelike
 * dungeon loop + 8 build modules + 3 stages with multi-part boss.
 *
 * Pure C11. No malloc/free, no stdio, no math.h. Deterministic given seed.
 */
#include "npd_sim.h"
#include "npd_math.h"
#include "npd_pixels.h"
#include <string.h>

#define DT (1.0f / 60.0f)
#define GRAV 740.0f
#define WALL_E 0.62f
#define BALL_R0 NPD_BALL_R
#define DRAIN_LINE 842.0f
#define LANE_FLOOR 812.0f
#define GATE_Y 322.0f
#define FLIP_BASE_R (NPD_FLIP_THICK * 0.5f)
#define RING_BOOST 980.0f
#define VORTEX_R 100.0f
#define VORTEX_REACH 134.0f

static float vlen(float x, float y);
static int allow_orbit_ball(const npd_ball_t *b);
static void add_cannon_hit(npd_sim_t *s);
static int speed_ge(const npd_ball_t *b, float threshold);
static float ball_radius_for(const npd_sim_t *s);
static npd_ball_t *spawn_ball(npd_sim_t *s, float x, float y, float vx, float vy, int ghost);
static void explode_barrel(npd_sim_t *s, int idx, int depth);
enum { HIT_NORMAL, HIT_CRIT, HIT_PERFECT };

static int speed_crit(int level, float speed)
{
    return level && speed >= (level >= 3 ? 560.f : level == 2 ? 740.f : 900.f);
}

static void apply_damage(npd_sim_t *s, int idx, float dmg, float px, float py,
                         float dirx, float diry, float speed, int force_crit,
                         int allow_proc, int depth);
static void proc_chain_from(npd_sim_t *s, float ex, float ey, int src_idx, int depth);
static void proc_fire_from(npd_sim_t *s, float x, float y, float factor);
static void launch_held_ball(npd_sim_t *s, float charge);
static void enter_clear(npd_sim_t *s);
static void handle_no_balls(npd_sim_t *s);
static void build_cards(npd_sim_t *s);
static void spawn_multiball(npd_sim_t *s);

/* ================================================================== */
/* Small helpers                                                       */
/* ================================================================== */
static float sqf(float x) { return x * x; }
static float dist2(float ax, float ay, float bx, float by)
{
    const float dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}
static float vlen(float x, float y) { return npd_sqrt(x * x + y * y); }
static void vnorm(float *x, float *y)
{
    const float l = npd_sqrt(*x * *x + *y * *y);
    if (l > 1e-5f) { *x /= l; *y /= l; } else { *x = 0.f; *y = -1.f; }
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void str_copy(char *dst, const char *src, int cap)
{
    int i = 0;
    while (src[i] && i < cap - 1) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}
static int str_len(const char *s) { int n = 0; while (s[n]) ++n; return n; }
static void str_append(char *dst, const char *src, int cap)
{
    int n = str_len(dst), i = 0;
    while (src[i] && n < cap - 1) dst[n++] = src[i++];
    dst[n] = '\0';
}
static void str_append_u32(char *dst, uint32_t v, int cap)
{
    char tmp[12];
    int n = 0;
    if (v == 0) { tmp[n++] = '0'; }
    while (v > 0 && n < 11) { tmp[n++] = (char)('0' + (int)(v % 10u)); v /= 10u; }
    for (int i = n - 1; i >= 0; --i) {
        int l = str_len(dst);
        if (l < cap - 1) { dst[l] = tmp[i]; dst[l + 1] = '\0'; }
    }
}
static void str_append_int(char *dst, int v, int cap)
{
    if (v < 0) { str_append(dst, "-", cap); v = -v; }
    str_append_u32(dst, (uint32_t)v, cap);
}

/* ================================================================== */
/* RNG                                                                 */
/* ================================================================== */
uint32_t npd_sim_rand(npd_sim_t *s)
{
    uint32_t x = s->rng;
    if (x == 0u) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng = x;
    return x;
}
float npd_sim_randf(npd_sim_t *s)
{
    return (float)(npd_sim_rand(s) >> 8) * (1.0f / 16777216.0f);
}
static float rand_range(npd_sim_t *s, float a, float b) { return a + (b - a) * npd_sim_randf(s); }

/* ================================================================== */
/* Text tables                                                         */
/* ================================================================== */
const char *npd_stage_name(int stage)
{
    static const char *names[3] = { "炽铁熔炉", "极寒晶渊", "血月王座" };
    return names[stage < 0 ? 0 : (stage > 2 ? 2 : stage)];
}
const char *npd_stage_subtitle(int stage)
{
    static const char *subs[3] = { "STAGE 1 · IRON FOUNDRY", "STAGE 2 · FROST ABYSS", "STAGE 3 · BLOOD MOON" };
    return subs[stage < 0 ? 0 : (stage > 2 ? 2 : stage)];
}
const char *npd_mod_name(int mod)
{
    static const char *names[NPD_MOD_COUNT] = {
        "烈焰爆裂", "链式雷电", "棱镜分裂", "重装泰坦",
        "激光护盾", "超频暴击", "磁力核心", "双板电磁炮"
    };
    if (mod < 0 || mod >= NPD_MOD_COUNT) return "";
    return names[mod];
}
const char *npd_mod_tag(int mod)
{
    static const char *tags[NPD_MOD_COUNT] = {
        "烈焰", "雷电", "分裂", "泰坦", "护盾", "暴击", "磁力", "电磁"
    };
    if (mod < 0 || mod >= NPD_MOD_COUNT) return "";
    return tags[mod];
}
const char *npd_mod_desc(int mod, int level)
{
    static const char *desc[NPD_MOD_COUNT][3] = {
        { "命中触发 75px 烈焰溅射，灼烧全场敌人",
          "溅射扩至 90px，烈焰伤害大幅提升",
          "溅射扩至 105px，化身焚天烈焰" },
        { "撞击弹射 2 个敌人，释放链式闪电",
          "闪电弹射 3 个敌人，伤害提升",
          "闪电弹射 4 个敌人，天雷连锁" },
        { "每 8 连击分裂 1 颗幽影球，最多 6 球",
          "每 6 连击分裂 1 颗幽影球",
          "每 4 连击分裂 1 颗幽影球，狂潮不止" },
        { "球体 +15%，伤害 ×2，顿帧震屏更强",
          "球体更大，伤害 ×2.3，碾压一切",
          "球体最大，伤害 ×2.6，重力出击" },
        { "双板间展开 1 层激光护盾，命中 8 次充能",
          "护盾升至 2 层，命中 8 次充能",
          "护盾升至 3 层，固若金汤" },
        { "高速球进入白金暴击，造成 3 倍伤害",
          "暴击阈值降低，3.3 倍伤害 + 冲击波",
          "极速暴击常驻，3.6 倍伤害 + 超载冲击" },
        { "弹球微微追踪敌人，扩大挡板甜蜜点",
          "追踪力与甜蜜点进一步增强",
          "强磁牵引，挡板化作磁铁" },
        { "每 10 次撞击充能，双板齐按发射巨炮",
          "每 9 次撞击充能，炮击伤害提升",
          "每 8 次撞击充能，电磁巨炮贯穿全场" }
    };
    if (mod < 0 || mod >= NPD_MOD_COUNT) return "";
    int lv = level < 1 ? 1 : (level > 3 ? 3 : level);
    return desc[mod][lv - 1];
}

/* ================================================================== */
/* FX pools                                                            */
/* ================================================================== */
static void fx_particle(npd_sim_t *s, float x, float y, float vx, float vy,
                        float life, float size, uint16_t color, int kind)
{
    for (int k = 0; k < NPD_MAX_PARTICLES; ++k) {
        npd_particle_t *p = &s->particles[(s->particle_cursor + (uint16_t)k) % NPD_MAX_PARTICLES];
        if (!p->active) {
            s->particle_cursor = (uint16_t)((s->particle_cursor + (uint16_t)k + 1u) % NPD_MAX_PARTICLES);
            p->x = x; p->y = y; p->vx = vx; p->vy = vy;
            p->life = life; p->max_life = life; p->size = size;
            p->color = color; p->kind = (uint8_t)kind; p->active = 1;
            return;
        }
    }
    /* pool full: overwrite round-robin */
    npd_particle_t *p = &s->particles[s->particle_cursor % NPD_MAX_PARTICLES];
    s->particle_cursor = (uint16_t)((s->particle_cursor + 1u) % NPD_MAX_PARTICLES);
    p->x = x; p->y = y; p->vx = vx; p->vy = vy;
    p->life = life; p->max_life = life; p->size = size;
    p->color = color; p->kind = (uint8_t)kind; p->active = 1;
}

static void fx_shock(npd_sim_t *s, float x, float y, float r0, float r1,
                     float life, float width, uint16_t color, int kind)
{
    for (int k = 0; k < NPD_MAX_SHOCKS; ++k) {
        npd_shock_t *p = &s->shocks[(s->shock_cursor + (uint16_t)k) % NPD_MAX_SHOCKS];
        if (!p->active) {
            s->shock_cursor = (uint16_t)((s->shock_cursor + (uint16_t)k + 1u) % NPD_MAX_SHOCKS);
            p->x = x; p->y = y; p->r = r0; p->r0 = r0; p->r1 = r1;
            p->life = life; p->max_life = life; p->width = width;
            p->color = color; p->kind = (uint8_t)kind; p->active = 1;
            return;
        }
    }
    npd_shock_t *p = &s->shocks[s->shock_cursor % NPD_MAX_SHOCKS];
    s->shock_cursor = (uint16_t)((s->shock_cursor + 1u) % NPD_MAX_SHOCKS);
    p->x = x; p->y = y; p->r = r0; p->r0 = r0; p->r1 = r1;
    p->life = life; p->max_life = life; p->width = width;
    p->color = color; p->kind = (uint8_t)kind; p->active = 1;
}

/* Prefer a free slot; if all are busy, reuse the one with the least life left. */
static void fx_floater(npd_sim_t *s, float x, float y, const char *text,
                       uint16_t color, int tier)
{
    npd_floater_t *f = 0;
    for (int k = 0; k < NPD_MAX_FLOATERS; ++k) {
        npd_floater_t *c = &s->floaters[(s->floater_cursor + (uint16_t)k) % NPD_MAX_FLOATERS];
        if (!c->active) { f = c; s->floater_cursor = (uint16_t)((s->floater_cursor + (uint16_t)k + 1u) % NPD_MAX_FLOATERS); break; }
    }
    if (!f) {
        int worst = 0;
        float worst_life = 1e9f;
        for (int k = 0; k < NPD_MAX_FLOATERS; ++k) {
            if (s->floaters[k].life < worst_life) { worst_life = s->floaters[k].life; worst = k; }
        }
        f = &s->floaters[worst];
        s->floater_cursor = (uint16_t)((s->floater_cursor + 1u) % NPD_MAX_FLOATERS);
    }
    f->x = clampf(x, 90.f, (float)NPD_W - 90.f);
    f->y = clampf(y, 84.f, (float)NPD_H - 110.f);
    f->vy = -48.f;
    f->life = 0.95f; f->max_life = 0.95f; f->scale = 1.f;
    f->color = color; f->tier = (uint8_t)tier; f->active = 1;
    str_copy(f->text, text, (int)sizeof(f->text));
}

static void fx_chain(npd_sim_t *s, const float *xs, const float *ys, int n)
{
    if (n > NPD_CHAIN_MAX) n = NPD_CHAIN_MAX;
    if (n < 2) return;
    npd_chain_t *c = &s->chains[s->chain_cursor % NPD_MAX_CHAINS];
    s->chain_cursor = (uint16_t)((s->chain_cursor + 1u) % NPD_MAX_CHAINS);
    for (int i = 0; i < n; ++i) { c->x[i] = xs[i]; c->y[i] = ys[i]; }
    c->n = (uint8_t)n;
    c->life = 0.24f; c->max_life = 0.24f;
    c->seed = (uint8_t)(npd_sim_rand(s) & 0xFFu);
    c->active = 1;
}

static void fx_light(npd_sim_t *s, float x, float y, float radius, float strength,
                     float life, uint16_t color)
{
    npd_light_t *l = &s->lights[s->light_cursor % NPD_MAX_LIGHTS];
    s->light_cursor = (uint16_t)((s->light_cursor + 1u) % NPD_MAX_LIGHTS);
    l->x = x; l->y = y; l->radius = radius; l->strength = strength;
    l->life = life; l->max_life = life; l->color = color; l->active = 1;
}

static void spark_burst(npd_sim_t *s, float x, float y, int n, float speed,
                        uint16_t color, float life, int kind, float bias_x, float bias_y)
{
    for (int i = 0; i < n; ++i) {
        float a = rand_range(s, 0.f, 6.2831853f);
        float sp = rand_range(s, 0.25f, 1.0f) * speed;
        fx_particle(s, x, y, npd_cos(a) * sp + bias_x, npd_sin(a) * sp + bias_y,
                    life * rand_range(s, 0.55f, 1.15f), rand_range(s, 1.4f, 3.4f),
                    color, kind);
    }
}

/* ================================================================== */
/* Table & stage setup                                                 */
/* ================================================================== */
static void sim_clear_dynamic(npd_sim_t *s)
{
    memset(s->balls, 0, sizeof(s->balls));
    memset(s->enemies, 0, sizeof(s->enemies));
    memset(s->emps, 0, sizeof(s->emps));
    memset(s->particles, 0, sizeof(s->particles));
    memset(s->shocks, 0, sizeof(s->shocks));
    memset(s->floaters, 0, sizeof(s->floaters));
    memset(s->chains, 0, sizeof(s->chains));
    memset(s->lights, 0, sizeof(s->lights));
    s->particle_cursor = s->shock_cursor = s->floater_cursor = 0;
    s->chain_cursor = s->light_cursor = 0;
    s->respawn_t = 0.f;
    s->boss_alive = 0;
    s->boss_started = 0;
    s->boss_barrel_t = 0.f;
    s->wave_hp = 0.f;
    s->boss_eye_open_t = 0.f;
    s->boss_phase = 0;
    s->boss_emp_t = 0.f;
    s->boss_repair_t = 0.f;
    s->boss_death_t = 0.f;
    s->boss_eye_cd = 0.f;
    s->vortex.active = 0;
    s->vortex.strength = 0.f;
    s->cannon_beam_t = 0.f;
    s->hitstop = 0.f;
    s->target_reset_t = 0.f;
    s->spawn_delay = 0.f;
    s->chain_cd = 0.f;
    s->hits_window = 0;
    s->cannon_lock = 1;
    s->prism_ball_spawned = 0;
    for (int i = 0; i < 3; ++i) {
        s->targets[i].up = 1; s->targets[i].down_t = 0.f; s->targets[i].flash = 0.f;
    }
    for (int i = 0; i < 3; ++i) { s->pads[i].flash = 0.f; s->pads[i].cd = 0.f; }
    for (int i = 0; i < 2; ++i) { s->slings[i].flash = 0.f; s->slings[i].cd = 0.f; }
    for (int i = 0; i < 3; ++i) { s->bumpers[i].flash = 0.f; s->bumpers[i].pulse = 0.f; }
}

static void setup_table(npd_sim_t *s)
{
    static const float bx[3] = { 140.f, 242.f, 344.f };
    static const float by[3] = { 352.f, 310.f, 352.f };
    for (int i = 0; i < 3; ++i) {
        s->bumpers[i].x = bx[i]; s->bumpers[i].y = by[i]; s->bumpers[i].r = NPD_BUMPER_R;
        s->bumpers[i].active = 1; s->bumpers[i].anim_t = (float)i * 1.7f;
    }
    for (int i = 0; i < 3; ++i) {
        s->targets[i].x = 44.f; s->targets[i].y = 404.f + (float)i * 52.f;
        s->targets[i].half_w = 9.f; s->targets[i].half_h = 14.f;
        s->targets[i].up = 1;
    }
    /* left slingshot */
    s->slings[0].x1 = 62.f;  s->slings[0].y1 = 620.f;
    s->slings[0].x2 = 74.f;  s->slings[0].y2 = 660.f;
    s->slings[0].x3 = 132.f; s->slings[0].y3 = 706.f;
    /* right slingshot: mirrored around x=223 */
    s->slings[1].x1 = 384.f; s->slings[1].y1 = 620.f;
    s->slings[1].x2 = 372.f; s->slings[1].y2 = 660.f;
    s->slings[1].x3 = 314.f; s->slings[1].y3 = 706.f;
    for (int i = 0; i < 2; ++i) {
        s->slings[i].cx = (s->slings[i].x1 + s->slings[i].x2 + s->slings[i].x3) / 3.f;
        s->slings[i].cy = (s->slings[i].y1 + s->slings[i].y2 + s->slings[i].y3) / 3.f;
    }
    /* orbit speed pads: R=205, angles -128, -90, -52 deg */
    static const float pa[3] = { -2.234f, -1.5708f, -0.9076f };
    for (int i = 0; i < 3; ++i) {
        s->pads[i].x = NPD_DOME_CX + 205.f * npd_cos(pa[i]);
        s->pads[i].y = NPD_DOME_CY + 205.f * npd_sin(pa[i]);
    }
    /* flippers */
    memset(s->flip, 0, sizeof(s->flip));
    npd_flipper_t *fl = &s->flip[0];
    fl->px = NPD_FLIP_L_X; fl->py = NPD_FLIP_L_Y; fl->len = NPD_FLIP_LEN; fl->thick = NPD_FLIP_THICK;
    fl->rest_angle = 27.f * NPD_PI / 180.f;
    fl->up_angle = -30.f * NPD_PI / 180.f;
    fl->angle = fl->rest_angle; fl->omega = 0.f; fl->dir = 0xFF; /* -1 */
    npd_flipper_t *fr = &s->flip[1];
    fr->px = NPD_FLIP_R_X; fr->py = NPD_FLIP_R_Y; fr->len = NPD_FLIP_LEN; fr->thick = NPD_FLIP_THICK;
    fr->rest_angle = NPD_PI - 27.f * NPD_PI / 180.f;
    fr->up_angle = NPD_PI + 30.f * NPD_PI / 180.f;
    fr->angle = fr->rest_angle; fr->omega = 0.f; fr->dir = 1;
}

static npd_enemy_t *add_enemy(npd_sim_t *s, int kind, float hx, float hy, float r, float hp)
{
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        npd_enemy_t *e = &s->enemies[i];
        if (!e->active || e->hp <= 0.f) {
            memset(e, 0, sizeof(*e));
            e->kind = (uint8_t)kind; e->hx = hx; e->hy = hy; e->x = hx; e->y = hy;
            e->r = r; e->hp = hp; e->max_hp = hp; e->active = 1;
            e->angle = 0.f; e->last_ball = -1; e->anim_t = rand_range(s, 0.f, 6.28f);
            return e;
        }
    }
    return 0;
}

/* The two vanguards transition in-place. Keep the live balls, combo,
 * remaining saves and plunger untouched when the guardian arrives. */
static void summon_boss(npd_sim_t *s)
{
    static const float guard_hp[] = {105, 138, 176};
    static const float heart_hp[] = {180, 240, 330};
    static const int spacing[] = {74, 80, 72};
    const int stage = s->stage;
    const float scale = 1.f + .35f * s->loop;
    for (int i = 0; i < 2; ++i) {
        int side = i ? 1 : -1;
        npd_enemy_t *e = add_enemy(s, i ? NPD_EK_BOSS_SHOULDER_R : NPD_EK_BOSS_SHOULDER_L,
                                   242 + side * spacing[stage], stage == 0 ? 208 : 220,
                                   32, guard_hp[stage] * scale);
        if (e) e->angle = e->angle0 = side * .6f;
    }
    add_enemy(s, NPD_EK_BOSS_CORE, 242, 232, 30, heart_hp[stage] * scale);
    s->wave_hp = (2 * guard_hp[stage] + heart_hp[stage]) * scale;
    s->boss_started = s->boss_alive = 1;
    s->boss_barrel_t = stage == 0 ? 1.6f : 0;
    s->boss_emp_t = stage == 1 ? 1.8f : 2.6f;
    s->boss_repair_t = 6.5f;
    if (stage == 1) {
        /* Lock the amplified well onto the engraved frost astrolabe. */
        s->vortex.x = 228;
        s->vortex.y = 460;
        s->vortex.strength = 1.65f;
    }
    fx_floater(s, 242, 416, "WARNING! BOSS", npd_rgb565(255, 134, 48), 3);
    fx_shock(s, 242, 232, 12, 134, .6f, 4, npd_rgb565(255, 198, 104), 0);
}

void npd_sim_start_stage(npd_sim_t *s, int stage)
{
    if (stage < 0) stage = 0;
    if (stage > 2) stage = 2;
    sim_clear_dynamic(s);
    setup_table(s);
    s->lanes = s->standups = s->lock_count = s->spinner_charge = 0;
    s->emp_side = s->lane_buttons = 0;
    s->flip_jam_t[0] = s->flip_jam_t[1] = 0;
    s->spinner_rate = s->spinner_phase = s->kick_flash = 0;
    s->saucer_x = 198.f;
    s->saucer_y = stage == 1 ? 362.f : 480.f;
    s->base_mult = 1.f;
    s->shield_cd = s->ball_save_t = s->demo_save_cd = s->lane_gate_t = 0;
    s->stage = (uint8_t)stage;
    s->state = s->attract ? NPD_ST_TITLE : NPD_ST_PLAY;
    s->state_t = 0.f;
    s->clear_t = 0.f;
    s->win = 0;
    s->slowmo_t = 0.f;
    s->time_scale = 1.f;
    s->combo = 0; s->combo_t = 0.f; s->mult = 1.f; s->mult_pop = 0.f;
    s->auto_shield = 0;
    s->launch_charge = 0.f;
    s->ai_launch_t = 0.f; s->ai_launch_phase = 0; s->ai_hold[0] = s->ai_hold[1] = 0.f;
    s->prev_launch = 0;
    s->shield_flash = 0.f;
    s->shield_recharging = s->shield_hits = 0;
    if (s->mods[NPD_MOD_SHIELD] > 0) {
        s->shield_max = s->mods[NPD_MOD_SHIELD];
        s->shield_charges = s->shield_max;
        s->shield_hits = 0; s->shield_recharging = 0;
    } else { s->shield_max = 0; s->shield_charges = 0; }
    if (s->mods[NPD_MOD_CANNON] > 0) {
        s->cannon_need = (uint8_t)(11 - s->mods[NPD_MOD_CANNON]);
        if (s->cannon_charge > s->cannon_need) s->cannon_charge = s->cannon_need;
        s->cannon_lock = 1;
    }
    s->hits_window = 0;

    const float scale = 1.f + 0.35f * (float)s->loop;
    if (stage == 0) {
        /* 4 patrol drones */
        add_enemy(s, NPD_EK_DRONE, 118.f, 416.f, 13.f, 26.f * scale);
        add_enemy(s, NPD_EK_DRONE, 354.f, 420.f, 13.f, 26.f * scale);
        add_enemy(s, NPD_EK_DRONE, 186.f, 562.f, 13.f, 26.f * scale);
        add_enemy(s, NPD_EK_DRONE, 290.f, 566.f, 13.f, 26.f * scale);
        /* 2 armored turrets (front armour, side crit) */
        npd_enemy_t *t = add_enemy(s, NPD_EK_TURRET, 82.f, 540.f, 19.f, 78.f * scale);
        if (t) { t->angle = 0.45f; t->angle0 = 0.45f; }
        t = add_enemy(s, NPD_EK_TURRET, 366.f, 540.f, 19.f, 78.f * scale);
        if (t) { t->angle = NPD_PI - 0.45f; t->angle0 = NPD_PI - 0.45f; }
        /* 2 plasma barrels */
        add_enemy(s, NPD_EK_BARREL, 146.f, 476.f, 15.f, 14.f);
        add_enemy(s, NPD_EK_BARREL, 330.f, 476.f, 15.f, 14.f);
    } else if (stage == 1) {
        s->vortex.x = 240.f; s->vortex.y = 500.f; s->vortex.r = VORTEX_R;
        s->vortex.angle = 0.f; s->vortex.strength = 1.f; s->vortex.active = 1;
        /* 3 heavy walkers */
        add_enemy(s, NPD_EK_WALKER, 134.f, 392.f, 18.f, 58.f * scale);
        add_enemy(s, NPD_EK_WALKER, 346.f, 392.f, 18.f, 58.f * scale);
        add_enemy(s, NPD_EK_WALKER, 232.f, 652.f, 18.f, 58.f * scale);
        /* 2 barrels */
        add_enemy(s, NPD_EK_BARREL, 84.f, 520.f, 15.f, 14.f);
        add_enemy(s, NPD_EK_BARREL, 362.f, 520.f, 15.f, 14.f);
        /* twin shield elites */
        npd_enemy_t *e = add_enemy(s, NPD_EK_ELITE, 116.f, 462.f, 20.f, 96.f * scale);
        if (e) { e->angle = 0.f; e->angle0 = 0.f; }
        e = add_enemy(s, NPD_EK_ELITE, 364.f, 462.f, 20.f, 96.f * scale);
        if (e) { e->angle = NPD_PI; e->angle0 = NPD_PI; }
    } else {
        summon_boss(s);
    }
    if (!s->boss_started) {
        for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
            if (s->enemies[i].active) s->wave_hp += s->enemies[i].max_hp;
    }
    s->spawn_delay = 1.0f;
    s->lives = s->lives < 1 ? 1 : s->lives;
    /* put a ball on the plunger */
    npd_ball_t *b = &s->balls[0];
    memset(b, 0, sizeof(*b));
    b->active = 1; b->held = 1; b->id = s->ball_id_seq++;
    b->r = ball_radius_for(s);
    b->x = NPD_LANE_X; b->y = NPD_LANE_FLOOR_Y - b->r;
    s->launch_charge = 0.f;
    if (s->attract) {
        s->lives = 9;
        s->auto_shield = 0;
    }
}

void npd_sim_reset(npd_sim_t *s, uint32_t seed)
{
    memset(s, 0, sizeof(*s));
    s->rng = seed ? seed : 0x1234567u;
    setup_table(s);
    s->state = NPD_ST_TITLE;
    s->lives = 3;
    s->time_scale = 1.f;
    s->cannon_need = 10;
    s->attract = 0; s->demo = 0;
}

void npd_sim_start_attract(npd_sim_t *s, uint32_t seed)
{
    uint32_t keep_rng = s->rng;
    if (seed) keep_rng = seed;
    npd_sim_reset(s, keep_rng);
    s->attract = 1;
    s->demo = 1;
    s->lives = 9;
    npd_sim_start_stage(s, 1);
}

void npd_sim_start_run(npd_sim_t *s, uint32_t seed, int demo)
{
    uint32_t r = seed ? seed : (s->rng ? s->rng : 0x51F15EEDu);
    npd_sim_reset(s, r);
    s->demo = demo ? 1 : 0;
    s->attract = 0;
    s->lives = 3;
    s->score = 0; s->combo = 0; s->max_combo = 0; s->kills = 0;
    s->total_hits = 0; s->damage_dealt = 0; s->impacts = 0; s->crits = 0;
    s->barrels_popped = 0; s->shields_saved = 0; s->run_time = 0.f;
    s->loop = 0; s->win = 0;
    npd_sim_start_stage(s, 0);
}

void npd_sim_next_loop(npd_sim_t *s)
{
    if (s->state != NPD_ST_RESULT || !s->win) return;
    uint8_t mods[NPD_MOD_COUNT];
    const uint8_t loop = (uint8_t)(s->loop + 1);
    const uint32_t keep_score = s->score;
    uint16_t keep_max_combo = s->max_combo, keep_kills = s->kills;
    uint32_t keep_damage = s->damage_dealt;
    uint16_t keep_barrels = s->barrels_popped, keep_saves = s->shields_saved;
    uint16_t keep_fire = s->fire_procs, keep_chain = s->chain_procs, keep_multi = s->multiballs;
    float keep_time = s->run_time;
    memcpy(mods, s->mods, sizeof(mods));
    npd_sim_start_run(s, s->rng ? s->rng : 0x51F15EEDu, s->demo);
    memcpy(s->mods, mods, sizeof(s->mods));
    s->loop = loop;
    s->score = keep_score;
    s->max_combo = keep_max_combo; s->kills = keep_kills;
    s->damage_dealt = keep_damage;
    s->barrels_popped = keep_barrels; s->shields_saved = keep_saves;
    s->fire_procs = keep_fire; s->chain_procs = keep_chain; s->multiballs = keep_multi;
    s->run_time = keep_time;
    s->lives = 3;
    npd_sim_start_stage(s, 0);
}

static void build_cards(npd_sim_t *s)
{
    int pool[NPD_MOD_COUNT];
    int n = 0;
    /* first pass: modules that can still level up */
    for (int i = 0; i < NPD_MOD_COUNT; ++i)
        if (s->mods[i] < NPD_MOD_MAX_LEVEL) pool[n++] = i;
    if (n < 3) {
        for (int i = 0; i < NPD_MOD_COUNT; ++i) {
            int has = 0;
            for (int k = 0; k < n; ++k) if (pool[k] == i) has = 1;
            if (!has) pool[n++] = i;
        }
    }
    /* shuffle */
    for (int i = n - 1; i > 0; --i) {
        int j = (int)(npd_sim_rand(s) % (uint32_t)(i + 1));
        int t = pool[i]; pool[i] = pool[j]; pool[j] = t;
    }
    for (int i = 0; i < 3; ++i) s->cards[i] = (uint8_t)pool[i];
    s->card_count = 3;
}

void npd_sim_choose_card(npd_sim_t *s, int card_index)
{
    if (s->state != NPD_ST_CARD || card_index < 0 || card_index >= (int)s->card_count) return;
    const int mod = s->cards[card_index];
    int lv = s->mods[mod];
    if (lv < NPD_MOD_MAX_LEVEL) lv += 1;
    s->mods[mod] = (uint8_t)lv;
    if (mod == NPD_MOD_TITAN) {
        for (int i = 0; i < NPD_MAX_BALLS; ++i) if (s->balls[i].active)
            s->balls[i].r = ball_radius_for(s);
    } else if (mod == NPD_MOD_SHIELD) {
        s->shield_max = (uint8_t)lv;
        s->shield_charges = s->shield_max;
        s->shield_hits = 0; s->shield_recharging = 0;
    } else if (mod == NPD_MOD_CANNON) {
        s->cannon_need = (uint8_t)(11 - lv);
        s->cannon_charge = 0;
        s->cannon_lock = 1;
    } else if (mod == NPD_MOD_PRISM) {
        s->prism_ball_spawned = 0;
    }
    int next_stage = (int)s->stage + 1;
    if (next_stage > 2) next_stage = 2;
    if (s->lives < 2) s->lives += 1;
    npd_sim_start_stage(s, next_stage);
    s->ai_launch_phase = 0; s->ai_launch_t = 0.f;
}

/* ================================================================== */
/* Queries                                                             */
/* ================================================================== */
int npd_sim_active_balls(const npd_sim_t *s)
{
    int n = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i) if (s->balls[i].active) ++n;
    return n;
}
static int is_core_kind(int k)
{
    return k == NPD_EK_DRONE || k == NPD_EK_TURRET || k == NPD_EK_BARREL ||
           k == NPD_EK_WALKER || k == NPD_EK_ELITE ||
           k == NPD_EK_BOSS_SHOULDER_L || k == NPD_EK_BOSS_SHOULDER_R || k == NPD_EK_BOSS_CORE;
}
int npd_sim_core_enemies_alive(const npd_sim_t *s)
{
    int n = 0;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
        if (s->enemies[i].active && s->enemies[i].hp > 0.f && is_core_kind(s->enemies[i].kind)) ++n;
    return n;
}
int npd_sim_total_enemies_alive(const npd_sim_t *s)
{
    int n = 0;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
        if (s->enemies[i].active && s->enemies[i].hp > 0.f) ++n;
    return n;
}
const npd_enemy_t *npd_sim_boss_core(const npd_sim_t *s)
{
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
        if (s->enemies[i].active && s->enemies[i].kind == NPD_EK_BOSS_CORE && s->enemies[i].hp > 0.f)
            return &s->enemies[i];
    return 0;
}
const npd_enemy_t *npd_sim_boss_shoulder(const npd_sim_t *s, int which)
{
    const int kind = which ? NPD_EK_BOSS_SHOULDER_R : NPD_EK_BOSS_SHOULDER_L;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
        if (s->enemies[i].active && s->enemies[i].kind == kind && s->enemies[i].hp > 0.f)
            return &s->enemies[i];
    return 0;
}
int npd_sim_find_enemy(const npd_sim_t *s, int kind)
{
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
        if (s->enemies[i].active && s->enemies[i].hp > 0.f && (int)s->enemies[i].kind == kind) return i;
    return -1;
}
int npd_sim_progress(const npd_sim_t *s)
{
    float cur = 0;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        const npd_enemy_t *e = &s->enemies[i];
        if (!e->active || !is_core_kind(e->kind)) continue;
        if (s->boss_started && e->kind == NPD_EK_BARREL) continue;
        cur += e->hp;
    }
    float p = s->wave_hp > 0 ? 1.f - cur / s->wave_hp : 1.f;
    if (s->stage < 2) p = .5f * (p + s->boss_started);
    return npd_clampi((int)(100.f * p + .5f), 0, 100);
}

static int mod_weight(const npd_sim_t *s, int mod) { return s->mods[mod]; }
int npd_sim_choose_best_card(const npd_sim_t *s)
{
    int best = 0, best_score = -1;
    for (int i = 0; i < (int)s->card_count; ++i) {
        const int m = s->cards[i];
        int sc = 10 - mod_weight(s, m) * 3;
        if (m == NPD_MOD_TITAN || m == NPD_MOD_FIRE || m == NPD_MOD_CHAIN || m == NPD_MOD_CRIT) sc += 2;
        if (m == NPD_MOD_PRISM || m == NPD_MOD_SHIELD) sc += 1;
        if (sc > best_score) { best_score = sc; best = i; }
    }
    return best;
}

/* ================================================================== */
/* Ball helpers                                                         */
/* ================================================================== */
static float ball_radius_for(const npd_sim_t *s)
{
    const int t = s->mods[NPD_MOD_TITAN];
    static const float radii[] = {BALL_R0, 9.8f, 10.4f, 11.f};
    return radii[t > 3 ? 3 : t];
}

static npd_ball_t *spawn_ball(npd_sim_t *s, float x, float y, float vx, float vy, int ghost)
{
    for (int i = 0; i < NPD_MAX_BALLS; ++i) {
        npd_ball_t *b = &s->balls[i];
        if (b->active) continue;
        memset(b, 0, sizeof(*b));
        b->active = 1;
        b->x = x; b->y = y; b->vx = vx; b->vy = vy;
        b->r = ball_radius_for(s);
        b->id = s->ball_id_seq++;
        b->ghost = (uint8_t)ghost;
        for (int k = 0; k < NPD_TRAIL; ++k) { b->trail_x[k] = x; b->trail_y[k] = y; }
        b->trail_head = 0; b->trail_n = 1;
        return b;
    }
    return 0;
}

static void launch_held_ball(npd_sim_t *s, float charge)
{
    npd_ball_t *b = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i) if (s->balls[i].active && s->balls[i].held) { b = &s->balls[i]; break; }
    if (!b) return;
    charge = clampf(charge, 0.12f, 1.f);
    b->held = 0;
    b->x = NPD_LANE_X;
    b->vy = -(940.f + 500.f * charge);
    b->vx = -6.f;
    b->still_t = 0.f;
    b->trail_n = 0;
    s->launch_charge = 0.f;
    s->launch_flash = 1.f;
    s->launches++;
    s->lane_gate_t = 0.85f;
    s->ball_save_t = 2.5f;
    fx_light(s, NPD_LANE_X, 760.f, 70.f, 0.8f, 0.25f, npd_rgb565(80, 200, 255));
    spark_burst(s, NPD_LANE_X, 770.f, 10, 260.f, npd_rgb565(120, 230, 255), 0.35f, 0, 0.f, 220.f);
}

/* ================================================================== */
/* Damage & effects pipeline                                            */
/* ================================================================== */
static void add_combo(npd_sim_t *s, int amount);

static void kill_enemy_fx(npd_sim_t *s, const npd_enemy_t *e, int boss_part)
{
    const uint16_t col = boss_part ? npd_rgb565(255, 180, 60) : npd_rgb565(255, 120, 200);
    fx_shock(s, e->x, e->y, 8.f, boss_part ? 95.f : 56.f, 0.42f, boss_part ? 5.f : 3.f, col, 3);
    spark_burst(s, e->x, e->y, boss_part ? 34 : 16, boss_part ? 520.f : 340.f, npd_rgb565(255, 230, 140), 0.6f, 0, 0.f, 0.f);
    spark_burst(s, e->x, e->y, boss_part ? 16 : 8, 160.f, npd_rgb565(120, 120, 130), 0.7f, 2, 0.f, 120.f);
    fx_light(s, e->x, e->y, boss_part ? 130.f : 70.f, 1.f, 0.4f, col);
}

/* Explode a plasma barrel: 110px radius chained damage + shockwave + ball shove. */
static void explode_barrel(npd_sim_t *s, int idx, int depth)
{
    npd_enemy_t *e = &s->enemies[idx];
    if (!e->active || e->kind != NPD_EK_BARREL) return;
    const float ex = e->x, ey = e->y;
    e->hp = 0.f; e->active = 0;
    s->kills++;
    s->barrels_popped++;
    s->score += (uint32_t)(120 * s->mult);
    fx_shock(s, ex, ey, 14.f, 118.f, 0.55f, 6.f, npd_rgb565(255, 160, 50), 3);
    fx_shock(s, ex, ey, 6.f, 70.f, 0.35f, 3.f, npd_rgb565(255, 240, 180), 0);
    fx_light(s, ex, ey, 150.f, 1.f, 0.65f, npd_rgb565(255, 140, 40));
    spark_burst(s, ex, ey, 42, 560.f, npd_rgb565(255, 190, 80), 0.8f, 0, 0.f, -60.f);
    spark_burst(s, ex, ey, 16, 240.f, npd_rgb565(255, 90, 30), 0.9f, 1, 0.f, -40.f);
    spark_burst(s, ex, ey, 10, 200.f, npd_rgb565(200, 200, 210), 0.8f, 2, 0.f, 80.f);
    fx_floater(s, ex, ey - 26.f, "BOOM!", npd_rgb565(255, 190, 70), 3);
    s->shake = npd_maxf(s->shake, 11.f);
    s->hitstop = npd_maxf(s->hitstop, 0.065f);
    s->slowmo_t = npd_maxf(s->slowmo_t, 0.18f);
    add_combo(s, 2);
    /* chain damage to all hostiles in radius (barrels chain-react) */
    const float radius = 110.f;
    if (depth < 4) {
        for (int j = 0; j < NPD_MAX_ENEMIES; ++j) {
            npd_enemy_t *o = &s->enemies[j];
            if (j == idx || !o->active || o->hp <= 0.f) continue;
            if (dist2(ex, ey, o->x, o->y) > sqf(radius + o->r)) continue;
            if (o->kind == NPD_EK_BARREL) {
                explode_barrel(s, j, depth + 1);
            } else if (o->kind == NPD_EK_REPAIR) {
                o->hp = 0.f; o->active = 0; kill_enemy_fx(s, o, 0);
            } else if (o->kind >= NPD_EK_BOSS_SHOULDER_L && o->kind <= NPD_EK_BOSS_CORE) {
                /* A furnace charge pierces a fist. Use the normal break/kill path
                 * even when a chain blast lands the last hit. */
                apply_damage(s, j, o->kind == NPD_EK_BOSS_CORE ? 18.f : 32.f,
                             ex, ey, 0, -1, 0, 1, 0, depth + 1);
            } else {
                float dmg = 58.f;
                if (o->kind == NPD_EK_TURRET) dmg *= 0.32f; /* frontal armour also blunts blast splash */
                if (o->kind == NPD_EK_ELITE) dmg *= 0.45f;
                o->hp -= dmg; o->flash = 1.f; o->hit_cd = 0.12f;
                s->damage_dealt += (uint32_t)dmg;
                s->score += (uint32_t)(dmg * 8.f * s->mult);
                char txt[20];
                txt[0] = 0;
                str_append_int(txt, (int)dmg, (int)sizeof(txt));
                fx_floater(s, o->x + 10.f, o->y - 22.f, txt, npd_rgb565(255, 150, 70), 2);
                if (o->hp <= 0.f) {
                    o->hp = 0.f; o->active = 0; s->kills++;
                    s->score += (uint32_t)(180 * s->mult);
                    kill_enemy_fx(s, o, o->kind >= NPD_EK_BOSS_SHOULDER_L);
                }
            }
        }
    }
    /* shove nearby balls away */
    for (int i = 0; i < NPD_MAX_BALLS; ++i) {
        npd_ball_t *b = &s->balls[i];
        if (!b->active || b->held || b->lock_t > 0) continue;
        float dx = b->x - ex, dy = b->y - ey;
        float d = vlen(dx, dy);
        if (d < 132.f) {
            if (d < 1.f) { dx = 0.f; dy = -1.f; d = 1.f; }
            float k = (1.f - d / 132.f) * 460.f;
            b->vx += dx / d * k;
            b->vy += dy / d * k - 90.f;
        }
    }
}

static void apply_damage(npd_sim_t *s, int idx, float dmg, float px, float py,
                         float dirx, float diry, float speed, int force_crit,
                         int allow_proc, int depth);

/* CHAIN module: lightning arcs to nearest hostiles (skip source index). */
static void proc_chain_from(npd_sim_t *s, float ex, float ey, int src_idx, int depth)
{
    const int lv_chain = s->mods[NPD_MOD_CHAIN];
    if (lv_chain <= 0 || s->chain_cd > 0.f || depth > 1) return;
    const int hops = 2 + (lv_chain >= 2 ? 1 : 0) + (lv_chain >= 3 ? 1 : 0);
    const float cdmg = 16.f + 9.f * (float)lv_chain;
    int chosen[4]; int nchosen = 0;
    float cx = ex, cy = ey;
    for (int h = 0; h < hops && h < 4; ++h) {
        int best = -1; float best_d = 1e9f;
        for (int j = 0; j < NPD_MAX_ENEMIES; ++j) {
            npd_enemy_t *o = &s->enemies[j];
            if (!o->active || o->hp <= 0.f || j == src_idx) continue;
            int used = 0;
            for (int k = 0; k < nchosen; ++k) if (chosen[k] == j) used = 1;
            if (used) continue;
            float d = dist2(cx, cy, o->x, o->y);
            if (d < best_d && d < sqf(340.f)) { best_d = d; best = j; }
        }
        if (best < 0) break;
        chosen[nchosen++] = best;
        cx = s->enemies[best].x; cy = s->enemies[best].y;
    }
    if (nchosen <= 0) return;
    float xs[NPD_CHAIN_MAX], ys[NPD_CHAIN_MAX];
    int n = 0;
    xs[n] = ex; ys[n] = ey; ++n;
    for (int k = 0; k < nchosen && n < NPD_CHAIN_MAX; ++k) {
        xs[n] = s->enemies[chosen[k]].x; ys[n] = s->enemies[chosen[k]].y; ++n;
    }
    fx_chain(s, xs, ys, n);
    s->chain_cd = 0.30f;
    s->chain_procs++;
    fx_light(s, ex, ey, 90.f, 0.9f, 0.25f, npd_rgb565(150, 130, 255));
    for (int k = 0; k < nchosen; ++k) {
        const int cidx = chosen[k];
        npd_enemy_t *o = &s->enemies[cidx];
        if (!o->active || o->hp <= 0.f) continue;
        const float ox = o->x, oy = o->y;
        apply_damage(s, cidx, cdmg, ox, oy, 0.f, -1.f, 0.f, 0, 0, depth + 1);
        if (s->enemies[cidx].active) {
            fx_shock(s, s->enemies[cidx].x, s->enemies[cidx].y, 6.f, 34.f, 0.25f, 2.f, npd_rgb565(170, 150, 255), 0);
        }
    }
}

/* FIRE module: 75px+ splash burst centred on a hit point. */
static void proc_fire_from(npd_sim_t *s, float x, float y, float factor)
{
    const int lv_fire = s->mods[NPD_MOD_FIRE];
    if (lv_fire <= 0) return;
    const float rad = 75.f + 15.f * (float)(lv_fire - 1);
    const float fdmg = (12.f + 6.f * (float)lv_fire) * factor;
    fx_shock(s, x, y, 12.f, rad, 0.42f, 5.f, npd_rgb565(255, 140, 40), 1);
    fx_light(s, x, y, rad * 0.8f, 0.9f, 0.35f, npd_rgb565(255, 110, 30));
    spark_burst(s, x, y, 16, 300.f, npd_rgb565(255, 160, 60), 0.6f, 1, 0.f, -70.f);
    s->fire_procs++;
    for (int j = 0; j < NPD_MAX_ENEMIES; ++j) {
        npd_enemy_t *o = &s->enemies[j];
        if (!o->active || o->hp <= 0.f) continue;
        if (dist2(x, y, o->x, o->y) > sqf(rad + o->r)) continue;
        apply_damage(s, j, fdmg, o->x, o->y, 0.f, -1.f, 0.f, 0, 0, 1);
    }
}

static void apply_damage(npd_sim_t *s, int idx, float dmg, float px, float py,
                         float dirx, float diry, float speed, int force_crit,
                         int allow_proc, int depth)
{
    if (idx < 0 || idx >= NPD_MAX_ENEMIES) return;
    npd_enemy_t *e = &s->enemies[idx];
    if (!e->active || e->hp <= 0.f) return;
    const int kind = e->kind;
    (void)dirx; (void)diry;

    /* --- barrels genuinely explode when hit --- */
    if (kind == NPD_EK_BARREL) {
        const float bx0 = e->x, by0 = e->y;
        explode_barrel(s, idx, depth);
        if (s->mods[NPD_MOD_FIRE] > 0 && allow_proc) proc_fire_from(s, bx0, by0, 1.0f);
        return;
    }

    /* --- defence modifiers --- */
    const int lv_crit = s->mods[NPD_MOD_CRIT];
    const int overclock = speed_crit(lv_crit,speed);
    int crit = force_crit || overclock;
    float mult = 1.f;
    const float fx = px - e->x, fy = py - e->y;
    float fdist = vlen(fx, fy);
    if (fdist < 0.01f) { fdist = 0.01f; }
    const float fdot = (fx / fdist) * npd_cos(e->angle) + (fy / fdist) * npd_sin(e->angle);
    float facing = (kind == NPD_EK_TURRET || kind == NPD_EK_ELITE ||
                    kind == NPD_EK_BOSS_SHOULDER_L || kind == NPD_EK_BOSS_SHOULDER_R ||
                    kind == NPD_EK_BOSS_CORE) ? fdot : -1.f;

    if (kind == NPD_EK_TURRET) {
        /* frontal armour: heavy reduction; flank/rear: critical strike */
        if (facing > 0.62f) {
            if (crit) mult = 0.65f;
            else { mult = 0.32f; e->shield_flash = 1.f; }
            if (mult < 0.5f) {
                fx_floater(s, e->x - 8.f, e->y - 26.f, "ARMOR", npd_rgb565(140, 210, 255), 1);
            }
        } else {
            crit = 1; mult = 1.55f;
        }
    } else if (kind == NPD_EK_ELITE) {
        if (facing > 0.55f) {
            if (crit) mult = 0.6f;
            else { mult = 0.04f; e->shield_flash = 1.f; }
            if (mult < 0.5f) {
                fx_floater(s, e->x, e->y - 28.f, "SHIELD", npd_rgb565(120, 230, 255), 1);
                fx_shock(s, e->x + npd_cos(e->angle) * (e->r + 6.f), e->y + npd_sin(e->angle) * (e->r + 6.f),
                         10.f, 30.f, 0.25f, 2.f, npd_rgb565(80, 220, 255), 0);
                spark_burst(s, e->x + npd_cos(e->angle) * e->r, e->y + npd_sin(e->angle) * e->r,
                            5, 180.f, npd_rgb565(120, 240, 255), 0.3f, 0, 0.f, 0.f);
            }
        } else {
            crit = 1; mult = 1.3f;
        }
    } else if (kind == NPD_EK_BOSS_SHOULDER_L || kind == NPD_EK_BOSS_SHOULDER_R) {
        int shield_up = 1;
        if (s->boss_eye_open_t > 0.f) shield_up = 0;
        if (shield_up && !crit) { mult = 0.15f; e->shield_flash = 1.f; }
        else if (shield_up) { mult = 0.75f; }
        else { mult = 1.15f; crit = 1; }
        if (shield_up && mult < 0.5f) {
            fx_floater(s, e->x, e->y - 34.f, "SHIELD", npd_rgb565(120, 220, 255), 1);
        }
    } else if (kind == NPD_EK_BOSS_CORE) {
        if (s->boss_eye_open_t > 0.f) {
            crit = 1; mult = s->stage == 0 ? 1.8f : 1.9f;
        } else {
            if (crit) mult = 0.42f;
            else { mult = 0.11f; e->shield_flash = 1.f; }
            if (mult < 0.5f) {
                fx_floater(s, e->x, e->y - 32.f, "ARMOR", npd_rgb565(255, 190, 110), 1);
            }
        }
    }

    /* PERFECT bypasses armor on the next direct hit. */
    const int perfect = force_crit == HIT_PERFECT;
    /* Keep the independent weak-point or overclock reward. Otherwise
     * a timed strike would do less damage than a plain exposed-eye hit. */
    const int native_crit = mult > 1.f || overclock;
    if (perfect) mult = npd_maxf(1.f, mult);
    /* --- crit multiplier --- */
    float crit_mult = lv_crit > 0 ? (2.6f + 0.3f * (float)(lv_crit - 1)) : 2.0f;
    if (kind == NPD_EK_BOSS_CORE && s->boss_eye_open_t > 0.f) crit_mult += 0.5f;
    if (crit && (!perfect || native_crit)) mult *= crit_mult;
    if (perfect) mult *= 1.6f;
    /* TITAN: heavier ball smashes harder (x2.0 / 2.3 / 2.6) */
    const int lv_titan = s->mods[NPD_MOD_TITAN];
    if (lv_titan > 0) mult *= 1.7f + 0.3f * (float)lv_titan;
    if (lv_crit > 0 && crit && force_crit == 0 && kind != NPD_EK_TURRET && mult > 1.0f) {
        /* crit shockwave */
        fx_shock(s, e->x, e->y, 10.f, 62.f, 0.34f, 3.f, npd_rgb565(255, 250, 210), 2);
    }

    dmg *= mult;
    if (dmg < 1.f) dmg = 1.f; /* always chip at least 1 on a real hit */
    /* Chip damage is allowed, but cannot skip the twin-guard phase. */
    if (kind == NPD_EK_BOSS_CORE && !s->boss_phase && dmg >= e->hp)
        dmg = npd_maxf(0.f, e->hp - 1.f);
    const float shown = dmg;
    e->hp -= dmg;
    e->flash = 1.f;
    e->hit_cd = 0.10f;
    s->damage_dealt += (uint32_t)shown;
    s->score += (uint32_t)(shown * 9.f * s->mult);
    s->shake = npd_maxf(s->shake, 2.4f + (lv_titan ? 1.8f * (float)lv_titan : 0.f) + (crit ? 3.2f : 0.f));
    s->hitstop = npd_maxf(s->hitstop, (crit ? 0.045f : 0.022f) + (lv_titan ? 0.012f : 0.f));
    fx_light(s, e->x, e->y, 64.f, 0.85f, 0.28f, crit ? npd_rgb565(255, 240, 190) : npd_rgb565(120, 220, 255));
    spark_burst(s, px, py, crit ? 14 : 8, crit ? 360.f : 240.f,
                crit ? npd_rgb565(255, 250, 210) : npd_rgb565(150, 230, 255), 0.42f, 0, 0.f, 0.f);

    /* floating damage number */
    char txt[24];
    txt[0] = '\0';
    if (crit) {
        str_copy(txt, "CRIT ", (int)sizeof(txt));
        str_append_int(txt, (int)(shown + 0.5f), (int)sizeof(txt));
        str_append(txt, "!", (int)sizeof(txt));
        fx_floater(s, e->x + rand_range(s, -14.f, 14.f), e->y - 30.f, txt, npd_rgb565(255, 246, 190), 3);
        if (!force_crit || perfect) s->crits++;
    } else {
        str_append_int(txt, (int)(shown + 0.5f), (int)sizeof(txt));
        fx_floater(s, e->x + rand_range(s, -14.f, 14.f), e->y - 26.f, txt,
                   mult < 0.5f ? npd_rgb565(140, 190, 220) : npd_rgb565(245, 245, 255), 2);
    }

    add_combo(s, 1);

    const float ex = e->x, ey = e->y;
    /* --- death --- */
    if (e->hp <= 0.f) {
        e->hp = 0.f; e->active = 0;
        s->kills++;
        const int boss_part = (kind == NPD_EK_BOSS_SHOULDER_L || kind == NPD_EK_BOSS_SHOULDER_R || kind == NPD_EK_BOSS_CORE);
        s->score += (uint32_t)((boss_part ? 1200 : 220) * s->mult);
        kill_enemy_fx(s, e, boss_part);
        if (boss_part) {
            s->slowmo_t = npd_maxf(s->slowmo_t, kind == NPD_EK_BOSS_CORE ? 1.6f : 0.7f);
            s->hitstop = npd_maxf(s->hitstop, 0.10f);
            s->shake = npd_maxf(s->shake, 15.f);
            fx_shock(s, ex, ey, 20.f, 180.f, 0.8f, 7.f, npd_rgb565(255, 200, 90), 3);
        }
        if (kind == NPD_EK_BOSS_SHOULDER_L || kind == NPD_EK_BOSS_SHOULDER_R) {
            /* both shoulders destroyed -> core eye opens for 8 seconds */
            if (!npd_sim_boss_shoulder(s, 0) && !npd_sim_boss_shoulder(s, 1) && s->boss_eye_open_t <= 0.f) {
                s->boss_eye_open_t = 8.0f;
                s->boss_phase = 1;
                s->slowmo_t = npd_maxf(s->slowmo_t, 0.55f);
                fx_floater(s, 242.f, 150.f, "CORE EXPOSED!", npd_rgb565(255, 220, 120), 3);
                fx_shock(s, 242.f, 232.f, 20.f, 190.f, 0.7f, 6.f, npd_rgb565(255, 140, 60), 0);
            }
        } else if (kind == NPD_EK_BOSS_CORE) {
            s->boss_alive = 0;
            s->boss_eye_open_t = 0.f;
            s->boss_death_t = s->stage == 2 ? 3.0f : 1.2f;
            s->slowmo_t = npd_maxf(s->slowmo_t, 2.4f);
            s->shake = npd_maxf(s->shake, 22.f);
            static const char *const down[] = {"GOLEM DOWN!", "EYE DOWN!", "OVERLORD DOWN!"};
            fx_floater(s, 242.f, 220.f, down[s->stage], npd_rgb565(255, 240, 170), 3);
            s->score += 5000u;
            s->vortex.active = 0;
            for (int i = 0; i < NPD_MAX_ENEMIES; ++i) s->enemies[i].active = 0;
            for (int i = 0; i < NPD_MAX_EMPS; ++i) s->emps[i].active = 0;
        }
    }

    /* --- FIRE module: splash on ball hit --- */
    const int lv_fire = s->mods[NPD_MOD_FIRE];
    if (lv_fire > 0 && allow_proc && depth < 3) {
        proc_fire_from(s, ex, ey, crit ? 1.5f : 1.f);
    }

    /* --- CHAIN module: lightning arcs to nearest hostiles --- */
    if (allow_proc && depth == 0) proc_chain_from(s, ex, ey, idx, depth);
}

void npd_sim_test_hit(npd_sim_t *s, int enemy_index, float px, float py,
                      float dir_x, float dir_y, float speed, float base_dmg,
                      int ball_id, int crit_force)
{
    (void)ball_id; (void)dir_x; (void)dir_y;
    s->impacts++;
    s->total_hits++;
    add_cannon_hit(s);
    apply_damage(s, enemy_index, base_dmg, px, py, 0.f, -1.f, speed, crit_force, 1, 0);
}

static void add_combo(npd_sim_t *s, int amount)
{
    if (amount < 1) amount = 1;
    s->combo = (uint16_t)(s->combo + amount);
    if (s->combo > s->max_combo) s->max_combo = s->combo;
    s->combo_t = 4.0f;
    float m = s->base_mult + (float)(s->combo > 60 ? 60 : s->combo) * 0.05f;
    if (m > s->mult + 0.01f) s->mult_pop = 1.f;
    s->mult = m;
    /* PRISM module: split a shadow ball every N combo */
    const int lv = s->mods[NPD_MOD_PRISM];
    if (lv > 0) {
        const int need = lv >= 3 ? 4 : (lv == 2 ? 6 : 8);
        if (s->combo > 0 && (s->combo % (uint16_t)need) == 0) {
            int count = npd_sim_active_balls(s);
            if (count < NPD_MAX_BALLS) {
                /* pick a source ball */
                npd_ball_t *src = 0;
                for (int i = 0; i < NPD_MAX_BALLS; ++i)
                    if (s->balls[i].active && !s->balls[i].held && !s->balls[i].lock_t) { src = &s->balls[i]; break; }
                if (src) {
                    float sp = vlen(src->vx, src->vy);
                    if (sp < 380.f) sp = 420.f;
                    if (sp > 900.f) sp = 900.f;
                    float ang = npd_atan2(src->vy, src->vx) + (npd_sim_rand(s) & 1u ? 0.75f : -0.75f);
                    npd_ball_t *nb = spawn_ball(s, clampf(src->x + rand_range(s, -8.f, 8.f), 45.f, 405.f),
                                                clampf(src->y - 10.f, 180.f, 600.f),
                                                npd_cos(ang) * sp, npd_sin(ang) * sp - 60.f, 1);
                    if (nb) {
                        s->prism_ball_spawned++;
                        fx_shock(s, nb->x, nb->y, 6.f, 46.f, 0.36f, 3.f, npd_rgb565(190, 150, 255), 0);
                        spark_burst(s, nb->x, nb->y, 12, 240.f, npd_rgb565(200, 160, 255), 0.5f, 0, 0.f, 0.f);
                        fx_floater(s, nb->x, nb->y - 24.f, "PRISM!", npd_rgb565(210, 170, 255), 2);
                    }
                }
            }
        }
    }
}

/* ================================================================== */
/* Geometry primitives                                                 */
/* ================================================================== */
static int seg_dist2(float ax, float ay, float bx, float by, float px, float py,
                     float *t_out, float *cx_out, float *cy_out)
{
    const float abx = bx - ax, aby = by - ay;
    const float apx = px - ax, apy = py - ay;
    const float len2 = abx * abx + aby * aby;
    float t = len2 > 1e-6f ? (apx * abx + apy * aby) / len2 : 0.f;
    if (t < 0.f) t = 0.f; else if (t > 1.f) t = 1.f;
    const float cx = ax + abx * t, cy = ay + aby * t;
    const float dx = px - cx, dy = py - cy;
    if (t_out) *t_out = t;
    if (cx_out) *cx_out = cx;
    if (cy_out) *cy_out = cy;
    return (dx * dx + dy * dy) <= 0.000001f ? 0 : 1;
}

/* Distance squared from point to segment, optionally returning closest point. */
static float seg_closest(float ax, float ay, float bx, float by, float px, float py,
                         float *cx_out, float *cy_out)
{
    const float abx = bx - ax, aby = by - ay;
    const float len2 = abx * abx + aby * aby;
    float t = len2 > 1e-6f ? ((px - ax) * abx + (py - ay) * aby) / len2 : 0.f;
    if (t < 0.f) t = 0.f; else if (t > 1.f) t = 1.f;
    const float cx = ax + abx * t, cy = ay + aby * t;
    if (cx_out) *cx_out = cx;
    if (cy_out) *cy_out = cy;
    return dist2(px, py, cx, cy);
}

/* Is ball inside the dome orbit ring (between inner and outer arcs)? */
static int in_orbit_ring(float x, float y)
{
    const float dx = x - NPD_DOME_CX, dy = y - NPD_DOME_CY;
    if (dy > 0.f) return 0;
    const float d2 = dx * dx + dy * dy;
    return d2 > sqf(NPD_DOME_R_IN) && d2 < sqf(NPD_DOME_R_OUT);
}

static void keep_inside_playfield(npd_sim_t *s, npd_ball_t *b, int allow_orbit)
{
    (void)s; (void)allow_orbit;
    const int in_lane = b->x > 434 || b->y < 342;
    /* Left wall x=16 */
    if (b->x - b->r < NPD_PLAY_L) {
        b->x = NPD_PLAY_L + b->r;
        if (b->vx < 0.f) b->vx = -b->vx * WALL_E;
    }
    /* right outer wall of the main playfield: x=430 (lane handled separately) */
    if (!in_lane && b->x + b->r > NPD_PLAY_R) {
        b->x = NPD_PLAY_R - b->r;
        if (b->vx > 0.f) b->vx = -b->vx * WALL_E;
    }
    /* outer dome wall: circle R_OUT=226 around (242,320), only for balls above
     * the dome centre OR laterally outside the main playfield. */
    const float dx = b->x - NPD_DOME_CX, dy = b->y - NPD_DOME_CY;
    const float d = vlen(dx, dy);
    if (d > NPD_DOME_R_OUT - b->r && dy < 0.f) {
        const float lim = NPD_DOME_R_OUT - b->r;
        const float nx = dx / d, ny = dy / d;
        b->x = NPD_DOME_CX + nx * lim;
        b->y = NPD_DOME_CY + ny * lim;
        const float vn = b->vx * nx + b->vy * ny;
        if (vn > 0.f) { b->vx -= (1.f + WALL_E) * vn * nx; b->vy -= (1.f + WALL_E) * vn * ny; }
    }
}

/* ================================================================== */
/* Ball vs static table                                                */
/* ================================================================== */
/* Cabinet rails use the same rounded ends as the pixel-art bolts. */
static void rail(npd_ball_t *b, float x, float y, float u, float v, float r, float e)
{
    float cx, cy;
    const float d2 = seg_closest(x,y,u,v,b->x,b->y,&cx,&cy);
    if (d2 >= sqf(b->r+r)) return;
    float d = npd_sqrt(d2);
    float nx = d > .001f ? (b->x-cx)/d : 0;
    float ny = d > .001f ? (b->y-cy)/d : -1;
    b->x = cx + nx*(b->r+r);
    b->y = cy + ny*(b->r+r);
    float vn = b->vx*nx + b->vy*ny;
    if (vn < 0) {
        b->vx -= (1+e)*vn*nx;
        b->vy -= (1+e)*vn*ny;
    }
}

static void collide_walls(npd_sim_t *s, npd_ball_t *b)
{
    if (b->held) return;
    /* Straight 26px throats, then a feed rail meeting each flipper heel.
     * The throat continues past the fork so an outlane cannot feed back in. */
    if (b->y > 640 && b->x < 432) {
        int right = b->x > 223;
        float x = right ? 400 : 46;
        rail(b,x,668,x,808,4,.38f);
        rail(b,x+(right ? -2 : 2),706,s->flip[right].px,s->flip[right].py,6,.24f);
        /* Bottom diagonal apron rails matching gen_table_art.py (46,808)->(142,850)
         * and (400,808)->(304,850); outlane balls (x<46 or x>400) bypass them cleanly. */
        if (!b->outlane && b->y > 784 && b->x >= 46 && b->x <= 400) {
            if (!right) rail(b, 46.f, 808.f, 142.f, 850.f, 4.f, .32f);
            else        rail(b, 400.f, 808.f, 304.f, 850.f, 4.f, .32f);
        }
        if (b->y > 688 && (b->x < 46 || b->x > 400)) {
            b->outlane = right ? 2 : 1;
            if (!right && s->standups == 7 && b->y + b->r >= NPD_KICK_Y && b->vy > 0) {
                s->standups = 0;
                s->kick_flash = .36f;
                b->vx = 0;
                b->vy = -1270;
                b->outlane = 0;
                s->shields_saved++;
                fx_floater(s,108,720,"KICKBACK!",npd_rgb565(255,202,78),2);
                spark_burst(s,b->x,NPD_KICK_Y,18,320,npd_rgb565(255,136,32),.4f,0,0,-260);
            }
        }
        if (b->y < 688) b->outlane = 0;
    }
    /* The spring-loaded return gate swings in above the left launcher. */
    if (s->kick_flash > 0 && b->x < 68 && b->y > 544 && b->y < 608)
        rail(b,16,590,46,560,3,.38f);
    /* Tangent exit at the foot of the orbit. A full plunge should feed
     * the field, not follow the left wall straight down the outlane. */
    if (b->x < 62 && b->y > 300 && b->y < 390)
        rail(b,16,322,44,370,4,.55f);
    if (b->x > 416) rail(b,432,342,432,816,3,WALL_E);
    /* Right outer lane wall x=469 (centerline) r=2 => ball centre <= 467 - r */
    if (b->x > 440.f) {
        const float lim = 466.f - b->r;
        if (b->x > lim) {
            b->x = lim;
            if (b->vx > 0.f) b->vx = -b->vx * WALL_E;
        }
        const float liml = 435.f + b->r;
        if (b->x < liml && b->y > 342.f) {
            b->x = liml;
            if (b->vx < 0.f) b->vx = -b->vx * WALL_E;
        }
    }
    /* Launch lane floor */
    if (b->x > 434.f && b->y + b->r > LANE_FLOOR) {
        b->y = LANE_FLOOR - b->r;
        if (b->vy > 0.f) b->vy = -b->vy * 0.18f;
        if (npd_absf(b->vy) < 50.f) b->vy = 0.f;
        b->vx *= 0.72f;
    }
    /* A rising launch follows the orbit. The gate only rejects returns. */
    if (b->x > 432 && b->vy > 0 && b->y <= GATE_Y+2 && b->y+b->r >= GATE_Y) {
        b->y = GATE_Y - b->r - 2;
        b->vy = -npd_maxf(b->vy*.5f, 520.f);
        b->vx = -28;
        s->gate_cd = .25f;
        fx_shock(s,b->x,GATE_Y,4,24,.22f,2,npd_rgb565(255,192,110),0);
    }
    /* Interrupt the inner arch at its crown. Two posts form three
     * physical entrances, each with room for a full-size Titan. */
    if (b->y < 180) {
        for (int side = -1; side <= 1; side += 2) {
            float x = NPD_ROLL_X + side * NPD_ROLL_PITCH * .5f;
            rail(b,x,136,x,160,4,.42f);
            x = NPD_ROLL_X + side * 60;
            rail(b,x,146,x,146,3,.42f);
        }
    }
    /* Inner dome arc (top of the main playfield): balls inside R_IN collide from below. */
    const float dx = b->x - NPD_DOME_CX, dy = b->y - NPD_DOME_CY;
    const float d = vlen(dx, dy);
    if (npd_absf(dx) >= 60.f && b->y < NPD_DOME_CY + 16.f) {
        /* Two-sided dome wall centred at radius R_IN: a ball inside the playfield
         * (d < R_IN) is pushed back in; a ball in the 42 px orbit ring (d > R_IN)
         * rides on the outside with a slight inward spring. */
        if (d < NPD_DOME_R_IN) {
            const float lim = NPD_DOME_R_IN - b->r;
            if (d > lim) {
                const float nx = dx / d, ny = dy / d;
                b->x = NPD_DOME_CX + nx * lim;
                b->y = NPD_DOME_CY + ny * lim;
                const float vn = b->vx * nx + b->vy * ny;
                if (vn > 0.f) { b->vx -= (1.f + 0.25f) * vn * nx; b->vy -= (1.f + 0.25f) * vn * ny; }
            }
        } else {
            const float lim = NPD_DOME_R_IN + b->r;
            if (d < lim) {
                const float nx = dx / d, ny = dy / d;
                b->x = NPD_DOME_CX + nx * lim;
                b->y = NPD_DOME_CY + ny * lim;
                const float vn = b->vx * nx + b->vy * ny;
                if (vn < 0.f) { b->vx -= (1.f + 0.15f) * vn * nx; b->vy -= (1.f + 0.15f) * vn * ny; }
            }
        }
    }
    keep_inside_playfield(s, b, 1);
}

static int allow_orbit_ball(const npd_ball_t *b)
{
    (void)b;
    return 1;
}

static int speed_ge(const npd_ball_t *b, float threshold)
{
    return vlen(b->vx, b->vy) >= threshold;
}

/* ================================================================== */
/* Ball vs mechanisms                                                  */
/* ================================================================== */
static void bounce_ball_from_circle(npd_ball_t *b, float cx, float cy, float cr, float e)
{
    const float dx = b->x - cx, dy = b->y - cy;
    const float rr = b->r + cr;
    const float d2 = dx * dx + dy * dy;
    if (d2 >= rr * rr) return;
    float d = npd_sqrt(d2);
    float nx, ny;
    if (d < 0.001f) { nx = 0.f; ny = -1.f; d = 0.001f; } else { nx = dx / d; ny = dy / d; }
    b->x = cx + nx * rr;
    b->y = cy + ny * rr;
    const float vn = b->vx * nx + b->vy * ny;
    if (vn < 0.f) { b->vx -= (1.f + e) * vn * nx; b->vy -= (1.f + e) * vn * ny; }
}

static void collide_bumpers(npd_sim_t *s, npd_ball_t *b)
{
    for (int i = 0; i < 3; ++i) {
        npd_bumper_t *p = &s->bumpers[i];
        if (!p->active) continue;
        const float dx = b->x - p->x, dy = b->y - p->y;
        const float rr = b->r + p->r;
        if (dx * dx + dy * dy >= rr * rr) continue;
        float d = npd_sqrt(dx * dx + dy * dy);
        float nx, ny;
        if (d < 0.001f) { nx = 0.f; ny = -1.f; d = 0.001f; } else { nx = dx / d; ny = dy / d; }
        b->x = p->x + nx * rr;
        b->y = p->y + ny * rr;
        /* Add coil energy along the normal only. A graze keeps its tangent. */
        const float vn = b->vx * nx + b->vy * ny;
        if (vn >= 0) continue;
        const float kick = 460.f + npd_minf(160.f, -vn * .22f);
        const float impulse = npd_sqrt(sqf(.86f * vn) + sqf(kick)) - vn;
        b->vx += nx * impulse; b->vy += ny * impulse;
        p->flash = 1.f; p->pulse = 1.f;
        s->impacts++; s->total_hits++;
        add_cannon_hit(s);
        s->combo_t = 4.0f;
        s->score += (uint32_t)(25 * s->mult);
        add_combo(s, 1);
        s->score += 25u;
        s->shake = npd_maxf(s->shake, 3.0f);
        s->hitstop = npd_maxf(s->hitstop, 0.018f);
        fx_light(s, p->x, p->y, 62.f, 0.9f, 0.28f, npd_rgb565(80, 220, 255));
        fx_shock(s, p->x, p->y, 18.f, 42.f, 0.28f, 3.f, npd_rgb565(90, 230, 255), 0);
        spark_burst(s, b->x, b->y, 7, 240.f, npd_rgb565(150, 240, 255), 0.35f, 0, 0.f, 0.f);
        if (s->mods[NPD_MOD_CHAIN] > 0) proc_chain_from(s, p->x, p->y, -1, 0);
    }
}

static void collide_targets(npd_sim_t *s, npd_ball_t *b)
{
    for (int i = 0; i < 3; ++i) {
        npd_target_t *t = &s->targets[i];
        if (!t->up || t->down_t > 0.f) continue;
        if (b->x + b->r < t->x - t->half_w || b->x - b->r > t->x + t->half_w ||
            b->y + b->r < t->y - t->half_h || b->y - b->r > t->y + t->half_h) continue;
        /* Only the playfield-facing rubber trips the switch. A vertical
         * graze along the bank cannot sweep all three in one pass. */
        if (b->vx > -65 || b->x < t->x || npd_absf(b->vy) > -3*b->vx) {
            rail(b,t->x,t->y-t->half_h+7,t->x,t->y+t->half_h-7,7,.45f);
            continue;
        }
        b->x = t->x+t->half_w+b->r;
        b->vx *= -.65f;
        t->up = 0; t->flash = 1.f; t->down_t = 0.f;
        s->impacts++; s->total_hits++;
        add_cannon_hit(s);
        s->score += (uint32_t)(60 * s->mult);
        add_combo(s, 1);
        fx_shock(s, t->x, t->y, 8.f, 34.f, 0.3f, 3.f, npd_rgb565(255, 200, 80), 0);
        fx_light(s, t->x, t->y, 54.f, 0.9f, 0.25f, npd_rgb565(255, 170, 50));
        spark_burst(s, t->x, t->y, 8, 260.f, npd_rgb565(255, 210, 110), 0.45f, 0, 0.f, 0.f);
        if (s->mods[NPD_MOD_CHAIN] > 0) proc_chain_from(s, t->x, t->y, -1, 0);
        /* all three down? -> MULTIBALL FRENZY */
        if (!s->targets[0].up && !s->targets[1].up && !s->targets[2].up) {
            s->target_banks++;
            s->target_reset_t = 2.4f;
            s->score += (uint32_t)(500 * s->mult);
            fx_floater(s, 140.f, 430.f, "MULTIBALL!", npd_rgb565(255, 230, 120), 3);
            fx_shock(s, 230.f, 520.f, 20.f, 240.f, 0.75f, 7.f, npd_rgb565(255, 180, 60), 0);
            s->shake = npd_maxf(s->shake, 12.f);
            s->slowmo_t = npd_maxf(s->slowmo_t, 0.5f);
            spawn_multiball(s);
        }
    }
}

static void spawn_multiball(npd_sim_t *s)
{
    /* add two extra balls (3 total on table) near the top bumpers, max 6 */
    int want = 2;
    int have = npd_sim_active_balls(s);
    if (have < 1) {
        /* no ball in play: spawn one from the plunger */
        npd_ball_t *nb = spawn_ball(s, NPD_LANE_X, NPD_LANE_FLOOR_Y - ball_radius_for(s), 0.f, 0.f, 0);
        if (nb) nb->held = 1;
        have++;
        want = 1;
    }
    if (have + want > 6) want = 6 - have;
    for (int i = 0; i < want; ++i) {
        float ang = -1.5708f + (i == 0 ? -0.55f : 0.55f);
        npd_ball_t *nb = spawn_ball(s, 242.f + (i == 0 ? -60.f : 60.f), 430.f,
                                    npd_cos(ang) * 520.f, npd_sin(ang) * 520.f, 0);
        if (!nb) continue;
        nb->elec_t = 1.2f;
        fx_shock(s, nb->x, nb->y, 6.f, 52.f, 0.4f, 3.f, npd_rgb565(255, 220, 120), 0);
        spark_burst(s, nb->x, nb->y, 12, 300.f, npd_rgb565(255, 240, 180), 0.5f, 0, 0.f, 0.f);
        s->score += (uint32_t)(150 * s->mult);
    }
    s->multiballs++;
    /* make sure the newly spawned balls are not flagged held */
    for (int i = 0; i < NPD_MAX_BALLS; ++i) {
        if (s->balls[i].active && s->balls[i].held && !(s->balls[i].x > 440.f)) s->balls[i].held = 0;
    }
}

/* Rollover switches are edge-triggered on entry, independently of lamp
 * rotation, so holding a button or sitting on a switch cannot farm bonuses. */
static void lane_change(npd_sim_t *s, const npd_sim_input_t *io)
{
    unsigned buttons = !!io->left | ((!!io->right)<<1);
    unsigned edges = buttons & ~s->lane_buttons;
    s->lane_buttons = (uint8_t)buttons;
    if (edges == 1) s->lanes = (s->lanes>>1) | ((s->lanes&1)<<2);
    if (edges == 2) s->lanes = ((s->lanes<<1)&7) | (s->lanes>>2);
}

static void rollover(npd_sim_t *s, npd_ball_t *b)
{
    int bit = 0;
    if (npd_absf(b->y-NPD_ROLL_Y) <= 9 && npd_absf(b->x-NPD_ROLL_X) < 60) {
        int slot = (int)((b->x-NPD_ROLL_X+60)/NPD_ROLL_PITCH);
        bit = 1<<slot;
    }
    if (b->rollover == bit) return;
    b->rollover = (uint8_t)bit;
    if (!bit || (s->lanes & bit)) return;
    s->lanes |= bit;
    s->score += (uint32_t)(125*s->mult);
    uint16_t gold = npd_rgb565(255,202,88);
    spark_burst(s,b->x,b->y,6,170,gold,.3f,0,0,0);
    if (s->lanes == 7) {
        s->lanes = 0;
        s->base_mult += .5f;
        s->mult += .5f;
        s->mult_pop = 1;
        s->score += (uint32_t)(1500*s->mult);
        char msg[24] = "BONUS x";
        str_append_int(msg,(int)s->base_mult,sizeof(msg));
        str_append(msg,s->base_mult > (int)s->base_mult ? ".5!" : "!",sizeof(msg));
        fx_floater(s,242,198,msg,gold,2);
        fx_shock(s,242,146,8,78,.45f,3,gold,2);
    }
}

static void spinner_pass(npd_sim_t *s, npd_ball_t *b, float old_y)
{
    if (npd_absf(b->x-NPD_SPINNER_X) > 20 ||
        (old_y < NPD_SPINNER_Y) == (b->y < NPD_SPINNER_Y)) return;
    float speed = npd_absf(b->vy);
    s->spinner_rate = npd_minf(32, s->spinner_rate + 8 + speed*.018f);
    b->vy *= .96f;
    spark_burst(s,b->x,b->y,5,180,npd_rgb565(255,212,138),.25f,0,0,0);
}

static void spin(npd_sim_t *s, float dt)
{
    if (s->spinner_rate <= 0) return;
    int before = (int)s->spinner_phase;
    s->spinner_phase += dt*s->spinner_rate;
    if ((int)s->spinner_phase != before) {
        s->score += (uint32_t)(45*s->mult);
        add_cannon_hit(s);
        if (s->spinner_charge < 8 && ++s->spinner_charge == 8)
            fx_floater(s,104,292,"CRIT READY!",npd_rgb565(255,202,88),1);
        if (s->spinner_phase >= 2) s->spinner_phase -= 2;
    }
    s->spinner_rate = npd_maxf(0,s->spinner_rate - dt*(7 + .95f*s->spinner_rate));
    if (!s->spinner_rate) s->spinner_phase = 0;
}

static void standups(npd_sim_t *s, npd_ball_t *b)
{
    if (b->x < 394 || b->x > NPD_PLAY_R) return;
    for (int i = 0; i < 3; ++i) {
        float y = NPD_STAND_Y+52*i;
        float dy = b->y-clampf(b->y,y-9,y+9);
        if (sqf(b->x-NPD_STAND_X)+sqf(dy) >= sqf(b->r+7)) continue;
        rail(b,NPD_STAND_X,y-9,NPD_STAND_X,y+9,7,.72f);
        if (s->standups & (1<<i)) return;
        s->standups |= 1<<i;
        s->impacts++; s->total_hits++;
        add_combo(s,1);
        add_cannon_hit(s);
        s->score += (uint32_t)(150*s->mult);
        uint16_t gold = npd_rgb565(255,184,68);
        spark_burst(s,410,y,9,200,gold,.35f,0,0,0);
        if (s->standups == 7) {
            fx_floater(s,242,620,"KICKBACK READY!",gold,2);
            fx_shock(s,30,754,4,56,.45f,3,gold,2);
        }
        return;
    }
}

static void eject_lock(npd_sim_t *s, npd_ball_t *b)
{
    /* Lead the swinging guardian. Pick the nearer surviving shoulder,
     * then the eye. Approach the eye off axis to clear the centre cap. */
    float aim_x = 242, aim_y = 150, best = 1e9f;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        const npd_enemy_t *e = &s->enemies[i];
        if (!e->active || e->y >= b->y-40) continue;
        int guard = e->kind == NPD_EK_BOSS_SHOULDER_L || e->kind == NPD_EK_BOSS_SHOULDER_R;
        int core = e->kind == NPD_EK_BOSS_CORE;
        float rank = dist2(b->x,b->y,e->x,e->y) - (guard ? 2e6f : core ? 1e6f : 0);
        if (rank >= best) continue;
        best = rank;
        aim_x = e->x;
        aim_y = e->y;
        if (guard || core) {
            float t = (b->y-e->y)/1150;
            aim_x = e->hx + npd_sin((s->time+t)*1.1f)*18;
            if (core) aim_x -= 28;
        }
    }
    float dx = aim_x-b->x, dy = aim_y-b->y;
    vnorm(&dx,&dy);
    b->vx = dx*1280; b->vy = dy*1280;
    b->perfect_t = .65f;
    b->lock_t = 0;
    uint16_t gold = npd_rgb565(255,206,90);
    spark_burst(s,b->x,b->y,15,310,gold,.36f,0,0,-220);
    fx_shock(s,b->x,b->y,12,76,.34f,3,gold,2);
    if (s->lock_count == 3) {
        s->lock_count = 0;
        spawn_multiball(s);
        fx_floater(s,222,b->y+50,"LOCK MULTIBALL!",gold,2);
    }
}

static int capture_lock(npd_sim_t *s, npd_ball_t *b)
{
    if (dist2(b->x,b->y,s->saucer_x,s->saucer_y) > sqf(15) || speed_ge(b,680)) return 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i)
        if (s->balls[i].active && s->balls[i].lock_t > 0) return 0;
    b->x = s->saucer_x; b->y = s->saucer_y;
    b->vx = b->vy = b->still_t = 0;
    b->trail_n = 0;
    b->lock_t = NPD_SAUCER_HOLD;
    s->score += (uint32_t)(250*s->mult);
    ++s->lock_count;
    fx_floater(s,b->x,b->y-34,"LOCK!",npd_rgb565(255,204,100),1);
    return 1;
}

static void collide_slingshots(npd_sim_t *s, npd_ball_t *b)
{
    for (int i = 0; i < 2; ++i) {
        npd_slingshot_t *sl = &s->slings[i];
        /* Always resolve solid triangle edges (never ghost through during cooldown
         * or slow contact). Active solenoid kick only fires when armed & approaching. */
        float cx = 0.f, cy = 0.f;
        float best_d = 1e9f; int best_e = -1;
        const float ax[3] = { sl->x1, sl->x2, sl->x3 };
        const float ay[3] = { sl->y1, sl->y2, sl->y3 };
        for (int e = 0; e < 3; ++e) {
            const int e2 = (e + 1) % 3;
            float ccx, ccy;
            const float dd = seg_closest(ax[e], ay[e], ax[e2], ay[e2], b->x, b->y, &ccx, &ccy);
            if (dd < best_d) { best_d = dd; best_e = e; cx = ccx; cy = ccy; }
        }
        const float rr = b->r + 4.f;
        if (best_e < 0 || best_d >= sqf(rr)) continue;
        float nx = b->x - cx, ny = b->y - cy;
        float dl = vlen(nx, ny);
        if (dl < 0.01f) {
            nx = b->x - sl->cx; ny = b->y - sl->cy;
            dl = vlen(nx, ny);
            if (dl < 0.01f) { nx = 0.f; ny = -1.f; dl = 1.f; }
        }
        nx /= dl; ny /= dl;
        /* Ensure outward normal points away from the slingshot centroid */
        if (nx * (cx - sl->cx) + ny * (cy - sl->cy) < 0.f) { nx = -nx; ny = -ny; }
        b->x = cx + nx * rr;
        b->y = cy + ny * rr;
        const float vn = b->vx * nx + b->vy * ny;
        const float odx = b->x - sl->cx, ody = b->y - sl->cy;
        const int approaching = (b->vx * odx + b->vy * ody < -20.f);
        if (sl->cd <= 0.f && approaching) {
            /* Active kicker solenoid fires outward */
            if (vn < 620.f) { const float add = 620.f - vn; b->vx += nx * add; b->vy += ny * add; }
            sl->flash = 1.f; sl->cd = 0.10f;
            s->impacts++; s->total_hits++;
            add_cannon_hit(s);
            s->score += (uint32_t)(40 * s->mult);
            add_combo(s, 1);
            s->shake = npd_maxf(s->shake, 2.5f);
            fx_shock(s, sl->cx, sl->cy, 16.f, 52.f, 0.3f, 4.f, npd_rgb565(255, 90, 210), 0);
            fx_light(s, sl->cx, sl->cy, 66.f, 0.9f, 0.25f, npd_rgb565(255, 70, 190));
            spark_burst(s, cx, cy, 8, 260.f, npd_rgb565(255, 150, 230), 0.4f, 0, 0.f, 0.f);
            for (int k = 0; k < 2; ++k) {
                npd_slingshot_t *o = &s->slings[k];
                o->cd = npd_maxf(o->cd, 0.07f);
            }
        } else if (vn < 0.f) {
            /* Passive solid rubber rebound while on cooldown or gentle touch */
            b->vx -= (1.f + 0.45f) * vn * nx;
            b->vy -= (1.f + 0.45f) * vn * ny;
        }
    }
}

static void collide_speed_pads(npd_sim_t *s, npd_ball_t *b)
{
    if (!in_orbit_ring(b->x,b->y) || npd_absf(b->vx) < npd_absf(b->vy)*.35f) return;
    for (int i = 0; i < 3; ++i) {
        npd_pad_t *p = &s->pads[i];
        if (p->cd > 0.f) continue;
        if (dist2(b->x, b->y, p->x, p->y) > sqf(b->r + 15.f)) continue;
        /* Preserve the direction of travel on either pass. */
        float gx, gy;
        if (b->vx*(b->y-NPD_DOME_CY) - b->vy*(b->x-NPD_DOME_CX) < 0) {
            /* clockwise: velocity tangent = (ty, -tx) * speed, with a kick */
            float tx = -b->y + NPD_DOME_CY;
            float ty = b->x - NPD_DOME_CX;
            const float tl = vlen(tx, ty);
            if (tl < 1.f) break;
            gx = tx / tl; gy = ty / tl;
        } else {
            float tx = b->y - NPD_DOME_CY;
            float ty = -(b->x - NPD_DOME_CX);
            const float tl = vlen(tx, ty);
            if (tl < 1.f) break;
            gx = tx / tl; gy = ty / tl;
        }
        const float sp = vlen(b->vx, b->vy);
        const float target = 1180.f;
        if (sp < target) {
            /* redirect the velocity along the roll tangent at full boost speed */
            b->vx = b->vx * 0.25f + gx * target * 0.85f;
            b->vy = b->vy * 0.25f + gy * target * 0.85f;
        }
        p->flash = 1.f; p->cd = 0.32f;
        s->score += 15u;
        fx_light(s, p->x, p->y, 48.f, 0.8f, 0.24f, npd_rgb565(90, 220, 255));
        fx_shock(s, p->x, p->y, 8.f, 32.f, 0.25f, 2.5f, npd_rgb565(110, 230, 255), 0);
        spark_burst(s, p->x, p->y, 5, 220.f, npd_rgb565(160, 240, 255), 0.3f, 0, 0.f, 0.f);
    }
}

/* ================================================================== */
/* Flippers: lever physics                                             */
/* ================================================================== */
static void step_flipper(npd_flipper_t *f, int pressed, float dt, float jam)
{
    const float prev = f->angle;
    f->recovery = npd_maxf(0,f->recovery-dt);
    if (pressed && !f->pressed) {
        /* A partially returned solenoid cannot deliver a full stroke. */
        float travel = (f->up_angle-prev)/(f->up_angle-f->rest_angle);
        f->stroke = (.22f + .78f * clampf(travel,0,1)) * (1.f-.82f*f->recovery);
        f->recovery = npd_minf(.92f, f->recovery+.32f);
    }
    f->pressed = (uint8_t)pressed;
    float speed = pressed ? NPD_FLIP_SPEED_UP * f->stroke : NPD_FLIP_SPEED_DOWN;
    if (jam > 0 && pressed) speed *= .5f;
    const float target = pressed ? f->up_angle : f->rest_angle;
    f->angle += clampf(target-prev, -speed*dt, speed*dt);
    f->omega = (f->angle-prev)/dt;
    f->lifting = pressed && npd_absf(f->omega) > 1;
    f->glow = clampf(f->glow + dt*(pressed ? 8 : -5),0,1);
}

static void collide_flipper(npd_sim_t *s, npd_ball_t *b, int which)
{
    if (b->y < 700 || b->x < 98 || b->x > 348) return;
    npd_flipper_t *f = &s->flip[which];
    const float tx = npd_cos(f->angle), ty = npd_sin(f->angle);
    float cx, cy;
    float d2 = seg_closest(f->px,f->py,f->px+f->len*tx,f->py+f->len*ty,b->x,b->y,&cx,&cy);
    float rr = b->r + f->thick*.5f;
    if (d2 >= rr*rr) return;
    float d = npd_sqrt(d2);
    float nx = d > .001f ? (b->x-cx)/d : 0, ny = d > .001f ? (b->y-cy)/d : -1;
    b->x = cx+nx*rr;
    b->y = cy+ny*rr;
    float rx = cx-f->px, ry = cy-f->py;
    /* One impulse per swing. Resolve the rubber overlap while the
     * struck ball separates without striking it again on each substep. */
    if (f->lifting && b->hit_cd>0 && b->vx*nx+b->vy*ny>0) return;
    float vn = (b->vx+f->omega*ry)*nx + (b->vy-f->omega*rx)*ny;
    if (vn >= 0) return;
    int catchable = f->pressed && npd_absf(f->omega) < 1 && ny < -.6f && vn > -760;
    float restitution = catchable ? .14f : f->lifting ? .34f : .42f;
    b->vx -= (1+restitution)*vn*nx;
    b->vy -= (1+restitution)*vn*ny;
    if (catchable) {
        /* Gravity rolls the ball into the V at the heel. Dissipate the
         * slide on impact, retain rolling motion while contact persists. */
        float slip = (b->vx*tx+b->vy*ty) * (vn < -60 ? .30f : .009f);
        b->vx -= tx*slip;
        b->vy -= ty*slip;
        b->still_t = 0;
    }
    if (!f->lifting || ny >= -.25f || vn > -100) return;
    float rfrac = (rx*tx+ry*ty)/f->len;
    int lv = s->mods[NPD_MOD_MAGNET];
    if (lv) b->vy -= (75.f + 35.f*lv)*f->stroke;
    if (b->hit_cd > 0) return;
    /* The rubber carries a rolling ball through part of the stroke before
     * release. Further out the moving face, more carry and a later exit
     * angle. Retain the impulse magnitude and mirror the two blades. */
    if (rfrac > .5f && ny < -.6f) {
        float carry = clampf((rfrac-.5f)*1.85f,0,.91f);
        float remaining = npd_absf(f->up_angle-f->angle);
        float angle = (which ? 1 : -1)*npd_minf(carry,remaining)*npd_absf(f->omega)/NPD_FLIP_SPEED_UP;
        float cs = npd_cos(angle), sn = npd_sin(angle);
        float vx = b->vx*cs - b->vy*sn;
        b->vy = b->vx*sn + b->vy*cs;
        b->vx = vx;
    }
    if (rfrac >= .55f && rfrac <= .95f && f->stroke > .9f &&
        npd_absf(f->angle-f->rest_angle) < .68f && npd_absf(f->omega) > 18) {
        b->perfect_t = .86f;
        fx_floater(s,cx,cy-48,"PERFECT!",npd_rgb565(255,221,118),2);
    }
    b->hit_cd = .09f;
    s->impacts++; s->total_hits++;
    add_cannon_hit(s);
    uint16_t col = npd_rgb565(255,198,95);
    spark_burst(s,cx,cy,5,190,col,.25f,0,0,0);
    if (s->mods[NPD_MOD_CHAIN] && speed_ge(b,700)) proc_chain_from(s,cx,cy,-1,0);
}

/* ================================================================== */
/* Shield barrier & cannon                                            */
/* ================================================================== */
static void add_cannon_hit(npd_sim_t *s)
{
    const int lv = s->mods[NPD_MOD_CANNON];
    if (lv <= 0) return;
    if (s->cannon_charge < s->cannon_need) {
        s->cannon_charge++;
        if (s->cannon_charge >= s->cannon_need) {
            s->cannon_charge = s->cannon_need;
            fx_floater(s, 242.f, 690.f, "CANNON READY!", npd_rgb565(160, 245, 255), 2);
            fx_light(s, 242.f, 690.f, 80.f, 0.9f, 0.35f, npd_rgb565(120, 235, 255));
        }
    }
}

static void fire_cannon(npd_sim_t *s)
{
    s->cannon_charge = 0;
    s->cannon_beam_t = 0.34f;
    s->cannon_lock = 1;
    if (s->mods[NPD_MOD_CANNON] > 0) s->cannon_need = (uint8_t)(11 - s->mods[NPD_MOD_CANNON]);
    s->hits_window = 0;
    const int lv = s->mods[NPD_MOD_CANNON];
    const float dmg = 85.f + 35.f * (float)lv;
    s->shake = npd_maxf(s->shake, 10.f);
    s->hitstop = npd_maxf(s->hitstop, 0.045f);
    s->slowmo_t = npd_maxf(s->slowmo_t, 0.16f);
    const float bx = 242.f;
    fx_shock(s, bx, 760.f, 10.f, 90.f, 0.32f, 6.f, npd_rgb565(140, 245, 255), 0);
    fx_light(s, bx, 600.f, 160.f, 1.f, 0.4f, npd_rgb565(100, 230, 255));
    spark_burst(s, bx, 740.f, 26, 520.f, npd_rgb565(190, 250, 255), 0.5f, 0, 0.f, -240.f);
    fx_floater(s, bx, 560.f, "RAIL CANNON!", npd_rgb565(170, 248, 255), 3);
    /* hits every hostile whose x-range intersects the vertical beam */
    for (int j = 0; j < NPD_MAX_ENEMIES; ++j) {
        npd_enemy_t *o = &s->enemies[j];
        if (!o->active || o->hp <= 0.f) continue;
        if (npd_absf(o->x - bx) > o->r + 26.f) continue;
        const float ox = o->x, oy = o->y;
        apply_damage(s, j, dmg, ox, oy, 0.f, -1.f, 1400.f, 1, 1, 0);
        if (s->enemies[j].active) {
            s->enemies[j].flash = 1.f;
            fx_shock(s, s->enemies[j].x, s->enemies[j].y, 12.f, 58.f, 0.3f, 3.f, npd_rgb565(150, 245, 255), 2);
        }
    }
    for (int i = 0; i < NPD_MAX_EMPS; ++i) {
        npd_emp_t *e = &s->emps[i];
        if (!e->active) continue;
        if (npd_absf(e->x - bx) < 30.f) {
            e->active = 0; s->emps_destroyed++;
            fx_shock(s, e->x, e->y, 4.f, 42.f, 0.3f, 3.f, npd_rgb565(150, 245, 255), 0);
            spark_burst(s, e->x, e->y, 12, 300.f, npd_rgb565(170, 245, 255), 0.4f, 0, 0.f, 0.f);
            s->score += (uint32_t)(80 * s->mult);
        }
    }
}

static void collide_shield(npd_sim_t *s, npd_ball_t *b)
{
    if (s->shield_charges == 0 || s->shield_cd > 0.f) return;
    const float barrier_y = 821.f;
    const float r = b->r;
    if (b->vy <= 0.f) return;
    if (b->y + r < barrier_y || b->y - r > barrier_y + 8.f) return;
    if (b->x < 170.f || b->x > 322.f) return;
    b->y = barrier_y - r;
    b->vy = -npd_maxf(npd_absf(b->vy) * 0.72f, 680.f - 60.f * (float)(s->stage));
    b->vx *= 0.85f;
    --s->shield_charges;
    if (!s->shield_charges) {
        s->shield_hits = 0;
        s->shield_recharging = 1;
        s->shield_base = s->total_hits;
    }
    s->shield_cd = 0.22f;
    s->shield_flash = 1.f;
    s->impacts++; s->shields_saved++;
    add_cannon_hit(s);
    s->score += (uint32_t)(80 * s->mult);
    add_combo(s, 1);
    fx_shock(s, b->x, barrier_y, 8.f, 56.f, 0.32f, 4.f, npd_rgb565(90, 235, 255), 0);
    fx_light(s, b->x, barrier_y, 100.f, 1.f, 0.3f, npd_rgb565(80, 230, 255));
    spark_burst(s, b->x, barrier_y, 10, 320.f, npd_rgb565(150, 245, 255), 0.45f, 0, 0.f, -170.f);
}

/* ================================================================== */
/* Ball vs hostiles and projectiles                                    */
/* ================================================================== */
static void collide_enemies(npd_sim_t *s, npd_ball_t *b)
{
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        npd_enemy_t *e = &s->enemies[i];
        if (!e->active || e->hp <= 0.f) continue;
        if (e->hit_cd > 0.f) continue;
        const float rr = b->r + e->r;
        const float dx = b->x - e->x, dy = b->y - e->y;
        if (dx * dx + dy * dy >= rr * rr) continue;
        float d = npd_sqrt(dx * dx + dy * dy);
        float nx, ny;
        if (d < 0.001f) { nx = 0.f; ny = -1.f; d = 0.001f; } else { nx = dx / d; ny = dy / d; }
        const float pen = rr - d;
        b->x += nx * pen; b->y += ny * pen;
        const float speed = vlen(b->vx, b->vy);
        /* bounce */
        const float e_restitution = e->kind == NPD_EK_DRONE ? 0.92f : 0.78f;
        const float vn = b->vx * nx + b->vy * ny;
        if (vn < 0.f) {
            const float jn = -(1.f + e_restitution) * vn;
            b->vx += jn * nx; b->vy += jn * ny;
        }
        if (speed < 45.f && vn < 0) {
            b->vx += nx * 32.f; b->vy += ny * 32.f;
        }
        s->impacts++; s->total_hits++;
        add_cannon_hit(s);
        e->last_ball = (int8_t)b->id;
        e->hit_cd = 0.0625f;
        const float base = 12.f + speed * 0.028f;
        const float px = e->x + nx * e->r, py = e->y + ny * e->r;
        if (speed_crit(s->mods[NPD_MOD_CRIT],speed)) {
            b->crit_t = 1.4f;
        }
        const int power = b->perfect_t > 0 ? HIT_PERFECT : s->spinner_charge >= 8 ? HIT_CRIT : HIT_NORMAL;
        if (power == HIT_CRIT) s->spinner_charge = 0;
        b->perfect_t = 0;
        apply_damage(s, i, base, px, py, nx, ny, speed, power, 1, 0);
        if (s->mods[NPD_MOD_FIRE] > 0) b->flame_t = 0.7f;
        if (s->mods[NPD_MOD_CHAIN] > 0) { b->elec_t = 0.7f; proc_chain_from(s, px, py, i, 0); }
        /* bigger pop for fast hits */
        if (speed > 900.f) s->hitstop = npd_maxf(s->hitstop, 0.03f);
    }
}

static void collide_emps(npd_sim_t *s, npd_ball_t *b)
{
    for (int i = 0; i < NPD_MAX_EMPS; ++i) {
        npd_emp_t *e = &s->emps[i];
        if (!e->active) continue;
        if (e->hit_cd > 0.f) continue;
        const float rr = b->r + 11.f;
        const float dx = b->x - e->x, dy = b->y - e->y;
        if (dx * dx + dy * dy >= rr * rr) continue;
        float d = npd_sqrt(dx * dx + dy * dy);
        float nx = 0.f, ny = 1.f;
        if (d > 0.001f) { nx = dx / d; ny = dy / d; }
        (void)ny;
        e->hit_cd = 0.25f;
        e->flash = 1.f;
        if (b->perfect_t > 0 || b->crit_t > 0.f || speed_ge(b, 900.f)) {
            /* crit ball / fast ball shatters EMP */
            e->active = 0; s->emps_destroyed++;
            s->score += (uint32_t)(120 * s->mult);
            fx_shock(s, e->x, e->y, 6.f, 52.f, 0.3f, 3.f, npd_rgb565(180, 150, 255), 0);
            spark_burst(s, e->x, e->y, 14, 320.f, npd_rgb565(200, 160, 255), 0.4f, 0, 0.f, 0.f);
            fx_floater(s, e->x, e->y - 20.f, "EMP DOWN", npd_rgb565(210, 180, 255), 2);
        } else {
            /* EMP scrambles ball velocity */
            const float sp = npd_maxf(vlen(b->vx, b->vy), 420.f);
            float ang = npd_atan2(b->vy, b->vx) + (nx >= 0.f ? 1.0f : -1.0f);
            b->vx = npd_cos(ang) * sp * 0.8f;
            b->vy = npd_sin(ang) * sp * 0.8f - 120.f;
            e->vx = -e->vx; e->vy = -e->vy;
            fx_shock(s, e->x, e->y, 5.f, 36.f, 0.25f, 3.f, npd_rgb565(170, 130, 255), 0);
            fx_floater(s, e->x, e->y - 18.f, "EMP STUN", npd_rgb565(190, 160, 255), 1);
            s->shake = npd_maxf(s->shake, 5.f);
        }
    }
}

/* ================================================================== */
/* Stage logic: enemy motion, boss AI, vortex, spawns                  */
/* ================================================================== */
static void update_enemies(npd_sim_t *s, float dt)
{
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        npd_enemy_t *e = &s->enemies[i];
        if (!e->active) continue;
        e->anim_t += dt;
        e->age += dt;
        if (e->flash > 0.f) e->flash = npd_maxf(0.f, e->flash - dt * 5.5f);
        if (e->shield_flash > 0.f) e->shield_flash = npd_maxf(0.f, e->shield_flash - dt * 4.5f);
        if (e->hit_cd > 0.f) e->hit_cd -= dt;
        if (e->hp <= 0.f) { e->active = 0; continue; }
        switch (e->kind) {
        case NPD_EK_DRONE:
            e->x = e->hx + npd_sin(e->anim_t * 1.15f) * 24.f;
            e->y = e->hy + npd_cos(e->anim_t * 1.6f) * 9.f;
            e->angle = 0.f;
            break;
        case NPD_EK_WALKER:
            e->x = e->hx + npd_sin(e->anim_t * 0.8f + (float)i) * 16.f;
            e->y = e->hy + npd_sin(e->anim_t * 1.3f) * 6.f;
            e->angle = 0.f;
            break;
        case NPD_EK_TURRET:
            e->angle = e->angle0 + npd_sin(e->anim_t * 0.9f) * 0.38f;
            break;
        case NPD_EK_ELITE:
            e->angle = e->angle0 + npd_sin(e->anim_t * 1.2f + (float)i) * 1.15f;
            e->x = e->hx + npd_sin(e->anim_t * 0.7f + (float)i) * 10.f;
            break;
        case NPD_EK_BOSS_SHOULDER_L:
        case NPD_EK_BOSS_SHOULDER_R: {
            const int phase = s->boss_eye_open_t > 0.f ? 2 : (s->boss_phase ? 1 : 0);
            const float py = phase == 0 ? 0.f : (phase == 1 ? 12.f : 26.f);
            e->x = e->hx + npd_sin(s->time * 1.1f) * 18.f;
            e->y = e->hy + py;
            e->angle = e->angle0 + (phase == 2 ? npd_sin(e->anim_t * 4.f) * 0.3f : 0.f);
            break;
        }
        case NPD_EK_BOSS_CORE: {
            const int phase = s->boss_eye_open_t > 0.f ? 2 : (s->boss_phase ? 1 : 0);
            e->x = 242.f + npd_sin(s->time * 1.1f) * 18.f;
            e->y = 232.f + (phase == 0 ? 0.f : (phase == 1 ? 12.f : 30.f));
            e->angle = 0.f;
            break;
        }
        case NPD_EK_REPAIR: {
            /* fly toward the most damaged boss part (or core) */
            int target = -1;
            for (int j = 0; j < NPD_MAX_ENEMIES; ++j) {
                npd_enemy_t *o = &s->enemies[j];
                if (!o->active || o->hp <= 0.f) continue;
                if (o->kind == NPD_EK_BOSS_SHOULDER_L || o->kind == NPD_EK_BOSS_SHOULDER_R || o->kind == NPD_EK_BOSS_CORE) {
                    if (target < 0 || o->hp / o->max_hp < s->enemies[target].hp / s->enemies[target].max_hp) target = j;
                }
            }
            if (target >= 0) {
                const float tx = s->enemies[target].x, ty = s->enemies[target].y - 38.f;
                const float dx = tx - e->x, dy = ty - e->y;
                const float dl = npd_maxf(vlen(dx, dy), 1.f);
                e->vx = dx / dl * 58.f; e->vy = dy / dl * 58.f;
                e->x += e->vx * dt; e->y += e->vy * dt;
                e->angle = npd_atan2(dy, dx);
                if (dl < 34.f) {
                    /* reached boss: heal it and vanish */
                    s->enemies[target].hp = npd_minf(s->enemies[target].max_hp,
                                                     s->enemies[target].hp + s->enemies[target].max_hp * 0.12f);
                    s->enemies[target].flash = 0.4f;
                    fx_floater(s, e->x, e->y - 16.f, "REPAIR", npd_rgb565(120, 255, 160), 1);
                    fx_shock(s, e->x, e->y, 4.f, 30.f, 0.25f, 2.f, npd_rgb565(120, 255, 160), 0);
                    e->active = 0;
                }
            } else {
                e->active = 0;
            }
            if (e->age > 12.f) e->active = 0;
            break;
        }
        default: break;
        }
    }
}

static void update_boss(npd_sim_t *s, float dt)
{
    if (s->boss_alive) {
        if (s->boss_eye_open_t > 0.f) {
            s->boss_eye_open_t -= dt;
            if (s->boss_eye_open_t <= 0.f) {
                s->boss_eye_open_t = 0.f;
                s->boss_phase = 1;
                s->boss_eye_cd = 7.0f;
                fx_floater(s, 242.f, 164.f, "CORE CLOSED", npd_rgb565(255, 120, 100), 2);
            }
        } else if (s->boss_phase >= 1 && s->boss_eye_cd > 0.f) {
            s->boss_eye_cd -= dt;
            if (s->boss_eye_cd <= 0.f) {
                s->boss_eye_open_t = 8.0f;
                fx_floater(s, 242.f, 164.f, "CORE EXPOSED!", npd_rgb565(255, 230, 120), 3);
                fx_shock(s, 242.f, 232.f, 20.f, 170.f, 0.6f, 5.f, npd_rgb565(255, 150, 70), 0);
            }
        }
        if (s->stage == 0) {
            s->boss_barrel_t -= dt;
            if (s->boss_barrel_t <= 0) {
                s->boss_barrel_t = 5.f;
                for (int side = -1; side <= 1; side += 2) {
                    int occupied = 0;
                    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
                        const npd_enemy_t *e = &s->enemies[i];
                        if (e->active && e->kind == NPD_EK_BARREL && (e->x - 242) * side > 0)
                            occupied = 1;
                    }
                    if (occupied) continue;
                    const int x = 242 + 52 * side;
                    add_enemy(s, NPD_EK_BARREL, x, 304, 15, 14);
                    fx_shock(s, x, 304, 6, 40, .36f, 3, npd_rgb565(255, 146, 40), 1);
                }
            }
        }
        s->boss_emp_t -= dt;
        if (s->boss_emp_t <= 0.f) {
            s->boss_emp_t = s->stage == 0 ? 4.5f : s->stage == 1 ? 2.7f : 3.4f;
            int n_emp = 0;
            for (int i = 0; i < NPD_MAX_EMPS; ++i) if (s->emps[i].active) n_emp++;
            const npd_enemy_t *core = npd_sim_boss_core(s);
            if (n_emp < 4 && core) {
                for (int i = 0; i < NPD_MAX_EMPS; ++i) {
                    npd_emp_t *e = &s->emps[i];
                    if (e->active) continue;
                    memset(e, 0, sizeof(*e));
                    e->active = 1;
                    int side = s->emp_side;
                    s->emp_side ^= 1;
                    e->x = core->x + (side ? 54 : -54);
                    e->y = core->y + 48;
                    e->vy = s->stage == 0 ? 190 : s->stage == 1 ? 166 : 212;
                    float target = s->flip[side].px + (side ? -42 : 42);
                    e->vx = (target-e->x)*e->vy / (766-e->y);
                    e->life = 12.f;
                    e->last_ball = -1;
                    fx_shock(s, e->x, e->y, 4.f, 36.f, 0.3f, 3.f, npd_rgb565(150, 110, 255), 0);
                    break;
                }
            }
        }
        /* summon repair drone */
        if (s->stage == 2) s->boss_repair_t -= dt;
        if (s->stage == 2 && s->boss_repair_t <= 0.f) {
            s->boss_repair_t = 9.0f;
            int repairs = 0;
            for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
                if (s->enemies[i].active && s->enemies[i].hp > 0.f && s->enemies[i].kind == NPD_EK_REPAIR) repairs++;
            if (repairs < 2) {
                npd_enemy_t *r = add_enemy(s, NPD_EK_REPAIR, 410.f, 180.f, 11.f, 16.f);
                if (r) {
                    r->x = 410.f; r->y = 180.f - (float)repairs * 26.f;
                    fx_shock(s, r->x, r->y, 4.f, 30.f, 0.3f, 2.5f, npd_rgb565(120, 255, 160), 0);
                    fx_floater(s, r->x, r->y - 18.f, "REPAIR UNIT", npd_rgb565(120, 255, 160), 1);
                }
            }
        }
    }
    if (s->boss_death_t > 0.f) {
        s->boss_death_t -= dt;
        /* continuous chain of explosions during the slow-motion death */
        if ((s->frame & 3u) == 0u) {
            const float ex = 242.f + rand_range(s, -100.f, 100.f);
            const float ey = 232.f + rand_range(s, -46.f, 46.f);
            const uint16_t col = (npd_sim_rand(s) & 1u) ? npd_rgb565(255, 170, 70) : npd_rgb565(255, 240, 190);
            fx_shock(s, ex, ey, 10.f, rand_range(s, 60.f, 150.f), rand_range(s, 0.5f, 0.9f), 5.f, col, 3);
            fx_light(s, ex, ey, 130.f, 1.f, 0.5f, npd_rgb565(255, 150, 60));
            spark_burst(s, ex, ey, 18, 480.f, col, 0.8f, 0, 0.f, 0.f);
            s->shake = npd_maxf(s->shake, 10.f);
        }
        if (s->boss_death_t <= 0.f) {
            s->boss_death_t = 0.f;
            fx_shock(s, 242.f, 232.f, 30.f, 280.f, 1.1f, 9.f, npd_rgb565(255, 235, 180), 3);
            s->shake = npd_maxf(s->shake, 24.f);
            s->slowmo_t = npd_maxf(s->slowmo_t, 1.0f);
        }
    }
}

static void update_emps(npd_sim_t *s, float dt)
{
    for (int i = 0; i < NPD_MAX_EMPS; ++i) {
        npd_emp_t *e = &s->emps[i];
        if (!e->active) continue;
        e->life -= dt;
        if (e->flash > 0.f) e->flash = npd_maxf(0.f, e->flash - dt * 5.f);
        if (e->hit_cd > 0.f) e->hit_cd -= dt;
        e->x += e->vx * dt;
        e->y += e->vy * dt;
        if (e->y > 840) e->active = 0;
        if (e->x < 60.f) { e->x = 60.f; e->vx = npd_absf(e->vx); }
        if (e->x > 422.f) { e->x = 422.f; e->vx = -npd_absf(e->vx); }
        if (e->life <= 0.f) e->active = 0;
        if ((s->frame % 6u) == 0u) {
            fx_particle(s, e->x + rand_range(s, -8.f, 8.f), e->y + rand_range(s, -8.f, 8.f),
                        rand_range(s, -30.f, 30.f), rand_range(s, 20.f, 70.f),
                        0.32f, 2.0f, npd_rgb565(180, 130, 255), 0);
        }
    }
}

/* Check after ball interception, against the actual sweeping capsule. */
static void jam_flippers(npd_sim_t *s)
{
    for (int i = 0; i < NPD_MAX_EMPS; ++i) {
        npd_emp_t *e = &s->emps[i];
        if (!e->active || e->vy <= 0 || e->y < 700) continue;
        for (int j = 0; j < 2; ++j) {
            const npd_flipper_t *f = &s->flip[j];
            if (seg_closest(f->px,f->py,f->px+npd_cos(f->angle)*f->len,
                            f->py+npd_sin(f->angle)*f->len,e->x,e->y,0,0) > sqf(11+f->thick*.5f)) continue;
            e->active = 0;
            s->flip_jam_t[j] = 1.2f;
            uint16_t color = s->stage == 1 ? npd_rgb565(155,216,255) : npd_rgb565(255,112,50);
            fx_floater(s,e->x,e->y-50,"JAMMED!",color,2);
            spark_burst(s,e->x,e->y,12,200,color,.38f,0,0,-180);
            break;
        }
    }
}

static void update_vortex(npd_sim_t *s, float dt)
{
    if (!s->vortex.active) return;
    s->vortex.angle += dt * 2.4f;
    for (int i = 0; i < NPD_MAX_BALLS; ++i) {
        npd_ball_t *b = &s->balls[i];
        if (!b->active || b->held || b->lock_t > 0) continue;
        const float dx = s->vortex.x - b->x, dy = s->vortex.y - b->y;
        const float d = vlen(dx, dy);
        if (d > VORTEX_REACH || d < 1.f) continue;
        const float fall = 1.f - d / VORTEX_REACH;
        const float inv = 1.f / d;
        const float nx = dx * inv, ny = dy * inv;
        const float tx = -ny, ty = nx;
        const float pull = 780.f * fall * s->vortex.strength;
        const float swirl = 640.f * fall * s->vortex.strength;
        b->vx += (nx * pull + tx * swirl) * dt;
        b->vy += (ny * pull + ty * swirl) * dt;
        if ((s->frame % 4u) == 0u) {
            fx_particle(s, b->x, b->y, -tx * 60.f, -ty * 60.f, 0.35f, 2.2f,
                        npd_rgb565(120, 150, 255), 0);
        }
    }
}

static float ball_max_speed(const npd_sim_t *s)
{
    return NPD_PLAY_SPEED_MAX + (s->mods[NPD_MOD_TITAN] > 0 ? 120.f : 0.f);
}

/* ================================================================== */
/* Ball trajectory step: integrate, collide, drain                     */
/* ================================================================== */
static void step_ball(npd_sim_t *s, npd_ball_t *b, float dt)
{
    if (!b->active) return;
    if (b->held) {
        /* held on plunger: track the column */
        b->x = NPD_LANE_X;
        b->y = NPD_LANE_FLOOR_Y - b->r;
        b->vx = 0.f; b->vy = 0.f;
        return;
    }
    if (b->lock_t > 0) {
        b->vx = b->vy = 0;
        b->lock_t -= dt;
        if (b->lock_t <= .00001f) eject_lock(s,b);
        return;
    }
    b->perfect_t = npd_maxf(0, b->perfect_t - dt);
    b->hit_cd = b->hit_cd > 0.f ? npd_maxf(0.f, b->hit_cd - dt) : 0.f;
    if (b->crit_t > 0.f) b->crit_t = npd_maxf(0.f, b->crit_t - dt);
    if (b->elec_t > 0.f) b->elec_t = npd_maxf(0.f, b->elec_t - dt);
    if (b->flame_t > 0.f) b->flame_t = npd_maxf(0.f, b->flame_t - dt);

    /* Reduced slope in the dome, rolling drag across the table. */
    const float g = (b->y < NPD_DOME_CY && in_orbit_ring(b->x, b->y)) ? GRAV * 0.62f : GRAV;
    float damping = 1.f - .21f*dt;
    b->vx *= damping;
    b->vy = (b->vy + g*dt)*damping;

    /* MAGNET module: gentle homing toward the nearest hostile */
    const int lv_mag = s->mods[NPD_MOD_MAGNET];
    if (lv_mag > 0) {
        int best = -1; float best_d = sqf(260.f);
        for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
            npd_enemy_t *e = &s->enemies[i];
            if (!e->active || e->hp <= 0.f) continue;
            if (e->kind == NPD_EK_BOSS_CORE && s->boss_eye_open_t <= 0.f) continue;
            const float dd = dist2(b->x, b->y, e->x, e->y);
            if (dd < best_d && dd > sqf(40.f)) { best_d = dd; best = i; }
        }
        if (best >= 0) {
            const npd_enemy_t *e = &s->enemies[best];
            float dx = e->x - b->x, dy = e->y - b->y;
            const float dl = npd_maxf(vlen(dx, dy), 1.f);
            const float f = 260.f + 110.f * (float)(lv_mag - 1);
            b->vx += (dx / dl) * f * dt;
            b->vy += (dy / dl) * f * dt;
            if ((s->frame % 8u) == 0u)
                fx_particle(s, b->x, b->y, rand_range(s, -24.f, 24.f), rand_range(s, -24.f, 24.f),
                            0.3f, 2.0f, npd_rgb565(110, 200, 255), 0);
        }
    }

    /* speed cap */
    const float maxv = ball_max_speed(s);
    float sp = vlen(b->vx, b->vy);
    if (sp > maxv) { b->vx *= maxv / sp; b->vy *= maxv / sp; sp = maxv; }
    if (sp < 30.f && !b->held) {
        /* anti-stuck low-speed accumulator */
        b->still_t += dt;
        if (b->still_t > 0.25f) {
            /* gentle micro-nudge while slow so balls keep rolling */
            const float a = rand_range(s, 0.f, 6.2831853f);
            b->vx += npd_cos(a) * 26.f * dt * 60.f * 0.25f;
            b->vy += npd_sin(a) * 26.f * dt * 60.f * 0.25f;
        }
        if (b->still_t >= 1.5f) {
            b->still_t = 0.f;
            const float a = rand_range(s, 0.f, 6.2831853f);
            b->vx += npd_cos(a) * 240.f;
            b->vy += npd_sin(a) * 240.f - 90.f;
            s->stuck_rescues++;
            fx_shock(s, b->x, b->y, 4.f, 28.f, 0.3f, 2.f, npd_rgb565(200, 220, 255), 0);
        }
    } else {
        b->still_t = 0.f;
    }

    float old_y = b->y;
    b->x += b->vx * dt;
    b->y += b->vy * dt;

    /* collisions */
    collide_walls(s, b);
    rollover(s,b);
    spinner_pass(s,b,old_y);
    standups(s,b);
    if (capture_lock(s,b)) return;
    collide_bumpers(s, b);
    collide_targets(s, b);
    collide_slingshots(s, b);
    collide_flipper(s, b, 0);
    collide_flipper(s, b, 1);
    collide_enemies(s, b);
    collide_emps(s, b);
    collide_shield(s, b);
    collide_speed_pads(s, b);

    /* Moving armour and projectile contacts can displace a ball back
     * through an inner rail. Resolve the complete cabinet after impacts. */
    collide_walls(s,b);
    sp = vlen(b->vx,b->vy);
    if (sp > maxv) { b->vx *= maxv/sp; b->vy *= maxv/sp; }

    /* drain */
    if (b->y > 846.f && b->x > 16.f && b->x < 430.f) {
        b->active = 0;
        /* ball-save protection */
        /* Demo / attract mode: keep the show rolling with a periodic rescue so
         * the showcase and title attract reel never stall on a lost ball. */
        if ((s->demo || s->attract) && !npd_sim_active_balls(s) && s->demo_save_cd <= 0.f) {
            b->outlane = 0;
            b->active = 1;
            b->x = 242.f + rand_range(s, -50.f, 50.f); b->y = 660.f;
            b->vx = rand_range(s, -240.f, 240.f); b->vy = -780.f;
            s->demo_save_cd = 0.8f;
            s->ball_save_t = npd_maxf(s->ball_save_t, 0.5f);
            fx_shock(s, b->x, 730.f, 20.f, 120.f, 0.45f, 5.f, npd_rgb565(110, 235, 255), 0);
            fx_light(s, b->x, 750.f, 130.f, 0.9f, 0.4f, npd_rgb565(90, 230, 255));
            return;
        }
        if (!b->outlane && s->ball_save_t > 0.f) {
            b->active = 1;
            b->x = 242.f; b->y = 700.f;
            b->vx = rand_range(s, -180.f, 180.f); b->vy = -660.f;
            s->ball_save_t = 0.f;
            s->shields_saved++;
            fx_floater(s, 242.f, 700.f, "BALL SAVED!", npd_rgb565(130, 245, 255), 2);
            fx_shock(s, 242.f, 730.f, 20.f, 140.f, 0.5f, 5.f, npd_rgb565(110, 235, 255), 0);
            fx_light(s, 242.f, 750.f, 150.f, 1.f, 0.45f, npd_rgb565(90, 230, 255));
            return;
        }
    }
}

/* ================================================================== */
/* AI (demo / attract / tests)                                        */
/* ================================================================== */
void npd_sim_ai_input(npd_sim_t *s, npd_sim_input_t *io)
{
    memset(io, 0, sizeof(*io));
    /* launch */
    npd_ball_t *held = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i) if (s->balls[i].active && s->balls[i].held) held = &s->balls[i];
    if (held) {
        if (s->ai_launch_phase == 0) {
            s->ai_launch_t += DT;
            io->launch = 1;
            io->launch_charge = npd_minf(.76f+.09f*s->stage, .20f + s->ai_launch_t * 1.5f);
            if (s->ai_launch_t >= 0.55f) s->ai_launch_phase = 1;
        } else {
            /* release the plunger on this tick */
            io->launch = 0;
            io->launch_charge = 0.f;
            s->ai_launch_t = 0.f;
            s->ai_launch_phase = 0;
        }
        return;
    }
    s->ai_launch_t = 0.f;

    /* Plan the contact angle from the time to sweep into a falling ball.
     * Catch a slow feed at the heel first, then release and wait for it
     * to roll into the outer half. Do not retrigger a returning blade. */
    for (int side = 0; side < 2; ++side) {
        const npd_flipper_t *f = &s->flip[side];
        float dir = side ? -1.f : 1.f;
        s->ai_hold[side] = npd_maxf(0,s->ai_hold[side]-DT);
        if (s->ai_hold[side] <= 0 && npd_absf(f->angle-f->rest_angle)<.01f) {
            for (int i=0;i<NPD_MAX_BALLS;++i) {
                const npd_ball_t *b=&s->balls[i];
                if (!b->active || b->held || b->outlane || b->vy < 0 || b->y<630 || b->y>801) continue;
                float dx = (b->x-f->px)*dir;
                float vx = b->vx*dir;
                float target = s->boss_alive && npd_sim_boss_shoulder(s,side) ?
                               npd_sim_boss_shoulder(s,side)->x : 242;
                float slope = clampf((target-b->x)*dir/500.f,-.35f,.38f);
                float lead = (.47f-slope)/(s->flip_jam_t[side]>0 ? 12 : 24) + .008f;
                float meet = dx+vx*lead;
                if (meet<0 || meet>f->len+b->r+4) continue;
                if (b->y<710 && b->vy<440 && meet<40 && meet>8 && npd_absf(vx)<140) {
                    s->ai_hold[side]=.53f;
                } else if (meet>=44 && b->y+b->vy*lead+370*lead*lead >= f->py-16+slope*meet) {
                    s->ai_hold[side]=.085f;
                }
                if (s->ai_hold[side]>0) break;
            }
        }
        if (side) io->right = s->ai_hold[side]>0;
        else io->left = s->ai_hold[side]>0;
    }
    /* emergency crit/cannon: if a ball is fast approaching a flipper, make sure
     * it gets flipped; if cannon is charged, tap both flippers together. */
    if (s->mods[NPD_MOD_CANNON] > 0 && s->cannon_charge >= s->cannon_need && !s->cannon_lock) {
        io->left = 1; io->right = 1; s->ai_hold[0] = 0.10f; s->ai_hold[1] = 0.10f;
    } else if (s->mods[NPD_MOD_CANNON] > 0 && s->cannon_charge < s->cannon_need) {
        s->cannon_lock = 0;
    }
    /* Use the regular nudge to move a projected centre drain onto a tip. */
    for (int i=0;i<NPD_MAX_BALLS && s->nudge_cd<=0;++i) {
        const npd_ball_t *b=&s->balls[i];
        if (!b->active || b->held || b->outlane || b->y<605 || b->y>720 || b->vy<100) continue;
        float t = (760-b->y)/(b->vy+80);
        float pred = b->x+b->vx*t;
        if (npd_absf(pred-223)<26 && t<.38f) {
            io->nudge=1;
            io->nudge_dir=pred<223 ? -1 : 1;
        }
    }
}

/* ================================================================== */
/* FX tick                                                             */
/* ================================================================== */
static void update_fx(npd_sim_t *s, float dt)
{
    for (int i = 0; i < NPD_MAX_PARTICLES; ++i) {
        npd_particle_t *p = &s->particles[i];
        if (!p->active) continue;
        p->life -= dt;
        if (p->life <= 0.f) { p->active = 0; continue; }
        p->x += p->vx * dt; p->y += p->vy * dt;
        if (p->kind == 0) { p->vx *= (1.f - 2.0f * dt); p->vy *= (1.f - 2.0f * dt); }
        else if (p->kind == 1) { p->vy -= 70.f * dt; p->vx *= (1.f - 1.4f * dt); }
        else { p->vy += 520.f * dt; p->vx *= (1.f - 0.7f * dt); }
    }
    for (int i = 0; i < NPD_MAX_SHOCKS; ++i) {
        npd_shock_t *p = &s->shocks[i];
        if (!p->active) continue;
        p->life -= dt;
        if (p->life <= 0.f) { p->active = 0; continue; }
        const float u = 1.f - p->life / p->max_life;
        p->r = p->r0 + (p->r1 - p->r0) * (1.f - sqf(1.f - u));
    }
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i) {
        npd_floater_t *f = &s->floaters[i];
        if (!f->active) continue;
        f->life -= dt;
        if (f->life <= 0.f) { f->active = 0; continue; }
        f->y += f->vy * dt;
        f->vy *= (1.f - 1.8f * dt);
    }
    for (int i = 0; i < NPD_MAX_CHAINS; ++i) {
        npd_chain_t *c = &s->chains[i];
        if (!c->active) continue;
        c->life -= dt;
        if (c->life <= 0.f) c->active = 0;
    }
    for (int i = 0; i < NPD_MAX_LIGHTS; ++i) {
        npd_light_t *l = &s->lights[i];
        if (!l->active) continue;
        l->life -= dt;
        if (l->life <= 0.f) l->active = 0;
    }
}

/* ================================================================== */
/* Flow: stage clear, ball drain / respawn, result                    */
/* ================================================================== */
static void enter_clear(npd_sim_t *s)
{
    s->state = NPD_ST_CLEAR;
    s->state_t = 0.f;
    s->clear_t = 1.5f;
    s->slowmo_t = npd_maxf(s->slowmo_t, 0.9f);
    s->shake = npd_maxf(s->shake, 12.f);
    fx_floater(s, 242.f, 360.f, "STAGE CLEAR!", npd_rgb565(255, 245, 200), 3);
    fx_shock(s, 242.f, 420.f, 20.f, 260.f, 0.9f, 7.f, npd_rgb565(255, 220, 120), 0);
    s->score += (uint32_t)(1000 * (s->stage + 1));
    s->ball_save_t = 0;
}

/* Called when a ball body was removed and no balls remain. */
static void handle_no_balls(npd_sim_t *s)
{
    if (s->attract) {
        /* instant respawn in attract mode */
        npd_sim_start_stage(s, 1);
        return;
    }
    if (s->lives > 0) {
        s->lives--;
        if (s->lives > 0) {
            s->respawn_t = 0.9f;
            fx_floater(s, 242.f, 660.f, "BALL LOST", npd_rgb565(255, 140, 140), 2);
        } else {
            s->state = NPD_ST_RESULT;
            s->state_t = 0.f;
            s->win = 0;
            s->slowmo_t = 1.2f;
            s->shake = npd_maxf(s->shake, 10.f);
            fx_shock(s, 242.f, 760.f, 20.f, 220.f, 0.8f, 6.f, npd_rgb565(255, 90, 90), 3);
        }
    }
}

static void respawn_ball(npd_sim_t *s)
{
    if (s->state != NPD_ST_PLAY) return;
    npd_ball_t *b = spawn_ball(s, NPD_LANE_X, NPD_LANE_FLOOR_Y - BALL_R0, 0.f, 0.f, 0);
    if (b) {
        b->held = 1;
        b->r = ball_radius_for(s);
        b->y = NPD_LANE_FLOOR_Y - b->r;
    }
    s->ai_launch_t = 0.f;
    s->ai_launch_phase = 0;
    s->launch_charge = 0.f;
    s->launch_flash = 0.f;
    s->ball_save_t = 0.f;
}

/* ================================================================== */
/* Main tick                                                           */
/* ================================================================== */
static int state_is_play(const npd_sim_t *s)
{
    return s->state == NPD_ST_PLAY || (s->attract && s->state == NPD_ST_TITLE);
}

static int state_is_attract_game(const npd_sim_t *s)
{
    return s->attract && (s->state == NPD_ST_TITLE || s->state == NPD_ST_PLAY || s->state == NPD_ST_CLEAR);
}

void npd_sim_tick(npd_sim_t *s, const npd_sim_input_t *in)
{
    npd_sim_input_t empty;
    if (!in) { memset(&empty, 0, sizeof(empty)); in = &empty; }
    s->frame++;
    s->fx_time += DT;
    s->state_t += DT;
    s->time_scale = 1.f;

    /* Global timers that run in every state. */
    if (s->hitstop > 0.f) s->hitstop = npd_maxf(0.f, s->hitstop - DT);
    if (s->shake > 0.f) s->shake = npd_maxf(0.f, s->shake - DT * 42.f);
    if (s->nudge_cd > 0.f) s->nudge_cd = npd_maxf(0.f, s->nudge_cd - DT);
    if (s->slowmo_t > 0.f) s->slowmo_t = npd_maxf(0.f, s->slowmo_t - DT);
    if (s->launch_flash > 0.f) s->launch_flash = npd_maxf(0.f, s->launch_flash - DT * 4.f);
    if (s->mult_pop > 0.f) s->mult_pop = npd_maxf(0.f, s->mult_pop - DT * 4.f);
    s->shield_cd = npd_maxf(0, s->shield_cd - DT);
    if (s->shield_flash > 0.f) s->shield_flash = npd_maxf(0.f, s->shield_flash - DT * 4.5f);
    if (s->cannon_beam_t > 0.f) s->cannon_beam_t = npd_maxf(0.f, s->cannon_beam_t - DT);
    if (s->boss_eye_open_t > 0.f && s->state == NPD_ST_CLEAR) s->boss_eye_open_t = npd_maxf(0.f, s->boss_eye_open_t - DT);
    if (s->combo_t > 0.f) {
        s->combo_t -= DT;
        if (s->combo_t <= 0.f) { s->combo = 0; s->mult = s->base_mult; }
    }
    if (s->chain_cd > 0.f) s->chain_cd = npd_maxf(0.f, s->chain_cd - DT);
    for (int i = 0; i < 3; ++i) {
        if (s->bumpers[i].flash > 0.f) s->bumpers[i].flash = npd_maxf(0.f, s->bumpers[i].flash - DT * 4.5f);
        if (s->bumpers[i].pulse > 0.f) s->bumpers[i].pulse = npd_maxf(0.f, s->bumpers[i].pulse - DT * 4.f);
        if (s->targets[i].flash > 0.f) s->targets[i].flash = npd_maxf(0.f, s->targets[i].flash - DT * 4.f);
        if (s->pads[i].cd > 0.f) s->pads[i].cd = npd_maxf(0.f, s->pads[i].cd - DT);
        if (s->pads[i].flash > 0.f) s->pads[i].flash = npd_maxf(0.f, s->pads[i].flash - DT * 4.f);
    }
    for (int i = 0; i < 2; ++i) {
        if (s->slings[i].flash > 0.f) s->slings[i].flash = npd_maxf(0.f, s->slings[i].flash - DT * 5.f);
        if (s->slings[i].cd > 0.f) s->slings[i].cd = npd_maxf(0.f, s->slings[i].cd - DT);
    }
    if (s->vortex.active) {
        for (int i = 0; i < NPD_MAX_BALLS; ++i) {
            if (!s->balls[i].active) continue;
            s->vortex.angle += DT * 0.9f * 0.5f;
            break;
        }
    }

    /* state-specific flow */
    if (s->state == NPD_ST_PAUSE) {
        return;
    } else if (s->state == NPD_ST_PLAY || (s->attract && s->state == NPD_ST_TITLE)) {
        /* pending state transitions are handled below via flags */
    } else if (s->state == NPD_ST_CLEAR) {
        s->clear_t -= DT;
        if (s->clear_t <= 0.f) {
            if (s->attract) {
                npd_sim_start_attract(s, s->rng ? s->rng : 0xABC123u);
                return;
            }
            if (s->stage >= 2) {
                s->state = NPD_ST_RESULT;
                s->state_t = 0.f;
                s->win = 1;
                s->slowmo_t = 1.0f;
                s->score += 5000u + (uint32_t)s->lives * 1000u;
            } else {
                build_cards(s);
                s->state = NPD_ST_CARD;
                s->state_t = 0.f;
            }
        }
        update_fx(s, DT);
        return;
    } else if (s->state == NPD_ST_CARD) {
        update_fx(s, DT);
        return;
    } else if (s->state == NPD_ST_RESULT) {
        update_fx(s, DT);
        return;
    }

    /* ---------- PLAY ---------- */
    for (int i = 0; i < 2; ++i)
        s->flip_jam_t[i] = npd_maxf(0,s->flip_jam_t[i]-DT);
    if (!s->attract) s->run_time += DT;
    if (s->ball_save_t > 0.f && s->state == NPD_ST_PLAY) s->ball_save_t = npd_maxf(0.f, s->ball_save_t - DT);
    if (s->lane_gate_t > 0.f) s->lane_gate_t = npd_maxf(0.f, s->lane_gate_t - DT);
    if (s->gate_cd > 0.f) s->gate_cd = npd_maxf(0.f, s->gate_cd - DT);
    if (s->demo_save_cd > 0.f) s->demo_save_cd = npd_maxf(0.f, s->demo_save_cd - DT);

    /* --- input edge detection for launch and cannon --- */
    npd_sim_input_t io;
    if (s->attract || s->demo) {
        /* AI copilot: only fills buttons the host is not already pressing */
        npd_sim_input_t ai;
        npd_sim_ai_input(s, &ai);
        io = *in;
        if (ai.left) io.left = 1;
        if (ai.right) io.right = 1;
        if (ai.launch) {
            io.launch = 1;
            if (in->launch <= 0) {
                io.launch_charge = ai.launch_charge;
            }
        } else if (in->launch <= 0) {
            io.launch = 0;
            io.launch_charge = 0.f;
        }
        if (ai.nudge) { io.nudge = 1; io.nudge_dir = ai.nudge_dir; }
    } else {
        io = *in;
    }

    lane_change(s,&io);
    /* launch charge */
    int has_held = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i) if (s->balls[i].active && s->balls[i].held) has_held = 1;
    const float prev_charge = s->launch_charge;
    if (has_held && s->launch_release_req && s->prev_launch) {
        /* host requested a release edge (drag plunger / space bar up) */
        io.launch = 0;
        io.launch_charge = 0.f;
    }
    s->launch_release_req = 0;
    if (io.launch > 0) {
        if (io.launch_charge > 0.f) {
            /* drag plunger: absolute position gives the charge */
            s->launch_charge = clampf(io.launch_charge, 0.08f, 1.f);
        } else {
            /* auto-ramp charging (tap / hold Space) */
            s->launch_charge = npd_minf(1.f, s->launch_charge + DT * 1.55f);
        }
    }
    if (has_held && s->prev_launch && !io.launch) {
        const float c = npd_maxf(prev_charge, s->launch_charge);
        launch_held_ball(s, c < 0.10f ? 0.62f : c);
    }
    s->prev_launch = io.launch > 0 ? 1u : 0u;

    /* cannon: both flippers pressed while charged */
    const int both_now = io.left && io.right;
    if (s->mods[NPD_MOD_CANNON] > 0) {
        if (s->cannon_lock && !io.left && !io.right) s->cannon_lock = 0;
        if (!s->cannon_lock && both_now && s->cannon_charge >= s->cannon_need && s->cannon_beam_t <= 0.f) {
            fire_cannon(s);
        }
    }
    /* nudge */
    if (io.nudge && s->nudge_cd <= 0.f && !s->attract) {
        s->nudge_cd = 1.1f;
        s->shake = npd_maxf(s->shake, 6.f);
        for (int i = 0; i < NPD_MAX_BALLS; ++i) if (s->balls[i].active && !s->balls[i].held && !s->balls[i].lock_t) {
            s->balls[i].vx += io.nudge_dir * 130.f;
            s->balls[i].vy -= 55.f;
        }
        fx_floater(s, 242.f, 800.f, "NUDGE!", npd_rgb565(200, 220, 255), 1);
    }

    /* --- fixed 60 Hz tick; physics runs 8 x 1/480 s substeps unless hitstop --- */
    const int frozen = s->hitstop > 0.f;
    const float sim_dt = (s->slowmo_t > 0.f ? 0.34f : 1.f) * DT; /* slow-mo affects sim speed */
    if (!frozen) {
        /* Flippers sweep inside the same 8 substeps as the ball so the rising
         * face never teleports past a resting ball: contact is detected at the
         * exact sweep angle and the ball is thrown from the CORRECT side. */
        const float h = sim_dt / (float)NPD_SUBSTEPS;
        for (int sub = 0; sub < NPD_SUBSTEPS; ++sub) {
            step_flipper(&s->flip[0], io.left, h, s->flip_jam_t[0]);
            step_flipper(&s->flip[1], io.right, h, s->flip_jam_t[1]);
            update_vortex(s, h);
            for (int i = 0; i < NPD_MAX_BALLS; ++i) {
                if (s->balls[i].active) step_ball(s, &s->balls[i], h);
            }
            /* 480 Hz ball-vs-ball elastic collision prevents high-speed ghosting in multiball */
            for (int i = 0; i < NPD_MAX_BALLS; ++i) {
                npd_ball_t *a = &s->balls[i];
                if (!a->active || a->held || a->lock_t > 0) continue;
                for (int j = i + 1; j < NPD_MAX_BALLS; ++j) {
                    npd_ball_t *b = &s->balls[j];
                    if (!b->active || b->held || b->lock_t > 0) continue;
                    const float rr = a->r + b->r;
                    float dx = b->x - a->x, dy = b->y - a->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 >= rr * rr) continue;
                    float d = npd_sqrt(d2);
                    if (d < 0.001f) { dx = 1.f; dy = 0.f; d = 1.f; }
                    const float nx = dx / d, ny = dy / d;
                    const float pen = (rr - d) * 0.5f;
                    a->x -= nx * pen; a->y -= ny * pen;
                    b->x += nx * pen; b->y += ny * pen;
                    const float rvx = b->vx - a->vx, rvy = b->vy - a->vy;
                    const float vn = rvx * nx + rvy * ny;
                    if (vn < 0.f) {
                        const float jn = -(1.f + 0.88f) * vn * 0.5f;
                        a->vx -= jn * nx; a->vy -= jn * ny;
                        b->vx += jn * nx; b->vy += jn * ny;
                    }
                    collide_walls(s, a);
                    collide_walls(s, b);
                }
            }
        }
    }

    /* per-frame (60 Hz) housekeeping */
    if (!frozen) {
        s->kick_flash = npd_maxf(0,s->kick_flash-sim_dt);
        spin(s,sim_dt);
        update_enemies(s, sim_dt);
        update_boss(s, sim_dt);
        update_emps(s, sim_dt);
        jam_flippers(s);
        s->time += sim_dt;

        /* target reset */
        if (s->target_reset_t > 0.f) {
            s->target_reset_t -= sim_dt;
            if (s->target_reset_t <= 0.f) {
                s->target_reset_t = 0.f;
                for (int i = 0; i < 3; ++i) { s->targets[i].up = 1; s->targets[i].down_t = 0.f; }
                fx_floater(s, 150.f, 440.f, "TARGETS RESET", npd_rgb565(255, 210, 100), 1);
            }
        }

        /* A depleted shield rebuilds one layer per eight real contacts.
         * Saves and spinner score ticks are not physical hits. */
        if (s->shield_recharging && s->shield_charges < s->shield_max) {
            uint16_t hits = (uint16_t)(s->total_hits - s->shield_base);
            while (hits >= 8 && s->shield_charges < s->shield_max) {
                ++s->shield_charges;
                s->shield_base += 8;
                hits -= 8;
                s->shield_flash = .8f;
                fx_floater(s, 242, 790, "SHIELD RECHARGED", npd_rgb565(110, 240, 255), 2);
                fx_shock(s, 242, 800, 20, 110, .5f, 4, npd_rgb565(100, 235, 255), 0);
            }
            s->shield_recharging = s->shield_charges < s->shield_max;
            s->shield_hits = s->shield_recharging ? (uint8_t)hits : 0;
        }

        /* stage clear check */
        if (s->spawn_delay > 0.f) s->spawn_delay -= sim_dt;
        if (s->spawn_delay <= 0.f && s->state == NPD_ST_PLAY) {
            if (npd_sim_core_enemies_alive(s) == 0 && s->boss_death_t <= 0.f) {
                if (!s->boss_started) summon_boss(s);
                else if (!s->boss_alive) enter_clear(s);
            }
        }
    }
    update_fx(s, DT);

    /* trail sampling (render-time interpolation) */
    for (int i = 0; i < NPD_MAX_BALLS; ++i) {
        npd_ball_t *b = &s->balls[i];
        if (!b->active || b->held || b->lock_t > 0) continue;
        b->trail_t += DT;
        if (b->trail_t >= 0.014f) {
            b->trail_t = 0.f;
            b->trail_head = (uint8_t)((b->trail_head + 1u) % NPD_TRAIL);
            b->trail_x[b->trail_head] = b->x;
            b->trail_y[b->trail_head] = b->y;
            if (b->trail_n < NPD_TRAIL) b->trail_n++;
        }
    }

    /* --- respawn / defeat / attract recycle (only on real play ticks) --- */
    if (!frozen && state_is_play(s) && !s->attract && s->boss_death_t <= 0.f) {
        if (s->respawn_t > 0.f) {
            s->respawn_t -= DT;
            if (s->respawn_t <= 0.f) {
                s->respawn_t = 0.f;
                respawn_ball(s);
            }
        } else if (npd_sim_active_balls(s) == 0 && s->state == NPD_ST_PLAY) {
            handle_no_balls(s);
        }
    } else if (!frozen && s->attract && s->state == NPD_ST_TITLE) {
        if (npd_sim_active_balls(s) == 0) npd_sim_start_attract(s, s->rng ? s->rng : 0xABC123u);
    }
}

void npd_sim_test_flip_set(npd_sim_t *s, int which, float angle)
{
    if (which < 0 || which > 1) return;
    s->flip[which].angle = angle;
    s->flip[which].omega = 0.f;
}

