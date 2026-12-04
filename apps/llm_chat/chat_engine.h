/**
 * @file chat_engine.h
 * @brief One interface over the two inference engines.
 *
 * Why this exists rather than calling mm_generate/sp_generate directly:
 * those functions own their own token loop, print to the UART, and decide when
 * to stop. The UI needs the opposite -- one step at a time, so a character can
 * appear while the next token is still computing. This layer also carries the
 * three things neither engine had: an EOS id (without it a greedy 26M model
 * never stops), a want_logits flag (without it every prompt token wastes a
 * full vocabulary projection), and deinit (without it switching models leaks
 * the whole 13.89 MiB).
 *
 * CCG:
 * 功能名: 双引擎统一接口
 * 生效条件: 调用 init 成功后才能 feed；切换引擎前必须 deinit
 * 子功能: init/reset/feed/deinit + eos_id
 * 执行: 各适配器转调 mm_* / sp_*
 * 验证方式: 黄金回归 pos=5..10 argmax 逐位一致
 * 不适用条件: 需要整段生成时（用原 mm_generate/sp_generate）
 */
#ifndef CHAT_ENGINE_H
#define CHAT_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Returned by feed() when the step failed. */
#define CHAT_FEED_ERR 0xFFFFFFFFU

typedef struct {
    /** Name shown in the UI title bar. */
    const char *name;

    /** Token id that ends a turn. SmolLM2 uses <|im_end|> = 2. */
    uint32_t eos_id;

    /** Vocabulary size, for bounds checks in the detokenizer. */
    uint32_t vocab;

    /** Number of layers, shown in the log. */
    uint32_t n_layer;

    /**
     * @brief Load the model from @p nand_base and allocate a ctx KV cache.
     * @return 0 on success.
     */
    int  (*init)(uint64_t nand_base, uint32_t ctx);

    /** @brief Drop the KV cache and start a new conversation. */
    void (*reset)(void);

    /**
     * @brief One forward step.
     * @param tok          input token id
     * @param pos          position, must be < ctx
     * @param want_logits  non-zero to compute the output projection
     * @param out_tok      set to the argmax when want_logits is non-zero
     * @return 0 on success, -1 on failure.
     */
    int  (*feed)(uint32_t tok, uint32_t pos, uint32_t want_logits,
                 uint32_t *out_tok);

    /**
     * @brief Prefill a whole prompt, optionally faster than feeding one at a time.
     *
     * Present because the per-token path is the wrong shape for streaming
     * engines: every token must traverse every layer, so a prompt of N tokens
     * re-reads the model N times. Knowing all N tokens up front lets an engine
     * load each layer once and run every token through it, cutting NAND traffic
     * by a factor of N.
     *
     * Both resident and paged engines benefit from weight decode reuse.
     * Callers fall back to feed() if this callback is NULL.
     *
     * @param ids    prompt token ids
     * @param n      prompt length
     * @param want_logits nonzero projects the final hidden state directly
     * @param out_tok receives the argmax when want_logits is nonzero
     * @param pos0   position of the first token
     * @return 0 on success, -1 on failure. On success the KV cache holds
     *         positions pos0..pos0+n-1 and the last hidden state is in place
     *         so a subsequent want_logits projection works.
     */
    int  (*feed_batch)(const uint32_t *ids, uint32_t n, uint32_t pos0,
                       uint32_t want_logits, uint32_t *out_tok);

    /** @brief Release everything init allocated. Repeat-safe. */
    void (*deinit)(void);

    /** Maximum tokens in one layer-major prefill, within this engine RAM budget. */
    uint32_t batch_capacity;
} chat_engine_t;

/** MiniMind2-Small, fully resident in PSRAM. */
extern const chat_engine_t chat_engine_minimind;

/** SmolLM2-135M, layer-paged from NAND. */
extern const chat_engine_t chat_engine_smollm2;

/** Byte offset of each model inside the NAND model partition. */
#define CHAT_MM_NAND_BASE     (0x400000ULL)
#define CHAT_SMOLLM2_NAND_BASE (0x1480000ULL)

/** Context length used by this build. */
#define CHAT_CTX 256U

#ifdef __cplusplus
}
#endif

#endif /* CHAT_ENGINE_H */
