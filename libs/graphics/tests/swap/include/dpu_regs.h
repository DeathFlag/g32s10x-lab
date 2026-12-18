#ifndef MOCK_DPU_REGS_H
#define MOCK_DPU_REGS_H

#include <stdint.h>

typedef struct {
    uint8_t reserved[0x3100];
    uint32_t layer_site;
    uint32_t status;
} dpu_regs_t;

dpu_regs_t *mock_dpu_regs(void);
#define DPU (mock_dpu_regs())
#define DPU_STATUS_WORKING_MASK 1U

#endif
