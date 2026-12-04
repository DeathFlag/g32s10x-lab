#include "anime_board.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef struct {uint32_t offset;uint16_t key,value;} Word;
static const Word *find_word(const Word *idx,unsigned count,const char *data,const char *key,unsigned n)
{
    unsigned lo=0,hi=count;
    while(lo<hi) {
        unsigned m=lo+(hi-lo)/2,len=idx[m].key;
        int cmp=memcmp(key,data+idx[m].offset,len<n?len:n);
        if(!cmp)cmp=n<len?-1:n>len?1:0;
        if(!cmp)return idx+m;
        if(cmp<0)hi=m;else lo=m+1;
    }
    return NULL;
}
static int utf8_size(unsigned char c){return c<128?1:c<224?2:c<240?3:4;}
static int append(char *out,unsigned cap,unsigned *used,const char *s,unsigned n)
{
    if(!n)return 0;
    if(*used+n+3>cap)return -1;
    if(*used){out[(*used)++]=',';out[(*used)++]=' ';}
    memcpy(out+*used,s,n);*used+=n;out[*used]=0;
    return 0;
}
int anime_prompt(const char *root,const char *input,char *out,unsigned cap)
{
    int chinese=0;
    for(const unsigned char *p=(const unsigned char *)input;*p;p++)if(*p>=128)chinese=1;
    if(!chinese) {
        if(!input[0] || strlen(input)>=cap)return -1;
        strcpy(out,input);return 0;
    }
    char path[202];
    snprintf(path,sizeof(path),"%s/zh.dict",root);
    int fd=open(path,O_RDONLY),rc=-1;
    if(fd<0)return -1;
    uint32_t header[5];char *buf=NULL;
    if(read(fd,header,sizeof(header))!=(ssize_t)sizeof(header) || memcmp(header,"AZH1",4) ||
       header[1]!=1 || header[2]>260000 || header[3]!=20+header[2]*sizeof(Word) ||
       header[4]>12U*1024*1024)goto done;
    unsigned bytes=header[3]-20+header[4];
    buf=malloc(bytes);
    if(!buf)goto done;
    for(unsigned pos=0;pos<bytes;){
        unsigned n=bytes-pos>65536?65536:bytes-pos;
        ssize_t got=read(fd,buf+pos,n);if(got<=0)goto done;pos+=(unsigned)got;
    }
    Word *idx=(Word *)buf;char *data=buf+header[3]-20;
    for(unsigned i=0;i<header[2];i++)
        if(idx[i].offset>header[4] || idx[i].key+idx[i].value>header[4]-idx[i].offset)goto done;
    unsigned used=0,meaning=0;
    if(append(out,cap,&used,"anime illustration",18))goto done;
    for(const char *p=input;*p;) {
        if((unsigned char)*p<128) {
            const char *first=p;
            while(*p && (unsigned char)*p<128)p++;
            while(first<p && (unsigned char)*first<=32)first++;
            const char *end=p;while(end>first && (unsigned char)end[-1]<=32)end--;
            if(end>first){if(append(out,cap,&used,first,(unsigned)(end-first)))goto done;meaning++;}
            continue;
        }
        unsigned lengths[12],items=0,bytes_left=(unsigned)strlen(p);
        unsigned n=0;
        while(items<12 && n<bytes_left && (unsigned char)p[n]>=128) {
            unsigned width=(unsigned)utf8_size((unsigned char)p[n]);
            if(n+width>bytes_left)goto done;
            n+=width;lengths[items++]=n;
        }
        const Word *found=NULL;
        while(items && !found){n=lengths[--items];found=find_word(idx,header[2],data,p,n);}
        if(found) {
            if(found->value){if(append(out,cap,&used,data+found->offset+found->key,found->value))goto done;meaning++;}
            p+=n;
        } else p+=utf8_size((unsigned char)*p);
    }
    rc=meaning?0:-1;
done:
    free(buf);close(fd);return rc;
}
