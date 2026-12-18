#ifndef SWAP_MOCK_H
#define SWAP_MOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "fb.h"

typedef enum {
    MOCK_DPU_NORMAL,
    MOCK_DPU_FROZEN,
    MOCK_DPU_WRONG_PLANE,
    MOCK_DPU_STOPPED,
} mock_dpu_mode_t;

enum { MOCK_MAX_PAN_CALLS = 4096 };

typedef struct {
    uint32_t slot;
    int rc;
} mock_pan_call_t;

void mock_reset(void);
fb_handle_t *mock_handle(void);
extern bool mock_thread_fail;
extern bool mock_pause_presenter;
void mock_pause_presenter_thread(bool paused);

void mock_config_fb(uint16_t *mem, uint32_t frames, uint32_t width, uint32_t height,
                    uint32_t stride_px);
void mock_set_enabled(bool enabled);
void mock_set_source_memory(bool memory);
void mock_set_format_rgb565(bool rgb565);
void mock_set_contiguous_phys(bool contiguous);

void mock_set_frozen(bool frozen);
void mock_set_auto_frames(bool automatic);
void mock_advance_frames(uint32_t count);
void mock_set_frame_error(bool error);
void mock_set_dpu(mock_dpu_mode_t mode);

/* Fail every pan call whose 1-based sequence number equals at_call with rc. */
void mock_fail_call(unsigned at_call, int rc);
int mock_pan_call_count(void);
const mock_pan_call_t *mock_pan_call(unsigned index);
uint64_t mock_frames(void);

#endif
