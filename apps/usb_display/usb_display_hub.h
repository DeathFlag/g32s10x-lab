#ifndef USB_DISPLAY_HUB_H
#define USB_DISPLAY_HUB_H
#include "fb.h"
#include "hub_ui.h"
#include "usb_display_frame.h"
#include "ui/core/hub_music.h"
void usb_hub_music_packet(const uint8_t *p,uint32_t size);
error_code_t usb_hub_start(fb_handle_t *fb, uint16_t w, uint16_t h);
/* Only after fb_disable completes, and after the touch/RX/media threads join. */
void usb_hub_stop(void);
void usb_hub_invalidate_video(void);
/* Media worker only. Switch to owned UI buffers and retire all old video scanout.
 * On error the caller MUST retain old buffers; never power-cycle the panel. */
error_code_t usb_hub_prepare_config(void);
void usb_hub_command(uint8_t cmd, uint8_t val);
void usb_hub_stream_stop(void);
void usb_hub_stream_start(void);
void usb_hub_note_video(void);
bool usb_hub_video_live(void);
bool usb_hub_video_expired(void);
/* Called by the sole display owner (media worker), independent of RX/touch. */
bool usb_hub_video(fb_layer_config_t *cfg);
bool usb_hub_video_rgb(fb_layer_config_t *cfg, const uint16_t *base,
                       usb_display_rgb_slot_t *slot, bool patch);
void usb_hub_accept_video(const fb_layer_config_t *cfg, bool hidden);
const void *usb_hub_take_restored_video(bool *failed);
void usb_hub_tick(void);
bool usb_hub_music_has_live_motion(void);
typedef enum { USB_HUB_TOUCH_PC, USB_HUB_TOUCH_LOCAL, USB_HUB_TOUCH_WAIT } usb_hub_touch_route_t;
/* First finger only. WAIT defers a narrow edge contact until its direction is
 * known. If it returns to PC, replay the original reports in order. */
usb_hub_touch_route_t usb_hub_route_touch(bool down,int x,int y);
bool usb_hub_touch(bool down, int x, int y);
bool usb_hub_set_theme(const char *id);
bool usb_hub_set_orb(int mode);
uint8_t usb_hub_get_rotation(void);
void usb_hub_print_status(void);
#endif
