#include "garden_bench.h"
#include "life_aie.h"
#include "life_lenia.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { REPLAY_HOURS=30*24, GS_STEPS=24, LENIA_STEPS=8 };

static int compare_uint(const void *left, const void *right)
{
    uint32_t a=*(const uint32_t *)left,b=*(const uint32_t *)right;
    return a>b?1:a<b?-1:0;
}

static uint32_t percentile(uint32_t *values, unsigned count, unsigned pct)
{
    qsort(values,count,sizeof(*values),compare_uint);
    return values[(count*pct+99U)/100U-1U];
}

static uint32_t mix_event(uint32_t current,uint32_t value)
{
    for(unsigned i=0;i<4;i++)current=(current^(uint8_t)(value>>(8U*i)))*16777619U;
    return current;
}

static const uint8_t crops[WORLD_MAX_POTS]={PLANT_CROP_BASIL,PLANT_CROP_LETTUCE,
                                           PLANT_CROP_TOMATO,PLANT_CROP_BASIL};

int garden_bench_replay(garden_replay_t *out,garden_bench_clock_t clock,garden_bench_log_t log)
{
    world_ctx_t *ctx=calloc(1,sizeof(*ctx));
    uint32_t *times=calloc(REPLAY_HOURS,sizeof(*times));
    if(!ctx || !times){free(ctx);free(times);return -1;}
    world_new_game(ctx,20261124U);
    world_t *w=&ctx->world;
    w->coins=65;
    for(uint8_t pot=0;pot<WORLD_MAX_POTS;pot++){
        if(pot)(void)world_buy_pot(ctx);
        if(!w->seeds[crops[pot]])(void)world_buy_seed(ctx,crops[pot]);
        if(world_sow(ctx,pot,crops[pot])){
            free(ctx);free(times);return -1;
        }
    }
    (void)world_buy_soil(ctx,2,PLANT_SOIL_RETENTIVE);
    (void)world_buy_soil(ctx,3,PLANT_SOIL_FAST);
    (void)world_improve_drainage(ctx,3);
    (void)world_select_pot(ctx,1);
    world_toggle_shade(ctx);
    (void)world_select_pot(ctx,0);

    memset(out,0,sizeof(*out));
    out->digest=2166136261U;
    for(unsigned hour=0;hour<REPLAY_HOURS;hour++){
        for(uint8_t pot=0;pot<WORLD_MAX_POTS;pot++){
            plant_pot_t *p=&w->pots[pot];
            if(p->moisture<485U){
                if(hour%11U==0U)(void)world_water_at(ctx,pot,(hour/11U+pot*4U)%SOIL_FIELD_WIDTH,280);
                else (void)world_water(ctx,pot,185);
            }
            if(!p->crop && !world_buy_seed(ctx,crops[pot]))(void)world_sow(ctx,pot,crops[pot]);
            if(p->crop && !p->alive)(void)world_clear_pot(ctx,pot);
            const plant_crop_def_t *crop=plant_crop_def(p->crop);
            if(crop && p->harvest_units>=crop->yield_batch)(void)world_harvest(ctx,pot);
        }
        if(hour%24U==0U){
            for(uint8_t order=0;order<w->order_count;order++)(void)world_deliver_order(ctx,order);
            (void)world_sell_all(ctx);
        }
        uint32_t before=clock?clock():0;
        world_advance_hour(ctx);
        if(clock)times[hour]=clock()-before;
        world_event_t event;
        while(world_poll_event(ctx,&event)){
            out->events++;
            out->digest=mix_event(out->digest,hour);
            out->digest=mix_event(out->digest,(uint32_t)event.kind*65536U+event.pot*256U+event.crop);
            out->digest=mix_event(out->digest,event.amount*256U+event.quality);
            if(log){
                char line[120];
                snprintf(line,sizeof(line),"REPLAY event hour=%u kind=%u pot=%u crop=%u amount=%u quality=%u",
                         hour,(unsigned)event.kind,event.pot,event.crop,event.amount,event.quality);
                log(line);
            }
        }
    }
    out->day=w->day;
    out->harvest=w->total_harvested;
    out->sold=w->total_sold;
    out->coins=w->coins;
    for(unsigned pot=0;pot<WORLD_MAX_POTS;pot++){
        out->digest=mix_event(out->digest,w->pots[pot].moisture);
        out->digest=mix_event(out->digest,w->pots[pot].stage);
        for(unsigned i=0;i<SOIL_FIELD_SIZE;i++)out->digest=mix_event(out->digest,w->soil_field[pot].cell[i]);
    }
    out->hour_p50=percentile(times,REPLAY_HOURS,50);
    out->hour_p95=percentile(times,REPLAY_HOURS,95);
    out->hour_max=times[REPLAY_HOURS-1U];
    free(ctx);
    free(times);
    return 0;
}

static void differences(const life_sim_t *sim,const float *saved,float *maximum,float *rmse)
{
    size_t count=(size_t)sim->grid*sim->grid;
    float max=0.0f;
    double squares=0.0;
    for(size_t i=0;i<count;i++){
        float a=sim->a[i]-saved[i],b=sim->b[i]-saved[count+i];
        float peak=fmaxf(fabsf(a),fabsf(b));
        if(peak>max)max=peak;
        squares+=(double)a*a+(double)b*b;
    }
    *maximum=max;
    *rmse=(float)sqrt(squares/(2.0*count));
}

