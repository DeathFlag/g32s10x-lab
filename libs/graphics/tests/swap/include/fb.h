#ifndef MOCK_FB_H
#define MOCK_FB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct fb_handle fb_handle_t;

typedef enum {
    FB_LAYER_SOURCE_MEMORY,
    FB_LAYER_SOURCE_OTHER,
} fb_layer_source_t;

typedef enum {
    FB_PIXEL_FORMAT_RGB565,
    FB_PIXEL_FORMAT_OTHER,
} fb_pixel_format_t;

typedef struct {
    uint16_t *fb_mem;
    uint32_t frame_count;
    fb_pixel_format_t format;
    uint32_t width, height;
    uint32_t bytes_per_line, bytes_per_frame;
} fb_info_t;

int fb_disable(fb_handle_t *handle);
int fb_is_enabled(fb_handle_t *handle, bool *enabled);
int fb_get_input_source(fb_handle_t *handle, fb_layer_source_t *source);
int fb_get_info(fb_handle_t *handle, fb_info_t *info);
int fb_pan_display(fb_handle_t *handle, uint32_t slot);
int fb_get_frame_end_count(fb_handle_t *handle, uint64_t *frames);

#endif
