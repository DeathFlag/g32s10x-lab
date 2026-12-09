#include "ui/hub_theme.h"
#include "layout.h"
#include <string.h>

/* Logical layouts are chosen by orientation parity. The common canvas maps
 * them to native coordinates for both directions of each orientation. */
static const steam_layout_t layout[2]={
    {
        .clock_x=240,.clock_y=253,.clock_r=162,
        .mechanism={28,557,424,96},.gauges={28,422,424,126},
        .title_x=33,.title_y=29,.footer_y=824,
        .gear_x={104,153,342,377},.gear_y=610,.balance_x=239,.tube_x={56,423},
        .gauge_x={98,240,382},.gauge_y=478
    },{
        .clock_x=210,.clock_y=227,.clock_r=141,
        .mechanism={377,100,447,99},.gauges={377,208,447,106},
        .title_x=382,.title_y=28,.footer_y=445,
        .gear_x={462,511,692,727},.gear_y=154,.balance_x=595,.tube_x={408,793},
        .gauge_x={455,600,746},.gauge_y=251
    }
};

static const hub_button_t buttons[2][STEAM_BUTTONS]={
    {
        {28,665,93,44,HUB_PREV,"PREV"},{130,665,220,44,HUB_PLAY,"PLAY / PAUSE"},{359,665,93,44,HUB_NEXT,"NEXT"},
        {28,718,99,42,HUB_FILES,"FILES"},{136,718,99,42,HUB_NOTES,"NOTES"},
        {245,718,99,42,HUB_CALC,"CALC"},{353,718,99,42,HUB_CUSTOM,"MUSIC"},
        {28,769,234,42,HUB_SETTINGS,"REGULATOR"},{271,769,181,42,HUB_RETURN,"DISPLAY"}
    },{
        {377,324,99,47,HUB_PREV,"PREV"},{485,324,228,47,HUB_PLAY,"PLAY / PAUSE"},{722,324,102,47,HUB_NEXT,"NEXT"},
        {377,381,103,46,HUB_FILES,"FILES"},{489,381,102,46,HUB_NOTES,"NOTES"},
        {600,381,103,46,HUB_CALC,"CALC"},{712,381,112,46,HUB_CUSTOM,"MUSIC"},
        {29,381,178,46,HUB_SETTINGS,"REGULATOR"},{216,381,152,46,HUB_RETURN,"DISPLAY"}
    }
};

static const hub_rect_t modals[2]={{32,170,416,476},{144,51,566,378}};
static const hub_rect_t mutes[2]={{66,570,348,50},{215,347,424,50}};
static const hub_rect_t sliders[2][2]={
    {{125,290,78,237},{277,290,78,237}},{{299,154,78,150},{477,154,78,150}}
};

const steam_layout_t *steam_layout(const hub_ui_t *s){return &layout[s->rotation&1];}
const hub_button_t *steam_home_buttons(const hub_ui_t *s){return buttons[s->rotation&1];}
hub_rect_t steam_mute_rect(const hub_ui_t *s){return mutes[s->rotation&1];}
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r){*r=modals[s->rotation&1];}
void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r){*r=sliders[s->rotation&1][volume?0:1];}

int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    if(s->settings){
        hub_rect_t p=modals[s->rotation&1],m=steam_mute_rect(s);
        out[0]=(hub_button_t){p.x+p.w-65,p.y+12,48,48,HUB_SETTINGS_CLOSE,"CLOSE"};
        out[1]=(hub_button_t){m.x,m.y,m.w,m.h,HUB_MUTE,"MUTE"};
        return 2;
    }
    memcpy(out,steam_home_buttons(s),sizeof(buttons[0]));
    return STEAM_BUTTONS;
}

bool steam_clip(hub_canvas_t *c,hub_rect_t r)
{
    if(c->x0<r.x)c->x0=r.x;
    if(c->y0<r.y)c->y0=r.y;
    if(c->x1>r.x+r.w)c->x1=r.x+r.w;
    if(c->y1>r.y+r.h)c->y1=r.y+r.h;
    return c->x0<c->x1&&c->y0<c->y1;
}

void steam_label(hub_canvas_t *c,int x,int y,const char *text,int scale,uint32_t color)
{
    hub_text(c,x-(int)strlen(text)*4*scale,y-8*scale,text,scale,color);
}

/* Cap-height grid of 14 units. Each point packs x and y into one byte.
 * PEN_UP starts a new stroke. SERIFS also selects the narrower cut. */
