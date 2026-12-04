/**
 * @file world.c
 * @brief 经营世界实现。逐小时更新函数是唯一的时钟推进入口。
 */
#include "world.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

_Static_assert(offsetof(world_t, soil_field) == WORLD_LEGACY_BYTES, "v1 save layout");

/* ------------------------------------------------------------------------- */
/* 内部工具                                                                  */
/* ------------------------------------------------------------------------- */

static void push_event(world_ctx_t *ctx, world_event_kind_t kind, uint8_t pot,
                       uint8_t crop, uint16_t amount, uint8_t quality,
                       const char *text)
{
    world_event_t *ev;
    if (ctx->ev_count >= WORLD_EVENT_QUEUE) {
        /* 队满时挤掉最旧的一条，保证 UI 永远拿得到最新事件。 */
        ctx->ev_head = (uint8_t)((ctx->ev_head + 1U) % WORLD_EVENT_QUEUE);
        ctx->ev_count--;
    }
    ev = &ctx->events[(ctx->ev_head + ctx->ev_count) % WORLD_EVENT_QUEUE];
    memset(ev, 0, sizeof(*ev));
    ev->kind = kind;
    ev->pot = pot;
    ev->crop = crop;
    ev->amount = amount;
    ev->quality = quality;
    if (text != NULL) {
        strncpy(ev->text, text, sizeof(ev->text) - 1U);
    }
    ctx->ev_count++;
}

int world_poll_event(world_ctx_t *ctx, world_event_t *out)
{
    if (ctx->ev_count == 0U) {
        return 0;
    }
    *out = ctx->events[ctx->ev_head];
    ctx->ev_head = (uint8_t)((ctx->ev_head + 1U) % WORLD_EVENT_QUEUE);
    ctx->ev_count--;
    return 1;
}

uint32_t world_rand(world_t *w)
{
    /* xorshift32：固定种子可重放，不依赖 libc rand 的实现。 */
    uint32_t x = w->rng_state ? w->rng_state : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    w->rng_state = x;
    return x;
}

uint8_t world_ordinal_slot(uint32_t slot)
{
    return (uint8_t)(slot % WORLD_MAX_POTS);
}

uint16_t world_unit_price(uint8_t crop, uint8_t quality)
{
    const plant_crop_def_t *def = plant_crop_def(crop);
    uint32_t base;
    uint32_t bonus;
    if (def == NULL) {
        return 0;
    }
    base = def->sell_price;
    /* 质量补贴：100 质量再 +50%，0 质量只有 -40%。 */
    bonus = (uint32_t)quality;
    return (uint16_t)((base * (60U + bonus)) / 100U);
}

static void remember_light(world_t *w)
{
    uint8_t bit = (uint8_t)(1U << w->active_pot);
    w->shade_mask = (uint8_t)((w->shade_mask & ~bit) | (w->shade ? bit : 0));
    w->lamp_mask = (uint8_t)((w->lamp_mask & ~bit) | (w->lamp_on ? bit : 0));
}

int world_select_pot(world_ctx_t *ctx, uint8_t pot)
{
    world_t *w = &ctx->world;
    if (pot >= w->pot_slots) return -1;
    remember_light(w);
    w->active_pot = pot;
    w->shade = (uint8_t)((w->shade_mask >> pot) & 1U);
    w->lamp_on = (uint8_t)((w->lamp_mask >> pot) & 1U);
    w->serial++;
    return 0;
}

void world_env_for(const world_t *w, uint8_t pot, plant_env_t *out)
{
    memset(out, 0, sizeof(*out));
    out->day = w->day;
    out->hour = w->hour;
    out->shade = pot == w->active_pot ? w->shade : (uint8_t)((w->shade_mask >> pot) & 1U);
    out->lamp_on = pot == w->active_pot ? w->lamp_on : (uint8_t)((w->lamp_mask >> pot) & 1U);
    out->temp_c = (int16_t)(plant_ambient_temp(w->day, w->hour) + (out->lamp_on ? 2 : 0)
                             - (out->shade && plant_daylight_permille(w->hour) >= 340U ? 2 : 0));
}

void world_env(const world_t *w, plant_env_t *out)
{
    world_env_for(w, w->active_pot, out);
}

