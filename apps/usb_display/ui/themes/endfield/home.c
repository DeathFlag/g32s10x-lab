#define HUB_THEME_PROVIDER endfield_
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include "ui/core/hub_simd.h"
#include "ui/widgets/hub_nixie.h"
#include "style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __riscv
#include "im_time.h"
#include "im_shell.h"
static uint32_t chassis_us;
#endif

#define STRIPE 0x283633U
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

void hub_theme_print_status(void)
{
#ifdef __riscv
    im_shell_printf("ANCHOR background_us=%lu\r\n",(unsigned long)chassis_us);
#endif
}

void hub_theme_start(void)
{
    background.valid=false;
    background.material=NULL;
#ifdef __riscv
    chassis_us=0;
#endif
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

/* A cut-corner grotesque with a stroke one sixth of the cap height. Use the same geometry
 * for the masthead and the smaller selector legends. */
void endfield_mark(hub_canvas_t *c,int cx,int cy,const char *word,int height,uint32_t color)
{
    int advance=height,thick=(height+3)/6,width=advance-thick;
    int length=0;
    for(const char *p=word;*p;p++)length+=(*p==' '||*p=='I')?advance/2:advance;
    int x=cx-length/2+thick/2,y=cy-height/2;
    int mid=(height-thick)/2;
    for(;*word;word++,x+=advance){
        char ch=*word;
        if(ch==' '){x-=advance-advance/2;continue;}
        if(ch=='I'){
            hub_rect(c,x+(advance/2-2*thick)/2,y,thick,height,color);
            x-=advance-advance/2;
            continue;
        }
        int right=x+width-thick,bottom=y+height-thick;
        if(strchr("EHFBRDLUNC",ch))hub_rect(c,x,y,thick,height,color);
        if(strchr("HUNO",ch))hub_rect(c,right,y,thick,height,color);
        if(ch=='O')hub_rect(c,x,y,thick,height,color);
        if(strchr("TEFCO",ch))hub_rect(c,x,y,width,thick,color);
        if(strchr("EHFBR",ch))hub_rect(c,x,y+mid,width-thick,thick,color);
        if(ch=='A')hub_rect(c,x+thick,y+mid+1,width-2*thick,thick,color);

        if(ch=='L'||ch=='E'||ch=='U'||ch=='C'||ch=='O')hub_rect(c,x,bottom,width,thick,color);
        if(ch=='T')hub_rect(c,x+(width-thick)/2,y,thick,height,color);
        if(ch=='D'||ch=='B'||ch=='R'){
            int h=ch=='R'?mid+thick:height;
            int end=y+h-thick;
            hub_rect(c,x,y,width-thick,thick,color);
            hub_rect(c,x,end,width-thick,thick,color);
            hub_rect(c,right,y+thick,thick,h-2*thick,color);
            for(int i=0;i<thick;i++){
                hub_rect(c,right,y+i,i,1,color);
                hub_rect(c,right,end+thick-1-i,i,1,color);
            }
            if(ch=='B'){
                for(int j=0;j<thick;j++){
                    int cut=thick/2-abs(j-thick/2)+1;
                    hub_rect(c,right+thick-cut,y+mid+j,cut,1,INK);
                }
            }
        }
        if(ch=='A'||ch=='N'||ch=='R'){
            int u=x*256,v=y*256,d=thick*256,k=(width-thick)*128;
            int h=height*256,w=width*256;
            if(ch=='A'){
                hub_point_q8_t left[]={{u+k,v},{u+k+d,v},{u+d,v+h},{u,v+h}};
                hub_point_q8_t leg[]={{u+k,v},{u+k+d,v},{u+w,v+h},{u+w-d,v+h}};
                hub_polygon_aa(c,left,4,color);
                hub_polygon_aa(c,leg,4,color);
            }else{
                int start=ch=='N'?0:k,top=ch=='N'?0:mid*256;
                hub_point_q8_t leg[]={{u+start,v+top},{u+start+d,v+top},{u+w,v+h},{u+w-d,v+h}};
                hub_polygon_aa(c,leg,4,color);
            }
        }
    }
}

static void pictogram(hub_canvas_t *c,int x,int y,uint8_t action,uint32_t ink)
{
    switch(action){
    case HUB_SETTINGS:
        for(int i=-1;i<=1;i++){
            int cx=x+(i==0?-5:4),cy=y+i*8;
            hub_rect(c,x-11,cy,22,2,ink);
            hub_rect(c,cx-2,cy-2,5,6,ink);
        }
        break;
    case HUB_PLAY:
    case HUB_NEXT:
    case HUB_PREV:{
        int dir=action==HUB_PREV?-1:1;
        for(int i=-9;i<=9;i++){
            int span=13-abs(i)*4/3;
            hub_rect(c,x+(dir>0?-10:10-span),y+i,span,1,ink);
        }
        hub_rect(c,x+(dir>0?7:-10),y-9,3,19,ink);
        break;
    }
    case HUB_FILES:
        hub_rect(c,x-11,y-8,10,4,ink);
        hub_rect(c,x-11,y-5,23,2,ink);
        hub_rect(c,x-11,y-4,2,13,ink);
        hub_rect(c,x+10,y-4,2,13,ink);
        hub_rect(c,x-11,y+8,23,2,ink);
        break;
    case HUB_NOTES:
        for(int i=0;i<4;i++)hub_rect(c,x-9,y-9+6*i,i==3?11:19,2,ink);
        break;
    case HUB_CALC:
        for(int i=0;i<3;i++)for(int j=0;j<3;j++)hub_rect(c,x-9+7*i,y-9+7*j,4,4,ink);
        break;
    case HUB_MUSIC:{
        const int half[]={3,7,5,10,6,8,3};
        for(int i=0;i<7;i++)hub_rect(c,x+i*3-10,y-half[i],2,2*half[i],ink);
        break;
    }
    default:break;
    }
}

static void card(hub_canvas_t *c,hub_button_t b,bool active)
{
    bool change=b.action==HUB_THEME_SWITCH;
    bool light=b.action==HUB_SETTINGS||(b.action==HUB_RETURN&&c->s->video_valid);
    uint32_t bg=active||change||(b.action==HUB_RETURN&&light)?YELLOW:(light?0xbfc8ad:PANEL);
    uint32_t fg=(active||light||change)?INK:WHITE;
    int x=b.x*256,y=b.y*256,right=(b.x+b.w-4)*256,bottom=(b.y+b.h)*256;
    hub_point_q8_t points[]={{x+10*256,y},{right,y},{right,bottom},{x,bottom}};
    hub_canvas_t fill=*c;
    fill.opacity=c->opacity*(change?256:light?232:208)/256;
    hub_polygon_aa(&fill,points,4,bg);
    if(!change&&!light&&!active){
        /* Keep the chamfer clear and light the bevel from above. These
         * spans are cached together with the underlying diagonal grain. */
        for(int i=1;i<=12;i++)
            hub_rect_alpha(c,b.x+10,b.y+i,b.w-14,1,0x8eaba1,(13-i)*2);
        hub_line(c,b.x+11,b.y+1,b.x+b.w-6,b.y+1,0x384b44);
    }
    hub_line(c,b.x+10,b.y,b.x+b.w-4,b.y,active||change?YELLOW:MUTED);
    if(change){
        int cx=b.x+b.w/2,cy=b.y+b.h/2+(active?2:0);
        if(active){
            hub_polygon_aa(c,points,4,INK);
            fg=YELLOW;
        }
        hub_chinese(c,cx-103,cy-11,"切换主题",fg);
        for(int i=-1;i<=1;i+=2){
            hub_line_aa(c,cx-7*i,cy-4*i,cx+7*i,cy-4*i,430,fg);
            hub_line_aa(c,cx+7*i,cy-4*i,cx+3*i,cy-8*i,430,fg);
        }
        endfield_mark(c,cx+60,cy,b.label,14,fg);
        return;
    }
    int top=b.y+(b.h-42)/2+(active?2:0);
    hub_chinese(c,b.x+18,top,cn_label(b.action),fg);
    hub_text(c,b.x+18,top+25,b.action==HUB_RETURN&&!c->s->video_valid?"WAIT FOR STREAM":b.label,1,light||active?INK:0xacbdb2);
    if(b.action!=HUB_RETURN){
        pictogram(c,b.x+b.w-37,b.y+b.h/2,b.action,active||light?INK:0x8fa59b);
        hub_line(c,b.x+1,b.y+b.h-1,b.x+b.w-5,b.y+b.h-1,active?INK:0x11201f);
    }
    hub_rect(c,b.x+b.w-10,b.y+7,3,10,active||light?INK:YELLOW);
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
        for(int i=0;i<count;i++)dst[i*STRIPE_PITCH]=graphics565_mix_q5(row[i].base,row[i].stripe,weight);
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
    /* The glow lives in the cached metalwork, behind the real tube alpha. */
    for(int i=-63;i<=48;i++){
        int d=i+8;
        unsigned strength=(unsigned)hub_clampi(68-d*d/46,0,68);
        int span=149-d*d/60;
        hub_rect_alpha(c,cx-span,cy+i,span*2,1,0xb35a2b,strength/2);
        for(int j=0;j<3;j++){
            int center=cx+(j-1)*108;
            int half=46-d*d/68;
            if(half>0)hub_rect_alpha(c,center-half,cy+i,half*2,1,0xeb7835,strength/3);
        }
    }
    hub_ring_aa(c,cx,cy,(unsigned)(radius+9)*256+128,210,0x60755d);
    hub_ring_aa(c,cx,cy,(unsigned)radius*256+128,225,0x40554b);
    for(unsigned i=0;i<120;i++){
        int sn=hub_sin_q15(i*65536U/120U),cs=hub_sin_q15(i*65536U/120U+16384U);
        int outer=radius+7,inner=outer-(i%5?2:6);
        hub_line_aa(c,cx+sn*inner/32768,cy-cs*inner/32768,cx+sn*outer/32768,cy-cs*outer/32768,
                    i%5?182:292,i%5?0x576552:0x939f6b);
    }
    for(int side=-1;side<=1;side+=2){
        int x=cx+side*160;
        for(int i=-4;i<=4;i++)hub_rect(c,x-(side<0?0:4),cy+i*12,i?5:8,1,i?MUTED:YELLOW);
    }
    int rail=c->h-86;
    hub_line(c,30,rail,c->w-34,rail,0x51645a);
    for(int i=0;i<5;i++)hub_line_aa(c,33+i*6,rail,36+i*6,rail-3,512,i?0x819385:YELLOW);
    hub_line(c,30,c->h-39,c->w-34,c->h-39,0x42534b);
    hub_line(c,30,c->h-39,70,c->h-39,YELLOW);
    hub_rect(c,28,28,4,60,YELLOW);
    hub_text(c,42,25,"ANCHOR  /  G32-S107",1,0xb4c4b6);
    endfield_mark(c,139,70,"THE HUB",30,WHITE);
    for(int i=0;i<3;i++)
        hub_line_aa(c,243+7*i,84,249+7*i,67,720,i==2?YELLOW:0x647462);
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
#ifdef __riscv
    uint64_t start=sys_time_get_us();
#endif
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
#ifdef __riscv
    chassis_us=(uint32_t)(sys_time_get_us()-start);
#endif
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
    hub_rect(c,42,99,7,7,s->host_alive?YELLOW:MUTED);
    hub_text(c,58,94,s->host_alive?"PC LINK   /   ONLINE":"PC LINK   /   LOCAL",1,s->host_alive?YELLOW:MUTED);
    int x[]={30,land?310:174,land?585:316};
    unsigned values[]={s->cpu_x10,s->heap_free/33554U,s->submit_x10*2U};
    bool valid[]={s->cpu_valid,s->heap_valid,s->rates_valid};
    static const char *const labels[]={"V1","RAM","VIDEO"};
    for(int i=0;i<3;i++){
        hub_text(c,x[i],info_y,labels[i],1,MUTED);
        if(!valid[i])snprintf(str,sizeof(str),"--");
        else if(i==1)snprintf(str,sizeof(str),"%lu KiB",(unsigned long)(s->heap_free/1024U));
        else snprintf(str,sizeof(str),"%u.%u%s",i?s->submit_x10/10:s->cpu_x10/10,
                      i?s->submit_x10%10:s->cpu_x10%10,i?"/s":"%");
        hub_text(c,x[i]+(land?66:46),info_y,str,1,WHITE);
        int pitch=land?14:7,lit=valid[i]?hub_clampi((int)values[i]*17/1000,0,17):0;
        uint32_t bar=i?0xa7bca6:YELLOW;
        for(int j=0;j<17;j++)hub_rect(c,x[i]+pitch*j,info_y+21,pitch-2,4,j<lit?bar:0x3d4e47);
    }
    snprintf(str,sizeof(str),"DIM %u%% / %s",s->brightness,s->stream_alive?"STREAM LIVE":"STANDBY");
    hub_text(c,30,c->h-29,str,1,YELLOW);
    if(s->flash>=HUB_VOL_DOWN&&s->flash<=HUB_CUSTOM&&(uint32_t)(now-s->flash_ms)<1500)
        hub_text(c,c->w-154,c->h-29,s->host_result==1?(s->flash==HUB_NOTES&&!s->bridge_live?"OS MAPPING":"REQUEST SENT"):"USB UNAVAILABLE",1,YELLOW);
    else hub_text(c,c->w-154,c->h-29,s->clock_valid?"CLOCK  /   SYNC":"UPTIME",1,MUTED);
}

void endfield_render_home(hub_canvas_t *c,uint32_t now,const uint16_t *material,hub_retained_frame_t *frame)
{
    const hub_ui_t *s=c->s;
    bool land=c->w>c->h;
    int cx=land?168:240,cy=land?247:244,r=land?119:112,info_y=c->h-77;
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
            restore(*c,(hub_rect_t){40,94,200,16});
            restore(*c,(hub_rect_t){28,info_y,c->w-28,25});
            restore(*c,(hub_rect_t){28,c->h-29,c->w-28,16});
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
