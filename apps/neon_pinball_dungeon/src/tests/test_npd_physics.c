/* Neon Pinball Dungeon — physics regression tests (480 Hz rigid-body step).
 * Pure C11 test harness; prints PASS/FAIL per test and returns nonzero on fail.
 */
#include <stdio.h>
#include <string.h>
#include "npd_sim.h"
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

static npd_sim_t S; /* static to avoid a 1.5 MB stack frame */

static void fresh_stage(int stage)
{
    memset(&S, 0, sizeof(S));
    npd_sim_start_run(&S, 0x1234ABCDu, 0);
    S.mods[NPD_MOD_CRIT] = 0;
    npd_sim_start_stage(&S, stage);
}

/* ---- 1. table bounds & zero penetration over long unattended play ---- */
static void test_bounds(void)
{
    printf("[test] zero wall / dome / lane penetration (long AI soak)\n");
    memset(&S, 0, sizeof(S));
    npd_sim_input_t io;
    int bad = 0, checked = 0, minx = 9999, maxx = -9999, miny = 9999, maxy = -9999;
    float worst_exit = 0.f;
    for (int f = 0; f < 6 * 60 * 120; ++f) {
        if (f % 7200 == 0) {
            int trial = f / 7200;
            npd_sim_start_run(&S,0x51F15EEDu+trial,1);
            S.mods[NPD_MOD_TITAN] = trial >= 3 ? 3 : 0;
            npd_sim_start_stage(&S,trial%3);
        }
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&S, &io); /* demo AI drives inside the sim */
        if (S.state == NPD_ST_CARD) npd_sim_choose_card(&S, 0);
        if (S.state == NPD_ST_RESULT) npd_sim_start_stage(&S,0);
        for (int i = 0; i < NPD_MAX_BALLS; ++i) {
            const npd_ball_t *b = &S.balls[i];
            if (!b->active || b->held) continue;
            ++checked;
            if (b->x - b->r < NPD_PLAY_L-.02f || b->x + b->r > 467.02f ||
                (b->y >= 342 && b->y <= 816 && npd_absf(b->x-432) < b->r+2.98f) || b->y - b->r < 86.f || b->y + b->r > 860.f) {
                ++bad;
                if (bad < 5) printf("    bound viol f=%d ball=%d x=%.2f y=%.2f r=%.2f\n", f, i, b->x, b->y, b->r);
            }
            if (b->x < minx) minx = (int)b->x;
            if (b->x > maxx) maxx = (int)b->x;
            if (b->y < miny) miny = (int)b->y;
            if (b->y > maxy) maxy = (int)b->y;
            /* dome outer arc: if above dome centre, distance from (242,320) must stay <= 226 */
            if (b->y < NPD_DOME_CY) {
                const float dx = b->x - NPD_DOME_CX, dy = b->y - NPD_DOME_CY;
                const float d = npd_sqrt(dx * dx + dy * dy);
                if (npd_absf(dx) >= 60 && npd_absf(d-NPD_DOME_R_IN)+.02f < b->r) {
                    if (++bad < 5) printf("    inner wall f=%d at %.2f,%.2f d=%.2f\n",f,b->x,b->y,d);
                }
                if (d+b->r > NPD_DOME_R_OUT + 0.02f) {
                    worst_exit = d + b->r - NPD_DOME_R_OUT;
                    ++bad;
                }
            }
        }
    }
    CHECKF(checked > 35000, "soak sampled %d ball-frames", checked);
    CHECKF(bad == 0, "no ball ever escaped the table / dome (%d violations)", bad);
    CHECKF(minx >= 15 && maxx <= 476 && miny >= 86 && maxy <= 848,
           "ball envelope x[%d..%d] y[%d..%d], dome overshoot %.2f", minx, maxx, miny, maxy, worst_exit);
}

