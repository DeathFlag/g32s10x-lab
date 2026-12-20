#ifndef STEAM_PHOTO_DATA_H
#define STEAM_PHOTO_DATA_H
#include <stdint.h>
#define STEAM_REG_L_W 560
#define STEAM_JPG_HOME_0_SIZE 118647U
extern const uint8_t steam_jpg_home_0[118647];
#define STEAM_JPG_REG_0_SIZE 29878U
extern const uint8_t steam_jpg_reg_0[29878];
#define STEAM_JPG_HOME_1_SIZE 112647U
extern const uint8_t steam_jpg_home_1[112647];
#define STEAM_JPG_REG_1_SIZE 28888U
extern const uint8_t steam_jpg_reg_1[28888];
extern const uint8_t steam_masks[22256];
typedef struct { const char *key; uint8_t w,h; uint16_t offset; } steam_mask_t;
extern const steam_mask_t steam_labels[32];
#endif
