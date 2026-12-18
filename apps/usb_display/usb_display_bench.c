/* Optional serial bench tools. The media worker holds the last submitted local
 * UI buffer steady until the capture finishes. */
#include "usb_display_bench.h"
#include "usb_display_hub.h"
#include "usb_display_input.h"
#include "usb_display_audio_pcm.h"
#include "ui/core/hub_draw.h"
#include "ui/core/hub_simd.h"
#include "im_shell.h"
#include "im_time.h"
#include "im_cache.h"
#include "os/os.h"
#include "ll_dpu.h"
#include <stdlib.h>
#include <string.h>

enum { VIDEO_PROBE_POINTS = 9, VIDEO_PROBE_MAX = 96 };
typedef struct {
    uint32_t sequence, status;
    unsigned format;
    bool rectangle;
    uint32_t points[VIDEO_PROBE_POINTS];
} video_probe_t;

static volatile bool video_trace;
static video_probe_t video_probes[VIDEO_PROBE_MAX];
static unsigned video_probes_count, video_probes_total, video_scans;
static uint32_t video_scan_first, video_scan_last, video_scan_max_gap;

/* The handheld RT theme has its own strong implementation for frame pacing. */
__attribute__((weak)) void fb_dpu_on_scan_end(uint32_t stamp_us)
{
    if (!video_trace) return;
    if (video_scans == 0U) {
        video_scan_first = stamp_us;
    } else {
        uint32_t gap = stamp_us - video_scan_last;
        if (gap > video_scan_max_gap) video_scan_max_gap = gap;
    }
    video_scan_last = stamp_us;
    video_scans++;
}

void usb_display_bench_video(const fb_layer_config_t *frame, uint32_t sequence, bool rectangle)
{
    if (!video_trace) return;
    video_probe_t probe = {.sequence = sequence, .status = ll_dpu_get_status(DPU),
                           .format = frame->format, .rectangle = rectangle};
    for (unsigned row = 0; row < 3U; row++) {
        unsigned y = frame->height * (row + 1U) / 4U;
        for (unsigned col = 0; col < 3U; col++) {
            unsigned x = frame->width * (col + 1U) / 4U;
            uint32_t pixel;
            if (frame->format == FB_PIXEL_FORMAT_NV12) {
                const uint8_t *luma = (const uint8_t *)frame->y.addr + y * frame->y.stride_bytes + x;
                const uint8_t *uv = (const uint8_t *)frame->uv.addr +
                    (y / 2U) * frame->uv.stride_bytes + (x & ~1U);
                sys_cache_data_invalidate_by_addr(luma, 1);
                sys_cache_data_invalidate_by_addr(uv, 2);
                pixel = ((uint32_t)*luma << 16) | ((uint32_t)uv[0] << 8) | uv[1];
            } else {
                unsigned bpp = (frame->format == FB_PIXEL_FORMAT_RGB565 ||
                                frame->format == FB_PIXEL_FORMAT_YUV422) ? 2U : 4U;
                const uint8_t *rgb = (const uint8_t *)frame->rgb.addr + y * frame->rgb.stride_bytes + x * bpp;
                sys_cache_data_invalidate_by_addr(rgb, bpp);
                pixel = bpp == 2U ? *(const uint16_t *)rgb : *(const uint32_t *)rgb;
            }
            probe.points[row * 3U + col] = pixel;
        }
    }
    os_enter_critical();
    if (video_trace) {
        video_probes_total++;
        if (video_probes_count < VIDEO_PROBE_MAX)
            video_probes[video_probes_count++] = probe;
    }
    os_exit_critical();
}

static int trace_video(const char *arg)
{
    if (strcmp(arg, "on") == 0) {
        os_enter_critical();
        video_probes_count = video_probes_total = video_scans = 0U;
        video_scan_first = video_scan_last = video_scan_max_gap = 0U;
        video_trace = true;
        os_exit_critical();
        im_shell_printf("VIDEO_TRACE on\r\n");
        return 0;
    }
    if (strcmp(arg, "off") != 0) return -1;
    os_enter_critical();
    video_trace = false;
    os_exit_critical();
    im_shell_printf("VIDEO_TRACE total=%u recorded=%u scans=%u scan_span_us=%u max_scan_gap_us=%u\r\n",
                    video_probes_total, video_probes_count, video_scans,
                    video_scan_last - video_scan_first, video_scan_max_gap);
    for (unsigned i = 0; i < video_probes_count; i++) {
        const video_probe_t *p = &video_probes[i];
        im_shell_printf("VIDEO_FRAME %u %u %u %08x", (unsigned)p->sequence, p->format,
                        (unsigned)p->rectangle, (unsigned)p->status);
        for (unsigned n = 0; n < VIDEO_PROBE_POINTS; n++) im_shell_printf(" %06x", (unsigned)p->points[n]);
        im_shell_printf("\r\n");
    }
    return 0;
}

