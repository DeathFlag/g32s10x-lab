/**
 * @file mm.c
 * @brief 纯 C 的 MiniMind2-Small 推理引擎（整装常驻路线）。
 *
 * ## 这个文件做什么
 *
 * 把 gguf2flat.py 产出的 flat 模型从板载 NAND 读进 PSRAM，然后跑完整的
 * Llama 前向：RMSNorm → GQA Attention(interleaved RoPE) → SwiGLU FFN →
 * 词表投影 → greedy 采样，最后把 token 打到串口。
 *
 * 26M 参数的模型转换为 Q4_0 后是 13.89 MiB，31 MiB 的堆装得下，所以
 * **运行时零存储访问**——权重全在 PSRAM 里，NAND 只在启动时读一次。
 *
 * ## 为什么这版能对
 *
 * 所有算法都在主机侧 hostref.py 上验证过了，还踩出一个只有"输出是中文但
 * 语义全错"才暴露出来的坑：RoPE 必须用 interleaved 约定（相邻配对
 * x[2i],x[2i+1]），不是前后半配对。C 版本严格照抄参考实现。
 *
 * ## 内存布局
 *
 *   flat 文件头 8 KiB 保留在 NAND 里不重复加载；张量数据整块读到 PSRAM。
 *   激活/日志缓冲是静态数组。KV cache 按 ctx 在堆上分配。
 */

#include "mm.h"
#include "flat_model.h"
#include "llm_prefill.h"
#include "llm_profile.h"

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "llm_alloc.h"

#include "im_error.h"
#include "im_log.h"
#include "im_time.h"

/* ==========================================================================
 * flat 文件格式（与 gguf2flat.py 必须一致）
 * ========================================================================== */

#define MM_MAGIC   (0x31424733U)
#define MM_TYPE_F32 (0U)
#define MM_TYPE_Q4_0 (2U)

#define MM_HEADER_BYTES (8192U)
#define MM_DESC_BYTES   (56U)
#define MM_MAX_TENSORS  (96U)

/** @brief 一个张量描述符。 */
typedef struct {
    char     name[25];
    uint8_t  type;
    uint8_t  ndims;
    uint32_t dims[3];
    uint64_t offset;
    uint32_t n_elem;
} mm_tensor_t;

/** @brief 模型句柄。 */
typedef struct {
    uint32_t    dbg_pos;       /**< 仅用于诊断日志。 */
    uint8_t     *flat;         /**< 整个 flat 文件（含 header），64 字节对齐。 */
    uint8_t     *flat_raw;     /**< malloc 原始指针，用于释放。 */
    uint32_t    flat_bytes;
    uint32_t    flat_capacity;
    mm_tensor_t tensors[MM_MAX_TENSORS];
    uint32_t    n_tensors;

    uint32_t n_layer, d_embd, d_ff, n_head, n_head_kv, n_vocab, head_dim;
    float    rope_base, eps;

    float   *x;      /**< 残差流。 */
    float   *h;      /**< norm 后的向量。 */
    float   *q, *k, *v;
    float   *attn;   /**< 拼接后的 attention 输出。 */
    float   *gate, *up, *act;
    float   *logits;
    float   *scratch; /**< attention 分数暂存，长度 ctx。不能复用 logits：
                       *   输出投影要往 logits 写全部 n_vocab 项，而分数只需要
                       *   ctx 项，混用会让 attention 阶段把 logits 冲掉。 */
    float   *kvcache; /**< [n_layer][2][ctx][n_head_kv*head_dim] */
    uint32_t ctx;
    /* RoPE 的 cos/sin 只和 (pos, i) 有关，预先算成表，避免每个头重复 powf。 */
    float   *rope_cos;
    float   *rope_sin;
} mm_model_t;

static mm_model_t s_m;

/* ==========================================================================
 * 小工具
 * ========================================================================== */

