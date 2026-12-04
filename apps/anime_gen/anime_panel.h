#ifndef ANIME_PANEL_H
#define ANIME_PANEL_H
#include "anime_model.h"
#include <stddef.h>
#include <stdint.h>

enum { AN_PANEL_POSITIONS=256, AN_PANEL_ROWS=64, AN_PANEL_K=512 };
typedef struct {
    uint64_t read,prepare,pack,device,accumulate,write;
    unsigned jobs;
} AnConvTime;

static inline unsigned an_align64(unsigned n){return (n+63U)&~63U;}
static inline unsigned an_panel_bytes(unsigned rows,unsigned depth)
{
    return an_align64(rows*4)+rows*an_align64(depth);
}
void an_pack_weights(uint8_t *panel,const int8_t *source,unsigned rows,unsigned depth);
void an_pack_input_strip(uint8_t *panel,const int8_t *source,unsigned first,unsigned count,
                         unsigned positions,unsigned depth);
void an_pack_input_matrix(uint8_t *panel,const int8_t *source,unsigned positions,unsigned depth);
typedef enum {
    AN_INPUT_STOCK, AN_INPUT_AUTO, AN_INPUT_WORDS, AN_INPUT_TILED
} AnInputPolicy;

typedef struct {
    uint64_t bytes,optimized_bytes;
    unsigned strips,word_strips,tiled_strips;
} AnInputPackStats;

AnInputPolicy an_input_allow(AnInputPolicy policy);
unsigned an_input_mask(void);
AnInputPackStats an_input_stats(void);
void an_tune_input_pack(void);
/* Low four bits select word copies. High four bits select 16-row transposes. */
static inline unsigned an_input_group(unsigned n,unsigned depth)
{
    return (n>16U) + 2U*(depth>=512U);
}
void an_input_install(unsigned checked,unsigned selected);

uint64_t an_conv_clock(void);
#ifdef ANIME_TNPU
uint64_t *an_meter_device(uint64_t *counter);
unsigned an_depth_jobs(void);
unsigned an_spatial_200_jobs(void);
int an_spatial_200_allow(int enabled);
unsigned an_resident_jobs(void);
unsigned an_resident_shapes(void);
int an_resident_allow(int enabled);
unsigned an_projection_mask(void);
uint64_t an_projection_vectors(void);
int an_projection_allow(int enabled);
unsigned an_depth_host_jobs(void);
unsigned an_depth_host_shapes(void);
unsigned an_depth_shapes(void);
int an_depth_allow(int enabled);
#endif
int an_panel_project(const uint8_t *input,const uint8_t *weights,int32_t *partial,unsigned positions,
                     unsigned rows,unsigned depth,const float *xs,const float *ws,const float *bias,
                     uint16_t *output,unsigned output_stride,AnConvTime *time);
int an_panel_project_next(const uint8_t *input,const uint8_t *weights,int32_t *partial,unsigned positions,
                          unsigned rows,unsigned depth,const float *xs,const float *ws,const float *bias,
                          uint16_t *output,unsigned output_stride,AnConvTime *time,AnPanelRead *next);
void an_panel_clean(const void *p,size_t bytes);
int an_panel_dot(const uint8_t *input,const uint8_t *weights,int32_t *out,
                 unsigned positions,unsigned rows,unsigned depth,unsigned stride);
int an_panel_dot_next(const uint8_t *input,const uint8_t *weights,int32_t *out,unsigned positions,
                      unsigned rows,unsigned depth,unsigned stride,AnPanelRead *next);
int an_panel_dot_groups(const uint8_t *input,const uint8_t *weights,int32_t *out,unsigned positions,
                        unsigned rows,unsigned depth,unsigned stride,AnPanelRead *next);
/* Borrowed until the next accelerator submission. A tile covers up to 64 channels
 * in the hardware's [channels/8][padded positions][8] order. */
typedef struct { const int32_t *raw,*correction; } AnAttentionTile;
int an_panel_attention_output(const uint8_t *input,const uint8_t *weights,unsigned positions,
                              unsigned rows,unsigned depth,AnAttentionTile tiles[2]);
float an_attention_tile_scores(const AnAttentionTile *tile,unsigned position,unsigned padded,
                               float query_scale,const float *key_scale,float inverse,float *scores);
void an_attention_tile_accumulate(const AnAttentionTile *tile,float *acc,unsigned stride,
                                  unsigned positions,unsigned padded,const float *gain,const float *scales);
void an_attention_tiles_accumulate(const AnAttentionTile *tiles,unsigned channels,float *acc,unsigned stride,
                                   unsigned positions,unsigned padded,const float *gain,const float *scales);
unsigned an_attention_output_mask(void);
unsigned an_sote_attention_output_mask(void);
void an_attention_output_select(unsigned mask);
void an_tune_attention_output(void);
/* Each tile accumulates into [channels/8][positions][8]. Discard its working
 * accumulator and replay the MLP from the retained input on a device failure. */
int an_panel_mlp_accumulate(const uint8_t *input,const uint8_t *weights,float *acc,
                            unsigned n,unsigned rows,const float *gain,const float *scales,
                            AnPanelRead *next);
static inline unsigned an_mlp_shape(unsigned n)
{
    switch((n+7U)&~7U){case 64:return 1;case 144:return 2;case 256:return 4;case 128:return 8;default:return 0;}
}
unsigned an_mlp_stream_mask(void);
unsigned an_mlp_stream_checked(void);
unsigned an_mlp_stream_tiles(void);
int an_mlp_stream_allow(int enabled);
void an_legacy_profile(AnConvTime *time);
#endif
