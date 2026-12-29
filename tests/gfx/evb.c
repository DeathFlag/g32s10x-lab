/* Compile both EVB owners and the shared restart path with the SDK's actual fb.h. Keep the presenter,
 * producer and scan-count call sites in the test, replacing only devices. */
#include "fb.h"
#include "sandbox_board.h"
#include "os/os.h"
#include <assert.h>
#include <stdio.h>

#define IM_LOGI(...) ((void)0)
#define IM_LOGE(...) ((void)0)
#define BOARD_TOUCH_INPUT_NAME "test"
#define BOARD_LCD_RST 0
#define BOARD_LCD_PWREN 1
#define LCD_PANEL_LEVEL_HIGH 1
typedef struct { int rst, pwr; } lcd_tft050_v30a05t_pin_config_t;
typedef struct {
    int default_fb_format;
    struct { int hsync_active, vsync_active; } dsi;
    struct { unsigned refresh_hz, pixclock_hz; } timing;
} lcd_panel_t;
static const lcd_panel_t panel_stub;
static inline int lcd_tft050_v30a05t_set_pins(const void *p) { return !p; }
static inline const lcd_panel_t *lcd_tft050_v30a05t_get_panel(void) { return &panel_stub; }
static inline int fb_dpu_register(const lcd_panel_t *p) { return !p; }
typedef void im_input_handle_t;
typedef struct { struct { int x,y; } pos; uint64_t timestamp_us; } im_input_event_t;
extern void driver_console_write(const char *);
extern void driver_console_write_buffer(const uint8_t *, size_t);
extern int board_touch_init(void);
extern void *im_input_open(const char *);
extern int im_input_read(void *, void *, unsigned);
extern bool im_touch_event_is_release(const void *);

static bool enabled, light, fail_query;
enum { FAIL_BEFORE = 1, FAIL_CLEANUP };
static unsigned disables, queries, pans, last_slot, lights;
static int fail_enable, fail_disable, fail_pan, fail_on, fail_off, fail_count;
static uint16_t pages_mem[2][SANDBOX_HEIGHT][SANDBOX_WIDTH];
static struct fb_handle { int id; } device;
static int board_lcd_backlight_set(bool state)
{
    if (state) ++lights;
    if (state ? fail_on : fail_off) return -1;
    light = state;
    return 0;
}
error_code_t fb_open(const char *name, fb_handle_t **p)
{
    assert(name && !enabled);
    *p = &device;
    return IM_OK;
}
error_code_t fb_close(fb_handle_t *p) { assert(p == &device); return IM_OK; }
error_code_t fb_get_info(fb_handle_t *p, fb_info_t *info)
{
    assert(p == &device);
    *info = (fb_info_t){.fb_mem = pages_mem, .frame_count = 2,
        .width = SANDBOX_WIDTH, .height = SANDBOX_HEIGHT, .format = FB_PIXEL_FORMAT_RGB565,
        .bytes_per_line = sizeof pages_mem[0][0], .bytes_per_frame = sizeof pages_mem[0]};
    return IM_OK;
}
error_code_t fb_enable(fb_handle_t *p)
{
    assert(p == &device && !enabled);
    if (fail_enable) return IM_ERR_BUSY;
    enabled = true;
    return IM_OK;
}
error_code_t fb_disable(fb_handle_t *p)
{
    assert(p == &device);
    ++disables;
    if (fail_disable == FAIL_BEFORE) return IM_ERR_BUSY;
    enabled = false;
    return fail_disable == FAIL_CLEANUP ? IM_ERR_BUSY : IM_OK;
}
error_code_t fb_is_enabled(fb_handle_t *p, bool *v)
{
    assert(p == &device);
    ++queries;
    if (fail_query) {
        *v = true; /* An error must invalidate even a plausible output. */
        return IM_ERR_BUSY;
    }
    *v = enabled;
    return IM_OK;
}
error_code_t fb_get_input_source(fb_handle_t *p, fb_layer_source_t *v)
{
    assert(p == &device);
    *v = FB_LAYER_SOURCE_MEMORY;
    return IM_OK;
}
error_code_t fb_get_frame_end_count(fb_handle_t *p, uint64_t *n)
{
    assert(p == &device && !((uintptr_t)n & 7));
    static uint64_t scan = UINT64_C(0x20000002a);
    *n = scan;
#ifndef LAB_EVB_DIRECT
    ++scan;
#endif
    return fail_count ? IM_ERR_BUSY : IM_OK;
}
error_code_t fb_pan_display(fb_handle_t *p, uint32_t slot)
{
    assert(p == &device && enabled && slot < 2);
    if (fail_pan) return IM_ERR_BUSY;
    ++pans;
    last_slot = slot;
    return IM_OK;
}