/* 生成一条保证有解的订单：品种与数量取玩家当前能产出的范围。 */
static void make_order(world_t *w, uint8_t index)
{
    world_order_t *order = &w->orders[index];
    uint32_t roll = world_rand(w);
    uint8_t available[PLANT_CROP_COUNT - 1U];
    unsigned count = 0;
    int free_pot = w->pot_slots < WORLD_MAX_POTS && w->coins >= world_pot_price(w);
    for (unsigned pot = 0; pot < w->pot_slots; pot++) {
        if (!w->pots[pot].alive) free_pot = 1;
    }
    for (uint8_t crop = PLANT_CROP_BASIL; crop < PLANT_CROP_COUNT; crop++) {
        int possible = free_pot && (w->seeds[crop] || w->coins >= plant_crop_def(crop)->seed_price);
        for (unsigned pot = 0; pot < w->pot_slots; pot++)
            if (w->pots[pot].alive && w->pots[pot].crop == crop) possible = 1;
        for (unsigned item = 0; item < WORLD_MAX_INVENTORY; item++)
            if (w->inventory[item].crop == crop && w->inventory[item].units) possible = 1;
        if (possible) available[count++] = crop;
    }
    uint8_t crop = count ? available[roll % count] : PLANT_CROP_BASIL;
    const plant_crop_def_t *def = plant_crop_def(crop);
    uint8_t min_q = (uint8_t)((roll >> 4) % 2U ? 55U : 0U);
    uint16_t units = (uint16_t)(1U + ((roll >> 8) % def->yield_batch));
    for (unsigned item = 0; item < WORLD_MAX_INVENTORY; item++) {
        if (w->inventory[item].crop != crop || !w->inventory[item].units) continue;
        if (min_q > w->inventory[item].quality) min_q = w->inventory[item].quality;
        if (units > w->inventory[item].units) units = w->inventory[item].units;
    }

    memset(order, 0, sizeof(*order));
    order->active = 1;
    order->crop = crop;
    order->min_quality = min_q;
    order->units = units;
    order->reward = (uint16_t)(2U + units);
    uint32_t duration = 5U + (uint32_t)def->stage_hours[def->stage_count - 1U] / 6U;
    order->deadline_day = UINT32_MAX - w->day > duration ? w->day + duration : UINT32_MAX;
}

void world_new_game(world_ctx_t *ctx, uint32_t seed)
{
    world_t *w = &ctx->world;
    memset(ctx, 0, sizeof(*ctx));

    w->version = WORLD_VERSION;
    w->seed = seed ? seed : 0x20261124u;
    w->rng_state = w->seed;
    w->day = 1;
    w->hour = 6;
    w->paused = 1;
    w->auto_advance = 0;
    w->speed = 1;
    w->coins = 8;
    w->pot_slots = 1;
    w->active_pot = 0;
    w->lamp_cost_per_hour = 1;
    w->unlocked_soils = 0x01;    /* 初始只有普通土 */
    w->serial = 1;

    for (uint8_t i = 0; i < WORLD_MAX_POTS; i++) {
        plant_pot_clear(&w->pots[i], PLANT_SOIL_NORMAL);
        w->pots[i].moisture = 550;
        plant_soil_fill(&w->soil_field[i], 550);
    }
    /* 开局给一包罗勒种子。 */
    w->seeds[PLANT_CROP_BASIL] = 1;

    w->order_count = WORLD_MAX_ORDERS;
    for (uint8_t i = 0; i < WORLD_MAX_ORDERS; i++) {
        make_order(w, i);
    }
    push_event(ctx, WORLD_EV_NONE, 0, 0, 0, 0, "新游戏开始");
}

void world_rebuild(world_ctx_t *ctx)
{
    world_t *w = &ctx->world;
    uint8_t count = 0;
    for (uint8_t i = 0; i < WORLD_MAX_INVENTORY; i++) {
        if (w->inventory[i].units > 0U) {
            count++;
        }
    }
    w->inventory_count = count;
    if (w->pot_slots < 1U) {
        w->pot_slots = 1U;
    }
    if (w->pot_slots > WORLD_MAX_POTS) {
        w->pot_slots = WORLD_MAX_POTS;
    }
    if (w->active_pot >= w->pot_slots) {
        w->active_pot = 0;
    }
    if (w->rng_state == 0U) {
        w->rng_state = w->seed ? w->seed : 0x20261124u;
    }
}