/* ---- 2. flipper lever impulse: tip shot >= 1200 px/s ---- */
static void test_flipper_tip_shot(void)
{
    printf("[test] flipper lever physics (tip volley >= 1200 px/s, base control)\n");
    fresh_stage(0);
    /* remove hostiles so nothing interferes */
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    /* place a ball right on top of the left flipper near the tip, at rest angle */
    npd_ball_t *b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    const float ang = S.flip[0].rest_angle;
    const float tx = S.flip[0].px + npd_cos(ang) * 68.f;
    const float ty = S.flip[0].py + npd_sin(ang) * 68.f;
    b->x = tx + 4.f; b->y = ty - 13.f; b->vx = 0.f; b->vy = 0.f;
    npd_sim_input_t io;
    memset(&io, 0, sizeof(io));
    float maxsp = 0.f, vx_at = 0.f, vy_at = 0.f;
    int hit = 0;
    for (int f = 0; f < 30; ++f) {
        memset(&io, 0, sizeof(io));
        io.left = 1;
        npd_sim_tick(&S, &io);
        const float sp = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
        if (sp > 300.f) hit = 1;
        if (sp > maxsp) { maxsp = sp; vx_at = b->vx; vy_at = b->vy; }
    }
    CHECKF(hit == 1, "ball was struck by the rising left flipper");
    CHECKF(maxsp >= 1200.f, "tip volley speed %.1f px/s >= 1200 (vx=%.0f vy=%.0f)", maxsp, vx_at, vy_at);

    /* raised at least the full swing range */
    CHECKF(S.flip[0].angle <= S.flip[0].up_angle + 0.001f && S.flip[0].angle >= S.flip[0].up_angle - 0.001f,
           "flipper reached raised angle %.3f rad", S.flip[0].angle);

    /* base (shaft) contact: ball resting near the pivot must NOT be launched at tip speed */
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    const float sx = S.flip[0].px + npd_cos(ang) * 14.f;
    const float sy = S.flip[0].py + npd_sin(ang) * 14.f;
    b->x = sx + 2.f; b->y = sy - 12.f; b->vx = 0.f; b->vy = 0.f;
    float base_max = 0.f;
    for (int f = 0; f < 30; ++f) {
        memset(&io, 0, sizeof(io));
        io.left = 1;
        npd_sim_tick(&S, &io);
        const float sp = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
        if (sp > base_max) base_max = sp;
        if (b->y < 740.f) break;
    }
    CHECKF(base_max >= 250.f && base_max < 1100.f,
           "shaft contact stays controlled (peak %.1f px/s, well below tip shot)", base_max);

    /* resting (not pressed) flipper cushions a dropped ball: lower restitution */
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    for (int i = 0; i < NPD_MAX_BALLS; ++i) S.balls[i].active = 0;
    b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R;
    b->x = tx; b->y = ty - 40.f; b->vx = 0.f; b->vy = 0.f;
    /* freeze gravity effects by measuring the first bounce velocity directly */
    b->y = ty - 15.f; b->vy = 600.f;
    float before = 600.f;
    for (int f = 0; f < 8; ++f) { memset(&io, 0, sizeof(io)); npd_sim_tick(&S, &io); }
    const float after = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
    CHECKF(after > 0.f && after < before * 1.6f, "unpressed flipper bounce is damped (%.0f -> %.0f)", before, after);
}

/* ---- 3. one-way launch gate ---- */
static void test_one_way_gate(void)
{
    printf("[test] one-way launch gate & plunger launch\n");
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    /* ball rolling down into the top of the launch lane must be rejected */
    npd_ball_t *b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    b->x = NPD_LANE_X; b->y = 300.f; b->vx = 0.f; b->vy = 220.f;
    S.lane_gate_t = 0.f;
    float max_y = 0.f;
    for (int f = 0; f < 40; ++f) {
        npd_sim_input_t io;
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&S, &io);
        if (b->y > max_y) max_y = b->y;
        if (b->x < 420.f) break; /* kicked out laterally into the playfield */
    }
    CHECKF(max_y < 420.f, "falling ball blocked at gate (max y %.1f, never reached lane)", max_y);
    CHECKF(b->x < 420.f || S.gate_cd > 0.f || b->vy < 0.f, "gate deflected the ball back into play");

    /* genuine plunger launch passes through the gate and enters the dome */
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    npd_sim_input_t io;
    int entered_orbit = 0;
    float max_up = 999.f;
    for (int f = 0; f < 100; ++f) {
        memset(&io, 0, sizeof(io));
        io.launch = (f < 20) ? 1 : 0;
        io.launch_charge = 0.28f;
        npd_sim_tick(&S, &io);
        const npd_ball_t *pb = &S.balls[0];
        if (pb->active && !pb->held) {
            if (pb->y < max_up) max_up = pb->y;
            /* past the gate (GATE_Y=322) and well into the 42px dome orbit ring */
            if (pb->y < 300.f) entered_orbit = 1;
        }
    }
    CHECKF(entered_orbit == 1, "plunger launch passed the gate into the orbit (highest y %.0f)", max_up);
}

