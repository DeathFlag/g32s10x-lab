#include "hub_music.h"
#include "hub_draw.h"
#include "hub_simd.h"
#include "ui/hub_theme.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define BG_BYTES (480U*854U*2U)

enum { MUSIC_PLAYING=1, MUSIC_TRACK=2, MUSIC_LEVELS=4, MUSIC_CLOCK=8 };
enum { MUSIC_CONNECTED, MUSIC_LOADING, MUSIC_WAITING, MUSIC_LYRICS };
enum { STATUS_OFFLINE, STATUS_SYNC, STATUS_PAUSED, STATUS_NO_AUDIO, STATUS_PLAYING, STATUS_LOCAL };

typedef struct { uint32_t time,offset,size;uint16_t w,h; } sprite_t;
static uint8_t *asset,*pending;
static uint16_t *decoded_bg;
static uint32_t asset_bytes,revision,sequence,pending_id,pending_bytes,pending_used,pending_crc,expected_crc;
static uint32_t failures,transfer_at,state_id,position,duration,state_at;
static uint8_t layout,flags,levels[HUB_SPECTRUM_BANDS];
static bool state_received;
static uint16_t line_count;
static sprite_t sprites[HUB_MUSIC_LINES+1U];
static int current_line=-1,scroll_from,scroll_to;
static uint32_t scroll_at,band_at;
static uint8_t bars[HUB_SPECTRUM_BANDS],peaks[HUB_SPECTRUM_BANDS];
static uint32_t peak_at[HUB_SPECTRUM_BANDS];
static bool band_started;

