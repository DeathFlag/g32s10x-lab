/* AETHER 4.0. The RX owner is the sole writer of the material cache and
 * the three retained scanout slots. The full-brightness chassis is immutable
 * between rotations, including while the regulator is open. */
#define HUB_THEME_PROVIDER steampunk_
#include "ui/hub_theme.h"
#include "backdrop.h"
#include "ui/core/hub_render.h"
#include "chronometer.h"
#include "mechanisms.h"
#include "materials.h"
#include "type.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef __riscv
#include "im_shell.h"
#include "im_time.h"
#endif

enum { GOLD=0xead09f, AMBER=0xeaba71, MUTED=0xb7a98a, GREEN=0x9bc8ac };
#if HUB_THEME_BUNDLE
#include "hub_theme_ball.h"
const hub_theme_info_t hub_theme={"steampunk",HUB_STEAMPUNK_VERSION,0x141b19,360,false,false,true,true};
#else
const hub_theme_info_t hub_theme={HUB_THEME_ID,HUB_THEME_VERSION,0x141b19,360,false,false,true,true};
#endif

static unsigned background_bytes;
static int cached_rotation=-1;
static unsigned background_generation,retained_frames;
#ifdef __riscv
static unsigned background_us,background_max_us;
#endif
static steam_motion_t motion;
static bool live_motion;
static struct {
    hub_ui_t ui;
    steam_motion_t motion;
    uint32_t time;
    bool valid;
    uint8_t key_pressed;
    bool key_muted,key_orb_hidden;
} regulator;

bool hub_theme_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{(void)s;(void)small;(void)out;return false;}

void hub_theme_start(void)
{
    motion=(steam_motion_t){0};
    cached_rotation=-1;
    regulator.valid=live_motion=false;
    background_generation=background_bytes=retained_frames=0;
#ifdef __riscv
    background_us=background_max_us=0;
#endif
}

#if HUB_THEME_BUNDLE
void hub_theme_stop(void)
{
    cached_rotation=-1;
    regulator.valid=live_motion=false;
}

const hub_theme_ops_t steampunk_ops={
    .info=&hub_theme,.settings_rect=hub_theme_settings_rect,.slider_rect=hub_theme_slider_rect,
    .buttons=hub_theme_buttons,.render=hub_theme_render,.render_retained=hub_theme_render_retained,
    .frame_period=hub_theme_frame_period,.prepare_glass=hub_theme_prepare_glass,.ball_color=hub_theme_ball_color,
    .start=hub_theme_start,.stop=hub_theme_stop,.is_opaque=hub_theme_is_opaque,
    .can_skip_idle=hub_theme_can_skip_idle,.has_live_motion=hub_theme_has_live_motion,
    .print_status=hub_theme_print_status,
};
#endif

unsigned hub_theme_frame_period(const hub_ui_t *s,uint32_t now)
{
    live_motion=!s->music&&hub_ui_amount(s,now)>0&&hub_ui_settings_amount(s,now)<256;
    return live_motion?18U:0;
}

bool hub_theme_has_live_motion(void){return live_motion;}
bool hub_theme_can_skip_idle(void){return !live_motion;}
bool hub_theme_is_opaque(void){return true;}

void hub_theme_print_status(void)
{
#ifdef __riscv
    im_shell_printf("AETHER incremental=%u motion=%u background_builds=%u background_us=%u background_max_us=%u background_B=%u\r\n",
                    retained_frames,live_motion,background_generation,background_us,background_max_us,background_bytes);
#endif
}

static hub_rect_t button_rect(hub_button_t b)
{
    return (hub_rect_t){b.x,b.y,b.w,b.h};
}

static void key(hub_canvas_t *c,hub_button_t b,bool pressed)
{
    steam_finish_t finish=b.action==HUB_THEME_SWITCH?STEAM_GILT:STEAM_OBSIDIAN;
    steam_plate(c,button_rect(b),13,pressed?STEAM_DEPRESSED:finish);
    int center=b.x+b.w/2,y=b.y+b.h/2+(pressed?1:0);
#if HUB_THEME_BUNDLE
    if(b.action==HUB_THEME_SWITCH){
        uint32_t ink=pressed?GOLD:0x261c15;
        steam_chinese(c,center-61,y,"切换主题",ink);
        hub_line(c,center-9,y-10,center-9,y+10,0x835634);
        steam_engrave(c,center+51,y,b.label,15,1,0,ink);
        return;
    }
#endif
    steam_chinese(c,center+1,y+1,b.label,0x18110b);
    steam_chinese(c,center,y,b.label,pressed?0xffdf9d:0xe4c99b);
}

