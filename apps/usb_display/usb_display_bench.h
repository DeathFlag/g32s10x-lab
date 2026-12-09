#ifndef USB_DISPLAY_BENCH_H
#define USB_DISPLAY_BENCH_H

#include "hub_ui.h"

const uint16_t *usb_hub_bench_acquire(hub_ui_t *frame);
void usb_hub_bench_release(void);
bool usb_hub_bench_touch(int x,int y);
int usb_display_bench_command(int argc,char **argv);
#endif
