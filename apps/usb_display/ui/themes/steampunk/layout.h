#ifndef STEAM_LAYOUT_H
#define STEAM_LAYOUT_H

#include "ui/core/hub_draw.h"

#define STEAM_GAUGES 3
#define STEAM_BUTTONS 9

typedef struct {
    int clock_x,clock_y,clock_r;
    hub_rect_t mechanism,gauges;
    int title_x,title_y,footer_y;
    int gear_x[4],gear_y,balance_x,tube_x[2];
    int gauge_x[STEAM_GAUGES],gauge_y;
} steam_layout_t;

const steam_layout_t *steam_layout(const hub_ui_t *);
const hub_button_t *steam_home_buttons(const hub_ui_t *);
hub_rect_t steam_mute_rect(const hub_ui_t *);
bool steam_clip(hub_canvas_t *,hub_rect_t);
void steam_label(hub_canvas_t *,int,int,const char *,int,uint32_t);
void steam_title(hub_canvas_t *,int,int,bool regulator);
void steam_screw(hub_canvas_t *,int,int);
#endif
