#include "ui/hub_theme.h"
#include "ui/core/hub_simd.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t source[480*854] __attribute__((aligned(16)));
static uint16_t pixels[480*854+16] __attribute__((aligned(16)));

int main(void)
{
    for(unsigned i=0;i<480U*854U;i++)source[i]=(uint16_t)(i*31337U);
    for(unsigned offset=0;offset<8;offset++)for(unsigned count=0;count<65;count++){
        for(unsigned alpha=0;alpha<=256;alpha++){
            for(unsigned i=0;i<80;i++)pixels[i]=0x4321;
            hub_blend_span(pixels+offset,source+offset,0,count,alpha);
            for(unsigned i=0;i<80;i++)assert(pixels[i]==
                (i>=offset&&i<offset+count?hub_blend(0x4321,source[i],alpha):0x4321));
            for(unsigned i=0;i<80;i++)pixels[i]=0x4321;
            hub_blend_span(pixels+offset,NULL,0x9abc,count,alpha);
            for(unsigned i=0;i<80;i++)assert(pixels[i]==
                (i>=offset&&i<offset+count?hub_blend(0x4321,0x9abc,alpha):0x4321));
        }
    }
    for(unsigned cached=1;cached<=100;cached++)for(unsigned brightness=0;brightness<=cached;brightness++){
        unsigned factor=brightness*((0x1000000U+cached-1)/cached);
        for(unsigned component=0;component<64;component++)
            assert((component*factor>>24)==component*brightness/cached);
    }
    /* Hit every legal upward ratio with all channel values, then exercise
     * saturation and the scalar tail in place on the entire RGB565 gamut. */
    for(unsigned cached=1;cached<100;cached++)for(unsigned level=cached+1;level<=100;level++){
        for(unsigned i=0;i<64;i++)pixels[i]=(uint16_t)(((i&31)<<11)|(i<<5)|(i&31));
        hub_ui_copy_brightness(pixels,pixels,64,level,cached);
        for(unsigned i=0;i<64;i++){
            unsigned rb=(i&31)*level/cached,g=i*level/cached;
            if(rb>31)rb=31;
            if(g>63)g=63;
            assert(pixels[i]==((rb<<11)|(g<<5)|rb));
        }
    }
    for(unsigned tail=0;tail<8;tail++){
        unsigned n=65536+tail;
        memcpy(pixels,source,(n+1)*sizeof(*pixels));
        hub_ui_copy_brightness(pixels,pixels,n,100,29);
        assert(pixels[n]==source[n]);
        for(unsigned i=0;i<n;i++){
            unsigned v=source[i],r=(v>>11)*100/29,g=((v>>5)&63)*100/29,b=(v&31)*100/29;
            assert(pixels[i]==(((r>31?31:r)<<11)|((g>63?63:g)<<5)|(b>31?31:b)));
        }
    }
    const unsigned levels[]={0,20,33,64,99,100,120};
    for(unsigned level=0;level<sizeof(levels)/sizeof(levels[0]);level++)for(unsigned offset=0;offset<8;offset++){
        unsigned brightness=levels[level];
        hub_ui_copy_brightness(pixels+offset,source+offset,65536,brightness,100);
        for(unsigned i=0;i<65536;i++){
            unsigned v=source[offset+i],r=(v>>11)*brightness/100,g=((v>>5)&63)*brightness/100,b=(v&31)*brightness/100;
            uint16_t expected=(uint16_t)(((r>31?31:r)<<11)|((g>63?63:g)<<5)|(b>31?31:b));
            assert(pixels[offset+i]==expected);
        }
    }
    for(unsigned rotation=0;rotation<4;rotation++){
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rotation;
        hub_canvas_t c={.s=&s,.p=pixels,.x0=21,.y0=17,.x1=97,.y1=113,.opacity=256};
        hub_ui_size(&s,&c.w,&c.h);
        memset(pixels,0,sizeof(pixels));hub_cached_background(&c,source,0,256);
        for(int y=0;y<c.h;y++)for(int x=0;x<c.w;x++){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);unsigned at=(unsigned)(py*480+px);
            assert(pixels[at]==(x>=c.x0&&x<c.x1&&y>=c.y0&&y<c.y1?source[at]:0));
        }
        memset(pixels,0,sizeof(pixels));
        hub_round_rect(&c,(hub_rect_t){-15,-10,150,155},22,0xa08050,0xf0d080,3);
        hub_line_aa(&c,-40,-80,150,180,7*256,0xffaa55);
        hub_line_aa(&c,60,60,60,60,3*256,0xffaa55);
        hub_disk_aa(&c,60,60,50*256,0xaabbcc);
        hub_ring_aa(&c,60,60,55*256,2*256,0xabcdef);
        hub_radial_gradient(&c,60,60,70,0xf0e0d0,0x201008);
        hub_linear_gradient(&c,(hub_rect_t){0,0,100,100},0x101010,0xabcdef,false);
        for(int y=0;y<c.h;y++)for(int x=0;x<c.w;x++)if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);assert(!pixels[py*480+px]);
        }
    }
    assert(abs(hub_sin_q15(0))<=1&&hub_sin_q15(16384)==32767&&hub_sin_q15(49152)==-32767);
    puts("Draw PASS: RGB565 scalar/vector equivalence, all alpha values, alignment/tails, exact brightness, rotated cache clipping and AA bounds");
}
