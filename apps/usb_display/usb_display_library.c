#include "usb_display_library.h"
#include "usb_display_spectrum.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Ten independent observations per second. A quiet/flat window cannot vote.
 * Analyse both channels before mixing; a per-window gain normalizes quiet input. */
uint32_t music_key(music_window_t *w)
{
    uint8_t bands[2][32];
    unsigned energy[32]={0};
    unsigned peak=w->peak[0]>w->peak[1]?w->peak[0]:w->peak[1];
    if(peak<8)return 0;
    unsigned scale=30000U/peak;
    if(!scale)scale=1;
    /* Three contiguous 32 ms windows at 8 kHz. The average log spectrum
     * is less sensitive to USB start phase than a single peak every 100 ms. */
    for(unsigned part=0;part<3;part++){
        for(unsigned c=0;c<2;c++){
            int16_t *window=w->channel[c]+part*256;
            for(unsigned i=0;i<256;i++){
                int v=window[i]*(int)scale;
                window[i]=(int16_t)(v>32767?32767:v<-32768?-32768:v);
            }
            usb_audio_spectrum_compute(window,bands[c]);
        }
        for(unsigned i=0;i<32;i++)energy[i]+=bands[0][i]>bands[1][i]?bands[0][i]:bands[1][i];
    }
    unsigned best=0,bin=0,total=0;
    for(unsigned i=2;i<32;i++){
        total+=energy[i];
        if(energy[i]>best){best=energy[i];bin=i+1;}
    }
    if(best<195||best<total/30+55)return 0;
    uint32_t key=bin;
    for(unsigned i=0;i<26;i++)
        if(energy[i+2]>energy[i+5]+8)key|=1U<<(i+6);
    return key;
}

/* A 6-bit peak and 26 relative band comparisons per observation. */
static unsigned distance(uint32_t a,uint32_t b)
{
    if(!a||!b)return 34;
    uint32_t x=(a^b)>>6;
    x-=(x>>1)&0x55555555U;
    x=(x&0x33333333U)+((x>>2)&0x33333333U);
    x=(((x+(x>>4))&0x0f0f0f0fU)*0x01010101U)>>24;
    return x+(((a^b)&63)?8:0);
}

music_match_t music_search(const music_index_t *lib,unsigned count,const uint32_t *history)
{
    music_match_t m={0};
    unsigned transitions=0;
    const unsigned max=34*MUSIC_HISTORY;
    for(unsigned i=1;i<MUSIC_HISTORY;i++)
        if(history[i]&&history[i-1]&&((history[i]^history[i-1])&63))transitions++;
    if(transitions<3||!history[MUSIC_HISTORY-1])return m;
    for(unsigned k=0;k<count;k++){
        const music_index_t *song=&lib[k];
        if(!song->keys||song->count>MUSIC_MAX_TICKS)continue;
        for(unsigned j=MUSIC_HISTORY;j<=song->count;j++){
            const uint32_t *p=song->keys+j-MUSIC_HISTORY;
            unsigned score=max;
            for(unsigned i=MUSIC_HISTORY;i>0;i--){
                score-=distance(history[i-1],p[i-1]);
                if(score<=m.other||score<max*70/100){score=0;break;}
            }
            bool separate=song->id!=m.id||abs((int)j-(int)m.at)>2;
            if(score>m.score){
                if(separate)m.other=m.score;
                m.score=score;m.id=song->id;m.at=j;
            }else if(separate&&score>m.other)m.other=score;
        }
    }
    m.score=m.score*100/max;m.other=m.other*100/max;
    if(m.score<80||m.score<m.other+4)m.id=0;
    if(m.id)for(unsigned k=0;k<count;k++)if(lib[k].id==m.id){
        const uint32_t *ref=lib[k].keys+m.at;
        /* A long prefix of the old track can still win after a cut. Require
         * support in the newest four windows as well as the full history. */
        unsigned recent=0,strong=0;
        for(unsigned j=1;j<=4;j++){
            unsigned d=distance(*(ref-j),history[MUSIC_HISTORY-j]);
            recent+=d;
            if(d<8)strong++;
        }
        if(strong<2||recent>30||
           (distance(ref[-1],history[MUSIC_HISTORY-1])>=8&&
            distance(ref[-2],history[MUSIC_HISTORY-2])>=8))m.id=0;
        break;
    }
    return m;
}

