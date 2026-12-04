/**
 * @file spill.c
 * @brief 婧㈠嚭娴佸紡鎺ㄧ悊寮曟搸锛氭ā鍨嬪ぇ浜?PSRAM锛屾寜闇€浠?NAND 璋冮〉銆? *
 * ## 涓轰粈涔堥渶瑕佽繖涓枃浠? *
 * SmolLM2-135M 杞垚 Q4_0 鏄?72.57 MiB锛岃€屾澘瀛愬彲鐢ㄥ爢绾?31 MiB銆傛暣瑁呭父椹? * 璺嚎锛坢m.c锛夊湪杩欓噷鐩存帴澶辨晥鈥斺€旀ā鍨嬫牴鏈斁涓嶄笅銆? *
 * ## 鏍稿績鎬濇兂
 *
 * 鏉冮噸鐨?*浣跨敤鏄弗鏍肩殑椤哄簭灞€閮ㄦ€?*锛氫竴涓?token 鐨勫墠鍚戞寜 layer 0..N 渚濇
 * 璁块棶姣忓眰鐨?5 涓潈閲嶇煩闃碉紝灞傚唴椤哄簭鍥哄畾銆傛墍浠ヤ笉闇€瑕佹暣涓ā鍨嬮┗鐣欙紝鍙渶瑕? * 涓€涓冻澶熸斁涓?*涓€灞?*鐨勭獥鍙ｏ細
 *
 *     layer_size 鈮?(d*d*2 + d*ffn*3) / 32 * 18
 *                = (576*576*2 + 576*1536*3) / 32 * 18 鈮?1.6 MiB
 *
 * 绐楀彛鍙?4 灞傛繁搴︼紙绾?6.4 MiB锛夌暀鍑洪鍙栦綑閲忋€傛瘡娆℃崲灞傛椂浠?NAND 璇昏灞傜殑
 * 鍏ㄩ儴鏉冮噸锛岃鐨勬椂闂村氨鏄?io锛岀畻鐨勬椂闂村氨鏄?compute銆? *
 * ## 杩欎笌"鏁磋甯搁┗"鐨勬湰璐ㄥ尯鍒? *
 * 甯搁┗锛歂AND 鍙涓€娆★紙13.89 MiB锛?.0 绉掞級锛屼箣鍚庢瘡 token 468 ms 鍏ㄦ槸璁＄畻銆? * 娴佸紡锛氭瘡涓?token 閮借閲嶈鎵€鏈夊眰锛?2.57 MiB锛夛紝io 涓?compute 涓茶鍙犲姞銆? * 鍥犳娴佸紡璺嚎鐨勬瘡 token 鑰楁椂 鈮?72.57/13.53 s + 璁＄畻鏃堕棿 鈮?5.4 s + 璁＄畻锛? * 杩欏氨鏄负浠€涔堝繀椤诲仛娴佹按绾块噸鍙狅紙tR 闅愯棌锛夈€? *
 * ## token_embd 鐨勭壒娈婂鐞? *
 * token_embd 鏄?[576, 49152] = 16.0 MiB锛屾瘮鏁翠釜绐楀彛杩樺ぇ锛岃€屼笖锛? *   - 杈撳叆渚у彧闇€鏌ヤ竴琛岋紙576 涓潈閲嶏紝36 block锛?48 瀛楄妭锛? *   - 杈撳嚭渚ч渶瑕佸拰鍏ㄩ儴 49152 琛屽仛鐐圭Н
 * 鎵€浠?embedding 涓嶉┗鐣欙紝杈撳叆鏌ヨ〃鎸夎璇伙紝杈撳嚭鎶曞奖鎸夎鍧楁祦寮忔壂鎻忋€? */

#include "spill.h"
#include "flat_model.h"
#include "llm_prefill.h"
#include "llm_profile.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "llm_alloc.h"

#include "im_error.h"
#include "im_log.h"
#include "im_time.h"

/* ==========================================================================
 * flat 鏍煎紡锛堜笌 gguf2flat.py 涓€鑷达紝瑙?mm.c 鐨勮鏄庯級
 * ========================================================================== */

#define SP_MAGIC     (0x31424733U)
#define SP_TYPE_F32  (0U)
#define SP_TYPE_Q4_0 (2U)
/* Keep in lockstep with MM_DESC_BYTES in mm.c and with gguf2flat.py's
 * <24sBB3IQI>. One firmware reads both models, so one layout has to serve
 * both; 64 here used to disagree with 56 there and SmolLM2 would not parse. */
#define SP_DESC_BYTES (56U)
#define SP_MAX_TENSORS (320U)
#define SP_ALIGN (2048U)

/** @brief 寮犻噺鎻忚堪绗︺€?*/
typedef struct {
    char     name[33];
    uint8_t  type;
    uint8_t  ndims;
    uint32_t dims[3];
    uint64_t offset;   /**< flat 鏂囦欢鍐呯粷瀵瑰亸绉伙紝鍙锛屾案涓嶆敼鍐?*/
    uint32_t n_elem;
    uint32_t win_off;  /**< 瑁呭叆绐楀彛鍚庣殑绐楀彛鍐呭亸绉伙紱鏈鍏ユ椂鏃犳剰涔?*/
    uint8_t  in_window;
} sp_tensor_t;

/** @brief 娴佸紡寮曟搸鍙ユ焺銆?*/
typedef struct {
    sp_tensor_t tensors[SP_MAX_TENSORS];
    uint32_t    n_tensors;

    uint32_t n_layer, d_embd, d_ff, n_head, n_head_kv, n_vocab, head_dim;
    float    rope_base, eps;

    /* 绐楀彛锛氬绾?window_layers 灞傜殑鏉冮噸 */
    uint8_t *window;         /**< 瀹為檯浣跨敤鍖猴紙宸叉寜 64 瀵归綈锛?*/
    uint8_t *window_raw;     /**< malloc 鍘熷鎸囬拡 */
    uint32_t window_bytes;
    uint32_t window_layers;
    uint32_t loaded_first;   /**< 绐楀彛褰撳墠瑕嗙洊鐨勮捣濮嬪眰 */
    uint8_t *active_window; /* current layer may live in the immutable cache */
    uint8_t *cache_raw,*cache;
    uint32_t cache_count,cache_bytes,cache_layer[2],cache_offset[2];
    int cache_enabled;
    uint8_t *prefetch_raw,*prefetch;
    uint32_t prefetch_capacity,prefetch_layer,prefetch_size;
    int prefetch_pending,prefetch_enabled;
    sp_prefetch_ops prefetch_ops;
    struct {uint64_t offset;uint32_t bytes;} spans[(SP_MAX_TENSORS-2U)/9U];
    uint32_t loaded_count;   /**< 瑕嗙洊灞傛暟锛? 琛ㄧず绌?*/

    /* token_embd 涓嶉┗鐣欙細澶ぇ锛?6 MiB锛夛紝杈撳叆鎸夎璇汇€佽緭鍑烘寜鍧楁壂 */
    uint64_t token_embd_off;
    uint32_t token_embd_dim0;
    uint8_t *rowbuf;
    uint8_t *rowbuf_raw;
    uint32_t rowbuf_bytes;

    /* 婵€娲荤紦鍐?*/
    float *x, *h, *q, *k, *v, *attn, *gate, *up, *act, *scratch;
    void *kvcache;
    float *kv_layer;
    float *rope_cos, *rope_sin;
    uint32_t ctx;

    /* 缁熻 */
    uint64_t io_bytes, io_us, compute_us;
    uint32_t page_misses;
} sp_model_t;

static sp_model_t s_sp;
#ifdef LLM_KV_FP16
#define SP_KV_FP16 1U
#define SP_KV_BYTES 2U
#else
#define SP_KV_FP16 0U
#define SP_KV_BYTES 4U
#endif

/** @brief NAND 璇诲洖璋冿紝鐢?main 娉ㄥ叆銆?*/
static sp_nand_read_fn s_read_fn;
static int sp_cancelled(void);

/* ==========================================================================
 * 灏忓伐鍏? * ========================================================================== */

static float sp_fp16(uint16_t h)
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

static uint32_t sp_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/** @brief 寮犻噺鍗犵敤鐨?flat 瀛楄妭鏁般€?*/
static uint32_t sp_tensor_bytes(const sp_tensor_t *t)
{
    return (uint32_t)fq_bytes(t->type,t->n_elem);
}

/**
 * @brief Find a tensor by name, tolerating a truncated stored name.
 *
 * The .flat name field is 24 bytes, but SmolLM2 has 20 tensors whose names are
 * 25 characters: every `blk.10.attn_output.weight` and up. Storing them
 * truncates to `blk.10.attn_output.weig`, so a plain strcmp against the full
 * name misses -- hardware reported exactly "SP|missing blk.10.attn_output.weight"
 * and every layer >= 10 would have failed the same way.
 *
 * Comparing on the stored length fixes it. This is safe here because truncating
 * every name in this vocabulary to 24 bytes produces no collisions (measured:
 * 272 tensors, 20 names of 25 bytes, 0 clashes), and because layers differ in a
 * prefix that survives truncation (`blk.10.` vs `blk.1.`).
 */
