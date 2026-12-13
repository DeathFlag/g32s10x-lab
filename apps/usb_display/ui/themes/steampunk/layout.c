#define HUB_THEME_PROVIDER steampunk_
#include "ui/hub_theme.h"
#include "layout.h"
#include "materials.h"
#include <string.h>

/* Coordinates stay in the viewer's orientation. The HUB canvas maps both
 * directions of each layout to the native 480 x 854 framebuffer. */
static const steam_layout_t layouts[2] = {
    {
        .clock_x=240, .clock_y=237, .clock_r=191,
        .aperture={190,299,101,63}, .mechanism={13,34,63,75},
        .gauges={28,454,424,34}, .footer_y=HUB_THEME_BUNDLE?744:778,
        .gauge_x={101,240,379}
    },{
        .clock_x=211, .clock_y=153, .clock_r=141,
        .aperture={174,195,75,48}, .mechanism={10,27,60,72},
        .gauges={423,HUB_THEME_BUNDLE?125:158,400,34}, .title_x=623, .title_y=54, .footer_y=420,
        .gauge_x={478,620,752}
    }
};

static const hub_button_t buttons[2][STEAM_BUTTONS] = {
    {
        {24,516,92,54,HUB_PREV,"上一首"},{125,516,230,54,HUB_PLAY,"播放暂停"},{364,516,92,54,HUB_NEXT,"下一首"},
        {24,583,101,56,HUB_FILES,"文件管理"},{134,583,101,56,HUB_NOTES,"记事本"},
        {244,583,101,56,HUB_CALC,"计算器"},{354,583,102,56,HUB_MUSIC,"音乐空间"},
        {24,654,234,58,HUB_SETTINGS,"副屏设置"},{270,654,186,58,HUB_RETURN,"返回投屏"},
#if HUB_THEME_BUNDLE
        {112,772,256,56,HUB_THEME_SWITCH,"ENDFIELD"}
#endif
    },{
        {421,243,91,52,HUB_PREV,"上一首"},{520,243,202,52,HUB_PLAY,"播放暂停"},{730,243,100,52,HUB_NEXT,"下一首"},
        {421,313,96,62,HUB_FILES,"文件管理"},{525,313,95,62,HUB_NOTES,"记事本"},
        {628,313,96,62,HUB_CALC,"计算器"},{732,313,98,62,HUB_MUSIC,"音乐空间"},
        {30,313,194,62,HUB_SETTINGS,"副屏设置"},{236,313,167,62,HUB_RETURN,"返回投屏"},
#if HUB_THEME_BUNDLE
        {506,172,234,54,HUB_THEME_SWITCH,"ENDFIELD"}
#endif
    }
};

/* Both settings rows have a full-height hit area. A single-theme
 * regulator closes up around the same scale and switches. */
#if HUB_THEME_BUNDLE
static const hub_rect_t modals[2] = {{33,150,414,554},{144,12,566,456}};
#else
static const hub_rect_t modals[2] = {{33,182,414,490},{144,44,566,392}};
#endif

const steam_layout_t *steam_layout(const hub_ui_t *s){return &layouts[s->rotation & 1];}
const hub_button_t *steam_home_buttons(const hub_ui_t *s){return buttons[s->rotation & 1];}
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r){*r=modals[s->rotation & 1];}

void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r)
{
    bool land=s->rotation&1;
    int y=modals[land].y+85+64*HUB_THEME_BUNDLE;
    *r=land?(hub_rect_t){volume?287:473,y,94,172}:(hub_rect_t){volume?120:265,y,95,268};
}

hub_rect_t steam_close_rect(const hub_ui_t *s)
{
    hub_rect_t p=modals[s->rotation & 1];
    return (hub_rect_t){p.x+p.w-75,p.y+16,48,48};
}

hub_rect_t steam_segment(const hub_ui_t *s,bool current)
{
    hub_rect_t p=modals[s->rotation & 1];
    return (hub_rect_t){p.x+p.w/2+(current?-179:3),p.y+79,176,52};
}

hub_rect_t steam_mute_rect(const hub_ui_t *s)
{
    hub_rect_t p=modals[s->rotation & 1];
    return (hub_rect_t){p.x+p.w/2-179,p.y+p.h-78,175,54};
}

int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    if(s->settings){
        hub_rect_t close=steam_close_rect(s),mute=steam_mute_rect(s);
        out[0]=(hub_button_t){close.x,close.y,close.w,close.h,HUB_SETTINGS_CLOSE,"关闭"};
        out[1]=(hub_button_t){mute.x,mute.y,mute.w,mute.h,HUB_MUTE,"静音"};
        out[2]=(hub_button_t){mute.x+183,mute.y,mute.w,mute.h,HUB_ORB_TOGGLE,"浮球"};
#if HUB_THEME_BUNDLE
        hub_rect_t b=steam_segment(s,false);
        out[3]=(hub_button_t){b.x,b.y,b.w,b.h,HUB_THEME_SWITCH,"ENDFIELD"};
#endif
        return 3+HUB_THEME_BUNDLE;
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

void steam_chinese(hub_canvas_t *c,int cx,int cy,const char *label,uint32_t color)
{
    /* Use the SDK's 22 px masters as coverage masks. Center the 20 px
     * resampling grid on the button and integrate neighboring source pixels. */
    int width=(int)(strlen(label)/3)*20;
    int left=cx-width/2, top=cy-10;
    if(left>=c->x1||left+width<=c->x0||top>=c->y1||top+20<=c->y0)return;
    const hub_ui_t glyph_ui={.panel_w=22,.panel_h=22,.brightness=100};
    uint16_t mask[22*22];
    hub_canvas_t glyph={&glyph_ui,mask,22,22,0,0,22,22,256};
    uint16_t ink=hub_color(c->s,color);
    steam_map_t map=steam_map(c);
    while(*label){
        char character[]={label[0],label[1],label[2],0};
        label+=3;
        if(left<c->x1&&left+20>c->x0){
            memset(mask,0,sizeof(mask));
            hub_chinese(&glyph,0,0,character,0xffffff);
            for(int y=hub_clampi(c->y0-top,0,20);y<20&&top+y<c->y1;y++){
                /* The 22:20 source footprint spans at most two samples, since
                 * the 11/10 boundaries align at both ends of each decade. */
                int sy=y*22/20, fy=y%10;
                for(int x=hub_clampi(c->x0-left,0,20);x<20&&left+x<c->x1;x++){
                    int sx=x*22/20, fx=x%10, i=sy*22+sx;
                    unsigned a=(unsigned)((mask[i]!=0)*(10-fx)*(10-fy)+
                        (mask[i+1]!=0)*(1+fx)*(10-fy)+(mask[i+22]!=0)*(10-fx)*(1+fy)+
                        (mask[i+23]!=0)*(1+fx)*(1+fy));
                    if(a)steam_put(c,&map,left+x,top+y,ink,(a*256U+60U)/121U);
                }
            }
        }
        left+=20;
    }
}
