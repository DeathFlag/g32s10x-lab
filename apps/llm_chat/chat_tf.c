#include "chat_tf.h"
#include "board_msc.h"
#include "im_msc.h"
#include "im_msc_device.h"
#include "im_log.h"
#include <sys/stat.h>

#if defined(CHAT_REVIEW_SELFTEST) && defined(CONFIG_DFS_ROOT_DEVICE_RAMDISK)
#include "llm_file.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
/* Only the fresh RAM root is written; never a NAND/MSC mount. Exercise the
 * board's real POSIX/DFS ABI, sector crossings, seek, size and close behavior. */
static void review_file_io(void)
{
    const char *path="/llm-file-check.bin";
    uint8_t expected[513],actual[513];
    llm_file file={0};
    int fd=-1,ok=0;
    for(unsigned i=0;i<sizeof(expected);++i)expected[i]=(uint8_t)(i*17U);
    fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
    if(fd<0)goto done;
    for(unsigned i=0;i<9U;++i)
        if(write(fd,expected,sizeof(expected))!=(ssize_t)sizeof(expected))goto done;
    {int ret=close(fd);fd=-1;if(ret)goto done;}
    if(llm_file_open(&file,path) || file.store.size!=4617U)goto done;
    if(llm_store_read(&file.store,4104U,actual,sizeof(actual),NULL) ||
       memcmp(actual,expected,sizeof(actual)))goto done;
    if(llm_store_read(&file.store,512U,actual,2U,NULL) ||
       actual[0]!=expected[512] || actual[1]!=expected[0])goto done;
    if(llm_store_read(&file.store,4095U,actual,2U,NULL) ||
       actual[0]!=expected[504] || actual[1]!=expected[505])goto done;
    if(llm_store_read(&file.store,4616U,actual,2U,NULL)!=LLM_STORE_RANGE)goto done;
    if(llm_file_close(&file))goto done;
    if(llm_store_read(&file.store,0U,actual,1U,NULL)==0)goto done;
    ok=1;
done:
    if(fd>=0)close(fd);
    if(llm_file_close(&file))ok=0;
    if(unlink(path))ok=0;
    if(ok)IM_LOGI("REVIEW|file_io|PASS|medium=ramdisk|bytes=4617");
    else IM_LOGE("REVIEW|file_io|FAIL|medium=ramdisk");
}
#endif

void chat_tf_init(void)
{
    im_msc_card_info_t card;
    im_msc_io_state_t io;
    im_msc_device_t *device;
    error_code_t ret;
#if defined(CHAT_REVIEW_SELFTEST) && defined(CONFIG_DFS_ROOT_DEVICE_RAMDISK)
    review_file_io();
#endif
    ret=board_msc_register_devices();
    if(ret==IM_OK)ret=im_msc_device_start(1U);
    if(ret!=IM_OK) {
        IM_LOGW("TF|start_failed|code=%d",(int)ret);
        return;
    }
    device=im_msc_device_get(1U);
    ret=im_msc_card_info_get(device,&card);
    if(ret==IM_ERR_NO_DEVICE) {
        IM_LOGI("TF|absent|ctrl=1");
        return;
    }
    if(ret!=IM_OK) {
        IM_LOGW("TF|card_info_failed|code=%d",(int)ret);
        return;
    }
    IM_LOGI("TF|available|ctrl=1|blocks=%llu|block_bytes=%lu",
            (unsigned long long)card.block_count,(unsigned long)card.block_size);
#ifdef LLM_TF_DMA
    ret=im_msc_device_dma_mode_set(1U,HAL_MSC_DMA_ADMA2_IRQ);
    if(ret==IM_OK)IM_LOGI("TF|dma|mode=ADMA2");
    else IM_LOGW("TF|dma_fallback|code=%d",(int)ret);
#endif
    ret=im_msc_device_io_state_get(1U,&io);
    if(ret==IM_OK)IM_LOGI("TF|bus|width=%u|mode=%u|hz=%lu",
        (unsigned)io.bus_width,(unsigned)io.speed_mode,
        (unsigned long)io.actual_frequency_hz);
    /* Mounting is handled synchronously by the SDK's DFS MSC event adapter.
     * File sources use explicit paths and O_RDONLY; auto-format is forbidden. */
    struct stat st;
    IM_LOGI("TF|mount|path=/mscblk1p0|present=%d",
        stat("/mscblk1p0",&st)==0 && S_ISDIR(st.st_mode));
}
