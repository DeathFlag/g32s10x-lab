#pragma once
#if defined(CONFIG_DEVICE_LCD_TFT050_V30A05T)
#include "board_lcd.h"
#define LAB_PANEL_BACKLIGHT 1
#endif
#include "gfx.h"

static inline void hub_bind_nv12(fb_layer_config_t *cfg,uint8_t *buffer,
                                uint32_t pitch,uint32_t uv,uint32_t bytes)
{
    const gfx_surface_t s={GFX_FMT_NV12,cfg->width,cfg->height,
                           {{buffer,uv,pitch},{buffer+uv,bytes-uv,pitch}}};
    cfg->format=FB_PIXEL_FORMAT_NV12;
    cfg->y.addr=s.planes[0].data;
    cfg->y.stride_bytes=s.planes[0].stride;
    cfg->uv.addr=s.planes[1].data;
    cfg->uv.stride_bytes=s.planes[1].stride;
}

static inline void hub_bind_rgb(fb_layer_config_t *cfg,uint8_t *buffer,
                               uint32_t pitch,gfx_format_t format)
{
    const gfx_surface_t s={format,cfg->width,cfg->height,{{buffer,pitch*cfg->height,pitch}}};
    cfg->rgb.addr=s.planes[0].data;
    cfg->rgb.stride_bytes=s.planes[0].stride;
}
