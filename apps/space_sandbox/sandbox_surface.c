#include "sandbox_surface.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

_Static_assert(sizeof(sb_surface_cell_t) == 4u, "surface cell layout");

static uint32_t s_revision;

static int clampi(int n, int lo, int hi)
{
    return n < lo ? lo : n > hi ? hi : n;
}

static unsigned positive_byte(int value)
{
    return (unsigned)clampi(value, 0, 255);
}

static unsigned ocean_at(const sb_texture_t *earth, unsigned x, unsigned y)
{
    if (!earth || !earth->pixels || !earth->width || !earth->height)
        return 0;
    unsigned water = 0;
    /* Average the original Earth albedo over the grid cell. White cloud and
     * ice pixels don't classify as water, but the surrounding water does. */
    for (unsigned j = 0; j < 3u; ++j) {
        const float v = ((float)y + ((float)j - 1.0f) * .30f) / (SB_SURFACE_HEIGHT - 1u);
        for (unsigned i = 0; i < 3u; ++i) {
            const float u = ((float)x + ((float)i - 1.0f) * .30f) / SB_SURFACE_WIDTH;
            const uint16_t color = sb_texture_sample(earth, u, v);
            const unsigned r = color >> 11, g = (color >> 5) & 63u, b = color & 31u;
            water += b > r + 3u && b * 2u > g + 3u;
        }
    }
    return (water * 255u + 4u) / 9u;
}

void sb_surface_water_map(uint8_t map[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH],
                          const sb_texture_t *earth)
{
    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
        for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x)
            map[y][x] = (uint8_t)ocean_at(earth, x, y);
}

void sb_surface_attach(sb_surface_pool_t *pool, sb_surface_grid_t *memory,
                       unsigned capacity, const uint8_t (*earth)[SB_SURFACE_WIDTH])
{
    *pool = (sb_surface_pool_t){.grid = memory, .capacity = capacity, .earth = earth};
    for (unsigned i = 0; i < capacity; ++i)
        memory[i].body_id = 0;
}

const sb_surface_grid_t *sb_surface_get(const sb_surface_pool_t *pool, uint32_t body)
{
    for (unsigned i = 0; i < pool->capacity; ++i)
        if (pool->grid[i].body_id == body && body)
            return &pool->grid[i];
    return NULL;
}

sb_surface_grid_t *sb_surface_claim(sb_surface_pool_t *pool, uint32_t body,
                                    int atmospheric, int terrestrial)
{
    if (!body)
        return NULL;
    sb_surface_grid_t *free_grid = NULL;
    for (unsigned i = 0; i < pool->capacity; ++i) {
        sb_surface_grid_t *grid = &pool->grid[i];
        if (grid->body_id == body)
            return grid;
        if (!grid->body_id && !free_grid)
            free_grid = grid;
    }
    if (!free_grid)
        return NULL;

    memset(free_grid, 0, sizeof(*free_grid));
    free_grid->body_id = body;
    free_grid->revision = ++s_revision;
    free_grid->atmospheric = (uint8_t)atmospheric;
    free_grid->terrestrial = (uint8_t)terrestrial;
    if (terrestrial && pool->earth)
        for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
            for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x)
                free_grid->cell[y][x].water = pool->earth[y][x];
    return free_grid;
}

void sb_surface_release(sb_surface_pool_t *pool, uint32_t body)
{
    for (unsigned i = 0; i < pool->capacity; ++i)
        if (pool->grid[i].body_id == body)
            pool->grid[i].body_id = 0;
}

static void add_scorch(sb_surface_cell_t *cell, unsigned dose)
{
    /* Char covers the remaining surface. Repeated contacts can darken the
     * same cell without clipping a broad patch to one flat color. */
    const unsigned remaining = 255u - cell->scorch;
    cell->scorch += (uint8_t)((remaining * dose + 127u) / (255u + dose));
}