static const sp_tensor_t *sp_find(const char *name)
{
    uint32_t i;

    for (i = 0U; i < s_sp.n_tensors; i++) {
        const char *have = s_sp.tensors[i].name;
        if (strncmp(have, name, 24U) == 0) {
            return &s_sp.tensors[i];
        }
    }
    return NULL;
}

/* ==========================================================================
 * 绐楀彛绠＄悊
 * ========================================================================== */

/** @brief 涓€灞傜殑鏉冮噸鎬诲瓧鑺傛暟锛堜笉鍚?norm锛夈€?*/
static uint32_t sp_layer_bytes(uint32_t layer)
{
    uint64_t total = 0;
    uint32_t i;
    char prefix[24];
    snprintf(prefix, sizeof(prefix), "blk.%u.", (unsigned)layer);
    for (i = 0; i < s_sp.n_tensors; ++i) {
        const sp_tensor_t *t = &s_sp.tensors[i];
        if (!strncmp(t->name, prefix, strlen(prefix)))
            total += ((uint64_t)sp_tensor_bytes(t) + SP_ALIGN - 1U) / SP_ALIGN * SP_ALIGN;
    }
    return total <= UINT32_MAX ? (uint32_t)total : 0;
}

/**
 * @brief 鎶婄獥鍙ｆ崲鎴?[first, first+count) 杩欎簺灞傘€? *
 * 杩欐槸鏁翠釜寮曟搸鍞竴鐨?io 鍏ュ彛銆傝繑鍥炲€煎垎寮€璁板綍 io 鏃堕棿鍜屽瓧鑺傛暟锛屼緵涓婂眰绠? * io/compute 鎷嗗垎銆? */
static int sp_window_load_sync(uint32_t first, uint32_t count)
{
    static const char *suffix[] = {
        "attn_q.weight", "attn_k.weight", "attn_v.weight",
        "attn_output.weight", "ffn_gate.weight", "ffn_up.weight",
        "ffn_down.weight", "attn_norm.weight", "ffn_norm.weight"
    };
    uint64_t t0;
    uint32_t cursor = 0U;
    uint32_t layer;

    if(!count || first>=s_sp.n_layer || count>s_sp.n_layer-first)return -1;
    if ((s_sp.loaded_count == count) && (s_sp.loaded_first == first)) {
        return 0;   /* 鍛戒腑锛屼笉鐢ㄨ */
    }

    s_sp.loaded_count = 0U;
    for (layer = 0; layer < s_sp.n_tensors; ++layer)
        s_sp.tensors[layer].in_window = 0U;
    s_sp.active_window=s_sp.window;
    t0 = sys_time_get_us();
    s_sp.page_misses++;

    /* Native v2 files normally store all nine tensors of a layer contiguously.
     * Read the verified span once, retaining natural 64-byte tensor alignment.
     * Legacy/interleaved layouts keep the packed per-tensor path below. */
    uint64_t lo=UINT64_MAX,hi=0,sum=0;uint32_t found=0;
    for(layer=first;layer<first+count;++layer) {
        char prefix[24];snprintf(prefix,sizeof(prefix),"blk.%u.",(unsigned)layer);
        size_t plen=strlen(prefix);
        for(uint32_t i=0;i<s_sp.n_tensors;++i) {
            sp_tensor_t *t=&s_sp.tensors[i];
            if(!strncmp(t->name,prefix,plen)) {
                uint32_t bytes=sp_tensor_bytes(t);
                if(t->offset<lo)lo=t->offset;
                if(t->offset+bytes>hi)hi=t->offset+bytes;
                sum+=bytes;++found;
            }
        }
    }
    if(found==9U*count && hi>=lo && hi-lo==sum && sum<=s_sp.window_bytes) {
        if(s_read_fn(lo,s_sp.window,(uint32_t)sum))return -1;
        for(uint32_t i=0;i<s_sp.n_tensors;++i) {
            sp_tensor_t *t=&s_sp.tensors[i];
            if(t->offset>=lo && t->offset<hi) {
                t->win_off=(uint32_t)(t->offset-lo);t->in_window=1;
            }
        }
        s_sp.io_bytes+=sum;
        goto loaded;
    }

    for (layer = first; layer < (first + count); layer++) {
        uint32_t i;

        for (i = 0U; i < (uint32_t)(sizeof(suffix) / sizeof(suffix[0])); i++) {
            char nm[44];
            const sp_tensor_t *t;
            uint32_t bytes;
            uint32_t aligned;

            (void)snprintf(nm, sizeof(nm), "blk.%u.%s", (unsigned)layer,
                           suffix[i]);
            t = sp_find(nm);
            if (t == NULL) {
                IM_LOGE("SP|missing %s", nm);
                return -1;
            }
            bytes = sp_tensor_bytes(t);
            aligned = ((bytes + SP_ALIGN - 1U) / SP_ALIGN) * SP_ALIGN;
            if (aligned > s_sp.window_bytes - cursor) {
                IM_LOGE("SP|window overflow at %s (%lu+%lu > %lu)",
                        nm, (unsigned long)cursor, (unsigned long)aligned,
                        (unsigned long)s_sp.window_bytes);
                return -1;
            }
            if (s_read_fn(t->offset, s_sp.window + cursor, bytes) != 0) {
                IM_LOGE("SP|nand read failed for %s", nm);
                return -1;
            }
            /* 璁板綍绐楀彛鍐呬綅缃€備笉鑳芥敼鍐?t->offset 鈥斺€?閭ｆ槸 flat 鏂囦欢鐨勭湡瀹?             * 鍋忕Щ锛宼oken_embd 鍜屽悗缁噸鏂拌绐楅兘瑕佺敤瀹冦€?*/
            {
                sp_tensor_t *mut = (sp_tensor_t *)t;

                mut->win_off = cursor;
            }
            cursor += aligned;
            s_sp.io_bytes += bytes;
        }
    }
loaded:
    for(layer=first;layer<first+count;++layer) {
        char prefix[24];snprintf(prefix,sizeof(prefix),"blk.%u.",(unsigned)layer);
        size_t plen=strlen(prefix);
        for(uint32_t i=0;i<s_sp.n_tensors;++i)
            if(!strncmp(s_sp.tensors[i].name,prefix,plen))s_sp.tensors[i].in_window=1;
    }
    s_sp.io_us += (sys_time_get_us() - t0);
    s_sp.loaded_first = first;
    s_sp.loaded_count = count;
    return 0;
}

/* The inference owner consumes every outstanding operation before any source
 * reuse or buffer release. Only this owner updates engine/profile counters. */