static float mm_fp16_to_f32(uint16_t h)
{
    uint32_t sign = (uint32_t)(h & 0x8000U) << 16;
    uint32_t exp = (h >> 10) & 0x1FU;
    uint32_t mant = h & 0x03FFU;
    uint32_t bits;

    if (exp == 0U) {
        if (mant == 0U) {
            bits = sign;
        } else {
            exp = 127U - 15U + 1U;
            while ((mant & 0x0400U) == 0U) {
                mant <<= 1;
                exp--;
            }
            mant &= 0x03FFU;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 0x1FU) {
        bits = sign | 0x7F800000U | (mant << 13);
    } else {
        bits = sign | ((exp + (127U - 15U)) << 23) | (mant << 13);
    }
    {
        float out;
        memcpy(&out, &bits, sizeof(out));
        return out;
    }
}

static uint32_t mm_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Resident MiniMind tensor names fit the 24-byte wire field. */
static const mm_tensor_t *mm_find(const char *name)
{
    uint32_t i;

    for (i = 0U; i < s_m.n_tensors; i++) {
        if (strcmp(s_m.tensors[i].name, name) == 0) {
            return &s_m.tensors[i];
        }
    }
    return NULL;
}

/** @brief 张量数据起点。 */
static const uint8_t *mm_data(const mm_tensor_t *t)
{
    return s_m.flat + t->offset;
}

/** @brief 取 F32 张量（norm 权重）。 */
static const float *mm_f32(const char *name)
{
    const mm_tensor_t *t = mm_find(name);

    if (t == NULL || t->type != MM_TYPE_F32) {
        return NULL;
    }
    return (const float *)(const void *)mm_data(t);
}

/* ==========================================================================
 * Q4_0 gemv：整个引擎唯一的矩阵内核
 * ========================================================================== */

/**
 * @brief out[o] = sum_i W[o][i] * x[i]，W 按 [n_in, n_out] 行主序存。
 *
 * Q4_0 block = 18 字节：2 字节 fp16 scale + 16 字节 nibble。一个 block 覆盖
 * 32 个权重，前 16 个在低 nibble，后 16 个在高 nibble。
 */
static void mm_gemv_impl(const mm_tensor_t *t, const float *x, float *out)
{
    uint32_t n_in;

    if (t == NULL) {
        IM_LOGE("MM|gemv got NULL tensor");
        return;
    }
    n_in = t->dims[0];
    uint32_t n_out = t->dims[1];
    const uint8_t *w = mm_data(t);
    uint32_t blocks_per_row = n_in / 32U;
    uint32_t o;
    if(t->type != MM_TYPE_Q4_0) {
        uint32_t row_bytes=(uint32_t)fq_bytes(t->type,n_in);
        for(o=0;o<n_out;++o)out[o]=fq_dot_fast(t->type,w+(size_t)o*row_bytes,x,n_in);
        return;
    }

    for (o = 0U; o < n_out; o++) {
        const uint8_t *row = w + (uint32_t)o * blocks_per_row * 18U;
        float sum = 0.0f;
        uint32_t b;

        for (b = 0U; b < blocks_per_row; b++) {
            const uint8_t *blk = row + b * 18U;
            float d = mm_fp16_to_f32((uint16_t)(blk[0] | ((uint16_t)blk[1] << 8)));
            const float *xa = x + b * 32U;
            uint32_t i;

            for (i = 0U; i < 16U; i++) {
                uint8_t q = blk[2U + i];
                sum += ((float)(int)(q & 0x0FU) - 8.0f) * d * xa[i];
                sum += ((float)(int)(q >> 4) - 8.0f) * d * xa[i + 16U];
            }
        }
        out[o] = sum;
    }
}

static void mm_gemv(const mm_tensor_t *t, const float *x, float *out)
{
    uint64_t start=LP_TIME();
    mm_gemv_impl(t,x,out);
    if(t){LP_MATRIX(start,t->dims[0],t->dims[1],1);}
}

/** @brief embedding 查表：token_embd 是 [d_embd, n_vocab]，取第 tid 行。 */
static void mm_embed(uint32_t tid, float *out)
{
    const mm_tensor_t *t = mm_find("token_embd.weight");
    uint32_t n_in = t->dims[0];
    uint32_t bytes=(uint32_t)fq_bytes(t->type,n_in);
    fq_decode(t->type,mm_data(t)+(size_t)tid*bytes,out,n_in);
}


static int (*s_mm_cancel)(void);
void mm_set_cancel_probe(int (*probe)(void)) {s_mm_cancel=probe;}
static int mm_batch_embed(uint32_t id,float *x) {mm_embed(id,x);return 0;}
static int mm_batch_tensor(const char *name,lp_tensor *out)
{
    const mm_tensor_t *t=mm_find(name);if(!t)return -1;
    *out=(lp_tensor){mm_data(t),t->type,t->dims[0],t->dims[1]};return 0;
}
uint32_t mm_prefill_batch(const uint32_t *ids,uint32_t n,uint32_t pos0)
{
    if(n>64U)return UINT32_MAX; /* Resident weights leave room for 64 activations. */
    const lp_env e={s_m.n_layer,s_m.d_embd,s_m.d_ff,s_m.n_head,s_m.n_head_kv,
        s_m.head_dim,s_m.ctx,s_m.n_vocab,s_m.eps,s_m.rope_base,s_m.kvcache,s_m.x,
        mm_batch_embed,NULL,mm_batch_tensor,s_mm_cancel,0,NULL};
    uint64_t start=sys_time_get_us();uint32_t ret=lp_run(&e,ids,n,pos0);
    IM_LOGI("PERF|mm_prefill|n=%u|ms=%u|ret=%u",(unsigned)n,
        (unsigned)((sys_time_get_us()-start)/1000),(unsigned)ret);
    return ret;
}

/* ==========================================================================
 * 算子
 * ========================================================================== */

static void mm_rmsnorm(const float *x, const float *w, float *out, uint32_t n)
{
    float ss = 0.0f;
    float scale;
    uint32_t i;

    for (i = 0U; i < n; i++) {
        ss += x[i] * x[i];
    }
    scale = 1.0f / sqrtf(ss / (float)n + s_m.eps);
    for (i = 0U; i < n; i++) {
        out[i] = x[i] * scale * w[i];
    }
}

/**
 * @brief interleaved RoPE，作用在一个头的 head_dim 个元素上。
 *
 * 必须是相邻配对 (x[2i], x[2i+1])。前后半配对是另一种约定，用错之后输出
 * 仍然是"像中文的字符串"，但语义全错——主机侧就是靠这一点抓出来的。
 */
/**
 * @brief 预计算 cos/sin 表。
 *
 * RoPE 的角度只取决于 (pos, i)，与头无关。8 个头 × 32 对 × 每 token 都调
 * powf 会很贵，所以按 pos 一次性算好，所有头共用。
 */
static void mm_rope_prepare(uint32_t pos)
{
    uint32_t half = s_m.head_dim / 2U;
    uint32_t i;

    for (i = 0U; i < half; i++) {
        float theta = (float)pos / powf(s_m.rope_base,
                                        (2.0f * (float)i) / (float)s_m.head_dim);

        s_m.rope_cos[i] = cosf(theta);
        s_m.rope_sin[i] = sinf(theta);
    }
}

static void mm_rope(float *v, uint32_t head_dim)
{
    uint32_t i;

    for (i = 0U; i < head_dim / 2U; i++) {
        float c = s_m.rope_cos[i];
        float s = s_m.rope_sin[i];
        float x0 = v[2U * i];
        float x1 = v[2U * i + 1U];

        v[2U * i] = x0 * c - x1 * s;
        v[2U * i + 1U] = x0 * s + x1 * c;
    }
}

static float mm_silu(float x)
{
    return (x > -30.0f) ? (x / (1.0f + expf(-x))) : 0.0f;
}

/** @brief KV cache 中某一层的 K/V 基址。 */
static float *mm_kv_base(uint32_t layer, uint32_t is_v, uint32_t pos)
{
    uint32_t kv_dim = s_m.n_head_kv * s_m.head_dim;
    uint32_t per_layer = 2U * s_m.ctx * kv_dim;

    return s_m.kvcache + (size_t)layer * per_layer +
           (size_t)is_v * s_m.ctx * kv_dim + (size_t)pos * kv_dim;
}

/* ==========================================================================
 * 前向一个 token
 * ========================================================================== */

/**
 * @brief 跑一个位置的完整前向，返回被选中 token 的 id。
 *
 * @param tid 输入 token
 * @param pos 位置（决定 RoPE 角度和 KV cache 落点）
 */
static uint32_t mm_forward_ex(uint32_t tid, uint32_t pos, uint32_t want_logits)
{
    uint32_t layer;

    /* 越界必须挡住，不能默默往下走。
     *
     * mm_kv_base() 只按 pos 算偏移，没有任何上界检查；pos >= ctx 时会写到
     * kvcache 分配区之外，破坏相邻堆块。表现不是崩溃而是"回答变得奇怪"，
     * 极难归因。这里显式返回错误。 */
    if (!s_m.x || !s_m.kvcache || tid >= s_m.n_vocab || pos >= s_m.ctx) {
        IM_LOGE("MM|pos %lu out of ctx %lu", (unsigned long)pos,
                (unsigned long)s_m.ctx);
        return 0xFFFFFFFFU;
    }

    s_m.dbg_pos = pos;

    mm_embed(tid, s_m.x);
#ifdef LLM_DIAGNOSTICS
    {
        static uint32_t s_emb_dbg;

        if (s_emb_dbg < 2U) {
            const mm_tensor_t *et = mm_find("token_embd.weight");

            s_emb_dbg++;
            IM_LOGI("MM|dbg embed tid=%lu x[0..2]=%f,%f,%f "
                    "emb_off=%lu emb_dims=%lu,%lu",
                    (unsigned long)tid, (double)s_m.x[0], (double)s_m.x[1],
                    (double)s_m.x[2], (unsigned long)et->offset,
                    (unsigned long)et->dims[0], (unsigned long)et->dims[1]);
        }
    }

#endif

    for (layer = 0U; layer < s_m.n_layer; layer++) {
        char nm[32];
        const float *nw;
        uint32_t hd;
        uint32_t group;

        /* --- Attention --- */
        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_norm.weight", (unsigned)layer);
        nw = mm_f32(nm);
        if (nw == NULL) {
            return 0xFFFFFFFFU;
        }
        mm_rmsnorm(s_m.x, nw, s_m.h, s_m.d_embd);
#ifdef LLM_DIAGNOSTICS
        if (layer == 0U && pos == 0U) {
            IM_LOGI("MM|L0 after norm x0=%f h0=%f h1=%f nw0=%f",
                    (double)s_m.x[0], (double)s_m.h[0], (double)s_m.h[1],
                    (double)nw[0]);
        }
#endif

        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_q.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.h, s_m.q);
        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_k.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.h, s_m.k);
        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_v.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.h, s_m.v);
