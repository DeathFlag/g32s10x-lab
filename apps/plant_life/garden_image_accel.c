#include "garden_image_accel.h"
#include "garden_board.h"
#include "garden_image_clocks.h"
#include "garden_graphics_bench.h"
#include "habitat.h"
#include "image_accel.h"
#include "im_time.h"
#if defined(IMAGE_ACCEL_ENABLE_V0)
#include "hal_cpm.h"
#include "image_accel_v0.h"
#endif
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
#include "image_accel_tnpu.h"
#endif
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
#include "image_accel_v0_psram.h"
#endif

#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

enum { MAX_SAMPLES=64, EDGE=IMAGE_ACCEL_FILTER_EDGE, BLEND_PIXELS=4096,
       BANK_MAX=IMAGE_ACCEL_FILTER_BANK_MAX, BANK_PAD=8 };

static uint16_t base[BLEND_PIXELS], tint[BLEND_PIXELS], blended[BLEND_PIXELS], blend_gold[BLEND_PIXELS];
static uint32_t pending_blend,pending_conv;
static uint8_t alpha[BLEND_PIXELS], input[EDGE*EDGE], filtered[EDGE*EDGE], filter_gold[EDGE*EDGE];

static uint8_t bank_snapshot[EDGE*EDGE],bank_gold[EDGE*(EDGE*BANK_MAX+BANK_PAD)];
static _Alignas(4) uint8_t bank_out[EDGE*(EDGE*BANK_MAX+BANK_PAD)];
static int8_t bank_kernels[BANK_MAX][9];
static int bank_snapshot_ready;

static void prepare_bank(unsigned filters)
{
    if(!bank_snapshot_ready){
        const uint16_t *pixels=habitat_baked_pixels();
        for(unsigned y=0;y<EDGE;y++){
            for(unsigned x=0;x<EDGE;x++){
                const uint16_t pixel=pixels[(210U+y)*HABITAT_W+204U+x];
                /* Compact the luminance range to preserve variation with
                 * signed 3x3 kernels and an unsigned result. */
                const unsigned red=(pixel>>11)&31U,green=(pixel>>5)&63U,blue=pixel&31U;
                bank_snapshot[y*EDGE+x]=(uint8_t)((2U*red+3U*green+blue)/10U);
            }
        }
        bank_snapshot_ready=1;
    }
    static const int8_t weight[4]={-2,-1,1,2};
    for(unsigned k=0;k<filters;k++){
        unsigned selector=((k*29U+9U)&63U)|(k*UINT32_C(0x5d93)<<6);
        for(unsigned tap=0;tap<9;tap++){
            bank_kernels[k][tap]=weight[selector&3U];
            selector>>=2;
        }
    }
}

static uint32_t draw(uint32_t *state)
{
    uint32_t n=*state;
    n^=n<<13;n^=n>>17;n^=n<<5;
    *state=n;
    return n;
}

static void fixture(unsigned sample)
{
    uint32_t rng=UINT32_C(0xfb8b7091)+sample*UINT32_C(0x881943a1);
    for(unsigned i=0;i<BLEND_PIXELS;i++){
        base[i]=(uint16_t)draw(&rng);
        tint[i]=(uint16_t)draw(&rng);
        alpha[i]=(uint8_t)(draw(&rng)%33U);
    }
    for(unsigned i=0;i<sizeof(input);i++)input[i]=(uint8_t)draw(&rng);
}

static void insert(uint32_t *samples,unsigned index,uint32_t value)
{
    while(index && samples[index-1U]>value){
        samples[index]=samples[index-1U];
        index--;
    }
    samples[index]=value;
}

static const char *engine_name(enum image_accel_engine engine)
{
    switch(engine){
    case IMAGE_ACCEL_CPU:return "cpu";
    case IMAGE_ACCEL_V0:return "v0";
    case IMAGE_ACCEL_TNPU:return "tnpu";
    }
    return "invalid";
}