static void paint_background(hub_canvas_t *canvas)
{
    hub_canvas_t c=*canvas;
    const hub_ui_t *s=c.s;
    int w=c.w,h=c.h;
    hub_rect(&c,0,0,w,h,0x11120f);
    steam_plate(&c,(hub_rect_t){1,1,w-2,h-2},16,STEAM_CASE);
    steam_screw(&c,17,17,6,8000U,true);
    steam_screw(&c,w-18,17,6,10500U,false);
    steam_screw(&c,17,h-18,6,4600U,false);
    steam_screw(&c,w-18,h-18,6,7800U,true);
    const steam_layout_t *l=steam_layout(s);
    if(s->rotation&1){
        steam_engrave(&c,l->title_x,l->title_y,"AETHER",32,8,0,0xcdb587);
        steam_engrave(&c,l->title_x,l->title_y+44,"PRECISION CHRONOMETER",14,2,0,0xbba582);
        hub_line(&c,439,l->title_y+61,805,l->title_y+61,0x665134);
    }
    steam_clock_face(&c);
    steam_mechanisms_face(&c);
    steam_gauges_face(&c);
    /* Recessed status rail with short inlaid end stops. */
    int y=l->footer_y;
    hub_round_rect(&c,(hub_rect_t){24,y-18,w-48,37},11,0x101916,0x735536,1);
    hub_line(&c,38,y-16,w-38,y-16,0x312719);
    hub_line(&c,38,y+16,w-38,y+16,0x473522);
#if HUB_THEME_BUNDLE
    int cy=(s->rotation&1)?199:800;
    int cx=(s->rotation&1)?623:240;
    for(int sign=-1;sign<=1;sign+=2){
        hub_line(&c,cx+sign*137,cy,cx+sign*181,cy,0x8c6b45);
        hub_disk_aa(&c,cx+sign*181,cy,630,0xce9c5b);
    }
#endif
    const hub_button_t *buttons=steam_home_buttons(s);
    for(unsigned i=0;i<STEAM_BUTTONS;i++)key(&c,buttons[i],false);
}

static bool prepare_background(hub_canvas_t *c)
{
    if(cached_rotation==c->s->rotation)return false;
#ifdef __riscv
    uint64_t start=sys_time_get_us();
#endif
    /* The RX owner has given us a writable scanout slot. Build into it and
     * keep a lossless copy so startup needs no fourth uncompressed frame. */
    paint_background(c);
    background_bytes=steam_backdrop_save(c->p);
    cached_rotation=background_bytes?c->s->rotation:-1;
    background_generation++;
#ifdef __riscv
    background_us=(unsigned)(sys_time_get_us()-start);
    if(background_us>background_max_us)background_max_us=background_us;
#endif
    return true;
}

static hub_rect_t native_clip(const hub_canvas_t *c)
{
    int ax,ay,bx,by;
    hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);
    hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    return (hub_rect_t){ax<bx?ax:bx,ay<by?ay:by,abs(bx-ax)+1,abs(by-ay)+1};
}

static void paint_reveal(hub_canvas_t *c)
{
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    if(cached_rotation==c->s->rotation)steam_backdrop_copy(c,native_clip(c));
    else paint_background(c);  /* Rotation partway through a reveal. */
}

static void lamp(hub_canvas_t *c,int x,int y,bool on,uint32_t color)
{
    hub_disk_aa(c,x+1,y+1,6*256,0x131714);
    hub_ring_aa(c,x,y,5*256,256,0x9a8050);
    hub_disk_aa(c,x,y,3*256,on?color:0x35423b);
    if(on)hub_pixel(c,x-1,y-1,0xf3eccc);
}

