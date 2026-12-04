#include "garden_showcase.h"

#include <math.h>
#include <stddef.h>

#define SHOWCASE_TURN_US 150000000U
#define SHOWCASE_REST_HOURS 30U

static const uint32_t hour_period_us[]={12000000U,3000000U,30000000U};

static uint32_t random_next(garden_showcase_t *show)
{
    uint32_t x=show->rng?show->rng:0x20261125U;
    x^=x<<13;
    x^=x>>17;
    x^=x<<5;
    return show->rng=x;
}

static void sow_next(garden_showcase_t *show)
{
    const unsigned choices=PLANT_CROP_COUNT-1U;
    const unsigned last=show->pot.crop;
    unsigned crop=1U+random_next(show)%(choices-(last!=0U));
    if(last && crop>=last)crop++;
    uint32_t traits_seed=0U;
    if(!show->entropy || show->entropy(&traits_seed) || !traits_seed)traits_seed=random_next(show);
    show->traits_seed=traits_seed;
    show->prior_fruit=show->prior_bolt=0.0f;
    plant_pot_sow(&show->pot,(uint8_t)crop,PLANT_SOIL_NORMAL);
    const plant_crop_def_t *def=plant_crop_def((uint8_t)crop);
    const uint16_t target=(uint16_t)((def->comfort_low+def->comfort_high)/2U);
    plant_soil_fill(&show->soil,target);
    show->pot.moisture=target;
    show->age_us=0;
    show->mature_hours=0;
    show->plants++;
    show->prior_canopy=show->canopy=plant_pot_render_canopy(&show->pot);
}

void garden_showcase_start_seeded(garden_showcase_t *show,uint32_t seed,int (*entropy)(uint32_t *))
{
    const uint8_t speed=show->speed,rotate=show->rotate,pattern=show->pattern;
    *show=(garden_showcase_t){
        .rng=seed,.speed=speed,.rotate=rotate,.pattern=pattern,.entropy=entropy,
        .climate={.day=1,.hour=6,.temp_c=18}
    };
    sow_next(show);
}

void garden_showcase_start(garden_showcase_t *show,uint32_t seed)
{
    garden_showcase_start_seeded(show,seed,NULL);
}

void garden_showcase_hour(garden_showcase_t *show)
{
    const plant_crop_def_t *crop=plant_crop_def(show->pot.crop);
    plant_env_t *env=&show->climate;
    int temp=plant_ambient_temp(env->day,env->hour);
    env->shade=(uint8_t)(temp>crop->temp_high && env->hour>=11 && env->hour<=16);
    if(temp<crop->temp_low+3)temp=crop->temp_low+3;
    if(temp>crop->temp_high-2)temp=crop->temp_high-2;
    env->temp_c=(int16_t)temp;
    const unsigned daylight=plant_daylight_permille(env->hour);
    env->lamp_on=(uint8_t)(env->hour>=7 && env->hour<=18 && daylight<crop->light_lo+180U);

    if(show->pot.moisture<crop->comfort_low+18U){
        const unsigned goal=(crop->comfort_low+crop->comfort_high)/2U;
        plant_soil_water(&show->soil,SOIL_FIELD_ALL,(uint16_t)(goal-show->pot.moisture),1000);
        show->pot.moisture=plant_soil_root_moisture(&show->soil,plant_pot_canopy(&show->pot));
    }
    show->prior_fruit=plant_render_fruit_progress(&show->pot);
    show->prior_bolt=plant_render_bolt_progress(&show->pot);
    (void)plant_pot_hour_with_traits(&show->pot,env,&show->soil,0,show->traits_seed);
    if(++env->hour==24U){env->hour=0;env->day++;}
    show->age_us=0;
    show->prior_canopy=show->canopy;
    show->canopy=plant_pot_render_canopy(&show->pot);
    const int ready=plant_pot_harvestable(&show->pot) &&
        (show->pot.crop!=PLANT_CROP_TOMATO || show->pot.harvest_units>=3);
    if(plant_pot_dead(&show->pot) || (ready && ++show->mature_hours>=SHOWCASE_REST_HOURS))
        sow_next(show);
}

void garden_showcase_set_speed(garden_showcase_t *show,uint8_t speed)
{
    const uint32_t prior=hour_period_us[show->speed];
    const uint32_t next=hour_period_us[speed];
    show->clock_us=(uint32_t)((uint64_t)show->clock_us*next/prior);
    show->age_us=(uint32_t)((uint64_t)show->age_us*next/prior);
    show->speed=speed;
}

void garden_showcase_update(garden_showcase_t *show,uint32_t elapsed_us)
{
    if(show->rotate)
        show->turn_us=(show->turn_us+elapsed_us%SHOWCASE_TURN_US)%SHOWCASE_TURN_US;
    const uint32_t period=hour_period_us[show->speed];
    const uint64_t clock=(uint64_t)show->clock_us+elapsed_us;
    unsigned hours=(unsigned)(clock/period);
    show->clock_us=(uint32_t)(clock%period);
    if(hours>1U)hours=1U; /* Resume a single virtual hour after a suspended scheduler. */
    while(hours--)garden_showcase_hour(show);
    show->age_us=show->clock_us;
}

void garden_showcase_pose(const garden_showcase_t *show,habitat_view_t *pose)
{
    const uint32_t period=hour_period_us[show->speed];
    float t=fminf(1.0f,(float)show->age_us/period);
    t=t*t*(3.0f-2.0f*t);
    const float crown=show->prior_canopy+(show->canopy-show->prior_canopy)*t;
    /* Sub-percent keyframes prevent nearly identical bakes when the turntable rests. */
    const float visible=(float)(unsigned)(crown*8.0f+0.5f)/8.0f;
    const float emergence=plant_render_emergence(show->pot.crop,visible);
    const float fruit=show->prior_fruit+(plant_render_fruit_progress(&show->pot)-show->prior_fruit)*t;
    const float bolt=show->prior_bolt+(plant_render_bolt_progress(&show->pot)-show->prior_bolt)*t;
    const unsigned daylight=plant_daylight_permille(show->climate.hour);
    *pose=(habitat_view_t){
        .plant=show->pot.crop,.stage=plant_pot_visible_stage(&show->pot),
        .bolted=show->pot.bolted,.canopy=visible,.emergence=emergence,
        .traits_seed=show->traits_seed,
        .fruit_picked=show->pot.harvest_total,.fruit_progress=(float)(unsigned)(fruit*16.0f+0.5f)/16.0f,
        .bolt_progress=(float)(unsigned)(bolt*32.0f+0.5f)/32.0f,
        .health=(uint8_t)(show->pot.health*100.0f),
        .droop=plant_pot_droop(&show->pot),
        .fruit=(uint8_t)(show->pot.harvest_units<5?show->pot.harvest_units:5),
        .daylight=(uint8_t)((daylight+100U)/200U*20U),.zoom=105,
        .yaw=-18.0f+(show->turn_us*(360.0f/SHOWCASE_TURN_US))
    };
}