static int collect_pair(uint32_t *blend_id,uint32_t *conv_id,image_accel_result_t *blend,
                        image_accel_result_t *conv,uint32_t *queued_overlap)
{
    const uint32_t start=garden_board_us();
    int rc=0;
    int both=*blend_id && *conv_id;
    while(*blend_id || *conv_id){
        if(*blend_id){
            const int status=image_accel_poll(*blend_id,blend);
            if(status!=IMAGE_ACCEL_PENDING){
                if(status<0)rc=status;
                *blend_id=0;
            }
        }
        if(*conv_id){
            const int status=image_accel_poll(*conv_id,conv);
            if(status!=IMAGE_ACCEL_PENDING){
                if(status<0)rc=status;
                *conv_id=0;
            }
        }
        if(both && (!*blend_id || !*conv_id)){
            *queued_overlap=garden_board_us()-start;
            both=0;
        }
        if(*blend_id || *conv_id){
            if(garden_board_us()-start>2000000U)return IMAGE_ACCEL_BUSY;
            sys_time_delay_us(5U);
        }
    }
    return rc;
}

static int pair(const image_accel_job_t *blend,const image_accel_job_t *conv,
                image_accel_result_t *blend_stats,image_accel_result_t *conv_stats,
                uint32_t *queued_overlap)
{
    uint32_t blend_id=0,conv_id=0;
    int rc;
    /* Start each asynchronous job before a synchronous job on the CPU. */
    if(blend->engine==IMAGE_ACCEL_CPU && conv->engine==IMAGE_ACCEL_TNPU){
        rc=image_accel_submit(conv,&conv_id);
        if(!rc)rc=image_accel_submit(blend,&blend_id);
    }else{
        rc=image_accel_submit(blend,&blend_id);
        if(!rc)rc=image_accel_submit(conv,&conv_id);
    }
    const int completed=collect_pair(&blend_id,&conv_id,blend_stats,conv_stats,queued_overlap);
    pending_blend=blend_id;
    pending_conv=conv_id;
    return rc?rc:completed;
}

#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
static uint32_t direct_pending;

static int direct_bench(unsigned samples,void (*log)(const char *))
{
    if(!samples || samples>MAX_SAMPLES)return IMAGE_ACCEL_INVALID;
    int rc=image_accel_open();
    const int opened=rc==0;
    uint32_t probe_us=0,median[MAX_SAMPLES],submit[MAX_SAMPLES];
    unsigned measured=0,mismatches=0;
    if(opened){
        const uint32_t start=garden_board_us();
        do{
            rc=image_accel_v0_psram_ready(&probe_us);
            if(rc==IMAGE_ACCEL_PENDING)garden_board_sleep_ms(1);
        }while(rc==IMAGE_ACCEL_PENDING && garden_board_us()-start<350000U);
        if(rc==IMAGE_ACCEL_PENDING)rc=IMAGE_ACCEL_BUSY;
    }
    for(unsigned run=0;!rc && run<=samples;run++){
        image_accel_v0_psram_buffers_t tile;
        rc=image_accel_v0_psram_buffers(&tile);
        if(rc)break;
        fixture(run);
        memcpy(tile.base,base,sizeof(base));
        memcpy(tile.target,tint,sizeof(tint));
        memcpy(tile.alpha,alpha,sizeof(alpha));
        const image_accel_blend_t expected={base,tint,alpha,blend_gold,BLEND_PIXELS};
        image_accel_blend_cpu(&expected);
        uint32_t seq;
        const uint32_t start=garden_board_us();
        rc=image_accel_v0_psram_submit(BLEND_PIXELS,&seq);
        if(rc)break;
        const uint32_t submitted=garden_board_us()-start;
        do{
            rc=image_accel_v0_psram_poll(seq);
            if(rc!=IMAGE_ACCEL_PENDING)break;
            if(garden_board_us()-start>50000U){
                if(image_accel_v0_psram_discard(seq)==IMAGE_ACCEL_PENDING)direct_pending=seq;
                rc=IMAGE_ACCEL_BUSY;
                break;
            }
            sys_time_delay_us(5U);
        }while(1);
        const uint32_t elapsed=garden_board_us()-start;
        if(rc)break;
        for(unsigned i=0;i<BLEND_PIXELS;i++)mismatches+=blend_gold[i]!=tile.out[i];
        if(run){
            insert(median,measured,elapsed);
            insert(submit,measured,submitted);
            measured++;
        }
    }
    if(opened){
        const int closed=image_accel_close();
        if(!rc)rc=closed;
    }
    if(!rc && mismatches)rc=IMAGE_ACCEL_FAILED;
    const unsigned mid=measured/2U,tail=measured?(95U*measured+99U)/100U-1U:0;
    if(rc)garden_board_sleep_ms(30);
    char line[225];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=v0direct samples=%u total_p50_us=%" PRIu32
             " total_p95_us=%" PRIu32 " blend_submit_us=%" PRIu32 " probe_us=%" PRIu32
             " mismatches=%u rc=%d",measured,measured?median[mid]:0U,
             measured?median[tail]:0U,measured?submit[mid]:0U,probe_us,mismatches,rc);
    log(line);
    return rc;
}
#endif


