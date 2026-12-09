#include "chronometer.h"
#include "layout.h"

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
    return s->clock_valid?clock_angles(s->clock_seconds,now-s->clock_at_ms):(steam_clock_time_t){0};
}

static steam_clock_time_t display_time(const hub_ui_t *s,uint32_t now)
{
    return s->clock_valid?steam_clock_time(s,now):clock_angles(0,now);
}

hub_point_q8_t steam_polar(int x,int y,int radius,unsigned turn)
{
    /* Multiplies fit signed 32-bit within the physical dial. Input radius is
     * in pixels and the output preserves eight bits of subpixel position. */
    return (hub_point_q8_t){
        x*256+hub_sin_q15(turn)*radius/128,
        y*256-hub_sin_q15(turn+16384U)*radius/128
    };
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
    int x=l->clock_x,y=l->clock_y,r=l->clock_r;
    hub_disk_aa(c,x+2,y+3,(unsigned)(r+1)*256U,0x080909);
    hub_radial_gradient(c,x,y,r,0xffde9b,0x93613b);
    hub_ring_aa(c,x,y,(unsigned)r*256U,2*256,0xe3b982);
    hub_ring_aa(c,x,y,(unsigned)(r-4)*256U,2*256,0x342418);
    hub_ring_aa(c,x,y,(unsigned)(r-8)*256U,2*256,0xecd09b);
    hub_disk_aa(c,x,y,(unsigned)(r-10)*256U,0x101413);
    hub_radial_gradient(c,x,y,r-14,0x34423a,0x1a2420);
    hub_ring_aa(c,x,y,(unsigned)(r-17)*256U,256,0xa08357);
    hub_ring_aa(c,x,y,(unsigned)(r-34)*256U,256,0x6b583f);
    hub_ring_aa(c,x,y,(unsigned)(r-65)*256U,256,0x516054);
    for(unsigned i=0;i<60;i++){
        bool major=i%5==0;
        unsigned angle=i*65536U/60U;
        tick(c,x,y,r-19,r-(major?33:26),angle,major?640:230,major?0xe7c185:0xb49166);
        if(major){
            hub_point_q8_t p=steam_polar(x,y,r-50,angle);
            steam_label(c,(p.x+128)/256,(p.y+128)/256,hours[i/5],1,0xf0d9a4);
        }
    }
    steam_label(c,x,y-51,"CHRONOMETER",1,0xe5c88f);
    hub_line(c,x-43,y-38,x+43,y-38,0x8d754f);
    hub_round_rect(c,(hub_rect_t){x-55,y+37,110,25},4,0x121615,0x726243,1);
    steam_screw(c,x-r+12,y);
    steam_screw(c,x+r-12,y);
}

static hub_point_q8_t hand_point(int x,int y,int along,int across,unsigned angle)
{
    hub_point_q8_t p=steam_polar(x,y,along,angle);
    p.x+=hub_sin_q15(angle+16384U)*across/128;
    p.y+=hub_sin_q15(angle)*across/128;
    return p;
}

static void hand(hub_canvas_t *c,int x,int y,unsigned angle,int length,int width,uint32_t color)
{
    hub_point_q8_t body[]={
        hand_point(x,y,-13,-2,angle),hand_point(x,y,10,-width,angle),
        hand_point(x,y,length-16,-width/2,angle),steam_polar(x,y,length,angle),
        hand_point(x,y,length-16,width/2,angle),hand_point(x,y,10,width,angle),
        hand_point(x,y,-13,2,angle)
    };
    hub_polygon_aa(c,body,sizeof(body)/sizeof(body[0]),color);
    tick(c,x,y,12,length-10,angle,230,0xffe8bc);
}

void steam_clock_hands(hub_canvas_t *c,uint32_t now)
{
    const steam_layout_t *l=steam_layout(c->s);
    steam_clock_time_t time=display_time(c->s,now);
    int x=l->clock_x,y=l->clock_y,r=l->clock_r;
    steam_label(c,x,y+49,c->s->clock_valid?(time.pm?"PM":"AM"):"UPTIME",1,0xe4c899);
    hand(c,x,y,time.hour,r*54/100,7,0xc99d5f);
    hand(c,x,y,time.minute,r-37,5,0xe7c99a);
    const hub_point_q8_t needle[]={
        hand_point(x,y,-27,-1,time.second),hand_point(x,y,r-28,-1,time.second),
        steam_polar(x,y,r-22,time.second),hand_point(x,y,r-28,1,time.second),
        hand_point(x,y,-27,1,time.second)
    };
    hub_polygon_aa(c,needle,sizeof(needle)/sizeof(needle[0]),0xfb824a);
    hub_point_q8_t tail=steam_polar(x,y,-24,time.second);
    hub_disk_aa(c,(tail.x+128)/256,(tail.y+128)/256,4*256,0xdf8b54);
    hub_disk_aa(c,x+1,y+2,10*256,0x121011);
    hub_disk_aa(c,x,y,9*256,0x9d7245);
    hub_ring_aa(c,x,y,9*256,256,0xf0ca8d);
    hub_disk_aa(c,x,y,4*256,0x534035);
    hub_pixel(c,x-3,y-4,0xffedc0);
}

hub_rect_t steam_clock_bounds(const hub_ui_t *s,uint32_t now)
{
    const steam_layout_t *l=steam_layout(s);
    steam_clock_time_t time=display_time(s,now);
    int x=l->clock_x,y=l->clock_y,r=l->clock_r;
    int left=x-26,right=x+26,top=y-13,bottom=y+59;
    const hub_point_q8_t end[]={
        steam_polar(x,y,r*54/100,time.hour),steam_polar(x,y,-13,time.hour),
        steam_polar(x,y,r-37,time.minute),steam_polar(x,y,-13,time.minute),
        steam_polar(x,y,r-22,time.second),steam_polar(x,y,-27,time.second)
    };
    for(unsigned i=0;i<sizeof(end)/sizeof(end[0]);i++){
        int px=end[i].x/256,py=end[i].y/256;
        if(px-10<left)left=px-10;
        if(px+11>right)right=px+11;
        if(py-10<top)top=py-10;
        if(py+11>bottom)bottom=py+11;
    }
    return (hub_rect_t){left,top,right-left,bottom-top};
}
