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
        .gauges={28,454,424,34}, .footer_y=778,
        .gauge_x={101,240,379}
    },{
        .clock_x=211, .clock_y=153, .clock_r=141,
        .aperture={174,195,75,48}, .mechanism={10,27,60,72},
        .gauges={423,143,400,34}, .title_x=623, .title_y=67, .footer_y=420,
        .gauge_x={478,620,752}
    }
};

static const hub_button_t buttons[2][STEAM_BUTTONS] = {
    {
        {24,516,92,54,HUB_PREV,"上一首"},{125,516,230,54,HUB_PLAY,"播放暂停"},{364,516,92,54,HUB_NEXT,"下一首"},
        {24,583,101,56,HUB_FILES,"文件管理"},{134,583,101,56,HUB_NOTES,"记事本"},
        {244,583,101,56,HUB_CALC,"计算器"},{354,583,102,56,HUB_MUSIC,"音乐空间"},
        {24,654,234,58,HUB_SETTINGS,"副屏设置"},{270,654,186,58,HUB_RETURN,"返回投屏"}
    },{
        {421,243,91,52,HUB_PREV,"上一首"},{520,243,202,52,HUB_PLAY,"播放暂停"},{730,243,100,52,HUB_NEXT,"下一首"},
        {421,313,96,62,HUB_FILES,"文件管理"},{525,313,95,62,HUB_NOTES,"记事本"},
        {628,313,96,62,HUB_CALC,"计算器"},{732,313,98,62,HUB_MUSIC,"音乐空间"},
        {30,313,194,62,HUB_SETTINGS,"副屏设置"},{236,313,167,62,HUB_RETURN,"返回投屏"}
    }
};

static const hub_rect_t modals[2] = {{33,166,414,525},{144,41,566,398}};
static const hub_rect_t mutes[2] = {{76,613,328,51},{249,365,356,48}};
static const hub_rect_t sliders[2][2] = {
    {{120,268,95,268},{264,268,95,268}}, {{290,125,90,192},{474,125,90,192}}
};

const steam_layout_t *steam_layout(const hub_ui_t *s){return &layouts[s->rotation & 1];}
const hub_button_t *steam_home_buttons(const hub_ui_t *s){return buttons[s->rotation & 1];}
hub_rect_t steam_mute_rect(const hub_ui_t *s){return mutes[s->rotation & 1];}
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r){*r=modals[s->rotation & 1];}
void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r){*r=sliders[s->rotation & 1][volume?0:1];}

hub_rect_t steam_close_rect(const hub_ui_t *s)
{
    hub_rect_t p=modals[s->rotation & 1];
    return (hub_rect_t){p.x+p.w-67,p.y+15,41,41};
}

int steam_settings_options(const hub_ui_t *s,hub_button_t out[2])
{
    bool land=(s->rotation&1)!=0;
    int n=0;
#if HUB_THEME_BUNDLE
    out[n++]=land?(hub_button_t){172,204,62,36,HUB_THEME_SWITCH,"ENDFIELD"}:
                   (hub_button_t){102,580,128,26,HUB_THEME_SWITCH,"ENDFIELD"};
#endif
    out[n++]=land?(hub_button_t){621,204,62,36,HUB_ORB_TOGGLE,s->orb_hidden?"ORB OFF":"ORB ON"}:
                   (hub_button_t){250,580,128,26,HUB_ORB_TOGGLE,s->orb_hidden?"ORB OFF":"ORB ON"};
    return n;
}

int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    if(s->settings){
        hub_rect_t close=steam_close_rect(s), mute=steam_mute_rect(s);
        out[0]=(hub_button_t){close.x,close.y,close.w,close.h,HUB_SETTINGS_CLOSE,"关闭"};
        out[1]=(hub_button_t){mute.x,mute.y,mute.w,mute.h,HUB_MUTE,"静音切换"};
        return 2+steam_settings_options(s,out+2);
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
