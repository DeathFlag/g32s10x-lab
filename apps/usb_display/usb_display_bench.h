#ifndef USB_DISPLAY_BENCH_H
#define USB_DISPLAY_BENCH_H

#include "hub_ui.h"
#include "fb.h"

const uint16_t *usb_hub_bench_acquire(hub_ui_t *frame);
bool usb_hub_bench_request_video(void);
const uint16_t *usb_hub_bench_video_snapshot(hub_ui_t *frame);
void usb_hub_bench_release(void);
bool usb_hub_bench_touch(int x,int y);
int usb_hub_bench_point(bool down,int x,int y);
bool usb_hub_bench_theme(const char *id);
void usb_display_bench_video(const fb_layer_config_t *frame, uint32_t sequence, bool rectangle);
int usb_display_bench_command(int argc,char **argv);
#endif
