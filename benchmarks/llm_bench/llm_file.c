#include "llm_file.h"
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
static int file_read(void *context,uint64_t offset,uint8_t *dst,uint32_t bytes,uint32_t *got)
{
    llm_file *f=context;off_t pos=(off_t)offset;
    if(!f->opened || pos<0 || (uint64_t)pos!=offset)return -1;
    if(lseek(f->fd,pos,SEEK_SET)!=pos)return -1;
    ssize_t n=read(f->fd,dst,bytes);
    if(n<0)return -1;
    *got=(uint32_t)n;return 0;
}
int llm_file_open(llm_file *f,const char *path)
{
    struct stat st;
    if(!f || !path || !path[0] || f->opened)return LLM_STORE_STATE;
    int fd=open(path,O_RDONLY);
    if(fd<0)return LLM_STORE_IO;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<=0) {
        close(fd);return LLM_STORE_IO;
    }
    f->fd=fd;f->opened=1;
    return llm_store_bind(&f->store,file_read,f,(uint64_t)st.st_size);
}
int llm_file_close(llm_file *f)
{
    if(!f)return LLM_STORE_STATE;
    int ret=f->opened?close(f->fd):0;
    memset(f,0,sizeof(*f));return ret?LLM_STORE_IO:0;
}