static uint16_t button_feedback(const hub_ui_t *s)
{
    uint16_t mask=0;
    const hub_button_t *buttons=steam_home_buttons(s);
    for(unsigned i=0;i<STEAM_BUTTONS;i++)
        if(s->pressed==buttons[i].action)mask|=(uint16_t)(1U<<i);
    return mask;
}

static void draw_keys(hub_canvas_t *c,uint16_t feedback)
{
    const hub_button_t *buttons=steam_home_buttons(c->s);
    for(unsigned i=0;i<STEAM_BUTTONS;i++)
        if(feedback&(1U<<i))key(c,buttons[i],true);
}

static hub_rect_t status_rect(const hub_canvas_t *c,const steam_layout_t *l)
{
    return (hub_rect_t){20,l->footer_y-11,c->w-40,23};
}

static uint32_t status_value(const hub_ui_t *s,uint32_t now)
{
    uint32_t key=(s->host_alive?1U:0U)|(s->video_valid?2U:0U)|(s->stream_alive?4U:0U);
    if(s->clock_valid)key|=1U<<30;
    if(s->flash>=HUB_VOL_DOWN&&s->flash<=HUB_CUSTOM&&(uint32_t)(now-s->flash_ms)<900U){
        if(s->flash==HUB_NOTES&&!s->bridge_live&&s->host_result==1)return key|24U;
        return key|(s->host_result==1?8U:16U);
    }
    if(s->spectrum_active){
        key|=32U;
        for(unsigned i=0;i<8;i++){
            unsigned band=i*(HUB_SPECTRUM_BANDS/8);
            unsigned sum=s->spectrum[band]+s->spectrum[band+1]+s->spectrum[band+2]+s->spectrum[band+3];
            key|=(sum/172U)<<(6U+i*3U);
        }
    }
    return key;
}

static void status_rail(hub_canvas_t *c,uint32_t key)
{
    int y=steam_layout(c->s)->footer_y,right=c->w-50;
    lamp(c,43,y,key&1U,GREEN);
    steam_engrave(c,91,y,key&1U?"PC LINK":"LOCAL",13,1,0,MUTED);
    lamp(c,right,y,key&2U,key&4U?AMBER:GREEN);
    steam_engrave(c,right-51,y,key&4U?"USB LIVE":"STANDBY",13,1,0,MUTED);
    if(key&24U){
        steam_engrave(c,c->w/2,y,(key&24U)==24U?"OS MAPPING":key&8U?"REQUEST SENT":"USB UNAVAILABLE",10,1,0,AMBER);
    }else if(!(key&32U)){
        steam_engrave(c,c->w/2,y,(key&(1U<<30))?"CLOCK SYNC":"UPTIME",13,2,0,0xe2c28b);
    }else{
        int left=c->w/2-33;
        for(unsigned i=0;i<8;i++){
            int height=1+(int)((key>>(6U+i*3U))&7U);
            hub_rect(c,left+(int)i*9,y-height,4,height*2,i<4?0x95b797:0xd7a455);
        }
    }
}

static void home_movement(hub_canvas_t *c,uint32_t now,const steam_motion_t *state)
{
    steam_mechanisms_draw(c,state);
    steam_clock_hands(c,now);
    for(unsigned i=0;i<STEAM_GAUGES;i++)steam_gauge_draw(c,i,steam_gauge_value(c->s,state,i));
    status_rail(c,status_value(c->s,now));
}

typedef struct {
    uint16_t band[STEAM_TILE_ROWS];
} steam_damage_t;

static void mark_tiles(steam_damage_t *damage,int band,int x0,int x1)
{
    x0=hub_clampi(x0,0,479)/STEAM_TILE_W;
    x1=hub_clampi(x1,0,479)/STEAM_TILE_W;
    damage->band[band]|=(uint16_t)((1U<<(x1+1))-(1U<<x0));
}

static void mark_rect(steam_damage_t *damage,hub_canvas_t c,hub_rect_t rect)
{
    if(!steam_clip(&c,rect))return;
    hub_rect_t native=native_clip(&c);
    int bottom=(native.y+native.h-1)/STEAM_TILE_H;
    for(int band=native.y/STEAM_TILE_H;band<=bottom;band++)
        mark_tiles(damage,band,native.x,native.x+native.w-1);
}

