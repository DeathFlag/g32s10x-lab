/**
 * @file plant_sim.c
 * @brief 逐小时植物/土壤模型实现。可移植 C99，无 SDK 依赖。
 */
#include "plant_sim.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* 作物数据表                                                                */
/* ------------------------------------------------------------------------- */

/*
 * 罗勒（上手品种）：喜光、适合湿润且排水良好的土，可逐次采叶。
 * 阶段累计 12 / 36 / 60 / 84 有效小时对应 出苗 / 真叶 / 成株 / 可采叶。
 * 好条件下 7-9 个游戏日（168-216 小时）进入可采叶：昼夜曲线下每游戏日约
 * 12 个有效小时，84 / 12 = 7 天，符合设计。
 */
enum { LETTUCE_BOLT_HOURS = 36, LETTUCE_BOLT_ONSET = 20 };

static const plant_crop_def_t s_crops[] = {
    {
        .id = "basil", .name = "甜罗勒",
        .stage_names = { "空", "播种", "出苗", "真叶", "成株", "可采叶" },
        .stage_hours = { 0.0f, 0.0f, 12.0f, 36.0f, 60.0f, 84.0f },
        .stage_count = 6,
        .harvest = PLANT_HARVEST_LEAF,
        .comfort_low = 420, .comfort_high = 720,
        .dry_line = 260, .wet_line = 840,
        .temp_low = 6, .temp_high = 28, .heat_line = 32,
        .light_lo = 120, .light_hi = 520,
        .uptake_permille = { 0, 0, 1000, 1800, 2600, 3000 },
        .yield_permille = 140,
        .yield_batch = 3,
        .seed_price = 2, .sell_price = 4
    },
    {
        /* 生菜：周转快，前期任务品种；高温 + 过量补光后提早抽薹。 */
        .id = "lettuce", .name = "生菜",
        .stage_names = { "空", "播种", "出苗", "展叶", "可收头", "可收头" },
        .stage_hours = { 0.0f, 0.0f, 10.0f, 28.0f, 52.0f, 52.0f },
        .stage_count = 5,
        .harvest = PLANT_HARVEST_HEAD,
        .comfort_low = 460, .comfort_high = 740,
        .dry_line = 300, .wet_line = 860,
        .temp_low = 4, .temp_high = 21, .heat_line = 25,
        .light_lo = 100, .light_hi = 460,
        .uptake_permille = { 0, 0, 1100, 2000, 3000, 3000 },
        .yield_permille = 260,
        .yield_batch = 1,
        .seed_price = 2, .sell_price = 5
    },
    {
        /* 矮生樱桃番茄：生长链长，反复干湿波动计入品质。 */
        .id = "tomato", .name = "矮生番茄",
        .stage_names = { "空", "播种", "出苗", "营养生长", "开花", "成熟" },
        .stage_hours = { 0.0f, 0.0f, 14.0f, 48.0f, 92.0f, 124.0f },
        .stage_count = 6,
        .fruit_set_hours = 107.0f,
        .harvest = PLANT_HARVEST_FRUIT,
        .comfort_low = 480, .comfort_high = 760,
        .dry_line = 320, .wet_line = 880,
        .temp_low = 10, .temp_high = 30, .heat_line = 34,
        .light_lo = 160, .light_hi = 600,
        .uptake_permille = { 0, 0, 1200, 2200, 3000, 3400 },
        .yield_permille = 90,
        .yield_batch = 2,
        .seed_price = 4, .sell_price = 8
    }
};

static const plant_soil_def_t s_soils[] = {
    { .id = "normal",    .name = "普通土", .capacity = 1000, .retention = 720,
      .drainage_permille = 250, .diffusion_permille = 120, .price = 0 },
    { .id = "retentive", .name = "保水土", .capacity = 1000, .retention = 860,
      .drainage_permille = 90,  .diffusion_permille = 60,  .price = 3 },
    { .id = "fast",      .name = "快排土", .capacity = 1000, .retention = 560,
      .drainage_permille = 460, .diffusion_permille = 200, .price = 2 }
};

