#include "tokens.h"
#include <ctype.h>
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_BYTES=1024 };
typedef struct {uint32_t a,b,rank,out;} Pair;
typedef struct {uint32_t at;uint16_t length,id;float score;} Piece;
typedef struct {
    char magic[4];
    uint32_t version,pairs,pieces,bytes,longest;
    float unknown;
    uint32_t reserved;
} Table;

static const Pair *pair_find(const Pair *pairs,unsigned count,uint32_t a,uint32_t b)
{
    unsigned lo=0,hi=count;
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        const Pair *v=pairs+mid;
        if(v->a==a && v->b==b)return v;
        if(v->a<a || (v->a==a && v->b<b))lo=mid+1;else hi=mid;
    }
    return NULL;
}

static int contraction(const unsigned char *p)
{
    static const char *const tails[]={"s","t","re","ve","m","ll","d"};
    if(*p!=39)return 0;
    for(unsigned i=0;i<sizeof(tails)/sizeof(tails[0]);i++) {
        unsigned n=0;
        while(tails[i][n] && p[n+1] && tolower(p[n+1])==tails[i][n])n++;
        if(!tails[i][n])return (int)n+1;
    }
    return 0;
}

static unsigned split_size(const unsigned char *p)
{
    unsigned n=(unsigned)contraction(p);
    if(n)return n;
    if(isalpha(p[0]) || (p[0]!='\r' && p[0]!='\n' && !isalnum(p[0]) && isalpha(p[1]))) {
        n=1;
        while(isalpha(p[n]))n++;
        return n;
    }
    if(isdigit(p[0]))return 1;
    n=p[0]==' ' && p[1] && !isspace(p[1]) && !isalnum(p[1]) ? 1:0;
    if(p[n] && !isspace(p[n]) && !isalnum(p[n])) {
        do {n++;} while(p[n] && !isspace(p[n]) && !isalnum(p[n]));
        while(p[n]=='\r' || p[n]=='\n')n++;
        return n;
    }
    n=0;
    unsigned newline=0;
    while(isspace(p[n])){if(p[n]=='\r' || p[n]=='\n')newline=n+1;n++;}
    if(newline)return newline;
    if(n>1 && p[n])return n-1;
    return n?n:1;
}

static int qwen_tokens(const unsigned char *p,const Table *h,const uint32_t *initial,
                       const Pair *pairs,AnimaTokens *out)
{
    uint32_t *ids=malloc(MAX_BYTES*sizeof(*ids));
    int rc=-1;
    if(!ids)return -1;
    while(*p) {
        unsigned n=split_size(p);
        for(unsigned j=0;j<n;j++)ids[j]=initial[p[j]];
        p+=n;
        while(n>1) {
            const Pair *best=NULL;
            for(unsigned j=1;j<n;j++) {
                const Pair *found=pair_find(pairs,h->pairs,ids[j-1],ids[j]);
                if(found && (!best || found->rank<best->rank))best=found;
            }
            if(!best)break;
            unsigned used=0;
            for(unsigned j=0;j<n;) {
                if(j+1<n && ids[j]==best->a && ids[j+1]==best->b){ids[used++]=best->out;j+=2;}
                else ids[used++]=ids[j++];
            }
            n=used;
        }
        if(n>ANIMA_PROMPT_LIMIT-out->nq)goto done;
        memcpy(out->qwen+out->nq,ids,n*sizeof(*ids));
        out->nq+=n;
    }
    if(!out->nq)out->qwen[out->nq++]=151643;
    rc=0;
done:
    free(ids);return rc;
}

static const Piece *piece_find(const Piece *entries,unsigned count,const char *words,
                               const char *key,unsigned length)
{
    unsigned lo=0,hi=count;
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        const Piece *v=entries+mid;
        unsigned shared=length<v->length?length:v->length;
        int cmp=memcmp(words+v->at,key,shared);
        if(!cmp)cmp=(int)v->length-(int)length;
        if(!cmp)return v;
        if(cmp<0)lo=mid+1;else hi=mid;
    }
    return NULL;
}

