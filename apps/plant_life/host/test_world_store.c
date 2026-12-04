#include "garden_store.h"
#include "plant_sim.h"
#include "world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t external_crc(const void *data, size_t len)
{
    const uint8_t *bytes = data;
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < len; i++) {
        uint32_t byte=crc^bytes[i];
        for (unsigned k = 0; k < 8; k++)
            byte = (byte >> 1) ^ (byte & 1 ? 0xedb88320U : 0);
        crc=(crc>>8)^byte;
    }
    return ~crc;
}

static void paths(char *out, size_t n, const char *dir, const char *file)
{
    int length = snprintf(out, n, "%s/%s", dir, file);
    assert(length > 0 && (size_t)length < n);
}

static unsigned volume(const plant_soil_field_t *soil)
{
    unsigned sum = 0;
    for (unsigned i = 0; i < SOIL_FIELD_SIZE; i++) sum += soil->cell[i];
    return sum;
}

static void soil_tests(void)
{
    plant_soil_field_t edge, center, shallow;
    plant_soil_fill(&edge, 430);
    center = edge;
    assert(plant_soil_water(&edge, 0, 220, 1000));
    assert(plant_soil_water(&center, 12, 220, 1000));
    assert(plant_soil_root_moisture(&center, 0) > plant_soil_root_moisture(&edge, 0));
    assert(plant_soil_root_weight(100, 5, 8) && !plant_soil_root_weight(0, 5, 8));
    unsigned before = volume(&center);
    plant_soil_advance(&center, 0, 0, 0, 1000, 120, 0, 1000);
    assert(volume(&center) == before);
    assert(center.cell[3 * SOIL_FIELD_WIDTH + 12] > 430);
    plant_soil_fill(&shallow, 950);
    center = shallow;
    plant_soil_advance(&shallow, 60, 8, 4, 860, 60, 90, 1000);
    plant_soil_advance(&center, 60, 8, 4, 560, 200, 620, 1000);
    assert(plant_soil_root_moisture(&center, 60) + 150 < plant_soil_root_moisture(&shallow, 60));
}

static void care_step(world_ctx_t *ctx, unsigned hours)
{
    while (hours--) {
        for (uint8_t pot = 0; pot < ctx->world.pot_slots; pot++) {
            const plant_pot_t *plant = &ctx->world.pots[pot];
            const plant_crop_def_t *def = plant_crop_def(plant->crop);
            if (def && plant->moisture < def->comfort_low + 25U)
                world_water(ctx, pot, 180);
        }
        world_advance_hour(ctx);
    }
}

static unsigned wait_crop(world_ctx_t *ctx, unsigned pot)
{
    unsigned hours = 0;
    while (hours < 840U && ctx->world.pots[pot].harvest_units < plant_crop_def(ctx->world.pots[pot].crop)->yield_batch) {
        assert(ctx->world.pots[pot].alive);
        care_step(ctx, 1);
        hours++;
    }
    assert(hours < 840U);
    return hours;
}

