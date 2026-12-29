#include "gfx_device.h"
#include "graphics565_pixels.h"
#include "graphics565.h"
#include "mock_backends.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

unsigned new_v1_hits;
static gfx_context_t ctx;
static _Alignas(64) uint8_t src[1056],dst[1056];
static gfx_job_t task;
static unsigned hits,refused,late;
static int mode;
static uint64_t token;
static const gfx_job_t *held;

#ifdef EXTRA_2D
static int start(void *p,const gfx_job_t *j,uint64_t t)
{
    assert(p==&mode && !held);
    uint64_t unused;
    assert(gfx_submit(&ctx,j,&unused)==GFX_BUSY);
    if (mode==1) { ++refused; return GFX_BUSY; }
    ++hits;
    token=t;
    held=j;
    return 0;
}
static int done(void *p,uint64_t t)
{
    assert(p==&mode && t==token && held);
    if (mode==2) return GFX_PENDING;
    if (mode==3) { dst[0]=77;held=NULL;return GFX_FAILED; }
    /* Independent simulated device convolution with zero padding. */
    const gfx_plane_t in=held->input.planes[0],out=held->output.planes[0];
    for(int y=0;y<32;++y) for(int x=0;x<32;++x) {
        int v=128;
        for(int ky=0;ky<3;++ky)for(int kx=0;kx<3;++kx) {
            int u=x+kx-1,w=y+ky-1;
            if((unsigned)u<32 && (unsigned)w<32)
                v+=((uint8_t*)in.data)[w*in.stride+u]*held->kernel[ky*3+kx];
        }
        ((uint8_t*)out.data)[y*out.stride+x]=(uint8_t)(v<0?0:v>255?255:v);
    }
    held=NULL;
    return 0;
}
static int cancel(void *p,uint64_t t)
{
    assert(p==&mode && t==token && held);
    if(mode==2){++late;return GFX_PENDING;}
    held=NULL;
    return 0;
}
static const gfx_extension_t extra={{1u<<GFX_FILTER3,GFX_FMT_A8,16,16,32,32,true,true},
                                     start,done,cancel,&mode};
