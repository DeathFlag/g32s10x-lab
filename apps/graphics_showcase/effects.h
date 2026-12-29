#ifndef SHOWCASE_EFFECTS_H
#define SHOWCASE_EFFECTS_H

#include <stdint.h>

#include "graphics565_damage.h"

enum { SHOWCASE_FX_WIDTH = 480, SHOWCASE_FX_HEIGHT = 854, SHOWCASE_FX_MAX_LIGHTS = 24 };

typedef struct {
    int16_t x, y;
    uint8_t strength;
    uint8_t warm;
} showcase_fx_light_t;

typedef enum {
    SHOWCASE_FX_CPU = 0,
    SHOWCASE_FX_ACCEL = 1,
} showcase_fx_backend_t;

typedef struct {
    uint32_t submit_us, collect_us, composite_us;
    unsigned light_count, active_pixels;
    unsigned tnpu_completed, tnpu_missed, tnpu_applied, reason;
} showcase_fx_stats_t;

/* Phase is a logical frame index at 50 ticks/sec. The framebuffer stride is in pixels. */
void showcase_fx_background(uint16_t *pixels, unsigned stride_pixels, uint32_t phase);
void showcase_fx_background_damage(uint16_t *pixels, unsigned stride_pixels, uint32_t phase,
                                   graphics565_damage_t *damage);

/* Start the convolution before rasterization. Finish uses its result when ready
 * and uses the identical CPU filter on a missed deadline. Calls are serialized. */
void showcase_fx_begin(const showcase_fx_light_t *lights, unsigned count, uint32_t phase,
                       showcase_fx_backend_t backend);
void showcase_fx_finish(uint16_t *pixels, unsigned stride_pixels, showcase_fx_stats_t *stats);
void showcase_fx_finish_damage(uint16_t *pixels, unsigned stride_pixels, showcase_fx_stats_t *stats,
                               graphics565_damage_t *damage);

/* Call from the accelerator-owning task when releasing the renderer. Retry if
 * an outstanding accelerator operation has not completed. */
int showcase_fx_shutdown(void);

#endif
