/* Neon Pinball Dungeon — G32S107 EVB FreeRTOS entry point & shell diagnostics. */
#include "npd_display.h"
#include "npd_game.h"
#include "npd_nand_store.h"

#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef NPD_BOARD_IDENTITY
#define NPD_BOARD_IDENTITY "dev"
#endif
#ifndef NPD_BOARD_VERSION
#define NPD_BOARD_VERSION "1.0.0"
#endif

static DEFINE_MUTEX(s_game_lock);
static unsigned s_shell_want_lock;
static unsigned s_app_ready;
static uint32_t s_draw_errors;
static uint16_t s_shot_buf[NPD_DISP_W * NPD_DISP_H];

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

static void maybe_persist_score(const npd_status_t *prev, const npd_status_t *cur)
{
    /* Only persist human runs (ignore attract / AI demo mode). */
    if (cur->demo != 0) {
        return;
    }
    bool entered_result = (prev->state != NPD_ST_RESULT && cur->state == NPD_ST_RESULT);
    bool entered_clear = (prev->state != NPD_ST_CLEAR && cur->state == NPD_ST_CLEAR);
    bool entered_pause = (prev->state != NPD_ST_PAUSE && cur->state == NPD_ST_PAUSE);

    if (entered_result) {
        (void)npd_nand_store_record_run((uint32_t)(cur->score > 0 ? cur->score : 0),
                                        (uint32_t)(cur->max_combo > 0 ? cur->max_combo : 0),
                                        (uint32_t)(cur->stage + 1),
                                        cur->win != 0,
                                        true);
    } else if (entered_clear || entered_pause) {
        (void)npd_nand_store_record_run((uint32_t)(cur->score > 0 ? cur->score : 0),
                                        (uint32_t)(cur->max_combo > 0 ? cur->max_combo : 0),
                                        (uint32_t)(cur->stage + 1),
                                        false,
                                        false);
    }
}

static void npd_render_thread(void *unused)
{
    (void)unused;

    if (npd_display_init() != 0) {
        __atomic_store_n(&s_app_ready, 2U, __ATOMIC_RELEASE);
        IM_LOGE("NPD: display initialization failed");
        return;
    }

    (void)npd_nand_store_init();

    os_mutex_lock(&s_game_lock);
    npd_game_init(npd_now_us());
    os_mutex_unlock(&s_game_lock);

    __atomic_store_n(&s_app_ready, 1U, __ATOMIC_RELEASE);

    npd_highscore_t hs;
    npd_nand_store_get(&hs);
    im_shell_printf("NPD ready version=%s hash=%s width=%u height=%u lcd_hz=%u touch=%u high_score=%u\n",
                    NPD_BOARD_VERSION, NPD_BOARD_IDENTITY,
                    (unsigned)NPD_DISP_W, (unsigned)NPD_DISP_H,
                    (unsigned)NPD_TARGET_LCD_HZ,
                    npd_display_touch_ready() ? 1U : 0U,
                    (unsigned)hs.high_score);

    npd_status_t prev_st;
    memset(&prev_st, 0, sizeof(prev_st));
    npd_touch_ev_t evs[16];

    for (;;) {
        unsigned n_ev = npd_display_poll_touch(evs, 16U);

        os_mutex_lock(&s_game_lock);
        for (unsigned i = 0U; i < n_ev; ++i) {
            npd_game_touch_ex(evs[i].timestamp_us, evs[i].id,
                              evs[i].x, evs[i].y, evs[i].down);
        }

        uint64_t now_us = npd_now_us();
        npd_game_tick(now_us);

        npd_status_t cur_st;
        npd_game_status(&cur_st);
        maybe_persist_score(&prev_st, &cur_st);
        prev_st = cur_st;

        uint32_t stride = 0U;
        uint16_t *fb = npd_display_acquire(&stride);
        if (fb) {
            uint64_t t0 = npd_now_us();
            npd_game_render(fb, stride);
            uint32_t draw_us = (uint32_t)(npd_now_us() - t0);
            if (npd_display_present(draw_us) != 0) {
                __atomic_fetch_add(&s_draw_errors, 1U, __ATOMIC_RELAXED);
            }
        } else {
            __atomic_fetch_add(&s_draw_errors, 1U, __ATOMIC_RELAXED);
        }
        os_mutex_unlock(&s_game_lock);
        if (__atomic_load_n(&s_shell_want_lock, __ATOMIC_ACQUIRE) != 0U) {
            os_msleep(2);
        }
    }
}

