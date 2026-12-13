#include "hub_draw.h"
#include "hub_simd.h"
#include "usb_display_font.h"
#include "fonts/hub_font_cn.h"
#ifdef HUB_MUSIC_EXTENDED_FONT
#include "fonts/music_cn.h"
#endif
#include <stdlib.h>
void hub_pixel(hub_canvas_t *c,int x,int y,uint32_t col)
{
    if(x<c->x0||y<c->y0||x>=c->x1||y>=c->y1)return;
    int px,py;hub_ui_to_panel(c->s,x,y,&px,&py);
    uint16_t *p=c->p+py*c->s->panel_w+px;
    *p=hub_blend(*p,hub_color(c->s,col),c->opacity);
}
void hub_rect_alpha(hub_canvas_t *c,int x,int y,int w,int h,uint32_t col,unsigned alpha)
{
    int x0=x<c->x0?c->x0:x,y0=y<c->y0?c->y0:y;
    int x1=x+w>c->x1?c->x1:x+w,y1=y+h>c->y1?c->y1:y+h;
    if(x0>=x1||y0>=y1)return;
    uint16_t value=hub_color(c->s,col);unsigned opacity=alpha*c->opacity/256;
    int ax,ay,bx,by;hub_ui_to_panel(c->s,x0,y0,&ax,&ay);hub_ui_to_panel(c->s,x1-1,y1-1,&bx,&by);
    int left=ax<bx?ax:bx,right=ax>bx?ax:bx,top=ay<by?ay:by,bottom=ay>by?ay:by;
    for(int yy=top;yy<=bottom;yy++){
        uint16_t *row=c->p+yy*c->s->panel_w;
        hub_blend_span(row+left,NULL,value,(unsigned)(right-left+1),opacity);
    }
}
void hub_rect(hub_canvas_t *c,int x,int y,int w,int h,uint32_t col)
{hub_rect_alpha(c,x,y,w,h,col,256);}
void hub_line(hub_canvas_t *c,int x0,int y0,int x1,int y1,uint32_t col)
{
    int dx=abs(x1-x0),sx=x0<x1?1:-1,dy=-abs(y1-y0),sy=y0<y1?1:-1,err=dx+dy;
    for(;;){hub_pixel(c,x0,y0,col);if(x0==x1&&y0==y1)break;int e=2*err;
        if(e>=dy){err+=dy;x0+=sx;} if(e<=dx){err+=dx;y0+=sy;}}
}
void hub_circle(hub_canvas_t *c,int cx,int cy,int r,uint32_t col)
{
    int x=r,y=0,e=1-r;
    while(x>=y){hub_pixel(c,cx+x,cy+y,col);hub_pixel(c,cx+y,cy+x,col);hub_pixel(c,cx-y,cy+x,col);
        hub_pixel(c,cx-x,cy+y,col);hub_pixel(c,cx-x,cy-y,col);hub_pixel(c,cx-y,cy-x,col);
        hub_pixel(c,cx+y,cy-x,col);hub_pixel(c,cx+x,cy-y,col);y++;
        if(e<0)e+=2*y+1;else{x--;e+=2*(y-x)+1;}}
}
void hub_text(hub_canvas_t *c,int x,int y,const char *str,int scale,uint32_t col)
{
    for(;*str;str++,x+=8*scale){unsigned ch=(unsigned char)*str;
        if(ch<32||ch>126)continue;
        for(int yy=0;yy<16;yy++)for(int xx=0;xx<8;xx++)
            if(s_osd_font[ch-32][yy]&(128>>xx))hub_rect(c,x+xx*scale,y+yy*scale,scale,scale,col);}
}
/* The SDK 22 px subset omits these three characters. Keep the extra
 * strokes local so a replacement SDK font can still supply its own glyphs. */