static uint32_t le32(const uint8_t *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static unsigned le16(const uint8_t *p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
static unsigned be16(const uint8_t *p){return (unsigned)p[0]<<8|(unsigned)p[1];}

static void drop_pending(void){free(pending);pending=NULL;pending_bytes=pending_used=0;}
static void expire_pending(uint32_t now)
{
    if(pending&&(uint32_t)(now-transfer_at)>5000U)drop_pending();
}
void hub_music_reset(void)
{
    free(decoded_bg);decoded_bg=NULL;
    free(asset);asset=NULL;asset_bytes=sequence=0;drop_pending();revision++;
    state_id=position=duration=state_at=0;state_received=false;flags=0;line_count=0;
    current_line=-1;scroll_from=scroll_to=0;band_started=false;
    memset(levels,0,sizeof(levels));memset(bars,0,sizeof(bars));memset(peaks,0,sizeof(peaks));
}
uint32_t hub_music_sequence(void){return sequence;}
uint32_t hub_music_memory(void){return asset_bytes+pending_bytes+(decoded_bg?BG_BYTES:0);}
uint32_t hub_music_errors(void){return failures;}

static uint32_t crc_update(uint32_t crc,const uint8_t *p,uint32_t n)
{
    static uint32_t table[256];static bool ready;
    if(!ready){for(unsigned i=0;i<256;i++){uint32_t v=i;for(unsigned b=0;b<8;b++)v=(v>>1)^((v&1U)?0xedb88320U:0);table[i]=v;}ready=true;}
    while(n--)crc=table[(crc^*p++)&255U]^(crc>>8);
    return crc;
}

/* MUS2 carries a baseline 4:2:0 JPEG of the panel-native image. Validate
 * the frame and its bounds before allocating pixels or calling JPEGD. */
static bool validate_jpeg(const uint8_t *p,uint32_t bytes)
{
    if(bytes<14U||p[0]!=0xff||p[1]!=0xd8||p[bytes-2]!=0xff||p[bytes-1]!=0xd9)return false;
    uint32_t at=2,end=bytes-2;
    bool frame=false;
    while(end-at>=4){
        if(p[at++]!=0xff)return false;
        while(at<end&&p[at]==0xff)at++;
        if(end-at<3)return false;
        unsigned marker=p[at++],length=be16(p+at);
        if(length<2||length>end-at)return false;
        if(marker==0xda)return frame&&length==12&&p[at+2]==3&&at+length<end;
        if(marker==0xc0){
            if(frame||length!=17||p[at+2]!=8||be16(p+at+3)!=854U||
               be16(p+at+5)!=480U||p[at+7]!=3||p[at+9]!=0x22||
               p[at+12]!=0x11||p[at+15]!=0x11)return false;
            frame=true;
        }else if(marker>=0xc0&&marker<=0xcf&&marker!=0xc4)return false;
        at+=length;
    }
    return false;
}

static bool validate(bool *jpeg)
{
    if(pending[4]>3||pending[5]!=1)return false;
    *jpeg=memcmp(pending,"MUS2",4)==0;
    if(!*jpeg&&memcmp(pending,"MUS1",4)!=0)return false;
    unsigned count=le16(pending+6),w=le16(pending+8),h=le16(pending+10);
    uint32_t bg=le32(pending+12);
    if(count>HUB_MUSIC_LINES||w!=((pending[4]&1)?854U:480U)||h!=((pending[4]&1)?480U:854U)||
       bg>pending_bytes-16U)return false;
    if(*jpeg){
        if(bg>HUB_MUSIC_JPEG_LIMIT||!validate_jpeg(pending+16,bg))return false;
    }else if(bg!=BG_BYTES)return false;
    uint32_t offset=16U+bg,last=0;
    /* Validate completely before publishing so old assets survive a bad upload. */
    for(unsigned i=0;i<=count;i++){
        if(pending_bytes-offset<12U)return false;
        const uint8_t *q=pending+offset;uint32_t at=le32(q),bytes=le32(q+8);
        unsigned sw=le16(q+4),sh=le16(q+6);offset+=12;
        if(!sw||sw>w||!sh||sh>128U||bytes>pending_bytes-offset||(bytes&1U)||at>86400000U||(i>1&&at<last))return false;
        uint32_t pixels=0,total=sw*sh;
        for(uint32_t j=0;j<bytes;j+=2){
            unsigned run=pending[offset+j];if(!run||pending[offset+j+1]>15||run>total-pixels)return false;
            pixels+=run;
        }
        if(pixels!=total)return false;
        last=at;offset+=bytes;
    }
    return offset==pending_bytes;
}

static bool publish(hub_music_decode_t decode,void *scratch)
{
    bool jpeg;
    if((pending_crc^0xffffffffU)!=expected_crc||!validate(&jpeg))return false;
    uint16_t *new_bg=jpeg?decoded_bg:NULL;
    if(jpeg){
        if(!decode)return false;
        if(!new_bg)new_bg=malloc(BG_BYTES);
        if(!new_bg)return false;
        if(!decode(pending+16,le32(pending+12),new_bg,scratch)){
            if(new_bg!=decoded_bg)free(new_bg);
            return false;
        }
    }

    if(new_bg!=decoded_bg)free(decoded_bg);
    decoded_bg=new_bg;
    free(asset);asset=pending;asset_bytes=pending_bytes;sequence=pending_id;revision++;
    pending=NULL;pending_bytes=pending_used=0;layout=asset[4];line_count=(uint16_t)le16(asset+6);
    uint32_t off=16U+le32(asset+12);
    for(unsigned i=0;i<=line_count;i++){
        const uint8_t *p=asset+off;sprites[i]=(sprite_t){le32(p),off+12U,le32(p+8),(uint16_t)le16(p+4),(uint16_t)le16(p+6)};
        off+=12U+sprites[i].size;
    }
    current_line=-1;scroll_from=scroll_to=0;
    return true;
}

bool hub_music_receive(const uint8_t *p,uint32_t n,uint32_t now,hub_music_decode_t decode,void *scratch)
{
    if(n<8||p[0]!=0xaf||p[1]!=HUB_MUSIC_TYPE||p[3]!=1){failures++;return false;}
    expire_pending(now);
    uint32_t id=le32(p+4);bool ok=false;
    switch(p[2]){
    case 1:
        if(n!=16||!id)break;
        drop_pending();pending_bytes=le32(p+8);
        if(pending_bytes<30U||pending_bytes>HUB_MUSIC_LIMIT){pending_bytes=0;break;}
        pending=malloc(pending_bytes);if(!pending){pending_bytes=0;break;}
        pending_id=id;expected_crc=le32(p+12);pending_crc=0xffffffffU;transfer_at=now;ok=true;break;
    case 2:
        if(n<13||!pending||id!=pending_id||le32(p+8)!=pending_used||n-12>pending_bytes-pending_used)break;
        memcpy(pending+pending_used,p+12,n-12);pending_used+=n-12;
        pending_crc=crc_update(pending_crc,p+12,n-12);transfer_at=now;ok=true;break;
    case 3:
        if(n!=8||!pending||id!=pending_id||pending_used!=pending_bytes)break;
        ok=publish(decode,scratch);
        if(!ok)drop_pending();
        break;
    case 4:
        if(n!=49||le32(p+8)>86400000U||le32(p+12)>86400000U||(p[16]&~15U))break;
        state_received=true;state_id=id;position=le32(p+8);duration=le32(p+12);flags=p[16];state_at=now;
        memcpy(levels,p+17,sizeof(levels));ok=true;break;
    default:break;
    }
    if(!ok)failures++;
    return ok;
}

static bool state_fresh(uint32_t now)
{
    return state_received&&(uint32_t)(now-state_at)<2000U;
}

bool hub_music_host_spectrum(uint8_t *out,uint32_t now)
{
    if(!state_fresh(now)||(flags&(MUSIC_PLAYING|MUSIC_LEVELS))!=(MUSIC_PLAYING|MUSIC_LEVELS))return false;
    memcpy(out,levels,sizeof(levels));
    return true;
}

int hub_music_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    int w,h;hub_ui_size(s,&w,&h);bool land=w>h;int y=h-(land?48:70),bh=land?34:44;
    out[0]=(hub_button_t){w-178,24,70,38,HUB_MUSIC_HOME,"主页"};
    out[1]=(hub_button_t){w-100,24,76,38,HUB_MUSIC_RETURN,"投屏"};
    out[2]=(hub_button_t){w/2-164,y,90,bh,HUB_PREV,"上一首"};
    out[3]=(hub_button_t){w/2-66,y,132,bh,HUB_PLAY,"播放"};
    out[4]=(hub_button_t){w/2+74,y,90,bh,HUB_NEXT,"下一首"};
    return 5;
}

static void sprite(hub_canvas_t *c,const sprite_t *s,int y,unsigned opacity,uint32_t color)
{
    int x=(c->w-s->w)/2;
    unsigned col=0;
    uint16_t ink=hub_color(c->s,color);
    for(uint32_t k=0;k<s->size&&y<c->y1;k+=2){
        unsigned count=asset[s->offset+k],alpha=(unsigned)asset[s->offset+k+1]*opacity/15U;
        while(count&&y<c->y1){
            unsigned run=s->w-col;if(run>count)run=count;
            if(alpha&&y>=c->y0){
                int left=hub_clampi(x+(int)col,c->x0,c->x1);
                int right=hub_clampi(x+(int)(col+run),c->x0,c->x1);
                if(left<right){
                    int px,py;
                    unsigned edge=(unsigned)(y-c->y0);
                    if((unsigned)(c->y1-1-y)<edge)edge=(unsigned)(c->y1-1-y);
                    unsigned fade=edge<12U?alpha*edge/12U:alpha;
                    if(c->s->rotation&1){
                        hub_ui_to_panel(c->s,left,y,&px,&py);
                        int stride=c->s->rotation==1?c->s->panel_w:-c->s->panel_w;
                        /* A logical row is a physical column on the panel. */
                        for(int i=0;i<right-left;i++){
                            uint16_t *pixel=c->p+py*c->s->panel_w+px+i*stride;
                            *pixel=hub_blend(*pixel,ink,fade);
                        }
                    }else{
                        hub_ui_to_panel(c->s,c->s->rotation?right-1:left,y,&px,&py);
                        hub_blend_span(c->p+py*c->s->panel_w+px,NULL,ink,(unsigned)(right-left),fade);
                    }
                }
            }
            count-=run;col+=run;
            if(col==s->w){col=0;y++;}
        }
    }
}

#ifdef HUB_MUSIC_TEST
void hub_music_test_sprite(const hub_ui_t *s,uint16_t *out,int y,int y0,int y1,unsigned opacity,uint32_t color)
{
    int w,h;hub_ui_size(s,&w,&h);
    hub_canvas_t c={s,out,w,h,0,y0,w,y1,256};
    sprite(&c,&sprites[0],y,opacity,color);
}
#endif

static int lyric_scroll(int line,uint32_t now)
{
    int target=line<0?0:line;
    if(current_line!=line){
        scroll_from=current_line<0?target:current_line;scroll_to=target;scroll_at=now;
        if(abs(scroll_to-scroll_from)>4)scroll_from=scroll_to;
        current_line=line;
    }
    unsigned elapsed=now-scroll_at,u=elapsed>=320?256:elapsed*256/320,v=256-u;
    int ease=256-(int)(v*v*v/65536);
    return scroll_from*256+(scroll_to-scroll_from)*ease;
}

static void advance_spectrum(const uint8_t *target,uint32_t now)
{
    unsigned dt=band_started?(uint32_t)(now-band_at):20U;
    if(dt>2000U)dt=2000U;
    band_at=now;band_started=true;
    unsigned bar_drop=(dt*520U+999U)/1000U;
    for(unsigned i=0;i<HUB_SPECTRUM_BANDS;i++){
        unsigned wanted=target?target[i]:0U;
        unsigned falling=bars[i]>bar_drop?bars[i]-bar_drop:0;
        bars[i]=(uint8_t)(wanted>falling?wanted:falling);
        if(bars[i]>=peaks[i]){
            peaks[i]=bars[i];peak_at[i]=now;
        }else{
            unsigned age=now-peak_at[i];
            unsigned after=age>260U?age-260U:0;
            if(after>dt)after=dt;
            unsigned drop=(after*175U+999U)/1000U;
            falling=peaks[i]>drop?peaks[i]-drop:0;
            peaks[i]=(uint8_t)(falling>bars[i]?falling:bars[i]);
        }
    }
}

void hub_music_prepare(const hub_ui_t *s,uint32_t now,hub_music_frame_t *f)
{
    expire_pending(now);
    int w,h;hub_ui_size(s,&w,&h);
    bool fresh=state_fresh(now);
    bool matching=asset&&layout==s->rotation;
    bool valid=matching&&sequence==state_id&&(flags&MUSIC_TRACK);
    uint32_t age=now-state_at,pos=position;
    if(flags&MUSIC_PLAYING)pos+=age<2000U?age:2000U;
    if(duration&&pos>duration)pos=duration;
    *f=(hub_music_frame_t){.revision=revision,.rotation=s->rotation,.brightness=s->brightness,
        .pressed=s->pressed,.elapsed_sec=pos/1000U,.duration_sec=duration/1000U,
        .progress=duration?(uint16_t)((uint64_t)(w-64)*pos/duration):0,.backdrop=matching,
        .playing=(flags&MUSIC_PLAYING)!=0,.ready=true,.line=-1};
    f->message=valid?MUSIC_LYRICS:!fresh?MUSIC_CONNECTED:(flags&MUSIC_TRACK)?MUSIC_LOADING:MUSIC_WAITING;
    f->status=s->spectrum_local&&(!fresh||!(flags&MUSIC_TRACK))?STATUS_LOCAL:
        !fresh?STATUS_OFFLINE:!(flags&MUSIC_CLOCK)?STATUS_SYNC:!(flags&MUSIC_PLAYING)?STATUS_PAUSED:
        (s->spectrum_local||(flags&MUSIC_LEVELS))?STATUS_PLAYING:STATUS_NO_AUDIO;
    if(valid){
        if(flags&MUSIC_CLOCK){
            unsigned first=1,last=line_count+1;
            while(first<last){
                unsigned mid=(first+last)/2;
                if(sprites[mid].time<=pos)first=mid+1;else last=mid;
            }
            f->line=(int16_t)first-2;
        }else if(line_count)f->line=0;
        f->scroll=lyric_scroll(f->line,now);
    }
    uint8_t host[HUB_SPECTRUM_BANDS];
    const uint8_t *target=s->spectrum_local?s->spectrum:hub_music_host_spectrum(host,now)?host:NULL;
    advance_spectrum(target,now);
    unsigned maxh=w>h?40U:65U;
    for(unsigned i=0;i<HUB_SPECTRUM_BANDS;i++){
        f->bars[i]=(uint8_t)(2U+bars[i]*maxh/255U);
        f->peaks[i]=peaks[i]?(uint8_t)(2U+peaks[i]*maxh/255U):0;
    }
}

static bool new_backdrop(const hub_music_frame_t *a,const hub_music_frame_t *b)
{
    return !b->ready||a->revision!=b->revision||a->rotation!=b->rotation||
           a->brightness!=b->brightness||a->backdrop!=b->backdrop||a->message!=b->message;
}

static bool lyrics_changed(const hub_music_frame_t *a,const hub_music_frame_t *b)
{return a->line!=b->line||a->scroll!=b->scroll;}

static bool spectrum_changed(const hub_music_frame_t *a,const hub_music_frame_t *b)
{return memcmp(a->bars,b->bars,sizeof(a->bars))||memcmp(a->peaks,b->peaks,sizeof(a->peaks));}

static bool clock_changed(const hub_music_frame_t *a,const hub_music_frame_t *b)
{
    return a->elapsed_sec!=b->elapsed_sec||a->duration_sec!=b->duration_sec||
           a->progress!=b->progress||a->status!=b->status;
}

bool hub_music_changed(const hub_music_frame_t *a,const hub_music_frame_t *b)
{
    return new_backdrop(a,b)||a->playing!=b->playing||a->pressed!=b->pressed||
           lyrics_changed(a,b)||spectrum_changed(a,b)||clock_changed(a,b);
}

static void restore(hub_canvas_t c,const uint16_t *bg,int x,int y,int w,int h)
{
    if(!bg){hub_rect(&c,x,y,w,h,0x111a20);return;}
    int ax,ay,bx,by;
    hub_ui_to_panel(c.s,x,y,&ax,&ay);hub_ui_to_panel(c.s,x+w-1,y+h-1,&bx,&by);
    int left=ax<bx?ax:bx,right=ax<bx?bx:ax,top=ay<by?ay:by,bottom=ay<by?by:ay;
    for(int row=top;row<=bottom;row++){
        unsigned p=(unsigned)(row*c.s->panel_w+left);
        hub_ui_copy_brightness(c.p+p,bg+p,(unsigned)(right-left+1),c.s->brightness,100);
    }
}

/* Fixed labels are Chinese, three UTF-8 bytes per 22-pixel glyph. */
static int label_width(const char *text){return (int)(strlen(text)/3)*22;}

static void draw_lyrics(hub_canvas_t c,const hub_music_frame_t *frame,bool land)
{
    if(frame->message==MUSIC_LYRICS){
        int scroll=frame->scroll,step=land?62:84,center=land?238:432;
        for(int i=scroll/256-3;i<=scroll/256+3;i++)if(i>=0&&i<(int)line_count){
            int distance=abs(i*256-scroll),y=center+(i*256-scroll)*step/256-(int)sprites[i+1].h/2;
            unsigned opacity=distance>=512?55U:256U-(unsigned)distance*201U/512U;
            sprite(&c,&sprites[i+1],y,opacity,i==frame->line?0xfff9ec:0xc7cdd0);
        }
    }else{
        static const char *const messages[]={"请连接电脑控制台","正在加载封面和歌词","请在网易云音乐播放"};
        static const char *const hints[]={"打开控制台的音乐空间","首次加载请稍候","等待当前歌曲信息"};
        const char *msg=messages[frame->message],*hint=hints[frame->message];
        hub_chinese(&c,(c.w-label_width(msg))/2,c.h/2,msg,0xd9dedb);
        hub_chinese(&c,(c.w-label_width(hint))/2,c.h/2+32,hint,0x8d999d);
    }
}

static uint32_t lerp_color(uint32_t a,uint32_t b,unsigned t)
{
    uint32_t color=0;
    for(unsigned shift=0;shift<24;shift+=8){
        unsigned lo=(a>>shift)&255U,hi=(b>>shift)&255U;
        color|=((lo*(31U-t)+hi*t+15U)/31U)<<shift;
    }
    return color;
}

static void draw_bands(hub_canvas_t *c,const hub_music_frame_t *f,int bottom,bool warm)
{
    int bw=(c->w-64-31*4)/32;
    uint32_t low=warm?0x9d542f:0x227f78,high=warm?0xf6c580:0xdcee89;
    for(unsigned i=0;i<HUB_SPECTRUM_BANDS;i++){
        int x=32+(int)i*(bw+4),height=f->bars[i],body=height/2,y=bottom-height;
        uint32_t ink=lerp_color(low,high,i);
        hub_rect_alpha(c,x,bottom-body,bw,body,ink,160);
        hub_rect_alpha(c,x,y,bw,height-body,ink,230);
        if(f->peaks[i])hub_rect(c,x,bottom-f->peaks[i]-3,bw,2,warm?0xffe2a7:0xf1ffb3);
    }
}

bool hub_music_render_frame(const hub_ui_t *s,uint16_t *out,const hub_music_frame_t *f,const hub_music_frame_t *old)
{
    int w,h;hub_ui_size(s,&w,&h);bool land=w>h;
    hub_canvas_t c={s,out,w,h,0,0,w,h,256};
    bool warm=strcmp(hub_theme.id,"steampunk")==0;
    uint32_t accent=warm?0xe4b979:0xe1f28c;
    const uint16_t *bg=f->backdrop?(decoded_bg?decoded_bg:(const uint16_t *)(asset+16)):NULL;
    bool full=!old||new_backdrop(f,old);
    if(full){
        if(bg)hub_ui_copy_brightness(out,bg,(uint32_t)s->panel_w*s->panel_h,s->brightness,100);
        else hub_rect(&c,0,0,w,h,0x111a20);
        hub_chinese(&c,28,24,"音乐空间",accent);
        if(f->message==MUSIC_LYRICS)sprite(&c,&sprites[0],land?76:104,256,0xf9f3e8);
    }
    hub_button_t buttons[16];int count=hub_music_buttons(s,buttons);
    for(int i=0;i<count;i++){
        hub_button_t b=buttons[i];
        bool pressed=f->pressed==b.action;
        if(!full&&pressed==(old->pressed==b.action)&&(b.action!=HUB_PLAY||f->playing==old->playing))continue;
        if(!full)restore(c,bg,b.x,b.y,b.w,b.h);
        hub_rect_alpha(&c,b.x,b.y,b.w,b.h,0x111719,pressed?235:180);
        hub_rect(&c,b.x,b.y+b.h-1,b.w,1,accent);
        const char *label=b.action==HUB_PLAY&&f->playing?"暂停":b.label;
        hub_chinese(&c,b.x+(b.w-label_width(label))/2,b.y+(b.h-22)/2,label,0xf4eee1);
    }
    if(full||lyrics_changed(f,old)){
        hub_canvas_t lyrics=c;
        lyrics.y0=land?158:232;lyrics.y1=land?320:638;
        if(!full)restore(c,bg,0,lyrics.y0,w,lyrics.y1-lyrics.y0);
        draw_lyrics(lyrics,f,land);
    }
    int bottom=land?376:734,band_top=bottom-(land?45:70);
    if(full||spectrum_changed(f,old)){
        if(!full)restore(c,bg,32,band_top,w-64,bottom-band_top);
        draw_bands(&c,f,bottom,warm);
    }
    if(full||clock_changed(f,old)){
        int py=land?404:762;
        if(!full)restore(c,bg,32,py-26,w-64,28);
        hub_rect_alpha(&c,32,py,w-64,2,0xb3c0c0,65);
        if(f->progress)hub_rect(&c,32,py,f->progress,2,accent);
        char text[48];
        snprintf(text,sizeof(text),"%02lu:%02lu / %02lu:%02lu",
                 (unsigned long)(f->elapsed_sec/60U),(unsigned long)(f->elapsed_sec%60U),
                 (unsigned long)(f->duration_sec/60U),(unsigned long)(f->duration_sec%60U));
        hub_text(&c,32,py-22,text,1,0xbcc3c0);
        static const char *const states[]={"等待连接","等待同步","已暂停","等待音频","正在播放","正在播放"};
        const char *status=states[f->status];
        hub_chinese(&c,w-32-label_width(status),py-26,status,accent);
    }
    return !full;
}

void hub_music_render(const hub_ui_t *s,uint16_t *out,uint32_t now)
{
    hub_music_frame_t frame;
    hub_music_prepare(s,now,&frame);
    hub_music_render_frame(s,out,&frame,NULL);
}
