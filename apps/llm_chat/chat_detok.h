/**
 * @file chat_detok.h
 * @brief Turn a stream of token ids into complete UTF-8 text.
 *
 * Byte-level BPE does not respect character boundaries. Measured on this
 * project's vocabularies: 467 of MiniMind's 6400 tokens are not valid UTF-8 on
 * their own, and 378 of those begin with a multibyte lead byte -- a Chinese
 * character cut in half. Handing any single token's bytes straight to a label
 * would show replacement characters or nothing at all.
 *
 * So this module is not a convenience: it is the only thing standing between
 * token ids and readable Chinese. It accumulates bytes across tokens and
 * releases text only at complete character boundaries.
 *
 * CCG:
 * 功能名: token 流 -> 完整 UTF-8 文本
 * 生效条件: 调用方按 token 顺序 feed，且只在 UI 线程消费 take
 * 子功能: 边界累积 / 标点映射 / 溢出保护
 * 执行: feed 累积字节，扫描到完整序列就推进边界
 * 验证方式: tools/test_detok.c 的四个断言 + 真机中文渲染
 * 不适用条件: 需要 token->id 编码方向时（本模块只做解码）
 */
#ifndef CHAT_DETOK_H
#define CHAT_DETOK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** One vocabulary: a byte pool plus offsets and lengths per token id. */
typedef struct {
    const unsigned char *bytes;
    const unsigned long *off;
    const unsigned short *len;
    unsigned long count;
} chat_detok_vocab_t;

/** Largest amount of pending text held before a forced flush. */
#define CHAT_DETOK_MAX_PENDING 512

/**
 * @brief Select the vocabulary this detokenizer decodes against.
 * @note Resets all pending state.
 */
void chat_detok_init(const chat_detok_vocab_t *vocab);

/**
 * @brief Append one token and release whatever now forms complete characters.
 * @param token_id Vocabulary id; out-of-range ids are ignored.
 * @return Number of complete UTF-8 characters newly available to take().
 * @note Safe to call with an invalid id; it contributes nothing.
 */
uint32_t chat_detok_feed(uint32_t token_id);

/**
 * @brief Take the text released since the last call.
 * @return NUL-terminated UTF-8, or an empty string when nothing is ready.
 *         The buffer is owned by this module and is overwritten by the next
 *         feed/take cycle, so the caller must copy if it needs to keep it.
 */
const char *chat_detok_take(void);

/**
 * @brief Drop all pending bytes and released text.
 * @note Use when starting a new conversation, so a half-decoded character from
 *       the previous turn cannot leak into the next one.
 */
void chat_detok_reset(void);

/**
 * @brief Bytes currently held waiting for a completing continuation.
 * @note Diagnostic only; a healthy value is 0..3 between tokens.
 */
uint32_t chat_detok_pending_bytes(void);

#ifdef __cplusplus
}
#endif

#endif /* CHAT_DETOK_H */
