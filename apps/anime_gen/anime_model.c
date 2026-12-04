#include "anime_model.h"
#include "anime_panel.h"
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef char check_entry_size[sizeof(AnimeWeight)==192 ? 1 : -1];

static int read_all(int fd, void *dst, size_t bytes)
{
    unsigned char *p = dst;
    while (bytes) {
        ssize_t n = read(fd, p, bytes);
        if (n <= 0) return -1;
        p += n;
        bytes -= (size_t)n;
    }
    return 0;
}

int anime_read(AnimeModel *model, uint32_t offset, void *dst, size_t bytes)
{
    if (offset > model->size || bytes > model->size-offset) return -1;
    if (model->next_read_offset_plus_one != offset+1U &&
        lseek(model->fd, (off_t)offset, SEEK_SET) != (off_t)offset) {
        model->next_read_offset_plus_one = 0;
        return -1;
    }
    if (read_all(model->fd, dst, bytes)) {
        /* A short read can move the descriptor even when read_all fails. */
        model->next_read_offset_plus_one = 0;
        return -1;
    }
    model->next_read_offset_plus_one = offset+(uint32_t)bytes+1U;
    model->bytes_read += bytes;
#ifdef ANIMA_PROMPT_PERSIST
    if(model->observe)model->observe(model->observer,offset,dst,bytes);
#endif
    return 0;
}

/* A 256x64x512 job takes about 1.9 ms on this board. Read no more than
 * 16 KiB per such job (about 1 ms on its SD card). The compute thread
 * owns both file positions and only writes into the next weight buffer. */
void an_panel_read_during(AnPanelRead *next,unsigned positions,unsigned rows,unsigned depth)
{
    if(!next || !next->model || next->failed || next->loaded>=next->length)return;
    unsigned bytes=(positions*rows*depth/512)&~4095U;
    if(bytes<8192)return;
    if(bytes>16384)bytes=16384;
    if(bytes>next->length-next->loaded)bytes=next->length-next->loaded;
    if(anime_read(next->model,next->offset+next->loaded,next->buffer+next->loaded,bytes))
        next->failed=1;
    else next->loaded+=bytes;
}

void anime_model_close(AnimeModel *model)
{
#ifdef ANIME_TNPU
    anime_fat_unindex(model->fd,model->fat_index);
#endif
    if (model->fd >= 0) close(model->fd);
    free(model->entries);
    memset(model, 0, sizeof(*model));
    model->fd = -1;
}

int anime_model_open(AnimeModel *model, const char *path)
{
    uint32_t header[8];
    memset(model, 0, sizeof(*model));
    model->fd = open(path, O_RDONLY);
    if (model->fd < 0) return -1;
    if (read_all(model->fd, header, sizeof(header)) ||
        memcmp(header, "ANQ1", 4) || header[1] != 1 || !header[2] ||
        header[2] > 4096 || header[3] != sizeof(AnimeWeight) ||
        header[4] >= INT32_MAX || header[5] != sizeof(header)) goto bad;
    off_t end = lseek(model->fd, 0, SEEK_END);
    if (end < 0 || (uint32_t)end != header[4]) goto bad;
#ifdef ANIME_TNPU
    model->fat_index=anime_fat_index(model->fd,0);
#endif
    model->size = header[4];
    model->source_size=header[6];
    model->source_stamp=header[7];
    model->count = header[2];
    model->entries = calloc(model->count, sizeof(*model->entries));
    if (!model->entries || anime_read(model, header[5], model->entries,
                                      model->count * sizeof(*model->entries))) goto bad;
    uint32_t first = sizeof(header) + model->count*sizeof(*model->entries);
    for (uint32_t i=0; i<model->count; ++i) {
        const AnimeWeight *w = model->entries+i;
        if (!memchr(w->name, 0, sizeof(w->name)) || !w->name[0] ||
            (i && strcmp(w[-1].name, w->name) >= 0) ||
            (w->type != ANIME_F32 && w->type != ANIME_Q8 && w->type != ANIME_BF16 && w->type != ANIME_PANELS) ||
            w->ndim < 1 || w->ndim > 4 ||
            w->offset < first || w->offset > model->size || w->bytes > model->size-w->offset)
            goto bad;
        uint64_t count=1;
        for (uint32_t j=0;j<w->ndim;++j) {
            if (!w->dim[j] || count > model->size/w->dim[j]) goto bad;
            count *= w->dim[j];
        }
        unsigned element_bytes = w->type == ANIME_F32 ? 4U : w->type == ANIME_BF16 ? 2U : 1U;
        if(w->type==ANIME_PANELS){
            unsigned rows=w->dim[0],depth=(unsigned)(count/rows),tail=rows%AN_PANEL_ROWS;
            unsigned stripes=1;
            if(w->convolution==2){
                if(w->ndim!=2 || depth%AN_PANEL_K)goto bad;
                stripes=depth/AN_PANEL_K;depth=AN_PANEL_K;
            }
            if((w->ndim!=2 && w->ndim!=4) || rows%8 || depth%8 || depth>65536 ||
               stripes*((uint64_t)(rows/AN_PANEL_ROWS)*an_panel_bytes(AN_PANEL_ROWS,depth)+
               (tail?an_panel_bytes(tail,depth):0))!=w->bytes)goto bad;
        } else if (count*element_bytes != w->bytes) goto bad;
        if (w->type == ANIME_BF16 && (w->ndim != 2 || w->scales || w->convolution)) goto bad;
        if ((w->type == ANIME_Q8 || w->type == ANIME_PANELS) && (w->scales < first || w->scales > model->size ||
                              w->dim[0] > (model->size-w->scales)/4)) goto bad;
    }
    return 0;
bad:
    anime_model_close(model);
    return -1;
}

