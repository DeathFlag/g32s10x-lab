#include "usb_display_library.h"
#include "usb_display_audio_pcm.h"
#include "usb_display_spectrum.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint32_t key(unsigned amp,int sign,bool left)
{
    music_window_t w={0};
    for(int i=0;i<768;i++){
        int x=(int)round(amp*sin(2*3.141592653589793*750*i/8000));
        w.channel[0][i]=left?x:0;w.channel[1][i]=x*sign;
    }
    w.peak[0]=left?amp:0;w.peak[1]=sign?amp:0;
    return music_key(&w);
}

int main(void)
{
    uint32_t ref=key(15000,1,true)&63;
    assert(ref&&ref==(key(15000,-1,true)&63)&&ref==(key(15000,0,true)&63));
    assert(ref==(key(120,1,false)&63)&&!key(0,1,true));
    uint32_t seq[]={7,9,8,10,12,8,9,15,18,16,7,23,13,11,7,16,14,20,23,12};
    music_index_t lib[]={{1,seq,20},{2,seq,20}};
    music_match_t hit=music_search(lib,1,seq+4);
    assert(hit.id==1&&hit.at==20&&hit.score==100);
    assert(!music_search(lib,2,seq+4).id);
    music_match_t lock=music_search(lib,1,seq);
    assert(lock.id==1&&lock.at==16);
    lock=music_follow(lib,1,seq+1,lock);
    assert(lock.id==1&&lock.at==17);
    uint32_t still[16]={0};
    assert(!music_follow(lib,1,still,lock).id);
    memset(still,0xff,sizeof(still));
    assert(!music_follow(lib,1,still,lock).id);
    uint32_t flat[16]={0};memset(flat,9,sizeof(flat));assert(!music_search(lib,1,flat).id);
    uint32_t cut[16];memcpy(cut,seq+4,sizeof(cut));cut[14]=cut[15]=1;assert(!music_search(lib,1,cut).id);
    memcpy(cut,seq+4,sizeof(cut));
    cut[12]=cut[13]=cut[14]=1;
    assert(!music_search(lib,1,cut).id);
    char text[]="\xef\xbb\xbf[offset:+250]\r\n[01:03.4][00:07.25]双时间戳\n[00:02:125]first\n[xx:99]bad\n[00:09.9]\n";
    hub_verse_t rows[4];
    assert(music_parse_lrc(text,rows,4)==3);
    assert(rows[0].at==2375&&rows[1].at==7500&&rows[2].at==63650);
    assert(!strcmp(rows[1].text,rows[2].text));
    char over[]="[00:00][00:01][00:02]trim";assert(music_parse_lrc(over,rows,2)==2);
    char bad[]="[1:";assert(!music_parse_lrc(bad,rows,4));
    printf("Library PASS: raw L/R in-phase anti-phase single low silent; tone key=%u, tie/cut/flat blocked, seek=%u, LRC offset/sort/cap\n",ref,hit.at);
}
