#ifndef GRAPHICS_SQUAD_HUD_H
#define GRAPHICS_SQUAD_HUD_H

#include "squad_sim.h"
#include "squad_particles.h"

void squad_hud_trail(uint16_t *pixels,unsigned stride,const squad_particle_trail_t *trail);
void squad_hud(uint16_t *pixels, unsigned stride, const squad_sim_t *sim);
void squad_hud_diamond(uint16_t *pixels,unsigned stride,int x,int y,int radius,uint16_t color);
void squad_hud_sparks(uint16_t *pixels,unsigned stride,int x,int y,unsigned radius,
                      unsigned seed,uint16_t color,unsigned strength);
bool squad_hud_shot(uint16_t *pixels,unsigned stride,const uint16_t *depth,float x,float y,
                    float u,float v,float distance,unsigned size,uint16_t color);
bool squad_hud_select(unsigned x,unsigned y,unsigned *index);

#endif
