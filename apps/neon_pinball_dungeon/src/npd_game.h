/* Neon Pinball Dungeon — unified device / WASM entry points.
 *
 * Pure C11, zero malloc/free, zero stdio, zero math.h. All state is static
 * (one game instance per process). 480x854 RGB565, any stride >= 480.
 *
 * Time base: microseconds (monotonic). npd_game_tick() converts elapsed time
 * into deterministic fixed 60 Hz simulation ticks (each tick integrates the
 * pinball physics with 8 x 1/480 s substeps).
 */
#ifndef NPD_GAME_H
#define NPD_GAME_H

#include <stdint.h>
#include "npd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Key codes for npd_game_key(key, down). */
#define NPD_KEY_LEFT   0x25   /* A / ArrowLeft  -> left flipper */
#define NPD_KEY_RIGHT  0x27   /* D / ArrowRight -> right flipper */
#define NPD_KEY_SPACE  0x20   /* plunger charge / release, nudge when ball in play */
#define NPD_KEY_PAUSE  'p'
#define NPD_KEY_RESTART 'r'
#define NPD_KEY_DEMO   'm'
#define NPD_KEY_ENTER  0x0D
#define NPD_KEY_ESC    0x1B
#define NPD_KEY_1      '1'
#define NPD_KEY_2      '2'
#define NPD_KEY_3      '3'
#define NPD_KEY_A      'A'
#define NPD_KEY_D      'D'

/* Touch zone ids for npd_game_touch_ex: raw pointer/touch id (0..NPD_MAX_TOUCH-1
 * recommended; any non-negative int is mapped to a free slot). x,y in 480x854. */

/* ---- required public API ------------------------------------------- */
void npd_game_init(uint64_t now_us);
void npd_game_tick(uint64_t now_us);
/* down != 0: pointer down or move; down == 0: pointer up. */
void npd_game_touch_ex(uint64_t now_us, int id, int x, int y, int down);
void npd_game_key(int key, int down);
void npd_game_render(uint16_t *fb, uint32_t stride);
void npd_game_status(npd_status_t *out);
void npd_game_set_demo(int on);

/* ---- host / WASM convenience -------------------------------------- */
void npd_game_hover(int x, int y);            /* mouse hover (no button) */
void npd_game_start(void);                    /* start a fresh normal run */
void npd_game_start_seed(uint32_t seed);      /* deterministic start (tests) */
void npd_game_restart(void);                  /* restart keeping demo mode */
void npd_game_to_title(void);
void npd_game_pause(int on);
void npd_game_select_card(int index);         /* 0..2 while in CARD state */
void npd_game_continue_loop(void);            /* endless loop after victory */
void npd_game_advance_frame(void);            /* deterministic 1/60 s step */
const uint16_t *npd_game_fb(void);            /* internal 480x854 RGB565 frame */
npd_sim_t *npd_game_sim(void);                /* state access (tests/showcase) */
npd_ui_t *npd_game_ui(void);
int npd_game_demo_flag(void);

#ifdef __cplusplus
}
#endif

#endif /* NPD_GAME_H */
