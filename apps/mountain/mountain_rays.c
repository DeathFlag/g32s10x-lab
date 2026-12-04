#include "mountain_rays.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#ifdef __riscv
#include "image_accel.h"
#include "im_time.h"
#include "ipc.h"
#include "ipc_msg.h"
#endif

static mtn_ray_scene_t land;
static uint8_t surface_material[RT_CELLS];
static mtn_surface_light_t lightmap[RT_CELLS];
static mtn_ray_tile_t raw;
static uint8_t filtered[RT_PIXELS];
static mtn_ray_job_t request;
static mtn_ray_stats_t stats;
static uint32_t terrain_seed, epoch, issued_epoch, active, filter_ticket, sequence, batches,
    refresh;
static unsigned quality = 2, phases, history[4], dispatch_frame;
static int ore_index = -1;
static mtn_vec3_t ore_pos;
static float ore_radius;
static int16_t history_eye[3], history_light[3];
static uint16_t ore_color[RT_FACETS];
static bool mapped, valid, overlay_sent;
static volatile uintptr_t mailbox;
#ifdef __riscv
static uint32_t since, next_hello, retried_at;
static bool registered, accelerator_owned;
static void fence(void)
{
    __asm__ volatile("fence iorw,iorw" ::: "memory");
}
static error_code_t peer(uint32_t type, const void *payload, uint32_t size, void *ctx)
{
    (void)type;
    (void)ctx;
    mtn_ray_hello_t p;
    if (size != sizeof(p))
        return IM_ERR_INVALID_PARAM;
    memcpy(&p, payload, sizeof(p));
    if (p.abi != RT_ABI || p.bytes != sizeof(mtn_ray_shared_t) || (p.address & 63) ||
        p.address < 0x12000000U || p.address > 0x12010000U - p.bytes)
        return IM_ERR_INVALID_PARAM;
    mailbox = p.address;
    return IM_OK;
}
static bool connect(void)
{
    if (mailbox)
        return true;
    if (!registered)
        registered = ipc_msg_register_handler(RT_READY, peer, NULL) == IM_OK;
    if (!registered || ipc_init() != IM_OK)
        return false;
    uint32_t tick = sys_time_get_ms();
    if (!next_hello || (int32_t)(tick - next_hello) >= 0) {
        (void)ipc_msg_send_to_core(RT_HELLO, NULL, 0);
        next_hello = tick + 120;
    }
    return mailbox != 0;
}
#else
static mtn_ray_shared_t host_worker;
static bool connect(void)
{
    mailbox = (uintptr_t)&host_worker;
    return true;
}
#endif
static int bound(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Rasterize just the upper triangles in XZ once per mountain. Keep the
 * upper intersection where the polar mesh doubles back near a steep ridge. */
static void bake(const mountain_sim_t *s)
{
    memset(land.ground, 0, sizeof(land.ground));
    memset(surface_material, 0, sizeof(surface_material));
    ore_index = -1;
    float best = 1e8f;
    for (unsigned i = 0; i < MTN_MAX_ROCKS; ++i) {
        const mtn_rock_t *r = s->rocks + i;
        if (!r->active)
            continue;
        float dx = r->x - .95f, dz = r->z - 1.5f;
        float score = dx * dx + dz * dz + (1 - r->ny) * .12f;
        if (score < best) {
            best = score;
            ore_index = (int)i;
            ore_radius = fmaxf(.18f, 2.2f * r->scale);
            ore_pos = (mtn_vec3_t){r->x, r->y + ore_radius * .40f, r->z};
        }
    }
    for (unsigned i = 0; i < s->face_count; ++i) {
        const mtn_face_t *f = s->faces + i;
        if (f->is_under)
            continue;
        mtn_vec3_t a = s->verts[f->v[0]], b = s->verts[f->v[1]], c = s->verts[f->v[2]];
        float bx = b.x - a.x, bz = b.z - a.z, cx = c.x - a.x, cz = c.z - a.z;
        float det = bx * cz - cx * bz;
        if (fabsf(det) < 1e-8f)
            continue;
        float inv = 1.0f / det;
        int x0 = bound((int)floorf(fminf(a.x, fminf(b.x, c.x)) * 8 + 31.5f), 0, 63);
        int z0 = bound((int)floorf(fminf(a.z, fminf(b.z, c.z)) * 8 + 31.5f), 0, 63);
        int x1 = bound((int)ceilf(fmaxf(a.x, fmaxf(b.x, c.x)) * 8 + 31.5f), 0, 63);
        int z1 = bound((int)ceilf(fmaxf(a.z, fmaxf(b.z, c.z)) * 8 + 31.5f), 0, 63);
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                float px = (x - 31.5f) / 8 - a.x, pz = (z - 31.5f) / 8 - a.z;
                float u = (px * cz - pz * cx) * inv, v = (bx * pz - bz * px) * inv;
                if (u < 0 || v < 0 || u + v > 1)
                    continue;
                int p = z * RT_GRID + x;
                int height = (int)((a.y + u * (b.y - a.y) + v * (c.y - a.y)) * 128);
                int encoded = bound(1 + (height + 64) * 3 / 8, 1, 255);
                if (encoded < land.ground[p])
                    continue;
                land.ground[p] = (uint8_t)encoded;
                surface_material[p] = f->avg_y > s->peak_height * .73f ? RT_SNOW
                                      : f->light_normal.y > .61f       ? RT_MEADOW
                                                                       : RT_STONE;
            }
    }
}
static void occluder(float x, float z, float y, float radius, float height, uint8_t material)
{
    float gx = 32 + x * 8, gz = 32 + z * 8, r = fmaxf(.65f, radius * 8);
    int x0 = bound((int)(gx - r), 0, 63), x1 = bound((int)(gx + r), 0, 63);
    int z0 = bound((int)(gz - r), 0, 63), z1 = bound((int)(gz + r), 0, 63);
    for (int j = z0; j <= z1; ++j)
        for (int i = x0; i <= x1; ++i) {
            float dx = i + .5f - gx, dz = j + .5f - gz, rr = (dx * dx + dz * dz) / (r * r);
            if (rr > 1)
                continue;
            int p = j * RT_GRID + i;
            if (!land.ground[p])
                continue;
            int cover =
                bound((int)((y + height * (1 - .55f * rr)) * 128) - mtn_ray_height(&land, p), 0,
                      248) &
                0xf8;
            if (cover > (land.surface[p] & 0xf8))
                land.surface[p] = (uint8_t)(cover | material);
        }
}
static void update_objects(const mountain_sim_t *s)
{
    memcpy(land.surface, surface_material, sizeof(surface_material));
    for (unsigned i = 0; i < MTN_MAX_TREES; ++i) {
        const mtn_tree_t *t = s->trees + i;
        if (t->state && t->scale > .025f)
            occluder(t->x, t->z, t->y, .60f * t->scale, 2.12f * t->scale, RT_TREE);
    }
    for (unsigned i = 0; i < MTN_MAX_ROCKS; ++i) {
        const mtn_rock_t *r = s->rocks + i;
        if (r->active)
            occluder(r->x, r->z, r->y, r->scale * .8f, r->scale * .7f, RT_STONE);
    }
    for (unsigned i = 0; i < MTN_MAX_ARTEFACTS; ++i) {
        const mtn_artefact_t *a = s->artefacts + i;
        if (a->active && !a->falling)
            occluder(a->x, a->z, a->y, .55f * a->scale, 1.0f * a->scale, RT_ITEM);
    }
}
void mountain_rays_set(unsigned q)
{
    if (q > 2 || quality == q)
        return;
    quality = q;
    valid = false;
    phases = 0;
    batches = 0;
    ++epoch;
}
unsigned mountain_rays_quality(void)
{
    return quality;
}
const mtn_ray_stats_t *mountain_rays_stats(void)
{
    return &stats;
}

