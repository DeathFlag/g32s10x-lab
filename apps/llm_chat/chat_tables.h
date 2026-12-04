#ifndef CHAT_TABLES_H
#define CHAT_TABLES_H

#ifdef __cplusplus
extern "C" {
#endif

/* Per-token raw bytes. Byte-level BPE can split a UTF-8 character across two
 * tokens, so callers must concatenate a run of tokens before decoding. */

extern const unsigned char chat_tokens_minimind_bytes[];
extern const unsigned long chat_tokens_minimind_pool_size;
extern const unsigned long chat_tokens_minimind_off[];
extern const unsigned short chat_tokens_minimind_len[];
extern const unsigned long chat_tokens_minimind_count;

extern const unsigned char chat_tokens_smollm2_bytes[];
extern const unsigned long chat_tokens_smollm2_pool_size;
extern const unsigned long chat_tokens_smollm2_off[];
extern const unsigned short chat_tokens_smollm2_len[];
extern const unsigned long chat_tokens_smollm2_count;

#ifdef __cplusplus
}
#endif

#endif /* CHAT_TABLES_H */
