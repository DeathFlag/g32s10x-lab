#include "mock.h"

#include "dpu_regs.h"
#include "im_error.h"
#include "im_mmio.h"
#include "im_time.h"
#include "os/os.h"

#include <stddef.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

bool mock_thread_fail;
bool mock_pause_presenter;
_Thread_local bool mock_presenter_thread;

typedef struct {
    fb_handle_t *handle;
    uint16_t *mem;
    uint32_t frames, count;
    uint32_t width, height, stride_px, bpl, bpf;
    bool enabled, source_memory, rgb565, contiguous;
    bool frozen, auto_frames, frame_error;
    mock_dpu_mode_t dpu_mode;
    uint32_t active_slot;
    uint32_t tick;
    unsigned fail_at;
    int fail_rc;
} mock_state_t;

static mock_state_t m;
static dpu_regs_t dpu;
static mock_pan_call_t calls[MOCK_MAX_PAN_CALLS];
static int call_count;
static uint64_t frame_count;

static uint64_t now_raw_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (uint64_t)(now.QuadPart * 1000000ULL / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
#endif
}

static void raw_sleep(unsigned ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { (time_t)(ms / 1000U), (long)(ms % 1000U) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

void os_msleep(unsigned ms)
{
    while (mock_pause_presenter && mock_presenter_thread)
        raw_sleep(1U);
    raw_sleep(ms);
}

void mock_pause_presenter_thread(bool paused)
{
    mock_pause_presenter = paused;
}

uint64_t sys_time_get_us(void)
{
    return now_raw_us();
}

uintptr_t im_mmio_virt_to_phys(const void *address)
{
    const uintptr_t base = (uintptr_t)m.mem;
    const uintptr_t offset = (uintptr_t)address - base;
    if (m.contiguous)
        return 0x80000000U + offset;
    /* Break the last-byte mapping so the contiguous-plane proof is rejected. */
    return 0x80000000U + offset + ((offset & 1U) ? 0x100000U : 0U);
}

fb_handle_t *mock_handle(void)
{
    return (fb_handle_t *)&m;
}

void mock_reset(void)
{
    memset(&m, 0, sizeof(m));
    memset(&dpu, 0, sizeof(dpu));
    memset(calls, 0, sizeof(calls));
    memset(&frame_count, 0, sizeof(frame_count));
    call_count = 0;
    mock_thread_fail = false;
    m.handle = mock_handle();
    m.enabled = true;
    m.source_memory = true;
    m.rgb565 = true;
    m.contiguous = true;
    m.auto_frames = false;
}

void mock_config_fb(uint16_t *mem, uint32_t frames, uint32_t width, uint32_t height,
                    uint32_t stride_px)
{
    m.mem = mem;
    m.frames = frames;
    m.width = width;
    m.height = height;
    m.stride_px = stride_px;
    m.bpl = stride_px * 2U;
    m.bpf = m.bpl * height;
    frame_count = 0;
}

void mock_set_enabled(bool enabled) { m.enabled = enabled; }
void mock_set_source_memory(bool memory) { m.source_memory = memory; }
void mock_set_format_rgb565(bool rgb565) { m.rgb565 = rgb565; }
void mock_set_contiguous_phys(bool contiguous) { m.contiguous = contiguous; }
void mock_set_frozen(bool frozen) { m.frozen = frozen; }
void mock_set_auto_frames(bool automatic) { m.auto_frames = automatic; }

void mock_advance_frames(uint32_t count)
{
    frame_count += count;
}

void mock_set_frame_error(bool error) { m.frame_error = error; }
void mock_set_dpu(mock_dpu_mode_t mode) { m.dpu_mode = mode; }

void mock_fail_call(unsigned at_call, int rc)
{
    m.fail_at = at_call;
    m.fail_rc = rc;
}

int mock_pan_call_count(void) { return call_count; }

const mock_pan_call_t *mock_pan_call(unsigned index)
{
    return index < (unsigned)call_count ? &calls[index] : NULL;
}

uint64_t mock_frames(void) { return frame_count; }

int fb_disable(fb_handle_t *handle) { return handle==mock_handle() ? 0 : -1; }

int fb_is_enabled(fb_handle_t *handle, bool *enabled)
{
    if (handle != mock_handle() || !enabled)
        return IM_ERR_FAILED;
    *enabled = m.enabled;
    return IM_OK;
}

int fb_get_input_source(fb_handle_t *handle, fb_layer_source_t *source)
{
    if (handle != mock_handle() || !source)
        return IM_ERR_FAILED;
    *source = m.source_memory ? FB_LAYER_SOURCE_MEMORY : FB_LAYER_SOURCE_OTHER;
    return IM_OK;
}

int fb_get_info(fb_handle_t *handle, fb_info_t *info)
{
    if (handle != mock_handle() || !info)
        return IM_ERR_FAILED;
    *info = (fb_info_t){
        .fb_mem = m.mem,
        .frame_count = m.frames,
        .format = m.rgb565 ? FB_PIXEL_FORMAT_RGB565 : FB_PIXEL_FORMAT_OTHER,
        .width = m.width,
        .height = m.height,
        .bytes_per_line = m.bpl,
        .bytes_per_frame = m.bpf,
    };
    return IM_OK;
}

static int record_call(uint32_t slot)
{
    const int seq = call_count + 1;
    int rc = IM_OK;
    if (m.fail_at && (unsigned)seq == m.fail_at)
        rc = m.fail_rc;
    if (call_count < MOCK_MAX_PAN_CALLS) {
        calls[call_count].slot = slot;
        calls[call_count].rc = rc;
    }
    call_count++;
    if (rc == IM_OK) {
        m.active_slot = slot;
        frame_count += m.auto_frames && !m.frozen;
    }
    return rc;
}

int fb_pan_display(fb_handle_t *handle, uint32_t slot)
{
    if (handle != mock_handle() || slot >= m.frames)
        return IM_ERR_FAILED;
    return record_call(slot);
}

int fb_get_frame_end_count(fb_handle_t *handle, uint64_t *frames)
{
    if (handle != mock_handle() || !frames || m.frame_error)
        return IM_ERR_FAILED;
    if (m.auto_frames && !m.frozen)
        frame_count++;
    *frames = frame_count;
    return IM_OK;
}

dpu_regs_t *mock_dpu_regs(void)
{
    m.tick++;
    const uintptr_t base = 0x80000000U + (uintptr_t)m.active_slot * m.bpf;
    const uint32_t raster = m.bpf ? m.bpf : 1U;
    switch (m.dpu_mode) {
    case MOCK_DPU_NORMAL:
        dpu.status = DPU_STATUS_WORKING_MASK;
        dpu.layer_site = (uint32_t)(base + ((m.tick * 16U) % raster));
        break;
    case MOCK_DPU_FROZEN:
        dpu.status = DPU_STATUS_WORKING_MASK;
        dpu.layer_site = (uint32_t)(base + (raster > 32U ? 16U : 0U));
        break;
    case MOCK_DPU_WRONG_PLANE:
        dpu.status = DPU_STATUS_WORKING_MASK;
        dpu.layer_site = (uint32_t)(0x80000000U + (uintptr_t)m.frames * m.bpf + 0x2000U);
        break;
    case MOCK_DPU_STOPPED:
        dpu.status = 0U;
        dpu.layer_site = (uint32_t)base;
        break;
    }
    return &dpu;
}