#ifdef LLM_DIAGNOSTICS
        if (layer == 0U && pos == 0U) {
            IM_LOGI("MM|L0 after qkv q0=%f k0=%f v0=%f qdims=%lu",
                    (double)s_m.q[0], (double)s_m.k[0], (double)s_m.v[0],
                    (unsigned long)mm_find("blk.0.attn_q.weight")->dims[0]);
        }
#endif

        /* 顺序很重要：先做 RoPE，再写 KV cache。
         *
         * 反过来（先存未旋转的 K）在 pos=0 时看不出问题，因为 θ=0，旋转是
         * 恒等变换，算出来的 logits 和参考实现对得上。从 pos=1 开始 K 缺少
         * 旋转，attention 分数全错，但输出仍然像模像样，只是语义漂移——这
         * 正是之前 prompt 后续位置 argmax 对不上的原因。 */
        mm_rope_prepare(pos);
        for (hd = 0U; hd < s_m.n_head; hd++) {
            mm_rope(s_m.q + hd * s_m.head_dim, s_m.head_dim);
        }
        for (hd = 0U; hd < s_m.n_head_kv; hd++) {
            mm_rope(s_m.k + hd * s_m.head_dim, s_m.head_dim);
        }

        memcpy(mm_kv_base(layer, 0U, pos), s_m.k,
               s_m.n_head_kv * s_m.head_dim * sizeof(float));
        memcpy(mm_kv_base(layer, 1U, pos), s_m.v,
               s_m.n_head_kv * s_m.head_dim * sizeof(float));

        group = s_m.n_head / s_m.n_head_kv;
        for (hd = 0U; hd < s_m.n_head; hd++) {
            uint32_t kvi = hd / group;
            const float *qh = s_m.q + hd * s_m.head_dim;
            float *ctx = s_m.attn + hd * s_m.head_dim;
            float maxs = -1e30f;
            float sum = 0.0f;
            uint32_t p;
            uint32_t i;

            /* 先算分数并取最大值，再 softmax 并加权求和。为了省内存，
             * 分数直接写进 ctx 的位置上暂存。 */
            for (i = 0U; i < s_m.head_dim; i++) {
                ctx[i] = 0.0f;
            }
            {
                for (p = 0U; p <= pos; p++) {
                    const float *ks = mm_kv_base(layer, 0U, p) + kvi * s_m.head_dim;
                    float dot = 0.0f;

                    for (i = 0U; i < s_m.head_dim; i++) {
                        dot += qh[i] * ks[i];
                    }
                    s_m.scratch[p] = dot / sqrtf((float)s_m.head_dim);
                    if (s_m.scratch[p] > maxs) {
                        maxs = s_m.scratch[p];
                    }
                }
                for (p = 0U; p <= pos; p++) {
                    s_m.scratch[p] = expf(s_m.scratch[p] - maxs);
                    sum += s_m.scratch[p];
                }
                for (p = 0U; p <= pos; p++) {
                    const float *vs = mm_kv_base(layer, 1U, p) + kvi * s_m.head_dim;
                    float w = s_m.scratch[p] / sum;

                    for (i = 0U; i < s_m.head_dim; i++) {
                        ctx[i] += w * vs[i];
                    }
                }
            }
        }

        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_output.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.attn, s_m.h);
        {
            uint32_t i;

            for (i = 0U; i < s_m.d_embd; i++) {
                s_m.x[i] += s_m.h[i];
            }
        }

        /* --- FFN --- */
        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_norm.weight", (unsigned)layer);
        nw = mm_f32(nm);
        mm_rmsnorm(s_m.x, nw, s_m.h, s_m.d_embd);