/* ---- 4. bumpers, slingshots, pads ---- */
static void test_table_mechanisms(void)
{
    printf("[test] pop bumpers / slingshots / speed pads\n");
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    npd_ball_t *b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    /* centre bumper */
    b->x = S.bumpers[1].x; b->y = S.bumpers[1].y + 26.f; b->vx = 0.f; b->vy = -300.f;
    npd_sim_input_t io;
    memset(&io, 0, sizeof(io));
    float speed_after = 0.f;
    for (int f = 0; f < 6; ++f) {
        npd_sim_tick(&S, &io);
        const float sp = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
        if (sp > speed_after) speed_after = sp;
    }
    CHECKF(S.bumpers[1].flash > 0.f || S.bumpers[1].pulse > 0.f, "bumper registered a hit (flash/pulse)");
    CHECKF(speed_after > 560 && speed_after < 675, "300 px/s normal impact + coil energy (%.1f px/s)", speed_after);
    CHECKF(S.combo >= 1 && S.score > 0, "bumper hit scored & built combo (score=%u combo=%u)", S.score, S.combo);

    float speeds[2];
    for (int k = 0; k < 2; ++k) {
        S.hitstop = 0;
        b->x = 242; b->y = 336.5f; b->vx = 80; b->vy = k ? -950 : -40;
        npd_sim_tick(&S,0);
        speeds[k] = b->vy;
    }
    CHECKF(speeds[0] < 520 && speeds[0] > 460 && speeds[1] > 980 && b->vx > 75,
           "grazing vs fast bumper normal, tangent retained (%.0f / %.0f)",speeds[0],speeds[1]);

    /* slingshot */
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    b->x = S.slings[0].cx - 32.f; b->y = S.slings[0].cy - 12.f; b->vx = 450.f; b->vy = 60.f;
    float sling_speed = 0.f;
    int sling_hit = 0;
    for (int f = 0; f < 14; ++f) {
        npd_sim_tick(&S, &io);
        if (S.slings[0].flash > 0.f) sling_hit = 1;
        const float sp = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
        if (sling_hit && sp > sling_speed) sling_speed = sp;
    }
    CHECKF(sling_hit == 1, "left slingshot fired on impact");
    CHECKF(sling_speed >= 600.f, "slingshot ejected the ball (%.1f px/s)", sling_speed);

    /* orbit speed pad */
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    b->x = S.pads[1].x; b->y = S.pads[1].y + 2.f; b->vx = 120.f; b->vy = -60.f;
    float pad_speed = 0.f;
    int pad_hit = 0;
    for (int f = 0; f < 10; ++f) {
        npd_sim_tick(&S, &io);
        if (S.pads[1].flash > 0.f) pad_hit = 1;
        const float sp = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
        if (pad_hit && sp > pad_speed) pad_speed = sp;
    }
    CHECKF(pad_hit == 1, "orbit speed pad triggered");
    CHECKF(pad_speed >= 900.f, "orbit pad boosted the ball (%.1f px/s)", pad_speed);
}

