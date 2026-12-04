/* Binary T9 lookup with cached candidate indices. No heap allocations. */
#include "chat_py.h"
#include "py_index.h"
#include <string.h>
static char s_digits[25];
static uint32_t s_ndigits, s_page, s_total;
static uint16_t s_recent[8];
static uint32_t s_recent_n;
static uint32_t s_first,s_exact_end;
/* All exact matches and all completions are adjacent in the generated index.
 * Find the three boundaries without copying or walking the candidate list. */
static uint32_t boundary(int prefix,int after)
{
    uint32_t lo=0,hi=PY_INDEX_N;
    while(lo<hi) {
        uint32_t m=lo+(hi-lo)/2;
        int cmp=prefix?strncmp(k_py_index[m].digits,s_digits,s_ndigits):
                       strcmp(k_py_index[m].digits,s_digits);
        if(cmp<0 || (after && cmp==0))lo=m+1;else hi=m;
    }
    return lo;
}
static void refresh_candidates(void)
{
    s_total=0;s_page=0;
    if(!s_ndigits)return;
    s_first=boundary(0,0);s_exact_end=boundary(0,1);
    s_total=boundary(1,1)-s_first;
}
static uint32_t candidate_id(uint32_t slot)
{
    uint32_t pos=s_first+s_page*CHAT_PY_PAGE_SIZE+slot;
    uint32_t lo=pos<s_exact_end?s_first:s_exact_end;
    uint32_t hi=pos<s_exact_end?s_exact_end:s_first+s_total;
    uint32_t rank=pos-lo;
    for(uint32_t j=0;j<s_recent_n;j++) {
        if(s_recent[j]<lo || s_recent[j]>=hi)continue;
        if(!rank)return s_recent[j];
        --rank;
    }
    /* Find the requested non-recent entry. At most eight IDs can be skipped. */
    pos=lo+rank;
    for(;;) {
        uint32_t next=lo+rank;
        for(uint32_t j=0;j<s_recent_n;j++)if(s_recent[j]>=lo && s_recent[j]<=pos)++next;
        if(next==pos)return pos;
        pos=next;
    }
}
void chat_py_reset(void) {s_ndigits=s_page=s_total=0;s_digits[0]=0;}
int chat_py_push_digit(char digit)
{
    if(digit<'2'||digit>'9'||s_ndigits>=24)return -1;
    s_digits[s_ndigits++]=digit;s_digits[s_ndigits]=0;refresh_candidates();return (int)chat_py_candidate_count();
}
void chat_py_backspace(void) {if(s_ndigits)s_digits[--s_ndigits]=0;refresh_candidates();}
uint32_t chat_py_page_count(void) {return (s_total+CHAT_PY_PAGE_SIZE-1)/CHAT_PY_PAGE_SIZE;}
uint32_t chat_py_page(void) {return s_page;}
int chat_py_next_page(void) {uint32_t n=chat_py_page_count();s_page=n?(s_page+1)%n:0;return (int)chat_py_candidate_count();}
int chat_py_prev_page(void) {uint32_t n=chat_py_page_count();s_page=n?(s_page+n-1)%n:0;return (int)chat_py_candidate_count();}
uint32_t chat_py_candidate_count(void)
{uint32_t n=s_total-s_page*CHAT_PY_PAGE_SIZE;return n<CHAT_PY_PAGE_SIZE?n:CHAT_PY_PAGE_SIZE;}
const char *chat_py_candidate(uint32_t i)
{return i<chat_py_candidate_count()?k_py_index[candidate_id(i)].text:NULL;}
const char *chat_py_spelling(uint32_t i)
{return i<chat_py_candidate_count()?k_py_index[candidate_id(i)].py:NULL;}
void chat_py_select(uint32_t i)
{
    uint32_t j;uint16_t id;
    if(i>=chat_py_candidate_count())return;
    id=(uint16_t)candidate_id(i);
    for(j=0;j<s_recent_n && s_recent[j]!=id;++j){}
    if(j==s_recent_n && s_recent_n<8)++s_recent_n;
    if(j>=8)j=7;
    memmove(s_recent+1,s_recent,j*sizeof(*s_recent));s_recent[0]=id;
    chat_py_reset();
}
const char *chat_py_digits(void) {return s_digits;}
int chat_py_selftest(void)
{
    static const char *const probes[]={"22","94","2426","436","48","26"};int ok=0;
    for(unsigned i=0;i<6;++i) {chat_py_reset();for(const char *p=probes[i];*p;++p)chat_py_push_digit(*p);if(chat_py_candidate_count())++ok;}
    chat_py_reset();return ok;
}
