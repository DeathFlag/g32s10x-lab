/**
 * @file mm.h
 * @brief 纯 C 的 MiniMind2-Small 推理引擎接口。
 */
#ifndef MM_H
#define MM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 为 flat 模型分配接收缓冲。
 *
 * 必须在读 NAND 之前调用：模型 13.89 MiB，放堆上，不用静态数组，避免
 * 链接时把 BSS 撑爆。
 *
 * @return 成功返回缓冲指针，失败返回 NULL。
 */
void *mm_alloc_flat(uint32_t bytes);

/**
 * @brief 校验 flat 头并解析张量表。
 * @param flat_bytes 实际读到的字节数。
 * @return 0 成功，-1 header 不合法。
 */
int mm_attach(uint32_t flat_bytes);

/**
 * @brief 跑前向并逐 token 打印耗时。
 *
 * @param prompt      prompt token id 数组
 * @param prompt_len  长度
 * @param n_gen       额外生成的 token 数
 * @return 0 成功，-1 失败。
 */
int mm_generate(const uint32_t *prompt, uint32_t prompt_len, uint32_t n_gen);

/**
 * @brief 单步前向，供界面逐 token 驱动。
 *
 * @param tok          输入 token id
 * @param pos          位置，必须 < ctx；越界返回 -1 而不是踩内存
 * @param want_logits  非 0 时做输出投影并给出 argmax
 * @param out_tok      want_logits 非 0 时写回 argmax
 * @return 0 成功，-1 失败。
 */
int mm_forward_step(uint32_t tok, uint32_t pos, uint32_t want_logits,
                    uint32_t *out_tok);

/**
 * @brief 清空 KV cache，开始新对话。权重与张量表不动。
 */
void mm_reset(void);
/* Project the final hidden state after a successful forward/batch; no layer reread. */
uint32_t mm_project(void);
/* Batch prompt processing; maximum 64 tokens; UINT32_MAX on error/cancel. */
uint32_t mm_prefill_batch(const uint32_t *ids,uint32_t n,uint32_t pos0);
void mm_set_cancel_probe(int (*probe)(void));

/**
 * @brief 释放工作区、模型缓冲与张量表状态。
 *
 * 切换引擎前必须调用，否则第二个模型拿不到内存。可重复调用。
 */
void mm_deinit(void);

/**
 * @brief 分配工作区（对外入口）。幂等：重复调用会先释放旧的。
 * @param ctx KV cache 长度，必须 >= 实际使用的最大位置数
 * @return 0 成功，-1 失败。
 */
int mm_alloc_workspace_public(uint32_t ctx);

/**
 * @brief 取模型参数，用于日志与界面显示。
 *
 * @param n_layer 可为 NULL；返回层数
 * @param d_embd  可为 NULL；返回隐藏维
 * @param vocab   可为 NULL；返回词表大小
 */
void mm_describe(uint32_t *n_layer, uint32_t *d_embd, uint32_t *vocab);

#ifdef __cplusplus
}
#endif

#endif /* MM_H */