#ifdef LLM_DIAGNOSTICS
        if (layer == 0U && pos == 0U) {
            IM_LOGI("MM|L0 after norm x0=%f h0=%f h1=%f nw0=%f",
                    (double)s_m.x[0], (double)s_m.h[0], (double)s_m.h[1],
                    (double)nw[0]);
        }
#endif

        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_gate.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.h, s_m.gate);
        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_up.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.h, s_m.up);
        {
            uint32_t i;

            for (i = 0U; i < s_m.d_ff; i++) {
                s_m.act[i] = mm_silu(s_m.gate[i]) * s_m.up[i];
            }
        }
        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_down.weight", (unsigned)layer);
        mm_gemv(mm_find(nm), s_m.act, s_m.h);
        {
            uint32_t i;

#ifdef LLM_DIAGNOSTICS
            /* 每层收尾都抽样一次，谁先把 x 写成 nan/inf 一目了然。 */
            if (pos == 0U) {
                const mm_tensor_t *td = mm_find(nm);

                IM_LOGI("MM|L%lu ffn out h0=%f x0=%f act0=%f gate0=%f "
                        "downoff=%lu downdims=%lu,%lu actmax=%f",
                        (unsigned long)layer, (double)s_m.h[0],
                        (double)s_m.x[0], (double)s_m.act[0],
                        (double)s_m.gate[0],
                        (unsigned long)(td ? td->offset : 0U),
                        (unsigned long)(td ? td->dims[0] : 0U),
                        (unsigned long)(td ? td->dims[1] : 0U),
                        (double)s_m.act[0]);
            }
#endif
            for (i = 0U; i < s_m.d_embd; i++) {
                s_m.x[i] += s_m.h[i];
            }
        }
    }

    /* --- 输出投影 ---
     *
     * want_logits=0 时整段跳过：词表投影要把 6400*512 的 Q4 权重全读一遍，
     * 在每个 prompt token 上白做一次是纯粹的浪费。只有真正要采样时才做。 */
    if (want_logits == 0U) {
        return 0U;
    }

    return mm_project();
}

