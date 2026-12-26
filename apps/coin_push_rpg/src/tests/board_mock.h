/* Host-only SDK boundary for the board integration test. The swapchain
 * declarations come from the real repository graphics library. */
#ifndef CPR_BOARD_MOCK_H
#define CPR_BOARD_MOCK_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define IM_OK 0
#define IM_ERR_ALREADY_REGISTERED 1
#define IM_ERR_ALREADY_EXISTS 2
#define IM_SFC_DEVICE_ID_DEFAULT 0
#define IM_LOGI(...) ((void)0)
#define IM_LOGW(...) ((void)0)
#define IM_LOGE(...) ((void)0)
#define OS_priority_low 1
#define DEFINE_MUTEX(name) int name
typedef int error_code_t, fb_handle_t, im_input_handle_t;
typedef void *thread_ptr_t;
typedef struct {
    struct { uint32_t page_size, pages_per_block, block_count; } flash_info;
} im_sfc_nand_t;
int board_sfc_register_devices(void);
int im_sfc_device_start(int);
im_sfc_nand_t *im_sfc_device_nand_get(int);
int im_sfc_nand_is_bad_block(im_sfc_nand_t *, unsigned, bool *);
int im_sfc_nand_read(im_sfc_nand_t *, unsigned, unsigned, unsigned, void *, unsigned, unsigned);
int im_sfc_nand_write(im_sfc_nand_t *, unsigned, unsigned, unsigned, void *, unsigned, unsigned);
int im_sfc_nand_erase(im_sfc_nand_t *, unsigned, unsigned);
void os_mutex_init(int *);
void os_mutex_lock(int *);
void os_mutex_unlock(int *);
void os_msleep(unsigned);
thread_ptr_t os_thread_create(const char *, unsigned, void (*)(void *), void *);
void os_thread_set_priority(thread_ptr_t, int);
typedef struct {
    const char *name, *usage, *help;
    int (*handler)(int, char **, void *);
    void *user_ctx;
} im_shell_command_t;
int im_shell_register_command(const im_shell_command_t *);
int im_shell_printf(const char *, ...) __attribute__((format(printf,1,2)));
#define BOARD_LCD_RST 0
#define BOARD_LCD_PWREN 1
#define LCD_PANEL_LEVEL_HIGH 1
#define FB_PIXEL_FORMAT_RGB565 2
#define BOARD_TOUCH_INPUT_NAME "gt9xx"
typedef struct { int rst, pwr; } lcd_tft050_v30a05t_pin_config_t;
typedef struct {
    struct { int hsync_active, vsync_active; } dsi;
    struct { unsigned refresh_hz, pixclock_hz; } timing;
    int default_fb_format;
} lcd_panel_t;
typedef struct { unsigned width, height; } fb_info_t;
typedef struct {
    unsigned id;
    struct { int x, y; } pos;
    uint64_t timestamp_us;
    bool released;
} im_input_event_t;
uint64_t sys_time_get_us(void);
int board_touch_init(void);
im_input_handle_t *im_input_open(const char *);
int im_input_read(im_input_handle_t *, im_input_event_t *, unsigned);
bool im_touch_event_is_release(const im_input_event_t *);
void lcd_tft050_v30a05t_set_pins(const lcd_tft050_v30a05t_pin_config_t *);
const lcd_panel_t *lcd_tft050_v30a05t_get_panel(void);
int fb_dpu_register(const lcd_panel_t *);
int fb_open(const char *, fb_handle_t **);
int fb_enable(fb_handle_t *);
int fb_get_info(fb_handle_t *, fb_info_t *);
int fb_disable(fb_handle_t *);
int fb_close(fb_handle_t *);
int board_lcd_backlight_set(bool);
#endif
