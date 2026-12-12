#ifndef USB_DISPLAY_SPECTRUM_H
#define USB_DISPLAY_SPECTRUM_H

#include <stdbool.h>
#include <stdint.h>

#define USB_AUDIO_SPECTRUM_BANDS 32U
#define USB_AUDIO_SPECTRUM_SAMPLES 256U
#define USB_AUDIO_SPECTRUM_PERIOD_MS 20U

/* One audio writer and one UI reader. The owner holds its critical section
 * around append/copy/reset only. Run the transform on the copied window. */
typedef struct {
    int16_t samples[USB_AUDIO_SPECTRUM_SAMPLES];
    unsigned next, count;
    uint32_t at;
} usb_audio_spectrum_window_t;

void usb_audio_spectrum_append(usb_audio_spectrum_window_t *, const int16_t *, unsigned, uint32_t);
bool usb_audio_spectrum_copy(const usb_audio_spectrum_window_t *, int16_t *, uint32_t);
void usb_audio_spectrum_compute(const int16_t *, uint8_t *);

#ifdef USB_AUDIO_SPECTRUM_VECTOR_TEST
void usb_audio_spectrum_compute_scalar(const int16_t *, uint8_t *);
#endif
#endif
