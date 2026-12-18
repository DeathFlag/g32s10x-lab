#ifndef HUB_THEME_BALL_H
#define HUB_THEME_BALL_H
#include <stdint.h>
#include <stdlib.h>
/* AETHER 5.0 Swiss Obsidian & Champagne floating watch bezel orb with ruby pivot. */
static inline uint32_t hub_theme_ball_color(int x,int y,int radius)
{
    int d=x*x+y*y;
    if(d>(radius-6)*(radius-6)){
        if(d>(radius-2)*(radius-2))return 0xc6a66c;
        int light=92-x-2*y;
        if(light<28)light=28;
        if(light>160)light=160;
        return ((uint32_t)(light*3/8)<<16)|((uint32_t)(light*4/9)<<8)|(uint32_t)(light*5/9);
    }
    if(d<10)return 0xe42c5c;
    if(d<22)return 0xe8cb8c;
    if((abs(x)<2&&y>-11&&y<3)||(abs(y-x/2)<2&&x>=0&&x<11))return 0xf0f4fa;
    if(d>195&&d<240&&(abs(x)<2||abs(y)<2||abs(abs(x)-abs(y))<2))return 0xc8aa70;
    return y<0?0x131822:0x0a0d12;
}
#endif
