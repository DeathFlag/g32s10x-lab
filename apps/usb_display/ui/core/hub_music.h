#ifndef HUB_MUSIC_H
#define HUB_MUSIC_H
#include "hub_ui.h"
#define HUB_MUSIC_TYPE 0x70U
#define HUB_MUSIC_LIMIT (3U*1024U*1024U)
#define HUB_MUSIC_LINES 256U
/* All calls belong to the display RX owner, including render and release. */
void hub_music_reset(void);
bool hub_music_receive(const uint8_t *p,uint32_t size,uint32_t now);
uint32_t hub_music_sequence(void);
uint32_t hub_music_memory(void);
uint32_t hub_music_errors(void);
int hub_music_buttons(const hub_ui_t *s,hub_button_t out[16]);
void hub_music_render(const hub_ui_t *s,uint16_t *out,uint32_t now);
#endif