static void mark_hand(steam_damage_t *damage,const hub_ui_t *s,hub_point_q8_t a,hub_point_q8_t b)
{
    int x0,y0,x1,y1;
    hub_ui_to_panel(s,(a.x+128)/256,(a.y+128)/256,&x0,&y0);
    hub_ui_to_panel(s,(b.x+128)/256,(b.y+128)/256,&x1,&y1);
    if(y0>y1){
        int swap=y0;y0=y1;y1=swap;
        swap=x0;x0=x1;x1=swap;
    }
    /* Include the widest pomme eye, tail, and both offsets of the shadow.
     * Follow the hand through the tile rows, avoiding the empty corners of
     * its axis-aligned rectangle on diagonals. */
    enum { MARGIN=12 };
    int rise=y1-y0,run=x1-x0;
    int top=hub_clampi(y0-MARGIN,0,853)/STEAM_TILE_H;
    int bottom=hub_clampi(y1+MARGIN,0,853)/STEAM_TILE_H;
    for(int band=top;band<=bottom;band++){
        int left=x0,right=x1;
        if(rise){
            left=x0+hub_clampi(band*STEAM_TILE_H-MARGIN-y0,0,rise)*run/rise;
            right=x0+hub_clampi((band+1)*STEAM_TILE_H-1+MARGIN-y0,0,rise)*run/rise;
        }
        mark_tiles(damage,band,(left<right?left:right)-MARGIN,(left>right?left:right)+MARGIN);
    }
}

static void mark_dial(steam_damage_t *damage,hub_canvas_t c,const uint16_t turns[3])
{
    hub_point_q8_t paths[3][2];
    steam_clock_paths(c.s,turns,paths);
    for(unsigned i=0;i<3;i++)mark_hand(damage,c.s,paths[i][0],paths[i][1]);
    const steam_layout_t *l=steam_layout(c.s);
    mark_rect(damage,c,(hub_rect_t){l->clock_x-30,l->clock_y+l->clock_r/5-10,61,21});
}

static void scale_native(const hub_canvas_t *c,hub_rect_t r,unsigned brightness)
{
    if(brightness==100)return;
    if(r.x==0&&r.y==0&&r.w==480&&r.h==854){
        hub_ui_copy_brightness(c->p,c->p,HUB_SETTINGS_PIXELS,brightness,100);
        return;
    }
    for(int y=r.y;y<r.y+r.h;y++){
        uint16_t *p=c->p+y*480+r.x;
        hub_ui_copy_brightness(p,p,(unsigned)r.w,brightness,100);
    }
}

static void damage_spans(const hub_canvas_t *c,const steam_damage_t *damage,unsigned brightness,bool restore)
{
    for(int y=0;y<STEAM_TILE_ROWS;y++){
        unsigned pending=damage->band[y];
        while(pending){
            unsigned first=(unsigned)__builtin_ctz(pending),end=first;
            do{pending^=1U<<end;end++;}while(pending&(1U<<end));
            int top=y*STEAM_TILE_H,bottom=hub_clampi(top+STEAM_TILE_H,0,854);
            hub_rect_t r={(int)first*STEAM_TILE_W,top,(int)(end-first)*STEAM_TILE_W,bottom-top};
            if(restore)steam_backdrop_copy(c,r);
            else scale_native(c,r,brightness);
        }
    }
}

static void field_damage(hub_canvas_t c,unsigned paint,unsigned brightness,bool restore)
{
    const steam_layout_t *l=steam_layout(c.s);
    const hub_rect_t patches[]={l->mechanism,steam_gauge_rect(c.s,0),steam_gauge_rect(c.s,1),
        steam_gauge_rect(c.s,2),status_rect(&c,l)};
    for(unsigned i=0;i<sizeof(patches)/sizeof(patches[0]);i++)if(paint&(1U<<i)){
        hub_canvas_t clip=c;
        if(steam_clip(&clip,patches[i])){
            hub_rect_t native=native_clip(&clip);
            if(restore)steam_backdrop_copy(&clip,native);
            else scale_native(&clip,native,brightness);
        }
    }
}