static unsigned vaporize(sb_surface_cell_t *cell, unsigned demand)
{
    const unsigned evaporated = demand < cell->water ? demand : cell->water;
    cell->water -= (uint8_t)evaporated;
    add_scorch(cell, evaporated >> 1);
    return evaporated;
}

static float smooth_unit(float x)
{
    const float t = fminf(1.0f, fmaxf(0.0f, x));
    return t * t * (3.0f - 2.0f * t);
}

unsigned sb_surface_deposit(sb_surface_grid_t *grid, float u, float v,
                             float angular_radius, float cut, float heat)
{
    if (!grid || !isfinite(u) || !isfinite(v) || !(angular_radius > 0.0f))
        return 0;

    v = fminf(1.0f, fmaxf(0.0f, v));
    angular_radius = fminf(3.14159265f, angular_radius);
    const float center_x = (u - floorf(u)) * SB_SURFACE_WIDTH;
    const float center_y = v * (SB_SURFACE_HEIGHT - 1u);
    const float y_radius = fmaxf(1.0f, angular_radius * ((SB_SURFACE_HEIGHT - 1u) / 3.14159265f));
    const float latitude = 3.14159265f * (.5f - v);
    const float x_radius = fminf(32.0f, fmaxf(1.0f, angular_radius * (SB_SURFACE_WIDTH / 6.28318531f)
                                              / fmaxf(.12f, fabsf(cosf(latitude)))));
    const float inverse_x = 1.0f / x_radius, inverse_y = 1.0f / y_radius;
    const int first_x = (int)floorf(center_x - x_radius * 1.24f);
    const int end_x = first_x + clampi((int)ceilf(2.48f * x_radius) + 2, 1, SB_SURFACE_WIDTH);
    const int first_y = clampi((int)floorf(center_y - y_radius * 1.24f), 0, SB_SURFACE_HEIGHT - 1);
    const int last_y = clampi((int)ceilf(center_y + y_radius * 1.24f), 0, SB_SURFACE_HEIGHT - 1);
    unsigned vapor = 0;
    for (int y = first_y; y <= last_y; ++y) {
        const float dy = (y - center_y) * inverse_y;
        for (int i = first_x; i < end_x; ++i) {
            const unsigned x = (unsigned)i & (SB_SURFACE_WIDTH - 1u);
            float dx = i - center_x;
            if (dx < -32.0f) dx += SB_SURFACE_WIDTH;
            if (dx > 32.0f) dx -= SB_SURFACE_WIDTH;
            dx *= inverse_x;
            const unsigned grain = ((x * 23u + (unsigned)y * 97u) ^ (x * (unsigned)y * 13u)) & 15u;
            const float q = (dx * dx + dy * dy) * (.93f + .010f * (float)grain);
            if (q >= 1.33f)
                continue;
            const float bowl = smooth_unit(1.0f - q);
            const float rim = smooth_unit(1.0f - 2.44f * fabsf(q - .92f));
            const int energy = (int)(heat * (.93f * bowl + .07f * rim) + .5f);
            sb_surface_cell_t *cell = &grid->cell[y][x];
            if (grid->atmospheric) {
                cell->elev = 0;
                cell->scorch = (uint8_t)positive_byte(cell->scorch + (energy + 1) / 2);
            } else {
                float relief = cut * (.43f * rim - bowl);
                const float same_sign = relief < 0.0f ? -cell->elev : cell->elev;
                relief *= (127.0f - fmaxf(0.0f, same_sign)) * (1.0f / 127.0f);
                cell->elev = (int8_t)clampi(cell->elev + (int)(relief + (relief < 0.0f ? -.5f : .5f)), -127, 127);
                const float skirt = smooth_unit(1.0f - q / 1.33f);
                add_scorch(cell, (unsigned)(.22f * (float)energy + .065f * heat * skirt + .5f));
            }
            cell->heat = (uint8_t)positive_byte(cell->heat + energy);
            if (cell->heat > 94u && cell->water && energy > 0) {
                const float boil = smooth_unit(((float)cell->heat - 94.0f) / 65.0f);
                vapor += vaporize(cell, (unsigned)(2.15f * energy * boil + .5f));
            }
            if (cell->heat) {
                grid->hot[y] |= (uint16_t)(1u << (x >> 2));
                grid->active_heat = 1;
            }
            if (cell->elev || cell->heat || cell->scorch)
                grid->marked[y] |= (uint16_t)(1u << (x >> 2));
        }
    }
    grid->air_age = 0.0f;
    grid->revision = ++s_revision;
    return vapor;
}

