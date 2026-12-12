#define HUB_THEME_PROVIDER endfield_
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include "ui/core/hub_simd.h"
#include "ui/widgets/hub_nixie.h"
#include "style.h"
#include <stdio.h>
#include <stdlib.h>

#define STRIPE 0x344137U
#define STRIPE_STEP_MS 180U
#define PANEL_W 480
#define PANEL_H 854

#if HUB_THEME_BUNDLE
#include "ui/hub_theme_workspace.h"
#define backdrop hub_theme_workspace.endfield
#else
static endfield_backdrop_t backdrop;
#endif
static struct {
    const uint16_t *material;
    uint32_t generation;
    uint16_t w,h;
    uint8_t rotation,brightness;
    bool valid,video_valid;
} background;
static bool live_motion;

void hub_theme_start(void)
{
    background.valid=false;
    background.material=NULL;
    live_motion=false;
}

#if HUB_THEME_BUNDLE
void hub_theme_stop(void)
{
    hub_theme_start();
}
#endif

unsigned hub_theme_frame_period(const hub_ui_t *s,uint32_t now)
{
    live_motion=!s->music&&hub_ui_amount(s,now)>0&&hub_ui_settings_amount(s,now)<256;
    return live_motion?18U:0;
}

bool hub_theme_has_live_motion(void){return live_motion;}
bool hub_theme_can_skip_idle(void){return !live_motion;}
bool hub_theme_is_opaque(void){return true;}

bool hub_theme_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{
    if(background.material==out)background.valid=false;
    return hub_glass_prepare_home(s,small,out,&endfield_glass);
}

static const char *cn_label(uint8_t action)
{
    switch(action){
    case HUB_SETTINGS:return "副屏设置";
    case HUB_RETURN:return "返回投屏";
    case HUB_PLAY:return "播放暂停";
    case HUB_PREV:return "上一首";
    case HUB_NEXT:return "下一首";
    case HUB_FILES:return "文件管理";
    case HUB_MUSIC:return "音乐空间";
    case HUB_NOTES:return "记事本";
    case HUB_CALC:return "计算器";
    default:return "";
    }
}

static void card(hub_canvas_t *c,hub_button_t b,bool active)
{
    bool light=b.action==HUB_SETTINGS||(b.action==HUB_RETURN&&c->s->video_valid);
    uint32_t bg=active||(b.action==HUB_RETURN&&light)?YELLOW:(light?0xbfc8ad:PANEL);
    uint32_t fg=(active||light)?INK:WHITE;
    int x=b.x*256,y=b.y*256,right=(b.x+b.w-4)*256,bottom=(b.y+b.h)*256;
    hub_point_q8_t points[]={{x+10*256,y},{right,y},{right,bottom},{x,bottom}};
    hub_canvas_t fill=*c;
    fill.opacity=c->opacity*(light?232:208)/256;
    hub_polygon_aa(&fill,points,4,bg);
    hub_line(c,b.x+10,b.y,b.x+b.w-4,b.y,active?YELLOW:MUTED);
    hub_chinese(c,b.x+16,b.y+7,cn_label(b.action),fg);
    hub_text(c,b.x+16,b.y+34,b.action==HUB_RETURN&&!c->s->video_valid?"WAIT FOR STREAM":b.label,1,fg);
    hub_rect(c,b.x+b.w-13,b.y+10,3,14,active?WHITE:YELLOW);
}

static void native_rect(const hub_canvas_t *c,hub_rect_t *r)
{
    int ax,ay,bx,by;
    hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);
    hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    *r=(hub_rect_t){ax<bx?ax:bx,ay<by?ay:by,abs(bx-ax)+1,abs(by-ay)+1};
}

static hub_canvas_t clipped(hub_canvas_t c,hub_rect_t box)
{
    c.x0=hub_clampi(box.x,c.x0,c.x1);
    c.y0=hub_clampi(box.y,c.y0,c.y1);
    c.x1=hub_clampi(box.x+box.w,c.x0,c.x1);
    c.y1=hub_clampi(box.y+box.h,c.y0,c.y1);
    return c;
}

static int radial_distance(int pos,int size)
{
    int distance=(2*pos+1-size)*128/size;
    return distance*distance/128;
}