int world_validate(const world_t *w)
{
    if (!w->day || w->hour >= 24U || w->pot_slots < 1U || w->pot_slots > WORLD_MAX_POTS ||
        w->active_pot >= w->pot_slots || w->speed < 1U || w->speed > 8U ||
        w->order_count > WORLD_MAX_ORDERS || w->inventory_count > WORLD_MAX_INVENTORY)
        return 0;
    for (unsigned i = 0; i < WORLD_MAX_POTS; i++) {
        const plant_pot_t *pot = &w->pots[i];
        const plant_crop_def_t *crop = plant_crop_def(pot->crop);
        if (pot->crop >= PLANT_CROP_COUNT || pot->soil >= PLANT_SOIL_COUNT ||
            pot->moisture > PLANT_MOISTURE_MAX || !isfinite(pot->health) ||
            pot->health < 0.0f || pot->health > 1.0f || !isfinite(pot->growth) ||
            !isfinite(pot->quality_sum) || !isfinite(pot->quality_weight) ||
            !isfinite(pot->stress_total) || (crop && pot->stage >= crop->stage_count))
            return 0;
        if (w->version == WORLD_VERSION)
            for (unsigned cell = 0; cell < SOIL_FIELD_SIZE; cell++)
                if (w->soil_field[i].cell[cell] > PLANT_MOISTURE_MAX) return 0;
    }
    for (unsigned i = 0; i < WORLD_MAX_INVENTORY; i++)
        if (w->inventory[i].units && (!plant_crop_def(w->inventory[i].crop) ||
                                     w->inventory[i].quality > 100U)) return 0;
    for (unsigned i = 0; i < w->order_count; i++)
        if (w->orders[i].active && (!plant_crop_def(w->orders[i].crop) ||
                                    !w->orders[i].units || w->orders[i].min_quality > 100U)) return 0;
    return 1;
}

void world_upgrade_v1(world_t *w)
{
    for (unsigned i = 0; i < WORLD_MAX_POTS; i++) {
        plant_pot_t *pot = &w->pots[i];
        if (!pot->moisture && pot->crop == PLANT_CROP_NONE) pot->moisture = 550;
        plant_soil_fill(&w->soil_field[i], pot->moisture);
        w->traits_seed[i] = 0U;
    }
    remember_light(w);
    if (!w->lamp_cost_per_hour) w->lamp_cost_per_hour = 1;
    w->version = WORLD_VERSION;
}

/* ------------------------------------------------------------------------- */
/* 时钟推进                                                                  */
/* ------------------------------------------------------------------------- */

static void check_stage_events(world_ctx_t *ctx, uint8_t pot_index,
                               const plant_hour_t *hour)
{
    if (hour->stage_after != hour->stage_before) {
        push_event(ctx, WORLD_EV_STAGE_UP, pot_index, ctx->world.pots[pot_index].crop,
                   0, 0, plant_pot_stage_name(&ctx->world.pots[pot_index]));
    }
}

static void expire_orders(world_ctx_t *ctx)
{
    world_t *w = &ctx->world;
    for (uint8_t i = 0; i < w->order_count; i++) {
        world_order_t *order = &w->orders[i];
        if (order->active && w->day > order->deadline_day) {
            order->active = 0;
            push_event(ctx, WORLD_EV_ORDER_FAIL, 0, order->crop, 0, 0, "订单过期");
            make_order(w, i);
        }
    }
}