static void key_damage(hub_canvas_t c,uint16_t changed,unsigned brightness,bool restore)
{
    const hub_button_t *buttons=steam_home_buttons(c.s);
    for(unsigned i=0;i<STEAM_BUTTONS;i++)if(changed&(1U<<i)){
        hub_canvas_t clip=c;
        if(steam_clip(&clip,button_rect(buttons[i]))){
            hub_rect_t box=native_clip(&clip);
            if(restore)steam_backdrop_copy(&clip,box);
            else scale_native(&clip,box,brightness);
        }
    }
}

bool hub_theme_render_retained(const hub_ui_t *s,uint16_t *pixels,uint32_t now,
                               const uint16_t *material,hub_retained_frame_t *frame)
{
    (void)material;
    if(s->music||!s->home||hub_ui_amount(s,now)!=256||hub_ui_settings_amount(s,now)||
       s->panel_w!=480||s->panel_h!=854)return false;
    regulator.valid=false;
    hub_ui_t full=*s;
    full.brightness=100;
    int w,h;
    hub_ui_size(s,&w,&h);
    hub_canvas_t c={&full,pixels,w,h,0,0,w,h,256};
    bool fresh=prepare_background(&c);
    bool reuse=!fresh&&frame->valid&&frame->rotation==s->rotation&&frame->brightness==s->brightness&&
               frame->background_generation==background_generation;
    const hub_rect_t screen={0,0,480,854};
    const steam_layout_t *l=steam_layout(s);
    const steam_clock_time_t time=steam_clock_display_time(s,now);
    uint16_t turns[]={(uint16_t)time.hour,(uint16_t)time.minute,(uint16_t)time.second};
    uint16_t feedback=button_feedback(s),changed=feedback;
    steam_damage_t damage={0};
    steam_motion_update(&motion,s,now);
    uint32_t values[4];
    unsigned paint=0;
    for(unsigned i=0;i<STEAM_GAUGES;i++)values[i]=steam_gauge_value(s,&motion,i);
    values[3]=status_value(s,now);
    for(unsigned i=0;i<4;i++)
        if(!reuse||values[i]!=frame->instrument_values[i])paint|=1U<<i;
    if(reuse){
        changed=feedback^frame->button_feedback;
        mark_dial(&damage,c,frame->motion_turn);
        if(s->brightness!=100)mark_dial(&damage,c,turns);
        mark_rect(&damage,c,l->aperture);
        damage_spans(&c,&damage,100,true);
        field_damage(c,(paint<<1)|1U,100,true);
        key_damage(c,changed,100,true);
        retained_frames++;
    }else if(!fresh)steam_backdrop_copy(&c,screen);
    steam_mechanisms_draw(&c,&motion);
    steam_clock_hands(&c,now);
    for(unsigned i=0;i<STEAM_GAUGES;i++)
        if(paint&(1U<<i))steam_gauge_draw(&c,i,values[i]);
    if(paint&8U)status_rail(&c,values[3]);
    draw_keys(&c,changed&feedback);
    if(s->brightness!=100){
        if(reuse){
            damage_spans(&c,&damage,s->brightness,false);
            field_damage(c,(paint<<1)|1U,s->brightness,false);
            key_damage(c,changed,s->brightness,false);
        }else scale_native(&c,screen,s->brightness);
    }
    *frame=(hub_retained_frame_t){.valid=background_bytes!=0,.rotation=s->rotation,.brightness=s->brightness,
        .background_generation=background_generation,.button_feedback=feedback,.motion_turn={turns[0],turns[1],turns[2]},
        .instrument_values={values[0],values[1],values[2],values[3]}};
    return true;
}

static void close_key(hub_canvas_t *c,bool pressed)
{
    hub_rect_t r=steam_close_rect(c->s);
    int x=r.x+r.w/2,y=r.y+r.h/2+(pressed?1:0);
    hub_disk_aa(c,x,y+3,18*256,0x16120f);
    hub_disk_aa(c,x,y,17*256,0x755238);
    hub_ring_aa(c,x,y,17*256,220,pressed?0xffda91:0xc9a371);
    hub_disk_aa(c,x,y,14*256,0xb58955);
    hub_ring_aa(c,x,y,14*256,370,0x503723);
    hub_ring_aa(c,x,y,12*256,230,0xe6bd78);
    for(int direction=-1;direction<=1;direction+=2){
        hub_line_aa(c,x-5,y-5*direction+1,x+5,y+5*direction+1,460,0xf1ca88);
        hub_line_aa(c,x-5,y-5*direction,x+5,y+5*direction,460,0x362315);
    }
}

