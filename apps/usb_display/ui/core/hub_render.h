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
    uint32_t background_generation;
    uint16_t drift_phase;
    uint16_t motion_turn[3]; /* Prior angles for a retained dial. */
    uint32_t instrument_values[4]; /* Last displayed values in this slot. */
} hub_retained_frame_t;

#endif