/* Once locked, test only the expected next position first. This avoids
 * jumping to a similar chorus. Stop on missing input or sustained mismatch,
 * then require a fresh, unambiguous global match for any new location. */
music_match_t music_follow(const music_index_t *lib,unsigned count,const uint32_t *h,music_match_t last)
{
    if(last.id&&h[MUSIC_HISTORY-1]&&last.at>=MUSIC_HISTORY){
        for(unsigned k=0;k<count;k++){
            if(lib[k].id!=last.id||!lib[k].keys||last.at>=lib[k].count)continue;
            const uint32_t *p=lib[k].keys+last.at+1-MUSIC_HISTORY;
            unsigned cost=0,recent=0,strong=0;
            for(unsigned i=0;i<MUSIC_HISTORY;i++){
                unsigned d=distance(h[i],p[i]);
                cost+=d;
                if(i>=MUSIC_HISTORY-4){recent+=d;if(d<8)strong++;}
            }
            if(cost*100<=25*34*MUSIC_HISTORY&&strong&&recent<=38)
                return (music_match_t){last.id,last.at+1,100-cost*100/(34*MUSIC_HISTORY),0};
        }
    }
    return music_search(lib,count,h);
}

static bool number(const char **p,unsigned *result,unsigned digits)
{
    const char *s=*p;
    *result=0;
    while(digits--&&**p>='0'&&**p<='9')*result=*result*10+(unsigned)(*(*p)++-'0');
    return *p!=s;
}
unsigned music_parse_lrc(char *text,hub_verse_t *rows,unsigned limit)
{
    unsigned used=0;
    const char *tag=strstr(text,"[offset:");
    long delta=tag?strtol(tag+8,NULL,10):0;
    if(delta>86400000||delta< -86400000)delta=0;
    if(!strncmp(text,"\xef\xbb\xbf",3))text+=3;
    while(*text&&used<limit){
        char *end=strpbrk(text,"\r\n");
        if(end)*end++=0;
        const char *p=text;
        unsigned first=used;
        while(*p=='['&&used<limit){
            const char *q=p+1;
            unsigned minute,second,ms=0;
            if(!number(&q,&minute,4)||*q++!=':'||!number(&q,&second,2)||second>59)break;
            if(*q=='.'||*q==':'){
                q++;const char *frac=q;
                if(!number(&q,&ms,3))break;
                if(q-frac==1)ms*=100;else if(q-frac==2)ms*=10;
            }
            if(*q!=']')break;
            p=q+1;
            long t=(long)((minute*60+second)*1000+ms)+delta;
            if(t>=0&&t<=86400000)rows[used++].at=(uint32_t)t;
        }
        while(*p==' '||*p=='\t')p++;
        if(!*p)used=first;
        for(unsigned i=first;i<used;i++)rows[i].text=p;
        if(!end)break;
        text=end;
    }
    for(unsigned i=1;i<used;i++){
        hub_verse_t r=rows[i];unsigned j=i;
        while(j&&r.at<rows[j-1].at){rows[j]=rows[j-1];j--;}
        rows[j]=r;
    }
    return used;
}

#ifdef HUB_LOCAL_MUSIC
#include "im_config.h"
#include "im_time.h"
#include "im_shell.h"
#include "os/os.h"
#include "board_msc.h"
#include "im_msc_device.h"
#include "im_msc.h"
#include <dfs_fs.h>
#include <fcntl.h>
#include <unistd.h>
#include "turbojpeg.h"
#include <sys/stat.h>
#include <errno.h>
#ifdef CONFIG_DFS_MOUNT_AUTO_FORMAT
#error Removable music storage must never be formatted automatically
#endif

/* The speaker is the only producer. Publish by swapping slots. The consumer
 * copies a complete 3 KB window, never calls FFT, FAT or TLS under the lock. */
