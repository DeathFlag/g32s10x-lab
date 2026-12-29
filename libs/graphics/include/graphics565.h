#ifndef GRAPHICS565_H
#define GRAPHICS565_H

#include <stddef.h>
#include <stdint.h>
#include "gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GRAPHICS565_TILE_PIXELS 4096U
#define GRAPHICS565_MAX_COMMANDS 64U

typedef enum {
    GRAPHICS565_CPU,
    GRAPHICS565_V0,
} graphics565_engine_t;

typedef enum {
    GRAPHICS565_CLEAR,
    GRAPHICS565_BLIT,
    GRAPHICS565_BLEND,
    GRAPHICS565_SPRITE,
} graphics565_op_t;

typedef enum {
    GRAPHICS565_OK = 0,
    GRAPHICS565_PENDING = 1,
    GRAPHICS565_INVALID = -1,
    GRAPHICS565_BUSY = -2,
    GRAPHICS565_UNAVAILABLE = -3,
    GRAPHICS565_FAILED = -4,
    GRAPHICS565_CANCELLED = -5,
} graphics565_status_t;

typedef struct {
    uint16_t *pixels;
    size_t pixel_count;
    uint32_t width, height, stride;
} graphics565_surface_t;

typedef struct {
    const uint8_t *pixels;
    size_t pixel_count;
    uint32_t width, height, stride;
} graphics565_alpha_t;

typedef gfx_rect_t graphics565_rect_t;

typedef enum {
    GRAPHICS565_ROTATE_0,
    GRAPHICS565_ROTATE_90,
    GRAPHICS565_ROTATE_180,
    GRAPHICS565_ROTATE_270,
} graphics565_rotation_t;

enum {
    GRAPHICS565_SPRITE_FLIP_X = 1U << 0,
    GRAPHICS565_SPRITE_FLIP_Y = 1U << 1,
    GRAPHICS565_SPRITE_KEY = 1U << 2,
};

/* Signed destination origin, clockwise quarter turns, then display-axis flips.
 * Source extents are before rotation. An optional mask shares source sampling.
 * The destination clips to the surface without changing nearest-neighbor scale. */
typedef struct {
    int32_t x, y;
    uint32_t width, height;
    uint32_t src_width, src_height;
    graphics565_rotation_t rotation;
    unsigned flags;
    uint16_t key;
} graphics565_sprite_t;

typedef struct {
    graphics565_op_t op;
    const graphics565_surface_t *dst;
    graphics565_rect_t rect;
    uint16_t color; /* CLEAR */
    const graphics565_surface_t *src; /* BLIT, BLEND, SPRITE */
    uint32_t src_x, src_y;
    uint8_t opacity; /* BLEND and SPRITE, 0 through 32 */
    const graphics565_alpha_t *mask; /* BLEND and SPRITE, optional 8-bit coverage */
    uint32_t mask_x, mask_y;
    graphics565_sprite_t sprite; /* SPRITE only. Use sprite coordinates instead of rect. */
} graphics565_command_t;

typedef struct {
#ifdef __cplusplus
    alignas(4) uint16_t base[GRAPHICS565_TILE_PIXELS];
#else
    _Alignas(4) uint16_t base[GRAPHICS565_TILE_PIXELS];
#endif
    uint16_t tint[GRAPHICS565_TILE_PIXELS], out[GRAPHICS565_TILE_PIXELS];
    uint8_t alpha[GRAPHICS565_TILE_PIXELS];
} graphics565_scratch_t;

typedef struct {
    size_t completed_commands;
    uint32_t cpu_tiles, v0_tiles;
} graphics565_stats_t;

/* Zero-initialize once. Driver-owned fields apart from read-only stats. */
typedef struct {
    const graphics565_command_t *commands;
    graphics565_scratch_t *scratch;
    size_t count, pixel_offset;
    uint32_t fence, device_ticket;
    int terminal;
    unsigned device_open;
    graphics565_stats_t stats;
} graphics565_context_t;

/*
 * Strides and buffer extents are in elements. Coordinates are pixels.
 * The driver validates the whole list before writing any output. Each
 * context accepts one batch. Keep the list, descriptors and backing storage
 * valid until the fence completes. Serialize calls per context.
 * CPU requires no scratch; V0 blends require one exclusive scratch buffer.
 */
int graphics565_submit(graphics565_context_t *ctx, const graphics565_command_t *commands,
                       size_t count, graphics565_engine_t engine,
                       graphics565_scratch_t *scratch, uint32_t *fence);

int graphics565_submit_managed(graphics565_context_t *, const graphics565_command_t *,
                               size_t, graphics565_engine_t, uint32_t *);

/* In-place RGB565 dimming. Scale is 0 through 32, where 32 keeps full color. */
int graphics565_dim(const graphics565_surface_t *surface, unsigned scale);

/* Advance at most one tile. Successful fences remain readable until next submission. */
int graphics565_poll(graphics565_context_t *ctx, uint32_t fence);

/* Release ownership. Output already completed by this batch is retained. */
int graphics565_discard(graphics565_context_t *ctx, uint32_t fence);

#ifdef __cplusplus
}
#endif

#endif
