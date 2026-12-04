/**
 * @file chat_task.h
 * @brief Inference thread and the only channel it shares with the UI.
 *
 * The UI thread owns every lv_* call. LV_USE_OS is LV_OS_NONE, so LVGL has no
 * internal locking at all and lv_port_lvgl_mutex.h requires any non-render
 * thread to hold its lock before touching an object. Rather than take that
 * lock around unknown-duration inference, this thread never calls lv_* -- it
 * publishes plain data and the UI reads it once a frame.
 *
 * CCG:
 * 功能名: 推理线程与 UI 的共享状态
 * 生效条件: 先 chat_task_start，再 submit
 * 子功能: 提交任务 / 逐 token 生成 / 文本快照
 * 执行: 见 chat_task.c 的线程体
 * 验证方式: grep 证明线程体内零 lv_* 调用 + 真机不卡界面
 * 不适用条件: 需要同步阻塞生成时
 */
#ifndef CHAT_TASK_H
#define CHAT_TASK_H

#include <stdint.h>

#include "chat_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Coarse state the UI renders as a status line. */
typedef enum {
    CHAT_IDLE = 0,
    CHAT_PREFILL,
    CHAT_GENERATING,
    CHAT_DONE,
    CHAT_ERROR,
    CHAT_STOPPED
} chat_state_t;

/** Everything the UI may read. Scalars only; text goes through take_text(). */
typedef struct {
    chat_state_t state;
    uint32_t     tokens_out;
    uint32_t     limit;
    uint32_t     prompt_tokens, reused, turns, dropped;
    uint32_t     pos;        /**< current position, vs ctx */
    char         err[80];
    char         engine[24];
} chat_status_t;

/** Raw diagnostic request limit per segment; text uses the 256-token context. */
#define CHAT_MAX_PROMPT 128U
/** Bound latency and transcript growth; EOS and the stop button can finish earlier. */
#define CHAT_GEN_LIMIT 20U

/**
 * @brief Start the inference thread. Call once.
 * @param engine engine to drive; must outlive the thread
 * @param ctx    context length, used for the position guard
 * @return 0 on success.
 */
int chat_task_start(const chat_engine_t *engine, uint32_t ctx);

/**
 * @brief Replace the engine the thread drives, without restarting the thread.
 *
 * First quiesce successfully, detach with NULL, then deinitialize the old
 * engine. Attach the replacement only after its initialization succeeds.
 *
 * @param engine new engine or NULL; a non-NULL engine must outlive its use
 * @return 0 on success.
 */
int chat_task_set_engine(const chat_engine_t *engine);

/**
 * @brief Encode text with the current engine's vocabulary, for diagnostics.
 *
 * Exposed so the boot self-test can print the ids it resolved: when a prompt
 * decodes to nonsense, the first question is always whether encoding or
 * inference was at fault, and this separates them.
 *
 * @return number of ids written, 0 when nothing matched.
 */
uint32_t chat_task_encode_probe(const char *text, uint32_t *out, uint32_t cap);

/**
 * @brief Queue a generation request from raw text. Non-blocking.
 *
 * Copies UTF-8 into the queue; trained BPE and model-specific ChatML run on
 * the worker. Completed turns are retained with whole-turn eviction. The KV
 * cache is reused only when its token prefix still matches.
 * Text requests own their template; n_tail must be zero.
 *
 * @param text   NUL-terminated UTF-8 typed by the user
 * @param limit  hard cap on generated tokens
 * @param tail   optional ids appended before generation (SmolLM2 chat template)
 * @param n_tail length of @p tail
 * @return 0 queued, -1 busy, empty, or nothing encodable.
 */
int chat_task_submit_text(const char *text, uint32_t limit,
                          const uint32_t *tail, uint32_t n_tail);

/**
 * @brief Queue a generation request with ids already resolved. Non-blocking.
 *
 * Diagnostic raw-token API: bypasses BPE/template and clears chat history.
 * Interactive UI requests must use chat_task_submit_text instead.
 *
 * @param ids    prompt token ids
 * @param n      count, at most CHAT_MAX_PROMPT
 * @param limit  hard cap on generated tokens
 * @param tail   optional extra ids appended right before generation (used for
 *               SmolLM2's chat template); may be NULL
 * @param n_tail length of @p tail
 * @return 0 queued, -1 busy, unread output, or bad arguments.
 */
int chat_task_submit(const uint32_t *ids, uint32_t n,
                     uint32_t limit,
                     const uint32_t *tail, uint32_t n_tail);

/** @brief Ask the thread to stop after the current token. */
void chat_task_stop(void);
int chat_task_cancel_requested(void);

/**
 * @brief Stop generation and wait until the thread is provably idle.
 *
 * Required before deinit'ing an engine: the thread holds a pointer to it, and
 * freeing the weights underneath a running feed corrupts the heap. The wait is
 * bounded so a wedged engine cannot hang the UI forever.
 *
 * @param timeout_ms how long to wait before giving up
 * @return 0 when idle, -1 on timeout.
 */
int chat_task_quiesce(uint32_t timeout_ms);

/** @brief Reset when idle; return -1 on timeout without touching the engine. */
int chat_task_new_conversation(void);

/** @brief Return a locked snapshot. UI thread only; valid until next call. */
const chat_status_t *chat_task_status(void);

/**
 * @brief Take accumulated generated text.
 * @return NUL-terminated UTF-8 owned by the task; empty when nothing new.
 * @note UI thread only.
 */
const char *chat_task_take_text(void);

#ifdef __cplusplus
}
#endif

#endif /* CHAT_TASK_H */
