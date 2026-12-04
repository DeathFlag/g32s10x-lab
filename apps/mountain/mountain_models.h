#ifndef MOUNTAIN_MODELS_H
#define MOUNTAIN_MODELS_H

#include "mountain_sim.h"
#include <stdint.h>

enum { MTN_EMISSIVE = 1U, MTN_CLOSED_FACE = 2U };

typedef struct {
    mtn_vec3_t a, b, c;
    uint8_t r, g, b_col;
    uint8_t flags;
} mtn_tri3d_t;

typedef void (*mtn_emit_tri_fn)(void *ctx, const mtn_tri3d_t *tri);

void mountain_model_tree(const mtn_tree_t *tree, float season_time, float snow_cover,
                         float wind_phase, mtn_emit_tri_fn emit, void *ctx);

void mountain_model_rock(const mtn_rock_t *rock, float snow_cover,
                         mtn_emit_tri_fn emit, void *ctx);

void mountain_model_cloud(const mtn_cloud_t *cloud, float darkness, float sun_r,
                          float sun_g, float sun_b, mtn_emit_tri_fn emit, void *ctx);

void mountain_model_artefact(const mtn_artefact_t *art, float time_s, float night_amt,
                             mtn_emit_tri_fn emit, void *ctx);

#endif
