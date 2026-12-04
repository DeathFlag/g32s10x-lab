/* 主机测试：plant_sim / world / life_sim 的正确性回归。
 * 用固定种子与固定操作序列，输出可重放的结论。 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "life_sim.h"
#include "plant_sim.h"
#include "world.h"

static int g_fail;
static int g_pass;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (cond) { g_pass++; }                                            \
        else {                                                             \
            g_fail++;                                                      \
            printf("FAIL %s:%d ", __FILE__, __LINE__);                     \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* ------------------------------------------------------------------------- */

static void test_daylight_curve(void)
{
    CHECK(plant_daylight_permille(0) == 0, "midnight should be dark");
    CHECK(plant_daylight_permille(12) > 800, "noon should be bright, got %u",
          plant_daylight_permille(12));
    CHECK(plant_daylight_permille(6) > 0, "06:00 should have light");
    CHECK(plant_daylight_permille(18) > 0, "18:00 should still have some light");
    CHECK(plant_daylight_permille(19) < plant_daylight_permille(18),
          "evening should fall off");
}

static void test_basil_reaches_harvest_in_7_to_9_days(void)
{
    /* 好条件：每小时浇到舒适区，看第几游戏日进入可采叶。 */
    plant_pot_t pot;
    plant_env_t env;
    int day_of_harvest = 0;

    plant_pot_sow(&pot, PLANT_CROP_BASIL, PLANT_SOIL_NORMAL);
    for (uint32_t hour = 0; hour < 24U * 20U; hour++) {
        env.day = hour / 24U + 1U;
        env.hour = (uint8_t)(hour % 24U);
        env.temp_c = plant_ambient_temp(env.day, env.hour);
        env.shade = 0;
        env.lamp_on = 0;
        /* 照料：湿度低于 500 就浇 220。 */
        if (pot.moisture < 500U) {
            (void)plant_pot_water(&pot, 220);
        }
        (void)plant_pot_hour(&pot, &env);
        if (plant_pot_harvestable(&pot)) {
            day_of_harvest = (int)env.day;
            break;
        }
    }
    printf("  basil harvest on day %d (growth %.1f)\n", day_of_harvest, pot.growth);
    CHECK(day_of_harvest >= 6 && day_of_harvest <= 10,
          "basil should be harvestable around day 7-9, got %d", day_of_harvest);
    CHECK(pot.health > 0.85f, "well cared basil keeps health, got %.2f", pot.health);
    CHECK(plant_pot_quality(&pot) > 60, "quality should be decent, got %u",
          plant_pot_quality(&pot));
}

static void test_tomato_green_to_ripe(void)
{
    plant_pot_t pot;
    plant_pot_sow(&pot, PLANT_CROP_TOMATO, PLANT_SOIL_NORMAL);
    const plant_crop_def_t *crop = plant_crop_def(PLANT_CROP_TOMATO);
    const plant_env_t env = {.day = 7, .hour = 12, .temp_c = 23};
    pot.stage = PLANT_TOMATO_FLOWER_PHASE;
    pot.growth = crop->fruit_set_hours - 0.5f;
    CHECK(plant_pot_visible_stage(&pot) == PLANT_TOMATO_FLOWER_PHASE, "flower before fruit set");
    plant_hour_t green = plant_pot_hour(&pot, &env);
    CHECK(green.stage_before == PLANT_TOMATO_FLOWER_PHASE && green.stage_after == PLANT_TOMATO_GREEN_FRUIT_PHASE,
          "green fruit has its own stage event");
    CHECK(pot.stage == PLANT_TOMATO_FLOWER_PHASE && !plant_pot_harvestable(&pot),
          "green fruit preserves the saved stage and cannot be picked");
    pot.growth = crop->stage_hours[crop->stage_count - 1U] - 0.5f;
    plant_hour_t ripe = plant_pot_hour(&pot, &env);
    CHECK(ripe.stage_before == PLANT_TOMATO_GREEN_FRUIT_PHASE && ripe.stage_after == PLANT_TOMATO_RIPE_PHASE,
          "ripeness is a separate transition");
    CHECK(pot.stage == 5U && plant_pot_harvestable(&pot),
          "previous saves and rollback use the same ripe tomato stage");
}

static void test_drought_kills_or_stunts(void)
{
    plant_pot_t pot;
    plant_env_t env;
    plant_pot_sow(&pot, PLANT_CROP_BASIL, PLANT_SOIL_NORMAL);
    for (uint32_t hour = 0; hour < 24U * 12U; hour++) {
        env.day = hour / 24U + 1U;
        env.hour = (uint8_t)(hour % 24U);
        env.temp_c = plant_ambient_temp(env.day, env.hour);
        env.shade = 0;
        env.lamp_on = 0;
        (void)plant_pot_hour(&pot, &env);   /* 从不浇水 */
    }
    printf("  drought: moisture=%u health=%.2f growth=%.1f stage=%s\n",
           pot.moisture, pot.health, pot.growth, plant_pot_stage_name(&pot));
    CHECK(pot.moisture < 100, "12 days without water should dry out, got %u", pot.moisture);
    CHECK(pot.health < 0.9f, "drought should cost health, got %.2f", pot.health);
    CHECK(pot.growth < 84.0f, "drought should not reach harvest, got %.1f", pot.growth);
}

