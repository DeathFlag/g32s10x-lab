/* Only an explicit or currently playing catalogue number leaves the board. No PCM, fingerprints,
 * cookies or account credentials. Never follow a server-provided arbitrary URL. */
#include "usb_display_library.h"
#include "board_wifi.h"
#include "im_net_wifi.h"
#include "im_shell.h"
#include "im_time.h"
#include "hal_dtrng.h"
#include "hal_cpm.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ctr_drbg.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int hub_radio_start(void)
{
    if(im_net_wifi_init_status_get())return 0;
    int rc=board_wifi_init();
    if(!rc)rc=im_net_wifi_init();
    if(!rc)rc=im_net_wifi_start();
    return rc;
}

static int entropy(void *unused,unsigned char *out,size_t n)
{
    (void)unused;
    while(n){
        uint32_t v;
        if(hal_dtrng_random_get(DTRNG,&v)!=IM_OK)return -1;
        size_t take=n>4?4:n;
        memcpy(out,&v,take);out+=take;n-=take;
    }
    return 0;
}

/* The EVB has no trusted wall clock. Pin the entire verified DER leaf for
 * each origin. A certificate rotation requires an explicit firmware update. */
static int verify_leaf(void *expected,mbedtls_x509_crt *crt,int depth,uint32_t *flags)
{
    uint8_t digest[32];
    const char *hex=expected;
    if(!depth){
        if(mbedtls_sha256_ret(crt->raw.p,crt->raw.len,digest,0))return -1;
        for(unsigned i=0;i<32;i++){
            const char *digits="0123456789abcdef";
            if(hex[2*i]!=digits[digest[i]>>4]||hex[2*i+1]!=digits[digest[i]&15])return -1;
        }
    }
    *flags=0;
    return 0;
}

static int unpack(char *data,size_t n)
{
    char *body=strstr(data,"\r\n\r\n");
    if(!body||strncmp(data,"HTTP/1.",7)||strncmp(data+8," 200 ",5))return -1;
    *body=0;body+=4;
    size_t len=n-(size_t)(body-data);
    bool chunks=false;
    long size=-1;
    for(char *l=data;l;){
        if(!strncasecmp(l,"Transfer-Encoding: chunked",26))chunks=true;
        if(!strncasecmp(l,"Content-Length:",15))size=strtol(l+15,NULL,10);
        l=strstr(l,"\r\n");if(l)l+=2;
    }
    if(!chunks){
        if(size<1||(size_t)size!=len)return -2;
        memmove(data,body,len);data[len]=0;return (int)len;
    }
    size_t used=0;
    for(;;){
        char *end;
        unsigned long chunk=strtoul(body,&end,16);
        if(end==body||end>data+n-2||end[0]!='\r'||end[1]!='\n')return -3;
        body=end+2;
        if(!chunk){data[used]=0;return (int)used;}
        if(chunk>(size_t)(data+n-body)||data+n-body-chunk<2||
           body[chunk]!='\r'||body[chunk+1]!='\n')return -4;
        memmove(data+used,body,chunk);
        used+=chunk;body+=chunk+2;
    }
}

static int get(const char *host,const char *path,char *buf,size_t capacity)
{
    static const char pins[][65]={
        "20df64d590d019df2a72b0cd3ae186368866a517dc7ef61cd47ad93c9c852465",
        "caa98970b3dcd081f0560c03b5e226021bb1e21efef7138d889724ac1c3e1325"
    };
    int rc=-1;
    uint32_t start=sys_time_get_ms();
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_ctr_drbg_context rng;
    mbedtls_x509_crt empty;
    mbedtls_net_init(&net);mbedtls_ssl_init(&ssl);mbedtls_ssl_config_init(&conf);
    mbedtls_ctr_drbg_init(&rng);mbedtls_x509_crt_init(&empty);
    char request[640];
    int n=snprintf(request,sizeof(request),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0\r\nReferer: https://music.163.com/\r\n"
        "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",path,host);
    if(n<=0||(size_t)n>=sizeof(request))goto done;
    hal_dtrng_init_t cfg;
    if(hal_dtrng_init_config_default(&cfg)||hal_cpm_clk_enable(HAL_CPM_ID_GATE_DTRNG)||
       hal_dtrng_init(DTRNG,&cfg))goto done;
    rc=mbedtls_ctr_drbg_seed(&rng,entropy,NULL,(const uint8_t *)"hub-catalog",11);
    if(rc)goto done;
    rc=mbedtls_ssl_config_defaults(&conf,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT);
    if(rc)goto done;
    mbedtls_ssl_conf_min_version(&conf,3,3);
    mbedtls_ssl_conf_authmode(&conf,MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf,&empty,NULL);
    mbedtls_ssl_conf_verify(&conf,verify_leaf,(void *)pins[!!strcmp(host,"music.163.com")]);
    mbedtls_ssl_conf_rng(&conf,mbedtls_ctr_drbg_random,&rng);
    mbedtls_ssl_conf_read_timeout(&conf,6000);
    if((rc=mbedtls_ssl_setup(&ssl,&conf))||(rc=mbedtls_ssl_set_hostname(&ssl,host))||
       (rc=mbedtls_net_connect(&net,host,"443",MBEDTLS_NET_PROTO_TCP)))goto done;
    mbedtls_ssl_set_bio(&ssl,&net,mbedtls_net_send,mbedtls_net_recv,mbedtls_net_recv_timeout);
    if((rc=mbedtls_ssl_handshake(&ssl)))goto done;
    for(int sent=0;sent<n;sent+=rc){
        rc=mbedtls_ssl_write(&ssl,(unsigned char *)request+sent,n-sent);
        if(rc<=0)goto done;
    }
    size_t used=0;
    while(used<capacity-1&&sys_time_get_ms()-start<20000U){
        rc=mbedtls_ssl_read(&ssl,(unsigned char *)buf+used,capacity-used-1);
        if(rc<=0)break;
        used+=(size_t)rc;
    }
    buf[used]=0;
    if(used)rc=unpack(buf,used);
done:
    mbedtls_net_free(&net);mbedtls_ssl_free(&ssl);mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&rng);mbedtls_x509_crt_free(&empty);
    im_shell_printf("CATALOG tls=%s bytes_or_error=%d time_ms=%lu\r\n",host,rc,(unsigned long)(sys_time_get_ms()-start));
    return rc;
}

