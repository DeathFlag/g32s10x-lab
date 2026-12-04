#include "anime_ime.h"
#include <string.h>

extern const unsigned char anime_ime_data[];

/* Ordered pinyin records, a T9-ordered array of record IDs, and UTF-8 strings. */
static unsigned u16(const unsigned char *p){return p[0]|(unsigned)p[1]<<8;}
static uint32_t u32(const unsigned char *p){return u16(p)|(uint32_t)u16(p+2)<<16;}
unsigned anime_ime_word_count(void){return u32(anime_ime_data);}

static const unsigned char *record(unsigned pos,int numeric)
{
    const unsigned char *records=anime_ime_data+4;
    if(numeric)pos=u16(records+8*anime_ime_word_count()+2*pos);
    return records+8*pos;
}

static const char *spelling(const unsigned char *row)
{
    return (const char *)anime_ime_data+4+10*anime_ime_word_count()+u32(row);
}

static int compare(unsigned pos,const char *query,unsigned length,int numeric,int prefix)
{
    const unsigned char *row=record(pos,numeric);
    const char *key=spelling(row);
    unsigned n=row[4]<length?row[4]:length;
    if(!numeric){
        int cmp=memcmp(key,query,n);
        if(cmp)return cmp;
    }else{
        static const char digits[]="22233344455566677778889999";
        for(unsigned i=0;i<n;i++){
            int cmp=digits[key[i]-'a']-query[i];
            if(cmp)return cmp;
        }
    }
    return row[4]<length?-1:!prefix && row[4]>length;
}

static unsigned boundary(const char *query,unsigned length,int numeric,int prefix,int after)
{
    unsigned lo=0,hi=anime_ime_word_count();
    while(lo<hi){
        unsigned mid=lo+(hi-lo)/2;
        int cmp=compare(mid,query,length,numeric,prefix);
        if(cmp<0 || (!cmp && after))lo=mid+1;
        else hi=mid;
    }
    return lo;
}

/* Best phrase chain over complete syllables. Incomplete suffixes remain editable. */
static void compose_sentence(AnimeIme *ime)
{
    struct {unsigned score,row;uint8_t previous;} dp[ANIME_IME_KEYS+1];
    unsigned n=ime->length,reachable=0;
    for(unsigned i=0;i<=n;i++)dp[i].score=~0U;
    dp[0].score=0;
    for(unsigned start=0;start<n;start++){
        if(dp[start].score==~0U)continue;
        for(unsigned stop=start+1;stop<=n && stop-start<=24;stop++){
            unsigned span=stop-start;
            const char *key=ime->input+start;
            unsigned first=boundary(key,span,ime->numeric,0,0);
            if(first==anime_ime_word_count() || compare(first,key,span,ime->numeric,1))break;
            if(compare(first,key,span,ime->numeric,0))continue;
            const unsigned char *row=record(first,ime->numeric);
            unsigned score=dp[start].score+u16(row+6)+20;
            if(score<dp[stop].score){
                dp[stop].score=score;dp[stop].row=first;dp[stop].previous=(uint8_t)start;
                if(stop>reachable)reachable=stop;
            }
        }
    }
    if(!reachable || dp[reachable].previous==0)return;
    unsigned path[ANIME_IME_KEYS],nwords=0,used=0;
    for(unsigned i=reachable;i;i=dp[i].previous)path[nwords++]=dp[i].row;
    while(nwords){
        const unsigned char *row=record(path[--nwords],ime->numeric);
        unsigned bytes=(unsigned)row[5]*3;
        if(used+bytes>=sizeof(ime->sentence))return;
        memcpy(ime->sentence+used,spelling(row)+row[4],bytes);
        used+=bytes;
    }
    ime->sentence[used]=0;ime->consumed=(uint8_t)reachable;
}

static void refresh(AnimeIme *ime)
{
    ime->first=ime->exact_end=ime->end=ime->partial=ime->page=0;
    ime->consumed=0;ime->sentence[0]=0;
    if(!ime->length)return;
    unsigned n=ime->length;
    ime->first=boundary(ime->input,n,ime->numeric,0,0);
    ime->exact_end=boundary(ime->input,n,ime->numeric,0,1);
    ime->end=boundary(ime->input,n,ime->numeric,1,1);
    if(ime->first==ime->exact_end && n>=5)compose_sentence(ime);
    if(ime->end==ime->first && !ime->consumed){
        while(--n){
            unsigned first=boundary(ime->input,n,ime->numeric,0,0);
            unsigned end=boundary(ime->input,n,ime->numeric,0,1);
            if(first<end){
                ime->first=first;ime->end=end;ime->exact_end=end;ime->partial=n;
                break;
            }
        }
    }
}

void anime_ime_reset(AnimeIme *ime,int numeric){memset(ime,0,sizeof(*ime));ime->numeric=numeric!=0;}

void anime_ime_add(AnimeIme *ime,char key)
{
    if(ime->length>=ANIME_IME_KEYS)return;
    if(ime->numeric?(key<'2' || key>'9'):(key<'a' || key>'z'))return;
    ime->input[ime->length++]=key;ime->input[ime->length]=0;refresh(ime);
}

void anime_ime_back(AnimeIme *ime)
{
    if(ime->length){ime->input[--ime->length]=0;refresh(ime);}
}

unsigned anime_ime_pages(const AnimeIme *ime)
{
    unsigned n=ime->end-ime->first+(ime->consumed!=0);
    return (n+ANIME_IME_PAGE-1)/ANIME_IME_PAGE;
}

void anime_ime_page(AnimeIme *ime,int direction)
{
    unsigned pages=anime_ime_pages(ime);
    if(pages)ime->page=(ime->page+pages+(direction<0?-1:1))%pages;
}

const char *anime_ime_candidate(const AnimeIme *ime,unsigned slot,unsigned *consumed)
{
    unsigned pos=ime->page*ANIME_IME_PAGE+slot;
    if(ime->consumed){
        if(!pos){*consumed=ime->consumed;return ime->sentence;}
        --pos;
    }
    if(pos>=ime->end-ime->first)return NULL;
    const unsigned char *row=record(ime->first+pos,ime->numeric);
    *consumed=ime->partial?ime->partial:ime->length;
    return spelling(row)+row[4];
}

void anime_ime_accept(AnimeIme *ime,unsigned consumed)
{
    if(consumed>ime->length)return;
    memmove(ime->input,ime->input+consumed,ime->length-consumed+1);
    ime->length-=consumed;refresh(ime);
}