static void control_glyph(hub_canvas_t *c,int x,int y,uint32_t code,uint32_t color)
{
    typedef struct { uint8_t x0,y0,x1,y1; } stroke_t;
    static const stroke_t ti[]={
        {2,3,9,3},{2,4,2,9},{9,4,9,9},{3,6,8,6},{3,9,8,9},
        {1,11,10,11},{6,12,6,17},{7,14,10,14},{3,13,2,18},{2,18,1,20},
        {3,16,6,18},{6,18,10,19},{10,19,20,19},{11,3,20,3},{15,4,14,6},
        {12,6,19,6},{12,7,12,14},{19,7,19,14},{16,8,15,14},{15,14,11,17},{16,14,20,17}};
    static const stroke_t fu[]={
        {2,3,5,5},{1,8,4,10},{5,13,2,19},{7,4,19,2},{8,6,10,8},
        {13,5,14,7},{19,5,17,8},{7,10,18,10},{18,10,14,13},
        {6,14,20,14},{14,13,14,19},{14,19,13,20},{13,20,10,20}};
    static const stroke_t qiu[]={
        {1,4,7,4},{4,5,4,16},{1,10,7,10},{1,17,7,15},{8,6,20,6},
        {14,2,14,19},{14,19,13,20},{13,20,10,20},{17,2,19,4},
        {9,9,11,12},{8,17,13,13},{15,9,17,14},{17,14,20,17},{20,8,17,11}};
    const stroke_t *strokes;
    unsigned count;
    switch(code){
    case 0x9898:strokes=ti;count=sizeof(ti)/sizeof(*ti);break;
    case 0x6d6e:strokes=fu;count=sizeof(fu)/sizeof(*fu);break;
    case 0x7403:strokes=qiu;count=sizeof(qiu)/sizeof(*qiu);break;
    default:return;
    }
    for(unsigned i=0;i<count;i++){
        stroke_t s=strokes[i];
        hub_line(c,x+s.x0,y+s.y0,x+s.x1,y+s.y1,color);
        if(s.y0!=s.y1)hub_line(c,x+s.x0+1,y+s.y0,x+s.x1+1,y+s.y1,color);
    }
}

void hub_chinese(hub_canvas_t *c,int x,int y,const char *str,uint32_t col)
{
    const unsigned char *p=(const unsigned char*)str;
    while(*p){
        if(p[0]<0x80){p++;continue;}
        if((p[0]&0xf0)!=0xe0 || !p[1] || !p[2])break;
        uint32_t code=((uint32_t)(p[0]&15)<<12)|((uint32_t)(p[1]&63)<<6)|(p[2]&63);p+=3;
        unsigned count=sizeof(hub_glyphs)/sizeof(hub_glyphs[0]),i=0;
        for(;i<count;i++)if(hub_glyphs[i].code==code){
            for(int yy=0;yy<22;yy++)for(int xx=0;xx<22;xx++)
                if(hub_glyphs[i].rows[yy*3+xx/8]&(128>>(xx%8)))hub_pixel(c,x+xx,y+yy,col);
            break;
        }
#ifdef HUB_MUSIC_EXTENDED_FONT
        if(i==count){
            unsigned lo=0,hi=sizeof(music_glyphs)/sizeof(*music_glyphs);
            while(lo<hi){
                unsigned m=(lo+hi)/2;
                if(music_glyphs[m].code<code)lo=m+1;else hi=m;
            }
            if(lo<sizeof(music_glyphs)/sizeof(*music_glyphs)&&music_glyphs[lo].code==code){
                for(int yy=0;yy<22;yy++)for(int xx=0;xx<22;xx++)
                    if(music_glyphs[lo].rows[yy*3+xx/8]&(128>>(xx%8)))hub_pixel(c,x+xx,y+yy,col);
                x+=22;
                continue;
            }
        }
#endif
        if(i==count)control_glyph(c,x,y,code,col);
        x+=22;
    }
}
void hub_cached_background(hub_canvas_t *c,const uint16_t *material,uint32_t bg,unsigned alpha)
{
    if(!material){hub_rect_alpha(c,0,0,c->w,c->h,bg,alpha);return;}
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    if(c->opacity==256&&c->x0==0&&c->y0==0&&c->x1==c->w&&c->y1==c->h){
        hub_ui_copy_pixels(c->p,material,(uint32_t)c->s->panel_w*c->s->panel_h);
        return;
    }
    int ax,ay,bx,by;hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    int left=ax<bx?ax:bx,right=ax>bx?ax:bx,top=ay<by?ay:by,bottom=ay>by?ay:by;
    for(int y=top;y<=bottom;y++){
        int start=y*c->s->panel_w;
        if(c->opacity==256)hub_ui_copy_pixels(c->p+start+left,material+start+left,(uint32_t)(right-left+1));
        else hub_blend_span(c->p+start+left,material+start+left,0,(unsigned)(right-left+1),c->opacity);
    }
}