static music_window_t ring[4];
static unsigned producer,consumer,frame,published,drops,epoch;
static uint32_t ticks,arrival;
static int sum[2];
static unsigned peak[2];

void hub_library_frame(int l,int r)
{
    unsigned a=(unsigned)abs(l),b=(unsigned)abs(r);
    if(a>peak[0])peak[0]=a;
    if(b>peak[1])peak[1]=b;
    if(frame>=96&&frame<4704){
        sum[0]+=l;sum[1]+=r;
        if(frame%6==5){
            unsigned i=(frame-96)/6;
            ring[producer].channel[0][i]=(int16_t)(sum[0]/6);
            ring[producer].channel[1][i]=(int16_t)(sum[1]/6);
            sum[0]=sum[1]=0;
        }
    }
    if(++frame==4800){
        music_window_t *w=&ring[producer];
        w->peak[0]=peak[0];w->peak[1]=peak[1];
        w->tick=++ticks;w->epoch=epoch;
        peak[0]=peak[1]=frame=0;
        /* A USB read can straddle a window boundary. Swap here so the
         * trailing frames never overwrite the just-completed window. */
        w->at=sys_time_get_ms();
        os_enter_critical();
        producer=(producer+1)%4;
        if(producer==consumer){consumer=(consumer+1)%4;drops++;}
        published++;
        os_exit_critical();
    }
}
void hub_library_commit(uint32_t now)
{
    os_enter_critical();arrival=now;os_exit_critical();
}
void hub_library_gap(void)
{
    os_enter_critical();
    consumer=producer;arrival=frame=peak[0]=peak[1]=0;
    sum[0]=sum[1]=0;epoch++;
    os_exit_critical();
}

enum { TRACKS=8 };
static music_index_t index_db[TRACKS];
static uint32_t keys[TRACKS][MUSIC_MAX_TICKS],history[MUSIC_HISTORY];
static uint32_t ids[TRACKS],learning,learn_count,requested_id;
static uint32_t recording[MUSIC_MAX_TICKS];
static bool primed;
static struct {
    uint32_t id,at,match_us,match_max,art_us,art_bytes,reloads;
    unsigned confidence,runner,bin,left,right,n,lines,layout,cache,learned;
    int delay,opacity,sd,fetch,storage;
} stats;
static unsigned catalog_revision,consumed_revision;
static hub_local_song_t local;
static uint16_t *background;
static char title[144],artist[144],*lyrics;
static hub_verse_t verses[HUB_MUSIC_LINES];
static int offset,opacity=50;
static uint32_t save_at;
static bool settings_dirty;
static uint32_t revision;
static const char *settings=MUSIC_ROOT "/space.cfg";
static const char *manifest=MUSIC_ROOT "/tracks.dat";

static size_t load(const char *path,void *p,size_t capacity)
{
    FILE *f=fopen(path,"rb");
    if(!f)return 0;
    size_t n=fread(p,1,capacity,f);
    if(ferror(f)||fgetc(f)!=EOF)n=0;
    fclose(f);return n;
}
static size_t read_track(uint32_t id,const char *ext,void *p,size_t capacity)
{
    char path[72];
    snprintf(path,sizeof(path),MUSIC_ROOT "/%lu.%s",(unsigned long)id,ext);
    return load(path,p,capacity);
}
enum { SD_IDLE, SD_MISSING, SD_READ_ONLY, SD_FULL, SD_IO, SD_SAVED, SD_EXISTS, SD_SHORT };
static const char *const sd_result[]={"idle","unavailable","read-only","full","io","saved","exists","insufficient"};
static volatile unsigned media_epoch;
static unsigned loaded_epoch,fetch_epoch;
static volatile bool present;
static bool read_only;
static void media_changed(im_msc_device_t *dev,im_msc_event_t event,im_msc_blk_t *blk,void *arg)
{
    uint32_t ctrl;
    (void)blk;(void)arg;
    if(im_msc_device_ctrl_id_get(dev,&ctrl)||ctrl!=1)return;
    os_enter_critical();
    present=event==IM_MSC_EVENT_AVAILABLE;
    media_epoch++;
    os_exit_critical();
}

