#include "chronometer.h"
#include "assets/chrono_art.h"

/* Face top-left, size, measured arbor (625,609 in the 1254px source).
 * The photographed dial is not recentered by rotating/scaling at runtime. */
static const int geometry[2][5]={{40,40,400,199,194},{63,5,300,149,146}};
steam_clock_time_t steam_clock_time(const hub_ui_t *s,uint32_t now)
{
    steam_clock_time_t t={0};if(!s->clock_valid)return t;
    uint32_t elapsed=now-s->clock_at_ms;
    uint32_t sec=(s->clock_seconds+elapsed/1000U)%86400U,ms=elapsed%1000U;
    t.hour=((sec%43200U+30U)/60U)%720U;
    t.minute=((sec%3600U*1000U+ms+2500U)/5000U)%720U;
    t.second=(sec%60U*10U+ms/100U)%600U;t.valid=true;t.pm=sec>=43200U;return t;
}
void steam_clock_face(hub_canvas_t *c)
{
    int land=c->s->rotation&1;const int *g=geometry[land];
    const uint16_t *face=land?chrono_face_1:chrono_face_0;
    const uint8_t *alpha=land?chrono_alpha_1:chrono_alpha_0;
    for(int y=0;y<g[2];y++)for(int x=0;x<g[2];x++){
        int dx=g[0]+x,dy=g[1]+y;if(dx<c->x0||dx>=c->x1||dy<c->y0||dy>=c->y1)continue;
        unsigned at=(unsigned)(y*g[2]+x),a=alpha[at];if(!a)continue;
        int px,py;hub_ui_to_panel(c->s,dx,dy,&px,&py);
        uint16_t *p=c->p+py*c->s->panel_w+px;
        *p=hub_blend(*p,face[at],(a+1)*c->opacity/256);
    }
}
static void hand(hub_canvas_t *c,int cx,int cy,unsigned frame,const uint16_t palette[256])
{
    const uint8_t *p=chrono_hand_data+chrono_hand_offsets[frame];
    const uint8_t *end=chrono_hand_data+chrono_hand_offsets[frame+1];
    int ox=cx-CHRONO_HAND_SIDE/2+p[0]+((unsigned)p[1]<<8);
    int oy=cy-CHRONO_HAND_SIDE/2+p[2]+((unsigned)p[3]<<8);p+=4;
    while(p<end){
        int y=oy+p[0],x=ox+p[1];unsigned n=p[2];p+=3;
        if(y<c->y0||y>=c->y1){p+=n;continue;}
        for(unsigned i=0;i<n;i++){
            int dx=x+(int)i;if(dx<c->x0||dx>=c->x1)continue;
            unsigned v=p[i],a=v&15U;if(!a)continue;
            int px,py;hub_ui_to_panel(c->s,dx,y,&px,&py);uint16_t *dst=c->p+py*c->s->panel_w+px;
            *dst=hub_blend(*dst,palette[v],(a*17U+1U)*c->opacity/256);
        }p+=n;
    }
}
static void label(hub_canvas_t *c,int cx,int cy,unsigned index)
{
    uint16_t ink=hub_color(c->s,0x605b4b);const uint8_t *src=chrono_labels+index*90*16;
    for(int y=0;y<16;y++)for(int x=0;x<90;x++){
        unsigned a=src[y*90+x];if(!a)continue;int dx=cx-45+x,dy=cy-8+y;
        if(dx<c->x0||dx>=c->x1||dy<c->y0||dy>=c->y1)continue;
        int px,py;hub_ui_to_panel(c->s,dx,dy,&px,&py);uint16_t *p=c->p+py*c->s->panel_w+px;
        *p=hub_blend(*p,ink,(a+1)*c->opacity/256);
    }
}
void steam_clock_hands(hub_canvas_t *c,uint32_t now)
{
    const int *g=geometry[c->s->rotation&1];int cx=g[0]+g[3],cy=g[1]+g[4];
    steam_clock_time_t t=steam_clock_time(c->s,now);
    if(!t.valid){label(c,cx,cy+31,2);return;}
    static uint16_t palette[256];static int brightness=-1;
    if(brightness!=c->s->brightness){hub_ui_copy_brightness(palette,chrono_hand_palette,256,c->s->brightness,100);brightness=c->s->brightness;}
    unsigned base=(c->s->rotation&1)*CHRONO_FRAMES_PER_ORIENTATION;
    hand(c,cx,cy,base+t.hour,palette);hand(c,cx,cy,base+720+t.minute,palette);
    hand(c,cx,cy,base+1440+t.second,palette);
    /* Small turned brass/steel center cap and an unobtrusive 24-hour qualifier. */
    hub_circle(c,cx+1,cy+1,5,0x625138);hub_circle(c,cx,cy,5,0x76613e);
    hub_circle(c,cx,cy,4,0xc2a265);hub_circle(c,cx,cy,2,0x253e4b);
    hub_pixel(c,cx-2,cy-3,0xeee0bc);hub_pixel(c,cx+1,cy,0x7796a2);
    label(c,cx,cy+(c->s->rotation&1?27:36),t.pm?1:0);
}
