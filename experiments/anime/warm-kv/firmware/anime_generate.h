#ifndef ANIME_GENERATE_H
#define ANIME_GENERATE_H
#include <stddef.h>
#include <stdint.h>
typedef void (*AnimeProgress)(void *,const char *);
typedef void (*AnimeTrace)(void *,const char *,const float *,size_t);
typedef enum { ANIMA_VAE_ORIGINAL, ANIMA_VAE_TAEW_FULL, ANIMA_VAE_TAEW_SINGLE } AnimaDecoder;
typedef enum { ANIMA_MIXED_OFF, ANIMA_MIXED_EIGHT, ANIMA_MIXED_SHORT } AnimaMixedSchedule;
typedef enum { ANIMA_TEXT_NATIVE, ANIMA_TEXT_INT8_QWEN, ANIMA_TEXT_INT8_BOTH } AnimaTextPrecision;
typedef struct {
    uint64_t read_bytes,write_bytes;
    uint64_t prefix_read_bytes,prefix_write_bytes;
    unsigned rows;
} AnimaStateTraffic;
typedef struct {
    uint64_t score_values,value_products;
    unsigned score_tiles,value_tiles;
} AnimaAttentionTraffic;
typedef struct {
    struct {
        uint64_t read_us,wait_us,sync_us,bytes,sync_bytes,ready_slack_us;
        unsigned count,ready,synchronous;
    } by_layer[5];
    uint64_t bytes, read_us, wait_us;
    unsigned requests, ready, errors;
} AnimaPanelIoStats;
typedef struct {
    uint64_t guard_us,io_us;
    uint32_t read_bytes,write_bytes;
    unsigned reused_steps;
} AnimaMixedStats;
typedef struct {
    const char *directory,*prompt,*output;
    uint32_t seed;
    unsigned size,steps;
    size_t resident_budget;
    AnimeProgress progress;
    AnimeTrace trace;
    void *user;
    int resume,tiny_preview;
    int anima_fast_six,anima_cold_eight;
    AnimaMixedSchedule anima_progressive;
    int anima_projected;
    struct AnimaPromptCache *anima_prompt_cache;
    AnimaDecoder anima_decoder;
    int decoder_whole_maps;
    /* Optional feature budget used only while running the Anima denoiser. */
    size_t anima_dit_budget;
    int input_pack_benchmark;
    int state_benchmark,buffered_state;
    int attention_benchmark,staged_attention;
    struct AnimaMixedCache *anima_mixed_cache;
    int sote_mixed;
    int upscale_512;
    union {
        unsigned anima_first_pixels; /* 0 uses the final grid for both evaluations. */
        unsigned anima_coarse_first; /* The original toggle used 1 for a 256-pixel first pass. */
    };
    AnimaTextPrecision anima_text_precision;
    int anima_text_panels;
    struct AnimeTextCache *anima_prepared_text;
    int anima_async_weights;
    int anima_group_weights;
} AnimeOptions;
typedef struct {
    size_t peak_feature_bytes;
    uint64_t weight_bytes,spill_reads,spill_writes;
    char error[160];
    AnimaStateTraffic state_traffic;
    AnimaAttentionTraffic attention_traffic;
    AnimaMixedStats mixed;
    AnimaPanelIoStats panel_io;
} AnimeResult;
int anime_generate(const AnimeOptions *opt,AnimeResult *result);
void anime_noise(uint32_t *state,float *out,size_t n);
void anime_lcm(unsigned step,unsigned count,float *latent,const float *eps,
               const float *noise,unsigned n);
#endif