static void game_tests(void)
{
    world_ctx_t ctx;
    world_new_game(&ctx, 20261124U);
    world_t *w = &ctx.world;
    assert(w->coins == 8 && w->paused && !w->auto_advance);
    assert(!world_buy_pot(&ctx) && w->coins == 2);
    assert(!world_sow(&ctx, 0, PLANT_CROP_BASIL));
    assert(!world_buy_seed(&ctx, PLANT_CROP_LETTUCE) && w->coins == 0);
    assert(!world_sow(&ctx, 1, PLANT_CROP_LETTUCE));
    assert(world_toggle_lamp(&ctx) < 0);
    assert(!world_select_pot(&ctx, 1));
    world_toggle_shade(&ctx);
    assert(!world_select_pot(&ctx, 0) && !w->shade);
    plant_env_t selected;
    world_env_for(w, 1, &selected);
    assert(selected.shade);
    const unsigned basil_hours = wait_crop(&ctx, 0);
    assert(world_harvest(&ctx, 0) == 3 && w->pots[0].crop == PLANT_CROP_BASIL);
    assert(!world_harvest(&ctx, 0));
    assert(w->inventory_count == 1 && w->inventory[0].quality >= 55);
    unsigned delivered = 0;
    for (uint8_t i = 0; i < w->order_count; i++) {
        if (w->orders[i].crop == PLANT_CROP_BASIL) {
            delivered = world_deliver_order(&ctx, i);
            if (delivered) break;
        }
    }
    (void)world_sell_all(&ctx);
    assert(w->coins >= 14);
    assert(!world_buy_pot(&ctx) && !world_buy_seed(&ctx, PLANT_CROP_TOMATO));
    assert(!world_sow(&ctx, 2, PLANT_CROP_TOMATO));
    assert(w->pots[0].alive && w->pots[1].alive && w->pots[2].alive);
    const unsigned lettuce_hours = wait_crop(&ctx, 1);
    assert(world_harvest(&ctx, 1) && w->pots[1].crop == PLANT_CROP_NONE);
    const unsigned tomato_hours = wait_crop(&ctx, 2);
    assert(world_harvest(&ctx, 2) && w->pots[2].crop == PLANT_CROP_TOMATO);
    if (!delivered) {
        for (uint8_t i = 0; i < w->order_count; i++) {
            delivered = world_deliver_order(&ctx, i);
            if (delivered) break;
        }
    }
    assert(delivered > 0);
    (void)world_sell_all(&ctx);
    assert(!world_improve_drainage(&ctx, 0));
    assert(world_improve_drainage(&ctx, 0) != 0);
    assert(!world_buy_soil(&ctx, 2, PLANT_SOIL_RETENTIVE));
    assert(!world_clear_pot(&ctx, 0) && !world_buy_seed(&ctx, PLANT_CROP_BASIL));
    assert(!world_sow(&ctx, 0, PLANT_CROP_BASIL));
    assert(!world_toggle_lamp(&ctx));
    unsigned coins = w->coins;
    care_step(&ctx, 1);
    assert(w->coins == coins - 1U);
    w->coins = 0;
    care_step(&ctx, 1);
    assert(!w->lamp_on && w->coins == 0);
    printf("Opening route: basil %u h, lettuce +%u h, tomato +%u h; orders, sell, upgrades and resowing passed\n",
           basil_hours, lettuce_hours, tomato_hours);

    world_new_game(&ctx, 7);
    w->coins = 0;
    w->seeds[PLANT_CROP_BASIL] = 0;
    assert(world_can_rescue(w) && world_rescue(&ctx) == 0 && world_rescue(&ctx) != 0);
    assert(w->coins == 0 && w->seeds[PLANT_CROP_BASIL] == 1);
}

static void vigor_tests(void)
{
    const uint32_t slow=0x10000U, fast=0xffffU;
    assert(plant_trait_vigor_permille(0U)==1000U);
    assert(plant_trait_vigor_permille(slow)==860U && plant_trait_vigor_permille(fast)==1140U);
    world_ctx_t slower,faster;
    world_new_game(&slower,7U);
    world_new_game(&faster,7U);
    assert(!world_sow_seeded(&slower,0,PLANT_CROP_BASIL,slow));
    assert(!world_sow_seeded(&faster,0,PLANT_CROP_BASIL,fast));
    assert(world_sow_seeded(&faster,0,PLANT_CROP_BASIL,slow)!=0);
    for(unsigned h=0;h<5U;h++){
        world_advance_hour(&slower);
        world_advance_hour(&faster);
    }
    assert(slower.world.pots[0].growth>0.0f);
    assert(slower.world.pots[0].growth<faster.world.pots[0].growth);
    assert(faster.world.traits_seed[0]==fast);
    assert(!world_clear_pot(&faster,0) && faster.world.traits_seed[0]==0U);

    plant_pot_t tomato;
    plant_pot_sow(&tomato,PLANT_CROP_TOMATO,PLANT_SOIL_NORMAL);
    tomato.stage=5U;
    tomato.harvest_units=3U;
    tomato.yield_frac=500U;
    const float lifetime_fruit=plant_render_fruit_progress(&tomato);
    assert(lifetime_fruit==3.5f && plant_pot_harvest(&tomato)==2U);
    assert(tomato.harvest_units==1U && tomato.harvest_total==2U);
    assert(plant_render_fruit_progress(&tomato)==lifetime_fruit);

    plant_pot_t lettuce;
    plant_pot_sow(&lettuce,PLANT_CROP_LETTUCE,PLANT_SOIL_NORMAL);
    lettuce.heat_hours=28U;
    assert(plant_render_bolt_progress(&lettuce)==0.5f);
    lettuce.heat_hours=35U;
    assert(plant_render_bolt_progress(&lettuce)==0.9375f);
    lettuce.heat_hours=1U;
    lettuce.bolted=1U;
    assert(plant_render_bolt_progress(&lettuce)==1.0f);
}

