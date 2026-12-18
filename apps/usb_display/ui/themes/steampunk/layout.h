#ifndef STEAM_LAYOUT_H
#define STEAM_LAYOUT_H

#include "ui/core/hub_draw.h"
#include "hub_theme_config.h"

enum { STEAM_GAUGES = 3, STEAM_BUTTONS = 9 + HUB_THEME_BUNDLE };

typedef struct {
    int clock_x, clock_y, clock_r;
    hub_rect_t aperture, mechanism, crank, gauges;
    int title_x, title_y, footer_y;
    int gauge_x[STEAM_GAUGES];
} steam_layout_t;

const steam_layout_t *steam_layout(const hub_ui_t *);
const hub_button_t *steam_home_buttons(const hub_ui_t *);
hub_rect_t steam_close_rect(const hub_ui_t *);
hub_rect_t steam_mute_rect(const hub_ui_t *);
hub_rect_t steam_orb_rect(const hub_ui_t *);
hub_rect_t steam_segment(const hub_ui_t *, bool current);
bool steam_clip(hub_canvas_t *, hub_rect_t);
void steam_chinese(hub_canvas_t *, int x, int y, const char *, uint32_t);
#endif
