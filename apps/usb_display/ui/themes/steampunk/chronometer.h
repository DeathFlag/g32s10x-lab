#ifndef STEAM_CHRONOMETER_H
#define STEAM_CHRONOMETER_H
#include "ui/core/hub_draw.h"
/* Angles are Q16 turns, zero at twelve o'clock. */
typedef struct { unsigned hour,minute,second; bool valid,pm; } steam_clock_time_t;
steam_clock_time_t steam_clock_time(const hub_ui_t*,uint32_t now);
steam_clock_time_t steam_clock_display_time(const hub_ui_t*,uint32_t now);
void steam_clock_paths(const hub_ui_t *,const uint16_t turns[3],hub_point_q8_t paths[3][2]);
void steam_clock_face(hub_canvas_t*);
void steam_clock_hands(hub_canvas_t*,uint32_t now);
hub_rect_t steam_clock_bounds(const hub_ui_t *,uint32_t);
hub_point_q8_t steam_polar(int,int,int,unsigned);
unsigned steam_bearing(int dx,int dy);
#endif
