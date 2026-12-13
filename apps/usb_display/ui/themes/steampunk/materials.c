#include "materials.h"
#include "layout.h"
#include <stdlib.h>

steam_map_t steam_map(const hub_canvas_t *c)
{
    int x,y,xx,xy,yx,yy,stride=c->s->panel_w;
    hub_ui_to_panel(c->s,0,0,&x,&y);
    hub_ui_to_panel(c->s,1,0,&xx,&xy);
    hub_ui_to_panel(c->s,0,1,&yx,&yy);
    int origin=x+y*stride;
    return (steam_map_t){origin,xx+xy*stride-origin,yx+yy*stride-origin};
}

uint32_t steam_brass(int light)
{
    light=hub_clampi(light,0,255);
    if(light<144)return steam_mix(0x291b11,0xb38550,(unsigned)(light*16/9));
    return steam_mix(0xb38550,0xffebb9,(unsigned)((light-144)*256/111));
}

static uint32_t cast_pigment(int u,int warm_y,int vignette_y,bool brushed)
{
    int warm_x=u-28,vignette_x=u-128;
    int warmth=hub_clampi(227-(warm_x*warm_x+warm_y)/42,0,230);
    int shade=hub_clampi((vignette_x*vignette_x+vignette_y)/224,0,172);
    uint32_t pigment=steam_mix(brushed?0x252221:0x17201e,
        brushed?0x52402e:0x563820,(unsigned)warmth);
    return steam_mix(pigment,brushed?0x121010:0x090f10,(unsigned)shade);
}

static uint32_t grain_iron(uint32_t pigment,int v,int x,int y,bool brushed)
{
    /* Fine pit grain with a weaker, spatially correlated underlayer. The
     * regulator adds short tool marks from anisotropic grain. Every palette
     * channel is at least nine, so the signed offset cannot borrow a channel. */
    int pits=(int)(steam_grain(x,y)>>5)-4+(int)(steam_grain(x>>2,y>>2)>>6)-2;
    if(brushed)pits+=(int)(steam_grain(x>>5,y)>>6)-2;
    return pigment+(uint32_t)(pits*0x010101+(v>>7));
}

static uint32_t plate_pixel(steam_finish_t finish,int edge,int light,int u,int v,
                            int warm_y,int vignette_y,int x,int y)
{
    static const int rail[]={57,157,205,149,96,46,31};
    int level=edge/256;
    if(finish==STEAM_CASE||finish==STEAM_REGULATOR){
        if(level<5){
            static const int case_rail[]={61,164,169,83,44};
            return steam_brass(case_rail[level]+light);
        }
        bool brushed=finish==STEAM_REGULATOR;
        return grain_iron(cast_pigment(u,warm_y,vignette_y,brushed),v,x,y,brushed);
    }
    if(finish==STEAM_GILT){
        if(level<2)return 0x100d0a;
        if(level<6)return steam_brass(rail[level]+light);
        int glint=hub_clampi(48-abs(u+v/3-87)/2,0,48);
        int brush=(int)(steam_grain(x/29,y)>>5)-4;
        return steam_brass(181-v/7+glint+brush);
    }
    if(finish==STEAM_PARCHMENT){
        unsigned grain=steam_grain(x,y);
        unsigned weight=(unsigned)hub_clampi(216+light/3+(int)(grain>>3)-16,0,256);
        if(level<2)return steam_mix(0x58402c,0xc69e63,(unsigned)edge/2U);
        if(level<6)weight=weight*(unsigned)(level+2)/8U;
        return steam_mix(0xa07a4c,0xf2dcb0,weight);
    }
    if(level<7){
        if(finish==STEAM_RECESS)return steam_brass(rail[level]+light*3/4);
        if(level<2)return steam_mix(0x050807,0x16100d,(unsigned)edge/2U);
        if(level<=4)return steam_brass(rail[level]+light+(finish==STEAM_DEPRESSED?49:-35));
        if(level<=5)return steam_brass(39+light/4);
    }
    if(finish==STEAM_RECESS){
        int well=hub_clampi((level-6)*21,0,240);
        return steam_mix(0x39291b,0x070a09,(unsigned)well);
    }
    /* The polished cap has a curved softbox reflection. Reversing the rim
     * illumination and moving the reflected arc inward sinks the active key. */
    bool down=finish==STEAM_DEPRESSED;
    int off=u-106;
    int arc=abs(v-(down?69:39)-off*off/1320);
    int sheen=hub_clampi((56-arc)*(down?3:4),0,224);
    uint32_t key=steam_mix(down?0x111717:0x111614,down?0x514235:0x454943,(unsigned)sheen);
    if(level<10)key=steam_mix(0x050807,key,(unsigned)(level-5)*51U);
    return key;
}