static void home_background(hub_canvas_t *c,const uint16_t *material)
{
    if(material){hub_cached_background(c,material,BG,216);return;}
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    hub_rect_t r;
    native_rect(c,&r);
    unsigned brightness=c->s->brightness;
    int w=c->s->panel_w,h=c->s->panel_h;
    if(w<=0||h<=0)return;
    for(int y=r.y;y<r.y+r.h;y++){
        int dy=radial_distance(y,h);
        uint16_t *dst=c->p+y*w;
        for(int x=r.x;x<r.x+r.w;x++){
            unsigned tone=(unsigned)hub_clampi(256-(radial_distance(x,w)+dy)*3/2,0,256);
            unsigned d=hub_bayer4(x,y);
            /* Bound even the two adjacent RGB565 code values selected by the
             * Bayer matrix to the original #121b1a through #1f2d2b range. */
            unsigned red=3*brightness/100;
            unsigned green=(unsigned)hub_clampi((27+(18*tone>>8)+(d>>2))>>2,7,11)*brightness/100;
            unsigned blue=(unsigned)hub_clampi((26+(17*tone>>8)+(d>>1))>>3,4,5)*brightness/100;
            uint16_t v=(uint16_t)((red<<11)|(green<<5)|blue);
            dst[x]=c->opacity==256?v:hub_blend(dst[x],v,c->opacity*216/256);
        }
    }
}

static bool supports_chassis(const hub_canvas_t *c)
{
    return c->s->panel_w==PANEL_W&&c->s->panel_h==PANEL_H;
}

static int stripe_start(const hub_ui_t *s,int shift)
{
    int rotation=s->rotation&3,w=s->panel_w,h=s->panel_h;
    const int intercepts[]={0,w-1,w-h,h-1};
    int column=(intercepts[rotation]+((rotation&2)?-shift:shift))%STRIPE_PITCH;
    return column<0?column+STRIPE_PITCH:column;
}

static void stripes(hub_canvas_t *c,unsigned phase)
{
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    hub_rect_t r;
    native_rect(c,&r);
    int slope=c->s->rotation&1?-1:1,w=c->s->panel_w;
    uint16_t color=hub_color(c->s,STRIPE);
    unsigned fraction=phase%256;
    for(int edge=0;edge<2;edge++){
        unsigned alpha=(edge?fraction:256-fraction)*c->opacity/256;
        if((alpha+4)/8==0)continue;
        int start=stripe_start(c->s,(int)(phase/256)+edge);
        int column=(start+slope*r.y-r.x)%STRIPE_PITCH;
        if(column<0)column+=STRIPE_PITCH;
        for(int y=r.y;y<r.y+r.h;y++){
            for(int x=r.x+column;x<r.x+r.w;x+=STRIPE_PITCH){
                int pos=y*w+x;
                c->p[pos]=hub_blend(c->p[pos],color,alpha);
            }
            column+=slope;
            if(column==STRIPE_PITCH)column=0;
            if(column<0)column=STRIPE_PITCH-1;
        }
    }
}

static void cached_stripe(hub_canvas_t *c,int shift,unsigned alpha)
{
    int column=stripe_start(c->s,shift),slope=c->s->rotation&1?-1:1;
    const stripe_pair_t *row=backdrop.stripe_rows[column];
    unsigned weight=(alpha+4)/8;
    for(int y=0;y<PANEL_H;y++,row+=STRIPES_PER_ROW){
        uint16_t *dst=c->p+y*PANEL_W+column;
        int count=column<PANEL_W-(STRIPES_PER_ROW-1)*STRIPE_PITCH?STRIPES_PER_ROW:STRIPES_PER_ROW-1;
        for(int i=0;i<count;i++)dst[i*STRIPE_PITCH]=hub_span_mix(row[i].base,row[i].stripe,weight);
        column+=slope;
        if(column==STRIPE_PITCH)column=0;
        if(column<0)column=STRIPE_PITCH-1;
    }
}

static void save_stripes(const hub_canvas_t *c,const uint16_t *pixels,bool solid)
{
    /* Each native row is read in order at cache build time. The transpose
     * writes into diagonal banks so animation needs only two of the banks. */
    int start=0,step=c->s->rotation&1?1:-1;
    for(int y=0;y<PANEL_H;y++){
        int bank=start;
        for(int x=0;x<STRIPE_PITCH;x++){
            stripe_pair_t *row=backdrop.stripe_rows[bank]+y*STRIPES_PER_ROW;
            int count=x<PANEL_W-(STRIPES_PER_ROW-1)*STRIPE_PITCH?STRIPES_PER_ROW:STRIPES_PER_ROW-1;
            const uint16_t *src=pixels+y*PANEL_W+x;
            for(int i=0;i<count;i++){
                if(solid)row[i].stripe=src[i*STRIPE_PITCH];
                else row[i].base=src[i*STRIPE_PITCH];
            }
            bank=(bank+1==STRIPE_PITCH)?0:bank+1;
        }
        start+=step;
        if(start==STRIPE_PITCH)start=0;
        if(start<0)start=STRIPE_PITCH-1;
    }
}