const plant_crop_def_t *plant_crop_def(uint8_t crop)
{
    if (crop == PLANT_CROP_NONE || crop >= PLANT_CROP_COUNT) {
        return NULL;
    }
    return &s_crops[crop - 1];
}

const plant_soil_def_t *plant_soil_def(uint8_t soil)
{
    if (soil >= PLANT_SOIL_COUNT) {
        return &s_soils[PLANT_SOIL_NORMAL];
    }
    return &s_soils[soil];
}

uint8_t plant_crop_count(void) { return (uint8_t)(sizeof(s_crops) / sizeof(s_crops[0])); }
uint8_t plant_soil_count(void) { return (uint8_t)(sizeof(s_soils) / sizeof(s_soils[0])); }

/* ------------------------------------------------------------------------- */
/* 环境曲线                                                                  */
/* ------------------------------------------------------------------------- */

/*
 * 初始晴天 06:00-18:00 分段曲线，峰值在 12:00-13:00。
 * 返回千分比；夜间为 0，补光会在此基础上叠加。
 */
uint16_t plant_daylight_permille(uint8_t hour)
{
    static const uint16_t curve[24] = {
        0, 0, 0, 0, 0, 0,          /* 00-05 夜 */
        60, 180, 340, 520, 680, 820, /* 06-11 上升 */
        900, 880, 780, 640, 480, 320, /* 12-17 下降 */
        180, 80, 20, 0, 0, 0       /* 18-23 收尾 */
    };
    return curve[hour % 24U];
}

int16_t plant_ambient_temp(uint32_t day, uint8_t hour)
{
    /* 日均 22C 左右，日夜摆幅 7C，按日做极缓慢漂移，便于做温度告警回归。 */
    static const int16_t curve[24] = {
        17, 16, 16, 15, 15, 16,
        18, 20, 22, 25, 27, 29,
        30, 30, 29, 27, 25, 23,
        21, 20, 19, 18, 18, 17
    };
    int16_t base = curve[hour % 24U];
    int16_t drift = (int16_t)((day % 5U) - 2);   /* -2..+2 */
    return (int16_t)(base + drift * 2);
}

uint16_t plant_light_permille(const plant_env_t *env, uint8_t crop)
{
    uint16_t raw = plant_daylight_permille(env->hour);
    if (env->lamp_on) {
        raw = (uint16_t)(raw + 320U);
    }
    if (env->shade) {
        raw = (uint16_t)((raw * 380U) / 1000U);
    }
    if (raw > 1000U) {
        raw = 1000U;
    }
    (void)crop;
    return raw;
}

/* ------------------------------------------------------------------------- */
/* 分段线性辅助                                                              */
/* ------------------------------------------------------------------------- */

/** 把 x 从 [lo, hi] 映射到 [0, 1000]，两端截断。 */
static uint16_t ramp_permille(int32_t x, int32_t lo, int32_t hi)
{
    if (hi <= lo) {
        return 0;
    }
    if (x <= lo) {
        return 0;
    }
    if (x >= hi) {
        return 1000;
    }
    return (uint16_t)(((x - lo) * 1000) / (hi - lo));
}

/** 水分的钟形舒适度：低于 dry_line 与高于 wet_line 都衰减。 */
static uint16_t moisture_comfort(const plant_crop_def_t *def, uint16_t moisture)
{
    if (moisture < def->dry_line) {
        uint16_t dead = (def->dry_line > 0U)
                            ? (uint16_t)((def->dry_line - moisture) * 1000U / def->dry_line)
                            : 1000U;
        return (dead >= 1000U) ? 0U : (uint16_t)(1000U - dead);
    }
    if (moisture < def->comfort_low) {
        return (uint16_t)(300U + ramp_permille(moisture, def->dry_line, def->comfort_low) * 700U / 1000U);
    }
    if (moisture <= def->comfort_high) {
        return 1000U;
    }
    if (moisture < def->wet_line) {
        return (uint16_t)(900U - ramp_permille(moisture, def->comfort_high, def->wet_line) * 400U / 1000U);
    }
    /* 超过湿线：急速衰减到 250，长期停留会淹没根系。 */
    uint32_t over = (uint32_t)moisture - def->wet_line;
    uint32_t span = (uint32_t)PLANT_MOISTURE_MAX - def->wet_line;
    if (span == 0U) {
        return 250U;
    }
    if (over >= span) {
        return 250U;
    }
    return (uint16_t)(500U - (over * 250U) / span);
}