static void drift_atmosphere(sb_surface_grid_t *grid, float seconds)
{
    grid->air_age += seconds;
    if (grid->air_age >= SB_SURFACE_AIR_LIFETIME) {
        grid->body_id = 0;
        return;
    }

    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y) {
        if (!grid->marked[y])
            continue;
        /* Alternating jets. A weighted upwind update both advects the smoke
         * and lengthens it as neighboring latitudes travel at different rates. */
        const unsigned toward = (y / 6u & 1u) ? 1u : SB_SURFACE_WIDTH - 1u;
        const int flow = 2 + (int)((y % 6u) * (5u - y % 6u));
        sb_surface_cell_t old[SB_SURFACE_WIDTH];
        memcpy(old, grid->cell[y], sizeof(old));
        uint16_t marked = 0;
        for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x) {
            const sb_surface_cell_t from = old[(x + toward) & (SB_SURFACE_WIDTH - 1u)];
            sb_surface_cell_t *cell = &grid->cell[y][x];
            const int smoke = old[x].scorch + (flow * ((int)from.scorch - old[x].scorch) >> 5);
            const int heat = old[x].heat + (flow * ((int)from.heat - old[x].heat) >> 5);
            cell->elev = 0;
            cell->scorch = (uint8_t)positive_byte(smoke);
            cell->heat = (uint8_t)positive_byte(heat - 2 - (heat >> 3));
            if (cell->scorch || cell->heat)
                marked |= (uint16_t)(1u << (x >> 2));
        }
        grid->marked[y] = marked;
    }
}

void sb_surface_step(sb_surface_grid_t *grid, float baseline_k, float seconds)
{
    if (grid->atmospheric) {
        drift_atmosphere(grid, seconds);
        return;
    }
    if (!grid->active_heat && (!grid->terrestrial || baseline_k <= 373.0f))
        return;

    uint8_t next[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH];
    uint16_t updated[SB_SURFACE_HEIGHT], next_hot[SB_SURFACE_HEIGHT];
    const unsigned baking = baseline_k > 373.0f
        ? (unsigned)fminf(50.0f, 1.0f + (baseline_k - 373.0f) * .018f) : 0;
    unsigned any = 0, changed = grid->active_heat;
    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y) {
        const unsigned north = y ? y - 1u : y;
        const unsigned south = y + 1u < SB_SURFACE_HEIGHT ? y + 1u : y;
        const unsigned row = grid->hot[y];
        const unsigned neighbors = row | grid->hot[north] | grid->hot[south] |
            (row << 1) | (row >> 1) | (row << 15) | (row >> 15);
        const uint16_t scan = grid->terrestrial && baking ? UINT16_MAX : (uint16_t)neighbors;
        uint16_t hot = 0;
        updated[y] = scan;
        for (unsigned blocks = scan, start = 0; blocks; blocks >>= 1, start += 4u) {
            if (!(blocks & 1u)) continue;
            const unsigned end = start + 4u;
            for (unsigned x = start; x < end; ++x) {
                sb_surface_cell_t *c = &grid->cell[y][x];
                const int h = c->heat;
                const int sum = grid->cell[y][(x - 1u) & (SB_SURFACE_WIDTH - 1u)].heat +
                    grid->cell[y][(x + 1u) & (SB_SURFACE_WIDTH - 1u)].heat +
                    grid->cell[north][x].heat + grid->cell[south][x].heat;
                const int mixed = (28 * h + sum + 16) >> 5;
                next[y][x] = (uint8_t)(mixed > 0 ? mixed - 1 - ((mixed * mixed) >> 13) : 0);
                if (next[y][x])
                    hot |= (uint16_t)(1u << (x >> 2));
                if (c->water && (baking || next[y][x] > 102u)) {
                    const unsigned boil = next[y][x] > 102u ? (next[y][x] - 102u) / 6u : 0u;
                    if (vaporize(c, baking + boil + (boil > 0u))) {
                        grid->marked[y] |= (uint16_t)(1u << (x >> 2));
                        changed = 1;
                    }
                }
            }
        }
        next_hot[y] = hot;
        grid->marked[y] |= hot;
        any |= hot;
    }
    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y) {
        grid->hot[y] = next_hot[y];
        for (unsigned blocks = updated[y], start = 0; blocks; blocks >>= 1, start += 4u) {
            if (!(blocks & 1u)) continue;
            for (unsigned x = start; x < start + 4u; ++x)
                grid->cell[y][x].heat = next[y][x];
        }
    }
    grid->active_heat = any != 0u;
    if (changed) grid->revision = ++s_revision;
}