/* A directory may survive unmount. Require both the MSC lifecycle and DFS. */
static bool mounted(void)
{
    struct stat st;
    char path[32];
    im_msc_card_info_t info;
    im_msc_device_t *dev=im_msc_device_get(1);
    if(!dev||!present||im_msc_card_info_get(dev,&info)||
       dfs_filesystem_mounted_path_copy(device_find("mscblk1p0"),path,sizeof(path))||
       strcmp(path,"/mscblk1p0")||stat(path,&st)||!S_ISDIR(st.st_mode))return false;
    read_only=info.read_only;
    return true;
}
static int storage_error(void)
{
    /* Direct DFS calls store SDK errors in the current task, not libc errno. */
    int e=im_dfs_get_errno();
    if(e<0)e=-e;
    if(e==IM_ERR_READ_ONLY||e==IM_ERR_PERMISSION_DENIED)return SD_READ_ONLY;
    if(e==IM_ERR_NO_SPACE)return SD_FULL;
    if(e==IM_ERR_ALREADY_EXISTS)return SD_EXISTS;
    return SD_IO;
}
static int storage_fail(int error)
{
    stats.storage=error;
    im_shell_printf("MUSIC storage=%s\r\n",sd_result[error]);
    return -1;
}
static bool same_card(unsigned ticket)
{
    return ticket==media_epoch&&ticket==loaded_epoch&&stats.sd&&mounted()&&ticket==media_epoch;
}
int hub_save_file(const char *path,const void *p,size_t n)
{
    bool config=!strcmp(path,settings)||!strcmp(path,manifest);
    unsigned ticket=config||strstr(path,".fp3")?loaded_epoch:fetch_epoch;
    if(!same_card(ticket))return storage_fail(SD_MISSING);
    if(read_only)return storage_fail(SD_READ_ONLY);
    if(!n||strncmp(path,MUSIC_ROOT "/",sizeof(MUSIC_ROOT))||strstr(path,"..")||
       strchr(path+sizeof(MUSIC_ROOT),'/')||strstr(path,"override"))return storage_fail(SD_IO);
    struct stat st;
    if(stat(MUSIC_ROOT,&st)){
        if(!same_card(ticket))return storage_fail(SD_MISSING);
        if(mkdir(MUSIC_ROOT,0777))return storage_fail(storage_error());
    }
    char temp[96],backup[96];
    snprintf(temp,sizeof(temp),"%s.tmp",path);
    snprintf(backup,sizeof(backup),"%s.bak",path);
    if(!stat(temp,&st)||(!stat(path,&st)&&(!config||!stat(backup,&st))))return storage_fail(SD_EXISTS);
    if(!same_card(ticket))return storage_fail(SD_MISSING);
    int fd=open(temp,O_WRONLY|O_CREAT|O_EXCL,0666);
    if(fd<0)return storage_fail(storage_error());
    ssize_t written=write(fd,p,n);
    int error=written<0?storage_error():((size_t)written==n?0:SD_FULL);
    if(close(fd)&&!error)error=storage_error();
    if(!same_card(ticket))return storage_fail(SD_MISSING);
    bool moved=false;
    if(!error&&!stat(path,&st)){
        if(!config||!stat(backup,&st))error=SD_EXISTS;
        else if(rename(path,backup))error=storage_error();
        else moved=true;
    }
    if(!same_card(ticket))return storage_fail(SD_MISSING);
    if(!error&&rename(temp,path))error=storage_error();
    if(!same_card(ticket))return storage_fail(SD_MISSING);
    if(error){
        if(moved)(void)rename(backup,path);
        if(same_card(ticket))remove(temp);
        return storage_fail(error);
    }
    if(moved)remove(backup);
    stats.storage=SD_SAVED;
    return 0;
}

