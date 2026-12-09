#include "mechanisms.h"
#include "chronometer.h"
#include <stdio.h>

enum { TOOTH_MS=256, MECHANISM_PERIOD_MS=12288, GAUGE_STEP_MS=10 };

static int gauge_target(const hub_ui_t *s,unsigned index)
{
    switch(index){
    case 0: return s->cpu_valid?(int)(s->cpu_x10>1000U?1000U:s->cpu_x10):0;
    case 1: return s->heap_valid?(int)((s->heap_free>>15)>1000U?1000U:s->heap_free>>15):0;
    default: return s->rates_valid?(int)(s->payload_bytes_s>32000000U?1000U:s->payload_bytes_s/32000U):0;
    }
}

void steam_motion_update(steam_motion_t *motion,const hub_ui_t *s,uint32_t now)
{
    uint32_t elapsed=now-motion->last_ms;
    motion->phase_ms=(motion->phase_ms+elapsed%MECHANISM_PERIOD_MS)%MECHANISM_PERIOD_MS;
    motion->last_ms=now;
    if(!motion->initialized||elapsed>250U){
        for(unsigned i=0;i<STEAM_GAUGES;i++){
            motion->position[i]=gauge_target(s,i)*256;
            motion->velocity[i]=0;
        }
        motion->gauge_remainder_ms=0;
        motion->initialized=true;
        return;
    }
    elapsed+=motion->gauge_remainder_ms;
    unsigned steps=(unsigned)(elapsed/GAUGE_STEP_MS);
    motion->gauge_remainder_ms=elapsed%GAUGE_STEP_MS;
    for(unsigned i=0;i<STEAM_GAUGES;i++){
        int target=gauge_target(s,i)*256;
        for(unsigned j=0;j<steps;j++){
            /* Semi-implicit spring at 100 Hz, intentionally underdamped.
             * Q8 position and velocity keep the settling motion subpixel. */
            motion->velocity[i]+=(target-motion->position[i])/160-motion->velocity[i]/12;
            motion->position[i]+=motion->velocity[i];
        }
    }
}

unsigned steam_gear_phase(uint32_t ms,unsigned teeth,bool driven)
{
    unsigned period=TOOTH_MS*teeth;
    unsigned angle=((ms%period)*256U)/teeth;
    return driven?(32768U/teeth-angle)&65535U:angle;
}

static void frame(hub_canvas_t *c,hub_rect_t r)
{
    hub_round_rect(c,r,10,0x171816,0x795734,1);
    hub_round_rect(c,(hub_rect_t){r.x+3,r.y+3,r.w-6,r.h-6},8,0x101312,0x3d3326,1);
}

void steam_mechanisms_face(hub_canvas_t *c)
{
    const steam_layout_t *l=steam_layout(c->s);
    hub_rect_t r=l->mechanism;
    frame(c,r);
    steam_label(c,r.x+r.w/2,r.y+13,"ESCAPEMENT",1,0xd1b286);
    hub_line(c,r.x+16,r.y+24,r.x+r.w-17,r.y+24,0x463a2b);
    for(unsigned i=0;i<2;i++){
        int x=l->tube_x[i];
        hub_round_rect(c,(hub_rect_t){x-13,l->gear_y-17,26,37},7,0x291d17,0x7b5434,1);
        hub_line(c,x-12,l->gear_y+15,x+11,l->gear_y+15,0x8b643d);
    }
    steam_screw(c,r.x+11,r.y+r.h-11);
    steam_screw(c,r.x+r.w-11,r.y+r.h-11);
}

static void spoke(hub_canvas_t *c,int x,int y,unsigned angle,int radius,unsigned width,uint32_t color)
{
    hub_point_q8_t p=steam_polar(x,y,radius,angle);
    hub_line_aa(c,x,y,(p.x+128)/256,(p.y+128)/256,width,color);
}

static void gear(hub_canvas_t *c,int x,int y,int pitch,unsigned teeth,unsigned angle)
{
    unsigned period=65536U/teeth;
    for(unsigned i=0;i<teeth;i++){
        unsigned a=angle+i*65536U/teeth;
        hub_point_q8_t tooth[]={
            steam_polar(x,y,pitch-5,a-period*28/100),
            steam_polar(x,y,pitch+3,a-period*17/100),
            steam_polar(x,y,pitch+3,a+period*17/100),
            steam_polar(x,y,pitch-5,a+period*28/100)
        };
        uint32_t color=hub_sin_q15(a+8192U)>0?0xcaa064:0x8d6240;
        hub_polygon_aa(c,tooth,4,color);
    }
    hub_ring_aa(c,x,y,(unsigned)(pitch-2)*256U,4*256,0xad8051);
    hub_ring_aa(c,x,y,(unsigned)(pitch-3)*256U,190,0xe1b879);
    for(unsigned i=0;i<4;i++)spoke(c,x,y,angle+i*16384U,pitch-5,3*256,0xad8051);
    hub_disk_aa(c,x,y,5*256,0x614932);
    hub_ring_aa(c,x,y,5*256,256,0xd8ac73);
    hub_pixel(c,x-1,y-1,0xf3d09b);
}