static void resilience_and_yield_tests(void)
{
    const uint32_t susceptible=0x8000807fU, tolerant=0x80ff807fU;
    assert(plant_trait_resilience_permille(0U)==1000U);
    assert(plant_trait_yield_permille(0U)==1000U);
    assert(plant_trait_resilience_permille(susceptible)==860U);
    assert(plant_trait_resilience_permille(tolerant)==1140U);
    assert(plant_trait_vigor_permille(susceptible)==plant_trait_vigor_permille(tolerant));
    assert(plant_trait_yield_permille(susceptible)==plant_trait_yield_permille(tolerant));

    plant_pot_t weak,strong,comfort;
    plant_pot_sow(&weak,PLANT_CROP_BASIL,PLANT_SOIL_NORMAL);
    strong=comfort=weak;
    const plant_env_t above_comfort={.day=1,.hour=12,.temp_c=38};
    const plant_env_t preferred={.day=1,.hour=12,.temp_c=20};
    for(unsigned h=0;h<24U;h++){
        weak.moisture=strong.moisture=comfort.moisture=580U;
        const plant_hour_t a=plant_pot_hour_with_traits(&weak,&above_comfort,NULL,0,susceptible);
        const plant_hour_t b=plant_pot_hour_with_traits(&strong,&above_comfort,NULL,0,tolerant);
        assert(a.growth_permille==b.growth_permille && a.stress_now==b.stress_now && a.alarm==b.alarm);
        plant_pot_hour_with_traits(&comfort,&preferred,NULL,0,susceptible);
    }
    assert(strong.health>weak.health && strong.stress_total<weak.stress_total);
    assert(comfort.health>strong.health && comfort.growth>strong.growth);

    const uint32_t modest=0x0080807fU, abundant=0xff80807fU;
    assert(plant_trait_yield_permille(modest)==820U && plant_trait_yield_permille(abundant)==1180U);
    assert(plant_trait_vigor_permille(modest)==plant_trait_vigor_permille(abundant));
    assert(plant_trait_resilience_permille(modest)==plant_trait_resilience_permille(abundant));
    plant_pot_t low,high;
    plant_pot_sow(&low,PLANT_CROP_TOMATO,PLANT_SOIL_NORMAL);
    low.stage=5U;
    low.growth=124.0f;
    high=low;
    for(unsigned h=0;h<72U;h++){
        low.moisture=high.moisture=580U;
        plant_pot_hour_with_traits(&low,&preferred,NULL,0,modest);
        plant_pot_hour_with_traits(&high,&preferred,NULL,0,abundant);
    }
    assert(high.harvest_units>low.harvest_units && low.harvest_units>0U);
    assert(high.health==low.health && high.growth==low.growth);
}

static void save_tests(const char *dir)
{
    world_ctx_t ctx;
    world_t restored;
    world_new_game(&ctx, 20261124U);
    world_t *w = &ctx.world;
    char a[100], b[100], seed_a[100], seed_b[100], photo[128], name[48];
    paths(a, sizeof(a), dir,"world_a.sav");
    paths(b, sizeof(b), dir,"world_b.sav");
    paths(seed_a, sizeof(seed_a), dir,"ecosystem_a.seed");
    paths(seed_b, sizeof(seed_b), dir,"ecosystem_b.seed");
    assert(garden_store_load_in(dir,&restored)==1);
    w->version = 1;
    w->day = 13;
    w->pots[0].moisture = 670;
    garden_store_header_t legacy = {.magic=GARDEN_STORE_MAGIC,.version=1,.serial=322,
        .payload_bytes=WORLD_LEGACY_BYTES,.checksum=external_crc(w,WORLD_LEGACY_BYTES)};
    FILE *fp=fopen(a,"wb");
    assert(fp && fwrite(&legacy,sizeof(legacy),1,fp)==1 && fwrite(w,WORLD_LEGACY_BYTES,1,fp)==1);
    assert(!fclose(fp));
    assert(!garden_store_load_in(dir,&restored));
    assert(restored.day==13 && restored.version==WORLD_VERSION && restored.soil_field[0].cell[227]==670);
    assert(restored.traits_seed[0]==0U);
    *w=restored;
    assert(!world_sow_seeded(&ctx,0,PLANT_CROP_BASIL,0x43981342U));
    (void)world_water_at(&ctx,0,3,70);
    w->day=2; w->serial=1;
    assert(!garden_store_save_in(dir,w));
    assert(!garden_store_load_in(dir,&restored) && !memcmp(&restored,w,sizeof(*w)));
    assert(restored.traits_seed[0]==0x43981342U);
    assert(!truncate(b,16));
    assert(!garden_store_load_in(dir,&restored) && restored.day==13);
    assert(!garden_store_save_in(dir,w));
    fp=fopen(b,"r+b");
    assert(fp && !fseek(fp,sizeof(garden_store_header_t)+24,SEEK_SET));
    int byte=fgetc(fp);
    assert(byte!=EOF && !fseek(fp,-1,SEEK_CUR) && fputc(byte^1,fp)!=EOF && !fclose(fp));
    assert(!garden_store_load_in(dir,&restored) && restored.day==13);
    assert(!remove(a));
    assert(garden_store_load_in(dir,&restored)<0);

    garden_seed_t seed={.seed=1988,.grid=256,.mode=LIFE_MODE_GRAY_SCOTT,.preset=2,.steps=1};
    assert(!garden_store_seed(dir,&seed,1));
    seed.seed=404; seed.mode=LIFE_MODE_LENIA; seed.preset=1;
    assert(!garden_store_seed(dir,&seed,1));
    memset(&seed,0,sizeof(seed));
    assert(!garden_store_seed(dir,&seed,0) && seed.seed==404 && seed.mode==LIFE_MODE_LENIA);
    assert(!truncate(seed_b,5));
    assert(!garden_store_seed(dir,&seed,0) && seed.seed==1988);
    const uint16_t pixels[]={0xf800,0x07e0,0x001f,0xffff};
    assert(!garden_store_bmp(dir,pixels,2,2,9,name,sizeof(name)));
    paths(photo,sizeof(photo),dir,name);
    uint8_t bmp[70];
    fp=fopen(photo,"rb");
    assert(fp && fread(bmp,sizeof(bmp),1,fp)==1 && fgetc(fp)==EOF && !fclose(fp));
    assert(bmp[0]=='B' && bmp[1]=='M' && bmp[18]==2 && bmp[22]==2 && bmp[28]==24);
    assert(bmp[54]==255 && bmp[55]==0 && bmp[56]==0 && bmp[62]==0 && bmp[63]==0 && bmp[64]==255);
    assert(!remove(photo) && !remove(b) && !remove(seed_a) && !remove(seed_b));
}