static uint16_t temp_comfort(const plant_crop_def_t *def, int16_t temp)
{
    if (temp < def->temp_low) {
        int32_t deficit = (int32_t)def->temp_low - temp;
        return (deficit >= 20) ? 0U : (uint16_t)(1000U - (uint32_t)deficit * 50U);
    }
    if (temp > def->temp_high) {
        int32_t excess = (int32_t)temp - def->temp_high;
        return (excess >= 20) ? 0U : (uint16_t)(1000U - (uint32_t)excess * 50U);
    }
    return 1000U;
}

/* ------------------------------------------------------------------------- */
/* 花盆生命周期                                                              */
/* ------------------------------------------------------------------------- */

void plant_pot_clear(plant_pot_t *pot, uint8_t soil)
{
    memset(pot, 0, sizeof(*pot));
    pot->soil = (soil < PLANT_SOIL_COUNT) ? soil : PLANT_SOIL_NORMAL;
    pot->health = 1.0f;
}

void plant_pot_sow(plant_pot_t *pot, uint8_t crop, uint8_t soil)
{
    plant_pot_clear(pot, soil);
    if (crop == PLANT_CROP_NONE || crop >= PLANT_CROP_COUNT) {
        return;
    }
    pot->crop = crop;
    pot->alive = 1;
    /* 初始根区水分 550，播种阶段（stage 1，索引 1）开始累计。 */
    pot->moisture = 550;
    pot->stage = 1;
    pot->quality_sum = 0.0f;
    pot->quality_weight = 0.0f;
}

uint16_t plant_pot_water(plant_pot_t *pot, uint16_t amount)
{
    const plant_soil_def_t *soil = plant_soil_def(pot->soil);
    uint32_t target = (uint32_t)pot->moisture + amount;
    if (target > soil->capacity) {
        target = soil->capacity;
    }
    if (target > PLANT_MOISTURE_MAX) {
        target = PLANT_MOISTURE_MAX;
    }
    {
        uint16_t applied = (uint16_t)(target - pot->moisture);
        pot->moisture = (uint16_t)target;
        /* 收获前一刻集中浇水不能拿到全部收益。 */
        if (plant_pot_harvestable(pot) && pot->late_water < 100U) {
            pot->late_water = (uint16_t)(pot->late_water + 40U);
            if (pot->late_water > 100U) {
                pot->late_water = 100U;
            }
        }
        return applied;
    }
}

uint8_t plant_pot_visible_stage(const plant_pot_t *pot)
{
    if(pot->crop!=PLANT_CROP_TOMATO)return pot->stage;
    /* Slot 5 historically stored ripe tomatoes. Derive the intervening
     * green-fruit stage from saved growth while keeping rollback format intact. */
    if(pot->stage==5U)return PLANT_TOMATO_RIPE_PHASE;
    if(pot->stage==PLANT_TOMATO_FLOWER_PHASE &&
       pot->growth>=plant_crop_def(pot->crop)->fruit_set_hours)return PLANT_TOMATO_GREEN_FRUIT_PHASE;
    return pot->stage;
}

const char *plant_pot_stage_name(const plant_pot_t *pot)
{
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    if (def == NULL || pot->stage >= def->stage_count) {
        return "--";
    }
    if(pot->crop==PLANT_CROP_TOMATO && plant_pot_visible_stage(pot)==PLANT_TOMATO_GREEN_FRUIT_PHASE)return "结果";
    return def->stage_names[pot->stage];
}

