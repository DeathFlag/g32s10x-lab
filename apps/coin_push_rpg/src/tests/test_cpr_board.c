/* Run the production board units against page-accurate, fault-injected media.
 * Include them here to step the actual worker deterministically without threads. */
#include "check.h"
#include "cpr_scene.h"
#include <limits.h>
#include <time.h>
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
void os_msleep(unsigned n) {
    clock_us += n * 1000;
    process_pending();
    if (n == 3000) { /* deterministic 40 fps sampling window for cmd_fps */
        for (unsigned i = 0; i < 120; ++i)
            CHECK(!cpr_display_present(7000 + i, 2000 + i, 1500, false));
    }
}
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
static void test_legacy(void)
{
    memset(media, 0xff, sizeof media);
    CHECK(!reboot() && state.slot_blocks[0] == 1013 && state.slot_blocks[1] == 1012);
    cpr.p.gold = 9999;
    Record old = {.h = {MAGIC, 1, 598, CPR_SAVE_BYTES, 0, 0}};
    CHECK(cpr_game_save_encode(old.payload, CPR_SAVE_BYTES) == CPR_SAVE_BYTES);
    CHECK(old.payload[4] == 3 && old.payload[5] == 0);
    old.payload[4] = 1; /* Version is outside the game body CRC. */
    CHECK(!cpr_game_save_decode(old.payload, CPR_SAVE_BYTES));
    for (int i = 3; i <= 4; ++i) {
        old.payload[4] = i - 2;
        old.h.seq++;
        old.h.crc = cpr_nand_crc32(old.payload, old.h.length);
        old.h.header_crc = header_crc(&old.h);
        memcpy(media[i], &old, sizeof old);
    }
    restore_game();
    CHECK(!s_boot.loaded && !s_boot.seq && !state.length && !erases && s_boot.gold == 1500);
    cpr.p.gold = 1111;
    CHECK(!cpr_nand_store_save_sync() && state.seq == 1 && !state.active_slot);
    CHECK(reboot() && cpr.p.gold == 1111 && state.seq == 1); /* v1 seq=599 loses */
    CHECK(!cpr_nand_store_save_sync() && state.seq == 2 && state.active_slot == 1);
    CHECK(media[4][0][sizeof(Header)+4] == 3 && media[3][0][sizeof(Header)+4] == 3);
    for (fail_page = 0; fail_page <= 1; ++fail_page) {
        cpr.p.gold = 2222;
        CHECK(cpr_nand_store_save_sync() < 0 && state.seq == 2);
        CHECK(reboot() && state.active_slot == 1 && cpr.p.gold == 1111);
        CHECK(state.slot_blocks[0] == 1013 && state.slot_blocks[1] == 1012);
    }
    fail_page = -1;
    erases = 0;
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
    CHECK(cpr_game_save_encode(raw, sizeof raw) == CPR_SAVE_BYTES);
    CHECK(!cpr_nand_store_save_async() && !erases && pending);
    CHECK(cpr_nand_store_flush(0) != 0);
    cpr.p.gold = 0; /* queued bytes must not reference the live game */
    CHECK(!cpr_nand_store_flush(50) && erases == 1 && state.active_slot == 0 && state.seq == 1);
    CHECK(!memcmp(media[2][0], "CPR1", 4));
    CHECK(!memcmp(media[2][0] + sizeof(Header), raw, PAGE - sizeof(Header)));
    CHECK(!memcmp(media[2][1], raw + PAGE - sizeof(Header), sizeof(raw) + sizeof(Header) - PAGE));
    CHECK(reboot() && cpr_game_save_encode(copy, sizeof copy) == sizeof copy);
    CHECK(!memcmp(raw, copy, sizeof copy) && cpr.table.count == CPR_MAX);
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

static const im_input_event_t gesture[] = {
    {3, {306, 330}, 1, false}, {9, {27, 630}, 2, false},
    {9, {-1, -1}, 3, true}, {3, {306, 552}, 4, false}, {3, {-1, -1}, 5, true}
};
static im_input_event_t events[32];
static unsigned cursor, queued_events;
static int handle;
static lcd_panel_t panel;
enum { PANEL_STRIDE = CPR_PANEL_W + 3 };
_Alignas(64) static uint16_t screen[CPR_PANEL_H * PANEL_STRIDE + 1];
static uint16_t padded[CPR_H * (CPR_W + 1) + 1];
static uint32_t shown, draw_history[CPR_DISPLAY_HISTORY];
static bool fail_present, bad_stride;

uint64_t sys_time_get_us(void) { return ++clock_us; }
int board_touch_init(void) { return 0; }
im_input_handle_t *im_input_open(const char *name) { (void)name; return &handle; }
int im_input_read(im_input_handle_t *h, im_input_event_t *e, unsigned wait)
{
    CHECK(h && !wait);
    if (cursor == queued_events)
        return -1;
    *e = events[cursor++];
    return 0;
}
bool im_touch_event_is_release(const im_input_event_t *e) { return e->released; }
void lcd_tft050_v30a05t_set_pins(const lcd_tft050_v30a05t_pin_config_t *p) { (void)p; }
const lcd_panel_t *lcd_tft050_v30a05t_get_panel(void) { return &panel; }
int fb_dpu_register(const lcd_panel_t *p) { CHECK(p->timing.refresh_hz == 60); return 0; }
int fb_dpu_register_buffers(const lcd_panel_t *p, unsigned n) { CHECK(n == 3); return fb_dpu_register(p); }
int fb_open(const char *name, fb_handle_t **h) { (void)name; *h = &handle; return 0; }
int fb_enable(fb_handle_t *h) { return !h; }
int fb_get_info(fb_handle_t *h, fb_info_t *out) { *out = (fb_info_t){480,854}; return !h; }
int fb_disable(fb_handle_t *h) { return !h; }
int fb_close(fb_handle_t *h) { return !h; }
int board_lcd_backlight_set(bool on) { return !on; }
int graphics565_swapchain_init(fb_handle_t *h, bool triple) { return !h || !triple; }
int graphics565_swapchain_acquire(graphics565_surface_t *s)
{
    *s = (graphics565_surface_t){screen, CPR_PANEL_H * PANEL_STRIDE, CPR_PANEL_W, CPR_PANEL_H,
                                bad_stride ? 479 : PANEL_STRIDE};
    return 0;
}
void graphics565_swapchain_discard(void) {}
int graphics565_swapchain_present(uint32_t us) {
    if (fail_present)
        return -1;
    draw_history[shown++ % CPR_DISPLAY_HISTORY] = us;
    return 0;
}
int graphics565_swapchain_wait_idle(void) { return 0; }
unsigned graphics565_swapchain_measure(graphics565_swapchain_state_t *s, uint32_t first,
                                       uint32_t *draws, uint32_t *pans, unsigned max)
{
    *s = (graphics565_swapchain_state_t){.presented=shown, .submitted=shown, .time_us=clock_us,
                                         .buffers=3, .asynchronous=true};
    unsigned n = shown - first < max ? shown - first : max;
    for (unsigned i = 0; i < n; ++i) {
        draws[i] = draw_history[(shown - n + i) % CPR_DISPLAY_HISTORY];
        pans[i] = 100;
    }
    return n;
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

static void verify_panel(unsigned rot, unsigned pitch)
{
    for (unsigned y = 0; y < 480; ++y)
        for (unsigned x = 0; x < 854; ++x) {
            unsigned px = rot == 90 ? 479 - y : y;
            unsigned py = rot == 90 ? x : 853 - x;
            CHECK(screen[py * pitch + px] == s_land_fb[y * CPR_LAND_STRIDE + x]);
        }
    for (unsigned y = 0; y < 854; ++y)
        for (unsigned x = 480; x < pitch; ++x)
            CHECK(screen[y * pitch + x] == 0xa5a5);
    CHECK(screen[854 * pitch] == 0xa5a5);
}

static void test_rotation(void)
{
    CHECK(CPR_PANEL_W == 480 && CPR_PANEL_H == 854 && cpr_display_rotation() == 90);
    CHECK(!((uintptr_t)s_land_fb & 63) && sizeof s_land_fb == 864 * 480 * 2);
    bad_stride = true;
    CHECK(!cpr_display_acquire(NULL));
    bad_stride = false;
    char *toggle[] = {"cpr", "rotate"}, *invalid[] = {"cpr", "rotate", "180"};
    CHECK(cpr_shell_handler(3, invalid, NULL) && cpr_display_rotation() == 90);
    for (unsigned i = 0; i < CPR_LAND_STRIDE * CPR_H; ++i)
        s_land_fb[i] = (uint16_t)(i ^ (i >> 16) * 307);
    static const int samples[][6] = {
        /* raw x,y, logical x,y at 90, logical x,y at 270 */
        {0,0,     0,479,   853,0}, {479,0,   0,0,     853,479},
        {0,853,   853,479, 0,0},   {479,853, 853,0,   0,479},
        {240,427, 427,239, 426,240}, {239,426, 426,240, 427,239},
        {INT_MIN,INT_MAX, 853,479, 0,0}, {521,-1, 0,0, 853,479}
    };
    enum { N = sizeof samples / sizeof samples[0] };
    for (int dir = 0; dir < 2; ++dir) {
        unsigned rot = dir ? 270 : 90;
        CHECK(cpr_display_rotation() == rot);
        for (unsigned pitch = 480; pitch <= PANEL_STRIDE; ++pitch) {
            memset(screen, 0xa5, sizeof screen);
            cpr_display_blit(screen, pitch, s_land_fb);
            verify_panel(rot, pitch);
        }
        cursor = 0;
        events[0] = (im_input_event_t){16,{0,0},1,false};
        events[1] = (im_input_event_t){1,{-1,-1},2,true}; /* orphan UP */
        for (unsigned i = 0; i < N; ++i) {
            events[2+i] = (im_input_event_t){i*2+1,{samples[i][0],samples[i][1]},3+i,false};
            events[2+2*N-1-i] = (im_input_event_t){i*2+1,{-1,-1},22-i,true};
        }
        queued_events = 2 + 2*N;
        cpr_touch_ev_t ev[2*N];
        CHECK(cpr_display_poll_touch(ev, N) == N);
        CHECK(cpr_display_poll_touch(ev+N, N) == N);
        for (int i = 0; i < N; ++i) {
            cpr_touch_ev_t a = ev[i], b = ev[2*N-1-i];
            CHECK(a.id == i*2+1 && a.event == DOWN && a.timestamp_us == (unsigned)i+3);
            CHECK(a.x == samples[i][2+dir*2] && a.y == samples[i][3+dir*2]);
            CHECK(b.id == a.id && b.event == UP && b.x == a.x && b.y == a.y);
        }
        CHECK(!cpr_shell_handler(2, toggle, NULL));
    }
    CHECK(cpr_display_rotation() == 90 && cpr_display_touch_events_seen() == 4*N);
    char *set[] = {"cpr", "rotate", "270"};
    CHECK(!cpr_shell_handler(3, set, NULL) && cpr_display_rotation() == 270);
    set[2] = "90";
    CHECK(!cpr_shell_handler(3, set, NULL) && cpr_display_rotation() == 90);
    CHECK(cmd_shot(false) != 0);
    fail_present = true;
    CHECK(render_frame(100) && !shown && cmd_shot(true) != 0);
    fail_present = false;
    for (unsigned i = 0; i < CPR_DISPLAY_HISTORY + 7; ++i)
        CHECK(!cpr_display_present(i, i + 123, 1500, (i & 1) != 0));
    cpr_display_state_t snap;
    cpr_samples_t timing;
    shown -= 2; /* presenter still owns two frames beyond the completed window */
    CHECK(cpr_display_measure(&snap, 0, &timing) == CPR_DISPLAY_HISTORY);
    CHECK(timing.jp_frames == CPR_DISPLAY_HISTORY / 2);
    for (unsigned i = 0; i < CPR_DISPLAY_HISTORY; ++i) {
        CHECK(timing.rot[i] == shown-CPR_DISPLAY_HISTORY+i+123);
        CHECK(timing.logic[i] == 1500 && timing.work[i] == timing.draw[i]+timing.rot[i]+1500);
    }
    shown += 2;
}

static void test_frame_budget(void)
{
    uint32_t phase = 0;
    unsigned ticks = 0;
    for (int i = 0; i < 1000; ++i)
        ticks += frame_ticks(&phase, 1000);
    CHECK(ticks == 60 && phase == 0);
    phase = 950000;
    CHECK(frame_ticks(&phase, 35000) == 2 && phase == 50000);
    CHECK(frame_ticks(&phase, 0) == 0 && phase == 50000);
    CHECK(frame_ticks(&phase, 3000000) == 2 && phase == 50000);

    cpr_game_init(2107);
    cpr_mode(ARCADE, 0);
    cpr_render_cached(s_land_fb);
    ++cpr.m.lanes[0];
    ++cpr.m.arcade_spins;
    unsigned mask = HUD_BOTTOM | HUD_REWARDS | HUD_STATUS | HUD_FUNDS | HUD_TICKET;
    // The open bed has no reward boxes or adventure controls.
    CHECK((cpr_render_cached(s_land_fb) & mask) == (HUD_TICKET | HUD_STATUS));
    ++cpr.m.bank;
    CHECK((cpr_render_cached(s_land_fb) & (HUD_MAG | mask)) == HUD_MAG);
    cpr_game_key('v');
    CHECK((cpr_render_cached(s_land_fb) & mask) == HUD_FUNDS);
    ++cpr.m.pools[1];
    CHECK((cpr_render_cached(s_land_fb) & HUD_PARTY) == (HUD_CARD0 << 1));
    cpr.frame += 6;
    CHECK((cpr_render_cached(s_land_fb) & HUD_PARTY) == (HUD_CARD0 | (HUD_CARD0 << 1)));
    cpr.table.rail = 60;
    CHECK(cpr_render_cached(s_land_fb) & HUD_BAG);
}

static void test_left_hud(void)
{
    cpr_game_init(2107);
    cpr.p.talent[ROSTER] = PARTY - 3;
    for (int i = 0; i < PARTY; ++i)
        cpr.p.team[i] = i;
    CHECK(cpr_in_team(4) == 4);
    unsigned mask = HUD_PARTY | HUD_TICKET;
    cpr_render_cached(s_land_fb);
    CHECK(!(cpr_render_cached(s_land_fb) & mask));
    for (int i = 0; i < PARTY; ++i) {
        ++cpr.p.hero[i].pay;
        unsigned card = HUD_CARD0 << i;
        CHECK((cpr_render_cached(s_land_fb) & mask) == card);
        for (int y = 0; y < CPR_H; y += TILE) {
            int top = PARTY_Y + CARD_H * i;
            int end = top + CARD_H;
            CHECK((cpr_tiles.row[y / TILE] & 1) == (y < end && y + TILE > top));
        }
    }
    ++cpr.m.issued;
    CHECK((cpr_render_cached(s_land_fb) & mask) == HUD_TICKET);
    CHECK(!(cpr_tiles.row[368/TILE] & 1) && (cpr_tiles.row[384/TILE] & 1));
    cpr.ui.pulse[4] = 18;
    CHECK((cpr_render_cached(s_land_fb) & mask) == (HUD_CARD0 << 4));
    cpr_game_render(screen, CPR_W);
    for (int y = 0; y < CPR_H; ++y)
        for (int x = 0; x < CPR_W; ++x) {
            if (screen[y*CPR_W+x] != s_land_fb[y*CPR_LAND_STRIDE+x])
                fprintf(stderr, "card pixel %d,%d expected %04x got %04x\n", x, y,
                        screen[y*CPR_W+x], s_land_fb[y*CPR_LAND_STRIDE+x]);
            CHECK(screen[y*CPR_W+x] == s_land_fb[y*CPR_LAND_STRIDE+x]);
        }
}

static void test_page_reuse(void)
{
    /* Render a complete reference stream first, then replay with retained
     * HUD regions and three independently ageing panel pages. */
    enum { STEPS = 248 };
    int initial_bakes = cpr_bakes;
    static uint32_t expected[STEPS];
    _Alignas(64) static uint16_t pages[3][480 * 854];
    int reused = 0, narrow = 0;
    for (int pass = 0; pass < 2; ++pass) {
        cpr_game_init(2107);
        cpr.m.automatic = 1;
        Coin saved_coin = {0};
        for (int i = 0; i < STEPS; ++i) {
            if (i == 131 || i == 139)
                D.coins[0] = saved_coin;
            if (i == 15 || i == 23)
                cpr_game_key('1');
            if (i == 40 || i == 44)
                cpr_game_key('p');
            if (i == 52)
                cpr_pay(24, 55);
            if (i == 65 || i == 66) {
                cpr.p.cleared = 25;
                cpr_mode(ADVENTURE, i - 61); /* cross 4 -> 5 mid-window */
            }
            if (i == 84)
                cpr_mode(ARCADE, 0);
            if (i == 93)
                force_jp();
            if (i == 120)
                cpr_game_key('w');
            if (i == 148)
                cpr_mode(ADVENTURE, 0);
            if (i == 164)
                cpr.m.muted ^= 1;
            if (i == 181)
                cpr_mode(ARCADE, 0);
            if (i == 185 || i == 215)
                cpr_game_key('v');
            if (i == 211 || i == 213)
                cpr_game_key('5');
            if (i == 217)
                cpr.m.automatic = 1;
            cpr_game_tick();
            /* Deliberately project a high stack into the retained tower
             * bands. On the next frame both color and Z must be restored. */
            if (i == 130 || i == 138) {
                Coin *coin = &D.coins[0];
                saved_coin = *coin;
                Vec p = anchor(i == 130 ? 142 : 720, 186, 357);
                coin->x = p.x;
                coin->y = p.y;
                coin->z = p.z;
                Screen pixel = screen_at(p);
                CHECK(pixel.y >= 180 && pixel.y <= 190 &&
                      (i == 130 ? pixel.x < MACHINE_LEFT : pixel.x >= MACHINE_RIGHT));
            }
            unsigned rot = (i / 47) % 2 ? 270 : 90;
            CHECK(!cpr_display_set_rotation(rot));
            if (!pass) {
                cpr_game_render(screen, CPR_W);
                expected[i] = cpr_nand_crc32((const uint8_t *)screen, CPR_W*CPR_H*2);
                continue;
            }
            unsigned change = cpr_render_cached(s_land_fb);
            reused += change != HUD_ALL;
            if (i == 130 || i == 131 || i == 138 || i == 139)
                CHECK(change & HUD_SIDES);
            if (!(change & HUD_SIDES)) {
                CHECK(cpr.p.mode == ARCADE);
                ++narrow;
            }
            uint16_t *page = pages[i%3];
            cpr_display_update(page, 480, s_land_fb, change);
            for (unsigned y = 0; y < 480; ++y)
                for (unsigned x = 0; x < 854; ++x) {
                    unsigned px = rot == 90 ? 479-y : y, py = rot == 90 ? x : 853-x;
                    screen[y*854+x] = page[py*480+px];
                }
            if (expected[i] != cpr_nand_crc32((const uint8_t *)screen, CPR_W*CPR_H*2)) {
                fprintf(stderr, "HUD mismatch at frame %d mask=%u\n", i, change);
                exit(1);
            }
        }
    }
    CHECK(reused > STEPS/2 && narrow > 40 && !cpr_errors);
    // Per pass: cave, arcade, forest, arcade, close, wide. Pass two
    // starts in arcade and must also replace that cache with forest.
    CHECK(cpr_bakes == initial_bakes + 13);
    cpr_display_discard();
    CHECK(!cpr_display_set_rotation(90));
}

static void test_shields(void)
{
    cpr_game_init(2107);
    for (int i = 0; i < PARTY; ++i) {
        cpr.p.team[i] = i;
        cpr.p.hero[i].hp = 50;
        cpr.p.hero[i].shield = 25;
    }
    cpr_game_render(screen, CPR_W);
    CHECK(cpr_batches == 1 && !cpr_errors);
    cpr_game_render(padded + 1, CPR_W + 1);
    for (int y = 0; y < CPR_H; ++y)
        CHECK(!memcmp(padded + 1 + y * (CPR_W+1), screen + y * CPR_W, CPR_W*2));
    for (int i = 0; i < PARTY; ++i)
        cpr.p.hero[i].shield = 0;
    cpr_game_render(padded, CPR_W);
    int changed = 0;
    for (int y = 37; y < 430; ++y)
        for (int x = 132; x < 280; ++x)
            changed += screen[y * CPR_W + x] != padded[y * CPR_W + x];
    CHECK(changed > 1000 && !cpr_errors);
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
    cpr_prepare_scenes(s_land_fb);
    CHECK(cpr_bakes == 1 && !cpr_errors);
    s_app_ready = 1;
    test_rotation();
    cursor = 0;
    queued_events = 5;
    memcpy(events, gesture, sizeof gesture);
    cpr_touch_ev_t ev[5];
    CHECK(cpr_display_poll_touch(ev, 4) == 4);
    CHECK(cpr_display_poll_touch(ev + 4, 1) == 1);
    CHECK(ev[0].event == DOWN && ev[1].event == DOWN && ev[2].event == UP);
    CHECK(ev[2].x == 630 && ev[2].y == 452);
    CHECK(ev[3].event == MOVE && ev[4].event == UP && ev[4].x == 552 && ev[4].y == 173);
    for (int i = 0; i < 4; ++i)
        touch_event(ev[i].id, ev[i].event, ev[i].x, ev[i].y);
    CHECK(cpr.ui.held && cpr.m.aim > 300 && cpr.m.quake && cpr.p.gold == 1499);
    touch_event(ev[4].id, ev[4].event, ev[4].x, ev[4].y);
    CHECK(!cpr.ui.held && !cpr.ui.drag);
    touch_event(0, DOWN, 786, 15);
    touch_event(0, DOWN, 228, 307);
    CHECK(cpr.p.hero[0].star == 2 && s_urgent);
    autosave(s_last_save + 1000000);
    CHECK(process_pending() && !s_dirty);
    touch_event(0, DOWN, 786, 15);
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
    char *bad[] = {"cpr", "mode", "garbage"};
    CHECK(cpr_shell_handler(3, bad, NULL) != 0 && !s_game_lock);
    char *demo[] = {"cpr", "demo", "1"};
    CHECK(!cpr_shell_handler(3, demo, NULL) && s_demo);
    unsigned count = cpr.table.count;
    while (cpr.m.trigger_lock > 1)
        tick();
    tick();
    CHECK((unsigned)cpr.table.count > count && !cpr.m.automatic);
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
    CHECK(wire);
    cpr_game_init(2107);
    s_demo = false;
    print_ready();
    CHECK(!cmd_identity());
    CHECK(!cmd_fps(3000));
    for (int scene = 0; scene < 3; ++scene) {
        unsigned rot = scene == 1 ? 270 : 90;
        CHECK(!cpr_display_set_rotation(rot));
        if (scene == 1)
            cpr_mode(ARCADE, 0);
        if (scene == 2)
            force_jp();
        for (int i = 0; i < 15; ++i)
            tick();
        memset(screen, 0xa5, sizeof screen);
        CHECK(!render_frame(1500) && cpr_triangles + 12 * cpr_instances > 1800 &&
              cpr_instances >= 130 && !cpr_errors);
        verify_panel(rot, PANEL_STRIDE);
        if (!scene) {
            static Game saved;
            saved = cpr;
            static uint16_t prior[CPR_LAND_STRIDE * CPR_H];
            memcpy(prior, s_land_fb, sizeof s_land_fb);
            uint32_t n = shown;
            CHECK(!cmd_bench(60) && shown == n && !memcmp(&saved, &cpr, sizeof cpr));
            CHECK(!memcmp(prior, s_land_fb, sizeof s_land_fb));
        }
        CHECK(!cmd_shot(false));
        for (unsigned i = 0; i < 427*240; ++i)
            CHECK(s_shot_buf[i] == s_land_fb[(i/427)*2*CPR_LAND_STRIDE + (i%427)*2]);
        CHECK(!cmd_shot(true));
        for (unsigned y = 0; y < CPR_H; ++y)
            CHECK(!memcmp(s_shot_buf+y*854, s_land_fb+y*CPR_LAND_STRIDE, 854*2));
    }
    char *pause[] = {"cpr","key","p"};
    CHECK(!cpr_shell_handler(3, pause, NULL) && cpr.ui.paused);
    CHECK(!cmd_save("flush") && !cmd_save("sync"));
    unsigned first = state.seq, active = state.active_slot, crc = state.crc;
    CHECK(!cmd_save("sync") && state.seq == first+1 && state.active_slot != active && state.crc == crc);
    int final_gold = cpr.p.gold, final_stage = cpr.p.stage;
    restore_game();
    CHECK(s_boot.loaded && s_boot.seq == first+1 && s_boot.crc == crc && s_boot.mode == ARCADE);
    CHECK(s_boot.gold == final_gold && s_boot.stage == final_stage);
    print_ready();
    CHECK(!cmd_identity());
    fclose(wire);
    wire = NULL;
}

static void test_die_atlas(void)
{
    /* Populate more keys than the board atlas, including clipped cells,
     * negative depth offsets and overlapping contact shadows. The odd
     * reference stride selects scalar edges even in the AIE executable. */
    for (int mode = 0; mode < 3; ++mode) {
        cpr_game_init(2107);
        if (mode)
            cpr_mode(ARCADE, 0);
        if (mode == 2)
            M.view = 24;
        D.count = 0;
        for (int i = 0; i < CPR_MAX; ++i) {
            int x = (i * 137) % 361, y = 38 + 36 * (1 + i % 9);
            CHECK(cpr_add(&D, mode ? GOLD : i % 3, 1, x, y, i % 4 * 11));
        }
        for (int j = 0; j < 6; ++j) {
            for (int i = 0; i < CPR_MAX; ++i) {
                Coin *a = D.coins + i;
                a->tilt = (i / 9 + j * 13) % 46;
                if (i % 31 == 0)
                    a->tilt = 68;
                a->spin = (i + j) * 21;
            }
            cpr_game_render(padded + 1, CPR_W + 1);
            CHECK(cpr_instances == CPR_MAX && !cpr_errors);
            cpr_render_cached(s_land_fb);
            CHECK(!cpr_die_triangles && cpr_instances == CPR_MAX);
            for (int y = 0; y < CPR_H; ++y)
                CHECK(!memcmp(padded + 1 + y * (CPR_W + 1),
                              s_land_fb + y * CPR_LAND_STRIDE, CPR_W * 2));
        }
    }
}

/* Replay moving shadows, both hinge extremes, glass contacts and spouts
 * without a full redraw between cached frames (which resets retention). */
static void test_moving_machine(void)
{
    enum { FRAMES = 30 };
    static uint16_t expected[FRAMES][CPR_W * CPR_H];
    for (int arcade = 0; arcade <= 1; ++arcade) {
        for (int pass = 0; pass < 2; ++pass) {
            cpr_game_init(9081);
            if (arcade)
                cpr_mode(ARCADE, 0);
            cpr_reward(arcade ? JACKPOT : RAIN);
            int hits = 0, airborne = 0;
            for (int i = 0; i < FRAMES; ++i) {
                if (i == 0)
                    cpr_game_touch(DOWN, 564, 140);
                if (i == 11)
                    cpr_game_touch(MOVE, 290, 140);
                if (i == 25)
                    cpr_game_touch(UP, 290, 140);
                cpr_game_tick();
                hits |= D.blade_hits;
                for (int j = 0; j < D.count; ++j)
                    if (D.coins[j].state == STATE_FALLING && D.coins[j].bonus)
                        airborne |= D.coins[j].vx > 0 ? 1 : 2;
                if (!pass) {
                    cpr_game_render(expected[i], CPR_W);
                    continue;
                }
                unsigned hud = cpr_render_cached(s_land_fb);
                CHECK(!cpr_errors && (!i || hud != HUD_ALL));
                for (int y = 0; y < CPR_H; ++y)
                    CHECK(!memcmp(expected[i] + y * CPR_W,
                                  s_land_fb + y * CPR_LAND_STRIDE, CPR_W * 2));
            }
            CHECK(hits && airborne == 3);
        }
    }
    printf("moving machine: 2 x 30 consecutive cached frames match full RGB565 redraw\n");
}

/* Run the real two-tick path, including a late waterfall and lip spill,
 * instead of timing a frozen board. Record references before replay so
 * full rendering cannot invalidate the retained framebuffer mid-test. */
static void live_benchmark(void)
{
    enum { FRAMES = 120, INTERVAL = 8, TILES = CPR_BANDS * (CPR_LAND_STRIDE / TILE) };
    static uint16_t expected[FRAMES / INTERVAL][CPR_H * CPR_W];
    _Alignas(64) static uint16_t pages[3][480 * 854];
    static const char *names[] = {"normal", "cruise", "sim", "jp_burst", "boss+wheel+JP"};
    for (int scene = 0; scene < 5; ++scene) {
        cpr_game_init(2107);
        if (scene == 2 || scene == 3)
            cpr_mode(ARCADE, 0);
        if (scene == 3) {
            M.pools[3] = 15000;
            force_jp();
        }
        if (scene == 4) {
            P.cleared = 25;
            P.talent[ROSTER] = 3;
            for (int i = 0; i < PARTY; ++i) {
                P.team[i] = i;
                P.hero[i].star = 1;
                P.hero[i].hp = P.hero[i].shield = 50;
            }
            cpr_mode(CHALLENGE, 3);
            force_jp();
        }
        M.automatic = scene != 0;
        int warm = scene == 3 ? 625 : scene == 1 ? 730 : scene == 2 ? 160 : 0;
        for (int i = 0; i < warm; ++i)
            cpr_game_tick();
        if (scene >= 3)
            while (D.count < CPR_MAX) {
                int k = D.count;
                CHECK(cpr_add(&D, GOLD, 1, 30 + (k % 11) * 30, 160 + k % 7 * 25, 50 + k % 70));
            }
        static Game start;
        start = cpr;
        for (int i = 0; i < FRAMES; ++i) {
            cpr_game_tick();
            cpr_game_tick();
            if (i % INTERVAL == 0)
                cpr_game_render(expected[i / INTERVAL], CPR_W);
        }
        static Game finish;
        finish = cpr;
        cpr = start;
        cpr_display_discard();
        cpr_render_cached(s_land_fb);
        int count = 0, instances = 0, tris = 0, baked = 0, tiles = 0, full = 0, peak = 0;
        clock_t logic = 0, draw = 0, rot = 0;
        for (int i = 0; i < FRAMES; ++i) {
            unsigned angle = i < FRAMES / 2 ? 90 : 270;
            CHECK(!cpr_display_set_rotation(angle));
            uint16_t *page = pages[i % 3];
            clock_t a = clock();
            cpr_game_tick();
            cpr_game_tick();
            clock_t b = clock();
            unsigned hud = cpr_render_cached(s_land_fb);
            clock_t c = clock();
            cpr_display_update(page, CPR_H, s_land_fb, hud);
            rot += clock() - c;
            draw += c - b;
            logic += b - a;
            count += D.count;
            instances += cpr_instances;
            tris += cpr_triangles;
            baked += cpr_die_triangles;
            if (peak < cpr_triangles)
                peak = cpr_triangles;
            if (hud == HUD_ALL) {
                tiles += TILES;
                ++full;
            } else {
                for (int j = 0; j < CPR_BANDS; ++j)
                    tiles += __builtin_popcountll(cpr_tiles.row[j]);
            }
            if (scene == 3) {
                int deck = 0;
                for (int j = 0; j < D.count; ++j)
                    deck += D.coins[j].state != STATE_DROPPING && D.coins[j].z <= 120;
                CHECK(cpr_instances >= deck);
            }
            if (i % INTERVAL)
                continue;
            const uint16_t *ref = expected[i / INTERVAL];
            for (int y = 0; y < CPR_H; ++y)
                for (int x = 0; x < CPR_W; ++x) {
                    int panel = angle == 90 ? x * CPR_H + CPR_H - 1 - y : (CPR_W - 1 - x) * CPR_H + y;
                    uint16_t pixel = ref[y * CPR_W + x];
                    if (s_land_fb[y * CPR_LAND_STRIDE + x] != pixel || page[panel] != pixel) {
                        fprintf(stderr, "%s frame %d at %d,%d: ref=%04x cached=%04x panel=%04x mask=%x\n",
                                names[scene], i, x, y, pixel, s_land_fb[y*CPR_LAND_STRIDE+x], page[panel], hud);
                        exit(1);
                    }
                }
        }
        CHECK(!memcmp(&cpr, &finish, sizeof cpr) && !cpr_errors);
        CHECK(full < FRAMES / 10 && tiles < FRAMES * TILES * 3 / 4);
        if (scene == 3)
            CHECK(instances * 10 > count * 9 && tris + baked < FRAMES * 1800);
        double us = 1e6 / (FRAMES * CLOCKS_PER_SEC);
        printf("host %s (%d start): 2 ticks %.0f us, cached draw %.0f us, rotate %.0f us, "
               "instances %.1f%%, mean live/bake tris %d/%d, peak live %d, dirty %.1f%%\n",
               names[scene], start.table.count, logic * us, draw * us, rot * us,
               100. * instances / count, tris / FRAMES, baked / FRAMES, peak,
               100. * tiles / (FRAMES * TILES));
    }
    cpr_display_discard();
    CHECK(!cpr_display_set_rotation(90));
}

int main(void)
{
    test_legacy();
    test_storage();
    test_board();
    test_frame_budget();
    test_left_hud();
    test_shields();
    test_page_reuse();
    test_die_atlas();
    test_moving_machine();
    live_benchmark();
    printf("cpr_board PASS: %u assertions, v1/v2 rejection, v3 A/B power cuts, GT911 90/270, stride, RLE\n", checks);
    return 0;
}
