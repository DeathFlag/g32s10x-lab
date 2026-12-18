#include "squad_clocks.h"

#include "hal_cpm.h"
#include "ll_dpu.h"
#include "im_time.h"
#include "ll_cpm.h"

#include <stddef.h>

#if SQUAD_CLOCK_PROFILE < SQUAD_CLOCK_STOCK || SQUAD_CLOCK_PROFILE > SQUAD_CLOCK_BOTH_600
#error "SQUAD_CLOCK_PROFILE must be 0, 1, 2, 3 or 4"
#endif

#if defined(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0) || \
    defined(RATED_SPL_792_SELECTED)
#define SQUAD_SPL_792_SELECTED 1
#else
#define SQUAD_SPL_792_SELECTED 0
#endif

enum {
    MHZ = 1000000U,
    SWITCH_TIMEOUT_US = 20000U,
    RATED_792_V1_HZ = 792U * MHZ,
    RATED_792_L2_HZ = 396U * MHZ,
    RATED_792_V0_HZ = 396U * MHZ,
    RATED_792_BUS_HZ = 198U * MHZ,
    RATED_792_PERIPH_HZ = 99U * MHZ,
    RATED_792_PSRAM_HZ = 250U * MHZ,
    RATED_792_MPLL_HZ = 1000U * MHZ,
    RATED_792_LCD_HZ = 26400000U,
};

typedef struct {
    const char *name;
    uint16_t v1_mhz, l2_mhz, v0_mhz, apll_mhz;
} profile_t;

static const profile_t profiles[] = {
    [SQUAD_CLOCK_STOCK]      = {"stock",       800, 400, 400,  800},
    [SQUAD_CLOCK_BOTH_FAST]  = {"both-fast",  1000, 500, 500,  800},
    [SQUAD_CLOCK_WORKER_MAX] = {"worker-max", 1000, 500, 750, 1500},
    [SQUAD_CLOCK_BALANCED]   = {"balanced",   1200, 600, 500, 1200},
    [SQUAD_CLOCK_BOTH_600]   = {"both-600",   1200, 600, 600, 1200},
};

static int apply_result;
static int rollback_result;

static uint32_t rate(hal_cpm_id_t id)
{
    uint32_t hz = 0;
    return hal_cpm_clk_get_rate_hz(id, &hz) ? 0 : hz;
}

static bool using_parent(hal_cpm_id_t id, hal_cpm_id_t expected)
{
    hal_cpm_id_t current;
    return !hal_cpm_clk_get_parent(id, &current) && current == expected;
}

int squad_clocks_read(squad_clock_status_t *status)
{
    if (!status)
        return -1;
    *status = (squad_clock_status_t) {
        .profile = SQUAD_CLOCK_PROFILE,
        .name = profiles[SQUAD_CLOCK_PROFILE].name,
        .v1_hz = rate(HAL_CPM_ID_CLK_CCLK),
        .l2_hz = rate(HAL_CPM_ID_CLK_L2CLK),
        .v0_hz = rate(HAL_CPM_ID_CLK_CPU_V0),
        .apll_hz = rate(HAL_CPM_ID_CLK_APLL),
        .mpll_hz = rate(HAL_CPM_ID_CLK_MPLL),
        .psram_hz = rate(HAL_CPM_ID_CLK_CGU_PSRAM),
        .h1_hz = rate(HAL_CPM_ID_CLK_H1CLK),
        .h2_hz = rate(HAL_CPM_ID_CLK_H2CLK),
        .pclk_hz = rate(HAL_CPM_ID_CLK_PCLK),
        .hmclk_hz = rate(HAL_CPM_ID_CLK_HMCLK),
        .pmclk_hz = rate(HAL_CPM_ID_CLK_PMCLK),
        .sfc_hz = rate(HAL_CPM_ID_CLK_CGU_SFC),
        .lcd_hz = rate(HAL_CPM_ID_CLK_CGU_LCD),
        .lcd_mpll = using_parent(HAL_CPM_ID_CLK_CGU_LCD, HAL_CPM_ID_CLK_MPLL),
        .apply_rc = apply_result,
        .rollback_rc = rollback_result,
    };
    if (hal_cpm_clk_is_enabled(HAL_CPM_ID_GATE_LCD, &status->lcd_enabled))
        return -1;
    return status->v1_hz && status->l2_hz && status->v0_hz && status->sfc_hz ? 0 : -1;
}

