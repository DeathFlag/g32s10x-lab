"""Run the SDK's actual PDMA prepare validator with only hardware calls mocked."""
from pathlib import Path
import hashlib,re,subprocess,tempfile

def run(src,sdk):
    src=Path(src);sdk=Path(sdk)
    backend=sdk/'code/middleware/audio/audio_stream/transport/im_g32s10_pdma_backend.c'
    prefix='im_g32s10_pdma'
    limit='IM_G32S10_PDMA_DTC_MAX'
    if not backend.is_file():
        backend=backend.with_name('im_audio_pdma_backend.c')
        prefix='im_audio_pdma'
        limit='IM_AUDIO_PDMA_DTC_MAX'
    code=backend.read_text()
    def function(name):
        return re.search(r'^static (?:bool|error_code_t) '+name+r'\([^;]*?\)\n\{.*?^\}',code,re.M|re.S).group()
    def macro(path,name):return re.search(r'^#define '+name+r'\s+[^\n]+',path.read_text(),re.M).group()+'\n'
    defines=macro(sdk/'code/include/common/im_cache.h','IM_CACHE_MAX_LINE_SIZE_BYTES')
    defines+=macro(sdk/'code/middleware/dma/include/im_dma.h','IM_DMA_MAX_SEGMENT_COUNT')
    defines+=macro(backend,limit)
    adapter=sdk/'code/middleware/audio/audio_adapter/im_pwma_adapter.c'
    for name in ('IM_PWMA_DMA_BUS_WIDTH_BYTES','IM_PWMA_DMA_REQUEST_UNIT_BYTES'):defines+=macro(adapter,name)
    mocks=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "sdk_error.h"
#include "usb_display_audio_pcm.h"
#define IM_PARAM_CHECK(x) do {if(!(x))return IM_ERR_INVALID_PARAM;} while(0)
typedef enum {IM_AUDIO_DMA_MEMORY_TO_PERIPHERAL,IM_AUDIO_DMA_PERIPHERAL_TO_MEMORY} im_audio_dma_direction_t;
typedef enum {HAL_DMA_REQUEST_AIC_TX=1,HAL_DMA_REQUEST_PWMA_TX,HAL_DMA_REQUEST_AIC_RX,HAL_DMA_REQUEST_AIC_RX_LOOPBACK} hal_dma_request_t;
typedef enum {IM_DMA_BUS_WIDTH_8BIT=1,IM_DMA_BUS_WIDTH_16BIT=2,IM_DMA_BUS_WIDTH_32BIT=4} im_dma_bus_width_t;
typedef struct {int unused;} im_dma_t;
typedef void (*im_audio_dma_backend_period_cb_t)(void*,uint32_t,uint64_t);
typedef void (*im_audio_dma_backend_error_cb_t)(void*,uint32_t);
typedef struct {uintptr_t data_address;uint32_t request_id,bus_width_bytes,request_unit_bytes;} im_audio_dma_endpoint_t;
typedef struct {
    bool initialized,opened,running,stop_requested;im_dma_t dma;
    uint8_t request_id;void *event_context,*buffer;uintptr_t peripheral_address;
    uint32_t buffer_bytes,period_bytes,period_count,segment_index;
    im_audio_dma_direction_t direction;
    im_audio_dma_backend_period_cb_t period_cb;im_audio_dma_backend_error_cb_t error_cb;
} im_g32s10_pdma_backend_t;
static unsigned requests;
static void im_g32s10_pdma_callback(im_dma_t *d,error_code_t e,void *c){(void)d;(void)e;(void)c;}
static error_code_t im_dma_request(im_dma_t *dma,hal_dma_request_t request,im_dma_bus_width_t width,uint32_t unit,void(*callback)(im_dma_t*,error_code_t,void*),void *context)
{assert(dma&&context&&request==HAL_DMA_REQUEST_PWMA_TX&&width==IM_DMA_BUS_WIDTH_32BIT&&unit==8&&callback==im_g32s10_pdma_callback);requests++;return IM_OK;}
static void sys_cache_data_clean_invalidate_by_addr(void *buffer,uint32_t bytes){(void)buffer;(void)bytes;assert(0);}
'''
    main=r'''
static int16_t ring[USB_AUDIO_PERIOD*6] __attribute__((aligned(IM_CACHE_MAX_LINE_SIZE_BYTES)));
static void period_cb(void *p,uint32_t i,uint64_t t){(void)p;(void)i;(void)t;}
static void error_cb(void *p,uint32_t f){(void)p;(void)f;}
int main(void){
    im_g32s10_pdma_backend_t state={.initialized=true};void *handle=(void*)1;
    im_audio_dma_endpoint_t ep={.data_address=0x1000,.request_id=HAL_DMA_REQUEST_PWMA_TX,
        .bus_width_bytes=IM_PWMA_DMA_BUS_WIDTH_BYTES,.request_unit_bytes=IM_PWMA_DMA_REQUEST_UNIT_BYTES};
    assert(IM_ERR_INVALID_PARAM==1&&IM_CACHE_MAX_LINE_SIZE_BYTES==64);
    assert(im_g32s10_pdma_prepare(&state,&ep,IM_AUDIO_DMA_MEMORY_TO_PERIPHERAL,ring,480,6,period_cb,error_cb,NULL,&handle)==IM_ERR_INVALID_PARAM);
    assert(!handle&&!state.opened&&!requests);
    assert(im_g32s10_pdma_prepare(&state,&ep,IM_AUDIO_DMA_MEMORY_TO_PERIPHERAL,ring+1,USB_AUDIO_PERIOD*2,6,period_cb,error_cb,NULL,&handle)==IM_ERR_INVALID_PARAM);
    assert(!handle&&!state.opened&&!requests);
    assert(im_g32s10_pdma_prepare(&state,&ep,IM_AUDIO_DMA_MEMORY_TO_PERIPHERAL,ring,USB_AUDIO_PERIOD*2,6,period_cb,error_cb,NULL,&handle)==IM_OK);
    assert(handle==&state&&state.opened&&requests==1&&state.period_bytes==512&&state.buffer_bytes==sizeof(ring));
    for(unsigned i=0;i<state.period_count;i++)assert(((uintptr_t)ring+i*state.period_bytes)%IM_CACHE_MAX_LINE_SIZE_BYTES==0);
    puts("Audio SDK PDMA PASS: old 480 B rejected with error=1; new 512 B accepted; every period aligned; misaligned buffer rejected before DMA allocation");
}
'''
    functions='\n'.join(function(prefix+'_'+name) for name in ('request_unit_is_valid','bus_width_convert','request_matches_direction','prepare'))
    with tempfile.TemporaryDirectory(prefix='g32_audio_pdma_') as td:
        p=Path(td);(p/'sdk_error.h').write_text((sdk/'code/include/common/im_error.h').read_text());c=p/'test.c';exe=p/'test'
        c.write_text(defines+mocks.replace('im_g32s10_pdma',prefix)+functions+main.replace('im_g32s10_pdma',prefix))
        subprocess.run(['gcc','-std=c11','-O1','-g','-no-pie','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(src),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,timeout=10)
    print('PDMA validator source SHA256:',hashlib.sha256(backend.read_bytes()).hexdigest())
