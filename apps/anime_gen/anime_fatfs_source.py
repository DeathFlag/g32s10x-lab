"""Generate the anime application's FatFs translation unit from its installed SDK."""
from pathlib import Path
import sys


def once(data,old,new):
    if data.count(old)!=1:
        raise ValueError("Unexpected SDK FatFs source near "+repr(old))
    return data.replace(old,new)


def generate(source,target):
    data=source.read_bytes()
    newline=b"\r\n" if b"\r\n" in data else b"\n"
    start=data.index(newline+b"FRESULT f_read (")
    end=data.index(newline+b"FRESULT f_write (",start)
    body=data[start:end]
    body=once(body,b"BYTE *rbuff = (BYTE*)buff;",b"BYTE *rbuff = (BYTE*)buff;"+newline+
              b"\tconst UINT anime_limit=anime_fat_extent_limit(), anime_meter=anime_fat_meter_active();")
    read=b"if(disk_read(fs->pdrv,rbuff,sect,cc)!=RES_OK)ABORT(fs,FR_DISK_ERR);"
    body=once(body,read,newline.join((
        b"DWORD mapped_last=0;",
        b"                if(anime_limit && fp->cltbl && cc<btr/SS(fs))",
        b"                    cc=anime_fat_extent_sectors(fp,SS(fs),csect,btr/SS(fs),cc,anime_limit,&mapped_last);",
        b"                "+read)))
    advance=b"rcnt = SS(fs) * cc;"
    body=once(body,advance,newline.join((b"if(mapped_last)fp->clust=mapped_last;",
              b"                if(anime_meter)anime_fat_meter_add(cc,mapped_last!=0);",b"                "+advance)))
    data=once(data[:start]+body+data[end:],b'#include "diskio.h"',
              b'#include "anime_fat_extent.h"'+newline+b'#include "diskio.h"')
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.is_file() or target.read_bytes()!=data:target.write_bytes(data)


if __name__=="__main__":
    generate(Path(sys.argv[1]),Path(sys.argv[2]))
