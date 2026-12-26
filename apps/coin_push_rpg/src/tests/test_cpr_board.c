/* Run the production board units against page-accurate, fault-injected media.
 * Include them here to step the actual worker deterministically without threads. */
#include "check.h"
#include <stdarg.h>
#include "../../cpr_nand_store.c"
#include "../../cpr_display.c"
#define main cpr_board_main
#include "../../main.c"
#undef main

static im_sfc_nand_t chip = {{2048, 64, 1024}};
static uint8_t media[5][64][2048];
static unsigned bad_mask, erases;
static int fail_page = -1;
static bool corrupt_readback, worker_fail, interleave;
static uint64_t clock_us;
static FILE *wire;

void os_mutex_init(int *m) { *m = 0; }
void os_mutex_lock(int *m) { CHECK(!*m); *m = 1; }
void os_mutex_unlock(int *m) { CHECK(*m); *m = 0; }
void os_msleep(unsigned n) { clock_us += n * 1000; process_pending(); }
thread_ptr_t os_thread_create(const char *name, unsigned stack, void (*fn)(void *), void *ctx)
{
    (void)name; (void)stack; (void)fn; (void)ctx;
    return worker_fail ? NULL : &chip;
}
void os_thread_set_priority(thread_ptr_t t, int p) { CHECK(t && p == OS_priority_low); }
size_t xPortGetFreeHeapSize(void) { return 123456; }
int board_sfc_register_devices(void) { return 0; }
int im_sfc_device_start(int id) { return id; }
im_sfc_nand_t *im_sfc_device_nand_get(int id) { return id ? NULL : &chip; }

static unsigned index_of(im_sfc_nand_t *dev, unsigned b)
{
    if (dev != &chip || b < 1009 || b > 1013 || lock)
        abort();
    return b - 1009;
}
int im_sfc_nand_is_bad_block(im_sfc_nand_t *dev, unsigned b, bool *bad)
{
    *bad = (bad_mask >> index_of(dev, b)) & 1;
    return 0;
}
int im_sfc_nand_erase(im_sfc_nand_t *dev, unsigned b, unsigned flags)
{
    unsigned i = index_of(dev, b);
    CHECK(!(bad_mask & (1u << i)) && !flags);
    CHECK(b != state.slot_blocks[state.active_slot]);
    memset(media[i], 0xff, sizeof(media[i]));
    ++erases;
    return 0;
}
int im_sfc_nand_write(im_sfc_nand_t *dev, unsigned b, unsigned p, unsigned col,
                      void *src, unsigned size, unsigned flags)
{
    unsigned i = index_of(dev, b);
    CHECK(!flags && !col && p < 2 && size == 2048 && !((uintptr_t)src & 63));
    CHECK(erased(media[i][p], size));
    if (interleave) {
        interleave = false;
        cpr.p.gold = 666;
        CHECK(!cpr_nand_store_save_async());
        cpr.p.gold = 777;
        CHECK(!cpr_nand_store_save_async());
    }
    if ((int)p == fail_page) {
        memcpy(media[i][p], src, 123);
        return -1;
    }
    memcpy(media[i][p], src, size);
    if (p == 1 && corrupt_readback)
        media[i][p][6] ^= 1;
    return 0;
}
int im_sfc_nand_read(im_sfc_nand_t *dev, unsigned b, unsigned p, unsigned col,
                     void *dst, unsigned size, unsigned flags)
{
    unsigned i = index_of(dev, b);
    if (flags || col || p >= 64 || size != 2048 || ((uintptr_t)dst & 63))
        abort();
    memcpy(dst, media[i][p], size);
    return 0;
}