static void load_index(void)
{
    memset(index_db,0,sizeof(index_db));
    memset(ids,0,sizeof(ids));
    if(load(manifest,ids,sizeof(ids))!=sizeof(ids))memset(ids,0,sizeof(ids));
    for(unsigned i=0;i<TRACKS;i++)if(ids[i]){
        unsigned len=read_track(ids[i],"fp3",keys[i],sizeof(keys[i]));
        if(len%sizeof(uint32_t))continue;
        len/=sizeof(uint32_t);
        if(len>=MUSIC_HISTORY)index_db[i]=(music_index_t){ids[i],keys[i],len};
    }
}
static bool prefer_override(uint32_t id)
{
    char path[80];
    snprintf(path,sizeof(path),MUSIC_ROOT "/%lu.override.lrc",(unsigned long)id);
    FILE *f=fopen(path,"rb");
    if(!f)return false;
    fclose(f);return true;
}

/* Bilinear interpolation from the decoded cover, with a darkened cover crop
 * and a sharp square thumbnail. Pixels are already in native panel order. */
static uint16_t *artwork(const uint8_t *jpeg,size_t n,unsigned rot)
{
    if(!n)return NULL;
    tjhandle d=tjInitDecompress();
    if(!d)return NULL;
    int w=0,h=0,sub,color;
    uint8_t *raw=NULL;
    uint16_t *out=NULL;
    if(tjDecompressHeader3(d,jpeg,n,&w,&h,&sub,&color)||w<=0||h<=0||w>1024||h>1024)goto done;
    size_t bytes=(size_t)w*h*3;
    if(!(raw=malloc(bytes))||tjDecompress2(d,jpeg,n,raw,w,0,h,TJPF_RGB,TJFLAG_FASTDCT))goto done;
    out=malloc(480*854*2);
    if(!out)goto done;
    stats.art_bytes=(unsigned)bytes+480*854*2+(unsigned)n;
    int width=rot&1?854:480,height=rot&1?480:854;
    int side=rot&1?72:92,top=rot&1?73:91;
    int size=w<h?w:h;
    for(int y=0;y<height;y++)for(int x=0;x<width;x++){
        bool icon=x>=32&&x<32+side&&y>=top&&y<top+side;
        int xx=icon?x-32:x+(854-width)/2, yy=icon?y-top:y+(854-height)/2;
        unsigned factor=icon?100U:(unsigned)opacity;
        int u=xx*(size-1)*256/((icon?side:854)-1);
        int v=yy*(size-1)*256/((icon?side:854)-1);
        const uint8_t *a=raw+(((h-size)/2+(v>>8))*w+(w-size)/2+(u>>8))*3;
        int dx=(u>>8)+1<size?3:0,dy=(v>>8)+1<size?w*3:0;
        unsigned fx=u&255,fy=v&255;
        uint32_t rgb=0;
        for(int k=0;k<3;k++,a++){
            unsigned c=((a[0]*(256-fx)+a[dx]*fx)*(256-fy)+(a[dy]*(256-fx)+a[dy+dx]*fx)*fy)>>16;
            rgb=rgb*256+(icon?c:(c*factor+(100-factor)*(16+k*5))/100);
        }
        int i=rot==0?y*480+x:rot==1?x*480+479-y:rot==2?(853-y)*480+479-x:(853-x)*480+y;
        out[i]=(uint16_t)(((rgb>>8)&0xf800)|((rgb>>5)&0x7e0)|((rgb>>3)&31));
    }
done:
    free(raw);tjDestroy(d);
    return out;
}

static void resources(uint32_t id,unsigned rot)
{
    uint32_t start=sys_time_get_us();
    char meta[300]={0};
    size_t n=read_track(id,"txt",meta,sizeof(meta)-1);
    char *who=strchr(meta,'\n');
    if(who){*who++=0;who[strcspn(who,"\r\n")]=0;}
    if(n&&*meta)snprintf(title,sizeof(title),"%.140s",meta);
    else snprintf(title,sizeof(title),"ID %lu",(unsigned long)id);
    snprintf(artist,sizeof(artist),"%.140s",who&&*who?who:"SD / LOCAL");
    if(!lyrics)lyrics=malloc(MUSIC_MAX_LRC+1);
    bool custom=prefer_override(id);
    unsigned lines=0;
    if(lyrics){
        n=read_track(id,custom?"override.lrc":"lrc",lyrics,MUSIC_MAX_LRC);
        lyrics[n]=0;
        lines=music_parse_lrc(lyrics,verses,HUB_MUSIC_LINES);
    }
    free(background);background=NULL;stats.art_bytes=0;
    uint8_t *jpeg=malloc(MUSIC_MAX_ART);
    if(jpeg){
        n=read_track(id,"jpg",jpeg,MUSIC_MAX_ART);
        background=artwork(jpeg,n,rot);free(jpeg);
    }
    local=(hub_local_song_t){.id=id,.title=title,.artist=artist,.verses=verses,.count=lines,
        .background=background,.revision=++revision,.offset_ms=offset,.opacity=(unsigned)opacity};
    stats.cache=custom?2:lines?1:0;stats.lines=lines;stats.layout=rot;
    stats.art_us=sys_time_get_us()-start;stats.reloads++;
}

