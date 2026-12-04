#include "garden_image_clocks.h"
#include "hal_cpm.h"
#include "image_accel.h"
#include "im_time.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#if defined(IMAGE_ACCEL_ENABLE_TNPU)
#include "hal_tnpu_ctl.h"
#include "image_accel_tnpu.h"
#include "im_cache.h"
#include "tnpu_base.h"

/* The SDK PSRAM speed test uses the same TNPU mcycle CSR. Run from
 * the existing memory map with the normal TNPU service and PMA. */
__asm__(
    ".pushsection .text.garden_tnpu_cycle_probe,\"ax\",@progbits\n"
    ".balign 64\n"
    ".global garden_tnpu_cycle_probe\n"
    ".type garden_tnpu_cycle_probe,@function\n"
    "garden_tnpu_cycle_probe:\n"
    "  csrr t0,0xb00\n"
    "1:csrr t1,0xb00\n"
    "  sub t1,t1,t0\n"
    "  bltu t1,a0,1b\n"
    "  sw t1,4(a3)\n"
    "  fence rw,rw\n"
    "  li t2,1\n"
    "  sw t2,0(a3)\n"
    "  fence rw,rw\n"
    "  ret\n"
    "garden_tnpu_cycle_probe_end:\n"
    ".size garden_tnpu_cycle_probe,.-garden_tnpu_cycle_probe\n"
    ".popsection\n");

extern const uint8_t garden_tnpu_cycle_probe[],garden_tnpu_cycle_probe_end[];
static volatile uint32_t cycle_result[16] __attribute__((aligned(64)));
static unsigned last_probe_job;
static int last_probe_pending;

static int clock_sample(uint32_t target,uint32_t *cycles,uint32_t *elapsed_us)
{
    uintptr_t result=(uintptr_t)&cycle_result[0];
    if(last_probe_pending){
        if(tnpu_wait(last_probe_job,0))return IMAGE_ACCEL_BUSY;
        last_probe_pending=0;
    }
    cycle_result[0]=0;
    cycle_result[1]=0;
    sys_cache_data_clean_invalidate_by_addr((void *)result,sizeof(cycle_result));
    const uint32_t start=(uint32_t)sys_time_get_us();
    if(tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,(uintptr_t)garden_tnpu_cycle_probe,
        target,0U,0U,result,&last_probe_job))return IMAGE_ACCEL_FAILED;
    last_probe_pending=1;
    if(tnpu_wait(last_probe_job,500))return IMAGE_ACCEL_BUSY;
    last_probe_pending=0;
    *elapsed_us=(uint32_t)sys_time_get_us()-start;
    sys_cache_data_invalidate_by_addr((void *)result,sizeof(cycle_result));
    *cycles=cycle_result[1];
    if(cycle_result[0]!=1U || *cycles<target || *cycles-target>1000U || !*elapsed_us)
        return IMAGE_ACCEL_FAILED;
    return 0;
}

static int clock_tnpu(uint32_t *hz,uint32_t *short_us,uint32_t *long_us,
                      uint32_t *min_hz,uint32_t *max_hz)
{
    if(tnpu_init())return IMAGE_ACCEL_FAILED;
    sys_cache_data_clean_by_range((uintptr_t)garden_tnpu_cycle_probe,
                                  (uintptr_t)garden_tnpu_cycle_probe_end);
    uint32_t short_cycles,long_cycles;
    if(clock_sample(200000U,&short_cycles,short_us))return IMAGE_ACCEL_FAILED;
    uint32_t rates[5];
    *min_hz=UINT32_MAX;
    for(unsigned i=0;i<5U;i++){
        int rc;
        /* Alternate ordering to distribute one-time and timer jitter. */
        if(i&1U){
            rc=clock_sample(12000000U,&long_cycles,long_us);
            if(!rc)rc=clock_sample(2000000U,&short_cycles,short_us);
        }else{
            rc=clock_sample(2000000U,&short_cycles,short_us);
            if(!rc)rc=clock_sample(12000000U,&long_cycles,long_us);
        }
        if(rc)return rc;
        if(*long_us<=*short_us || long_cycles<=short_cycles)return IMAGE_ACCEL_FAILED;
        const uint64_t rate=(uint64_t)(long_cycles-short_cycles)*1000000ULL/(*long_us-*short_us);
        if(rate>UINT32_MAX || rate<1000000ULL)return IMAGE_ACCEL_FAILED;
        if(rate<*min_hz)*min_hz=(uint32_t)rate;
        if(rate>*max_hz)*max_hz=(uint32_t)rate;
        unsigned position=i;
        for(;position && rates[position-1]>(uint32_t)rate;position--)
            rates[position]=rates[position-1];
        rates[position]=(uint32_t)rate;
    }
    *hz=rates[2];
    return 0;
}
#endif

