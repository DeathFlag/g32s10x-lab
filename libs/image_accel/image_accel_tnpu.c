/*
 * Native LICN 3x3 TNPU engine for the G32S10 SDK.
 * The firmware and signed weight packing are the same as the SDK's
 * eval_stress/host_nna fixture. The tensor geometry is deliberately unchanged.
 */
#include "image_accel_tnpu.h"

#include "hal_tnpu_ctl.h"
#include "im_cache.h"
#include "im_include_bin.h"
#include "im_time.h"
#include "licn_ifull_abi.h"
#include "tnpu_base.h"

#include <malloc.h>
#include <string.h>
#if defined(__riscv_xingenicaie)
#include <riscv_aie.h>
#endif

#ifndef IMAGE_ACCEL_TNPU_FIXTURE_DIR
#error "Define IMAGE_ACCEL_TNPU_FIXTURE_DIR to the SDK native TNPU fixture resources"
#endif

IM_INCBIN(image_accel_nna_op, IMAGE_ACCEL_TNPU_FIXTURE_DIR "/libtnpu_ops.so");
IM_INCBIN(image_accel_nna_meta, IMAGE_ACCEL_TNPU_FIXTURE_DIR "/uranus_kernel_final.dat");
IM_INCBIN(image_accel_nna_input, IMAGE_ACCEL_TNPU_FIXTURE_DIR "/if0.dat");
IM_INCBIN(image_accel_nna_output, IMAGE_ACCEL_TNPU_FIXTURE_DIR "/of0.dat");
IM_INCBIN(image_accel_nna_weights, IMAGE_ACCEL_TNPU_FIXTURE_DIR "/pack_res0.dat");
IM_INCBIN(image_accel_nna_bias, IMAGE_ACCEL_TNPU_FIXTURE_DIR "/pack_res1.dat");

enum {
    PIXELS = IMAGE_ACCEL_TNPU_TILE * IMAGE_ACCEL_TNPU_TILE,
    LANES = 8,
    CHANNELS = 64,
    CHANNEL_GROUP_BYTES = PIXELS * LANES,
    TENSOR_BYTES = PIXELS * CHANNELS,
    KERNEL_TAPS = 9,
    EDGE_LAST = IMAGE_ACCEL_TNPU_TILE - 1,
    EDGE_SIDE = IMAGE_ACCEL_TNPU_TILE - 2,
    EDGE_PIXELS = 2 * (IMAGE_ACCEL_TNPU_TILE + EDGE_SIDE),
    WEIGHT_PACKET_BYTES = LANES * LANES,
    WEIGHT_BYTES = CHANNELS * CHANNELS * KERNEL_TAPS,
    BIAS_BYTES = CHANNELS * 2 * sizeof(int32_t),
    CACHE_LINE_BYTES = 64,
    CODE_OFFSET = 0x1000,
    CODE_BYTES = 0x8f8,
    CODE_LOAD_BYTES = 0x9fc,
    PARAM_OFFSET = 0x2b0,
    PARAM_BYTES = 0x154,
    ROLL_OFFSET = 0x484,
    SERIAL_OFFSET = 0x504,
    SERIAL_BYTES = 0x138,
    COMMIT_OFFSET = 0x64c,
    SCALE_ONE = 64,
    OUTPUT_ZERO = 128
};

enum job_kind {
    JOB_NONE,
    JOB_GRAY,
    JOB_BANK,
    JOB_GOLDEN
};

#define NNA_ALIGNED __attribute__((aligned(CACHE_LINE_BYTES)))

struct tnpu_image_engine {
    LicnKparam param NNA_ALIGNED;
    LicnWorkspace workspace NNA_ALIGNED;
    LicnTensor tensor[5] NNA_ALIGNED;
    LicnRoll rolling NNA_ALIGNED;
    uint8_t op_param[PARAM_BYTES] NNA_ALIGNED;
    uint8_t serial[SERIAL_BYTES] NNA_ALIGNED;
    int32_t result[CACHE_LINE_BYTES / sizeof(int32_t)] NNA_ALIGNED;

