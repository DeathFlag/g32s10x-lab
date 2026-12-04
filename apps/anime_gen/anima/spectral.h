#ifndef ANIMA_SPECTRAL_H
#define ANIMA_SPECTRAL_H
#include "anime_model.h"

enum { ANIMA_SPD_LOW = 48, ANIMA_SPD_HIGH = 64, ANIMA_SPD_CHANNELS = 16, ANIMA_SPD_SWITCH = 6 };

/* The low-resolution state occupies the prefix of the normal 512 latent. */
int anima_spectral_reduce(float *latent);
int anima_spectral_project(float *latent,unsigned side);
static inline int anima_preview_grids_supported(unsigned first,unsigned final)
{
    return (final==40 && (first==24 || first==28 || first==32)) || (final==32 && first==28);
}
int anima_preview_seeds(float *full_seed,float *first_seed,unsigned first_side,unsigned final_side);
int anima_preview_lift(const float *first_clean,float *final_clean,unsigned first_side,unsigned final_side);
int anima_spectral_expand(float *latent, const float *noise);
/* SoteMix's four-channel 256/512 schedule uses a unit-variance noise crop
 * and a DC-preserving expansion of the clean denoised estimate. */
enum { SOTE_LOW_SIDE = 32, SOTE_LOW_STEPS = 2 };
int sote_spectral_noise(float *latent);
int sote_spectral_lift(float *latent);
float anima_spectral_sigma(unsigned high_step);
int anima_spectral_open(AnimeModel *tables, const char *directory, uint32_t *identity);
#endif
