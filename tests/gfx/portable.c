#include "gfx_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {
    _Alignas(16) unsigned char mem[3][512];
    unsigned pages, clock, end, claimed, synced, epoch, depth;
    bool ack, stuck, busy, error, missing, cache_error;
} sim;
static int geometry(void *ctx, gfx_geometry_t *g)
{
    sim *m=ctx;
    if (m->pages==2)
        *g=(gfx_geometry_t){GFX_FMT_RGB565,13,11,2,90,36,396,
                            {m->mem[0],m->mem[1]},false};
    else
        *g=(gfx_geometry_t){GFX_FMT_A8,19,7,3,270,25,175,
                            {m->mem[0],m->mem[1],m->mem[2]},true};
    return 0;
}
static int sync_page(void *ctx,unsigned slot,const gfx_damage_t *d)
{
    sim *m=ctx;
    assert(!m->depth && slot<m->pages && (!d || d->count<=GFX_MAX_DAMAGE));
    m->synced=slot+1;
    return m->cache_error?-1:0;
}
static int flip(void *ctx,unsigned slot)
{
    sim *m=ctx;
    assert(m->synced==slot+1 && !m->depth);
    m->synced=0;
    m->claimed=slot+1;
    return m->error?-1:0;
}
static bool count(void *ctx,uint32_t *n)
{
    sim *m=ctx;
    *n=m->end;
    return !m->missing;
}
static gfx_scan_proof_t prove(void *ctx,unsigned slot,bool active)
{
    sim *m=ctx;
    assert(m->claimed==slot+1);
    return (gfx_scan_proof_t){m->end,0,!m->missing,active && m->ack && !m->stuck,0};
}
static int stop(void *ctx)
{
    sim *m=ctx;
    if(m->busy)return -1;
    m->claimed=m->end=0;
    ++m->epoch;
    return 0;
}
static void event(sim *m,unsigned epoch,unsigned n){if(m->epoch==epoch)m->end=n;}
static uint32_t clock_us(void *ctx){return ((sim*)ctx)->clock;}
static void yield(void *ctx){((sim*)ctx)->clock+=1000;}
static void lock(void *ctx){sim *m=ctx;assert(!m->depth);++m->depth;}
static void unlock(void *ctx){sim *m=ctx;assert(m->depth==1);--m->depth;}
static const gfx_display_ops_t ops={geometry,sync_page,flip,count,prove,stop,clock_us,yield,lock,unlock};
int main(void)
{
    sim a={.pages=2,.end=15},b={.pages=3,.ack=true};
    gfx_swapchain_t x={0},y={0};
    gfx_surface_t u,v;
    assert(!gfx_swapchain_open(&x,&ops,&a,false));
    assert(!gfx_swapchain_open(&y,&ops,&b,true));
    assert(gfx_swapchain_open(&y,&ops,&b,true));
    assert(!gfx_swapchain_acquire(&x,&u) && !gfx_swapchain_acquire(&y,&v));
    assert(u.planes[0].stride==36 && v.planes[0].stride==25 && y.info.rotation==270);
    assert(gfx_swapchain_close(&x));
    assert(!gfx_swapchain_present(&x,33,NULL));
    assert(!gfx_swapchain_present(&y,4,NULL) && !b.claimed);
    assert(!gfx_swapchain_acquire(&y,&v));
    assert(gfx_swapchain_present(&y,4,NULL)<0 && y.pipeline.obs_queue_timeouts==1);
    assert(gfx_swapchain_pump(&y)==1 && y.pipeline.confirmed==1);
    event(&a,0,14);
    assert(gfx_swapchain_acquire(&x,&u)<0); /* older event */
    event(&a,0,15);
    assert(gfx_swapchain_acquire(&x,&u)<0); /* duplicate */
    event(&a,0,16);
    assert(!gfx_swapchain_acquire(&x,&u));
    a.missing=true;
    assert(!gfx_swapchain_present(&x,7,NULL));
    assert(gfx_swapchain_wait_idle(&x)<0); /* lost event */
    a.missing=false;
    a.end=UINT32_MAX;
    assert(gfx_swapchain_acquire(&x,&u)<0);
    a.end=0;
    assert(!gfx_swapchain_acquire(&x,&u));
    b.stuck=true;
    assert(!gfx_swapchain_acquire(&y,&v));
    assert(!gfx_swapchain_present(&y,3,NULL) && gfx_swapchain_pump(&y)==1);
    assert(gfx_swapchain_wait_idle(&y)<0 && y.pipeline.retiring>=0);
    ++b.end;
    assert(!gfx_swapchain_wait_idle(&y));
    a.error=true;
    assert(gfx_swapchain_present(&x,7,NULL)<0);
    a.busy=true;
    assert(gfx_swapchain_close(&x)<0 && gfx_swapchain_acquire(&x,&u)<0);
    a.busy=a.error=false;
    assert(!gfx_swapchain_close(&x) && !gfx_swapchain_open(&x,&ops,&a,false));
    assert(!gfx_swapchain_acquire(&x,&u) && !gfx_swapchain_present(&x,1,NULL));
    event(&a,0,42);
    assert(gfx_swapchain_acquire(&x,&u)<0);
    event(&a,1,1);
    assert(!gfx_swapchain_acquire(&x,&u));
    a.cache_error=true;
    assert(gfx_swapchain_present(&x,7,NULL)<0 && a.claimed==2);
    assert(!gfx_swapchain_close(&x) && !gfx_swapchain_close(&y));
    printf("portable two instances 2/3 pages rotate 90/270 RGB/A8 backpressure lock restart OK size=%zu\n",sizeof(x));
}
