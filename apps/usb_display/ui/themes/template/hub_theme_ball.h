#ifndef HUB_THEME_BALL_H
#define HUB_THEME_BALL_H
#include <stdint.h>
static inline uint32_t hub_theme_ball_color(int x,int y,int r)
{
    if(x*x+y*y>(r-2)*(r-2))return 0x7DDCD5;
    return (x>=-2&&x<=2)||(y>=-2&&y<=2)?0xE6F5F2:0x182B35;
}
#endif
