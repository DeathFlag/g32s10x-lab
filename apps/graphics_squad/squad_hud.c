#include "squad_hud.h"
#include "squad_render.h"
#include "graphics565.h"

#include <stdlib.h>
#include <string.h>

static const uint16_t role_color[] = {0xe4f3,0x932c,0x65b6,0x9c99};
static void rect(uint16_t *p,unsigned stride,int x,int y,int w,int h,uint16_t color)
{
    if (x<0) { w+=x; x=0; }
    if (y<0) { h+=y; y=0; }
    if (x+w>SQUAD_WIDTH) w=SQUAD_WIDTH-x;
    if (y+h>SQUAD_HEIGHT) h=SQUAD_HEIGHT-y;
    if (w<=0 || h<=0) return;
    for (int j=0;j<h;++j) {
        uint16_t *row=p+(size_t)(y+j)*stride+(unsigned)x;
        for (int i=0;i<w;++i) row[i]=color;
    }
}

void squad_hud_diamond(uint16_t *p,unsigned stride,int x,int y,int radius,uint16_t color)
{
    for(int i=-radius;i<=radius;++i) {
        const int width=radius-abs(i);
        rect(p,stride,x-width,y+i,width*2+1,1,color);
    }
}

static void segment(uint16_t *p,unsigned stride,int x,int y,int x1,int y1,int size,uint16_t color)
{
    const int dx=abs(x1-x),dy=-abs(y1-y);
    const int sx=x<x1?1:-1,sy=y<y1?1:-1;
    if (dx>230 || dy < -230) return;
    int error=dx+dy;
    for (;;) {
        rect(p,stride,x,y,size,size,color);
        if (x==x1 && y==y1) break;
        const int doubled=2*error;
        if (doubled>=dy) { error+=dy; x+=sx; }
        if (doubled<=dx) { error+=dx; y+=sy; }
    }
}

void squad_hud_trail(uint16_t *p,unsigned stride,const squad_particle_trail_t *trail)
{
    if (trail->strength<11U) return;
    const uint16_t paint=trail->warm ?
        (trail->strength>75U?0xff6d:0xb4a6) : (trail->strength>75U?0x7fff:0x3dbb);
    segment(p,stride,trail->x0,trail->y0,trail->x1,trail->y1,trail->strength>104U?2:1,paint);
}

void squad_hud_sparks(uint16_t *p,unsigned stride,int x,int y,unsigned radius,
                      unsigned seed,uint16_t color,unsigned strength)
{
    static const int8_t vectors[][2]={{16,0},{13,9},{6,15},{-4,15},{-12,10},{-16,1},
        {-14,-8},{-7,-14},{3,-16},{11,-11},{8,-3},{-7,7}};
    if (strength<2) return;
    for (unsigned k=0;k<8U;++k) {
        const unsigned i=(seed+k*3U)%12U;
        const unsigned distance=radius*(9U+((i*7U+seed)%8U))/16U;
        const int dx=(int)distance*vectors[i][0]/16,dy=(int)distance*vectors[i][1]/16;
        const int tip_x=x+dx,tip_y=y+dy;
        segment(p,stride,tip_x-dx/4,tip_y-dy/4,tip_x,tip_y,strength>5U?2:1,color);
        if ((i&3U)==0U && strength>4U) squad_hud_diamond(p,stride,tip_x,tip_y,2,0xffdf);
    }
}

bool squad_hud_shot(uint16_t *p,unsigned stride,const uint16_t *depth,float xf,float yf,
                    float u,float v,float distance,unsigned size,uint16_t color)
{
    if (xf<1 || xf>=SQUAD_WIDTH-1 || yf<1 || yf>=SQUAD_HEIGHT-1 ||
        u<-100 || u>SQUAD_WIDTH+100 || v<-100 || v>SQUAD_HEIGHT+100)
        return false;
    const int x=(int)xf,y=(int)yf;
    const unsigned z=(unsigned)(65520.f-28000.f/distance);
    if (z>depth[y*SQUAD_WIDTH+x]+132U)
        return false;
    segment(p,stride,x,y,(int)u,(int)v,(int)size,color);
    return true;
}

bool squad_hud_select(unsigned x,unsigned y,unsigned *index)
{
    if (y<756U || y>=832U || x<18U || x>=462U) return false;
    const unsigned i=(x-18U)/112U;
    if (i>=SQUAD_ALLIES || (x-18U)%112U>=108U) return false;
    *index=i;
    return true;
}

static void fade_to_black(uint16_t *pixels,unsigned stride,unsigned fade)
{
    if (!fade) return;
    const graphics565_surface_t surface = {
        pixels, (size_t)stride * SQUAD_HEIGHT, SQUAD_WIDTH, SQUAD_HEIGHT, stride
    };
    (void)graphics565_dim(&surface, 32U - (fade + 7U) / 8U);
}

#include "assets/labels.inc"