int mountain_rays_ore(mtn_vec3_t *position, float *radius, const uint16_t **colors)
{
    if (!valid || quality != 2 || ore_index < 0)
        return -1;
    *position = ore_pos;
    *radius = ore_radius;
    *colors = ore_color;
    return ore_index;
}
static uint16_t mix565(uint16_t a, uint16_t b, unsigned weight)
{
    unsigned rb = (((a & 0xf81f) * (8 - weight) + (b & 0xf81f) * weight) >> 3) & 0xf81f;
    unsigned g = (((a & 0x07e0) * (8 - weight) + (b & 0x07e0) * weight) >> 3) & 0x07e0;
    return (uint16_t)(rb | g);
}
static void publish(void)
{
    if (issued_epoch != epoch || !quality)
        return;
    unsigned parity = request.phase & 3U;
    unsigned accumulated = history[parity];
    if (quality == 2 && ore_index >= 0)
        memcpy(ore_color, raw.ore, sizeof(ore_color));
    for (int p = 0; p < RT_PIXELS; ++p) {
        int x = 2 * (p % RT_TILE), z = 2 * (p / RT_TILE);
        /* The native convolution is biased by 128 and sees values 0..14.
         * Retain the unfiltered edge at contact shadows. */
        unsigned smooth = (filtered[p] >= 128 ? filtered[p] - 128 : 0);
        unsigned shade = (raw.blocked[p] * 5 + smooth + 1) / 2;
        mtn_surface_light_t light = {(uint8_t)(255 - shade * 2), raw.ambient[p], raw.green[p],
                                     raw.reflection[p]};
        if (quality == 2 && accumulated) {
            mtn_surface_light_t *old = lightmap + (z + (parity >> 1)) * 64 + x + (parity & 1);
            unsigned w = accumulated > 2 ? 2 : 4;
            light.direct = (old->direct * (8 - w) + light.direct * w + 4) >> 3;
            light.ambient = (old->ambient * (8 - w) + light.ambient * w + 4) >> 3;
            light.green = (old->green * (8 - w) + light.green * w + 4) >> 3;
            if (old->reflection && light.reflection)
                light.reflection = mix565(old->reflection, light.reflection, w);
        }
        if (quality == 2 && phases == 15) {
            lightmap[(z + (parity >> 1)) * 64 + x + (parity & 1)] = light;
            continue;
        }
        for (unsigned k = 0; k < 4; ++k) {
            if (quality == 2 && k != parity && (phases & (1U << k)))
                continue;
            lightmap[(z + (k >> 1)) * 64 + x + (k & 1)] = light;
        }
    }
    phases |= 1U << parity;
    if (history[parity] < 8)
        ++history[parity];
    valid = true;
    ++stats.applied;
    stats.phase_mask = phases;
    stats.filtered_cells += RT_PIXELS;
}