static int slider_top(hub_rect_t r){return r.y+24;}
static int slider_bottom(hub_rect_t r){return r.y+r.h-26;}

static void ruler(hub_canvas_t *c,hub_rect_t slider,bool volume)
{
    hub_rect_t r={volume?slider.x-51:slider.x+slider.w+12,slider.y,39,slider.h+8};
    steam_plate(c,r,10,STEAM_PARCHMENT);
    int edge=volume?r.x+r.w-4:r.x+3;
    int sign=volume?-1:1;
    int high=slider_top(slider),low=slider_bottom(slider),min=volume?0:20;
    for(int i=min;i<=100;i+=2){
        int y=low-(i-min)*(low-high)/(100-min),length=i%10?3:9;
        hub_line(c,edge,y,edge+sign*length,y,i%10?0x907049:0x5a4029);
        if(i%10==0){
            char n[5];
            snprintf(n,sizeof(n),"%d",i);
            steam_engrave(c,r.x+r.w/2+sign*5,y,n,12,0,0,0x382619);
        }
    }
}

static void slider(hub_canvas_t *c,hub_rect_t r,const hub_ui_t *s,bool volume)
{
    bool valid=!volume||s->volume_valid;
    int level=volume?s->volume:s->brightness,min=volume?0:20;
    int high=slider_top(r),low=slider_bottom(r);
    int y=low-hub_clampi(level-min,0,100-min)*(low-high)/(100-min);
    int x=r.x+20,width=r.w-40,mid=r.x+r.w/2;
    if(valid){
        uint32_t edge=volume?0x173630:0x572815,face=volume?0x4a826d:0xb8622b;
        uint32_t glint=volume?0xbcbd85:0xffaf63;
        int half=width/2;
        for(int i=0;i<width;i++){
            int dx=i-half,normal=half*half-dx*dx;
            int diffuse=hub_clampi(normal*256/(half*half)-dx*6,0,256);
            int shine=hub_clampi(86-abs(dx+half/3)*14,0,86);
            uint32_t color=steam_mix(steam_mix(edge,face,(unsigned)diffuse),glint,(unsigned)shine);
            hub_rect(c,x+i,y+2,1,low-y+1,color);
        }
        hub_rect(c,x-1,y-3,width+2,6,0x664c31);
        hub_line(c,x,y-3,x+width-1,y-3,0xd5b277);
        hub_line(c,x,y-2,x+width-1,y-2,0xf4d09b);
        hub_line(c,x,y+1,x+width-1,y+1,0x8f633b);
    }
    hub_rect_t counter={r.x+18,r.y+r.h/2-12,r.w-36,25};
    hub_round_rect(c,counter,4,0x1b1913,0x625039,1);
    char label[8];
    if(volume&&!s->bridge_volume){
        unsigned half=100u-(unsigned)hub_clampi(level,0,100);
        snprintf(label,sizeof(label),"%s%u%s",half?"-":"",half/2,half&1?".5":"");
    }
    else if(valid)snprintf(label,sizeof(label),"%d%%",level);
    else snprintf(label,sizeof(label),"--");
    steam_engrave(c,mid,counter.y+12,label,strlen(label)>4?12:15,1,0,GOLD);
    if(volume)steam_engrave(c,mid,counter.y+37,s->bridge_volume?"PC":"HUB DB",11,1,0,GOLD);
}

