#ifndef STEAM_CHRONOMETER_H
#define STEAM_CHRONOMETER_H
#include "ui/core/hub_draw.h"
/* Theme-owned component: no dependency on the Endfield nixie widget. */
typedef struct { unsigned hour,minute,second; bool valid,pm; } steam_clock_time_t;
steam_clock_time_t steam_clock_time(const hub_ui_t*,uint32_t now);
void steam_clock_face(hub_canvas_t*);
void steam_clock_hands(hub_canvas_t*,uint32_t now);
#endif
