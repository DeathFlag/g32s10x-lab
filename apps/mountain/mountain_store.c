#include "mountain_store.h"
#include "board_msc.h"
#include "im_msc_device.h"
#include "im_shell.h"
#include "os/os.h"
#include <stddef.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAVE_DIR "/mscblk1p0/mountain"
typedef struct {
    uint32_t seed, rng, frame, landed;
    float day, season, age, snow, artefact_timer, weather_timer;
    uint32_t weather, speed;
    mtn_camera_t camera;
    mtn_tree_t trees[MTN_MAX_TREES];
    mtn_artefact_t art[MTN_MAX_ARTEFACTS];
    uint32_t settings;
} world_record_t;
typedef struct {
    uint32_t magic, version, sequence, digest;
    world_record_t world;
} save_t;
static save_t pending, scratch;
static uint32_t serial_number;
static int store_error;
static bool mounted, busy;
static const char *const files[] = {SAVE_DIR "/world0.sav", SAVE_DIR "/world1.sav"};

static uint32_t digest(const save_t *s)
{
    uint32_t h = 2166136261U ^ s->sequence;
    const unsigned char *p = (const unsigned char *)&s->world;
    size_t bytes = s->version == 1 ? offsetof(world_record_t, settings) : sizeof(s->world);
    for (size_t i = 0; i < bytes; ++i)
        h = (h ^ p[i]) * 16777619U;
    return h;
}

static bool read_slot(const char *path, save_t *s)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    memset(s, 0, sizeof(*s));
    bool ok = fread(s, offsetof(save_t, world), 1, f) == 1 && (s->version == 1 || s->version == 2);
    size_t bytes = s->version == 1 ? offsetof(world_record_t, settings) : sizeof(s->world);
    ok = ok && fread(&s->world, bytes, 1, f) == 1 && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok || s->magic != 0x314e544dU || digest(s) != s->digest)
        return false;
    const world_record_t *w = &s->world;
    return w->day >= 0 && w->day < 1 && w->season >= 0 && w->season < 4 &&
           w->weather < MTN_WEATHER_COUNT && (w->speed & ~0x103U) == 0 &&
           isfinite(w->camera.dist) && w->camera.dist > 0;
}

static void writer(void *unused)
{
    (void)unused;
    for (;;) {
        if (!__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) {
            os_msleep(120);
            continue;
        }
        pending.digest = digest(&pending);
        FILE *f = fopen(files[pending.sequence & 1U], "wb");
        bool ok = false;
        if (f) {
            ok = fwrite(&pending, sizeof(pending), 1, f) == 1 && !fflush(f) && !fsync(fileno(f));
            if (fclose(f))
                ok = false;
        }
        if (ok)
            __atomic_store_n(&serial_number, pending.sequence, __ATOMIC_RELEASE);
        __atomic_store_n(&store_error, ok ? 0 : -1, __ATOMIC_RELEASE);
        __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
    }
}

bool mountain_store_start(mountain_sim_t *s)
{
    if (board_msc_register_devices() != IM_OK || im_msc_device_start(1U) != IM_OK) {
        store_error = -2;
        return false;
    }
    struct stat st;
    for (unsigned n = 0; n < 15 && stat("/mscblk1p0", &st); ++n)
        os_msleep(80);
    if (stat("/mscblk1p0", &st)) {
        store_error = -3;
        return false;
    }
    if (stat(SAVE_DIR, &st))
        (void)mkdir(SAVE_DIR, 0755);
    if (stat(SAVE_DIR, &st) || !S_ISDIR(st.st_mode)) {
        store_error = -4;
        return false;
    }
    bool a = read_slot(files[0], &pending), b = read_slot(files[1], &scratch);
    if (b && (!a || (int32_t)(scratch.sequence - pending.sequence) > 0))
        pending = scratch;
    if (a || b) {
        const world_record_t *w = &pending.world;
        mountain_sim_generate(s, w->seed);
        s->rng = w->rng;
        s->frame = w->frame;
        s->artefacts_landed = w->landed;
        s->day_time = w->day;
        s->season_time = w->season;
        s->age_years = w->age;
        s->snow_cover = w->snow;
        s->weather = (mountain_weather_t)w->weather;
        s->speed_idx = (uint8_t)(w->speed & 3U);
        s->camera_hold = (w->speed & 0x100U) != 0 || (w->settings & 1U) != 0;
        s->sound_muted = (w->settings & 2U) != 0;
        s->discoveries = (uint8_t)((w->settings >> 2) & 15U);
        s->artefact_timer = w->artefact_timer;
        s->weather_timer = w->weather_timer;
        s->cam = w->camera;
        s->birth_t = 1.0f;
        memcpy(s->trees, w->trees, sizeof(w->trees));
        memcpy(s->artefacts, w->art, sizeof(w->art));
        s->thought_text = NULL;
        serial_number = pending.sequence;
    }
    mounted = os_thread_create("mtn-save", 8192, writer, NULL) != NULL;
    if (!mounted)
        store_error = -5;
    return a || b;
}

bool mountain_store_request(const mountain_sim_t *s)
{
    if (!mounted || s->mode != MTN_MODE_LIVE || __atomic_load_n(&busy, __ATOMIC_ACQUIRE))
        return false;
    pending.magic = 0x314e544dU;
    pending.version = 2;
    pending.sequence = __atomic_load_n(&serial_number, __ATOMIC_ACQUIRE) + 1U;
    world_record_t *w = &pending.world;
    w->seed = s->seed;
    w->rng = s->rng;
    w->frame = s->frame;
    w->landed = s->artefacts_landed;
    w->day = s->day_time;
    w->season = s->season_time;
    w->age = s->age_years;
    w->snow = s->snow_cover;
    w->weather = s->weather;
    w->speed = s->speed_idx;
    w->settings = (unsigned)s->camera_hold | ((unsigned)s->sound_muted << 1) |
                  ((unsigned)s->discoveries << 2);
    w->camera = s->cam;
    w->artefact_timer = s->artefact_timer;
    w->weather_timer = s->weather_timer;
    memcpy(w->trees, s->trees, sizeof(w->trees));
    memcpy(w->art, s->artefacts, sizeof(w->art));
    __atomic_store_n(&busy, true, __ATOMIC_RELEASE);
    return true;
}

void mountain_store_status(void)
{
    im_shell_printf("MTN storage mounted=%u busy=%u serial=%u error=%d\n", mounted,
                    __atomic_load_n(&busy, __ATOMIC_ACQUIRE),
                    __atomic_load_n(&serial_number, __ATOMIC_ACQUIRE),
                    __atomic_load_n(&store_error, __ATOMIC_ACQUIRE));
}
