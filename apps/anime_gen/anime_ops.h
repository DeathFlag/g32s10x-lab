#ifndef ANIME_OPS_H
#define ANIME_OPS_H
#include "anime_generate.h"
#include "anime_math.h"
#include "anime_panel.h"

typedef struct {
    unsigned height,width,channels;
    uint32_t bytes,offset;
    uint16_t *ram;
    unsigned live, spilled, refs;
} AnImage;

/* A completed, disk-backed decoder output can hand its raw GroupNorm sums
 * to the next consumer. The consumer still applies its own epsilon. */
typedef struct {
    double sum[32],square[32];
    const AnImage *source;
    uint64_t reused_bytes;
    unsigned hits,fresh_prefixes;
    int collect;
} AnGroupMoments;

typedef struct {
    const float *scale,*bias;
    const float *mean,*inv;
    unsigned groups;
    const AnImage *residual;
    const float *pixel_gamma;
    int activate;
} AnConvNorm;

typedef struct {
    const AnimeWeight *projection;
    AnImage *key,*value;
} SoteTextPair;

typedef struct {
    const AnImage *text;
    SoteTextPair pairs[16];
    unsigned count,reused;
} SoteTextProjections;

enum { AN_MAX_IMAGES=80 };
typedef struct {
    uint64_t total,qk,pv,qk_device,pv_device,softmax,mix;
    unsigned calls;
} AnAttentionTime;

typedef struct {
    AnimeModel *model;
    AnimeModel *dit_panels;
    struct AnimaPanelWorker *panel_worker;
    int group_weights;
    unsigned grouped_weight_slabs,group_alloc_fallbacks;
    int prefetch_output;
    unsigned output_planned,output_used;
    uint64_t output_prefetched_bytes;
    AnimeModel *anima_times;
    struct AnimaTextCache *text_cache;
    AnImage images[AN_MAX_IMAGES];
    size_t budget, resident, high_water;
    AnImage *cached_image;
    AnGroupMoments *group_moments;
    SoteTextProjections *sote_text;
    uint8_t group_addition[65];
    uint16_t *prefix;
    unsigned prefix_words,prefix_valid,prefix_dirty;
    uint64_t spill_reads, spill_writes;
    int scratch, error, scratch_created;
    unsigned scratch_capacity;
    void *fat_index;
    char scratch_name[192], reason[160];
    void (*progress)(void *,const char *);
    void *user;
    int legacy_conv,sote,reference_dit,serial_weights,eager_decoder;
    int buffered_state;
    AnimaStateTraffic state_traffic;
    int staged_attention;
    AnimaAttentionTraffic attention_traffic;
    uint64_t prefetched_bytes;
    AnConvTime *timing;
    int profile_outer;
    AnAttentionTime *attention_times;
    float *gate_factor;
    unsigned packed_tiles,plain_tiles;
} AnRun;

int an_begin(AnRun *run,AnimeModel *model,const char *scratch,size_t budget);
void an_end(AnRun *run);
void an_error(AnRun *run,const char *operation);
AnImage *an_new(AnRun *run,unsigned h,unsigned w,unsigned c);
AnImage *an_try_new_ram(AnRun *run,unsigned h,unsigned w,unsigned c);
AnImage *an_new_disk(AnRun *run,unsigned h,unsigned w,unsigned c);
void an_free(AnRun *run,AnImage *im);
AnImage *an_keep(AnImage *im);
int an_spill(AnRun *run,AnImage *im);
AnImage *an_try_load_spilled(AnRun *r,const AnImage *saved);
int an_try_spill(AnRun *run,AnImage *im);
void an_cache_fresh_prefix(AnRun *r,AnImage *im,unsigned limit);
void an_cache_prefix(AnRun *run,AnImage *im,unsigned bytes);
int an_release_prefix(AnRun *run);
void *an_work_alloc(AnRun *run,size_t bytes);
int an_read(AnRun *run,const AnImage *im,uint32_t pos,uint32_t count,uint16_t *out);
int an_write(AnRun *run,AnImage *im,uint32_t pos,uint32_t count,const uint16_t *in);
int an_save_bmp(AnRun *run,const char *path,const AnImage *image);
int an_save_output(AnRun *run,const char *path,const AnImage *image,int upscale);
AnImage *an_conv(AnRun *run,const char *prefix,const AnImage *x,int stride,int padding,int geglu);
AnImage *an_upconv(AnRun *run,const char *prefix,const AnImage *x);
int an_vae_conv_rows(AnRun *run,const char *prefix,const AnImage *x,unsigned pad,const float *gamma,
                     unsigned repeat,unsigned first_y,AnImage *out);
int an_read_plain(AnimeModel *model,const AnimeWeight *w,unsigned row,unsigned rows,unsigned depth,int8_t *out);
int an_fast_conv(AnRun *r,const AnImage *x,AnImage *out,const AnimeWeight *w,const AnimeWeight *bias,
                 unsigned k,unsigned stride,unsigned pad,unsigned repeat,unsigned first_y,int geglu,const AnConvNorm *norm);
void an_sum_groups(AnRun *r,const uint16_t *data,unsigned pixels,unsigned channels,unsigned groups,
                   double *sum,double *square);
int an_group_parameters(AnRun *r,const AnImage *x,unsigned groups,float eps,float *mean,float *inverse);
int an_group_stats(AnRun *r,const AnImage *x,unsigned groups,float eps,double *mean,double *inverse);
AnImage *an_norm_conv_take(AnRun *r,const char *norm_name,const char *conv_name,AnImage *x,
                           const AnImage *residual,float eps);
AnImage *an_vae_conv(AnRun *run,const char *prefix,const AnImage *x,int padding,
                     const float *gamma,int activate,unsigned repeat);
AnImage *an_norm(AnRun *run,const char *prefix,const AnImage *x,unsigned groups,float eps,int silu);
int an_add(AnRun *run,AnImage *to,const AnImage *from,const float *bias);
AnImage *an_concat(AnRun *run,const AnImage *a,const AnImage *b);
AnImage *an_up(AnRun *run,const AnImage *x);
AnImage *an_attention(AnRun *run,const AnImage *q,const AnImage *k,const AnImage *v,unsigned heads);
AnImage *an_attention_zero(AnRun *run,const AnImage *q,const AnImage *k,const AnImage *v,
                           unsigned heads,unsigned zero_keys);
AnImage *an_attention_reuse_q(AnRun *run,AnImage *q,const AnImage *k,const AnImage *v,
                              unsigned heads,unsigned zero_keys);
AnImage *an_attention_reuse_q_prefetch(AnRun *run,AnImage *q,const AnImage *k,const AnImage *v,
                                       unsigned heads,unsigned zero_keys,AnPanelRead *ahead);
#endif
