#include "graphics_lab_clocks.h"
#include "hal_cpm.h"
#include "im_shell.h"

#include <inttypes.h>
#include <stdint.h>
#include <string.h>

#if defined(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0) || \
    defined(RATED_SPL_792_SELECTED)
#define LAB_SPL_792_SELECTED 1
#else
#define LAB_SPL_792_SELECTED 0
#endif

enum {
    CLOCK_V1_STOCK=800000000U,
    CLOCK_V1_FAST=1000000000U,
    CLOCK_V0_STOCK=400000000U,
    CLOCK_V0_FAST=500000000U,
    CLOCK_PSRAM=250000000U,
    CLOCK_BUS=200000000U,
    CLOCK_RATED_V1=792000000U,
    CLOCK_RATED_L2=396000000U,
    CLOCK_RATED_V0=396000000U,
    CLOCK_RATED_BUS=198000000U,
};

struct lab_clock_set {
    uint32_t v1,l2,v0,psram,h1,h2,apll,mpll;
    hal_cpm_id_t cpu_parent,v0_parent;
};

static const struct {
    const char *name;
    int fast_v1,fast_v0;
} profiles[]={
    {"stock",0,0},
    {"v0-fast",0,1},
    {"v1-fast",1,0},
    {"both-fast",1,1},
};

static int read_clocks(struct lab_clock_set *c)
{
    return hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CCLK,&c->v1) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_L2CLK,&c->l2) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CPU_V0,&c->v0) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_CGU_PSRAM,&c->psram) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_H1CLK,&c->h1) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_H2CLK,&c->h2) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_APLL,&c->apll) ||
           hal_cpm_clk_get_rate_hz(HAL_CPM_ID_CLK_MPLL,&c->mpll) ||
           hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CCLK,&c->cpu_parent) ||
           hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&c->v0_parent);
}

static int fixed_clocks(const struct lab_clock_set *c)
{
    return c->psram==CLOCK_PSRAM && c->h1==CLOCK_BUS && c->h2==CLOCK_BUS &&
           c->apll==CLOCK_V1_STOCK && c->mpll==CLOCK_V1_FAST;
}

static int matching(const struct lab_clock_set *c,unsigned p)
{
    const int fast_v1=profiles[p].fast_v1,fast_v0=profiles[p].fast_v0;
    return fixed_clocks(c) &&
           c->v1==(fast_v1?CLOCK_V1_FAST:CLOCK_V1_STOCK) && c->l2==c->v1/2U &&
           c->cpu_parent==(fast_v1?HAL_CPM_ID_CLK_MPLL:HAL_CPM_ID_CLK_SCLK_A) &&
           c->v0==(fast_v0?CLOCK_V0_FAST:CLOCK_V0_STOCK) &&
           c->v0_parent==(fast_v0?HAL_CPM_ID_CLK_MPLL:HAL_CPM_ID_CLK_SCLK_A);
}

static int rated_792_domain(const struct lab_clock_set *c)
{
    return c->v1==CLOCK_RATED_V1 || c->l2==CLOCK_RATED_L2 ||
           c->v0==CLOCK_RATED_V0 || c->apll==CLOCK_RATED_V1 ||
           c->h1==CLOCK_RATED_BUS || c->h2==CLOCK_RATED_BUS;
}

static int rated_792(const struct lab_clock_set *c)
{
    return c->v1==CLOCK_RATED_V1 && c->l2==CLOCK_RATED_L2 &&
           c->v0==CLOCK_RATED_V0 && c->psram==CLOCK_PSRAM &&
           c->h1==CLOCK_RATED_BUS && c->h2==CLOCK_RATED_BUS &&
           c->apll==CLOCK_RATED_V1 && c->mpll==CLOCK_V1_FAST &&
           c->cpu_parent==HAL_CPM_ID_CLK_SCLK_A &&
           c->v0_parent==HAL_CPM_ID_CLK_SCLK_A;
}

static const char *active_profile(const struct lab_clock_set *c)
{
    if(c->v1==CLOCK_RATED_V1 || c->l2==CLOCK_RATED_L2 ||
       c->v0==CLOCK_RATED_V0 || c->apll==CLOCK_RATED_V1 ||
       c->h1==CLOCK_RATED_BUS || c->h2==CLOCK_RATED_BUS)
        return rated_792(c) ? "stock" : "unknown";
    if(LAB_SPL_792_SELECTED)
        return "unknown";
    for(unsigned p=0;p<sizeof(profiles)/sizeof(profiles[0]);p++)
        if(matching(c,p))return profiles[p].name;
    return "unknown";
}

