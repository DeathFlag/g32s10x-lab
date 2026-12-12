#ifndef USB_DISPLAY_FRAME_H
#define USB_DISPLAY_FRAME_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* One generation of offset-addressed chunks. Sequential transfers need no
 * bitmap operations. Enable the bitmap only on the first gap in a frame. */
typedef struct {
    uint32_t prefix;
    uint32_t end;
    bool sparse;
} usb_display_coverage_t;

/* Rectangles are half-open and address the already-rotated panel raster. */
typedef struct {
    uint16_t x, y, width, height;
} usb_display_rect_t;

typedef struct {
    usb_display_rect_t damage;
    usb_display_rect_t orb;
    usb_display_rect_t toast;
    uint8_t brightness;
    bool valid;
} usb_display_rgb_slot_t;

static inline void usb_display_add_damage(usb_display_rect_t *damage, usb_display_rect_t rect)
{
    if (damage->width == 0U) {
        *damage = rect;
        return;
    }
    unsigned x0 = damage->x < rect.x ? damage->x : rect.x;
    unsigned y0 = damage->y < rect.y ? damage->y : rect.y;
    unsigned x1 = damage->x + damage->width;
    unsigned y1 = damage->y + damage->height;
    if (x1 < rect.x + rect.width) x1 = rect.x + rect.width;
    if (y1 < rect.y + rect.height) y1 = rect.y + rect.height;
    *damage = (usb_display_rect_t){x0, y0, x1 - x0, y1 - y0};
}

static inline bool usb_display_rect_valid(const usb_display_rect_t *rect, uint32_t width,
                                          uint32_t height, uint32_t area_pct)
{
    return rect->width != 0U && rect->height != 0U &&
           (uint32_t)rect->x + rect->width <= width &&
           (uint32_t)rect->y + rect->height <= height &&
           (uint64_t)rect->width * rect->height * 100U < (uint64_t)width * height * area_pct;
}

static inline void usb_display_blit_rect(uint8_t *dest, uint32_t stride,
                                        const uint8_t *pixels, const usb_display_rect_t *rect)
{
    uint32_t length = (uint32_t)rect->width * 2U;
    dest += (uint32_t)rect->y * stride + (uint32_t)rect->x * 2U;
    for (uint32_t row = 0; row < rect->height; row++) {
        memcpy(dest + row * stride, pixels + row * length, length);
    }
}

static inline void usb_display_cover(usb_display_coverage_t *frame, uint8_t *map,
                                    uint32_t map_bytes, uint32_t offset, uint32_t end)
{
    if (end > frame->end) frame->end = end;
    if (!frame->sparse && offset <= frame->prefix) {
        frame->prefix = frame->end;
        return;
    }
    if (!frame->sparse) {
        memset(map, 0, map_bytes);
        frame->sparse = true;
    }
    if (offset < frame->prefix) offset = frame->prefix;
    while (offset < end && (offset & 7U)) {
        map[offset / 8U] |= 1U << (offset & 7U);
        offset++;
    }
    if (offset >= end) return;
    uint32_t bytes = (end - offset) / 8U;
    memset(map + offset / 8U, 0xff, bytes);
    offset += bytes * 8U;
    while (offset < end) {
        map[offset / 8U] |= 1U << (offset & 7U);
        offset++;
    }
}

static inline bool usb_display_covered(const usb_display_coverage_t *frame,
                                       const uint8_t *map)
{
    if (!frame->sparse) return true;
    uint32_t offset = frame->prefix;
    while (offset < frame->end && (offset & 7U)) {
        if (!(map[offset / 8U] & (1U << (offset & 7U)))) return false;
        offset++;
    }
    while (frame->end - offset >= 8U) {
        if (map[offset / 8U] != 0xffU) return false;
        offset += 8U;
    }
    while (offset < frame->end) {
        if (!(map[offset / 8U] & (1U << (offset & 7U)))) return false;
        offset++;
    }
    return true;
}

/* AF permits padding after a JPEG. The common exact-length case is O(1).
 * When looking for an earlier EOI, skip header segments before the scan so
 * an embedded thumbnail's EOI cannot complete a truncated outer image. */
static inline bool usb_display_jpeg_complete(const uint8_t *jpeg, uint32_t size)
{
    if (size < 4U || jpeg[0] != 0xffU || jpeg[1] != 0xd8U) return false;
    if (jpeg[size - 2U] == 0xffU && jpeg[size - 1U] == 0xd9U) return true;
    uint32_t pos = 2U;
    while (size - pos >= 4U && jpeg[pos++] == 0xffU) {
        while (pos < size && jpeg[pos] == 0xffU) pos++;
        if (size - pos < 3U) break;
        uint8_t marker = jpeg[pos++];
        uint32_t length = ((uint32_t)jpeg[pos] << 8) | jpeg[pos + 1U];
        if (length < 2U || length > size - pos) break;
        pos += length;
        if (marker != 0xdaU) continue;
        const uint8_t *end = jpeg + size - 1U;
        const uint8_t *scan = jpeg + pos;
        while (scan < end) {
            scan = memchr(scan, 0xff, (size_t)(end - scan));
            if (scan == NULL) break;
            if (*++scan == 0xd9U) return true;
        }
        break;
    }
    return false;
}

#endif
