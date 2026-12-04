#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "im_time.h"
#include "image_accel_v0_wire.h"
#include "ipc.h"
#include "ipc_msg.h"
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
#include "hal_v0_pma.h"
#include "im_cache.h"
#include "im_config.h"
#include "im_mmio.h"
#include "image_accel_v0_psram.h"
#include "image_accel_v0_psram_wire.h"
#endif

#define IMAGE_ACCEL_V0_HELLO_PERIOD_MS 20U

static volatile uintptr_t s_tile_address;
static volatile uint32_t s_reply_sequence;
static volatile int32_t s_reply_status;
static uint32_t s_next_hello;
static uint32_t s_next_sequence;
static volatile uint32_t s_active_sequence;
static bool s_hello_sent;
static bool s_ready_handler_registered;
static bool s_done_handler_registered;
static uint16_t *s_output;
static unsigned s_active_count;
static bool s_staged_word_copy;
static volatile bool s_profile_active;
static uint32_t s_profile_send_start;
static image_accel_v0_profile_t s_active_profile;
static image_accel_v0_profile_t s_completed_profile;
static uint32_t s_completed_profile_sequence;

#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
#define PSRAM_PROBE_ROUNDS  3U
#define PSRAM_PROBE_TIMEOUT_US 250000U
#define PSRAM_QUERY_PERIOD_US  20000U
#define PSRAM_JOB_ABANDONED UINT32_MAX

static image_accel_v0_psram_wire_t s_psram
    __attribute__((aligned(IMAGE_ACCEL_V0_PSRAM_BYTES)));
static uintptr_t s_psram_physical;
static uint32_t s_psram_kind;
static volatile uint32_t s_psram_peer_abi;
static uint32_t s_psram_started_us;
static uint32_t s_psram_next_query;
static uint32_t s_psram_probe_us;
static unsigned s_psram_round;
static bool s_psram_started;
static int s_psram_error;
#endif

static error_code_t on_ready(uint32_t type, const void *payload, uint32_t size, void *arg)
{
    (void)type;
    (void)arg;
    image_accel_v0_ready_t ready;
    if (size != sizeof(ready)) {
        return IM_ERR_INVALID_PARAM;
    }

    memcpy(&ready, payload, sizeof(ready));
    if (ready.abi != IMAGE_ACCEL_V0_ABI ||
        ready.address < IMAGE_ACCEL_V0_SRAM_START ||
        ready.address > IMAGE_ACCEL_V0_SRAM_END - sizeof(image_accel_v0_tile_t) ||
        ready.address % IMAGE_ACCEL_V0_ALIGNMENT != 0U) {
        return IM_ERR_INVALID_PARAM;
    }

    if (s_tile_address != 0U && s_tile_address != ready.address) {
        return IM_ERR_INVALID_STATE;
    }
    s_tile_address = ready.address;
    return IM_OK;
}

static error_code_t on_done(uint32_t type, const void *payload, uint32_t size, void *arg)
{
    (void)type;
    (void)arg;
    image_accel_v0_profile_result_t message = {0};
    if (size != sizeof(message.result) && size != sizeof(message)) {
        return IM_ERR_INVALID_PARAM;
    }

    memcpy(&message, payload, size);
    const image_accel_v0_result_t result = message.result;
    if (result.sequence != s_active_sequence) {
        return IM_OK;
    }
    if (s_profile_active) {
        if (size != sizeof(message)) {
            return IM_ERR_INVALID_PARAM;
        }
        s_active_profile.turnaround_us = (uint32_t)sys_time_get_us() - s_profile_send_start;
        s_active_profile.worker_cycles = message.worker_cycles;
    }
    s_reply_status = result.status;
    image_accel_v0_fence();
    s_reply_sequence = result.sequence;
    return IM_OK;
}

int image_accel_v0_init(void)
{
    error_code_t ret;
    if (s_tile_address != 0U) {
        return 0;
    }

    if (!s_ready_handler_registered) {
        ret = ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_READY, on_ready, NULL);
        if (ret != IM_OK) {
            return -(int)ret;
        }
        s_ready_handler_registered = true;
    }
    if (!s_done_handler_registered) {
        ret = ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_DONE, on_done, NULL);
        if (ret != IM_OK) {
            return -(int)ret;
        }
        s_done_handler_registered = true;
    }
    ret = ipc_init();
    if (ret != IM_OK) {
        return -(int)ret;
    }

    const uint32_t now = sys_time_get_ms();
    if (!s_hello_sent || (int32_t)(now - s_next_hello) >= 0) {
        ret = ipc_msg_send_to_core(IMAGE_ACCEL_V0_MSG_HELLO, NULL, 0U);
        s_next_hello = now + IMAGE_ACCEL_V0_HELLO_PERIOD_MS;
        s_hello_sent = true;
        if (ret != IM_OK && ret != IM_ERR_NOT_READY && ret != IM_ERR_BUSY) {
            return -(int)ret;
        }
    }
    return s_tile_address != 0U ? 0 : 1;
}

