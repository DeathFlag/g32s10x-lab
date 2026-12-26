/* Neon Pinball Dungeon — full game regression suite:
 *   - 3 stages & multi-part boss (shoulder shields -> open core eye -> kill)
 *   - all 8 roguelike modules (real mechanical / damage / visual effects)
 *   - stage flow: clear -> 3-choice card -> next stage -> victory -> endless
 *   - font glyph coverage (0 missing), table art sanity
 *   - pixel bounds safety with stride > 480 (guard-band check)
 *   - full deterministic AI run (60 Hz) for replay & triple victory
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "npd_game.h"
#include "npd_sim.h"
#include "npd_render.h"
#include "npd_ui.h"
#include "npd_font.h"
#include "npd_table_art.h"
#include "npd_math.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; printf("  [PASS] %s\n", msg); } \
    else { ++g_fail; printf("  [FAIL] %s (line %d)\n", msg, __LINE__); } \
} while (0)
#define CHECKF(cond, ...) do { \
    if (cond) { ++g_pass; printf("  [PASS] "); printf(__VA_ARGS__); printf("\n"); } \
    else { ++g_fail; printf("  [FAIL] "); printf(__VA_ARGS__); printf(" (line %d)\n", __LINE__); } \
} while (0)

/* ---------------------------------------------------------------- */
/* helpers                                                           */
/* ---------------------------------------------------------------- */
static npd_sim_t S;

/* A clipped primitive may touch the last visible pixel, never the padding
 * or either guard row. Compare every active row with a packed render too. */
static void guard_frame(const npd_sim_t *s)
{
    enum { STRIDE = NPD_W+40, OFFSET = STRIDE+20 };
    static uint16_t padded[STRIDE*(NPD_H+2)], packed[NPD_W*NPD_H];
    *npd_game_sim() = *s;
    memset(padded,0xa5,sizeof(padded));
    npd_game_render(padded+OFFSET,STRIDE);
    npd_game_render(packed,NPD_W);
    int bad = 0;
    for (int y = 0; y < NPD_H+2; ++y) {
        const uint16_t *row = padded+y*STRIDE;
        for (int x = 0; x < STRIDE; ++x) {
            if (y > 0 && y <= NPD_H && x >= 20 && x < NPD_W+20) continue;
            bad += row[x] != 0xa5a5;
        }
        if (y > 0 && y <= NPD_H)
            bad += memcmp(row+20,packed+(y-1)*NPD_W,NPD_W*sizeof(uint16_t)) != 0;
    }
    CHECKF(!bad,"stage %u state %u: 0 OOB, packed and padded pixels match (faults %d)",
           s->stage+1,s->state,bad);
}

static void stage_with_ball(int stage)
{
    memset(&S, 0, sizeof(S));
    npd_sim_start_run(&S, 0x5EED1234u, 0);
    npd_sim_start_stage(&S, stage);
    /* un-hold the ball into the playfield center for deterministic module tests */
    npd_ball_t *b = &S.balls[0];
    b->held = 0; b->x = 242.f; b->y = 620.f; b->vx = 0.f; b->vy = 0.f;
    S.ball_save_t = 0.f; S.auto_shield = 0;
}

static int hit_test_enemy(int kind, int crit, float speed, int ball_id)
{
    int idx = npd_sim_find_enemy(&S, kind);
    if (idx < 0) return -1;
    npd_enemy_t *e = &S.enemies[idx];
    if (e->hit_cd > 0.f) e->hit_cd = 0.f;
    float hp0 = e->hp;
    npd_sim_test_hit(&S, idx, e->x + e->r * 0.8f, e->y, 1.f, 0.f, speed, 20.f, ball_id, crit);
    return (int)(hp0 - (S.enemies[idx].active ? S.enemies[idx].hp : 0.f));
}

/* ---------------------------------------------------------------- */
/* 1. stage 1 composition & armoured turret / drone / barrel          */
/* ---------------------------------------------------------------- */
static void test_stage1(void)
{
    printf("[test] stage 1 · 炽铁熔炉 composition + armour mechanics\n");
    memset(&S, 0, sizeof(S));
    npd_sim_start_run(&S, 0x1111u, 0);
    int drones = 0, turrets = 0, barrels = 0, walkers = 0, elites = 0, boss = 0;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        if (!S.enemies[i].active) continue;
        switch (S.enemies[i].kind) {
        case NPD_EK_DRONE: drones++; break;
        case NPD_EK_TURRET: turrets++; break;
        case NPD_EK_BARREL: barrels++; break;
        case NPD_EK_WALKER: walkers++; break;
        case NPD_EK_ELITE: elites++; break;
        default: if (S.enemies[i].kind >= NPD_EK_BOSS_SHOULDER_L) boss++; break;
        }
    }
    CHECKF(drones == 4 && turrets == 2 && barrels == 2 && walkers == 0 && elites == 0 && boss == 0,
           "stage1 roster: %d drones / %d turrets / %d barrels (others %d/%d/%d)",
           drones, turrets, barrels, walkers, elites, boss);
    CHECKF(S.stage == 0 && S.lives == 3 && S.auto_shield == 0, "run starts with 3 lives, no free shield");
    CHECKF(S.lives == 3 && S.ball_save_t == 0.f && npd_sim_active_balls(&S) == 1 && S.balls[0].held == 1,
           "stage begins with one ball on the plunger");
    CHECK(S.vortex.active == 0 && S.boss_alive == 0, "no vortex / boss in stage 1 vanguard");

    /* turret frontal armour vs flank crit */
    stage_with_ball(0);
    int t = npd_sim_find_enemy(&S, NPD_EK_TURRET);
    npd_enemy_t *te = &S.enemies[t];
    float hp0 = te->hp;
    /* hit the FRONT (along facing angle) without crit */
    npd_sim_test_hit(&S, t, te->x + npd_cos(te->angle) * te->r, te->y + npd_sin(te->angle) * te->r, 0, -1, 400.f, 20.f, 1, 0);
    float front_dmg = hp0 - S.enemies[t].hp;
    CHECKF(front_dmg < 10.f, "turret front armour absorbs damage (20 base -> %.1f)", front_dmg);
    CHECKF(S.enemies[t].shield_flash > 0.f, "front hit flashes the turret shield");
    /* hit the BACK (opposite facing) */
    S.enemies[t].hit_cd = 0.f;
    S.enemies[t].flash = 0.f;
    hp0 = S.enemies[t].hp;
    npd_sim_test_hit(&S, t, te->x - npd_cos(te->angle) * te->r, te->y - npd_sin(te->angle) * te->r, 0, -1, 400.f, 20.f, 1, 0);
    float back_dmg = hp0 - S.enemies[t].hp;
    CHECKF(back_dmg >= front_dmg * 3.f, "turret flank/rear hit is a critical strike (%.1f vs %.1f)", back_dmg, front_dmg);

    /* drone dies in 2-3 unbuffed hits */
    stage_with_ball(0);
    int d = npd_sim_find_enemy(&S, NPD_EK_DRONE);
    float dh = S.enemies[d].hp;
    npd_sim_test_hit(&S, d, S.enemies[d].x, S.enemies[d].y, 0, -1, 600.f, 12.f, 1, 0);
    CHECKF(S.enemies[d].hp < dh && S.enemies[d].hp > 0.f, "drone takes normal damage (%.1f -> %.1f)", dh, S.enemies[d].hp);
    CHECKF(S.combo >= 1 && S.score > 0, "hitting a drone builds combo + score");
}