#if defined(IMAGE_ACCEL_ENABLE_V0)
static int v0_rate(uint32_t expected)
{
    uint32_t actual;
    if(hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&actual))return IMAGE_ACCEL_FAILED;
    if(actual==expected)return 0;
    if(hal_cpm_clk_set_rate_hz(HAL_CPM_ID_CLK_CPU_V0,expected) ||
       hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&actual) || actual!=expected)
        return IMAGE_ACCEL_FAILED;
    return 0;
}

static int v0_profile_cases(unsigned samples,uint32_t rate,enum image_accel_v0_kernel kernel,
                            void (*log)(const char *))
{
    enum { TOTAL, COPY_IN, SEND, ROUND_TRIP, COPY_OUT, CYCLES, MEASURES };
    uint32_t timing[MEASURES][MAX_SAMPLES];
    uint32_t hash=UINT32_C(2166136261);
    unsigned count=0,mismatches=0;
    int rc=v0_rate(rate);
    for(unsigned run=0;!rc && run<=samples;run++){
        fixture(run);
        const image_accel_blend_t expected={base,tint,alpha,blend_gold,BLEND_PIXELS};
        image_accel_blend_cpu(&expected);
        uint32_t seq;
        const uint32_t begin=garden_board_us();
        rc=image_accel_v0_submit_profile(base,tint,alpha,blended,BLEND_PIXELS,kernel,&seq);
        if(rc)break;
        do{
            rc=image_accel_v0_poll(seq);
            if(rc!=IMAGE_ACCEL_PENDING)break;
            if(garden_board_us()-begin>50000U){
                image_accel_v0_discard(seq);
                rc=IMAGE_ACCEL_BUSY;
                break;
            }
            sys_time_delay_us(5U);
        }while(1);
        const uint32_t elapsed=garden_board_us()-begin;
        if(rc)break;
        image_accel_v0_profile_t profile;
        rc=image_accel_v0_get_profile(seq,&profile);
        if(rc || !profile.worker_cycles){
            rc=IMAGE_ACCEL_FAILED;
            break;
        }
        for(unsigned i=0;i<BLEND_PIXELS;i++){
            mismatches+=blend_gold[i]!=blended[i];
            if(run)hash=(hash^blended[i])*UINT32_C(16777619);
        }
        if(mismatches){rc=IMAGE_ACCEL_FAILED;break;}
        if(run){
            const uint32_t values[MEASURES]={elapsed,profile.copy_in_us,profile.send_us,
                profile.turnaround_us,profile.copy_out_us,profile.worker_cycles};
            for(unsigned m=0;m<MEASURES;m++)insert(timing[m],count,values[m]);
            count++;
        }
    }
    if(!rc && mismatches)rc=IMAGE_ACCEL_FAILED;
    uint32_t mid[MEASURES]={0},p95=0;
    if(count){
        for(unsigned m=0;m<MEASURES;m++)mid[m]=timing[m][count/2U];
        p95=timing[TOTAL][(95U*count+99U)/100U-1U];
    }
    const char *name;
    switch(kernel){
    case IMAGE_ACCEL_V0_KERNEL_BASELINE: name="baseline"; break;
    case IMAGE_ACCEL_V0_KERNEL_PACKED: name="packed"; break;
    case IMAGE_ACCEL_V0_KERNEL_PACKED_BYTES: name="packed_bytes"; break;
    case IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES: name="baseline_bytes"; break;
    default: name="invalid"; break;
    }
    char line[363];
    snprintf(line,sizeof(line),"IMGACCEL v0profile hz=%" PRIu32 " kernel=%s pixels=%u samples=%u"
             " total_p50_us=%" PRIu32 " total_p95_us=%" PRIu32 " copy_in_us=%" PRIu32
             " send_us=%" PRIu32 " turnaround_us=%" PRIu32 " copy_out_us=%" PRIu32
             " worker_cycles=%" PRIu32 " hash=%08" PRIx32 " mismatches=%u rc=%d",
             rate,name,BLEND_PIXELS,count,
             mid[TOTAL],p95,mid[COPY_IN],mid[SEND],mid[ROUND_TRIP],mid[COPY_OUT],
             mid[CYCLES],hash,mismatches,rc);
    log(line);
    return rc;
}

