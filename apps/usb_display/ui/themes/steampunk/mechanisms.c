#include "mechanisms.h"
#include "assets/mechanism_art.h"

/* Tiny decorative mechanisms, independent of telemetry and the clock. Frozen
 * in the existing modal cache; normal video returns before this is called. */
void steam_mechanisms_draw(hub_canvas_t *c,uint32_t now)
{
    static const int locations[2][4]={{14,32,385,805},{9,22,754,440}};
    const int *pos=locations[c->s->rotation&1];
    unsigned frame=now/100U%STEAM_MECH_FRAMES;
    uint16_t red[32],green[64],blue[32];unsigned brightness=c->s->brightness;
    for(unsigned i=0;i<64;i++){
        green[i]=(uint16_t)((i*brightness/100)<<5);
        if(i<32){blue[i]=(uint16_t)(i*brightness/100);red[i]=(uint16_t)(blue[i]<<11);}
    }
    for(int part=0;part<2;part++){
        int w=part?STEAM_CRANK_W:STEAM_TEAR_W,h=part?STEAM_CRANK_H:STEAM_TEAR_H;
        int x0=pos[part*2],y0=pos[part*2+1];
        const uint16_t *src=part?steam_crank_frames+frame*w*h:steam_tear_gears+frame*w*h;
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int dx=x0+x,dy=y0+y;if(dx<c->x0||dx>=c->x1||dy<c->y0||dy>=c->y1)continue;
            unsigned at=(unsigned)(y*w+x),a=part?steam_crank_alpha[at]:(steam_tear_inside[at]?255:0);
            int px,py;hub_ui_to_panel(c->s,dx,dy,&px,&py);uint16_t *p=c->p+py*c->s->panel_w+px;
            if(a){
                uint16_t v=src[at];v=red[v>>11]|green[(v>>5)&63]|blue[v&31];
                *p=hub_blend(*p,v,(a+1)*c->opacity/256);
            }
            if(!part&&(a=steam_tear_alpha[at])!=0){
                uint16_t v=steam_tear_rim[at];v=red[v>>11]|green[(v>>5)&63]|blue[v&31];
                *p=hub_blend(*p,v,(a+1)*c->opacity/256);
            }
        }
    }
}
