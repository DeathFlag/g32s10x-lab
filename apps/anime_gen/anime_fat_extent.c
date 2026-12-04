#include "anime_fat_extent.h"

static UINT limit_bytes;
static UINT metering;
static AnimeFatReadStats stats;

UINT anime_fat_meter_active(void){return __atomic_load_n(&metering,__ATOMIC_ACQUIRE);}
void anime_fat_meter_start(void)
{
    __atomic_store_n(&stats.direct,0,__ATOMIC_RELAXED);
    __atomic_store_n(&stats.widened,0,__ATOMIC_RELAXED);
    __atomic_store_n(&stats.sectors,0,__ATOMIC_RELAXED);
    __atomic_store_n(&metering,1,__ATOMIC_RELEASE);
}

AnimeFatReadStats anime_fat_meter_stop(void)
{
    __atomic_store_n(&metering,0,__ATOMIC_RELEASE);
    return (AnimeFatReadStats){__atomic_load_n(&stats.direct,__ATOMIC_RELAXED),
        __atomic_load_n(&stats.widened,__ATOMIC_RELAXED),__atomic_load_n(&stats.sectors,__ATOMIC_RELAXED)};
}

void anime_fat_meter_add(UINT sectors,int widened)
{
    __atomic_fetch_add(&stats.direct,1,__ATOMIC_RELAXED);
    __atomic_fetch_add(&stats.sectors,sectors,__ATOMIC_RELAXED);
    if(widened)__atomic_fetch_add(&stats.widened,1,__ATOMIC_RELAXED);
}

UINT anime_fat_extent_limit(void)
{
    return __atomic_load_n(&limit_bytes,__ATOMIC_RELAXED);
}

UINT anime_fat_extent_set_limit(UINT bytes)
{
    const UINT maximum=512U*1024U;
    return __atomic_exchange_n(&limit_bytes,bytes>maximum?maximum:bytes,__ATOMIC_RELAXED);
}

/* Each CLMT pair identifies a physically contiguous extent. f_read supplies
 * the cluster that contains the first requested sector and commits last only
 * after disk_read succeeds. Scratch files opened for writing keep FatFs policy. */
UINT anime_fat_extent_sectors(const FIL *file,UINT sector_bytes,UINT within,
                              UINT wanted,UINT ordinary,UINT limit,DWORD *last)
{
    const FATFS *fs=file->obj.fs;
    const DWORD *map=file->cltbl;
    if(!map || !sector_bytes || file->flag&FA_WRITE ||
       fs->fs_type<FS_FAT12 || fs->fs_type>FS_EXFAT || !fs->csize || within>=fs->csize)return ordinary;
    UINT direct=limit/sector_bytes;
    if(direct>wanted)direct=wanted;
    if(direct<=ordinary)return ordinary;
    DWORD words=map[0],current=file->clust;
    if(words<4 || words>8192 || (words&1) || current<2 || current>=fs->n_fatent)return ordinary;
    for(DWORD i=1;i+1<words;i+=2){
        DWORD count=map[i],first=map[i+1];
        if(!count || first<2 || first>=fs->n_fatent || count>fs->n_fatent-first)return ordinary;
        if(current<first || current-first>=count)continue;
        DWORD available=count-(current-first);
        UINT clusters=1+(within+direct-1)/fs->csize;
        if(available<clusters)direct=(UINT)available*fs->csize-within;
        if(direct<=ordinary)return ordinary;
        *last=current+(within+direct-1)/fs->csize;
        return direct;
    }
    return ordinary;
}