static int sp_prefetch_drain(void)
{
    if(!s_sp.prefetch_pending)return 0;
    uint64_t start=sys_time_get_us();
    int ret=s_sp.prefetch_ops.wait(s_sp.prefetch_ops.context);
    s_sp.prefetch_pending=0;
    s_sp.io_us+=sys_time_get_us()-start;
    if(!ret)s_sp.io_bytes+=s_sp.prefetch_size;
    return ret;
}
int sp_prefetch_mode(int enabled)
{
    int ret=sp_prefetch_drain();
    s_sp.prefetch_enabled=enabled && s_sp.prefetch && s_sp.prefetch_ops.start;
    if(s_sp.prefetch_enabled)s_sp.loaded_count=0;
    return ret || (enabled && !s_sp.prefetch_enabled)?-1:0;
}
/* Both optimizations require verified, contiguous native layer spans. */
static int sp_layer_spans(uint32_t *largest)
{
    if(!s_sp.window || s_sp.window_layers!=1)return -1;
    *largest=0;
    for(uint32_t l=0;l<s_sp.n_layer;++l) {
        char prefix[24];snprintf(prefix,sizeof(prefix),"blk.%u.",(unsigned)l);
        size_t plen=strlen(prefix);uint64_t lo=UINT64_MAX,hi=0,sum=0;unsigned found=0;
        for(uint32_t i=0;i<s_sp.n_tensors;++i) {
            sp_tensor_t *t=&s_sp.tensors[i];
            if(!strncmp(t->name,prefix,plen)) {
                uint32_t n=sp_tensor_bytes(t);
                if(t->offset<lo)lo=t->offset;
                if(t->offset+n>hi)hi=t->offset+n;
                sum+=n;++found;
            }
        }
        if(found!=9 || hi<lo || hi-lo!=sum || sum>s_sp.window_bytes || sum>UINT32_MAX-63U)return -1;
        s_sp.spans[l].offset=lo;s_sp.spans[l].bytes=(uint32_t)sum;
        if(sum>*largest)*largest=(uint32_t)sum;
    }
    return 0;
}
static int sp_cache_index(uint32_t layer)
{
    if(s_sp.cache_enabled)for(uint32_t i=0;i<s_sp.cache_count;++i)
        if(s_sp.cache_layer[i]==layer)return (int)i;
    return -1;
}
int sp_cache_mode(int enabled)
{
    int ret=sp_prefetch_drain();
    s_sp.cache_enabled=enabled && s_sp.cache_count;
    s_sp.loaded_count=0;
    return ret || (enabled && !s_sp.cache_enabled)?-1:0;
}
int sp_cache_enable(uint32_t budget)
{
    uint32_t largest=0,total=0,count=0,layers[2],offsets[2];
    if(s_sp.cache_raw || !s_sp.kvcache || sp_prefetch_drain() ||
       budget<64 || sp_layer_spans(&largest))return -1;
    /* Pin at most two largest layers; the caller reserves scratch separately. */
    for(unsigned k=0;k<2;++k) {
        uint32_t best=UINT32_MAX;
        for(uint32_t l=0;l<s_sp.n_layer;++l) {
            if(k && layers[0]==l)continue;
            if(best==UINT32_MAX || s_sp.spans[l].bytes>s_sp.spans[best].bytes)best=l;
        }
        if(best==UINT32_MAX)break;
        uint32_t bytes=(s_sp.spans[best].bytes+63U)&~63U;
        if(bytes>budget-64U-total)break;
        layers[count]=best;offsets[count++]=total;total+=bytes;
    }
    if(!count)return -1;
    uint8_t *raw=llm_malloc(total+63U);
    if(!raw)return -1;
    uint8_t *data=(uint8_t *)(((uintptr_t)raw+63U)&~(uintptr_t)63U);
    for(uint32_t i=0;i<count;++i) {
        uint64_t start=sys_time_get_us();
        int ret=s_read_fn(s_sp.spans[layers[i]].offset,data+offsets[i],s_sp.spans[layers[i]].bytes);
        s_sp.io_us+=sys_time_get_us()-start;
        if(ret || sp_cancelled()){llm_free(raw);return -1;}
        s_sp.io_bytes+=s_sp.spans[layers[i]].bytes;
    }
    s_sp.cache_raw=raw;s_sp.cache=data;s_sp.cache_count=count;s_sp.cache_bytes=total;
    memcpy(s_sp.cache_layer,layers,count*sizeof(*layers));
    memcpy(s_sp.cache_offset,offsets,count*sizeof(*offsets));
    s_sp.cache_enabled=1;s_sp.loaded_count=0;
    IM_LOGI("SP|weight_cache|enabled|layers=%u|bytes=%u",(unsigned)count,(unsigned)total);
    return 0;
}
int sp_prefetch_enable(const sp_prefetch_ops *ops)
{
    uint32_t largest=0;
    if(!ops || !ops->start || !ops->wait || s_sp.prefetch || sp_layer_spans(&largest))return -1;
    s_sp.prefetch_raw=llm_malloc(largest+63U);
    if(!s_sp.prefetch_raw)return -1;
    s_sp.prefetch=(uint8_t *)(((uintptr_t)s_sp.prefetch_raw+63U)&~(uintptr_t)63U);
    s_sp.prefetch_capacity=largest;s_sp.prefetch_ops=*ops;s_sp.prefetch_enabled=1;
    /* Invalidate a pre-existing hit so the first sequential pass starts prefetch. */
    s_sp.loaded_count=0;
    IM_LOGI("SP|prefetch|enabled|extra_bytes=%u",(unsigned)largest);
    return 0;
}
static int sp_window_load(uint32_t first,uint32_t count)
{
    if(!count || first>=s_sp.n_layer || count>s_sp.n_layer-first)return -1;
    if(s_sp.loaded_count==count && s_sp.loaded_first==first)return 0;
    int cached=count==1?sp_cache_index(first):-1;
    if((!s_sp.prefetch_enabled || count!=1) && cached<0) {
        if(sp_prefetch_drain())return -1;
        return sp_window_load_sync(first,count);
    }
    s_sp.loaded_count=0;
    for(uint32_t i=0;i<s_sp.n_tensors;++i)s_sp.tensors[i].in_window=0;
    int ready=s_sp.prefetch_pending && s_sp.prefetch_layer==first;
    if(sp_prefetch_drain())return -1;
    if(cached>=0) {
        s_sp.active_window=s_sp.cache+s_sp.cache_offset[cached];
    } else if(ready) {
        uint8_t *p=s_sp.window;s_sp.window=s_sp.prefetch;s_sp.prefetch=p;
        p=s_sp.window_raw;s_sp.window_raw=s_sp.prefetch_raw;s_sp.prefetch_raw=p;
        uint32_t cap=s_sp.window_bytes;s_sp.window_bytes=s_sp.prefetch_capacity;s_sp.prefetch_capacity=cap;
    } else {
        uint64_t start=sys_time_get_us();
        int ret=s_read_fn(s_sp.spans[first].offset,s_sp.window,s_sp.spans[first].bytes);
        s_sp.io_us+=sys_time_get_us()-start;
        if(ret)return -1;
        s_sp.io_bytes+=s_sp.spans[first].bytes;
    }
    if(cached<0)s_sp.active_window=s_sp.window;
    uint64_t lo=s_sp.spans[first].offset,hi=lo+s_sp.spans[first].bytes;
    for(uint32_t i=0;i<s_sp.n_tensors;++i) {
        sp_tensor_t *t=&s_sp.tensors[i];
        if(t->offset>=lo && t->offset<hi) {
            t->win_off=(uint32_t)(t->offset-lo);t->in_window=1;
        }
    }
    s_sp.loaded_first=first;s_sp.loaded_count=1;++s_sp.page_misses;
    if(s_sp.prefetch_enabled && first+1<s_sp.n_layer &&
       sp_cache_index(first+1)<0 && !sp_cancelled()) {
        uint32_t next=first+1;
        if(s_sp.prefetch_ops.start(s_sp.prefetch_ops.context,s_sp.spans[next].offset,
            s_sp.prefetch,s_sp.spans[next].bytes))return -1;
        s_sp.prefetch_layer=next;s_sp.prefetch_size=s_sp.spans[next].bytes;
        s_sp.prefetch_pending=1;
    }
    return 0;
}

/** @brief 寮犻噺鍦ㄧ獥鍙ｉ噷鐨勬暟鎹寚閽堛€?*/
static const uint8_t *sp_data(const sp_tensor_t *t)
{
    if ((t == NULL) || (t->in_window == 0U)) {
        IM_LOGE("SP|sp_data on tensor not in window");
        return s_sp.window;   /* 杩斿洖鏈夋晥鎸囬拡锛岄伩鍏嶈В寮曠敤 NULL 鐩存帴宕?*/
    }
    return s_sp.active_window + t->win_off;
}

/* ==========================================================================
 * 绠楀瓙
 * ========================================================================== */