    uint8_t input[TENSOR_BYTES] NNA_ALIGNED;
    uint8_t output[TENSOR_BYTES + 2 * CACHE_LINE_BYTES] NNA_ALIGNED;
    uint8_t weights[WEIGHT_BYTES] NNA_ALIGNED;
    int32_t bias[BIAS_BYTES / sizeof(int32_t)] NNA_ALIGNED;

    enum job_kind configured;
    enum job_kind pending;
    unsigned int entry;
    unsigned int job;
    uint32_t submitted_at;
    int8_t kernels[CHANNELS][KERNEL_TAPS];
    uint8_t edges[EDGE_PIXELS * CHANNELS];
    unsigned edges_ready;
    unsigned filter_count;
    image_accel_tnpu_times_t times;
};

static struct tnpu_image_engine *engine;
static unsigned api_guard;
static int reference_collect;

static uint32_t time_us(void)
{
    return (uint32_t)sys_time_get_us();
}

static int enter(void)
{
    return !__atomic_exchange_n(&api_guard, 1U, __ATOMIC_ACQUIRE);
}

static void leave(void)
{
    __atomic_store_n(&api_guard, 0U, __ATOMIC_RELEASE);
}

static void clean(const void *address, size_t bytes)
{
    sys_cache_data_clean_by_addr(address, bytes);
}

static void clean_invalidate(const void *address, size_t bytes)
{
    sys_cache_data_clean_invalidate_by_addr(address, bytes);
}

static void invalidate(const void *address, size_t bytes)
{
    sys_cache_data_invalidate_by_addr(address, bytes);
}

static void bind(LicnTensor *t, void *p, uint32_t bytes)
{
    t->mbo = (LicnMbo){
        .vaddr = (uintptr_t)p, .paddr = (uintptr_t)p,
        .size = bytes, .align = CACHE_LINE_BYTES
    };
}

static uint8_t *output_data(struct tnpu_image_engine *d)
{
    return d->output + CACHE_LINE_BYTES;
}