static int v0_profile_bench(unsigned samples,void (*log)(const char *))
{
    enum { RATED=400000000U, SLOW=200000000U };
    uint32_t original=0,restored=0,parent_hz=0;
    hal_cpm_id_t parent=HAL_CPM_ID_CLK_NONE;
    int rc=IMAGE_ACCEL_UNAVAILABLE;
    int acquired=0;
    if(samples && samples<=MAX_SAMPLES &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&original) && original==RATED &&
       !hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&parent) &&
       !hal_cpm_clk_get_rate_hz(parent,&parent_hz) && parent_hz==2U*RATED){
        rc=image_accel_open();
        acquired=!rc;
    }
    if(acquired){
        const uint32_t ready_at=garden_board_us();
        do{
            rc=image_accel_ready(IMAGE_ACCEL_V0);
            if(rc==IMAGE_ACCEL_PENDING)garden_board_sleep_ms(1);
        }while(rc==IMAGE_ACCEL_PENDING && garden_board_us()-ready_at<250000U);
        if(rc==IMAGE_ACCEL_PENDING)rc=IMAGE_ACCEL_BUSY;
        const uint32_t rates[]={RATED,RATED,RATED,RATED,SLOW,SLOW,RATED,RATED};
        const enum image_accel_v0_kernel kernels[]={
            IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES,IMAGE_ACCEL_V0_KERNEL_BASELINE,
            IMAGE_ACCEL_V0_KERNEL_PACKED_BYTES,IMAGE_ACCEL_V0_KERNEL_PACKED,
            IMAGE_ACCEL_V0_KERNEL_PACKED,IMAGE_ACCEL_V0_KERNEL_BASELINE,
            IMAGE_ACCEL_V0_KERNEL_PACKED,IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES};
        for(unsigned i=0;!rc && i<sizeof(rates)/sizeof(rates[0]);i++)
            rc=v0_profile_cases(samples,rates[i],kernels[i],log);
        if(v0_rate(original))rc=IMAGE_ACCEL_FAILED;
        const int close_rc=image_accel_close();
        if(!rc)rc=close_rc;
    }
    if(hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&restored) || restored!=original)
        rc=IMAGE_ACCEL_FAILED;
    char line[145];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=v0profile original_hz=%" PRIu32
             " restored_hz=%" PRIu32 " rc=%d",original,restored,rc);
    log(line);
    return rc;
}
/* Use only existing PLL outputs; lower the divider rate before changing the
 * V0 mux. No PLL, regulator or boot configuration is changed. */