static void balance_wheel(hub_canvas_t *c,int x,int y,unsigned phase)
{
    int oscillation=hub_sin_q15(phase*64)*10400/32768;
    unsigned angle=(unsigned)(oscillation+8192);
    hub_ring_aa(c,x,y,27*256,3*256,0xa87549);
    hub_ring_aa(c,x,y,26*256,190,0xeabd80);
    hub_ring_aa(c,x,y,21*256,180,0x6b4c33);
    for(unsigned i=0;i<3;i++){
        unsigned turn=angle+i*65536U/3U;
        spoke(c,x,y,turn,24,3*256,0xc0905a);
        hub_point_q8_t bob=steam_polar(x,y,23,turn);
        hub_disk_aa(c,(bob.x+128)/256,(bob.y+128)/256,4*256,0xe2ac6b);
    }
    hub_disk_aa(c,x,y,6*256,0x775439);
    hub_disk_aa(c,x,y,3*256,0xe2bc7b);
}

static void tube(hub_canvas_t *c,int x,int y,unsigned phase,bool active)
{
    unsigned light=(unsigned)(hub_sin_q15(phase*32)+32767)/1024U;
    unsigned heat=active?174U+light:101U+light/2;
    uint32_t glow=(heat<<16)|((heat*3/5)<<8)|(heat/4);
    hub_round_rect(c,(hub_rect_t){x-7,y-13,14,25},5,0x2a211a,0x654530,1);
    hub_line_aa(c,x,y-8,x,y+7,3*256,glow);
    hub_disk_aa(c,x,y-6,3*256,glow);
    hub_line_aa(c,x-4,y-7,x-4,y+4,192,0x9a7654);
}

void steam_mechanisms_draw(hub_canvas_t *canvas,const steam_motion_t *motion)
{
    const steam_layout_t *l=steam_layout(canvas->s);
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,l->mechanism))return;
    uint32_t phase=motion->phase_ms;
    const unsigned teeth[]={16,12,12,8};
    const int pitch[]={28,21,21,14};
    for(unsigned i=0;i<4;i++)gear(&c,l->gear_x[i],l->gear_y,pitch[i],teeth[i],
                                  steam_gear_phase(phase+(i>=2?128U:0U),teeth[i],i&1));
    balance_wheel(&c,l->balance_x,l->gear_y,phase);
    tube(&c,l->tube_x[0],l->gear_y,phase,c.s->host_alive);
    tube(&c,l->tube_x[1],l->gear_y,phase+512U,c.s->stream_alive);
}

static const char *const gauge_label[]={ "V1 LOAD", "FREE RAM", "USB MB/S" };

void steam_gauges_face(hub_canvas_t *c)
{
    const steam_layout_t *l=steam_layout(c->s);
    frame(c,l->gauges);
    for(unsigned i=0;i<STEAM_GAUGES;i++){
        int x=l->gauge_x[i],y=l->gauge_y;
        hub_disk_aa(c,x,y,37*256,0x7b5839);
        hub_ring_aa(c,x,y,37*256,310,0xd5ab75);
        hub_disk_aa(c,x,y,33*256,0x222923);
        for(unsigned j=0;j<=10;j++){
            unsigned a=43691U+j*43690U/10U;
            hub_point_q8_t p=steam_polar(x,y,(j%5)?26:23,a);
            hub_point_q8_t q=steam_polar(x,y,30,a);
            hub_line_aa(c,(p.x+128)/256,(p.y+128)/256,(q.x+128)/256,(q.y+128)/256,192,j>=8?0xe89b61:0xd1b17b);
        }
        steam_label(c,x,y+48,gauge_label[i],1,0xd3bc97);
    }
}

void steam_gauges_draw(hub_canvas_t *canvas,const steam_motion_t *motion)
{
    const steam_layout_t *l=steam_layout(canvas->s);
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,l->gauges))return;
    const bool valid[]={c.s->cpu_valid,c.s->heap_valid,c.s->rates_valid};
    const unsigned value[]={c.s->cpu_x10,c.s->heap_free/1048576U,c.s->payload_bytes_s/100000U};
    for(unsigned i=0;i<STEAM_GAUGES;i++){
        int x=l->gauge_x[i],y=l->gauge_y;
        unsigned deflection=(unsigned)hub_clampi(motion->position[i],0,256000);
        unsigned angle=43691U+deflection*4369U/25600U;
        spoke(&c,x,y,angle,26,420,valid[i]?0xffbc73:0x79674d);
        hub_disk_aa(&c,x,y,4*256,0xb18554);
        char text[16];
        if(!valid[i])steam_label(&c,x,y+20,"--",1,0x9b927c);
        else{
            if(i==0)snprintf(text,sizeof(text),"%u%%",value[i]/10U);
            else if(i==1)snprintf(text,sizeof(text),"%uM",value[i]);
            else snprintf(text,sizeof(text),"%u.%u",value[i]/10U,value[i]%10U);
            steam_label(&c,x,y+20,text,1,0xdfc49b);
        }
    }
}