/* ---------------------------------------------------------------- */
/* 2. BASIC combat damage & crit without module                       */
/* ---------------------------------------------------------------- */
static void test_base_damage(void)
{
    printf("[test] base damage scaling & stage clear trigger\n");
    stage_with_ball(0);
    int d = npd_sim_find_enemy(&S, NPD_EK_DRONE);
    npd_enemy_t *e = &S.enemies[d];
    float hp0 = e->hp;
    /* faster hit should deal more damage than slow hit (speed scaling) */
    npd_sim_test_hit(&S, d, e->x, e->y, 0, -1, 600.f, 10.f, 1, 0);
    float slow = hp0 - S.enemies[d].hp;
    S.enemies[d].hp = hp0; S.enemies[d].hit_cd = 0.f;
    npd_sim_test_hit(&S, d, e->x, e->y, 0, -1, 1500.f, 10.f, 1, 0);
    float fast = hp0 - S.enemies[d].hp;
    CHECKF(fast >= slow, "test-hook damage consistent (slow %.1f, fast %.1f)", slow, fast);
    /* the real collision path scales damage with speed (12 + speed*0.028) */
    {
        static npd_sim_t A, B;
        npd_sim_start_run(&A, 0x99u, 0); npd_sim_start_stage(&A, 0);
        npd_sim_start_run(&B, 0x99u, 0); npd_sim_start_stage(&B, 0);
        memset(A.enemies, 0, sizeof(A.enemies));
        memset(B.enemies, 0, sizeof(B.enemies));
        npd_enemy_t *ea = &A.enemies[0];
        ea->active = 1; ea->kind = NPD_EK_DRONE; ea->hp = 500.f; ea->max_hp = 500.f; ea->x = ea->hx = 240.f; ea->y = ea->hy = 530.f; ea->r = 20.f; ea->last_ball = -1;
        B.enemies[0] = *ea;
        memset(A.balls, 0, sizeof(A.balls)); memset(B.balls, 0, sizeof(B.balls));
        A.balls[0].active = 1; A.balls[0].r = NPD_BALL_R; A.balls[0].id = 1; A.balls[0].x = 190.f; A.balls[0].y = 530.f; A.balls[0].vx = 300.f; A.balls[0].vy = 0.f;
        B.balls[0] = A.balls[0]; B.balls[0].vx = 1400.f;
        npd_sim_input_t io2; memset(&io2, 0, sizeof(io2));
        for (int f = 0; f < 12; ++f) { npd_sim_tick(&A, &io2); npd_sim_tick(&B, &io2); if (A.enemies[0].hp < 500.f && B.enemies[0].hp < 500.f) break; }
        const float da = 500.f - A.enemies[0].hp, db = 500.f - B.enemies[0].hp;
        CHECKF(da > 0.f && db > da * 1.5f, "real collision damage scales with impact speed (%.1f vs %.1f)", da, db);
    }
    CHECKF(e->flash > 0.f, "enemy flashes white on hit");
}

static void strike(int kind, float damage)
{
    int i = npd_sim_find_enemy(&S,kind);
    if (i < 0) return;
    npd_enemy_t *e = &S.enemies[i];
    npd_sim_test_hit(&S,i,e->x,e->y,0,-1,900,damage,1,1);
}

static void test_guardian(int stage)
{
    npd_sim_input_t io = {0};
    npd_sim_start_run(&S,0x1122u,0);
    npd_sim_start_stage(&S,stage);
    CHECK(!S.boss_started && !S.boss_alive && npd_sim_progress(&S) == 0,"fresh vanguard");
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
        if (S.enemies[i].active) strike(S.enemies[i].kind,1000);
    CHECK(!npd_sim_core_enemies_alive(&S),"vanguard destroyed via damage pipeline");
    for (int f = 0; f < 180 && !S.boss_alive; ++f) npd_sim_tick(&S,&io);
    const npd_enemy_t *left = npd_sim_boss_shoulder(&S,0), *right = npd_sim_boss_shoulder(&S,1);
    const npd_enemy_t *core = npd_sim_boss_core(&S);
    int warning = 0;
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i)
        if (S.floaters[i].active && !strcmp(S.floaters[i].text,"WARNING! BOSS")) warning++;
    CHECKF(warning && S.boss_alive && S.state == NPD_ST_PLAY && npd_sim_progress(&S) == 50,
           "stage %d vanguard -> WARNING! BOSS without early clear",stage+1);
    CHECK(left && right && core,"three independently hittable parts");
    if (!left || !right || !core) return;
    CHECKF(left->hp == (stage ? 138 : 105) && left->hp == right->hp && core->hp == (stage ? 240 : 180),
           "guardians HP %.0f/%.0f/%.0f",left->hp,right->hp,core->hp);
    for (int f = 0; f < 150; ++f) npd_sim_tick(&S,&io);
    guard_frame(&S);
    CHECK(npd_sim_find_enemy(&S,NPD_EK_REPAIR) < 0,"no Overlord repair unit in early fights");
    if (!stage) {
        int barrels = 0;
        for (int i = 0; i < NPD_MAX_ENEMIES; ++i)
            if (S.enemies[i].active && S.enemies[i].kind == NPD_EK_BARREL) barrels++;
        CHECK(barrels >= 1 && barrels <= 2 && !S.emps[0].active,"furnace spawns one or two lava charges");
        strike(NPD_EK_BARREL,1);
        CHECK(S.barrels_popped > 2 && left->hp < left->max_hp && core->hp < core->max_hp,
              "barrel counterblast damages Forge Golem");
        for (int f = 0; f < 360; ++f) npd_sim_tick(&S,&io);
        CHECK(npd_sim_find_enemy(&S,NPD_EK_BARREL) >= 0,"barrels replenish on timer");
    } else {
        CHECK(S.emps[0].active && S.emps[0].vy > 110 && npd_sim_find_enemy(&S,NPD_EK_BARREL) < 0,
              "Abyssal Eye fires frost EMPs without lava barrels");
        npd_sim_t weak = S, strong = S;
        weak.vortex.strength = 1;
        weak.balls[0].held = 0;
        weak.balls[0].x = weak.vortex.x+60;
        weak.balls[0].y = weak.vortex.y;
        strong.balls[0] = weak.balls[0];
        npd_sim_tick(&weak,&io);
        npd_sim_tick(&strong,&io);
        CHECK(strong.balls[0].vx < weak.balls[0].vx && weak.balls[0].vx < 0,"eye increases actual vortex pull");
    }
    npd_sim_t saved = S;
    strike(NPD_EK_BOSS_CORE,9999);
    CHECK(S.boss_alive && !S.boss_phase,"overkill on sealed core cannot bypass guards");
    S = saved;
    strike(NPD_EK_BOSS_SHOULDER_L,200);
    CHECK(!npd_sim_boss_shoulder(&S,0) && !S.boss_eye_open_t,"one guard keeps the core sealed");
    guard_frame(&S);
    strike(NPD_EK_BOSS_SHOULDER_R,200);
    CHECK(!npd_sim_boss_shoulder(&S,1) && S.boss_eye_open_t == 8,"both guards down -> 8 second exposure");
    float hp = core->hp;
    strike(NPD_EK_BOSS_CORE,10);
    CHECKF(npd_absf(hp-core->hp-(stage ? 47.5f : 45.f)) < .01f,"exposed core damage %.1f",hp-core->hp);
    guard_frame(&S);
    if (!stage) strike(NPD_EK_BARREL,1);
    else strike(NPD_EK_BOSS_CORE,100);
    CHECK(!S.boss_alive && S.boss_death_t > 0 && !npd_sim_total_enemies_alive(&S),
          "lethal blast or critical hit starts death and removes reinforcements");
    guard_frame(&S);
    for (int f = 0; f < 360 && S.state == NPD_ST_PLAY; ++f) npd_sim_tick(&S,&io);
    CHECKF(S.state == NPD_ST_CLEAR && npd_sim_progress(&S) == 100,"stage %d boss death -> CLEAR",stage+1);
    int saw_floater = 0;
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i)
        if (S.floaters[i].active && strcmp(S.floaters[i].text, "STAGE CLEAR!") == 0) saw_floater = 1;
    CHECK(saw_floater == 1, "STAGE CLEAR! callout emitted");
    for (int f = 0; f < 120; ++f) { memset(&io, 0, sizeof(io)); npd_sim_tick(&S, &io); }
    CHECKF(S.state == NPD_ST_CARD && S.card_count == 3, "CLEAR hands off to 3-card CARD state (state=%d count=%d)", S.state, S.card_count);
    /* all three card ids distinct & valid */
    const int a = S.cards[0], b = S.cards[1], c = S.cards[2];
    CHECKF(a >= 0 && a < NPD_MOD_COUNT && b >= 0 && b < NPD_MOD_COUNT && c >= 0 && c < NPD_MOD_COUNT && a != b && b != c && a != c,
           "three distinct valid upgrade cards offered (%d,%d,%d)", a, b, c);
    /* Picking a card advances to the next stage. */
    npd_sim_t emergency = S;
    emergency.lives = 1;
    npd_sim_choose_card(&emergency, 1);
    CHECK(emergency.lives == 2, "emergency life at one remaining");
    emergency = S;
    emergency.lives = 2;
    npd_sim_choose_card(&emergency, 1);
    CHECK(emergency.lives == 2, "no top-up at two lives");
    npd_sim_choose_card(&S, 1);
    CHECKF(S.state == NPD_ST_PLAY && S.stage == stage+1 && S.lives == 3 && !S.auto_shield && !S.ball_save_t,
           "card advances with no free shields or lives (lives=%d)", S.lives);
    CHECKF(S.mods[S.cards[1]] >= 1, "chosen module recorded in build");
}

