#include "garden_showcase.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static void test_emergence(uint8_t crop)
{
    garden_showcase_t show={.speed=1};
    unsigned seed=1;
    do {
        garden_showcase_start(&show,seed++);
    } while(show.pot.crop!=crop);
    habitat_view_t pose;
    garden_showcase_pose(&show,&pose);
    assert(pose.stage==1U && pose.emergence==0.0f);

    unsigned visible_steps=0;
    int shoot_before_stage_change=0,unfolding_after_stage_change=0;
    for(unsigned frame=0;frame<600 && pose.emergence<1.0f;frame++){
        const float previous=pose.emergence;
        garden_showcase_update(&show,375000U);
        garden_showcase_pose(&show,&pose);
        assert(pose.emergence>=previous && pose.emergence-previous<=0.030f);
        if(pose.emergence>previous)visible_steps++;
        if(pose.stage==1U && pose.emergence>0.0f)shoot_before_stage_change=1;
        if(pose.stage==2U && pose.emergence<1.0f)unfolding_after_stage_change=1;
    }
    assert(pose.stage==2U && pose.emergence==1.0f);
    assert(shoot_before_stage_change && unfolding_after_stage_change && visible_steps>=40U);
}

static unsigned entropy_calls;

static int entropy_fixture(uint32_t *value)
{
    *value=0x43018722U+entropy_calls++;
    return 0;
}

static int failed_entropy(uint32_t *value)
{
    *value=0xdeadbeefU;
    return -1;
}

static int zero_entropy(uint32_t *value)
{
    *value=0U;
    return 0;
}

static void test_individual_seeding(void)
{
    garden_showcase_t show={0};
    habitat_view_t pose;
    garden_showcase_start_seeded(&show,19U,entropy_fixture);
    garden_showcase_pose(&show,&pose);
    assert(entropy_calls==1U && pose.traits_seed==0x43018722U);
    const unsigned crop=show.pot.crop;
    for(unsigned hour=0;hour<1200U && show.plants<2U;hour++)
        garden_showcase_hour(&show);
    garden_showcase_pose(&show,&pose);
    assert(entropy_calls==2U && pose.traits_seed==0x43018723U && show.pot.crop!=crop);
    garden_showcase_start_seeded(&show,19U,failed_entropy);
    assert(show.traits_seed!=0U && show.traits_seed!=0xdeadbeefU);
    const uint32_t fallback=show.traits_seed;
    garden_showcase_start_seeded(&show,19U,zero_entropy);
    assert(show.traits_seed==fallback);
}

int main(void)
{
    test_individual_seeding();
    for(unsigned crop=PLANT_CROP_BASIL;crop<PLANT_CROP_COUNT;crop++)
        test_emergence((uint8_t)crop);
    garden_showcase_t show={.rotate=1};
    habitat_view_t before,after;
    garden_showcase_start(&show,271828U);
    garden_showcase_pose(&show,&before);
    garden_showcase_update(&show,3000000U);
    garden_showcase_pose(&show,&after);
    assert(after.yaw>before.yaw && show.climate.hour==6U);
    garden_showcase_update(&show,9000000U);
    assert(show.climate.hour==7U && show.clock_us==0U);
    show.rotate=0;
    garden_showcase_pose(&show,&before);
    garden_showcase_update(&show,6000000U);
    garden_showcase_pose(&show,&after);
    assert(after.yaw==before.yaw && after.canopy>=before.canopy && show.climate.hour==7U);

    static const uint32_t periods[]={12000000U,3000000U,30000000U,12000000U};
    for(unsigned speed=1;speed<4;speed++){
        show.prior_canopy=40.0f;
        show.canopy=60.0f;
        show.clock_us=show.age_us=periods[speed-1U]*3U/4U;
        const unsigned hour=show.climate.hour;
        garden_showcase_pose(&show,&before);
        garden_showcase_set_speed(&show,(uint8_t)(speed%3U));
        garden_showcase_pose(&show,&after);
        assert(after.canopy==before.canopy && after.emergence==before.emergence && show.climate.hour==hour);
        garden_showcase_update(&show,periods[speed]/4U-1U);
        assert(show.climate.hour==hour);
        garden_showcase_update(&show,1U);
        assert(show.climate.hour==(hour+1U)%24U && show.clock_us==0U);
    }

    unsigned maturities=0,species=1U<<show.pot.crop;
    unsigned planted=show.plants;
    for(unsigned hour=0;hour<3500;hour++){
        const unsigned old_crop=show.pot.crop;
        const unsigned mature=show.mature_hours;
        const unsigned next_hour=(show.climate.hour+1U)%24U;
        const unsigned next_day=show.climate.day+(next_hour==0U);
        garden_showcase_hour(&show);
        assert(show.climate.hour==next_hour && show.climate.day==next_day);
        assert(show.pot.health>0.78f && show.pot.moisture>350U && show.pot.moisture<840U);
        if(show.plants>planted){
            assert(show.pot.crop!=old_crop && mature==29U);
            maturities|=1U<<old_crop;
            species|=1U<<show.pot.crop;
            planted=show.plants;
        }
    }
    const unsigned all=(1U<<PLANT_CROP_BASIL)|(1U<<PLANT_CROP_LETTUCE)|(1U<<PLANT_CROP_TOMATO);
    assert(species==all && maturities==all && planted>9);
    printf("PASS automatic care, three plant lifecycles and %u sowings, continuous emergence and replant clock, fractional rotation\n",planted);
    return 0;
}