static void sp_gemv_impl(const sp_tensor_t *t, const float *x, float *out)
{
    uint32_t n_in, n_out, bpr;
    const uint8_t *w;
    uint32_t o;

    if (t == NULL) {
        return;
    }
    n_in = t->dims[0]; n_out = t->dims[1]; bpr = n_in / 32U;
    if (t->type == SP_TYPE_F32) {
        const float *wf = (const float *)(const void *)sp_data(t);

        for (o = 0U; o < n_out; o++) {
            float s = 0.0f;
            uint32_t i;

            for (i = 0U; i < n_in; i++) {
                s += wf[o * n_in + i] * x[i];
            }
            out[o] = s;
        }
        return;
    }

    w = sp_data(t);
    if(t->type!=SP_TYPE_Q4_0) {
        uint32_t row_bytes=(uint32_t)fq_bytes(t->type,n_in);
        for(o=0;o<n_out;++o)out[o]=fq_dot_fast(t->type,w+(size_t)o*row_bytes,x,n_in);
        return;
    }
    /* Two output rows per pass, bias folded, one multiply per MAC.
     *
     * Measured on hardware (bench.c): pure FP32 peak is 1.598 GFLOP/s while the
     * Q4 unpack loop alone reaches 0.130 GFLOP/s, and the real GEMV also hits
     * 0.13 -- so the kernel already runs at the unpack rate. Any win must remove
     * instructions per MAC; caching changes nothing.
     *
     * The original inner statement was ((q & 15) - 8) * d * x: one int->float
     * convert, one subtract, two multiplies. Rewriting the block sum as
     *     d * ( sum q_i * x_i )  -  d * 8 * sum x_i
     * leaves the inner loop with one convert and ONE multiply, moving the
     * offset into a single correction per block. sum(x) is shared by both rows.
     *
     * Two rows, not four: each row has its own scale, so pre-scaling x per row
     * costs as much as it saves. Two rows halves the x[] loads and the loop
     * bookkeeping and keeps the correction shared, at no extra memory.
     */
    for (o = 0U; o + 1U < n_out; o += 2U) {
        const uint8_t *row0 = w + (uint32_t)o * bpr * 18U;
        const uint8_t *row1 = row0 + bpr * 18U;
        float acc0 = 0.0f;
        float acc1 = 0.0f;
        float corr0 = 0.0f;
        float corr1 = 0.0f;
        uint32_t b;

        for (b = 0U; b < bpr; b++) {
            const uint8_t *blk0 = row0 + b * 18U;
            const uint8_t *blk1 = row1 + b * 18U;
            float d0 = sp_fp16((uint16_t)(blk0[0] | ((uint16_t)blk0[1] << 8)));
            float d1 = sp_fp16((uint16_t)(blk1[0] | ((uint16_t)blk1[1] << 8)));
            const float *xa = x + b * 32U;
            float part0 = 0.0f;     /* raw nibble dot product, row 0 */
            float part1 = 0.0f;     /* likewise, row 1 */
            float xs = 0.0f;        /* sum(x) for this block */
            uint32_t i;

            for (i = 0U; i < 16U; i++) {
                uint8_t q0 = blk0[2U + i];
                uint8_t q1 = blk1[2U + i];
                float xa0 = xa[i];
                float xa1 = xa[i + 16U];

                part0 += (float)(int)(q0 & 0x0FU) * xa0;
                part0 += (float)(int)(q0 >> 4) * xa1;
                part1 += (float)(int)(q1 & 0x0FU) * xa0;
                part1 += (float)(int)(q1 >> 4) * xa1;

                xs += xa0 + xa1;
            }
            /* Scale once per block, then subtract the 8-level offset. */
            acc0 += d0 * part0;
            acc1 += d1 * part1;
            corr0 += d0 * xs;
            corr1 += d1 * xs;
        }
        out[o] = acc0 - 8.0f * corr0;
        out[o + 1U] = acc1 - 8.0f * corr1;
    }
    /* Odd row left over: same math, single row. */
    if (o < n_out) {
        const uint8_t *rowp = w + (uint32_t)o * bpr * 18U;
        float acc = 0.0f;
        float corr = 0.0f;
        uint32_t b;

        for (b = 0U; b < bpr; b++) {
            const uint8_t *blk = rowp + b * 18U;
            float d = sp_fp16((uint16_t)(blk[0] | ((uint16_t)blk[1] << 8)));
            const float *xa = x + b * 32U;
            float part = 0.0f;
            float xs = 0.0f;
            uint32_t i;

            for (i = 0U; i < 16U; i++) {
                uint8_t q = blk[2U + i];

                part += (float)(int)(q & 0x0FU) * xa[i];
                part += (float)(int)(q >> 4) * xa[i + 16U];
                xs += xa[i] + xa[i + 16U];
            }
            acc += d * part;
            corr += d * xs;
        }
        out[o] = acc - 8.0f * corr;
    }
}

static void sp_gemv(const sp_tensor_t *t, const float *x, float *out)
{
    uint64_t start=LP_TIME();
    sp_gemv_impl(t,x,out);
    if(t){LP_MATRIX(start,t->dims[0],t->dims[1],1);}
}

/**
 * @brief 浠?NAND 鐩存帴鏌ヤ竴琛?embedding锛屼笉缁忚繃绐楀彛銆? *
 * token_embd 鏈?16 MiB锛屾瘮绐楀彛澶э紝鑰屼笖杈撳叆渚ф瘡涓?token 鍙渶瑕佷竴琛屻€? */
static int sp_embed(uint32_t tid,float *out)
{
    if(sp_prefetch_drain())return -1;
    const sp_tensor_t *t=sp_find("token_embd.weight");
    uint32_t bytes;
    uint64_t t0;
    if(!t || tid>=s_sp.n_vocab)return -1;
    bytes=(uint32_t)fq_bytes(t->type,t->dims[0]);
    if(!bytes || bytes>s_sp.rowbuf_bytes)return -1;
    t0=sys_time_get_us();
    if(s_read_fn(t->offset+(uint64_t)tid*bytes,s_sp.rowbuf,bytes))return -1;
    s_sp.io_us+=sys_time_get_us()-t0;s_sp.io_bytes+=bytes;
    fq_decode(t->type,s_sp.rowbuf,out,t->dims[0]);return 0;
}

static void sp_rmsnorm(const float *x, const float *w, float *out, uint32_t n)
{
    float ss = 0.0f;
    float scale;
    uint32_t i;

    for (i = 0U; i < n; i++) {
        ss += x[i] * x[i];
    }
    scale = 1.0f / sqrtf(ss / (float)n + s_sp.eps);
    for (i = 0U; i < n; i++) {
        out[i] = x[i] * scale * w[i];
    }
}

static void sp_rope_prepare(uint32_t pos)
{
    uint32_t half = s_sp.head_dim / 2U;
    uint32_t i;

    for (i = 0U; i < half; i++) {
        float theta = (float)pos / powf(s_sp.rope_base,
                                        (2.0f * (float)i) / (float)s_sp.head_dim);

        s_sp.rope_cos[i] = cosf(theta);
        s_sp.rope_sin[i] = sinf(theta);
    }
}

static void sp_rope(float *v, uint32_t head_dim)
{
    uint32_t i;

    for (i = 0U; i < head_dim / 2U; i++) {
        float c = s_sp.rope_cos[i];
        float s = s_sp.rope_sin[i];
        float x0 = v[2U * i];
        float x1 = v[2U * i + 1U];

        v[2U * i] = x0 * c - x1 * s;
        v[2U * i + 1U] = x0 * s + x1 * c;
    }
}

static float sp_silu(float x)
{
    return (x > -30.0f) ? (x / (1.0f + expf(-x))) : 0.0f;
}

static float *sp_kv_base(uint32_t layer, uint32_t is_v, uint32_t pos)
{
    uint32_t kv_dim = s_sp.n_head_kv * s_sp.head_dim;
    uint32_t per_layer = 2U * s_sp.ctx * kv_dim;

    return (SP_KV_FP16?s_sp.kv_layer:(float *)s_sp.kvcache) +
           (size_t)(SP_KV_FP16?0U:layer) * per_layer +
           (size_t)is_v * s_sp.ctx * kv_dim + (size_t)pos * kv_dim;
}

/* ==========================================================================
 * 鍓嶅悜
 * ========================================================================== */

/**
 * @brief Layer-major prefill: one window load serves every prompt token.
 *
 * Why this exists. The streaming design reads the whole model from NAND once
 * per token, because a token must pass through all 30 layers. For a prompt of
 * N tokens that means N full model reads. Measured on hardware: 6 prompt tokens
 * cost 25.3 s before the first generated character appears, which reads as
 * "the device is broken".
 *
 * Causal attention allows the opposite order. Layer L's output for token i
 * depends only on layer L-1's outputs for tokens 0..i, which are already
 * computed and held in RAM. So for each layer: load the window once, run all
 * N tokens through that layer, then move on. Total NAND traffic drops from
 * N * model to 1 * model -- a factor of N. All operator activations need
 * about 2.81 MiB at the 128-token cap for the current SmolLM2 model.
 *
 * The KV cache layout is unchanged, so the decode path and its golden
 * regression are untouched.
 *
 * @param ids   prompt token ids
 * @param n     prompt length, at most SP_BATCH_MAX
 * @param pos0  position of the first token (KV cache is indexed from here)
 * @return 0 on success, 0xFFFFFFFF on failure.
 */
static int (*s_cancel_probe)(void);
void sp_set_cancel_probe(int (*probe)(void)) {s_cancel_probe=probe;}
static int sp_cancelled(void) {return s_cancel_probe && s_cancel_probe();}

static int sp_batch_tensor(const char *name,lp_tensor *out)
{
    const sp_tensor_t *t=sp_find(name);if(!t || !sp_data(t))return -1;
    *out=(lp_tensor){sp_data(t),t->type,t->dims[0],t->dims[1]};return 0;
}
static int sp_batch_load(uint32_t layer)
{
    uint32_t first=(layer/s_sp.window_layers)*s_sp.window_layers;
    uint32_t count=s_sp.window_layers;
    if(count>s_sp.n_layer-first)count=s_sp.n_layer-first;
    return sp_window_load(first,count);
}
uint32_t sp_prefill_batch(const uint32_t *ids,uint32_t n,uint32_t pos0)
{
    if(n>SP_BATCH_MAX)return UINT32_MAX;
    const lp_env e={s_sp.n_layer,s_sp.d_embd,s_sp.d_ff,s_sp.n_head,s_sp.n_head_kv,
        s_sp.head_dim,s_sp.ctx,s_sp.n_vocab,s_sp.eps,s_sp.rope_base,s_sp.kvcache,s_sp.x,
        sp_embed,sp_batch_load,sp_batch_tensor,sp_cancelled,SP_KV_FP16,s_sp.kv_layer};
    uint64_t start=sys_time_get_us(),io=s_sp.io_us;uint32_t ret=lp_run(&e,ids,n,pos0);
    if(sp_prefetch_drain())ret=UINT32_MAX;
    IM_LOGI("PERF|sp_prefill|n=%u|ms=%u|io_ms=%u|ret=%u",(unsigned)n,
        (unsigned)((sys_time_get_us()-start)/1000),(unsigned)((s_sp.io_us-io)/1000),(unsigned)ret);
    return ret;
}