int garden_image_clock_bench(void (*log)(const char *))
{
    uint32_t v1=0,v0=0,psram=0,h1=0,h2=0,parent_hz=0;
    uint32_t tnpu=0,short_us=0,long_us=0,min_hz=0,max_hz=0;
    hal_cpm_id_t parent=HAL_CPM_ID_CLK_NONE;
    const int rates_ok=!hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CCLK,&v1) &&
        !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&v0) &&
        !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CGU_PSRAM,&psram) &&
        !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_H1CLK,&h1) &&
        !hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_H2CLK,&h2) &&
        !hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&parent) &&
        !hal_cpm_clk_get_rate_hz(parent,&parent_hz);
    int rc=IMAGE_ACCEL_UNAVAILABLE;
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    rc=image_accel_open();
    if(!rc){
        rc=clock_tnpu(&tnpu,&short_us,&long_us,&min_hz,&max_hz);
        const int closed=image_accel_close();
        if(!rc)rc=closed;
    }
#endif
    if(!rc && !rates_ok)rc=IMAGE_ACCEL_FAILED;
    char line[310];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=clocks v1_hz=%" PRIu32 " v0_hz=%" PRIu32
        " v0_parent_hz=%" PRIu32 " v0_div=%" PRIu32 " h1_hz=%" PRIu32 " h2_hz=%" PRIu32
        " psram_hz=%" PRIu32 " tnpu_mcycle_hz=%" PRIu32 " min_hz=%" PRIu32 " max_hz=%" PRIu32
        " last_short_us=%" PRIu32 " last_long_us=%" PRIu32 " rc=%d",
        v1,v0,parent_hz,v0?parent_hz/v0:0,h1,h2,psram,tnpu,min_hz,max_hz,short_us,long_us,rc);
    log(line);
    return rc;
}


#if defined(IMAGE_ACCEL_ENABLE_TNPU)
static int clock_fixture(unsigned samples,uint32_t *whole_us,uint32_t *wait_us)
{
    uint32_t totals[32], waits[32];
    int rc=image_accel_open();
    if(rc)return rc;

    for(unsigned i=0;!rc && i<=samples;i++){
        const uint32_t start=(uint32_t)sys_time_get_us();
        rc=image_accel_tnpu_fixture_submit();
        if(!rc)rc=image_accel_tnpu_fixture_wait(200U);
        if(rc)break;
        const uint32_t total=(uint32_t)sys_time_get_us()-start;
        image_accel_tnpu_times_t timing;
        rc=image_accel_tnpu_last_times(&timing);
        if(!rc && i){
            unsigned j=i-1U;
            for(;j && totals[j-1]>total;j--)totals[j]=totals[j-1];
            totals[j]=total;
            j=i-1U;
            for(;j && waits[j-1]>timing.completion_us;j--)waits[j]=waits[j-1];
            waits[j]=timing.completion_us;
        }
    }

    if(!rc){
        *whole_us=totals[samples/2U];
        *wait_us=waits[samples/2U];
    }
    if(rc)image_accel_tnpu_discard(0);
    image_accel_tnpu_release();
    const int closed=image_accel_close();
    return rc?IMAGE_ACCEL_FAILED:closed;
}
#endif


#if defined(IMAGE_ACCEL_ENABLE_TNPU)
static int exact_rate(hal_cpm_id_t id,uint32_t desired)
{
    uint32_t actual;
    if(hal_cpm_clk_get_rate_hz(id,&actual))return IMAGE_ACCEL_FAILED;
    if(actual==desired)return 0;
    return hal_cpm_clk_set_rate_hz(id,desired) ||
           hal_cpm_clk_get_rate_hz(id,&actual) || actual!=desired?IMAGE_ACCEL_FAILED:0;
}

/* CCLK/L2 are a shared mux. Keep their documented integer ratio valid
 * throughout each transition, including rollback. Both PLLs stay fixed. */
static int cpu_l2_mpll(uint32_t l2_target)
{
    if(exact_rate(HAL_CPM_ID_CLK_CCLK,400000000U) ||
       hal_cpm_clk_set_parent(HAL_CPM_ID_CLK_CCLK,HAL_CPM_ID_CLK_MPLL))
        return IMAGE_ACCEL_FAILED;
    const uint32_t cpu_target=l2_target==1000000000U?l2_target:500000000U;
    if(exact_rate(HAL_CPM_ID_CLK_CCLK,cpu_target) ||
       exact_rate(HAL_CPM_ID_CLK_L2CLK,l2_target))return IMAGE_ACCEL_FAILED;
    return 0;
}

