#ifndef HUB_JPEG_DECODE_H
#define HUB_JPEG_DECODE_H

#include <stdbool.h>
#include <stdint.h>

/* Decode a 480x854 Baseline 4:2:0 JPEG into a panel-native 480x854 RGB565 buffer.
 * On G32S107 hardware (__riscv) this runs via hardware JPEGD (~3 ms).
 * On host builds it uses a self-contained C11 baseline 4:2:0 decoder. */
bool hub_jpeg_decode_480x854_rgb565(const uint8_t *jpeg, uint32_t size, uint16_t *dst_rgb565);

#endif