static void poll_jobs(void)
{
    if (filter_ticket) {
#ifdef __riscv
        image_accel_result_t result;
        int rc = image_accel_poll(filter_ticket, &result);
        if (rc == IMAGE_ACCEL_PENDING)
            return;
        filter_ticket = 0;
        if (rc || result.engine != IMAGE_ACCEL_TNPU) {
            ++stats.failures;
            return;
        }
        ++stats.tnpu;
        stats.filter_us = result.elapsed_us;
#else
        filter_ticket = 0;
#endif
        publish();
    }
    if (!active)
        return;
    mtn_ray_shared_t *shared = (mtn_ray_shared_t *)mailbox;
    if (*(volatile uint32_t *)&shared->done != active) {
#ifdef __riscv
        uint32_t now = (uint32_t)sys_time_get_us();
        if (now - retried_at > 300000U) {
            /* Reissue the same immutable job. Completion ownership never
             * transfers to a different frame while V0 can still read it. */
            if (ipc_msg_send_to_core(RT_JOB, &request, sizeof(request)) == IM_OK)
                ++stats.retries;
            retried_at = now;
        }
#endif
        return;
    }
#ifdef __riscv
    fence();
    ++stats.v0;
    stats.v0_us = (uint32_t)sys_time_get_us() - since;
#endif
    stats.cycles = shared->cycles;
    active = 0;
    if (issued_epoch != epoch || !quality)
        return;
    memcpy(&raw, &shared->tile, sizeof(raw));
    stats.rays += raw.rays;
    stats.hits += raw.hits;
    stats.refl_hits += raw.refl_hits;
    stats.refl_sky += raw.refl_sky;
#ifdef __riscv
    if (!accelerator_owned)
        accelerator_owned = image_accel_open() == 0;
    const image_accel_job_t job = {.engine = IMAGE_ACCEL_TNPU,
                                   .operation = IMAGE_ACCEL_FILTER3,
                                   .work.filter = {.input = raw.blocked,
                                                   .out = filtered,
                                                   .input_stride = 32,
                                                   .output_stride = 32,
                                                   .kernel = {1, 1, 1, 1, 1, 1, 1, 1, 1}}};
    if (!accelerator_owned || image_accel_submit(&job, &filter_ticket)) {
        ++stats.failures;
        filter_ticket = 0;
    }
#else
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            int v = 128;
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i)
                    if ((unsigned)(y + j) < 32 && (unsigned)(x + i) < 32)
                        v += raw.blocked[(y + j) * 32 + x + i];
            filtered[y * 32 + x] = (uint8_t)v;
        }
    filter_ticket = 1;