static int cpu_l2_restore(void)
{
    hal_cpm_id_t parent;
    if(hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CCLK,&parent))return IMAGE_ACCEL_FAILED;
    if(parent==HAL_CPM_ID_CLK_MPLL){
        if(exact_rate(HAL_CPM_ID_CLK_L2CLK,500000000U) ||
           exact_rate(HAL_CPM_ID_CLK_CCLK,500000000U) ||
           hal_cpm_clk_set_parent(HAL_CPM_ID_CLK_CCLK,HAL_CPM_ID_CLK_SCLK_A))
            return IMAGE_ACCEL_FAILED;
    }else if(parent!=HAL_CPM_ID_CLK_SCLK_A){
        return IMAGE_ACCEL_FAILED;
    }
    if(exact_rate(HAL_CPM_ID_CLK_L2CLK,400000000U) ||
       exact_rate(HAL_CPM_ID_CLK_CCLK,800000000U))return IMAGE_ACCEL_FAILED;
    return 0;
}
#endif

int garden_image_clock_trial(unsigned profile,unsigned samples,void (*log)(const char *),
                             int (*run)(const char *,unsigned,unsigned,void (*)(const char *)))
{
#if !defined(IMAGE_ACCEL_ENABLE_TNPU)
    (void)profile;(void)samples;(void)log;(void)run;
    return IMAGE_ACCEL_UNAVAILABLE;
#else
    static const struct {
        hal_cpm_id_t id;
        uint32_t normal,probe;
        const char *name;
    } targets[]={
        {HAL_CPM_ID_CLK_NONE,0U,0U,"stock"},
        {HAL_CPM_ID_CLK_CCLK,800000000U,400000000U,"v1"},
        {HAL_CPM_ID_CLK_L2CLK,400000000U,200000000U,"l2"},
        {HAL_CPM_ID_CLK_H1CLK,200000000U,100000000U,"h1"},
        {HAL_CPM_ID_CLK_H2CLK,200000000U,100000000U,"h2"},
        {HAL_CPM_ID_CLK_CPU_V0,400000000U,200000000U,"v0"},
        {HAL_CPM_ID_CLK_L2CLK,400000000U,500000000U,"l2_mpll500"},
        {HAL_CPM_ID_CLK_L2CLK,400000000U,800000000U,"l2_apll800"},
        {HAL_CPM_ID_CLK_L2CLK,400000000U,1000000000U,"l2_mpll1000"},
    };
    if(profile>=sizeof(targets)/sizeof(targets[0]) || !samples || samples>32U)
        return IMAGE_ACCEL_INVALID;

    const hal_cpm_id_t domain=targets[profile].id;
    const uint32_t normal=targets[profile].normal;
    const uint32_t probe=targets[profile].probe;
    uint32_t actual=0,restored=0,whole_us=0,wait_us=0;
    int rc=0,restore_rc=0,changed=0;
    const int shared_mux=profile==6U || profile==8U;
    if(profile>=6U){
        uint32_t cpu,apll,mpll,ram;
        hal_cpm_id_t parent;
        if(hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CCLK,&cpu) || cpu!=800000000U ||
           hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CCLK,&parent) || parent!=HAL_CPM_ID_CLK_SCLK_A ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_APLL,&apll) || apll!=800000000U ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_MPLL,&mpll) || mpll!=1000000000U ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CGU_PSRAM,&ram) || ram!=250000000U)
            return IMAGE_ACCEL_UNAVAILABLE;
    }
    char line[255];
    if(profile){
        if(hal_cpm_clk_get_rate_hz(domain,&actual) || actual!=normal)
            rc=IMAGE_ACCEL_UNAVAILABLE;
        else{
            snprintf(line,sizeof(line),"IMGACCEL tnpuset domain=%s target_hz=%" PRIu32,
                     targets[profile].name,probe);
            log(line);
            changed=1;
            rc=shared_mux?cpu_l2_mpll(probe):exact_rate(domain,probe);
            if(!rc && hal_cpm_clk_get_rate_hz(domain,&actual))rc=IMAGE_ACCEL_FAILED;
        }
    }
    if(!rc)rc=garden_image_clock_bench(log);
    if(!rc)rc=clock_fixture(samples,&whole_us,&wait_us);
    if(!rc && run && (profile==0U || profile>=6U))rc=run("banktnpu",samples,64U,log);
    if(changed){
        restore_rc=shared_mux?cpu_l2_restore():exact_rate(domain,normal);
        if(!restore_rc && hal_cpm_clk_get_rate_hz(domain,&restored))restore_rc=IMAGE_ACCEL_FAILED;
    }
    if(!rc)rc=restore_rc;
    snprintf(line,sizeof(line),"IMGACCEL bench mode=tnpudiv domain=%s actual_hz=%" PRIu32
        " restored_hz=%" PRIu32 " samples=%u native_whole_us=%" PRIu32 " native_wait_us=%" PRIu32
        " restore_rc=%d rc=%d",targets[profile].name,actual,restored,samples,whole_us,wait_us,restore_rc,rc);
    log(line);
    return rc;
#endif
}
