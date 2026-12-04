#ifndef GRAPHICS565_DAMAGE_H
#define GRAPHICS565_DAMAGE_H

#include "graphics565.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GRAPHICS565_DAMAGE_MAX_RECTS 48U

typedef struct {
    size_t count;
    graphics565_rect_t rects[GRAPHICS565_DAMAGE_MAX_RECTS];
} graphics565_damage_t;

/*
 * Zero-initialize the list. Use the same surface bounds for each addition.
 * Clip to those bounds and conservatively merge touching rectangles. If the
 * list fills, keep a bounding rectangle for all accumulated damage.
 */
void graphics565_damage_add(graphics565_damage_t *damage, graphics565_rect_t rect,
                            uint32_t width, uint32_t height);

/*
 * Copy clipped regions between disjoint, equally sized surfaces while leaving
 * row padding intact. NULL damage means a full copy. An empty list is a no-op.
 * pixels_restored, when supplied, receives the number of pixels copied after
 * clipping and coalescing.
 */
int graphics565_damage_copy(const graphics565_surface_t *destination,
                            const graphics565_surface_t *background,
                            const graphics565_damage_t *damage, size_t *pixels_restored);

#ifdef __cplusplus
}
#endif

#endif
