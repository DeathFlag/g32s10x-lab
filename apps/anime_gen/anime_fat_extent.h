#ifndef ANIME_FAT_EXTENT_H
#define ANIME_FAT_EXTENT_H

#include "ff.h"

UINT anime_fat_extent_limit(void);
UINT anime_fat_extent_set_limit(UINT bytes);
typedef struct {UINT direct,widened,sectors;} AnimeFatReadStats;
UINT anime_fat_meter_active(void);
void anime_fat_meter_start(void);
AnimeFatReadStats anime_fat_meter_stop(void);
void anime_fat_meter_add(UINT sectors,int widened);
UINT anime_fat_extent_sectors(const FIL *file,UINT sector_bytes,UINT within,
                              UINT wanted,UINT ordinary,UINT limit,DWORD *last);
int anime_fat_layout(int fd,unsigned *type,unsigned *sector,unsigned *cluster,unsigned *fragments);

#endif