static void preserve_reference(life_sim_t *sim,float *reference)
{
    size_t count=(size_t)sim->grid*sim->grid;
    memcpy(reference,sim->a,count*sizeof(float));
    memcpy(reference+count,sim->b,count*sizeof(float));
}

static void sample(life_sim_t *sim,garden_bench_clock_t clock,garden_bench_log_t log,
                   const char *name,unsigned samples,float maximum,float rmse)
{
    uint32_t steps[GS_STEPS], render[GS_STEPS], total=0;
    life_lenia_timings_t phases={0};
    for(unsigned n=0;n<samples;n++){
        uint32_t start=clock();
        life_step(sim,1,800,600);
        steps[n]=clock()-start;
        total+=steps[n];
        start=clock();
        life_render(sim,800);
        render[n]=clock()-start;
    }
    float a,b;
    life_totals(sim,&a,&b);
    if(sim->mode==LIFE_MODE_LENIA){
        life_lenia_timing(clock,&phases);
        life_step(sim,1,800,600);
        life_lenia_timing(NULL,NULL);
    }
    uint32_t p50=percentile(steps,samples,50),p95=percentile(steps,samples,95);
    uint32_t color=percentile(render,samples,50);
    char line[420];
    snprintf(line,sizeof(line),
        "ECO mode=%s path=%s grid=%u samples=%u p50=%u p95=%u step_rate_x100=%u "
        "color_p50=%u checked_max_ppb=%u checked_rmse_ppb=%u a_milli=%u b_milli=%u poison=%u "
        "phase_samples=1 conv_us=%u growth_us=%u pack_us=%u quant_us=0 submit_us=0 wait_us=0",
        sim->mode==LIFE_MODE_LENIA?"lenia":"gs",name,sim->grid,samples,(unsigned)p50,(unsigned)p95,
        (unsigned)(total?(uint64_t)samples*100000000U/total:0),(unsigned)color,
        (unsigned)(maximum*1e9f),(unsigned)(rmse*1e9f),(unsigned)(a*1000.0f),
        (unsigned)(b*1000.0f),(unsigned)life_poisoned(sim),
        (unsigned)phases.conv_us,(unsigned)phases.growth_us,(unsigned)phases.pack_us);
    log(line);
}

int garden_bench_life(life_sim_t *sim,garden_bench_clock_t clock,garden_bench_log_t log,int lenia_only)
{
    if(!sim || !clock || !log)return -1;
    size_t old_cells=(size_t)sim->grid*sim->grid;
    uint16_t prior_grid=sim->grid;
    uint8_t prior_mode=sim->mode,prior_preset=sim->preset,prior_backend=sim->backend;
    uint32_t prior_seed=sim->seed,prior_steps=sim->step_count;
    float *reference=malloc(2U*(LIFE_MAX_CELLS+old_cells)*sizeof(float));
    if(!reference)return -1;
    float *prior=reference+2U*LIFE_MAX_CELLS;
    preserve_reference(sim,prior);

    if(!lenia_only){
        sim->mode=LIFE_MODE_GRAY_SCOTT;
        sim->preset=0;
        for(unsigned grid=128;grid<=512;grid*=2){
            (void)life_resize(sim,(uint16_t)grid);
            for(unsigned backend=0;backend<LIFE_BACKEND_COUNT;backend++){
                life_seed_field(sim,20261124U);
                sim->backend=(uint8_t)backend;
                life_step(sim,1,800,600);
                float maximum=0.0f,rmse=0.0f;
                if(!backend)preserve_reference(sim,reference);
                else differences(sim,reference,&maximum,&rmse);
                const char *name=backend==LIFE_BACKEND_FIXED?"q12":
                    backend==LIFE_BACKEND_VECTOR?life_vector_name():"scalar";
                sample(sim,clock,log,name,GS_STEPS,maximum,rmse);
            }
        }
    }
    sim->mode=LIFE_MODE_LENIA;
    sim->preset=0;
    (void)life_resize(sim,256);
    for(unsigned backend=0;backend<LIFE_BACKEND_COUNT;backend++){
        life_seed_field(sim,20261124U);
        sim->backend=(uint8_t)backend;
        life_step(sim,1,800,600);
        float maximum=0.0f,rmse=0.0f;
        if(!backend)preserve_reference(sim,reference);
        else differences(sim,reference,&maximum,&rmse);
        const char *name=backend==LIFE_BACKEND_FIXED?"fft":backend==LIFE_BACKEND_VECTOR?"aie-direct":"direct";
        sample(sim,clock,log,name,LENIA_STEPS,maximum,rmse);
    }

    (void)life_resize(sim,prior_grid);
    sim->mode=prior_mode;
    sim->preset=prior_preset;
    sim->backend=prior_backend;
    sim->seed=prior_seed;
    sim->step_count=prior_steps;
    memcpy(sim->a,prior,old_cells*sizeof(float));
    memcpy(sim->b,prior+old_cells,old_cells*sizeof(float));
    free(reference);
    return 0;
}