#endif
}
const mtn_surface_light_t *mountain_rays_collect(void)
{
    poll_jobs();
    return valid ? lightmap : NULL;
}
void mountain_rays_begin(const mountain_sim_t *s, mtn_vec3_t key, mtn_vec3_t eye,
                         const uint8_t low[3], const uint8_t high[3], unsigned strength)
{
    if (!mapped || terrain_seed != s->seed) {
        ++epoch;
        terrain_seed = s->seed;
        mapped = false;
        valid = false;
        overlay_sent = false;
        phases = 0;
        batches = 0;
    }
    poll_jobs();
    if (!quality || active || filter_ticket || s->birth_t < .85f || !connect())
        return;
    /* Reuse converged lighting between samples. Expensive near views spend
     * their extra frame time presenting geometry, not re-uploading static maps. */
    ++dispatch_frame;
    if (valid && phases == 15 && dispatch_frame % (s->cam.dist < 7.05f ? 3U : 2U))
        return;
    mtn_ray_shared_t *shared = (mtn_ray_shared_t *)mailbox;
    if (!mapped) {
        bake(s);
        mapped = true;
    }
    if (!overlay_sent || (int32_t)(s->frame - refresh) >= 16 || s->frame < refresh) {
        update_objects(s);
        if (!overlay_sent)
            memcpy(shared->scene.ground, land.ground, sizeof(land.ground));
        memcpy(shared->scene.surface, land.surface, sizeof(land.surface));
        refresh = s->frame;
        overlay_sent = true;
    }
    request = (mtn_ray_job_t){
        .ticket = ++sequence,
        .light = {(int16_t)(key.x * 128), (int16_t)(key.y * 128), (int16_t)(key.z * 128)},
        .eye = {(int16_t)(eye.x * 128), (int16_t)(eye.y * 128), (int16_t)(eye.z * 128)},
        .key = (uint8_t)strength,
        .phase = (uint8_t)batches,
        .detail = quality == 2,
        .winter = (uint8_t)(s->snow_cover * 255)};
    request.radius = ore_index < 0 ? 0 : (int16_t)(ore_radius * 128);
    request.ore[0] = (int16_t)(ore_pos.x * 128);
    request.ore[1] = (int16_t)(ore_pos.y * 128);
    request.ore[2] = (int16_t)(ore_pos.z * 128);
    bool moved = !phases, jump = false;
    for (unsigned i = 0; i < 3; ++i) {
        int camera_delta = abs((int)request.eye[i] - history_eye[i]);
        int light_delta = abs((int)request.light[i] - history_light[i]);
        moved |= camera_delta > 35 || light_delta > 7;
        jump |= camera_delta > 96 || light_delta > 20;
    }
    if (jump)
        phases = 0; /* Fill a coherent preview, then refine four interleaved passes. */
    if (moved) {
        memset(history, 0, sizeof(history));
        memcpy(history_eye, request.eye, sizeof(history_eye));
        memcpy(history_light, request.light, sizeof(history_light));
    }
    if (!request.ticket)
        request.ticket = ++sequence;
    memcpy(request.sky_low, low, 3);
    memcpy(request.sky_high, high, 3);
#ifdef __riscv
    fence();
    since = retried_at = (uint32_t)sys_time_get_us();
    if (ipc_msg_send_to_core(RT_JOB, &request, sizeof(request)) != IM_OK)
        return;
#else
    mountain_trace_tile(&shared->scene, &request, &shared->tile);
    shared->done = request.ticket;
#endif
    issued_epoch = epoch;
    active = request.ticket;
    ++batches;
    ++stats.submitted;
}
