#pragma once
#include "ll_dpu.h"

static inline uint32_t hub_scan_status(void)
{
    return ll_dpu_get_status(DPU);
}
