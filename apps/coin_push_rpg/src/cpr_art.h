#ifndef CPR_ART_H
#define CPR_ART_H
#include <stdint.h>
typedef struct {
    uint32_t offset;
    uint16_t palette;
    uint8_t w, h;
} Art;
enum { HERO_ART = 8, BOSS_ART = HERO_ART + 12 * 4, TOKEN_ART = BOSS_ART + 9 * 3 };
extern const Art cpr_atlas[];
extern const uint16_t cpr_palette[];
extern const uint8_t cpr_indices[];
#endif