static uint32_t mm_project_impl(void)
{
    if(!s_m.x || !s_m.h)return UINT32_MAX;
    if (mm_f32("output_norm.weight") == NULL) {
        IM_LOGE("MM|missing output_norm.weight");
        return 0xFFFFFFFFU;
    }
    mm_rmsnorm(s_m.x, mm_f32("output_norm.weight"), s_m.h, s_m.d_embd);
    mm_gemv(mm_find("token_embd.weight"), s_m.h, s_m.logits);

    {
        uint32_t best = 0U;
        float bestv = s_m.logits[0];
        uint32_t i;
        /* 打头几个 logits 出来，能立刻看出是全 0、NaN、还是不合理的均匀值。 */
#ifdef LLM_DIAGNOSTICS
        static uint32_t s_dbg_count;
#endif

        for (i = 1U; i < s_m.n_vocab; i++) {
            if (s_m.logits[i] > bestv) {
                bestv = s_m.logits[i];
                best = i;
            }
        }
#ifdef LLM_DIAGNOSTICS
        if (s_dbg_count < 20U) {
            s_dbg_count++;
            IM_LOGI("MM|dbg pos=%lu best=%lu bestv=%f logits270=%f logits453=%f "
                    "logits0=%f x0=%f",
                    (unsigned long)s_m.dbg_pos, (unsigned long)best,
                    (double)bestv, (double)s_m.logits[270],
                    (double)s_m.logits[453], (double)s_m.logits[0],
                    (double)s_m.x[0]);
        }
#endif
        return best;
    }
}

/* ==========================================================================
 * 模型加载
 * ========================================================================== */

