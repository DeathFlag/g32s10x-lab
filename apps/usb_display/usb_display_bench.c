/* Optional serial bench tools. The capture uses the last submitted local UI
 * buffer, and the RX task holds that buffer steady until the dump finishes. */
#include "usb_display_bench.h"
#include "usb_display_hub.h"
#include "ui/core/hub_draw.h"
#include "ui/core/hub_simd.h"
#include "im_shell.h"
#include "im_time.h"
#include <stdlib.h>
#include <string.h>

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

static int capture(void)
{
    hub_ui_t state;
    const uint16_t *pixels=usb_hub_bench_acquire(&state);
    if(!pixels){
        im_shell_printf("HUBCAP busy; capture requires a local UI frame\r\n");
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
        hub_ui_copy_brightness(reference,input,BENCH_PIXELS,63,100);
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
    for(unsigned operation=0;operation<3;operation++){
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
            else hub_ui_copy_brightness(accelerated,input,BENCH_PIXELS,63,100);
        }
        uint32_t vector=(uint32_t)(sys_time_get_us()-begin);
        unsigned mismatch=0;
        for(unsigned i=0;i<BENCH_PIXELS;i++)mismatch+=reference[i]!=accelerated[i];
        errors+=mismatch;
        im_shell_printf("HUBDRAW %s pixels=%u scalar_us=%lu vector_us=%lu mismatch=%u\r\n",
            operation==0?"rect":operation==1?"background":"brightness",
            BENCH_PIXELS*BENCH_ROUNDS,(unsigned long)scalar,(unsigned long)vector,mismatch);
    }
    usb_hub_bench_release();
    return errors?-1:0;
}

static int number(const char *text,int max)
{
    char *end;
    long value=strtol(text,&end,10);
    return end!=text&&!*end&&value>=0&&value<=max?(int)value:-1;
}

int usb_display_bench_command(int argc,char **argv)
{
    if(argc==1&&strcmp(argv[0],"capture")==0)return capture();
    if(argc==1&&strcmp(argv[0],"draw")==0)return benchmark();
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
    if(argc==4&&strcmp(argv[0],"clock")==0){
        int hour=number(argv[1],23),minute=number(argv[2],59),second=number(argv[3],59);
        if(hour>=0&&minute>=0&&second>=0){
            usb_hub_command(0x34,(uint8_t)hour);
            usb_hub_command(0x35,(uint8_t)minute);
            usb_hub_command(0x36,(uint8_t)second);
            return 0;
        }
    }
    im_shell_printf("usage: usb_display bench capture | draw | rotate 0-3 | touch X Y | clock H M S\r\n");
    return -1;
}
