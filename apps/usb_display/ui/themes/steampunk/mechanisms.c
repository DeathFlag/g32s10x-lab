#include "mechanisms.h"
#include "chronometer.h"
#include "materials.h"
#include "type.h"
#include <stdio.h>
#include <stdlib.h>

enum { TOOTH_MS=256, MECHANISM_PERIOD_MS=12288, GAUGE_STEP_MS=10, WHEEL_RADIUS=25 };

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
            /* Semi-implicit 100 Hz spring; short irregular frame gaps carry
             * their remainder into the next integrator step. */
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

typedef struct { uint16_t radius,turn; } wheel_sample_t;
static wheel_sample_t polar[WHEEL_RADIUS+1][WHEEL_RADIUS+1];
static bool polar_ready;

static void prepare_wheel_geometry(void)
{
    if(polar_ready)return;
    for(int y=0;y<=WHEEL_RADIUS;y++)for(int x=0;x<=WHEEL_RADIUS;x++){
        polar[y][x]=(wheel_sample_t){
            (uint16_t)hub_isqrt((uint32_t)(x*x+y*y)*256U),(uint16_t)steam_bearing(x,-y)
        };
    }
    polar_ready=true;
}

/* Chiselled edges for the cutaway on the upper shoulder. Both edges use the
 * same normalized height in landscape, including the small broken chamfers. */
static void side_edges(hub_rect_t r,int y,int *left,int *right)
{
    static const uint8_t bevel[][2]={
        {41,48},{31,59},{22,62},{12,69},{8,76},{3,74},{1,82},{9,80},
        {7,89},{18,85},{19,93},{30,91},{39,97},{43,94},{51,93},{52,86},{67,76}
    };
    int t=hub_clampi((y-r.y)*4096/(r.h-1),0,4096),i=t/256,part=t%256;
    int lo=bevel[i][0]*256,hi=bevel[i][1]*256;
    if(part){lo+=(bevel[i+1][0]-bevel[i][0])*part;hi+=(bevel[i+1][1]-bevel[i][1])*part;}
    *left=r.x+lo*r.w/25600;
    *right=r.x+hi*r.w/25600;
}

static void window_edges(hub_rect_t r,bool side,int y,int inset,int *left,int *right)
{
    if(side){
        side_edges(r,y,left,right);
        *left+=inset;
        *right-=inset;
        return;
    }
    int radius=r.w/2,cy=r.y+radius,dy=y-cy;
    int extent2=(radius-inset)*(radius-inset)-dy*dy;
    int bottom=r.y+r.h-1-inset-y;
    int lower=bottom*radius*radius/11;
    if(lower<extent2)extent2=lower;
    int extent=extent2>0?(int)hub_isqrt((uint32_t)extent2):0;
    *left=r.x+radius-extent;
    *right=r.x+radius+extent;
}

static void aperture(hub_canvas_t *c,hub_rect_t r)
{
    int radius=r.w/2,cx=r.x+radius,cy=r.y+radius;
    hub_canvas_t clip=*c;
    if(!steam_clip(&clip,r))return;
    steam_map_t map=steam_map(&clip);
    for(int y=clip.y0;y<clip.y1;y++)for(int x=clip.x0;x<clip.x1;x++){
        int dx=x-cx,dy=y-cy,d2=dx*dx+dy*dy;
        int round=radius*16-(int)hub_isqrt((uint32_t)d2*256U);
        int floor=(r.y+r.h-1-y)*16-dx*dx*176/(radius*radius);
        int depth=round<floor?round:floor;
        if(depth< -8)continue;
        int direction=round<floor?-(dx*36+dy*51)/radius:-48;
        uint32_t color;
        if(depth<18)color=0x49311e;
        else if(depth<46)color=steam_brass(173+direction);
        else if(depth<72)color=steam_brass(123+direction);
        else if(depth<110)color=steam_brass(42-direction/2);
        else{
            unsigned light=(unsigned)hub_clampi(175-abs(dx)*3-abs(dy)*2+(int)(steam_grain(x,y)>>3),0,256);
            color=steam_mix(0x0b0c0a,0x39291c,light);
        }
        steam_put(&clip,&map,x,y,steam_dither(color,x,y),(unsigned)hub_clampi(depth*16+128,0,256));
    }
}

static void cutaway(hub_canvas_t *c,hub_rect_t r)
{
    hub_canvas_t clip=*c;
    if(!steam_clip(&clip,r))return;
    steam_map_t map=steam_map(&clip);
    for(int y=clip.y0;y<clip.y1;y++){
        int left,right;
        side_edges(r,y,&left,&right);
        int top=y-r.y,bottom=r.y+r.h-1-y;
        for(int x=hub_clampi(left-1,clip.x0,clip.x1);x<clip.x1&&x<=right+1;x++){
            int dx=x-left,rx=right-x,edge=dx<rx?dx:rx;
            if(top<edge)edge=top;
            if(bottom<edge)edge=bottom;
            int grain=(int)(steam_grain(x,y)>>4);
            uint32_t shade;
            if(edge<=0)shade=steam_brass(36+grain*3);
            else if(edge==1)shade=steam_brass((dx<rx?52:82)+grain*5);
            else if(edge<4)shade=steam_brass((dx<rx?38:50)+grain*2);
            else shade=steam_mix(0x070b0a,0x292318,(unsigned)(140-top+grain*2));
            steam_put(&clip,&map,x,y,steam_dither(shade,x,y),edge<0?72U:256U);
        }
    }
}

