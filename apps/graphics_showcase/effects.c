#include "effects.h"

#ifndef SHOWCASE_FX_HOST
#include "im_time.h"
#include "gfx_device.h"
#endif

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum {
    GRID = 32,
    FIELD_SIZE = GRID * GRID,
    CELL = 15,
    FIELD_HEIGHT = GRID * CELL,
    MIN_LUMA = 9,
};

struct fx_state {
    showcase_fx_light_t lights[SHOWCASE_FX_MAX_LIGHTS];
    unsigned count;
    uint32_t phase;
    _Alignas(64) uint8_t field[FIELD_SIZE];
    uint8_t cpu_output[FIELD_SIZE];
    int top;
    unsigned left, right, first, last;
    unsigned seeded;
    showcase_fx_stats_t stats;
#ifndef SHOWCASE_FX_HOST
    _Alignas(64) uint8_t tnpu_input[FIELD_SIZE];
    _Alignas(64) uint8_t tnpu_output[FIELD_SIZE];
    uint64_t ticket;
    gfx_context_t engine;
    unsigned acquired, current_ticket;
#endif
};

static struct fx_state fx;

static uint32_t now_us(void)
{
#ifndef SHOWCASE_FX_HOST
    return (uint32_t)sys_time_get_us();
#else
    return 0;
#endif
}

static unsigned min_u(unsigned a, unsigned b) { return a < b ? a : b; }
static unsigned max_u(unsigned a, unsigned b) { return a > b ? a : b; }

