#include "hub_music.h"
#include "hub_draw.h"
#include "ui/hub_theme.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define BG_BYTES (480U*854U*2U)
typedef struct { uint32_t time,offset,size;uint16_t w,h; } sprite_t;
static uint8_t *asset,*pending;
static uint32_t asset_bytes,sequence,pending_id,pending_bytes,pending_used,pending_crc,expected_crc;
static uint32_t failures,transfer_at,state_id,position,duration,state_at;
static uint8_t layout,flags,levels[32],smooth_levels[32];
static bool state_received;
static uint16_t line_count;
static sprite_t sprites[HUB_MUSIC_LINES+1U];
static int current_line=-1,scroll_from,scroll_to;
static uint32_t scroll_at;
static uint32_t le32(const uint8_t *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static unsigned le16(const uint8_t *p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
static void drop_pending(void){free(pending);pending=NULL;pending_bytes=pending_used=0;}
void hub_music_reset(void)
{
    free(asset);asset=NULL;asset_bytes=sequence=0;drop_pending();
    state_id=position=duration=state_at=0;state_received=false;flags=0;line_count=0;current_line=-1;
    memset(levels,0,sizeof(levels));memset(smooth_levels,0,sizeof(smooth_levels));
}
uint32_t hub_music_sequence(void){return sequence;}
uint32_t hub_music_memory(void){return asset_bytes+pending_bytes;}
uint32_t hub_music_errors(void){return failures;}
static uint32_t crc_update(uint32_t crc,const uint8_t *p,uint32_t n)
{
    static uint32_t table[256];static bool ready;
    if(!ready){for(unsigned i=0;i<256;i++){uint32_t v=i;for(unsigned b=0;b<8;b++)v=(v>>1)^((v&1U)?0xedb88320U:0);table[i]=v;}ready=true;}
    while(n--)crc=table[(crc^*p++)&255U]^(crc>>8);
    return crc;
}
static bool validate(void)
{
    if(pending_bytes<16U+BG_BYTES||memcmp(pending,"MUS1",4)||pending[4]>3||pending[5]!=1)return false;
    unsigned count=le16(pending+6),w=le16(pending+8),h=le16(pending+10);
    if(count>HUB_MUSIC_LINES||w!=((pending[4]&1)?854U:480U)||h!=((pending[4]&1)?480U:854U)||le32(pending+12)!=BG_BYTES)return false;
    uint32_t offset=16U+BG_BYTES,last=0;
    /* Validate completely before publishing; the old asset remains usable on
     * CRC/length/RLE failure. No sprite pointer references partial uploads. */
    for(unsigned i=0;i<=count;i++){
        if(offset>pending_bytes||pending_bytes-offset<12U)return false;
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
static void publish(void)
{
    free(asset);asset=pending;asset_bytes=pending_bytes;sequence=pending_id;
    pending=NULL;pending_bytes=pending_used=0;layout=asset[4];line_count=(uint16_t)le16(asset+6);
    uint32_t off=16U+BG_BYTES;
    for(unsigned i=0;i<=line_count;i++){
        const uint8_t *p=asset+off;sprites[i]=(sprite_t){le32(p),off+12U,le32(p+8),(uint16_t)le16(p+4),(uint16_t)le16(p+6)};
        off+=12U+sprites[i].size;
    }
    current_line=-1;scroll_from=scroll_to=0;
}
bool hub_music_receive(const uint8_t *p,uint32_t n,uint32_t now)
{
    if(n<8||p[0]!=0xaf||p[1]!=HUB_MUSIC_TYPE||p[3]!=1){failures++;return false;}
    uint32_t id=le32(p+4);bool ok=false;
    switch(p[2]){
    case 1:
        if(n!=16||!id)break;
        drop_pending();pending_bytes=le32(p+8);
        if(pending_bytes<16U+BG_BYTES||pending_bytes>HUB_MUSIC_LIMIT){pending_bytes=0;break;}
        pending=malloc(pending_bytes);if(!pending){pending_bytes=0;break;}
        pending_id=id;expected_crc=le32(p+12);pending_crc=0xffffffffU;transfer_at=now;ok=true;break;
    case 2:
        if(n<13||!pending||id!=pending_id||le32(p+8)!=pending_used||n-12>pending_bytes-pending_used)break;
        memcpy(pending+pending_used,p+12,n-12);pending_used+=n-12;
        pending_crc=crc_update(pending_crc,p+12,n-12);transfer_at=now;ok=true;break;
    case 3:
        if(n!=8||!pending||id!=pending_id||pending_used!=pending_bytes)break;
        if((pending_crc^0xffffffffU)==expected_crc&&validate()){publish();ok=true;}
        else drop_pending();
        break;
    case 4:
        if(n!=49||le32(p+8)>86400000U||le32(p+12)>86400000U||(p[16]&~15U))break;
        state_received=true;state_id=id;position=le32(p+8);duration=le32(p+12);flags=p[16];state_at=now;memcpy(levels,p+17,32);ok=true;break;
    default:break;
    }
    if(!ok)failures++;
    return ok;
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
    int x=(c->w-s->w)/2;uint32_t cursor=0;uint16_t ink=hub_color(c->s,color);
    for(uint32_t k=0;k<s->size;k+=2){
        unsigned count=asset[s->offset+k],alpha=(unsigned)asset[s->offset+k+1]*opacity/15;
        if(!alpha){cursor+=count;continue;}
        while(count--){
            int xx=x+(int)(cursor%s->w),yy=y+(int)(cursor/s->w);cursor++;
            if(xx<c->x0||xx>=c->x1||yy<c->y0||yy>=c->y1)continue;
            int px,py;hub_ui_to_panel(c->s,xx,yy,&px,&py);uint16_t *dst=c->p+py*480+px;
            unsigned edge=(unsigned)(yy-c->y0);if((unsigned)(c->y1-1-yy)<edge)edge=(unsigned)(c->y1-1-yy);
            *dst=hub_blend(*dst,ink,edge<12U?alpha*edge/12U:alpha);
        }
    }
}
/* Fixed UI labels here are Chinese only: three UTF-8 bytes / 22px glyph. */
static int label_width(const char *text){return (int)(strlen(text)/3)*22;}
void hub_music_render(const hub_ui_t *s,uint16_t *out,uint32_t now)
{
    if(pending&&(uint32_t)(now-transfer_at)>5000U)drop_pending();
    int w,h;hub_ui_size(s,&w,&h);bool land=w>h;
    hub_canvas_t c={s,out,w,h,0,0,w,h,256};
    uint32_t accent=!strcmp(hub_theme.id,"steampunk")?0xe4b979:0xe1f28c;
    bool valid=asset&&layout==s->rotation&&sequence==state_id&&(flags&2);
    if(asset&&layout==s->rotation)hub_ui_copy_brightness(out,(const uint16_t*)(asset+16),480U*854U,s->brightness,100);
    else hub_rect(&c,0,0,w,h,0x111a20);
    hub_chinese(&c,28,24,"音乐空间",accent);hub_text(&c,28,50,"THE HUB / 01",1,0xa6adaf);
    hub_button_t b[16];int n=hub_music_buttons(s,b);
    for(int i=0;i<n;i++){
        hub_rect_alpha(&c,b[i].x,b[i].y,b[i].w,b[i].h,0x111719,s->pressed==b[i].action?235:180);
        hub_line(&c,b[i].x,b[i].y+b[i].h-1,b[i].x+b[i].w-1,b[i].y+b[i].h-1,accent);
        const char *label=i==3?((flags&1)?"暂停":"播放"):b[i].label;
        hub_chinese(&c,b[i].x+(b[i].w-label_width(label))/2,b[i].y+(b[i].h-22)/2,label,0xf4eee1);
    }
    bool fresh=state_received&&(uint32_t)(now-state_at)<2000U;
    uint32_t age=now-state_at,pos=position;if(flags&1)pos+=age<2000U?age:2000U;if(duration&&pos>duration)pos=duration;
    if(valid){
        sprite(&c,&sprites[0],land?76:104,256,0xf9f3e8);
        int index=-1;
        if(flags&8)for(unsigned i=1;i<=line_count;i++){if(sprites[i].time<=pos)index=(int)i-1;else break;}
        else if(line_count)index=0;
        int target=index<0?0:index;
        if(current_line!=index){
            scroll_from=current_line<0?target:current_line;scroll_to=target;scroll_at=now;
            if(abs(scroll_to-scroll_from)>4)scroll_from=scroll_to;
            current_line=index;
        }
        unsigned elapsed=now-scroll_at,u=elapsed>=320?256:elapsed*256/320,v=256-u;
        int ease=256-(int)(v*v*v/65536),scroll=scroll_from*256+(scroll_to-scroll_from)*ease;
        int step=land?62:84,center=land?238:432;
        c.y0=land?158:254;c.y1=land?320:638;
        for(int i=scroll/256-3;i<=scroll/256+3;i++)if(i>=0&&i<(int)line_count){
            int distance=abs(i*256-scroll),y=center+(i*256-scroll)*step/256-(int)sprites[i+1].h/2;
            unsigned opacity=distance>=512?55U:256U-(unsigned)distance*201U/512U;
            sprite(&c,&sprites[i+1],y,opacity,i==index?0xfff9ec:0xc7cdd0);
        }
        c.y0=0;c.y1=h;
    }else{
        const char *msg=!fresh?"请连接电脑控制台":(flags&2)?"正在加载封面和歌词":"请在网易云音乐播放";
        const char *hint=!fresh?"打开控制台的音乐空间":(flags&2)?"首次加载请稍候":"等待当前歌曲信息";
        hub_chinese(&c,(w-label_width(msg))/2,h/2,msg,0xd9dedb);
        hub_chinese(&c,(w-label_width(hint))/2,h/2+32,hint,0x8d999d);
    }
    int bottom=land?376:734,maxh=land?40:65,gap=4,bw=(w-64-31*gap)/32;
    for(unsigned i=0;i<32;i++){
        unsigned target=fresh&&(flags&1)&&(flags&4)?levels[i]:0;
        unsigned old=smooth_levels[i];smooth_levels[i]=(uint8_t)(target>old?(old+target*3)/4:(old*3+target)/4);
        int bh=2+smooth_levels[i]*maxh/255;
        hub_rect_alpha(&c,32+(int)i*(bw+gap),bottom-bh,bw,bh,accent,160+(unsigned)smooth_levels[i]*96/255);
    }
    int py=land?404:762;hub_rect_alpha(&c,32,py,w-64,2,0xb3c0c0,65);
    if(duration)hub_rect(&c,32,py,(int)((uint64_t)(w-64)*pos/duration),2,accent);
    char text[48];snprintf(text,sizeof(text),"%02lu:%02lu / %02lu:%02lu",(unsigned long)(pos/60000),(unsigned long)(pos/1000%60),(unsigned long)(duration/60000),(unsigned long)(duration/1000%60));
    hub_text(&c,32,py-22,text,1,0xbcc3c0);
    const char *status=!fresh?"等待连接":!(flags&8)?"等待同步":!(flags&1)?"已暂停":!(flags&4)?"等待音频":"正在播放";
    hub_chinese(&c,w-32-label_width(status),py-26,status,accent);
}