typedef struct {float score;uint16_t from,id;} Path;
static int t5_tokens(const unsigned char *prompt,const Table *h,const Piece *pieces,
                     const char *words,AnimaTokens *out)
{
    unsigned size=0;
    int space=1;
    char *normalized=malloc(MAX_BYTES+2);
    Path *best=malloc((MAX_BYTES+2)*sizeof(*best));
    int rc=-1;
    if(!normalized || !best)goto done;
    for(const unsigned char *p=prompt;*p;p++) {
        if(isspace(*p)){space=1;continue;}
        if(space)normalized[size++]=' ';
        normalized[size++]=(char)*p;
        space=0;
    }
    for(unsigned i=0;i<=size;i++)best[i].score=-FLT_MAX;
    best[0].score=0;
    for(unsigned i=0;i<size;i++) {
        int has_one=0;
        for(unsigned n=1;n<=h->longest && n<=size-i;n++) {
            const Piece *p=piece_find(pieces,h->pieces,words,normalized+i,n);
            if(!p)continue;
            if(n==1)has_one=1;
            float score=best[i].score+p->score;
            if(score>best[i+n].score)best[i+n]=(Path){score,(uint16_t)i,p->id};
        }
        if(!has_one && best[i].score+h->unknown>best[i+1].score)
            best[i+1]=(Path){best[i].score+h->unknown,(uint16_t)i,2};
    }
    for(unsigned pos=size;pos;) {
        Path p=best[pos];
        if(!(p.id==2 && out->nt && out->t5[out->nt-1]==2)) {
            if(out->nt>=ANIMA_PROMPT_LIMIT-1)goto done;
            out->t5[out->nt++]=p.id;
        }
        pos=p.from;
    }
    for(unsigned i=0;i<out->nt/2;i++) {
        uint32_t t=out->t5[i];out->t5[i]=out->t5[out->nt-1-i];out->t5[out->nt-1-i]=t;
    }
    out->t5[out->nt++]=1;
    rc=0;
done:
    free(normalized);free(best);return rc;
}

int anima_tokenize(const char *path,const char *prompt,AnimaTokens *out)
{
    if(!prompt || strlen(prompt)>MAX_BYTES || !out)return -1;
    for(const unsigned char *p=(const unsigned char *)prompt;*p;p++)
        if(*p>=127 || (*p<32 && !isspace(*p)))return -1;
    FILE *f=fopen(path,"rb");
    if(!f)return -1;
    Table h;
    uint32_t initial[256];
    Pair *pairs=NULL;Piece *pieces=NULL;char *words=NULL;
    int rc=-1;
    memset(out,0,sizeof(*out));
    if(fread(&h,sizeof(h),1,f)!=1 || memcmp(h.magic,"ATK1",4) || h.version!=1 ||
       !h.pairs || h.pairs>200000 || !h.pieces || h.pieces>40000 || h.bytes>1000000 ||
       !h.longest || h.longest>256 || fread(initial,sizeof(initial),1,f)!=1)goto done;
    pairs=malloc((size_t)h.pairs*sizeof(*pairs));
    if(!pairs || fread(pairs,sizeof(*pairs),h.pairs,f)!=h.pairs ||
       qwen_tokens((const unsigned char *)prompt,&h,initial,pairs,out))goto done;
    free(pairs);pairs=NULL;
    pieces=malloc((size_t)h.pieces*sizeof(*pieces));words=malloc(h.bytes);
    if(!pieces || !words || fread(pieces,sizeof(*pieces),h.pieces,f)!=h.pieces ||
       fread(words,1,h.bytes,f)!=h.bytes)goto done;
    for(unsigned i=0;i<h.pieces;i++)
        if(pieces[i].at>h.bytes || pieces[i].length>h.bytes-pieces[i].at)goto done;
    rc=t5_tokens((const unsigned char *)prompt,&h,pieces,words,out);
done:
    free(pairs);free(pieces);free(words);fclose(f);return rc;
}