static bool reboot(void)
{
    cpr_game_init(0);
    CHECK(!cpr_nand_store_init());
    return cpr_nand_store_load();
}
static void test_storage(void)
{
    uint8_t raw[CPR_SAVE_BYTES], copy[CPR_SAVE_BYTES];
    memset(media, 0xff, sizeof media);
    bad_mask = 1u << 4;
    media[3][20][6] = 0x11; /* foreign, despite erased header */
    CHECK(!reboot());
    CHECK(state.slot_blocks[0] == 1011 && state.slot_blocks[1] == 1010);
    CHECK(!erases && !state.length && cpr.p.gold == 1500);
    CHECK(cpr_nand_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926);
    cpr.p.gold = 12345;
    cpr.p.gems = 321;
    cpr_mode(TOWER, 0);
    while (cpr.table.count < CPR_MAX)
        cpr_add(&cpr.table, STAR, 10, 88, 210, 65);
    CHECK(cpr_game_save_encode(raw, sizeof raw) == 3228);
    CHECK(!cpr_nand_store_save_async() && !erases && pending);
    CHECK(cpr_nand_store_flush(0) != 0);
    cpr.p.gold = 0; /* queued bytes must not reference the live game */
    CHECK(!cpr_nand_store_flush(50) && erases == 1 && state.active_slot == 0 && state.seq == 1);
    CHECK(!memcmp(media[2][0], "CPR1", 4));
    CHECK(!memcmp(media[2][0] + sizeof(Header), raw, PAGE - sizeof(Header)));
    CHECK(!memcmp(media[2][1], raw + PAGE - sizeof(Header), sizeof(raw) + sizeof(Header) - PAGE));
    CHECK(reboot() && cpr_game_save_encode(copy, sizeof copy) == sizeof copy);
    CHECK(!memcmp(raw, copy, sizeof copy) && cpr.table.count == 220);
    cpr.p.gold = 23456;
    CHECK(!cpr_nand_store_save_sync() && state.active_slot == 1 && state.seq == 2);
    CHECK(reboot() && cpr.p.gold == 23456);
    media[1][0][8] ^= 1; /* header sequence corrupt */
    CHECK(reboot() && cpr.p.gold == 12345);
    media[1][0][8] ^= 1;
    media[1][1][777] ^= 1; /* second page corrupt */
    CHECK(reboot() && cpr.p.gold == 12345);
    media[2][0][50] ^= 1;
    CHECK(!reboot() && cpr.p.gold == 1500 && !state.length);
    CHECK(!cpr_nand_store_save_sync());
    for (fail_page = 0; fail_page <= 1; ++fail_page) {
        cpr.p.gold = 42;
        CHECK(cpr_nand_store_save_sync() != 0 && state.seq == 1);
        CHECK(reboot() && cpr.p.gold == 1500);
    }
    fail_page = -1;
    corrupt_readback = true;
    cpr.p.gold = 111;
    CHECK(cpr_nand_store_save_sync() != 0 && state.seq == 1);
    corrupt_readback = false;
    CHECK(reboot() && cpr.p.gold == 1500);
    interleave = true;
    CHECK(!cpr_nand_store_save_async() && process_pending() && pending);
    CHECK(state.seq == 2 && process_pending() && state.seq == 3);
    CHECK(reboot() && cpr.p.gold == 777);
    /* Recovered preferred block must not hide later valid generations. */
    bad_mask = 0;
    CHECK(reboot() && cpr.p.gold == 777);
    state.seq = UINT32_MAX - 1;
    CHECK(!cpr_nand_store_save_sync() && state.seq == UINT32_MAX);
    cpr.p.gold = 987;
    CHECK(!cpr_nand_store_save_sync() && !state.seq);
    CHECK(reboot() && cpr.p.gold == 987 && !state.seq);
    CHECK(!cpr_nand_store_reset_sync());
    CHECK(!reboot() && !state.length && state.seq == 2 && cpr.p.gold == 1500);
    CHECK(media[3][20][6] == 0x11);
    unsigned target = state.active_slot ^ 1u;
    unsigned retired = state.slot_blocks[target];
    bad_mask = 1u << (retired - 1009);
    cpr.p.gold = 9001;
    CHECK(!cpr_nand_store_save_sync() && state.active_slot == target);
    CHECK(state.slot_blocks[target] != retired);
    CHECK(reboot() && cpr.p.gold == 9001);
    bad_mask = 31 ^ (1u << (state.slot_blocks[state.active_slot] - 1009));
    CHECK(cpr_nand_store_init() < 0 && cpr_nand_store_load() && cpr.p.gold == 9001);
    CHECK(cpr_nand_store_save_sync() < 0);
    bad_mask = 31;
    CHECK(cpr_nand_store_init() < 0 && cpr_nand_store_save_async() < 0);
    chip.flash_info.pages_per_block = 128;
    CHECK(cpr_nand_store_init() < 0);
    chip.flash_info.pages_per_block = 64;
    bad_mask = 0;
    worker_fail = true;
    CHECK(cpr_nand_store_init() < 0 && cpr_nand_store_save_sync() < 0);
    worker_fail = false;
}