void steam_mechanisms_face(hub_canvas_t *c)
{
    const steam_layout_t *l=steam_layout(c->s);
    prepare_wheel_geometry();
    aperture(c,l->aperture);
    cutaway(c,l->mechanism);
}

static unsigned distance_to_spoke(unsigned angle,unsigned count)
{
    unsigned t=(angle*count)&65535U;
    return t<32768U?t:65536U-t;
}

static void wheel(hub_canvas_t *canvas,hub_rect_t window,bool side,int cx,int cy,int pitch,
                  unsigned teeth,unsigned angle,bool steel)
{
    int radius=pitch+(teeth?3:1);
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,(hub_rect_t){cx-radius,cy-radius,2*radius+1,2*radius+1}))return;
    steam_map_t map=steam_map(&c);
    int rim=pitch*16,root=rim-(teeth?25:0),inside=root-(steel?34:40),hub=steel?54:49;
    unsigned spokes=teeth?5U:3U;
    for(int y=c.y0;y<c.y1;y++){
        int left,right;
        window_edges(window,side,y,side?4:5,&left,&right);
        int dy=y-cy;
        for(int x=hub_clampi(left,c.x0,c.x1);x<c.x1&&x<=right;x++){
            int dx=x-cx;
            wheel_sample_t p=polar[abs(dy)][abs(dx)];
            if(p.radius>(radius*16))continue;
            unsigned turn=dy>0?32768U-p.turn:p.turn;
            if(dx<0)turn=65536U-turn;
            turn-=angle;
            int face=0,edge=0;
            int distance=p.radius;
            if(teeth){
                int tooth=(int)distance_to_spoke(turn,teeth);
                edge=hub_clampi((17700-tooth)/93,0,59);
                face=hub_clampi((13200-tooth)/190,-27,42);
            }
            int outer=root+edge-distance;
            int ring=distance-inside;
            int spoke=25-(int)(distance_to_spoke(turn,spokes)*(unsigned)distance/(spokes*10430U));
            int wall=ring>spoke?ring:spoke;
            int bore=hub-distance;
            if(bore>wall)wall=bore;
            int boundary=outer<wall?outer:wall;
            if(boundary<=-8)continue;
            int incident=-(dx*26+dy*41)/pitch;
            int bevel=boundary<20?boundary*5-31:54;
            int light=hub_clampi(81+incident+bevel+face+(distance&7)*2,0,255);
            uint32_t color=steel?steam_mix(0x414340,0xe3caa4,(unsigned)light):steam_brass(light);
            if(distance<25)color=steam_mix(color,0x493221,150);
            steam_put(&c,&map,x,y,steam_dither(color,x,y),(unsigned)hub_clampi(boundary*16+128,0,256));
        }
    }
}

static void ruby(hub_canvas_t *c,int cx,int cy,int r)
{
    hub_disk_aa(c,cx+1,cy+1,(unsigned)(r+2)*256U,0x1c1510);
    hub_disk_aa(c,cx,cy,(unsigned)(r+1)*256U,0xc49b66);
    hub_ring_aa(c,cx,cy,(unsigned)(r+1)*256U,190,0xf7dba2);
    hub_disk_aa(c,cx,cy,(unsigned)r*256U,0x510c26);
    static const uint32_t crystal[]={0xb81e4d,0x8c0f38,0x520b26,0xae0f3c,
                                     0xd9245c,0xee668c,0xad1643,0xfa7294};
    hub_point_q8_t table=steam_polar(cx-1,cy-1,0,0);
    for(unsigned i=0;i<8;i++){
        const hub_point_q8_t facet[]={table,steam_polar(cx,cy,r,i*8192U),
                                     steam_polar(cx,cy,r,(i+1U)*8192U)};
        hub_polygon_aa(c,facet,3,crystal[i]);
    }
    hub_disk_aa(c,cx,cy,2*256,0xc81d4e);
    hub_line_aa(c,cx-2,cy-2,cx,cy-3,320,0xffadc6);
    hub_pixel(c,cx-2,cy-2,0xfff7f3);
    hub_pixel(c,cx-1,cy-2,0xfed0d8);
}