#ifdef LAB_TEST_PANEL
static struct { unsigned pwr_up, mode_cfg, vid_hline_time, phy_status, int_st0, int_st1; } dsi;
#define MIPI_DSI (&dsi)
#define DSI_PWR_UP_SHUTDOWNZ_MASK 1
#define DSI_VID_HLINE_TIME_MASK 0xffff
int board_touch_init(void) { assert(enabled); return IM_OK; }
void *im_input_open(const char *name) { assert(name); return &device; }
static int im_input_close(void *p) { assert(p == &device); return IM_OK; }
static void board_touch_deinit(void) {}
void sys_time_delay_ms(uint32_t ms) { assert(ms == 180); }
#include "panel.c"
#else
#include "evb_display.c"
#ifndef LAB_EVB_DIRECT
#include "sandbox_board.c"
#endif
#endif

#ifndef LAB_EVB_DIRECT
#include "dpu_regs.h"
bool mock_thread_fail;
_Thread_local bool mock_presenter_thread;
void os_msleep(unsigned ms) { (void)ms; }
uint64_t sys_time_get_us(void) { static uint64_t t; return ++t; }
uintptr_t im_mmio_virt_to_phys(const void *p) { (void)p; return 0; }
dpu_regs_t *mock_dpu_regs(void) { static dpu_regs_t regs; return &regs; }
static void check_parked(void)
{
    gfx_swapchain_t *c = gfx_panel_chain();
    gfx_surface_t s;
    unsigned before = pans;
    assert(gfx_panel_suspended() && c->pipeline.failed);
    assert(gfx_swapchain_acquire(c, &s) < 0 && gfx_swapchain_present(c, 0, NULL) < 0);
    assert(pans == before);
#ifdef LAB_TEST_PANEL
    assert(!touch);
#else
    assert(parked && !evb_chain_active() && !sandbox_board_back(NULL,NULL,NULL));
    assert(sandbox_board_present(0) < 0);
#endif
}

