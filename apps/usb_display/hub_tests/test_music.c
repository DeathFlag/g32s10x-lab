#include "ui/core/hub_music.h"
#include "ui/core/hub_draw.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void put32(uint8_t *p,uint32_t v){for(int i=0;i<4;i++)p[i]=(uint8_t)(v>>(i*8));}
static void put16(uint8_t *p,unsigned v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static uint32_t crc32(const uint8_t *p,uint32_t n){uint32_t crc=~0U;while(n--){crc^=*p++;for(int i=0;i<8;i++)crc=(crc>>1)^((crc&1)?0xedb88320U:0);}return ~crc;}
static uint8_t *make_asset(unsigned rotation,uint32_t *length)
{
    enum { WIDTH=96,HEIGHT=24,RUN=73,RUNS=(WIDTH*HEIGHT+RUN-1)/RUN };
    uint32_t base=16+480*854*2,each=12+RUNS*2;*length=base+4*each;
    uint8_t *p=calloc(1,*length);assert(p);memcpy(p,"MUS1",4);p[4]=(uint8_t)rotation;p[5]=1;
    put16(p+6,3);put16(p+8,rotation&1?854:480);put16(p+10,rotation&1?480:854);put32(p+12,480*854*2);
    for(unsigned i=16;i<base;i+=2)put16(p+i,0x1843);
    for(unsigned i=0;i<4;i++){
        uint8_t *q=p+base+i*each;put32(q,i?1000+(i-1)*3000:0);
        put16(q+4,WIDTH);put16(q+6,HEIGHT);put32(q+8,RUNS*2);
        for(unsigned k=0;k<RUNS;k++){
            unsigned left=WIDTH*HEIGHT-k*RUN;
            q[12+k*2]=(uint8_t)(left>RUN?RUN:left);
            q[13+k*2]=(uint8_t)((3*k+i)%16);
        }
    }
    return p;
}
static bool upload_with_decoder(const uint8_t *blob,uint32_t bytes,uint32_t id,bool corrupt,
                                hub_music_decode_t decode,void *argument)
{
    uint8_t packet[8204]={0xaf,0x70,1,1};put32(packet+4,id);put32(packet+8,bytes);put32(packet+12,crc32(blob,bytes)^(corrupt?1:0));
    assert(hub_music_receive(packet,16,100,NULL,NULL));
    for(uint32_t offset=0;offset<bytes;){unsigned n=bytes-offset>8192?8192:bytes-offset;
        packet[2]=2;put32(packet+8,offset);memcpy(packet+12,blob+offset,n);assert(hub_music_receive(packet,n+12,120,NULL,NULL));offset+=n;}
    packet[2]=3;return hub_music_receive(packet,8,140,decode,argument);
}
static bool upload(const uint8_t *blob,uint32_t bytes,uint32_t id,bool corrupt)
{return upload_with_decoder(blob,bytes,id,corrupt,NULL,NULL);}

static const uint8_t jpeg_fixture[]={
    0xff,0xd8,0xff,0xc0,0,17,8,3,86,1,224,3,1,0x22,0,2,0x11,1,3,0x11,1,
    0xff,0xda,0,12,3,1,0,2,0x11,3,0x11,0,63,0,0x44,0xff,0xd9
};

typedef struct { unsigned calls; bool fail; } decoder_t;
static bool fake_jpegd(const uint8_t *jpeg,uint32_t len,uint16_t *dst,void *argument)
{
    decoder_t *d=argument;
    assert(len==sizeof(jpeg_fixture)&&!memcmp(jpeg,jpeg_fixture,len));
    d->calls++;
    if(d->fail)return false;
    for(size_t i=0;i<480*854;i++)dst[i]=0x1843;
    return true;
}

static void jpeg_contract(uint8_t *legacy,uint32_t legacy_bytes)
{
    uint32_t bytes=legacy_bytes-480*854*2+sizeof(jpeg_fixture);
    uint8_t *p=malloc(bytes);assert(p);
    memcpy(p,legacy,16);memcpy(p,"MUS2",4);
    put32(p+12,sizeof(jpeg_fixture));
    memcpy(p+16,jpeg_fixture,sizeof(jpeg_fixture));
    memcpy(p+16+sizeof(jpeg_fixture),legacy+16+480*854*2,bytes-16-sizeof(jpeg_fixture));
    decoder_t d={0};
    assert(!upload(p,bytes,11,false));                    /* no decoder */
    assert(!upload_with_decoder(p,bytes,11,true,fake_jpegd,&d)&&!d.calls);
    p[16+3]=0xc2;
    assert(!upload_with_decoder(p,bytes,11,false,fake_jpegd,&d)&&!d.calls); /* progressive */
    p[16+3]=0xc0;p[16+8]++;
    assert(!upload_with_decoder(p,bytes,11,false,fake_jpegd,&d)&&!d.calls); /* dimensions */
    p[16+8]--;p[16+13]=0x11;
    assert(!upload_with_decoder(p,bytes,11,false,fake_jpegd,&d)&&!d.calls); /* subsampling */
    p[16+13]=0x22;p[16+sizeof(jpeg_fixture)-1]=0;
    assert(!upload_with_decoder(p,bytes,11,false,fake_jpegd,&d)&&!d.calls); /* no EOI */
    p[16+sizeof(jpeg_fixture)-1]=0xd9;
    assert(hub_music_sequence()==10&&hub_music_memory()==legacy_bytes);
    d.fail=true;
    assert(!upload_with_decoder(p,bytes,11,false,fake_jpegd,&d)&&d.calls==1);
    assert(hub_music_sequence()==10&&hub_music_memory()==legacy_bytes);
    d.fail=false;
    assert(upload_with_decoder(p,bytes,11,false,fake_jpegd,&d)&&d.calls==2);
    assert(hub_music_sequence()==11&&hub_music_memory()==bytes+480*854*2);
    assert(upload(legacy,legacy_bytes,10,false));          /* MUS1 remains valid */
    assert(hub_music_sequence()==10&&hub_music_memory()==legacy_bytes);
    free(p);
}

static void sprite_contract(const hub_ui_t *s,const uint8_t *mask)
{
    uint16_t *reference=malloc(480*854*2),*actual=malloc(480*854*2);
    assert(reference&&actual);
    int w,h;hub_ui_size(s,&w,&h);
    for(unsigned check=0;check<8;check++){
        for(unsigned i=0;i<480*854;i++)actual[i]=reference[i]=(uint16_t)(37*i);
        int y=9+(int)check-4,y0=11,y1=32;
        int sw=(int)(mask[4]|mask[5]<<8),x=(w-sw)/2;
        unsigned opacity=63+check*27;
        uint16_t ink=hub_color(s,0xf9f3e8);
        uint32_t bytes=(uint32_t)mask[8]|(uint32_t)mask[9]<<8|(uint32_t)mask[10]<<16|(uint32_t)mask[11]<<24;
        unsigned cursor=0;
        for(unsigned k=0;k<bytes;k+=2){
            unsigned alpha=mask[13+k]*opacity/15U;
            for(unsigned run=0;run<mask[12+k];run++,cursor++){
                int xx=x+(int)(cursor%(unsigned)sw),yy=y+(int)(cursor/(unsigned)sw);
                if(xx<0||xx>=w||yy<y0||yy>=y1)continue;
                unsigned edge=(unsigned)(yy-y0);
                if((unsigned)(y1-1-yy)<edge)edge=(unsigned)(y1-1-yy);
                int px,py;hub_ui_to_panel(s,xx,yy,&px,&py);
                uint16_t *dst=reference+py*480+px;
                *dst=hub_blend(*dst,ink,edge<12?alpha*edge/12:alpha);
            }
        }
        hub_music_test_sprite(s,actual,y,y0,y1,opacity,0xf9f3e8);
        assert(!memcmp(reference,actual,480*854*2));
    }
    free(reference);free(actual);
}

static void state(uint32_t seq,uint32_t pos,uint32_t now,unsigned flags)
{
    uint8_t p[49]={0xaf,0x70,4,1};put32(p+4,seq);put32(p+8,pos);put32(p+12,150000);p[16]=(uint8_t)flags;
    for(unsigned i=0;i<32;i++)p[17+i]=(uint8_t)(40+i*6);assert(hub_music_receive(p,49,now,NULL,NULL));
}
static void expiry_contract(void)
{
    hub_ui_t s;hub_ui_init(&s,480,854);hub_ui_action(&s,HUB_MUSIC,0);
    uint32_t bytes;
    uint8_t *blob=make_asset(0,&bytes);
    hub_music_frame_t a,b;
    hub_music_reset();
    s.spectrum_local=true;s.spectrum[7]=240;
    hub_music_prepare(&s,20,&a);
    assert(a.message==4&&a.status==5&&!a.playing&&a.line<0&&a.bars[7]>8);
    assert(upload(blob,bytes,10,false));
    state(10,5100,300,15);hub_music_prepare(&s,300,&a);
    assert(a.backdrop&&a.playing&&a.line==1&&a.duration_sec==150);
    hub_music_prepare(&s,2301,&b);
    assert(!b.backdrop&&!b.playing&&b.line<0&&!b.elapsed_sec&&!b.duration_sec&&!b.progress);
    assert(hub_music_changed(&a,&b)&&b.bars[7]>8&&hub_music_memory()==bytes);
    hub_music_prepare(&s,4400,&b);assert(!b.backdrop&&b.status==5);
    state(10,5100,4400,15);hub_music_prepare(&s,4401,&b);
    assert(!b.backdrop&&b.line<0); /* reused number without re-upload */
    hub_music_reset();assert(upload(blob,bytes,10,false));
    state(10,5100,300,15);hub_music_prepare(&s,301,&a);
    state(11,0,302,15);hub_music_prepare(&s,303,&b);
    assert(a.backdrop&&!b.backdrop&&b.line<0&&hub_music_changed(&a,&b));
    uint8_t old[49]={0xaf,0x70,4,1,10};
    assert(!hub_music_receive(old,sizeof(old),304,NULL,NULL));
    hub_music_invalidate();state(10,8000,330,15);hub_music_prepare(&s,331,&b);
    assert(!b.backdrop&&!b.local);
    hub_music_invalidate();
    hub_verse_t rows[]={{50,"one"},{1000,"two"}};
    hub_local_song_t cue={.id=3,.pos_ms=710,.length_ms=2000,.offset_ms=300,.count=2,.verses=rows};
    hub_music_local(&cue);hub_music_prepare(&s,400,&a);
    assert(a.local&&a.line==1&&!a.playing&&!a.backdrop&&a.duration_sec==2);
    state(11,5000,410,14);hub_music_prepare(&s,420,&b);
    assert(!b.local&&!b.backdrop&&b.line<0&&!b.playing);
    hub_music_prepare(&s,2411,&b);assert(b.local&&b.line==1);
    cue.synced=true;cue.playing=true;cue.clock_valid=true;cue.revision++;
    hub_music_local(&cue);hub_music_prepare(&s,2412,&b);
    assert(b.local&&b.synced&&b.playing&&b.line==1&&b.progress);
    cue.playing=false;cue.pos_ms=0;cue.length_ms=0;
    hub_music_local(&cue);hub_music_prepare(&s,2413,&b);
    assert(b.synced&&!b.playing&&!b.progress&&!b.duration_sec);
    cue.clock_valid=false;hub_music_local(&cue);hub_music_prepare(&s,2414,&b);
    assert(b.line<0&&!b.progress);
    hub_music_local(NULL);hub_music_prepare(&s,2420,&b);assert(!b.local&&b.line<0);
    hub_music_reset();free(blob);
    puts("Source PASS: local, timeout 2001/4100, cache lifetime, cut, reorder, reuse and independent estimate");
}
int main(int argc,char **argv)
{
    expiry_contract();
    unsigned pixels=480*854;
    uint16_t (*ring)[480*854]=malloc(3*480*854*2);
    uint16_t *mem=malloc((pixels+2)*2);assert(mem&&ring);mem[0]=0xabc1;mem[pixels+1]=0xdef2;
    for(unsigned rotation=0;rotation<4;rotation++){
        hub_music_reset();uint32_t bytes;uint8_t *blob=make_asset(rotation,&bytes);
        assert(upload(blob,bytes,10,false));assert(hub_music_sequence()==10&&hub_music_memory()==bytes);
        assert(!upload(blob,bytes,11,true));assert(hub_music_sequence()==10&&hub_music_memory()==bytes);
        uint32_t b=16+pixels*2;blob[b+12]=0;assert(!upload(blob,bytes,12,false));assert(hub_music_sequence()==10);blob[b+12]=73;
        uint8_t bad[16]={0xaf,0x70,1,1};put32(bad+4,99);put32(bad+8,HUB_MUSIC_LIMIT+1);assert(!hub_music_receive(bad,16,200,NULL,NULL));
        assert(!hub_music_receive(bad,3,200,NULL,NULL));
        jpeg_contract(blob,bytes);
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rotation;hub_ui_action(&s,HUB_MUSIC,500);
        assert(s.music&&s.home&&s.user_home&&!s.settings);
        hub_button_t buttons[16];int n=hub_ui_buttons(&s,buttons);assert(n==5);
        for(int i=0;i<n;i++)assert(buttons[i].h>=44);
        for(int i=0;i<n;i++)assert(hub_ui_hit(&s,buttons[i].x+buttons[i].w/2,buttons[i].y+buttons[i].h/2)==buttons[i].action);
        sprite_contract(&s,blob+16+pixels*2);
        hub_music_frame_t previous[3]={0};
        for(unsigned j=0;j<96;j++){
            unsigned now=1000+j*20;
            state(10,j*140,now,j<80?15:14);
            if(j==15)s.pressed=HUB_PLAY;
            if(j==19)s.pressed=HUB_NONE;
            if(j==50)s.brightness=42;
            if(j==60)s.brightness=100;
            s.spectrum_local=j>=18&&j<67;
            memset(s.spectrum,(j*29)&255,sizeof(s.spectrum));
            hub_music_frame_t desired;
            hub_music_prepare(&s,now,&desired);
            hub_music_render_frame(&s,ring[j%3],&desired,&previous[j%3]);
            hub_music_render_frame(&s,mem+1,&desired,NULL);
            previous[j%3]=desired;
            assert(!memcmp(ring[j%3],mem+1,pixels*2));
            assert(mem[0]==0xabc1&&mem[pixels+1]==0xdef2);
        }
        s.spectrum_local=true;memset(s.spectrum,0,sizeof(s.spectrum));s.spectrum[8]=255;
        hub_music_frame_t loud,held,decayed,quiet,settled;
        hub_music_prepare(&s,6000,&loud);
        s.spectrum[8]=0;hub_music_prepare(&s,6040,&held);
        assert(held.bars[8]<loud.bars[8]&&held.peaks[8]==loud.peaks[8]);
        hub_music_prepare(&s,6500,&decayed);
        assert(decayed.peaks[8]<held.peaks[8]&&decayed.peaks[8]>decayed.bars[8]);
        hub_music_prepare(&s,8000,&quiet);hub_music_prepare(&s,8020,&settled);
        assert(!hub_music_changed(&quiet,&settled));
        state(10,3000,0xfffffff0U,14);hub_ui_render(&s,mem+1,16);hub_ui_render(&s,mem+1,4000);
        s.video_valid=true;hub_ui_action(&s,HUB_MUSIC_RETURN,6000);assert(!s.music&&!s.home&&!s.user_home);
        hub_ui_action(&s,HUB_MUSIC,7000);hub_ui_action(&s,HUB_MUSIC_HOME,7000);assert(!s.music&&s.home&&s.user_home);
        free(blob);
    }
    hub_music_reset();assert(!hub_music_memory());
    if(argc==3){
        FILE *f=fopen(argv[1],"rb");assert(f);fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);assert(n>0&&(unsigned long)n<=HUB_MUSIC_LIMIT);
        uint8_t *blob=malloc((size_t)n);assert(blob&&fread(blob,1,(size_t)n,f)==(size_t)n);fclose(f);assert(upload(blob,(uint32_t)n,123,false));
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=blob[4];hub_ui_action(&s,HUB_MUSIC,1000);state(123,12000,1000,15);hub_ui_render(&s,mem+1,1400);
        f=fopen(argv[2],"wb");assert(f);assert(fwrite(mem+1,2,pixels,f)==pixels);fclose(f);free(blob);hub_music_reset();
    }
    free(ring);free(mem);puts("Music PASS: MUS2 validation/rollback to MUS1, CRC/size/RLE guards, row blends and three retained buffers pixel-identical in 4 rotations, animation bounds, timer wrap, native page navigation and release");return 0;
}
