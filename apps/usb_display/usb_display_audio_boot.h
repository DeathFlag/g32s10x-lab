#ifndef USB_DISPLAY_AUDIO_BOOT_H
#define USB_DISPLAY_AUDIO_BOOT_H
#include <stdint.h>
#include "usb_display_audio_pcm.h"

/* Signed PCM near negative full scale means a near-LOW PWM duty, NOT a
 * full-scale alternating audio signal. A few clock ticks remain high so
 * FST_WAVE can occur. PC07 also powers the filter's AND gate: establish the
 * shared rail near LOW, then raise its DC bias smoothly to digital silence.
 * These samples bypass FIR/gain and are never mixed with host PCM. */
#define USB_AUDIO_BOOT_LOW (-32704)
#define USB_AUDIO_BOOT_HOLD (USB_AUDIO_RATE*60U/1000U)
#define USB_AUDIO_BOOT_RAMP (USB_AUDIO_RATE*240U/1000U)
#define USB_AUDIO_BOOT_SETTLE (USB_AUDIO_RATE*60U/1000U)
#define USB_AUDIO_BOOT_FRAMES (USB_AUDIO_BOOT_HOLD+USB_AUDIO_BOOT_RAMP+USB_AUDIO_BOOT_SETTLE)

static inline int16_t usb_audio_boot_sample(uint32_t position)
{
    if(position<USB_AUDIO_BOOT_HOLD)return USB_AUDIO_BOOT_LOW;
    position-=USB_AUDIO_BOOT_HOLD;
    if(position>=USB_AUDIO_BOOT_RAMP)return 0;
    /* Cubic smoothstep 3t^2-2t^3: zero slope at both ends. Q20 t,
     * Q40 polynomial; the largest multiply is below 2^61. */
    uint64_t t=(uint64_t)position*1048576U/USB_AUDIO_BOOT_RAMP;
    uint64_t smooth=(t*t*(3145728U-2U*t)+524288U)>>20;
    int32_t rise=(int32_t)((smooth*(uint32_t)(-USB_AUDIO_BOOT_LOW)+(1ULL<<39))>>40);
    return (int16_t)(USB_AUDIO_BOOT_LOW+rise);
}
#endif