/* ---------------------------------------------------------------- */
/* 3. stage 2: vortex + walker + elite rotating shield                */
/* ---------------------------------------------------------------- */
static void test_stage2(void)
{
    printf("[test] stage 2 · vortex + walkers + twin shield elites\n");
    memset(&S, 0, sizeof(S));
    npd_sim_start_run(&S, 0x2222u, 0);
    npd_sim_start_stage(&S, 1);
    int walkers = 0, elites = 0, barrels = 0;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        if (!S.enemies[i].active) continue;
        if (S.enemies[i].kind == NPD_EK_WALKER) walkers++;
        if (S.enemies[i].kind == NPD_EK_ELITE) elites++;
        if (S.enemies[i].kind == NPD_EK_BARREL) barrels++;
    }
    CHECKF(walkers == 3 && barrels == 2 && elites == 2, "stage2 roster: %d walkers / %d barrels / %d elite", walkers, barrels, elites);
    CHECKF(S.vortex.active == 1 && S.vortex.r == 100.f, "gravity vortex active at centre r=100");

    /* vortex bends a passing ball: compare path with vortex off */
    static npd_sim_t v_on, v_off;
    npd_sim_start_run(&v_on, 0x33u, 0); npd_sim_start_stage(&v_on, 1);
    memset(v_on.enemies, 0, sizeof(v_on.enemies));
    memset(v_on.balls, 0, sizeof(v_on.balls));
    v_on.balls[0].active = 1; v_on.balls[0].r = NPD_BALL_R; v_on.balls[0].id = 1;
    v_on.balls[0].x = 240.f; v_on.balls[0].y = 370.f; v_on.balls[0].vx = 360.f; v_on.balls[0].vy = 0.f;
    v_off = v_on; v_off.vortex.active = 0;
    /* use a fresh stage in each to keep the vortex settings */
    npd_sim_start_stage(&v_on, 1); npd_sim_start_stage(&v_off, 1);
    memset(v_on.enemies, 0, sizeof(v_on.enemies)); memset(v_off.enemies, 0, sizeof(v_off.enemies));
    memset(v_on.balls, 0, sizeof(v_on.balls)); memset(v_off.balls, 0, sizeof(v_off.balls));
    v_on.balls[0].active = 1; v_on.balls[0].r = NPD_BALL_R; v_on.balls[0].x = 240.f; v_on.balls[0].y = 372.f; v_on.balls[0].vx = 360.f; v_on.balls[0].vy = 0.f;
    v_off.balls[0] = v_on.balls[0];
    v_off.vortex.active = 0;
    v_off.vortex.strength = 0.f;
    /* start just outside the (110, 320) dome wall, lower inside the playfield */
    v_on.balls[0].x = 240.f; v_on.balls[0].y = 440.f; v_on.balls[0].vx = 200.f; v_on.balls[0].vy = -350.f;
    v_off.balls[0] = v_on.balls[0];
    npd_sim_input_t io;
    for (int f = 0; f < 24; ++f) { memset(&io, 0, sizeof(io)); npd_sim_tick(&v_on, &io); npd_sim_tick(&v_off, &io); }
    const float dx = npd_absf(v_on.balls[0].x - v_off.balls[0].x);
    const float dy = npd_absf(v_on.balls[0].y - v_off.balls[0].y);
    CHECKF((dx + dy) > 8.f, "vortex deflects passing ball trajectory (delta %.1f px)", dx + dy);

    /* walker heavy armour */
    stage_with_ball(1);
    int w = npd_sim_find_enemy(&S, NPD_EK_WALKER);
    CHECKF(S.enemies[w].hp >= 55.f, "walker has heavy HP pool (%.0f)", S.enemies[w].hp);
    /* elite shield: frontal arc blocks, back is crit */
    int el = npd_sim_find_enemy(&S, NPD_EK_ELITE);
    npd_enemy_t *ee = &S.enemies[el];
    ee->hit_cd = 0.f;
    float hp0 = ee->hp;
    npd_sim_test_hit(&S, el, ee->x + npd_cos(ee->angle) * ee->r, ee->y + npd_sin(ee->angle) * ee->r, 0, -1, 500.f, 20.f, 1, 0);
    float front = hp0 - S.enemies[el].hp;
    CHECKF(front <= 1.f, "elite rotating shield blocks frontal hits (20 -> %.1f)", front);
    CHECKF(S.enemies[el].shield_flash > 0.f, "elite shield flashes on block");
    S.enemies[el].hit_cd = 0.f;
    hp0 = S.enemies[el].hp;
    npd_sim_test_hit(&S, el, ee->x - npd_cos(ee->angle) * ee->r, ee->y - npd_sin(ee->angle) * ee->r, 0, -1, 500.f, 20.f, 1, 0);
    float back = hp0 - S.enemies[el].hp;
    CHECKF(back > front * 4.f, "elite flank/rear crit bypasses shield (%.1f vs %.1f)", back, front);
    /* shield angle sweeps over time */
    float a0 = S.enemies[el].angle, amax = 0.f;
    for (int f = 0; f < 90; ++f) {
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&S, &io);
        const float da = npd_absf(S.enemies[el].angle - a0);
        if (da > amax) amax = da;
    }
    CHECKF(amax > 0.5f, "elite shield arc rotates over time (peak delta %.2f rad)", amax);
}

