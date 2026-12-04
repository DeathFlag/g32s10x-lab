#include <stdint.h>
#include <string.h>

#include "image_accel_v0_wire.h"
#include "ipc.h"
#include "ipc_msg.h"
#include "irqflags.h"
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
#include "image_accel_v0_psram_wire.h"
#endif

static image_accel_v0_tile_t s_tile __attribute__((aligned(IMAGE_ACCEL_V0_ALIGNMENT)));
static volatile uint32_t s_requested_sequence;
static volatile uint32_t s_requested_count;
static volatile uint32_t s_requested_kernel;
static volatile uint32_t s_requested_profile;
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
static volatile uint32_t s_requested_type;
static volatile uint32_t s_requested_physical;
static uintptr_t s_tested_physical;
#endif

static error_code_t on_hello(uint32_t type, const void *payload, uint32_t size, void *args)
{
    (void)type;
    (void)payload;
    (void)args;
    if (size != 0U) {
        return IM_ERR_INVALID_PARAM;
    }

    const image_accel_v0_ready_t ready = {
        .abi = IMAGE_ACCEL_V0_ABI,
        .address = (uint32_t)(uintptr_t)&s_tile,
    };
    return ipc_msg_reply(IMAGE_ACCEL_V0_MSG_READY, &ready, sizeof(ready));
}

static error_code_t on_request(uint32_t type, const void *payload, uint32_t size, void *args)
{
    (void)args;
    image_accel_v0_profile_request_t message = {0};
    const uint32_t profiled = type == IMAGE_ACCEL_V0_MSG_BLEND_PROFILE;
    if (size != (profiled ? sizeof(message) : sizeof(message.request))) {
        return IM_ERR_INVALID_PARAM;
    }
    memcpy(&message, payload, size);
    if (profiled && message.kernel != IMAGE_ACCEL_V0_KERNEL_BASELINE &&
        message.kernel != IMAGE_ACCEL_V0_KERNEL_PACKED) {
        return IM_ERR_INVALID_PARAM;
    }

    const image_accel_v0_request_t request = message.request;
    if (request.sequence == 0U || s_requested_sequence != 0U) {
        return IM_ERR_BUSY;
    }

#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
    s_requested_type = IMAGE_ACCEL_V0_MSG_BLEND;
#endif
    s_requested_count = request.count;
    s_requested_kernel = profiled ? message.kernel : IMAGE_ACCEL_V0_KERNEL_BASELINE;
    s_requested_profile = profiled;
    s_requested_sequence = request.sequence;
    return IM_OK;
}

static int32_t blend_tile_baseline(const image_accel_v0_tile_t *tile, uint16_t *out, uint32_t count)
{
    if (count == 0U || count > IMAGE_ACCEL_V0_MAX_PIXELS) {
        return -IM_ERR_INVALID_PARAM;
    }

    for (uint32_t i = 0; i < count; ++i) {
        const unsigned strength = tile->alpha[i];
        if (strength > 32U) {
            return -IM_ERR_INVALID_PARAM;
        }

        const unsigned remaining = 32U - strength;
        const uint16_t a = tile->base[i];
        const uint16_t b = tile->target[i];
        const unsigned red_blue = ((a & 0xf81fU) * remaining + (b & 0xf81fU) * strength) >> 5;
        const unsigned green = ((a & 0x07e0U) * remaining + (b & 0x07e0U) * strength) >> 5;
        out[i] = (uint16_t)((red_blue & 0xf81fU) | (green & 0x07e0U));
    }
    return IM_OK;
}

static uint16_t blend_pixel_packed(uint16_t base, uint16_t target, uint32_t strength)
{
    /* Five fractional bits fit between adjacent R, G and B products once
     * the green channel is moved above red. The total weighted sum fits
     * in uint32_t, so the delta form is exact even when target < base. */
    const uint32_t a = ((uint32_t)(base & 0x07e0U) << 16) | (base & 0xf81fU);
    const uint32_t b = ((uint32_t)(target & 0x07e0U) << 16) | (target & 0xf81fU);
    const uint32_t mixed = ((a << 5) + (b - a) * strength) >> 5;
    return (uint16_t)((mixed & 0xf81fU) | ((mixed >> 16) & 0x07e0U));
}

static int32_t blend_tile_packed(const image_accel_v0_tile_t *tile, uint16_t *out, uint32_t count)
{
    if (count == 0U || count > IMAGE_ACCEL_V0_MAX_PIXELS) {
        return -IM_ERR_INVALID_PARAM;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t strength = tile->alpha[i];
        if (strength > 32U) {
            return -IM_ERR_INVALID_PARAM;
        }
        out[i] = blend_pixel_packed(tile->base[i], tile->target[i], strength);
    }
    return IM_OK;
}

static uint32_t worker_cycle_count(void)
{
    uint32_t cycles;
    __asm__ volatile("csrr %0, mcycle" : "=r"(cycles) :: "memory");
    return cycles;
}

