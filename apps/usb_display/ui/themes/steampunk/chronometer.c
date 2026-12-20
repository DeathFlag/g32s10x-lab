#include "chronometer.h"
#include "layout.h"
#include "materials.h"
#include "type.h"
#include <stdlib.h>

static steam_clock_time_t clock_angles(uint32_t seconds,uint32_t elapsed)
{
    steam_clock_time_t time={0};
    seconds=(seconds%86400U+elapsed/1000U)%86400U;
    uint32_t milliseconds=elapsed%1000U;
    time.hour=((seconds%43200U)*65536U+milliseconds*65536U/1000U)/43200U;
    time.minute=((seconds%3600U)*65536U+milliseconds*65536U/1000U)/3600U;
    time.second=(seconds%60U*1000U+milliseconds)*65536U/60000U;
    time.valid=true;
    time.pm=seconds>=43200U;
    return time;
}

steam_clock_time_t steam_clock_time(const hub_ui_t *s,uint32_t now)
{
    return s->clock_valid?clock_angles(s->clock_seconds,(uint32_t)(hub_clock_elapsed(s,now)%86400000U)):(steam_clock_time_t){0};
}

steam_clock_time_t steam_clock_display_time(const hub_ui_t *s,uint32_t now)
{
    return s->clock_valid?steam_clock_time(s,now):
        clock_angles(0,(uint32_t)(hub_ui_uptime_ms(s,now)%43200000U));
}

hub_point_q8_t steam_polar(int x,int y,int radius,unsigned turn)
{
    return (hub_point_q8_t){
        x*256+hub_sin_q15(turn)*radius/128,
        y*256-hub_sin_q15(turn+16384U)*radius/128
    };
}

unsigned steam_bearing(int dx,int dy)
{
    static const uint16_t octant[]={
        0,163,326,489,651,813,975,1136,1297,1457,
        1617,1775,1933,2090,2246,2401,2555,2708,2860,3010,
        3159,3307,3453,3599,3742,3884,4025,4164,4302,4438,
        4572,4705,4836,4966,5094,5220,5344,5467,5589,5708,
        5826,5943,6058,6171,6282,6392,6500,6607,6712,6815,
        6917,7018,7117,7214,7310,7405,7498,7589,7679,7768,
        7856,7942,8026,8110,8192,
    };
    int x=abs(dx), y=abs(dy);
    if(!x&&!y)return 0;
    unsigned ratio=(unsigned)(x<y?x*4096/y:y*4096/x);
    unsigned i=ratio>>6,part=ratio&63U;
    unsigned a=octant[i];
    if(part)a+=((octant[i+1]-a)*part)>>6;
    if(x>y)a=16384U-a;
    if(dy>0)a=32768U-a;
    return dx<0?65536U-a:a;
}

static uint32_t bezel_pixel(int x,int y,int length,int profile,unsigned flutes)
{
    int radial, tangent=0, base, polish;
    if(profile<35){
        unsigned angle=steam_bearing(x,y)*flutes;
        tangent=hub_sin_q15(angle)*104/32768;
        radial=154-profile*5;
        base=72+hub_sin_q15(angle+16384U)*38/32768;
        polish=119;
    }else if(profile<54){
        radial=215-(profile-35)*21;
        base=profile<43?31:130;
        polish=102;
    }else if(profile<174){
        radial=176-(profile-54)*352/120;
        base=78;
        polish=133;
    }else if(profile<205){
        radial=194-(profile-174)*11;
        base=profile<184?31:122;
        polish=90;
    }else{
        radial=-58-(profile-205)*3;
        base=profile<221?105:38;
        polish=109;
    }
    int nx=(radial*x-tangent*y)*16/length;
    int ny=(radial*y+tangent*x)*16/length;
    int nz=(int)hub_isqrt((uint32_t)hub_clampi(65536-radial*radial-tangent*tangent,0,65536));
    int diffuse=hub_clampi((-105*nx-135*ny+189*nz)/256,0,256);
    int spec=hub_clampi((-57*nx-73*ny+239*nz)/256,0,256);
    /* Fixed-point Blinn-Phong with a narrow specular lobe and broad
     * warm environmental reflection across the convex brass. */
    spec=spec*spec/256;
    spec=spec*spec/256;
    spec=spec*spec/256;
    spec=spec*spec/256;
    int reflection=hub_clampi((ny+nx+61)/7,0,32);
    return steam_brass(base+diffuse*83/256+spec*polish/256+reflection);
}