/**
 * @brief 涓€涓綅缃殑瀹屾暣鍓嶅悜锛岃繑鍥?argmax token銆? *
 * 灞傚惊鐜噷姣忔妫€鏌ョ獥鍙ｆ槸鍚﹁鐩栧綋鍓嶅眰锛屼笉瑕嗙洊灏辨暣灞傛崲鍏ャ€? */
/**
 * @brief 涓€涓綅缃殑瀹屾暣鍓嶅悜銆? *
 * @param want_logits 0 琛ㄧず鍙洿鏂?KV cache銆佷笉鎶曞奖璇嶈〃銆俻rompt 涓棿姝ラ鐢? *        0 鈥斺€?閭?16 MiB 鐨勮瘝琛ㄦ壂鎻忓彧鏈夋渶鍚庝竴姝ョ殑缁撴灉浼氳鐢ㄥ埌锛屽墠闈㈠嚑姝? *        鍋氫簡绾睘娴垂锛? 姝?prompt 浼氱櫧璇?80 MiB锛夈€? */
static uint32_t sp_forward_ex_impl(uint32_t tid, uint32_t pos, uint32_t want_logits)
{
    uint32_t layer;

    /* KV cache 鍙寜 pos 绱㈠紩锛屾病鏈変笂鐣屾鏌ャ€俻os >= ctx 浼氬啓鍒板垎閰嶅尯涔嬪锛?     * 鐮村潖鐩搁偦鍫嗗潡锛涜〃鐜颁笉鏄穿婧冭€屾槸鍥炵瓟鍙樻€紝鏋侀毦褰掑洜銆?*/
    if (!s_sp.x || !s_sp.kvcache || tid >= s_sp.n_vocab || pos >= s_sp.ctx) {
        IM_LOGE("SP|pos %lu out of ctx %lu", (unsigned long)pos,
                (unsigned long)s_sp.ctx);
        return 0xFFFFFFFFU;
    }

    if (sp_embed(tid, s_sp.x) != 0) {
        return 0xFFFFFFFFU;
    }

    for (layer = 0U; layer < s_sp.n_layer; layer++) {
        if(sp_cancelled())return UINT32_MAX;
        char nm[48];
        const sp_tensor_t *nw;
        uint32_t hd;
        uint32_t group;
        uint32_t win_first;

        /* 绐楀彛鎸?window_layers 瀵归綈婊戝姩锛屼繚璇佷笉浼氳鍙嶅棰犵案銆?         * 鏈熬閭ｆ壒瑕佽鍓細30 灞傘€佺獥鍙?4 灞傛椂锛屾渶鍚庝竴鎵逛粠 28 寮€濮嬪彧鏈?         * 2 灞傦紝鐩存帴浼?4 浼氬幓鎵?blk.30/blk.31 鐒跺悗澶辫触銆?*/
        win_first = (layer / s_sp.window_layers) * s_sp.window_layers;
        {
            uint32_t want = s_sp.window_layers;

            if ((win_first + want) > s_sp.n_layer) {
                want = s_sp.n_layer - win_first;
            }
            if (sp_window_load(win_first, want) != 0) {
                return 0xFFFFFFFFU;
            }
        }

        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_norm.weight", (unsigned)layer);
        nw = sp_find(nm);
        sp_rmsnorm(s_sp.x, (const float *)(const void *)sp_data(nw), s_sp.h,
                   s_sp.d_embd);

        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_q.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.h, s_sp.q);
        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_k.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.h, s_sp.k);
        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_v.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.h, s_sp.v);

        sp_rope_prepare(pos);
        for (hd = 0U; hd < s_sp.n_head; hd++) {
            sp_rope(s_sp.q + hd * s_sp.head_dim, s_sp.head_dim);
        }
        for (hd = 0U; hd < s_sp.n_head_kv; hd++) {
            sp_rope(s_sp.k + hd * s_sp.head_dim, s_sp.head_dim);
        }

        uint32_t kd=s_sp.n_head_kv*s_sp.head_dim;
        if(SP_KV_FP16)lk_expand_layer(s_sp.kvcache,s_sp.kv_layer,layer,s_sp.ctx,kd,pos);
        for(uint32_t v=0;v<2;++v) {
            size_t off=(((size_t)layer*2+v)*s_sp.ctx+pos)*kd;
            if(lk_store(s_sp.kvcache,off,v?s_sp.v:s_sp.k,kd,SP_KV_FP16))return UINT32_MAX;
            if(SP_KV_FP16)lk_expand(s_sp.kvcache,off,sp_kv_base(layer,v,pos),kd);
        }

        group = s_sp.n_head / s_sp.n_head_kv;
        for (hd = 0U; hd < s_sp.n_head; hd++) {
            uint32_t kvi = hd / group;
            const float *qh = s_sp.q + hd * s_sp.head_dim;
            float *ctx = s_sp.attn + hd * s_sp.head_dim;
            float maxs = -1e30f;
            float sum = 0.0f;
            uint32_t p;
            uint32_t i;

            for (i = 0U; i < s_sp.head_dim; i++) {
                ctx[i] = 0.0f;
            }
            for (p = 0U; p <= pos; p++) {
                const float *ks = sp_kv_base(layer, 0U, p) + kvi * s_sp.head_dim;
                float dot = 0.0f;

                for (i = 0U; i < s_sp.head_dim; i++) {
                    dot += qh[i] * ks[i];
                }
                s_sp.scratch[p] = dot / sqrtf((float)s_sp.head_dim);
                if (s_sp.scratch[p] > maxs) {
                    maxs = s_sp.scratch[p];
                }
            }
            for (p = 0U; p <= pos; p++) {
                s_sp.scratch[p] = expf(s_sp.scratch[p] - maxs);
                sum += s_sp.scratch[p];
            }
            for (p = 0U; p <= pos; p++) {
                const float *vs = sp_kv_base(layer, 1U, p) + kvi * s_sp.head_dim;
                float w = s_sp.scratch[p] / sum;

                for (i = 0U; i < s_sp.head_dim; i++) {
                    ctx[i] += w * vs[i];
                }
            }
        }

        (void)snprintf(nm, sizeof(nm), "blk.%u.attn_output.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.attn, s_sp.h);
        {
            uint32_t i;

            for (i = 0U; i < s_sp.d_embd; i++) {
                s_sp.x[i] += s_sp.h[i];
            }
        }

        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_norm.weight", (unsigned)layer);
        nw = sp_find(nm);
        sp_rmsnorm(s_sp.x, (const float *)(const void *)sp_data(nw), s_sp.h,
                   s_sp.d_embd);

        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_gate.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.h, s_sp.gate);
        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_up.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.h, s_sp.up);
        {
            uint32_t i;

            for (i = 0U; i < s_sp.d_ff; i++) {
                s_sp.act[i] = sp_silu(s_sp.gate[i]) * s_sp.up[i];
            }
        }
        (void)snprintf(nm, sizeof(nm), "blk.%u.ffn_down.weight", (unsigned)layer);
        sp_gemv(sp_find(nm), s_sp.act, s_sp.h);
        {
            uint32_t i;

            for (i = 0U; i < s_sp.d_embd; i++) {
                s_sp.x[i] += s_sp.h[i];
            }
        }
    }

    if (want_logits == 0U) {
        return 0U;   /* KV cache 宸插啓濂斤紝璋冪敤鏂逛笉闇€瑕?logits */
    }

    return sp_project();
}

static uint32_t sp_forward_ex(uint32_t tid,uint32_t pos,uint32_t want_logits)
{
    uint32_t ret=sp_forward_ex_impl(tid,pos,want_logits);
    if(sp_prefetch_drain())return UINT32_MAX;
    return ret;
}

