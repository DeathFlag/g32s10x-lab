/* Image-quality contracts: readable HUD, phase-stable blur, no 4px block steps. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui/core/hub_draw.h"
#include "ui/widgets/hub_glass.h"
#include "ui/themes/endfield/style.h"
#define frost(c,p) hub_glass_frost(c,p,&endfield_glass)
#define home_background(c) hub_rect_alpha(c,0,0,(c)->w,(c)->h,BG,216)
#define cached_background(c,m) hub_cached_background(c,m,BG,216)
#define prepare_settings(c,p,m,t) hub_glass_prepare_settings(c,p,m,t,&endfield_glass)
#define settings_tile(c,p,m) hub_glass_settings_tile(c,p,m,&endfield_glass)
static void backdrop(hub_ui_t *s,uint16_t *p,int mode,int offset){
    int w,h;hub_ui_size(s,&w,&h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);
        p[py*480+px]=mode==0?0:(mode==1?(x>=w/2?0xffff:0):(x==w/2+offset?0xffff:0));
    }
}
static unsigned channel(uint16_t v){return ((v>>5)&63)*255/63;}
static uint16_t reference_dim(uint16_t v,unsigned num,unsigned den){
    unsigned r=(v>>11)*num/den,g=((v>>5)&63)*num/den,b=(v&31)*num/den;
    return (uint16_t)(((r>31?31:r)<<11)|((g>63?63:g)<<5)|(b>31?31:b));
}
static unsigned sum_region(hub_ui_t *s,uint16_t *p,hub_rect_t r){
    unsigned sum=0;
    for(int y=r.y+20;y<r.y+r.h-20;y++)for(int x=r.x+20;x<r.x+r.w-20;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);sum+=channel(p[py*480+px]);
    }
    return sum;
}
int main(void){
    /* Exhaust every small tail and both halfword alignments, with sentinels.
     * ASan catches a word load crossing the exact allocation's end. */
    for(unsigned n=0;n<70;n++)for(unsigned aoff=0;aoff<2;aoff++)for(unsigned boff=0;boff<2;boff++){
        uint16_t *src=malloc((n+aoff+1)*2),*dst=malloc((n+boff+2)*2);assert(src&&dst);
        for(unsigned i=0;i<n+aoff+1;i++)src[i]=(uint16_t)(i*97+123);
        for(unsigned i=0;i<n+boff+2;i++)dst[i]=0xdead;
        hub_ui_copy_pixels(dst+boff+1,src+aoff+1,n);
        assert(dst[boff]==0xdead&&dst[boff+1+n]==0xdead);
        assert(!memcmp(dst+boff+1,src+aoff+1,n*2));
        hub_ui_copy_pixels(dst+boff+1,dst+boff+1,n);
        free(src);free(dst);
    }
    hub_ui_copy_pixels(NULL,NULL,0);
    puts("Pixel copy PASS: all halfword alignments, tails, identity and exact source bounds");
    uint16_t *colors=malloc(65536*2),*scaled=malloc((65536+2)*2);assert(colors&&scaled);
    for(unsigned i=0;i<65536;i++)colors[i]=(uint16_t)i;
    const unsigned levels[]={20,50,100};
    for(unsigned n=0;n<3;n++)for(unsigned d=0;d<3;d++){
        scaled[0]=0x1234;scaled[65537]=0xabcd;
        hub_ui_copy_brightness(scaled+1,colors,65536,levels[n],levels[d]);
        for(unsigned i=0;i<65536;i++)assert(scaled[i+1]==reference_dim(colors[i],levels[n],levels[d]));
        assert(scaled[0]==0x1234&&scaled[65537]==0xabcd);
    }
    for(unsigned count=0;count<70;count++){
        memcpy(scaled+1,colors,count*2);scaled[count+1]=0xabcd;
        hub_ui_copy_brightness(scaled+1,scaled+1,count,37,60);
        for(unsigned i=0;i<count;i++)assert(scaled[i+1]==reference_dim(colors[i],37,60));
        assert(scaled[count+1]==0xabcd);
    }
    free(colors);free(scaled);
    puts("Brightness copy PASS: all 65536 colors, dim/brighten, saturation, guards, tails and in-place");
    size_t size=480*854;uint16_t *a=malloc(size*2),*b=malloc(size*2),*guard=malloc((size+2)*2);
    uint16_t *small=malloc(HUB_BACK_W*HUB_BACK_H*2);assert(a&&b&&guard&&small);
    uint16_t *tile=malloc((HUB_SETTINGS_PIXELS+2)*2);assert(tile);
    tile[0]=0x1357;tile[HUB_SETTINGS_PIXELS+1]=0x2468;
    guard[0]=0x1234;guard[size+1]=0x5678;uint16_t *cache=guard+1;
    for(int rotation=0;rotation<4;rotation++){
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rotation;
        int w,h;hub_ui_size(&s,&w,&h);hub_rect_t r;hub_ui_settings_rect(&s,&r);
        hub_canvas_t c={.s=&s,.p=a,.w=w,.h=h,.x0=0,.y0=0,.x1=w,.y1=h,.opacity=256};
        backdrop(&s,a,0,0);frost(&c,r);unsigned baseline=sum_region(&s,a,r),low=~0U,high=0;
        for(int phase=0;phase<4;phase++){
            backdrop(&s,a,2,phase);frost(&c,r);unsigned total=sum_region(&s,a,r);
            assert(total>baseline);unsigned energy=total-baseline;if(energy<low)low=energy;if(energy>high)high=energy;
        }
        /* A one-hub_pixel hub_text stroke must not disappear between sample centres. */
        assert(low>0&&high-low<high/5);
        backdrop(&s,a,1,0);frost(&c,r);
        unsigned previous=0,max_jump=0,min_mean=~0U,max_mean=0;
        for(int x=w/2-48;x<=w/2+48;x++){
            unsigned sum=0;
            for(int y=r.y+100;y<r.y+164;y++){int px,py;hub_ui_to_panel(&s,x,y,&px,&py);sum+=channel(a[py*480+px]);}
            unsigned mean=sum/64;
            if(x>w/2-48){unsigned jump=mean>previous?mean-previous:previous-mean;if(jump>max_jump)max_jump=jump;}
            if(mean<min_mean)min_mean=mean;if(mean>max_mean)max_mean=mean;previous=mean;
        }
        assert(max_mean-min_mean>70);assert(max_jump<=12);
        /* The plain home overlay still respects the animation aperture. */
        s.video_valid=true;
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);a[py*480+px]=(x+y)&1?0xffff:0;
        }
        memcpy(b,a,size*2);home_background(&c);
        /* The opening/closing aperture must leave every outside hub_pixel intact
         * and produce the same interior shading as the full-page render. */
        c.p=b;c.x0=17;c.y0=23;c.x1=w-19;c.y1=h-31;home_background(&c);
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);int i=py*480+px;
            if(x>=c.x0&&x<c.x1&&y>=c.y0&&y<c.y1)assert(b[i]==a[i]);
            else assert(b[i]==(((x+y)&1)?0xffff:0));
        }
        c.p=a;c.x0=c.y0=0;c.x1=w;c.y1=h;
        /* Even an all-white video must not overpower the home page. */
        memset(a,0,size*2);memset(b,255,size*2);hub_ui_render_over(&s,a,2000);hub_ui_render_over(&s,b,2000);
        unsigned transmitted=0;
        for(int y=150;y<h-50;y++)for(int x=6;x<20;x++){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);int diff=(int)channel(b[py*480+px])-(int)channel(a[py*480+px]);
            if(diff>(int)transmitted)transmitted=(unsigned)diff;
        }
        assert(transmitted<=45);
        /* New cached material: a hard edge must spread smoothly on both sides,
         * including landscape where the native blur axis is swapped. */
        for(int y=0;y<HUB_BACK_H;y++)for(int x=0;x<HUB_BACK_W;x++){
            int lx,ly;hub_ui_from_panel(&s,x*4+2,y*4+2<854?y*4+2:853,&lx,&ly);
            small[y*HUB_BACK_W+x]=lx>=w/2?0xffff:0;
        }
        assert(hub_ui_prepare_glass(&s,small,cache));
        unsigned cache_step=0,left=0,right=0,near_left=0,near_right=0;previous=0;
        for(int x=w/2-64;x<=w/2+64;x++){
            unsigned sum=0;
            for(int y=100;y<164;y++){int px,py;hub_ui_to_panel(&s,x,y,&px,&py);sum+=channel(cache[py*480+px]);}
            unsigned mean=sum/64;
            if(x>w/2-64){unsigned jump=mean>previous?mean-previous:previous-mean;if(jump>cache_step)cache_step=jump;}
            if(x==w/2-64)left=mean;if(x==w/2+64)right=mean;
            if(x==w/2-12)near_left=mean;if(x==w/2+12)near_right=mean;previous=mean;
        }
        assert(cache_step<=6&&right-left>=30&&right-left<=45);
        assert(near_left>=left+4&&near_right+4<=right);
        /* Only the reveal aperture may alter the video during a transition. */
        memset(a,0,size*2);c.opacity=128;c.x0=17;c.y0=23;c.x1=w-19;c.y1=h-31;
        cached_background(&c,cache);unsigned changed=0;
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);unsigned value=a[py*480+px];
            if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1)assert(value==0);else if(value)changed++;
        }
        assert(changed>0);c.opacity=256;c.x0=c.y0=0;c.x1=w;c.y1=h;
        /* A settings blur reuses scratch but must not corrupt the persistent
         * home image, including its first/last row and columns. */
        memcpy(b,cache,size*2);s.settings=true;s.settings_from=s.settings_to=256;
        hub_ui_render_cached(&s,a,2000,cache);assert(memcmp(b,cache,size*2)==0);
        assert(guard[0]==0x1234&&guard[size+1]==0x5678);
        hub_settings_cache_t modal={.pixels=tile+1,.capacity=HUB_SETTINGS_PIXELS};
        backdrop(&s,a,1,0);memcpy(b,a,size*2);assert(prepare_settings(&c,r,&modal,4000));
        settings_tile(&c,r,&modal);unsigned modal_step=0;previous=0;
        for(int x=w/2-64;x<=w/2+64;x++){
            unsigned sum=0;
            for(int y=r.y+100;y<r.y+164;y++){int px,py;hub_ui_to_panel(&s,x,y,&px,&py);sum+=channel(a[py*480+px]);}
            unsigned mean=sum/64;
            if(x>w/2-64){unsigned jump=mean>previous?mean-previous:previous-mean;if(jump>modal_step)modal_step=jump;}
            if(x==w/2-64)left=mean;if(x==w/2+64)right=mean;
            if(x==w/2-12)near_left=mean;if(x==w/2+12)near_right=mean;previous=mean;
        }
        assert(modal_step<=6&&right-left>60&&near_left>left+4&&near_right+4<right);
        /* Cached native row copies must preserve the clipped card corners and
         * every hub_pixel outside the modal, in all four display orientations. */
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            bool inside=x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;
            bool corner=x-r.x+y-r.y<14||r.x+r.w-1-x+r.y+r.h-1-y<14;
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);
            if(!inside||corner)assert(a[py*480+px]==b[py*480+px]);
        }
        memset(a,0,size*2);c.opacity=128;c.x0=r.x+35;c.y0=r.y+35;c.x1=r.x+r.w-30;c.y1=r.y+r.h-30;
        settings_tile(&c,r,&modal);
        for(int y=0;y<h;y++)for(int x=0;x<w;x++)if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);assert(a[py*480+px]==0);
        }
        c.opacity=256;c.x0=c.y0=0;c.x1=w;c.y1=h;
        /* The complete backdrop must equal full-frame shading plus the modal
         * material, including uncovered bands and clipped card corners. */
        backdrop(&s,a,1,0);memcpy(b,a,size*2);
        c.p=b;hub_rect_alpha(&c,0,0,w,h,INK,endfield_glass.shade_alpha);settings_tile(&c,r,&modal);c.p=a;
        assert(memcmp(modal.pixels,b,size*2)==0);
        s.volume_valid=true;s.volume=25;hub_ui_render_materials(&s,a,4020,cache,&modal);memcpy(b,a,size*2);
        s.volume=75;hub_ui_render_materials(&s,a,4060,cache,&modal);
        assert(modal.builds==1&&modal.reuses==2&&memcmp(a,b,size*2)!=0);
        modal.defer_refresh=true;s.brightness=40;
        hub_ui_render_materials(&s,a,9000,cache,&modal);
        assert(modal.builds==1&&modal.at_ms==4000&&modal.brightness==100);
        assert(a[0]==reference_dim(modal.pixels[0],40,100));
        s.brightness=100;hub_ui_render_materials(&s,a,9040,cache,&modal);
        assert(modal.builds==1&&a[0]==modal.pixels[0]);
        modal.defer_refresh=false;hub_ui_render_materials(&s,a,9200,cache,&modal);
        assert(modal.builds==2&&modal.at_ms==9200);
        assert(tile[0]==0x1357&&tile[HUB_SETTINGS_PIXELS+1]==0x2468);
        printf("Material rot=%d: settings reference step=%u/255, cached home=%u/255, cached modal=%u/255; independent sliders PASS\n",rotation,max_jump,cache_step,modal_step);
    }
    free(a);free(b);free(guard);free(small);free(tile);puts("Material PASS: smooth cached home/settings glass, clipped corners, reveal bounds and independent controls");return 0;
}