static void enamel_and_bezel(hub_canvas_t *canvas,const steam_layout_t *l,int rim)
{
    int cx=l->clock_x,cy=l->clock_y,r=l->clock_r,reach=r+13;
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,(hub_rect_t){cx-reach,cy-reach,2*reach+1,2*reach+1}))return;
    steam_map_t map=steam_map(&c);
    int face=r-rim,porcelain=face-5;
    int body2=porcelain*porcelain,inside2=(face-1)*(face-1),outside2=(r+1)*(r+1);
    int glow_rate=4096/body2+1;
    for(int y=c.y0;y<c.y1;y++){
        int dy=y-cy,y2=dy*dy,shadow_y2=(dy-4)*(dy-4);
        for(int x=c.x0;x<c.x1;x++){
            int dx=x-cx,d2=dx*dx+y2;
            uint32_t color;
            unsigned coverage=256;
            if(d2<body2){
                int warmth=hub_clampi(d2*glow_rate/128+dy/2,0,175);
                color=steam_mix(0xf6efdc,0xd9c39d,(unsigned)warmth);
                /* Soft dial well and a curved highlight below the crystal.
                 * Only evaluate the outer crescent when building the dial. */
                int depth=(body2-d2)/porcelain;
                if(depth<28){
                    int shade=hub_clampi(95-depth*4-(dx+dy)/6,0,120);
                    color=steam_mix(color,0x644a31,(unsigned)shade);
                }
                if(dx+dy< -porcelain){
                    int arc=abs(depth-14);
                    unsigned shine=(unsigned)hub_clampi(146-arc*12,0,146);
                    color=steam_mix(color,0xfffefa,shine);
                }
                color=steam_mix(color,steam_grain(x,y)&128U?0xfff9ed:0x9d8466,steam_grain(x,y)>>4);
            }else if(d2<=outside2){
                int length=(int)hub_isqrt((uint32_t)d2*256U);
                int depth=r*16-length;
                if(d2<inside2){
                    int penumbra=(length-porcelain*16)*3;
                    unsigned shade=(unsigned)hub_clampi(penumbra+(dx+dy)/12,0,153);
                    color=steam_mix(0xe2d8bd,0x594631,shade);
                }else if(depth>=rim*16){
                    color=steam_mix(0x776449,0xd5c49f,(unsigned)hub_clampi(158-(dx+dy)/2,0,256));
                }else{
                    int profile=hub_clampi(depth*16/rim,0,255);
                    color=bezel_pixel(dx,dy,length,profile,(unsigned)(r+39));
                }
                coverage=(unsigned)hub_clampi(depth*16+128,0,256);
                if(coverage<256){
                    int outer=(dx-2)*(dx-2)+shadow_y2;
                    unsigned shade=(unsigned)hub_clampi(((r+8)*(r+8)-outer)*176/(r*16),0,176);
                    if(shade)steam_put(&c,&map,x,y,0x1061,shade);
                }
            }else{
                int outer=(dx-2)*(dx-2)+shadow_y2;
                unsigned shade=(unsigned)hub_clampi(((r+8)*(r+8)-outer)*176/(r*16),0,176);
                if(shade)steam_put(&c,&map,x,y,0x1061,shade);
                continue;
            }
            if(coverage)steam_put(&c,&map,x,y,steam_dither(color,x,y),coverage);
        }
    }
}

static void tick(hub_canvas_t *c,int x,int y,int from,int to,unsigned angle,
                 unsigned width,uint32_t color)
{
    hub_point_q8_t a=steam_polar(x,y,from,angle);
    hub_point_q8_t b=steam_polar(x,y,to,angle);
    hub_line_aa(c,(a.x+128)/256,(a.y+128)/256,(b.x+128)/256,(b.y+128)/256,width,color);
}

