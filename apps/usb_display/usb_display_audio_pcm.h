#ifndef USB_DISPLAY_AUDIO_PCM_H
#define USB_DISPLAY_AUDIO_PCM_H
#include <stddef.h>
#include <stdint.h>

#define USB_AUDIO_RATE 48000U
/* 256 mono S16 frames = 512 B, aligned to every G32 PDMA cache line. */
#define USB_AUDIO_PERIOD 256U
#define USB_AUDIO_DMA_TARGET (2U * USB_AUDIO_PERIOD)
#define USB_AUDIO_QUEUE_TARGET (4U * USB_AUDIO_PERIOD)
#define USB_AUDIO_FIFO_FRAMES 4096U
#define USB_AUDIO_FIR_TAPS 32U
#define USB_AUDIO_FIR_LEFT 15U
#define USB_AUDIO_FIR_RIGHT 16U
/* Reserve past samples; mirror the prefix so each FIR window is contiguous. */
#define USB_AUDIO_FIFO_CAPACITY (USB_AUDIO_FIFO_FRAMES-USB_AUDIO_FIR_LEFT)
#define USB_AUDIO_TAIL_FRAMES 240U
#define USB_AUDIO_SILENCE_REARM (USB_AUDIO_RATE / 10U)

/* Worker-owned state: stereo S16LE USB -> mono PWMA, bounded clock adaptation. */
typedef struct {
    int16_t samples[USB_AUDIO_FIFO_FRAMES+USB_AUDIO_FIR_TAPS-1U];
    uint32_t head, count, phase;
    int32_t correction, gain;
    int32_t master_target, master_gain;
    uint8_t master_enabled;
    int32_t last_output, tail_start;
    uint32_t tail_left, silent_frames;
    uint8_t partial[4], partial_count;
    uint64_t input_frames, output_frames, dropped_frames;
    uint64_t overflow_frames, reset_discard_frames, limited_frames;
    uint32_t output_peak;
} usb_audio_pcm_t;

void usb_audio_pcm_reset(usb_audio_pcm_t *pcm);
void usb_audio_pcm_push(usb_audio_pcm_t *pcm, const uint8_t *data, size_t bytes);
void usb_audio_pcm_silence(usb_audio_pcm_t *pcm, int16_t *out, uint32_t frames);
uint32_t usb_audio_pcm_render(usb_audio_pcm_t *pcm, int16_t *out,
                              uint32_t frames, uint32_t dma_queued);
#if defined(HUB_BENCH) || defined(USB_AUDIO_FIR_VECTOR_TEST)
uint32_t usb_audio_pcm_render_scalar(usb_audio_pcm_t *pcm, int16_t *out,
                                     uint32_t frames, uint32_t dma_queued);
#endif
#endif
