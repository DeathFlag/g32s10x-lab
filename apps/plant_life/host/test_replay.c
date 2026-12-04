#include "garden_bench.h"
#include "life_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t micros(void)
{
    struct timespec when;
    assert(!clock_gettime(CLOCK_MONOTONIC,&when));
    return (uint32_t)((uint64_t)when.tv_sec*1000000U+(unsigned long)when.tv_nsec/1000U);
}

static void outputs(const life_sim_t *life,float *out)
{
    size_t n=(size_t)life->grid*life->grid;
    memcpy(out,life->a,n*sizeof(float));
    memcpy(out+n,life->b,n*sizeof(float));
}

static float error(const life_sim_t *life,const float *reference)
{
    float maximum=0.0f;
    size_t n=(size_t)life->grid*life->grid;
    for(size_t i=0;i<n;i++){
        maximum=fmaxf(maximum,fabsf(life->a[i]-reference[i]));
        maximum=fmaxf(maximum,fabsf(life->b[i]-reference[i+n]));
    }
    return maximum;
}

static void ecology(void)
{
    assert(!life_init());
    life_sim_t *life=life_handle();
    assert(!life_resize(life,256));
    float *reference=malloc(2U*256U*256U*sizeof(float));
    assert(reference);
    for(unsigned rule=0;rule<life_preset_count(LIFE_MODE_GRAY_SCOTT);rule++){
        life->preset=(uint8_t)rule;
        life->backend=LIFE_BACKEND_SCALAR;
        life_seed_field(life,20261124U);
        life_step(life,32,800,600);
        outputs(life,reference);
        life->backend=LIFE_BACKEND_VECTOR;
        life_seed_field(life,20261124U);
        life_step(life,32,800,600);
        assert(error(life,reference)<2e-5f);
        assert(!life_poisoned(life));
        float a,b;
        life_totals(life,&a,&b);
        /* The compact colony presets deliberately seed more active cells. */
        const int colony=rule==LIFE_GS_SPOTS || rule==LIFE_GS_BLOBS;
        assert(a>(colony?47000.0f:59000.0f) && b>5.0f && b<12000.0f);
        printf("Gray-Scott rule=%u A=%.1f B=%.2f after 32 steps max_error=%.9f\n",rule,a,b,error(life,reference));
    }
    const unsigned checkpoints[]={64,128,192,256};
    float scalar_b[4];
    life_set_preset(life,0);
    for(unsigned backend=0;backend<LIFE_BACKEND_COUNT;backend++){
        life->backend=(uint8_t)backend;
        life_seed_field(life,20261124U);
        for(unsigned i=0;i<4;i++){
            life_step(life,64,800,600);
            float a,b;
            life_totals(life,&a,&b);
            assert(a>50000.0f && !life_poisoned(life));
            if(backend==LIFE_BACKEND_SCALAR)scalar_b[i]=b;
            if(backend==LIFE_BACKEND_VECTOR)assert(fabsf(b-scalar_b[i])<0.05f);
            printf("Long GS backend=%u steps=%u A=%.3f B=%.3f\n",backend,checkpoints[i],a,b);
        }
        if(backend==LIFE_BACKEND_SCALAR)outputs(life,reference);
        if(backend==LIFE_BACKEND_VECTOR)assert(error(life,reference)<5e-5f);
    }
    life_seed_field(life,20261124U);
    life_step(life,15,800,600);outputs(life,reference);
    life_seed_field(life,20261124U);
    life_step(life,15,250,980);
    assert(error(life,reference)>1e-4f);

    life->mode=LIFE_MODE_LENIA;
    for(unsigned rule=0;rule<life_preset_count(LIFE_MODE_LENIA);rule++){
        life_set_preset(life,(uint8_t)rule);
        life->backend=LIFE_BACKEND_SCALAR;
        life_seed_field(life,20261124U);
        life_step(life,1,800,600);
        outputs(life,reference);
        life->backend=LIFE_BACKEND_FIXED;
        life_seed_field(life,20261124U);
        float *front=life->a;
        assert(life_slice(life,1,800,600)==0 && life->a==front && life->step_count==0);
        life_step(life,1,800,600);
        float max_error=error(life,reference);
        assert(max_error<3e-5f && life->step_count==1);
        life_step(life,35,800,600);
        float a,b;
        life_totals(life,&a,&b);
        assert(a>5 && a<50000 && b==0.0f && !life_poisoned(life));
        life_perturb(life,2,3,5,0.8f);
        assert(life->a[3U*256U+2U]>=0.8f);
        life_erase(life,2,3,2);
        assert(life->a[3U*256U+2U]==0.0f);
        printf("Lenia rule=%u after 36 steps A=%.2f B=%.2f FFT max_error=%.9f\n",rule,a,b,max_error);
        life_seed_field(life,20261124U);
        for(unsigned i=0;i<4;i++){
            life_step(life,64,800,600);
            life_totals(life,&a,&b);
            assert(a>50.0f && a<400.0f && !life_poisoned(life));
            printf("Long Lenia rule=%u steps=%u A=%.3f B=%.3f\n",rule,checkpoints[i],a,b);
        }
    }
    free(reference);
    life_shutdown();
}

static unsigned visible_colony_cells(const life_sim_t *life)
{
    unsigned cells=0;
    for(unsigned i=0;i<(unsigned)life->grid*life->grid;i++)
        cells+=life->b[i]>=0.046f;
    return cells;
}

static void test_colonies_in_weak_light(void)
{
    assert(!life_init());
    life_sim_t *life=life_handle();
    assert(!life_resize(life,128));
    const uint8_t rules[]={LIFE_GS_SPOTS,LIFE_GS_BLOBS};
    for(unsigned rule=0;rule<sizeof(rules)/sizeof(*rules);rule++){
        life_set_preset(life,rules[rule]);
        life_seed_field(life,20261124U);
        life_step(life,184,0,0);
        unsigned visible=visible_colony_cells(life);
        assert(visible>1000 && visible<4500 && !life_poisoned(life));
        life_step(life,176,0,0);
        unsigned evolved=visible_colony_cells(life);
        assert(evolved>visible && evolved<6000 && !life_poisoned(life));
        printf("Weak light colony rule=%u visible at 184/360 steps %u/%u\n",
               rules[rule],visible,evolved);
    }
    life_shutdown();
}

static void event_line(const char *line) { puts(line); }

int main(int argc,char **argv)
{
    test_colonies_in_weak_light();
    garden_replay_t first,second;
    void (*verbose)(const char *)=NULL;
    if(argc==2 && !strcmp(argv[1],"--events"))verbose=event_line;
    assert(!garden_bench_replay(&first,micros,verbose));
    assert(!garden_bench_replay(&second,micros,NULL));
    assert(first.digest==second.digest && first.events==second.events);
    assert(first.harvest==second.harvest && first.harvest>12 && first.sold>10 && first.day==31);
    printf("REPLAY digest=%08x hours=720 days=%u events=%u coins=%u harvested=%u sold=%u hour_p50=%u hour_p95=%u\n",
        first.digest,first.day,first.events,first.coins,first.harvest,first.sold,first.hour_p50,first.hour_p95);
    ecology();
    puts("PASS exact 30-day replay, four Gray-Scott rules, Lenia reference/FFT, modulation and touch rules");
}