int world_advance_hour(world_ctx_t *ctx)
{
    world_t *w = &ctx->world;
    plant_env_t env;
    int moved = 0;

    remember_light(w);
    for (uint8_t i = 0; i < w->pot_slots; i++) {
        world_env_for(w, i, &env);
        if (env.lamp_on) {
            if (w->coins >= w->lamp_cost_per_hour) {
                w->coins -= w->lamp_cost_per_hour;
            } else {
                w->lamp_mask &= (uint8_t)~(1U << i);
                if (i == w->active_pot) w->lamp_on = 0;
                world_env_for(w, i, &env);
                push_event(ctx, WORLD_EV_ALARM, i, w->pots[i].crop, 0, 0, "补光余额不足");
            }
        }
        unsigned bonus = (w->drainage_mask & (1U << i)) ? 160U : 0;
        int was_alive = w->pots[i].alive;
        plant_hour_t hour = plant_pot_hour_with_traits(&w->pots[i], &env, &w->soil_field[i],
                                                       bonus, w->traits_seed[i]);
        if (w->pots[i].crop != PLANT_CROP_NONE) {
            moved++;
            check_stage_events(ctx, i, &hour);
            if (hour.alarm & PLANT_ALARM_BOLTED) {
                push_event(ctx, WORLD_EV_ALARM, i, w->pots[i].crop, 0, 0, "抽薹");
            }
            if ((hour.alarm & PLANT_ALARM_WET) && w->pots[i].wet_hours == 8U)
                push_event(ctx, WORLD_EV_ALARM, i, w->pots[i].crop, 0, 0, "根区积水");
            if (hour.alarm & PLANT_ALARM_DRY) {
                push_event(ctx, WORLD_EV_ALARM, i, w->pots[i].crop, 0, 0, "缺水");
            }
            if (was_alive && plant_pot_dead(&w->pots[i])) {
                push_event(ctx, WORLD_EV_DEAD, i, w->pots[i].crop, 0, 0, "植株死亡");
            }
        }
    }

    world_env(w, &env);
    w->life_mod_light = plant_light_permille(&env, w->pots[w->active_pot].crop);
    w->life_mod_moisture = w->pots[w->active_pot].moisture;

    /* 推进时钟 */
    w->hour++;
    if (w->hour >= 24U) {
        w->hour = 0;
        if (w->day != UINT32_MAX) w->day++;
        expire_orders(ctx);
    }
    w->serial++;
    return moved;
}

int world_advance_hours(world_ctx_t *ctx, uint32_t hours)
{
    for (uint32_t i = 0; i < hours; i++) {
        world_advance_hour(ctx);
    }
    return (int)hours;
}

/* ------------------------------------------------------------------------- */
/* 玩家操作                                                                  */
/* ------------------------------------------------------------------------- */

int world_sow_seeded(world_ctx_t *ctx, uint8_t pot, uint8_t crop, uint32_t traits_seed)
{
    world_t *w = &ctx->world;
    if (pot >= w->pot_slots || crop == PLANT_CROP_NONE || crop >= PLANT_CROP_COUNT) {
        return -1;
    }
    if (w->seeds[crop] == 0U) {
        return -2;
    }
    if (w->pots[pot].crop != PLANT_CROP_NONE) {
        return -3;
    }
    w->seeds[crop]--;
    plant_pot_sow(&w->pots[pot], crop, w->pots[pot].soil);
    w->traits_seed[pot] = traits_seed;
    w->pots[pot].moisture = plant_soil_root_moisture(&w->soil_field[pot], 0);
    push_event(ctx, WORLD_EV_SOW, pot, crop, 0, 0, "播种");
    w->serial++;
    return 0;
}

int world_sow(world_ctx_t *ctx, uint8_t pot, uint8_t crop)
{
    return world_sow_seeded(ctx, pot, crop, 0U);
}

uint16_t world_water_at(world_ctx_t *ctx, uint8_t pot, unsigned column, uint16_t amount)
{
    world_t *w = &ctx->world;
    if (pot >= w->pot_slots) return 0;
    plant_pot_t *p = &w->pots[pot];
    uint16_t applied = plant_soil_water(&w->soil_field[pot], column, amount, plant_soil_def(p->soil)->capacity);
    if (!applied) return 0;
    (void)plant_pot_water(p, applied);
    p->moisture = plant_soil_root_moisture(&w->soil_field[pot], plant_pot_canopy(p));
    if (pot == w->active_pot) w->life_mod_moisture = p->moisture;
    push_event(ctx, WORLD_EV_WATER, pot, p->crop, applied, 0, "浇水");
    w->serial++;
    return applied;
}

uint16_t world_water(world_ctx_t *ctx, uint8_t pot, uint16_t amount)
{
    return world_water_at(ctx, pot, SOIL_FIELD_ALL, amount);
}

int world_clear_pot(world_ctx_t *ctx, uint8_t pot)
{
    world_t *w = &ctx->world;
    if (pot >= w->pot_slots || !w->pots[pot].crop) return -1;
    plant_pot_clear(&w->pots[pot], w->pots[pot].soil);
    w->traits_seed[pot] = 0U;
    w->pots[pot].moisture = plant_soil_root_moisture(&w->soil_field[pot], 0);
    w->serial++;
    return 0;
}