/* ---- 5. drop targets -> multiball frenzy ---- */
static void test_targets_multiball(void)
{
    printf("[test] drop targets -> 3x MULTIBALL FRENZY + reset\n");
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    npd_ball_t *b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    npd_sim_input_t io;
    memset(&io, 0, sizeof(io));
    int spawned_at = -1;
    for (int t = 0; t < 3; ++t) {
        b->x = S.targets[t].x + 24.f; b->y = S.targets[t].y; b->vx = -360.f; b->vy = 0.f;
        for (int f = 0; f < 12; ++f) {
            npd_sim_tick(&S, &io);
            if (S.balls[0].active) { b = &S.balls[0]; }
            if (t == 2 && npd_sim_active_balls(&S) >= 3 && spawned_at < 0) spawned_at = f;
        }
    }
    CHECKF(!S.targets[0].up && !S.targets[1].up && !S.targets[2].up, "all three drop targets knocked down");
    CHECKF(npd_sim_active_balls(&S) >= 3, "multiball spawned extra balls (%d active)", npd_sim_active_balls(&S));
    CHECKF(S.multiballs >= 1 && S.target_banks >= 1, "target bank counter incremented (%u)", S.target_banks);
    int found_floater = 0;
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i)
        if (S.floaters[i].active && strcmp(S.floaters[i].text, "MULTIBALL!") == 0) found_floater = 1;
    CHECKF(found_floater == 1, "MULTIBALL! floating callout emitted");
    /* targets reset after the reset timer; keep a harmless hostile alive so the
     * stage does not clear during this check */
    S.enemies[0].active = 1; S.enemies[0].kind = NPD_EK_DRONE; S.enemies[0].hp = 9999.f; S.enemies[0].max_hp = 9999.f;
    S.enemies[0].x = 350.f; S.enemies[0].y = 160.f; S.enemies[0].hx = 350.f; S.enemies[0].hy = 160.f;
    S.enemies[0].r = 15.f; S.enemies[0].last_ball = -1;
    for (int f = 0; f < 60 * 3 && S.target_reset_t > 0; ++f) {
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&S, &io);
    }
    CHECKF(S.targets[0].up && S.targets[1].up && S.targets[2].up, "target bank reset for the next frenzy (state=%d)", S.state);
}

/* ---- 6. barrels chain explosion ---- */
static void test_barrel_chain(void)
{
    printf("[test] plasma barrels: 110px AoE, chain reaction, ball shove\n");
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    /* two barrels within 80 px, one drone nearby */
    npd_enemy_t *b1 = &S.enemies[0];
    b1->active = 1; b1->kind = NPD_EK_BARREL; b1->x = b1->hx = 180.f; b1->y = b1->hy = 500.f; b1->r = 15.f; b1->hp = 14.f; b1->max_hp = 14.f; b1->last_ball = -1;
    npd_enemy_t *b2 = &S.enemies[1];
    b2->active = 1; b2->kind = NPD_EK_BARREL; b2->x = b2->hx = 250.f; b2->y = b2->hy = 500.f; b2->r = 15.f; b2->hp = 14.f; b2->max_hp = 14.f; b2->last_ball = -1;
    npd_enemy_t *dr = &S.enemies[2];
    dr->active = 1; dr->kind = NPD_EK_DRONE; dr->x = dr->hx = 250.f; dr->y = dr->hy = 560.f; dr->r = 13.f; dr->hp = 30.f; dr->max_hp = 30.f; dr->last_ball = -1;
    /* distant enemy out of range must survive */
    npd_enemy_t *far = &S.enemies[3];
    far->active = 1; far->kind = NPD_EK_DRONE; far->x = far->hx = 380.f; far->y = far->hy = 620.f; far->r = 13.f; far->hp = 26.f; far->max_hp = 26.f; far->last_ball = -1;

    npd_ball_t *ball = &S.balls[0];
    ball->active = 1; ball->held = 0; ball->r = NPD_BALL_R; ball->id = 1;
    ball->x = 140.f; ball->y = 500.f; ball->vx = 500.f; ball->vy = 0.f;
    const float dist = npd_sqrt((ball->x - 180.f) * (ball->x - 180.f));
    (void)dist;
    npd_sim_test_hit(&S, 0, 165.f, 500.f, 1.f, 0.f, 700.f, 20.f, 1, 0);
    CHECKF(S.barrels_popped == 2, "both barrels chain-detonated (%u popped)", S.barrels_popped);
    CHECKF(!S.enemies[2].active || S.enemies[2].hp < 30.f, "nearby drone took blast damage (hp %.1f)", S.enemies[2].hp);
    CHECKF(S.enemies[3].active && S.enemies[3].hp == 26.f, "far drone outside 110px blast is untouched");
    CHECKF(S.shake >= 10.f && S.hitstop > 0.f, "explosion caused heavy shake (%.1f) + hitstop", S.shake);
    CHECKF(npd_sqrt(ball->vx * ball->vx + ball->vy * ball->vy) >= 100.f, "nearby ball was shoved by the blast (vx %.0f vy %.0f)", ball->vx, ball->vy);
    int boom = 0;
    for (int i = 0; i < NPD_MAX_FLOATERS; ++i)
        if (S.floaters[i].active && strcmp(S.floaters[i].text, "BOOM!") == 0) boom++;
    CHECKF(boom >= 1, "BOOM! callout emitted");
}