/** @brief 解析 header 和描述符。 */
static int mm_parse_header(void)
{
    const uint8_t *p = s_m.flat;
    uint32_t magic = mm_rd32(p);
    uint32_t i;

    if (magic != MM_MAGIC) {
        IM_LOGE("MM|bad magic 0x%08lx", (unsigned long)magic);
        return -1;
    }
    s_m.n_tensors = mm_rd32(p + 8U);
    s_m.n_layer = mm_rd32(p + 16U);
    s_m.d_embd = mm_rd32(p + 20U);
    s_m.d_ff = mm_rd32(p + 24U);
    s_m.n_head = mm_rd32(p + 28U);
    s_m.n_head_kv = mm_rd32(p + 32U);
    s_m.n_vocab = mm_rd32(p + 36U);
    s_m.head_dim = mm_rd32(p + 40U);
    memcpy(&s_m.rope_base, p + 48U, 4U);
    memcpy(&s_m.eps, p + 52U, 4U);

    if (s_m.n_tensors > MM_MAX_TENSORS) {
        IM_LOGE("MM|too many tensors %lu", (unsigned long)s_m.n_tensors);
        return -1;
    }

    for (i = 0U; i < s_m.n_tensors; i++) {
        const uint8_t *d = p + 64U + i * MM_DESC_BYTES;
        mm_tensor_t *t = &s_m.tensors[i];

        memcpy(t->name, d, 24U);
        t->name[24] = '\0';
        t->type = d[24];
        t->ndims = d[25];
        /* 描述符布局（与 gguf2flat.py 的 struct.pack("<24sBB3IQI") 对应）：
         *   0  name[24]
         *   24 type   u8
         *   25 ndims  u8
         *   26 dims   u32[3]   -> 26..37
         *   38 offset u64      -> 38..45   <-- 8 字节，不是 4
         *   46 n_elem u32      -> 46..49
         *   50 pad to 56
         * 第一版把 offset 当 4 字节读、n_elem 从 42 开始读，两个字段都错位，
         * 于是所有张量都指到了错误的内存，logits 全是 inf。 */
        t->dims[0] = mm_rd32(d + 26U);
        t->dims[1] = mm_rd32(d + 30U);
        t->dims[2] = mm_rd32(d + 34U);
        t->offset = (uint64_t)mm_rd32(d + 38U) |
                    ((uint64_t)mm_rd32(d + 42U) << 32);
        t->n_elem = mm_rd32(d + 46U);
    }

    IM_LOGI("MM|model layers=%lu d=%lu ffn=%lu heads=%lu/%lu vocab=%lu hd=%lu",
            (unsigned long)s_m.n_layer, (unsigned long)s_m.d_embd,
            (unsigned long)s_m.d_ff, (unsigned long)s_m.n_head,
            (unsigned long)s_m.n_head_kv, (unsigned long)s_m.n_vocab,
            (unsigned long)s_m.head_dim);
    IM_LOGI("MM|rope=%.0f eps=%.7f tensors=%lu",
            (double)s_m.rope_base, (double)s_m.eps,
            (unsigned long)s_m.n_tensors);
    return 0;
}

/** @brief 分配工作区。
 *
 * 幂等：已有分配先全部释放再重来。第一版每次调用都 malloc 一批新的，
 * 界面里反复调用会一路漏到 OOM。 */
static void m_free_workspace(void)
{
    llm_free(s_m.x);        s_m.x = NULL;
    llm_free(s_m.h);        s_m.h = NULL;
    llm_free(s_m.q);        s_m.q = NULL;
    llm_free(s_m.k);        s_m.k = NULL;
    llm_free(s_m.v);        s_m.v = NULL;
    llm_free(s_m.attn);     s_m.attn = NULL;
    llm_free(s_m.gate);     s_m.gate = NULL;
    llm_free(s_m.up);       s_m.up = NULL;
    llm_free(s_m.act);      s_m.act = NULL;
    llm_free(s_m.logits);   s_m.logits = NULL;
    llm_free(s_m.scratch);  s_m.scratch = NULL;
    llm_free(s_m.rope_cos); s_m.rope_cos = NULL;
    llm_free(s_m.rope_sin); s_m.rope_sin = NULL;
    llm_free(s_m.kvcache);  s_m.kvcache = NULL;
    s_m.ctx = 0U;
}