uint16_t world_harvest(world_ctx_t *ctx, uint8_t pot)
{
    world_t *w = &ctx->world;
    uint16_t taken;
    uint8_t quality;
    uint8_t crop;
    world_item_t *slot = NULL;

    if (pot >= w->pot_slots) {
        return 0;
    }
    crop = w->pots[pot].crop;
    quality = plant_pot_quality(&w->pots[pot]);
    const plant_crop_def_t *def = plant_crop_def(crop);
    if (!def || !plant_pot_harvestable(&w->pots[pot])) return 0;
    taken = w->pots[pot].harvest_units;
    if (taken > def->yield_batch) taken = def->yield_batch;
    if (!taken) return 0;
    for (uint8_t i = 0; i < WORLD_MAX_INVENTORY; i++) {
        if (w->inventory[i].crop == crop && w->inventory[i].units > 0U) {
            slot = &w->inventory[i];
            break;
        }
    }
    if (slot == NULL) {
        for (uint8_t i = 0; i < WORLD_MAX_INVENTORY; i++) {
            if (w->inventory[i].units == 0U) {
                slot = &w->inventory[i];

                break;
            }
        }
    }
    if (!slot || taken > UINT16_MAX - slot->units) return 0;
    if (plant_pot_harvest(&w->pots[pot]) != taken) return 0;
    if (!w->pots[pot].crop) w->traits_seed[pot] = 0U;
    unsigned previous = slot->units;
    if (!previous) w->inventory_count++;
    slot->crop = crop;
    slot->units = (uint16_t)(previous + taken);
    slot->quality = (uint8_t)((previous * slot->quality + taken * quality + slot->units / 2U) / slot->units);
    slot->batch_price = world_unit_price(crop, slot->quality);
    unsigned total = (unsigned)w->total_harvested + taken;
    w->total_harvested = (uint16_t)(total > UINT16_MAX ? UINT16_MAX : total);
    push_event(ctx, WORLD_EV_HARVEST, pot, crop, taken, quality, "收获");
    w->serial++;
    return taken;
}

static void credit(world_t *w, uint32_t revenue, unsigned units)
{
    w->coins = revenue > UINT32_MAX - w->coins ? UINT32_MAX : w->coins + revenue;
    unsigned sold = (unsigned)w->total_sold + units;
    w->total_sold = (uint16_t)(sold > UINT16_MAX ? UINT16_MAX : sold);
}

uint32_t world_sell_all(world_ctx_t *ctx)
{
    world_t *w = &ctx->world;
    uint32_t earned = 0;
    for (uint8_t i = 0; i < WORLD_MAX_INVENTORY; i++) {
        if (w->inventory[i].units > 0U) {
            uint32_t price = world_unit_price(w->inventory[i].crop, w->inventory[i].quality);
            uint32_t sale = price * w->inventory[i].units;
            earned += sale;
            credit(w, sale, w->inventory[i].units);
            w->inventory[i].units = 0;
        }
    }
    if (earned > 0U) {
        push_event(ctx, WORLD_EV_SELL, 0, 0, (uint16_t)(earned > 0xFFFFU ? 0xFFFFU : earned),
                   0, "出售");
        w->serial++;
    }
    w->inventory_count = 0;
    return earned;
}

uint32_t world_deliver_order(world_ctx_t *ctx, uint8_t order_index)
{
    world_t *w = &ctx->world;
    if (order_index >= w->order_count) return 0;
    world_order_t *order = &w->orders[order_index];
    if (!order->active || w->day > order->deadline_day) return 0;
    for (uint8_t i = 0; i < WORLD_MAX_INVENTORY; i++) {
        world_item_t *item = &w->inventory[i];
        if (item->crop != order->crop || item->units < order->units || item->quality < order->min_quality)
            continue;
        uint32_t revenue = (uint32_t)world_unit_price(order->crop, item->quality) * order->units + order->reward;
        item->units -= order->units;
        if (!item->units) w->inventory_count--;
        credit(w, revenue, order->units);
        push_event(ctx, WORLD_EV_ORDER_DONE, 0, order->crop, order->units, item->quality, "订单完成");
        make_order(w, order_index);
        w->serial++;
        return revenue;
    }
    return 0;
}

uint16_t world_pot_price(const world_t *w)
{
    return (uint16_t)(6U + (unsigned)(w->pot_slots - 1U) * 4U);
}