static void bridge(hub_canvas_t *c,int x,int y,int span)
{
    int shoulder=span*3/5;
    const hub_point_q8_t plate[]={
        {(x-span)*256,(y+7)*256},{(x-span)*256,y*256},{(x-shoulder)*256,(y-5)*256},
        {(x+shoulder)*256,(y-5)*256},{(x+span)*256,y*256},{(x+span)*256,(y+7)*256}
    };
    hub_canvas_t shadow=*c;
    shadow.opacity=shadow.opacity*123/256;
    hub_line_aa(&shadow,x-span+1,y+5,x+span+1,y+5,9*256,0x090b0a);
    hub_polygon_aa(c,plate,sizeof(plate)/sizeof(plate[0]),0x7e7870);
    hub_line_aa(c,x-shoulder,y-5,x+shoulder,y-5,175,0xded7bd);
    hub_line_aa(c,x-span+2,y+5,x+span-2,y+5,180,0x433d36);
    for(int j=-3;j<=3;j+=2)
        hub_line_aa(c,x-shoulder-4,y+j,x+shoulder+4,y+j,92,j<0?0xb4b0a3:0x9d9588);
    steam_screw(c,x-span+6,y+2,4,7600U,false);
    steam_screw(c,x+span-6,y+2,4,11600U,false);
    ruby(c,x,y,span>25?5:4);
}

void steam_mechanisms_draw(hub_canvas_t *c,const steam_motion_t *motion)
{
    const steam_layout_t *l=steam_layout(c->s);
    hub_rect_t side=l->mechanism,heart=l->aperture;
    uint32_t phase=motion->phase_ms;
    prepare_wheel_geometry();
    hub_canvas_t corner=*c;
    if(steam_clip(&corner,side)){
        int ax=side.x+side.w*39/100,ay=side.y+side.h*36/100;
        int bx=ax+18,by=ay+22;
        unsigned mesh=steam_bearing(bx-ax,by-ay);
        wheel(&corner,side,true,ax,ay,17,16,mesh+steam_gear_phase(phase,16,false),false);
        wheel(&corner,side,true,bx,by,12,12,mesh+32768U+steam_gear_phase(phase,12,true),true);
    }
    hub_canvas_t watch=*c;
    if(steam_clip(&watch,heart)){
        int radius=heart.w/2,x=heart.x+radius,y=heart.y;
        int ax=x-radius*47/100,ay=y+heart.h*61/100;
        int bx=x+radius*17/100,by=y+heart.h*69/100;
        unsigned mesh=steam_bearing(bx-ax,by-ay);
        wheel(&watch,heart,false,ax,ay,radius*35/100,16,mesh+steam_gear_phase(phase,16,true),false);
        wheel(&watch,heart,false,bx,by,radius*25/100,12,mesh+32768U+steam_gear_phase(phase,12,false),false);
        int oscillation=hub_sin_q15(phase*192U)*12900/32768;
        int bridge_y=y+heart.h*57/100;
        wheel(&watch,heart,false,x,bridge_y-5,radius*46/100,0,(unsigned)(oscillation+8192),true);
        bridge(&watch,x,bridge_y,radius*72/100);
    }
}

static const char *const gauge_label[]={"V1","RAM","USB MB/S"};

void steam_gauges_face(hub_canvas_t *c)
{
    const steam_layout_t *l=steam_layout(c->s);
    int y=l->gauges.y;
    for(unsigned i=0;i<STEAM_GAUGES;i++){
        int x=l->gauge_x[i];
        steam_engrave(c,x-23,y+10,gauge_label[i],13,1,0,0xdac297);
        hub_line(c,x-45,y+25,x+53,y+25,0x89653e);
        hub_line(c,x-45,y+26,x+53,y+26,0x080b0b);
        for(int j=0;j<=20;j++){
            int u=x-45+j*98/20;
            hub_line(c,u,y+(j%5?23:20),u,y+24,j%5?0x69553c:0xab8956);
        }
    }
}

uint32_t steam_gauge_value(const hub_ui_t *s,const steam_motion_t *motion,unsigned i)
{
    const bool valid[]={s->cpu_valid,s->heap_valid,s->rates_valid};
    if(!valid[i])return 0;
    const unsigned value[]={s->cpu_x10,s->heap_free/1048576U,s->payload_bytes_s/100000U};
    unsigned tick=(unsigned)hub_clampi(motion->position[i],0,256000)*94U/256000U;
    /* The low byte holds the painted tick plus one. Zero is an absent sample. */
    unsigned reading=i==0&&value[i]>1000U?1000U:value[i];
    return (reading<<8)|(tick+1U);
}

hub_rect_t steam_gauge_rect(const hub_ui_t *s,unsigned i)
{
    const steam_layout_t *l=steam_layout(s);
    return (hub_rect_t){l->gauge_x[i]-47,l->gauges.y,122,30};
}

void steam_gauge_draw(hub_canvas_t *c,unsigned i,uint32_t value)
{
    const steam_layout_t *l=steam_layout(c->s);
    int x=l->gauge_x[i],y=l->gauges.y;
    unsigned reading=value>>8;
    char text[16];
    if(!value)snprintf(text,sizeof(text),"--");
    else if(i==0)snprintf(text,sizeof(text),"%u.%u%%",reading/10U,reading%10U);
    else if(i==1)snprintf(text,sizeof(text),"%uM",reading);
    else snprintf(text,sizeof(text),"%u.%u",reading/10U,reading%10U);
    steam_engrave(c,x+36,y+11,text,16,1,0,0xffdfa8);
    if(value){
        int stop=x-45+(int)(value&255U);
        hub_line_aa(c,stop,y+20,stop,y+27,440,0xf6bd68);
        hub_pixel(c,stop,y+21,0xffefb9);
    }
}
