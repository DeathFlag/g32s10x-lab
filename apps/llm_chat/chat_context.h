#ifndef CHAT_CONTEXT_H
#define CHAT_CONTEXT_H
#include "chat_bpe.h"
#define CHAT_CONTEXT_TOKENS 256U
#define CHAT_CONTEXT_TURNS 32U
typedef struct {
    uint32_t ids[CHAT_CONTEXT_TOKENS], ends[CHAT_CONTEXT_TURNS];
    uint32_t n, system_n, turns, dropped;
} chat_context_t;
void chat_context_clear(chat_context_t *c);
/* Transactional on failure. Reserves room for response + end-of-turn markers;
 * evicts oldest WHOLE turns, retaining system prompt and the current user. */
int chat_context_prepare(chat_context_t *c, const chat_bpe_t *b, const char *text,
                         uint32_t limit, uint32_t *prompt, uint32_t *n);
int chat_context_finish(chat_context_t *c, const chat_bpe_t *b,
                        const uint32_t *prompt, uint32_t n,
                        const uint32_t *reply, uint32_t reply_n);
#endif