static im_input_event_t events[] = {
    {3, {306, 330}, 1, false}, {9, {27, 630}, 2, false},
    {9, {-1, -1}, 3, true}, {3, {306, 552}, 4, false}, {3, {-1, -1}, 5, true}
};
static unsigned cursor;
static int handle;
static lcd_panel_t panel;
_Alignas(16) static uint16_t screen[CPR_H * CPR_W];
static uint16_t padded[CPR_H * (CPR_W + 1) + 1];

uint64_t sys_time_get_us(void) { return ++clock_us; }
int board_touch_init(void) { return 0; }
im_input_handle_t *im_input_open(const char *name) { (void)name; return &handle; }
int im_input_read(im_input_handle_t *h, im_input_event_t *e, unsigned wait)
{
    CHECK(h && !wait);
    if (cursor == 5)
        return -1;
    *e = events[cursor++];
    return 0;
}
bool im_touch_event_is_release(const im_input_event_t *e) { return e->released; }
void lcd_tft050_v30a05t_set_pins(const lcd_tft050_v30a05t_pin_config_t *p) { (void)p; }
const lcd_panel_t *lcd_tft050_v30a05t_get_panel(void) { return &panel; }
int fb_dpu_register(const lcd_panel_t *p) { CHECK(p->timing.refresh_hz == 60); return 0; }
int fb_dpu_register_buffers(const lcd_panel_t *p, unsigned n) { CHECK(n == 2); return fb_dpu_register(p); }
int fb_open(const char *name, fb_handle_t **h) { (void)name; *h = &handle; return 0; }
int fb_enable(fb_handle_t *h) { return !h; }
int fb_get_info(fb_handle_t *h, fb_info_t *out) { *out = (fb_info_t){480,854}; return !h; }
int fb_disable(fb_handle_t *h) { return !h; }
int fb_close(fb_handle_t *h) { return !h; }
int board_lcd_backlight_set(bool on) { return !on; }
int graphics565_swapchain_init(fb_handle_t *h, bool triple) { return !h || triple; }
int graphics565_swapchain_acquire(graphics565_surface_t *s)
{
    *s = (graphics565_surface_t){screen, CPR_W * CPR_H, CPR_W, CPR_H, CPR_W};
    return 0;
}
void graphics565_swapchain_discard(void) {}
int graphics565_swapchain_present(uint32_t us) { return !us; }
int graphics565_swapchain_wait_idle(void) { return 0; }
uint32_t graphics565_swapchain_stride(void) { return CPR_W; }
unsigned graphics565_swapchain_measure(graphics565_swapchain_state_t *s, uint32_t first,
                                       uint32_t *draws, uint32_t *pans, unsigned max)
{
    (void)first; (void)draws; (void)pans; (void)max;
    *s = (graphics565_swapchain_state_t){0};
    return 0;
}
int graphics565_swapchain_copy_front(const graphics565_surface_t *s, uint32_t step)
{
    // The fixture presents a portrait surface to the existing RLE protocol.
    // M4-B owns the physical swapchain and touch mapping.
    CHECK(CPR_W == CPR_DISP_H && CPR_H == CPR_DISP_W);
    for (unsigned y = 0; y < s->height; ++y)
        for (unsigned x = 0; x < s->width; ++x)
            s->pixels[y * s->stride + x] = screen[(CPR_H - 1 - x * step) * CPR_W + y * step];
    return 0;
}
int im_shell_register_command(const im_shell_command_t *cmd) { return !cmd; }
int im_shell_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = wire ? vfprintf(wire, fmt, ap) : 0;
    va_end(ap);
    return rc;
}