static bool rated_792_domain(const squad_clock_status_t *status)
{
    return status->v1_hz == RATED_792_V1_HZ ||
           status->l2_hz == RATED_792_L2_HZ ||
           status->v0_hz == RATED_792_V0_HZ ||
           status->apll_hz == RATED_792_V1_HZ ||
           status->h1_hz == RATED_792_BUS_HZ ||
           status->h2_hz == RATED_792_BUS_HZ ||
           status->pclk_hz == RATED_792_PERIPH_HZ ||
           status->hmclk_hz == RATED_792_PERIPH_HZ ||
           status->pmclk_hz == RATED_792_PERIPH_HZ ||
           status->sfc_hz == RATED_792_PERIPH_HZ ||
           status->lcd_hz == RATED_792_LCD_HZ;
}

static bool rated_792_system(const squad_clock_status_t *status)
{
    return status->v1_hz == RATED_792_V1_HZ &&
           status->l2_hz == RATED_792_L2_HZ &&
           status->v0_hz == RATED_792_V0_HZ &&
           status->apll_hz == RATED_792_V1_HZ &&
           status->mpll_hz == RATED_792_MPLL_HZ &&
           status->psram_hz == RATED_792_PSRAM_HZ &&
           status->h1_hz == RATED_792_BUS_HZ &&
           status->h2_hz == RATED_792_BUS_HZ &&
           status->pclk_hz == RATED_792_PERIPH_HZ &&
           status->hmclk_hz == RATED_792_PERIPH_HZ &&
           status->pmclk_hz == RATED_792_PERIPH_HZ &&
           /* Cold boot before the first NAND access runs SFC at SCLK_A/5
            * (158.4 MHz); after the first access it is SCLK_A/8 (99 MHz). */
           (status->sfc_hz == RATED_792_PERIPH_HZ ||
            status->sfc_hz == 158400000U) &&
           using_parent(HAL_CPM_ID_CLK_CCLK, HAL_CPM_ID_CLK_SCLK_A) &&
           using_parent(HAL_CPM_ID_CLK_CPU_V0, HAL_CPM_ID_CLK_SCLK_A) &&
           using_parent(HAL_CPM_ID_CLK_H1CLK, HAL_CPM_ID_CLK_SCLK_A) &&
           using_parent(HAL_CPM_ID_CLK_H2CLK, HAL_CPM_ID_CLK_SCLK_A) &&
           using_parent(HAL_CPM_ID_CLK_HMCLK, HAL_CPM_ID_CLK_SCLK_A) &&
           using_parent(HAL_CPM_ID_CLK_CGU_SFC, HAL_CPM_ID_CLK_SCLK_A) &&
           using_parent(HAL_CPM_ID_CLK_SCLK_A, HAL_CPM_ID_CLK_APLL) &&
           using_parent(HAL_CPM_ID_CLK_CGU_PSRAM, HAL_CPM_ID_CLK_MPLL);
}

static bool rated_792_lcd(const squad_clock_status_t *status)
{
    return status->lcd_enabled &&
           status->lcd_hz == RATED_792_LCD_HZ &&
           !status->lcd_mpll &&
           using_parent(HAL_CPM_ID_CLK_CGU_LCD, HAL_CPM_ID_CLK_SCLK_A);
}