uint32_t hub_isqrt(uint32_t value)
{
    uint32_t result=0,bit=1U<<30;
    while(bit>value)bit>>=2;
    while(bit){
        if(value>=result+bit){value-=result+bit;result=(result>>1)+bit;}
        else result>>=1;
        bit>>=2;
    }
    return result;
}

int hub_sin_q15(uint32_t turn)
{
    /* Quarter-wave table, interpolated at 16-bit turn precision. Maximum
     * interpolation error is 3/32768. The table occupies 130 bytes. */
    static const int16_t quarter[65]={
        0,804,1608,2411,3212,4011,4808,5602,6393,7180,7962,8740,9512,10278,11039,11793,
        12540,13279,14010,14733,15447,16151,16846,17531,18205,18868,19520,20160,20788,21403,22006,22595,
        23170,23732,24279,24812,25330,25833,26320,26791,27246,27684,28106,28511,28898,29269,29622,29957,
        30274,30572,30853,31114,31357,31581,31786,31972,32138,32286,32413,32522,32610,32679,32728,32757,32767};
    unsigned phase=turn&65535U,half=phase&32767U;
    unsigned x=half>16384U?32768U-half:half;
    unsigned index=x>>8,fraction=x&255U;
    int value=quarter[index];
    if(index<64)value+=(quarter[index+1]-value)*(int)fraction/256;
    return phase&32768U?-value:value;
}

static void coverage_pixel(hub_canvas_t *c,int x,int y,uint16_t color,unsigned coverage)
{
    if(x<c->x0||x>=c->x1||y<c->y0||y>=c->y1||!coverage)return;
    int px,py;hub_ui_to_panel(c->s,x,y,&px,&py);
    uint16_t *dst=c->p+py*c->s->panel_w+px;
    *dst=hub_blend(*dst,color,coverage*c->opacity/256);
}

static void coverage_span(hub_canvas_t *c,int y,int left_q8,int right_q8,uint32_t color)
{
    if(y<c->y0||y>=c->y1||left_q8>=right_q8)return;
    int left=left_q8/256,right=right_q8/256;
    if(left_q8<0&&left_q8%256)left--;
    if(right_q8<0&&right_q8%256)right--;
    uint16_t ink=hub_color(c->s,color);
    if(left==right){coverage_pixel(c,left,y,ink,(unsigned)(right_q8-left_q8));return;}
    coverage_pixel(c,left,y,ink,(unsigned)((left+1)*256-left_q8));
    hub_rect(c,left+1,y,right-left-1,1,color);
    coverage_pixel(c,right,y,ink,(unsigned)(right_q8-right*256));
}

void hub_disk_aa(hub_canvas_t *c,int cx,int cy,unsigned radius_q8,uint32_t color)
{
    if(!radius_q8||radius_q8>65535U)return;
    int radius=(int)((radius_q8+255)/256);
    int y0=hub_clampi(cy-radius,c->y0,c->y1),y1=hub_clampi(cy+radius+1,c->y0,c->y1);
    for(int y=y0;y<y1;y++){
        int dy=(y-cy)*256;
        uint32_t square=radius_q8*radius_q8;
        uint32_t distance=(uint32_t)abs(dy);
        if(distance>=radius_q8)continue;
        int extent=(int)hub_isqrt(square-distance*distance);
        coverage_span(c,y,cx*256-extent,cx*256+extent,color);
    }
}

