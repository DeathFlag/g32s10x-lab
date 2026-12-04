#ifndef ANIMA_VAE_H
#define ANIMA_VAE_H
#include "anime_ops.h"
AnImage *anima_decode(AnRun *run,const float *latent,unsigned side);
#endif
