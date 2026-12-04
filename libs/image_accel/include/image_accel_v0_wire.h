#ifndef IMAGE_ACCEL_V0_WIRE_H
#define IMAGE_ACCEL_V0_WIRE_H

#include <stdint.h>

#include "image_accel_v0.h"

#define IMAGE_ACCEL_V0_ABI         1U
#define IMAGE_ACCEL_V0_MSG_HELLO   0x49414710U
#define IMAGE_ACCEL_V0_MSG_READY   0x49414711U
#define IMAGE_ACCEL_V0_MSG_BLEND   0x49414712U
#define IMAGE_ACCEL_V0_MSG_DONE    0x49414713U
#define IMAGE_ACCEL_V0_MSG_PSRAM_CAPS 0x49414714U
#define IMAGE_ACCEL_V0_MSG_PSRAM_ACK  0x49414715U
#define IMAGE_ACCEL_V0_MSG_PSRAM_TEST 0x49414716U
#define IMAGE_ACCEL_V0_MSG_PSRAM_MIX  0x49414717U
#define IMAGE_ACCEL_V0_MSG_BLEND_PROFILE 0x49414718U

#define IMAGE_ACCEL_V0_SRAM_START  0x12000000U
#define IMAGE_ACCEL_V0_SRAM_END    0x12010000U
#define IMAGE_ACCEL_V0_ALIGNMENT   64U

typedef struct {
    uint32_t abi;
    uint32_t address;
} image_accel_v0_ready_t;

typedef struct {
    uint32_t sequence;
    uint32_t count;
} image_accel_v0_request_t;

typedef struct {
    uint32_t sequence;
    int32_t status;
} image_accel_v0_result_t;

typedef struct {
    image_accel_v0_request_t request;
    uint32_t kernel;
} image_accel_v0_profile_request_t;

typedef struct {
    image_accel_v0_result_t result;
    uint32_t worker_cycles;
} image_accel_v0_profile_result_t;

/*
 * This allocation lives in V0 SRAM. V1 writes inputs before submitting a
 * request, then V0 replaces base pixels with the result. V1 only reads them
 * after the completion message. The packed ABI is shared by both images.
 */
typedef struct {
    uint16_t base[IMAGE_ACCEL_V0_MAX_PIXELS];
    uint16_t target[IMAGE_ACCEL_V0_MAX_PIXELS];
    uint8_t alpha[IMAGE_ACCEL_V0_MAX_PIXELS];
} image_accel_v0_tile_t;

static inline void image_accel_v0_fence(void)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

#endif
