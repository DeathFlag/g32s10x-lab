#include "anime_board.h"
#include "anima/prompt_cache.h"
#include "im_log.h"
#include "os/os.h"
#include <usb/usb.h>
#include <usb/gadget_serial.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { CHUNK=65536 };
static uint8_t data[CHUNK] __attribute__((aligned(64)));
static uint32_t crc_table[256];
static const char *const files[]={"unet.anq","clip.anq","vae.anq","clip.bpe","zh.dict","NOTICE.txt",
    "probe.apb","tokens.bin","qwen.anq","adapter.anq","pre.anq","dit0.anq","dit1.anq",
    "dit2.anq","dit3.anq","vae.anq","NOTICE.txt","zh.dict",
    "taesd.anq","taesd-license.txt","unet.tnq","vae.tnq","native.apb","taew.anq","taew-license.txt","dectest.f32",
    "spd.anq","unet.tnq","clip.anq","taesd.anq","clip.bpe","NOTICE.txt"};
static volatile int connected;
static int writer=-1;
static unsigned writer_id,writer_pos;
static int finish_write(void)
{
    int fd=writer;
    writer=-1;
    return fd<0?0:close(fd);
}
static uint32_t crc_feed(uint32_t crc,const uint8_t *p,unsigned n)
{
    while(n--)crc=crc_table[(crc^*p++)&255]^(crc>>8);
    return crc;
}
static int usb_write(const void *buf,unsigned n)
{
    const uint8_t *p=buf;
    while(n && connected) {
        int s=gadget_serial_write(p,n,1,3500);
        if(s<=0 || (unsigned)s>n)return -1;
        p+=s;n-=(unsigned)s;
    }
    return n?-1:0;
}
static int usb_read(void *buf,unsigned n)
{
    uint8_t *p=buf;
    while(n && connected){
        int s=gadget_serial_read(p,n,1,3500);
        if(s<=0 || (unsigned)s>n)return -1;
        p+=s;n-=(unsigned)s;
    }
    return n?-1:0;
}
static void reply(const char *s){usb_write(s,(unsigned)strlen(s));}
static void size_reply(const char *path)
{
    struct stat st;
    unsigned bytes=stat(path,&st)==0?(unsigned)st.st_size:0U;
    char s[48];snprintf(s,sizeof(s),"SIZE %u\n",bytes);reply(s);
}
static int disk_all(int fd,void *buffer,unsigned bytes,int writing)
{
    uint8_t *ptr=buffer;
    while(bytes) {
        ssize_t n=writing?write(fd,ptr,bytes):read(fd,ptr,bytes);
        if(n<=0)return -1;
        ptr+=n;bytes-=(unsigned)n;
    }
    return 0;
}
static void handle(char *line)
{
    char cmd[12],path[112],part[128],answer[64];
    unsigned id=0,at=0,n=0,expected=0;
    if(!strcmp(line,"ANIME?")){reply("ANIME1\n");return;}
    int fields=sscanf(line,"%11s %u %u %u %x",cmd,&id,&at,&n,&expected);
    if(fields<2){reply("ERR command\n");return;}
    if(writer>=0 && (strcmp(cmd,"WRITE") || writer_id!=id || writer_pos!=at) &&
       finish_write()){reply("ERR close\n");return;}
    int image=!strcmp(cmd,"IMAGE") || !strcmp(cmd,"READ");
    int test_image=!strcmp(cmd,"TESTIMAGE") || !strcmp(cmd,"TESTREAD");
    if(test_image){
        if(id){reply("ERR test image\n");return;}
        snprintf(path,sizeof(path),ANIMA_DIR "/DCTEST.BMP");
    }else if(image) {
        if(id>999999){reply("ERR image\n");return;}
        snprintf(path,sizeof(path),ANIME_DIR "/art%06u.bmp",id);
    } else {
        if(id>=sizeof(files)/sizeof(files[0])){reply("ERR file\n");return;}
        const char *dir=id>=27?SDXS_DIR:id<6 || (id>=18 && id<=22)?ANIME_DIR:ANIMA_DIR;
        snprintf(path,sizeof(path),"%s/%s",dir,files[id]);
    }
    snprintf(part,sizeof(part),"%s.part",path);
    if(!strcmp(cmd,"SIZE") || !strcmp(cmd,"IMAGE") || !strcmp(cmd,"TESTIMAGE")) {size_reply(path);return;}
    if(!strcmp(cmd,"PART")){size_reply(part);return;}
    if(!anime_claim()){reply("BUSY\n");return;}
    int fd=-1;
    if(!strcmp(cmd,"WRITE") && fields==5 && n && n<=CHUNK && at<0x60000000U) {
        if(writer<0) {
            writer=open(part,O_CREAT|O_WRONLY,0600);
            if(writer<0 || lseek(writer,0,SEEK_END)!=(off_t)at)goto failed;
            writer_id=id;writer_pos=at;
        }
        reply("READY\n");
        if(usb_read(data,n) || ~crc_feed(~0U,data,n)!=expected || disk_all(writer,data,n,1))goto failed;
        writer_pos+=n;
        reply("OK\n");
    } else if(!strcmp(cmd,"VERIFY") && fields==4) {
        /* VERIFY id length decimal_crc. Read through the filesystem after closing
         * the writer, including when resuming a previously installed model. */
        struct stat st;
        int staged=stat(part,&st)==0;
        fd=open(staged?part:path,O_RDONLY);
        if(fd<0 || lseek(fd,0,SEEK_END)!=(off_t)at || lseek(fd,0,SEEK_SET)!=0)goto failed;
        uint32_t crc=~0U;
        for(unsigned pos=0;pos<at;) {
            unsigned take=at-pos<CHUNK?at-pos:CHUNK;
            if(disk_all(fd,data,take,0))goto failed;
            crc=crc_feed(crc,data,take);pos+=take;
        }
        {int status=close(fd);fd=-1;if(status || ~crc!=n)goto failed;}
        if(staged && ((id>=11 && id<=15) || id==23)){
            /* A replacement model invalidates its derived TNPU layout even
             * when the SD filesystem reports the same modification time. */
            char layout[96];
            if(id<=14)snprintf(layout,sizeof(layout),ANIMA_DIR "/dit%u.tnq",id-11);
            else snprintf(layout,sizeof(layout),ANIMA_DIR "/%s.tnq",id==15?"vae":"taew");
            if(!access(layout,F_OK) && unlink(layout))goto failed;
        }
        if(staged && id>=7 && id<=9)anima_text_media_changed();
        if(staged && ((id>=10 && id<=14) || id==26))anima_mixed_media_changed();
        if(staged && rename(part,path))goto failed;
        anime_refresh_assets();
        reply("OK\n");
    } else if((!strcmp(cmd,"READ") || !strcmp(cmd,"TESTREAD")) && fields==4 && n && n<=CHUNK) {
        fd=open(path,O_RDONLY);
        if(fd<0 || lseek(fd,(off_t)at,SEEK_SET)!=(off_t)at || disk_all(fd,data,n,0))goto failed;
        snprintf(answer,sizeof(answer),"DATA %u %08lx\n",n,(unsigned long)~crc_feed(~0U,data,n));
        reply(answer);usb_write(data,n);
    } else if(!strcmp(cmd,"RESTART") && fields==2) {
        /* Only discard a partial transfer of the named model. */
        fd=open(part,O_CREAT|O_TRUNC|O_WRONLY,0600);if(fd<0)goto failed;
        reply("OK\n");
    } else goto failed;
    goto done;
failed:
    finish_write();
    reply("ERR transfer\n");
done:
    if(fd>=0)close(fd);
    anime_release();
}
static void port_connected(int on){connected=on;}
static void line_settings(struct usb_cdc_serial_param *p){(void)p;}
static void file_thread(void *unused)
{
    (void)unused;
    static const struct gadget_id id={.vendor_id=0x0525,.product_id=0xa4a7};
    static const struct usb_cdc_serial_param serial={.dwDTERate=115200,.bDataBits=8};
    for(unsigned i=0;i<256;i++) {
        uint32_t c=i;
        for(unsigned j=0;j<8;j++)c=(c>>1)^((c&1)?0xedb88320U:0);
        crc_table[i]=c;
    }
    if(usb_core_init() || gadget_serial_init(&id,&serial,port_connected,line_settings)){
        IM_LOGE("ANIME USB init failed");return;
    }
    char line[104];unsigned used=0;int overflow=0;
    for(;;) {
        if(!connected){finish_write();used=0;overflow=0;os_msleep(25);continue;}
        uint8_t ch;
        if(gadget_serial_read(&ch,1,1,100)<=0)continue;
        if(ch=='\n'){
            if(!overflow){line[used]=0;handle(line);}
            used=0;overflow=0;
        } else if(ch!='\r'){
            if(used+1<sizeof(line))line[used++]=(char)ch;else overflow=1;
        }
    }
}
void anime_usb_start(void)
{
    os_thread_create("anime_usb",16384,file_thread,NULL);
}
