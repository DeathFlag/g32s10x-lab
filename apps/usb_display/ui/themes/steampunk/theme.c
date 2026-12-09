/* AETHER instrument panel. The RX display owner reuses a single RGB565
 * backing store for the dial plate and the settled regulator page. */
#include "ui/hub_theme.h"
#include "ui/core/hub_simd.h"
#include "ui/core/hub_render.h"
#include "chronometer.h"
#include "mechanisms.h"
#include "layout.h"
#include <stdio.h>
#ifdef __riscv
#include "im_shell.h"
#endif

enum { GOLD=0xe6c690, AMBER=0xf6ac66, MUTED=0xad9c82, GREEN=0x9ebc9b };
const hub_theme_info_t hub_theme={HUB_THEME_ID,HUB_THEME_VERSION,0x171817,360,false,false};
static _Alignas(16) uint16_t background[HUB_SETTINGS_PIXELS];
static int cached_rotation=-1;
static bool cached_modal;
static uint32_t cached_settings_ms;
static steam_motion_t motion;
static bool live_motion;
static unsigned retained_frames;

bool hub_theme_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{(void)s;(void)small;(void)out;return false;}

void hub_theme_start(void)
{
    motion=(steam_motion_t){0};
    cached_rotation=-1;
    cached_modal=live_motion=false;
    retained_frames=0;
}

unsigned hub_theme_frame_period(const hub_ui_t *s,uint32_t now)
{
    live_motion=s->home&&!s->music&&hub_ui_settings_amount(s,now)<256;
    return live_motion?18U:0;
}
bool hub_theme_has_live_motion(void){return live_motion;}
bool hub_theme_can_skip_idle(void){return !live_motion;}
bool hub_theme_is_opaque(void){return true;}

void hub_theme_print_status(void)
{
#ifdef __riscv
    im_shell_printf("AETHER incremental=%u motion=%u\r\n",retained_frames,live_motion);
#endif
}

static void plate(hub_canvas_t *c,hub_button_t b)
{
    hub_rect_t r={b.x,b.y,b.w,b.h};
    bool primary=b.action==HUB_SETTINGS||b.action==HUB_PLAY;
    hub_round_rect(c,r,8,primary?0x422d22:0x25231f,primary?0xc39665:0x775d42,1);
    hub_line(c,b.x+9,b.y+3,b.x+b.w-10,b.y+3,primary?0xa47c56:0x594a3a);
    hub_line(c,b.x+7,b.y+b.h-4,b.x+b.w-8,b.y+b.h-4,0x100e0c);
    steam_label(c,b.x+b.w/2,b.y+b.h/2,b.label,1,primary?0xf4d3a1:0xd6c1a2);
}

typedef struct { unsigned r,g,b; } steel_rgb_q8_t;

static steel_rgb_q8_t steel_rgb(uint32_t rgb)
{
    return (steel_rgb_q8_t){((rgb>>16)&255U)*256U,((rgb>>8)&255U)*256U,(rgb&255U)*256U};
}

static steel_rgb_q8_t steel_mix(steel_rgb_q8_t a,steel_rgb_q8_t b,unsigned t)
{
    unsigned inverse=256U-t;
    return (steel_rgb_q8_t){(a.r*inverse+b.r*t)>>8,(a.g*inverse+b.g*t)>>8,(a.b*inverse+b.b*t)>>8};
}

static void steel_span(uint16_t *row,int step,int y,int left,int right,steel_rgb_q8_t tone)
{
    uint16_t pattern[4];
    for(int x=0;x<4;x++){
        unsigned d=hub_bayer4(x,y);
        /* Keep fractional RGB888 until quantization. The steel palette is
         * dark enough that even the largest Bayer offset cannot saturate. */
        unsigned r=(tone.r+d*128U)>>11;
        unsigned g=(tone.g+d*64U)>>10;
        unsigned b=(tone.b+d*128U)>>11;
        pattern[x]=(uint16_t)((r<<11)|(g<<5)|b);
    }
    for(int x=left;x<right;x++)row[(x-left)*step]=pattern[x&3];
}

