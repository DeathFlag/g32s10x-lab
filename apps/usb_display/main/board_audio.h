#ifndef USB_DISPLAY_BOARD_AUDIO_H
#define USB_DISPLAY_BOARD_AUDIO_H
#include "im_audio_device.h"
#include "im_error.h"
/* SDK Audio Core looks for application board declarations in app/main/. */
error_code_t board_audio_register(void);
const board_audio_config_t *board_audio_config_get(void);
#endif