static void send_base64(const uint8_t *bytes,unsigned size)
{
    static const char table[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char line[225];
    for(unsigned offset=0;offset<size;){
        unsigned width=0;
        while(offset<size&&width<sizeof(line)-1){
            unsigned count=size-offset,a=bytes[offset++];
            unsigned b=count>1?bytes[offset++]:0,c=count>2?bytes[offset++]:0;
            line[width++]=table[a>>2];
            line[width++]=table[((a&3)<<4)|(b>>4)];
            line[width++]=count>1?table[((b&15)<<2)|(c>>6)]:'=';
            line[width++]=count>2?table[c&63]:'=';
        }
        line[width]='\0';
        im_shell_printf("D%s\r\n",line);
    }
}

static unsigned run(const uint16_t *input,unsigned count)
{
    unsigned length=1;
    while(length<count&&length<128&&input[length]==input[0])length++;
    return length;
}

static unsigned encode_row(const uint16_t *pixels,unsigned width,uint8_t *out)
{
    unsigned used=0;
    for(unsigned x=0;x<width;){
        unsigned length=run(pixels+x,width-x);
        if(length>=3){
            out[used++]=(uint8_t)(0x80U|(length-1U));
            out[used++]=(uint8_t)pixels[x];
            out[used++]=(uint8_t)(pixels[x]>>8);
            x+=length;
        }else{
            unsigned first=x++;
            while(x<width&&x-first<128&&run(pixels+x,width-x)<3)x++;
            out[used++]=(uint8_t)(x-first-1);
            for(unsigned i=first;i<x;i++){
                out[used++]=(uint8_t)pixels[i];
                out[used++]=(uint8_t)(pixels[i]>>8);
            }
        }
    }
    return used;
}

static int capture(bool video)
{
    hub_ui_t state;
    const uint16_t *pixels=NULL;
    if(!video)pixels=usb_hub_bench_acquire(&state);
    else if(usb_hub_bench_request_video()){
        uint32_t start=sys_time_get_ms();
        do{
            os_msleep(5);
            pixels=usb_hub_bench_video_snapshot(&state);
        }while(!pixels&&(uint32_t)(sys_time_get_ms()-start)<500);
        if(!pixels)usb_hub_bench_release();
    }
    if(!pixels){
        im_shell_printf("HUBCAP busy; %s frame unavailable\r\n",video?"video":"UI");
        return -1;
    }
    int w,h;hub_ui_size(&state,&w,&h);
    uint16_t row[854];
    uint8_t encoded[3*854];
    uint32_t hash=2166136261U;
    im_shell_printf("HUBCAP %dx%d rot=%u\r\n",w,h,state.rotation*90U);
    for(int y=0;y<h;y++){
        for(int x=0;x<w;x++){
            int px,py;hub_ui_to_panel(&state,x,y,&px,&py);
            row[x]=pixels[py*state.panel_w+px];
            hash=(hash^row[x])*16777619U;
        }
        im_shell_printf("R%d\r\n",y);
        send_base64(encoded,encode_row(row,(unsigned)w,encoded));
    }
    usb_hub_bench_release();
    im_shell_printf("HUBCAP END %08lx\r\n",(unsigned long)hash);
    return 0;
}

enum { BENCH_PIXELS=4096,BENCH_ROUNDS=160 };
static _Alignas(16) uint16_t input[BENCH_PIXELS],reference_unaligned[BENCH_PIXELS+1],accelerated[BENCH_PIXELS];
static uint16_t *const reference=reference_unaligned+1;

__attribute__((noinline,optimize("no-tree-vectorize")))
static void scalar_span(unsigned operation)
{
    if(operation==0){
        for(unsigned i=0;i<BENCH_PIXELS;i++)reference[i]=hub_blend(reference[i],0x9273,96);
    }else if(operation==1){
        for(unsigned i=0;i<BENCH_PIXELS;i++)reference[i]=hub_blend(reference[i],input[i],96);
    }else{
        /* Mismatched source/destination alignment selects the production LUT. */
        hub_ui_copy_brightness(reference,input,BENCH_PIXELS,operation==2?63:100,operation==2?100:29);
    }
}

static int benchmark(void)
{
    hub_ui_t frame;
    if(!usb_hub_bench_acquire(&frame)){
        im_shell_printf("HUBDRAW busy; benchmark requires a local UI frame\r\n");
        return -1;
    }
    unsigned errors=0;
    for(unsigned operation=0;operation<4;operation++){
        for(unsigned i=0;i<BENCH_PIXELS;i++){
            input[i]=(uint16_t)(i*31337U);
            reference[i]=accelerated[i]=(uint16_t)(i*47U);
        }
        uint64_t begin=sys_time_get_us();
        for(unsigned n=0;n<BENCH_ROUNDS;n++)scalar_span(operation);
        uint32_t scalar=(uint32_t)(sys_time_get_us()-begin);
        begin=sys_time_get_us();
        for(unsigned n=0;n<BENCH_ROUNDS;n++){
            if(operation==0)hub_blend_span(accelerated,NULL,0x9273,BENCH_PIXELS,96);
            else if(operation==1)hub_blend_span(accelerated,input,0,BENCH_PIXELS,96);
            else hub_ui_copy_brightness(accelerated,input,BENCH_PIXELS,operation==2?63:100,operation==2?100:29);
        }
        uint32_t vector=(uint32_t)(sys_time_get_us()-begin);
        unsigned mismatch=0;
        for(unsigned i=0;i<BENCH_PIXELS;i++)mismatch+=reference[i]!=accelerated[i];
        errors+=mismatch;
        im_shell_printf("HUBDRAW %s pixels=%u scalar_us=%lu vector_us=%lu mismatch=%u\r\n",
            operation==0?"rect":operation==1?"background":operation==2?"brightness":"brighten",
            BENCH_PIXELS*BENCH_ROUNDS,(unsigned long)scalar,(unsigned long)vector,mismatch);
    }
    usb_hub_bench_release();
    return errors?-1:0;
}

static int benchmark_fir(void)
{
    static usb_audio_pcm_t reference, vector;
    static int16_t scalar_out[USB_AUDIO_PERIOD], vector_out[USB_AUDIO_PERIOD];
    const unsigned rounds=144;
    uint32_t random=0x20164e09U;
    for(unsigned i=0;i<USB_AUDIO_FIFO_FRAMES;i++){
        random=random*1664525U+1013904223U;
        reference.samples[i]=(int16_t)(random>>16);
    }
    memcpy(reference.samples+USB_AUDIO_FIFO_FRAMES,reference.samples,
           (USB_AUDIO_FIR_TAPS-1U)*sizeof(int16_t));
    vector=reference;
    uint64_t scalar_us=0,vector_us=0;
    unsigned mismatch=0;
    for(unsigned round=0;round<rounds;round++){
        unsigned head=round ? (round*53U)&(USB_AUDIO_FIFO_FRAMES-1U) : 0;
        unsigned phase=(round*2329U+1U)&65535U;
        vector.head=reference.head=head;
        vector.phase=reference.phase=phase;
        vector.count=reference.count=USB_AUDIO_QUEUE_TARGET-USB_AUDIO_DMA_TARGET;
        vector.correction=reference.correction=0;
        vector.gain=reference.gain=32768;

        uint64_t started=sys_time_get_us();
        usb_audio_pcm_render_scalar(&reference,scalar_out,USB_AUDIO_PERIOD,USB_AUDIO_DMA_TARGET);
        scalar_us+=sys_time_get_us()-started;
        started=sys_time_get_us();
        usb_audio_pcm_render(&vector,vector_out,USB_AUDIO_PERIOD,USB_AUDIO_DMA_TARGET);
        vector_us+=sys_time_get_us()-started;
        for(unsigned i=0;i<USB_AUDIO_PERIOD;i++)mismatch+=scalar_out[i]!=vector_out[i];
    }
    im_shell_printf("HUBFIR frames=%u blocks=%u scalar_render_us=%llu aie_render_us=%llu mismatch=%u\r\n",
                    rounds*USB_AUDIO_PERIOD,rounds,(unsigned long long)scalar_us,
                    (unsigned long long)vector_us,mismatch);
    return mismatch?-1:0;
}

static int number(const char *text,int max)
{
    char *end;
    long value=strtol(text,&end,10);
    return end!=text&&!*end&&value>=0&&value<=max?(int)value:-1;
}

int usb_display_bench_command(int argc,char **argv)
{
    if(argc==2 && strcmp(argv[0],"owner")==0) {
        int mask=number(argv[1],30);
        bool ok=mask>=0 && hub_input_select(mask);
        im_shell_printf("OWNER accepted=%u\r\n",ok);
        return ok?0:-1;
    }
    if(argc==2 && strcmp(argv[0],"consumer")==0) {
        int enabled=number(argv[1],1);
        if(enabled<0)return -1;
        hub_input_legacy_consumer(enabled!=0);
        return 0;
    }
    if(argc==5 && strcmp(argv[0],"input")==0) {
        int id=number(argv[1],4),down=number(argv[2],1);
        int x=number(argv[3],32767),y=number(argv[4],32767);
        bool ok=id>0 && down>=0 && x>=0 && y>=0 &&
            hub_input_event(id,down,x,y);
        im_shell_printf("INPUT accepted=%u\r\n",ok);
        return ok?0:-1;
    }
    if(argc==1&&strcmp(argv[0],"capture")==0)return capture(false);
    if(argc==2&&strcmp(argv[0],"capture")==0&&strcmp(argv[1],"video")==0)return capture(true);
    if(argc==1&&strcmp(argv[0],"draw")==0)return benchmark();
    if(argc==1&&strcmp(argv[0],"fir")==0)return benchmark_fir();
    if(argc==2&&strcmp(argv[0],"video")==0)return trace_video(argv[1]);
    if(argc==2&&strcmp(argv[0],"theme")==0){
        bool queued=usb_hub_bench_theme(argv[1]);
        im_shell_printf("HUBBENCH theme=%s queued=%u\r\n",argv[1],queued);
        return queued?0:-1;
    }
    if(argc==2&&strcmp(argv[0],"rotate")==0){
        int rotation=number(argv[1],3);
        if(rotation>=0){usb_hub_command(0x32,(uint8_t)rotation);return 0;}
    }
    if(argc==3&&strcmp(argv[0],"touch")==0){
        int x=number(argv[1],853),y=number(argv[2],853);
        if(x>=0&&y>=0){
            bool consumed=usb_hub_bench_touch(x,y);
            im_shell_printf("HUBBENCH touch consumed=%u\r\n",consumed);
            return consumed?0:-1;
        }
    }
    if(argc==4&&strcmp(argv[0],"touch")==0){
        bool up=strcmp(argv[1],"up")==0;
        int x=number(argv[2],853),y=number(argv[3],853);
        if(up||strcmp(argv[1],"down")==0||strcmp(argv[1],"move")==0){
            int result=usb_hub_bench_point(!up,x,y);
            im_shell_printf("HUBBENCH touch route=%d\r\n",result);
            return result<0?-1:0;
        }
    }
    if(argc==6&&strcmp(argv[0],"drag")==0){
        int x0=number(argv[1],853),y0=number(argv[2],853);
        int x1=number(argv[3],853),y1=number(argv[4],853),steps=number(argv[5],40);
        if(x0>=0&&y0>=0&&x1>=0&&y1>=0&&steps>0&&usb_hub_bench_point(true,x0,y0)>=0){
            for(int i=1;i<=steps;i++){
                os_msleep(21);
                (void)usb_hub_bench_point(true,x0+(x1-x0)*i/steps,y0+(y1-y0)*i/steps);
            }
            int result=usb_hub_bench_point(false,x1,y1);
            if(result<0)(void)usb_hub_bench_point(false,x0,y0);
            im_shell_printf("HUBBENCH drag route=%d\r\n",result);
            return result<0?-1:0;
        }
    }
    if(argc==4&&strcmp(argv[0],"clock")==0){
        int hour=number(argv[1],23),minute=number(argv[2],59),second=number(argv[3],59);
        if(hour>=0&&minute>=0&&second>=0){
            usb_hub_command(0x34,(uint8_t)hour);
            usb_hub_command(0x35,(uint8_t)minute);
            usb_hub_command(0x36,(uint8_t)second);
            return 0;
        }
    }
    im_shell_printf("usage: usb_display bench capture [video] | draw | fir | video on/off | theme ID | rotate 0-3\r\n"
                    "       usb_display bench touch [down/move/up] X Y | drag X0 Y0 X1 Y1 steps | clock H M S\r\n");
    return -1;
}