static void reap_discarded(void)
{
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
    if (s_psram_kind != 0U && s_psram_kind != PSRAM_JOB_ABANDONED) {
        return;
    }
#endif
    if (s_active_sequence != 0U && s_output == NULL &&
        s_reply_sequence == s_active_sequence) {
        s_active_sequence = 0U;
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
        s_psram_kind = 0U;
#endif
    }
}

static uint32_t next_sequence(void)
{
    if (++s_next_sequence == 0U) {
        ++s_next_sequence;
    }
    return s_next_sequence;
}

typedef uint32_t image_accel_copy_word_t __attribute__((__may_alias__));

static void copy_staged(void *dst, const void *src, size_t bytes, bool words)
{
    /* The SDK's small memcpy uses byte accesses. Aligned word accesses
     * reduce V1 transactions over the bridge to the same SRAM buffers. */
    if (words && (((uintptr_t)dst | (uintptr_t)src) & (sizeof(image_accel_copy_word_t) - 1U)) == 0U) {
        image_accel_copy_word_t *out = dst;
        const image_accel_copy_word_t *in = src;
        const size_t count = bytes / sizeof(*out);
        for (size_t i = 0; i < count; ++i) {
            out[i] = in[i];
        }
        dst = out + count;
        src = in + count;
        bytes %= sizeof(*out);
    }
    if (bytes != 0U) {
        memcpy(dst, src, bytes);
    }
}

static int submit_staged(const uint16_t *base, const uint16_t *target,
                         const uint8_t *alpha, uint16_t *out, unsigned count,
                         bool profile, enum image_accel_v0_kernel kernel, uint32_t *seq)
{
    if (base == NULL || target == NULL || alpha == NULL || out == NULL || seq == NULL ||
        count == 0U || count > IMAGE_ACCEL_V0_MAX_PIXELS) {
        return -IM_ERR_INVALID_PARAM;
    }

    const int state = image_accel_v0_init();
    if (state != 0) {
        return state > 0 ? -IM_ERR_NOT_READY : state;
    }

    reap_discarded();
    if (s_active_sequence != 0U) {
        return -IM_ERR_BUSY;
    }

    const uint32_t copy_start = profile ? (uint32_t)sys_time_get_us() : 0U;
    image_accel_v0_tile_t *tile = (image_accel_v0_tile_t *)s_tile_address;
    const bool words = kernel != IMAGE_ACCEL_V0_KERNEL_PACKED_BYTES &&
                       kernel != IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES;
    const bool baseline = kernel == IMAGE_ACCEL_V0_KERNEL_BASELINE ||
                          kernel == IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES;
    copy_staged(tile->base, base, count * sizeof(*base), words);
    copy_staged(tile->target, target, count * sizeof(*target), words);
    copy_staged(tile->alpha, alpha, count * sizeof(*alpha), words);
    image_accel_v0_fence();

    const uint32_t copied_at = profile ? (uint32_t)sys_time_get_us() : 0U;
    const image_accel_v0_profile_request_t message = {
        .request = {.sequence = next_sequence(), .count = count},
        .kernel = baseline ? IMAGE_ACCEL_V0_KERNEL_BASELINE : IMAGE_ACCEL_V0_KERNEL_PACKED,
    };
    s_reply_sequence = 0U;
    s_active_sequence = message.request.sequence;
    s_active_count = count;
    s_output = out;
    s_staged_word_copy = words;
    s_profile_active = profile;
    if (profile) {
        s_active_profile = (image_accel_v0_profile_t){.copy_in_us = copied_at - copy_start};
        s_profile_send_start = (uint32_t)sys_time_get_us();
    }
    const error_code_t ret = ipc_msg_send_to_core(
        profile ? IMAGE_ACCEL_V0_MSG_BLEND_PROFILE : IMAGE_ACCEL_V0_MSG_BLEND,
        &message, profile ? sizeof(message) : sizeof(message.request));
    if (profile) {
        s_active_profile.send_us = (uint32_t)sys_time_get_us() - s_profile_send_start;
    }
    if (ret != IM_OK) {
        s_output = NULL;
        if (ret == IM_ERR_NOT_READY || ret == IM_ERR_BUSY) {
            s_active_sequence = 0U;
        }
        return -(int)ret;
    }

    *seq = message.request.sequence;
    return 0;
}

