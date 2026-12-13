#ifndef USB_DISPLAY_INPUT_H
#define USB_DISPLAY_INPUT_H
#include <stdint.h>
#include <stdbool.h>

/* Bits correspond to MI_04 report IDs. A pointer has exactly one owner.
 * The UI owns production policy. Explicit diagnostic selection expires
 * after 1500 ms. A heartbeat never constitutes a pointer declaration. */
enum { HUB_CONSUMER=2, HUB_KEYBOARD=4, HUB_MOUSE=8, HUB_DIGITIZER=16 };
uint32_t hub_input_policy(unsigned mask,unsigned rotation);
int hub_input_tap(unsigned id,unsigned usage,unsigned mods);
bool hub_input_select(unsigned mask);
bool hub_input_event(unsigned id, bool down, unsigned x, unsigned y);
void hub_input_tick(void);
void hub_input_status(void);
void hub_input_legacy_consumer(bool enabled);
void hub_input_panel(const uint8_t report[6]);
/* 0 = legacy action, 1 = accepted, -1 = offline, -2 = queue busy. */
int hub_input_media(unsigned action);
#endif