static uint32_t sp_project_impl(void)
{
    if(!s_sp.x || !s_sp.h)return UINT32_MAX;
    /* 杈撳嚭鎶曞奖锛歵oken_embd 澶ぇ涓嶉┗鐣欙紝鎸夎鍧楁祦寮忔壂鎻忥紝鍙繚鐣?argmax銆?     *
     * 娉ㄦ剰 output_norm 涓嶅湪浠讳綍 layer 閲岋紝灞傚惊鐜粨鏉熸椂绐楀彛鍋滃湪绗?28 鎵癸紝
     * 鎵€浠ュ畠浠庢潵娌¤瑁呰繘鏉ャ€傚繀椤诲崟鐙瀹冣€斺€斿畠鍙湁 d_embd 涓?float
     * 锛?.3 KiB锛夛紝鐩存帴鎸夐渶璇讳竴娆℃渶鐪佷簨銆?*/
    {
        const sp_tensor_t *et = sp_find("token_embd.weight");
        const sp_tensor_t *on = sp_find("output_norm.weight");
        uint32_t n_in = et->dims[0];
        uint32_t bpr = n_in / 32U;
        uint32_t row_bytes = (uint32_t)fq_bytes(et->type,n_in);
        uint32_t chunk = row_bytes ? s_sp.rowbuf_bytes / row_bytes : 0;
        uint32_t best = 0U;
        float bestv = -1e30f;
        uint32_t start;
        uint64_t t0;
        uint32_t nw_bytes;

        if (on == NULL) {
            IM_LOGE("SP|no output_norm.weight");
            return 0xFFFFFFFFU;
        }
        nw_bytes = on->n_elem * 4U;
        if (nw_bytes > s_sp.rowbuf_bytes) {
            IM_LOGE("SP|output_norm too big %lu", (unsigned long)nw_bytes);
            return 0xFFFFFFFFU;
        }
        t0 = sys_time_get_us();
        if (s_read_fn(on->offset, s_sp.rowbuf, nw_bytes) != 0) {
            IM_LOGE("SP|read output_norm failed");
            return 0xFFFFFFFFU;
        }
        s_sp.io_bytes += nw_bytes;
        s_sp.io_us += (sys_time_get_us() - t0);

        sp_rmsnorm(s_sp.x, (const float *)(const void *)s_sp.rowbuf, s_sp.h,
                   s_sp.d_embd);

        if (!chunk) return UINT32_MAX;
        if (chunk > 512U) chunk = 512U;
        /* Preserve cache-line alignment at each projection read. Otherwise
         * alternating stripes may share a destination line and serialize. */
        uint32_t aligned_rows=1;
        while((aligned_rows*row_bytes)%64U)aligned_rows*=2;
        if(chunk>=aligned_rows)chunk-=chunk%aligned_rows;
        /* Reuse the idle next-layer window as a second projection chunk.
         * No allocation and no layer-buffer ownership swap are needed here. */
        uint8_t *current=s_sp.rowbuf,*next=s_sp.prefetch;
        int pipeline=s_sp.prefetch_enabled && next && s_sp.prefetch_capacity>=chunk*row_bytes;
        for (start = 0U; start < s_sp.n_vocab; start += chunk) {
            if(sp_cancelled())return UINT32_MAX;
            uint32_t cnt = s_sp.n_vocab - start;
            uint32_t bytes;
            const uint8_t *raw;
            uint32_t r;

            if (cnt > chunk) {
                cnt = chunk;
            }
            bytes = cnt * row_bytes;
            if(s_sp.prefetch_pending) {
                if(sp_prefetch_drain())return UINT32_MAX;
                uint8_t *swap=current;current=next;next=swap;
            } else {
                t0 = sys_time_get_us();
                if(s_read_fn(s_sp.token_embd_off+(uint64_t)start*row_bytes,current,bytes))return UINT32_MAX;
                s_sp.io_us+=sys_time_get_us()-t0;s_sp.io_bytes+=bytes;
            }
            if(sp_cancelled())return UINT32_MAX;
            if(pipeline && start+cnt<s_sp.n_vocab) {
                uint32_t nc=s_sp.n_vocab-start-cnt;if(nc>chunk)nc=chunk;
                if(s_sp.prefetch_ops.start(s_sp.prefetch_ops.context,
                    s_sp.token_embd_off+(uint64_t)(start+cnt)*row_bytes,next,nc*row_bytes))return UINT32_MAX;
                s_sp.prefetch_size=nc*row_bytes;s_sp.prefetch_layer=UINT32_MAX;s_sp.prefetch_pending=1;
            }
            raw = current;
            uint64_t matrix_start=LP_TIME();
            for (r = 0U; r < cnt; r++) {
                const uint8_t *row = raw + r * row_bytes;
                float s = 0.0f;
                uint32_t b;

                if(et->type!=SP_TYPE_Q4_0) s=fq_dot_fast(et->type,row,s_sp.h,n_in);
                else for (b = 0U; b < bpr; b++) {
                    const uint8_t *blk = row + b * 18U;
                    float d = sp_fp16((uint16_t)(blk[0] |
                                                 ((uint16_t)blk[1] << 8)));
                    const float *xa = s_sp.h + b * 32U;
                    uint32_t i;

                    for (i = 0U; i < 16U; i++) {
                        uint8_t q = blk[2U + i];
                        s += ((float)(int)(q & 0x0FU) - 8.0f) * d * xa[i];
                        s += ((float)(int)(q >> 4) - 8.0f) * d * xa[i + 16U];
                    }
                }
                if (s > bestv) {
                    bestv = s;
                    best = start + r;
                }
            }
            LP_MATRIX(matrix_start,n_in,cnt,1);
        }
        return best;
    }
}

/* ==========================================================================
 * 瀵瑰鍏ュ彛
 * ========================================================================== */

int sp_init(sp_nand_read_fn read_fn, const uint8_t *header, uint32_t header_bytes,
            uint32_t window_bytes, uint32_t rowbuf_bytes)
{
    uint32_t magic;
    uint32_t i;

    sp_deinit();
    if (flat_validate(header, header_bytes, SP_MAX_TENSORS, 0, NULL) != 0 ||
        window_bytes > UINT32_MAX - 63U || rowbuf_bytes > UINT32_MAX - 63U)
        goto fail;
    if ((read_fn == NULL) || (header == NULL)) {
        IM_LOGE("SP|sp_init bad args read_fn=%p header=%p",
                (void *)read_fn, (const void *)header);
        goto fail;
    }
    s_read_fn = read_fn;
    IM_LOGI("SP|sp_init enter header_bytes=%lu desc=%lu",
            (unsigned long)header_bytes, (unsigned long)SP_DESC_BYTES);

    magic = sp_rd32(header);
    if (magic != SP_MAGIC) {
        IM_LOGE("SP|bad magic 0x%08lx", (unsigned long)magic);
        goto fail;
    }
    s_sp.n_tensors = sp_rd32(header + 8U);
    s_sp.n_layer = sp_rd32(header + 16U);
    s_sp.d_embd = sp_rd32(header + 20U);
    s_sp.d_ff = sp_rd32(header + 24U);
    s_sp.n_head = sp_rd32(header + 28U);
    s_sp.n_head_kv = sp_rd32(header + 32U);
    s_sp.n_vocab = sp_rd32(header + 36U);
    s_sp.head_dim = sp_rd32(header + 40U);
    memcpy(&s_sp.rope_base, header + 48U, 4U);
    memcpy(&s_sp.eps, header + 52U, 4U);

    if (s_sp.n_tensors > SP_MAX_TENSORS) {
        IM_LOGE("SP|too many tensors %lu", (unsigned long)s_sp.n_tensors);
        goto fail;
    }
    if ((64U + s_sp.n_tensors * SP_DESC_BYTES) > header_bytes) {
        IM_LOGE("SP|header too small for %lu descriptors",
                (unsigned long)s_sp.n_tensors);
        goto fail;
    }

    for (i = 0U; i < s_sp.n_tensors; i++) {
        const uint8_t *d = header + 64U + i * SP_DESC_BYTES;
        sp_tensor_t *t = &s_sp.tensors[i];

        /* Matches mm.c and gguf2flat.py's <24sBB3IQI>: name[0..23], type[24],
         * ndims[25], dims[26..37], offset u64 @38, n_elem u32 @46, stride 56.
         *
         * This was 64/32-byte-name for a while because the converter had been
         * widened to stop `blk.10.attn_output.weight` (25 chars) truncating.
         * That made SmolLM2's file layout differ from MiniMind's, and since one
         * firmware serves both models there is only one layout the board can
         * read. Truncating to 24 bytes is safe: measured on the real vocab, 20
         * names are 25 bytes and every name stays unique at 24, and mm.c/spill.c
         * look tensors up by name only for a handful of well-known tensors. */
        memcpy(t->name, d, 24U);
        t->name[24] = '\0';
        t->type = d[24];
        t->ndims = d[25];
        t->dims[0] = sp_rd32(d + 26U);
        t->dims[1] = sp_rd32(d + 30U);
        t->dims[2] = sp_rd32(d + 34U);
        t->offset = (uint64_t)sp_rd32(d + 38U) |
                    ((uint64_t)sp_rd32(d + 42U) << 32);
        t->n_elem = sp_rd32(d + 46U);
    }

    {
        const sp_tensor_t *et = sp_find("token_embd.weight");

        if (et == NULL) {
            IM_LOGE("SP|no token_embd.weight");
            goto fail;
        }
        s_sp.token_embd_off = et->offset;
        s_sp.token_embd_dim0 = et->dims[0];
    }

    IM_LOGI("SP|model layers=%lu d=%lu ffn=%lu heads=%lu/%lu vocab=%lu hd=%lu",
            (unsigned long)s_sp.n_layer, (unsigned long)s_sp.d_embd,
            (unsigned long)s_sp.d_ff, (unsigned long)s_sp.n_head,
            (unsigned long)s_sp.n_head_kv, (unsigned long)s_sp.n_vocab,
            (unsigned long)s_sp.head_dim);

    /* 绐楀彛娣卞害锛氬彇鑳芥斁涓嬬殑鏈€澶ф暣灞傛暟锛岃嚦灏?1 灞傘€?*/
    s_sp.window_bytes = window_bytes;
    s_sp.window_raw = (uint8_t *)llm_malloc(window_bytes + 63U);
    if (s_sp.window_raw == NULL) {
        IM_LOGE("SP|window alloc %lu failed", (unsigned long)window_bytes);
        goto fail;
    }
    s_sp.window = (uint8_t *)(((uintptr_t)s_sp.window_raw + 63U) &
                              ~(uintptr_t)63U);

    s_sp.window_layers = 1U;
    {
        uint32_t need = sp_layer_bytes(0U);

        /* One aggregate line rather than one per tensor: per-tensor IM_LOGI
         * calls inside a tight loop can be dropped by the log rate limiter,
         * which is exactly how the layer-0 dump went missing before. Counts and
         * the first name make an offset/layout error visible in a single line. */
        {
            uint32_t cnt = 0U;
            uint32_t first = 0xFFFFFFFFU;
            uint32_t biggest = 0U;
            const char *first_name = "";
            const char *big_name = "";

            for (i = 0U; i < s_sp.n_tensors; i++) {
                const sp_tensor_t *t = &s_sp.tensors[i];

                if (strncmp(t->name, "blk.0.", 6U) == 0) {
                    uint32_t nb = sp_tensor_bytes(t);

                    cnt++;
                    if (first == 0xFFFFFFFFU) {
                        first = nb;
                        first_name = t->name;
                    }
                    if (nb > biggest) {
                        biggest = nb;
                        big_name = t->name;
                    }
                }
            }
            IM_LOGI("SP|l0 scan: %lu tensors named blk.0.* first=%s(%lu) "
                    "biggest=%s(%lu) sum=%lu",
                    (unsigned long)cnt, first_name, (unsigned long)first,
                    big_name, (unsigned long)biggest,
                    (unsigned long)need);
        }

        if (need == 0U) {
            IM_LOGE("SP|layer 0 has no weights");
            goto fail;
        }
        s_sp.window_layers = window_bytes / need;
        if (s_sp.window_layers == 0U) {
            IM_LOGE("SP|window %lu < one layer %lu",
                    (unsigned long)window_bytes, (unsigned long)need);
            goto fail;
        }
        if (s_sp.window_layers > s_sp.n_layer) {
            s_sp.window_layers = s_sp.n_layer;
        }
        IM_LOGI("SP|layer costs %lu bytes, window holds %lu layer(s)",
                (unsigned long)need, (unsigned long)s_sp.window_layers);
    }

    if (rowbuf_bytes < s_sp.d_embd * 4U) goto fail;
    s_sp.rowbuf_raw = (uint8_t *)llm_malloc(rowbuf_bytes + 63U);
    if (s_sp.rowbuf_raw == NULL) {
        IM_LOGE("SP|rowbuf alloc %lu failed", (unsigned long)rowbuf_bytes);
        goto fail;
    }
    s_sp.rowbuf = (uint8_t *)(((uintptr_t)s_sp.rowbuf_raw + 63U) &
                              ~(uintptr_t)63U);
    s_sp.rowbuf_bytes = rowbuf_bytes;

    return 0;
fail:
    sp_deinit();
    return -1;
}