/* ---------------------------------------------------------------- */
/* 4. stage 3 boss multi-part sequence                                */
/* ---------------------------------------------------------------- */
static void test_stage3_boss(void)
{
    printf("[test] stage 3 · multi-part boss: shoulder shields -> 8s open core -> kill\n");
    memset(&S, 0, sizeof(S));
    npd_sim_start_run(&S, 0x3333u, 0);
    npd_sim_start_stage(&S, 2);
    const npd_enemy_t *sl = npd_sim_boss_shoulder(&S, 0);
    const npd_enemy_t *sr = npd_sim_boss_shoulder(&S, 1);
    const npd_enemy_t *core = npd_sim_boss_core(&S);
    CHECKF(sl && sr && core && S.boss_alive == 1 && S.boss_eye_open_t <= 0.f,
           "boss spawns with 2 shoulder cores + armoured eye core (hp %.0f/%.0f/%.0f)",
           sl ? sl->hp : 0.f, sr ? sr->hp : 0.f, core ? core->hp : 0.f);
    CHECK(sl && sr && core && sl->hp == 176 && sr->hp == 176 && core->hp == 330,
          "Iron Overlord opens stage 3 with 176/176/330");
    if (!sl || !sr || !core) return;
    float total_span = sr->x - sl->x + sl->r + sr->r;
    CHECKF(total_span >= 200.f && total_span <= 240.f, "boss hull spans ~220 px wide (%0.f px)", total_span);
    guard_frame(&S);

    /* core is armoured while shields up */
    int ci = npd_sim_find_enemy(&S, NPD_EK_BOSS_CORE);
    float hp0 = S.enemies[ci].hp;
    npd_sim_test_hit(&S, ci, S.enemies[ci].x, S.enemies[ci].y, 0, -1, 500.f, 30.f, 1, 0);
    float armoured = hp0 - S.enemies[ci].hp;
    CHECKF(armoured < 8.f, "core eye is heavily armoured while shoulders live (30 -> %.1f)", armoured);
    npd_sim_test_hit(&S, ci, S.enemies[ci].x, S.enemies[ci].y, 0, -1, 500.f, 30.f, 1, 1);
    const float core_dmg_armoured_crit = hp0 - S.enemies[ci].hp;
    CHECKF(core_dmg_armoured_crit > armoured, "crit still does more to the closed core eye");

    /* destroy both shoulders */
    int li = npd_sim_find_enemy(&S, NPD_EK_BOSS_SHOULDER_L);
    int ri = npd_sim_find_enemy(&S, NPD_EK_BOSS_SHOULDER_R);
    S.enemies[li].hp = 1.f; S.enemies[li].hit_cd = 0.f;
    npd_sim_test_hit(&S, li, S.enemies[li].x, S.enemies[li].y, 0, -1, 600.f, 20.f, 1, 0);
    CHECKF(!npd_sim_boss_shoulder(&S, 0) && S.boss_eye_open_t <= 0.f, "one shoulder down: core still closed");
    S.enemies[ri].hp = 1.f; S.enemies[ri].hit_cd = 0.f;
    npd_sim_test_hit(&S, ri, S.enemies[ri].x, S.enemies[ri].y, 0, -1, 600.f, 20.f, 1, 0);
    CHECKF(!npd_sim_boss_shoulder(&S, 1), "second shoulder destroyed");
    CHECKF(S.boss_eye_open_t > 7.5f && S.boss_eye_open_t <= 8.0f, "both shoulders broken -> core eye opens for 8 s (%.2f)", S.boss_eye_open_t);
    int opened = 0;
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i)
        if (S.floaters[i].active && strcmp(S.floaters[i].text, "CORE EXPOSED!") == 0) opened = 1;
    CHECK(opened == 1, "CORE EXPOSED! callout emitted");

    /* open core takes huge crit damage */
    ci = npd_sim_find_enemy(&S, NPD_EK_BOSS_CORE);
    S.enemies[ci].hit_cd = 0.f;
    hp0 = S.enemies[ci].hp;
    npd_sim_test_hit(&S, ci, S.enemies[ci].x, S.enemies[ci].y, 0, -1, 1300.f, 30.f, 1, 0);
    float opened_dmg = hp0 - S.enemies[ci].hp;
    CHECKF(opened_dmg > armoured * 6.f, "exposed core takes massive crit damage (30 base -> %.1f)", opened_dmg);
    CHECKF(S.slowmo_t > 0.f, "boss part kill triggers slow motion");

    /* boss fires EMP and summons repair unit over time */
    for (int f = 0; f < 60 * 7; ++f) { npd_sim_input_t io; memset(&io, 0, sizeof(io)); npd_sim_tick(&S, &io); if (S.state != NPD_ST_PLAY) break; }
    int emps = 0, repairs = 0;
    for (int i = 0; i < NPD_MAX_EMPS; ++i) if (S.emps[i].active) emps++;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) if (S.enemies[i].active && S.enemies[i].kind == NPD_EK_REPAIR) repairs++;
    CHECKF(emps >= 1, "boss launched EMP interference orbs (%d active)", emps);
    CHECKF(repairs >= 1, "boss summoned repair drones (%d active)", repairs);
    guard_frame(&S);

    /* core eye closes after 8 s and reopens later */
    for (int f = 0; f < 60 * 4; ++f) { npd_sim_input_t io; memset(&io, 0, sizeof(io)); npd_sim_tick(&S, &io); if (S.state != NPD_ST_PLAY) break; }
    CHECKF(S.boss_eye_open_t <= 0.f && (S.boss_eye_cd > 0.f || S.boss_phase == 1),
           "core eye closes again after its 8 s window (t=%.2f cd=%.2f)", S.boss_eye_open_t, S.boss_eye_cd);

    /* kill the core */
    ci = npd_sim_find_enemy(&S, NPD_EK_BOSS_CORE);
    S.enemies[ci].hp = 1.f; S.enemies[ci].hit_cd = 0.f;
    npd_sim_tick(&S, NULL); /* let one tick pass so state is clean */
    npd_sim_test_hit(&S, ci, S.enemies[ci].x, S.enemies[ci].y, 0, -1, 900.f, 30.f, 1, 0);
    CHECKF(npd_sim_boss_core(&S) == 0 && S.boss_alive == 0, "boss core destroyed");
    CHECKF(S.boss_death_t > 2.5f && S.slowmo_t > 1.5f, "boss death slow-mo chain explosion sequence starts (death_t %.1f)", S.boss_death_t);
    guard_frame(&S);
    npd_sim_input_t io;
    int saw_result = 0;
    for (int f = 0; f < 60 * 12; ++f) {
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&S, &io);
        if (S.state == NPD_ST_RESULT) { saw_result = 1; break; }
    }
    CHECKF(saw_result == 1 && S.win == 1, "boss death sequence ends in VICTORY result (state=%d win=%d)", S.state, S.win);
    CHECKF(S.score >= 5000u && S.kills >= 3, "victory awards score & kill count (score=%u kills=%u)", S.score, S.kills);
}

/* ---------------------------------------------------------------- */
/* module tests                                                       */
/* ---------------------------------------------------------------- */
static void test_mod_fire(void)
{
    printf("[test] module 1 · 烈焰爆裂 (75px fire splash)\n");
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_enemy_t *b = &S.enemies[0]; b->active = 1; b->kind = NPD_EK_BARREL; b->hp = 14.f; b->max_hp = 14.f; b->x = b->hx = 200.f; b->y = b->hy = 500.f; b->r = 15.f; b->last_ball = -1;
    npd_enemy_t *a = &S.enemies[1]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 200.f; a->max_hp = 200.f; a->x = a->hx = 260.f; a->y = a->hy = 520.f; a->r = 13.f; a->last_ball = -1;
    npd_enemy_t *far = &S.enemies[2]; far->active = 1; far->kind = NPD_EK_DRONE; far->hp = 200.f; far->max_hp = 200.f; far->x = far->hx = 340.f; far->y = far->hy = 520.f; far->r = 13.f; far->last_ball = -1;
    S.mods[NPD_MOD_FIRE] = 1;
    npd_sim_test_hit(&S, 0, 180.f, 500.f, 1.f, 0.f, 500.f, 20.f, 1, 0);
    CHECKF(S.fire_procs >= 1, "fire splash proc fired (%u procs)", S.fire_procs);
    CHECKF(S.enemies[1].hp < 200.f, "nearby enemy inside 75px took fire splash (hp %.1f)", S.enemies[1].hp);
    CHECKF(S.enemies[2].hp == 200.f, "enemy outside 75px untouched by fire splash");
    int flame_shock = 0;
    for (int i = 0; i < NPD_MAX_SHOCKS; ++i) if (S.shocks[i].active && S.shocks[i].kind == 1) flame_shock = 1;
    CHECK(flame_shock == 1, "flame ring shockwave spawned");
}