#define EXT &extra
#else
#define EXT NULL
#endif
static int run(gfx_backend_t b,gfx_reason_t reason)
{
    uint64_t ticket;
    int rc=gfx_submit(&ctx,&task,&ticket);
    if (rc) return rc;
    gfx_result_t result;
    assert(gfx_close(&ctx)==GFX_BUSY);
    assert(gfx_poll(&ctx,ticket,&result)==0);
    assert(result.backend==b && result.reason==reason);
    assert(gfx_poll(&ctx,ticket,NULL)==GFX_INVALID);
    return 0;
}
static void boundaries(void)
{
    gfx_surface_t bad=task.input;
    bad.width=0;
    assert(!gfx_surface_valid(&bad));
    bad=task.input;
    bad.planes[0].stride=SIZE_MAX;
    assert(!gfx_surface_valid(&bad));
    bad=task.input;
    bad.planes[0].data=(void*)(UINTPTR_MAX-15);
    assert(!gfx_surface_valid(&bad));
    bad=task.input;
    bad.pixel_format=GFX_FMT_RGB565;
    bad.width=12;
    bad.planes[0].data=src+1;
    assert(!gfx_surface_valid(&bad));
    bad.planes[0].data=src;
    bad.planes[0].stride=33;
    assert(!gfx_surface_valid(&bad));
    bad=(gfx_surface_t){GFX_FMT_NV12,32,32,{{src,1024,32},{dst,512,32}}};
    assert(gfx_surface_valid(&bad));
    bad.planes[1].bytes--;
    assert(!gfx_surface_valid(&bad));
    uint64_t t;
    gfx_job_t alias=task;
    alias.output=alias.input;
    assert(gfx_submit(&ctx,&alias,&t)==GFX_INVALID);
#ifdef EXTRA_2D
    assert(hits==0);
#endif
}
int main(void)
{
    (void)mode;(void)token;(void)held;
    mock_reset();
    assert(!gfx_open(&ctx,EXT));
    assert(gfx_open(&ctx,EXT)==GFX_BUSY);
    task=(gfx_job_t){.op=GFX_FILTER3,.cache=GFX_SHARED_COHERENT,
        .input={GFX_FMT_A8,32,32,{{src,sizeof(src),32}}},
        .output={GFX_FMT_A8,32,32,{{dst,sizeof(dst),32}}},
        .kernel={1,-2,3,1,0,-1,1,-2,1}};
    boundaries();
    for(unsigned i=0;i<sizeof(src);++i)src[i]=(uint8_t)(i*17u);
    task.backend=GFX_CPU;
    assert(!run(GFX_CPU,GFX_DIRECT));
    uint8_t gold[1024];
    memcpy(gold,dst,1024);
    memset(dst,0,sizeof(dst));
    task.backend=GFX_AUTO;
#ifdef EXTRA_2D
    assert(!run(GFX_ACCEL_2D,GFX_DIRECT) && !memcmp(gold,dst,1024));
    task.cache=GFX_CPU_VISIBLE;
    assert(!run(GFX_CPU,GFX_COHERENCY));
    task.cache=GFX_SHARED_COHERENT;
    task.input.planes[0].stride=33;
    assert(!run(GFX_CPU,GFX_LAYOUT));
    task.input.planes[0].stride=32;
    mode=1;
    assert(!run(GFX_CPU,GFX_OCCUPIED) && !memcmp(gold,dst,1024));
    mode=3;
    assert(!run(GFX_CPU,GFX_DEVICE_ERROR) && !memcmp(gold,dst,1024));
    mode=2;
    uint64_t t,next;
    assert(!gfx_submit(&ctx,&task,&t));
    assert(gfx_poll(&ctx,t,NULL)==GFX_PENDING);
    assert(gfx_cancel(&ctx,t)==GFX_PENDING);
    assert(gfx_submit(&ctx,&task,&next)==GFX_BUSY);
    assert(gfx_close(&ctx)==GFX_BUSY);
    mode=0;
    assert(!gfx_cancel(&ctx,t));
    assert(!gfx_close(&ctx) && !gfx_open(&ctx,EXT));
    assert(!gfx_submit(&ctx,&task,&next) && next!=t);
    assert(gfx_poll(&ctx,t,NULL)==GFX_INVALID && !gfx_poll(&ctx,next,NULL));
    assert(hits==4 && refused==1 && late==1);
#elif defined(IMAGE_ACCEL_ENABLE_TNPU)
    mock.tnpu_submit_rc=-1;
    assert(!run(GFX_CPU,GFX_REJECTED) && !memcmp(gold,dst,1024));
    mock.tnpu_submit_rc=0;
    uint64_t t;
    assert(!gfx_submit(&ctx,&task,&t));
    mock.tnpu_wait_pending=1;
    assert(gfx_poll(&ctx,t,NULL)==GFX_PENDING);
    mock.tnpu_discard_pending=1;
    assert(gfx_cancel(&ctx,t)==GFX_PENDING && !gfx_cancel(&ctx,t));
#else
    assert(!run(GFX_CPU,GFX_NOT_READY) && !memcmp(gold,dst,1024));
    task.backend=GFX_TNPU;
    assert(run(GFX_CPU,GFX_DIRECT)==GFX_UNAVAILABLE);
#endif
    _Alignas(16) uint16_t a[33],b[33],c[33];
    uint8_t w[33];
    for(unsigned i=0;i<33;++i){ a[i]=i*73; b[i]=65535-i*19;c[i]=a[i];w[i]=i; }
    graphics565_blend_span_q8(c,b,0,33,91);
    for(unsigned i=0;i<33;++i)assert(c[i]==graphics565_mix_q5(a[i],b[i],11));
    task=(gfx_job_t){.op=GFX_BLEND,.backend=GFX_V0,
        .input={GFX_FMT_RGB565,33,1,{{a,sizeof(a),66}}},
        .tint={GFX_FMT_RGB565,33,1,{{b,sizeof(b),66}}},
        .weights={GFX_FMT_A8,33,1,{{w,sizeof(w),33}}},
        .output={GFX_FMT_RGB565,33,1,{{c,sizeof(c),66}}}};
#ifdef IMAGE_ACCEL_ENABLE_V0
    mock.v0_init_rc=-1;
    task.backend=GFX_AUTO;
    assert(!run(GFX_CPU,GFX_REJECTED));
    mock.v0_init_rc=0;
    mock.v0_poll_rc=-1;
    assert(!run(GFX_CPU,GFX_DEVICE_ERROR));
#else
    assert(run(GFX_CPU,GFX_DIRECT)==GFX_UNAVAILABLE);
    task.backend=GFX_AUTO;
    assert(!run(GFX_CPU,ctx.extension?GFX_UNSUPPORTED:GFX_NOT_READY));
#endif
    for(unsigned i=0;i<33;++i) assert(c[i]==graphics565_mix_q5(a[i],b[i],i));
    ctx.serial=UINT64_MAX;
    uint64_t sentinel=0;
    assert(gfx_submit(&ctx,&task,&sentinel)==GFX_INVALID && !sentinel);
    assert(!gfx_close(&ctx));
#ifdef GFX_VECTOR_HEADER
    assert(new_v1_hits>0);
#endif
    printf("ok new_v1=%u extra=%u rejected=%u late=%u mock_v0=%d mock_tnpu=%d\n",
           new_v1_hits,hits,refused,late,mock.v0_submit_calls,mock.tnpu_submit_calls);
}