void steam_clock_face(hub_canvas_t *c)
{
    static const char *const hours[]={"XII","I","II","III","IV","V","VI","VII","VIII","IX","X","XI"};
    const steam_layout_t *l=steam_layout(c->s);
    int x=l->clock_x,y=l->clock_y,r=l->clock_r, rim=r*14/100;
    int track=r-rim-8, major=r/17, numeral=track-major-r/9;
    enamel_and_bezel(c,l,rim);
    hub_canvas_t engine=*c;
    engine.opacity=c->opacity*64/256;
    for(int i=0;i<6;i++){
        unsigned radius=(unsigned)(r*48/100-i*2);
        hub_ring_aa(&engine,x,y,radius*256U+96,160,0xaf8853);
    }
    hub_ring_aa(c,x,y,(unsigned)track*256U+128,218,0x392e24);
    hub_ring_aa(c,x,y,(unsigned)(track-major)*256U+96,174,0x615243);
    for(unsigned i=0;i<60;i++){
        bool hour=i%5==0;
        unsigned angle=i*65536U/60U;
        tick(c,x,y,track-major,track,angle,hour?564:230,hour?0x26180e:0x665137);
        if(hour){
            bool six=i==30;
            /* Give the two neighbors of the opening their own engraving
             * clearance while leaving the precision chapter ring in place. */
            unsigned inscription=angle;
            if(i==25)inscription-=780U;
            if(i==35)inscription+=1140U;
            hub_point_q8_t p=steam_polar(x,y,six?track-major-r/15:numeral,inscription);
            unsigned tangent=inscription>16384U&&inscription<49152U?inscription+32768U:inscription;
            steam_roman(c,(p.x+128)/256,(p.y+128)/256,hours[i/5],six?r*8/100:r*13/100,tangent);
        }
    }
    int name_y=y-r*39/100;
    steam_engrave(c,x,name_y,"AETHER",r>150?15:12,3,0,0x291a11);
    steam_engrave(c,x,name_y+(r>150?16:14),"CHRONOMETER",r>150?11:10,r>150?1:0,0,0x38261b);
    for(unsigned i=0;i<4;i++){
        hub_point_q8_t p=steam_polar(x,y,r-rim/2-1,i*16384U);
        steam_screw(c,(p.x+128)/256,(p.y+128)/256,r/31,2900U+i*3400U,false);
    }
}

typedef struct {
    int x,y,sin,cos;
} hand_axis_t;

static hand_axis_t hand_axis(int x,int y,unsigned angle)
{
    return (hand_axis_t){x*256,y*256,hub_sin_q15(angle),hub_sin_q15(angle+16384U)};
}

static hub_point_q8_t hand_point(hand_axis_t a,int along,int across)
{
    return (hub_point_q8_t){a.x+(a.sin*along+a.cos*across)/32768,
                           a.y+(a.sin*across-a.cos*along)/32768};
}

static void eyelet(hub_canvas_t *canvas,hand_axis_t axis,int along,int radius,bool seconds,bool shadow)
{
    hub_point_q8_t p=hand_point(axis,along*256,0);
    int hole=radius-(seconds?265:457);
    hub_point_q8_t cut=hand_point(axis,along*256+(seconds?0:154),seconds?0:67);
    int span=(radius+255)/256+1;
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,(hub_rect_t){p.x/256-span,p.y/256-span,2*span+2,2*span+2}))return;
    steam_map_t map=steam_map(&c);
    unsigned fade=shadow?3:2;
    for(int y=c.y0;y<c.y1;y++)for(int x=c.x0;x<c.x1;x++){
        int dx=x*256-p.x,dy=y*256-p.y;
        int edge=(radius*radius-dx*dx-dy*dy)/(int)(fade*(unsigned)radius);
        if(edge<=-128)continue;
        int hx=x*256-cut.x,hy=y*256-cut.y;
        int opening=(hx*hx+hy*hy-hole*hole)/(int)(fade*(unsigned)hole);
        int cover=(edge<opening?edge:opening)+128;
        if(cover<=0)continue;
        uint32_t low=seconds?0x996331:0x0f2436, high=seconds?0xf6d28f:0x5594bb;
        unsigned light=(unsigned)hub_clampi(118-(dx+dy)*126/radius+opening/3,0,256);
        uint32_t color=shadow?0x3b281d:steam_mix(low,high,light);
        steam_put(&c,&map,x,y,hub_color(c.s,color),(unsigned)hub_clampi(cover,0,256));
    }
}

