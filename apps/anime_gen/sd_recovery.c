#include "msc-core.h"
#include "im_msc_device.h"
#include "anime_board.h"
#include "anima/prompt_cache.h"
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <systick.h>

error_code_t __real_msc_send_cmd_data(struct msc_host *,struct msc_cmd *,struct msc_data *);

/* The SDK resets the host data line after a FIFO timeout. Confirm that the
 * card is ready for a transfer before replaying the same logical sector(s). */
static int restore_transfer_state(struct msc_host *host)
{
    uint64_t deadline=systick_get_time_us()+3000000U;
    int stopped=0;
    do {
        uint32_t status=0;
        error_code_t rc=msc_send_status(host->card,&status);
        unsigned state=R1_CURRENT_STATE(status);
        if(rc==IM_OK) {
            if(status&(R1_ADDRESS_ERROR|R1_BLOCK_LEN_ERROR|R1_WP_VIOLATION|
                       R1_CARD_IS_LOCKED|R1_CARD_ECC_FAILED))return -1;
            if(state==R1_STATE_TRAN && (status&R1_READY_FOR_DATA))return 0;
            if(state!=R1_STATE_DATA && state!=R1_STATE_RCV && state!=R1_STATE_PRG &&
               state!=R1_STATE_TRAN)return -1;
        }
        if(!stopped && (rc!=IM_OK || state==R1_STATE_DATA || state==R1_STATE_RCV)) {
            struct msc_cmd stop={.opcode=MSC_STOP_TRANSMISSION,.resp_type=MSC_RSP_R1B};
            (void)__real_msc_send_cmd_data(host,&stop,NULL);
            stopped=1;
        }
        systick_delay_us(1000U);
    } while(systick_get_time_us()<deadline);
    return -1;
}

/* Linked only into the drawing app. The block layer holds the card's I/O
 * claim until this function returns. Replay identical bytes at the same LBA. */
error_code_t __wrap_msc_send_cmd_data(struct msc_host *host,struct msc_cmd *cmd,struct msc_data *data)
{
    error_code_t rc=__real_msc_send_cmd_data(host,cmd,data);
    if(host && host->index==1 && (rc!=IM_OK || (cmd && cmd->opcode==MSC_GO_IDLE_STATE)))
        anima_text_media_changed();
    if((rc!=IM_ERR_TIMEOUT && rc!=IM_ERR_IO) || !host || host->index!=1 || !host->card ||
       !msc_card_sd(host->card) || !cmd || !data || !data->blocks ||
       (cmd->opcode!=MSC_READ_MULTIPLE_BLOCK && cmd->opcode!=MSC_WRITE_MULTIPLE_BLOCK &&
        cmd->opcode!=MSC_READ_SINGLE_BLOCK && cmd->opcode!=MSC_WRITE_BLOCK))return rc;

    if(restore_transfer_state(host))return rc;
    printf("ANIME SD recovered CMD%lu at block %lu, replaying %lu blocks\n",
           (unsigned long)cmd->opcode,(unsigned long)cmd->arg,(unsigned long)data->blocks);
    /* The SDK's post-decrement wraps its unsigned retries counter on failure. */
    cmd->retries=0;
    cmd->error=IM_OK;
    data->error=IM_OK;
    data->bytes_xfered=0;
    rc=__real_msc_send_cmd_data(host,cmd,data);
    if(rc!=IM_OK)(void)restore_transfer_state(host);
    return rc;
}

/* Measure both transfer policies on the actual card. The SDK supplies a
 * cache-aligned bounce buffer for misaligned DMA. Check those edge bytes too. */
void anime_sd_tune(void)
{
    anime_register_sd_window();
    anime_register_text_storage();
    anime_register_gallery_hash();
    enum { CHUNK=65536, N=16 };
    const char *scratch=ANIME_DIR "/aspeed.tmp";
    int src=open(ANIME_DIR "/clip.anq",O_RDONLY),fd=-1,created=0,fast=0;
    if(src<0)return;
    uint8_t *gold=memalign(64,N*CHUNK),*area=memalign(64,CHUNK+128);
    uint64_t pio=0,dma=0;
    if(!gold || !area || im_msc_device_dma_mode_set(1,HAL_MSC_DMA_PIO_POLL)!=IM_OK)goto done;
    for(unsigned mode=0;mode<2;mode++){
        if(mode && im_msc_device_dma_mode_set(1,HAL_MSC_DMA_SDMA_IRQ)!=IM_OK)goto done;
        if(lseek(src,65536,SEEK_SET)!=65536)goto done;
        for(unsigned i=0;i<N;i++){
            unsigned offset=(i&1)?1:64;
            memset(area,0xa5,CHUNK+128);
            uint64_t start=systick_get_time_us();
            ssize_t n=read(src,area+offset,CHUNK);
            uint64_t elapsed=systick_get_time_us()-start;
            if(n!=CHUNK || area[offset-1]!=0xa5 || area[offset+CHUNK]!=0xa5)goto done;
            if(!mode){memcpy(gold+i*CHUNK,area+offset,CHUNK);pio+=elapsed;}
            else{if(memcmp(gold+i*CHUNK,area+offset,CHUNK))goto done;dma+=elapsed;}
        }
    }
    if(dma*105>=pio*100)goto done;
    fd=open(scratch,O_RDWR|O_CREAT|O_EXCL,0600);
    if(fd<0)goto done;
    created=1;
    memcpy(area+1,gold,CHUNK);
    if(write(fd,area+1,CHUNK)!=CHUNK || write(fd,gold+CHUNK,CHUNK)!=CHUNK)goto done;
    {int err=close(fd);fd=-1;if(err)goto done;}
    if(im_msc_device_dma_mode_set(1,HAL_MSC_DMA_PIO_POLL)!=IM_OK)goto done;
    fd=open(scratch,O_RDONLY);
    for(unsigned i=0;i<2;i++)
        if(fd<0 || read(fd,area,CHUNK)!=CHUNK || memcmp(gold+i*CHUNK,area,CHUNK))goto done;
    fast=im_msc_device_dma_mode_set(1,HAL_MSC_DMA_SDMA_IRQ)==IM_OK;
done:
    if(!fast)(void)im_msc_device_dma_mode_set(1,HAL_MSC_DMA_PIO_POLL);
    if(fd>=0)close(fd);
    if(created)unlink(scratch);
    close(src);free(area);free(gold);
    im_msc_io_state_t io={0};(void)im_msc_device_io_state_get(1,&io);
    printf("ANIME storage bytes=%u pio_us=%lu sdma_us=%lu selected=%s clock=%lu width=%u\n",
           CHUNK*N,(unsigned long)pio,(unsigned long)dma,fast?"SDMA":"PIO",
           (unsigned long)io.actual_frequency_hz,(unsigned)io.bus_width);
}
