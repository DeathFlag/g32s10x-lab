#include "hub_draw.h"
#include "usb_display_font.h"
#include "fonts/hub_font_cn.h"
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
        for(int xx=left;xx<=right;xx++)row[xx]=opacity>=256?value:hub_blend(row[xx],value,opacity);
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
void hub_chinese(hub_canvas_t *c,int x,int y,const char *str,uint32_t col)
{
    const unsigned char *p=(const unsigned char*)str;
    while(*p){
        if(p[0]<0x80){p++;continue;}
        if((p[0]&0xf0)!=0xe0 || !p[1] || !p[2])break;
        uint32_t code=((uint32_t)(p[0]&15)<<12)|((uint32_t)(p[1]&63)<<6)|(p[2]&63);p+=3;
        for(unsigned i=0;i<sizeof(hub_glyphs)/sizeof(hub_glyphs[0]);i++)if(hub_glyphs[i].code==code){
            for(int yy=0;yy<22;yy++)for(int xx=0;xx<22;xx++)
                if(hub_glyphs[i].rows[yy*3+xx/8]&(128>>(xx%8)))hub_pixel(c,x+xx,y+yy,col);
            break;
        }
        x+=22;
    }
}
void hub_cached_background(hub_canvas_t *c,const uint16_t *material,uint32_t bg,unsigned alpha)
{
    if(!material){hub_rect_alpha(c,0,0,c->w,c->h,bg,alpha);return;}
    if(c->opacity==256){hub_ui_copy_pixels(c->p,material,(uint32_t)c->s->panel_w*c->s->panel_h);return;}
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    int ax,ay,bx,by;hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    int left=ax<bx?ax:bx,right=ax>bx?ax:bx,top=ay<by?ay:by,bottom=ay>by?ay:by;
    for(int y=top;y<=bottom;y++){
        int start=y*c->s->panel_w;
        for(int x=left;x<=right;x++)c->p[start+x]=hub_blend(c->p[start+x],material[start+x],c->opacity);
    }
}
