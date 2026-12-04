#ifndef CHAT_BPE_H
#define CHAT_BPE_H
#include <stdint.h>
#define CHAT_INPUT_BYTES 768U
typedef struct { uint32_t pair; uint16_t rank, out; } chat_merge_t;
typedef struct {
    const uint16_t *byte_ids;
    const chat_merge_t *merges;
    uint32_t n_merges, vocab;
    int qwen;
} chat_bpe_t;
extern const chat_bpe_t chat_bpe_minimind, chat_bpe_smollm2;
unsigned chat_unicode_class(uint32_t cp);
const chat_bpe_t *chat_bpe_for_vocab(uint32_t vocab);
/* Ordinary text only: control tokens are inserted by the template builder.
 * No implicit BOS, normalization, lossy fallback or silent truncation.
 * Returns count (including zero for empty input), or -1 on invalid/too long. */
int chat_bpe_encode(const chat_bpe_t *bpe, const char *text, uint32_t *ids, uint32_t cap);
#endif
