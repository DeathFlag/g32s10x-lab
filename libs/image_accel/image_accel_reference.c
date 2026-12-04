#include "image_accel.h"
#include <string.h>

static uint16_t blend_rgb565(uint16_t base,uint16_t tint,unsigned alpha)
{
    const unsigned inverse=32U-alpha;
    const unsigned rb=((base&0xf81fU)*inverse+(tint&0xf81fU)*alpha)>>5;
    const unsigned green=((base&0x07e0U)*inverse+(tint&0x07e0U)*alpha)>>5;
    return (uint16_t)((rb&0xf81fU)|(green&0x07e0U));
}

void image_accel_blend_cpu(const image_accel_blend_t *job)
{
    for(unsigned i=0;i<job->count;i++)
        job->out[i]=blend_rgb565(job->base[i],job->tint[i],job->alpha[i]);
}

static void correlate(const uint8_t *input,size_t stride,const int8_t *kernels,
                      unsigned count,uint8_t *out,size_t out_stride)
{
    enum { EDGE=IMAGE_ACCEL_FILTER_EDGE, PADDED=EDGE+2 };
    uint8_t padded[PADDED][PADDED]={0};
    for(unsigned y=0;y<EDGE;y++)memcpy(&padded[y+1][1],input+y*stride,EDGE);
    for(unsigned y=0;y<EDGE;y++){
        const uint8_t *top=padded[y];
        const uint8_t *mid=padded[y+1];
        const uint8_t *bottom=padded[y+2];
        uint8_t *row=out+y*out_stride;
        for(unsigned x=0;x<EDGE;x++){
            for(unsigned filter=0;filter<count;filter++){
                const int8_t *w=kernels+9U*filter;
                const int value=128+top[x]*w[0]+top[x+1]*w[1]+top[x+2]*w[2]+
                    mid[x]*w[3]+mid[x+1]*w[4]+mid[x+2]*w[5]+
                    bottom[x]*w[6]+bottom[x+1]*w[7]+bottom[x+2]*w[8];
                row[x*count+filter]=(uint8_t)(value<0?0:value>255?255:value);
            }
        }
    }
}

void image_accel_filter_cpu(const image_accel_filter_t *job)
{
    correlate(job->input,job->input_stride,job->kernel,1,job->out,job->output_stride);
}

void image_accel_filter_bank_cpu(const image_accel_filter_bank_t *job)
{
    correlate(job->input,job->input_stride,job->kernels,job->count,job->out,job->output_stride);
}
