/*
 * Host regression for the G32S10 MIPI DSI timing with a divided DPU clock.
 * The two synthetic MMIO pages are anonymous process memory.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "hal_cpm.h"
#include "hal_dsi.h"
#include "im_time.h"

static bool dpi_clock_enabled;
static uint32_t dpi_clock_hz;
static error_code_t dpi_clock_result;
static unsigned dpi_clock_reads;
static uint64_t elapsed_us;

error_code_t hal_cpm_clk_enable(hal_cpm_id_t id)
{
    return id == HAL_CPM_ID_GATE_MIPI_DSI ? IM_OK : IM_ERR_INVALID_PARAM;
}

error_code_t hal_cpm_clk_disable(hal_cpm_id_t id)
{
    return hal_cpm_clk_enable(id);
}

error_code_t hal_cpm_clk_is_enabled(hal_cpm_id_t id, bool *enabled)
{
    if (id != HAL_CPM_ID_CLK_CGU_LCD)
        return IM_ERR_INVALID_PARAM;
    *enabled = dpi_clock_enabled;
    return IM_OK;
}

error_code_t hal_cpm_clk_get_rate_hz(hal_cpm_id_t id, uint32_t *rate)
{
    if (id != HAL_CPM_ID_CLK_CGU_LCD)
        return IM_ERR_INVALID_PARAM;
    ++dpi_clock_reads;
    *rate = dpi_clock_hz;
    return dpi_clock_result;
}

uint64_t sys_time_get_us(void)
{
    return ++elapsed_us;
}

void sys_time_delay_us(uint32_t us)
{
    elapsed_us += us;
}

void sys_time_delay_ms(uint32_t ms)
{
    elapsed_us += (uint64_t)ms * 1000U;
}

static void expect(const char *scenario, const char *name, uint32_t have, uint32_t want)
{
    if (have != want) {
        fprintf(stderr, "%s: %s: got %u, expected %u\n", scenario, name, have, want);
        exit(EXIT_FAILURE);
    }
}

static const lcd_panel_t tft050 = {
    .interface = LCD_PANEL_IF_DSI,
    .timing = {
        .hactive = 480, .hfront_porch = 60, .hback_porch = 60, .hsync_len = 10,
        .vactive = 854, .vfront_porch = 5, .vback_porch = 5, .vsync_len = 8,
        .refresh_hz = 50,
    },
    .dsi = {
        .lane_count = 2, .color_coding = LCD_PANEL_DSI_COLOR_24BIT,
        .video_mode = LCD_PANEL_DSI_VIDEO_BURST_SYNC_PULSES,
        .clk_mode = LCD_PANEL_DSI_CLK_CONTINUOUS,
        .max_hs_to_lp_cycles = 100, .max_lp_to_hs_cycles = 40, .max_bta_cycles = 4095,
    },
};

struct test_case {
    const char *name;
    uint32_t refresh_hz, actual_dpi_hz;
    bool dpi_running;
    error_code_t clock_result;
    uint32_t fbdiv, hsa, hbp, hline;
};

static void test(const struct test_case *c)
{
    lcd_panel_t panel = tft050;
    panel.timing.refresh_hz = c->refresh_hz;
    dpi_clock_enabled = c->dpi_running;
    dpi_clock_hz = c->actual_dpi_hz;
    dpi_clock_result = c->clock_result;
    dpi_clock_reads = 0;

    memset(MIPI_DSI, 0, sizeof(*MIPI_DSI));
    memset(MIPI_DPHY_TX, 0, sizeof(*MIPI_DPHY_TX));

    /* The fake PHY has completed PLL lock and exited ULPS on all lanes. */
    volatile uint32_t *phy_status =
        (volatile uint32_t *)(DSI_IOBASE + offsetof(dsi_regs_t, phy_status));
    const uint32_t idle_phy = DSI_PHY_STATUS_LOCK_MASK | DSI_PHY_STATUS_STOPSTATECLKLANE_MASK |
                              DSI_PHY_STATUS_STOPSTATE0LANE_MASK | DSI_PHY_STATUS_STOPSTATE1LANE_MASK |
                              DSI_PHY_STATUS_ULPSACTIVENOTCLK_MASK |
                              DSI_PHY_STATUS_ULPSACTIVENOT0LANE_MASK | DSI_PHY_STATUS_ULPSACTIVENOT1LANE_MASK;
    *phy_status = idle_phy;
    volatile uint32_t *cmd_status =
        (volatile uint32_t *)(DSI_IOBASE + offsetof(dsi_regs_t, cmd_pkt_status));
    const uint32_t fifo_empty = DSI_CMD_PKT_STATUS_GEN_CMD_EMPTY_MASK |
                                DSI_CMD_PKT_STATUS_GEN_PLD_WEMPTY_MASK;
    *cmd_status = fifo_empty;
    /* D-PHY POR enables the low-clock divide-by-two path. */
    MIPI_DPHY_TX->ana_reg08 = DPHY_TX_ANA_REG08_PLL_LOWCLKEN_MASK;

    expect(c->name, "initialize link", hal_dsi_init(MIPI_DSI, MIPI_DPHY_TX, &panel), IM_OK);
    expect(c->name, "command mode", MIPI_DSI->mode_cfg & 1U, 1U);

    *cmd_status = fifo_empty | DSI_CMD_PKT_STATUS_GEN_RD_CMD_BUSY_MASK;
    expect(c->name, "wait for the command engine",
           hal_dsi_enter_video_mode(MIPI_DSI, &panel), (uint32_t)IM_ERR_TIMEOUT);
    expect(c->name, "command mode when the command engine is busy", MIPI_DSI->mode_cfg & 1U, 1U);
    expect(c->name, "leave HLINE untouched when the command engine is busy", MIPI_DSI->vid_hline_time, 0U);

    *cmd_status = fifo_empty;
    *phy_status = idle_phy & ~DSI_PHY_STATUS_STOPSTATE0LANE_MASK;
    expect(c->name, "wait for the PHY instead of switching mid-packet",
           hal_dsi_enter_video_mode(MIPI_DSI, &panel), (uint32_t)IM_ERR_TIMEOUT);
    expect(c->name, "command mode when PHY is busy", MIPI_DSI->mode_cfg & 1U, 1U);
    expect(c->name, "leave HLINE untouched when the PHY is busy", MIPI_DSI->vid_hline_time, 0U);

    *phy_status = idle_phy;
    dpi_clock_reads = 0;
    expect(c->name, "enter video", hal_dsi_enter_video_mode(MIPI_DSI, &panel), IM_OK);
    expect(c->name, "video mode", MIPI_DSI->mode_cfg & 1U, 0U);
    expect(c->name, "host power", MIPI_DSI->pwr_up & 1U, 1U);
    expect(c->name, "PLL FBDIV",
           (MIPI_DPHY_TX->ana_reg04 & DPHY_TX_ANA_REG04_FBDIV_7_0_MASK) |
           ((MIPI_DPHY_TX->ana_reg03 & DPHY_TX_ANA_REG03_FBDIV_8_MASK) << 3U), c->fbdiv);
    expect(c->name, "PLL PREDIV", MIPI_DPHY_TX->ana_reg03 & DPHY_TX_ANA_REG03_PREDIV_MASK, 1U);
    expect(c->name, "PLL POSTDIV", MIPI_DPHY_TX->ana_reg1e & DPHY_TX_ANA_REG1E_POST_DIV_MASK, 1U);
    expect(c->name, "HLINE", MIPI_DSI->vid_hline_time & DSI_VID_HLINE_TIME_MASK, c->hline);
    expect(c->name, "HSA", MIPI_DSI->vid_hsa_time & DSI_VID_HSA_TIME_MASK, c->hsa);
    expect(c->name, "HBP", MIPI_DSI->vid_hbp_time & DSI_VID_HBP_TIME_MASK, c->hbp);
    expect(c->name, "video packet width", MIPI_DSI->vid_pkt_size & DSI_VID_PKT_SIZE_MASK, 480U);
    expect(c->name, "active height", MIPI_DSI->vid_vactive_lines & DSI_VID_VACTIVE_LINES_MASK, 854U);
    expect(c->name, "read DPI rate only when enabled", dpi_clock_reads, c->dpi_running);
    expect(c->name, "deinitialize link", hal_dsi_deinit(MIPI_DSI), IM_OK);
    puts(c->name);
}

