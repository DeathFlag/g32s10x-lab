#include "chat_bpe.h"
#include <stddef.h>
#include <string.h>

const chat_bpe_t *chat_bpe_for_vocab(uint32_t v)
{ return v == 6400 ? &chat_bpe_minimind : v == 49152 ? &chat_bpe_smollm2 : NULL; }

/* Called after strict validation, so a codepoint never straddles end. */
static unsigned decode(const unsigned char *p, uint32_t *cp)
{
    unsigned n, i;
    if (*p < 128) { *cp = *p; return 1; }
    n = *p < 224 ? 2 : *p < 240 ? 3 : 4;
    *cp = *p & (n == 2 ? 31U : n == 3 ? 15U : 7U);
    for (i=1;i<n;++i) *cp = (*cp << 6) | (p[i] & 63U);
    return n;
}
static unsigned cls(const unsigned char *p) { uint32_t cp; decode(p,&cp); return chat_unicode_class(cp); }
static const unsigned char *advance(const unsigned char *p) { uint32_t cp; return p + decode(p,&cp); }
static int newline(const unsigned char *p) { return *p == '\r' || *p == '\n'; }
static int contraction(const unsigned char *p, const unsigned char *end, int insensitive)
{
    static const char *const suffix[] = {"s","t","re","ve","m","ll","d"};
    unsigned i,j;
    if (*p != '\'') return 0;
    for (i=0;i<7;++i) {
        size_t n=strlen(suffix[i]);
        if ((size_t)(end-p) < n+1) continue;
        for(j=0;j<n;++j) {
            unsigned c=p[j+1]; if(insensitive && c>='A' && c<='Z') c+=32;
            if(c!=(unsigned char)suffix[i][j]) break;
        }
        if(j==n) return (int)n+1;
    }
    return 0;
}
/* Ordered alternatives of Qwen2's regexp, or SmolLM's Digits then GPT2
 * ByteLevel pre-tokenizer. Whitespace lookahead intentionally backtracks one
 * codepoint: the last space can prefix the following word. */
static const unsigned char *piece_end(const unsigned char *p, const unsigned char *end, int qwen)
{
    const unsigned char *q, *last, *nl=NULL;
    unsigned c=cls(p);
    int n=contraction(p,end,qwen);
    if(n) return p+n;
    if(c==2) return advance(p); /* Digits(individual_digits=true) in SmolLM */
    q=p;
    if(qwen ? (c!=1 && c!=2 && !newline(p)) : *p==' ') q=advance(p);
    if(q<end && cls(q)==1) { do { q=advance(q); } while(q<end && cls(q)==1); return q; }
    q=p;
    if(*p==' ') q++;
    if(q<end && cls(q)==0) {
        do { q=advance(q); } while(q<end && cls(q)==0);
        if(qwen) while(q<end && newline(q)) ++q;
        return q;
    }
    if(c==4) {
        q=p; last=p;
        while(q<end && cls(q)==4) { last=q; q=advance(q); if(newline(last)) nl=q; }
        if(qwen && nl) return nl;
        if(q==end) return q;
        /* SmolLM's first split isolates digits BEFORE whitespace matching.
         * The whitespace run therefore ends its fragment before a digit. */
        if(!qwen && cls(q)==2) return q;
        return last==p ? q : last;
    }
    return advance(p);
}
static const chat_merge_t *find_pair(const chat_bpe_t *b, uint32_t key)
{
    uint32_t lo=0,hi=b->n_merges;
    while(lo<hi) { uint32_t m=lo+(hi-lo)/2; uint32_t k=b->merges[m].pair;
        if(k<key) lo=m+1; else if(k>key) hi=m; else return b->merges+m; }
    return NULL;
}
int chat_bpe_encode(const chat_bpe_t *b, const char *text, uint32_t *out, uint32_t cap)
{
    uint16_t work[CHAT_INPUT_BYTES];
    const unsigned char *p=(const unsigned char *)text, *end, *q;
    size_t len=0;
    uint32_t total=0;
    if(!b || !text || !out) return -1;
    while(len<=CHAT_INPUT_BYTES && text[len]) ++len;
    if(len>CHAT_INPUT_BYTES) return -1;
    end=p+len;
    for(q=p;q<end;) {
        uint32_t cp; unsigned n,i;
        if(*q<128) n=1;
        else if(*q>=0xc2 && *q<=0xdf) n=2;
        else if(*q>=0xe0 && *q<=0xef) n=3;
        else if(*q>=0xf0 && *q<=0xf4) n=4;
        else return -1;
        if((size_t)(end-q)<n) return -1;
        for(i=1;i<n;++i) if((q[i]&0xc0)!=0x80) return -1;
        decode(q,&cp);
        if((n==3 && cp<0x800) || (n==4 && cp<0x10000) ||
           (cp>=0xd800 && cp<=0xdfff) || cp>0x10ffff) return -1;
        q+=n;
    }
    while(p<end) {
        uint32_t n,i;
        q=piece_end(p,end,b->qwen); n=(uint32_t)(q-p);
        for(i=0;i<n;++i) {
            work[i]=b->byte_ids[p[i]];
            if(work[i]==65535U) return -1; /* incomplete source vocab: never drop bytes */
        }
        for(;;) {
            uint32_t best=UINT32_MAX, at=0;
            const chat_merge_t *chosen=NULL;
            for(i=0;i+1<n;++i) {
                const chat_merge_t *m=find_pair(b,((uint32_t)work[i]<<16)|work[i+1]);
                if(m && m->rank<best) { best=m->rank; at=i; chosen=m; }
            }
            if(!chosen) break;
            work[at]=chosen->out; --n;
            memmove(work+at+1,work+at+2,(n-at-1)*sizeof(*work));
        }
        if(n>cap-total) return -1;
        for(i=0;i<n;++i) out[total++]=work[i];
        p=q;
    }
    return (int)total;
}