static uint16_t add565(uint16_t dst, unsigned r, unsigned g, unsigned b)
{
    r = min_u(31, r + (dst >> 11));
    g = min_u(63, g + ((dst >> 5) & 63U));
    b = min_u(31, b + (dst & 31U));
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void apply_tint(uint16_t *pixel, unsigned level, unsigned warm)
{
    if (warm)
        *pixel = add565(*pixel, (level * 24U) >> 8, (level * 23U) >> 8,
                        (level * 6U) >> 8);
    else
        *pixel = add565(*pixel, (level * 8U) >> 8, (level * 30U) >> 8,
                        (level * 24U) >> 8);
}

void showcase_fx_background(uint16_t *pixels, unsigned stride, uint32_t phase)
{
    showcase_fx_background_damage(pixels, stride, phase, NULL);
}

void showcase_fx_background_damage(uint16_t *pixels, unsigned stride, uint32_t phase,
                                   graphics565_damage_t *damage)
{
    if (!pixels || stride < SHOWCASE_FX_WIDTH)
        return;
    for (unsigned i = 0; i < 26U; ++i) {
        const uint32_t salt = (i + 1U) * UINT32_C(0x9e3779b9);
        const unsigned travel = (phase * (2U + (i & 3U)) + (salt >> 9)) %
            (SHOWCASE_FX_HEIGHT * 4U);
        const unsigned y = travel / 4U;
        const unsigned offset = ((salt >> 17) & 127U);
        const unsigned skew = travel / (48U + (i & 3U) * 8U);
        /* Keep dust out of the central silhouette. The drawn 3D geometry can
         * still occlude it when the camera moves out toward the edges. */
        const unsigned x = (i & 1U) ? offset + skew : 478U - offset - skew;
        const unsigned fade = min_u(63U, min_u(y, 853U - y));
        const unsigned shimmer = ((phase / 3U + offset) & 31U);
        const unsigned signal = (fade * (12U + min_u(shimmer, 31U - shimmer))) >> 4;
        if (signal < 24U)
            continue;
        uint16_t *const dot = pixels + (size_t)y * stride + x;
        apply_tint(dot, signal, (i & 7U) == 1);
        const bool trail = (i & 3U) == 0 && y > 1;
        if (trail) {
            apply_tint(dot - stride, signal / 2U, 0);
            apply_tint(dot - 2U * stride + 1, signal / 4U, 0);
        }
        if (damage) {
            const graphics565_rect_t rect = trail ?
                (graphics565_rect_t){x, y - 2U, 2, 3} : (graphics565_rect_t){x, y, 1, 1};
            graphics565_damage_add(damage, rect, SHOWCASE_FX_WIDTH, SHOWCASE_FX_HEIGHT);
        }
    }
}

static void splat_cell(unsigned x, unsigned y, unsigned level)
{
    if (!level || x >= GRID || y >= GRID)
        return;
    uint8_t *const sample = fx.field + y * GRID + x;
    *sample = (uint8_t)min_u(31, *sample + level);
    if (!fx.seeded) {
        fx.left = fx.right = x;
        fx.first = fx.last = y;
        fx.seeded = 1;
    } else {
        fx.left = min_u(fx.left, x);
        fx.right = max_u(fx.right, x);
        fx.first = min_u(fx.first, y);
        fx.last = max_u(fx.last, y);
    }
}

static void splat_lights(void)
{
    int total_y = 0;
    unsigned n = 0;
    for (unsigned i = 0; i < fx.count; ++i) {
        const showcase_fx_light_t *const light = &fx.lights[i];
        if (light->strength && light->y >= 0 && light->y < SHOWCASE_FX_HEIGHT) {
            total_y += light->y;
            ++n;
        }
    }
    if (!n)
        return;
    const int origin = total_y / (int)n - FIELD_HEIGHT / 2;
    /* Shift by whole cells, so motion cannot make a light jump at window shifts. */
    fx.top = origin < 0 ? 0 : (int)min_u((unsigned)origin,
        SHOWCASE_FX_HEIGHT - FIELD_HEIGHT) / CELL * CELL;
    /* Keep the existing integer weights. Use fixed aligned spans rather
     * than the byte-at-a-time target libc for the small light field. */
    _Static_assert(FIELD_SIZE % 16 == 0,"light field alignment");
    for (size_t i=0; i<FIELD_SIZE; i+=16)
        __builtin_memset(__builtin_assume_aligned(fx.field+i,16),0,16);
    for (unsigned i = 0; i < fx.count; ++i) {
        const showcase_fx_light_t *const light = &fx.lights[i];
        const int y = light->y - fx.top;
        if (!light->strength || light->x < 0 || light->x >= SHOWCASE_FX_WIDTH ||
            y < 0 || y >= FIELD_HEIGHT)
            continue;
        const unsigned x = (unsigned)light->x;
        const unsigned cell_x = x / CELL, cell_y = (unsigned)y / CELL;
        const unsigned frac_x = x % CELL, frac_y = (unsigned)y % CELL;
        const unsigned w0 = CELL - frac_x, h0 = CELL - frac_y;
        const unsigned level = (light->strength + 8U) / 12U;
        splat_cell(cell_x, cell_y, (level * w0 * h0 + 112U) / 225U);
        splat_cell(cell_x + 1U, cell_y, (level * frac_x * h0 + 112U) / 225U);
        splat_cell(cell_x, cell_y + 1U, (level * w0 * frac_y + 112U) / 225U);
        splat_cell(cell_x + 1U, cell_y + 1U, (level * frac_x * frac_y + 112U) / 225U);
    }
    if (fx.seeded) {
        fx.left = fx.left ? fx.left - 1U : 0;
        fx.right = min_u(GRID - 1U, fx.right + 1U);
        fx.first = fx.first ? fx.first - 1U : 0;
        fx.last = min_u(GRID - 1U, fx.last + 1U);
    }
}

static void reference_filter(void)
{
    static const unsigned weights[3] = {1, 2, 1};
    memset(fx.cpu_output, 128, sizeof(fx.cpu_output));
    for (int y = (int)fx.first; y <= (int)fx.last; ++y) {
        for (int x = (int)fx.left; x <= (int)fx.right; ++x) {
            unsigned sum = 128;
            for (int dy = -1; dy <= 1; ++dy) {
                if (y + dy < 0 || y + dy >= GRID)
                    continue;
                for (int dx = -1; dx <= 1; ++dx)
                    if (x + dx >= 0 && x + dx < GRID)
                        sum += fx.field[(y + dy) * GRID + x + dx] *
                            weights[dy + 1] * weights[dx + 1];
            }
            fx.cpu_output[y * GRID + x] = (uint8_t)min_u(sum, 255U);
        }
    }
}

#ifndef SHOWCASE_FX_HOST
static const gfx_job_t glow_filter = {
    .op=GFX_FILTER3, .backend=GFX_AUTO,
    .input={GFX_FMT_A8,GRID,GRID,{{fx.tnpu_input,FIELD_SIZE,GRID}}},
    .output={GFX_FMT_A8,GRID,GRID,{{fx.tnpu_output,FIELD_SIZE,GRID}}},
    .kernel={1,2,1,2,4,2,1,2,1},
};
#endif

void showcase_fx_begin(const showcase_fx_light_t *lights, unsigned count, uint32_t phase,
                       showcase_fx_backend_t backend)
{
    fx.phase = phase;
    fx.seeded = 0;
    fx.count = lights ? min_u(count, SHOWCASE_FX_MAX_LIGHTS) : 0;
    memset(&fx.stats, 0, sizeof(fx.stats));
    fx.stats.light_count = fx.count;
    if (fx.count) {
        memcpy(fx.lights, lights, fx.count * sizeof(*lights));
        splat_lights();
    }

#ifndef SHOWCASE_FX_HOST
    fx.current_ticket = 0;
    if (backend != SHOWCASE_FX_ACCEL)
        return;
    if (fx.ticket) {
        const int state = gfx_cancel(&fx.engine,fx.ticket);
        if (state != GFX_OK) {
            fx.stats.tnpu_missed = fx.seeded;
            return;
        }
        fx.ticket = 0;
    }
    if (!fx.seeded)
        return;
    const uint32_t start = now_us();
    if (!fx.acquired)
        fx.acquired = gfx_open(&fx.engine,NULL) == 0;
    if (fx.acquired) {
        /* The device owns this separate staging area until completion. */
        for (size_t i=0; i<FIELD_SIZE; i+=16)
            __builtin_memcpy(__builtin_assume_aligned(fx.tnpu_input+i,16),
                             __builtin_assume_aligned(fx.field+i,16),16);
        if (gfx_submit(&fx.engine,&glow_filter, &fx.ticket) == 0)
            fx.current_ticket = 1;
        else
            fx.ticket = 0;
    }
    fx.stats.submit_us = now_us() - start;
    fx.stats.tnpu_missed = !fx.current_ticket;
#else
    (void)backend;
#endif
}

/* Signed linear interpolation at pixel centers with an integer per-span step.
 * The neighbouring tile contributes one cell outside the filter support. */
static void halo(uint16_t *pixels, unsigned stride, const uint8_t *filtered,
                 graphics565_damage_t *damage)
{
    unsigned changed = 0;
    const unsigned sx = fx.left ? fx.left - 1U : 0U;
    const unsigned sy = fx.first ? fx.first - 1U : 0U;
    for (unsigned row = sy; row <= fx.last; ++row) {
        const unsigned below = min_u(row + 1U, GRID - 1U);
        for (unsigned x = sx; x <= fx.right; ++x) {
            const unsigned after = min_u(x + 1U, GRID - 1U);
            const int a = filtered[row * GRID + x] - 128;
            const int b = filtered[row * GRID + after] - 128;
            const int c = filtered[below * GRID + x] - 128;
            const int d = filtered[below * GRID + after] - 128;
            if (max_u(max_u((unsigned)a, (unsigned)b), max_u((unsigned)c, (unsigned)d)) <
                MIN_LUMA)
                continue;
            uint16_t *line = pixels + ((size_t)fx.top + row * CELL) * stride + x * CELL;
            int left = a * 256;
            int right = b * 256;
            const int advance_left = (c - a) * 256 / CELL;
            const int advance_right = (d - b) * 256 / CELL;
            for (unsigned yy = 0; yy < CELL; ++yy, line += stride) {
                const int step = (right - left) / CELL;
                if (max_u((unsigned)left, (unsigned)right) >= MIN_LUMA * 256U) {
                    int value = left;
                    for (unsigned xx = 0; xx < CELL; ++xx, value += step) {
                        const unsigned strength = (unsigned)(value + 128) >> 8;
                        if (strength >= MIN_LUMA) {
                            line[xx] = add565(line[xx], (strength * 7U) >> 7,
                                (strength * 20U) >> 7, (strength * 13U) >> 7);
                            ++changed;
                        }
                    }
                }
                left += advance_left;
                right += advance_right;
            }
        }
    }
    fx.stats.active_pixels = changed;
    if (damage && changed) {
        const graphics565_rect_t rect = {
            .x = sx * CELL,
            .y = (unsigned)fx.top + sy * CELL,
            .width = (fx.right - sx + 1U) * CELL,
            .height = (fx.last - sy + 1U) * CELL,
        };
        graphics565_damage_add(damage, rect, SHOWCASE_FX_WIDTH, SHOWCASE_FX_HEIGHT);
    }
}

static void flare(uint16_t *pixels, unsigned stride, const showcase_fx_light_t *light,
                  graphics565_damage_t *damage)
{
    if (light->strength < 64U)
        return;
    const unsigned phase = (fx.phase + (unsigned)light->x * 3U) & 63U;
    const unsigned pulse = 32U + min_u(phase, 63U - phase) / 2U;
    const unsigned peak = light->strength * pulse / 47U;
    const int reach = 2 + (int)(peak / 24U);
    const int radius_y = peak >= 155U ? 2 : 1;
    if (damage) {
        const int left = light->x - reach > 0 ? light->x - reach : 0;
        const int top = light->y - radius_y > 0 ? light->y - radius_y : 0;
        const int right = light->x + reach + 1;
        const int bottom = light->y + radius_y + 1;
        if (right > left && bottom > top) {
            const graphics565_rect_t rect = {
                .x = (unsigned)left, .y = (unsigned)top,
                .width = (unsigned)(right - left), .height = (unsigned)(bottom - top),
            };
            graphics565_damage_add(damage, rect, SHOWCASE_FX_WIDTH, SHOWCASE_FX_HEIGHT);
        }
    }
    for (int dy = -radius_y; dy <= radius_y; ++dy) {
        const int y = (int)light->y + dy;
        if (y < 0 || y >= SHOWCASE_FX_HEIGHT)
            continue;
        const int radius = reach - 2 * (dy < 0 ? -dy : dy);
        const unsigned center = dy == 0 ? peak : peak / (unsigned)(2 + (dy < 0 ? -dy : dy));
        if (radius < 1)
            continue;
        for (int dx = -radius; dx <= radius; ++dx) {
            const int x = (int)light->x + dx;
            if (x >= 0 && x < SHOWCASE_FX_WIDTH) {
                const unsigned dist = (unsigned)(dx < 0 ? -dx : dx);
                const unsigned intensity = center * ((unsigned)radius - dist) / (unsigned)radius;
                apply_tint(pixels + (size_t)y * stride + (unsigned)x, intensity, light->warm);
            }
        }
    }
}

void showcase_fx_finish(uint16_t *pixels, unsigned stride, showcase_fx_stats_t *stats)
{
    showcase_fx_finish_damage(pixels, stride, stats, NULL);
}

void showcase_fx_finish_damage(uint16_t *pixels, unsigned stride, showcase_fx_stats_t *stats,
                               graphics565_damage_t *damage)
{
    const uint32_t start = now_us();
    const uint8_t *filtered = NULL;
#ifndef SHOWCASE_FX_HOST
    if (fx.current_ticket) {
        gfx_result_t result;
        const int result_code = gfx_poll(&fx.engine,fx.ticket, &result);
        if (result_code != GFX_PENDING)
            fx.ticket = 0;
        if (result_code == 0) {
            filtered = fx.tnpu_output;
            fx.stats.tnpu_completed = result.backend == GFX_TNPU;
            fx.stats.tnpu_missed = !fx.stats.tnpu_completed;
            fx.stats.reason = result.reason;
        } else
            fx.stats.tnpu_missed = 1;
        fx.stats.collect_us = now_us() - start;
    }
#endif
    if (pixels && stride >= SHOWCASE_FX_WIDTH) {
        if (fx.seeded) {
            if (!filtered) {
                reference_filter();
                filtered = fx.cpu_output;
            }
            halo(pixels, stride, filtered, damage);
            fx.stats.tnpu_applied = fx.stats.tnpu_completed && fx.stats.active_pixels != 0;
        }
        for (unsigned i = 0; i < fx.count; ++i)
            flare(pixels, stride, &fx.lights[i], damage);
    }
    fx.stats.composite_us = now_us() - start - fx.stats.collect_us;
    if (stats)
        *stats = fx.stats;
}

int showcase_fx_shutdown(void)
{
#ifndef SHOWCASE_FX_HOST
    if (fx.ticket) {
        const int state = gfx_cancel(&fx.engine,fx.ticket);
        if (state != GFX_OK)
            return state;
        fx.ticket = 0;
        fx.current_ticket = 0;
    }
    if (fx.acquired) {
        const int state = gfx_close(&fx.engine);
        if (state)
            return state;
        fx.acquired = 0;
    }
#endif
    return 0;
}
