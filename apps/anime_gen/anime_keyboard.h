#ifndef ANIME_KEYBOARD_H
#define ANIME_KEYBOARD_H

#include "lvgl.h"

void anime_keyboard_open(lv_obj_t *target,void (*preview)(void));
int anime_keyboard_active(void);

#endif