static bool card_ready;
static void read_settings(void)
{
    int v[2];
    if(load(settings,v,sizeof(v))==sizeof(v)&&v[0]>=-5000&&v[0]<=5000&&v[1]>=15&&v[1]<=75){
        offset=v[0];opacity=v[1];
        stats.delay=offset;stats.opacity=opacity;
    }
}
static void init_card(void *arg)
{
    (void)arg;
    int radio=hub_radio_start();
    int rc=board_msc_register_devices();
    if(!rc)rc=im_msc_event_register(media_changed,NULL);
    if(rc==IM_ERR_ALREADY_REGISTERED)rc=0;
    if(!rc)rc=im_msc_device_start(1);
    loaded_epoch=media_epoch;
    stats.sd=mounted();
    stats.storage=stats.sd?(read_only?SD_READ_ONLY:SD_IDLE):SD_MISSING;
    if(stats.sd){read_settings();load_index();}
    stats.delay=offset;stats.opacity=opacity;
    os_enter_critical();card_ready=true;os_exit_critical();
    im_shell_printf("LIBRARY card=%d mount=%d radio=%d\r\n",rc,stats.sd,radio);
}
void hub_library_start(void)
{
    thread_ptr_t t=os_thread_create("music_sd",16384,init_card,NULL);
    if(t)os_thread_join(t,NULL);
    else card_ready=true;
}

static int job_result;
static void network_job(void *arg)
{
    uint32_t id=(uint32_t)(uintptr_t)arg;
    job_result=id?hub_catalog_fetch(id,NULL):hub_radio_start();
}
static int network(uint32_t id)
{
    thread_ptr_t t=os_thread_create("music_net",49152,network_job,(void *)(uintptr_t)id);
    if(!t)return -1;
    os_thread_join(t,NULL);
    if(id){
        if(!same_card(fetch_epoch))job_result=storage_fail(SD_MISSING);
        else if(!job_result||stats.storage!=SD_SAVED)job_result=-1;
        os_enter_critical();stats.fetch=job_result;catalog_revision++;os_exit_critical();
    }
    im_shell_printf("LIBRARY %s result=%d\r\n",id?"fetch":"wifi",job_result);
    return job_result<0?-1:0;
}

int hub_library_command(int argc,char **argv)
{
    if(argc==1&&!strcmp(argv[0],"now")){hub_library_status();return 0;}
    if(argc==1&&!strcmp(argv[0],"wifi"))return network(0);
    if(argc==1&&!strcmp(argv[0],"reload")){
        os_enter_critical();catalog_revision++;os_exit_critical();return 0;
    }
    if(argc==2&&(!strcmp(argv[0],"fetch")||!strcmp(argv[0],"learn"))){
        char *end;
        unsigned long id=strtoul(argv[1],&end,10);
        if(*end||!id||id>=UINT32_MAX||argv[1][0]=='-')return -1;
        if(!same_card(loaded_epoch))return storage_fail(SD_MISSING);
        if(read_only)return storage_fail(SD_READ_ONLY);
        if(!strcmp(argv[0],"fetch")){
            fetch_epoch=loaded_epoch;stats.storage=SD_IDLE;return network(id);
        }
        os_enter_critical();requested_id=id;os_exit_critical();return 0;
    }
    if(argc==1&&(!strcmp(argv[0],"save")||!strcmp(argv[0],"cancel"))){
        if(!strcmp(argv[0],"save")){
            if(!same_card(loaded_epoch))return storage_fail(SD_MISSING);
            if(read_only)return storage_fail(SD_READ_ONLY);
            if(!learning||learn_count<MUSIC_HISTORY)return storage_fail(SD_SHORT);
            im_shell_printf("MUSIC queued, check storage and saved with music now\r\n");
        }
        os_enter_critical();requested_id=!strcmp(argv[0],"save")?UINT32_MAX:0;os_exit_critical();return 0;
    }
    im_shell_printf("usb_display music wifi | fetch ID | learn ID | save | cancel | reload\r\n");
    return -1;
}

