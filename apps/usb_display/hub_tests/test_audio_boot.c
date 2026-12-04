#include <assert.h>
#include <stdio.h>
#include "usb_display_audio_boot.h"

int main(void)
{
    int last=USB_AUDIO_BOOT_LOW,largest_step=0;
    assert(USB_AUDIO_BOOT_FRAMES==17280U); /* 360 ms at 48 kHz. */
    for(unsigned i=0;i<USB_AUDIO_BOOT_FRAMES+512;i++){
        int v=usb_audio_boot_sample(i),step=v-last;
        assert(v>=USB_AUDIO_BOOT_LOW&&v<=0&&step>=0&&step<=5);
        if(step>largest_step)largest_step=step;
        if(i<2880)assert(v==USB_AUDIO_BOOT_LOW);
        if(i>=14400)assert(v==0);
        last=v;
    }
    assert(usb_audio_boot_sample(USB_AUDIO_BOOT_HOLD)==USB_AUDIO_BOOT_LOW);
    assert(usb_audio_boot_sample(USB_AUDIO_BOOT_HOLD+1)==USB_AUDIO_BOOT_LOW);
    assert(usb_audio_boot_sample(USB_AUDIO_BOOT_HOLD+USB_AUDIO_BOOT_RAMP-1)==0);
    assert(usb_audio_boot_sample(UINT32_MAX)==0);
    printf("Audio boot waveform PASS: near-LOW hold 60 ms, monotonic 240 ms smoothstep, zero settle 60 ms, largest S16 step=%d, no overshoot\n",largest_step);
    return 0;
}