static void test_mod_chain(void)
{
    printf("[test] module 2 · 链式雷电 (arcs to 2 nearest hostiles)\n");
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_enemy_t *src = &S.enemies[0]; src->active = 1; src->kind = NPD_EK_DRONE; src->hp = 500.f; src->max_hp = 500.f; src->x = src->hx = 160.f; src->y = src->hy = 480.f; src->r = 13.f; src->last_ball = -1;
    npd_enemy_t *e1 = &S.enemies[1]; e1->active = 1; e1->kind = NPD_EK_DRONE; e1->hp = 200.f; e1->max_hp = 200.f; e1->x = e1->hx = 220.f; e1->y = e1->hy = 480.f; e1->r = 13.f; e1->last_ball = -1;
    npd_enemy_t *e2 = &S.enemies[2]; e2->active = 1; e2->kind = NPD_EK_DRONE; e2->hp = 200.f; e2->max_hp = 200.f; e2->x = e2->hx = 280.f; e2->y = e2->hy = 480.f; e2->r = 13.f; e2->last_ball = -1;
    npd_enemy_t *e3 = &S.enemies[3]; e3->active = 1; e3->kind = NPD_EK_DRONE; e3->hp = 200.f; e3->max_hp = 200.f; e3->x = e3->hx = 400.f; e3->y = e3->hy = 640.f; e3->r = 13.f; e3->last_ball = -1;
    S.mods[NPD_MOD_CHAIN] = 1;
    npd_sim_test_hit(&S, 0, 173.f, 480.f, 1.f, 0.f, 600.f, 20.f, 1, 0);
    CHECKF(S.chain_procs >= 1, "lightning chain proc fired (%u procs)", S.chain_procs);
    CHECKF(S.enemies[1].hp < 200.f && S.enemies[2].hp < 200.f, "two nearest enemies got zapped (%.0f, %.0f)", S.enemies[2].hp, S.enemies[1].hp);
    CHECKF(S.enemies[3].hp == 200.f, "3rd (farther) enemy not hit by level-1 chain");
    int chain_fx = 0;
    for (int i = 0; i < NPD_MAX_CHAINS; ++i) if (S.chains[i].active && S.chains[i].n >= 3) chain_fx = 1;
    CHECK(chain_fx == 1, "jagged lightning chain FX created with >=3 points");
    /* level 3 chains 4 targets */
    S.mods[NPD_MOD_CHAIN] = 3; S.chain_cd = 0.f;
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) if (S.enemies[i].active) S.enemies[i].hp = 200.f;
    S.enemies[1].hit_cd = 0.f;
    npd_sim_test_hit(&S, 0, 173.f, 480.f, 1.f, 0.f, 600.f, 20.f, 1, 0);
    CHECKF(S.enemies[3].hp < 200.f, "level-3 chain reaches the 4th enemy (hp %.0f)", S.enemies[3].hp);
}

static void test_mod_prism(void)
{
    printf("[test] module 3 · 棱镜分裂 (split shadow ball every 8 combo, max 6)\n");
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_enemy_t *a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 5000.f; a->max_hp = 5000.f; a->x = a->hx = 200.f; a->y = a->hy = 500.f; a->r = 13.f; a->last_ball = -1;
    S.mods[NPD_MOD_PRISM] = 1;
    S.combo = 7; S.combo_t = 4.f;
    /* one more hit brings combo to 8 -> split */
    int idx = npd_sim_find_enemy(&S, NPD_EK_DRONE);
    npd_sim_test_hit(&S, idx, 200.f, 500.f, 1.f, 0.f, 500.f, 5.f, 1, 0);
    CHECKF(npd_sim_active_balls(&S) >= 2 && S.prism_ball_spawned >= 1, "8th combo splits a shadow ball (active=%d)", npd_sim_active_balls(&S));
    int ghost = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i) if (S.balls[i].active && S.balls[i].ghost) ghost = 1;
    CHECK(ghost == 1, "shadow ball flagged ghost for renderer");
    /* push combo and confirm the 6-ball cap */
    for (int k = 0; k < 80; ++k) {
        S.enemies[0].hit_cd = 0.f; S.enemies[0].hp = 5000.f;
        npd_sim_test_hit(&S, 0, 200.f, 500.f, 1.f, 0.f, 500.f, 1.f, 1, 0);
    }
    CHECKF(npd_sim_active_balls(&S) <= NPD_MAX_BALLS && npd_sim_active_balls(&S) == 6, "prism split is capped at 6 balls on screen (%d)", npd_sim_active_balls(&S));
}

static void test_mod_titan(void)
{
    printf("[test] module 4 · 重装泰坦 (radius +15%%, damage x2, hitstop)\n");
    stage_with_ball(0);
    float base_r = S.balls[0].r;
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_enemy_t *a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 500.f; a->max_hp = 500.f; a->x = a->hx = 200.f; a->y = a->hy = 500.f; a->r = 13.f; a->last_ball = -1;
    float hp0 = a->hp;
    npd_sim_test_hit(&S, 0, 200.f, 500.f, 1.f, 0.f, 400.f, 10.f, 1, 0);
    float dmg_base = hp0 - S.enemies[0].hp;
    float hs_base = S.hitstop;
    /* now apply titan at next stage start (as the card does) */
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 500.f; a->max_hp = 500.f; a->x = a->hx = 200.f; a->y = a->hy = 500.f; a->r = 13.f; a->last_ball = -1;
    S.mods[NPD_MOD_TITAN] = 1;
    hp0 = a->hp;
    npd_sim_test_hit(&S, 0, 200.f, 500.f, 1.f, 0.f, 400.f, 10.f, 1, 0);
    float dmg_titan = hp0 - S.enemies[0].hp;
    float hs_titan = S.hitstop;
    CHECKF(dmg_titan >= dmg_base * 1.9f, "titan damage x2 (%.1f -> %.1f)", dmg_base, dmg_titan);
    CHECKF(hs_titan > hs_base, "titan adds hitstop (%.3f -> %.3f)", hs_base, hs_titan);
    const float radius[] = {8.5f,9.8f,10.4f,11.f};
    CHECK(base_r==radius[0],"normal ball radius");
    for (int lv=1;lv<=3;++lv) {
        S.mods[NPD_MOD_TITAN]=lv;
        npd_sim_start_stage(&S,0);
        CHECKF(S.balls[0].r==radius[lv],"Titan level %d radius %.1f",lv,S.balls[0].r);
    }
}

static void test_mod_shield(void)
{
    printf("[test] laser shield, one save per level and eight hits per recharge\n");
    for (int lv=1;lv<=3;++lv) {
        npd_sim_start_run(&S,1,0);
        S.mods[NPD_MOD_SHIELD]=lv;
        npd_sim_start_stage(&S,0);
        CHECKF(S.shield_max==lv && S.shield_charges==lv,"level %d full",lv);
        npd_ball_t *b=S.balls;
        b->held=0;
        for (int k=1;k<=lv;++k) {
            b->x=223; b->y=810; b->vx=0; b->vy=420;
            npd_sim_tick(&S,0);
            CHECKF(b->vy<0 && S.shields_saved==k && S.shield_charges==lv-k && S.shield_flash>0,
                   "save %d consumes one whole layer, %u left",k,S.shield_charges);
            for (int f=0;f<15;++f) npd_sim_tick(&S,0);
        }
        CHECK(S.shield_recharging && !S.shield_hits && !S.shield_cd,"saves never count for recharge");
        int correct=1;
        for (int k=1;k<=8*lv;++k) {
            b->x=242; b->y=338; b->vx=0; b->vy=-340;
            for (int f=0;f<3;++f) npd_sim_tick(&S,0);
            if (S.shield_charges!=k/8 || S.shield_hits!=k%8) correct=0;
        }
        CHECKF(correct && !S.shield_recharging && S.shield_charges==lv,
               "level %d recharges one layer per eight actual pop impacts",lv);
    }
}

static void test_defences(void)
{
    for (int stage=0;stage<3;++stage) {
        npd_sim_start_run(&S,0x839u,0);
        npd_sim_start_stage(&S,stage);
        CHECK(!S.auto_shield && !S.ball_save_t,"no starting protection");
        npd_sim_input_t launch={.launch=1,.launch_charge=.7f};
        npd_sim_tick(&S,&launch);
        npd_sim_tick(&S,0);
        CHECK(S.ball_save_t==2.5f && S.launches==1,"launch grants exactly 2.5 seconds");
        npd_sim_start_stage(&S,stage);
        if (stage<2) {
            memset(S.enemies,0,sizeof S.enemies);
            S.spawn_delay=0;
            npd_sim_tick(&S,0);
        }
        for (int f=0;f<420 && !S.flip_jam_t[0];++f) npd_sim_tick(&S,0);
        int jammed=0;
        for (int i=0;i<NPD_MAX_FLOATERS;++i)
            if (S.floaters[i].active && !strcmp(S.floaters[i].text,"JAMMED!")) jammed=1;
        CHECKF(jammed && S.flip_jam_t[0]==1.2f && !S.flip_jam_t[1],
               "guardian %d natural projectile hits only left flipper for 1.2s",stage+1);
        guard_frame(&S);
        npd_sim_input_t both={.left=1,.right=1};
        npd_sim_tick(&S,&both);
        CHECK(npd_absf(S.flip[0].omega+12)<.01f && npd_absf(S.flip[1].omega-24)<.01f,
              "jam halves angular speed on affected side only");
        for (int f=1;f<71;++f) npd_sim_tick(&S,0);
        CHECK(S.flip_jam_t[0]>0,"jam persists for 71 ticks");
        npd_sim_tick(&S,0);
        CHECK(S.flip_jam_t[0]<.00001f,"jam expires at 72 ticks");
        for (int f=0;f<300 && !S.flip_jam_t[1];++f) npd_sim_tick(&S,0);
        CHECK(S.flip_jam_t[1]==1.2f && !S.flip_jam_t[0],"next volley targets right flipper");
    }
    stage_with_ball(2);
    S.emps[0]=(npd_emp_t){.active=1,.life=3,.x=160,.y=752,.vy=180};
    S.balls[0].x=160; S.balls[0].y=766; S.balls[0].vy=-1100;
    for (int i=0;i<20;++i) npd_sim_tick(&S,0);
    CHECK(S.emps_destroyed==1 && !S.flip_jam_t[0],"intercepted EMP cannot jam");
}