static void modal_face(hub_canvas_t *c,hub_rect_t p,const hub_ui_t *s)
{
    steam_plate(c,p,27,STEAM_REGULATOR);
    steam_screw(c,p.x+17,p.y+17,6,7800U,false);
    steam_screw(c,p.x+p.w-18,p.y+17,6,8400U,true);
    steam_screw(c,p.x+16,p.y+p.h-17,6,5700U,true);
    steam_screw(c,p.x+p.w-17,p.y+p.h-17,6,7200U,false);
    int x=p.x+p.w/2,y=p.y+33;
    steam_engrave(c,x,y,HUB_THEME_BUNDLE?"DESKTOP  >":"THE REGULATOR",16,4,0,0xe2c39a);
    steam_chinese(c,x,y+23,"副屏设置",GOLD);
    hub_line(c,x-78,y+23,x-47,y+23,0x866849);
    hub_line(c,x+47,y+23,x+78,y+23,0x866849);
    for(unsigned i=0;i<2;i++){
        bool volume=i==0;
        hub_rect_t r;
        hub_theme_slider_rect(s,volume,&r);
        steam_plate(c,r,19,STEAM_RECESS);
        ruler(c,r,volume);
        int bottom=r.y+r.h;
        steam_chinese(c,r.x+r.w/2,bottom+18,volume?"音量":"屏幕亮度",GOLD);
        steam_engrave(c,r.x+r.w/2,bottom+34,volume?"ACOUSTIC":"LUMINANCE",10,2,0,MUTED);
    }
#if HUB_THEME_BUNDLE
    hub_rect_t current=steam_segment(s,true);
    steam_plate(c,current,12,STEAM_PARCHMENT);
    steam_engrave(c,current.x+97,current.y+26,"AETHER",16,2,0,0x382318);
    lamp(c,current.x+29,current.y+26,true,0x22735c);
#endif
}

static void option_key(hub_canvas_t *c,hub_button_t b,bool pressed)
{
    steam_plate(c,button_rect(b),12,pressed?STEAM_DEPRESSED:STEAM_OBSIDIAN);
    int x=b.x+b.w/2,y=b.y+b.h/2+(pressed?1:0);
    if(b.action==HUB_THEME_SWITCH){
        steam_engrave(c,x,y,b.label,15,1,0,GOLD);
        return;
    }
    bool enabled=b.action==HUB_MUTE?c->s->muted:!c->s->orb_hidden;
    steam_chinese(c,x-42,y,b.label,GOLD);
    hub_line(c,x-5,y-10,x-5,y+10,0x745533);
    lamp(c,x+14,y,enabled,b.action==HUB_MUTE?AMBER:GREEN);
    steam_engrave(c,x+46,y,enabled?"ON":"OFF",15,1,0,enabled?GOLD:0xd0bd9b);
}

static void modal_keys(hub_canvas_t *c,hub_rect_t p,const hub_ui_t *s,bool refresh)
{
    hub_button_t keys[16];
    hub_ui_t modal=*s;
    modal.settings=true;
    int count=hub_theme_buttons(&modal,keys);
    uint8_t pressed=HUB_NONE;
    for(int i=0;i<count;i++){
        hub_button_t key=keys[i];
        bool down=s->pressed==key.action;
        if(down)pressed=key.action;
        hub_canvas_t clip=*c;
        if(refresh){
            bool changed=down!=(regulator.key_pressed==key.action)||
                (key.action==HUB_MUTE&&s->muted!=regulator.key_muted)||
                (key.action==HUB_ORB_TOGGLE&&s->orb_hidden!=regulator.key_orb_hidden);
            if(!changed||!steam_clip(&clip,button_rect(key)))continue;
            modal_face(&clip,p,s);
        }
        if(key.action==HUB_SETTINGS_CLOSE)close_key(&clip,down);
        else option_key(&clip,key,down);
    }
    if(refresh){
        regulator.key_pressed=pressed;
        regulator.key_muted=s->muted;
        regulator.key_orb_hidden=s->orb_hidden;
    }
}

static void modal_sliders(hub_canvas_t *c,const hub_ui_t *s,const uint16_t *base)
{
    for(unsigned i=0;i<2;i++){
        bool volume=i==0;
        hub_rect_t r;
        hub_theme_slider_rect(s,volume,&r);
        hub_rect_t native={0};
        if(base&&s->brightness!=100){
            hub_canvas_t clip=*c;
            if(steam_clip(&clip,r)){
                native=native_clip(&clip);
                for(int y=native.y;y<native.y+native.h;y++){
                    unsigned start=(unsigned)(y*480+native.x);
                    hub_ui_copy_pixels(c->p+start,base+start,(uint32_t)native.w);
                }
            }
        }
        slider(c,r,s,volume);
        if(native.w)scale_native(c,native,s->brightness);
    }
}

