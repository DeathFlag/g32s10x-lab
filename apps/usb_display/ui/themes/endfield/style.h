#ifndef ENDFIELD_STYLE_H
#define ENDFIELD_STYLE_H
#include "ui/core/hub_render.h"
#include "ui/widgets/hub_glass.h"
#define BG 0x182322U
#define PANEL 0x293633U
#define INK 0x101B19U
#define WHITE 0xE5E8D9U
#define MUTED 0x89978BU
#define YELLOW 0xE2EA36U

void endfield_mark(hub_canvas_t *,int cx,int cy,const char *,int height,uint32_t);
extern const hub_glass_style_t endfield_glass;
void endfield_render_home(hub_canvas_t *,uint32_t,const uint16_t *,hub_retained_frame_t *);
hub_rect_t endfield_segment(const hub_ui_t *,bool current);

enum { STRIPE_PITCH=52, STRIPES_PER_ROW=(480+STRIPE_PITCH-1)/STRIPE_PITCH,
       STRIPE_POSITIONS=854*STRIPES_PER_ROW };
/* The old stripe's clean RGB565 pixel is adjacent to its tinted counterpart. */
typedef struct { uint16_t base,stripe; } stripe_pair_t;
typedef struct {
    _Alignas(16) uint16_t chassis[HUB_SETTINGS_PIXELS];
    _Alignas(16) stripe_pair_t stripe_rows[STRIPE_PITCH][STRIPE_POSITIONS];
} endfield_backdrop_t;
#endif