void hub_ring_aa(hub_canvas_t *c,int cx,int cy,unsigned radius_q8,unsigned width_q8,uint32_t color)
{
    if(!width_q8||!radius_q8||radius_q8>65535U)return;
    unsigned inner=radius_q8>width_q8?radius_q8-width_q8:0;
    int radius=(int)((radius_q8+255)/256);
    int y0=hub_clampi(cy-radius,c->y0,c->y1),y1=hub_clampi(cy+radius+1,c->y0,c->y1);
    for(int y=y0;y<y1;y++){
        unsigned dy=(unsigned)abs((y-cy)*256);
        if(dy>=radius_q8)continue;
        uint32_t square=dy*dy;
        int outer=(int)hub_isqrt(radius_q8*radius_q8-square);
        int cut=square<inner*inner?(int)hub_isqrt(inner*inner-square):0;
        if(!cut)coverage_span(c,y,cx*256-outer,cx*256+outer,color);
        else{
            coverage_span(c,y,cx*256-outer,cx*256-cut,color);
            coverage_span(c,y,cx*256+cut,cx*256+outer,color);
        }
    }
}

void hub_line_aa(hub_canvas_t *c,int x0,int y0,int x1,int y1,unsigned width_q8,uint32_t color)
{
    if(!width_q8)return;
    int dx=x1-x0,dy=y1-y0;
    if(!dx&&!dy){hub_disk_aa(c,x0,y0,width_q8/2,color);return;}
    bool steep=abs(dy)>abs(dx);
    if(steep){int swap=x0;x0=y0;y0=swap;swap=x1;x1=y1;y1=swap;}
    if(x0>x1){int swap=x0;x0=x1;x1=swap;swap=y0;y0=y1;y1=swap;}
    dx=x1-x0;dy=y1-y0;
    unsigned length=hub_isqrt((uint32_t)(dx*dx+dy*dy));
    int half=(int)(width_q8*length/(unsigned)dx/2),slope=dy*65536/dx;
    int start=hub_clampi(x0,steep?c->y0:c->x0,steep?c->y1:c->x1);
    int end=hub_clampi(x1+1,steep?c->y0:c->x0,steep?c->y1:c->x1);
    uint16_t ink=hub_color(c->s,color);
    for(int x=start;x<end;x++){
        int center=y0*256+(int)((int64_t)(x-x0)*slope/256);
        int low=(center-half)/256-1,high=(center+half)/256+1;
        low=hub_clampi(low,steep?c->x0:c->y0,steep?c->x1:c->y1);
        high=hub_clampi(high,steep?c->x0:c->y0,steep?c->x1:c->y1);
        for(int y=low;y<high;y++){
            int coverage=hub_clampi(half+128-abs(y*256-center),0,256);
            coverage_pixel(c,steep?y:x,steep?x:y,ink,(unsigned)coverage);
        }
    }
}

/* Convex polygons up to eight vertices. Interpolate each non-horizontal edge
 * once per scanline and write the covered interior as a native memory span. */