#include "usb_display_sync.inc"

static void finish_learning(void)
{
    unsigned slot=TRACKS;
    for(unsigned i=0;i<TRACKS;i++){
        if(ids[i]==learning){slot=i;break;}
        if(!ids[i]&&slot==TRACKS)slot=i;
    }
    if(slot==TRACKS||learn_count<MUSIC_HISTORY){
        storage_fail(slot==TRACKS?SD_FULL:SD_SHORT);return;
    }
    char path[72];
    snprintf(path,sizeof(path),MUSIC_ROOT "/%lu.fp3",(unsigned long)learning);
    if(hub_save_file(path,recording,learn_count*sizeof(*recording)))return;
    uint32_t next[TRACKS];
    memcpy(next,ids,sizeof(ids));next[slot]=learning;
    if(hub_save_file(manifest,next,sizeof(next)))return;
    stats.learned=learn_count;
    load_index();
}
void hub_library_action(unsigned action)
{
    if(action==HUB_LRC_EARLIER&&offset<=4900)offset+=100;
    if(action==HUB_LRC_LATER&&offset>=-4900)offset-=100;
    if(action==HUB_ART_DIM&&opacity>15)opacity-=5;
    if(action==HUB_ART_BRIGHT&&opacity<75)opacity+=5;
    stats.delay=offset;stats.opacity=opacity;
    save_at=sys_time_get_ms();settings_dirty=true;
}