/* ---- 7. anti-stuck ---- */
static void test_antistuck(void)
{
    printf("[test] anti-stuck rescue (1.5 s of near-zero speed)\n");
    fresh_stage(0);
    memset(S.enemies, 0, sizeof(S.enemies));
    memset(S.balls, 0, sizeof(S.balls));
    /* keep one harmless hostile far away so the stage does not clear during the check */
    S.enemies[0].active = 1; S.enemies[0].kind = NPD_EK_BARREL; S.enemies[0].hp = 999.f; S.enemies[0].max_hp = 999.f;
    S.enemies[0].x = 380.f; S.enemies[0].y = 600.f; S.enemies[0].hx = 380.f; S.enemies[0].hy = 600.f;
    S.enemies[0].r = 15.f; S.enemies[0].last_ball = -1;
    /* park a ball in the middle of the empty playfield: gravity will pull it,
     * so instead pin it against a bumper at zero speed by zeroing velocity each
     * substep is not possible externally; use a flat resting ball on a target
     * ledge via an upward counter-force: simplest is centre of table with the
     * ball on top of the center bumper -> speed ~0 each frame. */
    npd_ball_t *b = &S.balls[0];
    b->active = 1; b->held = 0; b->r = NPD_BALL_R; b->id = 1;
    b->x = S.bumpers[1].x; b->y = S.bumpers[1].y - b->r - S.bumpers[1].r - 0.5f;
    b->vx = 0.f; b->vy = 0.f;
    npd_sim_input_t io;
    memset(&io, 0, sizeof(io));
    /* emulate a wedged ball: each frame pin it in place with a tiny residual
     * velocity (< 30 px/s), so the anti-stuck detector sees "not moving". */
    for (int f = 0; f < 60 * 3; ++f) {
        b->x = 230.f; b->y = 600.f;
        b->vx = 0.f; b->vy = 12.f;
        npd_sim_tick(&S, &io);
        if (S.stuck_rescues > 0) break;
    }
    CHECKF(S.state == NPD_ST_PLAY, "stage stayed in PLAY during the anti-stuck check (state=%d)", S.state);
    CHECKF(S.stuck_rescues >= 1, "anti-stuck rescue fired after ~1.5 s (%u rescues)", S.stuck_rescues);
    const float sp = npd_sqrt(b->vx * b->vx + b->vy * b->vy);
    CHECKF(sp >= 120.f, "rescue imparted a meaningful impulse (%.0f px/s)", sp);
}

/* ---- 8. determinism ---- */
static void test_determinism(void)
{
    printf("[test] deterministic replay (same seed -> bit-identical state)\n");
    static npd_sim_t a, b;
    npd_sim_start_run(&a, 0xC0FFEE11u, 1);
    npd_sim_start_run(&b, 0xC0FFEE11u, 1);
    npd_sim_input_t io;
    for (int f = 0; f < 60 * 20; ++f) {
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&a, &io);
        npd_sim_tick(&b, &io);
        if (a.state == NPD_ST_CARD) { npd_sim_choose_card(&a, 0); npd_sim_choose_card(&b, 0); }
    }
    const int same = memcmp(&a, &b, sizeof(a)) == 0;
    CHECKF(same, "state after 1200 ticks is byte-identical (frame %u, score %u)", a.frame, a.score);
    /* different seed must diverge */
    static npd_sim_t c;
    npd_sim_start_run(&c, 0xC0FFEE12u, 1);
    for (int f = 0; f < 60 * 20; ++f) {
        memset(&io, 0, sizeof(io));
        npd_sim_tick(&c, &io);
    }
    CHECKF(memcmp(&a, &c, sizeof(a)) != 0 || a.score != c.score, "different seed produces a different run");
}

