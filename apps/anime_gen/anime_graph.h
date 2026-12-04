#ifndef ANIME_GRAPH_H
#define ANIME_GRAPH_H
#include "anime_ops.h"
AnImage *an_unet(AnRun *r,AnImage *latent,const AnImage *text,unsigned timestep);
AnImage *an_sdxs_unet(AnRun *r,AnImage *latent,const AnImage *text);
AnImage *an_vae(AnRun *r,AnImage *latent);
AnImage *an_tiny_vae(AnRun *r,AnImage *latent);
AnImage *an_taew_vae(AnRun *r,const float *latent,unsigned side,int full);
typedef enum { TINY_CLAMP,TINY_RELU,TINY_RGB } AnTinyActivation;
AnImage *an_tiny_activate(AnRun *r,AnImage *x,AnTinyActivation op,const AnImage *skip);
AnImage *an_taesd_rows(AnRun *r,AnImage *source,unsigned band);
AnImage *an_taew_rows(AnRun *r,AnImage *source,int full,unsigned band);
AnImage *an_wan_rows(AnRun *r,AnImage *source,unsigned band);
#endif
