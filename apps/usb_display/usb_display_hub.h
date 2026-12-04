#ifndef USB_DISPLAY_HUB_H
#define USB_DISPLAY_HUB_H
#include "fb.h"
#include "hub_ui.h"
#include "ui/core/hub_music.h"
void usb_hub_music_packet(const uint8_t *p,uint32_t size);
error_code_t usb_hub_start(fb_handle_t *fb, uint16_t w, uint16_t h);
/* Only after fb_disable completes, and after the touch/RX threads join. */
void usb_hub_stop(void);
void usb_hub_invalidate_video(void);
/* RX owner only. Switch to owned UI buffers and retire all old video scanout.
 * On error the caller MUST retain old buffers; never power-cycle the panel. */
error_code_t usb_hub_prepare_config(void);
void usb_hub_command(uint8_t cmd, uint8_t val);
void usb_hub_stream_stop(void);
void usb_hub_stream_start(void);
void usb_hub_note_video(void);
/* Called by the sole display owner (RX thread), never by touch/main. */
bool usb_hub_video(fb_layer_config_t *cfg);
void usb_hub_accept_video(const fb_layer_config_t *cfg, bool hidden);
const void *usb_hub_take_restored_video(void);
void usb_hub_tick(void);
/* First finger only. True consumes the entire gesture locally. */
bool usb_hub_touch(bool down, int x, int y);
void usb_hub_print_status(void);
#endif