static void iron_span(const hub_canvas_t *c,const steam_map_t *map,int left,int right,int x0,int ux,
                      int v,int warm_y,int vignette_y,int y,bool brushed)
{
    int step=map->dx,at=map->origin+left*step+y*map->dy,last=-1;
    uint32_t pigment=0;
    for(int x=left;x<right;x++,at+=step){
        int u=(x-x0)*ux/256;
        if(u!=last){
            pigment=cast_pigment(u,warm_y,vignette_y,brushed);
            last=u;
        }
        uint16_t pixel=steam_dither(grain_iron(pigment,v,x,y,brushed),x,y);
        c->p[at]=c->opacity==256?pixel:hub_blend(c->p[at],pixel,c->opacity);
    }
}

void steam_plate(hub_canvas_t *canvas,hub_rect_t r,int radius,steam_finish_t finish)
{
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,r))return;
    steam_map_t map=steam_map(&c);
    int right=r.x+r.w-1,bottom=r.y+r.h-1;
    int ux=(256*256)/r.w, vy=(256*256)/r.h;
    int round=radius*256;
    for(int y=c.y0;y<c.y1;y++){
        int yd=y-r.y, v=yd*vy/256, upper=yd<=bottom-y;
        int dy=upper?yd:bottom-y, ey=dy*256+128;
        int warm_y=(v-31)*(v-31), vignette_y=(v-120)*(v-120);
        bool iron=(finish==STEAM_CASE||finish==STEAM_REGULATOR)&&ey>=5*256;
        int inset=ey<round?radius:5;
        int fill_left=hub_clampi(r.x+inset,c.x0,c.x1);
        int fill_right=hub_clampi(right-inset+1,c.x0,c.x1);
        for(int x=c.x0;x<c.x1;x++){
            if(iron&&x==fill_left&&fill_left<fill_right){
                iron_span(&c,&map,fill_left,fill_right,r.x,ux,v,warm_y,vignette_y,y,finish==STEAM_REGULATOR);
                x=fill_right-1;
                continue;
            }
            int xd=x-r.x,left=xd<=right-x;
            int dx=left?xd:right-x,ex=dx*256+128;
            int edge=ex<ey?ex:ey,light=0;
            if(edge<8*256){
                light=ex<ey?(left?34:-36):(upper?54:-54);
            }
            if(ex<round&&ey<round){
                int nx=round-ex,ny=round-ey;
                int length=(int)hub_isqrt((uint32_t)(nx*nx+ny*ny));
                edge=round-length;
                if(edge<=-128)continue;
                light=((left?34:-36)*nx+(upper?54:-54)*ny)/length;
            }
            unsigned coverage=(unsigned)hub_clampi(edge+128,0,256);
            if(edge<0)edge=0;
            uint32_t color=plate_pixel(finish,edge,light,xd*ux/256,v,warm_y,vignette_y,x,y);
            steam_put(&c,&map,x,y,steam_dither(color,x,y),coverage);
        }
    }
}

void steam_screw(hub_canvas_t *canvas,int cx,int cy,int radius,unsigned turn,bool cross)
{
    hub_canvas_t c=*canvas;
    if(!steam_clip(&c,(hub_rect_t){cx-radius-2,cy-radius-2,2*radius+5,2*radius+5}))return;
    hub_disk_aa(&c,cx+1,cy+1,(unsigned)(radius+1)*256U,0x110d0a);
    steam_map_t map=steam_map(&c);
    int sin=hub_sin_q15(turn),cos=hub_sin_q15(turn+16384U);
    int square=radius*radius;
    for(int y=c.y0;y<c.y1;y++)for(int x=c.x0;x<c.x1;x++){
        int dx=x-cx,dy=y-cy,remaining=square-dx*dx-dy*dy;
        unsigned coverage=(unsigned)hub_clampi(remaining*128/radius+128,0,256);
        if(!coverage)continue;
        int height=(int)hub_isqrt((uint32_t)hub_clampi(remaining,0,square)*256U);
        int incident=hub_clampi((height-8*dx-12*dy)*8/radius,0,255);
        int slot_v=(dx*sin+dy*cos)/128,slot_u=(dx*cos-dy*sin)/128;
        int slot=abs(slot_v),along=abs(slot_u);
        if(cross&&along<slot){slot=along;along=abs(slot_v);}
        uint32_t metal=steam_brass(48+incident);
        if(along<radius*199){
            unsigned cut=(unsigned)hub_clampi(radius*34+84-slot,0,256);
            metal=steam_mix(metal,slot_v>0?0x503423:0x20150f,cut);
            if(slot_v<0&&slot>radius*34)metal=steam_mix(metal,0xedd6a0,cut/2);
        }
        steam_put(&c,&map,x,y,steam_dither(metal,x,y),coverage);
    }
}