static void test_board(void)
{
    memset(media, 0xff, sizeof media);
    uint32_t samples[] = {0, 4000, 4001, 8001, 12001, 16667, 16668};
    unsigned bins[5];
    cpr_display_histogram(samples, 7, bins);
    CHECK(bins[0] == 2 && bins[1] == 1 && bins[2] == 1 && bins[3] == 2 && bins[4] == 1);
    CHECK(!cpr_display_init() && cpr_display_touch_ready());
    restore_game();
    cpr_touch_ev_t ev[5];
    CHECK(cpr_display_poll_touch(ev, 4) == 4);
    CHECK(cpr_display_poll_touch(ev + 4, 1) == 1);
    CHECK(ev[0].event == DOWN && ev[1].event == DOWN && ev[2].event == UP);
    CHECK(ev[2].x == 27 && ev[2].y == 630);
    CHECK(ev[3].event == MOVE && ev[4].event == UP && ev[4].x == 306 && ev[4].y == 552);
    for (int i = 0; i < 4; ++i)
        touch_event(ev[i].id, ev[i].event, ev[i].y, CPR_H - 1 - ev[i].x);
    CHECK(cpr.ui.held && cpr.m.aim > 300 && cpr.m.quake && cpr.p.gold == 1499);
    touch_event(ev[4].id, ev[4].event, ev[4].y, CPR_H - 1 - ev[4].x);
    CHECK(!cpr.ui.held && !cpr.ui.drag);
    touch_event(0, DOWN, 410, 15);
    touch_event(0, DOWN, 228, 307);
    CHECK(cpr.p.hero[0].star == 2 && s_urgent);
    autosave(s_last_save + 1000000);
    CHECK(process_pending() && !s_dirty);
    touch_event(0, DOWN, 410, 15);
    CHECK(s_urgent);
    checkpoint();
    tick();
    autosave(s_last_save + 14999999);
    CHECK(!pending);
    autosave(s_last_save + 15000000);
    CHECK(process_pending());
    unsigned gold = cpr.p.gold;
    restore_game();
    CHECK(s_boot.loaded && (unsigned)s_boot.gold == gold && s_boot.crc == state.crc);
    cpr.b.wave = 2;
    cpr.b.rest = 0;
    memset(cpr.b.hp, 0, sizeof cpr.b.hp);
    tick();
    CHECK(s_urgent && cpr.p.cleared == 1);
    s_app_ready = 1;
    char *bad[] = {"cpr", "mode", "garbage"};
    CHECK(cpr_shell_handler(3, bad, NULL) != 0 && !s_game_lock);
    char *demo[] = {"cpr", "demo", "1"};
    CHECK(!cpr_shell_handler(3, demo, NULL) && s_demo);
    unsigned count = cpr.table.count;
    tick();
    CHECK((unsigned)cpr.table.count > count && !cpr.m.automatic);
    static Game saved;
    saved = cpr;
    CHECK(!cmd_bench(10) && !memcmp(&saved, &cpr, sizeof cpr));
    force_jp();
    CHECK(cpr.ui.shock && cpr.m.wheel);
    for (int k = 0; k < 3; ++k) {
        cpr.ui.paused = k == 2;
        cpr.ui.slide = k == 1 ? 390 : 0;
        cpr.ui.tab = k == 1;
        memset(padded, 0xa5, sizeof padded);
        cpr_game_render(screen, CPR_W);
        cpr_game_render(padded + 1, CPR_W + 1);
        CHECK(padded[0] == 0xa5a5);
        for (int y = 0; y < CPR_H; ++y) {
            uint16_t *p = padded + 1 + y * (CPR_W + 1);
            if (p[CPR_W] != 0xa5a5 || memcmp(p, screen + y * CPR_W, CPR_W * 2))
                abort();
        }
    }
#ifdef _MSC_VER
    CHECK(!fopen_s(&wire, "frames.txt", "wb"));
#else
    wire = fopen("frames.txt", "wb");
#endif
    CHECK(wire && !cmd_shot(false) && !cmd_shot(true));
    cpr.ui.paused = 0;
    cpr_game_render(screen, CPR_W);
    CHECK(!cmd_shot(false));
    fclose(wire);
    wire = NULL;
}

int main(void)
{
    test_storage();
    test_board();
    printf("cpr_board PASS: %u assertions, A/B power cuts, full restore, GT9xx, stride, RLE\n", checks);
    return 0;
}
