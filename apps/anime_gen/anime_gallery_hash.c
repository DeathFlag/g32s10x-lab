#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <tinycrypt/constants.h>
#include <tinycrypt/sha256.h>

int anime_file_sha256(const char *path,char hex[65],unsigned *length)
{
    static const char alphabet[]="0123456789abcdef";
    int fd=open(path,O_RDONLY);
    if(fd<0)return -1;
    struct stat info;
    struct tc_sha256_state_struct state;
    uint8_t digest[TC_SHA256_DIGEST_SIZE],*buffer=malloc(16384);
    unsigned count=0;
    int rc=-1;
    if(!buffer || fstat(fd,&info) || info.st_size<0 || (uint64_t)info.st_size>UINT32_MAX ||
       tc_sha256_init(&state)!=TC_CRYPTO_SUCCESS)goto done;
    for(;;){
        ssize_t n=read(fd,buffer,16384);
        if(n<0 || (uint64_t)count+(size_t)n>(uint64_t)info.st_size)goto done;
        if(!n)break;
        if(tc_sha256_update(&state,buffer,(size_t)n)!=TC_CRYPTO_SUCCESS)goto done;
        count+=(unsigned)n;
    }
    if(count!=(uint64_t)info.st_size || tc_sha256_final(digest,&state)!=TC_CRYPTO_SUCCESS)goto done;
    for(unsigned i=0;i<sizeof(digest);i++){
        hex[2*i]=alphabet[digest[i]>>4];
        hex[2*i+1]=alphabet[digest[i]&15];
    }
    hex[64]=0;*length=count;rc=0;
done:
    free(buffer);close(fd);return rc;
}

#ifdef ANIME_TNPU
#include "anime_board.h"
#include "im_shell.h"
#include <stdio.h>

static int gallery_hash(int argc,char **argv,void *unused)
{
    (void)unused;
    if(argc!=2 || argv[1][0]<'0' || argv[1][0]>'9')return -1;
    char *tail;
    unsigned long id=strtoul(argv[1],&tail,10);
    if(*tail || !id || id>999999 || !anime_claim())return -1;
    char path[128],digest[65];
    unsigned length;
    snprintf(path,sizeof(path),ANIME_DIR "/art%06lu.bmp",id);
    int rc=anime_file_sha256(path,digest,&length);
    anime_release();
    if(!rc)im_shell_printf("ANIMA gallery id=%lu bytes=%u sha256=%s\n",id,length,digest);
    im_shell_printf("ANIMA gallery hash rc=%d\n",rc);
    return rc;
}

void anime_register_gallery_hash(void)
{
    static const im_shell_command_t command={.name="animahash",.usage="animahash GALLERY_ID",
        .help="hash a stored gallery bitmap on the board",.handler=gallery_hash};
    im_shell_register_command(&command);
}
#endif