static void fixtures(hub_canvas_t *c,int cx,int cy,int radius,
                     const hub_button_t *buttons,int count,uint16_t active)
{
    for(int i=0;i<4;i++)hub_ring_aa(c,cx,cy,(unsigned)(radius+i*5)*256+128,256,0x65704d);
    hub_ring_aa(c,cx,cy,(unsigned)(radius-13)*256+128,256,0x465239);
    hub_rect(c,28,28,4,60,YELLOW);
    hub_text(c,42,25,"ENDFIELD / G32",1,MUTED);
    hub_text(c,40,46,"THE HUB",3,WHITE);
    for(int i=0;i<count;i++)card(c,buttons[i],active&(1U<<i));
}

static void prepare_chassis(hub_canvas_t c,const uint16_t *material,int cx,int cy,int radius,
                            const hub_button_t *buttons,int count)
{
    const hub_ui_t *s=c.s;
    bool same=background.w==s->panel_w&&background.h==s->panel_h&&
              background.rotation==s->rotation&&background.brightness==s->brightness&&
              background.video_valid==s->video_valid;
    if(same&&background.valid&&background.material==material)return;
    if(!same||!background.generation){
        hub_rect(&c,0,0,c.w,c.h,STRIPE);
        fixtures(&c,cx,cy,radius,buttons,count,0);
        save_stripes(&c,c.p,true);
    }
    c.p=backdrop.chassis;
    home_background(&c,material);
    fixtures(&c,cx,cy,radius,buttons,count,0);
    save_stripes(&c,backdrop.chassis,false);
    background.material=material;
    background.w=s->panel_w;
    background.h=s->panel_h;
    background.rotation=s->rotation;
    background.brightness=s->brightness;
    background.video_valid=s->video_valid;
    background.valid=true;
    background.generation++;
}

static void restore(hub_canvas_t c,hub_rect_t box)
{
    c=clipped(c,box);
    if(c.x0>=c.x1||c.y0>=c.y1)return;
    hub_rect_t r;
    native_rect(&c,&r);
    for(int y=r.y;y<r.y+r.h;y++){
        int pos=y*c.s->panel_w+r.x;
        hub_ui_copy_pixels(c.p+pos,backdrop.chassis+pos,(uint32_t)r.w);
    }
}

static hub_rect_t button_rect(hub_button_t b)
{
    return (hub_rect_t){b.x,b.y,b.w,b.h};
}

static void scan(hub_canvas_t *c,int cx,int cy,int r,uint32_t now)
{
    unsigned phase=(now%7200U)*(unsigned)(2*r)*256U/7200U;
    int x=cx-r+(int)(phase/256),y=cy-r/2,h=2*(r/2)+1;
    /* Interpolate a narrow leading line and two low-opacity trailing pixels. */
    unsigned t=phase%256;
    hub_rect_alpha(c,x-2,y,1,h,0x7c853a,20*(256-t)/256);
    hub_rect_alpha(c,x-1,y,1,h,0x7c853a,(20*t+48*(256-t))/256);
    hub_rect_alpha(c,x,y,1,h,0x7c853a,(48*t+216*(256-t))/256);
    hub_rect_alpha(c,x+1,y,1,h,0x7c853a,216*t/256);
}

static void status_text(hub_canvas_t *c,int info_y,bool land,uint32_t now)
{
    const hub_ui_t *s=c->s;
    char str[80];
    hub_text(c,40,100,s->host_alive?"PC CONTROL LINK / ONLINE":"LOCAL TERMINAL / THE HUB",1,YELLOW);
    if(s->cpu_valid)snprintf(str,sizeof(str),"V1 BUSY %lu.%lu%%",(unsigned long)(s->cpu_x10/10),(unsigned long)(s->cpu_x10%10));
    else snprintf(str,sizeof(str),"V1 BUSY --");
    hub_text(c,28,info_y,str,1,WHITE);
    if(s->heap_valid)snprintf(str,sizeof(str),"HEAP %lu KiB",(unsigned long)(s->heap_free/1024));
    else snprintf(str,sizeof(str),"HEAP --");
    hub_text(c,28,info_y+20,str,1,MUTED);
    if(s->rates_valid)snprintf(str,sizeof(str),"VIDEO SUB %lu.%lu/s",(unsigned long)(s->submit_x10/10),(unsigned long)(s->submit_x10%10));
    else snprintf(str,sizeof(str),"VIDEO SUB --");
    hub_text(c,land?350:260,info_y,str,1,MUTED);
    snprintf(str,sizeof(str),"DIM %u%% / %s",s->brightness,s->stream_alive?"STREAM LIVE":"STANDBY");
    hub_text(c,28,c->h-24,str,1,YELLOW);
    if(s->flash>=HUB_VOL_DOWN&&s->flash<=HUB_CUSTOM&&(uint32_t)(now-s->flash_ms)<1500)
        hub_text(c,land?355:260,c->h-24,s->host_result==1?"REQUEST SENT":"USB UNAVAILABLE",1,YELLOW);
}