static void brushed_steel(hub_canvas_t *c)
{
    const int left=22,top=23,right=c->w-22,bottom=c->h-23;
    int x0,y0,x1,y1;
    hub_ui_to_panel(c->s,left,top,&x0,&y0);
    hub_ui_to_panel(c->s,left+1,top,&x1,&y1);
    int stride=c->s->panel_w,step=(y1-y0)*stride+x1-x0;
    const steel_rgb_q8_t light=steel_rgb(0x2d302a),dark=steel_rgb(0x1f201c);
    for(int y=top;y<bottom;y++){
        int px,py;
        hub_ui_to_panel(c->s,left,y,&px,&py);
        uint16_t *row=c->p+py*stride+px;
        steel_rgb_q8_t tone=steel_mix(light,dark,(unsigned)((y-top)*256/(bottom-top-1)));
        if(y>=25&&y<bottom-1&&(y-25)%3==0){
            unsigned n=((unsigned)y*2654435761U)>>29;
            int start=left+(int)n,end=right-8;
            steel_rgb_q8_t brush=steel_rgb(n&1U?0x9c8e78:0x0e1517);
            steel_span(row,step,y,left,start,tone);
            steel_span(row+(start-left)*step,step,y,start,end,steel_mix(tone,brush,6U+n*2U));
            steel_span(row+(end-left)*step,step,y,end,right,tone);
        }else{
            steel_span(row,step,y,left,right,tone);
        }
    }
}

static void frame(hub_canvas_t *c)
{
    hub_linear_gradient(c,(hub_rect_t){0,0,c->w,c->h},0x141713,0x23201a,false);
    hub_round_rect(c,(hub_rect_t){10,10,c->w-20,c->h-20},14,0x403125,0xbb8959,2);
    hub_round_rect(c,(hub_rect_t){15,15,c->w-30,c->h-30},10,0x252520,0x7c5c41,1);
    brushed_steel(c);
    steam_screw(c,17,17);steam_screw(c,c->w-18,17);
    steam_screw(c,17,c->h-18);steam_screw(c,c->w-18,c->h-18);
}

static void prepare_background(const hub_ui_t *s)
{
    if(cached_rotation==s->rotation&&!cached_modal)return;
    hub_ui_t full=*s;full.brightness=100;
    int w,h;hub_ui_size(s,&w,&h);
    hub_canvas_t c={&full,background,w,h,0,0,w,h,256};
    const steam_layout_t *l=steam_layout(s);
    frame(&c);
    steam_title(&c,l->title_x+1,l->title_y+9,false);
    hub_text(&c,l->title_x,l->title_y+44,"PRECISION INSTRUMENTS",1,MUTED);
    hub_line(&c,l->title_x,l->title_y+62,w-35,l->title_y+62,0x725c42);
    steam_clock_face(&c);
    steam_mechanisms_face(&c);
    steam_gauges_face(&c);
    const hub_button_t *buttons=steam_home_buttons(s);
    for(unsigned i=0;i<STEAM_BUTTONS;i++)plate(&c,buttons[i]);
    cached_rotation=s->rotation;
    cached_modal=false;
}

static void copy_background(hub_canvas_t *c)
{
    if(c->opacity==256&&c->x0==0&&c->x1==c->w&&c->y0==0&&c->y1==c->h){
        hub_ui_copy_brightness(c->p,background,HUB_SETTINGS_PIXELS,c->s->brightness,100);
        return;
    }
    if(c->s->brightness==100){
        hub_cached_background(c,background,hub_theme.background,256);
        return;
    }
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    int ax,ay,bx,by;
    hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);
    hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    int left=ax<bx?ax:bx,right=ax>bx?ax:bx,top=ay<by?ay:by,bottom=ay>by?ay:by;
    unsigned width=(unsigned)(right-left+1);
    for(int y=top;y<=bottom;y++){
        unsigned start=(unsigned)(y*c->s->panel_w+left);
        uint16_t *dst=c->p+start;
        if(c->opacity==256)hub_ui_copy_brightness(dst,background+start,width,c->s->brightness,100);
        else{
            _Alignas(16) uint16_t row[480+8];
            uint16_t *span=row+(left&7);
            hub_ui_copy_brightness(span,background+start,width,c->s->brightness,100);
            hub_blend_span(dst,span,0,width,c->opacity);
        }
    }
}