int squad_clocks_validate_panel(bool expect_mpll)
{
    const hal_cpm_id_t parent = expect_mpll ? HAL_CPM_ID_CLK_MPLL : HAL_CPM_ID_CLK_SCLK_A;
    const uint32_t expected = expect_mpll ? 1000U * MHZ / 39U : 800U * MHZ / 31U;
    bool gate_enabled = false, clock_enabled = false;
    squad_clock_status_t status;
    if (hal_cpm_clk_is_enabled(HAL_CPM_ID_GATE_LCD, &gate_enabled) || !gate_enabled ||
        hal_cpm_clk_is_enabled(HAL_CPM_ID_CLK_CGU_LCD, &clock_enabled) || !clock_enabled)
        return -1;
    const int read_ok = !squad_clocks_read(&status);
    if (SQUAD_SPL_792_SELECTED || (read_ok && rated_792_domain(&status))) {
        if (SQUAD_CLOCK_PROFILE != SQUAD_CLOCK_STOCK || expect_mpll ||
            !read_ok || !rated_792_system(&status) || !rated_792_lcd(&status))
            return -1;
        return 0;
    }
    return using_parent(HAL_CPM_ID_CLK_CGU_LCD, parent) &&
           rate(HAL_CPM_ID_CLK_CGU_LCD) == expected ? 0 : -1;
}

static int exact(hal_cpm_id_t id, uint32_t hz)
{
    if (!hz)
        return -1;
    if (rate(id) == hz)
        return 0;
    return hal_cpm_clk_set_rate_hz(id, hz) || rate(id) != hz ? -1 : 0;
}

static bool fixed_domains(const squad_clock_status_t *status, uint32_t expected_sfc)
{
    return status->mpll_hz == 1000U * MHZ && status->psram_hz == 250U * MHZ &&
           status->h1_hz == 200U * MHZ && status->h2_hz == 200U * MHZ &&
           status->pclk_hz == 100U * MHZ && status->hmclk_hz == 100U * MHZ &&
           status->pmclk_hz == 100U * MHZ && status->sfc_hz == expected_sfc &&
           using_parent(HAL_CPM_ID_CLK_CGU_PSRAM, HAL_CPM_ID_CLK_MPLL) &&
           using_parent(HAL_CPM_ID_CLK_SCLK_A, HAL_CPM_ID_CLK_APLL);
}

static bool matches(const squad_clock_status_t *status, const profile_t *profile)
{
    return status->v1_hz == profile->v1_mhz * MHZ &&
           status->l2_hz == profile->l2_mhz * MHZ &&
           status->v0_hz == profile->v0_mhz * MHZ &&
           status->apll_hz == profile->apll_mhz * MHZ;
}

static int wait_divider(uint32_t mask);

static int cpu_pair(hal_cpm_id_t parent)
{
    const unsigned cdiv=1U,l2div=2U;
    const uint32_t busy = 1U << CPCSR_CDIV_BUSY_BIT;
    const uint32_t update = 1U << CPCCR_CPU_CE_BIT;
    const uint32_t source = parent == HAL_CPM_ID_CLK_MPLL ?
        CPM_MAIN_SRC_MPLL : CPM_MAIN_SRC_SCLK_A;
    const uint32_t parent_hz = rate(parent);
    if (!parent_hz || cdiv == 0 || l2div % cdiv || l2div / cdiv > 4 ||
        wait_divider(busy))
        return -1;

    /* Change both dividers in one register transaction. The manual allows
       only CCLK/L2 ratios of 1 through 4 during a transition. */
    const uint32_t clear = CPCCR_CPU_SRC_MASK | CPCCR_CCLK_DIV_MASK |
        CPCCR_L2CLK_DIV_MASK | update;
    const uint32_t base = CPM->cpccr & ~clear;
    const uint32_t pair = (source << CPCCR_CPU_SRC_SHIFT) |
        ((cdiv - 1U) << CPCCR_CCLK_DIV_SHIFT) |
        ((l2div - 1U) << CPCCR_L2CLK_DIV_SHIFT);
    CPM->cpccr = base | pair | update;
    if (wait_divider(busy))
        return -1;
    return !hal_cpm_clk_refresh_all() && rate(HAL_CPM_ID_CLK_CCLK) == parent_hz / cdiv &&
           rate(HAL_CPM_ID_CLK_L2CLK) == parent_hz / l2div ? 0 : -1;
}

static int route_clock(hal_cpm_id_t id, hal_cpm_id_t parent, unsigned staging_div, uint32_t target)
{
    hal_cpm_id_t current;
    if (hal_cpm_clk_get_parent(id, &current))
        return -1;
    if (current != parent &&
        (exact(id, rate(current) / staging_div) || hal_cpm_clk_set_parent(id, parent)))
        return -1;
    return using_parent(id, parent) ? exact(id, target) : -1;
}