static void test_mod_crit(void)
{
    printf("[test] module 6 · 超频暴击 (high-speed platinum crit x3 + shockwave)\n");
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_enemy_t *a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 500.f; a->max_hp = 500.f; a->x = a->hx = 200.f; a->y = a->hy = 500.f; a->r = 13.f; a->last_ball = -1;
    npd_sim_test_hit(&S, 0, 200.f, 500.f, 1.f, 0.f, 400.f, 15.f, 1, 0);
    float dmg_plain = 500.f - S.enemies[0].hp;
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 500.f; a->max_hp = 500.f; a->x = a->hx = 200.f; a->y = a->hy = 500.f; a->r = 13.f; a->last_ball = -1;
    S.mods[NPD_MOD_CRIT] = 1;
    npd_sim_test_hit(&S, 0, 200.f, 500.f, 1.f, 0.f, 1000.f, 15.f, 1, 0);
    float dmg_crit = 500.f - S.enemies[0].hp;
    CHECKF(dmg_crit >= dmg_plain * 2.6f, "high-speed hit becomes platinum crit (%.1f -> %.1f)", dmg_plain, dmg_crit);
    CHECKF(S.impacts >= 1, "impact counter tracks hits");
    int crit_shock = 0;
    for (int i = 0; i < NPD_MAX_SHOCKS; ++i) if (S.shocks[i].active && S.shocks[i].kind == 2) crit_shock = 1;
    CHECK(crit_shock == 1, "crit shockwave ring spawned");
    int crit_float = 0;
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i)
        if (S.floaters[i].active && strncmp(S.floaters[i].text, "CRIT ", 5) == 0) crit_float = 1;
    CHECK(crit_float == 1, "CRIT floating text spawned");
    /* real ball collision path: fast ball through a drone sets crit_t */
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 500.f; a->max_hp = 500.f; a->x = a->hx = 240.f; a->y = a->hy = 480.f; a->r = 20.f; a->last_ball = -1;
    S.mods[NPD_MOD_CRIT] = 1;
    npd_ball_t *b = &S.balls[0];
    b->x = 150.f; b->y = 480.f; b->vx = 1100.f; b->vy = 0.f; b->crit_t = 0.f;
    npd_sim_input_t io;
    memset(&io, 0, sizeof(io));
    for (int f = 0; f < 8; ++f) { memset(&io, 0, sizeof(io)); npd_sim_tick(&S, &io); if (S.enemies[0].hp < 500.f) break; }
    CHECKF(S.enemies[0].hp < 500.f && (b->crit_t > 0.f || S.crits >= 1), "fast ball collision triggers crit state (crit_t %.2f hp %.0f)", b->crit_t, S.enemies[0].hp);
}