static const label_t *const names[]={&label_hoshino,&label_kayoko,&label_konoka,&label_hina};
static const label_t *const roman[]={&label_h_en,&label_k_en,&label_s_en,&label_i_en};
static const label_t *const waves[]={&label_one,&label_two,&label_three,&label_four};

static void label(uint16_t *p,unsigned stride,int cx,int cy,const label_t *word,uint16_t paint)
{
    const int left=cx-word->width/2,top=cy-word->height/2;
    const unsigned r=paint>>11,g=(paint>>5)&63U,b=paint&31U;
    for (unsigned y=0, n=0;y<word->height;++y)
        for (unsigned x=0;x<word->width;++x,++n) {
            const unsigned k=(word->mask[n/2]>>(n&1?0:4))&15U;
            if (!k) continue;
            uint16_t *out=p+(top+y)*stride+left+x;
            if (k==15U) { *out=paint; continue; }
            const unsigned d=*out,m=15U-k;
            const unsigned red=((d>>11)*m+r*k+7)/15;
            const unsigned green=(((d>>5)&63U)*m+g*k+7)/15;
            const unsigned blue=((d&31U)*m+b*k+7)/15;
            *out=(uint16_t)((red<<11)|(green<<5)|blue);
        }
}

static void card(uint16_t *p,unsigned stride,int x,int y,int w,int h,uint16_t paint)
{
    static const uint8_t inset[]={7,4,3,2,1,1,0,0};
    rect(p,stride,x,y+8,w,h-16,paint);
    for(int row=0;row<8;++row) {
        int dx=inset[row];
        rect(p,stride,x+dx,y+row,w-2*dx,1,paint);
        rect(p,stride,x+dx,y+h-row-1,w-2*dx,1,paint);
    }
}

static void regular(uint16_t *p,unsigned stride,const squad_sim_t *sim)
{
    const uint16_t ink=0x224c,paper=0xffde,sea=0x2432;
    card(p,stride,16,22,448,61,0x8dd7);
    card(p,stride,16,19,448,61,paper);
    rect(p,stride,28,32,3,35,0x368f);
    label(p,stride,110,39,&label_academy,ink);
    const label_t *mode=sim->phase==SQUAD_ADVANCE?&label_advance:sim->phase==SQUAD_DEPLOY?
        &label_deploy:sim->camera.chase>.5f?&label_chase:&label_fight;
    label(p,stride,73,64,mode,0x4b51);
    for (unsigned i=0;i<4;++i) {
        const int x=283+42*(int)i;
        card(p,stride,x,34,35,29,sim->wave==i+1U?sea:0xe73b);
        label(p,stride,x+17,48,waves[i],sim->wave==i+1U?paper:0x5371);
    }
    if(sim->phase==SQUAD_FIGHT && sim->wave==4) {
        const squad_actor_t *boss=&sim->enemies[0];
        card(p,stride,63,100,354,36,0xf75c);
        label(p,stride,113,117,&label_boss,ink);
        rect(p,stride,163,115,238,5,0xcd77);
        if (boss->max_hp) rect(p,stride,163,115,238*(int)boss->hp/boss->max_hp,5,0xd36e);
    }
    for (unsigned i=0;i<SQUAD_ALLIES;++i) {
        const int x=18+112*(int)i;
        const squad_actor_t *a=&sim->allies[i];
        const bool active=sim->selected==i;
        card(p,stride,x,758,106,75,0x84d2);
        card(p,stride,x,755,106,75,active?0xd739:paper);
        rect(p,stride,x+10,764,3,24,role_color[i]);
        label(p,stride,x+54,778,names[i],ink);
        label(p,stride,x+54,799,roman[i],0x4b70);
        rect(p,stride,x+13,815,80,4,0xc617);
        if (a->max_hp) rect(p,stride,x+13,815,80*(int)a->hp/a->max_hp,4,active?0x2cf1:0x65b1);
    }
}

static void result(uint16_t *p,unsigned stride,const squad_sim_t *sim)
{
    card(p,stride,52,107,376,113,0x84d2);
    card(p,stride,52,104,376,113,0xffde);
    label(p,stride,240,147,sim->phase==SQUAD_VICTORY?&label_victory:&label_defeat,0x224c);
    label(p,stride,240,193,&label_complete,0x4511);
    rect(p,stride,74,191,61,2,0x87b9);
    rect(p,stride,345,191,60,2,0x87b9);
    for (unsigned i=0;i<SQUAD_ALLIES;++i) {
        const int x=18+112*(int)i;
        card(p,stride,x,650,106,66,0xffde);
        label(p,stride,x+53,671,names[i],0x224c);
        label(p,stride,x+53,695,roman[i],0x4b70);
        rect(p,stride,x+35,706,36,2,role_color[i]);
    }
}

void squad_hud(uint16_t *p,unsigned stride,const squad_sim_t *sim)
{
    if (sim->phase==SQUAD_VICTORY || sim->phase==SQUAD_DEFEAT)
        result(p,stride,sim);
    else
        regular(p,stride,sim);
    fade_to_black(p,stride,sim->fade);
}