static void lamp(hub_canvas_t *c,int x,int y,bool on,uint32_t color)
{
    hub_disk_aa(c,x,y,5*256,0x846240);
    hub_disk_aa(c,x,y,3*256,on?color:0x3a4237);
    if(on)hub_pixel(c,x-1,y-1,0xf9dfae);
}

static uint16_t button_feedback(const hub_ui_t *s,uint32_t now)
{
    const hub_button_t *buttons=steam_home_buttons(s);
    uint16_t selected=0;
    uint8_t pressed=s->pressed==HUB_MUSIC?HUB_CUSTOM:s->pressed;
    for(unsigned i=0;i<STEAM_BUTTONS;i++){
        uint8_t action=buttons[i].action;
        if(pressed==action||(s->flash==action&&(uint32_t)(now-s->flash_ms)<200U))
            selected|=(uint16_t)(1U<<i);
    }
    return selected;
}

static void buttons_feedback(hub_canvas_t *c,uint16_t selected)
{
    const hub_button_t *buttons=steam_home_buttons(c->s);
    for(unsigned i=0;i<STEAM_BUTTONS;i++)if(selected&(1U<<i)){
        hub_button_t b=buttons[i];
        hub_rect_alpha(c,b.x+4,b.y+4,b.w-8,b.h-8,AMBER,48);
    }
}

static void status_rail(hub_canvas_t *c,uint32_t now)
{
    const hub_ui_t *s=c->s;
    const steam_layout_t *l=steam_layout(s);
    int x=c->w-120,y=l->footer_y;
    lamp(c,34,y+3,s->host_alive,GREEN);
    hub_text(c,46,y-5,s->host_alive?"PC LINK":"LOCAL",1,MUTED);
    lamp(c,x-10,y+3,s->video_valid,GREEN);
    hub_text(c,x,y-5,s->stream_alive?"USB LIVE":"STANDBY",1,MUTED);
    if(s->flash>=HUB_VOL_DOWN&&s->flash<=HUB_CUSTOM&&(uint32_t)(now-s->flash_ms)<1000U)
        steam_label(c,c->w/2,y+3,s->host_result==1?"REQUEST SENT":"USB UNAVAILABLE",1,AMBER);
}

static void home_details(hub_canvas_t *c,uint32_t now)
{
    steam_clock_hands(c,now);
    steam_mechanisms_draw(c,&motion);
    steam_gauges_draw(c,&motion);
    buttons_feedback(c,button_feedback(c->s,now));
    status_rail(c,now);
}

static void restore(hub_canvas_t c,hub_rect_t rect)
{
    if(steam_clip(&c,rect))copy_background(&c);
}

static hub_rect_t bounds_union(hub_rect_t a,hub_rect_t b)
{
    int left=a.x<b.x?a.x:b.x,top=a.y<b.y?a.y:b.y;
    int right=a.x+a.w>b.x+b.w?a.x+a.w:b.x+b.w;
    int bottom=a.y+a.h>b.y+b.h?a.y+a.h:b.y+b.h;
    return (hub_rect_t){left,top,right-left,bottom-top};
}

