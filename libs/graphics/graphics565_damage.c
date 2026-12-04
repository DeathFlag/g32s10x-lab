#include "graphics565_damage.h"

#include <stdbool.h>

#include "graphics565_copy.h"

static bool clip_region(graphics565_rect_t *rect, uint32_t width, uint32_t height)
{
    if (rect->x >= width || rect->y >= height || !rect->width || !rect->height)
        return false;
    if (rect->width > width - rect->x)
        rect->width = width - rect->x;
    if (rect->height > height - rect->y)
        rect->height = height - rect->y;
    return true;
}

static graphics565_rect_t rect_union(graphics565_rect_t a, graphics565_rect_t b)
{
    const uint32_t left = a.x < b.x ? a.x : b.x;
    const uint32_t top = a.y < b.y ? a.y : b.y;
    const uint32_t a_right = a.x + a.width, b_right = b.x + b.width;
    const uint32_t a_bottom = a.y + a.height, b_bottom = b.y + b.height;
    const uint32_t right = a_right > b_right ? a_right : b_right;
    const uint32_t bottom = a_bottom > b_bottom ? a_bottom : b_bottom;
    return (graphics565_rect_t){left, top, right - left, bottom - top};
}

static bool touching(graphics565_rect_t a, graphics565_rect_t b)
{
    return a.x <= b.x + b.width && b.x <= a.x + a.width &&
           a.y <= b.y + b.height && b.y <= a.y + a.height;
}

void graphics565_damage_add(graphics565_damage_t *damage, graphics565_rect_t rect,
                            uint32_t width, uint32_t height)
{
    if (!damage || damage->count > GRAPHICS565_DAMAGE_MAX_RECTS ||
        !clip_region(&rect, width, height))
        return;
    for (size_t i = 0; i < damage->count;) {
        if (touching(damage->rects[i], rect)) {
            rect = rect_union(damage->rects[i], rect);
            damage->rects[i] = damage->rects[--damage->count];
            i = 0U;
        } else {
            ++i;
        }
    }
    if (damage->count == GRAPHICS565_DAMAGE_MAX_RECTS) {
        for (size_t i = 0; i < damage->count; ++i)
            rect = rect_union(damage->rects[i], rect);
        damage->count = 0U;
    }
    damage->rects[damage->count++] = rect;
}

static bool pixel_span(const graphics565_surface_t *surface, uintptr_t *end)
{
    const uintptr_t start = (uintptr_t)surface->pixels;
    if (!start || start % _Alignof(uint16_t) || !surface->width || !surface->height ||
        surface->stride < surface->width)
        return false;
    const uint32_t rows = surface->height - 1U;
    if (rows && surface->stride > (SIZE_MAX - surface->width) / rows)
        return false;
    const size_t pixels = (size_t)rows * surface->stride + surface->width;
    if (pixels > surface->pixel_count || pixels > (UINTPTR_MAX - start) / sizeof(uint16_t))
        return false;
    *end = start + pixels * sizeof(uint16_t);
    return true;
}

static size_t copy_region(const graphics565_surface_t *dst, const graphics565_surface_t *src,
                          graphics565_rect_t rect)
{
    uint16_t *out = dst->pixels + (size_t)rect.y * dst->stride + rect.x;
    const uint16_t *in = src->pixels + (size_t)rect.y * src->stride + rect.x;
    const size_t pixels = (size_t)rect.width * rect.height;
    if (rect.width == dst->stride && rect.width == src->stride) {
        graphics565_copy_disjoint(out, in, pixels);
        return pixels;
    }
    for (uint32_t y = 0; y < rect.height; ++y) {
        graphics565_copy_disjoint(out + (size_t)y * dst->stride,
                                  in + (size_t)y * src->stride, rect.width);
    }
    return pixels;
}

int graphics565_damage_copy(const graphics565_surface_t *destination,
                            const graphics565_surface_t *background,
                            const graphics565_damage_t *damage, size_t *pixels_restored)
{
    if (pixels_restored)
        *pixels_restored = 0;
    if (!destination || !background || (damage && damage->count > GRAPHICS565_DAMAGE_MAX_RECTS))
        return GRAPHICS565_INVALID;

    const graphics565_surface_t dst = *destination, src = *background;
    uintptr_t dst_end, src_end;
    if (dst.width != src.width || dst.height != src.height ||
        !pixel_span(&dst, &dst_end) || !pixel_span(&src, &src_end) ||
        ((uintptr_t)dst.pixels < src_end && (uintptr_t)src.pixels < dst_end))
        return GRAPHICS565_INVALID;

    graphics565_damage_t clipped = {0};
    if (damage) {
        for (size_t i = 0; i < damage->count; ++i)
            graphics565_damage_add(&clipped, damage->rects[i], dst.width, dst.height);
    } else {
        clipped.rects[clipped.count++] = (graphics565_rect_t){0, 0, dst.width, dst.height};
    }

    size_t copied = 0;
    for (size_t i = 0; i < clipped.count; ++i)
        copied += copy_region(&dst, &src, clipped.rects[i]);
    if (pixels_restored)
        *pixels_restored = copied;
    return GRAPHICS565_OK;
}
