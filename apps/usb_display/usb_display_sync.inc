/* Included by usb_display_library.c. The media worker owns all display and
 * transfer buffers. Only the download slot crosses the TLS worker boundary. */
enum { SYNC_TTL=3200, SYNC_ART=1, SYNC_LRC=2, SYNC_NET=4, SYNC_CUSTOM=8,
       SYNC_VALID=64, SYNC_MAX_CHUNK=2048 };
static struct {
    uint32_t session,gen,seq,seen,state_at,online_id,position,length,anchor,sample,net_at;
    uint32_t bands_at,stamp,used,total,checksum;
    uint8_t mode,flags,bands[32],kind;
    bool custom,waiting,update_art,has_bands;
    uint8_t *jpeg,*part;
    size_t jpeg_size;
    char album[144];
} sync_pc;
static uint32_t sync_errors,sync_bytes;
static thread_ptr_t net_thread;
static hub_download_t download;
static bool net_done;

static uint32_t get32(const uint8_t *p)
{
    return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint32_t digest32(uint32_t crc,const uint8_t *p,size_t n)
{
    while(n--){
        crc^=*p++;
        for(unsigned i=0;i<8;i++)crc=(crc>>1)^(0xedb88320U&-(crc&1));
    }
    return crc;
}
static void sync_drop(void)
{
    free(sync_pc.part);sync_pc.part=NULL;sync_pc.used=0;
}
void hub_sync_clear(void)
{
    if(!sync_pc.session)return;
    sync_drop();
    free(sync_pc.jpeg);
    memset(&sync_pc,0,sizeof(sync_pc));
    hub_music_local(NULL);
    local.id=0;
    free(background);background=NULL;
    free(lyrics);lyrics=NULL;
    stats.cache=stats.lines=stats.art_bytes=0;
}
static void net_fetch(void *arg)
{
    hub_download_t *d=arg;
    hub_catalog_fetch(d->id,d);
    os_enter_critical();net_done=true;os_exit_critical();
}
static void sync_words(char *text,size_t size,bool custom)
{
    if(!size||!text){free(text);return;}
    text[size]=0;
    free(lyrics);lyrics=text;
    unsigned count=music_parse_lrc(lyrics,verses,HUB_MUSIC_LINES);
    if(!count){
        /* Plain text remains readable, without synthesising timestamps. */
        const char *s=lyrics;
        while(s<lyrics+size&&(!*s||*s=='\n'||*s=='\r'))s++;
        if(s<lyrics+size&&*s!='['){verses[0]=(hub_verse_t){0,s};count=1;}
    }
    sync_pc.custom=custom;
    local.count=stats.lines=count;stats.cache=custom?2:count?1:0;
    local.revision=++revision;
}
static void sync_cover(uint8_t *data,size_t n)
{
    free(sync_pc.jpeg);sync_pc.jpeg=data;sync_pc.jpeg_size=n;
    sync_pc.update_art=true;
}
static void net_poll(uint32_t now)
{
    if(!net_thread)return;
    os_enter_critical();bool done=net_done;os_exit_critical();
    if(!done){
        if(now-sync_pc.net_at>2600)sync_pc.waiting=false;
        return;
    }
    os_thread_join(net_thread,NULL);net_thread=NULL;net_done=false;
    if(sync_pc.session==download.session&&sync_pc.gen==download.generation){
        if(download.jpeg&&!sync_pc.jpeg){
            sync_cover(download.jpeg,download.jpeg_size);download.jpeg=NULL;
        }
        if(download.lrc&&!stats.cache){
            sync_words(download.lrc,download.lrc_size,false);download.lrc=NULL;
        }
        sync_pc.waiting=false;
    }
    free(download.jpeg);free(download.lrc);
}
static void copy_tag(char *dst,const uint8_t *src,size_t n)
{
    memcpy(dst,src,n);dst[n]=0;
}
static void sync_start(uint32_t id,uint32_t gen,uint32_t now)
{
    sync_drop();sync_pc.has_bands=false;sync_pc.waiting=false;
    sync_pc.gen=gen;
    if(id&&id==sync_pc.online_id&&local.synced&&local.id){
        local.id=gen;local.revision=++revision;
        return;
    }
    hub_music_local(NULL);
    free(background);background=NULL;
    free(lyrics);lyrics=NULL;
    free(sync_pc.jpeg);sync_pc.jpeg=NULL;sync_pc.jpeg_size=0;
    sync_pc.online_id=id;sync_pc.custom=false;sync_pc.update_art=false;
    stats.lines=stats.cache=stats.art_bytes=0;
    local=(hub_local_song_t){.id=gen,.synced=true,.title=title,.artist=artist,.verses=verses,
        .offset_ms=offset,.opacity=(unsigned)opacity,.revision=++revision};
    if(id&&stats.sd){
        bool custom=prefer_override(id);
        char *text=malloc(MUSIC_MAX_LRC+1);
        if(text)sync_words(text,read_track(id,custom?"override.lrc":"lrc",text,MUSIC_MAX_LRC),custom);
        uint8_t *jpg=malloc(MUSIC_MAX_ART);
        size_t n=jpg?read_track(id,"jpg",jpg,MUSIC_MAX_ART):0;
        if(n)sync_cover(jpg,n);else free(jpg);
    }
    unsigned want=(!sync_pc.jpeg?SYNC_ART:0)|(!stats.cache?SYNC_LRC:0);
    if(id&&want&&!net_thread&&hub_catalog_online()){
        download=(hub_download_t){.session=sync_pc.session,.generation=gen,.id=id,.want=want};
        net_thread=os_thread_create("now_playing",49152,net_fetch,&download);
        sync_pc.net_at=now;sync_pc.waiting=net_thread!=NULL;
    }
}
static bool sync_chunk(unsigned op,const uint8_t *p,unsigned n)
{
    if(n<=32||n>32+SYNC_MAX_CHUNK)return false;
    uint32_t off=get32(p+20),total=get32(p+24),crc=get32(p+28);
    if(total>(op==7?MUSIC_MAX_ART:MUSIC_MAX_LRC)||off>total||n-32>total-off)return false;
    if(op==8&&sync_pc.custom)return true;
    if(!off){
        sync_drop();sync_pc.part=malloc(total+1);
        sync_pc.kind=op;sync_pc.total=total;sync_pc.checksum=crc;
    }
    if(!sync_pc.part||sync_pc.kind!=op||sync_pc.used!=off||
       sync_pc.total!=total||sync_pc.checksum!=crc)return false;
    memcpy(sync_pc.part+off,p+32,n-32);sync_pc.used+=n-32;
    if(sync_pc.used==total){
        if(~digest32(~0U,sync_pc.part,total)!=crc){sync_drop();return false;}
        if(op==7)sync_cover(sync_pc.part,total);
        else sync_words((char *)sync_pc.part,total,false);
        sync_pc.part=NULL;sync_pc.used=0;sync_bytes+=total;
    }
    return true;
}

static unsigned sync_accept(const uint8_t *p,uint32_t n,uint32_t now)
{
    if(n<20||n>32+SYNC_MAX_CHUNK||p[0]!=0xaf||p[1]!=0x70||p[3]!=3||
       ~digest32(digest32(~0U,p,16),p+20,n-20)!=get32(p+16))return 0;
    uint32_t sid=get32(p+4),gen=get32(p+8),seq=get32(p+12);
    if(!sid||!seq)return 0;
    if(sync_pc.session&&(now-sync_pc.seen>=SYNC_TTL||
       (sync_pc.gen&&now-sync_pc.state_at>=SYNC_TTL)))hub_sync_clear();
    if(p[2]==5){
        if(n!=24||gen||get32(p+20)!=SYNC_TTL)return 0;
        if(sid!=sync_pc.session){
            hub_sync_clear();hub_music_invalidate();sync_pc.session=sid;
        }
    }
    if(sid!=sync_pc.session||(int32_t)(seq-sync_pc.seq)<=0)return 0;
    if(p[2]==10){hub_sync_clear();return SYNC_VALID;}
    if(p[2]==6){
        if(n<41||!gen)return 0;
        unsigned bytes=41U+p[38]+p[39]+p[40];
        if(!(p[36]&2)||n!=bytes+(bytes%64==0)||p[38]>140||p[39]>140||p[40]>140||
           p[37]>2||get32(p+24)>86400000||get32(p+28)>86400000||
           (sync_pc.gen&&(int32_t)(gen-sync_pc.gen)<0))return 0;
        uint32_t id=get32(p+20);
        bool changed=gen!=sync_pc.gen;
        if(changed)sync_start(id,gen,now);
        else if(id!=sync_pc.online_id||(int32_t)(get32(p+32)-sync_pc.sample)<0)return 0;
        sync_pc.state_at=now;
        const uint8_t *a=p+41,*b=a+p[38],*c=b+p[39];
        if(changed||strlen(title)!=p[38]||memcmp(title,a,p[38])||
           strlen(artist)!=p[39]||memcmp(artist,b,p[39])){
            copy_tag(title,a,p[38]);copy_tag(artist,b,p[39]);local.revision=++revision;
        }
        copy_tag(sync_pc.album,c,p[40]);
        sync_pc.position=get32(p+24);sync_pc.length=get32(p+28);
        sync_pc.sample=get32(p+32);sync_pc.anchor=now;
        if(sync_pc.mode!=p[37])sync_pc.has_bands=false;
        sync_pc.flags=p[36];sync_pc.mode=p[37];
    }else if(p[2]!=5){
        if(!gen||gen!=sync_pc.gen)return 0;
        if(p[2]==9){
            if(n!=56||!sync_pc.mode)return 0;
            sync_pc.stamp=get32(p+20);memcpy(sync_pc.bands,p+24,32);
            sync_pc.bands_at=now;sync_pc.has_bands=true;
        }else if((p[2]!=7&&p[2]!=8)||!sync_chunk(p[2],p,n))return 0;
    }
    sync_pc.seq=seq;sync_pc.seen=now;
    return SYNC_VALID|(sync_pc.jpeg?SYNC_ART:0)|(stats.cache?SYNC_LRC:0)|
           (sync_pc.waiting?SYNC_NET:0)|(sync_pc.custom?SYNC_CUSTOM:0);
}
unsigned hub_sync_receive(const uint8_t *p,uint32_t n,uint32_t now)
{
    unsigned result=sync_accept(p,n,now);
    if(!result)sync_errors++;
    return result;
}
int hub_sync_bands(uint8_t *out,uint32_t now)
{
    if(!sync_pc.gen||!sync_pc.mode)return 0;
    if(!sync_pc.has_bands||now-sync_pc.bands_at>350)return -1;
    memcpy(out,sync_pc.bands,32);return 1;
}
static uint32_t sync_time(uint32_t now)
{
    uint32_t t=sync_pc.position;
    if((sync_pc.flags&3)==3)t+=now-sync_pc.anchor;
    return sync_pc.length&&t>sync_pc.length?sync_pc.length:t;
}
static bool sync_tick(uint32_t now,bool page,unsigned rot)
{
    net_poll(now);
    if(sync_pc.session&&(now-sync_pc.seen>=SYNC_TTL||
       (sync_pc.gen&&now-sync_pc.state_at>=SYNC_TTL)))hub_sync_clear();
    if(!sync_pc.gen)return false;
    /* Even an older helper cannot renew a clock pinned to the end forever. */
    static uint32_t tail_session,tail_gen,tail_since;
    if((sync_pc.flags&3)==3&&sync_pc.length&&sync_time(now)>=sync_pc.length){
        if(tail_session!=sync_pc.session||tail_gen!=sync_pc.gen){
            tail_session=sync_pc.session;tail_gen=sync_pc.gen;tail_since=now;
        }
        if(now-tail_since>=2200)sync_pc.flags&=~3U;
    }else if(sync_pc.flags&2)tail_session=0;
    if(!page){hub_music_local(NULL);return true;}
    if(sync_pc.update_art||stats.layout!=rot||local.opacity!=(unsigned)opacity){
        uint32_t start=sys_time_get_us();
        free(background);background=NULL;stats.art_bytes=0;
        if(sync_pc.jpeg){
            background=artwork(sync_pc.jpeg,sync_pc.jpeg_size,rot);
            if(!background){free(sync_pc.jpeg);sync_pc.jpeg=NULL;sync_pc.jpeg_size=0;}
        }
        stats.art_us=sys_time_get_us()-start;stats.reloads++;stats.layout=rot;
        local.background=background;sync_pc.update_art=false;
        local.opacity=(unsigned)opacity;local.revision=++revision;
    }
    unsigned source=sync_pc.mode?(!sync_pc.has_bands||now-sync_pc.bands_at>350?3:sync_pc.mode):
        (arrival&&now-arrival<60?0:3);
    if(local.offset_ms!=offset||local.spectrum_source!=source)local.revision=++revision;
    local.spectrum_source=source;local.offset_ms=offset;
    local.playing=sync_pc.flags&1;local.clock_valid=sync_pc.flags&2;
    local.pos_ms=sync_time(now);local.length_ms=sync_pc.length;
    hub_music_local(&local);
    return true;
}
static void sync_status(uint32_t now)
{
    unsigned peak=0,bin=0;
    if(sync_pc.has_bands&&now-sync_pc.bands_at<=350){
        for(unsigned i=0;i<32;i++)if(sync_pc.bands[i]>peak){peak=sync_pc.bands[i];bin=i;}
    }
    im_shell_printf("SYNC sid=%lu gen=%lu serial=%lu song=%lu ms=%lu sample=%lu flags=%u mode_pc=%u band_ms=%lu jpg=%u received=%lu invalid=%lu name_crc=%lu artist_crc=%lu peak_pc=%u bin_pc=%u\r\n",
        (unsigned long)sync_pc.session,(unsigned long)sync_pc.gen,(unsigned long)sync_pc.seq,
        (unsigned long)sync_pc.online_id,(unsigned long)sync_time(now),(unsigned long)sync_pc.sample,
        sync_pc.flags,sync_pc.mode,(unsigned long)sync_pc.stamp,(unsigned)sync_pc.jpeg_size,
        (unsigned long)sync_bytes,(unsigned long)sync_errors,
        (unsigned long)(sync_pc.gen?~digest32(~0U,(const uint8_t *)title,strlen(title)):0),
        (unsigned long)(sync_pc.gen?~digest32(~0U,(const uint8_t *)artist,strlen(artist)):0),peak,bin);
}
