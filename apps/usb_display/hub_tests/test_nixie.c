/* Exercise the production clock and both RGB565 sprite kernels. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui/widgets/hub_nixie.c"

static void digits(hub_ui_t *s,uint32_t now,const char *want,unsigned expected_phase)
{
    uint8_t current[6],previous[6];
    unsigned phase;
    nixie_digits(s,now,current,previous,&phase);
    assert(phase==expected_phase);
    for(int i=0;i<6;i++)assert(current[i]==(unsigned)(want[i]-'0'));
}

static uint16_t scalar565(uint16_t a,uint16_t b,unsigned alpha)
{
    unsigned t=(alpha+4)/8,inverse=32-t;
    unsigned red=((a>>11)*inverse+(b>>11)*t)/32;
    unsigned green=(((a>>5)&63)*inverse+((b>>5)&63)*t)/32;
    unsigned blue=((a&31)*inverse+(b&31)*t)/32;
    return (uint16_t)((red<<11)|(green<<5)|blue);
}

static void test_clock_and_cache(void)
{
    hub_ui_t s;
    hub_ui_init(&s,480,854);
    digits(&s,0,"000000",256);
    digits(&s,86399999U,"235959",256);
    digits(&s,86400000U,"000000",0);
    digits(&s,86400140U,"000000",256);
    hub_ui_advance(&s,UINT32_MAX);
    digits(&s,UINT32_MAX,"170247",256);
    digits(&s,0,"170247",256);
    hub_ui_advance(&s,0);
    digits(&s,703,"170247",256);
    digits(&s,704,"170248",0);
    assert(hub_ui_uptime_ms(&s,704)==UINT64_C(4294968000));

    s.clock_valid=true;
    hub_ui_init(&s,480,854);
    hub_clock_set(&s,0,0);
    hub_ui_advance(&s,UINT32_MAX);
    hub_ui_advance(&s,0);
    digits(&s,704,"170248",0);
    assert(hub_clock_elapsed(&s,704)==UINT64_C(4294968000));
    hub_clock_set(&s,86399,704);
    digits(&s,1704,"000000",0);
    hub_ui_init(&s,480,854);
    s.clock_valid=true;
    s.clock_seconds=86399;
    s.clock_at_ms=UINT32_MAX-500;
    digits(&s,s.clock_at_ms,"235959",256);
    digits(&s,498,"235959",256);
    digits(&s,499,"000000",0);
    digits(&s,519,"000000",16);
    digits(&s,539,"000000",48);
    digits(&s,559,"000000",104);
    digits(&s,579,"000000",152);
    digits(&s,599,"000000",208);
    digits(&s,619,"000000",240);
    digits(&s,639,"000000",256);

    s.clock_seconds=12*3600+34*60+56;
    s.clock_at_ms=2000;
    nixie_prepare(&s,2200);
    uint32_t builds=nixie_cache.builds;
    assert(builds==6);
    for(uint32_t now=2240;now<3020;now+=10)nixie_prepare(&s,now);
    assert(nixie_cache.builds==builds);
    for(unsigned i=1;i<=7;i++){
        uint32_t now=3000+i*20;
        nixie_prepare(&s,now);
        assert(nixie_cache.builds==builds+i);
        nixie_prepare(&s,now+19);
        assert(nixie_cache.builds==builds+i);
        unsigned phase=nixie_cache.phase[5]*8U;
        for(int y=0;y<NIXIE_H;y++)for(int x=0;x<NIXIE_W;x++){
            int pos=y*NIXIE_W+x;
            uint16_t a=nixie_palette[nixie_atlas[6*NIXIE_PIXELS+pos]];
            uint16_t b=nixie_palette[nixie_atlas[7*NIXIE_PIXELS+pos]];
            assert(nixie_cache.cells[5][y*NIXIE_ROW(NIXIE_W)+x]==scalar565(a,b,phase));
        }
    }
    for(uint32_t now=3160;now<4000;now+=20)nixie_prepare(&s,now);
    assert(nixie_cache.builds==builds+7);

    uint16_t *original=malloc(sizeof(nixie_cache.cells));
    assert(original);
    memcpy(original,nixie_cache.cells,sizeof(nixie_cache.cells));
    for(unsigned brightness=20;brightness<100;brightness++){
        s.brightness=(uint8_t)brightness;
        nixie_prepare(&s,3400);
        assert(nixie_cache.builds==builds+7+(brightness-19)*6);
        for(unsigned i=0;i<256;i++){
            unsigned v=nixie_palette[i];
            unsigned r=(v>>11)*brightness/100;
            unsigned g=((v>>5)&63)*brightness/100;
            unsigned b=(v&31)*brightness/100;
            assert(nixie_cache.palette[i]==(r<<11|g<<5|b));
        }
    }
    s.brightness=100;
    nixie_prepare(&s,3400);
    assert(!memcmp(original,nixie_cache.cells,sizeof(nixie_cache.cells)));
    free(original);

    hub_ui_init(&s,480,854);
    nixie_prepare(&s,12345);
    const uint8_t uptime[]={0,0,0,0,1,2};
    assert(!memcmp(nixie_cache.digit,uptime,sizeof(uptime)));
    s.clock_valid=true;
    s.clock_seconds=12*3600+34*60+56;
    s.clock_at_ms=12345;
    nixie_prepare(&s,12345);
    const uint8_t online[]={1,2,3,4,5,6};
    assert(!memcmp(nixie_cache.digit,online,sizeof(online)));
}

static uint16_t backdrop(size_t pos)
{
    return (uint16_t)(0x59A7U+pos*31U);
}

static void test_native_blit(void)
{
    const size_t count=480*854;
    uint16_t *guard=malloc((count+2)*sizeof(*guard));
    assert(guard);
    uint16_t *p=guard+1;
    guard[0]=0x1234;
    guard[count+1]=0x5678;

    hub_ui_t s;
    hub_ui_init(&s,480,854);
    s.clock_valid=true;
    s.clock_seconds=12*3600+34*60+56;
    s.clock_at_ms=2000;
    for(unsigned rot=0;rot<4;rot++){
        s.rotation=(uint8_t)rot;
        int w,h;
        hub_ui_size(&s,&w,&h);
        nixie_prepare(&s,3060);
        const unsigned opacities[]={0,67,128,251,256};
        for(unsigned a=0;a<sizeof(opacities)/sizeof(opacities[0]);a++){
            for(unsigned clip=0;clip<3;clip++){
                int x=clip==2?-11:20,y=clip==2?-13:30;
                hub_canvas_t c={&s,p,w,h,0,0,w,h,opacities[a]};
                if(clip==1){c.x0=27;c.y0=37;c.x1=53;c.y1=133;}
                for(size_t pos=0;pos<count;pos++)p[pos]=backdrop(pos);
                nixie_cell(&c,x,y,nixie_cache.cells[5]);
                for(size_t pos=0;pos<count;pos++){
                    int lx,ly;
                    hub_ui_from_panel(&s,(int)(pos%480),(int)(pos/480),&lx,&ly);
                    uint16_t expected=backdrop(pos);
                    if(lx>=x&&lx<x+NIXIE_W&&ly>=y&&ly<y+NIXIE_H&&
                       lx>=c.x0&&lx<c.x1&&ly>=c.y0&&ly<c.y1){
                        int at=(ly-y)*NIXIE_W+lx-x;
                        uint16_t from=nixie_palette[nixie_atlas[6*NIXIE_PIXELS+at]];
                        uint16_t to=nixie_palette[nixie_atlas[7*NIXIE_PIXELS+at]];
                        if(nixie_alpha[at]){
                            unsigned weight=(nixie_alpha[at]+1)*c.opacity/256;
                            expected=scalar565(expected,scalar565(from,to,104),weight);
                        }
                    }
                    assert(p[pos]==expected);
                }
                c.x0=c.x1=40;
                nixie_cell(&c,-900,-900,nixie_cache.cells[0]);
                assert(guard[0]==0x1234&&guard[count+1]==0x5678);
            }
        }
    }
    hub_ui_set_home(&s,false,4000,false);
    uint32_t builds=nixie_cache.builds;
    memset(p,0,count*sizeof(*p));
    hub_ui_render_materials(&s,p,8000,NULL,NULL);
    assert(nixie_cache.builds==builds);
    for(size_t i=0;i<count;i++)assert(p[i]==0);
    free(guard);
}

int main(void)
{
    test_clock_and_cache();
    test_native_blit();
    printf("Nixie PASS: uptime and host sync, wrap and midnight, eight fade phases, changed-cell cache, "
           "lossless dimming, four clipped rotations against scalar RGB565, guard pixels, hidden video. "
           "Cache=%zu B artwork=%zu B\n",sizeof(nixie_cache),
           sizeof(nixie_atlas)+sizeof(nixie_alpha)+sizeof(nixie_palette));
    return 0;
}
