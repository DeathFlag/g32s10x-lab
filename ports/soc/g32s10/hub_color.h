#pragma once
#include "hal_dpu.h"

/* JFIF uses full range luma. Preserve the validated fixed point coefficients. */
static inline error_code_t hub_configure_jfif(void)
{
    static const hal_dpu_csc_config_t s_jfif_full_range_csc = {
        .mult_y  = 0x400U, /* 1.00000 * 1024 */
        .mult_rv = 0x59CU, /* 1.40200 * 1024 */
        .mult_gu = 0x160U, /* 0.34414 * 1024 */
        .mult_gv = 0x2DBU, /* 0.71414 * 1024 */
        .mult_bu = 0x717U, /* 1.77200 * 1024 */
        .sub_y   = 0x00U,  /* full-range black = 0 */
        .sub_uv  = 0x80U,  /* chroma centered on 128 */
    };
    return hal_dpu_config_csc(DPU, &s_jfif_full_range_csc);
}
