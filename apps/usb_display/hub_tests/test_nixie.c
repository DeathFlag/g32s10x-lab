/* Exercise production clock and sprite blitter, including hidden-video path. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui/widgets/hub_nixie.c"
static void digits(hub_ui_t *s,uint32_t now,const char *want,unsigned expected_phase)
{
    uint8_t current[6],previous[6];unsigned phase;
    nixie_digits(s,now,current,previous,&phase);assert(phase==expected_phase);
    for(int i=0;i<6;i++)assert(current[i]==(unsigned)(want[i]-'0'));
}
int main(void)
{
    hub_ui_t s;hub_ui_init(&s,480,854);s.clock_valid=true;s.clock_seconds=86399;s.clock_at_ms=2000;
    digits(&s,2000,"235959",256);digits(&s,2999,"235959",256);
    digits(&s,3000,"000000",128);digits(&s,3040,"000000",224);digits(&s,3080,"000000",256);
    digits(&s,86402000U,"235959",128);
    s.clock_seconds=12*3600+34*60+56;s.clock_at_ms=UINT32_MAX-500;
    digits(&s,499,"123457",128);digits(&s,579,"123457",256);
    s.clock_at_ms=2000;nixie_cache.valid=false;nixie_prepare(&s,2200);
    uint32_t builds=nixie_cache.builds;assert(builds==6);
    for(uint32_t now=2240;now<3000;now+=40)nixie_prepare(&s,now);
    assert(nixie_cache.builds==builds);
    nixie_prepare(&s,3000);assert(nixie_cache.builds==builds+1);
    nixie_prepare(&s,3040);nixie_prepare(&s,3080);assert(nixie_cache.builds==builds+3);
    nixie_prepare(&s,3120);assert(nixie_cache.builds==builds+3);
    /* Single pass dims from immutable palette, including restoration to 100%. */
    uint16_t *original=malloc(sizeof(nixie_cache.cells));assert(original);
    memcpy(original,nixie_cache.cells,sizeof(nixie_cache.cells));s.brightness=20;nixie_prepare(&s,3120);
    for(unsigned i=0;i<256;i++)assert((nixie_cache.palette[i]>>11)<=(nixie_palette[i]>>11));
    s.brightness=100;nixie_prepare(&s,3120);assert(!memcmp(original,nixie_cache.cells,sizeof(nixie_cache.cells)));free(original);
    s.clock_valid=false;nixie_prepare(&s,3200);
    for(int i=0;i<6;i++)assert(nixie_cache.digit[i]==NIXIE_OFF);
    /* Rotated indexed sprite must match the portrait reference exactly;
     * partial/empty apertures must preserve EVERY outside hub_pixel. */
    const size_t count=480*854;uint16_t *guard=malloc((count+2)*2),*reference=calloc(NIXIE_PIXELS,2);assert(guard&&reference);
    uint16_t *p=guard+1;guard[0]=0x1234;guard[count+1]=0x5678;
    s.clock_valid=true;nixie_prepare(&s,3280);
    for(unsigned rot=0;rot<4;rot++)for(unsigned fade=0;fade<3;fade++){
        s.rotation=(uint8_t)rot;int w,h;hub_ui_size(&s,&w,&h);
        hub_canvas_t c={.s=&s,.p=p,.w=w,.h=h,.x0=0,.y0=0,.x1=w,.y1=h,.opacity=fade==0?256:fade==1?128:0};
        memset(p,0,count*2);nixie_cell(&c,20,30,nixie_cache.cells[0]);
        for(int y=0;y<NIXIE_H;y++)for(int x=0;x<NIXIE_W;x++){
            int px,py;hub_ui_to_panel(&s,20+x,30+y,&px,&py);unsigned pos=y*NIXIE_W+x;
            if(rot==0&&fade==0)reference[pos]=p[py*480+px];
            if(fade==0)assert(p[py*480+px]==reference[pos]);
            if(fade==2)assert(p[py*480+px]==0);
        }
        memset(p,0,count*2);c.x0=27;c.y0=37;c.x1=53;c.y1=133;nixie_cell(&c,20,30,nixie_cache.cells[0]);
        for(int y=0;y<h;y++)for(int x=0;x<w;x++)if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1){
            int px,py;hub_ui_to_panel(&s,x,y,&px,&py);assert(p[py*480+px]==0);
        }
        c.x0=c.x1=40;nixie_cell(&c,-900,-900,nixie_cache.cells[0]);
        assert(guard[0]==0x1234&&guard[count+1]==0x5678);
    }
    hub_ui_set_home(&s,false,4000,false);builds=nixie_cache.builds;
    memset(p,0,count*2);hub_ui_render_materials(&s,p,8000,NULL,NULL);
    assert(nixie_cache.builds==builds);for(size_t i=0;i<count;i++)assert(p[i]==0);
    free(reference);free(guard);
    printf("Nixie PASS: midnight/uptime wrap, host sync, unlit state, changed-cell cache, brightness restoration, four rotations/apertures/fades, hidden-video bypass; cache=%zu B artwork=%zu B\n",
           sizeof(nixie_cache),sizeof(nixie_atlas)+sizeof(nixie_alpha)+sizeof(nixie_palette));
    return 0;
}
