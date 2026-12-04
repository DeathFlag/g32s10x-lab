/* G32S107 EVB playback-only assembly. Generic SDK BSP remains unchanged.
 * PC07 powers both amplifier SD and the microphone/AND-gate rail. This
 * application exposes NO capture device, so playback may own that signal.
 * The PWMA adapter enables it only after FST_WAVE, and disables it before
 * stopping DMA/PWM. The worker starts near LOW duty and smoothly establishes the midpoint bias. */
#include "main/board_audio.h"
#include "board_pins.h"
#include "im_pwma_adapter.h"
#include "im_audio_dma_transport.h"
#include "im_audio_pdma_backend.h"
#include "im_audio_transport.h"

static const im_gpio_signal_t power = BOARD_AUDIO_POWER_EN;
static error_code_t speaker_enable(void *unused, bool enabled)
{
    (void)unused;
    return enabled ? im_gpio_signal_enable(&power) : im_gpio_signal_disable(&power);
}
static im_pwma_adapter_config_t pwma_config = {
    .data_type=IM_PWMA_DATA_SIGNED, .endian=IM_PWMA_ENDIAN_LITTLE,
    .init_level=IM_PWMA_LEVEL_LOW, .idle_level=IM_PWMA_LEVEL_LOW,
    .prescaler=0U, .period_threshold=200000000U/48000U,
    .module_clock_hz=200000000U, .volume_gain=0U, .volume_down=false,
    .speaker_enable_set=speaker_enable,
};
static im_pwma_adapter_t pwma;
static im_audio_dma_transport_t transport;
static im_audio_pdma_backend_t backend;
static im_audio_stream_transport_t transport_desc;
static audio_device_t devices[] = {{
    .name="pwma-playback", .controller=&pwma.controller,
    .direction=AUDIO_DIRECTION_PLAYBACK, .transport=&transport_desc,
    .clock_domain_id=AUDIO_CLOCK_DOMAIN_LOCAL_MTIME,
}};
static const board_audio_config_t config = {.devices=devices,.device_count=1U};

const board_audio_config_t *board_audio_config_get(void) { return &config; }
error_code_t board_audio_register(void)
{
    static bool registered;
    if(registered)return IM_OK;
    error_code_t ret=speaker_enable(NULL,false);
    if(ret!=IM_OK)return ret;
    ret=im_pwma_adapter_register(&pwma,IM_PWMA_INSTANCE_0,&pwma_config);
    if(ret!=IM_OK)return ret;
    ret=im_audio_pdma_backend_init(&backend);
    if(ret!=IM_OK)return ret;
    ret=im_audio_dma_transport_register(&transport,&pwma.controller,
        IM_AUDIO_STREAM_PLAYBACK,0U,&im_audio_pdma_backend_ops,&backend);
    if(ret!=IM_OK)return ret;
    transport_desc.ops=&im_audio_dma_transport_provider_ops;
    transport_desc.context=&transport;
    transport_desc.transfer_mode=IM_AUDIO_TRANSFER_DMA;
    registered=true;
    return IM_OK;
}