static int mm_alloc_workspace(uint32_t ctx)
{
    uint32_t d = s_m.d_embd;
    uint32_t kv_dim = s_m.n_head_kv * s_m.head_dim;

    m_free_workspace();

    if (!s_m.flat_bytes || !ctx ||
        (uint64_t)s_m.n_layer * 2U * ctx * kv_dim * sizeof(float) > SIZE_MAX ||
        (uint64_t)ctx * sizeof(float) > SIZE_MAX) return -1;
    s_m.x = (float *)llm_malloc(d * sizeof(float));
    s_m.h = (float *)llm_malloc(d * sizeof(float));
    s_m.q = (float *)llm_malloc(s_m.n_head * s_m.head_dim * sizeof(float));
    s_m.k = (float *)llm_malloc(kv_dim * sizeof(float));
    s_m.v = (float *)llm_malloc(kv_dim * sizeof(float));
    s_m.attn = (float *)llm_malloc(s_m.n_head * s_m.head_dim * sizeof(float));
    s_m.gate = (float *)llm_malloc(s_m.d_ff * sizeof(float));
    s_m.up = (float *)llm_malloc(s_m.d_ff * sizeof(float));
    s_m.act = (float *)llm_malloc(s_m.d_ff * sizeof(float));
    s_m.logits = (float *)llm_malloc(s_m.n_vocab * sizeof(float));
    s_m.scratch = (float *)llm_malloc(ctx * sizeof(float));
    s_m.rope_cos = (float *)llm_malloc((s_m.head_dim / 2U) * sizeof(float));
    s_m.rope_sin = (float *)llm_malloc((s_m.head_dim / 2U) * sizeof(float));
    s_m.kvcache = (float *)llm_malloc((size_t)s_m.n_layer * 2U * ctx * kv_dim *
                                  sizeof(float));

    if ((s_m.x == NULL) || (s_m.h == NULL) || (s_m.q == NULL) ||
        (s_m.k == NULL) || (s_m.v == NULL) || (s_m.attn == NULL) ||
        (s_m.gate == NULL) || (s_m.up == NULL) || (s_m.act == NULL) ||
        (s_m.logits == NULL) || (s_m.scratch == NULL) || (s_m.rope_cos == NULL) || (s_m.rope_sin == NULL) || (s_m.kvcache == NULL)) {
        IM_LOGE("MM|workspace alloc failed");
        m_free_workspace();
        return -1;
    }
    s_m.ctx = ctx;
    IM_LOGI("MM|workspace ok ctx=%lu kv=%luKiB",
            (unsigned long)ctx,
            (unsigned long)((size_t)s_m.n_layer * 2U * ctx * kv_dim *
                            sizeof(float) / 1024U));
    return 0;
}

/**
 * @brief 为 flat 模型分配 64 字节对齐的缓冲。
 *
 * 不能直接用 malloc：newlib 只保证 8 字节对齐，而 NAND 的 DMA 通路要求
 * 64 字节。第一版就是这么在读模型时拿到 80030f88 然后被拒的。
 * 多要 63 字节再向上取整，代价可以忽略。
 */
void *mm_alloc_flat(uint32_t bytes)
{
    uint8_t *raw;
    mm_deinit();
    if (bytes < 64U || bytes > UINT32_MAX - 63U) return NULL;
    raw = (uint8_t *)llm_malloc((size_t)bytes + 63U);
    uintptr_t aligned;

    if (raw == NULL) {
        return NULL;
    }
    aligned = ((uintptr_t)raw + 63U) & ~(uintptr_t)63U;
    s_m.flat = (uint8_t *)aligned;
    s_m.flat_raw = raw;
    s_m.flat_capacity = bytes;
    return s_m.flat;
}

int mm_attach(uint32_t flat_bytes)
{
    m_free_workspace();
    s_m.flat_bytes = 0;
    if (flat_bytes > s_m.flat_capacity ||
        flat_validate(s_m.flat, flat_bytes, MM_MAX_TENSORS, flat_bytes, NULL) != 0)
        return -1;
    s_m.flat_bytes = flat_bytes;
    if (mm_parse_header() != 0) {
        return -1;
    }
    return 0;
}

/* ==========================================================================
 * 对外入口
 * ========================================================================== */

/** @brief 释放工作区与模型缓冲。
 *
 * 两个模型共存后，切换引擎必须真的把上一份内存还回去；否则第二次 init
 * 就再也拿不到 13.89 MiB。可重复调用。 */