static void *map_registers(uintptr_t address, size_t size)
{
    void *mapping = mmap((void *)address, size, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mapping == MAP_FAILED) {
        perror("map synthetic DSI registers");
        exit(EXIT_FAILURE);
    }
    if ((uintptr_t)mapping != address) {
        fprintf(stderr, "synthetic DSI registers must map at %#lx\n", (unsigned long)address);
        exit(EXIT_FAILURE);
    }
    return mapping;
}

int main(void)
{
    static const struct test_case cases[] = {
        {"50 Hz, real divided DPI clock", 50, 25806451, true, IM_OK, 63, 18, 109, 1117},
        {"50 Hz, DPI clock gated",        50, 25806451, false, IM_OK, 63, 17, 106, 1084},
        {"50 Hz, DPI clock read fails",   50, 25806451, true, IM_ERR_TIMEOUT, 63, 17, 106, 1084},
        {"50 Hz, DPI clock reads zero",   50, 0, true, IM_OK, 63, 17, 106, 1084},
        {"25 Hz, real divided DPI clock", 25, 13114754, true, IM_OK, 31, 17, 106, 1081},
    };

    void *dsi = map_registers(DSI_IOBASE, 4096);
    void *dphy = map_registers(DSI_PHY_IOBASE, 4096);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        test(&cases[i]);
    if (munmap(dsi, 4096) != 0 || munmap(dphy, 4096) != 0) {
        perror("release synthetic DSI registers");
        return EXIT_FAILURE;
    }
    puts("PASS: DSI selects timing with the programmed clocks.");
    return EXIT_SUCCESS;
}
