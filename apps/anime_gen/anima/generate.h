#ifndef ANIMA_GENERATE_H
#define ANIMA_GENERATE_H
#include "anime_generate.h"
#define ANIMA_FEATURE_BYTES (14U*1024*1024)
#define ANIMA_512_DIT_BYTES (18U*1024*1024)
/* Leave room for the non-feature projection buffers and the active UI. */
static inline size_t anima_dit_budget_for_heap(unsigned size,size_t heap_bytes)
{
    size_t mib=heap_bytes/(1024U*1024);
    if(size!=512 || mib<20)return 0;
    return mib>=22?ANIMA_512_DIT_BYTES:(mib-4)*1024U*1024;
}
static inline int anima_projected_supported(unsigned pixels,unsigned steps)
{
    return (pixels==256 || pixels==320 || pixels==384) && (steps==2 || steps==3);
}
int anima_generate(const AnimeOptions *opt,AnimeResult *result);
unsigned anima_mixed_low_steps(AnimaMixedSchedule mode,unsigned pixels,unsigned steps);
#if defined(__riscv_xingenicaie) || defined(ANIMA_PAIR_EMULATE)
int anima_text_pair_benchmark(const AnimeOptions *opt,uint64_t (*now)(void));
#endif
int anima_prompt_benchmark(const AnimeOptions *opt,uint64_t (*now)(void));
#if defined(ANIME_TNPU) || defined(ANIME_TEXT_PANEL_HOST_CHECK)
int anima_text_panel_benchmark(const AnimeOptions *opt,uint64_t (*now)(void),int *prefer_shared);
#endif
int anima_decoder_benchmark(const AnimeOptions *opt,AnimeResult *result);
void anima_noise(uint32_t seed,float *out,unsigned count);
#ifdef ANIME_TNPU
int anima_block_benchmark(const AnimeOptions *opt);
#endif
#endif