int plant_pot_harvestable(const plant_pot_t *pot)
{
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    if (def == NULL || !pot->alive) {
        return 0;
    }
    /* 最后一个阶段就是可收获阶段；生菜最后一阶段只有 4，番茄是 5。 */
    return (pot->stage + 1U >= def->stage_count) ? 1 : 0;
}

int plant_pot_dead(const plant_pot_t *pot)
{
    return (!pot->alive || pot->health <= 0.01f) ? 1 : 0;
}

uint8_t plant_pot_quality(const plant_pot_t *pot)
{
    float score;
    if (!pot->alive || plant_pot_dead(pot)) {
        return 0;
    }
    if (pot->quality_weight <= 0.01f) {
        return (uint8_t)(pot->health * 100.0f);
    }
    /* 加权平均健康 0..1，减去累计胁迫的折扣，再扣掉收获前的集中浇水。 */
    score = pot->quality_sum / pot->quality_weight;
    score -= (pot->stress_total / 400.0f);
    if (score < 0.0f) {
        score = 0.0f;
    }
    score *= (1.0f - (float)pot->late_water / 250.0f);
    if (pot->bolted) {
        score *= 0.6f;
    }
    if (score > 1.0f) {
        score = 1.0f;
    }
    return (uint8_t)(score * 100.0f + 0.5f);
}

const char *plant_pot_problem(const plant_pot_t *pot, const plant_env_t *env)
{
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    uint16_t light;
    if (def == NULL || !pot->alive) {
        return NULL;
    }
    if (pot->bolted) {
        return "高温导致抽薹，品质受损";
    }
    if (pot->moisture >= def->wet_line) {
        return "根区过湿，长期积水会烂根";
    }
    if (pot->moisture < def->dry_line) {
        return "缺水，叶片开始下垂";
    }
    if (pot->moisture < def->comfort_low) {
        return "水分偏低，生长变慢";
    }
    if (pot->moisture > def->comfort_high) {
        return "水分偏高，注意排水";
    }
    if (env != NULL) {
        light = plant_light_permille(env, pot->crop);
        if (light < def->light_lo && pot->stage >= 2) {
            return "光照不足，考虑补光或移出遮阴";
        }
        if (env->temp_c > def->heat_line) {
            return "温度偏高，注意通风";
        }
        if (env->temp_c < def->temp_low) {
            return "温度偏低，生长停滞";
        }
    }
    if (plant_pot_harvestable(pot) && pot->harvest_units >= def->yield_batch) {
        return "已可收获";
    }
    return NULL;
}

static float canopy_stage_fraction(const plant_pot_t *pot,const plant_crop_def_t *crop)
{
    const float lo=crop->stage_hours[pot->stage];
    const float hi=crop->stage_hours[pot->stage+1U];
    if(hi<=lo)return 0.0f;
    const float fraction=(pot->growth-lo)/(hi-lo);
    return fraction<0.0f?0.0f:fraction>1.0f?1.0f:fraction;
}

uint8_t plant_pot_canopy(const plant_pot_t *pot)
{
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    uint8_t base;
    if (def == NULL || !pot->alive) {
        return 0;
    }
    if (def->stage_count <= 1U) {
        return 0;
    }
    /* 基线按阶段线性，阶段内部再按累计小时细调，最多到 100。 */
    base = (uint8_t)(((uint32_t)pot->stage * 100U) / (uint32_t)(def->stage_count - 1U));
    if (pot->stage > 0 && pot->stage < def->stage_count - 1) {
        const float frac = canopy_stage_fraction(pot, def);
        base = (uint8_t)(base + (int)(frac * (100.0f / (float)(def->stage_count - 1U)) + 0.5f));
    }
    if (base > 100U) {
        base = 100U;
    }
    return base;
}

float plant_pot_render_canopy(const plant_pot_t *pot)
{
    const plant_crop_def_t *crop=plant_crop_def(pot->crop);
    if(!pot->alive || !crop || crop->stage_count<=1U || !pot->stage)return 0.0f;
    const unsigned last=crop->stage_count-1U;
    if(pot->stage>=last)return 100.0f;
    return (pot->stage+canopy_stage_fraction(pot,crop))*(100.0f/last);
}

