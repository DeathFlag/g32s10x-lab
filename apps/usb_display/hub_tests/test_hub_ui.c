#include "hub_ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool touch(hub_ui_t *s,bool down,int x,int y,uint8_t *a)
{int px,py;hub_ui_to_panel(s,x,y,&px,&py);return hub_ui_touch(s,down,px,py,a);}
static void tap(hub_ui_t *s,int x,int y,uint8_t expected)
{uint8_t a=0;assert(touch(s,true,x,y,&a)&&a==0);assert(touch(s,false,x,y,&a)&&a==expected);}
/* Synthetic moving desktop: never a capture of the user's desktop. */
static void desktop(hub_ui_t *s,uint16_t *p,unsigned frame)
{
    int w,h;hub_ui_size(s,&w,&h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        unsigned r=30+x*90/w,g=55+y*95/h,b=65+x*45/w;
        if(x>40&&x<w-65&&y>130&&y<h-110){r=74;g=102;b=113;}
        if(x>60&&x<w-90&&y>150&&y<184){r=155;g=176;b=161;}
        if(x>70&&x<w-110&&y>220&&y<h-150){
            unsigned line=(y-220)/26;r=line%2?85:104;g=135;b=145;
            if((x+frame*6)%110>85){r=45;g=70;b=86;}
        }
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);p[py*480+px]=(uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
    }
}
static void save(hub_ui_t *s,uint16_t *p,const char *dir,const char *name)
{
    if(!dir)return;char path[512];snprintf(path,sizeof(path),"%s/%s.ppm",dir,name);
    FILE *f=fopen(path,"wb");assert(f);int w,h;hub_ui_size(s,&w,&h);fprintf(f,"P6\n%d %d\n255\n",w,h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);unsigned v=p[py*480+px];
        unsigned char rgb[3]={(unsigned char)(((v>>11)&31)*255/31),(unsigned char)(((v>>5)&63)*255/63),(unsigned char)((v&31)*255/31)};
        fwrite(rgb,1,3,f);
    }fclose(f);
}
/* Preview the actual cached path with a 5 Hz backdrop during animations. */
static void render(hub_ui_t *s,uint16_t *p,uint32_t now,bool force)
{
    static uint16_t small[HUB_BACK_W*HUB_BACK_H],material[480*854];
    static uint16_t tile[HUB_SETTINGS_PIXELS+2];
    static hub_settings_cache_t settings_cache;
    static uint32_t at;static bool valid;
    tile[0]=0x1234;tile[HUB_SETTINGS_PIXELS+1]=0x5678;
    settings_cache.pixels=tile+1;settings_cache.capacity=HUB_SETTINGS_PIXELS;
    if(force||(!s->settings&&!hub_ui_settings_amount(s,now)))settings_cache.valid=false;
    if(!s->video_valid){hub_ui_render_materials(s,p,now,NULL,&settings_cache);valid=false;return;}
    if(force||!valid||(uint32_t)(now-at)>=200){
        for(int y=0;y<HUB_BACK_H;y++)for(int x=0;x<HUB_BACK_W;x++)
            small[y*HUB_BACK_W+x]=p[(y*4+2<854?y*4+2:853)*480+x*4+2];
        assert(hub_ui_prepare_glass(s,small,material));valid=true;at=now;
    }
    hub_ui_render_materials(s,p,now,material,&settings_cache);
    assert(tile[0]==0x1234&&tile[HUB_SETTINGS_PIXELS+1]==0x5678);
}
int main(int argc,char **argv)
{
    const char *dir=argc>1?argv[1]:NULL;size_t size=480*854;
    uint16_t *mem=malloc((size+2)*2),*before=malloc(size*2);assert(mem&&before);
    mem[0]=0x1234;mem[size+1]=0x5678;uint16_t *p=mem+1;
    for(int rotation=0;rotation<4;rotation++){
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rotation;
        int w,h;hub_ui_size(&s,&w,&h);
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int px,py,xx,yy;hub_ui_to_panel(&s,x,y,&px,&py);
            assert(px>=0&&px<480&&py>=0&&py<854);hub_ui_from_panel(&s,px,py,&xx,&yy);assert(x==xx&&y==yy);
        }
        hub_button_t b[16];int n=hub_ui_buttons(&s,b);
        for(int i=0;i<n;i++){
            assert(b[i].x>=0&&b[i].y>=0&&b[i].x+b[i].w<=w&&b[i].y+b[i].h<=h);
            tap(&s,b[i].x+b[i].w/2,b[i].y+b[i].h/2,b[i].action);
            for(int j=i+1;j<n;j++)assert(b[i].x+b[i].w<=b[j].x||b[j].x+b[j].w<=b[i].x||b[i].y+b[i].h<=b[j].y||b[j].y+b[j].h<=b[i].y);
        }
        hub_ui_set_home(&s,false,100,false);uint8_t a;int cx,cy,r;
        hub_ui_ball(&s,&cx,&cy,&r);
        assert(!touch(&s,true,0,0,&a));assert(!touch(&s,true,cx,cy,&a));assert(!touch(&s,false,cx,cy,&a)&&a==0);
        assert(touch(&s,true,cx-4,cy+3,&a));assert(touch(&s,true,cx-104,cy-97,&a));
        assert(touch(&s,false,cx-104,cy-97,&a)&&a==0);assert(!s.home&&s.ball_revision);
        int nx,ny;hub_ui_ball(&s,&nx,&ny,&r);assert(abs(nx-(cx-100))<=1&&abs(ny-(cy-100))<=1);
        assert(touch(&s,true,nx,ny,&a));assert(touch(&s,true,-500,-500,&a));assert(touch(&s,false,-500,-500,&a)&&a==0);
        hub_ui_ball(&s,&nx,&ny,&r);assert(nx==29&&ny==29);
        assert(touch(&s,true,nx,ny,&a));assert(touch(&s,true,w+500,h+500,&a));assert(touch(&s,false,w+500,h+500,&a)&&a==0);
        hub_ui_ball(&s,&nx,&ny,&r);assert(nx==w-29&&ny==h-29);
        tap(&s,nx,ny,HUB_OPEN);hub_ui_action(&s,HUB_OPEN,1000);assert(s.home&&s.user_home);
        assert(hub_ui_amount(&s,1000)==0&&hub_ui_amount(&s,1160)>0&&hub_ui_amount(&s,1160)<256);
        tap(&s,b[0].x+20,b[0].y+20,HUB_NONE);hub_ui_advance(&s,1320);
        tap(&s,b[0].x+20,b[0].y+20,HUB_SETTINGS);hub_ui_action(&s,HUB_SETTINGS,1400);
        tap(&s,0,0,HUB_NONE);hub_ui_advance(&s,1720);
        hub_rect_t modal;hub_ui_settings_rect(&s,&modal);assert(modal.w<w&&modal.h<h&&modal.x>0&&modal.y>0);
        s.volume_valid=true;
        for(int volume=0;volume<2;volume++){
            hub_rect_t slider;hub_ui_slider_rect(&s,volume!=0,&slider);
            assert(slider.x>modal.x&&slider.y>modal.y&&slider.x+slider.w<modal.x+modal.w&&slider.y+slider.h<modal.y+modal.h);
            int x=slider.x+slider.w/2;assert(touch(&s,true,x,slider.y,&a));
            for(int dy=-30;dy<slider.h+30;dy++){
                assert(touch(&s,true,x,slider.y+dy,&a));int level=volume?s.volume:s.brightness,min=volume?0:20;
                assert(level>=min&&level<=100);if(dy<=0)assert(level==100);if(dy>=slider.h-1)assert(level==min);
            }
            assert(touch(&s,false,x,slider.y+slider.h+30,&a)&&a==0);
        }
        assert(s.volume_revision>50);s.volume_valid=false;
        hub_rect_t v;hub_ui_slider_rect(&s,true,&v);tap(&s,v.x+10,v.y+10,HUB_NONE);
        tap(&s,w-100,45,HUB_SETTINGS_CLOSE);hub_ui_action(&s,HUB_SETTINGS_CLOSE,1800);hub_ui_advance(&s,2120);assert(s.home&&!s.settings);
        s.clock_valid=true;s.clock_seconds=12*3600+34*60+56;s.clock_at_ms=2200;
        s.cpu_valid=s.heap_valid=s.rates_valid=true;s.cpu_x10=237;s.heap_free=6*1024*1024;
        s.host_alive=s.stream_alive=s.video_valid=true;s.volume=64;s.volume_valid=true;s.brightness=100;
        s.ball_nx=65535;s.ball_ny=32768;
        desktop(&s,p,0);render(&s,p,2200,true);memcpy(before,p,size*2);
        char name[80];snprintf(name,sizeof(name),"home-%d",rotation);save(&s,p,dir,name);
        memset(p,0,size*2);render(&s,p,2200,true);assert(memcmp(before,p,size*2)!=0);
        hub_ui_action(&s,HUB_SETTINGS,2200);hub_ui_advance(&s,2520);desktop(&s,p,0);render(&s,p,2520,true);
        snprintf(name,sizeof(name),"settings-%d",rotation);save(&s,p,dir,name);
        assert(mem[0]==0x1234&&mem[size+1]==0x5678);
        if(rotation<2){
            s.settings=false;s.settings_from=s.settings_to=0;hub_ui_set_home(&s,false,3000,false);hub_ui_action(&s,HUB_OPEN,3000);
            for(int i=0;i<=8;i++){desktop(&s,p,(unsigned)i);render(&s,p,3000+i*40,i==0);snprintf(name,sizeof(name),"open-%d-%02d",rotation,i);save(&s,p,dir,name);}
            hub_ui_advance(&s,3320);
            for(int second=0;second<3;second++)for(int phase=0;phase<3;phase++){
                uint32_t now=s.clock_at_ms+2000+(unsigned)second*1000+(unsigned)phase*40;
                desktop(&s,p,0);render(&s,p,now,true);
                snprintf(name,sizeof(name),"tick-%d-%02d",rotation,second*3+phase);save(&s,p,dir,name);
            }
            hub_ui_action(&s,HUB_RETURN,7000);
            for(int i=0;i<=8;i++){desktop(&s,p,(unsigned)i);render(&s,p,7000+i*40,i==0);snprintf(name,sizeof(name),"close-%d-%02d",rotation,i);save(&s,p,dir,name);}
        }
        hub_ui_set_home(&s,true,5000,false);s.video_valid=false;hub_ui_action(&s,HUB_RETURN,5000);assert(s.home);
        s.video_valid=true;hub_ui_action(&s,HUB_RETURN,5100);assert(!s.home&&hub_ui_amount(&s,5100)==256);
        assert(hub_ui_amount(&s,5420)==0);hub_ui_advance(&s,5420);
        desktop(&s,p,0);memcpy(before,p,size*2);render(&s,p,5420,true);assert(memcmp(before,p,size*2)==0);
    }
    free(before);free(mem);puts("UI PASS: four rotations, drag/clamp, gesture ownership, sliders, modal, transparency, transitions, bounds");return 0;
}