bool hub_theme_render_retained(const hub_ui_t *s,uint16_t *pixels,uint32_t now,hub_retained_frame_t *frame)
{
    if(s->music||!s->home||hub_ui_amount(s,now)!=256||hub_ui_settings_amount(s,now)||
       s->panel_w!=480||s->panel_h!=854)return false;
    prepare_background(s);
    int w,h;hub_ui_size(s,&w,&h);
    hub_canvas_t c={s,pixels,w,h,0,0,w,h,256};
    const steam_layout_t *l=steam_layout(s);
    hub_rect_t dial=steam_clock_bounds(s,now);
    uint16_t feedback=button_feedback(s,now);
    if(frame->valid&&frame->rotation==s->rotation&&frame->brightness==s->brightness){
        hub_rect_t changed=bounds_union(frame->motion_bounds,dial);
        restore(c,changed);
        restore(c,(hub_rect_t){l->mechanism.x,l->gear_y-32,l->mechanism.w,65});
        for(unsigned i=0;i<STEAM_GAUGES;i++)
            restore(c,(hub_rect_t){l->gauge_x[i]-34,l->gauge_y-32,68,64});
        restore(c,(hub_rect_t){24,l->footer_y-5,w-48,17});
        const hub_button_t *buttons=steam_home_buttons(s);
        for(unsigned i=0;i<STEAM_BUTTONS;i++)if(frame->button_feedback&(1U<<i)){
            hub_button_t b=buttons[i];
            restore(c,(hub_rect_t){b.x+4,b.y+4,b.w-8,b.h-8});
        }
        retained_frames++;
    }else copy_background(&c);
    steam_motion_update(&motion,s,now);
    home_details(&c,now);
    *frame=(hub_retained_frame_t){true,s->rotation,s->brightness,feedback,dial};
    return true;
}

static void modal_face(hub_canvas_t *c,hub_rect_t p)
{
    hub_round_rect(c,p,14,0x3b2b20,0xd1a16e,2);
    hub_round_rect(c,(hub_rect_t){p.x+6,p.y+6,p.w-12,p.h-12},10,0x242723,0x715d47,1);
    steam_title(c,p.x+25,p.y+27,true);
    hub_text(c,p.x+25,p.y+58,"DISPLAY / AUDIO",1,MUTED);
    hub_line(c,p.x+24,p.y+80,p.x+p.w-25,p.y+80,0x776044);
    plate(c,(hub_button_t){p.x+p.w-65,p.y+12,48,48,HUB_SETTINGS_CLOSE,"X"});
    for(unsigned i=0;i<2;i++){
        hub_rect_t r;hub_theme_slider_rect(c->s,i==0,&r);
        hub_round_rect(c,r,10,0x131915,0x846347,2);
        hub_round_rect(c,(hub_rect_t){r.x+7,r.y+6,r.w-14,r.h-12},6,0x1e2520,0x414233,1);
        steam_label(c,r.x+r.w/2,r.y+r.h+16,i==0?"VOLUME":"BRIGHTNESS",1,GOLD);
        for(int j=0;j<11;j++){
            int y=r.y+8+j*(r.h-16)/10;
            hub_line(c,r.x-13,y,r.x-(j%5==0?4:8),y,0x9b7c53);
            hub_line(c,r.x+r.w+3,y,r.x+r.w+(j%5==0?12:8),y,0x9b7c53);
        }
    }
    hub_rect_t m=steam_mute_rect(c->s);
    hub_round_rect(c,m,9,0x30271e,0x8b6846,1);
    hub_text(c,m.x+17,m.y+(m.h-16)/2,"MUTE",1,GOLD);
}