static int v0_select(hal_cpm_id_t parent,uint32_t rate)
{
    hal_cpm_id_t current;
    if(hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&current))return IMAGE_ACCEL_FAILED;
    if(current!=parent){
        uint32_t source_rate;
        if(hal_cpm_clk_get_rate_hz(current,&source_rate) || v0_rate(source_rate/4U) ||
           hal_cpm_clk_set_parent(HAL_CPM_ID_CLK_CPU_V0,parent))
            return IMAGE_ACCEL_FAILED;
        if(hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&current) || current!=parent)
            return IMAGE_ACCEL_FAILED;
    }
    return v0_rate(rate);
}

static int v0_overclock_bench(unsigned samples,unsigned mhz,void (*log)(const char *))
{
    if(!samples || samples>MAX_SAMPLES)return IMAGE_ACCEL_INVALID;
    if(mhz!=400U && mhz!=500U && mhz!=800U && mhz!=1000U)return IMAGE_ACCEL_INVALID;
    const hal_cpm_id_t target_parent=(mhz==500U || mhz==1000U)?
        HAL_CPM_ID_CLK_MPLL:HAL_CPM_ID_CLK_SCLK_A;
    const uint32_t target=1000000U*mhz;
    uint32_t original=0,restored=0,restored_v1=0,restored_psram=0;
    uint32_t source=0,v1=0,psram=0,apll=0,mpll=0,achieved=0;
    hal_cpm_id_t parent=HAL_CPM_ID_CLK_NONE,restored_parent=HAL_CPM_ID_CLK_NONE;
    int rc=IMAGE_ACCEL_UNAVAILABLE;
    int restore_rc=0;
    int selected=0;
    if(!hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&original) && original==400000000U &&
       !hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&parent) && parent==HAL_CPM_ID_CLK_SCLK_A &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CCLK,&v1) && v1==800000000U &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CGU_PSRAM,&psram) && psram==250000000U &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_APLL,&apll) && apll==800000000U &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_MPLL,&mpll) && mpll==1000000000U &&
       !hal_cpm_clk_get_rate_hz(target_parent,&source)){
        rc=image_accel_open();
        if(!rc){
            const uint32_t ready_at=garden_board_us();
            do{
                rc=image_accel_ready(IMAGE_ACCEL_V0);
                if(rc==IMAGE_ACCEL_PENDING)garden_board_sleep_ms(1);
            }while(rc==IMAGE_ACCEL_PENDING && garden_board_us()-ready_at<250000U);
            if(rc==IMAGE_ACCEL_PENDING)rc=IMAGE_ACCEL_BUSY;
            if(!rc){
                char start[110];
                snprintf(start,sizeof(start),"IMGACCEL oc_start engine=v0 target_hz=%" PRIu32, target);
                log(start);
                selected=1;
                rc=v0_select(target_parent,target);
                if(!rc)rc=hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&achieved)?IMAGE_ACCEL_FAILED:0;
                if(!rc)rc=v0_profile_cases(samples,achieved,IMAGE_ACCEL_V0_KERNEL_BASELINE,log);
            }
            if(selected)restore_rc=v0_select(parent,original);
            if(!rc && !restore_rc && mhz!=400U)
                rc=v0_profile_cases(2U,original,IMAGE_ACCEL_V0_KERNEL_BASELINE,log);
            const int closed=image_accel_close();
            if(!rc)rc=closed;
        }
    }
    if(hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&restored) || restored!=original ||
       hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&restored_parent) || restored_parent!=parent ||
       hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CCLK,&restored_v1) || restored_v1!=v1 ||
       hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CGU_PSRAM,&restored_psram) || restored_psram!=psram)
        restore_rc=IMAGE_ACCEL_FAILED;
    if(!rc)rc=restore_rc;
    char line[270];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=v0oc target_hz=%" PRIu32 " actual_hz=%" PRIu32
        " source_hz=%" PRIu32 " restored_hz=%" PRIu32 " v1_hz=%" PRIu32
        " psram_hz=%" PRIu32 " restore_rc=%d rc=%d",
        target,achieved,source,restored,restored_v1,restored_psram,restore_rc,rc);
    log(line);
    return rc;
}