/* Swiss Haute Horlogerie Faceted Champagne-Gold & Super-LumiNova Dauphine Hands. */
static void pomme(hub_canvas_t *c,int x,int y,unsigned angle,int length,int width,bool shadow)
{
    hand_axis_t a=hand_axis(x,y,angle);
    int shoulder=(width+2)*256+(shadow?140:0);
    int mid_len=length*20/100;
    const hub_point_q8_t body[]={
        hand_point(a,-16*256,-shoulder/2),
        hand_point(a,mid_len*256,-shoulder),
        hand_point(a,length*256,0),
        hand_point(a,mid_len*256,shoulder),
        hand_point(a,-16*256,shoulder/2),
    };
    if(shadow){
        hub_polygon_aa(c,body,sizeof(body)/sizeof(body[0]),0x04060a);
        return;
    }
    /* Continuous facet lighting prevents a flash at the light axis. */
    const hub_point_q8_t lit_facet[]={
        hand_point(a,-16*256,0),
        hand_point(a,-16*256,-shoulder/2),
        hand_point(a,mid_len*256,-shoulder),
        hand_point(a,length*256,0),
    };
    const hub_point_q8_t lume[]={
        hand_point(a,mid_len*256,-shoulder/3),
        hand_point(a,(length*84/100)*256,0),
        hand_point(a,mid_len*256,shoulder/3),
        hand_point(a,(mid_len-6)*256,0),
    };
    bool silver=width==3;
    hub_point_q8_t border[]={
        hand_point(a,-17*256,-shoulder/2-270),
        hand_point(a,mid_len*256,-shoulder-300),
        hand_point(a,(length+3)*256,0),
        hand_point(a,mid_len*256,shoulder+300),
        hand_point(a,-17*256,shoulder/2+270)
    };
    hub_polygon_aa(c,border,5,0x07090d);
    int incidence=(a.cos+a.sin)/460;
    uint32_t dark=silver?0x687787:0x876434, bright=silver?0xeef4fa:0xffdc96;
    hub_polygon_aa(c,body,5,steam_mix(dark,bright,100-incidence));
    hub_polygon_aa(c,lit_facet,4,steam_mix(dark,bright,155+incidence));
    hub_polygon_aa(c,lume,sizeof(lume)/sizeof(lume[0]),silver?0xffffff:0xfff6dd);
}

/* Razor-thin champagne-gold sweeping seconds hand with crimson pointer tip & open counterweight. */
static void sweep(hub_canvas_t *c,int x,int y,unsigned angle,int length,bool shadow)
{
    hand_axis_t a=hand_axis(x,y,angle);
    hub_point_q8_t from=hand_point(a,-22*256,0),to=hand_point(a,length*256,0);
    int dx=to.x-from.x,dy=to.y-from.y;
    bool steep=abs(dy)>abs(dx);
    if(steep){
        from=(hub_point_q8_t){from.y,from.x};
        to=(hub_point_q8_t){to.y,to.x};
    }
    if(from.x>to.x){hub_point_q8_t p=from;from=to;to=p;}
    int run=to.x-from.x;
    int slope=(to.y-from.y)*16384/run;
    int half=(shadow?190:108)+(shadow?56:34)*abs(slope)/16384;
    steam_map_t map=steam_map(c);
    uint16_t core=hub_color(c->s,shadow?0x05070b:0xc6a468);
    uint16_t gold=hub_color(c->s,shadow?0x05070b:0xf4dea8);
    uint16_t red=hub_color(c->s,0xec5461);
    int axis=steep?a.y:a.x;
    int tip=abs((steep?a.cos:a.sin)*length/128)*80/100;
    int left=hub_clampi(from.x/256,steep?c->y0:c->x0,steep?c->y1:c->x1);
    int right=hub_clampi(to.x/256+1,steep?c->y0:c->x0,steep?c->y1:c->x1);
    for(int i=left;i<right;i++){
        int mid=from.y+(i*256-from.x)*slope/16384;
        bool ruby=!shadow && abs(i*256-axis)>tip;
        int stroke=ruby?half*2:half;
        int lo=hub_clampi((mid-half)/256-1,steep?c->x0:c->y0,steep?c->x1:c->y1);
        int hi=hub_clampi((mid+half)/256+2,steep?c->x0:c->y0,steep?c->x1:c->y1);
        for(int j=lo;j<hi;j++){
            int d=j*256-mid;
            unsigned cover=(unsigned)hub_clampi(stroke+128-abs(d),0,256);
            if(cover)steam_put(c,&map,steep?j:i,steep?i:j,ruby?red:d>0?core:gold,cover);
        }
    }
    eyelet(c,a,-22,(shadow?4*256+124:4*256+34),true,shadow);
}

