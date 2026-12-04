#include "mountain_ray_wire.h"
#include <stdlib.h>
#include <string.h>

static int clip(int v, int low, int high)
{
    return v < low ? low : v > high ? high : v;
}
static uint16_t rgb565(int r, int g, int b)
{
    return (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3);
}

/* Walk columns in world coordinates. Ground is the sampled upper mesh and
 * cover is the extra height of vegetation and landed objects. Rays leave
 * the volume through its sides or ceiling. No camera depth buffer is used. */
static int trace(const mtn_ray_scene_t *s, int x, int z, int height, int dx, int dy, int dz,
                 unsigned limit, mtn_ray_tile_t *tile)
{
    ++tile->rays;
    int major = abs(dx) > abs(dz) ? abs(dx) : abs(dz);
    if (!major)
        return -1;
    int sx = dx * 256 / major, sz = dz * 256 / major, sy = dy * 256 / major;
    int px = x * 256 + 128, pz = z * 256 + 128, py = (height + 5) * 16;
    for (unsigned step = 0; step < limit; ++step) {
        px += sx;
        pz += sz;
        py += sy;
        if ((unsigned)px >= RT_GRID * 256 || (unsigned)pz >= RT_GRID * 256 || py > 1024 * 16)
            break;
        int i = (pz >> 8) * RT_GRID + (px >> 8);
        if (s->ground[i] && py < (mtn_ray_height(s, i) + (s->surface[i] & 0xf8)) * 16) {
            ++tile->hits;
            return i;
        }
    }
    return -1;
}

static int ground_or(const mtn_ray_scene_t *s, int x, int z, int fallback)
{
    if ((unsigned)x >= RT_GRID || (unsigned)z >= RT_GRID)
        return fallback;
    int h = mtn_ray_height(s, z * RT_GRID + x);
    return h == RT_AIR ? fallback : h;
}

static uint16_t reflected_color(const mtn_ray_scene_t *s, const mtn_ray_job_t *j,
                                mtn_ray_tile_t *out, int x, int z, int h, int rx, int ry, int rz);
static uint16_t reflected(const mtn_ray_scene_t *s, const mtn_ray_job_t *j, mtn_ray_tile_t *out,
                          int x, int z, int h, int jitter)
{
    int nx = clip(ground_or(s, x - 1, z, h) - ground_or(s, x + 1, z, h), -112, 112);
    int nz = clip(ground_or(s, x, z - 1, h) - ground_or(s, x, z + 1, h), -112, 112);
    const int ny = 32;
    int ix = x * 16 + 8 - 512 - j->eye[0], iy = h - j->eye[1], iz = z * 16 + 8 - 512 - j->eye[2];
    int twice_dot = 2 * (ix * nx + iy * ny + iz * nz), norm2 = nx * nx + ny * ny + nz * nz;
    int rx = ix - twice_dot * nx / norm2 + jitter, ry = iy - twice_dot * ny / norm2,
        rz = iz - twice_dot * nz / norm2 - jitter;
    return reflected_color(s, j, out, x, z, h, rx, ry, rz);
}
static uint16_t reflected_color(const mtn_ray_scene_t *s, const mtn_ray_job_t *j,
                                mtn_ray_tile_t *out, int x, int z, int h, int rx, int ry, int rz)
{
    int hit = trace(s, x, z, h, rx, ry, rz, RT_GRID, out);
    if (hit < 0) {
        ++out->refl_sky;
        int sky = clip(256 * ry / (abs(rx) + abs(ry) + abs(rz) + 1), 0, 256);
        int c[3];
        for (unsigned k = 0; k < 3; ++k)
            c[k] = (j->sky_low[k] * (256 - sky) + j->sky_high[k] * sky) >> 8;
        return rgb565(c[0], c[1], c[2]);
    }
    ++out->refl_hits;
    static const uint8_t albedo[][3] = {
        {147, 144, 151}, {102, 149, 85}, {224, 234, 242}, {55, 104, 71}, {147, 111, 86}};
    unsigned mat = (s->surface[hit] & 7U);
    if (mat == RT_MEADOW && j->winter > 160)
        mat = RT_SNOW;
    int shade = 65 + j->key * 3 / 5 + clip(mtn_ray_height(s, hit) / 12, 0, 32);
    return rgb565(albedo[mat][0] * shade / 255, albedo[mat][1] * shade / 255,
                  albedo[mat][2] * shade / 255);
}

/* Sample the directions reflected by the exposed facets of a polished ore.
 * Both the camera incident vector and each ray origin are in world space. */
