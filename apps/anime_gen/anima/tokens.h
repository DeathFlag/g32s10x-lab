#ifndef ANIMA_TOKENS_H
#define ANIMA_TOKENS_H
#include "text.h"
typedef struct {
    uint32_t qwen[ANIMA_PROMPT_LIMIT],t5[ANIMA_PROMPT_LIMIT];
    unsigned nq,nt;
} AnimaTokens;
int anima_tokenize(const char *path,const char *prompt,AnimaTokens *tokens);
#endif
