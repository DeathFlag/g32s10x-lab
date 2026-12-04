/**
 * @file spill.h
 * @brief 溢出流式推理引擎接口。
 *
 * 与 mm.h 的区别：mm 走整装常驻（模型全放 PSRAM），spill 走按层调页
 * （模型留在 NAND，只把当前需要的层读进一个小窗口）。两者的前向算法完全
 * 相同，差的是权重从哪里来。
 */
#ifndef SPILL_H
#define SPILL_H

#include <stdint.h>

#define SP_BATCH_MAX 128U

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief NAND 线性读回调。
 *
 * @param offset flat 文件内的绝对偏移
 * @param dst    目标缓冲（调用方保证 64 字节对齐）
 * @param len    字节数
 * @return 0 成功，非 0 失败
 */
typedef int (*sp_nand_read_fn)(uint64_t offset, uint8_t *dst, uint32_t len);

/**
 * @brief 初始化：解析 flat 头，分配窗口和激活缓冲。
 *
 * @param read_fn      NAND 读回调
 * @param header       已读入内存的 flat 头（至少 64 + n_tensors*56 字节）
 * @param header_bytes 头缓冲实际大小
 * @param window_bytes 层窗口大小
 * @param rowbuf_bytes 行缓冲大小（要放得下 token_embd 的一个 512 行块）
 * @return 0 成功
 */
int sp_init(sp_nand_read_fn read_fn, const uint8_t *header,
            uint32_t header_bytes, uint32_t window_bytes,
            uint32_t rowbuf_bytes);

/* Optional single-flight prefetch. A successful start owns dst until wait
 * returns, including failure/cancellation. A failed start must own nothing.
 * Call enable/mode only while inference is quiescent; the engine always drains
 * before reset/deinit or returning from a forward/prefill request. */
typedef struct {
    void *context;
    int (*start)(void *,uint64_t,uint8_t *,uint32_t);
    int (*wait)(void *);
} sp_prefetch_ops;
int sp_prefetch_enable(const sp_prefetch_ops *ops);
int sp_prefetch_mode(int enabled);
/* Optional immutable cache of up to two largest native layers. budget includes
 * alignment overhead; caller reserves prefill scratch before choosing it.
 * Enable once after workspace allocation; failure publishes no partial cache.
 * Mode switching is quiescent and drains I/O. Reset retains; deinit releases. */
int sp_cache_enable(uint32_t budget);
int sp_cache_mode(int enabled);

/**
 * @brief 跑 prompt 与生成，统计 io/compute 拆分。
 * @return 0 成功
 */
int sp_generate(const uint32_t *prompt, uint32_t prompt_len, uint32_t n_gen);

/**
 * @brief 分配工作区。幂等：重复调用会先释放旧的。
 * @param ctx KV cache 长度
 * @return 0 成功
 */
int sp_alloc_workspace(uint32_t ctx);

/**
 * @brief 单步前向，供界面逐 token 驱动。
 *
 * @param tok          输入 token id
 * @param pos          位置，必须 < ctx；越界返回 -1 而不是踩内存
 * @param want_logits  非 0 时做输出投影并给出 argmax
 * @param out_tok      want_logits 非 0 时写回 argmax
 * @return 0 成功，-1 失败。
 */
int sp_forward_step(uint32_t tok, uint32_t pos, uint32_t want_logits,
                    uint32_t *out_tok);

/**
 * @brief Prefill many tokens while loading each layer only once.
 *
 * The per-token path re-reads the whole model for every prompt token, because a
 * token passes through all layers. Reordering to per-layer lets one window load
 * serve the entire prompt, cutting NAND traffic by the prompt length. The actual latency also includes all prompt computation.
 *
 * Causal attention makes this safe: layer L's output for token i depends only on
 * layer L-1's outputs for tokens 0..i, all of which are already in RAM.
 *
 * On return the KV cache holds positions pos0..pos0+n-1, and the last token's
 * hidden state is left in place so a following output projection works.
 *
 * @param ids   prompt token ids
 * @param n     prompt length, at most SP_BATCH_MAX
 * @param pos0  position of the first token
 * @return 0 on success, 0xFFFFFFFF on failure.
 */
uint32_t sp_prefill_batch(const uint32_t *ids, uint32_t n, uint32_t pos0);

/**
 * @brief 清空 KV cache，开始新对话。权重留在 NAND，窗口不动。
 */
void sp_reset(void);
/* Project the final hidden state after a successful forward/batch; no layer reread. */
uint32_t sp_project(void);
/* Optional cooperative cancellation. Set only while the engine is quiescent.
 * A cancelled forward/prefill returns failure; the caller distinguishes its
 * own cancellation flag and must not treat partially written positions as KV. */
void sp_set_cancel_probe(int (*probe)(void));

/**
 * @brief 释放窗口、行缓冲与全部工作区。切换引擎前必须调用。
 */
void sp_deinit(void);

/**
 * @brief 取模型参数，用于日志与界面显示。
 */
void sp_describe(uint32_t *n_layer, uint32_t *d_embd, uint32_t *vocab);

/** @brief 累计 NAND 读取字节数。 */
uint64_t sp_io_bytes(void);

/** @brief 累计 NAND 读取耗时（微秒）。 */
uint64_t sp_io_us(void);

#ifdef __cplusplus
}
#endif

#endif /* SPILL_H */
