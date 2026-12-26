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
void gem(Vec center, float rx, float ry, float rz, Color color);
Screen cpr_target(int i);
void beam(Vec a, Vec b, float r, Color color);
void facet(Vec a, Vec b, Vec c, Color color);
void medallion(Vec base, float r, float thick, int tilt, int kind, int spin);
void cpr_disc(Vec p, const Coin *coin, int tilt);
void cpr_chute_coin(const Coin *a);
void cpr_terrain(int scene);
unsigned cpr_actors(void);
void cpr_mechanism(void);
#ifdef CPR_BOARD_G32S107
void cpr_bounds(void);
void cpr_portrait_base(int x, int y);
#else
#define cpr_bounds() ((void)0)
#define cpr_portrait_base(x,y) ((void)0)
#endif
Vec cpr_shield_center(int slot);
#endif