float plant_render_emergence(uint8_t crop_id,float canopy)
{
    const plant_crop_def_t *crop=plant_crop_def(crop_id);
    if(!crop || crop->stage_count<=1U)return 0.0f;
    const float stage_span=100.0f/(crop->stage_count-1U);
    /* The shoot breaks the soil before the seedling threshold and keeps extending after it. */
    const float progress=(canopy-1.25f*stage_span)/stage_span;
    return progress<0.0f?0.0f:progress>1.0f?1.0f:progress;
}

float plant_render_fruit_progress(const plant_pot_t *pot)
{
    if (pot->crop != PLANT_CROP_TOMATO || !pot->alive) return 0.0f;
    return pot->harvest_total + pot->harvest_units + pot->yield_frac * 0.001f;
}

float plant_render_bolt_progress(const plant_pot_t *pot)
{
    if (pot->crop != PLANT_CROP_LETTUCE || !pot->alive) return 0.0f;
    if (pot->bolted || pot->heat_hours >= LETTUCE_BOLT_HOURS) return 1.0f;
    if (pot->heat_hours <= LETTUCE_BOLT_ONSET) return 0.0f;
    return (pot->heat_hours - LETTUCE_BOLT_ONSET) / (float)(LETTUCE_BOLT_HOURS - LETTUCE_BOLT_ONSET);
}

unsigned plant_trait_vigor_permille(uint32_t traits_seed)
{
    if (!traits_seed) return 1000U;
    /* Sum two uniform samples so most siblings cluster near the cultivar mean. */
    const int sample = (int)((traits_seed & 255U) + ((traits_seed >> 8) & 255U)) - 255;
    return (unsigned)(1000 + sample * 140 / 255);
}

static unsigned trait_from_byte(uint32_t seed,unsigned shift,int spread)
{
    if (!seed) return 1000U;
    const int sample = (int)((seed >> shift) & 255U);
    return (unsigned)(1000 + (sample * 2 - 255) * spread / 255);
}

unsigned plant_trait_resilience_permille(uint32_t traits_seed)
{
    return trait_from_byte(traits_seed, 16U, 140);
}

unsigned plant_trait_yield_permille(uint32_t traits_seed)
{
    return trait_from_byte(traits_seed, 24U, 180);
}

uint8_t plant_pot_droop(const plant_pot_t *pot)
{
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    uint32_t deficit;
    if (def == NULL || !pot->alive || pot->moisture >= def->comfort_low) {
        return 0;
    }
    deficit = (uint32_t)def->comfort_low - pot->moisture;
    deficit = (deficit * 100U) / (def->comfort_low > 0U ? def->comfort_low : 1U);
    return (uint8_t)((deficit > 100U) ? 100U : deficit);
}

/* ------------------------------------------------------------------------- */
/* 逐小时推进                                                                */
/* ------------------------------------------------------------------------- */

