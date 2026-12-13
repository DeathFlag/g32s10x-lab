#ifndef HUB_GLASS_H
#define HUB_GLASS_H
#include "ui/core/hub_draw.h"
typedef struct {
    uint32_t background,shade,tint;
    unsigned home_alpha,shade_alpha,tint_alpha,corner;
} hub_glass_style_t;
/* Native 480x854 cache; settings width <= 560, corner <= 14. The padded
 * quarter-size blur must fit HUB_BACK_W * HUB_BACK_H samples.
 * Same RX-owner scratch and 5 Hz cache policy as the validated renderer. */
bool hub_glass_prepare_home(const hub_ui_t*,const uint16_t*,uint16_t*,const hub_glass_style_t*);
void hub_glass_frost(hub_canvas_t*,hub_rect_t,const hub_glass_style_t*);
bool hub_glass_prepare_settings(hub_canvas_t*,hub_rect_t,hub_settings_cache_t*,uint32_t,const hub_glass_style_t*);
void hub_glass_settings_tile(hub_canvas_t*,hub_rect_t,const hub_settings_cache_t*,const hub_glass_style_t*);
#endif
