#include "mountain_rays.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#ifdef LAB_COPROC
#include "coproc.h"
#endif
#ifdef LAB_GFX_DEVICE
#include "gfx_device.h"
#include "im_time.h"
#endif

/* The message spans are word-aligned in both the shared mailbox and
 * the host fixture. Keep copies inside the mailbox ownership interval. */
_Static_assert(offsetof(mtn_ray_shared_t,tile)%4==0 && sizeof(mtn_ray_tile_t)%16==0 &&
               RT_CELLS%16==0 && _Alignof(mtn_ray_shared_t)>=4 &&
               _Alignof(mtn_ray_tile_t)>=4,"mailbox copy alignment");
static inline void copy_span(void *dst, const void *src, size_t n)
{
    for (size_t i=0;i<n;i+=16)
        __builtin_memcpy(__builtin_assume_aligned((uint8_t *)dst+i,4),
                         __builtin_assume_aligned((const uint8_t *)src+i,4),16);
}

_Alignas(4) static mtn_ray_scene_t land;
static uint8_t surface_material[RT_CELLS];
static mtn_surface_light_t lightmap[RT_CELLS];
static mtn_ray_tile_t raw;
static uint8_t filtered[RT_PIXELS];
static mtn_ray_job_t request;
static mtn_ray_stats_t stats;
static uint32_t terrain_seed, epoch, issued_epoch, active, batches,
    refresh;
static unsigned quality = 2, phases, history[4], dispatch_frame;
static int ore_index = -1;
static mtn_vec3_t ore_pos;
static float ore_radius;
static int16_t history_eye[3], history_light[3];
static uint16_t ore_color[RT_FACETS];
static bool mapped, valid, overlay_sent;
static uint64_t filter_ticket;
#ifdef LAB_COPROC
static cp_channel_t channel={.service={RT_ABI,RT_HELLO,RT_READY,RT_JOB,sizeof(mtn_ray_shared_t),64,true}};
static mtn_ray_shared_t *mailbox;
static bool connect(void)
{
    if (!cp_ready(&channel)) return false;
    mailbox=(mtn_ray_shared_t *)channel.address;
    return true;
}
#else
static uint32_t sequence;
static mtn_ray_shared_t host_worker;
static mtn_ray_shared_t *const mailbox=&host_worker;
static bool connect(void) { return true; }
#endif
#ifdef LAB_GFX_DEVICE
static gfx_context_t accelerator;
static const gfx_job_t filter={
    .op=GFX_FILTER3,
    .input={GFX_FMT_A8,32,32,{{raw.blocked,RT_PIXELS,32}}},
    .output={GFX_FMT_A8,32,32,{{filtered,RT_PIXELS,32}}},
    .kernel={1,1,1,1,1,1,1,1,1}
};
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
#ifdef LAB_GFX_DEVICE
        gfx_result_t result;
        int rc=gfx_poll(&accelerator,filter_ticket,&result);
        if (rc==GFX_PENDING) return;
        filter_ticket=0;
        if (rc) { ++stats.failures; return; }
        if (result.backend==GFX_TNPU) ++stats.tnpu;
        else ++stats.cpu_filters;
        stats.filter_us=result.elapsed_us;
#else
        filter_ticket=0;
#endif
        publish();
    }
    if (!active) return;
    mtn_ray_shared_t *shared=mailbox;
#ifdef LAB_COPROC
    int state=cp_poll(&channel,active,&shared->done,300000U);
    if (state) {
        if (state==CP_TIMEOUT && cp_retry(&channel,&request,sizeof(request),300000U))
            ++stats.retries;
        return;
    }
    ++stats.v0;
    stats.v0_us=channel.received-channel.sent;
    /* Single producer. Retain shared storage until the result has been copied. */
    if (issued_epoch==epoch && quality) copy_span(&raw,&shared->tile,sizeof(raw));
    stats.cycles=shared->cycles;
    cp_release(&channel,active);
#else
    ++stats.cpu_tiles;
    copy_span(&raw,&shared->tile,sizeof(raw));
#endif
    active=0;
    if (issued_epoch!=epoch || !quality) return;
    stats.rays += raw.rays;
    stats.hits += raw.hits;
    stats.refl_hits += raw.refl_hits;
    stats.refl_sky += raw.refl_sky;
#ifdef LAB_GFX_DEVICE
    if ((!accelerator.opened && gfx_open(&accelerator,NULL)) ||
        gfx_submit(&accelerator,&filter,&filter_ticket)) {
        ++stats.failures;
        filter_ticket=0;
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
            copy_span(shared->scene.ground, land.ground, sizeof(land.ground));
        copy_span(shared->scene.surface, land.surface, sizeof(land.surface));
        refresh = s->frame;
        overlay_sent = true;
    }
    request = (mtn_ray_job_t){
        .ticket = 0,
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
    memcpy(request.sky_low, low, 3);
    memcpy(request.sky_high, high, 3);
#ifdef LAB_COPROC
    if (cp_submit(&channel,&request,sizeof(request))) return;
#else
    if (!++sequence) ++sequence;
    request.ticket=sequence;
#ifdef LAB_GFX_DEVICE
    uint32_t begin=(uint32_t)sys_time_get_us();
#endif
    mountain_trace_tile(&shared->scene, &request, &shared->tile);
#ifdef LAB_GFX_DEVICE
    stats.cpu_us=(uint32_t)sys_time_get_us()-begin;
#endif
    shared->done = request.ticket;
#endif
    issued_epoch = epoch;
    active = request.ticket;
    ++batches;
    ++stats.submitted;
}