static void polished_ore(const mtn_ray_scene_t *s, const mtn_ray_job_t *j, mtn_ray_tile_t *out)
{
    static const int8_t az_x[16] = {125,  106,  71,  25,  -25, -71, -106, -125,
                                    -125, -106, -71, -25, 25,  71,  106,  125};
    static const int8_t az_z[16] = {25,  71,  106,  125,  125,  106,  71,  25,
                                    -25, -71, -106, -125, -125, -106, -71, -25};
    static const int8_t horizontal[8] = {25, 71, 106, 125, 125, 106, 71, 25};
    static const int8_t vertical[8] = {-125, -106, -71, -25, 25, 71, 106, 125};
    if (!j->radius)
        return;
    for (unsigned band = 0; band < RT_BANDS; ++band)
        for (unsigned side = 0; side < RT_SIDES; ++side) {
            int nx = az_x[side] * horizontal[band] / 127, ny = vertical[band],
                nz = az_z[side] * horizontal[band] / 127;
            int x = j->ore[0] + nx * j->radius / 127, y = j->ore[1] + ny * j->radius / 127,
                z = j->ore[2] + nz * j->radius / 127;
            int ix = x - j->eye[0], iy = y - j->eye[1], iz = z - j->eye[2];
            int dot = ix * nx + iy * ny + iz * nz;
            if (dot >= 0)
                continue;
            int len = nx * nx + ny * ny + nz * nz;
            int rx = ix - 2 * dot * nx / len, ry = iy - 2 * dot * ny / len,
                rz = iz - 2 * dot * nz / len;
            int px = clip((x + 512) / 16, 0, 63), pz = clip((z + 512) / 16, 0, 63);
            unsigned c = reflected_color(s, j, out, px, pz, y, rx, ry, rz);
            int r = ((c >> 11) & 31) * 8, g = ((c >> 5) & 63) * 4, b = (c & 31) * 8;
            int direct =
                clip((nx * j->light[0] + ny * j->light[1] + nz * j->light[2]) / 128, 0, 128);
            /* Narrow reflected key-light lobe, with a wider sheen on the metal. */
            int peak = 0;
            int64_t align = rx * j->light[0] + ry * j->light[1] + rz * j->light[2];
            if (align > 0) {
                int64_t v2 = (int64_t)rx * rx + (int64_t)ry * ry + (int64_t)rz * rz;
                int64_t l2 = j->light[0] * j->light[0] + j->light[1] * j->light[1] +
                             j->light[2] * j->light[2];
                if (v2 && l2)
                    peak =
                        clip((int)(1024 * align * align / (v2 * l2)) - 950, 0, 74) * j->key / 160;
            }
            out->ore[band * RT_SIDES + side] =
                rgb565(clip(r * 4 / 5 + 15 + direct / 6 + peak, 0, 255),
                       clip(g * 4 / 5 + 20 + direct / 5 + peak, 0, 255),
                       clip(b * 4 / 5 + 25 + direct / 5 + peak, 0, 255));
        }
}

void mountain_trace_tile(const mtn_ray_scene_t *s, const mtn_ray_job_t *j, mtn_ray_tile_t *out)
{
    static const int8_t dir[8][2] = {{100, 0},  {71, 71},   {0, 100},  {-71, 71},
                                     {-100, 0}, {-71, -71}, {0, -100}, {71, -71}};
    unsigned phase = j->phase, shadows = j->detail ? 5 : 2, hemisphere = j->detail ? 8 : 3;
    memset(out, 0, sizeof(*out));
    if (j->detail)
        polished_ore(s, j, out);
    for (int p = 0; p < RT_PIXELS; ++p) {
        int x = 2 * (p % RT_TILE) + (j->detail ? (phase & 1U) : 1);
        int z = 2 * (p / RT_TILE) + (j->detail ? ((phase >> 1) & 1U) : 1);
        int h = mtn_ray_height(s, z * RT_GRID + x);
        if (h == RT_AIR) {
            out->ambient[p] = 255;
            continue;
        }
        unsigned blocked = 0, occ = 0, foliage = 0;
        /* BASE publishes one batch directly. Anchor its sampling directions to the
         * terrain cell so a stationary scene keeps the same lighting. HIGH
         * rotates its samples across batches for temporal accumulation. */
        unsigned sample_phase = j->detail ? phase : ((13U * (p % RT_TILE) + 7U * (p / RT_TILE)) & 7U);
        unsigned rotation = (unsigned)(x * 17 + z * 29) + sample_phase * 3U;
        for (unsigned i = 0; i < shadows; ++i) {
            const int8_t *d = dir[(rotation + i * 3) & 7U];
            int hit = trace(s, x, z, h, j->light[0] + d[0] / 12, j->light[1] + (int)(i % 3) * 3 - 3,
                            j->light[2] + d[1] / 12, RT_GRID, out);
            blocked += hit >= 0;
        }
        for (unsigned i = 0; i < hemisphere; ++i) {
            const int8_t *d = dir[(rotation + i * 3) & 7U];
            int hit = trace(s, x, z, h, d[0], 34 + (int)((i + sample_phase) % 3) * 33, d[1], 24, out);
            if (hit >= 0) {
                ++occ;
                foliage += (s->surface[hit] & 7U) == RT_TREE || (s->surface[hit] & 7U) == RT_MEADOW;
            }
        }
        out->blocked[p] = (uint8_t)((blocked * 14 + shadows / 2) / shadows);
        out->ambient[p] = (uint8_t)(255 - occ * 100 / hemisphere);
        out->green[p] = (uint8_t)(foliage * 32 / hemisphere);
        out->reflection[p] = reflected(s, j, out, x, z, h, ((int)(rotation & 7) - 3) * 2);
    }
}
