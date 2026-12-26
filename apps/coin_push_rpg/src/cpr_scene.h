#ifndef CPR_SCENE_H
#define CPR_SCENE_H
#include "cpr_draw.h"
// World units match the physical table. Projection and inverse use the same interpolated lens.
typedef struct {
    float x, y, z;
} Vec;
typedef struct {
    int x, y;
} Screen;
static inline Vec vec(float x, float y, float z) { return (Vec){x, y, z}; }
Screen screen_at(Vec p);
Vec anchor(float x, float y, float depth);
void block(Vec base, float w, float d, float h, Color color);
void crystal(Vec base, float r, float d, float h, float taper, int sides, Color color);
void beam(Vec a, Vec b, float r, Color color);
void facet(Vec a, Vec b, Vec c, Color color);
void medallion(Vec base, float r, float thick, int tilt, int kind, int spin);
void cpr_chute_coin(const Coin *a);
void cpr_terrain(int scene);
void cpr_actors(void);
void cpr_mechanism(void);
Vec cpr_shield_center(int slot);
void cpr_shields(unsigned active);
#endif