const AnimeWeight *anime_weight(const AnimeModel *model, const char *name)
{
    size_t lo=0, hi=model->count;
    while (lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        int c=strcmp(name,model->entries[mid].name);
        if (!c) return model->entries+mid;
        if (c<0) hi=mid;
        else lo=mid+1;
    }
    return NULL;
}

typedef struct { uint16_t left,right,rank,result; } Merge;
static const Merge *lookup(const Merge *pairs,uint32_t count,uint16_t left,uint16_t right)
{
    uint32_t lo=0,hi=count;
    uint32_t key=((uint32_t)left<<16)|right;
    while(lo<hi) {
        uint32_t m=lo+(hi-lo)/2, k=((uint32_t)pairs[m].left<<16)|pairs[m].right;
        if(k==key)return pairs+m;
        if(k<key)lo=m+1;else hi=m;
    }
    return NULL;
}

static int category(unsigned c)
{
    if(c<=32) return 0;
    if((c>='a' && c<='z') || (c>='A' && c<='Z') || c>=128) return 1;
    if(c>='0' && c<='9') return 2;
    return 3;
}

static size_t suffix(const unsigned char *p)
{
    static const char *const endings[]={"'s","'t","'re","'ve","'m","'ll","'d"};
    if(*p!=39) return 0;
    for(unsigned i=0;i<sizeof(endings)/sizeof(endings[0]);i++) {
        const char *candidate=endings[i];
        size_t j=1;
        while(candidate[j] && p[j] && (unsigned)(p[j]|32u)==(unsigned)candidate[j]) ++j;
        if(!candidate[j]) return j;
    }
    return 0;
}

int anime_tokenize(const char *table_path,const char *prompt,uint16_t ids[77])
{
    uint32_t header[6];
    uint16_t initial[2][256];
    Merge *pairs=NULL;
    int fd=open(table_path,O_RDONLY), rc=-1;
    if(fd<0) return -1;
    if(read_all(fd,header,sizeof(header)) || memcmp(header,"ABP1",4) || header[1]!=1 ||
       !header[2] || header[2]>65535 || header[3]>65535 || header[4]>65535 ||
       header[5]!=77 || read_all(fd,initial,sizeof(initial))) goto done;
    pairs=malloc(header[2]*sizeof(*pairs));
    if(!pairs || read_all(fd,pairs,header[2]*sizeof(*pairs)))goto done;
    unsigned used=0;
    ids[used++]=(uint16_t)header[3];
    const unsigned char *p=(const unsigned char *)prompt;
    while(*p && used<76) {
        unsigned kind=category(*p);
        if(!kind){++p;continue;}
        size_t n=suffix(p);
        if(!n) {
            n=1;
            if(kind!=2) while(p[n] && category(p[n])==(int)kind && !suffix(p+n)) ++n;
        }
        if(n>1024)goto done;
        uint16_t *word=malloc(n*sizeof(*word));
        if(!word)goto done;
        for(size_t i=0;i<n;++i) {
            unsigned c=p[i];
            if(c>='A' && c<='Z')c+=32;
            word[i]=initial[i+1==n][c];
        }
        p+=n;
        while(n>1) {
            const Merge *best=NULL;
            for(size_t i=1;i<n;++i){
                const Merge *m=lookup(pairs,header[2],word[i-1],word[i]);
                if(m && (!best || m->rank<best->rank))best=m;
            }
            if(!best)break;
            size_t out=0;
            for(size_t i=0;i<n;) {
                if(i+1<n && word[i]==best->left && word[i+1]==best->right){
                    word[out++]=best->result;i+=2;
                } else word[out++]=word[i++];
            }
            n=out;
        }
        for(size_t i=0;i<n && used<76;++i) ids[used++]=word[i];
        free(word);
    }
    while(used<77)ids[used++]=(uint16_t)header[4];
    rc=0;
done:
    free(pairs);
    close(fd);
    return rc;
}
