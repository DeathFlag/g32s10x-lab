#ifndef MOUNTAIN_AUDIO_H
#define MOUNTAIN_AUDIO_H
#include <stdint.h>
void mountain_audio_start(void);
void mountain_audio_environment(unsigned wind, unsigned rain, unsigned muted);
void mountain_audio_note(uint8_t key);
void mountain_audio_status(void);
#endif