static void test_overwatering_penalty(void)
{
    plant_pot_t pot;
    plant_env_t env;
    uint16_t peak_wet = 0;
    plant_pot_sow(&pot, PLANT_CROP_BASIL, PLANT_SOIL_NORMAL);
    for (uint32_t hour = 0; hour < 24U * 10U; hour++) {
        env.day = hour / 24U + 1U;
        env.hour = (uint8_t)(hour % 24U);
        env.temp_c = plant_ambient_temp(env.day, env.hour);
        env.shade = 0;
        env.lamp_on = 0;
        (void)plant_pot_water(&pot, 220);   /* 每小时都浇 */
        (void)plant_pot_hour(&pot, &env);
        if (pot.wet_hours > peak_wet) {
            peak_wet = pot.wet_hours;
        }
    }
    printf("  overwater: wet_hours peak=%u moisture=%u health=%.2f\n",
           peak_wet, pot.moisture, pot.health);
    CHECK(peak_wet > 0, "continuous watering must trigger wet hours");
    CHECK(pot.health < 0.95f, "overwatering should cost health, got %.2f", pot.health);
}

static void test_light_starved_growth(void)
{
    plant_pot_t pot_shade, pot_sun;
    plant_env_t env;
    plant_pot_sow(&pot_shade, PLANT_CROP_BASIL, PLANT_SOIL_NORMAL);
    plant_pot_sow(&pot_sun, PLANT_CROP_BASIL, PLANT_SOIL_NORMAL);
    for (uint32_t hour = 0; hour < 24U * 8U; hour++) {
        env.day = hour / 24U + 1U;
        env.hour = (uint8_t)(hour % 24U);
        env.temp_c = plant_ambient_temp(env.day, env.hour);
        env.shade = 1;
        env.lamp_on = 0;
        if (pot_shade.moisture < 500U) (void)plant_pot_water(&pot_shade, 220);
        (void)plant_pot_hour(&pot_shade, &env);

        env.shade = 0;
        if (pot_sun.moisture < 500U) (void)plant_pot_water(&pot_sun, 220);
        (void)plant_pot_hour(&pot_sun, &env);
    }
    printf("  shade growth=%.1f sun growth=%.1f\n", pot_shade.growth, pot_sun.growth);
    CHECK(pot_sun.growth > pot_shade.growth * 1.3f,
          "sun should grow much faster: %.1f vs %.1f", pot_sun.growth, pot_shade.growth);
}

static void test_lettuce_bolts_in_heat(void)
{
    plant_pot_t pot;
    plant_env_t env;
    int bolted_at = -1;
    plant_pot_sow(&pot, PLANT_CROP_LETTUCE, PLANT_SOIL_NORMAL);
    for (uint32_t hour = 0; hour < 24U * 10U; hour++) {
        env.day = hour / 24U + 1U;
        env.hour = (uint8_t)(hour % 24U);
        env.temp_c = 36;    /* 持续高温 */
        env.shade = 0;
        env.lamp_on = 1;
        if (pot.moisture < 550U) (void)plant_pot_water(&pot, 220);
        (void)plant_pot_hour(&pot, &env);
        if (pot.bolted && bolted_at < 0) {
            bolted_at = (int)(hour / 24U + 1U);
        }
    }
    printf("  lettuce bolted on day %d quality=%u\n", bolted_at, plant_pot_quality(&pot));
    CHECK(bolted_at > 0, "sustained heat must bolt lettuce");
    CHECK(plant_pot_quality(&pot) < 70, "bolted lettuce quality should drop");
}

static void test_determinism(void)
{
    world_ctx_t a, b;
    world_new_game(&a, 12345u);
    world_new_game(&b, 12345u);
    for (int i = 0; i < 200; i++) {
        world_sow(&a, 0, PLANT_CROP_BASIL);
        world_sow(&b, 0, PLANT_CROP_BASIL);
        world_water(&a, 0, 220);
        world_water(&b, 0, 220);
        world_advance_hours(&a, 1);
        world_advance_hours(&b, 1);
        if (a.world.pots[0].crop == PLANT_CROP_NONE) break;
    }
    CHECK(memcmp(&a.world, &b.world, sizeof(world_t)) == 0,
          "same seed + same inputs must produce identical world");
}