static void sp_free_workspace(void)
{
    (void)sp_prefetch_drain();
    llm_free(s_sp.x);        s_sp.x = NULL;
    llm_free(s_sp.h);        s_sp.h = NULL;
    llm_free(s_sp.q);        s_sp.q = NULL;
    llm_free(s_sp.k);        s_sp.k = NULL;
    llm_free(s_sp.v);        s_sp.v = NULL;
    llm_free(s_sp.attn);     s_sp.attn = NULL;
    llm_free(s_sp.gate);     s_sp.gate = NULL;
    llm_free(s_sp.up);       s_sp.up = NULL;
    llm_free(s_sp.act);      s_sp.act = NULL;
    llm_free(s_sp.scratch);  s_sp.scratch = NULL;
    llm_free(s_sp.rope_cos); s_sp.rope_cos = NULL;
    llm_free(s_sp.rope_sin); s_sp.rope_sin = NULL;
    llm_free(s_sp.kvcache);  s_sp.kvcache = NULL;
    llm_free(s_sp.kv_layer); s_sp.kv_layer = NULL;
    s_sp.ctx = 0U;
}

int sp_alloc_workspace(uint32_t ctx)
{
    uint32_t d = s_sp.d_embd;
    uint32_t kv_dim = s_sp.n_head_kv * s_sp.head_dim;

    /* 骞傜瓑锛氭暣瑁?娴佸紡鍒囨崲鏃朵細琚弽澶嶈皟鐢紝鏃х殑绗竴鐗堟瘡娆￠兘 malloc 涓€鎵规柊鐨勶紝
     * 绗簩娆?init 灏?OOM銆?*/
    sp_free_workspace();

    if (!s_sp.window || !s_sp.rowbuf || !ctx ||
        (uint64_t)s_sp.n_layer * 2U * ctx * kv_dim * SP_KV_BYTES > SIZE_MAX ||
        (uint64_t)2U * ctx * kv_dim * sizeof(float) > SIZE_MAX ||
        (uint64_t)ctx * sizeof(float) > SIZE_MAX) return -1;
    /* kvcache first, deliberately. It is by far the largest single allocation
     * here -- with ctx=256, n_layer=30 and kv_dim=192 it is exactly 11.25 MiB,
     * confirmed on hardware as "kv=11520KiB". Total demand is 19.5 MiB against a
     * 30.45 MiB heap, so the size is fine; what matters is taking the big block
     * before anything smaller fragments the free region. When sixteen 1 KiB
     * buffers were allocated first, hardware reported "kv=0" while all of them
     * succeeded, and a 13.89 MiB malloc failed right afterwards. */
    s_sp.kvcache = llm_malloc((size_t)s_sp.n_layer * 2U * ctx * kv_dim * SP_KV_BYTES);
    if(SP_KV_FP16)s_sp.kv_layer=(float *)llm_malloc((size_t)2U*ctx*kv_dim*sizeof(float));
    s_sp.x = (float *)llm_malloc(d * sizeof(float));
    s_sp.h = (float *)llm_malloc(d * sizeof(float));
    s_sp.q = (float *)llm_malloc(s_sp.n_head * s_sp.head_dim * sizeof(float));
    s_sp.k = (float *)llm_malloc(kv_dim * sizeof(float));
    s_sp.v = (float *)llm_malloc(kv_dim * sizeof(float));
    s_sp.attn = (float *)llm_malloc(s_sp.n_head * s_sp.head_dim * sizeof(float));
    s_sp.gate = (float *)llm_malloc(s_sp.d_ff * sizeof(float));
    s_sp.up = (float *)llm_malloc(s_sp.d_ff * sizeof(float));
    s_sp.act = (float *)llm_malloc(s_sp.d_ff * sizeof(float));
    s_sp.scratch = (float *)llm_malloc(ctx * sizeof(float));
    s_sp.rope_cos = (float *)llm_malloc((s_sp.head_dim / 2U) * sizeof(float));
    s_sp.rope_sin = (float *)llm_malloc((s_sp.head_dim / 2U) * sizeof(float));

    if ((s_sp.x == NULL) || (s_sp.h == NULL) || (s_sp.q == NULL) ||
        (s_sp.k == NULL) || (s_sp.v == NULL) || (s_sp.attn == NULL) ||
        (s_sp.gate == NULL) || (s_sp.up == NULL) || (s_sp.act == NULL) ||
        (s_sp.scratch == NULL) || (s_sp.rope_cos == NULL) ||
        (s_sp.rope_sin == NULL) || (s_sp.kvcache == NULL) || (SP_KV_FP16 && !s_sp.kv_layer)) {
        /* Name the allocation that failed instead of a generic message: the
         * budget says this should fit (19.5 MiB of a 30.45 MiB heap), so an
         * unexplained failure here means either a stale big allocation from the
         * previous engine or a size arithmetic error, and which pointer is NULL
         * tells those apart. */
        IM_LOGE("SP|workspace alloc failed: x=%d h=%d q=%d k=%d v=%d attn=%d "
                "gate=%d up=%d act=%d scratch=%d cos=%d sin=%d kv=%d "
                "(kv needs %lu KiB)",
                (s_sp.x != NULL), (s_sp.h != NULL), (s_sp.q != NULL),
                (s_sp.k != NULL), (s_sp.v != NULL), (s_sp.attn != NULL),
                (s_sp.gate != NULL), (s_sp.up != NULL), (s_sp.act != NULL),
                (s_sp.scratch != NULL), (s_sp.rope_cos != NULL),
                (s_sp.rope_sin != NULL), (s_sp.kvcache != NULL),
                (unsigned long)((size_t)s_sp.n_layer * 2U * ctx * kv_dim *
                                SP_KV_BYTES / 1024U));
        sp_free_workspace();
        return -1;
    }
    s_sp.ctx = ctx;
    IM_LOGI("SP|workspace ok ctx=%lu kv=%luKiB|kv_bits=%u|view_kib=%lu",
            (unsigned long)ctx,
            (unsigned long)((size_t)s_sp.n_layer * 2U * ctx * kv_dim * SP_KV_BYTES / 1024U),
            (unsigned)(SP_KV_BYTES*8U),
            (unsigned long)(SP_KV_FP16?(size_t)2U*ctx*kv_dim*sizeof(float)/1024U:0U));
    return 0;
}

