#ifndef USB_DISPLAY_VIDEO_OVERLAY_H
#define USB_DISPLAY_VIDEO_OVERLAY_H
#include "fb.h"
#include "hub_ui.h"
#include "usb_display_frame.h"

enum { USB_TOAST_WIDTH=184, USB_TOAST_HEIGHT=42,
       USB_TOAST_PATCH_BYTES=USB_TOAST_WIDTH*USB_TOAST_HEIGHT*4 };

/* Tight native snapshots include the original UV for every covered 2x2
 * block. Callers use even-aligned native NV12 coordinates. */
fb_layer_config_t usb_video_patch_view(const fb_layer_config_t *,usb_display_rect_t,const void *);
void usb_video_patch_save(const fb_layer_config_t *,usb_display_rect_t,void *);
void usb_video_patch_restore(const fb_layer_config_t *,usb_display_rect_t,const void *);

/* Media-worker only. Prepare a rotated stamp and blend it into a fresh
 * frame or the restored pixels of a paused frame. */
uint32_t usb_display_toast_prepare(const hub_ui_t *,uint8_t action,uint8_t value,unsigned opacity,bool brass);
usb_display_rect_t usb_display_toast_bounds(void);
void usb_display_toast_draw(const fb_layer_config_t *);
#endif