enum { PEN_UP=0xff, SERIFS=0xfe };
#define POINT(x,y) ((x)*16+(y))
static const uint8_t letter_a[]={
    POINT(1,14),POINT(5,0),POINT(6,0),POINT(10,14),PEN_UP,POINT(3,9),POINT(8,9),
    SERIFS,POINT(0,14),POINT(3,14),PEN_UP,POINT(8,14),POINT(11,14)
};
static const uint8_t letter_e[]={
    POINT(9,0),POINT(1,0),POINT(1,14),POINT(9,14),PEN_UP,POINT(1,7),POINT(7,7),
    SERIFS,POINT(9,0),POINT(9,2),PEN_UP,POINT(7,6),POINT(7,8),PEN_UP,POINT(9,12),POINT(9,14)
};
static const uint8_t letter_g[]={
    POINT(11,3),POINT(9,1),POINT(7,0),POINT(4,0),POINT(2,1),POINT(1,3),POINT(0,5),POINT(0,9),
    POINT(1,11),POINT(2,13),POINT(4,14),POINT(8,14),POINT(10,13),POINT(11,11),POINT(11,8),POINT(7,8),
    SERIFS,POINT(11,2),POINT(11,4)
};
static const uint8_t letter_h[]={
    POINT(1,0),POINT(1,14),PEN_UP,POINT(10,0),POINT(10,14),PEN_UP,POINT(1,7),POINT(10,7),
    SERIFS,POINT(0,0),POINT(3,0),PEN_UP,POINT(8,0),POINT(11,0),
    PEN_UP,POINT(0,14),POINT(3,14),PEN_UP,POINT(8,14),POINT(11,14)
};
static const uint8_t letter_l[]={
    POINT(1,0),POINT(1,14),POINT(9,14),
    SERIFS,POINT(0,0),POINT(3,0),PEN_UP,POINT(9,12),POINT(9,14)
};
static const uint8_t letter_o[]={
    POINT(4,0),POINT(7,0),POINT(9,1),POINT(10,3),POINT(11,5),POINT(11,9),
    POINT(10,11),POINT(9,13),POINT(7,14),POINT(4,14),POINT(2,13),POINT(1,11),
    POINT(0,9),POINT(0,5),POINT(1,3),POINT(2,1),POINT(4,0)
};
static const uint8_t letter_r[]={
    POINT(1,14),POINT(1,0),POINT(6,0),POINT(8,1),POINT(9,3),POINT(9,4),POINT(8,6),POINT(6,7),POINT(1,7),
    PEN_UP,POINT(5,7),POINT(10,14),
    SERIFS,POINT(0,0),POINT(2,0),PEN_UP,POINT(0,14),POINT(3,14),PEN_UP,POINT(8,14),POINT(11,14)
};
static const uint8_t letter_t[]={
    POINT(0,0),POINT(12,0),PEN_UP,POINT(6,0),POINT(6,14),
    SERIFS,POINT(0,0),POINT(0,2),PEN_UP,POINT(12,0),POINT(12,2),PEN_UP,POINT(4,14),POINT(8,14)
};
static const uint8_t letter_u[]={
    POINT(1,0),POINT(1,9),POINT(2,12),POINT(4,14),POINT(7,14),POINT(9,12),POINT(10,9),POINT(10,0),
    SERIFS,POINT(0,0),POINT(3,0),PEN_UP,POINT(8,0),POINT(11,0)
};
#undef POINT

enum { LETTER_A, LETTER_E, LETTER_G, LETTER_H, LETTER_L, LETTER_O, LETTER_R, LETTER_T, LETTER_U };
static const struct {
    const uint8_t *path;
    uint8_t count,width;
} title_glyphs[]={
    [LETTER_A]={letter_a,sizeof(letter_a),11}, [LETTER_E]={letter_e,sizeof(letter_e),9},
    [LETTER_G]={letter_g,sizeof(letter_g),11}, [LETTER_H]={letter_h,sizeof(letter_h),11},
    [LETTER_L]={letter_l,sizeof(letter_l),9},  [LETTER_O]={letter_o,sizeof(letter_o),11},
    [LETTER_R]={letter_r,sizeof(letter_r),11}, [LETTER_T]={letter_t,sizeof(letter_t),12},
    [LETTER_U]={letter_u,sizeof(letter_u),11}
};
static const uint8_t aether[]={LETTER_A,LETTER_E,LETTER_T,LETTER_H,LETTER_E,LETTER_R};
static const uint8_t regulator[]={LETTER_R,LETTER_E,LETTER_G,LETTER_U,LETTER_L,LETTER_A,LETTER_T,LETTER_O,LETTER_R};

static void title_strokes(hub_canvas_t c,int x,int y,const uint8_t *letters,unsigned count,
                          int height,unsigned weight,uint32_t color)
{
    if(c.x0>=c.x1||c.y0>=c.y1)return;
    const int tracking=height/7+1;
    for(unsigned i=0;i<count;i++){
        unsigned glyph=letters[i],width=weight;
        int last_x=0,last_y=0;
        bool pen_down=false;
        for(unsigned j=0;j<title_glyphs[glyph].count;j++){
            unsigned point=title_glyphs[glyph].path[j];
            if(point==SERIFS)width=weight*3U/4U;
            if(point==SERIFS||point==PEN_UP){
                pen_down=false;
                continue;
            }
            int px=x+((int)(point>>4)*height+7)/14;
            int py=y+((int)(point&15U)*height+7)/14;
            if(pen_down)hub_line_aa(&c,last_x,last_y,px,py,width,color);
            last_x=px;
            last_y=py;
            pen_down=true;
        }
        x+=(title_glyphs[glyph].width*height+7)/14+tracking;
    }
}

void steam_title(hub_canvas_t *c,int x,int y,bool settings)
{
    const uint8_t *letters=settings?regulator:aether;
    unsigned count=settings?sizeof(regulator):sizeof(aether);
    int height=settings?21:28;
    unsigned weight=settings?480U:620U;
    title_strokes(*c,x+1,y+1,letters,count,height,weight,0x100d09);

    int highlight=y+height/3;
    hub_canvas_t face=*c;
    if(face.y1>highlight)face.y1=highlight;
    title_strokes(face,x,y,letters,count,height,weight,0xeed0a0);
    face=*c;
    if(face.y0<highlight)face.y0=highlight;
    title_strokes(face,x,y,letters,count,height,weight,0xe1bd86);
}

void steam_screw(hub_canvas_t *c,int x,int y)
{
    hub_disk_aa(c,x+1,y+1,6*256,0x0a0b0a);
    hub_disk_aa(c,x,y,6*256,0x6f5438);
    hub_ring_aa(c,x,y,6*256,256,0xc49962);
    hub_line_aa(c,x-3,y+2,x+3,y-2,360,0x2e2117);
    hub_pixel(c,x-2,y-3,0xf3d39a);
}
