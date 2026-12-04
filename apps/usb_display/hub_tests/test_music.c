#include "ui/core/hub_music.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void put32(uint8_t *p,uint32_t v){for(int i=0;i<4;i++)p[i]=(uint8_t)(v>>(i*8));}
static void put16(uint8_t *p,unsigned v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static uint32_t crc32(const uint8_t *p,uint32_t n){uint32_t crc=~0U;while(n--){crc^=*p++;for(int i=0;i<8;i++)crc=(crc>>1)^((crc&1)?0xedb88320U:0);}return ~crc;}
static uint8_t *make_asset(unsigned rotation,uint32_t *length)
{
    uint32_t base=16+480*854*2,each=12+96*24*2;*length=base+4*each;
    uint8_t *p=calloc(1,*length);assert(p);memcpy(p,"MUS1",4);p[4]=(uint8_t)rotation;p[5]=1;
    put16(p+6,3);put16(p+8,rotation&1?854:480);put16(p+10,rotation&1?480:854);put32(p+12,480*854*2);
    for(unsigned i=16;i<base;i+=2)put16(p+i,0x1843);
    for(unsigned i=0;i<4;i++){
        uint8_t *q=p+base+i*each;put32(q,i?1000+(i-1)*3000:0);put16(q+4,96);put16(q+6,24);put32(q+8,96*24*2);
        for(unsigned k=0;k<96*24;k++){q[12+k*2]=1;q[13+k*2]=(uint8_t)((k/96+i)%4?15:0);}
    }
    return p;
}
static bool upload(const uint8_t *blob,uint32_t bytes,uint32_t id,bool corrupt)
{
    uint8_t packet[8204]={0xaf,0x70,1,1};put32(packet+4,id);put32(packet+8,bytes);put32(packet+12,crc32(blob,bytes)^(corrupt?1:0));
    assert(hub_music_receive(packet,16,100));
    for(uint32_t offset=0;offset<bytes;){unsigned n=bytes-offset>8192?8192:bytes-offset;
        packet[2]=2;put32(packet+8,offset);memcpy(packet+12,blob+offset,n);assert(hub_music_receive(packet,n+12,120));offset+=n;}
    packet[2]=3;return hub_music_receive(packet,8,140);
}
static void state(uint32_t seq,uint32_t pos,uint32_t now,unsigned flags)
{
    uint8_t p[49]={0xaf,0x70,4,1};put32(p+4,seq);put32(p+8,pos);put32(p+12,150000);p[16]=(uint8_t)flags;
    for(unsigned i=0;i<32;i++)p[17+i]=(uint8_t)(40+i*6);assert(hub_music_receive(p,49,now));
}
int main(int argc,char **argv)
{
    unsigned pixels=480*854;uint16_t *mem=malloc((pixels+2)*2);assert(mem);mem[0]=0xabc1;mem[pixels+1]=0xdef2;
    for(unsigned rotation=0;rotation<4;rotation++){
        hub_music_reset();uint32_t bytes;uint8_t *blob=make_asset(rotation,&bytes);
        assert(upload(blob,bytes,10,false));assert(hub_music_sequence()==10&&hub_music_memory()==bytes);
        assert(!upload(blob,bytes,11,true));assert(hub_music_sequence()==10&&hub_music_memory()==bytes);
        uint32_t b=16+pixels*2;blob[b+12]=0;assert(!upload(blob,bytes,12,false));assert(hub_music_sequence()==10);blob[b+12]=1;
        uint8_t bad[16]={0xaf,0x70,1,1};put32(bad+4,99);put32(bad+8,HUB_MUSIC_LIMIT+1);assert(!hub_music_receive(bad,16,200));
        assert(!hub_music_receive(bad,3,200));
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rotation;hub_ui_action(&s,HUB_MUSIC,500);
        assert(s.music&&s.home&&s.user_home&&!s.settings);
        hub_button_t buttons[16];int n=hub_ui_buttons(&s,buttons);assert(n==5);
        for(int i=0;i<n;i++)assert(hub_ui_hit(&s,buttons[i].x+buttons[i].w/2,buttons[i].y+buttons[i].h/2)==buttons[i].action);
        for(unsigned j=0;j<120;j++){
            unsigned now=1000+j*40;state(10,j*80,now,15);hub_ui_render(&s,mem+1,now);
            assert(mem[0]==0xabc1&&mem[pixels+1]==0xdef2);
        }
        state(10,3000,0xfffffff0U,14);hub_ui_render(&s,mem+1,16);hub_ui_render(&s,mem+1,4000);
        s.video_valid=true;hub_ui_action(&s,HUB_MUSIC_RETURN,6000);assert(!s.music&&!s.home&&!s.user_home);
        hub_ui_action(&s,HUB_MUSIC,7000);hub_ui_action(&s,HUB_MUSIC_HOME,7000);assert(!s.music&&s.home&&s.user_home);
        free(blob);
    }
    hub_music_reset();assert(!hub_music_memory());
    if(argc==3){
        FILE *f=fopen(argv[1],"rb");assert(f);fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);assert(n>0&&n<=HUB_MUSIC_LIMIT);
        uint8_t *blob=malloc((size_t)n);assert(blob&&fread(blob,1,(size_t)n,f)==(size_t)n);fclose(f);assert(upload(blob,(uint32_t)n,123,false));
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=blob[4];hub_ui_action(&s,HUB_MUSIC,1000);state(123,12000,1000,15);hub_ui_render(&s,mem+1,1400);
        f=fopen(argv[2],"wb");assert(f);assert(fwrite(mem+1,2,pixels,f)==pixels);fclose(f);free(blob);hub_music_reset();
    }
    free(mem);puts("Music PASS: atomic CRC upload, malformed RLE/oversize rejection, retained old asset, 4 rotations, animation bounds, timer wrap, native page navigation and release");return 0;
}
