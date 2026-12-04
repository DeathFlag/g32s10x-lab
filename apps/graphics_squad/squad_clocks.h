#ifndef GRAPHICS_SQUAD_CLOCKS_H
#define GRAPHICS_SQUAD_CLOCKS_H

#include <stdbool.h>
#include <stdint.h>

#define SQUAD_CLOCK_STOCK       0
#define SQUAD_CLOCK_BOTH_FAST   1
#define SQUAD_CLOCK_WORKER_MAX  2
#define SQUAD_CLOCK_BALANCED    3
#define SQUAD_CLOCK_BOTH_600    4

#ifndef SQUAD_CLOCK_PROFILE
#define SQUAD_CLOCK_PROFILE SQUAD_CLOCK_STOCK
#endif

typedef struct {
    unsigned profile;
    const char *name;
    uint32_t v1_hz, l2_hz, v0_hz, apll_hz, mpll_hz;
    uint32_t psram_hz, h1_hz, h2_hz, pclk_hz, hmclk_hz, pmclk_hz, sfc_hz, lcd_hz;
    bool lcd_enabled, lcd_mpll;
    int apply_rc, rollback_rc;
} squad_clock_status_t;

/* Run once after SDK initialization and before starting display, touch or
 * application I/O. CPU/V0 worker requests and TNPU jobs must still be idle. */
int squad_clocks_apply(void);
int squad_clocks_read(squad_clock_status_t *status);

/* Check after the panel starts. Compared builds may share MPLL / 39. */
int squad_clocks_validate_panel(bool expect_mpll);

#endif