void hub_polygon_aa(hub_canvas_t *c,const hub_point_q8_t *points,unsigned count,uint32_t color)
{
    if(count<3||count>8)return;
    struct edge {int y0,y1,x,slope;} edges[8];
    unsigned used=0;
    int top=c->y1,bottom=c->y0;
    for(unsigned i=0;i<count;i++){
        hub_point_q8_t a=points[i],b=points[(i+1)%count];
        if(a.y>b.y){hub_point_q8_t tmp=a;a=b;b=tmp;}
        if(a.y==b.y)continue;
        int y0=(a.y+255)>>8,y1=(b.y+255)>>8;
        top=y0<top?y0:top;bottom=y1>bottom?y1:bottom;
        int slope=(int)((int64_t)(b.x-a.x)*65536/(b.y-a.y));
        int start=a.x+(int)((int64_t)(y0*256-a.y)*slope/65536);
        edges[used++]=(struct edge){y0,y1,start,slope/256};
    }
    top=hub_clampi(top,c->y0,c->y1);bottom=hub_clampi(bottom,c->y0,c->y1);
    for(int y=top;y<bottom;y++){
        int left=c->x1*256,right=c->x0*256;
        for(unsigned i=0;i<used;i++){
            struct edge e=edges[i];
            if(y<e.y0||y>=e.y1)continue;
            int x=e.x+(y-e.y0)*e.slope;
            if(x<left)left=x;
            if(x>right)right=x;
        }
        coverage_span(c,y,left,right,color);
    }
}

static uint32_t gradient_color(uint32_t a,uint32_t b,unsigned t)
{
    unsigned inverse=256U-t;
    unsigned rb=(((a&0xff00ff)*inverse+(b&0xff00ff)*t)>>8)&0xff00ff;
    unsigned green=(((a&0xff00)*inverse+(b&0xff00)*t)>>8)&0xff00;
    return rb|green;
}

void hub_linear_gradient(hub_canvas_t *c,hub_rect_t r,uint32_t a,uint32_t b,bool horizontal)
{
    int count=horizontal?r.w:r.h;
    if(count<=0)return;
    for(int i=0;i<count;i++){
        uint32_t color=gradient_color(a,b,(unsigned)(count==1?0:i*256/(count-1)));
        if(horizontal)hub_rect(c,r.x+i,r.y,1,r.h,color);
        else hub_rect(c,r.x,r.y+i,r.w,1,color);
    }
}

void hub_radial_gradient(hub_canvas_t *c,int cx,int cy,int radius,uint32_t a,uint32_t b)
{
    if(radius<=0||radius>255)return;
    unsigned square=(unsigned)(radius*radius);
    for(int y=hub_clampi(cy-radius,c->y0,c->y1);y<hub_clampi(cy+radius+1,c->y0,c->y1);y++){
        int dy=y-cy,extent=(int)hub_isqrt(square-(unsigned)(dy*dy));
        for(int x=hub_clampi(cx-extent,c->x0,c->x1);x<hub_clampi(cx+extent+1,c->x0,c->x1);x++){
            int dx=x-cx;unsigned t=(unsigned)(dx*dx+dy*dy)*256/square;
            hub_pixel(c,x,y,gradient_color(a,b,t>256?256:t));
        }
    }
}

void hub_round_rect(hub_canvas_t *c,hub_rect_t r,int radius,uint32_t fill,uint32_t stroke,int border)
{
    radius=hub_clampi(radius,0,(r.w<r.h?r.w:r.h)/2);
    if(r.w<=0||r.h<=0)return;
    for(int y=0;y<r.h;y++){
        int dy=y<radius?radius-y:y>=r.h-radius?y-(r.h-radius-1):0;
        int inset=dy?radius*256-(int)hub_isqrt((unsigned)(radius*radius-dy*dy)*65536U):0;
        coverage_span(c,r.y+y,r.x*256+inset,(r.x+r.w)*256-inset,stroke);
        if(y>=border&&y<r.h-border){
            int inner_radius=radius>border?radius-border:0;
            int inner_dy=y<radius?radius-y:y>=r.h-radius?y-(r.h-radius-1):0;
            int inner_inset=inner_dy&&inner_dy<=inner_radius?radius*256-(int)hub_isqrt((unsigned)(inner_radius*inner_radius-inner_dy*inner_dy)*65536U):border*256;
            if(inner_dy>inner_radius&&inner_dy)continue;
            coverage_span(c,r.y+y,r.x*256+inner_inset,(r.x+r.w)*256-inner_inset,fill);
        }
    }
}