static void spatial_trajectories(void)
{
    enum { HEALTHY, DRY, FLOODED, SHADE };
    world_ctx_t cases[4];
    unsigned earliest=0, dry_alarm=0, wet_alarm=0;
    for (unsigned i=0;i<4;i++) {
        world_new_game(&cases[i],20261124U);
        assert(!world_sow(&cases[i],0,PLANT_CROP_BASIL));
    }
    assert(!world_buy_soil(&cases[FLOODED],0,PLANT_SOIL_RETENTIVE));
    world_toggle_shade(&cases[SHADE]);
    for (unsigned h=0;h<240;h++) {
        for (unsigned i=0;i<4;i++) {
            world_ctx_t *ctx=&cases[i];
            plant_pot_t *p=&ctx->world.pots[0];
            if(i==FLOODED && h%3U==0)(void)world_water(ctx,0,510);
            if((i==HEALTHY || i==SHADE) && p->moisture<480)(void)world_water(ctx,0,180);
            world_advance_hour(ctx);
            if(i==HEALTHY && !earliest && plant_pot_harvestable(p))earliest=h+1;
            plant_env_t env;
            world_env(&ctx->world,&env);
            const char *problem=plant_pot_problem(p,&env);
            if(i==DRY && p->moisture<260 && problem)dry_alarm++;
            if(i==FLOODED && p->wet_hours>=6 && problem)wet_alarm++;
        }
    }
    const plant_pot_t *good=&cases[HEALTHY].world.pots[0],*dry=&cases[DRY].world.pots[0];
    const plant_pot_t *wet=&cases[FLOODED].world.pots[0],*shade=&cases[SHADE].world.pots[0];
    printf("Spatial care after 240h: good growth=%.1f first_maturity=%uh health=%.2f, drought %.1f/%.2f, flood %.1f/%.2f, shade %.1f/%.2f\n",
           good->growth,earliest,good->health,dry->growth,dry->health,wet->growth,wet->health,shade->growth,shade->health);
    /* The localized root model reaches maturity in 222 h on this fixture. */
    assert(earliest>=7U*24U && earliest<=9U*24U+12U);
    assert(good->harvest_units>dry->harvest_units && good->harvest_units>wet->harvest_units);
    assert(good->growth>shade->growth+20.0f && good->health>dry->health && good->health>wet->health);
    assert(dry_alarm>10 && wet_alarm>10);
}

int main(void)
{
    char dir[]="/tmp/plant-life-store-XXXXXX";
    assert(mkdtemp(dir));
    soil_tests();
    game_tests();
    spatial_trajectories();
    vigor_tests();
    resilience_and_yield_tests();
    save_tests(dir);
    assert(!rmdir(dir));
    puts("PASS spatial soil, independent vigor/resilience/yield, seed persistence, v1 migration, checksum/truncation fallback, seed and BMP");
    return 0;
}