static void test_economy_loop(void)
{
    world_ctx_t ctx;
    uint32_t coins_before;
    world_new_game(&ctx, 999u);
    CHECK(ctx.world.coins == 8, "start with 8 coins, got %u", ctx.world.coins);
    CHECK(ctx.world.seeds[PLANT_CROP_BASIL] == 1, "start with one basil seed");

    CHECK(world_sow(&ctx, 0, PLANT_CROP_BASIL) == 0, "sowing basil should work");
    CHECK(world_sow(&ctx, 0, PLANT_CROP_BASIL) != 0, "cannot sow into occupied pot");

    /* 买到第二个盆位需要 6 金币，开局只有 8，先攒钱。 */
    CHECK(world_buy_pot(&ctx) == 0, "second pot costs 6, affordable at start");
    CHECK(ctx.world.coins == 2, "coins after buying pot should be 2, got %u",
          ctx.world.coins);

    /* 跑够天数等罗勒成熟。 */
    for (int hour = 0; hour < 24 * 12; hour++) {
        for (uint8_t p = 0; p < ctx.world.pot_slots; p++) {
            if (ctx.world.pots[p].crop != PLANT_CROP_NONE &&
                ctx.world.pots[p].moisture < 500U) {
                (void)world_water(&ctx, p, 220);
            }
        }
        world_advance_hours(&ctx, 1);
    }
    CHECK(plant_pot_harvestable(&ctx.world.pots[0]), "basil should be harvestable");

    {
        uint16_t got = world_harvest(&ctx, 0);
        printf("  harvested %u units, inventory=%u\n", got, ctx.world.inventory[0].units);
        CHECK(got > 0, "harvest should yield units");
        coins_before = ctx.world.coins;
        {
            uint32_t earned = world_sell_all(&ctx);
            CHECK(earned > 0, "selling should earn coins");
            CHECK(ctx.world.coins == coins_before + earned, "coins must increase by sale");
        }
    }
}

static void test_life_sim_stability(void)
{
    float sum_a = 0.0f, sum_b = 0.0f;
    float first_b = 0.0f, later_b = 0.0f;
    life_sim_t *sim;
    CHECK(life_init() == 0, "life_init must succeed");
    sim = life_handle();
    CHECK(life_resize(sim, 256) == 0, "256 grid must be accepted");
    CHECK(life_poisoned(sim) == 0, "fresh field must be finite");
    life_seed_field(sim, 4242u);
    life_totals(sim, &sum_a, &sum_b);
    printf("  initial sum_a=%.1f sum_b=%.1f\n", sum_a, sum_b);
    first_b = sum_b;
    life_step(sim, 40, 800, 600);
    life_totals(sim, &sum_a, &sum_b);
    later_b = sum_b;
    printf("  after 40 steps sum_a=%.1f sum_b=%.1f steps=%u\n",
           sum_a, sum_b, sim->step_count);
    CHECK(life_poisoned(sim) == 0, "Gray-Scott must not produce NaN/Inf");
    CHECK(sum_b > 0.0f, "pattern B must survive, sum_b=%.2f", sum_b);
    CHECK(later_b != first_b, "pattern must evolve");
    life_render(sim, 800);
    CHECK(sim->raster[3] == 255, "raster alpha must be opaque");
    life_shutdown();
}

static void test_life_backends_agree(void)
{
    float sa = 0.0f, sb = 0.0f, fa = 0.0f, fb = 0.0f;
    life_sim_t *sim;
    life_init();
    sim = life_handle();
    life_resize(sim, 128);
    sim->backend = LIFE_BACKEND_SCALAR;
    life_seed_field(sim, 777u);
    life_step(sim, 20, 1000, 500);
    life_totals(sim, &sa, &sb);

    sim->backend = LIFE_BACKEND_FIXED;
    life_seed_field(sim, 777u);
    life_step(sim, 20, 1000, 500);
    life_totals(sim, &fa, &fb);

    printf("  scalar sum_b=%.2f fixed sum_b=%.2f diff=%.4f\n",
           sb, fb, (sb > 0.0f) ? fabsf(fb - sb) / sb : 0.0f);
    CHECK(fabsf(fb - sb) / (sb > 0.01f ? sb : 1.0f) < 0.25f,
          "fixed backend should track scalar within 25 pct");
    CHECK(life_poisoned(sim) == 0, "fixed backend must stay finite");
    life_shutdown();
}

int main(void)
{
    printf("== plant_sim ==\n");
    test_daylight_curve();
    printf("== growth trajectories ==\n");
    test_basil_reaches_harvest_in_7_to_9_days();
    test_tomato_green_to_ripe();
    test_drought_kills_or_stunts();
    test_overwatering_penalty();
    test_light_starved_growth();
    test_lettuce_bolts_in_heat();
    printf("== world ==\n");
    test_determinism();
    test_economy_loop();
    printf("== life_sim ==\n");
    test_life_sim_stability();
    test_life_backends_agree();

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