static int exact_rate(hal_cpm_id_t id,uint32_t rate)
{
    uint32_t actual;
    if(hal_cpm_clk_get_rate_hz(id,&actual))return -1;
    if(actual==rate)return 0;
    return hal_cpm_clk_set_rate_hz(id,rate) ||
           hal_cpm_clk_get_rate_hz(id,&actual) || actual!=rate?-1:0;
}

/* Both CPU dividers are /2 before switching the common source, so the
 * CCLK:L2 relationship remains a valid integer while PLLs remain fixed. */
static int select_v1(int fast)
{
    const hal_cpm_id_t target=fast?HAL_CPM_ID_CLK_MPLL:HAL_CPM_ID_CLK_SCLK_A;
    hal_cpm_id_t current;
    uint32_t parent_hz;
    if(hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CCLK,&current) ||
       hal_cpm_clk_get_rate_hz(current,&parent_hz))return -1;
    if(current!=target){
        if(exact_rate(HAL_CPM_ID_CLK_L2CLK,parent_hz/2U) ||
           exact_rate(HAL_CPM_ID_CLK_CCLK,parent_hz/2U) ||
           hal_cpm_clk_set_parent(HAL_CPM_ID_CLK_CCLK,target) ||
           hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CCLK,&current) || current!=target)
            return -1;
    }
    const uint32_t cclk=fast?CLOCK_V1_FAST:CLOCK_V1_STOCK;
    if(exact_rate(HAL_CPM_ID_CLK_L2CLK,cclk/2U))return -1;
    return exact_rate(HAL_CPM_ID_CLK_CCLK,cclk);
}

static int select_v0(int fast)
{
    const hal_cpm_id_t target=fast?HAL_CPM_ID_CLK_MPLL:HAL_CPM_ID_CLK_SCLK_A;
    hal_cpm_id_t current;
    uint32_t parent_hz;
    if(hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&current) ||
       hal_cpm_clk_get_rate_hz(current,&parent_hz))return -1;
    if(current!=target){
        if(exact_rate(HAL_CPM_ID_CLK_CPU_V0,parent_hz/4U) ||
           hal_cpm_clk_set_parent(HAL_CPM_ID_CLK_CPU_V0,target) ||
           hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0,&current) || current!=target)
            return -1;
    }
    return exact_rate(HAL_CPM_ID_CLK_CPU_V0,fast?CLOCK_V0_FAST:CLOCK_V0_STOCK);
}

int graphics_lab_clock_command(int argc,char **argv)
{
    struct lab_clock_set current={0};
    int rc=read_clocks(&current)?-1:0;
    int rollback_rc=0;
    const char *requested=argc>1?argv[1]:"read";
    if(!rc && (LAB_SPL_792_SELECTED || rated_792(&current) ||
               rated_792_domain(&current))){
        /* 792 rated clocks are read-only: never enter the legacy switch or
         * rollback path. Only an exact stock verification is accepted. */
        if(argc>1){
            if(argc==2 && !strcmp(requested,"stock") && rated_792(&current))
                rc=0;
            else
                rc=-2;
        }
    }else if(!rc && argc>1){
        unsigned n=sizeof(profiles)/sizeof(profiles[0]),p=0;
        for(;p<n;p++)if(!strcmp(requested,profiles[p].name))break;
        if(argc!=2 || p==n || !fixed_clocks(&current) ||
           !strcmp(active_profile(&current),"unknown")){
            rc=-2;
        }else{
            im_shell_printf("GLAB clock_start profile=%s\n",requested);
            if(select_v1(profiles[p].fast_v1) || select_v0(profiles[p].fast_v0) ||
               read_clocks(&current) || !matching(&current,p)){
                rc=-1;
                const int r1=select_v1(0);
                const int r0=select_v0(0);
                if(r1 || r0 || read_clocks(&current) || !matching(&current,0U))rollback_rc=-1;
            }
        }
    }
    im_shell_printf("GLAB clock requested=%s active=%s v1_hz=%" PRIu32
                    " l2_hz=%" PRIu32 " v0_hz=%" PRIu32 " psram_hz=%" PRIu32
                    " h1_hz=%" PRIu32 " h2_hz=%" PRIu32 " rollback_rc=%d rc=%d\n",
                    requested,active_profile(&current),current.v1,current.l2,current.v0,
                    current.psram,current.h1,current.h2,rollback_rc,rc);
    return rc;
}