static int cmd_identity(void)
{
    npd_highscore_t hs;
    npd_nand_store_get(&hs);
    im_shell_printf("NPD identity=%s hash=%s width=%u height=%u lcd_hz=%u ready=%u touch=%u touch_ev=%u high_score=%u\n",
                    NPD_BOARD_VERSION, NPD_BOARD_IDENTITY,
                    (unsigned)NPD_DISP_W, (unsigned)NPD_DISP_H,
                    (unsigned)NPD_TARGET_LCD_HZ,
                    __atomic_load_n(&s_app_ready, __ATOMIC_ACQUIRE),
                    npd_display_touch_ready() ? 1U : 0U,
                    (unsigned)npd_display_touch_events_seen(),
                    (unsigned)hs.high_score);
    return 0;
}

static int cmd_status(void)
{
    npd_status_t st;
    shell_lock_game();
    npd_game_status(&st);
    shell_unlock_game();

    npd_nand_store_info_t ni;
    npd_nand_store_info(&ni);

    im_shell_printf("NPD status state=%d stage=%d loop=%d score=%d combo=%d max_combo=%d "
                    "lives=%d kills=%d demo=%d win=%d balls=%d enemies=%d boss_hp=%d/%d "
                    "frame=%d high_score=%u nand_ready=%u\n",
                    (int)st.state, (int)st.stage, (int)st.loop, (int)st.score,
                    (int)st.combo, (int)st.max_combo, (int)st.lives, (int)st.kills,
                    (int)st.demo, (int)st.win, (int)st.balls_active, (int)st.enemies_alive,
                    (int)st.boss_core_hp, (int)st.boss_core_max, (int)st.frame,
                    (unsigned)ni.data.high_score, ni.ready ? 1U : 0U);
    return 0;
}

static int cmd_fps(unsigned ms)
{
    if (ms < 250U || ms > 30000U) {
        im_shell_printf("NPD fps: ms must be 250..30000\n");
        return -1;
    }
    uint32_t draws[NPD_DISPLAY_HISTORY];
    uint32_t pans[NPD_DISPLAY_HISTORY];
    npd_display_state_t before, after;
    uint32_t err0 = __atomic_load_n(&s_draw_errors, __ATOMIC_RELAXED);

    npd_display_measure(&before, 0U, NULL, NULL, 0U);
    os_msleep(ms);
    unsigned count = npd_display_measure(&after, before.presented,
                                         draws, pans, NPD_DISPLAY_HISTORY);
    if (count > 0U) {
        qsort(draws, count, sizeof(draws[0]), cmp_u32);
        qsort(pans, count, sizeof(pans[0]), cmp_u32);
    }
    unsigned p95 = count ? ((95U * count + 99U) / 100U - 1U) : 0U;
    uint32_t errors = (after.errors - before.errors) +
                      (__atomic_load_n(&s_draw_errors, __ATOMIC_RELAXED) - err0);
    uint32_t elapsed_us = after.time_us - before.time_us;
    uint32_t presented = after.presented - before.presented;
    uint32_t fps_x100 = elapsed_us ? (uint32_t)(((uint64_t)presented * 100000000ULL) / elapsed_us) : 0U;

    im_shell_printf("NPD fps elapsed_us=%u submitted=%u presented=%u scans=%u "
                    "fps=%u.%02u draw_p50_us=%u draw_p95_us=%u present_p50_us=%u errors=%u\n",
                    (unsigned)elapsed_us,
                    (unsigned)(after.submitted - before.submitted),
                    (unsigned)presented,
                    (unsigned)(after.scans - before.scans),
                    (unsigned)(fps_x100 / 100U), (unsigned)(fps_x100 % 100U),
                    count ? (unsigned)draws[count / 2U] : 0U,
                    count ? (unsigned)draws[p95] : 0U,
                    count ? (unsigned)pans[count / 2U] : 0U,
                    (unsigned)errors);
    return errors ? -1 : 0;
}