static void slider(hub_canvas_t *c,bool volume)
{
    hub_rect_t r;hub_theme_slider_rect(c->s,volume,&r);
    bool valid=!volume||c->s->volume_valid;
    int level=volume?c->s->volume:c->s->brightness,min=volume?0:20;
    int fill=valid?hub_clampi(level-min,0,100-min)*(r.h-16)/(100-min):0;
    int y=r.y+r.h-8-fill;
    if(fill>0){
        uint32_t border=volume?0x325545:0x7a4924,center=volume?0x7fa784:0xd9a060;
        hub_linear_gradient(c,(hub_rect_t){r.x+9,y,(r.w-18)/2,fill},border,center,true);
        hub_linear_gradient(c,(hub_rect_t){r.x+r.w/2,y,(r.w-18)/2,fill},center,border,true);
        hub_line(c,r.x+10,y,r.x+r.w-11,y,volume?0xb7d0aa:0xf4c788);
    }
    if(valid){
        int pos=hub_clampi(y,r.y+9,r.y+r.h-10);
        hub_round_rect(c,(hub_rect_t){r.x+3,pos-3,r.w-6,7},3,0xa47b54,0xe6c397,1);
    }
    hub_round_rect(c,(hub_rect_t){r.x+13,r.y+r.h/2-12,r.w-26,24},4,0x1a211b,0x7e745a,1);
    char value[8];
    if(valid){snprintf(value,sizeof(value),"%d%%",level);steam_label(c,r.x+r.w/2,r.y+r.h/2,value,1,GOLD);}
    else steam_label(c,r.x+r.w/2,r.y+r.h/2,"--",1,MUTED);
}

static void modal_controls(hub_canvas_t *c)
{
    slider(c,true);slider(c,false);
    hub_rect_t m=steam_mute_rect(c->s),p;hub_theme_settings_rect(c->s,&p);
    int y=m.y+m.h/2;
    lamp(c,m.x+m.w-77,y,c->s->muted,AMBER);
    hub_text(c,m.x+m.w-63,y-8,c->s->muted?"ON":"OFF",1,GOLD);
    if(c->s->pressed==HUB_MUTE)
        hub_rect_alpha(c,m.x+4,m.y+4,m.w-8,m.h-8,AMBER,48);
    if(c->s->pressed==HUB_SETTINGS_CLOSE)
        hub_rect_alpha(c,p.x+p.w-61,p.y+16,40,40,AMBER,48);
}

void hub_theme_render(const hub_ui_t *s,uint16_t *pixels,uint32_t now,const uint16_t *material,hub_settings_cache_t *cache)
{
    (void)material;(void)cache;
    unsigned amount=hub_ui_amount(s,now);
    if(!amount||s->panel_w!=480||s->panel_h!=854)return;
    hub_canvas_t c={.s=s,.p=pixels,.opacity=amount};
    hub_ui_size(s,&c.w,&c.h);
    int bx,by,br;hub_ui_ball(s,&bx,&by,&br);
    c.x0=hub_clampi((bx-br)*(int)(256-amount)/256,0,c.w);
    c.y0=hub_clampi((by-br)*(int)(256-amount)/256,0,c.h);
    c.x1=hub_clampi(bx+br+(c.w-bx-br)*(int)amount/256,0,c.w);
    c.y1=hub_clampi(by+br+(c.h-by-br)*(int)amount/256,0,c.h);

    unsigned modal=hub_ui_settings_amount(s,now);
    hub_rect_t p;hub_theme_settings_rect(s,&p);
    if(amount==256&&modal==256){
        if(!cached_modal||cached_rotation!=s->rotation||cached_settings_ms!=s->settings_ms){
            prepare_background(s);
            steam_motion_update(&motion,s,now);
            hub_ui_t full=*s;full.brightness=100;
            hub_canvas_t backing=c;backing.s=&full;backing.p=background;
            home_details(&backing,now);
            hub_rect_alpha(&backing,0,0,c.w,c.h,0x080d0c,168);
            modal_face(&backing,p);
            cached_modal=true;cached_settings_ms=s->settings_ms;
        }
        copy_background(&c);
        modal_controls(&c);
        return;
    }
    prepare_background(s);
    copy_background(&c);
    steam_motion_update(&motion,s,now);
    home_details(&c,now);
    if(modal){
        hub_rect_alpha(&c,0,0,c.w,c.h,0x080d0c,modal*168/256);
        c.opacity=amount*modal/256;
        int dx=(int)((256-modal)*(unsigned)p.w/512),dy=(int)((256-modal)*(unsigned)p.h/512);
        if(steam_clip(&c,(hub_rect_t){p.x+dx,p.y+dy,p.w-2*dx,p.h-2*dy})){
            modal_face(&c,p);
            modal_controls(&c);
        }
    }
}
