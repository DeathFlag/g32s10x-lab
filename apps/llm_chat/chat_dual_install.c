/* Provisioning image only. Never overwrite an existing card file. The paired
 * CRCs and header were generated with pack_dual.py --existing-linear from
 * the factory SmolLM2 native flat. Publish only after verifying both media. */
#include "chat_nand.h"
#include "chat_engine.h"
#include "chat_dual.h"
#include "im_log.h"
#include "dfs_posix.h"
#include <fcntl.h>
#include <malloc.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <sys/stat.h>

int chat_dual_install(void)
{
    const char *tmp="/mscblk1p0/SMOL.NEW", *path=CHAT_DUAL_PATH;
    static const uint8_t header[32]={0x4c,0x4c,0x4d,0x53,0x48,0x44,0x31,0,0xc0,0x16,0x2e,6,0x17,3,0,0,0,0,0,0,0x5f,7,0xa9,0x39,0xbc,0x84,0xa4,0xb3,0x87,0x75,0xce,0x61};
    struct stat st;
    if(!stat(path,&st))return 0; /* selected and verified by normal loader */
    struct statfs fs;
    if(statfs("/mscblk1p0",&fs) || (uint64_t)fs.f_bsize*fs.f_bfree<53U*1024*1024)return -1;
    uint8_t *buf=memalign(64,65536);
    if(!buf)return -1;
    int fd=open(tmp,O_CREAT|O_EXCL|O_WRONLY,0600);
    if(fd<0){free(buf);return -1;}
    memset(buf,0,4096);memcpy(buf,header,32);
    int ok=write(fd,buf,4096)==4096;
    uint32_t nh=0,th=0;
    for(uint32_t off=0;ok && off<103683776U;off+=65536) {
        uint32_t n=103683776U-off;if(n>65536)n=65536;
        ok=chat_nand_read_unprofiled(CHAT_SMOLLM2_NAND_BASE+off,buf,n)==0;
        if(!ok)break;
        if(off<791U*131072 && !(off&65536))nh=chat_dual_crc32(nh,buf,n);
        else ok=write(fd,buf,n)==(ssize_t)n;
    }
    if(fsync(fd))ok=0;
    if(close(fd))ok=0;
    llm_file f={0};
    if(ok)ok=llm_file_open(&f,tmp)==0 && f.store.size==4096+103683776U-791U*65536;
    if(ok)ok=!llm_store_read(&f.store,0,buf,32,NULL) && !memcmp(header,buf,32);
    for(uint32_t off=4096;ok && off<f.store.size;off+=65536) {
        uint32_t n=f.store.size-off;if(n>65536)n=65536;
        ok=!llm_store_read(&f.store,off,buf,n,NULL);
        if(ok)th=chat_dual_crc32(th,buf,n);
    }
    if(llm_file_close(&f))ok=0;
    ok=ok && nh==0x39a9075f && th==0xb3a484bc;
    if(ok)ok=stat(path,&st)!=0 && rename(tmp,path)==0;
    if(!ok)unlink(tmp);
    free(buf);return ok?0:-1;
}
