#include "mountain_audio.h"
#include "audio/audio.h"
#include "im_cache.h"
#include "im_shell.h"
#include "os/os.h"
#include "usb_display_audio_boot.h"
#include <math.h>
#include <string.h>

enum { PERIOD = 256, PERIODS = 8, VOICES = 4 };
static _Alignas(IM_CACHE_MAX_LINE_SIZE_BYTES) int16_t ring[PERIOD * PERIODS];
static int16_t pcm[PERIOD], sine_table[256];
static uint8_t keys[16], head, tail;
static uint32_t played_notes, written_frames, xruns;
static int last_error;
static bool active;
static uint32_t environment;
void mountain_audio_environment(unsigned wind, unsigned rain, unsigned muted)
{
    __atomic_store_n(&environment, (wind & 255U) | ((rain & 255U) << 8) | ((muted != 0) << 16),
                     __ATOMIC_RELAXED);
}

typedef struct {
    uint32_t phase, step, remaining;
} bell_t;
static bell_t bells[VOICES];
static unsigned next_voice;

void mountain_audio_note(uint8_t key)
{
    if (key >= 8)
        return;
    os_enter_critical();
    uint8_t next = (head + 1U) & 15U;
    if (next != tail) {
        keys[head] = key;
        head = next;
    }
    os_exit_critical();
}

static void start_notes(void)
{
    /* Q32 phase advances for C4 D4 E4 G4 A4 C5 D5 E5, at 48 kHz. */
    static const uint32_t step[8] = {23409859, 26277026, 29494672, 35075368,
                                     39370534, 46819719, 52554052, 58989344};
    os_enter_critical();
    while (tail != head) {
        bells[next_voice] = (bell_t){0, step[keys[tail]], 24000};
        next_voice = (next_voice + 1U) % VOICES;
        tail = (tail + 1U) & 15U;
        ++played_notes;
    }
    os_exit_critical();
}

static void synthesize(void)
{
    static uint32_t noise = 0x2189c7adU;
    static int32_t air, drops, gain;
    uint32_t env = __atomic_load_n(&environment, __ATOMIC_RELAXED);
    int wind = (int)(env & 255U), rain = (int)((env >> 8) & 255U);
    for (unsigned i = 0; i < PERIOD; ++i) {
        noise = noise * 1664525U + 1013904223U;
        int white = (int)(noise >> 16) - 32768;
        air += (white - air) >> 6;
        int impulse = ((noise & 1023U) < (unsigned)(rain >> 3)) ? white >> 2 : 0;
        drops += (impulse - drops) >> 2;
        pcm[i] = (int16_t)((air * wind + drops * rain) >> 11);
    }
    start_notes();
    for (unsigned j = 0; j < VOICES; ++j) {
        bell_t *v = &bells[j];
        for (unsigned i = 0; i < PERIOD && v->remaining; ++i) {
            unsigned t = 24000U - v->remaining;
            int32_t amplitude = (int32_t)(t < 192 ? t * 16 : 3072) * (int32_t)v->remaining / 24000;
            int32_t wave = 3 * sine_table[v->phase >> 24] + sine_table[(v->phase >> 23) & 255];
            pcm[i] += (int16_t)((wave * amplitude) >> 16);
            v->phase += v->step;
            --v->remaining;
        }
    }
    int target = (env & (1U << 16)) ? 0 : 256;
    for (unsigned i = 0; i < PERIOD; ++i) {
        if (gain < target)
            ++gain;
        else if (gain > target)
            --gain;
        pcm[i] = (int16_t)((pcm[i] * gain) / 256);
    }
}

