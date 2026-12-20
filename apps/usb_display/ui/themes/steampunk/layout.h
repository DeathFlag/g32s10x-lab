#ifndef STEAM_LAYOUT_H
#define STEAM_LAYOUT_H

#include "ui/core/hub_draw.h"
#include "hub_theme_config.h"

enum { STEAM_GAUGES = 3, STEAM_BUTTONS = 9 + HUB_THEME_BUNDLE };

typedef struct {
    int clock_x, clock_y, clock_r;
    hub_rect_t crank, mechanism, gauges;
    int footer_y;
    int gauge_x[STEAM_GAUGES];
    hub_rect_t modal, close, tracks[2], options[3];
} steam_layout_t;

const steam_layout_t *steam_layout(const hub_ui_t *);
const hub_button_t *steam_home_buttons(const hub_ui_t *);
bool steam_clip(hub_canvas_t *, hub_rect_t);
#endif