int image_accel_v0_submit(const uint16_t *base, const uint16_t *target,
                          const uint8_t *alpha, uint16_t *out,
                          unsigned count, uint32_t *seq)
{
    return submit_staged(base, target, alpha, out, count, false,
                         IMAGE_ACCEL_V0_KERNEL_BASELINE, seq);
}

int image_accel_v0_submit_profile(const uint16_t *base, const uint16_t *target,
                                 const uint8_t *alpha, uint16_t *out, unsigned count,
                                 enum image_accel_v0_kernel kernel, uint32_t *seq)
{
    if (kernel != IMAGE_ACCEL_V0_KERNEL_BASELINE && kernel != IMAGE_ACCEL_V0_KERNEL_PACKED &&
        kernel != IMAGE_ACCEL_V0_KERNEL_PACKED_BYTES && kernel != IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES) {
        return -IM_ERR_INVALID_PARAM;
    }
    return submit_staged(base, target, alpha, out, count, true, kernel, seq);
}

int image_accel_v0_get_profile(uint32_t seq, image_accel_v0_profile_t *profile)
{
    if (seq == 0U || seq != s_completed_profile_sequence || profile == NULL) {
        return -IM_ERR_INVALID_PARAM;
    }
    *profile = s_completed_profile;
    return 0;
}

int image_accel_v0_poll(uint32_t seq)
{
    if (seq == 0U || seq != s_active_sequence || s_output == NULL) {
        return -IM_ERR_INVALID_PARAM;
    }
    if (s_reply_sequence != seq) {
        return 1;
    }

    image_accel_v0_fence();
    const int32_t status = s_reply_status;
    if (status == IM_OK) {
        const image_accel_v0_tile_t *tile = (const image_accel_v0_tile_t *)s_tile_address;
        const uint32_t copy_start = s_profile_active ? (uint32_t)sys_time_get_us() : 0U;
        copy_staged(s_output, tile->base, s_active_count * sizeof(*s_output), s_staged_word_copy);
        if (s_profile_active) {
            s_active_profile.copy_out_us = (uint32_t)sys_time_get_us() - copy_start;
            s_completed_profile = s_active_profile;
            s_completed_profile_sequence = seq;
        }
    }

    s_active_sequence = 0U;
    s_output = NULL;
    s_profile_active = false;
    return status;
}

int image_accel_v0_discard(uint32_t seq)
{
    if (seq == 0U || seq != s_active_sequence || s_output == NULL) {
        return -IM_ERR_INVALID_PARAM;
    }

    s_output = NULL;
    reap_discarded();
    return 0;
}

#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
static error_code_t on_psram_ack(uint32_t type, const void *payload, uint32_t size, void *arg)
{
    (void)type;
    (void)arg;
    uint32_t abi;
    if (size != sizeof(abi)) {
        return IM_ERR_INVALID_PARAM;
    }
    memcpy(&abi, payload, sizeof(abi));
    s_psram_peer_abi = abi;
    return IM_OK;
}

static int psram_install_window(void)
{
    const uintptr_t virt = (uintptr_t)&s_psram;
    const uintptr_t physical = im_mmio_virt_to_phys(&s_psram);
    const v0_regs_t *regs = V0_CCU;
    if (!image_accel_v0_psram_address_valid(physical) ||
        virt != (0x80000000U + physical) ||
        virt < CONFIG_G32S10_V1_MEM_START ||
        CONFIG_G32S10_V1_MEM_SIZE < IMAGE_ACCEL_V0_PSRAM_BYTES ||
        virt - CONFIG_G32S10_V1_MEM_START >
            CONFIG_G32S10_V1_MEM_SIZE - IMAGE_ACCEL_V0_PSRAM_BYTES) {
        return -IM_ERR_INVALID_PARAM;
    }
    if (regs->pma_addr[IMAGE_ACCEL_V0_PSRAM_SLOT] != 0U ||
        regs->pma_cfg[IMAGE_ACCEL_V0_PSRAM_SLOT] != 0U) {
        return -IM_ERR_BUSY;
    }

    const hal_v0_pma_napot_config_t region = {
        .index = IMAGE_ACCEL_V0_PSRAM_SLOT,
        .start = physical,
        .size_bytes = IMAGE_ACCEL_V0_PSRAM_BYTES,
        .readable = true,
        .writable = true,
        .executable = false,
        .cached = false,
    };
    const error_code_t ret = hal_v0_pma_set_region_napot_full(&region);
    if (ret != IM_OK) {
        return -(int)ret;
    }
    image_accel_v0_fence();
    if (!image_accel_v0_psram_pma_matches(physical)) {
        (void)hal_v0_pma_clear_region(IMAGE_ACCEL_V0_PSRAM_SLOT);
        return -IM_ERR_HARDWARE;
    }
    s_psram_physical = physical;
    return 0;
}