plant_hour_t plant_pot_hour_with_traits(plant_pot_t *pot, const plant_env_t *env,
                                       plant_soil_field_t *field, unsigned drainage_bonus,
                                       uint32_t traits_seed)
{
    plant_hour_t out;
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    const plant_soil_def_t *soil = plant_soil_def(pot->soil);

    memset(&out, 0, sizeof(out));
    out.moisture_before = pot->moisture;
    out.stage_before = plant_pot_visible_stage(pot);

    const int growing = def != NULL && pot->alive;
    if (!growing && !field) {
        out.moisture_after = pot->moisture;
        out.stage_after = plant_pot_visible_stage(pot);
        return out;
    }

    /* 1. 光照 */
    out.light_permille = plant_light_permille(env, pot->crop);

    /* 2. 蒸发：基础 2 + 光照项 0..6 */
    {
        uint32_t evap = 2U + ((uint32_t)out.light_permille * 6U) / 1000U;
        out.evaporation = (uint16_t)evap;
    }

    /* 3. 植株耗水：出苗后按阶段系数，随光照缩放 */
    {
        uint32_t uptake_permille = growing ? def->uptake_permille[pot->stage] : 0;
        uint32_t uptake = (uptake_permille * (600U + (uint32_t)out.light_permille)) / 1000000U;
        if (uptake > 0U && pot->moisture == 0U) {
            uptake = 0U;
        }
        out.uptake = (uint16_t)uptake;
    }

    if (field) {
        unsigned extent = plant_pot_canopy(pot);
        unsigned drainage = soil->drainage_permille + drainage_bonus;
        plant_soil_hour_t water = plant_soil_advance(field, extent, out.evaporation,
            out.uptake, soil->retention, soil->diffusion_permille,
            (uint16_t)drainage, soil->capacity);
        out.evaporation = water.evaporation;
        out.uptake = water.uptake;
        out.drainage = water.drainage;
        pot->moisture = plant_soil_root_moisture(field, extent);
    } else {
        if (pot->moisture > soil->retention) {
            uint32_t excess = (uint32_t)pot->moisture - soil->retention;
            out.drainage = (uint16_t)(excess * soil->drainage_permille / 1000U);
        }
        int moisture = (int)pot->moisture - out.evaporation - out.uptake - out.drainage;
        pot->moisture = (uint16_t)(moisture > 0 ? moisture : 0);
    }
    out.moisture_after = pot->moisture;
    if (!growing) {
        out.stage_after = out.stage_before;
        return out;
    }

    /* 6. 生长系数：水分 × 光照 × 温度 三者取几何式最小值加权 */
    {
        uint16_t mf = moisture_comfort(def, pot->moisture);
        uint16_t lf = ramp_permille(out.light_permille, def->light_lo, def->light_hi);
        uint16_t tf = temp_comfort(def, env->temp_c);
        uint32_t grow = ((uint32_t)mf * (uint32_t)lf) / 1000U;
        grow = (grow * (uint32_t)tf) / 1000U;
        /* 出苗前光照不参与限制，主要按水分和温度积累发芽进度。 */
        if (pot->stage <= 1) {
            grow = ((uint32_t)mf * (uint32_t)tf) / 1000U;
            if (grow < 60U) {
                grow = 0U;   /* 太干或太冷，发芽进度停住 */
            }
        }
        out.growth_permille = (uint16_t)(grow * plant_trait_vigor_permille(traits_seed) / 1000U);
    }

    /* 7. 累计有效生长，处理阶段跨越 */
    pot->growth += (float)out.growth_permille / 1000.0f;
    while (pot->stage + 1U < def->stage_count &&
           pot->growth >= def->stage_hours[pot->stage + 1U]) {
        pot->stage++;
        pot->dry_hours = 0;
    }
    out.stage_after = plant_pot_visible_stage(pot);

    /* 8. 胁迫与健康 */
    {
        uint16_t stress = 0;
        uint8_t alarm = PLANT_ALARM_NONE;

        if (pot->moisture < def->dry_line) {
            pot->dry_hours++;
            pot->wet_hours = 0;
            alarm |= PLANT_ALARM_DRY;
            stress = (uint16_t)((uint32_t)(def->dry_line - pot->moisture) * 200U / def->dry_line);
            if (pot->dry_hours > 24U) {
                stress = (uint16_t)(stress + pot->dry_hours / 6U);
            }
        } else if (pot->moisture >= def->wet_line) {
            pot->wet_hours++;
            pot->dry_hours = 0;
            alarm |= PLANT_ALARM_WET;
            stress = (uint16_t)(200U + (uint32_t)pot->wet_hours * 2U);
        } else {
            pot->dry_hours = 0;
            pot->wet_hours = 0;
        }

        if (pot->stage >= 2 && out.light_permille < def->light_lo) {
            alarm |= PLANT_ALARM_LOW_LIGHT;
            stress = (uint16_t)(stress + 40U);
        }

        if (env->temp_c > def->heat_line) {
            pot->heat_hours++;
            alarm |= PLANT_ALARM_HEAT;
            stress = (uint16_t)(stress + 60U);
            /* 生菜：持续高温 36 小时触发抽薹。 */
            if (pot->crop == PLANT_CROP_LETTUCE && pot->heat_hours >= LETTUCE_BOLT_HOURS) {
                pot->bolted = 1;
                alarm |= PLANT_ALARM_BOLTED;
            }
        } else {
            if (pot->heat_hours > 0U) {
                pot->heat_hours--;
            }
        }

        if (stress > 255U) {
            stress = 255U;
        }
        out.stress_now = (uint8_t)stress;
        if (stress > 0U) {
            /* 健康损失按胁迫强度与持续时间计，及时补救仍有收益。 */
            float damage = (float)stress / 255.0f;
            if (traits_seed) {
                unsigned sensitivity = 2000U - plant_trait_resilience_permille(traits_seed);
                damage *= sensitivity / 1000.0f;
            }
            pot->health -= damage * 0.012f;
            pot->stress_total += damage;
            if (pot->health < 0.0f) {
                pot->health = 0.0f;
            }
        } else if (out.growth_permille > 400U) {
            /* 条件好转后逐步恢复，恢复速度低于损失速度。 */
            pot->health += 0.006f;
            if (pot->health > 1.0f) {
                pot->health = 1.0f;
            }
        }

        if (pot->health <= 0.0f) {
            pot->alive = 0;
        }
        out.alarm = alarm;
    }

    /* 9. 质量积分（只在有效生长时累计） */
    if (out.growth_permille > 0U) {
        pot->quality_sum += pot->health * ((float)out.growth_permille / 1000.0f);
        pot->quality_weight += (float)out.growth_permille / 1000.0f;
    }

    /* 10. 产量累积：余量存在 yield_frac 里跨小时保留，避免每小时被截断抹掉。 */
    if (plant_pot_harvestable(pot)) {
        const uint32_t yield = (uint32_t)def->yield_permille * plant_trait_yield_permille(traits_seed) / 1000U;
        uint32_t frac = (uint32_t)pot->yield_frac + yield;
        uint32_t whole = frac / 1000U;
        pot->yield_frac = (uint16_t)(frac % 1000U);
        if (whole > 0U) {
            uint32_t units = (uint32_t)pot->harvest_units + whole;
            if (units > PLANT_MAX_UNITS) {
                units = PLANT_MAX_UNITS;
            }
            pot->harvest_units = (uint16_t)units;
        }
        out.alarm |= (pot->harvest_units >= def->yield_batch) ? PLANT_ALARM_UNHARVEST : 0u;
    }

    /* 11. 收获前集中浇水的折扣缓慢消退 */
    if (pot->late_water > 0U && (pot->wet_hours == 0U)) {
        pot->late_water = (uint16_t)(pot->late_water - 1U);
    }

    return out;
}