#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
static error_code_t on_psram_caps(uint32_t type, const void *payload, uint32_t size, void *args)
{
    (void)type;
    (void)payload;
    (void)args;
    if (size != 0U) {
        return IM_ERR_INVALID_PARAM;
    }
    const uint32_t abi = IMAGE_ACCEL_V0_PSRAM_ABI;
    return ipc_msg_reply(IMAGE_ACCEL_V0_MSG_PSRAM_ACK, &abi, sizeof(abi));
}

static error_code_t on_psram_request(uint32_t type, const void *payload, uint32_t size, void *args)
{
    (void)args;
    image_accel_v0_psram_request_t request;
    if (size != sizeof(request)) {
        return IM_ERR_INVALID_PARAM;
    }

    memcpy(&request, payload, sizeof(request));
    if (request.sequence == 0U || s_requested_sequence != 0U) {
        return IM_ERR_BUSY;
    }
    s_requested_type = type;
    s_requested_physical = request.physical;
    s_requested_profile = 0U;
    s_requested_count = request.count;
    s_requested_sequence = request.sequence;
    return IM_OK;
}

static int32_t run_psram(uint32_t type, uintptr_t physical, uint32_t sequence, uint32_t count)
{
    if (!image_accel_v0_psram_address_valid(physical) ||
        !image_accel_v0_psram_pma_matches(physical)) {
        return -IM_ERR_INVALID_PARAM;
    }

    image_accel_v0_psram_wire_t *arena = (image_accel_v0_psram_wire_t *)physical;
    if (type == IMAGE_ACCEL_V0_MSG_PSRAM_MIX) {
        if (physical != s_tested_physical) {
            return -IM_ERR_NOT_READY;
        }
        return blend_tile_baseline(&arena->mix.inputs, arena->mix.out, count);
    }

    volatile uint32_t *probe = arena->probe;
    const unsigned words = sizeof(arena->probe) / sizeof(*probe);
    const unsigned stride = IMAGE_ACCEL_V0_ALIGNMENT / sizeof(*probe);
    s_tested_physical = 0U;
    for (unsigned word = 0; word < words; word += stride) {
        const uint32_t expected = image_accel_v0_psram_pattern(sequence, word);
        if (probe[word] != expected) {
            return -IM_ERR_IO;
        }
        probe[word] = ~expected;
    }
    s_tested_physical = physical;
    return IM_OK;
}
#endif

int main(void)
{
    if (ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_HELLO, on_hello, NULL) != IM_OK ||
        ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_BLEND, on_request, NULL) != IM_OK ||
        ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_BLEND_PROFILE, on_request, NULL) != IM_OK ||
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
        ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_PSRAM_CAPS, on_psram_caps, NULL) != IM_OK ||
        ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_PSRAM_TEST, on_psram_request, NULL) != IM_OK ||
        ipc_msg_register_handler(IMAGE_ACCEL_V0_MSG_PSRAM_MIX, on_psram_request, NULL) != IM_OK ||
#endif
        ipc_init() != IM_OK) {
        return 1;
    }

    for (;;) {
        unsigned long irq_state;
        local_irq_save(irq_state);
        if (s_requested_sequence == 0U) {
            __asm__ volatile("wfi" ::: "memory");
            local_irq_restore(irq_state);
            continue;
        }

        const uint32_t sequence = s_requested_sequence;
        const uint32_t count = s_requested_count;
        const uint32_t profiled = s_requested_profile;
        const uint32_t kernel = s_requested_kernel;
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
        const uint32_t type = s_requested_type;
        const uint32_t physical = s_requested_physical;
#endif
        local_irq_restore(irq_state);

        image_accel_v0_fence();
        image_accel_v0_profile_result_t result = {.result.sequence = sequence};
#if defined(IMAGE_ACCEL_V0_SHARED_PSRAM)
        if (type != IMAGE_ACCEL_V0_MSG_BLEND) {
            result.result.status = run_psram(type, physical, sequence, count);
        } else
#endif
        {
            const uint32_t start = profiled ? worker_cycle_count() : 0U;
            if (kernel == IMAGE_ACCEL_V0_KERNEL_BASELINE) {
                result.result.status = blend_tile_baseline(&s_tile, s_tile.base, count);
            } else {
                result.result.status = blend_tile_packed(&s_tile, s_tile.base, count);
            }
            if (profiled) {
                result.worker_cycles = worker_cycle_count() - start;
            }
        }
        image_accel_v0_fence();

        /* Do not accept the next job before posting this completion. */
        error_code_t status;
        do {
            local_irq_save(irq_state);
            const uint32_t size = profiled ? sizeof(result) : sizeof(result.result);
            status = ipc_msg_reply(IMAGE_ACCEL_V0_MSG_DONE, &result, size);
            if (status != IM_ERR_BUSY) {
                s_requested_sequence = 0U;
            }
            local_irq_restore(irq_state);
        } while (status == IM_ERR_BUSY);
    }
}