static int wait_divider(uint32_t mask)
{
    const uint32_t start = (uint32_t)sys_time_get_us();
    while (CPM->cpcsr & mask)
        if ((uint32_t)sys_time_get_us() - start > SWITCH_TIMEOUT_US)
            return -1;
    return 0;
}

static int route_h2_pclk(hal_cpm_id_t parent)
{
    const uint32_t busy = 1U << CPCSR_H2DIV_BUSY_BIT;
    const uint32_t update = 1U << CPCCR_H2_P_CE_BIT;
    const uint32_t parent_hz = rate(parent);
    const uint32_t source = parent == HAL_CPM_ID_CLK_MPLL ? CPM_MAIN_SRC_MPLL : CPM_MAIN_SRC_SCLK_A;
    if (!parent_hz || parent_hz % (200U * MHZ) || wait_divider(busy))
        return -1;
    const uint32_t ahb_div = parent_hz / (200U * MHZ), apb_div = ahb_div * 2U;
    if (apb_div > 16U)
        return -1;

    /* The two dividers and their common source change atomically, preserving
     * the documented H2:PCLK ratio through the APLL handover. */
    const uint32_t clear = CPCCR_H2_P_SRC_MASK | CPCCR_H2CLK_DIV_MASK | CPCCR_PCLK_DIV_MASK | update;
    const uint32_t control = CPM->cpccr & ~clear;
    CPM->cpccr = control | update | (source << CPCCR_H2_P_SRC_SHIFT) |
                 ((ahb_div - 1U) << CPCCR_H2CLK_DIV_SHIFT) |
                 ((apb_div - 1U) << CPCCR_PCLK_DIV_SHIFT);
    return !wait_divider(busy) && !hal_cpm_clk_refresh_all() && using_parent(HAL_CPM_ID_CLK_H2CLK, parent) &&
           rate(HAL_CPM_ID_CLK_H2CLK) == 200U * MHZ && rate(HAL_CPM_ID_CLK_PCLK) == 100U * MHZ ?
           0 : -1;
}

static int route_buses(hal_cpm_id_t h1, hal_cpm_id_t h2, hal_cpm_id_t hm, hal_cpm_id_t sfc,
                       uint32_t sfc_hz)
{
    /* These staging divisors keep the buses at or below their nominal rates
       while DPU and peripheral clients are still idle. */
    return route_clock(HAL_CPM_ID_CLK_H1CLK, h1, 5U, 200U * MHZ) ||
           route_h2_pclk(h2) ||
           route_clock(HAL_CPM_ID_CLK_HMCLK, hm, 10U, 100U * MHZ) ||
           route_clock(HAL_CPM_ID_CLK_CGU_SFC, sfc, (1000U * MHZ) / sfc_hz, sfc_hz) ? -1 : 0;
}

static int tune_apll(uint32_t hz)
{
    if (exact(HAL_CPM_ID_CLK_APLL, hz) || hal_cpm_clk_refresh_all())
        return -1;
    const uint32_t start = (uint32_t)sys_time_get_us();
    while (!ll_cpm_pll_is_locked(&CPM->cpapcr))
        if ((uint32_t)sys_time_get_us() - start > SWITCH_TIMEOUT_US)
            return -1;
    return 0;
}

typedef struct {
    hal_cpm_id_t cpu, v0, h1, h2, hm, sfc;
} clock_parents_t;

static bool nominal_parent(hal_cpm_id_t id)
{
    return id == HAL_CPM_ID_CLK_SCLK_A || id == HAL_CPM_ID_CLK_MPLL;
}

static int snapshot_parents(clock_parents_t *parents)
{
    if (hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CCLK, &parents->cpu) ||
        hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CPU_V0, &parents->v0) ||
        hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_H1CLK, &parents->h1) ||
        hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_H2CLK, &parents->h2) ||
        hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_HMCLK, &parents->hm) ||
        hal_cpm_clk_get_parent(HAL_CPM_ID_CLK_CGU_SFC, &parents->sfc))
        return -1;
    return parents->cpu == HAL_CPM_ID_CLK_SCLK_A && parents->v0 == HAL_CPM_ID_CLK_SCLK_A &&
           nominal_parent(parents->h1) && nominal_parent(parents->h2) &&
           nominal_parent(parents->hm) && nominal_parent(parents->sfc) ? 0 : -1;
}