plant_hour_t plant_pot_hour_with_field(plant_pot_t *pot, const plant_env_t *env,
                                      plant_soil_field_t *field, unsigned drainage_bonus)
{
    return plant_pot_hour_with_traits(pot, env, field, drainage_bonus, 0U);
}

plant_hour_t plant_pot_hour(plant_pot_t *pot, const plant_env_t *env)
{
    return plant_pot_hour_with_field(pot, env, NULL, 0);
}

uint16_t plant_pot_harvest(plant_pot_t *pot)
{
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    uint16_t taken;
    if (def == NULL || !pot->alive || !plant_pot_harvestable(pot)) {
        return 0;
    }
    taken = pot->harvest_units;
    if (taken > def->yield_batch) {
        taken = def->yield_batch;
    }
    if (taken == 0U) {
        return 0;
    }
    pot->harvest_units = (uint16_t)(pot->harvest_units - taken);
    pot->harvest_total = (uint16_t)(pot->harvest_total + taken);
    if (def->harvest == PLANT_HARVEST_HEAD) {
        /* 整株收获：盆位清空，但保留基质与水分。 */
        uint8_t soil = pot->soil;
        uint16_t moisture = pot->moisture;
        plant_pot_clear(pot, soil);
        pot->moisture = moisture;
    }
    return taken;
}