static int cmd_bench(unsigned frames)
{
    if (frames < 10U || frames > 240U) {
        frames = 60U;
    }
    uint32_t samples[240];
    shell_lock_game();
    uint32_t stride = 0U;
    uint16_t *fb = (npd_display_wait_idle() == 0) ? npd_display_acquire(&stride) : NULL;
    if (!fb) {
        shell_unlock_game();
        im_shell_printf("NPD bench: failed to acquire buffer\n");
        return -1;
    }
    /* Warmup */
    npd_game_render(fb, stride);
    uint64_t total_us = 0ULL;
    for (unsigned i = 0U; i < frames; ++i) {
        npd_game_advance_frame();
        uint64_t t0 = npd_now_us();
        npd_game_render(fb, stride);
        uint32_t dt = (uint32_t)(npd_now_us() - t0);
        samples[i] = dt;
        total_us += dt;
    }
    npd_display_discard();
    shell_unlock_game();

    qsort(samples, frames, sizeof(samples[0]), cmp_u32);
    unsigned p95 = (95U * frames + 99U) / 100U - 1U;
    im_shell_printf("NPD bench frames=%u mean_us=%u p50_us=%u p95_us=%u max_us=%u\n",
                    frames, (unsigned)(total_us / frames),
                    (unsigned)samples[frames / 2U],
                    (unsigned)samples[p95],
                    (unsigned)samples[frames - 1U]);
    return 0;
}

static int cmd_shot(bool full)
{
    static const char hex[] = "0123456789abcdef";
    const uint32_t step = full ? 1U : 2U;
    const uint32_t w = full ? NPD_DISP_W : NPD_SHOT_HALF_W;
    const uint32_t h = full ? NPD_DISP_H : NPD_SHOT_HALF_H;

    shell_lock_game();
    int rc = (npd_display_wait_idle() != 0) ? -1 : npd_display_capture(s_shot_buf, w, h, step);
    shell_unlock_game();
    if (rc != 0) {
        im_shell_printf("NPD shot: capture failed rc=%d\n", rc);
        return rc;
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

static int cmd_highscore(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[2], "reset") == 0) {
        int rc = npd_nand_store_reset_sync();
        im_shell_printf("NPD highscore reset rc=%d\n", rc);
        return rc;
    }
    if (argc >= 4 && strcmp(argv[2], "test") == 0) {
        uint32_t val = (uint32_t)strtoul(argv[3], NULL, 0);
        npd_highscore_t rec;
        npd_nand_store_get(&rec);
        rec.high_score = val;
        if (rec.max_combo < 12U) rec.max_combo = 12U;
        if (rec.best_stage < 2U) rec.best_stage = 2U;
        rec.total_runs++;
        int rc = npd_nand_store_save_sync(&rec);
        npd_nand_store_info_t ni;
        npd_nand_store_info(&ni);
        im_shell_printf("NPD highscore test_save score=%u seq=%u active_slot=%u blk=%u rc=%d\n",
                        (unsigned)ni.data.high_score, (unsigned)ni.data.seq,
                        (unsigned)ni.active_slot,
                        (unsigned)ni.slot_blocks[ni.active_slot], rc);
        return rc;
    }

    npd_nand_store_info_t ni;
    npd_nand_store_info(&ni);
    im_shell_printf("NPD highscore ready=%u busy=%u slots=[%u,%u] active=%u seq=%u "
                    "high_score=%u max_combo=%u wins=%u best_stage=%u runs=%u err=%d\n",
                    ni.ready ? 1U : 0U, ni.busy ? 1U : 0U,
                    (unsigned)ni.slot_blocks[0], (unsigned)ni.slot_blocks[1],
                    (unsigned)ni.active_slot, (unsigned)ni.data.seq,
                    (unsigned)ni.data.high_score, (unsigned)ni.data.max_combo,
                    (unsigned)ni.data.wins, (unsigned)ni.data.best_stage,
                    (unsigned)ni.data.total_runs, ni.last_error);
    return 0;
}

