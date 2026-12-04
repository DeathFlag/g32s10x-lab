#ifndef HUB_THEME_BALL_H
#define HUB_THEME_BALL_H
#include <stdint.h>
#include <stdlib.h>
/* Shared footprint; brass pocket-watch bezel and amber hands. */
static inline uint32_t hub_theme_ball_color(int x,int y,int radius)
{
    int d=x*x+y*y;
    if(d>(radius-7)*(radius-7)){
        int light=100-x-2*y;
        if(d>(radius-2)*(radius-2))light=light/2;
        else if(d>(radius-5)*(radius-5)&&(abs(x)+abs(y))%4==0)light=light*2/3;
        if(light<25)light=25;
        if(light>190)light=190;
        unsigned r=(unsigned)(light+35),g=(unsigned)(light*3/4+15),b=(unsigned)(light/3+10);
        return (r<<16)|(g<<8)|b;
    }
    if((abs(x)<2&&y>-12&&y<3)||(abs(y-x/2)<2&&x>=0&&x<11))return 0xd6bc8e;
    if(d<12)return 0xe9c483;
    if(d>210&&d<255&&(abs(x)<2||abs(y)<2||abs(abs(x)-abs(y))<2))return 0x8e7955;
    return y<0?0x292823:0x141812;
}
#endif
