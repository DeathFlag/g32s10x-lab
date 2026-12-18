#ifndef STEAM_BACKDROP_H
#define STEAM_BACKDROP_H

#include "ui/core/hub_draw.h"

enum {
    STEAM_PANEL_W = 480,
    STEAM_PANEL_H = 854,
    STEAM_TILE_W = 32,
    STEAM_TILE_H = 16,
    STEAM_TILE_COLS = 15,
    STEAM_TILE_ROWS = 54
};

/* Full native RGB565 photographic plates decoded once per rotation via
 * hardware JPEGD (~3 ms) into the shared hub_theme_workspace union. */
typedef struct {
    _Alignas(16) uint16_t home[STEAM_PANEL_W * STEAM_PANEL_H];
    _Alignas(16) uint16_t modal[STEAM_PANEL_W * STEAM_PANEL_H];
    int modal_rotation;
} steam_backdrop_t;

bool steam_backdrop_decode_home(uint8_t rotation, uint16_t *dst_native);
unsigned steam_backdrop_save(const uint16_t *src_native);
void steam_backdrop_copy(const hub_canvas_t *c, hub_rect_t native);
bool steam_backdrop_blit_modal(hub_canvas_t *c, hub_rect_t modal_rect);
void steam_backdrop_reset(void);

#endif
