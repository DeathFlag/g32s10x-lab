#ifndef MOUNTAIN_RENDER_H
#define MOUNTAIN_RENDER_H

#include "graphics3d.h"
#include "mountain_sim.h"
#include <stdint.h>

typedef struct {
    uint32_t sky_us;
    uint32_t geom_us;
    uint32_t raster_us;
    uint32_t fx_us;
    uint32_t ui_us;
    uint32_t terrain_us, contacts_us, model_raster_us;
    graphics3d_stats_t raster;
} mountain_render_stats_t;

uint32_t mountain_now_us(void);

int mountain_render(uint16_t *pixels, uint32_t stride, const mountain_sim_t *sim,
                    mountain_render_stats_t *stats);

/* Touch hit-testing for minimal HUD, piano bar, and drawing questionnaire.
 * Returns true if the tap was consumed by UI. */
int mountain_pick_artefact(const mountain_sim_t *sim, unsigned x, unsigned y);
bool mountain_place_artefact(mountain_sim_t *sim, unsigned index, unsigned x, unsigned y);
bool mountain_sun_drag(mountain_sim_t *sim, unsigned x, unsigned y, bool captured);
bool mountain_ui_tap(mountain_sim_t *sim, unsigned x, unsigned y);

#endif