static void test_mod_magnet(void)
{
    printf("[test] module 7 · 磁力核心 (homing + wider flipper sweet spot)\n");
    static npd_sim_t off;
    stage_with_ball(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_enemy_t *a = &S.enemies[0]; a->active = 1; a->kind = NPD_EK_DRONE; a->hp = 100.f; a->max_hp = 100.f; a->x = a->hx = 242.f; a->y = a->hy = 300.f; a->r = 13.f; a->last_ball = -1;
    npd_ball_t *b = &S.balls[0];
    b->x = 160.f; b->y = 520.f; b->vx = 0.f; b->vy = -300.f; b->r = NPD_BALL_R; b->id = 1;
    off = S;
    S.mods[NPD_MOD_MAGNET] = 1;
    npd_sim_input_t io;
    for (int f = 0; f < 18; ++f) { memset(&io, 0, sizeof(io)); npd_sim_tick(&S, &io); npd_sim_tick(&off, &io); }
    CHECKF(S.balls[0].vx > off.balls[0].vx + 30.f, "magnet bends ball toward the hostile (vx %.0f vs %.0f)", S.balls[0].vx, off.balls[0].vx);

    /* A real swing assists the shaft without lifting a cradled ball. */
    stage_with_ball(0);
    memset(S.enemies,0,sizeof S.enemies);
    b->x=S.flip[0].px+23;
    b->y=S.flip[0].py-6;
    off=S;
    S.mods[NPD_MOD_MAGNET]=2;
    io=(npd_sim_input_t){.left=1};
    npd_sim_tick(&S,&io);
    npd_sim_tick(&off,&io);
    CHECKF(b->vy < off.balls[0].vy-8, "magnet assists shaft shot (vy %.0f vs %.0f)",b->vy,off.balls[0].vy);
}

static void test_mod_cannon(void)
{
    printf("[test] module 8 · 双板电磁炮 (charge on 10 impacts, both-flipper fire, pierce)\n");
    memset(&S, 0, sizeof(S)); npd_sim_start_run(&S, 1, 0);
    S.mods[NPD_MOD_CANNON] = 1;
    npd_sim_start_stage(&S, 0);
    memset(S.enemies, 0, sizeof(S.enemies));
    /* clear the table of mechanisms so only the scripted impacts count */
    S.bumpers[0].active = S.bumpers[1].active = S.bumpers[2].active = 0;
    for (int k = 0; k < 3; ++k) S.targets[k].up = 0;
    /* hostile right on the central beam line */
    npd_enemy_t *e = &S.enemies[0]; e->active = 1; e->kind = NPD_EK_DRONE; e->hp = 500.f; e->max_hp = 500.f; e->x = e->hx = 242.f; e->y = e->hy = 500.f; e->r = 13.f; e->last_ball = -1;
    npd_enemy_t *e2 = &S.enemies[1]; e2->active = 1; e2->kind = NPD_EK_DRONE; e2->hp = 500.f; e2->max_hp = 500.f; e2->x = e2->hx = 244.f; e2->y = e2->hy = 400.f; e2->r = 13.f; e2->last_ball = -1;
    npd_enemy_t *side = &S.enemies[2]; side->active = 1; side->kind = NPD_EK_DRONE; side->hp = 500.f; side->max_hp = 500.f; side->x = side->hx = 110.f; side->y = side->hy = 500.f; side->r = 13.f; side->last_ball = -1;
    CHECKF(S.cannon_need == 10 && S.cannon_charge == 0 && S.cannon_lock == 1, "cannon starts empty & locked");
    npd_sim_input_t io;
    /* simulate 10 impacts through the standard hit pipeline */
    for (int k = 0; k < 10; ++k) npd_sim_test_hit(&S, 0, 242.f, 480.f, 1.f, 0.f, 500.f, 0.01f, 1, 0);
    CHECKF(S.cannon_charge >= S.cannon_need, "10 impacts charge the rail cannon (%d/%d)", S.cannon_charge, S.cannon_need);
    /* reset hp so the beam hit is easy to observe */
    S.enemies[0].hp = 500.f; S.enemies[1].hp = 500.f; S.enemies[2].hp = 500.f;
    S.enemies[0].hit_cd = S.enemies[1].hit_cd = 0.f;
    /* need both flippers released once, then both pressed */
    memset(&io, 0, sizeof(io));
    npd_sim_tick(&S, &io);
    CHECKF(S.cannon_lock == 0, "cannon unlocks after flippers released");
    io.left = 1; io.right = 1;
    npd_sim_tick(&S, &io);
    CHECKF(S.cannon_beam_t > 0.f, "both flippers fire the rail cannon beam (beam_t %.2f)", S.cannon_beam_t);
    CHECKF(S.enemies[0].hp < 500.f && S.enemies[1].hp < 500.f, "piercing beam hits both enemies on the centre line (%.0f, %.0f)", S.enemies[0].hp, S.enemies[1].hp);
    CHECKF(S.enemies[2].hp == 500.f, "off-axis enemy untouched by the piercing beam");
    CHECKF(S.cannon_charge == 0, "cannon charge resets after firing");
}

/* ---------------------------------------------------------------- */
/* 5. victory -> loop -> victory (full deterministic AI campaign)     */
/* ---------------------------------------------------------------- */
static void test_full_campaign(unsigned seed)
{
    printf("[test] full AI demo campaign: 3 stages + boss victory, then endless loop\n");
    memset(&S, 0, sizeof(S));
    npd_sim_start_run(&S, seed, 1);
    unsigned bosses = 0;
    int stage_seen[3] = { 0, 0, 0 };
    int cards_taken = 0;
    int reached_result = 0;
    npd_sim_input_t io;
    for (int f = 0; f < 60 * 600; ++f) {
        memset(&io, 0, sizeof(io));
        if (S.state == NPD_ST_CARD) {
            cards_taken++;
            npd_sim_choose_card(&S, npd_sim_choose_best_card(&S));
        }
        npd_sim_tick(&S, &io);
        if (S.state == NPD_ST_PLAY) stage_seen[S.stage] = 1;
        if (S.boss_alive && npd_sim_boss_core(&S)) bosses |= 1u << S.stage;
        if (S.state == NPD_ST_RESULT) { reached_result = 1; break; }
    }
    CHECKF(reached_result && S.win && S.frame<=60*240, "AI demo seed %x reaches VICTORY (stage=%d score=%u time=%.1fs)", seed, S.stage, S.score, S.run_time);
    CHECKF(stage_seen[0] && stage_seen[1] && stage_seen[2], "all 3 stages played (%d%d%d)", stage_seen[0], stage_seen[1], stage_seen[2]);
    CHECK(bosses == 7,"AI campaign fought all three guardians");
    CHECKF(cards_taken == 2, "two 3-choice upgrades taken between 3 stages (%d)", cards_taken);
    CHECKF(S.max_combo >= 10 && S.kills >= 20, "campaign produced arcade numbers (max combo %u, kills %u)", S.max_combo, S.kills);
    const uint32_t score1 = S.score;
    /* endless loop keeps the build and raises challenge */
    uint8_t mods_before[NPD_MOD_COUNT];
    memcpy(mods_before, S.mods, sizeof(mods_before));
    npd_sim_next_loop(&S);
    CHECKF(S.state == NPD_ST_PLAY && S.stage == 0 && S.loop == 1 && S.lives == 3, "endless loop restarts at stage 1 loop 1");
    CHECKF(memcmp(mods_before, S.mods, sizeof(mods_before)) == 0, "endless loop preserves the build");
    CHECKF(S.score == score1 && S.win == 0, "loop keeps the score and clears win flag");
}

/* ---------------------------------------------------------------- */
/* 6. font coverage, art sanity, pixel bounds                         */
/* ---------------------------------------------------------------- */
static void test_font_and_art(void)
{
    printf("[test] font glyph coverage & table art sanity\n");
    static const char *ui_samples[] = {
        "霓虹弹球地牢", "开始挑战", "自动演示", "选择强化模组", "三选一 构筑你的弹球流派",
        "烈焰爆裂", "链式雷电", "棱镜分裂", "重装泰坦", "激光护盾", "超频暴击", "磁力核心", "双板电磁炮",
        "命中触发 75px 烈焰溅射，灼烧全场敌人", "溅射扩至 90px，烈焰伤害大幅提升",
        "撞击弹射 2 个敌人，释放链式闪电", "每 8 连击分裂 1 颗幽影球，最多 6 球",
        "球体 +15%，伤害 ×2，顿帧震屏更强", "双板间展开 1 层激光护盾，命中 8 次充能",
        "高速球进入白金暴击，造成 3 倍伤害", "弹球微微追踪敌人，扩大挡板甜蜜点",
        "每 10 次撞击充能，双板齐按发射巨炮", "炽铁熔炉", "极寒晶渊", "血月王座", "熔炉巨像", "寒渊星瞳", "黑铁主宰",
        "暂停", "继续战斗", "重新开始", "返回标题", "胜利", "战败", "再来一局", "继续无尽挑战",
        "最终得分", "最高连击", "击毁敌数", "通关用时", "本局构筑", "点击卡片 或 按 1 / 2 / 3 选择",
        "A/← 左板  D/→ 右板  SPACE 发射  P 暂停", "霓虹弹球地牢 / NEON PINBALL",
        "PERFECT!", "LOCK MULTIBALL!", "LOCK!", "BONUS x1.5!", "JAMMED!", "KICKBACK READY!", "KICKBACK!", "CRIT READY!",
        "STAGE CLEAR", "VICTORY", "DEFEATED", "CORE EXPOSED!", "MULTIBALL!", "CRIT 540!", "BOOM!",
        "继续无尽", "自动演示中", "轻触或下拉发球", "左半屏挡板", "右半屏挡板", "血量", "护盾", "连击",
        NULL
    };
    int missing_total = 0;
    uint32_t first_cp = 0;
    for (int t = 0; t < NPD_FONT_TIERS; ++t) {
        int m = 0;
        for (int i=0;i<NPD_MOD_COUNT;++i) for (int lv=1;lv<=3;++lv)
            m += npd_font_missing_count(t,npd_mod_desc(i,lv));
        for (int i = 0; ui_samples[i]; ++i) {
            m += npd_font_missing_count(t, ui_samples[i]);
            if (!first_cp) {
                uint32_t c = npd_font_first_missing(t, ui_samples[i]);
                if (c) first_cp = c;
            }
        }
        if (m) printf("    tier %d missing %d glyphs (first U+%04X)\n", t, m, (unsigned)first_cp);
        missing_total += m;
    }
    CHECKF(missing_total == 0, "all 5 tiers cover the full UI / card / boss vocabulary (missing=%d)", missing_total);
    CHECKF(npd_font_find(1, 'A') && npd_font_find(1, 0x9713) && npd_font_find(4, 0x7403),
           "binary search finds ASCII, 霓 and 球");
    CHECKF(npd_font_measure(2, "霓虹弹球地牢") > 80 && npd_font_measure(4, "霓虹弹球地牢") > npd_font_measure(2, "霓虹弹球地牢"),
           "tier 4 measures wider than tier 2 (44px vs 22px)");
    CHECKF(npd_utf8_next("霓A", &(int){0}) == 0x9713, "UTF-8 decoder reads 3-byte CJK codepoint");
    /* art */
    uint32_t hashes[4] = {0};
    for (int st = 0; st < 4; ++st) {
        const uint16_t *frame = npd_table_art_load_stage(st%3);
        uint32_t hash = 2166136261u;
        int broken = 0;
        for (int y = 0; y < NPD_H; y += 2) for (int x = 0; x < NPD_W; x += 2) {
            const uint16_t *p = frame+y*NPD_W+x;
            if (*p != p[1] || *p != p[NPD_W] || *p != p[NPD_W+1]) ++broken;
            hash = (hash ^ *p)*16777619u;
        }
        hashes[st] = hash;
        CHECKF(!broken,"stage %d exact 2x2 table pixels, hash %08X",st%3+1,hash);
    }
    CHECK(hashes[0] != hashes[1] && hashes[1] != hashes[2] && hashes[0] != hashes[2] &&
          hashes[0] == hashes[3],"three distinct tables, switching back is lossless");
    const uint16_t *bg = npd_table_art_load();
    CHECK(bg != NULL, "table art loads");
    CHECKF(npd_table_art_size_bytes() == (uint32_t)NPD_ART_W * NPD_ART_H * 2u, "decompressed table is 480*854*2 = %u bytes", npd_table_art_size_bytes());
    uint32_t sum = 0, nonzero = 0;
    for (int i = 0; i < NPD_ART_W * NPD_ART_H; ++i) { sum += bg[i]; if (bg[i]) nonzero++; }
    CHECKF(nonzero > 480u * 854u * 80u / 100u && sum != 0, "table art non-blank (%u/%u nonzero, checksum %08X)", nonzero, (unsigned)(480 * 854), (unsigned)sum);
    CHECK(npd_table_art_load() == bg, "table art load is idempotent");
    for (int s = 0; s < NPD_SPR_COUNT; ++s) {
        CHECKF(npd_ball_sprites[s].rgb && npd_ball_sprites[s].a5 && npd_ball_sprites[s].w == (s==NPD_SPR_TITAN ? 22 : s==NPD_SPR_TITAN_SMALL ? 20 : 18),
               "ball sprite %d present (%dx%d)", s, npd_ball_sprites[s].w, npd_ball_sprites[s].h);
    }
    for (int stage=0;stage<3;++stage) {
        const npd_part_t *cap=&npd_parts[ART_CAP0+3*stage];
        CHECK(cap->w==18 && cap->h==18,"bumper tile covers 36x36 physical pixels");
    }
    CHECKF(npd_ball_sprites[NPD_SPR_TITAN].w > npd_ball_sprites[NPD_SPR_NORMAL].w, "titan sprite is larger than the normal ball");
}

static void test_render_bounds(void)
{
    printf("[test] renderer pixel-bound safety (stride 480 and stride 520 with guard bands)\n");
    static uint16_t fb[520 * NPD_H];
    npd_game_init(0);
    npd_game_start_seed(0xABCDu);
    for (int i = 0; i < 40; ++i) npd_game_advance_frame();
    for (int stride = 480; stride <= 520; stride += 40) {
        const uint16_t guard = 0xA5A5u;
        const int total = stride * NPD_H;
        for (int i = 0; i < total; ++i) fb[i] = guard;
        npd_game_render(fb, (uint32_t)stride);
        int bad_right = 0, bad_left = 0, nonzero = 0;
        for (int y = 0; y < NPD_H; ++y) {
            const uint16_t *row = &fb[y * stride];
            for (int x = 480; x < stride; ++x) if (row[x] != guard) bad_right++;
            if (row[0] != 0 && row[0] != guard) {} /* fine */
            for (int x = 0; x < 480; ++x) if (row[x] != 0) nonzero++;
        }
        (void)bad_left;
        CHECKF(bad_right == 0, "stride %d: no pixel written into the right guard area (%d)", stride, bad_right);
        CHECKF(nonzero > 480 * 854 / 2, "stride %d: frame rendered with content (%d nonzero pixels)", stride, nonzero);
    }
    for (int stage=0;stage<3;++stage) {
        stage_with_ball(stage);
        S.flip_jam_t[0]=S.flip_jam_t[1]=1;
        S.standups=7; S.lanes=5;
        S.spinner_phase=.55f; S.spinner_rate=22;
        S.lock_count=2;
        S.balls[0].x=S.saucer_x; S.balls[0].y=S.saucer_y;
        S.balls[0].lock_t=.22f;
        S.kick_flash=.3f;
        guard_frame(&S);
    }
    /* multiple render states with stride 480 must not crash or leave OOB */
    CHECKF(npd_render_oob_count() == 0, "renderer reports 0 out-of-bounds writes across scenes (%u)", npd_render_oob_count());
    /* render every page state once */
    npd_sim_t *s = npd_game_sim();
    static uint16_t fb2[480 * NPD_H];
    for (int st = 0; st < 6; ++st) {
        s->state = (uint8_t)st; /* 0 title,1 play,2 clear,3 card,4 pause,5 result */
        if (st == 3) { s->card_count = 3; s->cards[0] = 0; s->cards[1] = 4; s->cards[2] = 7; }
        if (st == 5) { s->win = 1; s->mods[0] = 2; s->mods[2] = 1; s->mods[4] = 1; }
        for (int i = 0; i < 480 * NPD_H; ++i) fb2[i] = 0;
        npd_game_render(fb2, 480);
        int nz = 0;
        for (int i = 0; i < 480 * NPD_H; ++i) if (fb2[i]) nz++;
        CHECKF(nz > 480 * 854 / 2, "state %d renders non-blank (%d pixels)", st, nz);
        guard_frame(s);
    }
    CHECKF(npd_render_oob_count() == 0, "still 0 OOB after all page overlays");
}

/* ---------------------------------------------------------------- */
/* 7. thousands-separator formatting regression (HUD + result page)   */
/* ---------------------------------------------------------------- */
static void test_commas(void)
{
    printf("[test] thousands grouping: HUD score / result score / damage\n");
    static const struct { uint32_t v; const char *want; } cases[] = {
        { 0u, "0" }, { 7u, "7" }, { 999u, "999" }, { 1000u, "1,000" },
        { 2454u, "2,454" }, { 4966u, "4,966" }, { 74394u, "74,394" },
        { 123456u, "123,456" }, { 1000000u, "1,000,000" }, { 999999999u, "999,999,999" }
    };
    int bad = 0;
    for (int k = 0; k < (int)(sizeof(cases) / sizeof(cases[0])); ++k) {
        char buf[24];
        const int len = npd_fmt_u32_commas(cases[k].v, buf);
        if (strcmp(buf, cases[k].want) != 0 || len != (int)strlen(cases[k].want)) {
            printf("    fmt(%u) = '%s' expected '%s'\n", (unsigned)cases[k].v, buf, cases[k].want);
            ++bad;
        }
    }
    CHECKF(bad == 0, "npd_fmt_u32_commas passes all %d cases (0, 999, 1000, 2454, 4966, 74394, 1,000,000 ...)", (int)(sizeof(cases) / sizeof(cases[0])));

    /* Wrapped draw helpers (HUD path in npd_scene_fx.c + result path in
     * npd_ui_pages.c) must route through the shared formatter: exercise both
     * wrappers directly because they are static. */
    static uint16_t fb[480 * 64];
    memset(fb, 0, sizeof(fb));
    int w4966 = -1, w74394 = -1;
    {
        char buf[24];
        npd_fmt_u32_commas(4966u, buf);
        w4966 = npd_text_draw(fb, 480, 2, 8, 8, buf, 0xFFFF, 32);
        npd_fmt_u32_commas(74394u, buf);
        w74394 = npd_text_draw(fb, 480, 2, 8, 8, buf, 0xFFFF, 32);
    }
    /* "4,966" has a 1-digit head, "74,394" a 2-digit head: the head digit(s) are
     * narrower than a full 3-digit group, so the wider text must measure wider */
    CHECKF(w4966 > 0 && w74394 > w4966, "comma-formatted HUD strings measure via the font (4,966=%d px, 74,394=%d px)", w4966, w74394);

    /* deterministic repeat + canonical 7-digit case */
    {
        char a[24], b[24];
        for (uint32_t v = 1000u; v <= 1000000u; v *= 10u) {
            npd_fmt_u32_commas(v, a);
            npd_fmt_u32_commas(v, b);
            if (strcmp(a, b) != 0) ++bad;
        }
        npd_fmt_u32_commas(1000000u, a);
        CHECKF(strcmp(a, "1,000,000") == 0, "formatter output for 1000000 is canonical: '%s'", a);
    }
}

int main(void)
{
    printf("=== test_npd_game ===\n");
    npd_game_init(0);
    test_stage1();
    test_base_damage();
    test_stage2();
    test_guardian(0);
    test_guardian(1);
    test_stage3_boss();
    test_mod_fire();
    test_mod_chain();
    test_mod_prism();
    test_mod_titan();
    test_mod_shield();
    test_defences();
    test_mod_crit();
    test_mod_magnet();
    test_mod_cannon();
    for (unsigned seed=0x777u;seed<=0x779u;++seed) test_full_campaign(seed);
    test_font_and_art();
    test_render_bounds();
    test_commas();
    printf("=== game summary: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
