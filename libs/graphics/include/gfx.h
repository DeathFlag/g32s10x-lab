#ifndef GFX_H
#define GFX_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#define GFX_API_VERSION 0x0200u

typedef enum {
    GFX_FMT_INVALID, GFX_FMT_RGB565, GFX_FMT_A8, GFX_FMT_NV12,
    GFX_FMT_ARGB8888, GFX_FMT_XRGB8888
} gfx_format_t;
typedef struct {
    void *data;
    size_t bytes, stride; /* bytes, including any row padding */
} gfx_plane_t;
typedef struct {
    gfx_format_t pixel_format;
    uint32_t width, height;
    gfx_plane_t planes[2]; /* NV12 = Y + interleaved UV */
} gfx_surface_t;
typedef struct { uint32_t x, y, width, height; } gfx_rect_t;
#define GFX_MAX_DAMAGE 48U
typedef struct { size_t count; gfx_rect_t rects[GFX_MAX_DAMAGE]; } gfx_damage_t;

static inline bool gfx_plane_valid(gfx_plane_t p, size_t row, size_t height, unsigned align)
{
    uintptr_t address = (uintptr_t)p.data;
    return align && address && row && height && !(address % align) && !(p.stride % align) &&
           p.stride >= row && p.bytes >= row && p.bytes <= UINTPTR_MAX-address &&
           height-1 <= (p.bytes-row)/p.stride;
}

static inline bool gfx_surface_valid(const gfx_surface_t *s)
{
    if (!s || !s->width || !s->height) return false;
    unsigned unit;
    switch (s->pixel_format) {
    case GFX_FMT_A8: unit = 1; break;
    case GFX_FMT_RGB565: unit = 2; break;
    case GFX_FMT_NV12: {
        const gfx_plane_t a = s->planes[0], b = s->planes[1];
        return !((s->width | s->height) & 1u) &&
               gfx_plane_valid(a, s->width, s->height, 1) &&
               gfx_plane_valid(b, s->width, s->height/2, 1) &&
               ((uintptr_t)a.data+a.bytes <= (uintptr_t)b.data ||
                (uintptr_t)b.data+b.bytes <= (uintptr_t)a.data);
    }
    default: return false;
    }
    return s->width <= SIZE_MAX / unit &&
           gfx_plane_valid(s->planes[0], (size_t)s->width*unit, s->height, unit);
}
#endif