static inline int eased_fraction(unsigned q)
{
    const unsigned t = q & 255u;
    const unsigned smooth = (t * t * (768u - 2u * t) + 32768u) >> 16;
    /* A small linear component keeps relief from flattening at cell centers. */
    return (int)((3u * smooth + t + 2u) >> 2);
}

static inline int bilerp(int a, int b, int c, int d, int fx, int fy)
{
    const int top = a * 256 + (b - a) * fx;
    const int bottom = c * 256 + (d - c) * fx;
    return (top * 256 + (bottom - top) * fy + 32768) >> 16;
}

sb_surface_sample_t sb_surface_sample(const sb_surface_grid_t *grid,
                                      unsigned u, unsigned v)
{
    const unsigned xq = (uint16_t)u >> 2, yq = sb_surface_row_q(v);
    const unsigned x = xq >> 8, y = yq >> 8, east = (x + 1u) & (SB_SURFACE_WIDTH - 1u);
    const int fx = eased_fraction(xq), fy = eased_fraction(yq);
    const sb_surface_cell_t *top = grid->cell[y], *bottom = grid->cell[y + 1u];
    const sb_surface_cell_t a = top[x], b = top[east], c = bottom[x], d = bottom[east];
    sb_surface_sample_t out = {
        .elev = bilerp(a.elev, b.elev, c.elev, d.elev, fx, fy),
        .heat = (unsigned)bilerp(a.heat, b.heat, c.heat, d.heat, fx, fy),
        .water = (unsigned)bilerp(a.water, b.water, c.water, d.water, fx, fy),
        .scorch = (unsigned)bilerp(a.scorch, b.scorch, c.scorch, d.scorch, fx, fy)
    };
    if (!grid->atmospheric) {
        const unsigned west = (x - 1u) & (SB_SURFACE_WIDTH - 1u);
        const unsigned far_east = (east + 1u) & (SB_SURFACE_WIDTH - 1u);
        const sb_surface_cell_t *north = grid->cell[y ? y - 1u : y];
        const sb_surface_cell_t *south = grid->cell[y + 2u < SB_SURFACE_HEIGHT ? y + 2u : y + 1u];
        out.du = (bilerp(b.elev - top[west].elev, top[far_east].elev - a.elev,
                        d.elev - bottom[west].elev, bottom[far_east].elev - c.elev, fx, fy) + 1) >> 1;
        out.dv = (bilerp(c.elev - north[x].elev, d.elev - north[east].elev,
                        south[x].elev - a.elev, south[east].elev - b.elev, fx, fy) + 1) >> 1;
    }
    return out;
}
