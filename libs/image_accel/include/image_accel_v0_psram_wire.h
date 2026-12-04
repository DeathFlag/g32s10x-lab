#ifndef IMAGE_ACCEL_V0_PSRAM_WIRE_H
#define IMAGE_ACCEL_V0_PSRAM_WIRE_H

#include "image_accel_v0_wire.h"
#include "ll_v0.h"

#define IMAGE_ACCEL_V0_PSRAM_ABI      1U

#define IMAGE_ACCEL_V0_PSRAM_BYTES 32768U
#define IMAGE_ACCEL_V0_PSRAM_LIMIT 0x02000000U
#define IMAGE_ACCEL_V0_PSRAM_SLOT  1U

typedef union {
    struct {
        image_accel_v0_tile_t inputs;
        uint16_t out[IMAGE_ACCEL_V0_MAX_PIXELS];
    } mix;
    uint32_t probe[IMAGE_ACCEL_V0_PSRAM_BYTES / sizeof(uint32_t)];
} image_accel_v0_psram_wire_t;

typedef struct {
    uint32_t sequence;
    uint32_t physical;
    uint32_t count;
} image_accel_v0_psram_request_t;

_Static_assert(sizeof(image_accel_v0_psram_wire_t) == IMAGE_ACCEL_V0_PSRAM_BYTES,
               "PSRAM arena must match the PMA window");

static inline int image_accel_v0_psram_address_valid(uintptr_t physical)
{
    return physical >= IMAGE_ACCEL_V0_PSRAM_BYTES &&
           physical <= IMAGE_ACCEL_V0_PSRAM_LIMIT - IMAGE_ACCEL_V0_PSRAM_BYTES &&
           physical % IMAGE_ACCEL_V0_PSRAM_BYTES == 0U;
}

static inline int image_accel_v0_psram_pma_matches(uintptr_t physical)
{
    const v0_regs_t *regs = V0_CCU;
    /* The SDK's LL encode/query API is V1-only. Both cores can read back
     * the CCU registers. Match the SDK NAPOT encoding and RW, non-exec. */
    const uint32_t address = (uint32_t)((physical >> 2U) |
                                       ((IMAGE_ACCEL_V0_PSRAM_BYTES - 1U) >> 3U));
    const uint32_t config = V0_PMA_CFG_A_MASK | V0_PMA_CFG_R_MASK | V0_PMA_CFG_W_MASK;
    return regs->pma_addr[IMAGE_ACCEL_V0_PSRAM_SLOT] == address &&
           regs->pma_cfg[IMAGE_ACCEL_V0_PSRAM_SLOT] == config;
}

static inline uint32_t image_accel_v0_psram_pattern(uint32_t sequence, unsigned word)
{
    return sequence ^ (0x9e3779b9U * (word + 1U));
}

#endif