static int hand_length(int r,unsigned index)
{
    static const int lengths[]={55,73,85};
    return r*lengths[index]/100;
}

void steam_clock_paths(const hub_ui_t *s,const uint16_t turns[3],hub_point_q8_t paths[3][2])
{
    const steam_layout_t *l=steam_layout(s);
    for(unsigned i=0;i<3;i++){
        paths[i][0]=steam_polar(l->clock_x,l->clock_y,i==2?-26:-14,turns[i]);
        paths[i][1]=steam_polar(l->clock_x,l->clock_y,hand_length(l->clock_r,i),turns[i]);
    }
}

void steam_clock_hands(hub_canvas_t *c,uint32_t now)
{
    const steam_layout_t *l=steam_layout(c->s);
    steam_clock_time_t time=steam_clock_display_time(c->s,now);
    int x=l->clock_x,y=l->clock_y,r=l->clock_r;
    hub_canvas_t shadow=*c;
    shadow.opacity=shadow.opacity*92/256;
    pomme(&shadow,x+2,y+3,time.hour,hand_length(r,0),4,true);
    pomme(&shadow,x+2,y+3,time.minute,hand_length(r,1),3,true);
    sweep(&shadow,x+2,y+3,time.second,hand_length(r,2),true);
    pomme(c,x,y,time.hour,hand_length(r,0),4,false);
    pomme(c,x,y,time.minute,hand_length(r,1),3,false);
    sweep(c,x,y,time.second,hand_length(r,2),false);
    /* Polished obsidian & champagne-gold central cannon pinion cap */
    hub_disk_aa(c,x+1,y+2,8*256,0x06080d);
    hub_disk_aa(c,x,y,8*256,0x9e824c);
    hub_ring_aa(c,x,y,8*256,240,0xf4dea8);
    hub_disk_aa(c,x,y,5*256,0x141922);
    hub_ring_aa(c,x,y,3*256,220,0xe0c080);
    hub_disk_aa(c,x,y,460,0xf6e6be);
    hub_pixel(c,x-2,y-3,0xfff6dc);
}

hub_rect_t steam_clock_bounds(const hub_ui_t *s,uint32_t now)
{
    const steam_layout_t *l=steam_layout(s);
    steam_clock_time_t time=steam_clock_display_time(s,now);
    int x=l->clock_x,y=l->clock_y,r=l->clock_r;
    int left=x-31,right=x+32,top=y-13,bottom=y+r/5+14;
    const uint16_t angles[]={(uint16_t)time.hour,(uint16_t)time.minute,(uint16_t)time.second};
    hub_point_q8_t paths[3][2];
    steam_clock_paths(s,angles,paths);
    for(unsigned i=0;i<3;i++)for(unsigned end=0;end<2;end++){
        hub_point_q8_t p=paths[i][end];
        int px=p.x/256,py=p.y/256;
        if(px-11<left)left=px-11;
        if(px+14>right)right=px+14;
        if(py-11<top)top=py-11;
        if(py+15>bottom)bottom=py+15;
    }
    return (hub_rect_t){left,top,right-left,bottom-top};
}