void endfield_render_home(hub_canvas_t *c,uint32_t now,const uint16_t *material,hub_retained_frame_t *frame)
{
    const hub_ui_t *s=c->s;
    bool land=c->w>c->h;
    int cx=land?168:240,cy=land?247:244,r=land?119:112,info_y=land?391:746;
    hub_ui_t page=*s;
    page.settings=false;
    hub_button_t buttons[16];
    int count=hub_ui_buttons(&page,buttons);
    uint16_t active=0;
    /* The settings cache can outlive the button feedback that opened it. */
    if(!s->settings&&!hub_ui_settings_amount(s,now)){
        for(int i=0;i<count;i++){
            unsigned action=buttons[i].action;
            if(action==s->pressed||(action==s->flash&&(uint32_t)(now-s->flash_ms)<230))active|=(uint16_t)(1U<<i);
        }
    }
    unsigned phase=now%(STRIPE_PITCH*STRIPE_STEP_MS)*256U/STRIPE_STEP_MS;
    if(c->opacity==256&&c->x0==0&&c->y0==0&&c->x1==c->w&&c->y1==c->h&&supports_chassis(c)){
        prepare_chassis(*c,material,cx,cy,r,buttons,count);
        int column=(int)(phase/256);
        unsigned fraction=phase%256;
        if(frame&&frame->valid&&frame->background_generation==background.generation){
            restore(*c,(hub_rect_t){cx-153,cy-75,307,165});
            restore(*c,(hub_rect_t){40,100,200,16});
            restore(*c,(hub_rect_t){28,info_y,c->w-28,36});
            restore(*c,(hub_rect_t){28,c->h-24,c->w-28,16});
            for(int i=0;i<count;i++)if(frame->button_feedback&(1U<<i))restore(*c,button_rect(buttons[i]));
            int old=(int)(frame->drift_phase/256);
            if(old!=column&&old!=(column+1)%STRIPE_PITCH)cached_stripe(c,old,0);
            int next=(old+1)%STRIPE_PITCH;
            if(next!=column&&next!=(column+1)%STRIPE_PITCH)cached_stripe(c,next,0);
        }else hub_ui_copy_pixels(c->p,backdrop.chassis,HUB_SETTINGS_PIXELS);
        cached_stripe(c,column,256-fraction);
        cached_stripe(c,(column+1)%STRIPE_PITCH,fraction);
        for(int i=0;i<count;i++)if(active&(1U<<i)){
            hub_canvas_t b=clipped(*c,button_rect(buttons[i]));
            home_background(&b,material);
            stripes(&b,phase);
            card(&b,buttons[i],true);
        }
    }else{
        home_background(c,material);
        stripes(c,phase);
        fixtures(c,cx,cy,r,buttons,count,active);
    }
    scan(c,cx,cy,r,now);
    hub_nixie_draw(c,cx,cy,now,MUTED,YELLOW);
    status_text(c,info_y,land,now);
    if(frame)*frame=(hub_retained_frame_t){.valid=true,.rotation=s->rotation,.brightness=s->brightness,
        .button_feedback=active,.background_generation=background.generation,.drift_phase=(uint16_t)phase};
}

bool hub_theme_render_retained(const hub_ui_t *s,uint16_t *pixels,uint32_t now,
                               const uint16_t *material,hub_retained_frame_t *frame)
{
    if(s->music||!s->home||hub_ui_amount(s,now)!=256||hub_ui_settings_amount(s,now)||
       s->panel_w!=PANEL_W||s->panel_h!=PANEL_H)return false;
    int w,h;
    hub_ui_size(s,&w,&h);
    hub_canvas_t c={s,pixels,w,h,0,0,w,h,256};
    endfield_render_home(&c,now,material,frame);
    return true;
}
