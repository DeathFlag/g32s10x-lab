#ifndef USB_DISPLAY_AUDIO_H
#define USB_DISPLAY_AUDIO_H
#include "im_error.h"
#include <stdbool.h>
#include <stdint.h>
#include "usb_display_uac_compat.h"
USB_DISPLAY_UAC_PARAMS;
USB_DISPLAY_UAC_PARAMS *usb_display_audio_params(void);
error_code_t usb_display_audio_start(void);
/* Bounded task-context wait, before USB enumeration; failure does not stop video. */
bool usb_display_audio_wait_ready(uint32_t timeout_ms);
void usb_display_audio_stop(void);
/* Signed USB dB/256, not the host's default endpoint scalar. */
int16_t usb_display_gain(bool *muted);
void usb_display_gain_set(unsigned level);
void usb_display_gain_toggle(void);
void usb_display_audio_print_status(void);
/* Latest real PCM queued to PWMA. False after a USB stop or sample timeout. */
bool usb_display_audio_spectrum(uint8_t *levels);
#endif