static void audio_worker(void *unused)
{
    (void)unused;
    for (unsigned i = 0; i < 256; ++i)
        sine_table[i] = (int16_t)(8191 * sinf(i * (6.283185307f / 256)));
    audio_device_t *dev = NULL;
    audio_stream_t *stream = NULL;
    error_code_t rc = audio_init();
    if (rc == IM_OK)
        rc = audio_device_get("pwma-playback", &dev);
    audio_stream_open_config_t cfg = {
        .stream = {.format = {.sample_rate = IM_AUDIO_SAMPLE_RATE_48000_HZ,
                              .sample_width = IM_AUDIO_SAMPLE_WIDTH_16_BITS,
                              .channels = 1},
                   .period_frames = PERIOD,
                   .period_count = PERIODS,
                   .min_start_frames = PERIOD * 4},
        .buffer = {.data = ring, .data_bytes = sizeof(ring)}};
    if (rc == IM_OK)
        rc = audio_stream_open(dev, &cfg, &stream);
    unsigned boot = 0, sent = PERIOD;
    while (rc == IM_OK) {
        audio_delay_info_t delay = {0};
        rc = audio_stream_delay_get(stream, &delay);
        if (rc != IM_OK)
            break;
        if (delay.queued_frames >= PERIOD * 5U) {
            uint32_t events = 0;
            rc = audio_stream_wait(
                stream, AUDIO_EVENT_PERIOD_DONE | AUDIO_EVENT_XRUN | AUDIO_EVENT_ERROR, 4, &events);
            if (rc == IM_ERR_TIMEOUT)
                rc = IM_OK;
            if (events & AUDIO_EVENT_XRUN)
                __atomic_fetch_add(&xruns, 1, __ATOMIC_RELAXED);
            if (events & (AUDIO_EVENT_XRUN | AUDIO_EVENT_ERROR)) {
                rc = audio_stream_stop(stream, AUDIO_STOP_MODE_DROP);
                __atomic_store_n(&active, false, __ATOMIC_RELEASE);
                boot = 0;
                sent = PERIOD;
            }
            continue;
        }
        if (sent == PERIOD) {
            if (boot < USB_AUDIO_BOOT_FRAMES) {
                for (unsigned i = 0; i < PERIOD; ++i)
                    pcm[i] = usb_audio_boot_sample(boot++);
            } else
                synthesize();
            sent = 0;
        }
        uint32_t n = 0;
        rc = audio_stream_write(stream, pcm + sent, PERIOD - sent, &n);
        if (rc == IM_ERR_NOT_READY || rc == IM_ERR_BUSY) {
            audio_stream_state_t state;
            rc = audio_stream_state_get(stream, &state);
            if (rc == IM_OK && state == AUDIO_STREAM_STATE_XRUN) {
                __atomic_fetch_add(&xruns, 1, __ATOMIC_RELAXED);
                rc = audio_stream_stop(stream, AUDIO_STOP_MODE_DROP);
                __atomic_store_n(&active, false, __ATOMIC_RELEASE);
                sent = PERIOD;
                boot = 0;
            }
            os_msleep(1);
            continue;
        }
        if (rc != IM_OK)
            break;
        sent += n;
        delay.queued_frames += n;
        __atomic_fetch_add(&written_frames, n, __ATOMIC_RELAXED);
        if (!active && delay.queued_frames >= PERIOD * 4) {
            rc = audio_stream_start(stream);
            if (rc == IM_OK)
                __atomic_store_n(&active, true, __ATOMIC_RELEASE);
        }
        if (!n)
            os_msleep(1);
    }
    __atomic_store_n(&last_error, (rc == IM_OK ? -1 : (int)rc), __ATOMIC_RELEASE);
    __atomic_store_n(&active, false, __ATOMIC_RELEASE);
    if (stream) {
        audio_stream_stop(stream, AUDIO_STOP_MODE_DROP);
        audio_stream_close(stream);
    }
}

void mountain_audio_start(void)
{
    if (!os_thread_create("mtn-sound", 8192, audio_worker, NULL))
        __atomic_store_n(&last_error, -1, __ATOMIC_RELEASE);
}

void mountain_audio_status(void)
{
    os_enter_critical();
    unsigned notes = played_notes;
    os_exit_critical();
    im_shell_printf("MTN audio active=%u notes=%u frames=%u xruns=%u error=%d\n",
                    __atomic_load_n(&active, __ATOMIC_ACQUIRE), notes,
                    __atomic_load_n(&written_frames, __ATOMIC_RELAXED),
                    __atomic_load_n(&xruns, __ATOMIC_RELAXED),
                    __atomic_load_n(&last_error, __ATOMIC_ACQUIRE));
}