static int npd_shell_handler(int argc, char **argv, void *ctx)
{
    (void)ctx;
    const char *sub = (argc > 1) ? argv[1] : "identity";

    if (strcmp(sub, "identity") == 0) {
        return cmd_identity();
    }
    if (__atomic_load_n(&s_app_ready, __ATOMIC_ACQUIRE) != 1U) {
        im_shell_printf("NPD unavailable ready=%u\n",
                        __atomic_load_n(&s_app_ready, __ATOMIC_ACQUIRE));
        return -1;
    }
    if (strcmp(sub, "status") == 0) {
        return cmd_status();
    }
    if (strcmp(sub, "fps") == 0) {
        unsigned ms = (argc > 2) ? (unsigned)strtoul(argv[2], NULL, 0) : 3000U;
        return cmd_fps(ms);
    }
    if (strcmp(sub, "bench") == 0) {
        unsigned n = (argc > 2) ? (unsigned)strtoul(argv[2], NULL, 0) : 60U;
        return cmd_bench(n);
    }
    if (strcmp(sub, "shot") == 0) {
        bool full = (argc > 2 && strcmp(argv[2], "full") == 0);
        return cmd_shot(full);
    }
    if (strcmp(sub, "highscore") == 0) {
        return cmd_highscore(argc, argv);
    }
    if (strcmp(sub, "start") == 0) {
        shell_lock_game();
        npd_game_start();
        shell_unlock_game();
        im_shell_printf("NPD start ok\n");
        return 0;
    }
    if (strcmp(sub, "title") == 0) {
        shell_lock_game();
        npd_game_to_title();
        shell_unlock_game();
        im_shell_printf("NPD title ok\n");
        return 0;
    }
    if (strcmp(sub, "restart") == 0) {
        shell_lock_game();
        npd_game_restart();
        shell_unlock_game();
        im_shell_printf("NPD restart ok\n");
        return 0;
    }
    if (strcmp(sub, "demo") == 0) {
        int on = (argc > 2) ? atoi(argv[2]) : 1;
        shell_lock_game();
        npd_game_set_demo(on);
        shell_unlock_game();
        im_shell_printf("NPD demo=%d\n", on ? 1 : 0);
        return 0;
    }
    if (strcmp(sub, "pause") == 0) {
        int on = (argc > 2) ? atoi(argv[2]) : 1;
        shell_lock_game();
        npd_game_pause(on);
        shell_unlock_game();
        im_shell_printf("NPD pause=%d\n", on ? 1 : 0);
        return 0;
    }
    if (strcmp(sub, "touch") == 0 && argc >= 6) {
        int id = atoi(argv[2]);
        int x = atoi(argv[3]);
        int y = atoi(argv[4]);
        int down = atoi(argv[5]);
        shell_lock_game();
        npd_game_touch_ex(npd_now_us(), id, x, y, down);
        shell_unlock_game();
        im_shell_printf("NPD touch id=%d x=%d y=%d down=%d ok\n", id, x, y, down);
        return 0;
    }
    if (strcmp(sub, "key") == 0 && argc >= 4) {
        int key = 0;
        if (strcmp(argv[2], "left") == 0) key = NPD_KEY_LEFT;
        else if (strcmp(argv[2], "right") == 0) key = NPD_KEY_RIGHT;
        else if (strcmp(argv[2], "space") == 0) key = NPD_KEY_SPACE;
        else if (strcmp(argv[2], "pause") == 0) key = NPD_KEY_PAUSE;
        else if (strcmp(argv[2], "restart") == 0) key = NPD_KEY_RESTART;
        int down = atoi(argv[3]);
        if (key == 0) {
            im_shell_printf("NPD key: unknown key %s\n", argv[2]);
            return -1;
        }
        shell_lock_game();
        npd_game_key(key, down);
        shell_unlock_game();
        im_shell_printf("NPD key=%s down=%d ok\n", argv[2], down);
        return 0;
    }

    im_shell_printf("usage: npd [identity|status|fps [ms]|bench [n]|shot [full]|"
                    "start|title|restart|demo <0|1>|pause <0|1>|"
                    "touch <id> <x> <y> <0|1>|key <left|right|space> <0|1>|"
                    "highscore [reset|test <score>]]\n");
    return -1;
}

static const im_shell_command_t s_npd_cmd = {
    .name = "npd",
    .usage = "npd [identity|status|fps|bench|shot|start|title|demo|touch|key|highscore]",
    .help = "Neon Pinball Dungeon game controls and diagnostics",
    .handler = npd_shell_handler,
    .user_ctx = NULL,
};

error_code_t im_shell_custom_commands_register(void)
{
    return im_shell_register_command(&s_npd_cmd);
}

int main(void)
{
    os_mutex_init(&s_game_lock);
    IM_LOGI("NPD: boot version=%s hash=%s", NPD_BOARD_VERSION, NPD_BOARD_IDENTITY);
    return os_thread_create("npd_game", 16384U, npd_render_thread, NULL) ? 0 : -1;
}