static int psram_start(uint32_t type, unsigned count, uint32_t seq)
{
    const image_accel_v0_psram_request_t request = {
        .sequence = seq,
        .physical = (uint32_t)s_psram_physical,
        .count = count,
    };
    s_reply_sequence = 0U;
    s_profile_active = false;
    s_active_sequence = seq;
    s_active_count = count;
    s_psram_kind = type;
    image_accel_v0_fence();

    const error_code_t ret = ipc_msg_send_to_core(type, &request, sizeof(request));
    if (ret != IM_OK) {
        if (ret == IM_ERR_NOT_READY || ret == IM_ERR_BUSY) {
            s_active_sequence = 0U;
            s_psram_kind = 0U;
        } else {
            /* A message may have become visible before the kick failed. */
            s_psram_kind = PSRAM_JOB_ABANDONED;
        }
        return -(int)ret;
    }
    return 0;
}

static int psram_fail(int error)
{
    s_psram_error = error;
    if (s_psram_kind == IMAGE_ACCEL_V0_MSG_PSRAM_TEST) {
        s_psram_kind = PSRAM_JOB_ABANDONED;
    }
    reap_discarded();
    return error;
}

static int psram_test_window(void)
{
    const unsigned words = sizeof(s_psram.probe) / sizeof(s_psram.probe[0]);
    const unsigned stride = IMAGE_ACCEL_V0_ALIGNMENT / sizeof(s_psram.probe[0]);

    if (s_psram_kind == IMAGE_ACCEL_V0_MSG_PSRAM_TEST) {
        if (s_reply_sequence != s_active_sequence) {
            return 1;
        }
        image_accel_v0_fence();
        const int32_t status = s_reply_status;
        const uint32_t seq = s_active_sequence;
        s_active_sequence = 0U;
        s_psram_kind = 0U;
        if (status != IM_OK) {
            return psram_fail(status);
        }

        sys_cache_data_invalidate_by_addr(&s_psram, sizeof(s_psram));
        for (unsigned word = 0; word < words; word += stride) {
            if (s_psram.probe[word] != ~image_accel_v0_psram_pattern(seq, word)) {
                return psram_fail(-IM_ERR_IO);
            }
        }
        if (++s_psram_round == PSRAM_PROBE_ROUNDS) {
            return 0;
        }
    }

    if (s_active_sequence != 0U) {
        return 1;
    }
    const uint32_t seq = next_sequence();
    for (unsigned word = 0; word < words; word += stride) {
        s_psram.probe[word] = image_accel_v0_psram_pattern(seq, word);
    }
    sys_cache_data_clean_invalidate_by_addr(&s_psram, sizeof(s_psram));
    const int ret = psram_start(IMAGE_ACCEL_V0_MSG_PSRAM_TEST, 0U, seq);
    if (ret != 0 && ret != -IM_ERR_NOT_READY && ret != -IM_ERR_BUSY) {
        return psram_fail(ret);
    }
    return 1;
}