/**
 * @brief 鍗曟鍓嶅悜锛屼緵鐣岄潰閫?token 椹卞姩銆? */
int sp_forward_step(uint32_t tok, uint32_t pos, uint32_t want_logits,
                    uint32_t *out_tok)
{
    uint32_t best = sp_forward_ex(tok, pos, want_logits);

    if (best == 0xFFFFFFFFU) {
        return -1;
    }
    if ((want_logits != 0U) && (out_tok != NULL)) {
        *out_tok = best;
    }
    return 0;
}

/** @brief 娓呯┖ KV cache锛屽紑涓€娈垫柊瀵硅瘽銆傛潈閲嶇暀鍦?NAND锛岀獥鍙ｄ笉鍔ㄣ€?*/
void sp_reset(void)
{
    (void)sp_prefetch_drain();
    if ((s_sp.kvcache != NULL) && (s_sp.ctx != 0U)) {
        uint32_t kv_dim = s_sp.n_head_kv * s_sp.head_dim;

        memset(s_sp.kvcache, 0, (size_t)s_sp.n_layer * 2U * s_sp.ctx * kv_dim *
                               SP_KV_BYTES);
    }
}

/** @brief 閲婃斁绐楀彛銆佽缂撳啿涓庡叏閮ㄥ伐浣滃尯銆傚垏鎹㈠紩鎿庡墠蹇呴』璋冪敤銆?*/
void sp_deinit(void)
{
    (void)sp_prefetch_drain();
    llm_free(s_sp.cache_raw);s_sp.cache_raw=NULL;s_sp.cache=NULL;
    s_sp.cache_count=s_sp.cache_bytes=0;s_sp.cache_enabled=0;s_sp.active_window=NULL;
    llm_free(s_sp.prefetch_raw);s_sp.prefetch_raw=NULL;s_sp.prefetch=NULL;
    s_sp.prefetch_enabled=0;s_sp.prefetch_capacity=0;s_sp.prefetch_size=0;
    memset(&s_sp.prefetch_ops,0,sizeof(s_sp.prefetch_ops));
    s_cancel_probe=NULL;
    sp_free_workspace();
    llm_free(s_sp.window_raw); s_sp.window_raw = NULL;
    s_sp.window = NULL;
    s_sp.window_bytes = 0U;
    s_sp.window_layers = 0U;
    llm_free(s_sp.rowbuf_raw); s_sp.rowbuf_raw = NULL;
    s_sp.rowbuf = NULL;
    s_sp.ctx = 0U;
    s_sp.n_tensors = 0U;
    s_sp.loaded_count = 0;
    s_sp.loaded_first = 0;
    s_sp.rowbuf_bytes = 0;
    s_read_fn = NULL;
    s_sp.io_bytes = s_sp.io_us = 0;
    IM_LOGI("SP|deinit done");
}

/** @brief 鍙栨ā鍨嬪弬鏁帮紝鐢ㄤ簬鏃ュ織涓庣晫闈㈡樉绀恒€?*/
void sp_describe(uint32_t *n_layer, uint32_t *d_embd, uint32_t *vocab)
{
    if (n_layer != NULL) { *n_layer = s_sp.n_layer; }
    if (d_embd != NULL)  { *d_embd = s_sp.d_embd; }
    if (vocab != NULL)   { *vocab = s_sp.n_vocab; }
}

int sp_generate(const uint32_t *prompt, uint32_t prompt_len, uint32_t n_gen)
{
    uint32_t pos = 0U;
    uint32_t i;
    uint32_t next = 0U;
    uint64_t t0;
    uint32_t gen;

    if (!prompt || !prompt_len || n_gen > UINT32_MAX - prompt_len ||
        sp_alloc_workspace(prompt_len + n_gen) != 0) {
        return -1;
    }

    IM_LOGI("SP|prompt_len=%lu n_gen=%lu", (unsigned long)prompt_len,
            (unsigned long)n_gen);

    for (i = 0U; i < prompt_len; i++) {
        /* 鍙湁鏈€鍚庝竴涓?prompt token 闇€瑕?logits锛涘墠闈㈢殑鍙～ KV cache銆?*/
        uint32_t last = (i + 1U == prompt_len) ? 1U : 0U;

        next = sp_forward_ex(prompt[i], pos, last);
        pos++;
        if (next == 0xFFFFFFFFU) {
            IM_LOGE("SP|forward failed in prompt");
            return -1;
        }
    }
    IM_LOGI("SP|prompt done next=%lu io=%luKiB io_us=%lu misses=%lu",
            (unsigned long)next, (unsigned long)(s_sp.io_bytes / 1024U),
            (unsigned long)s_sp.io_us, (unsigned long)s_sp.page_misses);

    t0 = sys_time_get_us();
    {
        uint64_t io_at_gen_start = s_sp.io_us;
        uint64_t bytes_at_gen_start = s_sp.io_bytes;

        for (gen = 0U; gen < n_gen; gen++) {
            uint64_t tt = sys_time_get_us();
            uint64_t io_before = s_sp.io_bytes;
            uint64_t io_us_before = s_sp.io_us;

            if (gen > 0U) {
                next = sp_forward_ex(next, pos++, 1U);
                if (next == UINT32_MAX) return -1;
            }
            IM_LOGI("SP|TOKEN|%lu|%lu|%lums|io=%luKiB|io=%lums",
                    (unsigned long)gen, (unsigned long)next,
                    (unsigned long)((sys_time_get_us() - tt) / 1000ULL),
                    (unsigned long)((s_sp.io_bytes - io_before) / 1024U),
                    (unsigned long)((s_sp.io_us - io_us_before) / 1000ULL));
        }

        {
            uint64_t total = sys_time_get_us() - t0;
            uint64_t io_gen = s_sp.io_us - io_at_gen_start;
            uint64_t bytes_gen = s_sp.io_bytes - bytes_at_gen_start;
            uint64_t compute_gen = (total > io_gen) ? (total - io_gen) : 0U;

            IM_LOGI("SP|gen %lu tokens in %lums (%lu us/decode-step)",
                    (unsigned long)n_gen, (unsigned long)(total / 1000ULL),
                    (unsigned long)(total / (n_gen > 1U ? n_gen - 1U : 1U)));
            /* io_pct 蹇呴』鐢ㄥ悓涓€涓椂闂寸獥鐨勫垎瀛愬垎姣嶏紝鍚﹀垯浼氱畻鍑?>100%銆?             * 绗竴鐗堟嬁鍏ㄧ▼ io 鍘婚櫎浠ョ敓鎴愰樁娈电殑 total锛屽緱鍒?264%銆?*/
            IM_LOGI("SP|SPLIT|gen_window_us=%lu|io_us=%lu|compute_us=%lu|"
                    "io_pct=%lu|bytes=%luKiB|eff_mib_s=%lu.%02lu",
                    (unsigned long)total, (unsigned long)io_gen,
                    (unsigned long)compute_gen,
                    (unsigned long)(total ? (io_gen * 100ULL / total) : 0ULL),
                    (unsigned long)(bytes_gen / 1024U),
                    (unsigned long)(io_gen ? ((bytes_gen * 1000000ULL) /
                                                 (io_gen * 1048576ULL)) : 0ULL),
                    (unsigned long)(io_gen ?
                        (((bytes_gen * 100000000ULL) / (io_gen * 1048576ULL)) %
                         100ULL) : 0ULL));
        }
    }
    return 0;
}

uint64_t sp_io_bytes(void)
{
    return s_sp.io_bytes;
}

uint64_t sp_io_us(void)
{
    return s_sp.io_us;
}

uint32_t sp_project(void)
{
    if(sp_prefetch_drain())return UINT32_MAX;
    uint64_t start=LP_TIME();
    uint32_t ret=sp_project_impl();
    if(sp_prefetch_drain())ret=UINT32_MAX;
    LP_PROJECT(start);return ret;
}
