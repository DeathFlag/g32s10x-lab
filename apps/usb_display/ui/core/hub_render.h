#ifndef HUB_RENDER_H
#define HUB_RENDER_H

#include "hub_ui.h"

/* The RX owner tracks one record per draw buffer. A theme may use the record
 * only after returning true from its last render into that buffer. */
typedef struct {
    bool valid;
    uint8_t rotation,brightness;
    uint16_t button_feedback;
    hub_rect_t motion_bounds;
} hub_retained_frame_t;

bool hub_theme_render_retained(const hub_ui_t *,uint16_t *,uint32_t,hub_retained_frame_t *);
unsigned hub_theme_frame_period(const hub_ui_t *,uint32_t);
#endif