int image_accel_v0_psram_ready(uint32_t *probe_us)
{
    reap_discarded();
    if (s_psram_error) {
        return s_psram_error;
    }
    const int ready = image_accel_v0_init();
    if (ready != 0) {
        return ready;
    }
    if (s_psram_round == PSRAM_PROBE_ROUNDS) {
        if (probe_us != NULL) {
            *probe_us = s_psram_probe_us;
        }
        return 0;
    }

    const uint32_t now = (uint32_t)sys_time_get_us();
    if (!s_psram_started) {
        const error_code_t ret =
            ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_PSRAM_ACK, on_psram_ack, NULL);
        if (ret != IM_OK) {
            return psram_fail(-(int)ret);
        }
        s_psram_started = true;
        s_psram_started_us = now;
        s_psram_next_query = now;
    }
    if (now - s_psram_started_us >= PSRAM_PROBE_TIMEOUT_US) {
        return psram_fail(s_psram_peer_abi == 0U ? -IM_ERR_UNSUPPORTED : -IM_ERR_TIMEOUT);
    }
    if (s_psram_peer_abi == 0U) {
        if ((int32_t)(now - s_psram_next_query) >= 0) {
            const error_code_t ret =
                ipc_msg_send_to_core(IMAGE_ACCEL_V0_MSG_PSRAM_CAPS, NULL, 0U);
            s_psram_next_query = now + PSRAM_QUERY_PERIOD_US;
            if (ret != IM_OK && ret != IM_ERR_NOT_READY && ret != IM_ERR_BUSY) {
                return psram_fail(-(int)ret);
            }
        }
        return 1;
    }
    if (s_psram_peer_abi != IMAGE_ACCEL_V0_PSRAM_ABI) {
        return psram_fail(-IM_ERR_UNSUPPORTED);
    }
    if (s_psram_physical == 0U) {
        const int ret = psram_install_window();
        if (ret != 0) {
            return psram_fail(ret);
        }
    }

    const int ret = psram_test_window();
    if (ret == 0) {
        s_psram_probe_us = (uint32_t)sys_time_get_us() - s_psram_started_us;
        if (probe_us != NULL) {
            *probe_us = s_psram_probe_us;
        }
    }
    return ret;
}

int image_accel_v0_psram_buffers(image_accel_v0_psram_buffers_t *buffers)
{
    if (buffers == NULL) {
        return -IM_ERR_INVALID_PARAM;
    }
    if (s_psram_round != PSRAM_PROBE_ROUNDS) {
        return -IM_ERR_NOT_READY;
    }
    reap_discarded();
    if (s_active_sequence != 0U) {
        return -IM_ERR_BUSY;
    }
    *buffers = (image_accel_v0_psram_buffers_t){
        .base = s_psram.mix.inputs.base,
        .target = s_psram.mix.inputs.target,
        .alpha = s_psram.mix.inputs.alpha,
        .out = s_psram.mix.out,
        .capacity = IMAGE_ACCEL_V0_MAX_PIXELS,
    };
    return 0;
}

int image_accel_v0_psram_submit(unsigned count, uint32_t *seq)
{
    if (seq == NULL || count == 0U || count > IMAGE_ACCEL_V0_MAX_PIXELS) {
        return -IM_ERR_INVALID_PARAM;
    }
    if (s_psram_round != PSRAM_PROBE_ROUNDS) {
        return -IM_ERR_NOT_READY;
    }
    reap_discarded();
    if (s_active_sequence != 0U) {
        return -IM_ERR_BUSY;
    }
    if (!image_accel_v0_psram_pma_matches(s_psram_physical)) {
        return -IM_ERR_HARDWARE;
    }

    const size_t pixels_bytes = count * sizeof(uint16_t);
    sys_cache_data_clean_by_addr(s_psram.mix.inputs.base, pixels_bytes);
    sys_cache_data_clean_by_addr(s_psram.mix.inputs.target, pixels_bytes);
    sys_cache_data_clean_by_addr(s_psram.mix.inputs.alpha, count);
    sys_cache_data_clean_invalidate_by_addr(s_psram.mix.out, pixels_bytes);

    const uint32_t id = next_sequence();
    const int ret = psram_start(IMAGE_ACCEL_V0_MSG_PSRAM_MIX, count, id);
    if (ret == 0) {
        *seq = id;
    }
    return ret;
}

static int psram_collect(uint32_t seq, bool keep_output)
{
    if (seq == 0U || seq != s_active_sequence ||
        s_psram_kind != IMAGE_ACCEL_V0_MSG_PSRAM_MIX) {
        return -IM_ERR_INVALID_PARAM;
    }
    if (s_reply_sequence != seq) {
        return 1;
    }

    image_accel_v0_fence();
    const int32_t ret = s_reply_status;
    if (keep_output && ret == IM_OK) {
        sys_cache_data_invalidate_by_addr(s_psram.mix.out,
                                          s_active_count * sizeof(uint16_t));
    }
    s_active_sequence = 0U;
    s_psram_kind = 0U;
    return keep_output ? ret : 0;
}

int image_accel_v0_psram_poll(uint32_t seq)
{
    return psram_collect(seq, true);
}

int image_accel_v0_psram_discard(uint32_t seq)
{
    return psram_collect(seq, false);
}
#endif
