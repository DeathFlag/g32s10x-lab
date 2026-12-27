/* Coin Push RPG — G32S107 EVB FreeRTOS entry point & shell diagnostics. */
#include "cpr_display.h"
#include "cpr_draw.h"
#include "cpr_nand_store.h"

#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef CPR_BOARD_IDENTITY
#define CPR_BOARD_IDENTITY "dev"
#endif
#ifndef CPR_BOARD_VERSION
#define CPR_BOARD_VERSION "1.0.0"
#endif

static DEFINE_MUTEX(s_game_lock);
static unsigned s_shell_want_lock;
static unsigned s_app_ready;
static uint32_t s_draw_errors;
static bool s_presented_land;
_Alignas(64) static uint16_t s_land_fb[CPR_LAND_STRIDE * CPR_H];
/* The shell also borrows this as a bench canvas so discarded frames never
 * replace the last displayed game image. */
_Alignas(64) static uint16_t s_shot_buf[CPR_LAND_STRIDE * CPR_H];

static void shell_lock_game(void)
{
    __atomic_fetch_add(&s_shell_want_lock, 1U, __ATOMIC_RELEASE);
    os_mutex_lock(&s_game_lock);
}

static void shell_unlock_game(void)
{
    os_mutex_unlock(&s_game_lock);
    __atomic_fetch_sub(&s_shell_want_lock, 1U, __ATOMIC_RELEASE);
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

extern size_t xPortGetFreeHeapSize(void);

static bool s_demo, s_nand_ok, s_dirty, s_urgent;
static unsigned s_demo_shots;
static int s_owner = -1;
static uint64_t s_last_save;
static struct {
    bool loaded;
    uint32_t seq, crc, frame;
    int gold, gems, stage, mode, coins;
} s_boot;

static void checkpoint(void)
{
    s_dirty = s_urgent = false;
    s_last_save = cpr_now_us();
}

static void autosave(uint64_t now)
{
    if (!s_nand_ok || !s_dirty || now - s_last_save < (s_urgent ? 1000000U : 15000000U))
        return;
    int rc = cpr_nand_store_save_async();
    if (!rc)
        checkpoint();
    else {
        s_last_save = now;
        IM_LOGW("CPR snapshot failed rc=%d", rc);
    }
}

/* Only the coin-drop contact owns aim/hold. A second finger can still tap
 * a skill without its MOVE/UP cancelling the first finger's burst. */
static void touch_event(int id, int event, int x, int y)
{
    if (event != DOWN) {
        if (id == s_owner) {
            cpr_game_touch(event, x, y);
            if (event == UP)
                s_owner = -1;
        }
        return;
    }
    int tab = cpr.ui.tab;
    Profile before = cpr.p;
    bool drop = cpr_drop_zone(x, y);
    if (drop && s_owner >= 0 && id != s_owner)
        return;
    cpr_game_touch(DOWN, x, y);
    if (!cpr.ui.held)
        s_owner = -1;
    else if (drop)
        s_owner = id;
    s_dirty = true;
    /* Covers recruitment, forging, upgrades, equipment, research and closing a drawer. */
    if (tab && (!cpr.ui.tab || memcmp(&before, &cpr.p, sizeof(before))))
        s_urgent = true;
}

static void tick(void)
{
    if (cpr.ui.paused)
        return;
    int automatic = cpr.m.automatic;
    int rest = cpr.b.rest;
    if (s_demo)
        cpr.m.automatic = 1;
    cpr_game_tick();
    if (s_demo && (cpr.ui.sound & S_DROP))
        ++s_demo_shots;
    cpr.m.automatic = automatic; /* debug cruise must not unlock a player talent */
    cpr.ui.sound = 0;
    s_dirty = true;
    if (!rest && cpr.b.rest && !cpr_enemy_count() &&
        (cpr.p.mode != ADVENTURE || cpr.b.wave == 0))
        s_urgent = true;
}

static void force_jp(void)
{
    cpr.ui.paused = cpr.ui.tab = cpr.ui.slide = 0;
    cpr.m.wheel = 0;
    cpr.m.spinning = cpr.m.line_time = cpr.m.payout_queue = cpr.m.display_time = cpr.m.stack = 0;
    cpr_reward(JACKPOT);
    if (cpr.p.mode != ARCADE)
        cpr_reward(WHEEL);
}

static void restore_game(void)
{
    static uint8_t encoded[CPR_SAVE_BYTES];
    s_nand_ok = cpr_nand_store_init() == 0;
    cpr_game_init((uint32_t)cpr_now_us());
    s_boot.loaded = cpr_nand_store_load();
    cpr_nand_store_info_t ni;
    cpr_nand_store_info(&ni);
    if (!s_nand_ok)
        IM_LOGW("CPR NAND unavailable rc=%d", ni.last_error);
    s_boot.seq = ni.seq;
    /* Re-encode the decoded game before the first tick. This independent
     * checksum is stable even when live coins move before the first command. */
    if (cpr_game_save_encode(encoded, sizeof(encoded)) == sizeof(encoded))
        s_boot.crc = cpr_nand_crc32(encoded, sizeof(encoded));
    s_boot.frame = cpr.frame;
    s_boot.gold = cpr.p.gold;
    s_boot.gems = cpr.p.gems;
    s_boot.stage = cpr.p.stage;
    s_boot.mode = cpr.p.mode;
    s_boot.coins = cpr.table.count;
    checkpoint();
}

static int render_frame(uint32_t logic_us)
{
    s_presented_land = false;
    int errors = cpr_errors;
    uint64_t a = cpr_now_us();
    unsigned hud = cpr_render_cached(s_land_fb);
    uint64_t b = cpr_now_us();
    /* Render while the previous page is scanning. Neither acquisition
     * nor present waits are charged to draw/rotation/logic. */
    uint32_t stride;
    uint16_t *dst = cpr_display_acquire(&stride);
    if (!dst || errors != cpr_errors) {
        cpr_display_discard();
        return -1;
    }
    uint64_t c = cpr_now_us();
    cpr_display_update(dst, stride, s_land_fb, hud);
    int rc = cpr_display_present((uint32_t)(b - a), (uint32_t)(cpr_now_us() - c),
                                 logic_us, cpr.ui.shock != 0);
    s_presented_land = !rc;
    return rc;
}

static void print_ready(void)
{
    im_shell_printf("CPR ready version=%s hash=%s width=%u height=%u panel=%ux%u rot=%u lcd_hz=%u "
                    "touch=%u nand=%u save_loaded=%u gold=%d stage=%d\n",
                    CPR_BOARD_VERSION, CPR_BOARD_IDENTITY, (unsigned)CPR_W, (unsigned)CPR_H,
                    CPR_PANEL_W, CPR_PANEL_H, cpr_display_rotation(), CPR_TARGET_LCD_HZ,
                    (unsigned)cpr_display_touch_ready(), (unsigned)s_nand_ok,
                    (unsigned)s_boot.loaded, s_boot.gold, s_boot.stage);
}

/* Preserve the fractional 60 Hz phase. Drop only excess whole ticks after
 * a stall, so a late frame cannot trigger a third solve or grow a backlog. */
static unsigned frame_ticks(uint32_t *phase, uint64_t dt)
{
    uint32_t scaled = *phase + (uint32_t)(dt > 50000U ? 50000U : dt) * 60U;
    unsigned ticks = scaled / 1000000U;
    *phase = scaled - ticks * 1000000U;
    return ticks > 2 ? 2 : ticks;
}

static void cpr_render_thread(void *unused)
{
    (void)unused;
    if (cpr_display_init() != 0) {
        __atomic_store_n(&s_app_ready, 2U, __ATOMIC_RELEASE);
        IM_LOGE("CPR display initialization failed");
        return;
    }
    restore_game();
    /* Bake only the restored cabinet before starting the game clock. */
    cpr_prepare_scenes(s_land_fb);
    if (cpr_errors) {
        IM_LOGE("CPR terrain preparation failed errors=%d", cpr_errors);
        return;
    }
    print_ready();
    __atomic_store_n(&s_app_ready, 1U, __ATOMIC_RELEASE);

    uint64_t previous = cpr_now_us();
    uint32_t phase = 0;
    for (;;) {
        cpr_touch_ev_t evs[16];
        os_mutex_lock(&s_game_lock);
        uint64_t logic_start = cpr_now_us();
        unsigned count = cpr_display_poll_touch(evs, 16U);
        for (unsigned i = 0; i < count; ++i)
            touch_event(evs[i].id, evs[i].event, evs[i].x, evs[i].y);

        uint64_t now = cpr_now_us();
        unsigned ticks = frame_ticks(&phase, now - previous);
        previous = now;
        for (unsigned i = 0; i < ticks; ++i)
            tick();
        autosave(now);

        int rc = render_frame((uint32_t)(cpr_now_us() - logic_start));
        if (rc)
            ++s_draw_errors;
        os_mutex_unlock(&s_game_lock);
        if (rc || __atomic_load_n(&s_shell_want_lock, __ATOMIC_ACQUIRE))
            os_msleep(2);
    }
}

static int cmd_identity(void)
{
    shell_lock_game();
    int mode = cpr.p.mode, stage = cpr.p.stage, gold = cpr.p.gold, gems = cpr.p.gems;
    int coins = cpr.table.count, tab = cpr.ui.tab, paused = cpr.ui.paused;
    int wheel = cpr.m.wheel, shock = cpr.ui.shock;
    unsigned frame = cpr.frame, demo = s_demo, shots = s_demo_shots;
    unsigned rot = cpr_display_rotation();
    int automatic = cpr.m.automatic, fast = cpr.m.fast;
    shell_unlock_game();
    im_shell_printf("CPR identity=%s hash=%s width=%u height=%u panel=%ux%u rot=%u lcd_hz=%u ready=1 "
                    "touch=%u touch_ev=%u nand=%u mode=%d stage=%d gold=%d gems=%d coins=%d "
                    "frame=%u demo=%u demo_shots=%u auto=%d fast=%d tab=%d paused=%d shock=%d wheel=%d "
                    "save_v=%u save_loaded=%u "
                    "boot_seq=%u boot_crc=%08x boot_frame=%u boot_mode=%d boot_stage=%d "
                    "boot_gold=%d boot_gems=%d boot_coins=%d\n",
                    CPR_BOARD_VERSION, CPR_BOARD_IDENTITY, (unsigned)CPR_W, (unsigned)CPR_H,
                    CPR_PANEL_W, CPR_PANEL_H, rot, CPR_TARGET_LCD_HZ, (unsigned)cpr_display_touch_ready(),
                    (unsigned)cpr_display_touch_events_seen(), (unsigned)s_nand_ok,
                    mode, stage, gold, gems, coins, frame, demo, shots, automatic, fast, tab, paused, shock, wheel,
                    CPR_SAVE_VERSION,
                    (unsigned)s_boot.loaded, (unsigned)s_boot.seq, (unsigned)s_boot.crc,
                    (unsigned)s_boot.frame, s_boot.mode, s_boot.stage, s_boot.gold,
                    s_boot.gems, s_boot.coins);
    return 0;
}

static int cmd_fps(unsigned ms)
{
    if (ms < 250U || ms > 30000U) {
        im_shell_printf("CPR fps: ms must be 250..30000\n");
        return -1;
    }
    cpr_samples_t samples;
    uint32_t *draws = samples.draw, *pans = samples.pan, *rots = samples.rot;
    cpr_display_state_t before, after;
    shell_lock_game();
    uint32_t err0 = s_draw_errors;
    cpr_display_measure(&before, 0U, NULL);
    shell_unlock_game();
    os_msleep(ms);
    shell_lock_game();
    unsigned count = cpr_display_measure(&after, before.presented, &samples);
    uint32_t errors = s_draw_errors - err0;
    int mode = cpr.p.mode;
    unsigned demo = s_demo;
    shell_unlock_game();
    if (count > 0U) {
        qsort(draws, count, sizeof(draws[0]), cmp_u32);
        qsort(pans, count, sizeof(pans[0]), cmp_u32);
        qsort(rots, count, sizeof(rots[0]), cmp_u32);
        qsort(samples.logic, count, sizeof(uint32_t), cmp_u32);
        qsort(samples.work, count, sizeof(uint32_t), cmp_u32);
    }
    unsigned p95 = count ? ((95U * count + 99U) / 100U - 1U) : 0U;
    unsigned draw_bins[5], pan_bins[5];
    cpr_display_histogram(draws, count, draw_bins);
    cpr_display_histogram(pans, count, pan_bins);
    uint32_t swap_errors = after.errors - before.errors;
    uint32_t elapsed_us = after.time_us - before.time_us;
    uint32_t presented = after.presented - before.presented;
    uint32_t fps_x100 = elapsed_us ? (uint32_t)(((uint64_t)presented * 100000000ULL) / elapsed_us) : 0U;

    im_shell_printf("CPR fps elapsed_us=%u submitted=%u presented=%u scans=%u samples=%u "
                    "fps=%u.%02u draw_p50_us=%u draw_p95_us=%u draw_max_us=%u "
                    "rot_p50_us=%u rot_p95_us=%u rot_max_us=%u mode=%d demo=%u jp_frames=%u "
                    "logic_p50_us=%u logic_p95_us=%u work_p50_us=%u work_p95_us=%u "
                    "work_max_us=%u buffers=%u async=%u "
                    "pan_p50_us=%u pan_p95_us=%u draw_errors=%u swap_errors=%u heap_free=%u "
                    "draw_bins=%u,%u,%u,%u,%u pan_bins=%u,%u,%u,%u,%u\n",
                    (unsigned)elapsed_us, (unsigned)(after.submitted - before.submitted),
                    (unsigned)presented, (unsigned)(after.scans - before.scans), count,
                    (unsigned)(fps_x100 / 100U), (unsigned)(fps_x100 % 100U),
                    count ? (unsigned)draws[count / 2U] : 0U,
                    count ? (unsigned)draws[p95] : 0U,
                    count ? (unsigned)draws[count - 1] : 0U,
                    count ? (unsigned)rots[count / 2U] : 0U,
                    count ? (unsigned)rots[p95] : 0U,
                    count ? (unsigned)rots[count - 1] : 0U, mode, demo, (unsigned)samples.jp_frames,
                    count ? (unsigned)samples.logic[count/2] : 0U,
                    count ? (unsigned)samples.logic[p95] : 0U,
                    count ? (unsigned)samples.work[count/2] : 0U,
                    count ? (unsigned)samples.work[p95] : 0U,
                    count ? (unsigned)samples.work[count-1] : 0U,
                    after.buffers, (unsigned)after.asynchronous,
                    count ? (unsigned)pans[count / 2U] : 0U,
                    count ? (unsigned)pans[p95] : 0U,
                    (unsigned)errors, (unsigned)swap_errors, (unsigned)xPortGetFreeHeapSize(),
                    draw_bins[0], draw_bins[1], draw_bins[2], draw_bins[3], draw_bins[4],
                    pan_bins[0], pan_bins[1], pan_bins[2], pan_bins[3], pan_bins[4]);
    return errors || swap_errors || !count ? -1 : 0;
}

typedef struct {
    uint32_t draw[240], logic[240], rot[240], work[240];
    uint64_t total_draw, total_logic, total_rot;
    int triangles, batches, errors;
} bench_t;

static int cmd_bench(unsigned frames)
{
    static Game backup;
    static const char *const names[] = {"adventure", "sim", "jp"};
    enum { SCENES = sizeof(names) / sizeof(names[0]) };
    static bench_t stats[SCENES];
    if (frames < 1 || frames > 240)
        return -1;
    memset(stats, 0, sizeof(stats));
    shell_lock_game();
    uint32_t stride = 0U;
    uint16_t *fb = cpr_display_wait_idle() == 0 ? cpr_display_acquire(&stride) : NULL;
    if (!fb) {
        shell_unlock_game();
        im_shell_printf("CPR bench failed to acquire buffer\n");
        return -1;
    }
    backup = cpr;
    int errors = cpr_errors;
    for (unsigned scene = 0; scene < SCENES; ++scene) {
        bench_t *s = &stats[scene];
        int start_errors = cpr_errors;
        cpr_game_init(2107);
        if (scene)
            cpr_mode(ARCADE, 0);
        cpr.m.automatic = 1;
        if (scene == 2) {
            while (cpr.table.count < CPR_MAX) {
                int k = cpr.table.count;
                cpr_add(&cpr.table, GOLD, 1, 30 + (k % 11) * 30, 160 + k % 7 * 25, 50 + k % 70);
            }
            force_jp();
        }
        /* Warm the scene cache once. Measure the real rotation into the
         * leased physical buffer, without waiting for scanout in the loop. */
        cpr_game_render(s_shot_buf, CPR_LAND_STRIDE);
        for (unsigned i = 0; i < frames; ++i) {
            if (scene == 2 && !cpr.ui.shock)
                force_jp();
            uint64_t a = cpr_now_us();
            cpr_game_tick();
            uint64_t b = cpr_now_us();
            unsigned hud = cpr_render_cached(s_shot_buf);
            uint64_t c = cpr_now_us();
            cpr_display_update(fb, stride, s_shot_buf, hud);
            uint64_t d = cpr_now_us();
            s->logic[i] = (uint32_t)(b - a);
            s->draw[i] = (uint32_t)(c - b);
            s->rot[i] = (uint32_t)(d - c);
            s->work[i] = (uint32_t)(d - a);
            s->total_logic += b - a;
            s->total_draw += c - b;
            s->total_rot += d - c;
            if (cpr_triangles > s->triangles)
                s->triangles = cpr_triangles;
            if (cpr_batches > s->batches)
                s->batches = cpr_batches;
        }
        s->errors = cpr_errors - start_errors;
    }
    int rc = cpr_errors == errors ? 0 : -1;
    cpr = backup;
    cpr_display_discard();
    shell_unlock_game();

    for (unsigned scene = 0; scene < SCENES; ++scene) {
        bench_t *s = &stats[scene];
        qsort(s->draw, frames, sizeof(uint32_t), cmp_u32);
        qsort(s->logic, frames, sizeof(uint32_t), cmp_u32);
        qsort(s->rot, frames, sizeof(uint32_t), cmp_u32);
        qsort(s->work, frames, sizeof(uint32_t), cmp_u32);
        unsigned p95 = (frames * 95 + 99) / 100 - 1;
        im_shell_printf("CPR bench scene=%s frames=%u draw_mean_us=%u draw_p50_us=%u "
                        "draw_p95_us=%u draw_max_us=%u logic_mean_us=%u logic_p50_us=%u "
                        "logic_p95_us=%u logic_max_us=%u rot_mean_us=%u rot_p50_us=%u "
                        "rot_p95_us=%u rot_max_us=%u work_p50_us=%u work_p95_us=%u work_max_us=%u "
                        "triangles_max=%d batches_max=%d draw_errors=%d\n",
                        names[scene], frames,
                        (unsigned)(s->total_draw / frames), (unsigned)s->draw[frames / 2],
                        (unsigned)s->draw[p95], (unsigned)s->draw[frames - 1],
                        (unsigned)(s->total_logic / frames), (unsigned)s->logic[frames / 2],
                        (unsigned)s->logic[p95], (unsigned)s->logic[frames - 1],
                        (unsigned)(s->total_rot / frames), (unsigned)s->rot[frames / 2],
                        (unsigned)s->rot[p95], (unsigned)s->rot[frames - 1],
                        (unsigned)s->work[frames/2], (unsigned)s->work[p95], (unsigned)s->work[frames-1],
                        s->triangles, s->batches, s->errors);
    }
    return rc;
}

static int cmd_shot(bool full)
{
    static const char hex[] = "0123456789abcdef";
    const uint32_t step = full ? 1U : 2U;
    const uint32_t w = full ? CPR_W : CPR_SHOT_HALF_W;
    const uint32_t h = full ? CPR_H : CPR_SHOT_HALF_H;

    shell_lock_game();
    bool valid = s_presented_land && !cpr_display_wait_idle();
    if (valid) {
        if (full)
            for (uint32_t y = 0; y < h; ++y)
                memcpy(s_shot_buf + y*w, s_land_fb + y*CPR_LAND_STRIDE, w*sizeof(uint16_t));
        else
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                    s_shot_buf[y * w + x] = s_land_fb[y * step * CPR_LAND_STRIDE + x * step];
    }
    shell_unlock_game();
    if (!valid) {
        im_shell_printf("CPR shot: no presented landscape frame\n");
        return -1;
    }

    uint32_t hash = 2166136261U;
    im_shell_printf("FRAME begin width=%u height=%u rgb=565\n", (unsigned)w, (unsigned)h);
    for (uint32_t y = 0U; y < h; ++y) {
        const uint16_t *row = s_shot_buf + y * w;
        for (uint32_t x = 0U; x < w;) {
            uint32_t start = x;
            uint32_t limit = (x + 64U < w) ? (x + 64U) : w;
            char payload[64U * 6U + 1U];
            unsigned out = 0U;
            while (x < limit) {
                unsigned run = 1U;
                uint16_t c = row[x];
                while (x + run < limit && row[x + run] == c) {
                    run++;
                }
                payload[out++] = hex[(run >> 4) & 15U];
                payload[out++] = hex[run & 15U];
                for (int sh = 12; sh >= 0; sh -= 4) {
                    payload[out++] = hex[(c >> sh) & 15U];
                }
                for (unsigned n = 0U; n < run; ++n) {
                    hash = (hash ^ c) * 16777619U;
                }
                x += run;
            }
            payload[out] = '\0';
            im_shell_printf("FRAME row=%u start=%u data=%s\n",
                            (unsigned)y, (unsigned)start, payload);
        }
    }
    im_shell_printf("FRAME end checksum=%08x\n", (unsigned)hash);
    return 0;
}

static int cmd_save(const char *action)
{
    int rc = 0;
    shell_lock_game();
    if (!strcmp(action, "sync")) {
        rc = cpr_nand_store_save_sync();
    } else if (!strcmp(action, "reset")) {
        rc = cpr_nand_store_reset_sync();
        if (!rc) {
            cpr_game_init(0);
            s_owner = -1;
            s_demo = false;
        }
    } else if (!strcmp(action, "flush")) {
        rc = cpr_nand_store_flush(3000);
    } else if (strcmp(action, "info")) {
        shell_unlock_game();
        return -1;
    }
    if (!rc && (!strcmp(action, "sync") || !strcmp(action, "reset")))
        checkpoint();
    cpr_nand_store_info_t ni;
    cpr_nand_store_info(&ni);
    unsigned frame = cpr.frame;
    int mode = cpr.p.mode, stage = cpr.p.stage, coins = cpr.table.count;
    int gold = cpr.p.gold, gems = cpr.p.gems;
    shell_unlock_game();
    im_shell_printf("CPR save %s rc=%d ready=%u busy=%u slots=[%u,%u] active=%u "
                    "seq=%u save_v=%u length=%u crc=%08x writes=%u err=%d frame=%u "
                    "mode=%d stage=%d gold=%d gems=%d coins=%d\n",
                    action, rc, (unsigned)ni.ready, (unsigned)ni.busy,
                    (unsigned)ni.slot_blocks[0], (unsigned)ni.slot_blocks[1],
                    (unsigned)ni.active_slot, (unsigned)ni.seq, CPR_SAVE_VERSION, (unsigned)ni.length,
                    (unsigned)ni.crc, (unsigned)ni.writes, ni.last_error,
                    frame, mode, stage, gold, gems, coins);
    return rc;
}

static int argument(const char *p, int limit)
{
    int n = 0;
    if (!*p)
        return -1;
    for (; *p; ++p) {
        if (*p < '0' || *p > '9')
            return -1;
        n = n * 10 + (*p - '0');
        if (n > limit)
            return -1;
    }
    return n;
}

static int cpr_shell_handler(int argc, char **argv, void *ctx)
{
    (void)ctx;
    const char *sub = argc > 1 ? argv[1] : "identity";
    unsigned ready = __atomic_load_n(&s_app_ready, __ATOMIC_ACQUIRE);
    if (ready != 1U) {
        im_shell_printf("CPR unavailable ready=%u\n", ready);
        return -1;
    }
    if (!strcmp(sub, "identity"))
        return cmd_identity();
    if (!strcmp(sub, "fps") && argc <= 3)
        return cmd_fps(argc == 3 ? (unsigned)argument(argv[2], 30000) : 3000U);
    if (!strcmp(sub, "bench") && argc <= 3)
        return cmd_bench(argc == 3 ? (unsigned)argument(argv[2], 240) : 60U);
    if (!strcmp(sub, "shot") && (argc == 2 || (argc == 3 && !strcmp(argv[2], "full"))))
        return cmd_shot(argc == 3);
    if (!strcmp(sub, "save") && argc <= 3)
        return cmd_save(argc == 3 ? argv[2] : "info");
    if (argc == 2 && (!strcmp(sub, "flush") || !strcmp(sub, "reset") || !strcmp(sub, "info")))
        return cmd_save(sub);

    shell_lock_game();
    int rc = 0;
    if (!strcmp(sub, "rotate") && (argc == 2 || argc == 3)) {
        unsigned old = cpr_display_rotation();
        unsigned next = argc == 2 ? 360U - old : (unsigned)argument(argv[2], 270);
        rc = cpr_display_set_rotation(next);
        if (!rc && next != old) {
            cpr.ui.held = cpr.ui.drag = 0;
            s_owner = -1;
        }
    } else if (!strcmp(sub, "mode") && argc == 3 && argument(argv[2], 3) >= 0) {
        int mode = argument(argv[2], 3);
        cpr_mode(mode, mode == CHALLENGE ? cpr.p.challenge : cpr.p.stage);
        cpr.ui.held = cpr.ui.drag = 0;
        s_owner = -1;
        s_dirty = s_urgent = true;
    } else if (!strcmp(sub, "demo") && argc == 3 && argument(argv[2], 1) >= 0) {
        s_demo = argument(argv[2], 1) != 0;
        if (s_demo) {
            s_demo_shots = 0;
            cpr.ui.sound = 0;
            cpr.ui.paused = 0;
        }
    } else if (!strcmp(sub, "jp") && argc == 2) {
        force_jp();
        s_dirty = true;
    } else if (!strcmp(sub, "touch") && argc == 5) {
        int event = !strcmp(argv[2], "down") ? DOWN : !strcmp(argv[2], "move") ? MOVE :
                    !strcmp(argv[2], "up") ? UP : -1;
        int x = argument(argv[3], CPR_W - 1), y = argument(argv[4], CPR_H - 1);
        if (event < 0 || x < 0 || y < 0)
            rc = -1;
        else
            touch_event(16, event, x, y);
    } else if (!strcmp(sub, "key") && argc == 3) {
        int k = !strcmp(argv[2], "space") ? ' ' : argv[2][0];
        if (!k || (k != ' ' && (argv[2][1] || !strchr("12345pmabfswxv", k)))) {
            rc = -1;
        } else {
            int tab = cpr.ui.tab;
            cpr_game_key(k);
            if (!cpr.ui.held)
                s_owner = -1;
            if (tab && !cpr.ui.tab)
                s_urgent = true;
            s_dirty = true;
        }
    } else {
        rc = -1;
    }
    int mode = cpr.p.mode, tab = cpr.ui.tab, paused = cpr.ui.paused;
    int shock = cpr.ui.shock, wheel = cpr.m.wheel, payout = cpr.m.payout_queue;
    unsigned demo = s_demo, rot = cpr_display_rotation();
    shell_unlock_game();
    if (rc) {
        im_shell_printf("usage: cpr identity|rotate [90|270]|fps [ms]|bench [frames]|mode 0..3|demo 0..1|jp|"
                        "touch down|move|up x y|key k|save [info|sync|flush|reset]|shot [full]\n");
        return rc;
    }
    im_shell_printf("CPR %s ok mode=%d demo=%u tab=%d paused=%d shock=%d wheel=%d payout=%d rot=%u\n",
                    sub, mode, demo, tab, paused, shock, wheel, payout, rot);
    return 0;
}

static const im_shell_command_t s_cpr_cmd = {
    .name = "cpr",
    .usage = "cpr [identity|rotate|fps|bench|shot|mode|demo|jp|touch|key|save]",
    .help = "Coin Push RPG game controls and diagnostics",
    .handler = cpr_shell_handler,
    .user_ctx = NULL,
};

error_code_t im_shell_custom_commands_register(void)
{
    return im_shell_register_command(&s_cpr_cmd);
}

int main(void)
{
    os_mutex_init(&s_game_lock);
    IM_LOGI("CPR: boot version=%s hash=%s", CPR_BOARD_VERSION, CPR_BOARD_IDENTITY);
    return os_thread_create("cpr_game", 32768U, cpr_render_thread, NULL) ? 0 : -1;
}