static int cache(uint32_t id,const char *ext,const char *data,size_t bytes)
{
    char name[64];
    snprintf(name,sizeof(name),MUSIC_ROOT "/%lu.%s",(unsigned long)id,ext);
    return hub_save_file(name,data,bytes);
}

bool hub_catalog_online(void)
{
    im_net_ipv4_addr_t ip={0};
    return im_net_wifi_init_status_get()&&!im_net_wifi_ip_get(&ip)&&ip.addr;
}

static int store(hub_download_t *ram,uint32_t id,const char *ext,const char *data,size_t n)
{
    if(!ram)return cache(id,ext,data,n);
    void *copy=malloc(n+1);
    if(!copy)return -1;
    memcpy(copy,data,n);((char *)copy)[n]=0;
    if(!strcmp(ext,"jpg")){ram->jpeg=copy;ram->jpeg_size=n;}
    else {ram->lrc=copy;ram->lrc_size=n;}
    return 0;
}

static int cover(uint32_t id,const char *url,char *buf,size_t capacity,hub_download_t *ram)
{
    if(!url||strncmp(url,"https://p",9)||url[9]<'1'||url[9]>'9'||strncmp(url+10,".music.126.net/",15))return 0;
    char host[]="p1.music.126.net",path[240];
    host[1]=url[9];url+=24;
    if(strlen(url)>205||strspn(url,"/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789=_-.")!=strlen(url))return 0;
    snprintf(path,sizeof(path),"%s?imageView&thumbnail=256y256&type=jpg&quality=80",url);
    int n=get(host,path,buf,capacity);
    return n>32&&n<=(int)MUSIC_MAX_ART&&(uint8_t)buf[0]==255&&(uint8_t)buf[1]==216&&
           !store(ram,id,"jpg",buf,(size_t)n);
}

#define FIELD cJSON_GetObjectItemCaseSensitive
int hub_catalog_fetch(uint32_t id,hub_download_t *ram)
{
    const size_t cap=MUSIC_MAX_ART+8192;
    char *buf=malloc(cap),path[160],meta[300];
    if(!buf)return -1;
    unsigned ok=0;bool failed=false;
    if(ram&&!(ram->want&1))goto lyric_only;
    snprintf(path,sizeof(path),"/api/song/detail/?id=%lu&ids=%%5B%lu%%5D",(unsigned long)id,(unsigned long)id);
    int n=get("music.163.com",path,buf,cap);
    cJSON *root=n>0?cJSON_Parse(buf):NULL;
    cJSON *song=cJSON_GetArrayItem(FIELD(root,"songs"),0);
    cJSON *sid=FIELD(song,"id"),*title=FIELD(song,"name");
    cJSON *artist=FIELD(cJSON_GetArrayItem(FIELD(song,"artists"),0),"name");
    cJSON *art=FIELD(FIELD(song,"album"),"picUrl");
    if(cJSON_IsNumber(sid)&&sid->valuedouble==id&&cJSON_IsString(title)&&cJSON_IsString(artist)){
        int len=snprintf(meta,sizeof(meta),"%s\n%s\n",title->valuestring,artist->valuestring);
        if(!ram&&len>0&&(size_t)len<sizeof(meta)){
            if(cache(id,"txt",meta,len))failed=true;else ok|=1;
        }
        if(cJSON_IsString(art)){
            if(cover(id,art->valuestring,buf,cap,ram))ok|=2;else if(!ram)failed=true;
        }
    }
    cJSON_Delete(root);
lyric_only:
    if(ram&&!(ram->want&2)){free(buf);return (int)ok;}
    snprintf(path,sizeof(path),"/api/song/lyric?id=%lu&lv=-1&kv=-1&tv=-1",(unsigned long)id);
    n=get("music.163.com",path,buf,cap);
    root=n>0?cJSON_Parse(buf):NULL;
    cJSON *lyric=FIELD(FIELD(root,"lrc"),"lyric");
    if(cJSON_IsString(lyric)){
        size_t len=strlen(lyric->valuestring);
        if(len&&len<=MUSIC_MAX_LRC){
            if(store(ram,id,"lrc",lyric->valuestring,len))failed=true;else ok|=4;
        }
    }
    cJSON_Delete(root);free(buf);
    return failed?-1:(int)ok;
}