void hub_theme_render(const hub_ui_t *s,uint16_t *pixels,uint32_t now,const uint16_t *material,hub_settings_cache_t *cache)
{
    (void)material;
    unsigned amount=hub_ui_amount(s,now);
    if(!amount||s->panel_w!=480||s->panel_h!=854)return;
    unsigned modal=hub_ui_settings_amount(s,now);
    hub_ui_t full=*s;
    full.brightness=100;
    hub_canvas_t c={.s=amount==256?&full:s,.p=pixels,.opacity=amount};
    hub_ui_size(s,&c.w,&c.h);
    int bx,by,br;
    hub_ui_ball(s,&bx,&by,&br);
    c.x0=hub_clampi((bx-br)*(int)(256-amount)/256,0,c.w);
    c.y0=hub_clampi((by-br)*(int)(256-amount)/256,0,c.h);
    c.x1=hub_clampi(bx+br+(c.w-bx-br)*(int)amount/256,0,c.w);
    c.y1=hub_clampi(by+br+(c.h-by-br)*(int)amount/256,0,c.h);

    bool frozen=regulator.valid&&regulator.ui.rotation==s->rotation&&regulator.ui.settings_ms==s->settings_ms;
    bool cacheable=amount==256&&modal==256&&cache&&cache->pixels&&cache->capacity>=HUB_SETTINGS_PIXELS;
    if(cacheable&&frozen&&cache->valid&&cache->rotation==s->rotation){
        hub_rect_t p;
        hub_theme_settings_rect(s,&p);
        hub_canvas_t base=c;
        base.p=cache->pixels;
        modal_keys(&base,p,s,true);
        hub_ui_copy_brightness(pixels,base.p,HUB_SETTINGS_PIXELS,s->brightness,100);
        modal_sliders(&c,s,base.p);
        cache->reuses++;
        return;
    }

    if(amount==256){
        if(!prepare_background(&c))steam_backdrop_copy(&c,(hub_rect_t){0,0,480,854});
    }else paint_reveal(&c);
    if(modal==256){
        if(!frozen){
            steam_motion_update(&motion,s,now);
            regulator.ui=full;
            regulator.ui.flash=HUB_NONE;
            regulator.motion=motion;
            regulator.time=now;
            regulator.valid=true;
        }
        hub_canvas_t frozen=c;
        frozen.s=&regulator.ui;
        home_movement(&frozen,regulator.time,&regulator.motion);
    }else{
        regulator.valid=false;
        steam_motion_update(&motion,s,now);
        home_movement(&c,now,&motion);
        draw_keys(&c,button_feedback(s));
    }
    if(modal){
        hub_rect_alpha(&c,0,0,c.w,c.h,0x07100e,modal*165/256);
        hub_canvas_t overlay=c;
        overlay.opacity=amount*modal/256;
        hub_rect_t p;
        hub_theme_settings_rect(s,&p);
        int dx=(int)((256-modal)*(unsigned)p.w/512);
        int dy=(int)((256-modal)*(unsigned)p.h/512);
        if(steam_clip(&overlay,(hub_rect_t){p.x+dx,p.y+dy,p.w-2*dx,p.h-2*dy})){
            uint64_t start=cacheable&&cache->clock_us?cache->clock_us():0;
            modal_face(&overlay,p,s);
            modal_keys(&overlay,p,s,false);
            if(cacheable){
                hub_ui_copy_pixels(cache->pixels,pixels,HUB_SETTINGS_PIXELS);
                cache->valid=true;
                cache->rotation=s->rotation;
                cache->brightness=100;
                cache->at_ms=now;
                cache->builds++;
                regulator.key_pressed=s->pressed;
                regulator.key_muted=s->muted;
                regulator.key_orb_hidden=s->orb_hidden;
                cache->build_us=cache->clock_us?(uint32_t)(cache->clock_us()-start):0;
                if(cache->build_us>cache->max_us)cache->max_us=cache->build_us;
            }
            modal_sliders(&overlay,s,NULL);
        }
    }
    if(amount==256)scale_native(&c,(hub_rect_t){0,0,480,854},s->brightness);
}
