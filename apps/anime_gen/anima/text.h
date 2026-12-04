#ifndef ANIMA_TEXT_H
#define ANIMA_TEXT_H
#include "anime_math.h"

enum { ANIMA_PROMPT_LIMIT=256, ANIMA_TEXT_WIDTH=1024 };
#if defined(__riscv_xingenicaie) || defined(ANIMA_PAIR_EMULATE)
enum { ANIMA_TEXT_AUTO,ANIMA_TEXT_STOCK,ANIMA_TEXT_PAIRED };
int anima_text_policy(int mode);
unsigned anima_text_paired_matrices(void);
#endif
int anima_qwen(AnimeModel *model,const uint32_t *ids,unsigned count,float *encoded);
int anima_adapter(AnimeModel *model,const float *source,unsigned source_count,
                  const uint32_t *ids,unsigned count,float *condition);
#endif