static int park_compute(void)
{
    return cpu_pair(HAL_CPM_ID_CLK_MPLL) ||
           route_clock(HAL_CPM_ID_CLK_CPU_V0, HAL_CPM_ID_CLK_MPLL, 4U, 500U * MHZ) ? -1 : 0;
}

static int apply_profile(const profile_t *profile, uint32_t sfc_hz)
{
    const hal_cpm_id_t mpll = HAL_CPM_ID_CLK_MPLL;
    squad_clock_status_t current;
    if (park_compute()) return -21;
    if (profile->apll_mhz != 800) {
        if (route_buses(mpll,mpll,mpll,mpll,sfc_hz)) return -22;
        if (squad_clocks_read(&current) || !fixed_domains(&current,sfc_hz)) return -23;
        if (tune_apll(profile->apll_mhz*MHZ)) return -24;
        if (profile->v1_mhz!=1000 && cpu_pair(HAL_CPM_ID_CLK_SCLK_A)) return -25;
        if (profile->v0_mhz!=500 && route_clock(HAL_CPM_ID_CLK_CPU_V0,HAL_CPM_ID_CLK_SCLK_A,4U,profile->v0_mhz*MHZ)) return -26;
    }
    return !squad_clocks_read(&current) && fixed_domains(&current,sfc_hz) && matches(&current,profile)?0:-27;
}

static int restore_stock(const clock_parents_t *original, uint32_t sfc_hz, bool buses_touched)
{
    if (rate(HAL_CPM_ID_CLK_APLL) != 800U * MHZ &&
        (park_compute() || tune_apll(800U * MHZ)))
        return -1;
    if (cpu_pair(original->cpu) ||
        route_clock(HAL_CPM_ID_CLK_CPU_V0, original->v0, 4U, 400U * MHZ))
        return -1;
    if (buses_touched && route_buses(original->h1, original->h2, original->hm, original->sfc, sfc_hz))
        return -1;
    squad_clock_status_t current;
    return !squad_clocks_read(&current) && fixed_domains(&current, sfc_hz) &&
           matches(&current, &profiles[SQUAD_CLOCK_STOCK]) ? 0 : -1;
}

int squad_clocks_apply(void)
{
    const profile_t *profile = &profiles[SQUAD_CLOCK_PROFILE];
    squad_clock_status_t initial;
    clock_parents_t parents;
    rollback_result = 0;
    apply_result = -1;
    if (squad_clocks_read(&initial)) return apply_result=-11;
    if (SQUAD_SPL_792_SELECTED || rated_792_domain(&initial)) {
        /* The 792 rated system is read-only: return before any legacy switch,
         * adjustment or rollback path can run. The LCD domain is not yet
         * initialized here and is validated later by validate_panel(). */
        if (!rated_792_system(&initial) || SQUAD_CLOCK_PROFILE != SQUAD_CLOCK_STOCK)
            return apply_result = -17;
        return apply_result = 0;
    }
    if (initial.sfc_hz!=50U*MHZ && initial.sfc_hz!=100U*MHZ) return apply_result=-12;
    if (!fixed_domains(&initial,initial.sfc_hz)) return apply_result=-13;
    if (matches(&initial,profile)) return apply_result=0;
    if (initial.lcd_enabled && (ll_dpu_get_status(DPU)&DPU_STATUS_WORKING_MASK)) return apply_result=-14;
    if (!matches(&initial,&profiles[SQUAD_CLOCK_STOCK])) return apply_result=-15;
    if (snapshot_parents(&parents)) return apply_result=-16;
    apply_result = apply_profile(profile, initial.sfc_hz);
    if (apply_result)
        rollback_result = restore_stock(&parents, initial.sfc_hz, profile->apll_mhz != 800);
    return apply_result;
}