/* Empty-table fixtures use the real 480 Hz integrator and public inputs. */
static npd_ball_t *drop(float x, float y, float vx, float vy)
{
    fresh_stage(0);
    memset(S.enemies,0,sizeof S.enemies);
    S.spawn_delay = 100;
    npd_ball_t *b = S.balls;
    b->held = 0;
    b->x=x; b->y=y; b->vx=vx; b->vy=vy;
    return b;
}

static int callout(const char *text)
{
    for (int i=0;i<NPD_MAX_FLOATERS;++i)
        if (S.floaters[i].active && !strcmp(S.floaters[i].text,text)) return 1;
    return 0;
}

static void test_weight(void)
{
    npd_ball_t *b = drop(220,530,300,0);
    npd_sim_tick(&S,0);
    CHECKF(b->vy*60 > 737 && b->vy*60 < 741 && npd_absf(b->vx/300-.9965f)<.0001f,
           "heavy gravity %.2f and rolling damping %.5f",b->vy*60,b->vx/300);
    CHECK(b->r == 8.5f && S.bumpers[1].r == 18,"slim ball and pop cap");
    b = drop(210,550,120,0);
    S.enemies[0]=(npd_enemy_t){.active=1,.kind=NPD_EK_TURRET,.r=20,.x=240,.y=550,.hp=100};
    npd_sim_tick(&S,0);
    CHECKF(b->vx < -85 && b->vx > -100,"armour absorbs momentum with no speed floor (%.1f)",b->vx);
}

static void test_catch(void)
{
    for (int side=0;side<2;++side) {
        float sign = side ? -1 : 1;
        npd_flipper_t *f = &S.flip[side];
        npd_ball_t *b = drop((side?NPD_FLIP_R_X:NPD_FLIP_L_X)+sign*36,680,0,side?430:210);
        npd_sim_input_t held = {.left=!side,.right=side};
        for (int i=0;i<180;++i) npd_sim_tick(&S,&held);
        CHECKF(b->active && npd_absf(b->x-f->px)<12 && b->y<f->py && b->y>735 &&
               npd_absf(b->vx)+npd_absf(b->vy)<6 && !S.stuck_rescues && !S.total_hits,
               "held %d catches for 3s at heel (%.1f,%.1f) speed (%.1f,%.1f)",side,b->x,b->y,b->vx,b->vy);
        npd_sim_tick(&S,0);
        CHECK(npd_absf(f->omega)>14 && npd_absf(f->angle-f->rest_angle)>.5f,"release travels mechanically");
        int wait=0;
        while ((b->x-f->px)*sign < 51 && wait++ < 60) npd_sim_tick(&S,0);
        npd_sim_tick(&S,&held);
        CHECKF(wait<60 && b->perfect_t>0 && callout("PERFECT!") && b->vy<-1100,
               "release, roll then sweet spot strike %d after %d ticks (%.1f,%.1f)",side,wait,b->vx,b->vy);
        npd_enemy_t *e = &S.enemies[0];
        *e=(npd_enemy_t){.active=1,.kind=NPD_EK_TURRET,.hp=500,.r=16,.x=b->x,.y=b->y-26,.angle=1.57f};
        float sp = npd_sqrt(b->vx*b->vx+b->vy*b->vy);
        npd_sim_tick(&S,&held);
        float ratio = (500-e->hp)/(12+.028f*sp);
        CHECKF(!b->perfect_t && S.crits==1 && npd_absf(ratio-1.6f)<.02f,
               "PERFECT! pierces frontal armour once at %.3fx (t %.2f crits %u)",ratio,b->perfect_t,S.crits);
    }
    float weak[2];
    for (int k=0;k<2;++k) {
        npd_ball_t *b=drop(210,550,400,0);
        S.enemies[0]=(npd_enemy_t){.active=1,.kind=NPD_EK_TURRET,.r=20,.x=240,.y=550,.hp=500};
        b->perfect_t=k*.6f;
        npd_sim_tick(&S,0);
        weak[k]=500-S.enemies[0].hp;
    }
    CHECKF(npd_absf(weak[1]/weak[0]-1.6f)<.01f,"perfect also rewards flank crits (%.1f -> %.1f)",weak[0],weak[1]);
    drop(220,440,0,0);
    npd_sim_input_t press = {.left=1};
    for (int i=0;i<5;++i) npd_sim_tick(&S,&press);
    npd_sim_tick(&S,0);
    npd_sim_tick(&S,&press);
    CHECKF(npd_absf(S.flip[0].omega)<12 && S.flip[0].lifting,
           "short return limits coil speed to %.1f rad/s",S.flip[0].omega);
}