static int load_engine(void)
{
    if (engine) {
        return 0;
    }
    if (image_accel_nna_inputSize != TENSOR_BYTES ||
        image_accel_nna_outputSize != TENSOR_BYTES ||
        image_accel_nna_weightsSize != WEIGHT_BYTES ||
        image_accel_nna_biasSize != BIAS_BYTES ||
        image_accel_nna_metaSize < COMMIT_OFFSET + 7 ||
        image_accel_nna_opSize < CODE_OFFSET + CODE_LOAD_BYTES ||
        memcmp(image_accel_nna_metaData + COMMIT_OFFSET, "6675da9", 7)) {
        return IMAGE_ACCEL_TNPU_ERROR;
    }

    struct tnpu_image_engine *d = memalign(CACHE_LINE_BYTES, sizeof(*d));
    if (!d) {
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    memset(d, 0, sizeof(*d));
    static const unsigned offsets[] = {0xb0, 0x130, 0x1b0, 0x230, 0x404};
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        memcpy(&d->tensor[i], image_accel_nna_metaData + offsets[i], sizeof(d->tensor[i]));
        memset(&d->tensor[i].mbo, 0, sizeof(d->tensor[i].mbo));
    }
    memcpy(d->op_param, image_accel_nna_metaData + PARAM_OFFSET, sizeof(d->op_param));
    memcpy(&d->rolling, image_accel_nna_metaData + ROLL_OFFSET, sizeof(d->rolling));
    memcpy(d->serial, image_accel_nna_metaData + SERIAL_OFFSET, sizeof(d->serial));
    d->workspace.static_root_vaddr = d->workspace.static_root_paddr = (uintptr_t)d->tensor;
    d->workspace.oram_root_vaddr = d->workspace.oram_root_paddr = 0x15500000U;
    d->param.inputs_num = d->param.outputs_num = 1;
    d->param.outputs[0] = sizeof(LicnTensor);
    d->param.resources_num = 2;
    d->param.resources[0] = 2 * sizeof(LicnTensor);
    d->param.resources[1] = 3 * sizeof(LicnTensor);
    d->param.cache_tensor = 4 * sizeof(LicnTensor);
    d->param.op_type = 7;
    d->param.op_param = (uintptr_t)d->op_param;
    d->param.rolling_info = (uintptr_t)&d->rolling;
    bind(&d->tensor[0], d->input, sizeof(d->input));
    bind(&d->tensor[1], output_data(d), TENSOR_BYTES);
    bind(&d->tensor[2], d->weights, sizeof(d->weights));
    bind(&d->tensor[3], d->bias, sizeof(d->bias));

    if (tnpu_init() != 0) {
        free(d);
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    d->entry = tnpu_load("image_accel_native_3x3.so", image_accel_nna_opData);
    if (!d->entry ||
        memcmp((const void *)(uintptr_t)d->entry, image_accel_nna_opData + CODE_OFFSET, CODE_BYTES)) {
        if (d->entry) {
            tnpu_unload(d->entry);
        }
        free(d);
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    /* The loader leaves host cache policy to its caller. Publish the whole
     * verified fixture PT_LOAD span once, including code at entry + 0x20. */
    clean_invalidate((const void *)(uintptr_t)d->entry, CODE_LOAD_BYTES);
    clean_invalidate(d, sizeof(*d));
    engine = d;
    return 0;
}

static int valid_stride(size_t stride, size_t row_bytes)
{
    const size_t last = IMAGE_ACCEL_TNPU_TILE - 1U;
    return stride >= row_bytes && stride <= (SIZE_MAX - (row_bytes - 1U)) / last;
}

static void prepare_filters(struct tnpu_image_engine *d, const uint8_t *src,
                            size_t stride, const int8_t *kernels, unsigned filter_count,
                            enum job_kind kind)
{
    const int configured = d->configured == JOB_GRAY || d->configured == JOB_BANK;
    if (!configured) {
        memset(d->input, 0, sizeof(d->input));
        for (unsigned group = 0; group < CHANNELS / LANES; ++group) {
            for (unsigned lane = 0; lane < LANES; ++lane) {
                d->bias[group * (LANES * 2) + lane] = 0;
                d->bias[group * (LANES * 2) + LANES + lane] = SCALE_ONE;
            }
        }
        clean(d->input, sizeof(d->input));
        clean(d->bias, sizeof(d->bias));
    }

    const size_t coeff_bytes = filter_count * KERNEL_TAPS;
    if (!configured || d->filter_count != filter_count || memcmp(d->kernels, kernels, coeff_bytes)) {
        /* Each 8x8 input/output pair packs 64 weights with separate
         * low/high nibble planes. Encoded 0x80 is signed zero. */
        for (unsigned packet = 0; packet < WEIGHT_BYTES / WEIGHT_PACKET_BYTES; ++packet) {
            uint8_t *base = d->weights + packet * WEIGHT_PACKET_BYTES;
            memset(base, 0, WEIGHT_PACKET_BYTES / 2);
            memset(base + WEIGHT_PACKET_BYTES / 2, 0x88, WEIGHT_PACKET_BYTES / 2);
        }
        /* The native input sweep reverses the middle row of kernel taps. */
        static const uint8_t row_major_tap[KERNEL_TAPS] = {0, 1, 2, 5, 4, 3, 6, 7, 8};
        for (unsigned filter = 0; filter < filter_count; ++filter) {
            unsigned group_start = (filter / LANES) * (CHANNELS / LANES) * KERNEL_TAPS;
            /* All filters read input lane zero. The paired nibble is zero weight. */
            unsigned lane_byte = (filter % LANES) * LANES / 2;
            for (unsigned tap = 0; tap < KERNEL_TAPS; ++tap) {
                unsigned encoded =
                    (unsigned)((int)kernels[filter * KERNEL_TAPS + row_major_tap[tap]] + OUTPUT_ZERO);
                uint8_t *base = d->weights + (group_start + tap) * WEIGHT_PACKET_BYTES;
                base[lane_byte] = encoded & 0x0fU;
                base[lane_byte + WEIGHT_PACKET_BYTES / 2] = (uint8_t)(0x80U | (encoded >> 4));
            }
        }
        memcpy(d->kernels, kernels, coeff_bytes);
        clean(d->weights, sizeof(d->weights));
    }

    /* Spatial data stays spatial. The native kernel gathers 3x3 neighbors. */
    for (unsigned y = 0; y < IMAGE_ACCEL_TNPU_TILE; ++y) {
        const uint8_t *in = src + (size_t)y * stride;
        uint8_t *out = d->input + (y * IMAGE_ACCEL_TNPU_TILE) * LANES;
        for (unsigned x = 0; x < IMAGE_ACCEL_TNPU_TILE; ++x) {
            out[x * LANES] = in[x];
        }
    }
    clean(d->input, CHANNEL_GROUP_BYTES);
    d->configured = kind;
    d->filter_count = filter_count;
    d->edges_ready = 0;
}

static int start_job(struct tnpu_image_engine *d, enum job_kind kind)
{
    d->result[0] = -1;
    uint32_t start = time_us();
    clean_invalidate(d->result, sizeof(d->result));
    unsigned job;
    /* Immutable code and descriptors were published on load. Each producer
     * publishes all CPU-written tensor ranges before launch and the result
     * slot was just published above. No other job owns these cache lines. */
    unsigned flags = TNPU_JOB_BACKGROUND;
#ifndef IMAGE_ACCEL_TNPU_FORCE_FULL_CACHE_SYNC
    flags |= TNPU_JOB_KEEP_CACHE;
#endif
    if (tnpu_submit(flags, d->entry,
                    (uintptr_t)&d->param, (uintptr_t)&d->workspace,
                    (uintptr_t)d->serial, (uintptr_t)d->result, &job) != 0) {
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    d->submitted_at = start;
    d->times.submit_us = time_us() - start;
    d->job = job;
    d->pending = kind;
    return 0;
}

static int finish_job(struct tnpu_image_engine *d, unsigned timeout_ms)
{
    /* Avoid the service's diagnostic timeout log on normal asynchronous polls.
     * The service uses the same wrap-safe comparison for its completion ID. */
    if (timeout_ms == 0 &&
        (unsigned)(hal_tnpu_task_done_id() - d->job) >= 0x80000000U) {
        return IMAGE_ACCEL_TNPU_PENDING;
    }
    int ret = tnpu_wait(d->job, timeout_ms);
    if (ret == -2) {
        return IMAGE_ACCEL_TNPU_PENDING;
    }
    if (ret != 0) {
        /* The caller cannot reuse a buffer whose job was not proven complete. */
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    d->times.completion_us = time_us() - d->submitted_at;
    d->pending = JOB_NONE;
    invalidate(d->result, sizeof(d->result));
    return d->result[0] == 1 ? 0 : IMAGE_ACCEL_TNPU_ERROR;
}

static int submit_filters(const uint8_t *src, size_t stride, const int8_t *kernels,
                          unsigned filter_count, enum job_kind kind)
{
    if (!src || !kernels || !filter_count || filter_count > CHANNELS ||
        !valid_stride(stride, IMAGE_ACCEL_TNPU_TILE)) {
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    if (!enter()) {
        return IMAGE_ACCEL_TNPU_BUSY;
    }
    int ret = load_engine();
    if (!ret) {
        struct tnpu_image_engine *d = engine;
        if (d->pending != JOB_NONE) {
            ret = IMAGE_ACCEL_TNPU_BUSY;
        } else {
            uint32_t start = time_us();
            d->times = (image_accel_tnpu_times_t){0};
            prepare_filters(d, src, stride, kernels, filter_count, kind);
            d->times.prepare_us = time_us() - start;
            ret = start_job(d, kind);
        }
    }
    leave();
    return ret;
}

static void edge_pixel(const struct tnpu_image_engine *d, unsigned y, unsigned x, uint8_t *dst)
{
    uint8_t samples[KERNEL_TAPS] = {0};
    for (int dy = -1; dy <= 1; ++dy) {
        const unsigned row = (unsigned)((int)y + dy);
        if (row >= IMAGE_ACCEL_TNPU_TILE) {
            continue;
        }
        for (int dx = -1; dx <= 1; ++dx) {
            const unsigned col = (unsigned)((int)x + dx);
            if (col < IMAGE_ACCEL_TNPU_TILE) {
                samples[(dy + 1) * 3 + dx + 1] =
                    d->input[(row * IMAGE_ACCEL_TNPU_TILE + col) * LANES];
            }
        }
    }
    for (unsigned filter = 0; filter < d->filter_count; ++filter) {
        const int8_t *k = d->kernels[filter];
        int sum = OUTPUT_ZERO + k[0] * samples[0] + k[1] * samples[1] + k[2] * samples[2] +
                  k[3] * samples[3] + k[4] * samples[4] + k[5] * samples[5] +
                  k[6] * samples[6] + k[7] * samples[7] + k[8] * samples[8];
        dst[filter] = sum < 0 ? 0 : sum > 255 ? 255 : (uint8_t)sum;
    }
}

#if defined(__riscv_xingenicaie)
typedef aie_vint32_t edge_lanes_t;
#else
typedef int32_t edge_lanes_t __attribute__((vector_size(16)));
#endif

static inline edge_lanes_t edge_multiply_add(edge_lanes_t acc, edge_lanes_t weights, int sample)
{
    const edge_lanes_t pixels = {sample, sample, sample, sample};
#if defined(__riscv_xingenicaie)
    return _aie_addw(acc, _aie_mulw(weights, pixels));
#else
    return acc + weights * pixels;
#endif
}

static inline uint8_t edge_clip(int value)
{
    return value < 0 ? 0 : value > 255 ? 255 : (uint8_t)value;
}

static inline edge_lanes_t edge_weights(const struct tnpu_image_engine *d, unsigned filter, unsigned tap)
{
    return (edge_lanes_t){d->kernels[filter][tap], d->kernels[filter + 1U][tap],
                         d->kernels[filter + 2U][tap], d->kernels[filter + 3U][tap]};
}

static void filter_edge_strip(const struct tnpu_image_engine *d, const uint8_t samples[][6],
                              const uint8_t taps[6], unsigned length, uint8_t *output)
{
    const unsigned count = d->filter_count;
    unsigned filter = 0;
    for (; filter + 4U <= count; filter += 4U) {
        const edge_lanes_t w0 = edge_weights(d, filter, taps[0]);
        const edge_lanes_t w1 = edge_weights(d, filter, taps[1]);
        const edge_lanes_t w2 = edge_weights(d, filter, taps[2]);
        const edge_lanes_t w3 = edge_weights(d, filter, taps[3]);
        const edge_lanes_t w4 = edge_weights(d, filter, taps[4]);
        const edge_lanes_t w5 = edge_weights(d, filter, taps[5]);
        for (unsigned i = 0; i < length; ++i) {
            uint8_t *pixel = output + (size_t)i * count + filter;
            const uint8_t *s = samples[i];
            edge_lanes_t value = {OUTPUT_ZERO, OUTPUT_ZERO, OUTPUT_ZERO, OUTPUT_ZERO};
            value = edge_multiply_add(value, w0, s[0]);
            value = edge_multiply_add(value, w1, s[1]);
            value = edge_multiply_add(value, w2, s[2]);
            value = edge_multiply_add(value, w3, s[3]);
            value = edge_multiply_add(value, w4, s[4]);
            value = edge_multiply_add(value, w5, s[5]);
#if defined(__riscv_xingenicaie)
            const edge_lanes_t zero = {0, 0, 0, 0};
            const edge_lanes_t limit = {255, 255, 255, 255};
            value = _aie_minsw(_aie_maxsw(value, zero), limit);
            for (unsigned lane = 0; lane < 4U; ++lane) {
                pixel[lane] = (uint8_t)value[lane];
            }
#else
            for (unsigned lane = 0; lane < 4U; ++lane) {
                pixel[lane] = edge_clip(value[lane]);
            }
#endif
        }
    }

    for (; filter < count; ++filter) {
        const int8_t *w = d->kernels[filter];
        const int w0 = w[taps[0]], w1 = w[taps[1]], w2 = w[taps[2]];
        const int w3 = w[taps[3]], w4 = w[taps[4]], w5 = w[taps[5]];
        for (unsigned i = 0; i < length; ++i) {
            uint8_t *pixel = output + (size_t)i * count + filter;
            const uint8_t *s = samples[i];
            *pixel = edge_clip(OUTPUT_ZERO + w0 * s[0] + w1 * s[1] + w2 * s[2] +
                               w3 * s[3] + w4 * s[4] + w5 * s[5]);
        }
    }
}

/* These four strips read only the two image rows/columns that can contribute.
 * Corners use the horizontal strip and substitute zero for its missing tap. */
static void stage_edges(struct tnpu_image_engine *d)
{
    enum { ROW_BYTES = IMAGE_ACCEL_TNPU_TILE * LANES };
    static const uint8_t top_taps[6] = {3, 4, 5, 6, 7, 8};
    static const uint8_t bottom_taps[6] = {0, 1, 2, 3, 4, 5};
    static const uint8_t left_taps[6] = {1, 2, 4, 5, 7, 8};
    static const uint8_t right_taps[6] = {0, 1, 3, 4, 6, 7};
    const uint32_t start = time_us();
    const unsigned count = d->filter_count;
    uint8_t samples[IMAGE_ACCEL_TNPU_TILE][6];
    for (unsigned bottom = 0; bottom < 2U; ++bottom) {
        const uint8_t *row0 = d->input + (bottom ? EDGE_SIDE * ROW_BYTES : 0U);
        const uint8_t *row1 = row0 + ROW_BYTES;
        for (unsigned x = 0; x <= EDGE_LAST; ++x) {
            const unsigned col = x * LANES;
            samples[x][0] = x ? row0[col - LANES] : 0;
            samples[x][1] = row0[col];
            samples[x][2] = x < EDGE_LAST ? row0[col + LANES] : 0;
            samples[x][3] = x ? row1[col - LANES] : 0;
            samples[x][4] = row1[col];
            samples[x][5] = x < EDGE_LAST ? row1[col + LANES] : 0;
        }
        filter_edge_strip(d, samples, bottom ? bottom_taps : top_taps, IMAGE_ACCEL_TNPU_TILE,
                          d->edges + bottom * IMAGE_ACCEL_TNPU_TILE * count);
    }
    for (unsigned right = 0; right < 2U; ++right) {
        const uint8_t *row = d->input + (right ? EDGE_SIDE * LANES : 0U);
        for (unsigned i = 0; i < EDGE_SIDE; ++i, row += ROW_BYTES) {
            samples[i][0] = row[0];
            samples[i][1] = row[LANES];
            samples[i][2] = row[ROW_BYTES];
            samples[i][3] = row[ROW_BYTES + LANES];
            samples[i][4] = row[2U * ROW_BYTES];
            samples[i][5] = row[2U * ROW_BYTES + LANES];
        }
        filter_edge_strip(d, samples, right ? right_taps : left_taps, EDGE_SIDE,
                          d->edges + (2U * IMAGE_ACCEL_TNPU_TILE + right * EDGE_SIDE) * count);
    }
    d->edges_ready = 1;
    d->times.edge_us = time_us() - start;
}

static void collect_row(const struct tnpu_image_engine *d, const uint8_t *out, uint8_t *dst,
                        unsigned y)
{
    const unsigned last = IMAGE_ACCEL_TNPU_TILE - 1U;
    const unsigned count = d->filter_count;
    if (y == 0 || y == last) {
        if (d->edges_ready) {
            memcpy(dst, d->edges + (y != 0U ? IMAGE_ACCEL_TNPU_TILE * count : 0U),
                   IMAGE_ACCEL_TNPU_TILE * count);
        } else {
            for (unsigned x = 0; x <= last; ++x) {
                edge_pixel(d, y, x, dst + (size_t)x * count);
            }
        }
        return;
    }

    if (d->edges_ready) {
        const uint8_t *edges = d->edges + (2U * IMAGE_ACCEL_TNPU_TILE + y - 1U) * count;
        memcpy(dst, edges, count);
        memcpy(dst + (size_t)last * count, edges + EDGE_SIDE * count, count);
    } else {
        edge_pixel(d, y, 0, dst);
        edge_pixel(d, y, last, dst + (size_t)last * count);
    }
    const uint8_t *row = out + y * IMAGE_ACCEL_TNPU_TILE * LANES;
    if (d->filter_count == 1U) {
        for (unsigned x = 1; x < last; ++x) {
            dst[x] = row[x * LANES];
        }
        return;
    }

    const int aligned = !reference_collect && (((uintptr_t)dst | count) & 3U) == 0U;
    const unsigned full = count / LANES;
    for (unsigned group = 0; group < full; ++group) {
        const uint8_t *in = row + group * CHANNEL_GROUP_BYTES + LANES;
        uint8_t *lanes = dst + group * LANES + count;
        if (aligned) {
            /* Native rows and group starts are at least 4-byte aligned.
             * Communicate alignment to RV32 GCC without U8/U32 aliasing. */
            for (unsigned x = 1; x < last; x += 2U) {
                __builtin_memcpy(__builtin_assume_aligned(lanes, 4),
                                 __builtin_assume_aligned(in, 4), LANES);
                __builtin_memcpy(__builtin_assume_aligned(lanes + count, 4),
                                 __builtin_assume_aligned(in + LANES, 4), LANES);
                lanes += 2U * count;
                in += 2U * LANES;
            }
        } else {
            for (unsigned x = 1; x < last; ++x) {
                __builtin_memcpy(dst + group * LANES + (size_t)x * count,
                                 row + group * CHANNEL_GROUP_BYTES + x * LANES, LANES);
            }
        }
    }
    const unsigned tail = d->filter_count % LANES;
    if (tail) {
        const uint8_t *in = row + full * CHANNEL_GROUP_BYTES;
        for (unsigned x = 1; x < last; ++x) {
            uint8_t *lanes = dst + (size_t)x * d->filter_count + full * LANES;
            for (unsigned lane = 0; lane < tail; ++lane) {
                lanes[lane] = in[x * LANES + lane];
            }
        }
    }
}

static int wait_filters(uint8_t *dst, size_t stride, unsigned timeout_ms, enum job_kind kind)
{
    if (!dst) {
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    if (!enter()) {
        return IMAGE_ACCEL_TNPU_BUSY;
    }
    struct tnpu_image_engine *d = engine;
    int ret = IMAGE_ACCEL_TNPU_ERROR;
    if (d && d->pending == kind && valid_stride(stride, IMAGE_ACCEL_TNPU_TILE * d->filter_count)) {
        const int staged_edges = !reference_collect && d->filter_count >= LANES;
        if (staged_edges && !d->edges_ready && timeout_ms == 0 &&
            (unsigned)(hal_tnpu_task_done_id() - d->job) >= 0x80000000U) {
            /* Work in driver-owned scratch while the TNPU is still running.
             * A failure or timeout must not expose a partial destination. */
            stage_edges(d);
        }
        ret = finish_job(d, timeout_ms);
        if (ret == 0) {
            uint32_t start = time_us();
            if (staged_edges && !d->edges_ready) {
                stage_edges(d);
            }
            const uint8_t *out = output_data(d);
            unsigned groups = (d->filter_count + LANES - 1U) / LANES;
            invalidate(out, groups * CHANNEL_GROUP_BYTES);
            for (unsigned y = 0; y < IMAGE_ACCEL_TNPU_TILE; ++y) {
                collect_row(d, out, dst + (size_t)y * stride, y);
            }
            d->times.collect_us = time_us() - start;
        }
    }
    leave();
    return ret;
}

int image_accel_tnpu_submit(const uint8_t *src, size_t stride, const int8_t kernel[9])
{
    return submit_filters(src, stride, kernel, 1, JOB_GRAY);
}

int image_accel_tnpu_wait(uint8_t *dst, size_t stride, unsigned timeout_ms)
{
    return wait_filters(dst, stride, timeout_ms, JOB_GRAY);
}

int image_accel_tnpu_bank_submit(const uint8_t *src, size_t stride, const int8_t *kernels,
                                uint8_t count)
{
    return submit_filters(src, stride, kernels, count, JOB_BANK);
}

int image_accel_tnpu_bank_wait(uint8_t *dst, size_t stride, unsigned timeout_ms)
{
    return wait_filters(dst, stride, timeout_ms, JOB_BANK);
}

int image_accel_tnpu_fixture_submit(void)
{
    if (!enter()) {
        return IMAGE_ACCEL_TNPU_BUSY;
    }
    int ret = load_engine();
    if (!ret) {
        struct tnpu_image_engine *d = engine;
        if (d->pending != JOB_NONE) {
            ret = IMAGE_ACCEL_TNPU_BUSY;
        } else {
            uint32_t start = time_us();
            d->times = (image_accel_tnpu_times_t){0};
            if (d->configured != JOB_GOLDEN) {
                memcpy(d->input, image_accel_nna_inputData, sizeof(d->input));
                memcpy(d->weights, image_accel_nna_weightsData, sizeof(d->weights));
                memcpy(d->bias, image_accel_nna_biasData, sizeof(d->bias));
                clean(d->input, sizeof(d->input));
                clean(d->weights, sizeof(d->weights));
                clean(d->bias, sizeof(d->bias));
            }
            memset(d->output, 0xa5, sizeof(d->output));
            clean_invalidate(d->output, sizeof(d->output));
            d->configured = JOB_GOLDEN;
            d->times.prepare_us = time_us() - start;
            ret = start_job(d, JOB_GOLDEN);
        }
    }
    leave();
    return ret;
}

int image_accel_tnpu_fixture_wait(unsigned timeout_ms)
{
    if (!enter()) {
        return IMAGE_ACCEL_TNPU_BUSY;
    }
    struct tnpu_image_engine *d = engine;
    int ret = IMAGE_ACCEL_TNPU_ERROR;
    if (d && d->pending == JOB_GOLDEN) {
        ret = finish_job(d, timeout_ms);
        if (!ret) {
            uint32_t start = time_us();
            invalidate(d->output, sizeof(d->output));
            if (memcmp(output_data(d), image_accel_nna_outputData, TENSOR_BYTES)) {
                ret = IMAGE_ACCEL_TNPU_ERROR;
            }
            for (unsigned i = 0; i < CACHE_LINE_BYTES; ++i) {
                if (d->output[i] != 0xa5 ||
                    d->output[CACHE_LINE_BYTES + TENSOR_BYTES + i] != 0xa5) {
                    ret = IMAGE_ACCEL_TNPU_ERROR;
                }
            }
            d->times.collect_us = time_us() - start;
        }
    }
    leave();
    return ret;
}

int image_accel_tnpu_selftest(void)
{
    int ret = image_accel_tnpu_fixture_submit();
    return ret ? ret : image_accel_tnpu_fixture_wait(2000);
}

int image_accel_tnpu_set_reference_collect(int enabled)
{
    if (!enter()) {
        return IMAGE_ACCEL_TNPU_BUSY;
    }
    int ret = 0;
    if (engine && engine->pending != JOB_NONE) {
        ret = IMAGE_ACCEL_TNPU_BUSY;
    } else {
        reference_collect = enabled != 0;
    }
    leave();
    return ret;
}

int image_accel_tnpu_last_times(image_accel_tnpu_times_t *times)
{
    if (!times || !enter()) {
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    if (!engine) {
        leave();
        return IMAGE_ACCEL_TNPU_ERROR;
    }
    *times = engine->times;
    leave();
    return 0;
}

int image_accel_tnpu_discard(unsigned timeout_ms)
{
    if (!enter()) {
        return IMAGE_ACCEL_TNPU_BUSY;
    }
    int ret = 0;
    struct tnpu_image_engine *d = engine;
    if (d && d->pending != JOB_NONE) {
        ret = finish_job(d, timeout_ms);
        if (d->pending == JOB_NONE) {
            /* Terminal operator failure also relinquishes the slot. */
            ret = 0;
        }
    }
    leave();
    return ret;
}

void image_accel_tnpu_release(void)
{
    if (!enter()) {
        return;
    }
    struct tnpu_image_engine *d = engine;
    if (d && d->pending == JOB_NONE) {
        tnpu_unload(d->entry);
        free(d);
        engine = NULL;
    }
    /* Shared TNPU service lifetime belongs to the application. */
    leave();
}