static int v0_cold_bench(unsigned samples,unsigned mhz,void (*log)(const char *))
{
    uint32_t v0=0,v1=0,psram=0;
    int rc=IMAGE_ACCEL_UNAVAILABLE;
    if(!samples || samples>MAX_SAMPLES || mhz<400U || mhz>600U)return IMAGE_ACCEL_INVALID;
    if(!hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&v0) && v0==mhz*1000000U &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CCLK,&v1) &&
       !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CGU_PSRAM,&psram) && psram==250000000U){
        rc=image_accel_open();
        if(!rc){
            const uint32_t start=garden_board_us();
            do{
                rc=image_accel_ready(IMAGE_ACCEL_V0);
                if(rc==IMAGE_ACCEL_PENDING)garden_board_sleep_ms(1);
            }while(rc==IMAGE_ACCEL_PENDING && garden_board_us()-start<250000U);
            if(rc==IMAGE_ACCEL_PENDING)rc=IMAGE_ACCEL_BUSY;
            if(!rc)rc=v0_profile_cases(samples,v0,IMAGE_ACCEL_V0_KERNEL_BASELINE,log);
            const int closed=image_accel_close();
            if(!rc)rc=closed;
        }
    }
    char line[175];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=v0cold actual_hz=%" PRIu32
        " v1_hz=%" PRIu32 " psram_hz=%" PRIu32 " rc=%d",v0,v1,psram,rc);
    log(line);
    return rc;
}

#endif