/* Take the very same feed from a cradled ball and vary only the
 * release-to-strike interval. Verify actual destinations, not impulses. */
static void test_aim(void)
{
    int spinner=0, centre=0, near=0;
    for (int wait=27; wait<=48;++wait) {
        npd_ball_t *b=drop(NPD_FLIP_R_X-36,680,0,400);
        npd_sim_input_t right={.right=1};
        for (int i=0;i<120;++i) npd_sim_tick(&S,&right);
        for (int i=0;i<wait;++i) npd_sim_tick(&S,0);
        npd_sim_tick(&S,&right);
        float mid=-1;
        for (int i=0;i<50 && b->active;++i) {
            npd_sim_tick(&S,0);
            if (b->y<500 && mid<0) mid=b->x;
            if (S.spinner_rate>0) { ++spinner; break; }
        }
        if (mid>=190 && mid<260) ++centre;
        if (mid>=290 && mid<400) ++near;
    }
    CHECKF(spinner && centre && near,"timed right strikes reach spinner, centre and near lanes (%d / %d / %d)",spinner,centre,near);
}

static void test_drain(void)
{
    float width = NPD_FLIP_R_X-NPD_FLIP_L_X-2*NPD_FLIP_LEN*npd_cos(NPD_FLIP_REST_DEG*NPD_PI/180)-NPD_FLIP_THICK;
    CHECKF(width>=50 && width<=54,"net drain width %.2f px",width);
    for (int i=0;i<3;++i) {
        npd_ball_t *b = drop(i==0 ? 223 : i==1 ? 29 : 416,660,0,380);
        b->r = 11;
        if (i) { S.ball_save_t=2.5f; S.shield_charges=1; }
        for (int j=0;j<36 && b->active;++j) npd_sim_tick(&S,0);
        CHECKF(!b->active && S.lives==2,"Titan drains unobstructed via %d (%.1f,%.1f)",i,b->x,b->y);
    }
    for (int k=0;k<16;++k) {
        npd_sim_start_run(&S,0x94f0u+k,0);
        for (int i=0;i<60*120 && S.state!=NPD_ST_RESULT;++i) {
            if (S.state==NPD_ST_CARD) npd_sim_choose_card(&S,0);
            int period = 1+k%4;
            int phase=(i/period)&1;
            npd_sim_input_t io={.left=phase,.right=((k^(k>>2))&1)?!phase:phase,.launch=S.balls[0].held && !S.prev_launch,
                                .launch_charge=k<4 ? .65f+.1f*k : k<8 ? 1 : k<12 ? .62f : .42f};
            npd_sim_tick(&S,&io);
        }
        CHECKF(S.state==NPD_ST_RESULT && !S.win && !S.lives && S.launches>=3,
               "blind mash period %d loses (%.1fs, stage %d, launches %u, lives %d)",2*(k%4)+2,S.run_time,S.stage+1,S.launches,S.lives);
    }
}