void hub_library_tick(uint32_t now,bool page,unsigned rot)
{
    static uint32_t last_tick,last_epoch,last_at;
    static music_match_t match,pending;
    static music_window_t w;
    os_enter_critical();
    bool enabled=card_ready;
    unsigned rev=catalog_revision,stream_epoch=epoch;
    uint32_t request=requested_id;
    if(request==UINT32_MAX)requested_id=0;
    os_exit_critical();
    if(!enabled)return;
    static uint32_t checked;
    unsigned ticket=media_epoch;
    if(ticket!=loaded_epoch||consumed_revision!=rev||now-checked>=500){
        checked=now;
        bool ready=mounted()&&ticket==media_epoch;
        bool changed=ticket!=loaded_epoch||ready!=!!stats.sd;
        if(changed||consumed_revision!=rev){
            consumed_revision=rev;
            if(changed){
                stats.sd=ready;loaded_epoch=ticket;
                stats.storage=ready?(read_only?SD_READ_ONLY:SD_IDLE):SD_MISSING;
                os_enter_critical();requested_id=0;os_exit_critical();
                request=learning=learn_count=stats.learned=0;primed=false;
                settings_dirty=false;
                if(ready)read_settings();
            }
            memset(ids,0,sizeof(ids));memset(index_db,0,sizeof(index_db));
            memset(history,0,sizeof(history));match.id=pending.id=0;
            stats.confidence=stats.runner=0;
            if(ready)load_index();
            if(!sync_pc.gen){
                hub_music_local(NULL);local.id=0;
                free(background);background=NULL;free(lyrics);lyrics=NULL;
                stats.cache=stats.lines=stats.art_bytes=0;
            }
        }
    }
    if(settings_dirty&&now-save_at>=800){
        int v[]={offset,opacity};
        settings_dirty=false;
        im_shell_printf("MUSIC settings saved=%u\r\n",!hub_save_file(settings,v,sizeof(v)));
    }
    if(learning!=request){
        if(request!=UINT32_MAX)stats.learned=0;
        if(request==UINT32_MAX&&learning){
            finish_learning();if(!sync_pc.gen)local.id=0;match.id=pending.id=0;
        }
        learning=request==UINT32_MAX?0:request;
        learn_count=0;primed=false;
    }
    for(unsigned step=0;step<3;step++){
        os_enter_critical();
        bool valid=producer!=consumer;
        if(valid){w=ring[consumer];consumer=(consumer+1)%4;}
        os_exit_critical();
        if(!valid)break;
        if(last_tick+1!=w.tick||last_epoch!=w.epoch){
            memset(history,0,sizeof(history));match.id=pending.id=0;
        }
        last_tick=w.tick;last_epoch=w.epoch;last_at=w.at;
        uint32_t t=sys_time_get_us();
        uint32_t k=music_key(&w);
        stats.left=w.peak[0];stats.right=w.peak[1];stats.bin=k&63;stats.n++;
        if(learning&&learn_count<MUSIC_MAX_TICKS){
            if(k)primed=true;
            if(primed)recording[learn_count++]=k;
        }
        memmove(history,history+1,sizeof(history)-sizeof(*history));history[MUSIC_HISTORY-1]=k;
        music_match_t next=music_follow(index_db,TRACKS,history,match);
        /* An isolated candidate cannot repopulate a cleared display. */
        if(!match.id&&next.id){
            bool confirmed=pending.id==next.id&&next.at>=pending.at&&next.at<=pending.at+2;
            pending=next;
            if(!confirmed)next.id=0;
        }else pending.id=0;
        match=next;
        stats.confidence=match.score;stats.runner=match.other;
        stats.match_us=sys_time_get_us()-t;
        if(stats.match_us>stats.match_max)stats.match_max=stats.match_us;
    }
    if(last_epoch!=stream_epoch||(int32_t)(now-last_at)>220){
        memset(history,0,sizeof(history));match.id=pending.id=0;
        stats.left=stats.right=stats.bin=stats.confidence=stats.runner=0;
    }
    stats.id=match.id;
    int age=(int32_t)(now-last_at);
    stats.at=match.id?match.at*100+(age>0?age:0):0;
    if(sync_tick(now,page,rot))return;
    if(!page||!match.id){
        hub_music_local(NULL);
        if(!page&&(background||lyrics)){
            free(background);background=NULL;free(lyrics);lyrics=NULL;local.id=0;
        }
        return;
    }
    if(local.id!=match.id||rot!=stats.layout||local.opacity!=(unsigned)opacity)resources(match.id,rot);
    if(local.offset_ms!=offset){local.offset_ms=offset;local.revision=++revision;}
    local.pos_ms=stats.at;local.confidence=match.score;
    for(unsigned i=0;i<TRACKS;i++)if(index_db[i].id==match.id)local.length_ms=index_db[i].count*100;
    hub_music_local(&local);
}

void hub_library_status(void)
{
    os_enter_critical();
    __typeof__(stats) s=stats;
    unsigned rx=arrival,n=published,lost=drops,e=epoch;
    os_exit_critical();
    uint32_t now=sys_time_get_ms();
    sync_status(now);
    im_shell_printf("LOCAL stream=%u windows=%u lost=%u epoch=%u L=%u R=%u key=%u match=%lu pos_ms=%lu votes=%u runner=%u analysis_us=%lu worst_us=%lu\r\n",
        rx&&now-rx<60,n,lost,e,s.left,s.right,s.bin,(unsigned long)s.id,(unsigned long)s.at,s.confidence,s.runner,(unsigned long)s.match_us,(unsigned long)s.match_max);
    im_shell_printf("ART sd=%d cache=%u lines=%u layout=%u loads=%lu art_us=%lu art_B=%lu delay_ms=%d opacity=%d learning=%lu ticks=%lu saved=%u fetch=%d storage=%s card_epoch=%u\r\n",
        s.sd,s.cache,s.lines,s.layout,(unsigned long)s.reloads,(unsigned long)s.art_us,(unsigned long)s.art_bytes,s.delay,s.opacity,(unsigned long)learning,(unsigned long)learn_count,s.learned,s.fetch,sd_result[s.storage],loaded_epoch);
}
#endif