void mm_deinit(void)
{
    s_mm_cancel=NULL;
    m_free_workspace();
    llm_free(s_m.flat_raw); s_m.flat_raw = NULL;
    s_m.flat = NULL;
    s_m.flat_bytes = 0U;
    s_m.flat_capacity = 0U;
    s_m.ctx = 0U;
    s_m.n_tensors = 0U;
    IM_LOGI("MM|deinit done");
}

/** @brief 清空 KV cache，开一段新对话。权重不动。 */
void mm_reset(void)
{
    if ((s_m.kvcache != NULL) && (s_m.ctx != 0U)) {
        uint32_t kv_dim = s_m.n_head_kv * s_m.head_dim;

        memset(s_m.kvcache, 0, (size_t)s_m.n_layer * 2U * s_m.ctx * kv_dim *
                               sizeof(float));
    }
}

/**
 * @brief 单步前向。
 *
 * @param tok          输入 token
 * @param pos          该 token 的位置，必须 < ctx
 * @param want_logits  非 0 时做输出投影并给出 argmax
 * @param out_tok      want_logits 非 0 时写回 argmax
 * @return 0 成功，-1 失败（含 pos 越界、张量缺失）。
 */
int mm_forward_step(uint32_t tok, uint32_t pos, uint32_t want_logits,
                    uint32_t *out_tok)
{
    uint32_t best = mm_forward_ex(tok, pos, want_logits);

    if (best == 0xFFFFFFFFU) {
        return -1;
    }
    if ((want_logits != 0U) && (out_tok != NULL)) {
        *out_tok = best;
    }
    return 0;
}

/**
 * @brief 分配工作区（对外入口）。
 *
 * 内部 mm_alloc_workspace 是 static，适配器需要显式指定 ctx，所以暴露这个。
 * @return 0 成功，-1 失败。
 */
int mm_alloc_workspace_public(uint32_t ctx)
{
    return mm_alloc_workspace(ctx);
}

/**
 * @brief 返回模型参数指纹，供界面显示与日志核对。
 */
void mm_describe(uint32_t *n_layer, uint32_t *d_embd, uint32_t *vocab)
{
    if (n_layer != NULL) { *n_layer = s_m.n_layer; }
    if (d_embd != NULL)  { *d_embd = s_m.d_embd; }
    if (vocab != NULL)   { *vocab = s_m.n_vocab; }
}

/** @brief 生成入口。 */
int mm_generate(const uint32_t *prompt, uint32_t prompt_len, uint32_t n_gen)
{
    uint32_t pos = 0U;
    uint32_t i;
    uint32_t next = 0U;
    uint64_t t0;
    uint32_t gen = 0U;

    if (!prompt || !prompt_len || n_gen > UINT32_MAX - prompt_len ||
        mm_alloc_workspace(prompt_len + n_gen) != 0) {
        return -1;
    }

    IM_LOGI("MM|prompt_len=%lu n_gen=%lu",
            (unsigned long)prompt_len, (unsigned long)n_gen);

    /* 最后一个 prompt token 必须取 logits：它是第一个生成 token 的来源。
     * 中间位置全部跳过词表投影，省掉每 token 一次的全词表读。 */
    for (i = 0U; i < prompt_len; i++) {
        uint32_t want = ((i + 1U) == prompt_len) ? 1U : 0U;

        next = mm_forward_ex(prompt[i], pos, want);
        pos++;
        if (next == 0xFFFFFFFFU) {
            IM_LOGE("MM|forward failed in prompt");
            return -1;
        }
    }
    IM_LOGI("MM|prompt done, next=%lu", (unsigned long)next);

    t0 = sys_time_get_us();
    for (gen = 0U; gen < n_gen; gen++) {
        uint64_t tt = sys_time_get_us();

        if (gen > 0U) {
            next = mm_forward_ex(next, pos++, 1U);
            if (next == UINT32_MAX) return -1;
        }
        IM_LOGI("MM|TOKEN|%lu|%lu|%lums", (unsigned long)gen,
                (unsigned long)next,
                (unsigned long)((sys_time_get_us() - tt) / 1000ULL));
    }

    IM_LOGI("MM|gen %lu tokens in %lums (%lu us/decode-step)",
            (unsigned long)n_gen,
            (unsigned long)((sys_time_get_us() - t0) / 1000ULL),
            (unsigned long)((sys_time_get_us() - t0) / (n_gen > 1U ? n_gen - 1U : 1U)));
    return 0;
}

uint32_t mm_project(void)
{
    uint64_t start=LP_TIME();
    uint32_t ret=mm_project_impl();
    LP_PROJECT(start);return ret;
}