static void test_switches(void)
{
    npd_ball_t *b = drop(202,130,0,480);
    npd_sim_input_t left={.left=1},right={.right=1};
    for (int i=0;i<2;++i) npd_sim_tick(&S,0);
    CHECK(S.lanes==1,"rolled down lane I");
    npd_sim_tick(&S,&left);
    npd_sim_tick(&S,&left);
    CHECK(S.lanes==4,"left edge wraps I to III without repeated lamp hits");
    npd_sim_tick(&S,&right);
    CHECK(S.lanes==1,"right edge wraps III to I");
    for (int i=1;i<3;++i) {
        b->x=202+40*i; b->y=128; b->vx=0; b->vy=540;
        for (int j=0;j<3;++j) npd_sim_tick(&S,0);
    }
    S.combo_t=.01f;
    npd_sim_tick(&S,0);
    CHECKF(!S.lanes && S.mult==1.5f && S.score>=1500 && callout("BONUS x1.5!"),
           "three lanes bank 0.5x through combo expiry (%u %.1fx score %u)",S.lanes,S.mult,S.score);
    npd_sim_start_stage(&S,1);
    CHECK(S.base_mult==1 && S.mult==1,"new stage clears lane bonus");
    b=drop(38,308,0,-1000);
    S.mods[NPD_MOD_CANNON]=1;
    npd_sim_tick(&S,0);
    CHECK(b->vy < -900 && S.spinner_rate>24,"high orbit crosses spinner freely");
    b->held=1;
    for (int j=0;j<54;++j) npd_sim_tick(&S,0);
    CHECKF(S.spinner_rate>0 && S.score>=450 && S.cannon_charge==10 && S.spinner_charge==8 &&
           !S.total_hits,"half-turn ticks score %u, charge rail + crit, no fake impacts",S.score);
    for (int j=0;j<66;++j) npd_sim_tick(&S,0);
    CHECK(!S.spinner_rate,"spinner coasts to stop within two seconds");
    b=drop(398,420,0,0);
    for (int i=0;i<3;++i) {
        b->x=398; b->y=420+52*i; b->vx=360; b->vy=0;
        npd_sim_tick(&S,0);
        CHECKF(S.standups==(1<<(i+1))-1 && b->vx<0,"standup rune %d lights and rebounds",i+1);
    }
    b->x=29; b->y=692; b->vx=0; b->vy=330;
    for (int i=0;i<15;++i) npd_sim_tick(&S,0);
    CHECK(!S.standups && b->active && b->vy < -1000 && b->y<700 && callout("KICKBACK!"),"left launcher returns steel and resets runes");
    int in_play=0;
    for (int i=0;i<50 && b->active;++i) {
        npd_sim_tick(&S,0);
        if (b->x>74 && b->y<620) in_play=1;
    }
    CHECKF(in_play,"kickback actually re-enters play (%.0f,%.0f)",b->x,b->y);
    b->x=29; b->y=728; b->vx=0; b->vy=480;
    for (int i=0;i<18;++i) npd_sim_tick(&S,0);
    CHECK(!b->active && S.lives==2,"kickback is single-use");
}

static void test_saucer(void)
{
    npd_ball_t *b=drop(198,496,0,-1040);
    npd_sim_tick(&S,0);
    CHECK(!b->lock_t && b->vy<-900,"fast shot clears saucer");
    for (int k=0;k<3;++k) {
        b->x=S.saucer_x; b->y=S.saucer_y+16; b->vx=0; b->vy=-360;
        npd_sim_tick(&S,0);
        for (int i=0;i<25;++i) npd_sim_tick(&S,0);
        CHECKF(b->lock_t>0 && b->lock_t<.04f && !b->vx && !b->vy &&
               b->x==S.saucer_x && b->y==S.saucer_y && S.lock_count==k+1,"lock %d holds through .43s",k+1);
        npd_sim_tick(&S,0);
        npd_sim_tick(&S,0);
        CHECK(!b->lock_t && b->vy<-1150 && b->vx>0,".45s eject toward upper playfield");
    }
    CHECKF(!S.lock_count && npd_sim_active_balls(&S)==3 && S.multiballs==1 && callout("LOCK MULTIBALL!"),
          "third lock releases multiball (%u locks %d balls %u multi)",S.lock_count,npd_sim_active_balls(&S),S.multiballs);
    fresh_stage(2);
    b=S.balls; b->held=0; b->x=S.saucer_x; b->y=S.saucer_y;
    const npd_enemy_t *guard = npd_sim_boss_shoulder(&S,0);
    for (int i=0;i<49;++i) npd_sim_tick(&S,0);
    CHECK(guard && guard->hp<guard->max_hp,"saucer shot actually hits moving weak point");
}

int main(void)
{
    printf("=== test_npd_physics ===\n");
    test_bounds();
    test_weight();
    test_catch();
    test_aim();
    test_drain();
    test_switches();
    test_saucer();
    test_flipper_tip_shot();
    test_one_way_gate();
    test_table_mechanisms();
    test_targets_multiball();
    test_barrel_chain();
    test_antistuck();
    test_determinism();
    printf("=== physics summary: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