static void reopen(void)
{
    gfx_swapchain_t *c = gfx_panel_chain();
    bool recovering = gfx_panel_suspended();
    unsigned before = pans, on = lights, presented = c->pipeline.presented;
#ifdef LAB_TEST_PANEL
    assert(!lab_display_restart() && touch);
#else
    assert(!sandbox_board_open() && !sandbox_board_open());
    assert(!parked && evb_chain_active());
#endif
    assert(enabled && light && !gfx_panel_suspended() && !c->pipeline.failed);
    if (recovering) {
        assert(pans == before + 1 && last_slot == 0 && c->pipeline.front == 0);
        assert(lights == on + 1);
    }
    before = pans;
#ifdef LAB_TEST_PANEL
    gfx_surface_t s;
    assert(!gfx_swapchain_acquire(c, &s) && !lab_display_present(17));
#else
    assert(sandbox_board_back(NULL,NULL,NULL) && !sandbox_board_present(17));
#endif
    assert(pans == before + 1 && last_slot == (unsigned)c->pipeline.front);
    assert(c->pipeline.presented == presented + 1);
    if (recovering) assert(last_slot == 1);
}
#endif
int main(void)
{
#ifdef LAB_EVB_DIRECT
    gfx_geometry_t g;
    assert(!evb_direct_scans());
    assert(!evb_direct_start(&g,SANDBOX_WIDTH,SANDBOX_HEIGHT));
    assert(evb_direct_scans() == 42);
    fail_count = 1;
    assert(!evb_direct_scans());
    fail_count = 0;
    assert(evb_direct_scans() == 42);
    puts("PASS SDK uint64 count > 2^32, error after write and retry");
#elif defined(LAB_TEST_PANEL)
    assert(!lab_display_init(false) && touch);
    fail_disable = FAIL_BEFORE;
    assert(lab_display_restart() == IM_ERR_BUSY && enabled && light && touch);
    assert(!gfx_panel_suspended());
    fail_disable = FAIL_CLEANUP;
    assert(lab_display_restart() == IM_ERR_BUSY && !enabled && !light);
    check_parked();
    fail_disable = 0;
    fail_query = true;
    assert(lab_display_restart() != 0);
    check_parked();
    fail_query = false;
    fail_enable = 1;
    assert(lab_display_restart() != 0);
    check_parked();
    fail_enable = 0;
    reopen();
    fail_disable = FAIL_BEFORE;
    fail_query = true;
    assert(lab_display_restart() == IM_ERR_BUSY && enabled);
    check_parked();
    fail_query = false;
    fail_disable = 0;
    fail_pan = 1;
    assert(lab_display_restart() != 0 && !enabled);
    check_parked();
    fail_pan = 0;
    fail_on = 1;
    fail_disable = FAIL_CLEANUP;
    assert(lab_display_restart() != 0 && !enabled);
    check_parked();
    fail_on = fail_disable = 0;
    reopen();
    puts("PASS shared restart, touch, disable/query, enable, pan, light rollback and present");
#else
    fail_enable = 1;
    assert(sandbox_board_open() < 0);
    fail_enable = 0; fail_on = 1;
    assert(sandbox_board_open() < 0);
    fail_on = 0;
    reopen();
    assert(sandbox_board_back(NULL,NULL,NULL));
    unsigned before = disables;
    sandbox_board_close();
    assert(disables == before && evb_chain_active() && light && enabled);
    gfx_swapchain_discard(gfx_panel_chain());
    fail_disable = FAIL_BEFORE;
    before = queries;
    assert(evb_chain_stop() == IM_ERR_BUSY && enabled && evb_chain_active());
    assert(queries == before + 1 && !gfx_panel_suspended());
    reopen();
    for (int mode = FAIL_BEFORE; mode <= FAIL_CLEANUP; ++mode) {
        fail_disable = mode;
        fail_query = true;
        assert(evb_chain_stop() == IM_ERR_BUSY && enabled == (mode == FAIL_BEFORE));
        check_parked();
        assert(sandbox_board_open() < 0);
        check_parked();
        fail_query = false;
        fail_disable = 0;
        reopen();
    }
    fail_disable = FAIL_CLEANUP;
    sandbox_board_close();
    assert(!enabled && light);
    check_parked();
    fail_disable = 0;
    reopen();
    puts("PASS SDK cleanup after disabled, unknown state on/off, front reset and present");
    fail_disable = 0; fail_off = 1;
    sandbox_board_close();
    assert(parked && light && !enabled);
    check_parked();
    reopen();
    sandbox_board_close();
    fail_off = 0;
    sandbox_board_close();
    assert(!light && parked && !enabled);
    fail_enable = 1;
    assert(sandbox_board_open() < 0);
    check_parked();
    fail_enable = 0; fail_pan = 1;
    assert(sandbox_board_open() < 0 && !enabled);
    check_parked();
    fail_disable = 1;
    assert(sandbox_board_open() < 0 && enabled);
    check_parked();
    fail_pan = fail_disable = 0;
    reopen();
    sandbox_board_close();
    fail_on = 1;
    assert(sandbox_board_open() < 0 && parked);
    check_parked();
    fail_disable = FAIL_CLEANUP;
    assert(sandbox_board_open() < 0 && !enabled);
    check_parked();
    fail_disable = FAIL_BEFORE;
    assert(sandbox_board_open() < 0 && !parked && enabled && !light);
    assert(!evb_chain_active() && !sandbox_board_back(NULL,NULL,NULL));
    assert(sandbox_board_present(0) < 0);
    fail_query = true;
    assert(sandbox_board_open() < 0 && enabled);
    check_parked();
    fail_query = false;
    fail_on = fail_disable = 0;
    reopen();
    sandbox_board_close();
    assert(!enabled && !light);
    puts("PASS stop/start lease, light on/off, disable, enable, resume and rollback retries");
#endif
}
