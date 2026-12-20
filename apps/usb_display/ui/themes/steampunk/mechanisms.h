#ifndef STEAM_MECHANISMS_H
#define STEAM_MECHANISMS_H

#include "layout.h"

typedef struct {
    uint32_t last_ms;
    uint16_t mesh_ms,beat_ms,escape_ms;
    int position[STEAM_GAUGES],velocity[STEAM_GAUGES];
    unsigned gauge_remainder_ms;
    bool initialized;
} steam_motion_t;

void steam_motion_update(steam_motion_t *,const hub_ui_t *,uint32_t);
unsigned steam_gear_phase(uint32_t,unsigned,bool);
unsigned steam_balance_turn(const steam_motion_t *);
void steam_mechanisms_face(hub_canvas_t *);
void steam_mechanisms_draw(hub_canvas_t *,const steam_motion_t *);
void steam_gauges_face(hub_canvas_t *);
uint32_t steam_gauge_value(const hub_ui_t *,const steam_motion_t *,unsigned index);
hub_rect_t steam_gauge_rect(const hub_ui_t *,unsigned index);
void steam_gauge_draw(hub_canvas_t *,unsigned index,uint32_t value);
#endif
