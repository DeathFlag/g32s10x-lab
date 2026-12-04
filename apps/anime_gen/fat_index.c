#include "ffconf.h"
#include "ff.h"
#include "anime_fat_extent.h"
#define HAVE_DIR_STRUCTURE
#include "dfs_fs.h"
#include "dfs_file.h"
#include <stdlib.h>
#include <string.h>

int anime_fat_layout(int fd,unsigned *type,unsigned *sector,unsigned *cluster,unsigned *fragments)
{
    struct dfs_fd *node=fd_get(fd);
    if(!node)return -1;
    int rc=-1;
    if(node->fs && node->fs->ops && !strcmp(node->fs->ops->name,"elm") && node->data){
        const FIL *file=node->data;
        const FATFS *fs=file->obj.fs;
        if(fs){
            *type=fs->fs_type;
#if FF_MAX_SS!=FF_MIN_SS
            *sector=fs->ssize;
#else
            *sector=FF_MIN_SS;
#endif
            *cluster=fs->csize;
            *fragments=file->cltbl && file->cltbl[0]>=4?(file->cltbl[0]-2)/2:0;
            rc=0;
        }
    }
    fd_put(node);
    return rc;
}

/* Build FatFs's supported cluster link map while the app owns this descriptor.
 * A preallocated scratch file can use the same map for random reads and writes. */
void *anime_fat_index(int fd,unsigned reserve)
{
    struct dfs_fd *node=fd_get(fd);
    DWORD *table=NULL;
    if(!node)return NULL;
    if(!node->fs || !node->fs->ops || strcmp(node->fs->ops->name,"elm") || !node->data)goto done;
    FIL *file=node->data;
    if(file->cltbl)goto done;
    FSIZE_t original=f_tell(file);
    if(reserve) {
        if(f_lseek(file,reserve)!=FR_OK || f_size(file)<reserve)goto restore;
        node->size=f_size(file);
    }
    unsigned words=128;
    for(int attempt=0;attempt<2;attempt++) {
        table=calloc(words,sizeof(*table));if(!table)break;
        table[0]=words;file->cltbl=table;
        FRESULT rc=f_lseek(file,CREATE_LINKMAP);
        if(rc==FR_OK)break;
        words=table[0];file->cltbl=NULL;free(table);table=NULL;
        if(rc!=FR_NOT_ENOUGH_CORE || words>8192)break;
    }
restore:
    f_lseek(file,original);node->pos=f_tell(file);
done:
    fd_put(node);
    return table;
}
void anime_fat_unindex(int fd,void *table)
{
    if(!table)return;
    struct dfs_fd *node=fd_get(fd);
    if(node) {
        FIL *file=node->data;
        if(file && file->cltbl==table)file->cltbl=NULL;
        fd_put(node);
    }
    free(table);
}