int garden_image_accel_bench(const char *mode,unsigned samples,unsigned filters,void (*log)(const char *))
{
    if(pending_blend || pending_conv){
        if(pending_blend && !image_accel_discard(pending_blend))pending_blend=0;
        if(pending_conv && !image_accel_discard(pending_conv))pending_conv=0;
        if(pending_blend || pending_conv)return IMAGE_ACCEL_BUSY;
        const int close_rc=image_accel_close();
        if(close_rc)return close_rc;
    }
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
    if(direct_pending && !image_accel_v0_psram_discard(direct_pending))direct_pending=0;
    if(!strcmp(mode,"v0direct"))return direct_bench(samples,log);
#endif
    if(!strcmp(mode,"clocks"))return garden_image_clock_bench(log);
    if(!strcmp(mode,"tnpudiv"))return garden_image_clock_trial(filters,samples,log,garden_image_accel_bench);
#if defined(IMAGE_ACCEL_ENABLE_V0)
    if(!strcmp(mode,"v0profile"))return v0_profile_bench(samples,log);
    if(!strcmp(mode,"v0oc"))return v0_overclock_bench(samples,filters,log);
    if(!strcmp(mode,"v0cold"))return v0_cold_bench(samples,filters,log);
#endif
    if(!strcmp(mode,"gfx"))return garden_graphics_bench(samples,log);
    if(!strcmp(mode,"glass"))return habitat_glass_bench(samples,log);
    if(!strcmp(mode,"fixture")){
        const int rc=image_accel_tnpu_check();
        if(rc)garden_board_sleep_ms(30);
        char line[80];
        snprintf(line,sizeof(line),"IMGACCEL bench mode=fixture rc=%d",rc);
        log(line);
        return rc;
    }
    const int use_v0=!strcmp(mode,"v0") || !strcmp(mode,"both") || !strcmp(mode,"bankboth");
    const int bankref=!strcmp(mode,"bankref");
    const int use_tnpu=!strcmp(mode,"tnpu") || !strcmp(mode,"both") ||
        !strcmp(mode,"banktnpu") || !strcmp(mode,"bankboth") || bankref;
    const int bank=!strcmp(mode,"bankcpu") || !strcmp(mode,"banktnpu") || !strcmp(mode,"bankboth") || bankref;
    if((!use_v0 && !use_tnpu && strcmp(mode,"cpu") && !bank) || !samples || samples>MAX_SAMPLES ||
       (bank && (!filters || filters>BANK_MAX)))return IMAGE_ACCEL_INVALID;
    image_accel_job_t blend={.engine=use_v0?IMAGE_ACCEL_V0:IMAGE_ACCEL_CPU,
        .operation=IMAGE_ACCEL_BLEND565,.work.blend={base,tint,alpha,blended,BLEND_PIXELS}};
    image_accel_job_t conv={.engine=use_tnpu?IMAGE_ACCEL_TNPU:IMAGE_ACCEL_CPU,
        .operation=IMAGE_ACCEL_FILTER3,
        .work.filter={input,filtered,EDGE,EDGE,{-1,0,1,-2,0,2,-1,0,1}}};
    image_accel_blend_t expected_blend=blend.work.blend;
    image_accel_filter_t expected_conv=conv.work.filter;
    expected_blend.out=blend_gold;
    expected_conv.out=filter_gold;
    const unsigned row_bytes=bank?EDGE*filters+BANK_PAD:EDGE;
    uint8_t *conv_out=bank?bank_out:filtered;
    uint8_t *conv_gold=bank?bank_gold:filter_gold;
    if(bank){
        prepare_bank(filters);
        conv.operation=IMAGE_ACCEL_FILTER_BANK3;
        conv.work.bank=(image_accel_filter_bank_t){input,conv_out,EDGE,row_bytes,&bank_kernels[0][0],
            (uint8_t)filters};
    }

    uint32_t total[MAX_SAMPLES],blend_time[MAX_SAMPLES],conv_time[MAX_SAMPLES],overlap[MAX_SAMPLES];
    uint32_t blend_submit[MAX_SAMPLES],conv_submit[MAX_SAMPLES];
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    uint32_t native_prepare[MAX_SAMPLES],native_run[MAX_SAMPLES],native_collect[MAX_SAMPLES],native_edge[MAX_SAMPLES];
#endif
    uint32_t prep_us=0,native_us=0,collect_us=0,edge_us=0;
    unsigned collected=0,mismatches=0;
    uint32_t cold_us=0,hash=UINT32_C(2166136261),input_hash=UINT32_C(2166136261);
    int rc=image_accel_open();
    const int opened=rc==0;
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    if(!rc && use_tnpu && image_accel_tnpu_set_reference_collect(bankref))
        rc=IMAGE_ACCEL_BUSY;
#endif
    if(opened && !rc && use_v0){
        const uint32_t start=garden_board_us();
        do{
            rc=image_accel_ready(IMAGE_ACCEL_V0);
            if(rc==IMAGE_ACCEL_PENDING)garden_board_sleep_ms(1);
        }while(rc==IMAGE_ACCEL_PENDING && garden_board_us()-start<250000U);
        if(rc==IMAGE_ACCEL_PENDING)rc=IMAGE_ACCEL_FAILED;
    }
    for(unsigned i=0;!rc && i<=samples;i++){
        fixture(i);
        image_accel_blend_cpu(&expected_blend);
        if(bank){
            for(unsigned p=0;p<sizeof(input);p++)input[p]=bank_snapshot[(p+i)%sizeof(input)];
            image_accel_filter_bank_t expected=conv.work.bank;
            expected.out=conv_gold;
            memset(conv_out,0xa5,EDGE*row_bytes);
            memset(conv_gold,0xa5,EDGE*row_bytes);
            image_accel_filter_bank_cpu(&expected);
        }else{
            image_accel_filter_cpu(&expected_conv);
        }
        image_accel_result_t blend_stats={0},conv_stats={0};
        uint32_t queued_overlap=0;
        const uint32_t start=garden_board_us();
        rc=pair(&blend,&conv,&blend_stats,&conv_stats,&queued_overlap);
        const uint32_t elapsed=garden_board_us()-start;
        if(rc)break;
        for(unsigned cell=0;cell<BLEND_PIXELS;cell++)
            mismatches+=blended[cell]!=blend_gold[cell];
        for(unsigned cell=0;cell<EDGE*row_bytes;cell++)
            mismatches+=conv_out[cell]!=conv_gold[cell];
        if(i==0){
            cold_us=elapsed;
            continue;
        }
        for(unsigned cell=0;cell<BLEND_PIXELS;cell++){
            hash=(hash^blended[cell])*UINT32_C(16777619);
            input_hash=(input_hash^base[cell]^((unsigned)tint[cell]<<16)^alpha[cell])*UINT32_C(16777619);
        }
        for(unsigned cell=0;cell<EDGE*row_bytes;cell++)
            hash=(hash^conv_out[cell])*UINT32_C(16777619);
        for(unsigned cell=0;cell<sizeof(input);cell++)
            input_hash=(input_hash^input[cell])*UINT32_C(16777619);
        insert(total,collected,elapsed);
        insert(blend_time,collected,blend_stats.elapsed_us);
        insert(conv_time,collected,conv_stats.elapsed_us);
        insert(blend_submit,collected,blend_stats.submit_us);
        insert(conv_submit,collected,conv_stats.submit_us);
        insert(overlap,collected,queued_overlap);
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
        if(use_tnpu){
            image_accel_tnpu_times_t stage;
            if(image_accel_tnpu_last_times(&stage)){
                rc=IMAGE_ACCEL_FAILED;
                break;
            }
            insert(native_prepare,collected,stage.prepare_us);
            insert(native_run,collected,stage.completion_us);
            insert(native_collect,collected,stage.collect_us);
            insert(native_edge,collected,stage.edge_us);
        }
#endif
        collected++;
    }
    if(opened){
        const int close_result=image_accel_close();
        if(!rc)rc=close_result;
    }
    if(mismatches && !rc)rc=IMAGE_ACCEL_FAILED;
    if(rc)garden_board_sleep_ms(30);
    char line[505];
    const unsigned middle=collected/2U;
    const unsigned tail=collected?(95U*collected+99U)/100U-1U:0;
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    if(use_tnpu && collected){
        prep_us=native_prepare[middle];
        native_us=native_run[middle];
        collect_us=native_collect[middle];
        edge_us=native_edge[middle];
    }
    if(opened && !pending_conv)image_accel_tnpu_set_reference_collect(0);
#endif
    snprintf(line,sizeof(line),"IMGACCEL bench mode=%s samples=%u blend_path=%s conv_path=%s "
             "total_p50_us=%" PRIu32 " total_p95_us=%" PRIu32 " blend_us=%" PRIu32
             " conv_us=%" PRIu32 " overlap_us=%" PRIu32 " hash=%08" PRIx32
             " mismatches=%u rc=%d input_hash=%08" PRIx32 " blend_submit_us=%" PRIu32
             " conv_submit_us=%" PRIu32 " cold_us=%" PRIu32 " filters=%u"
             " native_prepare_us=%" PRIu32 " native_wait_us=%" PRIu32 " native_collect_us=%" PRIu32 " native_edge_us=%" PRIu32,
             mode,collected,engine_name(blend.engine),engine_name(conv.engine),
             collected?total[middle]:0U,collected?total[tail]:0U,collected?blend_time[middle]:0U,
             collected?conv_time[middle]:0U,collected && use_v0 && use_tnpu?overlap[middle]:0U,hash,mismatches,rc,
             input_hash,collected?blend_submit[middle]:0U,collected?conv_submit[middle]:0U,cold_us,bank?filters:1U,
             prep_us,native_us,collect_us,edge_us);
    log(line);
    return rc;
}