int world_buy_seed(world_ctx_t *ctx, uint8_t crop)
{
    world_t *w = &ctx->world;
    const plant_crop_def_t *def = plant_crop_def(crop);
    if (!def || w->seeds[crop] == UINT8_MAX) return -2;
    if (w->coins < def->seed_price) return -1;
    w->coins -= def->seed_price;
    w->seeds[crop]++;
    push_event(ctx, WORLD_EV_PURCHASE, 0, crop, def->seed_price, 0, "购买种子");
    w->serial++;
    return 0;
}

int world_improve_drainage(world_ctx_t *ctx, uint8_t pot)
{
    world_t *w = &ctx->world;
    if (pot >= w->pot_slots || (w->drainage_mask & (1U << pot))) return -2;
    if (w->coins < WORLD_DRAINAGE_PRICE) return -1;
    w->coins -= WORLD_DRAINAGE_PRICE;
    w->drainage_mask |= (uint8_t)(1U << pot);
    push_event(ctx, WORLD_EV_PURCHASE, pot, 0, WORLD_DRAINAGE_PRICE, 0, "改善排水");
    w->serial++;
    return 0;
}

int world_can_rescue(const world_t *w)
{
    if (w->coins >= plant_crop_def(PLANT_CROP_BASIL)->seed_price || w->inventory_count) return 0;
    for (uint8_t pot = 0; pot < w->pot_slots; pot++) if (w->pots[pot].alive) return 0;
    for (uint8_t crop = PLANT_CROP_BASIL; crop < PLANT_CROP_COUNT; crop++) if (w->seeds[crop]) return 0;
    return 1;
}

int world_rescue(world_ctx_t *ctx)
{
    if (!world_can_rescue(&ctx->world)) return -1;
    return world_grant_seed(ctx, PLANT_CROP_BASIL);
}

int world_buy_pot(world_ctx_t *ctx)
{
    world_t *w = &ctx->world;
    uint16_t price = world_pot_price(w);
    if (w->pot_slots >= WORLD_MAX_POTS) {
        return -2;
    }
    if (w->coins < price) {
        return -1;
    }
    w->coins -= price;
    plant_pot_clear(&w->pots[w->pot_slots], PLANT_SOIL_NORMAL);
    w->pots[w->pot_slots].moisture = 550;
    plant_soil_fill(&w->soil_field[w->pot_slots], 550);
    w->pot_slots++;
    push_event(ctx, WORLD_EV_PURCHASE, (uint8_t)(w->pot_slots - 1U), 0,
               (uint16_t)price, 0, "购买盆位");
    w->serial++;
    return 0;
}

int world_buy_soil(world_ctx_t *ctx, uint8_t pot, uint8_t soil)
{
    world_t *w = &ctx->world;
    const plant_soil_def_t *def;
    if (pot >= w->pot_slots || soil >= PLANT_SOIL_COUNT) {
        return -2;
    }
    if (w->pots[pot].soil == soil) return -2;
    def = plant_soil_def(soil);
    if (w->coins < def->price) {
        return -1;
    }
    w->coins -= def->price;
    w->pots[pot].soil = soil;
    w->unlocked_soils |= (uint8_t)(1U << soil);
    push_event(ctx, WORLD_EV_PURCHASE, pot, 0, def->price, 0, "更换基质");
    w->serial++;
    return 0;
}

int world_toggle_lamp(world_ctx_t *ctx)
{
    world_t *w = &ctx->world;
    if (!w->lamp_on) {
        if (w->coins < w->lamp_cost_per_hour) {
            return -1;
        }
        w->lamp_on = 1;
    } else {
        w->lamp_on = 0;
    }
    remember_light(w);
    w->serial++;
    return 0;
}

void world_toggle_shade(world_ctx_t *ctx)
{
    ctx->world.shade = (uint8_t)(ctx->world.shade ? 0 : 1);
    remember_light(&ctx->world);
    ctx->world.serial++;
}

void world_reset(world_ctx_t *ctx)
{
    uint32_t seed = ctx->world.seed;
    world_new_game(ctx, seed);
}

int world_grant_seed(world_ctx_t *ctx, uint8_t crop)
{
    world_t *w = &ctx->world;
    if (crop == PLANT_CROP_NONE || crop >= PLANT_CROP_COUNT || w->seeds[crop] == UINT8_MAX) {
        return -1;
    }
    w->seeds[crop]++;
    w->serial++;
    return 0;
}
