#include "gfx_device.h"
#include "image_accel.h"
#include <string.h>

/* The legacy accelerators stage their own transfers. Only direct-buffer
 * devices can require external coherency. No dispatch below the job boundary. */
static const gfx_caps_t caps[] = {
    [GFX_V0]={1u<<GFX_BLEND,GFX_FMT_RGB565,1,1,4096,4096,false,true},
    [GFX_TNPU]={1u<<GFX_FILTER3,GFX_FMT_A8,1,1,32,32,false,true}
};
static bool same_shape(const gfx_surface_t *s,const gfx_surface_t *a,gfx_format_t fmt)
{
    return gfx_surface_valid(s) && s->pixel_format==fmt && s->width==a->width && s->height==a->height;
}
static bool separate(gfx_plane_t a,gfx_plane_t b)
{
    return (uintptr_t)a.data+a.bytes <= (uintptr_t)b.data ||
           (uintptr_t)b.data+b.bytes <= (uintptr_t)a.data;
}
static bool valid(const gfx_job_t *j)
{
    if (!j || (unsigned)j->backend>GFX_ACCEL_2D || (unsigned)j->op>GFX_FILTER3 ||
        j->quality!=GFX_EXACT || (unsigned)j->sync>GFX_REQUIRE_ASYNC ||
        (unsigned)j->cache>GFX_SHARED_COHERENT) return false;
    const gfx_surface_t *a=&j->input,*o=&j->output;
    gfx_format_t format=j->op==GFX_BLEND?GFX_FMT_RGB565:GFX_FMT_A8;
    if (!same_shape(a,a,format) || !same_shape(o,a,format) ||
        !separate(a->planes[0],o->planes[0])) return false;
    if (j->op==GFX_FILTER3)
        return a->width==32 && a->height==32;
    if (!same_shape(&j->tint,a,format) || !same_shape(&j->weights,a,GFX_FMT_A8) ||
        !separate(j->tint.planes[0],o->planes[0]) || !separate(j->weights.planes[0],o->planes[0]) ||
        a->width > 4096u/a->height || a->planes[0].stride!=2*a->width ||
        o->planes[0].stride!=2*a->width || j->tint.planes[0].stride!=2*a->width ||
        j->weights.planes[0].stride!=a->width) return false;
    const uint8_t *weights=j->weights.planes[0].data;
    for (unsigned i=0; i<a->width*a->height; ++i) if (weights[i]>32) return false;
    return true;
}
static gfx_reason_t eligible(const gfx_caps_t *cap,const gfx_job_t *j)
{
    if (!(cap->operations & (1u<<j->op)) || j->input.pixel_format!=cap->format ||
        (j->sync==GFX_REQUIRE_ASYNC && !cap->asynchronous)) return GFX_UNSUPPORTED;
    if (cap->coherent_only && j->cache!=GFX_SHARED_COHERENT) return GFX_COHERENCY;
    if (j->input.width>cap->max_width || j->input.height>cap->max_height) return GFX_LAYOUT;
    if (cap->alignment==1 && cap->stride_multiple==1) return GFX_DIRECT;
    const gfx_surface_t *planes[]={&j->input,&j->output,&j->tint,&j->weights};
    for (unsigned i=0;i<(j->op==GFX_BLEND?4u:2u);++i) {
        gfx_plane_t p=planes[i]->planes[0];
        if ((uintptr_t)p.data%cap->alignment || p.stride%cap->stride_multiple) return GFX_LAYOUT;
    }
    return GFX_DIRECT;
}
int gfx_open(gfx_context_t *c,const gfx_extension_t *e)
{
    if (!c || (e && (!e->submit || !e->poll || !e->cancel ||
                      !e->caps.alignment || !e->caps.stride_multiple))) return GFX_INVALID;
    if (c->opened || c->entering) return GFX_BUSY;
    int rc=image_accel_open();
    if (!rc) { c->extension=e; c->opened=true; }
    return rc;
}
int gfx_close(gfx_context_t *c)
{
    if (!c || !c->opened) return GFX_INVALID;
    if (c->entering || c->job) return GFX_BUSY;
    int rc=image_accel_close();
    if (!rc) { c->opened=false; c->extension=NULL; }
    return rc;
}
static int dispatch(gfx_context_t *c,const gfx_job_t *j,gfx_backend_t b)
{
    const gfx_extension_t *e=c->extension;
    if (b==GFX_ACCEL_2D && !e) return GFX_UNAVAILABLE;
    if (b==GFX_CPU && j->sync==GFX_REQUIRE_ASYNC) return GFX_UNAVAILABLE;
    if (b!=GFX_CPU) {
        gfx_reason_t r=eligible(b==GFX_ACCEL_2D?&e->caps:&caps[b],j);
        if (r!=GFX_DIRECT) {
            if (!c->result.reason) c->result.reason=r;
            return GFX_UNAVAILABLE;
        }
    }
    if (b==GFX_ACCEL_2D) return e->submit(e->device,j,c->serial);
    image_accel_job_t native={.engine=b==GFX_CPU?IMAGE_ACCEL_CPU:
                                      b==GFX_TNPU?IMAGE_ACCEL_TNPU:IMAGE_ACCEL_V0};
    if (b!=GFX_CPU) {
        int ready=image_accel_ready(native.engine);
        if (ready) return ready==IMAGE_ACCEL_PENDING?GFX_BUSY:ready;
    }
    const gfx_plane_t in=j->input.planes[0],out=j->output.planes[0];
    if (j->op==GFX_FILTER3) {
        native.operation=IMAGE_ACCEL_FILTER3;
        native.work.filter=(image_accel_filter_t){in.data,out.data,in.stride,out.stride,{0}};
        memcpy(native.work.filter.kernel,j->kernel,9);
    } else {
        native.operation=IMAGE_ACCEL_BLEND565;
        native.work.blend=(image_accel_blend_t){in.data,j->tint.planes[0].data,
            j->weights.planes[0].data,out.data,j->input.width*j->input.height};
    }
    return image_accel_submit(&native,&c->native);
}
int gfx_submit(gfx_context_t *c,const gfx_job_t *j,uint64_t *ticket)
{
    if (!c || !c->opened || !ticket) return GFX_INVALID;
    if (c->entering || c->job) return GFX_BUSY;
    if (!valid(j) || c->serial==UINT64_MAX) return GFX_INVALID;
    c->entering=true;
    ++c->serial;
    c->result=(gfx_result_t){0};
    gfx_backend_t order[]={GFX_ACCEL_2D,j->op==GFX_FILTER3?GFX_TNPU:GFX_V0,GFX_CPU};
    unsigned start=c->extension?0:1;
    if (j->backend!=GFX_AUTO) { start=2; order[2]=j->backend; }
    int rc=GFX_UNAVAILABLE;
    for (unsigned i=start;i<3;++i) {
        rc=dispatch(c,j,order[i]);
        if (!rc) {
            c->job=j;
            c->result.backend=order[i];
            *ticket=c->serial;
            break;
        }
        if (!c->result.reason)
            c->result.reason=rc==GFX_BUSY?GFX_OCCUPIED:rc==GFX_UNAVAILABLE?GFX_NOT_READY:GFX_REJECTED;
    }
    c->entering=false;
    return rc;
}
int gfx_poll(gfx_context_t *c,uint64_t ticket,gfx_result_t *out)
{
    if (!c || !c->job || ticket!=c->serial) return GFX_INVALID;
    if (c->entering || c->cancelling) return GFX_BUSY;
    c->entering=true;
    int rc;
    if (c->result.backend==GFX_ACCEL_2D) {
        rc=c->extension->poll(c->extension->device,ticket);
    } else {
        image_accel_result_t r={0};
        rc=image_accel_poll(c->native,&r);
        c->result.elapsed_us=r.elapsed_us;
    }
    /* Terminal failure certifies release. Output is disjoint, so retrying
     * the entire operation cannot feed a partially written result back in. */
    if (rc==GFX_FAILED && c->job->backend==GFX_AUTO && c->job->sync==GFX_ANY_SYNC &&
        c->result.backend!=GFX_CPU && !dispatch(c,c->job,GFX_CPU)) {
        c->result.backend=GFX_CPU;
        c->result.reason=GFX_DEVICE_ERROR;
        image_accel_result_t r={0};
        rc=image_accel_poll(c->native,&r);
        c->result.elapsed_us=r.elapsed_us;
    }
    if (rc!=GFX_PENDING) c->job=NULL;
    if (out) *out=c->result;
    c->entering=false;
    return rc;
}
int gfx_cancel(gfx_context_t *c,uint64_t ticket)
{
    if (!c || !c->job || ticket!=c->serial) return GFX_INVALID;
    if (c->entering) return GFX_BUSY;
    c->entering=c->cancelling=true;
    int rc=c->result.backend==GFX_ACCEL_2D?
        c->extension->cancel(c->extension->device,ticket):image_accel_discard(c->native);
    if (!rc) { c->job=NULL; c->cancelling=false; }
    c->entering=false;
    return rc;
}
